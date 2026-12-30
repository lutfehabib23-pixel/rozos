/* rozOS — Intel গিগাবিট আর 2.5G নেটওয়ার্ক কার্ড (ধাপ ৪২ঠ)
 *
 *   igb: 82576, 82580, I350, I210/I211     igc: I225, I226 (2.5 Gb/s), I220/I221
 *
 * দুই পরিবারের নিয়ম প্রায় এক, শুধু কিছু রেজিস্টারের জায়গা আলাদা (struct igb-র ring আর irq)। e1000.c-র কার্ড
 * থেকে তফাত: descriptor "advanced" ধরনের (কার্ড শেষ হলে পুরো ১৬ বাইট বদলে লেখে, তাই ফেরত দেওয়ার সময় ঠিকানা
 * আবার লিখতে হয়), প্রতিটা queue আলাদা করে চালু করতে হয় (RXDCTL/TXDCTL), আর PHY ধরার আগে firmware-এর সাথে
 * semaphore। ক্রম Linux-এর igb/igc আর iPXE-র মতো। একটা RX আর একটা TX queue, MSI (net.c চালু করে)।
 *
 * QEMU-তে শুধু 82576 আছে (-device igb); I210/I350/I225/I226 আসল কার্ডে পরীক্ষা বাকি। তামার তারের (RJ45)
 * মডেলগুলোই আছে, SFP/SerDes নেই। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/net.h>
#include <rozos/pci.h>
#include <rozos/driver.h>
#include <rozos/errno.h>
#include <rozos/pmm.h>
#include <rozos/vmm.h>
#include <rozos/heap.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/timer.h>

#define REG_CTRL      0x0000
#define REG_STATUS    0x0008
#define REG_EECD      0x0010
#define REG_CTRL_EXT  0x0018
#define REG_MDIC      0x0020
#define REG_RCTL      0x0100
#define REG_TCTL      0x0400
#define REG_PHPM      0x0E14
#define REG_RXPBS     0x2404
#define REG_TXPBS     0x3404
#define REG_MTA       0x5200
#define REG_RAL       0x5400
#define REG_RAH       0x5404
#define REG_SWSM      0x5B50
#define REG_SW_FW     0x5B5C
#define REG_UTA       0xA000
/* queue 0: ring->... থেকে দূরত্ব */
#define Q_BAL   0x00
#define Q_BAH   0x04
#define Q_LEN   0x08
#define Q_SRRCTL 0x0C
#define Q_HEAD  0x10
#define Q_TAIL  0x18
#define Q_DCTL  0x28
/* irq->... থেকে দূরত্ব */
#define I_ICR   0x00

#define CTRL_MASTER_DIS (1u << 2)
#define CTRL_SLU     (1u << 6)
#define CTRL_FRCSPD  (1u << 11)
#define CTRL_FRCDPX  (1u << 12)
#define CTRL_RST     (1u << 26)
#define STATUS_LU    (1u << 1)
#define STATUS_MASTER (1u << 19)
#define EECD_AUTO_RD (1u << 9)
#define CTRL_EXT_DRV_LOAD (1u << 28)
#define RCTL_EN      (1u << 1)
#define RCTL_MPE     (1u << 4)            /* সব multicast (IPv6) — e1000.c-র মতো */
#define RCTL_BAM     (1u << 15)
#define RCTL_SECRC   (1u << 26)
#define TCTL_EN      (1u << 1)
#define TCTL_PSP     (1u << 3)
#define TCTL_CT_MASK (0xFFu << 4)
#define TCTL_CT      (0x0Fu << 4)
#define TCTL_RTLC    (1u << 24)
#define DCTL_ENABLE  (1u << 25)
#define DCTL_THRESH  (8u | (8u << 8) | (1u << 16))   /* prefetch ৮, host ৮, প্রতিটা শেষ হতেই লেখা */
#define SRRCTL_2K    (2u | (4u << 8) | (1u << 25))   /* ২ KiB বাফার, advanced, এক বাফারে পুরো ফ্রেম */
#define RAH_AV       (1u << 31)
#define RAH_POOL0    (1u << 18)
#define PHPM_GO_LINKD (1u << 5)
#define IRQS         0x000000DCu          /* LSC | RXSEQ | RXDMT0 | RXO | RX */

