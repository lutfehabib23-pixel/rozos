/* rozOS — ব্লক ডিভাইস স্তর ও cache (rozos/block.h দেখুন)
 *
 * cache-এর একক 4 KiB (512-বাইট sector হলে ৮টা)। প্রতিটি এন্ট্রির ডেটা PMM-এর একটা
 * পুরো পেজ (HHDM দিয়ে অ্যাক্সেস)। পূর্ণ হলে সবচেয়ে কম সম্প্রতি ব্যবহৃত (LRU) এন্ট্রি
 * বদলানো হয়।
 *
 * ধাপ ২৫খ: write-back। ছোট লেখা (bitmap, inode, superblock, ছোট ফাইল) সাথে সাথে ডিস্কে
 * না গিয়ে cache-এ "dirty" হয়ে থাকে — একই ব্লক বারবার বদলালেও ডিস্কে যায় একবার।
 * "bflush" কার্নেল-থ্রেড ~২ সেকেন্ড পরপর dirty অংশগুলো ঠিকানার ক্রমে সাজিয়ে, পাশাপাশি
 * chunk জুড়ে বড় কমান্ডে (BIG_WRITE পর্যন্ত) লেখে; প্রতিটা কমান্ডের ফাঁকে lock ছাড়ে।
 * sync/fsync/umount/reboot/poweroff সব সাথে সাথে লেখে। বড় একটানা লেখা আগের মতোই
 * সরাসরি ডিস্কে (write-through)। flusher চালুর আগে (বুটের শুরুতে) সব write-through।
 *
 * ধাপ ৩৬ণ: (১) read-ahead — টানা পড়া (ফাইল একটানা) চিনলে পরের chunk-গুলো এক কমান্ডে
 * (64 KiB থেকে দ্বিগুণ হয়ে 256 KiB পর্যন্ত) পড়ে cache-এ রাখা; আগে প্রতিটা 4 KiB আলাদা
 * কমান্ড ছিল (USB HDD-তে ~10 MB/s)। এলোমেলো পড়ায় আগের মতো এক chunk।
 * (২) cache RAM অনুযায়ী: প্রথম ডিস্ক নিবন্ধনের সময় RAM-এর ১/৮ (কমপক্ষে 16 MiB, সর্বোচ্চ
 * 1 GiB) পর্যন্ত এন্ট্রি; পেজ লাগলে তবেই নেওয়া, আর RAM-এর ১/৮-এর কম খালি থাকলে নতুন পেজ
 * নয় (পুরোনোটাই বদলায়)। খালি RAM ১/১৬-এর নিচে নামলে bflush পুরোনো পরিষ্কার অংশের পেজ
 * ফেরত দেয় (প্রোগ্রামের জন্য)। (৩) LRU এখন তালিকা — আগে প্রতিটা miss-এ পুরো cache ঘোরা হতো। */

/* ধাপ ৪১ঠ: ডিস্কের কমান্ড চলার সময় block_lock ধরা থাকে না, তাই এক ডিস্ক ধীর হলে অন্য ডিস্ক বা cache-এ থাকা ফাইল
 * থামে না।
 *   লেখা: বড় লেখাও cache-এ "dirty" হয়; তিনটা bflush থ্রেড (একেকটা একেক ডিস্কে) ঠিকানার ক্রমে 256 KiB করে লেখে।
 *     যে chunk ডিস্কে যাচ্ছে তার wb = 1: cache থেকে সরানো যায় না, আর সেটা শেষ না হলে আবার পাঠানো যায় না (প্রতি
 *     ডিস্কে একবারে একটাই লেখা — flushing)। মাঝে আবার লেখা হলে আবার dirty হয়, পরে আবার যায়।
 *   সীমা: একটা ডিস্কে প্রায় ১ সেকেন্ডের লেখা (4-64 MiB, মাপা গতি থেকে) জমলে লেখক block_throttle-এ থামে।
 *   পড়া (fill): না-থাকা chunk lock ছেড়ে নিজের বাফারে পড়া, পরে cache-এ বসানো। মাঝে ওই এলাকায় কেউ লিখলে (wseq
 *     বদলালে) পড়াটা ফেলে দেওয়া হয় — পুরোনো ডেটা কখনো বসে না। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/block.h>
#include <rozos/devfs.h>
#include <rozos/pmm.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/sched.h>
#include <rozos/heap.h>
#include <rozos/timer.h>
#include <rozos/printf.h>
#include <rozos/vfs.h>
#include <rozos/spinlock.h>

#define CHUNK_SIZE     4096ULL
#define CACHE_ENTRIES  4096          /* ধাপ ২৫খ: 16 MiB (আগে 256 = 1 MiB); পেজ লাগলে তবেই নেওয়া
                                      * ধাপ ৩৬ণ: এটা এখন সবচেয়ে ছোট মাপ (RAM কম হলে) */
#define CACHE_MAX      262144        /* ধাপ ৩৬ণ: সর্বোচ্চ 1 GiB */
#define RA_START       16            /* ধাপ ৩৬ণ: টানা পড়ার প্রথম read-ahead (64 KiB) */
#define RA_MAX         (BIG_WRITE / CHUNK_SIZE)   /* ধাপ ৩৬ণ: সর্বোচ্চ 256 KiB এক কমান্ডে */
#define RECLAIM_BATCH  4096          /* ধাপ ৩৬ণ: bflush একবারে কতটা পেজ ফেরত দেয় (16 MiB) */
#define BIG_WRITE      (256 * 1024)  /* ধাপ ২৫ক: একটানা লেখার এক কমান্ডে সর্বোচ্চ */
#define HASH_SIZE      1024          /* ধাপ ২৫খ: (dev, chunk) → এন্ট্রি দ্রুত খোঁজা */
#define DIRTY_LO       1024          /* ধাপ ৪১ঠ: এক ডিস্কে জমার সীমা কমপক্ষে 4 MiB ... */
#define DIRTY_HI       16384         /*          ... সর্বোচ্চ 64 MiB (মাঝে: ১ সেকেন্ডের লেখা) */
#define DIRTY_BG       256           /* ধাপ ৪১ঠ: 1 MiB জমলেই bflush পেছনে লেখা শুরু করে */
#define SWEEP_MS       2000          /* ধাপ ৪১ঠ: এতক্ষণ পরে আবার শুরুর ঠিকানা থেকে (bitmap ইত্যাদি বারবার নয়) */
#define NFLUSHERS      3
#define NFBUFS         8             /* ধাপ ৪১ঠ: lock ছাড়া পড়া/লেখার 256 KiB বাফার (লাগলে তবেই নেওয়া) */
#define WSEQ_N         1024
#define FLUSH_AGE_MS   2000          /* ধাপ ২৫খ: এর বেশি পুরোনো dirty থাকলে bflush লেখে */
#define FLUSH_RUN      (BIG_WRITE / CHUNK_SIZE)

struct cache_entry {
    struct block_device *dev;
    uint64_t chunk;                  /* বাইট offset / CHUNK_SIZE */
    uint64_t last_use;
    uint8_t *data;                   /* NULL = এখনো পেজ নেওয়া হয়নি */
    int valid;
    int dirty;                       /* ধাপ ২৫খ: ডিস্কে এখনো লেখা হয়নি */
    int wb;                          /* ধাপ ৪১ঠ: এই মুহূর্তে ডিস্কে লেখা হচ্ছে — সরানো যাবে না */
    uint64_t dirty_ms;               /* কখন থেকে dirty */
    uint8_t fails;                   /* ধাপ ২৭ক-৩: লেখা কতবার ব্যর্থ (৩ হলে তবেই বাদ) */
    uint32_t hnext;                  /* hash-এর পরের এন্ট্রি (index + 1; 0 = শেষ) */
    uint32_t lprev, lnext;           /* ধাপ ৩৬ণ: LRU তালিকা (valid) বা খালি-তালিকা (lnext); index + 1 */
    uint64_t phys;                   /* ধাপ ৩৬ণ: data-র physical ঠিকানা (পেজ ফেরত দিতে) */
    uint32_t dprev, dnext;           /* ধাপ ৪১ঝ: শুধু dirty এন্ট্রির তালিকা (index + 1) */
    volatile uint32_t pin;           /* ধাপ ৪২ঝ: কয়জন block_lock ছাড়া এখান থেকে কপি করছে; PIN_DEAD = এর মধ্যে বাদ */
};
#define PIN_DEAD   0x80000000u
#define PIN_RUN    64                /* ধাপ ৪২ঝ: এক দফায় lock ছাড়া সর্বোচ্চ কপি (256 KiB) */
#define PIN_MIN    2048              /* এর ছোট পড়া lock ধরেই — আবার lock নেওয়াটা কপির চেয়ে দামি */

static struct block_device *devices[BLOCK_MAX_DEVICES];
static size_t dev_count;
static struct cache_entry cache_small[CACHE_ENTRIES];   /* ধাপ ৩৬ণ: বড়টা না পেলে এটাই */
static struct cache_entry *cache = cache_small;
static size_t cache_n = CACHE_ENTRIES;
static uint64_t use_clock;
static uint32_t hash_small[HASH_SIZE];
static uint32_t *hash_head = hash_small;  /* index + 1; 0 = খালি */
static uint32_t hash_size = HASH_SIZE;
/* ধাপ ৩৬ণ: LRU (পুরোনো → নতুন), পেজসহ খালি এন্ট্রি, পেজ-ছাড়া খালি এন্ট্রি, কখনো না-ছোঁয়া এন্ট্রি শুরু */
static uint32_t lru_head, lru_tail, free_page_list, free_nopage_list;
static size_t fresh_next;
static int cache_sized;
static uint64_t cache_pages;                /* এখন cache-এর হাতে কত পেজ */
static uint64_t keep_free_pages, low_free_pages;
static uint8_t *ra_buf;                     /* ধাপ ৩৬ণ: read-ahead-এর এক কমান্ডের জায়গা */
static struct block_ra_stats ra;            /* ধাপ ৩৬ণ */
static size_t dirty_count;
/* ধাপ ৪১ঝ: dirty এন্ট্রিগুলোর আলাদা তালিকা — flush আগে প্রতিটা টুকরোর জন্য পুরো cache (বেশি RAM-এ
 * ২,৬২,১৪৪টা পর্যন্ত) ঘুরত; এখন শুধু dirty-গুলো (DIRTY_MAX-এর আশেপাশে) */
