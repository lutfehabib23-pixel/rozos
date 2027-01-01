/* rozsprite — ভিডিও থেকে গেমের চরিত্র (sprite sheet) — rozOS ধাপ ৩৬জ
 *
 *   rozsprite                              জানালা (Start > Graphics > rozsprite)
 *   rozsprite walk.mp4 -a walk -o hero.sprite [--start 1.2] [--end 2.4] [--fps 12] [--once]
 *             [--cell 128] [--colors 32] [--hard] [--no-ai] [--height 0.86]
 *             [--hit F:x,y,w,h] [--hurt F:x,y,w,h] [--event F:name] [--skip F,F]
 *   rozsprite --info hero.sprite
 *   ধাপ ৩৭ট — ভিডিওর বদলে ছবির ফোল্ডার (প্রতি অ্যাকশনে আলাদা ফ্রেম, যেমন ৩D থেকে রেন্ডার করা):
 *   rozsprite frames/walk -a walk -o hero.sprite          এক ফোল্ডার = এক অ্যাকশন (নামের ক্রমে)
 *   rozsprite frames --auto -o hero.sprite --cell 128,256 প্রতিটা ভেতরের ফোল্ডার একটা অ্যাকশন,
 *             দুই মাপে একসাথে: hero-128.sprite আর hero-256.sprite
 *   স্বচ্ছ পটভূমির ছবিতে (PNG alpha) AI লাগে না — ছবির নিজের alpha নেওয়া হয়; রং যেমন ছিল তেমন।
 *
 * কাজের ধাপ (প্রতিটা অ্যাকশনের ভিডিওর জন্য একবার; একই .sprite-এ জমা হয়):
 *   ১. FFmpeg দিয়ে start..end অংশ থেকে fps হারে ফ্রেম, 512x512 (চারপাশে ফাঁকা রেখে)
 *   ২. RobustVideoMatting (ncnn, /usr/share/rozsprite/rvm-opt.*) — প্রতি ফ্রেমের alpha আর রং;
 *      আগের ফ্রেমের স্মৃতি পরের ফ্রেমে যায় (তাই কাঁপে না)। --no-ai: সাদামাটা পটভূমি (কোণের রং)
 *   ৩. alpha পরিষ্কার: সবচেয়ে বড় অংশটুকু (মানুষ) রেখে বাকি দাগ মোছা
 *   ৪. পা = সব ফ্রেমের সবচেয়ে নিচের বিন্দু (লাফে শরীর ওপরে ওঠে), x = বুকের ভরকেন্দ্র (মসৃণ করা)
 *   ৫. মাপ: প্রথম অ্যাকশনে cell-এর 86% = মাঝারি উচ্চতা; পরেরগুলো .sprite-এর scale নেয় —
 *      তাই সব অ্যাকশনে চরিত্র একই মাপের (একই জায়গা থেকে, একই দূরত্বে ভিডিও করো)
 *   ৬. ছোট করা: premultiplied গড় (কিনারায় কালো দাগ পড়ে না); --colors N: সব অ্যাকশনে একই
 *      palette (median cut, .sprite-এ রাখা); --hard: alpha শুধু 0/255 (পিক্সেল-আর্ট)
 *   ৭. NAME-এর sheet (RGBA PNG, এক সারিতে সব ফ্রেম) আর .sprite-এ action/box/event লাইন
 * .sprite ফরম্যাট আর গেমে ব্যবহার: help rozsprite, help rozgame (game_sprite_load)।
 * মডেল: RobustVideoMatting (Lin et al., GPL-3.0) — /usr/share/doc/rozsprite। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <stdarg.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>
#include <dirent.h>
#include <ctype.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
#include <ncnn/c_api.h>
#include <ncnn/ncnn-rozos.h>
#include <zlib.h>
#include "rozgfx.h"
#include "rozui.h"
#include "rozhome.h"                            /* ধাপ ৪২al: নিজের ফোল্ডার */

#define VERSION "1.1.0"   /* ধাপ ৩৭ট: ছবির ফোল্ডার, --auto, --cell 128,256 */
#define WS 512                 /* কাজের মাপ (RVM-এর ইনপুট) */
#define MAXF 48                /* এক অ্যাকশনে সর্বোচ্চ ফ্রেম */
#define MAXBOX 64
#define MAXEV 16
#define MODEL_DIR "/usr/share/rozsprite"
#define GAME_ACTIONS_MAX 32    /* librozgame-এর GAME_SPRITE_ACTIONS — একটা চরিত্রে সর্বোচ্চ অ্যাকশন */

typedef struct { int frame, kind, x, y, w, h, autob; } box_t;   /* frame -1 = সব; kind 0 hurt 1 hit */
typedef struct { int frame; char name[16]; } event_t;

typedef struct job {
    /* ইনপুট */
    char video[512], out[512], action[32];
    double start, end;
    int fps, cell, loop, colors, hard, no_ai;
    float height;
    /* ফল */
    int nframes;
    uint8_t *cellpx[MAXF];     /* cell x cell RGBA (palette-এর আগে) */
    int skip[MAXF];
    float scale;               /* cell px / কাজের px */
    int have_scale;            /* .sprite থেকে নেওয়া */
    uint32_t pal[64];
    int npal, pal_from_file;
    box_t box[MAXBOX];
    int nbox;
    event_t ev[MAXEV];
    int nev;
    /* অগ্রগতি (থ্রেড ↔ জানালা) */
    volatile int prog, busy, done, err;
    char msg[200];
} job_t;

static int verbose_cli;

