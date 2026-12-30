/* rozOS — Intel e1000 / e1000e নেটওয়ার্ক কার্ড (ধাপ ৯)
 *
 * QEMU-র q35-এর ডিফল্ট কার্ড 82574L (8086:10D3, "e1000e"), i440fx-এর 82540EM
 * (8086:100E) — দুটোই "legacy" descriptor দিয়ে একইভাবে চলে।
 *
 * RX: 32টা descriptor-এর বৃত্ত, প্রতিটিতে 2 KiB বাফার। কার্ড ফ্রেম লিখে DD বিট
 *     বসায়; poll() সেটা কপি করে descriptor আবার কার্ডকে ফেরত দেয় (RDT)।
 * TX: 32টা descriptor, প্রতিটির নিজস্ব 2 KiB বাফার; transmit() ফ্রেম কপি করে TDT
 *     এগিয়ে দেয়। ইন্টারাপ্ট বন্ধ — netd থ্রেড poll করে (rozos/net.h দেখুন)।
 * সব DMA মেমোরি PMM থেকে (ফিজিক্যাল ঠিকানা কার্ডকে, HHDM দিয়ে CPU-তে)। */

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

#define REG_CTRL     0x0000
#define REG_STATUS   0x0008
#define REG_ICR      0x00C0
#define REG_IMC      0x00D8
#define REG_IMS      0x00D0                /* ধাপ ২০ঙ */
#define E1000_IRQS   0x000000DCu           /* LSC | RXSEQ | RXDMT0 | RXO | RXT0 */
#define REG_RCTL     0x0100
#define REG_TCTL     0x0400
#define REG_TIPG     0x0410
#define REG_RDBAL    0x2800
#define REG_RDBAH    0x2804
#define REG_RDLEN    0x2808
#define REG_RDH      0x2810
#define REG_RDT      0x2818
#define REG_TDBAL    0x3800
#define REG_TDBAH    0x3804
#define REG_TDLEN    0x3808
#define REG_TDH      0x3810
#define REG_TDT      0x3818
#define REG_MTA      0x5200
#define REG_RAL      0x5400
#define REG_RAH      0x5404

#define CTRL_SLU     (1u << 6)            /* set link up */
#define CTRL_RST     (1u << 26)
#define STATUS_LU    (1u << 1)            /* link up */
#define RCTL_EN      (1u << 1)
#define RCTL_BAM     (1u << 15)           /* broadcast গ্রহণ */
#define RCTL_MPE     (1u << 4)            /* ধাপ ৩৭থ: সব multicast গ্রহণ (IPv6-এর 33:33:… — RA, ND) */
#define RCTL_SECRC   (1u << 26)           /* CRC বাদ দিয়ে দেওয়া */
#define TCTL_EN      (1u << 1)
#define TCTL_PSP     (1u << 3)
#define TCTL_CT      (0x10u << 4)
#define TCTL_COLD    (0x40u << 12)
#define RAH_AV       (1u << 31)

#define TX_CMD_EOP   0x01
#define TX_CMD_IFCS  0x02
#define TX_CMD_RS    0x08
#define DESC_DD      0x01

#define NUM_RX       32
#define NUM_TX       128                 /* ধাপ ৩৭প: ৩২ → ১২৮ (২ KiB, এক পেজেই) — ভরা কম, অপেক্ষাও কম */
#define BUF_SIZE     2048

struct rx_desc {
    uint64_t addr;
    uint16_t length;
    uint16_t checksum;
    uint8_t  status;
    uint8_t  errors;
    uint16_t special;
} __attribute__((packed));

struct tx_desc {
    uint64_t addr;
    uint16_t length;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t special;
} __attribute__((packed));

typedef char rx_desc_size_check[(sizeof(struct rx_desc) == 16) ? 1 : -1];
typedef char tx_desc_size_check[(sizeof(struct tx_desc) == 16) ? 1 : -1];

