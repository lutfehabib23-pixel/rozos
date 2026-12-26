/* rozOS — থ্রেড ও round-robin শিডিউলার (rozos/sched.h দেখুন)
 *
 * (ধাপ ৬-এ লেখা — তখন একক CPU; এখন সব কোরে, নিচে ধাপ ২০খ আর ৩৪ঙ-২ দেখুন।) সব থ্রেড একটা বৃত্তাকার
 * তালিকায় (all_threads); schedule() বর্তমানের পর থেকে খুঁজে প্রথম READY থ্রেড নেয় — কেউ না থাকলে idle।
 *
 * CPU-র নিজস্ব তথ্য (cpu_local) GS-এ থাকে: syscall_entry.S কার্নেল স্ট্যাক
 * এখান থেকে নেয়। কার্নেলে GS_BASE = &cpu0, ইউজারে KERNEL_GS_BASE-এ রাখা (swapgs)।
 *
 * ধাপ ২০খ — সব কোরে শিডিউল ("CPU 0 = কার্নেল" কৌশল, Big Kernel Lock-এর সবচেয়ে নিরাপদ রূপ):
 *   - প্রতি কোরের নিজের cpu_local (GS): current, idle, need_resched, TSS-এর rsp0।
 *   - অন্য কোর (AP) শুধু ইউজার-মোডের কোড চালায়। AP-তে থাকা থ্রেড কার্নেলে ঢুকলেই
 *     (syscall, page fault, signal/exit দেখা) sched_migrate_cpu0() দিয়ে CPU 0-তে চলে
 *     যায়, তারপর কার্নেলের কাজ আগের মতোই CPU 0-তে — তাই কার্নেলের বাকি সব কোড ("ইন্টারাপ্ট
 *     বন্ধ = একা") অপরিবর্তিত ও নিরাপদ। ইউজারে ফেরার মুহূর্তে (resume_any = 1) থ্রেড যেকোনো
 *     কোরে চলতে পারে: CPU 0-র সময় ফুরালে বা CPU 0 ব্যস্ত থাকলে ফাঁকা AP তুলে নেয়।
 *   - থ্রেডের তালিকা আর অবস্থা sched_lock (spinlock)-এ; lock switch_context পেরিয়ে নতুন
 *     থ্রেড ছাড়ে (kthread_start/user_thread_start-এ sched_finish_switch) — তাই একটা থ্রেডের
 *     স্ট্যাক কখনো দুই কোরে একসাথে নয়।
 *
 * ধাপ ৩৪ঙ-২ — কার্নেলের কাজ সব কোরে, Big Kernel Lock (BKL):
 *   - syscall/এক্সেপশন যে কোরে এল সেখানেই চলে, আগে BKL নিয়ে (sched_bkl_enter); একসাথে একটাই থ্রেড
 *     কার্নেলে — তাই "একা" ধারণার পুরোনো কোড অপরিবর্তিত। ইন্টারাপ্ট হ্যান্ডলার BKL নেয় না (তাদের
 *     ভাগের ডেটা ৩৪ঙ-১-এ নিজস্ব spinlock পেয়েছে)।
 *   - থ্রেড ঘুমালে/অপেক্ষায় গেলে switch_to BKL ছাড়ে; আবার চলার মুখে (schedule-এর শেষে বা
 *     sched_finish_switch-এ) নেয়। কার্নেল থ্রেড জন্ম থেকে BKL চায় (idle বাদে) আর CPU 0-তেই থাকে।
 *   - কার্নেলের মাঝে থামা প্রোগ্রামের থ্রেড এখন AP-ও তুলতে পারে। on_cpu: READY হলেও যতক্ষণ আগের কোরে
 *     স্ট্যাক ছাড়া হয়নি, কেউ তোলে না (ঘুমানোর জন্য অবস্থা বদলানো আর schedule()-এর মাঝের ফাঁক)।
 *   - BKL-এর অপেক্ষা ইন্টারাপ্ট চালু রেখে — TLB shootdown-এর IPI আটকে থাকে না।
 *   - `nosmpk` = ২০খ-র নিয়ম (AP থেকে CPU 0-তে সরা); BKL তখনো থাকে, শুধু সবসময় CPU 0-তে নেওয়া। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/sched.h>
#include <rozos/proc.h>
#include <rozos/lockstat.h>                  /* ধাপ ৩৭ফ */
#include <rozos/timer.h>
#include <rozos/heap.h>
#include <rozos/vmm.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/panic.h>
#include <arch/x86_64/cpu.h>
#include <arch/x86_64/gdt.h>
#include <arch/x86_64/idt.h>
#include <arch/x86_64/apic.h>
#include <rozos/spinlock.h>
#include <rozos/smp.h>

#define MSR_FS_BASE        0xC0000100
#define MSR_GS_BASE        0xC0000101
#define MSR_KERNEL_GS_BASE 0xC0000102

#define CR0_MP (1ULL << 1)
#define CR0_EM (1ULL << 2)
#define CR0_TS (1ULL << 3)
#define CR4_OSFXSR     (1ULL << 9)
#define CR4_OSXMMEXCPT (1ULL << 10)
#define CR4_OSXSAVE    (1ULL << 18)        /* ধাপ ৩২খ */

int kernel_cmdline_has(const char *word);  /* main.c */

/* syscall_entry.S-এর %gs:0 ও %gs:8 — ক্রম বদলানো যাবে না */
struct cpu_local {
    uint64_t kernel_rsp;
    uint64_t user_rsp;
    struct thread *current;
    uint64_t force_iret;                 /* ধাপ ১৬খ-১ (%gs:24): sigreturn — sysret নয়, iretq */
    /* ধাপ ২০খ (%gs:32 থেকে) */
    struct cpu_local *self;              /* %gs:32 — নিজের ঠিকানা (this_cl) */
    uint32_t index;                      /* কোর নম্বর (0 = BSP) */
    volatile uint32_t need_resched;      /* এই কোরে সময় ফুরিয়েছে / জাগানো হয়েছে */
    struct thread *idle;                 /* এই কোরের idle থ্রেড */
    struct thread *last;                 /* AP: শেষ যে থ্রেড চালিয়েছে (round-robin) */
    void *rsp0;                          /* এই কোরের TSS-এর rsp0 ঘর (unaligned, memcpy) */
    struct vmm_space *volatile space;    /* AP: এখন যে ঠিকানা-স্থান লোড (NULL = কার্নেল) */
    volatile uint64_t busy_ms, idle_ms;  /* ধাপ ২০গ: এই কোর কত ms কাজে, কত ms ফাঁকা (Settings > Performance) */
    volatile uint64_t wait_ms;           /* busy-র মধ্যে sched_relax-এ ঘুরে অপেক্ষা (ঘুম নয়, polling) */
    struct thread *switch_prev;          /* ধাপ ৩৪ঙ-২: switch_context-এর পরে যার on_cpu মুছতে হবে */
    uint64_t seen_gen;                   /* ধাপ ৩৪ঙ-২: AP idle — শেষ ফাঁকা খোঁজার সময়ের ready_gen */
    volatile uint64_t kicked;            /* ধাপ ৩৮ক: kick_idle_ap ডেকেছে, এখনো এসে দেখেনি (০ = না; না হলে timer_ticks + 1) */
};

extern void switch_context(uint64_t *save_rsp, uint64_t new_rsp);
extern char kthread_start[], user_thread_start[];

static struct cpu_local cpu0;
static int gs_ready;                         /* sched_init-এর পরে GS_BASE = cpu_local */
static spinlock_t sched_lock = SPINLOCK_INIT;
static struct cpu_local *cls[SMP_MAX_CPUS];  /* ধাপ ২০খ: সব কোরের cpu_local */
static int class_of(const struct thread *t);
static void kick_for(int cls_new);
static volatile uint8_t class_seen[SMP_MAX_CPUS];   /* ধাপ ৪১খ: কোরে এখন কোন শ্রেণির থ্রেড (switch_to লেখে; kick_for পড়ে) */
static unsigned ncls = 1;
static volatile int ap_sched;                /* AP-গুলো থ্রেড চালাতে পারে */
static volatile int smpk;                    /* ধাপ ৩৪ঙ-২: AP-তেই কার্নেলের কাজ (BKL); ০ = nosmpk */
/* ধাপ ৩৪ঙ-২: কোনো প্রোগ্রামের থ্রেড READY হলে বাড়ে। AP idle আগেরবার কিছু না পেয়ে থাকলে আর এটা না বদলালে
 * sched_lock না নিয়েই ঘুমায় — ফাঁকা কোরগুলো বারবার lock নিয়ে সারি বাঁধত (১৬ কোরে খুব ধীর)।
 * কোনো জায়গা বাড়াতে ভুলে গেলেও শুধু দেরি: CPU 0 নিজেই সেই থ্রেড তোলে। */
static volatile uint64_t ready_gen;
#define READY_BUMP() atomic_fetch_add64(&ready_gen, 1)

/* ধাপ ৩৪ঙ-২: Big Kernel Lock — একটা শব্দ (০ খালি, ১ ধরা), মালিক থ্রেড; থ্রেডের bkl_depth গভীরতা রাখে।
 * অপেক্ষা: প্রথমে অল্প ঘোরা, তারপর ঘুম (bkl_gen-এর wait queue) — অপেক্ষমাণ কোর অন্য কাজ বা hlt করে।
 * (প্রথম রূপ ছিল শুধু ঘোরা ticket lock — QEMU-তে ৪ কোরে smpstress ৩ গুণের বেশি ধীর হয়েছিল: ঘুরন্ত
 * কোর আসল মালিকের CPU-সময় খেয়ে নিত।) */
static volatile uint32_t bkl_word;
static volatile uint64_t bkl_gen;            /* প্রতি ছাড়ায় বাড়ে — ঘুমন্ত অপেক্ষমাণ জাগে */
static volatile uint32_t bkl_sleepers;
static struct thread *volatile bkl_owner;
#define BKL_SPIN 2000                        /* ঘুমানোর আগে এতবার pause (আসল পিসিতে কয়েক দশ µs) */
static int bkl_ready;                        /* sched_init-এর পরে (বুট থ্রেড ধরে আছে) */
static volatile uint64_t bkl_takes, bkl_waits, bkl_bad;
static struct vmm_space *volatile drop_req;  /* sched_release_space: যে কোরে এটা লোড, ছেড়ে দাও */

/* এই কোরের cpu_local (%gs:32 = self) */
static inline struct cpu_local *this_cl(void)
{
    struct cpu_local *c;
    if (!gs_ready) return &cpu0;
    __asm__ __volatile__("movq %%gs:32, %0" : "=r"(c));
    return c;
}

/* আগের single-CPU কোডের `current` এখন প্রতি কোরের */
#define CUR (this_cl()->current)
#define idle_thread (this_cl()->idle)

/* ধাপ ৩৭য: sched_lock-এর অপেক্ষার মাপ — spin_lock-এর মতোই (ticket), শুধু প্রথমবার না পেলে সময় গুনে
 * `kmon locks`-এ "sched" নামে জমা (lockstat_wait; ls_lock নিজের, sched_lock-এর ভেতরে নেওয়া নিরাপদ)।
 * না-ঘোরা দ্রুত পথে কিছু যোগ হয়নি। */
static void sl_note(uint64_t cyc)
{
    struct thread *w = gs_ready ? this_cl()->current : NULL;
    lockstat_wait("sched", cyc, w ? w->name : NULL, NULL);
}

static inline void sl_lock(spinlock_t *l)
{
    uint32_t me = atomic_fetch_add32(&l->next, 1);
    if (atomic_load32(&l->owner) != me) {
        uint64_t t0 = cpu_rdtsc();
        uint32_t spins = 0;
        while (atomic_load32(&l->owner) != me) {
            cpu_pause();
            if (++spins == SPIN_STUCK_LOOPS) spin_stuck_report(l, me);
        }
        compiler_barrier();
        sl_note(cpu_rdtsc() - t0);
        return;
    }
    compiler_barrier();
}

static inline uint64_t sl_lock_irqsave(spinlock_t *l)
{
    uint64_t f = cpu_irq_save();
    sl_lock(l);
    return f;
}

/* ধাপ ২০ক/২০খ: অন্য কোরের GS_BASE-এর জন্য struct cpu_local, সাথে সেই কোরের idle থ্রেড
 * (AP নিজে kmalloc করে না — BSP আগেই বানিয়ে রাখে) */
