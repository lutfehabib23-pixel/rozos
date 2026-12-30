/* rozOS — shared memory (ধাপ ১৩, rozos/shm.h দেখুন)
 *
 * একটা shm বস্তু = নাম (বা নামহীন), মাপ, আর তার ফিজিক্যাল পেজগুলোর তালিকা। দুটো প্রসেস
 * একই বস্তু mmap(MAP_SHARED) করলে দুজনের ঠিকানা-স্থানে একই ফ্রেম বসে (VMM_SHARED) —
 * একজন লিখলে অন্যজন সাথে সাথে দেখে। ধাপ ১৪-এর window server-এর উইন্ডো-বাফার এর ওপর।
 *
 * কে কতদিন বাঁচে (POSIX-এর মতো):
 *   - নাম থাকে shm_unlink পর্যন্ত (প্রসেস শেষ হলেও বস্তু থাকে — অন্যরা পরে খুলতে পারে)
 *   - পেজ মুক্ত হয় শুধু যখন: নাম মোছা হয়েছে, কোনো fd খোলা নেই, কোথাও ম্যাপ নেই
 *   - ম্যাপের হিসাব পেজ-ধরে: vmm-এর shared hook প্রতিটা ম্যাপ/আনম্যাপে ±1 দেয়
 * MAP_SHARED|MAP_ANONYMOUS: নামহীন বস্তু (fork-এর পর মা-সন্তান ভাগ করে)।
 * fd দিয়ে read/write/lseek/fstat/ftruncate-ও চলে (সাধারণ ফাইলের মতো)।
 *
 * ধাপ ৪০জ — memfd_create: নামহীন বস্তু যার শুধু fd আছে (SCM_RIGHTS দিয়ে পাঠানো যায়)। write মাপ বাড়ায়;
 * সিল (fcntl F_ADD_SEALS) মানা হয়।
 *
 * ধাপ ৪০জ — সাধারণ ফাইলের MAP_SHARED: একটা ফাইলের (vnode) একটাই বস্তু, vn->fmap-এ; তার পাতা ফাইল থেকে পড়ে
 * আনা (mmap-এর সময়েই — demand paging নেই), সব প্রসেস সেই একই ফ্রেম দেখে।
 *   - ম্যাপ থাকা পর্যন্ত এই পাতাগুলোই আসল: read() পড়ার পরে এদের বাইট বসায়, write() ডিস্কের সাথে এদেরও বদলায়
 *     (vfs.c vop_*) — তাই read/write আর ম্যাপ সবসময় মেলে
 *   - ফাইলে ফেরত যায়: msync, fsync, sync, বন্ধ/রিস্টার্ট, আর শেষ ম্যাপ সরলে (munmap/exec/exit — kill হলেও)।
 *     মাঝখানে নিজে থেকে নয়: তার আগে বিদ্যুৎ গেলে ম্যাপে লেখা হারায়
 *   - কোন পাতা বদলেছে: ফাইলে যা আছে তার সাথে মিলিয়ে দেখা — না বদলালে কিছু লেখা হয় না, mtime-ও একই
 *   - ফাইলের শেষের পরের অংশ শূন্য দেখায় (Linux-এর মতো SIGBUS নয়), আর ফাইলে যায় না — ftruncate/write দিয়ে
 *     ফাইল বড় হলে তবে
 * lock: ফাইলের বস্তু বানানো/মোছা, পাতা আনা আর ফাইলে লেখা সেই ফাইলের mount-এর lock ধরে (ধাপ ৪১স; আগে vfs_lock, নিজের shm
 * বস্তু এখনো তাতেই); তালিকা আর maps আগের মতো BKL-এ — lock-এর অপেক্ষায় BKL ছাড়া পড়ে, তাই পরে আবার দেখা। hook-এর কথা: hook ঘুমাতে
 * পারে না, তাই শেষ ম্যাপ গেলে শুধু file_pending তোলে — কাজটা shm_file_sweep() করে। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/shm.h>
#include <rozos/proc.h>                          /* ধাপ ৪২ঢ */
#include <rozos/vfs.h>
#include <rozos/vmm.h>
#include <rozos/pmm.h>
#include <rozos/heap.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/sched.h>
#include <rozos/fcache.h>
#include <arch/x86_64/cpu.h>

