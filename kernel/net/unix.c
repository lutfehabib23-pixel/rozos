/* rozOS — Unix domain socket (AF_UNIX, SOCK_STREAM), ধাপ ১৪
 *
 * একই কম্পিউটারের প্রোগ্রামদের মধ্যে কথা বলার পথ — নেটওয়ার্ক (lwIP) ছাড়াই। rozwm
 * (window server) /tmp/.rozwm নামে listen করে; প্রতিটা অ্যাপ connect করে।
 *
 *   server: socket(AF_UNIX) → bind("/tmp/.rozwm") → listen → accept (poll-এ POLLIN)
 *   client: socket(AF_UNIX) → connect("/tmp/.rozwm") → read/write/send/recv
 *
 * নামগুলো কার্নেলের নিজের তালিকায় থাকে (ডিস্কে কোনো ফাইল হয় না); listen করা socket
 * বন্ধ হলে নাম মুছে যায়। প্রতিটা সংযোগে দুই দিকের দুটো ঘুরন্ত বাফার (UNIX_BUF)।
 * নিয়ম pipe-এর মতো: অপর পক্ষ বন্ধ → read 0, write -EPIPE। MSG_DONTWAIT (বা socket-এর
 * nonblock) দিলে অপেক্ষা নয়: -EAGAIN — window server যাতে কোনো ঝিমানো অ্যাপের জন্য
 * আটকে না যায়।
 *
 * ধাপ ৪০ছ: socketpair (নাম ছাড়াই জোড়া) আর SCM_RIGHTS (sendmsg/recvmsg দিয়ে fd পাঠানো)। fd-গুলো বাফারের
 * পাশে একটা তালিকায় (upipe.scm) থাকে, যে বাইটের সাথে পাঠানো তার নম্বর সহ। Linux-এর মতো: এক recvmsg এক
 * sendmsg-এর বেশি fd আনে না; সাধারণ read/recv ঐ বাইট পড়লে fd-গুলো বন্ধ হয়; না পড়া fd socket বন্ধ হলে ছাড়ে।
 * সীমা: একটা socket নিজের ভেতরেই পাঠিয়ে সব fd বন্ধ করলে (চক্র) সেটা আর মুক্ত হয় না — Linux-এর মতো
 * আবর্জনা-সংগ্রাহক নেই। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/unix.h>
#include <rozos/vfs.h>
#include <rozos/heap.h>
#include <rozos/sched.h>
#include <rozos/proc.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <arch/x86_64/cpu.h>
#include <rozos/spinlock.h>

#define UNIX_BUF     32768
#define UNIX_BACKLOG 16
#define UNIX_NAMES   32
#define UNIX_SCM_MAX 64               /* এক দিকে একসাথে কয়টা না-পড়া fd-বার্তা (বেশি হলে বাফার ভরার মতো অপেক্ষা) */

enum { US_NEW = 0, US_LISTEN, US_CONNECTED, US_CLOSED };

struct upipe {                        /* এক দিকের বাফার — দুই পক্ষ ভাগ করে */
    uint8_t *buf;
    size_t head, count;
    int refs;                         /* কয়টা socket এটা দেখে (২ → ১ → ০ মুক্ত) */
    int closed;                       /* ধাপ ৪০থ: shutdown() — আর লেখা যায় না; পাঠক জমা বাইট শেষ করে 0 পায় */
    uint64_t rpos;                    /* ধাপ ৪০ছ: এ পর্যন্ত কত বাইট পড়া হয়েছে (লেখা = rpos + count) */
    struct unix_scm *scm, *scm_last;  /* ধাপ ৪০ছ: না-পড়া fd-বার্তা, pos-এর ক্রমে */
    int nscm;
};

