/* rozOS — ধাপ ২০ক: SMP — সব কোর জাগানো, প্রতি-কোর ভিত্তি, IPI (rozos/smp.h দেখুন)
 *
 * কৌশল (claude/rozos-phase20-smp-plan.md): আগে কোর জাগিয়ে স্থির করা (২০ক), তারপর
 * Big Kernel Lock দিয়ে সব কোরে শিডিউল (২০খ)। এখানে কোনো AP কার্নেলের সাধারণ তথ্য
 * (থ্রেড, VFS, heap) ছোঁয় না — শুধু নিজের struct smp_cpu, LAPIC, আর IPI-র গণনা। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/smp.h>
#include <rozos/spinlock.h>
#include <rozos/boot.h>
#include <rozos/bootinfo.h>
#include <rozos/heap.h>
#include <rozos/pmm.h>
#include <rozos/printf.h>
#include <rozos/string.h>
#include <rozos/timer.h>
#include <rozos/sched.h>
#include <rozos/syscall.h>
#include "apic.h"
#include "gdt.h"
#include "idt.h"
#include "cpu.h"
#include <rozos/cpusec.h>         /* ধাপ ৩৯জ */

#define AP_STACK_SIZE   (32 * 1024)
#define AP_IST_SIZE     (16 * 1024)          /* gdt.c-র IST_STACK_SIZE-এর সমান */
#define AP_TIMER_HZ     100                  /* ২০ক: শুধু "বেঁচে আছে" দেখানো; ২০খ-এ শিডিউলের হার */
#define AP_WAIT_MS      2000                 /* সব AP-র সাড়ার জন্য মোট অপেক্ষা */

#define MSR_PAT            0x277
#define MSR_GS_BASE        0xC0000101
#define MSR_KERNEL_GS_BASE 0xC0000102
#define CR0_MP (1ULL << 1)
#define CR0_EM (1ULL << 2)
#define CR0_TS (1ULL << 3)
#define CR4_OSFXSR     (1ULL << 9)
#define CR4_OSXMMEXCPT (1ULL << 10)

extern char smp_ap_start[];
void smp_ap_main(struct smp_cpu *c);
void *sched_new_cpu_local(void);              /* sched.c: শূন্য struct cpu_local (GS_BASE) */

static struct smp_cpu cpus[SMP_MAX_CPUS];
static unsigned ncpu = 1;                     /* BSP সবসময় */
static volatile uint32_t nonline = 1;
static uint64_t bsp_pat;
static int ipi_ready;
static spinlock_t tlb_lock = SPINLOCK_INIT;
static volatile uint32_t tlb_acks;
/* ধাপ ৩৪ঙ-৩খ: কোন কোরের TLB মোছা বাকি — IPI হ্যান্ডলার বা (ইন্টারাপ্ট বন্ধ রেখে) tlb_lock-এর জন্য
 * অপেক্ষমাণ কোর নিজেই মুছে ack দেয়। BKL ছাড়া munmap/mprotect এখন দুই কোরে একসাথে হতে পারে —
 * আগে দ্বিতীয়জন ইন্টারাপ্ট বন্ধ রেখে tlb_lock-এ ঘুরত, প্রথমজন তার ack-এর জন্য ~১ সেকেন্ড অপেক্ষা করত। */
static volatile uint32_t tlb_pending[SMP_MAX_CPUS];
static inline void write_cr3(uint64_t v);

static void tlb_service_self(void)
{
    unsigned me = smp_this_index();
    if (me < SMP_MAX_CPUS && atomic_xchg32(&tlb_pending[me], 0)) {
        write_cr3(cpu_read_cr3());
        atomic_inc64(&smp_this_cpu()->ipi_tlb);
        atomic_inc32(&tlb_acks);
    }
}

static inline void write_cr0(uint64_t v) { __asm__ __volatile__("mov %0, %%cr0" : : "r"(v) : "memory"); }
static inline void write_cr4(uint64_t v) { __asm__ __volatile__("mov %0, %%cr4" : : "r"(v) : "memory"); }
static inline void write_cr3(uint64_t v) { __asm__ __volatile__("mov %0, %%cr3" : : "r"(v) : "memory"); }

unsigned smp_cpu_count(void)  { return ncpu; }
unsigned smp_online_count(void) { return atomic_load32(&nonline); }

struct smp_cpu *smp_cpu(unsigned index)
{
    return index < ncpu ? &cpus[index] : NULL;
}

