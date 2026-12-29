/* rozOS — মেমোরি syscall: brk, mmap, munmap, mprotect (Linux x86-64 ABI)
 *
 * ছোট চাওয়া (≤ 64 KiB) সাথে সাথে বরাদ্দ ও শূন্য; বড়গুলোর পেজ আসে প্রথম ছোঁয়ায় (ধাপ ৪০ন: demand paging, vmm.h)।
 * mmap: বেনামি (MAP_ANONYMOUS) বা ফাইলের private কপি (ফাইল থেকে পড়ে নেওয়া —
 * পরে লেখা ফাইলে ফেরত যায় না)।
 * ধাপ ১৩: MAP_SHARED — shm_open-এর fd (kernel/mm/shm.c), MAP_SHARED|MAP_ANONYMOUS
 * (fork-এর পর মা-সন্তান ভাগ করে), আর /dev/fb0 (ফ্রেমবাফার, fbdev.c)।
 * ধাপ ৪০জ: সাধারণ ফাইলের MAP_SHARED-ও (shm.c-র মাথায় নিয়ম), msync, memfd। ভাগ করা পেজ VMM_SHARED — আনম্যাপে মুক্ত হয় না। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/syscall.h>
#include <rozos/proc.h>
#include <rozos/vmm.h>
#include <rozos/pmm.h>
#include <rozos/vfs.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/shm.h>
#include <rozos/uaccess.h>
#include <rozos/fbdev.h>
#include <rozos/fcache.h>
#include <rozos/journal.h>                              /* ধাপ ৪১থ: fs_sync */
#include <rozos/block.h>


#define PROT_READ     0x1                       /* ধাপ ৪১ছ: PROT_NONE চেনার জন্য */
#define PROT_WRITE    0x2
#define PROT_EXEC     0x4
#define MAP_SHARED    0x01
#define MAP_PRIVATE   0x02
#define MAP_FIXED     0x10
#define MAP_ANONYMOUS 0x20

#define PAGE_UP(x)   (((x) + VMM_PAGE_SIZE - 1) & ~(VMM_PAGE_SIZE - 1))
#define PAGE_DOWN(x) ((x) & ~(VMM_PAGE_SIZE - 1))

static uint32_t prot_flags(uint64_t prot)
{
    uint32_t f = VMM_USER;
    if (prot & PROT_WRITE) f |= VMM_WRITE;
    if (prot & PROT_EXEC)  f |= VMM_EXEC;
    if (!(prot & (PROT_READ | PROT_WRITE | PROT_EXEC))) f |= VMM_NONE;   /* ধাপ ৪১ছ: PROT_NONE */
    return f;
}

static void unmap_range(struct process *p, uint64_t start, uint64_t end)
{
    vmm_unmap_range(p->space, start, end);       /* ধাপ ৪০দ: TLB মোছা দফায় দফায় */
}

/* [start, end) নতুন শূন্য পেজে ম্যাপ, এখনই; ব্যর্থ হলে যা ম্যাপ হয়েছিল ফেরত */
static int map_zero_now(struct process *p, uint64_t start, uint64_t end, uint32_t flags)
{
    uint64_t va;
    for (va = start; va < end; va += VMM_PAGE_SIZE) {
        uint64_t phys = pmm_alloc_zeroed_page();
        if (!phys || !vmm_map_page(p->space, va, phys, flags)) {
            if (phys) {
                pmm_free_page(phys);
            }
            unmap_range(p, start, va);
            return -ENOMEM;
        }
    }
    return 0;
}

/* ধাপ ৪০ন: একই, কিন্তু বড় হলে শুধু চিহ্ন। আগে malloc মেমোরি না থাকলে NULL পেত; সেটা রাখতে খালি মেমোরির চেয়ে
 * বড় চাওয়া এখানেই ফেরত, আর সব মিলিয়ে না-আসা পেজ মোট RAM-এর দেড় গুণের বেশি নয় (fork-এর চিহ্নও গোনা হয়,
 * তাই ঠিক সমান সীমা দিলে অনেক fork-এর পরে শুধু শুধু ENOMEM আসত)। */
