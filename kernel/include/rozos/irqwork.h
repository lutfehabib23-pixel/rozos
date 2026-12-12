/* rozOS — ধাপ ৩৪ঙ-১: ইন্টারাপ্ট থেকে "পরে করো" (irq work)
 *
 * ইন্টারাপ্ট/টিক থেকে এমন কাজ সরাসরি করা যায় না যা কার্নেলের বড় অবস্থা ছোঁয় (প্রসেস টেবিল,
 * signal …) — কার্নেলের কাজ অন্য কোরে চললে সেই মুহূর্তে প্রসেস মুছে যেতে পারে। তাই ইন্টারাপ্ট
 * শুধু কাজটা সারিতে রাখে (spinlock, দ্রুত), আর "kworker" কার্নেল থ্রেড সাধারণ কার্নেলের প্রসঙ্গে
 * (অন্য সব কার্নেল কোডের মতো নিয়মে) সেটা করে। দেরি সাধারণত ১ ms-এর কম। */
#ifndef ROZOS_IRQWORK_H
#define ROZOS_IRQWORK_H

#include <stdint.h>

typedef void (*irqwork_fn_t)(uint64_t arg);

/* যেকোনো প্রসঙ্গ থেকে (ইন্টারাপ্ট সহ)। 0 = রাখা হলো, −1 = সারি ভরা (কাজ বাদ, গোনা হয়) */
int  irqwork_queue(irqwork_fn_t fn, uint64_t arg);
void irqwork_init(void);                         /* sched_init-এর পরে: kworker থ্রেড */
void irqwork_stats(uint64_t *queued, uint64_t *done, uint64_t *dropped);

#endif
