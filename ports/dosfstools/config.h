/* rozOS — dosfstools 4.2-এর config.h (ধাপ ৪২aq): autoconf নয়, rozlibc-র জন্য হাতে। Makefile -include দিয়ে সব ফাইলে দেয় */
#define PACKAGE "dosfstools"
#define VERSION "4.2"
/* HAVE_ICONV নেই: rozlibc-র iconv CP850 চেনে না, তাই dosfstools-এর নিজের CP850 টেবিল (একই ফল, বাড়তি বার্তা ছাড়া) */
#define HAVE_VASPRINTF 1
#define HAVE_DECL_GETMNTENT 0
#define HAVE_DECL_GETMNTINFO 0
#define HAVE_ENDIAN_H 1
/* rozlibc-র sys/ioctl.h-এ Linux-এর _IO* নেই: blkdev.c-র BLK* সংখ্যা বানাতে (rozOS এগুলো চেনে না, ioctl ব্যর্থ হয়ে
 * lseek দিয়ে মাপ নেয়) */
#include <sys/ioctl.h>
#ifndef _IOC
#define _IOC(d, t, n, s) (((d) << 30) | ((t) << 8) | (n) | ((s) << 16))
#define _IO(t, n)        _IOC(0U, (t), (n), 0)
#define _IOR(t, n, ty)   _IOC(2U, (t), (n), sizeof(ty))
#define _IOW(t, n, ty)   _IOC(1U, (t), (n), sizeof(ty))
#endif
#define ICONV_CONST
