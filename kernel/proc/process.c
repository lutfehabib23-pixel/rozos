/* rozOS — প্রসেস: spawn, fork, execve, exit, wait, kill, page fault (rozos/proc.h দেখুন)
 *
 * জীবনচক্র:
 *   ALIVE ─exit/fault/kill─▶ ZOMBIE (ঠিকানা-স্থান ও fd সাথে সাথে মুক্ত, শুধু struct থাকে)
 *         ─wait4/proc_wait_kernel─▶ মুক্ত
 *   autoreap = 1 হলে (কেউ wait করবে না) থ্রেড মুছে যাওয়ার সময় struct-ও মুক্ত হয়।
 *   বাবা আগে মারা গেলে সন্তানের ppid = 0 আর autoreap = 1।
 *
 * কার্নেলের থ্রেডরা প্রসেস নয় (proc = NULL), তাদের fd টেবিল VFS-এর কার্নেল টেবিল। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/proc.h>
#include <rozos/seccomp.h>
#include <rozos/sched.h>
#include <rozos/elf.h>
#include <rozos/vmm.h>
#include <rozos/pmm.h>
#include <rozos/heap.h>
#include <rozos/vfs.h>
#include <rozos/uaccess.h>
#include <rozos/timer.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/console.h>
#include <rozos/fbdev.h>
#include <rozos/random.h>
#include <arch/x86_64/cpu.h>
#include <rozos/shm.h>
#include <rozos/fcache.h>    /* ধাপ ৩৮প */
#include <rozos/hda.h>       /* ধাপ ৩৯ঘ */
#include <arch/x86_64/gdt.h>
#include <arch/x86_64/idt.h>

#define USER_RFLAGS  0x202          /* IF = 1, বিট 1 সবসময় 1 */

#define AT_NULL   0
#define AT_PHDR   3
#define AT_PHENT  4
#define AT_PHNUM  5
#define AT_PAGESZ 6
#define AT_BASE   7                 /* ধাপ ৩৮ধ: interpreter-এর লোড-ঠিকানা */
#define AT_FLAGS  8
#define AT_ENTRY  9
#define AT_UID    11                /* ধাপ ৪২as: আসল আর কার্যকর পরিচয় */
#define AT_EUID   12
#define AT_GID    13
#define AT_EGID   14
#define AT_SECURE 23                /* ধাপ ৪২as: 1 = "বিশেষ অধিকারে চলা" (glib, ld.so: বিপজ্জনক env উপেক্ষা) */
#define AT_RANDOM 25                /* ধাপ ৩৮ধ: ১৬টা এলোমেলো বাইটের ঠিকানা */
#define AT_EXECFN 31                /* ধাপ ৩৮ধ: execve-তে দেওয়া পথ ($ORIGIN-এর জন্য) */

static struct process *procs[PROC_MAX];
static int next_pid = 1;

/* ধাপ ১৬খ-২: থ্রেডের id pid-এর একই গোনা থেকে (Linux-এর মতো — কখনো মেলে না) */
int proc_alloc_tid(void)
{
    uint64_t fl = cpu_irq_save();
    int t = next_pid++;
    cpu_irq_restore(fl);
    return t;
}

/* ---------- টেবিল ---------- */

static struct vfs_fdtable *fdt_of_current(void)
{
    struct thread *t = sched_current();
    return (t && t->proc) ? t->proc->fdt : NULL;
}

void proc_init(void)
{
    vfs_set_fdtable_hook(fdt_of_current);
    idt_set_user_hooks(proc_user_fault, sched_return_to_user);
}

struct process *proc_current(void)
{
    struct thread *t = sched_current();
    return t ? t->proc : NULL;
}

struct process *proc_find(int pid)
{
    int i;
    for (i = 0; i < PROC_MAX; i++) {
        if (procs[i] && procs[i]->pid == pid) {
            return procs[i];
        }
    }
    return NULL;
}

size_t proc_count(void)
{
    size_t i, n = 0;
    for (i = 0; i < PROC_MAX; i++) {
        n += procs[i] != NULL;
    }
    return n;
}

struct process *proc_at(size_t index)
{
    size_t i;
    for (i = 0; i < PROC_MAX; i++) {
        if (procs[i] && index-- == 0) {
            return procs[i];
        }
    }
    return NULL;
}

static struct process *proc_alloc(const char *name, int ppid)
{
    struct process *p;
    int i;

    for (i = 0; i < PROC_MAX && procs[i]; i++) {
    }
    if (i == PROC_MAX) {
        return NULL;
    }
    p = (struct process *)kmalloc(sizeof(*p));
    if (!p) {
        return NULL;
    }
    memset(p, 0, sizeof(*p));
    p->pid = next_pid++;
    p->ppid = ppid;
    p->pgid = p->pid;                    /* ধাপ ১৪: নিজের গ্রুপ (fork-এ মা-র গ্রুপ নেয়) */
    p->sid = p->pid;
    p->state = PROC_ALIVE;
    p->mmap_next = USER_MMAP_BASE;
    p->stack_top = USER_STACK_TOP;           /* ধাপ ৩৯ঝ: exec-এ ASLR বদলায় */
    p->brk_limit = USER_INTERP_BASE;
    p->mm_lock.name = "mm";                  /* ধাপ ৩৪ঙ-৩খ (বাকিটা memset-এ শূন্য) */
    p->start_tick = timer_ticks();
    strcpy(p->cwd, "/");
    strncpy(p->name, name, PROC_NAME_MAX - 1);
    cred_init(&p->cred);                     /* ধাপ ৪২ড: root, umask 022 (fork-এ মা-র মতো) */
    procs[i] = p;
    return p;
}

void proc_free(struct process *p)
{
    int i;
    for (i = 0; i < PROC_MAX; i++) {
        if (procs[i] == p) {
            procs[i] = NULL;
        }
    }
    seccomp_free(p);                         /* ধাপ ৪০থ */
    if (p->fdt) {
        vfs_fdtable_destroy(p->fdt);
    }
    if (p->space) {
        vmm_destroy_space(p->space, 1);
    }
    kfree(p);
}

static const char *base_name(const char *path)
{
    const char *b = path;
    for (; *path; path++) {
        if (*path == '/' && path[1]) {
            b = path + 1;
        }
    }
    return b;
}

/* ---------- পাথ ---------- */

int proc_abs_path(const char *in, char *out, size_t size)
{
    struct process *p = proc_current();
    size_t a, b;

    if (!in || !*in) {
        return -ENOENT;
    }
    if (in[0] == '/' || !p) {
        if (strlen(in) + 1 > size) {
            return -ENAMETOOLONG;
        }
        strcpy(out, in);
        return 0;
    }
    {
        uint64_t fl = spin_lock_irqsave(&p->cwd_lock);   /* ধাপ ৩৪ঙ-৪ */
        a = strlen(p->cwd);
        b = strlen(in);
        if (a + 1 + b + 1 > size) {
            spin_unlock_irqrestore(&p->cwd_lock, fl);
            return -ENAMETOOLONG;
        }
        strcpy(out, p->cwd);
        spin_unlock_irqrestore(&p->cwd_lock, fl);
    }
    if (a > 0 && out[a - 1] != '/') {
        out[a++] = '/';
    }
    memcpy(out + a, in, b + 1);
    return 0;
}

/* ---------- ইউজার মেমোরি ---------- */

static int in_stack_area(const struct process *p, uint64_t addr)   /* ধাপ ৩৯ঝ: প্রসেসের নিজের স্ট্যাক-মাথা */
{
    return addr < p->stack_top && addr >= p->stack_top - USER_STACK_MAX;
}

/* ---------- ধাপ ৩৯ঝ: ASLR ---------- */
static int aslr_on = 1;
void proc_set_aslr(int on) { aslr_on = on; }
int proc_aslr(void) { return aslr_on; }

/* [0, maxpages) থেকে র‍্যান্ডম পেজ-সংখ্যা × পেজ (noaslr-এ 0) — CSPRNG */
static uint64_t aslr_off(uint64_t maxpages)
{
    uint64_t r = 0;
    if (!aslr_on) return 0;
    random_get(&r, sizeof(r));
    return (r % maxpages) * VMM_PAGE_SIZE;
}

