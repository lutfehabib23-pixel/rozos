/* rozdroplet — rozDroplet-এর টার্মিনাল প্রোগ্রাম (ধাপ LAN ক; জানালা ধাপ খ-তে)
 *
 *   rozdroplet id                 নিজের নাম আর fingerprint
 *   rozdroplet name NEW           নিজের নাম বদলানো
 *   rozdroplet peers              LAN-এ পাওয়া আর চেনা যন্ত্র
 *   rozdroplet msg NAME TEXT...   একটা বার্তা (না পৌঁছালে সারিতে, পরে যায়)
 *   rozdroplet chat NAME          কথোপকথন (লিখে Enter; /quit বের হওয়া)
 *   rozdroplet verify NAME        fingerprint মিলিয়ে "verified" করা
 *   rozdroplet forget NAME        ভুলে যাওয়া
 *   rozdroplet add IP[:PORT]      হাতে ঠিকানা দিয়ে যুক্ত (খোঁজা না পৌঁছালে, পরে ফোন)
 *   rozdroplet log NAME [N]       শেষ N বার্তা (ডিফল্ট ২০)
 *   rozdroplet watch              সব খবর দেখানো
 *   rozdroplet scan               এখনই খোঁজা
 *   rozdroplet send NAME FILE     ফাইল পাঠানো (ভাগ ২) — অপর দিকে গ্রহণ করলে যায়
 *   rozdroplet files              চলতি/শেষ ফাইল; accept ID / decline ID / cancel ID
 *   rozdroplet                    (ডেস্কটপে) জানালা
 *   rozdroplet picture FILE|none  ১.২: আমার ছবি (অন্যরা নামের পাশে দেখে)
 *   rozdroplet stop               daemon বন্ধ
 * daemon (rozdropletd) না চললে নিজেই চালায়। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include "proto.h"

static int fd = -1;
static char rbuf[16384];
static size_t rlen;
static const char *sockpath = DL_SOCK;

static int try_open(void)
{
    struct sockaddr_un u;
    int s = socket(AF_UNIX, SOCK_STREAM, 0);
    if (s < 0) return -1;
    memset(&u, 0, sizeof(u));
    u.sun_family = AF_UNIX;
    snprintf(u.sun_path, sizeof(u.sun_path), "%s", sockpath);
    if (connect(s, (struct sockaddr *)&u, sizeof(u)) < 0) { close(s); return -1; }
    return s;
}

static int open_daemon(void)
{
    int i;
    const char *e = getenv("ROZDROPLET_SOCK");
    if (e && *e) sockpath = e;
    if ((fd = try_open()) >= 0) return 0;
    if (fork() == 0) {                               /* daemon চালু */
        int n = open("/dev/null", O_RDWR);
        setsid();
        if (n >= 0) { dup2(n, 0); dup2(n, 1); dup2(n, 2); }   /* daemon নিজের লগ ফাইলে লেখে */
        execlp("rozdropletd", "rozdropletd", (char *)NULL);
        _exit(127);
    }
    for (i = 0; i < 40; i++) {                       /* ৪ সেকেন্ড পর্যন্ত অপেক্ষা */
        usleep(100000);
        if ((fd = try_open()) >= 0) return 0;
    }
    fprintf(stderr, "rozdroplet: cannot start rozdropletd\n");
    return -1;
}

/* ভাগ ২: জানালার জন্য (rozdroplet_gui.c) */
int gui_main(void);
int gui_make_picture(const char *src_path, char *out, int outsize);   /* ১.২ */
int gui_open_daemon(void)
{
    return open_daemon() < 0 ? -1 : fd;
}

static void send_line(const char *a, const char *b, const char *c)
{
    char line[DL_TEXT_MAX * 2 + 256];
    snprintf(line, sizeof(line), "%s%s%s%s%s\n", a, b ? "\t" : "", b ? b : "", c ? "\t" : "", c ? c : "");
    if (write(fd, line, strlen(line)) < 0) { perror("rozdroplet"); exit(1); }
}

