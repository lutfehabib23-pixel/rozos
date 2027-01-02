/* rozOS — virtio (ধাপ ৪২ট): VM-এর (QEMU/KVM, Proxmox ...) নিজস্ব দ্রুত যন্ত্র
 *
 * আসল কার্ডের নকল (e1000, AHCI) চালাতে VM-কে প্রতিটা রেজিস্টার নকল করতে হয়। virtio-তে দুই পক্ষ RAM-এর একটা
 * তালিকা (virtqueue) ভাগ করে: driver "descriptor" (ঠিকানা + মাপ) বসিয়ে avail-এ নম্বর লেখে, যন্ত্র কাজ শেষে used-এ।
 * এখানে virtio 1.0 "modern" PCI (vendor capability দিয়ে রেজিস্টার খোঁজা), split virtqueue।
 *   virtio.c     — PCI, feature, virtqueue
 *   virtio_net.c — নেটওয়ার্ক কার্ড (ethN)
 *   virtio_blk.c — ডিস্ক (/dev/vda ...)
 *   display/virtio_gpu.c — পর্দা (ধাপ ৪২aw, rozos/display.h) */
#ifndef ROZOS_VIRTIO_H
#define ROZOS_VIRTIO_H

#include <stdint.h>
#include <stddef.h>
#include <rozos/pci.h>

#define VIRTIO_F_VERSION_1 (1ull << 32)
#define VIRTIO_S_ACK         1
#define VIRTIO_S_DRIVER      2
#define VIRTIO_S_DRIVER_OK   4
#define VIRTIO_S_FEATURES_OK 8
#define VIRTIO_S_NEEDS_RESET 64
#define VIRTIO_S_FAILED      128

#define VRING_NEXT  1                            /* পরের descriptor-ও এই অনুরোধের */
#define VRING_WRITE 2                            /* যন্ত্র লেখে (আমরা পড়ি) */

struct vring_desc { uint64_t addr; uint32_t len; uint16_t flags, next; };
struct vring_used_elem { uint32_t id, len; };
struct vring_avail { uint16_t flags, idx, ring[1]; };           /* ring আসলে size-টা */
struct vring_used { uint16_t flags, idx; struct vring_used_elem ring[1]; };

struct virtq {
    uint16_t index, size;
    uint16_t avail_idx, last_used;               /* আমাদের হিসাব (ঘোরে, size দিয়ে ভাগশেষ) */
    struct vring_desc *desc;
    volatile struct vring_avail *avail;
    volatile struct vring_used *used;
    uint64_t phys;
    size_t bytes, avail_off, used_off;
    volatile uint16_t *notify;
    uint64_t kicks;
};

struct virtio_dev {
    struct pci_device *pci;
    volatile uint8_t *common, *notify, *cfg;
    uint32_t notify_mul, notify_len, cfg_len;
    uint64_t features;                           /* যেগুলো দুই পক্ষ মেনেছে */
};

int  virtio_open(struct virtio_dev *v, struct pci_device *pd);    /* রেজিস্টার খোঁজা; -ENODEV = modern নয় */
int  virtio_begin(struct virtio_dev *v, uint64_t want);           /* reset, ACK, DRIVER, feature বাছা */
int  virtio_reset(struct virtio_dev *v);                          /* এর পরে যন্ত্র আর DMA করে না */
void virtio_ready(struct virtio_dev *v);                          /* DRIVER_OK */
void virtio_fail(struct virtio_dev *v);
uint8_t virtio_status(struct virtio_dev *v);
int  virtq_setup(struct virtio_dev *v, struct virtq *q, uint16_t index, uint16_t max);   /* মেমোরি একবারই নেয়: reset-এর পরে আবার ডাকা যায় */
int  virtq_set_vector(struct virtio_dev *v, struct virtq *q, uint16_t vec);   /* MSI-X টেবিলের ঘর; 0xFFFF = নয় */
void virtq_push(struct virtq *q, uint16_t head);                  /* avail-এ (যন্ত্র এখনো দেখে না) */
void virtq_kick(struct virtq *q);                                 /* avail-এর idx প্রকাশ, দরকার হলে খোঁচা */
int  virtq_pop(struct virtq *q, uint32_t *id, uint32_t *len);     /* used থেকে একটা; 1 = পাওয়া গেছে */
uint32_t virtio_cfg32(struct virtio_dev *v, uint32_t off);
uint16_t virtio_cfg16(struct virtio_dev *v, uint32_t off);
uint8_t  virtio_cfg8(struct virtio_dev *v, uint32_t off);

int virtio_net_init(void);                       /* পাওয়া কার্ডের সংখ্যা */
int virtio_blk_init(void);                       /* পাওয়া ডিস্কের সংখ্যা */
uint64_t virtio_blk_irq_count(void);

#endif
