/* rozy — রোজি: পেছনে চলা ভয়েস সহকারী (whisper প্যাকেজ, ১.৯.৬-৭)
 *
 *   rozy             পেছনে চালু (আগে থেকে চললে Rozy-র জানালা খোলে)
 *   rozy --menu      Rozy-র জানালা: শোনা চালু/বন্ধ, মডেল, দূরত্ব, rozOS-এর সাথে চালু, নিজের কমান্ড
 *   rozy --stop      পেছনের Rozy বন্ধ
 *   rozy --test "TEXT"   লেখাটা কমান্ড হিসেবে বুঝে কী করত তা ছাপায় (কিছু চালায় না — পরীক্ষা)
 *
 * ডাক: "Hello Roz" (ইংরেজি) বা "রোজি আছো" (বাংলা) — তারপর (বা একই বাক্যে) কমান্ড। Win+V চেপে ধরে বললে
 * ডাক ছাড়াই কমান্ড (rozwm SIGUSR1/SIGUSR2 পাঠায়)। মাইক: `rozvoice --capture --nosave` (48 kHz → 16 kHz),
 * লেখা: whisper-listen (মডেল একবার লোড; --gate: শুধু কাছের জোরালো শব্দে whisper চলে — দূরের TV/কথায় নয়)।
 * প্যানেল: /tmp/.rozpanel/rozy (icon=, click=, osd= — rozwm ওপরের প্যানেলে আইকন আর পর্দায় বার্তা দেখায়);
 * জানালা বন্ধ/screenshot/shutdown: /tmp/.rozpanel/.wmcmd (rozwm পড়ে)।
 * নিরাপত্তা: মুখের কথা কখনো সরাসরি shell কমান্ড নয় — শুধু জানা কাজ আর ~/.config/voice-commands-এর লাইন;
 * shutdown/restart-এর আগে "yes"/"হ্যাঁ"।
 * সেটিংস: ~/.config/rozy.conf (wake=1, model=turbo|small|base|tiny, near=1..10); SIGHUP = আবার পড়া।
 * ১.৯.৬-৮: ডাকের উত্তর মুখে — "Hello Roz" → "Yes, I'm listening", "রোজি আছো" → "বলো, শুনছি"
 * (/usr/share/rozy/listening-en.wav, -bn.wav; নিজের গলা: ~/.config/rozy/listening-en.wav / -bn.wav);
 * বাজার সময় whisper-listen-কে SIGWINCH (নিজের উত্তর যেন কমান্ড না হয়)।
 * ১.৯.৬-১০: আপাতত শুধু ইংরেজি — "Hey Roz" / "Hi Roz" / "Hai Roz" / "Hello Roz" (বাংলা ডাক আর কমান্ডের কোড
 * আছে, ~/.config/rozy.conf-এ bangla=1 দিলে চালু); ডিফল্ট মডেল small (turbo-তে প্রতি কথায় ~২০ সে লাগত);
 * whisper-listen --fast; ডাকের পরে কথা শুরু হলে whisper যত দেরিতেই লিখুক, সেটাই কমান্ড।
 * ১.৯.৬-১১: নিরাপত্তা আর শেখা — নিষিদ্ধ শব্দ (delete, remove, rm, grep, kill ...: কথায় থাকলে কিছুই নয়),
 * টার্মিনালের প্রোগ্রাম (Start মেনুর window: no — systest, kmon, shell ...) মুখের কথায় চলে না;
 * ~/.config/rozy-rules (allow/deny/ask, deny-word/allow-word); ~/.config/rozy-words ("আসল = ভুল বানান, ...");
 * না-বোঝা কথা ~/.config/rozy-unknown-এ — `rozy --teach` জানালায় "এটার মানে ..." বেছে শেখানো।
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
#include <math.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <sys/soundcard.h>
#include <rozgfx.h>
#include <rozui.h>

#define MODELDIR   "/usr/share/whisper/models"
#define PANEL_DIR  "/tmp/.rozpanel"
#define PANEL_FILE PANEL_DIR "/rozy"
#define PID_FILE   PANEL_DIR "/rozy.pid"
#define LEVEL_FILE PANEL_DIR "/.rozy-level"     /* জানালা খোলা থাকলে মাইকের জোর (দূরত্ব ঠিক করতে) */
#define METER_FILE PANEL_DIR "/.rozy-meter"     /* জানালা খোলা = এই ফাইল আছে */
#define WMCMD_FILE PANEL_DIR "/.wmcmd"
#define ICONDIR    "/usr/share/icons"

static const char *const mnames[] = { "turbo", "small", "base", "tiny" };
static const char *const mfiles[] = { "large-v3-turbo", "small", "base", "tiny" };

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


/* ---------- সেটিংস ---------- */
struct conf { int wake, model, near, bangla; };   /* model: 0..3 = turbo small base tiny; bangla: ১.৯.৬-১০ */

static void conf_path(char *p, size_t n, const char *name)
{
    const char *h = getenv("HOME");
    snprintf(p, n, "%s/.config/%s", h && h[0] ? h : "/home", name);
}

static void conf_load(struct conf *c)
{
    char p[300], line[200];
    FILE *f;
    int ver = 0;
    c->wake = 1; c->model = 1; c->near = 5; c->bangla = 0;   /* ১.৯.৬-১০: ডিফল্ট small (দ্রুত) */
    conf_path(p, sizeof(p), "rozy.conf");
    if (!(f = fopen(p, "r"))) return;
    while (fgets(line, sizeof(line), f)) {
        int i;
        if (!strncmp(line, "wake=", 5)) c->wake = atoi(line + 5) != 0;
        else if (!strncmp(line, "near=", 5)) c->near = atoi(line + 5);
        else if (!strncmp(line, "bangla=", 7)) c->bangla = atoi(line + 7) != 0;
        else if (!strncmp(line, "v=", 2)) ver = atoi(line + 2);
        else if (!strncmp(line, "model=", 6))
            for (i = 0; i < 4; i++)
                if (!strncmp(line + 6, mnames[i], strlen(mnames[i]))) c->model = i;
    }
    fclose(f);
    if (ver < 2) c->model = 1;                    /* পুরোনো সেটিংস (turbo ডিফল্ট ছিল) → small */
    if (c->near < 1) c->near = 1;
    if (c->near > 10) c->near = 10;
}

static void conf_save(const struct conf *c)
{
    char p[300], d[300];
    FILE *f;
    conf_path(d, sizeof(d), "");
    mkdir(d, 0755);
    conf_path(p, sizeof(p), "rozy.conf");
    if (!(f = fopen(p, "w"))) return;
    fprintf(f, "# Rozy (help rozy): wake=1 listens for \"Hello Roz\" / \"rozi acho\"; model=turbo|small|base|tiny;\n"
               "# near=1..10 (1 = only very close and loud, 10 = far sounds too)\n");
    fprintf(f, "# bangla=1: also \"rozi acho\" and Bangla commands (not finished yet)\n");
    fprintf(f, "v=2\nwake=%d\nmodel=%s\nnear=%d\nbangla=%d\n", c->wake, mnames[c->model], c->near, c->bangla);
    fclose(f);
}

/* দূরত্ব → কথা শুরুর সর্বনিম্ন জোর (RMS): near 1 = 0.10 ... 5 = 0.024 ... 10 = 0.004 (মিটারের ডিফল্ট দাগ) */
static float near_gate(int near) { return 0.1f * powf(0.7f, (float)(near - 1)); }
/* ১.৯.৬-৯: আসল সীমা চারপাশের আওয়াজের গুণ — near 1 = ১২×, 5 ≈ ৪.৯×, 10 ≈ ১.৬× (আস্তে মাইকেও কাজ করে;
 * দূরের শব্দ আওয়াজের কাছাকাছি থাকে বলে বাদ) */
static float near_rel(int near) { return 12.0f * powf(0.8f, (float)(near - 1)); }

