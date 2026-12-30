/* rozOS — virtio-র সাধারণ অংশ (ধাপ ৪২ট), rozos/virtio.h দেখুন
 *
 * PCI vendor capability (0x09): +3 ধরন (1 common, 2 notify, 3 ISR, 4 যন্ত্রের নিজের config), +4 BAR, +8 offset,
 * +12 length; notify-তে +16 = প্রতি queue-র doorbell-এর ফাঁক। স্পেক: OASIS virtio 1.1, ৪.১ আর ২.৬। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/virtio.h>
#include <rozos/pci.h>
#include <rozos/pmm.h>
#include <rozos/vmm.h>
#include <rozos/timer.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/spinlock.h>
#include <arch/x86_64/cpu.h>

/* common config */
#define C_DF_SEL   0
#define C_DF       4
#define C_GF_SEL   8
#define C_GF       12
#define C_MSIX     16
#define C_STATUS   20
#define C_Q_SEL    22
#define C_Q_SIZE   24
#define C_Q_MSIX   26
#define C_Q_ENABLE 28
#define C_Q_NOFF   30
#define C_Q_DESC   32
#define C_Q_AVAIL  40
#define C_Q_USED   48

static uint8_t  c8(struct virtio_dev *v, uint32_t o)  { return *(v->common + o); }
static uint16_t c16(struct virtio_dev *v, uint32_t o) { return *(volatile uint16_t *)(v->common + o); }
static uint32_t c32(struct virtio_dev *v, uint32_t o) { return *(volatile uint32_t *)(v->common + o); }
static void w8(struct virtio_dev *v, uint32_t o, uint8_t x)   { *(v->common + o) = x; }
static void w16(struct virtio_dev *v, uint32_t o, uint16_t x) { *(volatile uint16_t *)(v->common + o) = x; }
static void w32(struct virtio_dev *v, uint32_t o, uint32_t x) { *(volatile uint32_t *)(v->common + o) = x; }
static void w64(struct virtio_dev *v, uint32_t o, uint64_t x) { w32(v, o, (uint32_t)x); w32(v, o + 4, (uint32_t)(x >> 32)); }

uint32_t virtio_cfg32(struct virtio_dev *v, uint32_t o) { return v->cfg && o + 4 <= v->cfg_len ? *(volatile uint32_t *)(v->cfg + o) : 0; }
uint16_t virtio_cfg16(struct virtio_dev *v, uint32_t o) { return v->cfg && o + 2 <= v->cfg_len ? *(volatile uint16_t *)(v->cfg + o) : 0; }
uint8_t  virtio_cfg8(struct virtio_dev *v, uint32_t o)  { return v->cfg && o + 1 <= v->cfg_len ? *(v->cfg + o) : 0; }

int virtio_open(struct virtio_dev *v, struct pci_device *pd)
{
    uint8_t p;
    int guard = 48;
    memset(v, 0, sizeof(*v));
    v->pci = pd;
    pci_enable_device(pd);
    p = pci_read16(pd, PCI_STATUS) & 0x0010 ? (uint8_t)(pci_read8(pd, 0x34) & 0xFC) : 0;
    for (; p >= 0x40 && guard-- > 0; p = (uint8_t)(pci_read8(pd, (uint8_t)(p + 1)) & 0xFC)) {
        uint8_t type, bar;
        uint32_t off, len;
        volatile uint8_t *m;
        if (pci_read8(pd, p) != 0x09) continue;
        type = pci_read8(pd, (uint8_t)(p + 3));
        bar = pci_read8(pd, (uint8_t)(p + 4));
        off = pci_read32(pd, (uint8_t)(p + 8));
        len = pci_read32(pd, (uint8_t)(p + 12));
        if (bar > 5 || !pd->bar[bar] || pd->bar_is_io[bar] || !len) continue;
        if ((type == 1 && (v->common || len < 56)) || (type == 2 && v->notify) || (type == 4 && v->cfg) ||
            (type != 1 && type != 2 && type != 4)) continue;       /* প্রথমটাই নিতে হয় */
        if (len > 0x10000) len = 0x10000;
        m = (volatile uint8_t *)vmm_map_mmio(pd->bar[bar] + off, len);
        if (!m) return -ENOMEM;
        if (type == 1) v->common = m;
        else if (type == 2) { v->notify = m; v->notify_len = len; v->notify_mul = pci_read32(pd, (uint8_t)(p + 16)); }
        else { v->cfg = m; v->cfg_len = len; }
    }
    return v->common && v->notify ? 0 : -ENODEV;
}

uint8_t virtio_status(struct virtio_dev *v) { return c8(v, C_STATUS); }
void virtio_ready(struct virtio_dev *v) { w8(v, C_STATUS, (uint8_t)(c8(v, C_STATUS) | VIRTIO_S_DRIVER_OK)); }
void virtio_fail(struct virtio_dev *v) { w8(v, C_STATUS, (uint8_t)(c8(v, C_STATUS) | VIRTIO_S_FAILED)); }

