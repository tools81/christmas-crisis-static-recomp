/* CD-i Digital Video (FMV cartridge) driver HLE: MPEG-1 video (/mv) and
   MPEG-1 audio (/ma).

   The game plays a real-time file with CDFM SS_Play.  MPEG video sectors go
   to a ring of PCLs that it passes to MV_Play (mv_cdplay), MPEG audio sectors
   to a second ring passed to MA_Play.  Each sector holds one MPEG-1 system
   stream pack.  The driver takes every PCL that CDFM has filled, clears it
   for reuse, demultiplexes the pack and decodes it with pl_mpeg.

   Timing follows the MPEG system target decoder: the SCR of the first pack is
   tied to the emulated time it arrived, and every picture and audio frame is
   presented at its PTS on that clock.  Events (MV_Trigger) and the play
   status blocks are reported with signals as the real driver does.

   Function codes come from the game's library wrappers (mv_* / ma_*):
   SetStat $100-$116 video, $11E-$128 audio; GetStat $130-$132 video
   create/info/status, $138-$13A audio create/status/info. */
#include "recomp.h"
#include "runtime.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define PL_MPEG_IMPLEMENTATION
#include "third_party/pl_mpeg.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#define E_UNKSVC 0xD0
#define E_PARAM  0x600      /* the library's own "bad parameter" code */

/* MV_Trigger event bits, as the game's signal handler reads them */
#define EV_ERR0    0x0001
#define EV_PIC     0x0002   /* a new picture is displayed */
#define EV_EOS     0x0040   /* end of the video sequence */
#define EV_ERR8    0x0100

/* ---------------------------------------------------------------- clock */
/* stream time (seconds, SCR/PTS) <-> emulated cycles; shared by video and
   audio because they come from one interleaved file */
static struct {
    int valid;
    double scr0;
    int64_t cyc0;
} clk;

/* MPEG system time is 33 bits of 90 kHz and wraps after ~26.5 hours */
#define TS_WRAP (8589934592.0 / 90000.0)

static int64_t stream_to_cyc(double t) {
    double d = t - clk.scr0;
    if (d < -TS_WRAP / 2) d += TS_WRAP;
    if (d > TS_WRAP / 2) d -= TS_WRAP;
    return clk.cyc0 + (int64_t)(d * CPU_IPS);
}

/* ---------------------------------------------------------------- streams */
typedef struct {
    plm_buffer_t *in;        /* system stream packs as they arrive */
    plm_demux_t *demux;
    plm_buffer_t *es;        /* elementary stream (owned and freed by the decoder) */
    int ended;               /* ISO end code seen */
    double first_pts;        /* PTS of the first elementary packet */
} Stream;

static void stream_free(Stream *s) {
    if (s->demux) plm_demux_destroy(s->demux);
    if (s->in) plm_buffer_destroy(s->in);
    memset(s, 0, sizeof *s);
}

static void stream_init(Stream *s) {
    stream_free(s);
    /* ring buffers: consumed data is discarded, so the decoder state stays
       small (save states and run-ahead copy it every field) */
    s->in = plm_buffer_create_with_capacity(64 * 1024);
    s->demux = plm_demux_create(s->in, 0);
    s->es = plm_buffer_create_with_capacity(256 * 1024);
    s->first_pts = -1;
}

/* push one sector payload; packets of the wanted type go to the ES buffer */
static void stream_push(Stream *s, const uint8_t *data, uint32_t len, int want_type) {
    plm_buffer_write(s->in, (uint8_t *)data, len);
    for (;;) {
        plm_packet_t *p = plm_demux_decode(s->demux);
        if (!p) break;
        if (!clk.valid) {
            clk.valid = 1;
            clk.scr0 = s->demux->system_clock_ref;
            clk.cyc0 = m68k.cyc;
            TRACE("fmv: clock anchored scr %.3f at cyc %lld", clk.scr0, (long long)clk.cyc0);
        }
        if (p->type != want_type) continue;
        if (s->first_pts < 0 && p->pts != PLM_PACKET_INVALID_TS) s->first_pts = p->pts;
        plm_buffer_write(s->es, p->data, p->length);
    }
    /* the ISO 11172 end code closes this stream */
    for (uint32_t i = 0; i + 4 <= len; i++) {
        if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1 && data[i + 3] == 0xB9) {
            if (!s->ended) {
                s->ended = 1;
                plm_buffer_signal_end(s->es);
                /* everything is in the buffer now: let the decoder finish the
                   last picture without waiting for another start code */
                s->es->has_ended = TRUE;
            }
            break;
        }
    }
}

