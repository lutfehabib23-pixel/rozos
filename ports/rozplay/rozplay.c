/* rozplay — rozOS-এর ভিডিও প্লেয়ার (ধাপ ৩২ক, প্যাকেজ)
 *
 *   rozplay [FILE]            জানালায় চালানো (FILE না দিলে Open)
 *   rozplay --info FILE       ফরম্যাট, সময়, স্ট্রিম (জানালা ছাড়া)
 *   rozplay --frames N FILE   N ফ্রেম দেখিয়ে বন্ধ, শেষে হিসাব (পরীক্ষার জন্য)
 *   rozplay --follow SIZE [--title T] FILE   নামতে থাকা ফাইল (ধাপ ৩৩জ, rozTube): মোট SIZE বাইট;
 *                             যেটুকু এখনো আসেনি তার জন্য অপেক্ষা ("Buffering...")
 *   rozplay --audio AFILE [--audio-follow ASIZE] FILE   শব্দ আলাদা ফাইলে (ধাপ ৩৩ঠ, rozTube-এর YouTube
 *                             adaptive: ছবি আর শব্দ আলাদা) — শব্দ AFILE থেকে, নামতে থাকলেও
 *
 * FFmpeg (libavformat/libavcodec/libswscale) দিয়ে প্রায় সব ফরম্যাট: MP4, MKV, WebM, AVI, MOV,
 * H.264, HEVC, VP8/VP9, AV1, MPEG-4 ... ছবি আঁকা librozgfx/librozui-তে (rozOS-এর চেহারা)।
 *
 * নকশা: একটা ডিকোড-থ্রেড (পড়া → ডিকোড → জানালার মাপে BGRA-তে রূপান্তর) ৪ ঘরের সারিতে ফ্রেম
 * রাখে; মূল থ্রেড ঘড়ি ধরে (শব্দ নেই, তাই সিস্টেমের ঘড়ি) সময় হলে ফ্রেম দেখায়। পিছিয়ে পড়লে
 * ডিকোড-থ্রেড দেরি হয়ে যাওয়া ফ্রেম রূপান্তর না করেই ফেলে দেয়। FFmpeg নিজে সব কোরে ডিকোড করে।
 * শব্দ: rozOS-এ এখনো সাউন্ড ড্রাইভার নেই — অডিও স্ট্রিম বাদ (HDA এলে যোগ হবে)।
 *
 * কী: Space = চালু/থামা, ←/→ = ৫ সেকেন্ড, ↑/↓ = ১ মিনিট, Home = শুরু, F বা ডাবল-ক্লিক =
 *     পুরো-ছবি (নিয়ন্ত্রণ লুকানো), O = খোলা, Esc = পুরো-ছবি থেকে বেরোনো / বন্ধ, Q = বন্ধ।
 *     নিচের দাগ টেনে যেকোনো জায়গায়।
 *     ১.৫ (whisper ধাপ ঘ): subtitle — ভিডিওর পাশের movie.srt / movie.bn.srt / movie.en.srt / movie.mp4.srt
 *     নিজে খোলে (rozVoice-এর "Subtitles (.srt)"); S বা "CC" = দেখানো/লুকানো, [ / ] = ০.১ সে আগে/পরে,
 *     O দিয়ে একটা .srt বাছলে সেটা চলতি ভিডিওর subtitle হয়।
 * বানানো (rozOS-এ): make   (gcc; -lavformat -lavcodec -lswscale -lswresample -lavutil -lz) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <pthread.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozhome.h>                            /* ধাপ ৪২al: নিজের ফোল্ডার */
#include <rozglyph.h>                           /* ধাপ ৩৭দ: বোতামের বদলে আইকন */
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
#include <libavutil/imgutils.h>
#include <libavutil/time.h>
#include <libswresample/swresample.h>     /* ধাপ ৩৩ঘ: শব্দ */
#include <libavutil/channel_layout.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/soundcard.h>
#include <sys/stat.h>
#include <errno.h>

#define VERSION "1.5"   /* 1.5 (whisper ধাপ ঘ): .srt subtitle; 1.1: FFmpeg-এর x86 asm (AVX2), দেরির ফ্রেমেও কিছু দেখানো; 1.2: শব্দ (/dev/dsp), ঘড়ি = শব্দ;
                           1.3 (ধাপ ৩৩জ): --follow (নামতে থাকা ফাইল, rozTube), --title;
                           1.4 (ধাপ ৩৩ঠ): --audio / --audio-follow (শব্দ আলাদা ফাইল থেকে) */
#define BAR_H 44
#define NQ 4

/* ---------- ভাগ করা অবস্থা (ডিকোড-থ্রেড ↔ মূল থ্রেড) ---------- */
struct vframe {
    gfx_surface *s;
    double pts;
    int serial;
};

static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cnd = PTHREAD_COND_INITIALIZER;
static struct vframe q[NQ];
static int q_r, q_n;
static int serial;                 /* seek হলে বাড়ে — পুরোনো ফ্রেম চেনা */
static int seek_req;
static double seek_to;
static int quit_req, eof;
static int want_w, want_h;         /* ডিকোড-থ্রেড এই মাপে রূপান্তর করে */
static volatile double g_clock;    /* মূল থ্রেডের এখনকার সময় (দেরি চেনার জন্য) */
static volatile int g_clock_serial = -1;   /* g_clock কোন serial-এর (seek-এর পরে পুরোনো ঘড়িতে ফেলা নয়) */
static volatile long g_last_show;  /* শেষ কবে একটা ফ্রেম দেখানো হল (ms) — খুব ধীর হলেও কিছু ফ্রেম দেখাতে */
static long n_decoded, n_dropped, n_shown;

static AVFormatContext *ic;
static AVCodecContext *dec;
static int vst = -1, has_audio;
static double duration, frame_dur = 1.0 / 25;
static int vid_w, vid_h;
static double vid_aspect = 1.0;
static char cur_path[1024], err_msg[256];
static pthread_t dth;
static int dth_running;

/* ---------- ধাপ ৩৩জ: --follow — যে ফাইল এখনো নামছে (rozTube) ----------
 * নিজস্ব AVIOContext: যেটুকু ফাইলে এসেছে তা পড়ে, না এলে অপেক্ষা (৫০ ms পরপর দেখে)। মোট মাপ
 * (SIZE) জানা বলে FFmpeg শেষ পর্যন্ত seek করতে পারে; সেখানে পৌঁছাতে নামা শেষ হওয়ার অপেক্ষা। */
static int fol_fd = -1;
static int64_t fol_size, fol_pos;
static volatile int fol_waiting;           /* 1 = তথ্যের অপেক্ষায় (পর্দায় "Buffering...", ঘড়ি থামানো) */
static AVIOContext *fol_avio;
static char fol_path[1024], g_title[256];

/* ধাপ ৩৩ঠ: শব্দ আলাদা ফাইলে (--audio) — নিজের demuxer আর পাঠক-থ্রেড, প্যাকেট একই শব্দের সারিতে */
static AVFormatContext *aic;               /* NULL = শব্দ ভিডিওর ফাইলেই */
static char aud_path[1024], aud_for[1024];   /* aud_for = যে ভিডিওর সাথে (O দিয়ে অন্য ফাইলে নয়) */
static int afol_fd = -1;
static int64_t afol_size, afol_pos;
static volatile int afol_waiting;
static AVIOContext *afol_avio;
static pthread_t arth;
static int arth_running;
static volatile int as_req;                /* শব্দের ফাইলেও seek */
static double as_to;

/* ---------- ধাপ ৩৩ঘ: শব্দ ----------
 * ডিকোড-থ্রেড শব্দের প্যাকেট সারিতে রাখে; শব্দ-থ্রেড ডিকোড করে, swresample দিয়ে 16-bit stereo
 * (কার্ডের rate) বানিয়ে /dev/dsp-তে লেখে। ঘড়ি: শেষ লেখা নমুনার সময় − কার্ডে জমা থাকা অংশ
 * (SNDCTL_DSP_GETODELAY) — ছবি এই ঘড়ি ধরে দেখানো হয় (ঠোঁট মেলে)। থামালে/seek-এ RESET। */
