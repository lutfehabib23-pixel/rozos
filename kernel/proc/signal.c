/* rozOS — signal (ধাপ ১৬খ-১): ইউজারের handler, mask, sigreturn, alarm
 *
 * আগে (ধাপ ৭-১৪) signal মানে ছিল শুধু প্রসেস শেষ (বা SIG_IGN)। এখন Linux-এর মতো:
 *
 *   পাঠানো  proc_send_signal(): SIG_IGN বা ডিফল্টে-উপেক্ষা (CHLD, WINCH, URG, CONT)
 *           হলে ফেলে দেওয়া; নইলে sigpending-এ বিট, আর বন্ধ (blocked) না থাকলে থ্রেড
 *           জাগানো — ঘুমন্ত syscall তখন -EINTR দেয় (sched_should_abort)।
 *   পৌঁছানো ইউজার-মোডে ফেরার ঠিক আগে (sched_return_to_user → proc_signal_deliver):
 *           সবচেয়ে ছোট নম্বরের অপেক্ষমাণ, বন্ধ নয় এমন signal বাছা।
 *             ডিফল্ট: প্রসেস শেষ (term_signal) বা উপেক্ষা।
 *             handler: ইউজার স্ট্যাকে rt_sigframe (Linux-এর বিন্যাস: pretcode, ucontext
 *             — সব রেজিস্টার, mask —, siginfo, FPU-র fxsave), তারপর rip = handler,
 *             rdi/rsi/rdx = signo/&info/&uc, ফেরার ঠিকানা = libc-র __restore_rt।
 *           EINTR পাওয়া syscall-এ SA_RESTART থাকলে rip দুই বাইট পিছিয়ে (syscall বা
 *           int 0x80 = ২ বাইট) আবার চালানো — poll/select/nanosleep/pause ছাড়া।
 *   ফেরা    rt_sigreturn (15): ফ্রেম থেকে রেজিস্টার, mask, FPU ফেরানো — RFLAGS/CS/SS
 *           যাচাই করে (ইউজার কার্নেলের অধিকার পেতে না পারে), ফেরা iretq দিয়ে।
 *
 * থামানো signal (STOP/TSTP/TTIN/TTOU)-এর ডিফল্ট এখন উপেক্ষা — job control পরে।
 * ধাপ ১৬খ-২: থ্রেড এলেও mask আর pending প্রসেসের (সব থ্রেডের একটাই) — যে থ্রেড আগে
 * ইউজারে ফেরে সে-ই handler চালায়; জাগানো হয় প্রসেসের signal-থ্রেড আর sigsuspend/pause/
 * sigwait-এ থাকা থ্রেডগুলো। tgkill-ও প্রসেসকেই পাঠায়।
 * ধাপ ৪০ঘ (Linux-এর মতো): mask প্রতি থ্রেডের (pthread_sigmask = sigprocmask = নিজের থ্রেড)। প্রসেসকে পাঠানো
 * (kill, alarm, SIGCHLD) proc->sigpending-এ — যে থ্রেড বন্ধ রাখেনি সে পায় (তাকেই জাগানো, মূল থ্রেড আগে);
 * থ্রেডকে পাঠানো (tkill/tgkill/pthread_kill) আর নিজের ফল্ট (SIGSEGV …, তার ঠিকানা) thread->sigpending-এ —
 * শুধু সেই থ্রেড পায়, আগে। নতুন থ্রেড/সন্তান মা-থ্রেডের mask পায়; exec-এ mask থাকে। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/proc.h>
#include <rozos/sched.h>
#include <rozos/syscall.h>
#include <rozos/uaccess.h>
#include <rozos/timer.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/console.h>
#include <rozos/irqwork.h>
#include <arch/x86_64/cpu.h>
#include <arch/x86_64/gdt.h>
#include <arch/x86_64/idt.h>

#define SIG_DFL_H 0
#define SIG_IGN_H 1

#define SA_NOCLDSTOP 0x00000001
#define SA_NOCLDWAIT 0x00000002
#define SA_SIGINFO   0x00000004
#define SA_ONSTACK   0x08000000
#define SA_RESTART   0x10000000
#define SA_NODEFER   0x40000000
#define SA_RESETHAND 0x80000000
#define SA_RESTORER  0x04000000

#define SS_ONSTACK   1
#define SS_DISABLE   2
#define MINSIGSTKSZ  2048

#define SI_USER      0
#define SI_KERNEL    0x80
#define SI_TIMER     (-2)
#define CLD_EXITED   1
#define CLD_KILLED   2

#define BIT(sig) (1ULL << ((sig) - 1))
#define UNBLOCKABLE (BIT(SIGKILL) | BIT(SIGSTOP))

/* ---------- Linux-এর ফ্রেম-বিন্যাস (x86-64) ---------- */

struct k_sigcontext {               /* = mcontext_t: gregs[23] + fpregs + reserved[8] */
    uint64_t r8, r9, r10, r11, r12, r13, r14, r15;
    uint64_t rdi, rsi, rbp, rbx, rdx, rax, rcx, rsp, rip, eflags;
    uint16_t cs, gs, fs, ss;
    uint64_t err, trapno, oldmask, cr2;
    uint64_t fpstate;               /* ইউজার-ঠিকানা: fxsave-এর ৫১২ বাইট (ধাপ ৩২খ: XSAVE থাকলে পুরো xsave এলাকা) */
    uint64_t reserved1[8];
};

struct k_stack {
    uint64_t ss_sp;
    int32_t  ss_flags;
    int32_t  pad;
    uint64_t ss_size;
};

