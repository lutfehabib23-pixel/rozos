/* rozOS — socket স্তর: BSD socket-এর অর্থ lwIP-এর raw API-র ওপর (ধাপ ৯)
 *
 * প্রতিটি socket একটা vnode (VNODE_SOCKET) — তাই fd টেবিলে বসে, read/write/close
 * সাধারণ ফাইলের মতোই চলে, fork-এ ভাগ হয়।
 *
 *   SOCK_STREAM (TCP): connect, bind, listen, accept, send, recv, shutdown
 *   SOCK_DGRAM  (UDP): bind, connect (ডিফল্ট ঠিকানা), sendto, recvfrom
 *   SOCK_RAW + IPPROTO_ICMP: ping-এর জন্য — recv-এ IP হেডার সহ (Linux-এর মতো)
 *   ধাপ ৩৭থ: AF_INET6 — TCP/UDP dual-stack (IPv4-ও চলে, ঠিকানা ::ffff:a.b.c.d; IPV6_V6ONLY দিলে শুধু IPv6),
 *   SOCK_RAW + IPPROTO_ICMPV6: ping6 — recv-এ IPv6 হেডার ছাড়া, checksum কার্নেল বসায় (Linux-এর মতো)
 *
 * lwIP-এর callback সবসময় netd থ্রেডে চলে; syscall-এর থ্রেড অপেক্ষা করে sched_block()
 * বা সময়সীমা থাকলে sched_sleep_ms() দিয়ে, callback তাকে sched_wake() করে।
 * কার্নেল মাঝপথে preempt হয় না আর ইন্টারাপ্ট lwIP ছোঁয় না, তাই এখানে lock লাগে না।
 * ঠিকানা (ip) সবসময় network byte order-এ, পোর্ট host order-এ। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/net.h>
#include <rozos/vfs.h>
#include <rozos/sched.h>
#include <rozos/timer.h>
#include <rozos/heap.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/spinlock.h>
#include <rozos/proc.h>                  /* ধাপ ৪০প: socket কোন প্রোগ্রামের (ফায়ারওয়াল) */
#include <arch/x86_64/cpu.h>

#include "lwip/tcp.h"
#include "lwip/udp.h"
#include "lwip/raw.h"
#include "lwip/pbuf.h"
#include "lwip/ip_addr.h"
#include "lwip/ip.h"                     /* ধাপ ৩৭থ: ip_current_header_tot_len (ICMPv6-এর হেডার বাদ) */
#include "lwip/netif.h"

#define DGRAM_QUEUE    32
#define ACCEPT_QUEUE   16
#define RXQ_MAX         8             /* ধাপ ২৫ক: rx-এর পরে আরো কয়টা শিকল */
#define RXQ_CHAIN_MAX   0xF000        /* এক শিকলে সর্বোচ্চ (u16 tot_len-এর নিচে) */
#define CONNECT_TIMEOUT_MS 20000

enum sock_state {
    SS_NEW = 0,
    SS_CONNECTING,
    SS_CONNECTED,
    SS_LISTENING,
    SS_CLOSED
};

struct dgram {
    struct pbuf *p;
    ip_addr_t ip;                     /* ধাপ ৩৭থ: IPv4 বা IPv6 (আগে uint32_t ip) */
    uint16_t port;
};

struct sock {
    struct vnode vn;
    int type, proto;
    int family;                       /* ধাপ ৩৭থ: AF_INET বা AF_INET6 */
    int v6only;                       /* ধাপ ৩৭থ: IPV6_V6ONLY */
    enum sock_state state;
    int err;                          /* জমে থাকা ত্রুটি (-ERRNO), SO_ERROR */
    int shut_w;                       /* TCP: আমরা লেখা শেষ করেছি (shutdown SHUT_WR) */
    int peer_closed;                  /* TCP: অপর পক্ষ লেখা শেষ করেছে */
    int bound;
    union {
        struct tcp_pcb *tcp;
        struct udp_pcb *udp;
        struct raw_pcb *raw;
    } pcb;
    struct pbuf *rx;                  /* TCP: না-পড়া ডেটা */
    /* ধাপ ২৫ক: window এখন ২৫৬ KiB, কিন্তু একটা pbuf শিকলের tot_len ১৬-বিট (৬৪ KiB) —
     * তাই বাকিটা আলাদা শিকলে, পরপর। rx খালি হলেই rx_more[0] সামনে আসে। */
    struct pbuf *rx_more[RXQ_MAX];
    int rx_more_n;
    struct dgram dq[DGRAM_QUEUE];     /* UDP/RAW */
    int dq_head, dq_count;
    struct sock *pending[ACCEPT_QUEUE];
    int npending, backlog;
    struct thread *waiter;
    uint64_t rcvtimeo, sndtimeo;      /* মিলিসেকেন্ড, 0 = চিরকাল */
    int nonblock;
    int poll_out;                     /* ধাপ ৩৬ব: শেষ বার lock ধরে দেখা POLLOUT (lock না পেলে এটা) */
    char fw_exe[PROC_EXE_MAX];        /* ধাপ ৪০প: যে প্রোগ্রাম socket বানিয়েছে (কার্নেলের হলে "") */
};

/* ধাপ ৪০প: ফায়ারওয়াল (firewall.c) — বাইরে যাওয়া: 0 = চলবে, -EACCES = এই প্রোগ্রামের নিষেধ */
int rozos_fw_out(const char *exe, const ip_addr_t *dst, uint16_t dport, int proto);

/* firewall.c: খোলা TCP/UDP pcb-এর arg (struct sock) থেকে প্রোগ্রামের পথ; NULL = জানা নেই */
const char *sock_fw_exe(const void *arg)
{
    const struct sock *s = (const struct sock *)arg;
    return s ? s->fw_exe : NULL;
}

static const struct vnode_ops sock_ops;

/* ধাপ ২৫ক: rx-এর সাথে জোড়া যায় কি (tot_len u16 উপচে না যায়) */
static int rx_fits(struct pbuf *chain, struct pbuf *p)
{
    return (uint32_t)chain->tot_len + p->tot_len <= RXQ_CHAIN_MAX;
}

/* rx খালি হলে পরের শিকল সামনে */
static void rx_promote(struct sock *s)
{
    int i;
    if (s->rx || s->rx_more_n == 0) return;
    s->rx = s->rx_more[0];
    for (i = 1; i < s->rx_more_n; i++) s->rx_more[i - 1] = s->rx_more[i];
    s->rx_more_n--;
}

static void rx_free_all(struct sock *s)
{
    int i;
    if (s->rx) pbuf_free(s->rx);
    for (i = 0; i < s->rx_more_n; i++) pbuf_free(s->rx_more[i]);
    s->rx = NULL;
    s->rx_more_n = 0;
}

