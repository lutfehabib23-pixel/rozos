/* rozOS — syscall (ধাপ ৬)
 *
 * দুটো পথ, একই নম্বর ও একই ABI (Linux x86-64):
 *   syscall নির্দেশ  — দ্রুত পথ (STAR/LSTAR/FMASK MSR), ফেরা sysretq দিয়ে
 *   int 0x80         — ব্যাকআপ পথ (DPL 3 gate), ফেরা iretq দিয়ে
 * নম্বর rax-এ, আর্গুমেন্ট rdi, rsi, rdx, r10, r8, r9; ফলাফল rax-এ (ত্রুটি -ERRNO)। */
#ifndef ROZOS_SYSCALL_H
#define ROZOS_SYSCALL_H

#include <stdint.h>

#define SYSCALL_VECTOR 0x80

/* Linux x86-64 নম্বর */
#define SYS_read            0
#define SYS_write           1
#define SYS_open            2
#define SYS_close           3
#define SYS_stat            4
#define SYS_statx           332     /* ধাপ ৩৮ছ: Linux-এর statx — তৈরির সময় (stx_btime) আর শেষ পড়া */
#define SYS_fstat           5
#define SYS_lseek           8
#define SYS_mmap            9
#define SYS_mprotect        10
#define SYS_munmap          11
#define SYS_brk             12
#define SYS_ioctl           16
#define SYS_writev          20
#define SYS_sched_yield     24
#define SYS_dup             32
#define SYS_dup2            33
#define SYS_pipe            22      /* ধাপ ১৩ */
#define SYS_pipe2           293     /* ধাপ ১৩ */
#define SYS_poll            7       /* ধাপ ১৩ */
/* ধাপ ৯: নেটওয়ার্ক */
#define SYS_socket          41
#define SYS_connect         42
#define SYS_accept          43
#define SYS_sendto          44
#define SYS_recvfrom        45
#define SYS_sendmsg         46      /* ধাপ ৪০ছ */
#define SYS_recvmsg         47      /* ধাপ ৪০ছ */
#define SYS_shutdown        48
#define SYS_bind            49
#define SYS_listen          50
#define SYS_getsockname     51
#define SYS_getpeername     52
#define SYS_socketpair      53      /* ধাপ ৪০ছ */
#define SYS_setsockopt      54
#define SYS_getsockopt      55
#define SYS_accept4         288
#define SYS_seccomp         317     /* ধাপ ৪০থ */
#define SYS_getrandom       318     /* ধাপ ১০ */
#define SYS_reboot          169     /* ধাপ ১১খ */
#define SYS_nanosleep       35
#define SYS_getpid          39
#define SYS_fork            57
#define SYS_execve          59
#define SYS_exit            60
#define SYS_wait4           61
#define SYS_kill            62
#define SYS_uname           63
#define SYS_truncate        76
#define SYS_getcwd          79
#define SYS_chdir           80
#define SYS_mkdir           83
#define SYS_rmdir           84
#define SYS_unlink          87
#define SYS_rename          82   /* ধাপ ১৫ক */
#define SYS_chmod           90   /* ধাপ ৪০ঝ */
#define SYS_fchmod          91   /* ধাপ ৪০ঝ */
#define SYS_access          21      /* ধাপ ৪২ঢ */
#define SYS_faccessat2      439
#define SYS_chown           92      /* ধাপ ৪২ড: ইউজারের পরিচয় আর ফাইলের মালিক */
#define SYS_fchown          93
#define SYS_lchown          94
#define SYS_umask           95
#define SYS_getuid          102
#define SYS_getgid          104
#define SYS_setuid          105
#define SYS_setgid          106
#define SYS_geteuid         107
#define SYS_getegid         108
#define SYS_setreuid        113
#define SYS_setregid        114
#define SYS_getgroups       115
#define SYS_setgroups       116
#define SYS_setresuid       117
#define SYS_getresuid       118
#define SYS_setresgid       119
#define SYS_getresgid       120
#define SYS_getppid         110
#define SYS_rt_sigaction    13      /* ধাপ ১৪: শুধু SIG_IGN / SIG_DFL মানে রাখে */
#define SYS_setpgid         109     /* ধাপ ১৪ */
#define SYS_getpgrp         111
#define SYS_setsid          112
#define SYS_getpgid         121
#define SYS_getsid          124
#define SYS_prctl           157     /* ধাপ ৪০থ */
#define SYS_arch_prctl      158
#define SYS_getdents64      217
#define SYS_clock_gettime   228
#define SYS_exit_group      231

