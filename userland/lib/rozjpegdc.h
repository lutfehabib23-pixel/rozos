/* rozOS — rozjpegdc: JPEG-এর DC থেকে ১/৮ মাপের RGB আর EXIF তথ্য (ধাপ ২৮চ-২, librozthumb-এর ভেতরের) */
#ifndef ROZJPEGDC_H
#define ROZJPEGDC_H

#ifdef __cplusplus
extern "C" {
#endif

/* সফল হলে 1: *out = malloc করা RGB (ow × oh × 3, free করো); progressive ইত্যাদি হলে 0 */
int rozjpeg_dc(const unsigned char *b, long n, int *ow, int *oh, unsigned char **out);
/* EXIF পেলে 1: orient 1..8 (না থাকলে 1), thumb = ভেতরের ছোট JPEG (না থাকলে NULL) */
int rozjpeg_exif(const unsigned char *b, long n, int *orient, const unsigned char **thumb, long *thumb_len);

#ifdef __cplusplus
}
#endif
#endif
