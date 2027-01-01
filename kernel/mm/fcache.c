/* rozOS — ধাপ ৩৮প: ফাইলের শুধু-পড়ার পাতা ভাগ করা (file page cache, rozos/fcache.h)
 *
 * আগে প্রতিটা প্রোগ্রাম libc.so, rozui.so … নিজের RAM-এ আলাদা করে পড়ে নিত — ১০টা অ্যাপ = ১০টা কপি।
 * এখন একই ফাইলের (একই mount, inode, মাপ, সময়) শুধু-পড়ার অংশের পাতা একবারই RAM-এ আসে, সব প্রসেস
 * সেই একই ফ্রেম শুধু-পড়া (COW) হিসেবে ম্যাপ করে:
 *   - কে পায়: mmap(MAP_PRIVATE, PROT_WRITE ছাড়া) ফাইলের (ld-rozos.so লাইব্রেরির কোড এভাবে বসায়),
 *     আর exec-এ প্রোগ্রাম ও ld-rozos.so-র শুধু-পড়ার সেগমেন্ট (elf.c)
 *   - গণনা: vmm-এর COW গণনা (fork-এর মতো) — ক্যাশ নিজে একজন ভাগীদার। কেউ পরে mprotect দিয়ে লেখা চালু
 *     করে লিখলে (TEXTREL) বা debugger breakpoint বসালে সেই প্রসেস নিজের কপি পায় — অন্যরা বা ফাইল বদলায় না
 *   - মুক্তি: কোনো প্রসেস আর না দেখলে (গণনা ১) পরের sweep-এ (munmap, exit, exec, নতুন ম্যাপে)
 *   - ফাইল বদলালে (মাপ/সময় আলাদা) নতুন এন্ট্রি; পুরোনোটা যারা চালাচ্ছে তাদের কাছে থাকে
 *   - ধাপ ৪০থ: সীমা ৬৪ থেকে ৫১২ MiB (browser ১৩০ MB); 256 KiB টুকরোয় পড়া হয়, আর প্রতি 4 MiB-এ দুটো lock-ই
 *     ছাড়া হয় — বড় প্রোগ্রাম খোলার সময় অন্যদের ফাইল পড়া আটকে থাকে না
 *   - ধাপ ৪০ন (demand paging): 256 KiB-এর বড় ম্যাপে ম্যাপের সময় কিছুই পড়া হয় না; PTE-তে চিহ্ন বসে (vmm.h),
 *     প্রথম ছোঁয়ায় সেই 1 MiB ঘর ডিস্ক থেকে আসে। এন্ট্রি তাই ফাইলের vnode ধরে রাখে (umount তখন EBUSY)
 *   - lock (ধাপ ৪১স): পাতা পড়া আর বসানো ফাইলের mount-এর lock ধরে (vfs_vn_hold); তালিকা, by_id আর মোছা fc_lock-এ — সেটা ধরে
 *     ডিস্কের অপেক্ষা নেই, তাই ধীর পেনড্রাইভের প্রোগ্রাম খোলা অন্যদের থামায় না। পড়ার সময় e->lazy-তে একটা ref, যাতে sweep না
 *     মোছে। ক্রম: mount-এর lock → fc_lock। vnode-এর ref fc_lock ধরে ছাড়া হয় না (sweep অন্য mount-এর ফাইলও পেতে পারে)
 *   - ধাপ ৪৩ক: না-আসা পাতার জন্য ডিস্কের অপেক্ষা mount-এর lock ছাড়া (vfs_vn_prefetch), তারপর lock ধরে শুধু RAM থেকে কপি।
 *     আগে বড় প্রোগ্রাম (browser) খোলার সময় একই ডিস্কের সব ফাইলের পড়া 1 MiB করে আটকে থাকত (গান থেমে যেত)। একই ঘর
 *     দুজন একসাথে চাইলে যেন ডিস্ক থেকে দুবার না আসে: fill_locks। ক্রম: fill_locks → mount-এর lock → fc_lock
 * COW বন্ধ থাকলে (`nocow`) কিছুই ভাগ হয় না — আগের মতো পড়ে নেওয়া। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/fcache.h>
#include <rozos/vfs.h>
#include <rozos/vmm.h>
#include <rozos/pmm.h>
#include <rozos/heap.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/sched.h>
#include <rozos/spinlock.h>

#define FC_MAX_PAGES (512ULL * 1024 * 1024 / VMM_PAGE_SIZE)  /* একটা ফাইল সর্বোচ্চ 512 MiB (ধাপ ৪০থ: আগে 64) */
#define FC_CHUNK     64ULL                                    /* একবারে পড়া: 64 পাতা = 256 KiB */
#define FC_BATCH     1024ULL                                  /* একটানা lock ধরে রাখা: 1024 পাতা = 4 MiB */
#define FC_EAGER     64ULL                                    /* ধাপ ৪০ন: এত পাতার (256 KiB) ছোট ম্যাপ সাথে সাথে */
#define FC_AHEAD     256ULL                                   /* ধাপ ৪০ন: ফল্টে পড়া হয় এই মাপের ঘর (1 MiB): হার্ড ডিস্কে
                                                               * মাথা সরানোর সময় আর 1 MiB পড়ার সময় কাছাকাছি */
