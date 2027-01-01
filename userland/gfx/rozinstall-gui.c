/* rozOS — Install rozOS: rozinstall-এর জানালা (ধাপ ৩০খ)
 *
 *   rozinstall-gui        (Start > System > Install rozOS)
 *
 * ধাপে ধাপে: ১ ডিস্ক বাছাই → ২ নতুন/Upgrade আর root-এর মাপ → ৩ সতর্কতা + ডিস্কের নাম টাইপ →
 * ৪ অগ্রগতি → ৫ শেষ (Restart now)। আসল কাজ করে টার্মিনালের `rozinstall` — এটা তাকে
 *   rozinstall --disk NAME --fresh|--upgrade --confirm X [--root-mib N] --machine
 * দিয়ে চালায় আর তার "@stage / @pct / @done / @error" সারি পড়ে। তাই দুটোর কাজ হুবহু এক।
 * ধাপ ৩৬ছ: "@all" (পুরো কাজের %) দিয়ে একটাই বড় অগ্রগতির দাগ — ধাপ বদলালেও শূন্যে ফেরে না;
 * "@info" (কত MiB/ফাইল, কত লেখা বাকি), চলার সময়, % সংখ্যা; % না জানা ধাপে নড়তে থাকা দাগ;
 * "@bios ok|no" — শেষে বলা হয় BIOS-এও চলবে কিনা।
 * ধাপ ৩৬ড: (১) অগ্রগতি আসল পিসিতে দেখাত না — কার্নেল O_NONBLOCK মানে না, তাই pipe-এর read আটকে থাকত
 * আর জানালা আঁকাই হতো না; এখন আগে poll() দেখে তবেই read। (২) "Update this rozOS from an ISO file":
 * যে ডিস্ক থেকে চলছে তার "rozOS data" ভাগের (Windows-এ সেই ড্রাইভ) .iso ফাইলের তালিকা (নতুনটা ওপরে,
 * Browse... দিয়ে অন্যখানেও) → যাচাই (rozinstall --iso-info) → rozinstall --iso FILE --self; শেষে
 * Restart now — নতুন সংস্করণ বসে চালুর সময়। (৩) অন্য ডিস্কে বসাতেও সিস্টেম ISO ফাইল থেকে নেওয়া যায়।
 * ধাপ ৩৮চ: `rozinstall-gui --update ISO` — rozupdate নামানো ISO নিয়ে সরাসরি "Update this rozOS" নিশ্চিতকরণে
 * আসে (ডিস্ক/ISO বাছাই নেই); শেষে "Restart your PC" (এখন না করলে পরের চালুতে নতুনটা বসে)।
 * ধাপ ৪২ai: নতুন ইনস্টলে নিশ্চিত করার আগে আরেকটা পাতা (step 5) — নতুন ডিস্কের প্রথম অ্যাকাউন্ট, rozsetup-এর একই ঘর আর নিয়ম।
 * যাচাই হয় ডিস্ক মোছার আগে (rozauthd --setup -); বানায় rozinstall --account, তথ্য যায় তার stdin-এ। "later" = আগের মতো। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <dirent.h>
#include <poll.h>
#include <time.h>
#include <rozos.h>
#include <rozui.h>
#include <rozgfx.h>
#include <rozauth.h>                         /* ধাপ ৪২দ */
#include <rozsetup.h>                        /* ধাপ ৪২ai */
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

#define WIN_W 720
#define WIN_H 520
#define MAXD  64
#define GIB   (1024ull * 1024ull * 1024ull)
#define MIB   (1024ull * 1024ull)

static struct rozos_diskinfo dk[MAXD];
static int ndk;

struct cand {                         /* তালিকার একটা ডিস্ক */
    int idx;                          /* dk[]-তে */
    int ok;                           /* বসানো যায় */
    int has_rozos;
    char why[80];                     /* না গেলে কেন */
    char line[200];
};
static struct cand cd[MAXD];
static const char *cd_lines[MAXD];
static int ncd, sel = -1, top;

static int step;                      /* 0 ডিস্ক, 1 অপশন, 2 নিশ্চিত, 3 চলছে, 4 শেষ; ৩৬ড: 10 ISO বাছাই, 11 নিজের আপডেট নিশ্চিত */

/* ধাপ ৩৬ড: ISO ফাইল */
static char self_disk[32];            /* rozOS যে ডিস্ক থেকে চলছে (তাতে rozOS root) — "" = ISO/পেন ড্রাইভ থেকে */
static char data_dir[160];            /* তার "rozOS data" ভাগ কোথায় mount (Windows-এ G: ইত্যাদি) */
static int iso_self;                  /* 1 = নিজেকে আপডেট, 0 = অন্য ডিস্কে বসানোর সিস্টেম */
static int iso_return;                /* ISO বাছাই শেষে কোন ধাপে ফেরা */
static char iso_path[512];            /* বাছাই করা ISO ("" = নেই) */
static char iso_ver[48];
static unsigned long long iso_mib;
#define MAXISO 40
static struct { char path[512]; long long size; long mtime; } isos[MAXISO];
static char iso_lines_buf[MAXISO][200];
static const char *iso_lines[MAXISO];
static int niso, iso_sel = -1, iso_top;
static int mode_fresh = 1;            /* 1 নতুন, 0 Upgrade */
static int root_gib = 100, root_max = 100;
/* ধাপ ৪১প: নতুন ইনস্টলে root-এ ext3-এর journal। ধাপ ৪১র: সব মাপের root-এ নিজে থেকে টিক (আগে শুধু 256 GiB বা বড় হলে);
 * পুরোনো ISO বাছলে টিক ছাড়া। ইউজার একবার নিজে বদলালে তার বাছাই থাকে। */
static int want_journal = 1, journal_touched;

/* ধাপ ৪১র: ISO-র rozOS 0.41.15-এর আগের (বা অজানা) হলে তার কার্নেল journal লেখে না, 0.41.13-এর আগেরটা বিদ্যুৎ যাওয়া
 * journal-সহ ডিস্ক mount-ই করতে পারে না — তাই তখন ডিফল্ট journal নয় */
static int iso_no_journal(const char *v)
{
    int a, b, c;
    if (sscanf(v, "%d.%d.%d", &a, &b, &c) != 3) return 1;
    return a * 1000000 + b * 1000 + c < 41015;
}

