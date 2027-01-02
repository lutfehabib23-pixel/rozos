/* rozOS — dosfstools-এর ডিস্ক-নিরাপত্তা (ধাপ ৪২aq; help fat-tools)
 *
 * Linux-এ mkfs.fat /proc/mounts দেখে mount করা ডিস্ক ফেরায়; rozOS-এ সেটা নেই, আর fsck.fat / fatlabel কিছুই দেখে না।
 * এখানে rozOS-এর নিয়ম (নিয়মটা নিজে ports/fatsafe/fatsafe.c-তে, mtools-ও সেটা ডাকে), সোর্সে হাত না দিয়ে
 * (Makefile: device_info.c-তে -Dis_device_mounted=..., io.c-তে -Dfs_open=...):
 *   - ছবি-ফাইল (.img) সবসময় চলে
 *   - ডিস্ক (/dev/sdX, sdX1 ...) যদি নিজে বা তার কোনো partition mount করা থাকে, বা rozOS সেখান থেকে চলছে → না
 *   - পড়া (fsck.fat -n) সবসময় চলে — বদলানোর জন্য খুললে তবেই যাচাই
 *
 * আরও দুটো rozOS-এর মাপে (একইভাবে -D দিয়ে):
 *   - ডিস্কের মাপ, sector-এর মাপ, partition-এর শুরু: Linux-এর ioctl/sysfs নেই, আর rozOS-এর devfs-এ ডিস্কও
 *     "character device" (S_ISBLK নয়) — তাই device_info.c-র get_device_info-র বদলে rozos_diskctl (help disks;
 *     fatsafe_disk: /dev-এর নামটা fd-র inode মিলিয়ে খোঁজা — devfs-এ প্রতিটা ডিস্কের inode আলাদা)
 *   - ডিস্কের read/write একবারে পুরোটা না-ও দিতে পারে (এক ডাকে সর্বোচ্চ 64 KiB): io.c আর mkfs.fat.c-র
 *     read/write বাকিটুকু না পাওয়া পর্যন্ত আবার ডাকে */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>
#include <rozos.h>
#include "device_info.h"
#include "../fatsafe/fatsafe.h"

/* weak: fsck.fat আর fatlabel-এ device_info.c নেই — সেখানে এটা ডাকাই হয় না */
int dosfs_orig_get_device_info(int fd, struct device_info *info) __attribute__((weak));
/* weak: mkfs.fat-এ io.c নেই (fs_open লাগেই না) — তখন এটা লিংক না হলেও চলে */
void dosfs_orig_fs_open(const char *path, int rw) __attribute__((weak));

int is_device_mounted(const char *path)          /* mkfs.fat */
{
    char why[320];
    if (!fatsafe_busy(path, why, sizeof(why))) return 0;
    fprintf(stderr, "mkfs.fat: %s\n", why);
    return 1;
}

void fs_open(const char *path, int rw)           /* fsck.fat, fatlabel: বদলানোর জন্য খুললে তবেই */
{
    char why[320];
    if (rw && fatsafe_busy(path, why, sizeof(why))) {
        fprintf(stderr, "%s: %s (reading only: -n)\n", path, why);
        exit(6);
    }
    dosfs_orig_fs_open(path, rw);
}

/* ---------- ডিস্কের তথ্য (mkfs.fat: device_info.c-র get_device_info-র বদলে) ---------- */
int get_device_info(int fd, struct device_info *info)
{
    int ret = dosfs_orig_get_device_info(fd, info);  /* ছবি-ফাইল: মাপ এখানেই */
    const struct rozos_diskinfo *d = fatsafe_disk(fd);
    if (!d) return ret;
    info->type = d->removable ? TYPE_REMOVABLE : TYPE_FIXED;
    info->partition = (int)d->part_number;           /* 0 = পুরো ডিস্ক */
    info->has_children = !d->part_number && d->partitions > 0;
    info->sector_size = d->sector_size ? (int)d->sector_size : 512;
    info->size = (long long)(d->sector_count * (unsigned long long)info->sector_size);
    info->geom_start = d->part_number ? (long long)d->start_lba : 0;   /* FAT-এর "hidden sectors" */
    return 0;
}

/* ---------- পুরো read/write (io.c, mkfs.fat.c-র read/write-এর বদলে) ---------- */
ssize_t rozos_dosfs_read(int fd, void *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, (char *)buf + got, n - got);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return got ? (ssize_t)got : -1;
        if (r == 0) break;                               /* শেষ */
        got += (size_t)r;
    }
    return (ssize_t)got;
}

ssize_t rozos_dosfs_write(int fd, const void *buf, size_t n)
{
    size_t put = 0;
    while (put < n) {
        ssize_t r = write(fd, (const char *)buf + put, n - put);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return put ? (ssize_t)put : -1;
        if (r == 0) break;
        put += (size_t)r;
    }
    return (ssize_t)put;
}
