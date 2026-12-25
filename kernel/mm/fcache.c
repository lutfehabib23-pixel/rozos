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

#define FC_MAX_PAGES (64ULL * 1024 * 1024 / VMM_PAGE_SIZE)   /* একটা ফাইল সর্বোচ্চ 64 MiB */

struct fc_entry {
    struct mount *mnt;
    uint64_t ino, size, mtime, btime;
    uint64_t npages;                 /* ফাইলের পাতা */
    uint64_t *pages;                 /* ফিজিক্যাল ঠিকানা, 0 = এখনো পড়া হয়নি */
    struct fc_entry *next;
};

static struct fc_entry *entries;
static struct kmutex fc_lock = KMUTEX_INIT("fcache");
static volatile uint64_t st_maps, st_loaded, held_pages;

static int entry_unused(const struct fc_entry *e)
{
    uint64_t i;
    for (i = 0; i < e->npages; i++) {
        if (e->pages[i] && vmm_share_count(e->pages[i]) > 1) return 0;
    }
    return 1;
}

static void entry_free(struct fc_entry *e)
{
    uint64_t i;
    for (i = 0; i < e->npages; i++) {
        if (!e->pages[i]) continue;
        if (vmm_share_put(e->pages[i])) pmm_free_page(e->pages[i]);
        held_pages--;
    }
    kfree(e->pages);
    kfree(e);
}

static void sweep_locked(void)
{
    struct fc_entry **pp = &entries;
    while (*pp) {
        struct fc_entry *e = *pp;
        if (entry_unused(e)) {
            *pp = e->next;
            entry_free(e);
        } else {
            pp = &e->next;
        }
    }
}

void fcache_sweep(void)
{
    if (!entries || !kmutex_trylock(&fc_lock)) return;
    sweep_locked();
    kmutex_unlock(&fc_lock);
}

