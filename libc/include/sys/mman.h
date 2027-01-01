/* rozlibc — sys/mman.h */
#ifndef _SYS_MMAN_H
#define _SYS_MMAN_H
#ifdef __cplusplus
extern "C" {
#endif

#include <_rozlibc.h>

#define PROT_NONE  0
#define PROT_READ  1
#define PROT_WRITE 2
#define PROT_EXEC  4

#define MAP_SHARED    0x01
#define MAP_PRIVATE   0x02
#define MAP_FIXED     0x10
#define MAP_ANONYMOUS 0x20
#define MAP_ANON      MAP_ANONYMOUS
#define MAP_FAILED    ((void *)-1)

void *mmap(void *addr, size_t len, int prot, int flags, int fd, off_t off);
int   munmap(void *addr, size_t len);
int   mprotect(void *addr, size_t len, int prot);

/* ধাপ ৪০জ: সাধারণ ফাইলের MAP_SHARED — ম্যাপে লেখা ফাইলে যায়, অন্য প্রসেসও দেখে, read()/write()-এর সাথে মেলে।
 * ফাইলে লেখা হয় msync, fsync, sync-এ, আর শেষ munmap/exit-এ। */
#define MS_ASYNC      1
#define MS_INVALIDATE 2
#define MS_SYNC       4
int   msync(void *addr, size_t len, int flags);

/* ধাপ ৪২ah: madvise — শুধু পরামর্শ, rozOS মেনে নেয় কিন্তু কিছু বদলায় না (জানা পরামর্শ আর পাতার সীমার ঠিকানায় 0,
 * নইলে EINVAL)। মান Linux-এর মতো। Linux-এর MADV_DONTNEED নামহীন মেমোরি শূন্য করে — এখানে করে না।
 * GCC-র C++ modules (module.cc) mmap দিয়ে ফাইল পড়লে MADV_RANDOM দেয় */
#define MADV_NORMAL     0
#define MADV_RANDOM     1
#define MADV_SEQUENTIAL 2
#define MADV_WILLNEED   3
#define MADV_DONTNEED   4
#define POSIX_MADV_NORMAL     MADV_NORMAL
#define POSIX_MADV_RANDOM     MADV_RANDOM
#define POSIX_MADV_SEQUENTIAL MADV_SEQUENTIAL
#define POSIX_MADV_WILLNEED   MADV_WILLNEED
#define POSIX_MADV_DONTNEED   MADV_DONTNEED
int   madvise(void *addr, size_t len, int advice);
int   posix_madvise(void *addr, size_t len, int advice);   /* errno নয়, ভুলের নম্বর ফেরত দেয় (POSIX) */

/* ধাপ ৪০জ: নামহীন মেমোরি-ফাইল; fd SCM_RIGHTS দিয়ে অন্য প্রসেসে পাঠিয়ে দুজনে MAP_SHARED করা যায়।
 * সিল: <fcntl.h>-এর F_ADD_SEALS (MFD_ALLOW_SEALING দিলে) */
#define MFD_CLOEXEC       0x0001U
#define MFD_ALLOW_SEALING 0x0002U
#define MFD_NOEXEC_SEAL   0x0008U
#define MFD_EXEC          0x0010U
int   memfd_create(const char *name, unsigned int flags);

/* ধাপ ১৩: shared memory — দুই প্রসেস একই মেমোরি দেখে
 *   int fd = shm_open("/mybuf", O_CREAT | O_RDWR, 0600);
 *   ftruncate(fd, 4096);
 *   char *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
 *   ... অন্য প্রসেস একই নামে shm_open + mmap করলে একই বাইট দেখে ...
 *   shm_unlink("/mybuf");   // নাম মোছা; শেষ ম্যাপ/fd বন্ধ হলে মেমোরি ফেরত
 * MAP_SHARED | MAP_ANONYMOUS: নামহীন — fork-এর পর মা-সন্তান ভাগ করে।
 * /dev/fb0-ও MAP_SHARED দিয়ে ম্যাপ হয় (<sys/fb.h>)। */
int   shm_open(const char *name, int oflag, mode_t mode);
int   shm_unlink(const char *name);

#ifdef __cplusplus
}
#endif
#endif