static pid_t daemon_pid(void)
{
    FILE *f = fopen(PID_FILE, "r");
    int pid = 0;
    if (!f) return 0;
    if (fscanf(f, "%d", &pid) != 1) pid = 0;
    fclose(f);
    if (pid > 0 && kill(pid, 0) == 0) return pid;
    return 0;
}

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void spawn(const char *cmd)              /* rozwm-এর মতো: sh -c, নিজের session-এ */
{
    pid_t pid = fork();
    if (pid == 0) {
        int fd;
        const char *h = getenv("HOME");
        setsid();
        for (fd = 3; fd < 64; fd++) close(fd);
        if (chdir(h && h[0] ? h : "/home") != 0) { }
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
}

/* ---------- লেখা স্বাভাবিক করা আর শব্দে ভাঙা ---------- */
#define MAXTOK 40
static char tokbuf[1200];
static char *tok[MAXTOK];
static int ntok;

static int utf8_dec(const unsigned char **pp)    /* একটা অক্ষর (code point) */
{
    const unsigned char *p = *pp;
    int c = *p;
    if (c < 0x80) { *pp = p + 1; return c; }
    if ((c & 0xE0) == 0xC0 && p[1]) { *pp = p + 2; return ((c & 0x1F) << 6) | (p[1] & 0x3F); }
    if ((c & 0xF0) == 0xE0 && p[1] && p[2]) { *pp = p + 3; return ((c & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); }
    if ((c & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) { *pp = p + 4; return 0xFFFD; }
    *pp = p + 1;
    return 0xFFFD;
}

/* ছোট হাতের ইংরেজি, যতিচিহ্ন (। ? , . ! ...) = ফাঁকা, শব্দে ভাঙা */
static void tokenize(const char *in)
{
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)in;
    ntok = 0;
    while (*p && o < sizeof(tokbuf) - 4) {
        const unsigned char *s = p;
        int c = utf8_dec(&p);
        int sep = c == ' ' || c == '\t' || c == '\n' || c == 0x0964 || c == 0x0965 || c == 0xFFFD ||
                  (c < 0x80 && !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')));
        if (sep) {
            if (o && tokbuf[o - 1] != ' ') tokbuf[o++] = ' ';
            continue;
        }
        if (c < 0x80) tokbuf[o++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c);
        else while (s < p && o < sizeof(tokbuf) - 1) tokbuf[o++] = (char)*s++;
    }
    while (o && tokbuf[o - 1] == ' ') o--;
    tokbuf[o] = 0;
    {
        char *q = tokbuf;
        while (*q && ntok < MAXTOK) {
            tok[ntok++] = q;
            q = strchr(q, ' ');
            if (!q) break;
            *q++ = 0;
        }
    }
}

static int has_bangla(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) { int c = utf8_dec(&p); if (c >= 0x0980 && c <= 0x09FF) return 1; }
    return 0;
}

static int lev(const char *a, const char *b)     /* অক্ষর (code point) ধরে edit distance */
{
    int A[64], B[64], na = 0, nb = 0, i, j, d[65], prev, t;
    const unsigned char *p = (const unsigned char *)a;
    while (*p && na < 64) A[na++] = utf8_dec(&p);
    p = (const unsigned char *)b;
    while (*p && nb < 64) B[nb++] = utf8_dec(&p);
    for (j = 0; j <= nb; j++) d[j] = j;
    for (i = 1; i <= na; i++) {
        prev = d[0]; d[0] = i;
        for (j = 1; j <= nb; j++) {
            t = d[j];
            d[j] = prev + (A[i - 1] != B[j - 1]);
            if (d[j - 1] + 1 < d[j]) d[j] = d[j - 1] + 1;
            if (t + 1 < d[j]) d[j] = t + 1;
            prev = t;
        }
    }
    return d[nb];
}

static int clen(const char *s)                  /* অক্ষরের সংখ্যা */
{
    int n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) { utf8_dec(&p); n++; }
    return n;
}

static int in_list(const char *w, const char *const *l)
{
    for (; *l; l++) if (!strcmp(w, *l)) return 1;
    return 0;
}

static int starts(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }

/* শব্দটা কাছাকাছি (৪+ অক্ষরে ১টা ভুল চলে) */
static int near_word(const char *w, const char *k)
{
    int lk = clen(k);
    if (!strcmp(w, k)) return 1;
    return lk >= 4 && lev(w, k) <= 1;
}

static int any_word(const char *const *l)       /* tok-এর কোনো শব্দ তালিকায় (কাছাকাছি) */
{
    int i;
    for (i = 0; i < ntok; i++)
        for (const char *const *k = l; *k; k++) if (near_word(tok[i], *k)) return 1;
    return 0;
}

static int has_phrase(const char *joined, const char *const *l)   /* পুরো লেখায় কোনো বাক্যাংশ */
{
    for (; *l; l++) if (strstr(joined, *l)) return 1;
    return 0;
}

/* ---------- ডাক চেনা ---------- */
static const char *const roz_en[] = { "roz", "ros", "rose", "roze", "rozz", "ross", "roj", "rosa", "rus", "rows",
                                      "roads", "rhodes", "raz", "rouse", "roses", "rauz", NULL };
static const char *const roz_name[] = { "rozy", "rosie", "rosy", "rozi", "roji", "roshi", "rozie", "rozzy", NULL };
static const char *const hello_en[] = { "hello", "hallo", "helo", "hullo", "hi", "hey", "ok", "okay", "halo", "hell",
                                        "yellow", "hola", "hai", "hay", "heyy", "hii", "hy", NULL };
static const char *const rozi_bn[] = { "\xe0\xa6\xb0\xe0\xa7\x8b\xe0\xa6\x9c\xe0\xa6\xbf",       /* রোজি */
                                       "\xe0\xa6\xb0\xe0\xa7\x8b\xe0\xa6\x9c\xe0\xa7\x80",       /* রোজী */
                                       "\xe0\xa6\xb0\xe0\xa7\x8b\xe0\xa6\x9c",                   /* রোজ */
                                       "\xe0\xa6\xb0\xe0\xa7\x8b\xe0\xa6\xb8\xe0\xa6\xbf",       /* রোসি */
                                       "\xe0\xa6\xb0\xe0\xa6\x9c\xe0\xa6\xbf",                   /* রজি */
                                       "\xe0\xa6\xb0\xe0\xa7\x81\xe0\xa6\x9c\xe0\xa6\xbf",       /* রুজি */
                                       "\xe0\xa6\xb0\xe0\xa7\x8b\xe0\xa6\x9c\xe0\xa6\xbe",       /* রোজা */
                                       "\xe0\xa6\xb0\xe0\xa7\x8b\xe0\xa6\x9d\xe0\xa6\xbf",       /* রোঝি */
                                       NULL };
#define ACH_BN "\xe0\xa6\x86\xe0\xa6\x9b"         /* আছ… (আছো, আছ, আছেন) */
/* ১.৯.৬-৮: turbo কখনো "Hello Roz"-কে বাংলা অক্ষরে লেখে — "হ্যালো রোজ" */
static const char *const hello_bn[] = { "\xe0\xa6\xb9\xe0\xa7\x8d\xe0\xa6\xaf\xe0\xa6\xbe\xe0\xa6\xb2\xe0\xa7\x8b",   /* হ্যালো */
                                        "\xe0\xa6\xb9\xe0\xa7\x87\xe0\xa6\xb2\xe0\xa7\x8b",                           /* হেলো */
                                        "\xe0\xa6\xb9\xe0\xa6\xbe\xe0\xa6\x87",                                         /* হাই */
                                        "\xe0\xa6\xb9\xe0\xa7\x87",                                                         /* হে */
                                        "\xe0\xa6\xb9\xe0\xa6\xbe\xe0\xa6\xb2\xe0\xa7\x8b",                           /* হালো */
                                        NULL };
static char wake_lang;                           /* 'e' = "Hello Roz", 'b' = "রোজি আছো" */
static int bangla_on(void);                      /* নিচে (C.bangla) */

/* ডাক পেলে ডাকের পরের শব্দের ক্রম (০..ntok), না পেলে -1 */
static int find_wake(void)
{
    int i;
    for (i = 0; i < ntok && i < 4; i++) {
        const char *t = tok[i];
        int end = -1;
        wake_lang = 'e';
        if (in_list(t, roz_name)) end = i + 1;
        else if ((in_list(t, roz_en) || (clen(t) <= 4 && lev(t, "roz") <= 1 && t[0] == 'r') ||
                  (t[0] == 'r' && t[1] == 'o' && strlen(t) <= 5)) &&             /* hello + ro… (rosh, rouge; "robert" নয়) */
                 i > 0 && in_list(tok[i - 1], hello_en)) end = i + 1;
        else if (starts(t, "hello") && (in_list(t + 5, roz_en) || in_list(t + 5, roz_name))) end = i + 1;
        else if (bangla_on() && (in_list(t, rozi_bn) || (clen(t) >= 3 && clen(t) <= 5 && lev(t, rozi_bn[0]) <= 1))) {
            end = i + 1;
            wake_lang = i > 0 && in_list(tok[i - 1], hello_bn) ? 'e' : 'b';      /* "হ্যালো রোজ" = Hello Roz */
        }
        if (end >= 0) {
            if (end < ntok && (starts(tok[end], ACH_BN) || starts(tok[end], "ach") || starts(tok[end], "acho") ||
                               starts(tok[end], "aach") || !strcmp(tok[end], "are") || !strcmp(tok[end], "there")))
                end++;                                /* "আছো" / "are you there" */
            if (end < ntok && (!strcmp(tok[end], "you") || !strcmp(tok[end], "there"))) end++;
            if (end < ntok && !strcmp(tok[end], "there")) end++;
            return end;
        }
    }
    return -1;
}

static int p_lis_pid_for_mute(void);          /* নিচে (whisper-listen-এর pid) */

/* ---------- পর্দার বার্তা আর প্যানেল ---------- */
static int st_bn;                                /* উত্তর বাংলায় (বলা কথা বাংলা হলে) */
static char panel_icon[40] = "rozy-off", panel_text[48], osd_msg[200];
static int osd_seq;

static void panel_write(void)
{
    FILE *f;
    mkdir(PANEL_DIR, 0777);
    if (!(f = fopen(PANEL_FILE ".tmp", "w"))) return;
    fprintf(f, "icon=" ICONDIR "/%s.png\n", panel_icon);
    if (panel_text[0]) fprintf(f, "text=%s\n", panel_text);
    fprintf(f, "click=rozy --menu\n");
    if (osd_msg[0]) fprintf(f, "osd=%d %s\n", osd_seq, osd_msg);
    fclose(f);
    rename(PANEL_FILE ".tmp", PANEL_FILE);
}

static void set_icon(const char *icon, const char *text)
{
    if (!strcmp(icon, panel_icon) && !strcmp(text, panel_text)) return;
    snprintf(panel_icon, sizeof(panel_icon), "%s", icon);
    snprintf(panel_text, sizeof(panel_text), "%s", text);
    panel_write();
}

static void say(const char *en, const char *bn)  /* পর্দায় বার্তা (rozwm-এর OSD) */
{
    snprintf(osd_msg, sizeof(osd_msg), "Rozy: %s", st_bn && bn ? bn : en);
    osd_seq++;
    panel_write();
}

static void rlog(const char *what, const char *text)   /* /tmp/rozy.log — কী শুনল, কী করল */
{
    struct stat st;
    FILE *f;
    if (stat("/tmp/rozy.log", &st) == 0 && st.st_size > 64 * 1024) rename("/tmp/rozy.log", "/tmp/rozy.log.old");
    if ((f = fopen("/tmp/rozy.log", "a"))) {
        time_t t = time(NULL);
        struct tm *tm = localtime(&t);
        fprintf(f, "%02d:%02d:%02d %s: %s\n", tm->tm_hour, tm->tm_min, tm->tm_sec, what, text);
        fclose(f);
    }
}

static void beep(int hi)                         /* ছোট "টুং" — মাইকের মতো 48 kHz স্টেরিও (কার্ডের rate বদলায় না) */
{
    pid_t pid = fork();
    if (pid == 0) {
        static int16_t b[48000 / 5 * 2];
        int fd = open("/dev/dsp", O_WRONLY), fmt = AFMT_S16_LE, ch = 2, hz = 48000, i, n = 0;
        if (fd < 0) _exit(0);
        ioctl(fd, SNDCTL_DSP_SETFMT, &fmt);
        ioctl(fd, SNDCTL_DSP_CHANNELS, &ch);
        ioctl(fd, SNDCTL_DSP_SPEED, &hz);
        for (i = 0; i < 48000 / 5; i++) {        /* ২০০ ms: দুটো সুর, শেষে মিলিয়ে যাওয়া */
            double t = i / 48000.0, f = (i < 4800 ? (hi ? 880 : 660) : (hi ? 1320 : 990));
            double env = i < 480 ? i / 480.0 : 1.0 - (i % 4800) / 4800.0;
            int16_t v = (int16_t)(sin(2 * M_PI * f * t) * 5000 * env);
            b[n++] = v; b[n++] = v;
        }
        if (write(fd, b, sizeof(b)) < 0) { }
        ioctl(fd, SNDCTL_DSP_SYNC, 0);
        close(fd);
        _exit(0);
    }
}

/* ১.৯.৬-৮: ডাকের উত্তর — "টুং" তারপর WAV (যেকোনো rate, mono/স্টেরিও, 16-bit) 48 kHz স্টেরিওতে বাজানো */
static int16_t *wav_load(const char *path, int *frames)
{
    FILE *f = fopen(path, "rb");
    unsigned char h[12], ck[8];
    int ch = 0, hz = 0, bits = 0, n, i;
    int16_t *in = NULL, *out;
    uint32_t dlen = 0;
    if (!f) return NULL;
    if (fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) { fclose(f); return NULL; }
    while (fread(ck, 1, 8, f) == 8) {
        uint32_t sz = ck[4] | ck[5] << 8 | ck[6] << 16 | (uint32_t)ck[7] << 24;
        if (!memcmp(ck, "fmt ", 4)) {
            unsigned char fm[16];
            if (sz < 16 || fread(fm, 1, 16, f) != 16) break;
            ch = fm[2] | fm[3] << 8; hz = (int)(fm[4] | fm[5] << 8 | fm[6] << 16 | (uint32_t)fm[7] << 24); bits = fm[14] | fm[15] << 8;
            if (sz > 16) fseek(f, (long)(sz - 16 + (sz & 1)), SEEK_CUR);
        } else if (!memcmp(ck, "data", 4)) {
            if (sz > 48000u * 4 * 6) sz = 48000u * 4 * 6;          /* সর্বোচ্চ ৬ সে */
            dlen = sz;
            in = malloc(sz + 4);
            if (in) dlen = (uint32_t)fread(in, 1, sz, f);
            break;
        } else fseek(f, (long)(sz + (sz & 1)), SEEK_CUR);
    }
    fclose(f);
    if (!in || bits != 16 || ch < 1 || ch > 2 || hz < 8000) { free(in); return NULL; }
    n = (int)(dlen / 2 / (uint32_t)ch);
    *frames = (int)((long long)n * 48000 / hz);
    out = malloc((size_t)*frames * 4 + 4);
    if (!out) { free(in); return NULL; }
    for (i = 0; i < *frames; i++) {
        int k = (int)((long long)i * hz / 48000);
        if (k >= n) k = n - 1;
        out[2 * i] = in[k * ch];
        out[2 * i + 1] = in[k * ch + (ch == 2)];
    }
    free(in);
    return out;
}

static void reply_listening(char lang)
{
    char p[300];
    const char *h = getenv("HOME");
    pid_t pid;
    snprintf(p, sizeof(p), "%s/.config/rozy/listening-%s.wav", h && h[0] ? h : "/home", lang == 'b' ? "bn" : "en");
    if (access(p, R_OK) != 0) snprintf(p, sizeof(p), "/usr/share/rozy/listening-%s.wav", lang == 'b' ? "bn" : "en");
    if (p_lis_pid_for_mute() > 0) kill(p_lis_pid_for_mute(), SIGWINCH);     /* নিজের গলা কমান্ড নয় */
    pid = fork();
    if (pid == 0) {
        static int16_t b[48000 / 8 * 2];
        int fd = open("/dev/dsp", O_WRONLY), fmt = AFMT_S16_LE, ch = 2, hz = 48000, i, n = 0, frames = 0;
        int16_t *v = wav_load(p, &frames);
        if (fd < 0) _exit(0);
        ioctl(fd, SNDCTL_DSP_SETFMT, &fmt);
        ioctl(fd, SNDCTL_DSP_CHANNELS, &ch);
        ioctl(fd, SNDCTL_DSP_SPEED, &hz);
        for (i = 0; i < 48000 / 8; i++) {        /* ১২৫ ms "টুং" */
            double t = i / 48000.0, env = i < 480 ? i / 480.0 : 1.0 - (double)i / (48000 / 8);
            int16_t s = (int16_t)(sin(2 * M_PI * 1046.5 * t) * 4500 * env);
            b[n++] = s; b[n++] = s;
        }
        if (write(fd, b, sizeof(b)) < 0) { }
        if (v && frames > 0 && write(fd, v, (size_t)frames * 4) < 0) { }
        ioctl(fd, SNDCTL_DSP_SYNC, 0);
        close(fd);
        _exit(0);
    }
}

static void wm_cmd(const char *c)                /* rozwm-কে কাজ দেওয়া (জানালা বন্ধ, screenshot, shutdown) */
{
    FILE *f;
    mkdir(PANEL_DIR, 0777);
    if ((f = fopen(WMCMD_FILE, "a"))) { fprintf(f, "%s\n", c); fclose(f); }
}

/* ---------- শব্দ (volume) ---------- */
static int mixer_get(void)
{
    int fd = open("/dev/mixer", O_RDWR), v = -1;
    if (fd < 0) return -1;
    if (ioctl(fd, MIXER_READ(SOUND_MIXER_VOLUME), &v) < 0) v = -1;
    close(fd);
    return v < 0 ? -1 : v & 0xFF;
}

static void mixer_set(int v)
{
    int fd = open("/dev/mixer", O_RDWR), x;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    x = v | (v << 8);
    if (fd < 0) return;
    ioctl(fd, MIXER_WRITE(SOUND_MIXER_VOLUME), &x);
    close(fd);
}

/* ---------- Start মেনুর অ্যাপ ---------- */
struct app { char name[48], run[160]; int window; };
static struct app apps[96];
static int napps;

static void load_apps(void)
{
    DIR *d = opendir("/usr/share/apps");
    struct dirent *e;
    napps = 0;
    snprintf(apps[0].name, sizeof(apps[0].name), "Terminal");
    snprintf(apps[0].run, sizeof(apps[0].run), "rozterm");
    apps[0].window = 1;
    napps = 1;
    while (d && (e = readdir(d)) && napps < 96) {
        char p[300], line[256];
        FILE *f;
        size_t l = strlen(e->d_name);
        struct app a;
        if (l < 5 || strcmp(e->d_name + l - 4, ".app")) continue;
        snprintf(p, sizeof(p), "/usr/share/apps/%s", e->d_name);
        if (!(f = fopen(p, "r"))) continue;
        memset(&a, 0, sizeof(a));
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (!strncmp(line, "name:", 5)) snprintf(a.name, sizeof(a.name), "%s", line + 5 + strspn(line + 5, " "));
            else if (!strncmp(line, "run:", 4)) snprintf(a.run, sizeof(a.run), "%s", line + 4 + strspn(line + 4, " "));
            else if (!strncmp(line, "window:", 7)) a.window = strstr(line + 7, "yes") != NULL;
        }
        fclose(f);
        /* মুখের কথায় খোলা হবে না: বন্ধ/আবার চালু (ওগুলো "yes" জিজ্ঞেস করে আলাদা), ইনস্টল, কার্নেল */
        if (!a.name[0] || !a.run[0] || strstr(a.run, "poweroff") || strstr(a.run, "reboot") ||
            strstr(a.run, "rozinstall") || strstr(a.run, "kinstall") || strstr(a.run, "kernel")) continue;
        apps[napps++] = a;
    }
    if (d) closedir(d);
}

