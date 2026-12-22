/* rozOS libc — ধাপ ৩৮ত: ptrace() (glibc-এর মতো: PEEK*-এ ফল ফেরত মান হিসেবে) */
#include <stdarg.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/ptrace.h>
#include <rozos.h>

long ptrace(int request, ...)
{
    va_list ap;
    pid_t pid;
    void *addr, *data;
    long ret, word = 0;
    va_start(ap, request);
    pid = va_arg(ap, pid_t);
    addr = va_arg(ap, void *);
    data = va_arg(ap, void *);
    va_end(ap);
    if (request >= PTRACE_PEEKTEXT && request <= PTRACE_PEEKUSER) {
        ret = __syscall6(101, request, pid, (long)addr, (long)&word, 0, 0);
        if (ret < 0) { errno = (int)-ret; return -1; }
        errno = 0;
        return word;
    }
    ret = __syscall6(101, request, pid, (long)addr, (long)data, 0, 0);
    if (ret < 0) { errno = (int)-ret; return -1; }
    return ret;
}
