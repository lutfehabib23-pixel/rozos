/* rozOS — fwask: ফায়ারওয়ালের "অনুমতি দেবেন?" জানালা (ধাপ ৪০ব; কার্নেলের অংশ kernel/net/firewall.c)
 *
 *   fwask            ডেস্কটপের সাথে চালু (/usr/share/autostart/fwask.app): /dev/firewall-ask সেকেন্ডে ~৩ বার পড়ে,
 *                    নতুন জিজ্ঞাসা এলে প্রতিটার জন্য আলাদা জানালা (fwask --ask ...) খোলে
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

int main(int argc, char **argv)
{
    if (argc >= 8 && !strcmp(argv[1], "--ask")) return ask_window(argv + 2);
    if (argc > 1) {
        fprintf(stderr, "usage: fwask   (started with the desktop - help firewall)\n");
        return 2;
    }
    return daemon_loop(argv[0][0] == '/' ? argv[0] : "/bin/fwask");
}