struct usock {
    struct vnode vn;
    int state;
    int nonblock;
    char path[UNIX_PATH_MAX];         /* bind করা নাম (listen) */
    struct usock *peer;               /* সংযুক্ত অপর পক্ষ (বন্ধ হলে NULL) */
    struct upipe *rx, *tx;            /* আমার পড়ার / লেখার বাফার */
    struct usock *pending[UNIX_BACKLOG];
    int npending, backlog;
    int peer_closed;
    uint32_t uid, gid, peer_uid, peer_gid;   /* ধাপ ৪২ড: pid-এর সাথে একই মুহূর্তের euid, egid */
    int pid, peer_pid;                /* ধাপ ৪০থ: কে বানিয়েছে / connect, listen বা socketpair-এর সময় অপর পক্ষ (SO_PEERCRED) */
};

static struct usock *names[UNIX_NAMES];
/* ধাপ ৩৪ঙ-৩খ: read/write এখন BKL ছাড়া, যেকোনো কোরে — আগের "ইন্টারাপ্ট বন্ধ = একা"-র জায়গায় একটা lock
 * (নাম-তালিকা, সংযোগ, দুই দিকের বাফার, বন্ধ করা — সব) */
static spinlock_t unix_lock = SPINLOCK_INIT;
static const struct vnode_ops unix_ops;

/* ধাপ ৪১খ: poll আর নিচের অপেক্ষাগুলোর চাবি — socket-প্রতি। unix_lock ধরে নেওয়া, lock ছেড়ে জানানো */
static uint32_t ukey(const struct usock *s) { return s ? sched_event_key_of(s) : 0; }
#define UNIX_WAIT_MS 100                          /* সংকেত হারানোর কথা নয়; তবু এর বেশি ঘুম নয় */
static uint64_t unix_seen(const struct usock *s)
{
    struct ev_set w = EV_SET_INIT;
    ev_set_add(&w, ukey(s));
    return sched_event_seen(&w);
}
static void unix_wait(const struct usock *s, uint64_t seen)
{
    struct ev_set w = EV_SET_INIT;
    ev_set_add(&w, ukey(s));
    sched_wait_event_key(&w, seen, UNIX_WAIT_MS);
}

/* কে বানাল বা শুনছে: pid, আর ধাপ ৪২ড থেকে ইউজারও (SO_PEERCRED) */
static void set_owner(struct usock *s)
{
    struct process *p = proc_current();
    if (!p) return;
    s->pid = p->pid;
    s->uid = p->cred.euid;
    s->gid = p->cred.egid;
}

static struct usock *usock_new(void)
{
    struct usock *s = (struct usock *)kzalloc(sizeof(*s));
    if (!s) return NULL;
    s->vn.type = VNODE_SOCKET;
    s->vn.mode = 0777;
    s->vn.refcount = 1;
    s->vn.nlink = 0;
    s->vn.ops = &unix_ops;
    s->vn.fs_data = s;
    set_owner(s);
    s->vn.uid = s->uid;
    s->vn.gid = s->gid;
    return s;
}

static struct upipe *upipe_new(void)
{
    struct upipe *p = (struct upipe *)kzalloc(sizeof(*p));
    if (!p) return NULL;
    p->buf = (uint8_t *)kmalloc(UNIX_BUF);
    if (!p->buf) {
        kfree(p);
        return NULL;
    }
    p->refs = 2;
    return p;
}

/* ---------- ধাপ ৪০ছ: fd-বার্তা ----------
 * fd-র ref ছাড়তে vfs_lock/BKL লাগে (ঘুমাতে পারে) — unix_lock ধরে করা যায় না। তাই বাতিল বার্তা আগে
 * scm_dead তালিকায়, lock ছেড়ে scm_drain()। পাঠানো fd নিজেও socket হতে পারে, তার ভেতরে আবার fd ...:
 * scm_draining থাকায় ভেতরের release শুধু তালিকায় যোগ করে — যত গভীরই হোক স্ট্যাক বাড়ে না। */
static struct unix_scm *scm_dead;
static int scm_draining;

