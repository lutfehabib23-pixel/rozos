/* rozOS — epoll (ধাপ ৪০জ)
 *
 * একটা epoll = নজরে রাখা fd-র তালিকা, নিজেও একটা fd। Linux-এর একই syscall আর সংখ্যা।
 *
 * অপেক্ষা poll()-এর মতোই: প্রতিটা sched_event()-এ জেগে তালিকার সব fd-কে জিজ্ঞেস করা (vfs_file_poll)। তাই
 * হাজার fd-তে Linux-এর মতো দ্রুত নয়, কিন্তু প্রতিবার তালিকা কার্নেলে কপি করা লাগে না, আর fd যে ধরনেরই হোক
 * (pipe, socket, pty, eventfd, ডিভাইস, অন্য epoll) আলাদা করে কিছু করতে হয় না।
 *
 * EPOLLET (শুধু নতুন ঘটনায়): শুধু "এখন তৈরি কিনা" দেখে বলা যায় না মাঝে নতুন কিছু এসেছে কিনা, তাই vnode-এ দুটো
 * গণনা (rseq, wseq — vfs.h)। ঘটনা দেওয়া হয় যদি: আগের বার তৈরি ছিল না, বা গণনা বদলেছে। ভুল হলে বাড়তি ঘটনার
 * দিকে (নিয়মে চলে), কখনো হারানোর দিকে নয়।
 *
 * নজরে রাখা fd-র ref ধরা হয় না: শেষ fd বন্ধ হলে vfs file_put → epoll_file_gone তালিকা থেকে সরায়। জিজ্ঞেস করার
 * সময়টুকু ref নেওয়া হয় (vfs_file_tryref)। তালিকার সব কিছু এক lock-এ (ep_lock); জিজ্ঞেস করা হয় lock ছেড়ে —
 * কপি (struct snap) নিয়ে, পরে id দিয়ে মিলিয়ে। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/vfs.h>
#include <rozos/errno.h>
#include <rozos/heap.h>
#include <rozos/sched.h>
#include <rozos/string.h>
#include <rozos/timer.h>
#include <arch/x86_64/cpu.h>
#include <rozos/spinlock.h>

#define EPOLL_CTL_ADD 1
#define EPOLL_CTL_DEL 2
#define EPOLL_CTL_MOD 3

#define EV_IN     0x001u
#define EV_PRI    0x002u
#define EV_OUT    0x004u
#define EV_ERR    0x008u
#define EV_HUP    0x010u
#define EV_RDNORM 0x040u
#define EV_WRNORM 0x100u
#define EV_RDHUP  0x2000u
#define EV_ONESHOT (1u << 30)
#define EV_ET      (1u << 31)

#define EP_MAX_ITEMS 1024
#define EP_MAX_NEST  4               /* epoll-এর ভেতরে epoll কত গভীর (জিজ্ঞেস করা recursive) */

struct ep_item {
    struct ep_item *next;            /* id-র ক্রমে (নতুন শেষে) */
    struct file *f;                  /* ref ধরা নয় */
    int fd;                          /* চাবি (f, fd) — Linux-এর মতো */
    uint64_t id;
    uint32_t events, data[2];
    uint32_t last;                   /* শেষবার যা তৈরি দেখা গেছে (EPOLLET) */
    uint32_t rseq, wseq;
    int off;                         /* EPOLLONESHOT: দেওয়া হয়ে গেছে, MOD পর্যন্ত চুপ */
};

struct epoll {
    struct vnode vn;
    struct epoll *next;              /* সব epoll-এর তালিকা */
    struct ep_item *items;
    int n;
    uint64_t next_id;
    uint64_t rot;                    /* শেষ দেওয়া ঘটনার id — max কম হলে পরের বার এর পর থেকে (সবাই পালা পায়) */
};

struct snap {
    struct file *f;                  /* ref ধরা; NULL = বন্ধ হচ্ছে */
    struct ep_item *it;              /* শুধু ep_lock ধরে, মেলানোর পরে */
    uint64_t id;
    uint32_t want, ready, rseq, wseq;
};