struct k_ucontext {
    uint64_t uc_flags;
    uint64_t uc_link;
    struct k_stack uc_stack;
    struct k_sigcontext uc_mcontext;
    uint64_t uc_sigmask;
};

struct k_siginfo {                  /* ১২৮ বাইট */
    int32_t si_signo, si_errno, si_code, pad0;
    union {
        struct { int32_t pid; uint32_t uid; int32_t status; } kill;
        uint64_t addr;
        struct { uint64_t call_addr; int32_t syscall; uint32_t arch; } sys;   /* ধাপ ৪০থ: SIGSYS */
        uint8_t raw[112];
    } u;
};

struct k_rt_sigframe {
    uint64_t pretcode;              /* handler যেখানে ret করবে */
    struct k_ucontext uc;
    struct k_siginfo info;
};

/* RFLAGS-এর যে বিটগুলো ইউজার বদলাতে পারে (Linux-এর FIX_EFLAGS) */
#define FIX_EFLAGS (0x1ULL | 0x4ULL | 0x10ULL | 0x40ULL | 0x80ULL | 0x100ULL | 0x400ULL | 0x800ULL | \
                    0x10000ULL | 0x40000ULL | 0x200000ULL)
#define RFLAGS_IF  0x200ULL

/* সবচেয়ে নিচের চালু বিট (০ থেকে) — TCC-তে __builtin_ctzll নেই, তাই নিজে */
static int lowest_bit(uint64_t v)
{
    int n = 0;
    while (!(v & 1)) { v >>= 1; n++; }
    return n;
}

static int default_ignored(int sig)
{
    return sig == SIGCHLD || sig == SIGCONT || sig == SIGURG || sig == SIGWINCH ||
           sig == SIGSTOP || sig == SIGTSTP || sig == SIGTTIN || sig == SIGTTOU;
}

/* sched_for_each_proc_thread থেকে — sched_lock ধরা, তাই sched_wake নয় (সেটা আবার lock নেয় → আটকে যেত;
 * ধাপ ৪০ঘ-এ sigwait-এর পরীক্ষায় ধরা পড়া পুরোনো বাগ), process.c-র mark_exit/wake_wait4-এর মতো সরাসরি */
static void wake_sigwaiter(struct thread *t, void *arg)
{
    (void)arg;
    if (t->sig_waiting && (t->state == THREAD_BLOCKED || t->state == THREAD_SLEEPING)) t->state = THREAD_READY;
}

/* ধাপ ৪০ঘ: প্রসেসকে পাঠানো sig — যে থ্রেড বন্ধ রাখেনি তাকে জাগানো (মূল/signal-থ্রেড আগে) */
struct pick_arg { uint64_t bit; struct thread *found; };

static void pick_unblocked(struct thread *t, void *arg)
{
    struct pick_arg *a = (struct pick_arg *)arg;
    if (!a->found && !(t->sigmask & a->bit)) a->found = t;
}

static void wake_for_proc_signal(struct process *p, int sig)
{
    struct pick_arg a;
    a.bit = BIT(sig);
    a.found = NULL;
    if (p->thread && !(p->thread->sigmask & a.bit)) a.found = p->thread;
    else if (p->nthreads > 1) sched_for_each_proc_thread(p, pick_unblocked, &a);
    if (a.found) sched_wake(a.found);
    if (p->nthreads > 1) sched_for_each_proc_thread(p, wake_sigwaiter, NULL);   /* sigwait/sigsuspend-এ থাকারা */
    sched_event();
}

static void clear_thread_pending(struct thread *t, void *arg)
{
    t->sigpending &= ~*(const uint64_t *)arg;
}

void proc_wake_for_signal(struct process *p)
{
    if (p->thread) sched_wake(p->thread);
    if (p->nthreads > 1) sched_for_each_proc_thread(p, wake_sigwaiter, NULL);
    sched_event();                               /* ধাপ ২০ঘ: অন্য থ্রেড pipe/poll-এ ঘুমিয়ে থাকলে (EINTR) */
}

/* ধাপ ৪০ঘ: এই থ্রেড পাবে এমন (বন্ধ নয়) signal — প্রসেসের বা তার নিজের */
int proc_thread_signal_pending(const struct thread *t)
{
    const struct process *p = t ? t->proc : NULL;
    return p && (p->killed || ((p->sigpending | t->sigpending) & ~t->sigmask));
}

int proc_signal_pending(const struct process *p)
{
    struct thread *t = sched_current();
    if (!p) return 0;
    if (!t || t->proc != p) t = p->thread;       /* অন্য প্রসেস — তার signal-থ্রেডের চোখে */
    if (!t) return p->killed || p->sigpending != 0;
    return proc_thread_signal_pending(t);
}

int proc_send_signal(struct process *p, int sig, int sender, int code, int status)
{
    const struct k_sigaction *a;
    if (!p) return -ESRCH;
    if (p->state == PROC_ZOMBIE) return 0;
    if (sig == 0) return 0;
    if (sig < 1 || sig > NSIG_ROZ) return -EINVAL;
    if (sig == SIGKILL) {
        p->killed = SIGKILL;
        proc_wake_for_signal(p);
        return 0;
    }
    a = &p->sigact[sig - 1];
    if (a->handler == SIG_IGN_H) return 0;
    if (a->handler == SIG_DFL_H && default_ignored(sig)) return 0;
    p->sigpending |= BIT(sig);
    p->sig_sender[sig - 1] = sender;
    p->sig_uid[sig - 1] = cred_pid_uid(sender);  /* ধাপ ৪২ড */
    p->sig_code[sig - 1] = code;
    p->sig_status[sig - 1] = status;
    wake_for_proc_signal(p, sig);                /* ধাপ ৪০ঘ: বন্ধ রাখেনি এমন থ্রেড (EINTR); সবাই বন্ধ রাখলে শুধু sigwait-এরা */
    return 0;
}

