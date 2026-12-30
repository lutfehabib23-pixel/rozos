/* rozOS — pipe (ধাপ ১৩)
 *
 * pipe() দুটো vnode বানায় (VNODE_FIFO): পড়ার মুখ আর লেখার মুখ, দুটোই একই struct pipe-এর
 * ঘুরন্ত বাফার (PIPE_BUF_SIZE) দেখে। প্রতিটা মুখ একটা fd (vfs_install_vnode); dup/fork-এ
 * file description ভাগ হয়, তাই শেষ fd বন্ধ হলে vnode-এর refcount শূন্য → release →
 * ওই মুখ "বন্ধ"। দুটো মুখই বন্ধ হলে struct pipe মুক্ত।
 *
 * নিয়ম (POSIX-এর মতো):
 *   read:  ডেটা থাকলে যা আছে (len পর্যন্ত); খালি আর লেখক নেই → 0 (EOF);
 *          খালি আর লেখক আছে → অপেক্ষা
 *   write: পাঠক নেই → -EPIPE; জায়গা না থাকলে অপেক্ষা; সব বাইট লেখা পর্যন্ত
 *          (PIPE_BUF পর্যন্ত লেখা একবারে — অন্য লেখকের সাথে মেশে না)
 *   poll:  POLLIN (ডেটা বা EOF), POLLOUT (জায়গা), POLLHUP (অন্য মুখ বন্ধ), POLLERR
 * অপেক্ষা sched_relax() দিয়ে (devfs-এর মতো); প্রসেস kill হলে -EINTR।
 * ধাপ ৩৮খ: অপেক্ষা এখন pipe-এর নিজের সারিতে (gen/sleepers, sched_wq_wait/wake) — নিচে struct pipe দেখুন।
 * এক CPU — বাফার বদলানো হয় interrupt বন্ধ রেখে (preemption-ও তখন হয় না)।
 * read/write VFS lock ছাড়াই ডাকা হয় (vfs.c do_rw, socket-এর মতো)। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/vfs.h>
#include <rozos/errno.h>
#include <rozos/heap.h>
#include <rozos/sched.h>
#include <rozos/string.h>
#include <arch/x86_64/cpu.h>
#include <rozos/spinlock.h>

#define PIPE_BUF_SIZE 65536          /* Linux-এর ডিফল্ট মাপ */
#define PIPE_ATOMIC   4096           /* PIPE_BUF: এর ভেতরের লেখা ভাঙে না */

struct pipe {
    struct vnode rd, wr;             /* দুই মুখ — vnode-এর fs_data এই struct */
    uint8_t *buf;
    size_t head, count;              /* head = পড়ার জায়গা */
    int rd_open, wr_open;
    int wr_nb;                       /* ধাপ ৪১ঙ: লেখার মুখ O_NONBLOCK (fcntl/pipe2 বসায়) — ঘুম নয়, যতটা যায় বা -EAGAIN */
    uint64_t id;
    spinlock_t lock;                 /* ধাপ ৩৪ঙ-৩: read/write এখন BKL ছাড়া, যেকোনো কোরে — আগে "ইন্টারাপ্ট বন্ধ = একা" */
    /* ধাপ ৩৮খ: নিজের অপেক্ষার সারি। আগে পাঠক/লেখক বৈশ্বিক ঘটনায় ঘুমাত (sched_relax) — প্রতিটা বার্তায় scheduler-এর
     * lock নিয়ে পুরো থ্রেড-তালিকা খোঁজা, আর ডেস্কটপের ঘুমন্ত প্রোগ্রামও জাগত। এখন: ঘুমানোর আগে (p->lock ধরে)
     * sleepers++ আর gen দেখা; অন্য পক্ষ বাফার বদলানোর পরে (p->lock ছেড়ে) sleepers থাকলে gen বাড়িয়ে জাগায়।
     * একই p->lock-এর কারণে হারানো নয়: পাঠক "খালি" দেখার পরে লেখা হলে লেখক sleepers ≥ ১ দেখবেই, আর পাঠকের
     * দেখা gen ততক্ষণে বদলে যায় — sched_wq_wait ঘুমায় না। সময়সীমা আগের মতো (SCHED_RELAX_MS)। */
    volatile uint64_t gen;
    volatile uint32_t sleepers;
};