static uint32_t dirty_head, dirty_tail;
static struct thread *flusher;
static uint8_t *flush_buf;             /* পাশাপাশি chunk জোড়া লাগানোর জায়গা (BIG_WRITE) */
static struct block_wb_stats wb;       /* kmon usbstat/disks */
/* ধাপ ৪১জ: না-লেখা ডেটা হারালে বাড়ে — fsync এটা মিলিয়ে একবার -EIO দেয় */
static volatile uint32_t wb_errseq;
uint32_t block_err_seq(void) { return wb_errseq; }
static struct kmutex block_lock = KMUTEX_INIT("block");   /* ধাপ ৬; ২৫খ-এ ওপরে আনা */
/* ধাপ ৪১ঠ */
static uint32_t wb_total;                   /* সব ডিস্ক মিলে wb chunk */
static volatile uint64_t flush_wq, wb_wq;   /* bflush-কে জাগানো; একটা লেখা শেষ হওয়ার খবর */
static uint8_t *fbuf[NFBUFS];
static uint8_t fbuf_used[NFBUFS];
static uint32_t wseq[WSEQ_N], direct_seq;   /* এলাকা (64 chunk) ধরে লেখার গণনা (fill) */
uint32_t block_dev_err_seq(struct block_device *dev)
{
    while (dev && dev->parent) dev = dev->parent;
    return dev ? dev->lost_seq : wb_errseq;
}
struct thread *block_lock_owner(void) { return block_lock.owner; }   /* ধাপ ২৭ক-৪: hangwatch */

/* ধাপ ২০গ: ডিস্কে আসলে কত বাইট পড়া/লেখা হলো (Settings > Performance-এ প্রতি সেকেন্ডের গতি) */
static volatile uint64_t io_read_bytes, io_write_bytes;
static int phys_read(struct block_device *dev, uint64_t lba, uint32_t n, void *buf)
{
    atomic_fetch_add64(&io_read_bytes, (uint64_t)n * dev->sector_size);     /* ৪১ঠ: lock ছাড়াও */
    return dev->ops->read(dev, lba, n, buf);
}
static int phys_write(struct block_device *dev, uint64_t lba, uint32_t n, const void *buf)
{
    atomic_fetch_add64(&io_write_bytes, (uint64_t)n * dev->sector_size);
    return dev->ops->write(dev, lba, n, buf);
}
void block_ra_get_stats(struct block_ra_stats *out)   /* ধাপ ৩৬ণ: kmon/Settings */
{
    *out = ra;
    out->cache_max_bytes = (uint64_t)cache_n * CHUNK_SIZE;
    out->cache_bytes = cache_pages * CHUNK_SIZE;
}

void block_io_stats(uint64_t *read_bytes, uint64_t *write_bytes, uint64_t *cache_bytes, uint64_t *dirty_bytes)
{
    size_t i, used = 0;
    for (i = 0; i < cache_n; i++) if (cache[i].valid && cache[i].data) used++;
    *read_bytes = io_read_bytes;
    *write_bytes = io_write_bytes;
    *cache_bytes = (uint64_t)used * CHUNK_SIZE;
    *dirty_bytes = (uint64_t)(dirty_count + wb_total) * CHUNK_SIZE;
}

/* ---------- নিবন্ধন ---------- */

static int64_t dev_file_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    struct block_device *d = (struct block_device *)ctx;
    uint64_t size = d->sector_count * d->sector_size;
    int err;
    if (off >= size) {
        return 0;
    }
    if (len > size - off) {
        len = (size_t)(size - off);
    }
    err = block_read_bytes(d, off, buf, len);
    return err < 0 ? err : (int64_t)len;
}

static int64_t dev_file_write(void *ctx, uint64_t off, const void *buf, size_t len)
{
    struct block_device *d = (struct block_device *)ctx;
    uint64_t size = d->sector_count * d->sector_size;
    int err;
    if (off >= size) {
        return -ENOSPC;
    }
    if (len > size - off) {
        len = (size_t)(size - off);
    }
    block_throttle(d, len);                      /* ধাপ ৪১ঠ: dd ইত্যাদিও সীমার মধ্যে */
    err = block_write_bytes(d, off, buf, len);
    return err < 0 ? err : (int64_t)len;
}

static void cache_size_from_ram(void);

int block_register(struct block_device *dev, const char *prefix)
{
    size_t i, n = 0, plen = strlen(prefix);

    if (!cache_sized) {
        cache_size_from_ram();                       /* ধাপ ৩৬ণ: প্রথম ডিস্কের আগে, cache তখনো খালি */
    }
    if (dev_count >= BLOCK_MAX_DEVICES) {
        return -ENOMEM;
    }
    if (dev->sector_size == 0 || CHUNK_SIZE % dev->sector_size != 0) {
        return -EINVAL;                               /* 512 বা 4096 বাইট sector সাপোর্টেড */
    }
    if (plen + 2 > BLOCK_NAME_MAX) {
        return -ENAMETOOLONG;
    }
    /* ধাপ ৩৮ণ: প্রথম খালি অক্ষর (আগে = কয়টা আছে) — খুলে নেওয়া USB ডিস্ক block_release হলে তার নাম
     * আবার পাওয়া যায় (sdb খুলে আবার লাগালে আবার sdb, sdc-sdd… নয়); বুটে আগের মতোই পরপর */
    for (n = 0; n < 26; n++) {
        int taken = 0;
        for (i = 0; i < dev_count; i++) {
            if (!devices[i]->parent && !strncmp(devices[i]->name, prefix, plen) &&
                devices[i]->name[plen] == (char)('a' + n) && !devices[i]->name[plen + 1]) {
                taken = 1;
                break;
            }
        }
        if (!taken) break;
    }
    if (n >= 26) {
        return -ENOMEM;
    }
    memcpy(dev->name, prefix, plen);
    dev->name[plen] = (char)('a' + n);
    dev->name[plen + 1] = '\0';
    devices[dev_count++] = dev;
    devfs_register(dev->name, dev_file_read, dev_file_write, dev);
    return 0;
}

int block_register_partition(struct block_device *part)
{
    struct block_device *disk = part->parent;
    size_t plen;
    if (!disk || dev_count >= BLOCK_MAX_DEVICES || part->part_number == 0 || part->part_number > 99) {
        return -EINVAL;
    }
    plen = strlen(disk->name);
    if (plen + 3 > BLOCK_NAME_MAX) {
        return -ENAMETOOLONG;
    }
    memcpy(part->name, disk->name, plen);
    if (part->part_number >= 10) {
        part->name[plen++] = (char)('0' + part->part_number / 10);
    }
    part->name[plen++] = (char)('0' + part->part_number % 10);
    part->name[plen] = '\0';
    part->sector_size = disk->sector_size;
    part->ops = NULL;
    memcpy(part->model, disk->model, sizeof(part->model));
    devices[dev_count++] = part;
    devfs_register(part->name, dev_file_read, dev_file_write, part);
    return 0;
}

size_t block_device_count(void) { return dev_count; }

/* ধাপ ৩৮ণ: block_release তালিকা ছোট করতে পারে, আর অনেকে lock ছাড়া count → at(i) ঘোরে —
 * মাঝখানে ছোট হলে NULL-এর বদলে এই খালি, খুলে-নেওয়া ডিস্ক (কেউ ছোঁয় না, কিছু করে না) */
static struct block_device gone_dev = { .offline = 1 };
static void cache_drop(struct cache_entry *e);

struct block_device *block_device_at(size_t index)
{
    return index < dev_count ? devices[index] : &gone_dev;
}

/* ধাপ ৩৮ণ: খুলে নেওয়া (offline) ডিস্ক আর তার partition তালিকা থেকে সরানো, যাতে নাম আর ঘর
 * আবার ব্যবহার হয় (আগে USB পেন খুলে-লাগালে sdb, sdc, sdd… বাড়ত, ৩২-এ থামত)। শুধু যখন
 * কিছুই mount করা নেই; cache-এর অংশ ফেলে দেওয়া হয় (dirty আগেই হারিয়েছে — offline)।
 * partition-এর struct ছেড়ে দেওয়া হয় না (lock ছাড়া কেউ pointer ধরে থাকতে পারে — ছোট, নিরাপদ)।
 * ফেরত 0 = সরানো হলো, -EBUSY = এখনো mount করা, -EINVAL = online বা partition */
