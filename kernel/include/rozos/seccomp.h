/* rozOS — ধাপ ৪০থ: seccomp (kernel/proc/seccomp.c) — প্রসেস নিজের syscall-এর তালিকা চিরতরে ছোট করে */
#ifndef ROZOS_SECCOMP_H
#define ROZOS_SECCOMP_H

#include <stdint.h>

struct process;
struct interrupt_frame;
struct seccomp_filter;

/* syscall-এর ঠিক আগে (syscall.c): 1 = চলতে পারে; 0 = আটকানো হয়েছে (f->rax বসানো, বা প্রসেস/থ্রেড শেষের পথে) */
int  seccomp_check(struct process *p, struct interrupt_frame *f);

/* fork: সন্তানও একই তালিকা পায়; proc_free: ছাড়া */
void seccomp_fork(struct process *child, const struct process *parent);
void seccomp_free(struct process *p);

void seccomp_register(void);                     /* prctl (157), seccomp (317) */

#endif
