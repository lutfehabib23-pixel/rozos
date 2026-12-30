/* rozOS — নেটওয়ার্ক syscall (Linux x86-64 নম্বর) ও rozOS-এর নিজস্ব netinfo/netconfig
 *
 * socket fd সাধারণ fd-ই (vnode VNODE_SOCKET), তাই read/write/close আগের syscall দিয়েই চলে।
 * ইউজারের বাফার সবসময় কার্নেলের বাউন্স-বাফারে কপি হয় (sys_fs.c-র মতো)। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/syscall.h>
#include <rozos/proc.h>                         /* ধাপ ৪২ঢ */
#include <rozos/unix.h>
#include <rozos/net.h>
#include <rozos/vfs.h>
#include <rozos/uaccess.h>
#include <rozos/heap.h>
#include <rozos/errno.h>
#include <rozos/sched.h>
#include <rozos/string.h>

#define IO_MAX (64 * 1024)

/* struct sockaddr_in (16 বাইট) */
struct k_sockaddr_in {
    uint16_t family;
    uint16_t port;            /* network order */
    uint32_t addr;            /* network order */
    uint8_t  zero[8];
};

/* ধাপ ৩৭থ: struct sockaddr_in6 (28 বাইট) */
struct k_sockaddr_in6 {
    uint16_t family;
    uint16_t port;            /* network order */
    uint32_t flowinfo;
    uint8_t  addr[16];
    uint32_t scope_id;
};

static uint16_t swap16(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }

/* ধাপ ৩৭থ: AF_INET (16 বাইট) বা AF_INET6 (≥ 24 বাইট; scope_id না থাকলে 0) → struct sock_addr।
 * আগে শুধু AF_INET: get_addr(uaddr, ulen, uint32_t *ip, uint16_t *port) */
static int get_addr(uint64_t uaddr, uint64_t ulen, struct sock_addr *out)
{
    struct k_sockaddr_in6 sa;
    if (ulen < 8) return -EINVAL;
    memset(&sa, 0, sizeof(sa));
    memset(out, 0, sizeof(*out));
    if (copy_from_user(&sa, (const void *)(uintptr_t)uaddr, ulen < sizeof(sa) ? ulen : sizeof(sa)) < 0) {
        return -EFAULT;
    }
    if (sa.family == AF_INET) {
        struct k_sockaddr_in *s4 = (struct k_sockaddr_in *)(void *)&sa;
        out->family = AF_INET;
        out->port = swap16(s4->port);
        memcpy(out->a, &s4->addr, 4);
        return 0;
    }
    if (sa.family != AF_INET6) return -EAFNOSUPPORT;
    if (ulen < 24) return -EINVAL;
    out->family = AF_INET6;
    out->port = swap16(sa.port);
    out->scope = sa.scope_id;
    memcpy(out->a, sa.addr, 16);
    return 0;
}

/* *ulen-এ জায়গা জেনে লেখা, তারপর আসল দৈর্ঘ্য *ulen-এ (ধাপ ৩৭থ: socket-এর family মতো sockaddr_in বা _in6) */
static int put_addr(uint64_t uaddr, uint64_t ulenp, const struct sock_addr *a)
{
    uint32_t len, need;
    union { struct k_sockaddr_in v4; struct k_sockaddr_in6 v6; } sa;
    if (!uaddr || !ulenp) return 0;
    if (copy_from_user(&len, (const void *)(uintptr_t)ulenp, sizeof(len)) < 0) return -EFAULT;
    memset(&sa, 0, sizeof(sa));
    if (a->family == AF_INET6) {
        sa.v6.family = AF_INET6;
        sa.v6.port = swap16(a->port);
        memcpy(sa.v6.addr, a->a, 16);
        sa.v6.scope_id = a->scope;
        need = sizeof(sa.v6);
    } else {
        sa.v4.family = AF_INET;
        sa.v4.port = swap16(a->port);
        memcpy(&sa.v4.addr, a->a, 4);
        need = sizeof(sa.v4);
    }
    if (copy_to_user((void *)(uintptr_t)uaddr, &sa, len < need ? len : need) < 0) return -EFAULT;
    len = need;
    return copy_to_user((void *)(uintptr_t)ulenp, &len, sizeof(len));
}

/* fd → socket (vnode-এর ref ধরে রাখে; শেষে vnode_unref) */
static struct sock *get_sock(int fd, struct vnode **vn_out, int *err)
{
    struct vnode *vn = vfs_fd_vnode(fd);
    struct sock *s;
    if (!vn) { *err = -EBADF; return NULL; }
    s = sock_from_vnode(vn);
    if (!s) { vnode_unref(vn); *err = -ENOTSOCK; return NULL; }
    *vn_out = vn;
    return s;
}

