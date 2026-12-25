/* rozlibc — posix_spawn (ধাপ ৪০গ): নতুন প্রোগ্রাম চালানো, fork + exec একসাথে
 *
 *   pid_t pid; char *argv[] = { "ls", "-l", NULL };
 *   posix_spawn_file_actions_t fa;
 *   posix_spawn_file_actions_init(&fa);
 *   posix_spawn_file_actions_addopen(&fa, 1, "/tmp/out.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
 *   int e = posix_spawnp(&pid, "ls", &fa, NULL, argv, environ);   // 0 = চলছে, নইলে errno (ENOENT …)
 *   posix_spawn_file_actions_destroy(&fa);
 *   waitpid(pid, &st, 0);
 *
 * exec ব্যর্থ হলে (ফাইল নেই, চালানো যায় না) ত্রুটি সরাসরি ফেরত আসে — সন্তান তখন নিজেই শেষ (কার্নেলের
 * FD_CLOEXEC দিয়ে, ধাপ ৪০গ)। attr-এর flag: POSIX_SPAWN_SETPGROUP, SETSIGMASK, SETSIGDEF, SETSID, RESETIDS
 * (rozOS-এ একজনই ব্যবহারকারী — কিছু করে না), SETSCHEDPARAM/SETSCHEDULER (মান রাখে, কার্নেলে এখনো নয়)।
 * file actions: open, close, dup2, chdir, fchdir (`_np`), ক্রম অনুযায়ী সন্তানে। */
#ifndef _SPAWN_H
#define _SPAWN_H
#ifdef __cplusplus
extern "C" {
#endif

#include <sys/types.h>
#include <signal.h>
#include <sched.h>

#define POSIX_SPAWN_RESETIDS        0x01
#define POSIX_SPAWN_SETPGROUP       0x02
#define POSIX_SPAWN_SETSIGDEF       0x04
#define POSIX_SPAWN_SETSIGMASK      0x08
#define POSIX_SPAWN_SETSCHEDPARAM   0x10
#define POSIX_SPAWN_SETSCHEDULER    0x20
#define POSIX_SPAWN_USEVFORK        0x40     /* GNU — rozOS-এ fork-ই (copy-on-write) */
#define POSIX_SPAWN_SETSID          0x80     /* GNU */

typedef struct {
    short __flags;
    pid_t __pgrp;
    sigset_t __sigdefault;
    sigset_t __sigmask;
    int __policy;
    struct sched_param __param;
    int __pad[8];
} posix_spawnattr_t;

struct __spawn_action;
typedef struct {
    int __allocated;
    int __used;
    struct __spawn_action *__actions;
    int __pad[8];
} posix_spawn_file_actions_t;

int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *file_actions,
                const posix_spawnattr_t *attrp, char *const argv[], char *const envp[]);
int posix_spawnp(pid_t *pid, const char *file, const posix_spawn_file_actions_t *file_actions,
                 const posix_spawnattr_t *attrp, char *const argv[], char *const envp[]);

int posix_spawnattr_init(posix_spawnattr_t *attr);
int posix_spawnattr_destroy(posix_spawnattr_t *attr);
int posix_spawnattr_getflags(const posix_spawnattr_t *attr, short *flags);
int posix_spawnattr_setflags(posix_spawnattr_t *attr, short flags);
int posix_spawnattr_getpgroup(const posix_spawnattr_t *attr, pid_t *pgroup);
int posix_spawnattr_setpgroup(posix_spawnattr_t *attr, pid_t pgroup);
int posix_spawnattr_getsigdefault(const posix_spawnattr_t *attr, sigset_t *sigdefault);
int posix_spawnattr_setsigdefault(posix_spawnattr_t *attr, const sigset_t *sigdefault);
int posix_spawnattr_getsigmask(const posix_spawnattr_t *attr, sigset_t *sigmask);
int posix_spawnattr_setsigmask(posix_spawnattr_t *attr, const sigset_t *sigmask);
int posix_spawnattr_getschedpolicy(const posix_spawnattr_t *attr, int *policy);
int posix_spawnattr_setschedpolicy(posix_spawnattr_t *attr, int policy);
int posix_spawnattr_getschedparam(const posix_spawnattr_t *attr, struct sched_param *param);
int posix_spawnattr_setschedparam(posix_spawnattr_t *attr, const struct sched_param *param);

int posix_spawn_file_actions_init(posix_spawn_file_actions_t *fa);
int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t *fa);
int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t *fa, int fd, const char *path, int oflag,
                                     mode_t mode);
int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t *fa, int fd);
int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *fa, int fd, int newfd);
int posix_spawn_file_actions_addchdir_np(posix_spawn_file_actions_t *fa, const char *path);
int posix_spawn_file_actions_addfchdir_np(posix_spawn_file_actions_t *fa, int fd);
#define posix_spawn_file_actions_addchdir  posix_spawn_file_actions_addchdir_np   /* POSIX 2024 */
#define posix_spawn_file_actions_addfchdir posix_spawn_file_actions_addfchdir_np

#ifdef __cplusplus
}
#endif
#endif
