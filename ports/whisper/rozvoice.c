/* rozOS — rozvoice: কথা থেকে লেখা (whisper ধাপ খ) — whisper প্যাকেজের জানালা
 *
 *   rozvoice              জানালা: রেকর্ডিং বা যেকোনো শব্দ/ভিডিও ফাইল বেছে "Transcribe"
 *   rozvoice FILE         ফাইলটা বেছে নিয়ে সাথে সাথে শুরু (Sound recorder-এর "Transcribe",
 *                         Files-এর ডান-ক্লিক "Transcribe to text")
 *
 * ভেতরে /usr/bin/whisper চালায় (--progress), তার লেখা pipe দিয়ে পড়ে (O_NONBLOCK, ধাপ ৩৬ঢ):
 * "progress = N%" অগ্রগতির দাগে, বাকি লেখা ফলের ঘরে (বাংলা দেখা যায় — টার্মিনালে যায় না)।
 * ভাষা Auto / বাংলা / English, মডেল (বসানোগুলো), .srt, ইংরেজিতে অনুবাদ, সময় দেখানো।
 * ফল: Copy, Save as..., rozWord-এ খোলা, ফোল্ডার খোলা। জানালায় ফাইল টেনে আনলেও চলে।
 * Stop = পুরো process group-এ SIGTERM (whisper আর তার whisper-cli দুটোই থামে)।
 *
 * ধাপ গ — "Speak" (মুখে বলে লেখা): মাইক (/dev/dsp) পড়ে 16 kHz mono-তে বদলে দেয় একটা ছোট child
 * (rozvoice --capture), সেটা pipe দিয়ে whisper-listen-এ (মডেল একবার লোড, কথা-চুপ চিনে বাক্য ধরে)।
 * whisper-listen-এর লাইন: R শুনছে, V জোর, S কথা শুরু, P আন্দাজ, F চূড়ান্ত বাক্য, E ভুল। চূড়ান্ত
 * বাক্যগুলো লেখার ঘরে জমে (বাংলায় দেবনাগরী এলে বাংলা অক্ষরে)। Stop = দুটোকেই থামানো।
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <dirent.h>
#include <time.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <sys/soundcard.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozhome.h>

#define RECDIR   roz_home("Recordings")          /* ধাপ ৪২al: Sound recorder-এর মতোই নিজের ফোল্ডারে; আগে /home/Recordings */
#define MODELDIR "/usr/share/whisper/models"
#define MAXF     300
#define RESULT_MAX (256 * 1024)

/* ---------- ফাইলের তালিকা ---------- */
static char *fnames[MAXF];
static long fmtime[MAXF];
static int nf, fsel = -1, ftop;
static char cur_path[600];                 /* বাছাই করা ফাইল */

static int is_media(const char *n)
{
    static const char *const ext[] = { ".wav", ".mp3", ".flac", ".ogg", ".opus", ".m4a", ".aac", ".wma",
                                       ".mp4", ".mkv", ".webm", ".avi", ".mov", ".m4v", ".3gp", NULL };
    const char *d = strrchr(n, '.');
    int i;
    if (!d) return 0;
    for (i = 0; ext[i]; i++) if (!strcasecmp(d, ext[i])) return 1;
    return 0;
}

