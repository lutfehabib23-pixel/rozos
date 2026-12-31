/* rozOS — Virtual Memory Manager (x86_64 ৪-লেভেল পেজিং, PML4)
 *
 * ভার্চুয়াল ঠিকানার বিন্যাস:
 *   0x0000000000000000 - 0x00007FFFFFFFFFFF  ইউজার স্পেস (প্রতিটি প্রসেসের আলাদা, PML4 0-255)
 *   0xFFFF800000000000 - ...                 HHDM: ফিজিক্যাল মেমোরির সরাসরি ম্যাপ
 *                                            (Limine-এর একই offset; ডিভাইস MMIO-ও এখানে)
 *   0xFFFFFFFF80000000 - ...                 কার্নেল ইমেজ (.text RX, .rodata R, .data/.bss RW)
 *
 * কার্নেল-অর্ধেকের (PML4 256-511) সব PDPT শুরুতেই তৈরি করা থাকে, তাই নতুন প্রসেসের
 * PML4-এ শুধু এই ২৫৬টা এন্ট্রি কপি করলেই কার্নেলের সব ম্যাপিং (পরে যোগ হওয়াগুলোও)
 * সব প্রসেসে দেখা যায়। ইউজার পেজে VMM_USER না দিলে Ring 3 থেকে অ্যাক্সেস করা যায় না —
 * এটাই কার্নেল/ইউজার মেমোরি সুরক্ষা। */
#ifndef ROZOS_VMM_H
#define ROZOS_VMM_H

#include <stdint.h>
#include <stddef.h>

#define VMM_PAGE_SIZE      4096ULL
#define VMM_HUGE_PAGE_SIZE (2ULL * 1024 * 1024)

#define VMM_USER_TOP       0x0000800000000000ULL
#define VMM_KERNEL_IMAGE   0xFFFFFFFF80000000ULL

/* ম্যাপিং ফ্ল্যাগ */
#define VMM_WRITE    0x01
#define VMM_USER     0x02     /* Ring 3 থেকে অ্যাক্সেসযোগ্য */
#define VMM_EXEC     0x04     /* না দিলে NX (CPU সাপোর্ট করলে) */
#define VMM_NOCACHE  0x08     /* ডিভাইস মেমোরি: uncached (PAT 3) */
#define VMM_WC       0x10     /* write-combining (PAT 5, ফ্রেমবাফার) */
/* ধাপ ১৩: ভাগ করা পেজ (shared memory, /dev/fb0) — ফ্রেমটা এই ঠিকানা-স্থানের নিজের নয়:
 * আনম্যাপ/প্রসেস শেষে মুক্ত হয় না, fork-এ কপি নয়, একই ফ্রেম ম্যাপ হয়। প্রতিবার ম্যাপ
 * (fork) আর আনম্যাপে hook ডাকা হয় (shm.c হিসাব রাখে)। PTE-র সফটওয়্যার বিট 9। */
#define VMM_SHARED   0x20
/* ধাপ ৩৪ঙ-৬ (COW fork): fork-এ ভাগ হওয়া নিজস্ব পেজ — ফ্রেমের গণনা (কয়টা PTE) vmm রাখে; PTE সবসময়
 * শুধু-পড়া (বিট 10)। VMM_COWW = আসলে লেখা যায় (বিট 11): লিখতে গেলে vmm_cow_break কপি করে (বা একাই
 * থাকলে সেটাই লেখা-যোগ্য করে)। ম্যাপে VMM_COW দিলে VMM_WRITE → VMM_COWW হয় (mprotect এভাবে রাখে)। */
#define VMM_COW      0x40
#define VMM_COWW     0x80
/* ধাপ ৪০জ: ভাগ করা পেজ, যেটা mprotect দিয়েও লেখা-যোগ্য করা যাবে না (শুধু-পড়া fd থেকে ম্যাপ, বা F_SEAL_WRITE
 * দেওয়া memfd)। PTE-র সফটওয়্যার বিট 52; fork-এ সন্তানও পায়। */
#define VMM_NOWR     0x100
/* ধাপ ৪১ছ: PROT_NONE — পেজ থাকে (ফ্রেম, fork, munmap আগের মতো), কিন্তু PTE-তে USER বিট নেই আর সফটওয়্যার বিট ৫৩;
 * ইউজারের যেকোনো ছোঁয়ায় fault → SIGSEGV। আগে PROT_NONE-এর পরেও পড়া যেত */
#define VMM_NONE     0x200

struct vmm_space {
    uint64_t pml4_phys;
};

