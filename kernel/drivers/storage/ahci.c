/* rozOS — AHCI ড্রাইভার (rozos/ahci.h দেখুন)
 *
 * মেমোরি বিন্যাস (প্রতিটি পোর্ট, সব PMM পেজ, 64-বিট সাপোর্ট না থাকলে 4 GiB-এর নিচে):
 *   পেজ ১: command list (32 × 32 B = 1 KiB) + received-FIS এলাকা (256 B, offset 1 KiB)
 *   পেজ ২: command table (slot 0) — 64 B CFIS + 16 B ACMD + reserved + PRDT
 *   ১৬ পেজ: DMA bounce buffer (64 KiB) — এক কমান্ডে সর্বোচ্চ এতটুকু
 * আমরা শুধু slot 0 ব্যবহার করি (একবারে এক কমান্ড) — সরল এবং নির্ভরযোগ্য। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/ahci.h>
#include <rozos/block.h>
#include <rozos/pci.h>
#include <rozos/driver.h>
#include <rozos/pmm.h>
#include <rozos/vmm.h>
#include <rozos/heap.h>
#include <rozos/timer.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/compiler.h>
#include <arch/x86_64/cpu.h>
#include <arch/x86_64/idt.h>
#include <arch/x86_64/apic.h>
#include <rozos/sched.h>
#include <rozos/printf.h>
#include <rozos/spinlock.h>

/* HBA রেজিস্টার */
#define HBA_CAP    0x00
#define HBA_GHC    0x04
#define HBA_IS     0x08
#define HBA_PI     0x0C
#define HBA_VS     0x10
#define HBA_CAP2   0x24
#define HBA_BOHC   0x28

#define CAP_S64A       (1u << 31)
#define GHC_AE         (1u << 31)
#define GHC_IE         (1u << 1)
#define CAP2_BOH       (1u << 0)
#define BOHC_BOS       (1u << 0)
#define BOHC_OOS       (1u << 1)

/* পোর্ট রেজিস্টার (0x100 + port × 0x80) */
#define PORT_CLB   0x00
#define PORT_CLBU  0x04
#define PORT_FB    0x08
#define PORT_FBU   0x0C
#define PORT_IS    0x10
#define PORT_IE    0x14
#define PORT_CMD   0x18
#define PORT_TFD   0x20
#define PORT_SIG   0x24
#define PORT_SSTS  0x28
#define PORT_SCTL  0x2C
#define PORT_SERR  0x30
#define PORT_CI    0x38

#define CMD_ST     (1u << 0)
#define CMD_SUD    (1u << 1)
#define CMD_POD    (1u << 2)
#define CMD_FRE    (1u << 4)
#define CMD_FR     (1u << 14)
#define CMD_CR     (1u << 15)

#define TFD_ERR    (1u << 0)
#define TFD_DRQ    (1u << 3)
#define TFD_BSY    (1u << 7)
#define IS_TFES    (1u << 30)

#define SIG_ATA    0x00000101u
#define SSTS_DET_PRESENT 3
#define SSTS_IPM_ACTIVE  1

/* ATA কমান্ড */
#define ATA_CMD_READ_DMA_EXT   0x25
#define ATA_CMD_WRITE_DMA_EXT  0x35
#define ATA_CMD_FLUSH_EXT      0xEA
#define ATA_CMD_IDENTIFY       0xEC

#define FIS_TYPE_REG_H2D 0x27

#define BOUNCE_PAGES   16
#define BOUNCE_BYTES   (BOUNCE_PAGES * 4096u)
#define CMD_TIMEOUT_MS 5000
#define FLUSH_TIMEOUT_MS 30000                 /* ধাপ ৪১জ: বড় cache-এর ডিস্কে FLUSH ৫ সেকেন্ডের বেশি নিতে পারে */
#define AHCI_MAX_CTRL  4                      /* ধাপ ৪১জ: আগে শুধু প্রথম SATA controller */

struct hba_cmd_header {
    uint16_t flags;          /* বিট 0-4 CFL (dword), 6 = write */
    uint16_t prdtl;          /* PRDT এন্ট্রির সংখ্যা */
    uint32_t prdbc;          /* হস্তান্তরিত বাইট (HBA লেখে) */
    uint32_t ctba;
    uint32_t ctbau;
    uint32_t reserved[4];
} ROZ_PACKED;