struct shm_obj {
    struct vnode vn;                 /* fd-এর জন্য (nlink = 0 — refcount 0 হলে release) */
    char name[SHM_NAME_MAX + 1];
    int named;                       /* নামের তালিকায় আছে (unlink হয়নি) */
    int vn_open;                     /* vnode-এর ref আছে (কোনো fd খোলা) */
    uint64_t *pages;                 /* ফিজিক্যাল ঠিকানা, npages টা */
    size_t npages, cap;
    uint64_t maps;                   /* মোট কয়টা পেজ-ম্যাপিং আছে (সব প্রসেস মিলিয়ে) */
    uint64_t min_phys, max_phys;     /* দ্রুত খোঁজার জন্য */
    struct shm_obj *next;
    size_t hint;                     /* ধাপ ৪০জ: শেষ পাওয়া পাতার পরেরটা — পরপর আনম্যাপে পুরো তালিকা খোঁজা নয় */
    int memfd;                       /* ধাপ ৪০জ: memfd_create — write মাপ বাড়ায়, সিল চলে */
    int seals;
    int wr;                          /* ধাপ ৪০জ: লেখা-যোগ্য (বা mprotect-এ হতে পারে এমন) ম্যাপ আছে/ছিল */
    struct vnode *file;              /* ধাপ ৪০জ: সাধারণ ফাইলের বস্তু (ref ধরা); pages[i] = 0 = এখনো আনা হয়নি */
};

static struct shm_obj *objects;
static uint64_t next_ino = 1;
static volatile int file_objs;       /* ধাপ ৪০জ: কয়টা ফাইল-বস্তু আছে */
static volatile int file_pending;    /* কোনোটার শেষ ম্যাপ গেছে — sweep দরকার */
static const struct vnode_ops shm_ops;

static void update_range(struct shm_obj *o)
{
    size_t i;
    o->min_phys = ~0ULL;
    o->max_phys = 0;
    for (i = 0; i < o->npages; i++) {
        if (!o->pages[i]) continue;                    /* ধাপ ৪০জ: ফাইলের না-আনা পাতা */
        if (o->pages[i] < o->min_phys) o->min_phys = o->pages[i];
        if (o->pages[i] > o->max_phys) o->max_phys = o->pages[i];
    }
}

static struct shm_obj *found_last;   /* ধাপ ৪১গ: find_page শেষবার যেটায় পেয়েছে */

static void obj_free(struct shm_obj *o)
{
    struct shm_obj **pp;
    size_t i;
    if (found_last == o) found_last = NULL;
    for (pp = &objects; *pp; pp = &(*pp)->next) {
        if (*pp == o) {
            *pp = o->next;
            break;
        }
    }
    for (i = 0; i < o->npages; i++) if (o->pages[i]) pmm_free_page(o->pages[i]);
    kfree(o->pages);
    kfree(o);
}

static void maybe_free(struct shm_obj *o)
{
    if (o->file) {                   /* ধাপ ৪০জ: আগে ফাইলে লেখা দরকার, এখানে ঘুমানো যায় না */
        if (o->maps == 0) file_pending = 1;
        return;
    }
    if (!o->named && !o->vn_open && o->maps == 0) obj_free(o);
}

/* মাপ বদলানো: বাড়ালে নতুন শূন্য পেজ, কমালে শেষের পেজ মুক্ত। ধাপ ৪০জ: ম্যাপ থাকলেও কমানো যায় (আগে -EBUSY) —
 * পেজ তখন থাকে, শুধু শূন্য হয়; আর কমানোর পরে শেষ পেজের বাকিটাও শূন্য (আবার বাড়ালে পুরোনো বাইট নয়) */