int block_release(struct block_device *disk)
{
    size_t i, j, k;
    if (!disk || disk->parent || !disk->offline || !disk->name[0]) {
        return -EINVAL;
    }
    for (k = 0; k < vfs_mount_count(); k++) {
        const struct mount *m = vfs_mount_at(k);
        struct block_device *s;
        if (!m || !m->active) continue;
        s = block_find(m->source);
        while (s && s->parent) s = s->parent;
        if (s == disk) return -EBUSY;
    }
    kmutex_lock(&block_lock);
    for (k = 0; disk->flushing || disk->fl_busy || disk->io_busy; k++) {   /* ধাপ ৪১ঠ: চলতি কমান্ড শেষ হোক */
        kmutex_unlock(&block_lock);
        if (k >= 200 || !sched_can_sleep()) return -EBUSY;
        sched_sleep_ms(10);
        kmutex_lock(&block_lock);
    }
    for (i = 0; i < cache_n; i++) {
        if (cache[i].valid && cache[i].dev == disk) {
            cache_drop(&cache[i]);
        }
    }
    for (i = j = 0; i < dev_count; i++) {
        struct block_device *d = devices[i];
        if (d == disk || d->parent == disk) {
            d->offline = 1;
            continue;
        }
        devices[j++] = d;
    }
    for (i = j; i < dev_count; i++) {
        devices[i] = &gone_dev;
    }
    dev_count = j;
    kmutex_unlock(&block_lock);
    return 0;
}

struct block_device *block_find(const char *name)
{
    size_t i;
    if (!strncmp(name, "/dev/", 5)) {
        name += 5;
    }
    for (i = 0; i < dev_count; i++) {
        if (!strcmp(devices[i]->name, name)) {
            return devices[i];
        }
    }
    return NULL;
}

/* ---------- cache ---------- */

/* ধাপ ২৫খ: hash — আগে প্রতিটা খোঁজায় পুরো cache ঘোরা হতো (২৫৬টা; এখন ৪০৯৬টা) */
static uint32_t hash_of(struct block_device *dev, uint64_t chunk)
{
    uint64_t h = ((uint64_t)(uintptr_t)dev >> 4) ^ (chunk * 0x9E3779B97F4A7C15ULL);
    return (uint32_t)((h >> 32) % hash_size);
}

static void hash_insert(struct cache_entry *e)
{
    uint32_t h = hash_of(e->dev, e->chunk);
    e->hnext = hash_head[h];
    hash_head[h] = (uint32_t)(e - cache) + 1;
}

static void hash_remove(struct cache_entry *e)
{
    uint32_t *p = &hash_head[hash_of(e->dev, e->chunk)];
    uint32_t me = (uint32_t)(e - cache) + 1;
    while (*p) {
        if (*p == me) {
            *p = e->hnext;
            break;
        }
        p = &cache[*p - 1].hnext;
    }
    e->hnext = 0;
}

/* ---------- ধাপ ৩৬ণ: LRU তালিকা ---------- */
static uint32_t idx_of(struct cache_entry *e) { return (uint32_t)(e - cache) + 1; }

static void lru_unlink(struct cache_entry *e)
{
    if (e->lprev) cache[e->lprev - 1].lnext = e->lnext; else lru_head = e->lnext;
    if (e->lnext) cache[e->lnext - 1].lprev = e->lprev; else lru_tail = e->lprev;
    e->lprev = e->lnext = 0;
}

static void lru_append(struct cache_entry *e)
{
    e->lnext = 0;
    e->lprev = lru_tail;
    if (lru_tail) cache[lru_tail - 1].lnext = idx_of(e); else lru_head = idx_of(e);
    lru_tail = idx_of(e);
}

/* ধাপ ৪১ঝ: dirty তালিকা — e->dirty বদলানোর প্রতিটা জায়গা থেকে (set_dirty_flag) */
static void set_dirty_flag(struct cache_entry *e, int on)
{
    if (!!e->dirty == !!on) return;
    if (on) {
        e->dnext = 0;
        e->dprev = dirty_tail;
        if (dirty_tail) cache[dirty_tail - 1].dnext = idx_of(e); else dirty_head = idx_of(e);
        dirty_tail = idx_of(e);
        e->dirty = 1;
        dirty_count++;
        e->dev->dirty_n++;                       /* ধাপ ৪১ঠ */
    } else {
        if (e->dprev) cache[e->dprev - 1].dnext = e->dnext; else dirty_head = e->dnext;
        if (e->dnext) cache[e->dnext - 1].dprev = e->dprev; else dirty_tail = e->dprev;
        e->dprev = e->dnext = 0;
        e->dirty = 0;
        dirty_count--;
        e->dev->dirty_n--;
    }
}

/* ---------- ধাপ ৪২ঝ: lock ছাড়া কপি ----------
 * আগে cache থেকে কপির পুরো সময় সবার একটাই block_lock ধরা থাকত — চার কোরে চারজন পড়লেও একজন করে। এখন lock ধরে শুধু
 * এন্ট্রি খোঁজা আর pin; কপি lock ছাড়া। pin বাড়ে শুধু block_lock ধরে, কমে যেকোনো সময়। pin থাকা এন্ট্রি cache_victim আর
 * cache_reclaim নেয় না; cache_drop করলে (ডিস্ক খুলে নেওয়া, block_write_direct) পেজটা শেষ unpin পর্যন্ত থাকে।
 * কপির মাঝে কেউ একই chunk-এ লিখলে মেশানো ডেটা আসতে পারত — সেটা ঠেকায় ওপরের স্তর: ফাইলের লেখক পাঠকদের শেষ হওয়ার
 * অপেক্ষা করে (vfs.c share_wait), আর ফাইলসিস্টেমের নিজের হিসাব mount-এর lock-এ। */
static int pin_kill(struct cache_entry *e)       /* 1 = এখনো কেউ ধরে আছে */
{
    uint32_t v = e->pin, o;
    while (v) {
        o = atomic_cmpxchg32(&e->pin, v, v | PIN_DEAD);
        if (o == v) return 1;
        v = o;
    }
    return 0;
}

static void unpin(struct cache_entry *e)         /* block_lock ছাড়া */
{
    if (atomic_fetch_add32(&e->pin, (uint32_t)-1) != (PIN_DEAD | 1)) return;
    kmutex_lock(&block_lock);                    /* বাদ দেওয়া এন্ট্রির শেষ পাঠক */
    e->pin = 0;
    e->lnext = free_page_list;
    free_page_list = idx_of(e);
    kmutex_unlock(&block_lock);
}

/* এন্ট্রি বাতিল (dirty হলে তার হিসাবও কমে — যে ডাকে সে নিশ্চিত যে ডেটা আর লাগবে না)
 * ধাপ ৩৬ণ: LRU থেকে সরে পেজসহ খালি-তালিকায় যায় */
static void cache_drop(struct cache_entry *e)
{
    if (!e->valid) return;
    e->fails = 0;
    set_dirty_flag(e, 0);                        /* ধাপ ৪১ঝ: dirty হলে হিসাব আর তালিকা থেকেও */
    hash_remove(e);
    lru_unlink(e);
    e->valid = 0;
    if (e->pin && pin_kill(e)) return;           /* ধাপ ৪২ঝ: কেউ কপি করছে — পেজটা তার শেষে (unpin) খালি হবে */
    e->lnext = free_page_list;
    free_page_list = idx_of(e);
}

/* এন্ট্রিকে (dev, chunk)-এর হিসেবে চালু করা */
static void cache_set(struct cache_entry *e, struct block_device *dev, uint64_t chunk)
{
    e->dev = dev;
    e->chunk = chunk;
    e->last_use = ++use_clock;
    set_dirty_flag(e, 0);                        /* ধাপ ৪১ঝ (নতুন এন্ট্রি আগে থেকেই পরিষ্কার) */
    e->valid = 1;
    hash_insert(e);
    lru_append(e);                                 /* ধাপ ৩৬ণ */
}

static void mark_dirty(struct cache_entry *e)
{
    if (e->dirty) {
        wb.absorbed++;                          /* ডিস্কে না গিয়েই আরেকটা লেখা জমল */
        return;
    }
    set_dirty_flag(e, 1);                        /* ধাপ ৪১ঝ */
    e->dirty_ms = timer_uptime_ms();
}

static void mark_clean(struct cache_entry *e)
{
    e->fails = 0;
    set_dirty_flag(e, 0);                        /* ধাপ ৪১ঝ */
}

static struct cache_entry *cache_find(struct block_device *dev, uint64_t chunk)
{
    uint32_t i = hash_head[hash_of(dev, chunk)];
    while (i) {
        struct cache_entry *e = &cache[i - 1];
        if (e->valid && e->dev == dev && e->chunk == chunk) {
            return e;
        }
        i = e->hnext;
    }
    return NULL;
}

static struct cache_entry *cache_lookup(struct block_device *dev, uint64_t chunk)
{
    struct cache_entry *e = cache_find(dev, chunk);
    if (e) {
        e->last_use = ++use_clock;
        if (lru_tail != idx_of(e)) {               /* ধাপ ৩৬ণ: সদ্য ব্যবহৃত — তালিকার শেষে */
            lru_unlink(e);
            lru_append(e);
        }
    }
    return e;
}

static int flush_locked(void);

/* ধাপ ২৫খ: বদলানোর এন্ট্রি — আগে পেজসহ খালি এন্ট্রি, তারপর নতুন পেজ, শেষে সবচেয়ে
 * পুরোনো "পরিষ্কার" এন্ট্রি। dirty এন্ট্রি কখনো সরাসরি নয় — সব dirty হলে আগে লিখে ফেলা।
 * পেজ না পেলে (মেমোরি কম) যা আছে তাতেই চলে।
 * ধাপ ৩৬ণ: খোঁজা তালিকা দিয়ে (আগে প্রতিবার পুরো cache ঘোরা); নতুন পেজ শুধু যখন RAM-এর
 * keep_free_pages-এর বেশি খালি আছে। */
static int may_take_page(void)
{
    struct pmm_stats st;
    if (!keep_free_pages) return 1;
    pmm_get_stats(&st);
    return st.free_pages > keep_free_pages;
}

static struct cache_entry *pop_free_page(void)
{
    struct cache_entry *e;
    if (!free_page_list) return NULL;
    e = &cache[free_page_list - 1];
    free_page_list = e->lnext;
    e->lnext = 0;
    return e;
}