/* এক লাইন পড়া (timeout ms; -1 = অসীম); ফেরত 1 = পেল, 0 = সময় শেষ, -1 = বন্ধ */
static int read_line(char *out, size_t cap, int timeout)
{
    for (;;) {
        char *nl = memchr(rbuf, '\n', rlen);
        struct pollfd p;
        ssize_t r;
        if (nl) {
            size_t l = (size_t)(nl - rbuf);
            if (l >= cap) l = cap - 1;
            memcpy(out, rbuf, l);
            out[l] = 0;
            memmove(rbuf, nl + 1, rlen - (size_t)(nl - rbuf) - 1);
            rlen -= (size_t)(nl - rbuf) + 1;
            return 1;
        }
        p.fd = fd; p.events = POLLIN; p.revents = 0;
        if (poll(&p, 1, timeout) <= 0) return 0;
        r = read(fd, rbuf + rlen, sizeof(rbuf) - rlen);
        if (r <= 0) return -1;
        rlen += (size_t)r;
    }
}

static int is_event(const char *l)
{
    static const char *const ev[] = { "MSG\t", "PEERUP\t", "PEERDOWN\t", "SEEN\t", "NEWPEER\t", "DELIVERED\t", "TYPING\t", "XFER\t", "AVATAR\t" };
    size_t i;
    for (i = 0; i < sizeof(ev) / sizeof(ev[0]); i++) if (!strncmp(l, ev[i], strlen(ev[i]))) return 1;
    return 0;
}

/* একটা উত্তর (খবরের লাইন বাদ দিয়ে) */
static int reply(char *out, size_t cap)
{
    for (;;) {
        int r = read_line(out, cap, 5000);
        if (r <= 0) { fprintf(stderr, "rozdroplet: no answer from rozdropletd\n"); return -1; }
        if (is_event(out)) continue;
        return 0;
    }
}

static int split(char *s, char **f, int max)
{
    int n = 0;
    while (n < max) {
        f[n++] = s;
        s = strchr(s, '\t');
        if (!s) break;
        *s++ = 0;
    }
    return n;
}

static int simple(const char *a, const char *b, const char *c)
{
    char line[1024];
    send_line(a, b, c);
    if (reply(line, sizeof(line)) < 0) return 1;
    if (!strncmp(line, "ERR\t", 4)) { fprintf(stderr, "rozdroplet: %s\n", line + 4); return 1; }
    return 0;
}

static void fmt_time(long long ms, char *out, size_t n)
{
    time_t t = (time_t)(ms / 1000 + dl_utc_offset());   /* ঘড়ির মতো স্থানীয় সময় */
    struct tm *tm = gmtime(&t);
    if (tm) strftime(out, n, "%H:%M", tm);
    else snprintf(out, n, "--:--");
}

static int cmd_peers(void)
{
    char line[1024], *f[12];
    int n = 0;
    send_line("PEERS", NULL, NULL);
    for (;;) {
        if (reply(line, sizeof(line)) < 0) return 1;
        if (!strcmp(line, "END")) break;
        if (split(line, f, 12) < 10 || strcmp(f[0], "PEER")) continue;
        if (!n) printf("%-20s %-15s %-8s %-9s %-24s %s\n", "NAME", "ADDRESS", "STATE", "TRUST", "FINGERPRINT", "NEW");
        printf("%-20s %-15s %-8s %-9s %-24s %s%s\n", f[2], f[3], atoi(f[5]) ? "linked" : atoi(f[4]) ? "online" : "away",
               f[6], f[7], atoi(f[8]) ? f[8] : "", atoi(f[9]) ? "  ! same name as a verified device" : "");
        n++;
    }
    if (!n) printf("No one yet. Start rozDroplet on another rozOS in the same network (or: rozdroplet add IP).\n");
    return 0;
}

/* ইতিহাস ফাইল থেকে শেষ n বার্তা */
static void human(unsigned long long b, char *out, size_t n);