/* স্ট্যাক এলাকার না-আসা পেজ আনা (শূন্য, RW) */
static int fault_in_stack(struct process *p, uint64_t addr)
{
    uint64_t va = addr & ~(VMM_PAGE_SIZE - 1), phys;

    if (!p || !in_stack_area(p, addr)) {
        return 0;
    }
    kmutex_lock(&p->mm_lock);                    /* ধাপ ৩৪ঙ-৩খ: BKL ছাড়া mmap/munmap-এর সাথে */
    {
        uint32_t qf = 0;
        if (vmm_query(p->space, va, NULL, &qf)) {
            kmutex_unlock(&p->mm_lock);
            return (qf & VMM_NONE) ? 0 : 1;      /* ধাপ ১৬খ-২: আরেক থ্রেড এর মধ্যেই এনেছে (৪১ছ: PROT_NONE হলে SIGSEGV) */
        }
    }
    phys = pmm_alloc_zeroed_page();
    if (!phys) {
        kmutex_unlock(&p->mm_lock);
        return 0;
    }
    if (!vmm_map_page(p->space, va, phys, VMM_USER | VMM_WRITE)) {
        pmm_free_page(phys);
        kmutex_unlock(&p->mm_lock);
        return 0;
    }
    kmutex_unlock(&p->mm_lock);
    return 1;
}

/* ---------- ধাপ ৪০ন: demand paging ----------
 * প্রথম ছোঁয়ায় পেজ আনা। 1 = এখন আছে, 0 = না-আসা পেজ নয় (বা অনুমতি নেই), -ENOMEM, -EIO (ফাইল পড়া গেল না)।
 * ডিস্ক পড়ার সময় mm_lock ধরা থাকে না: অন্য থ্রেড ততক্ষণ চলে, আর vfs_lock-এর সাথে উল্টো ক্রম হয় না।
 * মেমোরি প্রায় শেষ হলে (4 MiB) সাধারণ প্রোগ্রাম থামে, যাতে ডেস্কটপ (nice < 0) চলার জায়গা পায়। */
#define LAZY_RESERVE_PAGES 1024

static int lazy_fault_in(struct process *p, uint64_t addr, int write, int exec)
{
    unsigned id = 0;
    uint64_t idx = 0;
    int r;
    if (!p || !p->space || addr >= VMM_USER_TOP || !vmm_lazy_enabled()) return 0;
    for (;;) {
        kmutex_lock(&p->mm_lock);
        if (p->nice >= 0 && pmm_free_count() < LAZY_RESERVE_PAGES && vmm_lazy_query(p->space, addr, NULL)) r = -1;
        else r = vmm_lazy_fault(p->space, addr, write, exec, &id, &idx);
        kmutex_unlock(&p->mm_lock);
        if (r == -1) return -ENOMEM;
        if (r != 2) return r;
        r = fcache_fill(id, idx);
        if (r < 0) return r;
    }
}

/* অন্য (থামানো) প্রসেসের [addr, addr + len) আনা — ptrace পড়া/লেখার আগে */
void proc_fault_in(struct process *p, uint64_t addr, size_t len)
{
    uint64_t va = addr & ~(VMM_PAGE_SIZE - 1);
    if (addr + len < addr) return;
    for (; va < addr + len; va += VMM_PAGE_SIZE) (void)lazy_fault_in(p, va, 0, 0);
}

/* idt.c: ইউজার-মোডে না-থাকা পেজের ফল্ট, BKL নেওয়ার আগে (থ্রেডরা সমান্তরালে মেমোরি ছুঁতে পারে)। 1 = সামলানো গেল */
int proc_lazy_user_fault(struct interrupt_frame *f)
{
    struct process *p = proc_current();
    uint64_t addr = cpu_read_cr2();
    int r, sig;
    if (!p || (f->error_code & 1)) return 0;
    cpu_sti();                                   /* ডিস্কের অপেক্ষা হতে পারে (syscall-এর মতো) */
    r = lazy_fault_in(p, addr, (f->error_code & 2) != 0, (f->error_code & 0x10) != 0);
    if (r < 0) {
        sched_bkl_enter();                       /* ছাড়ে user-return hook, বা proc_exit */
        sig = r == -ENOMEM ? SIGKILL : SIGBUS;
        if (sig == SIGKILL || !proc_signal_fault(p, sig, addr)) {
            kprintf("[proc] pid %d (%s): %s for address 0x%llx - killed (signal %d)\n", p->pid, p->name,
                    r == -ENOMEM ? "out of memory" : "the program file could not be read", (unsigned long long)addr, sig);
            proc_exit(0, sig);
        }
        r = 1;
    }
    cpu_cli();
    if (!r) __asm__ __volatile__("mov %0, %%cr2" : : "r"(addr) : "memory");   /* পরের পথ (স্ট্যাক, SIGSEGV) এটাই দেখে */
    return r;
}

int user_range_ok(uint64_t addr, size_t len, int write)
{
    struct process *p = proc_current();
    uint64_t va, end;

    if (!p || !p->space) {
        return 0;
    }
    if (len == 0) {
        return 1;
    }
    end = addr + len;
    if (end < addr || end > VMM_USER_TOP || addr < USER_MIN_ADDR) {
        return 0;
    }
    for (va = addr & ~(VMM_PAGE_SIZE - 1); va < end; va += VMM_PAGE_SIZE) {
        uint32_t f;
        if (!vmm_query(p->space, va, NULL, &f)) {
            int ok, took = 0;
            ok = lazy_fault_in(p, va, write, 0);     /* ধাপ ৪০ন */
            if (ok < 0) {
                return 0;
            }
            if (ok) {                                /* এখন আছে — একই পেজ আবার যাচাই (লেখার অনুমতি, COW) */
                va -= VMM_PAGE_SIZE;
                continue;
            }
            /* ধাপ ৩৪ঙ-৩: পেজ-টেবিল বদলানো শুধু BKL-এর ভেতরে — BKL ছাড়া চলা syscall (pipe, futex ...)
             * স্ট্যাক বাড়াতে হলে এইটুকুর জন্য নেয় */
            if (!sched_bkl_held()) {
                sched_bkl_enter();
                took = 1;
            }
            ok = fault_in_stack(p, va);
            if (took) sched_bkl_exit();
            if (!ok) {
                return 0;
            }
            continue;
        }
        if (write && (f & VMM_COW) && (f & VMM_COWW)) {
            /* ধাপ ৩৪ঙ-৬: কার্নেল এখানে লিখবে — আগেই নিজের কপি (copy-on-write) */
            int r;
            kmutex_lock(&p->mm_lock);
            r = vmm_cow_break(p->space, va);
            kmutex_unlock(&p->mm_lock);
            if (r != 1) {
                return 0;
            }
            continue;
        }
        if (!(f & VMM_USER) || (write && !(f & VMM_WRITE))) {
            return 0;
        }
    }
    return 1;
}

/* ধাপ ৩৪ঙ-৩: আসল কপি ap_copy_user দিয়ে (ap_copy.S) — যাচাইয়ের পরে অন্য কোরে আরেক থ্রেড (BKL ধরে)
 * munmap করে দিলে page fault-এ panic নয়, -EFAULT (Linux-এর মতো)। BKL ছাড়া চলা syscall-এর জন্য দরকার। */
int ap_copy_user(void *udst, const void *src, size_t len);

int copy_from_user(void *dst, const void *usrc, size_t len)
{
    if (!user_range_ok((uint64_t)(uintptr_t)usrc, len, 0)) {
        return -EFAULT;
    }
    if (ap_copy_user(dst, usrc, len) < 0) return -EFAULT;
    return 0;
}

int copy_to_user(void *udst, const void *src, size_t len)
{
    if (!user_range_ok((uint64_t)(uintptr_t)udst, len, 1)) {
        return -EFAULT;
    }
    if (ap_copy_user(udst, src, len) < 0) return -EFAULT;
    return 0;
}

int64_t copy_string_from_user(char *dst, const char *usrc, size_t max)
{
    uint64_t a = (uint64_t)(uintptr_t)usrc;
    size_t n = 0;

    /* ধাপ ৩৪ঙ-৪: পেজ ধরে ধরে ফল্ট-নিরাপদ কপি (ap_copy_user) — BKL ছাড়া চলা ফাইলের syscall-এ
     * অন্য থ্রেড (BKL ধরে) একই সময়ে পাতাটা সরালে panic নয়, -EFAULT */
    while (n < max) {
        size_t chunk = (size_t)(VMM_PAGE_SIZE - ((a + n) & (VMM_PAGE_SIZE - 1))), i;
        if (chunk > max - n) chunk = max - n;
        if (!user_range_ok(a + n, 1, 0)) {
            return -EFAULT;
        }
        if (ap_copy_user(dst + n, usrc + n, chunk) < 0) {
            return -EFAULT;
        }
        for (i = 0; i < chunk; i++) {
            if (dst[n + i] == '\0') {
                return (int64_t)(n + i);
            }
        }
        n += chunk;
    }
    return -ENAMETOOLONG;
}

