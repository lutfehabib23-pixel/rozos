/* rozOS — syscall-এর প্রবেশ ও ডিসপ্যাচ (rozos/syscall.h দেখুন) */

#include <rozos/clock.h>
#include <rozos/timer.h>
#include <rozos/vmm.h>
#include <rozos/proc.h>
#include <stdint.h>
#include <stddef.h>
#include <rozos/syscall.h>
#include <rozos/seccomp.h>
#include <rozos/sched.h>
#include <rozos/smp.h>                          /* ধাপ ৩৭য: SMP_MAX_CPUS */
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
static volatile uint64_t calls;             /* ধাপ ৩৭য: আর বাড়ে না — নিচের কোর-প্রতি ঘর (পুরোনো নাম রাখা) */
/* ধাপ ৩৭য: গোনা কোর-প্রতি আলাদা cache line-এ। আগে সব কোর প্রতি syscall-এ একই বৈশ্বিক ঘরে লিখত (calls++,
 * ap_calls++) — ১৬ কোরে সেই cache line কোর থেকে কোরে ছোটাছুটি করত, lock-ছাড়া getppid-ও মাত্র ~২ গুণ বাড়ত।
 * পড়ার সময় (syscall_count ইত্যাদি) সব কোর যোগ করা হয়। */
struct sc_pcpu { uint64_t calls, ap, apk, nobkl; uint64_t pad[4]; } __attribute__((aligned(64)));
static struct sc_pcpu sc_pc[SMP_MAX_CPUS];
#define SC_PC() (&sc_pc[sched_this_cpu() % SMP_MAX_CPUS])
static uint64_t sc_sum(int k)
{
    uint64_t s = 0;
    unsigned i;
    for (i = 0; i < SMP_MAX_CPUS; i++)
        s += k == 0 ? sc_pc[i].calls : k == 1 ? sc_pc[i].ap : k == 2 ? sc_pc[i].apk : sc_pc[i].nobkl;
    return s;
}
static uint8_t nobkl[SYSCALL_MAX];          /* ধাপ ৩৪ঙ-৩: ১ = BKL ছাড়া */
static int nobkl_mode = -1;                 /* -1 = এখনো দেখা হয়নি; ০ = `bklall` বা nosmpk */
static volatile uint64_t nobkl_calls;

void syscall_set_nobkl(unsigned nr)
{
    if (nr < SYSCALL_MAX) nobkl[nr] = 1;
}

uint64_t syscall_nobkl_count(void) { return nobkl_calls + sc_sum(3); }

/* ধাপ ৩৭ফ: নাম (kmon locks) */
const char *syscall_name(unsigned nr) { return nr < SYSCALL_MAX ? names[nr] : NULL; }

void syscall_register(unsigned nr, syscall_fn_t fn, const char *name)
{
    if (nr < SYSCALL_MAX) {
        table[nr] = fn;
        names[nr] = name;
    }
}

uint64_t syscall_count(void) { return calls + sc_sum(0); }

/* ধাপ ২০ঘ: যে syscall কারও অপেক্ষার অবস্থা বদলায় না (শুধু পড়া/সময়/অপেক্ষা) — শেষে sched_event নয় */
static int quiet_syscall(uint64_t nr)
{
    switch (nr) {
    case 4: case 5: case 6: case 7: case 8:          /* stat fstat lstat poll lseek */
    case 23: case 24: case 35: case 39: case 63:      /* select sched_yield nanosleep getpid uname */
    case 79: case 96: case 99: case 102: case 110:    /* getcwd gettimeofday sysinfo getuid getppid */
    case 95: case 104: case 107: case 108: case 115: case 118: case 120:   /* ধাপ ৪২ড: umask getgid geteuid getegid getgroups getres[ug]id */
    case 186: case 201: case 204: case 228: case 230: /* gettid time sched_getaffinity clock_gettime clock_nanosleep */
    case 270: case 271: case 309: case 318:           /* pselect6 ppoll getcpu getrandom */
    case 232: case 281:                               /* ধাপ ৪০জ: epoll_wait epoll_pwait */
    case 509: case 511: case 512:                     /* proclist kcmd sysstat */
    /* ধাপ ৪১খ: mmap mprotect munmap brk madvise futex — মেমোরি আর futex-এর অপেক্ষা কখনো এই ঘটনায় নয় (futex-এর
     * নিজের তালিকা)। আগে প্রতিটা futex আর mmap সব প্রোগ্রামের poll জাগাত */
    case 9: case 10: case 11: case 12: case 28: case 202:
        return 1;
    }
    return 0;
}