static void jmsg(job_t *j, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void jmsg(job_t *j, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(j->msg, sizeof(j->msg), fmt, ap);
    va_end(ap);
    if (verbose_cli) { fprintf(stderr, "\r  %-70s", j->msg); fflush(stderr); }
}

/* ================= ভিডিও (FFmpeg) ================= */
typedef struct {
    AVFormatContext *ic;
    AVCodecContext *dec;
    struct SwsContext *sws;
    AVFrame *fr;
    AVPacket *pkt;
    int vs, dx, dy, dw, dh, eof;
    double tb, t0;
    uint8_t *tmp;
} vid_t;

static void vid_close(vid_t *v)
{
    if (v->sws) sws_freeContext(v->sws);
    if (v->fr) av_frame_free(&v->fr);
    if (v->pkt) av_packet_free(&v->pkt);
    if (v->dec) avcodec_free_context(&v->dec);
    if (v->ic) avformat_close_input(&v->ic);
    free(v->tmp);
    memset(v, 0, sizeof(*v));
}

static int vid_open(vid_t *v, const char *path, char *err, int errsz)
{
    const AVCodec *codec = NULL;
    AVStream *st;
    int r;
    memset(v, 0, sizeof(*v));
    if ((r = avformat_open_input(&v->ic, path, NULL, NULL)) < 0) {
        snprintf(err, errsz, "cannot open %s", path);
        v->ic = NULL;
        return -1;
    }
    avformat_find_stream_info(v->ic, NULL);
    v->vs = av_find_best_stream(v->ic, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    if (v->vs < 0 || !codec) { snprintf(err, errsz, "%s has no video", path); vid_close(v); return -1; }
    st = v->ic->streams[v->vs];
    v->dec = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(v->dec, st->codecpar);
    v->dec->thread_count = 0;
    if (avcodec_open2(v->dec, codec, NULL) < 0) { snprintf(err, errsz, "cannot decode this video"); vid_close(v); return -1; }
    v->tb = av_q2d(st->time_base);
    v->t0 = st->start_time != AV_NOPTS_VALUE ? st->start_time * v->tb : 0;
    v->fr = av_frame_alloc();
    v->pkt = av_packet_alloc();
    if (v->dec->width <= 0 || v->dec->height <= 0) { snprintf(err, errsz, "bad video size"); vid_close(v); return -1; }
    if (v->dec->width >= v->dec->height) { v->dw = WS; v->dh = (int)((long)WS * v->dec->height / v->dec->width) & ~1; }
    else { v->dh = WS; v->dw = (int)((long)WS * v->dec->width / v->dec->height) & ~1; }
    if (v->dw < 2) v->dw = 2;
    if (v->dh < 2) v->dh = 2;
    v->dx = (WS - v->dw) / 2;
    v->dy = (WS - v->dh) / 2;
    v->tmp = malloc((size_t)v->dw * v->dh * 3);
    return v->tmp ? 0 : -1;
}

static double vid_duration(vid_t *v)
{
    AVStream *st = v->ic->streams[v->vs];
    if (st->duration != AV_NOPTS_VALUE) return st->duration * v->tb;
    if (v->ic->duration != AV_NOPTS_VALUE) return v->ic->duration / (double)AV_TIME_BASE;
    return 0;
}

static void vid_seek(vid_t *v, double t)
{
    int64_t ts = (int64_t)((t + v->t0) / v->tb);
    avformat_seek_file(v->ic, v->vs, INT64_MIN, ts, ts, AVSEEK_FLAG_BACKWARD);
    avcodec_flush_buffers(v->dec);
    v->eof = 0;
}

/* পরের ফ্রেম v->fr-এ; 1 = পেল (pts সেকেন্ডে), 0 = শেষ */
static int vid_next(vid_t *v, double *pts)
{
    for (;;) {
        int r = avcodec_receive_frame(v->dec, v->fr);
        if (r == 0) {
            int64_t p = v->fr->best_effort_timestamp;
            *pts = p == AV_NOPTS_VALUE ? 0 : p * v->tb - v->t0;
            return 1;
        }
        if (r == AVERROR_EOF) return 0;
        if (v->eof) return 0;
        if (av_read_frame(v->ic, v->pkt) < 0) {
            v->eof = 1;
            avcodec_send_packet(v->dec, NULL);
            continue;
        }
        if (v->pkt->stream_index == v->vs) avcodec_send_packet(v->dec, v->pkt);
        av_packet_unref(v->pkt);
    }
}

/* v->fr → WS x WS RGB (চারপাশে কালো) */
static void vid_rgb(vid_t *v, uint8_t *rgb)
{
    uint8_t *dst[4] = { v->tmp, NULL, NULL, NULL };
    int ls[4] = { v->dw * 3, 0, 0, 0 }, y;
    v->sws = sws_getCachedContext(v->sws, v->fr->width, v->fr->height, v->fr->format, v->dw, v->dh,
                                  AV_PIX_FMT_RGB24, SWS_AREA, NULL, NULL, NULL);
    memset(rgb, 0, (size_t)WS * WS * 3);
    if (!v->sws) return;
    sws_scale(v->sws, (const uint8_t *const *)v->fr->data, v->fr->linesize, 0, v->fr->height, dst, ls);
    for (y = 0; y < v->dh; y++)
        memcpy(rgb + ((size_t)(y + v->dy) * WS + v->dx) * 3, v->tmp + (size_t)y * v->dw * 3, (size_t)v->dw * 3);
}

/* জানালার ছোট ছবির জন্য: t সেকেন্ডের ফ্রেম */
static int vid_frame_at(const char *path, double t, uint8_t *rgb, double *dur)
{
    vid_t v;
    char err[160];
    double p;
    int got = 0;
    if (vid_open(&v, path, err, sizeof(err)) < 0) return -1;
    if (dur) *dur = vid_duration(&v);
    vid_seek(&v, t);
    while (vid_next(&v, &p)) {
        got = 1;
        if (p >= t - 0.02) break;
    }
    if (got) vid_rgb(&v, rgb);
    vid_close(&v);
    return got ? 0 : -1;
}

/* ================= ছবির ফোল্ডার (ধাপ ৩৭ট) ================= */
static int is_dir(const char *p)
{
    struct stat sb;
    return p && p[0] && stat(p, &sb) == 0 && S_ISDIR(sb.st_mode);
}

static int is_image_name(const char *n)
{
    static const char *const ext[] = { ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tga", ".ppm", NULL };
    const char *e = strrchr(n, '.');
    int i, k;
    if (!e || n[0] == '.') return 0;
    for (i = 0; ext[i]; i++) {
        for (k = 0; e[k] && ext[i][k] && tolower((unsigned char)e[k]) == ext[i][k]; k++) {}
        if (!e[k] && !ext[i][k]) return 1;
    }
    return 0;
}

/* স্বাভাবিক ক্রম: tile2 < tile10 (সংখ্যার অংশ সংখ্যা হিসেবে) */
static int natcmp(const char *a, const char *b)
{
    while (*a && *b) {
        if (isdigit((unsigned char)*a) && isdigit((unsigned char)*b)) {
            const char *a0, *b0;
            size_t la, lb;
            while (*a == '0' && isdigit((unsigned char)a[1])) a++;
            while (*b == '0' && isdigit((unsigned char)b[1])) b++;
            a0 = a; b0 = b;
            while (isdigit((unsigned char)*a)) a++;
            while (isdigit((unsigned char)*b)) b++;
            la = (size_t)(a - a0); lb = (size_t)(b - b0);
            if (la != lb) return la < lb ? -1 : 1;
            {
                int c = strncmp(a0, b0, la);
                if (c) return c;
            }
        } else {
            int ca = tolower((unsigned char)*a), cb = tolower((unsigned char)*b);
            if (ca != cb) return ca - cb;
            a++; b++;
        }
    }
    return (unsigned char)*a - (unsigned char)*b;
}
static int natcmp_p(const void *a, const void *b) { return natcmp(*(char *const *)a, *(char *const *)b); }

/* dir-এর ছবি (want_dirs = 0) বা ভেতরের ফোল্ডার (want_dirs = 1), স্বাভাবিক ক্রমে; ফেরত সংখ্যা ≤ max,
 * *total = মোট। names[i] malloc করা */
static int folder_list(const char *dir, char **names, int max, int *total, int want_dirs)
{
    DIR *d = opendir(dir);
    struct dirent *de;
    char **all = NULL, path[1024];
    int n = 0, cap = 0, i, k;
    if (total) *total = 0;
    if (!d) return 0;
    while ((de = readdir(d)) != NULL) {
        int ok;
        if (de->d_name[0] == '.') continue;
        snprintf(path, sizeof(path), "%s/%s", dir, de->d_name);
        ok = want_dirs ? is_dir(path) : (is_image_name(de->d_name) && !is_dir(path));
        if (!ok) continue;
        if (n == cap) {
            char **na = realloc(all, (size_t)(cap ? cap * 2 : 64) * sizeof(char *));
            if (!na) break;
            all = na;
            cap = cap ? cap * 2 : 64;
        }
        all[n] = strdup(de->d_name);
        if (all[n]) n++;
    }
    closedir(d);
    if (n) qsort(all, (size_t)n, sizeof(char *), natcmp_p);
    k = n < max ? n : max;
    for (i = 0; i < n; i++) {
        if (i < k) names[i] = all[i];
        else free(all[i]);
    }
    free(all);
    if (total) *total = n;
    return k;
}

/* একটা ছবি → কাজের মাপ (WS x WS, মাঝখানে, অনুপাত ঠিক রেখে) — premultiplied গড়, তাই স্বচ্ছ
 * কিনারায় কালো দাগ পড়ে না। rgb = রং, al = alpha। ফেরত: ছবির কতগুলো পিক্সেল পুরো অস্বচ্ছ নয় */
static long img_to_work(const gfx_surface *im, uint8_t *rgb, uint8_t *al, int *pdx, int *pdy, int *pdw, int *pdh)
{
    float sc = (float)WS / im->w < (float)WS / im->h ? (float)WS / im->w : (float)WS / im->h;
    int w = (int)(im->w * sc + 0.5f), h = (int)(im->h * sc + 0.5f), dx, dy, x, y, ns;
    float fp;
    long see_through = 0;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w > WS) w = WS;
    if (h > WS) h = WS;
    dx = (WS - w) / 2;
    dy = (WS - h) / 2;
    fp = (float)im->w / w;
    ns = (int)ceilf(fp);
    if (ns < 1) ns = 1;
    if (ns > 8) ns = 8;
    memset(rgb, 0, (size_t)WS * WS * 3);
    memset(al, 0, (size_t)WS * WS);
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            float sr = 0, sg = 0, sb = 0, sa = 0;
            int a, b;
            for (b = 0; b < ns; b++)
                for (a = 0; a < ns; a++) {
                    int sx = (int)((x + (a + 0.5f) / ns) * fp), sy = (int)((y + (b + 0.5f) / ns) * (float)im->h / h);
                    uint32_t c;
                    float wa;
                    if (sx >= im->w) sx = im->w - 1;
                    if (sy >= im->h) sy = im->h - 1;
                    c = im->px[(size_t)sy * im->stride + sx];
                    wa = (float)GFX_A(c);
                    if (GFX_A(c) < 250) see_through++;
                    sa += wa;
                    sr += wa * GFX_R(c);
                    sg += wa * GFX_G(c);
                    sb += wa * GFX_B(c);
                }
            if (sa > 0) {
                size_t q = (size_t)(y + dy) * WS + (x + dx);
                rgb[q * 3] = (uint8_t)(sr / sa + 0.5f);
                rgb[q * 3 + 1] = (uint8_t)(sg / sa + 0.5f);
                rgb[q * 3 + 2] = (uint8_t)(sb / sa + 0.5f);
                al[q] = (uint8_t)(sa / (ns * ns) + 0.5f);
            }
        }
    *pdx = dx; *pdy = dy; *pdw = w; *pdh = h;
    return see_through / (ns * ns);
}

/* ================= ব্যাকগ্রাউন্ড মোছা ================= */
typedef struct {
    ncnn_net_t net;
    ncnn_option_t opt;
    ncnn_mat_t r[4];
    float *src;
} rvm_t;

static const int rvm_shape[4][3] = { { 64, 64, 16 }, { 32, 32, 20 }, { 16, 16, 40 }, { 8, 8, 64 } };

static void rvm_free(rvm_t *m)
{
    int i;
    for (i = 0; i < 4; i++) if (m->r[i]) ncnn_mat_destroy(m->r[i]);
    if (m->net) ncnn_net_destroy(m->net);
    if (m->opt) ncnn_option_destroy(m->opt);
    free(m->src);
    memset(m, 0, sizeof(*m));
}

static int rvm_load(rvm_t *m, char *err, int errsz)
{
    const char *dir = getenv("ROZSPRITE_MODEL");
    char p[600], b[600];
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    int i;
    memset(m, 0, sizeof(*m));
    if (!dir) dir = MODEL_DIR;
    snprintf(p, sizeof(p), "%s/rvm-opt.param", dir);
    snprintf(b, sizeof(b), "%s/rvm-opt.bin", dir);
    m->net = ncnn_net_create();
    m->opt = ncnn_option_create();
    ncnn_option_set_num_threads(m->opt, n > 0 ? (int)n : 1);
    ncnn_option_set_lightmode(m->opt, 0);          /* pha, fgr আর r1o..r4o — সবগুলো একবারে */
    ncnn_net_set_option(m->net, m->opt);
    if (ncnn_net_load_param(m->net, p) != 0 || ncnn_net_load_model(m->net, b) != 0) {
        snprintf(err, errsz, "the model is missing (%s) - reinstall rozsprite, or use --no-ai", p);
        rvm_free(m);
        return -1;
    }
    for (i = 0; i < 4; i++) {
        m->r[i] = ncnn_mat_create_3d(rvm_shape[i][0], rvm_shape[i][1], rvm_shape[i][2], NULL);
        ncnn_mat_fill_float(m->r[i], 0);
    }
    m->src = malloc((size_t)WS * WS * 3 * sizeof(float));
    if (!m->src) { rvm_free(m); return -1; }
    return 0;
}

/* এক ফ্রেম: rgb → alpha (0..255) আর রং (মানুষের কিনারায় RVM-এর fgr) */
static int rvm_run(rvm_t *m, const uint8_t *rgb, uint8_t *alpha, uint8_t *fg)
{
    static const char *in_n[4] = { "r1i", "r2i", "r3i", "r4i" }, *out_n[4] = { "r1o", "r2o", "r3o", "r4o" };
    ncnn_mat_t in, pha = NULL, fgr = NULL, ro[4] = { NULL, NULL, NULL, NULL };
    ncnn_extractor_t ex;
    const float *pa, *f0, *f1, *f2;
    size_t i, n = (size_t)WS * WS;
    int k, bad = 0;
    for (i = 0; i < n; i++) {
        m->src[i] = rgb[i * 3] / 255.0f;
        m->src[n + i] = rgb[i * 3 + 1] / 255.0f;
        m->src[2 * n + i] = rgb[i * 3 + 2] / 255.0f;
    }
    in = ncnn_mat_create_external_3d(WS, WS, 3, m->src, NULL);
    ex = ncnn_extractor_create(m->net);
    ncnn_extractor_input(ex, "src", in);
    for (k = 0; k < 4; k++) ncnn_extractor_input(ex, in_n[k], m->r[k]);
    if (ncnn_extractor_extract(ex, "pha", &pha) || ncnn_extractor_extract(ex, "fgr", &fgr)) bad = 1;
    for (k = 0; k < 4 && !bad; k++) if (ncnn_extractor_extract(ex, out_n[k], &ro[k])) bad = 1;
    ncnn_extractor_destroy(ex);
    ncnn_mat_destroy(in);
    if (!bad) {
        pa = ncnn_mat_get_channel_data(pha, 0);
        f0 = ncnn_mat_get_channel_data(fgr, 0);
        f1 = ncnn_mat_get_channel_data(fgr, 1);
        f2 = ncnn_mat_get_channel_data(fgr, 2);
        for (i = 0; i < n; i++) {
            float a = pa[i];
            alpha[i] = (uint8_t)(a <= 0 ? 0 : a >= 1 ? 255 : a * 255 + 0.5f);
            if (a > 0.95f) { fg[i * 3] = rgb[i * 3]; fg[i * 3 + 1] = rgb[i * 3 + 1]; fg[i * 3 + 2] = rgb[i * 3 + 2]; }
            else {
                fg[i * 3] = (uint8_t)(f0[i] * 255 + 0.5f);
                fg[i * 3 + 1] = (uint8_t)(f1[i] * 255 + 0.5f);
                fg[i * 3 + 2] = (uint8_t)(f2[i] * 255 + 0.5f);
            }
        }
        for (k = 0; k < 4; k++) { ncnn_mat_destroy(m->r[k]); m->r[k] = ro[k]; ro[k] = NULL; }   /* স্মৃতি → পরের ফ্রেম */
    }
    for (k = 0; k < 4; k++) if (ro[k]) ncnn_mat_destroy(ro[k]);
    if (pha) ncnn_mat_destroy(pha);
    if (fgr) ncnn_mat_destroy(fgr);
    return bad ? -1 : 0;
}

/* --no-ai: পটভূমি এক রঙের (সবুজ/সাদা দেয়াল) — চার কোণের গড় রং থেকে দূরত্ব */
static void plain_key(const uint8_t *rgb, uint8_t *alpha, uint8_t *fg, int dx, int dy, int dw, int dh)
{
    long s[3] = { 0, 0, 0 }, c = 0;
    int x, y, k, cx[2] = { dx + 2, dx + dw - 10 }, cy[2] = { dy + 2, dy + dh - 10 };
    size_t i, n = (size_t)WS * WS;
    for (k = 0; k < 4; k++)
        for (y = cy[k >> 1]; y < cy[k >> 1] + 8; y++)
            for (x = cx[k & 1]; x < cx[k & 1] + 8; x++) {
                const uint8_t *p = rgb + ((size_t)y * WS + x) * 3;
                s[0] += p[0]; s[1] += p[1]; s[2] += p[2]; c++;
            }
    for (k = 0; k < 3; k++) s[k] /= c ? c : 1;
    memcpy(fg, rgb, n * 3);
    for (i = 0; i < n; i++) {
        int px = (int)(i % WS), py = (int)(i / WS);
        float d;
        if (px < dx || px >= dx + dw || py < dy || py >= dy + dh) { alpha[i] = 0; continue; }
        d = sqrtf((float)((rgb[i * 3] - s[0]) * (rgb[i * 3] - s[0]) + (rgb[i * 3 + 1] - s[1]) * (rgb[i * 3 + 1] - s[1]) +
                          (rgb[i * 3 + 2] - s[2]) * (rgb[i * 3 + 2] - s[2])));
        alpha[i] = d <= 30 ? 0 : d >= 70 ? 255 : (uint8_t)((d - 30) * 255 / 40);
    }
}

/* সবচেয়ে বড় অংশ (alpha ≥ 128) রেখে বাকি মোছা; তার বাক্স ফেরত */
static int clean_alpha(uint8_t *a, int *bx0, int *by0, int *bx1, int *by1)
{
    size_t n = (size_t)WS * WS, i;
    int *lab = calloc(n, sizeof(int)), *q = malloc(n * sizeof(int));
    int best = 0, bestn = 0, cur = 0, x0 = WS, y0 = WS, x1 = -1, y1 = -1;
    if (!lab || !q) { free(lab); free(q); return -1; }
    for (i = 0; i < n; i++) {
        int h = 0, t = 0, cnt = 0;
        if (a[i] < 128 || lab[i]) continue;
        cur++;
        lab[i] = cur;
        q[t++] = (int)i;
        while (h < t) {
            int p = q[h++], px = p % WS, py = p / WS, d;
            static const int ddx[4] = { 1, -1, 0, 0 }, ddy[4] = { 0, 0, 1, -1 };
            cnt++;
            for (d = 0; d < 4; d++) {
                int nx = px + ddx[d], ny = py + ddy[d], np;
                if (nx < 0 || ny < 0 || nx >= WS || ny >= WS) continue;
                np = ny * WS + nx;
                if (a[np] >= 128 && !lab[np]) { lab[np] = cur; q[t++] = np; }
            }
        }
        if (cnt > bestn) { bestn = cnt; best = cur; }
    }
    for (i = 0; i < n; i++)
        if (lab[i] == best && best) {
            int px = (int)(i % WS), py = (int)(i / WS);
            if (px < x0) x0 = px;
            if (px > x1) x1 = px;
            if (py < y0) y0 = py;
            if (py > y1) y1 = py;
        }
    free(lab);
    free(q);
    if (!best) { memset(a, 0, n); return -1; }
    {   /* বাক্সের বাইরে (৬ px ছাড়) সব মোছা; ভেতরে খুব হালকা alpha-ও */
        int x, y;
        for (y = 0; y < WS; y++)
            for (x = 0; x < WS; x++) {
                uint8_t *p = &a[(size_t)y * WS + x];
                if (x < x0 - 6 || x > x1 + 6 || y < y0 - 6 || y > y1 + 6 || *p < 16) *p = 0;
            }
    }
    *bx0 = x0; *by0 = y0; *bx1 = x1; *by1 = y1;
    return 0;
}

/* বুকের অংশের (ওপর থেকে 25%..60%) alpha-র ভরকেন্দ্রের x */
static float torso_x(const uint8_t *a, int x0, int y0, int x1, int y1)
{
    int h = y1 - y0 + 1, ya = y0 + h / 4, yb = y0 + h * 3 / 5, x, y;
    double s = 0, w = 0;
    for (y = ya; y <= yb; y++)
        for (x = x0; x <= x1; x++) {
            int v = a[(size_t)y * WS + x];
            s += (double)v * x;
            w += v;
        }
    return w > 0 ? (float)(s / w) : (x0 + x1) / 2.0f;
}

static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

/* ================= palette (median cut) ================= */
typedef struct { uint8_t c[3]; } px3;
static int g_axis;
static int cmp_px(const void *a, const void *b) { return ((const px3 *)a)->c[g_axis] - ((const px3 *)b)->c[g_axis]; }

static int median_cut(px3 *p, int n, int want, uint32_t *pal)
{
    int lo[64], hi[64], nb = 1, i, k;
    if (n <= 0) return 0;
    lo[0] = 0; hi[0] = n;
    while (nb < want) {
        int bi = -1, bax = 0, brange = 0;
        for (i = 0; i < nb; i++) {
            int mn[3] = { 255, 255, 255 }, mx[3] = { 0, 0, 0 }, j;
            if (hi[i] - lo[i] < 2) continue;
            for (j = lo[i]; j < hi[i]; j++)
                for (k = 0; k < 3; k++) {
                    if (p[j].c[k] < mn[k]) mn[k] = p[j].c[k];
                    if (p[j].c[k] > mx[k]) mx[k] = p[j].c[k];
                }
            for (k = 0; k < 3; k++)
                if (mx[k] - mn[k] > brange) { brange = mx[k] - mn[k]; bi = i; bax = k; }
        }
        if (bi < 0 || brange == 0) break;
        g_axis = bax;
        qsort(p + lo[bi], (size_t)(hi[bi] - lo[bi]), sizeof(px3), cmp_px);
        lo[nb] = (lo[bi] + hi[bi]) / 2;
        hi[nb] = hi[bi];
        hi[bi] = lo[nb];
        nb++;
    }
    for (i = 0; i < nb; i++) {
        long s[3] = { 0, 0, 0 };
        int j, c = hi[i] - lo[i];
        for (j = lo[i]; j < hi[i]; j++) for (k = 0; k < 3; k++) s[k] += p[j].c[k];
        pal[i] = GFX_RGB(s[0] / c, s[1] / c, s[2] / c);
    }
    return nb;
}

static uint32_t pal_near(const uint32_t *pal, int n, int r, int g, int b)
{
    int i, best = 0;
    long bd = 1L << 30;
    for (i = 0; i < n; i++) {
        long dr = (long)GFX_R(pal[i]) - r, dg = (long)GFX_G(pal[i]) - g, db = (long)GFX_B(pal[i]) - b;
        long d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
        if (d < bd) { bd = d; best = i; }
    }
    return pal[best];
}

/* palette আর hard-edge দিয়ে শেষ রূপ (export আর জানালার ছবি একই) */
static void final_rgba(const job_t *j, const uint8_t *in, uint8_t *out)
{
    int i, n = j->cell * j->cell;
    for (i = 0; i < n; i++) {
        uint8_t r = in[i * 4], g = in[i * 4 + 1], b = in[i * 4 + 2], a = in[i * 4 + 3];
        if (j->hard) a = a >= 128 ? 255 : 0;
        if (a && j->npal) {
            uint32_t c = pal_near(j->pal, j->npal, r, g, b);
            r = (uint8_t)GFX_R(c); g = (uint8_t)GFX_G(c); b = (uint8_t)GFX_B(c);
        }
        if (!a) r = g = b = 0;
        out[i * 4] = r; out[i * 4 + 1] = g; out[i * 4 + 2] = b; out[i * 4 + 3] = a;
    }
}

static void make_palette(job_t *j)
{
    px3 *p;
    int f, i, n = 0, cap;
    if (j->pal_from_file || j->colors <= 0) return;
    cap = j->nframes * j->cell * j->cell;
    p = malloc((size_t)cap * sizeof(px3));
    if (!p) return;
    for (f = 0; f < j->nframes; f++) {
        const uint8_t *c = j->cellpx[f];
        if (j->skip[f]) continue;
        for (i = 0; i < j->cell * j->cell; i++)
            if (c[i * 4 + 3] >= 128) { p[n].c[0] = c[i * 4]; p[n].c[1] = c[i * 4 + 1]; p[n].c[2] = c[i * 4 + 2]; n++; }
    }
    j->npal = median_cut(p, n, j->colors > 64 ? 64 : j->colors, j->pal);
    free(p);
}

/* ================= .sprite পড়া (আগের অ্যাকশনের মাপ, palette, cell) ================= */
static int read_sprite_head(job_t *j, const char *path)
{
    FILE *f = fopen(path, "r");
    char line[1024];
    int cw = 0, ch = 0;
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        float s;
        if (sscanf(line, "cell %d %d", &cw, &ch) == 2) continue;
        if (sscanf(line, "scale %f", &s) == 1 && s > 0) { j->scale = s; j->have_scale = 1; }
        if (!strncmp(line, "palette ", 8)) {
            char *p = line + 8, *e;
            j->npal = 0;
            while (j->npal < 64) {
                unsigned long v = strtoul(p, &e, 16);
                if (e == p) break;
                j->pal[j->npal++] = GFX_RGB((v >> 16) & 255, (v >> 8) & 255, v & 255);
                p = e;
            }
            j->pal_from_file = j->npal > 0;
        }
    }
    fclose(f);
    if (cw > 0 && ch > 0) j->cell = cw;              /* একই চরিত্রে একই cell */
    return 1;
}

