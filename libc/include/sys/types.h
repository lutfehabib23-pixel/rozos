/* rozlibc — sys/types.h */
#ifndef _SYS_TYPES_H
#define _SYS_TYPES_H
#ifdef __cplusplus
extern "C" {
#endif
#include <_rozlibc.h>
/* ধাপ ৪২aw: BSD-র ছোট নাম (QEMU-র net/eth.h, পুরোনো নেটওয়ার্ক কোড); arpa/nameser.h-ও একই চিহ্ন দেখে */
#ifndef _ROZ_U_CHAR
#define _ROZ_U_CHAR
typedef unsigned char  u_char;
typedef unsigned short u_short;
typedef unsigned int   u_int;
typedef unsigned long  u_long;
#endif
#ifdef __cplusplus
}
#endif
#endif