void *sched_new_cpu_local(void)
{
    struct cpu_local *c = (struct cpu_local *)kzalloc(sizeof(struct cpu_local));
    struct thread *t = (struct thread *)kzalloc(sizeof(struct thread));
    if (!c || !t) {
        kfree(c);
        kfree(t);
        return NULL;
    }
    c->self = c;
    t->tid = -1;
    sched_thread_fpu_setup(t);               /* ধাপ ৩২খ: idle-ও switch-এ save/restore হয় */
    strncpy(t->name, "idle", SCHED_NAME_MAX - 1);
    t->state = THREAD_RUNNING;
    t->on_cpu = 1;                           /* ধাপ ৩৪ঙ-২ */
    c->idle = t;
    c->current = t;
    return c;
}

static struct thread boot_thread;
static struct thread *all_threads;           /* বৃত্তাকার নয় — NULL-সমাপ্ত তালিকা */
static struct thread *dead_thread;           /* মুক্ত হওয়ার অপেক্ষায় (৩৪ঙ-২ থেকে তালিকা: dead_next) */
static size_t thread_count;
static int next_tid;
static int active;
static volatile unsigned slice_left;
static unsigned slice_ticks = SCHED_SLICE_MS;
static uint64_t switches;
static uint8_t fpu_initial[SCHED_FPU_AREA_MAX] ROZ_ALIGNED(64);
/* ধাপ ৩২খ: XSAVE/AVX */
static int use_xsave;                        /* 1 = xsave/xrstor (AVX-এর ওপরের অর্ধেকও) */
static uint32_t fpu_size = 512;              /* প্রতি থ্রেডের এলাকা (বাইট) */
static uint64_t xcr0_mask;                   /* চালু অংশ: বিট 0 x87, 1 SSE, 2 AVX */

/* ---------- FPU / SSE ---------- */

#ifdef __TINYC__
/* ধাপ ১১: TCC-র assembler fxsave64/fxrstor64 চেনে না — একই নির্দেশ বাইটে
 * (REX.W 0F AE /0 আর /1, ঠিকানা rdi-তে) */
static inline void fxsave(uint8_t *area)
{
    __asm__ __volatile__(".byte 0x48, 0x0f, 0xae, 0x07" : : "D"(area) : "memory");
}

static inline void fxrstor(const uint8_t *area)
{
    __asm__ __volatile__(".byte 0x48, 0x0f, 0xae, 0x0f" : : "D"(area) : "memory");
}
#else
static inline void fxsave(uint8_t *area)
{
    __asm__ __volatile__("fxsave64 (%0)" : : "r"(area) : "memory");
}

static inline void fxrstor(const uint8_t *area)
{
    __asm__ __volatile__("fxrstor64 (%0)" : : "r"(area) : "memory");
}
#endif

/* ধাপ ৩২খ: XSAVE — TCC-র জন্যও বাইটে: xsave64 (%rdi) = REX.W 0F AE /4, xrstor64 (%rdi) = /5,
 * xsetbv = 0F 01 D1। EDX:EAX = সব বিট (XCR0-তে যা চালু তাই রাখে/ফেরায়)। */
static inline void xsave64(uint8_t *area)
{
    __asm__ __volatile__(".byte 0x48, 0x0f, 0xae, 0x27" : : "D"(area), "a"(0xFFFFFFFFu), "d"(0xFFFFFFFFu) : "memory");
}

static inline void xrstor64(const uint8_t *area)
{
    __asm__ __volatile__(".byte 0x48, 0x0f, 0xae, 0x2f" : : "D"(area), "a"(0xFFFFFFFFu), "d"(0xFFFFFFFFu) : "memory");
}

static inline void xsetbv0(uint64_t v)
{
    __asm__ __volatile__(".byte 0x0f, 0x01, 0xd1" : : "c"(0), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)) : "memory");
}

static inline void fpu_save(uint8_t *area)
{
    if (use_xsave) xsave64(area);
    else fxsave(area);
}

static inline void fpu_restore(const uint8_t *area)
{
    if (use_xsave) xrstor64(area);
    else fxrstor(area);
}

static void write_cr0(uint64_t v) { __asm__ __volatile__("mov %0, %%cr0" : : "r"(v) : "memory"); }
static void write_cr4(uint64_t v) { __asm__ __volatile__("mov %0, %%cr4" : : "r"(v) : "memory"); }

/* ধাপ ৩২খ: এই কোরে XSAVE চালু (CR4.OSXSAVE + XCR0) — BSP fpu_init-এ ঠিক করে, AP একই মান বসায়।
 * CR4.OSXSAVE চালু হলে CPUID-এর OSXSAVE বিট দেখে ইউজার প্রোগ্রাম (FFmpeg ...) AVX ব্যবহার করে। */
void sched_fpu_cpu_init(void)
{
    if (!use_xsave) return;
    write_cr4(cpu_read_cr4() | CR4_OSXSAVE);
    xsetbv0(xcr0_mask);
}

/* BSP: CPU-তে XSAVE আর AVX আছে কিনা; থাকলে XCR0 = x87|SSE|AVX, এলাকার মাপ CPUID 0xD থেকে।
 * AVX-512 (opmask/ZMM) ইচ্ছে করে চালু নয় — এলাকা ২.৫ KB হয়ে যেত; প্রোগ্রাম XGETBV দেখে তা
 * বুঝে নেয় (AVX2 পর্যন্ত চলে)। cmdline "noxsave" = আগের মতো শুধু fxsave। */
static void xsave_probe(void)
{
    uint32_t a, b, c, d;
    __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    if (!(c & (1u << 26)) || kernel_cmdline_has("noxsave")) return;      /* XSAVE নেই */
    xcr0_mask = 0x3;                                                       /* x87 | SSE */
    if (c & (1u << 28)) xcr0_mask |= 0x4;                                  /* AVX (YMM-এর ওপরের অর্ধেক) */
    use_xsave = 1;
    sched_fpu_cpu_init();
    __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0xD), "c"(0));
    if (b < 576 || b > SCHED_FPU_AREA_MAX) {                               /* অদ্ভুত মাপ — fxsave-এ ফেরা */
        xsetbv0(0x3);
        write_cr4(cpu_read_cr4() & ~CR4_OSXSAVE);
        use_xsave = 0;
        xcr0_mask = 0;
        kprintf("[fpu] XSAVE area %u bytes - too big, using fxsave\n", b);
        return;
    }
    fpu_size = (b + 63) & ~63u;
}

/* কার্নেল নিজে SSE ব্যবহার করে না (-mgeneral-regs-only); ইউজার প্রোগ্রামের জন্য চালু */
static void fpu_init(void)
{
    uint32_t mxcsr = 0x1F80;                 /* সব এক্সেপশন masked, round-to-nearest */
    uint64_t cr0 = cpu_read_cr0();

    cr0 &= ~(CR0_EM | CR0_TS);
    cr0 |= CR0_MP;
    cr0 |= 1ULL << 16;                       /* ধাপ ৩৪ঙ-৬: WP — কার্নেলও শুধু-পড়া ইউজার পেজে লিখতে পারে না (COW) */
    write_cr0(cr0);
    write_cr4(cpu_read_cr4() | CR4_OSFXSR | CR4_OSXMMEXCPT);
    xsave_probe();                           /* ধাপ ৩২খ */
    __asm__ __volatile__("fninit" : : : "memory");
    __asm__ __volatile__("ldmxcsr %0" : : "m"(mxcsr));
    memset(fpu_initial, 0, sizeof(fpu_initial));
    fpu_save(fpu_initial);
    if (use_xsave) kprintf("[fpu] XSAVE on: %s, %u bytes per thread\n", (xcr0_mask & 4) ? "x87+SSE+AVX" : "x87+SSE", fpu_size);
}

const uint8_t *sched_fpu_initial_state(void) { return fpu_initial; }
uint32_t sched_fpu_size(void) { return fpu_size; }
int sched_fpu_xsave(void) { return use_xsave; }
uint64_t sched_fpu_xcr0(void) { return xcr0_mask; }

/* থ্রেডের fpu = fpu_buf-এর ভেতরের ৬৪-বাইট-সারিবদ্ধ ঠিকানা, শুরুর অবস্থা দিয়ে */
void sched_thread_fpu_setup(struct thread *t)
{
    t->fpu = (uint8_t *)(((uintptr_t)t->fpu_buf + 63) & ~(uintptr_t)63);
    memcpy(t->fpu, fpu_initial, fpu_size);
}

/* বাইরের (ইউজারের sigreturn) এলাকা xrstor/fxrstor-এর উপযোগী করা: MXCSR-এর সংরক্ষিত বিট,
 * xsave header (XSTATE_BV শুধু চালু অংশ, XCOMP_BV = 0 মানে standard বিন্যাস, বাকি সংরক্ষিত = 0) */
void sched_fpu_sanitize(uint8_t *area)
{
    uint64_t bv;
    *(uint32_t *)(area + 24) &= 0xFFBF;
    if (!use_xsave) return;
    memcpy(&bv, area + 512, 8);
    bv &= xcr0_mask;
    memcpy(area + 512, &bv, 8);
    memset(area + 520, 0, 56);
}

void sched_fpu_save_current(void)
{
    if (CUR) {
        fpu_save(CUR->fpu);
    }
}

void sched_fpu_load(const uint8_t *state)
{
    if (CUR && state != CUR->fpu) {
        memcpy(CUR->fpu, state, fpu_size);
    }
    fpu_restore(CUR ? CUR->fpu : state);
}

void sched_set_fs_base(uint64_t base)
{
    if (CUR) {
        CUR->fs_base = base;
    }
    cpu_wrmsr(MSR_FS_BASE, base);
}

/* ---------- ধাপ ৩৪ঙ-২: Big Kernel Lock ---------- */

/* সত্যিকারের নেওয়া। অপেক্ষার সময় ইন্টারাপ্ট চালু (TLB shootdown/resched-এর IPI যেন আটকে না থাকে);
 * নেওয়ার পরে আগের IF অবস্থায় ফেরে। ইন্টারাপ্ট হ্যান্ডলার থেকে কখনো নয়। */
static uint64_t bkl_t0;                       /* ধাপ ৩৭ফ: BKL কখন নেওয়া (TSC) — ধরা অবস্থায়ই পড়া/লেখা */

static int bkl_try(struct thread *me)
{
    if (atomic_load32(&bkl_word) == 0 && atomic_cmpxchg32(&bkl_word, 0, 1) == 0) {
        bkl_owner = me;
        bkl_takes++;
        bkl_t0 = cpu_rdtsc();                    /* ৩৭ফ */
        return 1;
    }
    return 0;
}

/* সত্যিকারের নেওয়া। ইন্টারাপ্ট হ্যান্ডলার থেকে কখনো নয়। অপেক্ষার সময় ইন্টারাপ্ট চালু (TLB shootdown/
 * resched-এর IPI যেন আটকে না থাকে); নেওয়ার পরে আগের IF অবস্থায় ফেরে। ঘুমানো যায় না এমন জায়গায়
 * (বুট, idle) শুধু ঘোরে। */
static void bkl_phys_lock(struct thread *me)
{
    uint64_t f, w0;
    uint32_t spins = 0;
    char own[24];
    if (bkl_try(me)) return;
    w0 = cpu_rdtsc();                            /* ধাপ ৩৭ফ: অপেক্ষার শুরু */
    {                                            /* ধাপ ৩৭ব: এখন কার হাতে (নামের কপি — পরে বদলাতে পারে) */
        struct thread *o = bkl_owner;
        int i = 0;
        if (o) for (; i < (int)sizeof(own) - 1 && o->name[i]; i++) own[i] = o->name[i];
        own[i] = 0;
    }
    f = cpu_irq_save();
    bkl_waits++;
    for (;;) {
        unsigned i;
        cpu_sti();
        for (i = 0; i < BKL_SPIN; i++) {
            cpu_pause();
            if (bkl_try(me)) {
                cpu_irq_restore(f);
                lockstat_wait("BKL", cpu_rdtsc() - w0, me ? me->name : NULL, own);   /* ৩৭ফ/৩৭ব */
                return;
            }
        }
        spins += BKL_SPIN;
        if (spins >= (SPIN_STUCK_LOOPS >> 2)) {               /* খুব লম্বা (মিনিট খানেক) — জানানো */
            spin_stuck_report(NULL, bkl_owner ? (uint32_t)bkl_owner->tid : 0);
            spins = 0;
        }
        if (active && me && me != this_cl()->idle) {
            /* ঘুম: bkl_gen দেখা → আবার চেষ্টা → না হলে ঘুম (ছাড়ার সময় gen বাড়ে, তাই সংকেত হারায় না)।
             * ঘুমের মধ্যে schedule() যেন আবার BKL না চায় — গভীরতা সরিয়ে রাখা */
            int saved = me->bkl_depth;
            uint64_t seen = bkl_gen;
            atomic_fetch_add32(&bkl_sleepers, 1);
            if (bkl_try(me)) {
                atomic_fetch_add32(&bkl_sleepers, (uint32_t)-1);
                cpu_irq_restore(f);
                lockstat_wait("BKL", cpu_rdtsc() - w0, me ? me->name : NULL, own);   /* ৩৭ফ/৩৭ব */
                return;
            }
            me->bkl_depth = 0;
            sched_wq_wait(&bkl_gen, seen, 10);
            me->bkl_depth = saved;
            atomic_fetch_add32(&bkl_sleepers, (uint32_t)-1);
        }
    }
}

