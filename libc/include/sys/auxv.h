/* rozlibc — sys/auxv.h (ধাপ ৩৮ধ): কার্নেল প্রোগ্রাম শুরুর সময় যে তথ্য দেয় (auxv)।
 * getauxval(AT_PAGESZ), getauxval(AT_EXECFN) …; না থাকলে 0 (errno = ENOENT)। */
#ifndef _SYS_AUXV_H
#define _SYS_AUXV_H

#include <elf.h>

#ifdef __cplusplus
extern "C" {
#endif

unsigned long getauxval(unsigned long type);

#ifdef __cplusplus
}
#endif
#endif
