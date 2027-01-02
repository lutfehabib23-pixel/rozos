/* rozOS — virtio-gpu (ধাপ ৪২aw): QEMU/KVM-এর পর্দা (-device virtio-vga বা virtio-gpu-pci)
 *
 * 2D অংশ: ছবি থাকে আমাদের RAM-এ (resource-এর backing)। TRANSFER_TO_HOST_2D বদলানো অংশ হোস্টে নেয়, RESOURCE_FLUSH
 * পর্দায় দেখায়, SET_SCANOUT বলে কোন resource দেখা যাবে — তাই মোড বদল আর page flip দুটোই শুধু কয়েকটা বার্তা।
 * স্পেক: OASIS virtio 1.2, ৫.৭। 3D (virgl) আর হোস্টের কার্সর নেওয়া হয় না।
 *
 * ইন্টারাপ্ট লাগে না: flush পাঠিয়ে অপেক্ষা করা হয় না, শেষ হলো কিনা পরের বার দেখা হয়। মোড বদলের মতো বিরল কাজে
 * একটু ঘুরে অপেক্ষা। সব ফাংশন display.c-র lock-এর ভেতরে। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/display.h>
#include <rozos/virtio.h>
#include <rozos/driver.h>
#include <rozos/pci.h>
#include <rozos/pmm.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <arch/x86_64/cpu.h>

#define CMD_GET_DISPLAY_INFO 0x0100
#define CMD_RESOURCE_CREATE  0x0101
#define CMD_RESOURCE_UNREF   0x0102
#define CMD_SET_SCANOUT      0x0103
#define CMD_RESOURCE_FLUSH   0x0104
#define CMD_TRANSFER_2D      0x0105
#define CMD_ATTACH_BACKING   0x0106
#define RESP_OK_NODATA       0x1100
#define RESP_OK_DISPLAY_INFO 0x1101
#define FMT_B8G8R8X8         2                   /* মেমোরিতে B G R X = 0x00RRGGBB */

struct hdr { uint32_t type, flags; uint64_t fence; uint32_t ctx, pad; };
struct rect { uint32_t x, y, w, h; };
struct c_create { struct hdr h; uint32_t id, format, width, height; };
struct c_unref { struct hdr h; uint32_t id, pad; };
struct c_scanout { struct hdr h; struct rect r; uint32_t scanout, id; };
struct c_flush { struct hdr h; struct rect r; uint32_t id, pad; };
struct c_transfer { struct hdr h; struct rect r; uint64_t offset; uint32_t id, pad; };
struct c_attach { struct hdr h; uint32_t id, n; uint64_t addr; uint32_t len, pad; };
struct r_display { struct hdr h; struct { struct rect r; uint32_t enabled, flags; } p[16]; };

/* এক slot = ৫১২ বাইট: [0] transfer, [128] flush, [256] আর [320] উত্তর; চারটা descriptor। সাধারণ বার্তা শেষ slot-এ একা */
#define SLOT_SZ  512
#define MAX_SLOT 16
#define BIG      (MAX_SLOT * SLOT_SZ)            /* বড় উত্তর (GET_DISPLAY_INFO) এখানে */

static struct virtio_dev vd;
static struct virtq q;
static uint8_t *mem;
static uint64_t mem_phys;
static uint32_t busy;                            /* কোন slot যন্ত্রের কাছে */
static int nslot;                                /* flush-এর slot; nslot নম্বরটা সাধারণ বার্তার */
static uint32_t scanout, res_base, width, bad;
static int dead;

static void reap(void)
{
    uint32_t id, len;
    while (virtq_pop(&q, &id, &len)) {
        uint32_t s = id / 4;
        if (s > (uint32_t)nslot) { bad++; continue; }
        if (s == (uint32_t)nslot || (id & 3) == 2) {          /* flush-এর উত্তর = slot খালি */
            if (s < (uint32_t)nslot && ((struct hdr *)(void *)(mem + s * SLOT_SZ + 320))->type != RESP_OK_NODATA) bad++;
            busy &= ~(1u << s);
        }
    }
}

static int wait_mask(uint32_t mask, uint32_t ms)
{
    uint64_t lim = (uint64_t)ms * 1000;
    uint32_t us = 0;
    for (reap(); busy & mask; reap()) {
        if (dead || us++ >= lim) return -ETIMEDOUT;
        __asm__ volatile("outb %%al, $0x80" : : "a"(0) : "memory");      /* ~১ µs; ইন্টারাপ্ট বন্ধ, তাই টাইমার এগোয় না */
    }
    return 0;
}