struct e1000 {
    struct net_device dev;
    volatile uint8_t *regs;
    struct rx_desc *rx;                   /* HHDM ঠিকানা */
    struct tx_desc *tx;
    uint8_t *rx_buf[NUM_RX];
    uint8_t *tx_buf[NUM_TX];
    uint64_t tx_waits, tx_full_drop;           /* ধাপ ৩৭প: ring ভরা পাওয়া / ফেলা ফ্রেম (kmon `nic`) */
    unsigned rx_next;                     /* পরের যে descriptor দেখব */
    unsigned tx_next;
    struct pci_device *pd;                /* ধাপ ৪২ঠ: I219 হলে, নইলে NULL */
};

static const struct pci_match e1000_ids[] = {
    PCI_MATCH_ID(0x8086, 0x100E),   /* 82540EM (QEMU "e1000") */
    PCI_MATCH_ID(0x8086, 0x100F),   /* 82545EM */
    PCI_MATCH_ID(0x8086, 0x10D3),   /* 82574L  (QEMU "e1000e", q35-এর ডিফল্ট) */
    PCI_MATCH_ID(0x8086, 0x153A),   /* I217-LM */
    PCI_MATCH_ID(0x8086, 0x10EA),   /* 82577LM */
    /* ধাপ ৪২ঠ: I217-V, I218 (I217-LM-এর মতোই) */
    PCI_MATCH_ID(0x8086, 0x153B), PCI_MATCH_ID(0x8086, 0x155A), PCI_MATCH_ID(0x8086, 0x1559), PCI_MATCH_ID(0x8086, 0x15A0),
    PCI_MATCH_ID(0x8086, 0x15A1), PCI_MATCH_ID(0x8086, 0x15A2), PCI_MATCH_ID(0x8086, 0x15A3),
};
/* ধাপ ৪২ঠ: I219 — Intel চিপসেটের ভেতরের LAN (Skylake/১০০ সিরিজ থেকে)। আলাদা তালিকা: চালুর নিয়মে কিছু বাড়তি (i219_*) */
static const struct pci_match i219_ids[] = {
    PCI_MATCH_ID(0x8086, 0x156F), PCI_MATCH_ID(0x8086, 0x1570), PCI_MATCH_ID(0x8086, 0x15B7), PCI_MATCH_ID(0x8086, 0x15B8),
    PCI_MATCH_ID(0x8086, 0x15B9), PCI_MATCH_ID(0x8086, 0x15D7), PCI_MATCH_ID(0x8086, 0x15D8), PCI_MATCH_ID(0x8086, 0x15E3),
    PCI_MATCH_ID(0x8086, 0x15D6), PCI_MATCH_ID(0x8086, 0x15BD), PCI_MATCH_ID(0x8086, 0x15BE), PCI_MATCH_ID(0x8086, 0x15BB),
    PCI_MATCH_ID(0x8086, 0x15BC), PCI_MATCH_ID(0x8086, 0x15DF), PCI_MATCH_ID(0x8086, 0x15E0), PCI_MATCH_ID(0x8086, 0x15E1),
    PCI_MATCH_ID(0x8086, 0x15E2), PCI_MATCH_ID(0x8086, 0x0D4E), PCI_MATCH_ID(0x8086, 0x0D4F), PCI_MATCH_ID(0x8086, 0x0D4C),
    PCI_MATCH_ID(0x8086, 0x0D4D), PCI_MATCH_ID(0x8086, 0x0D53), PCI_MATCH_ID(0x8086, 0x0D55), PCI_MATCH_ID(0x8086, 0x15FB),
    PCI_MATCH_ID(0x8086, 0x15FC), PCI_MATCH_ID(0x8086, 0x15F9), PCI_MATCH_ID(0x8086, 0x15FA), PCI_MATCH_ID(0x8086, 0x15F4),
    PCI_MATCH_ID(0x8086, 0x15F5), PCI_MATCH_ID(0x8086, 0x0DC5), PCI_MATCH_ID(0x8086, 0x0DC6), PCI_MATCH_ID(0x8086, 0x1A1E),
    PCI_MATCH_ID(0x8086, 0x1A1F), PCI_MATCH_ID(0x8086, 0x1A1C), PCI_MATCH_ID(0x8086, 0x1A1D), PCI_MATCH_ID(0x8086, 0x0DC7),
    PCI_MATCH_ID(0x8086, 0x0DC8), PCI_MATCH_ID(0x8086, 0x550A), PCI_MATCH_ID(0x8086, 0x550B), PCI_MATCH_ID(0x8086, 0x550C),
    PCI_MATCH_ID(0x8086, 0x550D), PCI_MATCH_ID(0x8086, 0x550E), PCI_MATCH_ID(0x8086, 0x550F), PCI_MATCH_ID(0x8086, 0x5510),
    PCI_MATCH_ID(0x8086, 0x5511), PCI_MATCH_ID(0x8086, 0x57A0), PCI_MATCH_ID(0x8086, 0x57A1), PCI_MATCH_ID(0x8086, 0x57B3),
    PCI_MATCH_ID(0x8086, 0x57B4), PCI_MATCH_ID(0x8086, 0x57B7), PCI_MATCH_ID(0x8086, 0x57B8), PCI_MATCH_ID(0x8086, 0x57B9),
    PCI_MATCH_ID(0x8086, 0x57BA),
};