/* ধাপ ৪০ঘ: শুধু এই থ্রেডকে (tkill/tgkill/pthread_kill)। SIGKILL তবু পুরো প্রসেস (POSIX) */
int proc_send_signal_thread(struct thread *t, int sig, int sender, int code)
{
    struct process *p = t ? t->proc : NULL;
    const struct k_sigaction *a;
    if (!p) return -ESRCH;
    if (p->state == PROC_ZOMBIE) return 0;
    if (sig == 0) return 0;
    if (sig < 1 || sig > NSIG_ROZ) return -EINVAL;
    if (sig == SIGKILL) return proc_send_signal(p, sig, sender, code, 0);
    a = &p->sigact[sig - 1];
    if (a->handler == SIG_IGN_H) return 0;
    if (a->handler == SIG_DFL_H && default_ignored(sig)) return 0;
    t->sigpending |= BIT(sig);
    t->tsig_code[sig - 1] = code;
    t->tsig_sender[sig - 1] = sender;
    t->tsig_uid[sig - 1] = cred_pid_uid(sender); /* ধাপ ৪২ড */
    if (!(t->sigmask & BIT(sig)) || t->sig_waiting) sched_wake(t);
    sched_event();
    return 0;
}

void proc_signal_fork(struct process *child, const struct process *parent)
{
    memcpy(child->sigact, parent->sigact, sizeof(child->sigact));
    child->sigmask = parent->sigmask;
    child->sigpending = 0;                        /* POSIX: সন্তান অপেক্ষমাণগুলো পায় না */
    child->alarm_at = 0;                          /* alarm-ও না */
    child->alarm_interval = 0;
}

void proc_signal_exec(struct process *p)
{
    int i;
    /* POSIX: ধরা signal ডিফল্টে ফেরে; SIG_IGN আর mask থাকে; বিকল্প স্ট্যাক বাদ */
    for (i = 0; i < NSIG_ROZ; i++) {
        if (p->sigact[i].handler != SIG_IGN_H) {
            memset(&p->sigact[i], 0, sizeof(p->sigact[i]));
        }
    }
    sched_current()->altstack_sp = sched_current()->altstack_size = 0;   /* ধাপ ৪০জ */
}

/* ---------- পৌঁছানো ---------- */

static int restartable(uint64_t nr)
{
    switch (nr) {
    case 7:    /* poll */
    case 23:   /* select */
    case 34:   /* pause */
    case 35:   /* nanosleep */
    case 128:  /* rt_sigtimedwait */
    case 130:  /* rt_sigsuspend */
    case 230:  /* clock_nanosleep */
    case 232: case 281:   /* ধাপ ৪০জ: epoll_wait, epoll_pwait */
        return 0;
    }
    return 1;
}

static int on_altstack(const struct thread *p, uint64_t sp)   /* ধাপ ৪০জ: থ্রেডের (আগে প্রসেসের) */
{
    return p->altstack_size && sp > p->altstack_sp && sp <= p->altstack_sp + p->altstack_size;
}

ROZ_NORETURN static void die(struct process *p, int sig)
{
    (void)p;
    cpu_sti();
    proc_exit(0, sig);
    for (;;) {}
}