static struct cache_entry *cache_victim(void)
{
    int pass;
    for (pass = 0; pass < 2; pass++) {
        struct cache_entry *e = pop_free_page();
        uint32_t i;
        if (e) {
            return e;
        }
        if ((free_nopage_list || fresh_next < cache_n) && may_take_page()) {
            uint64_t phys = pmm_alloc_page();
            if (phys) {
                if (free_nopage_list) {
                    e = &cache[free_nopage_list - 1];
                    free_nopage_list = e->lnext;
                    e->lnext = 0;
                } else {
                    e = &cache[fresh_next++];
                }
                e->phys = phys;
                e->data = (uint8_t *)pmm_phys_to_virt(phys);
                cache_pages++;
                return e;
            }
        }
        for (i = lru_head; i; i = cache[i - 1].lnext) {   /* সবচেয়ে পুরোনো পরিষ্কার */
            if (!cache[i - 1].dirty && !cache[i - 1].wb && !cache[i - 1].pin) {
                cache_drop(&cache[i - 1]);
                return pop_free_page();
            }
        }
        if (flush_locked() < 0 && pass) {
            break;
        }
    }
    return NULL;
}

/* ধাপ ৩৬ণ: প্রথম ডিস্কের আগে — RAM-এর ১/৮ পর্যন্ত এন্ট্রি (16 MiB … 1 GiB) */
static void cache_size_from_ram(void)
{
    struct pmm_stats st;
    size_t want, hs;
    cache_sized = 1;
    pmm_get_stats(&st);
    keep_free_pages = st.usable_pages / 8;
    low_free_pages = st.usable_pages / 16;
    want = (size_t)(st.usable_pages / 8);
    if (want > CACHE_MAX) want = CACHE_MAX;
    while (want > CACHE_ENTRIES) {
        struct cache_entry *c;
        uint32_t *h;
        for (hs = HASH_SIZE; hs < want / 4; hs *= 2) { }
        c = (struct cache_entry *)kmalloc(want * sizeof(*c));
        h = c ? (uint32_t *)kmalloc(hs * sizeof(*h)) : NULL;
        if (c && h) {
            memset(c, 0, want * sizeof(*c));
            memset(h, 0, hs * sizeof(*h));
            cache = c;
            cache_n = want;
            hash_head = h;
            hash_size = (uint32_t)hs;
            break;
        }
        if (c) kfree(c);
        want /= 2;
    }
    kprintf("[block] disk cache: up to %llu MiB (RAM %llu MiB), read-ahead up to %llu KiB\n",
            (unsigned long long)(cache_n * CHUNK_SIZE >> 20), (unsigned long long)(st.usable_pages * 4096 >> 20),
            (unsigned long long)(RA_MAX * CHUNK_SIZE / 1024));
}

/* ধাপ ৩৬ণ: খালি RAM কম — পুরোনো পরিষ্কার অংশের পেজ ফেরত (block_lock হাতে) */
static void cache_reclaim(void)
{
    struct pmm_stats st;
    uint32_t i, next, freed = 0;
    uint64_t batch;
    if (!low_free_pages) return;
    pmm_get_stats(&st);
    if (st.free_pages >= low_free_pages) return;
    batch = low_free_pages - st.free_pages + RECLAIM_BATCH;   /* একবারেই সীমার ওপরে (+16 MiB) */
    while (free_page_list && freed < batch) {          /* আগে যেগুলো এমনিই খালি */
        struct cache_entry *e = pop_free_page();
        pmm_free_page(e->phys);
        e->data = NULL;
        e->phys = 0;
        e->lnext = free_nopage_list;
        free_nopage_list = idx_of(e);
        cache_pages--;
        freed++;
    }
    for (i = lru_head; i && freed < batch; i = next) {
        struct cache_entry *e = &cache[i - 1];
        next = e->lnext;
        if (e->dirty || e->wb || e->pin) continue;
        cache_drop(e);
        e = pop_free_page();
        pmm_free_page(e->phys);
        e->data = NULL;
        e->phys = 0;
        e->lnext = free_nopage_list;
        free_nopage_list = idx_of(e);
        cache_pages--;
        freed++;
    }
    ra.reclaimed_pages += freed;
}

/* chunk-এ কতটা sector ডিস্কের ভেতরে পড়ে (শেষ chunk ছোট হতে পারে) */
static uint32_t chunk_sectors(struct block_device *dev, uint64_t chunk, uint64_t *first_lba)
{
    uint32_t per = (uint32_t)(CHUNK_SIZE / dev->sector_size);
    uint64_t lba = chunk * per;
    *first_lba = lba;
    if (lba >= dev->sector_count) {
        return 0;
    }
    if (lba + per > dev->sector_count) {
        per = (uint32_t)(dev->sector_count - lba);
    }
    return per;
}

/* chunk cache-এ আনা (দরকার হলে ডিস্ক থেকে) */
static int load_chunk(struct block_device *dev, uint64_t chunk, struct cache_entry **out)
{
    struct cache_entry *e = cache_lookup(dev, chunk);
    uint64_t lba;
    uint32_t n;
    int err;

    if (e) {
        dev->cache_hits++;
        *out = e;
        return 0;
    }
    dev->cache_misses++;
    n = chunk_sectors(dev, chunk, &lba);
    if (n == 0) {
        return -EINVAL;
    }
    e = cache_victim();
    if (!e) {
        return -ENOMEM;
    }
    if (n * dev->sector_size < CHUNK_SIZE) {
        memset(e->data, 0, CHUNK_SIZE);
    }
    err = phys_read(dev, lba, n, e->data);
    dev->reads++;
    if (err < 0) {
        e->lnext = free_page_list;                /* ধাপ ৩৬ণ: এন্ট্রি হারিয়ে না যায় */
        free_page_list = idx_of(e);
        return err;
    }
    cache_set(e, dev, chunk);
    *out = e;
    return 0;
}

/* ধাপ ২৪গ: পুরো chunk-টাই নতুন লেখা হবে — আগে ডিস্ক থেকে পড়ার দরকার নেই
 * (আগে প্রতি ৪ KiB লেখায় একবার পড়া + একবার লেখা হতো; পেন ড্রাইভে খুব ধীর) */
static int load_chunk_for_write(struct block_device *dev, uint64_t chunk, int full, struct cache_entry **out)
{
    struct cache_entry *e;
    uint64_t lba;
    if (!full || cache_lookup(dev, chunk) || chunk_sectors(dev, chunk, &lba) * dev->sector_size != CHUNK_SIZE) {
        return load_chunk(dev, chunk, out);
    }
    dev->cache_misses++;
    e = cache_victim();
    if (!e) {
        return -ENOMEM;
    }
    cache_set(e, dev, chunk);
    *out = e;
    return 0;
}

/* ---------- পড়া/লেখা ---------- */

/* ধাপ ১১খ: partition-এর offset → parent ডিস্কের offset (সীমা যাচাই partition-এর মাপে) */
static int to_disk(struct block_device **dev, uint64_t *offset, size_t len, int write)
{
    struct block_device *d = *dev;
    if (*offset + len > d->sector_count * d->sector_size) {
        return -EINVAL;
    }
    if (d->parent && d->offline) {
        return -ENODEV;                          /* ধাপ ৩০ক: rescan-এর পরে আর নেই এমন partition */
    }
    while (d->parent) {
        if (write) d->writes++; else d->reads++;
        *offset += d->start_lba * d->sector_size;
        d = d->parent;
    }
    *dev = d;
    return 0;
}

/* ধাপ ৩৬ণ: chunk c নেই — টানা পড়া হলে (c == ra_next) বা অনুরোধ নিজেই বড় হলে পরের
 * না-থাকা পূর্ণ chunk-গুলোসহ এক কমান্ডে পড়া। need = এই অনুরোধে আর কয়টা chunk লাগবে। */
static int read_ahead(struct block_device *dev, uint64_t c, uint64_t need, struct cache_entry **out)
{
    uint64_t want, r = 1, lba, l2, i;
    uint32_t per = (uint32_t)(CHUNK_SIZE / dev->sector_size);
    int err;
    if (c == dev->ra_next && dev->ra_win) {
        dev->ra_win = dev->ra_win * 2 > RA_MAX ? RA_MAX : dev->ra_win * 2;
    } else if (c == dev->ra_next) {
        dev->ra_win = RA_START;
    } else {
        dev->ra_win = 0;                           /* এলোমেলো — শুধু যা চাওয়া হয়েছে */
    }
    want = need > dev->ra_win ? need : dev->ra_win;
    if (want > RA_MAX) want = RA_MAX;
    if (chunk_sectors(dev, c, &lba) != per) {
        return load_chunk(dev, c, out);
    }
    while (r < want && chunk_sectors(dev, c + r, &l2) == per && !cache_find(dev, c + r)) {
        r++;
    }
    if (r == 1) {
        return load_chunk(dev, c, out);
    }
    if (!ra_buf) {
        ra_buf = (uint8_t *)kmalloc(RA_MAX * CHUNK_SIZE);
        if (!ra_buf) return load_chunk(dev, c, out);
    }
    dev->cache_misses++;
    err = phys_read(dev, lba, (uint32_t)(r * per), ra_buf);
    dev->reads++;
    if (err < 0) {
        return load_chunk(dev, c, out);           /* বড়টা না হলে আগের মতো এক chunk */
    }
    ra.commands++;
    ra.chunks += r;
    *out = NULL;
    for (i = 0; i < r; i++) {
        struct cache_entry *e = cache_victim();
        if (!e) break;
        memcpy(e->data, ra_buf + i * CHUNK_SIZE, CHUNK_SIZE);
        cache_set(e, dev, c + i);
        if (i == 0) *out = e;
    }
    if (!*out) return -ENOMEM;
    if (i > 1) {                                   /* প্রথমটা এখনই লাগবে — LRU-র শেষে */
        lru_unlink(*out);
        lru_append(*out);
    }
    return 0;
}

