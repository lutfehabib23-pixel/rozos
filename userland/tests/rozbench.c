/* rozOS — rozbench: সিস্টেমের গতি মাপা (ধাপ ৩৭প)
 *
 *   rozbench            সব মাপ (~২০ সেকেন্ড)
 *   rozbench -q         ছোট (ফাইল ১৬ MiB, প্রতিটা ~০.৩ s) — QEMU-র script এটা চালায়
 *   rozbench -s MiB     ফাইলের মাপ (ডিফল্ট ৬৪)
 *   rozbench -d DIR     কোথায় ফাইল লেখা হবে (ডিফল্ট /home — ডিস্ক; /tmp = মেমোরি)
 *   rozbench -j N       ধাপ ৩৭ফ: একসাথে N প্রসেস (৩৭ব: -j 0 = যত কোর; সংখ্যা না দিলে ভুল জানায়) — ১টায় আর Nটায় মোট কাজ/সে, কতগুণ বাড়ল, আর সেই সময়ের
 *                       লকের অপেক্ষা (kmon locks)। লক ভাঙার আগে-পরে তুলনার জন্য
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
#include <sys/stat.h>                                    /* ৩৭ফ: fstat */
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

/* ---------- ধাপ ৩৭ফ: একসাথে কয়েকটা প্রসেস (-j N) ----------
 * প্রতিটা কাজ প্রথমে ১টা প্রসেসে, তারপর Nটায় একসাথে (সবাই একই মুহূর্তে শুরু — "go" pipe)। প্রত্যেকে run_ms()
 * ধরে চালিয়ে কতবার করল তা result pipe-এ পাঠায়। মোট/সে আর ১টার তুলনায় কতগুণ: N কোরে আদর্শ = N গুণ;
 * ১-এর কাছে থাকলে কোনো লকে সবাই একে একে চলছে। */
enum { PJ_SYSCALL, PJ_STAT, PJ_READ, PJ_CREATE, PJ_FORK, PJ_PIPE, PJ_COUNT };
static const char *const pj_name[PJ_COUNT] = {
    "syscalls (getppid) - no lock", "open + fstat + close", "read 64 KiB (cached file)",
    "create + write 4 KiB + delete", "fork + exit + wait", "pipe ping-pong (own pair)" };

static long pj_work(int kind, const char *dir, int id, long ms)
{
    char path[300];
    static char buf[65536];
    long n = 0, t0;
    int fd = -1, a[2], b[2], pid = -1;
    char c = 0;
    snprintf(path, sizeof path, "%s/.rozbench-j%d.dat", dir, id);
    if (kind == PJ_STAT || kind == PJ_READ) {
        fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) return -1;
        memset(buf, 0x33, sizeof buf);
        if (write(fd, buf, sizeof buf) != (ssize_t)sizeof buf) { close(fd); return -1; }
        close(fd);
        fd = kind == PJ_READ ? open(path, O_RDONLY) : -1;
        if (kind == PJ_READ && fd < 0) return -1;
    }
    if (kind == PJ_PIPE) {
        if (pipe(a) < 0 || pipe(b) < 0) return -1;
        pid = fork();
        if (pid == 0) {
            while (read(a[0], &c, 1) == 1) if (c == 'q' || write(b[1], &c, 1) != 1) break;
            _exit(0);
        }
        if (pid < 0) return -1;
    }
    t0 = rozos_now_ms();
    while (rozos_now_ms() - t0 < ms) {
        int i;
        for (i = 0; i < 20; i++) {
            if (kind == PJ_SYSCALL) { int k; for (k = 0; k < 50; k++) (void)getppid(); n += 49; }
            else if (kind == PJ_STAT) {
                struct stat st;
                int f = open(path, O_RDONLY);
                if (f < 0) return -1;
                fstat(f, &st);
                close(f);
            } else if (kind == PJ_READ) {
                if (pread(fd, buf, sizeof buf, 0) != (ssize_t)sizeof buf) return -1;
            } else if (kind == PJ_CREATE) {
                int f = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
                if (f < 0) return -1;
                if (write(f, buf, 4096) != 4096) { close(f); return -1; }
                close(f);
                unlink(path);
            } else if (kind == PJ_FORK) {
                int p = fork();
                if (p == 0) _exit(0);
                if (p > 0) waitpid(p, NULL, 0);
            } else {
                if (write(a[1], "x", 1) != 1 || read(b[0], &c, 1) != 1) return -1;
            }
            n++;
        }
    }
    if (fd >= 0) close(fd);
    if (kind == PJ_PIPE) {
        if (write(a[1], "q", 1) < 0) {}
        waitpid(pid, NULL, 0);
        close(a[0]); close(a[1]); close(b[0]); close(b[1]);
    }
    if (kind == PJ_STAT || kind == PJ_READ) unlink(path);
    return n;
}