static void setup_frame(struct process *p, struct interrupt_frame *f, int sig,
                        const struct k_sigaction *a, uint64_t oldmask,
                        int code, int sender, uint32_t uid, int status, uint64_t addr)   /* ধাপ ৪০ঘ: siginfo বাইরে থেকে */
{
    struct k_rt_sigframe fr;
    struct thread *t = sched_current();
    uint64_t sp = f->rsp, fpaddr, frame_addr;

    if ((a->flags & SA_ONSTACK) && t->altstack_size && !on_altstack(t, sp)) {
        sp = t->altstack_sp + t->altstack_size;
    } else {
        sp -= 128;                               /* x86-64 ABI-র red zone */
    }
    fpaddr = (sp - sched_fpu_size()) & ~63ULL;   /* ধাপ ৩২খ: xsave এলাকা (৬৪-বাইটে সারিবদ্ধ) */
    frame_addr = ((fpaddr - sizeof(fr)) & ~15ULL) - 8;     /* handler-এ ঢোকার সময় rsp ≡ 8 (mod 16) */

    memset(&fr, 0, sizeof(fr));
    fr.pretcode = a->restorer;
    fr.uc.uc_stack.ss_sp = t->altstack_sp;
    fr.uc.uc_stack.ss_size = t->altstack_size;
    fr.uc.uc_stack.ss_flags = t->altstack_size ? (on_altstack(t, f->rsp) ? SS_ONSTACK : 0) : SS_DISABLE;
    fr.uc.uc_mcontext.r8 = f->r8;   fr.uc.uc_mcontext.r9 = f->r9;
    fr.uc.uc_mcontext.r10 = f->r10; fr.uc.uc_mcontext.r11 = f->r11;
    fr.uc.uc_mcontext.r12 = f->r12; fr.uc.uc_mcontext.r13 = f->r13;
    fr.uc.uc_mcontext.r14 = f->r14; fr.uc.uc_mcontext.r15 = f->r15;
    fr.uc.uc_mcontext.rdi = f->rdi; fr.uc.uc_mcontext.rsi = f->rsi;
    fr.uc.uc_mcontext.rbp = f->rbp; fr.uc.uc_mcontext.rbx = f->rbx;
    fr.uc.uc_mcontext.rdx = f->rdx; fr.uc.uc_mcontext.rax = f->rax;
    fr.uc.uc_mcontext.rcx = f->rcx; fr.uc.uc_mcontext.rsp = f->rsp;
    fr.uc.uc_mcontext.rip = f->rip; fr.uc.uc_mcontext.eflags = f->rflags;
    fr.uc.uc_mcontext.cs = (uint16_t)f->cs;
    fr.uc.uc_mcontext.ss = (uint16_t)f->ss;
    fr.uc.uc_mcontext.err = f->vector < 32 ? f->error_code : 0;
    fr.uc.uc_mcontext.trapno = f->vector < 32 ? f->vector : 0;
    fr.uc.uc_mcontext.oldmask = oldmask;
    fr.uc.uc_mcontext.cr2 = addr;
    fr.uc.uc_mcontext.fpstate = fpaddr;
    fr.uc.uc_sigmask = oldmask;
    fr.info.si_signo = sig;
    fr.info.si_code = code;
    if (sig == SIGSEGV || sig == SIGBUS || sig == SIGFPE || sig == SIGILL) {
        fr.info.u.addr = addr;
    } else if (sig == SIGSYS && code == 1) {     /* ধাপ ৪০থ: SYS_SECCOMP — sender = syscall-এর নম্বর, status = filter-এর data */
        fr.info.si_errno = status;
        fr.info.u.sys.call_addr = addr;
        fr.info.u.sys.syscall = sender;
        fr.info.u.sys.arch = 0xC000003Eu;
    } else {
        fr.info.u.kill.pid = sender;
        fr.info.u.kill.uid = uid;                /* ধাপ ৪২ড: আগে সবসময় 0 */
        fr.info.u.kill.status = status;
    }

    sched_fpu_save_current();
    if (!a->restorer || !(a->flags & SA_RESTORER) ||
        copy_to_user((void *)(uintptr_t)fpaddr, t->fpu, sched_fpu_size()) < 0 ||
        copy_to_user((void *)(uintptr_t)frame_addr, &fr, sizeof(fr)) < 0) {
        /* ফ্রেম বসানো গেল না (স্ট্যাক নষ্ট বা restorer নেই): Linux-এর মতো SIGSEGV-তে শেষ */
        tty_set_color(TTY_COLOR_LIGHT_RED, TTY_COLOR_BLACK);
        kprintf("[signal] pid %d (%s): cannot deliver signal %d (bad stack) - killed\n",
                p->pid, p->name, sig);
        tty_set_color(TTY_COLOR_LIGHT_GREY, TTY_COLOR_BLACK);
        die(p, SIGSEGV);
    }

    f->rsp = frame_addr;
    f->rip = a->handler;
    f->rdi = (uint64_t)sig;
    f->rsi = frame_addr + offsetof(struct k_rt_sigframe, info);
    f->rdx = frame_addr + offsetof(struct k_rt_sigframe, uc);
    f->rax = 0;
    f->rflags &= ~(0x100ULL | 0x400ULL | 0x10000ULL);    /* TF, DF, RF মোছা */
    f->cs = GDT_USER_CODE_SEL;
    f->ss = GDT_USER_DATA_SEL;
    /* handler সাধারণ অবস্থায় শুরু হোক (MXCSR/x87 ডিফল্ট), আগেরটা ফ্রেমে রাখা আছে */
    sched_fpu_load(sched_fpu_initial_state());
}

int proc_signal_sigsys(struct process *p, uint64_t rip, int nr, int data)
{
    const struct k_sigaction *a = &p->sigact[SIGSYS - 1];
    struct thread *t = sched_current();
    if (a->handler <= SIG_IGN_H || !t || (t->sigmask & BIT(SIGSYS))) return 0;
    t->sigpending |= BIT(SIGSYS);
    t->tsig_code[SIGSYS - 1] = 1;                /* SYS_SECCOMP */
    t->tsig_sender[SIGSYS - 1] = nr;
    t->sigsys_data = data;
    t->fault_addr = rip;
    return 1;
}