static int install(struct vnode *vn)
{
    int fd = vfs_install_vnode(vn, O_RDWR);
    if (fd < 0) vnode_unref(vn);
    return fd;
}

static int64_t sys_socket(struct interrupt_frame *f, uint64_t domain, uint64_t type, uint64_t proto,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vnode *vn;
    int r;
    (void)f; (void)a4; (void)a5; (void)a6;
    r = sock_create((int)domain, (int)type, (int)proto, &vn);
    return r < 0 ? r : install(vn);
}

static int64_t sys_connect(struct interrupt_frame *f, uint64_t fd, uint64_t uaddr, uint64_t len,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vnode *vn;
    struct sock *s;
    struct sock_addr sa;                         /* ধাপ ৩৭থ (আগে uint32_t ip; uint16_t port) */
    int r;
    (void)f; (void)a4; (void)a5; (void)a6;
    if (!(s = get_sock((int)fd, &vn, &r))) return r;
    r = get_addr(uaddr, len, &sa);
    if (r == 0) r = sock_connect(s, &sa);
    vnode_unref(vn);
    return r;
}

static int64_t sys_bind(struct interrupt_frame *f, uint64_t fd, uint64_t uaddr, uint64_t len,
                        uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vnode *vn;
    struct sock *s;
    struct sock_addr sa;                         /* ধাপ ৩৭থ */
    int r;
    (void)f; (void)a4; (void)a5; (void)a6;
    if (!(s = get_sock((int)fd, &vn, &r))) return r;
    r = get_addr(uaddr, len, &sa);
    if (r == 0) r = sock_bind(s, &sa);
    vnode_unref(vn);
    return r;
}

static int64_t sys_listen(struct interrupt_frame *f, uint64_t fd, uint64_t backlog, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vnode *vn;
    struct sock *s;
    int r;
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (!(s = get_sock((int)fd, &vn, &r))) return r;
    r = sock_listen(s, (int)backlog);
    vnode_unref(vn);
    return r;
}

static int64_t sys_accept(struct interrupt_frame *f, uint64_t fd, uint64_t uaddr, uint64_t ulen,
                          uint64_t flags, uint64_t a5, uint64_t a6)
{
    struct vnode *vn, *cvn;
    struct sock *s;
    struct sock_addr sa;                         /* ধাপ ৩৭থ (আগে uint32_t ip; uint16_t port) */
    int r;
    (void)f; (void)flags; (void)a5; (void)a6;
    memset(&sa, 0, sizeof(sa));
    if (!(s = get_sock((int)fd, &vn, &r))) return r;
    r = sock_accept(s, &cvn, &sa);
    vnode_unref(vn);
    if (r < 0) return r;
    r = install(cvn);
    if (r >= 0) put_addr(uaddr, ulen, &sa);
    return r;
}

static int64_t sys_sendto(struct interrupt_frame *f, uint64_t fd, uint64_t ubuf, uint64_t len,
                          uint64_t flags, uint64_t uaddr, uint64_t alen)
{
    struct vnode *vn;
    struct sock *s;
    struct sock_addr sa;                         /* ধাপ ৩৭থ */
    void *kbuf;
    int64_t r;
    int ir;
    (void)f;
    if (len > IO_MAX) len = IO_MAX;
    if (!(s = get_sock((int)fd, &vn, &ir))) return ir;
    if (uaddr && (ir = get_addr(uaddr, alen, &sa)) < 0) { vnode_unref(vn); return ir; }
    kbuf = kmalloc(len ? len : 1);
    if (!kbuf) { vnode_unref(vn); return -ENOMEM; }
    if (copy_from_user(kbuf, (const void *)(uintptr_t)ubuf, len) < 0) r = -EFAULT;
    else r = sock_send(s, kbuf, len, (int)flags, uaddr ? &sa : NULL);
    kfree(kbuf);
    vnode_unref(vn);
    return r;
}

static int64_t sys_recvfrom(struct interrupt_frame *f, uint64_t fd, uint64_t ubuf, uint64_t len,
                            uint64_t flags, uint64_t uaddr, uint64_t ulenp)
{
    struct vnode *vn;
    struct sock *s;
    struct sock_addr sa;                         /* ধাপ ৩৭থ */
    void *kbuf;
    int64_t r;
    int ir;
    (void)f;
    memset(&sa, 0, sizeof(sa));
    if (len > IO_MAX) len = IO_MAX;
    if (!user_range_ok(ubuf, len, 1)) return -EFAULT;
    if (!(s = get_sock((int)fd, &vn, &ir))) return ir;
    kbuf = kmalloc(len ? len : 1);
    if (!kbuf) { vnode_unref(vn); return -ENOMEM; }
    r = sock_recv(s, kbuf, len, (int)flags, &sa);
    if (r > 0 && copy_to_user((void *)(uintptr_t)ubuf, kbuf, (size_t)r) < 0) r = -EFAULT;
    if (r >= 0) put_addr(uaddr, ulenp, &sa);
    kfree(kbuf);
    vnode_unref(vn);
    return r;
}