static inline uint32_t rd(struct e1000 *e, uint32_t reg)
{
    return *(volatile uint32_t *)(e->regs + reg);
}

static inline void wr(struct e1000 *e, uint32_t reg, uint32_t val)
{
    *(volatile uint32_t *)(e->regs + reg) = val;
}

/* এক পেজ DMA মেমোরি: ফিজিক্যাল ঠিকানা ও HHDM পয়েন্টার */
static void *dma_page(uint64_t *phys)
{
    uint64_t p = pmm_alloc_zeroed_page();
    if (!p) {
        return NULL;
    }
    *phys = p;
    return pmm_phys_to_virt(p);
}

static int e1000_transmit(struct net_device *dev, const void *frame, size_t len)
{
    struct e1000 *e = (struct e1000 *)dev->priv;
    struct tx_desc *d = &e->tx[e->tx_next];
    uint64_t start;

    if (len > BUF_SIZE || len > NET_FRAME_MAX) {
        dev->tx_errors++;
        return -1;
    }
    /* আগের ব্যবহারের পর কার্ড এই descriptor শেষ করেছে কিনা (DD) — না হলে একটু অপেক্ষা
     * ধাপ ৩৭প: আগে ৫০ ms পর্যন্ত ঘুরত (net_lock ধরে — পুরো নেটওয়ার্ক থেমে থাকত; RTL8168-এ ৩৬ব-এ ঠিক হয়েছিল)।
     * এখন ring ১২৮, তাই ভরা মানে কার্ড সত্যিই পিছিয়ে: TDT আবার লিখে খোঁচা, ~৩ ms পর্যন্ত, তারপর ফ্রেম ফেলা —
     * TCP নিজে আবার পাঠায়। আগে: while (…) { if (timer_uptime_ms() - start > 50) { tx_errors++; return -1; } } */
    start = timer_uptime_ms();
    (void)start;
    if (d->cmd && !(d->status & DESC_DD)) {
        unsigned k;
        e->tx_waits++;
        for (k = 0; k < 3000 && !(d->status & DESC_DD); k++) {
            if ((k & 255) == 0) wr(e, REG_TDT, e->tx_next);
            __asm__ volatile("mfence; outb %%al, $0x80" : : "a"(0) : "memory");   /* ~১ µs */
        }
        if (!(d->status & DESC_DD)) {
            e->tx_full_drop++;
            dev->tx_errors++;
            return -1;
        }
    }
    memcpy(e->tx_buf[e->tx_next], frame, len);
    d->length = (uint16_t)len;
    d->cso = 0;
    d->css = 0;
    d->special = 0;
    d->status = 0;
    d->cmd = TX_CMD_EOP | TX_CMD_IFCS | TX_CMD_RS;
    __asm__ __volatile__("" : : : "memory");
    e->tx_next = (e->tx_next + 1) % NUM_TX;
    wr(e, REG_TDT, e->tx_next);
    dev->tx_packets++;
    dev->tx_bytes += len;
    return 0;
}

