/* rozOS — rozfaceswap: SGEMM-এর ভেতরের কাজ (ধাপ ৩৭চ)
 * এই ফাইল দুবার কম্পাইল হয়: -DKSUF=avx2 -mavx2 -mfma, আর -DKSUF=sse (সাধারণ x86-64)।
 * BLIS-এর ধারা: B-এর KC×NC প্যানেল প্যাক → A-এর MC×KC ব্লক প্যাক → ৬×১৬ ছোট কার্নেল (১২টা ৮-float
 * accumulator; GCC-র vector extension — AVX2-এ ymm + FMA, SSE-তে দুটো xmm-এ ভাগ)। */
#include <stdlib.h>
#include <string.h>
#include "gemm.h"

#define MR 6
#define NR 16
#define KC 256
#define MC 96
#define NC 1024

#define CAT2(a, b) a##_##b
#define CAT(a, b) CAT2(a, b)
#define FN(name) CAT(name, KSUF)

typedef float v8 __attribute__((vector_size(32), aligned(32)));

/* A-র MC×KC ব্লক → MR সারির ফালি, প্রতি k-তে MR টা মান পরপর */
static void pack_a(int mc, int kc, const float *a, ptrdiff_t rsa, ptrdiff_t csa, float *pa)
{
    int i, k, r;
    for (i = 0; i < mc; i += MR) {
        int m = mc - i < MR ? mc - i : MR;
        for (k = 0; k < kc; k++) {
            for (r = 0; r < m; r++) pa[r] = a[(ptrdiff_t)(i + r) * rsa + (ptrdiff_t)k * csa];
            for (; r < MR; r++) pa[r] = 0;
            pa += MR;
        }
    }
}

/* B-এর KC×NC প্যানেল → NR কলামের ফালি, প্রতি k-তে NR টা মান পরপর */
static void pack_b(int kc, int nc, int k0, int n0, const float *b, ptrdiff_t rsb, ptrdiff_t csb, float *pb)
{
    int j, k, c;
    for (j = 0; j < nc; j += NR) {
        int n = nc - j < NR ? nc - j : NR;
        for (k = 0; k < kc; k++) {
            const float *src = b + (ptrdiff_t)(k0 + k) * rsb + (ptrdiff_t)(n0 + j) * csb;
            if (csb == 1 && n == NR) memcpy(pb, src, NR * sizeof(float));
            else {
                for (c = 0; c < n; c++) pb[c] = src[(ptrdiff_t)c * csb];
                for (; c < NR; c++) pb[c] = 0;
            }
            pb += NR;
        }
    }
}

/* conv-এর ইনপুট থেকে সরাসরি (im2col ছাড়া) */
static void pack_b_conv(int kc, int nc, int k0, int n0, const struct gemm_conv *cv, float *pb)
{
    int j, k, c, khw = cv->kh * cv->kw;
    for (j = 0; j < nc; j += NR) {
        int n = nc - j < NR ? nc - j : NR;
        int oy[NR], ox[NR];
        for (c = 0; c < n; c++) { int p = n0 + j + c; oy[c] = p / cv->ow; ox[c] = p % cv->ow; }
        for (k = 0; k < kc; k++) {
            int kk = k0 + k, ic = kk / khw, r = kk % khw, ky = r / cv->kw, kx = r % cv->kw;
            const float *plane = cv->x + (ptrdiff_t)ic * cv->h * cv->w;
            int dy = ky * cv->dh - cv->ph, dx = kx * cv->dw - cv->pw;
            if (cv->sw == 1) {                      /* একই সারির পরপর কলাম = ইনপুটের পরপর পিক্সেল */
                c = 0;
                while (c < n) {
                    int e = c + 1, y = oy[c] * cv->sh + dy, x = ox[c] + dx, len, q;
                    while (e < n && oy[e] == oy[c]) e++;
                    len = e - c;
                    if (y < 0 || y >= cv->h) { for (q = 0; q < len; q++) pb[c + q] = 0.f; }
                    else {
                        const float *row = plane + (ptrdiff_t)y * cv->w;
                        for (q = 0; q < len; q++) {
                            int xx = x + q;
                            pb[c + q] = (xx >= 0 && xx < cv->w) ? row[xx] : 0.f;
                        }
                    }
                    c = e;
                }
            } else {
                for (c = 0; c < n; c++) {
                    int y = oy[c] * cv->sh + dy, x = ox[c] * cv->sw + dx;
                    pb[c] = (y >= 0 && y < cv->h && x >= 0 && x < cv->w) ? plane[(ptrdiff_t)y * cv->w + x] : 0.f;
                }
            }
            for (c = n; c < NR; c++) pb[c] = 0;
            pb += NR;
        }
    }
}