/* ---------- সহায়ক ---------- */

static int lwip_err(err_t e)
{
    switch (e) {
    case ERR_OK:         return 0;
    case ERR_MEM:        return -ENOMEM;
    case ERR_BUF:        return -ENOBUFS;
    case ERR_TIMEOUT:    return -ETIMEDOUT;
    case ERR_RTE:        return -EHOSTUNREACH;
    case ERR_INPROGRESS: return -EINPROGRESS;
    case ERR_VAL:        return -EINVAL;
    case ERR_WOULDBLOCK: return -EAGAIN;
    case ERR_USE:        return -EADDRINUSE;
    case ERR_ALREADY:    return -EALREADY;
    case ERR_ISCONN:     return -EISCONN;
    case ERR_CONN:       return -ENOTCONN;
    case ERR_IF:         return -ENETDOWN;
    case ERR_ABRT:       return -ECONNABORTED;
    case ERR_RST:        return -ECONNRESET;
    case ERR_CLSD:       return -ENOTCONN;
    default:             return -EIO;
    }
}

static void wake(struct sock *s)
{
    if (s) {                                     /* ধাপ ৪০জ: EPOLLET — নতুন ডেটা/সংযোগ, বা পাঠানো পৌঁছে জায়গা */
        atomic_inc32(&s->vn.rseq);
        atomic_inc32(&s->vn.wseq);
        /* ধাপ ৪১খ: net_lock ব্যস্ত থাকলে sock_vn_poll এই মান দেখে; জাগার আগে টাটকা না করলে পাঠানোর জায়গার খবর হারাত */
        if (s->type == SOCK_STREAM && s->state == SS_CONNECTED) s->poll_out = s->pcb.tcp && tcp_sndbuf(s->pcb.tcp) > 0;
        sched_event_key(sched_event_key_of(s));  /* ধাপ ৪১খ: এই socket-এ poll/select/epoll (আগে প্রতিটা callback-এর শুরুতে sched_event) */
    }
    if (s && s->waiter) {
        sched_wake(s->waiter);
    }
}

/* ready(s) সত্য না হওয়া পর্যন্ত অপেক্ষা। timeout_ms = 0 মানে চিরকাল
 * ধাপ ৩৪ঙ-৫: ডাকা হয় net_lock ধরে। ঘুমানোর আগে অবস্থা (BLOCKED/SLEEPING) বসানো হয় lock-এর ভেতরে,
 * তারপর net_lock পুরো ছেড়ে schedule() — netd-র callback (wake) মাঝখানে এলে অবস্থা READY হয়ে যায়,
 * তাই সংকেত হারায় না (futex-এর মতো)। জেগে আবার net_lock। */
/* ধাপ ৪১ঙ: আগে একটাই s->waiter — একই socket-এ দুই থ্রেড অপেক্ষা করলে দ্বিতীয়জন প্রথমজনের জায়গা নিত, প্রথমজন আর জাগত না।
 * এখন socket-এর চাবিতে (ধাপ ৪১খ: wake() সেখানে জানায়) — যতজনই হোক সবাই জাগে। গণনা শর্ত দেখার আগে নেওয়া, তাই মাঝের
 * ঘটনা হারায় না; তবু সর্বোচ্চ ১ সেকেন্ড ঘুমিয়ে আবার দেখা (নিরাপত্তা) */
static int wait_for(struct sock *s, int (*ready)(struct sock *), uint64_t timeout_ms, int nonblock)
{
    uint64_t deadline = timeout_ms ? timer_uptime_ms() + timeout_ms : 0;

    for (;;) {
        struct ev_set w = EV_SET_INIT;
        uint64_t seen, ms = 1000;
        unsigned depth;
        ev_set_add(&w, sched_event_key_of(s));
        seen = sched_event_seen(&w);
        if (ready(s)) break;
        if (sched_should_abort()) {
            return -EINTR;
        }
        if (nonblock || s->nonblock) {
            return -EAGAIN;
        }
        if (deadline) {
            uint64_t now = timer_uptime_ms();
            if (now >= deadline) return -ETIMEDOUT;
            if (deadline - now < ms) ms = deadline - now;
        }
        depth = net_unlock_all();
        cpu_cli();
        sched_wait_event_key(&w, seen, ms);      /* IF = 1 করে ফেরে */
        net_relock(depth);
    }
    return 0;
}

static struct sock *sock_alloc(int type, int proto)
{
    struct sock *s = (struct sock *)kzalloc(sizeof(*s));
    if (!s) {
        return NULL;
    }
    s->type = type;
    s->proto = proto;
    s->vn.type = VNODE_SOCKET;
    s->vn.mode = 0777;
    s->vn.refcount = 1;
    s->vn.nlink = 0;
    s->vn.ops = &sock_ops;
    s->vn.fs_data = s;
    return s;
}

struct sock *sock_from_vnode(struct vnode *vn)
{
    /* ধাপ ৪১ঙ: শুধু এই ফাইলের socket — আগে Unix socket-কেও struct sock ভেবে পড়া হতো (ভুল ঠিকানা, ভুল তথ্য) */
    return (vn && vn->type == VNODE_SOCKET && vn->ops == &sock_ops) ? (struct sock *)vn->fs_data : NULL;
}

/* ---------- TCP callback ---------- */

static void tcp_setup(struct sock *s, struct tcp_pcb *pcb);
static void tcp_detach(struct tcp_pcb *pcb);

static err_t tcp_recv_cb(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    struct sock *s = (struct sock *)arg;
    (void)pcb;
    (void)err;
    if (!s) {
        if (p) pbuf_free(p);
        return ERR_OK;
    }
    if (!p) {
        s->peer_closed = 1;
        /* দুই দিকই শেষ: TIME_WAIT-এর পরে lwIP pcb নিজে মুক্ত করে, কোনো callback ছাড়া — এখনই ছেড়ে দেওয়া */
        if (s->shut_w) { tcp_detach(pcb); s->pcb.tcp = NULL; }
    } else if (!s->rx) {
        s->rx = p;
    } else if (s->rx_more_n == 0 && rx_fits(s->rx, p)) {
        pbuf_cat(s->rx, p);
    } else if (s->rx_more_n > 0 && rx_fits(s->rx_more[s->rx_more_n - 1], p)) {
        pbuf_cat(s->rx_more[s->rx_more_n - 1], p);      /* ধাপ ২৫ক */
    } else if (s->rx_more_n < RXQ_MAX) {
        s->rx_more[s->rx_more_n++] = p;
    } else {
        return ERR_MEM;                     /* জায়গা নেই: lwIP পরে আবার দেবে (refused data) */
    }
    wake(s);
    return ERR_OK;
}

