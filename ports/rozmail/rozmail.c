/* rozmail 1.1 — rozOS-এর ইমেইল (ধাপ ৩১ক; ১.১ = ধাপ ৩১গ)
 *
 * 1.1: কয়েকটা মেইল একসাথে বাছাই (Ctrl/Shift+ক্লিক, Ctrl+A, Shift+তীর) — Delete/Mark read একবারে;
 *      Windows-এর মতো হালকা রং (সাদা পড়ার পাতা, হালকা ধূসর তালিকা, কালো লেখা);
 *      বড় মেইল (> ৩০০ KB): আগে শুধু লেখা (BODYSTRUCTURE), অ্যাটাচমেন্ট দরকার হলে — % দেখিয়ে;
 *      প্যানেলের ✉ বুটের সাথে সাথে (নেট আসার আগেই), প্রথম ৩ মিনিট ১০ সেকেন্ড পরপর চেষ্টা।
 *
 *   rozmail                     জানালা: ফোল্ডার, মেইলের তালিকা, পড়া, Reply/Forward, অ্যাটাচমেন্ট
 *   rozmail --compose [FILE]    নতুন মেইলের জানালা (FILE = আগে থেকে ভরা: Reply/Forward)
 *   rozmail --tray              (ডেস্কটপ চালায়) প্যানেলে ✉ আর না-পড়া মেইলের সংখ্যা
 *   rozmail setup | folders | list | read | send | unread    — টার্মিনাল (rozmail help)
 *
 * IMAP + SMTP (mailcore.c), TLS librozhttp-এর rozhttp_sock দিয়ে (সার্টিফিকেট যাচাই, TLS 1.3/1.2)।
 * আপাতত Gmail (App Password) — অন্য সার্ভার: Account settings-এ host/port বদলাও। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <fcntl.h>
#include <pthread.h>
#include <termios.h>
#include <dirent.h>
#include <math.h>                  /* ধাপ ৩৩গ: আইকন */
#include <sys/stat.h>
#include <rozos.h>
#include <rozui.h>
#include <rozgfx.h>
#include "mailcore.h"

#define APP        "rozmail"
#define VERSION    "1.1"
#define PANEL_DIR  "/tmp/.rozpanel"
#define PANEL_FILE "/tmp/.rozpanel/rozmail"
#define PANEL_PID  "/tmp/.rozpanel/rozmail.pid"
#define ICON_DIR   "/usr/share/rozmail"
#define SELF_BIN   "/usr/bin/rozmail"
#define PAGE       100                      /* একবারে কয়টা মেইলের হেডার */
#define BIG_MAIL   (300 * 1024)             /* এর চেয়ে বড় মেইলে আগে শুধু লেখা (৩১গ) */

static struct mc_account g_acct;
static int g_have_acct;

/* ====================================================================== */
/*  ছোট সাহায্য                                                            */
/* ====================================================================== */
static void mkdir_p(const char *path)
{
    char tmp[700], *p;
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (p = tmp + 1; *p; p++)
        if (*p == '/') { *p = '\0'; mkdir(tmp, 0755); *p = '/'; }
    mkdir(tmp, 0755);
}

static const char *home(void)
{
    const char *h = getenv("HOME");
    return h && *h ? h : "/home";
}

static int has_ext(const char *name, const char *ext)
{
    size_t n = strlen(name), k = strlen(ext), i;
    if (n < k) return 0;
    for (i = 0; i < k; i++)
        if (tolower((unsigned char)name[n - k + i]) != tolower((unsigned char)ext[i])) return 0;
    return 1;
}

/* প্যানেলে ✉ (+ সংখ্যা) — ৩০ঘ-এর applet ফাইল */
static void write_panel(int unseen)
{
    FILE *f;
    char tmp[64];
    mkdir(PANEL_DIR, 0777);
    snprintf(tmp, sizeof(tmp), "%s.tmp", PANEL_FILE);
    f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "icon=%s/%s.png\n", ICON_DIR, unseen > 0 ? "mail-new" : "mail");
    if (unseen > 0) fprintf(f, "text=%d\n", unseen);
    if (unseen >= 0) fprintf(f, "tip=%d unread\n", unseen);
    fprintf(f, "click=rozmail\n");
    fclose(f);
    rename(tmp, PANEL_FILE);
}

/* ক্যাশের ফোল্ডার: ~/.cache/rozmail/<ঠিকানা>/<ফোল্ডার> */
static void cache_folder(const char *raw, char *out, size_t size)
{
    char a[300], f[300];
    mc_safe_name(g_acct.email, a, sizeof(a));
    mc_safe_name(raw, f, sizeof(f));
    snprintf(out, size, "%s/%s/%s", mc_cache_dir(), a, f);
}

/* ====================================================================== */
/*  টার্মিনাল                                                              */
/* ====================================================================== */
static void ask(const char *prompt, char *buf, size_t size, int secret)
{
    struct termios t, old;
    int tty = isatty(0);
    printf("%s", prompt);
    fflush(stdout);
    if (secret && tty && tcgetattr(0, &old) == 0) {
        t = old;
        t.c_lflag &= ~(tcflag_t)ECHO;
        tcsetattr(0, TCSANOW, &t);
    }
    if (!fgets(buf, (int)size, stdin)) buf[0] = '\0';
    buf[strcspn(buf, "\r\n")] = '\0';
    if (secret && tty) { tcsetattr(0, TCSANOW, &old); printf("\n"); }
}

static void strip_spaces(char *s)
{
    char *o = s;
    for (; *s; s++) if (*s != ' ') *o++ = *s;
    *o = '\0';
}

/* টার্মিনালের কলাম: UTF-8 অক্ষর না কেটে cols অক্ষরে কাটা/ফাঁকা দিয়ে ভরা (size ≥ cols*4+1) */
static void utf8_pad(char *s, int cols)
{
    int c = 0;
    char *p = s;
    while (*p && c < cols) {
        p++;
        while (((unsigned char)*p & 0xC0) == 0x80) p++;
        c++;
    }
    *p = '\0';
    while (c++ < cols) *p++ = ' ';
    *p = '\0';
}

static int cli_setup(void)
{
    char err[MC_ERR], b[300];
    struct imap im;
    struct mc_account a;
    mc_account_load(&a);
    printf("rozmail setup - Gmail: turn on 2-Step Verification, then make an App Password at\n"
           "  https://myaccount.google.com/apppasswords  (16 letters; spaces do not matter)\n\n");
    ask("Your name: ", b, sizeof(b), 0); if (b[0]) snprintf(a.name, sizeof(a.name), "%s", b);
    ask("Email address: ", b, sizeof(b), 0); if (b[0]) snprintf(a.email, sizeof(a.email), "%s", b);
    ask("App Password: ", b, sizeof(b), 1); strip_spaces(b); if (b[0]) snprintf(a.pass, sizeof(a.pass), "%s", b);
    printf("Servers (Enter = keep): IMAP %s:%d, SMTP %s:%d\n", a.imap_host, a.imap_port, a.smtp_host, a.smtp_port);
    ask("IMAP server: ", b, sizeof(b), 0); if (b[0]) snprintf(a.imap_host, sizeof(a.imap_host), "%s", b);
    ask("SMTP server: ", b, sizeof(b), 0); if (b[0]) snprintf(a.smtp_host, sizeof(a.smtp_host), "%s", b);
    printf("Checking IMAP %s ...\n", a.imap_host);
    if (imap_open(&im, &a) < 0) { fprintf(stderr, "rozmail: %s\n", im.err); return 1; }
    imap_close(&im);
    printf("Checking SMTP %s ...\n", a.smtp_host);
    if (smtp_check(&a, err) < 0) { fprintf(stderr, "rozmail: %s\n", err); return 1; }
    if (mc_account_save(&a, err) < 0) { fprintf(stderr, "rozmail: %s\n", err); return 1; }
    printf("Saved. Run `rozmail` (or Start > Network > Mail).\n");
    return 0;
}

static int need_account(void)
{
    if (!g_have_acct) { fprintf(stderr, "rozmail: no account yet - run `rozmail setup`\n"); return -1; }
    return 0;
}

static int cli_open(struct imap *im)
{
    if (need_account() < 0) return -1;
    if (imap_open(im, &g_acct) < 0) { fprintf(stderr, "rozmail: %s\n", im->err); return -1; }
    return 0;
}

static const char *find_folder(struct imap *im, const char *want, char *raw, size_t size)
{
    struct mc_folder *f;
    int n, i;
    snprintf(raw, size, "%s", want);
    if (imap_list(im, &f, &n) < 0) return raw;
    for (i = 0; i < n; i++)
        if (!strcasecmp(f[i].name, want) || !strcasecmp(f[i].role, want) || !strcmp(f[i].raw, want)) {
            snprintf(raw, size, "%s", f[i].raw);
            break;
        }
    free(f);
    return raw;
}

static int cli_main(int argc, char **argv)
{
    const char *cmd = argv[1];
    struct imap im;
    char raw[300];
    if (!strcmp(cmd, "setup")) return cli_setup();
    if (!strcmp(cmd, "folders")) {
        struct mc_folder *f;
        int n, i;
        if (cli_open(&im) < 0) return 1;
        if (imap_list(&im, &f, &n) < 0) { fprintf(stderr, "rozmail: %s\n", im.err); return 1; }
        for (i = 0; i < n; i++) printf("%-10s %s\n", f[i].role[0] ? f[i].role : "-", f[i].name);
        free(f);
        imap_close(&im);
        return 0;
    }
    if (!strcmp(cmd, "unread")) {
        int u;
        if (cli_open(&im) < 0) return 1;
        u = imap_unseen(&im, "INBOX");
        imap_close(&im);
        if (u < 0) { fprintf(stderr, "rozmail: %s\n", im.err); return 1; }
        printf("%d\n", u);
        write_panel(u);
        return 0;
    }
    if (!strcmp(cmd, "list")) {
        const char *folder = "INBOX";
        int count = 20, i, n;
        struct mc_header *h;
        for (i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "-n") && i + 1 < argc) count = atoi(argv[++i]);
            else folder = argv[i];
        }
        if (cli_open(&im) < 0) return 1;
        find_folder(&im, folder, raw, sizeof(raw));
        if (imap_select(&im, raw) < 0 || imap_headers(&im, 0, count, &h, &n) < 0) {
            fprintf(stderr, "rozmail: %s\n", im.err);
            return 1;
        }
        printf("%s: %ld messages\n", raw, im.exists);
        for (i = 0; i < n; i++) {
            char d[40], who[200];
            mc_format_date(h[i].date, d, sizeof(d), 0);
            mc_addr_name(h[i].from, who, sizeof(who));
            utf8_pad(who, 24);
            printf("%c %7ld  %-8s  %s  %s%s\n", h[i].seen ? ' ' : '*', h[i].uid, d, who, h[i].subject,
                   h[i].attach ? "  [+]" : "");
        }
        free(h);
        imap_close(&im);
        return 0;
    }
    if (!strcmp(cmd, "read")) {
        const char *folder = "INBOX", *save = NULL;
        long uid = 0;
        int i;
        char *msg;
        size_t len;
        struct mc_view v;
        for (i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "-s") && i + 1 < argc) save = argv[++i];
            else if (!strcmp(argv[i], "-f") && i + 1 < argc) folder = argv[++i];
            else uid = atol(argv[i]);
        }
        if (!uid) { fprintf(stderr, "usage: rozmail read UID [-f FOLDER] [-s DIR]\n"); return 2; }
        if (cli_open(&im) < 0) return 1;
        find_folder(&im, folder, raw, sizeof(raw));
        if (imap_select(&im, raw) < 0 || imap_fetch_body(&im, uid, &msg, &len) < 0) {
            fprintf(stderr, "rozmail: %s\n", im.err);
            return 1;
        }
        imap_set_flag(&im, uid, "\\Seen", 1);
        imap_close(&im);
        mc_parse(msg, len, &v);
        printf("From:    %s\nTo:      %s\n", v.from, v.to);
        if (v.cc && *v.cc) printf("Cc:      %s\n", v.cc);
        printf("Date:    %s\nSubject: %s\n\n%s\n", v.date, v.subject, v.text);
        for (i = 0; i < v.nparts; i++) {
            printf("[attachment %d] %s (%s, ~%lu KB)\n", i + 1, v.parts[i].name, v.parts[i].type,
                   (unsigned long)(v.parts[i].size / 1024 + 1));
            if (save) {
                char path[800], safe[256], err[MC_ERR];
                mc_safe_name(v.parts[i].name, safe, sizeof(safe));
                snprintf(path, sizeof(path), "%s/%s", save, safe);
                if (mc_part_save(&v.parts[i], path, err) < 0) fprintf(stderr, "rozmail: %s\n", err);
                else printf("    saved %s\n", path);
            }
        }
        mc_view_free(&v);
        free(msg);
        return 0;
    }
    if (!strcmp(cmd, "send")) {
        struct mc_outmsg m;
        const char *att[33];
        int na = 0, i;
        char err[MC_ERR];
        struct mbuf body = { 0 };
        const char *bodyfile = NULL;
        memset(&m, 0, sizeof(m));
        for (i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "-t") && i + 1 < argc) m.to = argv[++i];
            else if (!strcmp(argv[i], "-c") && i + 1 < argc) m.cc = argv[++i];
            else if (!strcmp(argv[i], "-b") && i + 1 < argc) m.bcc = argv[++i];
            else if (!strcmp(argv[i], "-s") && i + 1 < argc) m.subject = argv[++i];
            else if (!strcmp(argv[i], "-a") && i + 1 < argc && na < 32) att[na++] = argv[++i];
            else if (!strcmp(argv[i], "-f") && i + 1 < argc) bodyfile = argv[++i];
            else { fprintf(stderr, "rozmail send: unknown '%s'\n", argv[i]); return 2; }
        }
        att[na] = NULL;
        if (!m.to) { fprintf(stderr, "usage: rozmail send -t TO [-c CC] [-b BCC] -s SUBJECT [-a FILE]... [-f BODYFILE] (else body from stdin)\n"); return 2; }
        if (need_account() < 0) return 1;
        {
            FILE *f = bodyfile ? fopen(bodyfile, "r") : stdin;
            char buf[4096];
            size_t r;
            if (!f) { fprintf(stderr, "rozmail: %s: %s\n", bodyfile, strerror(errno)); return 1; }
            if (!bodyfile && isatty(0)) fprintf(stderr, "Type the message, then Ctrl+D on an empty line:\n");
            while ((r = fread(buf, 1, sizeof(buf), f)) > 0) mb_add(&body, buf, r);
            if (bodyfile) fclose(f);
        }
        m.body = body.p ? body.p : "";
        m.attach = att;
        if (smtp_send(&g_acct, &m, err, NULL, NULL) < 0) { fprintf(stderr, "rozmail: %s\n", err); return 1; }
        printf("sent to %s\n", m.to);
        mb_free(&body);
        return 0;
    }
    fprintf(stderr,
            "rozmail %s - email for rozOS (IMAP/SMTP; Gmail with an App Password)\n"
            "  rozmail                      the window (Start > Network > Mail)\n"
            "  rozmail setup                account: name, address, App Password, servers\n"
            "  rozmail folders              the folders on the server\n"
            "  rozmail list [FOLDER] [-n N] the newest N messages (* = unread, [+] = attachment)\n"
            "  rozmail read UID [-f FOLDER] [-s DIR]   show one (and save its attachments in DIR)\n"
            "  rozmail send -t TO [-c CC] [-b BCC] -s SUBJECT [-a FILE]... [-f BODYFILE]\n"
            "  rozmail unread               unread in the Inbox (also updates the panel)\n"
            "See: help rozmail\n", VERSION);
    return strcmp(cmd, "help") && strcmp(cmd, "-h") && strcmp(cmd, "--help") ? 2 : 0;
}