void proc_signal_deliver(struct interrupt_frame *f)
{
    struct process *p = proc_current();
    struct thread *t = sched_current();
    uint64_t ready_t, ready_p, oldmask, addr = 0;
    struct k_sigaction a;
    int sig, code, sender, status = 0, from_thread;
    uint32_t uid;

    if (!p || !t) return;
    if (p->killed) die(p, p->killed);
    /* ধাপ ৪০ঘ: mask এই থ্রেডের; আগে থ্রেডেরটা (নিজের ফল্ট, tgkill), তারপর প্রসেসেরটা */
    ready_t = t->sigpending & ~t->sigmask;
    ready_p = p->sigpending & ~t->sigmask;
    if (!ready_t && !ready_p) {
        if (t->have_saved_mask) {                /* sigsuspend থেকে signal ছাড়া ফেরা (হয় না, তবু) */
            t->sigmask = t->saved_sigmask;
            t->have_saved_mask = 0;
        }
        return;
    }
    from_thread = ready_t != 0;
    if (from_thread) {
        sig = lowest_bit(ready_t) + 1;
        t->sigpending &= ~BIT(sig);
        code = t->tsig_code[sig - 1];
        sender = t->tsig_sender[sig - 1];
        uid = t->tsig_uid[sig - 1];
        addr = t->fault_addr;
        if (sig == SIGSYS) status = t->sigsys_data;   /* ধাপ ৪০থ */
    } else {
        sig = lowest_bit(ready_p) + 1;
        p->sigpending &= ~BIT(sig);
        code = p->sig_code[sig - 1];
        sender = p->sig_sender[sig - 1];
        uid = p->sig_uid[sig - 1];
        status = p->sig_status[sig - 1];
    }
    /* ধাপ ৩৮ত: debugger-এর অধীনে — পৌঁছানোর আগে থামা; debugger ঠিক করে কোন signal (বা কিছু না) যাবে */
    if (p->traced && sig != SIGKILL) {
        sig = ptrace_signal_stop(p, f, sig, code, addr);
        if (p->killed) die(p, p->killed);
        if (!sig) {
            if (t->have_saved_mask) {
                t->sigmask = t->saved_sigmask;
                t->have_saved_mask = 0;
            }
            return;
        }
    }
    a = p->sigact[sig - 1];

    if (a.handler == SIG_IGN_H || (a.handler == SIG_DFL_H && default_ignored(sig))) {
        if (t->have_saved_mask) {
            t->sigmask = t->saved_sigmask;
            t->have_saved_mask = 0;
        }
        return;
    }
    if (a.handler == SIG_DFL_H) die(p, sig);

    /* EINTR পাওয়া syscall: SA_RESTART হলে আবার চালানো */
    if (f->vector == SYSCALL_VECTOR && (int64_t)f->rax == -EINTR) {
        if ((a.flags & SA_RESTART) && restartable(t->sys_nr)) {
            f->rax = t->sys_nr;
            f->rip -= 2;
        }
    }

    oldmask = t->have_saved_mask ? t->saved_sigmask : t->sigmask;
    t->have_saved_mask = 0;
    setup_frame(p, f, sig, &a, oldmask, code, sender, uid, status, addr);

    t->sigmask = oldmask | a.mask;
    if (!(a.flags & SA_NODEFER)) t->sigmask |= BIT(sig);
    t->sigmask &= ~UNBLOCKABLE;
    if (a.flags & SA_RESETHAND) {
        memset(&p->sigact[sig - 1], 0, sizeof(p->sigact[sig - 1]));
    }
    if (from_thread) t->fault_addr = 0;
}

int proc_signal_fault(struct process *p, int sig, uint64_t addr)
{
    const struct k_sigaction *a = &p->sigact[sig - 1];
    struct thread *t = sched_current();
    /* handler আছে আর বন্ধ নয় — তবেই ধরা যায়; নইলে (Linux-এর মতো) জোর করে শেষ।
     * ধাপ ৪০ঘ: ফল্ট যে থ্রেডের, signal আর ঠিকানা শুধু তার (আগে প্রসেসের — অন্য থ্রেড পেয়ে যেত) */
    if (a->handler <= SIG_IGN_H || !t || (t->sigmask & BIT(sig))) return 0;
    t->sigpending |= BIT(sig);
    t->tsig_code[sig - 1] = sig == SIGSEGV ? 1 /* SEGV_MAPERR */ : sig == SIGFPE ? 1 /* FPE_INTDIV */ : 1;
    t->tsig_sender[sig - 1] = 0;
    t->fault_addr = addr;
    return 1;
}

/* ---------- syscall ---------- */

static int64_t sys_rt_sigaction(struct interrupt_frame *f, uint64_t sig, uint64_t uact, uint64_t uold,
                                uint64_t size, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    struct k_sigaction old;
    (void)f; (void)a5; (void)a6;
    if (sig < 1 || sig > NSIG_ROZ) return -EINVAL;
    if (size != 8 && size != 0) return -EINVAL;
    old = p->sigact[sig - 1];
    if (uact) {
        struct k_sigaction act;
        if (copy_from_user(&act, (const void *)(uintptr_t)uact, sizeof(act)) < 0) return -EFAULT;
        if (sig == SIGKILL || sig == SIGSTOP) return -EINVAL;
        act.mask &= ~UNBLOCKABLE;
        p->sigact[sig - 1] = act;
        /* ধাপ ১৪-এর sigignore আগের মতোই মেলানো থাকে (fork ইত্যাদি এটা দেখে) */
        if (act.handler == SIG_IGN_H) p->sigignore |= BIT(sig);
        else p->sigignore &= ~BIT(sig);
        /* POSIX: উপেক্ষায় বসালে অপেক্ষমাণটাও যায় (ধাপ ৪০ঘ: সব থ্রেডেরটাও) */
        if (act.handler == SIG_IGN_H || (act.handler == SIG_DFL_H && default_ignored(sig))) {
            uint64_t b = BIT(sig);
            p->sigpending &= ~b;
            sched_for_each_proc_thread(p, clear_thread_pending, &b);
        }
    }
    if (uold && copy_to_user((void *)(uintptr_t)uold, &old, sizeof(old)) < 0) return -EFAULT;
    return 0;
}

static int64_t sys_rt_sigprocmask(struct interrupt_frame *f, uint64_t how, uint64_t uset, uint64_t uold,
                                  uint64_t size, uint64_t a5, uint64_t a6)
{
    struct thread *t = sched_current();          /* ধাপ ৪০ঘ: নিজের থ্রেডের mask (pthread_sigmask-ও এটাই) */
    uint64_t old = t->sigmask;
    (void)f; (void)a5; (void)a6;
    if (size != 8) return -EINVAL;
    if (uset) {
        uint64_t set;
        if (copy_from_user(&set, (const void *)(uintptr_t)uset, sizeof(set)) < 0) return -EFAULT;
        switch (how) {
        case 0: t->sigmask |= set; break;          /* SIG_BLOCK */
        case 1: t->sigmask &= ~set; break;         /* SIG_UNBLOCK */
        case 2: t->sigmask = set; break;           /* SIG_SETMASK */
        default: return -EINVAL;
        }
        t->sigmask &= ~UNBLOCKABLE;
    }
    if (uold && copy_to_user((void *)(uintptr_t)uold, &old, sizeof(old)) < 0) return -EFAULT;
    return 0;
}

