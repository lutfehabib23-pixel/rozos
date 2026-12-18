/* rozOS — rozfaceswap: SGEMM-এর ভাগ-বাঁটোয়ারা (ধাপ ৩৭চ) — CPU দেখে AVX2 না SSE, কলামগুলো থ্রেডে ভাগ */
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include "gemm.h"

#define MAXT 16
#define PA_FLOATS (96 * 256)
#define PB_FLOATS (256 * 1024)

typedef void (*part_fn)(int, int, int, int, float, const float *, ptrdiff_t, ptrdiff_t,
                        const float *, ptrdiff_t, ptrdiff_t, const struct gemm_conv *,
                        float *, ptrdiff_t, int, float *, float *);
void sgemm_part_avx2(int, int, int, int, float, const float *, ptrdiff_t, ptrdiff_t,
                     const float *, ptrdiff_t, ptrdiff_t, const struct gemm_conv *, float *, ptrdiff_t, int, float *, float *);
void sgemm_part_sse(int, int, int, int, float, const float *, ptrdiff_t, ptrdiff_t,
                    const float *, ptrdiff_t, ptrdiff_t, const struct gemm_conv *, float *, ptrdiff_t, int, float *, float *);

static part_fn part;
static int nthreads;
static float *bufa[MAXT], *bufb[MAXT];

struct job {
    int M, n0, n1, K, acc;
    float alpha;
    const float *a, *b;
    ptrdiff_t rsa, csa, rsb, csb, ldc;
    const struct gemm_conv *cv;
    float *c;
    int t;
};

static void init(void)
{
    if (part) return;
    __builtin_cpu_init();
    part = (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma")) ? sgemm_part_avx2 : sgemm_part_sse;
    if (!nthreads) {
        long n = sysconf(_SC_NPROCESSORS_ONLN);
        nthreads = n < 1 ? 1 : n > MAXT ? MAXT : (int)n;
    }
}

const char *gemm_kind(void) { init(); return part == sgemm_part_avx2 ? "avx2" : "sse"; }

void gemm_set_threads(int n)
{
    if (n <= 0) { long c = sysconf(_SC_NPROCESSORS_ONLN); n = c < 1 ? 1 : (int)c; }
    nthreads = n > MAXT ? MAXT : n;
}

static int bufs(int t)
{
    if (!bufa[t]) bufa[t] = aligned_alloc(64, PA_FLOATS * sizeof(float));
    if (!bufb[t]) bufb[t] = aligned_alloc(64, PB_FLOATS * sizeof(float));
    return bufa[t] && bufb[t] ? 0 : -1;
}

static void *run(void *p)
{
    struct job *j = p;
    part(j->M, j->n0, j->n1, j->K, j->alpha, j->a, j->rsa, j->csa, j->b, j->rsb, j->csb, j->cv, j->c, j->ldc, j->acc,
         bufa[j->t], bufb[j->t]);
    return NULL;
}

void sgemm(int M, int N, int K, float alpha,
           const float *a, ptrdiff_t rsa, ptrdiff_t csa,
           const float *b, ptrdiff_t rsb, ptrdiff_t csb, const struct gemm_conv *conv,
           float *c, ptrdiff_t ldc, int accumulate)
{
    struct job jobs[MAXT];
    pthread_t th[MAXT];
    int nt, t, per, started[MAXT];
    init();
    if (M <= 0 || N <= 0) return;
    if (K <= 0) {                                   /* খালি গুণ = ০ */
        int i;
        if (!accumulate) for (i = 0; i < M; i++) memset(c + (ptrdiff_t)i * ldc, 0, (size_t)N * sizeof(float));
        return;
    }
    /* কাজ খুব ছোট হলে এক থ্রেডেই (থ্রেড চালুর খরচ বেশি) */
    nt = nthreads;
    if ((double)M * N * K < 2e6) nt = 1;
    per = (N + nt - 1) / nt;
    per = (per + 15) / 16 * 16;
    if (per < 16) per = 16;
    nt = (N + per - 1) / per;
    if (nt < 1) nt = 1;
    for (t = 0; t < nt; t++) {
        if (bufs(t) < 0) { nt = t; break; }
        jobs[t].M = M; jobs[t].n0 = t * per; jobs[t].n1 = (t + 1) * per < N ? (t + 1) * per : N; jobs[t].K = K;
        jobs[t].acc = accumulate; jobs[t].alpha = alpha; jobs[t].a = a; jobs[t].b = b;
        jobs[t].rsa = rsa; jobs[t].csa = csa; jobs[t].rsb = rsb; jobs[t].csb = csb; jobs[t].ldc = ldc;
        jobs[t].cv = conv; jobs[t].c = c; jobs[t].t = t;
    }
    if (nt <= 0) return;
    for (t = 1; t < nt; t++) started[t] = pthread_create(&th[t], NULL, run, &jobs[t]) == 0;
    run(&jobs[0]);
    for (t = 1; t < nt; t++) {
        if (started[t]) pthread_join(th[t], NULL);
        else run(&jobs[t]);                         /* থ্রেড হলো না — এখানেই */
    }
}