static size_t e1000_poll(struct net_device *dev, void *buf, size_t max)
{
    struct e1000 *e = (struct e1000 *)dev->priv;
    for (;;) {
        struct rx_desc *d = &e->rx[e->rx_next];
        size_t len;
        unsigned idx;

        if (!(d->status & DESC_DD)) {
            return 0;
        }
        len = d->length;
        idx = e->rx_next;
        /* ভাঙা বা খণ্ডিত ফ্রেম (EOP নেই) — বাদ */
        if (d->errors || !(d->status & 0x02) || len > max) {
            dev->rx_dropped++;
            len = 0;
        } else {
            memcpy(buf, e->rx_buf[idx], len);
            dev->rx_packets++;
            dev->rx_bytes += len;
        }
        d->status = 0;
        e->rx_next = (idx + 1) % NUM_RX;
        wr(e, REG_RDT, idx);                 /* descriptor কার্ডকে ফেরত */
        if (len) {
            return len;
        }
    }
}

/* ধাপ ৩৭প: kmon `nic` — পাঠানোর ring কতবার ভরা পাওয়া গেছে */
static void e1000_diag(struct net_device *dev)
{
    struct e1000 *e = (struct e1000 *)dev->priv;
    kprintf("  %s: TX ring %d, full %llu times, frames dropped when full %llu\n", dev->name, NUM_TX,
            (unsigned long long)e->tx_waits, (unsigned long long)e->tx_full_drop);
}

static int e1000_link(struct net_device *dev)
{
    struct e1000 *e = (struct e1000 *)dev->priv;
    return (rd(e, REG_STATUS) & STATUS_LU) != 0;
}

/* ================= ধাপ ৪২ঠ: I219 =================
 * MAC চিপসেটে, PHY আলাদা চিপে; দুটোর মাঝের জায়গা Intel ME firmware-ও ব্যবহার করে। e1000-এর নিয়মে চলে, শুধু:
 *  - reset-এর আগে: FEXTNVM11-এর বিট ১৩ আর আটকে থাকা descriptor বের করা — নইলে reset-এর পরে ডেটার পথ
 *    পুরো থেমে যায় (চিপের জানা ত্রুটি, Linux e1000_flush_desc_rings; UEFI/PXE বা আগের OS কার্ড চালিয়ে গিয়ে থাকলে হয়)
 *  - reset-এর সময় ME-র সাথে ভাগের পতাকা (EXTCNF_CTRL.SWFLAG) ধরা
 *  - PHY গভীর ঘুমে (ULP) থাকলে ME-কে বলে জাগানো
 *  - Skylake/Kaby Lake: একসাথে ২টার বেশি DMA অনুরোধ নয় (TX আটকানো আর ডেটা নষ্টের ত্রুটি)
 * PHY reset করা হয় না (iPXE-ও না): NVM-এর মান ঠিকমতো ফেরে না, গতি ১০ Mb/s-এ নেমে যেতে পারে। */
#define REG_CTRL_EXT  0x0018
#define REG_EXTCNF    0x0F00
#define REG_IOSFPC    0x0F28
#define REG_RXDCTL    0x2828
#define REG_TXDCTL    0x3828
#define REG_TARC0     0x3840
#define REG_H2ME      0x5B50
#define REG_FWSM      0x5B54
#define REG_FEXTNVM11 0x5BBC

static void i219_ms(unsigned n)
{
    uint64_t t = timer_uptime_ms();
    while (timer_uptime_ms() - t <= n) __asm__ volatile("pause");
}