static char confirm[32];
/* ধাপ ৪২ai */
static int acct_mode;                  /* 0 পাতা নেই (Upgrade, পুরোনো ISO), 1 ঘরগুলো, 2 কপির সাথে আসা অ্যাকাউন্ট */
static int acct_later, acct_admin, acct_auto = 1, acct_focus;
static char a_full[121], a_name[RA_NAME + 1], a_sug[RA_NAME + 1], a_pw[RA_PW + 1], a_pw2[RA_PW + 1], a_ad[RA_PW + 1], a_ad2[RA_PW + 1];
static char acct_who[200], acct_done[200];
static char account[RS_MAX];           /* যাচাই করা ৬ লাইন; "" = পরে */
static char status[160] = "";

/* চলমান rozinstall */
static pid_t child = -1;
static int child_fd = -1;
static char inbuf[1024];
static int inlen;
static char stage_text[160] = "Starting...";
static int pct = -1, failed, done_ok;
static char err_text[200];
static int all_pct = -1;              /* ধাপ ৩৬ছ: পুরো কাজের % */
static char info_text[160];
static long start_ms;
static int from_ota;                   /* ধাপ ৩৮চ: rozupdate থেকে (--update ISO) */
static int bios_state = -1;           /* -1 জানা নেই, 0 না, 1 হ্যাঁ */
static char log_buf[16][160];
static const char *log_lines[16];
static int nlog, log_sel = -1, log_top;

static void size_str(unsigned long long b, char *out, size_t n)
{
    if (b >= GIB) snprintf(out, n, "%llu.%llu GiB", b / GIB, (b % GIB) * 10 / GIB);
    else snprintf(out, n, "%llu MiB", b / MIB);
}

/* এই ডিস্কের কোনো partition "/" বা "/boot"-এ mount আছে কিনা */
static int runs_from(const char *disk)
{
    static char buf[8192];
    char *line, *save = NULL;
    long n = rozos_mounts(buf, sizeof(buf) - 1);
    size_t dl = strlen(disk);
    if (n < 0) return 0;
    buf[n] = '\0';
    for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char src[64], path[128];
        if (sscanf(line, "%63s %127s", src, path) != 2) continue;
        if (strncmp(src, disk, dl) || (src[dl] && (src[dl] < '0' || src[dl] > '9'))) continue;
        if (!strcmp(path, "/") || !strcmp(path, "/boot")) return 1;
    }
    return 0;
}

static void load(void)
{
    int i, j;
    long n = rozos_diskctl(ROZOS_DISK_LIST, NULL, dk, sizeof(dk));
    ndk = n > 0 ? (int)n : 0;
    ncd = 0;
    sel = -1;
    top = 0;
    if (n < 0) snprintf(status, sizeof(status), "This kernel cannot list disks (needs rozOS 0.31 or newer).");
    for (i = 0; i < ndk && ncd < MAXD; i++) {
        struct rozos_diskinfo *d = &dk[i];
        struct cand *c;
        char sz[32], what[120];
        int np = 0, b = 0, r = 0;
        if (d->part_number || d->offline) continue;
        c = &cd[ncd];
        memset(c, 0, sizeof(*c));
        c->idx = i;
        what[0] = '\0';
        for (j = 0; j < ndk; j++) {
            if (strcmp(dk[j].parent, d->name) || dk[j].offline) continue;
            if (!strcmp(dk[j].part_label, "rozOS boot")) b = 1;
            if (!strcmp(dk[j].part_label, "rozOS root")) r = 1;
            if (np++ < 3) {
                size_t l = strlen(what);
                snprintf(what + l, sizeof(what) - l, "%s%s", np > 1 ? ", " : "",
                         dk[j].part_label[0] ? dk[j].part_label : dk[j].part_type);
            }
        }
        if (!np) snprintf(what, sizeof(what), "empty");
        c->has_rozos = b && r;
        c->ok = 1;
        if (runs_from(d->name)) { c->ok = 0; snprintf(c->why, sizeof(c->why), "rozOS runs from this disk now"); }
        else if (d->sector_size != 512) { c->ok = 0; snprintf(c->why, sizeof(c->why), "not a 512-byte sector disk"); }
        else if (d->sector_count * 512ull < 2 * GIB) { c->ok = 0; snprintf(c->why, sizeof(c->why), "smaller than 2 GiB"); }
        size_str(d->sector_count * d->sector_size, sz, sizeof(sz));
        if (c->ok)
            snprintf(c->line, sizeof(c->line), "%-6s %-22.22s %10s  %-3s  %s%s", d->name,
                     d->model[0] ? d->model : "-", sz, d->removable ? "USB" : "", what, c->has_rozos ? "  [rozOS]" : "");
        else                                           /* কেন নয় — আগে, যাতে চোখে পড়ে */
            snprintf(c->line, sizeof(c->line), "%-6s %-22.22s %10s  %-3s  (cannot: %s)", d->name,
                     d->model[0] ? d->model : "-", sz, d->removable ? "USB" : "", c->why);
        cd_lines[ncd] = c->line;
        ncd++;
    }
    if (ncd && n >= 0) snprintf(status, sizeof(status), "%d disk(s). Choose the disk for rozOS.", ncd);
    {   /* ধাপ ৩৬ড: কোন ডিস্ক থেকে চলছি, তার data ভাগ কোথায় */
        static char buf[8192];
        char *line, *save = NULL, rootsrc[64] = "";
        long r = rozos_mounts(buf, sizeof(buf) - 1);
        self_disk[0] = data_dir[0] = '\0';
        if (r >= 0) {
            buf[r] = '\0';
            for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
                char src[64], path[128];
                if (sscanf(line, "%63s %127s", src, path) == 2 && !strcmp(path, "/")) snprintf(rootsrc, sizeof(rootsrc), "%s", src);
            }
        }
        for (i = 0; i < ndk; i++)
            if (!strcmp(dk[i].name, rootsrc) && dk[i].part_number && !strcmp(dk[i].part_label, "rozOS root"))
                snprintf(self_disk, sizeof(self_disk), "%s", dk[i].parent);
        if (self_disk[0] && (r = rozos_mounts(buf, sizeof(buf) - 1)) >= 0) {
            buf[r] = '\0';
            save = NULL;
            for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
                char src[64], path[128];
                if (sscanf(line, "%63s %127s", src, path) != 2) continue;
                for (i = 0; i < ndk; i++)
                    if (!strcmp(dk[i].name, src) && !strcmp(dk[i].parent, self_disk) && !strcmp(dk[i].part_label, "rozOS data"))
                        snprintf(data_dir, sizeof(data_dir), "%s", path);
            }
        }
    }
}