struct hba_prdt_entry {
    uint32_t dba;
    uint32_t dbau;
    uint32_t reserved;
    uint32_t dbc;            /* বিট 0-21 = বাইট সংখ্যা - 1, বিট 31 = interrupt */
} ROZ_PACKED;

struct ahci_ctrl;

struct ahci_port {
    struct block_device bdev;
    struct ahci_ctrl *c;                 /* ধাপ ৪১জ: কোন controller-এর */
    volatile uint8_t *regs;
    unsigned index;
    struct hba_cmd_header *cmd_list;
    uint64_t cmd_list_phys;
    uint8_t *cmd_table;
    uint64_t cmd_table_phys;
    uint8_t *bounce;
    uint64_t bounce_phys;
    struct kmutex lock;                  /* ধাপ ২০ঙ-৩: issue() এখন ঘুমায় — slot 0/bounce একজনের হাতে */
    volatile uint32_t is_acc;            /* ধাপ ২০ঙ-৩: ISR যে PxIS মুছেছে (TFES দেখা যায়) */
};

static volatile uint8_t *hba;            /* ধাপ ৪১জ: এখন যে controller চালু করা হচ্ছে (ahci_init) */
/* ধাপ ২০ঙ-৩: ইন্টারাপ্ট (MSI/MSI-X, ভেক্টর 0x50)। আগে issue() cpu_pause দিয়ে ঘুরত — ডিস্কের পুরো
 * কাজের সময় CPU 0 আটকে। এখন কমান্ড দিয়ে ঘুম (sched_wq_wait), শেষ হলে ISR জাগায়। cmdline `diskpoll`।
 * ধাপ ৪১জ: প্রতিটা controller-এর নিজের port-তালিকা, ইন্টারাপ্ট আর "ইন্টারাপ্ট আসে কি" গণনা */
#define AHCI_MSI_VECTOR 0x50
struct ahci_ctrl {
    volatile uint8_t *hba;
    struct ahci_port *port_of[32];       /* ISR-এর জন্য */
    int irq;                             /* 1 = ইন্টারাপ্টে ঘুমানো */
    volatile uint64_t irqs;
    uint64_t cmds, chk_cmds, chk_irqs;
};
static struct ahci_ctrl ctrls[AHCI_MAX_CTRL];
static int nctrl;
static int cur_s64;                      /* ধাপ ৪১জ: এখনকার controller 64-বিট DMA পারে (dma_pages) */
static volatile uint64_t ahci_wq, ahci_irqs;
static struct ahci_info info;

static inline uint32_t hba_read(uint32_t reg)          { return *(volatile uint32_t *)(hba + reg); }
static inline void hba_write(uint32_t reg, uint32_t v) { *(volatile uint32_t *)(hba + reg) = v; }
static inline uint32_t port_read(struct ahci_port *p, uint32_t reg)          { return *(volatile uint32_t *)(p->regs + reg); }
static inline void port_write(struct ahci_port *p, uint32_t reg, uint32_t v) { *(volatile uint32_t *)(p->regs + reg) = v; }

/* cond-এর বিটগুলো mask অনুযায়ী মান পাওয়া পর্যন্ত অপেক্ষা; সফল হলে 1 */
static int wait_reg(struct ahci_port *p, uint32_t reg, uint32_t mask, uint32_t value, uint64_t ms)
{
    uint64_t end = timer_uptime_ms() + ms;
    while ((port_read(p, reg) & mask) != value) {
        if (timer_uptime_ms() > end) {
            return 0;
        }
        cpu_pause();
    }
    return 1;
}

static void stop_port(struct ahci_port *p)
{
    port_write(p, PORT_CMD, port_read(p, PORT_CMD) & ~CMD_ST);
    wait_reg(p, PORT_CMD, CMD_CR, 0, 500);
    port_write(p, PORT_CMD, port_read(p, PORT_CMD) & ~CMD_FRE);
    wait_reg(p, PORT_CMD, CMD_FR, 0, 500);
}