/* বাংলা (আর কিছু ইংরেজি) নাম → Start মেনুর নামের শব্দ */
static const char *const alias[][2] = {
    { "\xe0\xa6\xab\xe0\xa6\xbe\xe0\xa6\x87\xe0\xa6\xb2", "files" },                 /* ফাইল */
    { "\xe0\xa6\xab\xe0\xa6\xbe\xe0\xa6\x87\xe0\xa6\xb2\xe0\xa6\xb8", "files" },     /* ফাইলস */
    { "\xe0\xa6\x9f\xe0\xa6\xbe\xe0\xa6\xb0\xe0\xa7\x8d\xe0\xa6\xae\xe0\xa6\xbf\xe0\xa6\xa8\xe0\xa6\xbe\xe0\xa6\xb2", "terminal" },   /* টার্মিনাল */
    { "\xe0\xa6\xa8\xe0\xa7\x8b\xe0\xa6\x9f\xe0\xa6\xaa\xe0\xa7\x8d\xe0\xa6\xaf\xe0\xa6\xbe\xe0\xa6\xa1", "notepad" },               /* নোটপ্যাড */
    { "\xe0\xa6\x95\xe0\xa7\x8d\xe0\xa6\xaf\xe0\xa6\xbe\xe0\xa6\xb2\xe0\xa6\x95\xe0\xa7\x81\xe0\xa6\xb2\xe0\xa7\x87\xe0\xa6\x9f\xe0\xa6\xb0", "calculator" },   /* ক্যালকুলেটর */
    { "\xe0\xa6\xb9\xe0\xa6\xbf\xe0\xa6\xb8\xe0\xa6\xbe\xe0\xa6\xac", "calculator" }, /* হিসাব */
    { "\xe0\xa6\xaa\xe0\xa7\x87\xe0\xa6\x87\xe0\xa6\xa8\xe0\xa7\x8d\xe0\xa6\x9f", "paint" },                                       /* পেইন্ট */
    { "\xe0\xa6\xb8\xe0\xa7\x87\xe0\xa6\x9f\xe0\xa6\xbf\xe0\xa6\x82\xe0\xa6\xb8", "settings" },                                   /* সেটিংস */
    { "\xe0\xa6\x97\xe0\xa6\xbe\xe0\xa6\xa8", "music" },                              /* গান */
    { "\xe0\xa6\xae\xe0\xa6\xbf\xe0\xa6\x89\xe0\xa6\x9c\xe0\xa6\xbf\xe0\xa6\x95", "music" },                                       /* মিউজিক */
    { "\xe0\xa6\xad\xe0\xa6\xbf\xe0\xa6\xa1\xe0\xa6\xbf\xe0\xa6\x93", "video" },     /* ভিডিও */
    { "\xe0\xa6\xb0\xe0\xa7\x87\xe0\xa6\x95\xe0\xa6\xb0\xe0\xa7\x8d\xe0\xa6\xa1\xe0\xa6\xbe\xe0\xa6\xb0", "recorder" },           /* রেকর্ডার */
    { "\xe0\xa6\xac\xe0\xa7\x8d\xe0\xa6\xb0\xe0\xa6\xbe\xe0\xa6\x89\xe0\xa6\x9c\xe0\xa6\xbe\xe0\xa6\xb0", "netsurf" },             /* ব্রাউজার */
    { "\xe0\xa6\x87\xe0\xa6\xa8\xe0\xa7\x8d\xe0\xa6\x9f\xe0\xa6\xbe\xe0\xa6\xb0\xe0\xa6\xa8\xe0\xa7\x87\xe0\xa6\x9f", "netsurf" }, /* ইন্টারনেট */
    { "\xe0\xa6\xae\xe0\xa7\x87\xe0\xa6\x87\xe0\xa6\xb2", "mail" },                   /* মেইল */
    { "\xe0\xa6\x87\xe0\xa6\xae\xe0\xa7\x87\xe0\xa6\x87\xe0\xa6\xb2", "mail" },       /* ইমেইল */
    { "\xe0\xa6\x86\xe0\xa6\xac\xe0\xa6\xb9\xe0\xa6\xbe\xe0\xa6\x93\xe0\xa6\xaf\xe0\xa6\xbc\xe0\xa6\xbe", "weather" },             /* আবহাওয়া */
    { "\xe0\xa6\xaa\xe0\xa7\x8d\xe0\xa6\xaf\xe0\xa6\xbe\xe0\xa6\x95\xe0\xa7\x87\xe0\xa6\x9c", "packages" },                       /* প্যাকেজ */
    { "\xe0\xa6\xb8\xe0\xa6\xbe\xe0\xa6\xb9\xe0\xa6\xbe\xe0\xa6\xaf\xe0\xa7\x8d\xe0\xa6\xaf", "help" },                           /* সাহায্য */
    { "\xe0\xa6\xb9\xe0\xa7\x87\xe0\xa6\xb2\xe0\xa7\x8d\xe0\xa6\xaa", "help" },       /* হেল্প */
    { "\xe0\xa6\x95\xe0\xa7\x8b\xe0\xa6\xa1", "code" },                               /* কোড */
    { "\xe0\xa6\x9b\xe0\xa6\xac\xe0\xa6\xbf", "image" },                              /* ছবি */
    { "\xe0\xa6\xad\xe0\xa6\xaf\xe0\xa6\xbc\xe0\xa7\x87\xe0\xa6\xb8", "rozvoice" },   /* ভয়েস */
    { "\xe0\xa6\x93\xe0\xa6\xaf\xe0\xa6\xbc\xe0\xa6\xbe\xe0\xa6\xb0\xe0\xa7\x8d\xe0\xa6\xa1", "rozword" },                       /* ওয়ার্ড */
    { "\xe0\xa6\x87\xe0\xa6\x89\xe0\xa6\x9f\xe0\xa6\xbf\xe0\xa6\x89\xe0\xa6\xac", "roztube" },                                   /* ইউটিউব */
    { "\xe0\xa6\x9f\xe0\xa7\x87\xe0\xa6\x9f\xe0\xa7\x8d\xe0\xa6\xb0\xe0\xa6\xbf\xe0\xa6\xb8", "tetris" },                         /* টেট্রিস */
    { "\xe0\xa6\xb8\xe0\xa7\x8d\xe0\xa6\xa8\xe0\xa7\x87\xe0\xa6\x95", "snake" },      /* স্নেক */
    { "\xe0\xa6\x95\xe0\xa7\x8d\xe0\xa6\xb2\xe0\xa6\xa1", "rozclaude" },              /* ক্লড */
    { "\xe0\xa6\x9c\xe0\xa7\x87\xe0\xa6\xae\xe0\xa6\xbf\xe0\xa6\xa8\xe0\xa6\xbf", "gemini" },                                     /* জেমিনি */
    { "browser", "netsurf" }, { "internet", "netsurf" }, { "web", "netsurf" }, { "email", "mail" },
    { "youtube", "roztube" }, { "word", "rozword" }, { "voice", "rozvoice" }, { "claude", "rozclaude" },
    { "pdf", "rozpdf" }, { "recorder", "recorder" }, { "photos", "image" }, { "pictures", "image" },
    { "calculator", "calculator" }, { "player", "video" }, { "movie", "video" }, { "songs", "music" },
    { NULL, NULL } };

static const char *alias_of(const char *w)
{
    int i;
    for (i = 0; alias[i][0]; i++) if (near_word(w, alias[i][0])) return alias[i][1];
    return w;
}

/* সবচেয়ে মেলা অ্যাপ (from = এই শব্দ থেকে খোঁজা); না পেলে -1 */
static int match_app(int from)
{
    int best = -1, bs = 0, a, i;
    for (a = 0; a < napps; a++) {
        char nm[64], *w, *sv;
        int sc = 0, k;
        for (k = 0; apps[a].name[k] && k < 63; k++) nm[k] = (char)(apps[a].name[k] >= 'A' && apps[a].name[k] <= 'Z' ? apps[a].name[k] + 32 : apps[a].name[k]);
        nm[k] = 0;
        for (i = from; i < ntok; i++) {
            const char *t = alias_of(tok[i]);
            char cp[64];
            if (strlen(t) < 3) continue;
            snprintf(cp, sizeof(cp), "%s", nm);
            for (w = strtok_r(cp, " ()", &sv); w; w = strtok_r(NULL, " ()", &sv))
                if (near_word(t, w) || (strlen(t) >= 4 && starts(w, t))) { sc += 2; break; }
            if (!strcmp(t, apps[a].run) || near_word(t, apps[a].run)) sc += 3;
        }
        if (sc > bs || (sc == bs && sc > 0 && best >= 0 && strlen(apps[a].name) < strlen(apps[best].name))) { bs = sc; best = a; }
    }
    return bs > 0 ? best : -1;
}

static void open_app(int a)
{
    char c[400];
    if (apps[a].window) snprintf(c, sizeof(c), "exec %s", apps[a].run);
    else snprintf(c, sizeof(c), "exec rozterm -w -e '%s'", apps[a].run);
    spawn(c);
}

/* ---------- নিজের কমান্ড: ~/.config/voice-commands — "বাক্য = কমান্ড" ---------- */
static int user_command(const char *joined)
{
    char p[300], line[600], best_cmd[500] = "";
    size_t best_len = 0;
    FILE *f;
    conf_path(p, sizeof(p), "voice-commands");
    if (!(f = fopen(p, "r"))) return 0;
    while (fgets(line, sizeof(line), f)) {
        char *eq, phrase[300];
        size_t pl;
        line[strcspn(line, "\r\n")] = 0;
        if (line[0] == '#' || !(eq = strchr(line, '='))) continue;
        *eq = 0;
        {                                         /* বাক্যটাও একইভাবে স্বাভাবিক */
            char save[sizeof(tokbuf)];
            char *ts[MAXTOK];
            int sn = ntok, i;
            memcpy(save, tokbuf, sizeof(tokbuf));
            memcpy(ts, tok, sizeof(ts));
            tokenize(line);
            for (i = 0; i < ntok; i++) if (tok[i] > tokbuf) tok[i][-1] = ' ';
            snprintf(phrase, sizeof(phrase), "%s", tokbuf);
            memcpy(tokbuf, save, sizeof(tokbuf));
            memcpy(tok, ts, sizeof(ts));
            ntok = sn;
        }
        pl = strlen(phrase);
        if (pl >= 2 && (strstr(joined, phrase) || (clen(phrase) >= 6 && lev(joined, phrase) <= clen(phrase) / 5)) &&
            pl > best_len) {
            best_len = pl;
            snprintf(best_cmd, sizeof(best_cmd), "%s", eq + 1 + strspn(eq + 1, " "));
        }
    }
    fclose(f);
    if (!best_cmd[0]) return 0;
    rlog("run", best_cmd);
    spawn(best_cmd);
    say("Done", "\xe0\xa6\x95\xe0\xa6\xb0\xe0\xa6\xb2\xe0\xa6\xbe\xe0\xa6\xae");        /* করলাম */
    return 1;
}