static int64_t sys_shutdown(struct interrupt_frame *f, uint64_t fd, uint64_t how, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vnode *vn;
    struct sock *s;
    int r;
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (!(s = get_sock((int)fd, &vn, &r))) return r;
    r = sock_shutdown(s, (int)how);
    vnode_unref(vn);
    return r;
}

static int64_t do_name(uint64_t fd, uint64_t uaddr, uint64_t ulenp, int peer)
{
    struct vnode *vn;
    struct sock *s;
    struct sock_addr sa;                         /* ধাপ ৩৭থ */
    int r;
    vn = vfs_fd_vnode((int)fd);
    if (vn && unix_is_vnode(vn)) {
        /* ধাপ ৪১ঙ: Unix socket — AF_UNIX আর পথ (আগে TCP socket ভেবে AF_INET আর ফাঁকা পথ) */
        uint8_t su[2 + UNIX_PATH_MAX];
        uint32_t ulen, want;
        uint16_t fam = AF_UNIX_K;
        char path[UNIX_PATH_MAX];
        r = unix_name(vn, peer, path, sizeof(path));
        vnode_unref(vn);
        if (r < 0) return r;
        memset(su, 0, sizeof(su));
        memcpy(su, &fam, 2);
        memcpy(su + 2, path, strlen(path) + 1);
        want = (uint32_t)(2 + strlen(path) + 1);
        if (copy_from_user(&ulen, (const void *)(uintptr_t)ulenp, sizeof(ulen)) < 0) return -EFAULT;
        if (copy_to_user((void *)(uintptr_t)uaddr, su, ulen < want ? ulen : want) < 0) return -EFAULT;
        return copy_to_user((void *)(uintptr_t)ulenp, &want, sizeof(want)) < 0 ? -EFAULT : 0;
    }
    if (vn) vnode_unref(vn);
    if (!(s = get_sock((int)fd, &vn, &r))) return r;
    r = sock_name(s, peer, &sa);
    if (r == 0) r = put_addr(uaddr, ulenp, &sa);
    vnode_unref(vn);
    return r;
}

static int64_t sys_getsockname(struct interrupt_frame *f, uint64_t fd, uint64_t a, uint64_t l,
                               uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a4; (void)a5; (void)a6;
    return do_name(fd, a, l, 0);
}

static int64_t sys_getpeername(struct interrupt_frame *f, uint64_t fd, uint64_t a, uint64_t l,
                               uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a4; (void)a5; (void)a6;
    return do_name(fd, a, l, 1);
}

static int64_t sys_setsockopt(struct interrupt_frame *f, uint64_t fd, uint64_t level, uint64_t name,
                              uint64_t uval, uint64_t len, uint64_t a6)
{
    struct vnode *vn;
    struct sock *s;
    uint8_t val[32];
    int r;
    (void)f; (void)a6;
    if (len > sizeof(val)) len = sizeof(val);
    if (copy_from_user(val, (const void *)(uintptr_t)uval, len) < 0) return -EFAULT;
    if (!(s = get_sock((int)fd, &vn, &r))) return r;
    r = sock_setopt(s, (int)level, (int)name, val, len);
    vnode_unref(vn);
    return r;
}

static int64_t sys_getsockopt(struct interrupt_frame *f, uint64_t fd, uint64_t level, uint64_t name,
                              uint64_t uval, uint64_t ulenp, uint64_t a6)
{
    struct vnode *vn, *uvn;
    struct sock *s;
    uint8_t val[32];
    uint32_t ulen;
    size_t len;
    int r;
    (void)f; (void)a6;
    if (copy_from_user(&ulen, (const void *)(uintptr_t)ulenp, sizeof(ulen)) < 0) return -EFAULT;
    len = ulen > sizeof(val) ? sizeof(val) : ulen;
    if ((uvn = vfs_fd_vnode((int)fd)) != NULL) {  /* ধাপ ৪০থ: Unix socket */
        int32_t uv[3];
        int is_unix = unix_is_vnode(uvn);
        r = !is_unix ? 0 : level == 1 /* SOL_SOCKET */ ? unix_getopt(uvn, (int)name, uv) : -ENOPROTOOPT;
        vnode_unref(uvn);
        if (is_unix) {
            if (r < 0) return r;
            if (ulen > (uint32_t)r) ulen = (uint32_t)r;
            if (copy_to_user((void *)(uintptr_t)uval, uv, ulen) < 0) return -EFAULT;
            return copy_to_user((void *)(uintptr_t)ulenp, &ulen, sizeof(ulen));
        }
    }
    if (!(s = get_sock((int)fd, &vn, &r))) return r;
    r = sock_getopt(s, (int)level, (int)name, val, &len);
    vnode_unref(vn);
    if (r < 0) return r;
    ulen = (uint32_t)len;
    if (copy_to_user((void *)(uintptr_t)uval, val, len) < 0) return -EFAULT;
    return copy_to_user((void *)(uintptr_t)ulenp, &ulen, sizeof(ulen));
}

