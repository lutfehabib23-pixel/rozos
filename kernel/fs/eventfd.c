/* rozOS — eventfd (ধাপ ৪০জ)
 *
 * একটা ৬৪-বিট গণনা, fd হিসেবে: write(fd, &n, 8) যোগ করে; read(fd, &v, 8) পুরোটা দিয়ে শূন্য করে
 * (EFD_SEMAPHORE হলে 1 দিয়ে 1 কমায়)। শূন্য হলে read অপেক্ষা করে, উপচে গেলে write (O_NONBLOCK হলে -EAGAIN)।
 * poll/select/epoll-এ: POLLIN = গণনা > 0, POLLOUT = অন্তত 1 যোগ করা যায়। এক থ্রেড আরেকটার epoll_wait/poll
 * ভাঙতে pipe-এর বদলে এটা লাগে। BKL ছাড়া, নিজের lock-এ (VN_NOBKL); অপেক্ষা pipe.c-র মতো নিজের সারিতে। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/vfs.h>
#include <rozos/errno.h>
#include <rozos/heap.h>
#include <rozos/sched.h>
#include <rozos/string.h>
#include <arch/x86_64/cpu.h>
#include <rozos/spinlock.h>

#define EVENTFD_MAX 0xFFFFFFFFFFFFFFFEULL    /* গণনার সর্বোচ্চ (Linux-এর মতো) */

struct eventfd {
    struct vnode vn;
    uint64_t count;
    int semaphore;
    volatile int nonblock;
    spinlock_t lock;
    volatile uint64_t gen;                   /* sched_wq_wait/wake */
    volatile uint32_t sleepers;
};

static const struct vnode_ops eventfd_ops;
static volatile uint32_t next_id;

/* e->lock ধরা অবস্থায় ডাকা; ছেড়ে ঘুমায়, IF = 1 করে ফেরে (pipe_sleep-এর মতো) */
static void ev_sleep(struct eventfd *e, uint64_t fl)
{
    uint64_t seen = e->gen;
    atomic_fetch_add32(&e->sleepers, 1);
    spin_unlock_irqrestore(&e->lock, fl);
    sched_wq_wait(&e->gen, seen, SCHED_RELAX_MS);
    atomic_fetch_add32(&e->sleepers, (uint32_t)-1);
    cpu_sti();
}

static void ev_wake(struct eventfd *e)
{
    if (atomic_load32(&e->sleepers)) sched_wq_wake(&e->gen);
    sched_event_key(sched_event_key_of(e));  /* ধাপ ৪১খ: poll/epoll-এ অপেক্ষমাণ */
}

static int64_t ev_read(struct vnode *vn, uint64_t off, void *buf, size_t len)
{
    struct eventfd *e = (struct eventfd *)vn->fs_data;
    (void)off;
    if (len < sizeof(uint64_t)) return -EINVAL;
    for (;;) {
        uint64_t v, fl = spin_lock_irqsave(&e->lock);
        if (e->count) {
            v = e->semaphore ? 1 : e->count;
            e->count -= v;
            spin_unlock_irqrestore(&e->lock, fl);
            atomic_inc32(&vn->wseq);
            ev_wake(e);
            memcpy(buf, &v, sizeof(v));
            return sizeof(v);
        }
        if (e->nonblock || sched_should_abort()) {
            spin_unlock_irqrestore(&e->lock, fl);
            return e->nonblock ? -EAGAIN : -EINTR;
        }
        ev_sleep(e, fl);
    }
}

static int64_t ev_write(struct vnode *vn, uint64_t off, const void *buf, size_t len)
{
    struct eventfd *e = (struct eventfd *)vn->fs_data;
    uint64_t v;
    (void)off;
    if (len < sizeof(v)) return -EINVAL;
    memcpy(&v, buf, sizeof(v));
    if (v == ~0ULL) return -EINVAL;
    for (;;) {
        uint64_t fl = spin_lock_irqsave(&e->lock);
        if (v <= EVENTFD_MAX - e->count) {
            e->count += v;
            spin_unlock_irqrestore(&e->lock, fl);
            atomic_inc32(&vn->rseq);             /* না-পড়া থাকলেও প্রতিটা write নতুন EPOLLET ঘটনা */
            ev_wake(e);
            return sizeof(v);
        }
        if (e->nonblock || sched_should_abort()) {
            spin_unlock_irqrestore(&e->lock, fl);
            return e->nonblock ? -EAGAIN : -EINTR;
        }
        ev_sleep(e, fl);
    }
}

static int ev_poll(struct vnode *vn, int events)
{
    struct eventfd *e = (struct eventfd *)vn->fs_data;
    uint64_t fl = spin_lock_irqsave(&e->lock);
    int r = (e->count ? VFS_POLLIN : 0) | (e->count < EVENTFD_MAX ? VFS_POLLOUT : 0);
    (void)events;
    spin_unlock_irqrestore(&e->lock, fl);
    return r;
}

static void ev_release(struct vnode *vn)
{
    kfree(vn->fs_data);
}

static const struct vnode_ops eventfd_ops = {
    ev_read, ev_write, NULL, NULL, NULL, NULL, NULL, ev_release, ev_poll, NULL, NULL, NULL /* setmode (ধাপ ৪০ঝ) */
};

int eventfd_is_vnode(const struct vnode *vn) { return vn && vn->ops == &eventfd_ops; }

void eventfd_set_nonblock(struct vnode *vn, int on)
{
    ((struct eventfd *)vn->fs_data)->nonblock = on;
}

int eventfd_create_fd(uint32_t init, int flags)
{
    struct eventfd *e = (struct eventfd *)kzalloc(sizeof(*e));
    int fd;
    if (!e) return -ENOMEM;
    e->count = init;
    e->semaphore = (flags & 1) != 0;
    e->nonblock = (flags & O_NONBLOCK) != 0;
    e->vn.type = VNODE_FIFO;                     /* lseek নয়, vfs_lock ছাড়া পড়া/লেখা — pipe-এর মতো */
    e->vn.mode = 0600;
    e->vn.inode = 0x78000000ULL + atomic_fetch_add32(&next_id, 1);
    e->vn.refcount = 1;
    e->vn.flags = VN_NOBKL;
    e->vn.ops = &eventfd_ops;
    e->vn.fs_data = e;
    fd = vfs_install_vnode(&e->vn, O_RDWR | (flags & (O_NONBLOCK | O_CLOEXEC)));
    if (fd < 0) kfree(e);
    return fd;
}