/* ধাপ ৩৮খ: বাফার বদলেছে বা একটা মুখ বন্ধ হলো — এই pipe-এ কেউ ঘুমিয়ে থাকলে জাগানো (p->lock-এর বাইরে) */
static void pipe_wake(struct pipe *p)
{
    if (atomic_load32(&p->sleepers)) sched_wq_wake(&p->gen);
    sched_event_key(sched_event_key_of(p));  /* ধাপ ৪১খ: এই pipe-এ poll/epoll-এ অপেক্ষমাণ (আগে syscall-এর শেষে সবাই জাগত) */
}

/* ধাপ ৩৮খ: p->lock ধরা অবস্থায় ডাকা — ছাড়ে, ঘুমায় (বা সময়সীমা), IF = 1 করে ফেরে */
static void pipe_sleep(struct pipe *p, uint64_t fl)
{
    uint64_t seen = p->gen;
    atomic_fetch_add32(&p->sleepers, 1);
    spin_unlock_irqrestore(&p->lock, fl);
    sched_wq_wait(&p->gen, seen, SCHED_RELAX_MS);
    atomic_fetch_add32(&p->sleepers, (uint32_t)-1);
    cpu_sti();
}

static uint64_t next_pipe_id = 1;
static const struct vnode_ops pipe_rd_ops, pipe_wr_ops;

static void pipe_maybe_free(struct pipe *p)
{
    if (!p->rd_open && !p->wr_open) {
        kfree(p->buf);
        kfree(p);
    }
}

static int64_t pipe_read(struct vnode *vn, uint64_t off, void *dst, size_t len)
{
    struct pipe *p = (struct pipe *)vn->fs_data;
    uint8_t *out = (uint8_t *)dst;
    size_t n = 0;
    (void)off;
    if (len == 0) return 0;
    for (;;) {
        uint64_t fl = spin_lock_irqsave(&p->lock);
        if (p->count > 0) {
            while (n < len && p->count > 0) {
                size_t chunk = PIPE_BUF_SIZE - p->head;
                if (chunk > p->count) chunk = p->count;
                if (chunk > len - n) chunk = len - n;
                memcpy(out + n, p->buf + p->head, chunk);
                p->head = (p->head + chunk) % PIPE_BUF_SIZE;
                p->count -= chunk;
                n += chunk;
            }
            spin_unlock_irqrestore(&p->lock, fl);
            atomic_inc32(&p->wr.wseq);               /* ধাপ ৪০জ: EPOLLET */
            pipe_wake(p);                            /* ধাপ ৩৮খ: জায়গা হলো — অপেক্ষমাণ লেখক */
            return (int64_t)n;
        }
        if (!p->wr_open) {
            spin_unlock_irqrestore(&p->lock, fl);
            return 0;                                /* EOF */
        }
        if (sched_should_abort()) {
            spin_unlock_irqrestore(&p->lock, fl);
            return -EINTR;
        }
        /* IF = 1 করে ফেরে। ধাপ ৩৮খ: নিজের সারিতে (আগে sched_relax — বৈশ্বিক ঘটনা) */
        pipe_sleep(p, fl);
    }
}

