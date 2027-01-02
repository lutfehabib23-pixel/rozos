/* rozlibc — ধাপ ১১: POSIX-এর কিছু অংশ যা pdpmake (make) চায়
 *   string.h  stpcpy
 *   libgen.h  basename, dirname
 *   fnmatch.h fnmatch
 *   glob.h    glob, globfree  (wildcard শুধু শেষ অংশে)
 *   signal.h  sigaction ও sigset ফাংশন (signal()-এর মতো শুধু রেকর্ড)
 *   stdlib.h  system()
 *   stdio.h   popen/pclose — কার্নেলে pipe নেই, তাই /tmp-এর অস্থায়ী ফাইল দিয়ে
 *   sys/stat.h utimensat (কার্নেলে নেই — ENOSYS)
 *   sys/reboot.h reboot() (ধাপ ১১খ, syscall 169) */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <dirent.h>
#include <signal.h>
#include <stdarg.h>
#include <libgen.h>
#include <fnmatch.h>
#include <glob.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <sys/reboot.h>
#include <rozos.h>

/* ---------- string.h: stpcpy ---------- */

char *stpcpy(char *dst, const char *src)
{
    while ((*dst = *src++)) dst++;
    return dst;
}

/* ---------- libgen ---------- */

char *basename(char *path)
{
    char *e, *s;
    if (!path || !*path) return (char *)".";
    e = path + strlen(path) - 1;
    while (e > path && *e == '/') *e-- = '\0';
    if (e == path && *e == '/') return path;
    s = strrchr(path, '/');
    return s ? s + 1 : path;
}

char *dirname(char *path)
{
    char *e;
    if (!path || !*path) return (char *)".";
    e = path + strlen(path) - 1;
    while (e > path && *e == '/') e--;          /* শেষের '/' */
    while (e > path && *e != '/') e--;          /* শেষ অংশ */
    if (*e != '/') return (char *)".";
    while (e > path && *e == '/') e--;          /* মাঝের '/' */
    e[1] = '\0';
    return path;
}

/* fnmatch এখন fnmatch.c-তে (ধাপ ১৭ক: আলাদা object, যাতে libiberty-র নিজের fnmatch-এর সাথে না বাধে) */

/* ---------- glob ---------- */

static int has_magic(const char *s)
{
    return strpbrk(s, "*?[") != NULL;
}

static int glob_add(glob_t *g, const char *name)
{
    char **nv = (char **)realloc(g->gl_pathv, (g->gl_pathc + 2) * sizeof(char *));
    if (!nv) return -1;
    g->gl_pathv = nv;
    if (!(nv[g->gl_pathc] = strdup(name))) return -1;
    nv[++g->gl_pathc] = NULL;
    return 0;
}

static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

int glob(const char *pattern, int flags, int (*errfunc)(const char *path, int err), glob_t *g)
{
    char dir[1024], full[1280];
    const char *base, *slash;
    DIR *d;
    struct dirent *e;

    g->gl_pathc = 0;
    g->gl_pathv = NULL;
    g->gl_offs = 0;
    slash = strrchr(pattern, '/');
    if (slash) {
        size_t n = (size_t)(slash - pattern);
        if (n >= sizeof(dir)) n = sizeof(dir) - 1;
        memcpy(dir, pattern, n);
        dir[n] = '\0';
        if (n == 0) strcpy(dir, "/");
        base = slash + 1;
    } else {
        strcpy(dir, ".");
        base = pattern;
    }
    if (!has_magic(base)) {
        struct stat st;
        if (stat(pattern, &st) == 0 || (flags & GLOB_NOCHECK)) {
            if (glob_add(g, pattern) < 0) return GLOB_NOSPACE;
            return 0;
        }
        return GLOB_NOMATCH;
    }
    d = opendir(dir);
    if (!d) {
        if (errfunc && errfunc(dir, errno)) return GLOB_ABORTED;
        if (flags & GLOB_ERR) return GLOB_ABORTED;
    } else {
        while ((errno = 0, e = readdir(d))) {
            if (fnmatch(base, e->d_name, FNM_PERIOD | (flags & GLOB_NOESCAPE ? FNM_NOESCAPE : 0))) continue;
            if (slash) snprintf(full, sizeof(full), "%s%s%s", dir, strcmp(dir, "/") ? "/" : "", e->d_name);
            else snprintf(full, sizeof(full), "%s", e->d_name);
            if (flags & GLOB_MARK) {
                struct stat st;
                if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) strncat(full, "/", sizeof(full) - strlen(full) - 1);
            }
            if (glob_add(g, full) < 0) { closedir(d); return GLOB_NOSPACE; }
        }
        if (errno) {                     /* ধাপ ৪২ap: POSIX — পড়ার ভুল opendir-এর ভুলের মতোই */
            int err = errno;
            closedir(d);
            if ((errfunc && errfunc(dir, err)) || (flags & GLOB_ERR)) return GLOB_ABORTED;
        } else closedir(d);
    }
    if (g->gl_pathc == 0) {
        if (flags & GLOB_NOCHECK) return glob_add(g, pattern) < 0 ? GLOB_NOSPACE : 0;
        return GLOB_NOMATCH;
    }
    if (!(flags & GLOB_NOSORT)) qsort(g->gl_pathv, g->gl_pathc, sizeof(char *), cmp_str);
    return 0;
}