void syscall_dispatch(struct interrupt_frame *f)
{
    uint64_t nr = f->rax;

    SC_PC()->calls++;                            /* ধাপ ৩৭য: আগে বৈশ্বিক calls++ */
    {
        struct thread *t = sched_current();
        if (t) t->sys_nr = nr;                   /* ধাপ ১৬খ-১: SA_RESTART-এ আবার চালাতে */
        if (t) t->fs_user = 0;                   /* ধাপ ৪২ঢ: user_path() বসায় */
        if (t) t->ev_told = 0;                   /* ধাপ ৪১খ */
        if (t) t->bkl_sys = (uint16_t)(nr < SYSCALL_MAX ? nr + 1 : 0);   /* ধাপ ৩৭ফ: BKL-এর মাপ */
    }
    if (nr < SYSCALL_MAX && table[nr]) {
        f->rax = (uint64_t)table[nr](f, f->rdi, f->rsi, f->rdx, f->r10, f->r8, f->r9);
        if (sched_current()) sched_current()->fs_user = 0;   /* ধাপ ৪২ঢ: পরে এই থ্রেডে কার্নেলের নিজের ফাইলের কাজ (crash লগ) আটকায় না */
    } else {
        f->rax = (uint64_t)(int64_t)-ENOSYS;
    }
    /* ধাপ ২০ঘ: write/read/close/send/kill ... অন্য কারও অপেক্ষার শর্ত বদলে থাকতে পারে
     * (pipe, pty, unix socket, প্রসেস শেষ) — ঘুমন্তরা জেগে আবার দেখে */
    if (!quiet_syscall(nr)) {
        struct thread *t = sched_current();
        if (!t || !t->ev_told) sched_event();    /* ধাপ ৪১খ: pipe/socket/ফাইলের পড়া-লেখা নিজেই ঠিক চাবিতে জানিয়েছে */
    }
}

/* ধাপ ২০চ: কিছু syscall যে কোরে ডাকা হয়েছে সেখানেই (CPU 0-তে যাওয়া-আসা নয়)।
 * শর্ত: কোনো lock নয়, কোনো বরাদ্দ নয়, শুধু এই থ্রেড/প্রসেসের নিজের তথ্য বা বৈশ্বিক ঘড়ি পড়া;
 * ইউজার-মেমোরিতে লেখা ap_copy_user দিয়ে — ফল্ট হলে 0 ফেরত = CPU 0-তে সাধারণ পথে আবার চলবে।
 * getpid(39) getppid(110) gettid(186) sched_yield(24) clock_gettime(228) getcpu(309)।
 * বুট অপশন `noapsys` = সবই আগের মতো CPU 0-তে। */
int ap_copy_user(void *udst, const void *src, size_t len);   /* ap_copy.S */
int kernel_cmdline_has(const char *word);                     /* main.c */
static int ap_sys_mode = -1;                                  /* -1 = এখনো দেখা হয়নি */
static volatile uint64_t ap_calls;
static volatile uint64_t ap_kernel_calls;                     /* ধাপ ৩৪ঙ-২: AP-তে BKL নিয়ে পুরো syscall */

uint64_t syscall_ap_count(void) { return ap_calls + ap_kernel_calls + sc_sum(1) + sc_sum(2); }   /* ৩৭য: কোর-প্রতি যোগ */
uint64_t syscall_ap_kernel_count(void) { return ap_kernel_calls + sc_sum(2); }

static int ap_user_dst(uint64_t a, size_t len)
{
    return a >= USER_MIN_ADDR && a + len >= a && a + len <= VMM_USER_TOP;
}