/* অন্য (এখনো চালু না হওয়া) ঠিকানা-স্থানে লেখা — HHDM দিয়ে, পেজ ধরে ধরে */
static int space_write(struct vmm_space *sp, uint64_t va, const void *src, size_t len)
{
    const uint8_t *s = (const uint8_t *)src;
    while (len > 0) {
        uint64_t phys = vmm_virt_to_phys(sp, va);
        size_t chunk = VMM_PAGE_SIZE - (va & (VMM_PAGE_SIZE - 1));
        if (!phys) {
            return -EFAULT;
        }
        if (chunk > len) {
            chunk = len;
        }
        memcpy(pmm_phys_to_virt(phys), s, chunk);
        va += chunk;
        s += chunk;
        len -= chunk;
    }
    return 0;
}

/* ---------- আর্গুমেন্ট ও স্ট্যাক ---------- */

/* argv/envp এক জায়গায় জড়ো করা (কার্নেলের বাফারে) — পুরোনো ঠিকানা-স্থান মোছার আগে */
struct arg_pack {
    char *buf;                  /* PROC_ARGS_BYTES, তার পরে দুই তালিকা (pack_alloc) */
    size_t used;
    int argc, envc;
    char **argv;                /* ধাপ ৪১ছ: আগে স্থির [PROC_ARG_MAX] — এখন buf-এর পরে, একই kmalloc-এ (kfree(buf)-এ সব যায়) */
    char **envp;
};

/* ধাপ ৪১ছ: buf আর দুই তালিকা একবারে; NULL = মেমোরি নেই */
static char *pack_alloc(struct arg_pack *ap)
{
    ap->buf = (char *)kmalloc(PROC_ARGS_BYTES + 2 * PROC_ARG_MAX * sizeof(char *));
    if (!ap->buf) return NULL;
    ap->argv = (char **)(void *)(ap->buf + PROC_ARGS_BYTES);
    ap->envp = ap->argv + PROC_ARG_MAX;
    return ap->buf;
}

static int pack_add(struct arg_pack *ap, const char *s, int env)
{
    size_t n = strlen(s) + 1;
    if (ap->used + n > PROC_ARGS_BYTES) {
        return -E2BIG;
    }
    if (env ? ap->envc >= PROC_ARG_MAX : ap->argc >= PROC_ARG_MAX) {
        return -E2BIG;
    }
    memcpy(ap->buf + ap->used, s, n);
    if (env) {
        ap->envp[ap->envc++] = ap->buf + ap->used;
    } else {
        ap->argv[ap->argc++] = ap->buf + ap->used;
    }
    ap->used += n;
    return 0;
}

/* ইউজারের NULL-সমাপ্ত char *[] থেকে */
static int pack_from_user(struct arg_pack *ap, char *const *uv, int env)
{
    char tmp[256];
    int i, err;

    if (!uv) {
        return 0;
    }
    for (i = 0; ; i++) {
        uint64_t ptr;
        int64_t n;
        if (copy_from_user(&ptr, &uv[i], sizeof(ptr)) < 0) {
            return -EFAULT;
        }
        if (!ptr) {
            return 0;
        }
        n = copy_string_from_user(tmp, (const char *)(uintptr_t)ptr, sizeof(tmp));
        if (n == -ENAMETOOLONG) {
            /* লম্বা আর্গুমেন্ট: সরাসরি বাফারে (দৈর্ঘ্য আগে যাচাই করে) */
            size_t room = PROC_ARGS_BYTES - ap->used;
            n = copy_string_from_user(ap->buf + ap->used, (const char *)(uintptr_t)ptr, room);
            if (n < 0) {
                return n == -ENAMETOOLONG ? -E2BIG : (int)n;
            }
            if (env ? ap->envc >= PROC_ARG_MAX : ap->argc >= PROC_ARG_MAX) {
                return -E2BIG;
            }
            if (env) ap->envp[ap->envc++] = ap->buf + ap->used;
            else     ap->argv[ap->argc++] = ap->buf + ap->used;
            ap->used += (size_t)n + 1;
            continue;
        }
        if (n < 0) {
            return (int)n;
        }
        err = pack_add(ap, tmp, env);
        if (err < 0) {
            return err;
        }
    }
}

/* ইউজার স্ট্যাক ম্যাপ করে SysV ABI অনুযায়ী সাজানো:
 *   [উঁচু] স্ট্রিংগুলো … auxv, NULL, envp…, NULL, argv…, argc ← rsp (16-byte aligned) */
static int setup_stack_l(struct vmm_space *sp, const struct arg_pack *ap,
                         const struct elf_image *img, const char *path, uint64_t *rsp_out,
                         uint64_t *argv_va, uint64_t *envp_va, const struct cred *cr)
{
    uint64_t va, str_top = img->stack_top, sp_va, random_va, execfn_va;   /* ধাপ ৩৯ঝ: ASLR-এর মাথা */
    uint8_t rnd[16];
    uint64_t *words, init = USER_STACK_INITIAL;
    size_t nwords, k;
    int i, err = 0;

    {
        /* ধাপ ৪১ছ: বড় argument-এ শুরুর স্ট্যাক বড় (লেখা + তালিকা + ৩২ KiB প্রোগ্রামের জন্য); আগে সবসময় ৬৪ KiB */
        uint64_t need = ap->used + strlen(path) + 64 + ((uint64_t)ap->argc + (uint64_t)ap->envc + 32) * 8 + 32 * 1024;
        need = (need + VMM_PAGE_SIZE - 1) & ~(uint64_t)(VMM_PAGE_SIZE - 1);
        if (need > init) init = need;
    }
    for (va = img->stack_top - init; va < img->stack_top; va += VMM_PAGE_SIZE) {
        uint64_t phys = pmm_alloc_zeroed_page();
        if (!phys) {
            return -ENOMEM;
        }
        if (!vmm_map_page(sp, va, phys, VMM_USER | VMM_WRITE)) {
            pmm_free_page(phys);
            return -ENOMEM;
        }
    }

    /* ধাপ ৩৮ধ: AT_EXECFN-এর পথ আর AT_RANDOM-এর ১৬ বাইট (সবার ওপরে) */
    {
        size_t n = strlen(path) + 1;
        str_top -= n;
        execfn_va = str_top;
        err = space_write(sp, str_top, path, n);
        random_get(rnd, sizeof(rnd));
        str_top = (str_top - sizeof(rnd)) & ~15ULL;
        random_va = str_top;
        if (err == 0) err = space_write(sp, str_top, rnd, sizeof(rnd));
    }

    /* স্ট্রিং (envp আগে, তারপর argv — ক্রম গুরুত্বপূর্ণ নয়) */
    for (i = ap->envc - 1; i >= 0 && err == 0; i--) {
        size_t n = strlen(ap->envp[i]) + 1;
        str_top -= n;
        envp_va[i] = str_top;
        err = space_write(sp, str_top, ap->envp[i], n);
    }
    for (i = ap->argc - 1; i >= 0 && err == 0; i--) {
        size_t n = strlen(ap->argv[i]) + 1;
        str_top -= n;
        argv_va[i] = str_top;
        err = space_write(sp, str_top, ap->argv[i], n);
    }
    if (err < 0) {
        return err;
    }

    /* argc + argv + NULL + envp + NULL + auxv (৬ জোড়া; ধাপ ৩৮ধ: ১০ জোড়া; ধাপ ৪২as: ১৫ জোড়া) */
    nwords = 1 + (size_t)ap->argc + 1 + (size_t)ap->envc + 1 + 30;
    sp_va = ((str_top & ~15ULL) - nwords * 8) & ~15ULL;
    words = (uint64_t *)kmalloc(nwords * 8);
    if (!words) {
        return -ENOMEM;
    }
    k = 0;
    words[k++] = (uint64_t)ap->argc;
    for (i = 0; i < ap->argc; i++) words[k++] = argv_va[i];
    words[k++] = 0;
    for (i = 0; i < ap->envc; i++) words[k++] = envp_va[i];
    words[k++] = 0;
    words[k++] = AT_PAGESZ; words[k++] = VMM_PAGE_SIZE;
    words[k++] = AT_ENTRY;  words[k++] = img->prog_entry;     /* ৩৮ধ: interpreter থাকলেও প্রোগ্রামের */
    words[k++] = AT_PHDR;   words[k++] = img->phdr_vaddr;
    words[k++] = AT_PHENT;  words[k++] = 56;
    words[k++] = AT_PHNUM;  words[k++] = img->phnum;
    words[k++] = AT_BASE;   words[k++] = img->interp_base;    /* ধাপ ৩৮ধ */
    words[k++] = AT_FLAGS;  words[k++] = 0;
    words[k++] = AT_RANDOM; words[k++] = random_va;
    words[k++] = AT_EXECFN; words[k++] = execfn_va;
    /* ধাপ ৪২as: পরিচয় আর AT_SECURE (glib-এর g_check_setuid না পেলে প্রোগ্রাম থামায়)। rozOS-এ setuid বিটের exec নেই,
     * তাই AT_SECURE = 1 শুধু যদি প্রসেস আগেই আসল আর কার্যকর পরিচয় আলাদা নিয়ে exec করে */
    words[k++] = AT_UID;    words[k++] = cr ? cr->uid : 0;
    words[k++] = AT_EUID;   words[k++] = cr ? cr->euid : 0;
    words[k++] = AT_GID;    words[k++] = cr ? cr->gid : 0;
    words[k++] = AT_EGID;   words[k++] = cr ? cr->egid : 0;
    words[k++] = AT_SECURE; words[k++] = cr && (cr->uid != cr->euid || cr->gid != cr->egid);
    words[k++] = AT_NULL;   words[k++] = 0;
    err = space_write(sp, sp_va, words, nwords * 8);
    kfree(words);
    if (err < 0) {
        return err;
    }
    *rsp_out = sp_va;
    return 0;
}