/* ---------- কমান্ড বোঝা ---------- */
static char confirm_action;                      /* 'p' বন্ধ, 'r' আবার চালু — "yes"-এর অপেক্ষা */
static long confirm_until;
static int test_mode;                            /* --test: শুধু ছাপা */
static struct conf C;
static int cmd_quiet;                            /* ১.৯.৬-১০: না বুঝলে চুপ (ডাকের পরে এক-দুটো ফালতু শব্দ) */
static int bangla_on(void) { return C.bangla; }

static const char *const w_open[] = { "open", "start", "launch", "run", "show",
    "\xe0\xa6\x96\xe0\xa7\x8b\xe0\xa6\xb2\xe0\xa7\x8b", "\xe0\xa6\x96\xe0\xa7\x81\xe0\xa6\xb2\xe0\xa7\x8b",   /* খোলো খুলো */
    "\xe0\xa6\x96\xe0\xa7\x8b\xe0\xa6\xb2", "\xe0\xa6\x96\xe0\xa7\x81\xe0\xa6\xb2\xe0\xa7\x87",             /* খোল খুলে */
    "\xe0\xa6\x9a\xe0\xa6\xbe\xe0\xa6\xb2\xe0\xa6\xbe\xe0\xa6\x93", "\xe0\xa6\x93\xe0\xa6\xaa\xe0\xa7\x87\xe0\xa6\xa8",   /* চালাও ওপেন */
    "\xe0\xa6\xa6\xe0\xa7\x87\xe0\xa6\x96\xe0\xa6\xbe\xe0\xa6\x93", NULL };                                 /* দেখাও */
static const char *const w_vol[] = { "volume", "sound", "louder", "quieter", "mute", "unmute",
    "\xe0\xa6\x86\xe0\xa6\x93\xe0\xa6\xaf\xe0\xa6\xbc\xe0\xa6\xbe\xe0\xa6\x9c",                            /* আওয়াজ */
    "\xe0\xa6\xb6\xe0\xa6\xac\xe0\xa7\x8d\xe0\xa6\xa6", "\xe0\xa6\xad\xe0\xa6\xb2\xe0\xa6\xbf\xe0\xa6\x89\xe0\xa6\xae", NULL };   /* শব্দ ভলিউম */
static const char *const w_up[] = { "up", "louder", "increase", "raise", "more", "higher",
    "\xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\xa1\xe0\xa6\xbc\xe0\xa6\xbe\xe0\xa6\x93", "\xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\xa1\xe0\xa6\xbc\xe0\xa6\xbe",   /* বাড়াও বাড়া */
    "\xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\xa1\xe0\xa6\xbc\xe0\xa6\xbf\xe0\xa6\xaf\xe0\xa6\xbc\xe0\xa7\x87", "\xe0\xa6\xac\xe0\xa7\x87\xe0\xa6\xb6\xe0\xa6\xbf", NULL };   /* বাড়িয়ে বেশি */
static const char *const w_down[] = { "down", "lower", "quieter", "decrease", "less", "reduce",
    "\xe0\xa6\x95\xe0\xa6\xae\xe0\xa6\xbe\xe0\xa6\x93", "\xe0\xa6\x95\xe0\xa6\xae\xe0\xa6\xbe",               /* কমাও কমা */
    "\xe0\xa6\x95\xe0\xa6\xae\xe0\xa6\xbf\xe0\xa6\xaf\xe0\xa6\xbc\xe0\xa7\x87", "\xe0\xa6\x95\xe0\xa6\xae", NULL };   /* কমিয়ে কম */
static const char *const w_off[] = { "mute", "off", "silent", "silence",
    "\xe0\xa6\xac\xe0\xa6\xa8\xe0\xa7\x8d\xe0\xa6\xa7", "\xe0\xa6\xae\xe0\xa6\xbf\xe0\xa6\x89\xe0\xa6\x9f", NULL };   /* বন্ধ মিউট */
static const char *const w_on[] = { "unmute", "on",
    "\xe0\xa6\x9a\xe0\xa6\xbe\xe0\xa6\xb2\xe0\xa7\x81", NULL };                                             /* চালু */
static const char *const w_close[] = { "close", "quit", "exit",
    "\xe0\xa6\xac\xe0\xa6\xa8\xe0\xa7\x8d\xe0\xa6\xa7", "\xe0\xa6\x95\xe0\xa7\x8d\xe0\xa6\xb2\xe0\xa7\x8b\xe0\xa6\x9c", NULL };   /* বন্ধ ক্লোজ */
static const char *const w_win[] = { "window", "this", "it", "app", "program",
    "\xe0\xa6\x9c\xe0\xa6\xbe\xe0\xa6\xa8\xe0\xa6\xbe\xe0\xa6\xb2\xe0\xa6\xbe", "\xe0\xa6\x89\xe0\xa6\x87\xe0\xa6\xa8\xe0\xa7\x8d\xe0\xa6\xa1\xe0\xa7\x8b",   /* জানালা উইন্ডো */
    "\xe0\xa6\x8f\xe0\xa6\x9f\xe0\xa6\xbe", "\xe0\xa6\x8f\xe0\xa6\x9f\xe0\xa6\xbf", "\xe0\xa6\x85\xe0\xa7\x8d\xe0\xa6\xaf\xe0\xa6\xbe\xe0\xa6\xaa", NULL };   /* এটা এটি অ্যাপ */
static const char *const w_pc[] = { "computer", "pc", "system", "laptop",
    "\xe0\xa6\x95\xe0\xa6\xae\xe0\xa7\x8d\xe0\xa6\xaa\xe0\xa6\xbf\xe0\xa6\x89\xe0\xa6\x9f\xe0\xa6\xbe\xe0\xa6\xb0", "\xe0\xa6\xaa\xe0\xa6\xbf\xe0\xa6\xb8\xe0\xa6\xbf", NULL };   /* কম্পিউটার পিসি */
static const char *const p_shutdown[] = { "shut down", "shutdown", "power off", "turn off the computer",
    "\xe0\xa6\xb6\xe0\xa6\xbe\xe0\xa6\x9f\xe0\xa6\xa1\xe0\xa6\xbe\xe0\xa6\x89\xe0\xa6\xa8", NULL };          /* শাটডাউন */
static const char *const p_restart[] = { "restart", "reboot",
    "\xe0\xa6\xb0\xe0\xa6\xbf\xe0\xa6\xb8\xe0\xa7\x8d\xe0\xa6\x9f\xe0\xa6\xbe\xe0\xa6\xb0\xe0\xa7\x8d\xe0\xa6\x9f",   /* রিস্টার্ট */
    "\xe0\xa6\x86\xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\xb0 \xe0\xa6\x9a\xe0\xa6\xbe\xe0\xa6\xb2\xe0\xa7\x81", NULL };   /* আবার চালু */
static const char *const w_shot[] = { "screenshot", "\xe0\xa6\xb8\xe0\xa7\x8d\xe0\xa6\x95\xe0\xa7\x8d\xe0\xa6\xb0\xe0\xa6\xbf\xe0\xa6\xa8\xe0\xa6\xb6\xe0\xa6\x9f", NULL };   /* স্ক্রিনশট */
static const char *const p_shot[] = { "screen shot", "take a picture of the screen",
    "\xe0\xa6\xb8\xe0\xa7\x8d\xe0\xa6\x95\xe0\xa7\x8d\xe0\xa6\xb0\xe0\xa6\xbf\xe0\xa6\xa8\xe0\xa7\x87\xe0\xa6\xb0 \xe0\xa6\x9b\xe0\xa6\xac\xe0\xa6\xbf", NULL };   /* স্ক্রিনের ছবি */
static const char *const w_time[] = { "time", "clock",
    "\xe0\xa6\x95\xe0\xa6\xaf\xe0\xa6\xbc\xe0\xa6\x9f\xe0\xa6\xbe", "\xe0\xa6\x95\xe0\xa6\x9f\xe0\xa6\xbe",   /* কয়টা কটা */
    "\xe0\xa6\xb8\xe0\xa6\xae\xe0\xa6\xaf\xe0\xa6\xbc", "\xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\x9c\xe0\xa7\x87", NULL };   /* সময় বাজে */
static const char *const w_date[] = { "date",
    "\xe0\xa6\xa4\xe0\xa6\xbe\xe0\xa6\xb0\xe0\xa6\xbf\xe0\xa6\x96", NULL };   /* তারিখ */
static const char *const p_date[] = { "what day", "which day", "day is it", "day is today",
    "\xe0\xa6\x95\xe0\xa7\x80 \xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\xb0", "\xe0\xa6\x95\xe0\xa6\xbf \xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\xb0", NULL };   /* কী বার, কি বার */
static const char *const p_sleep[] = { "stop listening", "go to sleep", "sleep now",
    "\xe0\xa6\xb6\xe0\xa7\x8b\xe0\xa6\xa8\xe0\xa6\xbe \xe0\xa6\xac\xe0\xa6\xa8\xe0\xa7\x8d\xe0\xa6\xa7",       /* শোনা বন্ধ */
    "\xe0\xa6\x98\xe0\xa7\x81\xe0\xa6\xae\xe0\xa6\xbe\xe0\xa6\x93", NULL };                                 /* ঘুমাও */
static const char *const p_help[] = { "what can you do", "help me", "what can i say",
    "\xe0\xa6\x95\xe0\xa7\x80 \xe0\xa6\xaa\xe0\xa6\xbe\xe0\xa6\xb0\xe0\xa7\x8b", "\xe0\xa6\x95\xe0\xa6\xbf \xe0\xa6\xaa\xe0\xa6\xbe\xe0\xa6\xb0\xe0\xa7\x8b", NULL };   /* কী পারো কি পারো */
static const char *const w_yes[] = { "yes", "yeah", "yep", "sure", "ok", "okay", "confirm", "do",
    "\xe0\xa6\xb9\xe0\xa7\x8d\xe0\xa6\xaf\xe0\xa6\xbe\xe0\xa6\x81", "\xe0\xa6\xb9\xe0\xa6\xbe", "\xe0\xa6\xb9\xe0\xa7\x8d\xe0\xa6\xaf\xe0\xa6\xbe",   /* হ্যাঁ হা হ্যা */
    "\xe0\xa6\xb9\xe0\xa6\xbe\xe0\xa6\x81", "\xe0\xa6\x9c\xe0\xa6\xbf", "\xe0\xa6\x95\xe0\xa6\xb0\xe0\xa7\x8b", NULL };   /* হাঁ জি করো */

/* ---------- ১.৯.৬-১১: নিরাপত্তার নিয়ম আর শেখা ---------- */
/* মুখের কথায় এই শব্দ থাকলে রোজি কিছুই করে না (ফাইল মোছা/বদলানো/খোঁজা, প্রোগ্রাম মারা, ইনস্টল ...) */
static const char *const deny_words_default[] = { "delete", "deleted", "remove", "removed", "rm", "rmdir", "erase", "wipe",
    "format", "grep", "kill", "killall", "uninstall", "install", "sudo", "chmod", "chown", "mv", "rename", "dd", "mkfs",
    "fdisk", "partition", "destroy", "overwrite", "truncate", "shred", "purge", "systest", "test", "script", "shell",
    "bash", "command", "commands", "execute", "terminal command",
    "\xe0\xa6\xae\xe0\xa7\x81\xe0\xa6\x9b\xe0\xa7\x8b", "\xe0\xa6\xae\xe0\xa7\x81\xe0\xa6\x9b\xe0\xa7\x87",   /* মুছো মুছে */
    "\xe0\xa6\xa1\xe0\xa6\xbf\xe0\xa6\xb2\xe0\xa6\xbf\xe0\xa6\x9f", "\xe0\xa6\xb0\xe0\xa6\xbf\xe0\xa6\xae\xe0\xa7\x81\xe0\xa6\xad", NULL };   /* ডিলিট রিমুভ */

#define MAXRULE 64
struct rule { char kind; char pat[80]; };        /* kind: 'a' allow, 'd' deny, 'q' ask, 'D' deny-word, 'A' allow-word */
static struct rule rules[MAXRULE];
static int nrules;
#define MAXWORD 64
static char word_canon[MAXWORD][80], word_var[MAXWORD][120];
static int nwords;

static void lower_trim(char *d, size_t n, const char *s)
{
    size_t o = 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s && o + 1 < n) { char c = *s++; d[o++] = (char)(c >= 'A' && c <= 'Z' ? c + 32 : c); }
    while (o && (d[o - 1] == ' ' || d[o - 1] == '\t' || d[o - 1] == '\r' || d[o - 1] == '\n')) o--;
    d[o] = 0;
}

