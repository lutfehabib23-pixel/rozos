/* rozOS — ধাপ ৩৯ঝ: kernel stack protector-এর guard আর ব্যর্থতা (rozos/stackprot.h দেখুন) */
#include <stdint.h>
#include <rozos/stackprot.h>
#include <rozos/panic.h>

/* বুটের আগে একটা অশূন্য মান (শূন্য-বাইটসহ — strcpy-ধাঁচের overflow আটকায়); stackprot_init র‍্যান্ডম বসায় */
uintptr_t __stack_chk_guard = 0x00e4c1a9f37b2d00ULL;

static int rd_rand(uint64_t *v, int seed)
{
    uint32_t a, b, c, d;
    unsigned char ok = 0;
    int i;
    __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(seed ? 7u : 1u), "c"(0u));
    if (seed ? !((b >> 18) & 1) : !((c >> 30) & 1)) return 0;    /* RDSEED: 7.EBX[18], RDRAND: 1.ECX[30] */
    for (i = 0; i < 10 && !ok; i++) {
        if (seed) __asm__ __volatile__(".byte 0x48, 0x0f, 0xc7, 0xf8; setc %1" : "=a"(*v), "=qm"(ok));   /* rdseed rax */
        else __asm__ __volatile__(".byte 0x48, 0x0f, 0xc7, 0xf0; setc %1" : "=a"(*v), "=qm"(ok));        /* rdrand rax */
    }
    return ok;
}

ROZ_NO_STACK_PROTECTOR void stackprot_init(void)
{
    uint64_t g = 0, r, lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    g ^= (hi << 32 | lo) * 0x9E3779B97F4A7C15ULL;
    if (rd_rand(&r, 1)) g ^= r;
    if (rd_rand(&r, 0)) g ^= r * 0xBF58476D1CE4E5B9ULL;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    g ^= (hi << 32 | lo) << 17;
    g &= ~0xFFULL;                               /* নিচের বাইট শূন্য (C স্ট্রিং-কপি এখানে থামে) */
    if (!g) g = 0x00e4c1a9f37b2d00ULL;
    __stack_chk_guard = (uintptr_t)g;
}

int stackprot_on(void)
{
#if defined(__SSP_STRONG__) || defined(__SSP__) || defined(__SSP_ALL__)
    return 1;
#else
    return 0;
#endif
}

/* gcc ডাকে: কোনো ফাংশনের স্ট্যাকে লেখা সীমা পেরিয়ে guard নষ্ট করেছে */
__attribute__((noreturn)) void __stack_chk_fail(void)
{
    kpanic("stack smashing detected: a kernel function's stack was overwritten (return to %p)",
           __builtin_return_address(0));
    for (;;) { }
}