/* take every filled PCL of a ring, starting at *cur.  Returns sectors taken. */
static int consume_pcls(uint32_t *cur, Stream *s, int want_type) {
    int n = 0;
    while (*cur && n < 64) {
        uint32_t pcl = *cur;
        if (!(RB(pcl) & 1)) break;
        uint32_t buf = RL(pcl + 10), cnt = RL(pcl + 24);
        if (buf && cnt) {
            uint8_t tmp[4 * 2324];
            uint32_t k = cnt > sizeof tmp ? (uint32_t)sizeof tmp : cnt;
            for (uint32_t i = 0; i < k; i++) tmp[i] = RB(buf + i);
            stream_push(s, tmp, k, want_type);
        }
        WB(pcl, 0);
        WL(pcl + 24, 0);
        *cur = RL(pcl + 6);
        n++;
    }
    return n;
}

static void status_done(uint32_t blk, int pid, uint16_t err) {
    if (!blk) return;
    WB(blk, RB(blk) | 0x80);
    uint16_t sig = RW(blk + 2);
    if (err) WW(blk + 2, err);
    if (sig) sig_send_pid(pid, sig);
}

/* ---------------------------------------------------------------- video */
#define PIC_MAXW 768
#define PIC_MAXH 576

static struct {
    int path;               /* OS-9 path number of /mv (for logs) */
    int created;
    int playing, paused;
    int64_t pause_cyc;
    int pid;
    uint32_t pcl, status;
    uint16_t trig_base, trig_mask;
    Stream st;
    plm_video_t *dec;
    plm_frame_t *pending;   /* decoded, waiting for its presentation time */
    int frames_shown;
    int eos_sent;
    double fps;
    /* display */
    int shown;
    int pos_x, pos_y;                       /* screen position, high-res units */
    int win_x, win_y, win_w, win_h;         /* source window, high-res units */
    uint32_t border;                        /* studio-range RGB */
    int have_pic;
    int pic_w, pic_h;
    uint32_t *pic;                          /* studio-range RGB, pic_w * pic_h */
    uint32_t info;                          /* MV_Info block in emulated memory */
} mv;

static void mv_signal(uint16_t ev) {
    if (!(mv.trig_mask & ev)) return;
    sig_send_pid(mv.pid, (uint32_t)(mv.trig_base | ev));
}

static FORCEINLINE int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static void mv_store_frame(plm_frame_t *f) {
    int w = (int)f->width, h = (int)f->height;
    if (w > PIC_MAXW) w = PIC_MAXW;
    if (h > PIC_MAXH) h = PIC_MAXH;
    if (!mv.pic) mv.pic = (uint32_t *)calloc(PIC_MAXW * PIC_MAXH, 4);
    mv.pic_w = w; mv.pic_h = h;
    int yw = (int)f->y.width, cw = (int)f->cb.width;
    for (int y = 0; y < h; y++) {
        const uint8_t *Y = f->y.data + y * yw;
        const uint8_t *Cb = f->cb.data + (y >> 1) * cw;
        const uint8_t *Cr = f->cr.data + (y >> 1) * cw;
        uint32_t *o = mv.pic + y * w;
        for (int x = 0; x < w; x++) {
            /* Y'CbCr (studio range) to studio-range R'G'B', which is what the
               display compositor works in */
            int yy = Y[x], cb = Cb[x >> 1] - 128, cr = Cr[x >> 1] - 128;
            /* BT.601 with the 219/224 luma/chroma excursion ratio, in 1/1024 */
            int r = yy + ((cr * 1371) >> 10);
            int g = yy - ((cb * 337 + cr * 698) >> 10);
            int b = yy + ((cb * 1732) >> 10);
            o[x] = ((uint32_t)clamp255(r) << 16) | ((uint32_t)clamp255(g) << 8) | (uint32_t)clamp255(b);
        }
    }
    mv.have_pic = 1;
    if (mv.info) WL(mv.info + 18, ((uint32_t)(w * 2) << 16) | (uint32_t)(h * 2));
}

