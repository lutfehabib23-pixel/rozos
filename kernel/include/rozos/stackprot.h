/* rozOS — ধাপ ৩৯ঝ: kernel stack protector (kernel/lib/stackprot.c)
 * gcc-র -fstack-protector-strong -mstack-protector-guard=global: যেসব ফাংশনে অ্যারে বা ঠিকানা-নেওয়া
 * লোকাল আছে, ঢোকার সময় স্ট্যাকে __stack_chk_guard-এর কপি, ফেরার আগে মেলানো — না মিললে
 * __stack_chk_fail (panic)। global (FS নয়): kernel-এ FS এখনো ইউজারের TCB দেখায়। TCC-বিল্ড kernel-এ নেই। */
#ifndef ROZOS_STACKPROT_H
#define ROZOS_STACKPROT_H

#include <stdint.h>

/* guard বদলানোর সময় যে ফাংশন চালু থাকে (kmain), সেটা protector ছাড়া — নইলে ফেরার সময় পুরোনো মান */
#if defined(__GNUC__) && !defined(__TINYC__) && !defined(__clang__) && __GNUC__ >= 11
#define ROZ_NO_STACK_PROTECTOR __attribute__((no_stack_protector))
#else
#define ROZ_NO_STACK_PROTECTOR
#endif

extern uintptr_t __stack_chk_guard;
void stackprot_init(void);                     /* kmain-এর একদম শুরুতে */
int  stackprot_on(void);                       /* এই kernel protector দিয়ে বানানো কিনা */

#endif