/* ধাপ ৪১ছ: argv/envp-র ঠিকানার তালিকা kmalloc-এ (আগে স্ট্যাকে [PROC_ARG_MAX]) — যেকোনো ফেরার পথে মুক্ত */
static int setup_stack(struct vmm_space *sp, const struct arg_pack *ap,
                       const struct elf_image *img, const char *path, uint64_t *rsp_out, const struct cred *cr)
{
    uint64_t *va = (uint64_t *)kmalloc(((size_t)ap->argc + (size_t)ap->envc + 1) * sizeof(uint64_t));
    int r;
    if (!va) return -ENOMEM;
    r = setup_stack_l(sp, ap, img, path, rsp_out, va, va + ap->argc, cr);
    kfree(va);
    return r;
}

static void user_frame(struct interrupt_frame *f, uint64_t rip, uint64_t rsp)
{
    memset(f, 0, sizeof(*f));
    f->rip = rip;
    f->rsp = rsp;
    f->cs = GDT_USER_CODE_SEL;
    f->ss = GDT_USER_DATA_SEL;
    f->rflags = USER_RFLAGS;
    f->vector = 0x80;
}

/* নতুন ঠিকানা-স্থানে ELF আর স্ট্যাক — সফল হলে *space_out ও entry/rsp */
static int build_image(const char *path, const struct arg_pack *ap, struct vmm_space **space_out,
                       struct elf_image *img, uint64_t *rsp, const struct cred *cr)
{
    struct vmm_space *sp = vmm_create_space();
    int err;

    if (!sp) {
        return -ENOMEM;
    }
    {   /* ধাপ ৩৯ঝ: ASLR — প্রতিটা exec-এ নতুন জায়গা (noaslr-এ আগের স্থির ঠিকানা) */
        uint64_t stack_top = USER_STACK_TOP - aslr_off(ASLR_BIG_PAGES);
        uint64_t interp = USER_INTERP_BASE - aslr_off(ASLR_BIG_PAGES);
        uint64_t pie = USER_PIE_BASE + aslr_off(ASLR_BIG_PAGES);
        uint64_t mmapb = USER_MMAP_BASE + aslr_off(ASLR_BIG_PAGES);
        err = elf_load_at(sp, path, img, pie, interp, mmapb);
        if (err == 0) {
            img->brk_start += aslr_off(ASLR_BRK_PAGES);
            img->stack_top = stack_top;
            img->mmap_base = mmapb;
            img->brk_limit = interp;
        }
    }
    if (err == 0) {
        err = setup_stack(sp, ap, img, path, rsp, cr);
    }
    if (err < 0) {
        vmm_destroy_space(sp, 1);
        return err;
    }
    *space_out = sp;
    return 0;
}

/* ---------- spawn (কার্নেল থেকে) ---------- */

static int open_console_fds(void)
{
    int fd = vfs_open("/dev/console", O_RDWR);
    if (fd < 0) {
        return fd;
    }
    if (vfs_dup(fd) < 0 || vfs_dup(fd) < 0) {
        return -EMFILE;
    }
    return 0;
}

int proc_spawn(const char *path, const char *const *argv, int autoreap)
{
    struct arg_pack ap;
    struct process *p;
    struct thread *t;
    struct elf_image img;
    struct interrupt_frame f;
    uint64_t rsp;
    int err, i;

    memset(&ap, 0, sizeof(ap));
    if (!pack_alloc(&ap)) {
        return -ENOMEM;
    }
    err = 0;
    if (argv && argv[0]) {
        for (i = 0; argv[i] && err == 0; i++) {
            err = pack_add(&ap, argv[i], 0);
        }
    } else {
        err = pack_add(&ap, path, 0);
    }
    if (err == 0) err = pack_add(&ap, "PATH=/bin", 1);
    if (err == 0) err = pack_add(&ap, "HOME=/home", 1);
    if (err == 0) err = pack_add(&ap, "TERM=rozos", 1);

    p = err == 0 ? proc_alloc(base_name(path), 0) : NULL;
    if (err == 0 && !p) {
        err = -EAGAIN;
    }
    if (err == 0) {
        p->autoreap = autoreap;
        strncpy(p->exe, path, PROC_EXE_MAX - 1);   /* ধাপ ৪০প */
        p->fdt = vfs_fdtable_create();
        err = p->fdt ? build_image(path, &ap, &p->space, &img, &rsp, &p->cred) : -ENOMEM;
    }
    if (err == 0) {
        /* stdin/out/err নতুন প্রসেসের নিজের টেবিলে খুলতে হবে: VFS চলমান থ্রেডের
         * প্রসেস দেখে টেবিল বাছে, তাই কিছুক্ষণের জন্য এই থ্রেডকে নতুন প্রসেসের সাথে
         * যুক্ত করা হয় (এর মধ্যে থ্রেড বদল হলেও ক্ষতি নেই — কার্নেল-অর্ধেক সব
         * ঠিকানা-স্থানে একই) */
        struct thread *self = sched_current();
        struct process *saved = self->proc;
        self->proc = p;
        err = open_console_fds();
        self->proc = saved;
    }
    if (err == 0) {
        p->brk_start = p->brk_end = img.brk_start;
        p->stack_top = img.stack_top;            /* ধাপ ৩৯ঝ: ASLR */
        p->brk_limit = img.brk_limit;
        p->mmap_next = img.mmap_base;
        user_frame(&f, img.entry, rsp);
        t = sched_create_user_thread(p->name, p, &f, NULL);
        if (!t) {
            err = -ENOMEM;
        } else {
            p->thread = t;
            t->utid = p->pid;                    /* ধাপ ১৬খ-২ */
            p->nthreads = 1;
        }
    }
    kfree(ap.buf);
    if (err < 0) {
        if (p) {
            proc_free(p);
        }
        return err;
    }
    sched_start_thread(p->thread);
    return p->pid;
}

/* ---------- fork ---------- */

/* ---------- ধাপ ৩৭প: অগ্রাধিকার ----------
 * নাম দেখে: ডেস্কটপ (rozwm) আর Bluetooth-এর শব্দ (rozbtd) উঁচু, কম্পাইলার/make নিচু। অন্য প্রোগ্রাম আগে নাম দেখে বসানো
 * মান পেলে (যেমন rozwm থেকে খোলা অ্যাপ) আবার সাধারণ; হাতে দেওয়া (nice/setpriority) থাকে। */
static void proc_auto_nice(struct process *p)
{
    static const char *const high[] = { "rozwm", "rozbtd", NULL };
    static const char *const low[] = { "tcc", "cc", "gcc", "g++", "c++", "cpp", "cc1", "cc1plus", "lto1", "as", "ld",
                                       "collect2", "make", "x86_64-rozos-gcc", "x86_64-rozos-g++", NULL };
    int i;
    for (i = 0; high[i]; i++) if (!strcmp(p->name, high[i])) { p->nice = -5; p->nice_auto = 1; return; }
    for (i = 0; low[i]; i++) if (!strcmp(p->name, low[i])) { p->nice = 10; p->nice_auto = 1; return; }
    if (p->nice_auto) { p->nice = 0; p->nice_auto = 0; }
}

