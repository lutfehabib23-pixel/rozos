/* rozOS — size-class কার্নেল heap (rozos/heap.h দেখুন)
 *
 * ধাপ ৩৯চ: হেডার আর পেজের ভেতরে নয় — প্রতিটা physical পেজের ২ বাইটের "পেজ-মানচিত্র" (pmap):
 *   বিট ০–৩ = ধরন (০ heap নয়, ১–৮ = শ্রেণি+১, PG_LARGE = বড়-র প্রথম পেজ, PG_CONT = বড়-র বাকি পেজ,
 *             PG_SWEEP = খালি পেজ ফেরত দেওয়ার মাঝপথে), বিট ৪–১৫ = শ্রেণির পেজে ব্যবহৃত টুকরো।
 * তাই পুরো পেজ টুকরোর: 2048-এ ২টা, 1024-এ ৪টা, 16-এ ২৫৬টা; kmalloc(4096) = ১ পেজ, kmalloc(65536) = ১৬
 * (আগে ১৬ বাইটের হেডারের জন্য ২ আর ১৭)। বড় অ্যালোকেশনের মাপ = PG_LARGE-এর পরের PG_CONT গোনা।
 * আগে (ধাপ ২ থেকে): [16 বাইট হেডার][টুকরো]... — 2048-এ পেজে ১টা।
 *
 * খালি টুকরোর প্রথম 8 বাইটে free list-এর পরের পয়েন্টার, পরের 8 বাইটে একটা
 * "খালি" চিহ্ন (FREE_MAGIC) — দ্বিতীয়বার kfree করলে এটা দেখে ধরা পড়ে।
 * ধাপ ৩৯চ: কোনো শ্রেণির পুরো খালি পেজ EMPTY_KEEP-এর বেশি হলে free list থেকে সেগুলোর টুকরো সরিয়ে
 * পেজ PMM-এ ফেরত (আগে কখনো ফেরত যেত না)। heap-এর নয় এমন পয়েন্টার kfree করলে আর সেই পেজের
 * "হেডার" পড়া হয় না — মানচিত্র দেখে bad free। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/compiler.h>
#include <rozos/heap.h>
#include <rozos/pmm.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <arch/x86_64/cpu.h>
#include <rozos/spinlock.h>

/* ধাপ ৩৪ঙ-১: kmalloc/kfree-র তালিকা — আগে "ইন্টারাপ্ট বন্ধ = একা" (এক কোরে কার্নেল); এখন অন্য কোরও এখানে আসতে পারে */
static spinlock_t heap_lock = SPINLOCK_INIT;

#define PAGE_SZ        4096ULL
#define FREE_MAGIC     0xF4EEF4EEF4EEF4EEULL
#define PG_KIND(m)     ((m) & 0xF)
#define PG_COUNT(m)    ((m) >> 4)
#define PG_LARGE       9
#define PG_CONT        10
#define PG_SWEEP       11
#define EMPTY_KEEP     2                    /* প্রতিটা শ্রেণিতে এতগুলো খালি পেজ রেখে দেওয়া (বারবার নেওয়া-ফেরত নয়) */
#define SWEEP_MAX      64

struct free_chunk {
    struct free_chunk *next;
    uint64_t marker;
};

static const uint32_t class_sizes[HEAP_CLASS_COUNT] = { 16, 32, 64, 128, 256, 512, 1024, 2048 };
static struct free_chunk *free_lists[HEAP_CLASS_COUNT];
static uint32_t empty_pages[HEAP_CLASS_COUNT];
static struct heap_stats stats;
static int ready;
static uint16_t *pmap;                      /* ধাপ ৩৯চ: পেজ-মানচিত্র */
static uint64_t pmap_n;
static uintptr_t hhdm_base;

static int class_for(size_t size)
{
    int i;
    for (i = 0; i < HEAP_CLASS_COUNT; i++) {
        if (size <= class_sizes[i]) {
            return i;
        }
    }
    return -1;
}

/* heap-এর পয়েন্টার → physical পেজ নম্বর; heap-এর এলাকার বাইরে হলে -1 */
static int64_t pfn_of(const void *ptr)
{
    uintptr_t v = (uintptr_t)ptr;
    uint64_t pfn;
    if (v < hhdm_base) {
        return -1;
    }
    pfn = (uint64_t)(v - hhdm_base) / PAGE_SZ;
    return pfn < pmap_n ? (int64_t)pfn : -1;
}

