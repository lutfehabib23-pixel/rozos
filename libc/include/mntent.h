/* rozlibc — mntent.h (ধাপ ৪২as): mount-এর তালিকা পড়া, Linux/glibc-র মতো
 *
 *   FILE *f = setmntent(MOUNTED, "r");          // MOUNTED = "/etc/mtab": এখনকার mount (কার্নেল থেকে)
 *   struct mntent *m;
 *   while ((m = getmntent(f))) printf("%s on %s (%s)\n", m->mnt_fsname, m->mnt_dir, m->mnt_type);
 *   endmntent(f);
 *
 * "/etc/mtab", "/proc/mounts" আর "/proc/self/mounts" rozOS-এ ফাইল নয়: setmntent কার্নেলের তালিকা (rozos_mounts,
 * `mount` কমান্ডের মতো) থেকে লেখা বানায় — ডিস্ক "/dev/sda2" নামে, বাকিরা (tmpfs, devfs) নিজের নামে। অন্য পথ (যেমন
 * কোনো fstab) সাধারণ ফাইল হিসেবে খোলে। getmntent-এর ফল স্থির জায়গায় (পরের ডাকে বদলায়); থ্রেডে getmntent_r। */
#ifndef _MNTENT_H
#define _MNTENT_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdio.h>

#define MOUNTED        "/etc/mtab"
#define _PATH_MOUNTED  "/etc/mtab"
#define _PATH_MNTTAB   "/etc/fstab"
#define MNTTAB         _PATH_MNTTAB

#define MNTTYPE_IGNORE "ignore"
#define MNTTYPE_NFS    "nfs"
#define MNTTYPE_SWAP   "swap"
#define MNTOPT_DEFAULTS "defaults"
#define MNTOPT_RO       "ro"
#define MNTOPT_RW       "rw"
#define MNTOPT_SUID     "suid"
#define MNTOPT_NOSUID   "nosuid"
#define MNTOPT_NOAUTO   "noauto"

struct mntent {
    char *mnt_fsname;   /* ডিভাইস বা নাম (/dev/sda2, tmpfs) */
    char *mnt_dir;      /* কোথায় (/, /tmp, /mnt/usb) */
    char *mnt_type;     /* ext2, fat, exfat, ntfs, iso9660, tmpfs, devfs ... */
    char *mnt_opts;     /* কমা দিয়ে আলাদা: "rw" */
    int   mnt_freq;
    int   mnt_passno;
};

FILE *setmntent(const char *path, const char *mode);
struct mntent *getmntent(FILE *f);
struct mntent *getmntent_r(FILE *f, struct mntent *m, char *buf, int buflen);
int   addmntent(FILE *f, const struct mntent *m);
int   endmntent(FILE *f);
char *hasmntopt(const struct mntent *m, const char *opt);

#ifdef __cplusplus
}
#endif
#endif