static void start_port(struct ahci_port *p)
{
    wait_reg(p, PORT_CMD, CMD_CR, 0, 500);
    port_write(p, PORT_CMD, port_read(p, PORT_CMD) | CMD_FRE);
    port_write(p, PORT_CMD, port_read(p, PORT_CMD) | CMD_ST);
}

/* ধাপ ৪১জ: ভুল (TFES) বা সময় পেরোনোর পরে port আবার চালু — আগে করা হতো না, আসল ডিস্কে তখন পরের সব
 * কমান্ডও ব্যর্থ হতো (একটা খারাপ sector-এ পুরো ডিস্ক বন্ধ)। ST তোলা → CR শূন্য → SERR/IS মোছা; ডিস্ক
 * তখনো BSY/DRQ হলে COMRESET; তারপর আবার ST */
static void port_recover(struct ahci_port *p)
{
    stop_port(p);
    port_write(p, PORT_SERR, 0xFFFFFFFFu);
    port_write(p, PORT_IS, 0xFFFFFFFFu);
    atomic_store32(&p->is_acc, 0);
    if (port_read(p, PORT_TFD) & (TFD_BSY | TFD_DRQ)) {
        uint64_t end = timer_uptime_ms() + 2;
        port_write(p, PORT_SCTL, (port_read(p, PORT_SCTL) & ~0xFu) | 1);   /* DET = 1: COMRESET */
        while (timer_uptime_ms() <= end) cpu_pause();                     /* কমপক্ষে ১ ms */
        port_write(p, PORT_SCTL, port_read(p, PORT_SCTL) & ~0xFu);
        wait_reg(p, PORT_SSTS, 0xF, SSTS_DET_PRESENT, 1000);
        wait_reg(p, PORT_TFD, TFD_BSY | TFD_DRQ, 0, 5000);
        port_write(p, PORT_SERR, 0xFFFFFFFFu);
        port_write(p, PORT_IS, 0xFFFFFFFFu);
    }
    start_port(p);
}

/* একটা ATA কমান্ড (slot 0) চালিয়ে শেষ হওয়া পর্যন্ত অপেক্ষা।
 * bytes > 0 হলে bounce buffer দিয়ে ডেটা যায় (write = 1 হলে ডিস্কে)। */
static int issue_once(struct ahci_port *p, uint8_t command, uint64_t lba, uint16_t count,
                      uint32_t bytes, int write)
{
    struct hba_cmd_header *h = &p->cmd_list[0];
    uint8_t *fis = p->cmd_table;
    struct hba_prdt_entry *prd = (struct hba_prdt_entry *)(p->cmd_table + 0x80);
    uint64_t end;

    if (!wait_reg(p, PORT_TFD, TFD_BSY | TFD_DRQ, 0, 1000)) {
        return -EIO;
    }

    memset(p->cmd_table, 0, 0x80 + sizeof(*prd));
    h->flags = (uint16_t)(5 | (write ? (1u << 6) : 0));   /* H2D FIS = 5 dword */
    h->prdtl = bytes ? 1 : 0;
    h->prdbc = 0;
    if (bytes) {
        prd->dba  = (uint32_t)p->bounce_phys;
        prd->dbau = (uint32_t)(p->bounce_phys >> 32);
        prd->dbc  = bytes - 1;
    }

    fis[0] = FIS_TYPE_REG_H2D;
    fis[1] = 0x80;                                        /* C = কমান্ড */
    fis[2] = command;
    fis[4] = (uint8_t)lba;
    fis[5] = (uint8_t)(lba >> 8);
    fis[6] = (uint8_t)(lba >> 16);
    fis[7] = 1u << 6;                                     /* LBA মোড */
    fis[8] = (uint8_t)(lba >> 24);
    fis[9] = (uint8_t)(lba >> 32);
    fis[10] = (uint8_t)(lba >> 40);
    fis[12] = (uint8_t)count;
    fis[13] = (uint8_t)(count >> 8);

    port_write(p, PORT_IS, 0xFFFFFFFFu);                  /* পুরনো স্ট্যাটাস মোছা */
    atomic_store32(&p->is_acc, 0);                        /* ৩৪ঙ-১ */
    port_write(p, PORT_CI, 1);

    end = timer_uptime_ms() + (command == ATA_CMD_FLUSH_EXT ? FLUSH_TIMEOUT_MS : CMD_TIMEOUT_MS);   /* ৪১জ */
    for (;;) {
        uint64_t seen = ahci_wq;                          /* ধাপ ২০ঙ-৩: দেখার আগে */
        if (!(port_read(p, PORT_CI) & 1)) {
            break;
        }
        if ((port_read(p, PORT_IS) | p->is_acc) & IS_TFES) {
            return -EIO;
        }
        if (timer_uptime_ms() > end) {
            return -EIO;
        }
        if (p->c->irq && sched_can_sleep() && cpu_interrupts_enabled()) sched_wq_wait(&ahci_wq, seen, 4);
        else cpu_pause();
    }
    if (((port_read(p, PORT_IS) | p->is_acc) & IS_TFES) || (port_read(p, PORT_TFD) & TFD_ERR)) {
        return -EIO;
    }
    /* ধাপ ২০ঙ-৩: ৫০টা কমান্ডে একটাও ইন্টারাপ্ট না এলে আগের মতো ঘোরা */
    if (p->c->irq && ++p->c->cmds - p->c->chk_cmds >= 50) {
        if (p->c->irqs == p->c->chk_irqs) {
            p->c->irq = 0;
            kprintf("[WARN] ahci: no interrupts from the SATA controller - polling\n");
        }
        p->c->chk_cmds = p->c->cmds;
        p->c->chk_irqs = p->c->irqs;
    }
    return 0;
}

