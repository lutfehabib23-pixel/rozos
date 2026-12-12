/* rozOS — ধাপ ৩৪ঙ-১: spinlock আটকে-থাকা পাহারার রিপোর্ট (rozos/spinlock.h দেখুন)
 *
 * klog/kprintf নয় — যে lock আটকে আছে সেটা klog-এর নিজেরটাও হতে পারে। তাই সরাসরি serial-এ
 * (serial_write কোনো lock নেয় না), আর একটা গোনা যা kmon "smp" দেখায়। */
#include <stdint.h>
#include <stddef.h>
#include <rozos/spinlock.h>
#include <rozos/serial.h>
#include <rozos/printf.h>
#include <rozos/sched.h>

volatile uint32_t spin_stuck_count;

void spin_stuck_report(spinlock_t *l, uint32_t me)
{
    char msg[160];
    int n;
    struct thread *t = sched_current();
    atomic_inc32(&spin_stuck_count);
    if (!l)                                     /* ধাপ ৩৪ঙ-২: Big Kernel Lock (me = মালিকের tid) */
        n = ksnprintf(msg, sizeof(msg), "\r\n[SMP] big kernel lock: cpu %u thread '%s' waited very long (owner tid %u)\r\n",
                      sched_this_cpu(), t ? t->name : "-", me);
    else
    n = ksnprintf(msg, sizeof(msg),
                  "\r\n[SMP] spinlock %p stuck: cpu %u thread '%s' ticket %u, owner %u next %u\r\n",
                  (void *)l, sched_this_cpu(), t ? t->name : "-", me,
                  atomic_load32(&l->owner), atomic_load32(&l->next));
    if (n > 0) serial_write(msg, (size_t)n < sizeof(msg) ? (size_t)n : sizeof(msg) - 1);
}
