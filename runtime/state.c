/* Save states: the whole emulated machine (CPU, RAM in use, kernel, CDFM,
   video, audio, FMV decoders, sprite interpolation) serialised into one
   buffer.  Used in memory every field by run-ahead, and on disk for the
   quicksave slots (saves/state_N.sav).

   Each module has a <module>_state(SState *) function that is called for
   both saving and loading: ss_bytes() copies in the right direction. */
#include "recomp.h"
#include "runtime.h"
#include <stdlib.h>
#include <string.h>

#define STATE_MAGIC   0x53524343u   /* "CCRS" */
#define STATE_VERSION 1

void ss_bytes(SState *s, void *p, size_t n) {
    if (s->fail) return;
    if (s->loading) {
        if (s->pos + n > s->len) { s->fail = 1; return; }
        memcpy(p, s->buf + s->pos, n);
    } else {
        if (s->pos + n > s->cap) {
            size_t nc = s->cap ? s->cap : (1 << 20);
            while (nc < s->pos + n) nc *= 2;
            uint8_t *nb = (uint8_t *)realloc(s->buf, nc);
            if (!nb) { s->fail = 1; return; }
            s->buf = nb;
            s->cap = nc;
        }
        memcpy(s->buf + s->pos, p, n);
        if (s->pos + n > s->len) s->len = s->pos + n;
    }
    s->pos += n;
}

/* a malloc'd array of *count elements; on load it is reallocated */
void ss_array(SState *s, void **pp, size_t elem, uint32_t *count) {
    SS(s, *count);
    if (s->loading) {
        free(*pp);
        *pp = *count ? malloc((size_t)*count * elem) : NULL;
        if (*count && !*pp) { s->fail = 1; return; }
    }
    if (*count) ss_bytes(s, *pp, (size_t)*count * elem);
}

static void machine_state(SState *s) {
    uint32_t magic = STATE_MAGIC, ver = STATE_VERSION;
    SS(s, magic);
    SS(s, ver);
    if (s->loading && (magic != STATE_MAGIC || ver != STATE_VERSION)) { s->fail = 1; return; }
    SS(s, m68k);
    /* RAM up to the allocator's high-water mark (the program module and
       everything the game allocated); the rest is never touched */
    uint32_t top = mem_high_water();
    SS(s, top);
    if (top > MEM_SIZE) { s->fail = 1; return; }
    ss_bytes(s, RAM, top);
    os9_state(s);
    cdfm_state(s);
    video_state(s);
    audio_state(s);
    fmv_state(s);
    sprites_state(s);
    uint32_t end = 0x454E4421;      /* "END!" */
    SS(s, end);
    if (s->loading && end != 0x454E4421) s->fail = 1;
}

int state_save_mem(SState *s) {
    s->loading = 0;
    s->pos = s->len = 0;
    s->fail = 0;
    machine_state(s);
    return s->fail ? -1 : 0;
}

int state_load_mem(SState *s) {
    s->loading = 1;
    s->pos = 0;
    s->fail = 0;
    machine_state(s);
    return s->fail ? -1 : 0;
}

/* ---------------------------------------------------------------- files */
static void slot_path(int slot, char *out, size_t n) {
    snprintf(out, n, "%s/state_%d.sav", g_data_dir, slot);
}

int state_slot_exists(int slot) {
    char p[600];
    slot_path(slot, p, sizeof p);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

int state_save_file(int slot) {
    SState s = {0};
    if (state_save_mem(&s)) { free(s.buf); return -1; }
    char p[600];
    slot_path(slot, p, sizeof p);
    FILE *f = fopen(p, "wb");
    int ok = f && fwrite(s.buf, 1, s.len, f) == s.len;
    if (f) fclose(f);
    free(s.buf);
    return ok ? 0 : -1;
}

int state_load_file(int slot) {
    char p[600];
    slot_path(slot, p, sizeof p);
    FILE *f = fopen(p, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    SState s = {0};
    s.buf = (uint8_t *)malloc((size_t)n);
    s.len = s.cap = (size_t)n;
    int ok = s.buf && fread(s.buf, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!ok) { free(s.buf); return -1; }
    /* keep the current machine so a bad file does not leave it half loaded */
    SState backup = {0};
    state_save_mem(&backup);
    int r = state_load_mem(&s);
    if (r) {
        LOG("state %d: incompatible or damaged file", slot);
        state_load_mem(&backup);
    }
    free(s.buf);
    free(backup.buf);
    return r;
}