/* ---------- ধাপ ৪১ঠ: lock ছাড়া পড়া ---------- */

/* 256 KiB বাফার (block_lock হাতে); না পেলে NULL — ডাকা জায়গা আগের পথে চলে। লেখার জন্য দুটো সংরক্ষিত */
static uint8_t *fbuf_get(int for_read)
{
    int i, used = 0;
    for (i = 0; i < NFBUFS; i++) used += fbuf_used[i];
    if (for_read && used >= NFBUFS - 2) return NULL;
    for (i = 0; i < NFBUFS; i++) {
        if (fbuf_used[i]) continue;
        if (!fbuf[i] && !(fbuf[i] = (uint8_t *)kmalloc(BIG_WRITE))) return NULL;
        fbuf_used[i] = 1;
        return fbuf[i];
    }
    return NULL;
}

static void fbuf_put(const uint8_t *b)
{
    int i;
    for (i = 0; b && i < NFBUFS; i++) if (fbuf[i] == b) fbuf_used[i] = 0;
}

static uint32_t *wseq_of(struct block_device *dev, uint64_t chunk)
{
    uint64_t h = ((uint64_t)(uintptr_t)dev >> 4) ^ ((chunk >> 6) * 0x9E3779B97F4A7C15ULL);
    return &wseq[(h >> 32) % WSEQ_N];
}

/* chunk c cache-এ নেই: সেটা আর পরের না-থাকা chunk-গুলো block_lock ছেড়ে পড়া। ahead = টানা পড়া চেনা (read_ahead-এর
 * নিয়ম)। ফেরত 0 = পড়া হয়েছে (cache আবার দেখতে হবে — মাঝে লেখা হলে নাও থাকতে পারে), <0 = এভাবে হলো না */
static int fill(struct block_device *dev, uint64_t c, uint64_t need, int ahead)
{
    uint32_t per = (uint32_t)(CHUNK_SIZE / dev->sector_size), s0, s1, sd;
    uint64_t want = need, r = 1, lba, l2, i;
    uint8_t *b;
    int err;
    if (!sched_can_sleep() || block_lock.depth != 1 || chunk_sectors(dev, c, &lba) != per) return -EAGAIN;
    if (!(b = fbuf_get(1))) return -EAGAIN;
    if (ahead) {
        if (c == dev->ra_next) dev->ra_win = !dev->ra_win ? RA_START : dev->ra_win * 2 > RA_MAX ? RA_MAX : dev->ra_win * 2;
        else dev->ra_win = 0;
        if (want < dev->ra_win) want = dev->ra_win;
    }
    if (want > RA_MAX) want = RA_MAX;
    while (r < want && chunk_sectors(dev, c + r, &l2) == per && !cache_find(dev, c + r)) r++;
    s0 = *wseq_of(dev, c);
    s1 = *wseq_of(dev, c + r - 1);
    sd = direct_seq;
    dev->io_busy++;
    dev->cache_misses++;
    dev->reads++;
    kmutex_unlock(&block_lock);
    err = phys_read(dev, lba, (uint32_t)(r * per), b);
    kmutex_lock(&block_lock);
    dev->io_busy--;
    if (err >= 0 && !dev->offline) {
        if (r > 1) {
            ra.commands++;
            ra.chunks += r;
        }
        for (i = r; i-- > 0; ) {                 /* উল্টো ক্রমে: প্রথমটা LRU-র শেষে (এখনই লাগবে) */
            struct cache_entry *e;
            uint32_t *q = wseq_of(dev, c + i);
            if (cache_find(dev, c + i) || sd != direct_seq ||
                *q != (q == wseq_of(dev, c) ? s0 : s1)) continue;   /* মাঝে লেখা হয়েছে — এই পড়া পুরোনো */
            e = cache_victim();
            if (!e) break;
            memcpy(e->data, b + i * CHUNK_SIZE, CHUNK_SIZE);
            cache_set(e, dev, c + i);
        }
    }
    fbuf_put(b);
    return err < 0 ? err : 0;
}

int block_range_cached(struct block_device *dev, uint64_t offset, size_t len)
{
    uint64_t c, last;
    int ok = 1;
    if (!len) return 1;
    kmutex_lock(&block_lock);
    if (to_disk(&dev, &offset, len, 0) == 0) {
        last = (offset + len - 1) / CHUNK_SIZE;
        for (c = offset / CHUNK_SIZE; ok && c <= last; c++) ok = cache_find(dev, c) != NULL;
    }
    kmutex_unlock(&block_lock);
    return ok;
}

void block_prefetch(struct block_device *dev, uint64_t offset, size_t len)
{
    uint64_t c, last;
    if (!len) return;
    kmutex_lock(&block_lock);
    if (to_disk(&dev, &offset, len, 0) == 0) {
        last = (offset + len - 1) / CHUNK_SIZE;
        for (c = offset / CHUNK_SIZE; c <= last && !dev->offline; c++) {
            if (!cache_find(dev, c)) {
                if (fill(dev, c, last - c + 1, 1) < 0) break;
                dev->ra_next = c + 1;
            } else if (c == dev->ra_next) {
                dev->ra_next = c + 1;
            }
        }
    }
    kmutex_unlock_yield(&block_lock);
}

/* block_lock ধরে ডাকা। ফেরত 1 = হয়েছে, আর lock এর মধ্যেই ছাড়া (ধাপ ৪২ঝ); 0 বা <0 = lock এখনো ধরা */
static int do_block_read_bytes(struct block_device *dev, uint64_t offset, void *buf, size_t len)
{
    uint8_t *out = (uint8_t *)buf;
    if (to_disk(&dev, &offset, len, 0) < 0 || offset + len > dev->sector_count * dev->sector_size) {
        return -EINVAL;
    }
    if (dev->offline) {
        return -ENODEV;                          /* ধাপ ১৫খ */
    }
    while (len) {
        uint64_t chunk = offset / CHUNK_SIZE;
        size_t in = (size_t)(offset % CHUNK_SIZE);
        size_t n = (size_t)(CHUNK_SIZE - in);
        struct cache_entry *e;
        int err;
        if (n > len) {
            n = len;
        }
        e = cache_lookup(dev, chunk);              /* ধাপ ৩৬ণ */
        if (!e && fill(dev, chunk, (offset + len - 1) / CHUNK_SIZE - chunk + 1, 1) == 0 &&
            (e = cache_lookup(dev, chunk)) != NULL) {
            dev->ra_next = chunk + 1;              /* ধাপ ৪১ঠ: lock ছেড়ে পড়া হয়েছে */
            err = 0;
        } else if (e) {
            dev->cache_hits++;
            err = 0;
            if (chunk == dev->ra_next) {
                dev->ra_next = chunk + 1;          /* টানা পড়া চলছে; মাঝের অন্য hit (যেমন ext2-র
                                                    * indirect ব্লক) ধারা ভাঙে না */
            }
        } else {
            err = read_ahead(dev, chunk, (offset + len - 1) / CHUNK_SIZE - chunk + 1, &e);
            dev->ra_next = chunk + 1;
        }
        if (err < 0) {
            return err;
        }
        if (len >= PIN_MIN && block_lock.depth == 1 && sched_can_sleep()) {   /* ধাপ ৪২ঝ: এটা আর পরের যেগুলো cache-এ আছে */
            struct cache_entry *p[PIN_RUN];
            uint32_t k = 1, i;
            size_t left = len - n;
            p[0] = e;
            while (left && k < PIN_RUN && (e = cache_lookup(dev, chunk + k)) != NULL) {
                p[k++] = e;
                left -= left < CHUNK_SIZE ? left : CHUNK_SIZE;
                dev->cache_hits++;
                if (chunk + k - 1 == dev->ra_next) dev->ra_next = chunk + k;
            }
            for (i = 0; i < k; i++) atomic_inc32(&p[i]->pin);
            kmutex_unlock(&block_lock);
            for (i = 0; i < k; i++) {
                memcpy(out, p[i]->data + in, n);
                unpin(p[i]);
                out += n;
                offset += n;
                len -= n;
                in = 0;
                n = len < CHUNK_SIZE ? len : (size_t)CHUNK_SIZE;
            }
            if (!len) return 1;
            kmutex_lock(&block_lock);
            if (dev->offline) return -ENODEV;
            continue;
        }
        memcpy(out, e->data + in, n);
        out += n;
        offset += n;
        len -= n;
    }
    return 0;
}

/* ধাপ ৪১ঠ: এক ডিস্কে কতটা জমতে দেওয়া — মাপা গতিতে প্রায় ১ সেকেন্ডের লেখা */
static uint32_t dirty_limit(const struct block_device *dev)
{
    uint32_t n = dev->wb_rate / (uint32_t)(CHUNK_SIZE / 1024);
    if (n < DIRTY_LO) n = DIRTY_LO;
    if (n > DIRTY_HI) n = DIRTY_HI;
    if (n > cache_n / 4) n = (uint32_t)(cache_n / 4);
    return n;
}

/* ছোট লেখা (log, settings) বড় কপির পেছনে দাঁড়ায় না — তাদের সীমা দেড় গুণ */
int block_must_wait(struct block_device *dev, size_t len)
{
    uint32_t lim;
    while (dev && dev->parent) dev = dev->parent;
    if (!dev || !flusher || dev->offline) return 0;
    lim = dirty_limit(dev);
    if (len <= 16384) lim += lim / 2;
    return dev->dirty_n + dev->wb_n > lim;
}