/* ধাপ ৪১জ: ব্যর্থ হলে port আবার চালু করে একবার আবার চেষ্টা; তাতেও না হলে port চালু রেখে ভুল ফেরত */
static int issue(struct ahci_port *p, uint8_t command, uint64_t lba, uint16_t count,
                 uint32_t bytes, int write)
{
    int r = issue_once(p, command, lba, count, bytes, write);
    if (r < 0) {
        port_recover(p);
        r = issue_once(p, command, lba, count, bytes, write);
        if (r < 0) {
            port_recover(p);
            kprintf("[ahci] /dev/%s: command 0x%x at sector %llu failed - port reset\n",
                    p->bdev.name[0] ? p->bdev.name : "?", command, (unsigned long long)lba);
        }
    }
    return r;
}

/* ---------- block_ops ---------- */

static int ahci_read_nolock(struct block_device *dev, uint64_t lba, uint32_t count, void *buf)
{
    struct ahci_port *p = (struct ahci_port *)dev->driver_data;
    uint8_t *out = (uint8_t *)buf;
    uint32_t per = BOUNCE_BYTES / dev->sector_size;

    while (count) {
        uint32_t n = count > per ? per : count;
        int err = issue(p, ATA_CMD_READ_DMA_EXT, lba, (uint16_t)n, n * dev->sector_size, 0);
        if (err < 0) {
            return err;
        }
        memcpy(out, p->bounce, (size_t)n * dev->sector_size);
        out += (size_t)n * dev->sector_size;
        lba += n;
        count -= n;
    }
    return 0;
}

static int ahci_write_nolock(struct block_device *dev, uint64_t lba, uint32_t count, const void *buf)
{
    struct ahci_port *p = (struct ahci_port *)dev->driver_data;
    const uint8_t *in = (const uint8_t *)buf;
    uint32_t per = BOUNCE_BYTES / dev->sector_size;

    while (count) {
        uint32_t n = count > per ? per : count;
        int err;
        memcpy(p->bounce, in, (size_t)n * dev->sector_size);
        err = issue(p, ATA_CMD_WRITE_DMA_EXT, lba, (uint16_t)n, n * dev->sector_size, 1);
        if (err < 0) {
            return err;
        }
        in += (size_t)n * dev->sector_size;
        lba += n;
        count -= n;
    }
    return 0;
}

static int ahci_flush_nolock(struct block_device *dev)
{
    return issue((struct ahci_port *)dev->driver_data, ATA_CMD_FLUSH_EXT, 0, 0, 0, 0);
}