static void load_files(void)
{
    DIR *d = opendir(RECDIR);
    struct dirent *e;
    int i, j;
    for (i = 0; i < nf; i++) free(fnames[i]);
    nf = 0;
    if (!d) return;
    while ((e = readdir(d)) && nf < MAXF) {
        char p[700];
        struct stat st;
        if (e->d_name[0] == '.' || !is_media(e->d_name)) continue;
        snprintf(p, sizeof(p), "%s/%s", RECDIR, e->d_name);
        if (stat(p, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        fnames[nf] = strdup(e->d_name);
        fmtime[nf] = (long)st.st_mtime;
        if (fnames[nf]) nf++;
    }
    closedir(d);
    for (i = 1; i < nf; i++)                   /* নতুনটা ওপরে */
        for (j = i; j > 0 && fmtime[j] > fmtime[j - 1]; j--) {
            char *t = fnames[j]; long m = fmtime[j];
            fnames[j] = fnames[j - 1]; fmtime[j] = fmtime[j - 1];
            fnames[j - 1] = t; fmtime[j - 1] = m;
        }
}

/* ---------- মডেল ---------- */
static const char *const mnames[] = { "turbo", "small", "base", "tiny" };
static const char *const mfiles[] = { "large-v3-turbo", "small", "base", "tiny" };
static int have_model[4], any_model;

static void scan_models(void)
{
    static const char *const q[] = { "-q5_1", "-q5_0", "-q8_0", "" };
    int i, k;
    any_model = 0;
    for (i = 0; i < 4; i++) {
        have_model[i] = 0;
        for (k = 0; k < 4 && !have_model[i]; k++) {
            char p[300];
            snprintf(p, sizeof(p), MODELDIR "/ggml-%s%s.bin", mfiles[i], q[k]);
            if (access(p, R_OK) == 0) have_model[i] = 1;
        }
        any_model |= have_model[i];
    }
}

/* ---------- whisper চালানো ---------- */
static pid_t wpid = -1;
static int wfd = -1, percent, running, finished, failed, stopped;
static long t_start, t_used;
static int w_reaped, w_status;             /* প্রধান লুপের waitpid(-1) whisper-কে আগে তুলে নিলে */
static char lbuf[4096];
static int llen;
static char *result;                       /* ফলের লেখা (ui_do_textarea) */
static char status_msg[300], wrote_txt[700];

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void result_add(const char *line)
{
    size_t l = strlen(result), n = strlen(line);
    if (l + n + 2 >= RESULT_MAX) return;
    memcpy(result + l, line, n);
    result[l + n] = '\n';
    result[l + n + 1] = 0;
}

static int starts(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }

static void handle_line(char *s)
{
    char *p;
    while (*s == ' ') s++;
    if (!*s) return;
    if ((p = strstr(s, "progress ="))) {
        percent = atoi(p + 10);
        snprintf(status_msg, sizeof(status_msg), "Working... %d%%", percent);
        return;
    }
    if (starts(s, "read_audio_data:")) { snprintf(status_msg, sizeof(status_msg), "Loading the model and the sound..."); return; }
    if (starts(s, "whisper: reading the sound")) { snprintf(status_msg, sizeof(status_msg), "Reading the sound (ffmpeg)..."); return; }
    if (starts(s, "whisper: wrote ")) { snprintf(wrote_txt, sizeof(wrote_txt), "%s", s + 15); return; }
    if (starts(s, "whisper: Hindi")) return;
    if (starts(s, "whisper:") || starts(s, "whisper_") || starts(s, "output_") || starts(s, "main:") ||
        starts(s, "system_info") || starts(s, "ggml_") || starts(s, "error:")) {
        if (starts(s, "whisper:") || starts(s, "error:")) snprintf(status_msg, sizeof(status_msg), "%s", s);
        return;
    }
    result_add(s);
}

static void read_pipe(void)
{
    for (;;) {
        ssize_t n = read(wfd, lbuf + llen, sizeof(lbuf) - 1 - (size_t)llen);
        int i, st;
        if (n > 0) {
            llen += (int)n;
            lbuf[llen] = 0;
            for (;;) {                             /* "\n" বা "\r"-এ ভাঙা (অগ্রগতি "\r" দিয়ে আসতে পারে) */
                for (i = 0; i < llen && lbuf[i] != '\n' && lbuf[i] != '\r'; i++) { }
                if (i >= llen) break;
                lbuf[i] = 0;
                handle_line(lbuf);
                memmove(lbuf, lbuf + i + 1, (size_t)(llen - i - 1));
                llen -= i + 1;
                lbuf[llen] = 0;
            }
            if (llen >= (int)sizeof(lbuf) - 1) { lbuf[llen] = 0; handle_line(lbuf); llen = 0; }
            continue;
        }
        if (n < 0 && errno == EAGAIN) return;
        /* শেষ (n == 0) বা ভুল */
        if (llen) { lbuf[llen] = 0; handle_line(lbuf); llen = 0; }
        close(wfd);
        wfd = -1;
        if (w_reaped) st = w_status;
        else if (waitpid(wpid, &st, 0) != wpid) st = 1 << 8;
        failed = !(WIFEXITED(st) && WEXITSTATUS(st) == 0);
        w_reaped = 0;
        wpid = -1;
        running = 0;
        finished = 1;
        t_used = now_ms() - t_start;
        if (stopped) snprintf(status_msg, sizeof(status_msg), "Stopped");
        else if (failed) {
            if (!status_msg[0] || starts(status_msg, "Working") || starts(status_msg, "Loading"))
                snprintf(status_msg, sizeof(status_msg), "whisper could not finish (try another model, or help whisper)");
        } else {
            percent = 100;
            if (!result[0] && wrote_txt[0]) {        /* লেখা না এলে whisper-এর .txt থেকে */
                FILE *f = fopen(wrote_txt, "r");
                if (f) { size_t r = fread(result, 1, RESULT_MAX - 1, f); result[r] = 0; fclose(f); }
            }
            snprintf(status_msg, sizeof(status_msg), "Done in %ld.%ld s%s", t_used / 1000, (t_used % 1000) / 100,
                     result[0] ? "" : " - no speech found");
        }
        return;
    }
}

static void start_whisper(int lang, int model, int srt, int translate, int times)
{
    const char *av[24];
    int k = 0, pfd[2];
    static const char *const langs[] = { "auto", "bn", "en" };
    if (!cur_path[0] || running) return;
    av[k++] = "/usr/bin/whisper";
    av[k++] = "--progress";
    av[k++] = "-l"; av[k++] = langs[lang];
    if (model > 0) { av[k++] = "-m"; av[k++] = mnames[model - 1]; }
    if (srt) av[k++] = "--srt";
    if (translate) av[k++] = "--translate";
    if (!times) av[k++] = "--plain";
    av[k++] = cur_path;
    av[k] = NULL;
    if (pipe(pfd) < 0) { snprintf(status_msg, sizeof(status_msg), "Cannot start whisper (pipe)"); return; }
    wpid = fork();
    if (wpid < 0) { close(pfd[0]); close(pfd[1]); snprintf(status_msg, sizeof(status_msg), "Cannot start whisper"); return; }
    if (wpid == 0) {
        setpgid(0, 0);                             /* Stop-এ পুরো দলকে থামানো যায় */
        dup2(pfd[1], 1);
        dup2(pfd[1], 2);
        close(pfd[0]);
        close(pfd[1]);
        execv(av[0], (char *const *)av);
        _exit(127);
    }
    setpgid(wpid, wpid);
    close(pfd[1]);
    wfd = pfd[0];
    fcntl(wfd, F_SETFL, fcntl(wfd, F_GETFL) | O_NONBLOCK);
    result[0] = 0;
    llen = 0;
    percent = 0;
    running = 1;
    finished = failed = stopped = 0;
    wrote_txt[0] = 0;
    w_reaped = 0;
    t_start = now_ms();
    snprintf(status_msg, sizeof(status_msg), "Starting...");
}

static void stop_whisper(void)
{
    if (!running || wpid <= 0) return;
    stopped = 1;
    kill(-wpid, SIGTERM);
    snprintf(status_msg, sizeof(status_msg), "Stopping...");
}

/* ================= ধাপ গ: মুখে বলে লেখা ================= */

/* দেবনাগরী → বাংলা (whisper.c-র মতোই; বাংলায় ফাঁকা ঘরের জন্য কাছের অক্ষর) */
static unsigned deva_to_beng(unsigned c)
{
    switch (c) {
    case 0x0904: return 0x0985;
    case 0x090D: case 0x090E: return 0x098F;
    case 0x0911: case 0x0912: return 0x0993;
    case 0x0929: return 0x09A8;
    case 0x0931: return 0x09B0;
    case 0x0933: case 0x0934: return 0x09B2;
    case 0x0935: return 0x09AC;
    case 0x0945: case 0x0946: return 0x09C7;
    case 0x0949: case 0x094A: return 0x09CB;
    case 0x0958: return 0x0995;
    case 0x0959: return 0x0996;
    case 0x095A: return 0x0997;
    case 0x095B: return 0x099C;
    case 0x095C: return 0x09DC;
    case 0x095D: return 0x09DD;
    case 0x095E: return 0x09AB;
    case 0x095F: return 0x09DF;
    case 0x0964: case 0x0965: case 0x0950: return c;
    }
    if (c >= 0x0900 && c <= 0x097F) {
        unsigned b = c + 0x80;
        if (b == 0x0984 || b == 0x098D || b == 0x098E || b == 0x0991 || b == 0x0992 || b == 0x09A9 ||
            b == 0x09B1 || (b >= 0x09B3 && b <= 0x09B5) || b == 0x09BA || b == 0x09BB || b == 0x09C5 ||
            b == 0x09C6 || b == 0x09C9 || b == 0x09CA || (b >= 0x09CF && b <= 0x09D6) || (b >= 0x09D8 && b <= 0x09DB) ||
            b == 0x09DE || b == 0x09E4 || b == 0x09E5 || b > 0x09FE)
            return c;
        return b;
    }
    return c;
}

static void to_bangla(char *t)                     /* জায়গায় (একই বাইট সংখ্যা) */
{
    unsigned char *p = (unsigned char *)t;
    for (; *p; p++) {
        if (p[0] == 0xE0 && (p[1] == 0xA4 || p[1] == 0xA5) && p[2]) {
            unsigned c = ((unsigned)(p[0] & 0x0F) << 12) | ((unsigned)(p[1] & 0x3F) << 6) | (p[2] & 0x3F);
            unsigned d = deva_to_beng(c);
            p[1] = (unsigned char)(0x80 | ((d >> 6) & 0x3F));
            p[2] = (unsigned char)(0x80 | (d & 0x3F));
            p += 2;
        }
    }
}

static int cpu_avx2(void)                          /* whisper.c-র মতো: AVX2+FMA+F16C আর OS-এর YMM */
{
    unsigned a, b, c, d, xlo, xhi;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0), "c"(0));
    if (a < 7) return 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    if (!(c & (1u << 27)) || !(c & (1u << 28)) || !(c & (1u << 12)) || !(c & (1u << 29))) return 0;
    __asm__ volatile("xgetbv" : "=a"(xlo), "=d"(xhi) : "c"(0));
    if ((xlo & 6) != 6) return 0;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(7), "c"(0));
    return (b & (1u << 5)) != 0;
}