/* ================= পুরো কাজ (থ্রেডে বা টার্মিনালে) ================= */
static void job_free_frames(job_t *j)
{
    int i;
    for (i = 0; i < MAXF; i++) { free(j->cellpx[i]); j->cellpx[i] = NULL; }
    j->nframes = 0;
}

static int job_process(job_t *j)
{
    vid_t v;
    rvm_t m;
    uint8_t *rgb[MAXF], *al[MAXF], *fg = NULL;
    int bb[MAXF][4], ok[MAXF], n = 0, f, use_ai = !j->no_ai, ground = 0, hs[MAXF], nh = 0;
    int dx = 0, dy = 0, dw = WS, dh = WS, folder = is_dir(j->video), own_alpha = 0, total = 0;   /* ধাপ ৩৭ট */
    float ax[MAXF], axs[MAXF];
    double next, p, step = 1.0 / (j->fps > 0 ? j->fps : 12);
    char err[200];
    int AX = j->cell / 2, AY = j->cell - 4;

    memset(rgb, 0, sizeof(rgb));
    memset(al, 0, sizeof(al));
    memset(&m, 0, sizeof(m));
    job_free_frames(j);
    j->nbox = j->nev = 0;
    memset(j->skip, 0, sizeof(j->skip));
    if (!j->have_scale) read_sprite_head(j, j->out);
    if (j->colors <= 0 && !j->pal_from_file) j->npal = 0;

    /* ১. ফ্রেম — ছবির ফোল্ডার (ধাপ ৩৭ট) বা ভিডিও */
    jmsg(j, "Reading %s", j->video);
    if (folder) {
        char *names[MAXF], path[1024];
        int nn = folder_list(j->video, names, MAXF, &total, 0), k, clear = 0;
        if (!nn) { jmsg(j, "no pictures (.png .jpg .bmp .gif .tga) in %s", j->video); return -1; }
        for (k = 0; k < nn; k++) {
            gfx_surface *im;
            snprintf(path, sizeof(path), "%s/%s", j->video, names[k]);
            im = gfx_load_image(path);
            if (!im) {
                jmsg(j, "cannot read %s", path);
                for (; k < nn; k++) free(names[k]);
                goto fail;
            }
            rgb[n] = malloc((size_t)WS * WS * 3);
            al[n] = malloc((size_t)WS * WS);
            if (!rgb[n] || !al[n]) { gfx_surface_free(im); for (; k < nn; k++) free(names[k]); goto fail; }
            if (img_to_work(im, rgb[n], al[n], &dx, &dy, &dw, &dh) > (long)im->w * im->h / 50) clear++;   /* >২% স্বচ্ছ */
            gfx_surface_free(im);
            free(names[k]);
            n++;
            j->prog = n * 10 / nn;
            jmsg(j, "Reading pictures: %d of %d", n, nn);
        }
        own_alpha = clear * 2 >= n;      /* বেশিরভাগ ছবি স্বচ্ছ পটভূমির → AI লাগে না */
        if (!own_alpha) use_ai = !j->no_ai;
        goto have_frames;
    }
    if (vid_open(&v, j->video, err, sizeof(err)) < 0) { jmsg(j, "%s", err); return -1; }
    if (j->end <= j->start) j->end = vid_duration(&v);
    if (j->end <= j->start) j->end = j->start + 60;
    vid_seek(&v, j->start);
    next = j->start;
    while (n < MAXF && vid_next(&v, &p)) {
        if (p < next - step / 2) continue;
        if (p > j->end + 0.001) break;
        rgb[n] = malloc((size_t)WS * WS * 3);
        if (!rgb[n]) break;
        vid_rgb(&v, rgb[n]);
        n++;
        while (next <= p + step / 2) next += step;
        j->prog = n * 10 / MAXF;
        jmsg(j, "Reading frames: %d", n);
    }
    dx = v.dx; dy = v.dy; dw = v.dw; dh = v.dh;
    vid_close(&v);
    if (!n) { jmsg(j, "no frames between %.2f and %.2f s", j->start, j->end); return -1; }
have_frames:
    if (own_alpha) {                                    /* ২. ছবির নিজের alpha (ধাপ ৩৭ট) */
        for (f = 0; f < n; f++) {
            ok[f] = clean_alpha(al[f], &bb[f][0], &bb[f][1], &bb[f][2], &bb[f][3]) == 0;
            j->prog = 10 + (f + 1) * 75 / n;
        }
    } else {
        /* ২. ব্যাকগ্রাউন্ড */
        if (use_ai && rvm_load(&m, err, sizeof(err)) < 0) { jmsg(j, "%s", err); goto fail; }
        fg = malloc((size_t)WS * WS * 3);
        if (!fg) goto fail;
        if (use_ai) {                                   /* প্রথম ফ্রেম দুবার: স্মৃতি থিতু হয় */
            al[0] = malloc((size_t)WS * WS);
            if (!al[0] || rvm_run(&m, rgb[0], al[0], fg) < 0) { jmsg(j, "the model failed"); goto fail; }
        }
        for (f = 0; f < n; f++) {
            if (!al[f]) al[f] = malloc((size_t)WS * WS);
            if (!al[f]) goto fail;
            jmsg(j, "Removing the background: frame %d of %d", f + 1, n);
            if (use_ai) {
                if (rvm_run(&m, rgb[f], al[f], fg) < 0) { jmsg(j, "the model failed"); goto fail; }
            } else plain_key(rgb[f], al[f], fg, dx, dy, dw, dh);
            memcpy(rgb[f], fg, (size_t)WS * WS * 3);        /* rgb এখন চরিত্রের রং */
            ok[f] = clean_alpha(al[f], &bb[f][0], &bb[f][1], &bb[f][2], &bb[f][3]) == 0;
            j->prog = 10 + (f + 1) * 75 / n;
        }
        if (use_ai) rvm_free(&m);
    }

    /* ৩. পা, মাঝখান, মাপ */
    for (f = 0; f < n; f++) {
        if (!ok[f]) continue;
        if (bb[f][3] > ground) ground = bb[f][3];
        hs[nh++] = bb[f][3] - bb[f][1] + 1;
        ax[f] = torso_x(al[f], bb[f][0], bb[f][1], bb[f][2], bb[f][3]);
    }
    if (!nh) { jmsg(j, "no person found in the frames"); goto fail; }
    for (f = 0; f < n; f++) if (!ok[f]) ax[f] = f ? ax[f - 1] : WS / 2.0f;
    for (f = 0; f < n; f++) {                           /* ৩ ফ্রেমের গড় — কাঁপুনি কমে */
        float s = 0;
        int c = 0, k;
        for (k = f - 1; k <= f + 1; k++) if (k >= 0 && k < n) { s += ax[k]; c++; }
        axs[f] = s / c;
    }
    if (!j->have_scale) {
        qsort(hs, (size_t)nh, sizeof(int), cmp_int);
        j->scale = j->cell * (j->height > 0.1f ? j->height : 0.86f) / hs[nh / 2];
    }

    /* ৪. ছোট করা (premultiplied গড়) */
    for (f = 0; f < n; f++) {
        uint8_t *c = calloc((size_t)j->cell * j->cell, 4);
        float fp = 1.0f / j->scale;
        int ns = (int)ceilf(fp), cx, cy;
        if (!c) goto fail;
        if (ns < 1) ns = 1;
        if (ns > 6) ns = 6;
        j->cellpx[f] = c;
        jmsg(j, "Making the sheet: frame %d of %d", f + 1, n);
        for (cy = 0; cy < j->cell; cy++)
            for (cx = 0; cx < j->cell; cx++) {
                float sx0 = axs[f] + (cx - AX) * fp, sy0 = ground + 1 + (cy - AY - 1) * fp;
                float sr = 0, sg = 0, sb = 0, sa = 0;
                int a, b2;
                for (b2 = 0; b2 < ns; b2++)
                    for (a = 0; a < ns; a++) {
                        int sx = (int)floorf(sx0 + (a + 0.5f) * fp / ns), sy = (int)floorf(sy0 + (b2 + 0.5f) * fp / ns);
                        size_t q;
                        float w;
                        if (sx < 0 || sy < 0 || sx >= WS || sy >= WS) continue;
                        q = (size_t)sy * WS + sx;
                        w = al[f][q];
                        sa += w;
                        sr += w * rgb[f][q * 3];
                        sg += w * rgb[f][q * 3 + 1];
                        sb += w * rgb[f][q * 3 + 2];
                    }
                if (sa > 0) {
                    uint8_t *o = c + ((size_t)cy * j->cell + cx) * 4;
                    o[0] = (uint8_t)(sr / sa + 0.5f);
                    o[1] = (uint8_t)(sg / sa + 0.5f);
                    o[2] = (uint8_t)(sb / sa + 0.5f);
                    o[3] = (uint8_t)(sa / (ns * ns) + 0.5f);
                }
            }
        j->prog = 85 + (f + 1) * 14 / n;
    }
    j->nframes = n;

    /* ৫. আঘাত লাগার বাক্স (hurt): সব ফ্রেমের শরীরের মাঝারি বাক্স, একটু সরু */
    {
        int e[4][MAXF], c = 0, k;
        for (f = 0; f < n; f++) {
            int x0 = j->cell, y0 = j->cell, x1 = -1, y1 = -1, x, y;
            for (y = 0; y < j->cell; y++)
                for (x = 0; x < j->cell; x++)
                    if (j->cellpx[f][((size_t)y * j->cell + x) * 4 + 3] >= 128) {
                        if (x < x0) x0 = x;
                        if (x > x1) x1 = x;
                        if (y < y0) y0 = y;
                        if (y > y1) y1 = y;
                    }
            if (x1 < 0) continue;
            e[0][c] = x0; e[1][c] = y0; e[2][c] = x1; e[3][c] = y1; c++;
        }
        if (c) {
            for (k = 0; k < 4; k++) qsort(e[k], (size_t)c, sizeof(int), cmp_int);
            {
                int x0 = e[0][c / 2], y0 = e[1][c / 2], x1 = e[2][c / 2], y1 = e[3][c / 2], w = x1 - x0 + 1;
                box_t *b = &j->box[j->nbox++];
                b->frame = -1; b->kind = 0; b->autob = 1;
                b->x = x0 + w * 15 / 100; b->w = w * 70 / 100; b->y = y0; b->h = y1 - y0 + 1;
            }
        }
    }
    make_palette(j);
    for (f = 0; f < n; f++) { free(rgb[f]); free(al[f]); }
    free(fg);
    j->prog = 100;
    if (folder && total > n)
        jmsg(j, "%d frames of \"%s\" (the first %d of %d pictures) - scale %.3f%s", n, j->action, n, total, j->scale,
             j->have_scale ? " (from the .sprite)" : "");
    else
        jmsg(j, "%d frames of \"%s\"%s - scale %.3f%s", n, j->action, folder ? " (pictures)" : "", j->scale,
             j->have_scale ? " (from the .sprite)" : "");
    return 0;
fail:
    rvm_free(&m);
    for (f = 0; f < MAXF; f++) { free(rgb[f]); free(al[f]); }
    free(fg);
    job_free_frames(j);
    return -1;
}