/* ধাপ ২০ঙ-৩: port-এর lock ধরে (issue ঘুমালে অন্য থ্রেড একই slot/bounce ছোঁয় না) */
static int ahci_read(struct block_device *dev, uint64_t lba, uint32_t count, void *buf)
{
    struct ahci_port *p = (struct ahci_port *)dev->driver_data;
    int r;
    kmutex_lock(&p->lock);
    r = ahci_read_nolock(dev, lba, count, buf);
    kmutex_unlock(&p->lock);
    return r;
}

static int ahci_write(struct block_device *dev, uint64_t lba, uint32_t count, const void *buf)
{
    struct ahci_port *p = (struct ahci_port *)dev->driver_data;
    int r;
    kmutex_lock(&p->lock);
    r = ahci_write_nolock(dev, lba, count, buf);
    kmutex_unlock(&p->lock);
    return r;
}

static int ahci_flush(struct block_device *dev)
{
    struct ahci_port *p = (struct ahci_port *)dev->driver_data;
    int r;
    kmutex_lock(&p->lock);
    r = ahci_flush_nolock(dev);
    kmutex_unlock(&p->lock);
    return r;
}

static void ahci_isr(struct interrupt_frame *f)
{
    int c;
    (void)f;
    ahci_irqs++;
    for (c = 0; c < nctrl; c++) {                         /* ধাপ ৪১জ: সব controller (একই ভেক্টর) */
        struct ahci_ctrl *k = &ctrls[c];
        uint32_t is, i;
        if (!k->hba || !k->irq) continue;
        is = *(volatile uint32_t *)(k->hba + HBA_IS);
        if (!is) continue;
        k->irqs++;
        for (i = 0; i < 32; i++) {
            if ((is & (1u << i)) && k->port_of[i]) {
                struct ahci_port *p = k->port_of[i];
                uint32_t pis = port_read(p, PORT_IS);
                port_write(p, PORT_IS, pis);
                atomic_or32(&p->is_acc, pis);             /* ৩৪ঙ-১ */
            }
        }
        *(volatile uint32_t *)(k->hba + HBA_IS) = is;
    }
    lapic_eoi();
    sched_wq_wake(&ahci_wq);
}

uint64_t ahci_irq_count(void) { return ahci_irqs; }

int kernel_cmdline_has(const char *word);        /* main.c */

/* ধাপ ৩৭প: প্যানিকের সময় (ক্র্যাশ-লগ) — ইন্টারাপ্ট বন্ধ বলে issue() ঘোরে; lock অন্য কেউ ধরে থাকলে নয়।
 * lock ছাড়া হয় না (সিস্টেম থেমে আছে; unlock-এ কাউকে জাগানো এখন অনিরাপদ) */
static int ahci_panic_write(struct block_device *dev, uint64_t lba, uint32_t count, const void *buf)
{
    struct ahci_port *p = (struct ahci_port *)dev->driver_data;
    int r;
    if (!kmutex_trylock(&p->lock)) return -EBUSY;
    r = ahci_write_nolock(dev, lba, count, buf);
    if (!r) r = ahci_flush_nolock(dev);
    return r;
}

static const struct block_ops ahci_ops = { ahci_read, ahci_write, ahci_flush, ahci_panic_write };

/* ---------- চালু করা ---------- */

static uint64_t dma_pages(uint64_t count)
{
    /* 64-বিট ঠিকানা না বুঝলে DMA মেমোরি 4 GiB-এর নিচে লাগবে */
    uint64_t phys = pmm_alloc_contiguous(count, cur_s64 ? 0 : 0x100000000ULL);   /* ৪১জ: controller-প্রতি */
    if (phys) {
        memset(pmm_phys_to_virt(phys), 0, count * 4096);
    }
    return phys;
}

/* IDENTIFY-র ATA স্ট্রিং (প্রতি word-এ বাইট উল্টানো) থেকে মডেলের নাম */
static void ata_string(char *dst, const uint16_t *words, unsigned count)
{
    unsigned i;
    int n;
    for (i = 0; i < count; i++) {
        dst[i * 2]     = (char)(words[i] >> 8);
        dst[i * 2 + 1] = (char)(words[i] & 0xFF);
    }
    dst[count * 2] = '\0';
    for (n = (int)(count * 2) - 1; n >= 0 && dst[n] == ' '; n--) {
        dst[n] = '\0';
    }
}