/* মডেলের ফাইল: idx 0..3 (turbo small base tiny); না থাকলে 0 */
static int model_file(int idx, char *out, size_t n)
{
    static const char *const q[] = { "-q5_1", "-q5_0", "-q8_0", "" };
    int k;
    for (k = 0; k < 4; k++) {
        snprintf(out, n, MODELDIR "/ggml-%s%s.bin", mfiles[idx], q[k]);
        if (access(out, R_OK) == 0) return 1;
    }
    return 0;
}

/* --capture: মাইক → stdout-এ 16 kHz mono s16le (কার্ড যা দেয় তা থেকে বদলে) */
/* মাইকের child: Sound recorder-এর মতোই 48000 Hz স্টেরিও চাওয়া (সব ড্রাইভারে পরীক্ষিত — USB মাইকও), তারপর
 * জোরালো চ্যানেলটা নিয়ে (একটা চ্যানেল চুপ থাকলে গড়ে জোর অর্ধেক হত) 16 kHz-এ নামানো (৩টা নমুনার গড় =
 * হালকা low-pass)। শেষ সেশনের শব্দ /tmp/rozvoice-live.wav-এ থাকে (সর্বোচ্চ ১০ মিনিট) — শোনা যায়, সমস্যা খোঁজা যায়।
 * SIGTERM (Stop) হলে DSP_RESET করে বেরোয়, যাতে পরের রেকর্ড পুরোনো শব্দ না পায়। */
static volatile sig_atomic_t cap_quit;
static void cap_term(int sig) { (void)sig; cap_quit = 1; }

static void wav_put(FILE *f, uint32_t bytes)
{
    unsigned char h[44];
    uint32_t v[] = { 36 + bytes, 16, 16000, 32000, bytes };
    memcpy(h, "RIFF", 4); memcpy(h + 4, &v[0], 4); memcpy(h + 8, "WAVEfmt ", 8); memcpy(h + 16, &v[1], 4);
    h[20] = 1; h[21] = 0; h[22] = 1; h[23] = 0;                     /* PCM, mono */
    memcpy(h + 24, &v[2], 4); memcpy(h + 28, &v[3], 4);
    h[32] = 2; h[33] = 0; h[34] = 16; h[35] = 0;
    memcpy(h + 36, "data", 4); memcpy(h + 40, &v[4], 4);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, 44, f);
    fseek(f, 0, SEEK_END);
}