static void mv_stop(void) {
    mv.playing = 0;
    mv.paused = 0;
    mv.pending = NULL;
    if (mv.dec) { plm_video_destroy(mv.dec); mv.dec = NULL; }
    stream_free(&mv.st);
}

static void mv_start(uint32_t pcl, uint32_t status) {
    mv_stop();
    stream_init(&mv.st);
    mv.dec = plm_video_create_with_buffer(mv.st.es, 1);
    mv.pcl = pcl;
    mv.status = status;
    mv.pid = os9_cur_pid();
    mv.playing = 1;
    mv.frames_shown = 0;
    mv.eos_sent = 0;
    mv.fps = 25.0;
    clk.valid = 0;
    if (status) WB(status, 0);
}

/* ---------------------------------------------------------------- audio */
#define ARING (44100 * 8)
static struct {
    int path, created;
    int playing, paused;
    int pid;
    uint32_t pcl, status;
    uint16_t trig_base, trig_mask;
    Stream st;
    plm_audio_t *dec;
    int rate;
    /* decoded samples waiting for output */
    int16_t *ring;          /* stereo */
    int rd, wr;
    int64_t head_idx;       /* output sample index of ring[rd] (-1: not placed yet) */
    int64_t frames_decoded;
    double gain[4];         /* LL, LR, RR, RL */
    uint32_t info;
    int ended_sent;
} ma;

static int aring_count(void) { return (ma.wr - ma.rd + ARING) % ARING; }

static void ma_stop(void) {
    ma.playing = 0;
    ma.paused = 0;
    if (ma.dec) { plm_audio_destroy(ma.dec); ma.dec = NULL; }
    stream_free(&ma.st);
    ma.rd = ma.wr = 0;
    ma.head_idx = -1;
}

static void ma_start(uint32_t pcl, uint32_t status) {
    ma_stop();
    stream_init(&ma.st);
    ma.dec = plm_audio_create_with_buffer(ma.st.es, 1);
    ma.pcl = pcl;
    ma.status = status;
    ma.pid = os9_cur_pid();
    ma.playing = 1;
    ma.frames_decoded = 0;
    ma.ended_sent = 0;
    if (!mv.playing) clk.valid = 0;
    if (status) WB(status, 0);
}

static double atten_gain(int a) {
    if (a >= 0x80) return 0.0;
    return pow(10.0, -a * 0.5 / 20.0);     /* 0.5 dB steps */
}

static void ma_set_atten(uint32_t v) {
    ma.gain[0] = atten_gain((v >> 24) & 0xFF);   /* L -> L */
    ma.gain[1] = atten_gain((v >> 16) & 0xFF);   /* L -> R */
    ma.gain[2] = atten_gain((v >> 8) & 0xFF);    /* R -> R */
    ma.gain[3] = atten_gain(v & 0xFF);           /* R -> L */
}

static int64_t cyc_to_sample(int64_t cyc) { return cyc * 44100 / CPU_IPS; }

static int ma_more;      /* the last ma_decode() stopped with frames still to decode */
static int ma_has_more(void) { return ma_more; }

static void ma_decode(void) {
    if (!ma.dec) return;
    for (;;) {
        ma_more = 1;
        if (aring_count() > ARING - 2 * PLM_AUDIO_SAMPLES_PER_FRAME) break;
        plm_samples_t *s = plm_audio_decode(ma.dec);
        if (!s) { ma_more = 0; break; }
        if (ma.head_idx < 0 && aring_count() == 0) {
            /* place the first frame at its PTS */
            double pts = ma.st.first_pts >= 0 ? ma.st.first_pts : (clk.valid ? clk.scr0 : 0);
            int64_t at = clk.valid ? stream_to_cyc(pts) : m68k.cyc;
            if (at < m68k.cyc) at = m68k.cyc;
            ma.head_idx = cyc_to_sample(at);
            ma.rate = plm_audio_get_samplerate(ma.dec);
        }
        for (unsigned i = 0; i < s->count; i++) {
            float l = s->interleaved[i * 2], r = s->interleaved[i * 2 + 1];
            int li = (int)(l * 32767.0f), ri = (int)(r * 32767.0f);
            ma.ring[ma.wr * 2] = (int16_t)(li < -32768 ? -32768 : li > 32767 ? 32767 : li);
            ma.ring[ma.wr * 2 + 1] = (int16_t)(ri < -32768 ? -32768 : ri > 32767 ? 32767 : ri);
            ma.wr = (ma.wr + 1) % ARING;
        }
        ma.frames_decoded++;
    }
}