static struct fc_entry *find_or_add(const struct vnode *vn)
{
    struct fc_entry *e;
    for (e = entries; e; e = e->next) {
        if (e->mnt == vn->mount && e->ino == vn->inode && e->size == vn->size && e->mtime == vn->mtime &&
            e->btime == vn->btime) return e;
    }
    e = (struct fc_entry *)kzalloc(sizeof(*e));
    if (!e) return NULL;
    e->npages = (vn->size + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE;
    e->pages = (uint64_t *)kzalloc(e->npages * sizeof(uint64_t));
    if (!e->pages) { kfree(e); return NULL; }
    e->mnt = vn->mount;
    e->ino = vn->inode;
    e->size = vn->size;
    e->mtime = vn->mtime;
    e->btime = vn->btime;
    e->next = entries;
    entries = e;
    return e;
}

/* ফাইলের pi নম্বর পাতা (নেই তো পড়ে আনা); 0 = পড়া গেল না */
static uint64_t page_of(struct fc_entry *e, int fd, uint64_t pi)
{
    uint64_t phys, pos = pi * VMM_PAGE_SIZE, done = 0, want;
    if (e->pages[pi]) return e->pages[pi];
    phys = pmm_alloc_zeroed_page();
    if (!phys) return 0;
    want = e->size - pos < VMM_PAGE_SIZE ? e->size - pos : VMM_PAGE_SIZE;
    while (done < want) {
        int64_t n = vfs_pread_file(fd, (uint8_t *)pmm_phys_to_virt(phys) + done, (size_t)(want - done), pos + done);
        if (n <= 0) { pmm_free_page(phys); return 0; }
        done += (uint64_t)n;
    }
    e->pages[pi] = phys;
    held_pages++;
    st_loaded++;
    return phys;
}

int fcache_map(int fd, struct vmm_space *sp, uint64_t va, uint64_t off, uint64_t len, uint32_t flags)
{
    struct vnode *vn;
    struct fc_entry *e;
    uint64_t first = off / VMM_PAGE_SIZE, n = (len + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE, i;
    int err = 0;

    if (!vmm_cow_enabled() || (flags & (VMM_WRITE | VMM_SHARED | VMM_COWW)) || !len || (off & (VMM_PAGE_SIZE - 1)))
        return -EINVAL;
    if ((vfs_fd_flags(fd) & O_ACCMODE) == O_WRONLY) return -EACCES;
    vn = vfs_fd_vnode(fd);
    if (!vn) return -EBADF;
    /* সাধারণ ফাইল, mount-এ, ফাইলের ভেতরেই পুরো ম্যাপ (শেষের পরে শূন্য-পাতা এই পথে নয়) */
    if (vn->type != VNODE_FILE || !vn->mount || !vn->size || off >= vn->size ||
        first + n > (vn->size + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE || first + n > FC_MAX_PAGES) {
        vnode_unref(vn);
        return -EINVAL;
    }
    if (vn->fmap) {                              /* ধাপ ৪০জ: MAP_SHARED ম্যাপে লেখা ফাইলে না গিয়ে থাকতে পারে — ক্যাশ নয়, পড়া */
        vnode_unref(vn);
        return -EINVAL;
    }
    vfs_lock_hold();                             /* ক্রম: vfs_lock → fc_lock (লেখা vfs_lock ধরে মোছে) */
    kmutex_lock(&fc_lock);
    sweep_locked();
    e = find_or_add(vn);
    if (!e) err = -ENOMEM;
    for (i = 0; !err && i < n; i++) {
        if (!page_of(e, fd, first + i)) err = -EIO;
    }
    for (i = 0; !err && i < n; i++) {
        uint64_t phys = e->pages[first + i], vaddr = va + i * VMM_PAGE_SIZE;
        if (vmm_share_get(phys)) {
            if (!vmm_map_page(sp, vaddr, phys, flags | VMM_COW)) {
                if (vmm_share_put(phys)) pmm_free_page(phys);   /* হবে না — ক্যাশ ধরে আছে */
                err = -ENOMEM;
            }
        } else {                                     /* গণনা ভরা (২৫৩ প্রসেস) — এই পাতা নিজস্ব কপি */
            uint64_t np = pmm_alloc_page();
            if (!np) err = -ENOMEM;
            else {
                memcpy(pmm_phys_to_virt(np), pmm_phys_to_virt(phys), VMM_PAGE_SIZE);
                if (!vmm_map_page(sp, vaddr, np, flags)) { pmm_free_page(np); err = -ENOMEM; }
            }
        }
        if (err) {                                   /* এ পর্যন্ত যা বসেছিল ফেরত (COW গণনা নিজেই কমে) */
            uint64_t j;
            for (j = 0; j < i; j++) {
                uint64_t ph = vmm_unmap_page(sp, va + j * VMM_PAGE_SIZE);
                if (ph) pmm_free_page(ph);
            }
        }
    }
    if (!err) st_maps += n;
    if (err && e && entry_unused(e)) sweep_locked();
    kmutex_unlock(&fc_lock);
    vfs_lock_drop();
    vnode_unref(vn);
    return err;
}

/* ফাইলটা বদলাচ্ছে (লেখা/মাপ বদল, vfs_lock ধরা): তার পাতা ক্যাশ থেকে সরানো — যারা চালাচ্ছে তাদের ম্যাপে
 * পুরোনো পাতা থাকে (আগে পড়ে নেওয়া কপির মতোই), শেষজন ছাড়লে মুক্ত; নতুন ম্যাপ নতুন লেখা পায় */
void fcache_invalidate(const struct vnode *vn)
{
    struct fc_entry **pp;
    if (!entries) return;
    kmutex_lock(&fc_lock);
    pp = &entries;
    while (*pp) {
        struct fc_entry *e = *pp;
        if (e->mnt == vn->mount && e->ino == vn->inode) {
            *pp = e->next;
            entry_free(e);
        } else {
            pp = &e->next;
        }
    }
    kmutex_unlock(&fc_lock);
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
