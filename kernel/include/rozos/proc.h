/* rozOS — প্রসেস (ধাপ ৬)
 *
 * প্রতিটি প্রসেস: নিজস্ব ঠিকানা-স্থান (PML4), নিজস্ব fd টেবিল, cwd, একটা থ্রেড।
 * pid 0 = কার্নেল (কোনো process struct নেই); কার্নেল থেকে চালানো প্রসেসের ppid 0।
 *
 * ইউজার ঠিকানা-বিন্যাস:
 *   0x0000000000400000…        ELF (স্ট্যাটিক, ET_EXEC) — তারপর brk heap
 *   0x0000700000000000…        mmap এলাকা (নিচ থেকে ওপরে)
 *   0x00007FFFFFFFF000 নিচে     ইউজার স্ট্যাক: শুরুতে 64 KiB, page fault-এ 8 MiB পর্যন্ত বাড়ে */
#ifndef ROZOS_PROC_H
#define ROZOS_PROC_H

#include <stdint.h>
#include <stddef.h>
#include <rozos/vfs.h>
#include <rozos/sched.h>
#include <rozos/spinlock.h>

#define PROC_MAX            256     /* ধাপ ৩৬ভ: ৬৪ → ২৫৬ (procs[] শুধু পয়েন্টার — ২ KiB) */
#define PROC_NAME_MAX       32
#define PROC_EXE_MAX        128   /* ধাপ ৪০প: প্রোগ্রামের পুরো পথ (ফায়ারওয়ালের প্রোগ্রাম-নিয়ম) */

#define USER_STACK_TOP      0x00007FFFFFFFF000ULL
#define USER_STACK_INITIAL  (64ULL * 1024)
#define USER_STACK_MAX      (8ULL * 1024 * 1024)
#define USER_MMAP_BASE      0x0000700000000000ULL
#define USER_MMAP_END       (USER_STACK_TOP - USER_STACK_MAX - 0x100000ULL)
#define USER_MIN_ADDR       0x0000000000001000ULL
#define USER_PIE_BASE       0x0000555555554000ULL   /* ধাপ ৩৮ধ: PIE (ET_DYN) প্রোগ্রাম */
#define USER_INTERP_BASE    0x00006FFF00000000ULL   /* ধাপ ৩৮ধ: ld-rozos.so; brk এর নিচে থামে */
/* ধাপ ৩৯ঝ: ASLR — ওপরের ঠিকানাগুলো এখন সীমা/শুরু; প্রতিটা exec-এ র‍্যান্ডম পেজ সরানো (noaslr = আগের মতো ঠিক এগুলোই):
 * স্ট্যাকের মাথা নিচে ≤16 GiB, ld-rozos.so নিচে ≤16 GiB, PIE ওপরে ≤16 GiB, mmap-এর শুরু ওপরে ≤16 GiB, brk ওপরে ≤32 MiB।
 * প্রসেসের নিজের মান: stack_top, brk_limit (= ld-rozos.so-র জায়গা), mmap_next-এর শুরু। */
#define ASLR_BIG_PAGES      (1ULL << 22)
#define ASLR_BRK_PAGES      8192ULL

/* execve: আর্গুমেন্টের সীমা */
#define PROC_ARG_MAX        8192    /* ধাপ ৪১ছ: আগে ৬৪ (১০০টা argument-এ E2BIG — বড় make/ld/ar আটকাত); আসল সীমা মোট মাপ */
#define PROC_ARGS_BYTES     (256 * 1024)   /* ধাপ ৪১ছ: আগে ৩২ KiB — argv আর envp মিলিয়ে */

