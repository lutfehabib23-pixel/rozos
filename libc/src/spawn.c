/* rozlibc — posix_spawn (ধাপ ৪০গ) — ব্যবহার <spawn.h>-এ
 *
 * fork (rozOS-এ copy-on-write) + সন্তানে attr আর file actions + exec। exec-এর ফল জানতে O_CLOEXEC-এর
 * একটা pipe: exec সফল হলে কার্নেল লেখার মুখ বন্ধ করে দেয় → মা পড়ে ০ বাইট; ব্যর্থ হলে সন্তান errno লিখে
 * _exit(127) → মা সেটা পড়ে সন্তানকে waitpid করে ত্রুটি ফেরত দেয় (pid দেয় না)।
 * fork-এর সময় মায়ের সব signal আটকানো থাকে, আর সন্তানে মায়ের handler-গুলো ডিফল্টে ফেরে — exec-এর আগে
 * সন্তানে মায়ের handler চলে না (glibc-র মতো)। */
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>

enum { SA_OPEN = 1, SA_CLOSE, SA_DUP2, SA_CHDIR, SA_FCHDIR };

struct __spawn_action {
    int cmd, fd, newfd, oflag;
    mode_t mode;
    char *path;
};

/* ---------- attr ---------- */

int posix_spawnattr_init(posix_spawnattr_t *a) { memset(a, 0, sizeof(*a)); return 0; }
int posix_spawnattr_destroy(posix_spawnattr_t *a) { (void)a; return 0; }
int posix_spawnattr_getflags(const posix_spawnattr_t *a, short *f) { *f = a->__flags; return 0; }
int posix_spawnattr_setflags(posix_spawnattr_t *a, short f)
{
    if (f & ~(POSIX_SPAWN_RESETIDS | POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK |
              POSIX_SPAWN_SETSCHEDPARAM | POSIX_SPAWN_SETSCHEDULER | POSIX_SPAWN_USEVFORK | POSIX_SPAWN_SETSID))
        return EINVAL;
    a->__flags = f;
    return 0;
}
int posix_spawnattr_getpgroup(const posix_spawnattr_t *a, pid_t *g) { *g = a->__pgrp; return 0; }
int posix_spawnattr_setpgroup(posix_spawnattr_t *a, pid_t g) { a->__pgrp = g; return 0; }
int posix_spawnattr_getsigdefault(const posix_spawnattr_t *a, sigset_t *s) { *s = a->__sigdefault; return 0; }
int posix_spawnattr_setsigdefault(posix_spawnattr_t *a, const sigset_t *s) { a->__sigdefault = *s; return 0; }
int posix_spawnattr_getsigmask(const posix_spawnattr_t *a, sigset_t *s) { *s = a->__sigmask; return 0; }
int posix_spawnattr_setsigmask(posix_spawnattr_t *a, const sigset_t *s) { a->__sigmask = *s; return 0; }
int posix_spawnattr_getschedpolicy(const posix_spawnattr_t *a, int *p) { *p = a->__policy; return 0; }
int posix_spawnattr_setschedpolicy(posix_spawnattr_t *a, int p) { a->__policy = p; return 0; }
int posix_spawnattr_getschedparam(const posix_spawnattr_t *a, struct sched_param *p) { *p = a->__param; return 0; }
int posix_spawnattr_setschedparam(posix_spawnattr_t *a, const struct sched_param *p) { a->__param = *p; return 0; }

/* ---------- file actions ---------- */

int posix_spawn_file_actions_init(posix_spawn_file_actions_t *fa) { memset(fa, 0, sizeof(*fa)); return 0; }

int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t *fa)
{
    int i;
    for (i = 0; i < fa->__used; i++) free(fa->__actions[i].path);
    free(fa->__actions);
    memset(fa, 0, sizeof(*fa));
    return 0;
}

static struct __spawn_action *fa_add(posix_spawn_file_actions_t *fa)
{
    if (fa->__used == fa->__allocated) {
        int n = fa->__allocated ? fa->__allocated * 2 : 8;
        struct __spawn_action *na = realloc(fa->__actions, (size_t)n * sizeof(*na));
        if (!na) return NULL;
        fa->__actions = na;
        fa->__allocated = n;
    }
    memset(&fa->__actions[fa->__used], 0, sizeof(fa->__actions[0]));
    return &fa->__actions[fa->__used++];
}

static int fd_ok(int fd) { return fd >= 0 && fd < OPEN_MAX; }   /* কার্নেলের VFS_MAX_FDS (ধাপ ৪০ছ: আগে 64) */

int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t *fa, int fd, const char *path, int oflag, mode_t mode)
{
    struct __spawn_action *a;
    char *p;
    if (!fd_ok(fd)) return EBADF;
    if (!(p = strdup(path))) return ENOMEM;
    if (!(a = fa_add(fa))) { free(p); return ENOMEM; }
    a->cmd = SA_OPEN; a->fd = fd; a->oflag = oflag; a->mode = mode; a->path = p;
    return 0;
}

int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t *fa, int fd)
{
    struct __spawn_action *a;
    if (!fd_ok(fd)) return EBADF;
    if (!(a = fa_add(fa))) return ENOMEM;
    a->cmd = SA_CLOSE; a->fd = fd;
    return 0;
}

int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *fa, int fd, int newfd)
{
    struct __spawn_action *a;
    if (!fd_ok(fd) || !fd_ok(newfd)) return EBADF;
    if (!(a = fa_add(fa))) return ENOMEM;
    a->cmd = SA_DUP2; a->fd = fd; a->newfd = newfd;
    return 0;
}

