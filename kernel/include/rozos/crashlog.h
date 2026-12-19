#ifndef ROZOS_CRASHLOG_H
#define ROZOS_CRASHLOG_H

/* ধাপ ৩৭প: কার্নেল প্যানিকের ক্র্যাশ-লগ (kernel/lib/crashlog.c) */
void crashlog_boot(void);           /* klogd: আগের প্যানিক থাকলে /var/log/crash.log-এ, তারপর প্রস্তুত */
void crashlog_panic_save(void);     /* kpanic: কার্নেল লগের শেষ অংশ সরাসরি ডিস্কে */
int  crashlog_armed(void);

#endif