static int ap_syscall(struct interrupt_frame *f, unsigned cpu)
{
    struct thread *t = sched_current();
    if (!t || !t->proc) return 0;
    switch (f->rax) {
    case SYS_getpid:  f->rax = (uint64_t)(int64_t)t->proc->pid; return 1;
    case 110:         f->rax = (uint64_t)(int64_t)t->proc->ppid; return 1;            /* getppid */
    case 186:         f->rax = (uint64_t)(int64_t)(t->utid ? t->utid : t->proc->pid); return 1;   /* gettid */
    case SYS_sched_yield:
        sched_ipi_resched();                     /* ইউজারে ফেরার মুখে এই কোরেই পালা বদল */
        f->rax = 0;
        return 1;
    case SYS_clock_gettime: {
        struct { int64_t sec, nsec; } ts;
        uint64_t ns = timer_uptime_ns();
        if (f->rdi == 0) {                       /* CLOCK_REALTIME */
            int64_t ms = clock_unix_time_ms();
            ts.sec = ms / 1000;
            ts.nsec = (ms % 1000) * 1000000 + (int64_t)(ns % 1000000ULL);
        } else if (f->rdi == 1) {                /* CLOCK_MONOTONIC */
            ts.sec = (int64_t)(ns / 1000000000ULL);
            ts.nsec = (int64_t)(ns % 1000000000ULL);
        } else {
            return 0;                            /* বাকি ঘড়ি CPU 0-তে (EINVAL সেখানেই) */
        }
        if (!ap_user_dst(f->rsi, sizeof(ts)) || ap_copy_user((void *)(uintptr_t)f->rsi, &ts, sizeof(ts)) < 0) return 0;
        f->rax = 0;
        return 1;
    }
    case 309: {                                  /* getcpu */
        uint32_t c = cpu, node = 0;
        if (f->rdi && (!ap_user_dst(f->rdi, 4) || ap_copy_user((void *)(uintptr_t)f->rdi, &c, 4) < 0)) return 0;
        if (f->rsi && (!ap_user_dst(f->rsi, 4) || ap_copy_user((void *)(uintptr_t)f->rsi, &node, 4) < 0)) return 0;
        f->rax = 0;
        return 1;
    }
    }
    return 0;
}

/* syscall_entry.S থেকে: IF = 1 অবস্থায় আসে, IF = 0 করে ফেরে */
void syscall_fast_entry(struct interrupt_frame *f)
{
    unsigned cpu = sched_this_cpu();
    struct thread *t = sched_current();
    if (t) t->entry_cpu = (int)cpu;
    /* ধাপ ৪০থ: নিচের কোনো পথেই (AP-র দ্রুত পথ, BKL ছাড়া, BKL-এ) ঢোকার আগে */
    if (t && t->proc && t->proc->seccomp && !seccomp_check(t->proc, f)) {
        cpu_cli();
        sched_return_to_user(f);
        return;
    }
    if (cpu != 0) {                              /* ধাপ ২০খ: কার্নেলের কাজ CPU 0-তে */
        if (ap_sys_mode < 0) ap_sys_mode = !kernel_cmdline_has("noapsys");
        if (ap_sys_mode && ap_syscall(f, cpu)) { /* ধাপ ২০চ: এই কোরেই হয়ে গেল */
            SC_PC()->calls++;                    /* ধাপ ৩৭য: কোর-প্রতি (আগে calls++, ap_calls++) */
            SC_PC()->ap++;
            cpu_cli();
            sched_return_to_user(f);
            return;
        }
        if (!sched_smp_kernel()) {               /* nosmpk: ২০খ-র নিয়ম */
            cpu_cli();
            sched_migrate_cpu0();
            cpu_sti();
        } else {
            SC_PC()->apk++;                      /* ধাপ ৩৭য: আগে ap_kernel_calls++ */
        }
    }
    if (nobkl_mode < 0) nobkl_mode = sched_smp_kernel() && !kernel_cmdline_has("bklall");
    if (nobkl_mode && f->rax < SYSCALL_MAX && nobkl[f->rax]) {
        SC_PC()->nobkl++;                        /* ধাপ ৩৭য: কোর-প্রতি; ধাপ ৩৪ঙ-৩: নিজের lock-ওয়ালা syscall — BKL ছাড়া, সমান্তরালে */
    } else {
        sched_bkl_enter();                       /* ধাপ ৩৪ঙ-২: যে কোরেই হোক, কার্নেলে একসাথে একটাই */
    }
    syscall_dispatch(f);
    cpu_cli();
    sched_return_to_user(f);                     /* BKL এখানে ছাড়ে */
}

