/* rozlibc — sys/socket.h (BSD socket, Linux-এর মান; ধাপ ৯: শুধু IPv4) */
#ifndef _SYS_SOCKET_H
#define _SYS_SOCKET_H
#ifdef __cplusplus
extern "C" {
#endif

#include <_rozlibc.h>
#include <sys/uio.h>                 /* ধাপ ৪০ছ: struct iovec */

typedef unsigned int socklen_t;
typedef unsigned short sa_family_t;

struct sockaddr {
    sa_family_t sa_family;
    char sa_data[14];
};

struct sockaddr_storage {
    sa_family_t ss_family;
    char __pad[126];
};

#define AF_UNSPEC 0
#define AF_UNIX   1                  /* ধাপ ১৪: একই কম্পিউটারের প্রোগ্রামের মধ্যে (<sys/un.h>) */
#define AF_LOCAL  AF_UNIX
#define PF_UNIX   AF_UNIX
#define AF_INET   2
#define PF_INET   AF_INET
#define PF_UNSPEC AF_UNSPEC
/* ধাপ ১৭খ: IPv6-এর নাম (GCC-র libcody চায়); কার্নেলে IPv6 নেই — socket() EAFNOSUPPORT দেয় */
#define AF_INET6  10
#define PF_INET6  AF_INET6

#define SOCK_STREAM   1
#define SOCK_DGRAM    2
#define SOCK_RAW      3
#define SOCK_SEQPACKET 5             /* ধাপ ৩২ক: শুধু মান (কার্নেল নেয় না) */
#define SOCK_NONBLOCK 0x800
#define SOCK_CLOEXEC  0x80000

#define SOL_SOCKET    1
#define SO_REUSEADDR  2
#define SO_TYPE       3
#define SO_ERROR      4
#define SO_BROADCAST  6
#define SO_SNDBUF     7              /* ধাপ ৩২ক: মান Linux-এর; কার্নেল উপেক্ষা করতে পারে */
#define SO_RCVBUF     8
#define SO_KEEPALIVE  9
#define SO_PEERCRED   17             /* ধাপ ৪০থ: AF_UNIX — অপর পক্ষ কে (struct ucred) */
#define SO_RCVTIMEO   20
#define SO_SNDTIMEO   21

#define MSG_PEEK      0x2
#define MSG_CTRUNC    0x8            /* ধাপ ৪০ছ: recvmsg-এর msg_flags — সব fd-র জায়গা হয়নি */
#define MSG_TRUNC     0x20           /* ধাপ ৪০ছ: শুধু মান (কার্নেল এখনো বসায় না) */
#define MSG_DONTWAIT  0x40
#define MSG_NOSIGNAL  0x4000
#define MSG_CMSG_CLOEXEC 0x40000000  /* ধাপ ৪০ছ: recvmsg-এ পাওয়া fd-তে FD_CLOEXEC */

#define SHUT_RD   0
#define SHUT_WR   1
#define SHUT_RDWR 2

#define SOMAXCONN 16

/* ধাপ ৪০ছ: sendmsg/recvmsg — AF_UNIX-এ SCM_RIGHTS দিয়ে খোলা fd অন্য প্রসেসে পাঠানো (Linux-এর একই গঠন) */
struct msghdr {
    void         *msg_name;
    socklen_t     msg_namelen;
    struct iovec *msg_iov;
    size_t        msg_iovlen;
    void         *msg_control;
    size_t        msg_controllen;
    int           msg_flags;
};

struct cmsghdr {
    size_t cmsg_len;                 /* CMSG_LEN(data-র বাইট) */
    int    cmsg_level;               /* SOL_SOCKET */
    int    cmsg_type;                /* SCM_RIGHTS */
};

#define SCM_RIGHTS 1

struct ucred {                       /* ধাপ ৪০থ: SO_PEERCRED; uid আর gid সবসময় 0 */
    int pid;
    unsigned uid, gid;
};

#define CMSG_ALIGN(n)    (((n) + sizeof(size_t) - 1) & ~(sizeof(size_t) - 1))
#define CMSG_SPACE(n)    (CMSG_ALIGN(sizeof(struct cmsghdr)) + CMSG_ALIGN(n))
#define CMSG_LEN(n)      (CMSG_ALIGN(sizeof(struct cmsghdr)) + (n))
#define CMSG_DATA(c)     ((unsigned char *)(c) + CMSG_ALIGN(sizeof(struct cmsghdr)))
#define CMSG_FIRSTHDR(m) ((m)->msg_controllen >= sizeof(struct cmsghdr) ? (struct cmsghdr *)(m)->msg_control : (struct cmsghdr *)0)
#define CMSG_NXTHDR(m, c) \
    ((c)->cmsg_len < sizeof(struct cmsghdr) || \
     CMSG_ALIGN((c)->cmsg_len) + sizeof(struct cmsghdr) > \
         (size_t)((unsigned char *)(m)->msg_control + (m)->msg_controllen - (unsigned char *)(c)) \
         ? (struct cmsghdr *)0 : (struct cmsghdr *)((unsigned char *)(c) + CMSG_ALIGN((c)->cmsg_len)))

int     socket(int domain, int type, int protocol);
int     connect(int fd, const struct sockaddr *addr, socklen_t len);
int     bind(int fd, const struct sockaddr *addr, socklen_t len);
int     listen(int fd, int backlog);
int     accept(int fd, struct sockaddr *addr, socklen_t *len);
ssize_t send(int fd, const void *buf, size_t len, int flags);
ssize_t sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *to, socklen_t tolen);
ssize_t recv(int fd, void *buf, size_t len, int flags);
ssize_t recvfrom(int fd, void *buf, size_t len, int flags, struct sockaddr *from, socklen_t *fromlen);
int     shutdown(int fd, int how);
int     socketpair(int domain, int type, int protocol, int sv[2]);   /* ধাপ ৪০ছ: AF_UNIX, SOCK_STREAM */
ssize_t sendmsg(int fd, const struct msghdr *msg, int flags);
ssize_t recvmsg(int fd, struct msghdr *msg, int flags);
int     getsockname(int fd, struct sockaddr *addr, socklen_t *len);
int     getpeername(int fd, struct sockaddr *addr, socklen_t *len);
int     setsockopt(int fd, int level, int name, const void *val, socklen_t len);
int     getsockopt(int fd, int level, int name, void *val, socklen_t *len);

#ifdef __cplusplus
}
#endif
#endif