/* ====================================================================== */
/*  প্যানেল (tray)                                                         */
/* ====================================================================== */
static int tray_running(void)
{
    FILE *f = fopen(PANEL_PID, "r");
    int pid = 0;
    if (!f) return 0;
    if (fscanf(f, "%d", &pid) != 1) pid = 0;
    fclose(f);
    if (!(pid > 0 && pid != (int)getpid() && kill(pid, 0) == 0)) return 0;
    {   /* ৩১গ: সত্যিই rozmail কিনা (বুটে pid নম্বর আবার ব্যবহার হয়) */
        static char buf[16384];
        long n = rozos_proc_list(buf, sizeof(buf) - 1);
        char *line;
        if (n <= 0) return 1;
        buf[n] = '\0';
        for (line = strtok(buf, "\n"); line; line = strtok(NULL, "\n"))
            if (atoi(line) == pid) return strstr(line, "rozmail") != NULL;
        return 0;
    }
}

static void start_tray(void)
{
    pid_t p;
    if (tray_running() || access(SELF_BIN, X_OK) != 0) return;
    p = fork();
    if (p == 0) {
        setsid();
        execl(SELF_BIN, SELF_BIN, "--tray", (char *)NULL);
        _exit(127);
    }
}

static long file_mtime(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 ? (long)st.st_mtime : 0;
}

static int tray_main(void)
{
    char acct_path[600], poke[64];
    long next = 0, seen_acct = -1, seen_poke = 0, started = (long)time(NULL);
    int shown = 0;
    FILE *f;
    if (tray_running()) return 0;
    mkdir(PANEL_DIR, 0777);
    f = fopen(PANEL_PID, "w");
    if (f) { fprintf(f, "%d\n", (int)getpid()); fclose(f); }
    signal(SIGPIPE, SIG_IGN);
    snprintf(acct_path, sizeof(acct_path), "%s/account", mc_config_dir());
    snprintf(poke, sizeof(poke), "%s/.rozmail-poke", PANEL_DIR);
    for (;;) {
        long now = (long)time(NULL), am = file_mtime(acct_path), pk = file_mtime(poke);
        if (access(SELF_BIN, F_OK) != 0) { unlink(PANEL_FILE); unlink(PANEL_PID); return 0; }
        if (am != seen_acct || pk != seen_poke) { seen_acct = am; seen_poke = pk; next = 0; }
        if (now >= next) {
            struct imap im;
            g_have_acct = mc_account_load(&g_acct);
            if (!g_have_acct || !g_acct.pass[0]) { unlink(PANEL_FILE); shown = 0; next = now + 60; }
            else {
                if (!shown) { write_panel(-1); shown = 1; }     /* ৩১গ: নেট আসার আগেই ✉ (সংখ্যা পরে) */
                if (imap_open(&im, &g_acct) == 0) {
                    int u = imap_unseen(&im, "INBOX");
                    imap_close(&im);
                    if (u >= 0) write_panel(u);
                    next = now + 5 * 60;
                } else next = now + (now - started < 180 ? 10 : 60);   /* বুটের পরে নেট দেরিতে আসে */
            }
        }
        sleep(5);
    }
}

/* ====================================================================== */
/*  জানালার সাধারণ জিনিস                                                    */
/* ====================================================================== */
static gfx_font *g_font, *g_small, *g_big, *g_mono;
static char g_status[300];

static uint32_t mix(uint32_t a, uint32_t b, int pct)
{
    int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
    int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
    return GFX_RGB(ar + (br - ar) * pct / 100, ag + (bg - ag) * pct / 100, ab + (bb - ab) * pct / 100);
}

/* ধাপ ৩১গ: Windows-এর মতো হালকা রং — তালিকা/ফোল্ডার হালকা ধূসর, পড়ার পাতা সাদা, লেখা কালো */
#define C_LIST     GFX_RGB(240, 240, 240)
#define C_FOLDERS  GFX_RGB(232, 232, 232)
#define C_HOVER    GFX_RGB(226, 230, 236)
#define C_SEL      GFX_RGB(204, 228, 255)
#define C_LINE     GFX_RGB(214, 214, 214)
#define C_TEXT     GFX_RGB(0, 0, 0)
#define C_TEXT2    GFX_RGB(70, 70, 70)
#define C_DIM      GFX_RGB(110, 110, 110)
#define C_ACCENT   GFX_RGB(0, 103, 192)
#define C_PAGE     GFX_RGB(255, 255, 255)
#define C_CHIP     GFX_RGB(236, 236, 236)

/* এক লাইনে না আঁটলে "…" দিয়ে কাটা */
static void fit_text(gfx_font *f, const char *s, int w, char *out, size_t size)
{
    size_t n;
    snprintf(out, size, "%s", s);
    if (gfx_text_width(f, out) <= w) return;
    n = strlen(out);
    while (n > 0) {
        n--;
        while (n > 0 && ((unsigned char)out[n] & 0xC0) == 0x80) n--;
        out[n] = '\0';
        if (n + 4 < size) {
            char tmp[1024];
            snprintf(tmp, sizeof(tmp), "%s\xE2\x80\xA6", out);
            if (gfx_text_width(f, tmp) <= w) { snprintf(out, size, "%s", tmp); return; }
        }
    }
}

/* লেখাকে পিক্সেল চওড়া দেখে লাইনে ভাঙা — লাইনের শুরু/মাপ (text-এর ভেতরে) */
struct wline { const char *p; int n; };

static int wrap_text(gfx_font *f, const char *text, int width, struct wline **out)
{
    struct wline *L = NULL;
    int cnt = 0, cap = 0;
    const char *p = text;
    char tmp[4096];
    while (1) {
        const char *nl = strchr(p, '\n');
        const char *end = nl ? nl : p + strlen(p);
        const char *s = p;
        do {
            const char *best = NULL, *q = s;
            int fits_all = 0;
            /* শব্দ ধরে ধরে যতদূর আঁটে */
            for (;;) {
                const char *we = q;
                size_t len;
                while (we < end && *we == ' ') we++;
                while (we < end && *we != ' ') we++;
                len = (size_t)(we - s);
                if (len >= sizeof(tmp)) len = sizeof(tmp) - 1;
                memcpy(tmp, s, len);
                tmp[len] = '\0';
                if (gfx_text_width(f, tmp) > width) break;
                best = we;
                if (we >= end) { fits_all = 1; break; }
                q = we;
            }
            if (!best) {                                 /* এক শব্দই চওড়া — অক্ষর ধরে কাটা */
                const char *c = s;
                best = s;
                while (c < end) {
                    const char *nx = c + 1;
                    size_t len;
                    while (nx < end && ((unsigned char)*nx & 0xC0) == 0x80) nx++;
                    len = (size_t)(nx - s);
                    if (len >= sizeof(tmp)) break;
                    memcpy(tmp, s, len);
                    tmp[len] = '\0';
                    if (gfx_text_width(f, tmp) > width && best > s) break;
                    best = nx;
                    c = nx;
                }
                if (best == s) best = end;
            }
            if (cnt == cap) {
                struct wline *nl2 = (struct wline *)realloc(L, sizeof(*L) * (size_t)(cap ? cap * 2 : 256));
                if (!nl2) { *out = L; return cnt; }
                L = nl2;
                cap = cap ? cap * 2 : 256;
            }
            L[cnt].p = s;
            L[cnt].n = (int)(best - s);
            cnt++;
            s = best;
            while (s < end && *s == ' ') s++;
            if (fits_all) break;
        } while (s < end);
        if (!nl) break;
        p = nl + 1;
    }
    *out = L;
    return cnt;
}

static void draw_wline(gfx_surface *S, gfx_font *f, int x, int y, const struct wline *l, uint32_t c)
{
    char tmp[4096];
    int n = l->n < (int)sizeof(tmp) - 1 ? l->n : (int)sizeof(tmp) - 1;
    memcpy(tmp, l->p, (size_t)n);
    tmp[n] = '\0';
    gfx_text(S, f, x, y, tmp, c);
}

/* ====================================================================== */
/*  নতুন মেইলের জানালা (rozmail --compose)                                 */
/* ====================================================================== */
#define BODY_MAX (512 * 1024)
static char c_to[1024], c_cc[1024], c_bcc[1024], c_subj[512], c_irt[512], c_refs[2048];
static char *c_body;
static char c_att[32][512];
static int c_natt;
static volatile int c_busy, c_done, c_ok;
static char c_err[MC_ERR];
static volatile size_t c_sent, c_total;

static void compose_load(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[4096];
    size_t bn = 0;
    int in_body = 0;
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        if (!in_body) {
            char *v;
            line[strcspn(line, "\r\n")] = '\0';
            if (!line[0]) { in_body = 1; continue; }
            v = strchr(line, ':');
            if (!v) continue;
            *v++ = '\0';
            while (*v == ' ') v++;
            if (!strcmp(line, "To")) snprintf(c_to, sizeof(c_to), "%s", v);
            else if (!strcmp(line, "Cc")) snprintf(c_cc, sizeof(c_cc), "%s", v);
            else if (!strcmp(line, "Subject")) snprintf(c_subj, sizeof(c_subj), "%s", v);
            else if (!strcmp(line, "In-Reply-To")) snprintf(c_irt, sizeof(c_irt), "%s", v);
            else if (!strcmp(line, "References")) snprintf(c_refs, sizeof(c_refs), "%s", v);
            else if (!strcmp(line, "Attach") && c_natt < 32) snprintf(c_att[c_natt++], sizeof(c_att[0]), "%s", v);
        } else {
            size_t k = strlen(line);
            if (bn + k + 1 < BODY_MAX) { memcpy(c_body + bn, line, k); bn += k; c_body[bn] = '\0'; }
        }
    }
    fclose(f);
    if (!strncmp(path, "/tmp/rozmail-", 13)) unlink(path);       /* Reply/Forward-এর অস্থায়ী ফাইল */
}

static void send_progress(void *ctx, size_t done, size_t total) { (void)ctx; c_sent = done; c_total = total; }

static void *send_thread(void *arg)
{
    struct mc_outmsg m;
    const char *att[33];
    int i;
    (void)arg;
    memset(&m, 0, sizeof(m));
    for (i = 0; i < c_natt; i++) att[i] = c_att[i];
    att[c_natt] = NULL;
    m.to = c_to; m.cc = c_cc; m.bcc = c_bcc; m.subject = c_subj; m.body = c_body;
    m.in_reply_to = c_irt; m.references = c_refs; m.attach = att;
    c_ok = smtp_send(&g_acct, &m, c_err, send_progress, NULL) == 0;
    c_done = 1;
    return NULL;
}

