/* rozOS — Virtual File System (rozos/vfs.h দেখুন)
 *
 * refcount-এর নিয়ম: lookup/resolve যে vnode ফেরত দেয় তার refcount বাড়ানো থাকে;
 * ব্যবহার শেষে vnode_unref() ডাকতে হয়। ফাইলসিস্টেম নিজে nlink রাখে — nlink আর
 * refcount দুটোই শূন্য হলে release() ডাকা হয় (Unix-এর মতো: খোলা ফাইল মুছলেও
 * যতক্ষণ খোলা আছে ততক্ষণ পড়া/লেখা যায়)।
 *
 * ধাপ ৬:
 *   - lock (ধাপ ৪১স; আগে সবার একটাই vfs_lock ছিল, এখন প্রতিটা mount-এর নিজের) — নিচে "lock-এর নিয়ম"।
 *     ext2, tmpfs … শুধু VFS দিয়েই ডাকা হয়, তাই তারা নিজের mount-এর lock-এর ভেতরে সুরক্ষিত। ডিভাইস
 *     (VNODE_CHARDEV) পড়া/লেখার সময় কোনো lock ধরা থাকে না — কিবোর্ডের জন্য অপেক্ষারত
 *     প্রসেস যেন বাকি সবার ফাইল-অ্যাক্সেস আটকে না রাখে।
 *   - file descriptor: "open file description" (struct file: offset, flags, vnode)
 *     একটা গ্লোবাল পুলে, refcount সহ; প্রতিটি প্রসেসের নিজস্ব fd টেবিল (struct
 *     vfs_fdtable) সেগুলোর দিকে পয়েন্টার রাখে — fork/dup-এ একই description ভাগ হয়
 *     (Unix-এর মতো offset-ও)। কোন টেবিল চলবে তা proc.c-র hook বলে দেয়; কার্নেলের
 *     থ্রেডগুলো (kmon) kernel_fdt ব্যবহার করে।
 *
 * ধাপ ৪১স — lock-এর নিয়ম:
 *   - একটা vnode-এর (আর তার ফাইলসিস্টেমের) সব কাজ তার mount-এর lock ধরে (vn_lock_of)। mount ছাড়া vnode
 *     (socket, pipe, shm) আর mount না-থাকা ডিস্কের কাজ vfs_lock-এ।
 *   - একসাথে একটাই mount-এর lock। পথ খোঁজা (walk) এক mount থেকে আরেকটায় গেলে: আগে নতুনটার root-এর ref, তারপর
 *     আগেরটার lock ছাড়া, তারপর নতুনটার lock (mnt_switch)। ref থাকলে সেই mount umount হয় না।
 *     একটা ধরে আরেকটার অপেক্ষা = দুজন উল্টো ক্রমে হলে চিরকাল আটকে থাকা। শুধু umount দুটো ধরে (ওপরেরটা, তারপর
 *     নিজেরটা) — বাকি কেউ একটা ধরে অন্যটা চায় না, তাই নিরাপদ।
 *   - vnode-এর শেষ ref তার নিজের mount-এর lock-এ ছাড়া (vnode_unref নিজে নেয়) — অন্য mount-এর lock ধরে নয় (put)।
 *   - mount-এর তালিকা বদলায় শুধু mnt_mutex ধরে (mount, umount); fd টেবিল আর file description-এর ref fd_lock-এ
 *     (spinlock; ডিস্কের অপেক্ষা নেই)।
 *   - ক্রম: BKL → mnt_mutex → mount-এর lock → fcache / journal-এর তালিকা / block_lock / net_lock।
 *   - ধাপ ৪২ঝ: ফাইলের ডেটা পড়ায় mount-এর lock লাগে শুধু ব্লকের ঠিকানা খুঁজতে (shared_read); কপির সময় vnode-এর
 *     `readers` গোনা থাকে। লেখা আর মাপ-বদল mount-এর lock ধরে readers শূন্য হওয়ার অপেক্ষা করে (vfs_share_wait) — lock ধরা
 *     বলে নতুন পাঠক ঢোকে না। তাই readers গোনা অবস্থায় কখনো mount-এর lock চাওয়া যাবে না, ব্যবহারকারীর পাতা ছোঁয়াও নয়
 *     (page fault সেই lock চাইতে পারে) — শুধু কার্নেলের বাফার আর block_lock।
 *   - boot option `onevfslock`: সব mount vfs_lock-ই ব্যবহার করে (আগের মতো) — তুলনা আর সমস্যা খোঁজার জন্য। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/vfs.h>
#include <rozos/block.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/heap.h>
#include <rozos/printf.h>
#include <rozos/sched.h>
#include <rozos/spinlock.h>
#include <rozos/unix.h>   /* ধাপ ৩৪ঙ-৩খ: unix_is_vnode */
#include <rozos/net.h>    /* ধাপ ৩৬ঢ: sock_vn_set_nonblock */
#include <rozos/shm.h>    /* ধাপ ৪০জ: ফাইলের MAP_SHARED */
#include <rozos/fcache.h> /* ধাপ ৩৮প: লেখায় ভাগ করা পাতার ক্যাশ মোছা */
#include <rozos/proc.h>   /* ধাপ ৪১ছ: lock-এর মালিক (pid) */
#include <rozos/pty.h>                     /* ধাপ ৪১ঝ: pty_set_nonblock */
#include <rozos/journal.h>                 /* ধাপ ৪১স: umount-এর আগে fs_sync */

#define VFS_MAX_FILESYSTEMS 8

int kernel_cmdline_has(const char *word);   /* main.c */

struct file {
    int used;
    int refs;                    /* কয়টা fd (সব টেবিল মিলিয়ে) এটাকে দেখায় */
    int flags;
    uint64_t offset;             /* ফাইলে অবস্থান; ডিরেক্টরিতে পরের এন্ট্রির index */
    struct vnode *vn;
    struct mount *mnt;
    volatile uint32_t nwatch;    /* ধাপ ৪০জ: কয়টা epoll-এর তালিকায় আছে */
    char *dirpath;               /* ধাপ ৪১ছ: খোলা ফোল্ডারের পথ (fchdir-এর জন্য; kmalloc, শেষ file_put-এ মুক্ত) */
    uint32_t errseq;             /* ধাপ ৪১জ: শেষ fsync-এর সময়ের block_err_seq() */
};

static const struct filesystem *filesystems[VFS_MAX_FILESYSTEMS];
static size_t fs_count;
static struct mount mounts[VFS_MAX_MOUNTS];
static size_t mount_count;
static struct mount *root_mount;
static struct file files[VFS_MAX_FILES];

struct vfs_fdtable {
    struct file *fd[VFS_MAX_FDS];
    uint64_t cloexec[(VFS_MAX_FDS + 63) / 64];   /* ধাপ ৪০গ: FD_CLOEXEC — বিট N = fd N (exec-এ বন্ধ); ৪০ছ: আগে একটাই uint64_t */
};
#define CLOEXEC_BIT(fd)     (1ull << ((fd) & 63))
#define CLOEXEC_GET(t, fd)  (((t)->cloexec[(fd) >> 6] & CLOEXEC_BIT(fd)) != 0)
#define CLOEXEC_ON(t, fd)   ((t)->cloexec[(fd) >> 6] |= CLOEXEC_BIT(fd))
#define CLOEXEC_OFF(t, fd)  ((t)->cloexec[(fd) >> 6] &= ~CLOEXEC_BIT(fd))

static struct vfs_fdtable kernel_fdt;
static struct vfs_fdtable *(*fdt_hook)(void);
static struct kmutex vfs_lock = KMUTEX_INIT("vfs");
/* ---------- ধাপ ৪১স: প্রতি mount-এর lock (নিয়ম ফাইলের শুরুতে) ---------- */

static struct kmutex mount_locks[VFS_MAX_MOUNTS] = { [0 ... VFS_MAX_MOUNTS - 1] = KMUTEX_INIT("vfs") };   /* mounts[]-এর ঘর ধরে; কখনো মুক্ত হয় না */
static struct kmutex mnt_mutex = KMUTEX_INIT("mount");
static int one_lock;                             /* boot: onevfslock */
static struct mount *volatile mounting;          /* fs->mount চলছে এমন ঘর (active এখনো 0) */

#define LOCK()   kmutex_lock(&vfs_lock)          /* mount ছাড়া জিনিস */
#define UNLOCK() kmutex_unlock(&vfs_lock)

static struct kmutex *mlock(const struct mount *m)
{
    return m && !one_lock ? &mount_locks[m - mounts] : &vfs_lock;
}

static struct kmutex *vn_lock_of(const struct vnode *vn) { return mlock(vn->mount); }

/* *h = এই কাজে ধরা lock (NULL = কিছু ধরা নেই)। m-এরটা ধরা — আগেরটা আগে ছেড়ে */
static void mnt_switch(struct kmutex **h, const struct mount *m)
{
    struct kmutex *l = mlock(m);
    if (*h == l) return;
    if (*h) kmutex_unlock(*h);
    *h = l;
    kmutex_lock(l);
}

static void mnt_done(struct kmutex **h)
{
    if (*h) kmutex_unlock(*h);
    *h = NULL;
}

/* ref ছাড়া, vnode-এর নিজের mount-এর lock-এ গিয়ে */
static void put(struct kmutex **h, struct vnode *vn)
{
    mnt_switch(h, vn->mount);
    vnode_unref(vn);
}

struct kmutex *vfs_vn_hold(const struct vnode *vn)
{
    struct kmutex *l = vn_lock_of(vn);
    kmutex_lock(l);
    return l;
}

static struct kmutex *dev_lock_of(const struct block_device *dev)
{
    size_t i;
    for (i = 0; dev && i < VFS_MAX_MOUNTS; i++)
        if (mounts[i].bdev == dev && (mounts[i].active || mounting == &mounts[i])) return mlock(&mounts[i]);
    return &vfs_lock;
}

/* dev যে mount-এ তার lock (mount নেই = vfs_lock)। অপেক্ষার মাঝে mount/umount হলে আবার দেখা */
struct kmutex *vfs_dev_hold(const struct block_device *dev)
{
    for (;;) {
        struct kmutex *l = dev_lock_of(dev);
        kmutex_lock(l);
        if (dev_lock_of(dev) == l) return l;
        kmutex_unlock(l);
    }
}

void vfs_hold_drop(struct kmutex *l) { kmutex_unlock(l); }

/* ধাপ ২৭ক-৪: hangwatch — যেটার জন্য কেউ অপেক্ষায় সেটার মালিক, না থাকলে যেকোনো ধরা একটার */
struct thread *vfs_lock_owner(void)
{
    struct thread *any = vfs_lock.owner;
    int i;
    if (any && vfs_lock.waiting) return any;
    for (i = 0; i < VFS_MAX_MOUNTS; i++) {
        struct thread *o = mount_locks[i].owner;
        if (o && mount_locks[i].waiting) return o;
        if (!any) any = o;
    }
    return any;
}

static struct vfs_fdtable *cur_fdt(void)
{
    struct vfs_fdtable *t = fdt_hook ? fdt_hook() : NULL;
    return t ? t : &kernel_fdt;
}

/* ---------- refcount ---------- */

void vnode_ref(struct vnode *vn)
{
    if (vn) {
        atomic_inc32((volatile uint32_t *)&vn->refcount);   /* ধাপ ৩৪ঙ-৫: BKL/vfs_lock ছাড়াও (socket syscall) */
    }
}

/* ---------- ধাপ ৩৪ঙ-৪: ফাইলের syscall BKL ছাড়া ----------
 * ফাইলসিস্টেমগুলো (ext2/FAT/exFAT/NTFS/tmpfs) নিজের সব অবস্থা vfs_lock-এর ভেতরে রাখে আর নিচে block
 * স্তর (block_lock) আর ড্রাইভার (নিজের lock) — তাই এদের vnode op BKL ছাড়া চলে। বাকি সব vnode
 * (devfs-এর ডিভাইস, নেট socket, pty, shm …) এখনো BKL-এর ভরসায়: BKL ছাড়া কেউ ডাকলে op-এর
 * চারপাশে BKL নেওয়া হয় (vop_*)। নতুন/অজানা op টেবিল = BKL (নিরাপদ দিক)।
 * BKL নেওয়ার সময় vfs_lock ধরা থাকতে পারে — ঠিক আছে: BKL-ধারী vfs_lock-এর অপেক্ষায় ঘুমালে BKL ছাড়ে। */
#define NOBKL_OPS_MAX 16
static const struct vnode_ops *nobkl_ops[NOBKL_OPS_MAX];
static volatile int n_nobkl_ops;
static spinlock_t nobkl_ops_lock = SPINLOCK_INIT;

/* ধাপ ৪১ছ: ops → readdir_pos (ext2, tmpfs) */
#define RDPOS_MAX 8
static struct { const struct vnode_ops *ops; vfs_readdir_pos_t fn; } rdpos[RDPOS_MAX];
static volatile int n_rdpos;

void vfs_readdir_pos_ops(const struct vnode_ops *ops, vfs_readdir_pos_t fn)
{
    uint64_t fl = spin_lock_irqsave(&nobkl_ops_lock);
    int i;
    for (i = 0; i < n_rdpos; i++) if (rdpos[i].ops == ops) break;
    if (i == n_rdpos && n_rdpos < RDPOS_MAX) {
        rdpos[i].ops = ops;
        rdpos[i].fn = fn;
        compiler_barrier();
        n_rdpos++;
    }
    spin_unlock_irqrestore(&nobkl_ops_lock, fl);
}

static vfs_readdir_pos_t readdir_pos_of(const struct vnode_ops *ops)
{
    int i;
    for (i = 0; i < n_rdpos; i++) if (rdpos[i].ops == ops) return rdpos[i].fn;
    return NULL;
}

/* ধাপ ৪১ঠ: ops → ফাইলের জায়গা ডিস্কে কোথায় (ext2, FAT, exFAT) */
static struct { const struct vnode_ops *ops; vfs_map_t fn; } map_ops[RDPOS_MAX];
static volatile int n_map_ops;

void vfs_map_ops(const struct vnode_ops *ops, vfs_map_t fn)
{
    uint64_t fl = spin_lock_irqsave(&nobkl_ops_lock);
    int i;
    for (i = 0; i < n_map_ops; i++) if (map_ops[i].ops == ops) break;
    if (i == n_map_ops && n_map_ops < RDPOS_MAX) {
        map_ops[i].ops = ops;
        map_ops[i].fn = fn;
        compiler_barrier();
        n_map_ops++;
    }
    spin_unlock_irqrestore(&nobkl_ops_lock, fl);
}

void vfs_nobkl_ops(const struct vnode_ops *ops)
{
    uint64_t fl = spin_lock_irqsave(&nobkl_ops_lock);
    int i;
    for (i = 0; i < n_nobkl_ops; i++) {
        if (nobkl_ops[i] == ops) break;
    }
    if (i == n_nobkl_ops && n_nobkl_ops < NOBKL_OPS_MAX) {
        nobkl_ops[n_nobkl_ops] = ops;
        compiler_barrier();
        n_nobkl_ops++;
    }
    spin_unlock_irqrestore(&nobkl_ops_lock, fl);
}

static int vop_enter(struct vnode *vn)
{
    int i, n;
    if (!vn || sched_bkl_held()) return 0;
    if (vn->flags & VN_NOBKL) return 0;          /* ধাপ ৩৪ঙ-৫: একটা ডিভাইস (যেমন /dev/dsp) নিজের lock-এ */
    n = n_nobkl_ops;
    for (i = 0; i < n; i++) {
        if (vn->ops == nobkl_ops[i]) return 0;
    }
    sched_bkl_enter();
    return 1;
}
#define VOP_END(t) do { if (t) sched_bkl_exit(); } while (0)

