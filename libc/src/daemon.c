/* rozlibc — daemon(), chroot(), ptsname() (ধাপ ৪২aw; QEMU আর পুরোনো UNIX প্রোগ্রামের জন্য)
 *
 * daemon(nochdir, noclose): fork — মা সাথে সাথে শেষ (_exit 0), সন্তান setsid() করে নতুন session-এ; nochdir 0 হলে "/"-এ
 * যায়, noclose 0 হলে 0/1/2 /dev/null-এ। glibc-র মতো একবারই fork (দ্বিতীয় fork নেই)।
 * chroot: rozOS-এর কার্নেলে root বদলানো নেই — -1, errno ENOSYS (QEMU শুধু -chroot দিলে ডাকে)।
 * ptsname/ptsname_r: rozOS-এর pty-র কোনো নাম নেই (openpty-র name খালি) — NULL / ENOTTY। */
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>
#include <errno.h>

int daemon(int nochdir, int noclose)
{
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid > 0) _exit(0);                       /* মা: শেষ */
    if (setsid() < 0) return -1;
    if (!nochdir && chdir("/") < 0) return -1;
    if (!noclose) {
        int fd = open("/dev/null", O_RDWR);
        if (fd < 0) return -1;
        dup2(fd, 0);
        dup2(fd, 1);
        dup2(fd, 2);
        if (fd > 2) close(fd);
    }
    return 0;
}

int chroot(const char *path)
{
    (void)path;
    errno = ENOSYS;
    return -1;
}

char *ptsname(int fd)
{
    (void)fd;
    errno = ENOTTY;
    return NULL;
}

int ptsname_r(int fd, char *buf, size_t len)
{
    (void)fd; (void)buf; (void)len;
    errno = ENOTTY;
    return ENOTTY;
}