static int compose_main(const char *draft)
{
    ui_ctx U, *u = &U;
    int W = 760, H = 600, show_bcc = 0, att_sel = -1, att_top = 0, first_frame = 1;
    long busy_since = 0;
    pthread_t th;
    c_body = (char *)calloc(1, BODY_MAX);
    if (!c_body) return 1;
    if (draft) compose_load(draft);
    if (c_bcc[0]) show_bcc = 1;
    if (gfx_init_window("New message - rozmail", W, H) < 0) { fprintf(stderr, "rozmail: needs the desktop\n"); return 1; }
    ui_init(u);
    ui_ask_before_close(u, 1);
    g_font = gfx_font_system(0, 15);
    g_mono = gfx_font_system(1, 14);
    if (c_subj[0]) gfx_set_title(c_subj);
    while (ui_run(u)) {
        const struct ui_theme *T = ui_theme_get();
        gfx_surface *S = u->s;
        int y = 10, lx = 12, fx = 90, fw = u->w - fx - 12, i, send = 0;
        gfx_clear(S, T->window_bg);
        u->tick_ms = c_busy ? 200 : 0;
        if (c_busy && c_done) {
            c_busy = 0;
            if (c_ok) {
                ui_msgbox("rozmail", "Sent.", UI_MB_OK | UI_MB_INFO);
                ui_quit(u);
                continue;
            }
            ui_msgbox("rozmail - not sent", c_err, UI_MB_OK | UI_MB_ERROR);
        }
        if (u->closing) {
            u->closing = 0;
            if (c_busy) ui_msgbox("rozmail", "Still sending - please wait.", UI_MB_OK | UI_MB_INFO);
            else if (!c_body[0] && !c_subj[0] && !c_natt) ui_quit(u);
            else if (ui_msgbox("rozmail", "Discard this message?", UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) ui_quit(u);
            continue;
        }
        if (!g_have_acct) {
            gfx_text(S, g_font, 20, 20, "No email account yet. Open Mail (rozmail) and set it up first.", T->text);
            if (ui_do_button(u, 20, 50, 100, 28, "Close")) ui_quit(u);
            continue;
        }
        {
            char from[400];
            snprintf(from, sizeof(from), "From:  %s <%s>", g_acct.name, g_acct.email);
            gfx_text(S, g_font, lx, y + 4, from, T->text_dim);
        }
        y += 28;
        gfx_text(S, g_font, lx, y + 4, "To", T->text);
        ui_do_textbox(u, fx, y, fw, c_to, sizeof(c_to));
        y += 30;
        gfx_text(S, g_font, lx, y + 4, "Cc", T->text);
        ui_do_textbox(u, fx, y, fw - (show_bcc ? 0 : 60), c_cc, sizeof(c_cc));
        if (!show_bcc && ui_do_button(u, u->w - 66, y, 54, 24, "Bcc")) show_bcc = 1;
        y += 30;
        if (show_bcc) {
            gfx_text(S, g_font, lx, y + 4, "Bcc", T->text);
            ui_do_textbox(u, fx, y, fw, c_bcc, sizeof(c_bcc));
            y += 30;
        }
        gfx_text(S, g_font, lx, y + 4, "Subject", T->text);
        if (ui_do_textbox(u, fx, y, fw, c_subj, sizeof(c_subj)) == 1) gfx_set_title(c_subj[0] ? c_subj : "New message - rozmail");
        y += 34;
        {
            int ah = c_natt ? 70 : 0;
            int bh = u->h - y - 46 - ah;
            if (bh < 80) bh = 80;
            int to_body = first_frame && c_to[0];
            if (to_body) ui_focus_next(u);                     /* Reply/Forward: সরাসরি লেখায় */
            first_frame = 0;
            if (ui_do_textarea(u, lx, y, u->w - 2 * lx, bh, c_body, BODY_MAX) == 2) send = 1;
            if (to_body) u->tb_cur = 0;                        /* কার্সর উদ্ধৃতির ওপরে */
            y += bh + 6;
            if (c_natt) {
                static char names[32][300];
                const char *items[32];
                for (i = 0; i < c_natt; i++) {
                    struct stat st;
                    const char *b = strrchr(c_att[i], '/');
                    long kb = stat(c_att[i], &st) == 0 ? (long)(st.st_size / 1024 + 1) : 0;
                    snprintf(names[i], sizeof(names[i]), "%s  (%ld KB)", b ? b + 1 : c_att[i], kb);
                    items[i] = names[i];
                }
                ui_do_list(u, lx, y, u->w - 2 * lx - 100, ah - 6, items, c_natt, &att_sel, &att_top);
                if (ui_do_button(u, u->w - lx - 92, y, 92, 26, "Remove") && att_sel >= 0 && att_sel < c_natt) {
                    memmove(c_att[att_sel], c_att[att_sel + 1], sizeof(c_att[0]) * (size_t)(c_natt - att_sel - 1));
                    c_natt--;
                    if (att_sel >= c_natt) att_sel = c_natt - 1;
                }
                y += ah;
            }
        }
        if (c_busy) {
            char s[120];
            long secs = (gfx_ticks_ms() - busy_since) / 1000;
            if (c_total) snprintf(s, sizeof(s), "Sending... %lu%%  (%ld s)", (unsigned long)(c_sent * 100 / c_total), secs);
            else snprintf(s, sizeof(s), "Connecting to %s ...  (%ld s)", g_acct.smtp_host, secs);
            gfx_text(S, g_font, lx, y + 8, s, T->accent);
        } else {
            if (ui_do_button(u, lx, y + 2, 90, 30, "Send") || send || (u->key == '\n' && (u->mods & GFX_MOD_CTRL))) {
                if (!c_to[0] && !c_cc[0] && !c_bcc[0]) ui_msgbox("rozmail", "Write at least one address in To.", UI_MB_OK | UI_MB_WARN);
                else if (!c_subj[0] && ui_msgbox("rozmail", "Send without a subject?", UI_MB_YESNO | UI_MB_QUESTION) != UI_YES) ;
                else {
                    c_busy = 1; c_done = 0; c_sent = c_total = 0;
                    busy_since = gfx_ticks_ms();
                    if (pthread_create(&th, NULL, send_thread, NULL) != 0) { c_busy = 0; ui_msgbox("rozmail", "Could not start sending.", UI_MB_OK | UI_MB_ERROR); }
                    else pthread_detach(th);
                }
            }
            if (ui_do_button(u, lx + 100, y + 2, 110, 30, "Attach file...") || (u->key == 15 /* Ctrl+O */)) {
                char path[512];
                snprintf(path, sizeof(path), "%s/", home());
                if (c_natt < 32 && ui_filedlg("Attach a file", path, sizeof(path), 0)) snprintf(c_att[c_natt++], sizeof(c_att[0]), "%s", path);
            }
            gfx_text(S, g_small ? g_small : g_font, lx + 224, y + 10, "Ctrl+Enter = send   Ctrl+Space = Bangla", T->text_dim);
        }
    }
    gfx_quit();
    return 0;
}

/* ====================================================================== */
/*  মূল জানালা: কাজের থ্রেড                                                 */
/* ====================================================================== */
enum { J_NONE, J_START, J_SELECT, J_MORE, J_BODY, J_DELETE, J_SEEN, J_SEARCH, J_SETUP, J_UNSEEN, J_PART, J_FULL };

struct job {
    int type;
    char folder[256];            /* raw */
    char dest[256];              /* J_DELETE: Trash-এর raw (খালি = একেবারে মোছা) */
    long uid, seq_hi;
    int flag;
    char text[256];
    struct mc_account acct;      /* J_SETUP */
    char *set;                   /* ৩১গ: J_DELETE/J_SEEN কয়েকটা — "12,15,20" (malloc; থ্রেড ছাড়ে) */
    char section[32];            /* J_PART: কোন অংশ */
    int part, action;            /* J_PART: g_view.parts-এর নম্বর, শেষে কী করা (১ খোলা, ২ Downloads, ৩ Save as, ৪ সব) */
};
struct result {
    int type, ok;
    char err[MC_ERR];
    struct mc_folder *folders; int nfolders;
    struct mc_header *hdrs; int nhdrs;
    long exists, uidvalidity;
    char *msg; size_t msglen; long uid;
    int unseen;
    char folder[256];
    struct mc_view view;         /* ৩১গ: বড় মেইল — থ্রেডেই বানানো (has_view) */
    int has_view;
    char *set;                   /* J_DELETE/J_SEEN কয়েকটা */
    int part, action;
};

static struct imap g_im;
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_busy;
static struct result *g_res;      /* থ্রেড শেষ হলে (g_mx-এর ভেতরে) */
static long g_busy_since;
static char g_busy_what[160];
static volatile size_t g_pdone, g_ptotal;     /* ৩১গ: বড় অংশ নামানোর অগ্রগতি */

static void job_progress(size_t done, size_t total) { g_pdone = done; g_ptotal = total; }

static int net_error(const char *e)
{
    return !g_im.s || strstr(e, "closed") || strstr(e, "lost") || strstr(e, "TLS") || strstr(e, "timed") ||
           strstr(e, "not connected") || strstr(e, "reset");
}

static void eml_path(const char *folder, long uidvalidity, long uid, char *out, size_t size)
{
    char dir[600];
    cache_folder(folder, dir, sizeof(dir));
    snprintf(out, size, "%s/%ld-%ld.eml", dir, uidvalidity, uid);
}

static int read_whole(const char *path, char **data, size_t *len)
{
    FILE *f = fopen(path, "rb");
    struct mbuf b = { 0 };
    char buf[65536];
    size_t r;
    if (!f) return -1;
    while ((r = fread(buf, 1, sizeof(buf), f)) > 0) mb_add(&b, buf, r);
    fclose(f);
    *len = b.n;
    *data = mb_take(&b);
    return 0;
}

static int run_job(struct job *j, struct result *r)
{
    struct imap *im = &g_im;
    if (j->type == J_SETUP) {
        struct imap t;
        if (imap_open(&t, &j->acct) < 0) { snprintf(r->err, sizeof(r->err), "IMAP: %s", t.err); return -1; }
        imap_close(&t);
        if (smtp_check(&j->acct, r->err) < 0) {
            char e[MC_ERR];
            snprintf(e, sizeof(e), "SMTP: %s", r->err);
            snprintf(r->err, sizeof(r->err), "%s", e);
            return -1;
        }
        if (mc_account_save(&j->acct, r->err) < 0) return -1;
        return 0;
    }
    if (!im->s && imap_open(im, &g_acct) < 0) { snprintf(r->err, sizeof(r->err), "%s", im->err); return -1; }
    switch (j->type) {
    case J_START:
        if (imap_list(im, &r->folders, &r->nfolders) < 0) break;
        /* fall through */
    case J_SELECT:
        if (imap_select(im, j->folder) < 0) break;
        r->exists = im->exists;
        r->uidvalidity = im->uidvalidity;
        if (imap_headers(im, 0, PAGE, &r->hdrs, &r->nhdrs) < 0) break;
        r->unseen = imap_unseen(im, "INBOX");
        return 0;
    case J_MORE:
        if (strcmp(im->selected, j->folder) && imap_select(im, j->folder) < 0) break;
        if (imap_headers(im, j->seq_hi, PAGE, &r->hdrs, &r->nhdrs) < 0) break;
        return 0;
    case J_SEARCH: {
        long *uids = NULL;
        int n = 0;
        if (strcmp(im->selected, j->folder) && imap_select(im, j->folder) < 0) break;
        if (imap_search(im, j->text, &uids, &n) < 0) break;
        if (n > PAGE) n = PAGE;
        if (imap_headers_uids(im, uids, n, &r->hdrs, &r->nhdrs) < 0) { free(uids); break; }
        free(uids);
        return 0;
    }
    case J_BODY:
    case J_FULL: {               /* ৩১গ: J_FULL = সবসময় পুরো মেইল (Forward-এ অ্যাটাচমেন্টসহ) */
        char path[800];
        if (strcmp(im->selected, j->folder) && imap_select(im, j->folder) < 0) break;
        eml_path(j->folder, im->uidvalidity, j->uid, path, sizeof(path));
        if (read_whole(path, &r->msg, &r->msglen) < 0) {
            /* ৩১গ: বড় মেইলে আগে গঠন + লেখা — অ্যাটাচমেন্ট পরে (J_PART) */
            if (j->type == J_BODY) {
                struct mc_bpart *bp = NULL;
                int nb = 0, i, *want;
                long size = 0;
                char *hdr = NULL;
                size_t hl = 0;
                if (imap_structure(im, j->uid, &bp, &nb, &size, &hdr, &hl) == 0 && size > BIG_MAIL && nb > 0) {
                    char **texts = (char **)calloc((size_t)nb, sizeof(char *));
                    size_t *tl = (size_t *)calloc((size_t)nb, sizeof(size_t));
                    want = (int *)calloc((size_t)nb, sizeof(int));
                    if (texts && tl && want) {
                        mc_pick_text_parts(bp, nb, want);
                        for (i = 0; i < nb; i++)
                            if (want[i]) imap_fetch_section(im, j->uid, bp[i].section, &texts[i], &tl[i]);
                        mc_view_from_structure(&r->view, hdr, hl, bp, nb, texts, tl);
                        r->has_view = 1;
                        for (i = 0; i < nb; i++) free(texts[i]);
                    }
                    free(texts); free(tl); free(want); free(bp); free(hdr);
                    if (r->has_view) {
                        if (j->flag) imap_set_flag(im, j->uid, "\\Seen", 1);
                        r->uid = j->uid;
                        r->unseen = imap_unseen(im, "INBOX");
                        return 0;
                    }
                } else { free(bp); free(hdr); }
            }
            if (imap_fetch_body(im, j->uid, &r->msg, &r->msglen) < 0) break;
            {
                char dir[600];
                FILE *f;
                cache_folder(j->folder, dir, sizeof(dir));
                mkdir_p(dir);
                if ((f = fopen(path, "wb")) != NULL) { fwrite(r->msg, 1, r->msglen, f); fclose(f); }
            }
        }
        if (j->flag) imap_set_flag(im, j->uid, "\\Seen", 1);         /* না-পড়া ছিল */
        r->uid = j->uid;
        r->unseen = imap_unseen(im, "INBOX");
        return 0;
    }
    case J_DELETE: {
        char one[24];
        const char *set = j->set ? j->set : one;
        snprintf(one, sizeof one, "%ld", j->uid);
        if (strcmp(im->selected, j->folder) && imap_select(im, j->folder) < 0) break;
        if (j->dest[0]) { if (imap_move_set(im, set, j->dest) < 0) break; }
        else if (imap_delete_set(im, set) < 0) break;
        r->uid = j->uid;
        r->set = strdup(set);
        r->unseen = imap_unseen(im, "INBOX");
        return 0;
    }
    case J_SEEN: {
        char one[24];
        const char *set = j->set ? j->set : one;
        snprintf(one, sizeof one, "%ld", j->uid);
        if (strcmp(im->selected, j->folder) && imap_select(im, j->folder) < 0) break;
        if (imap_set_flag_set(im, set, "\\Seen", j->flag) < 0) break;
        r->uid = j->uid;
        r->set = strdup(set);
        r->unseen = imap_unseen(im, "INBOX");
        return 0;
    }
    case J_PART:                 /* ৩১গ: বড় মেইলের একটা অ্যাটাচমেন্ট */
        if (strcmp(im->selected, j->folder) && imap_select(im, j->folder) < 0) break;
        if (imap_fetch_section(im, j->uid, j->section, &r->msg, &r->msglen) < 0) break;
        r->uid = j->uid;
        return 0;
    }
    snprintf(r->err, sizeof(r->err), "%s", im->err);
    return -1;
}

static void *job_thread(void *arg)
{
    struct job *j = (struct job *)arg;
    struct result *r = (struct result *)calloc(1, sizeof(*r));
    g_pdone = g_ptotal = 0;
    mc_progress = job_progress;
    if (r) {
        r->part = j->part;
        r->action = j->action;
        r->type = j->type;
        r->unseen = -1;
        snprintf(r->folder, sizeof(r->folder), "%s", j->folder);
        r->ok = run_job(j, r) == 0;
        if (!r->ok && j->type != J_SETUP && net_error(r->err)) {
            /* সংযোগ পড়ে গেছে (Gmail অলস সংযোগ কাটে) — নতুন করে একবার */
            struct result keep = *r;
            if (g_im.s) { rozhttp_sock_close(g_im.s); g_im.s = NULL; }
            memset(r, 0, sizeof(*r));
            r->type = j->type;
            r->part = j->part;
            r->action = j->action;
            r->unseen = -1;
            snprintf(r->folder, sizeof(r->folder), "%s", j->folder);
            g_im.selected[0] = '\0';
            r->ok = run_job(j, r) == 0;
            if (!r->ok && !r->err[0]) snprintf(r->err, sizeof(r->err), "%s", keep.err);
        }
    }
    free(j->set);
    free(j);
    pthread_mutex_lock(&g_mx);
    g_res = r;
    pthread_mutex_unlock(&g_mx);
    return NULL;
}

static int start_job(struct job *src, const char *what)
{
    pthread_t th;
    struct job *j;
    if (g_busy) { free(src->set); src->set = NULL; return -1; }
    j = (struct job *)malloc(sizeof(*j));
    if (!j) { free(src->set); src->set = NULL; return -1; }
    *j = *src;
    src->set = NULL;                             /* থ্রেড এখন মালিক */
    g_busy = 1;
    g_busy_since = gfx_ticks_ms();
    snprintf(g_busy_what, sizeof(g_busy_what), "%s", what);
    if (pthread_create(&th, NULL, job_thread, j) != 0) { g_busy = 0; free(j->set); free(j); return -1; }
    pthread_detach(th);
    return 0;
}

/* ====================================================================== */
/*  মূল জানালা: অবস্থা                                                      */
/* ====================================================================== */
static struct mc_folder *g_folders;
static int g_nfolders, g_fsel = -1, g_ftop;
static char g_folder[256] = "INBOX";
static struct mc_header *g_hdrs;
static int g_nhdrs, g_hsel = -1, g_htop;
static long g_exists, g_uidvalidity;
static int g_searching;
static char g_search[256];

static char *g_msg;                /* খোলা মেইল (কাঁচা) */
static size_t g_msglen;
static struct mc_view g_view;
static long g_view_uid;
static struct wline *g_lines;
static int g_nlines, g_ltop, g_wrap_w;
static long g_sa = -1, g_sb = -1;                 /* ধাপ ৩৩ঙ: বাছাই করা লেখা (g_view.text-এর বাইট) */
static int g_selecting;

static int g_want_open;            /* বাছাই বদলেছে, কাজ চলছিল — শেষ হলে খোলা */
static int g_setup = 0;            /* 1 = সেটআপের পাতা দেখানো */
static struct mc_account g_form;
static int g_unseen = -1;

static const char *role_of(const char *raw)
{
    int i;
    for (i = 0; i < g_nfolders; i++) if (!strcmp(g_folders[i].raw, raw)) return g_folders[i].role;
    return "";
}

static const char *folder_by_role(const char *role)
{
    int i;
    for (i = 0; i < g_nfolders; i++) if (!strcmp(g_folders[i].role, role)) return g_folders[i].raw;
    return NULL;
}

/* হেডারের তালিকা ফাইলে (পরেরবার নেট আসার আগেই দেখানো) */
static void index_save(void)
{
    char dir[600], path[700];
    FILE *f;
    int i;
    if (g_searching) return;
    cache_folder(g_folder, dir, sizeof(dir));
    mkdir_p(dir);
    snprintf(path, sizeof(path), "%s/index.txt", dir);
    f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "rozmail-index 1 %ld %ld\n", g_uidvalidity, g_exists);
    for (i = 0; i < g_nhdrs; i++) {
        const struct mc_header *h = &g_hdrs[i];
        char fr[200], sj[300], *c;
        snprintf(fr, sizeof(fr), "%s", h->from);
        snprintf(sj, sizeof(sj), "%s", h->subject);
        for (c = fr; *c; c++) if (*c == '\t' || *c == '\n') *c = ' ';
        for (c = sj; *c; c++) if (*c == '\t' || *c == '\n') *c = ' ';
        fprintf(f, "%ld\t%ld\t%ld\t%ld\t%d%d%d%d\t%s\t%s\n", h->uid, h->seq, h->date, h->size,
                h->seen, h->flagged, h->answered, h->attach, fr, sj);
    }
    fclose(f);
}

