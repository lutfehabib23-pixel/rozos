/* rozOS — /bin/smpstress [থ্রেড] [রাউন্ড]: ধাপ ৩৪ঙ-১ — SMP কার্নেলের চাপ-পরীক্ষা
 *
 * কার্নেল যত বেশি কোরে একসাথে চলবে (৩৪ঙ-২ থেকে), তত বেশি জায়গায় দুই কোর একই জিনিস একসাথে
 * ছুঁতে পারে। এই প্রোগ্রাম একসাথে অনেক থ্রেডে কার্নেলের প্রধান পথগুলো চালায়, আর প্রতিটি
 * ফল মিলিয়ে দেখে (হারানো/ভুল বাইট, ভুল গোনা = কোথাও lock নেই):
 *
 *   mutex   pthread_mutex-এ একটা গোনা (futex)        মোট = থ্রেড × রাউন্ড × 1000
 *   cond    pthread_cond-এ উৎপাদক/ভোক্তা সারি       সব সংখ্যা একবার করে, যোগফল মেলে
 *   pipe    pipe দিয়ে ক্রমিক সংখ্যা               ক্রম আর যোগফল মেলে
 *   file    নিজের ফাইলে নকশা লিখে আবার পড়া         প্রতিটি বাইট মেলে
 *   mmap    বেনামি মেমরি নিয়ে নকশা, ছাড়া          প্রতিটি শব্দ মেলে
 *   fork    fork + সন্তান নিজের হিসাব করে exit     exit কোড মেলে
 *   unix    AF_UNIX socket-এ echo                  পাঠানো = ফেরত
 *
 *   smpstress          থ্রেড = কোর × 2 (সর্বোচ্চ ১৬), রাউন্ড = 20
 *   smpstress 16 50
 * ফেরত: 0 = সব ঠিক, 1 = কোনো ভুল (শেষে "FAIL" লাইন)। নিজের ফাইল/socket নিজেই মোছে।
 */

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/un.h>

#define MAXT 16              /* প্রতি থ্রেডে ৪টা পর্যন্ত fd, একটা প্রসেসে ৬৪ — বেশি দিলে EMFILE (ভুল নয়, সীমা) */

static int nthreads, rounds;
static volatile int failures;
static pthread_mutex_t fail_lock = PTHREAD_MUTEX_INITIALIZER;

static void fail(const char *test, int tid, const char *what, long a, long b)
{
    pthread_mutex_lock(&fail_lock);
    failures++;
    if (failures <= 20)
        printf("  FAIL %-5s thread %d: %s (got %ld, want %ld)\n", test, tid, what, a, b);
    pthread_mutex_unlock(&fail_lock);
}

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---------- mutex ---------- */
static pthread_mutex_t cnt_lock = PTHREAD_MUTEX_INITIALIZER;
static long counter;

static void t_mutex(int tid)
{
    int r, i;
    (void)tid;
    for (r = 0; r < rounds; r++)
        for (i = 0; i < 1000; i++) {
            pthread_mutex_lock(&cnt_lock);
            counter++;
            pthread_mutex_unlock(&cnt_lock);
        }
}

/* ---------- cond: প্রতিটি থ্রেড উৎপাদক আর ভোক্তা দুটোই ---------- */
#define QSZ 64
static long q[QSZ];
static int q_head, q_tail, q_count;
static pthread_mutex_t q_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t q_notfull = PTHREAD_COND_INITIALIZER, q_notempty = PTHREAD_COND_INITIALIZER;
static long cond_sum_got;
static long cond_n_got;