/* signal নম্বর (Linux-এর একই) — এখন শুধু প্রসেস শেষ করার কারণ হিসেবে */
#define SIGILL   4
#define SIGFPE   8
#define SIGKILL  9
#define SIGINT   2                  /* ধাপ ১৪: Ctrl+C */
#define SIGQUIT  3
#define SIGPIPE  13
#define SIGHUP   1
#define SIGSEGV  11
#define SIGTERM  15
/* ধাপ ১৬খ-১: আসল signal handler — বাকি নম্বর ও ধারণা rozos/signal.h-এ */
#define SIGABRT  6
#define SIGBUS   7
#define SIGUSR1  10
#define SIGUSR2  12
#define SIGALRM  14
#define SIGCHLD  17
#define SIGCONT  18
#define SIGSTOP  19
#define SIGTSTP  20
#define SIGTTIN  21
#define SIGTTOU  22
#define SIGURG   23
#define SIGWINCH 28
#define SIGSYS   31
#define NSIG_ROZ 64

/* ব্যবহারকারীর sigaction (Linux-এর kernel_sigaction-এর একই বিন্যাস) */
struct k_sigaction {
    uint64_t handler;               /* 0 = SIG_DFL, 1 = SIG_IGN, নইলে ইউজারের ফাংশন */
    uint64_t flags;                 /* SA_* */
    uint64_t restorer;              /* SA_RESTORER: handler-এর ফেরার ঠিকানা (libc-র __restore_rt) */
    uint64_t mask;                  /* handler চলার সময় আর যা বন্ধ */
};

enum proc_state {
    PROC_ALIVE = 1,
    PROC_ZOMBIE
};

struct thread;
struct vmm_space;
struct interrupt_frame;
struct seccomp_filter;

/* ---- ধাপ ৪২ড: ইউজারের পরিচয় (kernel/proc/cred.c), Linux-এর নিয়মে ----
 * uid/gid = কে চালাচ্ছে; e* = কার অধিকারে (নতুন ফাইলের মালিক এ-ই); s* = ফেরার জন্য রাখা। fork-এ সন্তান সবটা পায়।
 * প্রসেসের সব থ্রেডের একটাই। বদলায় শুধু BKL ধরে; একটা সংখ্যা পড়তে lock লাগে না।
 * এখনো কোনো কাজ আটকানো হয় না (অনুমতি যাচাই পরের ধাপে), আর সব প্রোগ্রাম আগের মতো 0 (root)। */
#define CRED_NGROUPS 32
struct cred {
    uint32_t uid, euid, suid;
    uint32_t gid, egid, sgid;
    uint32_t ngroups, groups[CRED_NGROUPS];
    uint32_t umask;                 /* নতুন ফাইল/ফোল্ডারে কোন অনুমতি বাদ (শুরুতে 022) */
};