/* ৬×১৬ কার্নেল: c[MR][NR] (+)= pa · pb */
static void kernel(int kc, const float *pa, const float *pb, float *c, ptrdiff_t ldc, int m, int n, float alpha, int add)
{
    v8 c00 = { 0 }, c01 = { 0 }, c10 = { 0 }, c11 = { 0 }, c20 = { 0 }, c21 = { 0 };
    v8 c30 = { 0 }, c31 = { 0 }, c40 = { 0 }, c41 = { 0 }, c50 = { 0 }, c51 = { 0 };
    int k, i, j;
    for (k = 0; k < kc; k++) {
        v8 b0 = *(const v8 *)pb, b1 = *(const v8 *)(pb + 8);
        float a0 = pa[0], a1 = pa[1], a2 = pa[2], a3 = pa[3], a4 = pa[4], a5 = pa[5];
        c00 += a0 * b0; c01 += a0 * b1;
        c10 += a1 * b0; c11 += a1 * b1;
        c20 += a2 * b0; c21 += a2 * b1;
        c30 += a3 * b0; c31 += a3 * b1;
        c40 += a4 * b0; c41 += a4 * b1;
        c50 += a5 * b0; c51 += a5 * b1;
        pa += MR;
        pb += NR;
    }
    {
        float t[MR][NR] __attribute__((aligned(32)));
        *(v8 *)&t[0][0] = c00; *(v8 *)&t[0][8] = c01;
        *(v8 *)&t[1][0] = c10; *(v8 *)&t[1][8] = c11;
        *(v8 *)&t[2][0] = c20; *(v8 *)&t[2][8] = c21;
        *(v8 *)&t[3][0] = c30; *(v8 *)&t[3][8] = c31;
        *(v8 *)&t[4][0] = c40; *(v8 *)&t[4][8] = c41;
        *(v8 *)&t[5][0] = c50; *(v8 *)&t[5][8] = c51;
        for (i = 0; i < m; i++) {
            float *cr = c + (ptrdiff_t)i * ldc;
            if (add) for (j = 0; j < n; j++) cr[j] += alpha * t[i][j];
            else for (j = 0; j < n; j++) cr[j] = alpha * t[i][j];
        }
    }
}

/* কলাম n0..n1 (একটা থ্রেডের ভাগ); pa, pb = প্যাকের জায়গা (৬৪-বাইটে সাজানো) */
void FN(sgemm_part)(int M, int n0, int n1, int K, float alpha,
                    const float *a, ptrdiff_t rsa, ptrdiff_t csa,
                    const float *b, ptrdiff_t rsb, ptrdiff_t csb, const struct gemm_conv *cv,
                    float *c, ptrdiff_t ldc, int accumulate, float *pa, float *pb)
{
    int jc, pc, ic, jr, ir;
    for (jc = n0; jc < n1; jc += NC) {
        int nc = n1 - jc < NC ? n1 - jc : NC;
        for (pc = 0; pc < K; pc += KC) {
            int kc = K - pc < KC ? K - pc : KC, add = accumulate || pc > 0;
            if (cv) pack_b_conv(kc, nc, pc, jc, cv, pb);
            else pack_b(kc, nc, pc, jc, b, rsb, csb, pb);
            for (ic = 0; ic < M; ic += MC) {
                int mc = M - ic < MC ? M - ic : MC;
                pack_a(mc, kc, a + (ptrdiff_t)ic * rsa + (ptrdiff_t)pc * csa, rsa, csa, pa);
                for (jr = 0; jr < nc; jr += NR) {
                    int n = nc - jr < NR ? nc - jr : NR;
                    for (ir = 0; ir < mc; ir += MR) {
                        int m = mc - ir < MR ? mc - ir : MR;
                        kernel(kc, pa + (ptrdiff_t)ir * kc, pb + (ptrdiff_t)jr * kc,
                               c + (ptrdiff_t)(ic + ir) * ldc + jc + jr, ldc, m, n, alpha, add);
                    }
                }
            }
        }
    }
}
