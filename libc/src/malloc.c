/* rozlibc — malloc/free/realloc/calloc
 *
 * ছোট ও সরল: brk দিয়ে বাড়ানো একটা heap, প্রতিটি টুকরোর আগে 16 বাইটের হেডার
 * (আকার + ব্যবহৃত কিনা), মুক্ত টুকরোগুলো ঠিকানার ক্রমে একটা তালিকায় — first-fit,
 * free-তে পাশের মুক্ত টুকরোর সাথে জোড়া লাগে। বড় অনুরোধ (≥ 256 KiB) সরাসরি mmap,
 * free-তে munmap। সব ঠিকানা 16-byte aligned।
 *
 * ধাপ ১৬ক: posix_memalign/aligned_alloc/memalign — বড় টুকরোর ভেতরে aligned জায়গায়
 * একটা নকল হেডার (FLAG_ALIGNED), যার next_free-এ আসল ঠিকানা; free/realloc সেটা চেনে।
 * malloc_usable_size, reallocarray।
 *
 * ধাপ ৪১চ: একটা ঠিকানা-ক্রমের তালিকার বদলে আকার অনুযায়ী ৮০টা তালিকা (১০২৪-এর নিচে প্রতি ১৬ বাইটে একটা, ওপরে
 * দ্বিগুণে দ্বিগুণে), দুই দিকের (prev লিংক payload-এর ১৬ নম্বর বাইটে)। মুক্ত টুকরোর শেষ ৮ বাইটে তার আকার (footer)
 * আর পরের টুকরোর হেডারে FLAG_PREVFREE — তাই পাশের মুক্ত টুকরো খোঁজা ছাড়াই জোড়া। আগে প্রতি free তালিকার শুরু থেকে
 * হাঁটত: একটা বাদে একটা ৪০ হাজার টুকরো মুছতে ১.২৭ s (১০ হাজারে ০.০৭)। heap-এর প্রতিটা অংশের শেষে একটা "ব্যবহৃত"
 * দেয়াল (HDR মাপের) — জোড়া লাগানো কখনো heap পেরোয় না। */

#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/mman.h>
#include <stdint.h>
#include "pthread_impl.h"

#define ALIGN        16
#define HDR          16
#define MMAP_LIMIT   (256 * 1024)
#define GROW_MIN     (64 * 1024)
#define FLAG_USED    1UL
#define FLAG_MMAP    2UL
#define FLAG_ALIGNED 4UL            /* ধাপ ১৬ক */
#define FLAG_PREVFREE 8UL           /* ধাপ ৪১চ: ঠিক আগের টুকরো মুক্ত (তার footer-এ আকার) */
#define NBINS        80

struct chunk {
    size_t size;                 /* হেডার সহ মোট আকার | ফ্ল্যাগ (নিচের ২ বিট) */
    struct chunk *next_free;     /* শুধু মুক্ত অবস্থায় অর্থবহ */
};

static struct chunk *bins[NBINS]; /* ধাপ ৪১চ: আগে free_list (ঠিকানার ক্রমে, একটা) */
static char *heap_start, *heap_end;

#define CSIZE(c) ((c)->size & ~(size_t)(ALIGN - 1))

static size_t round_up(size_t n)
{
    return (n + ALIGN - 1) & ~(size_t)(ALIGN - 1);
}

#define NEXTC(c)   ((struct chunk *)((char *)(c) + CSIZE(c)))
#define PREVF(c)   (*(struct chunk **)((char *)(c) + 16))          /* মুক্ত অবস্থায় তালিকার আগের জন */
#define FOOT(c)    (*(size_t *)((char *)(c) + CSIZE(c) - 8))      /* মুক্ত অবস্থায় নিজের আকার */

static int bin_of(size_t sz)
{
    int b = 64;
    size_t lim = 2048;
    if (sz < 1024) return (int)(sz >> 4);
    while (sz >= lim && b < NBINS - 1) { lim <<= 1; b++; }
    return b;
}

static void bin_unlink(struct chunk *c)
{
    int b = bin_of(CSIZE(c));
    if (PREVF(c)) PREVF(c)->next_free = c->next_free;
    else bins[b] = c->next_free;
    if (c->next_free) PREVF(c->next_free) = PREVF(c);
}