static void i219_before_reset(struct e1000 *e)
{
    unsigned k;
    uint64_t ring = 0, buf = 0;
    wr(e, REG_FEXTNVM11, rd(e, REG_FEXTNVM11) | (1u << 13));
    if ((pci_read16(e->pd, 0xE4) & 0x100) && rd(e, REG_TDLEN)) {     /* "descriptor আটকে আছে" */
        struct tx_desc *t = (struct tx_desc *)dma_page(&ring);
        uint8_t *b = (uint8_t *)dma_page(&buf);
        kprintf("[net] I219: flushing the rings an earlier driver left\n");
        if (t && b) {                        /* আগের ring-এর মেমোরি আর আমাদের নয়: নিজের ring-এ একটা ভুয়া descriptor (৮ KiB, ফেরত
                                              * দেওয়া হয় না — reset না হওয়া পর্যন্ত কার্ড ধরে রাখতে পারে) */
            t[0].addr = buf;
            t[0].length = 512;
            t[0].cmd = TX_CMD_IFCS;
            wr(e, REG_TCTL, rd(e, REG_TCTL) & ~TCTL_EN);
            wr(e, REG_TDBAL, (uint32_t)ring);
            wr(e, REG_TDBAH, (uint32_t)(ring >> 32));
            wr(e, REG_TDLEN, 512);
            wr(e, REG_TDH, 0);
            wr(e, REG_TDT, 0);
            wr(e, REG_TCTL, rd(e, REG_TCTL) | TCTL_EN);
            __asm__ __volatile__("" : : : "memory");
            wr(e, REG_TDT, 1);
            i219_ms(1);
        }
        if (pci_read16(e->pd, 0xE4) & 0x100) {                       /* RX ring-এ */
            uint32_t rc = rd(e, REG_RCTL) & ~RCTL_EN;
            wr(e, REG_RCTL, rc);
            i219_ms(1);
            wr(e, REG_RXDCTL, (rd(e, REG_RXDCTL) & 0xFFFFC000u) | 0x1F | (1u << 8) | (1u << 24));
            wr(e, REG_RCTL, rc | RCTL_EN);
            i219_ms(1);
            wr(e, REG_RCTL, rc);
        }
    }
    wr(e, REG_RCTL, 0);
    wr(e, REG_TCTL, TCTL_PSP);
    i219_ms(10);
    if ((rd(e, REG_FWSM) & 0x8000) && (rd(e, REG_FWSM) & 0x400)) {   /* ME আছে, PHY ULP-তে */
        wr(e, REG_H2ME, (rd(e, REG_H2ME) & ~0x800u) | 0x1000);
        for (k = 0; k < 250 && (rd(e, REG_FWSM) & 0x400); k++) i219_ms(10);
        wr(e, REG_H2ME, rd(e, REG_H2ME) & ~0x1000u);
        if (k == 250) kprintf("[WARN] I219: the PHY did not wake up (ULP)\n");
    }
    for (k = 0; k < 100 && (rd(e, REG_EXTCNF) & 0x20); k++) i219_ms(1);
    wr(e, REG_EXTCNF, rd(e, REG_EXTCNF) | 0x20);                     /* reset-এ নিজে মোছে */
    for (k = 0; k < 1000 && !(rd(e, REG_EXTCNF) & 0x20); k++) i219_ms(1);
    if (k == 1000) kprintf("[WARN] I219: firmware did not give the reset flag - resetting anyway\n");
}

