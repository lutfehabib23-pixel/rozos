/* rozOS — ধাপ ৩৮ত: ptrace (debugger-এর জন্য; Linux x86-64-এর নম্বর আর আচরণ)
 *
 * কে কাকে ধরতে পারে: শুধু মা তার নিজের সন্তানকে — সন্তান নিজে PTRACE_TRACEME বলে (rozdbg: fork →
 * TRACEME → execve), অথবা মা PTRACE_ATTACH দেয় (নিজের সন্তানেই)। অন্য কারও প্রসেস, init, rozwm নয়।
 *
 * থামা (ptrace-stop): traced প্রসেসে কোনো signal পৌঁছানোর মুখে (proc_signal_deliver) সে থেমে যায়,
 * মা-র wait4 "থেমেছে, signal N" (WIFSTOPPED) পায়। তারপর মা PEEK/POKE/GETREGS/SETREGS করে
 * CONT বা SINGLESTEP দেয় — data = যে signal আসলে পৌঁছাবে (0 = বাদ)। SIGKILL কখনো থামায় না।
 *   int3 (breakpoint)  → SIGTRAP, si_code TRAP_BRKPT (rip = int3-এর পরের বাইট, Linux-এর মতো)
 *   single-step (TF)   → SIGTRAP, si_code TRAP_TRACE
 *   execve সফল         → SIGTRAP (নতুন প্রোগ্রামের প্রথম নির্দেশের আগে)
 *   ATTACH             → SIGSTOP
 * মেমোরিতে লেখা (breakpoint) fork-এ ভাগ হওয়া পেজে হলে আগে নিজস্ব কপি (vmm_ptrace_rw)।
 * মা শেষ হলে: PTRACE_O_EXITKILL থাকলে সন্তান শেষ, নইলে ছেড়ে দেওয়া (চলতে থাকে)।
 * সীমা (এখন): থামে শুধু যে থ্রেড signal নিল; একাধিক থ্রেডের বাকিরা চলতে থাকে। */
#include <stdint.h>
#include <stddef.h>
#include <rozos/proc.h>
#include <rozos/sched.h>
#include <rozos/syscall.h>
#include <rozos/uaccess.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/vmm.h>
#include <arch/x86_64/cpu.h>
#include <arch/x86_64/idt.h>

#define PTRACE_TRACEME     0
#define PTRACE_PEEKTEXT    1
#define PTRACE_PEEKDATA    2
#define PTRACE_PEEKUSER    3
#define PTRACE_POKETEXT    4
#define PTRACE_POKEDATA    5
#define PTRACE_CONT        7
#define PTRACE_KILL        8
#define PTRACE_SINGLESTEP  9
#define PTRACE_GETREGS     12
#define PTRACE_SETREGS     13
#define PTRACE_ATTACH      16
#define PTRACE_DETACH      17
#define PTRACE_SETOPTIONS  0x4200
#define PTRACE_GETSIGINFO  0x4202
#define PTRACE_O_EXITKILL  0x100000

#define RFLAGS_TF          0x100ULL
/* SETREGS-এ ইউজার যে বিট বদলাতে পারে (signal.c-র FIX_EFLAGS-এর মতো) */
#define USER_EFLAGS        (0x1ULL | 0x4ULL | 0x10ULL | 0x40ULL | 0x80ULL | 0x100ULL | 0x400ULL | 0x800ULL | \
                            0x10000ULL | 0x40000ULL | 0x200000ULL)
#define BIT(sig)           (1ULL << ((sig) - 1))
#define SIGTRAP_N          5

/* Linux-এর struct user_regs_struct (sys/user.h) — ২৭টা ৮-বাইটের ঘর */
struct k_user_regs {
    uint64_t r15, r14, r13, r12, rbp, rbx, r11, r10, r9, r8, rax, rcx, rdx, rsi, rdi, orig_rax;
    uint64_t rip, cs, eflags, rsp, ss, fs_base, gs_base, ds, es, fs, gs;
};

struct k_ptrace_siginfo {           /* siginfo_t-র প্রথম অংশ (১২৮ বাইট) */
    int32_t si_signo, si_errno, si_code, pad0;
    union {
        struct { int32_t pid; uint32_t uid; } kill;
        uint64_t addr;
        uint8_t raw[112];
    } u;
};

/* ---------- থামা আর ছাড়া ---------- */