struct process {
    int pid;
    int ppid;
    char name[PROC_NAME_MAX];
    enum proc_state state;
    int exit_code;                  /* exit() মান (0-255) */
    int term_signal;                /* signal-এ মারা গেলে তার নম্বর, নইলে 0 */
    int killed;                     /* kill করা হয়েছে (signal নম্বর) — পরের ইউজার-ফেরায় শেষ */
    int pgid;                       /* ধাপ ১৪: process group (Ctrl+C পুরো গ্রুপে) */
    int sid;                        /* ধাপ ১৪: session (setsid) */
    uint64_t sigignore;             /* ধাপ ১৪: SIG_IGN করা signal (বিট n-1); SIGKILL কখনো নয় */
    int waiting;                    /* wait4()-এ ঘুমিয়ে আছে */
    int autoreap;                   /* কেউ wait করবে না — শেষ হলে নিজেই মুছে যায় */
    struct thread *kwaiter;         /* কার্নেলের কোনো থ্রেড এই প্রসেসের জন্য অপেক্ষায় */
    struct vmm_space *space;
    struct vfs_fdtable *fdt;
    char cwd[VFS_PATH_MAX];
    uint64_t brk_start, brk_end;    /* heap: [brk_start, brk_end) ম্যাপ করা */
    uint64_t mmap_next;
    uint64_t stack_top;             /* ধাপ ৩৯ঝ: স্ট্যাকের মাথা (ASLR; noaslr-এ USER_STACK_TOP) */
    uint64_t brk_limit;             /* ধাপ ৩৯ঝ: brk এর নিচে থামে (ld-rozos.so-র জায়গা; আগে USER_INTERP_BASE) */
    uint64_t start_tick;
    struct thread *thread;
    /* ---- ধাপ ১৬খ-১: signal ---- */
    struct k_sigaction sigact[NSIG_ROZ];
    uint64_t sigpending;            /* অপেক্ষমাণ (বিট n-1) — প্রসেসকে পাঠানো (ধাপ ৪০ঘ: থ্রেডেরটা thread->sigpending) */
    uint64_t sigmask;               /* ধাপ ৪০ঘ থেকে ব্যবহার নেই — mask এখন প্রতি থ্রেডের (thread->sigmask) */
    uint64_t saved_sigmask;         /* ধাপ ৪০ঘ থেকে ব্যবহার নেই (thread->saved_sigmask) */
    int      have_saved_mask;       /* ধাপ ৪০ঘ থেকে ব্যবহার নেই (thread->have_saved_mask) */
    int      sig_sender[NSIG_ROZ];  /* siginfo.si_pid: কে পাঠাল (0 = কার্নেল) */
    uint32_t sig_uid[NSIG_ROZ];     /* ধাপ ৪২ড: siginfo.si_uid */
    int      sig_code[NSIG_ROZ];    /* siginfo.si_code */
    int      sig_status[NSIG_ROZ];  /* SIGCHLD: সন্তানের exit code/signal */
    uint64_t fault_addr;            /* ধাপ ৪০ঘ থেকে ব্যবহার নেই — ফল্ট থ্রেডের (thread->fault_addr) */
    uint64_t alarm_at;              /* ITIMER_REAL: কখন (ms, uptime); 0 = বন্ধ */
    uint64_t alarm_interval;        /* পুনরাবৃত্তি (ms); 0 = একবার */
    /* ---- ধাপ ১৬খ-২: থ্রেড ---- */
    int      nthreads;              /* জীবিত থ্রেড (thread = তাদের একটা, signal পায়) */
    int      exiting;               /* exit_group/শেষ শুরু হয়েছে */
    struct thread *exiter;          /* যে থ্রেড শেষ করছে (বাকিরা শুধু নিজে শেষ হয়) */
    struct thread *wait_thread;     /* wait4-এ ঘুমন্ত থ্রেড */
    struct kmutex mm_lock;          /* brk/mmap/munmap/mprotect — থ্রেডরা একসাথে না বদলায়
                                     * (৩৪ঙ-৩খ: এগুলো এখন BKL ছাড়া; fork-এর কপি আর স্ট্যাক বাড়ানোও নেয়) */
    spinlock_t cwd_lock;            /* ধাপ ৩৪ঙ-৪: cwd — ফাইলের syscall BKL ছাড়া, এক থ্রেড chdir করলে অন্যজন
                                     * অর্ধেক-লেখা পথ যেন না পড়ে */
    /* ধাপ ৩৭প: অগ্রাধিকার (Linux-এর nice: −২০ … ১৯) — < 0 উঁচু (ডেস্কটপ, শব্দ), 0 সাধারণ, > 0 নিচু (কম্পাইল)।
     * nice_auto = নাম দেখে কার্নেল বসিয়েছে (exec-এ অন্য প্রোগ্রাম হলে আবার 0); setpriority দিলে 0 (থেকে যায়) */
    int nice, nice_auto;
    /* ---- ধাপ ৩৮ত: ptrace (kernel/proc/ptrace.c) — মা debugger ---- */
    int traced;                     /* মা (ppid) এই প্রসেস ধরে আছে */
    int pt_options;                 /* PTRACE_O_* (এখন শুধু EXITKILL) */
    volatile int pt_stopped;        /* ptrace-stop: থেমে আছে, মা ছাড়বে */
    int pt_reported;                /* wait4 এই থামা মা-কে জানিয়েছে */
    int pt_stopsig, pt_sigcode;     /* কোন signal-এ, siginfo-র code */
    int pt_resume_sig;              /* CONT/STEP-এর data — যে signal আসলে পৌঁছাবে */
    int pt_step;                    /* single-step চলছে (TF) */
    uint64_t pt_addr;               /* siginfo-র addr (breakpoint-এর পরের rip, ফল্টের ঠিকানা) */
    struct interrupt_frame *pt_frame;   /* থামা থ্রেডের ইউজার ফ্রেম (তার কার্নেল-স্ট্যাকে) */
    struct thread *pt_thread;       /* থামা থ্রেড */
    /* ---- ধাপ ৪০থ: seccomp (kernel/proc/seccomp.c) ---- */
    struct seccomp_filter *seccomp; /* NULL = সব syscall চলে; একবার বসলে আর যায় না (fork, execve-তেও থাকে) */
    int no_new_privs;
    /* ---- ধাপ ৪০প: ফায়ারওয়াল — চলা প্রোগ্রামের পুরো পথ (execve-র পথ; fork-এ সন্তান পায়; কার্নেলের প্রসেসে "") ---- */
    char exe[PROC_EXE_MAX];
    struct cred cred;               /* ধাপ ৪২ড */
    int fb_mapped;                  /* ধাপ ৪২ধ: /dev/fb0 কখনো mmap করেছে (fork-এ সন্তানও) */
    int fb_flushes;                 /* ধাপ ৪২aw: আঁকার পরে জানায় (FBIO_ROZ_FLUSH); না জানালে কার্নেল পুরো পর্দা পাঠাতে থাকে */
};
void     cred_init(struct cred *c);             /* root, umask 022 */
uint32_t cred_pid_uid(int pid);                 /* ওই প্রসেসের uid; না থাকলে (বা কার্নেল) 0 */
/* ধাপ ৪২ঢ: root (বা কার্নেল নিজে) কিনা; আর c-কে signal/nice/ptrace দেওয়া যায় কিনা (নিজের প্রসেস বা root) */
int      cred_is_root(void);
int      cred_may_touch(const struct process *c);
int      cred_in_group(uint32_t gid);           /* চলতি প্রসেস এই গ্রুপে (egid বা বাড়তি) */
void     cred_register(void);                   /* syscall 95, 102-108, 113-120 */
int proc_prio_class(const struct process *p);   /* ধাপ ৩৭প: 0 উঁচু, 1 সাধারণ, 2 নিচু */
/* ধাপ ৩৮ত: ptrace (ptrace.c) */
void ptrace_init(void);
int  ptrace_signal_stop(struct process *p, struct interrupt_frame *f, int sig, int code, uint64_t addr);   /* ৪০ঘ: code/addr */
void ptrace_trap(struct process *p, struct interrupt_frame *f);
void ptrace_exec(struct process *p);
void ptrace_parent_gone(struct process *c);
int  ptrace_wait_report(struct process *c, int *status);
void proc_wake_wait4_all(struct process *p);