static void index_load(void)
{
    char dir[600], path[700], line[1200];
    FILE *f;
    cache_folder(g_folder, dir, sizeof(dir));
    snprintf(path, sizeof(path), "%s/index.txt", dir);
    f = fopen(path, "r");
    if (!f) return;
    if (!fgets(line, sizeof(line), f) || strncmp(line, "rozmail-index 1 ", 16)) { fclose(f); return; }
    sscanf(line + 16, "%ld %ld", &g_uidvalidity, &g_exists);
    while (fgets(line, sizeof(line), f)) {
        struct mc_header h, *nh;
        char *t[7], *p = line;
        int k = 0;
        line[strcspn(line, "\n")] = '\0';
        while (k < 7) { t[k++] = p; p = strchr(p, '\t'); if (!p) break; *p++ = '\0'; }
        if (k < 7) continue;
        memset(&h, 0, sizeof(h));
        h.uid = atol(t[0]); h.seq = atol(t[1]); h.date = atol(t[2]); h.size = atol(t[3]);
        if (strlen(t[4]) >= 4) { h.seen = t[4][0] == '1'; h.flagged = t[4][1] == '1'; h.answered = t[4][2] == '1'; h.attach = t[4][3] == '1'; }
        snprintf(h.from, sizeof(h.from), "%s", t[5]);
        snprintf(h.subject, sizeof(h.subject), "%s", t[6]);
        nh = (struct mc_header *)realloc(g_hdrs, sizeof(*nh) * (size_t)(g_nhdrs + 1));
        if (!nh) break;
        g_hdrs = nh;
        g_hdrs[g_nhdrs++] = h;
    }
    fclose(f);
}

static void view_clear(void)
{
    int i;
    for (i = 0; i < g_view.nparts; i++)                  /* ৩১গ: পরে নামানো অ্যাটাচমেন্ট */
        if (g_view.parts[i].lazy == 2) free((void *)g_view.parts[i].data);
    mc_view_free(&g_view);
    free(g_msg); g_msg = NULL; g_msglen = 0;
    free(g_lines); g_lines = NULL; g_nlines = 0; g_ltop = 0; g_wrap_w = 0;
    g_sa = g_sb = -1; g_selecting = 0;               /* ধাপ ৩৩ঙ */
    g_view_uid = 0;
}

static void open_folder(const char *raw, const char *display)
{
    struct job j;
    char what[300];
    if (g_busy) return;
    snprintf(g_folder, sizeof(g_folder), "%s", raw);
    free(g_hdrs); g_hdrs = NULL; g_nhdrs = 0; g_hsel = -1; g_htop = 0;
    g_searching = 0;
    view_clear();
    index_load();
    memset(&j, 0, sizeof(j));
    j.type = J_SELECT;
    snprintf(j.folder, sizeof(j.folder), "%s", raw);
    snprintf(what, sizeof(what), "Opening %s", display ? display : raw);
    start_job(&j, what);
}

static void refresh(void)
{
    struct job j;
    if (g_busy || !g_have_acct) return;
    memset(&j, 0, sizeof(j));
    j.type = g_nfolders ? J_SELECT : J_START;
    snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
    start_job(&j, g_nfolders ? "Checking for new mail" : "Connecting");
}

static void open_message(int i)
{
    struct job j;
    if (i < 0 || i >= g_nhdrs) return;
    if (g_view_uid == g_hdrs[i].uid) return;
    if (g_busy) { g_want_open = 1; return; }
    g_want_open = 0;
    memset(&j, 0, sizeof(j));
    j.type = J_BODY;
    j.uid = g_hdrs[i].uid;
    j.flag = !g_hdrs[i].seen;
    snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
    start_job(&j, "Loading the message");
}

static void compose(int kind);
static void attachment_do(int i, int c);

/* ৩১গ: uid কি "12,15,20" সেটে আছে */
static int uid_in_set(long uid, const char *set)
{
    const char *p = set;
    if (!set) return 0;
    while (*p) {
        if (atol(p) == uid) return 1;
        p = strchr(p, ',');
        if (!p) break;
        p++;
    }
    return 0;
}

/* ৩১গ: বাছাই করা মেইলগুলোর uid সেট (কোনোটা marked না থাকলে g_hsel) — malloc, NULL = কিছু নেই */
static char *marked_set(int *count)
{
    struct mbuf b = { 0 };
    int i, n = 0;
    for (i = 0; i < g_nhdrs; i++)
        if (g_hdrs[i].marked) { mb_printf(&b, "%s%ld", n ? "," : "", g_hdrs[i].uid); n++; }
    if (!n && g_hsel >= 0 && g_hsel < g_nhdrs) { mb_printf(&b, "%ld", g_hdrs[g_hsel].uid); n = 1; }
    if (count) *count = n;
    if (!n) { mb_free(&b); return NULL; }
    return mb_take(&b);
}