/* শ্রেণির জন্য নতুন পেজ এনে টুকরো করে free list-এ যোগ */
static int grow_class(int c)
{
    uint64_t phys = pmm_alloc_page();
    uint8_t *p, *end;
    uint32_t sz = class_sizes[c];

    if (!phys || phys / PAGE_SZ >= pmap_n) {
        if (phys) pmm_free_page(phys);
        return 0;
    }
    pmap[phys / PAGE_SZ] = (uint16_t)(c + 1);
    p = (uint8_t *)pmm_phys_to_virt(phys);
    end = p + PAGE_SZ;
    for (; p + sz <= end; p += sz) {                  /* পুরো পেজ (৩৯চ: হেডার নেই) */
        struct free_chunk *f = (struct free_chunk *)p;
        f->next = free_lists[c];
        f->marker = FREE_MAGIC;
        free_lists[c] = f;
    }
    stats.class_pages[c]++;
    empty_pages[c]++;
    return 1;
}

/* ধাপ ৩৯চ: শ্রেণি c-র পুরো খালি পেজ (EMPTY_KEEP রেখে) PMM-এ ফেরত — heap_lock ধরে।
 * ১ম ধাপ: free list থেকে সেই পেজগুলোর সব টুকরো সরানো (পেজ PG_SWEEP চিহ্নিত); ২য় ধাপ: পেজ ফেরত।
 * (লিস্ট ঘোরার মাঝে পেজ ফেরত দিলে অন্য কোর সেটা নিয়ে লিখে ফেলতে পারত) */
static void sweep_class(int c)
{
    uint64_t list[SWEEP_MAX];
    uint32_t n = 0, want;
    struct free_chunk **pp = &free_lists[c];
    if (empty_pages[c] <= EMPTY_KEEP) return;
    want = empty_pages[c] - EMPTY_KEEP;
    while (*pp) {
        struct free_chunk *f = *pp;
        int64_t pfn = pfn_of(f);
        uint16_t m = pfn >= 0 ? pmap[pfn] : 0;
        if (pfn >= 0 && PG_KIND(m) == PG_SWEEP) {
            *pp = f->next;                            /* এই পেজ ফেরত যাচ্ছে */
            continue;
        }
        if (pfn >= 0 && PG_KIND(m) == (uint16_t)(c + 1) && PG_COUNT(m) == 0 && n < want && n < SWEEP_MAX) {
            pmap[pfn] = PG_SWEEP;
            list[n++] = (uint64_t)pfn;
            *pp = f->next;
            continue;
        }
        pp = &f->next;
    }
    while (n) {
        uint64_t pfn = list[--n];
        pmap[pfn] = 0;
        pmm_free_page(pfn * PAGE_SZ);
        stats.class_pages[c]--;
        stats.pages_returned++;
        empty_pages[c]--;
    }
}

int heap_init(void)
{
    int i;
    uint64_t pages, phys;
    memset(&stats, 0, sizeof(stats));
    for (i = 0; i < HEAP_CLASS_COUNT; i++) {
        free_lists[i] = NULL;
        empty_pages[i] = 0;
        stats.class_size[i] = class_sizes[i];
    }
    /* ধাপ ৩৯চ: পেজ-মানচিত্র — PMM-এর সব পেজের জন্য ২ বাইট (১৬ GB RAM → ৮ MB) */
    hhdm_base = (uintptr_t)pmm_phys_to_virt(0);
    pmap_n = pmm_total_pages();
    pages = (pmap_n * sizeof(uint16_t) + PAGE_SZ - 1) / PAGE_SZ;
    phys = pmap_n ? pmm_alloc_contiguous(pages, 0) : 0;
    if (!phys) {
        pmap_n = 0;
        kprintf("[heap] no memory for the page map (%llu pages)\n", (unsigned long long)pages);
        return 0;
    }
    pmap = (uint16_t *)pmm_phys_to_virt(phys);
    memset(pmap, 0, pages * PAGE_SZ);
    stats.map_pages = pages;
    ready = 1;
    return 1;
}