static int show_log(const char *who, int n, char *peer_name, size_t pn)
{
    char line[DL_TEXT_MAX * 2 + 256], *f[4], path[600];
    FILE *fp;
    char **ring;
    int cnt = 0, i, start;
    send_line("HISTPATH", who, NULL);
    if (reply(line, sizeof(line)) < 0) return -1;
    if (strncmp(line, "PATH\t", 5)) { fprintf(stderr, "rozdroplet: %s\n", line + 4); return -1; }
    split(line, f, 3);
    snprintf(path, sizeof(path), "%s", f[1]);
    if (peer_name) snprintf(peer_name, pn, "%s", f[2]);
    fp = fopen(path, "r");
    if (!fp) return 0;
    ring = calloc((size_t)n, sizeof(char *));
    if (!ring) { fclose(fp); return -1; }
    while (fgets(line, sizeof(line), fp)) {
        if (line[0] == 0) continue;
        if (strstr(line, "\tA\t")) continue;               /* পৌঁছানোর চিহ্ন — দেখানোর নয় */
        free(ring[cnt % n]);
        ring[cnt % n] = strdup(line);
        cnt++;
    }
    fclose(fp);
    start = cnt > n ? cnt - n : 0;
    for (i = start; i < cnt; i++) {
        char *l = ring[i % n], tm[16];
        if (!l) continue;
        l[strcspn(l, "\n")] = 0;
        if (split(l, f, 4) < 4) continue;
        dl_unesc(f[3]);
        fmt_time(atoll(f[0]), tm, sizeof(tm));
        if (f[1][0] == 'o' || f[1][0] == 'i') {             /* ভাগ ২: ফাইল — "SIZE NAME" */
            char *sp = strchr(f[3], ' '), hb[32];
            human(strtoull(f[3], NULL, 10), hb, sizeof(hb));
            printf("[%s] %s: [file] %s (%s)  id %.8s\n", tm, f[1][0] == 'o' ? "me" : peer_name && *peer_name ? peer_name : "them",
                   sp ? sp + 1 : f[3], hb, f[2]);
        } else if (f[1][0] == 'D') printf("[%s]   file %.8s done%s%s\n", tm, f[2], f[3][0] ? " - " : "", f[3]);
        else if (f[1][0] == 'X') printf("[%s]   file %.8s: %s\n", tm, f[2], f[3]);
        else printf("[%s] %s: %s\n", tm, f[1][0] == '>' ? "me" : peer_name && *peer_name ? peer_name : "them", f[3]);
    }
    for (i = 0; i < n; i++) free(ring[i]);
    free(ring);
    return 0;
}

static void human(unsigned long long b, char *out, size_t n)
{
    if (b >= 1024ULL * 1024 * 1024) snprintf(out, n, "%.1f GB", b / 1073741824.0);
    else if (b >= 1024 * 1024) snprintf(out, n, "%.1f MB", b / 1048576.0);
    else if (b >= 1024) snprintf(out, n, "%.0f KB", b / 1024.0);
    else snprintf(out, n, "%llu bytes", b);
}

/* XFER tid peer in|out state done size name path — split-এর পরে f-এ (line ইতিমধ্যে কাটা) */
static void print_xfer(char *line, int n, char **f, const char *only_hex)
{
    char a[32], b[32];
    (void)line;
    if (n < 9 || (only_hex && strcmp(f[2], only_hex))) return;
    dl_unesc(f[7]);
    dl_unesc(f[8]);
    human(strtoull(f[5], NULL, 10), a, sizeof(a));
    human(strtoull(f[6], NULL, 10), b, sizeof(b));
    if (!strcmp(f[4], "ask")) printf("* file offered: %s (%s) - rozdroplet accept %.8s   or   decline %.8s\n", f[7], b, f[1], f[1]);
    else if (!strcmp(f[4], "run")) printf("\r  %s %s: %s of %s   ", !strcmp(f[3], "out") ? "sending" : "receiving", f[7], a, b);
    else if (!strcmp(f[4], "done")) printf("\n* %s %s%s%s\n", f[7], !strcmp(f[3], "out") ? "was received" : "arrived: ", !strcmp(f[3], "out") ? "" : f[8], "");
    else if (!strcmp(f[4], "offer")) printf("* %s offered - waiting for the other side\n", f[7]);
    else printf("\n* %s: %s\n", f[7], !strcmp(f[4], "reject") ? "declined" : !strcmp(f[4], "cancel") ? "cancelled" : "failed");
}