void proc_init(void);
void proc_set_aslr(int on);                    /* ধাপ ৩৯ঝ: cmdline noaslr → 0 */
int  proc_aslr(void);

/* কার্নেল থেকে নতুন প্রসেস (ppid 0), stdin/stdout/stderr = /dev/console।
 * argv NULL-সমাপ্ত (NULL হলে argv[0] = path)। ফেরত pid বা -ERRNO। */
int proc_spawn(const char *path, const char *const *argv, int autoreap);

/* কার্নেলের কোনো থ্রেড থেকে অপেক্ষা: শেষ হলে status (wait4-এর মতো এনকোড করা) দেয়,
 * timeout_ms = 0 মানে চিরকাল; সময় ফুরালে -ETIMEDOUT */
int proc_wait_kernel(int pid, int *status, uint64_t timeout_ms);

int  proc_kill(int pid, int sig);
/* ধাপ ১৪: গ্রুপের সবাইকে (ফেরত: কয়জন সত্যিই পেল — উপেক্ষা করা বাদে; কেউ না হলে -ESRCH) */
int  proc_kill_group_user(int pgid, int sig);    /* ধাপ ৪২ঢ: kill(-pgid) syscall: শুধু যাদের দেওয়া যায় */
int  proc_group_foreign(int pgid);               /* ধাপ ৪২ণ */
int  proc_kill_group(int pgid, int sig);
int  proc_group_would_take(int pgid, int sig);   /* ধাপ ৩৪ঙ-১: শুধু দেখা */
/* zombie প্রসেসের struct মুক্ত করা (sched.c-র reaper ও wait ডাকে) */
void proc_free(struct process *p);
struct process *proc_current(void);
struct process *proc_find(int pid);
size_t proc_count(void);
struct process *proc_at(size_t index);

