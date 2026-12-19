/* rozOS — ধাপ ৩৭ফ: লকের মাপ
 *
 * লক ভাঙার (vfs_lock, block_lock, BKL) আগে দেখা: কোথায় সত্যিই অপেক্ষা হয়। প্রতিটা kmutex/BKL-এর ধীর পথে
 * (অপেক্ষা করতে হলে) নাম ধরে জমা: কতবার, মোট আর সবচেয়ে লম্বা অপেক্ষা। নাম string literal বলে পয়েন্টার
 * দিয়ে মেলানো — লক নিজে (ডিভাইসের সাথে মুক্ত হলেও) তালিকায় থাকে না, তাই ঝুলন্ত পয়েন্টার নেই।
 * BKL ধরে রাখার সময় syscall অনুযায়ী (ছাড়ার মুহূর্তে; তখনও BKL ধরা — তাই আলাদা lock লাগে না)।
 * দ্রুত পথে (অপেক্ষা ছাড়া নেওয়া) কিছুই যোগ হয়নি। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/lockstat.h>
#include <rozos/spinlock.h>
#include <rozos/timer.h>
#include <rozos/printf.h>
#include <rozos/string.h>
#include <arch/x86_64/cpu.h>

const char *syscall_name(unsigned nr);      /* syscall/syscall.c */

#define LS_MAX 64
#define WHO_LEN 20                          /* ধাপ ৩৭ব: থ্রেডের নামের কপি (নিচের টেবিলে) */
struct ls_ent { const char *name; uint64_t waits, cyc, max; char max_waiter[WHO_LEN], max_owner[WHO_LEN]; };
static struct ls_ent LS[LS_MAX];
static int nls;
static uint64_t ls_lost;
static spinlock_t ls_lock = SPINLOCK_INIT;

struct bk_ent { uint64_t n, cyc, max; char max_who[WHO_LEN]; };
static struct bk_ent BK[LOCKSTAT_NSYS];
/* ধাপ ৩৭ব: কার্নেল থ্রেড — নাম ধরে (আগে সব এক ঘরে "(kernel threads)") */
#define KT_MAX 24
struct kt_ent { char name[WHO_LEN]; uint64_t n, cyc, max; };
static struct kt_ent KT[KT_MAX];
static int nkt;