static void wake_bkl_sleepers_locked(void);

/* locked = sched_lock ধরা (switch_to থেকে) — তখন wq_wake নয় (সেটা নিজে sched_lock নেয়) */
static void bkl_phys_unlock(struct thread *me, int locked)
{
    if (bkl_owner != me) bkl_bad++;          /* হওয়ার কথা নয় — kmon cpus-এ দেখা যায় */
    else lockstat_bkl_hold(!me ? 0 : !me->proc ? 0 : me->bkl_sys ? me->bkl_sys : LOCKSTAT_NSYS - 1,   /* ৩৭ফ/৩৭ব */
                           cpu_rdtsc() - bkl_t0, me ? me->name : NULL);   /* এখনো ধরা; শেষ ঘর = নতুন প্রসেস */
    bkl_owner = NULL;
    compiler_barrier();
    atomic_store32(&bkl_word, 0);
    if (locked) {
        atomic_fetch_add64(&bkl_gen, 1);
        if (bkl_sleepers) wake_bkl_sleepers_locked();
    } else if (atomic_load32(&bkl_sleepers)) {
        sched_wq_wake(&bkl_gen);             /* gen বাড়ায়; ঘুমন্ত থাকলে জাগায় */
    } else {
        /* ধাপ ৩৭য: BKL-এর কেউ ঘুমিয়ে নেই — শুধু gen বাড়ানো। আগে প্রতিটা BKL ছাড়ায় sched_wq_wake, আর অন্য যেকোনো
         * wq-তে কেউ ঘুমালেই (usbd প্রায় সবসময়) সেটা sched_lock নিয়ে পুরো থ্রেড-তালিকা ঘুরত। হারানো নয়: ঘুমাতে
         * যাওয়া পক্ষ আগে bkl_sleepers বাড়ায় (lock xadd) তারপর bkl_try করে; এখানে word = 0 আর gen++ (lock xadd)
         * হয়ে তবে bkl_sleepers পড়া — শূন্য দেখলে ওই পক্ষের bkl_try খালি BKL দেখবেই; আর তার আগের দেখা gen
         * এখন বদলে গেছে, তাই sched_wq_wait ঘুমায় না */
        atomic_fetch_add64(&bkl_gen, 1);
    }
}

void sched_bkl_enter(void)
{
    struct thread *me;
    if (!bkl_ready) return;
    me = CUR;
    if (!me) return;
    if (me->bkl_depth++ == 0) bkl_phys_lock(me);
}

void sched_bkl_exit(void)
{
    struct thread *me;
    if (!bkl_ready) return;
    me = CUR;
    if (!me || me->bkl_depth == 0) return;
    if (--me->bkl_depth == 0) bkl_phys_unlock(me, 0);
}

/* ইউজারে ফেরার আগে: পুরো ছেড়ে দেওয়া */
static void bkl_drop_all(void)
{
    struct thread *me = CUR;
    if (!bkl_ready || !me || me->bkl_depth == 0) return;
    me->bkl_depth = 0;
    bkl_phys_unlock(me, 0);
}

/* চলার মুখে (ঘুম থেকে ফিরে / প্রথমবার) — গভীরতা থাকলে আবার নেওয়া */
static void bkl_reacquire(void)
{
    struct thread *me = CUR;
    if (bkl_ready && me && me->bkl_depth > 0 && bkl_owner != me) bkl_phys_lock(me);
}

/* ধাপ ৪১গ: অনেক পাতার কাজ (fork-এর কপি, প্রসেসের মেমরি ফেরত) BKL ছাড়া — নইলে ততক্ষণ সারা OS-এর শব্দ, মাউস আর
 * অন্য প্রোগ্রামের syscall দাঁড়িয়ে থাকে */
int sched_bkl_release(void)
{
    struct thread *me = CUR;
    int depth;
    if (!bkl_ready || !me || me->bkl_depth == 0) return 0;
    depth = me->bkl_depth;
    bkl_drop_all();
    return depth;
}

void sched_bkl_restore(int depth)
{
    struct thread *me = CUR;
    if (depth <= 0 || !me) return;
    sched_bkl_enter();
    me->bkl_depth = depth;
}

int sched_bkl_held(void) { return bkl_ready && CUR && CUR->bkl_depth > 0 && bkl_owner == CUR; }
struct thread *sched_bkl_owner(void) { return bkl_owner; }
int sched_smp_kernel(void) { return smpk; }

uint64_t sched_bkl_stats(uint64_t *contended)
{
    if (contended) *contended = bkl_waits + (bkl_bad << 48);   /* bad হওয়ার কথা নয়; থাকলে বড় সংখ্যা */
    return bkl_takes;
}

/* ---------- তালিকা ---------- */

static void list_add(struct thread *t)          /* sched_lock-এর ভেতরে */
{
    struct thread **pp = &all_threads;
    while (*pp) {
        pp = &(*pp)->next;
    }
    t->next = NULL;
    *pp = t;
    thread_count++;
}

static void list_remove(struct thread *t)
{
    struct thread **pp = &all_threads;
    while (*pp && *pp != t) {
        pp = &(*pp)->next;
    }
    if (*pp) {
        *pp = t->next;
        thread_count--;
    }
}

size_t sched_thread_count(void) { return thread_count; }
uint64_t sched_switch_count(void) { return switches; }

struct thread *sched_thread_at(size_t index)
{
    uint64_t f = sl_lock_irqsave(&sched_lock);
    struct thread *t = all_threads;
    while (t && index--) {
        t = t->next;
    }
    spin_unlock_irqrestore(&sched_lock, f);
    return t;
}

const char *sched_state_name(enum thread_state s)
{
    switch (s) {
    case THREAD_READY:    return "ready";
    case THREAD_RUNNING:  return "running";
    case THREAD_SLEEPING: return "sleeping";
    case THREAD_BLOCKED:  return "blocked";
    case THREAD_DEAD:     return "dead";
    }
    return "?";
}

/* ---------- থ্রেড তৈরি ---------- */

static struct thread *alloc_thread(const char *name)
{
    struct thread *t = (struct thread *)kmalloc(sizeof(*t));
    if (!t) {
        return NULL;
    }
    memset(t, 0, sizeof(*t));
    t->kstack = kmalloc(SCHED_KSTACK_SIZE);
    if (!t->kstack) {
        kfree(t);
        return NULL;
    }
    t->kstack_size = SCHED_KSTACK_SIZE;
    t->tid = next_tid++;
    strncpy(t->name, name, SCHED_NAME_MAX - 1);
    sched_thread_fpu_setup(t);               /* ধাপ ৩২খ: সারিবদ্ধ এলাকা + শুরুর অবস্থা */
    t->state = THREAD_BLOCKED;               /* sched_start_thread() না দেওয়া পর্যন্ত */
    return t;
}

static uint64_t kstack_top(const struct thread *t)
{
    return ((uint64_t)(uintptr_t)t->kstack + t->kstack_size) & ~15ULL;
}

/* switch_context যেভাবে তোলে: r15 r14 r13 r12 rbx rbp ret (নিচ থেকে ওপরে) */
static void prepare_stack(struct thread *t, uint64_t top, void *entry, uint64_t rbx, uint64_t r12)
{
    uint64_t *sp = (uint64_t *)(uintptr_t)top;
    *--sp = (uint64_t)(uintptr_t)entry;      /* ret */
    *--sp = 0;                               /* rbp */
    *--sp = rbx;
    *--sp = r12;
    *--sp = 0;                               /* r13 */
    *--sp = 0;                               /* r14 */
    *--sp = 0;                               /* r15 */
    t->ksp = (uint64_t)(uintptr_t)sp;
}

struct thread *sched_create_kthread(const char *name, kthread_fn_t fn, void *arg)
{
    struct thread *t = alloc_thread(name);
    uint64_t flags;

    if (!t) {
        return NULL;
    }
    /* `ret`-এর পরে rsp 16-এর গুণিতক হতে হবে (তারপর `call` ABI মেনে চলে) */
    prepare_stack(t, kstack_top(t) - 16, kthread_start,
                  (uint64_t)(uintptr_t)fn, (uint64_t)(uintptr_t)arg);
    t->bkl_depth = 1;                        /* ধাপ ৩৪ঙ-২: কার্নেল থ্রেড সবসময় BKL ধরে চলে (idle বাদে) */
    flags = sl_lock_irqsave(&sched_lock);
    list_add(t);
    t->state = THREAD_READY;
    spin_unlock_irqrestore(&sched_lock, flags);
    return t;
}

struct thread *sched_create_user_thread(const char *name, struct process *proc,
                                        const struct interrupt_frame *frame,
                                        const uint8_t *fpu_state)
{
    struct thread *t = alloc_thread(name);
    struct interrupt_frame *kf;
    uint64_t flags;

    if (!t) {
        return NULL;
    }
    t->proc = proc;
    if (fpu_state) {
        memcpy(t->fpu, fpu_state, fpu_size);
    }
    /* ফ্রেম ঠিক সেখানে, যেখানে CPU/syscall_entry ইউজার থেকে ঢোকার সময় রাখে */
    kf = (struct interrupt_frame *)(uintptr_t)(kstack_top(t) - sizeof(*kf));
    memcpy(kf, frame, sizeof(*kf));
    prepare_stack(t, (uint64_t)(uintptr_t)kf, user_thread_start, (uint64_t)(uintptr_t)kf, 0);
    t->resume_any = 1;                       /* ধাপ ২০খ: প্রথমবার সরাসরি ইউজারে — যেকোনো কোরে */
    flags = sl_lock_irqsave(&sched_lock);
    list_add(t);
    spin_unlock_irqrestore(&sched_lock, flags);
    return t;
}

static void kick_idle_ap(void);

void sched_start_thread(struct thread *t)
{
    uint64_t flags = sl_lock_irqsave(&sched_lock);
    int kick = 0;
    if (t->state == THREAD_BLOCKED) {
        t->state = THREAD_READY;
        kick = t->resume_any;
        READY_BUMP();
    }
    spin_unlock_irqrestore(&sched_lock, flags);
    if (kick) kick_idle_ap();                /* ধাপ ২০খ: ফাঁকা কোর থাকলে সেখানে শুরু */
}

/* ---------- শিডিউলিং ---------- */

/* ধাপ ৩৪ঙ-২: যেকোনো কোরে, তবে BKL ধরা অবস্থায় (proc_free) আর sched_lock ছাড়া। শেষ হওয়া থ্রেড
 * তালিকায় ওঠে schedule()-এর ভেতরে (sched_lock ধরে) — তাই একাধিক কোরে একসাথে শেষ হলেও হারায় না;
 * যার স্ট্যাক এখনো কোনো কোর ছাড়েনি (on_cpu) তাকে পরের বারের জন্য রাখা। */
static void reap_dead(void)
{
    struct thread *t, **pp, *list = NULL;
    uint64_t f;
    if (!dead_thread || !CUR || CUR->bkl_depth == 0) {
        return;
    }
    f = sl_lock_irqsave(&sched_lock);
    pp = &dead_thread;
    while ((t = *pp) != NULL) {
        if (!t->on_cpu && t != CUR) {
            *pp = t->dead_next;
            list_remove(t);
            t->dead_next = list;
            list = t;
        } else {
            pp = &t->dead_next;
        }
    }
    spin_unlock_irqrestore(&sched_lock, f);
    while ((t = list) != NULL) {
        list = t->dead_next;
        if (t->proc && t->proc->thread == t) {
            t->proc->thread = NULL;
            if (t->proc->state == PROC_ZOMBIE && t->proc->autoreap) {
                proc_free(t->proc);              /* কেউ wait করবে না */
            }
        }
        kfree(t->kstack);
        kfree(t);
    }
}