/* rozOS: interface-এর তথ্য (ifconfig) — index-তম কার্ড */
static int64_t sys_rozos_netinfo(struct interrupt_frame *f, uint64_t index, uint64_t uinfo, uint64_t a3,
                                 uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct rozos_netinfo info;
    int r;
    (void)f; (void)a4; (void)a5; (void)a6;
    if (a3 == 6) {                               /* ধাপ ৩৭থ: IPv6 তথ্য (পুরোনো প্রোগ্রাম a3 = 0 দেয়) */
        struct rozos_netinfo6 i6;
        r = net_get_info6((int)index, &i6);
        if (r < 0) return r;
        return copy_to_user((void *)(uintptr_t)uinfo, &i6, sizeof(i6));
    }
    r = net_get_info((int)index, &info);
    if (r < 0) return r;
    return copy_to_user((void *)(uintptr_t)uinfo, &info, sizeof(info));
}

/* rozOS: হাতে ঠিকানা বসানো (ip = 0 → আবার DHCP) */
static int64_t sys_rozos_netconfig(struct interrupt_frame *f, uint64_t ip, uint64_t mask, uint64_t gw,
                                   uint64_t dns, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a5; (void)a6;
    if (!cred_is_root()) return -EPERM;          /* ধাপ ৪২ঢ */
    return net_configure((uint32_t)ip, (uint32_t)mask, (uint32_t)gw, (uint32_t)dns);
}

/* ---------- ধাপ ১৪: AF_UNIX — আগে Unix socket কিনা দেখা, নইলে আগের (lwIP) পথ ---------- */

static struct vnode *unix_fd(int fd)
{
    struct vnode *vn = vfs_fd_vnode(fd);
    if (vn && unix_is_vnode(vn)) return vn;
    if (vn) vnode_unref(vn);
    return NULL;
}

/* struct sockaddr_un {sun_family; sun_path[108]} থেকে পথ */
static int get_unix_path(uint64_t uaddr, uint64_t ulen, char *path)
{
    uint8_t sa[2 + UNIX_PATH_MAX + 1];
    size_t n;
    if (ulen < 3 || ulen > sizeof(sa) - 1) return -EINVAL;
    memset(sa, 0, sizeof(sa));
    if (copy_from_user(sa, (const void *)(uintptr_t)uaddr, ulen) < 0) return -EFAULT;
    if (sa[0] != AF_UNIX_K || sa[1] != 0) return -EAFNOSUPPORT;
    for (n = 0; n < UNIX_PATH_MAX - 1 && sa[2 + n]; n++) path[n] = (char)sa[2 + n];
    path[n] = '\0';
    return n ? 0 : -EINVAL;
}

static int64_t sys_socket_x(struct interrupt_frame *f, uint64_t domain, uint64_t type, uint64_t proto,
                            uint64_t a4, uint64_t a5, uint64_t a6)
{
    int64_t r;
    if (domain == AF_UNIX_K) {
        struct vnode *vn;
        int e = unix_create((int)type, &vn);
        (void)proto;
        r = e < 0 ? e : install(vn);
    } else {
        r = sys_socket(f, domain, type, proto, a4, a5, a6);
    }
    if (r >= 0 && (type & 0x80000)) vfs_fd_set_cloexec((int)r, 1);   /* ধাপ ৪০গ: SOCK_CLOEXEC */
    return r;
}

static int64_t sys_connect_x(struct interrupt_frame *f, uint64_t fd, uint64_t uaddr, uint64_t len,
                             uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vnode *vn = unix_fd((int)fd);
    if (vn) {
        char path[UNIX_PATH_MAX];
        int r = get_unix_path(uaddr, len, path);
        if (r == 0) r = unix_connect(vn, path);
        vnode_unref(vn);
        return r;
    }
    return sys_connect(f, fd, uaddr, len, a4, a5, a6);
}