static err_t tcp_sent_cb(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    (void)pcb;
    (void)len;
    wake((struct sock *)arg);
    return ERR_OK;
}

static void tcp_err_cb(void *arg, err_t err)
{
    struct sock *s = (struct sock *)arg;
    if (!s) {
        return;
    }
    s->pcb.tcp = NULL;                       /* lwIP pcb আগেই মুক্ত করেছে */
    if (s->state == SS_CONNECTING && err == ERR_RST) {
        s->err = -ECONNREFUSED;
    } else if (s->state == SS_CONNECTING && err == ERR_ABRT) {
        s->err = -ETIMEDOUT;
    } else {
        s->err = lwip_err(err);
    }
    s->state = SS_CLOSED;
    wake(s);
}

static err_t tcp_connected_cb(void *arg, struct tcp_pcb *pcb, err_t err)
{
    struct sock *s = (struct sock *)arg;
    (void)pcb;
    if (s) {
        s->state = err == ERR_OK ? SS_CONNECTED : SS_CLOSED;
        if (err != ERR_OK) s->err = lwip_err(err);
        wake(s);
    }
    return ERR_OK;
}

static err_t tcp_accept_cb(void *arg, struct tcp_pcb *newpcb, err_t err)
{
    struct sock *ls = (struct sock *)arg, *s;
    if (err != ERR_OK || !newpcb) {
        return ERR_VAL;
    }
    if (!ls || ls->npending >= ls->backlog || ls->npending >= ACCEPT_QUEUE) {
        tcp_abort(newpcb);
        return ERR_ABRT;
    }
    s = sock_alloc(SOCK_STREAM, IPPROTO_TCP);
    if (!s) {
        tcp_abort(newpcb);
        return ERR_ABRT;
    }
    s->family = ls->family;                      /* ধাপ ৩৭থ */
    memcpy(s->fw_exe, ls->fw_exe, sizeof(s->fw_exe));   /* ধাপ ৪০প */
    s->v6only = ls->v6only;
    s->state = SS_CONNECTED;
    s->bound = 1;
    tcp_setup(s, newpcb);
    ls->pending[ls->npending++] = s;
    wake(ls);
    return ERR_OK;
}

static void tcp_setup(struct sock *s, struct tcp_pcb *pcb)
{
    s->pcb.tcp = pcb;
    tcp_arg(pcb, s);
    tcp_recv(pcb, tcp_recv_cb);
    tcp_sent(pcb, tcp_sent_cb);
    tcp_err(pcb, tcp_err_cb);
}

/* ---------- UDP ও RAW callback ---------- */

static int dq_push(struct sock *s, struct pbuf *p, const ip_addr_t *ip, uint16_t port)
{
    struct dgram *d;
    if (s->dq_count >= DGRAM_QUEUE) {
        return 0;
    }
    d = &s->dq[(s->dq_head + s->dq_count) % DGRAM_QUEUE];
    d->p = p;
    ip_addr_copy(d->ip, *ip);                    /* ধাপ ৩৭থ (আগে d->ip = ip) */
    d->port = port;
    s->dq_count++;
    wake(s);
    return 1;
}

static void udp_recv_cb(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
    struct sock *s = (struct sock *)arg;
    (void)pcb;
    if (!s || !dq_push(s, p, addr, port)) {    /* ধাপ ৩৭থ: আগে ip_2_ip4(addr)->addr */
        pbuf_free(p);
    }
}

/* ICMP: lwIP-কেও প্যাকেটটা দেখতে দেওয়া (0 ফেরত), আমরা নিজের কপি রাখি */
static u8_t raw_recv_cb(void *arg, struct raw_pcb *pcb, struct pbuf *p, const ip_addr_t *addr)
{
    struct sock *s = (struct sock *)arg;
    struct pbuf *q;
    (void)pcb;
    if (!s) {
        return 0;
    }
    q = pbuf_clone(PBUF_RAW, PBUF_RAM, p);
    /* ধাপ ৩৭থ: ICMPv6 — Linux-এর মতো IPv6 হেডার (আর extension) বাদ দিয়ে শুধু ICMPv6 বার্তা */
    if (q && IP_IS_V6(addr) && pbuf_remove_header(q, ip_current_header_tot_len()) != 0) {
        pbuf_free(q);
        return 0;
    }
    if (q && !dq_push(s, q, addr, 0)) {         /* আগে ip_2_ip4(addr)->addr */
        pbuf_free(q);
    }
    return 0;
}

/* ---------- তৈরি ও বন্ধ ---------- */

static int sock_create_l(int domain, int type, int protocol, struct vnode **out)
{
    struct sock *s;
    int nonblock = (type & SOCK_NONBLOCK) != 0;

    type &= ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (domain != AF_INET && domain != AF_INET6) {    /* ধাপ ৩৭থ: AF_INET6 (আগে শুধু AF_INET) */
        return -EAFNOSUPPORT;
    }
    if (type == SOCK_STREAM && protocol != 0 && protocol != IPPROTO_TCP) return -EPROTONOSUPPORT;
    if (type == SOCK_DGRAM && protocol != 0 && protocol != IPPROTO_UDP) return -EPROTONOSUPPORT;
    if (type == SOCK_RAW && protocol != (domain == AF_INET6 ? IPPROTO_ICMPV6 : IPPROTO_ICMP)) return -EPROTONOSUPPORT;
    if (type != SOCK_STREAM && type != SOCK_DGRAM && type != SOCK_RAW) return -EPROTOTYPE;

    vfs_nobkl_ops(&sock_ops);                    /* ধাপ ৩৪ঙ-৫: নিজের lock আছে (net_lock) */
    s = sock_alloc(type, protocol);
    if (!s) {
        return -ENOMEM;
    }
    s->nonblock = nonblock;
    s->family = domain;
    {                                            /* ধাপ ৪০প */
        struct process *cp = proc_current();
        if (cp) memcpy(s->fw_exe, cp->exe, sizeof(s->fw_exe));
    }
    /* ধাপ ৩৭থ: AF_INET6-এর TCP/UDP pcb "ANY" ধরনের — IPv4 আর IPv6 দুটোই (Linux-এর ডিফল্ট dual-stack)।
     * AF_INET আগের মতোই tcp_new()/udp_new()/raw_new() (শুধু IPv4)। */
    if (type == SOCK_STREAM) {
        struct tcp_pcb *pcb = domain == AF_INET6 ? tcp_new_ip_type(IPADDR_TYPE_ANY) : tcp_new();
        if (!pcb) { kfree(s); return -ENOBUFS; }
        tcp_setup(s, pcb);
    } else if (type == SOCK_DGRAM) {
        s->pcb.udp = domain == AF_INET6 ? udp_new_ip_type(IPADDR_TYPE_ANY) : udp_new();
        if (!s->pcb.udp) { kfree(s); return -ENOBUFS; }
        udp_recv(s->pcb.udp, udp_recv_cb, s);
    } else if (domain == AF_INET6) {
        s->pcb.raw = raw_new_ip_type(IPADDR_TYPE_V6, IP6_NEXTH_ICMP6);
        if (!s->pcb.raw) { kfree(s); return -ENOBUFS; }
        s->pcb.raw->chksum_reqd = 1;             /* ICMPv6-এর checksum (pseudo-header সহ) কার্নেল বসায় */
        s->pcb.raw->chksum_offset = 2;
        raw_recv(s->pcb.raw, raw_recv_cb, s);
    } else {
        s->pcb.raw = raw_new(IP_PROTO_ICMP);
        if (!s->pcb.raw) { kfree(s); return -ENOBUFS; }
        raw_recv(s->pcb.raw, raw_recv_cb, s);
    }
    *out = &s->vn;
    return 0;
}