/* ধাপ ৪১খ: poll-এর অপেক্ষার চাবি (sched.h)। EVK_ANY = এই জিনিস শুধু সাধারণ sched_event()-এ জানায় (ডিভাইস, pty) */
void vfs_vnode_key(struct vnode *vn, struct ev_set *w)
{
    if (vn && vn->type == VNODE_FIFO && epoll_is_vnode(vn)) epoll_key(vn, w);
    else ev_set_add(w, vn && (vn->type == VNODE_SOCKET || vn->type == VNODE_FIFO) ?    /* unix.c, socket.c, pipe.c, eventfd.c */
                       sched_event_key_of(vn->fs_data) : EVK_ANY);
}

/* পড়া/লেখা শেষ: এগুলো নিজেরা ঠিক চাবিতে জানায় (pipe, socket, eventfd) বা কেউ অপেক্ষাই করে না (সাধারণ ফাইল) */
static void rw_told(const struct vnode *vn)
{
    if (vn->type == VNODE_FIFO || vn->type == VNODE_SOCKET || vn->type == VNODE_FILE || vn->type == VNODE_DIR) sched_event_told();
}

/* ---------- ধাপ ৪২ঝ: ফাইলের পাঠকরা একসাথে (নিয়ম ফাইলের শুরুতে) ---------- */

static struct { const struct vnode_ops *ops; vfs_map_t fn; } share_ops[RDPOS_MAX];
static volatile int n_share_ops;
static volatile uint64_t share_wq;               /* কোনো ফাইলের শেষ পাঠক গেছে */
static volatile uint32_t share_waiting;          /* কয়জন লেখক অপেক্ষায় */

void vfs_share_ops(const struct vnode_ops *ops, vfs_map_t fn)
{
    uint64_t fl = spin_lock_irqsave(&nobkl_ops_lock);
    int i;
    for (i = 0; i < n_share_ops; i++) if (share_ops[i].ops == ops) break;
    if (i == n_share_ops && n_share_ops < RDPOS_MAX) {
        share_ops[i].ops = ops;
        share_ops[i].fn = fn;
        compiler_barrier();
        n_share_ops++;
    }
    spin_unlock_irqrestore(&nobkl_ops_lock, fl);
}

/* mount-এর lock ধরে: চলতি পাঠকদের কপি শেষ হওয়া পর্যন্ত। কপি RAM থেকে, তাই আগে একটু ঘুরে দেখা, তারপর ঘুম */
void vfs_share_wait(struct vnode *vn)
{
    int spins;
    for (spins = 0; vn->readers && spins < 2000; spins++) cpu_pause();
    if (!vn->readers) return;
    atomic_inc32(&share_waiting);
    for (;;) {
        uint64_t seen = share_wq;
        cpu_mfence();
        if (!vn->readers) break;
        if (sched_can_sleep()) sched_wq_wait(&share_wq, seen, 20);
        else cpu_pause();
    }
    atomic_fetch_add32(&share_waiting, (uint32_t)-1);
}

static void share_done(struct vnode *vn)
{
    if (atomic_fetch_add32(&vn->readers, (uint32_t)-1) == 1 && share_waiting) sched_wq_wake(&share_wq);
}

static int64_t vop_read(struct vnode *vn, uint64_t off, void *buf, size_t len)
{ int t = vop_enter(vn); int64_t r = vn->ops->read(vn, off, buf, len); VOP_END(t); rw_told(vn);
  if (r > 0 && vn->fmap) shm_file_read(vn, off, buf, (size_t)r);   /* ধাপ ৪০জ: ম্যাপে লেখা, ফাইলে এখনো যায়নি */
  return r; }
/* ধাপ ৩৮প: সাধারণ ফাইলে লেখা/মাপ বদল — ভাগ করা পাতার ক্যাশ (fcache) থেকে সেই ফাইলের পুরোনো পাতা সরানো */
static int64_t vop_write(struct vnode *vn, uint64_t off, const void *buf, size_t len)
{ int t; int64_t r; if (vn->type == VNODE_FILE) { fcache_invalidate(vn); vfs_share_wait(vn); }
  t = vop_enter(vn); r = vn->ops->write(vn, off, buf, len); VOP_END(t); rw_told(vn);
  if (r > 0 && vn->fmap) shm_file_written(vn, off, buf, (size_t)r);   /* ধাপ ৪০জ */
  return r; }
static int vop_truncate(struct vnode *vn, uint64_t size)
{ int t, r; if (vn->type == VNODE_FILE) { fcache_invalidate(vn); vfs_share_wait(vn); }
  t = vop_enter(vn); r = vn->ops->truncate(vn, size); VOP_END(t);
  if (r >= 0 && vn->fmap) shm_file_truncated(vn, size);           /* ধাপ ৪০জ */
  return r; }
static int vop_lookup(struct vnode *dir, const char *name, struct vnode **out)
{ int t = vop_enter(dir); int r = dir->ops->lookup(dir, name, out); VOP_END(t); return r; }
static int vop_create(struct vnode *dir, const char *name, enum vnode_type type, struct vnode **out)
{ int t = vop_enter(dir); int r = dir->ops->create(dir, name, type, out); VOP_END(t); return r; }
static int vop_unlink(struct vnode *dir, const char *name)
{ int t = vop_enter(dir); int r = dir->ops->unlink(dir, name); VOP_END(t); return r; }
static int vop_readdir(struct vnode *dir, uint64_t index, struct vfs_dirent *out)
{ int t = vop_enter(dir); int r = dir->ops->readdir(dir, index, out); VOP_END(t); return r; }
static void vop_release(struct vnode *vn)
{ int t = vop_enter(vn); vn->ops->release(vn); VOP_END(t); }
static int vop_poll(struct vnode *vn, int events)
{ int t = vop_enter(vn); int r = vn->ops->poll(vn, events); VOP_END(t); return r; }
static int vop_rename(struct vnode *od, const char *on, struct vnode *nd, const char *nn)
{ int t = vop_enter(od); int r = od->ops->rename(od, on, nd, nn); VOP_END(t); return r; }
static int vop_setflags(struct vnode *vn, uint32_t flags)
{ int t = vop_enter(vn); int r = vn->ops->setflags(vn, flags); VOP_END(t); return r; }
static int vop_setmode(struct vnode *vn, uint32_t mode)          /* ধাপ ৪০ঝ */
{ int t = vop_enter(vn); int r = vn->ops->setmode(vn, mode); VOP_END(t); return r; }

void vnode_unref(struct vnode *vn)
{
    uint32_t old;
    struct kmutex *l;
    if (!vn) {
        return;
    }
    /* ধাপ ৩৪ঙ-৫: পারমাণবিক কমানো — শূন্য হলে কিছু না (আগের মতো), শেষ জনই release করে।
     * ধাপ ৪১স: ১ থেকে ০ শুধু mount-এর lock ধরে — ০ হওয়া আর nlink দেখার মাঝে ফাইলসিস্টেম vnode-টা সরাতে পারে */
    for (;;) {
        old = vn->refcount;
        if (old == 0) return;
        if (old == 1) break;
        if (atomic_cmpxchg32((volatile uint32_t *)&vn->refcount, old, old - 1) == old) return;
    }
    l = vn->mount ? vn_lock_of(vn) : NULL;
    if (l) kmutex_lock(l);
    do {
        old = vn->refcount;
        if (old == 0) break;
    } while (atomic_cmpxchg32((volatile uint32_t *)&vn->refcount, old, old - 1) != old);
    if (old == 1 && vn->nlink == 0 && vn->ops && vn->ops->release) {
        vop_release(vn);                     /* ধাপ ৩৪ঙ-৪: ডিভাইস/socket হলে BKL-এ */
    }
    if (l) kmutex_unlock(l);
}

/* ---------- সেটআপ ---------- */

int vfs_init(void)
{
    memset(files, 0, sizeof(files));
    memset(mounts, 0, sizeof(mounts));
    fs_count = 0;
    mount_count = 0;
    root_mount = NULL;
    one_lock = kernel_cmdline_has("onevfslock");   /* ধাপ ৪১স */
    if (one_lock) kprintf("[vfs] one lock for all mounts (boot option onevfslock)\n");
    return 0;
}

int vfs_register_filesystem(const struct filesystem *fs)
{
    if (fs_count >= VFS_MAX_FILESYSTEMS) {
        return -ENOMEM;
    }
    filesystems[fs_count++] = fs;
    return 0;
}

static const struct filesystem *find_fs(const char *name)
{
    size_t i;
    for (i = 0; i < fs_count; i++) {
        if (!strcmp(filesystems[i]->name, name)) {
            return filesystems[i];
        }
    }
    return NULL;
}

/* ধাপ ১৫ক: শুধু চালু mount গোনা (umount করা ঘর বাদ) */
size_t vfs_mount_count(void)
{
    size_t i, n = 0;
    for (i = 0; i < mount_count; i++) if (mounts[i].active) n++;
    return n;
}

const struct mount *vfs_mount_at(size_t index)
{
    size_t i;
    for (i = 0; i < mount_count; i++) {
        if (!mounts[i].active) continue;
        if (index-- == 0) return &mounts[i];
    }
    return NULL;
}

/* ---------- পাথ সমাধান ---------- */

/* ধাপ ৪১ঞ: symlink — পথের মাঝের প্রতিটা symlink অনুসরণ; শেষটা follow = 1 হলে (stat, open …), ০ হলে নয় (lstat,
 * readlink)। লেখা '/' দিয়ে শুরু হলে root থেকে, নইলে symlink যে ফোল্ডারে সেখান থেকে। একটার ভেতরে আরেকটা SYMLOOP_MAX-এর
 * বেশি হলে -ELOOP (চক্রে আটকে না থাকা) */
#define SYMLOOP_MAX 8

/* start-এর ref নিজে নেয় (শেষে ছাড়ে বা *out-এ দেয়); path '/' ছাড়াও শুরু হতে পারে (start থেকে)।
 * ধাপ ৪১স: m-এর lock ধরে ডাকা (*h); ভেতরে সবসময় cur যে mount-এ (m) শুধু সেটার lock ধরা। ফেরার সময় *out-এর
 * mount-এর lock ধরা থাকে — ভুল হলেও *h-এ যেটা ধরা, ডাকা জায়গা mnt_done করে */
/* ---------- ধাপ ৪২ঢ: অনুমতি ----------
 * মালিক হলে মালিকের বিট, নইলে গ্রুপের, নইলে বাকিদের (Linux-এর নিয়ম: প্রথম যেটা মেলে শুধু সেটা)। root সব পারে।
 * দেখা হয় শুধু ইউজারের দেওয়া পথে (thread->fs_user); খোলা fd-তে পড়া-লেখায় আর নয়। */
#define MAY_X 1
#define MAY_W 2
#define MAY_R 4

static struct process *asker(uint32_t *id)       /* কার হয়ে দেখা; NULL = দেখার দরকার নেই */
{
    struct thread *t = sched_current();
    struct process *p = t && t->fs_user ? t->proc : NULL;
    if (p) *id = t->fs_user == 2 ? p->cred.uid : p->cred.euid;
    return p;
}

static int in_group(const struct process *p, uint32_t gid, int real)
{
    uint32_t i;
    if (gid == (real ? p->cred.gid : p->cred.egid)) return 1;
    for (i = 0; i < p->cred.ngroups && i < CRED_NGROUPS; i++) if (p->cred.groups[i] == gid) return 1;
    return 0;
}

static int may(const struct vnode *vn, uint32_t want)
{
    uint32_t id, m = vn->mode;
    const struct process *p = asker(&id);
    if (!p || id == 0 || (vn->mount && vn->mount->everyone)) return 0;
    if (id == vn->uid) m >>= 6;
    else if (in_group(p, vn->gid, sched_current()->fs_user == 2)) m >>= 3;
    return (m & want) == want ? 0 : -EACCES;
}

/* ফোল্ডার থেকে নাম সরানো (মোছা, নাম বদল): লেখার অনুমতি; /tmp-এর মতো sticky ফোল্ডারে শুধু নিজের জিনিস */
static int may_remove(const struct vnode *dir, const struct vnode *child)
{
    uint32_t id;
    int r = may(dir, MAY_W | MAY_X);
    if (r < 0 || !(dir->mode & 01000) || !asker(&id)) return r;
    return id == 0 || id == child->uid || id == dir->uid ? 0 : -EPERM;
}

/* সবার লেখার sticky ফোল্ডারে (/tmp) অন্যের বসানো symlink ধরে যাওয়া নয় — root-ও না। নইলে যে কেউ root-এর
 * প্রোগ্রামকে /tmp/x দিয়ে /etc-র ফাইলে লেখাতে পারত (Linux-এর protected_symlinks) */
static int may_follow(const struct vnode *dir, const struct vnode *ln)
{
    uint32_t id;
    if ((dir->mode & 01002) != 01002 || !asker(&id)) return 0;
    return id == ln->uid || dir->uid == ln->uid ? 0 : -EACCES;
}

/* মালিক বা root: chmod, তারিখ, chattr। এগুলো শুধু syscall থেকে আসে; কার্নেলের থ্রেডে proc নেই = root */
static int is_owner(const struct vnode *vn)
{
    const struct process *p = proc_current();
    return !p || p->cred.euid == 0 || p->cred.euid == vn->uid || (vn->mount && vn->mount->everyone);
}

static int walk(struct vnode *start, struct mount *m, const char *path, struct vnode **out, struct mount **mnt_out,
                int follow, int depth, struct kmutex **h)
{
    struct vnode *cur = start, *next;
    char comp[VFS_NAME_MAX + 1];

    while (*path) {
        size_t len = 0;
        int err;
        struct vnode *dir;
        struct mount *dirm;

        while (*path == '/') {
            path++;
        }
        if (!*path) {
            break;
        }
        while (path[len] && path[len] != '/') {
            len++;
        }
        if (len > VFS_NAME_MAX) {
            vnode_unref(cur);
            return -ENAMETOOLONG;
        }
        memcpy(comp, path, len);
        comp[len] = '\0';
        path += len;

        if (cur->type == VNODE_DIR && (err = may(cur, MAY_X)) < 0) {   /* ধাপ ৪২ঢ: ফোল্ডারের ভেতরে যাওয়া */
            vnode_unref(cur);
            return err;
        }
        if (!strcmp(comp, ".")) {
            continue;
        }
        if (!strcmp(comp, "..")) {
            /* mount-এর root থেকে ওপরে: যে ডিরেক্টরির ওপর বসানো সেখানে ফিরে যাওয়া */
            while (cur == m->root && m->covered) {
                next = m->covered;
                vnode_ref(next);
                vnode_unref(cur);
                cur = next;
                m = cur->mount ? cur->mount : root_mount;
                mnt_switch(h, m);         /* ধাপ ৪১স */
            }
            if (cur->parent) {
                next = cur->parent;
                vnode_ref(next);
                vnode_unref(cur);
                cur = next;
            }
            continue;
        }

        if (cur->type != VNODE_DIR) {
            vnode_unref(cur);
            return -ENOTDIR;
        }
        if (!cur->ops || !cur->ops->lookup) {
            vnode_unref(cur);
            return -ENOSYS;
        }
        err = vop_lookup(cur, comp, &next);
        if (err < 0) {
            vnode_unref(cur);
            return err;
        }
        dir = cur;                        /* ধাপ ৪১ঞ: symlink-এর আপেক্ষিক লেখার জন্য রাখা */
        dirm = m;
        cur = next;
        if (!cur->mount) {
            cur->mount = m;               /* কোন mount-এর — ".." ও stat-এর জন্য */
        }

        /* mount point পার হওয়া */
        while (cur->covered_by) {
            m = cur->covered_by;
            next = m->root;
            vnode_ref(next);              /* ধাপ ৪১স: umount দুটো lock-ই ধরে, তাই এই lock-এ root ঠিক আছে; ref-এর পরে আর সরে না */
            vnode_unref(cur);
            vnode_unref(dir);             /* আগের mount-এর — তার lock ছাড়ার আগে (mount-এর root symlink নয়, dir আর লাগে না) */
            dir = NULL;
            cur = next;
            mnt_switch(h, m);
        }

        if (cur->type == VNODE_SYMLINK && (*path || follow)) {   /* ধাপ ৪১ঞ */
            char *np;
            int64_t n;
            int r;
            size_t rest = strlen(path);
            if (depth >= SYMLOOP_MAX || (r = may_follow(dir, cur)) < 0) {   /* ৪২ঢ */
                vnode_unref(cur);
                vnode_unref(dir);
                return depth >= SYMLOOP_MAX ? -ELOOP : r;
            }
            np = (char *)kmalloc(VFS_PATH_MAX);
            if (!np) {
                vnode_unref(cur);
                vnode_unref(dir);
                return -ENOMEM;
            }
            n = cur->ops->read ? vop_read(cur, 0, np, VFS_PATH_MAX - 1) : -EINVAL;
            vnode_unref(cur);
            if (n <= 0 || (size_t)n + rest + 1 >= VFS_PATH_MAX) {
                kfree(np);
                vnode_unref(dir);
                return n < 0 ? (int)n : n == 0 ? -ENOENT : -ENAMETOOLONG;
            }
            np[n] = '\0';
            if (strlen(np) != (size_t)n) {           /* লেখার ভেতরে শূন্য বাইট — ভাঙা symlink */
                kfree(np);
                vnode_unref(dir);
                return -EIO;
            }
            memcpy(np + n, path, rest + 1);          /* বাকি পথ (শুরুতে '/') */
            if (np[0] == '/') {
                vnode_unref(dir);
                dir = root_mount->root;
                dirm = root_mount;
                vnode_ref(dir);
                mnt_switch(h, dirm);                 /* ধাপ ৪১স */
            }
            r = walk(dir, dirm, np, out, mnt_out, follow, depth + 1, h);
            kfree(np);
            return r;
        }
        vnode_unref(dir);
    }

    *out = cur;
    if (mnt_out) {
        *mnt_out = m;
    }
    return 0;
}