/* ================= PNG (RGBA, zlib) ================= */
static void be32(uint8_t *p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = (uint8_t)v; }

static int png_chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len)
{
    uint8_t h[8];
    uint32_t crc;
    be32(h, len);
    memcpy(h + 4, type, 4);
    crc = crc32(0, h + 4, 4);
    if (len) crc = crc32(crc, data, len);
    if (fwrite(h, 1, 8, f) != 8 || (len && fwrite(data, 1, len, f) != len)) return -1;
    be32(h, crc);
    return fwrite(h, 1, 4, f) == 4 ? 0 : -1;
}

static int write_png_rgba(const char *path, const uint8_t *px, int w, int h)
{
    static const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    uint8_t ihdr[13];
    size_t raw_n = (size_t)(w * 4 + 1) * h, y;
    uLongf zn = compressBound((uLong)raw_n);
    uint8_t *raw = malloc(raw_n), *z = malloc(zn);
    FILE *f;
    int r = -1;
    if (!raw || !z) goto out;
    for (y = 0; y < (size_t)h; y++) {
        raw[y * (w * 4 + 1)] = 0;
        memcpy(raw + y * (w * 4 + 1) + 1, px + y * w * 4, (size_t)w * 4);
    }
    if (compress2(z, &zn, raw, (uLong)raw_n, 9) != Z_OK) goto out;
    f = fopen(path, "wb");
    if (!f) goto out;
    be32(ihdr, (uint32_t)w);
    be32(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = ihdr[11] = ihdr[12] = 0;
    r = fwrite(sig, 1, 8, f) == 8 && !png_chunk(f, "IHDR", ihdr, 13) && !png_chunk(f, "IDAT", z, (uint32_t)zn) &&
        !png_chunk(f, "IEND", NULL, 0) ? 0 : -1;
    if (fclose(f) != 0) r = -1;
out:
    free(raw);
    free(z);
    return r;
}

/* ================= export: NAME-এর sheet + .sprite ================= */
static int job_kept(const job_t *j, int *map)
{
    int f, k = 0;
    for (f = 0; f < j->nframes; f++) map[f] = j->skip[f] ? -1 : k++;
    return k;
}

static void write_scale_pal(const job_t *j, FILE *out)
{
    int i;
    fprintf(out, "scale %.5f\n", j->scale);
    if (j->npal) {
        fprintf(out, "palette");
        for (i = 0; i < j->npal; i++) fprintf(out, " %06x", (unsigned)(j->pal[i] & 0xffffff));
        fprintf(out, "\n");
    }
}

static int job_export(job_t *j, char *res, int ressz)
{
    int map[MAXF], nk = job_kept(j, map), f, i, c = j->cell;
    char png[700], pngname[300], tmp[700], line[1024];
    const char *base, *dot;
    uint8_t *sheet;
    FILE *in, *out;
    int have_head = 0, wrote_scale = 0;
    if (!j->nframes || nk == 0) { snprintf(res, ressz, "nothing to export"); return -1; }
    dot = strrchr(j->out, '.');
    if (!dot || strcmp(dot, ".sprite")) { snprintf(res, ressz, "the character file must end in .sprite"); return -1; }
    snprintf(png, sizeof(png), "%.*s-%s.png", (int)(dot - j->out), j->out, j->action);
    base = strrchr(png, '/');
    snprintf(pngname, sizeof(pngname), "%s", base ? base + 1 : png);
    sheet = calloc((size_t)c * nk * c, 4);
    if (!sheet) { snprintf(res, ressz, "out of memory"); return -1; }
    for (f = 0; f < j->nframes; f++) {
        uint8_t *cellv;
        int y;
        if (map[f] < 0) continue;
        cellv = malloc((size_t)c * c * 4);
        if (!cellv) continue;
        final_rgba(j, j->cellpx[f], cellv);
        for (y = 0; y < c; y++)
            memcpy(sheet + ((size_t)y * c * nk + (size_t)map[f] * c) * 4, cellv + (size_t)y * c * 4, (size_t)c * 4);
        free(cellv);
    }
    if (write_png_rgba(png, sheet, c * nk, c) < 0) { free(sheet); snprintf(res, ressz, "cannot write %s", png); return -1; }
    free(sheet);

    /* .sprite: এই অ্যাকশনের পুরোনো লাইন বাদ, বাকিগুলো যেমন ছিল */
    snprintf(tmp, sizeof(tmp), "%s.tmp", j->out);
    out = fopen(tmp, "w");
    if (!out) { snprintf(res, ressz, "cannot write %s", tmp); return -1; }
    in = fopen(j->out, "r");
    if (in) {
        while (fgets(line, sizeof(line), in)) {
            char kw[32], nm[64];
            int nf = sscanf(line, "%31s %63s", kw, nm);
            if (!strcmp(kw, "rozsprite")) have_head = 1;
            if (nf == 2 && (!strcmp(kw, "action") || !strcmp(kw, "box") || !strcmp(kw, "event")) && !strcmp(nm, j->action)) continue;
            if (nf >= 1 && (!strcmp(kw, "scale") || !strcmp(kw, "palette"))) continue;   /* নতুন করে, anchor-এর পরে */
            fputs(line, out);
            if (line[0] && line[strlen(line) - 1] != '\n') fputc('\n', out);
            if (nf >= 1 && !strcmp(kw, "anchor") && !wrote_scale) { write_scale_pal(j, out); wrote_scale = 1; }
        }
        fclose(in);
    }
    if (!have_head) {
        /* নতুন ফাইল: মাথা আগে — পুরো ফাইল আবার লেখা */
        fclose(out);
        out = fopen(tmp, "w");
        if (!out) return -1;
        fprintf(out, "rozsprite 1\n# made by rozsprite %s - help rozsprite\ncell %d %d\nanchor %d %d\n", VERSION, c, c, c / 2, c - 4);
        wrote_scale = 0;
    }
    if (!wrote_scale) write_scale_pal(j, out);
    fprintf(out, "action %s %s %d %d %s\n", j->action, pngname, nk, j->fps, j->loop ? "loop" : "once");
    for (i = 0; i < j->nbox; i++) {
        box_t *b = &j->box[i];
        char fr[16];
        if (b->frame >= 0 && (b->frame >= j->nframes || map[b->frame] < 0)) continue;
        if (b->frame < 0) strcpy(fr, "*");
        else snprintf(fr, sizeof(fr), "%d", map[b->frame]);
        fprintf(out, "box %s %s %s %d %d %d %d\n", j->action, fr, b->kind ? "hit" : "hurt", b->x, b->y, b->w, b->h);
    }
    for (i = 0; i < j->nev; i++)
        if (j->ev[i].frame < j->nframes && map[j->ev[i].frame] >= 0)
            fprintf(out, "event %s %d %s\n", j->action, map[j->ev[i].frame], j->ev[i].name);
    if (fclose(out) != 0 || rename(tmp, j->out) != 0) { snprintf(res, ressz, "cannot write %s", j->out); return -1; }
    snprintf(res, ressz, "Saved \"%s\" (%d frames) to %s and %s", j->action, nk, pngname, j->out);
    return 0;
}

static void add_event(job_t *j, int frame, const char *name)
{
    int i;
    for (i = 0; i < j->nev; i++) if (!strcmp(j->ev[i].name, name)) { j->ev[i].frame = frame; return; }
    if (j->nev < MAXEV) { j->ev[j->nev].frame = frame; snprintf(j->ev[j->nev].name, sizeof(j->ev[0].name), "%s", name); j->nev++; }
}

/* ================= টার্মিনাল ================= */
static int sprite_info(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[1024];
    if (!f) { fprintf(stderr, "rozsprite: cannot open %s\n", path); return 1; }
    while (fgets(line, sizeof(line), f)) {
        char kw[32];
        if (sscanf(line, "%31s", kw) != 1 || kw[0] == '#') continue;
        if (!strcmp(kw, "palette")) { printf("palette (%d colors)\n", (int)(strlen(line) - 8) / 7); continue; }
        fputs(line, stdout);
    }
    fclose(f);
    return 0;
}

static int parse_box(const char *s, box_t *b, int kind)
{
    char fr[16];
    if (sscanf(s, "%15[^:]:%d,%d,%d,%d", fr, &b->x, &b->y, &b->w, &b->h) != 5) return -1;
    b->frame = !strcmp(fr, "*") ? -1 : atoi(fr);
    b->kind = kind;
    b->autob = 0;
    return 0;
}

static void usage(void)
{
    fprintf(stderr,
        "usage: rozsprite                        (the window)\n"
        "       rozsprite VIDEO -a ACTION -o CHARACTER.sprite [options]\n"
        "       rozsprite FOLDER -a ACTION -o CHARACTER.sprite [options]   (pictures of one action)\n"
        "       rozsprite FOLDER --auto -o CHARACTER.sprite [options]      (one inner folder per action)\n"
        "       rozsprite --info CHARACTER.sprite\n"
        "  --start S --end E   seconds of the video to use (default: all)\n"
        "  --fps N             frames per second of the animation (12)\n"
        "  --once              plays once (punch, kick, jump); default loops\n"
        "  --cell N            frame size for a new character (128); --cell 128,256 makes both\n"
        "                      (CHARACTER-128.sprite and CHARACTER-256.sprite)\n"
        "  --auto              FOLDER has one folder of pictures per action (idle, walk, punch ...);\n"
        "                      punch/kick/jump/attack/hit/die... play once, the rest loop\n"
        "  --height F          the character is F of the frame height (0.86, first action only)\n"
        "  --colors N          N-color palette shared by every action (0 = all colors)\n"
        "  --hard              alpha only 0 or 255 (pixel art)\n"
        "  --no-ai             plain background (green or white wall) instead of the AI model\n"
        "  --hit F:x,y,w,h     hit box on frame F (* = all), frame pixels\n"
        "  --hurt F:x,y,w,h    hurt box (default: one made from the body)\n"
        "  --event F:name      event at frame F (a hit box adds \"hit\" itself)\n"
        "  --skip F,F,...      leave these frames out\n");
}

/* একটা অ্যাকশন বানিয়ে .sprite-এ রাখা (টার্মিনাল) */
static int cli_run(job_t *j, const box_t *extra, int nextra, int user_hurt, const event_t *evs, int nevs, const char *skips)
{
    char res[300];
    int i;
    if (job_process(j) < 0) { fprintf(stderr, "\nrozsprite: %s\n", j->msg); return 1; }
    fprintf(stderr, "\n");
    if (user_hurt) j->nbox = 0;                          /* নিজের hurt বাক্স দিলে স্বয়ংক্রিয়টা নয় */
    for (i = 0; i < nextra && j->nbox < MAXBOX; i++) {
        j->box[j->nbox++] = extra[i];
        if (extra[i].kind && extra[i].frame >= 0) {
            int k, have = 0;
            for (k = 0; k < nevs; k++) if (!strcmp(evs[k].name, "hit")) have = 1;
            if (!have) add_event(j, extra[i].frame, "hit");
        }
    }
    for (i = 0; i < nevs; i++) add_event(j, evs[i].frame, evs[i].name);
    if (skips[0]) {
        char buf[256], *p = buf;
        snprintf(buf, sizeof(buf), "%s", skips);
        while (*p) {
            int fr = (int)strtol(p, &p, 10);
            if (fr >= 0 && fr < j->nframes) j->skip[fr] = 1;
            while (*p == ',' || *p == ' ') p++;
            if (*p && (*p < '0' || *p > '9')) break;
        }
    }
    if (job_export(j, res, sizeof(res)) < 0) { fprintf(stderr, "rozsprite: %s\n", res); return 1; }
    printf("%s\n", res);
    return 0;
}

/* --auto: এই নামের অ্যাকশন একবার চলে (ঘুষি, লাফ ...) */
static int once_name(const char *n)
{
    static const char *const w[] = { "punch", "kick", "jump", "attack", "hit", "hurt", "die", "death", "dead", "shoot",
                                     "throw", "fall", "slash", "strike", "block", "land", NULL };
    char low[64];
    int i;
    for (i = 0; n[i] && i < 63; i++) low[i] = (char)tolower((unsigned char)n[i]);
    low[i] = 0;
    for (i = 0; w[i]; i++) if (strstr(low, w[i])) return 1;
    return 0;
}

/* --auto-এ আগে যেগুলো: প্রথম অ্যাকশন থেকেই চরিত্রের মাপ ঠিক হয় — দাঁড়ানো/হাঁটা সবচেয়ে ভালো */
static int auto_rank(const char *n)
{
    static const char *const first[] = { "idle", "stand", "walk", "run", NULL };
    char low[64];
    int i;
    for (i = 0; n[i] && i < 63; i++) low[i] = (char)tolower((unsigned char)n[i]);
    low[i] = 0;
    for (i = 0; first[i]; i++) if (strstr(low, first[i])) return i;
    return 10;
}

/* ফোল্ডারের নাম থেকে অ্যাকশনের নাম: অক্ষর, সংখ্যা, _ আর - (বাকি → _) */
static void action_name(const char *src, char *out, size_t n)
{
    char tmp[512], *b;
    size_t k = 0, l;
    snprintf(tmp, sizeof(tmp), "%s", src);
    l = strlen(tmp);
    while (l > 1 && tmp[l - 1] == '/') tmp[--l] = 0;          /* শেষের '/' বাদ */
    b = strrchr(tmp, '/');
    b = b ? b + 1 : tmp;
    for (; *b && k + 1 < n; b++)
        out[k++] = (isalnum((unsigned char)*b) || *b == '_' || *b == '-') ? *b : '_';
    out[k] = 0;
    if (!k) snprintf(out, n, "action");
}

static int cli(int argc, char **argv)
{
    job_t *j = calloc(1, sizeof(job_t));
    box_t extra[MAXBOX];
    int nextra = 0, i, user_hurt = 0, auto_mode = 0, cells[4], ncells = 0, loop_set = 0;
    char skips[256] = "";
    event_t evs[MAXEV];
    int nevs = 0;
    if (!j) return 1;
    j->fps = 12; j->cell = 128; j->loop = 1; j->height = 0.86f;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
#define NEEDV do { if (!v) { usage(); return 2; } i++; } while (0)
        if (!strcmp(a, "-a")) { NEEDV; snprintf(j->action, sizeof(j->action), "%s", v); }
        else if (!strcmp(a, "-o")) { NEEDV; snprintf(j->out, sizeof(j->out), "%s", v); }
        else if (!strcmp(a, "--start")) { NEEDV; j->start = atof(v); }
        else if (!strcmp(a, "--end")) { NEEDV; j->end = atof(v); }
        else if (!strcmp(a, "--fps")) { NEEDV; j->fps = atoi(v); }
        else if (!strcmp(a, "--cell")) {               /* ধাপ ৩৭ট: --cell 128,256 */
            const char *p = v;
            NEEDV;
            ncells = 0;
            while (*p && ncells < 4) {
                cells[ncells++] = (int)strtol(p, (char **)&p, 10);
                while (*p == ',' || *p == ' ') p++;
                if (*p && !isdigit((unsigned char)*p)) break;
            }
            j->cell = ncells ? cells[0] : 0;
        }
        else if (!strcmp(a, "--auto")) auto_mode = 1;
        else if (!strcmp(a, "--height")) { NEEDV; j->height = (float)atof(v); }
        else if (!strcmp(a, "--colors")) { NEEDV; j->colors = atoi(v); }
        else if (!strcmp(a, "--once")) { j->loop = 0; loop_set = 1; }
        else if (!strcmp(a, "--loop")) { j->loop = 1; loop_set = 1; }
        else if (!strcmp(a, "--hard")) j->hard = 1;
        else if (!strcmp(a, "--no-ai")) j->no_ai = 1;
        else if (!strcmp(a, "--hit") || !strcmp(a, "--hurt")) {
            NEEDV;
            if (nextra >= MAXBOX || parse_box(v, &extra[nextra], a[2] == 'h' && a[3] == 'i') < 0) {
                fprintf(stderr, "rozsprite: %s needs F:x,y,w,h\n", a);
                return 2;
            }
            if (!extra[nextra].kind) user_hurt = 1;
            nextra++;
        } else if (!strcmp(a, "--event")) {
            char nm[16];
            int fr;
            NEEDV;
            if (sscanf(v, "%d:%15s", &fr, nm) != 2 || nevs >= MAXEV) { fprintf(stderr, "rozsprite: --event needs F:name\n"); return 2; }
            evs[nevs].frame = fr;
            snprintf(evs[nevs].name, sizeof(evs[0].name), "%s", nm);
            nevs++;
        } else if (!strcmp(a, "--skip")) { NEEDV; snprintf(skips, sizeof(skips), "%s", v); }
        else if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(); return 0; }
        else if (a[0] == '-') { fprintf(stderr, "rozsprite: unknown option %s\n", a); usage(); return 2; }
        else snprintf(j->video, sizeof(j->video), "%s", a);
    }
    if (!ncells) cells[ncells++] = j->cell;
    if (!j->action[0] && !auto_mode && is_dir(j->video)) action_name(j->video, j->action, sizeof(j->action));
    if (!j->video[0] || (!j->action[0] && !auto_mode) || !j->out[0]) { usage(); return 2; }
    for (i = 0; i < ncells; i++)
        if (cells[i] < 16 || cells[i] > 512) { fprintf(stderr, "rozsprite: bad --cell (16..512)\n"); return 2; }
    if (j->fps < 1 || j->fps > 60) { fprintf(stderr, "rozsprite: bad --fps\n"); return 2; }
    verbose_cli = 1;

    /* ধাপ ৩৭ট: --auto আর/অথবা কয়েকটা মাপ */
    if (auto_mode || ncells > 1) {
        char *acts[GAME_ACTIONS_MAX], base[512];
        int na = 0, total = 0, c, a, rc = 0, order[GAME_ACTIONS_MAX];
        const char *dot = strrchr(j->out, '.');
        job_t tmpl = *j;
        if (!dot || strcmp(dot, ".sprite")) { fprintf(stderr, "rozsprite: the character file must end in .sprite\n"); return 2; }
        if (auto_mode) {
            if (!is_dir(j->video)) { fprintf(stderr, "rozsprite: --auto needs a folder with one folder per action\n"); return 2; }
            na = folder_list(j->video, acts, GAME_ACTIONS_MAX, &total, 1);
            if (!na) { fprintf(stderr, "rozsprite: no folders in %s (one folder of pictures per action)\n", j->video); return 1; }
            if (total > na) fprintf(stderr, "rozsprite: only the first %d of %d folders\n", na, total);
            if (nextra || nevs || skips[0]) fprintf(stderr, "rozsprite: --hit/--hurt/--event/--skip are for one action - left out with --auto\n");
        } else {
            acts[0] = NULL;
            na = 1;
        }
        for (a = 0; a < na; a++) order[a] = a;
        if (auto_mode)                                     /* idle/walk আগে (চরিত্রের মাপ) */
            for (a = 1; a < na; a++) {
                int k = order[a], b2 = a;
                while (b2 > 0 && auto_rank(acts[order[b2 - 1]]) > auto_rank(acts[k])) { order[b2] = order[b2 - 1]; b2--; }
                order[b2] = k;
            }
        snprintf(base, sizeof(base), "%.*s", (int)(dot - j->out), j->out);
        for (c = 0; c < ncells && !rc; c++) {
            for (a = 0; a < na && !rc; a++) {
                job_t *jj = calloc(1, sizeof(job_t));
                if (!jj) return 1;
                *jj = tmpl;
                memset(jj->cellpx, 0, sizeof(jj->cellpx));
                jj->cell = cells[c];
                if (ncells > 1) snprintf(jj->out, sizeof(jj->out), "%s-%d.sprite", base, cells[c]);
                if (auto_mode) {
                    snprintf(jj->video, sizeof(jj->video), "%s/%s", tmpl.video, acts[order[a]]);
                    action_name(acts[order[a]], jj->action, sizeof(jj->action));
                    if (!loop_set) jj->loop = !once_name(jj->action);
                }
                fprintf(stderr, "== %s: %s (%dx%d, %s) -> %s\n", jj->action, jj->video, jj->cell, jj->cell,
                        jj->loop ? "loop" : "once", jj->out);
                rc = cli_run(jj, auto_mode ? NULL : extra, auto_mode ? 0 : nextra, auto_mode ? 0 : user_hurt,
                             evs, auto_mode ? 0 : nevs, auto_mode ? "" : skips);
                job_free_frames(jj);
                free(jj);
            }
        }
        if (auto_mode) for (a = 0; a < na; a++) free(acts[a]);
        return rc;
    }
    return cli_run(j, extra, nextra, user_hurt, evs, nevs, skips);
}