/* callback সরানো — LISTEN অবস্থার pcb-তে recv/sent/err বসানো যায় না (lwIP assert) */
static void tcp_detach(struct tcp_pcb *pcb)
{
    tcp_arg(pcb, NULL);
    if (pcb->state == LISTEN) {
        tcp_accept(pcb, NULL);
        return;
    }
    tcp_recv(pcb, NULL);
    tcp_sent(pcb, NULL);
    tcp_err(pcb, NULL);
}

static void sock_destroy(struct sock *s)
{
    int i;
    if (s->type == SOCK_STREAM) {
        if (s->pcb.tcp) {
            struct tcp_pcb *pcb = s->pcb.tcp;
            tcp_detach(pcb);
            if (s->state == SS_LISTENING) {
                tcp_close(pcb);
            } else if (tcp_close(pcb) != ERR_OK) {
                tcp_abort(pcb);                  /* মেমোরি না থাকলে সরাসরি RST */
            }
        }
        for (i = 0; i < s->npending; i++) {
            struct sock *c = s->pending[i];
            if (c->pcb.tcp) {
                tcp_detach(c->pcb.tcp);
                tcp_abort(c->pcb.tcp);
            }
            rx_free_all(c);                     /* ধাপ ২৫ক: rx_more সহ */
            kfree(c);
        }
        rx_free_all(s);
    } else {
        if (s->type == SOCK_DGRAM && s->pcb.udp) udp_remove(s->pcb.udp);
        if (s->type == SOCK_RAW && s->pcb.raw) raw_remove(s->pcb.raw);
        while (s->dq_count > 0) {
            pbuf_free(s->dq[s->dq_head].p);
            s->dq_head = (s->dq_head + 1) % DGRAM_QUEUE;
            s->dq_count--;
        }
    }
    kfree(s);
}

/* ---------- ধাপ ৩৭থ: ঠিকানা — struct sock_addr ↔ lwIP-এর ip_addr_t ---------- */

/* link-local (fe80::) ঠিকানায় কোন কার্ড — scope না দিলে: ডিফল্ট কার্ড (তাতে IPv6 থাকলে), নইলে প্রথম চালু কার্ড */
static struct netif *ll_netif(uint32_t scope)
{
    struct netif *nf;
    if (scope) return netif_get_by_index((u8_t)scope);
    if (netif_default && netif_is_up(netif_default) && netif_is_link_up(netif_default) &&
        ip6_addr_isvalid(netif_ip6_addr_state(netif_default, 0))) return netif_default;
    NETIF_FOREACH(nf) {
        if (netif_is_up(nf) && netif_is_link_up(nf) && nf->hwaddr_len == 6 &&
            ip6_addr_isvalid(netif_ip6_addr_state(nf, 0))) return nf;
    }
    return NULL;
}

/* ব্যবহারকারীর ঠিকানা → lwIP। AF_INET6 socket-এ ::ffff:a.b.c.d = IPv4 (v6only না হলে),
 * :: (সব) = দুই ধরনেরই (v6only না হলে)। ফেরত 0 বা -ERRNO */
static int addr_in(struct sock *s, const struct sock_addr *sa, ip_addr_t *out)
{
    if (s->family == AF_INET) {
        uint32_t v;
        if (sa->family != AF_INET) return -EAFNOSUPPORT;
        memcpy(&v, sa->a, 4);
        ip_addr_set_ip4_u32_val(*out, v);
        return 0;
    }
    if (sa->family != AF_INET6) return -EAFNOSUPPORT;
    {
        static const uint8_t mapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
        static const uint8_t zero[16];
        uint32_t w[4];
        if (!memcmp(sa->a, mapped, 12)) {
            if (s->v6only || s->type == SOCK_RAW) return -ENETUNREACH;
            memcpy(&w[0], sa->a + 12, 4);
            ip_addr_set_ip4_u32_val(*out, w[0]);
            return 0;
        }
        if (!memcmp(sa->a, zero, 16) && !s->v6only && s->type != SOCK_RAW) {
            ip_addr_copy(*out, *IP_ANY_TYPE);
            return 0;
        }
        memcpy(w, sa->a, 16);
        IP_ADDR6(out, w[0], w[1], w[2], w[3]);
        if (ip6_addr_lacks_zone(ip_2_ip6(out), IP6_UNICAST)) {
            struct netif *nf = ll_netif(sa->scope);
            if (!nf) return sa->scope ? -ENODEV : -ENETUNREACH;
            ip6_addr_assign_zone(ip_2_ip6(out), IP6_UNICAST, nf);
        }
        return 0;
    }
}

/* lwIP → ব্যবহারকারীর ঠিকানা, socket-এর family-তে */
static void addr_out(struct sock *s, const ip_addr_t *ip, uint16_t port, struct sock_addr *sa)
{
    memset(sa, 0, sizeof(*sa));
    sa->family = (uint16_t)s->family;
    sa->port = port;
    if (!ip) return;
    if (s->family == AF_INET) {
        if (IP_IS_V4(ip)) memcpy(sa->a, &ip_2_ip4(ip)->addr, 4);
        return;
    }
    if (IP_IS_V6(ip)) {
        memcpy(sa->a, &ip_2_ip6(ip)->addr[0], 16);
        if (ip6_addr_has_zone(ip_2_ip6(ip)) && ip6_addr_islinklocal(ip_2_ip6(ip))) sa->scope = ip6_addr_zone(ip_2_ip6(ip));
    } else if (IP_IS_V4(ip) && !ip4_addr_isany(ip_2_ip4(ip))) {
        sa->a[10] = 0xff;                        /* ::ffff:a.b.c.d */
        sa->a[11] = 0xff;
        memcpy(sa->a + 12, &ip_2_ip4(ip)->addr, 4);
    }                                            /* ANY ধরন বা 0.0.0.0 → :: */
}

