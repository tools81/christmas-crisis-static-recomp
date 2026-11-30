/* Frame loop: one display field per iteration.

     poll input and hotkeys -> emulate one field -> (run-ahead) -> present

   Run-ahead: after the real field, the machine is snapshotted, N more
   fields are emulated with the same input, the last of them is shown, and
   the snapshot is restored.  What is displayed is then N fields ahead of
   the game's own input processing, which removes N fields of input lag.
   Run-ahead fields make no sound, write no files and log nothing.

   Hotkeys: F2 save state, F3 next slot, F4 load state, F5 invincibility,
   F6 sprite interpolation, F7 run-ahead 0/1/2. */
#include "recomp.h"
#include "runtime.h"
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

int g_ahead;
int g_runahead = -1;        /* -1: default (1 with a window, 0 headless) */
int g_invincible;
int g_render_skip;
static volatile int field_ready;
int g_save_at = -1, g_save_at_slot, g_load_slot = -1;   /* test options */
static long fields_run;
static int slot;

void frame_field_done(void) { field_ready = 1; }
int frame_field_pending(void) { return field_ready; }

static void run_field(void) {
    field_ready = 0;
    cpu_run_until(&field_ready);
}

/* ---------------------------------------------------------------- cheats */
/* Christmas Crisis has its own invincibility cheat (cheat menu): at the
   start of a game, when cheats are enabled (a6-28072), the menu option
   (a6-28058) is copied to the flag a6-28061.  check_enemies, process_santa
   (hazards), the bonus ride and the ride's crash test all skip the player's
   death while it is set; enemies are unaffected.  F5 holds the flag on and,
   when turned off, gives it back the value the game itself would have. */
#define CHEATS_ON_OFF     (-28072)
#define OPT_INVINCIBLE    (-28058)
#define INVINCIBLE_OFF    (-28061)
static int invincible_applied;

static void apply_cheats(void) {
    uint32_t a6 = os9_main_a6();
    if (!a6) return;
    uint32_t flag = a6 + (uint32_t)INVINCIBLE_OFF;
    if (g_invincible) {
        WB(flag, 1);
        invincible_applied = 1;
    } else if (invincible_applied) {
        WB(flag, RB(a6 + (uint32_t)CHEATS_ON_OFF) ? RB(a6 + (uint32_t)OPT_INVINCIBLE) : 0);
        invincible_applied = 0;
    }
}

/* ---------------------------------------------------------------- hotkeys */
static void hotkeys(void) {
    int k;
    while ((k = host_take_hotkey()) != 0) {
        switch (k) {
        case 0x71: /* F2: save */
            if (state_save_file(slot) == 0) host_osd("State saved to slot %d", slot);
            else host_osd("Could not save slot %d", slot);
            break;
        case 0x72: /* F3: next slot */
            slot = (slot + 1) % 10;
            host_osd("Slot %d%s", slot, state_slot_exists(slot) ? "" : " (empty)");
            break;
        case 0x73: /* F4: load */
            if (!state_slot_exists(slot)) host_osd("Slot %d is empty", slot);
            else if (state_load_file(slot) == 0) { sprites_reset(); host_osd("State loaded from slot %d", slot); }
            else host_osd("Slot %d is from another version", slot);
            break;
        case 0x74: /* F5: invincibility */
            g_invincible = !g_invincible;
            host_osd("Invincibility %s", g_invincible ? "ON" : "OFF");
            break;
        case 0x75: /* F6: sprite interpolation */
            g_interp_sprites = !g_interp_sprites;
            host_osd("Sprite interpolation %s", g_interp_sprites ? "ON" : "OFF");
            break;
        case 0x76: /* F7: run-ahead */
            g_runahead = (g_runahead + 1) % 3;
            host_osd("Run-ahead: %d field%s", g_runahead, g_runahead == 1 ? "" : "s");
            break;
        }
    }
}

/* ---------------------------------------------------------------- loop */
static SState ra;   /* run-ahead snapshot, reused every field */

