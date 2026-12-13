/* rozmail 2.0 — rozOS-এর ইমেইল (ধাপ ৩১ক; ১.১ = ধাপ ৩১গ; ২.০ = নতুন চেহারা)
 *
 * 2.0: Outlook-ধাঁচের চেহারা, রং rozOS-এর চালু থিম থেকে (Classic / Modern / Light — rmgfx.c):
 *      বাঁয়ে আইকনের সারি, ওপরে খোঁজার বাক্স, Home/View/Help ribbon (আইকন), Favorites + ফোল্ডারের আইকন,
 *      avatar আর মেইলের শুরুর লাইন (পেছনে J_PREVIEW), Today/Yesterday/... দল, Pin, Flag, Archive, Junk,
 *      Move to, মোছা/সরানো ৬ সেকেন্ড Undo (তারপর সার্ভারে), হোভারে সারির বোতাম, ফিল্টার, ঘন তালিকা,
 *      পড়ার পাতা ডানে বা নিচে, প্যানেল টেনে চওড়া, মসৃণ স্ক্রল; পছন্দ ~/.config/rozmail/ui.conf, পিন pins.txt।
 *      আগের মেনুর সব কিছু "…" বোতাম আর F10-এ; সব শর্টকাট আগের মতো।
 * 2.1 (ভাগ ২): Calendar (calendar.c) — বাঁয়ের সারিতে আইকন, Day/Week/Month, appointment-এর কার্ড, reminder
 *      (`--tray` দেখে, `--remind UID START` ছোট জানালা + শব্দ), .ics import/export, মেইলের আমন্ত্রণে
 *      Accept/Tentative/Decline (আয়োজককে METHOD:REPLY), ওপরে পরের appointment, `rozmail --calendar`।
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
#include <sys/wait.h>
#include <rozos.h>
#include <rozui.h>
#include <rozgfx.h>
#include "mailcore.h"
#include "rmgfx.h"                /* 2.0: মসৃণ আঁকা, আইকন, থিমের রং */
#include "calendar.h"              /* 2.0 ভাগ ২: Calendar */

#define APP        "rozmail"
#define VERSION    "2.0"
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
        {   /* 2.0 ভাগ ২: appointment-এর reminder — ছোট জানালা আর শব্দ */
            struct cal_ev ev;
            long os;
            if (cal_reminder_due(now, &ev, &os) && fork() == 0) {
                char a[24];
                snprintf(a, sizeof a, "%ld", os);
                execl(SELF_BIN, SELF_BIN, "--remind", ev.uid, a, (char *)NULL);
                _exit(127);
            }
            while (waitpid(-1, NULL, WNOHANG) > 0) { }
        }
        sleep(5);
    }
}

/* ====================================================================== */
/*  জানালার সাধারণ জিনিস                                                    */
/* ====================================================================== */
static gfx_font *g_font, *g_small, *g_big, *g_mono;
static char g_status[300];

/* ধাপ ৩১গ-এর রং — 2.0: চালু থিম থেকে (rmgfx.c-র rm_palette_update), তিন থিমেই মেলে */
#define C_LIST     P.list
#define C_FOLDERS  P.pane
#define C_HOVER    P.hover
#define C_SEL      P.sel
#define C_LINE     P.line
#define C_TEXT     P.text
#define C_TEXT2    P.text2
#define C_DIM      P.dim
#define C_ACCENT   P.accent
#define C_PAGE     P.page
#define C_CHIP     P.chip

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
enum { J_NONE, J_START, J_SELECT, J_MORE, J_BODY, J_DELETE, J_SEEN, J_SEARCH, J_SETUP, J_UNSEEN, J_PART, J_FULL,
       J_FLAG, J_PREVIEW };          /* 2.0: flag, তালিকার দ্বিতীয় লাইন */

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
    long *suid;                  /* 2.0: J_PREVIEW — uid আর লাইন */
    char (*snip)[160];
    int nsnip;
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

static void preview_cb(long uid, const char *snip, void *ctx)
{
    struct result *r = (struct result *)ctx;
    long *nu = (long *)realloc(r->suid, sizeof(long) * (size_t)(r->nsnip + 1));
    char (*ns)[160];
    if (!nu) return;
    r->suid = nu;
    ns = (char (*)[160])realloc(r->snip, sizeof(*ns) * (size_t)(r->nsnip + 1));
    if (!ns) return;
    r->snip = ns;
    r->suid[r->nsnip] = uid;
    snprintf(r->snip[r->nsnip], 160, "%s", snip);
    r->nsnip++;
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
    case J_FLAG: {               /* 2.0: flag দেওয়া/সরানো */
        if (strcmp(im->selected, j->folder) && imap_select(im, j->folder) < 0) break;
        if (imap_set_flag_set(im, j->set, "\\Flagged", j->flag) < 0) break;
        r->set = strdup(j->set);
        return 0;
    }
    case J_PREVIEW:              /* 2.0: তালিকার দ্বিতীয় লাইন */
        if (strcmp(im->selected, j->folder) && imap_select(im, j->folder) < 0) break;
        if (imap_previews(im, j->set, preview_cb, r) < 0) break;
        r->set = strdup(j->set);
        return 0;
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
    if (r && !r->set && j->set) r->set = strdup(j->set);     /* 2.0: ব্যর্থ হলেও কোনগুলো ছিল */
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
static int g_nfolders, g_fsel = -1;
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
static void open_message(int i);
static void index_save(void);
static void view_clear(void);
static void snip_load(void);
static int g_prev_busy;            /* 2.0: পেছনে লাইন আনা চলছে (2 = ব্যর্থ, পরের refresh পর্যন্ত থামা) */
static float g_lsc, g_rsc;         /* 2.0: তালিকা / পড়ার পাতার মসৃণ স্ক্রল (px, এখনকার) */
static int g_lsc_t, g_rsc_t;       /* লক্ষ্য */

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
    snip_load();                                     /* 2.0 */
    g_prev_busy = 0;
    g_lsc = 0; g_lsc_t = 0;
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


/* ---------- rozmail 2.0: নতুন চেহারার অবস্থা ---------- */
static struct {
    int fw, lw, lh;              /* ফোল্ডার প্যানেলের চওড়া, তালিকার চওড়া (পাশে) / উচ্চতা (নিচে পড়ার পাতা হলে) */
    int pane, readpos;           /* ফোল্ডার প্যানেল দেখানো; পড়ার পাতা 0 ডানে, 1 নিচে */
    int compact, focused, group; /* ঘন তালিকা, Focused/Other, তারিখে দল */
} g_ui = { 230, 420, 320, 1, 0, 0, 1, 1 };
static char g_favs[16][256];     /* Favorites (ফোল্ডারের raw নাম) */
static int g_nfav = -1;          /* -1 = এখনো ঠিক করা হয়নি → Inbox, Sent, Drafts */
static int g_fav_open = 1, g_acct_open = 1;
static int g_filter;             /* 0 সব, 1 না-পড়া, 2 flag, 3 অ্যাটাচমেন্ট */
static unsigned g_grp_closed;    /* বন্ধ করা দল (বিট) */

struct pin { char folder[256]; long uid; };
static struct pin *g_pins;       /* পিন করা মেইল (শুধু এই কম্পিউটারে) */
static int g_npins;

struct snip { long uid; char s[160]; };
static struct snip *g_snips;     /* তালিকার দ্বিতীয় লাইন (এখনকার ফোল্ডারের) */
static int g_nsnips, g_snipcap;

static struct job g_q[16];       /* কাজের সারি: আগেরটা চলার সময় এলে পরে */
static char g_qwhat[16][80];
static int g_nq;

static struct {                  /* শেষ মোছা/সরানো — ৬ সেকেন্ড Undo করা যায়, তারপর সার্ভারে */
    int on, kind;
    struct job j;
    long until;
} g_undo;
static long g_toast_until;
static char g_toast[200];
static int g_toast_undo;

static void conf_path(char *out, size_t size, const char *name) { snprintf(out, size, "%s/%s", mc_config_dir(), name); }

static void ui_conf_load(void)
{
    char path[600], line[400];
    FILE *f;
    conf_path(path, sizeof(path), "ui.conf");
    f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *v = strchr(line, '=');
        line[strcspn(line, "\r\n")] = '\0';
        if (!v) continue;
        *v++ = '\0';
        if (!strcmp(line, "fw")) g_ui.fw = atoi(v);
        else if (!strcmp(line, "lw")) g_ui.lw = atoi(v);
        else if (!strcmp(line, "lh")) g_ui.lh = atoi(v);
        else if (!strcmp(line, "pane")) g_ui.pane = atoi(v);
        else if (!strcmp(line, "readpos")) g_ui.readpos = atoi(v);
        else if (!strcmp(line, "compact")) g_ui.compact = atoi(v);
        else if (!strcmp(line, "focused")) g_ui.focused = atoi(v);
        else if (!strcmp(line, "group")) g_ui.group = atoi(v);
        else if (!strcmp(line, "fav") && g_nfav < 16) {
            if (g_nfav < 0) g_nfav = 0;
            if (*v) snprintf(g_favs[g_nfav++], sizeof(g_favs[0]), "%s", v);
        }
    }
    fclose(f);
}

static void ui_conf_save(void)
{
    char path[600], tmp[620];
    FILE *f;
    int i;
    mkdir_p(mc_config_dir());
    conf_path(path, sizeof(path), "ui.conf");
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "fw=%d\nlw=%d\nlh=%d\npane=%d\nreadpos=%d\ncompact=%d\nfocused=%d\ngroup=%d\n",
            g_ui.fw, g_ui.lw, g_ui.lh, g_ui.pane, g_ui.readpos, g_ui.compact, g_ui.focused, g_ui.group);
    if (g_nfav == 0) fprintf(f, "fav=\n");                   /* খালি রাখা হয়েছে (ডিফল্টে ফেরে না) */
    for (i = 0; i < g_nfav; i++) fprintf(f, "fav=%s\n", g_favs[i]);
    fclose(f);
    rename(tmp, path);
}

/* ---------- পিন ---------- */
static void pins_load(void)
{
    char path[600], line[400];
    FILE *f;
    conf_path(path, sizeof(path), "pins.txt");
    f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *t = strchr(line, '\t');
        struct pin *np;
        if (!t) continue;
        *t++ = '\0';
        np = (struct pin *)realloc(g_pins, sizeof(*np) * (size_t)(g_npins + 1));
        if (!np) break;
        g_pins = np;
        snprintf(g_pins[g_npins].folder, sizeof(g_pins[0].folder), "%s", line);
        g_pins[g_npins++].uid = atol(t);
    }
    fclose(f);
}

static void pins_save(void)
{
    char path[600];
    FILE *f;
    int i;
    mkdir_p(mc_config_dir());
    conf_path(path, sizeof(path), "pins.txt");
    f = fopen(path, "w");
    if (!f) return;
    for (i = 0; i < g_npins; i++) fprintf(f, "%s\t%ld\n", g_pins[i].folder, g_pins[i].uid);
    fclose(f);
}

static int pin_index(const char *folder, long uid)
{
    int i;
    for (i = 0; i < g_npins; i++) if (g_pins[i].uid == uid && !strcmp(g_pins[i].folder, folder)) return i;
    return -1;
}

static int is_pinned(long uid) { return pin_index(g_folder, uid) >= 0; }

static void pin_set(long uid, int on)
{
    int i = pin_index(g_folder, uid);
    if (on && i < 0) {
        struct pin *np = (struct pin *)realloc(g_pins, sizeof(*np) * (size_t)(g_npins + 1));
        if (!np) return;
        g_pins = np;
        snprintf(g_pins[g_npins].folder, sizeof(g_pins[0].folder), "%s", g_folder);
        g_pins[g_npins++].uid = uid;
    } else if (!on && i >= 0) {
        memmove(g_pins + i, g_pins + i + 1, sizeof(*g_pins) * (size_t)(g_npins - i - 1));
        g_npins--;
    }
}

/* ---------- তালিকার দ্বিতীয় লাইন (মেইলের শুরু) ---------- */
static const char *snip_find(long uid)
{
    int i;
    for (i = 0; i < g_nsnips; i++) if (g_snips[i].uid == uid) return g_snips[i].s;
    return NULL;
}

static void snip_put(long uid, const char *s, int save)
{
    int i;
    for (i = 0; i < g_nsnips; i++) if (g_snips[i].uid == uid) break;
    if (i == g_nsnips) {
        if (g_nsnips >= g_snipcap) {
            int nc = g_snipcap ? g_snipcap * 2 : 256;
            struct snip *ns = (struct snip *)realloc(g_snips, sizeof(*ns) * (size_t)nc);
            if (!ns) return;
            g_snips = ns;
            g_snipcap = nc;
        }
        g_nsnips++;
    }
    g_snips[i].uid = uid;
    snprintf(g_snips[i].s, sizeof(g_snips[0].s), "%s", s);
    if (save) {
        char dir[600], path[700];
        FILE *f;
        cache_folder(g_folder, dir, sizeof(dir));
        mkdir_p(dir);
        snprintf(path, sizeof(path), "%s/snip.txt", dir);
        if ((f = fopen(path, "a")) != NULL) { fprintf(f, "%ld\t%s\n", uid, g_snips[i].s); fclose(f); }
    }
}

static void snip_load(void)
{
    char dir[600], path[700], line[400];
    FILE *f;
    g_nsnips = 0;
    cache_folder(g_folder, dir, sizeof(dir));
    snprintf(path, sizeof(path), "%s/snip.txt", dir);
    f = fopen(path, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *t = strchr(line, '\t');
        if (!t) continue;
        *t++ = '\0';
        t[strcspn(t, "\n")] = '\0';
        snip_put(atol(line), t, 0);
    }
    fclose(f);
}

/* ---------- কাজের সারি ---------- */
static void queue_job(struct job *j, const char *what)
{
    if (!g_busy && !g_nq && start_job(j, what) == 0) return;
    if (g_nq >= 16) { free(j->set); j->set = NULL; snprintf(g_status, sizeof(g_status), "Too many jobs waiting - try again."); return; }
    g_q[g_nq] = *j;
    j->set = NULL;
    snprintf(g_qwhat[g_nq], sizeof(g_qwhat[0]), "%s", what);
    g_nq++;
}

static void preview_request(void);