/* ---------- সংযোগ ---------- */

static int not_connecting(struct sock *s) { return s->state != SS_CONNECTING; }

/* ধাপ ৩৭থ: ঠিকানা struct sock_addr (আগে uint32_t ip, uint16_t port; ip_addr_set_ip4_u32(&a, ip)) */
static int sock_bind_l(struct sock *s, const struct sock_addr *sa)
{
    ip_addr_t a;
    uint16_t port = sa->port;
    err_t e;
    int r = addr_in(s, sa, &a);
    if (r < 0) return r;
    if (s->type == SOCK_STREAM) {
        if (!s->pcb.tcp || s->state != SS_NEW) return -EINVAL;
        e = tcp_bind(s->pcb.tcp, &a, port);
    } else if (s->type == SOCK_DGRAM) {
        e = udp_bind(s->pcb.udp, &a, port);
    } else {
        e = raw_bind(s->pcb.raw, &a);
    }
    if (e == ERR_OK) s->bound = 1;
    return lwip_err(e);
}

static int sock_connect_l(struct sock *s, const struct sock_addr *sa)   /* ধাপ ৩৭থ: আগে (s, ip, port) */
{
    ip_addr_t a;
    uint16_t port = sa->port;
    int r = addr_in(s, sa, &a);
    if (r < 0) return r;

    if (s->type == SOCK_DGRAM) return lwip_err(udp_connect(s->pcb.udp, &a, port));
    if (s->type == SOCK_RAW) return lwip_err(raw_connect(s->pcb.raw, &a));

    if (s->state == SS_CONNECTED) return -EISCONN;
    if (s->state == SS_CONNECTING) return -EALREADY;
    if (s->state != SS_NEW || !s->pcb.tcp) return -EINVAL;
    r = rozos_fw_out(s->fw_exe, &a, port, 1);   /* ধাপ ৪০প: এই প্রোগ্রামের বাইরে যাওয়া নিষেধ? */
    if (r < 0) return r;
    s->err = 0;
    s->state = SS_CONNECTING;
    r = lwip_err(tcp_connect(s->pcb.tcp, &a, port, tcp_connected_cb));
    if (r < 0) {
        s->state = SS_NEW;
        return r;
    }
    if (s->nonblock) return -EINPROGRESS;
    r = wait_for(s, not_connecting, CONNECT_TIMEOUT_MS, 0);
    if (r == -ETIMEDOUT && s->pcb.tcp) {
        struct tcp_pcb *pcb = s->pcb.tcp;
        tcp_detach(pcb);
        tcp_abort(pcb);
        s->pcb.tcp = NULL;
        s->state = SS_CLOSED;
        return -ETIMEDOUT;
    }
    if (r < 0) return r;
    if (s->state != SS_CONNECTED) {
        r = s->err ? s->err : -ECONNREFUSED;
        s->err = 0;
        return r;
    }
    return 0;
}

static int sock_listen_l(struct sock *s, int backlog)
{
    struct tcp_pcb *lp;
    if (s->type != SOCK_STREAM) return -EOPNOTSUPP;
    if (s->state == SS_LISTENING) { s->backlog = backlog; return 0; }
    if (s->state != SS_NEW || !s->pcb.tcp) return -EINVAL;
    if (!s->bound) {
        struct sock_addr any;                    /* ধাপ ৩৭থ: সব ঠিকানা, যে কোনো পোর্ট (আগে sock_bind_l(s, 0, 0)) */
        int r;
        memset(&any, 0, sizeof(any));
        any.family = (uint16_t)s->family;
        r = sock_bind_l(s, &any);
        if (r < 0) return r;
    }
    if (backlog < 1) backlog = 1;
    if (backlog > ACCEPT_QUEUE) backlog = ACCEPT_QUEUE;
    tcp_detach(s->pcb.tcp);
    lp = tcp_listen_with_backlog(s->pcb.tcp, (u8_t)backlog);
    if (!lp) {
        tcp_setup(s, s->pcb.tcp);
        return -ENOBUFS;
    }
    s->pcb.tcp = lp;
    s->backlog = backlog;
    s->state = SS_LISTENING;
    tcp_arg(lp, s);
    tcp_accept(lp, tcp_accept_cb);
    return 0;
}

static int has_pending(struct sock *s) { return s->npending > 0; }

static int sock_accept_l(struct sock *s, struct vnode **out, struct sock_addr *sa)
{
    struct sock *c;
    int r;
    if (s->state != SS_LISTENING) return -EINVAL;
    r = wait_for(s, has_pending, s->rcvtimeo, 0);
    if (r < 0) return r == -ETIMEDOUT ? -EAGAIN : r;
    c = s->pending[0];
    memmove(&s->pending[0], &s->pending[1], sizeof(s->pending[0]) * (size_t)(s->npending - 1));
    s->npending--;
    if (sa) {                                    /* ধাপ ৩৭থ (আগে *ip = ip_2_ip4(&remote_ip)->addr, *port) */
        if (c->pcb.tcp) addr_out(s, &c->pcb.tcp->remote_ip, c->pcb.tcp->remote_port, sa);
        else addr_out(s, NULL, 0, sa);
    }
    *out = &c->vn;
    return 0;
}

/* ---------- ডেটা ---------- */

static int tcp_writable(struct sock *s)
{
    return !s->pcb.tcp || s->err || s->state != SS_CONNECTED || tcp_sndbuf(s->pcb.tcp) > 0;
}

static int tcp_readable(struct sock *s)
{
    return s->rx || s->peer_closed || s->err || s->state != SS_CONNECTED;
}

static int dgram_ready(struct sock *s) { return s->dq_count > 0; }

