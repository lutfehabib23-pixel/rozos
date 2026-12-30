/* rozOS — virtio ডিস্ক (ধাপ ৪২ট): /dev/vda, vdb ... rozos/virtio.h দেখুন
 *
 * এক অনুরোধ = তিন descriptor: ১৬ বাইট header (কাজ, sector), ডেটা, ১ বাইট উত্তর। একসাথে কয়েকটা অনুরোধ চলে:
 * প্রতিটা "slot"-এর নিজের ২৫৬ KiB বাফার, header আর তিনটা descriptor (slot i → 3i, 3i+1, 3i+2)।
 * শেষ slot শুধু প্যানিকের লেখার (ক্র্যাশ-লগ) জন্য রাখা।
 *
 * lock: b->lq (ring আর slot-এর অবস্থা; কখনো ঘুম নয়)। যে অপেক্ষা করে সে-ই used ring খালি করে, অন্যেরটাও।
 * উত্তর না এলে (৬০ সে.) যন্ত্র reset: reset শেষ না হওয়া পর্যন্ত কোনো slot ছাড়া হয় না (যন্ত্র তখনো DMA করতে পারে),
 * তারপর সব চলতি অনুরোধ একবার নতুন করে। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/virtio.h>
#include <rozos/block.h>
#include <rozos/pci.h>
#include <rozos/driver.h>
#include <rozos/pmm.h>
#include <rozos/vmm.h>
#include <rozos/heap.h>
#include <rozos/timer.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/sched.h>
#include <rozos/spinlock.h>
#include <arch/x86_64/cpu.h>
#include <arch/x86_64/idt.h>
#include <arch/x86_64/apic.h>
#include <rozos/printf.h>

#define BLK_F_SIZE_MAX (1ull << 1)
#define BLK_F_RO       (1ull << 5)
#define BLK_F_BLK_SIZE (1ull << 6)
#define BLK_F_FLUSH    (1ull << 9)
#define T_IN     0
#define T_OUT    1
#define T_FLUSH  4
#define T_GET_ID 8

#define MAX_DISKS  8
#define SLOTS      9                             /* ৮টা কাজের + ১টা প্যানিকের */
#define SLOT_PAGES 64                            /* ২৫৬ KiB (block.c-র সবচেয়ে বড় কমান্ড) */
#define VBLK_MSI_VECTOR 0x60                     /* 0x60 + ডিস্কের নম্বর */
#define TIMEOUT_MS 60000

struct vreq { uint32_t type, pad; uint64_t sector; uint8_t status; uint8_t fill[15]; };   /* এক DMA পাতায় সব slot-এর */

struct vslot {
    int busy;                                    /* কেউ নিয়েছে */
    volatile int state;                          /* 0 যন্ত্রের হাতে, 1 শেষ, 2 reset-এ বাতিল */
    uint8_t *buf;
    uint64_t buf_phys;
};

struct vblk {
    struct block_device bdev;
    struct virtio_dev v;
    struct virtq q;
    spinlock_t lq;
    volatile uint64_t wq, irqs;
    struct vslot s[SLOTS];
    volatile struct vreq *req;
    uint64_t req_phys, cmds;
    uint32_t max_bytes;
    int nslots;                                  /* কাজের slot (প্যানিকেরটা বাদে) */
    int irq, index, checked;
    volatile int resetting, gone;
};

static struct vblk *disks[MAX_DISKS];
static int ndisks;
int kernel_cmdline_has(const char *word);        /* main.c */

static void vblk_isr(struct interrupt_frame *f)
{
    int i = (int)f->vector - VBLK_MSI_VECTOR;
    lapic_eoi();
    if (i >= 0 && i < MAX_DISKS && disks[i]) {
        disks[i]->irqs++;
        sched_wq_wake(&disks[i]->wq);
    }
}

uint64_t virtio_blk_irq_count(void)
{
    uint64_t n = 0;
    int i;
    for (i = 0; i < MAX_DISKS; i++) if (disks[i]) n += disks[i]->irqs;
    return n;
}

static int can_sleep(void) { return sched_can_sleep() && cpu_interrupts_enabled(); }

static void nap(struct vblk *b, uint64_t seen)
{
    if (can_sleep()) sched_wq_wait(&b->wq, seen, b->irq ? 4 : 1);
    else cpu_pause();
}

/* lq ধরা: শেষ হওয়াগুলো চিহ্নিত; ফেরত: কয়টা */
static int reap(struct vblk *b)
{
    uint32_t id, len;
    int n = 0;
    while (virtq_pop(&b->q, &id, &len)) {
        if (id % 3 || id / 3 >= SLOTS) continue;     /* যন্ত্রের ভুল নম্বর */
        b->s[id / 3].state = 1;
        n++;
    }
    return n;
}