#define FC_IDS       2048                                     /* একসাথে এত ফাইল (চিহ্নে ১৬ বিট জায়গা) */

struct fc_entry {
    struct mount *mnt;
    struct vnode *vn;                /* ধাপ ৪০ন: ref ধরা — পরে পড়তে হবে; ফাইল মুছলেও লেখা ডিস্কে থাকে */
    uint64_t ino, size, mtime, btime;
    uint64_t npages;                 /* ফাইলের পাতা */
    uint64_t *pages;                 /* ফিজিক্যাল ঠিকানা, 0 = এখনো পড়া হয়নি (একবার বসলে বদলায় না) */
    volatile uint64_t lazy;          /* ধাপ ৪০ন: এত PTE-তে চিহ্ন আছে (আর এই মুহূর্তের পাঠক) — 0 না হলে মোছা যাবে না */
    unsigned id;
    int detached;                    /* ফাইল বদলেছে: তালিকায় নেই, পাতাগুলো বদলের আগের (সব পড়ে নেওয়া) */
    struct fc_entry *next;
};

static struct fc_entry *entries, *detached;
static struct fc_entry *by_id[FC_IDS];          /* 0 ব্যবহার হয় না (চিহ্নে 0 = শূন্য পেজ) */
static struct kmutex fc_lock = KMUTEX_INIT("fcache");
static volatile uint64_t st_maps, st_loaded, held_pages;
#define FILL_LOCKS 16
static struct kmutex fill_locks[FILL_LOCKS] = { [0 ... FILL_LOCKS - 1] = KMUTEX_INIT("fcache-fill") };

static int entry_unused(const struct fc_entry *e)
{
    uint64_t i;
    if (e->lazy) return 0;
    if (e->detached) return 1;                   /* নতুন কেউ আর আসবে না; যাদের ম্যাপে পাতা আছে, গণনা তাদের */
    for (i = 0; i < e->npages; i++) {
        if (e->pages[i] && vmm_share_count(e->pages[i]) > 1) return 0;
    }
    return 1;
}

/* পাতা ফেরত, এন্ট্রি মুছে; vnode-এর ref ডাকা জায়গা ছাড়ে (তার mount-এর lock লাগে, fc_lock-এর ভেতরে নেওয়া যায় না) */
static struct vnode *entry_free(struct fc_entry *e)
{
    struct vnode *vn = e->vn;
    uint64_t i;
    for (i = 0; i < e->npages; i++) {
        if (!e->pages[i]) continue;
        if (vmm_share_put(e->pages[i])) pmm_free_page(e->pages[i]);
        (void)atomic_fetch_add64(&held_pages, (uint64_t)-1);
    }
    by_id[e->id] = NULL;
    kfree(e->pages);
    kfree(e);
    return vn;
}

/* fc_lock ধরা। একটা অব্যবহৃত এন্ট্রি মোছে; ফেরত তার vnode (NULL = আর নেই) */
static struct vnode *sweep_one(void)
{
    struct fc_entry **pp;
    int k;
    for (k = 0; k < 2; k++) {
        for (pp = k ? &detached : &entries; *pp; pp = &(*pp)->next) {
            struct fc_entry *e = *pp;
            if (entry_unused(e)) {
                *pp = e->next;
                return entry_free(e);
            }
        }
    }
    return NULL;
}