static int64_t sock_send_l(struct sock *s, const void *buf, size_t len, int flags,
                  const struct sock_addr *to)    /* ধাপ ৩৭থ: আগে (…, int has_addr, uint32_t ip, uint16_t port) */
{
    const uint8_t *p = (const uint8_t *)buf;
    int dontwait = (flags & MSG_DONTWAIT) != 0;

    if (s->type == SOCK_STREAM) {
        size_t done = 0;
        if (s->state != SS_CONNECTED) return s->err ? s->err : -ENOTCONN;
        if (s->shut_w) return -EPIPE;                /* ধাপ ৪১ঙ: shutdown(SHUT_WR)-এর পরে (Linux-এর মতো) */
        while (done < len) {
            size_t room, n;
            err_t e;
            int r = wait_for(s, tcp_writable, s->sndtimeo, dontwait);
            if (r < 0) return done ? (int64_t)done : r;
            if (!s->pcb.tcp || s->state != SS_CONNECTED) {
                r = s->err ? s->err : -ECONNRESET;
                return done ? (int64_t)done : r;
            }
            room = tcp_sndbuf(s->pcb.tcp);
            n = len - done;
            if (n > room) n = room;
            if (n > 0xFFFF) n = 0xFFFF;
            e = tcp_write(s->pcb.tcp, p + done, (u16_t)n, TCP_WRITE_FLAG_COPY);
            if (e == ERR_MEM) {
                tcp_output(s->pcb.tcp);
                {                                    /* ৩৪ঙ-৫: ঘুমের সময় net_lock ছাড়া (netd-কে চলতে দেওয়া) */
                    unsigned d = net_unlock_all();
                    sched_sleep_ms(1);               /* কিউ খালি হওয়ার সুযোগ */
                    net_relock(d);
                }
                continue;
            }
            if (e != ERR_OK) return done ? (int64_t)done : lwip_err(e);
            done += n;
            tcp_output(s->pcb.tcp);
        }
        return (int64_t)done;
    } else {
        struct pbuf *pb;
        ip_addr_t a;
        err_t e;
        int has_addr = to != NULL;
        uint16_t port = to ? to->port : 0;
        if (len > 65000) return -EMSGSIZE;
        if (to) {
            int r = addr_in(s, to, &a);
            if (r < 0) return r;
            if (s->family == AF_INET6 && ip_addr_isany(&a)) return -EINVAL;   /* :: -এ পাঠানো যায় না */
        }
        {                                        /* ধাপ ৪০প: ফায়ারওয়াল — প্রতি পাঠানোয় (নিয়ম না থাকলে সাথে সাথে ফেরে) */
            const ip_addr_t *d = has_addr ? &a : s->type == SOCK_DGRAM ? &s->pcb.udp->remote_ip : &s->pcb.raw->remote_ip;
            int r = rozos_fw_out(s->fw_exe, d, s->type == SOCK_DGRAM ? (has_addr ? port : s->pcb.udp->remote_port) : 0,
                                 s->type == SOCK_DGRAM ? 2 : 3);
            if (r < 0) return r;
        }
        pb = pbuf_alloc(s->type == SOCK_RAW ? PBUF_IP : PBUF_TRANSPORT, (u16_t)len, PBUF_RAM);
        if (!pb) return -ENOBUFS;
        memcpy(pb->payload, p, len);
        if (s->type == SOCK_DGRAM) {
            if (has_addr) e = udp_sendto(s->pcb.udp, pb, &a, port);
            else if (!ip_addr_isany(&s->pcb.udp->remote_ip)) e = udp_send(s->pcb.udp, pb);
            else e = ERR_CONN;
        } else {
            if (has_addr) e = raw_sendto(s->pcb.raw, pb, &a);
            else e = raw_send(s->pcb.raw, pb);
        }
        pbuf_free(pb);
        if (e == ERR_CONN) return -EDESTADDRREQ;
        return e == ERR_OK ? (int64_t)len : lwip_err(e);
    }
}

static int64_t sock_recv_l(struct sock *s, void *buf, size_t len, int flags, struct sock_addr *from)
{                                                /* ধাপ ৩৭থ: আগে (…, uint32_t *ip, uint16_t *port) */
    int peek = (flags & MSG_PEEK) != 0, r;

    if (s->type == SOCK_STREAM) {
        u16_t n;
        if (s->state == SS_NEW || s->state == SS_LISTENING) return -ENOTCONN;
        r = wait_for(s, tcp_readable, s->rcvtimeo, (flags & MSG_DONTWAIT) != 0);
        if (r < 0) return r == -ETIMEDOUT ? -EAGAIN : r;
        if (!s->rx) {
            if (s->peer_closed) return 0;           /* EOF */
            r = s->err;
            s->err = 0;
            return r ? r : 0;
        }
        if (len > 0xFFFF) len = 0xFFFF;
        n = pbuf_copy_partial(s->rx, buf, (u16_t)len, 0);
        if (!peek) {
            s->rx = pbuf_free_header(s->rx, n);
            rx_promote(s);                          /* ধাপ ২৫ক */
            if (s->pcb.tcp) tcp_recved(s->pcb.tcp, n);
        }
        if (from) {
            if (s->pcb.tcp) addr_out(s, &s->pcb.tcp->remote_ip, s->pcb.tcp->remote_port, from);
            else addr_out(s, NULL, 0, from);
        }
        return n;
    } else {
        struct dgram *d;
        u16_t n;
        r = wait_for(s, dgram_ready, s->rcvtimeo, (flags & MSG_DONTWAIT) != 0);
        if (r < 0) return r == -ETIMEDOUT ? -EAGAIN : r;
        d = &s->dq[s->dq_head];
        n = pbuf_copy_partial(d->p, buf, (u16_t)(len > 0xFFFF ? 0xFFFF : len), 0);
        if (from) addr_out(s, &d->ip, d->port, from);
        if (!peek) {
            pbuf_free(d->p);
            s->dq_head = (s->dq_head + 1) % DGRAM_QUEUE;
            s->dq_count--;
        }
        return n;
    }
}

static int sock_shutdown_l(struct sock *s, int how)
{
    if (s->type != SOCK_STREAM) return 0;
    if (!s->pcb.tcp || s->state != SS_CONNECTED) return -ENOTCONN;
    {
        int r = 0;
        if (how == 2 || (how == 1 && s->peer_closed)) {
            /* tcp_close/tcp_shutdown pcb মুক্ত করতে পারে — তাই আগে আমাদের pointer মোছা */
            struct tcp_pcb *pcb = s->pcb.tcp;
            s->pcb.tcp = NULL;
            s->peer_closed = 1;
            s->shut_w = 1;
            tcp_detach(pcb);
            if (tcp_close(pcb) != ERR_OK) tcp_abort(pcb);
        } else if (how == 1) {
            if (s->shut_w) return 0;
            r = lwip_err(tcp_shutdown(s->pcb.tcp, 0, 1));
            if (!r) s->shut_w = 1;
        } else {
            s->peer_closed = 1;                      /* SHUT_RD: এরপর read 0 (আগের মতো পড়ার দিক বন্ধ) */
        }
        wake(s);                                 /* ধাপ ৪১খ: এই socket-এ poll করা অন্য থ্রেড দেখুক */
        return r;
    }
}