static int64_t pipe_write(struct vnode *vn, uint64_t off, const void *src, size_t len)
{
    struct pipe *p = (struct pipe *)vn->fs_data;
    const uint8_t *in = (const uint8_t *)src;
    size_t n = 0;
    (void)off;
    if (len == 0) return 0;
    for (;;) {
        size_t room;
        uint64_t fl = spin_lock_irqsave(&p->lock);
        if (!p->rd_open) {
            spin_unlock_irqrestore(&p->lock, fl);
            return n ? (int64_t)n : -EPIPE;
        }
        room = PIPE_BUF_SIZE - p->count;
        /* ছোট লেখা (PIPE_ATOMIC পর্যন্ত) একবারেই — পুরো জায়গা না হলে অপেক্ষা */
        if (room > 0 && !(len - n <= PIPE_ATOMIC && room < len - n)) {
            while (n < len && p->count < PIPE_BUF_SIZE) {
                size_t tail = (p->head + p->count) % PIPE_BUF_SIZE;
                size_t chunk = PIPE_BUF_SIZE - tail;
                if (chunk > PIPE_BUF_SIZE - p->count) chunk = PIPE_BUF_SIZE - p->count;
                if (chunk > len - n) chunk = len - n;
                memcpy(p->buf + tail, in + n, chunk);
                p->count += chunk;
                n += chunk;
            }
            atomic_inc32(&p->rd.rseq);               /* ধাপ ৪০জ: EPOLLET */
            if (n == len) {
                spin_unlock_irqrestore(&p->lock, fl);
                pipe_wake(p);                        /* ধাপ ৩৮খ: ডেটা এলো — অপেক্ষমাণ পাঠক */
                return (int64_t)n;
            }
        }
        if (p->wr_nb) {                              /* ধাপ ৪১ঙ: আগে এখানে ঘুমাত, poll "লেখা যাবে" বলার পরেও আটকে যেত */
            spin_unlock_irqrestore(&p->lock, fl);
            if (n) pipe_wake(p);
            return n ? (int64_t)n : -EAGAIN;
        }
        if (n) {                                     /* ধাপ ৩৪ঙ-৩: আংশিক লেখা — পাঠক অন্য কোরে ঘুমিয়ে থাকতে পারে */
            spin_unlock_irqrestore(&p->lock, fl);
            pipe_wake(p);                            /* ৩৮খ: নিজের সারির পাঠক */
            fl = spin_lock_irqsave(&p->lock);
            if (!p->rd_open || PIPE_BUF_SIZE - p->count > 0) {   /* ৩৮খ: এর মধ্যেই বদলেছে — আবার চেষ্টা */
                spin_unlock_irqrestore(&p->lock, fl);
                continue;
            }
        }
        if (sched_should_abort()) {
            spin_unlock_irqrestore(&p->lock, fl);
            return n ? (int64_t)n : -EINTR;
        }
        pipe_sleep(p, fl);                           /* ধাপ ৩৮খ: নিজের সারিতে (আগে sched_relax) */
    }
}

/* ধাপ ৪১ঙ: vfs_fd_setfl থেকে — এটা pipe-এর মুখ হলে O_NONBLOCK মনে রাখা; ০ = pipe নয় */
int pipe_set_nonblock(struct vnode *vn, int on)
{
    struct pipe *p;
    if (!vn || (vn->ops != &pipe_wr_ops && vn->ops != &pipe_rd_ops)) return 0;
    p = (struct pipe *)vn->fs_data;
    if (vn->ops == &pipe_wr_ops) p->wr_nb = on;   /* পড়ার দিকে vfs-এর would_block-ই যথেষ্ট (খালি হলে -EAGAIN) */
    return 1;
}

static int pipe_rd_poll(struct vnode *vn, int events)
{
    struct pipe *p = (struct pipe *)vn->fs_data;
    int r = 0;
    (void)events;
    if (p->count > 0) r |= VFS_POLLIN;
    if (!p->wr_open) r |= VFS_POLLIN | VFS_POLLHUP;   /* read() সাথে সাথে 0 দেবে */
    return r;
}

static int pipe_wr_poll(struct vnode *vn, int events)
{
    struct pipe *p = (struct pipe *)vn->fs_data;
    (void)events;
    if (!p->rd_open) return VFS_POLLERR | VFS_POLLOUT;  /* write() সাথে সাথে EPIPE */
    return p->count < PIPE_BUF_SIZE ? VFS_POLLOUT : 0;
}

