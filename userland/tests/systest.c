/* rozOS — /bin/systest: ধাপ ৬-এর কার্নেল-টেস্ট (ধাপ ৬-এ এটাই /bin/init ছিল)
 *
 * ধাপ ৭ থেকে init shell চালায়, তাই টেস্টগুলো এখানে সরানো — shell থেকে `systest`।
 * syscall দুই পথে, brk, mmap, স্ট্যাক বাড়া, ফাইল, getdents64, fork/execve/wait,
 * ভুল করা প্রসেস শেষ হওয়া, preemption ও FPU অবস্থা, sleep, kill। শেষে exit (ব্যর্থ টেস্টের সংখ্যা)।
 * ধাপ ৭: rozlibc দিয়ে লেখা (আগে ছোট rozsys.h ছিল), সাথে কয়েকটা libc-টেস্ট।
 * ধাপ ১০: getrandom, /dev/urandom, sscanf-এর double, rozhttp-এর SHA-256।
 * ধাপ ১২: sscanf %[...] ও %n, fscanf।
 * ধাপ ১৬ক: libc সামঞ্জস্য — নতুন syscall (select, readv, pread, fcntl, fsync), নিখুঁত
 * printf, scanf, TZ, wchar/UTF-8, regex, getopt_long, iconv, memstream, libm, pwd।
 * ধাপ ১৬খ-১: আসল signal handler (SA_SIGINFO, mask, sigsuspend, setitimer, EINTR/SA_RESTART,
 * SIGCHLD, SIGSEGV/SIGFPE ধরা, sigaltstack, nanosleep-এর বাকি সময়, sigwait), SIGWINCH,
 * আর Lua ও zlib (/bin/lua, gzip/gunzip)।
 * ধাপ ১৬খ-২: থ্রেড — pthread_create/join, mutex, cond, errno প্রতি থ্রেডে, TSD, once,
 * semaphore, barrier, detached, FPU, exit/pthread_exit/execve-এর সাথে থ্রেড। */

#include <linux/videodev2.h>
#include <sys/joystick.h>                /* ধাপ ৪০খ */
#include <spawn.h>                       /* ধাপ ৪০গ */
#include <sys/sysinfo.h>
#include <sys/file.h>                        /* ধাপ ৪১ছ: flock */
#include <sys/statvfs.h>
#include <stdio.h>
#include <rozgfx.h>
#include <rozbn.h>
#include <poll.h>
#include <sys/epoll.h>                       /* ধাপ ৪০জ */
#include <sys/prctl.h>                       /* ধাপ ৪০থ */
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/eventfd.h>
#include <pty.h>
#include <sys/un.h>
#include <sys/ioctl.h>
#include <sys/soundcard.h>                   /* ধাপ ৩৯ঘ */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/wait.h>
#include <sys/ptrace.h>
#include <sys/user.h>
#include <sys/mman.h>
#include <sys/fb.h>           /* ধাপ ৪২ধ */
#include <sys/utsname.h>
#include <time.h>
#include <signal.h>
#include <ctype.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/resource.h>                    /* ধাপ ৩৭প: অগ্রাধিকার */
#include <netdb.h>                           /* ধাপ ৩৭থ: getaddrinfo (IPv6 পরীক্ষা) */
#include <sys/random.h>
#include <rozos.h>
#include <rozlock.h>          /* ধাপ ১৯ছ */
#include <rozauth.h>          /* ধাপ ৪২ণ */
#include <rozsetup.h>         /* ধাপ ৪২ai */
#include <rozhome.h>          /* ধাপ ৪২ত */
#include <dirent.h>
#include <ctype.h>
#include "rozhttp.h"
#include "rozui.h"
#include "rozgame.h"
#include "rozcref.h"
#include "rozhome.h"                         /* ধাপ ৪২al */
#include "rozlang.h"                         /* ধাপ ৪০ড */
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/select.h>
#include <sys/uio.h>
#include <sys/poll.h>                         /* ধাপ ৪২as: glib-এর জন্য rozlibc-এর ঘাটতি */
#include <malloc.h>
#include <mntent.h>
#include <resolv.h>
#include <libintl.h>
#include <wchar.h>
#include <wctype.h>
#include <regex.h>
#include <getopt.h>
#include <fnmatch.h>
#include <iconv.h>
#include <locale.h>
#include <math.h>
#include <fenv.h>
#include <pwd.h>
#include <pthread.h>                         /* ধাপ ৩৮ধ */
#include <sys/auxv.h>                        /* ধাপ ৩৮ধ */
#include <grp.h>
#include <inttypes.h>
#include <limits.h>                          /* ধাপ ৪০থ: OPEN_MAX */
#include <search.h>
#include <syslog.h>
#include <dlfcn.h>
#include <setjmp.h>
#include <sys/time.h>
#include <pthread.h>
#include <semaphore.h>
#include <sched.h>

#define SYS_getpid 39

static int passed, failed;

static void check(int ok, const char *what)
{
    if (ok) {
        passed++;
        printf("systest: [ ok ] %s\n", what);
    } else {
        failed++;
        printf("systest: [FAIL] %s\n", what);
    }
}

static int run(const char *path, char *const *argv, int *status)
{
    static char *const envp[] = { "PATH=/bin", "FROM=init", NULL };
    int pid;
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        execve(path, argv, envp);
        printf("systest: execve %s failed\n", path);
        _exit(127);
    }
    if (pid < 0) {
        return pid;
    }
    return waitpid(pid, status, 0) == pid ? pid : -1;
}

/* প্রতি স্তরে 4 KiB স্ট্যাক; ফেরার পথে প্রতিটি স্তরের লেখা মান যাচাই */
static int deep(int n)
{
    volatile char buf[4096];
    buf[0] = (char)(n & 0x7F);
    buf[4095] = (char)(n & 0x7F);
    if (n == 0) {
        return 0;
    }
    return deep(n - 1) + (buf[0] != (char)(n & 0x7F)) + (buf[4095] != (char)(n & 0x7F));
}

static void test_basics(void)
{
    struct utsname un;
    check(getpid() > 1, "getpid() (syscall instruction)");
    check(__syscall_int80(SYS_getpid, 0, 0, 0) == getpid(), "getpid via int 0x80");
    check(__syscall3(999, 0, 0, 0) == -ENOSYS, "unknown syscall returns -ENOSYS");
    if (uname(&un) == 0) {
        printf("systest: uname: %s %s %s %s\n", un.sysname, un.nodename, un.release, un.machine);
        check(1, "uname");
    } else {
        check(0, "uname");
    }
    check(write(1, (void *)0xffff800000000000UL, 16) == -1 && errno == EFAULT,
          "kernel address rejected (EFAULT)");
}

static void test_memory(void)
{
    char *base = (char *)sbrk(0), *top;
    unsigned char *m;
    long i, bad = 0;

    top = brk(base + 256 * 1024) == 0 ? base + 256 * 1024 : NULL;
    check(top == base + 256 * 1024, "brk grows by 256 KiB");
    for (i = 0; i < 256 * 1024; i += 4096) base[i] = (char)i;
    for (i = 0; i < 256 * 1024; i += 4096) bad += base[i] != (char)i;
    check(bad == 0, "brk memory is usable");
    brk(base);

    m = (unsigned char *)mmap(NULL, 1 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    check(m != MAP_FAILED, "mmap 1 MiB anonymous");
    if (m != MAP_FAILED) {
        bad = 0;
        for (i = 0; i < (1 << 20); i++) bad += m[i] != 0;
        for (i = 0; i < (1 << 20); i++) m[i] = (unsigned char)(i * 7);
        for (i = 0; i < (1 << 20); i++) bad += m[i] != (unsigned char)(i * 7);
        check(bad == 0, "mmap memory zeroed and writable");
        check(munmap(m, 1 << 20) == 0, "munmap");
    }
    check(deep(256) == 0, "stack grows on demand (1 MiB of recursion)");
}

static void test_files(void)
{
    static const char msg[] = "written by /bin/init from ring 3\n";
    char buf[128], cwd[64];
    unsigned char dents[2048];
    long n, off, count = 0;
    int fd;

    fd = open("/tmp/init-test.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    check(fd >= 3, "open(O_CREAT) gets fd >= 3");
    check(write(fd, msg, sizeof(msg) - 1) == (long)sizeof(msg) - 1, "write to /tmp");
    close(fd);
    fd = open("/tmp/init-test.txt", O_RDONLY);
    n = read(fd, buf, sizeof(buf));
    check(n == (long)sizeof(msg) - 1 && !memcmp(buf, msg, (size_t)n), "read back the same bytes");
    close(fd);

    check(chdir("/tmp") == 0 && getcwd(cwd, sizeof(cwd)) != NULL && !strcmp(cwd, "/tmp"), "chdir/getcwd");
    fd = open("init-test.txt", O_RDONLY);
    check(fd >= 0, "relative path uses the cwd");
    close(fd);
    check(unlink("init-test.txt") == 0, "unlink");
    chdir("/");

    fd = open("/bin", O_RDONLY | O_DIRECTORY);
    printf("systest: /bin:");
    while ((n = __syscall3(217, fd, dents, sizeof(dents))) > 0) {
        for (off = 0; off < n; ) {
            unsigned short reclen = *(unsigned short *)(dents + off + 16);
            printf(" %s", (char *)(dents + off + 19));
            count++;
            off += reclen;
        }
    }
    printf("\n");
    close(fd);
    check(count >= 4, "getdents64 lists /bin");
}

static void test_processes(void)
{
    static char *const hello_argv[] = { "hello", "first arg", "second", NULL };
    static char *const crash_argv[] = { "crash", NULL };
    static char *const ud_argv[] = { "crash", "ud", NULL };
    static char *const spin_a[] = { "spin", "A", NULL };
    static char *const spin_b[] = { "spin", "B", NULL };
    static char *const envp[] = { "PATH=/bin", NULL };
    int st = 0, pa, pb, sa = -1, sb = -1, i, shared = 5, me = getpid();
    long t0;

    fflush(stdout);
    pa = fork();
    if (pa == 0) {
        shared = 99;                         /* সন্তানের নিজস্ব কপিতে */
        _exit(shared == 99 && getppid() == me ? 42 : 1);
    }
    check(pa > 1 && waitpid(pa, &st, 0) == pa && WIFEXITED(st) && WEXITSTATUS(st) == 42,
          "fork: child gets its own copy, exit code 42");
    check(shared == 5, "fork: parent memory unchanged");

    check(run("/bin/hello", hello_argv, &st) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 7,
          "fork + execve /bin/hello with arguments, exit code 7");
    check(run("/bin/crash", crash_argv, &st) > 0 && !WIFEXITED(st) && WTERMSIG(st) == 11,
          "NULL write kills only that process (SIGSEGV)");
    check(run("/bin/crash", ud_argv, &st) > 0 && !WIFEXITED(st) && WTERMSIG(st) == 4,
          "invalid opcode kills only that process (SIGILL)");
    check(run("/bin/does-not-exist", hello_argv, &st) > 0 && WEXITSTATUS(st) == 127,
          "execve of a missing file fails cleanly");
    check(waitpid(-1, &st, 0) == -1 && errno == ECHILD, "wait with no children returns ECHILD");

    printf("systest: two busy processes, no yield (letters should interleave):\nsystest:   ");
    fflush(stdout);
    pa = fork();
    if (pa == 0) { execve("/bin/spin", spin_a, envp); _exit(127); }
    pb = fork();
    if (pb == 0) { execve("/bin/spin", spin_b, envp); _exit(127); }
    for (i = 0; i < 2; i++) {
        int pid = waitpid(-1, &st, 0);
        if (pid == pa) sa = st;
        if (pid == pb) sb = st;
    }
    printf("\n");
    check(sa == 0 && sb == 0, "preemptive multitasking + FPU state per process");

    t0 = rozos_now_ms();
    usleep(200000);
    t0 = rozos_now_ms() - t0;
    check(t0 >= 195 && t0 < 400, "nanosleep 200 ms");

    pa = fork();
    if (pa == 0) {
        for (;;) {
        }
    }
    usleep(30000);
    check(kill(pa, 9) == 0 && waitpid(pa, &st, 0) == pa && WTERMSIG(st) == 9,
          "kill(SIGKILL) ends a spinning child");
}

/* ধাপ ৭: rozlibc-র কিছু অংশ */
static int cmp_int(const void *a, const void *b)
{
    return *(const int *)a - *(const int *)b;
}

static void test_libc(void)
{
    char buf[128], *p, *big;
    int v[6] = { 5, 3, 9, 1, 7, 2 }, i, sorted = 1;
    FILE *f;

    snprintf(buf, sizeof(buf), "%d|%5s|%-4x|%05.1f|%c|%lu", -42, "ab", 255, 3.14159, 'z', 1234567890123UL);
    check(!strcmp(buf, "-42|   ab|ff  |003.1|z|1234567890123"), "snprintf formats");
    check(strtol("-0x1f", NULL, 0) == -31 && atoi("  77") == 77, "strtol/atoi");
    qsort(v, 6, sizeof(int), cmp_int);
    for (i = 1; i < 6; i++) sorted &= v[i - 1] <= v[i];
    check(sorted, "qsort");
    p = (char *)malloc(100);
    big = (char *)malloc(1 << 20);                    /* mmap পথ */
    check(p && big, "malloc small and large");
    if (p && big) {
        memset(big, 0x5A, 1 << 20);
        p = (char *)realloc(p, 5000);
        check(p != NULL && big[12345] == 0x5A, "realloc keeps data");
    }
    free(p);
    free(big);
    check(setenv("ROZ_TEST", "yes", 1) == 0 && !strcmp(getenv("ROZ_TEST"), "yes"), "setenv/getenv");

    f = fopen("/tmp/libc-test.txt", "w");
    check(f != NULL, "fopen for writing");
    if (f) {
        fprintf(f, "line one\nline %d\n", 2);
        fclose(f);
    }
    f = fopen("/tmp/libc-test.txt", "r");
    if (f) {
        check(fgets(buf, sizeof(buf), f) && !strcmp(buf, "line one\n") &&
              fgets(buf, sizeof(buf), f) && !strcmp(buf, "line 2\n") && !fgets(buf, sizeof(buf), f),
              "fgets reads lines back");
        fclose(f);
    } else {
        check(0, "fgets reads lines back");
    }
    remove("/tmp/libc-test.txt");
}

/* ধাপ ৯: TCP সার্ভার + ক্লায়েন্ট (loopback), UDP, DNS-ছাড়া ঠিকানা */
static void test_net(void)
{
    struct sockaddr_in a;
    socklen_t al = sizeof(a);
    char buf[64];
    int ls, c, st, pid, one = 1;

    check(inet_addr("10.0.2.15") == htonl(0x0A00020F), "inet_addr / htonl");
    ls = socket(AF_INET, SOCK_STREAM, 0);
    check(ls >= 0, "socket(AF_INET, SOCK_STREAM)");
    if (ls < 0) return;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(7777);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    check(bind(ls, (struct sockaddr *)&a, sizeof(a)) == 0 && listen(ls, 4) == 0, "bind + listen on 127.0.0.1:7777");
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        int s = socket(AF_INET, SOCK_STREAM, 0);
        if (connect(s, (struct sockaddr *)&a, sizeof(a)) < 0) _exit(1);
        send(s, "ping over tcp", 13, 0);
        if (recv(s, buf, sizeof(buf), 0) != 13 || memcmp(buf, "PING OVER TCP", 13)) _exit(2);
        close(s);
        _exit(0);
    }
    c = accept(ls, (struct sockaddr *)&a, &al);
    check(c >= 0, "accept a connection");
    if (c >= 0) {
        int n = (int)recv(c, buf, sizeof(buf), 0), i;
        for (i = 0; i < n; i++) buf[i] = (char)toupper((unsigned char)buf[i]);
        check(n == 13, "recv on the server side");
        send(c, buf, (size_t)(n > 0 ? n : 0), 0);
        close(c);
    }
    check(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0, "TCP client got the echo back");
    close(ls);

    {
        int u1 = socket(AF_INET, SOCK_DGRAM, 0), u2 = socket(AF_INET, SOCK_DGRAM, 0);
        struct sockaddr_in b, from;
        socklen_t fl = sizeof(from);
        memset(&b, 0, sizeof(b));
        b.sin_family = AF_INET;
        b.sin_port = htons(7778);
        b.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(u1, (struct sockaddr *)&b, sizeof(b));
        sendto(u2, "udp!", 4, 0, (struct sockaddr *)&b, sizeof(b));
        check(recvfrom(u1, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fl) == 4 && !memcmp(buf, "udp!", 4),
              "UDP datagram over loopback");
        close(u1);
        close(u2);
    }
}

/* ধাপ ১০ */
static void test_phase10(void)
{
    unsigned char a[32], b[32];
    double d = 0;
    int x = 0, fd, n;
    struct rozhttp_sha256 h;
    char hex[65];

    memset(a, 0, sizeof(a));
    memset(b, 0, sizeof(b));
    check(getrandom(a, sizeof(a), 0) == 32 && getrandom(b, sizeof(b), 0) == 32 && memcmp(a, b, 32) != 0,
          "getrandom gives fresh bytes each time");
    fd = open("/dev/urandom", O_RDONLY);
    n = fd >= 0 ? (int)read(fd, a, sizeof(a)) : -1;
    if (fd >= 0) close(fd);
    check(n == 32 && memcmp(a, b, 32) != 0, "/dev/urandom reads");
    check(sscanf("HTTP/1.1 404 x 2.5e3", "HTTP/%*d.%*d %d x %lg", &x, &d) == 2 && x == 404 && d == 2500.0,
          "sscanf %*d and %lg");
    rozhttp_sha256_init(&h);
    rozhttp_sha256_update(&h, "abc", 3);
    rozhttp_sha256_hex(&h, hex);
    check(!strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "SHA-256 (rozhttp)");
}

/* ধাপ ১২: scanf পরিবার */
static void test_phase12(void)
{
    char a[32], b[32];
    int x = 0, y = 0, n = 0;
    FILE *f;
    check(sscanf("name: rozOS v12\n", "name: %[^\n]%n", a, &n) == 1 && !strcmp(a, "rozOS v12") && n == 15,
          "sscanf %[^\\n] and %n");
    check(sscanf("abc123 0x1f", "%[a-z]%d %i", b, &x, &y) == 3 && !strcmp(b, "abc") && x == 123 && y == 31,
          "sscanf %[a-z], %d, %i with 0x");
    f = fopen("/tmp/systest-scanf.txt", "w");
    if (f) {
        fprintf(f, "42 3.5 word\n");
        fclose(f);
    }
    f = fopen("/tmp/systest-scanf.txt", "r");
    {
        double d = 0;
        int r = f ? fscanf(f, "%d %lf %31s", &x, &d, a) : -1;
        check(r == 3 && x == 42 && d == 3.5 && !strcmp(a, "word") && fscanf(f, "%d", &y) == EOF, "fscanf from a file, EOF at the end");
    }
    if (f) fclose(f);
    unlink("/tmp/systest-scanf.txt");
}

/* ধাপ ১৩: pipe, poll, shared memory */
static void test_phase13(void)
{
    int fds[2], st = 0;
    char buf[64];
    struct pollfd pf;
    pid_t pid;

    check(pipe(fds) == 0, "pipe() gives two fds");
    check(write(fds[1], "hello", 5) == 5 && read(fds[0], buf, sizeof(buf)) == 5 && !memcmp(buf, "hello", 5),
          "pipe: bytes written come out of the read end");
    pf.fd = fds[0]; pf.events = POLLIN; pf.revents = 0;
    check(poll(&pf, 1, 0) == 0, "poll: empty pipe is not readable");
    write(fds[1], "x", 1);
    pf.revents = 0;
    check(poll(&pf, 1, 100) == 1 && (pf.revents & POLLIN), "poll: pipe with data is readable");
    read(fds[0], buf, 1);
    close(fds[1]);
    check(read(fds[0], buf, sizeof(buf)) == 0, "pipe: EOF when the writer is closed");
    close(fds[0]);

    /* fork + pipe: সন্তান লেখে, মা পড়ে */
    if (pipe(fds) == 0) {
        pid = fork();
        if (pid == 0) {
            close(fds[0]);
            write(fds[1], "from child", 10);
            _exit(0);
        }
        close(fds[1]);
        memset(buf, 0, sizeof(buf));
        {
            ssize_t n = read(fds[0], buf, sizeof(buf));
            waitpid(pid, &st, 0);
            check(n == 10 && !strcmp(buf, "from child"), "pipe between parent and child (fork)");
        }
        close(fds[0]);
    }
    if (pipe(fds) == 0) {
        close(fds[0]);
        check(write(fds[1], "x", 1) < 0 && errno == EPIPE, "pipe: write without a reader fails (EPIPE)");
        close(fds[1]);
    }

    /* shared memory: নাম দিয়ে, তারপর fork-এ MAP_SHARED|MAP_ANONYMOUS */
    {
        int fd = shm_open("/systest", O_CREAT | O_RDWR, 0600);
        char *p = MAP_FAILED, *q = MAP_FAILED;
        int fd2;
        if (fd >= 0 && ftruncate(fd, 8192) == 0) {
            p = (char *)mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        }
        fd2 = shm_open("/systest", O_RDWR, 0);
        if (fd2 >= 0) q = (char *)mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, fd2, 0);
        if (p != MAP_FAILED) strcpy(p + 4096, "shared!");
        check(p != MAP_FAILED && q != MAP_FAILED && p != q && !strcmp(q + 4096, "shared!"),
              "shm_open + mmap(MAP_SHARED): two mappings, same memory");
        if (p != MAP_FAILED) munmap(p, 8192);
        if (q != MAP_FAILED) munmap(q, 8192);
        if (fd >= 0) close(fd);
        if (fd2 >= 0) close(fd2);
        check(shm_unlink("/systest") == 0 && shm_open("/systest", O_RDWR, 0) < 0 && errno == ENOENT,
              "shm_unlink removes the name");
    }
    {
        volatile int *shared = (volatile int *)mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                                                    MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        if (shared != MAP_FAILED) {
            *shared = 1;
            pid = fork();
            if (pid == 0) {
                *shared = 42;
                _exit(0);
            }
            waitpid(pid, &st, 0);
        }
        check(shared != MAP_FAILED && *shared == 42, "MAP_SHARED|MAP_ANONYMOUS: child's write seen by parent");
        if (shared != MAP_FAILED) munmap((void *)shared, 4096);
    }
}

/* ধাপ ৩৮প: line discipline — echo, Backspace, Ctrl+U, Ctrl+D, তীর-কী বাদ, raw, poll */
static void test_phase38u_tty(int m, int sl)
{
    char buf[64];
    struct termios t, o;
    struct pollfd pf;
    ssize_t n;
    n = read(m, buf, sizeof(buf));               /* আগের "key\n"-এর echo */
    check(n == 4 && !memcmp(buf, "key\n", 4), "tty: typed text is echoed (ECHO)");
    write(m, "kez\x7fy\x1b[Ab\x15hello\n", 16); /* Backspace, তীর-কী, Ctrl+U */
    n = read(sl, buf, sizeof(buf));
    check(n == 6 && !memcmp(buf, "hello\n", 6), "tty: Backspace, Ctrl+U, arrow keys left out (ICANON)");
    n = read(m, buf, sizeof(buf));
    check(n > 0, "tty: erase is echoed");
    pf.fd = sl; pf.events = POLLIN; pf.revents = 0;
    write(m, "par", 3);
    check(poll(&pf, 1, 50) == 0, "tty: poll waits for the whole line");
    write(m, "t\n", 2);
    check(poll(&pf, 1, 50) == 1 && (pf.revents & POLLIN), "tty: poll sees the line after Enter");
    n = read(sl, buf, 2);
    check(n == 2 && read(sl, buf + 2, sizeof(buf) - 2) == 3 && !memcmp(buf, "part\n", 5), "tty: a line can be read in pieces");
    write(m, "\x04", 1);
    check(read(sl, buf, sizeof(buf)) == 0, "tty: Ctrl+D on an empty line = end of input");
    while (poll(&(struct pollfd){ m, POLLIN, 0 }, 1, 0) == 1 && read(m, buf, sizeof(buf)) > 0) {}
    check(tcgetattr(sl, &t) == 0 && (t.c_lflag & ICANON) && (t.c_lflag & ECHO) && t.c_cc[VERASE] == 0x7f,
          "tty: tcgetattr shows ICANON, ECHO and VERASE");
    o = t;
    t.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
    tcsetattr(sl, TCSANOW, &t);
    write(m, "ab", 2);
    n = read(sl, buf, sizeof(buf));
    check(n == 2 && !memcmp(buf, "ab", 2) && poll(&(struct pollfd){ m, POLLIN, 0 }, 1, 0) == 0,
          "tty: raw mode (ICANON and ECHO off) gives keys at once, no echo");
    tcsetattr(sl, TCSANOW, &o);
}

/* ধাপ ১৪: PTY, AF_UNIX socket, process group আর SIGINT */
static void test_phase14(void)
{
    int m = -1, sl = -1, st = 0;
    char buf[64];
    pid_t pid;
    struct winsize ws;

    check(openpty(&m, &sl, NULL, NULL, NULL) == 0 && isatty(sl), "openpty: slave is a terminal");
    if (m >= 0) {
        ssize_t n;
        write(sl, "out", 3);
        n = read(m, buf, sizeof(buf));
        check(n == 3 && !memcmp(buf, "out", 3), "pty: slave output arrives at the master");
        write(m, "key\n", 4);                    /* ধাপ ৩৮প: নতুন pty লাইন ধরে পড়ে — Enter পর্যন্ত */
        n = read(sl, buf, sizeof(buf));
        check(n == 4 && !memcmp(buf, "key\n", 4), "pty: master input arrives at the slave");
        test_phase38u_tty(m, sl);
        ws.ws_row = 33; ws.ws_col = 77; ws.ws_xpixel = ws.ws_ypixel = 0;
        ioctl(m, TIOCSWINSZ, &ws);
        memset(&ws, 0, sizeof(ws));
        check(ioctl(sl, TIOCGWINSZ, &ws) == 0 && ws.ws_row == 33 && ws.ws_col == 77, "pty: window size set and read");
        close(sl);
        check(read(m, buf, sizeof(buf)) == 0, "pty: master reads EOF when the slave is closed");
        close(m);
    }

    {
        int srv = socket(AF_UNIX, SOCK_STREAM, 0), c;
        struct sockaddr_un a;
        memset(&a, 0, sizeof(a));
        a.sun_family = AF_UNIX;
        strcpy(a.sun_path, "/tmp/.systest-unix");
        check(srv >= 0 && bind(srv, (struct sockaddr *)&a, sizeof(a)) == 0 && listen(srv, 4) == 0,
              "AF_UNIX: socket, bind, listen");
        pid = fork();
        if (pid == 0) {
            int cs = socket(AF_UNIX, SOCK_STREAM, 0);
            if (cs < 0 || connect(cs, (struct sockaddr *)&a, sizeof(a)) < 0) _exit(1);
            write(cs, "hello unix", 10);
            if (read(cs, buf, sizeof(buf)) != 4) _exit(2);
            _exit(memcmp(buf, "pong", 4) ? 3 : 0);
        }
        c = accept(srv, NULL, NULL);
        memset(buf, 0, sizeof(buf));
        if (c >= 0) {
            read(c, buf, sizeof(buf));
            write(c, "pong", 4);
        }
        waitpid(pid, &st, 0);
        check(c >= 0 && !strcmp(buf, "hello unix") && WIFEXITED(st) && WEXITSTATUS(st) == 0,
              "AF_UNIX: connect, accept, talk both ways");
        if (c >= 0) close(c);
        close(srv);
        {
            int t = socket(AF_UNIX, SOCK_STREAM, 0);
            check(t >= 0 && connect(t, (struct sockaddr *)&a, sizeof(a)) < 0 && errno == ECONNREFUSED,
                  "AF_UNIX: name is gone after the server closes");
            if (t >= 0) close(t);
        }
    }

    pid = fork();
    if (pid == 0) {
        signal(SIGINT, SIG_IGN);
        setpgid(0, 0);
        sleep(5);
        _exit(7);
    }
    setpgid(pid, pid);
    usleep(100000);
    kill(-pid, SIGINT);                  /* উপেক্ষা করে */
    usleep(100000);
    kill(pid, SIGTERM);
    waitpid(pid, &st, 0);
    check(WIFSIGNALED(st) && WTERMSIG(st) == SIGTERM, "SIG_IGN ignores SIGINT to a process group, SIGTERM still works");
}

/* ধাপ ১৪খ: Files, Code, rozui উইজেট-লাইব্রেরি, আইকন */
static void test_phase14b(void)
{
    int st = 0, n = 0;
    char *c;
    FILE *f;
    check(access("/bin/code", X_OK) == 0 && access("/bin/files", X_OK) == 0, "Code editor and Files are installed");
    check(ui_shortcut_key("Ctrl+S") == 19 && ui_shortcut_key("F5") == GFX_KEY_F5 && ui_shortcut_key("Del") == GFX_KEY_DELETE,
          "rozui: menu shortcuts (Ctrl+S, F5, Del)");
    {   /* ধাপ ৪২ae: আসল clipboard — আগের লেখা ফিরিয়ে দেওয়া; `runas systest` হলে ROZ_RAISED_FOR ফাইলটা ইউজারেরই রাখে */
        int on = 0;
        char *old = ui_clip_get(&on);
        c = NULL;
        if (ui_clip_set("rozui-clip", 10) == 0) c = ui_clip_get(&n);
        check(c && n == 10 && !memcmp(c, "rozui-clip", 10), "rozui: clipboard round trip (/tmp/.clipboard)");
        free(c);
        if (old) ui_clip_set(old, on);
        else unlink("/tmp/.clipboard");
        free(old);
    }
    check(access("/usr/share/icons/README.txt", R_OK) == 0 && ui_icon_image("no-such-icon", 32) == NULL,
          "icons folder exists; a missing icon falls back to the drawn symbol");
    f = fopen("/tmp/st-ui.c", "w");
    if (f) {
        fputs("#include <rozui.h>\nint main(void){ui_ctx u; if(gfx_init_window(\"t\",200,100)<0)return 1;\n"
              "ui_init(&u); while(ui_run(&u)){ if(ui_do_button(&u,10,10,80,28,\"OK\")) ui_quit(&u);\n"
              "if(ui_msgbox(\"t\",\"x\",UI_MB_OK)) ui_quit(&u);} gfx_quit(); return 0;}\n", f);
        fclose(f);
    }
    if (access("/bin/tcc", X_OK) == 0) {
        static char *const argv[] = { "tcc", "-o", "/tmp/st-ui", "/tmp/st-ui.c", "-lrozui", "-lrozgfx", NULL };
        check(run("/bin/tcc", argv, &st) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0 && access("/tmp/st-ui", X_OK) == 0,
              "tcc compiles a rozui program (buttons + message box)");
    } else {
        check(1, "tcc not installed - rozui compile test skipped");
    }
    unlink("/tmp/st-ui.c");
    unlink("/tmp/st-ui");
}

/* ধাপ ১৫ক: rename, কার্নেল মডিউল, mount/umount, NVMe */
static int read_all(const char *path, char *buf, int size)
{
    int fd = open(path, O_RDONLY), n = -1;
    if (fd >= 0) { n = (int)read(fd, buf, (size_t)size - 1); close(fd); }
    if (n >= 0) buf[n] = '\0';
    return n;
}

static void test_phase15a(void)
{
    char buf[512];
    struct stat st;
    FILE *f;
    long n;
    char *img;

    mkdir("/home/.st15", 0755);
    mkdir("/home/.st15/d", 0755);
    f = fopen("/home/.st15/d/a.txt", "w");
    if (f) { fputs("rename-me", f); fclose(f); }
    check(rename("/home/.st15/d/a.txt", "/home/.st15/d/b.txt") == 0 && read_all("/home/.st15/d/b.txt", buf, sizeof(buf)) == 9 &&
          access("/home/.st15/d/a.txt", F_OK) != 0, "rename: a file on ext2 (instant, same data)");
    check(rename("/home/.st15/d", "/home/.st15/e") == 0 && read_all("/home/.st15/e/b.txt", buf, sizeof(buf)) == 9 &&
          stat("/home/.st15/e/..", &st) == 0, "rename: a folder with its files (ext2)");
    check(rename("/home/.st15/e", "/home/.st15/e/inside") < 0 && errno == EINVAL, "rename: a folder into itself is refused");
    f = fopen("/tmp/.st15", "w");
    if (f) { fputs("x", f); fclose(f); }
    check(rename("/tmp/.st15", "/tmp/.st15b") == 0 && access("/tmp/.st15b", F_OK) == 0, "rename: tmpfs");
    check(rename("/tmp/.st15b", "/home/.st15/t") < 0 && errno == EXDEV, "rename across file systems gives EXDEV (mv copies)");
    unlink("/tmp/.st15b");
    unlink("/home/.st15/e/b.txt");
    rmdir("/home/.st15/e");
    rmdir("/home/.st15");

    img = NULL;
    n = 0;
    f = fopen("/lib/modules/hello.ko", "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fseek(f, 0, SEEK_SET);
        img = (char *)malloc((size_t)n);
        if (img && fread(img, 1, (size_t)n, f) != (size_t)n) { free(img); img = NULL; }
        fclose(f);
    }
    check(img && rozos_init_module(img, (unsigned long)n, "hello") == 0 && read_all("/dev/hello", buf, sizeof(buf)) > 0 &&
          strstr(buf, "kernel module") != NULL, "insmod hello.ko: the module runs and makes /dev/hello");
    check(rozos_module_list(buf, sizeof(buf), 0) > 0 && strstr(buf, "hello") != NULL, "lsmod lists the module");
    check(rozos_delete_module("hello") == 0 && access("/dev/hello", F_OK) != 0 && rozos_delete_module("hello") < 0,
          "rmmod: the module and /dev/hello are gone");
    free(img);
    {                                            /* ধাপ ৪১ব: PCI ড্রাইভারের টেবিল, মডিউল থেকেও */
        static char pci[16384];
        int in = 0, out = 0;
        img = NULL;
        f = fopen("/lib/modules/pcidemo.ko", "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            n = ftell(f);
            fseek(f, 0, SEEK_SET);
            img = (char *)malloc((size_t)n);
            if (img && fread(img, 1, (size_t)n, f) != (size_t)n) { free(img); img = NULL; }
            fclose(f);
        }
        check(rozos_kcmd("lspci", pci, sizeof(pci)) > 0 && strstr(pci, "[driver ") != NULL &&
              !strstr(pci, "[driver pcidemo]"), "lspci names the driver of each PCI device");
        if (img && rozos_init_module(img, (unsigned long)n, "pcidemo") == 0) {
            in = rozos_kcmd("lspci", pci, sizeof(pci)) > 0 && strstr(pci, "[driver pcidemo]") != NULL;
            out = rozos_delete_module("pcidemo") == 0 && rozos_kcmd("lspci", pci, sizeof(pci)) > 0 &&
                  !strstr(pci, "pcidemo");
        }
        check(in && out, "insmod pcidemo.ko: a module registers a PCI driver, rmmod releases the device");
        free(img);
    }
    {
        static char syms[65536];
        check(rozos_module_list(syms, sizeof(syms), 1) > 0 && strstr(syms, "kprintf\n") != NULL,
              "the kernel exports symbols for modules (kprintf ...)");
    }
    check(rozos_mounts(buf, sizeof(buf)) > 0 && strstr(buf, " / ext2") != NULL && umount("/") < 0 && errno == EBUSY &&
          umount("/no/such") < 0, "mount list; umount of / is refused");
    if (access("/dev/nvmea", F_OK) == 0) {
        int whole;
        mkdir("/mnt/.st15", 0755);
        whole = mount("/dev/nvmea", "/mnt/.st15", "auto", 0, NULL) == 0 && stat("/mnt/.st15", &st) == 0 &&
                umount("/mnt/.st15") == 0;
        rmdir("/mnt/.st15");
        if (whole) {
            check(1, "NVMe: /dev/nvmea mounts and unmounts");
        } else {
            /* ধাপ ২৫ক: আসল পিসিতে ফাইল সিস্টেম partition-এ (nvmea1 …), আর সেগুলো আগেই
             * automount হয়ে /mnt-এ — তখন পুরো ডিস্ক mount হয় না, সেটা ভুল নয় */
            check(access("/dev/nvmea1", F_OK) == 0 ||
                  (rozos_mounts(buf, sizeof(buf)) > 0 && strstr(buf, "nvmea") != NULL),
                  "NVMe: /dev/nvmea found with its partitions (real PC)");
        }
    } else {
        check(1, "no NVMe disk attached (make run NVME=1) - skipped");
    }
}

/* ধাপ ২৫ক: /mnt/usb-এ লেখা পরীক্ষা চলবে না যদি — (ক) এটা rozOS-এর নিজের পেন ড্রাইভ
 * (ISO-র ভেতরের ছোট EFI/FAT ভাগ, জায়গা নেই, আর সেখানে লেখা ঝুঁকির): "/"-এর একই ডিস্ক,
 * অথবা (খ) ফাইল সিস্টেম শুধু-পড়া (ntfs)। mount তালিকার লাইন: "src path fs kind label" */
static void disk_of(char *s)
{
    size_t n = strlen(s);
    while (n > 0 && s[n - 1] >= '0' && s[n - 1] <= '9') s[--n] = '\0';   /* sdb2 → sdb */
}
static int usb_is_readonly(void)
{
    static char m[4096];
    char root_disk[64] = "", usb_disk[64] = "", usb_fs[32] = "", *line;
    if (rozos_mounts(m, sizeof(m)) <= 0) return 0;
    for (line = strtok(m, "\n"); line; line = strtok(NULL, "\n")) {
        char src[64], path[128], fs[32];
        if (sscanf(line, "%63s %127s %31s", src, path, fs) != 3) continue;
        if (!strcmp(path, "/")) { snprintf(root_disk, sizeof(root_disk), "%s", src); disk_of(root_disk); }
        if (!strcmp(path, "/mnt/usb")) {
            snprintf(usb_disk, sizeof(usb_disk), "%s", src); disk_of(usb_disk);
            snprintf(usb_fs, sizeof(usb_fs), "%s", fs);
        }
    }
    if (!usb_disk[0]) return 0;
    if (access("/mnt/usb/EFI/BOOT/BOOTX64.EFI", F_OK) == 0 || access("/mnt/usb/limine.conf", F_OK) == 0)
        return 1;                                /* বুটের ফাইল — rozOS-এর নিজের পেন ড্রাইভ (live মোডেও) */
    return !strcmp(usb_fs, "ntfs") || (root_disk[0] && !strncmp(root_disk, "sd", 2) && !strcmp(root_disk, usb_disk));
}

/* ধাপ ১৫খ: USB পেন ড্রাইভ (make run USB=1 হলে) */
static void test_phase15b(void)
{
    char buf[1024];
    long n = rozos_usb_list(buf, sizeof(buf));
    check(n >= 0, "lsusb: the USB device list can be read");
    if (n > 0 && strstr(buf, " storage ") && access("/mnt/usb", F_OK) == 0 && usb_is_readonly()) {
        /* ধাপ ২৫ক: আসল পিসিতে /mnt/usb = rozOS-এর নিজের পেন ড্রাইভের EFI ভাগ — লেখা নয়, পড়া পরীক্ষা */
        DIR *dir = opendir("/mnt/usb");
        check(dir != NULL && readdir(dir) != NULL, "USB pen drive: /mnt/usb (the rozOS stick itself) can be read");
        if (dir) closedir(dir);
    } else if (n > 0 && strstr(buf, " storage ") && access("/mnt/usb", F_OK) == 0) {
        FILE *f = fopen("/mnt/usb/.systest", "w");
        int ok = 0;
        if (f) { fputs("usb-ok", f); fclose(f); }
        ok = read_all("/mnt/usb/.systest", buf, sizeof(buf)) == 6 && !strcmp(buf, "usb-ok");
        unlink("/mnt/usb/.systest");
        check(ok, "USB pen drive: write and read a file on /mnt/usb");
    } else {
        check(1, "no USB pen drive (make run USB=1) - skipped");
    }
}

/* ধাপ ১৬ক: libc সামঞ্জস্য */
static int cmp_int16(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

static int re_match(const char *pat, const char *str, int flags, int *so, int *eo)
{
    regex_t r;
    regmatch_t m[2];
    int e = regcomp(&r, pat, flags);
    if (e) return -1;
    e = regexec(&r, str, 2, m, 0);
    if (!e) { *so = (int)m[0].rm_so; *eo = (int)m[0].rm_eo; }
    regfree(&r);
    return e;
}

static void test_phase16a(void)
{
    char buf[256], *p;
    int fds[2], i, so = -1, eo = -1;

    /* ---- কার্নেলের নতুন syscall ---- */
    {
        int fd = open("/tmp/p16.txt", O_RDWR | O_CREAT | O_TRUNC, 0644);
        struct iovec iov[2];
        char a[4], b[8];
        check(fd >= 0, "phase16a: create /tmp/p16.txt");
        iov[0].iov_base = (void *)"abc"; iov[0].iov_len = 3;
        iov[1].iov_base = (void *)"defgh"; iov[1].iov_len = 5;
        check(writev(fd, iov, 2) == 8, "writev: two buffers, 8 bytes");
        check(pread(fd, buf, 3, 2) == 3 && !memcmp(buf, "cde", 3) && lseek(fd, 0, SEEK_CUR) == 8,
              "pread: reads at offset 2, file offset unchanged");
        check(pwrite(fd, "XY", 2, 0) == 2 && lseek(fd, 0, SEEK_CUR) == 8, "pwrite: writes at offset 0");
        lseek(fd, 0, SEEK_SET);
        iov[0].iov_base = a; iov[0].iov_len = 3;
        iov[1].iov_base = b; iov[1].iov_len = 5;
        check(readv(fd, iov, 2) == 8 && !memcmp(a, "XYc", 3) && !memcmp(b, "defgh", 5),
              "readv: fills two buffers");
        check(fsync(fd) == 0 && fdatasync(fd) == 0, "fsync/fdatasync");
        {
            int d = fcntl(fd, F_DUPFD, 20);
            struct flock fl;
            memset(&fl, 0, sizeof(fl));
            fl.l_type = F_WRLCK;
            check(d >= 20, "fcntl F_DUPFD: new fd >= 20");
            check((fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDWR, "fcntl F_GETFL: O_RDWR");
            check(fcntl(fd, F_SETLK, &fl) == 0 && fcntl(fd, F_GETLK, &fl) == 0 && fl.l_type == F_UNLCK,
                  "fcntl record locks (always granted)");
            if (d >= 0) close(d);
        }
        close(fd);
        unlink("/tmp/p16.txt");
    }
    if (pipe(fds) == 0) {
        fd_set rd;
        struct timeval tv;
        FD_ZERO(&rd); FD_SET(fds[0], &rd);
        tv.tv_sec = 0; tv.tv_usec = 50000;
        check(select(fds[0] + 1, &rd, NULL, NULL, &tv) == 0, "select: empty pipe times out");
        write(fds[1], "z", 1);
        FD_ZERO(&rd); FD_SET(fds[0], &rd);
        tv.tv_sec = 1; tv.tv_usec = 0;
        check(select(fds[0] + 1, &rd, NULL, NULL, &tv) == 1 && FD_ISSET(fds[0], &rd), "select: readable pipe");
        close(fds[0]);
        close(fds[1]);
    }

    /* ---- printf / scanf ---- */
    snprintf(buf, sizeof(buf), "%.20f|%.3e|%g|%a|%.0f|%.0f", 0.1, 123456.0, 1e-5, 1.0, 2.5, 3.5);
    check(!strcmp(buf, "0.10000000000000000555|1.235e+05|1e-05|0x1p+0|2|4"), "printf: exact %f %e %g %a, round-half-even");
    snprintf(buf, sizeof(buf), "%.17g %Lg %.3Lf", 0.1 + 0.2, 1e4000L, 2.0L / 3);
    check(!strcmp(buf, "0.30000000000000004 1e+4000 0.667"), "printf: %.17g and long double");
    snprintf(buf, sizeof(buf), "%2$s-%1$d %3$ls", 7, "x", L"\x9ac\x9be\x982\x9b2\x9be");
    check(!strcmp(buf, "x-7 \xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\x82\xe0\xa6\xb2\xe0\xa6\xbe"),
          "printf: positional args and %ls (UTF-8)");
    {
        long double ld = 0;
        char *ms = NULL;
        double h = 0;
        int n = sscanf("2.5 word 0x1p4", "%Lf %ms %lf", &ld, &ms, &h);
        check(n == 3 && ld == 2.5L && ms && !strcmp(ms, "word") && h == 16.0, "scanf: %Lf, %ms, hex float");
        free(ms);
    }
    p = NULL;
    check(asprintf(&p, "%05.1f", 3.14159) == 5 && p && !strcmp(p, "003.1"), "asprintf");
    free(p);

    /* ---- memstream / tmpfile / mkstemp ---- */
    {
        char *mb = NULL;
        size_t ms = 0;
        FILE *f = open_memstream(&mb, &ms);
        char mbuf[32] = "12 34";
        int x = 0, y = 0;
        fprintf(f, "n=%d", 42);
        fclose(f);
        check(mb && !strcmp(mb, "n=42") && ms == 4, "open_memstream");
        free(mb);
        f = fmemopen(mbuf, sizeof(mbuf), "r");
        check(f && fscanf(f, "%d %d", &x, &y) == 2 && x == 12 && y == 34, "fmemopen + fscanf");
        if (f) fclose(f);
        f = tmpfile();
        check(f && fputs("tmp", f) >= 0 && fseek(f, 0, SEEK_SET) == 0 && fgets(buf, 8, f) && !strcmp(buf, "tmp"),
              "tmpfile");
        if (f) fclose(f);
        strcpy(buf, "/tmp/stXXXXXX");
        i = mkstemp(buf);
        check(i >= 0 && strncmp(buf + 8, "XXXXXX", 6) != 0, "mkstemp");
        if (i >= 0) { close(i); unlink(buf); }
    }

    /* ---- সময় অঞ্চল ---- */
    {
        time_t t = 1700000000;
        struct tm tm;
        setenv("TZ", "Asia/Dhaka", 1);
        tzset();
        localtime_r(&t, &tm);
        strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M %z %A", &tm);
        check(!strcmp(buf, "2023-11-15 04:13 +0600 Wednesday"), "TZ=Asia/Dhaka: localtime + strftime");
        setenv("TZ", "EST5EDT,M3.2.0,M11.1.0", 1);
        tzset();
        t = 1690000000;
        localtime_r(&t, &tm);
        check(tm.tm_isdst == 1 && tm.tm_hour == 0 && tm.tm_gmtoff == -4 * 3600, "TZ with DST rule (New York, July)");
        memset(&tm, 0, sizeof(tm));
        check(strptime("2024-02-29 13:45:10", "%Y-%m-%d %H:%M:%S", &tm) != NULL && tm.tm_mday == 29 &&
              tm.tm_mon == 1, "strptime");
        unsetenv("TZ");
        setenv("TZ", "UTC0", 1);
        tzset();
        check(timegm(&tm) == 1709214310, "timegm");
        unsetenv("TZ");
        tzset();
    }

    /* ---- wide / UTF-8 / locale ---- */
    {
        wchar_t w[8];
        size_t n = mbstowcs(w, "a\xe0\xa6\xac\xf0\x9f\x98\x80", 8);
        check(n == 3 && w[1] == 0x9ac && w[2] == 0x1f600, "mbstowcs: UTF-8 to code points");
        check(wcwidth(0x9ac) == 1 && wcwidth(0x9cd) == 0 && wcwidth(0x4e00) == 2, "wcwidth: Bengali, hasanta, CJK");
        check(towupper(0xe9) == 0xc9 && iswalpha(0x9ac) && !iswalpha(0x9e6), "wctype: towupper, iswalpha");
        check(setlocale(LC_ALL, "") != NULL && setlocale(LC_ALL, "bn_BD.UTF-8") != NULL &&
              !strcmp(localeconv()->decimal_point, "."), "setlocale + localeconv");
        {
            iconv_t cd = iconv_open("UTF-16LE", "UTF-8");
            char in[] = "a\xe0\xa6\xac", out[16], *ip = in, *op = out;
            size_t il = strlen(in), ol = sizeof(out);
            check(cd != (iconv_t)-1 && iconv(cd, &ip, &il, &op, &ol) == 0 && sizeof(out) - ol == 4 &&
                  (unsigned char)out[2] == 0xac && (unsigned char)out[3] == 0x09, "iconv UTF-8 -> UTF-16LE");
            if (cd != (iconv_t)-1) iconv_close(cd);
        }
    }

    /* ---- regex ---- */
    check(re_match("(foo|foobar)baz", "xfoobarbaz", REG_EXTENDED, &so, &eo) == 0 && so == 1 && eo == 10,
          "regex ERE: alternation, leftmost-longest");
    check(re_match("\\(ab\\)*c", "zababc", 0, &so, &eo) == 0 && so == 1 && eo == 6, "regex BRE: groups and *");
    check(re_match("^[[:digit:]]{3}-[0-9]+$", "123-45", REG_EXTENDED, &so, &eo) == 0, "regex: classes and bounds");
    check(re_match("([a-z]+)\\1", "abcabc", REG_EXTENDED, &so, &eo) == 0 && eo == 6, "regex: backreference");
    check(re_match("HELLO", "say hello", REG_ICASE, &so, &eo) == 0 && so == 4, "regex: REG_ICASE");
    {
        regex_t r;
        check(regcomp(&r, "(", REG_EXTENDED) == REG_EPAREN && regerror(REG_EPAREN, NULL, buf, sizeof(buf)) > 1,
              "regex: syntax error reported");
    }

    /* ---- getopt_long ---- */
    {
        char *av[] = { "prog", "-a", "file", "--name=bob", "--verb", "-c", "3", NULL };
        static const struct option lo[] = { { "name", required_argument, 0, 'n' },
                                            { "verbose", no_argument, 0, 'v' }, { 0, 0, 0, 0 } };
        int c, got = 0;
        optind = 0;
        while ((c = getopt_long(7, av, "ac:", lo, NULL)) != -1) {
            if (c == 'a') got |= 1;
            if (c == 'n' && optarg && !strcmp(optarg, "bob")) got |= 2;
            if (c == 'v') got |= 4;
            if (c == 'c' && optarg && !strcmp(optarg, "3")) got |= 8;
        }
        check(got == 15 && optind == 6 && !strcmp(av[6], "file"), "getopt_long: long options, abbreviation, permute");
        optind = 1;
    }

    /* ---- qsort / search / misc ---- */
    {
        static int arr[2000];
        void *root = NULL;
        for (i = 0; i < 2000; i++) arr[i] = (i * 7919) % 2000;
        qsort(arr, 2000, sizeof(int), cmp_int16);
        for (i = 1; i < 2000 && arr[i - 1] <= arr[i]; i++) {}
        check(i == 2000, "qsort (introsort): 2000 elements sorted");
        tsearch("two", &root, (int (*)(const void *, const void *))strcmp);
        tsearch("one", &root, (int (*)(const void *, const void *))strcmp);
        check(tfind("two", &root, (int (*)(const void *, const void *))strcmp) != NULL, "tsearch/tfind");
        check(strverscmp("file9", "file10") < 0 && strlcpy(buf, "abcdef", 4) == 6 && !strcmp(buf, "abc") &&
              memmem("hello", 5, "ll", 2) != NULL, "strverscmp, strlcpy, memmem");
    }

    /* ---- libm ---- */
    check(fabs(expm1(1e-10) / 1.00000000005e-10 - 1) < 1e-15 && fabs(log1p(1e-10) / 0.99999999995e-10 - 1) < 1e-15,
          "libm: expm1/log1p accurate near 0");
    check(cbrt(-27.0) == -3.0 && fma(2, 3, 4) == 10 && hypot(3, 4) == 5, "libm: cbrt, fma, hypot");
    check(fabs(erf(0.5) - 0.5204998778130465) < 1e-15 && fabs(tgamma(5.0) - 24.0) < 1e-12 &&
          fabs(lgamma(100.0) - 359.13420536957540) < 1e-10, "libm: erf, tgamma, lgamma");
    check(isinf(pow(0.0, -1.0)) && pow(-8.0, 3.0) == -512.0 && isnan(pow(-8.0, 0.5)) && pow(1.0, NAN) == 1.0,
          "libm: pow special cases (C99)");
    check(fpclassify(0.0) == FP_ZERO && isnormal(1.0) && !isnormal(4.9e-324) && signbit(-0.0),
          "libm: fpclassify, isnormal, signbit");
    check(fegetround() == FE_TONEAREST && fesetround(FE_UPWARD) == 0 && fegetround() == FE_UPWARD &&
          fesetround(FE_TONEAREST) == 0, "fenv: rounding mode");
    check(rint(2.5) == 2.0 && lround(2.5) == 3 && nextafter(1.0, 2.0) > 1.0, "libm: rint, lround, nextafter");

    /* ---- pwd / syslog / dlfcn / sysconf / setjmp ---- */
    {
        struct passwd *pw = getpwuid(0);
        struct group *gr = getgrgid(0);
        check(pw && !strcmp(pw->pw_name, "root") && gr && !strcmp(gr->gr_name, "root"), "getpwuid/getgrgid: root");
        openlog("systest", LOG_PID, LOG_USER);
        syslog(LOG_INFO, "phase16a %d", 42);
        closelog();
        check(access("/var/log/messages", F_OK) == 0 || access("/tmp/messages", F_OK) == 0, "syslog writes a log file");
        check(dlopen("libfoo.so", RTLD_NOW) == NULL && dlerror() != NULL, "dlopen: clear failure message");
        check(sysconf(_SC_PAGESIZE) == 4096 && getpagesize() == 4096, "sysconf(_SC_PAGESIZE)");
    }
    {
        static sigjmp_buf jb;
        volatile int k = 0;
        if (sigsetjmp(jb, 1) == 0) { k = 1; siglongjmp(jb, 5); }
        check(k == 1, "sigsetjmp/siglongjmp");
    }
    {
        void *a = NULL;
        check(posix_memalign(&a, 4096, 100) == 0 && ((uintptr_t)a & 4095) == 0, "posix_memalign 4096");
        free(a);
        a = aligned_alloc(64, 1000);
        a = realloc(a, 5000);
        check(a != NULL, "aligned_alloc + realloc");
        free(a);
    }
}

/* ধাপ ১৬খ-১: signal handler (systest-এ আর host-এ একই কোড) */
static volatile sig_atomic_t g_cnt, g_sig, g_code, g_pid, g_status;
static volatile void *g_addr;
static volatile long g_ticks;
static sigjmp_buf g_jb;
static volatile uintptr_t g_seen;

static void h_count(int s) { g_cnt++; g_sig = s; }
static void h_info(int s, siginfo_t *si, void *uc)
{
    (void)uc;
    g_sig = s; g_code = si->si_code; g_pid = si->si_pid; g_status = si->si_status; g_addr = si->si_addr;
    g_cnt++;
}
static void h_tick(int s)
{
    volatile double x = 1.0;
    int i;
    (void)s;
    for (i = 0; i < 50; i++) x = x * 1.5 + 0.25;       /* FPU আর রেজিস্টার ঘাঁটা */
    g_ticks++;
}
static void h_jump(int s) { g_sig = s; siglongjmp(g_jb, 1); }
static void h_jump_info(int s, siginfo_t *si, void *uc) { (void)uc; g_sig = s; g_addr = si->si_addr; siglongjmp(g_jb, 1); }
static void h_alt(int s) { volatile char here = 0; (void)s; g_seen = (uintptr_t)&here; }
static void h_exit7(int s) { (void)s; _exit(7); }

static int set_sa(int sig, void (*fn)(int), int flags)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = fn;
    sa.sa_flags = flags;
    sigemptyset(&sa.sa_mask);
    return sigaction(sig, &sa, NULL);
}

static int set_sa_info(int sig, void (*fn)(int, siginfo_t *, void *), int flags)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = fn;
    sa.sa_flags = flags | SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    return sigaction(sig, &sa, NULL);
}

static void timer_ms(long first, long every)
{
    struct itimerval it;
    memset(&it, 0, sizeof(it));
    it.it_value.tv_sec = first / 1000; it.it_value.tv_usec = (first % 1000) * 1000;
    it.it_interval.tv_sec = every / 1000; it.it_interval.tv_usec = (every % 1000) * 1000;
    setitimer(ITIMER_REAL, &it, NULL);
}

static void test_phase16b1(void)
{
    sigset_t s, old;
    int fds[2], st, pid;
    char c;

    /* ১. সাধারণ handler */
    g_cnt = 0;
    check(set_sa(SIGUSR1, h_count, 0) == 0 && raise(SIGUSR1) == 0 && g_cnt == 1 && g_sig == SIGUSR1,
          "signal handler runs (raise SIGUSR1)");
    /* ২. SA_SIGINFO */
    g_cnt = 0; g_pid = 0;
    set_sa_info(SIGUSR2, h_info, 0);
    kill(getpid(), SIGUSR2);
    check(g_cnt == 1 && g_sig == SIGUSR2 && g_pid == getpid() && g_code == SI_USER,
          "SA_SIGINFO: si_signo, si_pid, si_code");
    /* ৩. mask আর sigpending */
    g_cnt = 0;
    sigemptyset(&s); sigaddset(&s, SIGUSR1);
    sigprocmask(SIG_BLOCK, &s, &old);
    raise(SIGUSR1);
    {
        sigset_t pend;
        int blocked_ok = g_cnt == 0 && sigpending(&pend) == 0 && sigismember(&pend, SIGUSR1) == 1;
        sigprocmask(SIG_SETMASK, &old, NULL);
        check(blocked_ok && g_cnt == 1, "sigprocmask blocks, sigpending, delivery on unblock");
    }
    /* ৪. sigsuspend + setitimer */
    g_cnt = 0;
    set_sa(SIGALRM, h_count, 0);
    sigemptyset(&s); sigaddset(&s, SIGALRM);
    sigprocmask(SIG_BLOCK, &s, &old);
    timer_ms(50, 0);
    {
        sigset_t empty, now;
        int r;
        sigemptyset(&empty);
        r = sigsuspend(&empty);
        sigprocmask(SIG_BLOCK, NULL, &now);
        check(r == -1 && errno == EINTR && g_cnt == 1 && sigismember(&now, SIGALRM) == 1,
              "sigsuspend + setitimer: wakes, mask restored");
    }
    sigprocmask(SIG_SETMASK, &old, NULL);
    /* ৫. রেজিস্টার আর FPU অক্ষত (ঘনঘন SIGALRM-এর মাঝে হিসাব) */
    {
        volatile double sum = 0;
        long i, n = 3000000, isum = 0;
        g_ticks = 0;
        set_sa(SIGALRM, h_tick, SA_RESTART);
        timer_ms(2, 2);
        long isum2 = 0;
        for (i = 0; i < n; i++) { sum += (double)i * 0.5; isum += i ^ 3; }
        timer_ms(0, 0);
        for (i = 0; i < n; i++) isum2 += i ^ 3;              /* signal ছাড়া একই হিসাব */
        check(sum == 0.5 * (double)n * (double)(n - 1) / 2.0 && isum == isum2 && g_ticks > 0,
              "registers and FPU survive many signals (sigreturn)");
    }
    /* ৬. EINTR (SA_RESTART ছাড়া) */
    if (pipe(fds) == 0) {
        ssize_t r;
        g_cnt = 0;
        set_sa(SIGALRM, h_count, 0);
        timer_ms(80, 0);
        r = read(fds[0], &c, 1);
        check(r == -1 && errno == EINTR && g_cnt == 1, "read interrupted: EINTR without SA_RESTART");
        /* ৭. SA_RESTART: read আবার চলে, পরে আসা বাইট পায় */
        set_sa(SIGALRM, h_count, SA_RESTART);
        g_cnt = 0;
        fflush(stdout);
        pid = fork();
        if (pid == 0) {
            usleep(300000);
            write(fds[1], "x", 1);
            _exit(0);
        }
        timer_ms(80, 0);
        r = read(fds[0], &c, 1);
        check(r == 1 && c == 'x' && g_cnt == 1, "SA_RESTART: read restarts after the handler");
        waitpid(pid, &st, 0);
        close(fds[0]);
        close(fds[1]);
    }
    /* ৮. SIGCHLD */
    {
        sigset_t empty;
        g_cnt = 0; g_pid = 0; g_status = -1;
        set_sa_info(SIGCHLD, h_info, SA_RESTART);
        sigemptyset(&s); sigaddset(&s, SIGCHLD);
        sigprocmask(SIG_BLOCK, &s, &old);
        fflush(stdout);
        pid = fork();
        if (pid == 0) _exit(3);
        sigemptyset(&empty);
        while (!g_cnt) sigsuspend(&empty);
        sigprocmask(SIG_SETMASK, &old, NULL);
        check(g_sig == SIGCHLD && g_pid == pid && g_status == 3 && g_code == CLD_EXITED &&
              waitpid(pid, &st, 0) == pid && WEXITSTATUS(st) == 3, "SIGCHLD with si_pid and si_status");
        set_sa(SIGCHLD, SIG_DFL, 0);
    }
    /* ৯. SIGSEGV ধরা, siglongjmp, mask ফেরা */
    g_sig = 0; g_addr = (void *)1;
    set_sa_info(SIGSEGV, h_jump_info, 0);
    if (sigsetjmp(g_jb, 1) == 0) {
        volatile int *bad = (volatile int *)0;
        *bad = 1;
        check(0, "SIGSEGV handler (not reached)");
    } else {
        sigset_t now;
        sigprocmask(SIG_BLOCK, NULL, &now);
        check(g_sig == SIGSEGV && g_addr == (void *)0 && !sigismember(&now, SIGSEGV),
              "SIGSEGV handler + siglongjmp (si_addr, mask restored)");
    }
    set_sa(SIGSEGV, SIG_DFL, 0);
    /* ১০. SIGFPE */
    g_sig = 0;
    set_sa(SIGFPE, h_jump, 0);
    if (sigsetjmp(g_jb, 1) == 0) {
        volatile int z = 0, v = 5;
        v = v / z;
        check(0, "SIGFPE handler (not reached)");
    } else {
        check(g_sig == SIGFPE, "SIGFPE (divide by zero) handler");
    }
    set_sa(SIGFPE, SIG_DFL, 0);
    /* ১১. sigaltstack */
    {
        static char alt[16384];
        stack_t ss;
        ss.ss_sp = alt; ss.ss_size = sizeof(alt); ss.ss_flags = 0;
        g_seen = 0;
        sigaltstack(&ss, NULL);
        set_sa(SIGUSR1, h_alt, SA_ONSTACK);
        raise(SIGUSR1);
        check(g_seen >= (uintptr_t)alt && g_seen < (uintptr_t)alt + sizeof(alt), "SA_ONSTACK: handler runs on sigaltstack");
        ss.ss_flags = SS_DISABLE;
        sigaltstack(&ss, NULL);
    }
    /* ১২. SA_RESETHAND */
    {
        struct sigaction q;
        g_cnt = 0;
        set_sa(SIGUSR1, h_count, SA_RESETHAND);
        raise(SIGUSR1);
        sigaction(SIGUSR1, NULL, &q);
        check(g_cnt == 1 && q.sa_handler == SIG_DFL, "SA_RESETHAND: back to SIG_DFL");
    }
    /* ১৩. nanosleep: EINTR আর বাকি সময় */
    {
        struct timespec req, rem;
        int r;
        req.tv_sec = 1; req.tv_nsec = 0;
        rem.tv_sec = rem.tv_nsec = 0;
        set_sa(SIGALRM, h_count, 0);
        timer_ms(60, 0);
        r = nanosleep(&req, &rem);
        check(r == -1 && errno == EINTR && rem.tv_sec == 0 && rem.tv_nsec > 500000000L,
              "nanosleep: EINTR and the time left");
    }
    /* ১৪. sigwait */
    {
        int got = 0;
        sigemptyset(&s); sigaddset(&s, SIGUSR2);
        sigprocmask(SIG_BLOCK, &s, &old);
        raise(SIGUSR2);
        check(sigwait(&s, &got) == 0 && got == SIGUSR2, "sigwait takes a blocked signal");
        sigprocmask(SIG_SETMASK, &old, NULL);
    }
    /* ১৫. অন্য প্রসেসের handler, ১৬. ডিফল্টে এখনো শেষ */
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        set_sa(SIGTERM, h_exit7, 0);
        for (;;) pause();
    }
    usleep(100000);
    kill(pid, SIGTERM);
    check(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 7, "kill: the child's own handler runs");
    pid = fork();
    if (pid == 0) {
        raise(SIGTERM);
        _exit(0);
    }
    check(waitpid(pid, &st, 0) == pid && WIFSIGNALED(st) && WTERMSIG(st) == SIGTERM, "default action still terminates");
    /* ১৭. alarm-এর বাকি সময় */
    set_sa(SIGALRM, h_count, 0);
    alarm(10);
    check(alarm(0) >= 9, "alarm returns the seconds left");
    set_sa(SIGALRM, SIG_DFL, 0);
    set_sa(SIGUSR1, SIG_DFL, 0);
    set_sa(SIGUSR2, SIG_DFL, 0);
}

/* ধাপ ১৬খ-১: SIGWINCH (pty-র মাপ বদল) আর Lua/zlib */
static void test_phase16b1_more(void)
{
    int mfd, sfd;
    char buf[256];
    if (openpty(&mfd, &sfd, NULL, NULL, NULL) == 0) {
        pid_t pg = getpgrp();
        unsigned short ws[4] = { 33, 101, 0, 0 };
        g_cnt = 0;
        set_sa(SIGWINCH, h_count, SA_RESTART);
        ioctl(sfd, TIOCSPGRP, &pg);
        ioctl(mfd, TIOCSWINSZ, ws);
        check(g_cnt == 1 && g_sig == SIGWINCH, "SIGWINCH when the pty size changes");
        set_sa(SIGWINCH, SIG_DFL, 0);
        pg = 0;
        ioctl(sfd, TIOCSPGRP, &pg);              /* নইলে বন্ধ করার সময় আমাদের গ্রুপ SIGHUP পায় */
        close(mfd);
        close(sfd);
    } else {
        check(0, "openpty for the SIGWINCH test");
    }
    if (access("/bin/lua", X_OK) == 0) {
        FILE *f = popen("/bin/lua -e \"print(string.format('%d %.3f', 2^10, math.pi))\"", "r");
        buf[0] = '\0';
        if (f) { if (!fgets(buf, sizeof(buf), f)) buf[0] = '\0'; pclose(f); }
        check(!strncmp(buf, "1024 3.142", 10), "Lua: /bin/lua runs a script");
    } else {
        check(0, "Lua: /bin/lua is installed");
    }
    if (access("/bin/gzip", X_OK) == 0 && access("/bin/gunzip", X_OK) == 0) {
        FILE *f = fopen("/tmp/zt.txt", "w");
        int i, st, ok = 0;
        for (i = 0; f && i < 500; i++) fprintf(f, "rozOS zlib line %d\n", i);
        if (f) fclose(f);
        unlink("/tmp/zt.txt.gz");
        st = system("/bin/gzip /tmp/zt.txt");
        if (st == 0 && access("/tmp/zt.txt.gz", F_OK) == 0 && access("/tmp/zt.txt", F_OK) != 0) {
            struct stat sb;
            ok = stat("/tmp/zt.txt.gz", &sb) == 0 && sb.st_size > 20 && sb.st_size < 4000;
            st = system("/bin/gunzip /tmp/zt.txt.gz");
            f = fopen("/tmp/zt.txt", "r");
            if (ok && st == 0 && f) {
                int n = 0;
                while (fgets(buf, sizeof(buf), f)) n++;
                ok = n == 500 && !strcmp(buf, "rozOS zlib line 499\n");
            } else ok = 0;
            if (f) fclose(f);
        }
        unlink("/tmp/zt.txt");
        unlink("/tmp/zt.txt.gz");
        check(ok, "zlib: gzip and gunzip round trip");
    } else {
        check(0, "zlib: /bin/gzip and /bin/gunzip are installed");
    }
}

/* ধাপ ১৬খ-২: থ্রেড (systest-এ আর host-এ একই কোড) */
static pthread_mutex_t t_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t t_cv = PTHREAD_COND_INITIALIZER;
static long t_counter;
static int t_queue[64], t_qh, t_qt, t_done_flag;
static long t_consumed;
static pthread_key_t t_key;
static volatile int t_dtor_ran;
static pthread_once_t t_once = PTHREAD_ONCE_INIT;
static volatile int t_once_count;
static sem_t t_sem;
static pthread_barrier_t t_bar;
static volatile int t_bar_serial;

static void *th_add(void *arg)
{
    long i, n = (long)arg;
    for (i = 0; i < n; i++) {
        pthread_mutex_lock(&t_mx);
        t_counter++;
        pthread_mutex_unlock(&t_mx);
        if ((i & 255) == 0) sched_yield();
    }
    return (void *)(n * 2);
}

static void *th_errno(void *arg)
{
    errno = (int)(long)arg;
    usleep(20000);
    return (void *)(long)(errno == (int)(long)arg);
}

static void *th_consumer(void *arg)
{
    (void)arg;
    for (;;) {
        int v;
        pthread_mutex_lock(&t_mx);
        while (t_qh == t_qt && !t_done_flag) pthread_cond_wait(&t_cv, &t_mx);
        if (t_qh == t_qt && t_done_flag) { pthread_mutex_unlock(&t_mx); break; }
        v = t_queue[t_qh++ % 64];
        pthread_cond_broadcast(&t_cv);
        pthread_mutex_unlock(&t_mx);
        __sync_fetch_and_add(&t_consumed, v);
    }
    return NULL;
}

static void t_dtor(void *v) { if (v == (void *)0x1234) t_dtor_ran = 1; }
static void *th_tsd(void *arg) { (void)arg; pthread_setspecific(t_key, (void *)0x1234); return pthread_getspecific(t_key); }
static void t_once_fn(void) { t_once_count++; }
static void *th_once(void *arg) { (void)arg; pthread_once(&t_once, t_once_fn); return NULL; }
static void *th_sem(void *arg) { (void)arg; usleep(50000); sem_post(&t_sem); return NULL; }
static void *th_bar(void *arg) { (void)arg; if (pthread_barrier_wait(&t_bar) == PTHREAD_BARRIER_SERIAL_THREAD) t_bar_serial++; return NULL; }
static void *th_exit(void *arg) { (void)arg; pthread_exit((void *)77); return NULL; }
static void *th_tid(void *arg) { (void)arg; return (void *)(long)gettid(); }
static void *th_sigwait(void *arg)
{
    sigset_t ss;
    int sig = 0;
    sigemptyset(&ss);
    sigaddset(&ss, SIGUSR1);
    sigwait(&ss, &sig);
    *(int *)arg = sig;
    return NULL;
}
static void *th_sleep_forever(void *arg) { (void)arg; for (;;) sleep(10); return NULL; }
static volatile int t_det_ran;
static void *th_detached(void *arg) { (void)arg; t_det_ran = 1; return NULL; }
static void *th_fpu(void *arg)
{
    volatile double s = 0;
    long i, k = (long)arg;
    for (i = 1; i <= 200000; i++) s += (double)k / (double)i;
    return (void *)(long)(s * 1000);
}

static void test_phase16b2(void)
{
    pthread_t t[8];
    void *res;
    int i, ok;

    /* ১. তৈরি আর join, ফেরত মান */
    ok = pthread_create(&t[0], NULL, th_add, (void *)1000L) == 0 && pthread_join(t[0], &res) == 0 && res == (void *)2000L;
    check(ok && t_counter == 1000, "pthread_create + pthread_join (return value)");
    /* ২. ৮টা থ্রেড, mutex দিয়ে কাউন্টার */
    t_counter = 0;
    for (i = 0; i < 8; i++) pthread_create(&t[i], NULL, th_add, (void *)20000L);
    for (i = 0; i < 8; i++) pthread_join(t[i], NULL);
    check(t_counter == 160000, "8 threads x 20000 increments with a mutex = 160000");
    /* ৩. প্রতিটা থ্রেডের নিজের errno */
    pthread_create(&t[0], NULL, th_errno, (void *)11L);
    pthread_create(&t[1], NULL, th_errno, (void *)22L);
    errno = 5;
    {
        void *r0, *r1;
        pthread_join(t[0], &r0);
        pthread_join(t[1], &r1);
        check(r0 == (void *)1L && r1 == (void *)1L && errno == 5, "errno is per thread (TLS)");
    }
    /* ৪. producer/consumer (cond) */
    t_qh = t_qt = 0; t_done_flag = 0; t_consumed = 0;
    for (i = 0; i < 3; i++) pthread_create(&t[i], NULL, th_consumer, NULL);
    for (i = 1; i <= 1000; i++) {
        pthread_mutex_lock(&t_mx);
        while (t_qt - t_qh >= 64) pthread_cond_wait(&t_cv, &t_mx);
        t_queue[t_qt++ % 64] = i;
        pthread_cond_broadcast(&t_cv);
        pthread_mutex_unlock(&t_mx);
    }
    pthread_mutex_lock(&t_mx);
    t_done_flag = 1;
    pthread_cond_broadcast(&t_cv);
    pthread_mutex_unlock(&t_mx);
    for (i = 0; i < 3; i++) pthread_join(t[i], NULL);
    check(t_consumed == 500500, "producer/consumer with pthread_cond (sum 1..1000)");
    /* ৫. TSD destructor */
    pthread_key_create(&t_key, t_dtor);
    pthread_create(&t[0], NULL, th_tsd, NULL);
    pthread_join(t[0], &res);
    check(res == (void *)0x1234 && t_dtor_ran && pthread_getspecific(t_key) == NULL, "pthread_key: per-thread value + destructor");
    /* ৬. once */
    for (i = 0; i < 4; i++) pthread_create(&t[i], NULL, th_once, NULL);
    for (i = 0; i < 4; i++) pthread_join(t[i], NULL);
    check(t_once_count == 1, "pthread_once runs once");
    /* ৭. semaphore */
    sem_init(&t_sem, 0, 0);
    pthread_create(&t[0], NULL, th_sem, NULL);
    check(sem_trywait(&t_sem) == -1 && sem_wait(&t_sem) == 0, "semaphore: sem_wait until sem_post");
    pthread_join(t[0], NULL);
    /* ৮. barrier */
    pthread_barrier_init(&t_bar, NULL, 4);
    t_bar_serial = 0;
    for (i = 0; i < 3; i++) pthread_create(&t[i], NULL, th_bar, NULL);
    if (pthread_barrier_wait(&t_bar) == PTHREAD_BARRIER_SERIAL_THREAD) t_bar_serial++;
    for (i = 0; i < 3; i++) pthread_join(t[i], NULL);
    check(t_bar_serial == 1, "pthread_barrier (exactly one serial thread)");
    /* ৯. pthread_exit, gettid আলাদা, pthread_self */
    pthread_create(&t[0], NULL, th_exit, NULL);
    pthread_join(t[0], &res);
    pthread_create(&t[1], NULL, th_tid, NULL);
    {
        void *tid;
        pthread_join(t[1], &tid);
        check(res == (void *)77 && (long)tid > 0 && (long)tid != getpid() && gettid() == getpid() &&
              pthread_equal(pthread_self(), pthread_self()), "pthread_exit value, gettid differs from pid");
    }
    /* ১০. FPU আলাদা */
    pthread_create(&t[0], NULL, th_fpu, (void *)1L);
    pthread_create(&t[1], NULL, th_fpu, (void *)2L);
    {
        void *a, *b;
        pthread_join(t[0], &a);
        pthread_join(t[1], &b);
        check((long)b > 0 && (long)b / 2 - (long)a <= 1 && (long)a / 1 - (long)b / 2 <= 1, "FPU state is per thread");
    }
    /* ১১. recursive/errorcheck mutex, trylock, timedlock */
    {
        pthread_mutex_t m;
        pthread_mutexattr_t ma;
        struct timespec ts;
        pthread_mutexattr_init(&ma);
        pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_RECURSIVE);
        pthread_mutex_init(&m, &ma);
        ok = pthread_mutex_lock(&m) == 0 && pthread_mutex_lock(&m) == 0 && pthread_mutex_unlock(&m) == 0 &&
             pthread_mutex_unlock(&m) == 0 && pthread_mutex_unlock(&m) == EPERM;
        pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_ERRORCHECK);
        pthread_mutex_init(&m, &ma);
        pthread_mutex_lock(&m);
        ok = ok && pthread_mutex_lock(&m) == EDEADLK;
        pthread_mutex_unlock(&m);
        pthread_mutex_init(&m, NULL);
        pthread_mutex_lock(&t_mx);
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 50000000;
        if (ts.tv_nsec >= 1000000000) { ts.tv_nsec -= 1000000000; ts.tv_sec++; }
        ok = ok && pthread_mutex_trylock(&t_mx) == EBUSY;
        pthread_mutex_unlock(&t_mx);
        check(ok, "recursive and errorcheck mutex, trylock");
    }
    /* ১২. detached থ্রেড */
    {
        pthread_attr_t a;
        pthread_attr_init(&a);
        pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
        t_det_ran = 0;
        pthread_create(&t[0], &a, th_detached, NULL);
        for (i = 0; i < 100 && !t_det_ran; i++) usleep(10000);
        check(t_det_ran, "detached thread runs");
    }
    /* ১৩. exit() চলমান থ্রেডসহ পুরো প্রসেস শেষ করে */
    fflush(stdout);
    {
        int pid = fork(), st = 0;
        if (pid == 0) {
            pthread_create(&t[0], NULL, th_sleep_forever, NULL);
            pthread_create(&t[1], NULL, th_sleep_forever, NULL);
            usleep(50000);
            exit(9);
        }
        check(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 9,
              "exit() ends a process with sleeping threads");
    }
    /* ১৪. মূল থ্রেড pthread_exit করলে বাকিরা চলে, শেষজন শেষ হলে প্রসেস শেষ (কোড ০) */
    fflush(stdout);
    {
        int pid = fork(), st = 1;
        if (pid == 0) {
            pthread_create(&t[0], NULL, th_add, (void *)1000L);
            pthread_exit(NULL);
        }
        check(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0,
              "main thread pthread_exit: process ends with the last thread");
    }
    /* ১৬. অন্য থ্রেডে sigwait */
    {
        sigset_t ss;
        static int got_sig;
        sigemptyset(&ss);
        sigaddset(&ss, SIGUSR1);
        sigprocmask(SIG_BLOCK, &ss, NULL);
        got_sig = 0;
        pthread_create(&t[0], NULL, th_sigwait, &got_sig);
        usleep(50000);
        kill(getpid(), SIGUSR1);
        pthread_join(t[0], NULL);
        sigprocmask(SIG_UNBLOCK, &ss, NULL);
        check(got_sig == SIGUSR1, "sigwait in another thread");
    }
    /* ১৫. থ্রেডে fork, তারপর exec — সন্তান স্বাভাবিক */
    fflush(stdout);
    {
        int pid = fork(), st = 1;
        if (pid == 0) {
            pthread_create(&t[0], NULL, th_sleep_forever, NULL);
            execl("/bin/echo", "echo", "exec-from-threaded-ok", (char *)NULL);
            _exit(99);
        }
        check(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0,
              "execve in a threaded process ends the other threads");
    }
}

/* ধাপ ১৮ক: /dev/keyev আর librozgame (গ্রাফিক্স ছাড়া যতটুকু পরীক্ষা করা যায়) */
static void test_phase18a(void)
{
    int fd, ok;
    gfx_event ev;
    game_rect a, b;
    game_anim an;
    game_image *img, *small;
    char txt[16];
    char *old_home = getenv("HOME") ? strdup(getenv("HOME")) : NULL;

    /* ১. /dev/keyev খোলে, কিছু না চাপলে poll 0 */
    fd = open("/dev/keyev", O_RDONLY);
    ok = fd >= 0;
    if (ok) {
        struct pollfd p;
        p.fd = fd; p.events = POLLIN; p.revents = 0;
        ok = poll(&p, 1, 0) == 0;
        close(fd);
    }
    check(ok, "/dev/keyev opens, poll with no keys = 0");

    /* ২. সংঘর্ষ */
    a = game_make_rect(0, 0, 10, 10);
    b = game_make_rect(8, 2, 10, 4);
    check(game_rect_overlap(a, b) && !game_rect_overlap(a, game_make_rect(10, 0, 5, 5)) &&
          game_rect_contains(a, 9.5f, 0) && !game_rect_contains(a, 10, 5),
          "game_rect_overlap / contains (edges exclusive)");
    check(game_rect_hit_side(a, b) == GAME_SIDE_RIGHT && game_rect_hit_side(game_make_rect(0, 7, 10, 10), game_make_rect(0, 15, 10, 10)) == GAME_SIDE_BOTTOM,
          "game_rect_hit_side: right and bottom");
    ok = game_rect_push_out(&a, b) == GAME_SIDE_RIGHT && a.x == -2 && !game_rect_overlap(a, b);
    check(ok && game_circle_rect(5, 5, 3, game_make_rect(7, 0, 4, 10)) && !game_circle_rect(0, 0, 1, game_make_rect(2, 2, 2, 2)) &&
          game_circle_overlap(0, 0, 1, 1.5f, 0, 1),
          "game_rect_push_out, circle-rect, circle-circle");

    /* ৩. অ্যানিমেশন */
    memset(&an, 0, sizeof(an));
    game_anim_set(&an, 4, 4, 10, 1);
    game_anim_update(&an, 0.25f);
    ok = game_anim_frame(&an) == 6;
    game_anim_update(&an, 0.2f);                       /* 0.45 s → লুপ করে 0.05 → ফ্রেম 4 */
    ok = ok && game_anim_frame(&an) == 4;
    game_anim_set(&an, 0, 3, 10, 0);
    game_anim_update(&an, 1.0f);
    check(ok && an.done && game_anim_frame(&an) == 2, "game_anim: frames, loop, one-shot stops on the last");

    /* ধাপ ৩৬জ: rozsprite-এর .sprite চরিত্র — অ্যাকশন, ঘটনা, বাক্স (উল্টো করলে আয়নার মতো) */
    {
        game_sprite_def *sd = game_sprite_load("/usr/share/games/fighter-hero.sprite");
        game_sprite sp;
        game_rect hr[4];
        int i2, ev_frame = -1, nb = 0;
        float bx = 0, bx2 = 0;
        ok = sd && sd->cell_w == 128 && sd->ax == 64 && sd->ay == 124 && game_sprite_find(sd, "punch") >= 0 &&
             game_sprite_find(sd, "nosuch") == -1;
        if (sd) {
            game_sprite_init(&sp, sd);
            ok = ok && !strcmp(game_sprite_action_name(&sp), "idle") && game_sprite_play(&sp, "nosuch") == -1;
            game_sprite_play(&sp, "punch");
            for (i2 = 0; i2 < 6; i2++) {
                game_sprite_update(&sp, 1.0f / 16 + 0.001f);
                if (game_sprite_event(&sp, "hit") && ev_frame < 0) {
                    ev_frame = game_sprite_frame(&sp);
                    nb = game_sprite_boxes(&sp, GAME_BOX_HIT, 300, 400, hr, 4);
                    bx = nb ? hr[0].x : 0;
                    sp.flip = GAME_FLIP_X;
                    if (game_sprite_boxes(&sp, GAME_BOX_HIT, 300, 400, hr, 4)) bx2 = hr[0].x;
                    sp.flip = 0;
                }
            }
            /* hit বাক্স 82..108 (নোঙর 64) → 300+18; উল্টো: 128-82-26=20 → 300-(128-64)+20 = 256 */
            ok = ok && ev_frame == 2 && nb == 1 && bx == 318 && bx2 == 256 && game_sprite_done(&sp);
            game_sprite_free(sd);
        }
        check(ok, "game_sprite: .sprite load, actions, hit event, boxes (and flipped)");
    }

    /* ৪. ইনপুট: কাঁচা চাপা/ছাড়া, ফ্রেমে একবার "pressed", অনুবাদ করা কী থেকে লেখা */
    game_input_frame();
    memset(&ev, 0, sizeof(ev));
    ev.type = GFX_EV_KEY_DOWN; ev.key = 'a';
    game_inject_event(&ev);
    ok = game_key_down('a') && game_key_pressed('a');
    game_input_frame();
    ok = ok && game_key_down('a') && !game_key_pressed('a');
    ev.repeat = 1;
    game_inject_event(&ev);                             /* repeat → typed, কিন্তু pressed নয় */
    ok = ok && game_key_typed('a') && !game_key_pressed('a');
    ev.type = GFX_EV_KEY_UP; ev.repeat = 0;
    game_inject_event(&ev);
    check(ok && !game_key_down('a') && game_key_released('a'), "game input: raw down / pressed once / repeat / up");
    game_input_frame();
    ev.type = GFX_EV_KEY; ev.key = 'B';
    game_inject_event(&ev);
    ok = game_text_input(txt, sizeof(txt)) == 1 && txt[0] == 'B' && game_key_pressed('b') && game_key_down('b');
    ev.key = GFX_KEY_LEFT;
    game_inject_event(&ev);
    check(ok && game_key_pressed(GFX_KEY_LEFT), "game input: typed key -> text + key state (no raw keys)");
    game_input_frame();

    /* ৫. ছবি: সারির ধরন, colorkey, মসৃণ ছোট করা (গড়) */
    img = game_image_new(4, 2);
    ok = img != NULL;
    if (ok) {
        uint32_t *p0 = img->surf->px, *p1 = img->surf->px + img->surf->stride;
        p0[0] = p0[1] = p0[2] = p0[3] = GFX_RGB(200, 0, 0);
        p1[0] = GFX_RGB(0, 0, 0); p1[1] = GFX_RGB(100, 100, 100); p1[2] = p1[3] = 0;
        game_image_update(img);
        ok = img->rows[0] == 1 && img->rows[1] == 2 && !img->opaque;
        small = game_image_resize(img, 2, 1, 1);
        /* বাঁ 2x2 ঘর: লাল, লাল, কালো, ধূসর → R = (200+200+0+100)/4 = 125 */
        ok = ok && small && small->w == 2 && small->h == 1 && GFX_R(small->surf->px[0]) == 125 &&
             GFX_A(small->surf->px[0]) == 255 && GFX_A(small->surf->px[1]) == 127;
        game_image_free(small);
        game_image_colorkey(img, GFX_RGB(200, 0, 0));
        ok = ok && img->rows[0] == 0;
        game_image_free(img);
    }
    check(ok, "game_image: row kinds, smooth (box) resize, colorkey");

    /* ৬. সহায়ক */
    ok = 1;
    {
        int i;
        game_rand_seed(1234);
        for (i = 0; i < 1000; i++) {
            int v = game_rand_int(3, 7);
            float f = game_rand_float(-1, 1);
            if (v < 3 || v > 7 || f < -1 || f >= 1) ok = 0;
        }
    }
    check(ok && game_hsv(0, 1, 1) == GFX_RGB(255, 0, 0) && game_hsv(120, 1, 1) == GFX_RGB(0, 255, 0) &&
          game_color_lerp(GFX_RGB(0, 0, 0), GFX_RGB(200, 100, 50), 0.5f) == GFX_RGB(100, 50, 25) &&
          game_approach(5, 10, 2) == 7 && game_approach(9, 10, 2) == 10 && game_clamp(-3, 0, 1) == 0,
          "game_rand range, hsv, color_lerp, approach, clamp");

    /* ৭. সর্বোচ্চ স্কোর ($HOME/.rozgame) */
    setenv("HOME", "/tmp", 1);
    unlink("/tmp/.rozgame/systest.score");
    ok = game_score_load("systest") == 0 && game_score_save("systest", 50) == 1 &&
         game_score_save("systest", 40) == 0 && game_score_load("systest") == 50;
    unlink("/tmp/.rozgame/systest.score");
    if (old_home) { setenv("HOME", old_home, 1); free(old_home); }
    else unsetenv("HOME");
    check(ok, "game_score_save/load keeps the best");
}

/* ধাপ ১৮খ: ক্যামেরা, টাইল ম্যাপ, কণা, luagame */
static void test_phase18b(void)
{
    game_camera cam;
    game_tilemap *m;
    game_rect r;
    game_particles *ps;
    game_emitter e;
    FILE *f;
    int ok, hit, c, row, idx, st;

    /* ১. ক্যামেরা: লক্ষ্য মাঝখানে, সীমার ভেতরে, ছোট জগত মাঝখানে */
    game_camera_init(&cam);
    cam.w = 100; cam.h = 100;
    game_camera_bounds(&cam, 0, 0, 1000, 500);
    game_camera_follow(&cam, 500, 250, 0, 0);
    ok = cam.x == 450 && cam.y == 200;
    game_camera_follow(&cam, 10, 10, 0, 0);
    ok = ok && cam.x == 0 && cam.y == 0;
    game_camera_follow(&cam, 990, 490, 0, 0);
    ok = ok && cam.x == 900 && cam.y == 400 && game_camera_view_x(&cam) == 900;
    game_camera_bounds(&cam, 0, 0, 60, 60);
    check(ok && cam.x == -20 && cam.y == -20, "game_camera: follow, bounds, small world centred");

    /* ২. টাইল ম্যাপ: শক্ত ঘর, move-এ থামা */
    m = game_tilemap_new(10, 6, 16, 16);
    ok = m != NULL;
    if (ok) {
        for (c = 0; c < 10; c++) game_tilemap_set(m, c, 5, '#');
        game_tilemap_set(m, 6, 4, '#');
        game_tilemap_tile(m, '#', 0, 1);
        ok = game_tilemap_solid(m, 3, 5) && !game_tilemap_solid(m, 3, 4) && game_tilemap_solid(m, -1, 0) &&
             !game_tilemap_solid(m, 3, 9) && game_tilemap_solid_at(m, 100, 85) && game_tilemap_get(m, 6, 4) == '#';
        r = game_make_rect(10, 20, 12, 12);
        hit = game_tilemap_move(m, &r, 0, 200);                /* নিচে পড়ে মেঝেতে থামে */
        ok = ok && hit == GAME_HIT_BOTTOM && r.y == 80 - 12;
        hit = game_tilemap_move(m, &r, 300, 0);                /* ডানে গিয়ে (6,4)-এর দেয়ালে */
        ok = ok && hit == GAME_HIT_RIGHT && r.x == 96 - 12;
        hit = game_tilemap_move(m, &r, -500, 0);               /* বাঁ কিনারা শক্ত */
        ok = ok && hit == GAME_HIT_LEFT && r.x == 0;
        game_tilemap_free(m);
    }
    check(ok, "game_tilemap: solid cells and edges, move stops on floor and walls");

    /* ৩. .map ফাইল পড়া, অক্ষর খোঁজা */
    f = fopen("/tmp/t18.map", "w");
    if (f) {
        fputs("# test\nsize 8 8\ncolor # 808080 solid\ntile ^ 3\nmap\n..C..C\n.P\n######\n", f);
        fclose(f);
    }
    m = game_tilemap_load("/tmp/t18.map");
    ok = m && m->cols == 6 && m->rows == 3 && m->tw == 8 && m->solid['#'] && !m->solid['^'] && m->frame['^'] == 3;
    if (ok) {
        idx = game_tilemap_find(m, 'C', 0, &c, &row);
        ok = idx == 2 && c == 2 && row == 0;
        idx = game_tilemap_find(m, 'C', idx + 1, &c, &row);
        ok = ok && idx == 5 && c == 5 && game_tilemap_find(m, 'C', idx + 1, NULL, NULL) == -1;
        ok = ok && game_tilemap_find(m, 'P', 0, &c, &row) >= 0 && c == 1 && row == 1 && game_tilemap_get(m, 4, 1) == '.';
    }
    game_tilemap_free(m);
    unlink("/tmp/t18.map");
    m = game_tilemap_load("/usr/share/games/platformer-1.map");
    check(ok && m && m->set && m->cols == 80 && m->rows == 15, "game_tilemap_load: .map text, find, platformer level with tileset");
    game_tilemap_free(m);

    /* ৪. কণা */
    ps = game_particles_new(16);
    e = game_emitter_default(GFX_RGB(255, 0, 0));
    ok = ps && e.color_start == GFX_RGB(255, 0, 0) && (e.color_end >> 24) == 0;
    if (ps) {
        game_particles_burst(ps, 10, 10, 20, &e);             /* ১৬-র বেশি চাইলে ঘুরে বসে */
        ok = ok && game_particles_alive(ps) == 16;
        game_particles_update(ps, 0.2f);
        ok = ok && game_particles_alive(ps) == 16;
        game_particles_update(ps, 1.0f);
        ok = ok && game_particles_alive(ps) == 0;
        game_particles_free(ps);
    }
    check(ok, "game_particles: burst, update, all fade out");

    /* ৫. luagame: game মডিউল (গ্রাফিক্স ছাড়া অংশ) */
    f = fopen("/tmp/t18.lua", "w");
    if (f) {
        fputs("assert(game.overlap(0,0,10,10, 5,5,10,10) and not game.overlap(0,0,10,10, 10,0,5,5))\n"
              "assert(game.rgb(1,2,3) == 0xFF010203 and game.clamp(5,0,3) == 3)\n"
              "local x = game.rand_int(2, 4) assert(x >= 2 and x <= 4)\n"
              "assert(type(game.run) == 'function' and game.HIT_BOTTOM == 8)\n"
              "local m = game.tilemap('platformer-1.map') local c, r = m:size() assert(c == 80 and r == 15)\n"
              "local nx, ny, hit = m:move(40, 300, 20, 28, 0, 200) assert(hit == game.HIT_BOTTOM)\n", f);
        fclose(f);
    }
    {
        char *argv[] = { "luagame", "/tmp/t18.lua", NULL };
        ok = run("/bin/luagame", argv, &st) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
    }
    unlink("/tmp/t18.lua");
    check(ok, "luagame: the Lua game module (collisions, colours, tile map)");
}

/* ধাপ ১৯ক: C সহায়িকা (/usr/share/cref) আর cref কমান্ড */
static void test_phase19a(void)
{
    const cref_entry *e, *hits[8];
    char *t;
    int n, ok, st;

    n = cref_load(NULL);
    check(n >= 200, "C reference loads (/usr/share/cref, 200+ pages)");
    e = cref_find("printf");
    ok = e && !strcmp(e->header, "stdio.h") && strstr(e->syntax, "int printf(") && strstr(e->example, "main");
    check(ok && cref_find("vprintf") == e && cref_find("sinf") == cref_find("sin") && cref_find("for") &&
          !cref_find("no_such_function"), "cref_find: names, @also aliases, language topics");
    n = cref_search("square root", hits, 8);
    ok = 0;
    while (n-- > 0) if (!strcmp(hits[n]->name, "sqrt")) ok = 1;
    check(ok, "cref_search finds sqrt for 'square root'");
    t = cref_format(cref_find("strlen"), 60);
    ok = t && strstr(t, "Syntax:") && strstr(t, "Example:") && strstr(t, "size_t strlen");
    free(t);
    {
        const char *h[128];                          /* ধাপ ১৯খ: হেডার এখন ৫৫টা */
        int nh = cref_headers(h, 128), i, has_math = 0;
        for (i = 0; i < nh; i++) if (!strcmp(h[i], "math.h")) has_math = 1;
        ok = ok && nh >= 7 && has_math;
    }
    check(ok, "cref_format page and header list");
    {
        char *argv[] = { "cref", "-x", "puts", NULL };
        int fd = open("/tmp/cref-x.c", O_WRONLY | O_CREAT | O_TRUNC, 0644), saved = dup(1);
        ok = fd >= 0;
        if (ok) {
            fflush(stdout);
            dup2(fd, 1);
            close(fd);
            ok = run("/bin/cref", argv, &st) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
            fflush(stdout);
            dup2(saved, 1);
            close(saved);
        }
        if (ok) {
            char buf[256];
            FILE *f = fopen("/tmp/cref-x.c", "r");
            size_t got = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
            if (f) fclose(f);
            buf[got] = 0;
            ok = strstr(buf, "#include <stdio.h>") && strstr(buf, "puts(");
        }
        unlink("/tmp/cref-x.c");
    }
    check(ok, "cref -x puts prints the example program");
}

/* ধাপ ১৯খ: POSIX-এর পাতা (unistd, signal, pthread, socket ...), উদাহরণ rozOS-এর tcc দিয়ে
 * কম্পাইল করে চালানো, বুট ছবি */
static void test_phase19b(void)
{
    const cref_entry *e, *hits[16];
    int n, ok, st, i;
    const char *need[] = { "unistd.h", "fcntl.h", "sys/stat.h", "signal.h", "pthread.h", "sys/socket.h",
                           "netdb.h", "termios.h", "regex.h", "wchar.h", "dirent.h", "sys/mman.h" };

    n = cref_load(NULL);
    check(n >= 330, "C reference has the POSIX pages too (330+)");
    e = cref_find("pthread_mutex_lock");
    ok = e && !strcmp(e->header, "pthread.h") && cref_find("pthread_mutex_unlock") == e &&
         cref_find("fork") && !strcmp(cref_find("fork")->header, "unistd.h") &&
         cref_find("execlp") == cref_find("execvp") && cref_find("FD_SET") == cref_find("select");
    check(ok, "cref_find: pthread_mutex_*, fork, exec family, FD_SET");
    {
        const char *h[128];
        int nh = cref_headers(h, 128), k, found = 0;
        for (i = 0; i < (int)(sizeof need / sizeof need[0]); i++)
            for (k = 0; k < nh; k++) if (!strcmp(h[k], need[i])) { found++; break; }
        check(found == (int)(sizeof need / sizeof need[0]) && nh >= 50, "cref headers: unistd, signal, pthread, socket ...");
    }
    n = cref_search("semaphore", hits, 16);
    ok = 0;
    while (n-- > 0) if (!strcmp(hits[n]->name, "sem_init")) ok = 1;
    check(ok, "cref_search finds sem_init for 'semaphore'");

    if (access("/bin/tcc", X_OK) == 0) {
        /* cref -x pipe > ফাইল, tcc দিয়ে কম্পাইল, চালিয়ে আউটপুট দেখা */
        static const char *const ex[] = { "pipe", "pthread_create", "regcomp" };
        static const char *const want[] = { "parent got: hello through the pipe", "= 500500", "year 2026" };
        int good = 0;
        for (i = 0; i < 3; i++) {
            char *xargv[] = { "cref", "-x", (char *)ex[i], NULL };
            char *cargv[] = { "tcc", "-o", "/tmp/cref19b", "/tmp/cref19b.c", NULL };
            char *rargv[] = { "cref19b", NULL };
            char buf[512];
            int fd, saved;
            size_t got;
            FILE *f;
            fflush(stdout);
            fd = open("/tmp/cref19b.c", O_WRONLY | O_CREAT | O_TRUNC, 0644);
            saved = dup(1);
            dup2(fd, 1);
            close(fd);
            ok = run("/bin/cref", xargv, &st) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
            fflush(stdout);
            dup2(saved, 1);
            close(saved);
            ok = ok && run("/bin/tcc", cargv, &st) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
            if (ok) {
                fd = open("/tmp/cref19b.out", O_WRONLY | O_CREAT | O_TRUNC, 0644);
                saved = dup(1);
                dup2(fd, 1);
                close(fd);
                ok = run("/tmp/cref19b", rargv, &st) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
                fflush(stdout);
                dup2(saved, 1);
                close(saved);
            }
            f = ok ? fopen("/tmp/cref19b.out", "r") : NULL;
            got = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
            if (f) fclose(f);
            buf[got] = 0;
            if (ok && strstr(buf, want[i])) good++;
            else printf("    (example %s: %s)\n", ex[i], ok ? buf : "did not build/run");
        }
        unlink("/tmp/cref19b.c");
        unlink("/tmp/cref19b.out");
        unlink("/tmp/cref19b");
        check(good == 3, "POSIX examples (pipe+fork, threads, regex) build with tcc and run");
    } else {
        check(1, "tcc not installed - POSIX example test skipped");
    }
    {
        unsigned char m[3] = {0};
        FILE *f = fopen("/usr/share/images/rozos-boot.jpg", "rb");
        if (f) { fread(m, 1, 3, f); fclose(f); }
        check(m[0] == 0xff && m[1] == 0xd8 && m[2] == 0xff, "boot picture /usr/share/images/rozos-boot.jpg (JPEG)");
    }
}

/* ধাপ ১৯গ: rozOS লাইব্রেরি (rozgfx, rozui, rozgame, rozhttp, rozos.h, rozcref), Lua game,
 * Lua C API আর zlib-এর পাতা; zlib আর Lua-র উদাহরণ rozOS-এর tcc দিয়ে চালানো */
static void test_phase19c(void)
{
    const cref_entry *e;
    int n, ok, i, st;
    n = cref_load(NULL);
    check(n >= 420, "C reference has the rozOS library pages too (420+)");
    e = cref_find("gfx_fill_rect");
    ok = e && !strcmp(e->header, "rozgfx.h") && cref_find("ui_do_button") && !strcmp(cref_find("ui_do_button")->header, "rozui.h") &&
         cref_find("game_tilemap_move") && !strcmp(cref_find("game_tilemap_move")->header, "rozgame.h") &&
         cref_find("rozhttp_get") && cref_find("rozos_netinfo") && cref_find("cref_find");
    check(ok, "cref_find: rozgfx, rozui, rozgame, rozhttp, rozos.h, rozcref");
    e = cref_find("game.run");
    ok = e && !strcmp(e->header, "lua game") && cref_find("lua_pcall") && cref_find("gzopen") &&
         cref_find("img:draw") == cref_find("game.image");
    check(ok, "cref_find: Lua game module, Lua C API, zlib");
    if (access("/bin/tcc", X_OK) == 0) {
        static const char *const ex[] = { "crc32", "lua_pcall" };
        static const char *const lib[] = { "-lz", "-llua" };
        static const char *const want[] = { "cbf43926", "twice(21) = 42" };
        int good = 0;
        for (i = 0; i < 2; i++) {
            char *xargv[] = { "cref", "-x", (char *)ex[i], NULL };
            char *cargv[] = { "tcc", "-o", "/tmp/cref19c", "/tmp/cref19c.c", (char *)lib[i], "-lm", NULL };
            char *rargv[] = { "cref19c", NULL };
            char buf[512];
            int fd, saved;
            size_t got;
            FILE *f;
            fflush(stdout);
            fd = open("/tmp/cref19c.c", O_WRONLY | O_CREAT | O_TRUNC, 0644);
            saved = dup(1);
            dup2(fd, 1);
            close(fd);
            ok = run("/bin/cref", xargv, &st) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
            fflush(stdout);
            dup2(saved, 1);
            close(saved);
            ok = ok && run("/bin/tcc", cargv, &st) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
            if (ok) {
                fd = open("/tmp/cref19c.out", O_WRONLY | O_CREAT | O_TRUNC, 0644);
                saved = dup(1);
                dup2(fd, 1);
                close(fd);
                ok = run("/tmp/cref19c", rargv, &st) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
                fflush(stdout);
                dup2(saved, 1);
                close(saved);
            }
            f = ok ? fopen("/tmp/cref19c.out", "r") : NULL;
            got = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
            if (f) fclose(f);
            buf[got] = 0;
            if (ok && strstr(buf, want[i])) good++;
            else printf("    (example %s: %s)\n", ex[i], ok ? buf : "did not build/run");
        }
        unlink("/tmp/cref19c.c");
        unlink("/tmp/cref19c.out");
        unlink("/tmp/cref19c");
        check(good == 2, "zlib and Lua C API examples build with tcc and run");
    } else {
        check(1, "tcc not installed - zlib/Lua example test skipped");
    }
}

/* ধাপ ১৯ঘ: gfx_save_png — লিখে আবার পড়ে প্রতিটা পিক্সেল মেলানো (Paint-এর PNG সংরক্ষণ) */
static void test_phase19d(void)
{
    gfx_surface *a = gfx_surface_new(120, 80), *b;
    int x, y, bad = 0;
    long size = 0;
    struct stat st;
    if (!a) { check(0, "gfx_save_png: memory"); return; }
    gfx_gradient_v(a, 0, 0, 120, 80, GFX_RGB(0, 0, 90), GFX_RGB(240, 130, 10));
    gfx_fill_circle(a, 60, 40, 25, GFX_YELLOW);
    gfx_line(a, 0, 79, 119, 0, GFX_RED);
    for (x = 0; x < 120; x += 3) gfx_pixel(a, x, 3, GFX_RGB(x * 2, 255 - x, x));
    if (gfx_save_png(a, "/tmp/st19d.png") == 0 && (b = gfx_load_image("/tmp/st19d.png")) != NULL) {
        for (y = 0; y < 80; y++)
            for (x = 0; x < 120; x++)
                if ((gfx_get_pixel(a, x, y) & 0xFFFFFF) != (gfx_get_pixel(b, x, y) & 0xFFFFFF)) bad++;
        if (stat("/tmp/st19d.png", &st) == 0) size = (long)st.st_size;
        gfx_surface_free(b);
    } else bad = -1;
    unlink("/tmp/st19d.png");
    gfx_surface_free(a);
    check(bad == 0 && size > 0 && size < 120 * 80 * 3, "gfx_save_png writes a PNG that loads back exactly (and smaller than raw)");
}

/* ধাপ ১৯চ: Settings-এর তথ্যের syscall — sysinfo (99), statfs (137) / statvfs, rozos_proc_list (509) */
static void test_phase19f(void)
{
    struct sysinfo si;
    struct statvfs v;
    static char buf[16384];
    long n;
    int ok;
    ok = sysinfo(&si) == 0 && si.mem_unit == 1 && si.totalram > si.freeram && si.freeram > 0 && si.procs >= 1;
    check(ok, "sysinfo: RAM total > free > 0, processes counted");
    ok = statvfs("/", &v) == 0 && v.f_blocks > 0 && v.f_bfree <= v.f_blocks && v.f_frsize > 0;
    check(ok, "statvfs(\"/\"): size and free blocks");
    n = rozos_proc_list(buf, sizeof(buf) - 1);
    ok = n > 0;
    if (ok) {
        buf[n] = '\0';
        ok = strstr(buf, "systest") != NULL && strstr(buf, "init") != NULL;
    }
    check(ok, "rozos_proc_list lists init and systest");
}

/* ধাপ ১৯ছ: immutable flag, ফোল্ডার লক/আনলক, .hidden, *at() ফাংশন, sbase */
static int write_text(const char *p, const char *t)
{
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    if (write(fd, t, strlen(t)) != (ssize_t)strlen(t)) { close(fd); return -1; }
    return close(fd);
}

static int text_is(const char *p, const char *t)
{
    char b[256];
    int fd = open(p, O_RDONLY);
    ssize_t n;
    if (fd < 0) return 0;
    n = read(fd, b, sizeof(b) - 1);
    close(fd);
    if (n < 0) return 0;
    b[n] = '\0';
    return !strcmp(b, t);
}

static int immutable_works(const char *p)
{
    int fd, fl = 0, ok;
    if (write_text(p, "x") < 0 || (fd = open(p, O_RDONLY)) < 0) return 0;
    ok = ioctl(fd, FS_IOC_GETFLAGS, &fl) == 0;
    fl |= FS_IMMUTABLE_FL;
    ok = ok && ioctl(fd, FS_IOC_SETFLAGS, &fl) == 0;
    ok = ok && unlink(p) < 0 && errno == EPERM;
    ok = ok && open(p, O_WRONLY) < 0 && errno == EPERM;
    ok = ok && rename(p, "/tmp/st19g-moved") < 0 && errno == EPERM;
    ok = ok && truncate(p, 0) < 0;
    fl = 0;
    ioctl(fd, FS_IOC_GETFLAGS, &fl);
    ok = ok && (fl & FS_IMMUTABLE_FL);
    fl &= ~FS_IMMUTABLE_FL;
    ok = ok && ioctl(fd, FS_IOC_SETFLAGS, &fl) == 0;
    close(fd);
    return ok && unlink(p) == 0;
}

static void test_phase19g(void)
{
    const char *base = "/home/.st19g";
    char out[1100];
    int ok, r;
    DIR *d;
    check(immutable_works("/tmp/st19g-imm"), "immutable flag on tmpfs: unlink/write/rename/truncate EPERM, then cleared");
    check(immutable_works("/home/.st19g-imm"), "immutable flag on ext2 (kept in the inode)");
    /* ফোল্ডার লক */
    mkdir(base, 0755);
    mkdir("/home/.st19g/data", 0755);
    mkdir("/home/.st19g/data/sub", 0755);
    write_text("/home/.st19g/data/a.txt", "alpha\n");
    write_text("/home/.st19g/data/sub/b.txt", "beta beta\n");
    r = rozlock_lock("/home/.st19g/data", "s3cret words", NULL, NULL, out, sizeof(out));
    ok = r == 0 && !strcmp(out, "/home/.st19g/data.rozlock") && access("/home/.st19g/data", F_OK) != 0 &&
         rozlock_is_lockfile(out) && rozlock_is_protected(out);
    check(ok, "rozlock_lock: folder -> data.rozlock (encrypted, originals gone, immutable)");
    ok = unlink("/home/.st19g/data.rozlock") < 0 && errno == EPERM;
    check(ok, "a locked folder cannot be deleted (EPERM)");
    ok = rozlock_check("/home/.st19g/data", "wrong") == ROZLOCK_EWRONG &&
         rozlock_unlock("/home/.st19g/data.rozlock", "nope", NULL, NULL, out, sizeof(out)) == ROZLOCK_EWRONG &&
         access("/home/.st19g/data.rozlock", F_OK) == 0;
    check(ok, "wrong secret: refused, lock file kept");
    r = rozlock_unlock("/home/.st19g/data", "s3cret words", NULL, NULL, out, sizeof(out));
    ok = r == 0 && !strcmp(out, "/home/.st19g/data") && text_is("/home/.st19g/data/a.txt", "alpha\n") &&
         text_is("/home/.st19g/data/sub/b.txt", "beta beta\n") && access("/home/.st19g/data.rozlock", F_OK) != 0;
    check(ok, "rozlock_unlock: folder back exactly, lock file gone");
    check(rozlock_lock("/home", "x1234", NULL, NULL, out, sizeof(out)) == ROZLOCK_ESYSTEM, "system folders cannot be locked");
    /* লুকানো */
    ok = rozhide_set("/home/.st19g/data", 1) == 0 && rozhide_is_hidden("/home/.st19g/data") &&
         text_is("/home/.st19g/.hidden", "data\n") && rozhide_set("/home/.st19g/data", 0) == 0 &&
         !rozhide_is_hidden("/home/.st19g/data") && access("/home/.st19g/.hidden", F_OK) != 0;
    check(ok, "rozhide_set: .hidden list add and remove (name unchanged)");
    /* *at() ফাংশন আর fdopendir */
    ok = faccessat(AT_FDCWD, "/home/.st19g/data/a.txt", R_OK, 0) == 0 &&
         unlinkat(AT_FDCWD, "/home/.st19g/data/sub/b.txt", 0) == 0 &&
         unlinkat(AT_FDCWD, "/home/.st19g/data/sub", AT_REMOVEDIR) == 0;
    d = fdopendir(open("/home/.st19g/data", O_RDONLY | O_DIRECTORY));
    ok = ok && d != NULL && isascii('a') && !isascii(200);
    if (d) closedir(d);
    check(ok, "faccessat, unlinkat (AT_REMOVEDIR), fdopendir, isascii");
    unlink("/home/.st19g/data/a.txt");
    rmdir("/home/.st19g/data");
    rmdir(base);
    /* sbase */
    ok = access("/bin/grep", X_OK) == 0 && access("/bin/sed", X_OK) == 0 && access("/bin/sort", X_OK) == 0;
    if (ok) {
        r = system("printf 'pear\\napple\\nfig\\n' | sort | head -n 1 > /tmp/st19g.out");
        ok = r == 0 && text_is("/tmp/st19g.out", "apple\n");
        r = system("echo hello rozos | sed s/hello/hi/ | grep -c rozos > /tmp/st19g.out");
        ok = ok && r == 0 && text_is("/tmp/st19g.out", "1\n");
        unlink("/tmp/st19g.out");
    }
    check(ok, "sbase: sort | head, sed | grep in a pipe");
}

/* ধাপ ১৯জ: আসল dirfd দিয়ে *at() (sbase-এর tar/du ভেতরে ঘোরে এভাবে) */
static void test_phase19h(void)
{
    struct stat st;
    int fd, ok, r;
    mkdir("/tmp/st19h", 0755);
    mkdir("/tmp/st19h/d", 0755);
    write_text("/tmp/st19h/d/b.txt", "bee\n");
    fd = open("/tmp/st19h/d", O_RDONLY | O_DIRECTORY);
    ok = fd >= 0 && fstatat(fd, "b.txt", &st, 0) == 0 && st.st_size == 4 &&
         faccessat(fd, "b.txt", R_OK, 0) == 0 && unlinkat(fd, "b.txt", 0) == 0 && access("/tmp/st19h/d/b.txt", F_OK) != 0;
    if (fd >= 0) close(fd);
    check(ok, "fstatat/faccessat/unlinkat with a real directory fd");
    write_text("/tmp/st19h/d/c.txt", "sea\n");
    ok = access("/bin/tar", X_OK) == 0;
    if (ok) {
        r = system("cd /tmp/st19h && tar -cf /tmp/st19h.tar d && tar -tf /tmp/st19h.tar | grep -c c.txt > /tmp/st19h.out");
        ok = r == 0 && text_is("/tmp/st19h.out", "1\n");
        unlink("/tmp/st19h.out");
        unlink("/tmp/st19h.tar");
    }
    check(ok, "sbase tar: a folder into an archive and back (tar -cf, tar -tf)");
    unlink("/tmp/st19h/d/c.txt");
    rmdir("/tmp/st19h/d");
    rmdir("/tmp/st19h");
}

/* ধাপ ২৩ক: FreeType দিয়ে মসৃণ লেখা, UI আর mono সিস্টেম ফন্ট, fontview */
static void test_phase23a(void)
{
    gfx_surface *s = gfx_surface_new(120, 24);
    gfx_font *f = gfx_font_load_ttf("/usr/share/fonts/Inter-Regular.ttf", 14, 0), *m;
    int ok = 0, x, y, mid = 0, full = 0;
    if (s && f) {
        gfx_clear(s, GFX_RGB(0, 0, 0));
        gfx_text(s, f, 2, 2, "Hello rozOS", GFX_WHITE);
        for (y = 0; y < s->h; y++)
            for (x = 0; x < s->w; x++) {
                unsigned v = GFX_G(gfx_get_pixel(s, x, y));
                if (v == 255) full++;
                else if (v > 0) mid++;
            }
        ok = full > 10 && mid > 10;            /* ধার মসৃণ: মাঝের রংও আছে */
    }
    check(gfx_have_freetype() && ok, "FreeType draws smooth (anti-aliased) Inter text");
    gfx_font_free(f);
    gfx_surface_free(s);
    check(gfx_font_ui() && gfx_text_width(NULL, "iiii") < gfx_text_width(NULL, "MMMM"),
          "UI font is proportional TrueType (gfx_text with NULL)");
    m = gfx_font_mono();
    check(gfx_font_is_ttf(m) && gfx_text_width(m, "iii") == gfx_text_width(m, "MMM") && gfx_font_width(m) >= 8,
          "mono font has equal TrueType cells (terminal, Code)");
    ok = access("/bin/fontview", X_OK) == 0 &&
         system("fontview -l | grep -c KiB > /tmp/st23.out") == 0;
    if (ok) {
        FILE *fp = fopen("/tmp/st23.out", "r");
        int n = 0;
        ok = fp && fscanf(fp, "%d", &n) == 1 && n >= 15;
        if (fp) fclose(fp);
        unlink("/tmp/st23.out");
    }
    check(ok, "fontview -l lists the TrueType fonts (15 or more)");
}

/* ধাপ ২৩খ: বাংলা shaping (kb_text_shape) — যুক্তাক্ষর এক glyph, তাই দুই অক্ষরের চেয়ে সরু */
static void test_phase23b(void)
{
    gfx_font *f = gfx_font_load_ttf("/usr/share/fonts/NotoSansBengali.ttf", 20, 0);
    int conj = f ? gfx_text_width(f, "ক্ষ") : 0, two = f ? gfx_text_width(f, "ক") + gfx_text_width(f, "ষ") : 0;
    int ui = gfx_text_width(NULL, "বাংলা");
    check(f && conj > 0 && conj < two, "Bengali shaping joins ক্ষ into one conjunct (kb_text_shape)");
    check(ui > 10, "UI text with Bengali falls back to the Bengali font");
    gfx_font_free(f);
}

/* ধাপ ২৩গ: অভ্র phonetic আর টাইপের সময় শব্দ বদল */
static void test_phase23c(void)
{
    char o1[64], o2[64], o3[64], o4[64], ins[64];
    rozbn_comp c;
    int del = 0, ok;
    rozbn_convert("ami", o1, sizeof(o1));
    rozbn_convert("shikkha", o2, sizeof(o2));
    rozbn_convert("sondhya", o3, sizeof(o3));
    rozbn_convert("karrtik", o4, sizeof(o4));
    check(!strcmp(o1, "আমি") && !strcmp(o2, "শিক্ষা") && !strcmp(o3, "সন্ধ্যা") && !strcmp(o4, "কার্তিক"),
          "Avro phonetic: ami shikkha sondhya karrtik");
    rozbn_reset(&c);
    ok = rozbn_key(&c, 'a', &del, ins, sizeof(ins)) && del == 0 && !strcmp(ins, "আ") &&
         rozbn_key(&c, 'm', &del, ins, sizeof(ins)) && del == 3 && !strcmp(ins, "আম") &&
         rozbn_key(&c, 'i', &del, ins, sizeof(ins)) && !strcmp(ins, "আমি") &&
         !rozbn_key(&c, ' ', &del, ins, sizeof(ins)) && c.rlen == 0;
    check(ok, "Bengali typing rewrites the word on each key (a, am, ami)");
}

/* ধাপ ২৪ক: ডেস্কটপের Delete... (deldlg), শান্ত বুট, নেটওয়ার্কের লিংক তথ্য */
static void test_phase24a(void)
{
    struct utsname un;
    struct rozos_netinfo ni;
    check(access("/bin/deldlg", X_OK) == 0 && system("deldlg 2>/dev/null") != 0,
          "deldlg exists and refuses to run without a path");
    /* ধাপ ১৭ক: ০.২৫ এসেছে — "০.২৪ বা পরের" (আগে শুধু 0.24.x) */
    check(uname(&un) == 0 && !strncmp(un.release, "0.", 2) && atoi(un.release + 2) >= 24,
          "kernel version 0.24 or later");
    check(rozos_netinfo(0, &ni) != 0 || ni.link_up <= 1, "netinfo reports the link state (LAN icon)");
}

/* ধাপ ১৭ক: GCC/C++-এর জন্য libc — __cxa_atexit, vfork, DT_*, আলাদা fnmatch/err, PATH */
static int p17_order[4], p17_n;
static void p17_cxa(void *a) { p17_order[p17_n++] = (int)(long)a; }
static void p17_plain(void) { p17_order[p17_n++] = 9; }
/* সবার আগে নিবন্ধিত → সবার শেষে চলে; ক্রম 9,2,1 হলে কোড 0 */
static void p17_last(void) { _exit(p17_n == 3 && p17_order[0] == 9 && p17_order[1] == 2 && p17_order[2] == 1 ? 0 : 1); }
static void test_phase17a(void)
{
    pid_t pid;
    int st = -1;
    /* সন্তান-প্রসেসে exit()-এর ক্রম: শেষে নিবন্ধিত আগে চলে, atexit আর __cxa_atexit মিশিয়ে */
    pid = fork();
    if (pid == 0) {
        p17_n = 0;
        atexit(p17_last);
        __cxa_atexit(p17_cxa, (void *)1, 0);
        __cxa_atexit(p17_cxa, (void *)2, 0);
        atexit(p17_plain);
        exit(5);
    }
    check(pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0,
          "__cxa_atexit + atexit run at exit, newest first");
    p17_n = 0;
    pid = vfork();
    if (pid == 0) _exit(17);
    check(pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 17,
          "vfork() works (same as fork)");
    check(DT_LNK == 10 && DT_FIFO == 1 && DT_SOCK == 12 && DT_BLK == 6, "dirent DT_* constants");
    check(fnmatch("*.c", "a.c", 0) == 0 && fnmatch("a?[0-9]", "ab7", 0) == 0 &&
          fnmatch("*.c", "a.h", 0) == FNM_NOMATCH, "fnmatch (own object now)");
    check(system("unset PATH; ls / >/dev/null") == 0, "programs still run with no PATH (default list)");
    (void)p17_order;
}

/* ধাপ ১৭খ: GCC-র জন্য IPv6-এর হেডার; কার্নেলে IPv6 নেই — socket() পরিষ্কার ভাবে ব্যর্থ
 * ধাপ ৩৭থ: কার্নেলে IPv6 এল — এখন socket(AF_INET6) চলে (আগের পরীক্ষা: fd < 0 "is refused (no IPv6 yet)");
 * বাকি IPv6 পরীক্ষা test_phase37q-এ */
static void test_phase17b(void)
{
    struct sockaddr_in6 a6;
    int fd;
    memset(&a6, 0, sizeof(a6));
    a6.sin6_family = AF_INET6;
    a6.sin6_addr.s6_addr[15] = 1;
    check(AF_INET6 == 10 && sizeof(struct in6_addr) == 16 && sizeof(a6) == 28 && a6.sin6_addr.s6_addr32[3] != 0,
          "IPv6 types (sockaddr_in6, in6_addr)");
    fd = socket(AF_INET6, SOCK_STREAM, 0);
    check(fd >= 0, "socket(AF_INET6) works (phase 37q - IPv6)");
    if (fd >= 0) close(fd);
}

/* ধাপ ৩৭থ: IPv6 — ঠিকানা লেখা/পড়া, ::1-এ TCP আর UDP, dual-stack (IPv4 ক্লায়েন্ট → ::ffff:127.0.0.1),
 * IPV6_V6ONLY, getaddrinfo, ICMPv6 ping, link-local ঠিকানা */
static void test_phase37q(void)
{
    struct sockaddr_in6 a, from;
    socklen_t al;
    unsigned char b16[16];
    char t[INET6_ADDRSTRLEN], buf[64];
    int ls, c, st, pid, one = 1, v = 0;
    struct addrinfo hints, *res = NULL;

    check(inet_pton(AF_INET6, "2001:db8:0:0:1:0:0:1", b16) == 1 && inet_ntop(AF_INET6, b16, t, sizeof t) &&
          !strcmp(t, "2001:db8::1:0:0:1") && inet_pton(AF_INET6, "1::2::3", b16) == 0 &&
          inet_pton(AF_INET6, "::ffff:10.0.2.15", b16) == 1 && inet_ntop(AF_INET6, b16, t, sizeof t) &&
          !strcmp(t, "::ffff:10.0.2.15"), "ipv6: inet_pton / inet_ntop");
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    check(getaddrinfo("::1", "80", &hints, &res) == 0 && res->ai_family == AF_INET6 &&
          ((struct sockaddr_in6 *)res->ai_addr)->sin6_port == htons(80), "ipv6: getaddrinfo(\"::1\")");
    if (res) freeaddrinfo(res);
    res = NULL;
    check(getaddrinfo("127.0.0.1", NULL, &hints, &res) == 0 && res->ai_family == AF_INET,
          "ipv6: getaddrinfo(AF_UNSPEC) still gives IPv4 first");
    if (res) freeaddrinfo(res);

    ls = socket(AF_INET6, SOCK_STREAM, 0);
    if (ls < 0) { check(0, "ipv6: TCP socket"); return; }
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    memset(&a, 0, sizeof(a));
    a.sin6_family = AF_INET6;
    a.sin6_port = htons(7779);                   /* :: — IPv4 আর IPv6 দুটোই */
    check(bind(ls, (struct sockaddr *)&a, sizeof(a)) == 0 && listen(ls, 4) == 0, "ipv6: bind + listen on [::]:7779");
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        struct sockaddr_in6 d;
        struct sockaddr_in d4;
        int s = socket(AF_INET6, SOCK_STREAM, 0);
        memset(&d, 0, sizeof(d));
        d.sin6_family = AF_INET6;
        d.sin6_port = htons(7779);
        d.sin6_addr = in6addr_loopback;
        if (connect(s, (struct sockaddr *)&d, sizeof(d)) < 0) _exit(1);
        send(s, "ping over tcp6", 14, 0);
        if (recv(s, buf, sizeof(buf), 0) != 14 || memcmp(buf, "PING OVER TCP6", 14)) _exit(2);
        close(s);
        s = socket(AF_INET, SOCK_STREAM, 0);     /* IPv4 ক্লায়েন্ট একই (dual-stack) সার্ভারে */
        memset(&d4, 0, sizeof(d4));
        d4.sin_family = AF_INET;
        d4.sin_port = htons(7779);
        d4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(s, (struct sockaddr *)&d4, sizeof(d4)) < 0) _exit(3);
        send(s, "v4", 2, 0);
        recv(s, buf, sizeof(buf), 0);
        close(s);
        _exit(0);
    }
    al = sizeof(from);
    c = accept(ls, (struct sockaddr *)&from, &al);
    check(c >= 0 && al == sizeof(struct sockaddr_in6) && from.sin6_family == AF_INET6 &&
          IN6_IS_ADDR_LOOPBACK(&from.sin6_addr), "ipv6: accept from ::1");
    if (c >= 0) {
        int n = (int)recv(c, buf, sizeof(buf), 0), i;
        for (i = 0; i < n; i++) buf[i] = (char)toupper((unsigned char)buf[i]);
        send(c, buf, (size_t)(n > 0 ? n : 0), 0);
        close(c);
    }
    al = sizeof(from);
    c = accept(ls, (struct sockaddr *)&from, &al);
    check(c >= 0 && IN6_IS_ADDR_V4MAPPED(&from.sin6_addr) && from.sin6_addr.s6_addr[12] == 127 &&
          inet_ntop(AF_INET6, &from.sin6_addr, t, sizeof t) && !strcmp(t, "::ffff:127.0.0.1"),
          "ipv6: dual-stack - IPv4 client shows as ::ffff:127.0.0.1");
    if (c >= 0) {
        int n = (int)recv(c, buf, sizeof(buf), 0);
        send(c, buf, (size_t)(n > 0 ? n : 0), 0);
        close(c);
    }
    check(waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0, "ipv6: TCP client got the echo back");
    close(ls);

    {
        int u1 = socket(AF_INET6, SOCK_DGRAM, 0), u2 = socket(AF_INET6, SOCK_DGRAM, 0);
        socklen_t vl = sizeof(v);
        struct sockaddr_in6 bb;
        check(setsockopt(u1, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof(one)) == 0 &&
              getsockopt(u1, IPPROTO_IPV6, IPV6_V6ONLY, &v, &vl) == 0 && v == 1, "ipv6: IPV6_V6ONLY");
        memset(&bb, 0, sizeof(bb));
        bb.sin6_family = AF_INET6;
        bb.sin6_port = htons(7780);
        bb.sin6_addr = in6addr_loopback;
        bind(u1, (struct sockaddr *)&bb, sizeof(bb));
        sendto(u2, "udp6", 4, 0, (struct sockaddr *)&bb, sizeof(bb));
        al = sizeof(from);
        check(recvfrom(u1, buf, sizeof(buf), 0, (struct sockaddr *)&from, &al) == 4 && !memcmp(buf, "udp6", 4) &&
              from.sin6_family == AF_INET6 && IN6_IS_ADDR_LOOPBACK(&from.sin6_addr), "ipv6: UDP datagram over ::1");
        al = sizeof(bb);
        check(getsockname(u1, (struct sockaddr *)&bb, &al) == 0 && al == sizeof(bb) && ntohs(bb.sin6_port) == 7780,
              "ipv6: getsockname gives sockaddr_in6");
        close(u1);
        close(u2);
    }
    check(system("ping6 -c 1 ::1 >/dev/null") == 0, "ipv6: ping6 ::1 (ICMPv6 echo)");
    {
        struct rozos_netinfo6 n6;
        int i, ll = 0;
        if (rozos_netinfo6(0, &n6) == 0) {
            for (i = 0; i < n6.naddr; i++) {
                if (n6.addr[i].a[0] == 0xfe && (n6.addr[i].a[1] & 0xc0) == 0x80 && n6.addr[i].state == ROZOS_IP6_PREFERRED) ll = 1;
            }
            check(ll, "ipv6: eth0 has a link-local address (fe80::)");
        }
    }
}

/* ধাপ ৩৮ভ: DHCPv6 — তথ্যের মাপ আগের মতো (পুরোনো প্রোগ্রাম চলে), অবস্থা আর ঠিকানার উৎস ঠিক ঘরে,
 * QEMU-র রাউটার (M/O পতাকা নেই) DHCPv6 চায় না, ifconfig চলে। আসল DHCPv6 আদান-প্রদান হোস্টের নকল রাউটারে দেখা। */
static void test_phase38x_dhcp6(void)
{
    struct rozos_netinfo6 n6;
    int i, ok = 1;
    check(sizeof(struct rozos_netinfo6) == 8 + ROZOS_NET6_ADDRS * 24 + 32, "dhcpv6: IPv6 info keeps its size (old programs still work)");
    if (rozos_netinfo6(0, &n6) == 0) {
        for (i = 0; i < n6.naddr && i < ROZOS_NET6_ADDRS; i++) {
            int ll = n6.addr[i].a[0] == 0xfe && (n6.addr[i].a[1] & 0xc0) == 0x80;
            if (ll && n6.addr[i].origin != 0) ok = 0;
            if (n6.addr[i].origin > ROZOS_IP6_FROM_DHCP6) ok = 0;
        }
        check(ok && n6.dhcp6 <= 7, "dhcpv6: state and address source are reported (link-local is not DHCPv6)");
    }
    check(system("ifconfig eth0 >/dev/null") == 0, "dhcpv6: ifconfig still shows the card");
}

/* ধাপ ৩৮ম: AVRCP absolute volume — /dev/btaudio "absvol 1/0" নেয় (ভুল কমান্ড আগের মতো ফেরত দেয়), ভলিউম বদলায় না।
 * আসল আদান-প্রদান (GetCapabilities, SetAbsoluteVolume, স্পিকারের বোতামে CHANGED) হোস্টে নকল স্পিকারে দেখা। */
static void test_phase38y_absvol(void)
{
    int fd = open("/dev/btaudio", O_WRONLY), a, b, c;
    if (fd < 0) { check(1, "absvol: no /dev/btaudio here (no Bluetooth dongle) - skipped"); return; }
    a = (int)write(fd, "absvol 1", 8);
    b = (int)write(fd, "absvol 0", 8);
    c = (int)write(fd, "nonsense", 8);
    close(fd);
    check(a == 8 && b == 8 && c < 0, "absvol: /dev/btaudio takes \"absvol 1/0\" (volume on the speaker) and still refuses unknown words");
}

/* ধাপ ৩৮য: SAE-H2E — ডোঙ্গল ছাড়া রাউটার নেই, তাই rozwifid-এ H2E আছে কিনা (বাইনারিতে বার্তা)। গণিত (IEEE ভেক্টর) আর
 * পুরো আদান-প্রদান (commit 126, token container, RSNXE, 2/4-এর MIC) হোস্টে rozwifid-এর নিজের কোড দিয়ে দেখা। */
static int bin_has(const char *path, const char *needle)
{
    static char b[65536];
    size_t nl = strlen(needle);
    int fd = open(path, O_RDONLY), found = 0, carry = 0;
    if (fd < 0) return 0;
    for (;;) {
        int r = (int)read(fd, b + carry, sizeof(b) - (size_t)carry), k;
        if (r <= 0) break;
        r += carry;
        for (k = 0; k + (int)nl <= r && !found; k++) if (!memcmp(b + k, needle, nl)) found = 1;
        carry = r >= (int)nl ? (int)nl - 1 : r;
        memmove(b, b + r - carry, (size_t)carry);
    }
    close(fd);
    return found;
}

static void test_phase38z_h2e(void)
{
    check(bin_has("/bin/rozwifid", "SAE Hash to Element u1 P1") && bin_has("/bin/rozwifid", "WPA3 (SAE H2E, protected management)"),
          "wifi: rozwifid knows WPA3 SAE hash-to-element (H2E)");
}

/* ধাপ ৩৯ক: WPA2-Enterprise — ডোঙ্গল/রাউটার নেই, তাই rozwifid-এ PEAP/TTLS আছে কিনা আর wifi-র নতুন অপশন। আসল লগইন
 * (hostapd-এর EAP সার্ভার, PEAP/MSCHAPv2, TTLS/PAP, ভুল পাসওয়ার্ড, সার্টিফিকেট) হোস্টে rozwifid-এর নিজের কোড দিয়ে দেখা। */
static void test_phase39a_ent(void)
{
    char out[2048];
    int fd, n;
    check(bin_has("/bin/rozwifid", "client EAP encryption") && bin_has("/bin/rozwifid", "ttls keying material") &&
          bin_has("/bin/rozwifid", "WPA2-Enterprise (802.1X, CCMP)"), "wifi: rozwifid knows WPA2-Enterprise (PEAP, TTLS)");
    fd = open("/tmp/wifihelp.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) close(fd);
    n = system("wifi help > /tmp/wifihelp.txt 2>&1");
    fd = open("/tmp/wifihelp.txt", O_RDONLY);
    out[0] = 0;
    if (fd >= 0) { int r = (int)read(fd, out, sizeof(out) - 1); if (r > 0) out[r] = 0; close(fd); }
    unlink("/tmp/wifihelp.txt");
    check(n == 0 && strstr(out, "--user USER") && strstr(out, "--ca none|system|FILE.pem"), "wifi: `wifi help` shows the WPA2-Enterprise options");
}

/* ধাপ ৩৯খ: Ed25519 যাচাই — RFC 8032-এর নমুনা ১-৩, বদলানো বার্তা/স্বাক্ষর আর S+L বাতিল, বিল্ডে চাবি আছে,
 * নিজের রিপো চেনা, rozpkg/rozupdate-এ যাচাই আছে */
#include "rozsign.h"
static int sig_vec(const char *pk, const char *msg, const char *sig, int flip_msg, int flip_sig, int add_l)
{
    uint8_t P[32], S[64], M[8];
    int n = (int)strlen(msg) / 2, i, c = 0;
    rzs_unhex(pk, P, 32);
    rzs_unhex(sig, S, 64);
    if (n) rzs_unhex(msg, M, n);
    if (flip_msg && n) M[0] ^= 1;
    if (flip_sig) S[5] ^= 0x10;
    if (add_l) for (i = 0; i < 32; i++) { int v = S[32 + i] + (int)rzs_L[i] + c; S[32 + i] = (uint8_t)v; c = v >> 8; }
    return rozsign_ed25519_verify(S, M, (size_t)n, P);
}

static void test_phase39b_sign(void)
{
    static const char *pk[3] = { "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
                                 "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c",
                                 "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025" };
    static const char *msg[3] = { "", "72", "af82" };
    static const char *sg[3] = {
        "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e065224901555fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
        "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00",
        "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a" };
    const char *badsig = "ed25519 xyz\n";
    int i, good = 1, bad = 1;
    for (i = 0; i < 3; i++) {
        good &= sig_vec(pk[i], msg[i], sg[i], 0, 0, 0) == 0;
        bad &= sig_vec(pk[i], msg[i], sg[i], 1, 0, 0) != 0 || !msg[i][0];
        bad &= sig_vec(pk[i], msg[i], sg[i], 0, 1, 0) != 0;
        bad &= sig_vec(pk[i], msg[i], sg[i], 0, 0, 1) != 0;
    }
    check(good, "sign: Ed25519 accepts the RFC 8032 test signatures");
    check(bad, "sign: Ed25519 refuses a changed message, a changed signature and S+L");
    check(rozsign_nkeys() >= 1 && rozsign_check("x", 1, badsig, strlen(badsig), NULL) == -1,
          "sign: rozOS has its public signing key built in; a damaged .sig is refused");
    check(rozsign_official("https://github.com/lutfehabib23-pixel/rozos-packages/releases/latest/download") &&
          !rozsign_official("https://github.com/someone/rozos-packages/releases/latest/download") &&
          !rozsign_official("/mnt/usb/packages"), "sign: rozOS's own repo needs a signature, others only warn");
    check(bin_has("/bin/rozpkg", "signed by rozOS") && bin_has("/bin/rozpkg", "not signed (no index.txt.sig)") &&
          bin_has("/bin/rozupdate", "the update is not signed (no latest.txt.sig)"),
          "sign: rozpkg and rozupdate check the signatures");
}

/* ধাপ ৩৯গ: RTL8125 — QEMU-তে এই চিপ নেই, তাই শুধু: kernel-এর সোর্সে (/usr/src/rozos) 8125-এর পথ আছে, help বলে।
 * আসল চালু-পথ host-এ নকল-চিপে পরীক্ষিত (8168-এর রেজিস্টার-লেখা আগের সাথে হুবহু এক) */
/* ধাপ ৩৯ঘ: একসাথে একাধিক প্রোগ্রামের শব্দ — একটা প্রোগ্রাম সুর বাজায়: rate হুবহু ফেরত, GETODELAY শুধু নিজের */
static int snd_tone39d(int hz, int ch, double freq, int ms, int *delay_ok)
{
    int fd = open("/dev/dsp", O_WRONLY), v, total, done = 0, n = 0;
    int16_t buf[2400 * 2];
    if (fd < 0) return 1;
    v = AFMT_S16_LE; ioctl(fd, SNDCTL_DSP_SETFMT, &v);
    v = ch; ioctl(fd, SNDCTL_DSP_CHANNELS, &v);
    if (v != ch) { close(fd); return 2; }
    v = hz; ioctl(fd, SNDCTL_DSP_SPEED, &v);
    if (v != hz) { close(fd); return 3; }               /* ৩৯ঘ: যেকোনো rate হুবহু */
    total = hz * ms / 1000;
    while (done < total) {
        int k, c = total - done > hz / 20 ? hz / 20 : total - done;   /* ৫০ ms করে */
        for (k = 0; k < c; k++) {
            int16_t s = (int16_t)(8000 * sin(2 * M_PI * freq * (double)(done + k) / hz));
            buf[k * ch] = s;
            if (ch == 2) buf[k * 2 + 1] = s;
        }
        if (write(fd, buf, (size_t)c * ch * 2) != c * ch * 2) { close(fd); return 4; }
        done += c;
        if (++n % 2 == 0 && n <= 10 && delay_ok && !*delay_ok) {   /* ১০০, ২০০ … ৫০০ ms লেখা হলে: দেরি ≤ নিজের লেখা + ২০০ ms */
            int d = -1;                          /* ধাপ ৪০ভ: পাঁচবার — ভারী চাপে (YouTube) mixer-এর দেরিতে আসা পালায় এক মুহূর্ত বেশি
                                                  * দেখায়; অন্যের শব্দ গোনার ভুল হলে প্রতিবারই বেশি */
            ioctl(fd, SNDCTL_DSP_GETODELAY, &d);
            *delay_ok = d >= 0 && d <= done * ch * 2 + hz * ch * 2 / 5;
        }
    }
    ioctl(fd, SNDCTL_DSP_SYNC, 0);
    close(fd);
    return 0;
}

static void test_phase39d_mix(void)
{
    struct timespec a, b;
    int st = -1, rc, dok = 0;
    long ms;
    pid_t pid;
    check(bin_has("/usr/src/rozos/kernel/drivers/sound/hda.c", "mix_chunk") &&
          bin_has("/usr/src/rozos/kernel/drivers/sound/hda.c", "hda_proc_exit"),
          "sound: the kernel mixes several programs (hda.c mix_chunk, hda_proc_exit)");
    if (access("/dev/dsp", F_OK) != 0) return;   /* কার্ড নেই (সাধারণ QEMU) — বাজানোর পরীক্ষা বাদ */
    clock_gettime(CLOCK_MONOTONIC, &a);
    pid = fork();
    if (pid == 0) _exit(snd_tone39d(22050, 1, 1000.0, 1500, NULL));
    rc = snd_tone39d(48000, 2, 440.0, 1500, &dok);
    if (pid > 0) waitpid(pid, &st, 0);
    clock_gettime(CLOCK_MONOTONIC, &b);
    ms = (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
    check(rc == 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0,
          "sound: two programs play at once (22050 Hz mono + 48000 Hz stereo, rate given back exactly)");
    check(ms < 2700, "sound: they play together, not one after the other (1.5 s each)");
    check(dok, "sound: GETODELAY counts only the program's own sound");
    {   /* প্রোগ্রাম SYNC ছাড়া শেষ — লেখা শব্দ তবুও শেষ পর্যন্ত বাজে (kernel রাখে); প্রোগ্রাম আটকায় না */
        int fd, v, k;
        int16_t t16[44100 / 5];
        clock_gettime(CLOCK_MONOTONIC, &a);
        pid = fork();
        if (pid == 0) {
            fd = open("/dev/dsp", O_WRONLY);
            v = 1; ioctl(fd, SNDCTL_DSP_CHANNELS, &v);
            v = 44100; ioctl(fd, SNDCTL_DSP_SPEED, &v);
            for (k = 0; k < 44100 / 5; k++) t16[k] = (int16_t)(8000 * sin(2 * M_PI * 1500.0 * k / 44100));
            if (fd < 0 || write(fd, t16, sizeof(t16)) != (ssize_t)sizeof(t16)) _exit(1);
            _exit(0);                                /* ২০০ ms, SYNC ছাড়া */
        }
        st = -1;
        if (pid > 0) waitpid(pid, &st, 0);
        clock_gettime(CLOCK_MONOTONIC, &b);
        ms = (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
        check(WIFEXITED(st) && WEXITSTATUS(st) == 0 && ms < 1000, "sound: a program that ends without SYNC does not wait");
        usleep(600000);                              /* বাজা শেষ হোক (পরের পরীক্ষার আগে) */
    }
}

static int file_has(const char *path, const char *a, const char *b);   /* ধাপ ৩৯ঙ: নিচে সংজ্ঞা */

/* ধাপ ৩৯ঙ: জ্যাক চেনা — উৎসে আছে, help-এ লেখা, kmon sound-এ দেখায় (QEMU-র codec জ্যাক বদলায় না) */
static void test_phase39e_jack(void)
{
    check(bin_has("/usr/src/rozos/kernel/drivers/sound/hda.c", "jack_poll") &&
          bin_has("/usr/src/rozos/kernel/drivers/sound/hda.c", "V_GET_SENSE"),
          "sound: headphone jack detection is in the driver (jack_poll, Get Pin Sense)");
    check(file_has("/usr/share/help/sound.txt", "Headphones (0.39.4+)", "speakers turn off"),
          "sound: `help sound` explains headphone jack detection");
}

/* ধাপ ৩৯চ: kernel heap — পেজে হেডার নেই (পেজ-মানচিত্র); বুটের self-test-এ kmalloc(4096) = ১ পেজ ইত্যাদি */
static void test_phase39f_heap(void)
{
    check(bin_has("/usr/src/rozos/kernel/mm/heap.c", "pmap") && bin_has("/usr/src/rozos/kernel/mm/heap.c", "sweep_class"),
          "kernel heap: page map instead of a header in every page; empty pages go back (heap.c)");
    check(file_has("/usr/share/help/kmon.txt", "page map", "4 KiB kmalloc"),
          "kernel heap: `help kmon` explains the page map");
}

/* ধাপ ৩৯ছ: আপডেটের পরে আগের সংস্করণে ফেরা — উৎস, help; এখন কোনো "trial" বা ফেরার চিহ্ন ঝুলে নেই */
static void test_phase39g_rollback(void)
{
    check(bin_has("/bin/init", "going back to the previous rozOS") &&
          bin_has("/bin/init", "after the update - if rozOS does not keep running") &&
          bin_has("/usr/src/rozos/kernel/main.c", "/.rozprevious/bin/init"),
          "rollback: init keeps and puts back the previous version; the kernel's \"rollback\" word");
    check(bin_has("/bin/rozinstall", "rozos-previous.elf") && bin_has("/bin/kinstall", "rozos-previous.elf") &&
          bin_has("/bin/rozupdate", "--rollback"),
          "rollback: rozinstall keeps the previous kernel, kinstall's menu entry, rozupdate --rollback");
    check(file_has("/usr/share/help/rozupdate.txt", "Going back to the previous version", "rozupdate --rollback"),
          "rollback: `help rozupdate` explains going back");
    check(access("/.rozprevious/.ROLLBACK-NOW", F_OK) != 0, "rollback: no going back is pending");
    check(bin_has("/bin/init", "going on with the update that stopped half way") &&
          bin_has("/bin/init", "finishing going back after the power went off") && access("/.rozprevious-old", F_OK) != 0,
          "rollback: a power cut while installing or going back is finished at the next start (0.39.9)");
}

/* ধাপ ৩৯জ: SMEP/SMAP — উৎস; CPU-তে SMAP থাকলেও systest-এর সব কাজ copy-রুটিনের বাইরে ইউজারের মেমরি ছোঁয় না
 * (ছুঁলে kernel লগে "SMAP:" — systest-এর শেষে QEMU-র পরীক্ষায় দেখা হয়) */
static void test_phase39h_smap(void)
{
    check(bin_has("/usr/src/rozos/kernel/arch/x86_64/cpusec.c", "cpusec_smap_fault") &&
          bin_has("/usr/src/rozos/kernel/arch/x86_64/ap_copy.S", "stac") &&
          bin_has("/usr/src/rozos/kernel/arch/x86_64/isr.S", "clac"),
          "cpu protection: SMEP/SMAP in the kernel (cpusec.c; stac/clac around the user copy)");
    check(file_has("/usr/share/help/boot-menu.txt", "smapstrict", "nosmap"),
          "cpu protection: `help boot-menu` explains nosmep / nosmap / smapstrict");
    {   /* ধাপ ৪২ar: strict ডিফল্ট আর KASLR — এই বুটের অবস্থা dmesg-এ, কিন্তু এলোমেলো ঠিকানাটা নয় */
        static char b[262145];
        int fd = open("/dev/kmsg", O_RDONLY), n = 0, r;
        char *s, *k;
        while (fd >= 0 && n < (int)sizeof(b) - 1 && (r = (int)read(fd, b + n, sizeof(b) - 1 - (size_t)n)) > 0) n += r;
        if (fd >= 0) close(fd);
        b[n] = '\0';
        s = strstr(b, "CPU protection: SMEP");
        k = strstr(b, "Kernel address randomisation (KASLR) ");
        if (!s || !k) printf("  (the boot messages are no longer in dmesg - smap/kaslr not checked)\n");
        else {
            char line[160];
            snprintf(line, sizeof(line), "%.*s", (int)strcspn(s, "\n"), s);
            check(strstr(line, "SMAP on (only warns)") == NULL || strstr(b, "smapwarn") != NULL,
                  "smap: strict unless the boot word smapwarn is there (42ar)");
            check(strstr(b, "SMAP: kernel touched user memory") == NULL, "smap: the kernel touched no user memory outside its copy routine since boot");
            snprintf(line, sizeof(line), "%.*s", (int)strcspn(k, "\n"), k);
            printf("  (%s)\n", line);
            check(strstr(line, "(KASLR) on") == NULL || strstr(b, "Kernel virt    : random") != NULL,
                  "kaslr: the random kernel address is not written to the log (42ar)");
        }
    }
    check(bin_has("/bin/kinstall", "randomize_hhdm_base: yes") && bin_has("/bin/kinstall", "(safe: fixed kernel address") &&
          file_has("/usr/share/help/boot-menu.txt", "smapwarn", "KASLR"),
          "kaslr: kinstall writes kaslr: yes and the safe entry; `help boot-menu` explains it (42ar)");
}

/* ধাপ ৩৯ঝ: ASLR — একই প্রোগ্রাম দুবার: স্ট্যাক, brk আর mmap-এর ঠিকানা আলাদা; kernel stack protector-এর উৎস */
static int aslr_probe(char *out, size_t n)
{
    int fds[2], st = -1;
    ssize_t r;
    pid_t pid;
    if (pipe(fds) != 0) return -1;
    pid = fork();
    if (pid == 0) {
        char *const a[] = { "systest", "--aslr-probe", NULL };
        dup2(fds[1], 1);
        close(fds[0]);
        close(fds[1]);
        execv("/bin/systest", a);
        _exit(127);
    }
    close(fds[1]);
    r = read(fds[0], out, n - 1);
    close(fds[0]);
    if (pid > 0) waitpid(pid, &st, 0);
    out[r > 0 ? r : 0] = 0;
    return r > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}

static void test_phase39i_aslr(void)
{
    char a[128], b[128];
    unsigned long s1 = 0, h1 = 0, m1 = 0, s2 = 0, h2 = 0, m2 = 0;
    int ok = aslr_probe(a, sizeof(a)) == 0 && aslr_probe(b, sizeof(b)) == 0 &&
             sscanf(a, "%lx %lx %lx", &s1, &h1, &m1) == 3 && sscanf(b, "%lx %lx %lx", &s2, &h2, &m2) == 3;
    check(ok && s1 != s2 && h1 != h2 && m1 != m2 && s1 > 0x7ffb00000000UL && s1 < 0x7ffffffff000UL,
          "ASLR: the stack, brk and mmap of a program are somewhere else each time it starts");
    check(bin_has("/usr/src/rozos/kernel/lib/stackprot.c", "__stack_chk_fail") &&
          bin_has("/usr/src/rozos/kernel/proc/process.c", "aslr_off"),
          "kernel stack protector and ASLR are in the kernel (stackprot.c, process.c)");
}

/* ---------- ধাপ ৪১ঙ: কার্নেলের বাগ (প্যানিক, ডেটা হারানো, চিরকাল আটকে থাকা) — প্রতিটা আগে ঘটত ---------- */
static void e41_alarm(int sig) { (void)sig; }
static int e41_sock;
static void *e41_reader(void *x) { char b[1]; (void)x; return (void *)(long)recv(e41_sock, b, 1, 0); }
static int run_capture(char *const a[], char *out, size_t n, int *st);
static int e41_tcppair(int port, int *c)
{
    struct sockaddr_in a;
    int l = socket(AF_INET, SOCK_STREAM, 0), one = 1, s;
    *c = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(0x7f000001);
    if (l < 0 || *c < 0 || bind(l, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(l, 4) < 0 ||
        connect(*c, (struct sockaddr *)&a, sizeof(a)) < 0) { if (l >= 0) close(l); return -1; }
    s = accept(l, NULL, NULL);
    close(l);
    return s;
}
static void test_phase41e_bugs(void)
{
    static char big[131072];
    struct sigaction sa, old;
    struct stat s1, s2;
    struct timespec ts;
    int p[2], i, ok, c, s, fd;
    ssize_t n;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = e41_alarm;                   /* আটকালে ৫ সেকেন্ডে EINTR — systest নিজে আটকায় না */
    sigaction(SIGALRM, &sa, &old);

    /* pipe: nonblocking লেখা আর ৬৪ KB-র বেশি পড়া */
    pipe(p);
    write(p[1], big, 1000);
    fcntl(p[1], F_SETFL, O_NONBLOCK);
    alarm(5);
    n = write(p[1], big, 100000);
    ok = n > 0 && n < 100000;
    n = write(p[1], big, 1000);
    alarm(0);
    check(ok && n < 0 && errno == EAGAIN, "pipe: a nonblocking write writes what fits, then EAGAIN (it used to hang)");
    close(p[0]); close(p[1]);
    pipe(p);
    write(p[1], big, 65536);
    alarm(5);
    n = read(p[0], big, sizeof(big));
    alarm(0);
    check(n == 65536, "pipe: reading 128 KiB with 64 KiB inside returns 64 KiB (it used to hang)");
    close(p[0]); close(p[1]);

    /* rename: ফোল্ডার নিজের ভেতরে নয় */
    mkdir("/tmp/e41", 0755);
    close(open("/tmp/e41/data", O_CREAT | O_WRONLY, 0644));
    errno = 0;
    i = rename("/tmp/e41", "/tmp/./e41/b");
    check(i < 0 && errno == EINVAL && stat("/tmp/e41/data", &s1) == 0,
          "rename: a folder cannot be moved into itself through ./ (its files used to vanish)");
    unlink("/tmp/e41/data");
    rmdir("/tmp/e41");

    /* st_dev আর cp a a */
    check(stat("/tmp", &s1) == 0 && stat("/", &s2) == 0 && s1.st_dev != s2.st_dev && s1.st_dev && s2.st_dev,
          "stat: every disk has its own st_dev (it was 1 everywhere)");
    fd = open("/tmp/e41cp", O_CREAT | O_WRONLY | O_TRUNC, 0644);
    write(fd, "hello", 5);
    close(fd);
    {
        char *a[] = { "/bin/cp", "/tmp/e41cp", "/tmp/./e41cp", NULL }, out[256];
        int st;
        run_capture(a, out, sizeof(out), &st);
        check(stat("/tmp/e41cp", &s1) == 0 && s1.st_size == 5, "cp: copying a file onto itself leaves it intact (it used to empty it)");
    }
    unlink("/tmp/e41cp");

    /* open(O_NONBLOCK), ঘড়ি */
    fd = open("/dev/null", O_RDWR | O_NONBLOCK);
    check(fd >= 0 && (fcntl(fd, F_GETFL) & O_NONBLOCK), "open: O_NONBLOCK is kept (F_GETFL used to show 0)");
    if (fd >= 0) close(fd);
    check(clock_gettime(7 /* CLOCK_BOOTTIME */, &ts) == 0 && clock_gettime(4 /* CLOCK_MONOTONIC_RAW */, &ts) == 0 &&
          clock_gettime(5 /* CLOCK_REALTIME_COARSE */, &ts) == 0, "clock_gettime: BOOTTIME, MONOTONIC_RAW and REALTIME_COARSE work");

    /* SIGCHLD উপেক্ষা = zombie নয় */
    {
        struct sigaction ign, prev;
        pid_t q;
        memset(&ign, 0, sizeof(ign));
        ign.sa_handler = SIG_IGN;
        sigaction(SIGCHLD, &ign, &prev);
        for (i = 0; i < 20; i++) if ((q = fork()) == 0) _exit(0);
        usleep(300000);
        errno = 0;
        q = waitpid(-1, NULL, WNOHANG);
        check(q < 0 && errno == ECHILD, "SIGCHLD ignored: ended children leave no zombies (fork stopped working after 240)");
        sigaction(SIGCHLD, &prev, NULL);
    }

    /* Unix socket-এর নাম */
    {
        struct sockaddr_un u, v;
        socklen_t l = sizeof(v);
        int us = socket(AF_UNIX, SOCK_STREAM, 0);
        unlink("/tmp/e41.sock");
        memset(&u, 0, sizeof(u));
        u.sun_family = AF_UNIX;
        strcpy(u.sun_path, "/tmp/e41.sock");
        memset(&v, 0, sizeof(v));
        ok = bind(us, (struct sockaddr *)&u, sizeof(u)) == 0 && getsockname(us, (struct sockaddr *)&v, &l) == 0;
        check(ok && v.sun_family == AF_UNIX && !strcmp(v.sun_path, "/tmp/e41.sock") && getpeername(us, (struct sockaddr *)&v, &l) < 0,
              "getsockname: a Unix socket gives AF_UNIX and its path (it gave AF_INET)");
        close(us);
        unlink("/tmp/e41.sock");
    }

    /* অনেক TCP socket, shutdown-এর পরে প্যানিক নয়, এক socket-এ দুই থ্রেড, accept4(SOCK_NONBLOCK) */
    {
        int t[100], k;
        for (k = 0; k < 100; k++) if ((t[k] = socket(AF_INET, SOCK_STREAM, 0)) < 0) break;
        check(k == 100, "sockets: 100 TCP sockets at once (it stopped at 32)");
        while (k-- > 0) close(t[k]);
    }
    ok = 1;
    for (i = 0; i < 40 && ok; i++) {
        int c2, s2;
        char b[4];
        s = e41_tcppair(7300 + i, &c);
        if (s < 0) { ok = 0; break; }
        send(c, "0123456789", 10, 0);
        usleep(2000);
        shutdown(s, SHUT_RDWR);
        s2 = e41_tcppair(7400 + i, &c2);
        close(s);
        close(c);
        if (s2 < 0) { ok = 0; break; }
        send(c2, "abc", 3, 0);
        alarm(5);
        if (recv(s2, b, 3, 0) != 3) ok = 0;
        alarm(0);
        close(c2);
        close(s2);
    }
    check(ok, "TCP: shutdown with unread data, then close - other connections keep working (the kernel used to panic)");
    s = e41_tcppair(7450, &c);
    if (s >= 0) {
        pthread_t a, b;
        void *ra = NULL, *rb = NULL;
        e41_sock = s;
        pthread_create(&a, NULL, e41_reader, NULL);
        pthread_create(&b, NULL, e41_reader, NULL);
        usleep(300000);
        send(c, "x", 1, 0);
        usleep(300000);
        send(c, "y", 1, 0);
        alarm(5);
        pthread_join(a, &ra);
        pthread_join(b, &rb);
        alarm(0);
        check((long)ra == 1 && (long)rb == 1, "TCP: two threads reading one socket both wake (one used to sleep forever)");
        close(s);
        close(c);
    }
    {
        struct sockaddr_in a;
        int l = socket(AF_INET, SOCK_STREAM, 0), one = 1, cc = socket(AF_INET, SOCK_STREAM, 0), ns;
        char b[4];
        setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        memset(&a, 0, sizeof(a));
        a.sin_family = AF_INET;
        a.sin_port = htons(7460);
        a.sin_addr.s_addr = htonl(0x7f000001);
        bind(l, (struct sockaddr *)&a, sizeof(a));
        listen(l, 2);
        connect(cc, (struct sockaddr *)&a, sizeof(a));
        ns = (int)__syscall6(288 /* accept4 */, l, 0, 0, SOCK_NONBLOCK, 0, 0);
        alarm(5);
        errno = 0;
        n = ns >= 0 ? read(ns, b, sizeof(b)) : 0;
        alarm(0);
        check(ns >= 0 && n < 0 && errno == EAGAIN, "accept4(SOCK_NONBLOCK): the new TCP socket does not block (read used to hang)");
        if (ns >= 0) close(ns);
        close(cc);
        close(l);
    }
    sigaction(SIGALRM, &old, NULL);
}

/* ---------- ধাপ ৪১চ/৪১ছ: libc আর কার্নেলের বাকি বাগ (প্রতিটা আগে ঘটত) ---------- */
static int f41_pipe[2];
static volatile int f41_stop;
static void *f41_fgets(void *x) { char b[8]; FILE *f = fdopen(f41_pipe[0], "r"); (void)x; if (f) fgets(b, sizeof(b), f); return NULL; }
static void *f41_malloc(void *x) { (void)x; while (!f41_stop) free(malloc(100)); return NULL; }
static double f41_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void f41_onalarm(int s) { (void)s; }

/* সন্তানে fn চালানো; ৫ সেকেন্ডে না ফিরলে মেরে ফেলা। ফেরত: exit code, সিগন্যালে মরলে 128 + সিগন্যাল, আটকালে -1 */
static int f41_child(void (*fn)(void))
{
    pid_t c = fork();
    int st, k;
    if (c == 0) { alarm(5); fn(); _exit(0); }
    if (c < 0) return -2;
    for (k = 0; k < 600; k++) {
        if (waitpid(c, &st, WNOHANG) == c) return WIFSIGNALED(st) ? 128 + WTERMSIG(st) : WEXITSTATUS(st);
        usleep(10000);
    }
    kill(c, SIGKILL);
    waitpid(c, &st, 0);
    return -1;
}
/* ধাপ ৪১z: f41_child-এর মতো, কিন্তু নিজের সময়সীমা (secs) — QEMU-তে প্রায় ৫ সেকেন্ড লাগা পরীক্ষা alarm(5)-এ মাঝে মাঝে
 * মারা পড়ত, অথচ যা মাপে তা ঠিক ছিল (munmap: 50000 maps) */
static int f41_child_t(void (*fn)(void), int secs)
{
    pid_t c = fork();
    int st, k;
    if (c == 0) { alarm((unsigned)secs); fn(); _exit(0); }
    if (c < 0) return -2;
    for (k = 0; k < secs * 100 + 100; k++) {
        if (waitpid(c, &st, WNOHANG) == c) return WIFSIGNALED(st) ? 128 + WTERMSIG(st) : WEXITSTATUS(st);
        usleep(10000);
    }
    kill(c, SIGKILL);
    waitpid(c, &st, 0);
    return -1;
}
static void f41_stdio(void) { pthread_t t; pipe(f41_pipe); pthread_create(&t, NULL, f41_fgets, NULL); usleep(200000); printf("%s", ""); fflush(stdout); fprintf(stderr, "%s", ""); _exit(0); }
static void f41_forkm(void)
{
    pthread_t t[3];
    int i, bad = 0;
    for (i = 0; i < 3; i++) pthread_create(&t[i], NULL, f41_malloc, NULL);
    for (i = 0; i < 40; i++) {
        pid_t c = fork();
        int st, k;
        if (c == 0) { free(malloc(50)); _exit(0); }
        for (k = 0; k < 200 && waitpid(c, &st, WNOHANG) != c; k++) usleep(5000);
        if (k == 200) { bad++; kill(c, SIGKILL); waitpid(c, &st, 0); }
    }
    f41_stop = 1;
    _exit(bad ? 1 : 0);
}
static void f41_setvbuf(void) { setvbuf(stderr, NULL, _IOLBF, 0); fprintf(stderr, "%s", ""); }
static void f41_env(void) { setenv("E41", "1", 1); clearenv(); setenv("E41B", "2", 1); _exit(getenv("E41B") && !strcmp(getenv("E41B"), "2") ? 0 : 1); }
static void f41_none(void) { volatile char *q = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); q[0] = 7; mprotect((void *)q, 4096, PROT_NONE); _exit(q[0] == 7 ? 3 : 4); }
static void f41_none2(void) { volatile char *q = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); _exit(q[0] == 0 ? 3 : 4); }

static int f41_dir_drain(const char *dir, int n)   /* n টা ফাইল, পড়তে পড়তে মোছা; ফেরত: কয়টা রয়ে গেল */
{
    char path[128];
    DIR *d;
    struct dirent *e;
    int i, left = 0;
    mkdir(dir, 0755);
    for (i = 0; i < n; i++) { snprintf(path, sizeof(path), "%s/f%04d", dir, i); close(open(path, O_CREAT | O_WRONLY, 0644)); }
    if (!(d = opendir(dir))) return n;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        unlink(path);
    }
    closedir(d);
    if ((d = opendir(dir)) != NULL) {
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.') continue;
            snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
            unlink(path);
            left++;
        }
        closedir(d);
    }
    rmdir(dir);
    return left;
}

static void test_phase41f_more(void)
{
    struct sigaction sa, old;
    char *argv[102], **v;
    int i, r, fd;
    double t;
    long lv;

    /* libc */
    check(f41_child(f41_stdio) == 0, "stdio: printf works while another thread waits in fgets (it used to hang)");
    check(f41_child(f41_forkm) == 0, "fork: children of a program with threads calling malloc do not hang");
    check(f41_child(f41_setvbuf) == 0, "setvbuf(stderr, _IOLBF) then fprintf(stderr) does not crash");
    check(f41_child(f41_env) == 0, "clearenv() then setenv() works (it crashed)");
    errno = 0;
    lv = strtol("-99999999999999999999", NULL, 10);
    check(lv == LONG_MIN && errno == ERANGE, "strtol: a huge negative number gives LONG_MIN and ERANGE (it gave -1)");
    v = malloc(40000 * sizeof(*v));
    if (v) {
        for (i = 0; i < 40000; i++) v[i] = malloc(48);
        t = f41_now();
        for (i = 0; i < 40000; i += 2) free(v[i]);
        t = f41_now() - t;
        for (i = 1; i < 40000; i += 2) free(v[i]);
        free(v);
        check(t < 0.3, "malloc: freeing every second one of 40000 blocks is fast (it took over a second)");
    }
    {
        FILE *fs[100];
        int k;
        for (k = 0; k < 100; k++) if (!(fs[k] = fopen("/etc/hosts", "r"))) break;
        check(k == 100, "stdio: 100 FILEs open at once (it stopped at 29)");
        while (k-- > 0) fclose(fs[k]);
    }
    {
        char b[16] = "";
        FILE *f;
        t = f41_now();
        f = popen("echo one; sleep 2; echo two", "r");
        r = f && fgets(b, sizeof(b), f) && !strcmp(b, "one\n") && f41_now() - t < 1.5;
        if (f) pclose(f);
        check(r, "popen: the first line arrives before the command ends (it waited for the end)");
    }
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = f41_onalarm;
    sigaction(SIGALRM, &sa, &old);
    alarm(1);
    r = (int)sleep(3);
    sigaction(SIGALRM, &old, NULL);
    /* ধাপ ৪১ট: alarm সেকেন্ডের হিসাবে — ব্যস্ত কম্পিউটারে একটু আগে/পরে বাজে, তাই ২ বা ৩ (বা দেরিতে ১); ভুলটা ছিল ০ */
    check(r >= 1 && r <= 3, "sleep: woken by a signal it returns the seconds left (it returned 0)");
    check(access("/etc/hosts", X_OK) < 0 && access("/bin/ls", X_OK) == 0, "access(X_OK): a file without x bits is not executable");
    {
        struct sysinfo si;
        sysinfo(&si);
        lv = (long)((unsigned long long)si.totalram * (si.mem_unit ? si.mem_unit : 1) / 4096);
        check(sysconf(_SC_PHYS_PAGES) == lv, "sysconf(_SC_PHYS_PAGES) is the real memory (it was always 512 MB)");
    }

    /* কার্নেল */
    {
        clock_t c0 = clock();
        usleep(500000);
        check((clock() - c0) * 1000 / CLOCKS_PER_SEC < 200, "clock(): sleeping does not count as CPU time");
    }
    for (i = 0; i < 100; i++) argv[i] = "x";
    argv[0] = "/bin/echo";
    argv[100] = NULL;
    {
        char out[512];
        int st;
        r = run_capture(argv, out, sizeof(out), &st);
        check(r >= 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0, "exec: 100 arguments (it allowed 63)");
    }
    {
        struct sysinfo a, b;
        sysinfo(&a);
        for (i = 0; i < 3000; i++) {
            char *q = mmap(NULL, 2 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
            if (q == MAP_FAILED) break;
            q[0] = 1;
            munmap(q, 2 << 20);
        }
        sysinfo(&b);
        check((long long)a.freeram - (long long)b.freeram < (4LL << 20), "munmap: page tables are given back (3000 x 2 MiB used to lose 12 MiB)");
    }
    r = f41_child(f41_none);
    check(r == 128 + SIGSEGV, "mprotect(PROT_NONE): reading the page gives SIGSEGV (it could be read)");
    r = f41_child(f41_none2);
    check(r == 128 + SIGSEGV, "mmap(PROT_NONE): reading a fresh page gives SIGSEGV");
    check(f41_dir_drain("/tmp/e41dir", 300) == 0 && f41_dir_drain("/home/.st-e41dir", 300) == 0,
          "readdir: deleting files while reading a folder misses none (tmpfs and ext2; half used to stay)");
    fd = open("/tmp/e41lk", O_CREAT | O_RDWR, 0644);
    if (fd >= 0) {
        pid_t c;
        int st;
        struct flock fl;
        flock(fd, LOCK_EX);
        memset(&fl, 0, sizeof(fl));
        fl.l_type = F_WRLCK;
        fcntl(fd, F_SETLK, &fl);
        c = fork();
        if (c == 0) {
            int g = open("/tmp/e41lk", O_RDWR), bad = 0;
            struct flock f2;
            memset(&f2, 0, sizeof(f2));
            f2.l_type = F_WRLCK;
            if (flock(g, LOCK_EX | LOCK_NB) == 0 || errno != EWOULDBLOCK) bad |= 1;
            if (fcntl(g, F_SETLK, &f2) == 0 || errno != EAGAIN) bad |= 2;
            if (fcntl(g, F_GETLK, &f2) < 0 || f2.l_type != F_WRLCK || f2.l_pid != getppid()) bad |= 4;
            _exit(bad);
        }
        waitpid(c, &st, 0);
        check(WIFEXITED(st) && WEXITSTATUS(st) == 0, "locks: flock and fcntl locks stop another process (both used to get them)");
        close(fd);
        fd = open("/tmp/e41lk", O_RDWR);
        c = fork();
        if (c == 0) {
            struct flock f2;
            memset(&f2, 0, sizeof(f2));
            f2.l_type = F_WRLCK;
            _exit(fcntl(fd, F_SETLK, &f2) == 0 ? 0 : 1);
        }
        waitpid(c, &st, 0);
        check(WIFEXITED(st) && WEXITSTATUS(st) == 0, "locks: closing the file gives the lock back");
        close(fd);
        unlink("/tmp/e41lk");
    }
    {
        struct timespec ts[2] = { { 1000, 0 }, { 1000, 0 } };
        struct stat s1, s2;
        close(open("/tmp/e41t", O_CREAT | O_WRONLY, 0644));
        close(open("/home/.st-e41t", O_CREAT | O_WRONLY, 0644));
        r = utimensat(AT_FDCWD, "/tmp/e41t", ts, 0) == 0 && utimensat(AT_FDCWD, "/home/.st-e41t", ts, 0) == 0 &&
            stat("/tmp/e41t", &s1) == 0 && stat("/home/.st-e41t", &s2) == 0 && s1.st_mtime == 1000 && s2.st_mtime == 1000;
        check(r, "utimensat: a file's date can be set (tmpfs and ext2; it failed with ENOSYS)");
        unlink("/tmp/e41t");
        unlink("/home/.st-e41t");
    }
    {
        char cwd[256] = "", keep[256] = "";
        int d = open("/tmp", O_RDONLY);
        getcwd(keep, sizeof(keep));
        r = d >= 0 && fchdir(d) == 0 && getcwd(cwd, sizeof(cwd)) && !strcmp(cwd, "/tmp");
        if (keep[0]) chdir(keep);
        if (d >= 0) close(d);
        check(r, "fchdir: changes to an open folder (it failed with ENOSYS)");
    }
}

/* ---------- ধাপ ৪১জ: কোড পড়ে পাওয়া বাগ (shared futex, ব্যর্থ execve, fsync, settimeofday, localtime) ---------- */
static volatile int g41_alive;
static void *g41_spin(void *x) { (void)x; for (;;) { g41_alive++; usleep(1000); } return NULL; }
static void g41_exec(void)
{
    pthread_t t;
    int before;
    char *av[] = { "nope", NULL };
    pthread_create(&t, NULL, g41_spin, NULL);
    usleep(50000);
    execve("/no/such/program-41g", av, NULL);
    before = g41_alive;
    usleep(100000);
    _exit(g41_alive > before ? 0 : 1);           /* বাকি থ্রেড এখনো চলছে */
}

static void test_phase41g_more(void)
{
    int r;
    /* দুই প্রসেসের ভাগ করা futex */
    {
        volatile int *w = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        pid_t c;
        int st = -1;
        long woke = 0;
        r = 0;
        if (w != MAP_FAILED) {
            *w = 0;
            c = fork();
            if (c == 0) {
                struct timespec ts = { 4, 0 };
                long x = __syscall6(202, (long)w, 0 /* FUTEX_WAIT (shared) */, 0, (long)&ts, 0, 0);
                _exit(x == 0 ? 0 : 1);
            }
            if (c > 0) {
                int k;
                usleep(300000);
                *w = 1;
                for (k = 0; k < 20 && woke == 0; k++) {   /* সন্তান তখনো ঘুমায়নি হলে আবার */
                    woke = __syscall6(202, (long)w, 1 /* FUTEX_WAKE */, 1, 0, 0, 0);
                    if (!woke) usleep(50000);
                }
                waitpid(c, &st, 0);
                r = woke == 1 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
            }
            munmap((void *)w, 4096);
        }
        check(r, "futex: a FUTEX_WAKE in one process wakes a waiter in another on shared memory (it never woke)");
    }
    check(f41_child(g41_exec) == 0, "execve: a failed execve does not kill the program's other threads");
    {
        int fd = open("/tmp/g41.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        r = fd >= 0 && write(fd, "x", 1) == 1 && fsync(fd) == 0;
        if (fd >= 0) close(fd);
        unlink("/tmp/g41.txt");
        check(r, "fsync: a normal write followed by fsync gives 0 (lost writes now give -EIO once)");
    }
    {
        struct timezone bad = { 100000, 0 };
        errno = 0;
        r = settimeofday(NULL, &bad) < 0 && errno == EINVAL && settimeofday(NULL, NULL) == 0;
        check(r, "settimeofday: the kernel takes a time zone (FAT/exFAT times) and refuses a wrong one");
    }
    {
        char *old = getenv("TZ") ? strdup(getenv("TZ")) : NULL;
        time_t now = time(NULL);
        struct tm tm;
        double t;
        int k;
        unsetenv("TZ");
        localtime_r(&now, &tm);
        t = f41_now();
        for (k = 0; k < 20000; k++) localtime_r(&now, &tm);
        t = f41_now() - t;
        if (old) { setenv("TZ", old, 1); free(old); }
        check(t < 1.0, "localtime: 20000 calls are fast (it opened two files every time)");
    }
}

/* ---------- ধাপ ৪১ঝ: rozsh * আর X=1, PTY-তে লেখা আটকায় না, rename-এ পুরোনো ফাইল, vnode cache ---------- */
static void i41_pty(void)
{
    int m, sl, fl, k;
    static char big[65536];
    ssize_t w, tot = 0;
    if (openpty(&m, &sl, NULL, NULL, NULL) < 0) _exit(2);
    fl = fcntl(m, F_GETFL);
    fcntl(m, F_SETFL, fl | O_NONBLOCK);
    memset(big, 'x', sizeof(big));
    for (k = 0; k < 8; k++) {                    /* কেউ পড়ছে না — ভরে গেলে EAGAIN, আটকে থাকা নয় */
        w = write(m, big, sizeof(big));
        if (w < 0) break;
        tot += w;
    }
    _exit(w < 0 && errno == EAGAIN && tot > 0 && tot < (ssize_t)sizeof(big) * 8 ? 0 : 1);
}

static void test_phase41i_more(void)
{
    char out[256];
    int st = -1, r, k;
    {
        char *a[] = { "/bin/sh", "-c", "X=41i; Y=ok; echo $X$Y", NULL };
        r = run_capture(a, out, sizeof(out), &st) >= 0 && !strncmp(out, "41iok", 5);
        check(r, "rozsh: X=1 alone sets a variable (it was 'X=1: not found')");
    }
    mkdir("/tmp/g41i", 0755);
    close(open("/tmp/g41i/a.txt", O_WRONLY | O_CREAT, 0644));
    close(open("/tmp/g41i/b.txt", O_WRONLY | O_CREAT, 0644));
    close(open("/tmp/g41i/c.log", O_WRONLY | O_CREAT, 0644));
    {
        char *a[] = { "/bin/sh", "-c", "cd /tmp/g41i && echo *.txt && echo \"*.txt\" && echo *.zzz && echo ?.log", NULL };
        r = run_capture(a, out, sizeof(out), &st) >= 0 && !strcmp(out, "a.txt b.txt\n*.txt\n*.zzz\nc.log\n");
        check(r, "rozsh: *.txt and ?.log expand (sorted); quoted or unmatched stays as it is");
    }
    unlink("/tmp/g41i/a.txt"); unlink("/tmp/g41i/b.txt"); unlink("/tmp/g41i/c.log"); rmdir("/tmp/g41i");
    check(f41_child(i41_pty) == 0, "pty: a nonblocking master write to a full terminal gives EAGAIN instead of hanging");
    {
        char buf[16];
        int fd, n = 0;
        FILE *f;
        mkdir("/home/.st41i", 0755);
        f = fopen("/home/.st41i/new", "w"); if (f) { fputs("NEW", f); fclose(f); }
        f = fopen("/home/.st41i/old", "w"); if (f) { fputs("OLD", f); fclose(f); }
        fd = open("/home/.st41i/old", O_RDONLY);
        r = rename("/home/.st41i/new", "/home/.st41i/old") == 0 && access("/home/.st41i/new", F_OK) != 0 &&
            read_all("/home/.st41i/old", buf, sizeof(buf)) == 3 && !memcmp(buf, "NEW", 3);
        if (fd >= 0) { n = (int)read(fd, buf, sizeof(buf)); close(fd); }
        r = r && n == 3 && !memcmp(buf, "OLD", 3);
        unlink("/home/.st41i/old");
        rmdir("/home/.st41i");
        check(r, "rename: over an existing ext2 file (name switched in one write; an open old file still reads)");
    }
    {
        char p[64];
        struct stat sb;
        int bad = 0;
        mkdir("/home/.st41v", 0755);
        for (k = 0; k < 4600; k++) {             /* VCACHE_MAX (4096) পেরিয়ে */
            snprintf(p, sizeof(p), "/home/.st41v/f%d", k);
            close(open(p, O_WRONLY | O_CREAT, 0644));
        }
        for (k = 0; k < 4600; k++) {
            snprintf(p, sizeof(p), "/home/.st41v/f%d", k);
            if (stat(p, &sb) != 0 || sb.st_size != 0) bad++;
        }
        for (k = 0; k < 4600; k++) {
            snprintf(p, sizeof(p), "/home/.st41v/f%d", k);
            if (unlink(p) != 0) bad++;
        }
        r = bad == 0 && rmdir("/home/.st41v") == 0;
        check(r, "ext2: 4600 files - unused vnodes leave the cache and come back correctly");
    }
}

/* ---------- ধাপ ৪১ঞ: symlink আর hard link (ext2) ---------- */
static void test_phase41j_links(void)
{
    char buf[256], rp[512];
    struct stat st, ls;
    int r;
    ssize_t n;
    FILE *f;
    const char *D = "/home/.st41j";
    mkdir(D, 0755);
    mkdir("/home/.st41j/dir", 0755);
    f = fopen("/home/.st41j/dir/t.txt", "w"); if (f) { fputs("TARGET", f); fclose(f); }
    r = symlink("dir/t.txt", "/home/.st41j/l1") == 0;
    n = readlink("/home/.st41j/l1", buf, sizeof(buf));
    r = r && n == 9 && !memcmp(buf, "dir/t.txt", 9);
    r = r && lstat("/home/.st41j/l1", &ls) == 0 && S_ISLNK(ls.st_mode) && ls.st_size == 9 &&
        stat("/home/.st41j/l1", &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 6;
    r = r && read_all("/home/.st41j/l1", buf, sizeof(buf)) == 6 && !memcmp(buf, "TARGET", 6);
    check(r, "symlink: a relative link reads its target; readlink and lstat see the link itself");
    r = symlink("/home/.st41j/dir", "/home/.st41j/dl") == 0 && read_all("/home/.st41j/dl/t.txt", buf, sizeof(buf)) == 6 &&
        realpath("/home/.st41j/dl/t.txt", rp) && !strcmp(rp, "/home/.st41j/dir/t.txt");
    check(r, "symlink: a link to a folder works in the middle of a path; realpath follows it");
    {
        char lng[200];
        memset(lng, 'x', sizeof(lng));
        memcpy(lng, "/home/.st41j/dir/", 17);
        lng[150] = '\0';                         /* ৬০ বাইটের বেশি — ডেটা-ব্লকে */
        r = symlink(lng, "/home/.st41j/long") == 0 && readlink("/home/.st41j/long", buf, sizeof(buf)) == 150 &&
            !memcmp(buf, lng, 150);
        check(r, "symlink: a long target (150 bytes, kept in a data block) reads back");
    }
    errno = 0;
    r = symlink("lb", "/home/.st41j/la") == 0 && symlink("la", "/home/.st41j/lb") == 0 &&
        open("/home/.st41j/la", O_RDONLY) < 0 && errno == ELOOP;
    check(r, "symlink: links pointing at each other give ELOOP instead of hanging");
    errno = 0;
    r = symlink("nowhere", "/home/.st41j/dang") == 0 && stat("/home/.st41j/dang", &st) < 0 && errno == ENOENT &&
        lstat("/home/.st41j/dang", &ls) == 0 && S_ISLNK(ls.st_mode);
    check(r, "symlink: a dangling link - stat ENOENT, lstat sees it");
    {
        char *a[] = { "/bin/rm", "-r", "/home/.st41j/dl", NULL };
        int st2 = -1;
        r = run_capture(a, buf, sizeof(buf), &st2) >= 0 && lstat("/home/.st41j/dl", &ls) < 0 &&
            access("/home/.st41j/dir/t.txt", F_OK) == 0;
        check(r, "rm -r on a link to a folder removes only the link, not the files inside");
    }
    {
        char *a[] = { "/bin/ls", "-l", "/home/.st41j", NULL };
        int st2 = -1;
        r = run_capture(a, rp, sizeof(rp), &st2) >= 0 && strstr(rp, "l1 -> dir/t.txt") != NULL;
        check(r, "ls -l shows 'name -> target'");
    }
    {
        char *a[] = { "/bin/ln", "-s", "dir", "/home/.st41j/viacmd", NULL };
        int st2 = -1;
        r = run_capture(a, buf, sizeof(buf), &st2) >= 0 && readlink("/home/.st41j/viacmd", buf, sizeof(buf)) == 3;
        check(r, "ln -s from the shell");
    }
    /* hard link */
    r = link("/home/.st41j/dir/t.txt", "/home/.st41j/hard") == 0 && stat("/home/.st41j/hard", &st) == 0 &&
        st.st_nlink == 2 && stat("/home/.st41j/dir/t.txt", &ls) == 0 && ls.st_ino == st.st_ino;
    f = fopen("/home/.st41j/hard", "a"); if (f) { fputs("+", f); fclose(f); }
    r = r && read_all("/home/.st41j/dir/t.txt", buf, sizeof(buf)) == 7;
    r = r && unlink("/home/.st41j/dir/t.txt") == 0 && read_all("/home/.st41j/hard", buf, sizeof(buf)) == 7 &&
        stat("/home/.st41j/hard", &st) == 0 && st.st_nlink == 1;
    check(r, "link: a second name for the same file; the data stays until the last name goes");
    errno = 0;
    r = link("/home/.st41j/dir", "/home/.st41j/dirlink") < 0 && errno == EPERM;
    errno = 0;
    r = r && symlink("x", "/dev/.st41j-link") < 0 && errno == EPERM;   /* ধাপ ৪১ট: /tmp-এ এখন আছে, /dev-এ নেই */
    check(r, "link: no hard link to a folder; no links where the file system has none (EPERM)");
    unlink("/home/.st41j/hard"); unlink("/home/.st41j/l1"); unlink("/home/.st41j/long");
    unlink("/home/.st41j/la"); unlink("/home/.st41j/lb"); unlink("/home/.st41j/dang"); unlink("/home/.st41j/viacmd");
    rmdir("/home/.st41j/dir");
    check(rmdir(D) == 0, "links: everything removed again (no leftovers)");
}

/* ---------- ধাপ ৪১ট: ptleak-এর বাকিটা, /tmp-এ link, rozsh-এ $(...) আর for ---------- */
static void k41_ptleak(void)
{
    struct sysinfo a, b;
    int i;
    sysinfo(&a);
    for (i = 0; i < 50000; i++) {                /* প্রতিবার নতুন ঠিকানা — ~১০০ GB পেরোয় */
        char *q = mmap(NULL, 2 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (q == MAP_FAILED) _exit(2);
        q[0] = 1;
        munmap(q, 2 << 20);
    }
    sysinfo(&b);
    _exit((long)(a.freeram - b.freeram) * (long)(a.mem_unit ? a.mem_unit : 1) < 128 * 1024 ? 0 : 1);
}

static void test_phase41k_more(void)
{
    char out[256], buf[64];
    int st = -1, r;
    struct stat sb;
    ssize_t n;
    check(f41_child_t(k41_ptleak, 30) == 0, "munmap: 50000 maps of 2 MiB keep no page directories (it was ~400 KB)");   /* ধাপ ৪১z: ৩০ s */
    {
        FILE *f = fopen("/tmp/.k41t", "w");
        if (f) { fputs("TMP", f); fclose(f); }
        r = symlink(".k41t", "/tmp/.k41l") == 0 && read_all("/tmp/.k41l", buf, sizeof(buf)) == 3 &&
            (n = readlink("/tmp/.k41l", buf, sizeof(buf))) == 5 && lstat("/tmp/.k41l", &sb) == 0 && S_ISLNK(sb.st_mode);
        r = r && link("/tmp/.k41t", "/tmp/.k41h") == 0 && stat("/tmp/.k41t", &sb) == 0 && sb.st_nlink == 2 &&
            unlink("/tmp/.k41t") == 0 && read_all("/tmp/.k41h", buf, sizeof(buf)) == 3;
        errno = 0;
        r = r && stat("/tmp/.k41l", &sb) < 0 && errno == ENOENT;   /* লক্ষ্য গেছে — ঝুলন্ত */
        unlink("/tmp/.k41l");
        unlink("/tmp/.k41h");
        check(r, "/tmp: symlink and hard link work (it gave EPERM)");
    }
    {
        char *a[] = { "/bin/sh", "-c", "echo a$(echo b c)d; X=\"$(echo 'p   q')\"; echo \"$X\"; echo `echo bq`", NULL };
        r = run_capture(a, out, sizeof(out), &st) >= 0 && !strcmp(out, "ab cd\np   q\nbq\n");
        check(r, "rozsh: $(...) and `...` put a command's output into the line");
    }
    {
        char *a[] = { "/bin/sh", "-c", "for i in 1 2; do for j in x y; do echo $i$j; done; done; echo end", NULL };
        r = run_capture(a, out, sizeof(out), &st) >= 0 && !strcmp(out, "1x\n1y\n2x\n2y\nend\n");
        check(r, "rozsh: for loops (one inside another)");
    }
    {
        char *a[] = { "/bin/sh", "-c", "for w in $(echo u v)\ndo\n  echo =$w=\ndone\nfalse && for z in 1; do echo no; done; echo ok", NULL };
        r = run_capture(a, out, sizeof(out), &st) >= 0 && !strcmp(out, "=u=\n=v=\nok\n");
        check(r, "rozsh: a for over several lines, over $(...); skipped after a failed &&");
    }
}

/* ধাপ ৪১ঠ: পুরোনো rozOS-এ x বিট ছাড়া বসানো প্রোগ্রাম — rozpkg fix-modes শুধু আসল প্রোগ্রামে x বসায় */
static void test_phase41l_modes(void)
{
    char out[512];
    int st = -1, r, fd;
    struct stat a, b;
    FILE *f;
    mkdir("/home/.st41l", 0755);
    mkdir("/home/.st41l/usr", 0755);
    mkdir("/home/.st41l/usr/bin", 0755);
    fd = open("/home/.st41l/usr/bin/prog", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { (void)!write(fd, "\177ELF\2\1\1", 7); close(fd); }
    fd = open("/home/.st41l/usr/bin/notes", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { (void)!write(fd, "just text\n", 10); close(fd); }
    chmod("/home/.st41l/usr/bin/prog", 0644);
    chmod("/home/.st41l/usr/bin/notes", 0644);
    f = fopen("/var/lib/rozpkg/installed/zz-st41l.list", "w");
    if (f) { fputs("usr/\nusr/bin/\nusr/bin/prog\nusr/bin/notes\n", f); fclose(f); }
    {
        char *av[] = { "/bin/rozpkg", "-r", "/home/.st41l", "fix-modes", NULL };
        r = run_capture(av, out, sizeof(out), &st) >= 0 && st == 0;
    }
    r = r && stat("/home/.st41l/usr/bin/prog", &a) == 0 && (a.st_mode & 0777) == 0755 &&
        stat("/home/.st41l/usr/bin/notes", &b) == 0 && (b.st_mode & 0777) == 0644 &&
        access("/home/.st41l/usr/bin/prog", X_OK) == 0 && strstr(out, "+x /usr/bin/prog") != NULL;
    unlink("/var/lib/rozpkg/installed/zz-st41l.list");
    unlink("/home/.st41l/usr/bin/prog");
    unlink("/home/.st41l/usr/bin/notes");
    rmdir("/home/.st41l/usr/bin");
    rmdir("/home/.st41l/usr");
    rmdir("/home/.st41l");
    check(r, "rozpkg fix-modes: an installed program without the x bit gets it back (text files do not)");
}




/* ধাপ ৪১ঘ: Modern-এর Start-এ rozOS-এর লোগো (চার খোপ নয়) আর ডিফল্ট ওয়ালপেপার */
static void test_phase41d_look(void)
{
    struct stat st;
    check(bin_has("/usr/src/gfx/rozwm.c", "draw_start_logo") && bin_has("/usr/src/gfx/rozwm.c", "slogo_inside"),
          "Start: the modern taskbar draws the rozOS logo");
    check(stat("/usr/share/images/rozos-wallpaper.jpg", &st) == 0 && st.st_size > 50000,
          "wallpaper: the rozOS wallpaper is installed");
}

/* ধাপ ৪১ক: উপরের বারে আপডেটের অবস্থা — rozupdate /tmp/.rozupdate-status লেখে, rozwm "rozOS"-এর পাশে আঁকে */
static void test_phase41a_updbar(void)
{
    char line[256], st[16] = "";
    FILE *f;
    check(bin_has("/usr/src/gfx/rozwm.c", "upd_tick") && bin_has("/usr/src/gfx/rozwm.c", "checking for rozOS update") &&
          bin_has("/usr/src/gfx/rozupdate.c", "status_set(\"progress\""),
          "update bar: rozwm draws the update state next to rozOS, rozupdate writes it (checking, downloaded N%...)");
    f = fopen("/tmp/.rozupdate-status", "r");
    if (!f) { printf("systest:   (no update state yet - automatic check off, or no network)\n"); return; }
    if (!fgets(line, sizeof(line), f)) line[0] = 0;
    fclose(f);
    sscanf(line, "%15s", st);
    check(!strcmp(st, "checking") || !strcmp(st, "none") || !strcmp(st, "failed") || !strcmp(st, "found") ||
          !strcmp(st, "downloading") || !strcmp(st, "progress") || !strcmp(st, "verifying") || !strcmp(st, "ready") ||
          !strcmp(st, "available") || !strcmp(st, "nospace") || !strcmp(st, "hide"),
          "update bar: the update check after the network came up wrote a known state");
}

/* ধাপ ৪০য: বড় ফাইল লেখার সময় (আপডেট নামানো) মাউস পড়া আটকায় না — /dev/mouse vfs_lock ছাড়া */
static void test_phase40z_input(void)
{
    static char blk[1 << 20];
    uint64_t worst = 0, t0, t1;
    int i, fd, st = 0, reads = 0;
    pid_t pid;
    struct mouse_event { int32_t x, y, dx, dy; uint8_t b[8]; } ev[4];
    fd = open("/dev/mouse", O_RDONLY);
    if (fd < 0) { check(0, "input: /dev/mouse opens"); return; }
    fcntl(fd, F_SETFL, O_NONBLOCK);              /* open()-এর O_NONBLOCK ডিভাইসে এখনো থাকে না — fcntl দিয়ে */
    while (read(fd, ev, sizeof(ev)) > 0) { }       /* পুরোনো ঘটনা ফেলে দেওয়া */
    memset(blk, 0x5a, sizeof(blk));
    fflush(stdout);
    pid = fork();
    if (pid == 0) {                              /* লেখক: 24 MiB, প্রতি 4 MiB-এ fsync (rozupdate-এর মতো) */
        int w = open("/home/zz-input-big", O_WRONLY | O_CREAT | O_TRUNC, 0644), k;
        uint64_t w0 = rozos_now_ms();
        /* ধাপ ৪১ঠ: দ্রুত ডিস্কে ২৪ MiB মাপ শুরুর (২০০ ms) আগেই শেষ হতো — কমপক্ষে ১ সেকেন্ড, একই ২৪ MiB-এ আবার */
        for (k = 0; w >= 0 && (k < 24 || rozos_now_ms() - w0 < 1000); k++) {
            if (k && k % 24 == 0) lseek(w, 0, SEEK_SET);
            if (write(w, blk, sizeof(blk)) != (ssize_t)sizeof(blk)) break;
            if (k % 4 == 3) fsync(w);
        }
        if (w >= 0) close(w);
        _exit(0);
    }
    usleep(200000);
    for (i = 0; i < 400 && waitpid(pid, &st, WNOHANG) == 0; i++) {
        t0 = rozos_now_ms();
        (void)read(fd, ev, sizeof(ev));
        t1 = rozos_now_ms();
        if (t1 - t0 > worst) worst = t1 - t0;
        reads++;
        usleep(5000);
    }
    waitpid(pid, &st, 0);
    close(fd);
    unlink("/home/zz-input-big");
    printf("systest:   (mouse reads while writing a big file: %d, longest %llu ms)\n", reads, (unsigned long long)worst);
    check(reads > 5 && worst < 10, "input: reading the mouse does not wait for a big file being written (update download)");
}

/* ধাপ ৪০ভ: static-pie — /bin-এর static প্রোগ্রাম ET_DYN, কোড প্রতিবার অন্য জায়গায়, relocation ঠিক */
static int elf_type_of(const char *path)
{
    unsigned char h[18];
    int fd = open(path, O_RDONLY), ok;
    if (fd < 0) return -1;
    ok = read(fd, h, sizeof(h)) == (ssize_t)sizeof(h) && h[0] == 0x7f && h[1] == 'E';
    close(fd);
    return ok ? h[16] | (h[17] << 8) : -1;
}

int main(int argc, char **argv);
static int run_capture(char *const a[], char *out, size_t n, int *st);
static const char *pie_words[] = { "zero", "one", "two" };     /* ঠিকানার টেবিল — RELATIVE relocation লাগে */
static int pie_add(int a, int b) { return a + b; }
static int pie_mul(int a, int b) { return a * b; }
static int (*const pie_ops[])(int, int) = { pie_add, pie_mul };

static void test_phase40x_pie(void)
{
    char a[160], b[160], out[512];
    unsigned long s1, h1, m1, c1 = 0, s2, h2, m2, c2 = 0;
    char *const ldd_sh[] = { "/bin/ldd", "/bin/rozsh", NULL };
    int ok, st = -1;
    check(elf_type_of("/bin/rozsh") == 3 && elf_type_of("/bin/init") == 3 && elf_type_of("/bin/systest") == 3 &&
          elf_type_of("/bin/files") == 2 && elf_type_of("/usr/lib/rozos-tests/dyntest") != 3,
          "static-pie: /bin's static programs are position-independent (ET_DYN), dynamic apps are not");
    ok = aslr_probe(a, sizeof(a)) == 0 && aslr_probe(b, sizeof(b)) == 0 &&
         sscanf(a, "%lx %lx %lx %lx", &s1, &h1, &m1, &c1) == 4 && sscanf(b, "%lx %lx %lx %lx", &s2, &h2, &m2, &c2) == 4;
    check(ok && c1 != c2 && (c1 >> 12) != 0x400 && c1 > 0x1000000UL,
          "static-pie: a program's code is somewhere else each time it starts (not at 0x400000)");
    check(!strcmp(pie_words[2], "two") && pie_ops[1](6, 7) == 42 && pie_ops[0](40, 2) == 42 && getauxval(AT_ENTRY) &&
          (uintptr_t)&main - (uintptr_t)getauxval(AT_ENTRY) + (16u << 20) < (32u << 20),   /* main প্রবেশ-বিন্দুর কাছেই */
          "static-pie: tables of strings and functions are relocated by crt0 before main");
    run_capture(ldd_sh, out, sizeof(out), &st);
    check(strstr(out, "not a dynamic executable") && strstr(out, "static-pie"), "static-pie: ldd says so for /bin/rozsh");
}

/* ধাপ ৩৯ট: প্রোগ্রামের stack protector — অ্যারের সীমা পেরিয়ে লিখলে বার্তা দিয়ে SIGABRT; guard প্রতিবার আলাদা */
__attribute__((noinline)) void smash_probe(int n)
{
    char b[16];
    memset(b, 0x41, (size_t)n);
    __asm__ __volatile__("" : : "r"(b) : "memory");
}

static int run_capture(char *const a[], char *out, size_t n, int *st)
{
    int fds[2];
    ssize_t r, got = 0;
    pid_t pid;
    if (pipe(fds) != 0) return -1;
    pid = fork();
    if (pid == 0) {
        dup2(fds[1], 1);
        dup2(fds[1], 2);
        close(fds[0]);
        close(fds[1]);
        execv(a[0], a);
        _exit(127);
    }
    close(fds[1]);
    while ((size_t)got < n - 1 && (r = read(fds[0], out + got, n - 1 - (size_t)got)) > 0) got += r;
    close(fds[0]);
    out[got] = 0;
    *st = -1;
    if (pid > 0) waitpid(pid, st, 0);
    return 0;
}

static void test_phase39k_ssp(void)
{
    char out[256], g1[64], g2[64];
    int st = -1;
    unsigned long a = 0, b = 0;
    char *const smash[] = { "/bin/systest", "--smash-probe", NULL };
    char *const guard[] = { "/bin/systest", "--smash-probe", "guard", NULL };
    run_capture(smash, out, sizeof(out), &st);
    check(WIFSIGNALED(st) && WTERMSIG(st) == SIGABRT && strstr(out, "stack smashing detected"),
          "stack protector: a program that writes past its array stops (SIGABRT, \"stack smashing detected\")");
    run_capture(guard, g1, sizeof(g1), &st);
    run_capture(guard, g2, sizeof(g2), &st);
    sscanf(g1, "%lx", &a);
    sscanf(g2, "%lx", &b);
    check(a && b && a != b && !(a & 0xFF) && !(b & 0xFF),
          "stack protector: the guard is random in every program start (from AT_RANDOM), its low byte 0");
    check(bin_has("/usr/lib/libc.a", "__stack_chk_guard") && bin_has("/usr/lib/libc.so", "__stack_chk_fail"),
          "stack protector: libc.a and libc.so have __stack_chk_guard / __stack_chk_fail (tcc and gcc programs link)");
}

/* ধাপ ৪০ঘ: প্রতি থ্রেডের signal mask, pthread_kill শুধু সেই থ্রেডে, kill() বন্ধ-না-রাখা থ্রেডে, ফল্ট নিজের থ্রেডে */
static volatile pid_t tm_handler_tid, tm_thread_tid;
static volatile int tm_hits, tm_go, tm_done, tm_inherited, tm_waited;
static volatile uintptr_t tm_fault_addr;
static sigjmp_buf tm_jb;

static void tm_handler(int sig) { (void)sig; tm_handler_tid = gettid(); tm_hits++; }
static void tm_segv(int sig, siginfo_t *si, void *uc)
{
    (void)sig; (void)uc;
    tm_fault_addr = (uintptr_t)si->si_addr;
    tm_handler_tid = gettid();
    siglongjmp(tm_jb, 1);
}

static void *tm_thread(void *arg)
{
    sigset_t cur, s;
    int mode = (int)(intptr_t)arg, sig = 0;
    tm_thread_tid = gettid();
    pthread_sigmask(SIG_SETMASK, NULL, &cur);
    tm_inherited = sigismember(&cur, SIGUSR1) == 1;          /* মা-থ্রেডের mask পেয়েছে */
    if (mode == 0) {                                          /* নিজে খুলে অপেক্ষা: pthread_kill / kill() এখানে আসবে */
        sigemptyset(&s);
        sigaddset(&s, SIGUSR1);
        sigaddset(&s, SIGUSR2);
        pthread_sigmask(SIG_UNBLOCK, &s, NULL);
        tm_go = 1;
        while (!tm_done) usleep(2000);
    } else if (mode == 1) {                                   /* নিজের ফল্ট নিজে ধরা */
        static volatile uintptr_t bad = 0x10;               /* কম্পাইলার যেন ধরে না ফেলে */
        if (sigsetjmp(tm_jb, 1) == 0) *(volatile int *)bad = 1;
        tm_go = 1;
    } else {                                                  /* সবাই বন্ধ রাখে — sigwait এই থ্রেডে */
        sigemptyset(&s);
        sigaddset(&s, SIGUSR2);
        tm_go = 1;
        if (sigwait(&s, &sig) == 0 && sig == SIGUSR2) tm_waited = 1;
    }
    return NULL;
}

/* ধাপ ৪০ঙ: প্রোগ্রামটা pty-তে চালিয়ে ধাপে ধাপে কী পাঠানো (প্রথমবার কিছু লেখা পর্যন্ত অপেক্ষা);
 * ফেরত exit status, সময়ে শেষ না হলে -1 */
static void pty_drain(int m, int ms)
{
    struct pollfd p;
    char b[512];
    int left = ms;
    while (left > 0) {
        p.fd = m; p.events = POLLIN; p.revents = 0;
        if (poll(&p, 1, 50) > 0) { if (read(m, b, sizeof(b)) <= 0) return; }
        left -= 50;
    }
}

static int pty_drive(char *const argv[], const char *const *steps, int nsteps)
{
    int m = -1, sl = -1, st = 0, i, tries;
    struct winsize ws;
    pid_t pid;
    ws.ws_row = 24; ws.ws_col = 80; ws.ws_xpixel = ws.ws_ypixel = 0;
    if (openpty(&m, &sl, NULL, NULL, &ws) < 0) return -1;
    pid = fork();
    if (pid == 0) {
        setsid();
        ioctl(sl, TIOCSCTTY, 0);
        dup2(sl, 0); dup2(sl, 1); dup2(sl, 2);
        close(m);
        if (sl > 2) close(sl);
        execv(argv[0], argv);
        _exit(127);
    }
    close(sl);
    for (tries = 0; tries < 60; tries++) {             /* প্রথম লেখা (prompt/পর্দা) — ৩ সেকেন্ড পর্যন্ত */
        struct pollfd p;
        p.fd = m; p.events = POLLIN; p.revents = 0;
        if (poll(&p, 1, 50) > 0) break;
    }
    pty_drain(m, 300);
    for (i = 0; i < nsteps; i++) {
        write(m, steps[i], strlen(steps[i]));
        pty_drain(m, 400);
    }
    for (tries = 0; tries < 100; tries++) {            /* শেষ হওয়া — ৫ সেকেন্ড পর্যন্ত */
        if (waitpid(pid, &st, WNOHANG) == pid) { close(m); return WIFEXITED(st) ? WEXITSTATUS(st) : -1; }
        pty_drain(m, 50);
    }
    kill(pid, SIGKILL);
    waitpid(pid, &st, 0);
    close(m);
    return -1;
}

static int file_is(const char *path, const char *want)
{
    char b[256];
    int fd = open(path, O_RDONLY), n;
    if (fd < 0) return 0;
    n = (int)read(fd, b, sizeof(b) - 1);
    close(fd);
    if (n < 0) return 0;
    b[n] = '\0';
    return !strcmp(b, want);
}

/* ধাপ ৪০ঙ: টার্মিনালে বাংলা — rozsh আর edit এক অক্ষর/যুক্তাক্ষর ধরে কার্সর ও মোছা */
static void test_phase40e_bangla(void)
{
    char *sh[] = { "/bin/rozsh", NULL };
    char *ed[] = { "/bin/edit", "/tmp/.st-bn-edit.txt", NULL };
    const char *s1[] = { "echo \xe0\xa6\x95\xe0\xa6\x96\b > /tmp/.st-bn1\n", "exit\n" };          /* কখ ⌫ */
    const char *s2[] = { "echo \xe0\xa6\x86\xe0\xa6\xae\xe0\xa6\xbf\x1b[D\x1b[3~ > /tmp/.st-bn2\n", "exit\n" };  /* আমি ← Del */
    /* কিছু আম: → (কি একসাথে), Del (ছু একসাথে), End, ⌫ (শুধু ম), ক টাইপ, ^S, ^Q */
    const char *s3[] = { "\x1b[C", "\x1b[3~", "\x1b[F", "\b", "\xe0\xa6\x95", "\x13", "\x11" };
    int fd, r;

    unlink("/tmp/.st-bn1");
    r = pty_drive(sh, s1, 2);
    check(r == 0 && file_is("/tmp/.st-bn1", "\xe0\xa6\x95\n"), "rozsh: Backspace deletes a whole Bengali letter (UTF-8)");
    unlink("/tmp/.st-bn2");
    r = pty_drive(sh, s2, 2);
    check(r == 0 && file_is("/tmp/.st-bn2", "\xe0\xa6\x86\xe0\xa6\xae\n"), "rozsh: Left/Delete move by Bengali letters");

    fd = open("/tmp/.st-bn-edit.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        const char *t = "\xe0\xa6\x95\xe0\xa6\xbf\xe0\xa6\x9b\xe0\xa7\x81 \xe0\xa6\x86\xe0\xa6\xae\n";   /* কিছু আম */
        write(fd, t, strlen(t));
        close(fd);
    }
    r = pty_drive(ed, s3, 7);
    check(r == 0 && file_is("/tmp/.st-bn-edit.txt",
                            "\xe0\xa6\x95\xe0\xa6\xbf \xe0\xa6\x86\xe0\xa6\x95\n"),   /* কি আক */
          "edit: Right/Delete by conjunct, Backspace by letter, UTF-8 typing, saved bytes");
    unlink("/tmp/.st-bn1");
    unlink("/tmp/.st-bn2");
    unlink("/tmp/.st-bn-edit.txt");
}

static void test_phase40d_sigmask(void)
{
    struct sigaction sa, o1, o2, o3;
    sigset_t s, old, cur;
    pthread_t th;
    int i, ok;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = tm_handler;
    sigaction(SIGUSR1, &sa, &o1);
    sigaction(SIGUSR2, &sa, &o2);
    sigemptyset(&s);
    sigaddset(&s, SIGUSR1);
    sigaddset(&s, SIGUSR2);
    pthread_sigmask(SIG_BLOCK, &s, &old);                     /* মূল থ্রেড দুটোই বন্ধ রাখে */

    tm_go = tm_done = tm_hits = 0; tm_handler_tid = 0;
    ok = pthread_create(&th, NULL, tm_thread, (void *)0) == 0;
    for (i = 0; ok && !tm_go && i < 500; i++) usleep(2000);
    pthread_sigmask(SIG_SETMASK, NULL, &cur);
    check(ok && tm_go && tm_inherited && sigismember(&cur, SIGUSR1) == 1,
          "sigmask: a new thread gets its creator's mask, and unblocking in it leaves the main thread's mask alone");
    tm_hits = 0;
    pthread_kill(th, SIGUSR1);
    for (i = 0; tm_hits < 1 && i < 500; i++) usleep(2000);
    check(tm_hits == 1 && tm_handler_tid == tm_thread_tid, "sigmask: pthread_kill reaches that thread only (its handler ran there)");
    tm_hits = 0; tm_handler_tid = 0;
    kill(getpid(), SIGUSR2);                                  /* প্রসেসকে — মূল থ্রেড বন্ধ রাখে, থ্রেড রাখে না */
    for (i = 0; tm_hits < 1 && i < 500; i++) usleep(2000);
    check(tm_hits == 1 && tm_handler_tid == tm_thread_tid, "sigmask: kill() to the process goes to the thread that does not block it");
    tm_done = 1;
    pthread_join(th, NULL);

    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = tm_segv;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, &o3);
    tm_go = 0; tm_fault_addr = 0; tm_handler_tid = 0;
    ok = pthread_create(&th, NULL, tm_thread, (void *)1) == 0 && pthread_join(th, NULL) == 0;
    check(ok && tm_go && tm_fault_addr == 0x10 && tm_handler_tid == tm_thread_tid,
          "sigmask: a fault in a thread is handled in that thread, with its own fault address");
    sigaction(SIGSEGV, &o3, NULL);

    tm_go = 0; tm_waited = 0;
    ok = pthread_create(&th, NULL, tm_thread, (void *)2) == 0;
    for (i = 0; ok && !tm_go && i < 500; i++) usleep(2000);
    usleep(20000);
    kill(getpid(), SIGUSR2);                                  /* দুটো থ্রেডই বন্ধ রাখে — sigwait নেবে */
    if (ok) pthread_join(th, NULL);
    check(ok && tm_waited, "sigmask: with the signal blocked everywhere, sigwait in a thread takes it");

    pthread_sigmask(SIG_SETMASK, &old, NULL);
    sigaction(SIGUSR1, &o1, NULL);
    sigaction(SIGUSR2, &o2, NULL);
}

/* ধাপ ৪০ছ: প্রতি প্রসেসে ২৫৬ fd; socketpair, sendmsg/recvmsg আর SCM_RIGHTS */
static int fds_send(int s, const char *data, size_t len, const int *fds, int n, int flags)
{
    union { struct cmsghdr h; char b[CMSG_SPACE(sizeof(int) * 128)]; } c;
    struct iovec io;
    struct msghdr m;
    memset(&m, 0, sizeof(m));
    memset(&c, 0, sizeof(c));
    io.iov_base = (void *)(uintptr_t)data;
    io.iov_len = len;
    m.msg_iov = &io;
    m.msg_iovlen = 1;
    if (n > 0) {
        m.msg_control = c.b;
        m.msg_controllen = CMSG_SPACE(sizeof(int) * (size_t)n);
        CMSG_FIRSTHDR(&m)->cmsg_len = CMSG_LEN(sizeof(int) * (size_t)n);
        CMSG_FIRSTHDR(&m)->cmsg_level = SOL_SOCKET;
        CMSG_FIRSTHDR(&m)->cmsg_type = SCM_RIGHTS;
        memcpy(CMSG_DATA(CMSG_FIRSTHDR(&m)), fds, sizeof(int) * (size_t)n);
    }
    return (int)sendmsg(s, &m, flags);
}

/* ফেরত recvmsg-এর মান; *got = কয়টা fd এল (fds-এ), *mflags = msg_flags */
static int fds_recv(int s, char *data, size_t len, int *fds, int max, int *got, int *mflags, int flags)
{
    union { struct cmsghdr h; char b[CMSG_SPACE(sizeof(int) * 128)]; } c;
    struct iovec io[2];
    struct msghdr m;
    struct cmsghdr *h;
    int r;
    memset(&m, 0, sizeof(m));
    io[0].iov_base = data;                                     /* দুই টুকরোয় — iovec-ও পরীক্ষা হয় */
    io[0].iov_len = 1;
    io[1].iov_base = data + 1;
    io[1].iov_len = len - 1;
    m.msg_iov = io;
    m.msg_iovlen = 2;
    m.msg_control = max ? c.b : NULL;
    m.msg_controllen = max ? CMSG_LEN(sizeof(int) * (size_t)max) : 0;
    *got = 0;
    r = (int)recvmsg(s, &m, flags);
    *mflags = m.msg_flags;
    if (r < 0) return r;
    for (h = CMSG_FIRSTHDR(&m); h; h = CMSG_NXTHDR(&m, h)) {
        int n = (int)((h->cmsg_len - CMSG_LEN(0)) / sizeof(int));
        if (h->cmsg_level != SOL_SOCKET || h->cmsg_type != SCM_RIGHTS || *got + n > max) return -2;
        memcpy(fds + *got, CMSG_DATA(h), sizeof(int) * (size_t)n);
        *got += n;
    }
    return r;
}

/* pipe-এর লেখার মুখ আর কেউ ধরে নেই? (পাঠানো fd সত্যিই বন্ধ হয়েছে কিনা) */
static int pipe_at_eof(int rd)
{
    struct pollfd p;
    char b;
    p.fd = rd;
    p.events = POLLIN;
    return poll(&p, 1, 2000) == 1 && read(rd, &b, 1) == 0;
}

static void test_phase40g_fds(void)
{
    static int fd[OPEN_MAX];                           /* ধাপ ৪০থ: 1024 (আগে 256) */
    int n = 0, i, ok, st = -1, p[2], q[2], hi;
    char a1[8], a2[8], a3[8], buf[128];
    char *probe[] = { "/bin/systest", "--fd-probe", a1, a2, a3, NULL };
    posix_spawn_file_actions_t fa;
    struct pollfd pf;
    struct timeval tv;
    fd_set rd;
    pid_t pid = -1, kid[3];

    /* অনেক fd */
    while (n < OPEN_MAX && (fd[n] = open("/bin/systest", O_RDONLY)) >= 0) n++;
    check(n >= 200 && errno == EMFILE && fd[n - 1] == OPEN_MAX - 1, "fds: one process opens files up to descriptor 1023, then EMFILE");
    ok = n >= 200 && lseek(fd[n - 1], 1, SEEK_SET) == 1 && read(fd[n - 1], buf, 3) == 3 && !memcmp(buf, "ELF", 3) &&
         lseek(fd[n - 2], 0, SEEK_CUR) == 0;
    check(ok, "fds: a descriptor above 64 reads its own file at its own offset");
    for (i = 0; i < n; i++) close(fd[i]);
    errno = 0;
    ok = dup2(0, OPEN_MAX) < 0 && errno == EBADF;
    errno = 0;
    ok = ok && fcntl(0, F_DUPFD, OPEN_MAX) < 0 && errno == EINVAL;
    check(ok && sysconf(_SC_OPEN_MAX) == 1024, "fds: 1024 itself is refused (dup2 EBADF, F_DUPFD EINVAL), sysconf agrees");

    ok = pipe(p) == 0;
    hi = ok ? fcntl(p[0], F_DUPFD, 200) : -1;
    ok = ok && hi == 200;
    pf.fd = hi;
    pf.events = POLLIN;
    FD_ZERO(&rd);
    FD_SET(hi, &rd);
    tv.tv_sec = tv.tv_usec = 0;
    ok = ok && poll(&pf, 1, 0) == 0 && select(hi + 1, &rd, NULL, NULL, &tv) == 0;
    ok = ok && write(p[1], "x", 1) == 1;
    FD_ZERO(&rd);
    FD_SET(hi, &rd);
    FD_SET(p[0], &rd);
    tv.tv_sec = 2;
    ok = ok && poll(&pf, 1, 2000) == 1 && (pf.revents & POLLIN) && select(hi + 1, &rd, NULL, NULL, &tv) == 2 && FD_ISSET(hi, &rd);
    check(ok, "fds: poll and select work on descriptor 200");

    /* FD_CLOEXEC-এর বিট 64-এর ওপরে: 136 = 200 - 64, এক ঘরে গোলমাল হলে ধরা পড়ে */
    dup2(p[0], 136);
    fcntl(200, F_SETFD, FD_CLOEXEC);
    snprintf(a1, sizeof(a1), "200");
    snprintf(a2, sizeof(a2), "136");
    snprintf(a3, sizeof(a3), "250");
    ok = fcntl(200, F_GETFD) == FD_CLOEXEC && fcntl(136, F_GETFD) == 0 && fcntl(8, F_GETFD) != FD_CLOEXEC;
    posix_spawn_file_actions_init(&fa);
    ok = ok && posix_spawn_file_actions_adddup2(&fa, p[1], 250) == 0 && posix_spawn_file_actions_adddup2(&fa, p[1], 1) == 0;
    read(p[0], buf, 1);
    ok = ok && posix_spawn(&pid, "/bin/systest", &fa, NULL, probe, environ) == 0;
    posix_spawn_file_actions_destroy(&fa);
    memset(buf, 0, sizeof(buf));
    if (ok) {
        waitpid(pid, &st, 0);
        read(p[0], buf, sizeof(buf) - 1);
    }
    check(ok && strstr(buf, "200:0") && strstr(buf, "136:1") && strstr(buf, "250:1"),
          "fds: close-on-exec is right for descriptors above 64 (fork + exec)");
    close(200); close(136); close(p[0]); close(p[1]);

    /* সব মিলিয়ে: তিন সন্তান একসাথে ২০০ করে = ৬০০ (আগের সীমা ২৫৬) */
    ok = pipe(p) == 0 && pipe(q) == 0;
    for (i = 0; i < 3; i++) {
        kid[i] = ok ? fork() : -1;
        if (kid[i] == 0) {
            int k, bad = 0;
            close(q[1]);
            for (k = 0; k < 200; k++) if (open("/bin/systest", O_RDONLY) < 0) bad = 1;
            write(p[1], bad ? "n" : "y", 1);
            read(q[0], buf, 1);                                /* সবাই খোলা পর্যন্ত ধরে রাখা */
            _exit(0);
        }
    }
    for (i = 0; ok && i < 3; i++) if (read(p[0], buf, 1) != 1 || buf[0] != 'y') ok = 0;
    close(q[1]);
    for (i = 0; i < 3; i++) if (kid[i] > 0) waitpid(kid[i], NULL, 0);
    close(q[0]); close(p[0]); close(p[1]);
    check(ok, "fds: three processes hold 200 open files each at the same time");
}

static void test_phase40g_scm(void)
{
    int s[2], t[2], p[2], fds[128], in[128], got, mf, i, ok, st = -1, r, fd;
    char buf[64];
    struct pollfd pf;
    pid_t pid;

    /* socketpair */
    ok = socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0;
    ok = ok && write(s[0], "ping", 4) == 4 && read(s[1], buf, sizeof(buf)) == 4 && !memcmp(buf, "ping", 4);
    ok = ok && write(s[1], "pong", 4) == 4 && read(s[0], buf, sizeof(buf)) == 4 && !memcmp(buf, "pong", 4);
    close(s[1]);
    ok = ok && read(s[0], buf, 1) == 0 && write(s[0], "x", 1) < 0 && errno == EPIPE;
    close(s[0]);
    check(ok, "socketpair: both ways, EOF and EPIPE after one end closes");
    ok = socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0, s) == 0;
    ok = ok && fcntl(s[0], F_GETFD) == FD_CLOEXEC && fcntl(s[1], F_GETFD) == FD_CLOEXEC && (fcntl(s[1], F_GETFL) & O_NONBLOCK);
    ok = ok && recv(s[0], buf, 1, 0) < 0 && errno == EAGAIN;
    close(s[0]); close(s[1]);
    ok = ok && socketpair(AF_INET, SOCK_STREAM, 0, s) < 0 && errno == EAFNOSUPPORT;
    ok = ok && socketpair(AF_UNIX, SOCK_DGRAM, 0, s) < 0 && errno == EPROTONOSUPPORT;
    ok = ok && socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0 && fcntl(s[0], F_SETFL, O_NONBLOCK) == 0;
    ok = ok && recv(s[0], buf, 1, 0) < 0 && errno == EAGAIN;    /* fcntl-এর O_NONBLOCK recv-ও মানে */
    close(s[0]); close(s[1]);
    check(ok, "socketpair: SOCK_CLOEXEC, SOCK_NONBLOCK, fcntl O_NONBLOCK; other types are refused");

    /* fork-এর ওপারে fd পাঠানো: সন্তান ফাইল খুলে পাঠিয়ে শেষ হয়ে যায় */
    ok = socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0;
    pid = ok ? fork() : -1;
    if (pid == 0) {
        close(s[0]);
        fd = open("/tmp/scm-test.txt", O_RDWR | O_CREAT | O_TRUNC, 0644);
        if (fd < 0 || write(fd, "hello from child", 16) != 16 || lseek(fd, 6, SEEK_SET) != 6) _exit(1);
        unlink("/tmp/scm-test.txt");
        _exit(fds_send(s[1], "file", 4, &fd, 1, 0) == 4 ? 0 : 2);
    }
    close(s[1]);
    waitpid(pid, &st, 0);
    memset(buf, 0, sizeof(buf));
    r = fds_recv(s[0], buf, sizeof(buf), in, 4, &got, &mf, MSG_CMSG_CLOEXEC);
    ok = ok && WIFEXITED(st) && WEXITSTATUS(st) == 0 && r == 4 && !strcmp(buf, "file") && got == 1 && mf == 0;
    ok = ok && fcntl(in[0], F_GETFD) == FD_CLOEXEC;
    memset(buf, 0, sizeof(buf));
    ok = ok && read(in[0], buf, sizeof(buf)) == 10 && !strcmp(buf, "from child");
    if (got == 1) close(in[0]);
    close(s[0]);
    check(ok, "SCM_RIGHTS: a file opened in a child arrives in the parent with its offset, after the child is gone");

    ok = socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0 && socketpair(AF_UNIX, SOCK_STREAM, 0, t) == 0;
    pid = ok ? fork() : -1;
    if (pid == 0) {                                            /* সন্তান একটা socket পায়, সেটা দিয়েই উত্তর দেয় */
        close(s[0]); close(t[0]); close(t[1]);
        if (fds_recv(s[1], buf, sizeof(buf), in, 4, &got, &mf, 0) != 1 || got != 1) _exit(1);
        _exit(write(in[0], "via passed socket", 17) == 17 ? 0 : 2);
    }
    ok = ok && fds_send(s[0], "s", 1, &t[1], 1, 0) == 1;
    close(t[1]);
    memset(buf, 0, sizeof(buf));
    ok = ok && read(t[0], buf, sizeof(buf)) == 17 && !strcmp(buf, "via passed socket") && read(t[0], buf, 1) == 0;
    waitpid(pid, &st, 0);
    close(t[0]);
    check(ok && WIFEXITED(st) && WEXITSTATUS(st) == 0, "SCM_RIGHTS: a socket passed to a child works there and closes with it");

    /* সীমানা: এক recvmsg = এক sendmsg-এর fd; আগের সাধারণ বাইট মিশতে পারে */
    close(s[0]); close(s[1]);
    ok = pipe(p) == 0 && socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0;
    ok = ok && write(s[0], "ab", 2) == 2 && fds_send(s[0], "cd", 2, &p[0], 1, 0) == 2 && fds_send(s[0], "ef", 2, p, 2, 0) == 2;
    memset(buf, 0, sizeof(buf));
    ok = ok && recv(s[1], buf, sizeof(buf), MSG_PEEK) == 4 && !memcmp(buf, "abcd", 4);
    ok = ok && fds_recv(s[1], buf, sizeof(buf), in, 8, &got, &mf, 0) == 4 && !memcmp(buf, "abcd", 4) && got == 1;
    if (got == 1) close(in[0]);
    ok = ok && fds_recv(s[1], buf, sizeof(buf), in, 8, &got, &mf, 0) == 2 && !memcmp(buf, "ef", 2) && got == 2;
    if (got == 2) { close(in[0]); close(in[1]); }
    check(ok, "SCM_RIGHTS: one recvmsg brings the descriptors of one sendmsg; MSG_PEEK takes nothing");

    /* না নেওয়া fd বন্ধ হয়: ছোট জায়গা (MSG_CTRUNC), সাধারণ read, না পড়েই socket বন্ধ */
    fds[0] = p[0]; fds[1] = p[1];
    ok = fds_send(s[0], "1", 1, fds, 2, 0) == 1 && fds_recv(s[1], buf, 8, in, 1, &got, &mf, 0) == 1 && got == 1 && (mf & MSG_CTRUNC);
    if (got == 1) close(in[0]);
    ok = ok && fds_send(s[0], "2", 1, &p[1], 1, 0) == 1 && read(s[1], buf, 8) == 1;
    ok = ok && fds_send(s[0], "3", 1, &p[1], 1, 0) == 1;
    close(p[1]);
    pf.fd = p[0];
    pf.events = POLLIN;
    ok = ok && poll(&pf, 1, 0) == 0;                           /* "3"-এর সাথে লেখার মুখ এখনো পথে */
    close(s[1]);
    ok = ok && pipe_at_eof(p[0]);
    close(p[0]); close(s[0]);
    check(ok, "SCM_RIGHTS: descriptors nobody takes are closed (MSG_CTRUNC, plain read, socket closed unread)");

    /* ভুল আর সীমা */
    ok = socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0;
    fds[0] = 0; fds[1] = 255;
    ok = ok && fds_send(s[0], "x", 1, fds, 2, 0) < 0 && errno == EBADF;
    for (i = 0; i < 128; i++) fds[i] = 0;
    ok = ok && fds_send(s[0], "x", 1, fds, 128, 0) == 1 && fds_recv(s[1], buf, 8, in, 128, &got, &mf, 0) == 1 && got == 128 && mf == 0;
    for (i = 0; i < got; i++) close(in[i]);
    for (i = 0; i < 1000 && fds_send(s[0], "x", 1, fds, 1, MSG_DONTWAIT) == 1; i++) { }
    pf.fd = s[0];
    pf.events = POLLOUT;
    ok = ok && i > 0 && i < 1000 && errno == EAGAIN && poll(&pf, 1, 0) == 0;
    ok = ok && read(s[1], buf, 8) == 1 && poll(&pf, 1, 2000) == 1 && (pf.revents & POLLOUT);
    close(s[0]); close(s[1]);
    check(ok, "SCM_RIGHTS: bad descriptor EBADF, 128 at once, a full queue gives EAGAIN and no POLLOUT");

    /* socket-এর ভেতর socket, ২০০ গভীর — বন্ধে কার্নেল স্ট্যাক বাড়ে না; সিস্টেমের ১০২৪ ফাইল বারবার ফেরত আসে */
    ok = 1;
    for (r = 0; ok && r < 10; r++) {
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, s) < 0) { ok = 0; break; }
        for (i = 0; ok && i < 200; i++) {
            if (socketpair(AF_UNIX, SOCK_STREAM, 0, t) < 0 || fds_send(t[0], "n", 1, s, 2, 0) != 1) { ok = 0; break; }
            close(s[0]); close(s[1]);
            s[0] = t[0]; s[1] = t[1];
        }
        close(s[0]); close(s[1]);
    }
    check(ok, "SCM_RIGHTS: 200 sockets nested in each other are freed, ten times over");
}

/* ---------- ধাপ ৪০জ: memfd, ফাইলের MAP_SHARED, eventfd, epoll, getservbyname, থ্রেডের sigaltstack ---------- */

static void test_phase40h_memfd(void)
{
    int fd, s[2], in[4], got, mf, ok, st = -1;
    char buf[64], *p, *q;
    struct stat sb;
    pid_t pid;

    fd = memfd_create("systest", MFD_CLOEXEC);
    ok = fd >= 0 && fcntl(fd, F_GETFD) == FD_CLOEXEC && fstat(fd, &sb) == 0 && S_ISREG(sb.st_mode) && sb.st_size == 0;
    ok = ok && write(fd, "hello", 5) == 5 && pwrite(fd, "end", 3, 5000) == 3 && fstat(fd, &sb) == 0 && sb.st_size == 5003;
    memset(buf, 1, sizeof(buf));
    ok = ok && pread(fd, buf, 8, 0) == 8 && !memcmp(buf, "hello\0\0\0", 8) && pread(fd, buf, 64, 5000) == 3 && !memcmp(buf, "end", 3);
    ok = ok && ftruncate(fd, 3) == 0 && ftruncate(fd, 8) == 0 && pread(fd, buf, 64, 0) == 8 && !memcmp(buf, "hel\0\0\0\0\0", 8);
    if (fd >= 0) close(fd);
    errno = 0;
    ok = ok && memfd_create("x", 0x4000) < 0 && errno == EINVAL;
    check(ok, "memfd: read, write, growth, ftruncate (cut bytes come back as zero), close-on-exec");

    /* সন্তান বানায়, ম্যাপ করে, fd পাঠিয়ে শেষ; মা ম্যাপ করে একই পাতা দেখে */
    ok = socketpair(AF_UNIX, SOCK_STREAM, 0, s) == 0;
    pid = ok ? fork() : -1;
    if (pid == 0) {
        close(s[0]);
        fd = memfd_create("pic", 0);
        if (fd < 0 || ftruncate(fd, 300000) < 0) _exit(1);
        p = (char *)mmap(NULL, 300000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p == MAP_FAILED) _exit(2);
        strcpy(p + 280000, "from child");
        if (fds_send(s[1], "m", 1, &fd, 1, 0) != 1) _exit(3);
        if (read(s[1], buf, 1) != 1) _exit(4);             /* মা লেখার পরে */
        _exit(strcmp(p + 4096, "from parent") ? 5 : 0);
    }
    close(s[1]);
    ok = ok && fds_recv(s[0], buf, 8, in, 4, &got, &mf, 0) == 1 && got == 1;
    p = ok ? (char *)mmap(NULL, 300000, PROT_READ | PROT_WRITE, MAP_SHARED, in[0], 0) : (char *)MAP_FAILED;
    ok = ok && p != MAP_FAILED && !strcmp(p + 280000, "from child");
    if (ok) strcpy(p + 4096, "from parent");
    write(s[0], "k", 1);
    if (pid > 0) waitpid(pid, &st, 0);
    close(s[0]);
    if (ok) close(in[0]);
    ok = ok && WIFEXITED(st) && WEXITSTATUS(st) == 0 && !strcmp(p + 280000, "from child");   /* fd আর সন্তান গেলেও ম্যাপ থাকে */
    if (p != MAP_FAILED) munmap(p, 300000);
    check(ok, "memfd: passed over a socket and mapped by two processes, both see each other's writes");

    fd = memfd_create("seal", MFD_ALLOW_SEALING);
    ok = fd >= 0 && fcntl(fd, F_GET_SEALS) == 0 && ftruncate(fd, 4096) == 0;
    p = (char *)mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ok = ok && p != MAP_FAILED && fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE) < 0 && errno == EBUSY;
    if (p != MAP_FAILED) { strcpy(p, "sealed"); munmap(p, 4096); }
    ok = ok && fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_GROW | F_SEAL_SHRINK) == 0;
    errno = 0; ok = ok && write(fd, "x", 1) < 0 && errno == EPERM;
    errno = 0; ok = ok && ftruncate(fd, 0) < 0 && errno == EPERM;
    errno = 0; ok = ok && ftruncate(fd, 9999) < 0 && errno == EPERM;
    errno = 0; ok = ok && mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) == MAP_FAILED && errno == EPERM;
    q = (char *)mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0);
    errno = 0;
    ok = ok && q != MAP_FAILED && !strcmp(q, "sealed") && mprotect(q, 4096, PROT_READ | PROT_WRITE) < 0 && errno == EACCES;
    if (q != MAP_FAILED) munmap(q, 4096);
    ok = ok && fcntl(fd, F_ADD_SEALS, F_SEAL_SEAL) == 0 && fcntl(fd, F_GET_SEALS) == 0xF;
    errno = 0; ok = ok && fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE) < 0 && errno == EPERM;
    if (fd >= 0) close(fd);
    fd = memfd_create("noseal", 0);
    errno = 0; ok = ok && fcntl(fd, F_ADD_SEALS, F_SEAL_GROW) < 0 && errno == EPERM;
    if (fd >= 0) close(fd);
    errno = 0; ok = ok && fcntl(0, F_GET_SEALS) < 0 && errno == EINVAL;
    check(ok, "memfd: seals stop write, growing, shrinking, writable maps and mprotect");
}

#define FM_SIZE 10000
static int fm_byte(const char *path, long off)            /* নতুন fd দিয়ে read() */
{
    unsigned char c = 0;
    int fd = open(path, O_RDONLY), r;
    if (fd < 0) return -1;
    r = pread(fd, &c, 1, off) == 1 ? c : -2;
    close(fd);
    return r;
}

static void test_filemap_on(const char *path, const char *fs)
{
    char msg[128], buf[64], *p = MAP_FAILED, *q = MAP_FAILED;
    int fd, fd2, ok, i, st = -1, pi[2];
    struct stat sb;
    pid_t pid;

    unlink(path);
    fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    ok = fd >= 0 && ftruncate(fd, FM_SIZE) == 0;
    if (ok) p = (char *)mmap(NULL, FM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ok = ok && p != MAP_FAILED && p[0] == 0 && p[FM_SIZE - 1] == 0;
    if (ok) {
        p[0] = 'A'; p[5000] = 'B'; p[FM_SIZE - 1] = 'C';
        ok = fm_byte(path, 0) == 'A' && fm_byte(path, 5000) == 'B' && fm_byte(path, FM_SIZE - 1) == 'C';
        ok = ok && pwrite(fd, "xyz", 3, 4095) == 3 && !memcmp(p + 4095, "xyz", 3);          /* পাতার সীমা পেরিয়ে */
        ok = ok && lseek(fd, 0, SEEK_CUR) == 0;
    }
    snprintf(msg, sizeof(msg), "MAP_SHARED file (%s): stores are seen by read(), write() is seen in the map", fs);
    check(ok, msg);

    /* আরেক প্রসেস আলাদা করে খুলে ম্যাপ করে; kill হলেও লেখা থাকে */
    ok = ok && pipe(pi) == 0;
    pid = ok ? fork() : -1;
    if (pid == 0) {
        fd2 = open(path, O_RDWR);
        q = fd2 < 0 ? (char *)MAP_FAILED : (char *)mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd2, 4096);
        if (q == MAP_FAILED || q[5000 - 4096] != 'B') _exit(1);
        q[100] = 'K';
        write(pi[1], "k", 1);
        for (;;) pause();
    }
    if (ok) {
        close(pi[1]);
        ok = read(pi[0], buf, 1) == 1 && p[4196] == 'K';
        close(pi[0]);
        kill(pid, SIGKILL);
        waitpid(pid, &st, 0);
        ok = ok && WIFSIGNALED(st) && p[4196] == 'K';
    }
    if (p != MAP_FAILED) munmap(p, FM_SIZE);
    if (fd >= 0) close(fd);
    ok = ok && fm_byte(path, 0) == 'A' && fm_byte(path, 4095) == 'x' && fm_byte(path, 4196) == 'K' && fm_byte(path, FM_SIZE - 1) == 'C';
    ok = ok && stat(path, &sb) == 0 && sb.st_size == FM_SIZE;
    snprintf(msg, sizeof(msg), "MAP_SHARED file (%s): two processes share it, a killed one loses nothing, size unchanged", fs);
    check(ok, msg);

    /* সন্তানের exit-এর ঠিক পরেই (ম্যাপ আর নেই) ফাইলে আছে; msync; না বদলালে mtime একই */
    pid = fork();
    if (pid == 0) {
        fd2 = open(path, O_RDWR);
        q = (char *)mmap(NULL, FM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd2, 0);
        if (q == MAP_FAILED) _exit(1);
        q[7] = 'm';
        if (msync(q, FM_SIZE, MS_SYNC) < 0) _exit(2);
        errno = 0;
        if (msync(q + 1, 1, MS_SYNC) == 0 || errno != EINVAL) _exit(3);
        q[8] = 'e';
        _exit(0);
    }
    waitpid(pid, &st, 0);
    ok = WIFEXITED(st) && WEXITSTATUS(st) == 0 && fm_byte(path, 7) == 'm' && fm_byte(path, 8) == 'e';
    snprintf(msg, sizeof(msg), "MAP_SHARED file (%s): msync, and exit without munmap, write it back", fs);
    check(ok, msg);

    /* ছোট করা, আবার বড় করা; শুধু-পড়া fd; ফাইলের শেষের পরে */
    fd = open(path, O_RDWR);
    fd2 = open(path, O_RDONLY);
    p = (char *)mmap(NULL, 12288, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ok = p != MAP_FAILED && p[11000] == 0;
    if (ok) {
        p[11000] = 'z';                                       /* ফাইলের শেষের পরে: ফাইলে যায় না */
        ok = ftruncate(fd, 5000) == 0 && p[5000] == 0 && p[4999] == 0 && p[4096] == 'y' && p[FM_SIZE - 1] == 0;
        ok = ok && ftruncate(fd, FM_SIZE) == 0 && fm_byte(path, 5000) == 0 && fm_byte(path, FM_SIZE - 1) == 0;
        p[6000] = 'n';
    }
    errno = 0;
    ok = ok && mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd2, 0) == MAP_FAILED && errno == EACCES;
    q = (char *)mmap(NULL, 8192, PROT_READ, MAP_SHARED, fd2, 0);
    errno = 0;
    ok = ok && q != MAP_FAILED && q[6000] == 'n' && mprotect(q, 4096, PROT_READ | PROT_WRITE) < 0 && errno == EACCES;
    if (q != MAP_FAILED) munmap(q, 8192);
    /* MAP_PRIVATE-ও ম্যাপে লেখাটা দেখে, আর ফাইলের অবস্থান সরায় না */
    lseek(fd2, 3, SEEK_SET);
    q = (char *)mmap(NULL, 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd2, 0);
    ok = ok && q != MAP_FAILED && q[6000] == 'n' && lseek(fd2, 0, SEEK_CUR) == 3;
    if (q != MAP_FAILED) { q[6000] = 'P'; ok = ok && p[6000] == 'n'; munmap(q, 8192); }
    if (p != MAP_FAILED) munmap(p, 12288);
    close(fd); close(fd2);
    ok = ok && stat(path, &sb) == 0 && sb.st_size == FM_SIZE && fm_byte(path, 6000) == 'n';
    snprintf(msg, sizeof(msg), "MAP_SHARED file (%s): truncate, read-only descriptor, past the end, next to MAP_PRIVATE", fs);
    check(ok, msg);

    /* মোছা ফাইল ম্যাপ থাকা পর্যন্ত চলে; fork ভাগ করে; অনেক পাতা ঠিক জায়গায় ফেরে */
    fd = open(path, O_RDWR);
    ok = fd >= 0 && ftruncate(fd, 2 << 20) == 0;
    p = (char *)mmap(NULL, 2 << 20, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ok = ok && p != MAP_FAILED;
    if (ok) {
        pid = fork();
        if (pid == 0) {
            for (i = 0; i < 512; i += 2) *(int *)(p + i * 4096 + 64) = i * 7 + 1;
            _exit(0);
        }
        for (i = 1; i < 512; i += 2) *(int *)(p + i * 4096 + 64) = i * 7 + 1;
        waitpid(pid, &st, 0);
        munmap(p, 2 << 20);
        for (i = 0; ok && i < 512; i++) {
            int v = 0;
            ok = pread(fd, &v, 4, (off_t)i * 4096 + 64) == 4 && v == i * 7 + 1;
        }
        p = (char *)mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 8192);
        ok = ok && p != MAP_FAILED && unlink(path) == 0 && *(int *)(p + 64) == 15;
        if (p != MAP_FAILED) { p[0] = 'u'; ok = ok && pread(fd, buf, 1, 8192) == 1 && buf[0] == 'u'; munmap(p, 4096); }
    }
    if (fd >= 0) close(fd);
    ok = ok && access(path, F_OK) < 0;
    snprintf(msg, sizeof(msg), "MAP_SHARED file (%s): 512 pages from parent and child, then a deleted file", fs);
    check(ok, msg);
    unlink(path);
}

static void test_phase40h_filemap(void)
{
    test_filemap_on("/tmp/systest-map.bin", "tmpfs");
    test_filemap_on("/home/systest-map.bin", "ext2");
}

static void *ev_thread(void *arg)
{
    usleep(30000);
    eventfd_write((int)(intptr_t)arg, 5);
    return NULL;
}

static void test_phase40h_eventfd(void)
{
    int e, ok;
    eventfd_t v = 0;
    struct pollfd pf;
    pthread_t th;
    char small[4];

    e = eventfd(3, EFD_NONBLOCK | EFD_CLOEXEC);
    ok = e >= 0 && fcntl(e, F_GETFD) == FD_CLOEXEC && eventfd_write(e, 4) == 0 && eventfd_read(e, &v) == 0 && v == 7;
    errno = 0; ok = ok && eventfd_read(e, &v) < 0 && errno == EAGAIN;
    errno = 0; ok = ok && read(e, small, 4) < 0 && errno == EINVAL;
    errno = 0; ok = ok && eventfd_write(e, ~0ULL) < 0 && errno == EINVAL;
    ok = ok && eventfd_write(e, ~0ULL - 1) == 0;                /* ভরা */
    pf.fd = e; pf.events = POLLIN | POLLOUT;
    ok = ok && poll(&pf, 1, 0) == 1 && pf.revents == POLLIN;
    errno = 0; ok = ok && eventfd_write(e, 1) < 0 && errno == EAGAIN;
    if (e >= 0) close(e);
    e = eventfd(2, EFD_SEMAPHORE);
    ok = ok && eventfd_read(e, &v) == 0 && v == 1 && eventfd_read(e, &v) == 0 && v == 1 && poll(&pf, 0, 0) == 0;
    pf.fd = e; pf.events = POLLIN;
    ok = ok && poll(&pf, 1, 0) == 0 && fcntl(e, F_SETFL, O_NONBLOCK) == 0 && eventfd_read(e, &v) < 0 && errno == EAGAIN;
    if (e >= 0) close(e);
    check(ok, "eventfd: sum, semaphore mode, full, O_NONBLOCK, poll");

    e = eventfd(0, 0);
    ok = e >= 0 && pthread_create(&th, NULL, ev_thread, (void *)(intptr_t)e) == 0;
    ok = ok && eventfd_read(e, &v) == 0 && v == 5;             /* ঘুমিয়ে থেকে জাগে */
    if (ok) pthread_join(th, NULL);
    if (e >= 0) close(e);
    check(ok, "eventfd: a blocked read wakes when another thread writes");
}

static int ep_add(int ep, int fd, uint32_t events, int op)
{
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = events;
    ev.data.u64 = 0x1234567800000000ULL | (uint32_t)fd;
    return epoll_ctl(ep, op, fd, &ev);
}
/* একটা ঘটনা (বা 0): events ফেরত, fd *fd-তে; -1 = ভুল/একাধিক */
static int ep_one(int ep, int ms, int *fd)
{
    struct epoll_event ev[4];
    int n = epoll_wait(ep, ev, 4, ms);
    *fd = -1;
    if (n != 1) return n == 0 ? 0 : -1;
    if ((ev[0].data.u64 >> 32) != 0x12345678) return -1;
    *fd = (int)(uint32_t)ev[0].data.u64;
    return (int)ev[0].events;
}

static void test_phase40h_epoll(void)
{
    int ep, ep2, p[2], q[2], s[2], e, d, fd, ok, i, n, st = -1, got = 0;
    char buf[64];
    struct epoll_event ev[8];
    struct timespec t0, t1;
    pthread_t th;
    sigset_t m, old;
    struct sigaction sa, osa;
    struct pollfd pf;
    pid_t pid;

    ep = epoll_create1(EPOLL_CLOEXEC);
    ok = ep >= 0 && fcntl(ep, F_GETFD) == FD_CLOEXEC && sizeof(struct epoll_event) == 12 && pipe(p) == 0 && pipe(q) == 0;
    ok = ok && ep_add(ep, p[0], EPOLLIN, EPOLL_CTL_ADD) == 0 && ep_add(ep, q[0], EPOLLIN, EPOLL_CTL_ADD) == 0;
    ok = ok && epoll_wait(ep, ev, 8, 0) == 0 && write(q[1], "ab", 2) == 2;
    ok = ok && ep_one(ep, 1000, &fd) == EPOLLIN && fd == q[0] && ep_one(ep, 0, &fd) == EPOLLIN;   /* পড়া পর্যন্ত আবার */
    ok = ok && write(p[1], "c", 1) == 1 && epoll_wait(ep, ev, 8, 0) == 2;
    ok = ok && epoll_wait(ep, ev, 1, 0) == 1 && (n = ev[0].data.fd, epoll_wait(ep, ev, 1, 0) == 1) && ev[0].data.fd != n;   /* পালা করে */
    read(q[0], buf, 8); read(p[0], buf, 8);
    ok = ok && epoll_wait(ep, ev, 8, 0) == 0;
    ok = ok && ep_add(ep, q[0], 0, EPOLL_CTL_MOD) == 0 && write(q[1], "x", 1) == 1 && epoll_wait(ep, ev, 8, 0) == 0;
    close(q[1]);                                                /* HUP না চাইলেও আসে */
    ok = ok && ep_one(ep, 1000, &fd) == EPOLLHUP && fd == q[0];
    ok = ok && epoll_ctl(ep, EPOLL_CTL_DEL, q[0], NULL) == 0 && epoll_wait(ep, ev, 8, 0) == 0;
    check(ok, "epoll: level-triggered events, MOD, DEL, hang-up, and turns when maxevents is small");

    errno = 0; ok = ep_add(ep, p[0], EPOLLIN, EPOLL_CTL_ADD) < 0 && errno == EEXIST;
    errno = 0; ok = ok && ep_add(ep, q[0], EPOLLIN, EPOLL_CTL_MOD) < 0 && errno == ENOENT;
    errno = 0; ok = ok && ep_add(ep, 199, EPOLLIN, EPOLL_CTL_ADD) < 0 && errno == EBADF;
    errno = 0; ok = ok && ep_add(ep, ep, EPOLLIN, EPOLL_CTL_ADD) < 0 && errno == EINVAL;
    fd = open("/bin/systest", O_RDONLY);
    errno = 0; ok = ok && ep_add(ep, fd, EPOLLIN, EPOLL_CTL_ADD) < 0 && errno == EPERM;
    close(fd);
    errno = 0; ok = ok && epoll_wait(p[0], ev, 8, 0) < 0 && errno == EINVAL;
    errno = 0; ok = ok && epoll_wait(ep, ev, 0, 0) < 0 && errno == EINVAL;
    errno = 0; ok = ok && read(ep, buf, 1) < 0 && errno == EINVAL;
    /* বন্ধ করলে নিজেই সরে — কিন্তু শুধু শেষ কপিতে */
    d = dup(p[0]);
    close(p[0]);
    ok = ok && write(p[1], "y", 1) == 1 && epoll_wait(ep, ev, 8, 0) == 1;
    close(d);
    ok = ok && epoll_wait(ep, ev, 8, 0) == 0;
    close(p[1]); close(q[0]);
    ok = ok && pipe(p) == 0 && ep_add(ep, p[0], EPOLLIN, EPOLL_CTL_ADD) == 0;    /* একই নম্বর আবার */
    epoll_ctl(ep, EPOLL_CTL_DEL, p[0], NULL);
    close(p[0]); close(p[1]);
    check(ok, "epoll: error numbers; a descriptor leaves the list when its last copy is closed");

    /* EPOLLET, EPOLLONESHOT */
    ok = socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, s) == 0 && ep_add(ep, s[0], EPOLLIN | EPOLLOUT | EPOLLET, EPOLL_CTL_ADD) == 0;
    ok = ok && ep_one(ep, 0, &fd) == EPOLLOUT && ep_one(ep, 0, &fd) == 0;        /* একবারই */
    ok = ok && write(s[1], "one", 3) == 3 && (ep_one(ep, 1000, &fd) & EPOLLIN) && ep_one(ep, 0, &fd) == 0;
    ok = ok && write(s[1], "two", 3) == 3 && (ep_one(ep, 1000, &fd) & EPOLLIN);   /* না পড়লেও নতুন ডেটা = নতুন ঘটনা */
    ok = ok && read(s[0], buf, 64) == 6 && read(s[0], buf, 64) < 0 && errno == EAGAIN && (ep_one(ep, 0, &fd) & EPOLLIN) == 0;
    ok = ok && write(s[1], "3", 1) == 1 && (ep_one(ep, 1000, &fd) & EPOLLIN);
    ok = ok && ep_add(ep, s[0], EPOLLIN | EPOLLONESHOT, EPOLL_CTL_MOD) == 0 && ep_one(ep, 0, &fd) == EPOLLIN && ep_one(ep, 0, &fd) == 0;
    ok = ok && write(s[1], "4", 1) == 1 && ep_one(ep, 0, &fd) == 0;
    ok = ok && ep_add(ep, s[0], EPOLLIN | EPOLLONESHOT, EPOLL_CTL_MOD) == 0 && ep_one(ep, 0, &fd) == EPOLLIN;
    close(s[0]); close(s[1]);
    e = eventfd(0, EFD_NONBLOCK);
    ok = ok && ep_add(ep, e, EPOLLIN | EPOLLET, EPOLL_CTL_ADD) == 0;
    for (i = 0; ok && i < 3; i++) ok = eventfd_write(e, 1) == 0 && ep_one(ep, 1000, &fd) == EPOLLIN && ep_one(ep, 0, &fd) == 0;
    close(e);
    check(ok, "epoll: EPOLLET gives each new event once, EPOLLONESHOT waits for MOD");

    /* পাশাপাশি: এক থ্রেড ঘুমিয়ে, আরেকটা eventfd-তে লেখে; সময়সীমা */
    e = eventfd(0, 0);
    ok = ep_add(ep, e, EPOLLIN, EPOLL_CTL_ADD) == 0 && pthread_create(&th, NULL, ev_thread, (void *)(intptr_t)e) == 0;
    ok = ok && ep_one(ep, -1, &fd) == EPOLLIN && fd == e;
    pthread_join(th, NULL);
    close(e);
    clock_gettime(CLOCK_MONOTONIC, &t0);
    ok = ok && epoll_wait(ep, ev, 8, 60) == 0;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    n = (int)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
    check(ok && n >= 55 && n < 1000, "epoll: epoll_wait wakes for another thread, and keeps its time limit");

    /* epoll-এর ভেতর epoll, চক্র, fork-এর পরে, signal mask */
    ep2 = epoll_create(1);
    ok = ep2 >= 0 && pipe(p) == 0 && ep_add(ep2, p[0], EPOLLIN, EPOLL_CTL_ADD) == 0 && ep_add(ep, ep2, EPOLLIN, EPOLL_CTL_ADD) == 0;
    errno = 0; ok = ok && ep_add(ep2, ep, EPOLLIN, EPOLL_CTL_ADD) < 0 && errno == ELOOP;
    pf.fd = ep; pf.events = POLLIN;
    ok = ok && poll(&pf, 1, 0) == 0;
    pid = fork();
    if (pid == 0) {
        usleep(20000);
        _exit(write(p[1], "z", 1) == 1 ? 0 : 1);
    }
    ok = ok && ep_one(ep, 2000, &fd) == EPOLLIN && fd == ep2 && poll(&pf, 1, 0) == 1 && ep_one(ep2, 0, &fd) == EPOLLIN && fd == p[0];
    waitpid(pid, &st, 0);
    read(p[0], buf, 8);
    ok = ok && epoll_wait(ep, ev, 8, 0) == 0;
    close(ep2); close(p[0]); close(p[1]);
    check(ok, "epoll: an epoll inside an epoll and in poll(); a loop is refused (ELOOP)");

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = h_count;
    sa.sa_flags = SA_RESTART;
    sigaction(SIGUSR1, &sa, &osa);
    sigemptyset(&m);
    sigaddset(&m, SIGUSR1);
    sigprocmask(SIG_BLOCK, &m, &old);
    g_cnt = 0;
    raise(SIGUSR1);
    ok = g_cnt == 0 && epoll_wait(ep, ev, 8, 20) == 0 && g_cnt == 0;
    errno = 0;
    ok = ok && epoll_pwait(ep, ev, 8, 2000, &old) < 0 && errno == EINTR && g_cnt == 1;
    raise(SIGUSR1);
    ok = ok && g_cnt == 1;                                       /* আগের mask ফিরেছে */
    sigprocmask(SIG_SETMASK, &old, NULL);
    ok = ok && g_cnt == 2;
    sigaction(SIGUSR1, &osa, NULL);
    check(ok, "epoll_pwait: the signal mask holds only while waiting (EINTR, then the old mask)");

    /* অনেক fd */
    {
        int fds[100];
        for (n = 0; n < 100 && (fds[n] = eventfd(0, 0)) >= 0; n++) if (ep_add(ep, fds[n], EPOLLIN, EPOLL_CTL_ADD) < 0) break;
        ok = n == 100;
        for (i = 0; i < n; i += 3) eventfd_write(fds[i], 1);
        for (i = 0; ok && i < 5; i++) got += epoll_wait(ep, ev, 8, 0);
        ok = ok && got == 40;
        for (i = 0; i < n; i++) { eventfd_t v; if (i % 3 == 0) eventfd_read(fds[i], &v); }
        ok = ok && epoll_wait(ep, ev, 8, 0) == 0;
        for (i = 0; i < n; i++) close(fds[i]);
        ok = ok && epoll_wait(ep, ev, 8, 0) == 0;
    }
    close(ep);
    check(ok, "epoll: 100 descriptors at once");
}

static volatile uintptr_t as_seen[2];
static __thread int as_who;
static void h_as(int s)
{
    int here;
    (void)s;
    as_seen[as_who] = (uintptr_t)&here;
}
static void *as_thread(void *arg)
{
    static char alt[32768];
    stack_t ss, o;
    as_who = 1;
    if (sigaltstack(NULL, &o) < 0 || !(o.ss_flags & SS_DISABLE)) return NULL;   /* নতুন থ্রেড মা-র স্ট্যাক পায় না */
    ss.ss_sp = alt; ss.ss_size = sizeof(alt); ss.ss_flags = 0;
    if (sigaltstack(&ss, NULL) < 0) return NULL;
    pthread_kill(pthread_self(), SIGUSR1);
    *(int *)arg = as_seen[1] >= (uintptr_t)alt && as_seen[1] < (uintptr_t)alt + sizeof(alt);
    return NULL;
}

static void test_phase40h_misc(void)
{
    static char alt[32768];
    struct servent *se;
    struct addrinfo h, *ai = NULL;
    struct sigaction sa, osa;
    stack_t ss, o;
    pthread_t th;
    int ok, tok = 0;

    ok = (se = getservbyname("https", "tcp")) != NULL && ntohs((uint16_t)se->s_port) == 443 && !strcmp(se->s_proto, "tcp");
    ok = ok && (se = getservbyname("www", NULL)) != NULL && !strcmp(se->s_name, "http") && !strcmp(se->s_aliases[0], "www");
    ok = ok && (se = getservbyport(htons(22), "tcp")) != NULL && !strcmp(se->s_name, "ssh");
    ok = ok && getservbyname("ssh", "udp") == NULL && getservbyname("no-such", NULL) == NULL && getservbyport(htons(1), NULL) == NULL;
    memset(&h, 0, sizeof(h));
    h.ai_family = AF_INET;
    ok = ok && getaddrinfo("127.0.0.1", "smtp", &h, &ai) == 0 && ((struct sockaddr_in *)ai->ai_addr)->sin_port == htons(25);
    if (ai) freeaddrinfo(ai);
    check(ok, "getservbyname, getservbyport, and service names in getaddrinfo");

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = h_as;
    sa.sa_flags = SA_ONSTACK;
    sigaction(SIGUSR1, &sa, &osa);
    ss.ss_sp = alt; ss.ss_size = sizeof(alt); ss.ss_flags = 0;
    ok = sigaltstack(&ss, NULL) == 0 && pthread_create(&th, NULL, as_thread, &tok) == 0 && pthread_join(th, NULL) == 0;
    raise(SIGUSR1);
    ok = ok && tok && as_seen[0] >= (uintptr_t)alt && as_seen[0] < (uintptr_t)alt + sizeof(alt);
    ok = ok && sigaltstack(NULL, &o) == 0 && o.ss_sp == (void *)alt;
    ss.ss_flags = SS_DISABLE;
    sigaltstack(&ss, NULL);
    sigaction(SIGUSR1, &osa, NULL);
    check(ok, "sigaltstack: every thread has its own");
}

/* ধাপ ৪০ঝ: chmod, fchmod, open(O_CREAT)-এর mode, cp অনুমতি রাখে — tmpfs আর ext2-এ */
static int mode_of(const char *p)
{
    struct stat sb;
    return stat(p, &sb) == 0 ? (int)(sb.st_mode & 07777) : -1;
}

static void chmod_on(const char *dir, const char *fs)
{
    char a[96], b[96], msg[128];
    int fd, ok, st = -1;
    pid_t pid;
    snprintf(a, sizeof(a), "%s/systest-mode-a", dir);
    snprintf(b, sizeof(b), "%s/systest-mode-b", dir);
    unlink(a); unlink(b);
    fd = open(a, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ok = fd >= 0 && write(fd, "x", 1) == 1 && mode_of(a) == 0644;
    ok = ok && chmod(a, 0755) == 0 && mode_of(a) == 0755;
    ok = ok && fchmod(fd, 0600) == 0 && mode_of(a) == 0600;
    if (fd >= 0) close(fd);
    errno = 0;
    ok = ok && chmod("/no/such/file", 0644) < 0 && errno == ENOENT;
    unlink(a);
    fd = open(a, O_WRONLY | O_CREAT, 0777);                      /* umask 022 */
    ok = ok && fd >= 0 && mode_of(a) == 0755;
    if (fd >= 0) close(fd);
    unlink(a);
    fd = open(a, O_WRONLY | O_CREAT, 0);                         /* mode ভুলে বাদ — আগের মতো 0644 */
    ok = ok && fd >= 0 && mode_of(a) == 0644;
    if (fd >= 0) close(fd);
    chmod(a, 0750);
    pid = fork();
    if (pid == 0) {
        execl("/bin/cp", "cp", a, b, (char *)NULL);
        _exit(127);
    }
    if (pid > 0) waitpid(pid, &st, 0);
    ok = ok && WIFEXITED(st) && WEXITSTATUS(st) == 0 && mode_of(b) == 0750;
    unlink(a); unlink(b);
    snprintf(msg, sizeof(msg), "chmod (%s): chmod, fchmod, open's mode, cp keeps the mode", fs);
    check(ok, msg);
}

/* ---------- ধাপ ৪২ড: ইউজারের পরিচয় আর ফাইলের মালিক ---------- */
static int owner_is(const char *p, unsigned u, unsigned g)
{
    struct stat s;
    struct statx x;
    return lstat(p, &s) == 0 && s.st_uid == u && s.st_gid == g &&
           statx(AT_FDCWD, p, AT_SYMLINK_NOFOLLOW, STATX_BASIC_STATS, &x) == 0 && x.stx_uid == u && x.stx_gid == g;
}
static int child_ok(pid_t c)
{
    int st = -1;
    return c > 0 && waitpid(c, &st, 0) == c && WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

static volatile int st42_uid = -1;
static void st42_sig(int s, siginfo_t *i, void *u) { (void)s; (void)u; st42_uid = (int)i->si_uid; }

static void test_phase42n_ids(void)
{
    gid_t g[32];
    uid_t r = 9, e = 9, s = 9;
    int ok, sv[2];
    struct sigaction sa, old;
    pid_t c;

    ok = getuid() == 0 && geteuid() == 0 && getgid() == 0 && getegid() == 0 && getresuid(&r, &e, &s) == 0 && !r && !e && !s;
    check(ok, "ids: this program runs as root (uid, euid, gid, egid 0)");

    c = fork();
    if (c == 0) {                                /* root ছাড়া: gid, গ্রুপ, শেষে uid; তারপর আর ফেরা নয় */
        gid_t in[3] = { 1000, 2000, 70000 };
        if (setgroups(3, in) < 0 || setgid(1000) < 0 || setuid(1000) < 0) _exit(1);
        if (getuid() != 1000 || geteuid() != 1000 || getgid() != 1000 || getegid() != 1000) _exit(2);
        if (getgroups(0, NULL) != 3 || getgroups(32, g) != 3 || g[0] != 1000 || g[2] != 70000) _exit(3);
        errno = 0;
        if (getgroups(2, g) != -1 || errno != EINVAL) _exit(4);
        errno = 0;
        if (setuid(0) != -1 || errno != EPERM || seteuid(0) != -1 || setgid(0) != -1 || setgroups(0, NULL) != -1) _exit(5);
        c = fork();                              /* fork আর exec-এ থাকে */
        if (c == 0) {
            if (getuid() != 1000 || getgroups(0, NULL) != 3) _exit(1);
            execl("/bin/sh", "sh", "-c", "test \"$(id -u) $(id -G)\" = \"1000 1000 2000 70000\"", (char *)NULL);
            _exit(127);
        }
        _exit(child_ok(c) ? 0 : 6);
    }
    check(child_ok(c), "ids: setgroups, setgid, setuid drop root for good; fork and exec keep it");

    c = fork();
    if (c == 0) {                                /* সাময়িক: euid বদলে আবার root */
        if (seteuid(1000) < 0 || getuid() != 0 || geteuid() != 1000) _exit(1);
        if (setreuid(-1, 5) != -1 || seteuid(0) < 0 || geteuid() != 0) _exit(2);
        if (setresuid(1000, 1001, 1002) < 0 || getresuid(&r, &e, &s) < 0 || r != 1000 || e != 1001 || s != 1002) _exit(3);
        if (setresuid(-1, 1002, -1) < 0 || geteuid() != 1002 || setreuid(1000, 1000) < 0) _exit(4);
        if (getresuid(&r, &e, &s) < 0 || r != 1000 || e != 1000 || s != 1000) _exit(5);
        _exit(0);
    }
    check(child_ok(c), "ids: seteuid and back, setreuid, setresuid follow Linux's rules");

    memset(&sa, 0, sizeof(sa));                  /* signal আর Unix socket-এ অপর পক্ষ কে */
    sa.sa_sigaction = st42_sig;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;       /* নিচের waitpid যেন EINTR না পায় */
    sigaction(SIGUSR1, &sa, &old);
    ok = socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0;
    c = fork();
    if (c == 0) {
        struct ucred u = { 0, 0, 0 };
        socklen_t n = sizeof(u);
        int p[2];
        /* ধাপ ৪২ঢ: root-কে signal দিতে euid 0 লাগে; si_uid আসল uid-ই বলে */
        if (setgid(1001) < 0 || setreuid(1000, 0) < 0 || kill(getppid(), SIGUSR1) < 0 || setuid(1000) < 0) _exit(1);
        if (socketpair(AF_UNIX, SOCK_STREAM, 0, p) < 0 || getsockopt(p[0], SOL_SOCKET, SO_PEERCRED, &u, &n) < 0) _exit(2);
        if (u.uid != 1000 || u.gid != 1001) _exit(3);
        n = sizeof(u);
        if (getsockopt(sv[1], SOL_SOCKET, SO_PEERCRED, &u, &n) < 0 || u.uid != 0) _exit(4);
        _exit(0);
    }
    ok = child_ok(c) && ok && st42_uid == 1000;
    sigaction(SIGUSR1, &old, NULL);
    if (ok) { close(sv[0]); close(sv[1]); }
    check(ok, "ids: a signal's si_uid and SO_PEERCRED tell the real user");
}

static void chown_on(const char *dir, const char *fs)
{
    char f[96], l[96], d[96], msg[128];
    struct stat sb;
    int ok, fd;
    pid_t c;
    snprintf(f, sizeof(f), "%s/.st42n-f", dir);
    snprintf(l, sizeof(l), "%s/.st42n-l", dir);
    snprintf(d, sizeof(d), "%s/.st42n-d", dir);
    unlink(f); unlink(l); rmdir(d);
    fd = open(f, O_CREAT | O_RDWR, 0644);
    ok = fd >= 0 && symlink(f, l) == 0 && owner_is(f, 0, 0) && owner_is(l, 0, 0);
    ok = ok && chown(f, 1000, 1001) == 0 && owner_is(f, 1000, 1001);
    ok = ok && chown(f, -1, 70000) == 0 && owner_is(f, 1000, 70000);         /* ১৬ বিটের বড় */
    ok = ok && fchown(fd, 3000000000u, -1) == 0 && owner_is(f, 3000000000u, 70000);
    ok = ok && chown(l, 5, 6) == 0 && owner_is(f, 5, 6) && owner_is(l, 0, 0);  /* link ধরে লক্ষ্যে */
    ok = ok && lchown(l, 7, 8) == 0 && owner_is(f, 5, 6) && owner_is(l, 7, 8);
    ok = ok && fchownat(AT_FDCWD, l, 9, -1, AT_SYMLINK_NOFOLLOW) == 0 && owner_is(l, 9, 8);
    ok = ok && chmod(f, 06755) == 0 && chown(f, 0, 0) == 0 && stat(f, &sb) == 0 && (sb.st_mode & 07777) == 0755;
    errno = 0;
    ok = ok && chown("/no/such/file", 1, 1) == -1 && errno == ENOENT;
    if (fd >= 0) close(fd);
    snprintf(msg, sizeof(msg), "chown (%s): chown, fchown, lchown, ids above 65535, symlinks", fs);
    check(ok, msg);
    unlink(f); unlink(l);

    c = fork();                                  /* নতুন ফাইলের মালিক = যে বানাল; umask */
    if (c == 0) {
        if (setgid(1001) < 0 || setuid(1000) < 0 || umask(077) != 022 || umask(077) != 077) _exit(1);
        fd = open(f, O_CREAT | O_WRONLY, 0666);
        if (fd < 0 || mkdir(d, 0777) < 0 || symlink("x", l) < 0) _exit(2);
        if (!owner_is(f, 1000, 1001) || !owner_is(d, 1000, 1001) || !owner_is(l, 1000, 1001)) _exit(3);
        if (mode_of(f) != 0600 || mode_of(d) != 0700) _exit(4);
        rmdir(d);
        umask(0);
        if (mkdir(d, 0777) < 0 || mode_of(d) != 0777) _exit(5);
        _exit(0);
    }
    ok = child_ok(c) && umask(022) == 022;       /* সন্তানের umask মা-র নয় */
    snprintf(msg, sizeof(msg), "chown (%s): new files belong to their maker, umask sets their mode", fs);
    check(ok, msg);
    unlink(f); unlink(l); rmdir(d);
}

static void test_phase42n_tools(void)
{
    char out[1024];
    int st = -1, ok;
    char *id[] = { "/bin/id", NULL };
    /* ধাপ ৪২ae: 1000/1001 নয় — সাইন ইন করা PC-তে সেটা আসল অ্যাকাউন্ট, তখন ls নামটা দেখায় */
    char *sh[] = { "/bin/sh", "-c", "cd /home; echo x > .st42n; chown 60000:60001 .st42n; ls -l .st42n; chgrp root .st42n; ls -l .st42n; rm .st42n", NULL };
    ok = run_capture(id, out, sizeof(out), &st) >= 0 && !strncmp(out, "uid=0(root) gid=0(root) groups=0(root)", 38);
    check(ok, "id: uid=0(root) gid=0(root) groups=0(root)");
    ok = run_capture(sh, out, sizeof(out), &st) >= 0 && strstr(out, " 60000 ") && strstr(out, " 60001 ") && strstr(out, " root ");
    check(ok, "chown USER:GROUP and chgrp work, ls -l shows owner and group");
}

static void test_phase42n(void)
{
    test_phase42n_ids();
    chown_on("/tmp", "tmpfs");
    mkdir("/home/.st42m", 0777);                 /* ধাপ ৪২ঢ: uid 1000 এখানে লিখবে */
    chmod("/home/.st42m", 0777);
    chown_on("/home/.st42m", "ext2");
    rmdir("/home/.st42m");
    test_phase42n_tools();
}

/* ---------- ধাপ ৪২ঢ: অনুমতি যাচাই ----------
 * root (পরীক্ষা নিজে) সাজায়, সন্তান uid 1000 হয়ে চেষ্টা করে। সন্তানের exit code = কোন ধাপে মেলেনি (0 = সব ঠিক) */
static int fails(int r, int want)                /* r = কলের ফল (আগে errno = 0) */
{
    int ok = r == -1 && errno == want;
    errno = 0;
    return ok;
}
#define STEP(cond) do { n++; if (!(cond)) _exit(n); } while (0)

static void be_user(unsigned u, unsigned g, int ngrp, const gid_t *grp)
{
    if (setgroups((size_t)ngrp, grp) < 0 || setgid(g) < 0 || setuid(u) < 0) _exit(99);
    errno = 0;
}
static void put_file(const char *p, unsigned u, unsigned g, int mode)
{
    int fd = open(p, O_CREAT | O_WRONLY | O_TRUNC, 0600);
    if (fd >= 0) { if (write(fd, "hello\n", 6) != 6) { } close(fd); }
    chown(p, u, g);
    chmod(p, (mode_t)mode);
}
static int result(pid_t c, char *msg, size_t size, const char *what)
{
    int st = -1, r;
    if (c < 0 || waitpid(c, &st, 0) != c) st = -1;
    r = WIFEXITED(st) ? WEXITSTATUS(st) : 200;
    if (r) snprintf(msg, size, "%s (step %d)", what, r);
    else snprintf(msg, size, "%s", what);
    return r == 0;
}
static int open_as(const char *p, int fl)
{
    int fd = open(p, fl);
    if (fd >= 0) close(fd);
    return fd >= 0 ? 0 : -1;
}

static void perm_files(const char *base, const char *fs)
{
    char msg[160], what[120];
    gid_t grp[1] = { 2000 };
    int ok, n = 0;
    pid_t c;
    mkdir(base, 0755);
    chmod(base, 0755);
    if (chdir(base) < 0) { check(0, "permissions: test folder"); return; }
    put_file("other", 0, 0, 0644);    put_file("secret", 0, 0, 0600);
    put_file("mine", 1000, 1000, 0400); put_file("group", 0, 2000, 0640);
    put_file("first", 1000, 2000, 0077);         /* মালিকের বিট নেই, বাকিদের আছে: মালিক তবু পারে না */
    mkdir("dir", 0755); put_file("dir/f", 1000, 1000, 0644);
    mkdir("closed", 0700); put_file("closed/f", 1000, 1000, 0666);
    mkdir("open", 0777); chmod("open", 0777); put_file("open/f", 0, 0, 0600);
    mkdir("sticky", 0777); chmod("sticky", 01777); put_file("sticky/root", 0, 0, 0666); put_file("sticky/me", 1000, 1000, 0644);
    symlink("other", "ln");

    snprintf(what, sizeof(what), "permissions (%s): reading and writing files", fs);
    if ((c = fork()) == 0) {
        be_user(1000, 1000, 1, grp);
        STEP(open_as("other", O_RDONLY) == 0);
        STEP(fails(open_as("other", O_WRONLY), EACCES));
        STEP(fails(open_as("other", O_RDWR), EACCES));
        STEP(fails(open_as("other", O_WRONLY | O_TRUNC), EACCES));
        STEP(fails(truncate("other", 0), EACCES));
        STEP(fails(open_as("secret", O_RDONLY), EACCES));
        STEP(open_as("mine", O_RDONLY) == 0 && fails(open_as("mine", O_WRONLY), EACCES));
        STEP(open_as("group", O_RDONLY) == 0 && fails(open_as("group", O_WRONLY), EACCES));
        STEP(fails(open_as("first", O_RDONLY), EACCES));
        STEP(open_as("ln", O_RDONLY) == 0 && fails(open_as("ln", O_WRONLY), EACCES));
        STEP(fails(open_as("closed/f", O_RDONLY), EACCES));
        { struct stat s; STEP(fails(stat("closed/f", &s), EACCES) && stat("secret", &s) == 0 && s.st_size == 6); }
        STEP(fails(chdir("closed"), EACCES) && fails(open_as("closed", O_RDONLY), EACCES) && chdir("dir/..") == 0);
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), what);
    check(ok, msg);

    snprintf(what, sizeof(what), "permissions (%s): making, deleting, renaming, links", fs);
    n = 0;
    if ((c = fork()) == 0) {
        int fd;
        be_user(1000, 1000, 1, grp);
        STEP(fails(open("dir/new", O_CREAT | O_WRONLY, 0644), EACCES));
        STEP(fails(mkdir("dir/d", 0755), EACCES) && fails(symlink("x", "dir/s"), EACCES));
        STEP(fails(unlink("dir/f"), EACCES) && fails(rename("dir/f", "dir/g"), EACCES));
        STEP(fails(rename("open/f", "dir/g"), EACCES) && fails(rename("dir/f", "open/g"), EACCES));
        STEP((fd = open("open/ro", O_CREAT | O_RDWR, 0400)) >= 0 && write(fd, "x", 1) == 1 && close(fd) == 0);
        STEP(rename("open/f", "open/f2") == 0 && unlink("open/f2") == 0);     /* ফোল্ডারে লেখা যায়, ফাইল যারই হোক */
        STEP(fails(unlink("sticky/root"), EPERM) && fails(rename("sticky/root", "sticky/x"), EPERM));
        STEP(fails(rename("sticky/me", "sticky/root"), EPERM));
        STEP(rename("sticky/me", "sticky/me2") == 0 && unlink("sticky/me2") == 0);
        STEP(fails(rmdir("closed"), EACCES));
        STEP(fails(link("secret", "open/l"), EPERM) && fails(link("other", "open/l"), EPERM));
        STEP(link("mine", "open/l") == 0 && unlink("open/l") == 0);
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), what);
    check(ok, msg);

    snprintf(what, sizeof(what), "permissions (%s): chmod, chown, times, chattr are for the owner", fs);
    n = 0;
    if ((c = fork()) == 0) {
        struct timespec old[2] = { { 1000000000, 0 }, { 1000000000, 0 } };
        int fd, fl = 0x10;
        be_user(1000, 1000, 1, grp);
        STEP(fails(chmod("other", 0777), EPERM) && fails(chown("other", 1000, 1000), EPERM));
        STEP(chmod("mine", 0600) == 0 && open_as("mine", O_WRONLY) == 0);
        STEP(fails(chown("mine", 0, -1), EPERM) && fails(chown("mine", -1, 3000), EPERM) && chown("mine", 1000, 2000) == 0);
        STEP(fails(utimensat(AT_FDCWD, "other", old, 0), EPERM) && fails(utimensat(AT_FDCWD, "other", NULL, 0), EACCES));
        STEP(utimensat(AT_FDCWD, "mine", old, 0) == 0 && utimensat(AT_FDCWD, "sticky/root", NULL, 0) == 0);
        STEP((fd = open("other", O_RDONLY)) >= 0 && fails(fchmod(fd, 0777), EPERM) && fails(fchown(fd, 1000, -1), EPERM));
        STEP(fails(ioctl(fd, 0x40086602UL, &fl), EPERM) && fails(futimens(fd, old), EPERM));
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), what);
    check(ok, msg);

    if (chdir("/") < 0) ok = 0;
    {
        char *rm[] = { "/bin/rm", "-r", (char *)(uintptr_t)base, NULL };
        char out[256];
        int st;
        run_capture(rm, out, sizeof(out), &st);
        check(access(base, F_OK) < 0, "permissions: root still deletes everything");
    }
}

static void perm_programs(void)
{
    char msg[160];
    int ok, n = 0;
    pid_t c;
    char *cp[] = { "/bin/cp", "/bin/true", "/home/.st42p", NULL };
    char out[256];
    int st;
    run_capture(cp, out, sizeof(out), &st);
    chmod("/home/.st42p", 0700);
    if ((c = fork()) == 0) {
        be_user(1000, 1000, 0, NULL);
        STEP(fails(execl("/home/.st42p", "x", (char *)NULL), EACCES));
        STEP(fails(access("/home/.st42p", X_OK), EACCES) && fails(access("/home/.st42p", R_OK), EACCES) && access("/home/.st42p", F_OK) == 0);
        STEP(access("/bin/true", R_OK | X_OK) == 0 && fails(access("/bin/true", W_OK), EACCES) && fails(access("/etc", W_OK), EACCES));
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), "permissions: execve and access follow the mode");
    check(ok, msg);

    chmod("/home/.st42p", 0711);                 /* চালানো যায়, পড়া যায় না; আর setuid বিট উপেক্ষা */
    n = 0;
    if ((c = fork()) == 0) {
        be_user(1000, 1000, 0, NULL);
        STEP(fails(open_as("/home/.st42p", O_RDONLY), EACCES));
        execl("/home/.st42p", "x", (char *)NULL);
        _exit(2);
    }
    ok = result(c, msg, sizeof(msg), "permissions: a program can run without being readable");
    check(ok, msg);
    cp[1] = "/bin/id";
    run_capture(cp, out, sizeof(out), &st);
    chmod("/home/.st42p", 04755);
    n = 0;
    if ((c = fork()) == 0) {
        int fd = open("/tmp/.st42p-out", O_CREAT | O_TRUNC | O_WRONLY, 0666);
        be_user(1000, 1000, 0, NULL);
        dup2(fd, 1);
        execl("/home/.st42p", "id", "-u", (char *)NULL);
        _exit(3);
    }
    ok = result(c, msg, sizeof(msg), "permissions: the setuid bit gives nobody root");
    check(ok && file_has("/tmp/.st42p-out", "1000", "1000"), msg);
    unlink("/tmp/.st42p-out");

    n = 0;
    if ((c = fork()) == 0) {                     /* euid 1000, আসল uid 0: access() আসলটা দেখে, AT_EACCESS কার্যকরটা */
        chmod("/home/.st42p", 0700);
        STEP(seteuid(1000) == 0 && access("/home/.st42p", R_OK) == 0);
        errno = 0;
        STEP(fails(faccessat(AT_FDCWD, "/home/.st42p", R_OK, AT_EACCESS), EACCES));
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), "permissions: access uses the real uid, AT_EACCESS the effective one");
    check(ok, msg);
    unlink("/home/.st42p");
}

static void perm_system(void)
{
    static const char *const shut[] = { "/dev/fb0", "/dev/kbd", "/dev/keyev", "/dev/mouse", "/dev/console", "/dev/serial0",
                                        "/dev/kmsg", "/dev/firewall-ask", "/dev/wlan0", NULL };
    char msg[160], kb[512];
    struct timespec now;
    struct stat s;
    int ok, i, fd, n = 0, pfd[2];
    pid_t c, root, victim;
    if ((c = fork()) == 0) {
        be_user(1000, 1000, 0, NULL);
        for (i = 0; shut[i]; i++) if (stat(shut[i], &s) == 0) STEP(fails(open_as(shut[i], O_RDONLY), EACCES));
        n = 20;
        STEP(open_as("/dev/null", O_RDWR) == 0 && open_as("/dev/urandom", O_RDONLY) == 0 && open_as("/dev/zero", O_RDONLY) == 0);
        STEP(stat("/dev/dsp", &s) < 0 || (s.st_mode & 0777) == 0666);
        STEP(open_as("/dev/firewall", O_RDONLY) == 0 && fails(open_as("/dev/firewall", O_WRONLY), EACCES));      /* ৪২ধ: নিয়ম দেখা যায়, বদলানো নয় */
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), "permissions: screen, keyboard, disks and logs in /dev are root's; null, random, sound are not");
    {
        char dev[64], path[256], fs[32];
        static char m[4096];
        if (rozos_mounts(m, sizeof(m)) >= 0 && sscanf(m, "%63s %255s %31s", dev, path, fs) == 3) {
            snprintf(kb, sizeof(kb), "%s%s", dev[0] == '/' ? "" : "/dev/", dev);
            if (stat(kb, &s) == 0) ok = ok && (s.st_mode & 0777) == 0600;
        }
    }
    check(ok, msg);

    clock_gettime(CLOCK_REALTIME, &now);
    n = 0;
    if ((c = fork()) == 0) {
        be_user(1000, 1000, 0, NULL);
        STEP(fails(mount("tmpfs", "/tmp", "tmpfs", 0, NULL), EPERM) && fails(umount("/tmp"), EPERM));
        STEP(fails(clock_settime(CLOCK_REALTIME, &now), EPERM));
        STEP(fails(rozos_delete_module("x"), EPERM));
        STEP(fails(rozos_netconfig(0, 0, 0, 0), EPERM));
        STEP(rozos_kcmd("lspci", kb, sizeof(kb)) >= 0 && rozos_kcmd("bootlog", kb, sizeof(kb)) < 0 && rozos_kcmd("kbench", kb, sizeof(kb)) < 0);
        errno = 0;
        STEP(fails(setpriority(PRIO_PROCESS, 0, -5), EACCES) && setpriority(PRIO_PROCESS, 0, 5) == 0);
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), "permissions: mount, clock, modules and network settings are root's");
    check(ok, msg);

    root = getpid();                             /* অন্যের প্রোগ্রাম */
    ok = pipe(pfd) == 0;
    if ((victim = fork()) == 0) { be_user(1000, 1000, 0, NULL); if (write(pfd[1], "r", 1) != 1) { } for (;;) pause(); }
    ok = ok && read(pfd[0], kb, 1) == 1;
    n = 0;
    if ((c = fork()) == 0) {
        be_user(1001, 1001, 0, NULL);
        STEP(fails(kill(root, 0), EPERM) && fails(kill(victim, SIGTERM), EPERM));
        STEP(fails(setpriority(PRIO_PROCESS, victim, 10), EPERM));
        STEP(fails(kill(1, SIGKILL), EPERM));
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), "permissions: nobody stops another user's program") && ok;
    n = 0;
    if ((c = fork()) == 0) { be_user(1000, 1000, 0, NULL); STEP(kill(victim, SIGTERM) == 0); _exit(0); }
    ok = child_ok(c) && ok;
    if (!ok) kill(victim, SIGKILL);
    waitpid(victim, &i, 0);
    close(pfd[0]); close(pfd[1]);
    check(ok, msg);

    fd = shm_open("/st42n", O_CREAT | O_RDWR, 0600);
    n = 0;
    if ((c = fork()) == 0) {
        be_user(1000, 1000, 0, NULL);
        STEP(fails(shm_open("/st42n", O_RDWR, 0600), EACCES) && fails(shm_unlink("/st42n"), EACCES));
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), "permissions: shared memory belongs to its maker") && fd >= 0;
    if (fd >= 0) close(fd);
    shm_unlink("/st42n");
    check(ok, msg);

    put_file("/home/.st42n-t", 0, 0, 0644);      /* /tmp-এর ফাঁদ: অন্যের symlink ধরে root-ও যায় না */
    ok = stat("/tmp", &s) == 0 && (s.st_mode & 07777) == 01777;
    symlink("/home/.st42n-t", "/tmp/.st42n-trap");
    lchown("/tmp/.st42n-trap", 1000, 1000);
    errno = 0;
    ok = ok && fails(open_as("/tmp/.st42n-trap", O_WRONLY), EACCES);
    lchown("/tmp/.st42n-trap", 0, 0);
    ok = ok && open_as("/tmp/.st42n-trap", O_WRONLY) == 0;
    unlink("/tmp/.st42n-trap");
    unlink("/home/.st42n-t");
    check(ok, "permissions: /tmp is 1777, and even root does not follow another user's link there");
}

static void test_phase42n_perm(void)
{
    char cwd[256];
    if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, "/");
    perm_files("/tmp/.st42n", "tmpfs");
    perm_files("/home/.st42n", "ext2");
    perm_programs();
    perm_system();
    if (chdir(cwd) < 0) { }
}

/* ---------- ধাপ ৪২ণ: অ্যাকাউন্ট আর rozauthd ----------
 * নিজের একটা rozauthd (--test DIR) চালিয়ে: PC-র আসল /etc/passwd, /etc/shadow ছোঁয়া হয় না */
#define A42 "/home/.st42o"
#define A42S A42 "/sock"
static int a42(int op, unsigned fl, const char *auth, const char *authpw, const char *user, const char *pw, const char *adminpw)
{
    const char *s[RA_NSTR] = { 0 };
    s[RA_AUTH] = auth; s[RA_AUTHPW] = authpw; s[RA_USER] = user; s[RA_USERPW] = pw; s[RA_ADMINPW] = adminpw;
    return ra_call(A42S, op, fl, s, NULL, 0);
}
static int a42_run(int op, const char *auth, const char *authpw, const char *user, const char *pw, char *const argv[], const char *input,
                   char *out, size_t size)      /* exit code, বা < 0 ra ভুল; লেখা out-এ */
{
    const char *s[RA_NSTR] = { 0 };
    int o[2], i[2], io[3], r, st = -1;
    size_t n = 0;
    ssize_t k;
    s[RA_AUTH] = auth; s[RA_AUTHPW] = authpw; s[RA_USER] = user; s[RA_USERPW] = pw; s[RA_TERM] = "x;evil";
    if (pipe(o) < 0 || pipe(i) < 0) return -EMFILE;
    if (input && write(i[1], input, strlen(input)) < 0) { }
    close(i[1]);
    io[0] = i[0]; io[1] = io[2] = o[1];
    r = ra_run(A42S, op, s, argv, io, &st);
    close(o[1]); close(i[0]);
    while (n + 1 < size && (k = read(o[0], out + n, size - 1 - n)) > 0) n += (size_t)k;
    out[n] = 0;
    close(o[0]);
    return r < 0 ? r : st;
}
static pid_t a42_start(void)
{
    char *av[] = { "/bin/rozauthd", "--test", A42, NULL };
    int i, fd;
    pid_t c = fork();
    if (c == 0) {
        setenv("LD_PRELOAD", "/nope.so", 1);
        execv(av[0], av);
        _exit(127);
    }
    for (i = 0; i < 100; i++) {
        if ((fd = ra_connect(A42S)) >= 0) { close(fd); break; }
        usleep(50000);
    }
    return c;
}

static void test_phase42o(void)
{
    static char big[4096];
    char msg[160];
    struct stat st, s2;
    char *id[] = { "id", "-u", NULL }, *envp[] = { "env", NULL }, *ex[] = { "sh", "-c", "pwd; exit 7", NULL }, *none[] = { "no-such-program", NULL };
    char *rmv[] = { "/bin/rm", "-r", A42, NULL };
    int n = 0, ok, r, wst;
    pid_t d, c;
    long long t0;
    mkdir(A42, 0755);
    chmod(A42, 0755);
    d = a42_start();

    ok = a42(RA_ADD, 0, NULL, NULL, "bimal", "", NULL) == RA_ENEEDADMIN && a42(RA_ADD, RA_F_ADMIN, NULL, NULL, "bimal", "", NULL) == RA_EADMINPW &&
         a42(RA_ADD, 0, NULL, NULL, "Bad:Name", "x", "y") == RA_ENAME && a42(RA_ADD, 0, NULL, NULL, "root", "x", "y") == RA_ENAME &&
         a42(RA_ADD, 0, NULL, NULL, "bimal", "a\nroot::0:0", "y") == RA_EPW;
    check(ok, "accounts: bad names, an Administrator without a password and a first account without an admin password are refused");
    ok = a42(RA_ADD, 0, NULL, NULL, "bimal", "", "boss pw") == 0 && a42(RA_ADD, RA_F_ADMIN, NULL, NULL, "asha", "আশা 123", NULL) == 0 &&
         a42(RA_ADD, 0, NULL, NULL, "asha", "x", NULL) == RA_EEXIST;
    check(ok, "accounts: adding a Standard user (no password), an admin password and an Administrator");
    ok = stat(A42 "/home/bimal", &st) == 0 && (st.st_mode & 07777) == 0700 && st.st_uid >= 1000 && stat(A42 "/home/asha/Desktop", &s2) == 0 &&
         s2.st_uid == st.st_uid + 1 && stat(A42 "/etc/shadow", &s2) == 0 && (s2.st_mode & 07777) == 0600 && !s2.st_uid &&
         stat(A42 "/home/Public", &s2) == 0 && (s2.st_mode & 07777) == 01777 && !file_has(A42 "/etc/shadow", "boss", "boss") &&
         file_has(A42 "/etc/shadow", "asha:$pbkdf2-sha256$", "root:$pbkdf2-sha256$");
    check(ok, "accounts: own folder 0700, shared Public, /etc/shadow 0600 with hashes only");

    ok = a42(RA_VERIFY, 0, NULL, NULL, "asha", "আশা 123", NULL) == 0 && a42(RA_VERIFY, 0, NULL, NULL, "bimal", "", NULL) == 0;
    t0 = (long long)rozos_now_ms();
    ok = ok && a42(RA_VERIFY, 0, NULL, NULL, "asha", "আশা 124", NULL) == RA_EWRONG && a42(RA_VERIFY, 0, NULL, NULL, "nobody1", "x", NULL) == RA_EWRONG;
    check(ok && (long long)rozos_now_ms() - t0 >= 900, "passwords: right one passes, wrong one is refused after a delay");

    if ((c = fork()) == 0) {                     /* bimal (Standard) হয়ে */
        struct ra_req q;
        int fd;
        be_user(st.st_uid, st.st_gid, 0, NULL);
        STEP(a42(RA_ADD, 0, NULL, NULL, "evil", "x", NULL) == RA_EDENIED);
        STEP(a42(RA_TYPE, RA_F_ADMIN, "bimal", "", "bimal", NULL, NULL) == RA_EDENIED);
        STEP(a42(RA_PASSWD, 0, "bimal", "", "asha", "x", NULL) == RA_EDENIED);
        STEP(a42(RA_VERIFY, 0, NULL, NULL, "asha", "আশা 123", NULL) == RA_EDENIED);
        STEP(a42_run(RA_RUN, "bimal", "", NULL, NULL, id, NULL, big, sizeof(big)) == RA_EDENIED);
        STEP(a42_run(RA_RUN, "admin", "wrong", NULL, NULL, id, NULL, big, sizeof(big)) == RA_EWRONG);
        STEP(a42_run(RA_RUN, "admin", "boss pw", NULL, NULL, id, NULL, big, sizeof(big)) == 0 && !strcmp(big, "0\n"));
        STEP(a42_run(RA_RUN, "asha", "আশা 123", NULL, NULL, id, NULL, big, sizeof(big)) == 0 && !strcmp(big, "0\n"));
        setenv("LD_PRELOAD", "/tmp/evil.so", 1);
        setenv("PATH", "/tmp", 1);
        STEP(a42_run(RA_RUN, "admin", "boss pw", NULL, NULL, envp, NULL, big, sizeof(big)) == 0);
        STEP(!strstr(big, "LD_PRELOAD") && strstr(big, "PATH=/bin:") && strstr(big, "USER=root\n") && strstr(big, "TERM=rozos\n"));
        errno = 0;
        STEP(fails(open_as(A42 "/etc/shadow", O_RDONLY), EACCES) && fails(open_as(A42 "/var/log/auth.log", O_RDONLY), EACCES));
        STEP(a42(RA_PASSWD, 0, "bimal", "", "bimal", "mine", NULL) == 0);
        STEP(a42(RA_PASSWD, 0, "bimal", "", "bimal", "other", NULL) == RA_EWRONG);
        STEP(a42(RA_PASSWD, 0, "bimal", "mine", "bimal", "", NULL) == 0);
        STEP((fd = ra_connect(A42S)) >= 0);      /* আবোলতাবোল অনুরোধে সার্ভিস টিকে থাকে */
        memset(&q, 0xff, sizeof(q));
        STEP(write(fd, &q, sizeof(q)) == (ssize_t)sizeof(q) && read(fd, &q, sizeof(q)) <= 0);
        close(fd);
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), "runas: a Standard user needs the admin password, and gets a clean environment");
    check(ok, msg);

    ok = chdir("/usr") == 0;
    r = a42_run(RA_RUN, NULL, NULL, NULL, NULL, ex, NULL, big, sizeof(big));
    ok = ok && r == 7 && !strcmp(big, "/usr\n") && a42_run(RA_RUN, NULL, NULL, NULL, NULL, none, NULL, big, sizeof(big)) == 127;
    if (chdir("/") < 0) ok = 0;
    check(ok, "runas: keeps the folder, gives back the exit code");

    r = a42_run(RA_LOGIN, NULL, NULL, "asha", "আশা 123", NULL, "id -un\necho $HOME $USER\npwd\ncat " A42 "/etc/shadow\nexit 5\n", big, sizeof(big));
    ok = r == 5 && strstr(big, A42 "/home/asha asha\n") && !strstr(big, "pbkdf2");
    r = a42_run(RA_LOGIN, NULL, NULL, "bimal", "", NULL, "exit 3\n", big, sizeof(big));
    check(ok && r == 3, "login: the shell runs as that user, in their own folder");
    if ((c = fork()) == 0) {                     /* অচেনা একজন: পাসওয়ার্ড ছাড়া অ্যাকাউন্টে ঢুকতে পারে না */
        be_user(1999, 1999, 0, NULL);
        _exit(a42_run(RA_LOGIN, NULL, NULL, "bimal", "", NULL, "exit 0\n", big, sizeof(big)) == RA_EBLANK ? 0 : 1);
    }
    check(child_ok(c), "login: an account without a password is not open to other users' programs");

    {   /* নকল সার্ভিস: root নয় এমন কেউ /run/-এ নাম নিতে পারে না, অন্য নামে নিলেও client কথা বলে না */
        int p[2];
        char b;
        ok = pipe(p) == 0;
        if ((c = fork()) == 0) {
            struct sockaddr_un a;
            int s = socket(AF_UNIX, SOCK_STREAM, 0), s2n = socket(AF_UNIX, SOCK_STREAM, 0);
            be_user(1000, 1000, 0, NULL);
            memset(&a, 0, sizeof(a));
            a.sun_family = AF_UNIX;
            strcpy(a.sun_path, "/run/.st42o");
            STEP(fails(bind(s, (struct sockaddr *)&a, sizeof(a)), EACCES));
            strcpy(a.sun_path, "/tmp/.st42o-fake");
            STEP(bind(s2n, (struct sockaddr *)&a, sizeof(a)) == 0 && listen(s2n, 2) == 0 && write(p[1], "x", 1) == 1);
            pause();
            _exit(0);
        }
        close(p[1]);
        ok = ok && read(p[0], &b, 1) == 1 && ra_connect("/tmp/.st42o-fake") == RA_EFAKE;
        close(p[0]);
        kill(c, SIGKILL);
        waitpid(c, &wst, 0);
        check(ok, "accounts: a fake service is refused, and only root takes a name in /run");
    }

    {   /* runas মারা গেলে তার কাজও থামে */
        char *sl[] = { "sh", "-c", "echo $$; sleep 60", NULL };
        const char *s[RA_NSTR] = { 0 };
        int o[2], io[3], pid = 0, k, fds[4];
        ok = pipe(o) == 0;
        io[0] = open("/dev/null", O_RDWR); io[1] = io[2] = o[1];
        memcpy(fds, io, sizeof(io));
        fds[3] = open("/", O_RDONLY);
        k = ra_send(A42S, RA_RUN, 0, s, sl, fds);
        ok = ok && k >= 0 && ra_reply(k, NULL, 0, NULL) == 0 && read(o[0], big, 32) > 0;
        pid = ok ? atoi(big) : 0;
        close(k);
        for (k = 0; k < 40 && pid && kill(pid, 0) == 0; k++) usleep(50000);
        check(ok && pid > 1 && kill(pid, 0) < 0, "runas: its program ends when runas is gone");
        close(o[0]); close(o[1]); close(io[0]); close(fds[3]);
    }

    {   /* pty: root ছাড়া কেউ অন্যের গ্রুপ সামনে আনতে পারে না */
        int m, sl;
        ok = openpty(&m, &sl, NULL, NULL, NULL) == 0;
        if (ok && (c = fork()) == 0) {
            pid_t rootpg = getpgrp();
            be_user(1000, 1000, 0, NULL);
            STEP(fails(tcsetpgrp(sl, rootpg), EPERM));
            STEP(setpgid(0, 0) == 0 && tcsetpgrp(sl, getpgrp()) == 0);
            _exit(0);
        }
        ok = ok && result(c, msg, sizeof(msg), "terminals: a user cannot aim Ctrl+C at somebody else's programs");
        check(ok, msg);
        close(m); close(sl);
    }

    ok = a42(RA_TYPE, 0, NULL, NULL, "asha", NULL, NULL) == 0 && a42(RA_TYPE, RA_F_ADMIN, NULL, NULL, "bimal", NULL, NULL) == RA_EADMINPW &&
         a42(RA_PASSWD, 0, NULL, NULL, "admin", "", NULL) == RA_ELASTADMIN && a42(RA_TYPE, RA_F_ADMIN, NULL, NULL, "asha", NULL, NULL) == 0 &&
         a42(RA_PASSWD, 0, NULL, NULL, "admin", "", NULL) == 0 && a42(RA_TYPE, 0, NULL, NULL, "asha", NULL, NULL) == RA_ELASTADMIN &&
         a42(RA_DEL, 0, NULL, NULL, "asha", NULL, NULL) == RA_ELASTADMIN;
    check(ok, "accounts: there is always an administrator or an admin password left");

    symlink("/home", A42 "/home/bimal/out");     /* ফোল্ডারে বাইরের দিকে symlink: মোছায় বাইরে হাত পড়ে না */
    symlink(A42 "/home/asha", A42 "/home/bimal/asha");
    ok = a42(RA_DEL, RA_F_FILES, NULL, NULL, "bimal", NULL, NULL) == 0 && access(A42 "/home/bimal", F_OK) < 0 && access("/home", F_OK) == 0 &&
         access(A42 "/home/asha/Desktop", F_OK) == 0 && !file_has(A42 "/etc/passwd", "bimal", "bimal") && !file_has(A42 "/etc/shadow", "bimal", "bimal");
    ok = ok && a42(RA_ADD, 0, NULL, NULL, "chitra", "c", NULL) == 0 && stat(A42 "/home/chitra", &st) == 0 &&
         a42(RA_DEL, 0, NULL, NULL, "chitra", NULL, NULL) == 0 && a42(RA_ADD, 0, NULL, NULL, "dola", "d", NULL) == 0 &&
         stat(A42 "/home/dola", &s2) == 0 && s2.st_uid != st.st_uid;
    ok = ok && a42(RA_ADD, 0, NULL, NULL, "chitra", "c", NULL) == 1000 && file_has(A42 "/etc/passwd", "chitra:x:", "/home/chitra:");
    check(ok, "accounts: deleting with files stays inside the folder; a kept folder never goes to somebody else");

    ok = file_has(A42 "/var/log/auth.log", "runas id -u: started", "wrong password") && !file_has(A42 "/var/log/auth.log", "boss pw", "boss pw");
    check(ok, "accounts: auth.log has who asked for what, without passwords");
    if (d > 0) { kill(d, SIGTERM); waitpid(d, &wst, 0); }
    run_capture(rmv, big, sizeof(big), &wst);
    check(access(A42, F_OK) < 0, "accounts: the test service stops and leaves nothing");
}

static void test_phase40i_chmod(void)
{
    chmod_on("/tmp", "tmpfs");
    chmod_on("/home", "ext2");
}

/* ধাপ ৪০ঞ: বাংলা C reference, ioctl(FIONBIO), থ্রেডে একসাথে fopen */
static void test_phase40j_cref_bn(void)
{
    const cref_entry *e;
    char en_sum[160], *t;
    int ok, old, st = -1, p[2];
    pid_t pid;
    char buf[4096];
    size_t got = 0;
    char *cargv[] = { "cref", "-b", "printf", NULL };
    char *cenv[] = { "PATH=/bin", "HOME=/tmp", NULL };

    if (cref_load(NULL) <= 0) { check(0, "cref bn: cref_load"); return; }
    old = cref_set_lang(0);
    e = cref_find("printf");
    ok = e && cref_has_bn(e) && cref_bn_count() >= 215 && cref_has_bn(cref_find("for")) &&
         cref_has_bn(cref_find("strtol")) && cref_has_bn(cref_find("sqrt"));
    check(ok, "cref bn: Bangla pages load and join the English ones (>= 215)");
    snprintf(en_sum, sizeof(en_sum), "%s", e ? e->summary : "");
    cref_set_lang(1);
    e = cref_find("printf");
    t = e ? cref_format(e, 70) : NULL;
    ok = e && (unsigned char)e->summary[0] >= 0x80 && strcmp(e->summary, en_sum) &&
         strstr(e->example, "printf") && t && strstr(t, "বিবরণ") && strstr(t, "printf(");
    free(t);
    cref_set_lang(0);
    e = cref_find("printf");
    ok = ok && e && !strcmp(e->summary, en_sum);
    check(ok, "cref bn: switching language changes the text, code and names stay English");
    cref_set_lang(old);

    ok = 0;
    if (pipe(p) == 0) {
        pid = fork();
        if (pid == 0) {
            dup2(p[1], 1);
            close(p[0]); close(p[1]);
            execve("/bin/cref", cargv, cenv);
            _exit(127);
        }
        close(p[1]);
        for (;;) {
            ssize_t r = read(p[0], buf + got, sizeof(buf) - 1 - got);
            if (r <= 0) break;
            got += (size_t)r;
            if (got >= sizeof(buf) - 1) break;
        }
        buf[got] = 0;
        close(p[0]);
        if (pid > 0) waitpid(pid, &st, 0);
        ok = WIFEXITED(st) && WEXITSTATUS(st) == 0 && strstr(buf, "বিবরণ") && strstr(buf, "printf");
    }
    check(ok, "cref -b printf shows the Bangla page");
}

static void test_phase40j_fionbio(void)
{
    int sv[2], on = 1, off = 0, ok;
    char c;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0) { check(0, "FIONBIO: socketpair"); return; }
    ok = ioctl(sv[0], FIONBIO, &on) == 0 && (fcntl(sv[0], F_GETFL) & O_NONBLOCK);
    errno = 0;
    ok = ok && read(sv[0], &c, 1) < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
    ok = ok && write(sv[1], "z", 1) == 1 && read(sv[0], &c, 1) == 1 && c == 'z';
    ok = ok && ioctl(sv[0], FIONBIO, &off) == 0 && !(fcntl(sv[0], F_GETFL) & O_NONBLOCK);
    errno = 0;
    ok = ok && ioctl(sv[0], FIONBIO, NULL) < 0 && errno == EFAULT;
    close(sv[0]); close(sv[1]);
    check(ok, "ioctl(FIONBIO) turns O_NONBLOCK on and off (socketpair)");
}

#define FOPEN_THREADS 4
#define FOPEN_ROUNDS 60
static int fopen_bad[FOPEN_THREADS];

static void *fopen_worker(void *arg)
{
    int id = (int)(long)arg, i, k;
    char path[64], line[64];
    for (i = 0; i < FOPEN_ROUNDS; i++) {
        FILE *f[3];
        for (k = 0; k < 3; k++) {
            snprintf(path, sizeof(path), "/tmp/fo-%d-%d", id, k);
            f[k] = fopen(path, "w");
            if (!f[k]) fopen_bad[id]++;
        }
        for (k = 0; k < 3; k++) if (f[k]) fprintf(f[k], "t%d f%d r%d\n", id, k, i);
        for (k = 0; k < 3; k++) if (f[k]) fclose(f[k]);
        for (k = 0; k < 3; k++) {
            FILE *r;
            char want[64];
            snprintf(path, sizeof(path), "/tmp/fo-%d-%d", id, k);
            snprintf(want, sizeof(want), "t%d f%d r%d\n", id, k, i);
            r = fopen(path, "r");
            if (!r || !fgets(line, sizeof(line), r) || strcmp(line, want)) fopen_bad[id]++;
            if (r) fclose(r);
        }
    }
    for (k = 0; k < 3; k++) {
        snprintf(path, sizeof(path), "/tmp/fo-%d-%d", id, k);
        unlink(path);
    }
    return NULL;
}

static void test_phase40j_fopen_threads(void)
{
    pthread_t th[FOPEN_THREADS];
    int i, n = 0, bad = 0;
    for (i = 0; i < FOPEN_THREADS; i++) {
        fopen_bad[i] = 0;
        if (pthread_create(&th[i], NULL, fopen_worker, (void *)(long)i) == 0) n++;
        else fopen_bad[i] = 1000;
    }
    for (i = 0; i < FOPEN_THREADS; i++) if (fopen_bad[i] != 1000) pthread_join(th[i], NULL);
    for (i = 0; i < FOPEN_THREADS; i++) bad += fopen_bad[i];
    check(n == FOPEN_THREADS && bad == 0, "fopen/fclose from 4 threads at once: every file gets its own slot");
}

/* ধাপ ৪০ট: POSIX-এর বাংলা পাতা */
static void test_phase40k_cref_bn(void)
{
    static const char *const names[] = { "read", "open", "fork", "pthread_create", "socket",
                                         "tcgetattr", "wcwidth", "dlopen", NULL };
    const cref_entry *e;
    int i, ok, old;
    char *t;
    if (cref_load(NULL) <= 0) { check(0, "cref bn POSIX: cref_load"); return; }
    ok = cref_bn_count() >= 356;
    for (i = 0; names[i]; i++) ok = ok && cref_has_bn(cref_find(names[i]));
    old = cref_set_lang(1);
    e = cref_find("pthread_mutex_lock");
    t = e ? cref_format(e, 70) : NULL;
    ok = ok && t && strstr(t, "বিবরণ") && strstr(t, "pthread_mutex_lock(");
    free(t);
    cref_set_lang(old);
    check(ok, "cref bn: POSIX pages (files, processes, threads, network, text, wide, misc) in Bangla");
}

/* ধাপ ৪০ঠ: সব পাতার বাংলা (rozgfx … C++), নতুন পাতা ui_caption / rozos_tty_raw */
static void test_phase40l_cref_bn(void)
{
    static const char *const names[] = { "gfx_init", "ui_caption", "ui_assoc_get", "ui_disk_name",
                                         "game_run", "rozos_tty_raw", "lua_pcall", "sqlite3_open",
                                         "ug_acrylic", "cpp-hello", "std::vector", NULL };
    int i, ok;
    if (cref_load(NULL) <= 0) { check(0, "cref bn all: cref_load"); return; }
    ok = cref_bn_count() == cref_count();
    for (i = 0; names[i]; i++) ok = ok && cref_has_bn(cref_find(names[i]));
    ok = ok && cref_find("gfx_custom_title") == cref_find("gfx_init") &&
         cref_find("ui_recent_add") == cref_find("ui_filedlg") &&
         cref_find("rozos_netinfo6") == cref_find("rozos_netinfo");
    check(ok, "cref bn: every page has Bangla; new pages for the missing rozgfx/rozui/rozos.h functions");
}

/* ধাপ ৪০ড: help আর C reference-এর একটাই ভাষার পছন্দ, বাংলা help পাতা */
static int run_capture_env(char *const argv[], char *const envp[], char *buf, size_t n)
{
    int p[2], st = -1;
    size_t got = 0;
    pid_t pid;
    buf[0] = '\0';
    if (pipe(p) < 0) return -1;
    pid = fork();
    if (pid == 0) {
        dup2(p[1], 1);
        dup2(p[1], 2);
        close(p[0]); close(p[1]);
        execve(argv[0], argv, envp);
        _exit(127);
    }
    close(p[1]);
    for (;;) {
        ssize_t r = read(p[0], buf + got, n - 1 - got);
        if (r <= 0) break;
        got += (size_t)r;
        if (got >= n - 1) break;
    }
    buf[got] = '\0';
    close(p[0]);
    if (pid > 0) waitpid(pid, &st, 0);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void test_phase40m_lang(void)
{
    static char buf[16384];
    char *old_home = getenv("HOME") ? strdup(getenv("HOME")) : NULL;
    char *old_rl = getenv("ROZ_LANG") ? strdup(getenv("ROZ_LANG")) : NULL;
    int ok, fd;
    char *a_save[] = { "/bin/rozhelp", "-b", NULL };
    char *a_keys[] = { "/bin/rozhelp", "-b", "keys", NULL };
    char *a_smp[] = { "/bin/rozhelp", "-b", "zz-langtest", NULL };   /* ধাপ ৪০ত: সব পাতা অনূদিত, তাই একটা অস্থায়ী English-only পাতা */
    char *a_en[] = { "/bin/rozhelp", "-e", "keys", NULL };
    char *e_term[] = { "PATH=/bin", "HOME=/tmp/langtest", "TERM=rozos", NULL };
    char *e_cons[] = { "PATH=/bin", "HOME=/tmp/langtest", "TERM=linux", NULL };

    mkdir("/tmp/langtest", 0755);
    unlink("/tmp/langtest/.config/rozlang.conf");
    unlink("/tmp/langtest/.config/cref.conf");
    setenv("HOME", "/tmp/langtest", 1);
    unsetenv("ROZ_LANG");
    ok = rozlang_get() == 0 && rozlang_save(1) == 0 && rozlang_get() == 1;
    ok = ok && rozlang_save(0) == 0 && rozlang_get() == 0;
    unlink("/tmp/langtest/.config/rozlang.conf");
    fd = open("/tmp/langtest/.config/cref.conf", O_WRONLY | O_CREAT | O_TRUNC, 0644);   /* ধাপ ৪০ঞ-এর পুরোনো ফাইল */
    ok = ok && fd >= 0 && write(fd, "lang=bn\n", 8) == 8;
    if (fd >= 0) close(fd);
    ok = ok && rozlang_get() == 1;
    setenv("ROZ_LANG", "en", 1);
    ok = ok && rozlang_get() == 0;
    unsetenv("ROZ_LANG");
    unlink("/tmp/langtest/.config/cref.conf");
    check(ok, "rozlang: one choice in ~/.config/rozlang.conf, the old cref.conf still read, ROZ_LANG wins");

    ok = run_capture_env(a_save, e_term, buf, sizeof(buf)) == 0 && strstr(buf, "Bangla") &&
         rozlang_get() == 1;
    check(ok, "help -b alone remembers Bangla (shared with the C reference)");
    ok = run_capture_env(a_keys, e_term, buf, sizeof(buf)) == 0 && strstr(buf, "কী (Keys)") &&
         strstr(buf, "Ctrl+Shift+Esc") && !strstr(buf, "#en-sha");
    ok = ok && run_capture_env(a_keys, e_cons, buf, sizeof(buf)) == 0 && strstr(buf, "Keys\n") &&
         !strstr(buf, "কী (Keys)");
    ok = ok && run_capture_env(a_en, e_term, buf, sizeof(buf)) == 0 && !strstr(buf, "কী (Keys)");
    fd = open("/usr/share/help/zz-langtest.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { (void)!write(fd, "# zz-langtest\nOnly English here.\n", 33); close(fd); }
    ok = ok && fd >= 0 && run_capture_env(a_smp, e_term, buf, sizeof(buf)) == 0 && strstr(buf, "এই পাতার বাংলা এখনো নেই");
    unlink("/usr/share/help/zz-langtest.txt");
    check(ok, "help -b: Bangla page in the Terminal, English on the console, a note where Bangla is missing");
    unlink("/tmp/langtest/.config/rozlang.conf");
    rmdir("/tmp/langtest/.config");
    rmdir("/tmp/langtest");
    if (old_home) { setenv("HOME", old_home, 1); free(old_home); } else unsetenv("HOME");
    if (old_rl) { setenv("ROZ_LANG", old_rl, 1); free(old_rl); }
}

/* ---------- ধাপ ৪০থ: seccomp, prctl, SO_PEERCRED, Unix socket-এর shutdown, তীরের চেহারা ---------- */

static volatile int sys_nr, sys_code, sys_err;
static void on_sigsys(int sig, siginfo_t *si, void *uc)
{
    (void)sig; (void)uc;
    sys_nr = si->si_syscall;
    sys_code = si->si_code;
    sys_err = si->si_errno;
}

/* nr নম্বর syscall-এ act, বাকি সব চলে */
static int filter_one(int nr, unsigned act)
{
    struct sock_filter r[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, nr, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, act),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog p = { sizeof(r) / sizeof(r[0]), r };
    return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &p, 0, 0);
}

static int child_status(int (*fn)(void))
{
    int st = -1;
    pid_t c;
    fflush(stdout);
    c = fork();
    if (c == 0) _exit(fn() ? 0 : 1);
    if (c < 0 || waitpid(c, &st, 0) != c) return -1;
    return st;
}

static void *getppid_thread(void *a) { *(long *)a = getppid() < 0 ? errno : 0; return NULL; }

static int sc_errno(void)
{
    long r = -1;
    pthread_t t;
    int st = -1;
    pid_t c;
    if (prctl(PR_GET_SECCOMP, 0, 0, 0, 0) != 0) return 0;
    if (filter_one(110 /* getppid */, SECCOMP_RET_ERRNO | 77)) return 0;
    if (prctl(PR_GET_SECCOMP, 0, 0, 0, 0) != 2) return 0;
    errno = 0;
    if (getppid() != -1 || errno != 77 || getpid() <= 0) return 0;
    if (pthread_create(&t, NULL, getppid_thread, &r) || pthread_join(t, NULL) || r != 77) return 0;
    /* একই syscall-এ ঢিলে filter যোগ করলেও কড়াটা থাকে; আরও কড়া হলে সেটা */
    if (filter_one(110, SECCOMP_RET_ALLOW) || getppid() != -1) return 0;
    c = fork();
    if (c == 0) _exit(getppid() == -1 && errno == 77 ? 0 : 1);
    return c > 0 && waitpid(c, &st, 0) == c && st == 0;
}

static int sc_args(void)                            /* আর্গুমেন্ট দেখে: write শুধু fd 1-এ */
{
    struct sock_filter r[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 1 /* write */, 0, 3),
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args)),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 1, 1, 0),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EACCES),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog p = { sizeof(r) / sizeof(r[0]), r };
    int fd[2];
    if (pipe(fd) || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 1) return 0;
    if (seccomp(SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &p)) return 0;
    errno = 0;
    return write(fd[1], "x", 1) == -1 && errno == EACCES && write(1, "", 0) == 0;
}

static int sc_trap(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = on_sigsys;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSYS, &sa, NULL);
    if (filter_one(110, SECCOMP_RET_TRAP | 5)) return 0;
    getppid();
    return sys_nr == 110 && sys_code == SYS_SECCOMP && sys_err == 5;
}

static int sc_kill(void)   { filter_one(110, SECCOMP_RET_KILL_PROCESS); getppid(); return 1; }
static int sc_trap0(void)  { filter_one(110, SECCOMP_RET_TRAP); getppid(); return 1; }   /* handler নেই */
static int sc_exec(void)                            /* execve-র পরেও: নতুন প্রোগ্রাম /bin/echo লিখতে পারে না */
{
    char *a[] = { "/bin/echo", "seccomp-must-not-print", NULL }, *e[] = { NULL };
    if (filter_one(1 /* write */, SECCOMP_RET_KILL_PROCESS)) return 1;
    execve(a[0], a, e);
    return 1;
}

static int bad_prog(struct sock_filter *r, int n)
{
    struct sock_fprog p = { (unsigned short)n, r };
    errno = 0;
    return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &p, 0, 0) == -1 && errno == EINVAL;
}
static int sc_bad(void)
{
    struct sock_filter noret[] = { BPF_STMT(BPF_LD | BPF_IMM, 0) };
    struct sock_filter far[] = { BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0, 9, 0), BPF_STMT(BPF_RET | BPF_K, 0) };
    struct sock_filter ja[] = { BPF_STMT(BPF_JMP | BPF_JA, 0xFFFFFFFFu), BPF_STMT(BPF_RET | BPF_K, 0) };
    struct sock_filter off[] = { BPF_STMT(BPF_LD | BPF_W | BPF_ABS, 64), BPF_STMT(BPF_RET | BPF_K, 0) };
    struct sock_filter odd[] = { BPF_STMT(BPF_LD | BPF_W | BPF_ABS, 2), BPF_STMT(BPF_RET | BPF_K, 0) };
    struct sock_filter mem[] = { BPF_STMT(BPF_ST, 16), BPF_STMT(BPF_RET | BPF_K, 0) };
    struct sock_filter div0[] = { BPF_STMT(BPF_ALU | BPF_DIV | BPF_K, 0), BPF_STMT(BPF_RET | BPF_K, 0) };
    struct sock_fprog nul = { 1, NULL };
    int ok = bad_prog(noret, 1) && bad_prog(far, 2) && bad_prog(ja, 2) && bad_prog(off, 2) && bad_prog(odd, 2) &&
             bad_prog(mem, 2) && bad_prog(div0, 2) && bad_prog(noret, 0);
    ok = ok && prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &nul, 0, 0) == -1 && errno == EFAULT;
    return ok && prctl(PR_GET_SECCOMP, 0, 0, 0, 0) == 0;      /* কোনোটাই বসেনি */
}

static void test_phase40q_seccomp(void)
{
    char name[16] = "";
    unsigned a1 = SECCOMP_RET_ERRNO, a2 = SECCOMP_RET_USER_NOTIF;
    int st, ok;
    ok = prctl(PR_GET_NAME, name, 0, 0, 0) == 0 && !strcmp(name, "systest");
    ok = ok && prctl(PR_SET_NAME, "sys test", 0, 0, 0) == 0 && prctl(PR_GET_NAME, name, 0, 0, 0) == 0 && !strcmp(name, "sys_test");
    prctl(PR_SET_NAME, "systest", 0, 0, 0);
    errno = 0;
    ok = ok && prctl(9999, 0, 0, 0, 0) == -1 && errno == EINVAL;
    check(ok, "prctl: the process name, an unknown request is refused");
    check(child_status(sc_errno) == 0, "seccomp: a refused system call gives the errno (other threads and fork too), a later filter cannot loosen it");
    check(child_status(sc_args) == 0, "seccomp(): the filter sees arch and arguments (write only to one descriptor)");
    check(child_status(sc_trap) == 0, "seccomp: SIGSYS handler gets the system call number and the filter's value");
    st = child_status(sc_kill);
    ok = WIFSIGNALED(st) && WTERMSIG(st) == SIGSYS;
    st = child_status(sc_trap0);
    ok = ok && WIFSIGNALED(st) && WTERMSIG(st) == SIGSYS;
    check(ok, "seccomp: the process ends with SIGSYS (kill, and trap without a handler)");
    st = child_status(sc_exec);
    check(WIFSIGNALED(st) && WTERMSIG(st) == SIGSYS, "seccomp: the filter stays after execve");
    ok = child_status(sc_bad) == 0 && seccomp(SECCOMP_GET_ACTION_AVAIL, 0, &a1) == 0;
    check(ok && seccomp(SECCOMP_GET_ACTION_AVAIL, 0, &a2) == -1, "seccomp: bad filter programs are refused");
}

static void test_phase40q_unix(void)
{
    int sv[2], ok, type = 0, err = 9, lfd, cfd = -1, afd = -1;
    socklen_t n = sizeof(struct ucred);
    struct ucred u = { 0, 9, 9 };
    struct sockaddr_un sa;
    struct pollfd p;
    char buf[8];
    pid_t c;
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0) { check(0, "SO_PEERCRED: socketpair"); return; }
    ok = getsockopt(sv[0], SOL_SOCKET, SO_PEERCRED, &u, &n) == 0 && n == sizeof(u) && u.pid == getpid() && !u.uid && !u.gid;
    n = sizeof(type);
    ok = ok && getsockopt(sv[0], SOL_SOCKET, SO_TYPE, &type, &n) == 0 && type == SOCK_STREAM;
    ok = ok && getsockopt(sv[0], SOL_SOCKET, SO_ERROR, &err, &n) == 0 && err == 0;
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    strcpy(sa.sun_path, "/tmp/systest-cred");
    unlink(sa.sun_path);
    lfd = socket(AF_UNIX, SOCK_STREAM, 0);
    ok = ok && lfd >= 0 && bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) == 0 && listen(lfd, 1) == 0;
    c = fork();
    if (c == 0) {
        cfd = socket(AF_UNIX, SOCK_STREAM, 0);
        n = sizeof(u);
        if (connect(cfd, (struct sockaddr *)&sa, sizeof(sa)) || getsockopt(cfd, SOL_SOCKET, SO_PEERCRED, &u, &n) || u.pid != getppid()) _exit(1);
        _exit(read(cfd, buf, 1) == 1 ? 0 : 1);
    }
    afd = accept(lfd, NULL, NULL);
    n = sizeof(u);
    ok = ok && afd >= 0 && getsockopt(afd, SOL_SOCKET, SO_PEERCRED, &u, &n) == 0 && u.pid == (int)c;
    if (afd >= 0) { ok = write(afd, "k", 1) == 1 && ok; close(afd); }
    ok = waitpid(c, &err, 0) == c && err == 0 && ok;
    close(lfd);
    unlink(sa.sun_path);
    check(ok, "getsockopt on AF_UNIX: SO_PEERCRED (socketpair, connect, accept), SO_TYPE, SO_ERROR");

    signal(SIGPIPE, SIG_IGN);
    ok = write(sv[0], "ab", 2) == 2 && shutdown(sv[0], SHUT_WR) == 0;
    errno = 0;
    ok = ok && write(sv[0], "c", 1) == -1 && errno == EPIPE;
    ok = ok && read(sv[1], buf, sizeof(buf)) == 2 && buf[1] == 'b';
    p.fd = sv[1]; p.events = POLLIN; p.revents = 0;
    ok = ok && poll(&p, 1, 1000) == 1 && (p.revents & POLLIN) && read(sv[1], buf, sizeof(buf)) == 0;
    ok = ok && write(sv[1], "d", 1) == 1 && read(sv[0], buf, 1) == 1 && buf[0] == 'd';      /* অন্য দিক খোলা */
    signal(SIGPIPE, SIG_DFL);
    close(sv[0]);
    close(sv[1]);
    check(ok, "shutdown(SHUT_WR) on AF_UNIX: the other side reads the rest, then end of file; the other direction still works");
}

/* ধাপ ৪০থ: 64 MiB-এর বড় ফাইলও ভাগ হয় (FC_MAX_PAGES) — দুবার ম্যাপ, একই লেখা, ফাইল বদলালে নতুন লেখা */
static void test_phase40q_fcache(void)
{
    const size_t big = 70u * 1024 * 1024;
    const char *path = "/tmp/systest-big";
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600), ok;
    char *a, *b;
    ok = fd >= 0 && ftruncate(fd, (off_t)big) == 0 && pwrite(fd, "head", 4, 0) == 4 && pwrite(fd, "tail", 4, (off_t)big - 4) == 4;
    a = ok ? mmap(NULL, big, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    b = ok ? mmap(NULL, big, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    ok = ok && a != MAP_FAILED && b != MAP_FAILED && !memcmp(a, "head", 4) && !memcmp(b + big - 4, "tail", 4) && a[big / 2] == 0;
    if (b != MAP_FAILED) munmap(b, big);
    ok = ok && pwrite(fd, "HEAD", 4, 0) == 4;
    b = ok ? mmap(NULL, big, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    ok = ok && b != MAP_FAILED && !memcmp(b, "HEAD", 4) && !memcmp(b + big - 4, "tail", 4);
    if (a != MAP_FAILED) munmap(a, big);
    if (b != MAP_FAILED) munmap(b, big);
    if (fd >= 0) close(fd);
    unlink(path);
    check(ok, "a private map of a 70 MiB file: shared pages, and new bytes after the file changes");
}

/* ধাপ ৪০ন: demand paging - পেজ আসে প্রথম ছোঁয়ায় */
static unsigned char *lz_mem;
static volatile int lz_bad;

static void *lz_toucher(void *arg)
{
    size_t i, me = (size_t)arg;
    for (i = 0; i < 16u << 20; i += 4096) {      /* চারজন একই পাতায়, আলাদা বাইটে */
        if (lz_mem[i + me] != 0) lz_bad = 1;
        lz_mem[i + me] = (unsigned char)(me + 1);
    }
    return NULL;
}

static void test_phase40t_lazy(void)
{
    const size_t big = 64u << 20;
    struct sysinfo s0, s1, s2;
    unsigned char *a, *b;
    pthread_t th[4];
    size_t i;
    int ok, p[2], st = 0, pid, lazy;

    sysinfo(&s0);
    a = mmap(NULL, big, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    sysinfo(&s1);
    ok = lazy = a != MAP_FAILED && s0.freeram < s1.freeram + (big / 8);
    if (a == MAP_FAILED) { check(0, "demand paging: mmap 64 MiB"); return; }
    for (i = 0; i < big / 4; i += 4096) { if (a[i] || a[i + 4095]) ok = 0; a[i] = (unsigned char)(i >> 12); }
    sysinfo(&s2);
    ok = ok && s1.freeram >= s2.freeram + big / 5;
    for (i = 0; i < big / 4; i += 4096) if (a[i] != (unsigned char)(i >> 12)) ok = 0;
    check(ok, "demand paging: 64 MiB takes no memory until it is used, new pages are zero");
    if (!lazy) printf("systest:   (memory was taken at once - booted with `nolazy`?)\n");

    /* কার্নেল নিজে না-আসা পেজে লেখে/পড়ে */
    b = a + big / 2 + 100;
    ok = pipe(p) == 0 && write(p[1], b + 8192, 5000) == 5000 && read(p[0], b, 5000) == 5000;
    for (i = 0; i < 5000; i++) if (b[i]) ok = 0;
    if (ok) { ok = write(p[1], "lazy", 4) == 4 && read(p[0], b + (1 << 20), 4) == 4 && !memcmp(b + (1 << 20), "lazy", 4); }
    close(p[0]); close(p[1]);
    check(ok, "demand paging: read() and write() with memory that was never touched");

    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        unsigned char *q = a + big * 3 / 4;
        int good = q[0] == 0 && a[4096] == 1;
        q[0] = 7; q[8192] = 8;
        _exit(good && q[0] == 7 && q[8192] == 8 ? 0 : 1);
    }
    ok = pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0 && a[big * 3 / 4] == 0 && a[big * 3 / 4 + 8192] == 0;
    check(ok, "demand paging: after fork both sides get their own zero pages");

    ok = mprotect(a + big / 2 + (8 << 20), 1 << 20, PROT_READ) == 0 && a[big / 2 + (8 << 20) + 5] == 0;
    pid = fork();
    if (pid == 0) { a[big / 2 + (8 << 20) + 65536] = 1; _exit(0); }
    ok = ok && pid > 0 && waitpid(pid, &st, 0) == pid && WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV;
    ok = ok && mprotect(a + big / 2 + (8 << 20), 1 << 20, PROT_READ | PROT_WRITE) == 0;
    a[big / 2 + (8 << 20) + 65536] = 9;
    ok = ok && munmap(a + (20 << 20), 1 << 20) == 0 && a[big / 2 + (8 << 20) + 65536] == 9 && a[(21 << 20)] == 0;
    pid = fork();
    if (pid == 0) { _exit(a[(20 << 20) + 4096]); }
    ok = ok && pid > 0 && waitpid(pid, &st, 0) == pid && WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV;
    check(ok, "demand paging: mprotect and munmap work on pages that have not arrived");
    munmap(a, big);

    lz_mem = mmap(NULL, 16u << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    lz_bad = lz_mem == MAP_FAILED;
    if (!lz_bad) {
        for (i = 0; i < 4; i++) pthread_create(&th[i], NULL, lz_toucher, (void *)i);
        for (i = 0; i < 4; i++) pthread_join(th[i], NULL);
        for (i = 0; i < 16u << 20; i += 4096)
            if (lz_mem[i] != 1 || lz_mem[i + 1] != 2 || lz_mem[i + 2] != 3 || lz_mem[i + 3] != 4) lz_bad = 1;
        munmap(lz_mem, 16u << 20);
    }
    check(!lz_bad, "demand paging: four threads touching the same new pages lose nothing");

    if (!lazy) return;                           /* নিচেরটা সব RAM নিয়ে তবে ব্যর্থ হতো */
    sysinfo(&s1);
    a = mmap(NULL, (size_t)s1.totalram * 2, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    check(a == MAP_FAILED && errno == ENOMEM, "demand paging: asking for more than the RAM still fails with ENOMEM");
    sysinfo(&s2);
    check(s2.freeram + (2u << 20) >= s0.freeram, "demand paging: everything is given back after munmap");
}

static unsigned lz_word(size_t page, unsigned salt) { return (unsigned)page * 2654435761u + salt; }

static int lz_same(const unsigned char *m, size_t pages, unsigned salt)
{
    size_t i;
    for (i = 0; i < pages; i++) {
        unsigned v;
        memcpy(&v, m + i * 4096 + 40, 4);
        if (v != lz_word(i, salt)) return 0;
    }
    return 1;
}

static void lazy_file_on(const char *path, const char *fs)
{
    enum { PAGES = 1500 };
    static unsigned char buf[4096];
    unsigned char *a, *b, *c, *d;
    char msg[160];
    size_t i;
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600), ok = fd >= 0, st = 0, pid;
    for (i = 0; ok && i < PAGES; i++) {
        unsigned v = lz_word(i, 1);
        memcpy(buf + 40, &v, 4);
        ok = write(fd, buf, sizeof(buf)) == (ssize_t)sizeof(buf);
    }
    a = ok ? mmap(NULL, PAGES * 4096, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    b = ok ? mmap(NULL, PAGES * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    c = ok ? mmap(NULL, (PAGES - 500) * 4096, PROT_READ, MAP_PRIVATE, fd, 500 * 4096) : MAP_FAILED;
    ok = ok && a != MAP_FAILED && b != MAP_FAILED && c != MAP_FAILED;
    if (ok) {
        unsigned v;
        b[700 * 4096] = 'W';                     /* লেখা প্রথম ছোঁয়াতেই */
        memcpy(&v, c + 40, 4);
        ok = v == lz_word(500, 1) && b[700 * 4096] == 'W' && a[700 * 4096] == 0 && lz_same(b, PAGES, 1);
        ok = ok && pread(fd, buf, 1, 700 * 4096) == 1 && buf[0] == 0;
    }
    snprintf(msg, sizeof(msg), "demand paging (%s): a private file map loads on use; a write stays private", fs);
    check(ok, msg);
    /* a-র বেশির ভাগ পাতা এখনো কেউ ছোঁয়নি; ফাইল বদলে, তারপর মুছে ফেলার পরেও পুরোনো লেখা */
    d = ok ? mmap(NULL, PAGES * 4096, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    for (i = 0; ok && i < PAGES; i++) {
        unsigned v = lz_word(i, 2);
        ok = pwrite(fd, &v, 4, (off_t)i * 4096 + 40) == 4;
    }
    ok = ok && d != MAP_FAILED && lz_same(d, PAGES, 1) && lz_same(a, PAGES, 1);
    if (d != MAP_FAILED) munmap(d, PAGES * 4096);
    d = ok ? mmap(NULL, PAGES * 4096, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    close(fd);
    ok = ok && d != MAP_FAILED && unlink(path) == 0 && lz_same(d, 10, 2);
    fflush(stdout);
    pid = fork();
    if (pid == 0) _exit(lz_same(d, PAGES, 2) ? 0 : 1);
    ok = ok && pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0 && lz_same(d, PAGES, 2);
    snprintf(msg, sizeof(msg), "demand paging (%s): a map keeps its contents when the file is changed or deleted", fs);
    check(ok, msg);
    if (a != MAP_FAILED) munmap(a, PAGES * 4096);
    if (b != MAP_FAILED) munmap(b, PAGES * 4096);
    if (c != MAP_FAILED) munmap(c, (PAGES - 500) * 4096);
    if (d != MAP_FAILED) munmap(d, PAGES * 4096);
}

static void test_phase40t_lazy_file(void)
{
    lazy_file_on("/tmp/systest-lazy", "tmpfs");
    lazy_file_on("/home/systest-lazy", "ext2");
}

/* ধাপ ৪০গ: FD_CLOEXEC (কার্নেল) আর posix_spawn (libc) */
static void test_phase40c_spawn(void)
{
    int fd, fd2, fd3, p[2], e, st = -1, ok;
    pid_t pid = -1;
    char buf[128], a1[8], a2[8], a3[8];
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t at;
    sigset_t ss;
    char *probe[] = { "/bin/systest", "--fd-probe", a1, a2, a3, NULL };
    char *echo_argv[] = { "echo", "spawned-ok", NULL };
    char *bad_argv[] = { "nope", NULL };

    fd = open("/bin/systest", O_RDONLY | O_CLOEXEC);
    fd2 = open("/bin/systest", O_RDONLY);
    check(fd >= 0 && fd2 >= 0 && fcntl(fd, F_GETFD) == FD_CLOEXEC && fcntl(fd2, F_GETFD) == 0,
          "cloexec: open(O_CLOEXEC) sets FD_CLOEXEC, a plain open does not");
    fd3 = dup(fd);
    ok = fd3 >= 0 && fcntl(fd3, F_GETFD) == 0;
    if (fd3 >= 0) close(fd3);
    fd3 = fcntl(fd2, F_DUPFD_CLOEXEC, 20);
    ok = ok && fd3 >= 20 && fcntl(fd3, F_GETFD) == FD_CLOEXEC && fcntl(fd3, F_SETFD, 0) == 0 && fcntl(fd3, F_GETFD) == 0;
    check(ok, "cloexec: dup clears it, F_DUPFD_CLOEXEC sets it, F_SETFD changes it");
    ok = pipe2(p, O_CLOEXEC) == 0 && fcntl(p[0], F_GETFD) == FD_CLOEXEC && fcntl(p[1], F_GETFD) == FD_CLOEXEC;
    if (ok) { close(p[0]); close(p[1]); }
    check(ok, "cloexec: pipe2(O_CLOEXEC) marks both ends");

    /* exec: FD_CLOEXEC-এরটা বন্ধ, বাকিগুলো খোলা — posix_spawn দিয়ে /bin/systest --fd-probe */
    snprintf(a1, sizeof(a1), "%d", fd);
    snprintf(a2, sizeof(a2), "%d", fd2);
    snprintf(a3, sizeof(a3), "%d", fd3);
    fcntl(fd3, F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/tmp/spawn-out.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    e = posix_spawn(&pid, "/bin/systest", &fa, NULL, probe, environ);
    posix_spawn_file_actions_destroy(&fa);
    ok = e == 0 && pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0;
    memset(buf, 0, sizeof(buf));
    {
        int r = open("/tmp/spawn-out.txt", O_RDONLY);
        if (r >= 0) { if (read(r, buf, sizeof(buf) - 1) < 0) buf[0] = 0; close(r); }
    }
    snprintf(a1, sizeof(a1), "%d:0", fd);
    snprintf(a2, sizeof(a2), "%d:1", fd2);
    snprintf(a3, sizeof(a3), "%d:0", fd3);
    check(ok && strstr(buf, a1) && strstr(buf, a2) && strstr(buf, a3),
          "cloexec: exec closes FD_CLOEXEC files and keeps the others (posix_spawn + addopen to stdout)");
    close(fd); close(fd2); close(fd3);

    /* posix_spawnp: PATH-এ খোঁজা, dup2 দিয়ে pipe-এ লেখা */
    ok = 0;
    if (pipe(p) == 0) {
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, p[1], 1);
        posix_spawn_file_actions_addclose(&fa, p[0]);
        posix_spawnattr_init(&at);
        sigemptyset(&ss);
        posix_spawnattr_setsigmask(&at, &ss);
        posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETPGROUP);
        e = posix_spawnp(&pid, "echo", &fa, &at, echo_argv, environ);
        posix_spawn_file_actions_destroy(&fa);
        posix_spawnattr_destroy(&at);
        close(p[1]);
        memset(buf, 0, sizeof(buf));
        if (e == 0) {
            int got = 0, r;
            while ((r = (int)read(p[0], buf + got, sizeof(buf) - 1 - (size_t)got)) > 0) got += r;
            ok = waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0 && strstr(buf, "spawned-ok") != NULL;
        }
        close(p[0]);
    }
    check(ok, "posix_spawnp: finds echo in PATH, its output through adddup2 into a pipe");
    pid = -1;
    e = posix_spawn(&pid, "/no/such/program", NULL, NULL, bad_argv, environ);
    ok = e == ENOENT && pid == -1;
    e = posix_spawnp(&pid, "no-such-program-40c", NULL, NULL, bad_argv, environ);
    check(ok && e == ENOENT && pid == -1 && waitpid(-1, &st, WNOHANG) <= 0,
          "posix_spawn: a missing program returns ENOENT, no pid, no zombie left");
}

/* ধাপ ৪০খ: গেমপ্যাড — /dev/js0..3 আছে, ঠিক গঠন; jstest আর help আছে (যন্ত্র লাগানো না থাকলে connected 0) */
static void test_phase40b_joy(void)
{
    struct rozos_js_state js;
    int i, fd, ok = 1, part = 0;
    for (i = 0; i < ROZOS_JS_MAX; i++) {
        char path[16];
        snprintf(path, sizeof(path), "/dev/js%d", i);
        fd = open(path, O_RDONLY);
        if (fd < 0) { ok = 0; break; }
        memset(&js, 0, sizeof(js));
        if (pread(fd, &js, sizeof(js), 0) != (ssize_t)sizeof(js) || js.magic != ROZOS_JS_MAGIC) ok = 0;
        if (js.connected && (js.naxes > ROZOS_JS_AXES || js.nhats > ROZOS_JS_HATS || js.nbuttons > 32)) ok = 0;
        memset(&js, 0, sizeof(js));
        if (pread(fd, &js, 12, 0) == 12 && js.magic == ROZOS_JS_MAGIC) part++;
        close(fd);
    }
    check(ok && part == ROZOS_JS_MAX, "joystick: /dev/js0..3 give struct rozos_js_state (whole and partial reads)");
    check(access("/bin/jstest", X_OK) == 0 && bin_has("/usr/share/help/joystick.txt", "joytest on"),
          "joystick: jstest and `help joystick` are installed");
}

/* ধাপ ৪০ক: mesa প্যাকেজ বসানো থাকলে — glshader --test: OpenGL 3.3 core context, GLSL শেডার, ত্রুটি নেই */
static void test_phase40a_mesa(void)
{
    char out[512];
    int st = -1;
    char *const gs[] = { "/usr/bin/glshader", "--test", "3", NULL };
    if (access("/usr/bin/glshader", X_OK) != 0) return;   /* প্যাকেজ নেই — পরীক্ষা নয় */
    run_capture(gs, out, sizeof(out), &st);
    check(WIFEXITED(st) && WEXITSTATUS(st) == 0 && strstr(out, "Core Profile) Mesa") && strstr(out, "softpipe") &&
          strstr(out, "error 0x0"), "mesa: glshader draws with OpenGL 3.3 core and GLSL shaders (Mesa softpipe)");
}

/* ধাপ ৩৯ঠ: ফায়ারওয়াল — /dev/firewall-এর নিয়ম আর সিদ্ধান্ত ("check"), নিজের পোর্ট 40999 দিয়ে; শেষে আগের অবস্থা */
static int fw_read(char *b, size_t n)
{
    int fd = open("/dev/firewall", O_RDONLY), r, k = 0;
    if (fd < 0) return -1;
    while ((r = (int)read(fd, b + k, n - 1 - (size_t)k)) > 0) k += r;
    close(fd);
    b[k] = 0;
    return k;
}

static int fw_write(const char *s)
{
    int fd = open("/dev/firewall", O_WRONLY), r;
    if (fd < 0) return -1;
    r = (int)write(fd, s, strlen(s));
    close(fd);
    return r;
}

static int fw_check(const char *what, const char *expect)
{
    char cmd[96], b[4096], *p;
    snprintf(cmd, sizeof(cmd), "check %s\n", what);
    if (fw_write(cmd) < 0 || fw_read(b, sizeof(b)) < 0 || !(p = strstr(b, "check: "))) return 0;
    p[strcspn(p, "\n")] = 0;
    return strstr(p, expect) != NULL;
}

static void test_phase39l_fw(void)
{
    char b[4096], ping0[8] = "lan", out[256];
    int was_on, st = -1;
    char *const fwcheck[] = { "/bin/firewall", "check", "tcp", "40998", "8.8.8.8", NULL };
    if (fw_read(b, sizeof(b)) < 0) { check(0, "firewall: /dev/firewall is there"); return; }
    check(strstr(b, "firewall: ") && strstr(b, "blocked: tcp ") && strstr(b, "udp-replies: "),
          "firewall: /dev/firewall shows the state, counts and UDP answer table");
    was_on = strstr(b, "firewall: on") != NULL;
    if (strstr(b, "ping: ")) sscanf(strstr(b, "ping: "), "ping: %7s", ping0);
    fw_write("on\nping lan\nallow tcp 40999 lan\nallow udp 40999 lan\n");
    fw_read(b, sizeof(b));
    check(strstr(b, "allow tcp 40999 lan") && strstr(b, "allow udp 40999 lan"), "firewall: allow ... lan adds a rule");
    check(fw_check("tcp 40998 8.8.8.8", "blocked") && fw_check("tcp 40998 2001:db8::1", "blocked"),
          "firewall: a new TCP connection from the internet to a port without a rule is blocked (IPv4 and IPv6)");
    check(fw_check("tcp 40999 192.168.1.5", "allowed") && fw_check("tcp 40999 10.1.2.3", "allowed") &&
          fw_check("udp 40999 fe80::1", "allowed") && fw_check("udp 40999 fd12::5", "allowed"),
          "firewall: a lan rule lets the local network in (192.168, 10., fe80::, fd00::)");
    check(fw_check("tcp 40999 8.8.8.8", "blocked") && fw_check("udp 40999 2001:db8::1", "blocked"),
          "firewall: a lan rule keeps the internet out");
    check(fw_check("tcp 40998 127.0.0.1", "allowed") && fw_check("udp 40998 ::1", "allowed"),
          "firewall: loopback is never blocked");
    check(fw_check("ping 192.168.1.5", "allowed") && fw_check("ping 8.8.8.8", "blocked"),
          "firewall: ping lan - answered from the local network, not from the internet");
    check(fw_write("allow tcp 0\n") < 0 && fw_write("allow sctp 80\n") < 0 && fw_write("bogus\n") < 0,
          "firewall: wrong lines are refused (EINVAL)");
    run_capture(fwcheck, out, sizeof(out), &st);
    check(WIFEXITED(st) && WEXITSTATUS(st) == 0 && strstr(out, "blocked"), "firewall: the `firewall check` command works");
    fw_write("deny tcp 40999\ndeny udp 40999\n");
    snprintf(out, sizeof(out), "ping %s\n%s\n", ping0, was_on ? "on" : "off");
    fw_write(out);
    fw_read(b, sizeof(b));
    check(!strstr(b, "40999") && (strstr(b, "firewall: on") != NULL) == was_on, "firewall: deny removes the rule; state restored");
    check(access("/bin/firewall", X_OK) == 0 && bin_has("/usr/share/help/firewall.txt", "firewall allow tcp 8080 lan"),
          "firewall: the firewall command and `help firewall` are installed");
}

/* ধাপ ৪০প: ফায়ারওয়ালের প্রোগ্রাম-নিয়ম (app PATH out/in) — কার্নেলে লিখে, conf ছোঁয়া হয় না */
static void test_phase40u_fwapp(void)
{
    static char b[8192];
    char out[512];
    int st = -1, was_on;
    char *const hg[] = { "/bin/http-get", "-q", "http://8.8.8.8:9/", NULL };
    char *const hg_lo[] = { "/bin/http-get", "-q", "http://127.0.0.1:9/", NULL };
    char *const pg[] = { "/bin/ping", "-c", "1", "8.8.8.8", NULL };
    char *const fwapp[] = { "/bin/firewall", "app", NULL };
    char *const fwchk[] = { "/bin/firewall", "check", "out", "http-get", "tcp", "80", "8.8.8.8", NULL };
    if (fw_read(b, sizeof(b)) < 0) { check(0, "firewall (programs): /dev/firewall is there"); return; }
    was_on = strstr(b, "firewall: on") != NULL;
    if (strstr(b, "app /bin/http-get ") || strstr(b, "app /bin/ping ")) {   /* নিজের নিয়ম আছে — ছোঁয়া নয় */
        printf("systest:   (skipped: you have your own firewall rule for http-get or ping)\n");
        return;
    }
    fw_write("on\n");
    check(fw_write("app /bin/http-get out deny\napp /bin/ping out deny\napp /tmp/zz-fwapp in allow\napp /tmp/zz-fwlan in lan\n"
                   "app /tmp/zz-fwdeny in deny\nallow tcp 40997\n") > 0 &&
          fw_read(b, sizeof(b)) > 0 && strstr(b, "app /bin/http-get out deny in default blocked 0 0") &&
          strstr(b, "app /tmp/zz-fwlan out default in lan"), "firewall (programs): app rules are added and listed");
    check(fw_check("out /bin/http-get tcp 80 8.8.8.8", "blocked") && fw_check("out /bin/http-get udp 443 2001:db8::1", "blocked") &&
          fw_check("out /bin/rozpkg tcp 80 8.8.8.8", "allowed"),
          "firewall (programs): a blocked program cannot go out, other programs can");
    check(fw_check("out /bin/http-get tcp 80 127.0.0.1", "allowed") && fw_check("out /bin/http-get udp 53 8.8.8.8", "allowed"),
          "firewall (programs): loopback and DNS always work, even for a blocked program");
    check(fw_check("in /tmp/zz-fwapp tcp 40996 8.8.8.8", "allowed") && fw_check("in /tmp/zz-fwlan udp 40996 192.168.1.9", "allowed") &&
          fw_check("in /tmp/zz-fwlan udp 40996 8.8.8.8", "blocked") && fw_check("in /tmp/zz-fwdeny tcp 40997 8.8.8.8", "blocked") &&
          fw_check("in /tmp/zz-other tcp 40997 8.8.8.8", "allowed"),
          "firewall (programs): in allow / lan / deny come before the port rules");
    run_capture(hg, out, sizeof(out), &st);
    check(WIFEXITED(st) && WEXITSTATUS(st) != 0 && strstr(out, "ermission denied"),
          "firewall (programs): a blocked program's connect() fails at once with EACCES");
    run_capture(hg_lo, out, sizeof(out), &st);
    check(!strstr(out, "ermission denied"), "firewall (programs): the blocked program still reaches 127.0.0.1");
    run_capture(pg, out, sizeof(out), &st);
    fw_read(b, sizeof(b));
    check(strstr(b, "app /bin/http-get out deny in default blocked 1 0") && strstr(b, "app /bin/ping out deny in default blocked 1 0") &&
          strstr(b, "http-get going out: tcp 8.8.8.8:9") && strstr(b, "ping going out: ping 8.8.8.8"),
          "firewall (programs): blocked sends (TCP and ping) are counted and listed under recent");
    check(fw_write("app http-get out deny\n") < 0 && fw_write("app /bin/x out maybe\n") < 0 && fw_write("app /bin/x\n") < 0,
          "firewall (programs): wrong app lines are refused (EINVAL)");
    run_capture(fwapp, out, sizeof(out), &st);
    check(WIFEXITED(st) && WEXITSTATUS(st) == 0 && strstr(out, "/bin/http-get") && strstr(out, "blocked: 1 out"),
          "firewall (programs): `firewall app` lists the program rules");
    run_capture(fwchk, out, sizeof(out), &st);
    check(strstr(out, "out tcp 80 8.8.8.8 blocked") != NULL, "firewall (programs): `firewall check out NAME ...` finds the program in PATH");
    fw_write("app /bin/http-get remove\napp /bin/ping out default\napp /tmp/zz-fwapp remove\napp /tmp/zz-fwlan in default\n"
             "app /tmp/zz-fwdeny remove\ndeny tcp 40997\n");
    fw_write(was_on ? "on\n" : "off\n");
    fw_read(b, sizeof(b));
    check(!strstr(b, "zz-fw") && !strstr(b, "app /bin/http-get ") && !strstr(b, "app /bin/ping ") && !strstr(b, "40997"),
          "firewall (programs): remove / default take the rules away again");
}

/* ধাপ ৪০ব: "অনুমতি দেবেন?" — একটা সন্তান fwask-এর ভান করে /dev/firewall-ask পড়ে উত্তর দেয় */
static int ask_read(char *b, size_t n)
{
    int fd = open("/dev/firewall-ask", O_RDONLY), r, k = 0;
    if (fd < 0) return -1;
    while ((r = (int)read(fd, b + k, n - 1 - (size_t)k)) > 0) k += r;
    close(fd);
    b[k] = 0;
    return k;
}

static void ask_answer(const char *b, const char *what, const char *ans)
{
    const char *p = strstr(b, what), *l;
    char line[64];
    int fd;
    if (!p) return;
    for (l = p; l > b && l[-1] != '\n'; l--) { }
    snprintf(line, sizeof(line), "answer %u %s\n", (unsigned)strtoul(l, NULL, 10), ans);
    fd = open("/dev/firewall-ask", O_WRONLY);
    if (fd >= 0) { if (write(fd, line, strlen(line)) < 0) { } close(fd); }
}

static void test_phase40v_fwask(void)
{
    static char b[8192];
    char out[512];
    int st = -1, was_on, i, ok, ask_in_was;
    pid_t asker;
    uint64_t t0;
    char *const hg[] = { "/bin/http-get", "-q", "http://8.8.8.8:9/", NULL };
    char *const pg[] = { "/bin/ping", "-c", "1", "8.8.8.8", NULL };
    if (fw_read(b, sizeof(b)) < 0 || ask_read(out, sizeof(out)) < 0) { check(0, "firewall questions: /dev/firewall-ask is there"); return; }
    check(strstr(b, "ask: in ") != NULL, "firewall questions: the status shows ask in/out");
    was_on = strstr(b, "firewall: on") != NULL;
    ask_in_was = strstr(b, "ask: in off") == NULL;
    if (strstr(b, "app /bin/http-get ") || strstr(b, "app /bin/ping ") || strstr(b, "ask: in on out on")) {
        printf("systest:   (skipped: you have your own rules for http-get/ping, or ask out is on)\n");
        return;
    }
    fw_write("on\nask out on\nask in on\n");
    /* ভেতরে আসা: আটকানো হলে জিজ্ঞাসা সারিতে ওঠে (fwask আছে ধরে নিতে আগে একবার পড়া) */
    ask_read(out, sizeof(out));
    {   /* ধাপ ৪০ভ: প্রতিবার নতুন নাম — একই প্রোগ্রামের প্রশ্ন ১২০ s-এ একবারই ওঠে (systest আবার চালালেও চলে) */
        char cmd[96], want[96], key[64];
        snprintf(key, sizeof(key), " in /tmp/zz-fwin-%d-%lu ", (int)getpid(), (unsigned long)(rozos_now_ms() % 100000000UL));
        snprintf(cmd, sizeof(cmd), "ask-in%.*s tcp 40995 8.8.8.8", (int)strlen(key) - 4, key + 3);
        snprintf(want, sizeof(want), "%stcp 8.8.8.8 40995", key);
        fw_check(cmd, "posted");
        ask_read(b, sizeof(b));
        check(strstr(b, want) != NULL, "firewall questions: a blocked visitor to a program without a rule is asked about");
        ask_answer(b, key, "deny");
        ask_read(b, sizeof(b));
        check(!strstr(b, key), "firewall questions: an answer takes the question away");
    }
    fflush(stdout);
    asker = fork();
    if (asker == 0) {                            /* ভান করা fwask: http-get = না, ping = হ্যাঁ */
        static char a[8192];
        uint64_t s0 = rozos_now_ms();
        while (rozos_now_ms() - s0 < 20000) {
            if (ask_read(a, sizeof(a)) > 0) {
                ask_answer(a, " out /bin/http-get ", "deny");
                ask_answer(a, " out /bin/ping ", "allow");
            }
            usleep(100000);
        }
        _exit(0);
    }
    usleep(300000);
    t0 = rozos_now_ms();
    run_capture(hg, out, sizeof(out), &st);
    check(strstr(out, "ermission denied") != NULL && rozos_now_ms() - t0 < 10000,
          "firewall questions: \"no\" (or closing the window) blocks a program's first connection");
    t0 = rozos_now_ms();
    run_capture(hg, out, sizeof(out), &st);
    check(strstr(out, "ermission denied") != NULL && rozos_now_ms() - t0 < 2000,
          "firewall questions: after \"no\" the program is not asked about again for a minute");
    run_capture(pg, out, sizeof(out), &st);
    check(!strstr(out, "ermission denied"), "firewall questions: \"yes\" lets the program go out");
    kill(asker, SIGKILL);
    waitpid(asker, &st, 0);
    fw_write("app /bin/ping out allow temp\n");
    fw_read(b, sizeof(b));
    ok = strstr(b, "app /bin/ping out allow in default blocked 0 0 temp") != NULL;
    check(ok, "firewall questions: a rule \"until the PC restarts\" is marked temp");
    fw_write("app /bin/ping remove\nask out off\n");
    fw_write(ask_in_was ? "ask in on\n" : "ask in off\n");
    fw_write(was_on ? "on\n" : "off\n");
    for (i = 0; i < 3; i++) { ask_read(b, sizeof(b)); if (!b[0]) break; usleep(200000); }
    fw_read(b, sizeof(b));
    check(!strstr(b, "app /bin/ping ") && strstr(b, ask_in_was ? "ask: in on out off" : "ask: in off out off") != NULL &&
          access("/bin/fwask", X_OK) == 0 && access("/usr/share/autostart/fwask.app", R_OK) == 0,
          "firewall questions: fwask and its autostart file are installed; settings restored");
}

static void test_phase39c_rtl8125(void)
{
    check(bin_has("/usr/src/rozos/kernel/drivers/net/rtl8168.c", "setup_chip_8125") &&
          bin_has("/usr/src/rozos/kernel/drivers/net/rtl8168.c", "PCI_MATCH_ID(0x10EC, 0x8125)") &&   /* ধাপ ৪১ব: probe table */
          bin_has("/usr/src/rozos/kernel/drivers/net/rtl8168.c", "PCI_MATCH_ID(0x10EC, 0x3000)"),
          "network: the RTL8125 (2.5G) and Killer E3000 driver path is in the kernel");
    check(bin_has("/usr/share/help/network.txt", "RTL8125: 2.5 Gb/s cards"), "network: `help network` explains RTL8125");
}

/* ধাপ ৩৭প: অগ্রাধিকার — getpriority/setpriority/nice, সন্তান পায়, ভুল which-এ EINVAL, rozbench আছে */
static void test_phase37u(void)
{
    int pid, st, p0 = getpriority(PRIO_PROCESS, 0);
    check(p0 == 0 || p0 == -5 || p0 == 10, "priority: getpriority works (systest's own nice)");
    pid = fork();
    if (pid == 0) {
        if (setpriority(PRIO_PROCESS, 0, 7) != 0 || getpriority(PRIO_PROCESS, 0) != 7) _exit(1);
        if (nice(2) != 9) _exit(2);
        if (fork() == 0) _exit(getpriority(PRIO_PROCESS, 0) == 9 ? 0 : 3);
        wait(&st);
        _exit(WIFEXITED(st) ? WEXITSTATUS(st) : 4);
    }
    check(pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0,
          "priority: setpriority + nice, the child inherits it");
    errno = 0;
    check(setpriority(PRIO_USER, 0, 1) < 0 && errno == EINVAL, "priority: only PRIO_PROCESS (others EINVAL)");
    check(access("/bin/rozbench", X_OK) == 0 && access("/bin/nice", X_OK) == 0, "priority: rozbench and nice are installed");
}

/* ধাপ ১৭গ: C++-এর সহায়িকা আর Code-এর C++ টেমপ্লেট */
static void test_phase17c(void)
{
    const cref_entry *v, *p;
    check(cref_load(NULL) > 0 && (v = cref_find("vector")) != NULL && cref_is_cpp(v) &&
          (p = cref_find("printf")) != NULL && !cref_is_cpp(p), "C++ reference pages (cref vector) and cref_is_cpp");
    check(access("/usr/share/templates/hello.cpp", R_OK) == 0, "Code's C++ template (File > New C++ file)");
}

/* ধাপ ২৫খ: block layer write-back — ছোট/বড়/অসমান লেখা সাথে সাথে পড়া যায়, মাঝখানে বদল
 * হারায় না, fsync()/sync() ডিস্কে পাঠায় (ext2-এ, /home) */
/* ধাপ ২৭ক-২: /dev/kmsg (dmesg) আর rozos_kcmd (rozlog) */
/* ধাপ ৩৪ঙ-৬: copy-on-write fork — পেজ কপি হয় শুধু লিখলে; মা-সন্তান একে অন্যের লেখা দেখে না */
static char cow_global[3 * 4096];
/* ধাপ ৩৪চ: AI-এর দুটো ফাইল (প্রম্পট + header + রেফারেন্স), পুরোনোটা নেই; মাইক/USB-আউট প্রশ্ন (mixer 0xF0) */
static int file_has(const char *path, const char *a, const char *b)
{
    static char buf[4096];
    FILE *f = fopen(path, "r");
    int ha = 0, hb = 0;
    if (!f) return 0;
    while (fgets(buf, sizeof(buf), f)) {
        if (strstr(buf, a)) ha = 1;
        if (strstr(buf, b)) hb = 1;
    }
    fclose(f);
    return ha && hb;
}

/* ---------- ধাপ ৪০দ: munmap/mprotect-এ TLB মোছা দফায় দফায়, দ্রুত memcpy/memset/memcmp ---------- */

static volatile unsigned long tlb_count;
static volatile int tlb_faulted;
static void tlb_segv(int sig) { (void)sig; tlb_faulted = 1; for (;;) sleep(1); }
static void *tlb_writer(void *p)
{
    for (;;) { tlb_count++; *(volatile unsigned long *)p = tlb_count; }
    return NULL;
}

/* অন্য কোরের থ্রেড লিখতে থাকা অবস্থায় শুধু-পড়া করা: ফেরার পরে আর একটা লেখাও ঢোকা চলবে না */
static int tlb_protect(void)
{
    size_t n = 700 * 4096;
    char *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    volatile unsigned long *w = (volatile unsigned long *)(p + 300 * 4096);
    unsigned long seen;
    pthread_t t;
    int i;
    if (p == MAP_FAILED) return 0;
    signal(SIGSEGV, tlb_segv);
    if (pthread_create(&t, NULL, tlb_writer, (void *)w)) return 0;
    for (i = 0; i < 2000 && tlb_count < 1000; i++) usleep(1000);
    if (mprotect(p, n, PROT_READ)) return 0;
    seen = *w;
    for (i = 0; i < 2000 && !tlb_faulted; i++) usleep(1000);
    return tlb_faulted && *w == seen;
}

/* ধাপ ৪২ট: virtio (make run VIRTIO=1) — ডিস্ক পড়া যায়, মাপের পরে শেষ; কার্ড নিবন্ধিত। না থাকলে বাদ */
static void test_virtio(void)
{
    static char b[8192], m[8192];
    struct rozos_netinfo ni;
    int fd = open("/dev/vda", O_RDONLY), i, net = 0;
    if (fd >= 0) {
        off_t end = lseek(fd, 0, SEEK_END);
        check(pread(fd, b, 4096, 512 * 3) == 4096 && pread(fd, m, 1, 512 * 3 + 100) == 1 && m[0] == b[100], "virtio: /dev/vda reads the same twice");
        if (end > 0) check(pread(fd, b, 4096, end) <= 0, "virtio: nothing is read after the end of /dev/vda");
        close(fd);
        if (rozos_mounts(m, sizeof(m)) > 0 && !strncmp(m, "vd", 2)) check(strstr(m, " / ext2 virtio ") != NULL, "virtio: / is on a virtio disk");
    }
    for (i = 0; rozos_netinfo(i, &ni) == 0; i++) if (!strcmp(ni.driver, "virtio-net")) net = ni.mac[0] || ni.mac[1] || ni.mac[5];
    if (fd < 0 && !net) check(1, "no virtio device (make run VIRTIO=1) - skipped");
    else if (net) check(1, "virtio: network card with a MAC address");
}

/* ধাপ ৪২ছ: USB ক্যামেরা — যন্ত্র ছাড়া /dev/video0 নেই; থাকলে V4L2 ঠিক উত্তর দেয় আর ভুল মানে টলে না */
static void test_camera(void)
{
    struct v4l2_capability c;
    struct v4l2_format f;
    struct v4l2_buffer b;
    int fd;
    check(access("/bin/camera", X_OK) == 0 && access("/usr/share/apps/camera.app", R_OK) == 0 && access("/usr/share/help/camera.txt", R_OK) == 0 &&
          access("/usr/include/linux/videodev2.h", R_OK) == 0, "camera: program, menu entry, help and linux/videodev2.h are installed");
    fd = open("/dev/video0", O_RDWR);
    if (fd < 0) { check(errno == ENOENT || errno == ENODEV, "camera: without a camera there is no /dev/video0"); return; }
    memset(&c, 0, sizeof(c));
    check(ioctl(fd, VIDIOC_QUERYCAP, &c) == 0 && (c.capabilities & V4L2_CAP_VIDEO_CAPTURE), "camera: QUERYCAP says it captures video");
    errno = 0;
    check(ioctl(fd, VIDIOC_QUERYCAP, (void *)0xFFFFFFFF80000000ul) == -1 && errno == EFAULT, "camera: a kernel address is rejected (EFAULT)");
    memset(&f, 0, sizeof(f));
    f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    f.fmt.pix.width = 1; f.fmt.pix.height = 99999; f.fmt.pix.pixelformat = 0x12345678;
    check(ioctl(fd, VIDIOC_TRY_FMT, &f) == 0 && f.fmt.pix.width > 1 && f.fmt.pix.sizeimage > 0, "camera: TRY_FMT gives the nearest real size");
    memset(&b, 0, sizeof(b));
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_USERPTR;
    errno = 0;
    check(ioctl(fd, VIDIOC_DQBUF, &b) == -1 && errno == EINVAL, "camera: DQBUF before STREAMON gives EINVAL");
    close(fd);
}

static void test_phase40r_memory(void)
{
    static unsigned char a[400], b[400];
    size_t n = 900 * 4096;
    int i, j, off, len, ok = 1;
    for (len = 0; len < 150 && ok; len++) {
        for (off = 0; off < 17 && ok; off++) {
            int to = (len * 7 + off * 3) % 40, r;
            for (i = 0; i < 400; i++) a[i] = b[i] = (unsigned char)(i * 37 + len);
            for (i = 0; i < len; i++) b[200 + to + i] = a[off + i];
            memcpy(a + 200 + to, a + off, (size_t)len);
            for (i = 0; i < 400; i++) ok &= a[i] == b[i];
            if (to > off) for (i = len; i-- > 0; ) b[to + i] = b[off + i];      /* একে অন্যের ওপরে */
            else for (i = 0; i < len; i++) b[to + i] = b[off + i];
            memmove(a + to, a + off, (size_t)len);
            for (i = 0; i < 400; i++) ok &= a[i] == b[i];
            for (i = 0; i < len; i++) b[100 + off + i] = (unsigned char)(200 + len);
            memset(a + 100 + off, 200 + len, (size_t)len);
            for (i = 0; i < 400; i++) ok &= a[i] == b[i];
            memcpy(b, a, 400);
            if (len) { b[off + len - 1] ^= 0x81; r = memcmp(a + off, b + off, (size_t)len); ok &= r == a[off + len - 1] - b[off + len - 1]; }
            ok &= memcmp(a + off, b + off, len ? (size_t)len - 1 : 0) == 0;
        }
    }
    check(ok, "memcpy, memmove, memset, memcmp: every length and offset");

    for (i = 0, ok = 1; i < 1000 && ok; i++) {                 /* মোট ৩.৪ GB: ফেরত না গেলে মেমোরি ফুরাত */
        unsigned char *p = mmap(NULL, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) { ok = 0; break; }
        for (j = 0; j < 900; j += 100) { ok &= p[j * 4096] == 0; p[j * 4096] = 0xaa; }
        if (i & 1) ok &= munmap(p + 5 * 4096, 300 * 4096) == 0;    /* মাঝে ফাঁকা থাকলেও */
        ok &= munmap(p, n) == 0;
    }
    check(ok, "munmap: large ranges, with holes, give their memory back");
    check(child_status(tlb_protect) == 0, "mprotect: a large range is read-only at once for a thread on another core");
}

#include "../net/btproto.h"
/* ধাপ ৩৬ক: WiFi — প্রোগ্রাম আর RTL8188EU firmware আছে (ডোঙ্গল ছাড়া এর বেশি দেখা যায় না) */
static void test_phase36a(void);
static void test_journal(void);                         /* ধাপ ৪১ধ */
static void test_share_read(void);                      /* ধাপ ৪২ঝ */
static void test_growfs(void);                          /* ধাপ ৪১ফ */
static void test_fat_open_gone(void);                   /* ধাপ ৪২জ */
/* ধাপ ৪১ল: CD/DVD — ভুল ডিস্কে Eject নয়; ভেতরে ডিস্ক থাকলে তালিকা, পড়া আর লেখা-নিষেধ */
static void test_disc(void)
{
    static char m[8192];
    char dev[32], mp[96], fs[16], kind[16], *line, *save;
    check(access("/bin/eject", X_OK) == 0 && access("/usr/share/help/eject.txt", R_OK) == 0, "disc: eject and its help page are installed");
    check(rozos_diskctl(ROZOS_DISK_EJECT, "nosuchdisk", NULL, 0) == -1 && errno == ENODEV, "disc: ejecting a missing drive is an error");
    if (rozos_mounts(m, sizeof(m)) < 0) return;
    for (line = strtok_r(m, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char p[128];
        DIR *d;
        int n = 0, fd;
        if (sscanf(line, "%31s %95s %15s %15s", dev, mp, fs, kind) < 4) continue;
        if (!strcmp(mp, "/") && !strcmp(fs, "ext2")) {
            errno = 0;
            check(rozos_diskctl(ROZOS_DISK_EJECT, dev, NULL, 0) == -1 && errno == EINVAL, "disc: a hard disk is not ejected");
        }
        if (strcmp(kind, "cd")) continue;
        if ((d = opendir(mp)) != NULL) { while (readdir(d)) n++; closedir(d); }
        snprintf(p, sizeof(p), "%s/systest.tmp", mp);
        errno = 0;
        fd = open(p, O_CREAT | O_WRONLY, 0644);
        check(n > 0 && fd < 0 && errno == EROFS, "disc: the files are listed and nothing can be written");
        if (fd >= 0) close(fd);
    }
}

static void test_phone(void);                           /* ধাপ ৪১ভ */
static void test_phase37a(void);
static void test_phase37b(void);
static void test_phase37d(void);
static void test_phase38n(void);
static void test_phase38p(void);
static void test_phase38q(void);
static void test_phase38s(void);
static void test_phase38u_share(void);
static void test_phase38u_dbg(void);
static void test_phase38u_apps(void);
static void test_phase38v_print(void);
static void test_phase38w_printers(void);
static void test_phase38x_dhcp6(void);
static void test_phase38y_absvol(void);
static void test_phase38z_h2e(void);
static void test_phase39a_ent(void);
static void test_phase39b_sign(void);
static void test_phase39c_rtl8125(void);
static void test_phase39d_mix(void);
static void test_phase39e_jack(void);
static void test_phase39f_heap(void);
static void test_phase39g_rollback(void);
static void test_phase39h_smap(void);
static void test_phase39i_aslr(void);
static void test_phase39k_ssp(void);
static void test_phase39l_fw(void);
static void test_phase40a_mesa(void);
static void test_phase40b_joy(void);
static void test_phase40c_spawn(void);
static void test_phase40d_sigmask(void);
static void test_phase40g_fds(void);
static void test_phase40g_scm(void);
static void test_phase40h_memfd(void);
static void test_phase40h_filemap(void);
static void test_phase40h_eventfd(void);
static void test_phase40h_epoll(void);
static void test_phase40h_misc(void);
static void test_phase40i_chmod(void);
static void test_phase40j_cref_bn(void);
static void test_phase40j_fionbio(void);
/* ধাপ ৪০ঢ: install/hardware/network-এর বাংলা সাহায্য পাতা */
static void test_phase40n_help_bn(void)
{
    static const char *pages[] = {
        "boot", "boot-menu", "partitions", "fat", "mount", "disks", "rescue", "kinstall",
        "reboot", "poweroff", "usb", "joystick", "network", "firewall", "ifconfig", "ping",
        "nslookup", "http-get", "tls", "wifi", "bluetooth", "sound", "print", "rozprint",
        "rozpkg", "rozupdate", "packages", "persistence", "real-hardware", "qemu",
        "rozinstall", "screenshot", "logs", "version", "display", NULL };
    static char buf[16384];
    char path[96];
    int i, n = 0, ok;
    char *a_wifi[] = { "/bin/rozhelp", "-b", "wifi", NULL };
    char *e_term[] = { "PATH=/bin", "HOME=/tmp/langtest2", "TERM=rozos", NULL };

    for (i = 0; pages[i]; i++) {
        struct stat st;
        snprintf(path, sizeof(path), "/usr/share/help/bn/%s.txt", pages[i]);
        if (stat(path, &st) == 0 && st.st_size > 0) n++;
        else printf("  missing %s\n", path);
    }
    check(n == i, "help -b: the install, hardware and network pages are in Bangla");
    mkdir("/tmp/langtest2", 0755);
    ok = run_capture_env(a_wifi, e_term, buf, sizeof(buf)) == 0 &&
         strstr(buf, "যুক্ত হওয়া (Connecting)") && strstr(buf, "wifi connect NAME PASSWORD") &&
         !strstr(buf, "#en-sha") && !strstr(buf, "এই পাতার বাংলা এখনো নেই");
    check(ok, "help -b wifi: the Bangla page with the same commands");
    rmdir("/tmp/langtest2");
}

/* ধাপ ৪০ণ: programming-এর বাংলা সাহায্য পাতা */
static void test_phase40o_help_bn(void)
{
    static const char *pages[] = {
        "hello", "scanf", "c-programming", "cjson", "random", "zlib", "lua", "graphics",
        "framebuffer", "make", "tcc", "binutils", "gcc", "toolchain", "self-hosting", "sdk",
        "rozlibc", "posix", "sockets", "signals", "threads", "processes", "shm", "pty",
        "syscalls", "sqlite", "rozgfx", "rozui", "rozhttp", "ptrace", "luagame", "rozdbg",
        "ld-rozos", "rozgame", NULL };
    static char buf[16384];
    char path[96];
    int i, n = 0, ok;
    char *a_tcc[] = { "/bin/rozhelp", "-b", "tcc", NULL };
    char *e_term[] = { "PATH=/bin", "HOME=/tmp/langtest3", "TERM=rozos", NULL };

    for (i = 0; pages[i]; i++) {
        struct stat st;
        snprintf(path, sizeof(path), "/usr/share/help/bn/%s.txt", pages[i]);
        if (stat(path, &st) == 0 && st.st_size > 0) n++;
        else printf("  missing %s\n", path);
    }
    check(n == i, "help -b: the programming pages are in Bangla");
    mkdir("/tmp/langtest3", 0755);
    ok = run_capture_env(a_tcc, e_term, buf, sizeof(buf)) == 0 &&
         strstr(buf, "কোথায় কী (Where things are)") && strstr(buf, "tcc -run file.c args") &&
         !strstr(buf, "#en-sha") && !strstr(buf, "এই পাতার বাংলা এখনো নেই");
    check(ok, "help -b tcc: the Bangla page with the same commands");
    rmdir("/tmp/langtest3");
}

/* ধাপ ৪০ধ: এই help পাতা কি কোনো rozpkg প্যাকেজের? (dbdir-এর *.list-এ "usr/share/help/NAME" লাইন)
 * প্যাকেজ (browser, webrender ...) নিজের পাতা আনে, বাংলা ছাড়াও — সেগুলো OS-এর পাতা নয় */
static int help_page_from_pkg(const char *dbdir, const char *name)
{
    char want[300], line[400], path[600];
    DIR *d = opendir(dbdir);
    struct dirent *e;
    int found = 0;
    if (!d) return 0;
    snprintf(want, sizeof(want), "usr/share/help/%s", name);
    while (!found && (e = readdir(d)) != NULL) {
        size_t n = strlen(e->d_name);
        FILE *f;
        if (n < 6 || strcmp(e->d_name + n - 5, ".list") != 0) continue;
        snprintf(path, sizeof(path), "%s/%s", dbdir, e->d_name);
        if (!(f = fopen(path, "r"))) continue;
        while (!found && fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = '\0';
            if (!strcmp(line, want)) found = 1;
        }
        fclose(f);
    }
    closedir(d);
    return found;
}

/* OS-এর help পাতা গোনা: total, তার কয়টার বাংলা আছে (bn), আর কয়টা প্যাকেজের বলে বাদ (pkg) */
static void help_bn_count(const char *dbdir, int *total, int *bn, int *pkg, int verbose)
{
    char path[300];
    DIR *d = opendir("/usr/share/help");
    struct dirent *e;
    *total = *bn = *pkg = 0;
    while (d && (e = readdir(d)) != NULL) {
        size_t n = strlen(e->d_name);
        struct stat st;
        if (n < 5 || strcmp(e->d_name + n - 4, ".txt") != 0) continue;
        if (help_page_from_pkg(dbdir, e->d_name)) { (*pkg)++; continue; }   /* ধাপ ৪০ধ */
        (*total)++;
        snprintf(path, sizeof(path), "/usr/share/help/bn/%s", e->d_name);
        if (stat(path, &st) == 0 && st.st_size > 0) (*bn)++;
        else if (verbose) printf("  no Bangla page for %s\n", e->d_name);
    }
    if (d) closedir(d);
}

/* ---------- ধাপ ৪১খ: একসাথে অনেক থ্রেড আর অনেক poll (কয়েক ট্যাবের ব্রাউজার) ---------- */
#define Z_THREADS 400
static volatile int z_go;                        /* futex */
static volatile int z_asleep, z_bad;

static void *z_sleeper(void *a)
{
    (void)a;
    __sync_fetch_and_add(&z_asleep, 1);
    while (!z_go) {
        long r = __syscall6(202, (long)&z_go, 0 /* FUTEX_WAIT */, 0, 0, 0, 0);
        if (r != 0 && r != -EAGAIN) {            /* আগে ২৫৬ জনের পরে ENOMEM (আর pthread_cond_wait ঘুরত) */
            __sync_fetch_and_add(&z_bad, 1);
            break;
        }
    }
    return NULL;
}

struct z_wake { int fd, mode; long long at; };    /* mode: ০ write, ১ close, ২ read (জায়গা করা) */

static long long z_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

static void *z_waker(void *a)
{
    struct z_wake *w = a;
    static char buf[70000];
    uint64_t one = 1;
    usleep(15000);                               /* ততক্ষণে মূল থ্রেড poll-এ ঘুমিয়ে */
    w->at = z_us();
    if (w->mode == 0) write(w->fd, &one, 8);     /* eventfd-ও ৮ বাইট চায় */
    else if (w->mode == 1) close(w->fd);
    else while (read(w->fd, buf, sizeof(buf)) == (ssize_t)sizeof(buf)) { }
    return NULL;
}

/* অন্য থ্রেড fd-তে কিছু করলে poll/epoll কত তাড়াতাড়ি জাগে; সবচেয়ে ভালো ৩ বারের। সংকেত হারালে ১০০ ms লাগত */
static int z_latency(int pollfd, int events, int epoll, int actfd, int mode)
{
    long long best = 1 << 30;
    int i;
    for (i = 0; i < 3; i++) {
        struct z_wake w = { actfd, mode, 0 };
        struct pollfd pf = { pollfd, (short)events, 0 };
        struct epoll_event ev;
        pthread_t th;
        long long d;
        uint64_t v;
        int n;
        if (pthread_create(&th, NULL, z_waker, &w)) return 0;
        n = epoll ? epoll_wait(pollfd, &ev, 1, 3000) : poll(&pf, 1, 3000);
        d = z_us();
        pthread_join(th, NULL);
        if (n != 1) return 0;
        d -= w.at;
        if (d < best) best = d;
        if (mode) return best < 60000;           /* একবারই করা যায় */
        if (!epoll) read(pollfd, &v, 8);
        else return best < 60000;
    }
    return best < 60000;
}

static void test_phase41b_wake(void)
{
    static pthread_t th[Z_THREADS];
    pthread_attr_t at;
    int i, n = 0, sv[2], pp[2], ep, ep2, e, ls, c, s, pr;
    struct epoll_event ev;
    struct sockaddr_in sa;
    socklen_t sl = sizeof(sa);
    char big[4096];

    /* futex: আগে সারা OS-এ ২৫৬ জনের বেশি ঘুমাতে পারত না */
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 32768);
    for (i = 0; i < Z_THREADS; i++) if (pthread_create(&th[n], &at, z_sleeper, NULL) == 0) n++;
    while (z_asleep < n) usleep(1000);
    usleep(50000);
    z_go = 1;
    i = (int)__syscall6(202, (long)&z_go, 1 /* FUTEX_WAKE */, Z_THREADS, 0, 0, 0);
    check(n == Z_THREADS && z_bad == 0 && i > 256, "futex: 400 threads sleep at the same time and one wake wakes them all");
    for (i = 0; i < n; i++) pthread_join(th[i], NULL);

    /* poll/epoll শুধু নিজের fd-র ঘটনায় জাগে — আর সেটা হারায় না */
    pipe(pp);
    check(z_latency(pp[0], POLLIN, 0, pp[1], 0), "poll: a write to a pipe wakes the reader at once");
    fcntl(pp[1], F_SETFL, O_NONBLOCK);
    fcntl(pp[0], F_SETFL, O_NONBLOCK);
    memset(big, 1, sizeof(big));
    while (write(pp[1], big, sizeof(big)) > 0) { }
    check(z_latency(pp[1], POLLOUT, 0, pp[0], 2), "poll: reading a full pipe wakes the writer at once");
    while (read(pp[0], big, sizeof(big)) > 0) { }
    check(z_latency(pp[0], POLLIN, 0, pp[1], 1), "poll: closing a pipe wakes the reader at once");
    close(pp[0]);

    socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
    check(z_latency(sv[0], POLLIN, 0, sv[1], 0), "poll: a message on a socketpair wakes the other side at once");
    e = eventfd(0, 0);
    check(z_latency(e, POLLIN, 0, e, 0), "poll: an eventfd wakes its reader at once");

    ep = epoll_create1(0);                       /* epoll-এর ভেতরে epoll: ভেতরের fd-র ঘটনাও জাগায় */
    ep2 = epoll_create1(0);
    ev.events = EPOLLIN; ev.data.fd = sv[0];
    epoll_ctl(ep2, EPOLL_CTL_ADD, sv[0], &ev);
    ev.data.fd = ep2;
    epoll_ctl(ep, EPOLL_CTL_ADD, ep2, &ev);
    check(z_latency(ep, 0, 1, sv[1], 0), "epoll: an event inside a nested epoll wakes the outer one at once");
    read(sv[0], big, 8);
    check(z_latency(ep, 0, 1, sv[1], 1), "epoll: the other side closing wakes epoll_wait at once");
    close(ep); close(ep2); close(sv[0]); close(e);

    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ls = socket(AF_INET, SOCK_STREAM, 0);
    c = socket(AF_INET, SOCK_STREAM, 0);
    if (bind(ls, (struct sockaddr *)&sa, sizeof(sa)) == 0 && listen(ls, 2) == 0 &&
        getsockname(ls, (struct sockaddr *)&sa, &sl) == 0 && connect(c, (struct sockaddr *)&sa, sizeof(sa)) == 0 &&
        (s = accept(ls, NULL, NULL)) >= 0) {
        check(z_latency(s, POLLIN, 0, c, 0), "poll: data on a TCP connection wakes the reader at once");
        check(z_latency(s, POLLIN, 0, c, 1), "poll: the other side closing a TCP connection wakes the reader at once");
        close(s);
    } else {
        check(0, "poll: data on a TCP connection wakes the reader at once (no loopback connection)");
        close(c);
    }
    close(ls);

    /* থ্রেডের নিজের nice: প্রসেসেরটা বদলায় না */
    pr = getpriority(PRIO_PROCESS, 0);
    check(prctl(PR_ROZ_THREAD_NICE, -5) == 0 && getpriority(PRIO_PROCESS, 0) == pr,
          "prctl: PR_ROZ_THREAD_NICE changes only the calling thread");
    prctl(PR_ROZ_THREAD_NICE, pr);
}

/* ধাপ ৪১গ: fork আর প্রসেস শেষ পাতার কাজ BKL ছাড়া করে — নিজস্ব আর ভাগ করা পাতা মিশিয়ে, কয়েকজন একসাথে */
#define C41_PRIV (32u << 20)
#define C41_SH   (2u << 20)
static void *c41_sleeper(void *a) { while (!*(volatile int *)a) usleep(2000); return NULL; }
static int c41_round(unsigned char *priv, unsigned *sh, int kids)
{
    int i, st, ok = 1;
    unsigned k;
    pid_t pid[4];
    for (i = 0; i < kids; i++) {
        pid[i] = fork();
        if (pid[i] == 0) {
            for (k = 0; k < C41_PRIV; k += 4096) if (priv[k] != (unsigned char)(k >> 12)) _exit(1);
            for (k = 0; k < C41_PRIV; k += 16384) priv[k] = 0xEE;      /* মা এটা দেখবে না */
            for (k = (unsigned)i; k < C41_SH / 4; k += 1024) __sync_fetch_and_add(&sh[k - (unsigned)i], 1);   /* মা দেখবে */
            _exit(0);
        }
        if (pid[i] < 0) ok = 0;
    }
    for (i = 0; i < kids; i++) if (pid[i] > 0 && (waitpid(pid[i], &st, 0) != pid[i] || st != 0)) ok = 0;
    for (k = 0; k < C41_PRIV; k += 4096) if (priv[k] != (unsigned char)(k >> 12)) ok = 0;
    return ok;
}
static void test_phase41c_fork(void)
{
    unsigned char *priv = mmap(NULL, C41_PRIV, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    unsigned *sh = mmap(NULL, C41_SH, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    struct sysinfo a, b;
    pthread_t th;
    static volatile int stop;
    unsigned k, want;
    int i, ok = 1;
    FILE *f;
    char line[128] = "";
    if (priv == MAP_FAILED || sh == MAP_FAILED) { check(0, "fork: memory for the test"); return; }
    for (k = 0; k < C41_PRIV; k += 4096) priv[k] = (unsigned char)(k >> 12);
    (void)c41_round(priv, sh, 1);
    sysinfo(&a);
    for (i = 0; i < 5; i++) ok &= c41_round(priv, sh, 4);
    check(ok, "fork: 4 children at once of a 32 MiB process - private pages stay private");
    if (pthread_create(&th, NULL, c41_sleeper, (void *)&stop) == 0) {
        ok = c41_round(priv, sh, 2);
        stop = 1;
        pthread_join(th, NULL);
        check(ok, "fork: the same from a process with two threads");
    }
    want = 1 + 5 * 4 + 2;
    for (k = 0, ok = 1; k < C41_SH / 4; k += 1024) if (sh[k] != want) ok = 0;
    check(ok, "fork: shared pages are the same memory in every child");
    usleep(300000);
    sysinfo(&b);
    check((long long)a.freeram - (long long)b.freeram < (8 << 20), "fork: the memory of ended children is given back");
    munmap(priv, C41_PRIV);
    munmap(sh, C41_SH);
    f = popen("kmon locks", "r");
    ok = 0;
    if (f) { while (fgets(line, sizeof(line), f)) if (strstr(line, "Big Kernel Lock held")) ok = 1; pclose(f); }
    check(ok, "kmon locks: works from a terminal window or a pipe");
}

/* ধাপ ৪০ত: kernel আর বাকি পাতা - এখন প্রতিটা English পাতার বাংলা আছে */
static void test_phase40p_help_bn(void)
{
    static char buf[16384];
    int total = 0, bn = 0, pkg = 0, ok, t2, b2, p2, fd;
    char *a_smp[] = { "/bin/rozhelp", "-b", "smp", NULL };
    char *e_term[] = { "PATH=/bin", "HOME=/tmp/langtest4", "TERM=rozos", NULL };

    help_bn_count("/var/lib/rozpkg/installed", &total, &bn, &pkg, 1);
    if (pkg) printf("  (%d help page(s) of installed packages not counted)\n", pkg);
    check(total >= 147 && bn == total, "help -b: every help page has a Bangla page");

    /* ধাপ ৪০ধ: প্যাকেজের পাতা সত্যিই বাদ যায় — নকল তালিকা /tmp-এ (আসল rozpkg তালিকায় হাত দেওয়া হয় না) */
    mkdir("/tmp/pkgdb-test", 0755);
    fd = open("/tmp/pkgdb-test/zz-systest.list", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { (void)!write(fd, "usr/share/help/\nusr/share/help/zz-pkgpage.txt\n", 46); close(fd); }
    ok = fd >= 0;
    fd = open("/usr/share/help/zz-pkgpage.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { (void)!write(fd, "# zz-pkgpage\nOnly English here.\n", 32); close(fd); }
    ok = ok && fd >= 0;
    /* ধাপ ৪০ভ: আসল প্যাকেজের তালিকাও (/tmp/pkgdb-test-এ কপি) — নইলে বসানো browser/webrender-এর পাতা গোনায় আসত */
    {
        DIR *d = opendir("/var/lib/rozpkg/installed");
        struct dirent *e;
        char a[300], b[300];
        static char cp[65536];
        while (d && (e = readdir(d)) != NULL) {
            size_t n = strlen(e->d_name);
            int in, out, r;
            if (n < 6 || strcmp(e->d_name + n - 5, ".list") || !strcmp(e->d_name, "zz-systest.list")) continue;
            snprintf(a, sizeof(a), "/var/lib/rozpkg/installed/%s", e->d_name);
            snprintf(b, sizeof(b), "/tmp/pkgdb-test/%s", e->d_name);
            in = open(a, O_RDONLY);
            out = in >= 0 ? open(b, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
            while (out >= 0 && (r = (int)read(in, cp, sizeof(cp))) > 0) (void)!write(out, cp, (size_t)r);
            if (in >= 0) close(in);
            if (out >= 0) close(out);
        }
        if (d) closedir(d);
    }
    help_bn_count("/tmp/pkgdb-test", &t2, &b2, &p2, 0);
    ok = ok && p2 == pkg + 1 && t2 == b2;                /* প্যাকেজের পাতা বাদ, বাকি সব বাংলা */
    help_bn_count("/var/lib/rozpkg/installed", &t2, &b2, &p2, 0);
    ok = ok && p2 == pkg && t2 == b2 + 1;                /* নকল তালিকা ছাড়া সেটা OS-এর পাতা — বাংলা নেই */
    unlink("/usr/share/help/zz-pkgpage.txt");
    {                                            /* ধাপ ৪০ভ: কপি করা তালিকাসহ সব মোছা */
        DIR *d = opendir("/tmp/pkgdb-test");
        struct dirent *e;
        char a[300];
        while (d && (e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.') continue;
            snprintf(a, sizeof(a), "/tmp/pkgdb-test/%s", e->d_name);
            unlink(a);
        }
        if (d) closedir(d);
    }
    rmdir("/tmp/pkgdb-test");
    check(ok, "help -b: help pages of rozpkg packages are not counted");
    mkdir("/tmp/langtest4", 0755);
    ok = run_capture_env(a_smp, e_term, buf, sizeof(buf)) == 0 &&
         strstr(buf, "smptest [threads] [work]") && strstr(buf, "এখন যা চলে (What works now") &&
         !strstr(buf, "এই পাতার বাংলা এখনো নেই");
    check(ok, "help -b smp: the longest page in Bangla");
    rmdir("/tmp/langtest4");
}

/* ধাপ ৪০ধ: ১০২৪-এর বেশি atexit/__cxa_atexit — আর ব্যর্থ হয় না, আর সব ঠিক উল্টো ক্রমে চলে */
int __cxa_atexit(void (*fn)(void *), void *arg, void *dso);
#define AX_N 3000
static int ax_next = AX_N - 1, ax_bad, ax_fd = -1;
static void ax_handler(void *arg)
{
    long i = (long)arg;
    if (i != ax_next) ax_bad = 1;
    ax_next--;
    if (i == 0) (void)!write(ax_fd, ax_bad || ax_next != -1 ? "bad" : "ok!", 3);   /* প্রথম বসানোটা চলে সবার শেষে */
}
static void test_phase40s_atexit(void)
{
    int p[2], st = -1, ok = 0;
    char r[4] = "";
    pid_t c;
    if (pipe(p) < 0) { check(0, "atexit: more than 1024 handlers"); return; }
    fflush(stdout);
    c = fork();
    if (c == 0) {
        long i;
        close(p[0]);
        ax_fd = p[1];
        for (i = 0; i < AX_N; i++)
            if (__cxa_atexit(ax_handler, (void *)i, NULL) != 0) _exit(2);
        exit(0);
    }
    close(p[1]);
    if (c > 0) {
        ok = read(p[0], r, 3) == 3 && !memcmp(r, "ok!", 3);
        ok = waitpid(c, &st, 0) == c && WIFEXITED(st) && WEXITSTATUS(st) == 0 && ok;
    }
    close(p[0]);
    check(ok, "atexit: more than 1024 handlers (3000), all run in reverse order");
}

/* ধাপ ৪০ধ: rozsh-এ `NAME=মান কমান্ড` — শুধু ওই কমান্ডে, pipe-এও; পরে আগের মান (না থাকলে নেই) */
static void test_phase40s_rozsh(void)
{
    char out[512];
    int st = -1;
    char *a[] = { "/bin/rozsh", "-c",
        "unset ZZ40S; ZZ40S=one /bin/printenv ZZ40S; echo \"[$ZZ40S]\"; ZZ40S=two /bin/printenv ZZ40S | /bin/cat; "
        "export ZZ40S=keep; ZZ40S=tmp A40S=b /bin/printenv ZZ40S A40S; echo \"[$ZZ40S][$A40S]\"", NULL };
    int ok = run_capture(a, out, sizeof(out), &st) == 0 && WIFEXITED(st) &&
             !strcmp(out, "one\n[]\ntwo\ntmp\nb\n[keep][]\n");
    if (!ok) printf("  got: %s\n", out);
    check(ok, "rozsh: NAME=value command sets NAME for that command only (also in a pipe)");
}

static void test_phase40j_fopen_threads(void);
static void test_phase40k_cref_bn(void);
static void test_phase40l_cref_bn(void);
static void test_phase40m_lang(void);
void smash_probe(int n);
static void test_phase36b(void);

/* ধাপ ৩৫ক: Bluetooth — ডঙ্গল থাকলে /dev/hci0-এ Reset-এর উত্তর; না থাকলে /dev/hci0 নেই; bt প্রোগ্রাম আছে */
static void test_phase35a(void)
{
    int fd, ok = 0, sk = btd_connect();
    check(access("/bin/bt", X_OK) == 0, "bluetooth: /bin/bt is installed");
    check(access("/bin/rozbtd", X_OK) == 0, "bluetooth: /bin/rozbtd is installed (phase 35b)");
    if (sk >= 0) {                               /* ৩৫খ: rozbtd চলছে — /dev/hci0 ওর, তাই socket-এ জিজ্ঞেস */
        char b[256];
        int n = 0, r;
        struct pollfd pf;
        if (write(sk, "ping\n", 5) == 5)
            while (n < (int)sizeof b - 1) {
                pf.fd = sk; pf.events = POLLIN; pf.revents = 0;
                if (poll(&pf, 1, 2000) <= 0) break;
                r = (int)read(sk, b + n, sizeof b - 1 - (size_t)n);
                if (r <= 0) break;
                n += r; b[n] = 0;
                if (strstr(b, "OK rozbtd")) { ok = 1; break; }
            }
        close(sk);
        check(ok, "bluetooth: rozbtd answers on " BTD_SOCK);
        return;
    }
    fd = open("/dev/hci0", O_RDWR);
    if (fd < 0) ok = errno == ENOENT || errno == ENODEV;
    else {
        static const unsigned char reset[4] = { 0x01, 0x03, 0x0C, 0x00 };
        unsigned char buf[4096];
        struct pollfd pf;
        int i;
        if (write(fd, reset, 4) == 4)
            for (i = 0; i < 10 && !ok; i++) {
                pf.fd = fd; pf.events = POLLIN; pf.revents = 0;
                if (poll(&pf, 1, 500) <= 0) break;
                if (read(fd, buf, sizeof buf) >= 7 && buf[0] == 0x04 && buf[1] == 0x0E && buf[4] == 0x03 && buf[5] == 0x0C) ok = 1;
            }
        close(fd);
    }
    check(ok, "bluetooth: no adapter, or the adapter answers HCI Reset on /dev/hci0");
}

static void test_phase34f(void)
{
    int m, v = -1, ok;
    check(file_has("/usr/share/doc/rozos/rozos-for-games-ai.txt", "== PROMPT", "==== rozgame.h ===="),
          "ai docs: rozos-for-games-ai.txt has the prompt and rozgame.h");
    check(file_has("/usr/share/doc/rozos/rozos-for-system-ai.txt", "== PROMPT", "ui_tab_navigation"),
          "ai docs: rozos-for-system-ai.txt has the prompt and the current rozui.h");
    check(access("/usr/share/doc/rozos/rozos-for-ai.txt", F_OK) != 0, "ai docs: old rozos-for-ai.txt is gone");
    m = open("/dev/mixer", O_RDONLY);
    ok = m < 0 || (ioctl(m, 0x80044DF0, &v) == 0 && v >= 0 && v <= 15);   /* ৩৯ঙ: bit2/3 = হেডফোন */
    if (m >= 0) close(m);
    check(ok, "mixer: rozOS query 0xF0 (USB mic / USB speaker / headphones) answers 0..15");
}

static void test_phase34e6(void)
{
    enum { BIG = 1024 * 1024 };
    char *big = (char *)malloc(BIG), res = 0;
    int p1[2], p2[2], st = 0, pid, i, ok;
    struct sysinfo si0, si1;

    if (!big || pipe(p1) < 0 || pipe(p2) < 0) {
        check(0, "cow: setup (malloc, pipes)");
        free(big);
        return;
    }
    memset(big, 'A', BIG);
    memset(cow_global, 'g', sizeof(cow_global));
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        char c, *q;
        int good = 1;
        struct timespec *ts = (struct timespec *)(cow_global + 4096);
        read(p1[0], &c, 1);                          /* মা আগে নিজের কপিতে লিখুক */
        for (i = 0; i < BIG; i += 4093) if (big[i] != 'A') good = 0;
        if (cow_global[0] != 'g') good = 0;
        memset(big, 'C', BIG);                       /* সন্তানের লেখা — নিজের কপিতে */
        for (i = 0; i < BIG; i += 4093) if (big[i] != 'C') good = 0;
        /* কার্নেল লেখে COW পেজে: read() (copy_to_user) আর clock_gettime (AP-তে সরাসরি) */
        q = cow_global + 2 * 4096;
        if (read(p1[0], q, 5) != 5 || memcmp(q, "hello", 5) != 0) good = 0;
        if (clock_gettime(CLOCK_MONOTONIC, ts) != 0 || (ts->tv_sec == 0 && ts->tv_nsec == 0)) good = 0;
        c = good ? 'Y' : 'N';
        write(p2[1], &c, 1);
        _exit(good ? 0 : 3);
    }
    memset(big, 'B', BIG);
    write(p1[1], "x", 1);
    write(p1[1], "hello", 5);
    ok = pid > 0 && read(p2[0], &res, 1) == 1 && res == 'Y' &&
         waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0;
    check(ok, "cow fork: child sees memory as at fork; its writes (and kernel's) stay its own");
    ok = 1;
    for (i = 0; i < BIG; i += 4093) if (big[i] != 'B') ok = 0;
    for (i = 0; i < (int)sizeof(cow_global); i += 511) if (cow_global[i] != 'g') ok = 0;
    check(ok, "cow fork: parent keeps its own writes, child's never show up");

    /* শুধু-পড়া পেজ: সন্তানে লেখা = SIGSEGV; mprotect করে লিখলে মা-র পেজ অক্ষত */
    {
        char *ro = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        ok = ro != MAP_FAILED;
        if (ok) {
            memset(ro, 'r', 4096);
            mprotect(ro, 4096, PROT_READ);
            fflush(stdout);
            pid = fork();
            if (pid == 0) { ro[0] = 'x'; _exit(0); }
            ok = pid > 0 && waitpid(pid, &st, 0) == pid && WIFSIGNALED(st) && WTERMSIG(st) == SIGSEGV;
            fflush(stdout);
            pid = fork();
            if (pid == 0) {
                if (mprotect(ro, 4096, PROT_READ | PROT_WRITE) != 0) _exit(1);
                ro[0] = 'x';
                _exit(ro[0] == 'x' ? 0 : 2);
            }
            ok = ok && pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0 && ro[0] == 'r';
            munmap(ro, 4096);
        }
        check(ok, "cow fork: read-only page stays read-only; mprotect + write copies");
    }

    /* নাতি: তিন প্রজন্ম একই পেজ — প্রত্যেকে নিজের */
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        int g, s2 = 0, good = 1;
        memset(big, 'D', 4096);
        fflush(stdout);
        g = fork();
        if (g == 0) {
            int gg = big[0] == 'D' && big[4096] == 'B';
            memset(big, 'E', BIG);
            _exit(gg ? 0 : 1);
        }
        if (g < 0 || waitpid(g, &s2, 0) != g || !WIFEXITED(s2) || WEXITSTATUS(s2) != 0) good = 0;
        if (big[0] != 'D' || big[4096] != 'B') good = 0;
        _exit(good ? 0 : 1);
    }
    ok = pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0 && big[0] == 'B';
    check(ok, "cow fork: grandchild, child and parent each keep their own page");

    /* বারবার fork + লেখা + exit: মেমরি ফেরত আসে (ফাঁস নেই) */
    sysinfo(&si0);
    for (i = 0; i < 30; i++) {
        fflush(stdout);
        pid = fork();
        if (pid == 0) { memset(big, 'F', BIG); _exit(0); }
        if (pid < 0 || waitpid(pid, &st, 0) != pid) break;
        big[(i * 4096) % BIG] = 'B';                  /* মা-ও লেখে (একাই থাকলে কপি নয়) */
    }
    sysinfo(&si1);
    check(i == 30 && (long)(si0.freeram / 1024) - (long)(si1.freeram / 1024) < 8 * 1024,
          "cow fork: 30 x (fork + 1 MiB write + exit) gives the memory back");
    close(p1[0]); close(p1[1]); close(p2[0]); close(p2[1]);
    free(big);
}

static void test_phase27a2(void)
{
    static char b[8192];
    int fd = open("/dev/kmsg", O_RDONLY);
    ssize_t n = fd >= 0 ? read(fd, b, sizeof(b) - 1) : -1;
    long k;
    if (fd >= 0) close(fd);
    if (n > 0) b[n] = 0;
    check(n > 0 && strstr(b, "rozOS") != NULL, "/dev/kmsg has the kernel messages");
    k = rozos_kcmd("pmm", b, sizeof(b));
    check(k > 0, "rozos_kcmd(\"pmm\") returns kmon's text");
    check(rozos_kcmd("reboot", b, sizeof(b)) < 0, "rozos_kcmd refuses reboot");
}

/* ধাপ ২৭ক: screenshot — /dev/fb0 পড়ে PNG (ফ্রেমবাফার না থাকলে বাদ) */
static void test_phase27a(void)
{
    char *argv[] = { "screenshot", "-o", "/tmp/.systest-shot.png", NULL };
    unsigned char sig[8] = { 0 };
    int st = -1, fd;
    if (access("/dev/fb0", F_OK) != 0) {
        check(1, "screenshot (no framebuffer - skipped)");
        return;
    }
    check(run("/bin/screenshot", argv, &st) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0, "screenshot -o writes a file");
    fd = open("/tmp/.systest-shot.png", O_RDONLY);
    if (fd >= 0) { read(fd, sig, 8); close(fd); }
    check(sig[0] == 0x89 && sig[1] == 'P' && sig[2] == 'N' && sig[3] == 'G', "screenshot is a PNG");
    unlink("/tmp/.systest-shot.png");
}

static void test_phase25b(void)
{
    const char *path = "/home/.systest-25b";
    size_t n = 600 * 1024, i, got = 0;
    unsigned char *a = (unsigned char *)malloc(n), *b = (unsigned char *)malloc(n);
    struct stat st;
    int fd, ok = 0, same = 0, k;
    if (!a || !b) {
        check(0, "write cache test: memory");
        free(a);
        free(b);
        return;
    }
    for (i = 0; i < n; i++) a[i] = (unsigned char)(i * 31 + (i >> 9));
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        ok = write(fd, a, 5000) == 5000 &&                         /* ছোট, অসমান */
             write(fd, a + 5000, n - 5000) == (ssize_t)(n - 5000) && /* বড় একটানা */
             pwrite(fd, "XYZ", 3, 4093) == 3 &&                     /* দুই ব্লকের সীমায় বদল */
             pwrite(fd, "Q", 1, 300000) == 1;
        memcpy(a + 4093, "XYZ", 3);
        a[300000] = 'Q';
        close(fd);
    }
    fd = open(path, O_RDONLY);
    if (fd >= 0) {
        ssize_t r;
        while (got < n && (r = read(fd, b + got, n - got)) > 0) got += (size_t)r;
        same = got == n && !memcmp(a, b, n);
        close(fd);
    }
    check(ok && same, "write cache: small, large and in-place writes read back the same at once");
    fd = open(path, O_RDWR);
    check(fd >= 0 && fsync(fd) == 0, "fsync() writes the cached data to the disk");
    if (fd >= 0) close(fd);
    for (k = 0; k < 20; k++) {                                     /* অনেক ছোট ফাইল */
        char nm[64];
        snprintf(nm, sizeof(nm), "%s.%d", path, k);
        fd = open(nm, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) {
            if (write(fd, nm, strlen(nm)) != (ssize_t)strlen(nm)) ok = 0;
            close(fd);
        } else {
            ok = 0;
        }
    }
    sync();
    for (k = 0; k < 20; k++) {
        char nm[64], rd[64];
        int m;
        snprintf(nm, sizeof(nm), "%s.%d", path, k);
        m = read_all(nm, rd, sizeof(rd));
        if (m != (int)strlen(nm) || memcmp(rd, nm, (size_t)m)) ok = 0;
        unlink(nm);
    }
    check(ok && stat(path, &st) == 0 && st.st_size == (off_t)n, "20 small files + sync(): all there");
    unlink(path);
    free(a);
    free(b);
}

/* ---------- ধাপ ৪২থ: WebP পড়া (স্থির lossy, lossless + alpha, চলমান) ----------
 * ছোট নমুনা ছবি এখানেই (হোস্টে Pillow/libwebp দিয়ে বানানো): ৮x৬ লাল lossy, ৫x৪ আধা-স্বচ্ছ সবুজ lossless,
 * ৬x৬ দুই ফ্রেম (লাল ১২০ ms, নীল ৩০০ ms) */
static const unsigned char st42q_lossy[68] = {
    0x52, 0x49, 0x46, 0x46, 0x3c, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x20, 0x30, 0x00, 0x00, 0x00,
    0xd0, 0x01, 0x00, 0x9d, 0x01, 0x2a, 0x08, 0x00, 0x06, 0x00, 0x00, 0xc0, 0x12, 0x25, 0xa0, 0x02, 0x74, 0xba, 0x01, 0xf8,
    0x00, 0x03, 0xb0, 0x00, 0xfe, 0xf9, 0x36, 0xcf, 0xff, 0x3b, 0x06, 0xc4, 0xbb, 0x5e, 0x39, 0xff, 0xfb, 0x8f, 0x2f, 0xdc,
    0x79, 0x7e, 0xe3, 0xcb, 0xff, 0x71, 0x40, 0x00
};
static const unsigned char st42q_lossless[38] = {
    0x52, 0x49, 0x46, 0x46, 0x1e, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x4c, 0x11, 0x00, 0x00, 0x00,
    0x2f, 0x04, 0xc0, 0x00, 0x10, 0x07, 0x50, 0xe4, 0x2a, 0xd4, 0xa3, 0x80, 0x81, 0x88, 0xe8, 0x7f, 0x00, 0x00
};
static const unsigned char st42q_anim[140] = {
    0x52, 0x49, 0x46, 0x46, 0x84, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50, 0x56, 0x50, 0x38, 0x58, 0x0a, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x05, 0x00, 0x00, 0x41, 0x4e, 0x49, 0x4d, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x41, 0x4e, 0x4d, 0x46, 0x28, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00,
    0x00, 0x05, 0x00, 0x00, 0x78, 0x00, 0x00, 0x02, 0x56, 0x50, 0x38, 0x4c, 0x0f, 0x00, 0x00, 0x00, 0x2f, 0x05, 0x40, 0x01,
    0x00, 0x07, 0x10, 0xfd, 0x8f, 0xfe, 0x07, 0x22, 0xa2, 0xff, 0x01, 0x00, 0x41, 0x4e, 0x4d, 0x46, 0x28, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x05, 0x00, 0x00, 0x2c, 0x01, 0x00, 0x00, 0x56, 0x50, 0x38, 0x4c,
    0x0f, 0x00, 0x00, 0x00, 0x2f, 0x05, 0x40, 0x01, 0x00, 0x07, 0x10, 0xd1, 0xff, 0xfe, 0x07, 0x22, 0xa2, 0xff, 0x01, 0x00
};

static int st42q_write(const char *p, const unsigned char *d, size_t n)
{
    FILE *f = fopen(p, "wb");
    int ok = f && fwrite(d, 1, n, f) == n;
    if (f && fclose(f) != 0) ok = 0;
    return ok;
}
static int near(int a, int b) { return a - b <= 12 && b - a <= 12; }

static void test_phase42q(void)
{
    gfx_surface *s, **fr = NULL;
    int *dl = NULL, n, ok;
    uint32_t c;
    ok = gfx_is_webp(st42q_lossy, sizeof(st42q_lossy)) && !gfx_is_webp((const unsigned char *)"RIFF0000WAVE", 12) &&
         st42q_write("/tmp/.st42q-a.webp", st42q_lossy, sizeof(st42q_lossy)) &&
         st42q_write("/tmp/.st42q-b.webp", st42q_lossless, sizeof(st42q_lossless)) &&
         st42q_write("/tmp/.st42q-c.webp", st42q_anim, sizeof(st42q_anim));
    s = ok ? gfx_load_image("/tmp/.st42q-a.webp") : NULL;
    c = s ? s->px[(size_t)3 * s->stride + 4] : 0;
    ok = ok && s && s->w == 8 && s->h == 6 && near((int)GFX_R(c), 200) && near((int)GFX_G(c), 30) && near((int)GFX_B(c), 40);
    if (s) gfx_surface_free(s);
    check(ok, "webp: a lossy picture opens with its size and colour");
    s = gfx_load_image("/tmp/.st42q-b.webp");
    c = s ? s->px[(size_t)2 * s->stride + 3] : 0;
    check(s && s->w == 5 && s->h == 4 && GFX_R(c) == 10 && GFX_G(c) == 200 && GFX_B(c) == 30 && GFX_A(c) == 128,
          "webp: a lossless picture with transparency opens exactly");
    if (s) gfx_surface_free(s);
    n = gfx_load_webp_anim("/tmp/.st42q-c.webp", &fr, &dl);
    ok = n == 2 && fr[0]->w == 6 && fr[0]->h == 6 && dl[0] == 120 && dl[1] == 300 &&
         fr[0]->px[0] == GFX_RGBA(255, 0, 0, 255) && fr[1]->px[0] == GFX_RGBA(0, 0, 255, 255);
    if (n > 0) gfx_free_gif_anim(fr, dl, n);
    s = gfx_load_image("/tmp/.st42q-c.webp");                 /* চলমান ছবির প্রথম ফ্রেম */
    ok = ok && s && s->px[0] == GFX_RGBA(255, 0, 0, 255);
    if (s) gfx_surface_free(s);
    n = gfx_load_webp_anim("/tmp/.st42q-b.webp", &fr, &dl);   /* স্থির = ১ ফ্রেম */
    ok = ok && n == 1;
    if (n > 0) gfx_free_gif_anim(fr, dl, n);
    check(ok, "webp: an animated picture gives every frame and its delay");
    ok = st42q_write("/tmp/.st42q-a.webp", st42q_lossy, sizeof(st42q_lossy) / 2) && gfx_load_image("/tmp/.st42q-a.webp") == NULL &&
         gfx_load_webp_anim("/tmp/.st42q-a.webp", &fr, &dl) == 0 && gfx_image_error() != NULL;
    check(ok, "webp: a broken file is refused, not crashed on");
    unlink("/tmp/.st42q-a.webp"); unlink("/tmp/.st42q-b.webp"); unlink("/tmp/.st42q-c.webp");
}

/* ধাপ ৪২দ: পেছনের root সার্ভিস আর পাসওয়ার্ড ছাড়া চাওয়ার বাঁধা তালিকা */
static int proc_of(const char *name, int ppid_want)      /* এই নামের প্রসেসের pid; ppid_want < 0 = যেকোনো */
{
    static char b[65536];
    char *p, *q;
    long n = rozos_proc_list(b, sizeof(b) - 1);
    if (n <= 0) return 0;
    b[n] = 0;
    for (p = strtok_r(b, "\n", &q); p; p = strtok_r(NULL, "\n", &q)) {
        int pid, ppid, th;
        char st[16], nm[64];
        unsigned long long ms, kib;
        if (sscanf(p, "%d %d %15s %llu %d %llu %63s", &pid, &ppid, st, &ms, &th, &kib, nm) == 7 && !strcmp(nm, name) && (ppid_want < 0 || ppid == ppid_want)) return pid;
    }
    return 0;
}
static int task42(const char *a, const char *b)
{
    static char out[256];
    char *av[] = { (char *)(uintptr_t)a, (char *)(uintptr_t)b, NULL };
    return a42_run(RA_TASK, NULL, NULL, NULL, NULL, av, NULL, out, sizeof(out));
}
static void test_phase42r(void)
{
    char msg[160], b[64];
    char *rmv[] = { "/bin/rm", "-r", A42, NULL };
    struct stat st;
    int ok, sup, fd, n = 0;
    pid_t d, c;

    mkdir(A42, 0755);
    chmod(A42, 0755);
    d = a42_start();
    fd = open(A42 "/etc/rozos.conf", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    ok = fd >= 0 && write(fd, "wallpaper=/a.jpg\nutc_offset=+00:00\nntp=on\n", 44) == 44;
    if (fd >= 0) close(fd);
    chmod(A42 "/etc", 0755);                     /* নিচে ইউজার হয়ে পড়ে দেখা */
    ok = ok && a42(RA_ADD, 0, NULL, NULL, "bimal", "", "boss pw") == 0 && stat(A42 "/home/bimal", &st) == 0;
    if (ok && (c = fork()) == 0) {               /* bimal (Standard) হয়ে */
        be_user(st.st_uid, st.st_gid, 0, NULL);
        STEP(task42("clock-offset", "+06:00") == 0);
        STEP(file_has(A42 "/etc/rozos.conf", "utc_offset=+06:00\n", "wallpaper=/a.jpg\n"));
        STEP(task42("clock-ntp", "off") == 0 && task42("clock-rtc", "local") == 0);
        STEP(file_has(A42 "/etc/rozos.conf", "ntp=off\n", "rtc=local\n"));
        STEP(task42("clock-set", "1800000000") == 0);
        STEP(task42("reboot", NULL) == 0 && task42("poweroff", NULL) == 0 && task42("halt", NULL) == 0);       /* ৪২ab; --test: চলে না */
        STEP(task42("reboot", "-f") == RA_ETASK && task42("poweroff", "/bin/sh") == RA_ETASK);
        STEP(task42("clock-offset", "+6") == RA_ETASK && task42("clock-offset", "+06:00\nx=1") == RA_ETASK && task42("clock-ntp", "maybe") == RA_ETASK);
        STEP(task42("clock-set", "5") == RA_ETASK && task42("eject", "sda") == RA_ETASK && task42("eject", "../sda") == RA_ETASK);
        STEP(task42("pkg-install", "-r") == RA_ETASK && task42("pkg-install", "a;b") == RA_ETASK && task42("pkg-install", "../x") == RA_ETASK && task42("pkg-install", NULL) == RA_ETASK);
        STEP(task42("pkg-remove", "tcc") == RA_ETASK && task42("sh", "-c") == RA_ETASK && task42("", NULL) == RA_ETASK && task42("os-install", "/tmp/x.iso") == RA_ETASK);
        _exit(0);
    }
    ok = ok && result(c, msg, sizeof(msg), "jobs: a Standard user can set the clock without a password, and nothing outside the fixed list");
    check(ok, msg);
    if ((c = fork()) == 0) {                     /* অ্যাকাউন্ট নেই এমন uid (সার্ভিসের মতো) */
        be_user(1999, 1999, 0, NULL);
        _exit(task42("clock-ntp", "on") == RA_EDENIED && file_has(A42 "/etc/rozos.conf", "ntp=off\n", "ntp=off") ? 0 : 1);
    }
    check(child_ok(c), "jobs: a program without an account cannot ask");
    check(file_has(A42 "/var/log/auth.log", "task", "bimal"), "jobs: every request is written to auth.log");
    kill(d, SIGTERM);
    waitpid(d, NULL, 0);

    if ((c = fork()) == 0) {
        char *w[] = { "rozwifid", NULL }, *bt[] = { "rozbtd", NULL }, *u[] = { "rozupdate", "--service", NULL }, *r[] = { "rozpkg", "remove", "no-such-package", NULL };
        char **all[] = { w, bt, u, r };
        int i, wst;
        be_user(1000, 1000, 0, NULL);
        fd = open("/dev/null", O_RDWR);
        dup2(fd, 1); dup2(fd, 2);
        for (i = 0; i < 4; i++) {
            char p[40];
            pid_t k = fork();
            snprintf(p, sizeof(p), "/bin/%s", all[i][0]);
            if (k == 0) { execv(p, all[i]); _exit(0); }
            if (waitpid(k, &wst, 0) != k || !WIFEXITED(wst) || WEXITSTATUS(wst) != 1) _exit(10 + i);
        }
        _exit(0);
    }
    check(child_ok(c), "services: rozwifid, rozbtd, rozupdate --service and rozpkg remove refuse an ordinary user");
    check(file_has("/usr/share/autostart/rozwifid.app", "service: rozwifid", "name:") && file_has("/usr/share/autostart/rozbtd.app", "service: rozbtd", "panel: bluetooth") &&
          file_has("/usr/share/autostart/rozupdate.app", "service: rozupdate --service", "run: rozupdate --daemon") &&
          !strcmp(BTD_SOCK, "/run/rozbtd"), "services: WiFi, Bluetooth and updates are started by init, not by the desktop");
    if ((fd = btd_connect()) >= 0) {             /* চলছে (Text mode-এ বা বন্ধ করা থাকলে নয়): init > init --services > rozbtd, root হয়ে */
        struct ucred u;
        socklen_t l = sizeof(u);
        int pid = proc_of("rozbtd", -1);
        sup = 0;
        ok = getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &u, &l) == 0 && u.uid == 0;
        if (pid) for (c = 2; c < pid && !sup; c++) if (proc_of("rozbtd", (int)c) == pid) sup = (int)c;
        ok = ok && sup && proc_of("init", 1) == sup;
        close(fd);
        check(ok, "services: rozbtd runs as root, under init's service keeper");
    }
    snprintf(b, sizeof(b), "%s", "/tmp/.rozpanel");
    check(stat(b, &st) == 0 && (st.st_mode & 07777) == 01777 && !st.st_uid, "services: other users' programs can still put items in the top bar");
    if ((c = fork()) == 0) { execv(rmv[0], rmv); _exit(1); }
    waitpid(c, NULL, 0);
}

/* ---------- ধাপ ৪২ধ: অনুমতির জানালা ----------
 * নকল জানালা: rozauthd --test A42/rozconsent চালায় (= এই systest); A42/desk-এর প্রথম অক্ষর বলে কী উত্তর দিতে হবে */
static int fake_consent(int argc, char **argv)
{
    char how = 0, ok = 0;
    int fd = open(A42 "/desk", O_RDONLY), i;
    if (fd < 0 || read(fd, &how, 1) != 1) return 1;
    close(fd);
    if ((fd = open(A42 "/asked", O_WRONLY | O_CREAT | O_TRUNC, 0644)) >= 0) {
        for (i = 1; i < argc; i++) dprintf(fd, "[%s]", argv[i]);
        close(fd);
    }
    if (how == 'y') printf("Y\n");
    else if (how == 'n') printf("N\n");
    else if (how == 'w') { sleep(2); printf("N\n"); }
    else if (how == 'p') {                       /* আগে ভুল, তারপর ঠিক */
        printf("Pwrong\n");
        fflush(stdout);
        if (read(0, &ok, 1) != 1 || ok != '0') return 2;
        printf("Pboss pw\n");
        fflush(stdout);
        if (read(0, &ok, 1) != 1 || ok != '1') return 3;
    }
    fflush(stdout);
    return 0;                                    /* 'x': কিছু না বলে বন্ধ */
}

static int ask42(char how, char *const argv[], char *out, size_t size)
{
    const char *s[RA_NSTR] = { 0 };
    int o[2], io[3], r, st = -1, fd = open(A42 "/desk", O_WRONLY | O_TRUNC);
    size_t n = 0;
    ssize_t k;
    if (fd < 0 || write(fd, &how, 1) != 1 || pipe(o) < 0) return -EIO;
    close(fd);
    io[0] = open("/dev/null", O_RDWR); io[1] = io[2] = o[1];
    r = ra_run_fl(A42S, RA_RUN, RA_F_DIALOG, s, argv, io, &st);
    close(o[1]); close(io[0]);
    while (n + 1 < size && (k = read(o[0], out + n, size - 1 - n)) > 0) n += (size_t)k;
    out[n] = 0;
    close(o[0]);
    return r < 0 ? r : st;
}

/* ধাপ ৪২ধ-২: পর্দার মালিক চলতে থাকলে আরেক প্রোগ্রাম ম্যাপ করে শেষ হলেও পর্দা টেক্সটে যায় না (PC-তে systest ডেস্কটপ ভেঙেছিল) */
static void test_phase42s_owner(void)
{
    int fd = open("/dev/fb0", O_RDWR), before = KD_TEXT, now = KD_TEXT, a[2], b[2], ok;
    pid_t c, d;
    char ch;
    if (fd < 0) return;
    ioctl(fd, KDGETMODE, &before);
    if (pipe(a) < 0 || pipe(b) < 0) { check(0, "screen owner: pipe"); close(fd); return; }
    if ((c = fork()) == 0) {                     /* ডেস্কটপ না চললে এ-ই মালিক */
        if (mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) == MAP_FAILED || write(a[1], "r", 1) != 1) _exit(1);
        close(b[1]);
        _exit(read(b[0], &ch, 1) == 1 ? 0 : 1);
    }
    close(a[1]);
    ok = read(a[0], &ch, 1) == 1;
    if ((d = fork()) == 0) _exit(mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) == MAP_FAILED);
    ok = child_ok(d) && ok && ioctl(fd, KDGETMODE, &now) == 0 && now == KD_GRAPHICS;
    if (write(b[1], "g", 1) != 1) ok = 0;
    ok = child_ok(c) && ok && ioctl(fd, KDGETMODE, &now) == 0 && now == before;
    check(ok, "screen owner: another program that maps the screen and ends does not close the desktop");
    close(a[0]); close(b[0]); close(b[1]); close(fd);
}

/* ধাপ ৪২y: পর্দা লক — বাবা ধরে (SECURE 2), সন্তান ধার নেয় (3); সন্তান মরলে লক থাকে, খোলে শুধু বাবা */
static void lock_test(int fd, volatile uint32_t *m)
{
    char msg[8], ch;
    int a[2], b[2], n = 0, ok;
    pid_t l, g;
    if (pipe(a) < 0 || pipe(b) < 0) { check(0, "screen lock: pipe"); return; }
    ok = ioctl(fd, FBIO_ROZ_SECURE, 3) < 0 && errno == EINVAL;       /* লক নেই, ধার নেওয়ার কিছু নেই */
    if ((l = fork()) == 0) {
        close(a[0]); close(b[1]);
        STEP(ioctl(fd, FBIO_ROZ_SECURE, 2) == 0);
        if ((g = fork()) == 0) {
            volatile uint32_t *h;
            STEP(ioctl(fd, FBIO_ROZ_SECURE, 3) == 0);
            h = (volatile uint32_t *)mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            STEP(h != MAP_FAILED);
            h[0] = 0x778899;
            STEP(ioctl(fd, FBIO_ROZ_SECURE, 0) < 0 && errno == EPERM);      /* লক পর্দা নিজে খুলতে পারে না */
            kill(getpid(), SIGKILL);
            _exit(99);
        }
        STEP(waitpid(g, &n, 0) == g && WIFSIGNALED(n));
        STEP(write(a[1], "1", 1) == 1 && read(b[0], &ch, 1) == 1);          /* লক পর্দা মরেছে: বাইরে থেকে দেখা */
        if ((g = fork()) == 0) _exit(ioctl(fd, FBIO_ROZ_SECURE, 3) == 0 ? 0 : 1);
        STEP(waitpid(g, &n, 0) == g && n == 0);                             /* আবার আনা যায় */
        STEP(ioctl(fd, FBIO_ROZ_SECURE, 0) == 0);
        STEP(write(a[1], "2", 1) == 1 && read(b[0], &ch, 1) == 1);
        STEP(ioctl(fd, FBIO_ROZ_SECURE, 2) == 0);
        _exit(0);                                                           /* মালিক নিজে শেষ: পর্দা আটকে থাকে না */
    }
    close(a[1]); close(b[0]);
    ok = read(a[0], &ch, 1) == 1 && ok;
    m[0] = 0x445566;
    ok = ok && ioctl(fd, FBIO_ROZ_SECURE, 1) < 0 && errno == EBUSY && ioctl(fd, FBIO_ROZ_SECURE, 2) < 0 && ioctl(fd, FBIO_ROZ_SECURE, 3) < 0 &&
         ioctl(fd, FBIO_ROZ_SECURE, 0) < 0 && pread(fd, msg, 4, 0) == 4 && *(uint32_t *)(void *)msg == 0x445566;
    if (write(b[1], "g", 1) != 1) ok = 0;
    check(ok, "screen lock: when the lock page is killed the screen stays locked");
    ok = read(a[0], &ch, 1) == 1 && ch == '2' && ioctl(fd, FBIO_ROZ_SECURE, 1) == 0 && ioctl(fd, FBIO_ROZ_SECURE, 0) == 0;
    if (write(b[1], "g", 1) != 1) ok = 0;
    if (waitpid(l, &n, 0) != l || !WIFEXITED(n) || WEXITSTATUS(n)) { ok = 0; printf("  (the lock child stopped at step %d)\n", WEXITSTATUS(n)); }
    ok = ok && ioctl(fd, FBIO_ROZ_SECURE, 1) == 0 && ioctl(fd, FBIO_ROZ_SECURE, 0) == 0;
    check(ok, "screen lock: only the one who locked it can unlock it, and nothing stays stuck afterwards");
    close(a[0]); close(b[1]);
}

/* ধাপ ৪২aw: display স্তর — ড্রাইভার থাকলে (virtio-gpu) মোড বদল, flip; না থাকলে পরিষ্কার "নেই" */
static void test_phase42aw_display(void)
{
    struct rozos_fb_info a, b;
    struct rozos_fb_modes m;
    unsigned i, other = 99, listed = 0;
    int fd = open("/dev/fb0", O_RDWR), ok;
    if (fd < 0 || ioctl(fd, FBIO_ROZ_GETINFO, &a) < 0) { printf("  skip  display: no framebuffer\n"); if (fd >= 0) close(fd); return; }
    ok = ioctl(fd, FBIO_ROZ_MODES, &m) == 0 && m.count >= 1 && m.count <= ROZ_FB_MAX_MODES && m.driver[0];
    for (i = 0; ok && i < m.count; i++) {
        if (m.mode[i].width == a.width && m.mode[i].height == a.height) listed = 1;
        else if (other == 99) other = i;
    }
    check(ok && listed, "display: the size in use is in the list");
    check(ioctl(fd, FBIO_ROZ_FLUSH, ROZ_FB_RECT(0, 0, 16, 16)) == 0 && ioctl(fd, FBIO_ROZ_FLUSH, ROZ_FB_RECT(65535, 65535, 65535, 65535)) == 0 &&
          ioctl(fd, FBIO_ROZ_FLUSH, 0) == 0, "display: flush takes any rectangle");
    check(ioctl(fd, FBIO_ROZ_FLIP, 2) < 0 && errno == EINVAL && ioctl(fd, FBIO_ROZ_MODES, (void *)8) < 0 && errno == EFAULT, "display: bad arguments are refused");
    if (!(a.reserved[2] & ROZ_FB_CAN_SETMODE)) {
        check(ioctl(fd, FBIO_ROZ_SETMODE, ROZ_FB_SIZE(a.width, a.height)) < 0 && errno == EOPNOTSUPP && a.reserved[0] == 1 &&
              ioctl(fd, FBIO_ROZ_FLIP, 0) == 0 && ioctl(fd, FBIO_ROZ_FLIP, 1) < 0, "display: the boot framebuffer has one size and one buffer");
        close(fd);
        return;
    }
    check(ioctl(fd, FBIO_ROZ_SETMODE, ROZ_FB_SIZE(801, 601)) < 0 && errno == EINVAL, "display: a size that is not in the list is refused");
    ok = other != 99 && ioctl(fd, FBIO_ROZ_SETMODE, ROZ_FB_SIZE(m.mode[other].width, m.mode[other].height)) == 0 &&
         ioctl(fd, FBIO_ROZ_GETINFO, &b) == 0 && b.width == m.mode[other].width && b.height == m.mode[other].height && b.size == (uint64_t)b.pitch * b.height;
    if (ok && b.reserved[0] > 1) {
        ok = b.reserved[1] >= b.size && ioctl(fd, FBIO_ROZ_FLIP, 1) == 0 && ioctl(fd, FBIO_ROZ_GETINFO, &b) == 0 && b.reserved[3] == 1 &&
             ioctl(fd, FBIO_ROZ_FLIP, 0) == 0 && ioctl(fd, FBIO_ROZ_GETINFO, &b) == 0 && b.reserved[3] == 0;
    }
    ok = ioctl(fd, FBIO_ROZ_SETMODE, ROZ_FB_SIZE(a.width, a.height)) == 0 && ok;      /* যা-ই হোক আগের মাপে ফেরা */
    check(ok && ioctl(fd, FBIO_ROZ_GETINFO, &b) == 0 && b.width == a.width && b.height == a.height, "display: change the size, flip between two buffers, and back");
    close(fd);
}

static void test_phase42s_screen(void)           /* কার্নেল: জানালার পর্দা বাকিদের থেকে আলাদা */
{
    struct rozos_fb_info fi;
    volatile uint32_t *m, *h;
    uint32_t old[2];
    char msg[160], ch;
    int fd = open("/dev/fb0", O_RDWR), mode = KD_TEXT, a[2], b[2], ok, n = 0;
    pid_t c;
    if (fd < 0 || ioctl(fd, FBIO_ROZ_GETINFO, &fi) < 0) { printf("  skip  permission window: no framebuffer\n"); if (fd >= 0) close(fd); return; }
    ioctl(fd, KDGETMODE, &mode);
    if (mode == KD_TEXT) check(ioctl(fd, FBIO_ROZ_SECURE, 1) < 0 && errno == EINVAL, "permission window: not on the text screen");
    if (mode == KD_TEXT) ioctl(fd, KDSETMODE, KD_GRAPHICS);
    m = (volatile uint32_t *)mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED || pipe(a) < 0 || pipe(b) < 0) { check(0, "permission window: framebuffer map"); close(fd); return; }
    old[0] = m[0]; old[1] = m[1];
    if ((c = fork()) == 0) {
        be_user(1000, 1000, 0, NULL);
        STEP(ioctl(fd, FBIO_ROZ_SECURE, 1) < 0 && errno == EPERM);
        STEP(rozos_proc_exe(getppid(), msg, sizeof(msg)) < 0);
        _exit(0);
    }
    ok = child_ok(c) && rozos_proc_exe(getpid(), msg, sizeof(msg)) == getppid() && strstr(msg, "systest");
    check(ok, "permission window: only root can take the screen and ask the kernel which program a process is");
    m[0] = 0x112233; m[1] = 0x112233;
    if ((c = fork()) == 0) {                     /* জানালা: ধরে, দেখে, না ছেড়েই মরে */
        STEP(ioctl(fd, FBIO_ROZ_SECURE, 1) == 0);
        h = (volatile uint32_t *)mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        STEP(h != MAP_FAILED);
        h[0] = 0x778899;
        STEP(write(a[1], "r", 1) == 1 && read(b[0], &ch, 1) == 1);
        STEP(h[0] == 0x778899);                  /* বাকিরা এঁকেছে, আসল পর্দা একই */
        STEP(pread(fd, msg, 4, 0) == 4 && *(uint32_t *)(void *)msg == 0x445566);     /* তাদের আঁকা লুকানো কপিতে */
        kill(getpid(), SIGKILL);
        _exit(99);
    }
    close(a[1]);
    ok = read(a[0], &ch, 1) == 1;
    if (ok) {
        ok = m[0] != 0x778899;                   /* জানালার ছবি দেখা যায় না */
        m[0] = 0x445566;
        ok = ok && m[0] == 0x445566 && ioctl(fd, FBIO_ROZ_SECURE, 1) < 0 && errno == EBUSY && ioctl(fd, FBIO_ROZ_SECURE, 0) < 0;
    }
    if (write(b[1], "g", 1) != 1) ok = 0;
    if (waitpid(c, &n, 0) != c || !WIFSIGNALED(n)) ok = 0;
    if (!WIFSIGNALED(n)) printf("  (the window child stopped at step %d)\n", WEXITSTATUS(n));
    check(ok, "permission window: other programs neither see nor change it, they draw into a hidden copy");
    m[1] = 0xABCDEF;
    ok = pread(fd, msg, 8, 0) == 8 && ((uint32_t *)(void *)msg)[1] == 0xABCDEF && ioctl(fd, FBIO_ROZ_SECURE, 1) == 0 && ioctl(fd, FBIO_ROZ_SECURE, 0) == 0;
    check(ok, "permission window: when it is killed the screen comes back by itself, and it can open again");
    lock_test(fd, m);                            /* ধাপ ৪২y */
    m[0] = old[0]; m[1] = old[1];
    munmap((void *)(uintptr_t)m, 4096);
    if (mode == KD_TEXT) ioctl(fd, KDSETMODE, KD_TEXT);
    close(a[0]); close(b[0]); close(b[1]); close(fd);
}

static void test_phase42s(void)
{
    char msg[160], out[1024];
    char *rmv[] = { "/bin/rm", "-r", A42, NULL }, *id[] = { "id", "-u", NULL }, *envp[] = { "env", NULL }, *none[] = { "no-such-program", NULL };
    struct stat st, s2;
    int ok, fd, n = 0;
    pid_t d, c, k;

    test_phase42s_owner();
    test_phase42s_screen();
    test_phase42aw_display();
    mkdir(A42, 0755);
    chmod(A42, 0755);
    d = a42_start();
    ok = symlink("/bin/systest", A42 "/rozconsent") == 0 && a42(RA_ADD, 0, NULL, NULL, "bimal", "", "boss pw") == 0 &&
         a42(RA_ADD, RA_F_ADMIN, NULL, NULL, "asha", "pw", NULL) == 0 && stat(A42 "/home/bimal", &st) == 0 && stat(A42 "/home/asha", &s2) == 0;
    if (ok && (c = fork()) == 0) {               /* ডেস্কটপ নেই */
        const char *s[RA_NSTR] = { 0 };
        int io[3] = { 0, 1, 2 }, w;
        be_user(st.st_uid, st.st_gid, 0, NULL);
        _exit(ra_run_fl(A42S, RA_RUN, RA_F_DIALOG, s, id, io, &w) == RA_ENODESK ? 0 : 1);
    }
    check(ok && child_ok(c), "asking: without a desktop of one's own there is no window and no power");
    fd = open(A42 "/desk", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) close(fd);
    chmod(A42 "/desk", 0666);
    if ((c = fork()) == 0) {                     /* bimal (Standard) */
        be_user(st.st_uid, st.st_gid, 0, NULL);
        STEP(ask42('p', id, out, sizeof(out)) == 0 && !strcmp(out, "0\n"));
        STEP(file_has(A42 "/asked", "[--ask][admin][bimal][/bin/systest][/bin/id][id][-u]", "[bimal]"));
        STEP(ask42('p', envp, out, sizeof(out)) == 0 && strstr(out, "ROZ_STANDARD=1") && strstr(out, "ROZ_RAISED_FOR=") && !strstr(out, "LD_"));
        STEP(ask42('p', none, out, sizeof(out)) == -ENOENT);
        STEP(ask42('y', id, out, sizeof(out)) == RA_ENO && !out[0]);     /* শুধু Yes যথেষ্ট নয় */
        STEP(ask42('x', id, out, sizeof(out)) == -EIO && !out[0]);       /* জানালা ক্র্যাশ */
        STEP(ask42('n', id, out, sizeof(out)) == RA_ENO && ask42('n', id, out, sizeof(out)) == RA_ENO);
        STEP(ask42('p', id, out, sizeof(out)) == RA_EMUTED && !out[0]);  /* তিনবার No-র পরে জানালাই আসে না */
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), "asking: a Standard user needs the admin password; No, a crash or Yes alone gives nothing; three No = quiet");
    check(ok, msg);
    n = 0;
    if ((c = fork()) == 0) {                     /* asha (Administrator) */
        be_user(s2.st_uid, s2.st_gid, 0, NULL);
        STEP(ask42('y', id, out, sizeof(out)) == 0 && !strcmp(out, "0\n"));
        STEP(file_has(A42 "/asked", "[--ask][-][asha][/bin/systest]", "[id]"));
        STEP(ask42('y', envp, out, sizeof(out)) == 0 && !strstr(out, "ROZ_STANDARD"));
        STEP(ask42('n', id, out, sizeof(out)) == RA_ENO && !out[0]);
        if ((k = fork()) == 0) _exit(ask42('w', id, out, sizeof(out)) == RA_ENO ? 0 : 1);
        usleep(1000000);
        STEP(ask42('w', id, out, sizeof(out)) == RA_EASKING);            /* একসাথে একটাই জানালা */
        STEP(child_ok(k));
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), "asking: an Administrator answers Yes or No, one window at a time");
    check(ok, msg);
    check(file_has(A42 "/var/log/auth.log", "dialog", "wrong password") && file_has(A42 "/var/log/auth.log", "refused (too many No)", "/bin/systest asks: id"),
          "asking: every question and answer is in auth.log");
    kill(d, SIGTERM);
    waitpid(d, NULL, 0);
    if ((c = fork()) == 0) {                     /* জানালার প্রোগ্রাম নিজে কোনো ইউজার চালাতে পারে না */
        char *w[] = { "rozconsent", "--test", NULL };
        be_user(1000, 1000, 0, NULL);
        fd = open("/dev/null", O_RDWR);
        dup2(fd, 1); dup2(fd, 2);
        execv("/bin/rozconsent", w);
        _exit(0);
    }
    check(waitpid(c, &n, 0) == c && WIFEXITED(n) && WEXITSTATUS(n) && WEXITSTATUS(n) != 127 &&
          file_has("/usr/share/autostart/fwaskd.app", "service: fwask --users", "name:"), "asking: the window belongs to root, firewall questions run as a service");
    if ((c = fork()) == 0) { execv(rmv[0], rmv); _exit(1); }
    waitpid(c, NULL, 0);
}

/* ---------- ধাপ ৪২প: লগইন পর্দা চালু-বন্ধ (নকল জায়গায়; নিজের অ্যাকাউন্ট আর /etc-তে হাত পড়ে না) ---------- */
static void test_phase42u(void)
{
    char msg[160], *rmv[] = { "/bin/rm", "-r", A42, NULL }, *desk[] = { "desktop", NULL }, *lg[] = { "rozlogin", NULL };
    struct stat st;
    int ok, fd, n = 0, st2 = 0;
    pid_t d, c;
    mkdir(A42, 0755);
    chmod(A42, 0755);
    d = a42_start();
    ok = a42(RA_SCREEN, RA_F_ADMIN, NULL, NULL, NULL, NULL, NULL) == RA_ENOACCT && !file_has(A42 "/etc/rozos.conf", "login=on", "login=on");
    check(ok, "login screen: it cannot be turned on without an account");
    ok = a42(RA_ADD, 0, NULL, NULL, "bimal", "", "boss pw") == 0 && a42(RA_ADD, RA_F_ADMIN, NULL, NULL, "asha", "pw", NULL) == 0 &&
         stat(A42 "/home/bimal", &st) == 0;
    if ((c = fork()) == 0) {
        be_user(st.st_uid, st.st_gid, 0, NULL);
        STEP(a42(RA_SCREEN, RA_F_ADMIN, NULL, NULL, NULL, NULL, NULL) == RA_EDENIED);
        STEP(a42(RA_SCREEN, RA_F_ADMIN, "bimal", "", NULL, NULL, NULL) == RA_EDENIED);
        STEP(a42(RA_SCREEN, RA_F_ADMIN, "admin", "boss pw", NULL, NULL, NULL) == 0);
        STEP(a42(RA_SCREEN, 0, NULL, NULL, NULL, NULL, NULL) == RA_EDENIED);     /* বন্ধ করাও Administrator-এর */
        _exit(0);
    }
    n = 0;
    ok = result(c, msg, sizeof(msg), "login screen: on and off only with the admin password") && ok;
    check(ok && file_has(A42 "/etc/rozos.conf", "login=on", "login=on"), msg);
    ok = a42_run(RA_TASK, NULL, NULL, NULL, NULL, desk, NULL, msg, sizeof(msg)) == 0;
    if ((fd = open(A42 "/desk", O_WRONLY | O_CREAT | O_TRUNC, 0666)) >= 0) close(fd);
    ok = ok && a42_run(RA_TASK, NULL, NULL, NULL, NULL, desk, NULL, msg, sizeof(msg)) != 0;
    ok = ok && a42(RA_AUTO, 0, NULL, NULL, "nobody-here", NULL, NULL) == RA_ENOUSER && a42(RA_AUTO, 0, NULL, NULL, "bimal", NULL, NULL) == 0 &&
         file_has(A42 "/etc/rozos.conf", "autologin=bimal", "login=on");
    check(ok, "login screen: `desktop` in text mode asks init, but not when a desktop is running");
    ok = a42(RA_DEL, 0, NULL, NULL, "bimal", NULL, NULL) == 0 && file_has(A42 "/etc/rozos.conf", "login=on", "login=on") &&
         !file_has(A42 "/etc/rozos.conf", "autologin=bimal", "autologin=bimal") &&
         a42(RA_DEL, 0, NULL, NULL, "asha", NULL, NULL) == 0 && file_has(A42 "/etc/rozos.conf", "login=off", "login=off");
    check(ok, "login screen: deleting the last account turns it off");
    kill(d, SIGTERM);
    waitpid(d, NULL, 0);
    if ((c = fork()) == 0) {                     /* init ছাড়া কেউ চালাতে পারে না: root-ও না, ইউজারও না */
        be_user(1000, 1000, 0, NULL);
        fd = open("/dev/null", O_RDWR);
        dup2(fd, 1); dup2(fd, 2);
        execv("/bin/rozlogin", lg);
        _exit(127);
    }
    ok = waitpid(c, &n, 0) == c && WIFEXITED(n) && WEXITSTATUS(n) == 1;
    if ((c = fork()) == 0) {
        fd = open("/dev/null", O_RDWR);
        dup2(fd, 1); dup2(fd, 2);
        execv("/bin/rozlogin", lg);
        _exit(127);
    }
    ok = waitpid(c, &st2, 0) == c && WIFEXITED(st2) && WEXITSTATUS(st2) == 2 && ok;
    check(ok, "login screen: only init can start it");
    if ((c = fork()) == 0) { execv(rmv[0], rmv); _exit(1); }
    waitpid(c, NULL, 0);
}

/* ---------- ধাপ ৪২ai: ইনস্টলের সময় প্রথম অ্যাকাউন্ট (rozauthd --setup), নকল "নতুন ডিস্ক"-এ ---------- */
#define N42 "/home/.st42ai"
static int n42_has(const char *f, const char *want)            /* N42/f-এ want আছে কিনা */
{
    char p[200], b[2048];
    int fd;
    ssize_t k;
    snprintf(p, sizeof(p), "%s%s", N42, f);
    if ((fd = open(p, O_RDONLY)) < 0) return 0;
    k = read(fd, b, sizeof(b) - 1);
    close(fd);
    b[k > 0 ? k : 0] = 0;
    return strstr(b, want) != NULL;
}
static void n42_put(const char *p, const char *t) { FILE *f = fopen(p, "w"); if (f) { fputs(t, f); fclose(f); } }
static void test_phase42ai(void)
{
    char e[200], *rmv[] = { "/bin/rm", "-r", N42, NULL };
    struct stat st;
    int ok, i;
    pid_t c;
    ok = rs_run("-", "karim\nKarim Ali\n\nboss\nstandard\nauto\n", e, sizeof(e)) == 0 &&
         rs_run("-", "karim\n\nkpw\n\nadministrator\nask\n", e, sizeof(e)) == 0 &&
         rs_run("-", "karim\n\nkpw\n\nstandard\nauto\n", e, sizeof(e)) < 0 && !strcmp(e, ra_strerror(RA_ENEEDADMIN)) &&
         rs_run("-", "karim\n\n\n\nadministrator\nauto\n", e, sizeof(e)) < 0 && !strcmp(e, ra_strerror(RA_EADMINPW)) &&
         rs_run("-", "root\n\nkpw\nboss\nstandard\nauto\n", e, sizeof(e)) < 0 && !strcmp(e, ra_strerror(RA_ENAME)) &&
         rs_run("-", "karim\n\nkpw\nboss\n", e, sizeof(e)) < 0 && !rs_version_ok("0.42.20-phase42u") && rs_version_ok("0.42.21-phase42v") && !rs_version_ok("unknown");
    check(ok, "installer account: what is wrong is said before the disk is erased");
    for (i = 0; i < 2; i++) {                    /* 0 = Standard + auto, 1 = Administrator + ask */
        mkdir(N42, 0755);
        mkdir(N42 "/etc", 0755);
        mkdir(N42 "/home", 0755);
        n42_put(N42 "/etc/passwd", "root:x:0:0:root:/home:/bin/rozsh\n");
        n42_put(N42 "/etc/group", "root:x:0:root\n");
        n42_put(N42 "/etc/rozos.conf", "theme=dark\nlogin=off\n");
        ok = rs_run(N42, i ? "asha\n\napw\n\nadministrator\nask\n" : "karim\nKarim Ali\n\nboss\nstandard\nauto\n", e, sizeof(e)) == 0;
        if (!i) ok = ok && n42_has("/etc/passwd", "karim:x:1000:1000:Karim Ali:/home/karim:") && n42_has("/etc/rozos.conf", "autologin=karim\n") &&
                     n42_has("/etc/shadow", "root:$pbkdf2") && !n42_has("/etc/group", "admin:x:27:karim") && n42_has("/var/lib/rozmove/ask", "karim\n") &&
                     stat(N42 "/home/karim", &st) == 0 && st.st_uid == 1000 && (st.st_mode & 0777) == 0700;
        else ok = ok && n42_has("/etc/passwd", "asha:x:1000:1000::/home/asha:") && !n42_has("/etc/rozos.conf", "autologin=asha") &&
                     n42_has("/etc/group", "admin:x:27:asha") && n42_has("/etc/shadow", "asha:$pbkdf2") && !n42_has("/etc/shadow", "root:$pbkdf2");
        ok = ok && n42_has("/etc/rozos.conf", "login=on\n") && n42_has("/etc/rozos.conf", "theme=dark\n") && n42_has("/var/lib/rozmove/asked", "1") &&
             stat(N42 "/etc/shadow", &st) == 0 && st.st_uid == 0 && (st.st_mode & 0777) == 0600 && stat(N42 "/home/Desktop", &st) == 0;
        check(ok, i ? "installer account: Administrator on a new disk, the login screen asks" : "installer account: Standard on a new disk with its own admin password, signs in by itself");
        if ((c = fork()) == 0) { execv(rmv[0], rmv); _exit(127); }
        waitpid(c, NULL, 0);
    }
}

/* ---------- ধাপ ৪২ak: ISO-র "live" ইউজার (rozauthd --live), একই নকল জায়গায় ---------- */
static int n42_live(void)                        /* init যেমন চালায়; exit code */
{
    char *a[] = { "/bin/rozauthd", "--live", N42, NULL };
    int s = -1;
    pid_t c = fork();
    if (c == 0) { execv(a[0], a); _exit(127); }
    return waitpid(c, &s, 0) == c && WIFEXITED(s) ? WEXITSTATUS(s) : -1;
}
static void test_phase42ak(void)
{
    char e[200], *rmv[] = { "/bin/rm", "-r", N42, NULL };
    struct stat st;
    int ok, i;
    pid_t c;
    mkdir(N42, 0755);
    mkdir(N42 "/etc", 0755);
    mkdir(N42 "/home", 0755);
    n42_put(N42 "/etc/passwd", "root:x:0:0:root:/home:/bin/rozsh\n");
    n42_put(N42 "/etc/group", "root:x:0:root\n");
    n42_put(N42 "/etc/rozos.conf", "theme=dark\n");
    n42_put(N42 "/etc/rozos-live", "new\n");
    for (ok = 1, i = 0; i < 2; i++)              /* দ্বিতীয়বার: প্রথমটা মাঝপথে থামলে init আবার চালায় */
        ok = ok && n42_live() == 0 && n42_has("/etc/rozos-live", "ready\n") && n42_has("/etc/passwd", "live:x:1000:1000:rozOS live:/home/live:") &&
             n42_has("/etc/group", "admin:x:27:live") && !n42_has("/etc/shadow", "$pbkdf2") && n42_has("/etc/rozos.conf", "autologin=live\n") &&
             n42_has("/etc/rozos.conf", "login=on\n") && n42_has("/etc/rozos.conf", "theme=dark\n") && n42_has("/var/lib/rozmove/ask", "live\n") &&
             stat(N42 "/home/live", &st) == 0 && st.st_uid == 1000 && (st.st_mode & 0777) == 0700;
    check(ok, "live ISO: the user live, an Administrator without a password who signs in by itself");
    ok = rs_run("-", "live\n\nkpw\n\nadministrator\nauto\n", e, sizeof(e)) < 0 && !strcmp(e, ra_strerror(RA_ENAME));
    check(ok, "live ISO: no other account can be called live");
    if ((c = fork()) == 0) { execv(rmv[0], rmv); _exit(127); }
    waitpid(c, NULL, 0);
}

/* ---------- ধাপ ৪২al: নামানো AI মডেল নিজের ফোল্ডারে (rozhome.h, rozai) ---------- */
static void test_phase42al(void)
{
#define L42 "/tmp/.st42al"
    char *rmv[] = { "/bin/rm", "-r", L42, NULL };
    int s = -1;
    pid_t c;
    mkdir(L42, 0755);
    if (chown(L42, 4242, 4242) < 0) { }
    if ((c = fork()) == 0) {                     /* সাধারণ ইউজার 4242, নিজের home */
        char *use[] = { "/bin/rozai", "use", "st42", NULL }, *del[] = { "/bin/rozai", "rm", "st42.gguf", NULL };
        char p[700], b[600], want[700];
        int i, fd, n, st;
        if (setgid(4242) < 0 || setuid(4242) < 0 || setenv("HOME", L42, 1) < 0) _exit(1);
        if (roz_models_find("rozai", "st42.gguf", p, sizeof(p)) || strncmp(p, L42 "/.local/", sizeof(L42 "/.local/") - 1)) _exit(2);   /* নেই: নামবে নিজের ফোল্ডারে */
        if (strcmp(roz_models_put("rozai"), L42 "/.local/share/rozai/models") || (fd = open(p, O_WRONLY | O_CREAT, 0644)) < 0) _exit(3);
        if (write(fd, "x", 1) != 1) _exit(4);
        close(fd);
        if (!roz_models_find("rozai", "st42.gguf", p, sizeof(p))) _exit(5);
        snprintf(want, sizeof(want), "model=%s\n", p);
        for (i = 0; i < 2; i++) {                /* use: conf-এ পুরো পথ; rm: ফাইল আর পথ দুটোই যায় */
            if (fork() == 0) { fd = open("/dev/null", O_WRONLY); dup2(fd, 1); execv("/bin/rozai", i ? del : use); _exit(127); }
            if (wait(&st) < 0 || !WIFEXITED(st) || WEXITSTATUS(st)) _exit(10 + i);
            if ((fd = open(L42 "/.config/rozai.conf", O_RDONLY)) < 0) _exit(12 + i);
            n = (int)read(fd, b, sizeof(b) - 1);
            close(fd);
            b[n > 0 ? n : 0] = 0;
            if (strcmp(b, i ? "model=\n" : want)) _exit(14 + i);
        }
        _exit(access(p, F_OK) == 0 ? 16 : 0);
    }
    waitpid(c, &s, 0);
    check(WIFEXITED(s) && WEXITSTATUS(s) == 0 && !roz_models_dir("rozai", 0) && !strcmp(roz_models_dir("rozai", 1), "/var/lib/rozai/models"),
          "AI models: a user's download goes to their own folder and is used from there");
    if (WIFEXITED(s) && WEXITSTATUS(s)) printf("  (step %d)\n", WEXITSTATUS(s));
    if ((c = fork()) == 0) { execv(rmv[0], rmv); _exit(127); }
    waitpid(c, NULL, 0);
}

/* ---------- ধাপ ৪২ফ: পুরোনো ফাইল অ্যাকাউন্টে আনা (rozmove), নকল জায়গায়; প্রতিটা বদলের পরে "বিদ্যুৎ যায়" ---------- */
#define M42 "/home/.st42v"
static void m42_file(const char *p, const char *t)
{
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { if (write(fd, t, strlen(t)) < 0) { } close(fd); }
}
static int m42_is(const char *p, const char *t, unsigned u)      /* লেখা আর মালিক দুটোই */
{
    char b[64];
    struct stat st;
    int fd = open(p, O_RDONLY);
    ssize_t n = fd >= 0 ? read(fd, b, sizeof(b) - 1) : -1;
    if (fd >= 0) close(fd);
    b[n > 0 ? n : 0] = 0;
    return n >= 0 && !strcmp(b, t) && lstat(p, &st) == 0 && st.st_uid == u;
}
static int m42_link(const char *p, const char *t)
{
    char b[200];
    ssize_t n = readlink(p, b, sizeof(b) - 1);
    b[n > 0 ? n : 0] = 0;
    return !strcmp(b, t);
}
static int m42_run(const char *stop)             /* কত বার চালাতে হলো; ব্যর্থ হলে 0 */
{
    int i, st, fd;
    pid_t c;
    for (i = 1; i < 300; i++) {
        if ((c = fork()) == 0) {
            fd = open("/dev/null", O_RDWR);
            dup2(fd, 1);
            execl("/bin/rozmove", "rozmove", "--test", M42, "bimal", "1000", stop, (char *)NULL);
            _exit(127);
        }
        if (waitpid(c, &st, 0) != c || !WIFEXITED(st)) return 0;
        if (WEXITSTATUS(st) == 0) return i;
        if (WEXITSTATUS(st) != 9) return 0;
    }
    return 0;
}
static int m42_immutable(const char *p, int on)  /* on < 0: শুধু দেখা; ফল = এখন মোছা-রোধী কিনা */
{
    int fd = open(p, O_RDONLY), fl = 0;
    if (fd < 0) return -1;
    if (ioctl(fd, FS_IOC_GETFLAGS, &fl) < 0) fl = -1;
    else if (on >= 0) { fl = on ? fl | FS_IMMUTABLE_FL : fl & ~FS_IMMUTABLE_FL; if (ioctl(fd, FS_IOC_SETFLAGS, &fl) < 0) fl = -1; }
    close(fd);
    return fl < 0 ? -1 : (fl & FS_IMMUTABLE_FL) != 0;
}

static void test_phase42v(void)
{
#define MH M42 "/home/"
#define MB MH "bimal/"
    static const char *const dirs[] = { M42, M42 "/state", MH, MH "Desktop", MH "Desktop/sub", MH "Documents", MH "Public", MH "bin", MH "bimal", MB "Desktop", MB "Documents", MH "other", NULL };
    char msg[160], *rmv[] = { "/bin/rm", "-r", M42, NULL }, *rs[] = { "rozsetup", NULL };
    struct stat st;
    pid_t c;
    int i, n, ok;
    for (i = 0; dirs[i]; i++) mkdir(dirs[i], 0755);
    m42_file(MH "Desktop/a.txt", "old a");
    m42_file(MH "Desktop/sub/b", "old b");
    m42_file(MH ".rozshrc", "old rc");
    m42_file(MH "my notes.txt", "old notes");
    m42_file(MH "Documents/n.txt", "old n");
    m42_file(MH "Documents/h1", "both");
    m42_file(MB "Documents/n.txt", "new n");
    m42_file(MB ".rozshrc", "new rc");
    m42_file(MH "Public/p", "public");
    m42_file(M42 "/system", "system");
    ok = link(MH "Documents/h1", MH "Desktop/h2") == 0 && link(M42 "/system", MH "Documents/sys") == 0 &&
         symlink("../../usr/lib", MH "Desktop/out") == 0 && symlink("../Documents", MH "Desktop/in") == 0 && symlink("../Public", MB "mine") == 0;
    ok = ok && chown(MH "bimal", 1000, 1000) == 0 && chown(MB "Desktop", 1000, 1000) == 0 && chown(MB "Documents", 1000, 1000) == 0 &&
         chown(MB "Documents/n.txt", 1000, 1000) == 0 && chown(MB ".rozshrc", 1000, 1000) == 0 && lchown(MB "mine", 1000, 1000) == 0 && chown(MH "other", 1001, 1001) == 0;
    /* ধাপ ৪২ফ২: লক করা ফোল্ডার (মোছা-রোধী ফাইল): সাধারণ, একই নামের পাশে "(old)", আর /home-এর একদম ওপরে */
    m42_file(MH "Desktop/pic.rozlock", "lock1");
    m42_file(MH "Documents/two.rozlock", "lock2");
    m42_file(MB "Documents/two.rozlock", "mine2");
    m42_file(MH "top.rozlock", "lock3");
    ok = ok && chown(MB "Documents/two.rozlock", 1000, 1000) == 0 && m42_immutable(MH "Desktop/pic.rozlock", 1) == 1 && m42_immutable(MH "Documents/two.rozlock", 1) == 1 &&
         m42_immutable(MH "top.rozlock", 1) == 1;
    n = m42_run("1");
    snprintf(msg, sizeof(msg), "moving /home: finishes when the power goes after every single step (%d starts)", n);
    check(ok && n > 20, msg);
    ok = m42_is(MB "Desktop/a.txt", "old a", 1000) && m42_is(MB "Desktop/sub/b", "old b", 1000) && m42_is(MB "my notes.txt", "old notes", 1000) && stat(MB "bin", &st) == 0 &&
         m42_is(MB "Documents/n.txt", "new n", 1000) && m42_is(MB "Documents/n (old).txt", "old n", 1000) && m42_is(MB ".rozshrc", "new rc", 1000) && m42_is(MB ".rozshrc (old)", "old rc", 1000);
    check(ok, "moving /home: nothing is lost or overwritten, a second file of the same name is kept as (old)");
    ok = m42_link(MH "Desktop", "bimal/Desktop") && m42_link(MH ".rozshrc", "bimal/.rozshrc") && m42_link(MH "my notes.txt", "bimal/my notes.txt") && m42_is(MH "Desktop/a.txt", "old a", 1000) &&
         m42_link(MB "Desktop/out", "/usr/lib") && m42_link(MB "Desktop/in", "../Documents") && m42_link(MB "mine", "../Public");
    check(ok, "moving /home: the old paths still work (links), links inside still point to the same place");
    ok = m42_is(MH "Public/p", "public", 0) && lstat(MH "Public", &st) == 0 && S_ISDIR(st.st_mode) && lstat(MH "other", &st) == 0 && st.st_uid == 1001 && S_ISDIR(st.st_mode) &&
         m42_is(MB "Documents/h1", "both", 1000) && m42_is(M42 "/system", "system", 0);
    check(ok, "moving /home: Public and other accounts stay, a file shared with the system does not change its owner");
    ok = m42_is(MB "Desktop/pic.rozlock", "lock1", 1000) && m42_is(MB "Documents/two (old).rozlock", "lock2", 1000) && m42_is(MB "Documents/two.rozlock", "mine2", 1000) &&
         m42_is(MB "top.rozlock", "lock3", 1000) && m42_immutable(MB "Desktop/pic.rozlock", -1) == 1 && m42_immutable(MB "Documents/two (old).rozlock", -1) == 1 &&
         m42_immutable(MB "top.rozlock", -1) == 1 && m42_immutable(MB "Documents/two.rozlock", -1) == 0 && stat(M42 "/state/locked", &st) < 0;
    check(ok, "moving /home: locked folders move too and still cannot be deleted");
    m42_immutable(MB "Desktop/pic.rozlock", 0);
    m42_immutable(MB "Documents/two (old).rozlock", 0);
    m42_immutable(MB "top.rozlock", 0);
    m42_file(MH "Desktop/later", "later");       /* পরে root ডেস্কটপে বানানো */
    m42_file(MH "top", "top");
    symlink("../Public", MH "Desktop/pub");
    n = m42_run("100000");
    ok = n == 1 && m42_is(MB "Desktop/later", "later", 1000) && m42_is(MB "top", "top", 1000) && m42_link(MH "top", "bimal/top") && m42_link(MB "Desktop/pub", "../Public") &&
         stat(M42 "/state/list", &st) < 0 && m42_is(M42 "/state/owner", "bimal\n", 0);
    check(ok, "moving /home: files that root makes later are given back at the next start");
    if ((c = fork()) == 0) {
        be_user(1000, 1000, 0, NULL);
        i = open("/dev/null", O_RDWR);
        dup2(i, 2);
        execv("/bin/rozsetup", rs);
        _exit(127);
    }
    ok = waitpid(c, &n, 0) == c && WIFEXITED(n) && WEXITSTATUS(n) == 1;
    check(ok, "first setup: needs full access");
    if ((c = fork()) == 0) { execv(rmv[0], rmv); _exit(1); }
    waitpid(c, NULL, 0);
}

/* ---------- ধাপ ৪২w: NASM — rozOS-এর ভেতরেই assembly (help nasm) ---------- */
static int w42_write(const char *p, const char *t)
{
    FILE *f = fopen(p, "w");
    if (!f) return 0;
    fputs(t, f);
    return fclose(f) == 0;
}
static size_t w42_read(const char *p, unsigned char *b, size_t n)
{
    FILE *f = fopen(p, "rb");
    size_t k = f ? fread(b, 1, n, f) : 0;
    if (f) fclose(f);
    return k;
}
static int w42_out(const char *cmd, const char *want)            /* কমান্ডের আউটপুটে want আছে */
{
    char b[256];
    int hit = 0;
    FILE *f = popen(cmd, "r");
    if (!f) return 0;
    while (fgets(b, sizeof(b), f)) if (strstr(b, want)) hit = 1;
    return pclose(f) == 0 && hit;
}
static void test_phase42w(void)
{
    static const unsigned char want[] = { 0x48, 0xb8, 0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 0x0f, 0x05, 0xc3 };
    unsigned char b[600];
    size_t n;
    int ok;
    if (access("/bin/nasm", X_OK) < 0 || access("/bin/ndisasm", X_OK) < 0) {
        check(0, "nasm: /bin/nasm and /bin/ndisasm are installed (./toolchain/get-nasm.sh)");
        return;
    }
    ok = w42_write("/tmp/.st42w.asm", "bits 64\n%define BIG 0x1122334455667788\nmov rax, BIG\nsyscall\nret\n") &&
         system("nasm -f bin /tmp/.st42w.asm -o /tmp/.st42w.bin") == 0;
    n = ok ? w42_read("/tmp/.st42w.bin", b, sizeof(b)) : 0;
    check(n == sizeof(want) && !memcmp(b, want, n), "nasm: 64-bit code with a macro, byte for byte (-f bin)");
    ok = w42_out("ndisasm -b 64 /tmp/.st42w.bin", "syscall");
    check(ok, "ndisasm: reads the machine code back (syscall)");
    ok = w42_write("/tmp/.st42w-boot.asm", "bits 16\norg 0x7c00\njmp $\ntimes 510-($-$$) db 0\ndw 0xaa55\n") &&
         system("nasm -f bin /tmp/.st42w-boot.asm -o /tmp/.st42w-boot.bin") == 0;
    n = ok ? w42_read("/tmp/.st42w-boot.bin", b, sizeof(b)) : 0;
    check(n == 512 && b[0] == 0xeb && b[1] == 0xfe && b[510] == 0x55 && b[511] == 0xaa, "nasm: a boot sector is 512 bytes and ends with 55 AA");
    ok = w42_write("/tmp/.st42w-h.asm", "bits 64\ndefault rel\nsection .data\nm: db \"nasm ok\", 10\nsection .text\nglobal _start\n"
                   "_start:\nmov eax, 1\nmov edi, 1\nlea rsi, [m]\nmov edx, 8\nsyscall\nmov eax, 231\nmov edi, 7\nsyscall\n") &&
         system("nasm -f elf64 /tmp/.st42w-h.asm -o /tmp/.st42w-h.o") == 0 &&
         (access("/bin/tcc", X_OK) < 0 || system("tcc -nostdlib /tmp/.st42w-h.o -o /tmp/.st42w-h") == 0);
    if (ok && access("/bin/tcc", X_OK) == 0) {
        FILE *f = popen("/tmp/.st42w-h", "r");
        char line[64] = "";
        int st;
        if (f && !fgets(line, sizeof(line), f)) line[0] = 0;
        st = f ? pclose(f) : -1;
        ok = !strcmp(line, "nasm ok\n") && WIFEXITED(st) && WEXITSTATUS(st) == 7;
    }
    check(ok, "nasm: an ELF64 object, linked with tcc, runs (write, exit_group)");
    ok = w42_write("/tmp/.st42w-bad.asm", "bits 64\nmov rax, [rbx+rcx*3]\n") &&
         system("nasm -f bin /tmp/.st42w-bad.asm -o /tmp/.st42w-bad.bin 2>/dev/null") != 0;
    check(ok, "nasm: a wrong line gives an error, not a file");
    unlink("/tmp/.st42w.asm"); unlink("/tmp/.st42w.bin"); unlink("/tmp/.st42w-boot.asm"); unlink("/tmp/.st42w-boot.bin");
    unlink("/tmp/.st42w-h.asm"); unlink("/tmp/.st42w-h.o"); unlink("/tmp/.st42w-h"); unlink("/tmp/.st42w-bad.asm"); unlink("/tmp/.st42w-bad.bin");
}

/* ---------- ধাপ ৪২y: xorriso — rozOS-এর ভেতরেই ISO বানানো আর পড়া (help xorriso) ---------- */
static void test_phase42y(void)
{
    unsigned char b[2048];
    char line[64] = "";
    FILE *f;
    int ok, fd;
    if (access("/bin/xorriso", X_OK) < 0) {
        check(0, "xorriso: /bin/xorriso is installed (./toolchain/get-xorriso.sh)");
        return;
    }
    system("rm -rf /tmp/.st42y");
    ok = mkdir("/tmp/.st42y", 0755) == 0 && mkdir("/tmp/.st42y/in", 0755) == 0 && mkdir("/tmp/.st42y/in/sub", 0755) == 0 &&
         w42_write("/tmp/.st42y/in/a.txt", "rozOS iso\n") && w42_write("/tmp/.st42y/in/sub/Long name.txt", "deep file\n") &&
         system("xorriso -as mkisofs -R -J -V ST42Y -o /tmp/.st42y/t.iso /tmp/.st42y/in >/dev/null 2>&1") == 0;
    fd = ok ? open("/tmp/.st42y/t.iso", O_RDONLY) : -1;
    ok = fd >= 0 && lseek(fd, 16 * 2048, SEEK_SET) == 16 * 2048 && read(fd, b, sizeof(b)) == (ssize_t)sizeof(b) &&
         b[0] == 1 && !memcmp(b + 1, "CD001", 5) && !memcmp(b + 40, "ST42Y ", 6);
    if (fd >= 0) close(fd);
    check(ok, "xorriso: -as mkisofs makes an ISO 9660 image with its volume name");
    ok = system("xorriso -osirrox on -indev /tmp/.st42y/t.iso -extract / /tmp/.st42y/out >/dev/null 2>&1") == 0 &&
         (f = fopen("/tmp/.st42y/out/sub/Long name.txt", "r")) != NULL;
    if (ok) { if (!fgets(line, sizeof(line), f)) line[0] = 0; fclose(f); }
    ok = ok && !strcmp(line, "deep file\n") && w42_out("cat /tmp/.st42y/out/a.txt", "rozOS iso");
    check(ok, "xorriso: reads the image back (Rock Ridge names, folders, file contents)");
    ok = mkdir("/tmp/.st42y/cd", 0755) == 0 &&
         w42_write("/tmp/.st42y/b.asm", "bits 16\norg 0x7c00\njmp $\ntimes 510-($-$$) db 0\ndw 0xaa55\n") &&
         (access("/bin/nasm", X_OK) < 0 ? w42_write("/tmp/.st42y/cd/boot.bin", "boot") :
          system("nasm -f bin /tmp/.st42y/b.asm -o /tmp/.st42y/cd/boot.bin") == 0) &&
         system("xorriso -as mkisofs -R -b boot.bin -no-emul-boot -boot-load-size 4 -o /tmp/.st42y/boot.iso /tmp/.st42y/cd >/dev/null 2>&1") == 0;
    fd = ok ? open("/tmp/.st42y/boot.iso", O_RDONLY) : -1;
    ok = fd >= 0 && lseek(fd, 17 * 2048, SEEK_SET) == 17 * 2048 && read(fd, b, sizeof(b)) == (ssize_t)sizeof(b) &&
         b[0] == 0 && !memcmp(b + 1, "CD001", 5) && !memcmp(b + 7, "EL TORITO SPECIFICATION", 23);
    if (fd >= 0) close(fd);
    ok = ok && w42_out("xorriso -indev /tmp/.st42y/boot.iso -report_el_torito plain 2>/dev/null", "/boot.bin");
    check(ok, "xorriso: a bootable CD image (El Torito, no emulation) with a boot sector");
    ok = system("xorriso -as mkisofs -o /tmp/.st42y/m.iso /tmp/.st42y/missing >/dev/null 2>&1") != 0;  /* Linux-এর মতোই: exit 5 */
    check(ok, "xorriso: a missing folder is an error");
    system("rm -rf /tmp/.st42y");
}

/* ---------- ধাপ ৪২aa: অ্যাকাউন্টের ছবি আর দেখানোর নাম ---------- */
static int face42(int op, const char *auth, const char *authpw, const char *user, const char *text)
{
    const char *s[RA_NSTR] = { 0 };
    s[RA_AUTH] = auth; s[RA_AUTHPW] = authpw; s[RA_USER] = user; s[RA_FULL] = text;
    return ra_call(A42S, op, 0, s, NULL, 0);
}
static void test_phase42aa(void)
{
    static unsigned char rgb[RA_FACE_RGB], back[RA_FACE_RGB + 64];
    static char txt[RA_FACE_TXT + 8];
    static const char pa[] = A42 RA_FACES "/asha", pb[] = A42 RA_FACES "/bimal";
    const int h = (int)sizeof(RA_FACE_MAGIC) - 1;
    char *rmv[] = { "/bin/rm", "-r", A42, NULL }, msg[160], out[200];
    struct stat st;
    int i, ok, fd, wst, n = 0;
    pid_t d, c;
    for (i = 0; i < RA_FACE_RGB; i++) rgb[i] = (unsigned char)(i * 7 + i / 251);
    ra_face_pack(rgb, txt);
    ok = strlen(txt) == RA_FACE_TXT && ra_face_unpack(txt, back) == 0 && !memcmp(rgb, back, sizeof(rgb));
    mkdir(A42, 0755);
    chmod(A42, 0755);
    d = a42_start();
    ok = ok && a42(RA_ADD, 0, NULL, NULL, "bimal", "b", "boss pw") == 0 && a42(RA_ADD, 0, NULL, NULL, "asha", "a", NULL) == 0 &&
         stat(A42 "/home/bimal", &st) == 0;
    if ((c = fork()) == 0) {                     /* bimal হয়ে */
        be_user(st.st_uid, st.st_gid, 0, NULL);
        STEP(face42(RA_FACE, NULL, NULL, "bimal", txt) == 0);
        STEP(face42(RA_SHOWN, NULL, NULL, "bimal", "বিমল Das") == 0);
        STEP(face42(RA_FACE, NULL, NULL, "asha", txt) == RA_EDENIED && face42(RA_SHOWN, NULL, NULL, "asha", "x") == RA_EDENIED);
        STEP(face42(RA_FACE, "admin", "wrong", "asha", txt) == RA_EWRONG);
        STEP(face42(RA_SHOWN, NULL, NULL, "bimal", "x:0:0") == RA_EPW && face42(RA_SHOWN, NULL, NULL, "bimal", "x\nroot::0:0:") == RA_EPW);
        STEP(face42(RA_FACE, NULL, NULL, "bimal", "GIF89a") == RA_EFACE);
        txt[5] = '~';                            /* মাপ ঠিক, একটা অচেনা অক্ষর */
        STEP(face42(RA_FACE, NULL, NULL, "bimal", txt) == RA_EFACE);
        STEP(face42(RA_FACE, NULL, NULL, "../etc/passwd", txt) == RA_EDENIED);
        errno = 0;
        STEP(fails(open_as(pb, O_WRONLY), EACCES));
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), "pictures: a user sets the own picture and shown name, not somebody else's; junk is refused") && ok;
    check(ok, msg);
    fd = open(pb, O_RDONLY);
    ok = fd >= 0 && fstat(fd, &st) == 0 && !st.st_uid && (st.st_mode & 07777) == 0644 && read(fd, back, sizeof(back)) == h + RA_FACE_RGB &&
         !memcmp(back, RA_FACE_MAGIC, (size_t)h) && !memcmp(back + h, rgb, sizeof(rgb)) && access(pa, F_OK) < 0 &&
         file_has(A42 "/etc/passwd", "bimal:x:", ":বিমল Das:" A42 "/home/bimal:/bin/rozsh");
    if (fd >= 0) close(fd);
    ok = ok && a42(RA_VERIFY, 0, NULL, NULL, "bimal", "b", NULL) == 0;       /* বাকি ঘরগুলো ঠিক আছে */
    check(ok, "pictures: stored as plain pixels owned by root, and the password still works after the new name");
    ra_face_pack(rgb, txt);
    ok = face42(RA_FACE, NULL, NULL, "asha", txt) == 0 && access(pa, F_OK) == 0 && face42(RA_FACE, NULL, NULL, "asha", "") == 0 && access(pa, F_OK) < 0 &&
         a42(RA_DEL, 0, NULL, NULL, "bimal", NULL, NULL) == 0 && access(pb, F_OK) < 0;
    check(ok, "pictures: removing one, and deleting the account removes its picture");
    if (d > 0) { kill(d, SIGTERM); waitpid(d, &wst, 0); }
    run_capture(rmv, out, sizeof(out), &wst);
}

/* ---------- ধাপ ৪২ac: সিস্টেমের সাথে আসা GCC আর binutils (ইন্সটল করা ডিস্কে; লাইভ ISO-তে নেই) ---------- */
static void test_phase42ac(void)
{
    static char buf[4096];
    char line[512], name[64], ver[32], got[64], path[160];
    FILE *f = fopen("/usr/share/rozos/bundled.txt", "r");
    int n = 0, ok = 1, st;
    char *none[] = { "/bin/rozpkg", "bundled", "--offline", NULL };
    if (!f) { check(0, "bundled packages: /usr/share/rozos/bundled.txt is there"); return; }
    if (rozos_mounts(buf, sizeof(buf)) <= 0 || !strstr(buf, " / ext2")) {
        fclose(f);
        printf("  (live system: GCC and binutils come with an installed rozOS - not checked here)\n");
        return;
    }
    while (fgets(line, sizeof(line), f)) {
        FILE *v;
        if (line[0] == '#' || sscanf(line, "%63s %31s", name, ver) != 2) continue;
        n++;
        snprintf(path, sizeof(path), "/var/lib/rozpkg/installed/%s.ver", name);
        got[0] = 0;
        if ((v = fopen(path, "r"))) { if (!fgets(got, sizeof(got), v)) got[0] = 0; fclose(v); }
        got[strcspn(got, "\n")] = 0;
        if (strcmp(got, ver)) { ok = 0; printf("  (%s %s is not installed: '%s')\n", name, ver, got); }
    }
    fclose(f);
    ok = ok && run_capture(none, buf, sizeof(buf), &st) >= 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0 && !buf[0];
    check(ok && n > 0, "bundled packages: every one is installed at its version, and the start-up step then does nothing");
    if (access("/usr/bin/gcc", X_OK) < 0) return;            /* বাকিগুলো GCC-র; অন্য কিছু বাঁধা থাকলে বাদ */
    system("rm -rf /tmp/.st42ac; mkdir -p /tmp/.st42ac");
    ok = w42_write("/tmp/.st42ac/h.c", "#include <stdio.h>\nint main(void){printf(\"gcc %d\\n\", 6 * 7);return 0;}\n") &&
         system("gcc -O2 /tmp/.st42ac/h.c -o /tmp/.st42ac/hc") == 0 && w42_out("/tmp/.st42ac/hc", "gcc 42");
    check(ok, "gcc: a C program builds and runs");
    {   /* ধাপ ৪২ai: binutils 2.46-r1-এর ld chmod করে — আউটপুটে x bit, অন্য user-ও চালাতে পারে (আগে "permission denied") */
        struct stat xs;
        pid_t c = -1;
        int wst = 0;
        ok = ok && stat("/tmp/.st42ac/hc", &xs) == 0 && (xs.st_mode & 0111) == 0111;
        if (ok && (c = fork()) == 0) {
            char *av[] = { "/tmp/.st42ac/hc", NULL };
            int nul = open("/dev/null", O_WRONLY);
            if (nul >= 0) { dup2(nul, 1); close(nul); }
            be_user(60000, 60001, 0, NULL);
            execv(av[0], av);
            _exit(126);
        }
        ok = ok && c > 0 && waitpid(c, &wst, 0) == c && WIFEXITED(wst) && WEXITSTATUS(wst) == 0;
        check(ok, "gcc: the program gets the x bit and another user can run it");
    }
    ok = w42_write("/tmp/.st42ac/h.cpp", "#include <iostream>\n#include <vector>\nint main(){std::vector<int> v{1,2,3};std::cout<<\"g++ \"<<v.size()<<std::endl;}\n") &&
         system("g++ -O2 /tmp/.st42ac/h.cpp -o /tmp/.st42ac/hx") == 0 && w42_out("/tmp/.st42ac/hx", "g++ 3");
    check(ok, "g++: a C++ program (iostream, vector) builds and runs");
    ok = w42_write("/tmp/.st42ac/k.c", "void kmain(void){volatile unsigned short *v=(unsigned short *)0xb8000; v[0]=0x0f41; for(;;) __asm__(\"hlt\");}\n") &&
         system("gcc -ffreestanding -nostdlib -mno-red-zone -mcmodel=kernel -fno-pic -c /tmp/.st42ac/k.c -o /tmp/.st42ac/k.o") == 0 &&
         w42_out("objdump -d /tmp/.st42ac/k.o", "hlt");
    check(ok, "gcc: a freestanding kernel object (-mcmodel=kernel -mno-red-zone), read back with objdump");
    system("rm -rf /tmp/.st42ac");
}

/* ---------- ধাপ ৪২aj: osdev new — নিজের kernel-এর ফোল্ডার, make iso ---------- */
static void test_phase42aj(void)
{
    struct stat st;
    unsigned char h[20];
    FILE *f;
    int ok;
    system("rm -rf /tmp/.st42aj; mkdir -p /tmp/.st42aj");
    ok = system("cd /tmp/.st42aj && osdev new t42 >/dev/null") == 0 &&
         stat("/tmp/.st42aj/t42/kernel.c", &st) == 0 && stat("/tmp/.st42aj/t42/limine.h", &st) == 0 &&
         stat("/tmp/.st42aj/t42/font.psf", &st) == 0 && st.st_size > 1000 && w42_out("cat /tmp/.st42aj/t42/limine.conf", "/t42") &&
         system("cd /tmp/.st42aj && osdev new t42 >/dev/null 2>&1") != 0 && system("osdev new 'a/b' >/dev/null 2>&1") != 0;
    check(ok, "osdev new: makes the kernel folder, and never overwrites an existing one");
    if (stat("/usr/bin/gcc", &st) < 0) {
        printf("  (no gcc here - make iso of the new kernel not checked)\n");
        system("rm -rf /tmp/.st42aj");
        return;
    }
    ok = system("cd /tmp/.st42aj/t42 && make iso >/tmp/.st42aj/make.log 2>&1") == 0 &&
         (f = fopen("/tmp/.st42aj/t42/t42.elf", "rb")) != NULL;
    if (ok) { ok = fread(h, 1, sizeof(h), f) == sizeof(h) && !memcmp(h, "\177ELF", 4) && h[4] == 2 && h[18] == 0x3e; fclose(f); }
    ok = ok && stat("/tmp/.st42aj/t42/t42.iso", &st) == 0 && st.st_size > 1000000;
    check(ok, "osdev: make iso builds the new kernel (x86_64 ELF) and a bootable ISO");
    system("rm -rf /tmp/.st42aj");
}

/* ---------- ধাপ ৪২am: osdev boot — যা ফেরানোর কথা তা ফেরায়, আর তখন বুট মেনু একটুও বদলায় না ---------- */
static void test_phase42am(void)
{
    static char before[16384], after[16384];
    FILE *f;
    size_t nb = 0, na = 0;
    pid_t c;
    int ok, s = -1;
    if (!(f = fopen("/boot/limine.conf", "r"))) { printf("  (no /boot/limine.conf - osdev boot not checked)\n"); return; }
    nb = fread(before, 1, sizeof(before), f);
    fclose(f);
    system("rm -rf /tmp/.st42am; mkdir -p /tmp/.st42am");
    w42_write("/tmp/.st42am/notakernel.elf", "just text, not an ELF kernel\n");
    ok = system("osdev boot /tmp/.st42am/notakernel.elf >/dev/null 2>&1") != 0 &&
         system("osdev boot /tmp/.st42am/a.b.c >/dev/null 2>&1") != 0 &&
         system("osdev boot -r 'a/b' >/dev/null 2>&1") != 0 && system("osdev boot -l >/dev/null") == 0;
    if ((c = fork()) == 0) {                      /* সাধারণ ইউজার: ফাইল ঠিক হলেও administrator নয় */
        int nul = open("/dev/null", O_WRONLY);
        char *av[] = { "/bin/osdev", "boot", "/boot/rozos-factory.elf", NULL };
        if (nul >= 0) { dup2(nul, 1); dup2(nul, 2); close(nul); }
        be_user(60000, 60001, 0, NULL);
        execv(av[0], av);
        _exit(127);
    }
    ok = ok && c > 0 && waitpid(c, &s, 0) == c && WIFEXITED(s) && WEXITSTATUS(s) != 0;
    if ((f = fopen("/boot/limine.conf", "r"))) { na = fread(after, 1, sizeof(after), f); fclose(f); }
    check(ok && na == nb && !memcmp(before, after, nb), "osdev boot: refuses a non-kernel, a bad name and a non-administrator, and the menu stays");
    system("rm -rf /tmp/.st42am");
}

/* ---------- ধাপ ৪২as: glib-এর জন্য rozlibc আর কার্নেল (mntent, resolv, libintl, auxv, multicast-এর নাম) ---------- */
static void test_phase42as(void)
{
    unsigned char msg[64];
    char name[NS_MAXDNAME];
    struct mntent *m;
    struct ip_mreq mr;
    struct ipv6_mreq m6;
    FILE *f;
    int n, root = 0, ok;
    void *p;

    errno = 0;
    ok = getauxval(AT_SECURE) == 0 && errno == 0 && getauxval(AT_UID) == getuid() && getauxval(AT_EUID) == geteuid() &&
         getauxval(AT_GID) == getgid() && getauxval(AT_EGID) == getegid();
    check(ok, "auxv: AT_SECURE, AT_UID, AT_EUID, AT_GID, AT_EGID are there (glib stopped without AT_SECURE)");
    f = setmntent(MOUNTED, "r");
    while (f && (m = getmntent(f)))
        if (!strcmp(m->mnt_dir, "/") && m->mnt_type[0] && hasmntopt(m, "rw")) root = 1;
    if (f) endmntent(f);
    check(root && setmntent(MOUNTED, "w") == NULL, "mntent: setmntent(MOUNTED) lists / from the kernel (read only)");
    n = dn_comp("mail.example.com", msg, (int)sizeof(msg), NULL, NULL);
    ok = n == 18 && dn_skipname(msg, msg + n) == 18 && dn_expand(msg, msg + n, msg, name, (int)sizeof(name)) == 18 &&
         !strcmp(name, "mail.example.com");
    msg[n] = 0xc0; msg[n + 1] = (unsigned char)n;                     /* pointer নিজের দিকে: ঘুরপাক */
    ok = ok && dn_expand(msg, msg + n + 2, msg + n, name, (int)sizeof(name)) < 0;
    check(ok && res_query("bad..name", C_IN, T_MX, msg, (int)sizeof(msg)) < 0,
          "resolv: dn_comp, dn_skipname, dn_expand (a loop is refused), res_query of a bad name fails");
    textdomain("st42as");
    ok = !strcmp((ngettext)("one", "many", 2), "many") && !strcmp((gettext)("x"), "x") && !strcmp(textdomain(NULL), "st42as");
    textdomain("messages");
    p = memalign(64, 100);
    ok = ok && p && ((uintptr_t)p & 63) == 0;
    free(p);
    memset(&mr, 0, sizeof(mr));
    memset(&m6, 0, sizeof(m6));
    ok = ok && sizeof(mr) == 8 && sizeof(m6) == 20 && IN_MULTICAST(0xe0000001u) && !IN_MULTICAST(0x7f000001u) &&
         POLLIN == 1 && AT_NO_AUTOMOUNT == 0x800 && FIONREAD == 0x541B && NO_DATA == 4;
    check(ok, "libintl functions, malloc.h, sys/poll.h and the multicast names are there");
}

/* ---------- ধাপ ৪২at: glib আর pixman প্যাকেজ — rozOS-এর gcc দিয়ে বানানো প্রোগ্রাম চলে (QEMU-র লাইব্রেরি) ---------- */
static void test_phase42at(void)
{
    static const char prog[] =
        "#include <glib.h>\n#include <glib-object.h>\n#include <gio/gio.h>\n#include <pixman.h>\n#include <stdio.h>\n#include <string.h>\n"
        "static GMainLoop *loop; static int ticks, notes;\n"
        "static gboolean tick(gpointer p) { (void)p; if (++ticks == 3) { g_main_loop_quit(loop); return FALSE; } return TRUE; }\n"
        "static gpointer add(gpointer p) { g_atomic_int_inc((gint *)p); return NULL; }\n"
        "static void on_note(GObject *o, GParamSpec *s, gpointer d) { (void)o; (void)s; (void)d; notes++; }\n"
        "int main(void) {\n"
        "  GMatchInfo *mi = NULL; GRegex *re = g_regex_new(\"(\\\\d+)-(\\\\w+)\", 0, 0, NULL); gint n = 0, i; GThread *t[3];\n"
        "  GObject *o; uint32_t px[16]; pixman_image_t *img; pixman_color_t red = { 0xffff, 0, 0, 0xffff };\n"
        "  pixman_rectangle16_t r = { 1, 1, 2, 2 }; char *data = NULL; gsize len = 0;\n"
        "  if (!re || !g_regex_match(re, \"x 42-roz\", 0, &mi) || g_strcmp0(g_match_info_fetch(mi, 2), \"roz\")) return 2;\n"
        "  for (i = 0; i < 3; i++) t[i] = g_thread_new(\"w\", add, &n);\n"
        "  for (i = 0; i < 3; i++) g_thread_join(t[i]);\n"
        "  loop = g_main_loop_new(NULL, FALSE); g_timeout_add(10, tick, NULL); g_main_loop_run(loop);\n"
        "  o = g_object_new(G_TYPE_BINDING_GROUP, NULL); g_signal_connect(o, \"notify\", G_CALLBACK(on_note), NULL); g_object_notify(o, \"source\");\n"
        "  if (!g_file_get_contents(\"/etc/passwd\", &data, &len, NULL) || !len) return 3;\n"
        "  img = pixman_image_create_bits(PIXMAN_a8r8g8b8, 4, 4, px, 16);\n"
        "  memset(px, 0, sizeof px); pixman_image_fill_rectangles(PIXMAN_OP_SRC, img, &red, 1, &r);\n"
        "  printf(\"glib-ok %d %d %d %08x %08x %s\\n\", n, ticks, notes, px[5], px[0], pixman_version_string());\n"
        "  return 0; }\n";
    struct stat st;
    int ok;
    if (stat("/usr/lib/libglib-2.0.a", &st) < 0 || stat("/usr/lib/libpixman-1.a", &st) < 0) {
        printf("  (glib/pixman packages not installed - help glib; not checked)\n");
        return;
    }
    if (stat("/usr/bin/gcc", &st) < 0) {
        printf("  (no gcc here - glib program not checked)\n");
        return;
    }
    system("rm -rf /tmp/.st42at; mkdir -p /tmp/.st42at");
    ok = w42_write("/tmp/.st42at/t.c", prog) &&
         system("cd /tmp/.st42at && gcc -O2 t.c -o t -I/usr/include/glib-2.0 -I/usr/lib/glib-2.0/include "
                "-I/usr/include/pixman-1 -lgio-2.0 -lgobject-2.0 -lgmodule-2.0 -lglib-2.0 -lpcre2-8 -lffi -lz "
                "-lpixman-1 -pthread >/tmp/.st42at/cc.log 2>&1") == 0 &&
         w42_out("/tmp/.st42at/t", "glib-ok 3 3 1 ffff0000 00000000 0.46.");
    check(ok, "glib and pixman: rozOS's gcc builds a program (regex, threads, main loop, GObject, GIO, pixman) and it runs");
    system("rm -rf /tmp/.st42at");
}

/* ---------- ধাপ ৪২aw: QEMU rozOS-এর ভেতরে (TCG, -nographic) — নিজে বানানো boot sector চালিয়ে serial-এর লেখা ---------- */
static void test_phase42aw(void)
{
    static const char bs[] =
        "bits 16\norg 0x7c00\n cli\n xor ax, ax\n mov ds, ax\n mov si, msg\n"
        "l: lodsb\n test al, al\n jz done\n mov ah, al\n mov dx, 0x3fd\n"
        "w: in al, dx\n test al, 0x20\n jz w\n mov al, ah\n mov dx, 0x3f8\n out dx, al\n jmp l\n"
        "done: mov dx, 0x604\n mov ax, 0x2000\n out dx, ax\n hlt\n jmp done\n"
        "msg: db \"guest-42aw-ok\", 13, 10, 0\ntimes 510-($-$$) db 0\ndw 0xaa55\n";
    struct stat st;
    int ok;
    errno = 0;
    check(chroot("/") < 0 && errno == ENOSYS && ptsname(0) == NULL && errno == ENOTTY && EAI_BADFLAGS == -1 &&
          sizeof(u_char) == 1 && sizeof(u_short) == 2, "rozlibc for QEMU: chroot and ptsname say not here, u_char, EAI_BADFLAGS (42aw)");
    if (stat("/usr/bin/qemu-system-x86_64", &st) < 0) {
        printf("  (qemu package not installed - help qemu; not checked)\n");
        return;
    }
    system("rm -rf /tmp/.st42aw; mkdir -p /tmp/.st42aw");
    ok = w42_write("/tmp/.st42aw/bs.asm", bs) && system("nasm -f bin /tmp/.st42aw/bs.asm -o /tmp/.st42aw/boot.img") == 0 &&
         w42_out("qemu-system-x86_64 -nographic -no-reboot -m 32 -nic none -drive file=/tmp/.st42aw/boot.img,format=raw "
                 "</dev/null 2>&1",
                 "guest-42aw-ok") &&
         system("qemu-img create -f qcow2 /tmp/.st42aw/d.qcow2 64M >/dev/null 2>&1") == 0 &&
         w42_out("qemu-img info /tmp/.st42aw/d.qcow2", "64 MiB");
    check(ok, "qemu: qemu-system-x86_64 boots a boot sector made with nasm (SeaBIOS, TCG) and qemu-img makes a disk");
    /* ধাপ ৪২az: জানালা (SDL) — প্যাকেজ 11.2.0-r1 থেকে; পুরোনো 11.2.0-তে নেই, তখন দেখা হয় না */
    if (w42_out("cat /var/lib/rozpkg/installed/qemu.ver", "-r"))
        check(w42_out("qemu-system-x86_64 -display help 2>&1", "sdl"), "qemu: the window (SDL) is built in (42az)");
    system("rm -rf /tmp/.st42aw");
}

/* ---------- ধাপ ৪২aq: FAT-এর সরঞ্জাম (dosfstools, mtools) — ছবিতে সব চলে, mount করা ডিস্কে লেখে না ---------- */
static void test_phase42aq(void)
{
    static char m[8192];
    char dev[64] = "", cmd[320];
    unsigned char b[64];
    char *line;
    size_t n;
    int ok;
    if (access("/bin/mkfs.fat", X_OK) < 0 || access("/bin/mtools", X_OK) < 0 || access("/bin/mcopy", X_OK) < 0) {
        check(0, "fat-tools: mkfs.fat and mtools are installed (./toolchain/get-dosfstools.sh, get-mtools.sh)");
        return;
    }
    system("rm -rf /tmp/.st42aq; mkdir -p /tmp/.st42aq");
    ok = w42_write("/tmp/.st42aq/in.txt", "fat tools 42aq\n") &&
         system("cd /tmp/.st42aq && mkfs.fat -F 32 -n ST42AQ -C f.img 40960 >/dev/null 2>&1") == 0 &&
         w42_out("fatlabel /tmp/.st42aq/f.img", "ST42AQ") && system("fatlabel /tmp/.st42aq/f.img NEWNAME >/dev/null 2>&1") == 0 &&
         w42_out("fatlabel /tmp/.st42aq/f.img", "NEWNAME") &&
         system("cd /tmp/.st42aq && mmd -i f.img ::/d && mcopy -i f.img in.txt ::/d/বাংলা.txt && mcopy -i f.img ::/d/বাংলা.txt out.txt") == 0 &&
         w42_out("mdir -i /tmp/.st42aq/f.img -b ::/d", "বাংলা.txt") && (n = w42_read("/tmp/.st42aq/out.txt", b, sizeof(b))) == 15 &&
         !memcmp(b, "fat tools 42aq\n", 15) && w42_out("fsck.fat -n /tmp/.st42aq/f.img 2>&1", "clusters");
    check(ok, "fat-tools: mkfs.fat, fatlabel, mmd and mcopy (a Bangla name) in an image, and fsck.fat finds it clean");
    /* mount করা FAT (/boot): পড়া চলে, লেখার জন্য খোলা চলে না। ভাঙলেও ক্ষতি নেই: মুছতে চাওয়া ফাইলটা নেই, fsck ভালো FAT সারায় না */
    if (rozos_mounts(m, sizeof(m)) > 0)
        for (line = m; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
            char d[64] = "", path[64] = "", fs[16] = "";
            if (sscanf(line, "%63s %63s %15s", d, path, fs) == 3 && !strcmp(path, "/boot") && !strcmp(fs, "fat")) {
                snprintf(dev, sizeof(dev), "%s%s", d[0] == '/' ? "" : "/dev/", d);
                break;
            }
        }
    if (!dev[0]) {
        printf("  (no FAT mounted on /boot - the safety of fat-tools not checked)\n");
    } else {
        snprintf(cmd, sizeof(cmd), "mdel -i %s ::/.st42aq-none >/tmp/.st42aq/o1 2>&1 || grep -c 'umount it first' /tmp/.st42aq/o1", dev);
        ok = w42_out(cmd, "1");
        snprintf(cmd, sizeof(cmd), "fsck.fat -a %s >/tmp/.st42aq/o2 2>&1 || grep -c 'umount it first' /tmp/.st42aq/o2", dev);
        ok = ok && w42_out(cmd, "1");
        snprintf(cmd, sizeof(cmd), "mdir -i %s -b ::/ 2>&1", dev);
        ok = ok && w42_out(cmd, "limine");
        check(ok, "fat-tools: on the mounted /boot FAT mtools and fsck.fat only read, never write");
    }
    system("rm -rf /tmp/.st42aq");
}

/* ---------- ধাপ ৪২ত: নিজের ফোল্ডার, নিজের চেহারার সেটিং, নিজের clipboard ---------- */
#define H42 "/tmp/st42p"
static void test_phase42p(void)
{
    char msg[160], v[200], shot[480];
    char *rmv[] = { "/bin/rm", "-r", H42, NULL };
    struct stat st;
    FILE *f;
    pid_t c;
    int ok, wst, n = 0;

    check(!strcmp(roz_conf_file("wallpaper"), ROZ_CONF) && !strcmp(roz_conf_file("utc_offset"), ROZ_CONF) && roz_conf_open(1) == NULL,
          "own home: root keeps its settings in /etc/rozos.conf");
    ok = mkdir(H42, 0755) == 0 && mkdir(H42 "/me", 0700) == 0 && chown(H42 "/me", 1000, 1000) == 0;
    if ((c = fork()) == 0) {
        be_user(1000, 1000, 0, NULL);
        setenv("HOME", H42 "/me", 1);
        STEP(!strcmp(roz_home(""), H42 "/me") && !strcmp(roz_home("Desktop"), H42 "/me/Desktop"));
        STEP(!strcmp(roz_home_dir("a/b/c"), H42 "/me/a/b/c") && stat(H42 "/me/a/b/c", &st) == 0 && S_ISDIR(st.st_mode));
        setenv("HOME", "", 1);
        STEP(!strcmp(roz_home("x"), "/home/x"));
        unsetenv("HOME");
        STEP(!strcmp(roz_home(""), "/home"));
        setenv("HOME", H42 "/me", 1);
        {
            gfx_surface *s = gfx_surface_new(8, 8);
            STEP(s && gfx_save_screenshot(s, shot, sizeof(shot), NULL, 0) == 0);
            STEP(!strncmp(shot, H42 "/me/Pictures/Screenshots/", strlen(H42 "/me/Pictures/Screenshots/")) && access(shot, R_OK) == 0);
        }
        {
            char *in[] = { "/bin/install", "-h", "/bin/id", NULL };
            pid_t k = fork();
            if (k == 0) { freopen("/dev/null", "w", stdout); execv(in[0], in); _exit(127); }
            STEP(waitpid(k, &wst, 0) == k && WIFEXITED(wst) && WEXITSTATUS(wst) == 0 && access(H42 "/me/bin/id", X_OK) == 0);
        }
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), "own home: folders, a screenshot and install -h go to the user's own folder") && ok;
    check(ok, msg);

    if ((c = fork()) == 0) {
        char sys[200] = "(none)";
        be_user(1000, 1000, 0, NULL);
        setenv("HOME", H42 "/me", 1);
        roz_conf_get("theme", sys, sizeof(sys));
        strcpy(v, "(none)");
        STEP(!strcmp(roz_conf_file("utc_offset"), ROZ_CONF) && !strcmp(roz_conf_file("theme"), H42 "/me/.config/rozos.conf"));
        STEP(roz_conf_get("theme", v, sizeof(v)) >= 0 && !strcmp(v, sys));   /* নিজেরটা নেই: সিস্টেমের */
        STEP((f = fopen(roz_conf_file("theme"), "w")) != NULL);
        fputs("theme=st-own\nutc_offset=+01:23\n", f);
        fclose(f);
        STEP(roz_conf_get("theme", v, sizeof(v)) == 1 && !strcmp(v, "st-own"));
        strcpy(v, "");
        roz_conf_get("utc_offset", v, sizeof(v));                            /* সবার জন্য এক: নিজেরটা মানা হয় না */
        STEP(strcmp(v, "+01:23"));
        STEP(!file_has(ROZ_CONF, "st-own", "st-own") && fopen(ROZ_CONF, "a") == NULL);
        _exit(0);
    }
    ok = result(c, msg, sizeof(msg), "own settings: a user's look goes over the system's, the clock stays common");
    check(ok, msg);

    {   /* পরীক্ষা চলে ডেস্কটপের পাশে: আসল clipboard ছোঁয়া হয় না, একই ফাংশন অন্য নামে */
        /* ধাপ ৪২an: `runas systest`-এ rozauthd ROZ_RAISED_FOR দেয়, তখন roz_private ফাইলটা ঠিক নিয়মেই ডাকা ইউজারকে দেয়
         * (৪২ae) — তাই এখানে root-এর নিয়ম দেখতে সেটা সরিয়ে রাখা, শেষে ফেরত */
        char raised[32] = "";
        if (getenv("ROZ_RAISED_FOR")) snprintf(raised, sizeof(raised), "%s", getenv("ROZ_RAISED_FOR"));
        unsetenv("ROZ_RAISED_FOR");
        ok = (f = roz_private(H42 "/clip")) != NULL && fputs("secret", f) >= 0 && fclose(f) == 0 && stat(H42 "/clip", &st) == 0 && (st.st_mode & 07777) == 0600;
        chmod(H42, 01777);
        if ((c = fork()) == 0) {
            be_user(1000, 1000, 0, NULL);
            STEP(fails(open_as(H42 "/clip", O_RDONLY), EACCES));
            STEP(roz_private(H42 "/clip") == NULL);
            STEP((f = fopen(H42 "/trap", "w")) != NULL && fclose(f) == 0 && chmod(H42 "/trap", 0666) == 0);
            STEP(symlink(H42 "/me/x", H42 "/ln") == 0);
            _exit(0);
        }
        ok = result(c, msg, sizeof(msg), "clipboard: what one user copies, another cannot read") && ok;
        check(ok, msg);
        /* অন্যের পাতা ফাঁদ: root-এর লেখা তার ফাইলে যায় না */
        ok = (f = roz_private(H42 "/trap")) != NULL && fclose(f) == 0 && stat(H42 "/trap", &st) == 0 && st.st_uid == 0 && (st.st_mode & 07777) == 0600;
        ok = ok && (f = roz_private(H42 "/ln")) != NULL && fclose(f) == 0 && access(H42 "/me/x", F_OK) < 0;
        check(ok, "clipboard: a file or link left there by another user is not written to");
        if (raised[0]) setenv("ROZ_RAISED_FOR", raised, 1);      /* ধাপ ৪২an */
    }
    if ((c = fork()) == 0) { execv(rmv[0], rmv); _exit(127); }
    waitpid(c, &wst, 0);
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[0], "rozconsent")) return fake_consent(argc, argv);     /* ধাপ ৪২ধ: test_phase42s */
    if (argc > 1 && !strcmp(argv[1], "--smash-probe")) {   /* ধাপ ৩৯ট: test_phase39k_ssp — ইচ্ছাকৃত overflow */
        extern uintptr_t __stack_chk_guard;
        if (argc > 2) { printf("%lx\n", (unsigned long)__stack_chk_guard); return 0; }
        smash_probe(64);
        return 0;                                     /* এখানে আসার কথা নয় */
    }
    if (argc > 1 && !strcmp(argv[1], "--fd-probe")) {   /* ধাপ ৪০গ: কোন fd খোলা — "N:1" খোলা, "N:0" বন্ধ */
        int i;
        for (i = 2; i < argc; i++) {
            int fd = atoi(argv[i]);
            printf("%d:%d ", fd, fcntl(fd, F_GETFD) >= 0);
        }
        printf("\n");
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "--aslr-probe")) {   /* ধাপ ৩৯ঝ: test_phase39i_aslr নিজেকে চালায় */
        int local = 0;
        void *m = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        printf("%lx %lx %lx %lx\n", (unsigned long)(uintptr_t)&local, (unsigned long)(uintptr_t)sbrk(0),
               (unsigned long)(uintptr_t)m, (unsigned long)(uintptr_t)&main);   /* ৪০ভ: ৪র্থ = কোডের ঠিকানা */
        return 0;
    }
    (void)argc;
    printf("systest: running in ring 3 (%s, pid %d)\n", argv[0], getpid());
    test_basics();
    test_memory();
    test_files();
    test_processes();
    test_libc();
    test_net();
    test_phase10();
    test_phase12();
    test_phase13();
    test_phase14();
    test_phase14b();
    test_phase15a();
    test_phase15b();
    test_phase16a();
    test_phase16b1();
    test_phase16b1_more();
    test_phase16b2();
    test_phase18a();
    test_phase18b();
    test_phase19a();
    test_phase19b();
    test_phase19c();
    test_phase19d();
    test_phase19f();
    test_phase19g();
    test_phase19h();
    test_phase23a();
    test_phase23b();
    test_phase23c();
    test_phase24a();
    test_phase17a();
    test_phase17b();
    test_phase37q();                                 /* ধাপ ৩৭থ: IPv6 */
    test_phase37u();                                 /* ধাপ ৩৭প: অগ্রাধিকার */
    test_camera();                               /* ধাপ ৪২ছ */
    test_virtio();                               /* ধাপ ৪২ট */
    test_phase17c();
    test_phase25b();
    test_phase27a();
    test_phase27a2();
    test_phase34e6();                            /* ধাপ ৩৪ঙ-৬ */
    test_phase34f();                             /* ধাপ ৩৪চ */
    test_phase35a();                             /* ধাপ ৩৫ক */
    test_phase36a();                             /* ধাপ ৩৬ক */
    test_journal();                              /* ধাপ ৪১ধ */
    test_growfs();                               /* ধাপ ৪১ফ */
    test_fat_open_gone();                        /* ধাপ ৪২জ */
    test_phone();                                /* ধাপ ৪১ভ */
    test_disc();                                 /* ধাপ ৪১ল */
    test_phase36b();                             /* ধাপ ৩৬খ–ঘ */
    test_share_read();                           /* ধাপ ৪২ঝ */
    test_phase37a();                             /* ধাপ ৩৭ক */
    test_phase37b();                             /* ধাপ ৩৭খ */
    test_phase37d();                             /* ধাপ ৩৭ঘ */
    test_phase38n();                             /* ধাপ ৩৮ঢ: Hardware Information */
    test_phase38p();                             /* ধাপ ৩৮ত: ptrace */
    test_phase38q();                             /* ধাপ ৩৮থ: rozdbg */
    test_phase38s();                             /* ধাপ ৩৮ধ: shared library, ld-rozos.so */
    printf("systest: %d passed, %d failed\n", passed, failed);
    return failed;
}

/* ধাপ ৩৮থ: rozdbg — tcc -g দিয়ে বানানো প্রোগ্রাম, কমান্ড ফাইল থেকে: breakpoint, args, finish, locals,
 * print struct/array, next, শেষ পর্যন্ত */
static void test_phase38q(void)
{
    static const char *src =
        "struct pt { int x, y; };\n"
        "static int add(int a, int b) {\n"
        "    int s = a + b;\n"
        "    return s;\n"
        "}\n"
        "int main(void) {\n"
        "    struct pt p = { 4, 9 };\n"
        "    int arr[3] = { 5, 6, 7 };\n"
        "    int r = add(2, 3);\n"
        "    r = r + arr[2] - 5;\n"
        "    return r + p.x - 4;\n"
        "}\n";
    char buf[4096], *tcc[] = { "tcc", "-g", "/tmp/dbgt.c", "-o", "/tmp/dbgt", NULL };
    FILE *f;
    size_t n;
    int st = 0;
    if (access("/bin/tcc", X_OK) != 0 || access("/bin/rozdbg", X_OK) != 0) {
        check(0, "rozdbg: /bin/tcc and /bin/rozdbg are installed");
        return;
    }
    f = fopen("/tmp/dbgt.c", "w");
    if (f) { fputs(src, f); fclose(f); }
    check(run("/bin/tcc", tcc, &st) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0, "rozdbg: tcc -g builds the test program");
    f = fopen("/tmp/dbgc", "w");
    if (f) {
        fputs("break add\nrun\nargs\nbt\nfinish\nnext\nlocals\nprint p.y\nprint arr[1]\ncontinue\nquit\n", f);
        fclose(f);
    }
    system("/bin/rozdbg /tmp/dbgt < /tmp/dbgc > /tmp/dbgo 2>&1");
    f = fopen("/tmp/dbgo", "r");
    n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = '\0';
    check(strstr(buf, "Breakpoint 1, add () at dbgt.c:3") != NULL, "rozdbg: stops at the breakpoint in add (after the prologue)");
    check(strstr(buf, "a = 2") && strstr(buf, "b = 3"), "rozdbg: shows the arguments");
    check(strstr(buf, "#1  main () at dbgt.c:9") != NULL, "rozdbg: call stack (bt)");
    check(strstr(buf, "value returned in rax: 5") != NULL, "rozdbg: finish returns to main with the value");
    check(strstr(buf, "p = {x = 4, y = 9}") && strstr(buf, "arr = {5, 6, 7}"), "rozdbg: locals with a struct and an array");
    check(strstr(buf, "p.y = (int) 9") && strstr(buf, "arr[1] = (int) 6"), "rozdbg: print member and element");
    check(strstr(buf, "[Program exited with code 7]") != NULL, "rozdbg: continue runs to the end (exit code 7)");
    /* ধাপ ৩৮দ: crash — আগে কার্নেল সাথে সাথে শেষ করত, debugger দেখত না */
    {
        char *tcc2[] = { "tcc", "-g", "/tmp/dbgc2.c", "-o", "/tmp/dbgc2", NULL };
        f = fopen("/tmp/dbgc2.c", "w");
        if (f) { fputs("int main(void) {\n    int *p = 0;\n    *p = 1;\n    return 0;\n}\n", f); fclose(f); }
        st = 0;
        run("/bin/tcc", tcc2, &st);
        f = fopen("/tmp/dbgc", "w");
        if (f) { fputs("run\nprint p\ncontinue\nquit\n", f); fclose(f); }
        system("/bin/rozdbg /tmp/dbgc2 < /tmp/dbgc > /tmp/dbgo 2>&1");
        f = fopen("/tmp/dbgo", "r");
        n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
        if (f) fclose(f);
        buf[n] = '\0';
        check(strstr(buf, "Program received SIGSEGV") && strstr(buf, "main () at dbgc2.c:3") && strstr(buf, "p = (int *) 0x0") &&
              strstr(buf, "[Program ended by SIGSEGV"), "rozdbg: a crash stops at its line, then continue ends the program");
    }
    /* ধাপ ৪০ভ-২: PIE প্রোগ্রাম (static-pie, gcc -g) — প্রতি চালুতে অন্য ঠিকানা; দুবার run */
    if (access("/usr/lib/rozos-tests/piedbg", R_OK) == 0) {
        f = fopen("/tmp/dbgc", "w");
        if (f) { fputs("break add\nrun\nargs\nprint counter\nbt\nfinish\nrun\nbt\ncontinue\nquit\n", f); fclose(f); }
        system("/bin/rozdbg /usr/lib/rozos-tests/piedbg < /tmp/dbgc > /tmp/dbgo 2>&1");
        f = fopen("/tmp/dbgo", "r");
        n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
        if (f) fclose(f);
        buf[n] = '\0';
        check(strstr(buf, "Breakpoint 1, add () at piedbg.c:10") && strstr(buf, "a = 40") && strstr(buf, "counter = (int) 5") &&
              strstr(buf, "#1  main () at piedbg.c:17") && strstr(buf, "value returned in rax: 42"),
              "rozdbg: a PIE program (code at a random address) - breakpoint, arguments, global, bt, finish");
        {
            const char *p1 = strstr(buf, "Breakpoint 1, add ()");
            check(p1 && strstr(p1 + 1, "Breakpoint 1, add ()") && strstr(buf, "[Program exited with code 2]"),
                  "rozdbg: run again - the PIE program is somewhere else and the breakpoint still hits");
        }
    } else {
        check(0, "rozdbg: /usr/lib/rozos-tests/piedbg is installed");
    }
}

/* ধাপ ৩৮ধ: shared library — ld-rozos.so, libc.so আর বাকি .so, tcc -shared / -dynamic, dlopen, ldd,
 * GCC + GNU ld-এর dynamic প্রোগ্রাম (dyntest: TLS, thread, COPY, $ORIGIN …), static প্রোগ্রামের __thread */
static __thread int st_tls = 77;

static void *st_tls_thread(void *arg)
{
    (void)arg;
    st_tls += 5;
    return (void *)(long)(st_tls == 82);
}

/* argv চালিয়ে stdout+stderr ফাইলে; envp নিজের; ফেরত exit-কোড (signal-এ 128+) */
static int run_out(const char *path, char *const *argv, char *const *envp, const char *out, char *buf, size_t bufsz)
{
    int pid, st = 0, fd;
    FILE *f;
    size_t n;
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        fd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); close(fd); }
        execve(path, argv, envp);
        _exit(126);
    }
    if (pid < 0 || waitpid(pid, &st, 0) != pid) return -1;
    f = fopen(out, "r");
    n = f ? fread(buf, 1, bufsz - 1, f) : 0;
    if (f) fclose(f);
    buf[n] = '\0';
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

static void test_phase38s(void)
{
    static char buf[8192];
    char *e_plain[] = { "PATH=/bin", NULL };
    char *e_tmp[] = { "PATH=/bin", "LD_LIBRARY_PATH=/tmp", NULL };
    char *a_ld[] = { "ld-rozos.so", NULL };
    char *a_dt[] = { "dyntest", NULL };
    char *a_shared[] = { "tcc", "-shared", "-o", "/tmp/libsq.so", "/tmp/sq.c", NULL };
    char *a_dyn[] = { "tcc", "-dynamic", "/tmp/dm.c", "-L/tmp", "-lsq", "-o", "/tmp/dynm", NULL };
    char *a_dl[] = { "tcc", "-dynamic", "/tmp/dl.c", "-o", "/tmp/dynl", NULL };
    char *a_dls[] = { "tcc", "/tmp/dl.c", "-o", "/tmp/dynls", NULL };
    char *a_m[] = { "dynm", NULL };
    char *a_l[] = { "dynl", "/tmp/libsq.so", NULL };
    char *a_ldd[] = { "ldd", "/tmp/dynm", NULL };
    char *a_ldds[] = { "ldd", "/bin/ls", NULL };
    pthread_t th;
    void *r = NULL;
    FILE *f;
    int rc;

    check(access("/lib/ld-rozos.so", R_OK) == 0 && access("/usr/lib/libc.so", R_OK) == 0 &&
          access("/usr/lib/librozgfx.so", R_OK) == 0 && access("/usr/lib/librozui.so", R_OK) == 0,
          "shared: /lib/ld-rozos.so and /usr/lib/libc.so, librozgfx.so, librozui.so are installed");
    rc = run_out("/lib/ld-rozos.so", a_ld, e_plain, "/tmp/ldo", buf, sizeof(buf));
    check(rc == 1 && strstr(buf, "rozOS dynamic linker"), "shared: ld-rozos.so run by hand explains itself");
    /* static প্রোগ্রামে __thread (libc auxv থেকে নিজের PT_TLS) আর getauxval */
    check(st_tls == 77 && pthread_create(&th, NULL, st_tls_thread, NULL) == 0 && pthread_join(th, &r) == 0 &&
          (long)r == 1 && st_tls == 77, "shared: __thread in a static program (each thread its own copy)");
    check(getauxval(AT_PAGESZ) == 4096 && getauxval(AT_ENTRY) != 0 && getauxval(AT_RANDOM) != 0 &&
          getauxval(AT_BASE) == 0, "shared: getauxval (AT_PAGESZ, AT_ENTRY, AT_RANDOM; AT_BASE 0 when static)");
    if (access("/usr/lib/rozos-tests/dyntest", X_OK) == 0) {
        rc = run_out("/usr/lib/rozos-tests/dyntest", a_dt, e_plain, "/tmp/dyo", buf, sizeof(buf));
        if (!strstr(buf, "ok, 0 failed")) printf("%s", buf);
        check(rc == 0 && strstr(buf, "dyntest: 14 ok, 0 failed") && strstr(buf, "library destructor ran"),
              "shared: GCC-built dynamic program (TLS, threads, COPY, $ORIGIN, libz/lua/rozgfx/rozui/rozhttp .so, dlopen)");
    }
    if (access("/bin/tcc", X_OK) != 0) {
        check(0, "shared: /bin/tcc is installed");
        return;
    }
    f = fopen("/tmp/sq.c", "w");
    if (f) {
        fputs("#include <stdio.h>\nstatic int ready;\n__attribute__((constructor)) static void init(void) { ready = 1; }\n"
              "int sq_count = 10;\nint square(int x) { sq_count++; return x * x; }\nint sq_ready(void) { return ready; }\n", f);
        fclose(f);
    }
    f = fopen("/tmp/dm.c", "w");
    if (f) {
        fputs("#include <stdio.h>\nint square(int); int sq_ready(void); extern int sq_count;\n"
              "int main(void) { int s = square(7); printf(\"square=%d ready=%d count=%d\\n\", s, sq_ready(), sq_count); return 0; }\n", f);
        fclose(f);
    }
    f = fopen("/tmp/dl.c", "w");
    if (f) {
        fputs("#include <stdio.h>\n#include <dlfcn.h>\nint main(int c, char **v) { void *h = dlopen(v[1], RTLD_NOW);\n"
              "  int (*f)(int); if (!h) { printf(\"dlopen failed: %s\\n\", dlerror()); return 1; }\n"
              "  f = (int (*)(int))dlsym(h, \"square\"); printf(\"plugin %d\\n\", f ? f(9) : -1); return 0; }\n", f);
        fclose(f);
    }
    rc = run_out("/bin/tcc", a_shared, e_plain, "/tmp/tco", buf, sizeof(buf));
    check(rc == 0 && access("/tmp/libsq.so", R_OK) == 0, "shared: tcc -shared makes libsq.so");
    rc = run_out("/bin/tcc", a_dyn, e_plain, "/tmp/tco", buf, sizeof(buf));
    check(rc == 0, "shared: tcc -dynamic links a program with libsq.so");
    rc = run_out("/tmp/dynm", a_m, e_tmp, "/tmp/dmo", buf, sizeof(buf));
    check(rc == 0 && strstr(buf, "square=49 ready=1 count=11"), "shared: the program runs (library constructor, shared data)");
    rc = run_out("/tmp/dynm", a_m, e_plain, "/tmp/dmo", buf, sizeof(buf));
    check(rc == 127 && strstr(buf, "libsq.so: not found"), "shared: a missing library is reported (exit 127)");
    rc = run_out("/bin/ldd", a_ldd, e_tmp, "/tmp/lddo", buf, sizeof(buf));
    check(rc == 0 && strstr(buf, "libsq.so => /tmp/libsq.so") && strstr(buf, "libc.so => /usr/lib/libc.so") &&
          strstr(buf, "/lib/ld-rozos.so"), "shared: ldd lists the libraries and where they are");
    rc = run_out("/bin/ldd", a_ldds, e_plain, "/tmp/lddo", buf, sizeof(buf));
    check(rc == 0 && strstr(buf, "not a dynamic executable"), "shared: ldd on a static program");
    rc = run_out("/bin/tcc", a_dl, e_plain, "/tmp/tco", buf, sizeof(buf));
    if (rc == 0) rc = run_out("/tmp/dynl", a_l, e_plain, "/tmp/dlo", buf, sizeof(buf));
    check(rc == 0 && strstr(buf, "plugin 81"), "shared: dlopen + dlsym of a tcc library");
    rc = run_out("/bin/tcc", a_dls, e_plain, "/tmp/tco", buf, sizeof(buf));
    if (rc == 0) rc = run_out("/tmp/dynls", a_l, e_plain, "/tmp/dlo", buf, sizeof(buf));
    check(rc == 1 && strstr(buf, "statically linked"), "shared: dlopen in a static program says why it fails");
    test_phase38u_share();                       /* ধাপ ৩৮প: লাইব্রেরির পাতা ভাগ */
    test_phase38u_dbg();                         /* ধাপ ৩৮প: rozdbg দিয়ে .so-র ভেতরে */
    test_phase38u_apps();                        /* ধাপ ৩৮প: সিস্টেমের অ্যাপ dynamic */
    test_phase38v_print();                       /* ধাপ ৩৮ফ: Bluetooth প্রিন্টার */
    test_phase38w_printers();                    /* ধাপ ৩৮ব: প্রিন্টারের তালিকা, ড্রাইভার, Print অ্যাপ */
    test_phase38x_dhcp6();                       /* ধাপ ৩৮ভ: DHCPv6 */
    test_phase38y_absvol();                      /* ধাপ ৩৮ম: AVRCP absolute volume */
    test_phase38z_h2e();                         /* ধাপ ৩৮য: WPA3 SAE-H2E */
    test_phase39a_ent();                         /* ধাপ ৩৯ক: WPA2-Enterprise */
    test_phase39b_sign();                        /* ধাপ ৩৯খ: আপডেট/প্যাকেজ তালিকার Ed25519 স্বাক্ষর */
    test_phase39c_rtl8125();                     /* ধাপ ৩৯গ: RTL8125 (2.5G) */
    test_phase39d_mix();                         /* ধাপ ৩৯ঘ: একসাথে একাধিক প্রোগ্রামের শব্দ */
    test_phase39e_jack();                        /* ধাপ ৩৯ঙ: জ্যাক চেনা */
    test_phase39f_heap();                        /* ধাপ ৩৯চ: kernel heap-এর পেজ-মানচিত্র */
    test_phase39g_rollback();                    /* ধাপ ৩৯ছ: আগের সংস্করণে ফেরা */
    test_phase39h_smap();                        /* ধাপ ৩৯জ: SMEP/SMAP */
    test_phase39i_aslr();                        /* ধাপ ৩৯ঝ: ASLR + stack protector */
    test_phase39k_ssp();                         /* ধাপ ৩৯ট: প্রোগ্রামের stack protector */
    test_phase39l_fw();                          /* ধাপ ৩৯ঠ: ফায়ারওয়াল */
    test_phase40u_fwapp();                       /* ধাপ ৪০প: প্রোগ্রামের নিয়ম */
    test_phase40v_fwask();                       /* ধাপ ৪০ব: "অনুমতি দেবেন?" */
    test_phase40x_pie();                         /* ধাপ ৪০ভ: static-pie */
    test_phase40z_input();                       /* ধাপ ৪০য: লেখার সময় মাউস */
    test_phase41a_updbar();                      /* ধাপ ৪১ক: উপরের বারে আপডেট */
    test_phase41d_look();                        /* ধাপ ৪১ঘ: Start-এর লোগো, ওয়ালপেপার */
    test_phase41e_bugs();                        /* ধাপ ৪১ঙ: প্যানিক, ডেটা হারানো, আটকে থাকা */
    test_phase41f_more();                        /* ধাপ ৪১চ/৪১ছ: libc আর কার্নেলের বাকি বাগ */
    test_phase41g_more();                        /* ধাপ ৪১জ: কোড পড়ে পাওয়া বাগ */
    test_phase41i_more();                        /* ধাপ ৪১ঝ */
    test_phase41j_links();                       /* ধাপ ৪১ঞ */
    test_phase41k_more();                        /* ধাপ ৪১ট */
    test_phase41l_modes();                       /* ধাপ ৪১ঠ */
    test_phase40a_mesa();                        /* ধাপ ৪০ক: mesa প্যাকেজ থাকলে */
    test_phase40b_joy();                         /* ধাপ ৪০খ: গেমপ্যাড */
    test_phase40c_spawn();                       /* ধাপ ৪০গ: FD_CLOEXEC, posix_spawn */
    test_phase40d_sigmask();                     /* ধাপ ৪০ঘ: প্রতি থ্রেডের signal mask */
    test_phase40e_bangla();                      /* ধাপ ৪০ঙ: টার্মিনালে বাংলা */
    test_phase40g_fds();                         /* ধাপ ৪০ছ: প্রতি প্রসেসে ২৫৬ fd */
    test_phase40g_scm();                         /* ধাপ ৪০ছ: socketpair, SCM_RIGHTS */
    test_phase40h_memfd();                       /* ধাপ ৪০জ */
    test_phase40h_filemap();
    test_phase40h_eventfd();
    test_phase40h_epoll();
    test_phase40h_misc();
    test_phase40i_chmod();                       /* ধাপ ৪০ঝ: chmod */
    test_phase42n();
    test_phase42n_perm();
    test_phase42o();
    test_phase42p();
    test_phase42q();                             /* ধাপ ৪২থ: WebP */
    test_phase42r();
    test_phase42s();                             /* ধাপ ৪২ধ: অনুমতির জানালা */
    test_phase42u();                             /* ধাপ ৪২প: লগইন পর্দা */
    test_phase42v();                             /* ধাপ ৪২ফ: পুরোনো ফাইল অ্যাকাউন্টে আনা */
    test_phase42w();                             /* ধাপ ৪২w: NASM */
    test_phase42y();                             /* ধাপ ৪২y: xorriso */
    test_phase42aa();                            /* ধাপ ৪২aa: অ্যাকাউন্টের ছবি */
    /* নোট (0.42.36-phase42ak): এখানে আর প্যাচের কোডে "ধাপ ৪২ai/৪২ak/৪২al" = আমাদের ধাপ 42ak (প্যাচ 40a/40b/40c); আমাদের আসল 42ai = gcc-র x bit */
    test_phase42ai();                            /* ধাপ ৪২ai: ইনস্টলের সময় প্রথম অ্যাকাউন্ট */
    test_phase42ak();                            /* ধাপ ৪২ak: ISO-র live ইউজার */
    test_phase42al();                            /* ধাপ ৪২al: মডেল নিজের ফোল্ডারে */
    test_phase42ac();                            /* ধাপ ৪২ac: GCC আর binutils */
    test_phase42aj();                            /* ধাপ ৪২aj: osdev new, make iso */
    test_phase42am();                            /* ধাপ ৪২am: osdev boot */
    test_phase42aq();                            /* ধাপ ৪২aq: FAT-এর সরঞ্জাম (dosfstools, mtools) */
    test_phase42as();                            /* ধাপ ৪২as: glib-এর জন্য rozlibc আর কার্নেল */
    test_phase42at();                            /* ধাপ ৪২at: glib আর pixman প্যাকেজ (gcc দিয়ে) */
    test_phase42aw();                            /* ধাপ ৪২aw: QEMU (Q2) */
    test_phase40j_cref_bn();                     /* ধাপ ৪০ঞ */
    test_phase40j_fionbio();
    test_phase40j_fopen_threads();
    test_phase40k_cref_bn();                     /* ধাপ ৪০ট */
    test_phase40l_cref_bn();                     /* ধাপ ৪০ঠ */
    test_phase40m_lang();                        /* ধাপ ৪০ড */
    test_phase40q_seccomp();                     /* ধাপ ৪০থ */
    test_phase40q_unix();
    test_phase40q_fcache();
    test_phase40r_memory();                      /* ধাপ ৪০দ */
    test_phase40s_atexit();                      /* ধাপ ৪০ধ */
    test_phase40s_rozsh();
    test_phase40t_lazy();                        /* ধাপ ৪০ন */
    test_phase40t_lazy_file();
    test_phase40n_help_bn();                     /* ধাপ ৪০ঢ */
    test_phase40o_help_bn();                     /* ধাপ ৪০ণ */
    test_phase40p_help_bn();                     /* ধাপ ৪০ত */
    test_phase41b_wake();                        /* ধাপ ৪১খ */
    test_phase41c_fork();                        /* ধাপ ৪১গ */
}

/* ধাপ ৩৮ফ: print — ছাপার ছবি (৩৮৪ ডট), প্রিন্টারের বাইট (ESC/POS raster), ভুলে ঠিক বার্তা */
static void test_phase38v_print(void)
{
    static char buf[4096];
    static unsigned char b[16384];
    char *e_plain[] = { "PATH=/bin", NULL };
    char *a_png[] = { "print", "-o", "/tmp/pv.png", "Hello - হ্যালো", NULL };
    char *a_job[] = { "print", "--job", "/tmp/pj.bin", "ABC", NULL };
    char *a_den[] = { "print", "-d", "15", "--job", "/tmp/pk.bin", "ABC", NULL };
    char *a_bad[] = { "print", "-o", "/tmp/pz.png", "/tmp/no-such-picture.png", NULL };
    char *a_bt[] = { "print", "-p", "NoSuchPrinter", "test", NULL };
    int rc, fd, n, rows;
    rc = run_out("/bin/print", a_png, e_plain, "/tmp/po", buf, sizeof(buf));
    fd = open("/tmp/pv.png", O_RDONLY);
    n = fd >= 0 ? (int)read(fd, b, 32) : 0;
    if (fd >= 0) close(fd);
    check(rc == 0 && n >= 24 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G' && (b[16] << 24 | b[17] << 16 | b[18] << 8 | b[19]) == 384,
          "print: -o makes a 384-dot-wide picture of the text (Bangla too)");
    if (rc) printf("%s", buf);
    rc = run_out("/bin/print", a_job, e_plain, "/tmp/po", buf, sizeof(buf));
    fd = open("/tmp/pj.bin", O_RDONLY);
    n = fd >= 0 ? (int)read(fd, b, sizeof(b)) : 0;
    if (fd >= 0) close(fd);
    rows = n >= 10 ? b[8] | b[9] << 8 : 0;
    check(rc == 0 && n >= 14 && b[0] == 0x1B && b[1] == 0x40 && b[2] == 0x1D && b[3] == 0x76 && b[4] == 0x30 && b[5] == 0 &&
          b[6] == 48 && b[7] == 0 && rows > 8 && n == 2 + 8 + rows * 48 + 4 && !memcmp(b + n - 4, "\n\n\n\n", 4),
          "print: --job writes ESC @, GS v 0 raster (48 bytes a line) and paper feed");
    rc = run_out("/bin/print", a_den, e_plain, "/tmp/po", buf, sizeof(buf));
    fd = open("/tmp/pk.bin", O_RDONLY);
    n = fd >= 0 ? (int)read(fd, b, 8) : 0;
    if (fd >= 0) close(fd);
    check(rc == 0 && n >= 6 && b[0] == 0x1D && b[1] == 0x49 && b[2] == 0xF0 && b[3] == 15 && b[4] == 0x1B && b[5] == 0x40,
          "print: -d sets the darkness first");
    rc = run_out("/bin/print", a_bad, e_plain, "/tmp/po", buf, sizeof(buf));
    check(rc != 0 && strstr(buf, "no such picture"), "print: a missing picture is an error, not printed as text");
    rc = run_out("/bin/print", a_bt, e_plain, "/tmp/po", buf, sizeof(buf));
    check(rc != 0 && strstr(buf, "not printed"), "print: without the printer it stops with a message (no hang)");
    if (rc == 0 || !strstr(buf, "not printed")) printf("%s", buf);
    unlink("/tmp/pv.png"); unlink("/tmp/pj.bin"); unlink("/tmp/pk.bin");
}

/* ধাপ ৩৮ব: প্রিন্টারের তালিকা (ROZ_PRINTERS = পরীক্ষার ফাইল, আসল /etc/printers.conf ছোঁয় না), ড্রাইভার, ঘোরানো, Print অ্যাপ */
static void test_phase38w_printers(void)
{
    static char buf[4096];
    static unsigned char b[64];
    char *e_plain[] = { "PATH=/bin", NULL };
    char *e_pc[] = { "PATH=/bin", "ROZ_PRINTERS=/tmp/ptest-printers.conf", NULL };
    char *a_info[] = { "printdrv-escpos-bt", "info", NULL };
    char *a_add[] = { "print", "--add", "Pocket", "escpos-bt", "AA:BB:CC:DD:EE:FF", NULL };
    char *a_add2[] = { "print", "--add", "Other", "escpos-bt", "YHK", NULL };
    char *a_nodrv[] = { "print", "--add", "X", "no-such-driver", "Y", NULL };
    char *a_def[] = { "print", "--default", "Other", NULL };
    char *a_rm[] = { "print", "--remove", "Other", NULL };
    char *a_list[] = { "print", "--list", NULL };
    char *a_txt[] = { "print", "-o", "/tmp/pw1.png", "wide", NULL };
    char *a_rot[] = { "print", "--rotate", "-b", "30", "-o", "/tmp/pw2.png", "/tmp/pw1.png", NULL };
    char *a_bad[] = { "printdrv-escpos-bt", "print", "X", "/tmp/pw1.png", NULL };
    char *a_app[] = { "rozprint", "--version", NULL };
    int rc, rc2, fd, n, h1 = 0, h2 = 0, ok;
    rc = run_out("/bin/printdrv-escpos-bt", a_info, e_plain, "/tmp/po", buf, sizeof(buf));
    check(rc == 0 && strstr(buf, "dots=384") && strstr(buf, "connection=bluetooth"), "print: the escpos-bt driver says its paper width (info)");
    unlink("/tmp/ptest-printers.conf");
    rc = run_out("/bin/print", a_add, e_pc, "/tmp/po", buf, sizeof(buf));
    rc2 = run_out("/bin/print", a_add2, e_pc, "/tmp/po", buf, sizeof(buf));
    ok = rc == 0 && rc2 == 0;
    rc = run_out("/bin/print", a_nodrv, e_pc, "/tmp/po", buf, sizeof(buf));
    ok = ok && rc != 0 && strstr(buf, "no driver");
    rc = run_out("/bin/print", a_list, e_pc, "/tmp/po", buf, sizeof(buf));
    check(ok && rc == 0 && strstr(buf, "* Pocket") && strstr(buf, "  Other") && !strstr(buf, " X "),
          "print: --add puts printers on the list (the first is the default), an unknown driver is refused");
    rc = run_out("/bin/print", a_def, e_pc, "/tmp/po", buf, sizeof(buf));
    rc2 = run_out("/bin/print", a_list, e_pc, "/tmp/po", buf, sizeof(buf));
    ok = rc == 0 && rc2 == 0 && strstr(buf, "* Other");
    rc = run_out("/bin/print", a_rm, e_pc, "/tmp/po", buf, sizeof(buf));
    rc2 = run_out("/bin/print", a_list, e_pc, "/tmp/po", buf, sizeof(buf));
    check(ok && rc == 0 && rc2 == 0 && strstr(buf, "* Pocket") && !strstr(buf, "Other"),
          "print: --default changes the default printer, --remove takes one off");
    unlink("/tmp/ptest-printers.conf");
    rc = run_out("/bin/print", a_txt, e_plain, "/tmp/po", buf, sizeof(buf));
    rc2 = rc == 0 ? run_out("/bin/print", a_rot, e_plain, "/tmp/po", buf, sizeof(buf)) : -1;
    if ((fd = open("/tmp/pw1.png", O_RDONLY)) >= 0) { n = (int)read(fd, b, 24); close(fd); if (n == 24) h1 = b[20] << 24 | b[21] << 16 | b[22] << 8 | b[23]; }
    if ((fd = open("/tmp/pw2.png", O_RDONLY)) >= 0) { n = (int)read(fd, b, 24); close(fd); if (n == 24) h2 = b[20] << 24 | b[21] << 16 | b[22] << 8 | b[23]; }
    check(rc == 0 && rc2 == 0 && h1 > 8 && h2 > h1 * 4, "print: --rotate turns a wide picture along the paper (-b brightness)");
    rc = run_out("/bin/printdrv-escpos-bt", a_bad, e_plain, "/tmp/po", buf, sizeof(buf));
    check(rc != 0 && strstr(buf, "not a 1-bit PBM"), "print: the driver checks its picture (PBM P4) and stops with a message");
    rc = run_out("/bin/rozprint", a_app, e_plain, "/tmp/po", buf, sizeof(buf));
    check(rc == 0 && strstr(buf, "rozprint") && strstr(buf, "(rozOS)") && access("/usr/share/apps/rozprint.app", R_OK) == 0 &&
          access("/usr/share/help/rozprint.txt", R_OK) == 0, "print: the Print app starts (dynamic), is in the menu and has help");
    if (rc != 0) printf("rozprint --version: rc %d: %s\n", rc, buf);
    unlink("/tmp/pw1.png"); unlink("/tmp/pw2.png");
    {   /* ধাপ ৩৮ব-২: Start মেনুর সীমা ২৫৬ — সব .app (Print-সহ) জায়গা পায়, ভরলে লগে বলে */
        static char wm[65536];
        const char *needle = "Start menu is full (%d apps)";
        size_t nl = strlen(needle);
        int napp = 0, found = 0, carry = 0;
        DIR *ad = opendir("/usr/share/apps");
        struct dirent *ae;
        while (ad && (ae = readdir(ad)) != NULL) {
            size_t L = strlen(ae->d_name);
            if (L > 4 && !strcmp(ae->d_name + L - 4, ".app")) napp++;
        }
        if (ad) closedir(ad);
        if ((fd = open("/bin/rozwm", O_RDONLY)) >= 0) {
            for (;;) {                                   /* বাইনারিতে খোঁজা (NUL পেরিয়ে) */
                int r = (int)read(fd, wm + carry, sizeof(wm) - (size_t)carry), k;
                if (r <= 0) break;
                r += carry;
                for (k = 0; k + (int)nl <= r && !found; k++) if (!memcmp(wm + k, needle, nl)) found = 1;
                carry = r >= (int)nl ? (int)nl - 1 : r;
                memmove(wm, wm + r - carry, (size_t)carry);
            }
            close(fd);
        }
        check(found && napp > 40 && napp <= 256, "desktop: the Start menu takes up to 256 apps (Print is not dropped)");
    }
}

/* ধাপ ৩৮প: ডেস্কটপ অ্যাপ dynamic (libc/rozui/rozgfx .so), মেরামতের প্রোগ্রাম static */
static void test_phase38u_apps(void)
{
    static char buf[4096];
    static const char *const dyn[] = { "gcalc", "files", "notepad", "paint", "settings", "code", "hwinfo", "snake" };
    char *e_plain[] = { "PATH=/bin", NULL };
    char *a_ver[] = { "x", "--version", NULL };
    char *a_ldd[] = { "ldd", "/bin/files", NULL };
    char *a_ldds[] = { "ldd", "/bin/rozsh", NULL };
    char path[64];
    int i, rc, ok = 1;
    for (i = 0; i < (int)(sizeof(dyn) / sizeof(dyn[0])); i++) {
        snprintf(path, sizeof(path), "/bin/%s", dyn[i]);
        a_ver[0] = (char *)dyn[i];
        rc = run_out(path, a_ver, e_plain, "/tmp/vo", buf, sizeof(buf));
        if (rc != 0 || !strstr(buf, "(rozOS)")) { printf("%s --version: rc %d: %s\n", dyn[i], rc, buf); ok = 0; }
    }
    check(ok, "dynamic apps: calculator, Files, Notepad, Paint, Settings, Code, hwinfo, snake start (--version)");
    rc = run_out("/bin/ldd", a_ldd, e_plain, "/tmp/lddo", buf, sizeof(buf));
    check(rc == 0 && strstr(buf, "librozui.so => /usr/lib/librozui.so") && strstr(buf, "libc.so => /usr/lib/libc.so"),
          "dynamic apps: Files uses librozui.so and libc.so from /usr/lib");
    rc = run_out("/bin/ldd", a_ldds, e_plain, "/tmp/lddo", buf, sizeof(buf));
    check(rc == 0 && strstr(buf, "not a dynamic executable"), "dynamic apps: the shell stays static (repair works without libraries)");
}

/* ধাপ ৩৮প: ফাইলের শুধু-পড়ার পাতা সব প্রসেসে একই (kernel fcache) — একই ফাইল দুবার mmap = একই পাতা (RAM একবার),
 * লিখলে শুধু নিজের কপি, fork-এর সন্তান আলাদা, ফাইল বদলালে নতুন ম্যাপে নতুন লেখা */
static void test_phase38u_share(void)
{
    static char pat[3 * 4096], chk[3 * 4096];
    struct sysinfo s0, s1, s2, s3;
    unsigned char *a, *b, *c, *l1, *l2;
    int fd, i, ok, pid, st = 0;
    long lsz;
    for (i = 0; i < (int)sizeof(pat); i++) pat[i] = (char)('A' + i % 23);
    fd = open("/tmp/fc.bin", O_RDWR | O_CREAT | O_TRUNC, 0644);
    ok = fd >= 0 && write(fd, pat, sizeof(pat)) == (ssize_t)sizeof(pat);
    sysinfo(&s0);
    a = ok ? mmap(NULL, sizeof(pat), PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    sysinfo(&s1);
    b = ok ? mmap(NULL, sizeof(pat), PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    sysinfo(&s2);
    ok = a != MAP_FAILED && b != MAP_FAILED && !memcmp(a, pat, sizeof(pat)) && !memcmp(b, pat, sizeof(pat));
    check(ok, "page sharing: a read-only private mmap of a file shows its contents (twice)");
    check(ok && s1.sharedram >= s0.sharedram + sizeof(pat) && s2.sharedram < s1.sharedram + sizeof(pat),
          "page sharing: the second mapping uses the same pages (sysinfo sharedram does not grow)");
    if (!ok) { if (fd >= 0) close(fd); return; }
    /* লেখা: mprotect দিয়ে লেখা চালু করে b-তে লিখলে a আর ফাইল বদলায় না */
    ok = mprotect(b, 4096, PROT_READ | PROT_WRITE) == 0;
    if (ok) b[10] = 'z';
    ok = ok && a[10] == (unsigned char)pat[10] && b[10] == 'z' && pread(fd, chk, 16, 0) == 16 && chk[10] == pat[10];
    check(ok, "page sharing: writing after mprotect makes a private copy (other mapping and the file stay)");
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        int good = a[4100] == (unsigned char)pat[4100];
        if (mprotect(a + 4096, 4096, PROT_READ | PROT_WRITE) == 0) a[4100] = '#';
        _exit(good && a[4100] == '#' ? 0 : 1);
    }
    ok = pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0 && a[4100] == (unsigned char)pat[4100];
    check(ok, "page sharing: a forked child sees the pages and its write stays its own");
    /* ফাইল বদলালে: পুরোনো ম্যাপে পুরোনো লেখা, নতুন ম্যাপে নতুন */
    ok = pwrite(fd, "NEW!", 4, 8192) == 4;
    c = ok ? mmap(NULL, sizeof(pat), PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    ok = ok && c != MAP_FAILED && !memcmp(c + 8192, "NEW!", 4) && a[8192] == (unsigned char)pat[8192];
    check(ok, "page sharing: after the file changes, a new mapping sees the new contents");
    munmap(a, sizeof(pat));
    munmap(b, sizeof(pat));
    if (c != MAP_FAILED) munmap(c, sizeof(pat));
    close(fd);
    sysinfo(&s3);
    check(s3.sharedram + sizeof(pat) <= s2.sharedram + 4096,
          "page sharing: the pages are freed when nobody maps the file any more");
    unlink("/tmp/fc.bin");
    /* আসল লাইব্রেরি: libc.so-র শুরু দুবার — একই লেখা, ফাইলের সাথে মেলে */
    fd = open("/usr/lib/libc.so", O_RDONLY);
    lsz = fd >= 0 ? lseek(fd, 0, SEEK_END) : 0;
    if (lsz > 65536) lsz = 65536;
    lsz &= ~4095L;
    l1 = lsz > 0 ? mmap(NULL, (size_t)lsz, PROT_READ | PROT_EXEC, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    l2 = lsz > 0 ? mmap(NULL, (size_t)lsz, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    ok = l1 != MAP_FAILED && l2 != MAP_FAILED && !memcmp(l1, l2, (size_t)lsz) && l1[0] == 0x7f && l1[1] == 'E' &&
         pread(fd, chk, 4096, 4096) == 4096 && !memcmp(l1 + 4096, chk, 4096);
    check(ok, "page sharing: libc.so mapped twice (code pages, same as the file)");
    if (l1 != MAP_FAILED) munmap(l1, (size_t)lsz);
    if (l2 != MAP_FAILED) munmap(l2, (size_t)lsz);
    if (fd >= 0) close(fd);
    sysinfo(&s0);
    check(s0.sharedram >= 16 * 4096, "page sharing: running programs' code is shared too (sysinfo sharedram)");
}

/* ধাপ ৩৮প: rozdbg — নিজের .so-র ভেতরে: আগে থেকে (pending) breakpoint, step দিয়ে ঢোকা, call stack, info shared */
static void test_phase38u_dbg(void)
{
    static char buf[8192];
    char *a_lib[] = { "tcc", "-g", "-shared", "-o", "/tmp/libsqg.so", "/tmp/sqg.c", NULL };
    char *a_prg[] = { "tcc", "-g", "-dynamic", "/tmp/dmg.c", "-L/tmp", "-lsqg", "-o", "/tmp/dmg", NULL };
    char *e_plain[] = { "PATH=/bin", NULL };
    FILE *f;
    int rc, fd;
    ssize_t n;
    if (access("/bin/rozdbg", X_OK) != 0) { check(0, "rozdbg .so: /bin/rozdbg is installed"); return; }
    f = fopen("/tmp/sqg.c", "w");
    if (f) {
        fputs("int sq_count = 10;\nint square(int x)\n{\n    int r = x * x;\n    sq_count++;\n    return r;\n}\n", f);
        fclose(f);
    }
    f = fopen("/tmp/dmg.c", "w");
    if (f) {
        fputs("#include <stdio.h>\nint square(int);\nint main(void)\n{\n    int a = 6;\n    int b = square(a);\n"
              "    printf(\"b = %d\\n\", b);\n    return 0;\n}\n", f);
        fclose(f);
    }
    rc = run_out("/bin/tcc", a_lib, e_plain, "/tmp/tco", buf, sizeof(buf));
    if (rc == 0) rc = run_out("/bin/tcc", a_prg, e_plain, "/tmp/tco", buf, sizeof(buf));
    check(rc == 0, "rozdbg .so: tcc -g builds a library and a program that uses it");
    if (rc != 0) return;
    setenv("LD_LIBRARY_PATH", "/tmp", 1);
    /* ১: লাইব্রেরি লোডের আগেই breakpoint (pending), call stack, info shared */
    f = fopen("/tmp/dbgc", "w");
    if (f) { fputs("break square\nrun\nbt\nnext\nprint r\ninfo shared\ncontinue\nquit\n", f); fclose(f); }
    system("/bin/rozdbg /tmp/dmg < /tmp/dbgc > /tmp/dbgo 2>&1");
    fd = open("/tmp/dbgo", O_RDONLY);
    n = fd >= 0 ? read(fd, buf, sizeof(buf) - 1) : 0;
    if (fd >= 0) close(fd);
    buf[n > 0 ? n : 0] = '\0';
    check(strstr(buf, "Breakpoint 1 (square) pending") && strstr(buf, "Breakpoint 1 is now set at"),
          "rozdbg .so: a breakpoint in a library waits (pending) and is set when the library loads");
    check(strstr(buf, "Breakpoint 1, square () at sqg.c:4") != NULL, "rozdbg .so: stops inside the library function");
    check(strstr(buf, "#1  main () at dmg.c:6") != NULL, "rozdbg .so: call stack goes from the library back to main");
    check(strstr(buf, "r = (int) 36") && strstr(buf, "/tmp/libsqg.so") && strstr(buf, "/usr/lib/libc.so"),
          "rozdbg .so: next and print inside the library, info shared lists the libraries");
    check(strstr(buf, "b = 36") && strstr(buf, "[Program exited with code 0]"), "rozdbg .so: continue runs to the end");
    if (!strstr(buf, "[Program exited with code 0]")) printf("%s", buf);
    /* ২: step দিয়ে main থেকে লাইব্রেরির ফাংশনে ঢোকা (PLT পেরিয়ে), finish দিয়ে ফেরা, printf (debug তথ্য নেই) পেরোনো */
    f = fopen("/tmp/dbgc", "w");
    if (f) { fputs("break dmg.c:6\nrun\nstep\nfinish\nnext\nstep\ncontinue\nquit\n", f); fclose(f); }
    system("/bin/rozdbg /tmp/dmg < /tmp/dbgc > /tmp/dbgo 2>&1");
    fd = open("/tmp/dbgo", O_RDONLY);
    n = fd >= 0 ? read(fd, buf, sizeof(buf) - 1) : 0;
    if (fd >= 0) close(fd);
    buf[n > 0 ? n : 0] = '\0';
    check(strstr(buf, "square () at sqg.c:4") && strstr(buf, "value returned in rax: 36"),
          "rozdbg .so: step goes into the library function, finish comes back with the value");
    check(strstr(buf, "main () at dmg.c:8") && strstr(buf, "[Program exited with code 0]"),
          "rozdbg .so: step over printf (a library without debug information) stays in main");
    if (!strstr(buf, "main () at dmg.c:8")) printf("%s", buf);
    unsetenv("LD_LIBRARY_PATH");
}

/* ধাপ ৩৮ত: ptrace — int3-এ থামা, রেজিস্টার, PEEK/POKE (fork-এর ভাগ করা পেজে মা বদলায় না),
 * single-step, CONT, execve-র পরে থামা, অন্যের প্রসেস ধরা যায় না */
static volatile long pt_var = 5;
static int pt_dummy(int x) { return x * 3 + 1; }

static void test_phase38p(void)
{
    struct user_regs_struct r1, r2;
    siginfo_t si;
    int st = 0, ok;
    long v, code0;
    pid_t pid = fork();
    if (pid == 0) {
        ptrace(PTRACE_TRACEME, 0, 0, 0);
        __asm__ __volatile__("int3");
        _exit((int)pt_var);
    }
    ok = pid > 0 && waitpid(pid, &st, 0) == pid && WIFSTOPPED(st) && WSTOPSIG(st) == SIGTRAP;
    check(ok, "ptrace: child stops at int3 with SIGTRAP");
    if (!ok) { if (pid > 0) { kill(pid, SIGKILL); waitpid(pid, &st, 0); } return; }
    memset(&si, 0, sizeof(si));
    check(ptrace(PTRACE_GETREGS, pid, 0, &r1) == 0 && r1.rip > 0x400000 &&
          ptrace(PTRACE_GETSIGINFO, pid, 0, &si) == 0 && si.si_code == TRAP_BRKPT, "ptrace: GETREGS and GETSIGINFO (TRAP_BRKPT)");
    errno = 0;
    v = ptrace(PTRACE_PEEKDATA, pid, (void *)&pt_var, 0);
    check(v == 5 && errno == 0 && ptrace(PTRACE_POKEDATA, pid, (void *)&pt_var, (void *)42L) == 0 && pt_var == 5,
          "ptrace: PEEKDATA/POKEDATA (the parent's copy stays)");
    code0 = *(volatile long *)(void *)pt_dummy;
    errno = 0;
    v = ptrace(PTRACE_PEEKTEXT, pid, (void *)pt_dummy, 0);
    check(v == code0 && ptrace(PTRACE_POKETEXT, pid, (void *)pt_dummy, (void *)(code0 ^ 0xFF)) == 0 &&
          ptrace(PTRACE_PEEKTEXT, pid, (void *)pt_dummy, 0) == (code0 ^ 0xFF) &&
          *(volatile long *)(void *)pt_dummy == code0 && pt_dummy(2) == 7,
          "ptrace: POKETEXT into shared code makes a private copy");
    ptrace(PTRACE_POKETEXT, pid, (void *)pt_dummy, (void *)code0);
    memset(&si, 0, sizeof(si));
    ok = ptrace(PTRACE_SINGLESTEP, pid, 0, 0) == 0 && waitpid(pid, &st, 0) == pid && WIFSTOPPED(st) &&
         WSTOPSIG(st) == SIGTRAP && ptrace(PTRACE_GETSIGINFO, pid, 0, &si) == 0 && si.si_code == TRAP_TRACE &&
         ptrace(PTRACE_GETREGS, pid, 0, &r2) == 0 && r2.rip != r1.rip;
    check(ok, "ptrace: SINGLESTEP moves one instruction (TRAP_TRACE)");
    ok = ptrace(PTRACE_CONT, pid, 0, 0) == 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 42;
    check(ok, "ptrace: CONT, the child sees the poked value (exit 42)");
    if (!ok) { kill(pid, SIGKILL); waitpid(pid, &st, 0); }
    pid = fork();
    if (pid == 0) {
        char *a[] = { "hello", NULL };
        ptrace(PTRACE_TRACEME, 0, 0, 0);
        execv("/bin/hello", a);
        _exit(99);
    }
    ok = pid > 0 && waitpid(pid, &st, 0) == pid && WIFSTOPPED(st) && WSTOPSIG(st) == SIGTRAP &&
         ptrace(PTRACE_GETREGS, pid, 0, &r1) == 0 && ptrace(PTRACE_CONT, pid, 0, 0) == 0 &&
         waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 7;
    check(ok, "ptrace: stops after execve, then runs the new program");
    if (!ok && pid > 0) { kill(pid, SIGKILL); waitpid(pid, &st, 0); }
    errno = 0;
    check(ptrace(PTRACE_ATTACH, 1, 0, 0) == -1 && errno == EPERM, "ptrace: cannot attach to a process that is not our child");
}

/* ধাপ ৩৮ঢ: Hardware Information — নিজের self-test (বানানো SMBIOS/EDID সহ), তালিকা আর লাইসেন্স,
 * /dev/smbios-এর entry point (QEMU-র SeaBIOS/OVMF দেয়), usbports */
static void test_phase38n(void)
{
    char *argv[] = { "hwinfo", "-T", NULL }, buf[64], kb[4096];
    int st = 0, fd;
    long n;
    check(run("/bin/hwinfo", argv, &st) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0, "hwinfo: self-test (parsers, firmware tables, no serial numbers)");
    check(access("/usr/share/hwinfo/pci.ids", R_OK) == 0 && access("/usr/share/hwinfo/usb.ids", R_OK) == 0 &&
          access("/usr/share/hwinfo/LICENSES.txt", R_OK) == 0, "hwinfo: name lists and their licence are installed");
    fd = open("/dev/smbios", O_RDONLY);
    n = fd >= 0 ? read(fd, buf, sizeof(buf)) : -1;
    if (fd >= 0) close(fd);
    check(n >= 36 && (!memcmp(buf, "_SM_", 4) || !memcmp(buf, "_SM3_", 5)), "/dev/smbios: the firmware's SMBIOS table");
    n = rozos_kcmd("usbports", kb, sizeof(kb) - 1);
    check(n >= 0, "kmon usbports answers");
}

/* ধাপ ৩৭ক: `NAME --version` (libc + appver.o) আর version কমান্ড */
static void test_phase37a(void)
{
    char buf[160], rel[80];
    struct utsname u;
    FILE *f;
    snprintf(rel, sizeof(rel), "%s", uname(&u) == 0 ? u.release : "?");
    buf[0] = '\0';
    f = popen("/bin/uname --version", "r");
    if (f) { if (!fgets(buf, sizeof(buf), f)) buf[0] = '\0'; pclose(f); }
    check(!strncmp(buf, "uname ", 6) && strstr(buf, rel) && strstr(buf, "(rozOS)"), "--version: uname --version says the rozOS version");
    buf[0] = '\0';
    f = popen("/bin/version files", "r");
    if (f) { if (!fgets(buf, sizeof(buf), f)) buf[0] = '\0'; pclose(f); }
    check(strstr(buf, "files") && strstr(buf, rel), "version: version files names the rozOS version");
    buf[0] = '\0';
    f = popen("/bin/uname -a", "r");                 /* সাধারণ আর্গুমেন্ট আগের মতো (--version শুধু একা হলে) */
    if (f) { if (!fgets(buf, sizeof(buf), f)) buf[0] = '\0'; pclose(f); }
    check(!strncmp(buf, "rozOS", 5), "--version: other arguments work as before (uname -a)");
}

/* ধাপ ৩৭খ: rozai — মডেলের তালিকা আছে, rozai models চলে (ইঞ্জিন/মডেল ছাড়াও) */
static void test_phase37b(void)
{
    char buf[256];
    int found = 0;
    FILE *f;
    check(access("/usr/share/rozai/models.txt", R_OK) == 0 && access("/usr/include/rozai.h", R_OK) == 0,
          "rozai: model list and rozai.h are installed");
    f = popen("/bin/rozai models", "r");
    while (f && fgets(buf, sizeof(buf), f)) if (strstr(buf, "gemma3-4b")) found = 1;
    if (f) pclose(f);
    check(found, "rozai: rozai models lists gemma3-4b");
    check(access("/bin/rozaichat", X_OK) == 0 && access("/usr/share/apps/rozai.app", R_OK) == 0,
          "rozai: the rozAI window is installed (Start > Tools)");
}

/* ধাপ ৩৭ঘ: অর্থ দিয়ে খোঁজা — খোঁজার মডেল তালিকায়, help পাতা আছে */
static void test_phase37d(void)
{
    char buf[512];
    int found = 0;
    FILE *f = popen("/bin/rozai models", "r");
    while (f && fgets(buf, sizeof(buf), f)) if (strstr(buf, "embeddinggemma")) found = 1;
    if (f) pclose(f);
    check(found, "rozsearch: rozai models lists the search model (embeddinggemma)");
    check(access("/usr/share/help/rozsearch.txt", R_OK) == 0, "rozsearch: help page is installed");
    /* ধাপ ৩৭ঙ: OCR-এর help পাতা আর rozai_ocr-এর ঘোষণা */
    {
        FILE *h = fopen("/usr/include/rozai.h", "r");
        char l[256];
        int got = 0;
        while (h && fgets(l, sizeof(l), h)) if (strstr(l, "rozai_ocr")) got = 1;
        if (h) fclose(h);
        check(access("/usr/share/help/rozocr.txt", R_OK) == 0 && got, "rozocr: help page and rozai_ocr() are installed");
    }
    check(access("/usr/share/help/faceswap.txt", R_OK) == 0, "faceswap: help page is installed");   /* ধাপ ৩৭চ */
    check(access("/usr/share/help/sdk.txt", R_OK) == 0, "sdk: help page is installed");   /* ধাপ ৩৭ঝ */
}

/* ধাপ ৪১ধ: journal-এর ডাক — ডিস্কে কিছু বদলায় না এমন পথগুলো */
static void test_journal(void)
{
    static char m[8192];
    char dev[64] = "", path[256], fs[32], *p;
    long r = -1, e2 = 0;
    check(access("/bin/journal", X_OK) == 0 && access("/usr/share/help/journal.txt", R_OK) == 0, "journal: command and help page are installed");
    errno = 0;
    check(rozos_diskctl(ROZOS_DISK_JOURNAL_ADD, "nosuchdisk", NULL, 0) == -1 && errno == ENODEV, "journal: adding to a missing disk gives ENODEV");
    if (rozos_mounts(m, sizeof(m)) < 0) return;
    for (p = m; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
        if (sscanf(p, "%63s %255s %31s", dev, path, fs) == 3 && !strcmp(path, "/") && !strcmp(fs, "ext2")) break;
    if (!p || !*p) return;                              /* root ext2 নয় (live ISO) */
    r = rozos_diskctl(ROZOS_DISK_JOURNAL, dev, NULL, 0);
    errno = 0;
    if (r > 0) e2 = rozos_diskctl(ROZOS_DISK_JOURNAL_ADD, dev, NULL, 0) == -1 && errno == EEXIST;
    else if (r == 0) e2 = rozos_diskctl(ROZOS_DISK_JOURNAL_REMOVE, dev, NULL, 0) == -1 && errno == ENOENT;
    check(r >= 0 && e2, "journal: state of / is known, a second add (or a remove without one) is refused");
    errno = 0;
    check(rozos_diskctl(ROZOS_DISK_MKEXT2, dev, "x", ROZOS_MKEXT2_JOURNAL) == -1, "journal: formatting the running / is refused");
}

/* ধাপ ৪১ভ: ফোন (MTP) — লাইব্রেরি নকল ফোন দিয়ে; আসল ফোন লাগানো থাকলে শুধু /dev/mtp0-র ভুল ব্যবহার ফেরানো */
static void test_phone(void)
{
    static char out[4096];
    char *t[] = { "/bin/phone", "-T", NULL }, *i[] = { "/bin/phone", "info", NULL };
    int st = -1, fd;
    check(access("/bin/phone", X_OK) == 0 && access("/usr/share/help/phone.txt", R_OK) == 0, "phone: command and help page are installed");
    run_capture(t, out, sizeof(out), &st);
    check(st == 0 && strstr(out, " 0 failed"), "phone: the MTP library works with a test phone (lists, copies, stops, damaged answers)");
    fd = open("/dev/mtp0", O_RDWR);
    if (fd < 0) {
        st = 0;
        run_capture(i, out, sizeof(out), &st);
        check(st != 0, "phone: without a phone it says so and fails");
    } else {
        check(pwrite(fd, out, 3, 0x100) == -1 && errno == EINVAL && pread(fd, out, 100, 50) == -1 && errno == EINVAL, "phone: /dev/mtp0 refuses wrong requests");
        close(fd);
    }
}

/* ডিস্কে কিছু বদলায় না: ভুল নাম আর ext2 নয় এমন ডিস্ক */
static void test_growfs(void)
{
    static char m[8192];
    char dev[64], path[256], fs[32], *p;
    check(access("/bin/growfs", X_OK) == 0 && access("/usr/share/help/growfs.txt", R_OK) == 0, "growfs: command and help page are installed");
    errno = 0;
    check(rozos_diskctl(ROZOS_DISK_GROW, "nosuchdisk", NULL, 0) == -1 && errno == ENODEV, "growfs: a missing disk gives ENODEV");
    if (rozos_mounts(m, sizeof(m)) < 0) return;
    for (p = m; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
        if (sscanf(p, "%63s %255s %31s", dev, path, fs) == 3 && !strcmp(path, "/boot") && !strncmp(fs, "fat", 3)) {
            errno = 0;
            check(rozos_diskctl(ROZOS_DISK_GROW, !strncmp(dev, "/dev/", 5) ? dev + 5 : dev, NULL, 0) == -1 && errno == ENXIO, "growfs: a disk that is not ext2 is refused");
            break;
        }
}

/* ধাপ ৪২জ: FAT-এ (/boot) খোলা ফাইল মুছলে বা তার নামে অন্য ফাইল বসালে, পুরোনো fd-তে লেখা নতুন ফাইলের এন্ট্রি
 * বদলাত — নতুন ফাইলের ডেটা হারাত। how: 0 = মোছা, 1 = rename দিয়ে বদলানো */
/* ডিস্কের নিজের এন্ট্রিতে (name = ৮.৩ নাম) আকার; -1 = পাওয়া যায়নি। stat() কার্নেলের মনে রাখা ঠিক আকারটাই দেয়,
 * ডিস্কেরটা ভুল হলেও — তাই সরাসরি পার্টিশন থেকে পড়া */
static long fat_disk_size(const char *dev, const char *name)
{
    static unsigned char b[65536];
    char path[80];
    long size = -1;
    ssize_t n, i;
    int fd;
    snprintf(path, sizeof(path), "%s%s", !strncmp(dev, "/dev/", 5) ? "" : "/dev/", dev);
    fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    while (size < 0 && (n = read(fd, b, sizeof(b))) > 0)
        for (i = 0; i + 32 <= n; i += 32)
            if (!memcmp(b + i, name, 11) && b[i + 11] == 0x20) {
                size = (long)(b[i + 28] | b[i + 29] << 8 | b[i + 30] << 16);
                break;
            }
    close(fd);
    return size;
}
static int fat_open_gone(const char *dev, int how)
{
    static const char *a = "/boot/fatgone1", *b = "/boot/fatgone2";
    static char w[5000], r[5001];
    const char *n = how ? a : b;
    struct timespec ts[2] = { { 1000000000, 0 }, { 1000000000, 0 } };
    struct stat st;
    int fo, fn, i, bad = 0;
    unlink(a);
    unlink(b);
    fo = open(a, O_CREAT | O_RDWR, 0644);
    if (fo < 0) return -1;
    memset(w, 'O', sizeof(w));
    if (write(fo, w, sizeof(w)) != (ssize_t)sizeof(w)) bad |= 1;
    if (!how && unlink(a) < 0) bad |= 2;
    memset(w, 'N', sizeof(w));
    fn = open(b, O_CREAT | O_RDWR, 0644);
    if (fn < 0 || write(fn, w, sizeof(w)) != (ssize_t)sizeof(w)) bad |= 1;
    if (fn >= 0) close(fn);
    if (how && rename(b, a) < 0) bad |= 2;
    if (write(fo, "x", 1) != 1 || pread(fo, r, 2, 4999) != 2 || r[0] != 'O' || r[1] != 'x') bad |= 4;   /* পুরোনোটা চলে */
    if (futimens(fo, ts) < 0 || ftruncate(fo, 0) < 0) bad |= 4;
    close(fo);
    if (fat_disk_size(dev, how ? "FATGONE1   " : "FATGONE2   ") != 5000) bad |= 16;
    if (stat(n, &st) < 0 || st.st_size != 5000 || st.st_mtime < 1100000000) bad |= 8;
    fn = open(n, O_RDONLY);
    if (fn < 0 || read(fn, r, sizeof(r)) != 5000) bad |= 8;
    else for (i = 0; i < 5000; i++) if (r[i] != 'N') bad |= 8;
    if (fn >= 0) close(fn);
    unlink(a);
    unlink(b);
    return bad;
}
static void test_fat_open_gone(void)
{
    static char m[8192];
    char dev[64], path[256], fs[32], *p;
    if (rozos_mounts(m, sizeof(m)) < 0) return;
    for (p = m; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
        if (sscanf(p, "%63s %255s %31s", dev, path, fs) == 3 && !strcmp(path, "/boot") && !strncmp(fs, "fat", 3)) {
            int r = fat_open_gone(dev, 0);
            if (r < 0) return;                       /* /boot শুধু-পড়া */
            check(r == 0, "fat: writing to a deleted open file leaves the new file alone");
            check(fat_open_gone(dev, 1) == 0, "fat: writing to a replaced open file leaves the new file alone");
            return;
        }
}

static void test_phase36a(void)
{
    struct stat st;
    check(access("/bin/wifi", X_OK) == 0 && access("/bin/rozwifid", X_OK) == 0, "wifi: /bin/wifi and /bin/rozwifid are installed");
    check(stat("/lib/firmware/rtlwifi/rtl8188eufw.bin", &st) == 0 && st.st_size == 13904, "wifi: RTL8188EU firmware is in /lib/firmware/rtlwifi");
    check(stat("/lib/firmware/rtlwifi/rtl8188fufw.bin", &st) == 0 && st.st_size == 21020, "wifi: RTL8188FU firmware is in /lib/firmware/rtlwifi");   /* ৪২ঠ */
}

/* ধাপ ৪২ঝ: একই ফাইল দুজন পড়ছে, একজন বারবার পুরো ব্লক লিখছে আর মাঝে মাঝে ছোট করছে — পড়া ব্লকে আধা-পুরোনো আধা-নতুন ডেটা
 * থাকা চলবে না (পাঠকরা এখন mount-এর lock ছাড়া কপি করে) */
static int share_check(int fd, double end, int k)
{
    unsigned char b[4096];
    int n, i, bad = 0;
    while (f41_now() < end)
        for (i = 0; i < 32; i++) {
            n = (int)pread(fd, b, sizeof(b), (off_t)(k++ % 8) * 4096);
            if (n < 0 || (n > 0 && (b[0] != b[n - 1] || b[0] != b[n / 2] || memcmp(b, b + 1, (size_t)n - 1)))) bad = 1;
        }
    return bad;
}
static void test_share_read(void)
{
    static unsigned char b[4096];
    const char *f = "/home/.st-share";
    int fd = open(f, O_CREAT | O_RDWR | O_TRUNC, 0644), i, st, bad = 0;
    double end = f41_now() + 0.7;
    pid_t c[2];
    if (fd < 0) return;
    for (i = 0; i < 2; i++) if ((c[i] = fork()) == 0) _exit(share_check(fd, end, i * 3));
    for (i = 0; f41_now() < end; i++) {
        memset(b, 1 + i % 200, sizeof(b));
        if (pwrite(fd, b, sizeof(b), (off_t)(i % 8) * 4096) != (ssize_t)sizeof(b)) bad = 1;
        if (i % 50 == 49 && ftruncate(fd, 8192) < 0) bad = 1;
    }
    for (i = 0; i < 2; i++) if (c[i] < 0 || waitpid(c[i], &st, 0) != c[i] || !WIFEXITED(st) || WEXITSTATUS(st)) bad = 1;
    close(fd);
    unlink(f);
    check(!bad, "ext2: many readers of a file while it is written never see a half-written block");
}

/* ধাপ ৩৬খ–ঘ: কার্নেলের wlan0 (/dev/wlan0, netinfo-তে driver "wifi"), Settings-এর WiFi পাতার জন্য autostart */
static void test_phase36b(void)
{
    struct rozos_netinfo ni;
    int i, found = 0;
    check(access("/dev/wlan0", F_OK) == 0, "wifi: /dev/wlan0 exists (kernel wlan0 for rozwifid)");
    for (i = 0; rozos_netinfo(i, &ni) == 0; i++)
        if (!strcmp(ni.name, "wlan0") && !strcmp(ni.driver, "wifi")) found = 1;
    check(found, "wifi: netinfo lists wlan0 (driver wifi)");
    check(access("/usr/share/autostart/rozwifid.app", F_OK) == 0, "wifi: rozwifid starts with the desktop (autostart)");
    /* ধাপ ৪১ষ: ফোনের USB tethering-এর usb0 — ফোন ছাড়া link down, আর তখন ডিফল্ট পথ নয় */
    for (i = 0, found = 0; rozos_netinfo(i, &ni) == 0; i++)
        if (!strcmp(ni.name, "usb0") && !strcmp(ni.driver, "usb-net")) found = 1;
    check(found, "usb network: netinfo lists usb0 (driver usb-net)");
}