static void apply_result(struct result *r)
{
    char d[40];
    g_busy = 0;
    if (!r) { snprintf(g_status, sizeof(g_status), "Out of memory."); return; }
    if (r->unseen >= 0) { g_unseen = r->unseen; write_panel(g_unseen); }
    if (!r->ok) {
        snprintf(g_status, sizeof(g_status), "%s", r->err);
        if (r->type == J_SETUP) ui_msgbox("rozmail - setup", r->err, UI_MB_OK | UI_MB_ERROR);
    } else switch (r->type) {
    case J_SETUP:
        g_have_acct = mc_account_load(&g_acct);
        g_setup = 0;
        free(g_folders); g_folders = NULL; g_nfolders = 0;
        if (g_im.s) { rozhttp_sock_close(g_im.s); g_im.s = NULL; }
        snprintf(g_status, sizeof(g_status), "Account saved.");
        {
            FILE *f = fopen(PANEL_DIR "/.rozmail-poke", "w");     /* tray-কে জানানো */
            if (f) fclose(f);
        }
        start_tray();
        refresh();
        break;
    case J_START:
        free(g_folders);
        g_folders = r->folders; g_nfolders = r->nfolders; r->folders = NULL;
        {
            int i;
            for (i = 0; i < g_nfolders; i++) if (!strcmp(g_folders[i].raw, g_folder)) g_fsel = i;
        }
        /* fall through */
    case J_SELECT: {
        long keep = g_hsel >= 0 && g_hsel < g_nhdrs ? g_hdrs[g_hsel].uid : 0;
        int i;
        if (strcmp(r->folder, g_folder)) break;               /* এর মধ্যে অন্য ফোল্ডারে গেছে */
        free(g_hdrs);
        g_hdrs = r->hdrs; g_nhdrs = r->nhdrs; r->hdrs = NULL;
        g_exists = r->exists; g_uidvalidity = r->uidvalidity;
        g_searching = 0;
        g_hsel = -1;
        for (i = 0; i < g_nhdrs; i++) if (g_hdrs[i].uid == keep) g_hsel = i;
        index_save();
        {
            time_t now = time(NULL);
            mc_format_date((long)now, d, sizeof(d), 0);
        }
        snprintf(g_status, sizeof(g_status), "%ld messages - updated %s", g_exists, d);
        break;
    }
    case J_MORE: {
        struct mc_header *nh;
        if (strcmp(r->folder, g_folder) || !r->nhdrs) break;
        nh = (struct mc_header *)realloc(g_hdrs, sizeof(*nh) * (size_t)(g_nhdrs + r->nhdrs));
        if (!nh) break;
        g_hdrs = nh;
        memcpy(g_hdrs + g_nhdrs, r->hdrs, sizeof(*nh) * (size_t)r->nhdrs);
        g_nhdrs += r->nhdrs;
        snprintf(g_status, sizeof(g_status), "Showing %d of %ld", g_nhdrs, g_exists);
        break;
    }
    case J_SEARCH:
        free(g_hdrs);
        g_hdrs = r->hdrs; g_nhdrs = r->nhdrs; r->hdrs = NULL;
        g_hsel = -1; g_htop = 0;
        g_searching = 1;
        snprintf(g_status, sizeof(g_status), "%d found for \"%s\" (Esc = back)", g_nhdrs, g_search);
        break;
    case J_BODY:
    case J_FULL: {
        int i;
        view_clear();
        if (r->has_view) {                                     /* ৩১গ: বড় মেইল — লেখা আছে, অ্যাটাচমেন্ট পরে */
            g_view = r->view;
            memset(&r->view, 0, sizeof(r->view));
        } else {
            g_msg = r->msg; g_msglen = r->msglen; r->msg = NULL;
            mc_parse(g_msg, g_msglen, &g_view);
        }
        g_view_uid = r->uid;
        for (i = 0; i < g_nhdrs; i++)
            if (g_hdrs[i].uid == r->uid) {
                g_hdrs[i].seen = 1;
                if (!g_view.date || !g_view.date[0]) {          /* Date হেডার নেই — সার্ভারের তারিখ */
                    char d[60];
                    mc_format_date(g_hdrs[i].date, d, sizeof(d), 1);
                    free(g_view.date);
                    g_view.date = strdup(d);
                }
            }
        g_status[0] = '\0';
        if (r->type == J_FULL) compose(3);                    /* Forward-এর জন্য পুরোটা আনা হয়েছিল */
        break;
    }
    case J_PART:                                             /* ৩১গ: নামানো অ্যাটাচমেন্ট — তারপর যা চাওয়া হয়েছিল */
        if (r->uid == g_view_uid && r->part >= 0 && r->part < g_view.nparts && g_view.parts[r->part].lazy == 1) {
            struct mc_part *pp = &g_view.parts[r->part];
            pp->data = r->msg; pp->len = r->msglen; pp->lazy = 2; r->msg = NULL;
            g_status[0] = '\0';
            attachment_do(r->part, r->action);
        }
        break;
    case J_DELETE: {
        int i, n = 0;
        for (i = 0; i < g_nhdrs; i++)
            if (uid_in_set(g_hdrs[i].uid, r->set)) {
                if (g_view_uid == g_hdrs[i].uid) view_clear();
                memmove(g_hdrs + i, g_hdrs + i + 1, sizeof(*g_hdrs) * (size_t)(g_nhdrs - i - 1));
                g_nhdrs--;
                if (g_exists > 0) g_exists--;
                if (i < g_hsel || (i == g_hsel && g_hsel > 0 && g_hsel >= g_nhdrs)) g_hsel--;
                i--;
                n++;
            }
        if (g_hsel >= g_nhdrs) g_hsel = g_nhdrs - 1;
        if (g_hsel >= 0) g_hdrs[g_hsel].marked = 1;
        snprintf(g_status, sizeof(g_status), n > 1 ? "Deleted %d messages." : "Deleted.", n);
        if (g_hsel >= 0) open_message(g_hsel);
        break;
    }
    case J_SEEN: {
        int i;
        for (i = 0; i < g_nhdrs; i++) if (uid_in_set(g_hdrs[i].uid, r->set)) g_hdrs[i].seen = r->action;
        break;
    }
    }
    mc_view_free(&r->view);
    free(r->folders); free(r->hdrs); free(r->msg); free(r->set);
    free(r);
}

/* ---------- Reply / Forward: আগে থেকে ভরা খসড়া → আলাদা জানালা ---------- */
static void add_unique(struct mbuf *b, const char *list, const char *skip_a, const char *skip_b)
{
    const char *p = list;
    while (p && *p) {
        const char *c = p;
        int q = 0;
        char one[512], e[300];
        size_t n;
        while (*c && (q || *c != ',')) { if (*c == '"') q = !q; c++; }
        n = (size_t)(c - p);
        if (n >= sizeof(one)) n = sizeof(one) - 1;
        memcpy(one, p, n);
        one[n] = '\0';
        mc_addr_email(one, e, sizeof(e));
        if (e[0] && strcasecmp(e, skip_a) && (!skip_b || strcasecmp(e, skip_b)) && !(b->p && strstr(b->p, e))) {
            char *s = one;
            while (*s == ' ') s++;
            if (b->n) mb_str(b, ", ");
            mb_str(b, s);
        }
        p = *c ? c + 1 : c;
    }
}

static void quote_body(FILE *f, const char *text)
{
    const char *p = text;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        fprintf(f, "> %.*s\n", (int)n, p);
        p = nl ? nl + 1 : p + n;
    }
}

static void compose(int kind)     /* 0 = নতুন, 1 = Reply, 2 = Reply all, 3 = Forward */
{
    char path[128];
    const char *argv[4];
    FILE *f;
    static int seq;
    if (kind && !g_view_uid) { snprintf(g_status, sizeof(g_status), "Open a message first."); return; }
    if (kind == 3) {                                         /* ৩১গ: অ্যাটাচমেন্ট এখনো নামেনি — আগে পুরোটা */
        int i, lazy = 0;
        for (i = 0; i < g_view.nparts; i++) if (g_view.parts[i].lazy == 1) lazy = 1;
        if (lazy) {
            struct job j;
            if (g_busy) return;
            memset(&j, 0, sizeof(j));
            j.type = J_FULL;
            j.uid = g_view_uid;
            snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
            start_job(&j, "Downloading the attachments");
            return;
        }
    }
    argv[0] = SELF_BIN; argv[1] = "--compose"; argv[2] = NULL; argv[3] = NULL;
    if (kind) {
        const char *subj = g_view.subject ? g_view.subject : "";
        char from_email[300];
        snprintf(path, sizeof(path), "/tmp/rozmail-draft-%d-%d.txt", (int)getpid(), ++seq);
        f = fopen(path, "w");
        if (!f) return;
        mc_addr_email(g_view.from ? g_view.from : "", from_email, sizeof(from_email));
        if (kind == 1 || kind == 2) {
            struct mbuf to = { 0 }, cc = { 0 };
            mb_str(&to, g_view.reply_to && *g_view.reply_to ? g_view.reply_to : (g_view.from ? g_view.from : ""));
            if (kind == 2) {
                add_unique(&cc, g_view.to, g_acct.email, from_email);
                add_unique(&cc, g_view.cc, g_acct.email, from_email);
            }
            fprintf(f, "To: %s\n", to.p ? to.p : "");
            if (cc.p) fprintf(f, "Cc: %s\n", cc.p);
            fprintf(f, "Subject: %s%s\n", strncasecmp(subj, "Re:", 3) ? "Re: " : "", subj);
            if (g_view.msgid && *g_view.msgid) {
                fprintf(f, "In-Reply-To: %s\n", g_view.msgid);
                fprintf(f, "References: %s%s%s\n", g_view.references ? g_view.references : "",
                        g_view.references && *g_view.references ? " " : "", g_view.msgid);
            }
            fprintf(f, "\n\n\nOn %s, %s wrote:\n", g_view.date ? g_view.date : "", g_view.from ? g_view.from : "");
            quote_body(f, g_view.text);
            mb_free(&to);
            mb_free(&cc);
        } else {
            int i;
            char dir[100];
            fprintf(f, "Subject: %s%s\n", strncasecmp(subj, "Fwd:", 4) ? "Fwd: " : "", subj);
            snprintf(dir, sizeof(dir), "/tmp/rozmail-fwd-%d-%d", (int)getpid(), seq);
            if (g_view.nparts) mkdir_p(dir);
            for (i = 0; i < g_view.nparts; i++) {
                char p2[600], safe[256], err[MC_ERR];
                mc_safe_name(g_view.parts[i].name, safe, sizeof(safe));
                snprintf(p2, sizeof(p2), "%s/%s", dir, safe);
                if (mc_part_save(&g_view.parts[i], p2, err) == 0) fprintf(f, "Attach: %s\n", p2);
            }
            fprintf(f, "\n\n\n---------- Forwarded message ----------\nFrom: %s\nDate: %s\nSubject: %s\nTo: %s\n\n%s\n",
                    g_view.from, g_view.date, subj, g_view.to, g_view.text);
        }
        fclose(f);
        argv[2] = path;
    }
    if (ui_launch(argv, NULL) < 0) snprintf(g_status, sizeof(g_status), "Could not open the message window.");
}

static void delete_selected(void)
{
    struct job j;
    const char *trash = folder_by_role("trash");
    const char *role;
    int n = 0;
    char q[80];
    if (g_hsel < 0 || g_hsel >= g_nhdrs || g_busy) return;
    memset(&j, 0, sizeof(j));
    j.type = J_DELETE;
    j.uid = g_hdrs[g_hsel].uid;
    j.set = marked_set(&n);                                  /* ৩১গ: কয়েকটা একসাথে */
    snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
    role = role_of(g_folder);
    if (trash && strcmp(role, "trash")) snprintf(j.dest, sizeof(j.dest), "%s", trash);
    else {
        snprintf(q, sizeof q, n > 1 ? "Delete these %d messages for ever?" : "Delete this message for ever?", n);
        if (ui_msgbox("rozmail", q, UI_MB_YESNO | UI_MB_QUESTION) != UI_YES) { free(j.set); return; }
    }
    start_job(&j, n > 1 ? "Deleting the messages" : "Deleting");
}

static void toggle_seen(void)
{
    struct job j;
    int i, any_unseen = 0, n = 0;
    if (g_hsel < 0 || g_hsel >= g_nhdrs || g_busy) return;
    memset(&j, 0, sizeof(j));
    j.type = J_SEEN;
    j.uid = g_hdrs[g_hsel].uid;
    j.set = marked_set(&n);                                  /* ৩১গ: কয়েকটা — কোনোটা না-পড়া থাকলে সব পড়া */
    for (i = 0; i < g_nhdrs; i++) if (uid_in_set(g_hdrs[i].uid, j.set) && !g_hdrs[i].seen) any_unseen = 1;
    j.flag = n > 1 ? any_unseen : !g_hdrs[g_hsel].seen;
    j.action = j.flag;
    snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
    start_job(&j, j.flag ? "Marking as read" : "Marking as unread");
}

/* ---------- অ্যাটাচমেন্ট ---------- */
static const char *viewer_for(const char *name)
{
    if (has_ext(name, ".png") || has_ext(name, ".jpg") || has_ext(name, ".jpeg") || has_ext(name, ".gif") ||
        has_ext(name, ".bmp") || has_ext(name, ".tga") || has_ext(name, ".ppm")) return "imgview";
    if (has_ext(name, ".pdf")) return access("/usr/bin/rozpdf", X_OK) == 0 ? "rozpdf" : NULL;
    if (has_ext(name, ".rwd") || has_ext(name, ".docx")) return access("/usr/bin/rozword", X_OK) == 0 ? "rozword" : NULL;
    if (has_ext(name, ".c") || has_ext(name, ".h") || has_ext(name, ".cpp") || has_ext(name, ".lua")) return "code";
    if (has_ext(name, ".txt") || has_ext(name, ".md") || has_ext(name, ".csv") || has_ext(name, ".log") ||
        has_ext(name, ".eml") || has_ext(name, ".json") || has_ext(name, ".html") || has_ext(name, ".htm") ||
        has_ext(name, ".xml") || has_ext(name, ".ini") || has_ext(name, ".conf")) return "notepad";
    return NULL;
}

static void attachment_menu(int i, int x, int y)
{
    static const struct ui_menuitem M[] = {
        { "Open", NULL, 1 }, { "Save to Downloads", NULL, 2 }, { "Save as...", NULL, 3 }, { "-", NULL, 0 },
        { "Save all to Downloads", NULL, 4 }
    };
    int c;
    if (i < 0 || i >= g_view.nparts) return;
    c = ui_popup_menu(M, g_view.nparts > 1 ? 5 : 3, x, y);
    if (c > 0) attachment_do(i, c);
}

/* ৩১গ: অ্যাটাচমেন্টের কাজ (১ খোলা, ২ Downloads, ৩ Save as, ৪ সব Downloads) — বড় মেইলে অংশটা আগে নামানো */
static void attachment_do(int i, int c)
{
    const struct mc_part *p;
    char safe[256], path[800], err[MC_ERR];
    int k;
    if (i < 0 || i >= g_view.nparts) return;
    for (k = (c == 4 ? 0 : i); k < (c == 4 ? g_view.nparts : i + 1); k++)
        if (g_view.parts[k].lazy == 1) {
            struct job j;
            char what[300];
            if (g_busy) { snprintf(g_status, sizeof(g_status), "Busy - try again in a moment."); return; }
            memset(&j, 0, sizeof(j));
            j.type = J_PART;
            j.uid = g_view_uid;
            j.part = k;
            j.action = c == 4 ? 4 : c;
            snprintf(j.section, sizeof(j.section), "%s", g_view.parts[k].section);
            snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
            snprintf(what, sizeof(what), "Downloading %.200s", g_view.parts[k].name);
            start_job(&j, what);
            if (c == 4) return;                              /* পরেরটা এই অংশ নামার পরে আবার */
            return;
        }
    p = &g_view.parts[i];
    mc_safe_name(p->name, safe, sizeof(safe));
    if (c == 1) {
        const char *v = viewer_for(safe);
        const char *argv[3];
        snprintf(path, sizeof(path), "/tmp/rozmail-open-%d", (int)getpid());
        mkdir_p(path);
        snprintf(path + strlen(path), sizeof(path) - strlen(path), "/%s", safe);
        if (mc_part_save(p, path, err) < 0) { snprintf(g_status, sizeof(g_status), "%s", err); return; }
        if (!v) {
            snprintf(g_status, sizeof(g_status), "No program for %s here - saved as %s", safe, path);
            return;
        }
        argv[0] = v; argv[1] = path; argv[2] = NULL;
        if (ui_launch(argv, NULL) < 0) snprintf(g_status, sizeof(g_status), "Could not start %s.", v);
    } else if (c == 2 || c == 4) {
        char dir[600];
        int saved = 0;
        snprintf(dir, sizeof(dir), "%s/Downloads", home());
        mkdir_p(dir);
        for (k = (c == 4 ? 0 : i); k < (c == 4 ? g_view.nparts : i + 1); k++) {
            mc_safe_name(g_view.parts[k].name, safe, sizeof(safe));
            snprintf(path, sizeof(path), "%s/%s", dir, safe);
            if (access(path, F_OK) == 0) {               /* নাম মিললে name-2.ext */
                char base[256], ext[32] = "";
                const char *dot = strrchr(safe, '.');
                int m;
                snprintf(base, sizeof(base), "%.*s", dot ? (int)(dot - safe) : (int)strlen(safe), safe);
                if (dot) snprintf(ext, sizeof(ext), "%s", dot);
                for (m = 2; m < 1000; m++) {
                    snprintf(path, sizeof(path), "%s/%s-%d%s", dir, base, m, ext);
                    if (access(path, F_OK) != 0) break;
                }
            }
            if (mc_part_save(&g_view.parts[k], path, err) < 0) { snprintf(g_status, sizeof(g_status), "%s", err); return; }
            saved++;
        }
        if (saved == 1) snprintf(g_status, sizeof(g_status), "Saved %s", path);
        else snprintf(g_status, sizeof(g_status), "Saved %d files to %s", saved, dir);
    } else if (c == 3) {
        snprintf(path, sizeof(path), "%s/%s", home(), safe);
        if (ui_filedlg("Save attachment", path, sizeof(path), 1)) {
            if (mc_part_save(p, path, err) < 0) snprintf(g_status, sizeof(g_status), "%s", err);
            else snprintf(g_status, sizeof(g_status), "Saved %s", path);
        }
    }
}

