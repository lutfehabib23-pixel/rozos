/* rozOS — rozfaceswap: float গুণ (SGEMM) — ধাপ ৩৭চ
 * C[M][N] = alpha * A[M][K] * B[K][N] (+ C যদি accumulate)।
 * A আর B যেকোনো stride-এ (transpose = stride বদল)। B না দিয়ে conv-এর ইনপুট দিলে im2col ছাড়াই
 * (B-এর প্যানেল ভরার সময় ইনপুট থেকে সরাসরি — বড় ছবিতে আলাদা বড় buffer লাগে না)।
 * AVX2+FMA থাকলে সেই সংস্করণ (gemm.c দুবার কম্পাইল: -mavx2 -mfma আর সাধারণ), থ্রেডে ভাগ (pthread)। */
#ifndef ROZFS_GEMM_H
#define ROZFS_GEMM_H
#include <stddef.h>

struct gemm_conv {                 /* B = conv-এর im2col (একটা group) */
    const float *x;                /* ইনপুট [C][H][W] (এই group-এর প্রথম চ্যানেল থেকে) */
    int c, h, w;                   /* এই group-এর চ্যানেল, ইনপুটের উচ্চতা/চওড়া */
    int kh, kw, sh, sw, ph, pw, dh, dw;
    int oh, ow;
};

/* B সাধারণ: b[k*rsb + n*csb]; conv != NULL হলে b উপেক্ষা */
void sgemm(int M, int N, int K, float alpha,
           const float *a, ptrdiff_t rsa, ptrdiff_t csa,
           const float *b, ptrdiff_t rsb, ptrdiff_t csb, const struct gemm_conv *conv,
           float *c, ptrdiff_t ldc, int accumulate);

void gemm_set_threads(int n);      /* ০ = সব core */
const char *gemm_kind(void);       /* "avx2" / "sse" */
#endif