#define TXD_LEN_FLAGS 0x2B300000u         /* DEXT | RS | IFCS | EOP | advanced data */
#define RXD_DD       (1u << 0)
#define RXD_EOP      (1u << 1)
#define RXD_RXE      (1u << 31)

#define NUM_DESC     256                  /* × ১৬ বাইট = এক পেজ; 2.5 Gb/s-এ ~১.২ ms-এর ফ্রেম */
#define BUF_SIZE     2048

struct igb_desc {                         /* RX: a = ঠিকানা, c = ০; ফেরত: c = status, d = মাপ (নিচের ১৬ বিট) */
    uint64_t a;                           /* TX: a = ঠিকানা, c = পতাকা | মাপ, d = মোট মাপ << ১৪; ফেরত: d-র বিট ০ = শেষ */
    uint32_t c, d;
};
typedef char igb_desc_size_check[(sizeof(struct igb_desc) == 16) ? 1 : -1];

struct igb {
    struct net_device dev;
    volatile uint8_t *regs;
    uint32_t rxq, txq, irq;               /* queue 0 আর ICR-এর জায়গা (পরিবার অনুযায়ী) */
    int igc, func;
    uint16_t id;
    volatile struct igb_desc *rx, *tx;
    uint8_t *rx_buf[NUM_DESC], *tx_buf[NUM_DESC];
    uint64_t rx_phys[NUM_DESC], tx_phys[NUM_DESC];
    uint8_t tx_used[NUM_DESC];
    unsigned rx_next, tx_next;
    uint64_t tx_waits, tx_full_drop, rx_bad;
    uint16_t phy_id;                      /* 0 = PHY পড়া যায়নি */
};

static const struct pci_match igb_ids[] = {
    PCI_MATCH_ID(0x8086, 0x10C9), PCI_MATCH_ID(0x8086, 0x10E8), PCI_MATCH_ID(0x8086, 0x1526),   /* 82576 (QEMU "igb") */
    PCI_MATCH_ID(0x8086, 0x150E), PCI_MATCH_ID(0x8086, 0x1516),                                 /* 82580 */
    PCI_MATCH_ID(0x8086, 0x1521),                                                               /* I350 */
    PCI_MATCH_ID(0x8086, 0x1533), PCI_MATCH_ID(0x8086, 0x157B), PCI_MATCH_ID(0x8086, 0x1539),   /* I210, I211 */
};
static const struct pci_match igc_ids[] = {
    PCI_MATCH_ID(0x8086, 0x15F2), PCI_MATCH_ID(0x8086, 0x15F3), PCI_MATCH_ID(0x8086, 0x15F8),   /* I225-LM, -V, -I */
    PCI_MATCH_ID(0x8086, 0x3100), PCI_MATCH_ID(0x8086, 0x3101), PCI_MATCH_ID(0x8086, 0x5502),   /* I225-K, -K2, -LMvP */
    PCI_MATCH_ID(0x8086, 0x0D9F), PCI_MATCH_ID(0x8086, 0x15F7),                                 /* I225-IT, I220-V */
    PCI_MATCH_ID(0x8086, 0x125B), PCI_MATCH_ID(0x8086, 0x125C), PCI_MATCH_ID(0x8086, 0x125D),   /* I226-LM, -V, -IT */
    PCI_MATCH_ID(0x8086, 0x3102), PCI_MATCH_ID(0x8086, 0x5503), PCI_MATCH_ID(0x8086, 0x125E),   /* I226-K, -LMvP, I221-V */
};

static inline uint32_t rd(struct igb *e, uint32_t reg) { return *(volatile uint32_t *)(e->regs + reg); }
static inline void wr(struct igb *e, uint32_t reg, uint32_t v) { *(volatile uint32_t *)(e->regs + reg) = v; }
#define IMS(e) ((e)->irq + ((e)->igc ? 0x08u : 0x10u))
#define IMC(e) ((e)->irq + ((e)->igc ? 0x0Cu : 0x18u))

