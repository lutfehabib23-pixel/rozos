/* rozlibc — sys/epoll.h (ধাপ ৪০জ): অনেক fd-র দিকে একসাথে নজর; তালিকা কার্নেলে থাকে
 *
 *   int ep = epoll_create1(EPOLL_CLOEXEC);
 *   struct epoll_event ev = { .events = EPOLLIN, .data.fd = sock }, got[16];
 *   epoll_ctl(ep, EPOLL_CTL_ADD, sock, &ev);
 *   int n = epoll_wait(ep, got, 16, -1);      // got[i].data.fd, got[i].events
 *
 * pipe, socket, eventfd, টার্মিনাল, ডিভাইস আর অন্য epoll-এ চলে; সাধারণ ফাইলে EPERM। fd-র শেষ কপি বন্ধ হলে
 * তালিকা থেকে নিজেই সরে। এক ডাকে সর্বোচ্চ ২৫৬টা ঘটনা। */
#ifndef _SYS_EPOLL_H
#define _SYS_EPOLL_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <signal.h>

#define EPOLL_CLOEXEC 0x80000

#define EPOLL_CTL_ADD 1
#define EPOLL_CTL_DEL 2
#define EPOLL_CTL_MOD 3

/* Linux-এর মতো enum আর macro দুটোই (C++-এ enum লাগে) */
enum EPOLL_EVENTS {
    EPOLLIN = 0x001,
#define EPOLLIN EPOLLIN
    EPOLLPRI = 0x002,
#define EPOLLPRI EPOLLPRI
    EPOLLOUT = 0x004,
#define EPOLLOUT EPOLLOUT
    EPOLLERR = 0x008,
#define EPOLLERR EPOLLERR
    EPOLLHUP = 0x010,
#define EPOLLHUP EPOLLHUP
    EPOLLRDNORM = 0x040,
#define EPOLLRDNORM EPOLLRDNORM
    EPOLLRDBAND = 0x080,
#define EPOLLRDBAND EPOLLRDBAND
    EPOLLWRNORM = 0x100,
#define EPOLLWRNORM EPOLLWRNORM
    EPOLLWRBAND = 0x200,
#define EPOLLWRBAND EPOLLWRBAND
    EPOLLMSG = 0x400,
#define EPOLLMSG EPOLLMSG
    EPOLLRDHUP = 0x2000,
#define EPOLLRDHUP EPOLLRDHUP
    EPOLLEXCLUSIVE = 1u << 28,        /* নেওয়া হয়, কিন্তু সব অপেক্ষমাণই জাগে */
#define EPOLLEXCLUSIVE EPOLLEXCLUSIVE
    EPOLLWAKEUP = 1u << 29,           /* উপেক্ষা */
#define EPOLLWAKEUP EPOLLWAKEUP
    EPOLLONESHOT = 1u << 30,
#define EPOLLONESHOT EPOLLONESHOT
    EPOLLET = 1u << 31
#define EPOLLET EPOLLET
};

typedef union epoll_data {
    void    *ptr;
    int      fd;
    uint32_t u32;
    uint64_t u64;
} epoll_data_t;

struct epoll_event {
    uint32_t     events;
    epoll_data_t data;
} __attribute__((packed));            /* x86-64 Linux-এর মতো ১২ বাইট */

int epoll_create(int size);
int epoll_create1(int flags);
int epoll_ctl(int epfd, int op, int fd, struct epoll_event *event);
int epoll_wait(int epfd, struct epoll_event *events, int maxevents, int timeout_ms);
int epoll_pwait(int epfd, struct epoll_event *events, int maxevents, int timeout_ms, const sigset_t *mask);

#ifdef __cplusplus
}
#endif
#endif
