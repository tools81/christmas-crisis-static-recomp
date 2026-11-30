/* Sprite interpolation for Christmas Crisis (presentation only).

   The game runs at 50 fields a second (PAL) and updates its picture every
   field: plane A holds the scenery, plane B is a transparent sprite layer,
   double-buffered.  Each update the game erases the back buffer's sprites,
   draws the new ones (plot_santa, plot_enemy, plot_snowball, plot_score)
   and swaps by writing plane B's new start address into its line control
   table (UCM line 30); both planes scroll by moving their start addresses.

   To show 60 pictures a second, every picture between two fields k-1 and k
   is field k drawn again (video_render_override) with
     - both planes' start addresses moved back by (1-f) of the scroll, and
     - every moving sprite moved back by (1-f) of its own motion,
   f being the picture's position between the two fields.  So motion is
   shown up to one field (20 ms) late; run-ahead hides that.

   Capture: hooks on the four plotters (game.json "hooks") snapshot a box of
   the sprite layer at the sprite's destination before the plotter runs
   (what was under it) and again when the next plotter starts or the buffers
   are swapped (the sprite drawn; a plotter may yield half-way).  The pixels
   that changed are the sprite.  The hooks only read memory: the emulated
   game, run-ahead and save states are not affected. */
#include "recomp.h"
#include "runtime.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

int g_interp_sprites = 1;

uint32_t orig_f_1125e4(uint32_t pc);   /* plot_santa */
uint32_t orig_f_1123a6(uint32_t pc);   /* plot_enemy */
uint32_t orig_f_110a9c(uint32_t pc);   /* plot_snowball */
uint32_t orig_f_110e9a(uint32_t pc);   /* plot_score */
void video_render_override(uint32_t *dst, int plane, uint32_t lo, uint32_t len, const uint8_t *buf,
                           int32_t scroll_a, int32_t scroll_b);
int64_t video_field_lct_vsr(int p);

#define STRIDE   0x180      /* bytes per line of the game's planes */
#define MAXSPR   64
#define MAXW     128
#define MAXH     96
#define MAXMOVE  48         /* pixels per field: more is a jump, not motion */
#define NRING    8
#define BUFWIN   0x60000    /* a sprite this close to plane B's start is in that buffer */

typedef struct {
    uint32_t key;           /* identity: kind | object record */
    uint32_t dst;           /* top left of the box in the sprite layer */
    int w, h;
    int closed;
    uint8_t *under, *over;  /* w*h each */
} Spr;

typedef struct {
    int n, valid;
    uint32_t vsr;           /* plane B start address the game swapped to */
    unsigned long seq;
    Spr s[MAXSPR];
} Update;

static Update ring[NRING];  /* updates as the game swaps them in */
static int wr;
static int open_i = -1;     /* capture in ring[wr] waiting for its pixels */
static unsigned long seq;

/* the two updates last shown, with the planes' start addresses */
typedef struct { Update u; int64_t a, b; int have; } Shown;
static Shown shown[2];
static int cur;

static void box_read(uint32_t dst, int w, int h, uint8_t *out) {
    for (int y = 0; y < h; y++) {
        uint32_t a = dst + (uint32_t)y * STRIDE;
        if (a + (uint32_t)w > MEM_SIZE) { memset(out + y * w, 0, (size_t)w); continue; }
        memcpy(out + y * w, RAM + a, (size_t)w);
    }
}

static void close_open(void) {
    if (open_i < 0) return;
    Spr *s = &ring[wr].s[open_i];
    box_read(s->dst, s->w, s->h, s->over);
    s->closed = 1;
    open_i = -1;
}

static void open_capture(uint32_t key, uint32_t dst, int w, int h) {
    close_open();
    Update *u = &ring[wr];
    if (u->n >= MAXSPR || dst >= MEM_SIZE) return;
    Spr *s = &u->s[u->n];
    if (!s->under) {
        s->under = (uint8_t *)malloc(MAXW * MAXH);
        s->over = (uint8_t *)malloc(MAXW * MAXH);
        if (!s->under || !s->over) return;
    }
    s->key = key; s->dst = dst; s->w = w; s->h = h; s->closed = 0;
    box_read(dst, w, h, s->under);
    open_i = u->n++;
}

static int capturing(void) {
    extern int g_interp_all;
    return g_interp_sprites && !g_interp_all;
}

static uint32_t a6(void) { return os9_main_a6(); }