static void i219_after_reset(struct e1000 *e)
{
    uint16_t id = e->pd->device_id;
    uint32_t t;
    i219_ms(20);
    wr(e, REG_CTRL, rd(e, REG_CTRL) & ~((1u << 11) | (1u << 12)));   /* গতি জোর করা নয় */
    wr(e, REG_CTRL_EXT, rd(e, REG_CTRL_EXT) | (1u << 22) | (1u << 20) | (1u << 28));   /* PHY power down চলবে; ড্রাইভার আছে */
    wr(e, REG_TXDCTL, rd(e, REG_TXDCTL) | (1u << 22));
    t = rd(e, REG_TARC0) | (1u << 23) | (1u << 24) | (1u << 26) | (1u << 27);
    if (id == 0x156F || id == 0x1570 || (id >= 0x15B7 && id <= 0x15B9) || id == 0x15D6 || id == 0x15D7 || id == 0x15D8 || id == 0x15E3) {
        wr(e, REG_IOSFPC, rd(e, REG_IOSFPC) | (1u << 16));
        t = (t & ~0x30000000u) | 0x20000000u;
    }
    wr(e, REG_TARC0, t);
}

static int setup_card(struct e1000 *e)
{
    uint64_t rx_phys = 0, tx_phys = 0, buf_phys = 0;
    uint32_t ral, rah;
    unsigned i;
    uint64_t t0;

    /* রিসেট, তারপর সব ইন্টারাপ্ট বন্ধ */
    wr(e, REG_IMC, 0xFFFFFFFF);
    if (e->pd) i219_before_reset(e);         /* ধাপ ৪২ঠ */
    wr(e, REG_CTRL, rd(e, REG_CTRL) | CTRL_RST);
    t0 = timer_uptime_ms();
    while ((rd(e, REG_CTRL) & CTRL_RST) && timer_uptime_ms() - t0 < 100) {
    }
    if (e->pd) i219_after_reset(e);          /* ধাপ ৪২ঠ */
    wr(e, REG_IMC, 0xFFFFFFFF);
    (void)rd(e, REG_ICR);
    wr(e, REG_CTRL, rd(e, REG_CTRL) | CTRL_SLU);

    /* MAC: firmware/QEMU RAL0/RAH0-তে বসিয়ে রাখে */
    ral = rd(e, REG_RAL);
    rah = rd(e, REG_RAH);
    for (i = 0; i < 4; i++) e->dev.mac[i] = (uint8_t)(ral >> (8 * i));
    e->dev.mac[4] = (uint8_t)rah;
    e->dev.mac[5] = (uint8_t)(rah >> 8);
    wr(e, REG_RAH, rah | RAH_AV);
    for (i = 0; i < 128; i++) {
        wr(e, REG_MTA + i * 4, 0);           /* multicast টেবিল খালি */
    }

    /* descriptor বৃত্ত: প্রতিটা এক পেজে (32 × 16 = 512 বাইট) */
    e->rx = (struct rx_desc *)dma_page(&rx_phys);
    e->tx = (struct tx_desc *)dma_page(&tx_phys);
    if (!e->rx || !e->tx) {
        return 0;
    }
    /* বাফার: প্রতি পেজে দুটো 2 KiB */
    for (i = 0; i < NUM_RX; i += 2) {
        uint8_t *p = (uint8_t *)dma_page(&buf_phys);
        if (!p) return 0;
        e->rx_buf[i] = p;
        e->rx_buf[i + 1] = p + BUF_SIZE;
        e->rx[i].addr = buf_phys;
        e->rx[i + 1].addr = buf_phys + BUF_SIZE;
    }
    for (i = 0; i < NUM_TX; i += 2) {
        uint8_t *p = (uint8_t *)dma_page(&buf_phys);
        if (!p) return 0;
        e->tx_buf[i] = p;
        e->tx_buf[i + 1] = p + BUF_SIZE;
        e->tx[i].addr = buf_phys;
        e->tx[i + 1].addr = buf_phys + BUF_SIZE;
    }

    wr(e, REG_RDBAL, (uint32_t)rx_phys);
    wr(e, REG_RDBAH, (uint32_t)(rx_phys >> 32));
    wr(e, REG_RDLEN, NUM_RX * sizeof(struct rx_desc));
    wr(e, REG_RDH, 0);
    wr(e, REG_RDT, NUM_RX - 1);
    e->rx_next = 0;
    /* ধাপ ৩৭থ: + RCTL_MPE (আগে RCTL_EN | RCTL_BAM | RCTL_SECRC) — নইলে কার্ড IPv6 multicast ফেলে দেয় */
    wr(e, REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_MPE | RCTL_SECRC);   /* BSIZE 00 = 2048 */

    wr(e, REG_TDBAL, (uint32_t)tx_phys);
    wr(e, REG_TDBAH, (uint32_t)(tx_phys >> 32));
    wr(e, REG_TDLEN, NUM_TX * sizeof(struct tx_desc));
    wr(e, REG_TDH, 0);
    wr(e, REG_TDT, 0);
    e->tx_next = 0;
    wr(e, REG_TCTL, TCTL_EN | TCTL_PSP | TCTL_CT | TCTL_COLD);
    wr(e, REG_TIPG, 0x0060200A);
    return 1;
}