void block_throttle(struct block_device *dev, size_t len)
{
    uint64_t end = timer_uptime_ms() + 10000;    /* ডিস্ক একেবারে আটকে গেলেও চিরকাল নয় */
    uint32_t lost;
    while (dev && dev->parent) dev = dev->parent;
    if (!dev || !sched_can_sleep()) return;
    lost = dev->lost_seq;
    for (;;) {
        uint64_t seen = wb_wq;                   /* দেখার আগে — সংকেত হারায় না */
        cpu_mfence();
        if (!block_must_wait(dev, len) || dev->lost_seq != lost || timer_uptime_ms() > end) return;
        if (!dev->fl_busy) sched_wq_wake(&flush_wq);
        sched_wq_wait(&wb_wq, seen, 100);
    }
}

static int flush_step(struct block_device *only, uint64_t cutoff, int force);

static int do_block_write_bytes(struct block_device *dev, uint64_t offset, const void *buf, size_t len)
{
    const uint8_t *in_buf = (const uint8_t *)buf;
    if (to_disk(&dev, &offset, len, 1) < 0 || offset + len > dev->sector_count * dev->sector_size) {
        return -EINVAL;
    }
    if (dev->read_only) {
        return -EROFS;                           /* ধাপ ১৫খ: সুরক্ষিত ডিস্ক */
    }
    if (dev->offline) {
        return -ENODEV;                          /* ধাপ ১৫খ: খুলে নেওয়া পেন ড্রাইভ */
    }
    while (len) {
        uint64_t chunk = offset / CHUNK_SIZE, first_lba;
        size_t in = (size_t)(offset % CHUNK_SIZE);
        size_t n = (size_t)(CHUNK_SIZE - in);
        uint32_t ss = dev->sector_size, s_first, s_last;
        struct cache_entry *e;
        int err;

        /* ধাপ ২৫ক: chunk-এর শুরু থেকে অন্তত দুটো পুরো chunk — এক কমান্ডে (BIG_WRITE পর্যন্ত)।
         * আগে প্রতি ৪ KiB আলাদা USB কমান্ড ছিল। লেখা এখনো সাথে সাথে ডিস্কে (write-through);
         * cache-এ যে chunk-গুলো আছে সেগুলোও একই ডেটায় হালনাগাদ, যাতে পড়ায় পুরোনো না আসে। */
        /* ধাপ ৪১ঠ: এখন শুধু bflush চালুর আগে (বুট); পরে বড় লেখাও নিচে cache-এ জমে */
        if (!flusher && in == 0 && len >= 2 * CHUNK_SIZE &&
            chunk_sectors(dev, chunk, &first_lba) * ss == CHUNK_SIZE) {
            size_t big = len - len % CHUNK_SIZE, i;
            uint64_t last;
            if (big > BIG_WRITE) {
                big = BIG_WRITE;
            }
            last = chunk + big / CHUNK_SIZE - 1;
            for (i = 0; chunk + i <= last; i++) (*wseq_of(dev, chunk + i))++;   /* ধাপ ৪১ঠ */
            /* ধাপ ২৫খ: পুরো cache না ঘুরে hash দিয়ে শুধু এই chunk-গুলো */
            for (i = 0; chunk + i <= last; i++) {
                struct cache_entry *c = cache_find(dev, chunk + i);
                if (c) {
                    memcpy(c->data, in_buf + i * CHUNK_SIZE, CHUNK_SIZE);
                }
            }
            err = phys_write(dev, first_lba, (uint32_t)(big / ss), in_buf);
            dev->writes++;
            for (i = 0; chunk + i <= last; i++) {
                struct cache_entry *c = cache_find(dev, chunk + i);
                if (!c) {
                    continue;
                }
                if (err < 0) {
                    cache_drop(c);                       /* ডিস্কের সাথে না মিলতে পারে — বাতিল */
                } else {
                    mark_clean(c);                       /* ধাপ ২৫খ: পুরো chunk এইমাত্র ডিস্কে গেল */
                }
            }
            if (err < 0) {
                return err;
            }
            in_buf += big;
            offset += big;
            len -= big;
            continue;
        }

        if (n > len) {
            n = len;
        }
        /* chunk cache-এ এনে (আংশিক লেখার জন্য বাকি অংশ লাগে) তাতে বদল */
        if ((in || n < CHUNK_SIZE) && !cache_find(dev, chunk)) fill(dev, chunk, 1, 0);   /* ধাপ ৪১ঠ: lock ছেড়ে */
        (*wseq_of(dev, chunk))++;
        err = load_chunk_for_write(dev, chunk, in == 0 && n == CHUNK_SIZE, &e);   /* ধাপ ২৪গ */
        if (err < 0) {
            return err;
        }
        memcpy(e->data + in, in_buf, n);

        /* ধাপ ২৫খ: write-back — পরে bflush/sync একসাথে লিখবে */
        if (flusher) {
            mark_dirty(e);
            wb.cached_writes++;
            in_buf += n;
            offset += n;
            len -= n;
            continue;
        }

        /* শুধু বদলানো sector-গুলো ডিস্কে */
        chunk_sectors(dev, chunk, &first_lba);
        s_first = (uint32_t)(in / ss);
        s_last = (uint32_t)((in + n - 1) / ss);
        err = phys_write(dev, first_lba + s_first, s_last - s_first + 1, e->data + s_first * ss);
        dev->writes++;
        if (err < 0) {
            cache_drop(e);                           /* ডিস্কের সাথে না মিললে cache বাতিল */
            return err;
        }
        in_buf += n;
        offset += n;
        len -= n;
    }
    if (flusher && dev->dirty_n >= DIRTY_BG && !dev->fl_busy) sched_wq_wake(&flush_wq);   /* ধাপ ৪১ঠ */
    /* ধাপ ২৫খ: অনেক জমেছে — লেখক নিজেই লেখে। ৪১ঠ: সাধারণ ফাইলে এখানে আসার আগেই block_throttle থামায়; এটা যারা সেখানে
     * যায় না (কার্নেলের ভেতরের লেখা) তাদের জন্য, আর শুধু সীমার নিচে নামা পর্যন্ত */
    while (dev->dirty_n > 2 * dirty_limit(dev) || dirty_count + wb_total > cache_n - cache_n / 4) {
        wb.forced++;
        if (flush_step(dev->dirty_n ? dev : NULL, UINT64_MAX, 0) == 0) break;
    }
    return 0;
}

/* ---------- ধাপ ২৫খ: dirty অংশ ডিস্কে লেখা ---------- */

/* খুলে নেওয়া ডিস্কের dirty অংশ আর লেখার উপায় নেই — বাতিল (একবার জানানো) */
static void drop_offline(struct block_device *dev)
{
    size_t n = 0;
    uint32_t i, nx;
    for (i = dirty_head; i; i = nx) {            /* ধাপ ৪১ঝ: শুধু dirty তালিকা */
        nx = cache[i - 1].dnext;                 /* cache_drop তালিকা থেকে সরায় */
        if (cache[i - 1].valid && cache[i - 1].dev == dev) {
            if (cache[i - 1].wb) set_dirty_flag(&cache[i - 1], 0);   /* ধাপ ৪১ঠ: কমান্ড চলছে — শেষে ছাড়া যাবে */
            else cache_drop(&cache[i - 1]);
            n++;
        }
    }
    if (n) {
        wb.lost_chunks += n;
        wb_errseq++;                                 /* ধাপ ৪১জ */
        dev->lost_seq++;                             /* ধাপ ৪১ঠ */
        kprintf("[block] /dev/%s was removed: %llu KiB not yet written were lost\n", dev->name,
                (unsigned long long)(n * CHUNK_SIZE / 1024));
    }
}

/* ধাপ ৪১ঠ: dev-এর পরের যে dirty chunk লেখা হবে — শেষ লেখার পর থেকে ঠিকানার ক্রমে (elevator); শেষে পৌঁছালে বা SWEEP_MS
 * পেরোলে আবার সবচেয়ে ছোট ঠিকানা। cutoff-এর পরে dirty হওয়াগুলো বাদ (sync যেন চলতি লেখকের পেছনে না ছোটে)।
 * force (sync/fsync): আগে ব্যর্থ হওয়াও এখনই আবার — বাদ দিলে ডিস্কে না গিয়েও fsync "সফল" বলত */
static struct cache_entry *pick_dirty(struct block_device *dev, uint64_t cutoff, int force)
{
    struct cache_entry *low = NULL, *next = NULL, *e;
    uint64_t now = timer_uptime_ms();
    uint32_t i;
    int wrap = now - dev->wb_sweep_ms >= SWEEP_MS;
    if (!dev->dirty_n) return NULL;
    if (!wrap && (e = cache_find(dev, dev->wb_pos)) != NULL && e->dirty && !e->wb && !e->fails && e->dirty_ms <= cutoff) {
        return e;                                    /* টানা লেখা — তালিকা ঘোরা লাগে না */
    }
    for (i = dirty_head; i; i = e->dnext) {          /* ধাপ ৪১ঝ: শুধু dirty তালিকা */
        e = &cache[i - 1];
        if (e->dev != dev || e->wb || e->dirty_ms > cutoff) continue;
        /* ধাপ ২৭ক-৪: আগে ব্যর্থ লেখা ২ সেকেন্ড পরে তবেই আবার — আগে সাথে সাথে পরপর তিনবার
         * চেষ্টা হতো (প্রতিটায় USB-র নিজের অপেক্ষা), তাতে সিস্টেম অনেকক্ষণ আটকে থাকত */
        if (e->fails && !force && now - e->dirty_ms < 2000) continue;
        if (!low || e->chunk < low->chunk) low = e;
        if (e->chunk >= dev->wb_pos && (!next || e->chunk < next->chunk)) next = e;
    }
    if (next && !wrap) return next;
    dev->wb_sweep_ms = now;
    return low;
}

