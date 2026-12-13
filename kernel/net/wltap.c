/* rozOS — wlan0: WiFi-র জন্য "নকল" নেটওয়ার্ক কার্ড (ধাপ ৩৬খ)
 *
 * আসল চিপ চালায় userland-এর rozwifid (/dev/rtw0); এখানে শুধু lwIP-এর একটা সাধারণ net_device, যার
 * ফ্রেম যায়-আসে /dev/wlan0 দিয়ে (Linux-এর TAP-এর মতো):
 *   read()                     lwIP যে ethernet ফ্রেম পাঠাতে চায় (একবারে একটা; poll-এ POLLIN)
 *   write('F' + ফ্রেম)         বাতাস থেকে আসা ফ্রেম (ethernet রূপে) lwIP-কে
 *   write('U' + MAC[6])        যুক্ত হলো — link up (DHCP নিজে শুরু হয়, netd দেখে)
 *   write('D')                 বিচ্ছিন্ন — link down
 * বুটে সবসময় নিবন্ধিত (ডোঙ্গল পরে লাগালেও lwIP-এ জায়গা থাকে), তাই LAN না থাকলেও lwIP চালু হয়।
 * netd যেন ১ ms poll-এ না পড়ে: irq_vector-এ নকল মান, প্রতিটা ফ্রেমে irqs++ আর sched_event()। */
#include <stdint.h>
#include <stddef.h>
#include <rozos/net.h>
#include <rozos/devfs.h>
#include <rozos/spinlock.h>
#include <rozos/sched.h>
#include <rozos/errno.h>
#include <rozos/printf.h>
#include <rozos/vfs.h>
#include <rozos/string.h>

#define WT_RING 262144u

struct wt_ring {
    uint8_t buf[WT_RING];
    volatile uint32_t h, t;
};

static struct wt_ring to_air, from_air;               /* to_air: lwIP → rozwifid, from_air: উল্টো */
static spinlock_t wt_lock = SPINLOCK_INIT;
static volatile uint64_t wt_wq;
static volatile int wt_link, wt_have_reader;
static struct net_device wt_dev;

static uint32_t r_used(struct wt_ring *r) { return (r->h - r->t) % WT_RING; }

static int r_put(struct wt_ring *r, const uint8_t *p, uint32_t n)
{
    uint32_t i;
    if (WT_RING - 1 - r_used(r) < n + 2) return -1;
    r->buf[r->h] = (uint8_t)n; r->h = (r->h + 1) % WT_RING;
    r->buf[r->h] = (uint8_t)(n >> 8); r->h = (r->h + 1) % WT_RING;
    for (i = 0; i < n; i++) { r->buf[r->h] = p[i]; r->h = (r->h + 1) % WT_RING; }
    return 0;
}

static uint32_t r_get(struct wt_ring *r, uint8_t *o, uint32_t max)
{
    uint32_t n, i;
    if (r_used(r) < 2) return 0;
    n = r->buf[r->t] | (uint32_t)r->buf[(r->t + 1) % WT_RING] << 8;
    r->t = (r->t + 2) % WT_RING;
    for (i = 0; i < n; i++) {
        if (i < max) o[i] = r->buf[r->t];
        r->t = (r->t + 1) % WT_RING;
    }
    return n <= max ? n : 0;
}

/* ---- net_device (netd ডাকে) ---- */
static int wt_transmit(struct net_device *dev, const void *frame, size_t len)
{
    uint64_t f;
    int r;
    if (!wt_link || len > NET_FRAME_MAX) { dev->tx_errors++; return -1; }
    f = spin_lock_irqsave(&wt_lock);
    r = r_put(&to_air, (const uint8_t *)frame, (uint32_t)len);
    spin_unlock_irqrestore(&wt_lock, f);
    if (r < 0) { dev->tx_errors++; return -1; }
    dev->tx_packets++;
    dev->tx_bytes += len;
    sched_wq_wake(&wt_wq);
    return 0;
}