/* ধাপ ২০ঙ: ইন্টারাপ্ট (MSI) — net.c চালু করে */
static void e1000_irq_enable(struct net_device *dev, int on)
{
    struct e1000 *e = (struct e1000 *)dev->priv;
    if (on) wr(e, REG_IMS, E1000_IRQS);
    else wr(e, REG_IMC, 0xFFFFFFFF);
}

static void e1000_irq_ack(struct net_device *dev)
{
    struct e1000 *e = (struct e1000 *)dev->priv;
    (void)rd(e, REG_ICR);                 /* পড়লেই মোছে — পরের ঘটনায় নতুন MSI */
}

/* ধাপ ৪১ব: probe table থেকে, প্রতিটা কার্ডে একবার */
static int e1000_probe1(struct pci_device *pd, int i219)
{
    struct e1000 *e;
    int r;
    if (!pd->bar[0] || pd->bar_is_io[0]) {
        return -ENODEV;
    }
    pci_enable_device(pd);
    e = (struct e1000 *)kzalloc(sizeof(*e));
    if (!e) {
        return -ENOMEM;
    }
    e->pd = i219 ? pd : NULL;             /* ধাপ ৪২ঠ */
    e->regs = (volatile uint8_t *)vmm_map_mmio(pd->bar[0], 0x20000);
    if (!e->regs || !setup_card(e)) {
        kprintf("[WARN] e1000 %04x: setup failed\n", pd->device_id);
        kfree(e);
        return -EIO;
    }
    e->dev.driver = pd->device_id == 0x10D3 ? "e1000e (82574L)" : i219 ? "e1000e (I219)" : "e1000";
    e->dev.transmit = e1000_transmit;
    e->dev.poll = e1000_poll;
    e->dev.link_status = e1000_link;
    e->dev.diag = e1000_diag;             /* ধাপ ৩৭প */
    e->dev.priv = e;
    e->dev.pci = pd;                      /* ধাপ ২০ঙ */
    e->dev.irq_enable = e1000_irq_enable;
    e->dev.irq_ack = e1000_irq_ack;
    e->dev.link_up = e1000_link(&e->dev);
    r = net_register_device(&e->dev);
    return r == 0 ? 0 : -EIO;
}

static int e1000_probe(struct pci_device *pd) { return e1000_probe1(pd, 0); }
static int i219_probe(struct pci_device *pd) { return e1000_probe1(pd, 1); }   /* ধাপ ৪২ঠ */

static struct pci_driver e1000_driver = {
    .name = "e1000", .ids = e1000_ids, .nids = sizeof(e1000_ids) / sizeof(e1000_ids[0]), .probe = e1000_probe
};

static struct pci_driver i219_driver = {     /* ধাপ ৪২ঠ */
    .name = "e1000e", .ids = i219_ids, .nids = sizeof(i219_ids) / sizeof(i219_ids[0]), .probe = i219_probe
};

int e1000_init(void)
{
    int n = pci_driver_register(&e1000_driver), m = pci_driver_register(&i219_driver);
    return (n < 0 ? 0 : n) + (m < 0 ? 0 : m);
}
