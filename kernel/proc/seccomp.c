/* rozOS — ধাপ ৪০থ: seccomp, অর্থাৎ "এখন থেকে আমি শুধু এই syscall-গুলোই ডাকব" (Linux-এর একই ABI)
 *
 * rozOS-এ সব প্রসেস root, তাই ভুল ওয়েব পেজ ব্রাউজারের ভেতরে কোড চালাতে পারলে পুরো কম্পিউটার তার হাতে।
 * প্রোগ্রাম অচেনা ডেটা ছোঁয়ার আগে একটা ছোট filter বসায় (prctl(PR_SET_SECCOMP) বা seccomp()); তারপর তার
 * প্রতিটা syscall আগে filter-এ যায়। filter তুলে নেওয়া যায় না, শুধু আরও কড়া করা যায়; fork আর execve-র পরেও থাকে।
 *
 * filter = classic BPF: struct seccomp_data (syscall নম্বর, arch, rip, ৬টা আর্গুমেন্ট) পড়ে একটা মান ফেরায়:
 *   ALLOW  চলুক            ERRNO  না চালিয়ে ভুল ফেরত       TRAP  SIGSYS (handler নিজে সামলাতে পারে)
 *   LOG    চলুক, লগে লেখা   KILL   পুরো প্রসেস শেষ (SIGSYS)   TRACE, USER_NOTIF  নেই: ENOSYS
 * কয়েকটা filter থাকলে সবগুলো চলে, সবচেয়ে কড়াটা জেতে। বসানোর সময় পুরো প্রোগ্রাম যাচাই হয়: লাফ শুধু সামনে আর
 * সীমার ভেতরে, শেষ নির্দেশ RET — তাই চালানো সবসময় শেষ হয় আর কার্নেলের মেমোরি ছোঁয় না।
 *
 * Linux থেকে তফাৎ: তালিকা থ্রেডের নয়, প্রসেসের — এক থ্রেড বসালে সব থ্রেডে (SECCOMP_FILTER_FLAG_TSYNC-এর মতো),
 * আর KILL_THREAD-ও পুরো প্রসেস শেষ করে। আর্গুমেন্টের পয়েন্টার filter পড়তে পারে না (Linux-এও না)। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/seccomp.h>
#include <rozos/syscall.h>
#include <rozos/proc.h>
#include <rozos/sched.h>
#include <rozos/spinlock.h>
#include <rozos/uaccess.h>
#include <rozos/heap.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <arch/x86_64/cpu.h>
#include <arch/x86_64/idt.h>

const char *syscall_name(unsigned nr);            /* syscall/syscall.c */

#define PR_SET_NAME          15
#define PR_GET_NAME          16
#define PR_GET_SECCOMP       21
#define PR_SET_SECCOMP       22
#define PR_SET_NO_NEW_PRIVS  38
#define PR_GET_NO_NEW_PRIVS  39
#define PR_ROZ_THREAD_NICE   0x524F5A01     /* ধাপ ৪১খ: এই থ্রেডের নিজের nice */

#define SECCOMP_MODE_FILTER       2
#define SECCOMP_SET_MODE_FILTER   1
#define SECCOMP_GET_ACTION_AVAIL  2
#define FLAG_TSYNC       1u                      /* সবসময়ই তাই */
#define FLAG_LOG         2u
#define FLAG_SPEC_ALLOW  4u

#define RET_KILL_PROCESS 0x80000000u
#define RET_KILL_THREAD  0x00000000u
#define RET_TRAP         0x00030000u
#define RET_ERRNO        0x00050000u
#define RET_TRACE        0x7ff00000u
#define RET_USER_NOTIF   0x7fc00000u
#define RET_LOG          0x7ffc0000u
#define RET_ALLOW        0x7fff0000u
#define RET_ACTION       0xffff0000u
#define RET_DATA         0x0000ffffu

#define ARCH_X86_64      0xC000003Eu

struct sock_filter { uint16_t code; uint8_t jt, jf; uint32_t k; };
struct sock_fprog  { uint16_t len; uint16_t pad[3]; uint64_t filter; };
struct seccomp_data { int32_t nr; uint32_t arch; uint64_t ip; uint64_t args[6]; };
_Static_assert(sizeof(struct seccomp_data) == 64, "seccomp_data ABI");

#define BPF_MAXINSNS   4096
#define TOTAL_MAX      32768                     /* এক প্রসেসের সব filter মিলে (Linux: MAX_INSNS_PER_PATH) */
#define BPF_MEMWORDS   16