void unix_scm_free(struct unix_scm *m)
{
    int i;
    if (!m) return;
    for (i = 0; i < m->n; i++) vfs_file_drop(m->f[i]);
    kfree(m);
}

static void scm_drain(void)
{
    uint64_t fl = spin_lock_irqsave(&unix_lock);
    if (!scm_draining) {
        scm_draining = 1;
        while (scm_dead) {
            struct unix_scm *m = scm_dead;
            scm_dead = m->next;
            spin_unlock_irqrestore(&unix_lock, fl);
            unix_scm_free(m);
            fl = spin_lock_irqsave(&unix_lock);
        }
        scm_draining = 0;
    }
    spin_unlock_irqrestore(&unix_lock, fl);
}

/* p-র প্রথম বার্তা খুলে নেওয়া (unix_lock ধরে) */
static struct unix_scm *scm_pop(struct upipe *p)
{
    struct unix_scm *m = p->scm;
    p->scm = m->next;
    if (!p->scm) p->scm_last = NULL;
    p->nscm--;
    m->next = NULL;
    return m;
}

/* পাঠক আর নেই — না-পড়া সব বার্তা বাতিল (unix_lock ধরে; পরে scm_drain) */
static void scm_purge(struct upipe *p)
{
    while (p && p->scm) {
        struct unix_scm *m = scm_pop(p);
        m->next = scm_dead;
        scm_dead = m;
    }
}

static void upipe_put(struct upipe *p)
{
    if (p && --p->refs == 0) {
        scm_purge(p);
        kfree(p->buf);
        kfree(p);
    }
}

int unix_is_vnode(struct vnode *vn)
{
    return vn && vn->ops == &unix_ops;
}

/* ধাপ ৪১ঙ: getsockname/getpeername — নিজের বা অপর পক্ষের bind করা পথ (না থাকলে ফাঁকা) */
int unix_name(struct vnode *vn, int peer, char *out, size_t n)
{
    struct usock *s = (struct usock *)vn->fs_data;
    uint64_t fl = spin_lock_irqsave(&unix_lock);
    const struct usock *w = peer ? s->peer : s;
    int r = 0;
    if (!w) r = -ENOTCONN;
    else { strncpy(out, w->path, n - 1); out[n - 1] = 0; }
    spin_unlock_irqrestore(&unix_lock, fl);
    return r;
}

int unix_create(int type, struct vnode **out)
{
    struct usock *s;
    if ((type & 0xF) != 1) return -EPROTONOSUPPORT;        /* শুধু SOCK_STREAM */
    vfs_nobkl_ops(&unix_ops);                              /* ধাপ ৩৪ঙ-৪: নিজের lock আছে (unix_lock) */
    s = usock_new();
    if (!s) return -ENOMEM;
    if (type & 04000) s->nonblock = 1;                     /* SOCK_NONBLOCK */
    *out = &s->vn;
    return 0;
}

int unix_set_nonblock(struct vnode *vn, int on)
{
    ((struct usock *)vn->fs_data)->nonblock = on ? 1 : 0;
    return 0;
}

/* ধাপ ৪০ছ: socketpair — নাম/listen/accept ছাড়াই দুটো সংযুক্ত socket */
int unix_socketpair(int type, struct vnode *out[2])
{
    struct vnode *va, *vb;
    struct usock *a, *b;
    struct upipe *p1, *p2;
    int r = unix_create(type, &va);
    if (r < 0) return r;
    r = unix_create(type, &vb);
    if (r < 0) {
        vnode_unref(va);
        return r;
    }
    p1 = upipe_new();
    p2 = upipe_new();
    if (!p1 || !p2) {
        if (p1) { kfree(p1->buf); kfree(p1); }
        if (p2) { kfree(p2->buf); kfree(p2); }
        vnode_unref(va);
        vnode_unref(vb);
        return -ENOMEM;
    }
    a = (struct usock *)va->fs_data;             /* আর কেউ এখনো দেখে না — lock লাগে না */
    b = (struct usock *)vb->fs_data;
    a->rx = p1; a->tx = p2;
    b->rx = p2; b->tx = p1;
    a->peer = b; b->peer = a;
    a->state = b->state = US_CONNECTED;
    a->peer_pid = b->peer_pid = a->pid;
    a->peer_uid = b->peer_uid = a->uid;
    a->peer_gid = b->peer_gid = a->gid;
    out[0] = va;
    out[1] = vb;
    return 0;
}