#define AQ_MAX 4096
static int ast = -1, snd_on, dsp_fd = -1, dsp_rate = 48000;
static AVCodecContext *adec;
static AVPacket *aq[AQ_MAX];
static int aq_r, aq_n, aq_serial[AQ_MAX];
static pthread_t ath;
static int ath_running, a_quit, a_paused;
static volatile double g_aclock;          /* শব্দের ঘড়ি (সেকেন্ড), g_aclock_ms-এ মাপা */
static volatile long g_aclock_ms;
static volatile int g_aclock_serial = -1;
static int a_reset_req;

static int fol_read(void *op, uint8_t *buf, int n)
{
    long waited = 0;
    (void)op;
    if (fol_pos >= fol_size) return AVERROR_EOF;
    for (;;) {
        struct stat st;
        if (fstat(fol_fd, &st) == 0 && (int64_t)st.st_size > fol_pos) {
            ssize_t r;
            if (lseek(fol_fd, (off_t)fol_pos, SEEK_SET) < 0) return AVERROR(EIO);
            if ((int64_t)n > (int64_t)st.st_size - fol_pos) n = (int)((int64_t)st.st_size - fol_pos);
            r = read(fol_fd, buf, (size_t)n);
            if (r > 0) { fol_pos += r; fol_waiting = 0; return (int)r; }
            if (r < 0) return AVERROR(EIO);
        }
        /* বন্ধ বা নতুন জায়গায় যাওয়া চাইলে অপেক্ষা ছেড়ে দেওয়া (ডিকোড-থ্রেড নিজে বুঝে নেয়) */
        if (dth_running && (quit_req || seek_req)) { fol_waiting = 0; return AVERROR_EXIT; }
        if (waited >= 60000) { fol_waiting = 0; return AVERROR_EOF; }   /* ১ মিনিট কিছুই আসেনি */
        if (waited >= 300) fol_waiting = 1;
        usleep(50000);
        waited += 50;
    }
}

static int64_t fol_seek(void *op, int64_t off, int whence)
{
    (void)op;
    whence &= ~AVSEEK_FORCE;
    if (whence == AVSEEK_SIZE) return fol_size;
    if (whence == SEEK_CUR) off += fol_pos;
    else if (whence == SEEK_END) off += fol_size;
    else if (whence != SEEK_SET) return -1;
    if (off < 0) return -1;
    fol_pos = off;
    return off;
}

/* ধাপ ৩৩ঠ: শব্দের নামতে থাকা ফাইল — fol_read-এর একই নিয়ম (থামার শর্ত শব্দ-থ্রেডের) */
static int a_quit_flag(void);
static int afol_read(void *op, uint8_t *buf, int n)
{
    long waited = 0;
    (void)op;
    if (afol_pos >= afol_size) return AVERROR_EOF;
    for (;;) {
        struct stat st;
        if (fstat(afol_fd, &st) == 0 && (int64_t)st.st_size > afol_pos) {
            ssize_t r;
            if (lseek(afol_fd, (off_t)afol_pos, SEEK_SET) < 0) return AVERROR(EIO);
            if ((int64_t)n > (int64_t)st.st_size - afol_pos) n = (int)((int64_t)st.st_size - afol_pos);
            r = read(afol_fd, buf, (size_t)n);
            if (r > 0) { afol_pos += r; afol_waiting = 0; return (int)r; }
            if (r < 0) return AVERROR(EIO);
        }
        if (arth_running && (a_quit_flag() || as_req)) { afol_waiting = 0; return AVERROR_EXIT; }
        if (waited >= 60000) { afol_waiting = 0; return AVERROR_EOF; }
        if (waited >= 300) afol_waiting = 1;
        usleep(50000);
        waited += 50;
    }
}

static int64_t afol_seek(void *op, int64_t off, int whence)
{
    (void)op;
    whence &= ~AVSEEK_FORCE;
    if (whence == AVSEEK_SIZE) return afol_size;
    if (whence == SEEK_CUR) off += afol_pos;
    else if (whence == SEEK_END) off += afol_size;
    else if (whence != SEEK_SET) return -1;
    if (off < 0) return -1;
    afol_pos = off;
    return off;
}

/* শব্দের ফাইল খোলা; 0 = হলো (aic), -1 = না (শব্দ ছাড়া চলবে) */
static int open_audio_file(void)
{
    if (afol_fd >= 0) {
        unsigned char *b = av_malloc(65536);
        afol_pos = 0;
        aic = avformat_alloc_context();
        afol_avio = (b && aic) ? avio_alloc_context(b, 65536, 0, NULL, afol_read, NULL, afol_seek) : NULL;
        if (!afol_avio) { av_free(b); avformat_free_context(aic); aic = NULL; return -1; }
        aic->pb = afol_avio;
        aic->flags |= AVFMT_FLAG_CUSTOM_IO;
    }
    if (avformat_open_input(&aic, aud_path, NULL, NULL) < 0) { aic = NULL; return -1; }
    if (avformat_find_stream_info(aic, NULL) < 0) { avformat_close_input(&aic); return -1; }
    return 0;
}

/* ---------- ফাইল খোলা ---------- */
static int open_media(const char *path, int quiet)
{
    const AVCodec *codec;
    AVStream *st;
    AVRational sar;
    int i, r;
    char eb[128];

    err_msg[0] = 0;
    if (fol_fd >= 0 && !strcmp(path, fol_path)) {          /* ধাপ ৩৩জ: নামতে থাকা ফাইল */
        unsigned char *b = av_malloc(65536);
        fol_pos = 0;
        ic = avformat_alloc_context();
        fol_avio = (b && ic) ? avio_alloc_context(b, 65536, 0, NULL, fol_read, NULL, fol_seek) : NULL;
        if (!fol_avio) {
            av_free(b);
            avformat_free_context(ic);
            ic = NULL;
            snprintf(err_msg, sizeof err_msg, "Out of memory");
            return -1;
        }
        ic->pb = fol_avio;
        ic->flags |= AVFMT_FLAG_CUSTOM_IO;
    }
    if ((r = avformat_open_input(&ic, path, NULL, NULL)) < 0) {
        av_strerror(r, eb, sizeof eb);
        snprintf(err_msg, sizeof err_msg, "Can't open: %s", eb);
        return -1;
    }
    if ((r = avformat_find_stream_info(ic, NULL)) < 0) {
        av_strerror(r, eb, sizeof eb);
        snprintf(err_msg, sizeof err_msg, "Can't read the streams: %s", eb);
        return -1;
    }
    vst = av_find_best_stream(ic, AVMEDIA_TYPE_VIDEO, -1, -1, &codec, 0);
    has_audio = av_find_best_stream(ic, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0) >= 0;
    if (aud_path[0] && !aic && !strcmp(path, aud_for) && open_audio_file() == 0) has_audio = 1;   /* ধাপ ৩৩ঠ: শব্দ আলাদা ফাইলে */
    if (vst < 0 || !codec) {
        snprintf(err_msg, sizeof err_msg, has_audio ? "Only sound in this file - play it with ffplay (rozplay plays videos)"
                                                    : "No video in this file");
        return -1;
    }
    /* ধাপ ৩৩ঘ: শব্দ — কার্ড (/dev/dsp) থাকলে আর ডিকোডার মিললে */
    ast = -1;
    snd_on = 0;
    if (has_audio && access("/dev/dsp", W_OK) == 0) {
        const AVCodec *ac = NULL;
        AVFormatContext *actx = aic ? aic : ic;                 /* ধাপ ৩৩ঠ */
        int a = av_find_best_stream(actx, AVMEDIA_TYPE_AUDIO, -1, aic ? -1 : vst, &ac, 0);
        if (a >= 0 && ac && (adec = avcodec_alloc_context3(ac)) != NULL) {
            avcodec_parameters_to_context(adec, actx->streams[a]->codecpar);
            if (avcodec_open2(adec, ac, NULL) == 0) { ast = a; snd_on = 1; }
            else avcodec_free_context(&adec);
        }
    }
    for (i = 0; i < (int)ic->nb_streams; i++)
        if (i != vst && (aic || i != ast)) ic->streams[i]->discard = AVDISCARD_ALL;   /* বাকি স্ট্রিম পড়াই নয় */
    if (aic)                                                     /* ধাপ ৩৩ঠ: শব্দের ফাইলে শুধু শব্দ */
        for (i = 0; i < (int)aic->nb_streams; i++) if (i != ast) aic->streams[i]->discard = AVDISCARD_ALL;
    st = ic->streams[vst];
    dec = avcodec_alloc_context3(codec);
    if (!dec) { snprintf(err_msg, sizeof err_msg, "Out of memory"); return -1; }
    avcodec_parameters_to_context(dec, st->codecpar);
    dec->thread_count = 0;                                          /* সব কোর */
    dec->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    if ((r = avcodec_open2(dec, codec, NULL)) < 0) {
        av_strerror(r, eb, sizeof eb);
        snprintf(err_msg, sizeof err_msg, "No decoder for %s: %s", codec->name, eb);
        return -1;
    }
    vid_w = dec->width; vid_h = dec->height;
    sar = av_guess_sample_aspect_ratio(ic, st, NULL);
    vid_aspect = (double)vid_w / (vid_h ? vid_h : 1);
    if (sar.num > 0 && sar.den > 0) vid_aspect *= av_q2d(sar);
    duration = ic->duration > 0 ? (double)ic->duration / AV_TIME_BASE : 0;
    if (st->avg_frame_rate.num > 0 && st->avg_frame_rate.den > 0) frame_dur = 1.0 / av_q2d(st->avg_frame_rate);
    if (!quiet) fprintf(stderr, "rozplay: %s - %s %dx%d, %.1f s%s\n", path, codec->name, vid_w, vid_h, duration,
                        snd_on ? " with sound" : has_audio ? " (sound skipped - no sound card)" : "");
    snprintf(cur_path, sizeof cur_path, "%s", path);
    return 0;
}