/* ধাপ ৪০ন (demand paging): যে পেজ চাওয়া হয়েছে কিন্তু এখনো ছোঁয়া হয়নি, তার PTE-তে present নেই, আছে একটা চিহ্ন:
 * হয় "শূন্য পেজ", নয় "fcache-এর id নম্বর ফাইলের idx নম্বর পাতা", সাথে অনুমতি। ফ্রেম আসে প্রথম ছোঁয়ায়
 * (vmm_lazy_fault)। vmm_query এদের "ম্যাপ নেই" বলে; আলাদা করে জানতে vmm_lazy_query। আনম্যাপ, fork, mprotect
 * আর প্রসেস শেষ — সবাই চিহ্ন চেনে। সব বদল প্রসেসের mm_lock ধরে। */
void vmm_lazy_init(int enable);               /* cmdline `nolazy` → 0: আগের মতো সব সাথে সাথে */
int  vmm_lazy_enabled(void);
/* n পেজে চিহ্ন (জায়গাটা খালি থাকতে হবে); id 0 = শূন্য পেজ, নইলে fcache-এর। 1 = হলো, 0 = টেবিলের মেমোরি নেই
 * (যেটুকু বসেছে ডাকা জায়গা vmm_unmap_range দিয়ে সরায়) */
int  vmm_lazy_set(struct vmm_space *sp, uint64_t va, uint64_t n, uint32_t flags, unsigned id, uint64_t idx);
int  vmm_lazy_query(struct vmm_space *sp, uint64_t va, uint32_t *flags);      /* 1 = চিহ্ন আছে */
int  vmm_lazy_protect(struct vmm_space *sp, uint64_t va, uint32_t flags);     /* চিহ্নের অনুমতি বদল; 0 = চিহ্ন নেই */
/* প্রথম ছোঁয়া: 1 = পেজ এখন আছে, 0 = চিহ্ন নেই বা অনুমতি নেই, -1 = মেমোরি নেই, 2 = আগে ফাইল থেকে পড়তে হবে
 * (*id, *idx; এন্ট্রি ধরে রাখা — mm_lock ছেড়ে fcache_fill, সে-ই ছাড়ে, তারপর আবার ডাকা) */
int  vmm_lazy_fault(struct vmm_space *sp, uint64_t va, int write, int exec, unsigned *id, uint64_t *idx);
uint64_t vmm_lazy_zero_pending(void);         /* চাওয়া হয়েছে কিন্তু এখনো আসেনি, এমন শূন্য পেজ (সব প্রসেস) */
void vmm_lazy_stats(uint64_t out[4]);         /* অপেক্ষমাণ শূন্য, শূন্যের ফল্ট, আনা শূন্য পেজ, ফাইলের ফল্ট */

/* কার্নেলের নিজস্ব পেজ টেবিল বানিয়ে CR3-এ বসায়। শর্ত: pmm_init() হয়ে গেছে।
 * early_map দিয়ে আগে ম্যাপ করা MMIO নতুন টেবিলেও ম্যাপ করা হয়। */
int vmm_init(void);

struct vmm_space *vmm_kernel_space(void);
struct vmm_space *vmm_current_space(void);

int      vmm_map_page(struct vmm_space *sp, uint64_t virt, uint64_t phys, uint32_t flags);
/* ম্যাপিং সরিয়ে আগের ফিজিক্যাল ঠিকানা দেয় (0 = ম্যাপ ছিল না) */
uint64_t vmm_unmap_page(struct vmm_space *sp, uint64_t virt);
/* ধাপ ৪০দ: [start, end) সরানো আর ফ্রেম মুক্তি — অন্য কোরের TLB প্রতি পাতায় নয়, প্রতি ১২৮ পাতায় একবার মোছা */
void     vmm_unmap_range(struct vmm_space *sp, uint64_t start, uint64_t end);
/* একই ফ্রেমের শুধু অনুমতি বদল (mprotect)। TLB মোছা হয় না: শেষে (মাঝপথে ফিরলেও) vmm_flush_range */
int      vmm_remap_page_noflush(struct vmm_space *sp, uint64_t virt, uint64_t phys, uint32_t flags);
void     vmm_flush_range(struct vmm_space *sp, uint64_t start, uint64_t end);
int      vmm_map_range(struct vmm_space *sp, uint64_t virt, uint64_t phys,
                       uint64_t size, uint32_t flags);
uint64_t vmm_virt_to_phys(struct vmm_space *sp, uint64_t virt);   /* 0 = ম্যাপ নেই */

/* ডিভাইস মেমোরি HHDM-এ uncached ম্যাপ করে ভার্চুয়াল ঠিকানা দেয় (NULL = ব্যর্থ) */
volatile void *vmm_map_mmio(uint64_t phys, uint64_t size);

