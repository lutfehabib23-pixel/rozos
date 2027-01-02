/* rozOS — Virtual Memory Manager (rozos/vmm.h দেখুন)
 *
 * পেজ-টেবিলের সব পেজ PMM থেকে আসে এবং HHDM দিয়ে অ্যাক্সেস করা হয়।
 * কার্নেলের HHDM অঞ্চলে যেখানে সম্ভব 2 MiB পেজ ব্যবহার হয় (কম টেবিল, কম TLB miss)।
 * এই huge পেজগুলো কখনো আনম্যাপ করা হয় না; 4 KiB ম্যাপিং চাইলে যে ঠিকানা আগেই
 * huge পেজে ঢাকা, সেখানে vmm_map_page ব্যর্থ হয় (0)। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/vmm.h>
#include <rozos/pmm.h>
#include <rozos/heap.h>
#include <rozos/bootinfo.h>
#include <rozos/boot.h>
#include <rozos/early_map.h>
#include <rozos/string.h>
#include <arch/x86_64/cpu.h>
#include <rozos/console.h>      /* ধাপ ১৯ঝ: fb_region */
#include <rozos/printf.h>
#include <rozos/sched.h>   /* ধাপ ৩৪ঙ-২: কোন কোরে কোন ঠিকানা-স্থান */
#include <rozos/spinlock.h>  /* ধাপ ৩৪ঙ-৬: cow_lock */
#include <rozos/fcache.h>    /* ধাপ ৪০ন: ফাইলের না-আসা পাতা */

#define MSR_EFER  0xC0000080
#define EFER_NXE  (1ULL << 11)

#define PT_ENTRIES 512
#define PTE_PAT_4K   (1ULL << 7)     /* 4 KiB এন্ট্রিতে PAT বিট */
#define PTE_PAT_HUGE (1ULL << 12)    /* 2 MiB/1 GiB এন্ট্রিতে PAT বিট */
#define HUGE_ADDR_MASK 0x000FFFFFFFE00000ULL
#define PTE_SHARED   (1ULL << 9)     /* ধাপ ১৩: সফটওয়্যার বিট — VMM_SHARED */
#define PTE_COW      (1ULL << 10)    /* ধাপ ৩৪ঙ-৬: fork-এ ভাগ হওয়া নিজস্ব ফ্রেম (গণনা cow_cnt-এ) */
#define PTE_COWW     (1ULL << 11)    /* ধাপ ৩৪ঙ-৬: আসলে লেখা যায় — লিখলে কপি */
#define PTE_NOWR     (1ULL << 52)    /* ধাপ ৪০জ: VMM_NOWR */
#define PTE_PNONE    (1ULL << 53)    /* ধাপ ৪১ছ: VMM_NONE (PROT_NONE) — ইউজারের পেজ, কিন্তু USER বিট ছাড়া; lazy ঘরেও */

/* ---------- ধাপ ৪০ন: demand paging-এর চিহ্ন (vmm.h) ----------
 * present নয় এমন PTE, CPU এর কোনো বিট দেখে না: বিট ২ = চিহ্ন, ১ = লেখা যায়, ৬৩ = NX (আসল PTE-র জায়গাতেই),
 * ৩ = ফাইলের; তখন ১২–৩১ = পাতার নম্বর, ৩২–৪৭ = fcache-এর id। */
#define LAZY_MARK    PTE_USER
#define LAZY_FILE    (1ULL << 3)
#define LAZY_IDX(e)  (((e) >> 12) & 0xFFFFF)
#define LAZY_ID(e)   ((unsigned)(((e) >> 32) & 0xFFFF))
#define LAZY_AROUND_ZERO 8                    /* এক ফল্টে সর্বোচ্চ এত শূন্য পেজ (32 KiB) */
#define LAZY_AROUND_FILE 16                   /* RAM-এ থাকা ফাইলের পাতা: ছোঁয়া পাতার 64 KiB ঘরের সব */

static int lazy_on;
static volatile uint64_t lz_pending, lz_zero_faults, lz_zero_pages, lz_file_faults;

static inline int is_lazy(uint64_t e) { return (e & (PTE_PRESENT | LAZY_MARK)) == LAZY_MARK; }

static void lazy_ref(uint64_t e, int64_t n)
{
    if (e & LAZY_FILE) fcache_lazy_add(LAZY_ID(e), n);
    else (void)atomic_fetch_add64(&lz_pending, (uint64_t)n);
}

/* ---------- ধাপ ৩৪ঙ-৬: COW-এর গণনা ----------
 * ফ্রেম-প্রতি এক বাইট: কয়টা PTE (সব প্রসেস মিলে) এই ফ্রেমে PTE_COW দিয়ে আছে। 0 = হিসাবের বাইরে (একজনেরই)।
 * ২৫৪-এর বেশি হলে আর ভাগ নয় — সেই পেজ আগের মতো কপি। cow_lock সব বদলের জন্য (পেজ-টেবিলের বদল
 * প্রসেসের mm_lock-এ)। */
static uint8_t *cow_cnt;
static uint64_t cow_frames;
static int cow_on;
static spinlock_t cow_lock = SPINLOCK_INIT;
static volatile uint64_t cow_st_shared, cow_st_forks, cow_st_copies, cow_st_reuse, cow_st_full;

/* একটা COW PTE চলে গেল (আনম্যাপ/প্রসেস শেষ/বদল): 1 = এটাই শেষ জন — ফ্রেম মুক্ত করা যায় */
static int cow_put(uint64_t phys)
{
    uint64_t fn = phys / VMM_PAGE_SIZE, fl;
    int last = 0;
    if (!cow_cnt || fn >= cow_frames) return 1;
    fl = spin_lock_irqsave(&cow_lock);
    if (cow_cnt[fn] <= 1) {
        if (cow_cnt[fn]) cow_st_shared--;
        cow_cnt[fn] = 0;
        last = 1;
    } else {
        cow_cnt[fn]--;
    }
    spin_unlock_irqrestore(&cow_lock, fl);
    return last;
}

/* fork: আরেকটা PTE এই ফ্রেমে — 1 = ভাগ হলো, 0 = আর জায়গা নেই (কপি করতে হবে) */
static int cow_get(uint64_t phys)
{
    uint64_t fn = phys / VMM_PAGE_SIZE, fl;
    int ok = 0;
    if (!cow_cnt || fn >= cow_frames) return 0;
    fl = spin_lock_irqsave(&cow_lock);
    if (cow_cnt[fn] == 0) {
        cow_cnt[fn] = 2;                          /* মা আর সন্তান */
        cow_st_shared++;
        ok = 1;
    } else if (cow_cnt[fn] < 254) {
        cow_cnt[fn]++;
        ok = 1;
    }
    spin_unlock_irqrestore(&cow_lock, fl);
    return ok;
}

/* ধাপ ৩৮প: ফাইলের পাতা ভাগ (fcache.c) একই গণনা ব্যবহার করে — ক্যাশ নিজে একজন ভাগীদার */
int vmm_share_get(uint64_t phys) { return cow_get(phys); }
int vmm_share_put(uint64_t phys) { return cow_put(phys); }
unsigned vmm_share_count(uint64_t phys)
{
    uint64_t fn = phys / VMM_PAGE_SIZE;
    return (cow_cnt && fn < cow_frames) ? cow_cnt[fn] : 0;
}

static void (*shared_hook)(uint64_t phys, int delta);

void vmm_set_shared_hook(void (*fn)(uint64_t phys, int delta))
{
    shared_hook = fn;
}

#ifndef __TINYC__
/* linker.ld */
extern char __kernel_start[], __text_start[], __rodata_start[], __data_start[], __kernel_end[];
#else
/* ধাপ ১১: TCC-বিল্ড কার্নেলে linker.ld-এর প্রতীক নেই। TCC-র লিংকার ELF header ও
 * program header প্রথম PT_LOAD-এর ভেতরে রাখে (ফাইল-অফসেট 0 = kernel_virt), তাই
 * কার্নেল নিজের program header পড়ে প্রতিটি PT_LOAD তার R/W/X অনুযায়ী ম্যাপ করে। */
static int map_kernel_section(char *start, char *end, uint32_t flags);

static int map_kernel_from_phdrs(uint64_t base)
{
    const unsigned char *eh = (const unsigned char *)(uintptr_t)base;
    uint64_t phoff;
    uint16_t phentsize, phnum, k;
    if (eh[0] != 0x7F || eh[1] != 'E' || eh[2] != 'L' || eh[3] != 'F') {
        return 0;
    }
    phoff = *(const uint64_t *)(eh + 32);
    phentsize = *(const uint16_t *)(eh + 54);
    phnum = *(const uint16_t *)(eh + 56);
    for (k = 0; k < phnum; k++) {
        const unsigned char *ph = eh + phoff + (uint64_t)phentsize * k;
        uint32_t type = *(const uint32_t *)ph, pf = *(const uint32_t *)(ph + 4);
        uint64_t va = *(const uint64_t *)(ph + 16), msz = *(const uint64_t *)(ph + 40);
        if (type != 1 || msz == 0) {                     /* শুধু PT_LOAD */
            continue;
        }
        if (!map_kernel_section((char *)(uintptr_t)va, (char *)(uintptr_t)(va + msz),
                                ((pf & 2) ? VMM_WRITE : 0) | ((pf & 1) ? VMM_EXEC : 0))) {
            return 0;
        }
    }
    return 1;
}
#endif