static void close_media(void)
{
    if (adec) avcodec_free_context(&adec);    /* ধাপ ৩৩ঘ */
    ast = -1;
    snd_on = 0;
    if (dec) avcodec_free_context(&dec);
    if (ic) avformat_close_input(&ic);
    if (fol_avio) { av_freep(&fol_avio->buffer); avio_context_free(&fol_avio); }   /* ধাপ ৩৩জ */
    if (aic) avformat_close_input(&aic);                                            /* ধাপ ৩৩ঠ */
    if (afol_avio) { av_freep(&afol_avio->buffer); avio_context_free(&afol_avio); }
    vst = -1;
}

/* ---------- ফ্রেমের সারি ---------- */
static void q_clear_locked(void)
{
    q_r = 0; q_n = 0;
}

/* ---------- ডিকোড-থ্রেড ---------- */
static void *decode_thread(void *arg)
{
    AVPacket *pkt = av_packet_alloc();
    AVFrame *fr = av_frame_alloc();
    struct SwsContext *sws = NULL;
    AVRational tb = ic->streams[vst]->time_base;
    int first_after_seek = 1, draining = 0;
    (void)arg;

    while (1) {
        int r, my_serial;
        pthread_mutex_lock(&mtx);
        if (quit_req) { pthread_mutex_unlock(&mtx); break; }
        if (seek_req) {
            int64_t ts = (int64_t)(seek_to * AV_TIME_BASE);
            seek_req = 0;
            serial++;
            q_clear_locked();
            eof = 0;
            pthread_mutex_unlock(&mtx);
            avformat_seek_file(ic, -1, INT64_MIN, ts, INT64_MAX, 0);
            avcodec_flush_buffers(dec);
            if (snd_on) {                            /* ধাপ ৩৩ঘ: পুরোনো শব্দ ফেলা */
                pthread_mutex_lock(&mtx);
                while (aq_n > 0) { av_packet_free(&aq[aq_r]); aq_r = (aq_r + 1) % AQ_MAX; aq_n--; }
                if (aic) { as_to = (double)ts / AV_TIME_BASE; as_req = 1; }   /* ধাপ ৩৩ঠ: শব্দের ফাইলও */
                a_reset_req = 1;
                pthread_cond_broadcast(&cnd);
                pthread_mutex_unlock(&mtx);
            }
            first_after_seek = 1;
            draining = 0;
            continue;
        }
        if (eof) {                                   /* শেষ — seek বা বন্ধের অপেক্ষা */
            pthread_cond_wait(&cnd, &mtx);
            pthread_mutex_unlock(&mtx);
            continue;
        }
        my_serial = serial;
        pthread_mutex_unlock(&mtx);

        if (!draining) {
            r = av_read_frame(ic, pkt);
            if (r == AVERROR_EXIT && fol_avio) continue;   /* ধাপ ৩৩জ: অপেক্ষা ছেড়ে seek/বন্ধ */
            if (r < 0) {
                draining = 1;
                avcodec_send_packet(dec, NULL);      /* বাকি ফ্রেম বের করা */
            } else {
                if (pkt->stream_index == vst) avcodec_send_packet(dec, pkt);
                else if (snd_on && !aic && pkt->stream_index == ast) {  /* ধাপ ৩৩ঘ: শব্দের সারিতে (৩৩ঠ: একই ফাইল হলে) */
                    AVPacket *c = av_packet_clone(pkt);
                    pthread_mutex_lock(&mtx);
                    if (c && aq_n < AQ_MAX) {
                        int slot = (aq_r + aq_n) % AQ_MAX;
                        aq[slot] = c;
                        aq_serial[slot] = my_serial;
                        aq_n++;
                        pthread_cond_broadcast(&cnd);
                    } else if (c) av_packet_free(&c);
                    pthread_mutex_unlock(&mtx);
                }
                av_packet_unref(pkt);
            }
        }
        while ((r = avcodec_receive_frame(dec, fr)) == 0) {
            double pts;
            int tw, th, slot;
            n_decoded++;
            pts = fr->best_effort_timestamp != AV_NOPTS_VALUE ? fr->best_effort_timestamp * av_q2d(tb) : 0;
            /* পিছিয়ে পড়েছি: দেরি হয়ে যাওয়া ফ্রেম রূপান্তর না করে বাদ (seek-এর পরের প্রথমটা নয়) */
            if (!first_after_seek && g_clock_serial == my_serial && pts < g_clock - 0.15 &&
                gfx_ticks_ms() - g_last_show < 250) {             /* ৪টার মধ্যে অন্তত ১টা ফ্রেম দেখানো হোক */
                n_dropped++; av_frame_unref(fr); continue;
            }
            pthread_mutex_lock(&mtx);
            while (q_n == NQ && !quit_req && !seek_req && serial == my_serial) pthread_cond_wait(&cnd, &mtx);
            if (quit_req || seek_req || serial != my_serial) { pthread_mutex_unlock(&mtx); av_frame_unref(fr); break; }
            tw = want_w; th = want_h;
            slot = (q_r + q_n) % NQ;
            pthread_mutex_unlock(&mtx);

            if (tw < 2) tw = 2;
            if (th < 2) th = 2;
            if (!q[slot].s || q[slot].s->w != tw || q[slot].s->h != th) {
                if (q[slot].s) gfx_surface_free(q[slot].s);
                q[slot].s = gfx_surface_new(tw, th);
            }
            sws = sws_getCachedContext(sws, fr->width, fr->height, (enum AVPixelFormat)fr->format,
                                       tw, th, AV_PIX_FMT_BGRA, SWS_BILINEAR, NULL, NULL, NULL);
            if (q[slot].s && sws) {
                uint8_t *dst[4] = { (uint8_t *)q[slot].s->px, NULL, NULL, NULL };
                int dls[4] = { q[slot].s->stride * 4, 0, 0, 0 };
                sws_scale(sws, (const uint8_t *const *)fr->data, fr->linesize, 0, fr->height, dst, dls);
                pthread_mutex_lock(&mtx);
                if (serial == my_serial && !seek_req) {
                    q[slot].pts = pts;
                    q[slot].serial = my_serial;
                    q_n++;
                }
                pthread_mutex_unlock(&mtx);
                first_after_seek = 0;
            }
            av_frame_unref(fr);
        }
        if (draining && r == AVERROR_EOF) {
            pthread_mutex_lock(&mtx);
            if (serial == my_serial && !seek_req) eof = 1;
            pthread_mutex_unlock(&mtx);
            avcodec_flush_buffers(dec);
            draining = 0;
        }
    }
    sws_freeContext(sws);
    av_frame_free(&fr);
    av_packet_free(&pkt);
    return NULL;
}