static void print_event(char *line, const char *only_hex)
{
    char *f[10], tm[16];
    int n = split(line, f, 10);
    if (!strcmp(f[0], "MSG") && n >= 6) {
        if (only_hex && strcmp(f[1], only_hex)) return;
        dl_unesc(f[5]);
        fmt_time(atoll(f[3]), tm, sizeof(tm));
        printf("\r[%s] %s: %s\n", tm, f[2], f[5]);
    } else if (!strcmp(f[0], "DELIVERED") && n >= 3) {
        if (!only_hex) printf("delivered %s\n", f[2]);
        else if (!strcmp(f[1], only_hex)) printf("  (delivered)\n");
    } else if (!strcmp(f[0], "PEERUP") && n >= 3) printf("* %s is linked\n", f[2]);
    else if (!strcmp(f[0], "PEERDOWN") && n >= 3) printf("* %s left\n", f[2]);
    else if (!strcmp(f[0], "NEWPEER") && n >= 4) printf("* new device %s - fingerprint %s (compare it, then: rozdroplet verify %s)\n", f[2], f[3], f[2]);
    else if (!strcmp(f[0], "SEEN") && n >= 4 && !only_hex) printf("* found %s at %s\n", f[2], f[3]);
    else if (!strcmp(f[0], "TYPING") && n >= 3 && only_hex && !strcmp(f[1], only_hex)) printf("  (%s is typing...)\n", f[2]);
    else if (!strcmp(f[0], "XFER")) print_xfer(line, n, f, only_hex);
    fflush(stdout);
}

/* নাম → hex id (PEERS থেকে) */
static int peer_lookup(const char *who, char *hex, char *name, char *state, char *fp)
{
    char line[1024], *f[12];
    int found = 0;
    send_line("PEERS", NULL, NULL);
    for (;;) {
        if (reply(line, sizeof(line)) < 0) return -1;
        if (!strcmp(line, "END")) break;
        if (split(line, f, 12) < 10 || strcmp(f[0], "PEER")) continue;
        if (!strcasecmp(f[2], who) || (strlen(who) >= 4 && !strncasecmp(f[1], who, strlen(who)))) {
            found++;
            strcpy(hex, f[1]);
            strcpy(name, f[2]);
            strcpy(state, f[6]);
            strcpy(fp, f[7]);
        }
    }
    return found == 1 ? 0 : -1;
}

static int cmd_chat(const char *who)
{
    char hex[40], name[64], state[16], fp[40], line[DL_TEXT_MAX * 2 + 256], in[DL_TEXT_MAX + 2];
    if (peer_lookup(who, hex, name, state, fp) < 0) { fprintf(stderr, "rozdroplet: no single device called %s (rozdroplet peers)\n", who); return 1; }
    printf("--- chat with %s (%s%s) - /quit to leave ---\n", name, state,
           !strcmp(state, "verified") ? "" : ", compare the fingerprint, then rozdroplet verify");
    if (strcmp(fp, "-")) printf("    fingerprint %s\n", fp);
    show_log(hex, 20, name, sizeof(name));
    send_line("WATCH", NULL, NULL);
    send_line("READ", hex, NULL);
    for (;;) {
        struct pollfd p[2];
        p[0].fd = 0; p[0].events = POLLIN; p[0].revents = 0;
        p[1].fd = fd; p[1].events = POLLIN; p[1].revents = 0;
        if (rlen && memchr(rbuf, '\n', rlen)) p[1].revents = POLLIN;
        else if (poll(p, 2, -1) <= 0) continue;
        if (p[1].revents) {
            int r;
            while ((r = read_line(line, sizeof(line), 0)) > 0) {
                if (!strncmp(line, "SENT\t", 5)) {
                    if (strstr(line, "\tqueued")) printf("  (waiting - %s is not reachable now)\n", name);
                } else if (!strncmp(line, "ERR\t", 4)) printf("  error: %s\n", line + 4);
                else {
                    int ismsg = !strncmp(line, "MSG\t", 4);
                    print_event(line, hex);
                    if (ismsg) send_line("READ", hex, NULL);
                }
            }
            if (r < 0) { printf("rozdropletd stopped\n"); return 1; }
        }
        if (p[0].revents) {
            char esc[DL_TEXT_MAX * 2 + 4];
            if (!fgets(in, sizeof(in), stdin)) break;
            in[strcspn(in, "\r\n")] = 0;
            if (!strcmp(in, "/quit") || !strcmp(in, "/q")) break;
            if (!in[0]) continue;
            dl_esc(in, esc, sizeof(esc));
            send_line("SEND", hex, esc);
        }
    }
    return 0;
}

