/* rozlibc — sys/eventfd.h (ধাপ ৪০জ): fd হিসেবে একটা গণনা; এক থ্রেড/প্রসেস আরেকটার poll/epoll_wait জাগাতে
 *
 *   int e = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
 *   eventfd_write(e, 1);              // যোগ: এখন e-তে POLLIN
 *   eventfd_t v; eventfd_read(e, &v); // মোট পাওয়া যায়, গণনা আবার 0 (EFD_SEMAPHORE হলে 1 করে কমে)
 */
#ifndef _SYS_EVENTFD_H
#define _SYS_EVENTFD_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

typedef uint64_t eventfd_t;

#define EFD_SEMAPHORE 0x00001
#define EFD_NONBLOCK  0x00800
#define EFD_CLOEXEC   0x80000

int eventfd(unsigned int initval, int flags);
int eventfd_read(int fd, eventfd_t *value);
int eventfd_write(int fd, eventfd_t value);

#ifdef __cplusplus
}
#endif
#endif