/* lq ধরা */
static void post(struct vblk *b, int i, uint32_t type, uint64_t sector, uint32_t bytes)
{
    volatile struct vreq *r = &b->req[i];
    uint64_t rp = b->req_phys + (uint64_t)i * sizeof(struct vreq);
    struct vring_desc *d = &b->q.desc[i * 3];
    r->type = type;
    r->pad = 0;
    r->sector = sector;
    r->status = 0xFF;
    d[0].addr = rp; d[0].len = 16; d[0].flags = VRING_NEXT; d[0].next = (uint16_t)(bytes ? i * 3 + 1 : i * 3 + 2);
    d[1].addr = b->s[i].buf_phys; d[1].len = bytes; d[1].next = (uint16_t)(i * 3 + 2);
    d[1].flags = (uint16_t)(VRING_NEXT | (type == T_OUT ? 0 : VRING_WRITE));
    d[2].addr = rp + 16; d[2].len = 1; d[2].flags = VRING_WRITE; d[2].next = 0;
    b->s[i].state = 0;
    virtq_push(&b->q, (uint16_t)(i * 3));
    virtq_kick(&b->q);
}

static int start_queue(struct vblk *b)
{
    int r = virtio_begin(&b->v, BLK_F_SIZE_MAX | BLK_F_RO | BLK_F_BLK_SIZE | BLK_F_FLUSH);
    if (r < 0) return r;
    r = virtq_setup(&b->v, &b->q, 0, 64);
    if (r < 0) return r;
    if (b->irq && virtq_set_vector(&b->v, &b->q, 0) < 0) b->irq = 0;
    virtio_ready(&b->v);
    return 0;
}

/* যে প্রথমে সময় পেরোনো দেখে সে-ই ডাকে (b->resetting সে বসিয়েছে, lq ছাড়া) */
static void vblk_reset(struct vblk *b)
{
    uint64_t f;
    int i, r;
    kprintf("[virtio] /dev/%s: no answer for %d s - resetting the disk\n", b->bdev.name, TIMEOUT_MS / 1000);
    r = virtio_reset(&b->v);
    if (r == 0) r = start_queue(b);
    f = spin_lock_irqsave(&b->lq);
    if (r < 0) b->gone = 1;                      /* slot-গুলো আটকেই থাকে: যন্ত্র হয়তো এখনো লেখে */
    for (i = 0; i < SLOTS; i++) if (b->s[i].busy && b->s[i].state == 0) b->s[i].state = 2;
    b->resetting = 0;
    spin_unlock_irqrestore(&b->lq, f);
    if (r < 0) kprintf("[virtio] /dev/%s: reset failed (%d) - the disk is offline\n", b->bdev.name, r);
    sched_wq_wake(&b->wq);
}

/* slot i-তে একটা অনুরোধ, শেষ হওয়া পর্যন্ত */
static int run(struct vblk *b, int i, uint32_t type, uint64_t sector, uint32_t bytes)
{
    int tries, st;
    for (tries = 0; tries < 2; tries++) {
        uint64_t f, seen, end;
        for (;;) {
            seen = b->wq;
            f = spin_lock_irqsave(&b->lq);
            if (b->gone) { spin_unlock_irqrestore(&b->lq, f); return -EIO; }
            if (!b->resetting) break;
            spin_unlock_irqrestore(&b->lq, f);
            nap(b, seen);
        }
        post(b, i, type, sector, bytes);
        b->cmds++;
        spin_unlock_irqrestore(&b->lq, f);
        end = timer_uptime_ms() + TIMEOUT_MS;
        for (;;) {
            int mine = 0, other = 0;
            seen = b->wq;                        /* দেখার আগে */
            f = spin_lock_irqsave(&b->lq);
            if (!b->resetting && !b->gone) other = reap(b) - (b->s[i].state == 1);
            st = b->s[i].state;
            if (!st && !b->resetting && timer_uptime_ms() > end) mine = b->resetting = 1;
            spin_unlock_irqrestore(&b->lq, f);
            if (other > 0) sched_wq_wake(&b->wq);    /* অন্যের উত্তর আমি তুলেছি — তাকে জাগানো */
            if (st) break;
            if (mine) { vblk_reset(b); continue; }
            nap(b, seen);
        }
        if (st == 1) {
            if (b->irq && !b->checked && b->cmds >= 64) {
                b->checked = 1;
                if (!b->irqs) {
                    b->irq = 0;
                    kprintf("[WARN] virtio: no interrupts from /dev/%s - polling\n", b->bdev.name);
                }
            }
            return b->req[i].status == 0 ? 0 : b->req[i].status == 2 ? -EOPNOTSUPP : -EIO;
        }
        if (b->gone) return -EIO;
    }
    return -ETIMEDOUT;
}