static void desc(uint32_t i, uint64_t addr, uint32_t len, int next, int write)
{
    q.desc[i].addr = addr;
    q.desc[i].len = len;
    q.desc[i].flags = (uint16_t)((next ? VRING_NEXT : 0) | (write ? VRING_WRITE : 0));
    q.desc[i].next = (uint16_t)(i + 1);
}

/* একটা বার্তা পাঠিয়ে উত্তর পর্যন্ত; out = NULL হলে "OK" ই যথেষ্ট */
static int cmd(const void *c, uint32_t len, uint32_t want, uint32_t rlen)
{
    uint32_t s = (uint32_t)nslot, off = s * SLOT_SZ, roff = rlen > 128 ? BIG : off + 256;
    struct hdr *r = (struct hdr *)(void *)(mem + roff);
    int e;
    if (dead) return -EIO;
    memcpy(mem + off, c, len);
    r->type = 0;
    desc(s * 4, mem_phys + off, len, 1, 0);
    desc(s * 4 + 1, mem_phys + roff, rlen, 0, 1);
    busy |= 1u << s;
    virtq_push(&q, (uint16_t)(s * 4));
    virtq_kick(&q);
    e = wait_mask(1u << s, 2000);
    if (e < 0) {
        dead = 1;                                /* উত্তর পরে এলে একই জায়গায় লিখত, তাই আর পাঠানো নয় */
        kprintf("virtio-gpu: no answer to command %x\n", ((const struct hdr *)c)->type);
        return e;
    }
    return r->type == want ? 0 : -EIO;
}

static void set_hdr(struct hdr *h, uint32_t type) { memset(h, 0, sizeof(*h)); h->type = type; }

static int ok(const void *c, uint32_t len) { return cmd(c, len, RESP_OK_NODATA, sizeof(struct hdr)); }

static void unref(uint32_t id)
{
    struct c_unref c;
    memset(&c, 0, sizeof(c));
    set_hdr(&c.h, CMD_RESOURCE_UNREF);
    c.id = id;
    ok(&c, sizeof(c));
}

static int do_scanout(uint32_t id, uint32_t w, uint32_t h)
{
    struct c_scanout c;
    memset(&c, 0, sizeof(c));
    set_hdr(&c.h, CMD_SET_SCANOUT);
    c.r.w = w;
    c.r.h = h;
    c.scanout = scanout;
    c.id = id;
    return ok(&c, sizeof(c));
}

static uint32_t cur_h, cur_bufs;

static int vg_set_mode(uint32_t w, uint32_t h, uint64_t phys, uint64_t bytes, uint32_t bufs)
{
    uint32_t base = res_base == 1 ? 3 : 1, i, made = 0;       /* নতুনগুলো পুরোনোর পাশে: না পারলে আগেরটাই থাকে */
    int r = 0;
    for (i = 0; i < bufs && r == 0; i++) {
        struct c_create c;
        struct c_attach a;
        memset(&c, 0, sizeof(c));
        set_hdr(&c.h, CMD_RESOURCE_CREATE);
        c.id = base + i;
        c.format = FMT_B8G8R8X8;
        c.width = w;
        c.height = h;
        r = ok(&c, sizeof(c));
        if (r < 0) break;
        made++;
        memset(&a, 0, sizeof(a));
        set_hdr(&a.h, CMD_ATTACH_BACKING);
        a.id = base + i;
        a.n = 1;
        a.addr = phys + i * bytes;
        a.len = (uint32_t)bytes;
        r = ok(&a, sizeof(a));
    }
    if (r == 0) r = do_scanout(base, w, h);
    if (r < 0) {
        for (i = 0; i < made; i++) unref(base + i);
        return r;
    }
    for (i = 0; res_base && i < cur_bufs; i++) unref(res_base + i);
    res_base = base;
    cur_bufs = bufs;
    width = w;
    cur_h = h;
    return 0;
}