static int64_t sys_bind_x(struct interrupt_frame *f, uint64_t fd, uint64_t uaddr, uint64_t len,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vnode *vn = unix_fd((int)fd);
    if (vn) {
        char path[UNIX_PATH_MAX];
        int r = get_unix_path(uaddr, len, path);
        if (r == 0) r = unix_bind(vn, path);
        vnode_unref(vn);
        return r;
    }
    return sys_bind(f, fd, uaddr, len, a4, a5, a6);
}

static int64_t sys_listen_x(struct interrupt_frame *f, uint64_t fd, uint64_t backlog, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vnode *vn = unix_fd((int)fd);
    if (vn) {
        int r = unix_listen(vn, (int)backlog);
        vnode_unref(vn);
        return r;
    }
    return sys_listen(f, fd, backlog, a3, a4, a5, a6);
}

static int64_t sys_accept_x(struct interrupt_frame *f, uint64_t fd, uint64_t uaddr, uint64_t ulen,
                            uint64_t flags, uint64_t a5, uint64_t a6)
{
    struct vnode *vn = unix_fd((int)fd), *cvn;
    if (vn) {
        int r = unix_accept(vn, &cvn, 0);
        vnode_unref(vn);
        if (r < 0) return r;
        if (flags & 04000) unix_set_nonblock(cvn, 1);     /* accept4(SOCK_NONBLOCK) */
        if (uaddr && ulen) {
            uint32_t z = 2;
            uint16_t fam = AF_UNIX_K;
            copy_to_user((void *)(uintptr_t)uaddr, &fam, sizeof(fam));
            copy_to_user((void *)(uintptr_t)ulen, &z, sizeof(z));
        }
        {
            int64_t r = install(cvn);
            if (r >= 0 && (flags & 0x80000)) vfs_fd_set_cloexec((int)r, 1);   /* ধাপ ৪০গ: accept4(SOCK_CLOEXEC) */
            return r;
        }
    }
    {
        int64_t r = sys_accept(f, fd, uaddr, ulen, flags, a5, a6);
        if (r >= 0 && (flags & 0x80000)) vfs_fd_set_cloexec((int)r, 1);       /* ধাপ ৪০গ */
        if (r >= 0 && (flags & 04000)) vfs_fd_setfl((int)r, O_NONBLOCK);      /* ধাপ ৪১ঙ: TCP-তেও accept4(SOCK_NONBLOCK) */
        return r;
    }
}

static int64_t sys_sendto_x(struct interrupt_frame *f, uint64_t fd, uint64_t ubuf, uint64_t len,
                            uint64_t flags, uint64_t uaddr, uint64_t alen)
{
    struct vnode *vn = unix_fd((int)fd);
    if (vn) {
        void *kbuf;
        int64_t r;
        if (len > IO_MAX) len = IO_MAX;
        kbuf = kmalloc(len ? len : 1);
        if (!kbuf) { vnode_unref(vn); return -ENOMEM; }
        if (copy_from_user(kbuf, (const void *)(uintptr_t)ubuf, len) < 0) r = -EFAULT;
        else r = unix_send(vn, kbuf, len, (flags & MSG_DONTWAIT) != 0);
        kfree(kbuf);
        vnode_unref(vn);
        sched_event_told();                      /* ধাপ ৪১খ: unix.c অপর পক্ষকে জানিয়েছে */
        return r;
    }
    return sys_sendto(f, fd, ubuf, len, flags, uaddr, alen);
}

static int64_t sys_recvfrom_x(struct interrupt_frame *f, uint64_t fd, uint64_t ubuf, uint64_t len,
                              uint64_t flags, uint64_t uaddr, uint64_t ulenp)
{
    struct vnode *vn = unix_fd((int)fd);
    if (vn) {
        void *kbuf;
        int64_t r;
        if (len > IO_MAX) len = IO_MAX;
        if (!user_range_ok(ubuf, len, 1)) { vnode_unref(vn); return -EFAULT; }
        kbuf = kmalloc(len ? len : 1);
        if (!kbuf) { vnode_unref(vn); return -ENOMEM; }
        r = unix_recv_scm(vn, kbuf, len, (flags & MSG_DONTWAIT) != 0, (flags & MSG_PEEK) != 0, NULL);   /* ৪০ছ: MSG_PEEK */
        if (r > 0 && copy_to_user((void *)(uintptr_t)ubuf, kbuf, (size_t)r) < 0) r = -EFAULT;
        kfree(kbuf);
        vnode_unref(vn);
        sched_event_told();                      /* ধাপ ৪১খ */
        return r;
    }
    return sys_recvfrom(f, fd, ubuf, len, flags, uaddr, ulenp);
}