static void *alloc_large(size_t size)
{
    uint64_t pages = (size + PAGE_SZ - 1) / PAGE_SZ;  /* ৩৯চ: হেডার নেই — ঠিক যত পেজ লাগে */
    uint64_t phys = pmm_alloc_contiguous(pages, 0), pfn, i;

    if (!phys) {
        return NULL;
    }
    pfn = phys / PAGE_SZ;
    if (pfn + pages > pmap_n) {
        pmm_free_pages(phys, pages);
        return NULL;
    }
    pmap[pfn] = PG_LARGE;
    for (i = 1; i < pages; i++) {
        pmap[pfn + i] = PG_CONT;
    }
    stats.large_allocs++;
    stats.large_pages += pages;
    return pmm_phys_to_virt(phys);
}

/* বড় অ্যালোকেশনের পেজ-সংখ্যা (PG_LARGE-এর পরের PG_CONT গুনে) */
static uint64_t large_pages_of(uint64_t pfn)
{
    uint64_t n = 1;
    while (pfn + n < pmap_n && PG_KIND(pmap[pfn + n]) == PG_CONT) {
        n++;
    }
    return n;
}

void *kmalloc(size_t size)
{
    uint64_t flags;
    void *result = NULL;
    int c;

    if (!ready) {
        return NULL;
    }
    if (size == 0) {
        size = 1;
    }
    flags = spin_lock_irqsave(&heap_lock);
    c = class_for(size);
    if (c < 0) {
        result = alloc_large(size);
    } else {
        if (!free_lists[c]) {
            grow_class(c);
        }
        if (free_lists[c]) {
            struct free_chunk *f = free_lists[c];
            int64_t pfn = pfn_of(f);
            free_lists[c] = f->next;
            f->marker = 0;
            if (pfn >= 0) {
                if (PG_COUNT(pmap[pfn]) == 0 && empty_pages[c]) {
                    empty_pages[c]--;                 /* খালি পেজ আবার ব্যবহারে */
                }
                pmap[pfn] = (uint16_t)(pmap[pfn] + 0x10);
            }
            stats.class_in_use[c]++;
            result = f;
        }
    }
    if (result) {
        stats.total_allocs++;
    }
    spin_unlock_irqrestore(&heap_lock, flags);
    return result;
}

void kfree(void *ptr)
{
    uint64_t flags;
    int64_t pfn;
    uint16_t m, kind;

    if (!ptr) {
        return;
    }
    flags = spin_lock_irqsave(&heap_lock);
    pfn = pfn_of(ptr);
    m = pfn >= 0 ? pmap[pfn] : 0;
    kind = PG_KIND(m);

    if (kind == 0 || kind == PG_CONT || kind == PG_SWEEP) {
        stats.bad_frees++;                            /* heap-এর নয়, বা বড় অ্যালোকেশনের মাঝখান */
    } else if (kind == PG_LARGE) {
        if (((uintptr_t)ptr & (PAGE_SZ - 1)) != 0) {
            stats.bad_frees++;
        } else {
            uint64_t pages = large_pages_of((uint64_t)pfn), i;
            for (i = 0; i < pages; i++) {
                pmap[(uint64_t)pfn + i] = 0;          /* দ্বিতীয়বার kfree → bad free */
            }
            stats.large_allocs--;
            stats.large_pages -= pages;
            stats.total_frees++;
            pmm_free_pages((uint64_t)pfn * PAGE_SZ, pages);
        }
    } else if (kind <= HEAP_CLASS_COUNT) {
        int c = kind - 1;
        uintptr_t off = (uintptr_t)ptr & (PAGE_SZ - 1);
        struct free_chunk *f = (struct free_chunk *)ptr;

        if (off % class_sizes[c] != 0 || PG_COUNT(m) == 0 || f->marker == FREE_MAGIC) {
            stats.bad_frees++;                 /* টুকরোর শুরু নয়, অথবা double free */
        } else {
            f->marker = FREE_MAGIC;
            f->next = free_lists[c];
            free_lists[c] = f;
            pmap[pfn] = (uint16_t)(m - 0x10);
            stats.class_in_use[c]--;
            stats.total_frees++;
            if (PG_COUNT(pmap[pfn]) == 0) {
                empty_pages[c]++;
                if (empty_pages[c] > EMPTY_KEEP * 4) {
                    sweep_class(c);                   /* মাঝে মাঝে (বারবার নয়) */
                }
            }
        }
    } else {
        stats.bad_frees++;
    }
    spin_unlock_irqrestore(&heap_lock, flags);
}