static void load_rules(void)                     /* ~/.config/rozy-rules আর rozy-words */
{
    char p[300], line[300];
    FILE *f;
    nrules = 0;
    conf_path(p, sizeof(p), "rozy-rules");
    if ((f = fopen(p, "r"))) {
        while (fgets(line, sizeof(line), f) && nrules < MAXRULE) {
            char *c = strchr(line, '#'), *col;
            struct rule r;
            if (c) *c = 0;
            if (!(col = strchr(line, ':'))) continue;
            *col = 0;
            lower_trim(r.pat, sizeof(r.pat), col + 1);
            if (!r.pat[0]) continue;
            if (!strcmp(line, "allow")) r.kind = 'a';
            else if (!strcmp(line, "deny")) r.kind = 'd';
            else if (!strcmp(line, "ask")) r.kind = 'q';
            else if (!strcmp(line, "deny-word")) r.kind = 'D';
            else if (!strcmp(line, "allow-word")) r.kind = 'A';
            else continue;
            rules[nrules++] = r;
        }
        fclose(f);
    }
    nwords = 0;
    conf_path(p, sizeof(p), "rozy-words");
    if ((f = fopen(p, "r"))) {
        while (fgets(line, sizeof(line), f)) {
            char *eq = strchr(line, '='), *v, *sv;
            char canon[80];
            if (line[0] == '#' || !eq) continue;
            *eq = 0;
            lower_trim(canon, sizeof(canon), line);
            for (v = strtok_r(eq + 1, ",", &sv); v && nwords < MAXWORD; v = strtok_r(NULL, ",", &sv)) {
                lower_trim(word_var[nwords], sizeof(word_var[0]), v);
                if (!word_var[nwords][0]) continue;
                snprintf(word_canon[nwords], sizeof(word_canon[0]), "%s", canon);
                nwords++;
            }
        }
        fclose(f);
    }
}

/* শেখানো বানান: লেখায় ভুল বানান (পুরো শব্দ/বাক্যাংশ) থাকলে আসলটা বসানো */
static void apply_words(char *joined, size_t n)
{
    int i;
    for (i = 0; i < nwords; i++) {
        char pad[1300], var[130], out[1300], *hit;
        snprintf(pad, sizeof(pad), " %s ", joined);
        snprintf(var, sizeof(var), " %s ", word_var[i]);
        if (!(hit = strstr(pad, var))) continue;
        *hit = 0;
        snprintf(out, sizeof(out), "%s %s %s", pad, word_canon[i], hit + strlen(var));
        lower_trim(joined, n, out);
        {                                         /* দুই ফাঁকা → এক */
            char *a = joined, *b = joined;
            while (*b) { if (!(b[0] == ' ' && b[1] == ' ')) *a++ = *b; b++; }
            *a = 0;
        }
    }
}

static int word_allowed(const char *w)
{
    int i;
    for (i = 0; i < nrules; i++) if (rules[i].kind == 'A' && !strcmp(rules[i].pat, w)) return 1;
    return 0;
}

/* নিষিদ্ধ শব্দ থাকলে সেটা ফেরত (নইলে NULL) — কাছাকাছি বানানও ("delet") */
static const char *blocked_word(const char *joined)
{
    int i, k;
    for (k = 0; deny_words_default[k]; k++) {
        const char *d = deny_words_default[k];
        if (word_allowed(d)) continue;
        if (strchr(d, ' ')) { if (strstr(joined, d)) return d; continue; }
        for (i = 0; i < ntok; i++) if (near_word(tok[i], d) || (clen(d) >= 4 && starts(tok[i], d))) return d;
    }
    for (k = 0; k < nrules; k++)
        if (rules[k].kind == 'D') {
            if (strchr(rules[k].pat, ' ')) { if (strstr(joined, rules[k].pat)) return rules[k].pat; continue; }
            for (i = 0; i < ntok; i++) if (near_word(tok[i], rules[k].pat)) return rules[k].pat;
        }
    return NULL;
}

/* কাজটা চলবে? action: "open notepad", "close window", "screenshot", "volume", "shutdown", "restart", "my commands"
 * ফেরত 'a' চলবে, 'd' নয়, 'q' আগে "yes"। deny আগে, তারপর ask, তারপর allow, শেষে ডিফল্ট। */
static char rule_check(const char *action, char deflt)
{
    int i, ask = 0, allow = 0;
    for (i = 0; i < nrules; i++) {
        const char *pt = rules[i].pat;
        size_t l = strlen(pt);
        int m = !strcmp(pt, action) || (l >= 2 && pt[l - 1] == '*' && !strncmp(pt, action, l - 1));
        if (!m) continue;
        if (rules[i].kind == 'd') return 'd';
        if (rules[i].kind == 'q') ask = 1;
        if (rules[i].kind == 'a') allow = 1;
    }
    return ask ? 'q' : allow ? 'a' : deflt;
}

static int rule_exact_allow(const char *action)  /* টার্মিনালের প্রোগ্রাম: শুধু নাম ধরে "allow: open systest" */
{
    int i;
    for (i = 0; i < nrules; i++) if (rules[i].kind == 'a' && !strcmp(rules[i].pat, action)) return 1;
    return 0;
}

static void remember_unknown(const char *joined)  /* ~/.config/rozy-unknown — শেষ ২০টা, একই কথা একবার */
{
    char p[300], lines[20][200], line[200];
    int n = 0, i;
    FILE *f;
    if (test_mode || strlen(joined) < 3) return;
    conf_path(p, sizeof(p), "rozy-unknown");
    if ((f = fopen(p, "r"))) {
        while (fgets(line, sizeof(line), f) && n < 20) {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0] && strcmp(line, joined)) snprintf(lines[n++], sizeof(lines[0]), "%s", line);
        }
        fclose(f);
    }
    if (!(f = fopen(p, "w"))) return;
    for (i = n >= 20 ? 1 : 0; i < n; i++) fprintf(f, "%s\n", lines[i]);
    fprintf(f, "%s\n", joined);
    fclose(f);
}

static int pend_app = -1;                        /* "ask" নিয়মে "yes"-এর অপেক্ষায় থাকা কাজ */
static char pend_wm[24];

static const char *bn_digits(int v, char *out, size_t n)   /* ১২ — বাংলা অঙ্ক */
{
    char d[16];
    size_t o = 0;
    int i;
    snprintf(d, sizeof(d), "%d", v);
    for (i = 0; d[i] && o + 4 < n; i++) {
        unsigned c = 0x09E6 + (unsigned)(d[i] - '0');
        out[o++] = (char)(0xE0 | (c >> 12)); out[o++] = (char)(0x80 | ((c >> 6) & 0x3F)); out[o++] = (char)(0x80 | (c & 0x3F));
    }
    out[o] = 0;
    return out;
}

/* tok[from..] কমান্ড; ফেরত 1 = কিছু করা হলো */
static int do_command(int from)
{
    char joined[1200] = "", m1[200], m2[200];
    int i, a;
    for (i = from; i < ntok; i++) {
        strncat(joined, tok[i], sizeof(joined) - strlen(joined) - 2);
        if (i + 1 < ntok) strcat(joined, " ");
    }
    if (from > 0) {                               /* শুধু কমান্ডের শব্দগুলো নিয়ে tok আবার */
        char tmp[1200];
        snprintf(tmp, sizeof(tmp), "%s", joined);
        tokenize(tmp);
    }
    st_bn = has_bangla(joined);
    if (!joined[0]) return 0;
    if (nwords) {                                 /* ১.৯.৬-১১: শেখানো বানান */
        char before[1200];
        snprintf(before, sizeof(before), "%s", joined);
        apply_words(joined, sizeof(joined));
        if (strcmp(before, joined)) {
            char tmp[1200];
            rlog("taught", joined);
            snprintf(tmp, sizeof(tmp), "%s", joined);
            tokenize(tmp);
        }
    }
    rlog("command", joined);
    if (test_mode) printf("command: [%s]\n", joined);
    {                                             /* ১.৯.৬-১১: নিষিদ্ধ শব্দ — কিছুই নয় */
        const char *bw = blocked_word(joined);
        if (bw) {
            rlog("refused", bw);
            if (test_mode) { printf("-> refused (word \"%s\")\n", bw); return 1; }
            snprintf(m1, sizeof(m1), "I do not do \"%s\" by voice", bw);
            say(m1, NULL);
            beep(0);
            return 1;
        }
    }

    if (!test_mode && rule_check("my commands", 'a') != 'd' && user_command(joined)) return 1;
    if (has_phrase(joined, p_sleep)) {
        if (test_mode) { puts("-> stop listening"); return 1; }
        C.wake = 0; conf_save(&C);
        say("I stopped listening (Win+V still works)", "\xe0\xa6\xb6\xe0\xa7\x8b\xe0\xa6\xa8\xe0\xa6\xbe \xe0\xa6\xac\xe0\xa6\xa8\xe0\xa7\x8d\xe0\xa6\xa7 (Win+V \xe0\xa6\x9a\xe0\xa6\xb2\xe0\xa6\xac\xe0\xa7\x87)");
        raise(SIGHUP);
        return 1;
    }
    if (has_phrase(joined, p_help)) {
        if (test_mode) { puts("-> help rozy"); return 1; }
        spawn("exec help rozy");
        return 1;
    }
    if (has_phrase(joined, p_shutdown) || (any_word(w_pc) && any_word(w_off) && !any_word(w_vol))) {
        if (test_mode) { puts("-> shutdown (asks yes)"); return 1; }
        confirm_action = 'p'; confirm_until = now_ms() + 9000;
        say("Shut down the computer? Say \"yes\"", "\xe0\xa6\x95\xe0\xa6\xae\xe0\xa7\x8d\xe0\xa6\xaa\xe0\xa6\xbf\xe0\xa6\x89\xe0\xa6\x9f\xe0\xa6\xbe\xe0\xa6\xb0 \xe0\xa6\xac\xe0\xa6\xa8\xe0\xa7\x8d\xe0\xa6\xa7 \xe0\xa6\x95\xe0\xa6\xb0\xe0\xa6\xac? \"\xe0\xa6\xb9\xe0\xa7\x8d\xe0\xa6\xaf\xe0\xa6\xbe\xe0\xa6\x81\" \xe0\xa6\xac\xe0\xa6\xb2\xe0\xa7\x81\xe0\xa6\xa8");
        beep(0);
        return 1;
    }
    if (has_phrase(joined, p_restart)) {
        if (test_mode) { puts("-> restart (asks yes)"); return 1; }
        confirm_action = 'r'; confirm_until = now_ms() + 9000;
        say("Restart the computer? Say \"yes\"", "\xe0\xa6\x86\xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\xb0 \xe0\xa6\x9a\xe0\xa6\xbe\xe0\xa6\xb2\xe0\xa7\x81 \xe0\xa6\x95\xe0\xa6\xb0\xe0\xa6\xac? \"\xe0\xa6\xb9\xe0\xa7\x8d\xe0\xa6\xaf\xe0\xa6\xbe\xe0\xa6\x81\" \xe0\xa6\xac\xe0\xa6\xb2\xe0\xa7\x81\xe0\xa6\xa8");
        beep(0);
        return 1;
    }
    if ((any_word(w_vol) || (any_word(w_up) && ntok <= 2) || (any_word(w_down) && ntok <= 2)) &&
        rule_check("volume", 'a') == 'd') {
        say("Volume is not allowed by voice (Rozy's rules)", NULL);
        return 1;
    }
    if (any_word(w_vol) || (any_word(w_up) && ntok <= 2) || (any_word(w_down) && ntok <= 2)) {
        int v = mixer_get(), nv;
        char st[16];
        if (any_word(w_on) && !any_word(w_up)) nv = 60;
        else if (any_word(w_off) && !any_word(w_down)) nv = 0;
        else if (any_word(w_down)) nv = (v < 0 ? 60 : v) - 15;
        else if (any_word(w_up)) nv = (v < 0 ? 60 : v) + 15;
        else nv = -2;
        if (nv == -2) return 0;
        if (nv < 0) nv = 0;
        if (nv > 100) nv = 100;
        if (test_mode) { printf("-> volume %d\n", nv); return 1; }
        mixer_set(nv);
        snprintf(m1, sizeof(m1), "Volume %d%%", nv);
        snprintf(m2, sizeof(m2), "\xe0\xa6\x86\xe0\xa6\x93\xe0\xa6\xaf\xe0\xa6\xbc\xe0\xa6\xbe\xe0\xa6\x9c %s%%", bn_digits(nv, st, sizeof(st)));
        say(m1, m2);
        return 1;
    }
    if (any_word(w_shot) || has_phrase(joined, p_shot)) {
        char r = rule_check("screenshot", 'a');
        if (test_mode) { printf("-> screenshot%s\n", r == 'd' ? " (denied by rules)" : r == 'q' ? " (asks yes)" : ""); return 1; }
        if (r == 'd') { say("Screenshots are not allowed by voice (Rozy's rules)", NULL); return 1; }
        if (r == 'q') { snprintf(pend_wm, sizeof(pend_wm), "screenshot"); pend_app = -1; confirm_action = 'g';
                        confirm_until = now_ms() + 9000; say("Take a screenshot? Say \"yes\"", NULL); beep(0); return 1; }
        wm_cmd("screenshot");
        return 1;
    }
    if (any_word(w_close) && (any_word(w_win) || ntok <= 2) && !any_word(w_open)) {
        char r = rule_check("close window", 'a');
        if (test_mode) { printf("-> close window%s\n", r == 'd' ? " (denied by rules)" : r == 'q' ? " (asks yes)" : ""); return 1; }
        if (r == 'd') { say("Closing windows is not allowed by voice (Rozy's rules)", NULL); return 1; }
        if (r == 'q') { snprintf(pend_wm, sizeof(pend_wm), "close"); pend_app = -1; confirm_action = 'g';
                        confirm_until = now_ms() + 9000; say("Close the window? Say \"yes\"", NULL); beep(0); return 1; }
        wm_cmd("close");
        say("Closing the window", "\xe0\xa6\x9c\xe0\xa6\xbe\xe0\xa6\xa8\xe0\xa6\xbe\xe0\xa6\xb2\xe0\xa6\xbe \xe0\xa6\xac\xe0\xa6\xa8\xe0\xa7\x8d\xe0\xa6\xa7 \xe0\xa6\x95\xe0\xa6\xb0\xe0\xa6\x9b\xe0\xa6\xbf");
        return 1;
    }
    if (any_word(w_time) && !any_word(w_open)) {
        time_t t = time(NULL);
        struct tm *tm = localtime(&t);
        char h[16], mm[16];
        int h12 = tm->tm_hour % 12 ? tm->tm_hour % 12 : 12;
        if (test_mode) { puts("-> time"); return 1; }
        snprintf(m1, sizeof(m1), "It is %d:%02d %s", h12, tm->tm_min, tm->tm_hour < 12 ? "AM" : "PM");
        bn_digits(h12, h, sizeof(h));
        bn_digits(tm->tm_min, mm, sizeof(mm));
        snprintf(m2, sizeof(m2), "\xe0\xa6\x8f\xe0\xa6\x96\xe0\xa6\xa8 %s\xe0\xa6\x9f\xe0\xa6\xbe %s %s", h, mm,
                 "\xe0\xa6\xae\xe0\xa6\xbf\xe0\xa6\xa8\xe0\xa6\xbf\xe0\xa6\x9f");                  /* এখন ৪টা ৩৫ মিনিট */
        say(m1, m2);
        return 1;
    }
    if ((any_word(w_date) || has_phrase(joined, p_date)) && !any_word(w_open)) {
        time_t t = time(NULL);
        struct tm *tm = localtime(&t);
        char d[16], y[16], yr[24];
        if (test_mode) { puts("-> date"); return 1; }
        strftime(m1, sizeof(m1), "Today is %A, %d %B %Y", tm);
        snprintf(m2, sizeof(m2), "\xe0\xa6\x86\xe0\xa6\x9c %s/%s/%s", bn_digits(tm->tm_mday, d, sizeof(d)),
                 bn_digits(tm->tm_mon + 1, y, sizeof(y)), bn_digits(tm->tm_year + 1900, yr, sizeof(yr)));
        say(m1, m2);
        return 1;
    }
    a = match_app(0);
    if (a >= 0) {
        char act[80], lname[64], r;
        lower_trim(lname, sizeof(lname), apps[a].name);
        snprintf(act, sizeof(act), "open %s", lname);
        r = rule_check(act, apps[a].window ? 'a' : 'd');   /* ১.৯.৬-১১: টার্মিনালের প্রোগ্রাম ডিফল্টে নয় */
        if (r == 'a' && !apps[a].window && !rule_exact_allow(act)) r = 'd';   /* "allow: open *" টার্মিনালে খাটে না */
        if (test_mode) { printf("-> open %s (%s)%s\n", apps[a].name, apps[a].run, r == 'd' ? " (refused)" : r == 'q' ? " (asks yes)" : ""); return 1; }
        if (r == 'd') {
            rlog("refused", act);
            snprintf(m1, sizeof(m1), apps[a].window ? "Opening %s is not allowed (Rozy's rules)"
                                                    : "I do not start terminal programs like %s by voice", apps[a].name);
            say(m1, NULL);
            beep(0);
            return 1;
        }
        if (r == 'q') {
            pend_app = a; pend_wm[0] = 0; confirm_action = 'g'; confirm_until = now_ms() + 9000;
            snprintf(m1, sizeof(m1), "Open %s? Say \"yes\"", apps[a].name);
            say(m1, NULL);
            beep(0);
            return 1;
        }
        open_app(a);
        snprintf(m1, sizeof(m1), "Opening %s", apps[a].name);
        snprintf(m2, sizeof(m2), "%s \xe0\xa6\x96\xe0\xa7\x81\xe0\xa6\xb2\xe0\xa6\x9b\xe0\xa6\xbf", apps[a].name);   /* … খুলছি */
        say(m1, m2);
        return 1;
    }
    if (test_mode) { puts("-> not understood"); return 0; }
    if (cmd_quiet) return 0;
    remember_unknown(joined);                     /* ১.৯.৬-১১: `rozy --teach`-এ শেখানো যায় */
    snprintf(m1, sizeof(m1), "I did not understand: %s", joined);
    snprintf(m2, sizeof(m2), "\xe0\xa6\xac\xe0\xa7\x81\xe0\xa6\x9d\xe0\xa6\xbf\xe0\xa6\xa8\xe0\xa6\xbf: %s", joined);   /* বুঝিনি: */
    say(m1, m2);
    return 0;
}