struct seccomp_filter {
    int refs;                                    /* কয়টা প্রসেস আর পরের filter এটা ধরে (set_lock-এ) */
    unsigned total;                              /* এটা আর আগের সব মিলিয়ে নির্দেশ */
    int log;                                     /* FLAG_LOG */
    struct seccomp_filter *prev;                 /* আগে বসানোটা; বসানোর পরে আর কিছুই বদলায় না */
    unsigned len;
    struct sock_filter prog[];
};

static spinlock_t set_lock = SPINLOCK_INIT;      /* দুই থ্রেড একসাথে বসালে কোনোটা যেন না হারায় */

/* ---------- BPF ---------- */

#define CLS(c)  ((c) & 0x07)
enum { LD, LDX, ST, STX, ALU, JMP, RET, MISC };

/* গ্রহণ করা নির্দেশ: seccomp-এ Linux যা নেয়। ফেরত 0 বা -EINVAL */
static int bpf_validate(const struct sock_filter *p, unsigned n)
{
    unsigned i;
    if (!n) return -EINVAL;
    for (i = 0; i < n; i++) {
        uint32_t k = p[i].k;
        switch (p[i].code) {
        case 0x20:                               /* LD W ABS: seccomp_data থেকে */
            if (k >= sizeof(struct seccomp_data) || (k & 3)) return -EINVAL;
            break;
        case 0x00: case 0x01:                    /* LD, LDX IMM */
        case 0x80: case 0x81:                    /* LD, LDX LEN */
        case 0x04: case 0x0c: case 0x14: case 0x1c: case 0x24: case 0x2c: case 0x3c:   /* ADD SUB MUL, DIV X */
        case 0x44: case 0x4c: case 0x54: case 0x5c: case 0x6c: case 0x7c:              /* OR AND, LSH X RSH X */
        case 0x84: case 0xa4: case 0xac:         /* NEG XOR */
        case 0x07: case 0x87:                    /* TAX TXA */
        case 0x06: case 0x16:                    /* RET K, RET A */
            break;
        case 0x34:                               /* DIV K */
            if (!k) return -EINVAL;
            break;
        case 0x64: case 0x74:                    /* LSH K, RSH K */
            if (k >= 32) return -EINVAL;
            break;
        case 0x60: case 0x61: case 0x02: case 0x03:   /* LD, LDX, ST, STX M[k] */
            if (k >= BPF_MEMWORDS) return -EINVAL;
            break;
        case 0x05:                               /* JA */
            if (k >= n - i - 1) return -EINVAL;
            break;
        case 0x15: case 0x1d: case 0x25: case 0x2d: case 0x35: case 0x3d: case 0x45: case 0x4d:   /* JEQ JGT JGE JSET */
            if (i + 1u + p[i].jt >= n || i + 1u + p[i].jf >= n) return -EINVAL;
            break;
        default:
            return -EINVAL;
        }
    }
    return CLS(p[n - 1].code) == RET ? 0 : -EINVAL;
}

static uint32_t bpf_run(const struct seccomp_filter *flt, const struct seccomp_data *d)
{
    const struct sock_filter *p = flt->prog;
    uint32_t a = 0, x = 0, m[BPF_MEMWORDS];
    unsigned pc;
    memset(m, 0, sizeof(m));                     /* না লেখা ঘর পড়লে কার্নেলের স্ট্যাক নয়, 0 */
    for (pc = 0; pc < flt->len; pc++) {
        uint32_t k = p[pc].k, v = (p[pc].code & 0x08) ? x : k;
        switch (p[pc].code) {
        case 0x20: memcpy(&a, (const uint8_t *)d + k, 4); break;
        case 0x00: a = k; break;
        case 0x01: x = k; break;
        case 0x80: a = sizeof(*d); break;
        case 0x81: x = sizeof(*d); break;
        case 0x60: a = m[k]; break;
        case 0x61: x = m[k]; break;
        case 0x02: m[k] = a; break;
        case 0x03: m[k] = x; break;
        case 0x04: case 0x0c: a += v; break;
        case 0x14: case 0x1c: a -= v; break;
        case 0x24: case 0x2c: a *= v; break;
        case 0x34: case 0x3c: if (!v) return RET_KILL_THREAD; a /= v; break;   /* 0 দিয়ে ভাগ: Linux-এও 0 ফেরে */
        case 0x44: case 0x4c: a |= v; break;
        case 0x54: case 0x5c: a &= v; break;
        case 0x64: case 0x6c: a = v < 32 ? a << v : 0; break;
        case 0x74: case 0x7c: a = v < 32 ? a >> v : 0; break;
        case 0xa4: case 0xac: a ^= v; break;
        case 0x84: a = 0u - a; break;
        case 0x07: x = a; break;
        case 0x87: a = x; break;
        case 0x05: pc += k; break;
        case 0x15: case 0x1d: pc += a == v ? p[pc].jt : p[pc].jf; break;
        case 0x25: case 0x2d: pc += a > v ? p[pc].jt : p[pc].jf; break;
        case 0x35: case 0x3d: pc += a >= v ? p[pc].jt : p[pc].jf; break;
        case 0x45: case 0x4d: pc += (a & v) ? p[pc].jt : p[pc].jf; break;
        case 0x06: return k;
        case 0x16: return a;
        default: return RET_KILL_THREAD;
        }
    }
    return RET_KILL_THREAD;                      /* যাচাই করা প্রোগ্রাম এখানে আসে না */
}