#define LAZY_MIN_PAGES 16

static int map_zero_range(struct process *p, uint64_t start, uint64_t end, uint32_t flags)
{
    uint64_t n = (end - start) / VMM_PAGE_SIZE, all = pmm_total_pages();
    if (!vmm_lazy_enabled() || n <= LAZY_MIN_PAGES) return map_zero_now(p, start, end, flags);
    if (n > pmm_free_count() || vmm_lazy_zero_pending() + n > all + all / 2) return -ENOMEM;
    if (!vmm_lazy_set(p->space, start, n, flags, 0, 0)) {
        unmap_range(p, start, end);
        return -ENOMEM;
    }
    return 0;
}

static int64_t sys_brk(struct interrupt_frame *f, uint64_t addr, uint64_t a2, uint64_t a3,
                       uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    uint64_t old_top, new_top;
    (void)f; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;

    /* Linux-এর মতো: ব্যর্থ হলে পুরোনো brk ফেরত (ত্রুটি নয়) */
    if (addr < p->brk_start || addr >= p->brk_limit) {   /* ৩৮ধ: ld-rozos.so-র নিচে (৩৯ঝ: ASLR-এর জায়গা) */
        return (int64_t)p->brk_end;
    }
    old_top = PAGE_UP(p->brk_end);
    new_top = PAGE_UP(addr);
    if (new_top > old_top) {
        if (map_zero_range(p, old_top, new_top, VMM_USER | VMM_WRITE) < 0) {
            return (int64_t)p->brk_end;
        }
    } else if (new_top < old_top) {
        unmap_range(p, new_top, old_top);
    }
    p->brk_end = addr;
    return (int64_t)addr;
}