static struct vmm_space kernel_space;
static struct vmm_space *current_space;
static uint64_t hhdm;
static int nx_ok;
static volatile uint64_t table_pages;

static inline uint64_t *table_virt(uint64_t phys)
{
    return (uint64_t *)(uintptr_t)(phys + hhdm);
}

static inline void invlpg(uint64_t virt)
{
    __asm__ __volatile__("invlpg (%0)" : : "r"(virt) : "memory");
}

static inline unsigned idx(uint64_t virt, unsigned shift)
{
    return (unsigned)((virt >> shift) & 0x1FF);
}

/* VMM_* → পেজ-টেবিল এন্ট্রির ফ্ল্যাগ */
static uint64_t pte_flags(uint32_t flags, int huge)
{
    uint64_t f = PTE_PRESENT;
    if (flags & VMM_WRITE) f |= PTE_WRITABLE;
    if ((flags & VMM_USER) && !(flags & VMM_NONE)) f |= PTE_USER;
    if (flags & VMM_NONE)  f |= PTE_PNONE;       /* ধাপ ৪১ছ */
    if (!(flags & VMM_EXEC) && nx_ok) f |= PTE_NX;
    if (flags & VMM_NOCACHE) {
        f |= PTE_PCD | PTE_PWT;                       /* PAT index 3 = UC */
    } else if (flags & VMM_WC) {
        f |= PTE_PWT | (huge ? PTE_PAT_HUGE : PTE_PAT_4K);   /* PAT index 5 = WC (Limine-এর PAT) */
    }
    if (flags & VMM_SHARED) f |= PTE_SHARED;
    if (flags & VMM_NOWR)   f |= PTE_NOWR;       /* ধাপ ৪০জ */
    if (flags & VMM_COW) {                        /* ধাপ ৩৪ঙ-৬: সবসময় শুধু-পড়া; লেখার অনুমতি COWW-এ */
        f |= PTE_COW;
        if (flags & (VMM_WRITE | VMM_COWW)) f |= PTE_COWW;
        f &= ~PTE_WRITABLE;
    }
    return f;
}

static uint64_t alloc_table(void)
{
    uint64_t phys = pmm_alloc_zeroed_page();
    if (phys) {
        atomic_inc64(&table_pages);          /* ধাপ ৪১গ: BKL ছাড়াও */
    }
    return phys;
}

/* পরের স্তরের টেবিল; create = 1 হলে না থাকলে তৈরি। huge পেজ পেলে NULL */
static uint64_t *next_table(uint64_t *table, unsigned i, int create, int user)
{
    uint64_t e = table[i];
    if (e & PTE_PRESENT) {
        if (e & PTE_HUGE) {
            return NULL;
        }
        if (user && !(e & PTE_USER)) {
            table[i] = e | PTE_USER;                  /* ইউজার পেজের পথে USER বিট লাগে */
        }
        return table_virt(e & PTE_ADDR_MASK);
    }
    if (!create) {
        return NULL;
    }
    {
        uint64_t phys = alloc_table();
        if (!phys) {
            return NULL;
        }
        table[i] = phys | PTE_PRESENT | PTE_WRITABLE | (user ? PTE_USER : 0);
        return table_virt(phys);
    }
}

/* ধাপ ২০খ: ঠিকানা-স্থানটা কোনো AP-তে লোড থাকলে সেখানকার TLB-ও মোছা
 * ধাপ ৩৪ঙ-২: কার্নেলের কাজ এখন যেকোনো কোরে — "এই কোরে লোড" আর "অন্য কোনো কোরে লোড (CPU 0 সহ)" */
int smp_tlb_shootdown(void);
static struct vmm_space *loaded_here(void)
{
    struct vmm_space *sp;
    if (sched_this_cpu() == 0) return current_space;
    sp = sched_ap_space();
    return sp ? sp : &kernel_space;
}

struct vmm_space *vmm_cpu0_space(void) { return current_space; }

static void shootdown_if_on_ap(struct vmm_space *sp, uint64_t virt)
{
    if (virt < 0xFFFF800000000000ULL && sp != &kernel_space && sched_space_elsewhere(sp)) {
        smp_tlb_shootdown();
    }
}

static void flush_if_current(struct vmm_space *sp, uint64_t virt)
{
    if (sp == loaded_here() || virt >= 0xFFFF800000000000ULL) {
        invlpg(virt);
    }
}

static int map_page(struct vmm_space *sp, uint64_t virt, uint64_t phys, uint32_t flags, int flush)
{
    uint64_t *pml4 = table_virt(sp->pml4_phys), *pdpt, *pd, *pt;
    int user = (flags & VMM_USER) != 0;

    if ((virt | phys) & (VMM_PAGE_SIZE - 1)) {
        return 0;
    }
    if (user && virt >= VMM_USER_TOP) {
        return 0;                                     /* কার্নেল অঞ্চলে ইউজার পেজ নয় */
    }
    if (!(pdpt = next_table(pml4, idx(virt, 39), 1, user))) return 0;
    if (!(pd   = next_table(pdpt, idx(virt, 30), 1, user))) return 0;
    if (!(pt   = next_table(pd,   idx(virt, 21), 1, user))) return 0;

    {
        uint64_t old = pt[idx(virt, 12)];
        pt[idx(virt, 12)] = (phys & PTE_ADDR_MASK) | pte_flags(flags, 0);
        if (flush) {
            flush_if_current(sp, virt);
            if (old & PTE_PRESENT) shootdown_if_on_ap(sp, virt);   /* ধাপ ২০খ: বদল (mprotect ইত্যাদি) */
        }
        /* ধাপ ৩৪ঙ-৬: COW ফ্রেমের জায়গায় অন্য ফ্রেম বসলে আগেরটার গণনা কমানো (শেষ হলে মুক্ত) */
        if ((old & PTE_PRESENT) && (old & PTE_COW) && (old & PTE_ADDR_MASK) != (phys & PTE_ADDR_MASK) &&
            cow_put(old & PTE_ADDR_MASK)) {
            pmm_free_page(old & PTE_ADDR_MASK);
        }
        if (is_lazy(old)) lazy_ref(old, -1);          /* ধাপ ৪০ন */
    }
    return 1;
}

int vmm_map_page(struct vmm_space *sp, uint64_t virt, uint64_t phys, uint32_t flags)
{
    return map_page(sp, virt, phys, flags, 1);
}

int vmm_remap_page_noflush(struct vmm_space *sp, uint64_t virt, uint64_t phys, uint32_t flags)
{
    return map_page(sp, virt, phys, flags, 0);
}

void vmm_flush_range(struct vmm_space *sp, uint64_t start, uint64_t end)
{
    uint64_t va;
    if (start >= end) return;
    if (end - start > 256 * VMM_PAGE_SIZE && end <= VMM_USER_TOP) {   /* বেশি পাতা (বা মাঝে ফাঁকা): পুরো TLB */
        if (sp == loaded_here()) __asm__ __volatile__("mov %0, %%cr3" : : "r"(cpu_read_cr3()) : "memory");
    } else {
        for (va = start; va < end; va += VMM_PAGE_SIZE) flush_if_current(sp, va);
    }
    shootdown_if_on_ap(sp, start);                    /* অন্য কোর পুরো TLB মোছে, তাই একবারই যথেষ্ট */
}

static int map_huge(struct vmm_space *sp, uint64_t virt, uint64_t phys, uint32_t flags)
{
    uint64_t *pml4 = table_virt(sp->pml4_phys), *pdpt, *pd;
    uint64_t e;

    if (!(pdpt = next_table(pml4, idx(virt, 39), 1, 0))) return 0;
    if (!(pd   = next_table(pdpt, idx(virt, 30), 1, 0))) return 0;
    e = pd[idx(virt, 21)];
    if ((e & PTE_PRESENT) && !(e & PTE_HUGE)) {
        return 0;                                     /* নিচে আগেই 4 KiB টেবিল আছে */
    }
    pd[idx(virt, 21)] = (phys & HUGE_ADDR_MASK) | pte_flags(flags, 1) | PTE_HUGE;
    flush_if_current(sp, virt);
    return 1;
}