/* path → vnode (refcount বাড়ানো)। *mnt_out = যে mount-এর ভেতরে।
 * ধাপ ৪১ঞ: follow = ০ হলে শেষ অংশ symlink হলে সেটাই (lstat/readlink)
 * ধাপ ৪১স: *h = NULL (বা ধরা একটা lock, সেটা ছাড়া হতে পারে) দিয়ে ডাকা; পরে vnode-এর mount-এর lock ধরা থাকে */
static int resolve_ex(const char *path, struct vnode **out, struct mount **mnt_out, int follow, struct kmutex **h)
{
    if (!path || path[0] != '/') {
        return -EINVAL;
    }
    if (!root_mount) {
        return -ENOENT;
    }
    if (strnlen(path, VFS_PATH_MAX) >= VFS_PATH_MAX) {
        return -ENAMETOOLONG;
    }
    mnt_switch(h, root_mount);
    vnode_ref(root_mount->root);
    return walk(root_mount->root, root_mount, path, out, mnt_out, follow, 0, h);
}

static int resolve(const char *path, struct vnode **out, struct mount **mnt_out, struct kmutex **h)
{
    return resolve_ex(path, out, mnt_out, 1, h);
}

int vfs_split_path(const char *path, char *parent, size_t parent_size, char *name, size_t name_size)
{
    size_t len, end, start;

    if (!path || path[0] != '/') {
        return -EINVAL;
    }
    len = strnlen(path, VFS_PATH_MAX);
    if (len >= VFS_PATH_MAX) {
        return -ENAMETOOLONG;
    }
    end = len;
    while (end > 1 && path[end - 1] == '/') {
        end--;                            /* শেষের '/' বাদ */
    }
    start = end;
    while (start > 0 && path[start - 1] != '/') {
        start--;
    }
    if (end - start == 0) {
        return -EINVAL;                   /* "/" নিজে — শেষ অংশ নেই */
    }
    if (end - start >= name_size || end - start > VFS_NAME_MAX) {
        return -ENAMETOOLONG;
    }
    memcpy(name, path + start, end - start);
    name[end - start] = '\0';

    /* parent = start-এর আগের অংশ (শেষের '/' বাদে), খালি হলে "/" */
    {
        size_t plen = start;
        while (plen > 1 && path[plen - 1] == '/') {
            plen--;
        }
        if (plen == 0) {
            plen = 1;
        }
        if (plen >= parent_size) {
            return -ENAMETOOLONG;
        }
        memcpy(parent, path, plen);
        parent[plen] = '\0';
    }
    return 0;
}

/* parent ডিরেক্টরি ও শেষ নাম একসাথে */
static int resolve_parent(const char *path, struct vnode **dir, char *name, struct mount **mnt_out, struct kmutex **h)
{
    char parent[VFS_PATH_MAX];
    int err = vfs_split_path(path, parent, sizeof(parent), name, VFS_NAME_MAX + 1);
    if (err < 0) {
        return err;
    }
    if (!strcmp(name, ".") || !strcmp(name, "..")) {
        return -EINVAL;
    }
    err = resolve(parent, dir, mnt_out, h);
    if (err < 0) {
        return err;
    }
    if ((*dir)->type != VNODE_DIR) {
        vnode_unref(*dir);
        return -ENOTDIR;
    }
    return 0;
}

/* ---------- mount ---------- */

/* ধাপ ৪১স: mnt_mutex ধরে। fs->mount-এর সময় (বড় ডিস্কে পুরো যাচাই লম্বা হতে পারে) শুধু নতুন mount-এর নিজের lock ধরা —
 * বাকি ফাইলের কাজ চলে। যেখানে বসবে সেই ফোল্ডারের ref ধরা থাকে, শেষে তার lock-এ বসানো */
static int do_vfs_mount(const char *path, const char *fs_name, const void *arg)
{
    const struct filesystem *fs = find_fs(fs_name);
    struct mount *m;
    struct vnode *root = NULL, *covered = NULL;
    struct mount *parent_mount = NULL;
    struct kmutex *h = NULL;
    size_t i;
    int err;

    if (!fs) {
        return -ENODEV;
    }
    for (i = 0; i < mount_count && mounts[i].active; i++) { }
    if (i == mount_count && mount_count >= VFS_MAX_MOUNTS) {
        return -ENOMEM;
    }
    if (strnlen(path, VFS_PATH_MAX) >= VFS_PATH_MAX) {
        return -ENAMETOOLONG;
    }

    if (!strcmp(path, "/") && !root_mount) {
        covered = NULL;
    } else {
        err = resolve(path, &covered, &parent_mount, &h);
        if (err < 0) {
            mnt_done(&h);
            return err;
        }
        if (covered->type != VNODE_DIR) {
            err = -ENOTDIR;
        } else if (covered->covered_by) {
            err = -EBUSY;
        /* ধাপ ৩৭ম: resolve() mount point পেরিয়ে ভেতরের ফাইলসিস্টেমের root-এ পৌঁছায়, তাই "/mnt/usb"-এ
         * আগে থেকে কিছু থাকলে ওপরের পরীক্ষা ধরত না — দ্বিতীয় USB ডিস্ক প্রথমটার root-এর ওপর একই পথে
         * বসে যেত (দুটো "এক হয়ে যাওয়া")। এখন অন্য mount-এর root-এর ওপর mount নিষেধ (-EBUSY), ফলে
         * usbd পরের নাম (/mnt/usb2 ...) নেয়। "/"-এর root আগের মতোই (root_mount বাদ)। */
        } else if (parent_mount && parent_mount != root_mount && covered == parent_mount->root) {
            err = -EBUSY;
        }
        if (err < 0) vnode_unref(covered);
        mnt_done(&h);
        if (err < 0) return err;
    }

    m = &mounts[i];                       /* ধাপ ১৫ক: umount করা ঘর আবার */
    kmutex_lock(mlock(m));
    memset(m, 0, sizeof(*m));
    {
        static uint32_t next_dev = 1;
        m->dev = next_dev++;              /* ধাপ ৪১ঙ: আবার mount করলেও নতুন নম্বর (পুরোনো inode-এর সাথে না মেলে) */
    }
    strncpy(m->path, path, sizeof(m->path) - 1);
    if (arg && (!strcmp(fs->name, "ext2") || !strcmp(fs->name, "fat") ||
                !strcmp(fs->name, "ntfs") || !strcmp(fs->name, "exfat") ||   /* ধাপ ২৪গ */
                !strcmp(fs->name, "iso9660"))   /* ধাপ ৪১ল */) strncpy(m->source, (const char *)arg, sizeof(m->source) - 1);
    else strncpy(m->source, fs->name, sizeof(m->source) - 1);
    m->bdev = arg && strcmp(m->source, fs->name) ? block_find(m->source) : NULL;   /* ধাপ ৪১ঠ */
    m->fs = fs;
    m->everyone = (!strcmp(fs->name, "fat") || !strcmp(fs->name, "exfat")) && strcmp(path, "/boot") &&
                  !(m->bdev && !strncmp(m->bdev->part_type, "EFI", 3));   /* ধাপ ৪২ঢ */
    mounting = m;                         /* এখন থেকে vfs_dev_hold(m->bdev) এই lock-এ আসে (jcommit) */

    err = fs->mount(arg, &root);
    if (err < 0) {
        m->bdev = NULL;
        mounting = NULL;
        kmutex_unlock(mlock(m));
        vnode_unref(covered);
        return err;
    }
    m->root = root;
    m->covered = covered;                 /* covered-এর ref mount যতক্ষণ আছে ততক্ষণ থাকে */
    root->mount = m;
    root->parent = covered ? covered->parent : NULL;
    vnode_ref(root);
    m->base_ref = root->refcount;
    kmutex_unlock(mlock(m));

    if (covered) {
        mnt_switch(&h, parent_mount);
        if (covered->nlink == 0) {        /* এর মধ্যে ফোল্ডারটা কেউ মুছেছে */
            mnt_done(&h);
            kmutex_lock(mlock(m));
            if (m->fs->umount) (void)m->fs->umount(root);
            m->bdev = NULL;
            m->covered = NULL;
            mounting = NULL;
            kmutex_unlock(mlock(m));
            vnode_unref(covered);
            return -ENOENT;
        }
    }
    if (i == mount_count) mount_count++;
    m->active = 1;
    mounting = NULL;
    if (covered) {
        covered->covered_by = m;
        mnt_done(&h);
    } else {
        root_mount = m;
    }
    return 0;
}

/* ---------- file descriptor ---------- */

/* ধাপ ৪১ঠ: না-লেখা ডেটা হারানোর গণনা — ডিস্কের ফাইলে শুধু সেই ডিস্কের (পেনড্রাইভের ভুলে NVMe-র fsync ব্যর্থ নয়) */
static uint32_t err_seq_of(const struct vnode *vn, const struct mount *mnt)
{
    return vn && vn->type == VNODE_FILE && mnt && mnt->bdev ? block_dev_err_seq(mnt->bdev) : block_err_seq();
}

/* ধাপ ৩৪ঙ-৩: description-এর refs আর fd টেবিলের ঘর — BKL ছাড়া চলা read/write (pipe) এগুলো ছোঁয়,
 * তাই সব বদল এই ছোট lock-এ। ধাপ ৪১স: fd আর files[]-এর ঘর খোঁজা, FD_CLOEXEC আর description-এর flag-ও (আগে vfs_lock-এ)।
 * শেষ ref গেলে মুক্ত করা lock-এর বাইরে (file_put)। */
static spinlock_t fd_lock = SPINLOCK_INIT;

/* fd_lock ধরে */
static struct file *get_file(const struct vfs_fdtable *t, int fd)
{
    return fd < 0 || fd >= VFS_MAX_FDS ? NULL : t->fd[fd];
}

/* ---------- ধাপ ৪১ছ: ফাইল lock ----------
 * আগে fcntl(F_SETLK), flock(), lockf() কিছু না করেই "সফল" — দুই প্রসেস একসাথে একচেটিয়া lock পেত (ডেটাবেস নষ্ট হতে পারত)।
 * এখন একটা তালিকা: POSIX (fcntl/lockf) — মালিক প্রসেস, byte-range; ওই ফাইলের যেকোনো fd বন্ধে বা প্রসেস শেষে ছাড়ে। flock —
 * মালিক file description; শেষ fd বন্ধে ছাড়ে। দুই ধরন একে অন্যকে আটকায় না (Linux-এর মতো)। অপেক্ষা flk_gen-এর সারিতে। */
#define FLK_POSIX 0
#define FLK_FLOCK 1
#define FLK_RD    1
#define FLK_WR    2
struct flk {
    struct flk *next;
    const struct vnode *vn;
    const struct file *desc;                 /* flock */
    int pid, kind, type;
    uint64_t start, end;                     /* [start, end); end = UINT64_MAX = ফাইলের শেষ পর্যন্ত */
};
static struct flk *flk_list;
static spinlock_t flk_lock = SPINLOCK_INIT;
static volatile uint64_t flk_gen;

static void flk_free_list(struct flk *l)
{
    while (l) { struct flk *n = l->next; kfree(l); l = n; }
}

/* কোন lock ছাড়া হবে: desc থাকলে সেই description-এর flock; না থাকলে pid-এর POSIX (vn = NULL: সব ফাইলের) */
static void flk_release(const struct file *desc, int pid, const struct vnode *vn)
{
    struct flk **pp, *gone = NULL, *l;
    uint64_t fl;
    if (!flk_list) return;
    fl = spin_lock_irqsave(&flk_lock);
    for (pp = &flk_list; (l = *pp) != NULL; ) {
        int hit = desc ? (l->kind == FLK_FLOCK && l->desc == desc)
                       : (l->kind == FLK_POSIX && l->pid == pid && (!vn || l->vn == vn));
        if (hit) { *pp = l->next; l->next = gone; gone = l; }
        else pp = &l->next;
    }
    spin_unlock_irqrestore(&flk_lock, fl);
    if (gone) { flk_free_list(gone); sched_wq_wake(&flk_gen); }
}

static struct flk *flk_conflict(const struct vnode *vn, int kind, int pid, const struct file *desc,
                                int type, uint64_t s, uint64_t e)
{
    struct flk *l;
    for (l = flk_list; l; l = l->next) {
        if (l->vn != vn || l->kind != kind) continue;
        if (kind == FLK_POSIX) {
            if (l->pid == pid || l->end <= s || l->start >= e) continue;
        } else if (l->desc == desc) {
            continue;
        }
        if (type == FLK_WR || l->type == FLK_WR) return l;
    }
    return NULL;
}

/* flk_lock ধরে: নিজের POSIX lock-গুলো [s, e)-র জন্য কাটা (ভেতরেরগুলো মোছা, দুই পাশে ছোট, মাঝখানে হলে দুই ভাগ) */
static void flk_cut_own(const struct vnode *vn, int pid, uint64_t s, uint64_t e, struct flk **spare, struct flk **gone)
{
    struct flk **pp, *l;
    for (pp = &flk_list; (l = *pp) != NULL; ) {
        if (l->kind != FLK_POSIX || l->vn != vn || l->pid != pid || l->end <= s || l->start >= e) { pp = &l->next; continue; }
        if (l->start >= s && l->end <= e) {
            *pp = l->next; l->next = *gone; *gone = l;
            continue;
        }
        if (l->start < s && l->end > e && *spare) {
            struct flk *r = *spare;
            *spare = NULL;
            *r = *l;
            r->start = e;
            r->next = l->next;
            l->next = r;
            l->end = s;
            pp = &r->next;
            continue;
        }
        if (l->start < s) l->end = s;
        else l->start = e;
        pp = &l->next;
    }
}