/* ধাপ ৩৭থ: আগে (…, uint32_t *ip, uint16_t *port) আর ip_2_ip4(...)->addr */
static int sock_name_l(struct sock *s, int peer, struct sock_addr *sa)
{
    addr_out(s, NULL, 0, sa);
    if (s->type == SOCK_STREAM && s->pcb.tcp) {
        if (peer && s->state != SS_CONNECTED) return -ENOTCONN;
        addr_out(s, peer ? &s->pcb.tcp->remote_ip : &s->pcb.tcp->local_ip,
                 peer ? s->pcb.tcp->remote_port : s->pcb.tcp->local_port, sa);
    } else if (s->type == SOCK_DGRAM && s->pcb.udp) {
        if (peer && ip_addr_isany(&s->pcb.udp->remote_ip)) return -ENOTCONN;
        addr_out(s, peer ? &s->pcb.udp->remote_ip : &s->pcb.udp->local_ip,
                 peer ? s->pcb.udp->remote_port : s->pcb.udp->local_port, sa);
    } else if (peer) {
        return -ENOTCONN;
    }
    return 0;
}

/* struct timeval (সেকেন্ড, মাইক্রোসেকেন্ড) → মিলিসেকেন্ড */
static uint64_t timeval_ms(const void *val, size_t len)
{
    int64_t tv[2];
    if (len < sizeof(tv)) return 0;
    memcpy(tv, val, sizeof(tv));
    if (tv[0] < 0 || tv[1] < 0) return 0;
    return (uint64_t)tv[0] * 1000 + (uint64_t)tv[1] / 1000;
}

static int sock_setopt_l(struct sock *s, int level, int name, const void *val, size_t len)
{
    int on = 0;
    if (len >= sizeof(int)) memcpy(&on, val, sizeof(int));
    if (level == SOL_SOCKET) {
        switch (name) {
        case SO_RCVTIMEO: s->rcvtimeo = timeval_ms(val, len); return 0;
        case SO_SNDTIMEO: s->sndtimeo = timeval_ms(val, len); return 0;
        case SO_REUSEADDR:
        case SO_KEEPALIVE:
        case SO_BROADCAST: {
            struct ip_pcb *ipcb = s->type == SOCK_STREAM ? (struct ip_pcb *)(void *)s->pcb.tcp :
                                  s->type == SOCK_DGRAM ? (struct ip_pcb *)(void *)s->pcb.udp :
                                  (struct ip_pcb *)(void *)s->pcb.raw;
            u8_t opt = name == SO_REUSEADDR ? SOF_REUSEADDR : name == SO_KEEPALIVE ? SOF_KEEPALIVE : SOF_BROADCAST;
            if (!ipcb) return -EINVAL;
            if (on) ip_set_option(ipcb, opt);
            else ip_reset_option(ipcb, opt);
            return 0;
        }
        }
        return -ENOPROTOOPT;
    }
    /* ধাপ ৩৭থ: IPV6_V6ONLY — bind/connect-এর আগে; শুধু IPv6 (pcb-র ধরন V6)। বাঁধা হয়ে গেলে বদলানো নয় */
    if (level == IPPROTO_IPV6 && name == IPV6_V6ONLY && s->family == AF_INET6 && s->type != SOCK_RAW) {
        struct ip_pcb *ipcb = s->type == SOCK_STREAM ? (struct ip_pcb *)(void *)s->pcb.tcp :
                              (struct ip_pcb *)(void *)s->pcb.udp;
        if (!ipcb) return -EINVAL;
        if (s->bound || (s->type == SOCK_STREAM && s->state != SS_NEW)) return -EINVAL;
        s->v6only = on != 0;
        IP_SET_TYPE_VAL(ipcb->local_ip, on ? IPADDR_TYPE_V6 : IPADDR_TYPE_ANY);
        IP_SET_TYPE_VAL(ipcb->remote_ip, on ? IPADDR_TYPE_V6 : IPADDR_TYPE_ANY);
        return 0;
    }
    if (level == IPPROTO_TCP && name == 1 /* TCP_NODELAY */ && s->type == SOCK_STREAM && s->pcb.tcp) {
        if (on) tcp_nagle_disable(s->pcb.tcp);
        else tcp_nagle_enable(s->pcb.tcp);
        return 0;
    }
    return -ENOPROTOOPT;
}

static int sock_getopt_l(struct sock *s, int level, int name, void *val, size_t *len)
{
    int v;
    if (level == IPPROTO_IPV6 && name == IPV6_V6ONLY && s->family == AF_INET6 && *len >= sizeof(int)) {
        v = s->v6only;                           /* ধাপ ৩৭থ */
        memcpy(val, &v, sizeof(int));
        *len = sizeof(int);
        return 0;
    }
    if (level != SOL_SOCKET || *len < sizeof(int)) return -ENOPROTOOPT;
    switch (name) {
    case SO_ERROR: v = -s->err; s->err = 0; break;
    case 3 /* SO_TYPE */: v = s->type; break;
    default: return -ENOPROTOOPT;
    }
    memcpy(val, &v, sizeof(int));
    *len = sizeof(int);
    return 0;
}

/* ---------- vnode ops: read/write/close সাধারণ fd দিয়ে ---------- */

static int64_t sock_vn_read(struct vnode *vn, uint64_t off, void *buf, size_t len)
{
    (void)off;
    return sock_recv((struct sock *)vn->fs_data, buf, len, 0, NULL);
}

static int64_t sock_vn_write(struct vnode *vn, uint64_t off, const void *buf, size_t len)
{
    (void)off;
    return sock_send((struct sock *)vn->fs_data, buf, len, 0, NULL);
}

static void sock_vn_release(struct vnode *vn)
{
    net_lock_enter();                            /* ধাপ ৩৪ঙ-৫ */
    sock_destroy((struct sock *)vn->fs_data);
    net_lock_exit();
}

/* ধাপ ১৩: poll() — এখনই পড়া/লেখা যাবে কিনা (আটকে না থেকে) */
static int sock_vn_poll_l(struct vnode *vn, int events)
{
    struct sock *s = (struct sock *)vn->fs_data;
    int r = 0;
    (void)events;
    if (s->err) r |= VFS_POLLERR;
    if (s->type == SOCK_STREAM) {
        if (s->state == SS_LISTENING) {
            if (s->npending > 0) r |= VFS_POLLIN;
        } else if (s->state == SS_CONNECTED) {
            if (s->rx || s->peer_closed) r |= VFS_POLLIN;
            if (s->peer_closed) r |= VFS_POLLHUP;
            if (s->pcb.tcp && tcp_sndbuf(s->pcb.tcp) > 0) r |= VFS_POLLOUT;
            s->poll_out = (r & VFS_POLLOUT) != 0;   /* ধাপ ৩৬ব */
        } else if (s->state != SS_NEW && s->state != SS_CONNECTING) {
            r |= VFS_POLLIN | VFS_POLLHUP;          /* বন্ধ: read() সাথে সাথে 0 দেবে */
        }
    } else {
        if (s->dq_count > 0) r |= VFS_POLLIN;
        r |= VFS_POLLOUT;
    }
    return r;
}

