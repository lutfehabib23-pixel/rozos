/* rozOS — /bin/smptest [থ্রেড] [কাজ]: ধাপ ২০খ — সব কোর কাজ করছে কিনা দেখা।
 *
 * প্রথমে ১টা থ্রেডে একটা নির্দিষ্ট হিসাব চালায়, তারপর N থ্রেডে প্রত্যেকে সেই একই হিসাব।
 * কোর একাধিক হলে N থ্রেডের সময় ১ থ্রেডের কাছাকাছি থাকে (একসাথে চলে); এক কোরে N গুণ লাগে।
 * হিসাবের মাঝে syscall নেই (শুধু শুরু/শেষে), তাই থ্রেডগুলো AP-তে টানা চলতে পারে।
 * প্রতিটি থ্রেড কোন কোরে চলেছে (sched_getcpu) আর ফলাফল ঠিক আছে কিনা (FPU) ছাপে।
 *
 *   smptest          থ্রেড = কোর-সংখ্যা, কাজ = 40 (মোটামুটি এক সেকেন্ড)
 *   smptest 8 20     ৮টা থ্রেড, অর্ধেক কাজ
 */

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <pthread.h>
#include <sched.h>
#include <time.h>

#define MAXT 64

struct job {
    int id;
    long work;
    double result;
    int cpu_start, cpu_end;
};

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static double crunch(long work)
{
    volatile double acc = 0.0;
    long i, j;
    for (i = 0; i < work; i++)
        for (j = 0; j < 1000000; j++) acc += 0.5;
    return acc;
}

static void *worker(void *arg)
{
    struct job *jb = arg;
    jb->cpu_start = sched_getcpu();
    jb->result = crunch(jb->work);
    jb->cpu_end = sched_getcpu();
    return NULL;
}

int main(int argc, char **argv)
{
    int n = (int)sysconf(_SC_NPROCESSORS_ONLN), i, bad = 0;
    long work = 40, t0, t1, tn;
    static struct job jobs[MAXT];
    pthread_t th[MAXT];
    double expect;
    cpu_set_t set;

    if (argc > 1) n = atoi(argv[1]);
    if (argc > 2) work = atol(argv[2]);
    if (n < 1) n = 1;
    if (n > MAXT) n = MAXT;
    if (work < 1) work = 1;
    expect = 0.5 * 1000000.0 * (double)work;

    sched_getaffinity(0, sizeof(set), &set);
    printf("smptest: %ld cores online, %d in affinity mask; %d threads x %ld units\n",
           sysconf(_SC_NPROCESSORS_ONLN), CPU_COUNT(&set), n, work);

    t0 = now_ms();
    if (crunch(work) != expect) bad++;
    t1 = now_ms() - t0;
    printf("  1 thread : %ld ms\n", t1);

    t0 = now_ms();
    for (i = 0; i < n; i++) {
        jobs[i].id = i;
        jobs[i].work = work;
        if (pthread_create(&th[i], NULL, worker, &jobs[i]) != 0) {
            printf("  pthread_create %d failed\n", i);
            n = i;
            break;
        }
    }
    for (i = 0; i < n; i++) pthread_join(th[i], NULL);
    tn = now_ms() - t0;
    printf("  %d threads: %ld ms  (%.1fx the work in %.2fx the time)\n", n, tn, (double)n,
           t1 > 0 ? (double)tn / (double)t1 : 0.0);
    for (i = 0; i < n; i++) {
        if (jobs[i].result != expect) bad++;
        printf("    thread %2d: cpu %d -> %d  %s\n", i, jobs[i].cpu_start, jobs[i].cpu_end,
               jobs[i].result == expect ? "ok" : "WRONG RESULT");
    }
    if (t1 > 0 && n > 1)
        printf("  speed-up: %.1fx\n", (double)n * (double)t1 / (double)(tn > 0 ? tn : 1));
    printf("%s\n", bad ? "smptest: FAILED (wrong results - FPU state lost)" : "smptest: ok");
    return bad ? 1 : 0;
}