static void us(unsigned n)
{
    while (n--) __asm__ volatile("outb %%al, $0x80" : : "a"(0));                     /* ~১ µs */
}
static void ms(unsigned n)
{
    uint64_t t = timer_uptime_ms();
    while (timer_uptime_ms() - t <= n) __asm__ volatile("pause");
}
/* reg-এর mask বিটগুলো want হওয়া পর্যন্ত, বেশি হলে limit ms; ফেরত 1 = হয়েছে */
static int wait_bits(struct igb *e, uint32_t reg, uint32_t mask, uint32_t want, unsigned limit)
{
    uint64_t t = timer_uptime_ms();
    for (;;) {
        if ((rd(e, reg) & mask) == want) return 1;
        if (timer_uptime_ms() - t > limit) return 0;
        us(10);
    }
}

static void *dma_page(uint64_t *phys)
{
    uint64_t p = pmm_alloc_zeroed_page();
    if (!p) return NULL;
    *phys = p;
    return pmm_phys_to_virt(p);
}

/* ---------- PHY: firmware-ও একই PHY ধরে, তাই আগে semaphore ---------- */

static int sem_get(struct igb *e)
{
    unsigned k;
    if (!wait_bits(e, REG_SWSM, 1, 0, 100)) wr(e, REG_SWSM, rd(e, REG_SWSM) & ~3u);  /* আগের কেউ ধরে রেখে গেছে */
    for (k = 0; k < 2000; k++) {
        wr(e, REG_SWSM, rd(e, REG_SWSM) | 2);
        if (rd(e, REG_SWSM) & 2) return 1;
        us(50);
    }
    wr(e, REG_SWSM, rd(e, REG_SWSM) & ~3u);
    return 0;
}
static uint32_t phy_mask(struct igb *e)
{
    static const uint8_t m[4] = { 0x02, 0x04, 0x20, 0x40 };
    return e->igc ? 0x02 : m[e->func & 3];
}
static int phy_get(struct igb *e)
{
    int k;
    for (k = 0; k < 40; k++) {
        uint32_t m = phy_mask(e), v;
        if (!sem_get(e)) return 0;
        v = rd(e, REG_SW_FW);
        if (!(v & (m | (m << 16)))) {
            wr(e, REG_SW_FW, v | m);
            wr(e, REG_SWSM, rd(e, REG_SWSM) & ~3u);
            return 1;
        }
        wr(e, REG_SWSM, rd(e, REG_SWSM) & ~3u);
        ms(5);
    }
    return 0;
}
static void phy_put(struct igb *e)
{
    if (sem_get(e)) {
        wr(e, REG_SW_FW, rd(e, REG_SW_FW) & ~phy_mask(e));
        wr(e, REG_SWSM, rd(e, REG_SWSM) & ~3u);
    }
}
/* val >= 0: লেখা। ফেরত মান, -1 = হয়নি */
static int mdic(struct igb *e, unsigned reg, int val)
{
    uint32_t v = (reg << 16) | ((e->igc ? 0u : 1u) << 21);
    unsigned k;
    wr(e, REG_MDIC, v | (val >= 0 ? 0x04000000u | (uint32_t)val : 0x08000000u));
    for (k = 0; k < 2000; k++) {
        us(50);
        v = rd(e, REG_MDIC);
        if (v & (1u << 28)) return (v & (1u << 30)) ? -1 : (int)(v & 0xFFFF);
    }
    return -1;
}
/* clause 45 (dev.addr), MDIO-র ১৩/১৪ দিয়ে */
static int mmd(struct igb *e, unsigned dev, unsigned addr, int val)
{
    int r;
    if (mdic(e, 13, (int)dev) < 0 || mdic(e, 14, (int)addr) < 0 || mdic(e, 13, (int)(0x4000 | dev)) < 0) return -1;
    r = mdic(e, 14, val);
    mdic(e, 13, 0);
    return r;
}

/* আগের OS PHY ঘুম পাড়িয়ে গিয়ে থাকতে পারে (Windows/Linux বন্ধের সময় করে); igc-তে 2.5G বিজ্ঞাপনে আছে কিনা।
 * কিছু না পাওয়া গেলেও কার্ড চালু থাকে: MAC reset-এর পরে PHY নিজের জমানো মান দিয়েই সংযোগ করে */
