/* rozOS — virtio নেটওয়ার্ক কার্ড (ধাপ ৪২ট), rozos/virtio.h দেখুন
 *
 * queue 0 = আসা, 1 = যাওয়া। প্রতি descriptor-এ একটা ২ KiB বাফার: ১২ বাইট header (virtio_net_hdr), তারপর ফ্রেম।
 * কার্ডের checksum/বড়-প্যাকেটের সুবিধা চাওয়া হয় না — lwIP সব নিজে করে, তাই header সবসময় শূন্য।
 * net.c-র নিয়ম: transmit আর poll দুটোই net_lock-এর ভেতরে, তাই এখানে আলাদা lock নেই। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/virtio.h>
#include <rozos/net.h>
#include <rozos/pci.h>
#include <rozos/driver.h>
#include <rozos/pmm.h>
#include <rozos/heap.h>
#include <rozos/timer.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <arch/x86_64/cpu.h>

#define NET_F_MAC    (1ull << 5)
#define NET_F_STATUS (1ull << 16)
#define HDR    12
#define BUF_SZ 2048
#define NUM_RX 256
#define NUM_TX 128
#define RX_BATCH 16                              /* এতগুলো বাফার জমলে তবে ফেরত (একবারে এক barrier) */

struct vnet {
    struct net_device dev;
    struct virtio_dev v;
    struct virtq rx, tx;
    uint8_t *rx_buf[NUM_RX], *tx_buf[NUM_TX];
    uint16_t tx_free[NUM_TX];
    unsigned tx_nfree, rx_held;
    uint64_t tx_waits, tx_full_drop, rx_bad, link_ms;
    int link, dead;
};

static void tx_reap(struct vnet *n)
{
    uint32_t id, len;
    while (virtq_pop(&n->tx, &id, &len))
        if (id < n->tx.size && n->tx_nfree < n->tx.size) n->tx_free[n->tx_nfree++] = (uint16_t)id;
}

static int vnet_transmit(struct net_device *dev, const void *frame, size_t len)
{
    struct vnet *n = (struct vnet *)dev->priv;
    uint16_t id;
    if (n->dead || len > NET_FRAME_MAX) {
        dev->tx_errors++;
        return -1;
    }
    tx_reap(n);
    if (!n->tx_nfree) {                          /* ভরা: ~৩ ms পর্যন্ত, তারপর ফেলা (TCP আবার পাঠায়) — e1000-এর মতো */
        unsigned k;
        n->tx_waits++;
        *n->tx.notify = n->tx.index;
        for (k = 0; k < 3000 && !n->tx_nfree; k++) {
            __asm__ volatile("outb %%al, $0x80" : : "a"(0) : "memory");
            tx_reap(n);
        }
        if (!n->tx_nfree) {
            n->tx_full_drop++;
            dev->tx_errors++;
            return -1;
        }
    }
    id = n->tx_free[--n->tx_nfree];
    memcpy(n->tx_buf[id] + HDR, frame, len);     /* header শূন্যই থাকে */
    n->tx.desc[id].len = (uint32_t)(HDR + len);
    virtq_push(&n->tx, id);
    virtq_kick(&n->tx);
    dev->tx_packets++;
    dev->tx_bytes += len;
    return 0;
}

static void rx_give(struct vnet *n)
{
    if (!n->rx_held) return;
    n->rx_held = 0;
    virtq_kick(&n->rx);
}

static size_t vnet_poll(struct net_device *dev, void *buf, size_t max)
{
    struct vnet *n = (struct vnet *)dev->priv;
    uint32_t id, len;
    if (n->dead) return 0;
    while (virtq_pop(&n->rx, &id, &len)) {
        size_t got = 0;
        if (id >= n->rx.size) {                  /* যন্ত্র ভুল নম্বর দিল: এই বাফার আর ফেরত দেওয়া যায় না */
            n->rx_bad++;
            continue;
        }
        if (len > HDR && len <= BUF_SZ && len - HDR <= max) {
            got = len - HDR;
            memcpy(buf, n->rx_buf[id] + HDR, got);
            dev->rx_packets++;
            dev->rx_bytes += got;
        } else {
            dev->rx_dropped++;
        }
        virtq_push(&n->rx, (uint16_t)id);
        if (++n->rx_held >= RX_BATCH) rx_give(n);
        if (got) return got;
    }
    rx_give(n);
    return 0;
}

static int vnet_link(struct net_device *dev)
{
    struct vnet *n = (struct vnet *)dev->priv;
    uint64_t now = timer_uptime_ms();
    if (n->dead) return 0;
    if (!(n->v.features & NET_F_STATUS)) return 1;
    if (n->link < 0 || now - n->link_ms >= 200) {    /* প্রতিবার পড়া মানে VM থেকে বেরোনো — ২০০ ms-এ একবার */
        n->link_ms = now;
        n->link = virtio_cfg16(&n->v, 6) & 1;
    }
    return n->link;
}