/* rozOS-এর নিজস্ব (Linux-এর সংখ্যার অনেক ওপরে, যাতে কখনো না মেলে) — ধাপ ৭ */
#define SYS_rozos_kmon      500     /* কার্নেল মনিটর চালানো, "exit" পর্যন্ত অপেক্ষা */
#define SYS_rozos_netinfo   501     /* ধাপ ৯: interface-এর তথ্য (struct rozos_netinfo) */
#define SYS_rozos_shm_open  503     /* ধাপ ১৩: (name, flags, mode) → fd */
#define SYS_rozos_shm_unlink 504    /* ধাপ ১৩ */
#define SYS_rozos_openpty   505     /* ধাপ ১৪: (int fds[2]) master, slave */
#define SYS_init_module     175     /* ধাপ ১৫ক: (image, len, name) — Linux-এর মতো নম্বর */
#define SYS_delete_module   176     /* ধাপ ১৫ক: (name, flags) */
#define SYS_rozos_modlist   506     /* ধাপ ১৫ক: (buf, len, what) what 0 = মডিউল, 1 = কার্নেল প্রতীক */
#define SYS_mount           165     /* ধাপ ১৫ক: (source, target, fstype, flags, data) */
#define SYS_umount2         166     /* ধাপ ১৫ক: (target, flags) */
#define SYS_rozos_usblist   508     /* ধাপ ১৫খ: (buf, len) lsusb */
#define SYS_rozos_mounts    507     /* ধাপ ১৫ক: (buf, len) "source path fstype\n" সারি */
#define SYS_rozos_diskwrite 510     /* ধাপ ২৪গ: (dev, on) ডিস্কে লেখা চালু/বন্ধ, mount আবার */
#define SYS_rozos_kcmd      511     /* ধাপ ২৭ক-২: (cmd, buf, len) kmon-এর পড়ার-কমান্ডের লেখা */
#define SYS_rozos_diskctl   513     /* ধাপ ৩০ক: (op, dev, buf, len) ডিস্কের তালিকা, partition আবার পড়া, ext2 বানানো */
#define SYS_rozos_procexe   514     /* ধাপ ৪২ধ: (pid, buf, len) কোন ফাইল চলছে; ফেরত তার মা-র pid (শুধু root) */
#define SYS_rozos_proclist  509     /* ধাপ ১৯চ: (buf, len) "pid ppid state cpu_ms threads mem_kib name\n" */
#define SYS_sysinfo         99      /* ধাপ ১৯চ: Linux struct sysinfo */
#define SYS_statfs          137     /* ধাপ ১৯চ: (path, Linux struct statfs) */
#define SYS_getpriority     140     /* ধাপ ৩৭প: (which, who) → 20 − nice (Linux-এর মতো) */
#define SYS_setpriority     141     /* ধাপ ৩৭প: (which, who, nice) */
#define SYS_ftruncate       77      /* ধাপ ১৩ */
#define SYS_rozos_netconfig 502     /* ধাপ ৯: হাতে IP বসানো / আবার DHCP */
/* ধাপ ১৬ক: libc সামঞ্জস্য */
#define SYS_pread64         17
#define SYS_pwrite64        18
#define SYS_readv           19
#define SYS_select          23
#define SYS_fcntl           72
/* ধাপ ৪০জ */
#define SYS_msync           26
#define SYS_epoll_create    213
#define SYS_epoll_wait      232
#define SYS_epoll_ctl       233
#define SYS_epoll_pwait     281
#define SYS_eventfd         284
#define SYS_eventfd2        290
#define SYS_epoll_create1   291
#define SYS_memfd_create    319
#define SYS_fsync           74
#define SYS_fdatasync       75
#define SYS_sync            162     /* ধাপ ২৫খ: Linux-এর নম্বর */

#define SYSCALL_MAX         1024    /* ধাপ ২০গ: 512 থেকে (rozos_sysstat = 512) */

struct interrupt_frame;

typedef int64_t (*syscall_fn_t)(struct interrupt_frame *f, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);

void syscall_init(void);                 /* MSR + int 0x80 */
void syscall_init_cpu(void);             /* ধাপ ২০ক: শুধু এই কোরের syscall MSR */
void syscall_dispatch(struct interrupt_frame *frame);
uint64_t syscall_count(void);
uint64_t syscall_ap_count(void);                 /* ধাপ ২০চ: অন্য কোরেই সারা syscall */

/* sys_*.c নিজেদের নিবন্ধন করে */
void syscall_register(unsigned nr, syscall_fn_t fn, const char *name);
/* ধাপ ৩৪ঙ-৩: এই syscall Big Kernel Lock ছাড়া চলে (নিজের lock আছে, বা যা ছোঁয় তা নিরাপদ)।
 * read/write: শুধু pipe-এ BKL ছাড়া, বাকি fd-তে vfs নিজেই BKL নেয়। বুট অপশন `bklall` = সব BKL-এ। */
void syscall_set_nobkl(unsigned nr);
uint64_t syscall_nobkl_count(void);
void sys_fs_register(void);
void sys_proc_register(void);
void sys_mm_register(void);
void sys_net_register(void);

#endif
