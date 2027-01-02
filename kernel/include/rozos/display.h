/* rozOS — display স্তর (ধাপ ৪২aw): পর্দা যে চালায় (ড্রাইভার) আর যারা আঁকে (কনসোল, /dev/fb0) তাদের মাঝখানে
 *
 * ড্রাইভার না থাকলে সব আগের মতো: বুটলোডারের দেওয়া ফ্রেমবাফার (GOP/VBE), একটাই মোড, এখানে কিছু ঘটে না।
 * ড্রাইভার থাকলে (এখন virtio-gpu) ছবি RAM-এর একটা একটানা জায়গায় আঁকা হয়, বদলানো অংশ "flush"-এ যন্ত্রে যায়, মোড
 * চলতে চলতে বদলায়, আর জায়গা হলে দুটো বাফারের মাঝে flip চলে। পরে আসল GPU-র ড্রাইভারও এই struct display_ops দেবে।
 *   display.c      — জায়গা, মোড, জমা থাকা আয়তক্ষেত্র, "display" থ্রেড
 *   virtio_gpu.c   — QEMU/KVM-এর virtio-vga, virtio-gpu-pci
 *   nvidia_probe.c — NVIDIA কার্ড চেনা (শুধু পড়া) → /dev/gpuinfo */
#ifndef ROZOS_DISPLAY_H
#define ROZOS_DISPLAY_H

#include <stdint.h>

#define DISPLAY_MAX_MODES 24

struct display_mode { uint32_t width, height; };

/* সব ফাংশন display.c-র lock ধরা অবস্থায় (ইন্টারাপ্ট বন্ধ) ডাকা হয়: ঘুমানো নয় */
struct display_ops {
    const char *name;
    /* phys থেকে bufs-টা বাফার, প্রতিটা stride_bytes দূরে, pitch = width * 4, 0x00RRGGBB; 0 বা -errno (তখন আগের মোড থাকে) */
    int  (*set_mode)(uint32_t width, uint32_t height, uint64_t phys, uint64_t buf_bytes, uint32_t bufs);
    /* চলতি বাফারের এই অংশ যন্ত্রে; 1 = লাইনে দাঁড়াল, 0 = এখন জায়গা নেই (পরে আবার) */
    int  (*flush)(uint32_t buf, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
    int  (*show)(uint32_t buf);                  /* কোন বাফার দেখা যাবে; 0 বা -errno */
    int  (*wait)(uint32_t ms);                   /* পাঠানো সব শেষ হওয়া পর্যন্ত; 0 বা -ETIMEDOUT */
};

void display_init(void);                         /* pci_init-এর পরে; `nogpu` = ড্রাইভার ছাড়া */
/* ড্রাইভার ডাকে: pref = যন্ত্রের পছন্দের মাপ (0 = জানা নেই)। 0 = এখন থেকে পর্দা এই ড্রাইভারের */
int  display_register(const struct display_ops *ops, uint32_t pref_w, uint32_t pref_h);

int  display_active(void);
const char *display_driver(void);                /* "virtio-gpu" বা "boot framebuffer" */
int  display_modes(struct display_mode *out, int max);          /* সংখ্যা; ড্রাইভার না থাকলে এখনকার একটাই */
int  display_set_mode(uint32_t width, uint32_t height);         /* -EOPNOTSUPP = ড্রাইভার নেই, -EINVAL = তালিকায় নেই */
void display_damage(uint32_t x, uint32_t y, uint32_t w, uint32_t h);    /* এই অংশ বদলেছে (যেকোনো জায়গা থেকে) */
uint32_t display_buffers(void);                  /* এই মোডে কয়টা বাফার (1 বা 2) */
uint64_t display_buffer_bytes(void);             /* দ্বিতীয় বাফারের offset */
uint32_t display_front(void);
int  display_flip(uint32_t buf);                 /* buf দেখানো, পুরোটা পাঠিয়ে; ফেরে ছবি পৌঁছালে */
void display_panic(void);                        /* এখন থেকে lock-এর জন্য চিরকাল অপেক্ষা নয় */
void display_sync(void);                         /* জমা যা আছে সব এখনই (panic-এর শেষে) */

int  virtio_gpu_init(void);                      /* 1 = পর্দা নিল */
void nvidia_probe_init(void);

#endif