static void phy_setup(struct igb *e)
{
    int c, a, again = 0;
    if (!phy_get(e)) {
        kprintf("[WARN] %s: the PHY is held by firmware - using its settings\n", e->igc ? "igc" : "igb");
        return;
    }
    c = mdic(e, 2, -1);
    if (c > 0 && c != 0xFFFF) e->phy_id = (uint16_t)c;
    c = mdic(e, 0, -1);
    if (c >= 0 && c != 0xFFFF) {
        if (c & 0x0800) { c &= ~0x0800; again = 1; }                                 /* power down */
        if (!(c & 0x1000)) again = 1;                                                /* autoneg বন্ধ */
        if (e->igc && (a = mmd(e, 7, 0x20, -1)) >= 0 && !(a & 0x80)) {               /* MULTI-GBT AN: 2.5G */
            mmd(e, 7, 0x20, a | 0x80);
            again = 1;
        }
        if (!wait_bits(e, REG_STATUS, STATUS_LU, STATUS_LU, 50)) again = 1;          /* সংযোগ রয়ে যায়নি: নতুন করে */
        if (again) mdic(e, 0, c | 0x1200);                                           /* autoneg চালু, আবার শুরু */
    }
    phy_put(e);
}

/* ---------- পাঠানো, নেওয়া ---------- */

static int igb_transmit(struct net_device *dev, const void *frame, size_t len)
{
    struct igb *e = (struct igb *)dev->priv;
    unsigned i = e->tx_next;
    volatile struct igb_desc *d = &e->tx[i];

    if (len > NET_FRAME_MAX) {
        dev->tx_errors++;
        return -1;
    }
    if (e->tx_used[i] && !(d->d & 1)) {      /* ring ভরা: ~৩ ms পর্যন্ত, তারপর ফেলা (TCP আবার পাঠায়) — e1000.c-র মতো */
        unsigned k;
        e->tx_waits++;
        for (k = 0; k < 3000 && !(d->d & 1); k++) {
            if ((k & 255) == 0) wr(e, e->txq + Q_TAIL, i);
            us(1);
        }
        if (!(d->d & 1)) {
            e->tx_full_drop++;
            dev->tx_errors++;
            return -1;
        }
    }
    memcpy(e->tx_buf[i], frame, len);
    if (len < 60) {                          /* Ethernet-এর সবচেয়ে ছোট মাপ (PSP থাকলেও) */
        memset(e->tx_buf[i] + len, 0, 60 - len);
    }
    d->a = e->tx_phys[i];
    d->c = TXD_LEN_FLAGS | (uint32_t)(len < 60 ? 60 : len);
    d->d = (uint32_t)(len < 60 ? 60 : len) << 14;
    e->tx_used[i] = 1;
    __asm__ __volatile__("" : : : "memory");
    e->tx_next = (i + 1) % NUM_DESC;
    wr(e, e->txq + Q_TAIL, e->tx_next);
    dev->tx_packets++;
    dev->tx_bytes += len;
    return 0;
}

static size_t igb_poll(struct net_device *dev, void *buf, size_t max)
{
    struct igb *e = (struct igb *)dev->priv;
    for (;;) {
        unsigned i = e->rx_next;
        volatile struct igb_desc *d = &e->rx[i];
        uint32_t st = d->c;
        size_t len;

        if (!(st & RXD_DD)) return 0;
        __asm__ __volatile__("" : : : "memory");
        len = d->d & 0xFFFF;
        if ((st & RXD_RXE) || !(st & RXD_EOP) || len > max || len > BUF_SIZE) {
            dev->rx_dropped++;
            e->rx_bad++;
            len = 0;
        } else {
            memcpy(buf, e->rx_buf[i], len);
            dev->rx_packets++;
            dev->rx_bytes += len;
        }
        d->a = e->rx_phys[i];                /* কার্ড পুরো descriptor বদলে দিয়েছে */
        d->c = 0;
        d->d = 0;
        __asm__ __volatile__("" : : : "memory");
        e->rx_next = (i + 1) % NUM_DESC;
        wr(e, e->rxq + Q_TAIL, i);
        if (len) return len;
    }
}