/* called by the mixer for every output sample (44.1 kHz) */
void fmv_audio_sample(int64_t idx, int *l, int *r) {
    *l = *r = 0;
    if (ma.paused || ma.head_idx < 0) return;
    if (idx < ma.head_idx) return;
    /* late: drop what should already have played */
    while (idx > ma.head_idx && aring_count()) { ma.rd = (ma.rd + 1) % ARING; ma.head_idx++; }
    if (!aring_count()) { ma.head_idx = idx + 1; return; }     /* underrun: gap */
    int sl = ma.ring[ma.rd * 2], sr = ma.ring[ma.rd * 2 + 1];
    ma.rd = (ma.rd + 1) % ARING;
    ma.head_idx++;
    *l = (int)(sl * ma.gain[0] + sr * ma.gain[3]);
    *r = (int)(sr * ma.gain[2] + sl * ma.gain[1]);
}

/* ---------------------------------------------------------------- ticks */
/* after each CD sector period: take the sectors CDFM delivered */
void fmv_sector_tick(void) {
    if (mv.playing) consume_pcls(&mv.pcl, &mv.st, PLM_DEMUX_PACKET_VIDEO_1);
    if (ma.playing) {
        consume_pcls(&ma.pcl, &ma.st, PLM_DEMUX_PACKET_AUDIO_1);
        ma_decode();
    }
}

/* every display field: present pictures that are due */
void fmv_field(void) {
    if (ma.playing) {
        ma_decode();
        if (ma.st.ended && ma.dec && !aring_count() && !ma.ended_sent && !ma_has_more()) {
            ma.ended_sent = 1;
            ma.playing = 0;
            TRACE("fmv: audio play complete (%lld frames)", (long long)ma.frames_decoded);
            status_done(ma.status, ma.pid, 0);
        }
    }
    if (!mv.playing || mv.paused || !mv.dec) return;
    for (int guard = 0; guard < 4; guard++) {
        if (!mv.pending) {
            mv.pending = plm_video_decode(mv.dec);
            if (!mv.pending) {
                if (mv.st.ended && !mv.eos_sent) {
                    mv.eos_sent = 1;
                    mv.playing = 0;
                    LOG("fmv: end of sequence after %d pictures", mv.frames_shown);
                    mv_signal(EV_EOS);
                    status_done(mv.status, mv.pid, 0);
                }
                return;
            }
            if (plm_video_get_framerate(mv.dec) > 0) mv.fps = plm_video_get_framerate(mv.dec);
        }
        double t0 = mv.st.first_pts >= 0 ? mv.st.first_pts : (clk.valid ? clk.scr0 : 0);
        double t = t0 + mv.frames_shown / mv.fps;
        int64_t due = clk.valid ? stream_to_cyc(t) : m68k.cyc;
        if (m68k.cyc < due) return;
        mv_store_frame(mv.pending);
        mv.pending = NULL;
        mv.frames_shown++;
        mv_signal(EV_PIC);
    }
}

/* ---------------------------------------------------------------- display */
/* studio-range RGB of the motion video plane for screen line y (768 wide);
   returns 0 when the plane is not visible */
int fmv_line(int y, uint32_t *out) {
    if (!mv.shown || !mv.created) return 0;
    for (int x = 0; x < 768; x++) out[x] = mv.border;
    if (!mv.have_pic) return 1;
    int uy = y * 2 - mv.pos_y + mv.win_y;           /* source row in units */
    if (uy < mv.win_y || uy >= mv.win_y + mv.win_h) return 1;
    int py = uy / 2;
    if (py < 0 || py >= mv.pic_h) return 1;
    const uint32_t *src = mv.pic + py * mv.pic_w;
    for (int x = 0; x < 768; x++) {
        int ux = x - mv.pos_x + mv.win_x;
        if (ux < mv.win_x || ux >= mv.win_x + mv.win_w) continue;
        int px = ux / 2;
        if (px >= 0 && px < mv.pic_w) out[x] = src[px];
    }
    return 1;
}

