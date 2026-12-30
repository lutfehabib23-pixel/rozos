/* rozOS — ধাপ ৩৮প: ফাইলের শুধু-পড়ার পাতা সব প্রসেসে ভাগ (shared library / প্রোগ্রামের কোড)
 * বিস্তারিত kernel/mm/fcache.c-এর মাথায়। */
#ifndef ROZOS_FCACHE_H
#define ROZOS_FCACHE_H

#include <stdint.h>
#include <rozos/vmm.h>

/* fd-র ফাইলের off (পেজ-সীমায়) থেকে len বাইট sp-এর va-তে শুধু-পড়া ভাগ করা পাতায় ম্যাপ
 * (ধাপ ৪০ন: VMM_WRITE থাকলে লিখলে নিজের কপি; বড় ম্যাপে পাতা আসে প্রথম ছোঁয়ায়)। 0 = হলো; < 0 = এই পথ চলবে না — ডাকা জায়গা আগের মতো পড়ে নেয়। */
int  fcache_map(int fd, struct vmm_space *sp, uint64_t va, uint64_t off, uint64_t len, uint32_t flags);
/* কেউ আর ব্যবহার করছে না এমন ফাইলের পাতা মুক্ত (অপেক্ষা করে না — ব্যস্ত থাকলে পরের বার) */
void fcache_sweep(void);
/* ফাইলে লেখা/মাপ বদলের আগে (vfs.c, vn-এর mount-এর lock ধরা): সেই ফাইলের ক্যাশ করা পাতা বাদ */
struct vnode;
void fcache_invalidate(const struct vnode *vn);
/* ক্যাশে থাকা বাইট (sysinfo-র sharedram) আর kmon-এর জন্য তথ্য */
uint64_t fcache_bytes(void);
/* ধাপ ৪০ন: demand paging — চিহ্ন (vmm.h) এন্ট্রিকে id দিয়ে চেনে; চিহ্ন যতক্ষণ আছে এন্ট্রি ততক্ষণ থাকে */
void     fcache_lazy_add(unsigned id, int64_t delta);
uint64_t fcache_page(unsigned id, uint64_t idx);           /* RAM-এ থাকলে ফিজিক্যাল ঠিকানা, নইলে 0 */
int      fcache_fill(unsigned id, uint64_t idx);           /* পড়ে আনা (আশপাশসহ), তারপর একটা ref ছাড়া; 0 / -ERRNO */
void fcache_stats(uint64_t out[4]);   /* ফাইল, পাতা, মোট ম্যাপ, ডিস্ক থেকে পড়া পাতা */

#endif
