/* rozlibc — ধাপ ৩৯ট: প্রোগ্রামের stack protector (gcc -fstack-protector-strong -mstack-protector-guard=global)
 *
 * gcc অ্যারে/ঠিকানা-নেওয়া লোকালের ফাংশনে ঢোকার সময় __stack_chk_guard-এর কপি স্ট্যাকে রাখে, ফেরার আগে মেলায় —
 * না মিললে __stack_chk_fail: বার্তা আর abort (SIGABRT)। guard global (TLS-এর %fs:0x28 নয়: rozlibc-র থ্রেড-কাঠামোয়
 * ওই ঘরে অন্য জিনিস — ABI বদল লাগত, পুরোনো প্যাকেজ ভাঙত)। __libc_start একদম শুরুতে কার্নেলের AT_RANDOM-এর
 * ৮ বাইট বসায় (নিচের বাইট ০ — C স্ট্রিং-কপি এখানে থামে)। __libc_start ছাড়া চলা প্রোগ্রামে (tcc -run) শুরুর মানই থাকে।
 * tcc দিয়ে বানানো প্রোগ্রামে canary নেই (tcc সমর্থন করে না) — তবে libc.a-র ফাংশনে থাকে। */
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>

#define AT_RANDOM_ID 25

__attribute__((visibility("default"))) uintptr_t __stack_chk_guard = 0x00b7e15163a9d200UL;

extern char *__progname;

#if defined(__GNUC__) && !defined(__TINYC__) && !defined(__clang__) && __GNUC__ >= 11
__attribute__((no_stack_protector))
#endif
void __roz_ssp_init(unsigned long *auxv)
{
    uintptr_t g = 0;
    if (!auxv) return;
    for (; auxv[0]; auxv += 2) {
        if (auxv[0] == AT_RANDOM_ID && auxv[1]) {
            memcpy(&g, (const void *)auxv[1], sizeof(g));
            g &= ~(uintptr_t)0xFF;
            if (g) __stack_chk_guard = g;
            return;
        }
    }
}

__attribute__((visibility("default"), noreturn)) void __stack_chk_fail(void)
{
    static const char a[] = "*** stack smashing detected ***: ", b[] = " terminated\n";
    const char *n = __progname && __progname[0] ? __progname : "program";
    (void)!write(2, a, sizeof(a) - 1);
    (void)!write(2, n, strlen(n));
    (void)!write(2, b, sizeof(b) - 1);
    abort();
}