/* ধাপ ৩৭প: অগ্রাধিকার — 0 উঁচু (কার্নেল থ্রেড, ডেস্কটপ, শব্দ), 1 সাধারণ, 2 নিচু (কম্পাইল)। একই শ্রেণিতে
 * আগের মতো round-robin। কেউ STARVE_MS ধরে READY থেকেও না চললে এবার সে আগে (কেউ চিরকাল আটকে থাকে না;
 * starve গোনে CPU 0-র টিক — sched_tick)। বাছাই বারবার হয় (প্রতি ঘুম/জাগা), তাই বাছাই গুনলে নিচুরাও প্রায়
 * সমান পেত — সময় গোনা হয়। একই শ্রেণিতে যে বেশিক্ষণ অপেক্ষায় সে আগে (সমান হলে CUR-এর পরের প্রথমজন — আগের
 * round-robin); না হলে উঁচু শ্রেণির কেউ (netd) চলার পরে সবসময় তালিকায় তার পরের জনই পেত। */
#define STARVE_MS 100
#define STARVE_TIE 10                    /* এর কম তফাতে (ms) আগের মতো CUR-এর পরের জন — pipe-এর জুটি দ্রুত পায় */
static int class_of(const struct thread *t)      /* ধাপ ৪১খ: থ্রেডের নিজেরটা থাকলে সেটা, না হলে প্রসেসের */
{
    if (t->own_nice) return t->nice < 0 ? 0 : t->nice == 0 ? 1 : 2;
    return proc_prio_class(t->proc);
}

static int prio_of(const struct thread *t)
{
    if (t->starve >= STARVE_MS) return -1;
    return class_of(t);
}

static void starve_mark(struct thread *best, int (*ok)(struct thread *, int), int arg)
{
    (void)ok; (void)arg;
    best->starve = 0;
}

static int ok_cpu0(struct thread *t, int pass)
{
    return t != idle_thread && t->state == THREAD_READY && (!t->on_cpu || t == CUR) &&
           (pass || !t->resume_any || !ap_sched);
}

/* CPU 0-র পছন্দ (sched_lock-এর ভেতরে): আগে যেগুলো শুধু CPU 0 চালাতে পারে (কার্নেলে
 * থেমে আছে, resume_any = 0), তারপর বাকি READY — round-robin
 * ধাপ ৩৭প: প্রতি ধাপে সবচেয়ে উঁচু শ্রেণির, তার মধ্যে সবচেয়ে বেশি অপেক্ষার (CUR-এর পর থেকে খুঁজে)।
 * আগে: প্রথম যে READY পাওয়া যেত সেটাই */
static struct thread *pick_next(void)
{
    int pass;
    for (pass = 0; pass < 2; pass++) {
        struct thread *t = CUR ? CUR->next : NULL, *best = NULL;
        int bp = 99;
        size_t n;
        for (n = 0; n < thread_count; n++) {
            if (!t) {
                t = all_threads;
            }
            if (ok_cpu0(t, pass)) {
                int p = prio_of(t);
                if (p < bp || (p == bp && t->starve / STARVE_TIE > best->starve / STARVE_TIE)) { best = t; bp = p; }
            }
            t = t->next;
        }
        if (best) {
            starve_mark(best, ok_cpu0, pass);
            return best;
        }
    }
    if (CUR && CUR->state == THREAD_RUNNING) {
        return CUR;
    }
    return idle_thread;
}

static int ok_ap(struct thread *t, int unused)
{
    (void)unused;
    return t->state == THREAD_READY && t->proc && (t->resume_any || smpk) && !t->on_cpu;
}

/* AP-র পছন্দ: শুধু resume_any (ইউজারে ফেরার মুখে থামা) READY থ্রেড
 * ধাপ ৩৭প: সবচেয়ে উঁচু শ্রেণির (একই শ্রেণিতে আগের মতো ঘুরে ঘুরে); আগে প্রথম যেটা মিলত */
static int ap_more;                          /* ধাপ ৪১খ: শেষ pick_ap-এর পরে আরও কেউ অপেক্ষায় (sched_lock ধরে) */
static struct thread *pick_ap(struct thread *after)
{
    int found = 0;
    static unsigned rr;                      /* round-robin শুরুর জায়গা (পুরোনো পয়েন্টার রাখা নিরাপদ নয়) */
    struct thread *t = all_threads, *best = NULL;
    size_t n, skip = thread_count ? (rr++) % thread_count : 0;
    int bp = 99;
    (void)after;
    while (t && skip--) t = t->next;
    for (n = 0; n < thread_count; n++) {
        if (!t) {
            t = all_threads;
        }
        /* ধাপ ৩৪ঙ-২: smpk-এ কার্নেলের মাঝে থামা প্রোগ্রামের থ্রেডও (BKL আবার নিয়ে চলবে); কার্নেল থ্রেড
         * CPU 0-তেই। on_cpu = আগের কোর এখনো এর স্ট্যাকে (অবস্থা বদলেছে, switch বাকি) */
        if (ok_ap(t, 0)) {
            int p = prio_of(t);
            found++;
            if (p < bp || (p == bp && t->starve / STARVE_TIE > best->starve / STARVE_TIE)) { best = t; bp = p; }
        }
        t = t->next;
    }
    ap_more = found > 1;
    if (best) starve_mark(best, ok_ap, 0);
    return best;
}

static uint64_t kernel_cr3(void) { return vmm_kernel_space()->pml4_phys; }

/* prev থেকে next-এ (এই কোরে)। sched_lock ধরা অবস্থায় ডাকা; ফেরার সময়ও lock ধরা
 * (যে কোর আমাদের আবার চালাল সে ধরে রেখেছে) — ডাকা জায়গা ছাড়ে। */
static void finish_prev(void)
{
    struct cpu_local *c = this_cl();
    if (c->switch_prev) {
        c->switch_prev->on_cpu = 0;          /* ধাপ ৩৪ঙ-২: এর স্ট্যাক এখন সংরক্ষিত — অন্য কোর তুলতে পারে */
        if (c->switch_prev->state == THREAD_READY && c->switch_prev->proc) READY_BUMP();
        c->switch_prev = NULL;
    }
}

static void switch_to(struct thread *prev, struct thread *next)
{
    struct cpu_local *cl = this_cl();
    next->state = THREAD_RUNNING;
    next->resume_any = 0;
    next->cpu = (int)cl->index;
    next->on_cpu = 1;                        /* ধাপ ৩৪ঙ-২ */
    class_seen[cl->index] = next == cl->idle ? 0 : (uint8_t)class_of(next);   /* ধাপ ৪১খ */
    cl->switch_prev = prev;
    switches++;

    fpu_save(prev->fpu);
    cl->current = next;
    if (next->kstack) {
        uint64_t top = kstack_top(next);
        cl->kernel_rsp = top;
        if (cl->index == 0) tss_set_kernel_stack(top);
        else memcpy(cl->rsp0, &top, sizeof(top));
    }
    if (cl->index == 0) {
        if (next->proc && next->proc->space && vmm_current_space() != next->proc->space) {
            vmm_switch(next->proc->space);
        }
    } else {
        uint64_t want = next->proc && next->proc->space ? next->proc->space->pml4_phys : kernel_cr3();
        cl->space = next->proc ? next->proc->space : NULL;
        if (cpu_read_cr3() != want) {
            __asm__ __volatile__("mov %0, %%cr3" : : "r"(want) : "memory");
        }
    }
    if (next->proc) {
        cpu_wrmsr(MSR_FS_BASE, next->fs_base);
    }
    fpu_restore(next->fpu);

    /* ধাপ ৩৪ঙ-২: ঘুমাতে যাওয়া থ্রেডের BKL ছাড়া (গভীরতা থাকে — আবার চলার মুখে নেয়) */
    if (bkl_ready && prev->bkl_depth > 0 && bkl_owner == prev) bkl_phys_unlock(prev, 1);

    switch_context(&prev->ksp, next->ksp);
    finish_prev();                           /* এখন prev হিসেবে চলছি (হয়তো অন্য কোরে); sched_lock ধরা */
}

/* নতুন থ্রেডের প্রথম নির্দেশ (context_switch.S): আগের থ্রেডের কোর যে lock ধরে রেখেছিল */
void sched_finish_switch(void)
{
    finish_prev();                           /* ধাপ ৩৪ঙ-২ */
    spin_unlock(&sched_lock);
    bkl_reacquire();                         /* কার্নেল থ্রেড: প্রথমবার চলার আগে BKL */
}

/* ফাঁকা কোনো AP-কে জাগানো (resume_any থ্রেড READY হয়েছে) */
static void kick_idle_ap(void)
{
    /* ধাপ ২০গ: পালা করে — আগে সবসময় প্রথম ফাঁকা কোর (CPU 1) জাগত, তাতে কাজ এক কোরে জমত */
    static unsigned kick_rr;
    unsigned k, n, me = this_cl()->index;    /* ধাপ ৪১খ: নিজেকে নয় — ফাঁকা কোর নিজেই এখনই তালিকা দেখছে/দেখবে */
    uint64_t now;
    if (!ap_sched || ncls < 2) return;
    n = ncls - 1;
    /* ধাপ ৩৮ক: একটা ফাঁকা কোরকে আগেই ডাকা হয়েছে আর সে এখনো এসে দেখেনি — আরেকজনকে নয়। আগে প্রতিটা জাগানোয়
     * (pipe-এ সেকেন্ডে লাখ বার) নতুন কোর ডাকা হতো, সবাই এসে sched_lock-এর লাইনে দাঁড়াত (`-j 1`-এ একটা প্রসেসেই
     * "cores" ৮.৬)। ২ ms-এর বেশি পুরোনো ডাক গোনা হয় না (IPI হারালেও আটকে থাকা নয়)। */
    now = timer_ticks();
    for (k = 1; k <= n; k++) {
        uint64_t kk;
        if (!cls[k] || k == me) continue;
        kk = cls[k]->kicked;
        if (kk && kk + 2 >= now + 1 && cls[k]->current == cls[k]->idle) return;
    }
    for (k = 0; k < n; k++) {
        unsigned i = 1 + (kick_rr + k) % n;
        if (i != me && cls[i] && cls[i]->current == cls[i]->idle) {
            cls[i]->kicked = now + 1;            /* ৩৮ক: IPI-র আগে — কোর এসে মুছবে */
            if (smp_send_resched(i) == 0) {
                kick_rr = i % n;                 /* পরের বার এর পরের কোর থেকে খোঁজা */
                return;
            }
            cls[i]->kicked = 0;
        }
    }
}

/* ধাপ ৪১খ: এইমাত্র জাগা থ্রেডের (শ্রেণি cls_new) জন্য কোর। ফাঁকা কোর থাকলে আগের মতো সেটা। না থাকলে — সব কোর
 * ব্যস্ত — যে কোরে এর চেয়ে নিচু শ্রেণির থ্রেড চলছে তাকে থামতে বলা; আগে জাগা শব্দের থ্রেডও কারও ১০ ms-এর ভাগ
 * শেষ হওয়া পর্যন্ত বসে থাকত। একই শ্রেণির কাউকে থামানো হয় না। */
static void kick_for(int cls_new)
{
    static unsigned rr;
    unsigned k, i, best = 0;
    int bc = cls_new, any_idle = 0;
    if (!ap_sched || ncls < 2) return;
    for (k = 1; k < ncls; k++) if (cls[k] && cls[k]->current == cls[k]->idle) any_idle = 1;
    if (any_idle) {
        kick_idle_ap();
        return;
    }
    if (cls_new >= 2) return;
    rr++;
    for (k = 0; k + 1 < ncls; k++) {
        i = 1 + (rr + k) % (ncls - 1);
        if (!cls[i] || cls[i]->need_resched) continue;
        if (class_seen[i] > bc) { bc = class_seen[i]; best = i; }   /* lock ছাড়া: পুরোনো হলে শুধু একটা বাড়তি পালা-বদল */
    }
    if (best) smp_send_resched(best);
    else if (class_seen[0] > cls_new) {
        if (sched_this_cpu() == 0) cpu0.need_resched = 1;
        else smp_send_resched(0);
    }
}