struct smp_cpu *smp_this_cpu(void)
{
    uint32_t id;
    unsigned i;
    if (ncpu == 1 || !apic_active()) return &cpus[0];
    id = lapic_id();
    for (i = 0; i < ncpu; i++) {
        if (cpus[i].lapic_id == id) return &cpus[i];
    }
    return &cpus[0];
}

unsigned smp_this_index(void) { return smp_this_cpu()->index; }

/* ---------- IPI হ্যান্ডলার (যেকোনো কোরে) ---------- */

static void ipi_resched_handler(struct interrupt_frame *f)
{
    (void)f;
    atomic_inc64(&smp_this_cpu()->ipi_resched);
    sched_ipi_resched();                     /* ধাপ ২০খ */
    lapic_eoi();
}

static void ipi_tlb_handler(struct interrupt_frame *f)
{
    (void)f;
    tlb_service_self();                      /* global-নয় এমন সব TLB এন্ট্রি মোছা (৩৪ঙ-৩খ: একবারই) */
    lapic_eoi();
}

static void ipi_stop_handler(struct interrupt_frame *f)
{
    struct smp_cpu *c = smp_this_cpu();
    (void)f;
    atomic_inc64(&c->ipi_stop);
    c->state = SMP_STOPPED;
    lapic_eoi();
    cpu_halt_forever();
}

void smp_ap_timer_tick(void)
{
    atomic_inc64(&smp_this_cpu()->timer_ticks);
    sched_ap_tick();                         /* ধাপ ২০খ: সময়-ভাগ */
}

/* ---------- AP-র C অংশ (নিজের স্ট্যাকে, কার্নেলের CR3-এ) ---------- */

void smp_ap_main(struct smp_cpu *c)
{
    /* SSE (entry.S-এ BSP-র মতো): CR0.EM = 0, MP = 1, TS = 0; CR4.OSFXSR | OSXMMEXCPT */
    write_cr0((cpu_read_cr0() & ~(CR0_EM | CR0_TS)) | CR0_MP | (1ULL << 16));   /* ৩৪ঙ-৬: WP (COW) */
    write_cr4(cpu_read_cr4() | CR4_OSFXSR | CR4_OSXMMEXCPT);
    __asm__ __volatile__("fninit");
    sched_fpu_cpu_init();                    /* ধাপ ৩২খ: XSAVE/AVX (BSP-র একই XCR0) */
    cpusec_cpu_init();                       /* ধাপ ৩৯জ: SMEP/SMAP (BSP-র মতো) */

    gdt_init_cpu(c->index, (uint64_t *)c->gdt, (struct tss *)c->tss, (uint8_t *)c->ist, AP_IST_SIZE);
    idt_load();
    cpu_wrmsr(MSR_PAT, bsp_pat);             /* WC ফ্রেমবাফার ইত্যাদি — BSP-র মতো */
    syscall_init_cpu();
    cpu_wrmsr(MSR_GS_BASE, (uint64_t)(uintptr_t)c->gs_local);
    cpu_wrmsr(MSR_KERNEL_GS_BASE, 0);

    if (!apic_init_ap(AP_TIMER_HZ)) {
        c->state = SMP_FAILED;
        cpu_halt_forever();
    }
    c->online_ms = timer_uptime_ms();
    atomic_inc32(&nonline);
    atomic_store32(&c->state, SMP_ONLINE);

    /* ২০খ: শিডিউলার চালু হলে এই কোরও থ্রেড চালায় (sched.c); নইলে ঘুম, টাইমার/IPI এলে জাগা */
    sched_ap_idle_loop(&c->wakeups);
}

/* ---------- বুটে জাগানো (BSP) ---------- */

static int cmdline_word(const char *word)
{
    const char *c = bootinfo()->cmdline;
    size_t n = strlen(word);
    while (*c) {
        while (*c == ' ') c++;
        if (!strncmp(c, word, n) && (c[n] == ' ' || c[n] == '\0')) return 1;
        while (*c && *c != ' ') c++;
    }
    return 0;
}