int proc_prio_class(const struct process *p)
{
    if (!p) return 0;                        /* কার্নেল থ্রেড (netd …) উঁচু */
    return p->nice < 0 ? 0 : p->nice == 0 ? 1 : 2;
}

int64_t proc_fork(struct interrupt_frame *frame)
{
    struct process *parent = proc_current(), *child;
    struct thread *t;
    struct interrupt_frame f;
    int ok, depth;

    if (!parent) {
        return -EPERM;
    }
    child = proc_alloc(parent->name, parent->pid);
    if (!child) {
        return -EAGAIN;
    }
    {
        uint64_t fl = spin_lock_irqsave(&parent->cwd_lock);   /* ধাপ ৩৪ঙ-৪ */
        strcpy(child->cwd, parent->cwd);
        spin_unlock_irqrestore(&parent->cwd_lock, fl);
    }
    child->pgid = parent->pgid;              /* ধাপ ১৪ */
    memcpy(child->exe, parent->exe, sizeof(child->exe));   /* ধাপ ৪০প: একই প্রোগ্রাম */
    child->fb_mapped = parent->fb_mapped;    /* ধাপ ৪২ধ */
    child->fb_flushes = parent->fb_flushes;  /* ধাপ ৪২aw */
    child->nice = parent->nice;              /* ধাপ ৩৭প: অগ্রাধিকার সন্তানও পায় */
    child->nice_auto = parent->nice_auto;
    child->sid = parent->sid;
    child->sigignore = parent->sigignore;
    proc_signal_fork(child, parent);         /* ধাপ ১৬খ-১: handler, mask */
    child->cred = parent->cred;              /* ধাপ ৪২ড: ইউজারের পরিচয় আর umask */
    seccomp_fork(child, parent);             /* ধাপ ৪০থ: সন্তান মা-র চেয়ে বেশি পারে না */
    child->space = vmm_create_space();
    child->fdt = vfs_fdtable_clone();
    kmutex_lock(&parent->mm_lock);           /* ধাপ ৩৪ঙ-৩খ: অন্য থ্রেড BKL ছাড়া munmap করতে পারে */
    child->brk_start = parent->brk_start;
    child->brk_end = parent->brk_end;
    child->mmap_next = parent->mmap_next;
    child->stack_top = parent->stack_top;    /* ধাপ ৩৯ঝ: একই ঠিকানা-স্থানের কপি — একই বিন্যাস */
    child->brk_limit = parent->brk_limit;
    /* ধাপ ৩৪ঙ-৬: এক থ্রেডের প্রসেসে copy-on-write (পেজ কপি নয়, লিখলে তখন); কয়েক থ্রেডে আগের মতো পুরো
     * কপি — অন্য থ্রেড তখন অন্য কোরে লিখতে পারে, তাই মা-র পেজ হঠাৎ শুধু-পড়া করা হয় না */
    ok = child->space && child->fdt && vmm_clone_shared(child->space, parent->space);
    /* ধাপ ৪১গ: পাতার আসল কাজটা BKL ছাড়া, শুধু মা-র mm_lock-এ (বড় প্রসেসে শত ms; আগে ততক্ষণ সারা OS আটকে থাকত)।
     * সন্তানের এখনো থ্রেড নেই, তাই কেউ তাকে চালায় না। mm_lock ছেড়ে তবেই আবার BKL (ক্রম BKL → mm_lock) */
    depth = sched_bkl_release();
    if (ok) ok = parent->nthreads <= 1 ? vmm_clone_user_cow(child->space, parent->space)
                                       : vmm_clone_user(child->space, parent->space);
    kmutex_unlock(&parent->mm_lock);
    sched_bkl_restore(depth);
    if (!ok) {
        proc_free(child);
        return -ENOMEM;
    }
    memcpy(&f, frame, sizeof(f));
    f.rax = 0;                                   /* সন্তানে fork() = 0 */
    sched_fpu_save_current();
    t = sched_create_user_thread(child->name, child, &f, sched_current()->fpu);
    if (!t) {
        proc_free(child);
        return -ENOMEM;
    }
    t->fs_base = sched_current()->fs_base;
    t->utid = child->pid;                        /* ধাপ ১৬খ-২: সন্তানে শুধু ডাকা থ্রেডটা */
    t->sigmask = sched_current()->sigmask;       /* ধাপ ৪০ঘ: POSIX — সন্তান ডাকা থ্রেডের mask পায় (অপেক্ষমাণ নয়) */
    t->altstack_sp = sched_current()->altstack_sp;   /* ধাপ ৪০জ: বিকল্প স্ট্যাক ডাকা থ্রেডের */
    t->altstack_size = sched_current()->altstack_size;
    child->nthreads = 1;
    child->thread = t;
    sched_start_thread(t);
    return child->pid;
}

/* ---------- ধাপ ১৬খ-২: থ্রেড ---------- */

static void mark_exit(struct thread *t, void *arg)
{
    if (t != (struct thread *)arg) {
        t->exit_req = 1;
        if (t->state == THREAD_BLOCKED || t->state == THREAD_SLEEPING) {
            t->state = THREAD_READY;             /* অপেক্ষা ভাঙুক (sched_should_abort) */
        }
    }
}

/* নিজে ছাড়া প্রসেসের বাকি সব থ্রেড শেষ করানো, শেষ না হওয়া পর্যন্ত অপেক্ষা */
static void kill_other_threads(struct process *p)
{
    struct thread *self = sched_current();
    while (p->nthreads > 1) {
        sched_for_each_proc_thread(p, mark_exit, self);
        sched_kick_aps();                        /* ধাপ ২০খ: অন্য কোরে ইউজার-মোডে চলা থ্রেড তাড়াতাড়ি দেখুক */
        sched_event();                           /* ধাপ ২০ঘ: কার্নেলে ঘুমন্ত থ্রেড exit_req দেখুক */
        sched_sleep_ms(1);
    }
}

/* CLONE_* (Linux) */
#define CLONE_VM             0x00000100
#define CLONE_FS             0x00000200
#define CLONE_FILES          0x00000400
#define CLONE_SIGHAND        0x00000800
#define CLONE_VFORK          0x00004000
#define CLONE_THREAD         0x00010000
#define CLONE_SYSVSEM        0x00040000
#define CLONE_SETTLS         0x00080000
#define CLONE_PARENT_SETTID  0x00100000
#define CLONE_CHILD_CLEARTID 0x00200000
#define CLONE_DETACHED       0x00400000
#define CLONE_CHILD_SETTID   0x01000000
#define CLONE_THREAD_NEED    (CLONE_VM | CLONE_SIGHAND | CLONE_THREAD)

/* clone: CLONE_THREAD হলে একই প্রসেসে নতুন থ্রেড (নিজের স্ট্যাক ও TLS নিয়ে); CLONE_VM ছাড়া
 * সাধারণ fork (SIGCHLD = 17 নিচের বাইটে) — অন্য মিশ্রণ এখনো নেই */