/* ধাপ ৩৪ঙ-৬: schedule ইন্টারাপ্ট চালু অবস্থায় এলে (হওয়ার কথা নয়) গোনা আর প্রথম ডাকার ঠিকানা — kmon cpus।
 * ৩৪ঙ-৫-এ ডিভাইসের ইন্টারাপ্ট AP-তেও আসে, তাদের ISR sched_lock নেয়: IF = 1-এ sched_lock ধরা অবস্থায় সেই
 * কোরে ইন্টারাপ্ট এলে নিজের সাথেই আটকে যেত (QEMU-তে ধরা পড়েছে)। তাই এখন প্রবেশেই IF = 0 করা হয়। */
static volatile uint64_t sched_if_on, sched_if_on_ip;

uint64_t sched_irq_on_entries(uint64_t *first_ip)
{
    if (first_ip) *first_ip = sched_if_on_ip;
    return sched_if_on;
}

/* resume_any: থামার জায়গাটা "ইউজারে ফেরার মুখে" (sched_return_to_user) — যেকোনো কোরে চলতে পারে */
static void schedule_ex(int resume_any)
{
    struct thread *prev, *next;
    struct cpu_local *cl;

    if (!active) {
        return;
    }
    {
        uint64_t rf;
        __asm__ __volatile__("pushfq; popq %0" : "=r"(rf));
        if (rf & 0x200) {
            if (!sched_if_on++) sched_if_on_ip = (uint64_t)(uintptr_t)__builtin_return_address(0);
            cpu_cli();
        }
    }
    cl = this_cl();
    if (resume_any && cl->index == 0 && cl->current->proc && ap_sched) {
        kick_idle_ap();                      /* ফাঁকা AP এসে এটা তুলে নিতে পারে (lock-এর অপেক্ষায় থাকবে) */
    }
    sl_lock(&sched_lock);
    prev = cl->current;
    cl->need_resched = 0;
    if (cl->index == 0) slice_left = slice_ticks;
    if (prev->state == THREAD_RUNNING) {
        prev->state = THREAD_READY;
        prev->resume_any = resume_any && prev->proc;
        if (prev->proc) READY_BUMP();
    } else if (prev->state == THREAD_DEAD && prev != cl->idle) {
        prev->dead_next = dead_thread;       /* ধাপ ৩৪ঙ-২: sched_lock ধরে তালিকায় — স্ট্যাক ছাড়ার পরে মুক্ত */
        dead_thread = prev;
    }
    next = cl->index == 0 ? pick_next() : pick_ap(cl->last);
    if (!next) next = prev->state == THREAD_READY && prev != cl->idle ? prev : cl->idle;
    if (next == prev) {
        prev->state = THREAD_RUNNING;
        prev->resume_any = 0;
        spin_unlock(&sched_lock);
        return;
    }
    if (cl->index != 0 && next != cl->idle) cl->last = next;
    switch_to(prev, next);

    /* আবার prev হিসেবে চলছি (হয়তো অন্য কোরে) */
    spin_unlock(&sched_lock);
    bkl_reacquire();                         /* ধাপ ৩৪ঙ-২ */
    reap_dead();
}

void schedule(void)
{
    schedule_ex(0);
}

static void sched_tick(uint64_t ticks)
{
    struct thread *t;
    int woke = 99, nwoke = 0;              /* ধাপ ৪১খ: জাগাদের সবচেয়ে উঁচু শ্রেণি, কয়জন */

    if (!active) {
        return;
    }
    if (CUR) {
        CUR->cpu_ticks++;
        if (CUR == idle_thread) cpu0.idle_ms++;  /* ধাপ ২০গ (CPU 0-র টাইমার 1000 Hz = 1 ms) */
        else {
            cpu0.busy_ms++;
            if (CUR->in_relax) cpu0.wait_ms++;
        }
    }
    sl_lock(&sched_lock);                  /* ধাপ ২০খ: AP-ও তালিকা দেখে */
    for (t = all_threads; t; t = t->next) {
        if (t->state == THREAD_SLEEPING && t->wake_tick <= ticks) {
            t->state = THREAD_READY;
            if (t->proc) {
                int c = class_of(t);
                if (c < woke) woke = c;
                nwoke++;
                READY_BUMP();
            }
        } else if (t->state == THREAD_READY && t->starve < 0xFFFF) {
            t->starve++;                     /* ধাপ ৩৭প: অপেক্ষার সময় (ms) */
        } else if (t->state != THREAD_READY) {
            t->starve = 0;
        }
    }
    spin_unlock(&sched_lock);
    /* ধাপ ৪১খ: ঘুমের সময় শেষ হওয়া প্রোগ্রামকে ফাঁকা কোরে পাঠানো। আগে শুধু CPU 0 তুলত (ফাঁকা থাকলে), না হলে অন্য
     * কোরের পরের টিক (১০ ms) পর্যন্ত বসে থাকত */
    if (smpk && nwoke > (CUR == idle_thread)) kick_for(woke);
    if (CUR == idle_thread) {
        this_cl()->need_resched = 1;
    } else if (slice_left > 0 && --slice_left == 0) {
        this_cl()->need_resched = 1;
    }
}

/* ধাপ ২০খ: AP-র টাইমার (100 Hz) — ১০ ms-এর সময়-ভাগ শেষ */
void sched_ap_tick(void)
{
    struct cpu_local *cl = this_cl();
    if (cl->current && cl->current != cl->idle) {
        cl->current->cpu_ticks += 10;
        cl->need_resched = 1;
        cl->busy_ms += 10;                   /* ধাপ ২০গ */
    } else {
        cl->idle_ms += 10;
    }
}

/* ধাপ ২০গ: কোরের ব্যস্ত/ফাঁকা সময় (ms, বুট থেকে); কোর না থাকলে -1 */
int sched_cpu_times(unsigned index, uint64_t *busy_ms, uint64_t *idle_ms, uint64_t *wait_ms)
{
    if (index >= ncls || !cls[index]) return -1;
    *busy_ms = cls[index]->busy_ms;
    *idle_ms = cls[index]->idle_ms;
    *wait_ms = cls[index]->wait_ms;
    return 0;
}

/* ধাপ ২০গ: চালু থ্রেড (মৃত বাদ) — সব আর শুধু প্রোগ্রামের */
void sched_thread_counts(unsigned *all, unsigned *user)
{
    struct thread *t;
    unsigned a = 0, u = 0;
    uint64_t f = sl_lock_irqsave(&sched_lock);
    for (t = all_threads; t; t = t->next) {
        if (t->state == THREAD_DEAD) continue;
        a++;
        if (t->proc) u++;
    }
    spin_unlock_irqrestore(&sched_lock, f);
    *all = a;
    *user = u;
}

/* resched IPI পেলে (যেকোনো কোরে) */
void sched_ipi_resched(void)
{
    struct vmm_space *d = drop_req;
    this_cl()->need_resched = 1;
    /* ধাপ ৩৪ঙ-২: অন্য কোর একটা ঠিকানা-স্থান মুছতে চায় আর এই কোরে সেটা (অলসভাবে) লোড — ছেড়ে দেওয়া।
     * এখানে সেই প্রসেসের কোনো থ্রেড চলে না (সব শেষ); কার্নেল থ্রেড/idle ইউজার-অর্ধেক ছোঁয় না। */
    if (d && vmm_current_space() == d) vmm_switch(vmm_kernel_space());
}

static int others_ready(void)
{
    struct thread *t;
    for (t = all_threads; t; t = t->next) {
        if (t != CUR && t != idle_thread && t->state == THREAD_READY) {
            return 1;
        }
    }
    return 0;
}

/* CPU 0 চালাতে পারে এমন (resume_any = 0) অন্য READY থ্রেড আছে কি */
static int cpu0_work_waiting(void)
{
    struct thread *t;
    for (t = all_threads; t; t = t->next) {
        if (t != CUR && t != idle_thread && t->state == THREAD_READY && !t->resume_any) {
            return 1;
        }
    }
    return 0;
}

static int some_ap_idle(void)
{
    unsigned i;
    if (!ap_sched) return 0;
    for (i = 1; i < ncls; i++) {
        if (cls[i] && cls[i]->current == cls[i]->idle) return 1;
    }
    return 0;
}

static int idle_main(void *arg)
{
    (void)arg;
    for (;;) {
        cpu_cli();
        if (others_ready()) {
            schedule();
        }
        cpu_sti_hlt();
    }
    return 0;
}

void sched_init(void)
{
    uint32_t hz = timer_frequency();

    fpu_init();

    memset(&boot_thread, 0, sizeof(boot_thread));
    boot_thread.tid = next_tid++;
    strncpy(boot_thread.name, "kmain", SCHED_NAME_MAX - 1);
    boot_thread.state = THREAD_RUNNING;
    boot_thread.on_cpu = 1;                  /* ধাপ ৩৪ঙ-২ */
    boot_thread.bkl_depth = 1;               /* বুট থ্রেড (kmain → kmon) কার্নেলের কাজ করে — BKL ধরে */
    sched_thread_fpu_setup(&boot_thread);    /* ধাপ ৩২খ */
    cpu0.self = &cpu0;
    cpu0.index = 0;
    cpu0.current = &boot_thread;
    cls[0] = &cpu0;
    list_add(&boot_thread);

    cpu_wrmsr(MSR_GS_BASE, (uint64_t)(uintptr_t)&cpu0);
    cpu_wrmsr(MSR_KERNEL_GS_BASE, 0);
    gs_ready = 1;

    if (hz) {
        slice_ticks = (unsigned)((uint64_t)SCHED_SLICE_MS * hz / 1000);
        if (slice_ticks == 0) {
            slice_ticks = 1;
        }
    }
    slice_left = slice_ticks;

    bkl_phys_lock(&boot_thread);             /* ধাপ ৩৪ঙ-২ */
    bkl_ready = 1;
    cpu0.idle = sched_create_kthread("idle", idle_main, NULL);
    if (!idle_thread) {
        kpanic("sched: could not create the idle thread");
    }
    idle_thread->bkl_depth = 0;              /* ধাপ ৩৪ঙ-২: idle কখনো BKL ধরে না (নইলে CPU 0 ফাঁকা থাকলে সবাই আটকে) */
    idle_thread->state = THREAD_READY;
    timer_set_tick_hook(sched_tick);
    active = 1;
}

int sched_active(void) { return active; }
int sched_can_sleep(void) { return active && CUR && CUR != idle_thread; }
struct thread *sched_current(void) { return CUR; }

void sched_yield(void)
{
    uint64_t flags = cpu_irq_save();
    schedule();
    cpu_irq_restore(flags);
}

void sched_sleep_ms(uint64_t ms)
{
    uint64_t flags, hz = timer_frequency();

    if (!sched_can_sleep()) {
        timer_sleep_ms(ms);
        return;
    }
    flags = cpu_irq_save();
    CUR->wake_tick = timer_ticks() + (hz ? (ms * hz + 999) / 1000 : ms);
    CUR->state = THREAD_SLEEPING;
    schedule();
    cpu_irq_restore(flags);
}

void sched_block(void)
{
    CUR->state = THREAD_BLOCKED;
    schedule();
}

void sched_wake(struct thread *t)
{
    uint64_t flags = sl_lock_irqsave(&sched_lock);
    int kick = 0;
    if (t && (t->state == THREAD_BLOCKED || t->state == THREAD_SLEEPING)) {
        t->state = THREAD_READY;
        kick = smpk && t->proc ? 1 + class_of(t) : 0;
        READY_BUMP();
    }
    spin_unlock_irqrestore(&sched_lock, flags);
    if (kick) kick_for(kick - 1);            /* ধাপ ৩৪ঙ-২: ফাঁকা AP এসে তুলে নিতে পারে (৪১খ: না থাকলে নিচু শ্রেণির কোর) */
}

void sched_thread_exit(void)
{
    cpu_cli();
    reap_dead();                             /* ধাপ ৩৪ঙ-২: আগে শেষ হওয়াগুলো (BKL ধরা থাকলে) */
    sched_event();                           /* ধাপ ২০ঘ: এর fd বন্ধ হয়েছে / join-এর অপেক্ষা */
    cpu_cli();
    CUR->state = THREAD_DEAD;                /* তালিকায় ওঠে schedule()-এর ভেতরে (sched_lock ধরে) */
    schedule();
    kpanic("sched: dead thread was scheduled again");
}