/* ধাপ ৩৬ড: .iso ফাইল খোঁজা — data ভাগ (আর তার এক ধাপ ভেতরের ফোল্ডার), /home, /home/Downloads, /mnt/usb */
static void iso_scan_dir(const char *dir, int depth)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d)) && niso < MAXISO) {
        char p[512];
        struct stat st;
        size_t l = strlen(e->d_name);
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof(p), "%s/%s", strcmp(dir, "/") ? dir : "", e->d_name);
        if (stat(p, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) { if (depth > 0) iso_scan_dir(p, depth - 1); continue; }
        if (l > 4 && !strcasecmp(e->d_name + l - 4, ".iso")) {
            int k;
            for (k = 0; k < niso; k++) if (!strcmp(isos[k].path, p)) break;
            if (k < niso) continue;
            snprintf(isos[niso].path, sizeof(isos[0].path), "%s", p);
            isos[niso].size = (long long)st.st_size;
            isos[niso].mtime = (long)st.st_mtime;
            niso++;
        }
    }
    if (d) closedir(d);
}

static void iso_scan(void)
{
    int i, j;
    niso = 0;
    iso_sel = -1;
    iso_top = 0;
    if (data_dir[0]) iso_scan_dir(data_dir, 1);
    iso_scan_dir(roz_home(""), 0);
    iso_scan_dir(roz_home("Downloads"), 0);
    iso_scan_dir("/mnt/usb", 1);
    for (i = 0; i < niso; i++)                         /* নতুনটা ওপরে */
        for (j = i + 1; j < niso; j++)
            if (isos[j].mtime > isos[i].mtime) {
                char tp[512]; long long ts = isos[i].size; long tm = isos[i].mtime;
                memcpy(tp, isos[i].path, sizeof(tp));
                memcpy(isos[i].path, isos[j].path, sizeof(tp)); isos[i].size = isos[j].size; isos[i].mtime = isos[j].mtime;
                memcpy(isos[j].path, tp, sizeof(tp)); isos[j].size = ts; isos[j].mtime = tm;
            }
    for (i = 0; i < niso; i++) {
        char when[32], sz[32];
        time_t t = (time_t)isos[i].mtime;
        struct tm *tm = localtime(&t);
        if (tm) strftime(when, sizeof(when), "%Y-%m-%d %H:%M", tm); else snprintf(when, sizeof(when), "?");
        size_str((unsigned long long)isos[i].size, sz, sizeof(sz));
        snprintf(iso_lines_buf[i], sizeof(iso_lines_buf[0]), "%s   %9s   %s", when, sz, isos[i].path);
        iso_lines[i] = iso_lines_buf[i];
    }
    if (niso) iso_sel = 0;
}

/* `rozinstall --iso-info PATH` — "@iso VERSION MiB" বা "@error ..."; 0 = ঠিক */
static int iso_check(const char *path, char *err, size_t en)
{
    int p[2], st;
    pid_t pid;
    char out[512];
    size_t ol = 0;
    ssize_t r;
    if (pipe(p) < 0) { snprintf(err, en, "pipe: %s", strerror(errno)); return -1; }
    pid = fork();
    if (pid < 0) { close(p[0]); close(p[1]); snprintf(err, en, "fork: %s", strerror(errno)); return -1; }
    if (pid == 0) {
        dup2(p[1], 1);
        dup2(p[1], 2);
        close(p[0]);
        close(p[1]);
        execl("/bin/rozinstall", "rozinstall", "--machine", "--iso-info", path, (char *)NULL);
        _exit(127);
    }
    close(p[1]);
    while (ol < sizeof(out) - 1 && (r = read(p[0], out + ol, sizeof(out) - 1 - ol)) > 0) ol += (size_t)r;
    out[ol] = '\0';
    close(p[0]);
    waitpid(pid, &st, 0);
    {
        char *a = strstr(out, "@iso "), *e = strstr(out, "@error ");
        if (a && sscanf(a + 5, "%47s %llu", iso_ver, &iso_mib) == 2) return 0;
        if (e) { e += 7; e[strcspn(e, "\n")] = '\0'; snprintf(err, en, "%s", e); }
        else snprintf(err, en, "this file cannot be read as a rozOS ISO");
    }
    return -1;
}

static struct rozos_diskinfo *cur_disk(void) { return sel >= 0 && sel < ncd ? &dk[cd[sel].idx] : NULL; }

static void log_add(const char *t)
{
    int i;
    if (nlog == 16) {
        for (i = 1; i < 16; i++) memcpy(log_buf[i - 1], log_buf[i], sizeof(log_buf[0]));
        nlog--;
    }
    snprintf(log_buf[nlog], sizeof(log_buf[0]), "%s", t);
    nlog++;
    for (i = 0; i < nlog; i++) log_lines[i] = log_buf[i];
}

/* ---------- ধাপ ৪২ai: প্রথম অ্যাকাউন্ট ---------- */
static void acct_plan(void)
{
    acct_mode = 0;
    if (!mode_fresh || iso_self) return;
    if (iso_path[0]) { acct_mode = rs_version_ok(iso_ver); return; }
    acct_mode = !rs_from_boot_image() && rs_accounts(acct_who, sizeof(acct_who)) ? 2 : 1;
}

static void acct_wipe(void)
{
    ra_wipe(a_pw, sizeof(a_pw)); ra_wipe(a_pw2, sizeof(a_pw2)); ra_wipe(a_ad, sizeof(a_ad)); ra_wipe(a_ad2, sizeof(a_ad2));
    ra_wipe(account, sizeof(account));
}

static void acct_suggest(const char *full, char *o)    /* "Taimur Rahman" → "taimur" (rozsetup-এর মতো) */
{
    int n = 0;
    for (; *full && n < RA_NAME; full++) {
        char c = *full >= 'A' && *full <= 'Z' ? (char)(*full + 32) : *full;
        if (c == ' ' && n) break;
        if ((c >= 'a' && c <= 'z') || (n && c >= '0' && c <= '9')) o[n++] = c;
    }
    o[n] = 0;
}