static spinlock_t ep_lock = SPINLOCK_INIT;
static struct epoll *all_eps;
static uint32_t next_ino;
static const struct vnode_ops epoll_ops;

static struct epoll *ep_of(struct file *f)
{
    struct vnode *vn = vfs_file_vnode(f);
    return vn && vn->ops == &epoll_ops ? (struct epoll *)vn->fs_data : NULL;
}

/* ---------- জিজ্ঞেস করা ---------- */

/* তালিকার কপি (চুপ থাকা বাদে), প্রতিটার ref নিয়ে; *n = কয়টা। NULL + *n = 0 = খালি, *n < 0 = মেমোরি নেই */
static struct snap *snap_take(struct epoll *ep, int *n)
{
    struct snap *s = NULL;
    int cap = 0;
    for (;;) {
        struct ep_item *it;
        uint64_t fl = spin_lock_irqsave(&ep_lock);
        if (ep->n <= cap || ep->n == 0) {
            int k = 0;
            for (it = ep->items; it; it = it->next) {
                if (it->off) continue;
                s[k].f = vfs_file_tryref(it->f) ? it->f : NULL;
                s[k].id = it->id;
                s[k].want = it->events;
                s[k].it = NULL;
                k++;
            }
            spin_unlock_irqrestore(&ep_lock, fl);
            *n = k;
            return s;
        }
        cap = ep->n + 8;
        spin_unlock_irqrestore(&ep_lock, fl);
        kfree(s);
        s = (struct snap *)kmalloc((size_t)cap * sizeof(*s));
        if (!s) {
            *n = -1;
            return NULL;
        }
    }
}

static void snap_poll(struct snap *s, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        struct vnode *vn;
        uint32_t r;
        s[i].ready = 0;
        if (!s[i].f) continue;
        vn = vfs_file_vnode(s[i].f);
        s[i].rseq = vn->rseq;                    /* জিজ্ঞেস করার আগে — মাঝে কিছু এলে পরের বার ধরা পড়ে */
        s[i].wseq = vn->wseq;
        compiler_barrier();
        r = (uint32_t)vfs_file_poll(s[i].f, (int)(s[i].want & (EV_IN | EV_PRI | EV_OUT)));
        r &= EV_IN | EV_PRI | EV_OUT | EV_ERR | EV_HUP;
        if (r & EV_IN)  r |= EV_RDNORM;
        if (r & EV_OUT) r |= EV_WRNORM;
        if (r & EV_HUP) r |= EV_RDHUP;
        s[i].ready = r & ((s[i].want & 0xFFFFu) | EV_ERR | EV_HUP);
    }
}

static void snap_drop(struct snap *s, int n)
{
    int i;
    for (i = 0; i < n; i++) if (s[i].f) vfs_file_drop(s[i].f);
    kfree(s);
}

/* s[i].it = এখনো থাকা এন্ট্রি (ep_lock ধরে; দুটোই id-র ক্রমে) */
static void snap_match(struct epoll *ep, struct snap *s, int n)
{
    struct ep_item *it = ep->items;
    int i;
    for (i = 0; i < n; i++) {
        while (it && it->id < s[i].id) it = it->next;
        s[i].it = it && it->id == s[i].id && !it->off && it->events == s[i].want ? it : NULL;
    }
}

/* এই এন্ট্রি এখন ঘটনা দেবে? (EPOLLET-এর নিয়ম; কিছু বদলায় না) */
static int fires(const struct ep_item *it, const struct snap *s)
{
    if (!s->ready) return 0;
    if (!(it->events & EV_ET)) return 1;
    if (s->ready & ~it->last) return 1;
    if (s->rseq != it->rseq && (s->ready & ~(EV_OUT | EV_WRNORM))) return 1;
    return s->wseq != it->wseq && (s->ready & (EV_OUT | EV_WRNORM | EV_ERR | EV_HUP));
}