/* ---------------------------------------------------------------- API */
void fmv_init(void) {
    memset(&mv, 0, sizeof mv);
    memset(&ma, 0, sizeof ma);
    ma.ring = (int16_t *)calloc(ARING * 2, sizeof(int16_t));
    ma.head_idx = -1;
    ma_set_atten(0x00800080);
    mv.border = 0x101010;
    mv.win_w = 768; mv.win_h = 576;
}

static void log_once(const char *what, uint32_t code) {
    static uint32_t seen[64];
    static int n;
    for (int i = 0; i < n; i++) if (seen[i] == code) return;
    if (n < 64) seen[n++] = code;
    LOG("fmv: %s %x (d2=%x d3=%x d4=%x d5=%x) not implemented", what, code, D(2), D(3), D(4), D(5));
}

int fmv_getstat(int is_audio, uint32_t code) {
    switch (code) {
    case 0x130: /* MV_Create */
        mv.created = 1;
        if (!mv.info) mv.info = mem_alloc(64, NULL);
        WL(mv.info + 18, ((uint32_t)(368 * 2) << 16) | (272 * 2));
        D(0) = 1;
        TRACE("MV_Create flags %x -> map 1", D(2));
        return 0;
    case 0x131: /* MV_Info */
        if (!mv.info) mv.info = mem_alloc(64, NULL);
        A(0) = mv.info;
        return 0;
    case 0x132: /* MV_Status */
        /* the game's status buffers are small stack locals (18 bytes) */
        for (int i = 0; i < 12; i++) WB(A(0) + i, 0);
        WW(A(0), mv.playing ? 1 : 0);
        WL(A(0) + 4, (uint32_t)mv.frames_shown);
        return 0;
    case 0x138: /* MA_Create */
        ma.created = 1;
        if (!ma.info) ma.info = mem_alloc(64, NULL);
        D(0) = 1;
        TRACE("MA_Create %x -> map 1", D(2));
        return 0;
    case 0x139: /* MA_Status */
        /* the game's status buffers are small stack locals (18 bytes) */
        for (int i = 0; i < 12; i++) WB(A(0) + i, 0);
        WW(A(0), ma.playing ? 1 : 0);
        return 0;
    case 0x13A: /* MA_Info */
        if (!ma.info) ma.info = mem_alloc(64, NULL);
        A(0) = ma.info;
        return 0;
    }
    (void)is_audio;
    log_once("getstat", code);
    return E_UNKSVC;
}