void globfree(glob_t *g)
{
    size_t i;
    for (i = 0; i < g->gl_pathc; i++) free(g->gl_pathv[i]);
    free(g->gl_pathv);
    g->gl_pathv = NULL;
    g->gl_pathc = 0;
}

/* ---------- sigaction ও sigset ধাপ ১৬খ-১ থেকে libc/src/signal.c-তে ---------- */

/* ---------- system ---------- */

int system(const char *command)
{
    pid_t pid;
    int status;
    sighandler_t old_int, old_quit;
    if (!command) return access("/bin/sh", X_OK) == 0;
    /* ধাপ ১৪ (POSIX-এর মতো): অপেক্ষার সময় ডাকা প্রোগ্রাম Ctrl+C-তে মরে না, কমান্ড মরে */
    old_int = signal(SIGINT, SIG_IGN);
    old_quit = signal(SIGQUIT, SIG_IGN);
    pid = fork();
    if (pid < 0) {
        signal(SIGINT, old_int);
        signal(SIGQUIT, old_quit);
        return -1;
    }
    if (pid == 0) {
        char *argv[4];
        signal(SIGINT, SIG_DFL);
        signal(SIGQUIT, SIG_DFL);
        argv[0] = (char *)"sh";
        argv[1] = (char *)"-c";
        argv[2] = (char *)command;
        argv[3] = NULL;
        execv("/bin/sh", argv);
        _exit(127);
    }
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) { status = -1; break; }
    }
    signal(SIGINT, old_int);
    signal(SIGQUIT, old_quit);
    return status;
}

/* ---------- popen / pclose ---------- *
 * ধাপ ৪১চ: আসল pipe — আগে "r"-এ কমান্ড পুরো শেষ হওয়া পর্যন্ত popen নিজেই আটকে থাকত, ফল /tmp-এর ফাইলে জমত (প্রথম
 * লাইন আসত শেষে; কমান্ড শেষ না হলে কখনো ফিরত না), আর "w"-এর লেখা pclose-এ গিয়ে কমান্ড পেত। এখন fork + /bin/sh -c,
 * মা-র দিকে pipe-এর এক মুখ (FD_CLOEXEC), pclose-এ waitpid। সন্তানে আগের popen-এর fd বন্ধ (POSIX)। */

struct popen_ent {
    FILE *f;
    pid_t pid;
};
static struct popen_ent popen_tab[64];           /* ধাপ ৪১চ: আগে ৮টা */

