/* rozOS — থ্রেড ও round-robin শিডিউলার (rozos/sched.h দেখুন)
 *
 * একক CPU। সব থ্রেড একটা বৃত্তাকার তালিকায় (all_threads); schedule() বর্তমানের
 * পর থেকে খুঁজে প্রথম READY থ্রেড নেয় — কেউ না থাকলে idle।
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
 *     স্ট্যাক কখনো দুই কোরে একসাথে নয়। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/sched.h>
#include <rozos/proc.h>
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
};

extern void switch_context(uint64_t *save_rsp, uint64_t new_rsp);
extern char kthread_start[], user_thread_start[];

static struct cpu_local cpu0;
static int gs_ready;                         /* sched_init-এর পরে GS_BASE = cpu_local */
static spinlock_t sched_lock = SPINLOCK_INIT;
static struct cpu_local *cls[SMP_MAX_CPUS];  /* ধাপ ২০খ: সব কোরের cpu_local */
static unsigned ncls = 1;
static volatile int ap_sched;                /* AP-গুলো থ্রেড চালাতে পারে */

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
    c->idle = t;
    c->current = t;
    return c;
}

static struct thread boot_thread;
static struct thread *all_threads;           /* বৃত্তাকার নয় — NULL-সমাপ্ত তালিকা */
static struct thread *dead_thread;           /* পরের schedule()-এ মুক্ত হবে */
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
    uint64_t f = spin_lock_irqsave(&sched_lock);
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
    flags = spin_lock_irqsave(&sched_lock);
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
    flags = spin_lock_irqsave(&sched_lock);
    list_add(t);
    spin_unlock_irqrestore(&sched_lock, flags);
    return t;
}

static void kick_idle_ap(void);

void sched_start_thread(struct thread *t)
{
    uint64_t flags = spin_lock_irqsave(&sched_lock);
    int kick = 0;
    if (t->state == THREAD_BLOCKED) {
        t->state = THREAD_READY;
        kick = t->resume_any;
    }
    spin_unlock_irqrestore(&sched_lock, flags);
    if (kick) kick_idle_ap();                /* ধাপ ২০খ: ফাঁকা কোর থাকলে সেখানে শুরু */
}

/* ---------- শিডিউলিং ---------- */

static void reap_dead(void)                  /* শুধু CPU 0, sched_lock ছাড়া অবস্থায় */
{
    struct thread *t = dead_thread;
    uint64_t f;
    if (!t || t == CUR || this_cl()->index != 0) {
        return;
    }
    f = spin_lock_irqsave(&sched_lock);
    dead_thread = NULL;
    list_remove(t);
    spin_unlock_irqrestore(&sched_lock, f);
    if (t->proc && t->proc->thread == t) {
        t->proc->thread = NULL;
        if (t->proc->state == PROC_ZOMBIE && t->proc->autoreap) {
            proc_free(t->proc);              /* কেউ wait করবে না */
        }
    }
    kfree(t->kstack);
    kfree(t);
}

/* CPU 0-র পছন্দ (sched_lock-এর ভেতরে): আগে যেগুলো শুধু CPU 0 চালাতে পারে (কার্নেলে
 * থেমে আছে, resume_any = 0), তারপর বাকি READY — round-robin */
static struct thread *pick_next(void)
{
    int pass;
    for (pass = 0; pass < 2; pass++) {
        struct thread *t = CUR ? CUR->next : NULL;
        size_t n;
        for (n = 0; n < thread_count; n++) {
            if (!t) {
                t = all_threads;
            }
            if (t != idle_thread && t->state == THREAD_READY && (pass || !t->resume_any || !ap_sched)) {
                return t;
            }
            t = t->next;
        }
    }
    if (CUR && CUR->state == THREAD_RUNNING) {
        return CUR;
    }
    return idle_thread;
}