static void pipe_rd_release(struct vnode *vn)
{
    struct pipe *p = (struct pipe *)vn->fs_data;
    uint64_t flags = spin_lock_irqsave(&p->lock);   /* ধাপ ৩৪ঙ-৩ */
    int last;
    p->rd_open = 0;
    /* ধাপ ৩৮খ: অপেক্ষমাণ লেখক EPIPE দেখুক — জাগানো p->lock ধরেই (ছাড়ার পরে অন্য মুখ বন্ধ হয়ে p মুক্ত হতে পারে;
     * ক্রম p->lock → sched_lock, উল্টোটা কোথাও নেই)। "শেষজন কিনা"-ও lock ধরে ঠিক করা — আগে দুই মুখ একসাথে বন্ধ
     * হলে দুজনেই pipe_maybe_free-এ দুটো বন্ধ দেখে দুবার মুক্ত করতে পারত */
    if (p->wr_open && p->sleepers) sched_wq_wake(&p->gen);
    if (p->wr_open) sched_event_key(sched_event_key_of(p));   /* ধাপ ৪১খ */
    last = !p->wr_open;
    spin_unlock_irqrestore(&p->lock, flags);
    if (last) pipe_maybe_free(p);
}

static void pipe_wr_release(struct vnode *vn)
{
    struct pipe *p = (struct pipe *)vn->fs_data;
    uint64_t flags = spin_lock_irqsave(&p->lock);   /* ধাপ ৩৪ঙ-৩ */
    int last;
    p->wr_open = 0;
    if (p->rd_open && p->sleepers) sched_wq_wake(&p->gen);   /* ধাপ ৩৮খ: অপেক্ষমাণ পাঠক EOF দেখুক (উপরের মতো lock ধরে) */
    if (p->rd_open) sched_event_key(sched_event_key_of(p));   /* ধাপ ৪১খ */
    last = !p->rd_open;
    spin_unlock_irqrestore(&p->lock, flags);
    if (last) pipe_maybe_free(p);
}

static const struct vnode_ops pipe_rd_ops = {
    pipe_read, NULL, NULL, NULL, NULL, NULL, NULL, pipe_rd_release, pipe_rd_poll, NULL /* rename (ধাপ ১৫ক) */, NULL /* setflags (ধাপ ১৯ছ) */, NULL /* setmode (ধাপ ৪০ঝ) */
};

static const struct vnode_ops pipe_wr_ops = {
    NULL, pipe_write, NULL, NULL, NULL, NULL, NULL, pipe_wr_release, pipe_wr_poll, NULL /* rename (ধাপ ১৫ক) */, NULL /* setflags (ধাপ ১৯ছ) */, NULL /* setmode (ধাপ ৪০ঝ) */
};

static void init_end(struct pipe *p, struct vnode *vn, const struct vnode_ops *ops, uint64_t ino)
{
    vn->type = VNODE_FIFO;
    vn->mode = 0600;
    vfs_new_owner(vn);                /* ধাপ ৪২ড */
    vn->inode = ino;
    vn->refcount = 1;
    vn->nlink = 0;                    /* কোনো ডিরেক্টরিতে নেই — refcount 0 হলেই release */
    vn->ops = ops;
    vn->fs_data = p;
}

int vfs_pipe(int fds[2])
{
    vfs_nobkl_ops(&pipe_rd_ops);             /* ধাপ ৩৪ঙ-৪: নিজের lock আছে */
    vfs_nobkl_ops(&pipe_wr_ops);
    struct pipe *p = (struct pipe *)kzalloc(sizeof(*p));
    int r, w;
    if (!p) return -ENOMEM;
    p->buf = (uint8_t *)kmalloc(PIPE_BUF_SIZE);
    if (!p->buf) {
        kfree(p);
        return -ENOMEM;
    }
    p->id = next_pipe_id++;
    p->rd_open = p->wr_open = 1;
    init_end(p, &p->rd, &pipe_rd_ops, 0x70000000ULL + p->id * 2);
    init_end(p, &p->wr, &pipe_wr_ops, 0x70000000ULL + p->id * 2 + 1);

    r = vfs_install_vnode(&p->rd, O_RDONLY);
    if (r < 0) {
        kfree(p->buf);
        kfree(p);
        return r;
    }
    w = vfs_install_vnode(&p->wr, O_WRONLY);
    if (w < 0) {
        p->wr_open = 0;                    /* লেখার মুখ কখনো খোলা হয়নি */
        vfs_close(r);                      /* → pipe_rd_release → মুক্ত */
        return w;
    }
    fds[0] = r;
    fds[1] = w;
    return 0;
}