int fmv_setstat(int is_audio, uint32_t code) {
    (void)is_audio;
    switch (code) {
    /* ---- video */
    case 0x100: /* MV_Abort */
        TRACE("MV_Abort");
        mv_stop();
        return 0;
    case 0x101: /* MV_BorCol */
        mv.border = D(3) & 0xFFFFFF;
        return 0;
    case 0x103: /* MV_Close */
        mv_stop();
        mv.created = 0;
        mv.shown = 0;
        return 0;
    case 0x105: /* MV_Continue */
        if (mv.paused) {
            int64_t d = m68k.cyc - mv.pause_cyc;
            clk.cyc0 += d;
            if (ma.head_idx >= 0) ma.head_idx += cyc_to_sample(d);
            mv.paused = 0;
        }
        TRACE("MV_Continue %d", D(2));
        return 0;
    case 0x106: /* MV_Freeze */
    case 0x10D: /* MV_Pause */
        if (!mv.paused) { mv.paused = 1; mv.pause_cyc = m68k.cyc; }
        TRACE("MV_%s", code == 0x106 ? "Freeze" : "Pause");
        return 0;
    case 0x107: /* MV_Hide */
        mv.shown = 0;
        return 0;
    case 0x112: /* MV_Show */
        mv.shown = 1;
        return 0;
    case 0x108: /* MV_ImgSize */
    case 0x111: /* MV_SelStrm */
        TRACE("MV_%s d3=%x d4=%x d5=%x", code == 0x108 ? "ImgSize" : "SelStrm", D(3), D(4), D(5));
        return 0;
    case 0x10B: /* MV_Off */
        mv_stop();
        mv.have_pic = 0;
        return 0;
    case 0x10C: /* MV_Org */
        return 0;
    case 0x10E: /* MV_Play */
        TRACE("MV_Play map %d d3=%x d4=%x d5=%x d6=%x d7=%x pcl %06x status %06x",
              D(2), D(3), D(4), D(5), D(6), D(7), A(1), A(4));
        mv_start(A(1), A(4));
        return 0;
    case 0x10F: /* MV_Pos */
        mv.pos_x = (int16_t)(D(3) >> 16);
        mv.pos_y = (int16_t)D(3);
        TRACE("MV_Pos %d,%d", mv.pos_x, mv.pos_y);
        return 0;
    case 0x110: /* MV_Release */
        mv_stop();
        return 0;
    case 0x113: /* MV_Trigger */
        mv.trig_base = (uint16_t)(D(3) & 0xF800);
        mv.trig_mask = (uint16_t)(D(3) & 0x07FF);
        TRACE("MV_Trigger %04x", D(3) & 0xFFFF);
        return 0;
    case 0x114: /* MV_Window */
        mv.win_x = (int16_t)(D(3) >> 16);
        mv.win_y = (int16_t)D(3);
        mv.win_w = (int16_t)(D(4) >> 16);
        mv.win_h = (int16_t)D(4);
        TRACE("MV_Window %d,%d %dx%d", mv.win_x, mv.win_y, mv.win_w, mv.win_h);
        return 0;
    /* ---- audio */
    case 0x11E: /* MA_Abort */
        TRACE("MA_Abort");
        ma_stop();
        return 0;
    case 0x11F: /* MA_Close */
        ma_stop();
        ma.created = 0;
        return 0;
    case 0x120: /* MA_Cntrl: d3 attenuation, d4 stream */
        ma_set_atten(D(3));
        TRACE("MA_Cntrl %08x stream %d", D(3), D(4) & 0xFFFF);
        return 0;
    case 0x121: /* MA_Continue */
        ma.paused = 0;
        return 0;
    case 0x123: /* MA_Pause */
        ma.paused = 1;
        return 0;
    case 0x124: /* MA_Play */
        TRACE("MA_Play map %d d3=%x d4=%x d6=%x d7=%x pcl %06x status %06x",
              D(2), D(3), D(4), D(6), D(7), A(1), A(4));
        ma_start(A(1), A(4));
        return 0;
    case 0x125: /* MA_Release */
        ma_stop();
        return 0;
    case 0x126: /* MA_Trigger */
        ma.trig_base = (uint16_t)(D(3) & 0xF800);
        ma.trig_mask = (uint16_t)(D(3) & 0x07FF);
        return 0;
    }
    log_once("setstat", code);
    return 0;
}

/* ---------------------------------------------------------------- save states
   pl_mpeg objects are rebuilt on load: plain fields are copied, pointers are
   stored as offsets into the blocks they point into. */
static void buf_state(SState *s, plm_buffer_t **pb) {
    int have = *pb != NULL;
    SS(s, have);
    if (!have) { if (s->loading) *pb = NULL; return; }
    plm_buffer_t *b;
    if (s->loading) b = *pb = plm_buffer_create_with_capacity(64 * 1024);
    else b = *pb;
    size_t cap = b->capacity;
    SS(s, cap);
    SS(s, b->bit_index); SS(s, b->length); SS(s, b->total_size);
    SS(s, b->discard_read_bytes); SS(s, b->has_ended); SS(s, b->mode);
    if (s->loading) {
        if (cap < 16 || b->length > cap) { s->fail = 1; b->length = 0; return; }
        uint8_t *nb = (uint8_t *)realloc(b->bytes, cap);
        if (!nb) { s->fail = 1; return; }
        b->bytes = nb;
        b->capacity = cap;
    }
    ss_bytes(s, b->bytes, b->length);
}

