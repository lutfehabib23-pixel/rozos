/* rozOS — futex (ধাপ ১৬খ-২): pthread-এর mutex/cond/join-এর ভিত্তি
 *
 * FUTEX_WAIT(addr, val): *addr এখনো val হলে ঘুম, যতক্ষণ না কেউ FUTEX_WAKE(addr) দেয়
 * (বা সময়সীমা, বা signal)। একই প্রসেসের থ্রেডরা একই ঠিকানা-স্থানে, তাই চাবি
 * (প্রসেস, ইউজার-ঠিকানা)। একটা CPU: IF = 0 রেখে মান পড়া আর তালিকায় ঢোকা, তাই WAKE
 * কখনো হারায় না।
 *
 * ধাপ ৪১খ: অপেক্ষার ঘর এখন ঘুমন্ত থ্রেডের নিজের কার্নেল-স্ট্যাকে, ঠিকানার hash-এ ভাগ করা তালিকায়। আগে সারা OS-এ
 * ২৫৬টার একটা টেবিল ছিল: ১৬ কোরের পিসিতে ব্রাউজারের কয়েকটা ট্যাবেই তা ভরত, তারপর FUTEX_WAIT ENOMEM দিত আর
 * pthread_cond_wait-এর লুপ CPU পুরো খেয়ে ঘুরত। প্রতি WAKE-ও পুরো টেবিল খুঁজত।
 *
 * op: WAIT 0, WAKE 1, WAIT_BITSET 9 (সময়সীমা পরম, CLOCK_MONOTONIC), WAKE_BITSET 10;
 * FUTEX_PRIVATE_FLAG (128) আর CLOCK_REALTIME (256) গ্রহণ করা হয় (আলাদা অর্থ নেই)।
 *
 * ধাপ ৩৪ঙ-৩: BKL ছাড়া, যেকোনো কোরে। টেবিল futex_lock-এ; মান পড়া ফল্ট-নিরাপদ (ap_copy_user) আর
 * lock ধরা অবস্থায় — তারপর তালিকায় ঢুকে থ্রেডের অবস্থা BLOCKED/SLEEPING (lock-এর ভেতরে), lock ছেড়ে
 * schedule()। WAKE একই lock নিয়ে আসে, তাই হয় আগেই মান বদলেছে (EAGAIN) নয় থ্রেডকে READY করে — হারায় না।
 * (মাঝের ফাঁকে READY হয়ে গেলেও sched.c-র on_cpu অন্য কোরকে তুলতে দেয় না।) */

#include <stdint.h>
#include <stddef.h>
#include <rozos/proc.h>
#include <rozos/sched.h>
#include <rozos/syscall.h>
#include <rozos/uaccess.h>
#include <rozos/timer.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <arch/x86_64/cpu.h>
#include <rozos/spinlock.h>
#include <rozos/vmm.h>

int ap_copy_user(void *udst, const void *src, size_t len);   /* ap_copy.S — ফল্ট হলে -1 */

#define FUTEX_BUCKETS   256
#define FUTEX_WAIT      0
#define FUTEX_WAKE      1
#define FUTEX_REQUEUE   3
#define FUTEX_CMP_REQUEUE 4
#define FUTEX_WAIT_BITSET 9
#define FUTEX_WAKE_BITSET 10
#define FUTEX_CMD_MASK  ~(128 | 256)
#define FUTEX_PRIVATE   128

/* ধাপ ৪১জ: চাবি — সাধারণত (প্রসেস, ইউজার-ঠিকানা)। FUTEX_PRIVATE_FLAG ছাড়া আর পাতাটা MAP_SHARED
 * (VMM_SHARED) হলে (NULL, ফ্রেমের physical ঠিকানা + offset): দুই প্রসেসের ভাগ করা mutex একে অন্যকে জাগায়
 * (আগে মিলত না)। COW পাতা নয় — লিখলে ফ্রেম বদলায়, তাই সেগুলো আগের মতো প্রসেস-ঠিকানায় */