int posix_spawn_file_actions_addchdir_np(posix_spawn_file_actions_t *fa, const char *path)
{
    struct __spawn_action *a;
    char *p;
    if (!(p = strdup(path))) return ENOMEM;
    if (!(a = fa_add(fa))) { free(p); return ENOMEM; }
    a->cmd = SA_CHDIR; a->path = p;
    return 0;
}

int posix_spawn_file_actions_addfchdir_np(posix_spawn_file_actions_t *fa, int fd)
{
    struct __spawn_action *a;
    if (!fd_ok(fd)) return EBADF;
    if (!(a = fa_add(fa))) return ENOMEM;
    a->cmd = SA_FCHDIR; a->fd = fd;
    return 0;
}

/* ---------- spawn ---------- */

/* সন্তানে: file actions — ব্যর্থ হলে errno */
static int run_actions(const posix_spawn_file_actions_t *fa, int errfd)
{
    int i;
    if (!fa) return 0;
    for (i = 0; i < fa->__used; i++) {
        const struct __spawn_action *a = &fa->__actions[i];
        switch (a->cmd) {
        case SA_OPEN: {
            int fd = open(a->path, a->oflag, a->mode);
            if (fd < 0) return errno;
            if (fd != a->fd) {
                if (dup2(fd, a->fd) < 0) { int e = errno; close(fd); return e; }
                close(fd);
            }
            break;
        }
        case SA_CLOSE:
            if (a->fd == errfd) break;               /* নিজের ত্রুটির pipe নয় (exec-এ এমনিতেই বন্ধ) */
            if (close(a->fd) < 0 && errno != EBADF) return errno;
            break;
        case SA_DUP2:
            if (a->fd == a->newfd) {                 /* POSIX 2017: একই fd — শুধু FD_CLOEXEC মোছা */
                int fl = fcntl(a->fd, F_GETFD);
                if (fl < 0 || fcntl(a->fd, F_SETFD, fl & ~FD_CLOEXEC) < 0) return errno;
            } else if (dup2(a->fd, a->newfd) < 0) {
                return errno;
            }
            break;
        case SA_CHDIR:
            if (chdir(a->path) < 0) return errno;
            break;
        case SA_FCHDIR:
            if (fchdir(a->fd) < 0) return errno;
            break;
        }
    }
    return 0;
}

static int do_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *at,
                    char *const argv[], char *const envp[], int use_path)
{
    int p[2], e, st;
    pid_t child;
    sigset_t all, old;
    ssize_t n;
    short flags = at ? at->__flags : 0;

    if (pipe2(p, O_CLOEXEC) < 0) return errno;
    sigfillset(&all);
    sigprocmask(SIG_BLOCK, &all, &old);
    child = fork();
    if (child == 0) {
        int sig;
        close(p[0]);
        /* মায়ের handler সন্তানে চলবে না: ধরা signal ডিফল্টে; SETSIGDEF-এরগুলোও */
        for (sig = 1; sig < NSIG; sig++) {
            struct sigaction sa;
            if (sig == SIGKILL || sig == SIGSTOP) continue;
            if (sigaction(sig, NULL, &sa) < 0) continue;
            if ((sa.sa_handler != SIG_DFL && sa.sa_handler != SIG_IGN) ||
                ((flags & POSIX_SPAWN_SETSIGDEF) && sigismember(&at->__sigdefault, sig) == 1 && sa.sa_handler != SIG_DFL)) {
                memset(&sa, 0, sizeof(sa));
                sa.sa_handler = SIG_DFL;
                sigaction(sig, &sa, NULL);
            }
        }
        e = 0;
        if (flags & POSIX_SPAWN_SETSID) { if (setsid() < 0) e = errno; }
        if (!e && (flags & POSIX_SPAWN_SETPGROUP)) { if (setpgid(0, at->__pgrp) < 0) e = errno; }
        if (!e) e = run_actions(fa, p[1]);
        if (!e) {
            sigprocmask(SIG_SETMASK, (flags & POSIX_SPAWN_SETSIGMASK) ? &at->__sigmask : &old, NULL);
            if (use_path) execvpe(path, argv, envp ? envp : environ);
            else execve(path, argv, envp ? envp : environ);
            e = errno;
        }
        while (write(p[1], &e, sizeof(e)) < 0 && errno == EINTR) {}
        _exit(127);
    }
    e = errno;
    sigprocmask(SIG_SETMASK, &old, NULL);
    close(p[1]);
    if (child < 0) {
        close(p[0]);
        return e;
    }
    do {
        n = read(p[0], &e, sizeof(e));
    } while (n < 0 && errno == EINTR);
    close(p[0]);
    if (n == (ssize_t)sizeof(e)) {                   /* exec হয়নি — সন্তান শেষ, তাকে তুলে নেওয়া */
        while (waitpid(child, &st, 0) < 0 && errno == EINTR) {}
        return e ? e : ECHILD;
    }
    if (pid) *pid = child;
    return 0;
}

int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *attrp,
                char *const argv[], char *const envp[])
{
    return do_spawn(pid, path, fa, attrp, argv, envp, 0);
}

int posix_spawnp(pid_t *pid, const char *file, const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *attrp,
                 char *const argv[], char *const envp[])
{
    return do_spawn(pid, file, fa, attrp, argv, envp, 1);
}