static int find_name(const char *path)
{
    int i;
    for (i = 0; i < UNIX_NAMES; i++) {
        if (names[i] && !strcmp(names[i]->path, path)) return i;
    }
    return -1;
}

int unix_bind(struct vnode *vn, const char *path)
{
    struct usock *s = (struct usock *)vn->fs_data;
    uint64_t fl;
    int i;
    if (!path[0] || strlen(path) >= UNIX_PATH_MAX) return -EINVAL;
    if (!strncmp(path, "/run/", 5) && !cred_is_root()) return -EACCES;   /* ধাপ ৪২ণ: root সার্ভিসের নাম (rozauthd) */
    fl = spin_lock_irqsave(&unix_lock);
    /* ধাপ ৩৬ভ: আগে এই দেখা lock-এর আগে ছিল — একই socket-এ দুই থ্রেড একসাথে bind করলে দুজনেই পেরোত,
     * নাম-তালিকায় একই socket দুবার বসত আর path ওপর-লেখা হত (বন্ধ করলে একটা ঘর থেকে যেত)। */
    if (s->path[0] || s->state != US_NEW) {
        spin_unlock_irqrestore(&unix_lock, fl);
        return -EINVAL;
    }
    if (find_name(path) >= 0) {
        spin_unlock_irqrestore(&unix_lock, fl);
        return -EADDRINUSE;
    }
    for (i = 0; i < UNIX_NAMES && names[i]; i++) {
    }
    if (i == UNIX_NAMES) {
        spin_unlock_irqrestore(&unix_lock, fl);
        return -ENOMEM;
    }
    strcpy(s->path, path);
    names[i] = s;
    spin_unlock_irqrestore(&unix_lock, fl);
    return 0;
}

int unix_listen(struct vnode *vn, int backlog)
{
    struct usock *s = (struct usock *)vn->fs_data;
    uint64_t fl;
    if (!s->path[0]) return -EDESTADDRREQ;
    fl = spin_lock_irqsave(&unix_lock);          /* ধাপ ৩৪ঙ-৫: listen-ও BKL ছাড়া — connect-এর সাথে একসাথে */
    if (s->state != US_NEW && s->state != US_LISTEN) {
        spin_unlock_irqrestore(&unix_lock, fl);
        return -EINVAL;
    }
    s->state = US_LISTEN;
    set_owner(s);
    s->backlog = backlog < 1 ? 1 : backlog > UNIX_BACKLOG ? UNIX_BACKLOG : backlog;
    spin_unlock_irqrestore(&unix_lock, fl);
    return 0;
}

