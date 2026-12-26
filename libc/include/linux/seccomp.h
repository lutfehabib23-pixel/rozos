/* rozlibc — linux/seccomp.h (ধাপ ৪০থ; মান Linux-এর): help seccomp */
#ifndef _LINUX_SECCOMP_H
#define _LINUX_SECCOMP_H

#include <stdint.h>

#define SECCOMP_MODE_DISABLED 0
#define SECCOMP_MODE_FILTER   2

#define SECCOMP_SET_MODE_FILTER   1
#define SECCOMP_GET_ACTION_AVAIL  2
#define SECCOMP_FILTER_FLAG_TSYNC      1    /* rozOS-এ সবসময়ই সব থ্রেডে */
#define SECCOMP_FILTER_FLAG_LOG        2    /* আটকানো syscall kernel log-এ */
#define SECCOMP_FILTER_FLAG_SPEC_ALLOW 4

/* filter যা ফেরায়; কয়েকটা filter থাকলে তালিকার ওপরেরটা জেতে */
#define SECCOMP_RET_KILL_PROCESS 0x80000000U
#define SECCOMP_RET_KILL_THREAD  0x00000000U   /* rozOS-এ পুরো প্রসেসই শেষ */
#define SECCOMP_RET_KILL         SECCOMP_RET_KILL_THREAD
#define SECCOMP_RET_TRAP         0x00030000U   /* SIGSYS */
#define SECCOMP_RET_ERRNO        0x00050000U   /* | errno */
#define SECCOMP_RET_USER_NOTIF   0x7fc00000U   /* নেই: ENOSYS */
#define SECCOMP_RET_TRACE        0x7ff00000U   /* নেই: ENOSYS */
#define SECCOMP_RET_LOG          0x7ffc0000U
#define SECCOMP_RET_ALLOW        0x7fff0000U
#define SECCOMP_RET_ACTION_FULL  0xffff0000U
#define SECCOMP_RET_ACTION       0x7fff0000U
#define SECCOMP_RET_DATA         0x0000ffffU

struct seccomp_data {                /* filter এটাই পড়ে (BPF_LD | BPF_W | BPF_ABS, k = offsetof) */
    int      nr;
    uint32_t arch;                   /* AUDIT_ARCH_X86_64 */
    uint64_t instruction_pointer;
    uint64_t args[6];
};

#ifdef __cplusplus
extern "C" {
#endif
int seccomp(unsigned int op, unsigned int flags, void *args);   /* glibc-তে নেই (সেখানে syscall(317, ...)) */
#ifdef __cplusplus
}
#endif

#endif