/* ================= জানালা ================= */
static job_t G;
static pthread_t g_th;
static int g_thread_on;
static uint8_t g_prev_rgb[WS * WS * 3];
static gfx_surface *g_prev;            /* ভিডিওর ছোট ছবি (256x256) */
static int g_have_prev;
static double g_dur;
static int g_s10, g_e10, g_last_s10 = -1, g_last_e10 = -1, g_prev_which;   /* দশমাংশ সেকেন্ড */
static int g_sel, g_kind = 1, g_allframes, g_drag, g_dx0, g_dy0, g_dx1, g_dy1;
static char g_fps[8] = "12", g_colors[8] = "0", g_status[300] = "Open a video of one action (walk, punch ...) - or one picture of a folder of frames.";
static char g_cell[8] = "128";         /* ধাপ ৩৭ট: ঘরের মাপ (128, 256 ...) */
static int g_folder, g_nfolder;        /* ধাপ ৩৭ট: ইনপুট ছবির ফোল্ডার; কয়টা ছবি */
static gfx_surface *g_cells[MAXF];
static int g_cells_dirty = 1, g_anim_f;
static long g_anim_t;

static void *worker(void *arg)
{
    job_t *j = arg;
    j->err = job_process(j) < 0;
    j->done = 1;
    j->busy = 0;
    return NULL;
}