int64_t proc_clone(struct interrupt_frame *frame, uint64_t flags, uint64_t newsp,
                   uint64_t uptid, uint64_t uctid, uint64_t tls)
{
    struct process *p = proc_current();
    struct thread *t;
    struct interrupt_frame f;
    int tid;

    if (!p) return -EPERM;
    if (!(flags & CLONE_VM) && !(flags & (CLONE_THREAD | CLONE_SIGHAND))) {
        int64_t r = proc_fork(frame);            /* fork() বা vfork()-এর মতো ব্যবহার */
        if (r > 0 && (flags & CLONE_PARENT_SETTID) && uptid) {
            int32_t v = (int32_t)r;
            copy_to_user((void *)(uintptr_t)uptid, &v, sizeof(v));
        }
        return r;
    }
    if ((flags & CLONE_THREAD_NEED) != CLONE_THREAD_NEED || !(flags & CLONE_FILES)) {
        return -EINVAL;
    }
    if (!newsp || newsp >= VMM_USER_TOP || (tls && tls >= VMM_USER_TOP)) {
        return -EINVAL;
    }
    if (p->exiting) return -EAGAIN;
    tid = proc_alloc_tid();
    if ((flags & CLONE_PARENT_SETTID) && uptid) {
        int32_t v = tid;
        if (copy_to_user((void *)(uintptr_t)uptid, &v, sizeof(v)) < 0) return -EFAULT;
    }
    if ((flags & CLONE_CHILD_SETTID) && uctid) {
        int32_t v = tid;
        if (copy_to_user((void *)(uintptr_t)uctid, &v, sizeof(v)) < 0) return -EFAULT;
    }
    memcpy(&f, frame, sizeof(f));
    f.rax = 0;                                   /* নতুন থ্রেডে clone() = 0 */
    f.rsp = newsp;
    sched_fpu_save_current();
    t = sched_create_user_thread(p->name, p, &f, sched_current()->fpu);
    if (!t) return -ENOMEM;
    t->utid = tid;
    t->fs_base = (flags & CLONE_SETTLS) ? tls : sched_current()->fs_base;
    t->clear_child_tid = (flags & CLONE_CHILD_CLEARTID) ? uctid : 0;
    t->own_nice = sched_current()->own_nice;     /* ধাপ ৪১খ: নিজের nice নতুন থ্রেডও পায় (Linux-এর মতো) */
    t->nice = sched_current()->nice;
    t->sigmask = sched_current()->sigmask;       /* ধাপ ৪০ঘ: নতুন থ্রেড তৈরি-করা থ্রেডের mask পায় */
    {
        uint64_t fl = cpu_irq_save();
        p->nthreads++;
        cpu_irq_restore(fl);
    }
    sched_start_thread(t);
    return tid;
}

/* শুধু চলমান থ্রেডটা শেষ (pthread_exit, বা exit_group-এ বাকিরা); শেষ থ্রেড হলে প্রসেসও */
struct pick_arg { struct thread *self, *found; };

static void pick_other(struct thread *t, void *arg)
{
    struct pick_arg *a = (struct pick_arg *)arg;
    if (t != a->self && !a->found) a->found = t;
}

void proc_thread_exit(int code)
{
    struct thread *self = sched_current();
    struct process *p = self->proc;
    uint64_t fl;

    if (!p) sched_thread_exit();
    fl = cpu_irq_save();
    if (p->nthreads <= 1 && !(p->exiting && p->exiter != self)) {
        cpu_irq_restore(fl);
        proc_exit(code, 0);                      /* শেষ থ্রেড: পুরো প্রসেস */
    }
    cpu_irq_restore(fl);
    if (self->clear_child_tid && !p->exiting) {
        int32_t zero = 0;
        if (copy_to_user((void *)(uintptr_t)self->clear_child_tid, &zero, sizeof(zero)) == 0) {
            futex_wake_addr(p, self->clear_child_tid, 1);     /* pthread_join জাগে */
        }
    }
    fl = cpu_irq_save();
    p->nthreads--;
    if (p->thread == self) {
        struct pick_arg a;
        a.self = self;
        a.found = NULL;
        sched_for_each_proc_thread(p, pick_other, &a);
        p->thread = a.found;                     /* signal এখন এই থ্রেড পাবে */
    }
    if (p->wait_thread == self) p->wait_thread = NULL;
    self->proc = NULL;                           /* reaper যেন প্রসেসের struct না ছোঁয় */
    if (p->exiting && p->exiter) sched_wake(p->exiter);
    cpu_irq_restore(fl);
    sched_thread_exit();
}

/* ---------- execve ---------- */

int64_t proc_execve(struct interrupt_frame *frame, const char *path,
                    char *const *uargv, char *const *uenvp)
{
    struct process *p = proc_current();
    struct arg_pack ap;
    struct vmm_space *sp, *old;
    struct elf_image img;
    uint64_t rsp;
    int err;

    if (!p) {
        return -EPERM;
    }
    memset(&ap, 0, sizeof(ap));
    if (!pack_alloc(&ap)) {
        return -ENOMEM;
    }
    err = pack_from_user(&ap, uargv, 0);
    if (err == 0) err = pack_from_user(&ap, uenvp, 1);
    if (err == 0 && ap.argc == 0) err = pack_add(&ap, path, 0);
    if (err == 0) err = build_image(path, &ap, &sp, &img, &rsp, &p->cred);
    kfree(ap.buf);
    if (err < 0) {
        return err;                              /* পুরোনো প্রোগ্রাম অক্ষত থাকে (৪১জ: বাকি থ্রেডও) */
    }
    if (p->nthreads > 1) {
        /* ধাপ ১৬খ-২: POSIX — execve-তে বাকি থ্রেড শেষ, ডাকা থ্রেডই প্রসেসের থ্রেড।
         * ধাপ ৪১জ: নতুন প্রোগ্রাম পুরো লোড হওয়ার পরে (আগে ব্যর্থ execve-ও বাকি থ্রেড মেরে ফেলত)।
         * আরেক থ্রেড আগেই exit/execve শুরু করে থাকলে এই থ্রেড শুধু নিজে শেষ */
        if (p->exiting && p->exiter && p->exiter != sched_current()) {
            vmm_destroy_space_long(sp);
            proc_thread_exit(0);
        }
        p->exiting = 1;
        p->exiter = sched_current();
        kill_other_threads(p);
        p->exiting = 0;
        p->exiter = NULL;
        p->thread = sched_current();
        sched_current()->utid = p->pid;
        sched_current()->clear_child_tid = 0;
    }

    /* ফেরার পথ নেই: পুরোনো ঠিকানা-স্থান মুছে নতুনটা */
    old = p->space;
    p->space = sp;
    vmm_switch(sp);
    vmm_destroy_space_long(old);                 /* ধাপ ৪১গ */
    vfs_close_on_exec();                         /* ধাপ ৪০গ: FD_CLOEXEC চিহ্নিত fd বন্ধ (পুরোনো প্রোগ্রাম আর নেই) */
    fcache_sweep();                              /* ধাপ ৩৮প */
    shm_file_sweep();                            /* ধাপ ৪০জ: ফাইলের MAP_SHARED ম্যাপে লেখা ফাইলে */
    p->fb_flushes = 1;                           /* ধাপ ৪২aw: নতুন প্রোগ্রাম পর্দা ম্যাপ করেনি (করলে fbdev_map 0 করে) */
    p->brk_start = p->brk_end = img.brk_start;
    p->mmap_next = img.mmap_base;                /* ধাপ ৩৯ঝ: ASLR (আগে USER_MMAP_BASE) */
    p->stack_top = img.stack_top;
    p->brk_limit = img.brk_limit;
    memset(p->name, 0, sizeof(p->name));
    strncpy(p->name, base_name(path), PROC_NAME_MAX - 1);
    memset(p->exe, 0, sizeof(p->exe));          /* ধাপ ৪০প: ফায়ারওয়াল (লম্বা পথ কাটা পড়ে) */
    strncpy(p->exe, path, PROC_EXE_MAX - 1);
    p->cred.suid = p->cred.euid;             /* ধাপ ৪২ড: Linux-এর মতো — exec-এর পরে ছেড়ে দেওয়া পরিচয়ে ফেরা যায় না */
    p->cred.sgid = p->cred.egid;
    proc_auto_nice(p);                       /* ধাপ ৩৭প */
    memset(sched_current()->name, 0, SCHED_NAME_MAX);
    strncpy(sched_current()->name, p->name, SCHED_NAME_MAX - 1);

    user_frame(frame, img.entry, rsp);
    proc_signal_exec(p);                         /* ধাপ ১৬খ-১: ধরা signal ডিফল্টে ফেরে */
    ptrace_exec(p);                              /* ধাপ ৩৮ত: debugger-এর অধীনে — প্রথম নির্দেশের আগে থামা */
    sched_set_fs_base(0);
    sched_fpu_load(sched_fpu_initial_state());
    return 0;
}

/* ---------- exit / wait ---------- */

/* ধাপ ৩৪ঙ-২: sched_for_each_proc_thread থেকে (sched_lock ধরা — তাই sched_wake নয়, mark_exit-এর মতো সরাসরি) */
static void wake_wait4(struct thread *t, void *arg)
{
    (void)arg;
    if (t->in_wait4 && t->state == THREAD_BLOCKED) {
        t->state = THREAD_READY;
    }
}

/* ধাপ ৩৮ত: ptrace.c — সন্তান থামলে মা-র সব wait4-এর থ্রেড জাগানো */
void proc_wake_wait4_all(struct process *p)
{
    sched_for_each_proc_thread(p, wake_wait4, NULL);
}