static int prepare_ap(struct smp_cpu *c)
{
    uint8_t *stack = (uint8_t *)kmalloc(AP_STACK_SIZE);
    c->stack = stack;
    c->ist = kmalloc(3 * AP_IST_SIZE);
    /* ধাপ ৩৬ম: GDT আর TSS নিজের একটা পুরো পেজে (আগে kzalloc — অন্য heap বস্তুর পাশে) */
    {
        uint64_t ph = pmm_alloc_zeroed_page();
        c->gdt = ph ? pmm_phys_to_virt(ph) : NULL;
        c->tss = c->gdt ? (uint8_t *)c->gdt + GDT_PAGE_TSS_OFF : NULL;
    }
    c->gs_local = sched_new_cpu_local();
    if (!stack || !c->ist || !c->gdt || !c->tss || !c->gs_local) return 0;
    sched_register_cpu(c->index, c->gs_local, (uint8_t *)c->tss + 4);   /* ধাপ ২০খ: TSS rsp0 = offset 4 */
    c->boot_cr3 = cpu_read_cr3();
    c->boot_stack = ((uint64_t)(uintptr_t)(stack + AP_STACK_SIZE)) & ~15ULL;
    return 1;
}

int smp_init(char *msg, unsigned msg_size)
{
    volatile struct limine_mp_response *r = limine_mp_req.response;
    unsigned i, asked = 0, failed = 0;
    uint64_t start;

    memset(cpus, 0, sizeof(cpus));
    cpus[0].index = 0;
    cpus[0].state = SMP_ONLINE;
    cpus[0].lapic_id = apic_active() ? lapic_id() : 0;
    ncpu = 1;
    nonline = 1;

    if (apic_active()) {
        idt_register_handler(SMP_VEC_RESCHED, ipi_resched_handler);
        idt_register_handler(SMP_VEC_TLB, ipi_tlb_handler);
        idt_register_handler(SMP_VEC_STOP, ipi_stop_handler);
        ipi_ready = 1;
    }

    if (!r || !r->cpus || r->cpu_count <= 1 || !apic_active()) {
        ksnprintf(msg, msg_size, "SMP: 1 CPU%s", !apic_active() ? " (no APIC)" : !r ? " (bootloader gave no CPU list)" : "");
        return 1;
    }
    if (cmdline_word("nosmp")) {
        ksnprintf(msg, msg_size, "SMP: %llu CPUs found, only CPU 0 used (nosmp)", (unsigned long long)r->cpu_count);
        for (i = 0; i < r->cpu_count && ncpu < SMP_MAX_CPUS; i++) {
            struct limine_mp_info *mi = r->cpus[i];
            if (mi->lapic_id == r->bsp_lapic_id) continue;
            cpus[ncpu].index = ncpu;
            cpus[ncpu].lapic_id = mi->lapic_id;
            cpus[ncpu].processor_id = mi->processor_id;
            cpus[ncpu].state = SMP_OFF;
            ncpu++;
        }
        return 1;
    }

    bsp_pat = cpu_rdmsr(MSR_PAT);
    for (i = 0; i < r->cpu_count; i++) {
        struct limine_mp_info *mi = r->cpus[i];
        struct smp_cpu *c;
        if (mi->lapic_id == r->bsp_lapic_id) {
            cpus[0].processor_id = mi->processor_id;
            continue;
        }
        if (ncpu >= SMP_MAX_CPUS) break;
        c = &cpus[ncpu];
        c->index = ncpu;
        c->lapic_id = mi->lapic_id;
        c->processor_id = mi->processor_id;
        ncpu++;
        if (!prepare_ap(c)) {
            c->state = SMP_FAILED;
            failed++;
            continue;
        }
        c->state = SMP_STARTING;
        mi->extra_argument = (uint64_t)(uintptr_t)c;
        cpu_mfence();
        mi->goto_address = (limine_goto_address)(void *)smp_ap_start;   /* এখনই AP ছোটে */
        cpu_mfence();
        asked++;
    }

    /* সাড়ার অপেক্ষা (টাইমার চলছে; না চললে rdtsc-র সীমা) */
    start = timer_uptime_ms();
    {
        uint64_t t0 = cpu_rdtsc();
        for (;;) {
            unsigned waiting = 0;
            for (i = 1; i < ncpu; i++) if (atomic_load32(&cpus[i].state) == SMP_STARTING) waiting++;
            if (!waiting) break;
            if (timer_uptime_ms() - start > AP_WAIT_MS || cpu_rdtsc() - t0 > 20000000000ULL) {
                for (i = 1; i < ncpu; i++) {
                    if (cpus[i].state == SMP_STARTING) { cpus[i].state = SMP_FAILED; failed++; }
                }
                break;
            }
            cpu_pause();
        }
    }
    {
        unsigned bad = 0;
        for (i = 1; i < ncpu; i++) bad += cpus[i].state == SMP_FAILED;
        ksnprintf(msg, msg_size, "SMP: %u of %u CPUs online%s", (unsigned)smp_online_count(), ncpu,
                  bad ? " - some cores did not answer (see kmon cpus)" : "");
        (void)asked;
        (void)failed;
        return bad ? -(int)smp_online_count() : (int)smp_online_count();
    }
}