/* ধাপ ২০ঘ: ঘটনা-ভিত্তিক ঘুম (আগে sched_relax অন্য READY থ্রেডকে পালা দিয়ে ঘুরত — ধাপ ৬ থেকে;
 * ডেস্কটপে CPU 0 কখনো ঘুমাত না, সেকেন্ডে ~১.৮ লাখ থ্রেড-বদল)।
 * নিয়ম: উৎপাদক আগে অবস্থা বদলায়, তারপর sched_event() — ev_gen বাড়ে, ঘুমন্তরা জাগে।
 * অপেক্ষমাণ আগে শর্ত দেখে, তারপর sched_wait_event(): sched_lock ধরে ev_gen দেখে — শর্ত দেখার পরে
 * কোনো ঘটনা হয়ে থাকলে (ev_seen != ev_gen) না ঘুমিয়ে ফেরে, তাই জাগানোর সংকেত হারায় না।
 * নিরাপত্তা: max_ms পরে নিজেই জাগে (কোনো উৎস sched_event ডাকতে ভুলে গেলেও শুধু দেরি, আটকে থাকা নয়)। */
static volatile uint64_t ev_gen, ev_count;
static volatile uint32_t ev_sleepers;
/* ধাপ ৩৭য: শেষ খোঁজার পরে কেউ নতুন করে ঘটনার ঘুমে গেছে কিনা। আগে ডেস্কটপ চালু থাকলে (rozwm ইত্যাদি সবসময়
 * ev_wait-এ) প্রায় প্রতিটা syscall-এর শেষে sched_event() বৈশ্বিক sched_lock নিয়ে পুরো থ্রেড-তালিকা ঘুরত —
 * ১৬ কোরে সবাই এই এক lock-এ সারি। এখন: খোঁজা সবাইকে জাগায় আর পতাকা মোছে; ঘুমাতে যাওয়া থ্রেড (sched_lock
 * ধরে) পতাকা তোলে। পতাকা নামানো থাকলে ঘুমন্ত কেউ নেই — খোঁজার দরকার নেই।
 * হারানো সংকেত নয় (Dekker): ঘুমানো পক্ষ আগে পতাকা তোলে (mfence), তারপর ev_gen দেখে; জাগানো পক্ষ আগে
 * ev_gen বাড়ায় (lock xadd = পূর্ণ বেড়া), তারপর পতাকা দেখে — দুজনের অন্তত একজন অন্যজনকে দেখবেই।
 * পতাকা বেশি সময় উঠে থাকলেও শুধু একটা বাড়তি খোঁজা (আগের মতো) — ভুল নয়। */
static volatile uint32_t ev_scan_needed;

/* ধাপ ৪১খ: চাবি-ওয়ালা ঘটনা (sched.h)। প্রতি চাবির ঘর = চাবি % EV_CELLS: কতবার ঘটেছে (gen) আর কয়জন অপেক্ষায়
 * (waiters)। কেউ অপেক্ষায় না থাকলে জানানো মানে শুধু একটা যোগ আর একটা পড়া, sched_lock নয়। EV_SET_MAX-এর বেশি চাবি যার
 * (বড় epoll) সে মোটা দাগে, চাবি % 64-এর ঘরে।
 * অপেক্ষমাণের "দেখা" নম্বর = তার ঘরগুলোর গণনার যোগফল: কোনোটা কমে না, তাই একই থাকা মানে একটাও বদলায়নি। ঘুমের আগে
 * আগে waiters বাড়ানো, পরে গণনা দেখা; জানানোর দিকে উল্টো — তাই অন্তত এক পক্ষ অন্যকে দেখে (Dekker)। */
#define EV_CELLS 1024
static struct { volatile uint64_t gen; volatile uint32_t waiters, pad; } ev_cell[EV_CELLS];
static struct { volatile uint64_t gen; volatile uint32_t waiters, pad; } ev_wide[64];

uint32_t sched_event_key_of(const void *obj)
{
    uint64_t h = ((uint64_t)(uintptr_t)obj >> 4) * 0x9E3779B97F4A7C15ull;
    uint32_t k = (uint32_t)(h >> 32);
    return k >= EVK_ANY ? 1 : k;
}

void ev_set_add(struct ev_set *w, uint32_t key)
{
    uint32_t i;
    if (key == EVK_ANY) { w->any = 1; return; }
    w->mask |= 1ull << (key % 64);
    if (w->n > EV_SET_MAX) return;
    for (i = 0; i < w->n; i++) if (w->key[i] == key) return;
    if (w->n < EV_SET_MAX) w->key[w->n] = key;
    w->n++;
}

static int ev_set_has(const struct ev_set *w, uint32_t key)
{
    uint32_t i;
    if (w->n > EV_SET_MAX) return (w->mask >> (key % 64)) & 1;
    for (i = 0; i < w->n; i++) if (w->key[i] == key) return 1;
    return 0;
}

static void ev_set_count(const struct ev_set *w, uint32_t d)
{
    uint32_t i;
    if (w->n > EV_SET_MAX) {
        for (i = 0; i < 64; i++) if ((w->mask >> i) & 1) atomic_fetch_add32(&ev_wide[i].waiters, d);
    } else {
        for (i = 0; i < w->n; i++) atomic_fetch_add32(&ev_cell[w->key[i] % EV_CELLS].waiters, d);
    }
}

uint64_t sched_event_seen(const struct ev_set *w)
{
    uint64_t s = w->any ? ev_gen : 0;
    uint32_t i;
    if (w->n > EV_SET_MAX) {
        for (i = 0; i < 64; i++) if ((w->mask >> i) & 1) s += ev_wide[i].gen;
    } else {
        for (i = 0; i < w->n; i++) s += ev_cell[w->key[i] % EV_CELLS].gen;
    }
    compiler_barrier();                          /* x86: পড়া ক্রমে হয় — এরপরে শর্ত দেখা */
    return s;
}

void sched_event_told(void)
{
    if (CUR) CUR->ev_told = 1;
}

void sched_event_key(uint32_t key)
{
    struct thread *t;
    uint64_t flags;
    int woke = 99;
    atomic_fetch_add64(&ev_cell[key % EV_CELLS].gen, 1);
    atomic_fetch_add64(&ev_wide[key % 64].gen, 1);
    if (!active || (!ev_cell[key % EV_CELLS].waiters && !ev_wide[key % 64].waiters)) return;
    flags = sl_lock_irqsave(&sched_lock);
    for (t = all_threads; t; t = t->next) {
        if (t->ev_wait && t->ev_set && t->state == THREAD_SLEEPING && ev_set_has(t->ev_set, key)) {
            t->state = THREAD_READY;
            if (class_of(t) < woke) woke = class_of(t);
            READY_BUMP();
        }
    }
    spin_unlock_irqrestore(&sched_lock, flags);
    if (woke < 99) {
        ev_count++;
        cpu0.need_resched = 1;
        if (smpk) kick_for(woke);
    }
}

/* seen: sched_event_seen (শর্ত দেখার আগে)। মাঝে কিছু ঘটে থাকলে সাথে সাথে ফেরে। IF = 1 করে ফেরে */
void sched_wait_event_key(const struct ev_set *w, uint64_t seen, uint64_t max_ms)
{
    struct thread *me;
    uint64_t hz = timer_frequency(), ticks;
    if (!sched_can_sleep()) {
        cpu_sti_hlt();
        return;
    }
    me = CUR;
    me->in_relax = 1;
    ev_set_count(w, 1);                          /* আগে জানানো যে অপেক্ষায়, তারপর গণনা দেখা (Dekker) */
    cpu_cli();
    sl_lock(&sched_lock);
    if (w->any) atomic_store32(&ev_scan_needed, 1);
    cpu_mfence();
    /* সংকেত (signal) শর্ত দেখার পরে এলেও: সে আগে pending বসায়, তারপর sched_lock নিয়ে জাগায় — হয় এখানে দেখা যাবে,
     * নয় ঘুমের পরে জাগাবে */
    if (sched_event_seen(w) != seen || sched_should_abort()) {
        spin_unlock(&sched_lock);
        ev_set_count(w, (uint32_t)-1);
        cpu_sti();
        return;
    }
    if (max_ms == 0) max_ms = 1;
    ticks = hz ? (max_ms * hz + 999) / 1000 : max_ms;
    me->wake_tick = timer_ticks() + (ticks ? ticks : 1);
    me->ev_set = w;
    me->ev_wait = 1;
    me->state = THREAD_SLEEPING;
    atomic_fetch_add32(&ev_sleepers, 1);
    spin_unlock(&sched_lock);
    schedule();
    me->ev_wait = 0;
    me->ev_set = NULL;
    atomic_fetch_add32(&ev_sleepers, (uint32_t)-1);
    ev_set_count(w, (uint32_t)-1);
    cpu_sti();
}

/* ধাপ ৪১খ: চলমান থ্রেডের নিজের অগ্রাধিকার (prctl PR_ROZ_THREAD_NICE) */
int sched_set_thread_nice(int nice)
{
    struct thread *me = CUR;
    if (!me) return -1;
    me->nice = nice < -20 ? -20 : nice > 19 ? 19 : nice;
    me->own_nice = 1;
    class_seen[this_cl()->index] = (uint8_t)class_of(me);
    return 0;
}

uint64_t sched_event_count(void) { return ev_count; }

void sched_event(void)
{
    struct thread *t;
    uint64_t flags;
    int woke = 0, wc = 99;
    atomic_fetch_add64(&ev_gen, 1);
    if (!active) return;
    /* ধাপ ৩৭য: আগে `ev_sleepers == 0` দেখে ফিরত — কিন্তু ঘুমন্ত সেটা বাড়ায় ev_gen দেখার পরে, তাই মাঝের ঘটনা
     * হারাতে পারত (max_ms পরে নিজে জাগত)। পতাকা ev_gen দেখার আগেই ওঠে — এটা দেখাই যথেষ্ট আর নিরাপদ। */
    if (!atomic_load32(&ev_scan_needed)) return;   /* শেষ খোঁজার পরে কেউ ঘুমায়নি */
    /* sched_lock ধরা থাকলে সেই কোরে IF = 0 — তাই ইন্টারাপ্ট থেকে এখানে আসা নিরাপদ */
    flags = sl_lock_irqsave(&sched_lock);
    atomic_store32(&ev_scan_needed, 0);          /* ধাপ ৩৭য: নিচে সব ঘুমন্তকে জাগানো হচ্ছে (lock ধরে) */
    for (t = all_threads; t; t = t->next) {
        if (t->ev_wait && t->state == THREAD_SLEEPING) {
            if (t->ev_set && !t->ev_set->any) continue;    /* ধাপ ৪১খ: শুধু নিজের চাবিতে জাগবে */
            t->state = THREAD_READY;
            woke = 1;
            if (class_of(t) < wc) wc = class_of(t);
            READY_BUMP();
        }
    }
    spin_unlock_irqrestore(&sched_lock, flags);
    if (woke) {
        ev_count++;
        cpu0.need_resched = 1;               /* CPU 0-তে প্রোগ্রাম চললে ইউজারে ফেরার মুখে জাগা থ্রেডকে সুযোগ */
        if (smpk) kick_for(wc);              /* ধাপ ৩৪ঙ-২ */
    }
}

void sched_wait_event(uint64_t max_ms)
{
    struct thread *me;
    uint64_t hz = timer_frequency(), ticks;
    if (!sched_can_sleep()) {                /* শিডিউলারের আগে / idle থ্রেড: পুরোনো পথ */
        cpu_sti_hlt();
        return;
    }
    me = CUR;
    me->in_relax = 1;                        /* ধাপ ২০গ: Performance-এর "waiting" (এখন শুধু শর্ত দেখার সময়) */
    cpu_cli();
    sl_lock(&sched_lock);
    atomic_store32(&ev_scan_needed, 1);      /* ধাপ ৩৭য: আগে পতাকা, তারপর ev_gen দেখা (Dekker) */
    cpu_mfence();
    if (me->ev_seen != ev_gen) {             /* শর্ত দেখার পরে কিছু ঘটেছে — আবার দেখা */
        me->ev_seen = ev_gen;
        spin_unlock(&sched_lock);
        cpu_sti();
        return;
    }
    if (max_ms == 0) max_ms = 1;
    ticks = hz ? (max_ms * hz + 999) / 1000 : max_ms;
    me->wake_tick = timer_ticks() + (ticks ? ticks : 1);
    me->ev_wait = 1;
    me->state = THREAD_SLEEPING;
    atomic_fetch_add32(&ev_sleepers, 1);
    spin_unlock(&sched_lock);                /* IF = 0: এই কোরে টিক আসবে না; ঘটনা এলে READY হবে —
                                              * schedule() তা মানে (RUNNING নয় বলে বদলায় না) */
    schedule();
    me->ev_wait = 0;
    atomic_fetch_add32(&ev_sleepers, (uint32_t)-1);
    me->ev_seen = ev_gen;                    /* এর আগের সব ঘটনার ফল এখন শর্তে দেখা যাবে */
    cpu_sti();
}