/* kind POSIX: type ০ = ছাড়া; flock: একই description-এর আগেরটা বদলায়। wait = ০ হলে পাওয়া না গেলে -EAGAIN */
static int flk_set(const struct vnode *vn, int kind, int pid, const struct file *desc, int type,
                   uint64_t s, uint64_t e, int wait)
{
    for (;;) {
        struct flk *nw = type ? (struct flk *)kzalloc(sizeof(*nw)) : NULL;
        struct flk *spare = kind == FLK_POSIX ? (struct flk *)kzalloc(sizeof(*spare)) : NULL, *gone = NULL;
        uint64_t seen = flk_gen, fl;
        int changed = 0;
        if ((type && !nw) || (kind == FLK_POSIX && !spare)) { kfree(nw); kfree(spare); return -ENOMEM; }
        fl = spin_lock_irqsave(&flk_lock);
        if (!type || !flk_conflict(vn, kind, pid, desc, type, s, e)) {
            if (kind == FLK_POSIX) {
                flk_cut_own(vn, pid, s, e, &spare, &gone);
            } else {
                struct flk **pp, *l;
                for (pp = &flk_list; (l = *pp) != NULL; pp = &l->next) {
                    if (l->kind == FLK_FLOCK && l->desc == desc && l->vn == vn) { *pp = l->next; l->next = gone; gone = l; break; }
                }
            }
            if (nw) {
                nw->vn = vn; nw->desc = desc; nw->pid = pid; nw->kind = kind; nw->type = type;
                nw->start = s; nw->end = e;
                nw->next = flk_list;
                flk_list = nw;
                nw = NULL;
            }
            changed = 1;
        }
        spin_unlock_irqrestore(&flk_lock, fl);
        kfree(nw);
        kfree(spare);
        if (changed) {
            if (gone) flk_free_list(gone);
            sched_wq_wake(&flk_gen);                 /* ছাড়া বা ছোট হলো — অপেক্ষমাণরা আবার দেখুক */
            return 0;
        }
        if (!wait) return -EAGAIN;
        if (sched_should_abort()) return -EINTR;
        sched_wq_wait(&flk_gen, seen, 200);
        cpu_sti();
    }
}

static int file_hint;                        /* ধাপ ৪১স: এর আগের files[] ঘরগুলো ভরা (fd_lock) */

/* একটা ref ছাড়া; শেষটা হলে description মুক্ত। ধাপ ৪১স: কোনো mount-এর lock না ধরে ডাকা (বা এই ফাইলের নিজেরটা ধরে) —
 * vnode ছাড়া নিজের lock-এ। ডিভাইস, pipe, socket-এর শেষ ref আগের মতোই BKL-এর ভেতরে */
static void file_put(struct file *f)
{
    uint64_t fl;
    struct kmutex *l;
    int last, bkl;
    if (!f) return;
    fl = spin_lock_irqsave(&fd_lock);
    last = --f->refs <= 0;
    spin_unlock_irqrestore(&fd_lock, fl);
    if (!last) return;
    bkl = !sched_bkl_held() && (f->nwatch || (f->vn && f->vn->type != VNODE_FILE && f->vn->type != VNODE_DIR));
    if (bkl) sched_bkl_enter();
    if (f->nwatch) epoll_file_gone(f);       /* ধাপ ৪০জ: বন্ধ হওয়া fd epoll থেকে নিজেই সরে (Linux-এর মতো) */
    flk_release(f, 0, NULL);                 /* ধাপ ৪১ছ: এই description-এর flock */
    kfree(f->dirpath);                       /* ধাপ ৪১ছ */
    if (f->vn) {
        l = vfs_vn_hold(f->vn);
        vnode_unref(f->vn);
        kmutex_unlock(l);
    }
    if (bkl) sched_bkl_exit();
    fl = spin_lock_irqsave(&fd_lock);        /* ঘরটা সবশেষে খালি — তার আগে কেউ নিতে পারে না */
    memset(f, 0, sizeof(*f));
    if (f - files < file_hint) file_hint = (int)(f - files);
    spin_unlock_irqrestore(&fd_lock, fl);
}

/* ধাপ ৩৪ঙ-২/৩: fd টেবিলের একটা ঘর বদলানো (আগেরটা ফেরত — ডাকা জায়গা file_put করে) */
static struct file *fd_set(struct vfs_fdtable *t, int fd, struct file *f)
{
    uint64_t fl = spin_lock_irqsave(&fd_lock);
    struct file *old = t->fd[fd];
    t->fd[fd] = f;
    CLOEXEC_OFF(t, fd);                      /* ধাপ ৪০গ: নতুন/বন্ধ ঘর — FD_CLOEXEC নেই (dup2-ও তাই, POSIX) */
    if (f) f->refs++;
    spin_unlock_irqrestore(&fd_lock, fl);
    return old;
}

/* from বা তার পরের সবচেয়ে ছোট খালি fd; না থাকলে -EMFILE (fd_lock ধরে ডাকা) */
static int free_fd(const struct vfs_fdtable *t, int from)
{
    int fd;
    for (fd = from; fd < VFS_MAX_FDS && t->fd[fd]; fd++) {
    }
    return fd < VFS_MAX_FDS ? fd : -EMFILE;
}

/* f-কে from বা তার পরের প্রথম খালি fd-তে বসানো (নিজের ref নেয়) — খোঁজা আর বসানো এক lock-এ (ধাপ ৪১স) */
static int fd_install(struct file *f, int from, int cloexec)
{
    struct vfs_fdtable *t = cur_fdt();
    uint64_t fl = spin_lock_irqsave(&fd_lock);
    int fd = free_fd(t, from);
    if (fd >= 0) {
        t->fd[fd] = f;
        f->refs++;
        if (cloexec) CLOEXEC_ON(t, fd);
        else CLOEXEC_OFF(t, fd);
    }
    spin_unlock_irqrestore(&fd_lock, fl);
    return fd;
}

/* নতুন description বানিয়ে চলমান টেবিলের সবচেয়ে ছোট খালি fd-তে বসানো। সফল হলে vn-এর ref আর dirpath (kmalloc) এর হাতে */
static int install_file(int flags, struct vnode *vn, struct mount *mnt, char *dirpath)
{
    struct vfs_fdtable *t = cur_fdt();
    uint32_t seq = err_seq_of(vn, mnt);      /* ধাপ ৪১জ (৪১ঠ: নিজের ডিস্কের) */
    uint64_t fl = spin_lock_irqsave(&fd_lock);   /* ধাপ ৩৪ঙ-৩ */
    int fd = free_fd(t, 0), i;

    if (fd >= 0) {
        for (i = file_hint; i < VFS_MAX_FILES && files[i].used; i++) { }
        file_hint = i;
        if (i == VFS_MAX_FILES) {
            fd = -ENFILE;
        } else {
            struct file *f = &files[i];
            f->used = 1;
            f->refs = 1;
            f->flags = flags;
            f->offset = 0;
            f->vn = vn;
            f->mnt = mnt;
            f->nwatch = 0;                   /* ধাপ ৪০জ */
            f->errseq = seq;
            f->dirpath = dirpath;
            t->fd[fd] = f;
            CLOEXEC_OFF(t, fd);              /* ধাপ ৪০গ */
            if (flags & O_CLOEXEC) {         /* ধাপ ৪০গ: open(O_CLOEXEC) ইত্যাদি — description-এ নয়, fd-এ */
                CLOEXEC_ON(t, fd);
                f->flags = flags & ~O_CLOEXEC;
            }
        }
    }
    spin_unlock_irqrestore(&fd_lock, fl);
    return fd;
}

int vfs_open_count(void)
{
    int i, n = 0;
    for (i = 0; i < VFS_MAX_FILES; i++) {
        n += files[i].used;
    }
    return n;
}

/* ---------- fd টেবিল (ধাপ ৬) ---------- */

void vfs_set_fdtable_hook(struct vfs_fdtable *(*hook)(void))
{
    fdt_hook = hook;
}

struct vfs_fdtable *vfs_fdtable_create(void)
{
    struct vfs_fdtable *t = (struct vfs_fdtable *)kmalloc(sizeof(*t));
    if (t) {
        memset(t, 0, sizeof(*t));
    }
    return t;
}

struct vfs_fdtable *vfs_fdtable_clone(void)
{
    struct vfs_fdtable *src, *t = vfs_fdtable_create();
    int i;
    if (!t) {
        return NULL;
    }
    src = cur_fdt();
    {
        uint64_t fl = spin_lock_irqsave(&fd_lock);   /* ধাপ ৩৪ঙ-৩ */
        for (i = 0; i < VFS_MAX_FDS; i++) {
            if (src->fd[i]) {
                t->fd[i] = src->fd[i];
                t->fd[i]->refs++;
            }
        }
        memcpy(t->cloexec, src->cloexec, sizeof(t->cloexec));   /* ধাপ ৪০গ: fork-এ FD_CLOEXEC থাকে */
        spin_unlock_irqrestore(&fd_lock, fl);
    }
    return t;
}

void vfs_fdtable_destroy(struct vfs_fdtable *t)
{
    int i;
    if (!t) {
        return;
    }
    if (proc_current()) flk_release(NULL, proc_current()->pid, NULL);    /* ধাপ ৪১ছ: প্রসেস শেষ — তার সব POSIX lock */
    for (i = 0; i < VFS_MAX_FDS; i++) {
        if (t->fd[i]) {
            file_put(fd_set(t, i, NULL));        /* ধাপ ৩৪ঙ-৩: আগে ঘর খালি, তারপর ছাড়া */
        }
    }
    kfree(t);
}

int vfs_fdtable_used(const struct vfs_fdtable *t)
{
    int i, n = 0;
    if (!t) {
        t = &kernel_fdt;
    }
    for (i = 0; i < VFS_MAX_FDS; i++) {
        n += t->fd[i] != NULL;
    }
    return n;
}

int vfs_dup(int oldfd)
{
    return vfs_dup_from(oldfd, 0, 0);
}

/* ধাপ ৪০ছ: fcntl(F_DUPFD/F_DUPFD_CLOEXEC)-ও এটা দিয়ে (আগে সেখানে dup করে করে খোঁজা হতো, সর্বোচ্চ ৬৪ বার) */
int vfs_dup_from(int oldfd, int min, int cloexec)
{
    struct file *f = vfs_file_grab(oldfd);
    int fd;

    if (!f) {
        return -EBADF;
    }
    fd = min < 0 || min >= VFS_MAX_FDS ? -EINVAL : fd_install(f, min, cloexec);
    file_put(f);
    return fd;
}

int vfs_dup2(int oldfd, int newfd)
{
    struct vfs_fdtable *t = cur_fdt();
    struct file *f, *old = NULL;
    uint64_t fl;

    if (newfd < 0 || newfd >= VFS_MAX_FDS) {
        return -EBADF;
    }
    fl = spin_lock_irqsave(&fd_lock);
    f = get_file(t, oldfd);
    if (f && oldfd != newfd) {                   /* ধাপ ৩৪ঙ-৩: আগে নতুনটা বসিয়ে, তারপর পুরোনোটা ছাড়া */
        old = t->fd[newfd];
        t->fd[newfd] = f;
        f->refs++;
        CLOEXEC_OFF(t, newfd);                   /* ধাপ ৪০গ: POSIX */
    }
    spin_unlock_irqrestore(&fd_lock, fl);
    file_put(old);
    return f ? newfd : -EBADF;
}

/* ধাপ ৪০ঝ: অনুমতির বিট বদলানো; ফাইলসিস্টেমে মোড না থাকলে (setmode NULL) আগের মতো চুপচাপ সফল */
static int chmod_vn(struct vnode *vn, uint32_t mode)
{
    if (vn->flags & VN_IMMUTABLE) return -EPERM;
    if (!vn->ops || !vn->ops->setmode) return 0;
    return vop_setmode(vn, mode & 07777);
}

/* ---------- ধাপ ৪২ড: মালিক ---------- */

#define RDT_MAX 8
static struct { const struct vnode_ops *ops; vfs_setowner_t fn; } owner_tab[RDT_MAX];
static volatile int n_owner;

void vfs_setowner_ops(const struct vnode_ops *ops, vfs_setowner_t fn)
{
    uint64_t fl = spin_lock_irqsave(&nobkl_ops_lock);
    int i;
    for (i = 0; i < n_owner; i++) if (owner_tab[i].ops == ops) break;
    if (i == n_owner && n_owner < RDT_MAX) {
        owner_tab[i].ops = ops;
        owner_tab[i].fn = fn;
        compiler_barrier();
        n_owner++;
    }
    spin_unlock_irqrestore(&nobkl_ops_lock, fl);
}

void vfs_new_owner(struct vnode *vn)
{
    struct process *p = proc_current();
    vn->uid = p ? p->cred.euid : 0;
    vn->gid = p ? p->cred.egid : 0;
}

static uint32_t cur_umask(void)
{
    struct process *p = proc_current();
    return p ? p->cred.umask : 022;
}

/* ধাপ ৪২ঢ: মালিক বদলায় শুধু root; ফাইলের মালিক নিজের আরেকটা গ্রুপ বসাতে পারে */
static int chown_vn(struct vnode *vn, uint32_t uid, uint32_t gid)
{
    int i, r, t;
    if (vn->flags & VN_IMMUTABLE) return -EPERM;
    if (uid == VFS_KEEP_ID) uid = vn->uid;
    if (gid == VFS_KEEP_ID) gid = vn->gid;
    if (!cred_is_root() && !(is_owner(vn) && uid == vn->uid && (gid == vn->gid || cred_in_group(gid)))) return -EPERM;
    for (i = 0; i < n_owner; i++) if (owner_tab[i].ops == vn->ops) break;
    if (i < n_owner) {
        t = vop_enter(vn);
        r = owner_tab[i].fn(vn, uid, gid);
        VOP_END(t);
        /* Linux-এর মতো: মালিক বদলালে setuid/setgid বিট থাকে না */
        if (r == 0 && vn->type == VNODE_FILE && (vn->mode & 06000) && vn->ops->setmode)
            r = vop_setmode(vn, vn->mode & 01777);
        return r;
    }
    if (vn->type != VNODE_FILE && vn->type != VNODE_DIR && vn->type != VNODE_SYMLINK) {
        vn->uid = uid;                           /* ডিভাইস, pipe, socket: শুধু মেমোরিতে */
        vn->gid = gid;
        return 0;
    }
    return uid == vn->uid && gid == vn->gid ? 0 : -EPERM;   /* FAT, exFAT, NTFS, ISO: মালিক রাখার জায়গা নেই */
}

static int do_vfs_open(const char *path, int flags, int mode, struct kmutex **h)
{
    struct vnode *vn = NULL;
    struct mount *mnt = NULL;
    char *dirpath = NULL;
    int err, fd, acc = flags & O_ACCMODE, created = 0, tries;

    for (tries = 0; ; tries++) {
        struct vnode *dir;
        char name[VFS_NAME_MAX + 1];
        err = resolve(path, &vn, &mnt, h);
        if (err != -ENOENT || !(flags & O_CREAT)) break;
        err = resolve_parent(path, &dir, name, &mnt, h);
        if (err < 0) {
            return err;
        }
        if (!dir->ops->create) {
            vnode_unref(dir);
            return -EROFS;
        }
        err = may(dir, MAY_W | MAY_X);           /* ধাপ ৪২ঢ */
        if (err < 0) {
            vnode_unref(dir);
            return err;
        }
        err = vop_create(dir, name, VNODE_FILE, &vn);
        vnode_unref(dir);
        if (err == -EEXIST && !(flags & O_EXCL) && tries < 3) continue;   /* ধাপ ৪১স: দুই খোঁজার মাঝে অন্য কেউ বানিয়েছে */
        if (err < 0) {
            return err;
        }
        if (!vn->mount) vn->mount = mnt;         /* ধাপ ৪১স: আগে পাথ ধরে আবার খোঁজা হতো (শুধু mount-এর জন্য) */
        created = 1;
        break;
    }
    if (err < 0) {
        return err;
    }
    if (!created && (flags & O_CREAT) && (flags & O_EXCL)) {
        vnode_unref(vn);
        return -EEXIST;
    }

    if ((flags & O_DIRECTORY) && vn->type != VNODE_DIR) {
        vnode_unref(vn);
        return -ENOTDIR;
    }
    if (vn->type == VNODE_DIR && acc != O_RDONLY) {
        vnode_unref(vn);
        return -EISDIR;
    }
    if (!created) {                              /* ধাপ ৪২ঢ: নিজে এইমাত্র বানানো ফাইলে mode যা-ই হোক লেখা যায় (Linux) */
        err = may(vn, (acc != O_WRONLY ? MAY_R : 0) | (acc != O_RDONLY ? MAY_W : 0));
        if (err < 0) {
            vnode_unref(vn);
            return err;
        }
    }
    /* ধাপ ১৯ছ: immutable ফাইলে লেখা বা খালি করা নয় (পড়া চলে) */
    if ((vn->flags & VN_IMMUTABLE) && (acc != O_RDONLY || (flags & O_TRUNC))) {
        vnode_unref(vn);
        return -EPERM;
    }
    if ((flags & O_TRUNC) && vn->type == VNODE_FILE && acc != O_RDONLY) {
        if (!vn->ops->truncate) {
            vnode_unref(vn);
            return -EROFS;
        }
        err = vop_truncate(vn, 0);
        if (err < 0) {
            vnode_unref(vn);
            return err;
        }
    }

    /* ধাপ ৪০ঝ: নতুন ফাইলে open-এর mode (ধাপ ৪২ড: প্রসেসের umask; আগে সবসময় 022); mode 0 (ভুলে না দেওয়া) = আগের 0644 */
    if (created && mode > 0) chmod_vn(vn, (uint32_t)mode & 0777 & ~cur_umask());
    if (vn->type == VNODE_DIR) {                 /* ধাপ ৪১ছ: fchdir পরে এই পথে যায় */
        size_t n = strnlen(path, VFS_PATH_MAX - 1);
        if ((dirpath = (char *)kmalloc(n + 1)) != NULL) {
            memcpy(dirpath, path, n);
            dirpath[n] = 0;
        }
    }
    fd = install_file(flags, vn, mnt, dirpath);
    if (fd < 0) {
        kfree(dirpath);
        vnode_unref(vn);
    }
    return fd;
}