/* একবার দেখা: ঘটনা out-এ, ফেরত সংখ্যা বা -ENOMEM */
static int collect(struct epoll *ep, struct epoll_ev *out, int max)
{
    int n, i, k, start = 0, got = 0;
    struct snap *s = snap_take(ep, &n);
    uint64_t fl;
    if (n < 0) return -ENOMEM;
    snap_poll(s, n);
    fl = spin_lock_irqsave(&ep_lock);
    snap_match(ep, s, n);
    while (start < n && s[start].id <= ep->rot) start++;
    for (k = 0; k < n; k++) {
        struct ep_item *it;
        i = start + k < n ? start + k : start + k - n;
        it = s[i].it;
        if (!it || !s[i].f) continue;
        if (!fires(it, &s[i])) {
            it->last = s[i].ready;               /* তৈরি নয় হয়ে গেলে পরের বার নতুন ঘটনা */
            continue;
        }
        if (got == max) continue;                /* জায়গা নেই: অবস্থা বদলানো নয়, পরের বার পাবে */
        out[got].events = s[i].ready;
        out[got].data[0] = it->data[0];
        out[got].data[1] = it->data[1];
        got++;
        ep->rot = it->id;
        it->last = s[i].ready;
        it->rseq = s[i].rseq;
        it->wseq = s[i].wseq;
        if (it->events & EV_ONESHOT) it->off = 1;
    }
    spin_unlock_irqrestore(&ep_lock, fl);
    snap_drop(s, n);
    return got;
}

/* ধাপ ৪১খ: তালিকার সব জিনিসের চাবি (ভেতরের epoll-সহ), আর নিজেরটা — তালিকা বদলালে epoll_ctl সেটায় জানায়, তখন
 * অপেক্ষমাণ জেগে চাবি নতুন করে নেয়। EVK_ANY-সহ: কোনো একটা শুধু সাধারণ ঘটনায় জানায় (ডিভাইস, pty) */
static void ep_keys(struct epoll *ep, int level, struct ev_set *w)      /* ep_lock ধরে */
{
    struct ep_item *it;
    ev_set_add(w, sched_event_key_of(ep));
    for (it = ep->items; it && level <= EP_MAX_NEST; it = it->next) {
        struct epoll *c = ep_of(it->f);
        if (c) ep_keys(c, level + 1, w);
        else vfs_vnode_key(vfs_file_vnode(it->f), w);
    }
}

int epoll_is_vnode(const struct vnode *vn) { return vn && vn->ops == &epoll_ops; }

void epoll_key(struct vnode *vn, struct ev_set *w)      /* poll() করা epoll fd */
{
    uint64_t fl = spin_lock_irqsave(&ep_lock);
    ep_keys((struct epoll *)vn->fs_data, 1, w);
    spin_unlock_irqrestore(&ep_lock, fl);
}

/* ---------- vnode ---------- */

static int epoll_poll(struct vnode *vn, int events)
{
    struct epoll *ep = (struct epoll *)vn->fs_data;
    int n, i, r = 0;
    struct snap *s = snap_take(ep, &n);
    uint64_t fl;
    (void)events;
    if (n < 0) return 0;
    snap_poll(s, n);
    fl = spin_lock_irqsave(&ep_lock);
    snap_match(ep, s, n);
    for (i = 0; i < n && !r; i++) if (s[i].it && s[i].f && fires(s[i].it, &s[i])) r = VFS_POLLIN;
    spin_unlock_irqrestore(&ep_lock, fl);
    snap_drop(s, n);
    return r;
}

static void epoll_release(struct vnode *vn)
{
    struct epoll *ep = (struct epoll *)vn->fs_data, **pp;
    struct ep_item *it, *next;
    uint64_t fl = spin_lock_irqsave(&ep_lock);
    for (pp = &all_eps; *pp; pp = &(*pp)->next) {
        if (*pp == ep) {
            *pp = ep->next;
            break;
        }
    }
    it = ep->items;
    ep->items = NULL;
    for (next = it; next; next = next->next) vfs_file_watch(next->f, -1);
    spin_unlock_irqrestore(&ep_lock, fl);
    for (; it; it = next) {
        next = it->next;
        kfree(it);
    }
    kfree(ep);
}

