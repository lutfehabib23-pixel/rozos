/* rozOS — থ্রেড ও শিডিউলার (ধাপ ৬)
 *
 * নকশা:
 *   - round-robin, প্রতি থ্রেড 10 ms (SCHED_SLICE_MS); টাইমারের tick hook দিয়ে গোনা।
 *   - preemption শুধু ইউজার-মোডে: ইন্টারাপ্ট বা syscall শেষে ইউজারে ফেরার মুহূর্তে
 *     সময় ফুরালে অন্য থ্রেডে যায়। কার্নেল কোড নিজে থেকে না ছাড়লে (sleep, block,
 *     sched_relax) মাঝপথে থামে না — তাই heap/PMM/VMM-এ lock লাগে না (ধাপ ৬-এ, একক CPU-তে)।
 *     ধাপ ৩৬ভ-এর টীকা: এখন সব কোর চলে — কার্নেলের কাজ Big Kernel Lock-এ (একসাথে একজন), আর heap/PMM/VMM,
 *     ইন্টারাপ্টের ভাগের ডেটা, unix socket ইত্যাদির নিজস্ব spinlock আছে (kernel/proc/sched.c-র মাথা দেখুন)।
 *   - কার্নেল-থ্রেডের proc = NULL; ইউজার থ্রেডের proc = তার প্রসেস (rozos/proc.h)।
 *   - প্রতিটি থ্রেডের নিজস্ব কার্নেল স্ট্যাক (32 KiB) ও FPU/SSE অবস্থা (fxsave)।
 *   - বুটের থ্রেড ("kmain", tid 0) Limine-এর স্ট্যাকেই চলে; idle থ্রেড hlt করে। */
#ifndef ROZOS_SCHED_H
#define ROZOS_SCHED_H

#include <stdint.h>
#include <stddef.h>
#include <rozos/compiler.h>

#define SCHED_SLICE_MS      10
#define SCHED_KSTACK_SIZE   (32 * 1024)
#define SCHED_NAME_MAX      32

enum thread_state {
    THREAD_READY = 0,
    THREAD_RUNNING,
    THREAD_SLEEPING,     /* wake_tick পর্যন্ত */
    THREAD_BLOCKED,      /* sched_wake() না হওয়া পর্যন্ত */
    THREAD_DEAD
};

struct process;
struct interrupt_frame;

#define SCHED_FPU_AREA_MAX 1024    /* ধাপ ৩২খ: xsave এলাকার সর্বোচ্চ মাপ (x87+SSE+AVX = ৮৩২) */