static int slot_get(struct vblk *b)
{
    for (;;) {
        uint64_t seen = b->wq, f = spin_lock_irqsave(&b->lq);
        int i, dead = b->gone;
        for (i = 0; i < b->nslots && b->s[i].busy; i++) { }
        if (i < b->nslots && !dead) b->s[i].busy = 1;
        spin_unlock_irqrestore(&b->lq, f);
        if (dead) return -EIO;
        if (i < b->nslots) return i;
        nap(b, seen);
    }
}

static void slot_put(struct vblk *b, int i)
{
    uint64_t f = spin_lock_irqsave(&b->lq);
    if (!b->gone) b->s[i].busy = 0;
    spin_unlock_irqrestore(&b->lq, f);
    sched_wq_wake(&b->wq);
}

static int rw(struct vblk *b, int write, uint64_t lba, uint32_t count, uint8_t *buf)
{
    uint32_t ss = b->bdev.sector_size, max = b->max_bytes / ss;
    int err = 0, i = slot_get(b);
    if (i < 0) return i;
    while (count && !err) {
        uint32_t n = count < max ? count : max, bytes = n * ss;
        if (write) memcpy(b->s[i].buf, buf, bytes);
        err = run(b, i, write ? T_OUT : T_IN, lba * (ss / 512), bytes);
        if (!err && !write) memcpy(buf, b->s[i].buf, bytes);
        buf += bytes;
        lba += n;
        count -= n;
    }
    slot_put(b, i);
    return err;
}

static int vblk_read(struct block_device *d, uint64_t lba, uint32_t count, void *buf)
{
    return rw((struct vblk *)d->driver_data, 0, lba, count, (uint8_t *)buf);
}

static int vblk_write(struct block_device *d, uint64_t lba, uint32_t count, const void *buf)
{
    return rw((struct vblk *)d->driver_data, 1, lba, count, (uint8_t *)(uintptr_t)buf);
}

static int vblk_flush(struct block_device *d)
{
    struct vblk *b = (struct vblk *)d->driver_data;
    int i, err;
    if (!(b->v.features & BLK_F_FLUSH)) return 0;    /* host-এর দিকে জমা রাখে না */
    i = slot_get(b);
    if (i < 0) return i;
    err = run(b, i, T_FLUSH, 0, 0);
    slot_put(b, i);
    return err;
}

/* প্যানিক: ইন্টারাপ্ট বন্ধ, অন্য কোর থামা। lq না পেলে নয়; পেলে শেষ পর্যন্ত ধরেই রাখা */
static int panic_one(struct vblk *b, uint32_t type, uint64_t sector, uint32_t bytes)
{
    uint64_t end = timer_uptime_ms() + 5000, spins = 0;
    int i = SLOTS - 1;
    post(b, i, type, sector, bytes);
    while (!b->s[i].state) {
        reap(b);
        cpu_pause();
        if (++spins > 2000000000ull || timer_uptime_ms() > end) return -ETIMEDOUT;
    }
    return b->req[i].status ? -EIO : 0;
}

static int vblk_panic_write(struct block_device *d, uint64_t lba, uint32_t count, const void *buf)
{
    struct vblk *b = (struct vblk *)d->driver_data;
    const uint8_t *p = (const uint8_t *)buf;
    uint32_t ss = d->sector_size, max = b->max_bytes / ss;
    int err = 0;
    if (b->resetting || b->gone || !spin_trylock(&b->lq)) return -EBUSY;
    while (count && !err) {
        uint32_t n = count < max ? count : max;
        memcpy(b->s[SLOTS - 1].buf, p, (size_t)n * ss);
        err = panic_one(b, T_OUT, lba * (ss / 512), n * ss);
        p += (size_t)n * ss;
        lba += n;
        count -= n;
    }
    if (!err && (b->v.features & BLK_F_FLUSH)) err = panic_one(b, T_FLUSH, 0, 0);
    spin_unlock(&b->lq);
    return err;
}

static const struct block_ops vblk_ops = { vblk_read, vblk_write, vblk_flush, vblk_panic_write };

static int slot_alloc(struct vblk *b, int i)
{
    b->s[i].buf_phys = pmm_alloc_contiguous(SLOT_PAGES, 0);
    if (!b->s[i].buf_phys) return -ENOMEM;
    b->s[i].buf = (uint8_t *)pmm_phys_to_virt(b->s[i].buf_phys);
    return 0;
}