static int acct_check(void)                            /* 1 = এগোনো যায়; নইলে কারণ status-এ */
{
    account[0] = 0;
    status[0] = 0;
    if (acct_mode != 1 || acct_later) return 1;
    if (!a_name[0]) snprintf(status, sizeof(status), "Type a user name.");
    else if (strcmp(a_pw, a_pw2)) snprintf(status, sizeof(status), "The two passwords are not the same.");
    else if (!acct_admin && !a_ad[0]) snprintf(status, sizeof(status), "Choose an admin password: somebody must be able to change the system.");
    else if (!acct_admin && strcmp(a_ad, a_ad2)) snprintf(status, sizeof(status), "The two admin passwords are not the same.");
    else {
        snprintf(account, sizeof(account), "%s\n%s\n%s\n%s\n%s\n%s\n", a_name, a_full, a_pw, acct_admin ? "" : a_ad,
                 acct_admin ? "administrator" : "standard", acct_auto ? "auto" : "ask");
        if (rs_run("-", account, status, sizeof(status)) == 0) { status[0] = 0; return 1; }
        ra_wipe(account, sizeof(account));
    }
    return 0;
}

static void acct_page(ui_ctx *u, int m, int y, int W)
{
    gfx_surface *s = u->s;
    const struct ui_theme *t = ui_theme_get();
    int x = m + 166, was = acct_later;
    if (acct_mode == 2) {
        char buf[260];
        ui_label(s, m, y, "The new disk gets a copy of this rozOS, with the accounts that are here now:", t->text);
        snprintf(buf, sizeof(buf), "%s", acct_who);
        ui_label(s, m + 12, y + 26, buf, t->accent);
        ui_label(s, m, y + 52, "You sign in there with the same names and passwords. Nothing more to fill in.", t->text);
        return;
    }
    ui_do_radio(u, m, y, "Make my account now", &acct_later, 0);
    ui_do_radio(u, m + 300, y, "Later, when the new disk starts", &acct_later, 1);
    if (was != acct_later) { acct_focus = !acct_later; status[0] = 0; ui_redraw(u); }
    y += 32;
    if (acct_later) {
        ui_label(s, m, y, "The first time the new disk starts, a window asks for your account.", t->text_dim);
        return;
    }
    ui_label(s, m, y + 4, "Your name", t->text);
    if (acct_focus) { ui_focus_next(u); acct_focus = 0; }
    if (ui_do_textbox(u, x, y, 240, a_full, (int)sizeof(a_full)) == 1 && !strcmp(a_name, a_sug)) { acct_suggest(a_full, a_sug); strcpy(a_name, a_sug); }
    y += 32;
    ui_label(s, m, y + 4, "User name", t->text);
    ui_do_textbox(u, x, y, 240, a_name, (int)sizeof(a_name));
    ui_label(s, x + 252, y + 4, "a-z 0-9 _ -", t->text_dim);
    y += 32;
    ui_label(s, m, y + 4, "Password", t->text);
    ui_do_password(u, x, y, 240, a_pw, (int)sizeof(a_pw));
    y += 32;
    ui_label(s, m, y + 4, "Password again", t->text);
    ui_do_password(u, x, y, 240, a_pw2, (int)sizeof(a_pw2));
    y += 38;
    ui_do_radio(u, m, y, "Standard (recommended): updates and signed programs, no system changes", &acct_admin, 0);
    ui_do_radio(u, m, y + 26, "Administrator: may do everything after saying Yes", &acct_admin, 1);
    y += 58;
    if (!acct_admin) {
        ui_label(s, m, y, "Admin password, asked only for big changes (firewall, disks). Not the same as yours:", t->text_dim);
        ui_do_password(u, x, y + 22, 170, a_ad, (int)sizeof(a_ad));
        ui_label(s, x + 180, y + 26, "again", t->text);
        ui_do_password(u, x + 226, y + 22, 170, a_ad2, (int)sizeof(a_ad2));
        y += 60;
    }
    ui_do_check(u, m, y, "Sign in by itself when the computer starts", &acct_auto);
    if (!acct_admin && !a_pw[0]) ui_label(s, m, y + 26, "Without a password whoever uses this PC can open your files.", t->text_dim);
    (void)W;
}

static void start_install(void)
{
    struct rozos_diskinfo *d = cur_disk();
    int p[2], q[2] = { -1, -1 };
    char rootmib[32];
    const char *argv[16];
    int a = 0;
    if (!d && !iso_self) return;
    if (pipe(p) < 0) { failed = 1; snprintf(err_text, sizeof(err_text), "pipe: %s", strerror(errno)); return; }
    snprintf(rootmib, sizeof(rootmib), "%llu", (unsigned long long)root_gib * 1024ull);
    argv[a++] = "rozinstall";
    if (iso_path[0]) { argv[a++] = "--iso"; argv[a++] = iso_path; }   /* ধাপ ৩৬ড */
    if (iso_self) {
        argv[a++] = "--self";
        argv[a++] = "--confirm"; argv[a++] = "upgrade";
    } else {
    argv[a++] = "--disk"; argv[a++] = d->name;
    argv[a++] = mode_fresh ? "--fresh" : "--upgrade";
    argv[a++] = "--confirm"; argv[a++] = confirm;
    if (mode_fresh) { argv[a++] = "--root-mib"; argv[a++] = rootmib; }
    if (mode_fresh) argv[a++] = want_journal ? "--journal" : "--no-journal";   /* ধাপ ৪১প, ৪১র */
    if (mode_fresh && account[0]) {                       /* ধাপ ৪২ai: পাইপে আগেই লেখা (১ KiB, আটকায় না) */
        if (pipe(q) < 0) { failed = 1; snprintf(err_text, sizeof(err_text), "pipe: %s", strerror(errno)); close(p[0]); close(p[1]); return; }
        if (write(q[1], account, strlen(account)) < 0) { }
        argv[a++] = "--account";
    }
    }
    argv[a++] = "--machine";
    argv[a] = NULL;
    child = fork();
    if (child < 0) { failed = 1; snprintf(err_text, sizeof(err_text), "fork: %s", strerror(errno)); return; }
    if (child == 0) {
        int nul = q[0] >= 0 ? q[0] : open("/dev/null", O_RDONLY);
        if (q[1] >= 0) close(q[1]);              /* নইলে rozinstall stdin-এর শেষ পেত না */
        if (nul >= 0) { dup2(nul, 0); close(nul); }
        dup2(p[1], 1);
        dup2(p[1], 2);
        close(p[0]);
        close(p[1]);
        if (geteuid() != 0) {                    /* ধাপ ৪২দ: নামানো আপডেট যেকোনো অ্যাকাউন্ট বসাতে পারে; ডিস্ক বদলানো Administrator-এর */
            char *av[] = { "os-install", NULL };
            const int io[3] = { 0, 1, 2 };
            int st = 0, r;
            if (!from_ota) { printf("@error Only an administrator can do this (runas rozinstall)\n"); fflush(stdout); _exit(1); }
            r = ra_task(av, io, &st);
            if (r < 0) { printf("@error %s\n", ra_strerror(r)); fflush(stdout); }
            _exit(r < 0 ? 1 : st);
        }
        execv("/bin/rozinstall", (char *const *)argv);
        printf("@error cannot start /bin/rozinstall\n");
        _exit(127);
    }
    close(p[1]);
    if (q[0] >= 0) { close(q[0]); close(q[1]); }
    acct_wipe();
    acct_done[0] = 0;
    child_fd = p[0];
    fcntl(child_fd, F_SETFL, fcntl(child_fd, F_GETFL) | O_NONBLOCK);
    nlog = 0;
    pct = -1;
    all_pct = 0;
    info_text[0] = '\0';
    bios_state = -1;
    start_ms = gfx_ticks_ms();
    failed = done_ok = 0;
    err_text[0] = '\0';
    snprintf(stage_text, sizeof(stage_text), "Starting...");
}