static int64_t sys_shutdown_x(struct interrupt_frame *f, uint64_t fd, uint64_t how, uint64_t a3,
                              uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vnode *vn = unix_fd((int)fd);
    if (vn) {
        int r = unix_shutdown(vn, (int)how);
        vnode_unref(vn);
        return r;
    }
    return sys_shutdown(f, fd, how, a3, a4, a5, a6);
}

static int64_t sys_sockopt_x(struct interrupt_frame *f, uint64_t fd, uint64_t level, uint64_t name,
                             uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vnode *vn = unix_fd((int)fd);
    if (vn) {
        vnode_unref(vn);
        return 0;                            /* Unix socket-এ বিকল্প উপেক্ষা */
    }
    return sys_setsockopt(f, fd, level, name, a4, a5, a6);
}

/* ---------- ধাপ ৪০ছ: socketpair, sendmsg, recvmsg (SCM_RIGHTS) ---------- */

static int64_t sys_socketpair(struct interrupt_frame *f, uint64_t domain, uint64_t type, uint64_t proto,
                              uint64_t usv, uint64_t a5, uint64_t a6)
{
    struct vnode *vn[2];
    int fd[2], r, flags = O_RDWR | ((type & 04000) ? O_NONBLOCK : 0) | ((type & 0x80000) ? O_CLOEXEC : 0);
    (void)f; (void)proto; (void)a5; (void)a6;
    if (domain != AF_UNIX_K) return -EAFNOSUPPORT;
    if (!user_range_ok(usv, sizeof(fd), 1)) return -EFAULT;
    r = unix_socketpair((int)type, vn);
    if (r < 0) return r;
    fd[0] = vfs_install_vnode(vn[0], flags);
    if (fd[0] < 0) {
        vnode_unref(vn[0]);
        vnode_unref(vn[1]);
        return fd[0];
    }
    fd[1] = vfs_install_vnode(vn[1], flags);
    if (fd[1] < 0) {
        vfs_close(fd[0]);
        vnode_unref(vn[1]);
        return fd[1];
    }
    if (copy_to_user((void *)(uintptr_t)usv, fd, sizeof(fd)) < 0) {
        vfs_close(fd[0]);
        vfs_close(fd[1]);
        return -EFAULT;
    }
    return 0;
}

/* Linux x86-64-এর গঠন (libc-র <sys/socket.h>-এর একই) */
struct k_msghdr {
    uint64_t name;
    uint32_t namelen, pad0;
    uint64_t iov, iovlen;
    uint64_t control, controllen;
    uint32_t flags, pad1;
};
struct k_iovec { uint64_t base, len; };
struct k_cmsghdr { uint64_t len; int32_t level, type; };   /* এর পরেই data; পরেরটা ৮-এর গুণিতকে */

#define K_SOL_SOCKET 1
#define K_SCM_RIGHTS 1
#define K_IOV_MAX    1024
#define K_CTL_MAX    4096

/* msghdr আর iovec-গুলো কার্নেলে; *total = মোট বাইট (সর্বোচ্চ IO_MAX, sendto/recvfrom-এর মতো)।
 * ফেরত iovec (kfree করতে হয়) বা NULL (*err) */
static struct k_iovec *get_msg(uint64_t umsg, struct k_msghdr *m, size_t *total, int write, int *err)
{
    struct k_iovec *iov;
    uint64_t i;
    if (copy_from_user(m, (const void *)(uintptr_t)umsg, sizeof(*m)) < 0) { *err = -EFAULT; return NULL; }
    if (m->iovlen > K_IOV_MAX) { *err = -EMSGSIZE; return NULL; }
    iov = (struct k_iovec *)kmalloc((m->iovlen ? m->iovlen : 1) * sizeof(*iov));
    if (!iov) { *err = -ENOMEM; return NULL; }
    if (m->iovlen && copy_from_user(iov, (const void *)(uintptr_t)m->iov, m->iovlen * sizeof(*iov)) < 0) goto fault;
    *total = 0;
    for (i = 0; i < m->iovlen; i++) {
        if (iov[i].len > IO_MAX - *total) iov[i].len = IO_MAX - *total;
        if (iov[i].len && !user_range_ok(iov[i].base, iov[i].len, write)) goto fault;
        *total += iov[i].len;
    }
    return iov;
fault:
    kfree(iov);
    *err = -EFAULT;
    return NULL;
}