static int capture_main(int save)        /* save = 0: /tmp/rozvoice-live.wav নয় (Rozy: `--capture --nosave`) */
{
    int fd = open("/dev/dsp", O_RDONLY), fmt = AFMT_S16_LE, ch = 2, hz = 48000;
    static int16_t in[4800 * 2];
    static int16_t out[4800];
    double pos = 0.0;                                  /* ইনপুটের কোন জায়গা থেকে পরের নমুনা */
    FILE *wf = save ? fopen("/tmp/rozvoice-live.wav", "wb") : NULL;
    uint32_t wbytes = 0;
    struct sigaction sa;
    if (fd < 0) return 1;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = cap_term;                          /* SA_RESTART নয়: read থেমে বেরোয় */
    sigaction(SIGTERM, &sa, NULL);
    ioctl(fd, SNDCTL_DSP_SETFMT, &fmt);
    ioctl(fd, SNDCTL_DSP_CHANNELS, &ch);
    ioctl(fd, SNDCTL_DSP_SPEED, &hz);
    if (ch < 1 || ch > 2) ch = 2;
    if (hz < 8000) hz = 48000;
    if (wf) wav_put(wf, 0);
    while (!cap_quit) {
        ssize_t r = read(fd, in, sizeof(in));
        int frames, n = 0, i, c = 0;
        double step = (double)hz / 16000.0;
        if (r <= 0) { if (r < 0 && errno == EINTR && !cap_quit) continue; break; }
        frames = (int)(r / 2) / ch;
        if (ch == 2) {                                 /* কোন চ্যানেলে শব্দ বেশি */
            long long el = 0, er = 0;
            for (i = 0; i < frames; i++) { el += (long long)in[2 * i] * in[2 * i]; er += (long long)in[2 * i + 1] * in[2 * i + 1]; }
            c = er > el ? 1 : 0;
        }
        if (hz == 48000) {                             /* ঠিক ৩ ভাগের এক: ৩টার গড় */
            static int acc, nc;
            for (i = 0; i < frames && n < 4800; i++) {
                acc += in[i * ch + c];
                if (++nc == 3) { out[n++] = (int16_t)(acc / 3); acc = 0; nc = 0; }
            }
        } else {                                       /* অন্য rate: দুই নমুনার মাঝামাঝি */
            while (pos < frames - 1 && n < 4800) {
                int a = (int)pos;
                double f = pos - a;
                out[n++] = (int16_t)(in[a * ch + c] * (1 - f) + in[(a + 1) * ch + c] * f);
                pos += step;
            }
            pos -= frames - 1 > 0 ? frames - 1 : 0;
            if (pos < 0) pos = 0;
        }
        if (n && write(1, out, (size_t)n * 2) != (ssize_t)n * 2) break;
        if (wf && wbytes < 16000u * 2 * 600) {         /* ১০ মিনিট পর্যন্ত */
            fwrite(out, 2, (size_t)n, wf);
            wbytes += (uint32_t)n * 2;
            wav_put(wf, wbytes);
        }
    }
    if (wf) { wav_put(wf, wbytes); fclose(wf); }
    ioctl(fd, SNDCTL_DSP_RESET, 0);
    close(fd);
    return 0;
}

static pid_t lv_pgid = -1, lv_cap = -1, lv_lis = -1;
static int lv_fd = -1, lv_on, lv_ready, lv_speaking, lv_level, lv_bn;
static char lv_partial[2048], lv_status[300];
static char lv_buf[8192];
static int lv_len;

static void live_stop(void)
{
    if (lv_pgid > 0) kill(-lv_pgid, SIGTERM);
    if (lv_cap > 0) kill(lv_cap, SIGTERM);
    if (lv_lis > 0) kill(lv_lis, SIGTERM);
    if (lv_fd >= 0) close(lv_fd);
    {                                              /* মাইকের child DSP_RESET করে নিজে বেরোয়; আটকে গেলে ১ সে পরে SIGKILL */
        int t, gone_c = lv_cap <= 0, gone_l = lv_lis <= 0;
        for (t = 0; t < 100 && !(gone_c && gone_l); t++) {
            if (!gone_c && waitpid(lv_cap, NULL, WNOHANG) != 0) gone_c = 1;   /* -1: আগেই তোলা */
            if (!gone_l && waitpid(lv_lis, NULL, WNOHANG) != 0) gone_l = 1;
            if (!(gone_c && gone_l)) usleep(10000);
        }
        if (!gone_c) { kill(lv_cap, SIGKILL); waitpid(lv_cap, NULL, 0); }
        if (!gone_l) { kill(lv_lis, SIGKILL); waitpid(lv_lis, NULL, 0); }
    }
    lv_fd = -1;
    lv_cap = lv_lis = lv_pgid = -1;
    lv_on = lv_ready = lv_speaking = 0;
    lv_level = 0;
    lv_partial[0] = 0;
}

static void live_add_final(char *t)
{
    size_t l = strlen(result);
    while (*t == ' ') t++;
    if (!*t) return;
    if (lv_bn) to_bangla(t);
    if (l && result[l - 1] != '\n' && result[l - 1] != ' ' && l + 1 < RESULT_MAX) { result[l++] = ' '; result[l] = 0; }
    if (l + strlen(t) + 2 < RESULT_MAX) strcat(result, t);
}

static void live_line(char *s)
{
    if (s[0] == 'R') { lv_ready = 1; snprintf(lv_status, sizeof(lv_status), "Listening - speak now"); }
    else if (s[0] == 'V') lv_level = atoi(s + 1);
    else if (s[0] == 'S') { lv_speaking = 1; snprintf(lv_status, sizeof(lv_status), "Hearing you..."); }
    else if (s[0] == 'W') snprintf(lv_status, sizeof(lv_status), "Writing the sentence...");
    else if (s[0] == 'P') { snprintf(lv_partial, sizeof(lv_partial), "%s", s[1] ? s + 2 : ""); if (lv_bn) to_bangla(lv_partial); }
    else if (s[0] == 'F') {
        live_add_final(s[1] ? s + 2 : s + 1);
        lv_partial[0] = 0;
        lv_speaking = 0;
        snprintf(lv_status, sizeof(lv_status), "Listening - speak now");
    } else if (s[0] == 'E') snprintf(lv_status, sizeof(lv_status), "%s", s[1] ? s + 2 : "error");
}

static void live_read(void)
{
    for (;;) {
        ssize_t n = read(lv_fd, lv_buf + lv_len, sizeof(lv_buf) - 1 - (size_t)lv_len);
        int i;
        if (n > 0) {
            lv_len += (int)n;
            for (;;) {
                for (i = 0; i < lv_len && lv_buf[i] != '\n'; i++) { }
                if (i >= lv_len) break;
                lv_buf[i] = 0;
                live_line(lv_buf);
                memmove(lv_buf, lv_buf + i + 1, (size_t)(lv_len - i - 1));
                lv_len -= i + 1;
            }
            if (lv_len >= (int)sizeof(lv_buf) - 1) lv_len = 0;
            continue;
        }
        if (n < 0 && errno == EAGAIN) return;
        /* শেষ: whisper-listen বন্ধ হয়ে গেছে */
        {
            int was_ready = lv_ready;
            live_stop();
            if (!was_ready && !lv_status[0]) snprintf(lv_status, sizeof(lv_status), "Could not start listening (no microphone? help sound)");
            else if (!strncmp(lv_status, "Listening", 9) || !strncmp(lv_status, "Hearing", 7) || !strncmp(lv_status, "Loading", 7))
                snprintf(lv_status, sizeof(lv_status), "Stopped");
        }
        return;
    }
}