/* ধাপ ৩৩ঘ: শব্দ-থ্রেড */
static void *audio_thread(void *arg)
{
    AVFrame *fr = av_frame_alloc();
    SwrContext *swr = NULL;
    AVRational tb = (aic ? aic : ic)->streams[ast]->time_base;     /* ধাপ ৩৩ঠ */
    uint8_t *out = NULL;
    int out_cap = 0, cur_serial = -1;
    double next_pts = 0;
    (void)arg;
    while (1) {
        AVPacket *p = NULL;
        int ps = 0;
        pthread_mutex_lock(&mtx);
        while (!a_quit && (a_paused || aq_n == 0) && !a_reset_req) pthread_cond_wait(&cnd, &mtx);
        if (a_quit) { pthread_mutex_unlock(&mtx); break; }
        if (a_reset_req) {                       /* seek/থামা: কার্ডে জমা শব্দ ফেলা */
            a_reset_req = 0;
            pthread_mutex_unlock(&mtx);
            ioctl(dsp_fd, SNDCTL_DSP_RESET, 0);
            avcodec_flush_buffers(adec);
            g_aclock_serial = -1;
            continue;
        }
        p = aq[aq_r]; ps = aq_serial[aq_r];
        aq_r = (aq_r + 1) % AQ_MAX;
        aq_n--;
        if (aic) pthread_cond_broadcast(&cnd);   /* ধাপ ৩৩ঠ: শব্দের পাঠক জায়গা পেল */
        pthread_mutex_unlock(&mtx);
        if (ps != serial) { av_packet_free(&p); continue; }
        if (ps != cur_serial) { cur_serial = ps; next_pts = -1; }
        if (avcodec_send_packet(adec, p) < 0) { av_packet_free(&p); continue; }
        av_packet_free(&p);
        while (avcodec_receive_frame(adec, fr) == 0) {
            int n, need, bytes, delay = 0;
            double pts = fr->best_effort_timestamp != AV_NOPTS_VALUE ? fr->best_effort_timestamp * av_q2d(tb) : next_pts;
            AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
            if (!swr) {
                if (swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_S16, dsp_rate, &fr->ch_layout,
                                        (enum AVSampleFormat)fr->format, fr->sample_rate, 0, NULL) < 0 || swr_init(swr) < 0) {
                    swr_free(&swr);
                    snd_on = 0;
                    break;
                }
            }
            need = (int)av_rescale_rnd(swr_get_delay(swr, fr->sample_rate) + fr->nb_samples, dsp_rate, fr->sample_rate,
                                       AV_ROUND_UP) + 32;
            if (need * 4 > out_cap) { av_free(out); out_cap = need * 4; out = av_malloc((size_t)out_cap); }
            if (!out) break;
            n = swr_convert(swr, &out, need, (const uint8_t **)fr->extended_data, fr->nb_samples);
            if (n > 0) {
                const uint8_t *w = out;
                bytes = n * 4;
                while (bytes > 0 && !a_quit) {
                    ssize_t r = write(dsp_fd, w, (size_t)bytes);
                    if (r <= 0) break;
                    w += r; bytes -= (int)r;
                }
                if (pts >= 0) next_pts = pts + (double)fr->nb_samples / fr->sample_rate;
                else if (next_pts >= 0) next_pts += (double)fr->nb_samples / fr->sample_rate;
                if (ioctl(dsp_fd, SNDCTL_DSP_GETODELAY, &delay) < 0) delay = 0;
                if (next_pts >= 0 && serial == cur_serial) {
                    g_aclock = next_pts - (double)delay / (dsp_rate * 4.0);
                    g_aclock_ms = gfx_ticks_ms();
                    g_aclock_serial = cur_serial;
                }
            }
            av_frame_unref(fr);
        }
    }
    swr_free(&swr);
    av_free(out);
    av_frame_free(&fr);
    return NULL;
}

static int a_quit_flag(void) { return a_quit; }