/* ====================================================================== */
/*  মূল জানালা: আঁকা                                                        */
/* ====================================================================== */
enum { M_NEW = 1, M_REFRESH, M_ACCOUNT, M_QUIT, M_REPLY, M_REPLYALL, M_FORWARD, M_DELETE, M_SEEN,
       M_COPY, M_SAVEALL, M_SEARCH, M_HELP, M_ABOUT, M_PREFS_NONE };

static const struct ui_menuitem MI_FILE[] = {
    { "New message", "Ctrl+N", M_NEW }, { "Check for mail", "F5", M_REFRESH }, { "-", NULL, 0 },
    { "Account settings...", NULL, M_ACCOUNT }, { "-", NULL, 0 }, { "Quit", "Ctrl+Q", M_QUIT }
};
static const struct ui_menuitem MI_MAIL[] = {
    { "Reply", "Ctrl+R", M_REPLY }, { "Reply all", "Ctrl+E", M_REPLYALL }, { "Forward", "Ctrl+L", M_FORWARD },
    { "-", NULL, 0 }, { "Delete", "Del", M_DELETE }, { "Mark read / unread", "Ctrl+U", M_SEEN }, { "-", NULL, 0 },
    { "Copy the text", "Ctrl+C", M_COPY }, { "Save all attachments", NULL, M_SAVEALL }, { "Search...", "Ctrl+F", M_SEARCH }
};
static const struct ui_menuitem MI_HELP[] = {
    { "rozmail help", "F1", M_HELP }, { "About rozmail", NULL, M_ABOUT }
};
static const struct ui_menu MENUS[] = {
    { "File", MI_FILE, 6 }, { "Mail", MI_MAIL, 10 }, { "Help", MI_HELP, 2 }
};

static void draw_setup(ui_ctx *u)
{
    const struct ui_theme *T = ui_theme_get();
    gfx_surface *S = u->s;
    int x = 30, y = UI_MENUBAR_H + 20, fx = 200, fw = u->w - fx - 40;
    static const char *help[] = {
        "Gmail does not accept your normal password here. Make an App Password once:",
        "  1. myaccount.google.com > Security > turn on 2-Step Verification",
        "  2. myaccount.google.com/apppasswords > name it rozOS > Create",
        "  3. Type the 16 letters below (spaces do not matter).",
        "Other mail services: change the servers (993/465 = TLS, 143/587 = STARTTLS)."
    };
    char port[16];
    int i;
    if (fw > 420) fw = 420;
    gfx_text(S, g_big, x, y, "Set up your email", T->text);
    y += 40;
    for (i = 0; i < 5; i++) { gfx_text(S, g_font, x, y, help[i], i == 0 ? T->accent : T->text_dim); y += 20; }
    y += 14;
    gfx_text(S, g_font, x, y + 4, "Your name", T->text);           ui_do_textbox(u, fx, y, fw, g_form.name, sizeof(g_form.name)); y += 32;
    gfx_text(S, g_font, x, y + 4, "Email address", T->text);       ui_do_textbox(u, fx, y, fw, g_form.email, sizeof(g_form.email)); y += 32;
    gfx_text(S, g_font, x, y + 4, "App Password", T->text);        ui_do_password(u, fx, y, fw, g_form.pass, sizeof(g_form.pass)); y += 32;
    gfx_text(S, g_font, x, y + 4, "Incoming (IMAP)", T->text_dim); ui_do_textbox(u, fx, y, fw - 80, g_form.imap_host, sizeof(g_form.imap_host));
    snprintf(port, sizeof(port), "%d", g_form.imap_port);
    if (ui_do_textbox(u, fx + fw - 70, y, 70, port, sizeof(port)) == 1) g_form.imap_port = atoi(port);
    y += 32;
    gfx_text(S, g_font, x, y + 4, "Outgoing (SMTP)", T->text_dim); ui_do_textbox(u, fx, y, fw - 80, g_form.smtp_host, sizeof(g_form.smtp_host));
    snprintf(port, sizeof(port), "%d", g_form.smtp_port);
    if (ui_do_textbox(u, fx + fw - 70, y, 70, port, sizeof(port)) == 1) g_form.smtp_port = atoi(port);
    y += 44;
    if (g_busy) {
        char s[200];
        snprintf(s, sizeof(s), "Checking the account...  (%ld s)", (gfx_ticks_ms() - g_busy_since) / 1000);
        gfx_text(S, g_font, fx, y + 6, s, T->accent);
    } else {
        if (ui_do_button(u, fx, y, 150, 30, "Check and save")) {
            struct job j;
            memset(&j, 0, sizeof(j));
            j.type = J_SETUP;
            j.acct = g_form;
            strip_spaces(j.acct.pass);
            strip_spaces(j.acct.email);
            if (!strchr(j.acct.email, '@') || !j.acct.pass[0]) ui_msgbox("rozmail", "Write the email address and the App Password.", UI_MB_OK | UI_MB_WARN);
            else start_job(&j, "Checking the account");
        }
        if (g_have_acct && ui_do_button(u, fx + 160, y, 90, 30, "Cancel")) g_setup = 0;
    }
}

/* "Load older": এখনকার সবচেয়ে পুরোনোটার আগের PAGE-টা */
static void load_older(void)
{
    struct job j;
    long lo;
    int i;
    if (g_busy || g_searching || !g_nhdrs || g_nhdrs >= g_exists) return;
    lo = g_hdrs[0].seq;
    for (i = 0; i < g_nhdrs; i++) if (g_hdrs[i].seq < lo) lo = g_hdrs[i].seq;
    memset(&j, 0, sizeof(j));
    j.type = J_MORE;
    j.seq_hi = lo - 1;
    snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
    if (j.seq_hi > 0) start_job(&j, "Loading older messages");
}

static int g_list_rows = 8;

/* ধাপ ৩৩গ: Inbox-এ Outlook-এর মতো "Focused" আর "Other" — যন্ত্রে পাঠানো চিঠি (noreply, newsletter,
 * notification ...) Other-এ। তালিকা দেখায় g_vw[] (g_hdrs-এর সূচক); g_htop এই তালিকার অবস্থান। */
static int *g_vw, g_nv, g_vcap, g_tab;           /* g_tab: 0 Focused, 1 Other */

static int is_other(const struct mc_header *m)
{
    static const char *const keys[] = { "noreply", "no-reply", "donotreply", "do-not-reply", "newsletter", "notification",
                                        "mailer", "marketing", "news@", "info@", "updates@", "digest", "promo",
                                        "alert", "bounce", "support@", "hello@", NULL };
    char low[200];
    int i;
    for (i = 0; m->from[i] && i < (int)sizeof(low) - 1; i++) low[i] = (char)tolower((unsigned char)m->from[i]);
    low[i] = '\0';
    for (i = 0; keys[i]; i++) if (strstr(low, keys[i])) return 1;
    return 0;
}

static int use_tabs(void) { return !g_searching && !strcmp(role_of(g_folder), "inbox"); }

static void build_view(void)
{
    int k;
    if (g_vcap < g_nhdrs + 1) {
        int *nv = realloc(g_vw, sizeof(int) * (size_t)(g_nhdrs + 64));
        if (!nv) return;
        g_vw = nv;
        g_vcap = g_nhdrs + 64;
    }
    g_nv = 0;
    for (k = 0; k < g_nhdrs; k++)
        if (!use_tabs() || is_other(&g_hdrs[k]) == g_tab) g_vw[g_nv++] = k;
}

static int view_pos(int k)
{
    int i;
    for (i = 0; i < g_nv; i++) if (g_vw[i] == k) return i;
    return -1;
}

static void draw_list(ui_ctx *u, int x, int y, int w, int h)
{
    gfx_surface *S = u->s;
    int rh = 46, rows = h / rh, i, more_h = 0;
    int can_more = !g_searching && g_nhdrs > 0 && g_nhdrs < g_exists;
    gfx_fill_rect(S, x, y, w, h, C_LIST);
    build_view();
    if (use_tabs()) {                             /* ধাপ ৩৩গ: Focused | Other */
        static const char *const tn[2] = { "Focused", "Other" };
        int t, tx = x + 12;
        for (t = 0; t < 2; t++) {
            int tw = gfx_text_width(g_font, tn[t]);
            if (ui_hover(u, tx - 6, y, tw + 12, 32)) gfx_fill_rect(S, tx - 6, y + 2, tw + 12, 28, C_HOVER);
            gfx_text(S, g_font, tx, y + 7, tn[t], t == g_tab ? C_TEXT : C_DIM);
            if (t == g_tab) { gfx_text(S, g_font, tx + 1, y + 7, tn[t], C_TEXT); gfx_fill_rect(S, tx, y + 28, tw, 3, C_ACCENT); }
            if (ui_clicked(u, tx - 6, y, tw + 12, 32) && t != g_tab) { g_tab = t; g_htop = 0; build_view(); }
            tx += tw + 24;
        }
        gfx_hline(S, x, y + 32, w, C_LINE);
        y += 34;
        h -= 34;
    }
    if (can_more) more_h = 34;
    rows = (h - more_h) / rh;
    if (rows < 1) rows = 1;
    g_list_rows = rows;
    if (ui_hover(u, x, y, w, h) && u->wheel) {
        g_htop += u->wheel * 3;
        u->wheel = 0;
    }
    if (g_htop > g_nv - rows) g_htop = g_nv - rows;
    if (g_htop < 0) g_htop = 0;
    if (g_nv > rows) w -= 14;                          /* ডানে স্ক্রলবারের জায়গা */
    gfx_set_clip(S, x, y, w, h);
    for (i = 0; i < rows && g_htop + i < g_nv; i++) {
        int k = g_vw[g_htop + i], ry = y + i * rh;
        const struct mc_header *m = &g_hdrs[k];
        char who[200], d[40], line[400];
        uint32_t tc = m->seen ? C_TEXT2 : C_TEXT;
        if (k == g_hsel || m->marked) gfx_fill_rect(S, x, ry, w, rh, C_SEL);
        else if (ui_hover(u, x, ry, w, rh)) gfx_fill_rect(S, x, ry, w, rh, C_HOVER);
        if (k == g_hsel && m->marked) gfx_rect(S, x, ry, w, rh, GFX_RGB(150, 190, 235));
        if (!m->seen) gfx_fill_rect(S, x, ry + 6, 3, rh - 12, C_ACCENT);
        mc_addr_name(!strcmp(role_of(g_folder), "sent") || !strcmp(role_of(g_folder), "drafts") ? m->to : m->from, who, sizeof(who));
        mc_format_date(m->date, d, sizeof(d), 0);
        {
            int dw = gfx_text_width(g_small, d);
            gfx_text(S, g_small, x + w - dw - 8, ry + 6, d, m->seen ? C_DIM : C_ACCENT);
            fit_text(g_font, who, w - dw - 30, line, sizeof(line));
            gfx_text(S, g_font, x + 10, ry + 4, line, tc);
            if (!m->seen) gfx_text(S, g_font, x + 11, ry + 4, line, tc);          /* মোটা */
        }
        fit_text(g_small, m->subject[0] ? m->subject : "(no subject)", w - 40, line, sizeof(line));
        gfx_text(S, g_small, x + 10, ry + 25, line, m->seen ? C_DIM : tc);
        if (m->attach) gfx_text(S, g_small, x + w - 22, ry + 25, "+", C_ACCENT);
        gfx_hline(S, x + 6, ry + rh - 1, w - 12, C_LINE);
        if (ui_clicked(u, x, ry, w, rh)) {
            int j;
            u->focus = 0;                              /* তীর-কী এবার এই তালিকায় */
            if (u->mods & GFX_MOD_CTRL) {              /* ৩১গ: Ctrl+ক্লিক = যোগ/বাদ */
                if (g_hsel >= 0 && g_hsel < g_nhdrs && !g_hdrs[g_hsel].marked) {
                    int any = 0;
                    for (j = 0; j < g_nhdrs; j++) any |= g_hdrs[j].marked;
                    if (!any) g_hdrs[g_hsel].marked = 1;   /* আগের খোলাটাও বাছাইয়ে */
                }
                g_hdrs[k].marked = !g_hdrs[k].marked;
                g_hsel = k;
            } else if ((u->mods & GFX_MOD_SHIFT) && g_hsel >= 0) {   /* Shift+ক্লিক = মাঝের সব (দেখানো তালিকায়) */
                int pa = view_pos(g_hsel), pk = g_htop + i;
                int a = pa < 0 ? pk : (pa < pk ? pa : pk), b = pa < 0 ? pk : (pa < pk ? pk : pa);
                for (j = 0; j < g_nhdrs; j++) g_hdrs[j].marked = 0;
                for (j = a; j <= b && j < g_nv; j++) g_hdrs[g_vw[j]].marked = 1;
                g_hsel = k;
                {
                    int cnt = 0;
                    for (j = 0; j < g_nhdrs; j++) cnt += g_hdrs[j].marked;
                    snprintf(g_status, sizeof(g_status), "%d selected - Del deletes them, Ctrl+U marks read/unread", cnt);
                }
            } else {
                for (j = 0; j < g_nhdrs; j++) g_hdrs[j].marked = 0;
                g_hsel = k;
                open_message(k);
            }
        }
        if (u->rpressed && ui_hover(u, x, ry, w, rh)) {
            static const struct ui_menuitem R[] = {
                { "Reply", NULL, M_REPLY }, { "Reply all", NULL, M_REPLYALL }, { "Forward", NULL, M_FORWARD },
                { "-", NULL, 0 }, { "Mark read / unread", NULL, M_SEEN }, { "Delete", NULL, M_DELETE }
            };
            int c;
            if (!g_hdrs[k].marked) {                   /* বাছাইয়ের বাইরে ডান-ক্লিক = শুধু এটা */
                int j;
                for (j = 0; j < g_nhdrs; j++) g_hdrs[j].marked = 0;
            }
            g_hsel = k;
            open_message(k);
            c = ui_popup_menu(R, 6, u->mx, u->my);
            if (c == M_SEEN) toggle_seen();
            else if (c == M_DELETE) delete_selected();
            else if (c) compose(c == M_REPLY ? 1 : c == M_REPLYALL ? 2 : 3);
        }
    }
    gfx_reset_clip(S);
    if (!g_nv) gfx_text(S, g_font, x + 14, y + 16, g_busy ? "Loading..." : (g_searching ? "Nothing found." : "No messages."), C_DIM);
    if (can_more && g_htop + rows >= g_nv) {
        char lbl[80];
        snprintf(lbl, sizeof(lbl), "Load older (%ld more)", g_exists - g_nhdrs);
        if (ui_do_button(u, x + 10, y + h - more_h + 4, w - 20, 26, lbl)) load_older();
    }
    if (g_nv > rows) {
        int maxtop = g_nv - rows;
        ui_do_vscroll(u, x + w + 2, y, 12, h - more_h, &g_htop, g_nv, rows);
        if (g_htop > maxtop) g_htop = maxtop;
    }
}