static void live_start(int lang, int model, int translate, const char *self)
{
    static const char *const langs[] = { "auto", "bn", "en" };
    static const int order_bn[] = { 0, 1, 2, 3 }, order_other[] = { 1, 2, 3, 0 };
    char mpath[300], bin[200], cbuf[1100], thr[16];
    const char *av[16];
    const char *prompt = NULL;
    int pa[2], po[2], k = 0, i, ok = 0;
    if (lv_on) return;
    lv_status[0] = 0;
    if (access("/dev/dsp", R_OK) != 0) { snprintf(lv_status, sizeof(lv_status), "No microphone found (help sound)"); return; }
    if (model > 0) ok = model_file(model - 1, mpath, sizeof(mpath));
    else
        for (i = 0; i < 4 && !ok; i++) ok = model_file(lang == 1 ? order_bn[i] : order_other[i], mpath, sizeof(mpath));
    if (!ok) { snprintf(lv_status, sizeof(lv_status), "No model - rozpkg install whisper-model-turbo"); return; }
    snprintf(bin, sizeof(bin), "/usr/libexec/whisper/whisper-listen-%s", cpu_avx2() ? "avx2" : "sse");
    if (access(bin, X_OK) != 0) snprintf(bin, sizeof(bin), "/usr/libexec/whisper/whisper-listen-sse");
    lv_bn = lang == 1;
    if (lv_bn) {                                   /* whisper.conf-এর prompt_bn, নইলে whisper-এর ডিফল্ট বাক্য */
        char cp[300], line[1100];
        const char *h = getenv("HOME");
        FILE *f;
        snprintf(cp, sizeof(cp), "%s/.config/whisper.conf", h && h[0] ? h : "/home");
        prompt = "\xe0\xa6\x86\xe0\xa6\xae\xe0\xa6\xbf \xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\x82\xe0\xa6\xb2\xe0\xa6\xbe\xe0\xa6\xaf\xe0\xa6\xbc "
                 "\xe0\xa6\x95\xe0\xa6\xa5\xe0\xa6\xbe \xe0\xa6\xac\xe0\xa6\xb2\xe0\xa6\x9b\xe0\xa6\xbf\xe0\xa5\xa4";   /* আমি বাংলায় কথা বলছি। */
        if ((f = fopen(cp, "r"))) {
            while (fgets(line, sizeof(line), f))
                if (!strncmp(line, "prompt_bn=", 10)) {
                    line[strcspn(line, "\r\n")] = 0;
                    snprintf(cbuf, sizeof(cbuf), "%s", line + 10);
                    prompt = cbuf;
                }
            fclose(f);
        }
    }
    snprintf(thr, sizeof(thr), "%ld", sysconf(_SC_NPROCESSORS_ONLN));
    av[k++] = bin; av[k++] = "-m"; av[k++] = mpath; av[k++] = "-l"; av[k++] = langs[lang]; av[k++] = "-t"; av[k++] = thr;
    if (prompt) { av[k++] = "--prompt"; av[k++] = prompt; }
    if (translate) av[k++] = "--translate";
    av[k] = NULL;
    if (pipe(pa) < 0) return;
    if (pipe(po) < 0) { close(pa[0]); close(pa[1]); return; }
    lv_cap = fork();
    if (lv_cap == 0) {                             /* মাইক → pa */
        setpgid(0, 0);
        dup2(pa[1], 1);
        close(pa[0]); close(pa[1]); close(po[0]); close(po[1]);
        execl(self, "rozvoice", "--capture", (char *)NULL);      /* নতুন প্রোগ্রাম (জানালার মেমোরি ছাড়া) */
        _exit(capture_main(1));
    }
    if (lv_cap < 0) { close(pa[0]); close(pa[1]); close(po[0]); close(po[1]); lv_cap = -1; return; }
    setpgid(lv_cap, lv_cap);
    lv_pgid = lv_cap;
    lv_lis = fork();
    if (lv_lis == 0) {                             /* pa → whisper-listen → po */
        int nul = open("/dev/null", O_WRONLY);
        setpgid(0, lv_pgid);
        dup2(pa[0], 0);
        dup2(po[1], 1);
        if (nul >= 0) dup2(nul, 2);
        close(pa[0]); close(pa[1]); close(po[0]); close(po[1]);
        execv(av[0], (char *const *)av);
        printf("E cannot start %s\n", av[0]);
        _exit(127);
    }
    setpgid(lv_lis, lv_pgid);
    close(pa[0]); close(pa[1]); close(po[1]);
    lv_fd = po[0];
    fcntl(lv_fd, F_SETFL, fcntl(lv_fd, F_GETFL) | O_NONBLOCK);
    lv_on = 1;
    lv_ready = lv_speaking = 0;
    lv_len = 0;
    snprintf(lv_status, sizeof(lv_status), "Loading the model... (turbo takes a few seconds)");
}

/* ---------- আঁকা ---------- */
/* জায়গায় না ধরলে লেখা কেটে "..." (UTF-8-এর অক্ষর ভাঙে না); tail = 1 হলে শুরু কেটে শেষটা দেখায়
 * (চলতি বাক্যের নতুন শব্দগুলো) — কোনো লেখা কার্ড/জানালার বাইরে যায় না */