static int setup(struct vblk *b)
{
    uint64_t cap;
    uint32_t bs = 512, sm;
    char id[21];
    int r, i;
    r = start_queue(b);
    if (r < 0) return r;
    if (b->q.size < SLOTS * 3) return -EIO;      /* QEMU ১২৮ বা ২৫৬ দেয় */
    b->req_phys = pmm_alloc_zeroed_page();
    if (!b->req_phys || slot_alloc(b, SLOTS - 1) < 0) return -ENOMEM;
    b->req = (volatile struct vreq *)pmm_phys_to_virt(b->req_phys);
    for (i = 0; i < SLOTS - 1 && slot_alloc(b, i) == 0; i++) { }
    if (!i) return -ENOMEM;
    b->nslots = i;
    cap = virtio_cfg32(&b->v, 0) | (uint64_t)virtio_cfg32(&b->v, 4) << 32;
    b->max_bytes = SLOT_PAGES * VMM_PAGE_SIZE;
    if ((b->v.features & BLK_F_SIZE_MAX) && (sm = virtio_cfg32(&b->v, 8)) != 0 && sm < b->max_bytes) b->max_bytes = sm & ~4095u;
    if (!b->max_bytes) return -EIO;
    if (b->v.features & BLK_F_BLK_SIZE) bs = virtio_cfg32(&b->v, 20);
    if (bs != 4096) bs = 512;                    /* অনুরোধ সবসময় ৫১২-র হিসাবে; অন্য মাপ শুধু পরামর্শ */
    if (cap < bs / 512) return -ENODEV;          /* খালি (যেমন ডিস্ক ছাড়া CD) */
    b->bdev.sector_size = bs;
    b->bdev.sector_count = cap / (bs / 512);
    b->bdev.read_only = (b->v.features & BLK_F_RO) != 0;
    b->bdev.ops = &vblk_ops;
    b->bdev.driver_data = b;
    memset(b->s[0].buf, 0, 32);
    b->s[0].busy = 1;
    memset(id, 0, sizeof(id));
    if (run(b, 0, T_GET_ID, 0, 20) == 0) memcpy(id, b->s[0].buf, 20);
    b->s[0].busy = 0;
    for (i = 0; id[i]; i++) if (id[i] < 32 || id[i] > 126) id[i] = '?';
    ksnprintf(b->bdev.model, sizeof(b->bdev.model), "Virtual disk (virtio)%s%s", id[0] ? " " : "", id);   /* "Virtual": main.c-র model_is_virtual */
    return 0;
}

static int vblk_probe(struct pci_device *pd)
{
    struct vblk *b;
    int r, kind = 0;
    if (ndisks >= MAX_DISKS) return -ENODEV;
    b = (struct vblk *)kzalloc(sizeof(*b));
    if (!b) return -ENOMEM;
    b->lq = (spinlock_t)SPINLOCK_INIT;
    b->index = ndisks;
    r = virtio_open(&b->v, pd);
    if (r < 0) {
        kprintf("[WARN] virtio-blk %04x: no virtio 1.0 registers (very old virtual machine)\n", pd->device_id);
        kfree(b);
        return -EIO;
    }
    disks[ndisks] = b;
    if (!kernel_cmdline_has("diskpoll")) {
        uint8_t vec = (uint8_t)(VBLK_MSI_VECTOR + ndisks);
        idt_register_handler(vec, vblk_isr);
        kind = pci_enable_msi_any(pd, vec, lapic_id());
        b->irq = kind > 0;
    }
    r = setup(b);
    if (r == 0) r = block_register(&b->bdev, "vd");
    if (r < 0) {
        kprintf("[WARN] virtio-blk: setup failed (%d)\n", r);
        virtio_reset(&b->v);                     /* এর পরে ইন্টারাপ্ট বা DMA নেই; মেমোরি ফেরত নয় (একবারই) */
        disks[ndisks] = NULL;
        return r == -ENODEV ? r : -EIO;
    }
    ndisks++;
    if (b->irq) kprintf("[virtio] /dev/%s: interrupts on (MSI-X vector 0x%x), %d commands at once\n", b->bdev.name,
                        VBLK_MSI_VECTOR + b->index, b->nslots);
    return 0;
}

static const struct pci_match vblk_ids[] = { PCI_MATCH_ID(0x1AF4, 0x1042), PCI_MATCH_ID(0x1AF4, 0x1001) };   /* modern, transitional */
static struct pci_driver vblk_driver = { .name = "virtio-blk", .ids = vblk_ids, .nids = 2, .probe = vblk_probe };

int virtio_blk_init(void)
{
    int n = pci_driver_register(&vblk_driver);
    return n < 0 ? 0 : n;
}
