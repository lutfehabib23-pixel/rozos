/* rozlibc — memfd_create আর msync (ধাপ ৪০জ; কার্নেল: mm/shm.c)
 *
 * syscall.c-তে নয়, আলাদা ফাইলে: আগে বানানো পোর্ট (js, webrender) এই দুটোর নিজের বিকল্প রাখে — একই .o-তে
 * থাকলে libc.a-র সাথে লিংকে "multiple definition" হতো। */

#include <sys/mman.h>
#include <rozos.h>

#define SYS_msync         26
#define SYS_memfd_create  319

int msync(void *addr, size_t len, int flags)
{
    return (int)__syscall_ret(__syscall6(SYS_msync, (long)addr, (long)len, flags, 0, 0, 0));
}

int memfd_create(const char *name, unsigned int flags)
{
    return (int)__syscall_ret(__syscall6(SYS_memfd_create, (long)name, flags, 0, 0, 0, 0));
}