struct ev_set;
struct thread {
    /* ধাপ ৩২খ: FPU/SSE/AVX অবস্থা। CPU-তে XSAVE+AVX থাকলে xsave এলাকা (x87+SSE+AVX = ৮৩২
     * বাইট, ৬৪-বাইটে সারিবদ্ধ হতে হয়), না থাকলে আগের মতো fxsave-এর ৫১২ বাইট। kmalloc ১৬-বাইটে
     * সারিবদ্ধ দেয়, তাই বাফার একটু বড় আর fpu = তার ভেতরের ৬৪-বাইট-সারিবদ্ধ ঠিকানা
     * (sched_thread_fpu_setup)। মাপ: sched_fpu_size()। প্রথম ৫১২ বাইট সবসময় fxsave-এর বিন্যাস। */
    uint8_t fpu_buf[SCHED_FPU_AREA_MAX + 64] ROZ_ALIGNED(16);
    uint8_t *fpu;
    int tid;
    char name[SCHED_NAME_MAX];
    enum thread_state state;
    uint64_t ksp;                        /* switch_context-এর সংরক্ষিত rsp */
    void *kstack;                        /* NULL = বুটের স্ট্যাক */
    size_t kstack_size;
    uint64_t wake_tick;
    uint64_t cpu_ticks;                  /* কত টিক CPU পেয়েছে */
    uint64_t fs_base;                    /* ইউজার TLS (arch_prctl) */
    int fs_user;                         /* ধাপ ৪২ঢ: ইউজারের দেওয়া পথে কাজ চলছে — অনুমতি দেখা হবে (1 = euid, 2 = access(): আসল uid) */
    uint64_t sys_nr;                     /* ধাপ ১৬খ-১: শেষ syscall-এর নম্বর (SA_RESTART-এর জন্য) */
    /* ধাপ ১৬খ-২: একই প্রসেসে কয়েকটা থ্রেড */
    int utid;                            /* ইউজারের দেখা thread id (gettid; মূল থ্রেডে = pid) */
    uint64_t clear_child_tid;            /* শেষ হলে এখানে 0 লিখে futex wake (pthread_join) */
    int exit_req;                        /* exit_group/execve: ইউজারে ফেরার আগে শেষ হও */
    int sig_waiting;                     /* sigsuspend/pause-এ: signal এলে জাগাতে হবে */
    /* ধাপ ২০খ: একাধিক কোর */
    int resume_any;                      /* READY অবস্থায়: 1 = যেকোনো কোরে চলতে পারে (ইউজারে ফেরার মুখে
                                          * থেমেছে), 0 = শুধু CPU 0 (কার্নেলের মাঝে থেমেছে) */
    int cpu;                             /* শেষ যে কোরে চলেছে */
    int entry_cpu;                       /* শেষ syscall যে কোর থেকে এসেছিল (getcpu) */
    int want_iret;                       /* sched_force_iret — কোর বদলালেও যেন হারায় না */
    int in_relax;                        /* ধাপ ২০গ: sched_relax-এ ঘুরে অপেক্ষা (Performance-এ "waiting") */
    int ev_wait;                         /* ধাপ ২০ঘ: sched_wait_event-এ ঘুমিয়ে (ঘটনা এলে জাগবে) */
    const struct ev_set *ev_set;         /* ধাপ ৪১খ: ev_wait-এ কোন কোন চাবিতে জাগবে (ঘুমন্ত থ্রেডের স্ট্যাকে); NULL = যেকোনো ঘটনায় */
    int ev_told;                         /* ধাপ ৪১খ: এই syscall নিজেই ঠিক চাবিতে জানিয়েছে — শেষে সবাইকে জাগানো নয় */
    int own_nice, nice;                  /* ধাপ ৪১খ: own_nice = ১ হলে এই থ্রেডের নিজের অগ্রাধিকার (শব্দের থ্রেড) */
    uint64_t ev_seen;                    /* ধাপ ২০ঘ: শেষবার দেখা ঘটনা-নম্বর (ev_gen) */
    volatile uint64_t *wq;               /* ধাপ ২০ঙ-২: sched_wq_wait-এ এই গণনার জন্য ঘুমিয়ে */
    struct process *proc;
    uint16_t starve;                /* ধাপ ৩৭প: READY অবস্থায় কত ms বাছাই হয়নি (STARVE_MS হলে এবার এটাই) */
    uint16_t bkl_sys;                    /* ধাপ ৩৭ফ: শেষ syscall + 1 (০ = কার্নেল থ্রেড) — BKL-এর মাপ কোন syscall-এ */
    struct thread *next;                 /* সব থ্রেডের তালিকা */
    /* ধাপ ৩৪ঙ-২: Big Kernel Lock আর কোরের মালিকানা */
    int bkl_depth;                       /* কতবার BKL নিয়েছে (০ = নেয়নি); চলার সময় >০ হলে lock সত্যিই ধরা,
                                          * ঘুমালে switch_to ছেড়ে দেয়, আবার চলার মুখে নেয় */
    volatile int on_cpu;                 /* ১ = এখন কোনো কোরে চলছে (অবস্থা READY হলেও) — অন্য কোর তুলবে না */
    struct thread *dead_next;            /* শেষ হওয়া থ্রেডের তালিকা (reap_dead) */
    int in_wait4;                        /* ধাপ ৩৪ঙ-২: wait4-এ ঘুমিয়ে (একই প্রসেসের কয়েকটা থ্রেড একসাথে) */
    /* ধাপ ৪০ঘ: প্রতি থ্রেডের signal (Linux-এর মতো) — mask থ্রেডের; থ্রেডকে পাঠানো (tkill/tgkill/pthread_kill,
     * নিজের ফল্ট) এখানে অপেক্ষমাণ, প্রসেসকে পাঠানো (kill, alarm, SIGCHLD) আগের মতো proc->sigpending-এ */
    uint64_t sigmask;                    /* বন্ধ করা (blocked) */
    uint64_t saved_sigmask;              /* sigsuspend-এর আগের mask */
    int have_saved_mask;
    uint64_t sigpending;                 /* শুধু এই থ্রেডের অপেক্ষমাণ (বিট n-1) */
    int tsig_code[64];                   /* তার siginfo.si_code (NSIG_ROZ = 64) */
    int tsig_sender[64];                 /* তার siginfo.si_pid */
    uint32_t tsig_uid[64];               /* ধাপ ৪২ড: তার siginfo.si_uid */
    /* ধাপ ৪০জ: sigaltstack থ্রেডের (আগে প্রসেসের — দুই থ্রেড একই স্ট্যাকে handler চালাতে পারত); size 0 = নেই।
     * নতুন থ্রেড শুরু হয় ছাড়া, fork-এর সন্তান ডাকা থ্রেডেরটা পায় */
    uint64_t altstack_sp, altstack_size;
    int sigsys_data;                     /* ধাপ ৪০থ: seccomp TRAP-এর data (siginfo.si_errno) */
    uint64_t fault_addr;                 /* এই থ্রেডের ফল্টের ঠিকানা (SIGSEGV/SIGBUS/SIGFPE/SIGILL/SIGTRAP) */
};