size_t kmalloc_usable_size(const void *ptr)
{
    int64_t pfn;
    uint16_t m;
    size_t r = 0;
    uint64_t flags;
    if (!ptr) {
        return 0;
    }
    flags = spin_lock_irqsave(&heap_lock);
    pfn = pfn_of(ptr);
    m = pfn >= 0 ? pmap[pfn] : 0;
    if (PG_KIND(m) == PG_LARGE && ((uintptr_t)ptr & (PAGE_SZ - 1)) == 0) {
        r = (size_t)(large_pages_of((uint64_t)pfn) * PAGE_SZ);
    } else if (PG_KIND(m) >= 1 && PG_KIND(m) <= HEAP_CLASS_COUNT) {
        r = class_sizes[PG_KIND(m) - 1];
    }
    spin_unlock_irqrestore(&heap_lock, flags);
    return r;
}

void *kzalloc(size_t size)
{
    void *p = kmalloc(size);
    if (p) {
        memset(p, 0, size);
    }
    return p;
}

void *kcalloc(size_t count, size_t size)
{
    if (size && count > (size_t)-1 / size) {
        return NULL;                           /* গুণফল ওভারফ্লো */
    }
    return kzalloc(count * size);
}

void *krealloc(void *ptr, size_t size)
{
    size_t old;
    void *n;

    if (!ptr) {
        return kmalloc(size);
    }
    if (size == 0) {
        kfree(ptr);
        return NULL;
    }
    old = kmalloc_usable_size(ptr);
    if (size <= old) {
        return ptr;                            /* বর্তমান টুকরোতেই আঁটে */
    }
    n = kmalloc(size);
    if (!n) {
        return NULL;
    }
    memcpy(n, ptr, old);
    kfree(ptr);
    return n;
}

void heap_get_stats(struct heap_stats *out)
{
    uint64_t flags = spin_lock_irqsave(&heap_lock);
    *out = stats;
    spin_unlock_irqrestore(&heap_lock, flags);
}

int heap_selftest(void)
{
    static const size_t sizes[] = { 1, 15, 16, 17, 100, 500, 1000, 2048, 2049, 5000, 20000 };
    void *ptrs[ROZ_ARRAY_SIZE(sizes)];
    size_t i, j;
    uint64_t bad_before = stats.bad_frees;
    int ok = 1;

    for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        ptrs[i] = kmalloc(sizes[i]);
        if (!ptrs[i] || ((uintptr_t)ptrs[i] & 15)) {
            return 0;
        }
        memset(ptrs[i], (int)(i + 1), sizes[i]);
    }
    for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        const uint8_t *p = (const uint8_t *)ptrs[i];
        for (j = 0; j < sizes[i]; j++) {
            if (p[j] != (uint8_t)(i + 1)) {
                ok = 0;
            }
        }
    }
    /* krealloc বিষয়বস্তু রাখে কিনা */
    ptrs[0] = krealloc(ptrs[0], 3000);
    if (!ptrs[0] || ((uint8_t *)ptrs[0])[0] != 1) {
        ok = 0;
    }
    for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        kfree(ptrs[i]);
    }
    /* double free ধরা পড়ে কিনা (ইচ্ছাকৃত) */
    {
        void *p = kmalloc(64);
        kfree(p);
        kfree(p);
        if (stats.bad_frees != bad_before + 1) {
            ok = 0;
        }
        stats.bad_frees = bad_before;          /* ইচ্ছাকৃত ভুলটা পরিসংখ্যানে না রাখি */
    }
    /* ধাপ ৩৯চ: হেডার নেই — kmalloc(4096) এক পেজ, aligned; heap-এর নয় এমন পয়েন্টার / বড়-র মাঝখান = bad free */
    {
        uint8_t *p = (uint8_t *)kmalloc(4096), *q = (uint8_t *)kmalloc(65536);
        if (!p || !q || ((uintptr_t)p & (PAGE_SZ - 1)) || kmalloc_usable_size(p) != 4096 ||
            kmalloc_usable_size(q) != 65536) {
            ok = 0;
        }
        if (q) {
            kfree(q + 4096);                   /* বড়-র মাঝখান */
            kfree(&stats);                     /* heap-এর নয় */
            if (stats.bad_frees != bad_before + 2) {
                ok = 0;
            }
            stats.bad_frees = bad_before;
        }
        kfree(p);
        kfree(q);
    }
    return ok;
}