static void t_cond(int tid)
{
    int r, i;
    long mysum = 0, myn = 0;
    for (r = 0; r < rounds; r++)
        for (i = 0; i < 100; i++) {
            long v = (long)tid * 1000000 + r * 1000 + i + 1;
            pthread_mutex_lock(&q_lock);
            while (q_count == QSZ) pthread_cond_wait(&q_notfull, &q_lock);
            q[q_head] = v;
            q_head = (q_head + 1) % QSZ;
            q_count++;
            pthread_cond_signal(&q_notempty);
            while (q_count == 0) pthread_cond_wait(&q_notempty, &q_lock);
            v = q[q_tail];
            q_tail = (q_tail + 1) % QSZ;
            q_count--;
            pthread_cond_signal(&q_notfull);
            pthread_mutex_unlock(&q_lock);
            mysum += v;
            myn++;
        }
    pthread_mutex_lock(&q_lock);
    cond_sum_got += mysum;
    cond_n_got += myn;
    pthread_mutex_unlock(&q_lock);
}

/* ---------- pipe ---------- */
struct pipe_arg { int fd; int n; long sum; int bad; };

static void *pipe_writer(void *p)
{
    struct pipe_arg *a = (struct pipe_arg *)p;
    int i;
    for (i = 0; i < a->n; i++) {
        uint32_t v = (uint32_t)i * 2654435761u;
        const char *b = (const char *)&v;
        size_t off = 0;
        while (off < sizeof(v)) {
            ssize_t w = write(a->fd, b + off, sizeof(v) - off);
            if (w <= 0) { a->bad = 1; close(a->fd); return NULL; }
            off += (size_t)w;
        }
    }
    close(a->fd);
    return NULL;
}

static void t_pipe(int tid)
{
    int fds[2], i = 0;
    pthread_t w;
    struct pipe_arg a;
    uint32_t v;
    char *b = (char *)&v;
    if (pipe(fds) < 0) { fail("pipe", tid, "pipe()", errno, 0); return; }
    a.fd = fds[1];
    a.n = rounds * 500;
    a.bad = 0;
    pthread_create(&w, NULL, pipe_writer, &a);
    for (;;) {
        size_t off = 0;
        while (off < sizeof(v)) {
            ssize_t r = read(fds[0], b + off, sizeof(v) - off);
            if (r <= 0) goto done;
            off += (size_t)r;
        }
        if (v != (uint32_t)i * 2654435761u) { fail("pipe", tid, "out of order", (long)v, (long)i); break; }
        i++;
    }
done:
    close(fds[0]);
    pthread_join(w, NULL);
    if (a.bad) fail("pipe", tid, "write failed", 0, 0);
    if (i != a.n) fail("pipe", tid, "count", i, a.n);
}

/* ---------- file ---------- */
static void t_file(int tid)
{
    char path[64];
    unsigned char *buf = (unsigned char *)malloc(16384), *rd = (unsigned char *)malloc(16384);
    int r;
    if (!buf || !rd) { fail("file", tid, "malloc", 0, 0); free(buf); free(rd); return; }
    snprintf(path, sizeof(path), "/tmp/smpstress.%d.%d", (int)getpid(), tid);
    for (r = 0; r < rounds; r++) {
        int fd, i;
        size_t len = 4096 + (size_t)((tid * 7 + r * 13) % 12) * 1000;
        for (i = 0; i < (int)len; i++) buf[i] = (unsigned char)(i * 31 + tid * 7 + r);
        fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0644);
        if (fd < 0) { fail("file", tid, "open for write", errno, 0); return; }
        if (write(fd, buf, len) != (ssize_t)len) { fail("file", tid, "short write", 0, (long)len); close(fd); break; }
        close(fd);
        fd = open(path, O_RDONLY);
        if (fd < 0) { fail("file", tid, "open for read", errno, 0); break; }
        {
            ssize_t got = 0, n;
            while ((n = read(fd, rd + got, 16384 - (size_t)got)) > 0) got += n;
            close(fd);
            if (got != (ssize_t)len) { fail("file", tid, "size", (long)got, (long)len); break; }
            if (memcmp(buf, rd, len)) { fail("file", tid, "content differs", 0, 0); break; }
        }
    }
    unlink(path);
    free(buf);
    free(rd);
}

