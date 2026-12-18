/* rozOS — rozfaceswap: ছোট ONNX চালক (ধাপ ৩৭চ)
 * .onnx ফাইল (protobuf) নিজে পড়ে, গ্রাফটা ক্রমে চালায় — float32 আর int64 (আকারের হিসাব) টেনসর।
 * যতগুলো op Face Swap-এর চারটা মডেলে লাগে (SCRFD, ArcFace, inswapper, GFPGAN) সেগুলোই; অচেনা op পেলে
 * লোডের সময়েই ভুল বলে। Conv আর Gemm চলে gemm.c-তে (AVX2/SSE, থ্রেডে)। */
#ifndef ROZFS_ONNX_H
#define ROZFS_ONNX_H
#include <stdint.h>
#include <stddef.h>

#define OX_F32 1
#define OX_I64 7

typedef struct ox_tensor {
    int dt;                        /* OX_F32 / OX_I64 */
    int nd;
    int64_t d[8];
    size_t n;                      /* মোট উপাদান */
    float *f;
    int64_t *i;
    int owned;                     /* ০ = ফাইলের ভেতরের/বাইরের স্মৃতি, মুক্ত করা নয় */
} ox_tensor;

typedef struct ox_model ox_model;

ox_model *ox_load(const char *path, char *err, size_t errsz);
void ox_free(ox_model *m);
/* ইনপুটের নাম ধরে দেওয়া, তারপর চালানো; আউটপুট নাম ধরে (ox_run-এর পরে, পরের ox_run পর্যন্ত বৈধ) */
int ox_run(ox_model *m, const char *const *in_names, const ox_tensor *const *ins, int nin, char *err, size_t errsz);
const ox_tensor *ox_output(ox_model *m, const char *name);
const ox_tensor *ox_output_at(ox_model *m, int k);       /* গ্রাফের k-তম আউটপুট */
int ox_noutputs(ox_model *m);
const ox_tensor *ox_initializer(ox_model *m, int k);     /* ঋণাত্মক k = শেষ থেকে (inswapper-এর emap) */

ox_tensor *ox_new(int dt, int nd, const int64_t *d);
void ox_del(ox_tensor *t);
#endif