FILE *popen(const char *command, const char *mode)
{
    struct popen_ent *e = NULL;
    int i, p[2], rd;
    pid_t pid;
    if (!command || !mode || (mode[0] != 'r' && mode[0] != 'w')) { errno = EINVAL; return NULL; }
    for (i = 0; i < 64; i++) if (!popen_tab[i].f) { e = &popen_tab[i]; break; }
    if (!e) { errno = EMFILE; return NULL; }
    rd = mode[0] == 'r';
    if (pipe(p) < 0) return NULL;
    fflush(stdout);
    pid = fork();
    if (pid < 0) { close(p[0]); close(p[1]); return NULL; }
    if (pid == 0) {
        char *argv[4];
        int k;
        for (k = 0; k < 64; k++) if (popen_tab[k].f) close(fileno(popen_tab[k].f));
        if (rd) { close(p[0]); if (p[1] != 1) { dup2(p[1], 1); close(p[1]); } }
        else    { close(p[1]); if (p[0] != 0) { dup2(p[0], 0); close(p[0]); } }
        argv[0] = (char *)"sh";
        argv[1] = (char *)"-c";
        argv[2] = (char *)command;
        argv[3] = NULL;
        execv("/bin/sh", argv);
        _exit(127);
    }
    if (rd) { close(p[1]); e->f = fdopen(p[0], "r"); i = p[0]; }
    else    { close(p[0]); e->f = fdopen(p[1], "w"); i = p[1]; }
    if (!e->f) {
        int st;
        close(i);
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) { }
        return NULL;
    }
    fcntl(i, F_SETFD, FD_CLOEXEC);
    e->pid = pid;
    return e->f;
}

int pclose(FILE *f)
{
    int i, st;
    for (i = 0; i < 64; i++) {
        struct popen_ent *e = &popen_tab[i];
        pid_t pid;
        if (!f || e->f != f) continue;
        pid = e->pid;
        e->f = NULL;
        fclose(f);                               /* "w": কমান্ড EOF পায়; "r": আর পড়া নয় */
        while (waitpid(pid, &st, 0) < 0) {
            if (errno != EINTR) return -1;
        }
        return st;
    }
    errno = EINVAL;
    return -1;
}

/* ---------- utimensat ---------- */

int utimensat(int dirfd, const char *path, const struct timespec times[2], int flags)
{
    /* ধাপ ৪১চ: কার্নেলের utimensat (২৮০) — আগে সবসময় ENOSYS (touch/tar তারিখ বসাতে পারত না) */
    return (int)__syscall_ret(__syscall6(280, dirfd, (long)path, (long)times, flags, 0, 0));
}

/* ---------- reboot (ধাপ ১১খ) ---------- */

int reboot(int cmd)
{
    return (int)__syscall_ret(__syscall6(169, (long)0xfee1deadL, 672274793L, (long)(unsigned)cmd, 0, 0, 0));
}

/* ---------- ধাপ ১৪: execl / execlp ---------- */

static int exec_list(const char *path, const char *arg0, va_list ap, int use_path)
{
    char *argv[64];
    int n = 0;
    argv[n++] = (char *)arg0;
    while (n < 63) {
        char *a = va_arg(ap, char *);
        argv[n++] = a;
        if (!a) break;
    }
    argv[63] = NULL;
    return use_path ? execvp(path, argv) : execv(path, argv);
}

int execl(const char *path, const char *arg0, ...)
{
    va_list ap;
    int r;
    va_start(ap, arg0);
    r = exec_list(path, arg0, ap, 0);
    va_end(ap);
    return r;
}

int execlp(const char *file, const char *arg0, ...)
{
    va_list ap;
    int r;
    va_start(ap, arg0);
    r = exec_list(file, arg0, ap, 1);
    va_end(ap);
    return r;
}

/* ---------- ধাপ ১৬ক: execle — আর্গুমেন্ট, শেষে NULL, তারপর envp ---------- */

int execle(const char *path, const char *arg0, ...)
{
    va_list ap;
    char *argv[64], **envp;
    int n = 0;
    va_start(ap, arg0);
    argv[n++] = (char *)arg0;
    while (n < 63) {
        char *a = va_arg(ap, char *);
        argv[n++] = a;
        if (!a) break;
    }
    argv[63] = NULL;
    envp = va_arg(ap, char **);
    va_end(ap);
    return execve(path, argv, envp);
}