/* ধাপ ৩৩ঙ: লাইনের ভেতরে px অবস্থান → বাইট (UTF-8 অক্ষর ধরে মেপে) */
static int line_hit(gfx_font *f, const struct wline *l, int px)
{
    char tmp[4096];
    int i = 0, best = 0;
    while (i < l->n && i < (int)sizeof(tmp) - 8) {
        int j = i + 1, wv;
        while (j < l->n && ((unsigned char)l->p[j] & 0xC0) == 0x80) j++;
        memcpy(tmp, l->p, (size_t)j);
        tmp[j] = '\0';
        wv = gfx_text_width(f, tmp);
        memcpy(tmp, l->p, (size_t)i);
        tmp[i] = '\0';
        if (px < (gfx_text_width(f, tmp) + wv) / 2) return i;
        best = j;
        i = j;
    }
    return best;
}

static int prefix_w(gfx_font *f, const struct wline *l, int n)
{
    char tmp[4096];
    if (n > l->n) n = l->n;
    if (n > (int)sizeof(tmp) - 1) n = (int)sizeof(tmp) - 1;
    if (n <= 0) return 0;
    memcpy(tmp, l->p, (size_t)n);
    tmp[n] = '\0';
    return gfx_text_width(f, tmp);
}

static void draw_reader(ui_ctx *u, int x, int y, int w, int h)
{
    gfx_surface *S = u->s;
    char line[600];
    int lh = gfx_font_height(g_font) + 4, ty, rows, i;
    gfx_fill_rect(S, x, y, w, h, C_PAGE);
    if (!g_view_uid) {
        const char *msg = g_busy && !strcmp(g_busy_what, "Loading the message") ? "Loading..." : "Select a message to read it.";
        gfx_text(S, g_font, x + (w - gfx_text_width(g_font, msg)) / 2, y + h / 2 - 10, msg, C_DIM);
        return;
    }
    ty = y + 10;
    fit_text(g_big, g_view.subject && *g_view.subject ? g_view.subject : "(no subject)", w - 24, line, sizeof(line));
    gfx_text(S, g_big, x + 12, ty, line, C_TEXT);
    ty += gfx_font_height(g_big) + 8;
    {
        char d[60], tmp[700];
        snprintf(tmp, sizeof(tmp), "From:  %s", g_view.from);
        fit_text(g_font, tmp, w - 24, line, sizeof(line));
        gfx_text(S, g_font, x + 12, ty, line, C_TEXT);
        ty += 20;
        snprintf(tmp, sizeof(tmp), "To:  %s%s%s", g_view.to, g_view.cc && *g_view.cc ? "   Cc: " : "", g_view.cc ? g_view.cc : "");
        fit_text(g_small, tmp, w - 24, line, sizeof(line));
        gfx_text(S, g_small, x + 12, ty, line, C_DIM);
        ty += 18;
        snprintf(d, sizeof(d), "%s", g_view.date ? g_view.date : "");
        gfx_text(S, g_small, x + 12, ty, d, C_DIM);
        ty += 22;
    }
    {   /* উত্তর দেওয়ার বোতাম */
        int bx = x + 12;
        if (ui_do_button(u, bx, ty, 70, 26, "Reply")) compose(1);
        if (ui_do_button(u, bx + 76, ty, 84, 26, "Reply all")) compose(2);
        if (ui_do_button(u, bx + 166, ty, 80, 26, "Forward")) compose(3);
        if (ui_do_button(u, bx + 252, ty, 70, 26, "Delete")) delete_selected();
        ty += 34;
    }
    if (g_view.nparts) {   /* অ্যাটাচমেন্ট */
        int ax = x + 12, ah = 26;
        for (i = 0; i < g_view.nparts; i++) {
            char lbl[300], nm[200];
            int bw;
            unsigned long kb = (unsigned long)(g_view.parts[i].size / 1024 + 1);
            fit_text(g_small, g_view.parts[i].name, 180, nm, sizeof(nm));
            if (kb >= 1024) snprintf(lbl, sizeof(lbl), "%s  %lu.%lu MB", nm, kb / 1024, (kb % 1024) * 10 / 1024);
            else snprintf(lbl, sizeof(lbl), "%s  %lu KB", nm, kb);
            bw = gfx_text_width(g_small, lbl) + 34;
            if (ax + bw > x + w - 12 && ax > x + 12) { ax = x + 12; ty += ah + 6; }
            gfx_fill_round_rect(S, ax, ty, bw, ah, 5, ui_hover(u, ax, ty, bw, ah) ? C_HOVER : C_CHIP);
            gfx_round_rect(S, ax, ty, bw, ah, 5, C_LINE);
            {
                char kind = 'f';
                const char *img = ui_file_icon(g_view.parts[i].name, 0, 0, &kind);
                ui_draw_icon(S, ax + 5, ty + 5, 16, img, kind);
            }
            gfx_text(S, g_small, ax + 26, ty + 5, lbl, C_TEXT);
            if (ui_clicked(u, ax, ty, bw, ah) || (u->rpressed && ui_hover(u, ax, ty, bw, ah))) attachment_menu(i, u->mx, u->my);
            ax += bw + 6;
        }
        ty += ah + 8;
    }
    gfx_hline(S, x + 8, ty, w - 16, C_LINE);
    ty += 8;
    /* লেখা */
    if (g_wrap_w != w - 64 || !g_lines) {          /* ধাপ ৩৩গ: বাঁ দিকে দ্বিগুণ ফাঁক (১৬ → ৩২) */
        free(g_lines);
        g_wrap_w = w - 64;
        g_nlines = wrap_text(g_font, g_view.text ? g_view.text : "", g_wrap_w, &g_lines);
    }
    rows = (y + h - ty - 4) / lh;
    if (rows < 1) rows = 1;
    if (ui_hover(u, x, ty, w, y + h - ty) && u->wheel) { g_ltop += u->wheel * 3; u->wheel = 0; }
    if (g_ltop > g_nlines - rows) g_ltop = g_nlines - rows;
    if (g_ltop < 0) g_ltop = 0;
    /* ধাপ ৩৩ঙ: মাউস টেনে লেখা বাছাই (Ctrl+C / ডান-ক্লিক > Copy) */
    if (g_view.text && g_nlines > 0) {
        const char *base = g_view.text;
        int inbody = ui_hover(u, x, ty, w - 14, y + h - ty);
        if ((u->pressed && inbody) || (g_selecting && (u->buttons & GFX_BUTTON_LEFT))) {
            int li = g_ltop + (u->my - ty) / lh;
            long off;
            if (li < 0) li = 0;
            if (li >= g_nlines) li = g_nlines - 1;
            if (u->my < ty && g_ltop > 0) g_ltop--;                   /* ওপরে/নিচে টানলে স্ক্রল */
            if (u->my > y + h - 4 && g_ltop + rows < g_nlines) g_ltop++;
            off = (long)(g_lines[li].p - base) + line_hit(g_font, &g_lines[li], u->mx - (x + 32));
            if (u->pressed && inbody) { g_sa = g_sb = off; g_selecting = 1; u->focus = 0; }
            else g_sb = off;
        }
        if (!(u->buttons & GFX_BUTTON_LEFT)) g_selecting = 0;
        if (u->rpressed && inbody) {
            static const struct ui_menuitem R[] = { { "Copy", "Ctrl+C", 1 }, { "Select all", NULL, 2 } };
            int c = ui_popup_menu(R, 2, u->mx, u->my);
            if (c == 2) { g_sa = 0; g_sb = (long)strlen(base); }
            else if (c == 1) {
                long a = g_sa < g_sb ? g_sa : g_sb, b = g_sa < g_sb ? g_sb : g_sa;
                if (a >= 0 && b > a) ui_clip_set(base + a, (int)(b - a));
                else ui_clip_set(base, (int)strlen(base));
                snprintf(g_status, sizeof(g_status), "Copied.");
            }
        }
    }
    gfx_set_clip(S, x, ty, w, y + h - ty);
    for (i = 0; i < rows + 1 && g_ltop + i < g_nlines; i++) {
        const struct wline *l = &g_lines[g_ltop + i];
        uint32_t c = (l->n > 0 && l->p[0] == '>') ? C_DIM : GFX_RGB(20, 20, 20);
        if (g_sa >= 0 && g_sb >= 0 && g_sa != g_sb && g_view.text) {          /* ধাপ ৩৩ঙ: বাছাইয়ের রং */
            long a = g_sa < g_sb ? g_sa : g_sb, b = g_sa < g_sb ? g_sb : g_sa;
            long ls = (long)(l->p - g_view.text), le = ls + l->n;
            if (b > ls && a < le + 1) {
                int sx = a > ls ? prefix_w(g_font, l, (int)(a - ls)) : 0;
                int ex = b < le ? prefix_w(g_font, l, (int)(b - ls)) : prefix_w(g_font, l, l->n) + 6;
                gfx_fill_rect(S, x + 32 + sx, ty + i * lh, ex - sx, lh, C_SEL);
            }
        }
        draw_wline(S, g_font, x + 32, ty + i * lh, l, c);
    }
    gfx_reset_clip(S);
    if (g_nlines > rows) ui_do_vscroll(u, x + w - 12, ty, 12, y + h - ty, &g_ltop, g_nlines, rows);
}

/* ধাপ ৩৩গ: টুলবারের ছোট আইকন (১৮ px) */
static void icon_compose(gfx_surface *S, int x, int y, uint32_t c)
{
    gfx_rect(S, x, y + 4, 16, 12, c);                       /* খাম */
    gfx_line(S, x, y + 4, x + 8, y + 11, c);
    gfx_line(S, x + 15, y + 4, x + 8, y + 11, c);
    gfx_fill_circle(S, x + 16, y + 3, 5, C_ACCENT);         /* + */
    gfx_fill_rect(S, x + 14, y + 2, 5, 1, GFX_WHITE);
    gfx_fill_rect(S, x + 16, y, 1, 5, GFX_WHITE);
}

static void icon_refresh(gfx_surface *S, int x, int y, uint32_t c)
{
    int a, px = -1, py = 0;
    for (a = 40; a <= 330; a += 10) {                       /* ঘোরা তীর */
        double r = a * 3.14159265 / 180;
        int qx = x + 8 + (int)(7.5 * cos(r)), qy = y + 9 - (int)(7.5 * sin(r));
        if (px >= 0) gfx_thick_line(S, px, py, qx, qy, 2, c);
        px = qx; py = qy;
    }
    gfx_fill_triangle(S, x + 12, y + 1, x + 17, y + 6, x + 11, y + 8, c);
}

