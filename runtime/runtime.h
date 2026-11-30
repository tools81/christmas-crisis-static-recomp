/* Runtime-internal interfaces (HLE of CD-RTOS + host platform). */
#pragma once
#include <stdint.h>
#include <stdio.h>

/* ---- logging */
extern int log_level;
void logf_(int lvl, const char *fmt, ...);
#define LOG(...)   logf_(1, __VA_ARGS__)
#define TRACE(...) do { if (log_level >= 2) logf_(2, __VA_ARGS__); } while (0)
void fatal(const char *fmt, ...);
const char *func_name(uint32_t pc);

/* ---- cpu */
void cpu_init(void);
void cpu_run(void);
void cpu_run_until(volatile int *flag);

/* ---- timing / scheduler */
#define CPU_IPS        4000000      /* emulated instructions per second */
#include "game_config.h"            /* GAME_PAL (game.json "tv") */
#if GAME_PAL
#define FIELD_RATE     50           /* PAL: 625 lines, 50 fields per second */
#define SCREEN_LINES   280          /* visible lines per field (normal resolution) */
#else
#define FIELD_RATE     60           /* NTSC: 525 lines, 60 fields per second */
#define SCREEN_LINES   240
#endif
#define SECTOR_RATE    75           /* 1x CD */
void sched_init(void);
void sched_service(void);           /* called when m68k.cyc >= cyc_limit */
void sched_wait_event(void);        /* fast-forward to the next scheduled event (blocking syscalls) */
int64_t sched_now(void);

/* ---- memory allocator (OS-9 F$SRqMem) */
#define HEAP_BASE 0x00140000u
#define HEAP_END  0x00F00000u
uint32_t mem_alloc(uint32_t size, uint32_t *actual);
void mem_free(uint32_t addr, uint32_t size);

/* ---- OS-9 process / signals */
void os9_init(void);
void os9_load_main_module(const uint8_t *mod, uint32_t len);
void sig_send(uint32_t sig);        /* queue a signal for the current process */
void sig_send_pid(int pid, uint32_t sig);
int  os9_cur_pid(void);
int  sig_deliver(void);             /* deliver a pending signal if possible: returns 1 if pc changed */

/* OS-9 error codes */
#define E_ILLFNC 0xD2   /* hmm placeholder */
#define E_UNKSVC 0xD0
#define E_BPNUM  0xC9
#define E_PNNF   0xD8
#define E_EOF    0xD3
#define E_NORAM  0xCF  /* E$MemFul is 0xCF? */
#define E_ILLPRM 0xBB   /* placeholder */
#define E_BMODE  0xCB
#define E_UNID   0xBC   /* placeholder */

/* ---- disc */
typedef struct {
    char name[32];
    uint32_t lsn;
    uint32_t size;
    uint8_t  fnum;
    uint16_t attr;
} DiscFile;

int  disc_open(const char *path);
int  disc_num_files(void);
const DiscFile *disc_find(const char *name);
const DiscFile *disc_file(int i);
void disc_read_raw(uint32_t lsn, uint8_t *buf2352);
int  disc_read_file(const DiscFile *f, uint8_t **out, uint32_t *len);

/* ---- CDFM */
void cdfm_init(void);
void cdfm_sector_tick(void);        /* one 1x sector period elapsed */
int  cdfm_open(const char *name, int mode);   /* returns handle or -1 */
void cdfm_close(int h);
int  cdfm_read(int h, uint32_t buf, uint32_t n, uint32_t *got);
int  cdfm_seek(int h, uint32_t pos);
uint32_t cdfm_getpos(int h);
uint32_t cdfm_size(int h);
int  cdfm_setstat(int h, uint32_t code);      /* uses m68k regs; returns error or 0 */
int  cdfm_getstat(int h, uint32_t code);
int  cdfm_busy(void);