static void usage(void)
{
    fprintf(stderr,
        "rozDroplet %s - messages between rozOS computers on the same network, end-to-end encrypted\n"
        "usage: rozdroplet id | name NEW | peers | scan\n"
        "       rozdroplet msg NAME TEXT...   |  chat NAME  |  log NAME [N]\n"
        "       rozdroplet verify NAME | forget NAME | add IP[:PORT] | watch | stop\n"
        "       rozdroplet send NAME FILE | files | accept ID | decline ID | cancel ID\n"
        "       rozdroplet picture FILE | picture none\n"
        "       rozdroplet            (on the desktop) opens the window\n"
        "help rozdroplet\n", DL_VERSION);
}

int main(int argc, char **argv)
{
    char line[2048], *f[6];
    const char *cmd = argc > 1 ? argv[1] : "";
    signal(SIGPIPE, SIG_IGN);
    if (!*cmd || !strcmp(cmd, "gui")) {                  /* ভাগ ২: ডেস্কটপে জানালা; না পারলে আগের মতো সাহায্য */
        int r = gui_main();
        if (r != -2) return r;
        if (*cmd) fprintf(stderr, "rozdroplet: the window needs the desktop\n");
    }
    if (!*cmd || !strcmp(cmd, "-h") || !strcmp(cmd, "--help") || !strcmp(cmd, "help")) { usage(); return 0; }
    if (!strcmp(cmd, "--version")) { printf("rozdroplet %s\n", DL_VERSION); return 0; }
    if (!strcmp(cmd, "stop")) {
        const char *e = getenv("ROZDROPLET_SOCK");
        if (e && *e) sockpath = e;
        if ((fd = try_open()) < 0) { printf("rozdropletd is not running\n"); return 0; }
        return simple("STOP", NULL, NULL);
    }
    if (open_daemon() < 0) return 1;
    if (!strcmp(cmd, "id")) {
        send_line("ID", NULL, NULL);
        if (reply(line, sizeof(line)) < 0) return 1;
        if (split(line, f, 6) < 5) return 1;
        printf("name:        %s\nfingerprint: %s\nport:        %s\n", f[1], f[2], f[4]);
        return 0;
    }
    if (!strcmp(cmd, "name") && argc >= 3) {
        char esc[DL_NAME_MAX * 2 + 4];
        dl_esc(argv[2], esc, sizeof(esc));
        return simple("NAME", esc, NULL);
    }
    if (!strcmp(cmd, "peers")) return cmd_peers();
    if (!strcmp(cmd, "scan")) {
        if (simple("SCAN", NULL, NULL)) return 1;
        usleep(1500000);
        return cmd_peers();
    }
    if (!strcmp(cmd, "msg") && argc >= 4) {
        char text[DL_TEXT_MAX + 1] = "", esc[DL_TEXT_MAX * 2 + 4], hex[40], name[64], st[16], fp[40];
        int i;
        long t0;
        size_t o = 0;
        for (i = 3; i < argc; i++) o += (size_t)snprintf(text + o, o < sizeof(text) ? sizeof(text) - o : 0, "%s%s", i > 3 ? " " : "", argv[i]);
        dl_esc(text, esc, sizeof(esc));
        if (peer_lookup(argv[2], hex, name, st, fp) < 0) { fprintf(stderr, "rozdroplet: no single device called %s (rozdroplet peers)\n", argv[2]); return 1; }
        send_line("WATCH", NULL, NULL);
        if (reply(line, sizeof(line)) < 0) return 1;
        send_line("SEND", hex, esc);
        if (reply(line, sizeof(line)) < 0) return 1;
        if (strncmp(line, "SENT\t", 5)) { fprintf(stderr, "rozdroplet: %s\n", line + 4); return 1; }
        split(line, f, 3);
        {
            char want[40];
            snprintf(want, sizeof(want), "%s", f[1]);
            t0 = time(NULL);
            while (time(NULL) - t0 < 6) {                 /* পৌঁছানো পর্যন্ত একটু অপেক্ষা */
                int r = read_line(line, sizeof(line), 500);
                if (r < 0) break;
                if (r > 0 && !strncmp(line, "DELIVERED\t", 10) && strstr(line, want)) { printf("delivered to %s\n", name); return 0; }
            }
        }
        printf("waiting - %s will get it when it is reachable (rozdropletd keeps it)\n", name);
        return 0;
    }
    if (!strcmp(cmd, "chat") && argc >= 3) return cmd_chat(argv[2]);
    if (!strcmp(cmd, "log") && argc >= 3) {
        char hex[40], name[64], st[16], fp[40];
        if (peer_lookup(argv[2], hex, name, st, fp) < 0) { fprintf(stderr, "rozdroplet: no single device called %s\n", argv[2]); return 1; }
        if (show_log(hex, argc >= 4 && atoi(argv[3]) > 0 ? atoi(argv[3]) : 20, name, sizeof(name)) < 0) return 1;
        return simple("READ", hex, NULL);                  /* দেখা হলো — "নতুন" গোনা শূন্য */
    }
    if (!strcmp(cmd, "verify") && argc >= 3) {
        char hex[40], name[64], st[16], fp[40], ans[16];
        if (peer_lookup(argv[2], hex, name, st, fp) < 0) { fprintf(stderr, "rozdroplet: no single device called %s\n", argv[2]); return 1; }
        if (!strcmp(fp, "-")) { fprintf(stderr, "rozdroplet: not linked with %s yet - send a message first\n", name); return 1; }
        printf("%s's fingerprint:  %s\nOn %s run `rozdroplet id` - are the numbers the same? (yes/no) ", name, fp, name);
        fflush(stdout);
        if (!fgets(ans, sizeof(ans), stdin) || (ans[0] != 'y' && ans[0] != 'Y')) { printf("not verified\n"); return 1; }
        if (simple("VERIFY", hex, NULL)) return 1;
        printf("%s is verified\n", name);
        return 0;
    }
    if (!strcmp(cmd, "forget") && argc >= 3) {
        char hex[40], name[64], st[16], fp[40];
        if (peer_lookup(argv[2], hex, name, st, fp) < 0) { fprintf(stderr, "rozdroplet: no single device called %s\n", argv[2]); return 1; }
        return simple("FORGET", hex, NULL);
    }
    if (!strcmp(cmd, "add") && argc >= 3) {
        if (simple("ADD", argv[2], NULL)) return 1;
        printf("connecting to %s - see rozdroplet peers\n", argv[2]);
        return 0;
    }
    if (!strcmp(cmd, "send") && argc >= 4) {                   /* ভাগ ২: ফাইল */
        char hex[40], name[64], st[16], fp[40], path[600], esc[1300], want[40], *f2[10];
        if (peer_lookup(argv[2], hex, name, st, fp) < 0) { fprintf(stderr, "rozdroplet: no single device called %s (rozdroplet peers)\n", argv[2]); return 1; }
        if (argv[3][0] == '/') snprintf(path, sizeof(path), "%s", argv[3]);
        else {
            char cwd[400];
            if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, "/");
            snprintf(path, sizeof(path), "%s/%s", cwd, argv[3]);
        }
        dl_esc(path, esc, sizeof(esc));
        send_line("WATCH", NULL, NULL);
        if (reply(line, sizeof(line)) < 0) return 1;
        send_line("SENDFILE", hex, esc);
        if (reply(line, sizeof(line)) < 0) return 1;
        if (strncmp(line, "FILESENT\t", 9)) { fprintf(stderr, "rozdroplet: %s\n", line + 4); return 1; }
        split(line, f, 3);
        snprintf(want, sizeof(want), "%s", f[1]);
        printf("offered to %s - waiting for them to accept (Ctrl+C stops watching; the transfer goes on)\n", name);
        for (;;) {                                  /* শেষ পর্যন্ত অগ্রগতি দেখানো */
            int r = read_line(line, sizeof(line), -1), k;
            if (r < 0) return 1;
            if (r == 0 || strncmp(line, "XFER\t", 5)) continue;
            k = split(line, f2, 10);
            if (k < 9 || strcmp(f2[1], want)) continue;
            print_xfer(line, k, f2, NULL);
            fflush(stdout);
            if (strcmp(f2[4], "run") && strcmp(f2[4], "offer")) return strcmp(f2[4], "done") != 0;
        }
    }
    if (!strcmp(cmd, "picture") && argc >= 3) {               /* ১.২ */
        char out[600], esc[1300];
        if (!strcmp(argv[2], "none")) { if (simple("CLEARAVATAR", NULL, NULL)) return 1; printf("picture removed\n"); return 0; }
        if (gui_make_picture(argv[2], out, sizeof(out)) != 0) { fprintf(stderr, "rozdroplet: cannot read %s as a picture\n", argv[2]); return 1; }
        dl_esc(out, esc, sizeof(esc));
        if (simple("SETAVATAR", esc, NULL)) return 1;
        unlink(out);
        printf("picture set - devices you talk to get it\n");
        return 0;
    }
    if (!strcmp(cmd, "files")) {
        char *f2[10], a[32], b[32];
        int k, any = 0;
        send_line("XFERS", NULL, NULL);
        for (;;) {
            if (reply(line, sizeof(line)) < 0) return 1;
            if (!strcmp(line, "END")) break;
            k = split(line, f2, 10);
            if (k < 9) continue;
            dl_unesc(f2[7]);
            human(strtoull(f2[5], NULL, 10), a, sizeof(a));
            human(strtoull(f2[6], NULL, 10), b, sizeof(b));
            printf("%.8s  %-3s  %-7s  %10s / %-10s  %s\n", f2[1], f2[3], f2[4], a, b, f2[7]);
            any = 1;
        }
        if (!any) printf("No files yet.\n");
        return 0;
    }
    if ((!strcmp(cmd, "accept") || !strcmp(cmd, "decline") || !strcmp(cmd, "cancel")) && argc >= 3) {
        char *f2[10], full[40] = "";
        int k;
        send_line("XFERS", NULL, NULL);                 /* ছোট id (প্রথম ৮ অক্ষর) → পুরো */
        for (;;) {
            if (reply(line, sizeof(line)) < 0) return 1;
            if (!strcmp(line, "END")) break;
            k = split(line, f2, 10);
            if (k >= 2 && !strncmp(f2[1], argv[2], strlen(argv[2]))) snprintf(full, sizeof(full), "%s", f2[1]);
        }
        if (!full[0]) { fprintf(stderr, "rozdroplet: no file %s (rozdroplet files)\n", argv[2]); return 1; }
        if (simple(cmd[0] == 'a' ? "ACCEPT" : cmd[0] == 'd' ? "REJECT" : "CANCEL", full, NULL)) return 1;
        printf("%s\n", cmd[0] == 'a' ? "accepted - see rozdroplet files" : cmd[0] == 'd' ? "declined" : "cancelled");
        return 0;
    }
    if (!strcmp(cmd, "watch")) {
        send_line("WATCH", NULL, NULL);
        for (;;) {
            int r = read_line(line, sizeof(line), -1);
            if (r < 0) return 0;
            if (r > 0 && strcmp(line, "OK")) print_event(line, NULL);
        }
    }
    usage();
    return 2;
}