static int64_t sys_mmap(struct interrupt_frame *f, uint64_t addr, uint64_t len, uint64_t prot,
                        uint64_t flags, uint64_t fd, uint64_t off)
{
    struct process *p = proc_current();
    uint64_t size = PAGE_UP(len), start;
    uint32_t vf = prot_flags(prot);
    int err;
    (void)f;

    if (len == 0 || size < len || (off & (VMM_PAGE_SIZE - 1))) {
        return -EINVAL;
    }
    if (!(flags & (MAP_PRIVATE | MAP_SHARED))) {
        return -EINVAL;
    }
    if ((flags & MAP_SHARED) && !(flags & MAP_ANONYMOUS)) {
        /* ধাপ ১৩: shm বা /dev/fb0 — নিচে জায়গা ঠিক করে ম্যাপ */
        struct vnode *vn = vfs_fd_vnode((int)fd);
        struct shm_obj *o;
        int is_fb, acc = vfs_fd_flags((int)fd) & O_ACCMODE, is_file;
        if (!vn) return -EBADF;
        o = shm_from_vnode(vn);
        is_fb = !o && fbdev_is_vnode(vn);
        is_file = !o && !is_fb && vn->type == VNODE_FILE && vn->ops->read;   /* ধাপ ৪০জ */
        if (!o && !is_fb && !is_file) {
            vnode_unref(vn);
            return -ENODEV;
        }
        if (((prot & PROT_WRITE) && (acc == O_RDONLY || (is_file && !vn->ops->write))) || (!is_fb && acc == O_WRONLY)) {
            vnode_unref(vn);
            return -EACCES;
        }
        /* ধাপ ৪০জ: লেখার অধিকার নেই এমন ম্যাপ — পরে mprotect দিয়েও লেখা-যোগ্য নয় */
        if (acc == O_RDONLY || (is_file && !vn->ops->write)) vf |= VMM_NOWR;
        if (o && shm_seals(o) > 0 && (shm_seals(o) & (F_SEAL_WRITE | F_SEAL_FUTURE_WRITE))) {
            if (prot & PROT_WRITE) {
                vnode_unref(vn);
                return -EPERM;
            }
            vf |= VMM_NOWR;
        }
        if (flags & MAP_FIXED) {
            if ((addr & (VMM_PAGE_SIZE - 1)) || addr < USER_MIN_ADDR ||
                addr + size < addr || addr + size > p->stack_top - USER_STACK_MAX) {
                vnode_unref(vn);
                return -EINVAL;
            }
            start = addr;
            unmap_range(p, start, start + size);
        } else {
            if (p->mmap_next + size > (p->stack_top - USER_STACK_MAX - 0x100000ULL) || p->mmap_next + size < p->mmap_next) {
                vnode_unref(vn);
                return -ENOMEM;
            }
            start = p->mmap_next;
            p->mmap_next += size + VMM_PAGE_SIZE;
        }
        err = is_file ? shm_file_map(vn, p->space, start, off, size, vf)
                : o ? shm_map(o, p->space, start, off, size, vf)
                : fbdev_map(p->space, start, off, size, vf);
        vnode_unref(vn);
        return err < 0 ? err : (int64_t)start;
    }

    if (flags & MAP_FIXED) {
        if ((addr & (VMM_PAGE_SIZE - 1)) || addr < USER_MIN_ADDR ||
            addr + size < addr || addr + size > p->stack_top - USER_STACK_MAX) {
            return -EINVAL;
        }
        start = addr;
        unmap_range(p, start, start + size);
    } else {
        if (p->mmap_next + size > (p->stack_top - USER_STACK_MAX - 0x100000ULL) || p->mmap_next + size < p->mmap_next) {
            return -ENOMEM;
        }
        start = p->mmap_next;
        p->mmap_next += size + VMM_PAGE_SIZE;   /* মাঝে একটা ফাঁকা পেজ: overflow ধরা পড়ে */
    }

    if ((flags & MAP_SHARED) && (flags & MAP_ANONYMOUS)) {
        /* ধাপ ১৩: নামহীন ভাগ করা মেমোরি — fork-এর পর মা-সন্তান একই পেজ দেখে */
        struct shm_obj *o = shm_anon_create(size);
        if (!o) return -ENOMEM;
        err = shm_map(o, p->space, start, 0, size, vf);
        shm_anon_done(o);
        return err < 0 ? err : (int64_t)start;
    }

    /* ধাপ ৩৮প: ফাইলের শুধু-পড়া private ম্যাপ (লাইব্রেরির কোড) — সব প্রসেস একই পাতা (kernel/mm/fcache.c);
     * না চললে (COW বন্ধ, ফাইলের বাইরে, বিশেষ ফাইল …) আগের মতো পড়ে নেওয়া।
     * ধাপ ৪০ন: লেখা-যোগ্য বড় ম্যাপও (লিখলে সেই পাতার নিজের কপি); ছোটগুলো আগের মতো পড়ে নেওয়া */
    if (!(flags & MAP_ANONYMOUS) && (!(prot & PROT_WRITE) || (vmm_lazy_enabled() && size > 64 * VMM_PAGE_SIZE)) &&
        fcache_map((int)fd, p->space, start, off, len, vf) == 0) {
        return (int64_t)start;
    }

    err = (flags & MAP_ANONYMOUS) ? map_zero_range(p, start, start + size, vf)
                                  : map_zero_now(p, start, start + size, vf);   /* নিচে ফ্রেমে সরাসরি পড়া হয় */
    if (err < 0) {
        return err;
    }

    if (!(flags & MAP_ANONYMOUS)) {
        /* ফাইলের অংশ পড়ে নেওয়া — HHDM দিয়ে, যাতে PROT_READ-only হলেও লেখা যায় */
        uint64_t done = 0;
        int plain = 1;                           /* ধাপ ৪০জ: pread — আগে সবসময় seek+read ছিল, mmap ফাইলের অবস্থান সরিয়ে দিত */
        while (done < len) {
            /* ধাপ ৪১জ: কম বাইট এলে পরের টুকরো page-এর মাঝখান থেকে — page-এর শেষ পর্যন্তই পড়া
             * (আগে পুরো page ধরা হতো, pipe/socket-এ পরের ফ্রেমে লেখা হতে পারত) */
            uint64_t in_pg = done & (VMM_PAGE_SIZE - 1);
            uint64_t phys = vmm_virt_to_phys(p->space, start + done - in_pg) + in_pg;
            size_t chunk = (size_t)(len - done < VMM_PAGE_SIZE - in_pg ? len - done : VMM_PAGE_SIZE - in_pg);
            int64_t n = plain ? vfs_pread_file((int)fd, pmm_phys_to_virt(phys), chunk, off + done) : 0;
            if (n == VFS_PIO_NOTFILE) {          /* ডিভাইস: আগের পথ */
                plain = 0;
                if (vfs_seek((int)fd, (int64_t)off, SEEK_SET) < 0) {
                    unmap_range(p, start, start + size);
                    return -EBADF;
                }
            }
            if (!plain) n = vfs_read((int)fd, pmm_phys_to_virt(phys), chunk);
            if (n < 0) {
                unmap_range(p, start, start + size);
                return n;
            }
            if (n == 0) {
                break;                           /* ফাইলের শেষ — বাকিটা শূন্য */
            }
            done += (uint64_t)n;
        }
    }
    return (int64_t)start;
}