int vfs_close(int fd)
{
    struct file *f = fd < 0 || fd >= VFS_MAX_FDS ? NULL : fd_set(cur_fdt(), fd, NULL);   /* ধাপ ৩৪ঙ-৩ */
    if (!f) {
        return -EBADF;
    }
    if (proc_current()) flk_release(NULL, proc_current()->pid, f->vn);   /* ধাপ ৪১ছ: POSIX — যেকোনো fd বন্ধে (POSIX নিয়ম) */
    file_put(f);
    return 0;
}

/* ধাপ ২৫গ: ডিভাইস, pipe আর socket-এর fd — vfs_lock একেবারে না নিয়ে।
 * কেন: বড় ফাইল কপির সময় লেখক vfs_lock ধরে পেন ড্রাইভে লেখে (একটা কমান্ডই কখনো ২-৩
 * সেকেন্ড); তখন rozwm /dev/mouse পড়তে বা poll() করতে গিয়ে ঐ lock-এর জন্য দাঁড়িয়ে থাকত —
 * কার্সর আর ডেস্কটপ থেমে যেত। fd টেবিল দেখা আর refs বাড়ানো fd_lock-এ একসাথে (৩৪ঙ-৩)। */
static int stream_vnode(const struct vnode *vn)
{
    return vn && (vn->type == VNODE_CHARDEV || vn->type == VNODE_SOCKET || vn->type == VNODE_FIFO);
}

/* ধাপ ৪১স: fd-এর description (ref ধরে) আর তার mount-এর lock; শেষে file_unlock। NULL = এমন fd নেই */
static struct file *file_lock(int fd, struct kmutex **l)
{
    struct file *f = vfs_file_grab(fd);
    if (f) *l = vfs_vn_hold(f->vn);
    return f;
}

static void file_unlock(struct file *f, struct kmutex *l)
{
    kmutex_unlock(l);
    file_put(f);
}

/* ---------- ধাপ ৪০ছ: SCM_RIGHTS (net/unix.c, syscall/sys_net.c) ---------- */

struct file *vfs_file_get(int fd) { return vfs_file_grab(fd); }

int vfs_file_install(struct file *f, int cloexec) { return fd_install(f, 0, cloexec); }

void vfs_file_drop(struct file *f)
{
    file_put(f);
}

/* ---------- ধাপ ৪০জ: epoll-এর জন্য ---------- */

int vfs_file_tryref(struct file *f)
{
    uint64_t fl = spin_lock_irqsave(&fd_lock);
    int ok = f->refs > 0;
    if (ok) f->refs++;
    spin_unlock_irqrestore(&fd_lock, fl);
    return ok;
}

struct file *vfs_file_grab(int fd)
{
    struct vfs_fdtable *t = cur_fdt();
    struct file *f;
    uint64_t fl;
    if (fd < 0 || fd >= VFS_MAX_FDS) return NULL;
    fl = spin_lock_irqsave(&fd_lock);
    f = get_file(t, fd);
    if (f && f->refs > 0) f->refs++;
    else f = NULL;
    spin_unlock_irqrestore(&fd_lock, fl);
    return f;
}

struct vnode *vfs_file_vnode(struct file *f) { return f->vn; }

void vfs_file_watch(struct file *f, int delta)
{
    atomic_fetch_add32(&f->nwatch, (uint32_t)delta);
}

/* খোলার মোডের বাইরের ঘটনা বাদ (শুধু-পড়ার fd-এ POLLOUT নয়) */
int vfs_file_poll(struct file *f, int events)
{
    struct vnode *vn = f->vn;
    int acc = f->flags & O_ACCMODE;
    int r = (vn->ops && vn->ops->poll) ? vop_poll(vn, events) : (VFS_POLLIN | VFS_POLLOUT);
    if (acc == O_WRONLY) r &= ~VFS_POLLIN;
    if (acc == O_RDONLY) r &= ~VFS_POLLOUT;
    return r;
}

/* EPOLLET: পড়া/লেখা পুরোটা হয়নি (EAGAIN বা কম) = যা ছিল শেষ — এর পরে আবার তৈরি হলে সেটা নতুন ঘটনা */
static void note_short(struct vnode *vn, int reading, int64_t n, size_t len)
{
    if (n == -EAGAIN || (n >= 0 && (size_t)n < len)) atomic_inc32(reading ? &vn->rseq : &vn->wseq);
}

/* ধাপ ৩৪ঙ-৩: fd থেকে stream description (ডিভাইস/pipe/socket) ধরে রাখা — refs বাড়ানো lock-এ।
 * fifo_only = BKL ছাড়া (শুধু নিজের lock-ওয়ালা: pipe, ৩৪ঙ-৩খ থেকে unix socket)। না মিললে NULL। */
static struct file *file_grab_stream(int fd, int fifo_only)
{
    struct vfs_fdtable *t = cur_fdt();
    struct file *f = NULL;
    uint64_t fl;
    if (fd < 0 || fd >= VFS_MAX_FDS) return NULL;
    fl = spin_lock_irqsave(&fd_lock);
    f = t->fd[fd];
    if (f && f->refs > 0 && stream_vnode(f->vn) &&
        (!fifo_only || f->vn->type == VNODE_FIFO || f->vn->type == VNODE_SOCKET || (f->vn->flags & VN_NOBKL) ||
         unix_is_vnode(f->vn))) f->refs++;   /* ৩৪ঙ-৫: socket-ও (net_lock) */
    else f = NULL;
    spin_unlock_irqrestore(&fd_lock, fl);
    return f;
}

/* ধাপ ৩৬ঢ: O_NONBLOCK — pipe/socket/ডিভাইস এখনই তৈরি না থাকলে অপেক্ষা নয় (-EAGAIN)।
 * আগে fcntl(F_SETFL)-এর O_NONBLOCK উপেক্ষা হতো — read আটকে থাকত (rozinstall জানালার অগ্রগতি আঁকা হতো না)।
 * vnode-এর poll না থাকলে আগের মতো (অপেক্ষা)। */
static int would_block(struct file *f, int reading)
{
    struct vnode *vn = f->vn;
    int want = reading ? VFS_POLLIN : VFS_POLLOUT, r;
    if (!(f->flags & O_NONBLOCK)) return 0;
    if (vn->type != VNODE_FIFO && vn->type != VNODE_SOCKET && vn->type != VNODE_CHARDEV) return 0;
    if (!vn->ops || !vn->ops->poll) return 0;
    if (eventfd_is_vnode(vn)) return 0;                              /* ধাপ ৪০জ: নিজে -EAGAIN দেয় (আগে মাপ দেখে -EINVAL) */
    if (vn->type == VNODE_SOCKET && sock_vn_is_inet(vn)) return 0;   /* socket.c নিজে -EAGAIN দেয় (s->nonblock);
                                                                     * এখানে poll করলে net_lock ব্যস্ত হলে ভুল EAGAIN */
    r = vop_poll(vn, want);
    return !(r & (want | VFS_POLLHUP | VFS_POLLERR));
}

/* ---------- ধাপ ৪১ঠ: ডিস্কের অপেক্ষা lock-এর বাইরে (ধাপ ৪১স: ফাইলের mount-এর lock) ----------
 * আগে একটা ফাইলের পড়া/লেখা ডিস্কের পুরো সময়টা vfs_lock ধরে রাখত — ধীর পেনড্রাইভে কপি চললে অন্য ডিস্কের ফাইলও থেমে
 * থাকত। এখন আসল পড়া/লেখার আগে lock ছেড়ে: পড়ায় — ওই অংশ block cache-এ আনা (তারপর lock ধরে পড়া মানে শুধু RAM থেকে
 * কপি); লেখায় — ডিস্কে বেশি জমে থাকলে কমার অপেক্ষা। মাঝে ফাইল বদলালে ক্ষতি নেই: আসল কাজ আগের মতোই lock ধরে হয়।
 * শর্ত: l (mount-এর lock) ধরা, গভীরতা ১; f-এর ref ডাকা জায়গার (file_lock)। মাঝে lock ছাড়া হতে পারে, তাই off পরে দেখা। */
static struct block_device *file_bdev(const struct file *f)
{
    return f->vn->type == VNODE_FILE && f->mnt ? f->mnt->bdev : NULL;
}

static void wait_unlocked(struct file *f, struct kmutex *l, int reading, uint64_t off, size_t len)
{
    struct block_device *bd = file_bdev(f);
    uint64_t doff = 0;
    int64_t n = 0;
    unsigned depth;
    int i;
    if (!bd || !len || l->depth != 1 || !sched_can_sleep()) return;
    if (reading) {
        if (off >= f->vn->size) return;
        for (i = 0; i < n_map_ops; i++) {
            if (map_ops[i].ops == f->vn->ops) { n = map_ops[i].fn(f->vn, off, len, &doff); break; }
        }
        if (n <= 0 || block_range_cached(bd, doff, (size_t)n)) return;
    } else if (!block_must_wait(bd, len)) return;
    depth = kmutex_release_all(l);
    if (reading) block_prefetch(bd, doff, (size_t)n);
    else block_throttle(bd, len);
    kmutex_relock(l, depth);
}

/* ধাপ ৪৩ক: wait_unlocked-এর মতোই, কিন্তু fcache-এর জন্য (খোলা file নেই, শুধু vnode): ফাইলের [off, off+len) অংশ block cache-এ আনা,
 * ডিস্কের অপেক্ষার সময় l (vfs_vn_hold-এর) ছাড়া। l ধরে ডাকা, গভীরতা ১, vn-এর ref ডাকা জায়গার; ফেরার সময় l আবার ধরা।
 * মাঝে ফাইল বদলাতে পারে, তাই ডাকা জায়গা তারপর নিজের শর্তগুলো আবার দেখে। */
void vfs_vn_prefetch(const struct vnode *vn, uint64_t off, uint64_t len, struct kmutex *l)
{
    struct block_device *bd = vn->type == VNODE_FILE && vn->mount ? vn->mount->bdev : NULL;
    vfs_map_t fn = NULL;
    int i;
    if (!bd || l->depth != 1 || !sched_can_sleep()) return;
    for (i = 0; i < n_map_ops; i++) if (map_ops[i].ops == vn->ops) fn = map_ops[i].fn;
    while (fn && len && off < vn->size) {
        uint64_t doff = 0;
        int64_t n = fn((struct vnode *)vn, off, (size_t)len, &doff);
        if (n <= 0) return;                      /* ফাঁকা অংশ বা ভুল: আসল পড়া সামলাবে */
        if ((uint64_t)n > len) n = (int64_t)len;
        if (!block_range_cached(bd, doff, (size_t)n)) {
            unsigned depth = kmutex_release_all(l);
            block_prefetch(bd, doff, (size_t)n);
            kmutex_relock(l, depth);
        }
        off += (uint64_t)n;
        len -= (uint64_t)n;
    }
}

/* ধাপ ৪২ঝ: সাধারণ ফাইল পড়া, কপির সময় mount-এর lock ছাড়া। l ধরে ডাকা; pos = &f->offset (read) বা NULL (pread, off থেকে)।
 * ফেরত SHARE_NO = এভাবে হলো না, l এখনো ধরা, আগের পথে চলো (ফাঁকা অংশ, atime লেখার সময়, MAP_SHARED ম্যাপ, ফাইলের শেষ, ভুল);
 * নইলে পড়ার ফল, l ছাড়া।
 * f->offset lock ধরেই এগোয় — একই description-এ দুই থ্রেড পড়লে দুজন আলাদা অংশ পায়, আগের মতোই। */
#define SHARE_NO   INT64_MIN
#define SHARE_RUNS 8
static int64_t shared_read(struct file *f, struct kmutex *l, uint64_t *pos, uint64_t off, void *buf, size_t len)
{
    struct { uint64_t at; size_t n; } run[SHARE_RUNS];
    struct vnode *vn = f->vn;
    struct block_device *bd = file_bdev(f);
    vfs_map_t fn = NULL;
    int i, k, tries, err;
    if (one_lock || !bd || !len || l->depth != 1 || !sched_can_sleep()) return SHARE_NO;
    for (i = 0; i < n_share_ops; i++) if (share_ops[i].ops == vn->ops) fn = share_ops[i].fn;
    if (!fn) return SHARE_NO;
    for (tries = 0; tries < 3; tries++) {
        size_t want = len, d = 0;
        if (pos) off = *pos;
        if (vn->fmap || off >= vn->size) return SHARE_NO;
        if (want > vn->size - off) want = (size_t)(vn->size - off);
        for (k = 0; d < want; k++) {
            int64_t n = k < SHARE_RUNS ? fn(vn, off + d, want - d, &run[k].at) : 0;
            if (n <= 0) return SHARE_NO;
            run[k].n = (size_t)n;
            d += (size_t)n;
        }
        if (pos) *pos = off + want;
        atomic_inc32(&vn->readers);
        kmutex_unlock(l);
        for (i = 0, d = 0, err = 0; i < k && !err; i++) {
            err = block_read_cached(bd, run[i].at, (uint8_t *)buf + d, run[i].n);
            d += run[i].n;
        }
        share_done(vn);
        if (!err) {
            rw_told(vn);
            return (int64_t)want;
        }
        if (err == -EAGAIN) for (i = 0; i < k; i++) block_prefetch(bd, run[i].at, run[i].n);   /* কোনো lock বা গোনা ছাড়া */
        kmutex_lock(l);
        if (pos && *pos != off + want) {                 /* এর মধ্যে আরেকজন এগিয়েছে (বা seek) — আমাদের অংশ off-এই */
            int64_t n = vop_read(vn, off, buf, want);
            kmutex_unlock(l);
            return n;
        }
        if (pos) *pos = off;
        if (err != -EAGAIN) break;
    }
    return SHARE_NO;
}

/* ধাপ ৪১ঠ: লেখা এখন পেছনে হয়, তাই ডিস্কের ভুল পরের write()-এ (বা fsync-এ) একবার -EIO হয়ে আসে */
static int write_lost(struct file *f)
{
    struct block_device *bd = file_bdev(f);
    uint32_t cur;
    if (!bd || (cur = block_dev_err_seq(bd)) == f->errseq) return 0;
    f->errseq = cur;
    return 1;
}

