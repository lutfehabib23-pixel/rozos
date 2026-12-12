/* rozOS — ধাপ ৩৪ঙ-১: ইন্টারাপ্ট থেকে "পরে করো" (rozos/irqwork.h দেখুন) */
#include <stdint.h>
#include <stddef.h>
#include <rozos/irqwork.h>
#include <rozos/sched.h>
#include <rozos/spinlock.h>

#define IRQWORK_MAX 64                           /* ২-এর ঘাত */

struct irqwork_item {
    irqwork_fn_t fn;
    uint64_t arg;
};

static struct irqwork_item q[IRQWORK_MAX];
static uint32_t q_head, q_tail;
static spinlock_t q_lock = SPINLOCK_INIT;
static volatile uint64_t q_gen;                  /* sched_wq: নতুন কাজ এলে বাড়ে */
static uint64_t n_queued, n_done, n_dropped;

int irqwork_queue(irqwork_fn_t fn, uint64_t arg)
{
    uint64_t f = spin_lock_irqsave(&q_lock);
    uint32_t next = (q_head + 1) & (IRQWORK_MAX - 1);
    if (next == q_tail) {
        n_dropped++;
        spin_unlock_irqrestore(&q_lock, f);
        return -1;
    }
    q[q_head].fn = fn;
    q[q_head].arg = arg;
    q_head = next;
    n_queued++;
    spin_unlock_irqrestore(&q_lock, f);
    sched_wq_wake(&q_gen);
    return 0;
}

static int irqwork_pop(struct irqwork_item *out)
{
    uint64_t f = spin_lock_irqsave(&q_lock);
    int got = 0;
    if (q_tail != q_head) {
        *out = q[q_tail];
        q_tail = (q_tail + 1) & (IRQWORK_MAX - 1);
        got = 1;
    }
    spin_unlock_irqrestore(&q_lock, f);
    return got;
}

static int kworker(void *arg)
{
    (void)arg;
    for (;;) {
        uint64_t seen = q_gen;
        struct irqwork_item w;
        while (irqwork_pop(&w)) {
            w.fn(w.arg);                         /* সাধারণ কার্নেলের প্রসঙ্গ — অন্য কার্নেল কোডের নিয়মেই */
            n_done++;
        }
        sched_wq_wait(&q_gen, seen, 1000);
    }
    return 0;
}

void irqwork_init(void)
{
    sched_create_kthread("kworker", kworker, NULL);
}

void irqwork_stats(uint64_t *queued, uint64_t *done, uint64_t *dropped)
{
    *queued = n_queued;
    *done = n_done;
    *dropped = n_dropped;
}