/* ধাপ ৩৭ট: ফোল্ডারের প্রথম/শেষ ছবি — ছক কাটা পটভূমির ওপর */
static void load_folder_preview(int last)
{
    char *names[MAXF], path[1024];
    int n = folder_list(G.video, names, MAXF, &g_nfolder, 0), k, x, y, dx, dy, dw, dh;
    static uint8_t al[WS * WS];
    gfx_surface *im;
    g_have_prev = 0;
    if (!n) return;
    snprintf(path, sizeof(path), "%s/%s", G.video, names[last ? n - 1 : 0]);
    for (k = 0; k < n; k++) free(names[k]);
    im = gfx_load_image(path);
    if (!im) return;
    img_to_work(im, g_prev_rgb, al, &dx, &dy, &dw, &dh);
    gfx_surface_free(im);
    if (!g_prev) g_prev = gfx_surface_new(256, 256);
    for (y = 0; y < 256; y++)
        for (x = 0; x < 256; x++) {
            size_t q = (size_t)(y * 2) * WS + x * 2;
            int bg = ((x / 8 + y / 8) & 1) ? 200 : 235, a = al[q];
            const uint8_t *p = g_prev_rgb + q * 3;
            g_prev->px[y * g_prev->stride + x] = GFX_RGB((p[0] * a + bg * (255 - a)) / 255, (p[1] * a + bg * (255 - a)) / 255,
                                                         (p[2] * a + bg * (255 - a)) / 255);
        }
    g_have_prev = 1;
}

