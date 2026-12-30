/* rozOS — ইউজারের পরিচয় (ধাপ ৪২ড): getuid, setuid, setgroups, umask ...
 *
 * নম্বর আর নিয়ম Linux-এর। "root" মানে euid 0: সে যেকোনো পরিচয় নিতে পারে; বাকিরা শুধু নিজের
 * uid/euid/suid-এর মধ্যে বদলাতে পারে, তাই root ছেড়ে দিলে (setuid) আর ফেরা যায় না।
 * setuid বিট-ওয়ালা প্রোগ্রাম পরিচয় বদলায় না (rozOS-এ এই পথ রাখা হয়নি)।
 * লেখার syscall-গুলো BKL-এ চলে; একটা সংখ্যা পড়ারগুলো BKL ছাড়া (syscall.c-র free_nr)। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/syscall.h>
#include <rozos/proc.h>
#include <rozos/string.h>
#include <rozos/uaccess.h>
#include <rozos/errno.h>

#define KEEP 0xFFFFFFFFu                         /* (uid_t)-1: এটা বদলিও না */
#define ARGS struct interrupt_frame *f, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6
#define UNUSED6 (void)f; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6

void cred_init(struct cred *c)
{
    memset(c, 0, sizeof(*c));
    c->umask = 022;
}

uint32_t cred_pid_uid(int pid)
{
    struct process *p = pid > 0 ? proc_find(pid) : NULL;
    return p ? p->cred.uid : 0;
}

/* ---------- ধাপ ৪২ঢ: কে কী পারে ---------- */

int cred_is_root(void)
{
    struct process *p = proc_current();
    return !p || p->cred.euid == 0;
}

int cred_may_touch(const struct process *c)
{
    const struct process *p = proc_current();
    if (!p || p == c || p->cred.euid == 0) return 1;
    return p->cred.euid == c->cred.uid || p->cred.euid == c->cred.suid ||
           p->cred.uid == c->cred.uid || p->cred.uid == c->cred.suid;
}

int cred_in_group(uint32_t gid)
{
    const struct process *p = proc_current();
    uint32_t i;
    if (!p || p->cred.egid == gid) return 1;
    for (i = 0; i < p->cred.ngroups && i < CRED_NGROUPS; i++) if (p->cred.groups[i] == gid) return 1;
    return 0;
}

static struct cred *me(void) { return &proc_current()->cred; }

static int64_t sys_getuid(ARGS)  { UNUSED6; return me()->uid; }
static int64_t sys_geteuid(ARGS) { UNUSED6; return me()->euid; }
static int64_t sys_getgid(ARGS)  { UNUSED6; return me()->gid; }
static int64_t sys_getegid(ARGS) { UNUSED6; return me()->egid; }

static int64_t sys_umask(ARGS)
{
    struct cred *c = me();
    uint32_t old = c->umask;
    UNUSED6;
    c->umask = (uint32_t)a1 & 0777;
    return old;
}

/* uid আর gid-এর নিয়ম একই: id[0] আসল, id[1] কার্যকর, id[2] রাখা; root = euid 0 */
static int one_of(const uint32_t *id, uint32_t v)
{
    return v == id[0] || v == id[1] || v == id[2];
}

static int64_t set_id(uint32_t *id, uint32_t v, int root)
{
    if (v == KEEP) return -EINVAL;
    if (root) id[0] = id[1] = id[2] = v;
    else if (v == id[0] || v == id[2]) id[1] = v;
    else return -EPERM;
    return 0;
}

static int64_t set_re(uint32_t *id, uint32_t r, uint32_t e, int root)
{
    uint32_t old = id[0];
    if (!root && ((r != KEEP && r != id[0] && r != id[1]) || (e != KEEP && !one_of(id, e)))) return -EPERM;
    if (r != KEEP) id[0] = r;
    if (e != KEEP) id[1] = e;
    if (r != KEEP || (e != KEEP && e != old)) id[2] = id[1];
    return 0;
}

static int64_t set_res(uint32_t *id, uint32_t r, uint32_t e, uint32_t s, int root)
{
    if (!root && ((r != KEEP && !one_of(id, r)) || (e != KEEP && !one_of(id, e)) || (s != KEEP && !one_of(id, s)))) return -EPERM;
    if (r != KEEP) id[0] = r;
    if (e != KEEP) id[1] = e;
    if (s != KEEP) id[2] = s;
    return 0;
}