static void futex_key(struct process *p, uint64_t uaddr, int op, struct process **kp, uint64_t *ka)
{
    uint64_t phys = 0;
    uint32_t vf = 0;
    *kp = p;
    *ka = uaddr;
    if ((op & FUTEX_PRIVATE) || !p->space) return;
    kmutex_lock(&p->mm_lock);
    if (vmm_query(p->space, uaddr & ~(VMM_PAGE_SIZE - 1), &phys, &vf) && (vf & VMM_SHARED)) {
        *kp = NULL;
        *ka = (phys & ~(VMM_PAGE_SIZE - 1)) + (uaddr & (VMM_PAGE_SIZE - 1));
    }
    kmutex_unlock(&p->mm_lock);
}

struct waiter {                  /* অপেক্ষমাণ থ্রেডের কার্নেল-স্ট্যাকে; তালিকায় থাকা অবস্থায় futex_wait ফেরে না */
    struct waiter *next, *prev;
    struct process *p;
    uint64_t uaddr;
    struct thread *t;
    int woken;                   /* ১ = জাগানো, আর তালিকা থেকে খোলা */
};

struct bucket { struct waiter *head, *tail; };
static struct bucket table[FUTEX_BUCKETS];      /* আগে এলে আগে জাগে (শেষে যোগ, শুরু থেকে খোঁজা) */
static spinlock_t futex_lock = SPINLOCK_INIT;   /* ধাপ ৩৪ঙ-৩ (ক্রম: futex_lock → sched_lock) */

static struct bucket *bucket_of(const struct process *p, uint64_t uaddr)
{
    uint64_t h = ((uaddr >> 2) ^ ((uint64_t)(uintptr_t)p >> 4)) * 0x9E3779B97F4A7C15ull;
    return &table[(h >> 40) % FUTEX_BUCKETS];
}

static void enqueue(struct waiter *w)
{
    struct bucket *b = bucket_of(w->p, w->uaddr);
    w->next = NULL;
    w->prev = b->tail;
    if (b->tail) b->tail->next = w; else b->head = w;
    b->tail = w;
}

static void dequeue(struct waiter *w)
{
    struct bucket *b = bucket_of(w->p, w->uaddr);
    if (w->prev) w->prev->next = w->next; else b->head = w->next;
    if (w->next) w->next->prev = w->prev; else b->tail = w->prev;
}

/* futex_lock ধরে। woken বসার পরে w আর ছোঁয়া নয় — lock ছাড়লেই তার থ্রেড ফিরে যেতে পারে */
static void wake_one(struct waiter *w)
{
    struct thread *t = w->t;
    dequeue(w);
    w->woken = 1;
    sched_wake(t);
}

int futex_wake_addr(struct process *p, uint64_t uaddr, int n)
{
    uint64_t fl = spin_lock_irqsave(&futex_lock);
    struct waiter *w, *next;
    int done = 0;
    for (w = bucket_of(p, uaddr)->head; w && done < n; w = next) {
        next = w->next;
        if (w->p == p && w->uaddr == uaddr) {
            wake_one(w);
            done++;
        }
    }
    spin_unlock_irqrestore(&futex_lock, fl);
    return done;
}

/* requeue: n জন জাগাও, বাকিদের (সর্বোচ্চ n2) uaddr2-তে সরাও */
static int futex_requeue(struct process *p, uint64_t uaddr, int n, struct process *p2, uint64_t uaddr2, int n2)
{
    uint64_t fl = spin_lock_irqsave(&futex_lock);
    struct waiter *w, *next, *last = bucket_of(p, uaddr)->tail;   /* একই ঘরে সরানো জন আবার না আসে */
    int done = 0, moved = 0, end = 0;
    for (w = bucket_of(p, uaddr)->head; w && !end; w = next) {
        next = w->next;
        end = w == last;
        if (w->p != p || w->uaddr != uaddr) continue;
        if (done < n) {
            wake_one(w);
            done++;
        } else if (moved < n2) {
            dequeue(w);
            w->p = p2;                           /* ধাপ ৪১জ: ভাগ করা হলে চাবির প্রসেস NULL */
            w->uaddr = uaddr2;
            enqueue(w);
            moved++;
        }
    }
    spin_unlock_irqrestore(&futex_lock, fl);
    return done + moved;
}

struct k_timespec { int64_t tv_sec, tv_nsec; };

static int64_t futex_wait(struct process *p, uint64_t uaddr, uint32_t val, uint64_t uts, int absolute,
                          struct process *kp, uint64_t kaddr)
{
    struct waiter self, *w = &self;
    uint64_t fl, deadline = 0;
    uint32_t cur;
    int64_t r = 0;
    (void)p;                                     /* ধাপ ৪১জ: চাবি এখন kp/kaddr */