uint32_t hook_plot_santa(uint32_t pc) {
    if (pc == 0x1125e4u && capturing()) open_capture(0x10000000u, RL(a6() - 30614), 24, 24);
    return orig_f_1125e4(pc);
}

uint32_t hook_plot_enemy(uint32_t pc) {
    if (pc == 0x1123a6u && capturing()) open_capture(0x20000000u | (D(0) & 0xFFFFFF), RL(D(0) + 28), MAXW, MAXH);
    return orig_f_1123a6(pc);
}

uint32_t hook_plot_snowball(uint32_t pc) {
    if (pc == 0x110a9cu && capturing()) open_capture(0x30000000u, RL(a6() - 30594), 64, 64);
    return orig_f_110a9c(pc);
}

uint32_t hook_plot_score(uint32_t pc) {
    if (pc == 0x110e9au && capturing()) open_capture(0x40000000u | (D(0) & 0xFFFFFF), RL(D(0) + 18), MAXW, 48);
    return orig_f_110e9a(pc);
}

/* video.c: plane B's line control table got a new start address (the game
   swapped its sprite buffers): the sprites drawn since belong to it */
void sprites_swap(uint32_t vsr) {
    if (!capturing()) return;
    close_open();
    Update *u = &ring[wr];
    u->vsr = vsr;
    u->valid = 1;
    u->seq = ++seq;
    wr = (wr + 1) % NRING;
    ring[wr].n = 0;
    ring[wr].valid = 0;
}

static void copy_update(Update *d, const Update *s) {
    d->n = s->n; d->valid = s->valid; d->vsr = s->vsr; d->seq = s->seq;
    for (int i = 0; i < s->n; i++) {
        Spr *a = &d->s[i];
        const Spr *b = &s->s[i];
        if (!a->under) {
            a->under = (uint8_t *)malloc(MAXW * MAXH);
            a->over = (uint8_t *)malloc(MAXW * MAXH);
            if (!a->under || !a->over) { d->n = i; return; }
        }
        a->key = b->key; a->dst = b->dst; a->w = b->w; a->h = b->h; a->closed = b->closed;
        memcpy(a->under, b->under, (size_t)b->w * b->h);
        memcpy(a->over, b->over, (size_t)b->w * b->h);
    }
}

/* frame.c: field k is about to be shown; remember what it shows */
void sprites_field_shown(void) {
    cur ^= 1;
    Shown *s = &shown[cur];
    s->have = 0;
    s->a = video_field_lct_vsr(0);
    s->b = video_field_lct_vsr(1);
    if (!g_interp_sprites || s->a < 0 || s->b < 0) return;
    /* The game draws a buffer, then swaps, but the start address it writes
       is not the one of the buffer just drawn, and it changes with the
       scroll: take the newest update whose sprites all lie in the buffer
       shown.  Each buffer holds the whole level (taller than the screen)
       and the two are about 2000 lines apart. */
    const Update *best = NULL;
    for (int i = 0; i < NRING; i++) {
        const Update *u = &ring[i];
        if (!u->valid || !u->n || (best && u->seq < best->seq)) continue;
        int in = 1;
        for (int k = 0; k < u->n && in; k++) {
            int64_t r = (int64_t)u->s[k].dst - s->b;
            if (r < -BUFWIN || r > BUFWIN) in = 0;
        }
        if (in) best = u;
    }
    if (!best) return;
    copy_update(&s->u, best);
    s->have = 1;
}

/* a linear displacement in the planes as x, y (|x| <= STRIDE / 2) */
static void split(int64_t d, int *x, int *y) {
    int64_t yy = d >= 0 ? (d + STRIDE / 2) / STRIDE : -((-d + STRIDE / 2) / STRIDE);
    *y = (int)yy;
    *x = (int)(d - yy * STRIDE);
}

static int iround(double v) { return (int)floor(v + 0.5); }

/* draw the picture at position f (0..1) between the last two fields shown;
   returns 0 if it cannot be interpolated (then field k is shown as is) */
