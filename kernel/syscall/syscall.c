/* rozOS — syscall-এর প্রবেশ ও ডিসপ্যাচ (rozos/syscall.h দেখুন) */

#include <stdint.h>
#include <stddef.h>
#include <rozos/syscall.h>
#include <rozos/sched.h>
#include <rozos/errno.h>
#include <arch/x86_64/cpu.h>
#include <arch/x86_64/gdt.h>
#include <arch/x86_64/idt.h>

#define MSR_EFER   0xC0000080
#define MSR_STAR   0xC0000081
#define MSR_LSTAR  0xC0000082
#define MSR_FMASK  0xC0000084
#define EFER_SCE   (1ULL << 0)

/* syscall-এ ঢোকার সময় মোছা RFLAGS বিট: TF, IF, DF, IOPL, NT, AC */
#define SYSCALL_FMASK 0x47700ULL

extern char syscall_entry[];

static syscall_fn_t table[SYSCALL_MAX];
static const char *names[SYSCALL_MAX];
static volatile uint64_t calls;

void syscall_register(unsigned nr, syscall_fn_t fn, const char *name)
{
    if (nr < SYSCALL_MAX) {
        table[nr] = fn;
        names[nr] = name;
    }
}

uint64_t syscall_count(void) { return calls; }

/* ধাপ ২০ঘ: যে syscall কারও অপেক্ষার অবস্থা বদলায় না (শুধু পড়া/সময়/অপেক্ষা) — শেষে sched_event নয় */
static int quiet_syscall(uint64_t nr)
{
    switch (nr) {
    case 4: case 5: case 6: case 7: case 8:          /* stat fstat lstat poll lseek */
    case 23: case 24: case 35: case 39: case 63:      /* select sched_yield nanosleep getpid uname */
    case 79: case 96: case 99: case 102: case 110:    /* getcwd gettimeofday sysinfo getuid getppid */
    case 186: case 201: case 204: case 228: case 230: /* gettid time sched_getaffinity clock_gettime clock_nanosleep */
    case 270: case 271: case 309: case 318:           /* pselect6 ppoll getcpu getrandom */
    case 509: case 511: case 512:                     /* proclist kcmd sysstat */
        return 1;
    }
    return 0;
}

void syscall_dispatch(struct interrupt_frame *f)
{
    uint64_t nr = f->rax;

    calls++;
    {
        struct thread *t = sched_current();
        if (t) t->sys_nr = nr;                   /* ধাপ ১৬খ-১: SA_RESTART-এ আবার চালাতে */
    }
    if (nr < SYSCALL_MAX && table[nr]) {
        f->rax = (uint64_t)table[nr](f, f->rdi, f->rsi, f->rdx, f->r10, f->r8, f->r9);
    } else {
        f->rax = (uint64_t)(int64_t)-ENOSYS;
    }
    /* ধাপ ২০ঘ: write/read/close/send/kill ... অন্য কারও অপেক্ষার শর্ত বদলে থাকতে পারে
     * (pipe, pty, unix socket, প্রসেস শেষ) — ঘুমন্তরা জেগে আবার দেখে */
    if (!quiet_syscall(nr)) sched_event();
}

/* syscall_entry.S থেকে: IF = 1 অবস্থায় আসে, IF = 0 করে ফেরে */
void syscall_fast_entry(struct interrupt_frame *f)
{
    unsigned cpu = sched_this_cpu();
    struct thread *t = sched_current();
    if (t) t->entry_cpu = (int)cpu;
    if (cpu != 0) {                              /* ধাপ ২০খ: কার্নেলের কাজ CPU 0-তে */
        cpu_cli();
        sched_migrate_cpu0();
        cpu_sti();
    }
    syscall_dispatch(f);
    cpu_cli();
    sched_return_to_user(f);
}

/* int 0x80: interrupt gate IF মুছে দেয় — লম্বা syscall-এ ইন্টারাপ্ট আটকে না রাখতে চালু করা।
 * ফেরার আগে শিডিউলিং idt.c-র user-return hook করে। */
static void int80_handler(struct interrupt_frame *f)
{
    cpu_sti();
    syscall_dispatch(f);
    cpu_cli();
}

/* প্রতি কোরের syscall MSR (ধাপ ২০ক: AP-তেও — আগে syscall_init-এর ভেতরে ছিল) */
void syscall_init_cpu(void)
{
    uint64_t star = ((uint64_t)(GDT_KERNEL_DATA | 3) << 48) | ((uint64_t)GDT_KERNEL_CODE << 32);

    cpu_wrmsr(MSR_EFER, cpu_rdmsr(MSR_EFER) | EFER_SCE);
    cpu_wrmsr(MSR_STAR, star);
    cpu_wrmsr(MSR_LSTAR, (uint64_t)(uintptr_t)syscall_entry);
    cpu_wrmsr(MSR_FMASK, SYSCALL_FMASK);
}

void syscall_init(void)
{
    /* sysret: CS = STAR[63:48] + 16, SS = STAR[63:48] + 8 → 0x13 থেকে user code 0x23, user data 0x1B
     * syscall: CS = STAR[47:32], SS = +8 → kernel code 0x08, kernel data 0x10
     * ধাপ ১৯ট: ওপরের অংশে RPL 3 আগেই বসানো (0x10 | 3)। Intel/QEMU sysret-এ SS-এর RPL নিজে
     * 3 করে, AMD করে না → প্রোগ্রাম SS=0x18 নিয়ে চলত, তার মাঝে ইন্টারাপ্ট এলে ফেরার iretq
     * #GP(0x18) দিত (আসল Ryzen-এ ডেস্কটপ, KVM-এ কার্নেল বিল্ড)। Linux-ও STAR-এ RPL 3 রাখে। */
    syscall_init_cpu();

    idt_register_handler(SYSCALL_VECTOR, int80_handler);
    idt_set_gate_options(SYSCALL_VECTOR, 0, 3);

    sys_fs_register();
    sys_proc_register();
    sys_mm_register();
    sys_net_register();
}