    if (uts) {
        struct k_timespec ts;
        uint64_t ms;
        if (copy_from_user(&ts, (const void *)(uintptr_t)uts, sizeof(ts)) < 0) return -EFAULT;
        if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000) return -EINVAL;
        ms = (uint64_t)ts.tv_sec * 1000 + (uint64_t)(ts.tv_nsec + 999999) / 1000000;
        deadline = absolute ? ms : timer_uptime_ms() + ms;     /* CLOCK_MONOTONIC = uptime */
    }
    if (!user_range_ok(uaddr, 4, 0)) return -EFAULT;
    fl = spin_lock_irqsave(&futex_lock);
    if (ap_copy_user(&cur, (const void *)(uintptr_t)uaddr, 4) < 0) {   /* ধাপ ৩৪ঙ-৩: অন্য থ্রেড munmap করলে */
        spin_unlock_irqrestore(&futex_lock, fl);
        return -EFAULT;
    }
    if (cur != val) {
        spin_unlock_irqrestore(&futex_lock, fl);
        return -EAGAIN;
    }
    w->p = kp;                                   /* ধাপ ৪১জ: চাবি (futex_key) */
    w->uaddr = kaddr;
    w->t = sched_current();
    w->woken = 0;
    enqueue(w);
    for (;;) {
        struct thread *me = sched_current();
        if (w->woken) break;
        if (sched_should_abort()) { r = -EINTR; break; }
        if (uts) {
            uint64_t now = timer_uptime_ms(), hz = timer_frequency(), ms;
            if (now >= deadline) { r = -ETIMEDOUT; break; }
            ms = deadline - now;                 /* wake এলে আগেই ফেরে */
            me->wake_tick = timer_ticks() + (hz ? (ms * hz + 999) / 1000 : ms);
            me->state = THREAD_SLEEPING;
        } else {
            me->state = THREAD_BLOCKED;
        }
        /* ধাপ ৩৪ঙ-৩: অবস্থা lock-এর ভেতরে বদলানো, তারপর ছেড়ে ঘুম (schedule-এর জন্য IF = 0) */
        spin_unlock_irqrestore(&futex_lock, fl);
        cpu_cli();
        schedule();
        cpu_sti();                               /* syscall-এর মতো IF = 1-এ ফেরা (fl আবার সেটাই রাখবে) */
        fl = spin_lock_irqsave(&futex_lock);
    }
    if (w->woken) r = 0;
    else dequeue(w);
    spin_unlock_irqrestore(&futex_lock, fl);
    return r;
}

static int64_t sys_futex(struct interrupt_frame *f, uint64_t uaddr, uint64_t op, uint64_t val,
                         uint64_t uts, uint64_t uaddr2, uint64_t val3)
{
    struct process *p = proc_current(), *kp, *kp2;
    uint64_t ka, ka2;
    int cmd = (int)op & FUTEX_CMD_MASK;
    (void)f; (void)val3;
    if (!p || (uaddr & 3)) return -EINVAL;
    futex_key(p, uaddr, (int)op, &kp, &ka);      /* ধাপ ৪১জ */
    switch (cmd) {
    case FUTEX_WAIT:
        return futex_wait(p, uaddr, (uint32_t)val, uts, 0, kp, ka);
    case FUTEX_WAIT_BITSET:
        return futex_wait(p, uaddr, (uint32_t)val, uts, 1, kp, ka);
    case FUTEX_WAKE:
    case FUTEX_WAKE_BITSET:
        return futex_wake_addr(kp, ka, (int)val);
    case FUTEX_REQUEUE:
        futex_key(p, uaddr2, (int)op, &kp2, &ka2);
        return futex_requeue(kp, ka, (int)val, kp2, ka2, (int)uts);
    case FUTEX_CMP_REQUEUE: {
        uint32_t cur;
        if (copy_from_user(&cur, (const void *)(uintptr_t)uaddr, 4) < 0) return -EFAULT;
        if (cur != (uint32_t)val3) return -EAGAIN;
        futex_key(p, uaddr2, (int)op, &kp2, &ka2);
        return futex_requeue(kp, ka, (int)val, kp2, ka2, (int)uts);
    }
    }
    return -ENOSYS;
}

void futex_init(void)
{
    syscall_register(202, sys_futex, "futex");
}