/* কোনো mount-এর lock না ধরে ডাকা */
void fcache_sweep(void)
{
    while (entries || detached) {
        struct vnode *vn;
        if (sched_can_sleep()) kmutex_lock(&fc_lock);
        else if (!kmutex_trylock(&fc_lock)) return;
        vn = sweep_one();
        kmutex_unlock(&fc_lock);
        if (!vn) return;
        vnode_unref(vn);                         /* মোছা ফাইলের শেষ ref হলে ব্লক ফেরত যায় (নিজের mount-এর lock-এ) */
    }
}

static struct fc_entry *find_or_add(struct vnode *vn)
{
    static unsigned last_id;
    struct fc_entry *e;
    unsigned i;
    for (e = entries; e; e = e->next) {
        if (e->mnt == vn->mount && e->ino == vn->inode && e->size == vn->size && e->mtime == vn->mtime &&
            e->btime == vn->btime) return e;
    }
    for (i = 0; i < FC_IDS; i++) {
        last_id = last_id + 1 < FC_IDS ? last_id + 1 : 1;
        if (!by_id[last_id]) break;
    }
    if (i == FC_IDS) return NULL;
    e = (struct fc_entry *)kzalloc(sizeof(*e));
    if (!e) return NULL;
    e->npages = (vn->size + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE;
    e->pages = (uint64_t *)kzalloc(e->npages * sizeof(uint64_t));
    if (!e->pages) { kfree(e); return NULL; }
    e->mnt = vn->mount;
    e->vn = vn;
    vnode_ref(vn);
    e->ino = vn->inode;
    e->size = vn->size;
    e->mtime = vn->mtime;
    e->btime = vn->btime;
    e->id = last_id;
    by_id[last_id] = e;
    e->next = entries;
    entries = e;
    return e;
}

/* first থেকে n পাতার যেগুলো নেই পড়ে আনা (mount-এর lock ধরা, আর e->lazy-তে ref)। buf = FC_CHUNK পাতার জায়গা, NULL হলে এক পাতা করে */
static int load_pages(struct fc_entry *e, uint64_t first, uint64_t n, uint8_t *buf)
{
    uint64_t i = first, end = first + n;
    while (i < end) {
        uint64_t run = 1, pos = i * VMM_PAGE_SIZE, want, done = 0, k, phys = 0;
        uint8_t *dst = buf;
        if (e->pages[i]) { i++; continue; }
        if (e->detached) return -EIO;            /* ফাইলে এখন অন্য লেখা */
        while (buf && run < FC_CHUNK && i + run < end && !e->pages[i + run]) run++;
        if (!buf) {
            phys = pmm_alloc_page();
            if (!phys) return -ENOMEM;
            dst = (uint8_t *)pmm_phys_to_virt(phys);
        }
        want = e->size - pos < run * VMM_PAGE_SIZE ? e->size - pos : run * VMM_PAGE_SIZE;
        while (done < want) {
            int64_t r = vfs_vnode_read(e->vn, pos + done, dst + done, (size_t)(want - done));
            if (r <= 0) {
                if (phys) pmm_free_page(phys);
                return -EIO;
            }
            done += (uint64_t)r;
        }
        memset(dst + want, 0, (size_t)(run * VMM_PAGE_SIZE - want));   /* শেষ পাতার বাকিটা শূন্য */
        for (k = 0; k < run; k++) {
            if (buf) {
                phys = pmm_alloc_page();
                if (!phys) return -ENOMEM;
                memcpy(pmm_phys_to_virt(phys), buf + k * VMM_PAGE_SIZE, VMM_PAGE_SIZE);
            }
            compiler_barrier();                  /* ধাপ ৪০ন: fcache_page lock ছাড়া দেখে — আগে লেখা, পরে ঠিকানা */
            e->pages[i + k] = phys;
            atomic_inc64(&held_pages);
            atomic_inc64(&st_loaded);
        }
        i += run;
    }
    return 0;
}

/* ---------- ধাপ ৪০ন: demand paging ---------- */

void fcache_lazy_add(unsigned id, int64_t delta)
{
    (void)atomic_fetch_add64(&by_id[id]->lazy, (uint64_t)delta);
}

uint64_t fcache_page(unsigned id, uint64_t idx)
{
    struct fc_entry *e = by_id[id];              /* চিহ্ন আছে, তাই এন্ট্রিও আছে */
    return idx < e->npages ? *(volatile uint64_t *)&e->pages[idx] : 0;
}

int fcache_fill(unsigned id, uint64_t idx)
{
    struct fc_entry *e = by_id[id];              /* ডাকা জায়গার ref (e->lazy) আছে — মোছা যাবে না */
    struct kmutex *fl = &fill_locks[(id * 7 + idx / FC_AHEAD) % FILL_LOCKS], *l;
    int err = -EIO;
    kmutex_lock(fl);
    l = vfs_vn_hold(e->vn);
    if (idx < e->npages) {
        uint64_t first = idx & ~(FC_AHEAD - 1), n = e->npages - first < FC_AHEAD ? e->npages - first : FC_AHEAD;
        uint8_t *buf;
        err = 0;
        if (!e->pages[idx]) {
            if (!e->detached) vfs_vn_prefetch(e->vn, first * VMM_PAGE_SIZE, n * VMM_PAGE_SIZE, l);   /* ধাপ ৪৩ক; মাঝে e->detached হতে পারে — load_pages দেখে */
            buf = (uint8_t *)kmalloc(FC_CHUNK * VMM_PAGE_SIZE);
            err = load_pages(e, first, n, buf);
            kfree(buf);
        }
        if (e->pages[idx]) err = 0;              /* আশপাশেরটা না এলেও চলে */
        else if (err) {                          /* আশপাশ বাদ দিয়ে শুধু এটা (মেমোরি কম, বা পাশে নষ্ট সেক্টর) */
            struct vnode *vn = e->vn;
            vfs_hold_drop(l);
            fcache_sweep();                      /* ধাপ ৪১স: অন্য mount-এর ফাইলও ছাড়ে, তাই lock ছেড়ে */
            l = vfs_vn_hold(vn);
            err = load_pages(e, idx, 1, NULL);
        }
    }
    (void)atomic_fetch_add64(&e->lazy, (uint64_t)-1);   /* এর পরে e ছোঁয়া নয় */
    vfs_hold_drop(l);
    kmutex_unlock(fl);
    return err;
}

int fcache_map(int fd, struct vmm_space *sp, uint64_t va, uint64_t off, uint64_t len, uint32_t flags)
{
    struct vnode *vn;
    struct fc_entry *e;
    struct kmutex *l;
    uint64_t first = off / VMM_PAGE_SIZE, n = (len + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE, i;
    int err = 0;

    if (!vmm_cow_enabled() || (flags & (VMM_SHARED | VMM_COWW)) || !len || (off & (VMM_PAGE_SIZE - 1)))
        return -EINVAL;
    if ((vfs_fd_flags(fd) & O_ACCMODE) == O_WRONLY) return -EACCES;
    vn = vfs_fd_vnode(fd);
    if (!vn) return -EBADF;
    /* সাধারণ ফাইল, mount-এ, ফাইলের ভেতরেই পুরো ম্যাপ (শেষের পরে শূন্য-পাতা এই পথে নয়) */
    if (vn->type != VNODE_FILE || !vn->mount || !vn->ops->read || !vn->size || off >= vn->size ||
        first + n > (vn->size + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE || first + n > FC_MAX_PAGES) {
        vnode_unref(vn);
        return -EINVAL;
    }
    if (vn->fmap) {                              /* ধাপ ৪০জ: MAP_SHARED ম্যাপে লেখা ফাইলে না গিয়ে থাকতে পারে — ক্যাশ নয়, পড়া */
        vnode_unref(vn);
        return -EINVAL;
    }
    fcache_sweep();
    l = vfs_vn_hold(vn);                         /* ক্রম: mount-এর lock → fc_lock (লেখা mount-এর lock ধরে মোছে) */
    kmutex_lock(&fc_lock);
    e = find_or_add(vn);
    if (e) (void)atomic_fetch_add64(&e->lazy, 1);    /* কাজ শেষ হওয়া পর্যন্ত যেন না মোছে */
    kmutex_unlock(&fc_lock);
    if (!e) err = -ENOMEM;
    else if (first + n > e->npages) err = -EINVAL;   /* ওপরের পরীক্ষার পরে ফাইল ছোট হয়েছে */
    if (!err && vmm_lazy_enabled() && n > FC_EAGER) {
        /* ধাপ ৪০ন: কিছুই পড়া নয়, শুধু চিহ্ন; পাতা আসে প্রথম ছোঁয়ায় (fcache_fill) */
        if (!vmm_lazy_set(sp, va, n, flags, e->id, first)) {
            vmm_unmap_range(sp, va, va + n * VMM_PAGE_SIZE);
            err = -ENOMEM;
        }
    } else if (!err) {
        uint8_t *buf = n > 1 ? (uint8_t *)kmalloc(FC_CHUNK * VMM_PAGE_SIZE) : NULL;
        for (i = 0; !err && i < n; i += FC_BATCH) {
            if (i) {                                 /* ধাপ ৪০থ: দুই ভাগের মাঝে অন্যদের সুযোগ */
                vfs_hold_drop(l);
                sched_yield();
                l = vfs_vn_hold(vn);
            }
            err = load_pages(e, first + i, n - i < FC_BATCH ? n - i : FC_BATCH, buf);
        }
        kfree(buf);
        for (i = 0; !err && i < n; i++) {
            uint64_t phys = e->pages[first + i], vaddr = va + i * VMM_PAGE_SIZE;
            if (vmm_share_get(phys)) {
                if (!vmm_map_page(sp, vaddr, phys, flags | VMM_COW)) {
                    if (vmm_share_put(phys)) pmm_free_page(phys);   /* হবে না — ক্যাশ ধরে আছে */
                    err = -ENOMEM;
                }
            } else {                                 /* গণনা ভরা (২৫৩ প্রসেস) — এই পাতা নিজস্ব কপি */
                uint64_t np = pmm_alloc_page();
                if (!np) err = -ENOMEM;
                else {
                    memcpy(pmm_phys_to_virt(np), pmm_phys_to_virt(phys), VMM_PAGE_SIZE);
                    if (!vmm_map_page(sp, vaddr, np, flags)) { pmm_free_page(np); err = -ENOMEM; }
                }
            }
            if (err) vmm_unmap_range(sp, va, vaddr);  /* এ পর্যন্ত যা বসেছিল ফেরত (COW গণনা নিজেই কমে) */
        }
    }
    if (e) (void)atomic_fetch_add64(&e->lazy, (uint64_t)-1);
    vfs_hold_drop(l);
    vnode_unref(vn);
    if (!err) (void)atomic_fetch_add64(&st_maps, n);
    else fcache_sweep();
    return err;
}

/* ফাইলটা বদলাচ্ছে (লেখা/মাপ বদল, তার mount-এর lock ধরা): তার পাতা ক্যাশ থেকে সরানো — যারা চালাচ্ছে তাদের ম্যাপে
 * পুরোনো পাতা থাকে (আগে পড়ে নেওয়া কপির মতোই), শেষজন ছাড়লে মুক্ত; নতুন ম্যাপ নতুন লেখা পায়।
 * ধাপ ৪০ন: কারো ম্যাপে না-আসা পাতা থাকলে বদলের আগেই বাকিটা পড়ে নেওয়া — অর্ধেক পুরোনো অর্ধেক নতুন কোড নয়।
 * পড়া না গেলে সেই পাতা ছুঁলে SIGBUS। */
void fcache_invalidate(const struct vnode *vn)
{
    if (!entries) return;
    for (;;) {
        struct fc_entry **pp, *e;
        struct vnode *old = NULL;
        uint8_t *buf;
        kmutex_lock(&fc_lock);
        for (pp = &entries; (e = *pp) != NULL; pp = &e->next)
            if (e->mnt == vn->mount && e->ino == vn->inode) break;
        if (e) {
            *pp = e->next;
            if (e->lazy) {
                (void)atomic_fetch_add64(&e->lazy, 1);
                e->next = detached;
                detached = e;
            } else {
                old = entry_free(e);
                e = NULL;
            }
        }
        kmutex_unlock(&fc_lock);
        if (old) { vnode_unref(old); continue; }     /* শেষ ref নয়: ডাকা জায়গারও আছে */
        if (!e) return;
        /* ধাপ ৪১স: বাকিটা পড়া fc_lock ছাড়া (mount-এর lock ধরা, তাই ফাইল এখনো আগেরটাই) */
        buf = (uint8_t *)kmalloc(FC_CHUNK * VMM_PAGE_SIZE);
        (void)load_pages(e, 0, e->npages, buf);
        kfree(buf);
        e->detached = 1;
        compiler_barrier();
        (void)atomic_fetch_add64(&e->lazy, (uint64_t)-1);
    }
}

uint64_t fcache_bytes(void)
{
    return held_pages * VMM_PAGE_SIZE;
}

void fcache_stats(uint64_t out[4])
{
    struct fc_entry *e;
    uint64_t files = 0;
    for (e = entries; e; e = e->next) files++;
    out[0] = files;
    out[1] = held_pages;
    out[2] = st_maps;
    out[3] = st_loaded;
}
