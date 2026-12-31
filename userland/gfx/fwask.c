/* rozOS — fwask: ফায়ারওয়ালের "অনুমতি দেবেন?" জানালা (ধাপ ৪০ব; কার্নেলের অংশ kernel/net/firewall.c)
 *
 *   fwask            ডেস্কটপের সাথে চালু (/usr/share/autostart/fwask.app): /dev/firewall-ask সেকেন্ডে ~৩ বার পড়ে,
 *                    নতুন জিজ্ঞাসা এলে প্রতিটার জন্য আলাদা জানালা (fwask --ask ...) খোলে
 *   fwask --users    root সার্ভিস (init চালায়, fwaskd.app; ধাপ ৪২ধ): ডেস্কটপে root ছাড়া কেউ থাকলে একই জিজ্ঞাসা, তবে অনুমতির
 *                    জানালায় (নিয়ম বদলানো Administrator-এর কাজ)। Yes = নিয়ম লেখা, No = এবার না, আর জিজ্ঞেসও নয় (আবার চালু পর্যন্ত)
 *   fwask --ask ID out|in PATH tcp|udp|ping ADDR PORT    একটা জানালা (সাধারণত নিজে চালাতে হয় না)
 *
 * বাইরে যাওয়া (firewall ask out on): Allow - always / Allow until the PC restarts / Block - always;
 *   জানালা বন্ধ করলে এবারের মতো "না" (কার্নেল ৩০ সেকেন্ড অপেক্ষা করে, তারপর নিজেই "না")
 * ভেতরে আসা (firewall ask in on, ডিফল্ট): Allow from anywhere / Allow from the local network / Block;
 *   জানালা বন্ধ করলে আগের মতোই আটকানো থাকে
 * "always" আর Block `firewall app ...` দিয়ে /etc/firewall.conf-এ লেখা হয়; "until restart" শুধু কার্নেলে (temp)।
 * এই প্রোগ্রাম নিজে নেটওয়ার্ক ছোঁয় না। বন্ধ থাকলে (বা text mode-এ) কেউ জিজ্ঞাসা পায় না — আগের মতো চলে। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <rozui.h>
#include <rozglyph.h>
#include <grp.h>
#include <pwd.h>
#include <rozauth.h>

#define ASKDEV "/dev/firewall-ask"
#define FWDEV  "/dev/firewall"

/* ---------- ডেমন ---------- */

static int daemon_loop(const char *self)
{
    static char b[8192];
    unsigned shown[32];
    int nshown = 0, i;
    memset(shown, 0, sizeof(shown));
    signal(SIGCHLD, SIG_IGN);                /* জানালার প্রসেস নিজেই মুছে যায় */
    for (;;) {
        int fd = open(ASKDEV, O_RDONLY), n, k = 0;
        char *p, *e;
        static int turn, other;
        if (turn++ % 7 == 0) { long d = ra_desk_uid(); other = d >= 0 && d != (long)geteuid(); }
        if (other) { if (fd >= 0) close(fd); usleep(300000); continue; }     /* ধাপ ৪২ধ: ডেস্কটপ এখন অন্য কারো — তার জানালা তার পথে */
        if (fd < 0) return 0;                /* এই কার্নেলে জিজ্ঞাসা নেই */
        while ((n = (int)read(fd, b + k, sizeof(b) - 1 - (size_t)k)) > 0) k += n;
        close(fd);
        b[k] = 0;
        for (p = b; p && *p; p = e ? e + 1 : NULL) {
            char dir[8], path[200], proto[8], addr[64], port[8], ids[16];
            unsigned id;
            int seen = 0;
            e = strchr(p, '\n');
            if (e) *e = 0;
            if (sscanf(p, "%15s %7s %199s %7s %63s %7s", ids, dir, path, proto, addr, port) != 6) continue;
            id = (unsigned)strtoul(ids, NULL, 10);
            for (i = 0; i < 32; i++) if (shown[i] == id) seen = 1;
            if (seen || !id) continue;
            shown[nshown++ % 32] = id;
            if (fork() == 0) {
                execl(self, "fwask", "--ask", ids, dir, path, proto, addr, port, (char *)NULL);
                execl("/bin/fwask", "fwask", "--ask", ids, dir, path, proto, addr, port, (char *)NULL);
                _exit(127);
            }
        }
        usleep(300000);
    }
}

/* ---------- একটা জানালা ---------- */

/* `firewall ARGS...` চালিয়ে শেষের অপেক্ষা (লেখা দেখানো নয়) */
static void run_fw(const char *a1, const char *a2, const char *a3, const char *a4)
{
    pid_t pid;
    signal(SIGCHLD, SIG_DFL);
    pid = fork();
    if (pid == 0) {
        int nul = open("/dev/null", O_WRONLY);
        if (nul >= 0) { dup2(nul, 1); dup2(nul, 2); }
        execl("/bin/firewall", "firewall", a1, a2, a3, a4, (char *)NULL);
        _exit(127);
    }
    if (pid > 0) waitpid(pid, NULL, 0);
}

