/* rozlibc — prctl আর seccomp (ধাপ ৪০থ; কার্নেল: proc/seccomp.c, help seccomp)
 *
 * আলাদা ফাইলে: আগে বানানো পোর্ট (js, webrender) prctl-এর নিজের বিকল্প রাখে — একই .o-তে থাকলে লিংকে
 * "multiple definition" হতো। */

#include <stdarg.h>
#include <sys/prctl.h>
#include <linux/seccomp.h>
#include <rozos.h>

#define SYS_prctl    157
#define SYS_seccomp  317

int prctl(int op, ...)
{
    va_list ap;
    long a, b, c, d;
    va_start(ap, op);
    a = va_arg(ap, long);
    b = va_arg(ap, long);
    c = va_arg(ap, long);
    d = va_arg(ap, long);
    va_end(ap);
    return (int)__syscall_ret(__syscall6(SYS_prctl, op, a, b, c, d, 0));
}

int seccomp(unsigned int op, unsigned int flags, void *args)
{
    return (int)__syscall_ret(__syscall6(SYS_seccomp, (long)op, (long)flags, (long)args, 0, 0, 0));
}