/* dev-এর এক কমান্ড (পাশাপাশি FLUSH_RUN পর্যন্ত chunk) লেখা। dev->flushing ডাকা জায়গা দেখে। unlocked = 1 হলে ডিস্কের
 * কাজের সময় block_lock ছাড়া। ফেরত: 1 = লেখা হলো, 0 = আর কিছু নেই, <0 = ত্রুটি */
static int flush_one_run(struct block_device *dev, uint64_t cutoff, int force, int unlocked)
{
    struct cache_entry *first = pick_dirty(dev, cutoff, force), *e;
    uint64_t lba, l2, chunk, t0;
    uint32_t ss = dev->sector_size, n, run = 1, lost = 0, i;
    uint8_t *b = NULL, *own = NULL;
    int err;

    if (!first) return 0;
    if (dev->offline) {
        drop_offline(dev);
        return 1;
    }
    chunk = first->chunk;
    n = chunk_sectors(dev, chunk, &lba);
    if (n * ss == CHUNK_SIZE && !first->fails) {     /* ২৭ক-৩: আগে ব্যর্থ হলে একা */
        if (unlocked) b = own = fbuf_get(0);
        else {
            if (!flush_buf) flush_buf = (uint8_t *)kmalloc(BIG_WRITE);   /* না পেলে এক chunk করে */
            b = flush_buf;
        }
        while (b && run < FLUSH_RUN) {
            e = cache_find(dev, chunk + run);
            if (!e || !e->dirty || e->wb || e->fails || chunk_sectors(dev, chunk + run, &l2) * ss != CHUNK_SIZE) break;
            run++;
        }
    }
    for (i = 0; i < run; i++) {
        e = i ? cache_find(dev, chunk + i) : first;
        if (b) memcpy(b + i * CHUNK_SIZE, e->data, CHUNK_SIZE);
        set_dirty_flag(e, 0);                        /* ধাপ ৪১ঠ: এর পরের লেখা আবার dirty করবে */
        e->wb = 1;
        dev->wb_n++;
        wb_total++;
    }
    dev->wb_pos = chunk + run;
    if (unlocked) kmutex_unlock(&block_lock);
    t0 = timer_uptime_ns();
    err = phys_write(dev, lba, run == 1 ? n : (uint32_t)(run * (CHUNK_SIZE / ss)), b ? b : first->data);
    t0 = timer_uptime_ns() - t0;
    if (unlocked) kmutex_lock(&block_lock);
    fbuf_put(own);
    dev->writes++;
    wb.commands++;
    wb.chunks += run;
    if (err >= 0 && run >= 16 && t0) {               /* গতির চলমান গড় (dirty_limit) */
        uint64_t rate = (uint64_t)run * (CHUNK_SIZE / 1024) * 1000000000ULL / t0;
        if (rate > 0x3FFFFFFF) rate = 0x3FFFFFFF;
        dev->wb_rate = dev->wb_rate ? (uint32_t)(((uint64_t)dev->wb_rate * 7 + rate) / 8) : (uint32_t)rate;
    }
    /* ধাপ ২৭ক-২-এর পরে (২৭ক-৩): ব্যর্থ লেখা সাথে সাথে ফেলে দেওয়া নয় — পরে আবার (একা),
     * তিনবার ব্যর্থ হলে তবেই বাদ। প্রতিটা চেষ্টার ভেতরে USB নিজেও কারণ জেনে আবার চেষ্টা করে। */
    for (i = 0; i < run; i++) {
        e = cache_find(dev, chunk + i);              /* wb বলে সরেনি */
        if (!e) continue;
        e->wb = 0;
        dev->wb_n--;
        wb_total--;
        if (err >= 0) {
            e->fails = 0;
            continue;
        }
        /* ২৭ক-৪: লেখা-নিষেধ (-EROFS), ভুল অনুরোধ (-EINVAL) বা খুলে নেওয়া — আবার চেষ্টা বৃথা */
        if (err == -EROFS || err == -EINVAL || err == -ENODEV) e->fails = 2;
        if (++e->fails >= 3) {
            cache_drop(e);                           /* বারবার চেষ্টা করে আটকে না থাকা */
            lost++;
        } else {
            set_dirty_flag(e, 1);
            e->dirty_ms = timer_uptime_ms();         /* একটু পরে আবার */
        }
    }
    sched_wq_wake(&wb_wq);
    if (err < 0) {
        wb.errors++;
        wb.lost_chunks += lost;
        if (lost) {
            wb_errseq++;                             /* ধাপ ৪১জ: পরের fsync -EIO */
            dev->lost_seq++;                         /* ধাপ ৪১ঠ */
            kprintf("[block] /dev/%s: writing cached data failed 3 times (error %d), %u KiB lost\n", dev->name, err,
                    (unsigned)(lost * CHUNK_SIZE / 1024));
        } else {
            kprintf("[block] /dev/%s: writing cached data failed (error %d) - will try again\n", dev->name, err);
        }
        return err;
    }
    return 1;
}

/* ধাপ ৪১ঠ: একটা কমান্ড, দরকার হলে ওই ডিস্কে চলতি লেখা শেষ হওয়ার অপেক্ষায়; only = NULL: যেকোনো ডিস্ক। block_lock হাতে
 * (গভীরতা ১ হলে কাজের সময় ছাড়া)। 0 ফেরত মানে ওই ডিস্কে cutoff-এর আগের কিছু বাকি নেই, চলতি লেখাও নেই */
static int flush_step(struct block_device *only, uint64_t cutoff, int force)
{
    int unlocked = sched_can_sleep() && block_lock.depth == 1, r;
    if (!only) {
        if (!dirty_head) return 0;
        only = cache[dirty_head - 1].dev;
    }
    while (only->flushing) {
        uint64_t seen = wb_wq;
        if (!unlocked) return 0;
        cpu_mfence();
        if (!only->flushing) break;
        kmutex_unlock(&block_lock);
        sched_wq_wait(&wb_wq, seen, 100);
        kmutex_lock(&block_lock);
    }
    only->flushing = 1;
    r = flush_one_run(only, cutoff, force, unlocked);
    only->flushing = 0;
    sched_wq_wake(&wb_wq);
    return r;
}

/* cache_victim থেকে (block_lock ছাড়া যাবে না): সব ডিস্কের dirty এখনই, lock ধরেই। চলতি লেখার ডিস্ক বাদ */
static int flush_locked(void)
{
    size_t i;
    int r, err = 0;
    for (i = 0; i < dev_count; i++) {
        struct block_device *d = devices[i];
        if (d->parent || d->flushing || !d->ops) continue;
        while ((r = flush_one_run(d, UINT64_MAX, 0, 0)) != 0) {
            if (r < 0) err = r;
        }
    }
    return err;
}

/* bflush (NFLUSHERS-টা, একেকটা একেক ডিস্কে): কোনো ডিস্কে DIRTY_BG জমলে সাথে সাথে, নইলে সবচেয়ে পুরোনো dirty FLUSH_AGE_MS
 * পেরোলে লেখে — ডিস্কের কাজের সময় lock ছাড়া, তাই অন্যদের (পড়া, অন্য প্রোগ্রাম) অপেক্ষা নেই */
static int flusher_main(void *arg)
{
    for (;;) {
        struct block_device *dev = NULL;
        uint64_t now, seen = flush_wq, cutoff = UINT64_MAX;
        uint32_t i;
        cpu_mfence();
        kmutex_lock(&block_lock);
        if (!arg && low_free_pages) cache_reclaim();   /* ধাপ ৩৬ণ: RAM কম হলে cache ছোট করা */
        now = timer_uptime_ms();
        for (i = dirty_head; i; i = cache[i - 1].dnext) {
            struct cache_entry *e = &cache[i - 1];
            if (e->dev->fl_busy) continue;
            if (now - e->dirty_ms >= FLUSH_AGE_MS) cutoff = now;   /* পুরোনো: এ পর্যন্ত জমা সব */
            else if (e->dev->dirty_n < DIRTY_BG) continue;
            dev = e->dev;
            break;
        }
        if (dev) {
            dev->fl_busy = 1;
            wb.flushes++;
            for (;;) {
                int r = flush_step(dev, cutoff, 0);
                if (r == 0 || (cutoff == UINT64_MAX && dev->dirty_n < DIRTY_BG / 2)) break;
                kmutex_unlock_yield(&block_lock);
                kmutex_lock(&block_lock);
            }
            dev->fl_busy = 0;
        }
        kmutex_unlock(&block_lock);
        if (!dev || cutoff == UINT64_MAX) sched_wq_wait(&flush_wq, seen, dev ? 20 : 500);
    }
    return 0;
}

static void flushers_start(void)                 /* ধাপ ২৫খ: প্রথম লেখায়; ৪১ঠ: তিনটা */
{
    static const char *const names[NFLUSHERS] = { "bflush", "bflush2", "bflush3" };
    int i;
    for (i = 0; i < NFLUSHERS; i++) {
        struct thread *t = sched_create_kthread(names[i], flusher_main, (void *)(uintptr_t)i);
        if (!i) flusher = t;
        if (!t) break;
    }
}

/* ধাপ ৪১ঠ: dev-এর এখন পর্যন্ত জমা সব লেখা ডিস্কে (block_lock হাতে, গভীরতা ১) */
static int flush_disk(struct block_device *dev)
{
    uint64_t cutoff = timer_uptime_ms();
    int r, err = 0;
    while ((r = flush_step(dev, cutoff, 1)) != 0) {
        if (r < 0) err = r;
    }
    return err;
}

