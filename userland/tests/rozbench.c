/* rozOS — rozbench: সিস্টেমের গতি মাপা (ধাপ ৩৭প)
 *
 *   rozbench            সব মাপ (~২০ সেকেন্ড)
 *   rozbench -q         ছোট (ফাইল ১৬ MiB, প্রতিটা ~০.৩ s) — QEMU-র script এটা চালায়
 *   rozbench -s MiB     ফাইলের মাপ (ডিফল্ট ৬৪)
 *   rozbench -d DIR     কোথায় ফাইল লেখা হবে (ডিফল্ট /home — ডিস্ক; /tmp = মেমোরি)
 *
 * মাপে: ফাইল লেখা/পড়া/কপি (MB/s), syscall/সে, context switch/সে (pipe-এ দুই প্রসেসের ping-pong),
 * fork+exit/সে, প্রোগ্রাম চালু/সে (fork+exec), malloc/সে, কার্নেলের kmalloc আর পেজ (kmon kbench),
 * memcpy (MB/s), TCP loopback (MB/s)। আগে-পরে তুলনা করতে: একই যন্ত্রে, একই সেটিংয়ে চালাও।
 * লক ভাঙা বা শিডিউলারের বদলের আগে-পরে এর মাপ দেখে সিদ্ধান্ত (claude/rozos-todo-hardening.md ৪, ৭)। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <rozos.h>

static int quick;
static long run_ms(void) { return quick ? 300 : 1000; }

static void row(const char *what, double v, const char *unit)
{
    if (v >= 100) printf("  %-34s %12.0f %s\n", what, v, unit);
    else printf("  %-34s %12.1f %s\n", what, v, unit);
    fflush(stdout);
}

static double per_sec(long n, long ms) { return ms > 0 ? (double)n * 1000.0 / (double)ms : 0; }

static void bench_files(const char *dir, long mib)
{
    char path[300], path2[300];
    static char buf[1 << 20];
    long t0, t, i;
    int fd, fd2;
    snprintf(path, sizeof path, "%s/.rozbench.dat", dir);
    snprintf(path2, sizeof path2, "%s/.rozbench2.dat", dir);
    memset(buf, 0x5A, sizeof buf);
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { printf("  files: cannot write in %s: %s\n", dir, strerror(errno)); return; }
    t0 = rozos_now_ms();
    for (i = 0; i < mib; i++) if (write(fd, buf, sizeof buf) != (ssize_t)sizeof buf) break;
    fsync(fd);
    close(fd);
    t = rozos_now_ms() - t0;
    row("file write (+fsync)", per_sec(i, t), "MB/s");
    fd = open(path, O_RDONLY);
    t0 = rozos_now_ms();
    for (i = 0; fd >= 0 && read(fd, buf, sizeof buf) > 0; i++) {}
    if (fd >= 0) close(fd);
    t = rozos_now_ms() - t0;
    row("file read (cached)", per_sec(i, t), "MB/s");
    fd = open(path, O_RDONLY);
    fd2 = open(path2, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    t0 = rozos_now_ms();
    for (i = 0; fd >= 0 && fd2 >= 0;) {
        ssize_t n = read(fd, buf, sizeof buf);
        if (n <= 0 || write(fd2, buf, (size_t)n) != n) break;
        i++;
    }
    if (fd2 >= 0) { fsync(fd2); close(fd2); }
    if (fd >= 0) close(fd);
    t = rozos_now_ms() - t0;
    row("file copy (+fsync)", per_sec(i, t), "MB/s");
    unlink(path);
    unlink(path2);
}

static void bench_syscall(void)
{
    long t0 = rozos_now_ms(), t, n = 0, i;
    do {
        for (i = 0; i < 1000; i++) (void)getppid();
        n += 1000;
        t = rozos_now_ms() - t0;
    } while (t < run_ms());
    row("syscalls (getppid)", per_sec(n, t), "per second");
}

static void bench_ctxsw(void)
{
    int a[2], b[2], pid;
    long t0, t, n = 0;
    char c = 0;
    if (pipe(a) < 0 || pipe(b) < 0) return;
    pid = fork();
    if (pid == 0) {
        while (read(a[0], &c, 1) == 1) if (c == 'q' || write(b[1], &c, 1) != 1) break;
        _exit(0);
    }
    t0 = rozos_now_ms();
    do {
        int i;
        for (i = 0; i < 200; i++) { if (write(a[1], "x", 1) != 1 || read(b[0], &c, 1) != 1) break; }
        n += 200;
        t = rozos_now_ms() - t0;
    } while (t < run_ms());
    if (write(a[1], "q", 1) < 0) {}
    waitpid(pid, NULL, 0);
    close(a[0]); close(a[1]); close(b[0]); close(b[1]);
    row("context switches (pipe ping-pong)", per_sec(n * 2, t), "per second");
}

static void bench_fork(void)
{
    long t0 = rozos_now_ms(), t, n = 0;
    do {
        int pid = fork();
        if (pid == 0) _exit(0);
        if (pid > 0) waitpid(pid, NULL, 0);
        n++;
        t = rozos_now_ms() - t0;
    } while (t < run_ms());
    row("fork + exit + wait", per_sec(n, t), "per second");
    t0 = rozos_now_ms(); n = 0;
    do {
        int pid = fork();
        if (pid == 0) { execl("/bin/true", "true", (char *)NULL); _exit(1); }
        if (pid > 0) waitpid(pid, NULL, 0);
        n++;
        t = rozos_now_ms() - t0;
    } while (t < run_ms());
    row("start a program (fork + exec)", per_sec(n, t), "per second");
}

static void bench_mem(void)
{
    long t0 = rozos_now_ms(), t, n = 0, i;
    size_t sz = 16u << 20;
    char *x = malloc(sz), *y = malloc(sz);
    do {
        for (i = 0; i < 1000; i++) { void *p = malloc(64); free(p); }
        n += 1000;
        t = rozos_now_ms() - t0;
    } while (t < run_ms());
    row("malloc(64) + free", per_sec(n, t), "per second");
    if (!x || !y) { free(x); free(y); return; }
    memset(x, 1, sz); memset(y, 2, sz);
    t0 = rozos_now_ms(); n = 0;
    do { memcpy(y, x, sz); n += 16; t = rozos_now_ms() - t0; } while (t < run_ms());
    row("memcpy", per_sec(n, t), "MB/s");
    free(x); free(y);
}

static void bench_kernel(void)
{
    char out[1024];
    long r = rozos_kcmd("kbench", out, sizeof out - 1);
    if (r <= 0) { printf("  kernel: kmon kbench not available (old kernel?)\n"); return; }
    out[r] = 0;
    fputs(out, stdout);
}

static void bench_tcp(long mib)
{
    struct sockaddr_in a;
    static char buf[64 * 1024];
    int ls = socket(AF_INET, SOCK_STREAM, 0), one = 1, pid, c;
    long t0, t, got = 0, want = mib << 20;
    if (ls < 0) { printf("  tcp: no socket\n"); return; }
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons(7790); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(ls, (struct sockaddr *)&a, sizeof a) < 0 || listen(ls, 1) < 0) { printf("  tcp: bind failed\n"); close(ls); return; }
    pid = fork();
    if (pid == 0) {
        int s = socket(AF_INET, SOCK_STREAM, 0);
        long sent = 0;
        memset(buf, 7, sizeof buf);
        if (connect(s, (struct sockaddr *)&a, sizeof a) < 0) _exit(1);
        while (sent < want) { ssize_t n = send(s, buf, sizeof buf, 0); if (n <= 0) break; sent += n; }
        close(s);
        _exit(0);
    }
    c = accept(ls, NULL, NULL);
    t0 = rozos_now_ms();
    while (c >= 0) { ssize_t n = recv(c, buf, sizeof buf, 0); if (n <= 0) break; got += n; }
    t = rozos_now_ms() - t0;
    if (c >= 0) close(c);
    close(ls);
    waitpid(pid, NULL, 0);
    row("TCP loopback (127.0.0.1)", per_sec(got >> 20, t), "MB/s");
}

int main(int argc, char **argv)
{
    const char *dir = "/home";
    long mib = 64;
    int o;
    while ((o = getopt(argc, argv, "qs:d:h")) != -1) {
        if (o == 'q') { quick = 1; mib = 16; }
        else if (o == 's') mib = atol(optarg);
        else if (o == 'd') dir = optarg;
        else { fprintf(stderr, "usage: rozbench [-q] [-s MiB] [-d DIR]\n"); return o == 'h' ? 0 : 2; }
    }
    if (mib < 1) mib = 1;
    printf("rozbench - %s (%ld MiB files in %s)\n", quick ? "quick" : "full", mib, dir);
    bench_files(dir, mib);
    bench_syscall();
    bench_ctxsw();
    bench_fork();
    bench_mem();
    bench_kernel();
    bench_tcp(quick ? 16 : 64);
    printf("rozbench: done\n");
    return 0;
}
