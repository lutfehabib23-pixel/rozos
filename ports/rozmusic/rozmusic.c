/*
 * rozmusic — rozOS-এর গান বাজানোর প্রোগ্রাম (ধাপ ৩৩চ)
 *
 *   rozmusic                    খালি তালিকা (Add দিয়ে গান)
 *   rozmusic FILE               এই গান, আর একই ফোল্ডারের বাকি গানগুলো তালিকায়
 *   rozmusic FILE1 FILE2 ...    এই গানগুলো
 *
 * FFmpeg (libavformat/libavcodec/libswresample) দিয়ে MP3, WAV, OGG, FLAC, M4A/AAC, OPUS, WMA ...
 * খোলে, 16-bit stereo-তে বদলে /dev/dsp-তে বাজায় (help sound)। গানের ভেতরের ছবি (অ্যালবামের
 * মলাট — MP3-র ID3 APIC, M4A/FLAC-এর cover) দেখায়, না থাকলে একটা সুরের চিহ্ন। নাম, শিল্পী,
 * অ্যালবাম metadata থেকে। কী: Space থামা/চালু, ←/→ ৫ সেকেন্ড, N/P পরের/আগের, ↑/↓ ভলিউম,
 * R বারবার (repeat), S এলোমেলো (shuffle), O গান যোগ, Q বন্ধ।
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <time.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/soundcard.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozhome.h>                            /* ধাপ ৪২al: নিজের ফোল্ডার */
#include <rozglyph.h>                           /* ধাপ ৪২ao: বোতামের বদলে আইকন */
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswresample/swresample.h>
#include <libavutil/channel_layout.h>

#define VERSION "1.0"
#define MAXT 2000

/* ---------- তালিকা ---------- */
static char *tracks[MAXT];
static char *labels[MAXT];
static int ntracks, cur = -1, list_sel = -1, list_top;
static int repeat_on, shuffle_on;

static int is_audio(const char *n)
{
    static const char *const ext[] = { ".mp3", ".wav", ".ogg", ".oga", ".opus", ".flac", ".m4a", ".aac", ".wma",
                                       ".aiff", ".aif", ".mka", ".ac3", ".mp2", ".amr", NULL };
    size_t a = strlen(n);
    int i;
    for (i = 0; ext[i]; i++) {
        size_t b = strlen(ext[i]);
        if (a > b && !strcasecmp(n + a - b, ext[i])) return 1;
    }
    return 0;
}

static void add_track(const char *path)
{
    const char *b = strrchr(path, '/');
    int i;
    if (ntracks >= MAXT) return;
    for (i = 0; i < ntracks; i++) if (!strcmp(tracks[i], path)) return;
    tracks[ntracks] = strdup(path);
    labels[ntracks] = strdup(b ? b + 1 : path);
    if (tracks[ntracks] && labels[ntracks]) ntracks++;
}