/* msg_control থেকে SCM_RIGHTS-এর fd-গুলো → description (ref সহ)। ফেরত 0 (*out NULL হতে পারে) বা -ERRNO */
static int get_scm(const struct k_msghdr *m, struct unix_scm **out)
{
    struct unix_scm *scm = NULL;
    uint8_t *ctl;
    uint64_t off = 0;
    int r = 0;
    *out = NULL;
    if (!m->control || m->controllen < sizeof(struct k_cmsghdr)) return 0;
    if (m->controllen > K_CTL_MAX) return -ENOBUFS;
    ctl = (uint8_t *)kmalloc(m->controllen);
    if (!ctl) return -ENOMEM;
    if (copy_from_user(ctl, (const void *)(uintptr_t)m->control, m->controllen) < 0) r = -EFAULT;
    while (r == 0 && off + sizeof(struct k_cmsghdr) <= m->controllen) {
        struct k_cmsghdr h;
        size_t i, n;
        memcpy(&h, ctl + off, sizeof(h));
        if (h.len < sizeof(h) || h.len > m->controllen - off) { r = -EINVAL; break; }
        if (h.level == K_SOL_SOCKET) {
            if (h.type != K_SCM_RIGHTS) { r = -EINVAL; break; }
            n = (size_t)(h.len - sizeof(h)) / sizeof(int32_t);
            if (n && !scm) {
                scm = (struct unix_scm *)kzalloc(sizeof(*scm));
                if (!scm) { r = -ENOMEM; break; }
            }
            for (i = 0; i < n; i++) {
                int32_t fd;
                memcpy(&fd, ctl + off + sizeof(h) + i * sizeof(fd), sizeof(fd));
                if (scm->n == UNIX_SCM_FDS) { r = -EINVAL; break; }
                if (!(scm->f[scm->n] = vfs_file_get(fd))) { r = -EBADF; break; }
                scm->n++;
            }
        }
        off += (h.len + 7) & ~7ull;
    }
    kfree(ctl);
    if (r < 0) unix_scm_free(scm);
    else *out = scm;
    return r;
}

static int64_t sys_sendmsg(struct interrupt_frame *f, uint64_t fd, uint64_t umsg, uint64_t flags,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vnode *vn;
    struct sock *s = NULL;
    struct sock_addr sa;
    struct k_msghdr m;
    struct k_iovec *iov;
    struct unix_scm *scm = NULL;
    uint8_t *kbuf;
    size_t total, off = 0;
    uint64_t i;
    int64_t r = 0;
    int e;
    (void)f; (void)a4; (void)a5; (void)a6;
    vn = unix_fd((int)fd);
    if (!vn && !(s = get_sock((int)fd, &vn, &e))) return e;
    if (!(iov = get_msg(umsg, &m, &total, 0, &e))) { vnode_unref(vn); return e; }
    kbuf = (uint8_t *)kmalloc(total ? total : 1);
    if (!kbuf) r = -ENOMEM;
    for (i = 0; r == 0 && i < m.iovlen; i++) {
        if (iov[i].len && copy_from_user(kbuf + off, (const void *)(uintptr_t)iov[i].base, iov[i].len) < 0) r = -EFAULT;
        off += iov[i].len;
    }
    if (r == 0 && s) {                           /* TCP/UDP: sendto-র মতো, msg_control উপেক্ষা */
        if (m.name) r = get_addr(m.name, m.namelen, &sa);
        if (r == 0) r = sock_send(s, kbuf, total, (int)flags, m.name ? &sa : NULL);
    } else if (r == 0) {
        r = get_scm(&m, &scm);
        if (r == 0) r = unix_send_scm(vn, kbuf, total, (flags & MSG_DONTWAIT) != 0, &scm);
        unix_scm_free(scm);                      /* স্রোতে বসলে NULL */
    }
    kfree(kbuf);
    kfree(iov);
    vnode_unref(vn);
    return r;
}

/* পাওয়া fd-গুলো চলমান প্রসেসে বসিয়ে msg_control-এ লেখা; জায়গা বা fd না কুলালে বাকিগুলো বন্ধ, MSG_CTRUNC */
static int put_scm(struct k_msghdr *m, struct unix_scm *scm, int cloexec)
{
    int32_t fds[UNIX_SCM_FDS];
    struct k_cmsghdr h;
    uint64_t space;
    int n = 0, max = 0;
    if (m->control && m->controllen > sizeof(h)) {
        uint64_t room = (m->controllen - sizeof(h)) / sizeof(int32_t);
        max = room < (uint64_t)scm->n ? (int)room : scm->n;
    }
    while (n < max) {
        int fd = vfs_file_install(scm->f[n], cloexec);
        if (fd < 0) break;
        fds[n++] = fd;
    }
    if (n < scm->n) m->flags |= MSG_CTRUNC;
    if (n == 0) {
        m->controllen = 0;
        return 0;
    }
    h.len = sizeof(h) + (uint64_t)n * sizeof(int32_t);
    h.level = K_SOL_SOCKET;
    h.type = K_SCM_RIGHTS;
    if (copy_to_user((void *)(uintptr_t)m->control, &h, sizeof(h)) < 0 ||
        copy_to_user((void *)(uintptr_t)(m->control + sizeof(h)), fds, (size_t)n * sizeof(int32_t)) < 0) {
        while (n > 0) vfs_close(fds[--n]);
        return -EFAULT;
    }
    space = (h.len + 7) & ~7ull;
    if (space < m->controllen) m->controllen = space;
    return 0;
}