static int main_window(void)
{
    ui_ctx U, *u = &U;
    int i;
    if (gfx_init_window("Mail - rozmail", 1040, 600) < 0) { fprintf(stderr, "rozmail: needs the desktop (or try `rozmail help`)\n"); return 1; }
    ui_init(u);
    g_font = gfx_font_system(0, 15);
    g_small = gfx_font_system(0, 13);
    g_big = gfx_font_system(0, 20);
    if (!g_small) g_small = g_font;
    if (!g_big) g_big = g_font;
    signal(SIGPIPE, SIG_IGN);
    if (!g_have_acct || !g_acct.pass[0]) {
        g_setup = 1;
        g_form = g_acct;
        if (!g_form.imap_host[0]) mc_account_gmail(&g_form);
    } else {
        index_load();
        refresh();
        start_tray();
    }
    while (ui_run(u)) {
        const struct ui_theme *T = ui_theme_get();
        gfx_surface *S = u->s;
        struct result *r = NULL;
        int act, top = UI_MENUBAR_H, sb = 24, fw = 190, lw;
        const char *hint = NULL;                      /* ধাপ ৩৩গ: আইকন-বোতামের নাম অবস্থা-বারে */
        pthread_mutex_lock(&g_mx);
        if (g_res) { r = g_res; g_res = NULL; }
        pthread_mutex_unlock(&g_mx);
        if (r) apply_result(r);
        if (g_want_open && !g_busy && !g_setup) open_message(g_hsel);
        u->tick_ms = g_busy ? 250 : 60000;            /* মিনিটে একবার ঘড়ি/তারিখ */
        gfx_clear(S, T->window_bg);
        act = ui_menubar(u, 0, 0, u->w, MENUS, 3);
        if (g_setup) {
            draw_setup(u);
            if (act == M_QUIT) ui_quit(u);
            if (act == M_HELP) { const char *a[] = { "help", "rozmail", NULL }; ui_launch(a, NULL); }
            continue;
        }
        /* টুলবার */
        {
            int tx = 8, ty = top + 6;
            /* ধাপ ৩৩গ: আইকন-বোতাম (নাম tooltip-এর মতো অবস্থা-বারে) */
            if (ui_do_button(u, tx, ty, 40, 28, "")) act = M_NEW;
            icon_compose(S, tx + 10, ty + 5, T->text);
            if (ui_hover(u, tx, ty, 40, 28)) hint = "New message (Ctrl+N)";
            tx += 46;
            if (ui_do_button(u, tx, ty, 40, 28, "")) act = M_REFRESH;
            icon_refresh(S, tx + 11, ty + 5, T->text);
            if (ui_hover(u, tx, ty, 40, 28)) hint = "Check for mail (F5)";
            tx += 50;
            gfx_text(S, g_small, tx + 6, ty + 6, "Search", T->text_dim);
            tx += 56;
            if (ui_do_textbox(u, tx, ty + 2, 240, g_search, sizeof(g_search)) == 2 && g_search[0] && !g_busy) {
                struct job j;
                memset(&j, 0, sizeof(j));
                j.type = J_SEARCH;
                snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
                snprintf(j.text, sizeof(j.text), "%s", g_search);
                view_clear();
                start_job(&j, "Searching");
            }
            if (g_searching && ui_do_button(u, tx + 248, ty, 70, 28, "Clear")) { g_search[0] = '\0'; refresh(); g_searching = 0; }
        }
        top += 40;
        /* ফোল্ডার — ৩১গ: নিজে আঁকা, হালকা ধূসর (আগে ui_do_list-এর গাঢ় রং) */
        {
            int n = g_nfolders, h = u->h - top - sb, rh = 28, rows, ftop0 = top;
            int top = ftop0;                  /* ধাপ ৩৩ঝ: নিজের কপি — আগে বাইরের top ৩২ px নামত, তাই তালিকা আর
                                               * চিঠি ফোল্ডারের চেয়ে নিচে শুরু হতো; এখন তিন অংশ একই উচ্চতায় */
            gfx_fill_rect(S, 0, top, fw, h, C_FOLDERS);
            gfx_vline(S, fw, top, h, C_LINE);
            /* ধাপ ৩৩গ/৩৩ঙ: ফোল্ডার-তালিকার মাথায় অ্যাকাউন্টের ঠিকানা (Outlook-এর মতো), তার নিচে
             * Inbox, Starred ... একটু ভেতরে সরানো — Focused ট্যাবের মতো একই অংশে */
            {
                char fit[300];
                fit_text(g_font, g_acct.email, fw - 30, fit, sizeof(fit));
                gfx_fill_triangle(S, 8, top + 12, 16, top + 12, 12, top + 18, C_TEXT2);
                gfx_text(S, g_font, 22, top + 7, fit, C_TEXT);
                gfx_text(S, g_font, 23, top + 7, fit, C_TEXT);            /* মোটা */
                gfx_hline(S, 0, top + 32, fw, C_LINE);                    /* ধাপ ৩৩ঝ: Focused-এর রেখার সাথে এক সারিতে */
                top += 34;
                h -= 34;
            }
            rows = h / rh;
            (void)ftop0;
            if (!n) gfx_text(S, g_small, 12, top + 12, g_busy ? "Connecting..." : "Inbox", C_DIM);
            if (ui_hover(u, 0, top, fw, h) && u->wheel) { g_ftop += u->wheel; u->wheel = 0; }
            if (g_ftop > n - rows) g_ftop = n - rows;
            if (g_ftop < 0) g_ftop = 0;
            gfx_set_clip(S, 0, top, fw, h);
            for (i = 0; i + g_ftop < n && i < rows + 1; i++) {
                int k = i + g_ftop, ry = top + 4 + i * rh;
                char lbl[300], fit[300];
                if (!strcmp(g_folders[k].role, "inbox") && g_unseen > 0) snprintf(lbl, sizeof(lbl), "%s  (%d)", g_folders[k].name, g_unseen);
                else snprintf(lbl, sizeof(lbl), "%s", g_folders[k].name);
                if (k == g_fsel) { gfx_fill_rect(S, 4, ry, fw - 8, rh - 2, C_SEL); gfx_fill_rect(S, 4, ry + 4, 3, rh - 10, C_ACCENT); }
                else if (ui_hover(u, 4, ry, fw - 8, rh - 2)) gfx_fill_rect(S, 4, ry, fw - 8, rh - 2, C_HOVER);
                fit_text(g_font, lbl, fw - 44, fit, sizeof(fit));
                gfx_text(S, g_font, 30, ry + 5, fit, C_TEXT);                 /* ধাপ ৩৩ঙ: ঠিকানার নিচে ভেতরে */
                if (!strcmp(g_folders[k].role, "inbox") && g_unseen > 0) gfx_text(S, g_font, 31, ry + 5, fit, C_TEXT);   /* মোটা */
                if (ui_clicked(u, 4, ry, fw - 8, rh - 2) && k != g_fsel && !g_busy) {
                    g_fsel = k;
                    open_folder(g_folders[k].raw, g_folders[k].name);
                }
            }
            gfx_reset_clip(S);
        }
        lw = (u->w - fw) * 40 / 100;
        if (lw < 280) lw = 280;
        draw_list(u, fw + 2, top, lw, u->h - top - sb);
        draw_reader(u, fw + lw + 4, top, u->w - fw - lw - 4, u->h - top - sb);
        /* অবস্থা */
        {
            char s[400];
            if (g_busy && g_ptotal > 0)               /* ৩১গ: বড় অংশ নামছে */
                snprintf(s, sizeof(s), "%s...  %lu%% of %lu.%lu MB  (%ld s)", g_busy_what, (unsigned long)(g_pdone * 100 / g_ptotal),
                         (unsigned long)(g_ptotal / 1048576), (unsigned long)(g_ptotal % 1048576 * 10 / 1048576),
                         (gfx_ticks_ms() - g_busy_since) / 1000);
            else if (g_busy) snprintf(s, sizeof(s), "%s...  %ld s", g_busy_what, (gfx_ticks_ms() - g_busy_since) / 1000);
            else snprintf(s, sizeof(s), "%s", hint ? hint : g_status);
            ui_statusbar(S, 0, u->h - sb, u->w, sb, s);
        }
        /* কী */
        if (u->key) {
            int k = u->key, shift = u->mods & GFX_MOD_SHIFT;
            int vp = view_pos(g_hsel);                 /* ধাপ ৩৩গ: দেখানো তালিকায় অবস্থান */
            if ((k == GFX_KEY_DOWN || k == GFX_KEY_UP) && shift && g_hsel >= 0 && g_hsel < g_nhdrs && vp >= 0) {   /* ৩১গ: Shift+তীর = বাছাই বাড়ানো */
                int np = vp + (k == GFX_KEY_DOWN ? 1 : -1);
                if (np >= 0 && np < g_nv) {
                    g_hdrs[g_hsel].marked = 1;
                    g_hdrs[g_vw[np]].marked = 1;
                    g_hsel = g_vw[np];
                    if (np >= g_htop + g_list_rows) g_htop = np - g_list_rows + 1;
                    if (np < g_htop) g_htop = np;
                }
                k = 0;
            } else if (k == 1) {                      /* Ctrl+A = সব বাছাই */
                for (i = 0; i < g_nhdrs; i++) g_hdrs[i].marked = 1;
                snprintf(g_status, sizeof(g_status), "%d selected - Del deletes them, Ctrl+U marks read/unread", g_nhdrs);
                k = 0;
            } else if (k == GFX_KEY_DOWN || k == GFX_KEY_UP || k == GFX_KEY_HOME || k == GFX_KEY_END)
                for (i = 0; i < g_nhdrs; i++) g_hdrs[i].marked = 0;
            if (k == GFX_KEY_DOWN && vp + 1 < g_nv) {
                vp++; g_hsel = g_vw[vp];
                if (vp >= g_htop + g_list_rows) g_htop = vp - g_list_rows + 1;
                open_message(g_hsel);
            }
            else if (k == GFX_KEY_DOWN && g_nv && vp + 1 >= g_nv) load_older();     /* শেষে Down = আরও পুরোনো */
            else if (k == GFX_KEY_UP && vp > 0) { vp--; g_hsel = g_vw[vp]; if (vp < g_htop) g_htop = vp; open_message(g_hsel); }
            else if (k == GFX_KEY_HOME && g_nv) { g_hsel = g_vw[0]; g_htop = 0; open_message(g_hsel); }
            else if (k == GFX_KEY_END && g_nv) { g_hsel = g_vw[g_nv - 1]; g_htop = g_nv - g_list_rows; if (g_htop < 0) g_htop = 0; open_message(g_hsel); }
            else if (k == GFX_KEY_PAGE_DOWN) g_ltop += 10;
            else if (k == GFX_KEY_PAGE_UP) g_ltop -= 10;
            else if (k == GFX_KEY_DELETE) act = M_DELETE;
            else if (k == GFX_KEY_F1) act = M_HELP;
            else if (k == GFX_KEY_ESC && g_searching) { g_search[0] = '\0'; refresh(); }
            else if (k == 6) act = M_SEARCH;           /* Ctrl+F */
        }
        switch (act) {
        case M_NEW: compose(0); break;
        case M_REFRESH: refresh(); break;
        case M_ACCOUNT: g_form = g_acct; g_setup = 1; break;
        case M_QUIT: ui_quit(u); break;
        case M_REPLY: compose(1); break;
        case M_REPLYALL: compose(2); break;
        case M_FORWARD: compose(3); break;
        case M_DELETE: delete_selected(); break;
        case M_SEEN: toggle_seen(); break;
        case M_COPY:                                  /* ধাপ ৩৩ঙ: বাছাই থাকলে শুধু সেটুকু */
            if (g_view.text) {
                long a = g_sa < g_sb ? g_sa : g_sb, b = g_sa < g_sb ? g_sb : g_sa;
                if (a >= 0 && b > a) { ui_clip_set(g_view.text + a, (int)(b - a)); snprintf(g_status, sizeof(g_status), "Copied the selected text."); }
                else { ui_clip_set(g_view.text, (int)strlen(g_view.text)); snprintf(g_status, sizeof(g_status), "Copied the text."); }
            }
            break;
        case M_SAVEALL:
            if (g_view.nparts) attachment_menu(0, u->w / 2, u->h / 2);
            break;
        case M_SEARCH: {
            char q[256];
            snprintf(q, sizeof(q), "%s", g_search);
            if (ui_inputbox("Search", "Search this folder (Gmail: same as the web search box):", q, sizeof(q)) && q[0] && !g_busy) {
                struct job j;
                snprintf(g_search, sizeof(g_search), "%s", q);
                memset(&j, 0, sizeof(j));
                j.type = J_SEARCH;
                snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
                snprintf(j.text, sizeof(j.text), "%s", q);
                view_clear();
                start_job(&j, "Searching");
            }
            break;
        }
        case M_HELP: { const char *a[] = { "help", "rozmail", NULL }; ui_launch(a, NULL); break; }
        case M_ABOUT:
            ui_msgbox("About rozmail", "rozmail " VERSION " - email for rozOS\n\nIMAP + SMTP over TLS 1.3/1.2 (librozhttp).\n"
                      "Works with Gmail (App Password) and any IMAP/SMTP server.\nMessages are kept in ~/.cache/rozmail.",
                      UI_MB_OK | UI_MB_INFO);
            break;
        }
    }
    gfx_quit();
    return 0;
}

int main(int argc, char **argv)
{
    g_have_acct = mc_account_load(&g_acct);
    if (argc > 1 && !strcmp(argv[1], "--tray")) return tray_main();
    if (argc > 1 && !strcmp(argv[1], "--compose")) return compose_main(argc > 2 ? argv[2] : NULL);
    if (argc > 1) return cli_main(argc, argv);
    return main_window();
}