static int64_t get_res(const uint32_t *id, uint64_t r, uint64_t e, uint64_t s)
{
    if (copy_to_user((void *)(uintptr_t)r, &id[0], 4) < 0 || copy_to_user((void *)(uintptr_t)e, &id[1], 4) < 0 ||
        copy_to_user((void *)(uintptr_t)s, &id[2], 4) < 0) return -EFAULT;
    return 0;
}

/* struct cred-এ তিনটে পরপর থাকে বলেই &c->uid আর &c->gid একটা তিন ঘরের তালিকা */
typedef char cred_order_check[(offsetof(struct cred, suid) == 8 && offsetof(struct cred, gid) == 12 &&
                               offsetof(struct cred, sgid) == 20) ? 1 : -1];
static uint32_t *uids(struct cred *c) { return (uint32_t *)(void *)c; }
static uint32_t *gids(struct cred *c) { return (uint32_t *)(void *)c + 3; }

static int64_t sys_setuid(ARGS)    { struct cred *c = me(); UNUSED6; return set_id(uids(c), (uint32_t)a1, !c->euid); }
static int64_t sys_setgid(ARGS)    { struct cred *c = me(); UNUSED6; return set_id(gids(c), (uint32_t)a1, !c->euid); }
static int64_t sys_setreuid(ARGS)  { struct cred *c = me(); UNUSED6; return set_re(uids(c), (uint32_t)a1, (uint32_t)a2, !c->euid); }
static int64_t sys_setregid(ARGS)  { struct cred *c = me(); UNUSED6; return set_re(gids(c), (uint32_t)a1, (uint32_t)a2, !c->euid); }
static int64_t sys_setresuid(ARGS) { struct cred *c = me(); UNUSED6; return set_res(uids(c), (uint32_t)a1, (uint32_t)a2, (uint32_t)a3, !c->euid); }
static int64_t sys_setresgid(ARGS) { struct cred *c = me(); UNUSED6; return set_res(gids(c), (uint32_t)a1, (uint32_t)a2, (uint32_t)a3, !c->euid); }
static int64_t sys_getresuid(ARGS) { UNUSED6; return get_res(uids(me()), a1, a2, a3); }
static int64_t sys_getresgid(ARGS) { UNUSED6; return get_res(gids(me()), a1, a2, a3); }

static int64_t sys_getgroups(ARGS)
{
    struct cred *c = me();
    int n = (int)a1;
    UNUSED6;
    if (n < 0) return -EINVAL;
    if (n == 0) return c->ngroups;               /* শুধু কয়টা */
    if ((uint32_t)n < c->ngroups) return -EINVAL;
    if (c->ngroups && copy_to_user((void *)(uintptr_t)a2, c->groups, c->ngroups * 4) < 0) return -EFAULT;
    return c->ngroups;
}

static int64_t sys_setgroups(ARGS)
{
    struct cred *c = me();
    uint32_t g[CRED_NGROUPS];
    UNUSED6;
    if (c->euid) return -EPERM;
    if (a1 > CRED_NGROUPS) return -EINVAL;
    if (a1 && copy_from_user(g, (const void *)(uintptr_t)a2, (size_t)a1 * 4) < 0) return -EFAULT;
    memcpy(c->groups, g, (size_t)a1 * 4);
    c->ngroups = (uint32_t)a1;
    return 0;
}

void cred_register(void)
{
    syscall_register(SYS_umask, sys_umask, "umask");
    syscall_register(SYS_getuid, sys_getuid, "getuid");
    syscall_register(SYS_getgid, sys_getgid, "getgid");
    syscall_register(SYS_setuid, sys_setuid, "setuid");
    syscall_register(SYS_setgid, sys_setgid, "setgid");
    syscall_register(SYS_geteuid, sys_geteuid, "geteuid");
    syscall_register(SYS_getegid, sys_getegid, "getegid");
    syscall_register(SYS_setreuid, sys_setreuid, "setreuid");
    syscall_register(SYS_setregid, sys_setregid, "setregid");
    syscall_register(SYS_getgroups, sys_getgroups, "getgroups");
    syscall_register(SYS_setgroups, sys_setgroups, "setgroups");
    syscall_register(SYS_setresuid, sys_setresuid, "setresuid");
    syscall_register(SYS_getresuid, sys_getresuid, "getresuid");
    syscall_register(SYS_setresgid, sys_setresgid, "setresgid");
    syscall_register(SYS_getresgid, sys_getresgid, "getresgid");
}
