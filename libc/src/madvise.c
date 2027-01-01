/* rozlibc — madvise আর posix_madvise (ধাপ ৪২ah)
 *
 * কার্নেলে madvise syscall নেই; পরামর্শটা শুধু গতির জন্য, ফল বদলায় না, তাই POSIX মেনে এখানে উপেক্ষা।
 * আলাদা ফাইলে (memfd.c-র মতো): নিজের madvise রাখা পোর্টের সাথে libc.a-তে "multiple definition" হবে না। */

#include <sys/mman.h>
#include <errno.h>
#include <stdint.h>

static int advice_ok(void *addr, int advice)
{
    if ((uintptr_t)addr & 4095) return EINVAL;                      /* পাতার শুরু থেকে হতে হয় */
    if (advice < MADV_NORMAL || advice > MADV_DONTNEED) return EINVAL;
    return 0;
}

int posix_madvise(void *addr, size_t len, int advice)
{
    (void)len;
    return advice_ok(addr, advice);
}

int madvise(void *addr, size_t len, int advice)
{
    int e = advice_ok(addr, advice);
    (void)len;
    if (e) { errno = e; return -1; }
    return 0;
}