/* syscall-এর জন্য (sys_proc.c) */
int64_t proc_fork(struct interrupt_frame *frame);
int64_t proc_execve(struct interrupt_frame *frame, const char *path,
                    char *const *uargv, char *const *uenvp);
void    proc_exit(int code, int sig);   /* ফেরে না */
int64_t proc_wait4(int pid, int *ustatus, int options);

/* ধাপ ১৬খ-১: signal পাঠানোর বিস্তারিত সহ (siginfo-র জন্য) — kernel/proc/signal.c */
int  proc_send_signal(struct process *p, int sig, int sender, int code, int status);
int  proc_signal_pending(const struct process *p);     /* ঘুম ভাঙার মতো কিছু আছে (চলমান থ্রেডের চোখে; ৪০ঘ) */
struct thread;
int  proc_thread_signal_pending(const struct thread *t);   /* ধাপ ৪০ঘ: এই থ্রেড পাবে এমন signal আছে */
int  proc_send_signal_thread(struct thread *t, int sig, int sender, int code);   /* ধাপ ৪০ঘ: শুধু এই থ্রেডকে */
void proc_signal_fork(struct process *child, const struct process *parent);
void proc_signal_exec(struct process *p);
/* ইউজার-মোডে ফেরার ঠিক আগে (sched.c): handler-এর ফ্রেম বসানো বা ডিফল্ট কাজ */
void proc_signal_deliver(struct interrupt_frame *frame);
/* CPU এক্সেপশন থেকে signal: handler থাকলে 1 (ফ্রেম পরে বসবে), নইলে 0 */
int  proc_signal_fault(struct process *p, int sig, uint64_t addr);
/* ধাপ ৪০থ: seccomp-এর TRAP — SIGSYS এই থ্রেডে; handler থাকলে 1, নইলে 0 (তখন প্রসেস শেষ) */
int  proc_signal_sigsys(struct process *p, uint64_t rip, int nr, int data);
void proc_signal_init(void);
/* সংকেত এলে জাগানো: signal-পাওয়া থ্রেড আর sigsuspend/pause-এ থাকা থ্রেডগুলো */
void proc_wake_for_signal(struct process *p);

/* ধাপ ১৬খ-২: থ্রেড — kernel/proc/process.c আর futex.c */
int     proc_alloc_tid(void);
int64_t proc_clone(struct interrupt_frame *frame, uint64_t flags, uint64_t newsp,
                   uint64_t uptid, uint64_t uctid, uint64_t tls);
void    proc_thread_exit(int code);     /* শুধু এই থ্রেড (শেষ থ্রেড হলে পুরো প্রসেস); ফেরে না */
int     futex_wake_addr(struct process *p, uint64_t uaddr, int n);
void    futex_init(void);

/* ইউজার-মোডের এক্সেপশন (idt.c-র hook): 1 = সামলানো হয়েছে */
int proc_user_fault(struct interrupt_frame *frame);
int proc_lazy_user_fault(struct interrupt_frame *frame);    /* ধাপ ৪০ন: idt.c (ইউজার-মোডে না-আসা পেজ) */
void proc_fault_in(struct process *p, uint64_t addr, size_t len);   /* ধাপ ৪০ন: ptrace.c */
int proc_kernel_cow_fault(struct interrupt_frame *frame);   /* ধাপ ৩৪ঙ-৬: idt.c (কার্নেল-মোডে COW পেজে লেখা) */

/* পাথ: আপেক্ষিক হলে প্রসেসের cwd যোগ করে পরম পাথ বানায় */
int proc_abs_path(const char *in, char *out, size_t size);

/* wait4 status এনকোডিং (Linux) */
#define W_EXITCODE(code)   (((code) & 0xFF) << 8)
#define W_SIGNALED(sig)    ((sig) & 0x7F)
#define WNOHANG 1

#endif