/* ইউজার প্রসেসের জন্য (ধাপ ৬): নতুন PML4, কার্নেল-অর্ধেক কপি করা */
struct vmm_space *vmm_create_space(void);
/* ইউজার-অর্ধেকের পেজ টেবিল ফেরত দেয়; free_frames = 1 হলে ম্যাপ করা পেজগুলোও */
void vmm_destroy_space(struct vmm_space *sp, int free_frames);
void vmm_destroy_space_long(struct vmm_space *sp);   /* ধাপ ৪১গ: একই কাজ (ফ্রেমসহ), বেশিরভাগটা BKL ছেড়ে; sp আর কেউ
                                                      * দেখে না, আর ডাকা থ্রেড অন্য কোনো lock ধরে নেই */
void vmm_switch(struct vmm_space *sp);

/* ধাপ ৬: 4 KiB পেজ ম্যাপ থাকলে 1; *phys ও *flags (VMM_WRITE/VMM_USER/VMM_EXEC) ভরে
 * (দুটোই NULL হতে পারে) */
int vmm_query(struct vmm_space *sp, uint64_t virt, uint64_t *phys, uint32_t *flags);
/* ধাপ ৬ (fork): src-এর সব ইউজার পেজ নতুন ফ্রেমে কপি করে dst-এ; ব্যর্থ হলে 0 */
/* ধাপ ৪২ধ: ভাগ করা যেসব পাতা [from, from+size)-এ, সেগুলো to-তে (একই offset); wc = write-combining। ফেরত কয়টা বদলাল।
 * ডাকার সময় ওই প্রসেসের mm_lock ধরা থাকবে */
uint64_t vmm_move_shared(struct vmm_space *sp, uint64_t from, uint64_t size, uint64_t to, int wc);
int vmm_clone_shared(struct vmm_space *dst, struct vmm_space *src);   /* ধাপ ৪১গ: আগে এটা (BKL ধরে): শুধু ভাগ করা পাতা */
int vmm_clone_user(struct vmm_space *dst, struct vmm_space *src);     /* তারপর এটা বা _cow (BKL লাগে না, mm_lock লাগে): বাকি সব */
/* ধাপ ৩৪ঙ-৬: COW fork — নিজস্ব পেজ কপি নয়, দুজনেই একই ফ্রেম শুধু-পড়া (গণনা বাড়ে); ভাগ করা পেজ
 * আগের মতো। শুধু এক-থ্রেডের প্রসেসে ডাকা (process.c)। গণনার টেবিল না থাকলে আগের কপি। */
int vmm_clone_user_cow(struct vmm_space *dst, struct vmm_space *src);
/* লেখার ফল্টে: 1 = এখন লেখা যায় (কপি বা একাই), 0 = COW-লেখার পেজ নয়, -1 = মেমোরি নেই।
 * ডাকা জায়গা প্রসেসের mm_lock ধরে */
int vmm_cow_break(struct vmm_space *sp, uint64_t va);
/* ধাপ ৩৮ত: ptrace PEEK/POKE — অন্য প্রসেসের মেমোরি (লেখায় ভাগ করা পেজ আগে নিজস্ব কপি); 0 / -1 নেই / -2 মেমোরি নেই */
int vmm_ptrace_rw(struct vmm_space *sp, uint64_t va, void *buf, size_t len, int write);
/* বুটে একবার (heap_init-এর পরে): গণনার টেবিল; `nocow` দিলে বন্ধ (fork আগের মতো পুরো কপি) */
void vmm_cow_init(int enable);
int  vmm_cow_enabled(void);
/* kmon: ভাগ থাকা ফ্রেম, fork, কপি, একাই-পাওয়া, সংখ্যা উপচে কপি */
void vmm_cow_stats(uint64_t out[5]);
/* ধাপ ৩৮প: ফাইল-পাতার ক্যাশের জন্য COW গণনা — get: 1 = আরেক ভাগীদার যোগ হলো (0 = জায়গা নেই/COW বন্ধ),
 * put: 1 = শেষ জন (ফ্রেম মুক্ত করা যায়), count: এখনকার গণনা (0 বা 1 = একজনই) */
int      vmm_share_get(uint64_t phys);
int      vmm_share_put(uint64_t phys);
unsigned vmm_share_count(uint64_t phys);
/* ধাপ ১৩: VMM_SHARED পেজ ম্যাপ (+1, শুধু fork-এ) বা আনম্যাপ (-1) হলে ডাকা হয় */
void vmm_set_shared_hook(void (*fn)(uint64_t phys, int delta));

/* পরিসংখ্যান */
uint64_t vmm_user_pages(struct vmm_space *sp);   /* ধাপ ১৯চ: ইউজার-অর্ধেকের ম্যাপ করা পেজ */
uint64_t vmm_table_pages(void);       /* কার্নেল পেজ-টেবিলে মোট কত পেজ */
int      vmm_nx_enabled(void);

#endif