static int64_t sys_rt_sigpending(struct interrupt_frame *f, uint64_t uset, uint64_t size, uint64_t a3,
                                 uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    struct thread *t = sched_current();
    uint64_t set = (p->sigpending | t->sigpending) & t->sigmask;   /* ধাপ ৪০ঘ */
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (size != 8) return -EINVAL;
    return copy_to_user((void *)(uintptr_t)uset, &set, sizeof(set)) < 0 ? -EFAULT : 0;
}

/* signal না আসা পর্যন্ত ঘুম (IF = 0 রেখে পরীক্ষা, যাতে জাগানোর বার্তা হারায় না) */
static void wait_for_signal(struct process *p)
{
    uint64_t fl = cpu_irq_save();
    sched_current()->sig_waiting = 1;
    while (!proc_signal_pending(p) && !sched_current()->exit_req) {
        sched_block();
    }
    sched_current()->sig_waiting = 0;
    cpu_irq_restore(fl);
}

static int64_t sys_rt_sigsuspend(struct interrupt_frame *f, uint64_t uset, uint64_t size, uint64_t a3,
                                 uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    uint64_t set;
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (size != 8) return -EINVAL;
    if (copy_from_user(&set, (const void *)(uintptr_t)uset, sizeof(set)) < 0) return -EFAULT;
    {
        struct thread *t = sched_current();      /* ধাপ ৪০ঘ */
        t->saved_sigmask = t->sigmask;
        t->have_saved_mask = 1;
        t->sigmask = set & ~UNBLOCKABLE;
    }
    wait_for_signal(p);
    return -EINTR;                               /* handler-এর পরে sigreturn আগের mask ফেরায় */
}

static int64_t sys_pause(struct interrupt_frame *f, uint64_t a1, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    wait_for_signal(proc_current());
    return -EINTR;
}

struct k_timespec { int64_t tv_sec, tv_nsec; };

/* sigwait/sigtimedwait: set-এর কোনো signal (বন্ধ থাকলেও) এলে তুলে নিয়ে নম্বর ফেরত */
static int64_t sys_rt_sigtimedwait(struct interrupt_frame *f, uint64_t uset, uint64_t uinfo, uint64_t uts,
                                   uint64_t size, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    uint64_t set, deadline = 0;
    (void)f; (void)a5; (void)a6;
    if (size != 8) return -EINVAL;
    if (copy_from_user(&set, (const void *)(uintptr_t)uset, sizeof(set)) < 0) return -EFAULT;
    if (uts) {
        struct k_timespec ts;
        if (copy_from_user(&ts, (const void *)(uintptr_t)uts, sizeof(ts)) < 0) return -EFAULT;
        if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000) return -EINVAL;
        deadline = timer_uptime_ms() + (uint64_t)ts.tv_sec * 1000 + (uint64_t)(ts.tv_nsec + 999999) / 1000000;
    }
    for (;;) {
        struct thread *t = sched_current();      /* ধাপ ৪০ঘ: আগে থ্রেডেরটা, তারপর প্রসেসেরটা */
        uint64_t got_t = t->sigpending & set, got = got_t | (p->sigpending & set);
        if (got) {
            int sig = lowest_bit(got_t ? got_t : got) + 1;
            struct k_siginfo info;
            memset(&info, 0, sizeof(info));
            info.si_signo = sig;
            if (got_t) {
                t->sigpending &= ~BIT(sig);
                info.si_code = t->tsig_code[sig - 1];
                info.u.kill.pid = t->tsig_sender[sig - 1];
                info.u.kill.uid = t->tsig_uid[sig - 1];
            } else {
                p->sigpending &= ~BIT(sig);
                info.si_code = p->sig_code[sig - 1];
                info.u.kill.pid = p->sig_sender[sig - 1];
                info.u.kill.uid = p->sig_uid[sig - 1];
                info.u.kill.status = p->sig_status[sig - 1];
            }
            if (uinfo && copy_to_user((void *)(uintptr_t)uinfo, &info, sizeof(info)) < 0) return -EFAULT;
            return sig;
        }
        if (p->killed || t->exit_req || ((p->sigpending | t->sigpending) & ~t->sigmask & ~set)) return -EINTR;
        if (uts && timer_uptime_ms() >= deadline) return -EAGAIN;
        sched_current()->sig_waiting = 1;
        if (uts) {
            uint64_t left = deadline - timer_uptime_ms();
            sched_sleep_ms(left > 20 ? 20 : left);
        } else {
            /* বন্ধ signal-এ জাগানো হয় না — তাই মাঝে মাঝে দেখা */
            sched_sleep_ms(10);
        }
        sched_current()->sig_waiting = 0;
    }
}

