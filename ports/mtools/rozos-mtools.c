/* rozOS — mtools-এর ডিস্ক-নিরাপত্তা (ধাপ ৪২aq; help fat-tools)
 *
 * mtools ছবি বা ডিস্ক খোলে একটাই জায়গায় (plain_io.c-র open)। Makefile সেখানে -Dopen=rozos_mtools_open দেয়, সোর্সে
 * হাত না দিয়ে। লেখার জন্য খুললে ports/fatsafe-এর নিয়ম: mount করা ডিস্ক বা rozOS যে ডিস্ক থেকে চলছে → না (EBUSY)।
 * পড়া (mdir, mtype, minfo ...) আর ছবি-ফাইল সবসময় চলে।
 *
 * মাপ: rozOS-এর devfs-এ ডিস্ক "character device", মাপ দেয় না — mformat তখন "Disk size not known" বলে থামে।
 * plain_io.c-র fstat-এর বদলে (-Dfstat=rozos_mtools_fstat) ডিস্ককে মাপসহ সাধারণ ফাইলের মতো দেখানো হয় (mtools
 * ছবি-ফাইলের মাপ এভাবেই নেয়)। partition-এর "hidden sectors" mformat লেখে না — বুটের partition-এ mkfs.fat ভালো। */
#include <stdio.h>
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <rozos.h>
#include "../fatsafe/fatsafe.h"

int rozos_mtools_open(const char *path, int flags, ...)
{
    char why[320];
    int mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    if ((flags & O_ACCMODE) != O_RDONLY && fatsafe_busy(path, why, sizeof(why))) {
        fprintf(stderr, "mtools: %s (reading only: mdir, mtype, mcopy from it)\n", why);
        errno = EBUSY;
        return -1;
    }
    return open(path, flags, mode);
}

int rozos_mtools_fstat(int fd, struct stat *st)
{
    const struct rozos_diskinfo *d;
    int r = fstat(fd, st);
    if (r == 0 && S_ISCHR(st->st_mode) && (d = fatsafe_disk(fd)) && d->sector_count) {
        st->st_mode = (st->st_mode & ~S_IFMT) | S_IFREG;
        st->st_size = (off_t)(d->sector_count * (unsigned long long)(d->sector_size ? d->sector_size : 512));
    }
    return r;
}
