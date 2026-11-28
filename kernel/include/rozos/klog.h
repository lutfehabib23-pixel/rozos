/* rozOS — কার্নেলের লগ (ধাপ ২৭ক-২; lib/klog.c) */
#ifndef ROZOS_KLOG_H
#define ROZOS_KLOG_H

#include <stdint.h>
#include <stddef.h>

struct thread;

void     klog_write(const char *s, size_t n);   /* লগের বাফারে (পর্দায় নয়) */
void     kout_write(const char *s, size_t n);   /* kprintf-এর পথ: capture / লগ + tty */
void     klog_mute(struct thread *t);            /* এই থ্রেডের লেখা লগে নয় (kmon); NULL = কেউ নয় */
uint64_t klog_total(void);
size_t   klog_read(uint64_t from, char *out, size_t len, uint64_t *next);
void     klog_dev_init(void);                    /* /dev/kmsg */
void     klog_start(void);                       /* klogd: /var/log/kernel.log (root mount-এর পরে) */
void     klog_flush(void);                       /* এখনই ফাইলে (restart/poweroff-এর আগে) */

/* একটা থ্রেডের kprintf বাফারে নেওয়া (rozos_kcmd) */
void     kprintf_capture_begin(char *buf, size_t size);
size_t   kprintf_capture_end(void);

#endif