static void vnet_diag(struct net_device *dev)
{
    struct vnet *n = (struct vnet *)dev->priv;
    kprintf("  %s: virtio-net, features %llx, status %02x\n", dev->name, (unsigned long long)n->v.features, virtio_status(&n->v));
    kprintf("    RX ring %u, doorbells %llu, bad %llu; TX ring %u, doorbells %llu, full %llu times, dropped when full %llu\n",
            n->rx.size, (unsigned long long)n->rx.kicks, (unsigned long long)n->rx_bad, n->tx.size,
            (unsigned long long)n->tx.kicks, (unsigned long long)n->tx_waits, (unsigned long long)n->tx_full_drop);
}

static void vnet_irq_enable(struct net_device *dev, int on)
{
    struct vnet *n = (struct vnet *)dev->priv;
    if (on && virtq_set_vector(&n->v, &n->rx, 0) < 0) kprintf("[WARN] %s: virtio gave no interrupt vector\n", dev->name);
    n->rx.avail->flags = on ? 0 : 1;             /* 1 = ইন্টারাপ্ট লাগবে না */
}

static void vnet_irq_ack(struct net_device *dev) { (void)dev; }     /* MSI-X: মোছার কিছু নেই */

static int bufs(struct virtq *q, uint8_t **b, uint16_t flags)
{
    unsigned i;
    for (i = 0; i < q->size; i += 2) {
        uint64_t p = pmm_alloc_zeroed_page();
        if (!p) return -ENOMEM;
        b[i] = (uint8_t *)pmm_phys_to_virt(p);
        b[i + 1] = b[i] + BUF_SZ;
        q->desc[i].addr = p;
        q->desc[i + 1].addr = p + BUF_SZ;
        q->desc[i].len = q->desc[i + 1].len = BUF_SZ;
        q->desc[i].flags = q->desc[i + 1].flags = flags;
    }
    return 0;
}

static int setup(struct vnet *n)
{
    unsigned i;
    int r = virtio_begin(&n->v, NET_F_MAC | NET_F_STATUS);
    if (r < 0) return r;
    if ((r = virtq_setup(&n->v, &n->rx, 0, NUM_RX)) < 0 || (r = virtq_setup(&n->v, &n->tx, 1, NUM_TX)) < 0) return r;
    if (n->rx.size < 2 || n->tx.size < 2) return -EIO;
    if (bufs(&n->rx, n->rx_buf, VRING_WRITE) < 0 || bufs(&n->tx, n->tx_buf, 0) < 0) return -ENOMEM;
    n->rx.avail->flags = 1;
    n->tx.avail->flags = 1;                      /* পাঠানো শেষের খবর লাগে না, পরের পাঠানোয় দেখা হয় */
    for (i = 0; i < n->tx.size; i++) n->tx_free[n->tx_nfree++] = (uint16_t)i;
    if (n->v.features & NET_F_MAC) for (i = 0; i < 6; i++) n->dev.mac[i] = virtio_cfg8(&n->v, i);
    else {                                       /* MAC দেয়নি: নিজের বানানো (locally administered) */
        uint64_t t = cpu_rdtsc();
        n->dev.mac[0] = 0x52;
        for (i = 1; i < 6; i++) n->dev.mac[i] = (uint8_t)(t >> (8 * i));
    }
    virtio_ready(&n->v);
    for (i = 0; i < n->rx.size; i++) virtq_push(&n->rx, (uint16_t)i);
    virtq_kick(&n->rx);
    return 0;
}

static int vnet_probe(struct pci_device *pd)
{
    struct vnet *n = (struct vnet *)kzalloc(sizeof(*n));
    int r;
    if (!n) return -ENOMEM;
    r = virtio_open(&n->v, pd);
    if (r < 0) {
        kprintf("[WARN] virtio-net %04x: no virtio 1.0 registers (very old virtual machine)\n", pd->device_id);
        kfree(n);
        return -EIO;
    }
    r = setup(n);
    if (r < 0) {
        kprintf("[WARN] virtio-net: setup failed (%d)\n", r);
        virtio_reset(&n->v);
        virtio_fail(&n->v);
        return r == -ENODEV ? -EIO : r;          /* ring-এর মেমোরি হারায়, বিপদ নয় (একবারই) */
    }
    n->link = -1;
    n->dev.driver = "virtio-net";
    n->dev.transmit = vnet_transmit;
    n->dev.poll = vnet_poll;
    n->dev.link_status = vnet_link;
    n->dev.diag = vnet_diag;
    n->dev.priv = n;
    n->dev.pci = pd;
    n->dev.irq_enable = vnet_irq_enable;
    n->dev.irq_ack = vnet_irq_ack;
    n->dev.link_up = vnet_link(&n->dev);
    if (net_register_device(&n->dev) != 0) {
        n->dead = 1;
        virtio_reset(&n->v);
        return -EIO;
    }
    return 0;
}

static const struct pci_match vnet_ids[] = { PCI_MATCH_ID(0x1AF4, 0x1041), PCI_MATCH_ID(0x1AF4, 0x1000) };   /* modern, transitional */
static struct pci_driver vnet_driver = { .name = "virtio-net", .ids = vnet_ids, .nids = 2, .probe = vnet_probe };

int virtio_net_init(void)
{
    int n = pci_driver_register(&vnet_driver);
    return n < 0 ? 0 : n;
}