void sched_relax(void)
{
    sched_wait_event(SCHED_RELAX_MS);
}

/* ধাপ ২০ঙ-২: ঠিকানা-ভিত্তিক অপেক্ষার সারি (USB-র প্রতিটা কমান্ড শেষে সবাইকে জাগানো ব্যয়বহুল ছিল) */
static volatile uint32_t wq_sleepers;

void sched_wq_wait(volatile uint64_t *gen, uint64_t seen, uint64_t max_ms)
{
    struct thread *me;
    uint64_t hz = timer_frequency(), ticks;
    if (!sched_can_sleep()) {
        cpu_sti_hlt();
        return;
    }
    me = CUR;
    cpu_cli();
    sl_lock(&sched_lock);
    if (*gen != seen) {
        spin_unlock(&sched_lock);
        cpu_sti();
        return;
    }
    if (max_ms == 0) max_ms = 1;
    ticks = hz ? (max_ms * hz + 999) / 1000 : max_ms;
    me->wake_tick = timer_ticks() + (ticks ? ticks : 1);
    me->wq = gen;
    me->state = THREAD_SLEEPING;
    atomic_fetch_add32(&wq_sleepers, 1);
    spin_unlock(&sched_lock);
    schedule();
    me->wq = NULL;
    atomic_fetch_add32(&wq_sleepers, (uint32_t)-1);
    cpu_sti();
}

/* ধাপ ৩৪ঙ-২: BKL ছাড়া হলো, sched_lock ধরা অবস্থায় (switch_to) — ঘুমন্ত অপেক্ষমাণকে READY */
static void wake_bkl_sleepers_locked(void)
{
    struct thread *t;
    int woke = 0, wc = 99;
    for (t = all_threads; t; t = t->next) {
        if (t->wq == &bkl_gen && t->state == THREAD_SLEEPING) {
            t->state = THREAD_READY;
            woke = 1;
            if (class_of(t) < wc) wc = class_of(t);
            READY_BUMP();
        }
    }
    if (woke) {
        cpu0.need_resched = 1;
        if (smpk) kick_for(wc);
    }
}

void sched_wq_wake(volatile uint64_t *gen)
{
    struct thread *t;
    uint64_t flags;
    int woke = 0, wc = 99;
    atomic_fetch_add64(gen, 1);
    if (!active || wq_sleepers == 0) return;
    flags = sl_lock_irqsave(&sched_lock);
    for (t = all_threads; t; t = t->next) {
        if (t->wq == gen && t->state == THREAD_SLEEPING) {
            t->state = THREAD_READY;
            woke = 1;
            if (class_of(t) < wc) wc = class_of(t);
            READY_BUMP();
        }
    }
    spin_unlock_irqrestore(&sched_lock, flags);
    if (woke) {
        ev_count++;
        cpu0.need_resched = 1;
        if (smpk) kick_for(wc);              /* ধাপ ৩৪ঙ-২ */
    }
}

/* ধাপ ১৬খ-১: শুধু kill নয় — বন্ধ না করা যেকোনো অপেক্ষমাণ signal-এও অপেক্ষা ভাঙে (EINTR) */
int sched_should_abort(void)
{
    return CUR && CUR->proc && (CUR->exit_req || proc_thread_signal_pending(CUR));   /* ধাপ ৪০ঘ: থ্রেডের mask */
}

/* ধাপ ১৬খ-২ */
void sched_for_each_proc_thread(struct process *p, void (*fn)(struct thread *t, void *arg), void *arg)
{
    uint64_t flags = sl_lock_irqsave(&sched_lock);
    struct thread *t;
    for (t = all_threads; t; t = t->next) {
        if (t->proc == p && t->state != THREAD_DEAD) {
            fn(t, arg);
        }
    }
    spin_unlock_irqrestore(&sched_lock, flags);
}

struct thread *sched_find_utid(int utid)
{
    uint64_t flags = sl_lock_irqsave(&sched_lock);
    struct thread *t;
    for (t = all_threads; t; t = t->next) {
        if (t->proc && t->utid == utid && t->state != THREAD_DEAD) {
            break;
        }
    }
    spin_unlock_irqrestore(&sched_lock, flags);
    return t;
}

void sched_force_iret(void)
{
    this_cl()->force_iret = 1;
    CUR->want_iret = 1;                  /* ধাপ ২০খ: অন্য কোরে ফিরলে সেখানেও */
}

/* ---------- ধাপ ২০খ: কোর বদল ---------- */

unsigned sched_this_cpu(void) { return this_cl()->index; }

/* AP-তে থাকা থ্রেড কার্নেলের কাজের আগে CPU 0-তে চলে যায় (ফেরে CPU 0-তে)। IF = 0। */
void sched_migrate_cpu0(void)
{
    struct cpu_local *cl = this_cl();
    struct thread *prev, *next;
    if (cl->index == 0 || !active) return;
    cpu_cli();                               /* ধাপ ৩৪ঙ-৬: sched_lock সবসময় IF = 0-তে */
    smp_send_resched(0);                     /* CPU 0 ঘুমিয়ে থাকলে জাগানো (lock-এর আগে) */
    sl_lock(&sched_lock);
    prev = cl->current;
    prev->state = THREAD_READY;
    prev->resume_any = 0;                    /* এখন শুধু CPU 0 তুলবে — lock ছাড়ার আগে স্ট্যাক ছাড়া হয় */
    next = pick_ap(cl->last);
    if (!next) next = cl->idle;
    else cl->last = next;
    switch_to(prev, next);
    spin_unlock(&sched_lock);                /* এখন CPU 0-তে */
}

/* কার্নেলের কাজ লাগবে কিনা (AP-তে ইউজারে ফেরার আগে) */
static int needs_kernel(struct thread *t)
{
    return t->proc && (t->exit_req || proc_thread_signal_pending(t));   /* ধাপ ৪০ঘ */
}

/* ধাপ ৩৪ঙ-২: signal-এর কাজ আছে কিনা (proc_signal_deliver যা দেখে) — BKL না নিয়ে সস্তায় দেখা */
static int signal_work(struct thread *t)
{
    struct process *p = t->proc;
    return p && (p->killed || ((p->sigpending | t->sigpending) & ~t->sigmask) || t->have_saved_mask);   /* ধাপ ৪০ঘ */
}

void sched_return_to_user(struct interrupt_frame *frame)
{
    cpu_cli();                                   /* ধাপ ৩৪ঙ-৬: ইউজারে ফেরার পথ সবসময় IF = 0-তে (উপরে দেখুন) */
    if (CUR) CUR->in_relax = 0;                  /* ধাপ ২০গ: অপেক্ষা শেষ, প্রোগ্রামে ফিরছি */
    if (!active) {
        return;
    }
    for (;;) {
        struct cpu_local *cl = this_cl();
        if (cl->index != 0 && !smpk) {           /* ধাপ ২০খ: AP (nosmpk — কার্নেলের কাজ CPU 0-তে) */
            bkl_drop_all();
            if (needs_kernel(cl->current)) {
                sched_migrate_cpu0();
                continue;
            }
            if (cl->need_resched) {
                schedule_ex(1);
                continue;
            }
            break;
        }
        if (cl->need_resched) {
            bkl_drop_all();                      /* ধাপ ৩৪ঙ-২: ইউজারে ফেরার মুখে থামা — BKL ছাড়া */
            schedule_ex(1);                      /* ধাপ ২০খ: ইউজারে ফেরার মুখে — যেকোনো কোরে চলতে পারে */
            if (!smpk && this_cl()->index != 0) continue;
        }
        if (CUR->proc && CUR->exit_req) {
            if (CUR->bkl_depth == 0) sched_bkl_enter();   /* ধাপ ৩৪ঙ-২ */
            cpu_sti();
            proc_thread_exit(0);                     /* ধাপ ১৬খ-২: exit_group/execve — এই থ্রেড শেষ */
        }
        if (CUR->proc && signal_work(CUR)) {
            if (CUR->bkl_depth == 0) sched_bkl_enter();   /* ধাপ ৩৪ঙ-২ */
            proc_signal_deliver(frame);              /* kill হলে এখানেই শেষ (ফেরে না) */
        }
        bkl_drop_all();                          /* ধাপ ৩৪ঙ-২: ইউজারে BKL নিয়ে নয় */
        /* ধাপ ২০খ: CPU 0-তে অন্য কাজ অপেক্ষায় আর কোনো AP ফাঁকা — এই থ্রেড সেখানে যাক */
        if (this_cl()->index == 0 && CUR->proc && some_ap_idle() && cpu0_work_waiting()) {
            schedule_ex(1);
            continue;
        }
        break;
    }
    if (CUR->want_iret) {                    /* ধাপ ২০খ: sigreturn-এর iretq যে কোরে ফিরছি সেখানে */
        CUR->want_iret = 0;
        this_cl()->force_iret = 1;
    }
}

/* ধাপ ২০খ: AP-র idle (smp.c থেকে, অনলাইন হওয়ার পরে; ফেরে না) */
void sched_ap_idle_loop(volatile uint64_t *wakeups)
{
    struct cpu_local *cl = this_cl();
    for (;;) {
        (*wakeups)++;
        struct thread *t;
        cpu_cli();
        cl->kicked = 0;                          /* ধাপ ৩৮ক: এসে দেখছি — এখন আবার ডাকা যায় */
        if (ap_sched && active && ready_gen != cl->seen_gen) {
            uint64_t g = ready_gen;              /* ধাপ ৩৪ঙ-২: খোঁজার আগে পড়া — পরে বাড়লে আবার খোঁজা হবে */
            /* ধাপ ৩৮ক: ফাঁকা কোর ticket নিয়ে লাইনে দাঁড়ায় না (ticket নিলে পালা না আসা পর্যন্ত বেরোনো যায় না,
             * আর লাইনের সবার পরে আসল কাজের কোর দাঁড়াত)। lock খালি হওয়া পর্যন্ত বাইরে থেকে দেখা, তারপর trylock।
             * ধাপ ৩৮খ: অনেকক্ষণ না পেলে আগে ঘুমাত — তখন জাগানো থ্রেড পরের টিক (১০ ms) পর্যন্ত বসে থাকত, একা pipe
             * জোড়া ~৪০% ধীর হয়েছিল (আসল পিসি)। এখন শেষে সাধারণ lock (লাইন) — শুধু এত চেষ্টার পরে, তাই কম। */
            unsigned tries = 0;
            int got = 0;
            while (tries < 4096) {
                if (!spin_is_locked(&sched_lock) && spin_trylock(&sched_lock)) { got = 1; break; }
                cpu_pause();
                tries++;
            }
            if (!got) sl_lock(&sched_lock);      /* ৩৮খ: আগে cpu_sti_hlt(); continue; */
            t = pick_ap(cl->last);
            if (!t) cl->seen_gen = g;
            if (t) {
                cl->last = t;
                /* ধাপ ৪১খ: আরও কেউ অপেক্ষায় — আরেকটা ফাঁকা কোর ডাকা। আগে একসাথে কয়েকটা থ্রেড জাগলে একটাই কোর
                 * আসত, বাকিরা কোনো কোরের পরের টিক (১০ ms) পর্যন্ত বসে থাকত */
                if (ap_more) kick_idle_ap();
                switch_to(cl->idle, t);
                /* কোনো থ্রেড এই কোরে idle-এ ফিরল (lock ধরা) */
            }
            if (cpu_read_cr3() != kernel_cr3()) {
                __asm__ __volatile__("mov %0, %%cr3" : : "r"(kernel_cr3()) : "memory");
            }
            cl->space = NULL;
            spin_unlock(&sched_lock);
            if (t) continue;                     /* আরও কাজ আছে কিনা আবার দেখা */
        }
        cpu_sti_hlt();
    }
}