static void handle_line(char *l)
{
    if (!strncmp(l, "@stage ", 7)) {
        snprintf(stage_text, sizeof(stage_text), "%s", l + 7);
        log_add(l + 7);
        pct = -1;
    } else if (!strncmp(l, "@pct ", 5)) {
        pct = atoi(l + 5);
    } else if (!strncmp(l, "@all ", 5)) {                 /* ধাপ ৩৬ছ */
        int a = atoi(l + 5);
        if (a > all_pct) all_pct = a > 100 ? 100 : a;
    } else if (!strncmp(l, "@info ", 6)) {
        snprintf(info_text, sizeof(info_text), "%s", l + 6);
    } else if (!strncmp(l, "@bios ", 6)) {
        bios_state = !strcmp(l + 6, "ok");
    } else if (!strncmp(l, "@account ", 9)) {             /* ধাপ ৪২ai: "ok NAME" বা "no কারণ" */
        snprintf(acct_done, sizeof(acct_done), "%s", l + 9);
    } else if (!strcmp(l, "@done")) {
        done_ok = 1;
        all_pct = 100;
    } else if (!strncmp(l, "@error ", 7)) {
        failed = 1;
        snprintf(err_text, sizeof(err_text), "%s", l + 7);
        log_add(l + 7);
    }
}