static int igb_link(struct net_device *dev)
{
    struct igb *e = (struct igb *)dev->priv;
    return (rd(e, REG_STATUS) & STATUS_LU) != 0;
}

static void igb_diag(struct net_device *dev)
{
    struct igb *e = (struct igb *)dev->priv;
    uint32_t s = rd(e, REG_STATUS), sp = (s >> 6) & 3;
    kprintf("  %s: %04x, link %s %s, status %08x, PHY id %04x\n", dev->name, e->id, (s & STATUS_LU) ? "up" : "down",
            !(s & STATUS_LU) ? "" : e->igc && (s & (1u << 22)) ? "2.5 Gb/s" : sp == 0 ? "10 Mb/s" : sp == 1 ? "100 Mb/s" : "1 Gb/s",
            s, e->phy_id);
    kprintf("  %s: TX ring %d, full %llu times, dropped when full %llu; bad frames received %llu\n", dev->name, NUM_DESC,
            (unsigned long long)e->tx_waits, (unsigned long long)e->tx_full_drop, (unsigned long long)e->rx_bad);
}

static void igb_irq_enable(struct net_device *dev, int on)
{
    struct igb *e = (struct igb *)dev->priv;
    if (on) wr(e, IMS(e), IRQS);
    else wr(e, IMC(e), 0xFFFFFFFF);
}

static void igb_irq_ack(struct net_device *dev)
{
    struct igb *e = (struct igb *)dev->priv;
    uint32_t v = rd(e, e->irq + I_ICR);
    if (v) wr(e, e->irq + I_ICR, v);         /* পড়লে সবসময় মোছে না (GPIE.NSICR); ১ লিখলে মোছে */
}

/* ---------- চালু ---------- */

static int ring_alloc(volatile struct igb_desc **ring, uint64_t *ring_phys, uint8_t **buf, uint64_t *phys)
{
    unsigned i;
    *ring = (volatile struct igb_desc *)dma_page(ring_phys);
    if (!*ring) return 0;
    for (i = 0; i < NUM_DESC; i += 2) {      /* প্রতি পেজে দুটো ২ KiB */
        uint8_t *p = (uint8_t *)dma_page(&phys[i]);
        if (!p) return 0;
        buf[i] = p;
        buf[i + 1] = p + BUF_SIZE;
        phys[i + 1] = phys[i] + BUF_SIZE;
    }
    return 1;
}
static void ring_free(volatile struct igb_desc *ring, uint64_t ring_phys, uint64_t *phys)
{
    unsigned i;
    if (ring) pmm_free_page(ring_phys);
    for (i = 0; i < NUM_DESC; i += 2) if (phys[i]) pmm_free_page(phys[i]);
}

static int mac_ok(uint32_t lo, uint32_t hi)
{
    hi &= 0xFFFF;
    return (lo || hi) && !(lo & 1) && !(lo == 0xFFFFFFFF && hi == 0xFFFF);
}