static void text_fit(gfx_surface *s, int x, int y, int maxw, const char *str, uint32_t col, int tail)
{
    char b[2100];
    size_t n = strlen(str);
    if (maxw < 20) return;
    if (gfx_text_width(NULL, str) <= maxw) { gfx_text(s, NULL, x, y, str, col); return; }
    if (n > 2000) { str += tail ? n - 2000 : 0; n = 2000; }
    if (!tail) {
        while (n > 0) {
            do n--; while (n > 0 && ((unsigned char)str[n] & 0xC0) == 0x80);
            snprintf(b, sizeof(b), "%.*s...", (int)n, str);
            if (gfx_text_width(NULL, b) <= maxw) break;
        }
    } else {
        size_t off = 0;
        while (off < n) {
            do off++; while (off < n && ((unsigned char)str[off] & 0xC0) == 0x80);
            snprintf(b, sizeof(b), "...%s", str + off);
            if (gfx_text_width(NULL, b) <= maxw) break;
        }
    }
    gfx_text(s, NULL, x, y, b, col);
}

static void card(gfx_surface *s, const struct ui_theme *T, int x, int y, int w, int h)
{
    int r = T->radius > 0 ? T->radius + 2 : 0;
    gfx_fill_round_rect(s, x, y, w, h, r, T->face);
    gfx_round_rect(s, x, y, w, h, r, T->line);
}

/* আধুনিক বড় বোতাম (accent রং) — ক্লিক হলে 1 */
static int big_button(ui_ctx *u, const struct ui_theme *T, int x, int y, int w, int h, const char *label, int enabled, uint32_t col)
{
    int hov = enabled && ui_hover(u, x, y, w, h), r = T->radius > 0 ? h / 2 : 3;
    uint32_t c = !enabled ? T->face_down : col;
    gfx_fill_round_rect(u->s, x, y, w, h, r, c);
    if (hov) gfx_round_rect(u->s, x, y, w, h, r, T->text);
    ui_label_center(u->s, x, y, w, h, label, enabled ? GFX_RGB(255, 255, 255) : T->text_dim);
    return enabled && ui_clicked(u, x, y, w, h);
}

static void progress_bar(gfx_surface *s, const struct ui_theme *T, int x, int y, int w, int h, int pc, int busy, long t)
{
    int r = h / 2, fill;
    gfx_fill_round_rect(s, x, y, w, h, r, T->field);
    if (pc > 0) {
        fill = (w * pc) / 100;
        if (fill < h) fill = h;
        gfx_fill_round_rect(s, x, y, fill, h, r, T->accent);
    } else if (busy) {                             /* মডেল লোড হচ্ছে — চলমান একটা দাগ */
        int seg = w / 5, pos = (int)((t / 12) % (w + seg)) - seg;
        int a = pos < 0 ? 0 : pos, b = pos + seg > w ? w : pos + seg;
        if (b > a) gfx_fill_round_rect(s, x + a, y, b - a, h, r, T->accent);
    }
}

static const char *base_name(const char *p)
{
    const char *b = strrchr(p, '/');
    return b ? b + 1 : p;
}

static void launch2(const char *prog, const char *arg)
{
    const char *av[3];
    av[0] = prog; av[1] = arg; av[2] = NULL;
    ui_launch(av, NULL);
}

static void choose(const char *path)
{
    int i;
    snprintf(cur_path, sizeof(cur_path), "%s", path);
    size_t rl = strlen(RECDIR);
    if (!strncmp(path, RECDIR, rl) && path[rl] == '/')   /* তালিকায় থাকলে সেটা দাগানো */
        for (i = 0; i < nf; i++) if (!strcmp(path + rl + 1, fnames[i])) { fsel = i; break; }
    finished = 0;
    status_msg[0] = 0;
    percent = 0;
}