static int vg_flush(uint32_t buf, uint32_t x, uint32_t y, uint32_t w, uint32_t h)
{
    struct c_transfer *t;
    struct c_flush *f;
    uint32_t s, off;
    if (dead) return 1;                          /* আর পাঠানো যায় না; জমিয়েও লাভ নেই */
    reap();
    for (s = 0; s < (uint32_t)nslot && (busy & (1u << s)); s++) ;
    if (s == (uint32_t)nslot) return 0;
    off = s * SLOT_SZ;
    t = (struct c_transfer *)(void *)(mem + off);
    f = (struct c_flush *)(void *)(mem + off + 128);
    memset(mem + off, 0, SLOT_SZ);
    t->h.type = CMD_TRANSFER_2D;
    t->r.x = x; t->r.y = y; t->r.w = w; t->r.h = h;
    t->offset = ((uint64_t)y * width + x) * 4;
    t->id = res_base + buf;
    f->h.type = CMD_RESOURCE_FLUSH;
    f->r = t->r;
    f->id = res_base + buf;
    desc(s * 4, mem_phys + off, sizeof(*t), 1, 0);
    desc(s * 4 + 1, mem_phys + off + 256, sizeof(struct hdr), 0, 1);
    desc(s * 4 + 2, mem_phys + off + 128, sizeof(*f), 1, 0);
    desc(s * 4 + 3, mem_phys + off + 320, sizeof(struct hdr), 0, 1);
    busy |= 1u << s;
    virtq_push(&q, (uint16_t)(s * 4));
    virtq_push(&q, (uint16_t)(s * 4 + 2));
    virtq_kick(&q);
    return 1;
}

static int vg_show(uint32_t buf) { return buf < cur_bufs ? do_scanout(res_base + buf, width, cur_h) : -EINVAL; }

static int vg_wait(uint32_t ms) { return dead ? 0 : wait_mask(~0u, ms); }

static const struct display_ops vg_ops = { "virtio-gpu", vg_set_mode, vg_flush, vg_show, vg_wait };

static int vg_probe(struct pci_device *pd)
{
    struct hdr h;
    struct r_display *d;
    uint32_t i, pw = 0, ph = 0;
    int r;
    if (mem || display_active()) return -ENODEV;              /* একটা পর্দাই চালানো হয় */
    r = virtio_open(&vd, pd);
    if (r < 0) { kprintf("[WARN] virtio-gpu: no virtio 1.0 registers\n"); return -EIO; }
    mem_phys = pmm_alloc_contiguous(3, 0);
    if (!mem_phys) return -ENOMEM;
    mem = (uint8_t *)pmm_phys_to_virt(mem_phys);
    memset(mem, 0, 3 * 4096);
    r = virtio_begin(&vd, 0);
    if (r == 0) r = virtq_setup(&vd, &q, 0, 64);
    if (r == 0 && q.size < 8) r = -EIO;
    if (r < 0) goto fail;
    q.avail->flags = 1;                          /* ইন্টারাপ্ট নয় */
    nslot = q.size / 4 - 1;
    if (nslot > MAX_SLOT - 1) nslot = MAX_SLOT - 1;
    virtio_ready(&vd);
    set_hdr(&h, CMD_GET_DISPLAY_INFO);
    r = cmd(&h, sizeof(h), RESP_OK_DISPLAY_INFO, sizeof(struct r_display));
    if (r < 0) goto fail;
    d = (struct r_display *)(void *)(mem + BIG);
    for (i = 0; i < 16; i++) {
        if (!d->p[i].enabled) continue;
        scanout = i;
        pw = d->p[i].r.w;
        ph = d->p[i].r.h;
        break;
    }
    if (pw > 8192 || ph > 8192) pw = ph = 0;
    r = display_register(&vg_ops, pw, ph);
    if (r < 0) goto fail;
    kprintf("virtio-gpu: the screen is now on virtio-gpu (host prefers %ux%u), %d updates at a time\n", pw, ph, nslot);
    return 0;
fail:
    kprintf("[WARN] virtio-gpu: setup failed (%d), the boot framebuffer stays\n", r);
    virtio_reset(&vd);                           /* virtio-vga আবার সাধারণ VGA হয়ে যায় */
    virtio_fail(&vd);
    dead = 1;
    return r == -ENODEV ? -EIO : r;
}

static const struct pci_match vg_ids[] = { PCI_MATCH_ID(0x1AF4, 0x1050) };
static struct pci_driver vg_driver = { .name = "virtio-gpu", .ids = vg_ids, .nids = 1, .probe = vg_probe };

int virtio_gpu_init(void)
{
    pci_driver_register(&vg_driver);
    return display_active();
}
