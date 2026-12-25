/* rozlibc — epoll আর eventfd (ধাপ ৪০জ; কার্নেল: fs/epoll.c, fs/eventfd.c) */

#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <errno.h>
#include <unistd.h>
#include <rozos.h>

#define SYS_epoll_create   213
#define SYS_epoll_wait     232
#define SYS_epoll_ctl      233
#define SYS_epoll_pwait    281
#define SYS_eventfd2       290
#define SYS_epoll_create1  291

#define SC(n, a, b, c, d, e, f) \
    ((int)__syscall_ret(__syscall6((n), (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f))))

int epoll_create(int size)   { return SC(SYS_epoll_create, size, 0, 0, 0, 0, 0); }
int epoll_create1(int flags) { return SC(SYS_epoll_create1, flags, 0, 0, 0, 0, 0); }

int epoll_ctl(int epfd, int op, int fd, struct epoll_event *event)
{
    return SC(SYS_epoll_ctl, epfd, op, fd, event, 0, 0);
}

int epoll_wait(int epfd, struct epoll_event *events, int maxevents, int timeout_ms)
{
    return SC(SYS_epoll_wait, epfd, events, maxevents, timeout_ms, 0, 0);
}

int epoll_pwait(int epfd, struct epoll_event *events, int maxevents, int timeout_ms, const sigset_t *mask)
{
    return SC(SYS_epoll_pwait, epfd, events, maxevents, timeout_ms, mask, 8);
}

int eventfd(unsigned int initval, int flags) { return SC(SYS_eventfd2, initval, flags, 0, 0, 0, 0); }

int eventfd_read(int fd, eventfd_t *value)
{
    return read(fd, value, sizeof(*value)) == (ssize_t)sizeof(*value) ? 0 : -1;
}

int eventfd_write(int fd, eventfd_t value)
{
    return write(fd, &value, sizeof(value)) == (ssize_t)sizeof(value) ? 0 : -1;
}
