/* rozlibc — /dev/fb0: ফ্রেমবাফার (ধাপ ১৩)
 *
 *   int fd = open("/dev/fb0", O_RDWR);
 *   struct rozos_fb_info fi;
 *   ioctl(fd, FBIO_ROZ_GETINFO, &fi);          // fi.width, fi.height, fi.pitch ...
 *   uint32_t *px = mmap(NULL, fi.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
 *   px[y * (fi.pitch / 4) + x] = rgb;          // রঙ: fi.red_shift ইত্যাদি দিয়ে
 *
 * mmap করলেই কনসোল আঁকা থামায়; প্রোগ্রাম শেষ হলে (crash হলেও) টেক্সট ফিরে আসে।
 * নিজে বদলাতে: ioctl(fd, KDSETMODE, KD_TEXT / KD_GRAPHICS)।
 * সহজ উপায়: librozgfx (<rozgfx.h>) — এসব নিজে করে। kernel/include/rozos/fbdev.h-এর
 * সাথে মিলতে হবে। */
#ifndef _SYS_FB_H
#define _SYS_FB_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

#define FBIO_ROZ_GETINFO 0x46F0
/* ধাপ ৪২ধ: অনুমতির জানালার আলাদা পর্দা (শুধু root; rozconsent) — বিস্তারিত fbdev.c-তে
 *   SECURE 1 / 0   বাকি সব প্রোগ্রাম লুকানো কপিতে আঁকে, কীবোর্ড/মাউসের কিছু পায় না / আগের মতো
 *   DRAWN 0        "পুরোটা আবার আঁকো" সংখ্যা; বদলালে ডেস্কটপ পুরোটা এঁকে DRAWN সংখ্যা দিয়ে জানায়
 *   PENDING 0      1 = লুকানো কপিতে ডেস্কটপ এখনো পুরো আঁকেনি */
/* ধাপ ৪২y: পর্দা লক — SECURE 2 = লকের মালিক (আঁকে না), 3 = তার সন্তান পর্দা ধার নেয় (শেষ হলে মালিকের কাছে ফেরে), খোলে মালিকের SECURE 0 */
#define FBIO_ROZ_SECURE  0x46F1
#define FBIO_ROZ_DRAWN   0x46F2
#define FBIO_ROZ_PENDING 0x46F3
/* ধাপ ৪২aw: display ড্রাইভারের কাজ (kernel/drivers/display)। ড্রাইভার না থাকলে FLUSH কিছু করে না, SETMODE EOPNOTSUPP দেয়
 *   FLUSH r      r = ROZ_FB_RECT(x, y, w, h) আঁকা শেষ, 0 = পুরো পর্দা; reserved[2]-এ ROZ_FB_NEEDS_FLUSH থাকলে লাগে
 *   MODES &m     struct rozos_fb_modes — যে মাপগুলো চলে
 *   SETMODE n    n = ROZ_FB_SIZE(w, h); তারপর GETINFO আর mmap আবার। সবার জন্য বদলায় (DRAWN-এর সংখ্যা বাড়ে)
 *   FLIP n       n নম্বর বাফার দেখানো (0 বা 1); ফেরে ছবি পৌঁছালে */
#define FBIO_ROZ_FLUSH   0x46F4
#define FBIO_ROZ_MODES   0x46F5
#define FBIO_ROZ_SETMODE 0x46F6
#define FBIO_ROZ_FLIP    0x46F7
#define ROZ_FB_RECT(x, y, w, h) ((unsigned long)(x) | (unsigned long)(y) << 16 | (unsigned long)(w) << 32 | (unsigned long)(h) << 48)
#define ROZ_FB_SIZE(w, h)       ((unsigned long)(w) | (unsigned long)(h) << 16)
#define ROZ_FB_CAN_SETMODE 1u    /* rozos_fb_info.reserved[2]-এর বিট */
#define ROZ_FB_NEEDS_FLUSH 2u
#define ROZ_FB_MAX_MODES   24
struct rozos_fb_modes {
    uint32_t count, reserved;
    char     driver[24];             /* "virtio-gpu" বা "boot framebuffer" */
    struct { uint32_t width, height; } mode[ROZ_FB_MAX_MODES];
};
#define KDSETMODE        0x4B3A
#define KDGETMODE        0x4B3B
#define KD_TEXT          0
#define KD_GRAPHICS      1

struct rozos_fb_info {
    uint32_t width, height;          /* পিক্সেল */
    uint32_t pitch;                  /* এক লাইনের বাইট */
    uint32_t bpp;                    /* 32 */
    uint8_t  red_size, red_shift, green_size, green_shift, blue_size, blue_shift;
    uint8_t  pad[2];
    uint64_t size;                   /* mmap-এর মাপ */
    uint32_t text_cols, text_rows;
    uint32_t reserved[8];            /* ধাপ ৪২aw: [0] বাফার কয়টা, [1] দ্বিতীয় বাফারের offset (বাইট), [2] ROZ_FB_*, [3] কোনটা দেখা যাচ্ছে */
};

#ifdef __cplusplus
}
#endif
#endif
