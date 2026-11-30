/* Entry point: load the disc, set up the HLE OS and run the recompiled game. */
#include "recomp.h"
#include "runtime.h"
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "find_image.inc"
#include "game_config.h"
#include "version.h"
#ifdef _WIN32
#include <commdlg.h>
#pragma comment(lib, "comdlg32.lib")
#endif

int log_level = 1;
static FILE *logfp;
extern int g_headless, g_dump_frames, g_max_frames;

void logf_(int lvl, const char *fmt, ...) {
    (void)lvl;
    if (g_ahead && lvl > 0) return;     /* run-ahead fields are replayed for real */
    va_list ap;
    char buf[1024];
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    fprintf(stderr, "%s\n", buf);
    if (logfp) { fprintf(logfp, "%s\n", buf); fflush(logfp); }
}

void fatal(const char *fmt, ...) {
    va_list ap;
    char buf[1024];
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    logf_(0, "FATAL: %s", buf);
    logf_(0, "  pc=%06x d=%08x %08x %08x %08x %08x %08x %08x %08x", m68k.pc,
          D(0), D(1), D(2), D(3), D(4), D(5), D(6), D(7));
    logf_(0, "  a=%08x %08x %08x %08x %08x %08x %08x %08x",
          A(0), A(1), A(2), A(3), A(4), A(5), A(6), A(7));
    /* crude 68k stack backtrace: print code addresses found on the stack */
    for (int i = 0; i < 64; i++) {
        uint32_t v = RL(A(7) + i * 4);
        if (v >= recomp_code_lo && v < recomp_code_hi)
            logf_(0, "  stack+%03x: %06x (%s)", i * 4, v, func_name(v));
    }
    {
        char rp[600];
        snprintf(rp, sizeof rp, "%s/ramdump.bin", g_data_dir);
        FILE *rf = fopen(rp, "wb");
        if (rf) { fwrite(RAM, 1, MEM_SIZE, rf); fclose(rf); }
    }
#ifdef _WIN32
    if (!g_headless) {
        MessageBoxA(NULL, buf, "Recomp fatal error", MB_ICONERROR);
    }
#endif
    exit(1);
}

static int file_exists(const char *p) {
    FILE *f = fopen(p, "rb");
    if (f) { fclose(f); return 1; }
    return 0;
}

/* ---------------------------------------------------------------- portable config
   xmascrisis.ini next to the executable (written by the installer or by
   the first-run file picker):  rom=<path to .cue or .bin>, runahead=N,
   interp_sprites=0/1, update_check=0/1, update_token=<GitHub token> */
static char cfg_rom[1024];
static int cfg_update = 1;
static char cfg_token[256];

static void ini_path(char *out, size_t n) { snprintf(out, n, "%s\\" GAME_EXE_NAME ".ini", exe_dir); }