/* ---------- whisper-listen চালানো ---------- */
static pid_t p_cap = -1, p_lis = -1, p_grp = -1;
static int lis_fd = -1, lis_ready, ptt_active, ptt_pending, ptt_pending_up;
static char lbuf[8192];
static int llen;
static long await_until, last_use, pipe_started;
static int await_hold;                           /* ১.৯.৬-১০: অপেক্ষার মধ্যে কথা শুরু হলো — F এলে সেটাই কমান্ড */
static long await_hold_at;
static int pipe_fails;
static char cur_model_name[16];
static int p_lis_pid_for_mute(void) { return lis_ready ? (int)p_lis : 0; }

static void pipe_stop(void)
{
    int t;
    if (p_grp > 0) kill(-p_grp, SIGTERM);
    if (p_cap > 0) kill(p_cap, SIGTERM);
    if (p_lis > 0) kill(p_lis, SIGTERM);
    if (lis_fd >= 0) close(lis_fd);
    for (t = 0; t < 100 && (p_cap > 0 || p_lis > 0); t++) {
        if (p_cap > 0 && waitpid(p_cap, NULL, WNOHANG) != 0) p_cap = -1;
        if (p_lis > 0 && waitpid(p_lis, NULL, WNOHANG) != 0) p_lis = -1;
        usleep(10000);
    }
    if (p_cap > 0) { kill(p_cap, SIGKILL); waitpid(p_cap, NULL, 0); }
    if (p_lis > 0) { kill(p_lis, SIGKILL); waitpid(p_lis, NULL, 0); }
    p_cap = p_lis = p_grp = -1;
    lis_fd = -1;
    lis_ready = ptt_active = 0;
    llen = 0;
    set_icon("rozy-off", "");
}

static int pipe_start(void)
{
    static const int order[] = { 0, 1, 2, 3 };
    char mpath[300], bin[200], thr[16], gate[32];
    const char *av[24];
    int pa[2], po[2], k = 0, i, ok = 0, mi = C.model;
    long nc = sysconf(_SC_NPROCESSORS_ONLN);
    if (p_lis > 0) return 0;
    if (access("/dev/dsp", R_OK) != 0) { say("No microphone found (help sound)", "\xe0\xa6\xae\xe0\xa6\xbe\xe0\xa6\x87\xe0\xa6\x95 \xe0\xa6\xaa\xe0\xa6\xbe\xe0\xa6\x87\xe0\xa6\xa8\xe0\xa6\xbf (help sound)"); return -1; }
    ok = model_file(mi, mpath, sizeof(mpath));
    for (i = 0; i < 4 && !ok; i++) { mi = order[i]; ok = model_file(mi, mpath, sizeof(mpath)); }
    if (!ok) { say("No model - rozpkg install whisper-model-turbo", NULL); return -1; }
    snprintf(cur_model_name, sizeof(cur_model_name), "%s", mnames[mi]);
    snprintf(bin, sizeof(bin), "/usr/libexec/whisper/whisper-listen-%s", cpu_avx2() ? "avx2" : "sse");
    if (access(bin, X_OK) != 0) snprintf(bin, sizeof(bin), "/usr/libexec/whisper/whisper-listen-sse");
    snprintf(thr, sizeof(thr), "%ld", nc >= 4 ? nc / 2 : nc >= 2 ? 2 : 1);      /* অর্ধেক কোর — বাকিরা অন্য কাজে */
    snprintf(gate, sizeof(gate), "%.2f", near_rel(C.near));
    av[k++] = bin; av[k++] = "-m"; av[k++] = mpath; av[k++] = "-l"; av[k++] = C.bangla ? "auto" : "en"; av[k++] = "-t"; av[k++] = thr;
    av[k++] = "--prompt";
    av[k++] = C.bangla ? "Hello Roz. \xe0\xa6\xb0\xe0\xa7\x8b\xe0\xa6\x9c\xe0\xa6\xbf \xe0\xa6\x86\xe0\xa6\x9b\xe0\xa7\x8b?"
                       : "Hey Roz, open Files, Calculator, Notepad, Settings.";   /* ১.৯.৬-১০/১১: শুধু ইংরেজি; নামের বানান ঠিক রাখতে */
    av[k++] = "--fast";
    av[k++] = "--gate-rel"; av[k++] = gate; av[k++] = "--gate"; av[k++] = "0.004";
    av[k++] = "--max-utt"; av[k++] = "8"; av[k++] = "--no-partial";
    av[k] = NULL;
    if (pipe(pa) < 0) return -1;
    if (pipe(po) < 0) { close(pa[0]); close(pa[1]); return -1; }
    p_cap = fork();
    if (p_cap == 0) {
        setpgid(0, 0);
        dup2(pa[1], 1);
        close(pa[0]); close(pa[1]); close(po[0]); close(po[1]);
        execl("/usr/bin/rozvoice", "rozvoice", "--capture", "--nosave", (char *)NULL);
        _exit(127);
    }
    if (p_cap < 0) { close(pa[0]); close(pa[1]); close(po[0]); close(po[1]); p_cap = -1; return -1; }
    setpgid(p_cap, p_cap);
    p_grp = p_cap;
    p_lis = fork();
    if (p_lis == 0) {
        int nul = open("/dev/null", O_WRONLY);
        setpgid(0, p_grp);
        dup2(pa[0], 0);
        dup2(po[1], 1);
        if (nul >= 0) dup2(nul, 2);
        close(pa[0]); close(pa[1]); close(po[0]); close(po[1]);
        execv(av[0], (char *const *)av);
        printf("E cannot start %s\n", av[0]);
        _exit(127);
    }
    setpgid(p_lis, p_grp);
    close(pa[0]); close(pa[1]); close(po[1]);
    lis_fd = po[0];
    fcntl(lis_fd, F_SETFL, fcntl(lis_fd, F_GETFL) | O_NONBLOCK);
    lis_ready = 0;
    llen = 0;
    pipe_started = now_ms();
    set_icon("rozy-off", "...");
    return 0;
}

static void ptt_press(void)
{
    last_use = now_ms();
    if (lis_ready && p_lis > 0) {
        kill(p_lis, SIGUSR1);
        ptt_active = 1;
        set_icon("rozy-heard", "");
        beep(1);
        return;
    }
    ptt_pending = 1; ptt_pending_up = 0;
    if (p_lis <= 0) pipe_start();
    say("Loading the model - keep holding Win+V...", "\xe0\xa6\xae\xe0\xa6\xa1\xe0\xa7\x87\xe0\xa6\xb2 \xe0\xa6\xb2\xe0\xa7\x8b\xe0\xa6\xa1 \xe0\xa6\xb9\xe0\xa6\x9a\xe0\xa7\x8d\xe0\xa6\x9b\xe0\xa7\x87 - Win+V \xe0\xa6\x9a\xe0\xa7\x87\xe0\xa6\xaa\xe0\xa7\x87 \xe0\xa6\xa7\xe0\xa6\xb0\xe0\xa7\x87 \xe0\xa6\xb0\xe0\xa6\xbe\xe0\xa6\x96\xe0\xa7\x81\xe0\xa6\xa8...");
}

