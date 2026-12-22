/* rozOS — ধাপ ৩৮প: ফাইলের শুধু-পড়ার পাতা সব প্রসেসে ভাগ (shared library / প্রোগ্রামের কোড)
 * বিস্তারিত kernel/mm/fcache.c-এর মাথায়। */
#ifndef ROZOS_FCACHE_H
#define ROZOS_FCACHE_H

#include <stdint.h>
#include <rozos/vmm.h>

/* fd-র ফাইলের off (পেজ-সীমায়) থেকে len বাইট sp-এর va-তে শুধু-পড়া ভাগ করা পাতায় ম্যাপ
 * (flags-এ VMM_WRITE থাকা চলবে না)। 0 = হলো; < 0 = এই পথ চলবে না — ডাকা জায়গা আগের মতো পড়ে নেয়। */
int  fcache_map(int fd, struct vmm_space *sp, uint64_t va, uint64_t off, uint64_t len, uint32_t flags);
/* কেউ আর ব্যবহার করছে না এমন ফাইলের পাতা মুক্ত (অপেক্ষা করে না — ব্যস্ত থাকলে পরের বার) */
void fcache_sweep(void);
/* ফাইলে লেখা/মাপ বদলের আগে (vfs.c, vfs_lock ধরা): সেই ফাইলের ক্যাশ করা পাতা বাদ */
struct vnode;
void fcache_invalidate(const struct vnode *vn);
/* ক্যাশে থাকা বাইট (sysinfo-র sharedram) আর kmon-এর জন্য তথ্য */
uint64_t fcache_bytes(void);
void fcache_stats(uint64_t out[4]);   /* ফাইল, পাতা, মোট ম্যাপ, ডিস্ক থেকে পড়া পাতা */

#endif