/* ---------- syscall-এর আগে ---------- */

static void say(const struct process *p, const struct seccomp_data *d, const char *what)
{
    const char *n = d->nr >= 0 ? syscall_name((unsigned)d->nr) : NULL;
    kprintf("[seccomp] pid %d (%s): syscall %d (%s) %s\n", p->pid, p->name, d->nr, n ? n : "?", what);
}

int seccomp_check(struct process *p, struct interrupt_frame *f)
{
    const struct seccomp_filter *flt = p->seccomp;
    struct seccomp_data d;
    uint32_t r = RET_ALLOW;
    int log = 0;
    if (!flt) return 1;
    d.nr = (int32_t)f->rax;
    d.arch = ARCH_X86_64;
    d.ip = f->rip;
    d.args[0] = f->rdi; d.args[1] = f->rsi; d.args[2] = f->rdx;
    d.args[3] = f->r10; d.args[4] = f->r8;  d.args[5] = f->r9;
    if (f->rax >> 32) r = RET_KILL_PROCESS;      /* নম্বর ৩২ বিটের বেশি: filter তা দেখতে পায় না */
    for (; flt; flt = flt->prev) {
        uint32_t c = bpf_run(flt, &d);
        /* চিহ্নসহ তুলনা: KILL_PROCESS (সবচেয়ে কড়া) ঋণাত্মক */
        if ((int32_t)(c & RET_ACTION) < (int32_t)(r & RET_ACTION)) {
            r = c;
            log = flt->log;
        }
    }
    switch (r & RET_ACTION) {
    case RET_ALLOW:
        return 1;
    case RET_LOG:
        say(p, &d, "logged");
        return 1;
    case RET_ERRNO: {
        uint32_t e = r & RET_DATA;
        if (log) say(p, &d, "refused");
        f->rax = (uint64_t)-(int64_t)(e > 4095 ? 4095 : e);
        return 0;
    }
    case RET_TRACE:
    case RET_USER_NOTIF:
        f->rax = (uint64_t)(int64_t)-ENOSYS;
        return 0;
    case RET_TRAP:
        if (log) say(p, &d, "trapped");
        /* handler-এ rax = syscall-এর নম্বর; সে ucontext-এ উত্তর বসিয়ে ফিরতে পারে */
        if (proc_signal_sigsys(p, f->rip, d.nr, (int)(r & RET_DATA))) return 0;
        break;
    default:
        break;
    }
    say(p, &d, "is not allowed - killed");
    p->killed = SIGSYS;                          /* ইউজারে ফেরার মুখে শেষ (signal.c, die) */
    proc_wake_for_signal(p);
    f->rax = (uint64_t)(int64_t)-ENOSYS;
    return 0;
}

/* ---------- বসানো ---------- */

static void filter_put(struct seccomp_filter *flt)
{
    while (flt) {
        struct seccomp_filter *prev = flt->prev;
        uint64_t fl = spin_lock_irqsave(&set_lock);
        int last = --flt->refs == 0;
        spin_unlock_irqrestore(&set_lock, fl);
        if (!last) return;
        kfree(flt);
        flt = prev;
    }
}

void seccomp_fork(struct process *child, const struct process *parent)
{
    uint64_t fl = spin_lock_irqsave(&set_lock);
    child->seccomp = parent->seccomp;
    child->no_new_privs = parent->no_new_privs;
    if (child->seccomp) child->seccomp->refs++;
    spin_unlock_irqrestore(&set_lock, fl);
}

void seccomp_free(struct process *p)
{
    filter_put(p->seccomp);
    p->seccomp = NULL;
}