/* ---------- ধাপ ৩৪ঙ-৫: বাইরের মুখ — প্রতিটা net_lock ধরে (BKL ছাড়া syscall) ----------
 * lwIP (NO_SYS) এক সময়ে একজনই ছোঁয় — netd বা এই ফাংশনগুলো। callback চলে netd-র ভেতরে (lock ধরা)। */
static int sock_vn_poll(struct vnode *vn, int events)
{
    int r;
    /* ধাপ ৩৬ট: poll() প্রতি ঘটনায় (আর ১০ ms-এ) সব fd আবার দেখে। net_lock ব্যস্ত থাকলে এখানে অপেক্ষা করলে
     * (kmutex_lock → sched_relax) আর ছাড়ার সময় sched_event সবাইকে জাগালে — socket-এ poll করা প্রতিটা
     * প্রোগ্রাম (rozdropletd: UDP + TCP listen) netd-র সাথে লড়ে, ঘটনার ঢেউ তৈরি হয়: ডিস্ক/মাউস ধীর।
     * এখন শুধু চেষ্টা: না পেলে "এখনো কিছু নেই" — poll_wait পরের জাগায় (≤ ১০ ms) আবার দেখে। */
    /* ধাপ ৩৬ব: আগে lock না পেলে সোজা 0 — poll(…, 0) (খেলা, rozdroplet-এর লুপ) ভাবত "কিছু নেই", ডেটা থাকলেও;
     * netd ব্যস্ত থাকলে (বড় ডাউনলোড) বারবার, তাই পড়া পিছিয়ে যেত। এখন: (১) অল্প ক'বার আবার চেষ্টা
     * (ঘুম বা sched_event নয়, শুধু cpu_pause — ~কয়েক µs), (২) তবুও না পেলে lock ছাড়া দেখা: rx / pending /
     * dq_count / err / peer_closed — সাধারণ সংখ্যা আর পয়েন্টার, শুধু পড়া (sock নিজে fd ধরে থাকায় থাকে)।
     * শুধু tcp_sndbuf (pcb — netd মুক্ত করতে পারে) ছোঁয়া নয়: POLLOUT শেষ বার lock ধরে যা দেখা গেছিল। */
    {
        int k;
        for (k = 0; k < 32; k++) {
            if (net_lock_try()) {
                r = sock_vn_poll_l(vn, events);
                net_lock_exit();
                return r;
            }
            cpu_pause();
        }
    }
    {
        struct sock *s = (struct sock *)vn->fs_data;
        r = 0;
        if (!s) return 0;
        __asm__ volatile("" ::: "memory");
        if (s->err) r |= VFS_POLLERR;
        if (s->type == SOCK_STREAM) {
            if (s->state == SS_LISTENING) {
                if (s->npending > 0) r |= VFS_POLLIN;
            } else if (s->state == SS_CONNECTED) {
                if (s->rx || s->peer_closed) r |= VFS_POLLIN;
                if (s->peer_closed) r |= VFS_POLLHUP;
                if (s->poll_out) r |= VFS_POLLOUT;
            } else if (s->state != SS_NEW && s->state != SS_CONNECTING) {
                r |= VFS_POLLIN | VFS_POLLHUP;
            }
        } else {
            if (s->dq_count > 0) r |= VFS_POLLIN;
            r |= VFS_POLLOUT;
        }
    }
    return r;
}

#define NET_WRAP(rt, name, params, args)            \
    rt name params                                  \
    {                                               \
        rt r_;                                      \
        net_lock_enter();                           \
        r_ = name##_l args;                         \
        net_lock_exit();                            \
        return r_;                                  \
    }

NET_WRAP(int, sock_create, (int domain, int type, int protocol, struct vnode **out), (domain, type, protocol, out))
/* ধাপ ৩৭থ: ঠিকানা struct sock_addr (আগে uint32_t ip, uint16_t port) */
NET_WRAP(int, sock_bind, (struct sock *s, const struct sock_addr *a), (s, a))
NET_WRAP(int, sock_connect, (struct sock *s, const struct sock_addr *a), (s, a))
NET_WRAP(int, sock_listen, (struct sock *s, int backlog), (s, backlog))
NET_WRAP(int, sock_accept, (struct sock *s, struct vnode **out, struct sock_addr *a), (s, out, a))
/* ধাপ ৪১খ: পাঠানো/পড়ার পরে শুধু netd-কে জাগানো (lwIP-এর টাইমার, loopback) — আগে syscall-এর শেষে সবাই জাগত */
#define NET_WRAP_IO(name, params, args)             \
    int64_t name params                             \
    {                                               \
        int64_t r_;                                 \
        net_lock_enter();                           \
        r_ = name##_l args;                         \
        net_lock_exit();                            \
        sched_event_key(EVK_NET);                   \
        sched_event_told();                         \
        return r_;                                  \
    }
NET_WRAP_IO(sock_send, (struct sock *s, const void *buf, size_t len, int flags, const struct sock_addr *to),
            (s, buf, len, flags, to))
NET_WRAP_IO(sock_recv, (struct sock *s, void *buf, size_t len, int flags, struct sock_addr *from),
            (s, buf, len, flags, from))
NET_WRAP(int, sock_shutdown, (struct sock *s, int how), (s, how))
NET_WRAP(int, sock_name, (struct sock *s, int peer, struct sock_addr *a), (s, peer, a))
NET_WRAP(int, sock_setopt, (struct sock *s, int level, int name, const void *val, size_t len), (s, level, name, val, len))
NET_WRAP(int, sock_getopt, (struct sock *s, int level, int name, void *val, size_t *len), (s, level, name, val, len))

static const struct vnode_ops sock_ops = {
    sock_vn_read,
    sock_vn_write,
    NULL, NULL, NULL, NULL, NULL,
    sock_vn_release,
    sock_vn_poll, NULL /* rename (ধাপ ১৫ক) */, NULL /* setflags (ধাপ ১৯ছ) */, NULL /* setmode (ধাপ ৪০ঝ) */
};

/* ধাপ ৩৬ঢ: fcntl(F_SETFL, O_NONBLOCK) — শুধু এই (inet) socket-এর vnode হলে; unix socket-এর vnode আলাদা */
int sock_vn_is_inet(struct vnode *vn) { return vn && vn->ops == &sock_ops; }

void sock_vn_set_nonblock(struct vnode *vn, int on)
{
    struct sock *s;
    if (!vn || vn->ops != &sock_ops) return;
    s = (struct sock *)vn->fs_data;
    if (s) s->nonblock = on ? 1 : 0;
}