static void load_preview(double t)
{
    double d = 0;
    int x, y;
    if (!G.video[0]) return;
    if (g_folder) { load_folder_preview(t > 0); return; }
    if (vid_frame_at(G.video, t, g_prev_rgb, &d) < 0) { g_have_prev = 0; return; }
    if (d > 0) g_dur = d;
    if (!g_prev) g_prev = gfx_surface_new(256, 256);
    for (y = 0; y < 256; y++)
        for (x = 0; x < 256; x++) {
            const uint8_t *p = g_prev_rgb + ((size_t)(y * 2) * WS + x * 2) * 3;
            g_prev->px[y * g_prev->stride + x] = GFX_RGB(p[0], p[1], p[2]);
        }
    g_have_prev = 1;
}

static void open_video(const char *path)
{
    char dir[512];
    /* ধাপ ৩৭ট: একটা ছবি বাছলে তার ফোল্ডারের সব ছবি = একটা অ্যাকশন */
    g_folder = 0;
    if (is_image_name(path) || is_dir(path)) {
        const char *sl = strrchr(path, '/');
        if (is_dir(path)) snprintf(dir, sizeof(dir), "%s", path);
        else snprintf(dir, sizeof(dir), "%.*s", sl ? (int)(sl - path) : 1, sl ? path : ".");
        path = dir;
        g_folder = 1;
        G.action[0] = 0;                  /* নাম = ফোল্ডারের নাম */
    }
    snprintf(G.video, sizeof(G.video), "%s", path);
    g_dur = 0;
    load_preview(0);
    g_s10 = 0;
    g_e10 = g_dur > 0 ? (int)(g_dur * 10) : 30;
    g_last_s10 = g_s10; g_last_e10 = g_e10;
    if (!G.out[0]) {
        const char *sl = strrchr(path, '/');
        snprintf(G.out, sizeof(G.out), "%.*s/character.sprite", sl ? (int)(sl - path) : 1, sl ? path : ".");
    }
    if (!G.action[0] && g_folder) action_name(path, G.action, sizeof(G.action));
    if (!G.action[0]) {
        const char *b = strrchr(path, '/'), *dot;
        b = b ? b + 1 : path;
        dot = strrchr(b, '.');
        snprintf(G.action, sizeof(G.action), "%.*s", dot ? (int)(dot - b) : (int)strlen(b), b);
    }
    if (g_folder)
        snprintf(g_status, sizeof(g_status), g_have_prev ? "%d pictures - set Size, Loop, then Process." : "No pictures in this folder.",
                 g_nfolder);
    else
        snprintf(g_status, sizeof(g_status), g_have_prev ? "Choose the start and end, then Process." : "Cannot read this video.");
}

static void cells_rebuild(void)
{
    int f, c = G.cell, i;
    uint8_t *tmp = malloc((size_t)c * c * 4);
    for (f = 0; f < MAXF; f++) { if (g_cells[f]) gfx_surface_free(g_cells[f]); g_cells[f] = NULL; }
    if (!tmp) return;
    for (f = 0; f < G.nframes; f++) {
        gfx_surface *s = gfx_surface_new(c, c);
        if (!s) break;
        final_rgba(&G, G.cellpx[f], tmp);
        for (i = 0; i < c * c; i++)
            s->px[(i / c) * s->stride + i % c] = GFX_RGBA(tmp[i * 4], tmp[i * 4 + 1], tmp[i * 4 + 2], tmp[i * 4 + 3]);
        g_cells[f] = s;
    }
    free(tmp);
    g_cells_dirty = 0;
}

static void checker(gfx_surface *s, int x, int y, int w, int h)
{
    int a, b;
    for (b = 0; b < h; b += 8)
        for (a = 0; a < w; a += 8)
            gfx_fill_rect(s, x + a, y + b, a + 8 > w ? w - a : 8, b + 8 > h ? h - b : 8,
                          ((a + b) / 8) & 1 ? GFX_RGB(200, 200, 205) : GFX_RGB(235, 235, 240));
}

static void draw_boxes(gfx_surface *s, int x, int y, int zoom, int frame)
{
    int i;
    for (i = 0; i < G.nbox; i++) {
        box_t *b = &G.box[i];
        if (b->frame >= 0 && b->frame != frame) continue;
        gfx_rect(s, x + b->x * zoom, y + b->y * zoom, b->w * zoom, b->h * zoom, b->kind ? GFX_RGB(230, 30, 30) : GFX_RGB(20, 170, 60));
    }
    gfx_fill_rect(s, x + (G.cell / 2) * zoom - 2, y + (G.cell - 4) * zoom - 2, 5, 5, GFX_RGB(240, 200, 0));
}

static void start_process(void)
{
    if (G.busy || !G.video[0]) return;
    G.fps = atoi(g_fps);
    if (G.fps < 1 || G.fps > 60) G.fps = 12;
    G.colors = atoi(g_colors);
    G.start = g_s10 / 10.0;
    G.end = g_e10 / 10.0;
    G.have_scale = 0;
    G.pal_from_file = 0;
    G.npal = 0;
    G.cell = atoi(g_cell);                           /* ধাপ ৩৭ট: 128, 256 ... */
    if (G.cell < 16 || G.cell > 512) G.cell = 128;
    if (!G.action[0]) snprintf(G.action, sizeof(G.action), "walk");
    G.done = G.err = 0;
    G.busy = 1;
    G.prog = 0;
    if (g_thread_on) pthread_join(g_th, NULL);
    g_thread_on = pthread_create(&g_th, NULL, worker, &G) == 0;
    if (!g_thread_on) G.busy = 0;
}

