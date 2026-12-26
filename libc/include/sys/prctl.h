/* rozlibc — sys/prctl.h (ধাপ ৪০থ; মান Linux-এর) */
#ifndef _SYS_PRCTL_H
#define _SYS_PRCTL_H
#ifdef __cplusplus
extern "C" {
#endif

#define PR_SET_NAME         15       /* প্রসেসের নাম, সর্বোচ্চ ১৫ অক্ষর (Linux-এ থ্রেডের) */
#define PR_GET_NAME         16
#define PR_GET_SECCOMP      21       /* 0 = filter নেই, 2 = আছে */
#define PR_SET_SECCOMP      22       /* prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &fprog): <linux/seccomp.h> */
#define PR_SET_NO_NEW_PRIVS 38
#define PR_GET_NO_NEW_PRIVS 39

int prctl(int op, ...);

#ifdef __cplusplus
}
#endif
#endif