static int64_t set_filter(uint64_t flags, uint64_t uprog)
{
    struct process *p = proc_current();
    struct sock_fprog fp;
    struct seccomp_filter *flt;
    uint64_t fl;
    int r;
    if (flags & ~(uint64_t)(FLAG_TSYNC | FLAG_LOG | FLAG_SPEC_ALLOW)) return -EINVAL;
    if (copy_from_user(&fp, (const void *)(uintptr_t)uprog, sizeof(fp)) < 0) return -EFAULT;
    if (!fp.len || fp.len > BPF_MAXINSNS) return -EINVAL;
    flt = (struct seccomp_filter *)kmalloc(sizeof(*flt) + fp.len * sizeof(struct sock_filter));
    if (!flt) return -ENOMEM;
    flt->refs = 1;
    flt->log = (flags & FLAG_LOG) != 0;
    flt->len = fp.len;
    if (copy_from_user(flt->prog, (const void *)(uintptr_t)fp.filter, fp.len * sizeof(struct sock_filter)) < 0) r = -EFAULT;
    else r = bpf_validate(flt->prog, flt->len);
    if (r < 0) {
        kfree(flt);
        return r;
    }
    fl = spin_lock_irqsave(&set_lock);
    flt->prev = p->seccomp;                      /* ref এর কাছ থেকে এখানে চলে আসে */
    flt->total = flt->len + 4 + (flt->prev ? flt->prev->total : 0);
    if (flt->total > TOTAL_MAX) r = -ENOMEM;
    else {
        __asm__ volatile ("" ::: "memory");     /* আগে filter পুরো লেখা, তারপর সবাই দেখে (x86 লেখার ক্রম রাখে) */
        p->seccomp = flt;
    }
    spin_unlock_irqrestore(&set_lock, fl);
    if (r < 0) kfree(flt);
    return r;
}

static int64_t sys_seccomp(struct interrupt_frame *f, uint64_t op, uint64_t flags, uint64_t uargs,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a4; (void)a5; (void)a6;
    if (op == SECCOMP_SET_MODE_FILTER) return set_filter(flags, uargs);
    if (op == SECCOMP_GET_ACTION_AVAIL) {
        uint32_t act;
        if (flags) return -EINVAL;
        if (copy_from_user(&act, (const void *)(uintptr_t)uargs, sizeof(act)) < 0) return -EFAULT;
        switch (act) {
        case RET_KILL_PROCESS: case RET_KILL_THREAD: case RET_TRAP: case RET_ERRNO: case RET_LOG: case RET_ALLOW:
            return 0;
        }
        return -EOPNOTSUPP;
    }
    return -EINVAL;                              /* SET_MODE_STRICT নেই: filter দিয়েই হয় */
}

static int64_t sys_prctl(struct interrupt_frame *f, uint64_t op, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    char name[16];
    (void)f; (void)a6;
    switch (op) {
    case PR_SET_NO_NEW_PRIVS:                    /* rozOS-এ setuid নেই, তাই শুধু মনে রাখা */
        if (a2 != 1 || a3 || a4 || a5) return -EINVAL;
        p->no_new_privs = 1;
        return 0;
    case PR_GET_NO_NEW_PRIVS:
        if (a2 || a3 || a4 || a5) return -EINVAL;
        return p->no_new_privs;
    case PR_GET_SECCOMP:
        return p->seccomp ? SECCOMP_MODE_FILTER : 0;
    case PR_SET_SECCOMP:
        return a2 == SECCOMP_MODE_FILTER ? set_filter(0, a3) : -EINVAL;
    case PR_SET_NAME: {                          /* প্রসেসের নাম (Linux-এ থ্রেডের), Task Manager আর ps-এ দেখা যায় */
        int64_t n;
        size_t i;
        for (i = 0; i < sizeof(name) - 1; i++) {
            n = copy_from_user(&name[i], (const void *)(uintptr_t)(a2 + i), 1);
            if (n < 0) return -EFAULT;
            if (!name[i]) break;
            if ((unsigned char)name[i] <= ' ' || name[i] == 127) name[i] = '_';   /* proclist-এর ঘর ফাঁকা দিয়ে ভাগ */
        }
        name[i] = '\0';
        if (!i) return -EINVAL;
        memcpy(p->name, name, i + 1);
        return 0;
    }
    case PR_ROZ_THREAD_NICE:                     /* ধাপ ৪১খ: শুধু যে থ্রেড ডাকল তার অগ্রাধিকার (শব্দ, ভিডিও) */
        return sched_set_thread_nice((int)(int64_t)a2) < 0 ? -EINVAL : 0;
    case PR_GET_NAME:
        memset(name, 0, sizeof(name));
        strncpy(name, p->name, sizeof(name) - 1);
        return copy_to_user((void *)(uintptr_t)a2, name, sizeof(name)) < 0 ? -EFAULT : 0;
    }
    return -EINVAL;
}

void seccomp_register(void)
{
    syscall_register(SYS_prctl, sys_prctl, "prctl");
    syscall_register(SYS_seccomp, sys_seccomp, "seccomp");
}