static int64_t sys_recvmsg(struct interrupt_frame *f, uint64_t fd, uint64_t umsg, uint64_t flags,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vnode *vn;
    struct sock *s = NULL;
    struct sock_addr sa;
    struct k_msghdr m;
    struct k_iovec *iov;
    struct unix_scm *scm = NULL;
    uint8_t *kbuf;
    size_t total, off = 0;
    uint64_t i;
    int64_t r;
    int e;
    (void)f; (void)a4; (void)a5; (void)a6;
    memset(&sa, 0, sizeof(sa));
    if (!user_range_ok(umsg, sizeof(m), 1)) return -EFAULT;
    vn = unix_fd((int)fd);
    if (!vn && !(s = get_sock((int)fd, &vn, &e))) return e;
    if (!(iov = get_msg(umsg, &m, &total, 1, &e))) { vnode_unref(vn); return e; }
    kbuf = (uint8_t *)kmalloc(total ? total : 1);
    if (!kbuf) r = -ENOMEM;
    else if (s) r = sock_recv(s, kbuf, total, (int)flags, &sa);
    else r = unix_recv_scm(vn, kbuf, total, (flags & MSG_DONTWAIT) != 0, (flags & MSG_PEEK) != 0, &scm);
    for (i = 0; r > 0 && i < m.iovlen && off < (size_t)r; i++) {
        size_t n = (size_t)r - off < iov[i].len ? (size_t)r - off : (size_t)iov[i].len;
        if (n && copy_to_user((void *)(uintptr_t)iov[i].base, kbuf + off, n) < 0) r = -EFAULT;
        off += n;
    }
    if (r >= 0) {
        m.flags = 0;
        if (scm) {
            e = put_scm(&m, scm, (flags & MSG_CMSG_CLOEXEC) != 0);
            if (e < 0) r = e;
        } else {
            m.controllen = 0;
        }
        if (!s) m.namelen = 0;
        if (r >= 0 && copy_to_user((void *)(uintptr_t)umsg, &m, sizeof(m)) < 0) r = -EFAULT;
        if (r >= 0 && s) put_addr(m.name, umsg + offsetof(struct k_msghdr, namelen), &sa);
    }
    unix_scm_free(scm);
    kfree(kbuf);
    kfree(iov);
    vnode_unref(vn);
    sched_event_told();                          /* ধাপ ৪১খ */
    return r;
}

void sys_net_register(void)
{
    syscall_register(SYS_socketpair, sys_socketpair, "socketpair");   /* ধাপ ৪০ছ */
    syscall_register(SYS_sendmsg, sys_sendmsg, "sendmsg");
    syscall_register(SYS_recvmsg, sys_recvmsg, "recvmsg");
    syscall_register(SYS_socket, sys_socket_x, "socket");
    syscall_register(SYS_connect, sys_connect_x, "connect");
    syscall_register(SYS_accept, sys_accept_x, "accept");
    syscall_register(SYS_accept4, sys_accept_x, "accept4");
    syscall_register(SYS_sendto, sys_sendto_x, "sendto");
    syscall_register(SYS_recvfrom, sys_recvfrom_x, "recvfrom");
    syscall_register(SYS_shutdown, sys_shutdown_x, "shutdown");
    syscall_register(SYS_bind, sys_bind_x, "bind");
    syscall_register(SYS_listen, sys_listen_x, "listen");
    syscall_register(SYS_getsockname, sys_getsockname, "getsockname");
    syscall_register(SYS_getpeername, sys_getpeername, "getpeername");
    syscall_register(SYS_setsockopt, sys_sockopt_x, "setsockopt");
    syscall_register(SYS_getsockopt, sys_getsockopt, "getsockopt");
    syscall_register(SYS_rozos_netinfo, sys_rozos_netinfo, "rozos_netinfo");
    syscall_register(SYS_rozos_netconfig, sys_rozos_netconfig, "rozos_netconfig");
}