int unix_connect(struct vnode *vn, const char *path)
{
    struct usock *s = (struct usock *)vn->fs_data, *l, *a;
    struct upipe *p1, *p2;
    uint64_t fl;
    int i;
    if (s->state != US_NEW) return s->state == US_CONNECTED ? -EISCONN : -EINVAL;
    a = usock_new();
    p1 = upipe_new();
    p2 = upipe_new();
    if (!a || !p1 || !p2) {
        kfree(a);
        if (p1) { kfree(p1->buf); kfree(p1); }
        if (p2) { kfree(p2->buf); kfree(p2); }
        return -ENOMEM;
    }
    fl = spin_lock_irqsave(&unix_lock);
    if (s->state != US_NEW) {                    /* ধাপ ৩৬ভ: ওপরের দেখার পরে অন্য থ্রেড connect/listen করে থাকতে পারে */
        int st = s->state;
        spin_unlock_irqrestore(&unix_lock, fl);
        kfree(a);
        kfree(p1->buf); kfree(p1); kfree(p2->buf); kfree(p2);
        return st == US_CONNECTED ? -EISCONN : -EINVAL;
    }
    i = find_name(path);
    l = i >= 0 ? names[i] : NULL;
    if (!l || l->state != US_LISTEN) {
        spin_unlock_irqrestore(&unix_lock, fl);
        kfree(a);
        kfree(p1->buf); kfree(p1); kfree(p2->buf); kfree(p2);
        return -ECONNREFUSED;
    }
    if (l->npending >= l->backlog) {
        spin_unlock_irqrestore(&unix_lock, fl);
        kfree(a);
        kfree(p1->buf); kfree(p1); kfree(p2->buf); kfree(p2);
        return -EAGAIN;
    }
    /* সার্ভারের দিকের নতুন socket (accept দেবে) — এখনই সংযুক্ত */
    s->rx = p1; s->tx = p2;
    a->rx = p2; a->tx = p1;
    s->peer = a; a->peer = s;
    s->state = a->state = US_CONNECTED;
    strcpy(a->path, l->path);
    a->peer_pid = a->pid;                        /* a এই থ্রেডই বানিয়েছে, অর্থাৎ যে connect করছে */
    a->peer_uid = a->uid;
    a->peer_gid = a->gid;
    s->peer_uid = a->uid = l->uid;
    s->peer_gid = a->gid = l->gid;
    s->peer_pid = a->pid = l->pid;               /* যে listen করেছে */
    l->pending[l->npending++] = a;
    atomic_inc32(&l->vn.rseq);                   /* ধাপ ৪০জ: EPOLLET */
    sched_event_key(ukey(l));                    /* ধাপ ৪১খ (ক্রম unix_lock → sched_lock) */
    spin_unlock_irqrestore(&unix_lock, fl);
    return 0;
}

int unix_accept(struct vnode *vn, struct vnode **out, int nonblock)
{
    struct usock *s = (struct usock *)vn->fs_data;
    for (;;) {
        uint64_t seen = unix_seen(s);
        uint64_t fl = spin_lock_irqsave(&unix_lock);
        if (s->state != US_LISTEN) {
            spin_unlock_irqrestore(&unix_lock, fl);
            return -EINVAL;
        }
        if (s->npending > 0) {
            struct usock *a = s->pending[0];
            s->npending--;
            memmove(s->pending, s->pending + 1, (size_t)s->npending * sizeof(s->pending[0]));
            spin_unlock_irqrestore(&unix_lock, fl);
            *out = &a->vn;
            return 0;
        }
        if (nonblock || s->nonblock) {
            spin_unlock_irqrestore(&unix_lock, fl);
            return -EAGAIN;
        }
        if (sched_should_abort()) {
            spin_unlock_irqrestore(&unix_lock, fl);
            return -EINTR;
        }
        spin_unlock_irqrestore(&unix_lock, fl);
        cpu_cli();
        unix_wait(s, seen);   /* ধাপ ৪১খ: শুধু এই socket-এর ঘটনায় (আগে sched_relax); IF = 1 করে ফেরে */
    }
}

int64_t unix_recv(struct vnode *vn, void *buf, size_t len, int dontwait)
{
    return unix_recv_scm(vn, buf, len, dontwait, 0, NULL);
}