int vmm_map_range(struct vmm_space *sp, uint64_t virt, uint64_t phys, uint64_t size, uint32_t flags)
{
    uint64_t end = virt + size;
    while (virt < end) {
        if (!(flags & VMM_USER) &&
            !(virt & (VMM_HUGE_PAGE_SIZE - 1)) && !(phys & (VMM_HUGE_PAGE_SIZE - 1)) &&
            end - virt >= VMM_HUGE_PAGE_SIZE && map_huge(sp, virt, phys, flags)) {
            virt += VMM_HUGE_PAGE_SIZE;
            phys += VMM_HUGE_PAGE_SIZE;
            continue;
        }
        if (!vmm_map_page(sp, virt, phys, flags)) {
            return 0;
        }
        virt += VMM_PAGE_SIZE;
        phys += VMM_PAGE_SIZE;
    }
    return 1;
}

uint64_t vmm_unmap_page(struct vmm_space *sp, uint64_t virt)
{
    uint64_t *pml4 = table_virt(sp->pml4_phys), *pdpt, *pd, *pt, e;

    if (!(pdpt = next_table(pml4, idx(virt, 39), 0, 0))) return 0;
    if (!(pd   = next_table(pdpt, idx(virt, 30), 0, 0))) return 0;
    if (!(pt   = next_table(pd,   idx(virt, 21), 0, 0))) return 0;
    e = pt[idx(virt, 12)];
    if (!(e & PTE_PRESENT)) {
        if (is_lazy(e)) {                             /* ধাপ ৪০ন: ফ্রেম আসেইনি; TLB-তেও নেই */
            pt[idx(virt, 12)] = 0;
            lazy_ref(e, -1);
        }
        return 0;
    }
    pt[idx(virt, 12)] = 0;
    flush_if_current(sp, virt);
    shootdown_if_on_ap(sp, virt);                     /* ধাপ ২০খ: ফ্রেম মুক্তির আগে */
    if (e & PTE_SHARED) {                             /* ধাপ ১৩: ফ্রেম আমাদের নয় — মুক্ত নয় */
        if (shared_hook) shared_hook(e & PTE_ADDR_MASK, -1);
        return 0;
    }
    if ((e & PTE_COW) && !cow_put(e & PTE_ADDR_MASK)) {   /* ধাপ ৩৪ঙ-৬: অন্য কেউ এখনো ব্যবহার করছে */
        return 0;
    }
    return e & PTE_ADDR_MASK;
}

/* ধাপ ৪০দ: আগে munmap প্রতি পাতায় সব কোরে IPI পাঠিয়ে উত্তরের অপেক্ষা করত (BKL ধরে): একটা 720p ছবির ৩.৫ MB
 * ফেরাতে ~৯০০ বার। এখন এক দফা পাতার এন্ট্রি মুছে একবার IPI, আর ফ্রেম ছাড়া হয় সবাই নিশ্চিত করার পরেই। */
#define UNMAP_BATCH 128

void vmm_unmap_range(struct vmm_space *sp, uint64_t start, uint64_t end)
{
    uint64_t *pml4 = table_virt(sp->pml4_phys), gone[UNMAP_BATCH], va = start, first = start;
    int n = 0, i;
    while (va < end) {
        uint64_t *pdpt, *pd, *pt = NULL, step = 1ULL << 39;    /* টেবিলই না থাকলে তার পুরো এলাকা বাদ */
        if ((pdpt = next_table(pml4, idx(va, 39), 0, 0))) {
            step = 1ULL << 30;
            if ((pd = next_table(pdpt, idx(va, 30), 0, 0))) {
                step = 1ULL << 21;
                pt = next_table(pd, idx(va, 21), 0, 0);
            }
        }
        if (pt) {
            uint64_t e = pt[idx(va, 12)];
            if (e & PTE_PRESENT) {
                pt[idx(va, 12)] = 0;
                if (n == 0) first = va;
                gone[n++] = e;
            } else if (is_lazy(e)) {                      /* ধাপ ৪০ন */
                pt[idx(va, 12)] = 0;
                lazy_ref(e, -1);
            }
            va += VMM_PAGE_SIZE;
        } else {
            va = (va & ~(step - 1)) + step;
        }
        if (n == UNMAP_BATCH || (n && va >= end)) {
            vmm_flush_range(sp, first, va < end ? va : end);
            for (i = 0; i < n; i++) {
                uint64_t e = gone[i], phys = e & PTE_ADDR_MASK;
                if (e & PTE_SHARED) {                     /* vmm_unmap_page-এর মতোই */
                    if (shared_hook) shared_hook(phys, -1);
                } else if (!(e & PTE_COW) || cow_put(phys)) {
                    pmm_free_page(phys);
                }
            }
            n = 0;
        }
    }
    /* ধাপ ৪১ছ: পুরো খালি হওয়া page table ফেরত — আগে থেকে যেত (২ MB করে ২০ হাজার বার নেওয়া-ছাড়ায় ~৮০ MB, প্রোগ্রাম বন্ধ না
     * হওয়া পর্যন্ত)। ক্রম: PD-এর ঘর মোছা → সব কোরে TLB মোছা → তারপর টেবিল মুক্ত। lazy ঘরও (০ নয়) থাকলে রাখা */
    for (va = start & ~((1ULL << 21) - 1); va < end; ) {
        uint64_t *pdpt, *pd, *pt, e;
        unsigned k;
        if (!(pdpt = next_table(pml4, idx(va, 39), 0, 0))) { va = (va & ~((1ULL << 39) - 1)) + (1ULL << 39); continue; }
        if (!(pd = next_table(pdpt, idx(va, 30), 0, 0)))   { va = (va & ~((1ULL << 30) - 1)) + (1ULL << 30); continue; }
        e = pd[idx(va, 21)];
        if ((e & PTE_PRESENT) && !(e & PTE_HUGE)) {
            pt = table_virt(e & PTE_ADDR_MASK);
            for (k = 0; k < PT_ENTRIES && !pt[k]; k++) { }
            if (k == PT_ENTRIES) {
                pd[idx(va, 21)] = 0;
                vmm_flush_range(sp, va, va + (1ULL << 21));
                pmm_free_page(e & PTE_ADDR_MASK);
                (void)atomic_fetch_add64(&table_pages, (uint64_t)-1);
            }
        }
        va += 1ULL << 21;
    }
    /* ধাপ ৪১ট: খালি হওয়া PD (১ GB-র টেবিল) আর PDPT (৫১২ GB-র) — শুধু প্রসেসের ইউজার-অর্ধেকে (কার্নেলের অর্ধেক সব
     * প্রসেসে ভাগ করা)। mmap নতুন ঠিকানা নেয়, তাই অনেক নেওয়া-ছাড়ায় প্রতি ১ GB-তে একটা PD জমত (৫০ হাজার বার ২ MB-তে
     * ~৪০০ KB), প্রোগ্রাম বন্ধ না হওয়া পর্যন্ত। ক্রম আগের মতো: ঘর মোছা → TLB মোছা → মুক্ত */
    if (sp != &kernel_space && start < VMM_USER_TOP) {
        uint64_t uend = end < VMM_USER_TOP ? end : VMM_USER_TOP;
        for (va = start & ~((1ULL << 30) - 1); va < uend; va += 1ULL << 30) {
            uint64_t *pdpt, *pd, e;
            unsigned k;
            if (!(pdpt = next_table(pml4, idx(va, 39), 0, 0))) continue;
            e = pdpt[idx(va, 30)];
            if (!(e & PTE_PRESENT) || (e & PTE_HUGE)) continue;
            pd = table_virt(e & PTE_ADDR_MASK);
            for (k = 0; k < PT_ENTRIES && !pd[k]; k++) { }
            if (k == PT_ENTRIES) {
                uint64_t fe = va + (1ULL << 30) < VMM_USER_TOP ? va + (1ULL << 30) : VMM_USER_TOP;
                pdpt[idx(va, 30)] = 0;
                vmm_flush_range(sp, va, fe);
                pmm_free_page(e & PTE_ADDR_MASK);
                (void)atomic_fetch_add64(&table_pages, (uint64_t)-1);
            }
        }
        for (va = start & ~((1ULL << 39) - 1); va < uend; va += 1ULL << 39) {
            uint64_t *pdpt, e = pml4[idx(va, 39)];
            unsigned k;
            if (!(e & PTE_PRESENT)) continue;
            pdpt = table_virt(e & PTE_ADDR_MASK);
            for (k = 0; k < PT_ENTRIES && !pdpt[k]; k++) { }
            if (k == PT_ENTRIES) {
                uint64_t fe = va + (1ULL << 39) < VMM_USER_TOP ? va + (1ULL << 39) : VMM_USER_TOP;
                pml4[idx(va, 39)] = 0;
                vmm_flush_range(sp, va, fe);
                pmm_free_page(e & PTE_ADDR_MASK);
                (void)atomic_fetch_add64(&table_pages, (uint64_t)-1);
            }
        }
    }
}