int block_read(struct block_device *dev, uint64_t lba, uint32_t count, void *buf)
{
    return block_read_bytes(dev, lba * dev->sector_size, buf, (size_t)count * dev->sector_size);
}

int block_write(struct block_device *dev, uint64_t lba, uint32_t count, const void *buf)
{
    return block_write_bytes(dev, lba * dev->sector_size, buf, (size_t)count * dev->sector_size);
}

/* ধাপ ৪১ঠ: block_lock নিজে নেয়; ডিস্কের নিজের cache খালি করা (কখনো ১০০+ ms) lock ছাড়া */
static int do_block_sync(struct block_device *dev)
{
    struct block_device *list[BLOCK_MAX_DEVICES];
    size_t i, n = 0;
    int err = 0;
    while (dev && dev->parent) {
        dev = dev->parent;                           /* partition → তার ডিস্ক */
    }
    kmutex_lock(&block_lock);
    for (i = 0; i < dev_count; i++) {
        if ((!dev || devices[i] == dev) && devices[i]->ops) list[n++] = devices[i];
    }
    for (i = 0; i < n; i++) {                        /* ধাপ ২৫খ: আগে cache-এর dirty অংশ */
        int e = flush_disk(list[i]);
        if (e < 0) err = e;
    }
    kmutex_unlock(&block_lock);
    for (i = 0; i < n; i++) {
        if (list[i]->ops->flush) {
            int e = list[i]->ops->flush(list[i]);
            if (e < 0) {
                err = e;
            }
        }
    }
    return err;
}

/* ---------- ধাপ ৬: ক্যাশ ও ড্রাইভার একসাথে একটাই থ্রেড ব্যবহার করে ---------- */
/* (block_lock ধাপ ২৫খ থেকে ফাইলের ওপরে — flusher-ও নেয়) */

int block_read_bytes(struct block_device *dev, uint64_t offset, void *buf, size_t len)
{
    int r;
    kmutex_lock(&block_lock);
    r = do_block_read_bytes(dev, offset, buf, len);
    if (r > 0) return 0;
    kmutex_unlock_yield(&block_lock);            /* ধাপ ২৫ক: অন্য প্রোগ্রামও ডিস্ক পায় */
    return r;
}

/* ধাপ ৪২ঝ: শুধু পুরোটাই cache-এ থাকলে পড়া (0); একটাও না থাকলে -EAGAIN — ডিস্কে যায় না, buf তখন আধা-ভরা হতে পারে */
int block_read_cached(struct block_device *dev, uint64_t offset, void *buf, size_t len)
{
    uint8_t *out = (uint8_t *)buf;
    int err = 0;
    kmutex_lock(&block_lock);
    if (to_disk(&dev, &offset, len, 0) < 0 || offset + len > dev->sector_count * dev->sector_size) err = -EINVAL;
    while (!err && len) {
        struct cache_entry *p[PIN_RUN];
        uint64_t c = offset / CHUNK_SIZE;
        size_t in = (size_t)(offset % CHUNK_SIZE), got = 0, n;
        uint32_t k = 0, i;
        if (dev->offline) { err = -ENODEV; break; }
        while (got < len && k < PIN_RUN && (p[k] = cache_lookup(dev, c + k)) != NULL) {
            got += CHUNK_SIZE - (k ? 0 : in);
            k++;
        }
        if (got < len && k < PIN_RUN) { err = -EAGAIN; break; }
        if (got > len) got = len;
        dev->cache_hits += k;
        if (dev->ra_next >= c && dev->ra_next < c + k) dev->ra_next = c + k;
        if (got < PIN_MIN || block_lock.depth != 1) {
            for (i = 0; i < k; i++, in = 0) {
                n = CHUNK_SIZE - in < got ? (size_t)(CHUNK_SIZE - in) : got;
                memcpy(out, p[i]->data + in, n);
                out += n; offset += n; len -= n; got -= n;
            }
            continue;
        }
        for (i = 0; i < k; i++) atomic_inc32(&p[i]->pin);
        kmutex_unlock(&block_lock);
        for (i = 0; i < k; i++, in = 0) {
            n = CHUNK_SIZE - in < got ? (size_t)(CHUNK_SIZE - in) : got;
            memcpy(out, p[i]->data + in, n);
            unpin(p[i]);
            out += n; offset += n; len -= n; got -= n;
        }
        if (!len) return 0;
        kmutex_lock(&block_lock);
    }
    kmutex_unlock_yield(&block_lock);
    return err;
}

int block_write_bytes(struct block_device *dev, uint64_t offset, const void *buf, size_t len)
{
    int r;
    kmutex_lock(&block_lock);
    if (!flusher && sched_can_sleep()) {
        flushers_start();
    }
    r = do_block_write_bytes(dev, offset, buf, len);
    kmutex_unlock_yield(&block_lock);            /* ধাপ ২৫ক: বারবার লেখার ফাঁকে অন্যরাও */
    return r;
}

/* ধাপ ২৪গ: বড় একটানা লেখা (mkfs-এর শূন্য ইত্যাদি) — cache এড়িয়ে সরাসরি ড্রাইভারে,
 * একবারে অনেক sector (USB-তে এক কমান্ডে ৬৪ KiB)। offset/len sector-এর গুণিতক হতে হবে।
 * এই অংশের cache entry বাতিল করা হয়। */
int block_write_direct(struct block_device *dev, uint64_t offset, const void *buf, size_t len)
{
    const uint8_t *in = (const uint8_t *)buf;
    uint32_t ss;
    size_t i;
    int err = 0;
    kmutex_lock(&block_lock);
    if (to_disk(&dev, &offset, len, 1) < 0 || offset + len > dev->sector_count * dev->sector_size) {
        err = -EINVAL;
    } else if (dev->read_only) {
        err = -EROFS;
    } else if (dev->offline) {
        err = -ENODEV;
    }
    ss = dev->sector_size;
    if (!err && (offset % ss || len % ss)) err = -EINVAL;
    while (!err && dev->flushing && sched_can_sleep() && block_lock.depth == 1) {   /* ধাপ ৪১ঠ: চলতি লেখা আগে শেষ */
        uint64_t seen = wb_wq;
        kmutex_unlock(&block_lock);
        sched_wq_wait(&wb_wq, seen, 10);
        kmutex_lock(&block_lock);
    }
    direct_seq++;                                /* চলতি fill-এর পড়া বাতিল */
    if (!err) {
        uint64_t c0 = offset / CHUNK_SIZE, c1 = (offset + len - 1) / CHUNK_SIZE, c;
        for (i = 0, c = c0; c1 - c0 < cache_n ? c <= c1 : i < cache_n; c++, i++) {
            /* ধাপ ৩৬ণ: অংশটা cache-এর চেয়ে ছোট হলে chunk ধরে hash-এ খোঁজা (বড় cache পুরো ঘোরা ধীর) */
            struct cache_entry *e = c1 - c0 < cache_n ? cache_find(dev, c) : &cache[i];
            if (e && e->valid && e->dev == dev && e->chunk >= c0 && e->chunk <= c1) {
                if (e->dirty) {                      /* ধাপ ২৫খ: আংশিক chunk-এর বাকিটা হারাবে না */
                    uint64_t lba;
                    uint32_t n = chunk_sectors(dev, e->chunk, &lba);
                    if (phys_write(dev, lba, n, e->data) < 0) err = -EIO;
                    dev->writes++;
                }
                cache_drop(e);
            }
        }
        while (len && !err) {
            size_t n = len > 256 * 1024 ? 256 * 1024 : len;
            err = phys_write(dev, offset / ss, (uint32_t)(n / ss), in);
            dev->writes++;
            in += n;
            offset += n;
            len -= n;
        }
    }
    kmutex_unlock_yield(&block_lock);            /* ধাপ ২৫ক */
    return err;
}

/* ধাপ ২৪চ: batch (২৪ঘ-এ লেখা জমিয়ে পরে একসাথে) আসল পিসিতে ডেস্কটপ আটকে দিত, তাই
 * ২৪গ-এর পরীক্ষিত write-through-এ ফেরা হয়েছিল। (আটকানোর আসল কারণ ছিল অন্যায্য kmutex
 * আর usbd-এর না-পাওয়া — ধাপ ২৫ক-এ ঠিক।) ধাপ ২৫খ: জমানো এখন সবসময় (write-back cache),
 * তাই begin কিছু করে না, end সেই ডিস্কের জমা লেখা সাথে সাথে ডিস্কে পাঠায়। */
void block_batch_begin(struct block_device *dev)
{
    (void)dev;
}

int block_batch_end(struct block_device *dev)
{
    int r;
    while (dev && dev->parent) dev = dev->parent;
    kmutex_lock(&block_lock);
    r = dev ? flush_disk(dev) : 0;
    kmutex_unlock_yield(&block_lock);
    return r;
}

/* ধাপ ২৫খ: kmon usbstat/disks-এর জন্য */
void block_wb_get_stats(struct block_wb_stats *out)
{
    kmutex_lock(&block_lock);
    *out = wb;
    out->dirty_kib = (dirty_count + wb_total) * CHUNK_SIZE / 1024;
    out->enabled = flusher != NULL;
    kmutex_unlock(&block_lock);
}

void block_wb_reset_stats(void)
{
    kmutex_lock(&block_lock);
    memset(&wb, 0, sizeof(wb));
    kmutex_unlock(&block_lock);
}

int block_is_read_only(struct block_device *dev)
{
    while (dev && dev->parent) dev = dev->parent;
    return dev ? dev->read_only : 0;
}

int block_sync(struct block_device *dev)
{
    return do_block_sync(dev);
}