static void load_ini(void) {
    char p[700];
    ini_path(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return;
    char line[1200];
    while (fgets(line, sizeof line, f)) {
        char *e = line + strlen(line);
        while (e > line && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ')) *--e = 0;
        char *v = strchr(line, '=');
        if (!v) continue;
        *v++ = 0;
        if (!_stricmp(line, "rom")) snprintf(cfg_rom, sizeof cfg_rom, "%s", v);
        else if (!_stricmp(line, "runahead") && g_runahead < 0) g_runahead = atoi(v);
        else if (!_stricmp(line, "interp_sprites")) g_interp_sprites = atoi(v) != 0;
        else if (!_stricmp(line, "update_check")) cfg_update = atoi(v) != 0;
        else if (!_stricmp(line, "update_token")) snprintf(cfg_token, sizeof cfg_token, "%s", v);
    }
    fclose(f);
}

/* rewrite the ini with rom= updated, keeping the other lines */
static void save_ini_rom(const char *rom) {
    char p[700], old[64 * 1024] = "";
    ini_path(p, sizeof p);
    FILE *f = fopen(p, "r");
    size_t n = 0;
    if (f) {
        char line[1200];
        while (fgets(line, sizeof line, f))
            if (_strnicmp(line, "rom=", 4) && n + strlen(line) < sizeof old - 1) { strcpy(old + n, line); n += strlen(line); }
        fclose(f);
    }
    f = fopen(p, "w");
    if (!f) return;
    fprintf(f, "rom=%s\n%s", rom, old);
    fclose(f);
}

#ifdef _WIN32
/* first run without a configured disc image: ask for it */
static int pick_image(char *out, size_t n) {
    char file[1024] = "";
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.lpstrFilter = "CD-i disc image (*.cue;*.bin)\0*.cue;*.bin\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = sizeof file;
    ofn.lpstrTitle = "Select the " GAME_TITLE " disc image (.cue or .bin)";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameA(&ofn)) return -1;
    snprintf(out, n, "%s", file);
    return 0;
}
#endif

int check_for_update(const char *token);    /* update.c */

int main(int argc, char **argv) {
    const char *img_arg = NULL;
    int no_update = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--headless")) g_headless = 1;
        else if (!strcmp(argv[i], "--trace")) log_level = 2;
        else if (!strcmp(argv[i], "--trace3")) log_level = 3;
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) g_dump_frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc) g_max_frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--aspect") || !strcmp(argv[i], "--filter") || !strcmp(argv[i], "--size")) {
            extern void host_video_option(const char *, const char *);
            if (i + 1 < argc) { host_video_option(argv[i], argv[i + 1]); i++; }
        }
        else if (!strcmp(argv[i], "--fullscreen") || !strcmp(argv[i], "--windowed") || !strcmp(argv[i], "--gdi")) {
            extern void host_video_option(const char *, const char *);
            host_video_option(argv[i], NULL);
        }
        else if (!strcmp(argv[i], "--dumpdcp") && i + 1 < argc) { extern int g_dump_dcp; g_dump_dcp = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--dumpram") && i + 1 < argc) { extern int g_dump_ram; g_dump_ram = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--interp")) { extern int g_interp_all; g_interp_all = 1; }
        else if (!strcmp(argv[i], "--runahead") && i + 1 < argc) g_runahead = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--no-interp-sprites")) g_interp_sprites = 0;
        else if (!strcmp(argv[i], "--dump-interp") && i + 1 < argc) { extern int g_dump_interp; g_dump_interp = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--invincible")) g_invincible = 1;
        else if (!strcmp(argv[i], "--no-update")) no_update = 1;
        else if (!strcmp(argv[i], "--update-test")) { extern int g_update_test; g_update_test = 1; }
        else if (!strcmp(argv[i], "--save-at") && i + 1 < argc) { extern int g_save_at, g_save_at_slot; sscanf(argv[++i], "%d:%d", &g_save_at, &g_save_at_slot); }
        else if (!strcmp(argv[i], "--load") && i + 1 < argc) { extern int g_load_slot; g_load_slot = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--portable")) { /* always portable: everything lives next to the exe */ }
        else if (!strcmp(argv[i], "--version")) { printf("%s %s\n", GAME_TITLE, APP_VERSION); return 0; }
        else if (!strcmp(argv[i], "--fuzz") && i + 1 < argc) { extern int g_fuzz; g_fuzz = atoi(argv[++i]); }
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) { extern void host_wav_open(const char *); host_wav_open(argv[++i]); }
        else if (!strcmp(argv[i], "--script") && i + 1 < argc) { extern void host_set_script(const char *); host_set_script(argv[++i]); }
        else img_arg = argv[i];
    }
    init_exe_dir();
    setup_data_dir();
    {
        char lp[600];
        snprintf(lp, sizeof lp, "%s/recomp.log", g_data_dir);
        logfp = fopen(lp, "w");
    }
    LOG("%s %s", GAME_TITLE, APP_VERSION);
    load_ini();
    { extern int g_update_test;
      if (g_update_test) { check_for_update(cfg_token[0] ? cfg_token : getenv("XMASCRISIS_GH_TOKEN")); return 0; } }
    if (!g_headless && !no_update && cfg_update)
        check_for_update(cfg_token[0] ? cfg_token : getenv("XMASCRISIS_GH_TOKEN"));
    char img[1024];
    /* the command line, then rom= in the ini, then rom\ next to the program */
    int found = find_image(img_arg ? img_arg : (cfg_rom[0] ? cfg_rom : NULL), img, sizeof img);
    if (found && !img_arg && cfg_rom[0]) found = find_image(NULL, img, sizeof img);
#ifdef _WIN32
    while (found && !g_headless) {
        char picked[1024];
        if (pick_image(picked, sizeof picked)) break;
        found = find_image(picked, img, sizeof img);
        if (!found) save_ini_rom(picked);
        else MessageBoxA(NULL, "That file is not a CD-i disc image (raw 2352-byte sectors).", GAME_TITLE, MB_ICONWARNING);
    }
#endif
    if (found) {
        fatal("Could not find the " GAME_TITLE " disc image.\n\n"
              "Set rom= in " GAME_EXE_NAME ".ini next to the program, put the .bin/.cue in a 'rom' folder "
              "next to it, or pass the path to the .cue or .bin as an argument.");
    }
    LOG("disc image: %s", img);
    if (disc_open(img)) fatal("failed to open disc image %s", img);

    RAM = (uint8_t *)calloc(MEM_SIZE + 16, 1);
    cpu_init();
    os9_init();
    host_init();
    video_init();
    audio_init();
    fmv_init();
    cdfm_init();
    fmv_init();
    sched_init();

    const DiscFile *df = disc_find(MAIN_MODULE);
    if (!df) fatal("program module '%s' not found on the disc (is this the right game?)", MAIN_MODULE);
    uint8_t *mod; uint32_t len;
    disc_read_file(df, &mod, &len);
    os9_load_main_module(mod, len);
    free(mod);
    sched_init();

    frame_loop();
    return 0;
}

const char *host_exe_dir(void) { return exe_dir; }