static void poll_child(void)
{
    int st;
    if (child_fd >= 0) {
        for (;;) {
            ssize_t r;
            char *nl;
            struct pollfd pf;
            /* ধাপ ৩৬ড: কার্নেল O_NONBLOCK মানে না — read আটকে থাকত, জানালা আঁকাই হতো না (অগ্রগতি দেখাত না) */
            pf.fd = child_fd;
            pf.events = POLLIN;
            pf.revents = 0;
            if (poll(&pf, 1, 0) <= 0 || !(pf.revents & (POLLIN | POLLHUP | POLLERR))) break;
            r = read(child_fd, inbuf + inlen, sizeof(inbuf) - 1 - (size_t)inlen);
            if (r <= 0) {
                if (r == 0) { close(child_fd); child_fd = -1; }
                break;
            }
            inlen += (int)r;
            inbuf[inlen] = '\0';
            while ((nl = strchr(inbuf, '\n')) != NULL) {
                char *cr;
                *nl = '\0';
                cr = strrchr(inbuf, '\r');                /* "\r  copying …" সারির শেষটুকু */
                handle_line(cr ? cr + 1 : inbuf);
                memmove(inbuf, nl + 1, (size_t)(inlen - (nl + 1 - inbuf)) + 1);
                inlen -= (int)(nl + 1 - inbuf);
            }
            if (inlen >= (int)sizeof(inbuf) - 1) inlen = 0;
        }
    }
    if (child > 0 && waitpid(child, &st, WNOHANG) == child) {
        child = -1;
        if (child_fd >= 0) {                              /* শেষের লেখা */
            ssize_t r;
            while ((r = read(child_fd, inbuf + inlen, sizeof(inbuf) - 1 - (size_t)inlen)) > 0) {
                char *nl;
                inlen += (int)r;
                inbuf[inlen] = '\0';
                while ((nl = strchr(inbuf, '\n')) != NULL) {
                    char *cr;
                    *nl = '\0';
                    cr = strrchr(inbuf, '\r');
                    handle_line(cr ? cr + 1 : inbuf);
                    memmove(inbuf, nl + 1, (size_t)(inlen - (nl + 1 - inbuf)) + 1);
                    inlen -= (int)(nl + 1 - inbuf);
                }
            }
            close(child_fd);
            child_fd = -1;
        }
        if (!done_ok && !failed) {
            failed = 1;
            snprintf(err_text, sizeof(err_text), "the installer stopped (exit %d)", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
        }
        step = 4;
    }
}

int main(int argc, char **argv)
{
    ui_ctx ui, *u = &ui;
    if (geteuid() != 0 && !(argc > 2 && !strcmp(argv[1], "--update"))) {     /* ধাপ ৪২ধ: ডিস্ক বদলানো Administrator-এর — অনুমতির জানালা */
        execl("/bin/runas", "runas", "-g", "/bin/rozinstall-gui", (char *)NULL);
        perror("runas");
        return 1;
    }
    if (gfx_init_window("Install rozOS", WIN_W, WIN_H) < 0) {
        fprintf(stderr, "rozinstall-gui: needs the desktop - in a terminal use: rozinstall\n");
        return 1;
    }
    ui_init(u);
    ui_ask_before_close(u, 1);
    load();
    if (argc > 2 && !strcmp(argv[1], "--update")) {       /* ধাপ ৩৮চ: rozupdate */
        char err[200];
        from_ota = 1;
        iso_self = 1;
        iso_return = 0;
        if (!self_disk[0])
            snprintf(status, sizeof(status), "This rozOS is not installed on a disk - it cannot update itself.");
        else if (iso_check(argv[2], err, sizeof(err)) == 0) {
            snprintf(iso_path, sizeof(iso_path), "%s", argv[2]);
            snprintf(status, sizeof(status), "Downloaded update: rozOS %s", iso_ver);
            step = 11;
        } else snprintf(status, sizeof(status), "%s", err);
    }

    while (ui_run(u)) {
        gfx_surface *s = u->s;
        const struct ui_theme *t = ui_theme_get();
        int W = u->w, H = u->h, m = 16, by = H - 24 - 44;
        struct rozos_diskinfo *d = cur_disk();
        char buf[200];

        if (step == 3) poll_child();
        u->tick_ms = step == 3 ? 200 : 0;

        gfx_clear(s, t->window_bg);
        ui_draw_icon(s, m, 12, 32, "rozinstall", 's');
        gfx_text(s, NULL, m + 44, 14, "Install rozOS", t->text);
        gfx_text(s, NULL, m + 44, 32, step == 0 ? "Step 1 of 4: choose a disk" :
                                      step == 1 ? "Step 2 of 4: what to do" :
                                      step == 5 ? "Step 2 of 4: your account on the new disk" :
                                      step == 2 ? "Step 3 of 4: confirm" :
                                      step == 3 ? (iso_self ? "Updating this rozOS (step 1 of 2)" : "Step 4 of 4: installing") :
                                      step == 10 ? "Choose the rozOS ISO file" :
                                      step == 11 ? "Update this rozOS from the ISO file" : "Finished", t->text_dim);

        if (step == 0) {
            ui_label(s, m, 64, "rozOS will get a whole disk (an external USB hard disk, or a second SSD).", t->text);
            ui_label(s, m, 82, "It starts with UEFI or BIOS. Unplug other disks you do not want to touch.", t->text_dim);
            ui_do_list(u, m, 108, W - 2 * m, by - 108 - 12 - (self_disk[0] ? 40 : 0), cd_lines, ncd, &sel, &top);
            if (self_disk[0]) {                       /* ধাপ ৩৬ড: পেন ড্রাইভ ছাড়া নিজেকে আপডেট */
                ui_label(s, m, by - 40, "Or update the rozOS that runs now - from a rozOS ISO file:", t->text_dim);
                if (ui_do_button(u, W - m - 250, by - 46, 250, 30, "Update this rozOS from an ISO file...")) {
                    iso_self = 1;
                    iso_return = 0;
                    iso_scan();
                    status[0] = '\0';
                    step = 10;
                    ui_redraw(u);
                }
            }
            if (ui_do_button(u, m, by, 110, 30, "Refresh")) load();
            if (ui_do_button(u, W - m - 110, by, 110, 30, "Next >")) {
                if (!d) snprintf(status, sizeof(status), "Choose a disk first.");
                else if (!cd[sel].ok) snprintf(status, sizeof(status), "Cannot use %s: %s.", d->name, cd[sel].why);
                else {
                    iso_self = 0;                     /* ধাপ ৩৬ড */
                    unsigned long long total = d->sector_count * 512ull;
                    root_max = (int)((total - 300 * MIB) / GIB);
                    if (root_max < 1) root_max = 1;
                    root_gib = root_max < 100 ? root_max : 100;
                    mode_fresh = cd[sel].has_rozos ? 0 : 1;
                    confirm[0] = '\0';
                    status[0] = '\0';
                    step = 1;
                }
                ui_redraw(u);
            }
        } else if (step == 1 && d) {
            unsigned long long total = d->sector_count * 512ull, rootb, datab;
            char s1[32], s2[32], s3[32];
            int y = 70;
            size_str(total, s1, sizeof(s1));
            snprintf(buf, sizeof(buf), "Disk: /dev/%s  %s  %s", d->name, d->model, s1);
            ui_label(s, m, y, buf, t->text);
            y += 30;
            if (cd[sel].has_rozos) {
                ui_do_radio(u, m, y, "Upgrade - new system files; /home, your settings and packages stay", &mode_fresh, 0);
                ui_do_radio(u, m, y + 24, "Erase the whole disk and install fresh", &mode_fresh, 1);
                y += 60;
            } else {
                ui_label(s, m, y, "A fresh install: the whole disk is erased and divided like this:", t->text);
                y += 26;
            }
            if (mode_fresh) {
                ui_groupbox(s, m, y, W - 2 * m, 174, "Partitions");   /* ৪১প: 150 ছিল — journal-এর সারি */
                ui_label(s, m + 12, y + 24, "Size of rozOS root (GiB):", t->text);
                ui_do_slider(u, m + 220, y + 22, W - 2 * m - 300, &root_gib, root_max < 4 ? 1 : 4, root_max);
                snprintf(buf, sizeof(buf), "%d", root_gib);
                ui_label(s, W - m - 60, y + 24, buf, t->text);
                rootb = (unsigned long long)root_gib * GIB;
                if (rootb > total - 300 * MIB) rootb = total - 300 * MIB;
                datab = total - 257 * MIB - rootb;
                if (datab < GIB) { rootb += datab; datab = 0; }
                size_str(rootb, s2, sizeof(s2));
                size_str(datab, s3, sizeof(s3));
                snprintf(buf, sizeof(buf), "%s1  rozOS boot   FAT32   256 MiB   Limine (UEFI + BIOS), kernel", d->name);
                ui_label(s, m + 12, y + 56, buf, t->text);
                if (!journal_touched) want_journal = !(iso_path[0] && iso_no_journal(iso_ver));   /* ধাপ ৪১র */
                snprintf(buf, sizeof(buf), "%s2  rozOS root   %s    %s   rozOS itself", d->name, want_journal ? "ext3 (journal)" : "ext2", s2);
                ui_label(s, m + 12, y + 78, buf, t->text);
                if (datab) snprintf(buf, sizeof(buf), "%s3  rozOS data   exFAT   %s   your files - Windows can use it too", d->name, s3);
                else snprintf(buf, sizeof(buf), "(no data partition - the disk is small)");
                ui_label(s, m + 12, y + 100, buf, datab ? t->text : t->text_dim);
                ui_label(s, m + 12, y + 124, "100 GiB is a good size for rozOS; the rest is for your files.", t->text_dim);
                if (ui_do_check(u, m + 12, y + 148, "Journal: after a power cut the disk is ready in moments (recommended)", &want_journal))
                    journal_touched = 1;                 /* ধাপ ৪১প: নিজের বাছাই থাকে */
            }
            {   /* ধাপ ৩৬ড: সিস্টেম কোথা থেকে — এই rozOS (বা পেন ড্রাইভ) নাকি একটা ISO ফাইল */
                int sy = by - 40;
                if (iso_path[0]) snprintf(buf, sizeof(buf), "System from: %s (%s)", iso_path, iso_ver);
                else snprintf(buf, sizeof(buf), "System from: %s", self_disk[0] ? "this rozOS (a copy of it)" : "the rozOS that runs now");
                ui_label(s, m, sy + 6, buf, t->text_dim);
                if (iso_path[0]) {
                    if (ui_do_button(u, W - m - 90, sy, 90, 28, "Clear")) { iso_path[0] = '\0'; ui_redraw(u); }
                } else if (ui_do_button(u, W - m - 150, sy, 150, 28, "Use an ISO file...")) {
                    iso_self = 0;
                    iso_return = 1;
                    iso_scan();
                    status[0] = '\0';
                    step = 10;
                    ui_redraw(u);
                }
            }
            if (ui_do_button(u, m, by, 110, 30, "< Back")) { step = 0; ui_redraw(u); }
            if (ui_do_button(u, W - m - 110, by, 110, 30, "Next >")) {
                acct_plan();
                if (!acct_mode) ra_wipe(account, sizeof(account));
                acct_focus = acct_mode == 1 && !acct_later;
                step = acct_mode ? 5 : 2;
                confirm[0] = status[0] = '\0';
                ui_redraw(u);
            }
        } else if (step == 5 && d) {                 /* ধাপ ৪২ai */
            acct_page(u, m, 66, W);
            if (ui_do_button(u, m, by, 110, 30, "< Back")) { step = 1; status[0] = '\0'; ui_redraw(u); }
            if (ui_do_button(u, W - m - 110, by, 110, 30, "Next >")) { if (acct_check()) { step = 2; confirm[0] = '\0'; } else acct_focus = !a_name[0]; ui_redraw(u); }
        } else if (step == 2 && d) {
            const char *want = mode_fresh ? d->name : "upgrade";
            int y = 74;
            if (mode_fresh) {
                snprintf(buf, sizeof(buf), "EVERYTHING on /dev/%s (%s) will be ERASED.", d->name, d->model);
                ui_label(s, m, y, buf, GFX_RED);
                ui_label(s, m, y + 22, "Files on it cannot be brought back. Other disks are not touched.", t->text);
                snprintf(buf, sizeof(buf), "Type %s to continue:", d->name);
            } else {
                snprintf(buf, sizeof(buf), "Upgrade rozOS on /dev/%s: system files are replaced.", d->name);
                ui_label(s, m, y, buf, GFX_YELLOW);
                ui_label(s, m, y + 22, "/home, your settings and installed packages stay.", t->text);
                snprintf(buf, sizeof(buf), "Type upgrade to continue:");
            }
            if (mode_fresh && acct_mode == 1) {           /* ধাপ ৪২ai */
                char w[200];
                if (account[0]) snprintf(w, sizeof(w), "Your account there: %s (%s).", a_name, acct_admin ? "Administrator" : "Standard");
                else snprintf(w, sizeof(w), "Your account: when the new disk starts.");
                ui_label(s, m, y + 42, w, t->text_dim);
            }
            ui_label(s, m, y + 64, buf, t->text);
            ui_do_textbox(u, m, y + 86, 240, confirm, sizeof(confirm));
            if (ui_do_button(u, m, by, 110, 30, "< Back")) { step = acct_mode ? 5 : 1; ui_redraw(u); }
            if (ui_do_button(u, W - m - 130, by, 130, 30, mode_fresh ? "Erase + install" : "Upgrade")) {
                if (strcmp(confirm, want)) snprintf(status, sizeof(status), "Type %s exactly (it is a safety check).", want);
                else {
                    status[0] = '\0';
                    step = 3;
                    start_install();
                    if (failed) step = 4;
                }
                ui_redraw(u);
            }
        } else if (step == 10) {                     /* ধাপ ৩৬ড: ISO ফাইল বাছাই */
            int y = 64;
            snprintf(buf, sizeof(buf), "rozOS ISO files%s%s (newest first):", data_dir[0] ? " on the rozOS data partition " : "",
                     data_dir[0] ? data_dir : "");
            ui_label(s, m, y, buf, t->text);
            ui_label(s, m, y + 20, "Copy rozos.iso there from Windows (the rozOS data drive), or use Browse...", t->text_dim);
            if (niso) ui_do_list(u, m, y + 46, W - 2 * m, by - (y + 46) - 12, iso_lines, niso, &iso_sel, &iso_top);
            else ui_label(s, m, y + 56, "No .iso file found here - use Browse... to look elsewhere.", t->text_dim);
            if (ui_do_button(u, m, by, 110, 30, "< Back")) { step = iso_return; ui_redraw(u); }
            if (ui_do_button(u, m + 120, by, 110, 30, "Browse...")) {
                char pth[512];
                snprintf(pth, sizeof(pth), "%s/", data_dir[0] ? data_dir : roz_home(""));
                if (ui_filedlg("Choose the rozOS ISO file", pth, sizeof(pth), 0) && pth[0]) {
                    char err[200];
                    if (iso_check(pth, err, sizeof(err)) == 0) {
                        snprintf(iso_path, sizeof(iso_path), "%s", pth);
                        step = iso_self ? 11 : iso_return;
                        snprintf(status, sizeof(status), "ISO: rozOS %s", iso_ver);
                    } else snprintf(status, sizeof(status), "%s", err);
                }
                ui_redraw(u);
            }
            if (ui_do_button(u, m + 240, by, 110, 30, "Refresh")) { iso_scan(); ui_redraw(u); }
            if (ui_do_button(u, W - m - 110, by, 110, 30, "Next >")) {
                char err[200];
                if (iso_sel < 0 || iso_sel >= niso) snprintf(status, sizeof(status), "Choose an ISO file first.");
                else {
                    snprintf(status, sizeof(status), "Checking %s ...", isos[iso_sel].path);
                    if (iso_check(isos[iso_sel].path, err, sizeof(err)) == 0) {
                        snprintf(iso_path, sizeof(iso_path), "%s", isos[iso_sel].path);
                        step = iso_self ? 11 : iso_return;
                        snprintf(status, sizeof(status), "ISO: rozOS %s", iso_ver);
                    } else snprintf(status, sizeof(status), "%s", err);
                }
                ui_redraw(u);
            }
        } else if (step == 11) {                     /* ধাপ ৩৬ড: নিজেকে আপডেট — নিশ্চিত */
            struct utsname un;
            int y = 74;
            uname(&un);
            snprintf(buf, sizeof(buf), "ISO file: %s", iso_path);
            ui_label(s, m, y, buf, t->text);
            snprintf(buf, sizeof(buf), "rozOS now: %s   ->   new: %s  (/dev/%s)", un.release, iso_ver, self_disk);
            ui_label(s, m, y + 24, buf, GFX_YELLOW);
            ui_label(s, m, y + 60, "1. Now: the new system is copied next to the running one (a few minutes),", t->text);
            ui_label(s, m, y + 80, "   and the boot partition gets the new kernel.", t->text);
            ui_label(s, m, y + 104, "2. Restart: while rozOS starts, the new files are put in place (about a minute),", t->text);
            ui_label(s, m, y + 124, "   then the new version starts.", t->text);
            ui_label(s, m, y + 156, "/home, your settings and installed packages stay. Nothing is erased.", t->text_dim);
            snprintf(buf, sizeof(buf), "Needs about %llu MiB free on rozOS root for the copy.", iso_mib + 256);
            ui_label(s, m, y + 176, buf, t->text_dim);
            if (ui_do_button(u, m, by, 110, 30, "< Back")) { step = from_ota ? 0 : 10; if (from_ota) iso_scan(); ui_redraw(u); }
            if (ui_do_button(u, W - m - 130, by, 130, 30, "Update")) {
                status[0] = '\0';
                step = 3;
                start_install();
                if (failed) step = 4;
                ui_redraw(u);
            }
        } else if (step == 3 || step == 4) {
            int y = 74;
            if (step == 3) {
                /* ধাপ ৩৬ছ: পুরো কাজের দাগ + %; নিচে এই ধাপের তথ্য; % না জানা ধাপে নড়া দাগ */
                unsigned long el = (gfx_ticks_ms() - start_ms) / 1000;
                int ap = all_pct < 0 ? 0 : all_pct;
                ui_label(s, m, y, stage_text, t->text);
                ui_progress(s, m, y + 24, W - 2 * m - 56, 22, ap);
                snprintf(buf, sizeof(buf), "%3d%%", ap);
                gfx_text(s, NULL, W - m - 48, y + 27, buf, t->text);
                if (pct < 0) {                           /* চলছে — বোঝাতে একটা ছোট খণ্ড ডানে-বাঁয়ে */
                    int bw = W - 2 * m - 56, seg = bw / 6, ph = (int)((gfx_ticks_ms() / 12) % (long)(2 * (bw - seg)));
                    int sx = ph < bw - seg ? ph : 2 * (bw - seg) - ph;
                    gfx_fill_rect(s, m, y + 50, bw, 4, t->line);
                    gfx_fill_rect(s, m + sx, y + 50, seg, 4, t->accent);
                } else {
                    gfx_fill_rect(s, m, y + 50, W - 2 * m - 56, 4, t->line);
                    gfx_fill_rect(s, m, y + 50, (W - 2 * m - 56) * pct / 100, 4, t->accent);
                }
                snprintf(buf, sizeof(buf), "%s%s%lu:%02lu elapsed  -  do not unplug the disk", info_text[0] ? info_text : "",
                         info_text[0] ? "  -  " : "", el / 60, el % 60);
                ui_label(s, m, y + 60, buf, t->text_dim);
            } else if (done_ok && iso_self) {          /* ধাপ ৩৬ড */
                snprintf(buf, sizeof(buf), from_ota ? "Restart your PC - the update (%s) is ready." : "The update (%s) is ready.", iso_ver);
                ui_label(s, m, y, buf, GFX_GREEN);
                if (from_ota) ui_label(s, m, y + 62, "If you restart later, the new version is put in place the next time rozOS starts.", t->text_dim);
                ui_label(s, m, y + 22, "Press Restart now: while rozOS starts, the new files are put in place", t->text);
                ui_label(s, m, y + 42, "(do not switch off then), and the new version starts.", t->text);
            } else if (done_ok) {
                snprintf(buf, sizeof(buf), "rozOS is installed on /dev/%s.", d ? d->name : "?");
                ui_label(s, m, y, buf, GFX_GREEN);
                ui_label(s, m, y + 22, bios_state == 1 ?
                         "Restart, press the boot-menu key (F12 on most boards) and choose this disk" :
                         "Restart, press the boot-menu key (F12 on most boards) and choose this disk (UEFI).", t->text);
                if (bios_state == 1) ui_label(s, m, y + 62, "(its UEFI entry - or on an older BIOS computer, the disk itself).", t->text_dim);
                if (!strncmp(acct_done, "ok ", 3)) snprintf(buf, sizeof(buf), "Your account %s is ready there.", acct_done + 3);      /* ৪২ai */
                else if (!strncmp(acct_done, "no ", 3)) snprintf(buf, sizeof(buf), "Your account could not be made (%.110s). The new disk asks for it.", acct_done + 3);
                else snprintf(buf, sizeof(buf), "help rozinstall - what is where, upgrading, problems.");
                ui_label(s, m, y + 42, buf, acct_done[0] == 'n' ? GFX_YELLOW : t->text_dim);
            } else {
                ui_label(s, m, y, "The installation did not finish:", GFX_RED);
                ui_label(s, m, y + 22, err_text, t->text);
            }
            ui_do_list(u, m, y + 80, W - 2 * m, by - (y + 80) - 12, log_lines, nlog, &log_sel, &log_top);
            if (step == 4 && from_ota == 1 && done_ok) {     /* ধাপ ৩৮চ: আগে "শেষ" পাতাটা আঁকা হোক */
                from_ota = 2;
                ui_redraw(u);
            } else if (step == 4 && from_ota == 2) {         /* তারপর একবারই জিজ্ঞাসা */
                from_ota = 3;
                snprintf(buf, sizeof(buf), "Restart your PC.\n\nThe update (%s) is ready. Restart now?\n"
                         "(If you restart later, it is put in place the next time rozOS starts.)", iso_ver);
                if (ui_msgbox("rozOS update", buf, UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) {
                    const char *rb[] = { "reboot", NULL };
                    ui_launch(rb, NULL);
                }
                ui_redraw(u);
            }
            if (step == 4) {
                if (done_ok && ui_do_button(u, m, by, 130, 30, "Restart now")) {
                    const char *rb[] = { "reboot", NULL };
                    ui_launch(rb, NULL);
                }
                if (ui_do_button(u, W - m - 110, by, 110, 30, "Close")) ui_quit(u);
            }
        }
        ui_statusbar(s, 0, H - 24, W, 24, status);

        if (u->closing) {
            u->closing = 0;
            if (step == 3) ui_msgbox("Install rozOS", "Please wait until the installation is finished.", UI_MB_OK | UI_MB_WARN);
            else ui_quit(u);
            ui_redraw(u);
        }
    }
    acct_wipe();
    gfx_quit();
    return 0;
}