static const struct vnode_ops epoll_ops = {
    NULL, NULL, NULL, NULL, NULL, NULL, NULL, epoll_release, epoll_poll, NULL, NULL, NULL /* setmode (ধাপ ৪০ঝ) */
};

/* f-এর শেষ fd বন্ধ হলো: সব epoll থেকে সরানো (ঘর আবার ব্যবহার হওয়ার আগে) */
void epoll_file_gone(struct file *f)
{
    struct ep_item *dead = NULL, *it, **pp;
    struct epoll *ep;
    uint64_t fl = spin_lock_irqsave(&ep_lock);
    for (ep = all_eps; ep; ep = ep->next) {
        for (pp = &ep->items; (it = *pp) != NULL; ) {
            if (it->f != f) {
                pp = &it->next;
                continue;
            }
            *pp = it->next;
            ep->n--;
            it->next = dead;
            dead = it;
        }
    }
    spin_unlock_irqrestore(&ep_lock, fl);
    while (dead) {
        it = dead;
        dead = it->next;
        kfree(it);
    }
}

/* ---------- syscall-এর জন্য ---------- */

int epoll_create_fd(int flags)
{
    struct epoll *ep = (struct epoll *)kzalloc(sizeof(*ep));
    uint64_t fl;
    int fd;
    if (!ep) return -ENOMEM;
    ep->next_id = 1;
    ep->vn.type = VNODE_FIFO;                    /* poll vfs_lock ছাড়া; read/write নেই */
    ep->vn.mode = 0600;
    ep->vn.refcount = 1;
    ep->vn.flags = VN_NOBKL;
    ep->vn.ops = &epoll_ops;
    ep->vn.fs_data = ep;
    fl = spin_lock_irqsave(&ep_lock);
    ep->vn.inode = 0x7C000000ULL + next_ino++;
    ep->next = all_eps;
    all_eps = ep;
    spin_unlock_irqrestore(&ep_lock, fl);
    fd = vfs_install_vnode(&ep->vn, O_RDWR | (flags & O_CLOEXEC));
    if (fd < 0) vnode_unref(&ep->vn);
    return fd;
}

/* ep-এর নিচে কত স্তর epoll (নিজে সহ); target পেলে বা বেশি গভীর হলে EP_MAX_NEST + 1 (ep_lock ধরে) */
static int depth_below(struct epoll *ep, struct epoll *target, int level)
{
    struct ep_item *it;
    int d = 1;
    if (ep == target || level > EP_MAX_NEST) return EP_MAX_NEST + 1;
    for (it = ep->items; it; it = it->next) {
        struct epoll *c = ep_of(it->f);
        int k = c ? 1 + depth_below(c, target, level + 1) : 0;
        if (k > d) d = k;
    }
    return d;
}

/* ep-এর ওপরে কত স্তর (নিজে সহ) */
static int depth_above(struct epoll *ep, int level)
{
    struct epoll *p;
    struct ep_item *it;
    int d = 1;
    if (level > EP_MAX_NEST) return EP_MAX_NEST + 1;
    for (p = all_eps; p; p = p->next) {
        for (it = p->items; it; it = it->next) {
            if (ep_of(it->f) == ep) {
                int k = 1 + depth_above(p, level + 1);
                if (k > d) d = k;
                break;
            }
        }
    }
    return d;
}

