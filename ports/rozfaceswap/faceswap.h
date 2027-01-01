/* rozOS — rozfaceswap: মুখ বদলের কাজের ধারা (ধাপ ৩৭চ)
 *   ১. SCRFD 2.5G — ছবিতে মুখ খোঁজা (বাক্স + চোখ/নাক/ঠোঁটের ৫টা বিন্দু)
 *   ২. ArcFace w600k_r50 — উৎস মুখের "পরিচয়" (৫১২টা সংখ্যা)
 *   ৩. inswapper_128 — লক্ষ্য মুখের জায়গায় সেই পরিচয়ের মুখ (১২৮×১২৮), তারপর নরম কিনারায় বসানো
 *   ৪. (ইচ্ছা হলে) GFPGAN 1.4 — বসানো মুখ ৫১২×৫১২-এ স্পষ্ট করা
 * মডেলগুলো InsightFace / TencentARC-এর (FaceFusion-এর ONNX), `rozfaceswap pull` নামায়। */
#ifndef ROZFS_FACESWAP_H
#define ROZFS_FACESWAP_H
#include <stddef.h>

struct fs_img { int w, h; unsigned char *rgb; };             /* RGB, w*h*3 */
struct fs_face { float box[4]; float kps[10]; float score; };

#define FS_DET "scrfd_2.5g.onnx"
#define FS_REC "arcface_w600k_r50.onnx"
#define FS_SWAP "inswapper_128.onnx"
#define FS_ENH "gfpgan_1.4.onnx"

/* মডেলের ফোল্ডার (ডিফল্ট /var/lib/rozfaceswap/models); দরকার হলে প্রথম ব্যবহারে লোড */
void fs_set_dir(const char *dir);
const char *fs_dir(void);
const char *fs_make_dir(void);
int  fs_have(const char *file);                               /* ফাইলটা নামানো আছে কিনা */
const char *fs_error(void);

/* মুখ খোঁজা: বড় থেকে ছোট (বাক্সের মাপ), সর্বোচ্চ max; ফেরত কয়টা, ভুলে < ০ */
int  fs_detect(const struct fs_img *im, struct fs_face *faces, int max);
/* উৎস মুখের পরিচয় (L2-normalized) */
int  fs_embed(const struct fs_img *im, const struct fs_face *f, float emb[512]);
/* লক্ষ্য ছবির f মুখটা emb-এর মুখে বদলানো (ছবিতেই); enhance = GFPGAN দিয়ে স্পষ্ট (০–১০০ মেশানো, ০ = নয়) */
int  fs_swap(struct fs_img *im, const struct fs_face *f, const float emb[512], int enhance);
void fs_unload(void);                                         /* মডেলগুলো স্মৃতি থেকে সরানো */
#endif