static int cmp_str(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

/* একই ফোল্ডারের সব গান (নামের ক্রমে) */
static void add_folder_of(const char *path)
{
    char dir[1024], *names[MAXT];
    const char *b = strrchr(path, '/');
    DIR *d;
    struct dirent *e;
    int n = 0, i;
    if (b) snprintf(dir, sizeof dir, "%.*s", (int)(b - path), path);
    else snprintf(dir, sizeof dir, ".");
    if (!dir[0]) snprintf(dir, sizeof dir, "/");
    d = opendir(dir);
    if (!d) { add_track(path); return; }
    while ((e = readdir(d)) != NULL && n < MAXT)
        if (e->d_name[0] != '.' && is_audio(e->d_name)) {
            char full[1300];
            snprintf(full, sizeof full, "%s/%s", strcmp(dir, "/") ? dir : "", e->d_name);
            names[n] = strdup(full);
            if (names[n]) n++;
        }
    closedir(d);
    qsort(names, (size_t)n, sizeof(names[0]), cmp_str);
    for (i = 0; i < n; i++) { add_track(names[i]); free(names[i]); }
    add_track(path);
}

/* ---------- বাজানোর থ্রেড ---------- */
static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cnd = PTHREAD_COND_INITIALIZER;
static pthread_t pth;
static int dsp = -1, dsp_rate = 48000;
static volatile int p_quit, p_paused, p_seek_req, p_load_req, p_ended, p_playing;
static volatile double p_seek_to, p_pos, p_dur;
static char p_path[1100], p_err[200];
/* metadata (মূল থ্রেড পড়ে, gen বদলালে) */
static char m_title[256], m_artist[256], m_album[256], m_info[128];
static unsigned char *m_cover;
static int m_cover_len;
static volatile int m_gen;

static void meta_get(AVDictionary *d, const char *key, char *out, size_t n)
{
    AVDictionaryEntry *e = av_dict_get(d, key, NULL, AV_DICT_IGNORE_SUFFIX);
    if (e && e->value && !out[0]) snprintf(out, n, "%s", e->value);
}

/* ---------- ধাপ ৪৩ক: গানটা আগে থেকে RAM-এ ----------
 * /dev/dsp-তে মাত্র ~৩৪০ ms শব্দ জমা থাকে। আগে যে থ্রেড বাজায় সে-ই ডিস্ক থেকে পড়ত, তাই বড় প্রোগ্রাম (ব্রাউজার) খোলার
 * সময় ডিস্ক ব্যস্ত থাকলে গান আটকে যেত। এখন আলাদা একটা থ্রেড পুরো ফাইলটা RAM-এ আনে, আর FFmpeg সেখান থেকে পড়ে। যে অংশ এখনো
 * আসেনি (শুরুতে, বা দূরে seek) সেটা সোজা ফাইল থেকে — তাই শুরু হতে দেরি নেই। SONG_MAX-এর বড় ফাইলে, বা RAM না
 * পেলে, শুধু সামনের SONG_MAX বা কিছুই নয়: বাকিটা আগের মতো ফাইল থেকে। */
#define SONG_MAX   (256L * 1024 * 1024)
#define SONG_STEP  (256 * 1024)
#define SONG_IO    (32 * 1024)
static struct song {
    int fd;
    int64_t size, pos;
    uint8_t *ram;
    int64_t keep;                    /* RAM-এ যতটা আসবে */
    volatile int64_t have;           /* এসেছে; শুধু বাড়ে, লেখার পরে */
    volatile int stop;
    pthread_t th;
    int running;
} song = { .fd = -1 };

static void *song_loader(void *arg)
{
    int64_t at = 0;
    (void)arg;
    while (!song.stop && at < song.keep) {
        int64_t want = song.keep - at < SONG_STEP ? song.keep - at : SONG_STEP;
        ssize_t n = pread(song.fd, song.ram + at, (size_t)want, (off_t)at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;                       /* পড়া গেল না: বাকিটা song_read নিজে চেষ্টা করে */
        at += n;
        __atomic_store_n(&song.have, at, __ATOMIC_RELEASE);
    }
    return NULL;
}

static int song_read(void *arg, uint8_t *buf, int len)
{
    int64_t have = __atomic_load_n(&song.have, __ATOMIC_ACQUIRE);
    ssize_t n;
    (void)arg;
    if (song.pos < have) {
        if (len > have - song.pos) len = (int)(have - song.pos);
        memcpy(buf, song.ram + song.pos, (size_t)len);
        song.pos += len;
        return len;
    }
    do n = pread(song.fd, buf, (size_t)len, (off_t)song.pos); while (n < 0 && errno == EINTR);
    if (n < 0) return AVERROR(errno);
    if (n == 0) return AVERROR_EOF;
    song.pos += n;
    return (int)n;
}

static int64_t song_seek(void *arg, int64_t off, int whence)
{
    (void)arg;
    whence &= ~AVSEEK_FORCE;
    if (whence == AVSEEK_SIZE) return song.size;
    if (whence == SEEK_CUR) off += song.pos;
    else if (whence == SEEK_END) off += song.size;
    else if (whence != SEEK_SET) return AVERROR(EINVAL);
    if (off < 0) return AVERROR(EINVAL);
    return song.pos = off;
}

static void song_close(AVIOContext **io)
{
    if (song.running) {
        song.stop = 1;
        pthread_join(song.th, NULL);
    }
    if (*io) {
        av_freep(&(*io)->buffer);
        avio_context_free(io);
    }
    free(song.ram);
    if (song.fd >= 0) close(song.fd);
    memset(&song, 0, sizeof song);
    song.fd = -1;
}

/* NULL = এভাবে হলো না (সাধারণ ফাইল নয়, বা RAM নেই): FFmpeg নিজে খুলবে, আগের মতো */
static AVIOContext *song_open(const char *path)
{
    AVIOContext *io = NULL;
    struct stat st;
    uint8_t *buf;
    song.fd = open(path, O_RDONLY | O_CLOEXEC);
    if (song.fd < 0 || fstat(song.fd, &st) < 0 || !S_ISREG(st.st_mode)) { song_close(&io); return NULL; }
    song.size = st.st_size;
    song.keep = song.size < SONG_MAX ? song.size : SONG_MAX;
    buf = av_malloc(SONG_IO);
    io = buf ? avio_alloc_context(buf, SONG_IO, 0, NULL, song_read, NULL, song_seek) : NULL;
    if (!io) { av_free(buf); song_close(&io); return NULL; }
    song.ram = song.keep > 0 ? malloc((size_t)song.keep) : NULL;
    if (song.ram) song.running = pthread_create(&song.th, NULL, song_loader, NULL) == 0;
    return io;
}

#ifndef PR_ROZ_THREAD_NICE
#define PR_ROZ_THREAD_NICE 0x524F5A01            /* ধাপ ৪১খ */
#endif

/* ধাপ ৪৩খ: জমা শব্দ বাদ, আর পরের লেখায় ~২ s জমা (আগে ~৩৪০ ms) — কম্পিউটার একটু আটকালেও গান চলে। RESET সীমাটা আগের মতো
 * করে দেয়, তাই প্রতিবার আবার চাওয়া। pause, seek, পরের গান এটা দিয়েই যায়, তাই সাথে সাথে। পুরোনো কার্নেল যতটা পারে দেয় */
static void dsp_deep(void)
{
    int frag = (94 << 16) | 12;
    if (dsp >= 0) ioctl(dsp, SNDCTL_DSP_SETFRAGMENT, &frag);
}

static void dsp_restart(void)
{
    if (dsp >= 0) ioctl(dsp, SNDCTL_DSP_RESET, 0);
    dsp_deep();
}

static void *player(void *arg)
{
    AVFormatContext *ic = NULL;
    AVIOContext *io = NULL;
    AVCodecContext *dec = NULL;
    SwrContext *swr = NULL;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *fr = av_frame_alloc();
    uint8_t *out = NULL;
    int out_cap = 0, ast = -1, heard_all = 0;
    double next_pts = 0;
    (void)arg;
    (void)prctl(PR_ROZ_THREAD_NICE, -5L, 0L, 0L, 0L);   /* ধাপ ৪৩ক: শব্দ আগে পালা পায়; পুরোনো কার্নেলে কিছু হয় না */
    for (;;) {
        int r;
        pthread_mutex_lock(&mtx);
        while (!p_quit && !p_load_req && (p_paused || !ic) && !p_seek_req) pthread_cond_wait(&cnd, &mtx);
        if (p_quit) { pthread_mutex_unlock(&mtx); break; }
        if (p_load_req) {                            /* নতুন গান */
            char path[1100];
            p_load_req = 0;
            snprintf(path, sizeof path, "%s", p_path);
            pthread_mutex_unlock(&mtx);
            if (heard_all) dsp_deep();               /* আগেরটা শেষ পর্যন্ত বেজেছে — বাদ দেওয়ার কিছু নেই, পরেরটা দ্রুত শুরু */
            else dsp_restart();
            heard_all = 0;
            swr_free(&swr);
            if (dec) avcodec_free_context(&dec);
            if (ic) avformat_close_input(&ic);
            song_close(&io);
            ast = -1;
            p_err[0] = 0;
            p_pos = 0; p_dur = 0; p_ended = 0;
            /* ধাপ ৩৬চ (RAM বাগ): FFmpeg MP3 ইত্যাদিতে প্রতিটি প্যাকেটের জন্য seek-index-এ একটা ঘর যোগ করে
             * (~৩৮টা/সেকেন্ড, ডিফল্ট সীমা 1 MiB) — বাজার সাথে সাথে RAM বাড়ত। 64 KiB সীমা: পুরোনো ঘর অর্ধেক হয়ে
             * জায়গা থাকে, seek আগের মতোই চলে (MP3-র TOC/bitrate দিয়ে) */
            ic = avformat_alloc_context();
            if (ic) ic->max_index_size = 64 * 1024;
            io = song_open(path);
            if (ic && io) ic->pb = io;              /* ৪৩ক; avformat_close_input এটা ছাড়ে না, song_close ছাড়ে */
            if (avformat_open_input(&ic, path, NULL, NULL) == 0 && avformat_find_stream_info(ic, NULL) >= 0) {
                const AVCodec *c = NULL;
                unsigned i;
                ast = av_find_best_stream(ic, AVMEDIA_TYPE_AUDIO, -1, -1, &c, 0);
                if (ast >= 0 && c && (dec = avcodec_alloc_context3(c)) != NULL) {
                    avcodec_parameters_to_context(dec, ic->streams[ast]->codecpar);
                    if (avcodec_open2(dec, c, NULL) < 0) avcodec_free_context(&dec);
                }
                pthread_mutex_lock(&mtx);
                m_title[0] = m_artist[0] = m_album[0] = 0;
                meta_get(ic->metadata, "title", m_title, sizeof m_title);
                meta_get(ic->metadata, "artist", m_artist, sizeof m_artist);
                meta_get(ic->metadata, "album_artist", m_artist, sizeof m_artist);
                meta_get(ic->metadata, "album", m_album, sizeof m_album);
                if (ast >= 0) {
                    meta_get(ic->streams[ast]->metadata, "title", m_title, sizeof m_title);
                    meta_get(ic->streams[ast]->metadata, "artist", m_artist, sizeof m_artist);
                }
                free(m_cover); m_cover = NULL; m_cover_len = 0;
                for (i = 0; i < ic->nb_streams; i++)              /* অ্যালবামের মলাট */
                    if ((ic->streams[i]->disposition & AV_DISPOSITION_ATTACHED_PIC) && ic->streams[i]->attached_pic.size > 0) {
                        m_cover = malloc((size_t)ic->streams[i]->attached_pic.size);
                        if (m_cover) {
                            memcpy(m_cover, ic->streams[i]->attached_pic.data, (size_t)ic->streams[i]->attached_pic.size);
                            m_cover_len = ic->streams[i]->attached_pic.size;
                        }
                        break;
                    }
                if (dec)
                    snprintf(m_info, sizeof m_info, "%s, %d Hz, %d ch%s%s", avcodec_get_name(dec->codec_id), dec->sample_rate,
                             dec->ch_layout.nb_channels, ic->bit_rate > 0 ? ", " : "", "");
                if (dec && ic->bit_rate > 0) {
                    size_t l = strlen(m_info);
                    snprintf(m_info + l, sizeof m_info - l, "%lld kb/s", (long long)ic->bit_rate / 1000);
                }
                p_dur = ic->duration > 0 ? (double)ic->duration / AV_TIME_BASE : 0;
                m_gen++;
                pthread_mutex_unlock(&mtx);
                for (i = 0; i < ic->nb_streams; i++) if ((int)i != ast) ic->streams[i]->discard = AVDISCARD_ALL;
            }
            if (!dec) {
                snprintf(p_err, sizeof p_err, "Cannot play this file");
                if (ic) avformat_close_input(&ic);
                p_ended = 1;
            }
            next_pts = 0;
            continue;
        }
        if (p_seek_req) {
            double t = p_seek_to;
            p_seek_req = 0;
            pthread_mutex_unlock(&mtx);
            if (ic && dec) {
                avformat_seek_file(ic, -1, INT64_MIN, (int64_t)(t * AV_TIME_BASE), INT64_MAX, 0);
                avcodec_flush_buffers(dec);
                dsp_restart();
                next_pts = t;
                p_pos = t;
            }
            continue;
        }
        pthread_mutex_unlock(&mtx);
        /* একটা প্যাকেট */
        r = av_read_frame(ic, pkt);
        if (r < 0) {                                 /* শেষ — জমা শব্দ বাজা পর্যন্ত */
            /* ধাপ ৪৩খ: আগে SYNC; জমা এখন ~২ s, তাই অপেক্ষার মাঝেও pause, seek আর অন্য গান সাথে সাথে। তখন গান বন্ধ নয়:
             * pause-এর পরে একই জায়গা থেকে আবার চলে */
            int left = 0;
            double over = 0;                         /* শেষ শব্দটা কখন শোনা যাবে (এখন থেকে জমা যতটা) */
            struct timespec ts;
            if (dsp >= 0 && ioctl(dsp, SNDCTL_DSP_GETODELAY, &left) == 0 && left > 0) {
                clock_gettime(CLOCK_MONOTONIC, &ts);
                over = ts.tv_sec + ts.tv_nsec / 1e9 + (double)left / (dsp_rate * 4.0);
            }
            while (over > 0 && !p_quit && !p_load_req && !p_seek_req && !p_paused) {
                double rest;
                clock_gettime(CLOCK_MONOTONIC, &ts);
                rest = over - (ts.tv_sec + ts.tv_nsec / 1e9);
                if (rest <= 0) break;
                if (!p_paused) p_pos = next_pts - rest;
                usleep(rest < 0.01 ? (unsigned)(rest * 1e6) + 1 : 10000);
            }
            if (p_quit || p_load_req || p_seek_req || p_paused) continue;
            heard_all = 1;
            avformat_close_input(&ic);
            p_ended = 1;
            continue;
        }
        if (pkt->stream_index != ast) { av_packet_unref(pkt); continue; }
        if (avcodec_send_packet(dec, pkt) < 0) { av_packet_unref(pkt); continue; }
        av_packet_unref(pkt);
        while (avcodec_receive_frame(dec, fr) == 0) {
            int n, need, delay = 0;
            double pts = fr->best_effort_timestamp != AV_NOPTS_VALUE ?
                         fr->best_effort_timestamp * av_q2d(ic->streams[ast]->time_base) : next_pts;
            AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
            if (!swr) {
                if (swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_S16, dsp_rate, &fr->ch_layout,
                                        (enum AVSampleFormat)fr->format, fr->sample_rate, 0, NULL) < 0 || swr_init(swr) < 0) {
                    swr_free(&swr);
                    av_frame_unref(fr);
                    break;
                }
            }
            need = (int)av_rescale_rnd(swr_get_delay(swr, fr->sample_rate) + fr->nb_samples, dsp_rate, fr->sample_rate,
                                       AV_ROUND_UP) + 32;
            if (need * 4 > out_cap) { av_free(out); out_cap = need * 4; out = av_malloc((size_t)out_cap); }
            if (!out) break;
            n = swr_convert(swr, &out, need, (const uint8_t **)fr->extended_data, fr->nb_samples);
            if (n > 0 && dsp >= 0) {
                const uint8_t *w = out;
                int bytes = n * 4;
                while (bytes > 0 && !p_quit && !p_seek_req && !p_load_req) {
                    ssize_t k = write(dsp, w, (size_t)bytes);
                    if (k <= 0) break;
                    w += k; bytes -= (int)k;
                }
            }
            if (dsp < 0 && fr->sample_rate > 0)            /* কার্ড নেই: আসল গতিতে এগোনো (চুপচাপ) */
                usleep((unsigned)((double)fr->nb_samples * 1000000.0 / fr->sample_rate));
            next_pts = pts + (double)fr->nb_samples / fr->sample_rate;
            if (dsp < 0 || ioctl(dsp, SNDCTL_DSP_GETODELAY, &delay) < 0) delay = 0;
            /* ৪৩খ: pause হলে p_pos যেমন ছিল থাকে (জমা শব্দ বাদ গেছে, তাই এখনকার হিসাব ~২ s এগিয়ে), আর এই ফ্রেমের যেটুকু
             * RESET-এর পরে লেখা হলো সেটাও বাদ — থামার পরে একটু শব্দ শোনা যেত */
            if (p_paused) dsp_restart();
            else p_pos = next_pts - (double)delay / (dsp_rate * 4.0);
            av_frame_unref(fr);
            if (p_seek_req || p_load_req || p_paused) break;
        }
    }
    swr_free(&swr);
    if (dec) avcodec_free_context(&dec);
    if (ic) avformat_close_input(&ic);
    song_close(&io);
    av_free(out);
    av_frame_free(&fr);
    av_packet_free(&pkt);
    return NULL;
}

static void load_track(int i)
{
    if (i < 0 || i >= ntracks) return;
    cur = i;
    list_sel = i;
    pthread_mutex_lock(&mtx);
    snprintf(p_path, sizeof p_path, "%s", tracks[i]);
    p_load_req = 1;
    p_paused = 0;
    p_ended = 0;
    p_seek_req = 0;
    pthread_cond_broadcast(&cnd);
    pthread_mutex_unlock(&mtx);
}

static void seek_to(double t)
{
    if (t < 0) t = 0;
    if (p_dur > 0 && t > p_dur - 0.2) t = p_dur - 0.2;
    pthread_mutex_lock(&mtx);
    p_seek_to = t;
    p_seek_req = 1;
    pthread_cond_broadcast(&cnd);
    pthread_mutex_unlock(&mtx);
}

static void set_pause(int on)
{
    double at = p_pos;
    pthread_mutex_lock(&mtx);
    p_paused = on;
    pthread_cond_broadcast(&cnd);
    pthread_mutex_unlock(&mtx);
    if (on) { if (dsp >= 0) ioctl(dsp, SNDCTL_DSP_RESET, 0); }   /* জমা শব্দ এখনই থামে */
    else seek_to(at);                                             /* ঠিক যেখানে থেমেছিল */
}

static int next_index(int dir)
{
    if (ntracks <= 0) return -1;
    if (shuffle_on && ntracks > 1) {
        int k;
        do k = rand() % ntracks; while (k == cur);
        return k;
    }
    if (cur + dir >= 0 && cur + dir < ntracks) return cur + dir;
    return repeat_on ? (dir > 0 ? 0 : ntracks - 1) : -1;
}

/* ---------- ভলিউম (/dev/mixer) ---------- */
static int vol_get(void)
{
    int m = open("/dev/mixer", O_RDONLY), v = -1;
    if (m >= 0) { int x; if (ioctl(m, SOUND_MIXER_READ_VOLUME, &x) == 0) v = x & 0xFF; close(m); }
    return v;
}

static void vol_set(int v)
{
    int m = open("/dev/mixer", O_RDWR), x;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    x = v | (v << 8);
    if (m >= 0) { ioctl(m, SOUND_MIXER_WRITE_VOLUME, &x); close(m); }
}

/* ---------- আঁকা ---------- */
static void fmt_time(char *b, size_t n, double t)
{
    int s = t > 0 ? (int)t : 0;
    if (s >= 3600) snprintf(b, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(b, n, "%d:%02d", s / 60, s % 60);
}

static void draw_note(gfx_surface *s, int x, int y, int sz, uint32_t bg, uint32_t fg)
{
    gfx_fill_round_rect(s, x, y, sz, sz, 10, bg);
    gfx_fill_circle(s, x + sz * 36 / 100, y + sz * 70 / 100, sz / 9, fg);
    gfx_fill_circle(s, x + sz * 68 / 100, y + sz * 62 / 100, sz / 9, fg);
    gfx_fill_rect(s, x + sz * 36 / 100 + sz / 9 - 3, y + sz * 26 / 100, 4, sz * 44 / 100, fg);
    gfx_fill_rect(s, x + sz * 68 / 100 + sz / 9 - 3, y + sz * 18 / 100, 4, sz * 44 / 100, fg);
    gfx_thick_line(s, x + sz * 36 / 100 + sz / 9 - 1, y + sz * 27 / 100, x + sz * 68 / 100 + sz / 9 - 1, y + sz * 19 / 100,
                   6, fg);
}

static void text_fit(gfx_surface *s, int x, int y, int w, const char *t, uint32_t c)
{
    char b[300];
    int n;
    snprintf(b, sizeof b, "%s", t);
    n = (int)strlen(b);
    while (n > 3 && gfx_text_width(NULL, b) > w) { n--; b[n] = 0; if (n > 3) { b[n - 1] = '.'; b[n - 2] = '.'; } }
    gfx_text(s, NULL, x, y, b, c);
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

/* ধাপ ৪২ao: আইকনের বোতাম (rozplay 1.5.3-এর icon_btn-এর মতো; librozui-তে ui_do_icon এখনো নেই)। tip = মাউস রাখলে ওপরে লেখা;
 * on = চালু (accent রঙ) */
#define RM_PAUSE   (-10)
#define RM_PREV    (-11)
#define RM_NEXT    (-12)
#define RM_SHUFFLE (-13)
static int icon_btn(ui_ctx *u, int x, int y, int sz, int glyph, const char *tip, int on)
{
    const struct ui_theme *t = ui_theme_get();
    int hov = ui_hover(u, x, y, sz, sz), gx = x + (sz - 20) / 2, gy = y + (sz - 20) / 2;
    uint32_t c = on ? t->accent : t->text;
    if (on) ug_fill_rrect(u->s, x, y, sz, sz, 8, ug_mix(t->face, t->accent, 25));
    else if (hov) ug_fill_rrect(u->s, x, y, sz, sz, 8, ug_mix(t->face, t->text, 12));
    if (glyph == RM_PAUSE) {
        ug_fill_rrect(u->s, gx + 4, gy + 3, 4, 14, 1, c);
        ug_fill_rrect(u->s, gx + 12, gy + 3, 4, 14, 1, c);
    } else if (glyph == RM_PREV) {                             /* |◀ */
        gfx_fill_rect(u->s, gx + 3, gy + 4, 3, 12, c);
        gfx_fill_triangle(u->s, gx + 17, gy + 4, gx + 17, gy + 16, gx + 7, gy + 10, c);
    } else if (glyph == RM_NEXT) {                             /* ▶| */
        gfx_fill_triangle(u->s, gx + 3, gy + 4, gx + 3, gy + 16, gx + 13, gy + 10, c);
        gfx_fill_rect(u->s, gx + 14, gy + 4, 3, 12, c);
    } else if (glyph == RM_SHUFFLE) {                          /* দুটো কাটাকুটি তীর */
        gfx_line(u->s, gx + 2, gy + 5, gx + 17, gy + 15, c);
        gfx_line(u->s, gx + 2, gy + 6, gx + 17, gy + 16, c);
        gfx_line(u->s, gx + 2, gy + 15, gx + 17, gy + 5, c);
        gfx_line(u->s, gx + 2, gy + 16, gx + 17, gy + 6, c);
        gfx_fill_triangle(u->s, gx + 19, gy + 5, gx + 14, gy + 3, gx + 15, gy + 8, c);
        gfx_fill_triangle(u->s, gx + 19, gy + 15, gx + 14, gy + 17, gx + 15, gy + 12, c);
    } else {
        ug_glyph(u->s, glyph, gx, gy, 20, c);
    }
    if (hov && tip) {
        int w = gfx_text_width(NULL, tip) + 16, tx = x + sz / 2 - w / 2;
        if (tx + w > u->w - 4) tx = u->w - 4 - w;
        if (tx < 4) tx = 4;
        ug_fill_rrect(u->s, tx, y - 30, w, 24, 6, ug_mix(t->window_bg, t->text, 85));
        gfx_text(u->s, NULL, tx + 8, y - 26, tip, t->window_bg);
    }
    return ui_clicked(u, x, y, sz, sz);
}

int main(int argc, char **argv)
{
    ui_ctx U, *u = &U;
    gfx_surface *cover = NULL;
    int seen_gen = -1, slider = 0, dragging = 0, vol = 70, have_dsp, i;
    long last_vol_read = 0;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--version")) { printf("rozmusic %s (FFmpeg %s)\n", VERSION, av_version_info()); return 0; }
        if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            printf("usage: rozmusic [FILE ...]   play music (one file = its whole folder in the list)\n"
                   "keys: Space pause, Left/Right 5 s, N/P next/previous, Up/Down volume, R repeat, S shuffle, O add, Q quit\n");
            return 0;
        }
    }
    av_log_set_level(AV_LOG_QUIET);
    if (argc == 2) add_folder_of(argv[1]);
    else for (i = 1; i < argc; i++) add_track(argv[i]);

    dsp = open("/dev/dsp", O_WRONLY);
    have_dsp = dsp >= 0;
    if (have_dsp) {
        int fmt = AFMT_S16_LE, ch = 2;
        ioctl(dsp, SNDCTL_DSP_SETFMT, &fmt);
        ioctl(dsp, SNDCTL_DSP_CHANNELS, &ch);
        ioctl(dsp, SNDCTL_DSP_SPEED, &dsp_rate);
    }
    if (gfx_init_window("rozmusic", 760, 500) < 0) { fprintf(stderr, "rozmusic: needs the desktop\n"); return 1; }
    ui_init(u);
    srand((unsigned)gfx_ticks_ms());
    pthread_create(&pth, NULL, player, NULL);
    if (ntracks) {
        int start = 0;
        if (argc == 2) for (i = 0; i < ntracks; i++) if (!strcmp(tracks[i], argv[1]) ||
                                                       (strrchr(argv[1], '/') && !strcmp(labels[i], strrchr(argv[1], '/') + 1))) start = i;
        load_track(start);
    }
    vol = vol_get();

    while (ui_run(u)) {
        const struct ui_theme *T = ui_theme_get();
        gfx_surface *s = u->s;
        int W = u->w, H = u->h, k = u->key, art = 200, ax = 24, ay = 24, tx = ax + art + 24, by;
        char a[32], b[32], line[300];
        {   /* ধাপ ৩৭ত: স্পিকারের বোতাম = নিজের কী (play = Space: চললে থামে, থামা থাকলে চলে) */
            const char *mc = media_poll();
            if (mc && !k) {
                if (!strcmp(mc, "play")) k = ' ';
                else if ((!strcmp(mc, "pause") || !strcmp(mc, "stop")) && p_playing) k = ' ';
                else if (!strcmp(mc, "next")) k = 'n';
                else if (!strcmp(mc, "prev")) k = 'p';
            }
        }

        /* নতুন গানের তথ্য */
        if (m_gen != seen_gen) {
            pthread_mutex_lock(&mtx);
            seen_gen = m_gen;
            gfx_surface_free(cover);
            cover = m_cover ? gfx_load_image_stb(m_cover, m_cover_len) : NULL;
            pthread_mutex_unlock(&mtx);
            if (cur >= 0) {
                snprintf(line, sizeof line, "%s - rozmusic", m_title[0] ? m_title : labels[cur]);
                gfx_set_title(line);
            }
        }
        if (p_ended && cur >= 0 && !p_load_req) {          /* গান শেষ — পরেরটা */
            int nx = repeat_on && ntracks == 1 ? cur : next_index(1);
            p_ended = 0;
            if (nx >= 0) load_track(nx);
            else p_playing = 0;
        }
        p_playing = cur >= 0 && !p_paused && !p_ended;
        if (u->now - last_vol_read > 1000) { int v = vol_get(); if (v >= 0) vol = v; last_vol_read = u->now; }

        gfx_clear(s, T->window_bg);
        /* মলাট */
        if (cover) gfx_blit_scaled(s, ax, ay, art, art, cover);
        else draw_note(s, ax, ay, art, T->face, T->accent);
        gfx_round_rect(s, ax, ay, art, art, 10, T->line);
        /* নাম ইত্যাদি */
        if (cur >= 0) {
            text_fit(s, tx, ay + 6, W - tx - 20, m_title[0] ? m_title : labels[cur], T->text);
            text_fit(s, tx + 1, ay + 6, W - tx - 20, m_title[0] ? m_title : labels[cur], T->text);   /* মোটা */
            text_fit(s, tx, ay + 34, W - tx - 20, m_artist[0] ? m_artist : "Unknown artist", T->text_dim);
            if (m_album[0]) text_fit(s, tx, ay + 56, W - tx - 20, m_album, T->text_dim);
            text_fit(s, tx, ay + 86, W - tx - 20, p_err[0] ? p_err : m_info, p_err[0] ? GFX_RGB(200, 60, 50) : T->text_dim);
            snprintf(line, sizeof line, "Track %d of %d%s%s", cur + 1, ntracks, repeat_on ? "   Repeat" : "",
                     shuffle_on ? "   Shuffle" : "");
            gfx_text(s, NULL, tx, ay + 108, line, T->text_dim);
        } else {
            gfx_text(s, NULL, tx, ay + 6, "No music yet", T->text);
            gfx_text(s, NULL, tx, ay + 34, "Press + (or O) to choose songs,", T->text_dim);   /* ৪২ao: আগে "Add" */
            gfx_text(s, NULL, tx, ay + 56, "or double-click a song in Files.", T->text_dim);
        }
        if (!have_dsp) gfx_text(s, NULL, tx, ay + 132, "No sound card - nothing can be heard (help sound)", GFX_RGB(200, 60, 50));

        /* সময় আর টানার দাগ */
        by = ay + 150;
        fmt_time(a, sizeof a, p_pos);
        fmt_time(b, sizeof b, p_dur);
        gfx_text(s, NULL, tx, by + 4, a, T->text_dim);
        gfx_text(s, NULL, W - 20 - gfx_text_width(NULL, b), by + 4, b, T->text_dim);
        if (p_dur > 0) {
            int sx = tx + 54, sw = W - 20 - 54 - sx;
            if (!dragging) slider = (int)(p_pos * 10);
            if (ui_do_slider(u, sx, by, sw, &slider, 0, (int)(p_dur * 10))) dragging = 1;
            if (dragging && !(u->buttons & GFX_BUTTON_LEFT)) { dragging = 0; seek_to(slider / 10.0); }
        }

        /* বোতাম — ধাপ ৪২ao: লেখার বদলে আইকন, কাজ আর কী আগের মতো। আগে ui_do_button: "|<" 44, "Play"/"Pause" 80,
         * ">|" 44, "Repeat"/"Repeat*" 74, "Shuffle"/"Shuffle*" 74, "Add" 64 (ফাঁক 50, 86, 56, 80, 80, 80) */
        {
            int bx = ax, yy = ay + art + 16;
            if (icon_btn(u, bx, yy - 2, 34, RM_PREV, "Previous (P)", 0) || k == 'p' || k == 'P') {
                if (p_pos > 3) seek_to(0); else { int pv = next_index(-1); if (pv >= 0) load_track(pv); }
                u->key = 0;
            }
            bx += 40;
            if (icon_btn(u, bx, yy - 2, 34, p_playing ? RM_PAUSE : UG_PLAY, p_playing ? "Pause (Space)" : "Play (Space)", 0) || k == ' ') {
                if (cur < 0 && ntracks) load_track(list_sel >= 0 ? list_sel : 0);
                else if (cur >= 0 && !p_playing && p_ended) load_track(cur);
                else if (cur >= 0) set_pause(!p_paused);
                u->key = 0;
            }
            bx += 40;
            if (icon_btn(u, bx, yy - 2, 34, RM_NEXT, "Next (N)", 0) || k == 'n' || k == 'N') {
                int nx = next_index(1);
                if (nx >= 0) load_track(nx);
                u->key = 0;
            }
            bx += 52;
            if (icon_btn(u, bx, yy - 2, 34, UG_REFRESH, repeat_on ? "Repeat is on (R)" : "Repeat is off (R)", repeat_on) || k == 'r' || k == 'R') { repeat_on = !repeat_on; u->key = 0; }
            bx += 40;
            if (icon_btn(u, bx, yy - 2, 34, RM_SHUFFLE, shuffle_on ? "Shuffle is on (S)" : "Shuffle is off (S)", shuffle_on) || k == 's' || k == 'S') { shuffle_on = !shuffle_on; u->key = 0; }
            bx += 52;
            if (icon_btn(u, bx, yy - 2, 34, UG_ADD, "Add songs (O)", 0) || k == 'o' || k == 'O') {
                char path[1024];
                snprintf(path, sizeof path, "%s%s", cur >= 0 ? tracks[cur] : roz_home(""), cur >= 0 ? "" : "/");
                u->key = 0;
                if (ui_filedlg("Add a song", path, sizeof path, 0)) {
                    int was = ntracks;
                    if (ntracks == 0) add_folder_of(path); else add_track(path);
                    if (cur < 0 && ntracks > was) {
                        int st = was;
                        for (i = was; i < ntracks; i++) if (!strcmp(tracks[i], path)) st = i;
                        load_track(st);
                    }
                }
            }
            /* ভলিউম */
            if (have_dsp && vol >= 0) {
                int vx = bx + 80, vw = W - 20 - vx - 32 - 52, ov = vol;
                gfx_text(s, NULL, vx, yy + 6, "Vol", T->text_dim);
                if (vw > 40 && ui_do_slider(u, vx + 32, yy + 4, vw, &vol, 0, 100) && vol != ov) vol_set(vol);
                snprintf(line, sizeof line, "%d%%", vol);
                gfx_text(s, NULL, W - 52, yy + 6, line, T->text_dim);
                if (k == GFX_KEY_UP || k == GFX_KEY_DOWN) { vol += k == GFX_KEY_UP ? 5 : -5; vol_set(vol); vol = vol_get(); u->key = 0; }
            }
            if (k == GFX_KEY_LEFT || k == GFX_KEY_RIGHT) { seek_to(p_pos + (k == GFX_KEY_LEFT ? -5 : 5)); u->key = 0; }
        }

        /* তালিকা */
        {
            int ly = ay + art + 60, lh = H - ly - 12, r;
            if (lh > 40) {
                r = ui_do_list(u, ax, ly, W - 2 * ax, lh, (const char *const *)labels, ntracks, &list_sel, &list_top);
                if (r == 2 && list_sel >= 0) load_track(list_sel);         /* ডাবল-ক্লিক */
                if (k == '\n' && list_sel >= 0) { load_track(list_sel); u->key = 0; }
            }
        }
        if (k == 'q' || k == 'Q' || k == 17 || k == 27) ui_quit(u);
        u->tick_ms = 250;                                  /* সময় এগোয় */
    }
    pthread_mutex_lock(&mtx);
    p_quit = 1;
    pthread_cond_broadcast(&cnd);
    pthread_mutex_unlock(&mtx);
    if (dsp >= 0) ioctl(dsp, SNDCTL_DSP_RESET, 0);
    pthread_join(pth, NULL);
    if (dsp >= 0) close(dsp);
    gfx_surface_free(cover);
    gfx_quit();
    return 0;
}
