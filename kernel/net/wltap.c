/* rozOS — wlan0: WiFi-র জন্য "নকল" নেটওয়ার্ক কার্ড (ধাপ ৩৬খ)
 *
 * আসল চিপ চালায় userland-এর rozwifid (/dev/rtw0); এখানে শুধু lwIP-এর একটা সাধারণ net_device, যার
 * ফ্রেম যায়-আসে /dev/wlan0 দিয়ে (Linux-এর TAP-এর মতো):
 *   read()                     lwIP যে ethernet ফ্রেম পাঠাতে চায় (একবারে একটা; poll-এ POLLIN)
 *   write('F' + ফ্রেম)         বাতাস থেকে আসা ফ্রেম (ethernet রূপে) lwIP-কে
 *   write('U' + MAC[6])        যুক্ত হলো — link up (DHCP নিজে শুরু হয়, netd দেখে)
 *   write('D')                 বিচ্ছিন্ন — link down
 * বুটে সবসময় নিবন্ধিত (ডোঙ্গল পরে লাগালেও lwIP-এ জায়গা থাকে), তাই LAN না থাকলেও lwIP চালু হয়।
 * netd যেন ১ ms poll-এ না পড়ে: irq_vector-এ নকল মান, প্রতিটা ফ্রেমে irqs++ আর sched_event()।
 * ধাপ ৩৭ধ: একই ব্যবস্থার দুটো কপি — wlan0 (rozwifid, আগের মতোই) আর bnep0 (rozbtd, Bluetooth PAN: ফোনের
 * ইন্টারনেট)। আগের static ring/lock/link/dev এখন struct wtap-এর ভেতরে; /dev-এর ctx = কোন কপি।
 * ধাপ ৪১ষ: তৃতীয় কপি usb0 (ফোনের USB tethering, CDC ECM) — userland নয়, xhci.c নিজে চালায় (usbtap_*), তাই
 * /dev-এ কিছু নেই; lwIP ফ্রেম দিলে kick() usbd-কে জাগায়। */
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

/* আগে: static struct wt_ring to_air, from_air; static spinlock_t wt_lock; static volatile uint64_t wt_wq;
 *       static volatile int wt_link, wt_have_reader; static struct net_device wt_dev; */
struct wtap {
    struct wt_ring to_air, from_air;                  /* to_air: lwIP → rozwifid/rozbtd, from_air: উল্টো */
    spinlock_t lock;
    volatile uint64_t wq;
    volatile int link;
    struct net_device dev;
    void (*kick)(void);                               /* ধাপ ৪১ষ: usb0 — পাঠানোর ফ্রেম এসেছে (NULL = /dev-এর পাঠক) */
    const char *name, *what;                          /* "wlan0" / "WiFi through rozwifid" */
};
static struct wtap TAP[3] = { { .lock = SPINLOCK_INIT }, { .lock = SPINLOCK_INIT }, { .lock = SPINLOCK_INIT } };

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
    struct wtap *t = (struct wtap *)dev->priv;
    uint64_t f;
    int r;
    if (!t->link || len > NET_FRAME_MAX) { dev->tx_errors++; return -1; }
    f = spin_lock_irqsave(&t->lock);
    r = r_put(&t->to_air, (const uint8_t *)frame, (uint32_t)len);
    spin_unlock_irqrestore(&t->lock, f);
    if (r < 0) { dev->tx_errors++; return -1; }
    dev->tx_packets++;
    dev->tx_bytes += len;
    if (t->kick) t->kick();                              /* ৪১ষ */
    else sched_wq_wake(&t->wq);
    return 0;
}

static size_t wt_poll(struct net_device *dev, void *buf, size_t max)
{
    struct wtap *t = (struct wtap *)dev->priv;
    uint64_t f = spin_lock_irqsave(&t->lock);
    uint32_t n = r_get(&t->from_air, (uint8_t *)buf, (uint32_t)max);
    spin_unlock_irqrestore(&t->lock, f);
    if (n) { dev->rx_packets++; dev->rx_bytes += n; }
    return n;
}

static int wt_link_status(struct net_device *dev)
{
    return ((struct wtap *)dev->priv)->link;
}

/* ---- /dev/wlan0 (rozwifid) ---- */
static int64_t wt_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    struct wtap *t = (struct wtap *)ctx;
    (void)off;
    for (;;) {
        uint64_t seen = t->wq, f = spin_lock_irqsave(&t->lock);
        uint32_t n = r_used(&t->to_air) >= 2 ? r_get(&t->to_air, (uint8_t *)buf, (uint32_t)len) : 0;
        int had = r_used(&t->to_air) >= 2;
        spin_unlock_irqrestore(&t->lock, f);
        if (n) return (int64_t)n;
        if (had) continue;                                   /* ছোট বাফারের জন্য বাদ পড়ল — পরেরটা */
        if (sched_should_abort()) return -EINTR;
        sched_wq_wait(&t->wq, seen, 250);
    }
}

static int64_t wt_write(void *ctx, uint64_t off, const void *buf, size_t len)
{
    struct wtap *t = (struct wtap *)ctx;
    const uint8_t *p = (const uint8_t *)buf;
    (void)off;
    if (len < 1) return -EINVAL;
    if (p[0] == 'F') {
        uint64_t f;
        int r;
        if (len < 15 || len - 1 > NET_FRAME_MAX) return -EINVAL;
        f = spin_lock_irqsave(&t->lock);
        r = r_put(&t->from_air, p + 1, (uint32_t)(len - 1));
        spin_unlock_irqrestore(&t->lock, f);
        if (r < 0) { t->dev.rx_dropped++; return (int64_t)len; }
        t->dev.irqs++;                                       /* netd-র "ইন্টারাপ্ট আসছে" পাহারার জন্য */
        sched_event();
        return (int64_t)len;
    }
    if (p[0] == 'U' && len >= 7) {
        memcpy(t->dev.mac, p + 1, 6);
        t->link = 1;
        sched_event();
        return (int64_t)len;
    }
    if (p[0] == 'D') {
        uint64_t f = spin_lock_irqsave(&t->lock);
        t->link = 0;
        t->to_air.h = t->to_air.t = 0;
        t->from_air.h = t->from_air.t = 0;
        spin_unlock_irqrestore(&t->lock, f);
        sched_event();
        return (int64_t)len;
    }
    return -EINVAL;
}