static void wake_parent(struct process *p)
{
    struct process *parent = p->ppid ? proc_find(p->ppid) : NULL;
    if (!parent) return;
    if (parent->waiting && parent->nthreads > 1) {
        proc_wake_wait4_all(parent);
    } else if (parent->waiting && (parent->wait_thread || parent->thread)) {
        sched_wake(parent->wait_thread ? parent->wait_thread : parent->thread);
    }
    proc_send_signal(parent, SIGCHLD, p->pid, 5 /* CLD_TRAPPED */, p->pt_stopsig);
}

/* proc_signal_deliver থেকে (BKL ধরা, IF বন্ধ): signal sig পৌঁছানোর মুখে থামা; মা ছাড়লে ফেরে।
 * ফেরত: যে signal আসলে পৌঁছাবে (0 = কিছু না)। kill হলে ফেরার পরে ডাকা জায়গা শেষ করে। */
int ptrace_signal_stop(struct process *p, struct interrupt_frame *f, int sig, int code, uint64_t addr)
{
    struct thread *me = sched_current();
    uint64_t fl;
    p->pt_frame = f;
    p->pt_thread = me;
    p->pt_stopsig = sig;
    p->pt_sigcode = code;                        /* ধাপ ৪০ঘ: থ্রেড বা প্রসেসের — deliver বলে দেয় */
    p->pt_addr = addr;
    p->pt_resume_sig = 0;
    p->pt_reported = 0;
    p->pt_stopped = 1;
    wake_parent(p);
    fl = cpu_irq_save();
    while (p->pt_stopped && p->traced && !p->killed && !me->exit_req) {
        sched_block();
    }
    cpu_irq_restore(fl);
    p->pt_stopped = 0;
    p->pt_frame = NULL;
    p->pt_thread = NULL;
    sched_force_iret();                          /* debugger রেজিস্টার বদলাতে পারে — sysret নয়, পুরো iretq */
    sig = p->pt_resume_sig;                      /* CONT/STEP/DETACH-এর data, বা মা চলে গেলে ptrace_parent_gone-এর */
    if (sig < 0 || sig > NSIG_ROZ) sig = 0;
    return sig;
}

static void resume(struct process *c, int sig, int step)
{
    if (c->pt_frame) {
        if (step) c->pt_frame->rflags |= RFLAGS_TF;
        else c->pt_frame->rflags &= ~RFLAGS_TF;
    }
    c->pt_step = step;
    c->pt_resume_sig = sig;
    c->pt_stopped = 0;
    if (c->pt_thread) sched_wake(c->pt_thread);
}

/* int3 (#BP) বা single-step (#DB) ইউজার-মোডে — proc_user_fault থেকে। SIGTRAP জোর করে (handler
 * SIG_IGN বা mask থাকলেও, Linux-এর force_sig)। traced না হলে ডিফল্টে প্রসেস শেষ। */
void ptrace_trap(struct process *p, struct interrupt_frame *f)
{
    int code = f->vector == EXC_BREAKPOINT ? 1 /* TRAP_BRKPT */ : 2 /* TRAP_TRACE */;
    if (f->vector == EXC_DEBUG) {
        uint64_t dr6;
        __asm__ __volatile__("mov %%dr6, %0" : "=r"(dr6));
        __asm__ __volatile__("mov %0, %%dr6" : : "r"(0xFFFF0FF0ULL));
        (void)dr6;
        f->rflags &= ~RFLAGS_TF;                 /* এক ধাপ শেষ — debugger আবার চাইলে আবার */
        p->pt_step = 0;
    }
    if (p->sigact[SIGTRAP_N - 1].handler == 1 /* SIG_IGN */) p->sigact[SIGTRAP_N - 1].handler = 0;
    {   /* ধাপ ৪০ঘ: যে থ্রেড থামল, SIGTRAP তার */
        struct thread *t = sched_current();
        t->sigmask &= ~BIT(SIGTRAP_N);
        t->sigpending |= BIT(SIGTRAP_N);
        t->tsig_code[SIGTRAP_N - 1] = code;
        t->tsig_sender[SIGTRAP_N - 1] = 0;
        t->fault_addr = f->rip;
    }
}