/* ডিভাইস পড়া/লেখা lock ছাড়া (ফাইল-description ধরে রেখে), বাকি সব lock-এর ভেতরে */
static int64_t do_rw(int fd, void *rbuf, const void *wbuf, size_t len)
{
    struct file *f;
    struct vnode *vn;
    uint64_t off;
    int64_t n;
    struct kmutex *l;

    int nobkl = !sched_bkl_held();           /* ধাপ ৩৪ঙ-৩: BKL ছাড়া এলে শুধু pipe */
    f = file_grab_stream(fd, nobkl);         /* ধাপ ২৫গ: দ্রুত পথ */
    if (f) {
        int acc = f->flags & O_ACCMODE;
        vn = f->vn;
        if (rbuf ? (acc == O_WRONLY || !vn->ops->read) : (acc == O_RDONLY || !vn->ops->write || (vn->flags & VN_IMMUTABLE))) {
            file_put(f);
            goto slow;                           /* ভুলের ফেরত মান আগের পথেই */
        }
        off = f->offset;
        if (would_block(f, rbuf != NULL)) { note_short(vn, rbuf != NULL, -EAGAIN, len); rw_told(vn); file_put(f); return -EAGAIN; }   /* ধাপ ৩৬ঢ */
        n = rbuf ? vop_read(vn, off, rbuf, len) : vop_write(vn, off, wbuf, len);
        note_short(vn, rbuf != NULL, n, len);    /* ধাপ ৪০জ */
        if (n > 0 && vn->type == VNODE_CHARDEV) f->offset = off + (uint64_t)n;
        file_put(f);
        return n;
    }
slow:
    /* ধাপ ৩৪ঙ-৪: BKL ছাড়া এলেও এখানে — mount-এর lock-এর ভেতরে ফাইলসিস্টেম চলে, ডিভাইস/socket-এর op vop_*-এ
     * নিজেই BKL নেয় (৩৪ঙ-৩-এ এখানে পুরোটাই BKL নিয়ে আবার ডাকা হতো) */
    (void)nobkl;
    f = file_lock(fd, &l);                       /* অন্য থ্রেড close করলেও description থাকে */
    if (!f) {
        return -EBADF;
    }
    vn = f->vn;
    n = 0;
    if (rbuf) {
        if ((f->flags & O_ACCMODE) == O_WRONLY) n = -EBADF;
        else if (vn->type == VNODE_DIR)         n = -EISDIR;
        else if (!vn->ops->read)                n = -EINVAL;
    } else {
        if ((f->flags & O_ACCMODE) == O_RDONLY) n = -EBADF;
        else if (!vn->ops->write)               n = -EROFS;
        else if (vn->flags & VN_IMMUTABLE)      n = -EPERM;   /* ধাপ ১৯ছ */
        else if (write_lost(f))                 n = -EIO;     /* ধাপ ৪১ঠ */
    }
    if (n < 0) {
        file_unlock(f, l);
        return n;
    }
    if (stream_vnode(vn)) {                      /* ডিভাইস, socket, pipe: কোনো lock ধরে অপেক্ষা নয় */
        kmutex_unlock(l);
        off = f->offset;
        if (would_block(f, rbuf != NULL)) n = -EAGAIN;                               /* ধাপ ৩৬ঢ */
        else n = rbuf ? vop_read(vn, off, rbuf, len) : vop_write(vn, off, wbuf, len);
        note_short(vn, rbuf != NULL, n, len);    /* ধাপ ৪০জ */
        if (n > 0 && vn->type == VNODE_CHARDEV) {
            f->offset = off + (uint64_t)n;     /* ধাপ ১৩: /dev/fb0-এর মতো অবস্থান-নির্ভর ডিভাইস */
        }
        file_put(f);
        return n;
    }
    if (rbuf && (n = shared_read(f, l, &f->offset, 0, rbuf, len)) != SHARE_NO) {   /* ধাপ ৪২ঝ */
        file_put(f);
        return n;
    }
    wait_unlocked(f, l, rbuf != NULL, f->offset, len);                         /* ধাপ ৪১ঠ */
    if (!rbuf && (f->flags & O_APPEND) && vn->type == VNODE_FILE) {
        f->offset = vn->size;
    }
    off = f->offset;
    n = rbuf ? vop_read(vn, off, rbuf, len) : vop_write(vn, off, wbuf, len);
    if (n > 0 && vn->type == VNODE_FILE) {
        f->offset = off + (uint64_t)n;
    }
    file_unlock(f, l);
    return n;
}

/* ধাপ ৩৮গ: pread/pwrite — আগে sys_fs-এ seek(পড়া) + seek(বসানো) + read + seek(ফেরানো) = চারবার vfs_lock; ১৬ কোরে
 * vfs_lock-এর লাইন চারগুণ লম্বা হতো। এখন সাধারণ ফাইলে একবার, অবস্থান সরাসরি — f->offset বদলায় না (POSIX;
 * আগে অন্য থ্রেড মাঝখানে read করলে ভুল জায়গা পেতে পারত)। O_APPEND-এ লেখা ফাইলের শেষে (আগের পথের মতোই)।
 * নিয়মের পরীক্ষা do_rw-এর মতো। সাধারণ ফাইল না হলে VFS_PIO_NOTFILE। */
static int64_t do_pio_file(int fd, void *rbuf, const void *wbuf, size_t len, uint64_t off)
{
    struct kmutex *l;
    struct file *f = file_lock(fd, &l);
    struct vnode *vn;
    int64_t n = 0;
    if (!f) {
        return -EBADF;
    }
    vn = f->vn;
    if (vn->type != VNODE_FILE) {
        n = VFS_PIO_NOTFILE;
    } else if (rbuf) {
        if ((f->flags & O_ACCMODE) == O_WRONLY) n = -EBADF;
        else if (!vn->ops->read)                n = -EINVAL;
    } else {
        if ((f->flags & O_ACCMODE) == O_RDONLY) n = -EBADF;
        else if (!vn->ops->write)               n = -EROFS;
        else if (vn->flags & VN_IMMUTABLE)      n = -EPERM;
        else if (write_lost(f))                 n = -EIO;     /* ধাপ ৪১ঠ */
    }
    if (n == 0) {
        if (rbuf && (n = shared_read(f, l, NULL, off, rbuf, len)) != SHARE_NO) {   /* ধাপ ৪২ঝ */
            file_put(f);
            return n;
        }
        wait_unlocked(f, l, rbuf != NULL, off, len);                           /* ধাপ ৪১ঠ */
        if (!rbuf && (f->flags & O_APPEND)) off = vn->size;
        n = rbuf ? vop_read(vn, off, rbuf, len) : vop_write(vn, off, wbuf, len);
    }
    file_unlock(f, l);
    return n;
}

int64_t vfs_pread_file(int fd, void *buf, size_t len, uint64_t off)
{
    return do_pio_file(fd, buf ? buf : (void *)"", NULL, len, off);
}

int64_t vfs_pwrite_file(int fd, const void *buf, size_t len, uint64_t off)
{
    return do_pio_file(fd, NULL, buf ? buf : "", len, off);
}

int64_t vfs_read(int fd, void *buf, size_t len)
{
    if (!buf && len) {
        return -EINVAL;
    }
    return do_rw(fd, buf ? buf : (void *)"", NULL, len);
}

int64_t vfs_write(int fd, const void *buf, size_t len)
{
    return do_rw(fd, NULL, buf ? buf : "", len);
}

static int64_t do_vfs_seek(struct file *f, int64_t offset, int whence)
{
    int64_t base;

    if (f->vn->type == VNODE_DIR) {
        /* ধাপ ৬: ডিরেক্টরিতে offset = পরের এন্ট্রির index (getdents64-এর জন্য) */
        if (whence == SEEK_CUR) offset += (int64_t)f->offset;
        else if (whence != SEEK_SET) return -EINVAL;
        if (offset < 0) return -EINVAL;
        f->offset = (uint64_t)offset;
        return offset;
    }
    if (f->vn->type != VNODE_FILE && f->vn->type != VNODE_CHARDEV) {
        return -ESPIPE;                  /* pipe, socket */
    }
    switch (whence) {
    case SEEK_SET: base = 0; break;
    case SEEK_CUR: base = (int64_t)f->offset; break;
    case SEEK_END: base = (int64_t)f->vn->size; break;
    default: return -EINVAL;
    }
    if (base + offset < 0) {
        return -EINVAL;
    }
    f->offset = (uint64_t)(base + offset);
    return (int64_t)f->offset;
}

static void fill_stat(struct vnode *vn, struct mount *mnt, struct vfs_stat *st)
{
    st->type  = vn->type;
    st->mode  = vn->mode;
    st->size  = vn->size;
    st->inode = vn->inode;
    st->mtime = vn->mtime;
    st->nlink = vn->nlink;
    st->fs_name = (mnt && mnt->fs) ? mnt->fs->name : "?";
    st->atime = vn->atime;                       /* ধাপ ৩৮ছ */
    st->btime = vn->btime;
    st->dev = mnt ? mnt->dev : 0;                /* ধাপ ৪১ঙ */
    st->uid = vn->uid;                           /* ধাপ ৪২ড */
    st->gid = vn->gid;
}

static int do_vfs_readdir(struct file *f, struct vfs_dirent *out)
{
    int r;

    if (f->vn->type != VNODE_DIR) {
        return -ENOTDIR;
    }
    if (!f->vn->ops->readdir) {
        return -ENOSYS;
    }
    {
        vfs_readdir_pos_t rp = readdir_pos_of(f->vn->ops);   /* ধাপ ৪১ছ: অবস্থান = ফাইলসিস্টেমের নিজের সংখ্যা (lseek(fd, 0) = শুরু) */
        if (rp) return rp(f->vn, &f->offset, out);
    }
    r = vop_readdir(f->vn, f->offset, out);
    if (r > 0) {
        f->offset++;
    }
    return r;
}

/* ---------- পাথ অপারেশন ---------- */

static int do_vfs_stat_ex(const char *path, struct vfs_stat *st, int follow, struct kmutex **h)
{
    struct vnode *vn;
    struct mount *mnt;
    int err = resolve_ex(path, &vn, &mnt, follow, h);   /* ধাপ ৪১ঞ: lstat = follow ০ */
    if (err < 0) {
        return err;
    }
    fill_stat(vn, mnt, st);
    vnode_unref(vn);
    return 0;
}

static int do_vfs_mkdir(const char *path, uint32_t mode, struct kmutex **h)
{
    struct vnode *dir, *child;
    char name[VFS_NAME_MAX + 1];
    int err = resolve_parent(path, &dir, name, NULL, h);

    if (err < 0) {
        return err;
    }
    if (dir->ops->lookup && vop_lookup(dir, name, &child) == 0) {
        vnode_unref(child);
        vnode_unref(dir);
        return -EEXIST;
    }
    if (!dir->ops->create) {
        vnode_unref(dir);
        return -EROFS;
    }
    err = may(dir, MAY_W | MAY_X);               /* ধাপ ৪২ঢ */
    if (err == 0) err = vop_create(dir, name, VNODE_DIR, &child);
    vnode_unref(dir);
    if (err < 0) {
        return err;
    }
    if (mode) {                                  /* ধাপ ৪২ড: আগে mode উপেক্ষা হতো (সব 0755) */
        mode &= 01777 & ~cur_umask();
        if (mode != (child->mode & 07777)) chmod_vn(child, mode);
    }
    vnode_unref(child);
    return 0;
}

int vfs_mkdir_p(const char *path)
{
    char partial[VFS_PATH_MAX];
    size_t i, len = strnlen(path, VFS_PATH_MAX);
    int err;

    if (path[0] != '/') {
        return -EINVAL;
    }
    if (len >= VFS_PATH_MAX) {
        return -ENAMETOOLONG;
    }
    for (i = 1; i <= len; i++) {
        if (path[i] == '/' || path[i] == '\0') {
            struct vfs_stat st;
            memcpy(partial, path, i);
            partial[i] = '\0';
            if (i > 1 && partial[i - 1] == '/') {
                continue;
            }
            if (vfs_stat(partial, &st) == 0) {
                if (st.type != VNODE_DIR) {
                    return -ENOTDIR;
                }
                continue;
            }
            err = vfs_mkdir(partial);
            if (err < 0 && err != -EEXIST) {
                return err;
            }
        }
    }
    return 0;
}

static int remove_entry(const char *path, int want_dir, struct kmutex **h)
{
    struct vnode *dir, *child;
    char name[VFS_NAME_MAX + 1];
    int err = resolve_parent(path, &dir, name, NULL, h);

    if (err < 0) {
        return err;
    }
    if (!dir->ops->lookup || (err = vop_lookup(dir, name, &child)) < 0) {
        vnode_unref(dir);
        return err < 0 ? err : -ENOENT;
    }
    if ((err = may_remove(dir, child)) < 0) {    /* ধাপ ৪২ঢ */
    } else if (child->covered_by || (child->mount && child == child->mount->root)) {
        err = -EBUSY;
    } else if (child->flags & VN_IMMUTABLE) {
        err = -EPERM;                            /* ধাপ ১৯ছ: লক করা ফাইল মোছা যায় না */
    } else if (want_dir && child->type != VNODE_DIR) {
        err = -ENOTDIR;
    } else if (!want_dir && child->type == VNODE_DIR) {
        err = -EISDIR;
    } else if (want_dir) {
        struct vfs_dirent de;
        int n = child->ops->readdir ? vop_readdir(child, 0, &de) : 0;
        if (n) err = n > 0 ? -ENOTEMPTY : n;     /* ধাপ ৪২ঞ: পড়া না গেলে "খালি" নয় — আগে ভরা ফোল্ডারও মুছত */
    }
    vnode_unref(child);
    if (err == 0) {
        err = dir->ops->unlink ? vop_unlink(dir, name) : -EROFS;
    }
    vnode_unref(dir);
    return err;
}

/* ধাপ ১৫ক: নাম বদল / সরানো (একই ফাইলসিস্টেমে) */
static int do_vfs_rename(const char *oldpath, const char *newpath, struct kmutex **h)
{
    struct vnode *od, *nd, *child;
    char on[VFS_NAME_MAX + 1], nn[VFS_NAME_MAX + 1];
    size_t ol = strnlen(oldpath, VFS_PATH_MAX);
    int err, over = 0;

    if (!strcmp(oldpath, newpath)) {
        return 0;
    }
    if (!strncmp(newpath, oldpath, ol) && newpath[ol] == '/') {
        return -EINVAL;                          /* ডিরেক্টরিকে নিজের ভেতরে নয় */
    }
    err = resolve_parent(oldpath, &od, on, NULL, h);
    if (err < 0) {
        return err;
    }
    err = resolve_parent(newpath, &nd, nn, NULL, h);
    if (err < 0) {
        put(h, od);
        return err;
    }
    /* ধাপ ৪১স: এখন nd-র mount-এর lock ধরা। একই mount হলে od-রও — শুধু এর মাঝে od মোছা হয়েছে কিনা দেখা। আলাদা হলে
     * nd-র দিকটা এখনই দেখে ছেড়ে, od-র lock-এ বাকি পরীক্ষা (শেষে -EXDEV) */
    if (od->mount != nd->mount) {
        struct vnode *old;
        if (nd->ops->lookup && vop_lookup(nd, nn, &old) == 0) {   /* ধাপ ১৯ছ */
            if (old->flags & VN_IMMUTABLE) over = -EPERM;
            else over = may_remove(nd, old);     /* ধাপ ৪২ঢ */
            vnode_unref(old);
        } else {
            over = may(nd, MAY_W | MAY_X);
        }
        vnode_unref(nd);
        nd = NULL;
        mnt_switch(h, od->mount);
    } else if (od->nlink == 0 && od->ops->rename) {
        vnode_unref(nd);
        vnode_unref(od);
        return -ENOENT;
    }
    if (!strcmp(on, ".") || !strcmp(on, "..") || !strcmp(nn, ".") || !strcmp(nn, "..") || !on[0] || !nn[0]) {
        err = -EINVAL;
    } else if (!od->ops->lookup || (err = vop_lookup(od, on, &child)) < 0) {
        err = err < 0 ? err : -ENOENT;
    } else {
        if ((err = may_remove(od, child)) < 0 || (nd && (err = may(nd, MAY_W | MAY_X)) < 0) ||   /* ধাপ ৪২ঢ */
            (nd && nd != od && child->type == VNODE_DIR && (err = may(child, MAY_W)) < 0)) {      /* তার ".." বদলায় */
        } else if (child->covered_by || (child->mount && child == child->mount->root)) {
            err = -EBUSY;
        } else if (child->flags & VN_IMMUTABLE) {
            err = -EPERM;                        /* ধাপ ১৯ছ */
        } else if (child->type == VNODE_DIR) {
            /* ধাপ ৪১ঙ: ফোল্ডারকে নিজের ভেতরে নয় — গন্তব্য থেকে ".." ধরে mount-এর গোড়া পর্যন্ত উঠে দেখা। আগে শুধু পথের লেখা
             * মেলানো হতো, তাই rename("/home/a1", "/home/./a1/b") সফল হতো আর ভেতরের সব হারিয়ে যেত */
            struct vnode *cur = nd;
            int k;
            for (k = 0; cur && k < 4096; k++, cur = cur->parent) {
                if (cur == child || (cur->mount == child->mount && cur->inode && cur->inode == child->inode)) {
                    err = -EINVAL;
                    break;
                }
                if (cur->mount && cur == cur->mount->root) break;
            }
        }
        vnode_unref(child);
        if (!err && nd && nd->ops->lookup) {     /* ধাপ ১৯ছ: immutable-এর ওপর বসানোও নয় */
            struct vnode *old;
            if (vop_lookup(nd, nn, &old) == 0) {
                if (old->flags & VN_IMMUTABLE) err = -EPERM;
                else err = may_remove(nd, old);  /* ধাপ ৪২ঢ */
                vnode_unref(old);
            }
        }
        if (!err) {
            if (!nd) {
                err = over ? over : -EXDEV;                    /* অন্য ফাইলসিস্টেম: কপি করতে হবে */
            } else if (!od->ops->rename) {
                err = -EXDEV;
            } else {
                err = vop_rename(od, on, nd, nn);
            }
        }
    }
    vnode_unref(nd);
    vnode_unref(od);
    return err;
}