static void dev_line(const char *dev, const char *s)
{
    int fd = open(dev, O_WRONLY);
    if (fd < 0) return;
    if (write(fd, s, strlen(s)) < 0) { /* কার্নেল মানেনি — কিছু করার নেই */ }
    close(fd);
}

/* প্রশ্নটা কি এখনো সারিতে আছে (উত্তর অন্য কোথাও থেকে এলে বা সময় পেরোলে কার্নেল সরায়) */
static int still_asked(const char *ids)
{
    static char b[8192];
    int fd = open(ASKDEV, O_RDONLY), n, k = 0;
    size_t l = strlen(ids);
    const char *p;
    if (fd < 0) return 0;
    while ((n = (int)read(fd, b + k, sizeof(b) - 1 - (size_t)k)) > 0) k += n;
    close(fd);
    b[k] = 0;
    for (p = b; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
        if (!strncmp(p, ids, l) && p[l] == ' ') return 1;
    return 0;
}

/* আইকন + লেখার সারি (বোতাম নয়); ক্লিক হলে 1 */
static int choice(ui_ctx *u, int x, int y, int w, int glyph, uint32_t gc, const char *label)
{
    const struct ui_theme *T = ui_theme_get();
    if (ui_hover(u, x, y, w, 32)) gfx_fill_round_rect(u->s, x, y, w, 32, 6, T->face_hover);
    ug_glyph(u->s, glyph, x + 10, y + 6, 20, gc);
    ui_label(u->s, x + 42, y + 8, label, T->text);
    return ui_clicked(u, x, y, w, 32);
}

static int ask_window(char **a)
{
    const char *ids = a[0], *path = a[2], *proto = a[3], *addr = a[4], *port = a[5];
    int out = !strcmp(a[1], "out"), done = 0, gone = 0;
    long last = 0;
    const char *ans = "deny";
    const char *name = strrchr(path, '/');
    char l1[200], l2[200], l3[220], line[300];
    ui_ctx ui;
    name = name && name[1] ? name + 1 : path;
    if (out) {
        snprintf(l1, sizeof(l1), "%s wants to go out to the network", name);
        if (!strcmp(proto, "ping")) snprintf(l2, sizeof(l2), "to %s (ping)", addr);
        else snprintf(l2, sizeof(l2), "to %s, %s port %s", addr, proto, port);
    } else {
        snprintf(l1, sizeof(l1), "Someone wants to reach %s", name);
        snprintf(l2, sizeof(l2), "from %s, %s port %s", addr, proto, port);
    }
    snprintf(l3, sizeof(l3), "%.200s", path);
    if (gfx_init_window("Firewall", 500, 280) < 0) return 1;
    ui_init(&ui);
    ui.tick_ms = 500;                            /* অর্ধেক সেকেন্ড পরপর: প্রশ্নটা এখনো আছে কি */
    while (!done && ui_run(&ui)) {
        if (gfx_ticks_ms() - last >= 500) {
            last = gfx_ticks_ms();
            if (!still_asked(ids)) { gone = 1; break; }   /* উত্তর হয়ে গেছে বা সময় শেষ — জানালা বন্ধ */
        }
        const struct ui_theme *T = ui_theme_get();
        int w = 500 - 40;
        gfx_clear(ui.s, T->window_bg);
        ug_glyph(ui.s, UG_LOCK, 20, 20, 36, T->accent);
        ui_label(ui.s, 72, 18, l1, T->text);
        ui_label(ui.s, 72, 40, l2, T->text_dim);
        ui_label(ui.s, 72, 60, l3, T->text_dim);
        if (out) {
            if (choice(&ui, 20, 96, w, UG_UNLOCK, T->accent, "Allow - always")) {
                run_fw("app", path, "out", "allow");
                done = 1; ans = "allow";
            } else if (choice(&ui, 20, 132, w, UG_REFRESH, T->text_dim, "Allow until the PC restarts")) {
                snprintf(line, sizeof(line), "app %s out allow temp\n", path);
                dev_line(FWDEV, line);
                done = 1; ans = "allow";
            } else if (choice(&ui, 20, 168, w, UG_LOCK, T->text_dim, "Block - always")) {
                run_fw("block", path, NULL, NULL);
                done = 1;
            }
            ui_label(ui.s, 20, 214, "Closing this window blocks it this time.", T->text_dim);
        } else {
            if (choice(&ui, 20, 96, w, UG_GLOBE, T->accent, "Allow from anywhere")) {
                run_fw("app", path, "in", "allow");
                done = 1; ans = "allow";
            } else if (choice(&ui, 20, 132, w, UG_LAN, T->text_dim, "Allow from the local network only")) {
                run_fw("app", path, "in", "lan");
                done = 1; ans = "allow";
            } else if (choice(&ui, 20, 168, w, UG_LOCK, T->text_dim, "Block - always")) {
                run_fw("app", path, "in", "deny");
                done = 1;
            }
            ui_label(ui.s, 20, 214, "Closing this window keeps it blocked.", T->text_dim);
        }
        ui_label(ui.s, 20, 236, "Settings > Firewall shows and changes these rules.", T->text_dim);
    }
    snprintf(line, sizeof(line), "answer %s %s\n", ids, ans);   /* বন্ধ করা = এবারের মতো না */
    if (!gone) dev_line(ASKDEV, line);
    gfx_quit();
    return 0;
}

/* ---------- ধাপ ৪২ধ: ইউজারের ডেস্কটপে ---------- */
static int local_addr(const char *a)
{
    unsigned x, y;
    if (!strncmp(a, "fe80", 4) || !strncmp(a, "fd", 2) || !strncmp(a, "fc", 2)) return 1;
    if (sscanf(a, "%u.%u.", &x, &y) != 2) return 0;
    return x == 10 || (x == 192 && y == 168) || (x == 172 && y >= 16 && y < 32) || (x == 169 && y == 254);
}

/* ওই ইউজারের হয়ে runas -g: Administrator হলে Yes/No, Standard হলে admin পাসওয়ার্ড। 1 = নিয়ম লেখা হয়েছে */
static int ask_as(uid_t uid, const char *path, const char *dir, const char *how)
{
    struct passwd *pw = getpwuid(uid);
    int st = 0, nul;
    pid_t c;
    if (!pw) return 0;
    c = fork();
    if (c == 0) {
        nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
        if (setgroups(0, NULL) < 0 || setgid(pw->pw_gid) < 0 || setuid(uid) < 0) _exit(127);
        nul = ra_dialog(NULL, (char *[]){ (char *)(uintptr_t)"/bin/firewall", (char *)(uintptr_t)"app", (char *)(uintptr_t)path,
                                          (char *)(uintptr_t)dir, (char *)(uintptr_t)how, NULL }, (const int[]){ 0, 1, 2 }, &st);
        _exit(nul == 0 && st == 0 ? 0 : 1);
    }
    if (c < 0) return 0;
    while (waitpid(c, &st, 0) < 0) if (errno != EINTR) return 0;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

static int users_loop(void)
{
    static char b[8192], no[64][204];
    int nno = 0, i;
    for (;; usleep(300000)) {
        static int tick;
        static long uid = -1;
        int fd, n, k = 0;
        char *e;
        if (tick++ % 7 == 0) uid = ra_desk_uid();    /* ~২ সেকেন্ডে একবার */
        if (uid <= 0) continue;                      /* root-এর ডেস্কটপে সাধারণ fwask আছে */
        fd = open(ASKDEV, O_RDONLY);
        if (fd < 0) return 0;
        while ((n = (int)read(fd, b + k, sizeof(b) - 1 - (size_t)k)) > 0) k += n;
        close(fd);
        b[k] = 0;
        if ((e = strchr(b, '\n'))) {                /* একবারে একটা; বাকিগুলো পরের বার (সারি নতুন করে পড়া) */
            char ids[16], dir[8], path[200], proto[8], addr[64], port[8], key[204], line[64];
            int ok = 0, seen = 0;
            *e = 0;
            if (sscanf(b, "%15s %7s %199s %7s %63s %7s", ids, dir, path, proto, addr, port) != 6) continue;
            snprintf(key, sizeof(key), "%.1s %s", dir, path);
            for (i = 0; i < 64; i++) seen |= !strcmp(no[i], key);
            if (!seen) {
                ok = ask_as((uid_t)uid, path, dir, strcmp(dir, "in") ? "allow" : local_addr(addr) ? "lan" : "allow");
                if (!ok) snprintf(no[nno++ % 64], sizeof(no[0]), "%s", key);
                tick = 0;
            }
            snprintf(line, sizeof(line), "answer %s %s\n", ids, ok ? "allow" : "deny");
            dev_line(ASKDEV, line);
        }
    }
}

int main(int argc, char **argv)
{
    if (argc >= 8 && !strcmp(argv[1], "--ask")) return ask_window(argv + 2);
    if (argc == 2 && !strcmp(argv[1], "--users")) return users_loop();   /* ধাপ ৪২ধ */
    if (argc > 1) {
        fprintf(stderr, "usage: fwask   (started with the desktop - help firewall)\n");
        return 2;
    }
    return daemon_loop(argv[0][0] == '/' ? argv[0] : "/bin/fwask");
}
