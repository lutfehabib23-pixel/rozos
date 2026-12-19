#ifndef ROZOS_LOCKSTAT_H
#define ROZOS_LOCKSTAT_H

#include <stdint.h>

/* ধাপ ৩৭ফ: লকের মাপ (kernel/lib/lockstat.c) — কোন লকে কতবার, কতক্ষণ অপেক্ষা; BKL কোন syscall কতক্ষণ ধরে রাখে।
 * সময় TSC-র cycle-এ জমা, দেখানোর সময় ms/µs-এ (বুট থেকে TSC বনাম টাইমার মিলিয়ে)। `kmon locks` */
#define LOCKSTAT_NSYS 1025                  /* ০ = syscall নয় (কার্নেল থ্রেড), n + 1 = syscall n (≤ ১০২২);
                                             * ৩৭ব: শেষ ঘর (১০২৪) = প্রোগ্রাম, এখনো syscall করেনি (fork-এর পরের page fault) */

/* অপেক্ষা শেষে (ধীর পথে শুধু)। ধাপ ৩৭ব: waiter = অপেক্ষাকারী থ্রেডের নাম, owner = অপেক্ষার শুরুতে লক যার হাতে
 * (দুটোই NULL হতে পারে) — সবচেয়ে লম্বা অপেক্ষার সাথে রাখা হয় */
void lockstat_wait(const char *name, uint64_t cycles, const char *waiter, const char *owner);
/* BKL ছাড়ার মুহূর্তে — BKL নিজেই সুরক্ষা। ধাপ ৩৭ব: who = ছাড়া থ্রেডের নাম; sysidx ০ (কার্নেল থ্রেড) হলে
 * থ্রেডের নাম ধরে আলাদা হিসাব */
void lockstat_bkl_hold(unsigned sysidx, uint64_t cycles, const char *who);
void lockstat_print(int reset);                           /* kmon locks [reset] */

#endif