/* ---------- mmap ---------- */
static void t_mmap(int tid)
{
    int r;
    size_t sz = 1024 * 1024, i;
    for (r = 0; r < rounds; r++) {
        uint32_t *p = (uint32_t *)mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) { fail("mmap", tid, "mmap", errno, 0); return; }
        for (i = 0; i < sz / 4; i += 97) if (p[i] != 0) { fail("mmap", tid, "not zero", (long)p[i], 0); break; }
        for (i = 0; i < sz / 4; i++) p[i] = (uint32_t)(i ^ (unsigned)(tid << 20) ^ (unsigned)r);
        sched_yield();                           /* অন্য কোর এই ফাঁকে নিজের মেমরি নিক */
        for (i = 0; i < sz / 4; i++)
            if (p[i] != (uint32_t)(i ^ (unsigned)(tid << 20) ^ (unsigned)r)) {
                fail("mmap", tid, "word differs", (long)i, 0);
                break;
            }
        munmap(p, sz);
    }
}

/* ---------- fork ---------- */
static void t_fork(int tid)
{
    int r, n = rounds / 4 + 1;
    for (r = 0; r < n; r++) {
        pid_t pid = fork();
        if (pid < 0) { fail("fork", tid, "fork", errno, 0); return; }
        if (pid == 0) {
            volatile long s = 0;
            long i;
            for (i = 0; i < 20000; i++) s += i % 7;
            _exit((int)((s + tid + r) & 0x7F));
        }
        {
            int st = 0;
            long want, i, s = 0;
            for (i = 0; i < 20000; i++) s += i % 7;
            want = (s + tid + r) & 0x7F;
            if (waitpid(pid, &st, 0) != pid) { fail("fork", tid, "waitpid", errno, pid); continue; }
            if (!WIFEXITED(st) || WEXITSTATUS(st) != want) fail("fork", tid, "exit code", WEXITSTATUS(st), want);
        }
    }
}

/* ---------- unix socket echo ---------- */
struct unix_arg { char path[108]; int ok; int lfd; };