int virtio_reset(struct virtio_dev *v)
{
    uint64_t t0 = timer_uptime_ms();
    w8(v, C_STATUS, 0);
    while (c8(v, C_STATUS) != 0) {
        if (timer_uptime_ms() - t0 > 5000) return -ETIMEDOUT;
        cpu_pause();
    }
    return 0;
}

int virtio_begin(struct virtio_dev *v, uint64_t want)
{
    uint64_t have;
    int r = virtio_reset(v);
    if (r < 0) return r;
    w8(v, C_STATUS, VIRTIO_S_ACK);
    w8(v, C_STATUS, VIRTIO_S_ACK | VIRTIO_S_DRIVER);
    w32(v, C_DF_SEL, 0);
    have = c32(v, C_DF);
    w32(v, C_DF_SEL, 1);
    have |= (uint64_t)c32(v, C_DF) << 32;
    if (!(have & VIRTIO_F_VERSION_1)) return -ENODEV;
    v->features = have & (want | VIRTIO_F_VERSION_1);
    w32(v, C_GF_SEL, 0);
    w32(v, C_GF, (uint32_t)v->features);
    w32(v, C_GF_SEL, 1);
    w32(v, C_GF, (uint32_t)(v->features >> 32));
    w8(v, C_STATUS, VIRTIO_S_ACK | VIRTIO_S_DRIVER | VIRTIO_S_FEATURES_OK);
    if (!(c8(v, C_STATUS) & VIRTIO_S_FEATURES_OK)) return -EIO;   /* যেমন IOMMU বাধ্যতামূলক */
    w16(v, C_MSIX, 0xFFFF);                      /* config বদলের ইন্টারাপ্ট লাগে না */
    return 0;
}

int virtq_setup(struct virtio_dev *v, struct virtq *q, uint16_t index, uint16_t max)
{
    uint16_t n;
    uint8_t *m;
    uint64_t noff;
    w16(v, C_Q_SEL, index);
    n = c16(v, C_Q_SIZE);
    if (!n) return -ENODEV;
    if (n > max) n = max;
    while (n & (n - 1)) n = (uint16_t)(n & (n - 1));      /* split queue: ২-এর ঘাত */
    if (q->phys && n < q->size) return -EIO;
    if (!q->phys) {
        q->index = index;
        q->size = n;
        q->avail_off = (size_t)n * 16;
        q->used_off = (q->avail_off + 6 + (size_t)n * 2 + 3) & ~(size_t)3;
        q->bytes = q->used_off + 6 + (size_t)n * 8;
        q->phys = pmm_alloc_contiguous((q->bytes + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE, 0);
        if (!q->phys) return -ENOMEM;
    }
    m = (uint8_t *)pmm_phys_to_virt(q->phys);
    memset(m, 0, q->bytes);
    q->desc = (struct vring_desc *)m;
    q->avail = (volatile struct vring_avail *)(m + q->avail_off);
    q->used = (volatile struct vring_used *)(m + q->used_off);
    q->avail_idx = q->last_used = 0;
    noff = (uint64_t)c16(v, C_Q_NOFF) * v->notify_mul;
    if (noff + 2 > v->notify_len) return -EIO;
    q->notify = (volatile uint16_t *)(v->notify + noff);
    w16(v, C_Q_SIZE, q->size);
    w16(v, C_Q_MSIX, 0xFFFF);
    w64(v, C_Q_DESC, q->phys);
    w64(v, C_Q_AVAIL, q->phys + q->avail_off);
    w64(v, C_Q_USED, q->phys + q->used_off);
    w16(v, C_Q_ENABLE, 1);
    return 0;
}

int virtq_set_vector(struct virtio_dev *v, struct virtq *q, uint16_t vec)
{
    w16(v, C_Q_SEL, q->index);
    w16(v, C_Q_MSIX, vec);
    return c16(v, C_Q_MSIX) == vec ? 0 : -EIO;
}

void virtq_push(struct virtq *q, uint16_t head)
{
    q->avail->ring[q->avail_idx & (q->size - 1)] = head;
    q->avail_idx++;
}

void virtq_kick(struct virtq *q)
{
    compiler_barrier();                          /* x86: লেখার ক্রম ঠিকই থাকে */
    q->avail->idx = q->avail_idx;
    cpu_mfence();                                /* idx লেখার পরেই flags পড়া, নইলে দুই পক্ষই ভাবে অন্যজন জেগে */
    if (!(q->used->flags & 1)) {
        q->kicks++;
        *q->notify = q->index;
    }
}

int virtq_pop(struct virtq *q, uint32_t *id, uint32_t *len)
{
    volatile struct vring_used_elem *e;
    if (q->used->idx == q->last_used) return 0;
    compiler_barrier();
    e = &q->used->ring[q->last_used & (q->size - 1)];
    *id = e->id;
    *len = e->len;
    q->last_used++;
    return 1;
}