uint64_t vmm_virt_to_phys(struct vmm_space *sp, uint64_t virt)
{
    uint64_t *pml4 = table_virt(sp->pml4_phys), *pdpt, *pd, *pt, e;

    e = pml4[idx(virt, 39)];
    if (!(e & PTE_PRESENT)) return 0;
    pdpt = table_virt(e & PTE_ADDR_MASK);

    e = pdpt[idx(virt, 30)];
    if (!(e & PTE_PRESENT)) return 0;
    if (e & PTE_HUGE) return (e & 0x000FFFFFC0000000ULL) | (virt & 0x3FFFFFFFULL);
    pd = table_virt(e & PTE_ADDR_MASK);

    e = pd[idx(virt, 21)];
    if (!(e & PTE_PRESENT)) return 0;
    if (e & PTE_HUGE) return (e & HUGE_ADDR_MASK) | (virt & 0x1FFFFFULL);
    pt = table_virt(e & PTE_ADDR_MASK);

    e = pt[idx(virt, 12)];
    if (!(e & PTE_PRESENT)) return 0;
    return (e & PTE_ADDR_MASK) | (virt & (VMM_PAGE_SIZE - 1));
}

volatile void *vmm_map_mmio(uint64_t phys, uint64_t size)
{
    uint64_t start = phys & ~(VMM_PAGE_SIZE - 1);
    uint64_t end = (phys + size + VMM_PAGE_SIZE - 1) & ~(VMM_PAGE_SIZE - 1);
    uint64_t p;

    for (p = start; p < end; p += VMM_PAGE_SIZE) {
        uint64_t v = p + hhdm;
        if (vmm_virt_to_phys(&kernel_space, v) == p) {
            continue;
        }
        if (!vmm_map_page(&kernel_space, v, p, VMM_WRITE | VMM_NOCACHE)) {
            return NULL;
        }
    }
    return (volatile void *)(uintptr_t)(phys + hhdm);
}

/* ---------- কার্নেল স্পেস তৈরি ---------- */