static int setup_port(struct ahci_ctrl *c, unsigned index)
{
    struct ahci_port *p;
    const uint16_t *id;
    uint32_t ssts;
    uint64_t sectors;

    p = (struct ahci_port *)kzalloc(sizeof(*p));
    if (!p) {
        return 0;
    }
    p->index = index;
    p->c = c;                                         /* ধাপ ৪১জ */
    p->regs = c->hba + 0x100 + index * 0x80;
    p->lock = (struct kmutex)KMUTEX_INIT("ahci");     /* ধাপ ২০ঙ-৩ */

    ssts = port_read(p, PORT_SSTS);
    if ((ssts & 0xF) != SSTS_DET_PRESENT || ((ssts >> 8) & 0xF) != SSTS_IPM_ACTIVE ||
        port_read(p, PORT_SIG) != SIG_ATA) {
        kfree(p);
        return 0;                                         /* ডিস্ক নেই বা ATAPI (CD) */
    }

    stop_port(p);
    p->cmd_list_phys = dma_pages(1);
    p->cmd_table_phys = dma_pages(1);
    p->bounce_phys = dma_pages(BOUNCE_PAGES);
    if (!p->cmd_list_phys || !p->cmd_table_phys || !p->bounce_phys) {
        kfree(p);
        return 0;
    }
    p->cmd_list = (struct hba_cmd_header *)pmm_phys_to_virt(p->cmd_list_phys);
    p->cmd_table = (uint8_t *)pmm_phys_to_virt(p->cmd_table_phys);
    p->bounce = (uint8_t *)pmm_phys_to_virt(p->bounce_phys);

    port_write(p, PORT_CLB,  (uint32_t)p->cmd_list_phys);
    port_write(p, PORT_CLBU, (uint32_t)(p->cmd_list_phys >> 32));
    port_write(p, PORT_FB,   (uint32_t)(p->cmd_list_phys + 1024));
    port_write(p, PORT_FBU,  (uint32_t)((p->cmd_list_phys + 1024) >> 32));
    p->cmd_list[0].ctba  = (uint32_t)p->cmd_table_phys;
    p->cmd_list[0].ctbau = (uint32_t)(p->cmd_table_phys >> 32);

    port_write(p, PORT_SERR, 0xFFFFFFFFu);
    port_write(p, PORT_IS, 0xFFFFFFFFu);
    port_write(p, PORT_IE, 0);                            /* polling */
    start_port(p);

    /* IDENTIFY: 512 বাইট তথ্য */
    if (issue(p, ATA_CMD_IDENTIFY, 0, 0, 512, 0) < 0) {
        stop_port(p);
        return 0;
    }
    id = (const uint16_t *)p->bounce;
    if (!(id[83] & (1u << 10))) {
        stop_port(p);
        return 0;                                         /* LBA48 নেই — খুব পুরনো ডিস্ক */
    }
    sectors = (uint64_t)id[100] | ((uint64_t)id[101] << 16) |
              ((uint64_t)id[102] << 32) | ((uint64_t)id[103] << 48);

    p->bdev.sector_size = 512;
    if ((id[106] & 0xC000) == 0x4000 && (id[106] & (1u << 12))) {
        p->bdev.sector_size = 2u * ((uint32_t)id[117] | ((uint32_t)id[118] << 16));
    }
    p->bdev.sector_count = sectors;
    p->bdev.ops = &ahci_ops;
    p->bdev.driver_data = p;
    ata_string(p->bdev.model, id + 27, 20);
    /* ধাপ ৩৮ঢ: IDENTIFY word 217 — 1 = SSD, 0x401..0xFFFE = rpm, বাকিটা অজানা */
    p->bdev.rotation = id[217] == 1 ? 1 : (id[217] >= 0x401 && id[217] <= 0xFFFE) ? id[217] : 0;

    if (block_register(&p->bdev, "sd") < 0) {
        stop_port(p);
        return 0;
    }
    if (index < 32) c->port_of[index] = p;        /* ধাপ ২০ঙ-৩: ISR-এর জন্য */
    return 1;
}