static void packet_state(SState *s, plm_packet_t *p, plm_buffer_t *b) {
    SS(s, p->type); SS(s, p->pts); SS(s, p->length);
    int64_t off = (!s->loading && p->data && b) ? (int64_t)(p->data - b->bytes) : -1;
    SS(s, off);
    if (s->loading) p->data = (off >= 0 && b) ? b->bytes + off : NULL;
}

static void stream_state(SState *s, Stream *st) {
    SS(s, st->ended);
    SS(s, st->first_pts);
    buf_state(s, &st->in);
    int have = st->demux != NULL;
    SS(s, have);
    if (!have) { if (s->loading) st->demux = NULL; return; }
    plm_demux_t *d;
    if (s->loading) {
        if (!st->in) { s->fail = 1; return; }
        /* plm_demux_create() probes the buffer: let it see an empty one */
        size_t keep_len = st->in->length, keep_bit = st->in->bit_index;
        st->in->length = 0;
        st->in->bit_index = 0;
        d = st->demux = plm_demux_create(st->in, 0);
        st->in->length = keep_len;
        st->in->bit_index = keep_bit;
    } else d = st->demux;
    SS(s, d->system_clock_ref); SS(s, d->last_file_size); SS(s, d->last_decoded_pts);
    SS(s, d->start_time); SS(s, d->duration); SS(s, d->start_code);
    SS(s, d->has_pack_header); SS(s, d->has_system_header); SS(s, d->has_headers);
    SS(s, d->num_audio_streams); SS(s, d->num_video_streams);
    packet_state(s, &d->current_packet, st->in);
    packet_state(s, &d->next_packet, st->in);
}

static size_t video_frames_size(plm_video_t *v) {
    return ((size_t)v->luma_width * v->luma_height + 2 * (size_t)v->chroma_width * v->chroma_height) * 3;
}

static void frame_ptrs(SState *s, plm_video_t *v, plm_frame_t *f) {
    int64_t o[3] = {-1, -1, -1};
    if (!s->loading && v->frames_data) {
        o[0] = f->y.data ? (int64_t)(f->y.data - v->frames_data) : -1;
        o[1] = f->cr.data ? (int64_t)(f->cr.data - v->frames_data) : -1;
        o[2] = f->cb.data ? (int64_t)(f->cb.data - v->frames_data) : -1;
    }
    ss_bytes(s, o, sizeof o);
    if (s->loading) {
        f->y.data = (o[0] >= 0 && v->frames_data) ? v->frames_data + o[0] : NULL;
        f->cr.data = (o[1] >= 0 && v->frames_data) ? v->frames_data + o[1] : NULL;
        f->cb.data = (o[2] >= 0 && v->frames_data) ? v->frames_data + o[2] : NULL;
    }
}

/* the video decoder owns the elementary stream buffer; *pending may point at
   one of its three frames */
static void video_dec_state(SState *s, plm_video_t **pv, Stream *st, plm_frame_t **pending) {
    int have = *pv != NULL;
    SS(s, have);
    if (!have) { if (s->loading) { *pv = NULL; *pending = NULL; } return; }
    plm_buffer_t *es = s->loading ? NULL : (*pv)->buffer;
    buf_state(s, &es);
    plm_video_t *v;
    if (s->loading) {
        v = *pv = (plm_video_t *)calloc(1, sizeof(plm_video_t));
        ss_bytes(s, v, sizeof *v);
        v->buffer = es;
        v->destroy_buffer_when_done = 1;
        st->es = es;
        v->frames_data = NULL;
    } else {
        v = *pv;
        ss_bytes(s, v, sizeof *v);
    }
    int hasframes = s->loading ? 0 : (v->has_sequence_header && v->frames_data);
    SS(s, hasframes);
    if (hasframes) {
        size_t n = video_frames_size(v);
        if (s->loading) v->frames_data = (uint8_t *)malloc(n);
        if (!v->frames_data) { s->fail = 1; v->has_sequence_header = 0; return; }
        ss_bytes(s, v->frames_data, n);
    } else if (s->loading) v->has_sequence_header = 0;
    frame_ptrs(s, v, &v->frame_current);
    frame_ptrs(s, v, &v->frame_forward);
    frame_ptrs(s, v, &v->frame_backward);
    int pi = -1;
    if (!s->loading && *pending) {
        if (*pending == &v->frame_current) pi = 0;
        else if (*pending == &v->frame_forward) pi = 1;
        else if (*pending == &v->frame_backward) pi = 2;
    }
    SS(s, pi);
    if (s->loading)
        *pending = pi == 0 ? &v->frame_current : pi == 1 ? &v->frame_forward : pi == 2 ? &v->frame_backward : NULL;
}