int vfs_rename(const char *oldpath, const char *newpath)
{ int r; struct kmutex *h = NULL; r = do_vfs_rename(oldpath, newpath, &h); mnt_done(&h); return r; }

int vfs_unlink(const char *path)
{ int r; struct kmutex *h = NULL; r = remove_entry(path, 0, &h); mnt_done(&h); return r; }

int vfs_rmdir(const char *path)
{ int r; struct kmutex *h = NULL; r = remove_entry(path, 1, &h); mnt_done(&h); return r; }

static int do_vfs_statfs(const char *path, struct vfs_statfs *st, struct kmutex **h)
{
    struct vnode *vn;
    struct mount *mnt = NULL;
    int err = resolve(path, &vn, &mnt, h);
    if (err < 0) {
        return err;
    }
    vnode_unref(vn);
    memset(st, 0, sizeof(*st));
    if (mnt && mnt->fs && mnt->fs->statfs) {
        return mnt->fs->statfs(mnt->root, st);
    }
    return 0;
}

static int do_vfs_truncate(const char *path, uint64_t size, struct kmutex **h)
{
    struct vnode *vn;
    int err = resolve(path, &vn, NULL, h);
    if (err < 0) {
        return err;
    }
    if (vn->type != VNODE_FILE) {
        err = vn->type == VNODE_DIR ? -EISDIR : -EINVAL;
    } else if (vn->flags & VN_IMMUTABLE) {
        err = -EPERM;                            /* ধাপ ১৯ছ */
    } else if ((err = may(vn, MAY_W)) == 0) {    /* ধাপ ৪২ঢ */
        err = vn->ops->truncate ? vop_truncate(vn, size) : -EROFS;
    }
    vnode_unref(vn);
    return err;
}

/* ---------- lock-সহ public ফাংশন (ধাপ ৬; ধাপ ৪১স: h = এই মুহূর্তে ধরা mount-এর lock) ---------- */

int vfs_mount(const char *path, const char *fs_name, const void *arg)
{ int r; kmutex_lock(&mnt_mutex); r = do_vfs_mount(path, fs_name, arg); kmutex_unlock(&mnt_mutex); return r; }

int vfs_open(const char *path, int flags)
{ int r; struct kmutex *h = NULL; r = do_vfs_open(path, flags, -1, &h); mnt_done(&h); return r; }

/* ধাপ ৪০ঝ */
int vfs_open_mode(const char *path, int flags, uint32_t mode)
{ int r; struct kmutex *h = NULL; r = do_vfs_open(path, flags, (int)(mode & 07777), &h); mnt_done(&h); return r; }

/* ধাপ ৪২ঢ: নিজের গ্রুপ না হলে setgid বিট বসানো যায় না (Linux) */
static uint32_t chmod_mask(const struct vnode *vn, uint32_t mode)
{
    return cred_is_root() || cred_in_group(vn->gid) ? mode : mode & ~02000u;
}

/* ধাপ ৪২ঢ: mode-এর সবগুলো পারা যায় কিনা। real = access(): আসল uid */
int vfs_access(const char *path, int mode, int real)
{
    struct thread *t = sched_current();
    struct vnode *vn = NULL;
    struct kmutex *h = NULL;
    int r, was = t->fs_user;
    t->fs_user = real ? 2 : 1;
    r = resolve(path, &vn, NULL, &h);
    if (r == 0) {
        r = may(vn, (uint32_t)mode & 7);
        /* root-ও এমন ফাইল "চালাতে" পারে না যার কোনো x বিট নেই (ধাপ ৪১চ-এর নিয়ম) */
        if (r == 0 && (mode & MAY_X) && vn->type != VNODE_DIR && !(vn->mode & 0111)) r = -EACCES;
        vnode_unref(vn);
    }
    mnt_done(&h);
    t->fs_user = was;
    return r;
}

int vfs_chmod(const char *path, uint32_t mode)
{
    struct vnode *vn = NULL;
    struct kmutex *h = NULL;
    int r = resolve(path, &vn, NULL, &h);
    if (r == 0) {
        r = is_owner(vn) ? chmod_vn(vn, chmod_mask(vn, mode)) : -EPERM;   /* ধাপ ৪২ঢ */
        vnode_unref(vn);
    }
    mnt_done(&h);
    return r;
}

int vfs_fchmod(int fd, uint32_t mode)
{
    struct kmutex *l;
    struct file *f = file_lock(fd, &l);
    int r;
    if (!f) return -EBADF;
    r = is_owner(f->vn) ? chmod_vn(f->vn, chmod_mask(f->vn, mode)) : -EPERM;   /* ধাপ ৪২ঢ */
    file_unlock(f, l);
    return r;
}

/* ধাপ ৪২ড */
int vfs_chown(const char *path, uint32_t uid, uint32_t gid, int follow)
{
    struct vnode *vn = NULL;
    struct kmutex *h = NULL;
    int r = resolve_ex(path, &vn, NULL, follow, &h);
    if (r == 0) {
        r = chown_vn(vn, uid, gid);
        vnode_unref(vn);
    }
    mnt_done(&h);
    return r;
}

int vfs_fchown(int fd, uint32_t uid, uint32_t gid)
{
    struct kmutex *l;
    struct file *f = file_lock(fd, &l);
    int r;
    if (!f) return -EBADF;
    r = chown_vn(f->vn, uid, gid);
    file_unlock(f, l);
    return r;
}

int64_t vfs_seek(int fd, int64_t offset, int whence)
{
    struct kmutex *l;
    struct file *f = file_lock(fd, &l);
    int64_t r;
    if (!f) return -EBADF;
    r = do_vfs_seek(f, offset, whence);
    file_unlock(f, l);
    return r;
}

int vfs_fstat(int fd, struct vfs_stat *st)
{
    struct kmutex *l;
    struct file *f = file_lock(fd, &l);
    if (!f) return -EBADF;
    fill_stat(f->vn, f->mnt, st);
    file_unlock(f, l);
    return 0;
}

int vfs_readdir(int fd, struct vfs_dirent *out)
{
    struct kmutex *l;
    struct file *f = file_lock(fd, &l);
    int r;
    if (!f) return -EBADF;
    r = do_vfs_readdir(f, out);
    file_unlock(f, l);
    return r;
}

int vfs_stat(const char *path, struct vfs_stat *st)
{ int r; struct kmutex *h = NULL; r = do_vfs_stat_ex(path, st, 1, &h); mnt_done(&h); return r; }

int vfs_lstat(const char *path, struct vfs_stat *st)    /* ধাপ ৪১ঞ */
{ int r; struct kmutex *h = NULL; r = do_vfs_stat_ex(path, st, 0, &h); mnt_done(&h); return r; }

int vfs_mkdir(const char *path)
{ int r; struct kmutex *h = NULL; r = do_vfs_mkdir(path, 0, &h); mnt_done(&h); return r; }

/* ধাপ ৪২ড */
int vfs_mkdir_mode(const char *path, uint32_t mode)
{ int r; struct kmutex *h = NULL; r = do_vfs_mkdir(path, mode, &h); mnt_done(&h); return r; }

int vfs_truncate(const char *path, uint64_t size)
{ int r; struct kmutex *h = NULL; r = do_vfs_truncate(path, size, &h); mnt_done(&h); return r; }

int vfs_statfs(const char *path, struct vfs_statfs *st)
{ int r; struct kmutex *h = NULL; r = do_vfs_statfs(path, st, &h); mnt_done(&h); return r; }

int vfs_lookup(const char *path, struct vnode **out)
{ int r; struct kmutex *h = NULL; r = resolve(path, out, NULL, &h); mnt_done(&h); return r; }

uint64_t vfs_lock_contended(void)
{
    uint64_t n = vfs_lock.contended;
    int i;
    for (i = 0; i < VFS_MAX_MOUNTS; i++) n += mount_locks[i].contended;
    return n;
}

/* ধাপ ১৫ক: umount — ভেতরে আরেকটা mount, খোলা ফাইল বা root চলতি থাকলে -EBUSY। ধাপ ৪১স: mnt_mutex ধরে */
static int do_vfs_umount(const char *path)
{
    size_t i, k;
    struct mount *m = NULL;
    struct vnode *covered;
    struct kmutex *up, *own;
    int r = 0;
    for (i = 0; i < mount_count; i++) {
        if (mounts[i].active && !strcmp(mounts[i].path, path)) m = &mounts[i];
    }
    if (!m) return -EINVAL;                      /* এখানে কিছু mount করা নেই */
    if (m == root_mount || !m->covered) return -EBUSY;
    for (k = 0; k < mount_count; k++) {
        if (mounts[k].active && &mounts[k] != m && mounts[k].covered && mounts[k].covered->mount == m) return -EBUSY;
    }
    if (m->root->refcount > m->base_ref) return -EBUSY;
    if (m->bdev) (void)fs_sync(m->bdev);         /* জমা লেখা আগেই, কোনো mount-এর lock না ধরে — নিচে ওপরের mount-ও আটকে থাকে */
    covered = m->covered;
    up = vfs_vn_hold(covered);                   /* দুটো lock একসাথে শুধু এখানে (ফাইলের শুরুর নিয়ম) */
    own = mlock(m);
    kmutex_lock(own);
    if (m->root->refcount > m->base_ref || (m->fs->umount && m->fs->umount(m->root) < 0)) {
        r = -EBUSY;
    } else {
        covered->covered_by = NULL;
        m->covered = NULL;
        m->active = 0;
        m->bdev = NULL;
        vnode_unref(covered);
    }
    kmutex_unlock(own);
    kmutex_unlock(up);
    if (r == 0) block_sync(NULL);                /* ডিস্কে সব লেখা শেষ */
    return r;
}

int vfs_umount(const char *path)
{ int r; fcache_sweep(); kmutex_lock(&mnt_mutex); r = do_vfs_umount(path); kmutex_unlock(&mnt_mutex); return r; }   /* ৪০ন: শেষ হওয়া প্রোগ্রামের ক্যাশ ফাইল ধরে না রাখুক */

/* ---------- ধাপ ৯: socket-এর মতো "ফাইলসিস্টেমহীন" vnode ---------- */

int vfs_install_vnode(struct vnode *vn, int flags)
{
    return install_file(flags, vn, NULL, NULL);
}

/* ধাপ ১৩ */
int vfs_ftruncate(int fd, uint64_t size)
{
    struct kmutex *l;
    struct file *f = file_lock(fd, &l);
    int r;
    if (!f) return -EBADF;
    if ((f->flags & O_ACCMODE) == O_RDONLY) r = -EBADF;
    else if (f->vn->type != VNODE_FILE) r = -EINVAL;
    else if (f->vn->flags & VN_IMMUTABLE) r = -EPERM;   /* ধাপ ১৯ছ */
    else if (!f->vn->ops->truncate) r = -EROFS;
    else r = vop_truncate(f->vn, size);
    file_unlock(f, l);
    return r;
}

/* ধাপ ৪০গ: FD_CLOEXEC (fcntl F_GETFD/F_SETFD, O_CLOEXEC, pipe2, SOCK_CLOEXEC, F_DUPFD_CLOEXEC) */
int vfs_fd_get_cloexec(int fd)
{
    struct vfs_fdtable *t = cur_fdt();
    uint64_t fl = spin_lock_irqsave(&fd_lock);
    int r = get_file(t, fd) ? CLOEXEC_GET(t, fd) : -EBADF;
    spin_unlock_irqrestore(&fd_lock, fl);
    return r;
}

int vfs_fd_set_cloexec(int fd, int on)
{
    struct vfs_fdtable *t = cur_fdt();
    uint64_t fl = spin_lock_irqsave(&fd_lock);
    int r = 0;
    if (!get_file(t, fd)) r = -EBADF;
    else if (on) CLOEXEC_ON(t, fd);
    else CLOEXEC_OFF(t, fd);
    spin_unlock_irqrestore(&fd_lock, fl);
    return r;
}

/* exec-এর ফেরার-পথ-নেই অংশে: FD_CLOEXEC চিহ্নিত সব fd বন্ধ */
void vfs_close_on_exec(void)
{
    struct vfs_fdtable *t = cur_fdt();
    int i;
    for (i = 0; i < VFS_MAX_FDS; i++)
        if (CLOEXEC_GET(t, i)) file_put(fd_set(t, i, NULL));   /* fd_set বিটও মোছে */
}

int vfs_fd_flags(int fd)
{
    struct vfs_fdtable *t = cur_fdt();
    uint64_t fl = spin_lock_irqsave(&fd_lock);
    struct file *f = get_file(t, fd);
    int r = f ? f->flags : -EBADF;
    spin_unlock_irqrestore(&fd_lock, fl);
    return r;
}

/* ধাপ ৩৬ঢ: F_SETFL */
int vfs_fd_setfl(int fd, int flags)
{
    struct file *f = vfs_file_grab(fd);
    struct vnode *vn;
    uint64_t fl;
    if (!f) return -EBADF;
    vn = f->vn;
    fl = spin_lock_irqsave(&fd_lock);
    f->flags = (f->flags & ~(O_NONBLOCK | O_APPEND)) | (flags & (O_NONBLOCK | O_APPEND));
    spin_unlock_irqrestore(&fd_lock, fl);
    LOCK();
    if (eventfd_is_vnode(vn)) eventfd_set_nonblock(vn, (flags & O_NONBLOCK) != 0);   /* ধাপ ৪০জ */
    pipe_set_nonblock(vn, (flags & O_NONBLOCK) != 0);       /* ধাপ ৪১ঙ */
    pty_set_nonblock(vn, (flags & O_NONBLOCK) != 0);        /* ধাপ ৪১ঝ */
    UNLOCK();
    if (vn->type == VNODE_SOCKET) {
        if (unix_is_vnode(vn)) unix_set_nonblock(vn, (flags & O_NONBLOCK) != 0);   /* ধাপ ৪০ছ: আগে Unix socket-এ recv/send আটকাত */
        else sock_vn_set_nonblock(vn, (flags & O_NONBLOCK) != 0);
    }
    file_put(f);
    return 0;
}