static void bin_link(struct chunk *c)
{
    int b = bin_of(CSIZE(c));
    c->next_free = bins[b];
    PREVF(c) = NULL;
    if (bins[b]) PREVF(bins[b]) = c;
    bins[b] = c;
}

/* c: USED মোছা, আকার বসানো (FLAG_PREVFREE থাকতে পারে), কোনো তালিকায় নয় — দুই পাশের মুক্ত টুকরোর সাথে জুড়ে তালিকায় */
static void insert_free(struct chunk *c)
{
    size_t sz = CSIZE(c), pf = c->size & FLAG_PREVFREE;
    struct chunk *n = NEXTC(c);
    if (!(n->size & FLAG_USED)) {                /* পরেরটা মুক্ত (শেষে সবসময় "ব্যবহৃত" দেয়াল আছে) */
        bin_unlink(n);
        sz += CSIZE(n);
    }
    if (pf) {                                    /* আগেরটা মুক্ত — তার footer থেকে আকার */
        size_t ps = *(size_t *)((char *)c - 8);
        struct chunk *pc = (struct chunk *)((char *)c - ps);
        bin_unlink(pc);
        sz += ps;
        c = pc;
        pf = c->size & FLAG_PREVFREE;
    }
    c->size = sz | pf;
    FOOT(c) = sz;
    NEXTC(c)->size |= FLAG_PREVFREE;
    bin_link(c);
}

static int grow(size_t need)
{
    size_t n = need + HDR < GROW_MIN ? GROW_MIN : need + HDR;   /* + শেষের দেয়াল */
    char *p;
    struct chunk *c, *fence;
    if (!heap_start) {
        char *b = (char *)sbrk(0);
        size_t pad = (size_t)(-(unsigned long)b & (ALIGN - 1));
        if (pad && sbrk((long)pad) == (void *)-1) return 0;
        heap_start = heap_end = (char *)sbrk(0);
    }
    n = round_up(n);
    p = (char *)sbrk((long)n);
    if (p == (char *)-1) return 0;
    if (heap_end && p == heap_end && p != heap_start) {
        c = (struct chunk *)(p - HDR);           /* লাগোয়া: পুরোনো দেয়াল থেকেই নতুন মুক্ত টুকরো */
        c->size = n | (c->size & FLAG_PREVFREE);
    } else {
        c = (struct chunk *)p;                   /* প্রথমবার বা আলাদা জায়গা */
        c->size = n - HDR;
    }
    heap_end = p + n;
    fence = (struct chunk *)(heap_end - HDR);
    fence->size = HDR | FLAG_USED;
    insert_free(c);
    return 1;
}

static void *malloc_nolock(size_t n)
{
    struct chunk *c;
    size_t need;

    if (n == 0) n = 1;
    if (n > ((size_t)-1) / 2) { errno = ENOMEM; return NULL; }
    need = round_up(n) + HDR;

    if (need >= MMAP_LIMIT) {
        size_t len = (need + 4095) & ~(size_t)4095;
        void *m = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (m == MAP_FAILED) { errno = ENOMEM; return NULL; }
        c = (struct chunk *)m;
        c->size = len | FLAG_USED | FLAG_MMAP;
        return (char *)c + HDR;
    }

    for (;;) {
        int b;
        for (b = bin_of(need); b < NBINS; b++) {
            for (c = bins[b]; c; c = c->next_free) {
                if (CSIZE(c) >= need) {
                    size_t pf = c->size & FLAG_PREVFREE;
                    bin_unlink(c);
                    if (CSIZE(c) - need >= HDR + ALIGN) {          /* ভাগ করা — বাকিটা মুক্ত তালিকায় */
                        struct chunk *rest = (struct chunk *)((char *)c + need);
                        rest->size = CSIZE(c) - need;          /* আগেরটা (c) এখন ব্যবহৃত: PREVFREE নয় */
                        FOOT(rest) = CSIZE(rest);
                        bin_link(rest);                        /* তার পরেরটার PREVFREE আগেই বসানো */
                        c->size = need | pf | FLAG_USED;
                    } else {
                        c->size |= FLAG_USED;
                        NEXTC(c)->size &= ~FLAG_PREVFREE;
                    }
                    return (char *)c + HDR;
                }
            }
        }
        if (!grow(need)) { errno = ENOMEM; return NULL; }
    }
}