static void who_copy(char *dst, const char *src)
{
    int i = 0;
    if (src) for (; i < WHO_LEN - 1 && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}

static uint64_t cal_tsc, cal_ms;            /* TSC-র হার মাপার শুরু */
static uint64_t since_ms;                   /* শেষ reset (ms) */

static void cal_start(void)
{
    if (!cal_tsc) { cal_tsc = cpu_rdtsc(); cal_ms = timer_uptime_ms(); }
}

void lockstat_wait(const char *name, uint64_t cycles, const char *waiter, const char *owner)
{
    uint64_t f;
    int i;
    if (!name) name = "(no name)";
    if (cycles > (1ull << 50)) return;      /* কোর বদলে TSC পিছিয়ে গেলে (ঋণাত্মক) */
    f = spin_lock_irqsave(&ls_lock);
    cal_start();
    for (i = 0; i < nls && LS[i].name != name; i++) {}
    if (i == nls) {
        if (nls == LS_MAX) { ls_lost++; spin_unlock_irqrestore(&ls_lock, f); return; }
        LS[nls].name = name;
        nls++;
    }
    LS[i].waits++;
    LS[i].cyc += cycles;
    if (cycles > LS[i].max) {
        LS[i].max = cycles;
        who_copy(LS[i].max_waiter, waiter);              /* ৩৭ব */
        who_copy(LS[i].max_owner, owner);
    }
    spin_unlock_irqrestore(&ls_lock, f);
}

void lockstat_bkl_hold(unsigned sysidx, uint64_t cycles, const char *who)
{
    struct bk_ent *b;
    if (sysidx >= LOCKSTAT_NSYS || cycles > (1ull << 50)) return;
    if (!cal_tsc) cal_start();
    b = &BK[sysidx];
    b->n++;
    b->cyc += cycles;
    if (cycles > b->max) { b->max = cycles; who_copy(b->max_who, who); }   /* ৩৭ব */
    if (sysidx == 0) {                                   /* ৩৭ব: কার্নেল থ্রেড — নাম ধরে */
        char nm[WHO_LEN];
        int i;
        who_copy(nm, who ? who : "?");
        for (i = 0; i < nkt && strcmp(KT[i].name, nm) != 0; i++) {}
        if (i == nkt) {
            if (nkt == KT_MAX) return;
            memcpy(KT[nkt].name, nm, WHO_LEN);
            nkt++;
        }
        KT[i].n++;
        KT[i].cyc += cycles;
        if (cycles > KT[i].max) KT[i].max = cycles;
    }
}

/* cycle → µs (বুট থেকে TSC আর টাইমার মিলিয়ে হার) */
static uint64_t cyc_per_us(void)
{
    uint64_t ms = timer_uptime_ms() - cal_ms, c;
    if (!cal_tsc || ms < 20) return 0;
    c = (cpu_rdtsc() - cal_tsc) / (ms * 1000);
    return c ? c : 1;
}

static void us_str(char *o, size_t n, uint64_t us)
{
    if (us >= 10000000) ksnprintf(o, n, "%llu s", (unsigned long long)(us / 1000000));
    else if (us >= 10000) ksnprintf(o, n, "%llu ms", (unsigned long long)(us / 1000));
    else ksnprintf(o, n, "%llu us", (unsigned long long)us);
}

void lockstat_print(int reset)
{
    uint64_t cpu = cyc_per_us(), win = timer_uptime_ms() - since_ms;
    int i, k, shown;
    char a[24], b[24], c[24];
    static uint8_t used[LOCKSTAT_NSYS];
    if (!cpu) {
        kprintf("no lock waits recorded yet\n");
    } else {
        kprintf("Lock waits in the last %llu s (only when a thread had to wait):\n", (unsigned long long)(win / 1000));
        kprintf("  %-16s %10s %10s %10s %10s\n", "lock", "waits", "total", "average", "longest");
        for (i = 0; i < nls; i++) {
            const struct ls_ent *e = &LS[i];
            us_str(a, sizeof a, e->cyc / cpu);
            us_str(b, sizeof b, e->waits ? e->cyc / cpu / e->waits : 0);
            us_str(c, sizeof c, e->max / cpu);
            kprintf("  %-16s %10llu %10s %10s %10s\n", e->name, (unsigned long long)e->waits, a, b, c);
            if (e->max_waiter[0] || e->max_owner[0])     /* ৩৭ব: সবচেয়ে লম্বাটায় কে, কার জন্য */
                kprintf("  %-16s longest: %s waited for %s\n", "", e->max_waiter[0] ? e->max_waiter : "?",
                        e->max_owner[0] ? e->max_owner : "?");
        }
        if (!nls) kprintf("  (none)\n");
        if (ls_lost) kprintf("  (%llu waits on more locks not shown)\n", (unsigned long long)ls_lost);
        kprintf("\nBig Kernel Lock held - by system call (top 15 by total time):\n");
        kprintf("  %-22s %10s %10s %10s %10s\n", "syscall", "times", "total", "average", "longest");
        memset(used, 0, sizeof used);
        for (shown = 0; shown < 15; shown++) {
            int best = -1;
            for (k = 0; k < LOCKSTAT_NSYS; k++)
                if (!used[k] && BK[k].n && (best < 0 || BK[k].cyc > BK[best].cyc)) best = k;
            if (best < 0) break;
            used[best] = 1;
            if (best == 0) ksnprintf(a, sizeof a, "(kernel threads)");
            else if (best == LOCKSTAT_NSYS - 1) ksnprintf(a, sizeof a, "(before 1st syscall)");   /* ৩৭ব: fork-এর পরের page fault */
            else {
                const char *nm = syscall_name((unsigned)best - 1);
                if (nm) ksnprintf(a, sizeof a, "%s", nm);
                else ksnprintf(a, sizeof a, "#%d", best - 1);
            }
            us_str(b, sizeof b, BK[best].cyc / cpu);
            us_str(c, sizeof c, BK[best].cyc / cpu / BK[best].n);
            {
                char d[24];
                us_str(d, sizeof d, BK[best].max / cpu);
                kprintf("  %-22s %10llu %10s %10s %10s  %s\n", a, (unsigned long long)BK[best].n, b, c, d,
                        BK[best].max_who);               /* ৩৭ব: সবচেয়ে লম্বাটা কে */
            }
        }
        if (!shown) kprintf("  (none)\n");
        if (nkt) {                                       /* ৩৭ব: কার্নেল থ্রেড নাম ধরে */
            kprintf("\nBig Kernel Lock held - kernel threads by name:\n");
            kprintf("  %-22s %10s %10s %10s %10s\n", "thread", "times", "total", "average", "longest");
            for (k = 0; k < nkt; k++) {
                char d[24];
                us_str(b, sizeof b, KT[k].cyc / cpu);
                us_str(c, sizeof c, KT[k].n ? KT[k].cyc / cpu / KT[k].n : 0);
                us_str(d, sizeof d, KT[k].max / cpu);
                kprintf("  %-22s %10llu %10s %10s %10s\n", KT[k].name, (unsigned long long)KT[k].n, b, c, d);
            }
        }
        kprintf("(page faults and interrupts inside a program count under its last system call)\n");
    }
    if (reset) {
        uint64_t f = spin_lock_irqsave(&ls_lock);
        memset(LS, 0, sizeof LS);
        nls = 0;
        ls_lost = 0;
        memset(BK, 0, sizeof BK);
        memset(KT, 0, sizeof KT);                        /* ৩৭ব */
        nkt = 0;
        since_ms = timer_uptime_ms();
        spin_unlock_irqrestore(&ls_lock, f);
        kprintf("lock statistics reset\n");
    }
}