static void audio_dec_state(SState *s, plm_audio_t **pa, Stream *st) {
    int have = *pa != NULL;
    SS(s, have);
    if (!have) { if (s->loading) *pa = NULL; return; }
    plm_buffer_t *es = s->loading ? NULL : (*pa)->buffer;
    buf_state(s, &es);
    plm_audio_t *a;
    int16_t alloc_idx[2][32];
    if (!s->loading) {
        a = *pa;
        for (int c = 0; c < 2; c++)
            for (int k = 0; k < 32; k++)
                alloc_idx[c][k] = a->allocation[c][k] ? (int16_t)(a->allocation[c][k] - PLM_AUDIO_QUANT_TAB) : -1;
        ss_bytes(s, a, sizeof *a);
    } else {
        a = *pa = (plm_audio_t *)calloc(1, sizeof(plm_audio_t));
        ss_bytes(s, a, sizeof *a);
        a->buffer = es;
        a->destroy_buffer_when_done = 1;
        st->es = es;
    }
    ss_bytes(s, alloc_idx, sizeof alloc_idx);
    if (s->loading) {
        int ntab = (int)(sizeof PLM_AUDIO_QUANT_TAB / sizeof PLM_AUDIO_QUANT_TAB[0]);
        for (int c = 0; c < 2; c++)
            for (int k = 0; k < 32; k++)
                a->allocation[c][k] = (alloc_idx[c][k] >= 0 && alloc_idx[c][k] < ntab) ? &PLM_AUDIO_QUANT_TAB[alloc_idx[c][k]] : NULL;
    }
}

void fmv_state(SState *s) {
    if (s->loading) {
        /* drop the current decoders; everything is rebuilt from the state */
        mv_stop();
        ma_stop();
    }
    SS(s, clk);
    /* video: plain fields, then the objects behind the pointers */
    {
        uint32_t *pic = mv.pic;
        if (s->loading) {
            ss_bytes(s, &mv, sizeof mv);
            memset(&mv.st, 0, sizeof mv.st);
            mv.dec = NULL;
            mv.pending = NULL;
            mv.pic = pic;
        } else ss_bytes(s, &mv, sizeof mv);
        stream_state(s, &mv.st);
        video_dec_state(s, &mv.dec, &mv.st, &mv.pending);
        int havepic = s->loading ? 0 : (mv.have_pic && mv.pic);
        SS(s, havepic);
        if (havepic) {
            if (mv.pic_w * mv.pic_h > PIC_MAXW * PIC_MAXH || mv.pic_w < 0 || mv.pic_h < 0) { s->fail = 1; return; }
            if (!mv.pic) mv.pic = (uint32_t *)calloc(PIC_MAXW * PIC_MAXH, 4);
            ss_bytes(s, mv.pic, (size_t)mv.pic_w * mv.pic_h * 4);
        } else if (s->loading) mv.have_pic = 0;
    }
    /* audio */
    {
        int16_t *ring = ma.ring;
        if (s->loading) {
            ss_bytes(s, &ma, sizeof ma);
            memset(&ma.st, 0, sizeof ma.st);
            ma.dec = NULL;
            ma.ring = ring;
        } else ss_bytes(s, &ma, sizeof ma);
        stream_state(s, &ma.st);
        audio_dec_state(s, &ma.dec, &ma.st);
        /* decoded samples waiting for output */
        int cnt = aring_count();
        SS(s, cnt);
        if (s->loading) {
            if (cnt < 0 || cnt >= ARING) { s->fail = 1; ma.rd = ma.wr = 0; return; }
            ma.rd = 0;
            ma.wr = cnt;
            ss_bytes(s, ma.ring, (size_t)cnt * 4);
        } else {
            for (int i = 0; i < cnt; i++) ss_bytes(s, ma.ring + ((ma.rd + i) % ARING) * 2, 4);
        }
        SS(s, ma_more);
    }
}