static void *unix_server(void *p)
{
    struct unix_arg *a = (struct unix_arg *)p;
    int c = accept(a->lfd, NULL, NULL);
    char buf[512];
    ssize_t n;
    if (c < 0) return NULL;
    while ((n = read(c, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(c, buf + off, (size_t)(n - off));
            if (w <= 0) { close(c); return NULL; }
            off += w;
        }
    }
    close(c);
    a->ok = 1;
    return NULL;
}

static void t_unix(int tid)
{
    struct unix_arg a;
    struct sockaddr_un sa;
    pthread_t srv;
    int fd, r;
    memset(&a, 0, sizeof(a));
    snprintf(a.path, sizeof(a.path), "/tmp/smpstress.%d.%d.sock", (int)getpid(), tid);
    unlink(a.path);
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    strcpy(sa.sun_path, a.path);
    a.lfd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (a.lfd < 0) { fail("unix", tid, "socket", errno, 0); return; }
    if (bind(a.lfd, (struct sockaddr *)&sa, sizeof(sa)) < 0 || listen(a.lfd, 1) < 0) {
        fail("unix", tid, "bind/listen", errno, 0);
        close(a.lfd);
        return;
    }
    fd = socket(AF_UNIX, SOCK_STREAM, 0);         /* আগে connect (backlog-এ থাকে), তারপর accept-এর থ্রেড —
                                                     * connect ব্যর্থ হলে accept-এ চিরকাল আটকে থাকার ভয় নেই */
    if (fd < 0 || connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
        fail("unix", tid, "connect", errno, 0);
        if (fd >= 0) close(fd);
        close(a.lfd);
        unlink(a.path);
        return;
    }
    pthread_create(&srv, NULL, unix_server, &a);
    for (r = 0; r < rounds * 10; r++) {
        char out[300], in[300];
        int len = 1 + (r * 37 + tid) % 299, i;
        ssize_t got = 0, n;
        for (i = 0; i < len; i++) out[i] = (char)(i + r + tid);
        if (write(fd, out, (size_t)len) != len) { fail("unix", tid, "write", 0, len); break; }
        while (got < len && (n = read(fd, in + got, (size_t)(len - got))) > 0) got += n;
        if (got != len || memcmp(in, out, (size_t)len)) { fail("unix", tid, "echo differs", (long)got, len); break; }
    }
    close(fd);
    pthread_join(srv, NULL);
    close(a.lfd);
    unlink(a.path);
    if (!a.ok) fail("unix", tid, "server did not finish", 0, 1);
}

/* ---------- চালানো ---------- */
static void (*const tests[])(int) = { t_mutex, t_cond, t_pipe, t_file, t_mmap, t_fork, t_unix };
static const char *const names[] = { "mutex", "cond", "pipe", "file", "mmap", "fork", "unix" };
#define NTESTS 7

static pthread_barrier_t start_bar;
static int cpu_seen[256];

static void *worker(void *p)
{
    int tid = (int)(long)p, k, c;
    pthread_barrier_wait(&start_bar);
    for (k = 0; k < NTESTS; k++) {
        tests[(k + tid) % NTESTS](tid);          /* থ্রেডভেদে আলাদা ক্রম — সব পথ একসাথে চলে */
        c = sched_getcpu();
        if (c >= 0 && c < 256) cpu_seen[c] = 1;
    }
    return NULL;
}

int main(int argc, char **argv)
{
    pthread_t th[MAXT];
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN), t0, i;
    int cpus = 0;
    if (ncpu < 1) ncpu = 1;
    nthreads = argc > 1 ? atoi(argv[1]) : (int)ncpu * 2;
    rounds = argc > 2 ? atoi(argv[2]) : 20;
    if (nthreads < 1) nthreads = 1;
    if (nthreads > MAXT) {
        printf("smpstress: at most %d threads (file descriptors per process)\n", MAXT);
        nthreads = MAXT;
    }
    if (rounds < 1) rounds = 1;
    printf("smpstress: %d threads, %d rounds, %ld cores; tests:", nthreads, rounds, ncpu);
    for (i = 0; i < NTESTS; i++) printf(" %s", names[i]);
    printf("\n");
    fflush(stdout);

    pthread_barrier_init(&start_bar, NULL, (unsigned)nthreads);
    t0 = now_ms();
    for (i = 0; i < nthreads; i++)
        if (pthread_create(&th[i], NULL, worker, (void *)i) != 0) {
            printf("FAIL: pthread_create %ld\n", i);
            return 1;
        }
    for (i = 0; i < nthreads; i++) pthread_join(th[i], NULL);

    if (counter != (long)nthreads * rounds * 1000) fail("mutex", -1, "total", counter, (long)nthreads * rounds * 1000);
    {
        long want_n = (long)nthreads * rounds * 100, want_sum = 0, t, r, k;
        for (t = 0; t < nthreads; t++)
            for (r = 0; r < rounds; r++)
                for (k = 0; k < 100; k++) want_sum += t * 1000000 + r * 1000 + k + 1;
        if (cond_n_got != want_n) fail("cond", -1, "count", cond_n_got, want_n);
        if (cond_sum_got != want_sum) fail("cond", -1, "sum", cond_sum_got, want_sum);
    }
    for (i = 0; i < 256; i++) cpus += cpu_seen[i];
    printf("smpstress: %ld ms, threads ran on %d core(s)\n", now_ms() - t0, cpus);
    if (failures) {
        printf("FAIL: %d error(s)\n", failures);
        return 1;
    }
    printf("PASS: all %d tests x %d threads\n", NTESTS, nthreads);
    return 0;
}