typedef int (*kthread_fn_t)(void *arg);

void sched_init(void);                   /* বুটের থ্রেড + idle; টাইমার hook বসায় */
int  sched_active(void);
int  sched_can_sleep(void);              /* শিডিউলার চালু ও চলমান থ্রেড idle নয় */

struct thread *sched_current(void);
void sched_force_iret(void);              /* ধাপ ১৬খ-১: এবারের syscall ফেরা iretq দিয়ে */
/* ধাপ ১৬খ-২: একটা প্রসেসের সব থ্রেডে fn (IF = 0 অবস্থায়), utid দিয়ে থ্রেড খোঁজা */
struct process;
void sched_for_each_proc_thread(struct process *p, void (*fn)(struct thread *t, void *arg), void *arg);
struct thread *sched_find_utid(int utid);
struct thread *sched_create_kthread(const char *name, kthread_fn_t fn, void *arg);
/* ইউজার থ্রেড: frame (সম্পূর্ণ interrupt_frame) কার্নেল স্ট্যাকের মাথায় কপি হয়,
 * প্রথমবার চালু হলে সেখান থেকে iretq করে ইউজার-মোডে যায়। READY অবস্থায় থাকে না —
 * সব তৈরি শেষে sched_start_thread() দিতে হয়। */
struct thread *sched_create_user_thread(const char *name, struct process *proc,
                                        const struct interrupt_frame *frame,
                                        const uint8_t *fpu_state);
void sched_start_thread(struct thread *t);

/* IF = 0 অবস্থায় ডাকতে হয় (cpu_irq_save) */
void schedule(void);
void sched_yield(void);
void sched_sleep_ms(uint64_t ms);
void sched_block(void);                  /* IF = 0 অবস্থায়: BLOCKED করে schedule() */
void sched_wake(struct thread *t);       /* BLOCKED/SLEEPING → READY */