int64_t unix_recv_scm(struct vnode *vn, void *buf, size_t len, int dontwait, int peek, struct unix_scm **scm)
{
    struct usock *s = (struct usock *)vn->fs_data;
    uint8_t *out = (uint8_t *)buf;
    if (len == 0) return 0;
    if (s->state != US_CONNECTED && s->state != US_CLOSED) return -ENOTCONN;
    for (;;) {
        struct upipe *p;
        uint64_t seen = unix_seen(s);
        uint32_t pk;   /* ধাপ ৪১খ */
        uint64_t fl = spin_lock_irqsave(&unix_lock);
        p = s->rx;
        if (p && p->count > 0) {
            size_t n = 0, head = p->head;
            struct unix_scm *m = p->scm;
            if (len > p->count) len = p->count;
            if (m && m->pos < p->rpos + len) {   /* ধাপ ৪০ছ: এই পড়ায় fd আছে — ঐ sendmsg-এর শেষে থামা */
                if (len > m->pos + m->len - p->rpos) len = (size_t)(m->pos + m->len - p->rpos);
            } else {
                m = NULL;
            }
            while (n < len) {
                size_t chunk = UNIX_BUF - head;
                if (chunk > len - n) chunk = len - n;
                memcpy(out + n, p->buf + head, chunk);
                head = (head + chunk) % UNIX_BUF;
                n += chunk;
            }
            if (!peek) {
                p->head = head;
                p->count -= n;
                p->rpos += n;
                if (s->peer) atomic_inc32(&s->peer->vn.wseq);   /* ধাপ ৪০জ: EPOLLET — অপর পক্ষে জায়গা হলো */
                if (m) {
                    scm_pop(p);
                    if (scm) {
                        *scm = m;
                    } else {                     /* read/recv: fd নেওয়ার জায়গা নেই — বন্ধ */
                        m->next = scm_dead;
                        scm_dead = m;
                    }
                }
            }
            pk = peek ? 0 : ukey(s->peer);
            spin_unlock_irqrestore(&unix_lock, fl);
            if (pk) sched_event_key(pk);         /* ধাপ ৪১খ: অপর পক্ষে জায়গা হলো */
            if (m && !peek && !scm) scm_drain();
            return (int64_t)n;
        }
        if (s->peer_closed || !p || p->closed) {
            spin_unlock_irqrestore(&unix_lock, fl);
            return 0;
        }
        if (dontwait || s->nonblock) {
            spin_unlock_irqrestore(&unix_lock, fl);
            return -EAGAIN;
        }
        if (sched_should_abort()) {
            spin_unlock_irqrestore(&unix_lock, fl);
            return -EINTR;
        }
        spin_unlock_irqrestore(&unix_lock, fl);
        cpu_cli();
        unix_wait(s, seen);   /* ধাপ ৪১খ: শুধু এই socket-এর ঘটনায় (আগে sched_relax); IF = 1 করে ফেরে */
    }
}

int64_t unix_send(struct vnode *vn, const void *buf, size_t len, int dontwait)
{
    return unix_send_scm(vn, buf, len, dontwait, NULL);
}