static int64_t sys_rt_sigreturn(struct interrupt_frame *f, uint64_t a1, uint64_t a2, uint64_t a3,
                                uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    struct k_rt_sigframe fr;
    uint64_t addr = f->rsp - 8;                  /* handler-এর ret pretcode তুলে নিয়েছে */
    uint8_t fpu[SCHED_FPU_AREA_MAX] __attribute__((aligned(64)));   /* ধাপ ৩২খ: xsave এলাকা */
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;

    if (copy_from_user(&fr, (const void *)(uintptr_t)addr, sizeof(fr)) < 0) die(p, SIGSEGV);
    if (fr.uc.uc_mcontext.rip >= 0x0000800000000000ULL) die(p, SIGSEGV);
    if (fr.uc.uc_mcontext.fpstate) {
        if (copy_from_user(fpu, (const void *)(uintptr_t)fr.uc.uc_mcontext.fpstate, sched_fpu_size()) < 0)
            die(p, SIGSEGV);
        sched_fpu_sanitize(fpu);                 /* MXCSR-এর সংরক্ষিত বিট, xsave header (xrstor-এর #GP এড়াতে) */
        sched_fpu_load(fpu);
    }
    f->r8 = fr.uc.uc_mcontext.r8;   f->r9 = fr.uc.uc_mcontext.r9;
    f->r10 = fr.uc.uc_mcontext.r10; f->r11 = fr.uc.uc_mcontext.r11;
    f->r12 = fr.uc.uc_mcontext.r12; f->r13 = fr.uc.uc_mcontext.r13;
    f->r14 = fr.uc.uc_mcontext.r14; f->r15 = fr.uc.uc_mcontext.r15;
    f->rdi = fr.uc.uc_mcontext.rdi; f->rsi = fr.uc.uc_mcontext.rsi;
    f->rbp = fr.uc.uc_mcontext.rbp; f->rbx = fr.uc.uc_mcontext.rbx;
    f->rdx = fr.uc.uc_mcontext.rdx; f->rax = fr.uc.uc_mcontext.rax;
    f->rcx = fr.uc.uc_mcontext.rcx; f->rsp = fr.uc.uc_mcontext.rsp;
    f->rip = fr.uc.uc_mcontext.rip;
    f->rflags = (f->rflags & ~FIX_EFLAGS) | (fr.uc.uc_mcontext.eflags & FIX_EFLAGS) | RFLAGS_IF;
    f->cs = GDT_USER_CODE_SEL;
    f->ss = GDT_USER_DATA_SEL;
    sched_current()->sigmask = fr.uc.uc_sigmask & ~UNBLOCKABLE;   /* ধাপ ৪০ঘ: থ্রেডের mask */
    sched_force_iret();                          /* rcx/r11 হুবহু ফেরাতে sysret নয় */
    return (int64_t)f->rax;                      /* dispatch এটাই rax-এ বসায় */
}

static int64_t sys_sigaltstack(struct interrupt_frame *f, uint64_t uss, uint64_t uold, uint64_t a3,
                               uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct thread *p = sched_current();          /* ধাপ ৪০জ: থ্রেডের নিজের */
    struct k_stack old;
    (void)a3; (void)a4; (void)a5; (void)a6;
    old.ss_sp = p->altstack_sp;
    old.ss_size = p->altstack_size;
    old.ss_flags = !p->altstack_size ? SS_DISABLE :
                   (on_altstack(p, f->rsp) ? SS_ONSTACK : 0);
    old.pad = 0;
    if (uss) {
        struct k_stack ss;
        if (copy_from_user(&ss, (const void *)(uintptr_t)uss, sizeof(ss)) < 0) return -EFAULT;
        if (on_altstack(p, f->rsp)) return -EPERM;
        if (ss.ss_flags & SS_DISABLE) {
            p->altstack_sp = p->altstack_size = 0;
        } else {
            if (ss.ss_flags & ~SS_ONSTACK) return -EINVAL;
            if (ss.ss_size < MINSIGSTKSZ) return -ENOMEM;
            p->altstack_sp = ss.ss_sp;
            p->altstack_size = ss.ss_size;
        }
    }
    if (uold && copy_to_user((void *)(uintptr_t)uold, &old, sizeof(old)) < 0) return -EFAULT;
    return 0;
}

/* ---------- alarm / setitimer (ITIMER_REAL) ---------- */

struct k_timeval { int64_t tv_sec, tv_usec; };
struct k_itimerval { struct k_timeval interval, value; };

static volatile uint64_t next_alarm;             /* সবচেয়ে কাছের alarm (ms) — টিকে দ্রুত বাদ দিতে */

static void recompute_next_alarm(void)
{
    uint64_t n = 0;
    size_t i, c = proc_count();
    for (i = 0; i < c; i++) {
        struct process *q = proc_at(i);
        if (q && q->state != PROC_ZOMBIE && q->alarm_at && (!n || q->alarm_at < n)) n = q->alarm_at;
    }
    next_alarm = n;
}

/* ধাপ ৩৪ঙ-১: প্রসেস টেবিল ঘুরে SIGALRM পাঠানো আর টিক (ইন্টারাপ্ট) থেকে নয় — kworker থ্রেডে
 * (rozos/irqwork.h)। টিক শুধু "সময় হয়েছে" দেখে একবার কাজ সারিতে রাখে। আগের মতোই কাজ, শুধু
 * সাধারণ কার্নেল প্রসঙ্গে — যাতে কার্নেল অন্য কোরে চললেও প্রসেস টেবিল নিরাপদ থাকে। */
static volatile int alarm_queued;

static void alarm_work(uint64_t arg)
{
    uint64_t now, fl;
    size_t i, c;
    (void)arg;
    fl = cpu_irq_save();                         /* sys_alarm-এর মতো একই নিয়মে */
    alarm_queued = 0;
    now = timer_uptime_ms();
    c = proc_count();
    for (i = 0; i < c; i++) {
        struct process *q = proc_at(i);
        if (!q || q->state == PROC_ZOMBIE || !q->alarm_at || now < q->alarm_at) continue;
        q->alarm_at = q->alarm_interval ? now + q->alarm_interval : 0;
        proc_send_signal(q, SIGALRM, 0, SI_TIMER, 0);
    }
    recompute_next_alarm();
    cpu_irq_restore(fl);
}

static void alarm_tick(uint64_t ticks)
{
    uint64_t now;
    (void)ticks;
    if (!next_alarm || alarm_queued) return;
    now = timer_uptime_ms();
    if (now < next_alarm) return;
    alarm_queued = 1;
    if (irqwork_queue(alarm_work, 0) < 0) alarm_queued = 0;   /* সারি ভরা: পরের টিকে আবার */
}