static int wt_devpoll(void *ctx, int events)
{
    struct wtap *t = (struct wtap *)ctx;
    int r = VFS_POLLOUT;
    (void)events;
    if (r_used(&t->to_air) >= 2) r |= VFS_POLLIN;
    return r;
}

static void wt_diag(struct net_device *dev)
{
    struct wtap *t = (struct wtap *)dev->priv;
    if (t->kick) kprintf("  %s: %s, link %s, waiting to send %u bytes, received and waiting %u bytes\n", t->name, t->what,
                         t->link ? "up" : "down", r_used(&t->to_air), r_used(&t->from_air));   /* ৪১ষ */
    else kprintf("  %s: %s (/dev/%s), link %s, waiting to air %u bytes, from air %u bytes\n", t->name, t->what, t->name,
            t->link ? "up" : "down", r_used(&t->to_air), r_used(&t->from_air));
}

/* ধাপ ৩৭ধ: এক কপি চালু করা (আগে wltap_init-এর ভেতরের কাজ, শুধু wlan0-র জন্য) */
static int tap_init(struct wtap *t, const char *name, const char *driver, const char *what)
{
    memset(&t->dev, 0, sizeof t->dev);
    t->name = name;
    t->what = what;
    t->dev.driver = driver;
    t->dev.mac[0] = 0x02;                                    /* rozwifid/rozbtd আসল MAC দেবে */
    t->dev.transmit = wt_transmit;
    t->dev.poll = wt_poll;
    t->dev.link_status = wt_link_status;
    t->dev.diag = wt_diag;
    t->dev.priv = t;
    if (net_register_device(&t->dev) < 0) return 0;
    memcpy(t->dev.name, name, strlen(name) + 1);
    if (t->kick) return 1;                                   /* ৪১ষ: usb0 — /dev নেই */
    devfs_register(name, wt_read, wt_write, t);
    devfs_set_poll(name, wt_devpoll);
    return 1;
}

int wltap_init(void)
{
    return tap_init(&TAP[0], "wlan0", "wifi", "WiFi through rozwifid");
}

/* ধাপ ৩৭ধ: bnep0 — Bluetooth PAN (rozbtd)। wlan0-র পরে (কার্ড কম থাকলে জায়গা না পেলে নেই) */
int bnep_tap_init(void)
{
    return tap_init(&TAP[1], "bnep0", "bt-pan", "Bluetooth PAN through rozbtd");
}

/* ================= ধাপ ৪১ষ: usb0 — xhci.c (un_*) চালায় ================= */
int usbtap_init(void (*kick)(void))
{
    TAP[2].kick = kick;
    return tap_init(&TAP[2], "usb0", "usb-net", "phone or USB network");
}

/* link: mac = যুক্ত (DHCP নিজে শুরু হয়), NULL = বিচ্ছিন্ন */
int usbtap_ready(void) { return TAP[2].dev.name[0] == 'u'; }   /* net_init হয়েছে (USB আগেও চালু হতে পারে) */

void usbtap_link(const uint8_t *mac)
{
    uint8_t m[7];
    m[0] = mac ? 'U' : 'D';
    if (mac) memcpy(m + 1, mac, 6);
    wt_write(&TAP[2], 0, m, mac ? 7 : 1);
}

/* USB থেকে আসা ফ্রেম (handle_events থেকেও ডাকা হয়: শুধু spinlock) */
void usbtap_rx(const uint8_t *frame, uint32_t len)
{
    struct wtap *t = &TAP[2];
    uint64_t f;
    int r;
    if (!t->link || len < 14 || len > NET_FRAME_MAX) { t->dev.rx_dropped++; return; }
    f = spin_lock_irqsave(&t->lock);
    r = r_put(&t->from_air, frame, len);
    spin_unlock_irqrestore(&t->lock, f);
    if (r < 0) { t->dev.rx_dropped++; return; }
    t->dev.irqs++;
}
void usbtap_rx_done(void) { sched_event(); }         /* একগুচ্ছ ফ্রেমের পরে একবার */

/* পাঠানোর পরের ফ্রেম buf-এ; ০ = নেই */
uint32_t usbtap_tx(uint8_t *buf, uint32_t max)
{
    struct wtap *t = &TAP[2];
    uint64_t f = spin_lock_irqsave(&t->lock);
    uint32_t n = 0;
    while (r_used(&t->to_air) >= 2 && !n) n = r_get(&t->to_air, buf, max);
    spin_unlock_irqrestore(&t->lock, f);
    return n;
}

/* net.c: MSI-র চেষ্টা শেষে — wlan0 (আর bnep0) ঘটনা দিয়ে জাগায়, তাই ১ ms poll লাগে না */
void wltap_mark_evented(void)
{
    TAP[0].dev.irq_vector = 0xFE;
    if (TAP[1].name) TAP[1].dev.irq_vector = 0xFE;           /* ৩৭ধ */
    if (TAP[2].name) TAP[2].dev.irq_vector = 0xFE;           /* ৪১ষ */
}