/* ---- audio */
void audio_init(void);
int  audio_setstat(uint32_t code);          /* SS_SM / SS_SC / SS_SD on the audio path */
int  audio_getstat(uint32_t code);
void audio_feed_sector(const uint8_t *sector2352);   /* ADPCM sector to the audio processor */
void audio_field_tick(void);
void audio_shutdown(void);

/* ---- Digital Video cartridge (FMV: MPEG video /mv, MPEG audio /ma) */
void fmv_init(void);
void fmv_sector_tick(void);         /* after CDFM delivered a sector */
void fmv_field(void);               /* once per display field */
int  fmv_line(int y, uint32_t *out768);   /* motion video plane line (studio RGB); 0 = off */
void fmv_audio_sample(int64_t idx, int *l, int *r);
int  fmv_setstat(int is_audio, uint32_t code);
int  fmv_getstat(int is_audio, uint32_t code);

/* ---- video (UCM) */
void video_init(void);
int  ucm_setstat(uint32_t code);
int  ucm_getstat(uint32_t code);
void video_field(void);             /* run display program for one field, render */
extern uint32_t *video_fb;          /* 32bpp host framebuffer */
extern int video_w, video_h;

/* ---- input */
typedef struct {
    int dx, dy;         /* relative motion this field (thumbpad) */
    int b1, b2, b3;
    int x, y;           /* absolute pointer position */
    int quit;
} InputState;
extern InputState input;
int  ptr_setstat(uint32_t code);
int  ptr_getstat(uint32_t code);

/* ---- host platform */
int  host_init(void);
void host_present(const uint32_t *fb, int w, int h);   /* host_field + host_show + pacing */
void host_field(const uint32_t *fb, int w, int h);     /* a field was emulated: count, dump */
void host_show(const uint32_t *fb, int w, int h);      /* display a picture */
int  host_turbo(void);
void host_dump_picture(const uint32_t *fb, int w, int h, unsigned long long tag);
void host_poll(void);
double host_time(void);
void host_sleep_until(double t);
void host_audio_init(int rate);
void host_audio_push(const int16_t *stereo, int frames);
int  host_audio_queued(void);

/* paths */
extern char g_data_dir[512];

/* ---- frame loop (frame.c): one display field per iteration, with
   run-ahead, save states, hotkeys and the on-screen display */
extern int g_ahead;                 /* emulating a run-ahead field: no host output */
extern int g_runahead;              /* fields of run-ahead (0 = off) */
extern int g_interp_sprites;        /* sprite interpolation on */
extern int g_invincible;            /* player invincibility cheat */
extern int g_render_skip;           /* this field is not shown: skip composing pixels */
void frame_field_done(void);        /* video_field() finished a field */
void frame_loop(void);
void frame_present_nested(void);
int  frame_field_pending(void);    /* a field completed inside a nested run (F$Wait) */

/* ---- save states (state.c) */
typedef struct {
    uint8_t *buf;
    size_t len, cap, pos;
    int loading;
    int fail;
} SState;
void ss_bytes(SState *s, void *p, size_t n);
#define SS(s, v) ss_bytes((s), &(v), sizeof(v))
void ss_array(SState *s, void **pp, size_t elem, uint32_t *count);   /* malloc'd array */
int  state_save_mem(SState *s);
int  state_load_mem(SState *s);
int  state_save_file(int slot);
int  state_load_file(int slot);
int  state_slot_exists(int slot);
void os9_state(SState *s);
void cdfm_state(SState *s);
void video_state(SState *s);
void audio_state(SState *s);
void fmv_state(SState *s);
void sprites_state(SState *s);
void sprites_reset(void);
void sprites_field_shown(void);
int  sprites_render(uint32_t *dst, double f);
uint32_t mem_high_water(void);
uint32_t os9_main_a6(void);
unsigned video_field_count(void);

/* ---- host extras */
int  host_take_hotkey(void);        /* queued F-key presses (VK code) or 0 */
void host_osd(const char *fmt, ...);
void host_osd_draw(uint32_t *fb, int w, int h);
const char *host_exe_dir(void);