/* ধাপ ২০খ: একাধিক কোর (sched.c) */
unsigned sched_this_cpu(void);           /* এই কোরের নম্বর */
void sched_migrate_cpu0(void);           /* AP-তে: কার্নেলের কাজের আগে CPU 0-তে যাওয়া (IF = 0) */
void sched_ap_tick(void);                /* AP-র টাইমার */
void sched_ipi_resched(void);            /* resched IPI */
void sched_ap_idle_loop(volatile uint64_t *wakeups);   /* AP-র idle (ফেরে না) */
void sched_register_cpu(unsigned index, void *cpu_local, void *rsp0_slot);
void sched_enable_aps(int on);
int  sched_aps_enabled(void);
struct vmm_space;
int  sched_space_on_ap(struct vmm_space *sp);   /* কোন AP-তে লোড (0 = কোনোটায় নয়) */
void sched_kick_aps(void);
struct thread *sched_cpu_current(unsigned index);
/* ধাপ ৩৪ঙ-২: কার্নেল সব কোরে (Big Kernel Lock)
 *   কার্নেলের কোড যেকোনো কোরে চলে, কিন্তু একসাথে একটাই থ্রেড — BKL ধরে। থ্রেড ঘুমালে/অপেক্ষায়
 *   গেলে BKL নিজেই ছাড়ে (switch_to), আবার চলার আগে নেয়। ইন্টারাপ্ট হ্যান্ডলার BKL নেয় না।
 *   ঢোকার জায়গা: syscall, ইউজার-মোডের এক্সেপশন, কার্নেল থ্রেড (জন্ম থেকে), signal/exit (ইউজারে ফেরার
 *   মুখে)। ইউজারে ফেরার আগে পুরো ছাড়া। বুট অপশন `nosmpk` = আগের নিয়ম (AP থেকে CPU 0-তে সরা)। */
void sched_bkl_enter(void);              /* এই থ্রেড BKL নেয় (একই থ্রেড বারবার নিতে পারে) */
void sched_bkl_exit(void);               /* একবার ছাড়া (গভীরতা ০ হলে সত্যিই ছাড়ে) */
int  sched_bkl_release(void);            /* ধাপ ৪১গ: লম্বা কাজের আগে পুরো ছাড়া (গভীরতা যা-ই হোক); ফেরত আগের গভীরতা */
void sched_bkl_restore(int depth);       /* ধাপ ৪১গ: ওপরেরটার পরে আগের গভীরতায় ফিরিয়ে নেওয়া (mm_lock ধরা অবস্থায় নয়) */
int  sched_bkl_held(void);               /* চলমান থ্রেড BKL ধরে আছে কিনা */
struct thread *sched_bkl_owner(void);    /* hangwatch/kmon */
int  sched_smp_kernel(void);             /* ১ = কার্নেলের কাজ সব কোরে (৩৪ঙ-২), ০ = শুধু CPU 0 */
uint64_t sched_bkl_stats(uint64_t *contended);   /* মোট নেওয়া, কতবার অপেক্ষা করতে হয়েছে */
/* ঠিকানা-স্থান কোন কোরে লোড (vmm.c — TLB আর মোছার আগে) */
struct vmm_space *sched_ap_space(void);  /* এই AP-তে লোড (NULL = কার্নেল); CPU 0-তে অর্থহীন */
void sched_set_ap_space(struct vmm_space *sp);
int  sched_space_elsewhere(struct vmm_space *sp);   /* নিজে ছাড়া অন্য কোনো কোরে লোড আছে কিনা */
void sched_release_space(struct vmm_space *sp);     /* অন্য সব কোর এটা ছেড়ে দেওয়া পর্যন্ত অপেক্ষা */
void sched_finish_switch(void);
/* ধাপ ২০গ: Settings > Performance (syscall 512) */
int  sched_cpu_times(unsigned index, uint64_t *busy_ms, uint64_t *idle_ms, uint64_t *wait_ms);
void sched_thread_counts(unsigned *all, unsigned *user);
/* ধাপ ২০ঘ: ঘটনা-ভিত্তিক ঘুম। অপেক্ষার লুপ: while (!শর্ত) { abort দেখা; sched_relax(); }
 * sched_relax() = sched_wait_event(SCHED_RELAX_MS): আগের বারের পরে কোনো ঘটনা হয়ে থাকলে সাথে সাথে
 * ফেরে (শর্ত আবার দেখতে), নইলে ঘুমায় — পরের sched_event() বা max_ms পর্যন্ত। IF = 1 করে ফেরে।
 * sched_event(): অবস্থা বদলেছে (ডেটা এল, জায়গা হলো, বন্ধ হলো, signal) — ঘুমন্ত সবাই জাগে।
 * যেকোনো জায়গা থেকে ডাকা যায় (ইন্টারাপ্ট, যেকোনো কোর, kmutex ধরে)। */