/* Pictures for one field.  Without sprite interpolation: the field itself,
   paced at the field rate (50 Hz).  With it: SHOW_RATE pictures a second,
   each drawn by sprites.c at its position between the last two fields, the
   field clock and the wall clock locked together.  Headless runs show
   nothing and do not wait (--dump-interp N writes the in-between pictures
   of field N). */
#define SHOW_RATE 60.0
int g_dump_interp = -1;
static double field_wall = -1, next_show = -1;
static uint32_t *show_fb;

static void show(const uint32_t *pic) {
    memcpy(show_fb, pic, (size_t)video_w * video_h * 4);
    host_osd_draw(show_fb, video_w, video_h);
    host_show(show_fb, video_w, video_h);
}

static void present(void) {
    extern int g_headless;
    if (!show_fb) show_fb = (uint32_t *)malloc((size_t)video_w * video_h * 4);
    static uint32_t *mid;
    if (!mid) mid = (uint32_t *)malloc((size_t)video_w * video_h * 4);
    host_field(video_fb, video_w, video_h);
    sprites_field_shown();
    if (g_dump_interp >= 0 && fields_run == g_dump_interp) {
        for (int i = 1; i < 6; i++)
            if (sprites_render(mid, i / 6.0)) host_dump_picture(mid, video_w, video_h, (unsigned long long)fields_run * 10 + i);
    }
    if (g_headless) return;
    int turbo = host_turbo();
    double now = host_time();
    if (field_wall < 0 || now - field_wall > 0.25) field_wall = next_show = now;
    double fs = field_wall, fe = fs + 1.0 / FIELD_RATE;
    if (!g_interp_sprites || turbo) {
        show(video_fb);
        if (!turbo) host_sleep_until(fe);
        field_wall = turbo ? host_time() : fe;
        next_show = field_wall;
        return;
    }
    if (next_show < fs - 0.05) next_show = fs;
    while (next_show < fe - 1e-9) {
        host_sleep_until(next_show);
        double f = (next_show - fs) * FIELD_RATE;
        if (sprites_render(mid, f)) show(mid);
        else show(video_fb);
        next_show += 1.0 / SHOW_RATE;
    }
    host_sleep_until(fe);
    field_wall = fe;
}

void frame_loop(void) {
    extern int g_headless;
    if (g_runahead < 0) g_runahead = g_headless ? 0 : 1;
    if (g_load_slot >= 0) {
        run_field();    /* let the machine reach a field boundary first */
        if (state_load_file(g_load_slot)) fatal("could not load state slot %d", g_load_slot);
        LOG("loaded state slot %d", g_load_slot);
    }
    for (;;) {
        if (fields_run == g_save_at) {
            if (state_save_file(g_save_at_slot)) fatal("could not save state slot %d", g_save_at_slot);
            LOG("saved state slot %d at field %ld", g_save_at_slot, fields_run);
        }
        fields_run++;
        host_poll();
        hotkeys();
        apply_cheats();
        g_render_skip = g_runahead > 0;     /* with run-ahead this field is never shown */
        run_field();
        g_render_skip = 0;
        if (g_runahead > 0) {
            if (state_save_mem(&ra) == 0) {
                g_ahead = 1;
                for (int i = 0; i < g_runahead; i++) {
                    apply_cheats();
                    g_render_skip = i < g_runahead - 1;
                    run_field();
                }
                g_render_skip = 0;
                g_ahead = 0;
                present();
                if (state_load_mem(&ra) != 0) fatal("run-ahead: could not restore the machine state");
                continue;
            }
            LOG("run-ahead: snapshot failed, disabled");
            g_runahead = 0;
        }
        present();
    }
}

/* a field finished inside a nested run (a child process run by F$Wait):
   present it without run-ahead or save states */
void frame_present_nested(void) {
    field_ready = 0;
    host_osd_draw(video_fb, video_w, video_h);
    host_present(video_fb, video_w, video_h);
    host_poll();
}