/* int 0x80: interrupt gate IF মুছে দেয় — লম্বা syscall-এ ইন্টারাপ্ট আটকে না রাখতে চালু করা।
 * ফেরার আগে শিডিউলিং idt.c-র user-return hook করে। */
static void int80_handler(struct interrupt_frame *f)
{
    struct thread *t = sched_current();
    cpu_sti();
    if (!t || !t->proc || !t->proc->seccomp || seccomp_check(t->proc, f)) {   /* ধাপ ৪০থ */
        sched_bkl_enter();                       /* ধাপ ৩৪ঙ-২ (ছাড়ে user-return hook) */
        syscall_dispatch(f);
    }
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
    cred_register();                             /* ধাপ ৪২ড */
    sys_mm_register();
    sys_net_register();
    /* ধাপ ৩৪ঙ-৩: BKL ছাড়া — read/write (শুধু pipe; বাকি fd vfs-এ BKL নেয়), futex, ঘুম/সময়/নিজের তথ্য */
    {
        /* ৩৪ঙ-৩খ: brk 12, mmap 9, munmap 11, mprotect 10 (mm_lock; ভাগ করা পেজ/ফাইলে নিজেই BKL নেয়) */
        /* ৩৪ঙ-৩খ: poll 7, select 23 (pipe/unix নিজেরা দেখে, বাকি fd-র poll BKL-এ) */
        /* ৩৪ঙ-৪: ফাইলের syscall — open 2, close 3, stat 4, fstat 5, lseek 8, pread64 17, pwrite64 18,
         * readv 19, writev 20, dup 32, dup2 33, fcntl 72, fsync 74, fdatasync 75, truncate 76, getcwd 79,
         * chdir 80, rename 82, mkdir 83, rmdir 84, unlink 87, getdents64 217 (vfs_lock-এ; ডিভাইস/socket-এর
         * op vfs নিজে BKL নিয়ে ডাকে) */
        /* ৩৪ঙ-৫: socket — socket 41, connect 42, accept 43, sendto 44, recvfrom 45, shutdown 48, bind 49,
         * listen 50, getsockname 51, getpeername 52, setsockopt 54, getsockopt 55, accept4 288;
         * ৪০ছ: sendmsg 46, recvmsg 47, socketpair 53
         * (lwIP: net_lock; Unix socket: unix_lock)
         * ৪০জ: epoll_create 213/291, epoll_wait 232, epoll_ctl 233, epoll_pwait 281, eventfd 284/290 (নিজের lock) */
        static const unsigned free_nr[] = { 0, 1, 24, 35, 39, 110, 186, 202, 228, 309, 318, 9, 10, 11, 12, 7, 23,
                                            2, 3, 4, 5, 8, 17, 18, 19, 20, 32, 33, 72, 74, 75, 76, 79, 80, 82,
                                            83, 84, 87, 217,
                                            41, 42, 43, 44, 45, 48, 49, 50, 51, 52, 54, 55, 288, 46, 47, 53,
                                            213, 232, 233, 281, 284, 290, 291,
                                            16 /* ৪১খ: ioctl — নিজে BKL নেয় */,
                                            73 /* ৪১ছ: flock — অপেক্ষা করতে পারে, নিজের lock-এ চলে */,
                                            102, 104, 107, 108 /* ৪২ড: একটা সংখ্যা পড়া */ };
        unsigned i;
        for (i = 0; i < sizeof(free_nr) / sizeof(free_nr[0]); i++) syscall_set_nobkl(free_nr[i]);
    }
}