static void ptt_release(void)
{
    last_use = now_ms();
    if (ptt_active && p_lis > 0) { kill(p_lis, SIGUSR2); return; }
    if (ptt_pending) ptt_pending_up = 1;
}

/* whisper-listen-এর একটা লাইন */
static void on_line(char *s)
{
    char text[1100];
    int w;
    if (s[0] == 'R') {
        lis_ready = 1;
        pipe_fails = 0;
        set_icon(C.wake ? "rozy-on" : "rozy-off", "");
        if (ptt_pending) {
            ptt_pending = 0;
            if (!ptt_pending_up) { kill(p_lis, SIGUSR1); ptt_active = 1; set_icon("rozy-heard", ""); beep(1); }
            else say("Ready - hold Win+V and speak", "\xe0\xa6\xa4\xe0\xa7\x88\xe0\xa6\xb0\xe0\xa6\xbf - Win+V \xe0\xa6\x9a\xe0\xa7\x87\xe0\xa6\xaa\xe0\xa7\x87 \xe0\xa6\xa7\xe0\xa6\xb0\xe0\xa7\x87 \xe0\xa6\xac\xe0\xa6\xb2\xe0\xa7\x81\xe0\xa6\xa8");
        }
        return;
    }
    if (s[0] == 'V') {
        if (access(METER_FILE, F_OK) == 0) {     /* জানালা খোলা: জোর দেখাতে */
            int fd = open(LEVEL_FILE, O_WRONLY | O_CREAT | O_TRUNC, 0666);
            if (fd >= 0) { if (write(fd, s + 2, strlen(s + 2)) < 0) { } close(fd); }
        }
        return;
    }
    if (s[0] == 'E') { rlog("error", s + 2); say(s[1] ? s + 2 : "error", NULL); return; }
    if (s[0] == 'S') {                            /* ১.৯.৬-১০: অপেক্ষার মধ্যে কথা শুরু */
        if (now_ms() < await_until) { await_hold = 1; await_hold_at = now_ms(); set_icon("rozy-heard", "..."); }
        return;
    }
    if (s[0] == 'W') { if (ptt_active || now_ms() < await_until || await_hold) set_icon("rozy-heard", "..."); return; }
    if (s[0] != 'F' && s[0] != 'K') return;
    snprintf(text, sizeof(text), "%s", s[1] ? s + 2 : "");
    to_bangla(text);
    if (!text[0]) {
        if (s[0] == 'K') { ptt_active = 0; set_icon(C.wake ? "rozy-on" : "rozy-off", ""); say("I heard nothing", "\xe0\xa6\x95\xe0\xa6\xbf\xe0\xa6\x9b\xe0\xa7\x81 \xe0\xa6\xb6\xe0\xa7\x81\xe0\xa6\xa8\xe0\xa6\xbf\xe0\xa6\xa8\xe0\xa6\xbf"); }
        return;
    }
    rlog(s[0] == 'K' ? "heard (Win+V)" : "heard", text);
    tokenize(text);
    {                                             /* prompt-এর প্রতিধ্বনি (চুপচাপে whisper কখনো prompt-টাই লেখে) */
        int hasen = 0, hasbn = 0, i;
        for (i = 0; i < ntok; i++) {
            if (in_list(tok[i], roz_en) || in_list(tok[i], roz_name)) hasen = 1;
            if (in_list(tok[i], rozi_bn)) hasbn = 1;
        }
        if (hasen && hasbn) { rlog("ignored", "prompt echo"); return; }
    }
    if (s[0] == 'K') {                            /* Win+V: ডাক লাগে না */
        ptt_active = 0;
        w = find_wake();
        do_command(w > 0 ? w : 0);
        set_icon(C.wake ? "rozy-on" : "rozy-off", "");
        return;
    }
    if (confirm_action && now_ms() < confirm_until) {
        char act = confirm_action;
        confirm_action = 0;
        st_bn = has_bangla(text);
        if (any_word(w_yes) && act == 'g') {      /* ১.৯.৬-১১: "ask" নিয়মের কাজ */
            rlog("confirmed", pend_app >= 0 ? apps[pend_app].name : pend_wm);
            if (pend_app >= 0) open_app(pend_app);
            else if (pend_wm[0]) wm_cmd(pend_wm);
            pend_app = -1; pend_wm[0] = 0;
        } else if (any_word(w_yes)) {
            rlog("confirmed", act == 'p' ? "shutdown" : "restart");
            wm_cmd(act == 'p' ? "shutdown" : "restart");
        } else say("Cancelled", "\xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\xa4\xe0\xa6\xbf\xe0\xa6\xb2");
        return;
    }
    w = find_wake();
    if (now_ms() < await_until || await_hold) {   /* ডাকের পরের বাক্য = কমান্ড (whisper দেরি করলেও) */
        await_until = 0;
        await_hold = 0;
        do_command(w > 0 ? w : 0);
        set_icon("rozy-on", "");
        return;
    }
    if (w < 0 || !C.wake) return;
    last_use = now_ms();
    if (w < ntok) {                               /* "Hello Roz, open files" — একই বাক্যে */
        int done;
        cmd_quiet = ntok - w <= 2;                /* "রোজি তো", "hey roz there" — শুধু ডাক ধরা */
        done = do_command(w);
        cmd_quiet = 0;
        if (done || ntok - w > 2) { beep(1); set_icon("rozy-on", ""); return; }
        tokenize(text);
    }
    st_bn = wake_lang == 'b';
    await_until = now_ms() + 9000;                /* উত্তর (~১.৫ সে) + বলার সময় */
    set_icon("rozy-heard", "");
    say("Yes, I'm listening...", "\xe0\xa6\xac\xe0\xa6\xb2\xe0\xa7\x8b, \xe0\xa6\xb6\xe0\xa7\x81\xe0\xa6\xa8\xe0\xa6\x9b\xe0\xa6\xbf...");   /* বলো, শুনছি... */
    reply_listening(wake_lang);
}

static void pipe_read(void)
{
    for (;;) {
        ssize_t n;
        int i;
        if (lis_fd < 0) return;
        n = read(lis_fd, lbuf + llen, sizeof(lbuf) - 1 - (size_t)llen);
        if (n > 0) {
            llen += (int)n;
            for (;;) {
                for (i = 0; i < llen && lbuf[i] != '\n'; i++) { }
                if (i >= llen) break;
                lbuf[i] = 0;
                on_line(lbuf);
                memmove(lbuf, lbuf + i + 1, (size_t)(llen - i - 1));
                llen -= i + 1;
            }
            if (llen >= (int)sizeof(lbuf) - 1) llen = 0;
            continue;
        }
        if (n < 0 && errno == EAGAIN) return;
        if (n < 0 && errno == EINTR) continue;    /* সংকেত (Win+V) */
        /* whisper-listen বন্ধ হয়ে গেল (মাইক নেই, মডেল ভাঙা ...) */
        pipe_stop();
        if (C.wake && ++pipe_fails <= 3) {
            rlog("error", "the listener stopped - starting again");
        } else if (C.wake) {
            say("Rozy stopped: the microphone or model does not work (help rozy)", NULL);
        }
        return;
    }
}

/* ---------- পেছনের Rozy ---------- */
static volatile sig_atomic_t sig_hup, sig_usr1, sig_usr2, sig_term;
static void on_sig(int s)
{
    if (s == SIGHUP) sig_hup = 1;
    else if (s == SIGUSR1) sig_usr1 = 1;
    else if (s == SIGUSR2) sig_usr2 = 1;
    else sig_term = 1;
}