/* ধাপ ৪১জ: একটা controller চালু — আগে ahci_init নিজেই (শুধু প্রথম controller) */
static int ctrl_init(struct pci_device *d, struct ahci_ctrl *c, int first)
{
    uint32_t cap, pi;
    unsigned i;
    int disks = 0;

    pci_enable_device(d);
    hba = (volatile uint8_t *)vmm_map_mmio(d->bar[5], 0x1100);
    if (!hba) {
        return 0;
    }
    c->hba = hba;

    /* ফার্মওয়্যারের কাছ থেকে নিয়ন্ত্রণ নেওয়া (BIOS/OS handoff) */
    if (hba_read(HBA_CAP2) & CAP2_BOH) {
        uint64_t end = timer_uptime_ms() + 1000;
        hba_write(HBA_BOHC, hba_read(HBA_BOHC) | BOHC_OOS);
        while ((hba_read(HBA_BOHC) & BOHC_BOS) && timer_uptime_ms() < end) {
            cpu_pause();
        }
    }
    hba_write(HBA_GHC, (hba_read(HBA_GHC) | GHC_AE) & ~GHC_IE);

    cap = hba_read(HBA_CAP);
    pi = hba_read(HBA_PI);
    cur_s64 = (cap & CAP_S64A) != 0;
    info.present = 1;
    if (first) {                                  /* kmon: প্রথম controller-এর তথ্য (আগের মতো) */
        info.version = hba_read(HBA_VS);
        info.ports_implemented = pi;
        info.command_slots = ((cap >> 8) & 0x1F) + 1;
        info.supports_64bit = cur_s64;
    }

    for (i = 0; i < AHCI_MAX_PORTS; i++) {
        if (pi & (1u << i)) {
            disks += setup_port(c, i);
        }
    }
    /* ধাপ ২০ঙ-৩: ডিস্ক পাওয়া port-গুলোতে ইন্টারাপ্ট (কমান্ড শেষ, ভুল) */
    if (disks && !kernel_cmdline_has("diskpoll")) {
        int kind;
        static int handler_set;
        if (!handler_set) {
            idt_register_handler(AHCI_MSI_VECTOR, ahci_isr);
            handler_set = 1;
        }
        kind = pci_enable_msi_any(d, AHCI_MSI_VECTOR, lapic_id());
        if (kind > 0) {
            for (i = 0; i < 32; i++) {
                if (c->port_of[i]) {
                    port_write(c->port_of[i], PORT_IS, 0xFFFFFFFFu);
                    port_write(c->port_of[i], PORT_IE, 0x7800000Fu);   /* DHRS PSS DSS SDBS + IFS HBDS HBFS TFES */
                }
            }
            hba_write(HBA_IS, 0xFFFFFFFFu);
            c->irq = 1;
            hba_write(HBA_GHC, hba_read(HBA_GHC) | GHC_IE);
            kprintf("[ahci] interrupts on (%s vector 0x%x)\n", kind == 2 ? "MSI-X" : "MSI", AHCI_MSI_VECTOR);
        } else {
            kprintf("[ahci] no MSI - polling\n");
        }
    }
    return disks;
}

/* ধাপ ৪১ব: probe table থেকে, প্রতিটা controller-এ একবার */
static int ahci_probe(struct pci_device *d)
{
    struct ahci_ctrl *c;
    int k;
    if (nctrl >= AHCI_MAX_CTRL || !d->bar[5]) return -ENODEV;
    c = &ctrls[nctrl];
    nctrl++;                                      /* ISR দেখার আগেই (c->irq তখনো ০) */
    k = ctrl_init(d, c, nctrl == 1);
    info.disks += k;
    if (nctrl > 1) {
        kprintf("[ahci] controller %d: %d disk(s)\n", nctrl, k);
    }
    return 0;
}

static const struct pci_match ahci_ids[] = { PCI_MATCH_CLASS(0x01, 0x06, 0x01) };
static struct pci_driver ahci_driver = { .name = "ahci", .ids = ahci_ids, .nids = 1, .probe = ahci_probe };

int ahci_init(void)
{
    memset(&info, 0, sizeof(info));
    /* ধাপ ৪১জ: সব SATA controller (আগে শুধু প্রথমটা — দ্বিতীয়টার ডিস্ক দেখা যেত না) */
    pci_driver_register(&ahci_driver);
    return info.disks;
}

void ahci_get_info(struct ahci_info *out)
{
    *out = info;
}