/* AP-র পছন্দ: শুধু resume_any (ইউজারে ফেরার মুখে থামা) READY থ্রেড */
static struct thread *pick_ap(struct thread *after)
{
    static unsigned rr;                      /* round-robin শুরুর জায়গা (পুরোনো পয়েন্টার রাখা নিরাপদ নয়) */
    struct thread *t = all_threads;
    size_t n, skip = thread_count ? (rr++) % thread_count : 0;
    (void)after;
    while (t && skip--) t = t->next;
    for (n = 0; n < thread_count; n++) {
        if (!t) {
            t = all_threads;
        }
        if (t->state == THREAD_READY && t->resume_any && t->proc) {
            return t;
        }
        t = t->next;
    }
    return NULL;
}

static uint64_t kernel_cr3(void) { return vmm_kernel_space()->pml4_phys; }

/* prev থেকে next-এ (এই কোরে)। sched_lock ধরা অবস্থায় ডাকা; ফেরার সময়ও lock ধরা
 * (যে কোর আমাদের আবার চালাল সে ধরে রেখেছে) — ডাকা জায়গা ছাড়ে। */
static void switch_to(struct thread *prev, struct thread *next)
{
    struct cpu_local *cl = this_cl();
    next->state = THREAD_RUNNING;
    next->resume_any = 0;
    next->cpu = (int)cl->index;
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

    switch_context(&prev->ksp, next->ksp);
}

/* নতুন থ্রেডের প্রথম নির্দেশ (context_switch.S): আগের থ্রেডের কোর যে lock ধরে রেখেছিল */
void sched_finish_switch(void)
{
    spin_unlock(&sched_lock);
}

/* ফাঁকা কোনো AP-কে জাগানো (resume_any থ্রেড READY হয়েছে) */
static void kick_idle_ap(void)
{
    /* ধাপ ২০গ: পালা করে — আগে সবসময় প্রথম ফাঁকা কোর (CPU 1) জাগত, তাতে কাজ এক কোরে জমত */
    static unsigned kick_rr;
    unsigned k, n;
    if (!ap_sched || ncls < 2) return;
    n = ncls - 1;
    for (k = 0; k < n; k++) {
        unsigned i = 1 + (kick_rr + k) % n;
        if (cls[i] && cls[i]->current == cls[i]->idle) {
            if (smp_send_resched(i) == 0) {
                kick_rr = i % n;                 /* পরের বার এর পরের কোর থেকে খোঁজা */
                return;
            }
        }
    }
}