#define SCHED_RELAX_MS 10
void sched_event(void);
void sched_wait_event(uint64_t max_ms);
uint64_t sched_event_count(void);
/* ধাপ ৪১খ: চাবি-ওয়ালা ঘটনা। sched_event() সবাইকে জাগায় — কয়েকটা ট্যাব খোলা থাকলে শ-খানেক থ্রেড poll-এ, প্রতিটা
 * pipe/socket-এর লেখায় সবাই জেগে নিজের সব fd আবার দেখত। এখন যে জিনিস বদলেছে তার চাবি (ঠিকানার hash) দেওয়া হয়; যারা
 * সেটার অপেক্ষায় শুধু তারা জাগে। hash মিলে গেলে শুধু বাড়তি জাগা।
 *   struct ev_set w = EV_SET_INIT;  ev_set_add(&w, চাবি)...;  seen = sched_event_seen(&w);  শর্ত দেখা;
 *   না হলে sched_wait_event_key(&w, seen, ms)
 * EVK_ANY যোগ করলে সাধারণ sched_event()-ও জাগায়: যে জিনিস (ডিভাইস, pty) নিজের চাবি জানায় না তাদের জন্য, আগের
 * মতো। সব fd-র চাবি থাকলে (pipe, socket, eventfd, এদের epoll) EVK_ANY লাগে না, আর অন্য প্রোগ্রামের কাজে সে জাগে না। */
#define EVK_ANY 0xFFFFFFFEu
#define EVK_NET 0xFFFFFFFFu              /* কার্ডে ফ্রেম এল বা socket-এ কাজ হলো — netd */
#define EV_SET_MAX 8
struct ev_set {
    uint32_t n;                          /* > EV_SET_MAX: অনেক চাবি, শুধু mask দেখা হয় (মোটা দাগে) */
    uint32_t any;                        /* EVK_ANY যোগ করা হয়েছে */
    uint32_t key[EV_SET_MAX];
    uint64_t mask;                       /* প্রতি চাবির একটা বিট */
};
#define EV_SET_INIT { 0, 0, { 0 }, 0 }
void ev_set_add(struct ev_set *w, uint32_t key);
uint32_t sched_event_key_of(const void *obj);
uint64_t sched_event_seen(const struct ev_set *w);
void sched_event_key(uint32_t key);
void sched_wait_event_key(const struct ev_set *w, uint64_t seen, uint64_t max_ms);
void sched_event_told(void);             /* চলমান syscall-এর শেষে সাধারণ sched_event() লাগবে না */
int  sched_set_thread_nice(int nice);    /* চলমান থ্রেডের নিজের অগ্রাধিকার */
/* ধাপ ২০ঙ-২: নির্দিষ্ট অপেক্ষার সারি — sched_event সবাইকে জাগায়, এটা শুধু এই গণনার অপেক্ষমাণদের।
 *   uint64_t seen = gen;  (আগে)  →  শর্ত দেখা  →  না হলে sched_wq_wait(&gen, seen, ms)
 *   উৎপাদক (ইন্টারাপ্টেও): অবস্থা বদলে sched_wq_wake(&gen)
 * seen-এর পরে gen বদলে থাকলে সাথে সাথে ফেরে — সংকেত হারায় না। IF = 1 করে ফেরে। */
void sched_wq_wait(volatile uint64_t *gen, uint64_t seen, uint64_t max_ms);
void sched_wq_wake(volatile uint64_t *gen);
ROZ_NORETURN void sched_thread_exit(void);

/* অপেক্ষার লুপের জন্য (আগের cpu_sti_hlt()-এর জায়গায়): IF = 0 অবস্থায় ডাকা হয়,
 * IF = 1 করে ফেরে। অন্য থ্রেড তৈরি থাকলে তাদের সুযোগ দেয়, নইলে hlt। */