/* nproc প্রসেস একসাথে; ফেরত: মোট কাজ (কেউ ব্যর্থ হলে -1) */
static long pj_run(int kind, const char *dir, int nproc, long ms)
{
    int go[2], res[2], i, failed = 0;
    long total = 0;
    if (pipe(go) < 0 || pipe(res) < 0) return -1;
    for (i = 0; i < nproc; i++) {
        int pid = fork();
        if (pid == 0) {
            char g;
            long n;
            close(go[1]); close(res[0]);
            if (read(go[0], &g, 1) != 1) _exit(1);
            n = pj_work(kind, dir, i, ms);
            if (write(res[1], &n, sizeof n) != (ssize_t)sizeof n) {}
            _exit(0);
        }
        if (pid < 0) { failed = 1; break; }
    }
    close(go[0]); close(res[1]);
    for (; i > 0; i--) if (write(go[1], "g", 1) != 1) break;
    close(go[1]);
    for (;;) {
        long n;
        ssize_t r = read(res[0], &n, sizeof n);
        if (r != (ssize_t)sizeof n) break;
        if (n < 0) failed = 1; else total += n;
    }
    close(res[0]);
    while (waitpid(-1, NULL, 0) > 0) {}
    return failed ? -1 : total;
}

/* ধাপ ৩৭য: কোর-প্রতি ব্যস্ত আর ফাঁকা সময় (ms) — দুবার পড়ে "গড়ে কয়টা কোর ব্যস্ত ছিল"। প্রতিটা কোরের
 * ভাগ = Δব্যস্ত / (Δব্যস্ত + Δফাঁকা), সব কোর যোগ (টাইমারের হিসাব আর ঘড়ির তফাত নিজে থেকেই কাটে) */
static struct rozos_sysstat bz0, bz1;
static int busy_now(struct rozos_sysstat *st) { return rozos_sysstat(st) > 0 ? 0 : -1; }
static double busy_cores(void)
{
    double c = 0;
    unsigned i;
    for (i = 0; i < bz1.ncpu && i < ROZOS_SYSSTAT_CPUS; i++) {
        unsigned long long b = bz1.cpu_busy_ms[i] - bz0.cpu_busy_ms[i], d = bz1.cpu_idle_ms[i] - bz0.cpu_idle_ms[i];
        if (b + d) c += (double)b / (double)(b + d);
    }
    return c;
}

static void bench_parallel(const char *dir, int nproc)
{
    long ms = quick ? 500 : 1500;
    int k;
    char out[16384];
    long r;
    printf("\nparallel: 1 process, then %d processes at the same time (%ld ms each, files in %s)\n", nproc, ms, dir);
    printf("  %-34s %12s %12s %8s %7s\n", "", "1 process/s", "all/s", "x", "cores");   /* ৩৭য: cores */
    (void)rozos_kcmd("locks reset", out, sizeof out - 1);
    for (k = 0; k < PJ_COUNT; k++) {
        long one = pj_run(k, dir, 1, ms), all;
        int have = busy_now(&bz0) == 0;      /* ৩৭য: শুধু "সবাই একসাথে" অংশের সময় */
        all = pj_run(k, dir, nproc, ms);
        if (have) have = busy_now(&bz1) == 0;
        if (one < 0 || all < 0) { printf("  %-34s failed (%s)\n", pj_name[k], strerror(errno)); continue; }
        printf("  %-34s %12.0f %12.0f %7.2fx", pj_name[k], per_sec(one, ms), per_sec(all, ms),
               one > 0 ? (double)all / (double)one : 0.0);
        if (have) printf(" %7.1f", busy_cores());   /* গড়ে কয়টা কোর ব্যস্ত */
        printf("\n");
        fflush(stdout);
    }
    printf("  (cores = how many CPU cores were busy on average while all ran; spinning on a lock counts as busy)\n");
    r = rozos_kcmd("locks", out, sizeof out - 1);
    if (r > 0) {
        out[r] = 0;
        printf("\nlock waits during the parallel test (kmon locks):\n");
        fputs(out, stdout);
    }
}

int main(int argc, char **argv)
{
    const char *dir = "/home";
    long mib = 64;
    int o, jobs = 0;
    while ((o = getopt(argc, argv, "qs:d:j:h")) != -1) {
        if (o == 'q') { quick = 1; mib = 16; }
        else if (o == 's') mib = atol(optarg);
        else if (o == 'd') dir = optarg;
        else if (o == 'j') {                              /* ৩৭ফ; ৩৭ব: ভুল লেখা ধরা, ০ = কোর */
            char *end;
            long v = strtol(optarg, &end, 10);
            if (end == optarg || *end || v < 0) {
                fprintf(stderr, "rozbench: -j needs a number of processes (for example -j 4, or -j 0 = one per CPU core), not \"%s\"\n", optarg);
                return 2;
            }
            jobs = v == 0 ? (int)sysconf(_SC_NPROCESSORS_ONLN) : (int)v;
            if (jobs < 1) jobs = 1;
        }
        else { fprintf(stderr, "usage: rozbench [-q] [-s MiB] [-d DIR] [-j N]   (-j 0 = one per CPU core)\n"); return o == 'h' ? 0 : 2; }
    }
    if (mib < 1) mib = 1;
    if (jobs > 0) {                                       /* ৩৭ফ: শুধু একসাথের মাপ (৩৭ব: jobs > 0 মানে -j দেওয়া হয়েছে) */
        if (jobs > 64) jobs = 64;
        printf("rozbench - parallel, %d processes\n", jobs);
        bench_parallel(dir, jobs);
        printf("rozbench: done\n");
        return 0;
    }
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