void proc_exit(int code, int sig)
{
    struct process *p = proc_current(), *parent;
    int i;

    if (!p) {
        sched_thread_exit();
    }
    /* ধাপ ১৬খ-২: আরেকটা থ্রেড আগেই শেষ শুরু করেছে — এই থ্রেড শুধু নিজে শেষ */
    {
        uint64_t fl = cpu_irq_save();
        if (p->exiting && p->exiter && p->exiter != sched_current()) {
            cpu_irq_restore(fl);
            proc_thread_exit(code);
        }
        p->exiting = 1;
        p->exiter = sched_current();
        cpu_irq_restore(fl);
    }
    kill_other_threads(p);                       /* বাকি থ্রেড শেষ না হলে ঠিকানা-স্থান মোছা যায় না */
    p->thread = sched_current();
    /* সন্তানদের অনাথ করা */
    for (i = 0; i < PROC_MAX; i++) {
        struct process *c = procs[i];
        if (c && c->ppid == p->pid) {
            ptrace_parent_gone(c);               /* ধাপ ৩৮ত: debugger চলে গেল — ছেড়ে দেওয়া (বা EXITKILL) */
            c->ppid = 0;
            if (c->state == PROC_ZOMBIE && !c->thread) {
                proc_free(c);
            } else {
                c->autoreap = 1;
            }
        }
    }

    vfs_fdtable_destroy(p->fdt);
    p->fdt = NULL;
    vmm_switch(vmm_kernel_space());
    {
        /* ধাপ ৪১গ: ব্রাউজারের একটা ট্যাব শেষ হলে লাখখানেক পাতা ফেরে — BKL ছাড়া (আগে ততক্ষণ সবার শব্দ আর ছবি থামত) */
        struct vmm_space *sp = p->space;
        p->space = NULL;                         /* আগে: BKL ছাড়ার পরে আর কেউ এটা না দেখে */
        vmm_destroy_space_long(sp);
    }
    fcache_sweep();                              /* ধাপ ৩৮প: কেউ আর না দেখা ফাইলের পাতা মুক্ত */
    shm_file_sweep();                            /* ধাপ ৪০জ: মা wait4 থেকে ফেরার আগেই ফাইলে */
    fbdev_proc_exit(p->pid);             /* ধাপ ১৩: গ্রাফিক্স প্রোগ্রাম শেষ → টেক্সট কনসোল */
    hda_proc_exit(p->pid);               /* ধাপ ৩৯ঘ: তার শব্দ-stream (জমা শব্দ বাজা শেষে খালি) */

    p->exit_code = code & 0xFF;
    p->term_signal = sig;
    p->state = PROC_ZOMBIE;

    parent = p->ppid ? proc_find(p->ppid) : NULL;
    if (parent && parent->waiting && parent->nthreads > 1) {
        /* ধাপ ৩৪ঙ-২: কয়েকটা থ্রেড একসাথে wait-এ থাকতে পারে (আগে শুধু শেষজন জাগত — বাকিরা চিরকাল
         * আটকে থাকত; SMP-তে smpstress-এর fork পরীক্ষায় ধরা পড়ল) — সবাই জেগে নিজের সন্তান দেখে */
        sched_for_each_proc_thread(parent, wake_wait4, NULL);
    } else if (parent && parent->waiting && (parent->wait_thread || parent->thread)) {
        sched_wake(parent->wait_thread ? parent->wait_thread : parent->thread);   /* ধাপ ১৬খ-২ */
    }
    if (parent) {                                /* ধাপ ১৬খ-১: মা-কে SIGCHLD (ডিফল্টে উপেক্ষা) */
        proc_send_signal(parent, SIGCHLD, p->pid, sig ? 2 /* CLD_KILLED */ : 1 /* CLD_EXITED */,
                         sig ? sig : (code & 0xFF));
    }
    if (parent && (parent->sigact[SIGCHLD - 1].handler == 1 /* SIG_IGN */ ||
                   (parent->sigact[SIGCHLD - 1].flags & 2 /* SA_NOCLDWAIT */))) {
        /* ধাপ ৪১ঙ: মা সন্তানের ফল চায় না — zombie না রেখে সাথে সাথে মোছা (আগে জমত, ২৪০টার পরে fork আর চলত না) */
        p->autoreap = 1;
        p->ppid = 0;
    }
    if (p->kwaiter) {
        sched_wake(p->kwaiter);
    }
    if (!parent && !p->kwaiter) {
        p->autoreap = 1;                         /* কার্নেল থেকে চালানো, কেউ অপেক্ষায় নেই */
    }
    sched_thread_exit();
}

static int encode_status(const struct process *c)
{
    return c->term_signal ? W_SIGNALED(c->term_signal) : W_EXITCODE(c->exit_code);
}

int64_t proc_wait4(int pid, int *ustatus, int options)
{
    struct process *me = proc_current();

    if (!me) {
        return -ECHILD;
    }
    for (;;) {
        int i, found = 0;
        for (i = 0; i < PROC_MAX; i++) {
            struct process *c = procs[i];
            if (!c || c->ppid != me->pid || (pid > 0 && c->pid != pid)) {
                continue;
            }
            found = 1;
            {                                    /* ধাপ ৩৮ত: debugger-এর সন্তান থেমেছে (WIFSTOPPED) */
                int st;
                if (c->state != PROC_ZOMBIE && ptrace_wait_report(c, &st)) {
                    if (ustatus && copy_to_user(ustatus, &st, sizeof(st)) < 0) {
                        c->pt_reported = 0;
                        return -EFAULT;
                    }
                    return c->pid;
                }
            }
            if (c->state == PROC_ZOMBIE) {
                int status = encode_status(c), cpid = c->pid;
                if (ustatus && copy_to_user(ustatus, &status, sizeof(status)) < 0) {
                    return -EFAULT;
                }
                if (c->thread) {
                    c->autoreap = 1;             /* থ্রেড মোছার সময় struct যাবে */
                    c->ppid = 0;
                } else {
                    proc_free(c);
                }
                return cpid;
            }
        }
        if (!found) {
            return -ECHILD;
        }
        if (options & WNOHANG) {
            return 0;
        }
        if (proc_signal_pending(me)) {           /* ধাপ ১৬খ-১: যেকোনো signal-এ (SA_RESTART-এ আবার) */
            return -EINTR;
        }
        {
            uint64_t flags = cpu_irq_save();
            struct thread *cur = sched_current();
            me->waiting++;                       /* ধাপ ৩৪ঙ-২: গণনা — কয়েকটা থ্রেড একসাথে wait করতে পারে */
            me->wait_thread = cur;               /* ধাপ ১৬খ-২: কোন থ্রেড অপেক্ষায় (শেষজন) */
            cur->in_wait4 = 1;
            sched_block();
            cur->in_wait4 = 0;
            me->waiting--;
            if (me->wait_thread == cur) me->wait_thread = NULL;
            cpu_irq_restore(flags);
        }
    }
}

int proc_wait_kernel(int pid, int *status, uint64_t timeout_ms)
{
    struct process *p = proc_find(pid);
    uint64_t deadline = timeout_ms ? timer_uptime_ms() + timeout_ms : 0;

    if (!p || p->ppid != 0) {
        return -ECHILD;
    }
    p->autoreap = 0;
    p->kwaiter = sched_current();
    while (p->state != PROC_ZOMBIE) {
        if (deadline && timer_uptime_ms() >= deadline) {
            p->kwaiter = NULL;
            return -ETIMEDOUT;
        }
        if (deadline) {
            sched_sleep_ms(10);                  /* সময়সীমা দেখতে মাঝে মাঝে জাগা */
        } else {
            uint64_t flags = cpu_irq_save();
            if (p->state != PROC_ZOMBIE) {
                sched_block();
            }
            cpu_irq_restore(flags);
        }
    }
    if (status) {
        *status = encode_status(p);
    }
    p->kwaiter = NULL;
    if (p->thread) {
        p->autoreap = 1;
    } else {
        proc_free(p);
    }
    return pid;
}