/* execve সফল হলে (process.c): traced হলে নতুন প্রোগ্রামের শুরুতে SIGTRAP-এ থামা */
void ptrace_exec(struct process *p)
{
    if (!p->traced) return;
    sched_current()->sigmask &= ~BIT(SIGTRAP_N);   /* ধাপ ৪০ঘ: exec করা থ্রেডের mask */
    p->sigpending |= BIT(SIGTRAP_N);
    p->sig_code[SIGTRAP_N - 1] = 0;              /* SI_USER (Linux-ও exec-এর SIGTRAP এভাবেই) */
    p->sig_sender[SIGTRAP_N - 1] = 0;
}

/* মা শেষ হচ্ছে (process.c, সন্তানদের অনাথ করার সময়) */
void ptrace_parent_gone(struct process *c)
{
    if (!c->traced) return;
    c->traced = 0;
    if (c->pt_options & PTRACE_O_EXITKILL) {
        proc_send_signal(c, SIGKILL, 0, 0, 0);
    }
    if (c->pt_frame) c->pt_frame->rflags &= ~RFLAGS_TF;
    /* থামার কারণ নিজের signal হলে সেটা পৌঁছাক; debugger-এর SIGTRAP/SIGSTOP নয় (নইলে প্রোগ্রাম মরত) */
    c->pt_resume_sig = (c->pt_stopsig == SIGTRAP_N || c->pt_stopsig == SIGSTOP) ? 0 : c->pt_stopsig;
    c->pt_stopped = 0;
    if (c->pt_thread) sched_wake(c->pt_thread);
}

/* wait4 (process.c): থেমে আছে আর মা এখনো জানেনি → 1 আর status */
int ptrace_wait_report(struct process *c, int *status)
{
    if (!c->traced || !c->pt_stopped || c->pt_reported) return 0;
    c->pt_reported = 1;
    *status = ((c->pt_stopsig & 0xFF) << 8) | 0x7F;
    return 1;
}

/* ---------- রেজিস্টার ---------- */

static void regs_get(const struct process *c, struct k_user_regs *r)
{
    const struct interrupt_frame *f = c->pt_frame;
    memset(r, 0, sizeof(*r));
    r->r15 = f->r15; r->r14 = f->r14; r->r13 = f->r13; r->r12 = f->r12;
    r->rbp = f->rbp; r->rbx = f->rbx; r->r11 = f->r11; r->r10 = f->r10;
    r->r9 = f->r9; r->r8 = f->r8; r->rax = f->rax; r->rcx = f->rcx;
    r->rdx = f->rdx; r->rsi = f->rsi; r->rdi = f->rdi;
    r->orig_rax = (uint64_t)-1;
    r->rip = f->rip; r->cs = f->cs; r->eflags = f->rflags & ~RFLAGS_TF;
    r->rsp = f->rsp; r->ss = f->ss;
    r->fs_base = c->pt_thread ? c->pt_thread->fs_base : 0;
}

static int regs_set(struct process *c, const struct k_user_regs *r)
{
    struct interrupt_frame *f = c->pt_frame;
    if (r->rip >= 0x0000800000000000ULL || r->rsp >= 0x0000800000000000ULL) return -EIO;
    f->r15 = r->r15; f->r14 = r->r14; f->r13 = r->r13; f->r12 = r->r12;
    f->rbp = r->rbp; f->rbx = r->rbx; f->r11 = r->r11; f->r10 = r->r10;
    f->r9 = r->r9; f->r8 = r->r8; f->rax = r->rax; f->rcx = r->rcx;
    f->rdx = r->rdx; f->rsi = r->rsi; f->rdi = r->rdi;
    f->rip = r->rip;
    f->rsp = r->rsp;
    f->rflags = (f->rflags & ~USER_EFLAGS) | (r->eflags & USER_EFLAGS & ~RFLAGS_TF);
    if (c->pt_step) f->rflags |= RFLAGS_TF;
    /* cs/ss/fs_base বদলানো যায় না (নিরাপত্তা) */
    return 0;
}

/* ---------- syscall ---------- */