static size_t wt_poll(struct net_device *dev, void *buf, size_t max)
{
    uint64_t f = spin_lock_irqsave(&wt_lock);
    uint32_t n = r_get(&from_air, (uint8_t *)buf, (uint32_t)max);
    spin_unlock_irqrestore(&wt_lock, f);
    if (n) { dev->rx_packets++; dev->rx_bytes += n; }
    return n;
}

static int wt_link_status(struct net_device *dev)
{
    (void)dev;
    return wt_link;
}

/* ---- /dev/wlan0 (rozwifid) ---- */
static int64_t wt_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    (void)ctx; (void)off;
    for (;;) {
        uint64_t seen = wt_wq, f = spin_lock_irqsave(&wt_lock);
        uint32_t n = r_used(&to_air) >= 2 ? r_get(&to_air, (uint8_t *)buf, (uint32_t)len) : 0;
        int had = r_used(&to_air) >= 2;
        spin_unlock_irqrestore(&wt_lock, f);
        if (n) return (int64_t)n;
        if (had) continue;                                   /* ছোট বাফারের জন্য বাদ পড়ল — পরেরটা */
        if (sched_should_abort()) return -EINTR;
        sched_wq_wait(&wt_wq, seen, 250);
    }
}

static int64_t wt_write(void *ctx, uint64_t off, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    (void)ctx; (void)off;
    if (len < 1) return -EINVAL;
    if (p[0] == 'F') {
        uint64_t f;
        int r;
        if (len < 15 || len - 1 > NET_FRAME_MAX) return -EINVAL;
        f = spin_lock_irqsave(&wt_lock);
        r = r_put(&from_air, p + 1, (uint32_t)(len - 1));
        spin_unlock_irqrestore(&wt_lock, f);
        if (r < 0) { wt_dev.rx_dropped++; return (int64_t)len; }
        wt_dev.irqs++;                                       /* netd-র "ইন্টারাপ্ট আসছে" পাহারার জন্য */
        sched_event();
        return (int64_t)len;
    }
    if (p[0] == 'U' && len >= 7) {
        memcpy(wt_dev.mac, p + 1, 6);
        wt_link = 1;
        sched_event();
        return (int64_t)len;
    }
    if (p[0] == 'D') {
        uint64_t f = spin_lock_irqsave(&wt_lock);
        wt_link = 0;
        to_air.h = to_air.t = 0;
        from_air.h = from_air.t = 0;
        spin_unlock_irqrestore(&wt_lock, f);
        sched_event();
        return (int64_t)len;
    }
    return -EINVAL;
}

static int wt_devpoll(void *ctx, int events)
{
    int r = VFS_POLLOUT;
    (void)ctx; (void)events;
    if (r_used(&to_air) >= 2) r |= VFS_POLLIN;
    return r;
}

static void wt_diag(struct net_device *dev)
{
    (void)dev;
    kprintf("  wlan0: WiFi through rozwifid (/dev/wlan0), link %s, waiting to air %u bytes, from air %u bytes\n",
            wt_link ? "up" : "down", r_used(&to_air), r_used(&from_air));
}

int wltap_init(void)
{
    memset(&wt_dev, 0, sizeof wt_dev);
    wt_dev.driver = "wifi";
    wt_dev.mac[0] = 0x02;                                    /* rozwifid আসল MAC দেবে */
    wt_dev.transmit = wt_transmit;
    wt_dev.poll = wt_poll;
    wt_dev.link_status = wt_link_status;
    wt_dev.diag = wt_diag;
    if (net_register_device(&wt_dev) < 0) return 0;
    memcpy(wt_dev.name, "wlan0", 6);
    devfs_register("wlan0", wt_read, wt_write, NULL);
    devfs_set_poll("wlan0", wt_devpoll);
    return 1;
}

/* net.c: MSI-র চেষ্টা শেষে — wlan0 ঘটনা দিয়ে জাগায়, তাই ১ ms poll লাগে না */
void wltap_mark_evented(void)
{
    wt_dev.irq_vector = 0xFE;
}