/* resume_any: থামার জায়গাটা "ইউজারে ফেরার মুখে" (sched_return_to_user) — যেকোনো কোরে চলতে পারে */
static void schedule_ex(int resume_any)
{
    struct thread *prev, *next;
    struct cpu_local *cl;

    if (!active) {
        return;
    }
    cl = this_cl();
    if (resume_any && cl->index == 0 && cl->current->proc && ap_sched) {
        kick_idle_ap();                      /* ফাঁকা AP এসে এটা তুলে নিতে পারে (lock-এর অপেক্ষায় থাকবে) */
    }
    spin_lock(&sched_lock);
    prev = cl->current;
    cl->need_resched = 0;
    if (cl->index == 0) slice_left = slice_ticks;
    if (prev->state == THREAD_RUNNING) {
        prev->state = THREAD_READY;
        prev->resume_any = resume_any && prev->proc;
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
    reap_dead();
}

void schedule(void)
{
    schedule_ex(0);
}

static void sched_tick(uint64_t ticks)
{
    struct thread *t;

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
    spin_lock(&sched_lock);                  /* ধাপ ২০খ: AP-ও তালিকা দেখে */
    for (t = all_threads; t; t = t->next) {
        if (t->state == THREAD_SLEEPING && t->wake_tick <= ticks) {
            t->state = THREAD_READY;
        }
    }
    spin_unlock(&sched_lock);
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
    uint64_t f = spin_lock_irqsave(&sched_lock);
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
    this_cl()->need_resched = 1;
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

    cpu0.idle = sched_create_kthread("idle", idle_main, NULL);
    if (!idle_thread) {
        kpanic("sched: could not create the idle thread");
    }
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
    uint64_t flags = spin_lock_irqsave(&sched_lock);
    if (t && (t->state == THREAD_BLOCKED || t->state == THREAD_SLEEPING)) {
        t->state = THREAD_READY;
    }
    spin_unlock_irqrestore(&sched_lock, flags);
}

void sched_thread_exit(void)
{
    cpu_cli();
    if (dead_thread && dead_thread != CUR) {
        reap_dead();
    }
    sched_event();                           /* ধাপ ২০ঘ: এর fd বন্ধ হয়েছে / join-এর অপেক্ষা */
    cpu_cli();
    CUR->state = THREAD_DEAD;
    dead_thread = CUR;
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

uint64_t sched_event_count(void) { return ev_count; }

void sched_event(void)
{
    struct thread *t;
    uint64_t flags;
    int woke = 0;
    atomic_fetch_add64(&ev_gen, 1);
    if (!active || ev_sleepers == 0) return;
    /* sched_lock ধরা থাকলে সেই কোরে IF = 0 — তাই ইন্টারাপ্ট থেকে এখানে আসা নিরাপদ */
    flags = spin_lock_irqsave(&sched_lock);
    for (t = all_threads; t; t = t->next) {
        if (t->ev_wait && t->state == THREAD_SLEEPING) {
            t->state = THREAD_READY;
            woke = 1;
        }
    }
    spin_unlock_irqrestore(&sched_lock, flags);
    if (woke) {
        ev_count++;
        cpu0.need_resched = 1;               /* CPU 0-তে প্রোগ্রাম চললে ইউজারে ফেরার মুখে জাগা থ্রেডকে সুযোগ */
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
    spin_lock(&sched_lock);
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
    spin_lock(&sched_lock);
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

void sched_wq_wake(volatile uint64_t *gen)
{
    struct thread *t;
    uint64_t flags;
    int woke = 0;
    atomic_fetch_add64(gen, 1);
    if (!active || wq_sleepers == 0) return;
    flags = spin_lock_irqsave(&sched_lock);
    for (t = all_threads; t; t = t->next) {
        if (t->wq == gen && t->state == THREAD_SLEEPING) {
            t->state = THREAD_READY;
            woke = 1;
        }
    }
    spin_unlock_irqrestore(&sched_lock, flags);
    if (woke) {
        ev_count++;
        cpu0.need_resched = 1;
    }
}

/* ধাপ ১৬খ-১: শুধু kill নয় — বন্ধ না করা যেকোনো অপেক্ষমাণ signal-এও অপেক্ষা ভাঙে (EINTR) */
int sched_should_abort(void)
{
    return CUR && CUR->proc && (CUR->exit_req || proc_signal_pending(CUR->proc));
}

/* ধাপ ১৬খ-২ */
void sched_for_each_proc_thread(struct process *p, void (*fn)(struct thread *t, void *arg), void *arg)
{
    uint64_t flags = spin_lock_irqsave(&sched_lock);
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
    uint64_t flags = spin_lock_irqsave(&sched_lock);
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
    smp_send_resched(0);                     /* CPU 0 ঘুমিয়ে থাকলে জাগানো (lock-এর আগে) */
    spin_lock(&sched_lock);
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
    return t->proc && (t->exit_req || proc_signal_pending(t->proc));
}

void sched_return_to_user(struct interrupt_frame *frame)
{
    if (CUR) CUR->in_relax = 0;                  /* ধাপ ২০গ: অপেক্ষা শেষ, প্রোগ্রামে ফিরছি */
    if (!active) {
        return;
    }
    for (;;) {
        struct cpu_local *cl = this_cl();
        if (cl->index != 0) {                    /* ধাপ ২০খ: AP */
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
            schedule_ex(1);                      /* ধাপ ২০খ: ইউজারে ফেরার মুখে — যেকোনো কোরে চলতে পারে */
            if (this_cl()->index != 0) continue;
        }
        if (CUR->proc && CUR->exit_req) {
            cpu_sti();
            proc_thread_exit(0);                     /* ধাপ ১৬খ-২: exit_group/execve — এই থ্রেড শেষ */
        }
        if (CUR->proc) {
            proc_signal_deliver(frame);              /* kill হলে এখানেই শেষ (ফেরে না) */
        }
        /* ধাপ ২০খ: CPU 0-তে অন্য কাজ অপেক্ষায় আর কোনো AP ফাঁকা — এই থ্রেড সেখানে যাক */
        if (CUR->proc && some_ap_idle() && cpu0_work_waiting()) {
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
        if (ap_sched && active) {
            spin_lock(&sched_lock);
            t = pick_ap(cl->last);
            if (t) {
                cl->last = t;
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

void kmutex_lock(struct kmutex *m)
{
    struct thread *self = gs_ready ? CUR : NULL;
    uint64_t flags;

    if (!self) {
        m->depth++;                          /* শিডিউলার চালুর আগে: একটাই থ্রেড */
        return;
    }
    flags = spin_lock_irqsave(&km_guard);
    if (m->owner && m->owner != self) {
        m->waiting++;                        /* ধাপ ২৫ক: kmutex_unlock_yield দেখে */
        while (m->owner && m->owner != self) {
            m->contended++;
            spin_unlock(&km_guard);          /* ৩৪ঙ-১: ঘুমানোর আগে ছাড়া */
            sched_relax();                   /* মালিককে চলতে দেওয়া (IF = 1 করে ফেরে) */
            cpu_cli();
            spin_lock(&km_guard);
        }
        m->waiting--;
    }
    m->owner = self;
    m->depth++;
    spin_unlock_irqrestore(&km_guard, flags);
}

int kmutex_trylock(struct kmutex *m)
{
    struct thread *self = gs_ready ? CUR : NULL;
    uint64_t flags;
    int ok = 0;
    if (!self) {
        m->depth++;
        return 1;
    }
    flags = spin_lock_irqsave(&km_guard);    /* ৩৪ঙ-১ */
    if (!m->owner || m->owner == self) {
        m->owner = self;
        m->depth++;
        ok = 1;
    }
    spin_unlock_irqrestore(&km_guard, flags);
    return ok;
}

void kmutex_unlock(struct kmutex *m)
{
    int wake = 0;
    uint64_t flags = spin_lock_irqsave(&km_guard);   /* ৩৪ঙ-১ */
    if (m->depth > 0 && --m->depth == 0) {
        m->owner = NULL;
        wake = m->waiting > 0;
    }
    spin_unlock_irqrestore(&km_guard, flags);
    if (wake) sched_event();                 /* ধাপ ২০ঘ: অপেক্ষমাণ ঘুমিয়ে আছে — জাগানো */
}

void kmutex_unlock_yield(struct kmutex *m)
{
    int give = 0;
    uint64_t flags = spin_lock_irqsave(&km_guard);   /* ৩৪ঙ-১ */
    if (m->depth > 0 && --m->depth == 0) {
        m->owner = NULL;
        give = m->waiting > 0;
    }
    spin_unlock_irqrestore(&km_guard, flags);
    if (give) sched_event();                 /* ধাপ ২০ঘ */
    if (give && sched_can_sleep()) {
        sched_yield();                       /* অপেক্ষমাণ থ্রেড এখন lock নিতে পারে */
    }
}

unsigned kmutex_release_all(struct kmutex *m)
{
    uint64_t flags = spin_lock_irqsave(&km_guard);   /* ৩৪ঙ-১ */
    unsigned d = 0;
    if (m->owner == CUR || !CUR) {
        d = m->depth;
        m->depth = 0;
        m->owner = NULL;
    }
    spin_unlock_irqrestore(&km_guard, flags);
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