int proc_kill(int pid, int sig)
{
    struct process *p = proc_find(pid);

    if (!p) {
        return -ESRCH;
    }
    if (p->state == PROC_ZOMBIE) {
        return 0;
    }
    if (sig == 0) {
        return 0;                                /* শুধু অস্তিত্ব যাচাই */
    }
    /* ধাপ ১৪: SIG_IGN করা signal উপেক্ষা (SIGKILL ছাড়া) */
    if (sig != SIGKILL && sig >= 1 && sig <= 64 && (p->sigignore & (1ULL << (sig - 1)))) {
        return 0;
    }
    /* ধাপ ১৬খ-১: আগে সরাসরি killed (= প্রসেস শেষ) বসত; এখন অপেক্ষমাণ signal হিসেবে —
     * handler থাকলে সেটা চলে, নইলে ডিফল্ট (শেষ বা উপেক্ষা), ঘুম থেকে তোলা আগের মতোই */
    {
        struct process *me = proc_current();
        return proc_send_signal(p, sig, me ? me->pid : 0, 0 /* SI_USER */, 0);
    }
}

/* ধাপ ৩৪ঙ-১: proc_kill_group যা ফেরত দিত (কেউ নেবে কিনা) — কিছু না বদলে, শুধু দেখা।
 * ইন্টারাপ্ট এটা দিয়ে এখনই ঠিক করে কী-টা ফেলবে কিনা; আসল পাঠানো kworker-এ */
int proc_group_would_take(int pgid, int sig)
{
    int i, n = 0;
    if (pgid <= 0) return 0;
    for (i = 0; i < PROC_MAX; i++) {
        struct process *p = procs[i];
        if (p && p->pgid == pgid && p->state != PROC_ZOMBIE &&
            !(sig != SIGKILL && sig >= 1 && sig <= 64 && (p->sigignore & (1ULL << (sig - 1))))) n++;
    }
    return n;
}

static int kill_group(int pgid, int sig, int check)
{
    int i, n = 0, denied = 0;
    if (pgid <= 0) return -EINVAL;
    for (i = 0; i < PROC_MAX; i++) {
        struct process *p = procs[i];
        if (p && p->pgid == pgid && p->state != PROC_ZOMBIE) {
            int ignored = sig != SIGKILL && sig >= 1 && sig <= 64 && (p->sigignore & (1ULL << (sig - 1)));
            if (check && !cred_may_touch(p)) {   /* ধাপ ৪২ঢ */
                denied = 1;
                continue;
            }
            proc_kill(p->pid, sig);
            if (!ignored) n++;
        }
    }
    return n ? n : denied ? -EPERM : -ESRCH;     /* কেউ পায়নি (সবাই উপেক্ষা করে বা কেউ নেই) */
}

int proc_kill_group(int pgid, int sig) { return kill_group(pgid, sig, 0); }         /* কার্নেল থেকে (Ctrl+C) */
int proc_kill_group_user(int pgid, int sig) { return kill_group(pgid, sig, 1); }    /* ধাপ ৪২ঢ: kill() থেকে */

/* ধাপ ৪২ণ: দলে এমন কেউ আছে যাকে এই প্রসেস signal দিতে পারে না? (টার্মিনালের সামনে আনার আগে) */
int proc_group_foreign(int pgid)
{
    int i;
    for (i = 0; i < PROC_MAX; i++) {
        struct process *p = procs[i];
        if (p && p->pgid == pgid && p->state != PROC_ZOMBIE && !cred_may_touch(p)) return 1;
    }
    return 0;
}

/* ---------- ইউজার-মোডের এক্সেপশন ---------- */

/* ধাপ ৩৪ঙ-৬: কার্নেল-মোডে ইউজারের COW পেজে লেখার ফল্ট (যেমন AP-র ap_copy_user, বা copy_to_user ছাড়া সরাসরি
 * লেখা) — ইন্টারাপ্ট চালু অবস্থায় হলে (কোনো spinlock ধরা নেই) কপি করে আবার চালানো। 1 = সামলানো গেল */
int proc_kernel_cow_fault(struct interrupt_frame *f)
{
    struct process *p = proc_current();
    uint64_t addr = cpu_read_cr2();
    int r;
    if (!p || !p->space || addr >= VMM_USER_TOP || !(f->rflags & 0x200)) {
        return 0;
    }
    if (!(f->error_code & 1)) {                  /* ধাপ ৪০ন: এখনো না-আসা পেজ */
        cpu_sti();
        r = lazy_fault_in(p, addr, (f->error_code & 2) != 0, 0);
        cpu_cli();
        return r == 1;
    }
    if ((f->error_code & 3) != 3) return 0;
    if (!vmm_cow_enabled()) return 0;
    kmutex_lock(&p->mm_lock);
    r = vmm_cow_break(p->space, addr);
    kmutex_unlock(&p->mm_lock);
    return r == 1;
}

int proc_user_fault(struct interrupt_frame *f)
{
    struct process *p = proc_current();
    int sig;

    if (!p) {
        return 0;
    }
    /* ধাপ ৩৪ঙ-৬: থাকা পেজে লেখার ফল্ট — copy-on-write হলে কপি করে আবার চালানো */
    if (f->vector == EXC_PAGE_FAULT && (f->error_code & 3) == 3) {
        uint64_t addr = cpu_read_cr2();          /* lock-এর অপেক্ষায় ঘুমালে CR2 বদলাতে পারে — আগে পড়া */
        int r;
        kmutex_lock(&p->mm_lock);
        r = vmm_cow_break(p->space, addr);
        kmutex_unlock(&p->mm_lock);
        if (r == 1) {
            return 1;
        }
        if (r < 0) {
            kprintf("[proc] pid %d (%s): no memory for a copy-on-write page\n", p->pid, p->name);
        }
    }
    if (f->vector == EXC_PAGE_FAULT && !(f->error_code & 1)) {
        uint64_t addr = cpu_read_cr2();
        /* স্ট্যাক বাড়ানো: rsp-এর একটু নিচে (push/call) পর্যন্ত গ্রহণযোগ্য */
        if (in_stack_area(p, addr) && addr + 65536 >= f->rsp && fault_in_stack(p, addr)) {
            return 1;
        }
    }
    switch (f->vector) {
    case EXC_BREAKPOINT:
    case EXC_DEBUG:
        /* ধাপ ৩৮ত: int3 / single-step → SIGTRAP (debugger থাকলে সেখানে থামে; না থাকলে Linux-এর মতো শেষ)।
         * আগে ইউজারের int3 #GP হয়ে SIGSEGV হতো (gate DPL 0) — এখন gate DPL 3 */
        ptrace_trap(p, f);
        return 1;
    case EXC_DIVIDE_ERROR:
    case EXC_X87_FP:
    case EXC_SIMD_FP:
        sig = SIGFPE;
        break;
    case EXC_INVALID_OPCODE:
        sig = SIGILL;
        break;
    default:
        sig = SIGSEGV;
        break;
    }
    /* ধাপ ১৬খ-১: প্রোগ্রামের নিজের handler থাকলে (যেমন SIGSEGV ধরে siglongjmp) সেটা চলবে */
    if (proc_signal_fault(p, sig, f->vector == EXC_PAGE_FAULT ? cpu_read_cr2() : f->rip)) {
        return 1;
    }
    /* ধাপ ৩৮দ: debugger-এর অধীনে — সাথে সাথে শেষ নয়: signal অপেক্ষমাণ (জোর করে), পৌঁছানোর মুখে থামে, debugger
     * crash-এর লাইন দেখায়; তারপর CONT-এ এই signal দিলে ডিফল্টে শেষ (Linux-এর মতো) */
    if (p->traced) {
        struct thread *ft = sched_current();     /* ধাপ ৪০ঘ: ফল্ট এই থ্রেডের */
        if (p->sigact[sig - 1].handler == 1 /* SIG_IGN */) p->sigact[sig - 1].handler = 0;
        ft->sigmask &= ~(1ULL << (sig - 1));
        ft->sigpending |= 1ULL << (sig - 1);
        ft->tsig_code[sig - 1] = 1;
        ft->tsig_sender[sig - 1] = 0;
        ft->fault_addr = f->vector == EXC_PAGE_FAULT ? cpu_read_cr2() : f->rip;
        return 1;
    }
    tty_set_color(TTY_COLOR_LIGHT_RED, TTY_COLOR_BLACK);
    kprintf("[proc] pid %d (%s): %s at rip 0x%llx", p->pid, p->name,
            exception_name(f->vector), (unsigned long long)f->rip);
    if (f->vector == EXC_PAGE_FAULT) {
        kprintf(", address 0x%llx", (unsigned long long)cpu_read_cr2());
    }
    kprintf(" - killed (signal %d)\n", sig);
    tty_set_color(TTY_COLOR_LIGHT_GREY, TTY_COLOR_BLACK);
    cpu_sti();
    proc_exit(0, sig);
    return 1;
}