static int64_t sys_munmap(struct interrupt_frame *f, uint64_t addr, uint64_t len, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    uint64_t end = PAGE_UP(addr + len);
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;

    if ((addr & (VMM_PAGE_SIZE - 1)) || len == 0 || end < addr || end > VMM_USER_TOP) {
        return -EINVAL;
    }
    unmap_range(p, addr, end);
    fcache_sweep();                              /* ধাপ ৩৮প: কেউ আর না দেখা ফাইলের পাতা মুক্ত */
    return 0;
}

static int64_t sys_mprotect(struct interrupt_frame *f, uint64_t addr, uint64_t len, uint64_t prot,
                            uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    uint64_t va, end = PAGE_UP(addr + len);
    uint32_t vf = prot_flags(prot);
    int err = 0;
    (void)f; (void)a4; (void)a5; (void)a6;

    if ((addr & (VMM_PAGE_SIZE - 1)) || end < addr || end > VMM_USER_TOP) {
        return -EINVAL;
    }
    for (va = addr; va < end; va += VMM_PAGE_SIZE) {
        uint64_t phys;
        uint32_t old;
        if (!vmm_query(p->space, va, &phys, &old)) {
            if (vmm_lazy_protect(p->space, va, vf)) continue;    /* ধাপ ৪০ন: এখনো আসেনি — চিহ্নের অনুমতি */
            err = -ENOMEM;
            break;
        }
        if ((prot & PROT_WRITE) && (old & VMM_NOWR)) { err = -EACCES; break; }   /* ধাপ ৪০জ */
        /* ধাপ ১৩: ভাগ করা/ক্যাশের ধরন রাখা (shm, ফ্রেমবাফারের WC) */
        /* ধাপ ৩৪ঙ-৬: COW পেজ COW-ই থাকে (লেখার অনুমতি → VMM_COWW, PTE শুধু-পড়া) */
        vmm_remap_page_noflush(p->space, va, phys, vf | (old & (VMM_SHARED | VMM_WC | VMM_NOCACHE | VMM_COW | VMM_NOWR)));
    }
    vmm_flush_range(p->space, addr, va < end ? va : end);   /* ধাপ ৪০দ: পুরো অংশের জন্য একবার */
    return err;
}

/* ধাপ ৪০জ: msync — ফাইলের MAP_SHARED ম্যাপে লেখা ফাইলে পাঠানো। MS_SYNC: ডিস্কে পৌঁছানো পর্যন্ত; MS_ASYNC-ও
 * ফাইলে (block cache-এ) এখনই লেখে, শুধু ডিস্কের জন্য অপেক্ষা করে না। MS_INVALIDATE-এ করার কিছু নেই (সব এক পাতা)। */
#define MS_ASYNC      1
#define MS_INVALIDATE 2
#define MS_SYNC       4