/* ধাপ ২০খ: smp.c — AP চালুর আগে (BSP-তে): সেই কোরের cpu_local নিবন্ধন */
void sched_register_cpu(unsigned index, void *cpu_local, void *rsp0_slot)
{
    struct cpu_local *c = (struct cpu_local *)cpu_local;
    if (index >= SMP_MAX_CPUS || !c) return;
    c->index = index;
    c->rsp0 = rsp0_slot;
    cls[index] = c;
    if (index + 1 > ncls) ncls = index + 1;
}

/* সব AP অনলাইন হলে (main.c) — এখন থেকে AP থ্রেড চালায়; `nosmp`/`smpidle` হলে নয় */
void sched_enable_aps(int on)
{
    ap_sched = on && ncls > 1;
    smpk = ap_sched && !kernel_cmdline_has("nosmpk");   /* ধাপ ৩৪ঙ-২ */
}

int sched_aps_enabled(void) { return ap_sched; }

/* AP-তে যে ঠিকানা-স্থান লোড — vmm (TLB মোছা, মোছার আগে অপেক্ষা) */
int sched_space_on_ap(struct vmm_space *sp)
{
    unsigned i;
    for (i = 1; i < ncls; i++) {
        if (cls[i] && cls[i]->space == sp) return (int)i;
    }
    return 0;
}

/* ধাপ ৩৪ঙ-২: এই AP-তে লোড ঠিকানা-স্থান (vmm_switch AP-তে এটাই বদলায়; CPU 0-র হিসাব vmm.c-র current_space) */
struct vmm_space *sched_ap_space(void) { return this_cl()->space; }
void sched_set_ap_space(struct vmm_space *sp) { this_cl()->space = sp; }

/* নিজে ছাড়া অন্য কোনো কোরে sp লোড আছে কিনা (CPU 0-রটা vmm জানে) */
struct vmm_space *vmm_cpu0_space(void);
int sched_space_elsewhere(struct vmm_space *sp)
{
    unsigned i, me = this_cl()->index;
    if (!sp) return 0;
    if (me != 0 && vmm_cpu0_space() == sp) return 1;
    for (i = 1; i < ncls; i++) {
        if (i != me && cls[i] && cls[i]->space == sp) return 1;
    }
    return 0;
}

/* মোছার আগে: যে কোরে sp লোড (অলসভাবে — কার্নেল থ্রেড চলার সময় CPU 0 আগের CR3 রেখে দেয়) তাকে
 * resched IPI দিয়ে ছাড়ানো; সবাই না ছাড়া পর্যন্ত অপেক্ষা (সীমা আছে, আগের মতো) */
void sched_release_space(struct vmm_space *sp)
{
    unsigned i, me = this_cl()->index;
    int spin;
    if (!sp || !sched_space_elsewhere(sp)) return;
    drop_req = sp;
    for (spin = 0; spin < 1000000 && sched_space_elsewhere(sp); spin++) {
        if ((spin & 0xFFF) == 0) {
            if (me != 0 && vmm_cpu0_space() == sp) smp_send_resched(0);
            for (i = 1; i < ncls; i++) {
                if (i != me && cls[i] && cls[i]->space == sp) smp_send_resched(i);
            }
        }
        cpu_pause();
    }
    drop_req = NULL;
}

/* সব AP-কে জাগানো (exit_group/kill: ইউজার-মোডে চলা থ্রেড তাড়াতাড়ি দেখুক) */
void sched_kick_aps(void)
{
    unsigned i;
    if (!ap_sched) return;
    for (i = 1; i < ncls; i++) {
        if (cls[i] && cls[i]->current != cls[i]->idle) smp_send_resched(i);
    }
}

/* কোর-প্রতি এখন কোন থ্রেড (kmon cpus) */
struct thread *sched_cpu_current(unsigned index)
{
    return index < ncls && cls[index] ? cls[index]->current : NULL;
}

/* ---------- kernel mutex ---------- */

/* ধাপ ৩৪ঙ-১: kmutex-এর owner/depth/waiting বদল — আগে শুধু "ইন্টারাপ্ট বন্ধ" (এক কোর)।
 * এখন এক ছোট সাধারণ spinlock (struct বদলায় না); ঘুমানোর আগে ছেড়ে দেওয়া হয় */
static spinlock_t km_guard = SPINLOCK_INIT;

#define KMUTEX_SPINS 5000                    /* ধাপ ৩৬প: ~১০০ মাইক্রো-সে. (আসল পিসিতে) */

/* ধাপ ৩৭য: দ্রুত পথ — km_guard (সব kmutex-এর জন্য একটাই বৈশ্বিক spinlock) ছাড়া। আগে অপেক্ষা না থাকলেও প্রতিটা
 * lock/unlock এই এক spinlock নিত — ১৬ কোরে vfs/block lock-এর প্রতিটা নেওয়া-ছাড়া একই cache line-এ সারি।
 * এখন মালিকানা নেওয়া শুধু cmpxchg (NULL → নিজে); depth শুধু মালিক বদলায়। km_guard থাকে শুধু ধীর পথে
 * (অপেক্ষার হিসাব, মালিকের নাম)। হারানো জাগানো নয় (Dekker): অপেক্ষমাণ আগে waiting বাড়ায় (lock xadd), তারপর
 * cmpxchg; ছাড়া পক্ষ আগে owner = NULL (mfence), তারপর waiting দেখে — অন্তত একজন অন্যজনকে দেখে। */
static inline int km_take(struct kmutex *m, struct thread *self)
{
    struct thread *prev, *volatile *p = (struct thread *volatile *)&m->owner;
    __asm__ __volatile__("lock; cmpxchgq %2, %1"
                         : "=a"(prev), "+m"(*p)
                         : "r"(self), "0"((struct thread *)NULL)
                         : "memory");
    return prev == NULL;
}

/* owner = NULL, তারপর (বেড়ার পরে) কেউ অপেক্ষায় কিনা */
static inline int km_release(struct kmutex *m)
{
    compiler_barrier();
    *(struct thread *volatile *)&m->owner = NULL;
    cpu_mfence();
    return atomic_load32((volatile uint32_t *)&m->waiting) > 0;
}

void kmutex_lock(struct kmutex *m)
{
    struct thread *self = gs_ready ? CUR : NULL;
    uint64_t flags, w0 = 0;
    char own[24];                            /* ধাপ ৩৭ব */

    if (!self) {
        m->depth++;                          /* শিডিউলার চালুর আগে: একটাই থ্রেড */
        return;
    }
    if (m->owner == self) {                  /* ধাপ ৩৭য: নিজেরই (গভীরতা) — শুধু মালিক এটা দেখে/বদলায় */
        m->depth++;
        return;
    }
    if (km_take(m, self)) {                  /* ধাপ ৩৭য: দ্রুত পথ — কেউ ধরে নেই */
        m->depth++;
        return;
    }
    flags = spin_lock_irqsave(&km_guard);
    if (!km_take(m, self)) {
        w0 = cpu_rdtsc();                    /* ধাপ ৩৭ফ: অপেক্ষার মাপ (শুধু এই ধীর পথে) */
        own[0] = 0;
        {                                    /* ধাপ ৩৭ব: মালিকের নাম (এই মুহূর্তে যে আছে; ৩৭য: ছেড়ে দিয়ে থাকলে খালি) */
            struct thread *o = m->owner;
            int i = 0;
            if (o) for (; i < (int)sizeof(own) - 1 && o->name[i]; i++) own[i] = o->name[i];
            own[i] = 0;
        }
        atomic_fetch_add32((volatile uint32_t *)&m->waiting, 1);   /* ধাপ ২৫ক: kmutex_unlock_yield দেখে; ৩৭য: lock xadd = বেড়া */
        for (;;) {
            /* ধাপ ৩৭য: চেষ্টার আগে সারির gen — এরপরে ছাড়লে gen বদলাবে, তাই নিচের ঘুম সংকেত হারায় না */
            uint64_t seen = m->wq_gen;
            struct thread *o;
            cpu_mfence();
            if (km_take(m, self)) break;
            o = m->owner;
            if (!o) continue;                /* ৩৭য: এইমাত্র ছেড়েছে — আবার চেষ্টা */
            m->contended++;
            spin_unlock(&km_guard);          /* ৩৪ঙ-১: ঘুমানোর আগে ছাড়া */
            /* ধাপ ৩৬প: মালিক অন্য কোরে চলছে — ছোট কাজ, একটু ঘুরে দেখা (adaptive spin)। আগে সাথে সাথে
             * ঘুম, জেগে উঠতে কয়েক মি.সে. — ডেস্কটপ চালু থাকলে ফাইল পড়া ৩-৪ গুণ ধীর হতো */
            if (smpk && o->state == THREAD_RUNNING) {
                unsigned spins;
                cpu_sti();
                for (spins = 0; spins < KMUTEX_SPINS && m->owner == o && o->state == THREAD_RUNNING; spins++) {
                    cpu_pause();
                }
                cpu_cli();
                if (m->owner != o) {
                    spin_lock(&km_guard);
                    continue;                /* ছেড়ে দিয়েছে — আবার চেষ্টা */
                }
            }
            /* মালিককে চলতে দেওয়া (IF = 1 করে ফেরে)। ধাপ ৩৭য: আগে sched_relax() — বৈশ্বিক ঘটনার ঘুম; এখন এই
             * mutex-এর নিজের সারিতে (ছাড়লে শুধু এর অপেক্ষমাণরা জাগে; সময়সীমা আগের মতো) */
            sched_wq_wait(&m->wq_gen, seen, SCHED_RELAX_MS);
            cpu_cli();
            spin_lock(&km_guard);
        }
        atomic_fetch_add32((volatile uint32_t *)&m->waiting, (uint32_t)-1);
    }
    m->depth++;
    spin_unlock_irqrestore(&km_guard, flags);
    if (w0) lockstat_wait(m->name, cpu_rdtsc() - w0, self->name, own);   /* ৩৭ফ/৩৭ব */
}

int kmutex_trylock(struct kmutex *m)
{
    struct thread *self = gs_ready ? CUR : NULL;
    if (!self) {
        m->depth++;
        return 1;
    }
    /* ধাপ ৩৭য: km_guard ছাড়া (cmpxchg); আগে ৩৪ঙ-১-এর km_guard */
    if (m->owner == self || km_take(m, self)) {
        m->depth++;
        return 1;
    }
    return 0;
}

void kmutex_unlock(struct kmutex *m)
{
    int wake = 0;
    /* ধাপ ৩৭য: km_guard ছাড়া — depth শুধু মালিক বদলায়; শেষে owner = NULL আর অপেক্ষমাণ দেখা (km_release) */
    if (m->depth > 0 && --m->depth == 0) {
        wake = km_release(m);
    }
    if (wake) sched_wq_wake(&m->wq_gen);     /* ধাপ ২০ঘ: অপেক্ষমাণ ঘুমিয়ে আছে — জাগানো (৩৭য: নিজের সারি; আগে sched_event) */
}

void kmutex_unlock_yield(struct kmutex *m)
{
    int give = 0;
    if (m->depth > 0 && --m->depth == 0) {   /* ধাপ ৩৭য: km_guard ছাড়া (kmutex_unlock-এর মতো) */
        give = km_release(m);
    }
    if (give) sched_wq_wake(&m->wq_gen);     /* ধাপ ২০ঘ (৩৭য: নিজের সারি; আগে sched_event) */
    if (give && sched_can_sleep()) {
        sched_yield();                       /* অপেক্ষমাণ থ্রেড এখন lock নিতে পারে */
    }
}

unsigned kmutex_release_all(struct kmutex *m)
{
    unsigned d = 0;
    int wake = 0;
    /* ধাপ ৩৭য: km_guard ছাড়া (মালিক নিজেই ছাড়ে); অপেক্ষমাণ থাকলে জাগানো — আগে জাগানো হতো না, ঘুমন্ত
     * অপেক্ষমাণ নিজের সময়সীমা (SCHED_RELAX_MS) পর্যন্ত বসে থাকত */
    if (m->owner == CUR || !CUR) {
        d = m->depth;
        m->depth = 0;
        wake = km_release(m);
    }
    if (wake && CUR) sched_wq_wake(&m->wq_gen);
    return d;
}

void kmutex_relock(struct kmutex *m, unsigned depth)
{
    if (depth == 0) {
        return;
    }
    kmutex_lock(m);
    m->depth += depth - 1;
}