int sprites_render(uint32_t *dst, double f) {
    const Shown *s0 = &shown[cur ^ 1], *s1 = &shown[cur];
    if (!g_interp_sprites || !s0->have || !s1->have) return 0;
    if (f >= 1.0) return 0;
    double back = 1.0 - f;
    /* scroll (plane A start address) */
    int sx, sy;
    split(s1->a - s0->a, &sx, &sy);
    if (abs(sx) > MAXMOVE || abs(sy) > MAXMOVE) return 0;      /* a cut, not a scroll */
    int32_t scroll = iround(-back * sy) * STRIDE + iround(-back * sx);

    /* sprite displacements */
    static int dx[MAXSPR], dy[MAXSPR];
    static unsigned char used0[MAXSPR];
    const Update *u0 = &s0->u, *u1 = &s1->u;
    memset(used0, 0, sizeof used0);
    int any = 0;
    uint32_t lo = 0xFFFFFFFFu, hi = 0;
    for (int i = 0; i < u1->n; i++) {
        const Spr *p = &u1->s[i];
        dx[i] = dy[i] = 0;
        if (!p->closed) continue;
        for (int j = 0; j < u0->n; j++) {
            const Spr *q = &u0->s[j];
            if (used0[j] || q->key != p->key || !q->closed) continue;
            used0[j] = 1;
            /* world motion: address change, less the buffer swap, plus the scroll */
            int64_t w = ((int64_t)p->dst - s1->b) - ((int64_t)q->dst - s0->b) + (s1->a - s0->a);
            int wx, wy;
            split(w, &wx, &wy);
            if (abs(wx) <= MAXMOVE && abs(wy) <= MAXMOVE) {
                dx[i] = iround(-back * wx);
                dy[i] = iround(-back * wy);
            }
            break;
        }
        if (dx[i] || dy[i]) {
            any = 1;
            uint32_t a = p->dst - (uint32_t)(MAXMOVE * STRIDE + MAXMOVE);
            uint32_t b = p->dst + (uint32_t)((p->h + MAXMOVE) * STRIDE + p->w + MAXMOVE);
            if (a < lo) lo = a;
            if (b > hi) hi = b;
        }
    }
    if (!any) {
        if (!scroll) return 0;
        video_render_override(dst, -1, 0, 0, NULL, scroll, scroll);
        return 1;
    }
    if (hi > MEM_SIZE) hi = MEM_SIZE;
    if (lo >= hi) return 0;
    uint32_t len = hi - lo;
    static uint8_t *buf;
    static uint32_t cap;
    if (len > cap) {
        uint8_t *nb = (uint8_t *)realloc(buf, len);
        if (!nb) return 0;
        buf = nb; cap = len;
    }
    memcpy(buf, RAM + lo, len);
    /* erase the moving sprites (last drawn first), then draw them moved */
    for (int i = u1->n - 1; i >= 0; i--) {
        const Spr *p = &u1->s[i];
        if (!dx[i] && !dy[i]) continue;
        for (int y = 0; y < p->h; y++)
            for (int x = 0; x < p->w; x++) {
                int k = y * p->w + x;
                if (p->over[k] == p->under[k]) continue;
                uint32_t a = p->dst + (uint32_t)(y * STRIDE + x);
                if (a - lo < len) buf[a - lo] = p->under[k];
            }
    }
    for (int i = 0; i < u1->n; i++) {
        const Spr *p = &u1->s[i];
        if (!dx[i] && !dy[i]) continue;
        uint32_t base = p->dst + (uint32_t)(dy[i] * STRIDE + dx[i]);
        for (int y = 0; y < p->h; y++)
            for (int x = 0; x < p->w; x++) {
                int k = y * p->w + x;
                if (p->over[k] == p->under[k]) continue;
                uint32_t a = base + (uint32_t)(y * STRIDE + x);
                if (a - lo < len) buf[a - lo] = p->over[k];
            }
    }
    video_render_override(dst, 1, lo, len, buf, scroll, scroll);
    return 1;
}

/* Save states and run-ahead: the capture's progress (ring position, open
   capture, sequence) is part of the machine state, so fields replayed after
   a restore capture again from the same point; updates captured after the
   snapshot are dropped.  What was shown is presentation history and is kept
   (sprites_reset clears it for a state loaded by the player). */
void sprites_state(SState *s) {
    int w = wr, o = open_i, n = ring[wr].n;
    unsigned long q = seq;
    SS(s, w); SS(s, o); SS(s, q); SS(s, n);
    if (!s->loading) return;
    if (w < 0 || w >= NRING || o >= MAXSPR || n < 0 || n > MAXSPR) { s->fail = 1; return; }
    wr = w; seq = q; ring[wr].n = n;
    open_i = o < n ? o : -1;
    ring[wr].valid = 0;
    for (int i = 0; i < NRING; i++)
        if (ring[i].valid && ring[i].seq > seq) ring[i].valid = 0;
}

void sprites_reset(void) {
    for (int i = 0; i < NRING; i++) { ring[i].n = 0; ring[i].valid = 0; }
    shown[0].have = shown[1].have = 0;
    open_i = -1;
}