static int save_result(const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fputs(result, f);
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    ui_ctx U, *u = &U;
    int lang = 0, model = 0, srt = 0, translate = 0, times = 0, autostart = 0;
    int mode = 0;                                  /* ধাপ গ: 0 = ফাইল থেকে, 1 = মুখে বলে (Speak) */
    static const char *const lang_names[] = { "Auto", "Bangla (\xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\x82\xe0\xa6\xb2\xe0\xa6\xbe)", "English" };
    gfx_font *big;

    if (argc > 1 && !strcmp(argv[1], "--capture"))
        return capture_main(!(argc > 2 && !strcmp(argv[2], "--nosave")));   /* ধাপ গ: মাইকের child; Rozy-তে --nosave */
    result = calloc(1, RESULT_MAX);
    if (!result) return 1;
    if (gfx_init_window("rozVoice - speech to text", 860, 600) < 0) {
        fprintf(stderr, "rozvoice: needs the desktop (in a terminal: whisper FILE)\n");
        return 1;
    }
    ui_init(u);
    ui_ask_before_close(u, 1);
    big = gfx_font_system(0, 22);
    load_files();
    scan_models();
    if (argc > 1 && argv[1][0]) {
        char p[600];
        if (argv[1][0] != '/') {
            char cwd[400] = "";
            if (!getcwd(cwd, sizeof(cwd))) cwd[0] = 0;
            snprintf(p, sizeof(p), "%s/%s", cwd, argv[1]);
        } else snprintf(p, sizeof(p), "%s", argv[1]);
        choose(p);
        autostart = any_model;
    }
    {                                              /* বাংলা রেকর্ডিং বেশি — conf-এ lang=bn থাকলে সেটা */
        char cp[300], line[200];
        const char *h = getenv("HOME");
        FILE *f;
        snprintf(cp, sizeof(cp), "%s/.config/whisper.conf", h && h[0] ? h : "/home");
        if ((f = fopen(cp, "r"))) {
            while (fgets(line, sizeof(line), f)) {
                if (!strncmp(line, "lang=bn", 7)) lang = 1;
                else if (!strncmp(line, "lang=en", 7)) lang = 2;
            }
            fclose(f);
        }
    }

    while (ui_run(u)) {
        const struct ui_theme *T = ui_theme_get();
        gfx_surface *s = u->s;
        int W = u->w, H = u->h, LW = 270, gx = 16, x, y, i;
        char line[700];

        if (running) read_pipe();
        if (lv_on) live_read();                    /* ধাপ গ */
        if (u->closing) {
            if (running) stop_whisper();
            if (lv_on) live_stop();
            ui_quit(u);
        }
        if (u->drop) {                             /* টেনে আনা ফাইল */
            char **list;
            int n = ui_drop_files(&list);
            if (n > 0 && !running) {
                choose(list[0]);
                if (any_model) autostart = 1;
            }
            if (n > 0) ui_drop_free(list, n);
        }
        if (autostart && !running) { autostart = 0; start_whisper(lang, model, srt, translate, times); }

        gfx_clear(s, T->window_bg);
        /* ---- মাথা ---- */
        ui_draw_icon(s, gx, 14, 40, "rozvoice", 'y');
        gfx_text(s, big ? big : NULL, gx + 54, 14, "Speech to text", T->text);
        text_fit(s, gx + 54, 40, W - gx - 2 * 130 - 6 - 12 - (gx + 54), "whisper on your computer - no internet needed. Bangla, English and more.", T->text_dim, 0);
        {                                          /* ধাপ গ: ফাইল থেকে / মুখে বলে */
            static const char *const mn[] = { "From a file", "Speak" };
            int px = W - gx - 2 * 130 - 6, k2, busy = running || lv_on;
            gfx_fill_round_rect(s, px, 18, 2 * 130 + 6, 36, 18, T->face);
            for (k2 = 0; k2 < 2; k2++) {
                int bx2 = px + 3 + k2 * 130;
                if (mode == k2) gfx_fill_round_rect(s, bx2, 21, 130, 30, 15, T->accent);
                else if (!busy && ui_hover(u, bx2, 21, 130, 30)) gfx_fill_round_rect(s, bx2, 21, 130, 30, 15, T->face_hover);
                ui_label_center(s, bx2, 21, 130, 30, mn[k2], mode == k2 ? GFX_RGB(255, 255, 255) : T->text);
                if (!busy && ui_clicked(u, bx2, 21, 130, 30)) mode = k2;
            }
        }

        /* ---- বাঁয়ে: রেকর্ডিং ---- */
        y = 72;
        card(s, T, gx, y, LW, H - y - 16);
        gfx_text(s, NULL, gx + 14, y + 12, "Recordings", T->text);
        {
            const char *items[MAXF];
            int r;
            for (i = 0; i < nf; i++) items[i] = fnames[i];
            r = ui_do_list(u, gx + 10, y + 36, LW - 20, H - y - 16 - 36 - 96, items, nf, &fsel, &ftop);
            if (r && fsel >= 0 && fsel < nf && !running) {
                snprintf(line, sizeof(line), "%s/%s", RECDIR, fnames[fsel]);
                choose(line);
                if (r == 2 && any_model) autostart = 1;
            }
        }
        if (!nf) gfx_text(s, NULL, gx + 20, y + 46, "No recordings yet", T->text_dim);
        if (ui_do_button(u, gx + 10, H - 16 - 84, LW - 20, 30, "Choose a file...") && !running) {
            char p[600];
            snprintf(p, sizeof(p), "%s", cur_path[0] ? cur_path : roz_home(""));
            if (ui_filedlg("Choose a sound or video file", p, sizeof(p), 0)) choose(p);
        }
        if (ui_do_button(u, gx + 10, H - 16 - 46, (LW - 30) / 2, 30, "Refresh")) { load_files(); scan_models(); }
        if (ui_do_button(u, gx + 20 + (LW - 30) / 2, H - 16 - 46, (LW - 30) / 2, 30, "Recorder")) launch2("/bin/rozrec", NULL);

        /* ---- ডানে: বিকল্প ---- */
        x = gx + LW + 14;
        {
            int CW = W - x - gx, cy = 72;
            card(s, T, x, cy, CW, 150);
            if (mode == 1)                         /* ধাপ গ */
                text_fit(s, x + 14, cy + 12, CW - 28, "Speak into the microphone - a short pause ends a sentence.", T->text_dim, 0);
            else gfx_text(s, NULL, x + 14, cy + 12, "File:", T->text_dim);
            if (mode == 1) { }
            else if (cur_path[0]) {
                snprintf(line, sizeof(line), "%s", base_name(cur_path));
                text_fit(s, x + 56, cy + 12, CW - 70, line, T->text, 0);
            } else text_fit(s, x + 56, cy + 12, CW - 70, "choose a recording on the left, or drop a file here", T->text_dim, 0);

            gfx_text(s, NULL, x + 14, cy + 42, "Language", T->text_dim);
            for (i = 0; i < 3; i++) ui_do_radio(u, x + 100 + i * 150, cy + 40, lang_names[i], &lang, i);

            gfx_text(s, NULL, x + 14, cy + 70, "Model", T->text_dim);
            ui_do_radio(u, x + 100, cy + 68, "Best", &model, 0);
            {
                int mx = x + 170;
                for (i = 0; i < 4; i++) {
                    if (!have_model[i]) continue;
                    ui_do_radio(u, mx, cy + 68, mnames[i], &model, i + 1);
                    mx += 90;
                }
                if (!any_model) text_fit(s, mx, cy + 70, x + CW - 14 - mx, "no model - rozpkg install whisper-model-turbo", GFX_RGB(230, 120, 60), 0);
            }
            if (mode == 0) ui_do_check(u, x + 14, cy + 100, "Subtitles (.srt)", &srt);
            ui_do_check(u, x + (mode == 0 ? 174 : 14), cy + 100, "Translate to English", &translate);
            if (mode == 0) ui_do_check(u, x + 374, cy + 100, "Show times", &times);
            text_fit(s, x + 14, cy + 126, CW - 28,
                     lang == 1 ? "Bangla: turbo writes Bangla best; small may use Hindi spelling." : "Best = the biggest model you installed.",
                     T->text_dim, 0);

            /* ---- শুরু / থামা + অগ্রগতি ---- */
            cy += 164;
            if (mode == 1) {                       /* ধাপ গ: শোনা */
                if (lv_on) {
                    if (big_button(u, T, x, cy, 170, 38, "Stop", 1, GFX_RGB(200, 60, 55))) {
                        live_stop();
                        snprintf(lv_status, sizeof(lv_status), "Stopped");
                    }
                } else if (big_button(u, T, x, cy, 170, 38, "Start listening", any_model, T->accent)) {
                    live_start(lang, model, translate, "/usr/bin/rozvoice");
                }
                {                                  /* জোরের দাগ: কথা চললে accent, নইলে ধূসর */
                    int mw = CW - 186 - 10, fill = mw * lv_level / 100;
                    gfx_fill_round_rect(s, x + 186, cy + 13, mw, 12, 6, T->field);
                    if (lv_on && fill > 6)
                        gfx_fill_round_rect(s, x + 186, cy + 13, fill, 12, 6, lv_speaking ? T->accent : T->text_dim);
                }
                if (lv_partial[0])                 /* চলতি বাক্যের আন্দাজ — অবস্থার লাইনের জায়গায়, শেষের শব্দগুলো */
                    text_fit(s, x + 186, cy + 28, CW - 186 - 10, lv_partial, T->text, 1);
                else if (lv_status[0])             /* লম্বা বার্তা কার্ডের বাইরে না যায় */
                    text_fit(s, x + 186, cy + 28, CW - 186 - 10, lv_status,
                             !strncmp(lv_status, "No ", 3) || !strncmp(lv_status, "Could", 5) || !strncmp(lv_status, "cannot", 6)
                                 ? GFX_RGB(230, 110, 90) : T->text_dim, 0);
            } else if (running) {
                if (big_button(u, T, x, cy, 150, 38, "Stop", 1, GFX_RGB(200, 60, 55))) stop_whisper();
            } else if (big_button(u, T, x, cy, 150, 38, "Transcribe", cur_path[0] && any_model, T->accent)) {
                start_whisper(lang, model, srt, translate, times);
            }
            if (mode == 0 && u->key == '\r' && !running && cur_path[0] && any_model && u->focus == 0) {
                u->key = 0;
                start_whisper(lang, model, srt, translate, times);
            }
            if (mode == 0) progress_bar(s, T, x + 166, cy + 13, CW - 166 - 70, 12, percent, running, now_ms());   /* Speak-এ নয় (বোতামের ওপর পড়ত) */
            if (mode == 1) { }
            else if (running) {
                long t = (now_ms() - t_start) / 1000;
                snprintf(line, sizeof(line), "%ld:%02ld", t / 60, t % 60);
                gfx_text(s, NULL, x + CW - 60, cy + 10, line, T->text_dim);
            } else if (finished && !failed && !stopped) gfx_text(s, NULL, x + CW - 60, cy + 10, "100%", T->text_dim);
            if (status_msg[0] && (mode == 0 || (!lv_status[0] && !lv_partial[0])))   /* Speak-এ শোনার বার্তা আগে */
                text_fit(s, x + (mode == 0 ? 166 : 186), cy + 28, CW - (mode == 0 ? 166 : 186) - 10, status_msg,
                         failed ? GFX_RGB(230, 110, 90) : T->text_dim, 0);

            /* ---- ফল ---- */
            cy += 56;
            {
                int th = H - cy - 16 - 46;
                card(s, T, x, cy, CW, th + 46);
                gfx_text(s, NULL, x + 14, cy + 10, "Text", T->text);
                if (th > 60) ui_do_textarea(u, x + 10, cy + 32, CW - 20, th - 22, result, RESULT_MAX);
                {
                    int by = cy + th + 14 - 6, bx = x + 10, has = result[0] != 0;
                    if (ui_do_button(u, bx, by, 90, 28, "Copy") && has) {
                        ui_clip_set(result, (int)strlen(result));
                        snprintf(status_msg, sizeof(status_msg), "Copied - paste it anywhere (Ctrl+V)");
                    }
                    bx += 98;
                    if (ui_do_button(u, bx, by, 110, 28, "Save as...") && has) {
                        char p[700];
                        const char *d;
                        snprintf(p, sizeof(p), "%s", cur_path[0] ? cur_path : roz_home("text.wav"));
                        d = strrchr(p, '.');
                        if (d && !strchr(d, '/')) p[d - p] = 0;
                        strncat(p, ".txt", sizeof(p) - strlen(p) - 1);
                        if (ui_filedlg("Save the text", p, sizeof(p), 1)) {
                            if (save_result(p) == 0) snprintf(status_msg, sizeof(status_msg), "Saved: %s", p);
                            else snprintf(status_msg, sizeof(status_msg), "Cannot save %s", p);
                        }
                    }
                    bx += 118;
                    if (access("/usr/bin/rozword", X_OK) == 0) {
                        if (ui_do_button(u, bx, by, 140, 28, "Open in rozWord") && has) {
                            char p[100];
                            snprintf(p, sizeof(p), "/tmp/rozvoice-%d.txt", (int)getpid());
                            if (save_result(p) == 0) launch2("/usr/bin/rozword", p);
                        }
                        bx += 148;
                    }
                    if (ui_do_button(u, bx, by, 120, 28, "Open folder") && cur_path[0]) {
                        char d[600];
                        char *sl;
                        snprintf(d, sizeof(d), "%s", cur_path);
                        sl = strrchr(d, '/');
                        if (sl && sl != d) *sl = 0;
                        launch2("/bin/files", d);
                    }
                }
            }
        }
        if (u->key == 27 && !running) ui_quit(u);
        {                                          /* খোলা প্রোগ্রামগুলোর (rozword, files) — whisper-এরটা রেখে দেওয়া */
            pid_t z;
            int st;
            while ((z = waitpid(-1, &st, WNOHANG)) > 0)
                if (z == wpid) { w_reaped = 1; w_status = st; }
        }
        u->tick_ms = running || lv_on ? 100 : 0;     /* ধাপ গ: শোনার সময়ও */
    }
    if (running) stop_whisper();
    if (lv_on) live_stop();                        /* ধাপ গ */
    if (big) gfx_font_free(big);
    gfx_quit();
    return 0;
}