static void free_nolock(void *p)
{
    struct chunk *c;
    if (!p) return;
    c = (struct chunk *)((char *)p - HDR);
    if (!(c->size & FLAG_USED)) {
        static const char msg[] = "rozlibc: free(): double free or invalid pointer\n";
        write(2, msg, sizeof(msg) - 1);
        abort();
    }
    if (c->size & FLAG_ALIGNED) {
        free((void *)c->next_free);             /* আসল টুকরো */
        return;
    }
    if (c->size & FLAG_MMAP) {
        munmap(c, CSIZE(c));
        return;
    }
    c->size &= ~FLAG_USED;                       /* ধাপ ৪১চ: FLAG_PREVFREE থাকে (আগে c->size = CSIZE(c)) */
    insert_free(c);
}


/* ধাপ ১৬খ-২: থ্রেড থাকলে একসাথে একজন (পুনঃপ্রবেশযোগ্য lock — free থেকে free ডাকা চলে) */
static struct __roz_rlock heap_lock;

void *malloc(size_t n)
{
    void *r;
    __roz_rlock_lock(&heap_lock);
    r = malloc_nolock(n);
    __roz_rlock_unlock(&heap_lock);
    return r;
}

void free(void *p)
{
    __roz_rlock_lock(&heap_lock);
    free_nolock(p);
    __roz_rlock_unlock(&heap_lock);
}

void *calloc(size_t count, size_t n)
{
    size_t total;
    void *p;
    if (n && count > ((size_t)-1) / n) { errno = ENOMEM; return NULL; }
    total = count * n;
    p = malloc(total);
    if (p) memset(p, 0, total);
    return p;
}

void *realloc(void *p, size_t n)
{
    struct chunk *c;
    size_t have;
    void *q;
    if (!p) return malloc(n);
    if (n == 0) { free(p); return NULL; }
    c = (struct chunk *)((char *)p - HDR);
    have = (c->size & FLAG_ALIGNED) ? CSIZE(c) : CSIZE(c) - HDR;
    if (n <= have) return p;
    q = malloc(n);
    if (!q) return NULL;
    memcpy(q, p, have);
    free(p);
    return q;
}

/* ---------- ধাপ ১৬ক ---------- */

void *memalign(size_t align, size_t n)
{
    char *raw, *p;
    struct chunk *fake;
    if (align <= ALIGN) return malloc(n);
    if (align & (align - 1)) { errno = EINVAL; return NULL; }
    if (n > ((size_t)-1) / 2 - align) { errno = ENOMEM; return NULL; }
    raw = (char *)malloc(n + align + HDR);
    if (!raw) return NULL;
    p = (char *)(((uintptr_t)raw + HDR + align - 1) & ~(uintptr_t)(align - 1));
    fake = (struct chunk *)(p - HDR);
    fake->size = round_up(n) | FLAG_USED | FLAG_ALIGNED;   /* ব্যবহারযোগ্য মাপ */
    fake->next_free = (struct chunk *)(void *)raw;
    return p;
}

int posix_memalign(void **out, size_t align, size_t n)
{
    void *p;
    if (align < sizeof(void *) || (align & (align - 1))) return EINVAL;
    p = memalign(align, n);
    if (!p) return ENOMEM;
    *out = p;
    return 0;
}

void *aligned_alloc(size_t align, size_t n) { return memalign(align, n); }
void *valloc(size_t n) { return memalign(4096, n); }

void *reallocarray(void *p, size_t count, size_t n)
{
    if (n && count > ((size_t)-1) / n) { errno = ENOMEM; return NULL; }
    return realloc(p, count * n);
}

size_t malloc_usable_size(void *p)
{
    struct chunk *c;
    if (!p) return 0;
    c = (struct chunk *)((char *)p - HDR);
    return (c->size & FLAG_ALIGNED) ? CSIZE(c) : CSIZE(c) - HDR;
}

/* ধাপ ৪১চ: fork — অন্য থ্রেড fork-এর মুহূর্তে heap ধরে থাকলে সন্তানে আর কেউ ছাড়ত না (malloc চিরকাল আটকাত)।
 * ০ = নেওয়া (fork-এর আগে), ১ = ছাড়া (মা), ২ = নতুন করে শূন্য (সন্তান) */
void __roz_malloc_fork(int phase)
{
    if (phase == 0) __roz_rlock_lock(&heap_lock);
    else if (phase == 1) __roz_rlock_unlock(&heap_lock);
    else memset(&heap_lock, 0, sizeof(heap_lock));
}