static int obj_resize(struct shm_obj *o, uint64_t size)
{
    size_t want = (size_t)((size + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE);
    if (size > SHM_MAX_SIZE) return -EFBIG;
    if (size < o->vn.size) {
        size_t i = (size_t)(size / VMM_PAGE_SIZE), po = (size_t)(size % VMM_PAGE_SIZE);
        for (; i < o->npages; i++, po = 0) {
            memset((uint8_t *)pmm_phys_to_virt(o->pages[i]) + po, 0, VMM_PAGE_SIZE - po);
        }
    }
    if (want < o->npages && !o->maps) {
        while (o->npages > want) pmm_free_page(o->pages[--o->npages]);
    }
    if (want > o->cap) {
        uint64_t *np = (uint64_t *)kmalloc(want * sizeof(uint64_t));
        if (!np) return -ENOMEM;
        if (o->npages) memcpy(np, o->pages, o->npages * sizeof(uint64_t));
        kfree(o->pages);
        o->pages = np;
        o->cap = want;
    }
    while (o->npages < want) {
        uint64_t ph = pmm_alloc_zeroed_page();
        if (!ph) {
            update_range(o);
            o->vn.size = (uint64_t)o->npages * VMM_PAGE_SIZE;
            return -ENOMEM;
        }
        o->pages[o->npages++] = ph;
    }
    o->vn.size = size;
    update_range(o);
    return 0;
}

static struct shm_obj *obj_new(const char *name)
{
    struct shm_obj *o = (struct shm_obj *)kzalloc(sizeof(*o));
    if (!o) return NULL;
    if (name) {
        strncpy(o->name, name, SHM_NAME_MAX);
        o->named = 1;
    }
    o->vn.type = VNODE_FILE;
    o->vn.mode = 0600;
    vfs_new_owner(&o->vn);                       /* ধাপ ৪২ঢ: নামওয়ালা বস্তু শুধু মালিক আর root খোলে/মোছে */
    o->vn.inode = 0x60000000ULL + next_ino++;
    o->vn.refcount = 1;
    o->vn.nlink = 0;
    o->vn.ops = &shm_ops;
    o->vn.fs_data = o;
    o->vn_open = 1;
    o->min_phys = ~0ULL;
    o->next = objects;
    objects = o;
    return o;
}

static int shm_mine(const struct shm_obj *o)
{
    return cred_is_root() || proc_current()->cred.euid == o->vn.uid;
}

static struct shm_obj *find_name(const char *name)
{
    struct shm_obj *o;
    for (o = objects; o; o = o->next) {
        if (o->named && !strcmp(o->name, name)) return o;
    }
    return NULL;
}

/* ---------- vnode ops (fd দিয়ে পড়া/লেখা) ---------- */

static int64_t shm_rw(struct vnode *vn, uint64_t off, void *rbuf, const void *wbuf, size_t len)
{
    struct shm_obj *o = (struct shm_obj *)vn->fs_data;
    size_t done = 0;
    if (off >= o->vn.size) return 0;
    if (len > o->vn.size - off) len = (size_t)(o->vn.size - off);
    while (done < len) {
        uint64_t pos = off + done;
        size_t pi = (size_t)(pos / VMM_PAGE_SIZE), po = (size_t)(pos % VMM_PAGE_SIZE);
        size_t chunk = VMM_PAGE_SIZE - po;
        uint8_t *page;
        if (chunk > len - done) chunk = len - done;
        if (pi >= o->npages) break;
        page = (uint8_t *)pmm_phys_to_virt(o->pages[pi]);
        if (rbuf) memcpy((uint8_t *)rbuf + done, page + po, chunk);
        else memcpy(page + po, (const uint8_t *)wbuf + done, chunk);
        done += chunk;
    }
    return (int64_t)done;
}

static int64_t shm_read(struct vnode *vn, uint64_t off, void *buf, size_t len)
{
    return shm_rw(vn, off, buf, NULL, len);
}

/* shm_open-এর বস্তুতে লেখা মাপ বাড়ায় না (ftruncate দিয়ে মাপ ঠিক করতে হয়); ধাপ ৪০জ: memfd-তে বাড়ায় */
static int64_t shm_write(struct vnode *vn, uint64_t off, const void *buf, size_t len)
{
    struct shm_obj *o = (struct shm_obj *)vn->fs_data;
    if (o->memfd && len) {
        if (o->seals & (F_SEAL_WRITE | F_SEAL_FUTURE_WRITE)) return -EPERM;
        if (off + len < off || off + len > SHM_MAX_SIZE) return -EFBIG;
        if (off + len > vn->size) {
            uint64_t fl;
            int r;
            if (o->seals & F_SEAL_GROW) return -EPERM;
            fl = cpu_irq_save();
            r = obj_resize(o, off + len);
            cpu_irq_restore(fl);
            if (r < 0) return r == -ENOMEM ? -ENOSPC : r;
        }
    }
    return shm_rw(vn, off, NULL, buf, len);
}

static int shm_truncate(struct vnode *vn, uint64_t size)
{
    struct shm_obj *o = (struct shm_obj *)vn->fs_data;
    uint64_t fl;
    int r;
    if ((size < vn->size && (o->seals & F_SEAL_SHRINK)) || (size > vn->size && (o->seals & F_SEAL_GROW))) return -EPERM;   /* ধাপ ৪০জ */
    fl = cpu_irq_save();
    r = obj_resize(o, size);
    cpu_irq_restore(fl);
    return r;
}

static void shm_release(struct vnode *vn)
{
    struct shm_obj *o = (struct shm_obj *)vn->fs_data;
    uint64_t fl = cpu_irq_save();
    o->vn_open = 0;
    maybe_free(o);
    cpu_irq_restore(fl);
}

static const struct vnode_ops shm_ops = {
    shm_read, shm_write, shm_truncate, NULL, NULL, NULL, NULL, shm_release, NULL, NULL /* rename (ধাপ ১৫ক) */, NULL /* setflags (ধাপ ১৯ছ) */, NULL /* setmode (ধাপ ৪০ঝ) */
};

/* ---------- vmm hook: ম্যাপ/আনম্যাপের হিসাব ---------- */

/* phys কোন বস্তুর কত নম্বর পাতা (IF = 0); না থাকলে NULL (যেমন /dev/fb0-এর ফ্রেমবাফার)।
 * ধাপ ৪০জ: আগের পাওয়ার পর থেকে খোঁজা শুরু — বড় বস্তু পরপর আনম্যাপে প্রতি পাতায় একবার দেখা (আগে O(পাতা²)) */
static struct shm_obj *find_page(uint64_t phys, size_t *idx)
{
    struct shm_obj *o = found_last;
    size_t i, k;
    /* ধাপ ৪১গ: পরপর পাতায় একই বস্তুর পরেরটাই — আগে প্রতি পাতায় সেই বস্তুর আগের সব বস্তু পুরো খোঁজা হতো (বেশি ট্যাবে ধীর) */
    if (o && o->hint < o->npages && o->pages[o->hint] == phys) {
        *idx = o->hint++;
        return o;
    }
    for (o = objects; o; o = o->next) {
        if (phys < o->min_phys || phys > o->max_phys) continue;
        i = o->hint < o->npages ? o->hint : 0;
        for (k = 0; k < o->npages; k++) {
            if (o->pages[i] == phys) {
                o->hint = i + 1;
                *idx = i;
                found_last = o;
                return o;
            }
            if (++i == o->npages) i = 0;
        }
    }
    return NULL;
}

static void shm_hook(uint64_t phys, int delta)
{
    struct shm_obj *o;
    size_t i;
    uint64_t fl = cpu_irq_save();          /* এক CPU: তালিকা বদলানোর মাঝে preemption নয় */
    o = find_page(phys, &i);
    if (o) {
        if (delta > 0) o->maps++;
        else if (o->maps) o->maps--;
        if (!o->maps) {
            if (!o->file) o->wr = 0;       /* ধাপ ৪০জ: F_SEAL_WRITE আবার দেওয়া যায় */
            maybe_free(o);
        }
    }
    cpu_irq_restore(fl);
}

void shm_init(void)
{
    vmm_set_shared_hook(shm_hook);
}

/* ---------- syscall-এর জন্য ---------- */

static int name_ok(const char *name)
{
    size_t n = strlen(name);
    if (name[0] == '/') { name++; n--; }
    if (n == 0 || n > SHM_NAME_MAX) return 0;
    for (; *name; name++) if (*name == '/') return 0;
    return 1;
}

static int do_shm_open(const char *name, int flags);

int shm_open_fd(const char *name, int flags)
{
    uint64_t fl = cpu_irq_save();
    int r = do_shm_open(name, flags);
    cpu_irq_restore(fl);
    return r;
}

static int do_shm_open(const char *name, int flags)
{
    struct shm_obj *o;
    int fd, acc = flags & O_ACCMODE;
    if (!name_ok(name)) return -EINVAL;
    if (name[0] == '/') name++;
    o = find_name(name);
    if (o && (flags & O_CREAT) && (flags & O_EXCL)) return -EEXIST;
    if (!o) {
        if (!(flags & O_CREAT)) return -ENOENT;
        o = obj_new(name);
        if (!o) return -ENOMEM;
    } else if (!shm_mine(o)) {             /* ধাপ ৪২ঢ */
        return -EACCES;
    } else {
        if (!o->vn_open) {                 /* আগের সব fd বন্ধ ছিল — নতুন ref */
            o->vn.refcount = 0;
            o->vn_open = 1;
        }
        vnode_ref(&o->vn);
    }
    if ((flags & O_TRUNC) && acc != O_RDONLY) {
        int r = obj_resize(o, 0);
        if (r < 0) {
            vnode_unref(&o->vn);
            return r;
        }
    }
    fd = vfs_install_vnode(&o->vn, acc | (flags & O_APPEND));
    if (fd < 0) vnode_unref(&o->vn);
    return fd;
}

int shm_unlink_name(const char *name)
{
    struct shm_obj *o;
    uint64_t fl;
    if (!name_ok(name)) return -EINVAL;
    if (name[0] == '/') name++;
    fl = cpu_irq_save();
    o = find_name(name);
    if (!o) {
        cpu_irq_restore(fl);
        return -ENOENT;
    }
    if (!shm_mine(o)) {                    /* ধাপ ৪২ঢ */
        cpu_irq_restore(fl);
        return -EACCES;
    }
    o->named = 0;
    maybe_free(o);
    cpu_irq_restore(fl);
    return 0;
}

struct shm_obj *shm_from_vnode(struct vnode *vn)
{
    return (vn && vn->ops == &shm_ops) ? (struct shm_obj *)vn->fs_data : NULL;
}

struct shm_obj *shm_anon_create(uint64_t size)
{
    uint64_t fl = cpu_irq_save();
    struct shm_obj *o = obj_new(NULL);
    if (o && obj_resize(o, size) < 0) {
        o->vn_open = 0;
        maybe_free(o);
        o = NULL;
    }
    cpu_irq_restore(fl);
    return o;
}

/* নামহীন বস্তুর জন্য: mmap হয়ে গেলে vnode আর লাগে না */
void shm_anon_done(struct shm_obj *o)
{
    uint64_t fl = cpu_irq_save();
    o->vn_open = 0;
    maybe_free(o);
    cpu_irq_restore(fl);
}

int shm_map(struct shm_obj *o, struct vmm_space *sp, uint64_t va, uint64_t off,
            uint64_t len, uint32_t flags)
{
    uint64_t i, n = (len + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE, first = off / VMM_PAGE_SIZE;
    uint64_t fl;
    if (first + n > o->npages) return -ENXIO;
    fl = cpu_irq_save();
    o->maps++;                               /* ম্যাপের মাঝে মুক্ত না হয় */
    for (i = 0; i < n; i++) {
        if (!vmm_map_page(sp, va + i * VMM_PAGE_SIZE, o->pages[first + i], flags | VMM_SHARED)) {
            uint64_t j;
            for (j = 0; j < i; j++) vmm_unmap_page(sp, va + j * VMM_PAGE_SIZE);   /* hook −1 */
            o->maps--;
            maybe_free(o);
            cpu_irq_restore(fl);
            return -ENOMEM;
        }
        o->maps++;
    }
    o->maps--;
    if (n && !(flags & VMM_NOWR)) o->wr = 1;   /* ধাপ ৪০জ */
    cpu_irq_restore(fl);
    return 0;
}

/* ---------- ধাপ ৪০জ: memfd ---------- */

int shm_memfd_create(unsigned flags)
{
    uint64_t fl = cpu_irq_save();
    struct shm_obj *o = obj_new(NULL);
    int fd;
    cpu_irq_restore(fl);
    if (!o) return -ENOMEM;
    o->memfd = 1;
    o->seals = (flags & (MFD_ALLOW_SEALING | MFD_NOEXEC_SEAL)) ? 0 : F_SEAL_SEAL;
    fd = vfs_install_vnode(&o->vn, O_RDWR | ((flags & MFD_CLOEXEC) ? O_CLOEXEC : 0));
    if (fd < 0) vnode_unref(&o->vn);
    return fd;
}

int shm_seals(struct shm_obj *o)
{
    return o->memfd ? o->seals : -EINVAL;
}

int shm_add_seals(struct shm_obj *o, int seals)
{
    uint64_t fl;
    int r = 0;
    if (!o->memfd || (seals & ~(F_SEAL_SEAL | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_FUTURE_WRITE))) return -EINVAL;
    fl = cpu_irq_save();
    if (o->seals & F_SEAL_SEAL) r = -EPERM;
    else if ((seals & F_SEAL_WRITE) && o->wr && o->maps) r = -EBUSY;   /* কেউ এখনো লিখতে পারে */
    else o->seals |= seals;
    cpu_irq_restore(fl);
    return r;
}

/* ---------- ধাপ ৪০জ: সাধারণ ফাইলের MAP_SHARED ---------- */

#define FMAP_MAX_PAGES (1024ULL * 1024 * 1024 / VMM_PAGE_SIZE)   /* ফাইলের প্রথম 1 GiB পর্যন্ত */

/* ফাইলে সরাসরি (vop_* নয় — ওরা আবার ম্যাপের পাতার সাথে মেলায়)। mount-এর lock আর BKL ধরা। ফেরত কত বাইট বা -ERRNO */
static int64_t raw_io(struct vnode *vn, uint64_t pos, void *rbuf, const void *wbuf, size_t len)
{
    size_t done = 0;
    if (!rbuf) vfs_share_wait(vn);               /* ধাপ ৪২ঝ: লেখার আগে পাঠকদের কপি শেষ */
    while (done < len) {
        int64_t n = rbuf ? vn->ops->read(vn, pos + done, (uint8_t *)rbuf + done, len - done)
                         : vn->ops->write(vn, pos + done, (const uint8_t *)wbuf + done, len - done);
        if (n < 0) return n;
        if (n == 0) break;
        done += (size_t)n;
    }
    return (int64_t)done;
}

/* [first, last) পাতার যেগুলো ফাইলের থেকে আলাদা সেগুলো ফাইলে লেখা। BKL + mount-এর lock ধরে; ঘুমাতে পারে */
static int file_writeback(struct shm_obj *o, size_t first, size_t last)
{
    struct vnode *vn = o->file;
    uint8_t *snap, *disk;
    size_t i;
    int err = 0;
    if (!o->wr || !vn->ops->write) return 0;
    snap = (uint8_t *)kmalloc(2 * VMM_PAGE_SIZE);
    if (!snap) return -ENOMEM;
    disk = snap + VMM_PAGE_SIZE;
    if (last > o->npages) last = o->npages;
    for (i = first; i < last; i++) {
        uint64_t pos = (uint64_t)i * VMM_PAGE_SIZE;
        size_t n;
        int64_t r;
        if (pos >= vn->size) break;                  /* ফাইলের শেষের পরে — ফাইলে যায় না */
        if (!o->pages[i]) continue;
        n = vn->size - pos < VMM_PAGE_SIZE ? (size_t)(vn->size - pos) : (size_t)VMM_PAGE_SIZE;
        memcpy(snap, pmm_phys_to_virt(o->pages[i]), n);   /* কপি: লেখার মাঝে প্রোগ্রাম আবার বদলাতে পারে */
        r = raw_io(vn, pos, disk, NULL, n);
        if (r == (int64_t)n && !memcmp(snap, disk, n)) continue;
        fcache_invalidate(vn);
        r = raw_io(vn, pos, NULL, snap, n);
        if (r != (int64_t)n) {
            if (!err) err = r < 0 ? (int)r : -ENOSPC;     /* প্রথম ভুলটা মনে রেখে বাকিগুলোও চেষ্টা */
        }
    }
    kfree(snap);
    return err;
}

/* npages বাড়ানো (নতুনগুলো 0 = আনা হয়নি) */
static int file_grow(struct shm_obj *o, size_t want)
{
    uint64_t *np, *old, fl;
    if (want <= o->npages) return 0;
    np = (uint64_t *)kzalloc(want * sizeof(uint64_t));
    if (!np) return -ENOMEM;
    fl = cpu_irq_save();
    if (o->npages) memcpy(np, o->pages, o->npages * sizeof(uint64_t));
    old = o->pages;
    o->pages = np;
    o->npages = o->cap = want;
    cpu_irq_restore(fl);
    kfree(old);
    return 0;
}

int shm_file_map(struct vnode *vn, struct vmm_space *sp, uint64_t va, uint64_t off, uint64_t len, uint32_t flags)
{
    struct shm_obj *o;
    uint64_t first = off / VMM_PAGE_SIZE, n = (len + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE, i, fl;
    struct kmutex *l;
    int err;
    if (n > FMAP_MAX_PAGES || first > FMAP_MAX_PAGES - n) return -ENOMEM;
    l = vfs_vn_hold(vn);
    o = (struct shm_obj *)vn->fmap;
    if (!o) {
        fl = cpu_irq_save();
        o = obj_new(NULL);
        if (o) {
            o->vn_open = 0;                          /* এর নিজের vnode ব্যবহার হয় না */
            o->file = vn;
            file_objs++;
        }
        cpu_irq_restore(fl);
        if (!o) {
            vfs_hold_drop(l);
            return -ENOMEM;
        }
        vnode_ref(vn);
        vn->fmap = o;
    }
    err = file_grow(o, (size_t)(first + n));
    for (i = first; !err && i < first + n; i++) {
        uint64_t ph, pos = i * VMM_PAGE_SIZE;
        if (o->pages[i]) continue;
        ph = pmm_alloc_zeroed_page();
        if (!ph) {
            err = -ENOMEM;
            break;
        }
        if (pos < vn->size) {
            size_t want = vn->size - pos < VMM_PAGE_SIZE ? (size_t)(vn->size - pos) : (size_t)VMM_PAGE_SIZE;
            int64_t r = raw_io(vn, pos, pmm_phys_to_virt(ph), NULL, want);
            if (r != (int64_t)want) {
                pmm_free_page(ph);
                err = r < 0 ? (int)r : -EIO;
                break;
            }
        }
        fl = cpu_irq_save();
        o->pages[i] = ph;
        if (ph < o->min_phys) o->min_phys = ph;
        if (ph > o->max_phys) o->max_phys = ph;
        cpu_irq_restore(fl);
    }
    if (!err) err = shm_map(o, sp, va, off, len, flags);
    if (o->maps == 0) file_pending = 1;              /* ব্যর্থ: sweep মুছবে */
    vfs_hold_drop(l);
    return err;
}

/* ধাপ ৪১স: তালিকায় ino-র চেয়ে ছোট নম্বরের প্রথম ফাইল-বস্তু (নতুনগুলো সামনে বসে, তাই ক্রম বড় থেকে ছোট); তার ফাইলের ref নিয়ে।
 * মাঝে ঘুমালে তালিকা বদলাতে পারে — নম্বর ধরে এগোনোয় কোনোটা বাদ বা দুবার পড়ে না */
static struct shm_obj *next_file_obj(uint64_t ino, int unmapped)
{
    uint64_t fl = cpu_irq_save();
    struct shm_obj *o;
    for (o = objects; o && !(o->file && o->vn.inode < ino && (!unmapped || o->maps == 0)); o = o->next) { }
    if (o) vnode_ref(o->file);
    cpu_irq_restore(fl);
    return o;
}

void shm_file_sweep(void)
{
    struct shm_obj *o;
    if (!file_pending) return;
    sched_bkl_enter();
    file_pending = 0;
    while ((o = next_file_obj(~0ULL, 1)) != NULL) {
        struct vnode *vn = o->file;
        struct kmutex *l = vfs_vn_hold(vn);
        uint64_t fl;
        int err;
        if (vn->fmap == o && o->maps == 0) {             /* lock-এর অপেক্ষায় কেউ আবার ম্যাপ করেনি বা মোছেনি */
            err = file_writeback(o, 0, o->npages);       /* mount-এর lock ধরা — এর মধ্যে কেউ নতুন করে ম্যাপ করতে পারে না */
            if (err < 0) kprintf("[mmap] writing a shared file mapping back failed: %s\n", kstrerror(err));
            fl = cpu_irq_save();
            vn->fmap = NULL;
            file_objs--;
            obj_free(o);
            cpu_irq_restore(fl);
            vnode_unref(vn);
        }
        vnode_unref(vn);
        vfs_hold_drop(l);
    }
    sched_bkl_exit();
}

int shm_file_sync(struct vnode *vn)
{
    struct shm_obj *o;
    uint64_t ino = ~0ULL;
    int err = 0;
    if (!file_objs) return 0;
    sched_bkl_enter();
    if (vn) {
        struct kmutex *l = vfs_vn_hold(vn);
        if ((o = (struct shm_obj *)vn->fmap) != NULL) err = file_writeback(o, 0, o->npages);
        vfs_hold_drop(l);
    } else while ((o = next_file_obj(ino, 0)) != NULL) {
        struct vnode *fv = o->file;
        struct kmutex *l;
        int r = 0;
        ino = o->vn.inode;
        l = vfs_vn_hold(fv);
        if (fv->fmap == o) r = file_writeback(o, 0, o->npages);
        if (r < 0 && !err) err = r;
        vnode_unref(fv);
        vfs_hold_drop(l);
    }
    sched_bkl_exit();
    return err;
}

/* [start, end)-এর ভাগ করা ফাইলের পাতা ফাইলে লেখা; ম্যাপ নেই এমন পাতা থাকলে -ENOMEM (বাকিগুলো তবু লেখা হয়)।
 * ধাপ ৪১স: পরপর পাতা একই ফাইলের হলে তার mount-এর lock ধরাই থাকে; অন্য ফাইলে গেলে আগেরটা ছেড়ে */
int shm_msync(struct vmm_space *sp, uint64_t start, uint64_t end)
{
    struct vnode *cur = NULL;
    struct kmutex *l = NULL;
    uint64_t va;
    int err = 0;
    for (va = start; va < end; va += VMM_PAGE_SIZE) {
        struct shm_obj *o;
        struct vnode *vn;
        uint64_t phys, fl;
        uint32_t f;
        size_t i = 0;
        int r;
        if (!vmm_query(sp, va, &phys, &f)) {
            if (!err && !vmm_lazy_query(sp, va, NULL)) err = -ENOMEM;   /* ধাপ ৪০ন: না-আসা পেজও ম্যাপ করা */
            continue;
        }
        if (!(f & VMM_SHARED)) continue;
        fl = cpu_irq_save();
        o = find_page(phys, &i);
        vn = o ? o->file : NULL;
        if (vn && vn != cur) vnode_ref(vn);
        cpu_irq_restore(fl);
        if (!vn) continue;
        if (vn != cur) {
            if (cur) { vnode_unref(cur); vfs_hold_drop(l); }
            cur = vn;
            l = vfs_vn_hold(vn);
        }
        if (vn->fmap != o) continue;                     /* পাতাটা এই ম্যাপেই আছে, তাই হয় না — তবু */
        r = file_writeback(o, i, i + 1);
        if (r < 0 && (!err || err == -ENOMEM)) err = r;
    }
    if (cur) { vnode_unref(cur); vfs_hold_drop(l); }
    return err;
}

/* [off, off + len)-এর যতটুকু ম্যাপের পাতায় আছে: to_page = buf → পাতা, নইলে পাতা → buf */
static void file_copy(struct shm_obj *o, uint64_t off, uint8_t *buf, size_t len, int to_page)
{
    size_t done = 0;
    while (done < len) {
        uint64_t pos = off + done;
        size_t pi = (size_t)(pos / VMM_PAGE_SIZE), po = (size_t)(pos % VMM_PAGE_SIZE), n = VMM_PAGE_SIZE - po;
        if (pi >= o->npages) break;
        if (n > len - done) n = len - done;
        if (o->pages[pi]) {
            uint8_t *page = (uint8_t *)pmm_phys_to_virt(o->pages[pi]) + po;
            if (to_page) memcpy(page, buf + done, n);
            else memcpy(buf + done, page, n);
        }
        done += n;
    }
}

void shm_file_read(struct vnode *vn, uint64_t off, void *buf, size_t len)
{
    file_copy((struct shm_obj *)vn->fmap, off, (uint8_t *)buf, len, 0);
}

void shm_file_written(struct vnode *vn, uint64_t off, const void *buf, size_t len)
{
    file_copy((struct shm_obj *)vn->fmap, off, (uint8_t *)(uintptr_t)buf, len, 1);
}

/* ছোট করার পরে: শেষের পরের বাইট শূন্য (আবার বড় করলে পুরোনো লেখা ফিরে আসবে না) */
void shm_file_truncated(struct vnode *vn, uint64_t size)
{
    struct shm_obj *o = (struct shm_obj *)vn->fmap;
    size_t i = (size_t)(size / VMM_PAGE_SIZE), po = (size_t)(size % VMM_PAGE_SIZE);
    for (; i < o->npages; i++, po = 0) {
        if (o->pages[i]) memset((uint8_t *)pmm_phys_to_virt(o->pages[i]) + po, 0, VMM_PAGE_SIZE - po);
    }
}

void shm_dump(void)
{
    struct shm_obj *o;
    int n = 0;
    for (o = objects; o; o = o->next) {
        kprintf("  %-24s %8llu bytes  %4llu pages mapped  %s%s\n",
                o->named ? o->name : o->file ? "(file)" : o->memfd ? "(memfd)" : "(anonymous)",
                (unsigned long long)(o->file ? o->file->size : o->vn.size),
                (unsigned long long)o->maps, o->vn_open ? "open" : "closed",
                o->named ? "" : ", unlinked");
        n++;
    }
    if (!n) kprintf("  (no shared memory)\n");
}