/* ---------- IPI পাঠানো ---------- */

int smp_send_resched(unsigned index)
{
    if (!ipi_ready || index >= ncpu || cpus[index].state != SMP_ONLINE) return -1;
    lapic_send_ipi(cpus[index].lapic_id, SMP_VEC_RESCHED);
    return 0;
}

int smp_tlb_shootdown(void)
{
    return smp_tlb_shootdown_mask(~0ULL);
}

/* ধাপ ৩৪ঙ-৫: শুধু mask-এর কোরগুলোতে (বিট i = কোর i; ৬৩ নম্বর বিট ৬৩-র পরের সব কোরও বোঝায়) */
int smp_tlb_shootdown_mask(uint64_t mask)
{
    static uint8_t sent[SMP_MAX_CPUS];           /* tlb_lock-এর ভেতরে */
    unsigned i, want = 0, me;
    uint64_t f, t0;
    int got;
    if (!ipi_ready || smp_online_count() <= 1) return 0;
    f = cpu_irq_save();
    while (!spin_trylock(&tlb_lock)) {       /* ৩৪ঙ-৩খ: অপেক্ষার সময় অন্যের অনুরোধ নিজেই মেটানো */
        tlb_service_self();
        cpu_pause();
    }
    me = smp_this_index();
    tlb_acks = 0;
    for (i = 0; i < ncpu && i < SMP_MAX_CPUS; i++) {
        sent[i] = 0;
        if (i == me || cpus[i].state != SMP_ONLINE) continue;
        if (!(mask & (1ULL << (i < 63 ? i : 63)))) continue;   /* ৩৪ঙ-৫ */
        atomic_store32(&tlb_pending[i], 1);
        sent[i] = 1;
        lapic_send_ipi(cpus[i].lapic_id, SMP_VEC_TLB);
        want++;
    }
    /* ৩৪ঙ-৫: "কতজন ack দিল" গোনা নয় — যাদের পাঠানো হলো তাদের নিজের pending শূন্য হয়েছে কিনা দেখা।
     * আগের কোনো সময়-পেরোনো (timeout) অনুরোধের বাকি pending অন্য কোর পরে মেটালে tlb_acks বাড়ত, আর
     * এই দফা ভাবত সবাই মুছেছে — অথচ আসল লক্ষ্য তখনো পুরোনো TLB-তে (সবাইকে পাঠালে চোখে পড়ত না) */
    t0 = cpu_rdtsc();
    got = 0;
    for (;;) {
        got = 0;
        for (i = 0; i < ncpu && i < SMP_MAX_CPUS; i++) {
            if (sent[i] && atomic_load32(&tlb_pending[i]) == 0) got++;
        }
        if ((unsigned)got >= want || cpu_rdtsc() - t0 >= 2000000000ULL) break;
        cpu_pause();
    }
    spin_unlock_irqrestore(&tlb_lock, f);
    return got;
}

void smp_stop_others(void)
{
    unsigned i, me;
    if (!ipi_ready || ncpu <= 1) return;
    me = smp_this_index();
    for (i = 0; i < ncpu; i++) {
        if (i != me && cpus[i].state == SMP_ONLINE) lapic_send_ipi(cpus[i].lapic_id, SMP_VEC_STOP);
    }
}

/* ---------- kmon "cpus" ---------- */

static const char *state_name(uint32_t s)
{
    switch (s) {
    case SMP_OFF: return "off";
    case SMP_STARTING: return "starting";
    case SMP_ONLINE: return "online";
    case SMP_FAILED: return "FAILED";
    case SMP_STOPPED: return "stopped";
    }
    return "?";
}