int epoll_ctl_fd(int epfd, int op, int fd, const struct epoll_ev *ev)
{
    struct file *ef = vfs_file_grab(epfd), *f = NULL;
    struct epoll *ep, *child;
    struct ep_item *it, **pp, *add = NULL, *dead = NULL;
    struct vnode *vn;
    uint64_t fl;
    int r = 0;

    if (!ef) return -EBADF;
    f = vfs_file_grab(fd);
    if (!f) {
        vfs_file_drop(ef);
        return -EBADF;
    }
    ep = ep_of(ef);
    vn = vfs_file_vnode(f);
    child = ep_of(f);
    if (!ep || child == ep) {
        r = -EINVAL;
        goto out;
    }
    if (vn->type == VNODE_FILE || vn->type == VNODE_DIR) {   /* সাধারণ ফাইল (memfd-ও): Linux-এর মতো EPERM */
        r = -EPERM;
        goto out;
    }
    if (op == EPOLL_CTL_ADD) {
        add = (struct ep_item *)kzalloc(sizeof(*add));
        if (!add) {
            r = -ENOMEM;
            goto out;
        }
    }
    fl = spin_lock_irqsave(&ep_lock);
    for (pp = &ep->items; (it = *pp) != NULL; pp = &it->next) {
        if (it->f == f && it->fd == fd) break;
    }
    switch (op) {
    case EPOLL_CTL_ADD:
        if (it) r = -EEXIST;
        else if (ep->n >= EP_MAX_ITEMS) r = -ENOSPC;
        else if (child && depth_below(child, ep, 1) + depth_above(ep, 1) > EP_MAX_NEST) r = -ELOOP;
        if (r) break;
        add->f = f;
        add->fd = fd;
        add->id = ep->next_id++;
        add->events = ev->events;
        add->data[0] = ev->data[0];
        add->data[1] = ev->data[1];
        *pp = add;                               /* it == NULL: pp তালিকার শেষ */
        add = NULL;
        ep->n++;
        vfs_file_watch(f, 1);
        break;
    case EPOLL_CTL_MOD:
        if (!it) { r = -ENOENT; break; }
        it->events = ev->events;
        it->data[0] = ev->data[0];
        it->data[1] = ev->data[1];
        it->last = 0;                            /* EPOLLET আর EPOLLONESHOT আবার চালু */
        it->off = 0;
        break;
    case EPOLL_CTL_DEL:
        if (!it) { r = -ENOENT; break; }
        *pp = it->next;
        dead = it;
        ep->n--;
        vfs_file_watch(f, -1);
        break;
    default:
        r = -EINVAL;
    }
    spin_unlock_irqrestore(&ep_lock, fl);
    sched_event_key(sched_event_key_of(ep));     /* ধাপ ৪১খ: epoll_wait-এ থাকা থ্রেড নতুন তালিকা দেখুক */
    sched_event_told();
    kfree(add);
    kfree(dead);
out:
    vfs_file_drop(f);                            /* ADD-এর মাঝে অন্য থ্রেড বন্ধ করলে এখানেই সরে */
    vfs_file_drop(ef);
    return r;
}

int epoll_wait_fd(int epfd, struct epoll_ev *out, int max, int64_t tmo)
{
    struct file *ef = vfs_file_grab(epfd);
    struct epoll *ep;
    uint64_t end = 0;
    int n;
    if (!ef) return -EBADF;
    ep = ep_of(ef);
    if (!ep) {
        vfs_file_drop(ef);
        return -EINVAL;
    }
    if (tmo > 0) end = timer_uptime_ms() + (uint64_t)tmo;
    for (;;) {
        struct ev_set keys = EV_SET_INIT;        /* ধাপ ৪১খ */
        uint64_t fl = spin_lock_irqsave(&ep_lock), seen;
        ep_keys(ep, 1, &keys);
        spin_unlock_irqrestore(&ep_lock, fl);
        seen = sched_event_seen(&keys);
        n = collect(ep, out, max);
        if (n || tmo == 0 || (tmo > 0 && timer_uptime_ms() >= end)) break;
        cpu_cli();
        if (sched_should_abort()) {
            cpu_sti();
            n = -EINTR;
            break;
        }
        {
            uint64_t wait = keys.any ? SCHED_RELAX_MS : VFS_KEYED_WAIT_MS, now = timer_uptime_ms();
            if (tmo > 0 && end > now && end - now < wait) wait = end - now;
            sched_wait_event_key(&keys, seen, wait);   /* IF = 1 করে ফেরে; শর্ত দেখার পরের ঘটনা হারায় না (৪১খ: শুধু নিজের fd-র) */
        }
    }
    if (n < max) atomic_inc32(&ep->vn.rseq);     /* সব নেওয়া হলো: বাইরের epoll-এ EPOLLET আবার চালু */
    vfs_file_drop(ef);
    return n;
}