/* ধাপ ৩৩ঠ: শব্দের আলাদা ফাইল পড়ে শব্দের সারিতে (সারি ভরা থাকলে অপেক্ষা) */
static void *areader_thread(void *arg)
{
    AVPacket *pkt = av_packet_alloc();
    int at_eof = 0;
    (void)arg;
    while (pkt) {
        int r, my_serial;
        pthread_mutex_lock(&mtx);
        while (!a_quit && !as_req && (at_eof || aq_n >= AQ_MAX - 8)) pthread_cond_wait(&cnd, &mtx);
        if (a_quit) { pthread_mutex_unlock(&mtx); break; }
        if (as_req) {
            double t = as_to;
            as_req = 0;
            pthread_mutex_unlock(&mtx);
            avformat_seek_file(aic, -1, INT64_MIN, (int64_t)(t * AV_TIME_BASE), INT64_MAX, 0);
            at_eof = 0;
            continue;
        }
        my_serial = serial;
        pthread_mutex_unlock(&mtx);
        r = av_read_frame(aic, pkt);
        if (r == AVERROR_EXIT) continue;
        if (r < 0) { at_eof = 1; continue; }
        if (pkt->stream_index == ast) {
            AVPacket *c = av_packet_clone(pkt);
            pthread_mutex_lock(&mtx);
            if (c && serial == my_serial && !as_req && aq_n < AQ_MAX) {
                int slot = (aq_r + aq_n) % AQ_MAX;
                aq[slot] = c;
                aq_serial[slot] = my_serial;
                aq_n++;
                pthread_cond_broadcast(&cnd);
            } else if (c) av_packet_free(&c);
            pthread_mutex_unlock(&mtx);
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    return NULL;
}

static void start_audio(void)
{
    int fmt = AFMT_S16_LE, ch = 2;
    if (!snd_on) return;
    if (dsp_fd < 0) dsp_fd = open("/dev/dsp", O_WRONLY);
    if (dsp_fd < 0) { snd_on = 0; return; }
    dsp_rate = adec->sample_rate > 0 ? adec->sample_rate : 48000;
    ioctl(dsp_fd, SNDCTL_DSP_SETFMT, &fmt);
    ioctl(dsp_fd, SNDCTL_DSP_CHANNELS, &ch);
    ioctl(dsp_fd, SNDCTL_DSP_SPEED, &dsp_rate);           /* কার্ডের সবচেয়ে কাছের rate ফেরে */
    a_quit = 0; a_paused = 0; a_reset_req = 0;
    g_aclock_serial = -1;
    if (pthread_create(&ath, NULL, audio_thread, NULL) == 0) ath_running = 1;
    else snd_on = 0;
    if (snd_on && aic) {                                    /* ধাপ ৩৩ঠ */
        as_req = 0;
        if (pthread_create(&arth, NULL, areader_thread, NULL) == 0) arth_running = 1;
    }
}

static void stop_audio(void)
{
    if (!ath_running) return;
    pthread_mutex_lock(&mtx);
    a_quit = 1;
    pthread_cond_broadcast(&cnd);
    pthread_mutex_unlock(&mtx);
    if (dsp_fd >= 0) ioctl(dsp_fd, SNDCTL_DSP_RESET, 0);   /* আটকে থাকা write ছাড়ে না — কিন্তু ring খালি হয় */
    pthread_join(ath, NULL);
    ath_running = 0;
    if (arth_running) { pthread_join(arth, NULL); arth_running = 0; }   /* ধাপ ৩৩ঠ (a_quit দেখে থামে) */
    pthread_mutex_lock(&mtx);
    while (aq_n > 0) { av_packet_free(&aq[aq_r]); aq_r = (aq_r + 1) % AQ_MAX; aq_n--; }
    pthread_mutex_unlock(&mtx);
    if (dsp_fd >= 0) { ioctl(dsp_fd, SNDCTL_DSP_RESET, 0); close(dsp_fd); dsp_fd = -1; }
    g_aclock_serial = -1;
}

/* থামা/চালু — থামলে কার্ডের জমা শব্দ ফেলা (নইলে ⅓ সেকেন্ড বাজতেই থাকত) */
static void audio_pause(int on)
{
    if (!ath_running) return;
    pthread_mutex_lock(&mtx);
    a_paused = on;
    if (on) a_reset_req = 1;
    pthread_cond_broadcast(&cnd);
    pthread_mutex_unlock(&mtx);
}

static void start_decoder(void)
{
    quit_req = 0; eof = 0; seek_req = 0;
    q_clear_locked();
    if (pthread_create(&dth, NULL, decode_thread, NULL) == 0) dth_running = 1;
    start_audio();                               /* ধাপ ৩৩ঘ */
}

static void stop_decoder(void)
{
    stop_audio();                                /* ধাপ ৩৩ঘ */
    if (!dth_running) return;
    pthread_mutex_lock(&mtx);
    quit_req = 1;
    pthread_cond_broadcast(&cnd);
    pthread_mutex_unlock(&mtx);
    pthread_join(dth, NULL);
    dth_running = 0;
}

static void request_seek(double t)
{
    if (t < 0) t = 0;
    if (duration > 0 && t > duration - 0.5) t = duration > 0.5 ? duration - 0.5 : 0;
    pthread_mutex_lock(&mtx);
    seek_req = 1;
    seek_to = t;
    pthread_cond_broadcast(&cnd);
    pthread_mutex_unlock(&mtx);
}

/* ---------- --info ---------- */
static int show_info(const char *path)
{
    unsigned i;
    if (open_media(path, 1) < 0 && !ic) { fprintf(stderr, "rozplay: %s\n", err_msg); return 1; }
    printf("%s\n  format: %s (%s)\n  duration: %.2f s, bitrate %lld kb/s\n", path, ic->iformat->name,
           ic->iformat->long_name ? ic->iformat->long_name : "", duration, (long long)(ic->bit_rate / 1000));
    for (i = 0; i < ic->nb_streams; i++) {
        AVCodecParameters *p = ic->streams[i]->codecpar;
        const AVCodecDescriptor *d = avcodec_descriptor_get(p->codec_id);
        if (p->codec_type == AVMEDIA_TYPE_VIDEO)
            printf("  #%u video: %s %dx%d%s\n", i, d ? d->name : "?", p->width, p->height, (int)i == vst ? "  (played)" : "");
        else if (p->codec_type == AVMEDIA_TYPE_AUDIO)
            printf("  #%u sound: %s %d Hz, %d ch  (played when there is a sound card)\n", i, d ? d->name : "?",
                   p->sample_rate, p->ch_layout.nb_channels);
        else
            printf("  #%u %s: %s\n", i, av_get_media_type_string(p->codec_type) ? av_get_media_type_string(p->codec_type) : "other",
                   d ? d->name : "?");
    }
    if (err_msg[0]) printf("  note: %s\n", err_msg);
    close_media();
    return 0;
}

/* ---------- জানালা ---------- */
static void fmt_time(char *b, size_t n, double t)
{
    int s = t < 0 ? 0 : (int)t;
    if (s >= 3600) snprintf(b, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(b, n, "%d:%02d", s / 60, s % 60);
}

/* ভিডিওর জায়গায় আঁটানো আয়তক্ষেত্র */
static void fit_rect(int aw, int ah, int *x, int *y, int *w, int *h)
{
    int fw = aw, fh = (int)(aw / vid_aspect);
    if (fh > ah) { fh = ah; fw = (int)(ah * vid_aspect); }
    if (fw < 2) fw = 2;
    if (fh < 2) fh = 2;
    *w = fw; *h = fh;
    *x = (aw - fw) / 2; *y = (ah - fh) / 2;
}

static void window_title(void)
{
    char t[300];
    const char *b = strrchr(cur_path, '/');
    snprintf(t, sizeof t, "%s - rozplay", (g_title[0] && !strcmp(cur_path, fol_path)) ? g_title :   /* ধাপ ৩৩জ */
             b ? b + 1 : (cur_path[0] ? cur_path : "rozplay"));
    gfx_set_title(t);
}

/* ---------- subtitle (.srt) — ১.৫ ---------- */
struct sub_line { double a, b; char *text; };
static struct sub_line *subs;
static int n_subs, subs_on = 1;
static double sub_delay;                   /* সেকেন্ড; + = লেখা পরে আসে */
static char sub_path[1024];
static gfx_font *sub_font;
static int sub_font_px;
static long sub_msg_until;                 /* "Subtitles +0.3 s" কতক্ষণ দেখানো */
static char sub_msg[80];

static void free_subs(void)
{
    int i;
    for (i = 0; i < n_subs; i++) free(subs[i].text);
    free(subs);
    subs = NULL;
    n_subs = 0;
    sub_path[0] = 0;
    sub_delay = 0;
}

static int srt_time(const char *p, double *t)     /* 00:01:02,345 (বা .345) */
{
    int h, m, sec, ms = 0;
    if (sscanf(p, "%d:%d:%d", &h, &m, &sec) != 3) return 0;
    p = strpbrk(p, ",.");
    if (p) ms = atoi(p + 1);
    *t = h * 3600.0 + m * 60.0 + sec + ms / 1000.0;
    return 1;
}

static int sub_cmp(const void *x, const void *y)
{
    const struct sub_line *a = x, *b = y;
    return a->a < b->a ? -1 : a->a > b->a;
}

/* .srt পড়া: UTF-8 (BOM থাকলেও), CRLF, <i>/<b>/<font ...> ট্যাগ বাদ, এক বাক্যে কয়েক লাইন */
static int load_srt(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[2048], text[4096];
    double a = 0, b = 0;
    int have = 0, cap = 0, first = 1;
    size_t tl = 0;
    if (!f) return -1;
    free_subs();
    text[0] = 0;
    for (;;) {
        char *e = fgets(line, sizeof line, f), *p = line, *arrow;
        if (e) {
            if (first && (unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
            first = 0;
            p[strcspn(p, "\r\n")] = 0;
        }
        if (!e || !p[0]) {                            /* ফাঁকা লাইন = একটা বাক্য শেষ */
            if (have && tl) {
                if (n_subs == cap) {
                    struct sub_line *ns = realloc(subs, (size_t)(cap ? cap * 2 : 256) * sizeof *subs);
                    if (!ns) break;
                    subs = ns;
                    cap = cap ? cap * 2 : 256;
                }
                subs[n_subs].a = a; subs[n_subs].b = b; subs[n_subs].text = strdup(text);
                if (subs[n_subs].text) n_subs++;
            }
            have = 0; tl = 0; text[0] = 0;
            if (!e) break;
            continue;
        }
        if (!have && (arrow = strstr(p, "-->")) != NULL) {
            if (srt_time(p, &a) && srt_time(arrow + 3 + strspn(arrow + 3, " "), &b)) have = 1;
            continue;
        }
        if (!have) continue;                          /* বাক্যের নম্বর */
        {
            char *q;
            if (tl && tl < sizeof text - 2) text[tl++] = '\n';
            for (q = p; *q && tl < sizeof text - 1; q++) {
                if (*q == '<' || (*q == '{' && q[1] == '\\')) {   /* <i>, </b>, {\an8} */
                    char close = *q == '<' ? '>' : '}', *z = strchr(q, close);
                    if (z) { q = z; continue; }
                }
                text[tl++] = *q;
            }
            text[tl] = 0;
        }
    }
    fclose(f);
    if (n_subs == 0) { free_subs(); return -1; }
    qsort(subs, (size_t)n_subs, sizeof *subs, sub_cmp);
    snprintf(sub_path, sizeof sub_path, "%s", path);
    return 0;
}

/* ভিডিওর পাশের .srt খোঁজা: movie.srt, movie.bn.srt, movie.en.srt, movie.mp4.srt */
static void find_subs(const char *video)
{
    static const char *const suf[] = { ".srt", ".bn.srt", ".en.srt" };
    char base[1024], p[1100];
    char *dot, *sl;
    int i;
    free_subs();
    if (!video || !video[0]) return;
    snprintf(base, sizeof base, "%s", video);
    dot = strrchr(base, '.');
    sl = strrchr(base, '/');
    if (dot && (!sl || dot > sl)) *dot = 0;
    for (i = 0; i < 3; i++) {
        snprintf(p, sizeof p, "%s%s", base, suf[i]);
        if (load_srt(p) == 0) return;
    }
    snprintf(p, sizeof p, "%s.srt", video);
    load_srt(p);
}

static const char *sub_at(double t)              /* এই মুহূর্তের লেখা (নেই = NULL) */
{
    int lo = 0, hi = n_subs - 1, i, best = -1;
    t -= sub_delay;
    while (lo <= hi) {                            /* শুরু ≤ t এমন শেষটা */
        int mid = (lo + hi) / 2;
        if (subs[mid].a <= t) { best = mid; lo = mid + 1; } else hi = mid - 1;
    }
    for (i = best; i >= 0 && i > best - 4; i--)  /* একটু ওপরে-নিচে মেশা বাক্যও */
        if (t < subs[i].b) return subs[i].text;
    return NULL;
}

/* ছবির নিচে মাঝখানে: শব্দ ধরে লাইন ভাঙা, আধা-স্বচ্ছ কালো পটি, সাদা লেখা (বাংলা ফন্ট fallback-এ) */
static void draw_sub(gfx_surface *s, const char *txt, int fx, int fy, int fw, int fh)
{
    char lines[8][512];
    int nl = 0, px = fh / 16, lh, i, maxw = fw * 9 / 10, y;
    const char *p = txt;
    gfx_font *F;
    if (px < 16) px = 16;
    if (px > 40) px = 40;
    if (px != sub_font_px) {
        if (sub_font) gfx_font_free(sub_font);
        sub_font = gfx_font_system(0, px);
        sub_font_px = px;
    }
    F = sub_font;
    lh = F ? gfx_font_height(F) + 4 : 20;
    while (*p && nl < 8) {                        /* '\n' আর চওড়া ধরে ভাঙা */
        char cur[512] = "", word[512];
        size_t cl = 0;
        while (*p && *p != '\n') {
            size_t wl = 0;
            char tryb[1030];
            while (*p == ' ') p++;
            while (*p && *p != ' ' && *p != '\n' && wl < sizeof word - 1) word[wl++] = *p++;
            word[wl] = 0;
            if (!wl) break;
            snprintf(tryb, sizeof tryb, "%s%s%s", cur, cl ? " " : "", word);
            if (cl && gfx_text_width(F, tryb) > maxw) {
                snprintf(lines[nl++], sizeof lines[0], "%s", cur);
                if (nl >= 8) break;
                snprintf(cur, sizeof cur, "%s", word);
            } else snprintf(cur, sizeof cur, "%s", tryb);
            cl = strlen(cur);
        }
        if (cl && nl < 8) snprintf(lines[nl++], sizeof lines[0], "%s", cur);
        if (*p == '\n') p++;
    }
    y = fy + fh - fh / 14 - nl * lh;
    for (i = 0; i < nl; i++, y += lh) {
        int w = gfx_text_width(F, lines[i]), x = fx + (fw - w) / 2;
        gfx_fill_rect_alpha(s, x - 8, y - 2, w + 16, lh, GFX_RGBA(0, 0, 0, 160));
        gfx_text(s, F, x + 1, y + 1, lines[i], GFX_BLACK);       /* হালকা ছায়া */
        gfx_text(s, F, x, y, lines[i], GFX_WHITE);
    }
}

static int is_srt(const char *p)
{
    size_t l = strlen(p);
    return l > 4 && !strcasecmp(p + l - 4, ".srt");
}

/* ধাপ ৩৭ত: Bluetooth স্পিকার/হেডফোনের বোতাম — rozbtd (AVRCP) /tmp/.rozmedia-তে "ক্রম কমান্ড" লেখে
 * (play pause stop next prev)। নতুন ক্রম এলে কমান্ডটা ফেরত; প্রোগ্রাম খোলার আগের কমান্ড নয়। */
static const char *media_poll(void)
{
    static unsigned last;
    static int primed;
    static char cmd[16];
    unsigned seq;
    FILE *f = fopen("/tmp/.rozmedia", "r");
    if (!f) { primed = 1; return NULL; }
    if (fscanf(f, "%u %15s", &seq, cmd) != 2) { fclose(f); return NULL; }
    fclose(f);
    if (!primed) { primed = 1; last = seq; return NULL; }
    if (seq == last) return NULL;
    last = seq;
    return cmd;
}

/* ধাপ ৪২al: আইকনের বোতাম। ৩৭দ-র ui_do_icon, UG_PAUSE আর UG_SUBTITLES GitHub-এর librozui-তে নেই, তাই এখানেই (কাজ আর জায়গা একই)।
 * tip = মাউস রাখলে ওপরে লেখা; on = চালু (accent রঙ) */
#define RP_PAUSE (-10)
#define RP_SUBS  (-11)
static int icon_btn(ui_ctx *u, int x, int y, int sz, int glyph, const char *tip, int on)
{
    const struct ui_theme *t = ui_theme_get();
    int hov = ui_hover(u, x, y, sz, sz), gx = x + (sz - 20) / 2, gy = y + (sz - 20) / 2;
    uint32_t c = on ? t->accent : t->text;
    if (on) ug_fill_rrect(u->s, x, y, sz, sz, 8, ug_mix(t->face, t->accent, 25));
    else if (hov) ug_fill_rrect(u->s, x, y, sz, sz, 8, ug_mix(t->face, t->text, 12));
    if (glyph == RP_PAUSE) {
        ug_fill_rrect(u->s, gx + 4, gy + 3, 4, 14, 1, c);
        ug_fill_rrect(u->s, gx + 12, gy + 3, 4, 14, 1, c);
    } else if (glyph == RP_SUBS) {
        ug_stroke_rrect(u->s, gx, gy + 3, 20, 15, 3, c);
        gfx_fill_rect(u->s, gx + 4, gy + 10, 5, 2, c);
        gfx_fill_rect(u->s, gx + 11, gy + 10, 5, 2, c);
        gfx_fill_rect(u->s, gx + 4, gy + 13, 9, 2, c);
    } else {
        ug_glyph(u->s, glyph, gx, gy, 20, c);
    }
    if (hov && tip) {
        int w = gfx_text_width(NULL, tip) + 16, tx = x + sz / 2 - w / 2;
        if (tx + w > u->w - 4) tx = u->w - 4 - w;
        if (tx < 4) tx = 4;
        ug_fill_rrect(u->s, tx, y - 36, w, 24, 6, ug_mix(t->window_bg, t->text, 85));
        gfx_text(u->s, NULL, tx + 8, y - 32, tip, t->window_bg);
    }
    return ui_clicked(u, x, y, sz, sz);
}

int main(int argc, char **argv)
{
    ui_ctx U, *u = &U;
    const struct ui_theme *T;
    const char *file = NULL;
    long frames_limit = 0;
    int full = 0, playing = 0, ended = 0, cur_serial = -1, slider = 0, dragging = 0;
    int ww = 800, wh = 450 + BAR_H, ai;
    long last_seek_ms = 0, play_start = 0;
    double base_pts = 0, shown_pts = 0;
    gfx_surface *cur = NULL;
    int have_cur = 0, last_mx = -1, last_my = -1;
    long changed_at = 0;

    for (ai = 1; ai < argc; ai++) {
        if (!strcmp(argv[ai], "--info") && ai + 1 < argc) return show_info(argv[ai + 1]);
        else if (!strcmp(argv[ai], "--frames") && ai + 1 < argc) frames_limit = atol(argv[++ai]);
        else if (!strcmp(argv[ai], "--follow") && ai + 1 < argc) fol_size = atoll(argv[++ai]);      /* ধাপ ৩৩জ */
        else if (!strcmp(argv[ai], "--title") && ai + 1 < argc) snprintf(g_title, sizeof g_title, "%s", argv[++ai]);
        else if (!strcmp(argv[ai], "--audio") && ai + 1 < argc) snprintf(aud_path, sizeof aud_path, "%s", argv[++ai]);   /* ৩৩ঠ */
        else if (!strcmp(argv[ai], "--audio-follow") && ai + 1 < argc) afol_size = atoll(argv[++ai]);
        else if (!strcmp(argv[ai], "--version")) { printf("rozplay %s (FFmpeg %s)\n", VERSION, av_version_info()); return 0; }
        else if (!strcmp(argv[ai], "-h") || !strcmp(argv[ai], "--help")) {
            printf("usage: rozplay [FILE]          play a video in a window\n"
                   "       rozplay --info FILE     format, length and streams\n"
                   "       rozplay --frames N FILE stop after N frames (test)\n"
                   "       rozplay --follow SIZE [--title T] FILE   play a file that is still downloading\n"
                   "       rozplay --audio AFILE [--audio-follow ASIZE] FILE   sound from a separate file\n"
                   "keys: Space pause, Left/Right 5 s, Up/Down 1 min, Home start, F full picture, O open, Q quit\n"
                   "      S subtitles on/off, [ ] subtitles 0.1 s earlier/later (movie.srt next to the video)\n");
            return 0;
        } else file = argv[ai];
    }
    av_log_set_level(AV_LOG_ERROR);
    if (file && fol_size > 0) {                                /* ধাপ ৩৩জ */
        snprintf(fol_path, sizeof fol_path, "%s", file);
        if ((fol_fd = open(file, O_RDONLY)) < 0) fol_size = 0;
    }
    if (aud_path[0] && file) snprintf(aud_for, sizeof aud_for, "%s", file);                     /* ধাপ ৩৩ঠ */
    if (aud_path[0] && afol_size > 0 && (afol_fd = open(aud_path, O_RDONLY)) < 0) afol_size = 0;

    if (file && open_media(file, 0) == 0) {
        int mw = 1180, mh = 660, w = vid_w, h = (int)(vid_w / vid_aspect);
        if (w > mw) { h = h * mw / w; w = mw; }
        if (h > mh) { w = w * mh / h; h = mh; }
        if (w < 360) { h = h * 360 / (w ? w : 1); w = 360; }
        ww = w; wh = h + BAR_H;
    } else if (file) {
        fprintf(stderr, "rozplay: %s: %s\n", file, err_msg);
        close_media();
    }
    if (gfx_init_window("rozplay", ww, wh) < 0) {
        fprintf(stderr, "rozplay: needs the screen (/dev/fb0)\n");
        return 1;
    }
    ui_init(u);
    T = ui_theme_get();
    if (vst >= 0) {
        window_title();
        find_subs(fol_size > 0 ? NULL : file);       /* ১.৫: পাশের .srt (নামতে থাকা ফাইলে নয়) */
        want_w = ww; want_h = wh - BAR_H;
        start_decoder();
        playing = 1;
        play_start = gfx_ticks_ms();
    }

    while (ui_run(u)) {
        gfx_surface *s = u->s;
        int W = u->w, H = u->h, vh = full ? H : H - BAR_H, fx, fy, fw, fh;
        long now = u->now;
        double clock;
        int newframe = 0, k = u->key;
        {   /* ধাপ ৩৭ত: স্পিকারের বোতাম = নিজের কী (play = Space; next = ১ মিনিট সামনে, prev = শুরু) */
            const char *mc = media_poll();
            if (mc && !k) {
                if (!strcmp(mc, "play")) k = ' ';
                else if ((!strcmp(mc, "pause") || !strcmp(mc, "stop")) && playing) k = ' ';
                else if (!strcmp(mc, "next")) k = GFX_KEY_UP;
                else if (!strcmp(mc, "prev")) k = GFX_KEY_HOME;
            }
        }

        if (vst >= 0) fit_rect(W, vh, &fx, &fy, &fw, &fh);
        else { fx = fy = 0; fw = W; fh = vh; }

        /* ঘড়ি */
        clock = playing ? base_pts + (now - play_start) / 1000.0 : shown_pts;
        /* ধাপ ৩৩ঘ: শব্দ চললে ঘড়ি = শব্দ (শেষ মাপের পর থেকে বাড়িয়ে) */
        if (playing && snd_on && g_aclock_serial == cur_serial && cur_serial >= 0 && now - g_aclock_ms < 500) {
            clock = g_aclock + (now - g_aclock_ms) / 1000.0;
            base_pts = clock; play_start = now;      /* শব্দ থামলে এখান থেকে ঘড়ি চলে */
        }
        if (playing && (fol_waiting || afol_waiting)) {   /* ধাপ ৩৩জ: তথ্যের অপেক্ষায় — ঘড়ি থামানো (৩৩ঠ: শব্দেরও) */
            clock = shown_pts; base_pts = shown_pts; play_start = now;
        }
        g_clock = clock;
        g_clock_serial = cur_serial;

        /* সারি থেকে সময় হওয়া ফ্রেম নেওয়া (পুরোনো serial বাদ) */
        if (vst >= 0) {
            pthread_mutex_lock(&mtx);
            want_w = fw; want_h = fh;
            while (q_n > 0) {
                struct vframe *f = &q[q_r];
                if (f->serial != serial) { q_r = (q_r + 1) % NQ; q_n--; continue; }
                if (f->serial != cur_serial) {               /* seek/শুরুর পরের প্রথম ফ্রেম: ঘড়ি এখানে */
                    cur_serial = f->serial;
                    base_pts = f->pts;
                    play_start = now;
                    clock = base_pts;
                } else if (playing && f->pts > clock + 0.002) break;
                else if (!playing && have_cur) break;
                /* এই ফ্রেম দেখানো — surface অদলবদল */
                {
                    gfx_surface *tmp = cur;
                    cur = f->s;
                    f->s = tmp;
                }
                have_cur = 1;
                shown_pts = f->pts;
                g_last_show = now;
                newframe = 1;
                n_shown++;
                q_r = (q_r + 1) % NQ;
                q_n--;
                if (!playing) break;
            }
            pthread_cond_broadcast(&cnd);
            if (eof && q_n == 0 && playing && clock > shown_pts + frame_dur) { playing = 0; ended = 1; }
            pthread_mutex_unlock(&mtx);
        }
        if (frames_limit && n_shown >= frames_limit) ui_quit(u);

        /* ---------- কী আর মাউস ---------- */
        if (vst >= 0) {
            double t = shown_pts;
            if (k == ' ' || k == 'k') {
                if (ended) { request_seek(0); ended = 0; playing = 1; }
                else if (playing) { playing = 0; audio_pause(1); }
                else { playing = 1; base_pts = shown_pts; play_start = now; audio_pause(0); if (snd_on) { request_seek(shown_pts); cur_serial = -1; } }
                u->key = 0;
            } else if (k == GFX_KEY_LEFT || k == GFX_KEY_RIGHT || k == GFX_KEY_UP || k == GFX_KEY_DOWN || k == GFX_KEY_HOME) {
                double d = k == GFX_KEY_LEFT ? -5 : k == GFX_KEY_RIGHT ? 5 : k == GFX_KEY_UP ? 60 : -60;
                request_seek(k == GFX_KEY_HOME ? 0 : t + d);
                ended = 0; cur_serial = -1;
                u->key = 0;
            } else if (k == 'f' || k == 'F') { full = !full; u->key = 0; }
            else if ((k == 's' || k == 'S') && n_subs) {                  /* ১.৫: subtitle */
                subs_on = !subs_on;
                snprintf(sub_msg, sizeof sub_msg, "Subtitles %s", subs_on ? "on" : "off");
                sub_msg_until = now + 1500; u->key = 0;
            } else if ((k == '[' || k == ']') && n_subs) {
                sub_delay += k == ']' ? 0.1 : -0.1;
                if (sub_delay > -0.05 && sub_delay < 0.05) sub_delay = 0;
                snprintf(sub_msg, sizeof sub_msg, "Subtitles %+.1f s", sub_delay);
                sub_msg_until = now + 1500; u->key = 0;
            }
            if (u->dclick && u->my < vh) full = !full;          /* ছবিতে ডাবল-ক্লিক = পুরো-ছবি */
        }
        if (k == 27) { if (full) full = 0; else ui_quit(u); u->key = 0; }
        if (k == 'q' || k == 'Q' || k == 17) ui_quit(u);

        /* ---------- আঁকা: ভিডিও ---------- */
        if (have_cur && cur) {
            gfx_fill_rect(s, 0, 0, W, fy, GFX_BLACK);
            gfx_fill_rect(s, 0, fy + fh, W, vh - fy - fh, GFX_BLACK);
            gfx_fill_rect(s, 0, fy, fx, fh, GFX_BLACK);
            gfx_fill_rect(s, fx + fw, fy, W - fx - fw, fh, GFX_BLACK);
            if (cur->w == fw && cur->h == fh) gfx_blit(s, fx, fy, cur, 0, 0, fw, fh);
            else gfx_blit_scaled(s, fx, fy, fw, fh, cur);               /* মাপ বদলের মাঝে */
            if (n_subs && subs_on) {                                    /* ১.৫ */
                const char *st = sub_at(shown_pts);
                if (st) draw_sub(s, st, fx, fy, fw, fh);
            }
            if (sub_msg_until > now) {
                int mw2 = gfx_text_width(NULL, sub_msg) + 20;
                gfx_fill_rect_alpha(s, W - mw2 - 10, 10, mw2, 26, GFX_RGBA(0, 0, 0, 170));
                gfx_text(s, NULL, W - mw2, 15, sub_msg, GFX_WHITE);
            }
            if (fol_waiting || afol_waiting) {                          /* ধাপ ৩৩জ */
                gfx_fill_rect_alpha(s, 10, 10, 112, 26, GFX_RGBA(0, 0, 0, 170));
                gfx_text(s, NULL, 18, 15, "Buffering...", GFX_WHITE);
            }
        } else {
            gfx_fill_rect(s, 0, 0, W, vh, GFX_BLACK);
            gfx_text(s, NULL, 20, vh / 2 - 20, vst >= 0 ? "Loading..." :
                     (err_msg[0] ? err_msg : "rozplay - open a video (O, or the folder icon)"), GFX_RGB(200, 200, 200));
            if (vst < 0 && !err_msg[0])
                gfx_text(s, NULL, 20, vh / 2 + 4, "MP4, MKV, WebM, AVI, MOV ... with sound", GFX_RGB(140, 140, 140));
        }

        /* ---------- নিয়ন্ত্রণের ফিতা ---------- */
        if (!full) {
            int by = H - BAR_H, x = 8, sw;
            char a[32], b[32], tl[80];
            ui_panel(s, 0, by, W, BAR_H, T->face, 1);
            /* ধাপ ৩৭দ: লেখার বোতাম → আইকন (কাজ আগের মতো)। আগে ui_do_button(u, x, by + 8, 70, 28, "Pause"/"Play"),
             * "CC"/"cc" (42), "Open" (W - 78, 70) */
            if (icon_btn(u, x, by + 6, 32, playing ? RP_PAUSE : UG_PLAY, playing ? "Pause (Space)" : "Play (Space)", 0) && vst >= 0) {
                if (ended) { request_seek(0); ended = 0; playing = 1; }
                else if (playing) { playing = 0; audio_pause(1); }
                else { playing = 1; base_pts = shown_pts; play_start = now; audio_pause(0); if (snd_on) { request_seek(shown_pts); cur_serial = -1; } }
            }
            x += 40;                                    /* ৩৭দ: আগে 78 */
            fmt_time(a, sizeof a, shown_pts);
            fmt_time(b, sizeof b, duration);
            snprintf(tl, sizeof tl, "%s / %s", a, b);
            gfx_text(s, NULL, x, by + 14, tl, T->text);
            x += 120;
            sw = W - x - 8 - 32 - 8 - (has_audio ? 70 : 0) - (n_subs ? 40 : 0);   /* ৩৭দ: আগে … - 70 - 8 - … - (n_subs ? 48 : 0) */
            if (sw > 60 && duration > 0) {
                if (!dragging) slider = (int)(shown_pts * 10);
                if (ui_do_slider(u, x, by + 12, sw, &slider, 0, (int)(duration * 10))) {
                    dragging = 1;
                    if (now - last_seek_ms > 250) {
                        request_seek(slider / 10.0); last_seek_ms = now; ended = 0; cur_serial = -1;
                    }
                }
                if (dragging && !(u->buttons & GFX_BUTTON_LEFT)) {
                    dragging = 0;
                    request_seek(slider / 10.0); ended = 0; cur_serial = -1;
                }
            }
            if (has_audio) gfx_text(s, NULL, W - 40 - 70, by + 14, snd_on ? "sound" : "no sound", T->text_dim);
            if (n_subs) {                                               /* ১.৫: subtitle দেখানো/লুকানো */
                int cx = W - 40 - (has_audio ? 70 : 0) - 40;            /* ৩৭দ: আগে W - 78 - … - 48 */
                if (icon_btn(u, cx, by + 6, 32, RP_SUBS, subs_on ? "Subtitles on (S)" : "Subtitles off (S)", subs_on)) {
                    subs_on = !subs_on;
                    snprintf(sub_msg, sizeof sub_msg, "Subtitles %s", subs_on ? "on" : "off");
                    sub_msg_until = now + 1500;
                }
            }
            if (icon_btn(u, W - 40, by + 6, 32, UG_FOLDER_OPEN, "Open a video (O)", 0) || k == 'o' || k == 'O') {
                char path[1024];
                snprintf(path, sizeof path, "%s", cur_path[0] ? cur_path : roz_home("Videos/"));
                u->key = 0;
                int fok = ui_filedlg("Open a video", path, sizeof path, 0);
                if (fok && is_srt(path) && vst >= 0) {
                    if (load_srt(path) == 0) {                          /* ১.৫: চলতি ভিডিওর subtitle */
                        subs_on = 1;
                        snprintf(sub_msg, sizeof sub_msg, "Subtitles: %d lines", n_subs);
                    } else snprintf(sub_msg, sizeof sub_msg, "Cannot read the subtitles");
                    sub_msg_until = now + 2500;
                } else if (fok && !is_srt(path)) {
                    stop_decoder();
                    close_media();
                    have_cur = 0; ended = 0; cur_serial = -1; shown_pts = 0;
                    if (open_media(path, 0) == 0) {
                        int vw2 = vid_w, vh2 = (int)(vid_w / vid_aspect);
                        if (vw2 > 1180) { vh2 = vh2 * 1180 / vw2; vw2 = 1180; }
                        if (vh2 > 660) { vw2 = vw2 * 660 / vh2; vh2 = 660; }
                        window_title();
                        find_subs(path);                                /* ১.৫ */
                        gfx_set_size(vw2 < 360 ? 360 : vw2, vh2 + BAR_H);
                        want_w = fw; want_h = fh;
                        start_decoder();
                        playing = 1; play_start = gfx_ticks_ms(); base_pts = 0;
                    } else {
                        close_media();
                    }
                }
            }
        }

        /* পরের ফ্রেমের জন্য জাগা: চললে ফ্রেমের সময়ে, থামলে শুধু ঘটনায় */
        u->tick_ms = (playing || (vst >= 0 && !have_cur)) ? 10 : 300;   /* ৩৭ত: থামা অবস্থায়ও স্পিকারের বোতাম দেখা (আগে 0) */
        /* কিছু বদলায়নি (নতুন ফ্রেম নেই, ইনপুট নেই) — পর্দায় পাঠানো নয়; প্রতি ১০ ms-এর ঘুম সস্তা থাকে।
         * কিছু বদলালে (কী, ক্লিক, মাপ) পরের ২০০ ms সব ফ্রেম পাঠানো — নতুন বিন্যাস পরের ফ্রেমেই আঁকা হয় */
        if (k || u->pressed || u->released || u->dclick || u->resized || dragging || u->mx != last_mx || u->my != last_my)
            changed_at = now;
        {                                            /* ধাপ ৩৩জ: "Buffering..." দেখানো/সরানোও একটা বদল */
            static int last_wait = -1;
            int wnow = fol_waiting || afol_waiting;
            if (wnow != last_wait) { changed_at = now; last_wait = wnow; }
        }
        {                                            /* ১.৫: subtitle বা তার বার্তা বদলানোও একটা বদল */
            static const char *last_sub;
            static int last_msg;
            const char *cs = n_subs && subs_on ? sub_at(shown_pts) : NULL;
            int mnow = sub_msg_until > now;
            if (cs != last_sub || mnow != last_msg) { changed_at = now; last_sub = cs; last_msg = mnow; }
        }
        if (!newframe && playing && have_cur && now - changed_at > 200)
            u->skip_present = 1;
        last_mx = u->mx; last_my = u->my;
    }

    stop_decoder();
    if (frames_limit || getenv("ROZPLAY_STATS"))
        printf("rozplay: shown %ld, decoded %ld, dropped %ld, %.1f s\n", n_shown, n_decoded, n_dropped,
               (gfx_ticks_ms() - play_start) / 1000.0);
    close_media();
    free_subs();
    if (sub_font) gfx_font_free(sub_font);
    gfx_quit();
    return 0;
}
