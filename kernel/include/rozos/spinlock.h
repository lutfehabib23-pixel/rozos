/* rozOS — ধাপ ২০ক: atomic অপারেশন আর spinlock (একাধিক CPU কোরের জন্য)
 *
 * এক কোরে "ইন্টারাপ্ট বন্ধ = একা" যথেষ্ট ছিল; একাধিক কোরে দুই কোর একসাথে একই মেমোরি
 * ছুঁতে পারে, তাই lock-prefix-যুক্ত নির্দেশ আর spinlock লাগে।
 *
 * spinlock: ticket lock (ন্যায্য — যে আগে অপেক্ষা করে সে আগে পায়)। ধরে রাখার সময় ঘুমানো
 * বা দীর্ঘ কাজ নয়। ইন্টারাপ্ট হ্যান্ডলারও যে lock নেয় সেটা সবসময় _irqsave দিয়ে নিতে হয়
 * (নইলে একই কোরে হ্যান্ডলার নিজের lock-এর জন্য চিরকাল অপেক্ষা করবে)।
 *
 * সব asm TCC-বান্ধব (rozOS-এর ভেতরে কার্নেল বিল্ড চলতেই হবে)। */
#ifndef ROZOS_SPINLOCK_H
#define ROZOS_SPINLOCK_H

#include <stdint.h>
#include <arch/x86_64/cpu.h>

#define compiler_barrier() __asm__ __volatile__("" : : : "memory")
#define cpu_mfence()       __asm__ __volatile__("mfence" : : : "memory")

/* *p += v, আগের মান ফেরত */
static inline uint32_t atomic_fetch_add32(volatile uint32_t *p, uint32_t v)
{
    __asm__ __volatile__("lock; xaddl %0, %1" : "+r"(v), "+m"(*p) : : "memory");
    return v;
}

static inline uint64_t atomic_fetch_add64(volatile uint64_t *p, uint64_t v)
{
    __asm__ __volatile__("lock; xaddq %0, %1" : "+r"(v), "+m"(*p) : : "memory");
    return v;
}

static inline void atomic_inc32(volatile uint32_t *p) { (void)atomic_fetch_add32(p, 1); }
static inline void atomic_inc64(volatile uint64_t *p) { (void)atomic_fetch_add64(p, 1); }

/* *p = v, আগের মান ফেরত (xchg-তে lock নিজে থেকেই) */
static inline uint32_t atomic_xchg32(volatile uint32_t *p, uint32_t v)
{
    __asm__ __volatile__("xchgl %0, %1" : "+r"(v), "+m"(*p) : : "memory");
    return v;
}

/* *p == old হলে *p = new; ফেরত: আগের মান (== old হলে সফল) */
static inline uint32_t atomic_cmpxchg32(volatile uint32_t *p, uint32_t old, uint32_t new_val)
{
    uint32_t prev;
    __asm__ __volatile__("lock; cmpxchgl %2, %1"
                         : "=a"(prev), "+m"(*p)
                         : "r"(new_val), "0"(old)
                         : "memory");
    return prev;
}

/* ধাপ ৩৪ঙ-১: *p |= v (ইন্টারাপ্টের জমানো স্ট্যাটাস বিট) */
static inline void atomic_or32(volatile uint32_t *p, uint32_t v)
{
    __asm__ __volatile__("lock; orl %1, %0" : "+m"(*p) : "r"(v) : "memory");
}

static inline uint32_t atomic_load32(const volatile uint32_t *p)
{
    uint32_t v = *p;
    compiler_barrier();
    return v;
}

static inline void atomic_store32(volatile uint32_t *p, uint32_t v)
{
    compiler_barrier();
    *p = v;                                  /* x86-এ সাধারণ store-ই release */
    compiler_barrier();
}

typedef struct spinlock {
    volatile uint32_t next;                  /* পরের টিকিট */
    volatile uint32_t owner;                 /* এখন যার পালা */
} spinlock_t;

#define SPINLOCK_INIT { 0, 0 }

static inline void spin_init(spinlock_t *l) { l->next = 0; l->owner = 0; }

/* ধাপ ৩৪ঙ-১: আটকে-থাকা পাহারা — এত বার ঘুরেও lock না পেলে (কয়েক সেকেন্ড) serial-এ একবার
 * জানায় (lock-এর ঠিকানা, কোর, থ্রেড), তারপর আগের মতোই অপেক্ষা করে। কিছু থামায় না —
 * শুধু deadlock খুঁজে পাওয়ার জন্য (kmon "smp" গোনা দেখায়)। kernel/lib/spinlock.c */
#define SPIN_STUCK_LOOPS (1u << 28)
void spin_stuck_report(spinlock_t *l, uint32_t me);

static inline void spin_lock(spinlock_t *l)
{
    uint32_t me = atomic_fetch_add32(&l->next, 1);
    uint32_t spins = 0;
    while (atomic_load32(&l->owner) != me) {
        cpu_pause();
        if (++spins == SPIN_STUCK_LOOPS) spin_stuck_report(l, me);
    }
    compiler_barrier();
}

static inline int spin_trylock(spinlock_t *l)
{
    uint32_t o = atomic_load32(&l->owner);
    return atomic_cmpxchg32(&l->next, o, o + 1) == o;
}

static inline void spin_unlock(spinlock_t *l)
{
    compiler_barrier();
    atomic_store32(&l->owner, l->owner + 1);  /* শুধু মালিক লেখে */
}

static inline int spin_is_locked(spinlock_t *l) { return atomic_load32(&l->owner) != atomic_load32(&l->next); }

static inline uint64_t spin_lock_irqsave(spinlock_t *l)
{
    uint64_t f = cpu_irq_save();
    spin_lock(l);
    return f;
}

static inline void spin_unlock_irqrestore(spinlock_t *l, uint64_t flags)
{
    spin_unlock(l);
    cpu_irq_restore(flags);
}

#endif