static int64_t sys_msync(struct interrupt_frame *f, uint64_t addr, uint64_t len, uint64_t flags,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    uint64_t end = PAGE_UP(addr + len);
    int r;
    (void)f; (void)a4; (void)a5; (void)a6;
    if ((addr & (VMM_PAGE_SIZE - 1)) || (flags & ~(uint64_t)(MS_ASYNC | MS_INVALIDATE | MS_SYNC)) ||
        (flags & (MS_ASYNC | MS_SYNC)) == (MS_ASYNC | MS_SYNC)) return -EINVAL;
    if (end < addr || end > VMM_USER_TOP) return -ENOMEM;
    if (end == addr) return 0;
    kmutex_lock(&p->mm_lock);
    r = shm_msync(p->space, addr, end);
    kmutex_unlock(&p->mm_lock);
    if (flags & MS_SYNC) fs_sync(NULL);
    return r;
}

/* ---------- ধাপ ১৩: shm_open / shm_unlink / ftruncate ---------- */

static int64_t sys_shm_open(struct interrupt_frame *f, uint64_t uname, uint64_t flags, uint64_t mode,
                            uint64_t a4, uint64_t a5, uint64_t a6)
{
    char name[SHM_NAME_MAX + 2];
    (void)f; (void)mode; (void)a4; (void)a5; (void)a6;
    if (copy_string_from_user(name, (const char *)(uintptr_t)uname, sizeof(name)) < 0) return -EFAULT;
    return shm_open_fd(name, (int)flags);
}

static int64_t sys_shm_unlink(struct interrupt_frame *f, uint64_t uname, uint64_t a2, uint64_t a3,
                              uint64_t a4, uint64_t a5, uint64_t a6)
{
    char name[SHM_NAME_MAX + 2];
    (void)f; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    if (copy_string_from_user(name, (const char *)(uintptr_t)uname, sizeof(name)) < 0) return -EFAULT;
    return shm_unlink_name(name);
}

static int64_t sys_ftruncate(struct interrupt_frame *f, uint64_t fd, uint64_t size, uint64_t a3,
                             uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if ((int64_t)size < 0) return -EINVAL;
    return vfs_ftruncate((int)fd, size);
}

/* ধাপ ৩৪ঙ-৩খ: [start, end)-এ ভাগ করা পেজ (shm, MAP_SHARED, ফ্রেমবাফার) আছে কিনা — সেগুলো আনম্যাপে shm.c-র
 * hook চলে, যা এখনো BKL-এর ভরসায়। ঠিকানা ব্যবহারকারীর এলাকার বাইরে হলে না (আসল syscall-ই EINVAL দেবে)। */
static int range_has_shared(struct process *p, uint64_t start, uint64_t end)
{
    uint64_t va;
    if (start & (VMM_PAGE_SIZE - 1)) start &= ~(VMM_PAGE_SIZE - 1);
    if (end < start || end > VMM_USER_TOP) return 0;
    for (va = start; va < end; va += VMM_PAGE_SIZE) {
        uint32_t fl;
        if (vmm_query(p->space, va, NULL, &fl) && (fl & VMM_SHARED)) return 1;
    }
    return 0;
}

#define MM_BRK      0
#define MM_MMAP     1
#define MM_MUNMAP   2
#define MM_MPROTECT 3

/* mm_lock ধরা অবস্থায়: এই কাজে BKL লাগবে কিনা।
 * সরানো/কমানো (munmap, mprotect, MAP_FIXED, brk ছোট করা) কয়েক থ্রেডের প্রসেসে BKL-এ — অন্য থ্রেড BKL ধরে
 * কার্নেলে এই মেমরিতে সরাসরি লিখতে পারে (সব জায়গা এখনো ফল্ট-নিরাপদ কপি নয়), তার পায়ের নিচ থেকে পাতা
 * সরানো চলবে না। এক থ্রেডের প্রসেসে সে নিজেই এখানে, তাই BKL ছাড়া। বাড়ানো সবসময় BKL ছাড়া। */