static int map_kernel_section(char *start, char *end, uint32_t flags)
{
    const struct bootinfo *bi = bootinfo();
    uint64_t v = (uint64_t)(uintptr_t)start & ~(VMM_PAGE_SIZE - 1);
    /* ধাপ ৪২ar: পেজ গোনা, ঠিকানার তুলনা নয় — KASLR একদম শেষ পেজে বসালে শেষ সীমা ০-তে ঘুরে যায় */
    uint64_t n = ((uint64_t)(uintptr_t)end - v + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE;
    for (; n > 0; n--, v += VMM_PAGE_SIZE) {
        if (!vmm_map_page(&kernel_space, v, v - bi->kernel_virt + bi->kernel_phys, flags)) {
            return 0;
        }
    }
    return 1;
}

/* PROTOCOL.md (base revision 4+) অনুযায়ী Limine যেসব অঞ্চল HHDM-এ রাখে, ঠিক সেগুলোই */
static int hhdm_type(uint64_t type, uint32_t *flags)
{
    switch (type) {
    case LIMINE_MEMMAP_USABLE:
    case LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE:
    case LIMINE_MEMMAP_EXECUTABLE_AND_MODULES:
    case LIMINE_MEMMAP_ACPI_RECLAIMABLE:
    case LIMINE_MEMMAP_ACPI_NVS:
    case LIMINE_MEMMAP_RESERVED_MAPPED:
        *flags = VMM_WRITE;
        return 1;
    case LIMINE_MEMMAP_FRAMEBUFFER:
        *flags = VMM_WRITE | VMM_WC;
        return 1;
    default:
        return 0;
    }
}

/* ধাপ ১৯ঝ: cmdline-এ "bootdebug" থাকলে vmm_init-এর প্রতিটা ধাপ পর্দায় (আসল হার্ডওয়্যারে
 * কোথায় আটকায় দেখতে) — পুরোনো (Limine-এর) টেবিলে থাকতেই ছাপা হয় */
static int boot_debug(void)
{
    const char *c = bootinfo()->cmdline;
    for (; *c; c++)
        if (!strncmp(c, "bootdebug", 9) && (c == bootinfo()->cmdline || c[-1] == ' ') && (c[9] == ' ' || !c[9]))
            return 1;
    return 0;
}

int vmm_init(void)
{
    const struct bootinfo *bi = bootinfo();
    uint64_t *pml4, i;
    size_t m;
    int dbg = boot_debug();

    hhdm = bi->hhdm_offset;
    nx_ok = (cpu_rdmsr(MSR_EFER) & EFER_NXE) != 0;
    table_pages = 0;

    kernel_space.pml4_phys = alloc_table();
    if (!kernel_space.pml4_phys) {
        return 0;
    }
    pml4 = table_virt(kernel_space.pml4_phys);

    /* ১. কার্নেল-অর্ধেকের সব PDPT আগেই — সব প্রসেস এগুলো ভাগ করবে */
    for (i = 256; i < PT_ENTRIES; i++) {
        uint64_t phys = alloc_table();
        if (!phys) {
            return 0;
        }
        pml4[i] = phys | PTE_PRESENT | PTE_WRITABLE;
    }

    if (dbg) kprintf("  [vmm] kernel image\n");
    /* ২. কার্নেল ইমেজ, প্রতিটি অংশ নিজের permission-এ (linker.ld-এর PHDRS অনুযায়ী) */
#ifdef __TINYC__
    if (!map_kernel_from_phdrs(bootinfo()->kernel_virt)) {
        return 0;
    }
#else
    if (!map_kernel_section(__kernel_start, __text_start, VMM_WRITE) ||        /* Limine requests */
        !map_kernel_section(__text_start, __rodata_start, VMM_EXEC) ||         /* .text */
        !map_kernel_section(__rodata_start, __data_start, 0) ||                /* .rodata, .init_array */
        !map_kernel_section(__data_start, __kernel_end, VMM_WRITE)) {          /* .data, .bss */
        return 0;
    }
#endif

    /* ৩. HHDM */
    if (dbg) kprintf("  [vmm] HHDM: %llu memory map entries (%llu did not fit)\n",
                     (unsigned long long)bi->memmap_count, (unsigned long long)bi->memmap_truncated);
    for (i = 0; i < bi->memmap_count; i++) {
        const struct boot_memmap_entry *e = &bi->memmap[i];
        uint32_t flags;
        uint64_t start, end;
        if (!hhdm_type(e->type, &flags)) {
            continue;
        }
        start = e->base & ~(VMM_PAGE_SIZE - 1);
        end = (e->base + e->length + VMM_PAGE_SIZE - 1) & ~(VMM_PAGE_SIZE - 1);
        if (!vmm_map_range(&kernel_space, start + hhdm, start, end - start, flags)) {
            return 0;
        }
    }

    /* ৪. early_map দিয়ে আগে ম্যাপ করা ডিভাইস মেমোরি (যেমন LAPIC) */
    if (dbg) kprintf("  [vmm] early MMIO: %llu ranges\n", (unsigned long long)early_map_mmio_count());
    for (m = 0; m < early_map_mmio_count(); m++) {
        uint64_t phys, size;
        early_map_mmio_range(m, &phys, &size);
        if (!vmm_map_mmio(phys, size)) {
            return 0;
        }
    }

    /* ৪খ. ধাপ ১৯ঝ: framebuffer সরাসরি Limine-এর framebuffer তথ্য থেকে — memory map-এ না
     * থাকলেও (বা entry কাটা পড়লেও) পর্দা যেন নতুন টেবিলে ম্যাপ থাকে। আগেই ম্যাপ থাকা পেজ বাদ।
     * আসল হার্ডওয়্যারে (RTX কার্ড, framebuffer 4 GB-এর ওপরে) এটা না থাকায় CR3 বদলের পরই
     * প্রথম লেখায় page fault → বার্তাও লেখা যায় না → পর্দা স্থির। */
    {
        uint64_t fv, fsz, p, start, end, added = 0;
        if (fb_region(&fv, &fsz) && fv >= hhdm) {
            start = (fv - hhdm) & ~(VMM_PAGE_SIZE - 1);
            end = (fv - hhdm + fsz + VMM_PAGE_SIZE - 1) & ~(VMM_PAGE_SIZE - 1);
            for (p = start; p < end; p += VMM_PAGE_SIZE) {
                if (vmm_virt_to_phys(&kernel_space, p + hhdm)) continue;
                if (!vmm_map_page(&kernel_space, p + hhdm, p, VMM_WRITE | VMM_WC)) {
                    return 0;
                }
                added++;
            }
            if (dbg) kprintf("  [vmm] framebuffer at phys 0x%llx, %llu KiB (%llu pages added)\n",
                             (unsigned long long)start, (unsigned long long)(fsz / 1024), (unsigned long long)added);
        }
    }

    /* ৫. নতুন টেবিলে চলে যাওয়া */
    if (dbg) kprintf("  [vmm] switching to the new page tables (CR3)\n");
    vmm_switch(&kernel_space);
    if (dbg) kprintf("  [vmm] running on the new tables\n");

    /* এখন থেকে early_map-ও নতুন টেবিলে কাজ করবে, টেবিল নেবে PMM থেকে */
    early_map_set_table_allocator(pmm_alloc_zeroed_page);
    return 1;
}

struct vmm_space *vmm_kernel_space(void)  { return &kernel_space; }
struct vmm_space *vmm_current_space(void) { return loaded_here(); }   /* ধাপ ৩৪ঙ-২: এই কোরের */
uint64_t vmm_table_pages(void)            { return table_pages; }
int vmm_nx_enabled(void)                  { return nx_ok; }

void vmm_switch(struct vmm_space *sp)
{
    if (sched_this_cpu() != 0) {                 /* ধাপ ৩৪ঙ-২: AP-তে (execve/exit) — CPU 0-র হিসাব নয়, এই কোরের */
        sched_set_ap_space(sp == &kernel_space ? NULL : sp);
        __asm__ __volatile__("mov %0, %%cr3" : : "r"(sp->pml4_phys) : "memory");
        return;
    }
    current_space = sp;
    __asm__ __volatile__("mov %0, %%cr3" : : "r"(sp->pml4_phys) : "memory");
}

/* ---------- ইউজার স্পেস (ধাপ ৬-এ ব্যবহৃত হবে) ---------- */

static uint32_t flags_of_pte(uint64_t e)
{
    uint32_t f = VMM_USER;
    if (e & PTE_WRITABLE) f |= VMM_WRITE;
    if (!(e & PTE_NX))    f |= VMM_EXEC;
    if ((e & PTE_PCD) && (e & PTE_PWT)) f |= VMM_NOCACHE;
    else if ((e & PTE_PWT) && (e & PTE_PAT_4K)) f |= VMM_WC;
    if (e & PTE_COWW)     f |= VMM_COWW;
    if (e & PTE_NOWR)     f |= VMM_NOWR;                /* ধাপ ৪০জ */
    if (e & PTE_PNONE)    f |= VMM_NONE;                /* ধাপ ৪১ছ */
    return f;
}

/* ধাপ ৪১গ: ইউজার-অর্ধেকের প্রতিটা ভাগ করা (PTE_SHARED) পাতা। এগুলোর হিসাব (shared_hook, mm/shm.c) BKL-এ, তাই fork আর
 * প্রসেস শেষে আগে আলাদা করে, BKL ধরে; বাকি পাতা (বেশিরভাগ) BKL ছাড়া। dst থাকলে সেখানে ম্যাপ, না থাকলে sp থেকে সরানো। */
static int walk_shared(struct vmm_space *sp, struct vmm_space *dst)
{
    uint64_t *pml4 = table_virt(sp->pml4_phys);
    unsigned a, b, c, d;
    for (a = 0; a < 256; a++) {
        uint64_t *pdpt;
        if (!(pml4[a] & PTE_PRESENT)) continue;
        pdpt = table_virt(pml4[a] & PTE_ADDR_MASK);
        for (b = 0; b < PT_ENTRIES; b++) {
            uint64_t *pd;
            if (!(pdpt[b] & PTE_PRESENT) || (pdpt[b] & PTE_HUGE)) continue;
            pd = table_virt(pdpt[b] & PTE_ADDR_MASK);
            for (c = 0; c < PT_ENTRIES; c++) {
                uint64_t *pt;
                if (!(pd[c] & PTE_PRESENT) || (pd[c] & PTE_HUGE)) continue;
                pt = table_virt(pd[c] & PTE_ADDR_MASK);
                for (d = 0; d < PT_ENTRIES; d++) {
                    uint64_t e = pt[d], virt;
                    if (!(e & PTE_PRESENT) || !(e & PTE_SHARED)) continue;
                    if (!dst) {
                        pt[d] = 0;
                        if (shared_hook) shared_hook(e & PTE_ADDR_MASK, -1);
                        continue;
                    }
                    if (!(e & (PTE_USER | PTE_PNONE))) continue;   /* ৪১ছ: PROT_NONE-ও */
                    /* ধাপ ১৩: একই ফ্রেম, একই ফ্ল্যাগ (WC সহ) */
                    virt = ((uint64_t)a << 39) | ((uint64_t)b << 30) | ((uint64_t)c << 21) | ((uint64_t)d << 12);
                    if (!vmm_map_page(dst, virt, e & PTE_ADDR_MASK, flags_of_pte(e) | VMM_SHARED)) return 0;
                    if (shared_hook) shared_hook(e & PTE_ADDR_MASK, +1);
                }
            }
        }
    }
    return 1;
}

int vmm_clone_shared(struct vmm_space *dst, struct vmm_space *src) { return walk_shared(src, dst); }

struct vmm_space *vmm_create_space(void)
{
    struct vmm_space *sp = (struct vmm_space *)kmalloc(sizeof(*sp));
    uint64_t *dst, *src;

    if (!sp) {
        return NULL;
    }
    sp->pml4_phys = alloc_table();
    if (!sp->pml4_phys) {
        kfree(sp);
        return NULL;
    }
    dst = table_virt(sp->pml4_phys);
    src = table_virt(kernel_space.pml4_phys);
    memcpy(&dst[256], &src[256], 256 * sizeof(uint64_t));
    return sp;
}

static void free_level(uint64_t phys, int level, int free_frames)
{
    uint64_t *t = table_virt(phys);
    unsigned i;
    for (i = 0; i < PT_ENTRIES; i++) {
        uint64_t e = t[i];
        if (!(e & PTE_PRESENT)) {
            if (level == 1 && is_lazy(e)) lazy_ref(e, -1);         /* ধাপ ৪০ন */
            continue;
        }
        if (level > 1 && !(e & PTE_HUGE)) {
            free_level(e & PTE_ADDR_MASK, level - 1, free_frames);
        } else if (level == 1 && (e & PTE_SHARED)) {
            if (shared_hook) shared_hook(e & PTE_ADDR_MASK, -1);   /* ধাপ ১৩ */
        } else if (level == 1 && (e & PTE_COW)) {
            if (cow_put(e & PTE_ADDR_MASK) && free_frames) pmm_free_page(e & PTE_ADDR_MASK);   /* ৩৪ঙ-৬ */
        } else if (level == 1 && free_frames) {
            pmm_free_page(e & PTE_ADDR_MASK);
        }
    }
    pmm_free_page(phys);
    (void)atomic_fetch_add64(&table_pages, (uint64_t)-1);
}

/* আর কোনো কোরে লোড নেই — টেবিল আর ফ্রেম ফেরত */
static void free_space(struct vmm_space *sp, int free_frames)
{
    uint64_t *pml4 = table_virt(sp->pml4_phys);
    unsigned i;
    for (i = 0; i < 256; i++) {                     /* শুধু ইউজার-অর্ধেক */
        if (pml4[i] & PTE_PRESENT) {
            free_level(pml4[i] & PTE_ADDR_MASK, 3, free_frames);
        }
    }
    pmm_free_page(sp->pml4_phys);
    (void)atomic_fetch_add64(&table_pages, (uint64_t)-1);
    kfree(sp);
}

/* সব কোর থেকে ছাড়ানো; 0 = মোছার কিছু নেই */
static int unload_space(struct vmm_space *sp)
{
    if (!sp || sp == &kernel_space) {
        return 0;
    }
    if (loaded_here() == sp) {                        /* ধাপ ৩৪ঙ-২: এই কোরে (যেকোনো কোর) */
        vmm_switch(&kernel_space);
    }
    sched_release_space(sp);                          /* ধাপ ২০খ/৩৪ঙ-২: অন্য কোরে লোড থাকলে ছাড়ানো, অপেক্ষা */
    return 1;
}

void vmm_destroy_space(struct vmm_space *sp, int free_frames)
{
    if (unload_space(sp)) free_space(sp, free_frames);
}

void vmm_destroy_space_long(struct vmm_space *sp)
{
    int depth;
    if (!unload_space(sp)) return;
    (void)walk_shared(sp, NULL);
    depth = sched_bkl_release();
    free_space(sp, 1);
    sched_bkl_restore(depth);
}

/* ---------- ধাপ ৬: প্রসেসের জন্য সহায়ক ---------- */

/* 4 KiB পেজ ম্যাপ থাকলে 1; *phys ও *flags (VMM_WRITE/VMM_USER/VMM_EXEC) ভরে */
int vmm_query(struct vmm_space *sp, uint64_t virt, uint64_t *phys, uint32_t *flags)
{
    uint64_t *pml4 = table_virt(sp->pml4_phys), *pdpt, *pd, *pt, e;
    uint32_t f = 0;

    if (!(pdpt = next_table(pml4, idx(virt, 39), 0, 0))) return 0;
    if (!(pd   = next_table(pdpt, idx(virt, 30), 0, 0))) return 0;
    if (!(pt   = next_table(pd,   idx(virt, 21), 0, 0))) return 0;
    e = pt[idx(virt, 12)];
    if (!(e & PTE_PRESENT)) {
        return 0;
    }
    if (e & PTE_WRITABLE) f |= VMM_WRITE;
    if (e & PTE_USER)     f |= VMM_USER;
    if (e & PTE_PNONE)    f |= VMM_USER | VMM_NONE;     /* ধাপ ৪১ছ: ইউজারের পেজ, শুধু ছোঁয়া নিষেধ */
    if (!(e & PTE_NX))    f |= VMM_EXEC;
    if (e & PTE_SHARED)   f |= VMM_SHARED;              /* ধাপ ১৩ */
    if (e & PTE_NOWR)     f |= VMM_NOWR;                /* ধাপ ৪০জ */
    if (e & PTE_COW)      f |= VMM_COW;                 /* ধাপ ৩৪ঙ-৬ (VMM_WRITE নয় — PTE শুধু-পড়া) */
    if (e & PTE_COWW)     f |= VMM_COWW;
    if ((e & PTE_PCD) && (e & PTE_PWT)) f |= VMM_NOCACHE;
    else if ((e & PTE_PWT) && (e & PTE_PAT_4K)) f |= VMM_WC;
    if (phys)  *phys = e & PTE_ADDR_MASK;
    if (flags) *flags = f;
    return 1;
}

/* ---------- ধাপ ৪০ন: demand paging ---------- */

void vmm_lazy_init(int enable) { lazy_on = enable; }
int  vmm_lazy_enabled(void)    { return lazy_on; }
uint64_t vmm_lazy_zero_pending(void) { return lz_pending; }

void vmm_lazy_stats(uint64_t out[4])
{
    out[0] = lz_pending;
    out[1] = lz_zero_faults;
    out[2] = lz_zero_pages;
    out[3] = lz_file_faults;
}

/* va-র 4 KiB টেবিল; create = 0 হলে না থাকলে NULL */
static uint64_t *user_pt(struct vmm_space *sp, uint64_t va, int create)
{
    uint64_t *t = table_virt(sp->pml4_phys);
    if (!(t = next_table(t, idx(va, 39), create, create))) return NULL;
    if (!(t = next_table(t, idx(va, 30), create, create))) return NULL;
    return next_table(t, idx(va, 21), create, create);
}

static uint64_t lazy_perm(uint32_t flags)
{
    return ((flags & VMM_WRITE) ? PTE_WRITABLE : 0) | ((flags & VMM_EXEC) || !nx_ok ? 0 : PTE_NX) |
           ((flags & VMM_NONE) ? PTE_PNONE : 0);     /* ধাপ ৪১ছ: না-আসা PROT_NONE পাতা — আনা হবে না */
}

int vmm_lazy_set(struct vmm_space *sp, uint64_t va, uint64_t n, uint32_t flags, unsigned id, uint64_t idx0)
{
    uint64_t e = LAZY_MARK | lazy_perm(flags), i, *pt = NULL;
    if (va + n * VMM_PAGE_SIZE < va || va + n * VMM_PAGE_SIZE > VMM_USER_TOP) return 0;
    if (id) e |= LAZY_FILE | ((uint64_t)id << 32);
    lazy_ref(e, (int64_t)n);                          /* সবগুলো একবারে; না বসলে নিচে ফেরত */
    for (i = 0; i < n; i++, va += VMM_PAGE_SIZE) {
        if (!pt || idx(va, 12) == 0) pt = user_pt(sp, va, 1);
        if (!pt || pt[idx(va, 12)]) {                 /* মেমোরি নেই, বা জায়গা খালি নয় (হওয়ার কথা নয়) */
            lazy_ref(e, -(int64_t)(n - i));
            return 0;
        }
        pt[idx(va, 12)] = id ? e | ((idx0 + i) << 12) : e;
    }
    return 1;
}

int vmm_lazy_query(struct vmm_space *sp, uint64_t va, uint32_t *flags)
{
    uint64_t *pt = user_pt(sp, va, 0), e;
    if (!pt || !is_lazy(e = pt[idx(va, 12)])) return 0;
    if (flags) *flags = VMM_USER | ((e & PTE_WRITABLE) ? VMM_WRITE : 0) | ((e & PTE_NX) ? 0 : VMM_EXEC) |
                        ((e & PTE_PNONE) ? VMM_NONE : 0);
    return 1;
}

int vmm_lazy_protect(struct vmm_space *sp, uint64_t va, uint32_t flags)
{
    uint64_t *pt = user_pt(sp, va, 0), e;
    if (!pt || !is_lazy(e = pt[idx(va, 12)])) return 0;
    pt[idx(va, 12)] = (e & ~(PTE_WRITABLE | PTE_NX | PTE_PNONE)) | lazy_perm(flags);
    return 1;
}

/* fork: চিহ্নটাই সন্তানে যায় (দুজন আলাদা আলাদা করে আনবে) */
static int lazy_copy(struct vmm_space *dst, uint64_t virt, uint64_t e)
{
    uint64_t *pt = user_pt(dst, virt, 1);
    if (!pt) return 0;
    lazy_ref(e, 1);
    pt[idx(virt, 12)] = e;
    return 1;
}

int vmm_lazy_fault(struct vmm_space *sp, uint64_t va, int write, int exec, unsigned *id, uint64_t *pidx)
{
    uint64_t *pt, e;
    unsigned i, k;
    uint32_t fl = VMM_USER;

    if (!sp || va >= VMM_USER_TOP || !(pt = user_pt(sp, va, 0))) return 0;
    i = idx(va, 12);
    e = pt[i];
    if (e & PTE_PRESENT) return (e & PTE_PNONE) ? 0 : 1;   /* আরেক থ্রেড এর মধ্যেই এনেছে (৪১ছ: PROT_NONE-এ নয়) */
    if (!is_lazy(e) || (e & PTE_PNONE) || (write && !(e & PTE_WRITABLE)) || (exec && (e & PTE_NX))) return 0;
    if (e & PTE_WRITABLE) fl |= VMM_WRITE;
    if (!(e & PTE_NX))    fl |= VMM_EXEC;

    if (!(e & LAZY_FILE)) {
        /* শূন্য: এটা আর এর পরের কয়েকটা (একই অনুমতির) — পরপর লেখায় প্রতি পাতায় ফল্ট নয় */
        for (k = 0; k < LAZY_AROUND_ZERO && i + k < PT_ENTRIES && pt[i + k] == e; k++) {
            uint64_t phys = pmm_alloc_zeroed_page();
            if (!phys) break;
            pt[i + k] = phys | pte_flags(fl, 0);
        }
        if (!k) return -1;
        lazy_ref(e, -(int64_t)k);
        atomic_inc64(&lz_zero_faults);
        (void)atomic_fetch_add64(&lz_zero_pages, k);
        return 1;
    }

    if (!fcache_page(LAZY_ID(e), LAZY_IDX(e))) {
        lazy_ref(e, 1);                               /* পড়ার সময়টুকু এন্ট্রি ধরে রাখা (fcache_fill ছাড়ে) */
        *id = LAZY_ID(e);
        *pidx = LAZY_IDX(e);
        return 2;
    }
    atomic_inc64(&lz_file_faults);
    for (k = i & ~(LAZY_AROUND_FILE - 1u); k < (i & ~(LAZY_AROUND_FILE - 1u)) + LAZY_AROUND_FILE; k++) {
        uint64_t o = pt[k], phys;
        uint32_t f = VMM_USER | VMM_COW;
        if (!is_lazy(o) || !(o & LAZY_FILE) || LAZY_ID(o) != LAZY_ID(e) || !(phys = fcache_page(LAZY_ID(o), LAZY_IDX(o)))) continue;
        if (o & PTE_WRITABLE) f |= VMM_WRITE;         /* COW-এর সাথে: PTE শুধু-পড়া, লিখলে কপি */
        if (!(o & PTE_NX))    f |= VMM_EXEC;
        if (cow_get(phys)) {
            pt[k] = phys | pte_flags(f, 0);
        } else {                                      /* গণনা ভরা — শুধু ছোঁয়া পাতাটার নিজস্ব কপি */
            uint64_t np;
            if (k != i) continue;
            np = pmm_alloc_page();
            if (!np) return -1;
            memcpy(table_virt(np), table_virt(phys), VMM_PAGE_SIZE);
            pt[k] = np | pte_flags(f & ~VMM_COW, 0);
        }
        lazy_ref(o, -1);
    }
    return 1;
}

/* fork: src-এর ইউজার-অর্ধেকের প্রতিটি পেজ নতুন ফ্রেমে কপি করে dst-এ একই ঠিকানায়,
 * একই permission-এ ম্যাপ করে। ব্যর্থ হলে 0 (যা কপি হয়েছে তা dst-এই থাকে —
 * ডাকা ফাংশন vmm_destroy_space(dst, 1) দিয়ে ফেরত দেয়)। */
int vmm_clone_user(struct vmm_space *dst, struct vmm_space *src)
{
    uint64_t *pml4 = table_virt(src->pml4_phys);
    unsigned a, b, c, d;

    for (a = 0; a < 256; a++) {
        uint64_t *pdpt;
        if (!(pml4[a] & PTE_PRESENT)) continue;
        pdpt = table_virt(pml4[a] & PTE_ADDR_MASK);
        for (b = 0; b < PT_ENTRIES; b++) {
            uint64_t *pd;
            if (!(pdpt[b] & PTE_PRESENT) || (pdpt[b] & PTE_HUGE)) continue;
            pd = table_virt(pdpt[b] & PTE_ADDR_MASK);
            for (c = 0; c < PT_ENTRIES; c++) {
                uint64_t *pt;
                if (!(pd[c] & PTE_PRESENT) || (pd[c] & PTE_HUGE)) continue;
                pt = table_virt(pd[c] & PTE_ADDR_MASK);
                for (d = 0; d < PT_ENTRIES; d++) {
                    uint64_t e = pt[d], virt, np;
                    uint32_t f = VMM_USER;
                    virt = ((uint64_t)a << 39) | ((uint64_t)b << 30) | ((uint64_t)c << 21) | ((uint64_t)d << 12);
                    if (is_lazy(e) && !lazy_copy(dst, virt, e)) return 0;       /* ধাপ ৪০ন */
                    if (!(e & PTE_PRESENT) || !(e & (PTE_USER | PTE_PNONE))) continue;   /* ৪১ছ: PROT_NONE-ও */
                    if (e & PTE_SHARED) continue;            /* ধাপ ৪১গ: vmm_clone_shared-এ হয়ে গেছে */
                    if (e & PTE_PNONE) f |= VMM_NONE;
                    np = pmm_alloc_page();
                    if (!np) {
                        return 0;
                    }
                    memcpy(table_virt(np), table_virt(e & PTE_ADDR_MASK), VMM_PAGE_SIZE);
                    /* ধাপ ৩৮প: COW-এর লেখা-যোগ্য পেজ (PTE শুধু-পড়া, COWW) কপিতেও লেখা-যোগ্য — আগে বাদ পড়ত */
                    if (e & (PTE_WRITABLE | PTE_COWW)) f |= VMM_WRITE;
                    if (!(e & PTE_NX))    f |= VMM_EXEC;
                    if (!vmm_map_page(dst, virt, np, f)) {
                        pmm_free_page(np);
                        return 0;
                    }
                }
            }
        }
    }
    return 1;
}

/* ---------- ধাপ ৩৪ঙ-৬: COW fork ---------- */

void vmm_cow_init(int enable)
{
    uint64_t n = pmm_total_pages(), pages, phys;
    if (!enable || n == 0) {
        kprintf("[vmm] copy-on-write fork off%s\n", enable ? "" : " (nocow)");
        return;
    }
    pages = (n + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE;
    phys = pmm_alloc_contiguous(pages, ~0ULL);
    if (!phys) {
        kprintf("[WARN] vmm: no memory for the copy-on-write table - fork copies everything\n");
        return;
    }
    cow_cnt = (uint8_t *)table_virt(phys);
    memset(cow_cnt, 0, pages * VMM_PAGE_SIZE);
    cow_frames = n;
    cow_on = 1;
}

static void flush_space(struct vmm_space *sp);

uint64_t vmm_move_shared(struct vmm_space *sp, uint64_t from, uint64_t size, uint64_t to, int wc)
{
    uint64_t *pml4 = table_virt(sp->pml4_phys), n = 0;
    unsigned a, b, c, d;
    for (a = 0; a < 256; a++) {
        uint64_t *pdpt;
        if (!(pml4[a] & PTE_PRESENT)) continue;
        pdpt = table_virt(pml4[a] & PTE_ADDR_MASK);
        for (b = 0; b < PT_ENTRIES; b++) {
            uint64_t *pd;
            if (!(pdpt[b] & PTE_PRESENT) || (pdpt[b] & PTE_HUGE)) continue;
            pd = table_virt(pdpt[b] & PTE_ADDR_MASK);
            for (c = 0; c < PT_ENTRIES; c++) {
                uint64_t *pt;
                if (!(pd[c] & PTE_PRESENT) || (pd[c] & PTE_HUGE)) continue;
                pt = table_virt(pd[c] & PTE_ADDR_MASK);
                for (d = 0; d < PT_ENTRIES; d++) {
                    uint64_t e = pt[d], ph = e & PTE_ADDR_MASK;
                    if (!(e & PTE_PRESENT) || !(e & PTE_SHARED) || ph < from || ph - from >= size) continue;
                    e &= ~(PTE_ADDR_MASK | PTE_PCD | PTE_PWT | PTE_PAT_4K);
                    if (wc) e |= PTE_PWT | PTE_PAT_4K;
                    pt[d] = e | (to + (ph - from));
                    n++;
                }
            }
        }
    }
    if (n) flush_space(sp);
    return n;
}

int vmm_cow_enabled(void) { return cow_on; }

void vmm_cow_stats(uint64_t out[5])
{
    out[0] = cow_st_shared;
    out[1] = cow_st_forks;
    out[2] = cow_st_copies;
    out[3] = cow_st_reuse;
    out[4] = cow_st_full;
}

/* মা-র পেজ-টেবিল বদলের পরে পুরোনো (লেখা-যোগ্য) TLB মোছা: এই কোরে পুরো, অন্য কোরে লোড থাকলে shootdown */
static void flush_space(struct vmm_space *sp)
{
    if (sp == loaded_here()) {
        __asm__ __volatile__("mov %0, %%cr3" : : "r"(cpu_read_cr3()) : "memory");
    }
    if (sched_space_elsewhere(sp)) smp_tlb_shootdown();
}

int vmm_clone_user_cow(struct vmm_space *dst, struct vmm_space *src)
{
    uint64_t *pml4 = table_virt(src->pml4_phys);
    unsigned a, b, c, d;
    int changed = 0, ok = 1;

    if (!cow_on) return vmm_clone_user(dst, src);
    for (a = 0; a < 256 && ok; a++) {
        uint64_t *pdpt;
        if (!(pml4[a] & PTE_PRESENT)) continue;
        pdpt = table_virt(pml4[a] & PTE_ADDR_MASK);
        for (b = 0; b < PT_ENTRIES && ok; b++) {
            uint64_t *pd;
            if (!(pdpt[b] & PTE_PRESENT) || (pdpt[b] & PTE_HUGE)) continue;
            pd = table_virt(pdpt[b] & PTE_ADDR_MASK);
            for (c = 0; c < PT_ENTRIES && ok; c++) {
                uint64_t *pt;
                if (!(pd[c] & PTE_PRESENT) || (pd[c] & PTE_HUGE)) continue;
                pt = table_virt(pd[c] & PTE_ADDR_MASK);
                for (d = 0; d < PT_ENTRIES; d++) {
                    uint64_t e = pt[d], virt, phys, ne;
                    virt = ((uint64_t)a << 39) | ((uint64_t)b << 30) | ((uint64_t)c << 21) | ((uint64_t)d << 12);
                    if (is_lazy(e) && !lazy_copy(dst, virt, e)) { ok = 0; break; }       /* ধাপ ৪০ন */
                    if (!(e & PTE_PRESENT) || !(e & (PTE_USER | PTE_PNONE))) continue;   /* ৪১ছ: PROT_NONE-ও */
                    phys = e & PTE_ADDR_MASK;
                    if (e & PTE_SHARED) continue;            /* ধাপ ৪১গ: vmm_clone_shared-এ হয়ে গেছে */
                    if (!cow_get(phys)) {
                        /* গণনা ভরা — এই পেজটা আগের মতো কপি */
                        uint64_t np = pmm_alloc_page();
                        uint32_t f = flags_of_pte(e) & ~VMM_COWW;
                        if (!np) { ok = 0; break; }
                        memcpy(table_virt(np), table_virt(phys), VMM_PAGE_SIZE);
                        if (e & PTE_COWW) f |= VMM_WRITE;
                        if (!vmm_map_page(dst, virt, np, f)) { pmm_free_page(np); ok = 0; break; }
                        atomic_inc64(&cow_st_full);
                        continue;
                    }
                    /* মা: শুধু-পড়া + COW (লেখা যেত হলে COWW) — TLB পরে একবারে */
                    ne = (e & ~PTE_WRITABLE) | PTE_COW | ((e & (PTE_WRITABLE | PTE_COWW)) ? PTE_COWW : 0);
                    if (ne != e) {
                        pt[d] = ne;
                        changed = 1;
                    }
                    if (!vmm_map_page(dst, virt, phys, flags_of_pte(ne) | VMM_COW)) {
                        cow_put(phys);                   /* সন্তানের ভাগটা ফেরত (মা-র থাকে) */
                        ok = 0;
                        break;
                    }
                }
            }
        }
    }
    if (changed) flush_space(src);
    if (ok) atomic_inc64(&cow_st_forks);
    return ok;
}

int vmm_cow_break(struct vmm_space *sp, uint64_t va)
{
    uint64_t *pml4, *pdpt, *pd, *pt, e, phys, np, fn, fl;
    unsigned i;
    int last;

    if (!sp || va >= VMM_USER_TOP) return 0;
    va &= ~(VMM_PAGE_SIZE - 1);
    pml4 = table_virt(sp->pml4_phys);
    if (!(pdpt = next_table(pml4, idx(va, 39), 0, 0))) return 0;
    if (!(pd   = next_table(pdpt, idx(va, 30), 0, 0))) return 0;
    if (!(pt   = next_table(pd,   idx(va, 21), 0, 0))) return 0;
    i = idx(va, 12);
    e = pt[i];
    if (!(e & PTE_PRESENT)) return 0;
    if (e & PTE_WRITABLE) {                       /* আরেক থ্রেড/পথ এর মধ্যেই ঠিক করেছে (পুরোনো TLB) */
        invlpg(va);
        return 1;
    }
    if (!(e & PTE_COW) || !(e & PTE_COWW)) return 0;
    phys = e & PTE_ADDR_MASK;
    fn = phys / VMM_PAGE_SIZE;
    fl = spin_lock_irqsave(&cow_lock);
    if (!cow_cnt || fn >= cow_frames || cow_cnt[fn] <= 1) {
        /* একাই আছি — কপি নয়, সেটাই লেখা-যোগ্য (TLB-তে শুধু-পড়া থাকলে ফল্ট নিজেই মোছে) */
        if (cow_cnt && fn < cow_frames && cow_cnt[fn]) {
            cow_cnt[fn] = 0;
            cow_st_shared--;
        }
        spin_unlock_irqrestore(&cow_lock, fl);
        pt[i] = (e | PTE_WRITABLE) & ~(PTE_COW | PTE_COWW);
        invlpg(va);
        cow_st_reuse++;
        return 1;
    }
    spin_unlock_irqrestore(&cow_lock, fl);
    /* ভাগ আছে: আগে কপি (গণনা তখনো আমাদের ধরে — কেউ জায়গাতেই লিখবে না), তারপর গণনা কমানো */
    np = pmm_alloc_page();
    if (!np) return -1;
    memcpy(table_virt(np), table_virt(phys), VMM_PAGE_SIZE);
    last = cow_put(phys);                          /* কপির মধ্যে বাকিরা চলে গেলে আমরাই শেষ */
    pt[i] = np | ((e | PTE_WRITABLE) & ~(PTE_ADDR_MASK | PTE_COW | PTE_COWW));
    invlpg(va);
    shootdown_if_on_ap(sp, va);                   /* অন্য কোরে এই প্রসেসের থ্রেড পুরোনো ফ্রেম দেখছে না */
    if (last) pmm_free_page(phys);
    cow_st_copies++;
    return 1;
}

/* ধাপ ৩৮ত: ptrace-এর PEEK/POKE — অন্য প্রসেসের (থামানো) মেমোরি পড়া/লেখা, HHDM দিয়ে, পেজ পেরিয়েও।
 * লেখায় শুধু-পড়া পেজেও লেখা যায় (debugger breakpoint বসায় কোডে)। fork-এ ভাগ হওয়া (COW) ফ্রেমে
 * সরাসরি লিখলে অন্য প্রসেসও বদলাত — তাই আগে এই প্রসেসের নিজস্ব কপি (ফ্ল্যাগ একই থাকে: কোড শুধু-পড়াই)।
 * ফেরত 0, -1 = ম্যাপ নেই / ইউজার পেজ নয়, -2 = মেমোরি নেই। ডাকা জায়গা প্রসেসের mm_lock ধরে। */
static int ptrace_private(struct vmm_space *sp, uint64_t va, uint64_t **pte)
{
    uint64_t *pml4, *pdpt, *pd, *pt, e, phys, np, fn, fl;
    unsigned i;
    int shared;
    pml4 = table_virt(sp->pml4_phys);
    if (!(pdpt = next_table(pml4, idx(va, 39), 0, 0))) return -1;
    if (!(pd   = next_table(pdpt, idx(va, 30), 0, 0))) return -1;
    if (!(pt   = next_table(pd,   idx(va, 21), 0, 0))) return -1;
    i = idx(va, 12);
    e = pt[i];
    if (!(e & PTE_PRESENT) || !(e & PTE_USER)) return -1;
    *pte = &pt[i];
    if (!(e & PTE_COW)) return 0;                  /* নিজস্ব (বা ইচ্ছা করে ভাগ করা shm) — সরাসরি */
    if (e & PTE_COWW) {                            /* লেখা-যোগ্য COW: সাধারণ পথ */
        return vmm_cow_break(sp, va) < 0 ? -2 : 0;
    }
    phys = e & PTE_ADDR_MASK;
    fn = phys / VMM_PAGE_SIZE;
    fl = spin_lock_irqsave(&cow_lock);
    shared = cow_cnt && fn < cow_frames && cow_cnt[fn] > 1;
    spin_unlock_irqrestore(&cow_lock, fl);
    if (!shared) {                                 /* একাই — শুধু চিহ্ন সরানো */
        cow_put(phys);
        pt[i] = e & ~(PTE_COW | PTE_COWW);
        return 0;
    }
    np = pmm_alloc_page();
    if (!np) return -2;
    memcpy(table_virt(np), table_virt(phys), VMM_PAGE_SIZE);
    if (cow_put(phys)) pmm_free_page(phys);
    pt[i] = np | (e & ~(PTE_ADDR_MASK | PTE_COW | PTE_COWW));   /* শুধু-পড়া থাকে */
    invlpg(va & ~(VMM_PAGE_SIZE - 1));
    shootdown_if_on_ap(sp, va & ~(VMM_PAGE_SIZE - 1));
    cow_st_copies++;
    return 0;
}

int vmm_ptrace_rw(struct vmm_space *sp, uint64_t va, void *buf, size_t len, int write)
{
    uint8_t *b = (uint8_t *)buf;
    if (!sp || va >= VMM_USER_TOP || len > VMM_USER_TOP - va) return -1;
    while (len) {
        uint64_t off = va & (VMM_PAGE_SIZE - 1), n = VMM_PAGE_SIZE - off, phys;
        uint32_t fl;
        if (n > len) n = len;
        if (write) {
            uint64_t *pte;
            int r = ptrace_private(sp, va & ~(VMM_PAGE_SIZE - 1), &pte);
            if (r < 0) return r;
            memcpy((uint8_t *)table_virt(*pte & PTE_ADDR_MASK) + off, b, n);
        } else {
            if (!vmm_query(sp, va, &phys, &fl) || !(fl & VMM_USER)) return -1;
            memcpy(b, (const uint8_t *)table_virt(phys & ~(uint64_t)(VMM_PAGE_SIZE - 1)) + off, n);
        }
        va += n;
        b += n;
        len -= n;
    }
    return 0;
}

/* ধাপ ১৯চ: প্রসেসের ইউজার-অর্ধেকে কয়টা পেজ ম্যাপ করা (Settings-এর প্রসেস তালিকার "memory") */
uint64_t vmm_user_pages(struct vmm_space *sp)
{
    uint64_t *pml4, n = 0;
    unsigned a, b, c, d;
    if (!sp) return 0;
    pml4 = table_virt(sp->pml4_phys);
    for (a = 0; a < 256; a++) {
        uint64_t *pdpt;
        if (!(pml4[a] & PTE_PRESENT)) continue;
        pdpt = table_virt(pml4[a] & PTE_ADDR_MASK);
        for (b = 0; b < 512; b++) {
            uint64_t *pd;
            if (!(pdpt[b] & PTE_PRESENT)) continue;
            if (pdpt[b] & PTE_HUGE) { n += 512 * 512; continue; }
            pd = table_virt(pdpt[b] & PTE_ADDR_MASK);
            for (c = 0; c < 512; c++) {
                uint64_t *pt;
                if (!(pd[c] & PTE_PRESENT)) continue;
                if (pd[c] & PTE_HUGE) { n += 512; continue; }
                pt = table_virt(pd[c] & PTE_ADDR_MASK);
                for (d = 0; d < 512; d++) if (pt[d] & PTE_PRESENT) n++;
            }
        }
    }
    return n;
}