int64_t unix_send_scm(struct vnode *vn, const void *buf, size_t len, int dontwait, struct unix_scm **scm)
{
    struct usock *s = (struct usock *)vn->fs_data;
    const uint8_t *in = (const uint8_t *)buf;
    size_t done = 0;
    if (len == 0) return 0;
    if (s->state != US_CONNECTED && s->state != US_CLOSED) return -ENOTCONN;
    for (;;) {
        struct upipe *p;
        uint64_t seen = unix_seen(s);
        uint32_t pk;   /* ধাপ ৪১খ */
        uint64_t fl = spin_lock_irqsave(&unix_lock);
        p = s->tx;
        if (s->peer_closed || !p || p->closed) {
            spin_unlock_irqrestore(&unix_lock, fl);
            return done ? (int64_t)done : -EPIPE;
        }
        if (scm && *scm && p->count < UNIX_BUF && p->nscm < UNIX_SCM_MAX) {   /* ধাপ ৪০ছ: প্রথম বাইটের সাথে fd */
            struct unix_scm *m = *scm;
            m->next = NULL;
            m->pos = p->rpos + p->count;
            m->len = UNIX_BUF - p->count < len ? UNIX_BUF - p->count : len;
            if (p->scm_last) p->scm_last->next = m;
            else p->scm = m;
            p->scm_last = m;
            p->nscm++;
            *scm = NULL;
        }
        while (done < len && p->count < UNIX_BUF && !(scm && *scm)) {
            size_t tail = (p->head + p->count) % UNIX_BUF;
            size_t chunk = UNIX_BUF - tail;
            if (chunk > UNIX_BUF - p->count) chunk = UNIX_BUF - p->count;
            if (chunk > len - done) chunk = len - done;
            memcpy(p->buf + tail, in + done, chunk);
            p->count += chunk;
            done += chunk;
        }
        if (s->peer) atomic_inc32(&s->peer->vn.rseq);   /* ধাপ ৪০জ: EPOLLET */
        pk = ukey(s->peer);
        if (done == len) {
            spin_unlock_irqrestore(&unix_lock, fl);
            if (pk) sched_event_key(pk);         /* ধাপ ৪১খ: অপর পক্ষে ডেটা এল */
            return (int64_t)done;
        }
        if (dontwait || s->nonblock) {
            spin_unlock_irqrestore(&unix_lock, fl);
            if (pk && done) sched_event_key(pk);
            return done ? (int64_t)done : -EAGAIN;
        }
        if (done) {                              /* ধাপ ৩৪ঙ-৩খ: আংশিক লেখা — অন্য কোরের পাঠককে জাগানো */
            spin_unlock_irqrestore(&unix_lock, fl);
            if (pk) sched_event_key(pk);         /* ৪১খ: আগে sched_event() */
            fl = spin_lock_irqsave(&unix_lock);
        }
        if (sched_should_abort()) {
            spin_unlock_irqrestore(&unix_lock, fl);
            return done ? (int64_t)done : -EINTR;
        }
        spin_unlock_irqrestore(&unix_lock, fl);
        cpu_cli();
        unix_wait(s, seen);   /* ধাপ ৪১খ: শুধু এই socket-এর ঘটনায় (আগে sched_relax); IF = 1 করে ফেরে */
    }
}

static int64_t unix_vn_read(struct vnode *vn, uint64_t off, void *buf, size_t len)
{
    (void)off;
    return unix_recv(vn, buf, len, 0);
}

static int64_t unix_vn_write(struct vnode *vn, uint64_t off, const void *buf, size_t len)
{
    (void)off;
    return unix_send(vn, buf, len, 0);
}

static int unix_vn_poll(struct vnode *vn, int events)
{
    struct usock *s = (struct usock *)vn->fs_data;
    int r = 0;
    (void)events;
    if (s->state == US_LISTEN) return s->npending > 0 ? VFS_POLLIN : 0;
    if (s->state != US_CONNECTED && s->state != US_CLOSED) return 0;
    if ((s->rx && (s->rx->count > 0 || s->rx->closed)) || s->peer_closed) r |= VFS_POLLIN;
    if (s->peer_closed || (s->rx && s->rx->closed && s->tx && s->tx->closed)) r |= VFS_POLLHUP;
    else if (s->tx && s->tx->closed) r |= VFS_POLLOUT;          /* ধাপ ৪০থ: লেখা আটকাবে না (EPIPE) */
    else if (s->tx && s->tx->count < UNIX_BUF && s->tx->nscm < UNIX_SCM_MAX) r |= VFS_POLLOUT;
    return r;
}