static int setup_card(struct igb *e)
{
    uint64_t rx_phys = 0, tx_phys = 0;
    uint32_t lo, hi, lo2, hi2, v;
    unsigned i;
    int i21x = e->igc || e->id == 0x1533 || e->id == 0x157B || e->id == 0x1539;

    if (rd(e, REG_STATUS) == 0xFFFFFFFF) return -EIO;
    if (!ring_alloc(&e->rx, &rx_phys, e->rx_buf, e->rx_phys) || !ring_alloc(&e->tx, &tx_phys, e->tx_buf, e->tx_phys)) {
        ring_free(e->rx, rx_phys, e->rx_phys);
        ring_free(e->tx, tx_phys, e->tx_phys);
        return -ENOMEM;
    }
    lo = rd(e, REG_RAL);
    hi = rd(e, REG_RAH);

    /* থামানো: চলমান DMA শেষ হোক, তারপর MAC reset (PHY নয় — সংযোগ থাকলে থেকে যায়) */
    wr(e, IMC(e), 0xFFFFFFFF);
    wr(e, REG_RCTL, 0);
    wr(e, REG_TCTL, TCTL_PSP);
    wr(e, REG_CTRL, rd(e, REG_CTRL) | CTRL_MASTER_DIS);
    wait_bits(e, REG_STATUS, STATUS_MASTER, 0, 80);
    ms(10);
    if (i21x) {                              /* এ দুটো reset-এ ফেরে না: আগের OS বদলে থাকলে কিছুই চলে না (iPXE) */
        wr(e, REG_RXPBS, 0x000000A2);
        wr(e, REG_TXPBS, 0x04000014);
    }
    wr(e, REG_CTRL, (rd(e, REG_CTRL) & ~CTRL_MASTER_DIS) | CTRL_RST);
    ms(5);
    if (!wait_bits(e, REG_CTRL, CTRL_RST, 0, 100)) {
        kprintf("[WARN] igb %04x: reset did not finish\n", e->id);
        ring_free(e->rx, rx_phys, e->rx_phys);
        ring_free(e->tx, tx_phys, e->tx_phys);
        return -EIO;
    }
    wait_bits(e, REG_EECD, EECD_AUTO_RD, EECD_AUTO_RD, 20);   /* NVM থেকে মান আসা; flash ছাড়া কার্ডে না-ও হতে পারে */
    wr(e, IMC(e), 0xFFFFFFFF);
    v = rd(e, e->irq + I_ICR);
    wr(e, e->irq + I_ICR, v);
    wr(e, REG_CTRL_EXT, rd(e, REG_CTRL_EXT) | CTRL_EXT_DRV_LOAD);   /* firmware-কে: ড্রাইভার আছে */

    /* MAC ঠিকানা: reset-এর পরে NVM থেকে; না এলে firmware আগে যা বসিয়েছিল; তা-ও না থাকলে নিজের বানানো */
    lo2 = rd(e, REG_RAL);
    hi2 = rd(e, REG_RAH);
    if (mac_ok(lo2, hi2)) { lo = lo2; hi = hi2; }
    else if (!mac_ok(lo, hi)) {
        uint64_t t = timer_uptime_ns();
        lo = 0x00005202u | (uint32_t)(t << 16);
        hi = (uint32_t)(t >> 16) & 0xFFFF;
        kprintf("[WARN] igb %04x: no MAC address in the card - made one up\n", e->id);
    }
    for (i = 0; i < 4; i++) e->dev.mac[i] = (uint8_t)(lo >> (8 * i));
    e->dev.mac[4] = (uint8_t)hi;
    e->dev.mac[5] = (uint8_t)(hi >> 8);
    wr(e, REG_RAL, lo);
    wr(e, REG_RAH, (hi & 0xFFFF) | RAH_AV | (i21x ? 0 : RAH_POOL0));
    for (i = 0; i < 128; i++) { wr(e, REG_MTA + i * 4, 0); wr(e, REG_UTA + i * 4, 0); }

    wr(e, REG_CTRL, (rd(e, REG_CTRL) & ~(CTRL_FRCSPD | CTRL_FRCDPX)) | CTRL_SLU);
    if (!e->igc && e->id != 0x10C9 && e->id != 0x10E8 && e->id != 0x1526)
        wr(e, REG_PHPM, rd(e, REG_PHPM) & ~PHPM_GO_LINKD);
    phy_setup(e);

    /* TX */
    wr(e, e->txq + Q_DCTL, 0);
    v = rd(e, REG_TCTL);
    wr(e, REG_TCTL, (v & ~TCTL_CT_MASK) | TCTL_CT | TCTL_PSP | TCTL_RTLC | TCTL_EN);
    wr(e, e->txq + Q_LEN, NUM_DESC * sizeof(struct igb_desc));
    wr(e, e->txq + Q_BAL, (uint32_t)tx_phys);
    wr(e, e->txq + Q_BAH, (uint32_t)(tx_phys >> 32));
    wr(e, e->txq + Q_HEAD, 0);
    wr(e, e->txq + Q_TAIL, 0);
    wr(e, e->txq + Q_DCTL, DCTL_THRESH | DCTL_ENABLE);

    /* RX: মাপ বিট ০ = ২ KiB; লম্বা ফ্রেম (LPE) বন্ধ */
    wr(e, e->rxq + Q_DCTL, 0);
    wr(e, REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_MPE | RCTL_SECRC);
    for (i = 0; i < NUM_DESC; i++) e->rx[i].a = e->rx_phys[i];
    wr(e, e->rxq + Q_BAL, (uint32_t)rx_phys);
    wr(e, e->rxq + Q_BAH, (uint32_t)(rx_phys >> 32));
    wr(e, e->rxq + Q_LEN, NUM_DESC * sizeof(struct igb_desc));
    wr(e, e->rxq + Q_HEAD, 0);
    wr(e, e->rxq + Q_TAIL, 0);
    wr(e, e->rxq + Q_SRRCTL, SRRCTL_2K);
    wr(e, e->rxq + Q_DCTL, DCTL_THRESH | DCTL_ENABLE);
    if (!wait_bits(e, e->rxq + Q_DCTL, DCTL_ENABLE, DCTL_ENABLE, 20) ||
        !wait_bits(e, e->txq + Q_DCTL, DCTL_ENABLE, DCTL_ENABLE, 20))
        kprintf("[WARN] igb %04x: a queue did not start (rx %08x, tx %08x)\n", e->id, rd(e, e->rxq + Q_DCTL), rd(e, e->txq + Q_DCTL));
    __asm__ __volatile__("" : : : "memory");
    wr(e, e->rxq + Q_TAIL, NUM_DESC - 1);    /* queue চালুর পরে — আগে লিখলে হারায় */
    return 0;
}