static int64_t sys_ptrace(struct interrupt_frame *f, uint64_t req, uint64_t pid, uint64_t addr,
                          uint64_t data, uint64_t a5, uint64_t a6)
{
    struct process *me = proc_current(), *c;
    uint64_t word;
    int r;
    (void)f; (void)a5; (void)a6;

    if (!me) return -ESRCH;
    if (req == PTRACE_TRACEME) {
        if (me->traced || !me->ppid || !proc_find(me->ppid)) return -EPERM;
        me->traced = 1;
        me->pt_options = 0;
        return 0;
    }
    c = proc_find((int)(int64_t)pid);
    if (!c || c == me || c->state == PROC_ZOMBIE) return -ESRCH;
    if (c->ppid != me->pid || !cred_may_touch(c)) return -EPERM;       /* শুধু নিজের সন্তান; ৪২ঢ: আর নিজের ইউজারের */

    if (req == PTRACE_ATTACH) {
        if (c->traced) return -EPERM;
        c->traced = 1;
        c->pt_options = 0;
        c->sigpending |= BIT(SIGSTOP);           /* SIGSTOP ডিফল্টে উপেক্ষিত — তাই সরাসরি অপেক্ষমাণ */
        c->sig_code[SIGSTOP - 1] = 0;
        c->sig_sender[SIGSTOP - 1] = me->pid;
        proc_wake_for_signal(c);
        return 0;
    }
    if (!c->traced) return -ESRCH;
    if (req == PTRACE_KILL) {
        proc_send_signal(c, SIGKILL, me->pid, 0, 0);
        return 0;
    }
    if (!c->pt_stopped || !c->pt_frame) return -ESRCH;   /* বাকি সব শুধু থামা অবস্থায় */

    switch (req) {
    case PTRACE_PEEKTEXT:
    case PTRACE_PEEKDATA:
        proc_fault_in(c, addr, sizeof(word));        /* ধাপ ৪০ন: এখনো না-আসা কোডেও breakpoint */
        kmutex_lock(&c->mm_lock);
        r = vmm_ptrace_rw(c->space, addr, &word, sizeof(word), 0);
        kmutex_unlock(&c->mm_lock);
        if (r < 0) return -EIO;
        return copy_to_user((void *)(uintptr_t)data, &word, sizeof(word)) < 0 ? -EFAULT : 0;
    case PTRACE_POKETEXT:
    case PTRACE_POKEDATA:
        proc_fault_in(c, addr, sizeof(word));
        word = data;
        kmutex_lock(&c->mm_lock);
        r = vmm_ptrace_rw(c->space, addr, &word, sizeof(word), 1);
        kmutex_unlock(&c->mm_lock);
        return r == -2 ? -ENOMEM : r < 0 ? -EIO : 0;
    case PTRACE_PEEKUSER: {
        struct k_user_regs ur;
        if (addr & 7) return -EIO;
        if (addr < sizeof(ur)) {
            regs_get(c, &ur);
            word = ((uint64_t *)&ur)[addr / 8];
        } else {
            word = 0;                            /* debug রেজিস্টার ইত্যাদি — এখন নেই */
        }
        return copy_to_user((void *)(uintptr_t)data, &word, sizeof(word)) < 0 ? -EFAULT : 0;
    }
    case PTRACE_GETREGS: {
        struct k_user_regs ur;
        regs_get(c, &ur);
        return copy_to_user((void *)(uintptr_t)data, &ur, sizeof(ur)) < 0 ? -EFAULT : 0;
    }
    case PTRACE_SETREGS: {
        struct k_user_regs ur;
        if (copy_from_user(&ur, (const void *)(uintptr_t)data, sizeof(ur)) < 0) return -EFAULT;
        return regs_set(c, &ur);
    }
    case PTRACE_GETSIGINFO: {
        struct k_ptrace_siginfo si;
        memset(&si, 0, sizeof(si));
        si.si_signo = c->pt_stopsig;
        si.si_code = c->pt_sigcode;
        si.u.addr = c->pt_addr;
        return copy_to_user((void *)(uintptr_t)data, &si, sizeof(si)) < 0 ? -EFAULT : 0;
    }
    case PTRACE_SETOPTIONS:
        if (data & ~(uint64_t)PTRACE_O_EXITKILL) return -EINVAL;   /* এখন শুধু EXITKILL */
        c->pt_options = (int)data;
        return 0;
    case PTRACE_CONT:
    case PTRACE_SINGLESTEP:
        if (data > NSIG_ROZ) return -EIO;
        resume(c, (int)data, req == PTRACE_SINGLESTEP);
        return 0;
    case PTRACE_DETACH:
        if (data > NSIG_ROZ) return -EIO;
        c->traced = 0;
        resume(c, (int)data, 0);
        return 0;
    default:
        return -EIO;
    }
}

void ptrace_init(void)
{
    syscall_register(101, sys_ptrace, "ptrace");
}