static void unix_vn_release(struct vnode *vn)
{
    struct usock *s = (struct usock *)vn->fs_data;
    uint64_t fl = spin_lock_irqsave(&unix_lock);
    int i;
    if (s->state == US_LISTEN || s->path[0]) {
        for (i = 0; i < UNIX_NAMES; i++) if (names[i] == s) names[i] = NULL;
    }
    /* accept না হওয়া সংযোগগুলো বন্ধ */
    for (i = 0; i < s->npending; i++) {
        struct usock *a = s->pending[i];
        if (a->peer) { a->peer->peer_closed = 1; sched_event_key(ukey(a->peer)); a->peer->peer = NULL; }
        scm_purge(a->rx);
        upipe_put(a->rx);
        upipe_put(a->tx);
        kfree(a);
    }
    s->npending = 0;
    if (s->peer) {
        s->peer->peer_closed = 1;
        sched_event_key(ukey(s->peer));          /* ধাপ ৪১খ */
        s->peer->peer = NULL;
    }
    scm_purge(s->rx);                            /* ধাপ ৪০ছ: আমার না-পড়া fd আর কেউ পড়বে না */
    upipe_put(s->rx);
    upipe_put(s->tx);
    spin_unlock_irqrestore(&unix_lock, fl);
    kfree(s);
    scm_drain();
}

static const struct vnode_ops unix_ops = {
    unix_vn_read, unix_vn_write, NULL, NULL, NULL, NULL, NULL, unix_vn_release, unix_vn_poll, NULL /* rename (ধাপ ১৫ক) */, NULL /* setflags (ধাপ ১৯ছ) */, NULL /* setmode (ধাপ ৪০ঝ) */
};

/* ধাপ ৪০থ: আগে কিছুই করত না। SHUT_WR: অপর পক্ষ জমা বাইট পড়ে তারপর 0 (EOF) পায়, আমার লেখা EPIPE।
 * SHUT_RD: অপর পক্ষের লেখা EPIPE; আমি জমা বাইট পড়তে পারি, তারপর 0। */
int unix_shutdown(struct vnode *vn, int how)
{
    struct usock *s = (struct usock *)vn->fs_data;
    uint64_t fl;
    if (how < 0 || how > 2) return -EINVAL;
    fl = spin_lock_irqsave(&unix_lock);
    if (s->state != US_CONNECTED) {
        spin_unlock_irqrestore(&unix_lock, fl);
        return -ENOTCONN;
    }
    if (how != 0 && s->tx) s->tx->closed = 1;    /* SHUT_WR, SHUT_RDWR */
    if (how != 1 && s->rx) s->rx->closed = 1;    /* SHUT_RD, SHUT_RDWR */
    atomic_inc32(&s->vn.rseq);                   /* EPOLLET: দুই পক্ষেই নতুন খবর */
    atomic_inc32(&s->vn.wseq);
    if (s->peer) {
        atomic_inc32(&s->peer->vn.rseq);
        atomic_inc32(&s->peer->vn.wseq);
    }
    sched_event_key(ukey(s));                    /* ধাপ ৪১খ */
    if (s->peer) sched_event_key(ukey(s->peer));
    spin_unlock_irqrestore(&unix_lock, fl);
    return 0;
}

/* ধাপ ৪০থ: getsockopt(SOL_SOCKET, ...) — আগে Unix socket-এ ENOTSOCK। ফেরত লেখা বাইট বা -ERRNO */
int unix_getopt(struct vnode *vn, int name, int32_t out[3])
{
    struct usock *s = (struct usock *)vn->fs_data;
    switch (name) {
    case 3:  out[0] = 1; return 4;                              /* SO_TYPE: SOCK_STREAM */
    case 4:  out[0] = 0; return 4;                              /* SO_ERROR */
    case 7: case 8: out[0] = UNIX_BUF; return 4;                /* SO_SNDBUF, SO_RCVBUF */
    case 17:                                                    /* SO_PEERCRED: struct ucred { pid, uid, gid } */
        if (s->state != US_CONNECTED && s->state != US_CLOSED) return -ENOTCONN;
        out[0] = s->peer_pid;
        out[1] = (int32_t)s->peer_uid;                          /* ধাপ ৪২ড: আগে সবসময় root */
        out[2] = (int32_t)s->peer_gid;
        return 12;
    }
    return -ENOPROTOOPT;
}