/* ধাপ ১৩: poll() — fd-এর vnode-কে জিজ্ঞেস করা (ops->poll না থাকলে সাধারণ ফাইল:
 * সবসময় তৈরি); খোলার মোডের বাইরের ঘটনা বাদ (যেমন শুধু-পড়ার fd-এ POLLOUT নয়) */
/* ধাপ ৪১খ: fd-র চাবি */
void vfs_poll_key(int fd, struct ev_set *w)
{
    struct file *f = file_grab_stream(fd, 0);
    vfs_vnode_key(f ? f->vn : NULL, w);
    if (f) file_put(f);
}

int vfs_poll_fd(int fd, int events)
{
    struct file *f;
    struct vnode *vn;
    int r, acc;
    int nobkl = !sched_bkl_held();           /* ধাপ ৩৪ঙ-৩খ: poll/select BKL ছাড়া — pipe/unix নিজেরা, বাকি BKL-এ */
    f = file_grab_stream(fd, nobkl);         /* ধাপ ২৫গ: ডিভাইস/pipe/socket — lock ছাড়া (do_rw দেখুন) */
    if (f) {
        vn = f->vn;
        acc = f->flags & O_ACCMODE;
        r = (vn->ops && vn->ops->poll) ? vop_poll(vn, events) : (VFS_POLLIN | VFS_POLLOUT);
        file_put(f);
        if (acc == O_WRONLY) r &= ~VFS_POLLIN;
        if (acc == O_RDONLY) r &= ~VFS_POLLOUT;
        return r;
    }
    if (nobkl) {
        sched_bkl_enter();
        r = vfs_poll_fd(fd, events);
        sched_bkl_exit();
        return r;
    }
    f = vfs_file_grab(fd);
    if (!f) return VFS_POLLNVAL;
    r = vfs_file_poll(f, events);
    file_put(f);
    return r;
}

int64_t vfs_vnode_read(struct vnode *vn, uint64_t off, void *buf, size_t len) { return vop_read(vn, off, buf, len); }   /* ধাপ ৪০ন: vfs_vn_hold-এর ভেতরে */

/* ধাপ ৪১ছ: fcntl F_GETLK (5) / F_SETLK (6) / F_SETLKW (7) — r->type: 0 RD, 1 WR, 2 UNLCK (Linux) */
int vfs_posix_lock(int fd, int cmd, struct vfs_flock_req *r)
{
    struct file *f;
    const struct vnode *vn;
    int64_t base;
    uint64_t s, e;
    int pid = proc_current() ? proc_current()->pid : 0, type, acc;
    f = vfs_file_grab(fd);
    if (!f) return -EBADF;
    vn = f->vn;
    base = r->whence == 1 ? (int64_t)f->offset : r->whence == 2 ? (int64_t)vn->size : 0;
    acc = f->flags & O_ACCMODE;
    file_put(f);                                 /* নিচে vn শুধু চেনার জন্য (ঠিকানা মেলানো), ছোঁয়া হয় না */
    if ((r->type == 0 && acc == O_WRONLY) || (r->type == 1 && acc == O_RDONLY)) return -EBADF;
    if (r->type < 0 || r->type > 2 || r->whence < 0 || r->whence > 2) return -EINVAL;
    if (r->len < 0) { s = (uint64_t)(base + r->start + r->len); e = (uint64_t)(base + r->start); }
    else { s = (uint64_t)(base + r->start); e = r->len ? s + (uint64_t)r->len : UINT64_MAX; }
    if ((int64_t)s < 0) return -EINVAL;
    type = r->type == 0 ? FLK_RD : r->type == 1 ? FLK_WR : 0;
    if (cmd == 5) {                              /* F_GETLK: আটকাবে এমন একটা, নইলে F_UNLCK */
        uint64_t fl = spin_lock_irqsave(&flk_lock);
        struct flk *c = type ? flk_conflict(vn, FLK_POSIX, pid, NULL, type, s, e) : NULL;
        if (c) {
            r->type = c->type == FLK_WR ? 1 : 0;
            r->whence = 0;
            r->start = (int64_t)c->start;
            r->len = c->end == UINT64_MAX ? 0 : (int64_t)(c->end - c->start);
            r->pid = c->pid;
        } else {
            r->type = 2;
        }
        spin_unlock_irqrestore(&flk_lock, fl);
        return 0;
    }
    return flk_set(vn, FLK_POSIX, pid, NULL, type, s, e, cmd == 7);
}

/* ধাপ ৪১জ: fsync — খোলার বা শেষ fsync-এর পরে জমা লেখা হারিয়ে থাকলে একবার -EIO */
int vfs_fd_check_wberr(int fd)
{
    struct kmutex *l;
    struct file *f = file_lock(fd, &l);
    int r = 0;
    uint32_t cur;
    if (!f) return -EBADF;
    if (f->errseq != (cur = err_seq_of(f->vn, f->mnt))) { f->errseq = cur; r = -EIO; }
    file_unlock(f, l);
    return r;
}

struct block_device *vfs_fd_bdev(int fd)         /* ধাপ ৪১ঠ */
{
    struct file *f = vfs_file_grab(fd);
    struct block_device *bd = f && f->mnt ? f->mnt->bdev : NULL;
    file_put(f);
    return bd;
}

/* ধাপ ৪১ছ: fchdir — খোলা ফোল্ডারের পথ (open-এর সময় রাখা) */
int vfs_fd_dirpath(int fd, char *out, size_t n)
{
    struct file *f = vfs_file_grab(fd);
    int r = 0;
    if (!f) return -EBADF;
    if (f->vn->type != VNODE_DIR) r = -ENOTDIR;
    else if (!f->dirpath) r = -ENOENT;
    else { strncpy(out, f->dirpath, n - 1); out[n - 1] = 0; }
    file_put(f);
    return r;
}

/* ধাপ ৪১ছ: utimensat/futimens — ফাইলসিস্টেম নিবন্ধন করলে ডিস্কে (ext2), নইলে শুধু মেমোরিতে।
 * at/mt: সেকেন্ড; VFS_TIME_OMIT = বদলানো নয় */
static struct { const struct vnode_ops *ops; vfs_settimes_t fn; } settimes_tab[RDT_MAX];
static volatile int n_settimes;

void vfs_settimes_ops(const struct vnode_ops *ops, vfs_settimes_t fn)
{
    uint64_t fl = spin_lock_irqsave(&nobkl_ops_lock);
    int i;
    for (i = 0; i < n_settimes; i++) if (settimes_tab[i].ops == ops) break;
    if (i == n_settimes && n_settimes < RDT_MAX) {
        settimes_tab[i].ops = ops;
        settimes_tab[i].fn = fn;
        compiler_barrier();
        n_settimes++;
    }
    spin_unlock_irqrestore(&nobkl_ops_lock, fl);
}

int vfs_utimes(const char *path, int fd, int64_t at, int64_t mt, int touch)
{
    struct vnode *vn = NULL;
    struct kmutex *h = NULL;
    int r = 0, i;
    if (path) {
        r = resolve(path, &vn, NULL, &h);
    } else {
        vn = vfs_fd_vnode(fd);
        if (!vn) r = -EBADF;
        else h = vfs_vn_hold(vn);
    }
    if (r == 0) {
        vfs_settimes_t fn = NULL;
        for (i = 0; i < n_settimes; i++) if (settimes_tab[i].ops == vn->ops) fn = settimes_tab[i].fn;
        if (vn->flags & VN_IMMUTABLE) r = -EPERM;
        else if (!is_owner(vn) && (!touch || !path || may(vn, MAY_W) < 0)) r = touch ? -EACCES : -EPERM;   /* ধাপ ৪২ঢ */
        else if (fn) r = fn(vn, at, mt);
        else {
            if (at != VFS_TIME_OMIT) vn->atime = (uint64_t)at;
            if (mt != VFS_TIME_OMIT) vn->mtime = (uint64_t)mt;
        }
        vnode_unref(vn);
    }
    mnt_done(&h);
    return r;
}

/* ধাপ ৪১ছ: flock — LOCK_SH 1, LOCK_EX 2, LOCK_NB 4, LOCK_UN 8 */
int vfs_flock(int fd, int op)
{
    struct file *f = vfs_file_grab(fd);
    int how = op & ~4, r = 0;
    if (!f) return -EBADF;
    if (how != 1 && how != 2 && how != 8) r = -EINVAL;
    else if (how == 8) flk_release(f, 0, NULL);
    else r = flk_set(f->vn, FLK_FLOCK, 0, f, how == 2 ? FLK_WR : FLK_RD, 0, UINT64_MAX, !(op & 4));
    file_put(f);                                 /* অপেক্ষার মাঝে fd বন্ধ হলেও description ছিল; এখন তার flock-ও ছাড়ে */
    return r;
}

/* ধাপ ৪১ঙ: সাধারণ ফাইল বা ফোল্ডার নয় (pipe, socket, ডিভাইস) — read একবার কিছু পেলে আর অপেক্ষা করা চলে না */
int vfs_fd_is_stream(int fd)
{
    struct vnode *vn = vfs_fd_vnode(fd);
    int r = vn && vn->type != VNODE_FILE && vn->type != VNODE_DIR;
    if (vn) vnode_unref(vn);
    return r;
}

struct vnode *vfs_fd_vnode(int fd)
{
    struct vfs_fdtable *t = cur_fdt();
    uint64_t fl = spin_lock_irqsave(&fd_lock);
    struct file *f = get_file(t, fd);
    struct vnode *vn = f ? f->vn : NULL;
    vnode_ref(vn);
    spin_unlock_irqrestore(&fd_lock, fl);
    return vn;
}

/* ধাপ ১৯ছ: ফাইলের flag (ioctl FS_IOC_GETFLAGS/SETFLAGS) — এখন শুধু VN_IMMUTABLE */
int vfs_getflags(int fd, uint32_t *out)
{
    struct file *f = vfs_file_grab(fd);
    if (!f) return -EBADF;
    *out = f->vn->flags & ~VN_NOBKL;             /* ৩৪ঙ-৫: কার্নেলের নিজের বিট দেখানো হয় না */
    file_put(f);
    return 0;
}

/* ধাপ ৩৭প: ফাইলের ব্লক ডিস্কের কোথায় (ক্র্যাশ-লগ) */
int vfs_bmap(int fd, uint64_t lblock, struct block_device **disk, uint64_t *lba, uint32_t *nsec)
{
    struct kmutex *l;
    struct file *f = file_lock(fd, &l);
    int r;
    if (!f) return -EBADF;
    if (f->vn->type != VNODE_FILE) r = -EOPNOTSUPP;
    else r = ext2_bmap(f->vn, lblock, disk, lba, nsec);       /* ext2 নিজে দেখে vnode তার কিনা */
    file_unlock(f, l);
    return r;
}

int vfs_setflags(int fd, uint32_t flags)
{
    struct kmutex *l;
    struct file *f = file_lock(fd, &l);
    int r;
    if (!f) return -EBADF;
    if (flags & ~VN_IMMUTABLE) r = -EOPNOTSUPP;
    else if (f->vn->type != VNODE_FILE && f->vn->type != VNODE_DIR) r = -ENOTTY;
    else if (!is_owner(f->vn)) r = -EPERM;       /* ধাপ ৪২ঢ */
    else if (!f->vn->ops->setflags) r = -EOPNOTSUPP;
    else r = vop_setflags(f->vn, flags);
    file_unlock(f, l);
    return r;
}

/* ---------- ধাপ ৪১ঞ: symlink আর hard link ---------- */

static struct { const struct vnode_ops *ops; vfs_symlink_t sym; vfs_link_t link; } link_tab[RDT_MAX];
static volatile int n_link;

void vfs_link_ops(const struct vnode_ops *ops, vfs_symlink_t symlink_fn, vfs_link_t link_fn)
{
    uint64_t fl = spin_lock_irqsave(&nobkl_ops_lock);
    int i;
    for (i = 0; i < n_link; i++) if (link_tab[i].ops == ops) break;
    if (i == n_link && n_link < RDT_MAX) {
        link_tab[i].ops = ops;
        link_tab[i].sym = symlink_fn;
        link_tab[i].link = link_fn;
        compiler_barrier();
        n_link++;
    }
    spin_unlock_irqrestore(&nobkl_ops_lock, fl);
}

static int link_slot(const struct vnode_ops *ops)
{
    int i, n = n_link;
    for (i = 0; i < n; i++) if (link_tab[i].ops == ops) return i;
    return -1;
}

/* নতুন নামের ফোল্ডার (dir, ref সহ) আর নাম; নামটা আগে থাকলে -EEXIST */
static int new_name(const char *path, struct vnode **dir, char *name, struct kmutex **h)
{
    struct vnode *child;
    int err = resolve_parent(path, dir, name, NULL, h);
    if (err < 0) return err;
    if ((*dir)->ops->lookup && vop_lookup(*dir, name, &child) == 0) {
        vnode_unref(child);
        vnode_unref(*dir);
        return -EEXIST;
    }
    err = may(*dir, MAY_W | MAY_X);              /* ধাপ ৪২ঢ */
    if (err < 0) {
        vnode_unref(*dir);
        return err;
    }
    return 0;
}

int vfs_symlink(const char *target, const char *path)
{
    struct vnode *dir;
    struct kmutex *h = NULL;
    char name[VFS_NAME_MAX + 1];
    int err, k, t;
    if (!target || !*target) return -ENOENT;
    if (strnlen(target, VFS_PATH_MAX) >= VFS_PATH_MAX) return -ENAMETOOLONG;
    err = new_name(path, &dir, name, &h);
    if (err == 0) {
        k = link_slot(dir->ops);
        if (k < 0 || !link_tab[k].sym) {
            err = -EPERM;                        /* এই ফাইলসিস্টেমে symlink নেই (FAT, exFAT …) */
        } else {
            t = vop_enter(dir);
            err = link_tab[k].sym(dir, name, target);
            VOP_END(t);
        }
        vnode_unref(dir);
    }
    mnt_done(&h);
    return err;
}

int vfs_link(const char *oldpath, const char *newpath)
{
    struct vnode *vn, *dir;
    struct kmutex *h = NULL;
    char name[VFS_NAME_MAX + 1];
    int err, k, t;
    err = resolve_ex(oldpath, &vn, NULL, 0, &h);     /* Linux-এর মতো: symlink-এর নিজের link, লক্ষ্যের নয় */
    if (err == 0) {
        if (vn->type == VNODE_DIR) {
            err = -EPERM;
        } else if (!is_owner(vn) && (vn->type != VNODE_FILE || (vn->mode & 06000) || may(vn, MAY_R | MAY_W) < 0)) {
            err = -EPERM;                        /* ধাপ ৪২ঢ: অন্যের ফাইলের link নয় (Linux-এর protected_hardlinks) */
        } else {
            err = new_name(newpath, &dir, name, &h);
            if (err == 0) {
                k = link_slot(dir->ops);
                if (dir->ops != vn->ops || dir->mount != vn->mount) err = -EXDEV;
                else if (k < 0 || !link_tab[k].link) err = -EPERM;
                else {
                    t = vop_enter(dir);
                    err = link_tab[k].link(dir, name, vn);
                    VOP_END(t);
                }
                vnode_unref(dir);
            }
        }
        put(&h, vn);                             /* ধাপ ৪১স: newpath অন্য mount-এ হলে এখন সেটার lock ধরা */
    }
    mnt_done(&h);
    return err;
}

int64_t vfs_readlink(const char *path, char *buf, size_t size)
{
    struct vnode *vn;
    struct kmutex *h = NULL;
    int64_t r;
    r = resolve_ex(path, &vn, NULL, 0, &h);
    if (r == 0) {
        if (vn->type != VNODE_SYMLINK || !vn->ops->read) r = -EINVAL;
        else r = vop_read(vn, 0, buf, size);
        vnode_unref(vn);
    }
    mnt_done(&h);
    return r;
}