static void pump_queue(void)
{
    if (g_busy) return;
    if (g_nq) {
        struct job j = g_q[0];
        char what[80];
        snprintf(what, sizeof(what), "%s", g_qwhat[0]);
        memmove(g_q, g_q + 1, sizeof(g_q[0]) * (size_t)(g_nq - 1));
        memmove(g_qwhat, g_qwhat + 1, sizeof(g_qwhat[0]) * (size_t)(g_nq - 1));
        g_nq--;
        start_job(&j, what);
        return;
    }
    preview_request();                                   /* কিছু না থাকলে পেছনে লাইন আনা */
}

static void rehide(void)              /* সার্ভারে এখনো যাওয়া হয়নি এমন মোছা/সরানো আবার লুকানো */
{
    int i, k;
    for (i = 0; i < g_nhdrs; i++) {
        if (g_undo.on && !strcmp(g_undo.j.folder, g_folder) && uid_in_set(g_hdrs[i].uid, g_undo.j.set)) g_hdrs[i].hidden = 1;
        for (k = 0; k < g_nq; k++)
            if (g_q[k].type == J_DELETE && !strcmp(g_q[k].folder, g_folder) && uid_in_set(g_hdrs[i].uid, g_q[k].set)) g_hdrs[i].hidden = 1;
    }
}

static void toast(const char *msg, int with_undo)
{
    snprintf(g_toast, sizeof(g_toast), "%s", msg);
    g_toast_until = gfx_ticks_ms() + (with_undo ? 6000 : 3500);
    g_toast_undo = with_undo;
}

static void commit_undo(void)
{
    if (!g_undo.on) return;
    g_undo.on = 0;
    queue_job(&g_undo.j, g_undo.kind == 0 ? "Deleting" : g_undo.kind == 1 ? "Archiving" : g_undo.kind == 2 ? "Moving to Junk" : "Moving");
}

static void undo_last(void)
{
    int i, first = -1;
    if (!g_undo.on) { snprintf(g_status, sizeof(g_status), "Nothing to undo."); return; }
    if (!strcmp(g_undo.j.folder, g_folder))
        for (i = 0; i < g_nhdrs; i++)
            if (uid_in_set(g_hdrs[i].uid, g_undo.j.set)) { g_hdrs[i].hidden = 0; if (first < 0) first = i; }
    free(g_undo.j.set);
    g_undo.j.set = NULL;
    g_undo.on = 0;
    g_toast_until = 0;
    if (first >= 0) { g_hsel = first; open_message(first); }
    toast("Undone.", 0);
}

/* ধাপের পরের দেখানো মেইল (লুকানোগুলো বাদ) — দেখানো ক্রমে */
static int *g_vw, g_nv, g_vcap, g_tab;           /* ধাপ ৩৩গ: দেখানো তালিকা (g_hdrs-এর সূচক); g_tab 0 Focused, 1 Other */
static void build_view(void);

/* মোছা (0), Archive (1), Junk (2), অন্য ফোল্ডারে (3), Junk নয় → Inbox (4) — set NULL = বাছাই করাগুলো */
static void act_move(int kind, const char *dest_raw, char *set)
{
    const char *role = role_of(g_folder), *dest = NULL;
    int n = 0, i, next = -1, pos = -1;
    char lbl[200];
    struct job j;
    if (!set) set = marked_set(&n);
    else for (i = 0; i < g_nhdrs; i++) if (uid_in_set(g_hdrs[i].uid, set)) n++;
    if (!set || !n) { free(set); return; }
    if (kind == 0) dest = strcmp(role, "trash") ? folder_by_role("trash") : NULL;
    else if (kind == 1) {
        dest = folder_by_role("archive");
        if (!dest) dest = folder_by_role("all");                 /* Gmail: All Mail-এ সরানো = Archive */
        if (!dest) for (i = 0; i < g_nfolders; i++) if (!strcasecmp(g_folders[i].name, "Archive")) dest = g_folders[i].raw;
        if (!dest) { snprintf(g_status, sizeof(g_status), "This account has no Archive folder."); free(set); return; }
    } else if (kind == 2) {
        dest = folder_by_role("junk");
        if (!dest) { snprintf(g_status, sizeof(g_status), "This account has no Junk folder."); free(set); return; }
    } else if (kind == 4) dest = folder_by_role("inbox") ? folder_by_role("inbox") : "INBOX";
    else dest = dest_raw;
    if (dest && !strcmp(dest, g_folder)) { free(set); return; }
    memset(&j, 0, sizeof(j));
    j.type = J_DELETE;
    j.uid = atol(set);
    j.set = set;
    j.action = kind;
    snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
    if (dest) snprintf(j.dest, sizeof(j.dest), "%s", dest);
    if (kind == 0 && !dest) {                                  /* Trash-এ (বা Trash নেই): একেবারে — Undo নেই */
        char q[80];
        snprintf(q, sizeof q, n > 1 ? "Delete these %d messages for ever?" : "Delete this message for ever?", n);
        if (ui_msgbox("rozmail", q, UI_MB_YESNO | UI_MB_QUESTION) != UI_YES) { free(set); return; }
        for (i = 0; i < g_nhdrs; i++) if (uid_in_set(g_hdrs[i].uid, set)) g_hdrs[i].hidden = 1;
        queue_job(&j, "Deleting");
    } else {
        commit_undo();                                         /* আগেরটা এবার সার্ভারে */
        build_view();
        for (i = 0; i < g_nv; i++) if (g_vw[i] == g_hsel) pos = i;
        for (i = 0; i < g_nhdrs; i++) if (uid_in_set(g_hdrs[i].uid, set)) { g_hdrs[i].hidden = 1; g_hdrs[i].marked = 0; }
        for (i = pos + 1; pos >= 0 && i < g_nv; i++) if (!g_hdrs[g_vw[i]].hidden) { next = g_vw[i]; break; }
        for (i = pos - 1; next < 0 && i >= 0; i--) if (!g_hdrs[g_vw[i]].hidden) { next = g_vw[i]; break; }
        g_undo.on = 1;
        g_undo.kind = kind;
        g_undo.j = j;
        g_undo.until = gfx_ticks_ms() + 6000;
        if (kind == 3 || kind == 4) {
            const char *dn = dest;
            for (i = 0; i < g_nfolders; i++) if (!strcmp(g_folders[i].raw, dest)) dn = g_folders[i].name;
            if (n == 1) snprintf(lbl, sizeof(lbl), "Moved to %s", dn);
            else snprintf(lbl, sizeof(lbl), "%d messages moved to %s", n, dn);
        } else
            snprintf(lbl, sizeof(lbl), "%d message%s %s", n, n > 1 ? "s" : "",
                     kind == 0 ? "deleted" : kind == 1 ? "archived" : "moved to Junk");
        toast(lbl, 1);
        if (g_hsel >= 0 && g_hsel < g_nhdrs && g_hdrs[g_hsel].hidden) {
            view_clear();
            g_hsel = next;
            if (next >= 0) open_message(next);
        }
    }
}

static void act_flag(char *set)
{
    int i, n = 0, any_off = 0;
    struct job j;
    if (!set) set = marked_set(&n);
    if (!set) return;
    for (i = 0; i < g_nhdrs; i++) if (uid_in_set(g_hdrs[i].uid, set) && !g_hdrs[i].flagged) any_off = 1;
    for (i = 0; i < g_nhdrs; i++) if (uid_in_set(g_hdrs[i].uid, set)) g_hdrs[i].flagged = any_off;
    memset(&j, 0, sizeof(j));
    j.type = J_FLAG;
    j.uid = atol(set);
    j.set = set;
    j.flag = any_off;
    snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
    index_save();
    queue_job(&j, any_off ? "Flagging" : "Removing the flag");
}

static void act_seen(char *set)
{
    int i, n = 0, any_unseen = 0;
    struct job j;
    if (!set) set = marked_set(&n);
    if (!set) return;
    for (i = 0; i < g_nhdrs; i++) if (uid_in_set(g_hdrs[i].uid, set) && !g_hdrs[i].seen) any_unseen = 1;
    for (i = 0; i < g_nhdrs; i++) if (uid_in_set(g_hdrs[i].uid, set)) g_hdrs[i].seen = any_unseen;
    memset(&j, 0, sizeof(j));
    j.type = J_SEEN;
    j.uid = atol(set);
    j.set = set;
    j.flag = any_unseen;
    j.action = any_unseen;
    snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
    index_save();
    queue_job(&j, any_unseen ? "Marking as read" : "Marking as unread");
}

static void act_pin(char *set)
{
    int i, n = 0, any_off = 0;
    if (!set) set = marked_set(&n);
    if (!set) return;
    for (i = 0; i < g_nhdrs; i++) if (uid_in_set(g_hdrs[i].uid, set) && !is_pinned(g_hdrs[i].uid)) any_off = 1;
    for (i = 0; i < g_nhdrs; i++) if (uid_in_set(g_hdrs[i].uid, set)) pin_set(g_hdrs[i].uid, any_off);
    pins_save();
    free(set);
    toast(any_off ? "Pinned to the top of the list." : "Unpinned.", 0);
}

/* পেছনে: তালিকায় দেখানো মেইলের লাইন যেগুলো এখনো নেই (২০টা করে) */
static void preview_request(void)
{
    struct mbuf b = { 0 };
    struct job j;
    int i, n = 0;
    if (g_busy || g_nq || g_prev_busy || !g_have_acct || g_setup || !g_im.s) return;
    build_view();
    for (i = 0; i < g_nv && n < 20; i++) {
        const struct mc_header *h = &g_hdrs[g_vw[i]];
        if (h->hidden || snip_find(h->uid)) continue;
        mb_printf(&b, "%s%ld", n ? "," : "", h->uid);
        n++;
    }
    if (!n) return;
    memset(&j, 0, sizeof(j));
    j.type = J_PREVIEW;
    j.set = mb_take(&b);
    snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
    g_prev_busy = 1;
    if (start_job(&j, "Loading previews") < 0) g_prev_busy = 0;
}