static int daemon_main(void)
{
    FILE *f;
    struct sigaction sa;
    long last_panel = 0, retry_at = 0;
    if (daemon_pid()) return 0;
    mkdir(PANEL_DIR, 0777);
    if ((f = fopen(PID_FILE, "w"))) { fprintf(f, "%d\n", (int)getpid()); fclose(f); }
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sig;
    sigaction(SIGHUP, &sa, NULL); sigaction(SIGUSR1, &sa, NULL); sigaction(SIGUSR2, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    conf_load(&C);
    load_apps();
    load_rules();                             /* ১.৯.৬-১১ */
    rlog("start", C.wake ? "listening for the wake words" : "Win+V only");
    set_icon("rozy-off", "");
    panel_write();
    if (C.wake) pipe_start();
    while (!sig_term) {
        long now = now_ms();
        if (sig_hup) {                            /* সেটিংস বদলেছে (Rozy-র জানালা) */
            struct conf o = C;
            sig_hup = 0;
            conf_load(&C);
            load_apps();
            load_rules();                             /* ১.৯.৬-১১ */
            if (p_lis > 0 && (o.model != C.model || o.near != C.near)) pipe_stop();
            if (C.wake && p_lis <= 0) { pipe_fails = 0; pipe_start(); }
            if (!C.wake && p_lis > 0 && !ptt_active) pipe_stop();
            if (lis_ready) set_icon(C.wake ? "rozy-on" : "rozy-off", "");
        }
        if (sig_usr1) { sig_usr1 = 0; ptt_press(); }
        if (sig_usr2) { sig_usr2 = 0; ptt_release(); }
        pipe_read();
        if (C.wake && p_lis <= 0 && pipe_fails > 0 && pipe_fails <= 3) {
            if (!retry_at) retry_at = now + 5000;
            else if (now > retry_at) { retry_at = 0; pipe_start(); }
        }
        if (await_until && now > await_until && !await_hold) { await_until = 0; set_icon(lis_ready ? "rozy-on" : "rozy-off", ""); }
        if (await_hold && now - await_hold_at > 60000) { await_hold = 0; set_icon(lis_ready ? "rozy-on" : "rozy-off", ""); }
        if (confirm_action && now > confirm_until) { confirm_action = 0; say("Cancelled", "\xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\xa4\xe0\xa6\xbf\xe0\xa6\xb2"); }
        if (!C.wake && p_lis > 0 && !ptt_active && !ptt_pending && now - last_use > 120000) pipe_stop();   /* শুধু Win+V: ২ মিনিট পরে মডেল ছাড়া */
        if (now - last_panel > 20 * 60 * 1000) { last_panel = now; panel_write(); }   /* rozwm ১ ঘণ্টার পুরোনো applet লুকায় */
        while (waitpid(-1, NULL, WNOHANG) > 0) { }
        usleep(40000);
    }
    pipe_stop();
    unlink(PANEL_FILE);
    unlink(PID_FILE);
    unlink(LEVEL_FILE);
    rlog("stop", "");
    return 0;
}

/* ---------- Rozy-র জানালা ---------- */
static void autostart_path(char *p, size_t n) { conf_path(p, n, "autostart/rozy.app"); }
static void rules_template(const char *p);       /* ১.৯.৬-১১ (নিচে) */

static int menu_main(void)
{
    ui_ctx U, *u = &U;
    struct conf c;
    int have[4], i, start_with = 0, lvl = 0, glvl = -1;
    char ap[300];
    long last_lvl = 0;
    conf_load(&c);
    for (i = 0; i < 4; i++) { char p[300]; have[i] = model_file(i, p, sizeof(p)); }
    autostart_path(ap, sizeof(ap));
    start_with = access(ap, F_OK) == 0;
    if (gfx_init_window("Rozy - voice commands", 560, 460) < 0) {
        fprintf(stderr, "rozy: needs the desktop\n");
        return 1;
    }
    ui_init(u);
    mkdir(PANEL_DIR, 0777);
    close(open(METER_FILE, O_WRONLY | O_CREAT, 0666));
    while (ui_run(u)) {
        gfx_surface *s = u->s;
        const struct ui_theme *T = ui_theme_get();
        int W = u->w, x = 20, y = 16, changed = 0, mx;
        pid_t dp = daemon_pid();
        char line[200];
        gfx_fill_rect(s, 0, 0, W, u->h, T->window_bg);
        gfx_text(s, NULL, x, y, c.bangla ? "Rozy listens for \"Hello Roz\" or \"\xe0\xa6\xb0\xe0\xa7\x8b\xe0\xa6\x9c\xe0\xa6\xbf \xe0\xa6\x86\xe0\xa6\x9b\xe0\xa7\x8b\", then does what you say."
                                         : "Rozy listens for \"Hey Roz\" (or Hi / Hello Roz), then does what you say.", T->text);
        y += 22;
        gfx_text(s, NULL, x, y, "Or hold Win+V, speak, let go - no wake words needed.", T->text_dim);
        y += 30;
        if (ui_do_check(u, x, y, "Listen for the wake words (in the background)", &c.wake)) changed = 1;
        y += 30;
        if (ui_do_check(u, x, y, "Start Rozy with rozOS", &start_with)) {
            if (start_with) {
                FILE *f;
                char d[300];
                conf_path(d, sizeof(d), "autostart");
                mkdir(d, 0755);
                if ((f = fopen(ap, "w"))) {
                    fprintf(f, "# Rozy voice commands - help rozy\nname: Rozy (voice commands)\nrun: rozy\npanel: rozy\n");
                    fclose(f);
                }
            } else unlink(ap);
        }
        y += 36;
        gfx_text(s, NULL, x, y + 2, "Model", T->text_dim);
        mx = x + 90;
        for (i = 0; i < 4; i++) {
            if (!have[i]) continue;
            if (ui_do_radio(u, mx, y, mnames[i], &c.model, i)) changed = 1;
            mx += 90;
        }
        y += 22;
        gfx_text(s, NULL, x + 90, y, "small: fast (default). turbo: better, but slow.", T->text_dim);
        y += 34;
        gfx_text(s, NULL, x, y + 2, "Distance", T->text_dim);
        {
            int v = c.near;
            if (ui_do_slider(u, x + 90, y, 300, &v, 1, 10)) { c.near = v; changed = 1; }
            snprintf(line, sizeof(line), "%d", c.near);
            gfx_text(s, NULL, x + 400, y + 2, line, T->text);
        }
        y += 28;
        gfx_text(s, NULL, x + 90, y, "1 = only close and loud, 10 = far sounds too (more CPU)", T->text_dim);
        y += 26;
        {                                         /* মাইকের জোর আর সীমার দাগ */
            int bw = 300, gx = (int)(sqrtf(near_gate(c.near)) * 160.0f), fill;
            if (u->now - last_lvl > 150) {
                FILE *f = fopen(LEVEL_FILE, "r");
                last_lvl = u->now;
                glvl = -1;
                if (f) { if (fscanf(f, "%d %d", &lvl, &glvl) < 1) lvl = 0; fclose(f); }
            }
            if (dp && glvl >= 0) gx = glvl;      /* ১.৯.৬-৯: whisper-listen-এর আসল সীমা */
            if (gx > 100) gx = 100;
            fill = bw * (lvl > 100 ? 100 : lvl) / 100;
            gfx_text(s, NULL, x, y, "Your voice", T->text_dim);
            gfx_fill_rect(s, x + 90, y + 2, bw, 12, T->field);
            if (dp && fill > 0) gfx_fill_rect(s, x + 90, y + 2, fill, 12, lvl >= gx ? T->accent : T->text_dim);
            gfx_fill_rect(s, x + 90 + bw * gx / 100, y - 2, 2, 20, GFX_RGB(230, 110, 90));
            y += 22;
            gfx_text(s, NULL, x + 90, y, dp ? "Speak from your seat: the bar should pass the red line." :
                     "(start Rozy to see the microphone)", T->text_dim);
        }
        y += 34;
        if (dp) snprintf(line, sizeof(line), "Rozy is running - %s", c.wake ? "listening for the wake words" : "Win+V only");
        else snprintf(line, sizeof(line), "Rozy is not running");
        gfx_text(s, NULL, x, y, line, dp ? T->accent : T->text_dim);
        y += 30;
        if (ui_do_button(u, x, y, 120, 30, dp ? "Quit Rozy" : "Start Rozy")) {
            if (dp) kill(dp, SIGTERM);
            else spawn("exec rozy");
        }
        if (ui_do_button(u, x + 130, y, 140, 30, "My commands...")) {
            char p[300];
            FILE *f;
            conf_path(p, sizeof(p), "voice-commands");
            if (access(p, F_OK) != 0 && (f = fopen(p, "w"))) {
                fprintf(f, "# Rozy: your own voice commands (help rozy). One per line:  words = command\n"
                           "# The words may be English or Bangla; the command runs like in a terminal.\n"
                           "# open my project = code /home/projects\n"
                           "# \xe0\xa6\x97\xe0\xa6\xbe\xe0\xa6\xa8 \xe0\xa6\x9a\xe0\xa6\xbe\xe0\xa6\xb2\xe0\xa6\xbe\xe0\xa6\x93 = rozmusic /home/Music\n");
                fclose(f);
            }
            snprintf(line, sizeof(line), "exec notepad '%s'", p);
            spawn(line);
        }
        if (ui_do_button(u, x + 280, y, 140, 30, "What can I say?")) spawn("exec help rozy");
        if (ui_do_button(u, x, y + 40, 150, 30, "Teach Rozy...")) spawn("exec rozy --teach");   /* ১.৯.৬-১১ */
        if (ui_do_button(u, x + 160, y + 40, 120, 30, "Rules...")) {
            char p[300];
            conf_path(p, sizeof(p), "rozy-rules");
            rules_template(p);
            snprintf(line, sizeof(line), "exec notepad '%s'", p);
            spawn(line);
        }
        if (changed) {
            conf_save(&c);
            if (dp) kill(dp, SIGHUP);
            else if (c.wake) spawn("exec rozy");
        }
        if (u->key == 27) ui_quit(u);
        while (waitpid(-1, NULL, WNOHANG) > 0) { }
        u->tick_ms = 200;
    }
    unlink(METER_FILE);
    gfx_quit();
    return 0;
}

/* ---------- ১.৯.৬-১১: শেখানো (rozy --teach) ---------- */
static void rules_template(const char *p)
{
    FILE *f;
    if (access(p, F_OK) == 0 || !(f = fopen(p, "w"))) return;
    fprintf(f, "# Rozy's rules (help rozy). One per line:\n"
               "#   allow: ACTION   deny: ACTION   ask: ACTION   (ask = Rozy asks \"yes\" first)\n"
               "#   deny-word: WORD   (never act when this word is heard)   allow-word: WORD\n"
               "# ACTION: open APP-NAME (or open *), close window, screenshot, volume, my commands\n"
               "# Terminal programs (Self-test, Shell, kmon ...) never start by voice unless allowed by name.\n"
               "# deny: open terminal\n# ask: close window\n# allow: open self-test\n# deny-word: format\n");
    fclose(f);
}

static int teach_main(void)
{
    ui_ctx U, *u = &U;
    char up[300], wp[300], rp[300];
    static char phr[20][200], tgt[120][80];
    const char *pl[20], *tl[120];
    int np = 0, nt = 0, psel = 0, ptop = 0, tsel = 0, ttop = 0, i, reload = 1;
    char msg[200] = "";
    conf_path(up, sizeof(up), "rozy-unknown");
    conf_path(wp, sizeof(wp), "rozy-words");
    conf_path(rp, sizeof(rp), "rozy-rules");
    load_apps();
    for (i = 0; i < napps && nt < 110; i++)
        if (apps[i].window) {
            char ln[64];
            lower_trim(ln, sizeof(ln), apps[i].name);
            snprintf(tgt[nt++], sizeof(tgt[0]), "open %s", ln);
        }
    {
        static const char *const acts[] = { "close window", "take a screenshot", "volume up", "volume down", "mute",
                                            "what time is it", "what is the date", "stop listening", NULL };
        for (i = 0; acts[i] && nt < 120; i++) snprintf(tgt[nt++], sizeof(tgt[0]), "%s", acts[i]);
    }
    for (i = 0; i < nt; i++) tl[i] = tgt[i];
    if (gfx_init_window("Teach Rozy", 640, 440) < 0) { fprintf(stderr, "rozy: needs the desktop\n"); return 1; }
    ui_init(u);
    while (ui_run(u)) {
        gfx_surface *s = u->s;
        const struct ui_theme *T = ui_theme_get();
        int W = u->w, H = u->h, x = 16, y = 14, lw = (W - 48) / 2;
        if (reload) {                             /* না-বোঝা কথা, নতুনটা আগে */
            FILE *f = fopen(up, "r");
            char line[200], tmp[20][200];
            int n = 0;
            reload = 0;
            while (f && fgets(line, sizeof(line), f) && n < 20) { line[strcspn(line, "\r\n")] = 0; if (line[0]) snprintf(tmp[n++], 200, "%s", line); }
            if (f) fclose(f);
            np = n;
            for (i = 0; i < n; i++) { snprintf(phr[i], 200, "%s", tmp[n - 1 - i]); pl[i] = phr[i]; }
            if (psel >= np) psel = np ? np - 1 : 0;
        }
        gfx_fill_rect(s, 0, 0, W, H, T->window_bg);
        gfx_text(s, NULL, x, y, "Rozy did not understand these. Choose one, choose what it meant, Save.", T->text);
        y += 26;
        gfx_text(s, NULL, x, y, "What you said", T->text_dim);
        gfx_text(s, NULL, x + lw + 16, y, "It meant", T->text_dim);
        y += 20;
        if (np) ui_do_list(u, x, y, lw, H - y - 96, pl, np, &psel, &ptop);
        else gfx_text(s, NULL, x + 8, y + 8, "(nothing yet)", T->text_dim);
        ui_do_list(u, x + lw + 16, y, lw, H - y - 96, tl, nt, &tsel, &ttop);
        y = H - 84;
        if (msg[0]) gfx_text(s, NULL, x, y, msg, T->accent);
        y += 24;
        if (ui_do_button(u, x, y, 110, 30, "Save") && np && psel < np && tsel < nt) {
            FILE *f = fopen(wp, "a");
            if (f) {
                fprintf(f, "%s = %s\n", tgt[tsel], phr[psel]);
                fclose(f);
                snprintf(msg, sizeof(msg), "Saved: \"%.60s\" = %s", phr[psel], tgt[tsel]);
            }
            {                                     /* তালিকা থেকে সরানো */
                FILE *g = fopen(up, "w");
                for (i = np - 1; g && i >= 0; i--) if (i != psel) fprintf(g, "%s\n", phr[i]);
                if (g) fclose(g);
            }
            if (daemon_pid()) kill(daemon_pid(), SIGHUP);
            reload = 1;
        }
        if (ui_do_button(u, x + 120, y, 110, 30, "Forget") && np && psel < np) {
            FILE *g = fopen(up, "w");
            for (i = np - 1; g && i >= 0; i--) if (i != psel) fprintf(g, "%s\n", phr[i]);
            if (g) fclose(g);
            reload = 1;
        }
        if (ui_do_button(u, x + 240, y, 170, 30, "Taught words...")) {
            char c[400];
            FILE *f;
            if (access(wp, F_OK) != 0 && (f = fopen(wp, "w"))) {
                fprintf(f, "# Rozy's taught words (help rozy):  real words = how whisper wrote it, other spelling\n"
                           "# open calculator = open the calcu later\n");
                fclose(f);
            }
            snprintf(c, sizeof(c), "exec notepad '%s'", wp);
            spawn(c);
        }
        if (ui_do_button(u, x + 420, y, 120, 30, "Rules...")) {
            char c[400];
            rules_template(rp);
            snprintf(c, sizeof(c), "exec notepad '%s'", rp);
            spawn(c);
        }
        if (u->key == 27) ui_quit(u);
        while (waitpid(-1, NULL, WNOHANG) > 0) { }
    }
    gfx_quit();
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--teach")) return teach_main();   /* ১.৯.৬-১১ */
    if (argc > 1 && !strcmp(argv[1], "--menu")) return menu_main();
    if (argc > 1 && !strcmp(argv[1], "--stop")) {
        pid_t p = daemon_pid();
        if (p) kill(p, SIGTERM);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--test-file")) {   /* প্রতি লাইনে একটা বাক্য (বাংলা পরীক্ষার জন্য) */
        FILE *f = fopen(argv[2], "r");
        char t[1100];
        test_mode = 1;
        load_apps();
        load_rules();                             /* ১.৯.৬-১১ */
        while (f && fgets(t, sizeof(t), f)) {
            int w;
            t[strcspn(t, "\r\n")] = 0;
            if (!t[0]) continue;
            printf("\"%s\"\n  ", t);
            to_bangla(t);
            tokenize(t);
            w = find_wake();
            printf("wake: %s, ", w >= 0 ? "yes" : "no");
            do_command(w > 0 ? w : 0);
        }
        if (f) fclose(f);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--test")) {
        int w;
        char t[1100];
        test_mode = 1;
        load_apps();
        load_rules();                             /* ১.৯.৬-১১ */
        snprintf(t, sizeof(t), "%s", argv[2]);
        to_bangla(t);
        tokenize(t);
        w = find_wake();
        printf("wake: %s (command from word %d)\n", w >= 0 ? "yes" : "no", w);
        do_command(w > 0 ? w : 0);
        return 0;
    }
    if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        printf("usage: rozy            start Rozy in the background (opens its window if it runs)\n"
               "       rozy --menu     Rozy's window (on/off, model, distance, start with rozOS)\n"
               "       rozy --stop     stop Rozy\n"
               "       rozy --test \"hello roz open files\"   show what Rozy would do\n"
               "       rozy --test-file FILE   the same for every line of FILE\n"
               "       rozy --teach    teach Rozy what it did not understand; rules\n");
        return 0;
    }
    if (daemon_pid()) {                           /* আগে থেকেই চলছে: জানালা */
        return menu_main();
    }
    if (fork() == 0) { setsid(); return daemon_main(); }   /* টার্মিনাল থেকে চালালেও পেছনে */
    return 0;
}
