/* rozOS — ধাপ ৩৮ত: PTRACE_GETREGS/SETREGS-এর রেজিস্টার (Linux x86-64-এর বিন্যাস হুবহু) */
#ifndef _SYS_USER_H
#define _SYS_USER_H

#ifdef __cplusplus
extern "C" {
#endif

struct user_regs_struct {
    unsigned long long r15, r14, r13, r12, rbp, rbx, r11, r10, r9, r8;
    unsigned long long rax, rcx, rdx, rsi, rdi, orig_rax;
    unsigned long long rip, cs, eflags, rsp, ss, fs_base, gs_base, ds, es, fs, gs;
};

#ifdef __cplusplus
}
#endif
#endif