static void apply_result(struct result *r)
{
    char d[40];
    g_busy = 0;
    if (!r) { snprintf(g_status, sizeof(g_status), "Out of memory."); return; }
    if (r->unseen >= 0) { g_unseen = r->unseen; write_panel(g_unseen); }
    if (r->type == J_PREVIEW) g_prev_busy = r->ok ? 0 : 2;   /* 2.0: ব্যর্থ হলে পরের refresh পর্যন্ত থামা */
    if (!r->ok) {
        if (r->type != J_PREVIEW) snprintf(g_status, sizeof(g_status), "%s", r->err);
        if (r->type == J_SETUP) ui_msgbox("rozmail - setup", r->err, UI_MB_OK | UI_MB_ERROR);
        if (r->type == J_FLAG || r->type == J_SEEN || r->type == J_DELETE) {   /* 2.0: আগে থেকে লুকানো মেইল ফেরানো, ভুল জানানো */
            int i;
            for (i = 0; i < g_nhdrs; i++) if (r->type == J_DELETE && uid_in_set(g_hdrs[i].uid, r->set)) g_hdrs[i].hidden = 0;
            toast(r->err, 0);
        }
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
        if (g_uidvalidity && r->uidvalidity != g_uidvalidity) {   /* 2.0: uid-গুলো নতুন — পুরোনো লাইন বাতিল */
            char dir[600], path[700];
            cache_folder(g_folder, dir, sizeof(dir));
            snprintf(path, sizeof(path), "%s/snip.txt", dir);
            unlink(path);
            g_nsnips = 0;
        }
        free(g_hdrs);
        g_hdrs = r->hdrs; g_nhdrs = r->nhdrs; r->hdrs = NULL;
        g_exists = r->exists; g_uidvalidity = r->uidvalidity;
        g_searching = 0;
        g_hsel = -1;
        for (i = 0; i < g_nhdrs; i++) if (g_hdrs[i].uid == keep) g_hsel = i;
        rehide();                                             /* 2.0: Undo-র অপেক্ষায় থাকা মোছা */
        if (g_prev_busy == 2) g_prev_busy = 0;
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
        rehide();
        snprintf(g_status, sizeof(g_status), "Showing %d of %ld", g_nhdrs, g_exists);
        break;
    }
    case J_SEARCH:
        free(g_hdrs);
        g_hdrs = r->hdrs; g_nhdrs = r->nhdrs; r->hdrs = NULL;
        g_hsel = -1; g_htop = 0;
        g_searching = 1;
        rehide();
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
        if (!snip_find(r->uid) && g_view.text && strcmp(r->folder, g_folder) == 0) {   /* 2.0: পড়া মেইলের লাইন */
            char sn[160];
            const char *p = g_view.text;
            size_t o = 0;
            int sp = 0;
            for (; *p && o + 5 < sizeof(sn); p++) {
                if ((unsigned char)*p <= ' ') { sp = o > 0; continue; }
                if (sp) { sn[o++] = ' '; sp = 0; }
                sn[o++] = *p;
            }
            while (o > 0 && ((unsigned char)sn[o - 1] & 0xC0) == 0x80) o--;
            if (o > 0 && ((unsigned char)sn[o - 1] & 0xC0) == 0xC0) o--;
            sn[o] = '\0';
            snip_put(r->uid, sn, 1);
        }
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
    case J_DELETE: {             /* 2.0: সারি আগেই লুকানো — এখন সত্যিই বাদ; বাছাই একই মেইলে থাকে */
        int i, n = 0;
        long keep = g_hsel >= 0 && g_hsel < g_nhdrs ? g_hdrs[g_hsel].uid : 0;
        if (strcmp(r->folder, g_folder)) break;
        for (i = 0; i < g_nhdrs; i++)
            if (uid_in_set(g_hdrs[i].uid, r->set)) {
                if (g_view_uid == g_hdrs[i].uid) view_clear();
                memmove(g_hdrs + i, g_hdrs + i + 1, sizeof(*g_hdrs) * (size_t)(g_nhdrs - i - 1));
                g_nhdrs--;
                if (g_exists > 0) g_exists--;
                i--;
                n++;
            }
        g_hsel = -1;
        for (i = 0; i < g_nhdrs; i++) if (keep && g_hdrs[i].uid == keep) g_hsel = i;
        index_save();
        snprintf(g_status, sizeof(g_status), r->action == 1 ? "Archived %d." : r->action == 2 ? "Moved %d to Junk." :
                 r->action >= 3 ? "Moved %d." : (n > 1 ? "Deleted %d messages." : "Deleted."), n);
        break;
    }
    case J_FLAG:
        break;
    case J_PREVIEW: {
        int i;
        const char *p;
        if (strcmp(r->folder, g_folder)) break;
        for (i = 0; i < r->nsnip; i++) snip_put(r->suid[i], r->snip[i], 1);
        for (p = r->set; p && *p; ) {                      /* সার্ভারে নেই — আবার চাওয়া নয় */
            long uid = atol(p);
            if (!snip_find(uid)) snip_put(uid, "", 0);
            p = strchr(p, ',');
            if (p) p++;
        }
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
    free(r->suid); free(r->snip);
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

/* 2.0: মোছা Undo-সহ (act_move); Trash-এ থাকলে আগের মতো জিজ্ঞেস করে একেবারে */
static void delete_selected(void) { if (g_hsel >= 0 && g_hsel < g_nhdrs) act_move(0, NULL, NULL); }

/* 2.0: সাথে সাথে দেখায়, সার্ভারে সারিতে (আগে কাজ চললে চাপ হারাত) */
static void toggle_seen(void) { if (g_hsel >= 0 && g_hsel < g_nhdrs) act_seen(NULL); }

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
       M_COPY, M_SAVEALL, M_SEARCH, M_HELP, M_ABOUT, M_PREFS_NONE,
       M_ARCHIVE, M_JUNK, M_MOVE, M_FLAG, M_PIN, M_UNDO, M_PANE, M_MENU };     /* 2.0 */

/* 2.0: আগের File/Mail/Help মেনুর সব কিছু এক মেনুতে — ribbon-এর "…" আর F10 */
static const struct ui_menuitem MI_ALL[] = {
    { "New message", "Ctrl+N", M_NEW }, { "Check for mail", "F5", M_REFRESH }, { "-", NULL, 0 },
    { "Reply", "Ctrl+R", M_REPLY }, { "Reply all", "Ctrl+E", M_REPLYALL }, { "Forward", "Ctrl+L", M_FORWARD }, { "-", NULL, 0 },
    { "Delete", "Del", M_DELETE }, { "Archive", "Backspace", M_ARCHIVE }, { "Move to...", NULL, M_MOVE },
    { "Report junk / Not junk", NULL, M_JUNK }, { "Mark read / unread", "Ctrl+U", M_SEEN }, { "Flag / unflag", "Insert", M_FLAG },
    { "Pin / unpin", NULL, M_PIN }, { "Undo", "Ctrl+Z", M_UNDO }, { "-", NULL, 0 },
    { "Copy the text", "Ctrl+C", M_COPY }, { "Save all attachments", NULL, M_SAVEALL }, { "Search...", "Ctrl+F", M_SEARCH },
    { "-", NULL, 0 }, { "Account settings...", NULL, M_ACCOUNT }, { "rozmail help", "F1", M_HELP }, { "About rozmail", NULL, M_ABOUT },
    { "-", NULL, 0 }, { "Quit", "Ctrl+Q", M_QUIT }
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

/* ====================================================================== */
/*  rozmail 2.0: নতুন চেহারা — আইকনের সারি, খোঁজা, ribbon, কার্ড, avatar, দল, মসৃণ স্ক্রল    */
/* ====================================================================== */
#define RAIL   52                 /* বাঁয়ের আইকনের সারি */
#define TOPH   46                 /* খোঁজার সারি */
#define TABH   32                 /* Home / View / Help */
#define TBH    46                 /* ribbon-এর কার্ড */
#define SBH    24                 /* নিচের অবস্থা-বার */

static gfx_font *g_bold, *g_sbold;           /* মোটা (Inter SemiBold; না থাকলে দুবার আঁকা) */
static int g_rtab;                           /* ribbon: 0 Home, 1 View, 2 Help */
static int g_drag;                           /* টানা: 1 ফোল্ডার|তালিকা, 2 তালিকা|পাতা, 3 তালিকা/পাতা (নিচে) */
static int g_sdrag;                          /* তালিকার স্ক্রলবার টানা */
static int g_fsc;                            /* ফোল্ডার প্যানেলের স্ক্রল (px) */
static int g_list_h = 400;                   /* তালিকার দৃশ্যমান উচ্চতা (কী দিয়ে নামার জন্য) */

static int gap(void) { return P.classic ? 0 : 6; }

static void text_bold(gfx_surface *S, gfx_font *bf, gfx_font *rf, int x, int y, const char *s, uint32_t c)
{
    if (bf) gfx_text(S, bf, x, y, s, c);
    else { gfx_text(S, rf, x, y, s, c); gfx_text(S, rf, x + 1, y, s, c); }
}

/* কার্ড: Modern-এ নরম ছায়া + গোল কোণ, Classic-এ সমতল + রেখা */
static void card(gfx_surface *S, int x, int y, int w, int h, uint32_t c)
{
    if (P.classic) { gfx_fill_rect(S, x, y, w, h, c); gfx_rect(S, x, y, w, h, P.line); return; }
    rm_shadow(S, x, y + 1, w, h, 8, 4, P.dark ? 70 : 22);
    rm_fill_rrect(S, x, y, w, h, 8, c);
}

/* ---------- Focused / Other (ধাপ ৩৩গ) ---------- */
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


static int use_tabs(void) { return g_ui.focused && !g_searching && !strcmp(role_of(g_folder), "inbox"); }

/* তারিখের দল: 0 Pinned, 1 Today, 2 Yesterday, 3 This week, 4 Last week, 5 This month, 6 Older */
static const char *const GRP[] = { "Pinned", "Today", "Yesterday", "This week", "Last week", "This month", "Older" };
static int group_of(const struct mc_header *m)
{
    long off = mc_local_offset(), now = (long)time(NULL) + off, t = m->date + off;
    long day0 = now - now % 86400, d;
    time_t tt = (time_t)now;
    struct tm a, b;
    if (is_pinned(m->uid)) return 0;
    if (!g_ui.group || g_searching) return 1;
    if (t >= day0) return 1;
    if (t >= day0 - 86400) return 2;
    gmtime_r(&tt, &a);
    d = day0 - (long)a.tm_wday * 86400;                 /* এই সপ্তাহের রবিবার */
    if (t >= d) return 3;
    if (t >= d - 7 * 86400) return 4;
    tt = (time_t)t;
    gmtime_r(&tt, &b);
    if (a.tm_year == b.tm_year && a.tm_mon == b.tm_mon) return 5;
    return 6;
}

static int pass_filter(const struct mc_header *m)
{
    if (m->hidden) return 0;
    if (g_filter == 1 && m->seen) return 0;
    if (g_filter == 2 && !m->flagged) return 0;
    if (g_filter == 3 && !m->attach) return 0;
    if (use_tabs() && is_other(m) != g_tab) return 0;
    return 1;
}

/* তালিকার জিনিস: দলের মাথা বা মেইল; g_vw = দেখানো মেইল (কী আর Shift-বাছাইয়ের ক্রম) */
struct litem { int kind, k, grp, y, h; };     /* kind 0 মাথা, 1 মেইল, 2 "আরও পুরোনো" */
static struct litem *g_it;
static int g_nit, g_itcap, g_total_h;

static int row_h(void) { return g_ui.compact ? 54 : 78; }

static void push_item(int kind, int k, int grp, int h)
{
    if (g_nit >= g_itcap) {
        int nc = g_itcap ? g_itcap * 2 : 256;
        struct litem *ni = (struct litem *)realloc(g_it, sizeof(*ni) * (size_t)nc);
        if (!ni) return;
        g_it = ni;
        g_itcap = nc;
    }
    g_it[g_nit].kind = kind; g_it[g_nit].k = k; g_it[g_nit].grp = grp;
    g_it[g_nit].y = g_total_h; g_it[g_nit].h = h;
    g_total_h += h;
    g_nit++;
}

static void build_view(void)
{
    int k, gi, cnt[7] = { 0 };
    if (g_vcap < g_nhdrs + 1) {
        int *nv = realloc(g_vw, sizeof(int) * (size_t)(g_nhdrs + 64));
        if (!nv) return;
        g_vw = nv;
        g_vcap = g_nhdrs + 64;
    }
    g_nv = 0; g_nit = 0; g_total_h = 0;
    for (k = 0; k < g_nhdrs; k++) if (pass_filter(&g_hdrs[k])) cnt[group_of(&g_hdrs[k])]++;
    for (gi = 0; gi < 7; gi++) {
        int show_head = cnt[gi] && (g_ui.group || gi == 0) && !g_searching;
        if (!cnt[gi]) continue;
        if (show_head) push_item(0, -1, gi, 34);
        if (show_head && (g_grp_closed & (1u << gi))) continue;
        for (k = 0; k < g_nhdrs; k++)
            if (pass_filter(&g_hdrs[k]) && group_of(&g_hdrs[k]) == gi) {
                g_vw[g_nv++] = k;
                push_item(1, k, gi, row_h());
            }
    }
    if (!g_searching && g_nhdrs > 0 && g_nhdrs < g_exists) push_item(2, -1, 0, 48);
}

static int view_pos(int k)
{
    int i;
    for (i = 0; i < g_nv; i++) if (g_vw[i] == k) return i;
    return -1;
}

static void ensure_visible(int k)              /* কী দিয়ে সরলে বাছাই দেখা যায় */
{
    int i;
    for (i = 0; i < g_nit; i++)
        if (g_it[i].kind == 1 && g_it[i].k == k) {
            if (g_it[i].y < g_lsc_t) g_lsc_t = g_it[i].y - (i > 0 && g_it[i - 1].kind == 0 ? 34 : 0);
            if (g_it[i].y + g_it[i].h > g_lsc_t + g_list_h) g_lsc_t = g_it[i].y + g_it[i].h - g_list_h;
            if (g_lsc_t < 0) g_lsc_t = 0;
            return;
        }
}

/* একটা মেইলের uid সেট (হোভারের বোতাম শুধু সেই মেইলে) */
static char *one_set(long uid)
{
    char *s = (char *)malloc(24);
    if (s) snprintf(s, 24, "%ld", uid);
    return s;
}

static int choose_folder(int x, int y)     /* "Move to" — ফোল্ডারের মেনু; ফেরত g_folders-এর সূচক */
{
    struct ui_menuitem M[40];
    int map[40], n = 0, i, c;
    for (i = 0; i < g_nfolders && n < 40; i++) {
        if (g_folders[i].noselect || !strcmp(g_folders[i].raw, g_folder)) continue;
        M[n].label = g_folders[i].name; M[n].shortcut = NULL; M[n].id = n + 1;
        map[n++] = i;
    }
    if (!n) return -1;
    c = ui_popup_menu(M, n, x, y);
    return c > 0 ? map[c - 1] : -1;
}

static void row_menu(ui_ctx *u, int k)
{
    struct ui_menuitem R[] = {
        { "Reply", NULL, M_REPLY }, { "Reply all", NULL, M_REPLYALL }, { "Forward", NULL, M_FORWARD }, { "-", NULL, 0 },
        { "Mark read / unread", NULL, M_SEEN }, { "Flag / unflag", NULL, M_FLAG }, { "Pin / unpin", NULL, M_PIN }, { "-", NULL, 0 },
        { "Archive", NULL, M_ARCHIVE }, { "Move to...", NULL, M_MOVE }, { "Report junk / Not junk", NULL, M_JUNK }, { "Delete", NULL, M_DELETE }
    };
    int c, j;
    if (!g_hdrs[k].marked) for (j = 0; j < g_nhdrs; j++) g_hdrs[j].marked = 0;   /* বাছাইয়ের বাইরে = শুধু এটা */
    g_hsel = k;
    open_message(k);
    c = ui_popup_menu(R, 12, u->mx, u->my);
    switch (c) {
    case M_SEEN: act_seen(NULL); break;
    case M_FLAG: act_flag(NULL); break;
    case M_PIN: act_pin(NULL); break;
    case M_DELETE: act_move(0, NULL, NULL); break;
    case M_ARCHIVE: act_move(1, NULL, NULL); break;
    case M_JUNK: act_move(strcmp(role_of(g_folder), "junk") ? 2 : 4, NULL, NULL); break;
    case M_MOVE: { int f = choose_folder(u->mx, u->my); if (f >= 0) act_move(3, g_folders[f].raw, NULL); break; }
    case M_REPLY: compose(1); break;
    case M_REPLYALL: compose(2); break;
    case M_FORWARD: compose(3); break;
    }
}

static void row_click(ui_ctx *u, int k)
{
    int j;
    u->focus = 0;                                      /* তীর-কী এবার এই তালিকায় */
    if (u->mods & GFX_MOD_CTRL) {                      /* ৩১গ: Ctrl+ক্লিক = যোগ/বাদ */
        if (g_hsel >= 0 && g_hsel < g_nhdrs && !g_hdrs[g_hsel].marked) {
            int any = 0;
            for (j = 0; j < g_nhdrs; j++) any |= g_hdrs[j].marked;
            if (!any) g_hdrs[g_hsel].marked = 1;
        }
        g_hdrs[k].marked = !g_hdrs[k].marked;
        g_hsel = k;
    } else if ((u->mods & GFX_MOD_SHIFT) && g_hsel >= 0) {   /* Shift+ক্লিক = মাঝের সব (দেখানো তালিকায়) */
        int pa = view_pos(g_hsel), pk = view_pos(k), a, b, cnt = 0;
        if (pk < 0) return;
        a = pa < 0 ? pk : (pa < pk ? pa : pk);
        b = pa < 0 ? pk : (pa < pk ? pk : pa);
        for (j = 0; j < g_nhdrs; j++) g_hdrs[j].marked = 0;
        for (j = a; j <= b && j < g_nv; j++) g_hdrs[g_vw[j]].marked = 1;
        g_hsel = k;
        for (j = 0; j < g_nhdrs; j++) cnt += g_hdrs[j].marked;
        snprintf(g_status, sizeof(g_status), "%d selected - Del deletes them, Ctrl+U marks read/unread", cnt);
    } else {
        for (j = 0; j < g_nhdrs; j++) g_hdrs[j].marked = 0;
        g_hsel = k;
        open_message(k);
    }
}

/* ---------- তালিকা ---------- */
static void draw_row(ui_ctx *u, int x, int y, int w, int h, int k, const char **hint)
{
    gfx_surface *S = u->s;
    const struct mc_header *m = &g_hdrs[k];
    int sel = k == g_hsel || m->marked, hov = ui_hover(u, x, y, w, h), comp = g_ui.compact;
    int ad = comp ? 28 : 34, tx = x + 16 + ad + 12, rx = x + w - 12, ty = y + (comp ? 7 : 10);
    char who[200], email[300], d[40], line[400];
    const char *sn = snip_find(m->uid);
    int sentbox = !strcmp(role_of(g_folder), "sent") || !strcmp(role_of(g_folder), "drafts");
    uint32_t bg = sel ? P.sel : m->flagged ? P.flag_bg : hov ? P.hover : P.list;
    gfx_fill_rect(S, x, y, w, h, bg);
    if (sel && m->marked && k == g_hsel && P.classic) gfx_rect(S, x, y, w, h, P.accent);
    if (!m->seen || k == g_hsel) rm_fill_rrect(S, x + 2, y + 6, 3, h - 12, 1, P.accent);
    mc_addr_name(sentbox ? m->to : m->from, who, sizeof(who));
    mc_addr_email(sentbox ? m->to : m->from, email, sizeof(email));
    rm_avatar(S, g_small, x + 16, y + (h - ad) / 2, ad, who, email);
    mc_format_date(m->date, d, sizeof(d), 0);
    /* ডানে: হোভারে কাজের বোতাম, নইলে চিহ্ন আর সময় */
    if (hov && !g_drag && !g_sdrag) {
        static const int ic[4] = { RI_DELETE, RI_READ, RI_FLAG, RI_PIN };
        static const char *const tip[4] = { "Delete", "Mark read / unread", "Flag / unflag", "Pin / unpin" };
        int b, bx = rx - 4 * 28;
        rm_fill_rrect(S, bx - 4, ty - 4, 4 * 28 + 8, 28, P.radius ? 6 : 0, bg);
        for (b = 0; b < 4; b++) {
            int id = ic[b];
            if (b == 1 && !m->seen) id = RI_UNREAD;
            if (b == 2 && m->flagged) id = RI_FLAG_FILL;
            if (b == 3 && is_pinned(m->uid)) id = RI_PIN_FILL;
            if (rm_icon_button(u, id, bx + b * 28, ty - 3, 26, 26, 0, tip[b], hint)) {
                char *set = one_set(m->uid);
                u->pressed = 0;                         /* সারির ক্লিক নয় */
                if (b == 0) act_move(0, NULL, set);
                else if (b == 1) act_seen(set);
                else if (b == 2) act_flag(set);
                else act_pin(set);
                return;
            }
        }
        rx = bx - 8;
    } else {
        int dw = gfx_text_width(g_small, d), ix;
        gfx_text(S, g_small, rx - dw, ty + 1, d, !m->seen ? P.accent : P.dim);
        ix = rx - dw - 22;
        if (is_pinned(m->uid)) { rm_icon(S, RI_PIN_FILL, ix, ty, 16, P.accent); ix -= 20; }
        if (m->flagged) { rm_icon(S, RI_FLAG_FILL, ix, ty, 16, P.flag); ix -= 20; }
        if (m->attach) { rm_icon(S, RI_ATTACH, ix, ty, 16, P.dim); ix -= 20; }
        rx = ix + 14;
    }
    fit_text(m->seen ? g_font : (g_bold ? g_bold : g_font), who[0] ? who : email, rx - tx - 6, line, sizeof(line));
    if (m->seen) gfx_text(S, g_font, tx, ty, line, P.text);
    else text_bold(S, g_bold, g_font, tx, ty, line, P.text);
    {
        const char *sub = m->subject[0] ? m->subject : "(no subject)";
        int sy = ty + (comp ? 21 : 22);
        uint32_t sc = !m->seen ? P.accent : P.text;
        if (comp) {                                   /* ঘন: বিষয় আর শুরুর লেখা এক লাইনে */
            int sw;
            fit_text(g_small, sub, x + w - 14 - tx, line, sizeof(line));
            gfx_text(S, g_small, tx, sy, line, sc);
            sw = gfx_text_width(g_small, line);
            if (sn && *sn && tx + sw + 30 < x + w - 14) {
                char l2[300];
                fit_text(g_small, sn, x + w - 14 - (tx + sw + 12), l2, sizeof(l2));
                gfx_text(S, g_small, tx + sw + 12, sy, l2, P.dim);
            }
        } else {
            fit_text(g_small, sub, x + w - 14 - tx, line, sizeof(line));
            if (!m->seen && g_sbold) gfx_text(S, g_sbold, tx, sy, line, sc);
            else gfx_text(S, g_small, tx, sy, line, sc);
            fit_text(g_small, sn ? (*sn ? sn : " ") : "\xE2\x80\xA6", x + w - 14 - tx, line, sizeof(line));
            gfx_text(S, g_small, tx, sy + 20, line, P.dim);
        }
    }
    if (!P.classic) gfx_hline(S, tx, y + h - 1, x + w - tx - 8, rm_mix(P.list, P.line, 60));
    else gfx_hline(S, x + 6, y + h - 1, w - 12, P.line);
    if (ui_clicked(u, x, y, w, h)) row_click(u, k);
    if (u->rpressed && hov) row_menu(u, k);
}

static void draw_list(ui_ctx *u, int x, int y, int w, int h, const char **hint)
{
    gfx_surface *S = u->s;
    int i, head = 46, top, lh, maxs;
    card(S, x, y, w, h, P.list);
    build_view();
    /* মাথা: Focused | Other, বা ফোল্ডারের নাম; ডানে filter */
    if (use_tabs()) {
        static const char *const tn[2] = { "Focused", "Other" };
        int t, tx = x + 18;
        for (t = 0; t < 2; t++) {
            int tw = gfx_text_width(g_font, tn[t]) + 2;
            if (ui_hover(u, tx - 8, y + 6, tw + 16, 34)) rm_fill_rrect(S, tx - 8, y + 8, tw + 16, 30, P.radius ? 4 : 0, P.hover);
            if (t == g_tab) { text_bold(S, g_bold, g_font, tx, y + 14, tn[t], P.text); rm_fill_rrect(S, tx, y + 36, tw, 3, 1, P.accent); }
            else gfx_text(S, g_font, tx, y + 14, tn[t], P.dim);
            if (ui_clicked(u, tx - 8, y + 6, tw + 16, 34) && t != g_tab) { g_tab = t; g_lsc_t = 0; g_lsc = 0; }
            tx += tw + 30;
        }
    } else {
        char title[300], fit[300];
        int fi;
        snprintf(title, sizeof(title), "%s", g_searching ? "Search results" : g_folder);
        for (fi = 0; !g_searching && fi < g_nfolders; fi++) if (!strcmp(g_folders[fi].raw, g_folder)) {
            const char *nm = strrchr(g_folders[fi].name, '/');
            snprintf(title, sizeof(title), "%s", nm ? nm + 1 : g_folders[fi].name);
        }
        fit_text(g_bold ? g_bold : g_font, title, w - 80, fit, sizeof(fit));
        text_bold(S, g_bold, g_font, x + 18, y + 14, fit, P.text);
    }
    {
        static const char *const fn[4] = { "All", "Unread", "Flagged", "Has attachments" };
        int bx = x + w - 44;
        if (g_filter) {
            int tw = gfx_text_width(g_small, fn[g_filter]);
            gfx_text(S, g_small, bx - tw - 6, y + 16, fn[g_filter], P.accent);
        }
        if (rm_icon_button(u, RI_FILTER, bx, y + 8, 32, 30, g_filter != 0, "Filter", hint)) {
            struct ui_menuitem F[4];
            char lbl[4][40];
            int c, f;
            for (f = 0; f < 4; f++) {
                snprintf(lbl[f], sizeof(lbl[f]), "%s%s", g_filter == f ? "\xE2\x9C\x93 " : "   ", fn[f]);
                F[f].label = lbl[f]; F[f].shortcut = NULL; F[f].id = f + 1;
            }
            c = ui_popup_menu(F, 4, bx, y + 40);
            if (c > 0) { g_filter = c - 1; g_lsc_t = 0; }
        }
    }
    if (!P.classic) gfx_hline(S, x + 12, y + head - 1, w - 24, rm_mix(P.list, P.line, 70));
    else gfx_hline(S, x, y + head - 1, w, P.line);
    top = y + head;
    lh = h - head - (P.classic ? 1 : 6);
    g_list_h = lh;
    /* মসৃণ স্ক্রল */
    maxs = g_total_h - lh;
    if (maxs < 0) maxs = 0;
    if (ui_hover(u, x, top, w, lh) && u->wheel) { g_lsc_t += u->wheel * 120; u->wheel = 0; }
    if (g_lsc_t > maxs) g_lsc_t = maxs;
    if (g_lsc_t < 0) g_lsc_t = 0;
    if (P.classic) g_lsc = (float)g_lsc_t;
    else {
        g_lsc += (g_lsc_t - g_lsc) * 0.35f;
        if (fabsf(g_lsc_t - g_lsc) < 0.6f) g_lsc = (float)g_lsc_t;
    }
    gfx_set_clip(S, x + 1, top, w - 2, lh);
    for (i = 0; i < g_nit; i++) {
        const struct litem *it = &g_it[i];
        int ry = top + it->y - (int)g_lsc;
        if (ry + it->h < top || ry > top + lh) continue;
        if (it->kind == 0) {                           /* দলের মাথা */
            int closed = (g_grp_closed >> it->grp) & 1, hov = ui_hover(u, x, ry, w, it->h);
            if (hov) gfx_fill_rect(S, x + 1, ry, w - 2, it->h, P.hover);
            rm_icon(S, closed ? RI_CHEV_RIGHT : RI_CHEV_DOWN, x + 14, ry + 9, 16, P.text2);
            text_bold(S, g_sbold, g_small, x + 38, ry + 9, GRP[it->grp], P.text);
            if (ui_clicked(u, x, ry, w, it->h)) g_grp_closed ^= 1u << it->grp;
        } else if (it->kind == 1) {
            draw_row(u, x + 1, ry, w - 2 - (g_total_h > lh ? 8 : 0), it->h, it->k, hint);
            if (it->k >= g_nhdrs) break;                /* act_* তালিকা বদলেছে */
        } else {
            char lbl[80];
            snprintf(lbl, sizeof(lbl), "Load older messages (%ld more)", g_exists - g_nhdrs);
            if (ui_do_button(u, x + 16, ry + 8, w - 32, 30, lbl)) load_older();
        }
    }
    gfx_reset_clip(S);
    if (!g_nv && !g_nit) {
        const char *msg = g_busy && g_nhdrs == 0 ? "Loading..." : g_searching ? "Nothing found." :
                          g_filter ? "Nothing matches the filter." : "All caught up - no messages here.";
        int mx = x + w / 2;
        rm_icon(S, RI_INBOX, mx - 24, top + 60, 48, rm_mix(P.dim, P.list, 30));
        gfx_text(S, g_font, mx - gfx_text_width(g_font, msg) / 2, top + 122, msg, P.dim);
    }
    /* সরু স্ক্রলবার (টেনে সরানো যায়) */
    if (g_total_h > lh) {
        int th = lh * lh / g_total_h, ty, sx = x + w - 9, hov = ui_hover(u, sx - 4, top, 13, lh);
        if (th < 30) th = 30;
        ty = top + (int)((long)(lh - th) * (long)g_lsc / (maxs ? maxs : 1));
        if (u->pressed && hov) g_sdrag = 1;
        if (!(u->buttons & GFX_BUTTON_LEFT)) g_sdrag = 0;
        if (g_sdrag) {
            g_lsc_t = (int)((long)(u->my - top - th / 2) * maxs / (lh - th > 0 ? lh - th : 1));
            if (g_lsc_t < 0) g_lsc_t = 0;
            if (g_lsc_t > maxs) g_lsc_t = maxs;
            g_lsc = (float)g_lsc_t;
        }
        rm_fill_rrect(S, sx, ty, hov || g_sdrag ? 6 : 4, th, P.radius ? 3 : 0, rm_mix(P.list, P.text, hov || g_sdrag ? 45 : 28));
    }
}

static int g_mode;                          /* 2.0 ভাগ ২: 0 Mail, 1 Calendar */

/* ---------- 2.0 ভাগ ২: মেইলের আমন্ত্রণ (.ics) ---------- */
static long g_inv_uid = -1;
static int g_inv_ok;
static struct cal_ev g_inv;
static char g_inv_method[24];

static void invite_check(void)
{
    int i;
    if (g_inv_uid == g_view_uid) return;
    g_inv_uid = g_view_uid;
    g_inv_ok = 0;
    for (i = 0; i < g_view.nparts; i++) {
        const struct mc_part *p = &g_view.parts[i];
        const char *dot = strrchr(p->name, '.');
        char tmp[64], err[200];
        FILE *f;
        if (strncasecmp(p->type, "text/calendar", 13) && strncasecmp(p->type, "application/ics", 15) && !(dot && !strcasecmp(dot, ".ics"))) continue;
        if (p->lazy == 1 || !p->data) continue;               /* বড় মেইলে না নামানো — অ্যাটাচমেন্ট হিসেবেই খোলা যায় */
        snprintf(tmp, sizeof tmp, "/tmp/.rozmail-inv-%d.ics", (int)getpid());
        if (mc_part_save(p, tmp, err) < 0) continue;
        if ((f = fopen(tmp, "rb")) != NULL) {
            static char buf[65536];
            size_t n = fread(buf, 1, sizeof buf - 1, f);
            fclose(f);
            buf[n] = '\0';
            if (cal_parse_invite(buf, n, &g_inv, g_inv_method, sizeof g_inv_method) == 0) g_inv_ok = 1;
        }
        unlink(tmp);
        if (g_inv_ok) break;
    }
}

/* RSVP: ক্যালেন্ডারে রাখা/সরানো আর আয়োজককে উত্তর (পেছনে আলাদা প্রক্রিয়ায় পাঠানো) */
static void invite_answer(const char *partstat)
{
    char org[300] = "", path[80], subj[300], body[400];
    const char *lt = strchr(g_inv.org, '<'), *gt = lt ? strchr(lt, '>') : NULL;
    pid_t p;
    if (!strcmp(partstat, "DECLINED")) cal_remove_uid(g_inv.uid);
    else { g_inv.status = !strcmp(partstat, "TENTATIVE"); cal_add_event(&g_inv); }
    cal_save();
    if (lt && gt) snprintf(org, sizeof org, "%.*s", (int)(gt - lt - 1), lt + 1);
    else snprintf(org, sizeof org, "%s", g_inv.org);
    if (!org[0] || !strchr(org, '@')) { toast(!strcmp(partstat, "DECLINED") ? "Removed from your calendar." : "Added to your calendar.", 0); return; }
    snprintf(path, sizeof path, "/tmp/.rozmail-reply-%ld", (long)time(NULL));
    mkdir(path, 0700);
    strcat(path, "/invite.ics");                     /* অ্যাটাচমেন্টের নাম invite.ics */
    if (cal_write_reply(path, &g_inv, g_acct.email, partstat) < 0) { toast("Could not write the reply.", 0); return; }
    snprintf(subj, sizeof subj, "%s: %s", !strcmp(partstat, "ACCEPTED") ? "Accepted" : !strcmp(partstat, "TENTATIVE") ? "Tentative" : "Declined", g_inv.title);
    snprintf(body, sizeof body, "%s has %s the invitation \"%s\".\n\n-- sent from rozmail on rozOS\n", g_acct.name[0] ? g_acct.name : g_acct.email,
             !strcmp(partstat, "ACCEPTED") ? "accepted" : !strcmp(partstat, "TENTATIVE") ? "tentatively accepted" : "declined", g_inv.title);
    p = fork();
    if (p == 0) {
        struct mc_outmsg m;
        char err[300];
        const char *att[2];
        att[0] = path; att[1] = NULL;
        memset(&m, 0, sizeof m);
        m.to = org; m.subject = subj; m.body = body; m.attach = att;
        _exit(smtp_send(&g_acct, &m, err, NULL, NULL) < 0 ? 1 : 0);
    }
    toast(!strcmp(partstat, "DECLINED") ? "Declined - the organizer is told." : "Saved in your calendar - the organizer is told.", 0);
}

static int draw_invite(ui_ctx *u, int x, int ty, int w, const char **hint)
{
    gfx_surface *S = u->s;
    char when[200], line[400];
    int h = 96, have, cancel, bx;
    invite_check();
    if (!g_inv_ok) return ty;
    have = cal_has_uid(g_inv.uid);
    cancel = !strcasecmp(g_inv_method, "CANCEL");
    rm_fill_rrect(S, x + 20, ty, w - 40, h, P.radius ? 8 : 0, rm_mix(P.page, P.accent, 8));
    rm_stroke_rrect(S, x + 20, ty, w - 40, h, P.radius ? 8 : 0, rm_mix(P.page, P.accent, 35));
    rm_icon(S, RI_CALENDAR, x + 34, ty + 14, 28, P.accent);
    fit_text(g_bold ? g_bold : g_font, g_inv.title[0] ? g_inv.title : "(invitation)", w - 120, line, sizeof line);
    text_bold(S, g_bold, g_font, x + 76, ty + 10, line, P.text);
    cal_format_when(&g_inv, g_inv.start, g_inv.end, when, sizeof when);
    fit_text(g_small, when, w - 120, line, sizeof line);
    gfx_text(S, g_small, x + 76, ty + 32, line, P.text2);
    snprintf(when, sizeof when, "%s%s%s", g_inv.loc, g_inv.loc[0] && g_inv.org[0] ? "  \xC2\xB7  " : "", g_inv.org);
    fit_text(g_small, when, w - 120, line, sizeof line);
    gfx_text(S, g_small, x + 76, ty + 50, line, P.dim);
    bx = x + 76;
    if (have && !cancel) {                                   /* ওপরে ডানে */
        int iw = gfx_text_width(g_small, "In your calendar");
        gfx_text(S, g_small, x + w - 34 - iw, ty + 12, "In your calendar", P.accent);
    }
    if (cancel) {
        gfx_text(S, g_small, bx, ty + 72, "This event was cancelled.", P.flag);
        if (have && ui_do_button(u, bx + 200, ty + 66, 170, 26, "Remove from calendar")) { cal_remove_uid(g_inv.uid); cal_save(); toast("Removed from your calendar.", 0); }
    } else if (g_inv.org[0]) {
        if (ui_do_button(u, bx, ty + 66, 84, 26, "Accept")) invite_answer("ACCEPTED");
        if (ui_do_button(u, bx + 92, ty + 66, 96, 26, "Tentative")) invite_answer("TENTATIVE");
        if (ui_do_button(u, bx + 196, ty + 66, 84, 26, "Decline")) invite_answer("DECLINED");
    } else {
        if (!have && ui_do_button(u, bx, ty + 66, 150, 26, "Add to calendar")) { cal_add_event(&g_inv); cal_save(); toast("Added to your calendar.", 0); }
    }
    if (ui_hover(u, x + 20, ty, 70, h)) *hint = "Open the calendar on this day";
    if (ui_clicked(u, x + 20, ty, 70, h)) { g_mode = 1; cal_goto(g_inv.start); }
    return ty + h + 12;
}

/* ---------- পড়ার পাতা ---------- */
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


static void draw_reader(ui_ctx *u, int x, int y, int w, int h, const char **hint)
{
    gfx_surface *S = u->s;
    char line[600];
    int lh = gfx_font_height(g_font) + 5, ty, rows, i, maxs, body_h, bx;
    card(S, x, y, w, h, P.page);
    if (!g_view_uid) {
        const char *msg = g_busy && !strcmp(g_busy_what, "Loading the message") ? "Loading..." : "Select an item to read";
        int mx = x + w / 2;
        rm_icon(S, RI_MAIL, mx - 32, y + h / 2 - 70, 64, rm_mix(P.dim, P.page, 35));
        text_bold(S, g_bold, g_font, mx - gfx_text_width(g_bold ? g_bold : g_font, msg) / 2, y + h / 2 + 6, msg, P.text);
        gfx_text(S, g_small, mx - gfx_text_width(g_small, "Nothing is selected") / 2, y + h / 2 + 30, "Nothing is selected", P.dim);
        return;
    }
    gfx_set_clip(S, x, y, w, h);
    ty = y + 14;
    /* বিষয় */
    fit_text(g_big, g_view.subject && *g_view.subject ? g_view.subject : "(no subject)", w - 40, line, sizeof(line));
    gfx_text(S, g_big, x + 20, ty, line, P.text);
    ty += gfx_font_height(g_big) + 12;
    if (!P.classic) gfx_hline(S, x + 16, ty - 4, w - 32, rm_mix(P.page, P.line, 70));
    else gfx_hline(S, x + 8, ty - 4, w - 16, P.line);
    ty += 8;
    /* প্রেরক: avatar, নাম, To, তারিখ, উত্তরের আইকন */
    {
        char nm[200], em[300], d[60], tmp[700];
        int ax = x + 20, tx = ax + 52, dw;
        static const int ic[4] = { RI_REPLY, RI_REPLYALL, RI_FORWARD, RI_MORE };
        static const char *const tip[4] = { "Reply (Ctrl+R)", "Reply all (Ctrl+E)", "Forward (Ctrl+L)", "More actions" };
        int b, bxx = x + w - 20 - 4 * 34;
        mc_addr_name(g_view.from ? g_view.from : "", nm, sizeof(nm));
        mc_addr_email(g_view.from ? g_view.from : "", em, sizeof(em));
        rm_avatar(S, g_font, ax, ty, 40, nm, em);
        for (b = 0; b < 4; b++)
            if (rm_icon_button(u, ic[b], bxx + b * 34, ty - 2, 32, 30, 0, tip[b], hint)) {
                if (b < 3) compose(b + 1);
                else {
                    struct ui_menuitem R[] = {
                        { "Delete", "Del", M_DELETE }, { "Archive", NULL, M_ARCHIVE }, { "Move to...", NULL, M_MOVE },
                        { "Report junk / Not junk", NULL, M_JUNK }, { "-", NULL, 0 }, { "Mark read / unread", "Ctrl+U", M_SEEN },
                        { "Flag / unflag", "Insert", M_FLAG }, { "Pin / unpin", NULL, M_PIN }, { "-", NULL, 0 },
                        { "Copy the text", "Ctrl+C", M_COPY }, { "Save all attachments", NULL, M_SAVEALL }
                    };
                    int c = ui_popup_menu(R, g_view.nparts ? 11 : 10, bxx + 3 * 34, ty + 30);
                    switch (c) {
                    case M_DELETE: act_move(0, NULL, NULL); break;
                    case M_ARCHIVE: act_move(1, NULL, NULL); break;
                    case M_JUNK: act_move(strcmp(role_of(g_folder), "junk") ? 2 : 4, NULL, NULL); break;
                    case M_MOVE: { int f = choose_folder(u->mx, u->my); if (f >= 0) act_move(3, g_folders[f].raw, NULL); break; }
                    case M_SEEN: act_seen(NULL); break;
                    case M_FLAG: act_flag(NULL); break;
                    case M_PIN: act_pin(NULL); break;
                    case M_COPY: ui_clip_set(g_view.text ? g_view.text : "", g_view.text ? (int)strlen(g_view.text) : 0); toast("Copied the text.", 0); break;
                    case M_SAVEALL: if (g_view.nparts) attachment_do(0, 4); break;
                    }
                }
                if (!g_view_uid) { gfx_reset_clip(S); return; }
            }
        fit_text(g_bold ? g_bold : g_font, nm[0] ? nm : em, bxx - tx - 10, line, sizeof(line));
        text_bold(S, g_bold, g_font, tx, ty, line, P.text);
        if (nm[0] && em[0]) {
            int nw = gfx_text_width(g_bold ? g_bold : g_font, line) + (g_bold ? 0 : 1);
            char e2[320];
            snprintf(tmp, sizeof(tmp), "<%s>", em);
            if (tx + nw + 8 < bxx - 10) {
                fit_text(g_small, tmp, bxx - 10 - (tx + nw + 8), e2, sizeof(e2));
                gfx_text(S, g_small, tx + nw + 8, ty + 2, e2, P.dim);
            }
        }
        snprintf(tmp, sizeof(tmp), "To: %s%s%s", g_view.to ? g_view.to : "", g_view.cc && *g_view.cc ? "   Cc: " : "", g_view.cc ? g_view.cc : "");
        snprintf(d, sizeof(d), "%s", g_view.date ? g_view.date : "");
        dw = gfx_text_width(g_small, d);
        fit_text(g_small, tmp, x + w - 20 - tx, line, sizeof(line));
        gfx_text(S, g_small, tx, ty + 22, line, P.text2);
        gfx_text(S, g_small, x + w - 20 - dw, ty + 41, d, P.dim);
        ty += 66;
    }
    if (g_view.nparts) {   /* অ্যাটাচমেন্ট (৩১গ) — কার্ডের মতো চিপ */
        int ax = x + 20, ah = 40;
        for (i = 0; i < g_view.nparts; i++) {
            char lbl[300], nm[200], sz[40];
            int cw;
            unsigned long kb = (unsigned long)(g_view.parts[i].size / 1024 + 1);
            fit_text(g_small, g_view.parts[i].name, 200, nm, sizeof(nm));
            if (kb >= 1024) snprintf(sz, sizeof(sz), "%lu.%lu MB", kb / 1024, (kb % 1024) * 10 / 1024);
            else snprintf(sz, sizeof(sz), "%lu KB", kb);
            snprintf(lbl, sizeof(lbl), "%s", nm);
            cw = gfx_text_width(g_small, lbl);
            if (gfx_text_width(g_small, sz) > cw) cw = gfx_text_width(g_small, sz);
            cw += 52;
            if (ax + cw > x + w - 20 && ax > x + 20) { ax = x + 20; ty += ah + 8; }
            rm_fill_rrect(S, ax, ty, cw, ah, P.radius ? 6 : 0, ui_hover(u, ax, ty, cw, ah) ? P.hover : P.chip);
            rm_stroke_rrect(S, ax, ty, cw, ah, P.radius ? 6 : 0, rm_mix(P.page, P.line, 80));
            {
                char kind = 'f';
                const char *img = ui_file_icon(g_view.parts[i].name, 0, 0, &kind);
                ui_draw_icon(S, ax + 10, ty + 12, 16, img, kind);
            }
            gfx_text(S, g_small, ax + 36, ty + 4, lbl, P.text);
            gfx_text(S, g_small, ax + 36, ty + 21, sz, P.dim);
            if (ui_clicked(u, ax, ty, cw, ah) || (u->rpressed && ui_hover(u, ax, ty, cw, ah))) attachment_menu(i, u->mx, u->my);
            ax += cw + 8;
        }
        ty += ah + 12;
    }
    ty = draw_invite(u, x, ty, w, hint);              /* 2.0 ভাগ ২ */
    gfx_reset_clip(S);
    /* লেখা — মসৃণ স্ক্রল (px) */
    if (g_wrap_w != w - 72 || !g_lines) {
        free(g_lines);
        g_wrap_w = w - 72;
        g_nlines = wrap_text(g_font, g_view.text ? g_view.text : "", g_wrap_w, &g_lines);
    }
    bx = x + 32;
    body_h = y + h - ty - 8;
    if (body_h < lh) body_h = lh;
    rows = body_h / lh;
    g_ltop = (int)g_rsc / lh;                         /* পুরোনো কোডের জন্য (লাইন) */
    maxs = g_nlines * lh - body_h + 8;
    if (maxs < 0) maxs = 0;
    if (ui_hover(u, x, ty, w, body_h) && u->wheel) { g_rsc_t += u->wheel * 3 * lh; u->wheel = 0; }
    if (g_rsc_t > maxs) g_rsc_t = maxs;
    if (g_rsc_t < 0) g_rsc_t = 0;
    if (P.classic) g_rsc = (float)g_rsc_t;
    else {
        g_rsc += (g_rsc_t - g_rsc) * 0.35f;
        if (fabsf(g_rsc_t - g_rsc) < 0.6f) g_rsc = (float)g_rsc_t;
    }
    /* ধাপ ৩৩ঙ: মাউস টেনে লেখা বাছাই (Ctrl+C / ডান-ক্লিক > Copy) */
    if (g_view.text && g_nlines > 0) {
        const char *base = g_view.text;
        int inbody = ui_hover(u, x, ty, w - 14, body_h);
        if ((u->pressed && inbody) || (g_selecting && (u->buttons & GFX_BUTTON_LEFT))) {
            int li = (u->my - ty + (int)g_rsc) / lh;
            long off;
            if (li < 0) li = 0;
            if (li >= g_nlines) li = g_nlines - 1;
            if (u->my < ty && g_rsc_t > 0) g_rsc_t -= lh / 2;           /* ওপরে/নিচে টানলে স্ক্রল */
            if (u->my > ty + body_h && g_rsc_t < maxs) g_rsc_t += lh / 2;
            off = (long)(g_lines[li].p - base) + line_hit(g_font, &g_lines[li], u->mx - bx);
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
                toast("Copied.", 0);
            }
        }
    }
    gfx_set_clip(S, x + 1, ty, w - 2, body_h);
    for (i = (int)g_rsc / lh; i < g_nlines && i <= (int)g_rsc / lh + rows + 1; i++) {
        const struct wline *l = &g_lines[i];
        int ly = ty + i * lh - (int)g_rsc;
        uint32_t c = (l->n > 0 && l->p[0] == '>') ? P.dim : P.text;
        if (g_sa >= 0 && g_sb >= 0 && g_sa != g_sb && g_view.text) {          /* ধাপ ৩৩ঙ: বাছাইয়ের রং */
            long a = g_sa < g_sb ? g_sa : g_sb, b = g_sa < g_sb ? g_sb : g_sa;
            long ls = (long)(l->p - g_view.text), le = ls + l->n;
            if (b > ls && a < le + 1) {
                int sx = a > ls ? prefix_w(g_font, l, (int)(a - ls)) : 0;
                int ex = b < le ? prefix_w(g_font, l, (int)(b - ls)) : prefix_w(g_font, l, l->n) + 6;
                gfx_fill_rect(S, bx + sx, ly, ex - sx, lh, rm_mix(P.page, P.accent, P.dark ? 45 : 28));
            }
        }
        draw_wline(S, g_font, bx, ly, l, c);
    }
    gfx_reset_clip(S);
    if (maxs > 0) {                                   /* সরু স্ক্রলবার */
        int th = body_h * body_h / (g_nlines * lh + 8), tyy;
        if (th < 30) th = 30;
        tyy = ty + (int)((long)(body_h - th) * (long)g_rsc / maxs);
        rm_fill_rrect(S, x + w - 9, tyy, 4, th, P.radius ? 2 : 0, rm_mix(P.page, P.text, 28));
    }
}

/* ---------- ফোল্ডারের প্যানেল ---------- */
static int folder_icon(const struct mc_folder *f)
{
    const char *r = f->role;
    if (!strcmp(r, "inbox")) return RI_INBOX;
    if (!strcmp(r, "sent")) return RI_SENT;
    if (!strcmp(r, "drafts")) return RI_DRAFTS;
    if (!strcmp(r, "trash")) return RI_DELETE;
    if (!strcmp(r, "junk")) return RI_JUNK;
    if (!strcmp(r, "archive")) return RI_ARCHIVE;
    if (!strcmp(r, "all")) return RI_ALLMAIL;
    if (!strcmp(r, "flagged")) return RI_STAR;
    if (!strcmp(r, "important")) return RI_IMPORTANT;
    return RI_FOLDER;
}

static int fav_index(const char *raw)
{
    int i;
    for (i = 0; i < g_nfav; i++) if (!strcmp(g_favs[i], raw)) return i;
    return -1;
}

static void favs_default(void)
{
    const char *r[3];
    int i;
    if (g_nfav >= 0 || !g_nfolders) return;
    r[0] = folder_by_role("inbox"); r[1] = folder_by_role("sent"); r[2] = folder_by_role("drafts");
    g_nfav = 0;
    for (i = 0; i < 3; i++) if (r[i]) snprintf(g_favs[g_nfav++], sizeof(g_favs[0]), "%s", r[i]);
}

/* এক সারি; ফেরত পরের y */
static int folder_row(ui_ctx *u, int x, int y, int w, int k, int indent, int fav)
{
    gfx_surface *S = u->s;
    const struct mc_folder *f = &g_folders[k];
    int rh = g_ui.compact ? 30 : 34, sel = !strcmp(f->raw, g_folder) && !g_searching, hov = ui_hover(u, x + 6, y, w - 12, rh - 2);
    const char *nm = strrchr(f->name, '/');
    char cnt[16] = "", fit[300];
    int cw = 0;
    nm = nm ? nm + 1 : f->name;
    if (sel) rm_fill_rrect(S, x + 6, y, w - 12, rh - 2, P.radius ? 5 : 0, P.sel);
    else if (hov) rm_fill_rrect(S, x + 6, y, w - 12, rh - 2, P.radius ? 5 : 0, P.hover);
    if (sel && !P.classic) rm_fill_rrect(S, x + 6, y + 8, 3, rh - 18, 1, P.accent);
    rm_icon(S, folder_icon(f), x + 18 + indent, y + (rh - 18) / 2 - 1, 18, sel ? P.accent : P.text2);
    if (!strcmp(f->role, "inbox") && g_unseen > 0) {
        snprintf(cnt, sizeof(cnt), "%d", g_unseen);
        cw = gfx_text_width(g_small, cnt) + 12;
        gfx_text(S, g_small, x + w - 14 - cw + 6, y + (rh - 18) / 2, cnt, P.accent);
    }
    fit_text(g_font, nm, w - 54 - indent - cw, fit, sizeof(fit));
    if (cnt[0]) text_bold(S, g_bold, g_font, x + 46 + indent, y + (rh - 20) / 2, fit, P.text);
    else gfx_text(S, g_font, x + 46 + indent, y + (rh - 20) / 2, fit, P.text);
    if (f->noselect) return y + rh;
    if (ui_clicked(u, x + 6, y, w - 12, rh - 2) && !sel && !g_busy) {
        g_fsel = k;
        commit_undo();
        open_folder(f->raw, nm);
    }
    if (u->rpressed && hov) {
        struct ui_menuitem M[2] = { { "Open", NULL, 1 }, { fav_index(f->raw) >= 0 ? "Remove from Favorites" : "Add to Favorites", NULL, 2 } };
        int c = ui_popup_menu(M, 2, u->mx, u->my);
        if (c == 1 && !g_busy) { g_fsel = k; commit_undo(); open_folder(f->raw, nm); }
        else if (c == 2) {
            int i = fav_index(f->raw);
            if (g_nfav < 0) g_nfav = 0;
            if (i >= 0) { memmove(g_favs[i], g_favs[i + 1], sizeof(g_favs[0]) * (size_t)(g_nfav - i - 1)); g_nfav--; }
            else if (g_nfav < 16) snprintf(g_favs[g_nfav++], sizeof(g_favs[0]), "%s", f->raw);
            ui_conf_save();
        }
    }
    (void)fav;
    return y + rh;
}

static int section_head(ui_ctx *u, int x, int y, int w, const char *label, int *open)
{
    gfx_surface *S = u->s;
    char fit[300];
    int hov = ui_hover(u, x + 6, y, w - 12, 30);
    if (hov) rm_fill_rrect(S, x + 6, y, w - 12, 30, P.radius ? 5 : 0, P.hover);
    rm_icon(S, *open ? RI_CHEV_DOWN : RI_CHEV_RIGHT, x + 14, y + 7, 16, P.text2);
    fit_text(g_bold ? g_bold : g_font, label, w - 50, fit, sizeof(fit));
    text_bold(S, g_bold, g_font, x + 38, y + 6, fit, P.text);
    if (ui_clicked(u, x + 6, y, w - 12, 30)) *open = !*open;
    return y + 32;
}

static void draw_folders(ui_ctx *u, int x, int y, int w, int h)
{
    gfx_surface *S = u->s;
    int i, yy, total;
    card(S, x, y, w, h, P.pane);
    favs_default();
    if (ui_hover(u, x, y, w, h) && u->wheel) { g_fsc += u->wheel * 60; u->wheel = 0; }
    if (g_fsc < 0) g_fsc = 0;
    gfx_set_clip(S, x + 1, y + 4, w - 2, h - 8);
    yy = y + 8 - g_fsc;
    if (!g_nfolders) gfx_text(S, g_small, x + 20, yy + 6, g_busy ? "Connecting..." : "No folders yet", P.dim);
    if (g_nfolders) {
        yy = section_head(u, x, yy, w, "Favorites", &g_fav_open);
        if (g_fav_open) {
            for (i = 0; i < g_nfav; i++) {
                int k;
                for (k = 0; k < g_nfolders; k++) if (!strcmp(g_folders[k].raw, g_favs[i])) { yy = folder_row(u, x, yy, w, k, 8, 1); break; }
            }
            if (!g_nfav) { gfx_text(S, g_small, x + 46, yy + 4, "Right-click a folder to add it", P.dim); yy += 26; }
        }
        yy += 6;
        yy = section_head(u, x, yy, w, g_acct.email, &g_acct_open);
        if (g_acct_open)
            for (i = 0; i < g_nfolders; i++) {
                const char *n = g_folders[i].name;
                int depth = 0;
                if (!strncmp(n, "[Gmail]/", 8) || !strncmp(n, "[Google Mail]/", 14)) n = strchr(n, '/') + 1;
                for (; *n; n++) if (*n == '/') depth++;
                if (!strncmp(g_folders[i].name, "[Gmail]", 7) && !strchr(g_folders[i].name, '/')) continue;   /* খালি মাথা */
                yy = folder_row(u, x, yy, w, i, 8 + depth * 14, 0);
            }
    }
    gfx_reset_clip(S);
    total = yy + g_fsc - y;
    if (g_fsc > total - h + 20) g_fsc = total - h + 20 > 0 ? total - h + 20 : 0;
}

/* ---------- ribbon ---------- */
static int tool(ui_ctx *u, int id, const char *label, int x, int y, int active, int disabled, const char *tip, const char **hint, int *wout)
{
    gfx_surface *S = u->s;
    int lw = label ? gfx_text_width(g_small, label) + 8 : 0, w = 34 + lw, h = 34, hov = !disabled && ui_hover(u, x, y, w, h);
    uint32_t ic = disabled ? rm_mix(P.dim, P.card, 40) : active ? P.accent : P.text;
    if (active) rm_fill_rrect(S, x, y, w, h, P.radius ? 4 : 0, P.sel);
    else if (hov) rm_fill_rrect(S, x, y, w, h, P.radius ? 4 : 0, (u->buttons & GFX_BUTTON_LEFT) ? rm_mix(P.hover, P.text, 8) : P.hover);
    if (P.classic && hov) gfx_rect(S, x, y, w, h, P.line);
    rm_icon(S, id, x + 7, y + 7, 20, ic);
    if (label) gfx_text(S, g_small, x + 32, y + 8, label, disabled ? ic : P.text);
    if (hov && hint) *hint = tip;
    *wout = w;
    return !disabled && ui_clicked(u, x, y, w, h);
}

static void sep(gfx_surface *S, int x, int y) { gfx_vline(S, x, y + 7, 20, rm_mix(P.card, P.line, 90)); }

static int g_ctab;                          /* Calendar-এর ribbon: 0 Home, 1 Help */

static int draw_ribbon(ui_ctx *u, int x, int y, int w, const char **hint)
{
    gfx_surface *S = u->s;
    int act = 0, tx, bw, ty = y + TABH + 6, has = g_hsel >= 0 && g_hsel < g_nhdrs, t, nt = g_mode ? 2 : 3, *cur = g_mode ? &g_ctab : &g_rtab;
    static const char *const TN[3] = { "Home", "View", "Help" }, *const CTN[2] = { "Home", "Help" };
    /* ট্যাব */
    if (!g_mode && rm_icon_button(u, RI_MENU, x + 4, y + 2, 34, 28, 0, "Show / hide the folder pane", hint)) act = M_PANE;
    tx = x + (g_mode ? 12 : 52);
    for (t = 0; t < nt; t++) {
        const char *nm = g_mode ? CTN[t] : TN[t];
        int tw = gfx_text_width(g_font, nm) + 2;
        if (ui_hover(u, tx - 8, y + 2, tw + 16, 28)) rm_fill_rrect(S, tx - 8, y + 2, tw + 16, 28, P.radius ? 4 : 0, P.hover);
        if (t == *cur) { text_bold(S, g_bold, g_font, tx, y + 7, nm, P.text); rm_fill_rrect(S, tx, y + 29, tw, 3, 1, P.accent); }
        else gfx_text(S, g_font, tx, y + 7, nm, P.text2);
        if (ui_clicked(u, tx - 8, y + 2, tw + 16, 28)) *cur = t;
        tx += tw + 28;
    }
    /* কার্ড */
    card(S, x, y + TABH, w, TBH, P.card);
    tx = x + 8;
    if (g_mode && g_ctab == 0) cal_ribbon(u, x, y + TABH, w, hint);
    else if (g_mode) {
        if (tool(u, RI_HELP, "Help", tx, ty, 0, 0, "rozmail help (F1)", hint, &bw)) act = M_HELP;
        tx += bw + 4;
        if (tool(u, RI_INFO, "About rozmail", tx, ty, 0, 0, "Version and credits", hint, &bw)) act = M_ABOUT;
    } else if (g_rtab == 0) {
        /* New mail — accent বোতাম */
        int nw = gfx_text_width(g_font, "New mail") + 50, hov = ui_hover(u, tx, ty, nw, 34);
        uint32_t bc = hov ? rm_mix(P.accent, P.dark ? GFX_RGB(255, 255, 255) : GFX_RGB(0, 0, 0), 12) : P.accent;
        if (P.classic) { ui_panel(S, tx, ty, nw, 34, hov ? rm_mix(P.accent, GFX_RGB(255, 255, 255), 10) : P.accent, !(hov && (u->buttons & GFX_BUTTON_LEFT))); }
        else rm_fill_rrect(S, tx, ty, nw, 34, 5, bc);
        rm_icon(S, RI_NEWMAIL, tx + 10, ty + 7, 20, P.on_accent);
        text_bold(S, g_bold, g_font, tx + 38, ty + 8, "New mail", P.on_accent);
        if (hov) *hint = "New message (Ctrl+N)";
        if (ui_clicked(u, tx, ty, nw, 34)) act = M_NEW;
        tx += nw + 2;
        {   /* 2.0 ভাগ ২: ▾ = Message / Event */
            int sh = ui_hover(u, tx, ty, 24, 34);
            if (P.classic) ui_panel(S, tx, ty, 24, 34, P.accent, 1);
            else rm_fill_rrect(S, tx, ty, 24, 34, 5, sh ? rm_mix(P.accent, P.dark ? GFX_RGB(255, 255, 255) : GFX_RGB(0, 0, 0), 12) : P.accent);
            rm_icon(S, RI_CHEV_DOWN, tx + 4, ty + 9, 16, P.on_accent);
            if (sh) *hint = "New message or event";
            if (ui_clicked(u, tx, ty, 24, 34)) {
                static const struct ui_menuitem NM[2] = { { "Message", "Ctrl+N", 1 }, { "Event (calendar)", NULL, 2 } };
                int c = ui_popup_menu(NM, 2, tx, ty + 36);
                if (c == 1) act = M_NEW;
                else if (c == 2) cal_new_event(0);
            }
            tx += 32;
        }
        sep(S, tx, ty); tx += 8;
        if (tool(u, RI_DELETE, NULL, tx, ty, 0, !has, "Delete (Del)", hint, &bw)) act = M_DELETE;
        tx += bw + 2;
        if (tool(u, RI_ARCHIVE, NULL, tx, ty, 0, !has, "Archive (Backspace)", hint, &bw)) act = M_ARCHIVE;
        tx += bw + 2;
        if (tool(u, RI_JUNK, NULL, tx, ty, 0, !has, strcmp(role_of(g_folder), "junk") ? "Report junk" : "Not junk - back to Inbox", hint, &bw)) act = M_JUNK;
        tx += bw + 2;
        if (tool(u, RI_MOVE, NULL, tx, ty, 0, !has, "Move to a folder", hint, &bw)) act = M_MOVE;
        tx += bw + 6;
        sep(S, tx, ty); tx += 8;
        if (tool(u, RI_REPLY, NULL, tx, ty, 0, !g_view_uid, "Reply (Ctrl+R)", hint, &bw)) act = M_REPLY;
        tx += bw + 2;
        if (tool(u, RI_REPLYALL, NULL, tx, ty, 0, !g_view_uid, "Reply all (Ctrl+E)", hint, &bw)) act = M_REPLYALL;
        tx += bw + 2;
        if (tool(u, RI_FORWARD, NULL, tx, ty, 0, !g_view_uid, "Forward (Ctrl+L)", hint, &bw)) act = M_FORWARD;
        tx += bw + 6;
        sep(S, tx, ty); tx += 8;
        if (tool(u, has && !g_hdrs[g_hsel].seen ? RI_UNREAD : RI_READ, w > 980 ? "Read / Unread" : NULL, tx, ty, 0, !has,
                 "Mark read / unread (Ctrl+U)", hint, &bw)) act = M_SEEN;
        tx += bw + 2;
        if (tool(u, has && g_hdrs[g_hsel].flagged ? RI_FLAG_FILL : RI_FLAG, NULL, tx, ty, 0, !has, "Flag / unflag (Insert)", hint, &bw)) act = M_FLAG;
        tx += bw + 2;
        if (tool(u, has && is_pinned(g_hdrs[g_hsel].uid) ? RI_PIN_FILL : RI_PIN, NULL, tx, ty, 0, !has, "Pin to the top / unpin", hint, &bw)) act = M_PIN;
        tx += bw + 6;
        sep(S, tx, ty); tx += 8;
        if (tool(u, RI_UNDO, NULL, tx, ty, 0, !g_undo.on, "Undo (Ctrl+Z)", hint, &bw)) act = M_UNDO;
        tx += bw + 2;
        if (tool(u, RI_MORE, NULL, tx, ty, 0, 0, "More (F10)", hint, &bw)) act = M_MENU;
    } else if (g_rtab == 1) {
        if (tool(u, RI_PANE, "Folder pane", tx, ty, g_ui.pane, 0, "Show / hide the folders", hint, &bw)) act = M_PANE;
        tx += bw + 4;
        if (tool(u, RI_READPANE, g_ui.readpos ? "Reading pane: bottom" : "Reading pane: right", tx, ty, 0, 0, "Where the message opens", hint, &bw)) {
            g_ui.readpos = !g_ui.readpos; g_wrap_w = 0; ui_conf_save();
        }
        tx += bw + 4;
        sep(S, tx, ty); tx += 8;
        if (tool(u, RI_FILTER, "Compact", tx, ty, g_ui.compact, 0, "Smaller rows - more messages on the screen", hint, &bw)) { g_ui.compact = !g_ui.compact; ui_conf_save(); }
        tx += bw + 4;
        if (tool(u, RI_INBOX, "Focused Inbox", tx, ty, g_ui.focused, 0, "Focused / Other tabs in the Inbox", hint, &bw)) { g_ui.focused = !g_ui.focused; g_tab = 0; ui_conf_save(); }
        tx += bw + 4;
        if (tool(u, RI_CALENDAR, "Group by date", tx, ty, g_ui.group, 0, "Today, Yesterday, This week ...", hint, &bw)) { g_ui.group = !g_ui.group; ui_conf_save(); }
        tx += bw + 4;
        sep(S, tx, ty); tx += 8;
        if (tool(u, RI_REFRESH, "Check for mail", tx, ty, 0, g_busy, "F5", hint, &bw)) act = M_REFRESH;
    } else {
        if (tool(u, RI_HELP, "Help", tx, ty, 0, 0, "rozmail help (F1)", hint, &bw)) act = M_HELP;
        tx += bw + 4;
        if (tool(u, RI_SETTINGS, "Account settings", tx, ty, 0, 0, "Email address, App Password, servers", hint, &bw)) act = M_ACCOUNT;
        tx += bw + 4;
        if (tool(u, RI_INFO, "About rozmail", tx, ty, 0, 0, "Version and credits", hint, &bw)) act = M_ABOUT;
    }
    return act;
}

/* ---------- আইকনের সারি (বাঁয়ে) ---------- */
static int draw_rail(ui_ctx *u, int h, const char **hint)
{
    gfx_surface *S = u->s;
    int act = 0, m;
    for (m = 0; m < 2; m++) {                             /* 2.0 ভাগ ২: Mail আর Calendar */
        int iy = 10 + m * 48, hov = ui_hover(u, 8, iy, 36, 36);
        if (g_mode == m) { rm_fill_rrect(S, 8, iy, 36, 36, P.radius ? 6 : 0, P.sel); rm_fill_rrect(S, 2, iy + 8, 3, 20, 1, P.accent); }
        else if (hov) rm_fill_rrect(S, 8, iy, 36, 36, P.radius ? 6 : 0, P.hover);
        rm_icon(S, m ? RI_CALENDAR : RI_MAIL, 14, iy + 6, 24, g_mode == m ? P.accent : P.text2);
        if (hov) *hint = m ? "Calendar (Ctrl+2)" : "Mail (Ctrl+1)";
        if (ui_clicked(u, 8, iy, 36, 36)) g_mode = m;
    }
    if (g_unseen > 0) {                                  /* না-পড়ার সংখ্যা */
        char n[12];
        int tw;
        snprintf(n, sizeof(n), "%d", g_unseen > 99 ? 99 : g_unseen);
        tw = gfx_text_width(g_small, n) + 10;
        if (tw < 18) tw = 18;
        rm_fill_rrect(S, 38 - tw / 2 + 4, 6, tw, 18, 9, P.accent);
        gfx_text(S, g_small, 38 - tw / 2 + 9, 6, n, P.on_accent);
    }
    if (rm_icon_button(u, RI_SETTINGS, 8, h - 92, 36, 36, 0, "Account settings", hint)) act = M_ACCOUNT;
    if (rm_icon_button(u, RI_HELP, 8, h - 50, 36, 36, 0, "Help (F1)", hint)) act = M_HELP;
    return act;
}

/* ---------- ওপরের সারি: খোঁজা ---------- */
static void start_search(void)
{
    struct job j;
    if (!g_search[0]) return;
    commit_undo();
    memset(&j, 0, sizeof(j));
    j.type = J_SEARCH;
    snprintf(j.folder, sizeof(j.folder), "%s", g_folder);
    snprintf(j.text, sizeof(j.text), "%s", g_search);
    view_clear();
    g_lsc = 0; g_lsc_t = 0;
    queue_job(&j, "Searching");
}

static int draw_topbar(ui_ctx *u, int x, int w, const char **hint)
{
    gfx_surface *S = u->s;
    int sw = w * 45 / 100, sx, act = 0;
    if (sw > 620) sw = 620;
    if (sw < 300) sw = 300;
    sx = x + (w - sw) / 2;
    text_bold(S, g_bold, g_font, x + 6, 13, "Mail", P.text);
    rm_fill_rrect(S, sx, 7, sw, 32, P.radius ? 6 : 0, P.field);
    if (!P.classic) rm_stroke_rrect(S, sx, 7, sw, 32, 6, rm_mix(P.field, P.line, 80));
    rm_icon(S, RI_SEARCH, sx + 10, 14, 18, P.dim);
    if (ui_do_textbox(u, sx + 34, 11, sw - (g_searching ? 74 : 44), g_search, sizeof(g_search)) == 2 && !g_busy) start_search();
    if (!g_search[0] && u->focus == 0) gfx_text(S, g_font, sx + 40, 14, "Search", P.dim);
    if (g_searching && rm_icon_button(u, RI_CLOSE, sx + sw - 36, 10, 28, 26, 0, "Clear the search (Esc)", hint)) {
        g_search[0] = '\0';
        g_searching = 0;
        refresh();
    }
    if (rm_icon_button(u, RI_REFRESH, x + w - 44, 8, 34, 30, 0, "Check for mail (F5)", hint)) act = M_REFRESH;
    {   /* 2.0 ভাগ ২: পরের appointment (Outlook-এর মতো) */
        static char nx[200];
        static long nx_when, nx_at;
        long tnow = (long)time(NULL);
        if (tnow != nx_at) { nx[0] = '\0'; if (!cal_next_text(tnow, nx, sizeof nx, &nx_when)) nx[0] = '\0'; nx_at = tnow; }
        if (nx[0]) {
            char f2[200];
            int aw = x + w - 80 - (sx + sw + 20), ax;
            if (aw > 260) aw = 260;
            if (aw > 80) {
                fit_text(g_small, nx, aw - 28, f2, sizeof f2);
                ax = x + w - 80 - aw;
                if (ui_hover(u, ax, 8, aw, 30)) { rm_fill_rrect(S, ax, 8, aw, 30, P.radius ? 5 : 0, P.hover); *hint = "Open it in the calendar"; }
                rm_icon(S, RI_CALENDAR, ax + 6, 14, 18, P.accent);
                gfx_text(S, g_small, ax + 30, 14, f2, P.text);
                if (ui_clicked(u, ax, 8, aw, 30)) { g_mode = 1; cal_goto(nx_when); }
            }
        }
    }
    if (g_busy && strcmp(g_busy_what, "Loading previews")) {   /* ঘোরা চাকা */
        int a0 = (int)(gfx_ticks_ms() / 4 % 360), k;
        for (k = 0; k < 10; k++) {
            float a = (a0 + k * 25) * 3.14159265f / 180;
            rm_fill_circle(S, x + w - 64 + 8 * cosf(a), 23 + 8 * sinf(a), 1.0f + k * 0.12f, rm_alpha(P.accent, 60 + k * 19));
        }
    }
    return act;
}

static void finish_jobs(void)          /* বন্ধ করার আগে: Undo-র অপেক্ষায় থাকা আর সারির কাজ সার্ভারে */
{
    long t0 = gfx_ticks_ms();
    commit_undo();
    while ((g_busy || g_nq) && gfx_ticks_ms() - t0 < 20000) {
        struct result *r = NULL;
        pthread_mutex_lock(&g_mx);
        if (g_res) { r = g_res; g_res = NULL; }
        pthread_mutex_unlock(&g_mx);
        if (r) apply_result(r);
        if (!g_busy && g_nq) {
            struct job j = g_q[0];
            memmove(g_q, g_q + 1, sizeof(g_q[0]) * (size_t)(g_nq - 1));
            memmove(g_qwhat, g_qwhat + 1, sizeof(g_qwhat[0]) * (size_t)(g_nq - 1));
            g_nq--;
            if (j.type == J_PREVIEW) { free(j.set); continue; }
            start_job(&j, "Saving");
        }
        gfx_sleep_ms(30);
    }
}

static int main_window(void)
{
    ui_ctx U, *u = &U;
    int i;
    if (gfx_init_window("Mail - rozmail", 1200, 720) < 0) { fprintf(stderr, "rozmail: needs the desktop (or try `rozmail help`)\n"); return 1; }
    ui_init(u);
    g_font = gfx_font_system(0, 15);
    g_small = gfx_font_system(0, 13);
    g_big = gfx_font_system(0, 21);
    g_bold = gfx_font_load_ttf("/usr/share/fonts/Inter-SemiBold.ttf", 15, 0);
    g_sbold = gfx_font_load_ttf("/usr/share/fonts/Inter-SemiBold.ttf", 13, 0);
    if (!g_small) g_small = g_font;
    if (!g_big) g_big = g_font;
    cal_set_fonts(g_font, g_small, g_bold, g_sbold, g_big);
    cal_load();
    signal(SIGPIPE, SIG_IGN);
    ui_conf_load();
    pins_load();
    if (!g_have_acct || !g_acct.pass[0]) {
        g_setup = 1;
        g_form = g_acct;
        if (!g_form.imap_host[0]) mc_account_gmail(&g_form);
    } else {
        index_load();
        snip_load();
        refresh();
        start_tray();
    }
    while (ui_run(u)) {
        gfx_surface *S = u->s;
        struct result *r = NULL;
        int act = 0, top, cx, cw, chh, G, fw, lw, modal, sv[6] = { 0 };
        const char *hint = NULL;
        long now = gfx_ticks_ms();
        rm_palette_update();
        pthread_mutex_lock(&g_mx);
        if (g_res) { r = g_res; g_res = NULL; }
        pthread_mutex_unlock(&g_mx);
        if (r) apply_result(r);
        if (g_undo.on && now > g_undo.until) commit_undo();
        pump_queue();
        if (g_want_open && !g_busy && !g_setup) open_message(g_hsel);
        gfx_clear(S, P.outer);
        if (g_setup) {
            const struct ui_theme *T = ui_theme_get();
            gfx_clear(S, T->window_bg);
            draw_setup(u);
            if (rm_icon_button(u, RI_HELP, u->w - 44, 8, 34, 30, 0, "Help (F1)", &hint) || u->key == GFX_KEY_F1) act = M_HELP;
            if (u->key == 17) ui_quit(u);
            if (u->key == GFX_KEY_ESC && g_have_acct) g_setup = 0;
            if (act == M_HELP) { const char *a[] = { "help", "rozmail", NULL }; ui_launch(a, NULL); }
            u->tick_ms = g_busy ? 250 : 60000;
            continue;
        }
        G = gap();
        modal = cal_dialog_open();
        {   /* 2.0 ভাগ ২: appointment-এর কার্ড খোলা থাকলে পেছনের সব কিছু চাপ পায় না */
            if (modal) {
                sv[0] = u->pressed; sv[1] = u->rpressed; sv[2] = u->wheel; sv[3] = u->key; sv[4] = u->mx; sv[5] = u->my;
                u->pressed = u->rpressed = u->wheel = u->key = 0; u->mx = u->my = -1000;
            }
            act = draw_rail(u, u->h - SBH, &hint);
            { int a2 = draw_topbar(u, RAIL, u->w - RAIL - 8, &hint); if (a2) act = a2; }
            { int a2 = draw_ribbon(u, RAIL, TOPH, u->w - RAIL - 8, &hint); if (a2) act = a2; }
            top = TOPH + TABH + TBH + G + 2;
            if (g_mode == 1) cal_draw(u, RAIL, top, u->w - RAIL - 8, u->h - top - SBH - (P.classic ? 0 : 2), &hint);
        }
        if (g_mode == 1) goto after_panes;
        cx = RAIL;
        cw = u->w - RAIL - 8;
        chh = u->h - top - SBH - (P.classic ? 0 : 2);
        if (g_ui.fw < 160) g_ui.fw = 160;
        if (g_ui.fw > 380) g_ui.fw = 380;
        fw = g_ui.pane ? g_ui.fw : 0;
        if (fw) draw_folders(u, cx, top, fw, chh);
        cx += fw ? fw + (G ? G : 2) : 0;
        cw -= fw ? fw + (G ? G : 2) : 0;
        if (g_ui.readpos == 0) {                        /* পড়ার পাতা ডানে */
            lw = g_ui.lw;
            if (lw > cw - 340) lw = cw - 340;
            if (lw < 300) lw = 300;
            draw_list(u, cx, top, lw, chh, &hint);
            draw_reader(u, cx + lw + (G ? G : 2), top, cw - lw - (G ? G : 2), chh, &hint);
            /* টানার জায়গা */
            if (u->pressed && ui_hover(u, cx + lw - 2, top, (G ? G : 2) + 4, chh)) g_drag = 2;
            if (g_drag == 2) { g_ui.lw = u->mx - cx; g_wrap_w = 0; }
        } else {                                        /* নিচে */
            int lh = g_ui.lh;
            if (lh > chh - 160) lh = chh - 160;
            if (lh < 160) lh = 160;
            draw_list(u, cx, top, cw, lh, &hint);
            draw_reader(u, cx, top + lh + (G ? G : 2), cw, chh - lh - (G ? G : 2), &hint);
            if (u->pressed && ui_hover(u, cx, top + lh - 2, cw, (G ? G : 2) + 4)) g_drag = 3;
            if (g_drag == 3) g_ui.lh = u->my - top;
        }
        if (fw && u->pressed && ui_hover(u, RAIL + fw - 2, top, (G ? G : 2) + 4, chh)) g_drag = 1;
        if (g_drag == 1) g_ui.fw = u->mx - RAIL;
        if (g_drag && !(u->buttons & GFX_BUTTON_LEFT)) { g_drag = 0; ui_conf_save(); }
    after_panes:
        /* অবস্থা-বার */
        {
            char s[400];
            int busy = g_busy && strcmp(g_busy_what, "Loading previews");
            gfx_fill_rect(S, 0, u->h - SBH, u->w, SBH, P.outer);
            if (busy && g_ptotal > 0)               /* ৩১গ: বড় অংশ নামছে */
                snprintf(s, sizeof(s), "%s...  %lu%% of %lu.%lu MB  (%ld s)", g_busy_what, (unsigned long)(g_pdone * 100 / g_ptotal),
                         (unsigned long)(g_ptotal / 1048576), (unsigned long)(g_ptotal % 1048576 * 10 / 1048576),
                         (gfx_ticks_ms() - g_busy_since) / 1000);
            else if (busy) snprintf(s, sizeof(s), "%s...  %ld s", g_busy_what, (gfx_ticks_ms() - g_busy_since) / 1000);
            else snprintf(s, sizeof(s), "%s", hint ? hint : g_status);
            gfx_text(S, g_small, RAIL, u->h - SBH + 4, s, P.dim);
            if (g_acct.email[0]) {
                int ew = gfx_text_width(g_small, g_acct.email);
                rm_fill_circle(S, u->w - ew - 24, u->h - SBH / 2, 3.5f, g_im.s ? GFX_RGB(16, 160, 60) : P.dim);
                gfx_text(S, g_small, u->w - ew - 14, u->h - SBH + 4, g_acct.email, P.dim);
            }
        }
        /* toast (Undo) */
        if (now < g_toast_until) {
            int tw = gfx_text_width(g_font, g_toast) + (g_toast_undo ? 100 : 40), th = 44;
            int tx = (u->w - tw) / 2, ty = u->h - SBH - th - 16;
            long left = g_toast_until - now;
            if (left < 250 && !P.classic) ty += (int)((250 - left) * 40 / 250);     /* নেমে যাওয়া */
            rm_shadow(S, tx, ty + 2, tw, th, 8, 10, P.dark ? 120 : 60);
            rm_fill_rrect(S, tx, ty, tw, th, P.radius ? 8 : 0, P.dark ? rm_mix(P.card, GFX_RGB(255, 255, 255), 10) : GFX_RGB(36, 36, 36));
            gfx_text(S, g_font, tx + 20, ty + 13, g_toast, P.dark ? P.text : GFX_RGB(255, 255, 255));
            if (g_toast_undo && g_undo.on) {
                int ux = tx + tw - 76, hov = ui_hover(u, ux - 6, ty + 6, 66, 32);
                if (hov) rm_fill_rrect(S, ux - 6, ty + 6, 66, 32, 5, rm_alpha(GFX_RGB(255, 255, 255), 30));
                text_bold(S, g_bold, g_font, ux + 6, ty + 13, "Undo", P.dark ? P.accent : GFX_RGB(140, 200, 255));
                if (ui_clicked(u, ux - 6, ty + 6, 66, 32)) act = M_UNDO;
            }
        }
        /* কী — ধাপ ৩১গ/৩৩গ-এর তালিকা-চলাচল + আগের মেনুর সব শর্টকাট */
        if (u->key && g_mode == 1) {                 /* Calendar: সাধারণ কী (বাকিগুলো cal_draw নেয়) */
            int k = u->key;
            if (k == 14) cal_new_event(0);
            else if (k == 17) act = M_QUIT;
            else if (k == GFX_KEY_F1) act = M_HELP;
            else if (k == '1' && (u->mods & GFX_MOD_CTRL)) g_mode = 0;
            u->key = 0;
        }
        if (u->key && (u->mods & GFX_MOD_CTRL) && u->key == '2') { g_mode = 1; u->key = 0; }
        if (u->key) {
            int k = u->key, shift = u->mods & GFX_MOD_SHIFT;
            int vp;
            build_view();
            vp = view_pos(g_hsel);
            if ((k == GFX_KEY_DOWN || k == GFX_KEY_UP) && shift && g_hsel >= 0 && g_hsel < g_nhdrs && vp >= 0) {   /* ৩১গ: Shift+তীর = বাছাই বাড়ানো */
                int np = vp + (k == GFX_KEY_DOWN ? 1 : -1);
                if (np >= 0 && np < g_nv) {
                    g_hdrs[g_hsel].marked = 1;
                    g_hdrs[g_vw[np]].marked = 1;
                    g_hsel = g_vw[np];
                    ensure_visible(g_hsel);
                }
                k = 0;
            } else if (k == 1) {                      /* Ctrl+A = সব বাছাই */
                for (i = 0; i < g_nv; i++) g_hdrs[g_vw[i]].marked = 1;
                snprintf(g_status, sizeof(g_status), "%d selected - Del deletes them, Ctrl+U marks read/unread", g_nv);
                k = 0;
            } else if (k == GFX_KEY_DOWN || k == GFX_KEY_UP || k == GFX_KEY_HOME || k == GFX_KEY_END)
                for (i = 0; i < g_nhdrs; i++) g_hdrs[i].marked = 0;
            if (k == GFX_KEY_DOWN && vp + 1 < g_nv) { vp++; g_hsel = g_vw[vp]; ensure_visible(g_hsel); open_message(g_hsel); }
            else if (k == GFX_KEY_DOWN && g_nv && vp + 1 >= g_nv) load_older();     /* শেষে Down = আরও পুরোনো */
            else if (k == GFX_KEY_UP && vp > 0) { vp--; g_hsel = g_vw[vp]; ensure_visible(g_hsel); open_message(g_hsel); }
            else if (k == GFX_KEY_HOME && g_nv) { g_hsel = g_vw[0]; g_lsc_t = 0; open_message(g_hsel); }
            else if (k == GFX_KEY_END && g_nv) { g_hsel = g_vw[g_nv - 1]; ensure_visible(g_hsel); open_message(g_hsel); }
            else if (k == GFX_KEY_PAGE_DOWN) g_rsc_t += 10 * (gfx_font_height(g_font) + 5);
            else if (k == GFX_KEY_PAGE_UP) g_rsc_t -= 10 * (gfx_font_height(g_font) + 5);
            else if (k == GFX_KEY_DELETE) act = M_DELETE;
            else if (k == '\b' && u->focus == 0) act = M_ARCHIVE;
            else if (k == GFX_KEY_INSERT) act = M_FLAG;
            else if (k == GFX_KEY_F1) act = M_HELP;
            else if (k == GFX_KEY_F5) act = M_REFRESH;
            else if (k == GFX_KEY_F10) act = M_MENU;
            else if (k == GFX_KEY_ESC && g_searching) { g_search[0] = '\0'; g_searching = 0; refresh(); }
            else if (k == 6) act = M_SEARCH;           /* Ctrl+F */
            else if (k == 14) act = M_NEW;             /* Ctrl+N */
            else if (k == 17) act = M_QUIT;            /* Ctrl+Q */
            else if (k == 18) act = M_REPLY;           /* Ctrl+R */
            else if (k == 5) act = M_REPLYALL;         /* Ctrl+E */
            else if (k == 12) act = M_FORWARD;         /* Ctrl+L */
            else if (k == 21) act = M_SEEN;            /* Ctrl+U */
            else if (k == 3) act = M_COPY;             /* Ctrl+C */
            else if (k == 26) act = M_UNDO;            /* Ctrl+Z */
        }
        if (act == M_MENU) {
            act = ui_popup_menu(MI_ALL, (int)(sizeof(MI_ALL) / sizeof(MI_ALL[0])), RAIL + 200, TOPH + TABH + TBH);
            if (act < 0) act = 0;
        }
        switch (act) {
        case M_NEW: compose(0); break;
        case M_REFRESH: if (g_prev_busy == 2) g_prev_busy = 0; refresh(); break;
        case M_ACCOUNT: g_form = g_acct; g_setup = 1; break;
        case M_QUIT: ui_quit(u); break;
        case M_REPLY: compose(1); break;
        case M_REPLYALL: compose(2); break;
        case M_FORWARD: compose(3); break;
        case M_DELETE: delete_selected(); break;
        case M_ARCHIVE: act_move(1, NULL, NULL); break;
        case M_JUNK: act_move(strcmp(role_of(g_folder), "junk") ? 2 : 4, NULL, NULL); break;
        case M_MOVE: { int f = choose_folder(RAIL + 400, TOPH + TABH + TBH); if (f >= 0) act_move(3, g_folders[f].raw, NULL); break; }
        case M_SEEN: toggle_seen(); break;
        case M_FLAG: act_flag(NULL); break;
        case M_PIN: act_pin(NULL); break;
        case M_UNDO: undo_last(); break;
        case M_PANE: g_ui.pane = !g_ui.pane; g_wrap_w = 0; ui_conf_save(); break;
        case M_COPY:                                  /* ধাপ ৩৩ঙ: বাছাই থাকলে শুধু সেটুকু */
            if (g_view.text) {
                long a = g_sa < g_sb ? g_sa : g_sb, b = g_sa < g_sb ? g_sb : g_sa;
                if (a >= 0 && b > a) { ui_clip_set(g_view.text + a, (int)(b - a)); toast("Copied the selected text.", 0); }
                else { ui_clip_set(g_view.text, (int)strlen(g_view.text)); toast("Copied the text.", 0); }
            }
            break;
        case M_SAVEALL:
            if (g_view.nparts) attachment_menu(0, u->w / 2, u->h / 2);
            break;
        case M_SEARCH: {
            char q[256];
            snprintf(q, sizeof(q), "%s", g_search);
            if (ui_inputbox("Search", "Search this folder (Gmail: same as the web search box):", q, sizeof(q)) && q[0]) {
                snprintf(g_search, sizeof(g_search), "%s", q);
                start_search();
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
        if (modal) {                                  /* 2.0 ভাগ ২: appointment-এর কার্ড সবার ওপরে */
            u->pressed = sv[0]; u->rpressed = sv[1]; u->wheel = sv[2]; u->key = sv[3]; u->mx = sv[4]; u->my = sv[5];
        }
        cal_dialog(u, &hint);
        /* মসৃণ নড়াচড়া চলার সময় ঘন ঘন ফ্রেম, নইলে মিনিটে একবার (ঘড়ি) */
        if ((!P.classic && ((int)g_lsc != g_lsc_t || (int)g_rsc != g_rsc_t)) || g_drag || g_sdrag || (u->buttons & GFX_BUTTON_LEFT)) u->tick_ms = 16;
        else if (g_mode == 1 || cal_dialog_open()) u->tick_ms = 30000;   /* এখনকার সময়ের দাগ */
        else if (now < g_toast_until || g_undo.on) u->tick_ms = 100;
        else u->tick_ms = g_busy || g_nq ? 120 : 60000;
    }
    finish_jobs();
    gfx_quit();
    return 0;
}

int main(int argc, char **argv)
{
    g_have_acct = mc_account_load(&g_acct);
    if (argc > 1 && !strcmp(argv[1], "--tray")) return tray_main();
    if (argc > 3 && !strcmp(argv[1], "--remind")) return cal_remind_window(argv[2], atol(argv[3]));   /* 2.0 ভাগ ২ */
    if (argc > 1 && !strcmp(argv[1], "--calendar")) { g_mode = 1; argc = 1; }
    if (argc > 1 && !strcmp(argv[1], "--compose")) return compose_main(argc > 2 ? argv[2] : NULL);
    if (argc > 1) return cli_main(argc, argv);
    return main_window();
}