static const char *model(uint16_t id)
{
    switch (id) {
    case 0x10C9: case 0x10E8: case 0x1526: return "igb (82576)";
    case 0x150E: case 0x1516: return "igb (82580)";
    case 0x1521: return "igb (I350)";
    case 0x1533: case 0x157B: return "igb (I210)";
    case 0x1539: return "igb (I211)";
    case 0x15F7: return "igc (I220)";
    case 0x125E: return "igc (I221)";
    case 0x125B: case 0x125C: case 0x125D: case 0x3102: case 0x5503: return "igc (I226)";
    }
    return "igc (I225)";
}

static int probe(struct pci_device *pd, int igc)
{
    struct igb *e;
    int r;
    if (!pd->bar[0] || pd->bar_is_io[0]) return -ENODEV;
    pci_set_power_d0(pd);
    pci_enable_device(pd);
    e = (struct igb *)kzalloc(sizeof(*e));
    if (!e) return -ENOMEM;
    e->id = pd->device_id;
    e->igc = igc;
    e->func = pd->func;
    e->rxq = igc ? 0xC000 : 0x2800;
    e->txq = igc ? 0xE000 : 0x3800;
    e->irq = igc ? 0x1500 : 0x00C0;
    e->regs = (volatile uint8_t *)vmm_map_mmio(pd->bar[0], 0x20000);
    r = e->regs ? setup_card(e) : -ENOMEM;
    if (r < 0) {
        kprintf("[WARN] %s %04x: setup failed (%d)\n", igc ? "igc" : "igb", pd->device_id, r);
        kfree(e);
        return r;
    }
    e->dev.driver = model(e->id);
    e->dev.transmit = igb_transmit;
    e->dev.poll = igb_poll;
    e->dev.link_status = igb_link;
    e->dev.diag = igb_diag;
    e->dev.priv = e;
    e->dev.pci = pd;
    e->dev.irq_enable = igb_irq_enable;
    e->dev.irq_ack = igb_irq_ack;
    e->dev.link_up = igb_link(&e->dev);
    r = net_register_device(&e->dev);
    return r == 0 ? 0 : -EIO;
}
static int igb_probe(struct pci_device *pd) { return probe(pd, 0); }
static int igc_probe(struct pci_device *pd) { return probe(pd, 1); }

static struct pci_driver igb_driver = {
    .name = "igb", .ids = igb_ids, .nids = sizeof(igb_ids) / sizeof(igb_ids[0]), .probe = igb_probe
};
static struct pci_driver igc_driver = {
    .name = "igc", .ids = igc_ids, .nids = sizeof(igc_ids) / sizeof(igc_ids[0]), .probe = igc_probe
};

int igb_init(void)
{
    int a = pci_driver_register(&igb_driver), b = pci_driver_register(&igc_driver);
    return (a < 0 ? 0 : a) + (b < 0 ? 0 : b);
}