void sched_relax(void);
/* চলমান থ্রেডের প্রসেস kill হয়েছে কিনা — অপেক্ষার লুপগুলো -EINTR দিতে পারে */
int  sched_should_abort(void);

/* ইউজার-মোডে ফেরার ঠিক আগে (ইন্টারাপ্ট ও syscall শেষে, IF = 0): সময় ফুরালে
 * schedule(), kill হলে প্রসেস শেষ */
void sched_return_to_user(struct interrupt_frame *frame);

/* FPU/SSE: নতুন থ্রেডের শুরুর অবস্থা ও চলমান থ্রেডের অবস্থা সংরক্ষণ */
const uint8_t *sched_fpu_initial_state(void);
void sched_fpu_save_current(void);
void sched_fpu_load(const uint8_t *state);
/* ধাপ ৩২খ: XSAVE/AVX — এলাকার মাপ (৫১২ = শুধু fxsave), XSAVE চালু কিনা, প্রতিটা কোরে চালু করা
 * (BSP sched_init-এ, AP smp_ap_main-এ), অচেনা (ইউজারের) এলাকা নিরাপদ করা (xrstor-এর #GP এড়াতে) */
uint32_t sched_fpu_size(void);
int  sched_fpu_xsave(void);
uint64_t sched_fpu_xcr0(void);
void sched_fpu_cpu_init(void);
void sched_fpu_sanitize(uint8_t *area);
void sched_thread_fpu_setup(struct thread *t);
void sched_set_fs_base(uint64_t base);   /* চলমান থ্রেডের */

/* তালিকা দেখা (kmon ps) */
size_t sched_thread_count(void);
struct thread *sched_thread_at(size_t index);
const char *sched_state_name(enum thread_state s);
uint64_t sched_switch_count(void);

/* ---------- kernel mutex (ধাপ ৬) ----------
 * একই থ্রেড একাধিকবার নিতে পারে (recursive)। অন্য থ্রেডের হাতে থাকলে
 * sched_yield() করে অপেক্ষা করে। শিডিউলার চালুর আগে শুধু গণনা রাখে। */
struct kmutex {
    struct thread *owner;
    unsigned depth;
    const char *name;
    uint64_t contended;                  /* কতবার অপেক্ষা করতে হয়েছে */
    unsigned waiting;                    /* ধাপ ২৫ক: এই মুহূর্তে কয়টা থ্রেড অপেক্ষায় */
    volatile uint64_t wq_gen;            /* ধাপ ৩৭য: নিজের অপেক্ষার সারি (ছাড়লে বাড়ে) — আগে বৈশ্বিক ঘটনায় ঘুম,
                                          * প্রতিটা ছাড়ায় ডেস্কটপের সব ঘুমন্ত প্রোগ্রামও জাগত */
};

#define KMUTEX_INIT(n) { NULL, 0, (n), 0, 0, 0 }      /* ৩৭য: শেষে wq_gen */

void kmutex_lock(struct kmutex *m);
/* ধাপ ২৫গ: অপেক্ষা না করে নেওয়ার চেষ্টা — 1 = নেওয়া গেল (নিজের হাতে থাকলেও), 0 = অন্যের হাতে */
int kmutex_trylock(struct kmutex *m);
void kmutex_unlock(struct kmutex *m);
/* ধাপ ২৫ক: ছেড়ে দিয়ে, কেউ অপেক্ষায় থাকলে তাকে একবার চলতে দেওয়া (sched_yield)।
 * যে থ্রেড lock বারবার ছেড়ে সঙ্গে সঙ্গে আবার নেয় (USB-তে হাজার হাজার লেখা), তার জন্য —
 * নইলে অপেক্ষমাণ থ্রেড (usbd: মাউস/কিবোর্ড) কখনো সুযোগ পায় না। */
void kmutex_unlock_yield(struct kmutex *m);
/* পুরোপুরি ছেড়ে দিয়ে গভীরতা ফেরত (ব্লকিং ডিভাইস পড়ার আগে); পরে kmutex_relock */
unsigned kmutex_release_all(struct kmutex *m);
void kmutex_relock(struct kmutex *m, unsigned depth);

#endif