void smp_dump(int what)
{
    unsigned i;
    if (what == 1) {                          /* IPI পরীক্ষা: প্রতি AP-কে resched, গণনা বাড়ল কিনা */
        uint64_t before[SMP_MAX_CPUS], t0;
        unsigned ok = 0, sent = 0;
        for (i = 0; i < ncpu; i++) before[i] = cpus[i].ipi_resched;
        for (i = 1; i < ncpu; i++) if (smp_send_resched(i) == 0) sent++;
        t0 = timer_uptime_ms();
        while (timer_uptime_ms() - t0 < 50) cpu_pause();
        for (i = 1; i < ncpu; i++) {
            int got = cpus[i].ipi_resched > before[i];
            if (cpus[i].state == SMP_ONLINE) kprintf("  CPU %u: %s\n", i, got ? "answered" : "NO ANSWER");
            ok += got;
        }
        kprintf("IPI test: %u sent, %u answered\n", sent, ok);
        return;
    }
    if (what == 2) {
        unsigned want = smp_online_count() - 1;
        int got = smp_tlb_shootdown();
        kprintf("TLB shootdown: %u other CPUs, %d confirmed\n", want, got);
        return;
    }
    kprintf("CPU  LAPIC  ACPI  state     timer ticks   wakeups  IPIs (resched/tlb)  running\n");
    for (i = 0; i < ncpu; i++) {
        struct smp_cpu *c = &cpus[i];
        {
            struct thread *t = sched_cpu_current(i);
            const char *run = t ? t->name : "-";
            if (i == 0)
                kprintf("%3u  %5u  %4u  %-8s  %11llu  %8s  %llu/%llu              %s (%s)\n", i,
                        (unsigned)c->lapic_id, (unsigned)c->processor_id, state_name(c->state),
                        (unsigned long long)timer_ticks(), "-", (unsigned long long)c->ipi_resched,
                        (unsigned long long)c->ipi_tlb, run,
                        sched_smp_kernel() ? "devices, clock" : "kernel, devices, clock");
            else
                kprintf("%3u  %5u  %4u  %-8s  %11llu  %8llu  %llu/%llu              %s\n", i, (unsigned)c->lapic_id,
                        (unsigned)c->processor_id, state_name(c->state), (unsigned long long)c->timer_ticks,
                        (unsigned long long)c->wakeups, (unsigned long long)c->ipi_resched,
                        (unsigned long long)c->ipi_tlb, c->state == SMP_ONLINE ? run : "-");
        }
    }
    kprintf("%u of %u CPUs online. %s\n", (unsigned)smp_online_count(), ncpu,
            !sched_aps_enabled() ? "The other cores stay idle (nosmp / smpidle, or only one core)."
            : sched_smp_kernel() ? "Programs and the kernel run on every core (phase 34e-2, Big Kernel Lock)."
                                 : "Programs run on every core; the kernel's own work runs on CPU 0 (nosmpk).");
    {                                            /* ধাপ ৩৪ঙ-২ */
        uint64_t waits, takes = sched_bkl_stats(&waits);
        struct thread *o = sched_bkl_owner();
        extern uint64_t syscall_ap_kernel_count(void);
        extern uint64_t syscall_nobkl_count(void);
        kprintf("  big kernel lock: taken %llu, waited %llu, now held by %s; syscalls done on other cores: %llu\n",
                (unsigned long long)takes, (unsigned long long)waits, o ? o->name : "-",
                (unsigned long long)syscall_ap_kernel_count());
        kprintf("  syscalls without the big lock (34e-3..34e-5: files, pipe/unix, sockets, poll, futex, mmap, sleep, time): %llu\n",
                (unsigned long long)syscall_nobkl_count());
    }
    {                                            /* ধাপ ৩৪ঙ-৬ */
        extern uint64_t sched_irq_on_entries(uint64_t *first_ip);
        uint64_t ip, n = sched_irq_on_entries(&ip);
        if (n) kprintf("  scheduler entered with interrupts on: %llu times (first from 0x%llx) - fixed up\n",
                       (unsigned long long)n, (unsigned long long)kernel_link_addr(ip));
    }
    {                                            /* ধাপ ৩৪ঙ-৫: ইন্টারাপ্ট কোন কোরে */
        extern void pci_msi_dump(void);
        kprintf("  device interrupts per core:");
        for (i = 0; i < ncpu; i++) {
            if (cpus[i].state == SMP_ONLINE || i == 0) kprintf(" %u:%llu", i, (unsigned long long)cpus[i].dev_irqs);
        }
        kprintf("\n");
        pci_msi_dump();
    }
}