static int mm_needs_bkl(int kind, struct process *p, uint64_t a1, uint64_t a2, uint64_t a4)
{
    int multi = p->nthreads > 1;
    switch (kind) {
    case MM_BRK:                                 /* ছোট হলে আনম্যাপ */
        if (!(a1 >= p->brk_start && a1 < p->brk_end && a1 < p->brk_limit)) return 0;   /* ৩৯ঝ */
        return multi || range_has_shared(p, PAGE_UP(a1), PAGE_UP(p->brk_end));
    case MM_MMAP:                                /* a2 = len, a4 = flags */
        if (!(a4 & MAP_ANONYMOUS) || (a4 & MAP_SHARED) || !(a4 & MAP_PRIVATE)) return 1;   /* ফাইল/shm/fb */
        if (!(a4 & MAP_FIXED)) return 0;
        return multi || (a1 + PAGE_UP(a2) >= a1 && range_has_shared(p, a1, a1 + PAGE_UP(a2)));
    default:                                     /* munmap/mprotect: a1 = addr, a2 = len */
        return multi || (a1 + a2 >= a1 && range_has_shared(p, a1, PAGE_UP(a1 + a2)));
    }
}

/* ধাপ ১৬খ-২: একই প্রসেসের থ্রেডরা যেন একসাথে ঠিকানা-স্থান না বদলায় (mmap_next, brk)
 * ধাপ ৩৪ঙ-৩খ: এই চারটা এখন BKL ছাড়া আসে (syscall.c) — শুধু mm_lock; ভাগ করা পেজ/ফাইল ছুঁলে আগে
 * BKL (ক্রম সবসময় BKL → mm_lock, তাই mm_lock ছেড়ে BKL নিয়ে আবার ধরা) */
#define MM_LOCKED(name, fn, kind)                                                             \
    static int64_t name(struct interrupt_frame *f, uint64_t a1, uint64_t a2, uint64_t a3,    \
                        uint64_t a4, uint64_t a5, uint64_t a6)                               \
    {                                                                                        \
        struct process *p = proc_current();                                                 \
        int64_t r;                                                                           \
        int took = 0;                                                                        \
        kmutex_lock(&p->mm_lock);                                                            \
        if (!sched_bkl_held() && mm_needs_bkl(kind, p, a1, a2, a4)) {                       \
            kmutex_unlock(&p->mm_lock);                                                      \
            sched_bkl_enter();                                                               \
            took = 1;                                                                        \
            kmutex_lock(&p->mm_lock);                                                        \
        }                                                                                    \
        r = fn(f, a1, a2, a3, a4, a5, a6);                                                   \
        kmutex_unlock(&p->mm_lock);                                                          \
        if (took) sched_bkl_exit();                                                          \
        shm_file_sweep();   /* ধাপ ৪০জ: শেষ ম্যাপ সরলে ফাইলে লেখা — mm_lock-এর বাইরে */      \
        return r;                                                                            \
    }
MM_LOCKED(locked_brk, sys_brk, MM_BRK)
MM_LOCKED(locked_mmap, sys_mmap, MM_MMAP)
MM_LOCKED(locked_munmap, sys_munmap, MM_MUNMAP)
MM_LOCKED(locked_mprotect, sys_mprotect, MM_MPROTECT)

void sys_mm_register(void)
{
    syscall_register(SYS_rozos_shm_open, sys_shm_open, "shm_open");     /* ধাপ ১৩ */
    syscall_register(SYS_rozos_shm_unlink, sys_shm_unlink, "shm_unlink");
    syscall_register(SYS_ftruncate, sys_ftruncate, "ftruncate");
    syscall_register(SYS_msync, sys_msync, "msync");                    /* ধাপ ৪০জ */
    syscall_register(SYS_brk, locked_brk, "brk");
    syscall_register(SYS_mmap, locked_mmap, "mmap");
    syscall_register(SYS_munmap, locked_munmap, "munmap");
    syscall_register(SYS_mprotect, locked_mprotect, "mprotect");
}