static uint64_t ms_left(const struct process *p)
{
    uint64_t now = timer_uptime_ms();
    if (!p->alarm_at) return 0;
    return p->alarm_at > now ? p->alarm_at - now : 1;
}

static int64_t sys_alarm(struct interrupt_frame *f, uint64_t secs, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    uint64_t left = ms_left(p), fl;
    (void)f; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    fl = cpu_irq_save();
    p->alarm_interval = 0;
    p->alarm_at = secs ? timer_uptime_ms() + secs * 1000 : 0;
    recompute_next_alarm();
    cpu_irq_restore(fl);
    return (int64_t)((left + 999) / 1000);
}

static void to_tv(uint64_t ms, struct k_timeval *tv)
{
    tv->tv_sec = (int64_t)(ms / 1000);
    tv->tv_usec = (int64_t)(ms % 1000) * 1000;
}

static int64_t sys_getitimer(struct interrupt_frame *f, uint64_t which, uint64_t uval, uint64_t a3,
                             uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    struct k_itimerval v;
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    memset(&v, 0, sizeof(v));
    if (which > 2) return -EINVAL;
    if (which == 0) {                            /* ITIMER_REAL; VIRTUAL/PROF এখনো শূন্য */
        to_tv(p->alarm_interval, &v.interval);
        to_tv(ms_left(p), &v.value);
    }
    return copy_to_user((void *)(uintptr_t)uval, &v, sizeof(v)) < 0 ? -EFAULT : 0;
}

static int64_t sys_setitimer(struct interrupt_frame *f, uint64_t which, uint64_t unew, uint64_t uold,
                             uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    struct k_itimerval v, old;
    uint64_t val, iv, fl;
    (void)f; (void)a4; (void)a5; (void)a6;
    if (which != 0) return which <= 2 ? -ENOSYS : -EINVAL;
    memset(&old, 0, sizeof(old));
    to_tv(p->alarm_interval, &old.interval);
    to_tv(ms_left(p), &old.value);
    if (unew) {
        if (copy_from_user(&v, (const void *)(uintptr_t)unew, sizeof(v)) < 0) return -EFAULT;
        if (v.value.tv_sec < 0 || v.value.tv_usec < 0 || v.value.tv_usec >= 1000000 ||
            v.interval.tv_sec < 0 || v.interval.tv_usec < 0 || v.interval.tv_usec >= 1000000) return -EINVAL;
        val = (uint64_t)v.value.tv_sec * 1000 + (uint64_t)(v.value.tv_usec + 999) / 1000;
        iv = (uint64_t)v.interval.tv_sec * 1000 + (uint64_t)(v.interval.tv_usec + 999) / 1000;
        fl = cpu_irq_save();
        p->alarm_interval = val ? iv : 0;
        p->alarm_at = val ? timer_uptime_ms() + val : 0;
        recompute_next_alarm();
        cpu_irq_restore(fl);
    }
    if (uold && copy_to_user((void *)(uintptr_t)uold, &old, sizeof(old)) < 0) return -EFAULT;
    return 0;
}

/* ---------- tkill / tgkill / gettid (ধাপ ১৬খ-২: tid = থ্রেডের utid; ধাপ ৪০ঘ: signal শুধু সেই থ্রেডে) ---------- */

static int64_t sys_tkill(struct interrupt_frame *f, uint64_t tid, uint64_t sig, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct process *me = proc_current();
    struct thread *t;
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if ((int64_t)tid <= 0) return -EINVAL;
    t = sched_find_utid((int)tid);
    if (!t || !t->proc) return -ESRCH;
    if (!cred_may_touch(t->proc)) return -EPERM;   /* ধাপ ৪২ঢ */
    return proc_send_signal_thread(t, (int)sig, me ? me->pid : 0, -6 /* SI_TKILL */);   /* ধাপ ৪০ঘ */
}

static int64_t sys_tgkill(struct interrupt_frame *f, uint64_t tgid, uint64_t tid, uint64_t sig,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct thread *t;
    (void)a4; (void)a5; (void)a6;
    if ((int64_t)tgid <= 0 || (int64_t)tid <= 0) return -EINVAL;
    t = sched_find_utid((int)tid);
    if (!t || !t->proc || t->proc->pid != (int)tgid) return -ESRCH;
    return sys_tkill(f, tid, sig, 0, 0, 0, 0);
}

static int64_t sys_gettid(struct interrupt_frame *f, uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return sched_current()->utid ? sched_current()->utid : proc_current()->pid;
}

void proc_signal_init(void)
{
    syscall_register(13, sys_rt_sigaction, "rt_sigaction");
    syscall_register(14, sys_rt_sigprocmask, "rt_sigprocmask");
    syscall_register(15, sys_rt_sigreturn, "rt_sigreturn");
    syscall_register(34, sys_pause, "pause");
    syscall_register(36, sys_getitimer, "getitimer");
    syscall_register(37, sys_alarm, "alarm");
    syscall_register(38, sys_setitimer, "setitimer");
    syscall_register(127, sys_rt_sigpending, "rt_sigpending");
    syscall_register(128, sys_rt_sigtimedwait, "rt_sigtimedwait");
    syscall_register(130, sys_rt_sigsuspend, "rt_sigsuspend");
    syscall_register(131, sys_sigaltstack, "sigaltstack");
    syscall_register(186, sys_gettid, "gettid");
    syscall_register(200, sys_tkill, "tkill");
    syscall_register(234, sys_tgkill, "tgkill");
    timer_add_tick_hook(alarm_tick);
}