static int gui(const char *video)
{
    ui_ctx uc, *u = &uc;
    const struct ui_theme *T;
    int was_busy = 0;
    if (gfx_init_window("rozsprite", 960, 640) < 0) { fprintf(stderr, "rozsprite: needs the screen - or give a video and -a (rozsprite -h)\n"); return 1; }
    ui_init(u);
    T = ui_theme_get();
    G.fps = 12; G.cell = 128; G.loop = 1; G.height = 0.86f;
    if (video) open_video(video);
    while (ui_run(u)) {
        gfx_surface *s = u->s;
        int x0 = 10, y = 10, gx = 490, f, nk, map[MAXF];
        char t[96];
        u->tick_ms = G.busy ? 150 : (G.nframes ? 60 : 0);
        gfx_clear(s, T->window_bg);

        /* ---- বাঁ দিক: ভিডিও ---- */
        if (ui_do_button(u, x0, y, 120, 26, "Open...") && !G.busy) {
            char p[512];
            snprintf(p, sizeof(p), "%s", roz_home(""));
            if (ui_filedlg("Open a video, or one picture of a folder of frames", p, sizeof(p), 0)) open_video(p);
        }
        ui_label(s, x0 + 130, y + 6, G.video[0] ? G.video : "(no video or pictures)", T->text);
        y += 36;
        if (G.video[0] && g_folder) {                    /* ধাপ ৩৭ট: ছবির ফোল্ডার — সময় বাছাই লাগে না */
            snprintf(t, sizeof(t), "%d pictures = one action (in name order)", g_nfolder);
            ui_label(s, x0, y + 4, t, T->text);
            if (ui_do_button(u, x0 + 300, y, 70, 24, "First")) { g_prev_which = 0; load_folder_preview(0); }
            if (ui_do_button(u, x0 + 376, y, 70, 24, "Last")) { g_prev_which = 1; load_folder_preview(1); }
            y += 58;
        } else if (G.video[0]) {
            int mx = g_dur > 0 ? (int)(g_dur * 10) : 600;
            snprintf(t, sizeof(t), "Start %.1f s", g_s10 / 10.0);
            ui_label(s, x0, y + 4, t, T->text);
            ui_do_slider(u, x0 + 110, y, 340, &g_s10, 0, mx);
            y += 28;
            snprintf(t, sizeof(t), "End   %.1f s", g_e10 / 10.0);
            ui_label(s, x0, y + 4, t, T->text);
            ui_do_slider(u, x0 + 110, y, 340, &g_e10, 0, mx);
            if (g_e10 < g_s10) g_e10 = g_s10;
            y += 30;
            if (!u->buttons && !G.busy && (g_s10 != g_last_s10 || g_e10 != g_last_e10)) {   /* ছেড়ে দিলে */
                g_prev_which = g_s10 != g_last_s10 ? 0 : 1;
                load_preview((g_prev_which ? g_e10 : g_s10) / 10.0);
                g_last_s10 = g_s10; g_last_e10 = g_e10;
            }
        } else y += 58;
        checker(s, x0, y, 256, 256);
        if (g_have_prev) gfx_blit(s, x0, y, g_prev, 0, 0, 256, 256);
        gfx_rect(s, x0 - 1, y - 1, 258, 258, T->dark);
        ui_label(s, x0 + 266, y, g_prev_which ? "(the end frame)" : "(the start frame)", T->text_dim);
        nk = !G.busy && G.nframes ? job_kept(&G, map) : 0;
        if (nk) {                                         /* চলন্ত ছবি — যেমন গেমে দেখাবে */
            int ff = 0, k;
            if (u->now - g_anim_t > 1000 / (G.fps > 0 ? G.fps : 12)) { g_anim_f++; g_anim_t = u->now; }
            k = g_anim_f % nk;
            for (f = 0; f < G.nframes; f++) if (map[f] == k) ff = f;
            if (g_cells_dirty) cells_rebuild();
            checker(s, x0 + 266, y + 24, 128, 128);
            if (g_cells[ff] && G.cell <= 128) gfx_blit_alpha(s, x0 + 266, y + 24, g_cells[ff], 0, 0, G.cell, G.cell);
            else if (g_cells[ff]) {                       /* ধাপ ৩৭ট: বড় ঘর ছোট করে দেখানো */
                gfx_surface *sm = gfx_surface_new(128, 128);
                if (sm) {
                    gfx_blit_scaled(sm, 0, 0, 128, 128, g_cells[ff]);
                    gfx_blit_alpha(s, x0 + 266, y + 24, sm, 0, 0, 128, 128);
                    gfx_surface_free(sm);
                }
            }
            gfx_rect(s, x0 + 265, y + 23, 130, 130, T->dark);
            snprintf(t, sizeof(t), "%d frames, %s", nk, G.loop ? "loop" : "once");
            ui_label(s, x0 + 266, y + 160, t, T->text_dim);
        } else {
            ui_label(s, x0 + 266, y + 24, "One action per video:", T->text_dim);
            ui_label(s, x0 + 266, y + 42, "walk, run, punch ...", T->text_dim);
            ui_label(s, x0 + 266, y + 60, "Same camera, same", T->text_dim);
            ui_label(s, x0 + 266, y + 78, "distance every time.", T->text_dim);
        }
        y += 266;

        ui_label(s, x0, y + 5, "Action", T->text);
        ui_do_textbox(u, x0 + 60, y, 120, G.action, sizeof(G.action));
        ui_label(s, x0 + 195, y + 5, "FPS", T->text);
        ui_do_textbox(u, x0 + 230, y, 50, g_fps, sizeof(g_fps));
        ui_do_check(u, x0 + 290, y + 4, "Loop", &G.loop);
        ui_label(s, x0 + 362, y + 5, "Size", T->text);            /* ধাপ ৩৭ট */
        ui_do_textbox(u, x0 + 400, y, 50, g_cell, sizeof(g_cell));
        y += 32;
        ui_label(s, x0, y + 5, "Colors", T->text);
        if (ui_do_textbox(u, x0 + 60, y, 50, g_colors, sizeof(g_colors)) && G.nframes) {
            G.colors = atoi(g_colors);
            G.pal_from_file = 0;
            G.npal = 0;
            make_palette(&G);
            g_cells_dirty = 1;
        }
        if (ui_do_check(u, x0 + 125, y + 4, "Hard edges", &G.hard)) g_cells_dirty = 1;
        ui_do_check(u, x0 + 250, y + 4, "Plain background (no AI)", &G.no_ai);
        y += 32;
        ui_label(s, x0, y + 5, "Character", T->text);
        ui_do_textbox(u, x0 + 80, y, 300, G.out, sizeof(G.out));
        if (ui_do_button(u, x0 + 386, y, 70, 24, "Browse")) {
            char p[512];
            snprintf(p, sizeof(p), "%s", G.out[0] ? G.out : roz_home("character.sprite"));
            if (ui_filedlg("Character file (.sprite)", p, sizeof(p), 1)) snprintf(G.out, sizeof(G.out), "%s", p);
        }
        y += 36;
        if (ui_do_button(u, x0, y, 120, 28, G.busy ? "Working..." : "Process") && !G.busy) {
            if (!G.video[0]) snprintf(g_status, sizeof(g_status), "Open a video or pictures first.");
            else start_process();
        }
        ui_progress(s, x0 + 130, y + 4, 326, 20, G.busy || G.done ? G.prog : 0);
        y += 36;
        ui_statusbar(s, 0, u->h - 24, u->w, 24, G.busy ? G.msg : g_status);

        if (was_busy && !G.busy) {
            if (G.err) snprintf(g_status, sizeof(g_status), "%s", G.msg);
            else snprintf(g_status, sizeof(g_status), "%s - right-click a frame to leave it out, draw hit boxes, then Export.", G.msg);
            g_cells_dirty = 1;
            g_sel = 0;
        }
        was_busy = G.busy;

        /* ---- ডান দিক: ফ্রেম ---- */
        ui_groupbox(s, gx - 6, 4, 470, 318, "Frames (click = choose, right-click = leave out)");
        if (!G.busy && G.nframes) {
            if (g_cells_dirty) cells_rebuild();
            for (f = 0; f < G.nframes; f++) {
                int TS = 48, tx = gx + (f % 9) * (TS + 1), ty = 24 + (f / 9) * (TS + 1);
                checker(s, tx, ty, TS, TS);
                if (g_cells[f]) {
                    gfx_surface *c = g_cells[f];
                    gfx_surface *sm = gfx_surface_new(TS, TS);
                    if (sm) {
                        gfx_blit_scaled(sm, 0, 0, TS, TS, c);
                        gfx_blit_alpha(s, tx, ty, sm, 0, 0, TS, TS);
                        gfx_surface_free(sm);
                    }
                }
                if (G.skip[f]) {
                    gfx_fill_rect_alpha(s, tx, ty, TS, TS, GFX_RGBA(255, 255, 255, 170));
                    gfx_thick_line(s, tx + 6, ty + 6, tx + TS - 6, ty + TS - 6, 3, GFX_RGB(220, 40, 40));
                    gfx_thick_line(s, tx + TS - 6, ty + 6, tx + 6, ty + TS - 6, 3, GFX_RGB(220, 40, 40));
                }
                if (f == g_sel) { gfx_rect(s, tx - 1, ty - 1, TS + 2, TS + 2, T->accent); gfx_rect(s, tx - 2, ty - 2, TS + 4, TS + 4, T->accent); }
                if (ui_hover(u, tx, ty, TS, TS)) {
                    if (u->pressed) g_sel = f;
                    if (u->rpressed) G.skip[f] = !G.skip[f];
                }
            }

            /* নির্বাচিত ফ্রেম, বড় করে — টেনে বাক্স আঁকা */
            {
                int bx = gx, by = 332, Z = 2, cs = G.cell * Z;
                if (cs > 256) { Z = 1; cs = G.cell; }
                checker(s, bx, by, cs, cs);
                if (g_cells[g_sel]) {
                    gfx_surface *big = gfx_surface_new(cs, cs);
                    if (big) {
                        gfx_blit_scaled(big, 0, 0, cs, cs, g_cells[g_sel]);
                        gfx_blit_alpha(s, bx, by, big, 0, 0, cs, cs);
                        gfx_surface_free(big);
                    }
                }
                draw_boxes(s, bx, by, Z, g_sel);
                gfx_rect(s, bx - 1, by - 1, cs + 2, cs + 2, T->dark);
                if (u->pressed && ui_hover(u, bx, by, cs, cs)) { g_drag = 1; g_dx0 = g_dx1 = (u->mx - bx) / Z; g_dy0 = g_dy1 = (u->my - by) / Z; }
                if (g_drag) {
                    g_dx1 = (u->mx - bx) / Z; g_dy1 = (u->my - by) / Z;
                    if (g_dx1 < 0) g_dx1 = 0;
                    if (g_dy1 < 0) g_dy1 = 0;
                    if (g_dx1 > G.cell) g_dx1 = G.cell;
                    if (g_dy1 > G.cell) g_dy1 = G.cell;
                    gfx_rect(s, bx + (g_dx0 < g_dx1 ? g_dx0 : g_dx1) * Z, by + (g_dy0 < g_dy1 ? g_dy0 : g_dy1) * Z,
                             abs(g_dx1 - g_dx0) * Z, abs(g_dy1 - g_dy0) * Z, GFX_RGB(40, 90, 230));
                    if (!u->buttons) {
                        g_drag = 0;
                        if (abs(g_dx1 - g_dx0) >= 3 && abs(g_dy1 - g_dy0) >= 3 && G.nbox < MAXBOX) {
                            box_t *b = &G.box[G.nbox++];
                            int i;
                            b->x = g_dx0 < g_dx1 ? g_dx0 : g_dx1; b->y = g_dy0 < g_dy1 ? g_dy0 : g_dy1;
                            b->w = abs(g_dx1 - g_dx0); b->h = abs(g_dy1 - g_dy0);
                            b->kind = g_kind; b->autob = 0;
                            b->frame = g_allframes ? -1 : g_sel;
                            if (!g_kind)                      /* নিজের hurt বাক্স → স্বয়ংক্রিয়টা বাদ */
                                for (i = 0; i < G.nbox - 1; i++)
                                    if (G.box[i].autob) { memmove(&G.box[i], &G.box[i + 1], (size_t)(G.nbox - i - 1) * sizeof(box_t)); G.nbox--; break; }
                            if (g_kind && !g_allframes) {
                                int have = 0;
                                for (i = 0; i < G.nev; i++) if (!strcmp(G.ev[i].name, "hit")) have = 1;
                                if (!have) add_event(&G, g_sel, "hit");
                            }
                        }
                    }
                }

                /* বাক্সের যন্ত্র */
                {
                    int cx = gx + cs + 16, cy = by, i, evf = -1;
                    ui_label(s, cx, cy, "Draw a box:", T->text);
                    ui_do_radio(u, cx, cy + 20, "Hit (red)", &g_kind, 1);
                    ui_do_radio(u, cx, cy + 42, "Hurt (green)", &g_kind, 0);
                    ui_do_check(u, cx, cy + 66, "On every frame", &g_allframes);
                    for (i = 0; i < G.nev; i++) if (!strcmp(G.ev[i].name, "hit")) evf = G.ev[i].frame;
                    if (ui_do_button(u, cx, cy + 90, 82, 24, "Hit here")) add_event(&G, g_sel, "hit");
                    if (ui_do_button(u, cx + 88, cy + 90, 92, 24, "Clear boxes")) { G.nbox = 0; G.nev = 0; }
                    snprintf(t, sizeof(t), "Frame %d%s", g_sel, evf == g_sel ? " - hit event" : "");
                    ui_label(s, cx, cy + 122, t, T->text_dim);
                    if (ui_do_button(u, cx, cy + 150, 120, 30, "Export")) {
                        char res[300];
                        G.fps = atoi(g_fps) > 0 ? atoi(g_fps) : 12;
                        job_export(&G, res, sizeof(res));
                        snprintf(g_status, sizeof(g_status), "%s", res);
                    }
                    ui_label(s, cx, cy + 190, "Next: the same character file,", T->text_dim);
                    ui_label(s, cx, cy + 208, "another video and action.", T->text_dim);
                }
            }
        } else if (G.busy) {
            ui_label(s, gx + 10, 60, G.msg, T->text);
            ui_label(s, gx + 10, 84, "The AI takes about a second per frame per core.", T->text_dim);
        } else {
            ui_label(s, gx + 10, 60, "1. Open a video of one action.", T->text_dim);
            ui_label(s, gx + 10, 80, "2. Start / End: the part with one", T->text_dim);
            ui_label(s, gx + 10, 98, "   loop of the action.", T->text_dim);
            ui_label(s, gx + 10, 118, "3. Process: removes the background,", T->text_dim);
            ui_label(s, gx + 10, 136, "   cuts and shrinks every frame.", T->text_dim);
            ui_label(s, gx + 10, 156, "4. Draw hit boxes, Export.", T->text_dim);
            ui_label(s, gx + 10, 176, "5. Next action into the same file.", T->text_dim);
            ui_label(s, gx + 10, 206, "Games: help rozgame (game_sprite_load)", T->text_dim);
            ui_label(s, gx + 10, 236, "Frames as pictures (one folder per", T->text_dim);
            ui_label(s, gx + 10, 254, "action)? Open one picture of it.", T->text_dim);
            ui_label(s, gx + 10, 272, "All actions at once, 128 and 256:", T->text_dim);
            ui_label(s, gx + 10, 290, "rozsprite DIR --auto --cell 128,256", T->text_dim);
        }
    }
    if (g_thread_on) pthread_join(g_th, NULL);
    return 0;
}

int main(int argc, char **argv)
{
    av_log_set_level(AV_LOG_ERROR);
    if (argc >= 3 && !strcmp(argv[1], "--info")) return sprite_info(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "--version")) { printf("rozsprite %s\n", VERSION); return 0; }
    if (argc >= 2 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) { usage(); return 0; }
    if (argc > 2) return cli(argc, argv);
    return gui(argc == 2 ? argv[1] : NULL);
}
