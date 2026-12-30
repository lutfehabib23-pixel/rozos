/* rozOS — ফাইল-সংক্রান্ত syscall (Linux x86-64 ABI)
 *
 * ইউজারের বাফার সরাসরি VFS-এ দেওয়া হয় না: প্রথমে কার্নেলের বাউন্স-বাফারে
 * (সর্বোচ্চ 64 KiB করে) কপি, তারপর copy_to_user/copy_from_user — যাতে ভুল
 * ঠিকানা কার্নেলের ভেতরে page fault না ঘটায়। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/syscall.h>
#include <rozos/proc.h>
#include <rozos/clock.h>                     /* ধাপ ৪১ছ: utimensat-এর "এখন" */
#include <rozos/vfs.h>
#include <rozos/module.h>
#include <rozos/usb.h>
#include <rozos/journal.h>                              /* ধাপ ৪১থ: fs_sync */
#include <rozos/block.h>
#include <rozos/fat.h>
#include <rozos/printf.h>
#include <rozos/devfs.h>
#include <rozos/uaccess.h>
#include <rozos/heap.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/console.h>
#include <rozos/sched.h>
#include <rozos/fbdev.h>
#include <rozos/pty.h>
#include <rozos/ttyctl.h>
#include <rozos/timer.h>
#include <rozos/ext2.h>
#include <rozos/bootinfo.h>
#include <rozos/hda.h>
#include <rozos/shm.h>
#include <arch/x86_64/cpu.h>

#define IO_CHUNK (64 * 1024)

/* ধাপ ৩৬প: read/write-এর kernel বাফার — 4 KiB-এর বেশি হলে kmalloc বড় পথে যায় (pmm_alloc_contiguous:
 * প্রতিবার physical bitmap খোঁজা)। কয়েকটা 64 KiB বাফার জমিয়ে রেখে আবার ব্যবহার। */
#define IO_POOL 8
static uint8_t *io_pool[IO_POOL];
static int io_pool_n;
static spinlock_t io_pool_lock = SPINLOCK_INIT;

/* ধাপ ৪১ঠ: ডিস্কের ফাইলে ৬৪ KiB-র বড় read/write এক টুকরোয় ২৫৬ KiB পর্যন্ত (বড় কপিতে syscall-প্রতি কম lock)।
 * শুধু ফাইলে — tty/socket/dsp আগের ৬৪ KiB-ই পায়। বড় বাফার না পেলে আগের ৬৪ KiB (কখনো ENOMEM নয়)। */
#define IO_BIG (256 * 1024)
#define IO_BIG_POOL 4
static uint8_t *io_big[IO_BIG_POOL];
static int io_big_n;

static uint8_t *io_buf_get(int fd, uint64_t len, size_t *chunk)
{
    uint8_t *b = NULL;
    uint64_t fl;
    *chunk = IO_CHUNK;
    if (len > IO_CHUNK && vfs_fd_bdev(fd)) {
        fl = spin_lock_irqsave(&io_pool_lock);
        if (io_big_n) b = io_big[--io_big_n];
        spin_unlock_irqrestore(&io_pool_lock, fl);
        if (!b) b = (uint8_t *)kmalloc(IO_BIG);
        if (b) { *chunk = IO_BIG; return b; }
    }
    if (len < 2048) return (uint8_t *)kmalloc(len);    /* ছোট — heap-এর ছোট শ্রেণি, দ্রুত */
    fl = spin_lock_irqsave(&io_pool_lock);
    if (io_pool_n) b = io_pool[--io_pool_n];
    spin_unlock_irqrestore(&io_pool_lock, fl);
    return b ? b : (uint8_t *)kmalloc(IO_CHUNK);
}

static void io_buf_put(uint8_t *b, uint64_t len, size_t chunk)
{
    uint64_t fl;
    if (chunk == IO_BIG) {                       /* ধাপ ৪১ঠ */
        fl = spin_lock_irqsave(&io_pool_lock);
        if (io_big_n < IO_BIG_POOL) { io_big[io_big_n++] = b; b = NULL; }
        spin_unlock_irqrestore(&io_pool_lock, fl);
    } else if (len >= 2048) {
        fl = spin_lock_irqsave(&io_pool_lock);
        if (io_pool_n < IO_POOL) { io_pool[io_pool_n++] = b; b = NULL; }
        spin_unlock_irqrestore(&io_pool_lock, fl);
    }
    if (b) kfree(b);
}

/* Linux struct stat (x86-64, 144 বাইট) */
struct linux_stat {
    uint64_t st_dev;
    uint64_t st_ino;
    uint64_t st_nlink;
    uint32_t st_mode;
    uint32_t st_uid;
    uint32_t st_gid;
    uint32_t pad0;
    uint64_t st_rdev;
    int64_t  st_size;
    int64_t  st_blksize;
    int64_t  st_blocks;
    uint64_t st_atime, st_atime_nsec;
    uint64_t st_mtime, st_mtime_nsec;
    uint64_t st_ctime, st_ctime_nsec;
    int64_t  reserved[3];
};
typedef char linux_stat_size_check[(sizeof(struct linux_stat) == 144) ? 1 : -1];

#define S_IFCHR 0020000
#define S_IFSOCK 0140000
#define S_IFIFO 0010000
#define S_IFDIR 0040000
#define S_IFREG 0100000
#define S_IFLNK 0120000                         /* ধাপ ৪১ঞ */

#define DT_CHR 2
#define DT_LNK 10                               /* ধাপ ৪১ঞ */
#define DT_DIR 4
#define DT_REG 8

/* ধাপ ১২: rozOS-এর নিজস্ব — serial টার্মিনালের মাপ জিজ্ঞেস করে কনসোলের মাপ বসানো।
 * DETECT: হাতে (stty ROWS COLS) বসানো থাকলে সেটাই রাখে; DETECT_FORCE: সবসময় জিজ্ঞেস করে */
#define TIOCROZDETECT       0x54F0
#define TIOCROZDETECT_FORCE 0x54F1
#define TIOCROZSETFONT      0x54F2   /* ধাপ ১৩: struct rozos_font_req (setfont) */

struct rozos_font_req {
    uint32_t width, height;          /* পিক্সেল; width ≤ 16, height ≤ 32 */
    uint32_t flags;                  /* 1 = বুটের ফন্টে ফেরা (data লাগে না) */
    uint32_t pad;
    uint64_t data;                   /* 256 গ্লিফ, প্রতিটা height × ((width+7)/8) বাইট */
};

/* ধাপ ৭: কনসোলের মাপ। 0 = স্ক্রিনের মাপ (ফ্রেমবাফার/VGA), স্ক্রিন না থাকলে 80x24।
 * serial টার্মিনালের মাপ আলাদা হলে `stty <rows> <cols>` (TIOCSWINSZ) দিয়ে বদলানো যায়। */
static uint16_t console_rows, console_cols;
static int console_manual;               /* ধাপ ১২: stty ROWS COLS দিয়ে বসানো */

static int user_path(uint64_t upath, char *out)
{
    char tmp[VFS_PATH_MAX];
    int64_t n = copy_string_from_user(tmp, (const char *)(uintptr_t)upath, sizeof(tmp));
    if (n < 0) {
        return (int)n;
    }
    sched_current()->fs_user = 1;                /* ধাপ ৪২ঢ: এই syscall-এ ইউজারের অনুমতি দেখা হবে */
    return proc_abs_path(tmp, out, VFS_PATH_MAX);
}

/* ধাপ ১৬ক: read-এর ভেতরটা আলাদা (readv আর pread64-ও এটা ব্যবহার করে) */
static int64_t do_read(int fd, uint64_t ubuf, uint64_t len)
{
    uint8_t *kbuf;
    size_t chunk;                                /* ধাপ ৪১ঠ */
    int64_t total = 0;
    uint64_t len0 = len;                         /* ধাপ ৩৬প: io_buf_put-এর জন্য */

    if (len == 0) {
        return 0;
    }
    if (!user_range_ok(ubuf, len, 1)) {
        return -EFAULT;
    }
    kbuf = io_buf_get(fd, len, &chunk);                     /* ধাপ ৩৬প */
    if (!kbuf) {
        return -ENOMEM;
    }
    while (len > 0) {
        size_t n = len < chunk ? (size_t)len : chunk;
        int64_t r = vfs_read(fd, kbuf, n);
        if (r < 0) {
            if (total == 0) total = r;
            break;
        }
        if (r == 0) {
            break;
        }
        if (copy_to_user((void *)(uintptr_t)(ubuf + (uint64_t)total), kbuf, (size_t)r) < 0) {
            total = total ? total : -EFAULT;
            break;
        }
        total += r;
        len -= (uint64_t)r;
        if ((size_t)r < n) {
            break;                               /* ছোট পড়া (ডিভাইস বা ফাইলের শেষ) */
        }
        if (len > 0 && vfs_fd_is_stream(fd)) {
            break;                               /* ধাপ ৪১ঙ: pipe/socket-এ পুরো এক টুকরো পেলে আর অপেক্ষা নয় (আগে ৬৪ KB-র বেশি চাইলে আটকাত) */
        }
    }
    io_buf_put(kbuf, len0, chunk);
    return total;
}

static int64_t sys_read(struct interrupt_frame *f, uint64_t fd, uint64_t ubuf, uint64_t len,
                        uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a4; (void)a5; (void)a6;
    return do_read((int)fd, ubuf, len);
}

static int64_t do_write(int fd, uint64_t ubuf, uint64_t len)
{
    uint8_t *kbuf;
    size_t chunk;                                /* ধাপ ৪১ঠ */
    int64_t total = 0;
    uint64_t len0 = len;                         /* ধাপ ৩৬প: io_buf_put-এর জন্য */

    if (len == 0) {
        return 0;
    }
    if (!user_range_ok(ubuf, len, 0)) {
        return -EFAULT;
    }
    kbuf = io_buf_get(fd, len, &chunk);                     /* ধাপ ৩৬প */
    if (!kbuf) {
        return -ENOMEM;
    }
    while (len > 0) {
        size_t n = len < chunk ? (size_t)len : chunk;
        int64_t r;
        if (copy_from_user(kbuf, (const void *)(uintptr_t)(ubuf + (uint64_t)total), n) < 0) {   /* ধাপ ৩৪ঙ-৩: ফল্ট-নিরাপদ */
            if (total == 0) total = -EFAULT;
            break;
        }
        r = vfs_write(fd, kbuf, n);
        if (r < 0) {
            if (total == 0) total = r;
            break;
        }
        total += r;
        len -= (uint64_t)r;
        if ((size_t)r < n) {
            break;
        }
    }
    io_buf_put(kbuf, len0, chunk);
    return total;
}

static int64_t sys_write(struct interrupt_frame *f, uint64_t fd, uint64_t ubuf, uint64_t len,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a4; (void)a5; (void)a6;
    return do_write((int)fd, ubuf, len);
}

struct linux_iovec {
    uint64_t base;
    uint64_t len;
};

static int64_t sys_writev(struct interrupt_frame *f, uint64_t fd, uint64_t uiov, uint64_t cnt,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct linux_iovec iov;
    int64_t total = 0;
    uint64_t i;
    (void)f; (void)a4; (void)a5; (void)a6;

    if (cnt > 1024) {
        return -EINVAL;
    }
    for (i = 0; i < cnt; i++) {
        int64_t r;
        if (copy_from_user(&iov, (const void *)(uintptr_t)(uiov + i * sizeof(iov)), sizeof(iov)) < 0) {
            return total ? total : -EFAULT;
        }
        r = do_write((int)fd, iov.base, iov.len);
        if (r < 0) {
            return total ? total : r;
        }
        total += r;
        if ((uint64_t)r < iov.len) {
            break;
        }
    }
    return total;
}

/* ধাপ ১৬ক: readv — প্রতিটা iovec-এ পালা করে পড়া, ছোট পড়া হলে থামা */
static int64_t sys_readv(struct interrupt_frame *f, uint64_t fd, uint64_t uiov, uint64_t cnt,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct linux_iovec iov;
    int64_t total = 0;
    uint64_t i;
    (void)f; (void)a4; (void)a5; (void)a6;

    if (cnt > 1024) {
        return -EINVAL;
    }
    for (i = 0; i < cnt; i++) {
        int64_t r;
        if (copy_from_user(&iov, (const void *)(uintptr_t)(uiov + i * sizeof(iov)), sizeof(iov)) < 0) {
            return total ? total : -EFAULT;
        }
        r = do_read((int)fd, iov.base, iov.len);
        if (r < 0) {
            return total ? total : r;
        }
        total += r;
        if ((uint64_t)r < iov.len) {
            break;
        }
    }
    return total;
}

/* ধাপ ১৬ক: pread64/pwrite64 — অবস্থান সরিয়ে পড়া/লেখা, তারপর আগের অবস্থানে ফেরা
 * (ফাইলের offset বদলায় না; এক প্রসেসে থ্রেড নেই বলে এখন এটাই যথেষ্ট) */
/* ধাপ ৩৮গ: সাধারণ ফাইলে pread/pwrite — vfs_pread_file/vfs_pwrite_file, প্রতি টুকরোয় একবার vfs_lock (আগে চারবার)।
 * ফাইল না হলে (ডিভাইস ইত্যাদি) VFS_PIO_NOTFILE → নিচের আগের seek-পথ। */
static int64_t do_pio_file(int fd, uint64_t ubuf, uint64_t len, int64_t off, int writing)
{
    uint8_t *kbuf;
    size_t chunk;                                /* ধাপ ৪১ঠ */
    int64_t total = 0;
    uint64_t len0 = len;
    if (len == 0) {
        return VFS_PIO_NOTFILE;                  /* ০ বাইট: আগের পথ (ফাইল না হলে ESPIPE — আগের মতোই) */
    }
    if (!user_range_ok(ubuf, len, !writing)) {
        return -EFAULT;
    }
    kbuf = io_buf_get(fd, len, &chunk);
    if (!kbuf) {
        return -ENOMEM;
    }
    while (len > 0) {
        size_t n = len < chunk ? (size_t)len : chunk;
        int64_t r;
        if (writing && copy_from_user(kbuf, (const void *)(uintptr_t)(ubuf + (uint64_t)total), n) < 0) {
            if (total == 0) total = -EFAULT;
            break;
        }
        r = writing ? vfs_pwrite_file(fd, kbuf, n, (uint64_t)off + (uint64_t)total)
                    : vfs_pread_file(fd, kbuf, n, (uint64_t)off + (uint64_t)total);
        if (r < 0) {
            if (total == 0) total = r;           /* VFS_PIO_NOTFILE প্রথম টুকরোতেই আসে */
            break;
        }
        if (r == 0) {
            break;
        }
        if (!writing && copy_to_user((void *)(uintptr_t)(ubuf + (uint64_t)total), kbuf, (size_t)r) < 0) {
            total = total ? total : -EFAULT;
            break;
        }
        total += r;
        len -= (uint64_t)r;
        if ((size_t)r < n) {
            break;
        }
    }
    io_buf_put(kbuf, len0, chunk);
    return total;
}

static int64_t do_pio(int fd, uint64_t ubuf, uint64_t len, int64_t off, int writing)
{
    int64_t cur, r;
    if (off < 0) {
        return -EINVAL;
    }
    r = do_pio_file(fd, ubuf, len, off, writing);  /* ধাপ ৩৮গ: সাধারণ ফাইল — একবার lock */
    if (r != VFS_PIO_NOTFILE) {
        return r;
    }
    cur = vfs_seek(fd, 0, 1 /* SEEK_CUR */);
    if (cur < 0) {
        return cur == -EINVAL ? -ESPIPE : cur;
    }
    r = vfs_seek(fd, off, 0 /* SEEK_SET */);
    if (r < 0) {
        return r;
    }
    r = writing ? do_write(fd, ubuf, len) : do_read(fd, ubuf, len);
    vfs_seek(fd, cur, 0);
    return r;
}

static int64_t sys_pread64(struct interrupt_frame *f, uint64_t fd, uint64_t ubuf, uint64_t len,
                           uint64_t off, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a5; (void)a6;
    return do_pio((int)fd, ubuf, len, (int64_t)off, 0);
}

static int64_t sys_pwrite64(struct interrupt_frame *f, uint64_t fd, uint64_t ubuf, uint64_t len,
                            uint64_t off, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a5; (void)a6;
    return do_pio((int)fd, ubuf, len, (int64_t)off, 1);
}

/* ধাপ ১৬ক: fcntl — F_DUPFD, F_GETFD/SETFD, F_GETFL/SETFL, আর রেকর্ড-লক (F_GETLK/
 * SETLK/SETLKW: rozOS-এ একজনই লেখে বলে লক সবসময় পাওয়া যায় — sqlite ইত্যাদির জন্য) */
#define K_F_DUPFD   0
#define K_F_GETFD   1
#define K_F_SETFD   2
#define K_F_GETFL   3
#define K_F_SETFL   4
#define K_F_GETLK   5
#define K_F_SETLK   6
#define K_F_SETLKW  7
#define K_F_DUPFD_CLOEXEC 1030
#define K_F_ADD_SEALS 1033          /* ধাপ ৪০জ: memfd */
#define K_F_GET_SEALS 1034

static int64_t sys_fcntl(struct interrupt_frame *f, uint64_t fd, uint64_t cmd, uint64_t arg,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    int fl = vfs_fd_flags((int)fd);
    (void)f; (void)a4; (void)a5; (void)a6;
    if (fl < 0) {
        return fl;
    }
    switch ((int)cmd) {
    case K_F_DUPFD:
    case K_F_DUPFD_CLOEXEC:
        /* arg-এর সমান বা বড় সবচেয়ে ছোট খালি fd (ধাপ ৪০ছ: এক ধাপে, vfs_lock-এর ভেতরে) */
        return vfs_dup_from((int)fd, (int)arg, (int)cmd == K_F_DUPFD_CLOEXEC);
    case K_F_GETFD:
        return vfs_fd_get_cloexec((int)fd);         /* ধাপ ৪০গ: FD_CLOEXEC = 1 (আগে সবসময় 0) */
    case K_F_SETFD:
        return vfs_fd_set_cloexec((int)fd, (int)(arg & 1));   /* ধাপ ৪০গ: আগে উপেক্ষা */
    case K_F_GETFL:
        return fl;
    case K_F_SETFL:
        return vfs_fd_setfl((int)fd, (int)arg);     /* ধাপ ৩৬ঢ: আগে O_NONBLOCK/O_APPEND বদল উপেক্ষা হতো */
    case K_F_GETLK:
    case K_F_SETLK:
    case K_F_SETLKW: {
        /* ধাপ ৪১ছ: সত্যিকারের lock (আগে F_SETLK সবসময় ০, F_GETLK সবসময় "কেউ নেই") — Linux-এর struct flock (৩২ বাইট) */
        struct { int16_t type, whence; int32_t pad; int64_t start, len; int32_t pid, pad2; } kl;
        struct vfs_flock_req rq;
        int r;
        if (!arg || copy_from_user(&kl, (const void *)(uintptr_t)arg, sizeof(kl)) < 0) return -EFAULT;
        rq.type = kl.type; rq.whence = kl.whence; rq.start = kl.start; rq.len = kl.len; rq.pid = 0;
        r = vfs_posix_lock((int)fd, (int)cmd, &rq);
        if (r == 0 && cmd == K_F_GETLK) {
            kl.type = (int16_t)rq.type; kl.whence = (int16_t)rq.whence; kl.start = rq.start; kl.len = rq.len; kl.pid = rq.pid;
            if (copy_to_user((void *)(uintptr_t)arg, &kl, sizeof(kl)) < 0) return -EFAULT;
        }
        return r;
    }
    case K_F_ADD_SEALS:
    case K_F_GET_SEALS: {                           /* ধাপ ৪০জ */
        struct vnode *vn = vfs_fd_vnode((int)fd);
        struct shm_obj *o = shm_from_vnode(vn);
        int r = -EINVAL;
        if (o) {
            sched_bkl_enter();                      /* shm.c BKL-এর ভরসায়, fcntl BKL ছাড়া আসে */
            if ((int)cmd == K_F_GET_SEALS) r = shm_seals(o);
            else r = (fl & O_ACCMODE) == O_RDONLY ? -EPERM : shm_add_seals(o, (int)arg);
            sched_bkl_exit();
        }
        vnode_unref(vn);
        return r;
    }
    default:
        return -EINVAL;
    }
}

/* ধাপ ১৬ক: fsync/fdatasync — fd যাচাই। ধাপ ২৫খ: block layer এখন write-back, তাই
 * cache-এর জমা লেখাও ডিস্কে পাঠানো (সব ডিস্কের — সহজ ও নিরাপদ) */
static int64_t sys_fsync(struct interrupt_frame *f, uint64_t fd, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    int fl = vfs_fd_flags((int)fd);
    (void)f; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    if (fl < 0) return fl;
    {                                            /* ধাপ ৪০জ: MAP_SHARED ম্যাপে লেখা আগে ফাইলে */
        struct vnode *vn = vfs_fd_vnode((int)fd);
        int r = vn && vn->type == VNODE_FILE ? shm_file_sync(vn) : 0;
        vnode_unref(vn);
        /* ধাপ ৪১ঠ: শুধু এই ফাইলের ডিস্ক — ধীর পেনড্রাইভে কপি চললে NVMe-র fsync তার জন্য দাঁড়াবে না */
        if (fs_sync(vfs_fd_bdev((int)fd)) < 0 && !r) r = -EIO;
        {                                        /* ধাপ ৪১জ: হারানো লেখা — একবার -EIO */
            int w = vfs_fd_check_wberr((int)fd);
            if (!r) r = w;
        }
        return r;
    }
}

/* ধাপ ২৫খ: sync() — সব জমা লেখা ডিস্কে */
static int64_t sys_sync(struct interrupt_frame *f, uint64_t a1, uint64_t a2, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    shm_file_sync(NULL);                         /* ধাপ ৪০জ */
    fs_sync(NULL);
    return 0;
}

static int64_t sys_open(struct interrupt_frame *f, uint64_t upath, uint64_t flags, uint64_t mode,
                        uint64_t a4, uint64_t a5, uint64_t a6)
{
    char path[VFS_PATH_MAX];
    int err = user_path(upath, path);
    (void)f; (void)a4; (void)a5; (void)a6;
    if (err < 0) {
        return err;
    }
    /* O_NOCTTY, O_LARGEFILE ইত্যাদি উপেক্ষা; ধাপ ৪০গ: O_CLOEXEC মানা হয় (আগে উপেক্ষা);
     * ধাপ ৪০ঝ: নতুন ফাইলে mode (আগে উপেক্ষা — সব 0644) */
    {
        int fd = vfs_open_mode(path, (int)(flags & (O_ACCMODE | O_CREAT | O_EXCL | O_TRUNC | O_APPEND | O_DIRECTORY | O_CLOEXEC)),
                               (uint32_t)mode);
        /* ধাপ ৪১ঙ: O_NONBLOCK আগে ফেলে দেওয়া হতো (F_GETFL-এ ০) — এখন fcntl(F_SETFL)-এর মতোই বসে */
        if (fd >= 0 && (flags & O_NONBLOCK)) vfs_fd_setfl(fd, O_NONBLOCK | (int)(flags & O_APPEND));
        return fd;
    }
}

/* ধাপ ৪০ঝ: chmod, fchmod (fchmodat libc-তে পথ জুড়ে chmod) */
static int64_t sys_chmod(struct interrupt_frame *f, uint64_t upath, uint64_t mode, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    char path[VFS_PATH_MAX];
    int err = user_path(upath, path);
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (err < 0) return err;
    return vfs_chmod(path, (uint32_t)mode);
}

static int64_t sys_fchmod(struct interrupt_frame *f, uint64_t fd, uint64_t mode, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    return vfs_fchmod((int)fd, (uint32_t)mode);
}

/* ধাপ ৪২ড: chown, lchown (symlink-এর নিজের), fchown */
static int64_t do_access(uint64_t upath, uint64_t mode, int real)
{
    char path[VFS_PATH_MAX];
    int err = user_path(upath, path);
    if (mode > 7) return -EINVAL;
    return err < 0 ? err : vfs_access(path, (int)mode, real);
}

/* ধাপ ৪২ঢ: access — আগে libc শুধু stat করে দেখত। Linux-এর মতো আসল uid ধরে; faccessat2-এ AT_EACCESS (0x200) দিলে euid */
static int64_t sys_access(struct interrupt_frame *f, uint64_t upath, uint64_t mode, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    return do_access(upath, mode, 1);
}

static int64_t sys_faccessat2(struct interrupt_frame *f, uint64_t dirfd, uint64_t upath, uint64_t mode,
                              uint64_t flags, uint64_t a5, uint64_t a6)
{
    char first = 0;
    (void)f; (void)a5; (void)a6;
    if (copy_from_user(&first, (const void *)(uintptr_t)upath, 1) < 0) return -EFAULT;
    if (first != '/' && (int)dirfd != -100) return -EINVAL;   /* dirfd-এর সাপেক্ষে পথ libc জোড়ে */
    return do_access(upath, mode, !(flags & 0x200));
}

static int64_t do_chown(uint64_t upath, uint64_t uid, uint64_t gid, int follow)
{
    char path[VFS_PATH_MAX];
    int err = user_path(upath, path);
    return err < 0 ? err : vfs_chown(path, (uint32_t)uid, (uint32_t)gid, follow);
}

static int64_t sys_chown(struct interrupt_frame *f, uint64_t upath, uint64_t uid, uint64_t gid,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a4; (void)a5; (void)a6;
    return do_chown(upath, uid, gid, 1);
}

static int64_t sys_lchown(struct interrupt_frame *f, uint64_t upath, uint64_t uid, uint64_t gid,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a4; (void)a5; (void)a6;
    return do_chown(upath, uid, gid, 0);
}

static int64_t sys_fchown(struct interrupt_frame *f, uint64_t fd, uint64_t uid, uint64_t gid,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a4; (void)a5; (void)a6;
    return vfs_fchown((int)fd, (uint32_t)uid, (uint32_t)gid);
}

static int64_t sys_close(struct interrupt_frame *f, uint64_t fd, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return vfs_close((int)fd);
}

static int64_t sys_lseek(struct interrupt_frame *f, uint64_t fd, uint64_t off, uint64_t whence,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a4; (void)a5; (void)a6;
    return vfs_seek((int)fd, (int64_t)off, (int)whence);
}

static int64_t sys_dup(struct interrupt_frame *f, uint64_t fd, uint64_t a2, uint64_t a3,
                       uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return vfs_dup((int)fd);
}

static int64_t sys_dup2(struct interrupt_frame *f, uint64_t oldfd, uint64_t newfd, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    return vfs_dup2((int)oldfd, (int)newfd);
}

/* ---------- ধাপ ১৩: pipe, poll ---------- */

static int64_t sys_pipe2(struct interrupt_frame *f, uint64_t ufds, uint64_t flags, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    int fds[2], r;
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    r = vfs_pipe(fds);
    if (r < 0) return r;
    if (flags & O_CLOEXEC) {                        /* ধাপ ৪০গ: pipe2(O_CLOEXEC) */
        vfs_fd_set_cloexec(fds[0], 1);
        vfs_fd_set_cloexec(fds[1], 1);
    }
    if (flags & O_NONBLOCK) {                       /* ধাপ ৩৬ঢ: pipe2(O_NONBLOCK) */
        vfs_fd_setfl(fds[0], O_NONBLOCK);
        vfs_fd_setfl(fds[1], O_NONBLOCK);
    }
    if (copy_to_user((void *)(uintptr_t)ufds, fds, sizeof(fds)) < 0) {
        vfs_close(fds[0]);
        vfs_close(fds[1]);
        return -EFAULT;
    }
    return 0;
}

static int64_t sys_pipe(struct interrupt_frame *f, uint64_t ufds, uint64_t a2, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a2; (void)a6;
    return sys_pipe2(f, ufds, 0, a3, a4, a5, 0);
}

/* ধাপ ১৪ */
/* ---------- ধাপ ১৫ক: কার্নেল মডিউল ---------- */
static int64_t sys_init_module(struct interrupt_frame *f, uint64_t uimg, uint64_t len, uint64_t uname,
                               uint64_t a4, uint64_t a5, uint64_t a6)
{
    char name[32] = "", err[160] = "";
    void *img;
    int r;
    (void)f; (void)a4; (void)a5; (void)a6;
    if (!cred_is_root()) return -EPERM;          /* ধাপ ৪২ঢ */
    if (len == 0 || len > 16 * 1024 * 1024) return -EINVAL;
    if (uname && copy_string_from_user(name, (const char *)(uintptr_t)uname, sizeof(name)) < 0) return -EFAULT;
    img = kmalloc(len);
    if (!img) return -ENOMEM;
    if (copy_from_user(img, (const void *)(uintptr_t)uimg, len) < 0) { kfree(img); return -EFAULT; }
    r = module_load(img, len, name[0] ? name : NULL, err, sizeof(err));
    kfree(img);
    if (r < 0 && err[0]) kprintf("[module] %s: %s\n", name[0] ? name : "?", err);
    return r;
}

static int64_t sys_delete_module(struct interrupt_frame *f, uint64_t uname, uint64_t flags, uint64_t a3,
                                 uint64_t a4, uint64_t a5, uint64_t a6)
{
    char name[32];
    (void)f; (void)flags; (void)a3; (void)a4; (void)a5; (void)a6;
    if (!cred_is_root()) return -EPERM;          /* ধাপ ৪২ঢ */
    if (copy_string_from_user(name, (const char *)(uintptr_t)uname, sizeof(name)) < 0) return -EFAULT;
    return module_unload(name);
}

static int64_t sys_modlist(struct interrupt_frame *f, uint64_t ubuf, uint64_t len, uint64_t what,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    char *k;
    int64_t n;
    (void)f; (void)a4; (void)a5; (void)a6;
    if (len == 0) return 0;
    if (len > 65536) len = 65536;
    k = (char *)kmalloc(len);
    if (!k) return -ENOMEM;
    n = module_list(k, len, what == 1);
    if (copy_to_user((void *)(uintptr_t)ubuf, k, (size_t)n + 1) < 0) n = -EFAULT;
    kfree(k);
    return n;
}

/* ---------- ধাপ ১৫ক: mount / umount ---------- */
static int64_t sys_mount(struct interrupt_frame *f, uint64_t usrc, uint64_t utgt, uint64_t utype,
                         uint64_t flags, uint64_t a5, uint64_t a6)
{
    char src[64], tgt[VFS_PATH_MAX], type[16] = "auto";
    const char *dev, *fs;
    struct block_device *bd;
    int err;
    (void)f; (void)flags; (void)a5; (void)a6;
    if (!cred_is_root()) return -EPERM;          /* ধাপ ৪২ঢ */
    if (copy_string_from_user(src, (const char *)(uintptr_t)usrc, sizeof(src)) < 0) return -EFAULT;
    err = user_path(utgt, tgt);
    if (err < 0) return err;
    if (utype && copy_string_from_user(type, (const char *)(uintptr_t)utype, sizeof(type)) < 0) return -EFAULT;
    if (!strcmp(type, "tmpfs")) return vfs_mount(tgt, "tmpfs", NULL);
    dev = !strncmp(src, "/dev/", 5) ? src + 5 : src;
    bd = block_find(dev);
    if (!bd) return -ENODEV;
    fs = type;
    if (!strcmp(type, "auto") || !type[0]) {
        fs = fs_driver_for(bd);                  /* ধাপ ২৪গ: ntfs, exfat-ও */
        if (!fs) return -EINVAL;                 /* চেনা ফাইলসিস্টেম নেই */
    } else if (!strncmp(type, "vfat", 4) || !strncmp(type, "fat", 3)) {
        fs = "fat";
    }
    {
        size_t i;                                /* একই ডিভাইস দুবার নয় */
        for (i = 0; i < vfs_mount_count(); i++) {
            const struct mount *m = vfs_mount_at(i);
            if (m && !strcmp(m->source, dev)) return -EBUSY;
        }
    }
    {
        int r = vfs_mount(tgt, fs, dev);
        if (r == 0 && block_is_read_only(bd))
            kprintf("[mount] /dev/%s is read-only (a protected disk - boot option diskwrite allows writing)\n", dev);
        return r;
    }
}

static int64_t sys_umount2(struct interrupt_frame *f, uint64_t utgt, uint64_t flags, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    char tgt[VFS_PATH_MAX];
    int err = user_path(utgt, tgt);
    (void)f; (void)flags; (void)a3; (void)a4; (void)a5; (void)a6;
    if (!cred_is_root()) return -EPERM;          /* ধাপ ৪২ঢ */
    return err < 0 ? err : vfs_umount(tgt);
}

/* ================= ধাপ ১৯চ: statfs (137) — ডিস্কের মাপ/খালি জায়গা ================= */

struct linux_statfs {
    int64_t  f_type, f_bsize;
    uint64_t f_blocks, f_bfree, f_bavail, f_files, f_ffree;
    int32_t  f_fsid[2];
    int64_t  f_namelen, f_frsize, f_flags, f_spare[4];
};

static int64_t sys_statfs(struct interrupt_frame *f, uint64_t upath, uint64_t ubuf, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    char path[VFS_PATH_MAX];
    struct vfs_statfs sf;
    struct linux_statfs out;
    const char *fsname = "";
    size_t i, best = 0;
    int err = user_path(upath, path);
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (err < 0) return err;
    err = vfs_statfs(path, &sf);
    if (err < 0) return err;
    for (i = 0; i < vfs_mount_count(); i++) {          /* path যে mount-এ (সবচেয়ে লম্বা মিল) */
        const struct mount *m = vfs_mount_at(i);
        size_t l = strlen(m->path);
        if (l >= best && !strncmp(path, m->path, l) && (l == 1 || path[l] == '/' || path[l] == '\0')) {
            best = l;
            fsname = m->fs->name;
        }
    }
    memset(&out, 0, sizeof(out));
    out.f_type = !strcmp(fsname, "ext2") ? 0xEF53 : !strcmp(fsname, "fat") ? 0x4d44 :
                 !strcmp(fsname, "tmpfs") ? 0x01021994 : !strcmp(fsname, "devfs") ? 0x1373 :
                 !strcmp(fsname, "ntfs") ? 0x5346544e : !strcmp(fsname, "exfat") ? 0x2011BAB0 :   /* ২৪গ */
                 !strcmp(fsname, "iso9660") ? 0x9660 : 0;                                                 /* ৪১ল */
    out.f_bsize = out.f_frsize = (int64_t)sf.block_size;
    out.f_blocks = sf.total_blocks;
    out.f_bfree = out.f_bavail = sf.free_blocks;
    out.f_files = sf.total_inodes;
    out.f_ffree = sf.free_inodes;
    out.f_namelen = 255;
    out.f_flags = sf.read_only ? 1 : 0;                /* ST_RDONLY */
    return copy_to_user((void *)(uintptr_t)ubuf, &out, sizeof(out)) < 0 ? -EFAULT : 0;
}

static int64_t sys_mounts(struct interrupt_frame *f, uint64_t ubuf, uint64_t len, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    char *k;
    size_t i, o = 0;
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (len == 0) return 0;
    if (len > 16384) len = 16384;
    k = (char *)kzalloc(len);
    if (!k) return -ENOMEM;
    for (i = 0; i < vfs_mount_count() && o + 1 < len; i++) {
        const struct mount *m = vfs_mount_at(i);
        /* ধাপ ২৪ঘ: চতুর্থ ঘর = ধরন (nvme, sata, usb, cd (৪১ল), rozos-usb, ram), বাকিটা = ভলিউমের নাম
         * (আগের প্রোগ্রাম প্রথম তিনটা পড়ে — বদলায়নি) */
        const char *kind = "ram", *label = m->fs->label && m->root ? m->fs->label(m->root) : "";
        struct block_device *bd = m->source[0] ? block_find(m->source) : NULL;
        if (bd) {
            struct block_device *top = bd;
            while (top->parent) top = top->parent;
            kind = !strcmp(bd->part_label, "rozOS persist") ? "rozos-usb" : top->optical ? "cd" : top->removable ? "usb" :
                   !strncmp(top->name, "nvme", 4) ? "nvme" : !strncmp(top->name, "vd", 2) ? "virtio" : "sata";   /* ৪২ট */
        }
        o += (size_t)ksnprintf(k + o, len - o, "%s %s %s %s %s\n", m->source[0] ? m->source : "-", m->path,
                               m->fs->name, kind, label && label[0] ? label : "-");
    }
    if (o >= len) o = len - 1;
    if (copy_to_user((void *)(uintptr_t)ubuf, k, o + 1) < 0) o = (size_t)-EFAULT;
    kfree(k);
    return (int64_t)o;
}

/* ধাপ ২৪গ: ডিস্কে লেখা চালু/বন্ধ (Settings > Disks-এর সুইচ)। dev = ডিস্ক বা তার partition-এর
 * নাম; পুরো ডিস্কের read_only বদলায়, তারপর তার mount করা partition-গুলো umount করে আবার
 * mount (ফাইলসিস্টেম mount-এর সময় read_only দেখে)। "/" আর ফাইল খোলা থাকলে -EBUSY। */
/* ---------- ধাপ ৩০ক: rozos_diskctl(op, dev, buf, len) — rozinstall-এর জন্য ----------
 *   op 1 LIST   : buf-এ struct diskctl_info-র সারি (সব ডিস্ক আর partition); ফেরত = কয়টা
 *   op 2 RESCAN : dev (পুরো ডিস্ক)-এর partition table আবার পড়া; mount থাকলে -EBUSY
 *   op 3 MKEXT2 : dev (partition)-এ নতুন ext2 (কার্নেলের ext2_mkfs, persistence-এর একই কোড);
 *                 buf = লেবেল (≤১৬ অক্ষর)। dev বা তার ডিস্কের কিছু mount থাকলে না-ও হতে পারে
 *                 ধাপ ৪১ধ: len = 1 হলে সাথে ext3-এর journal
 *   op 4/5/6    : dev (mount করা ext2)-এর journal-এর অবস্থা / যোগ / সরানো (ধাপ ৪১ধ, fs/ext2.c)
 *   op 7        : dev (mount করা ext2)-কে partition-এর শেষ পর্যন্ত বড় করা (ধাপ ৪১ফ)
 *   op 8        : dev (CD/DVD) umount করে দরজা খোলা; ফাইল খোলা থাকলে -EBUSY (ধাপ ৪১ল)
 * libc-র struct rozos_diskinfo হুবহু এই বিন্যাস। */
struct diskctl_info {
    uint64_t sector_count, start_lba;
    uint32_t sector_size, part_number;
    int32_t  removable, read_only, offline, partitions, is_boot, rotation;   /* ধাপ ৩৮ঢ: rotation (আগে reserved) */
    uint8_t  disk_guid[16], part_guid[16];
    char     name[16], parent[16], table[8], part_type[24], part_label[40], model[48];
};
typedef char diskctl_info_size_check[(sizeof(struct diskctl_info) == 232) ? 1 : -1];

static void dc_copy(char *dst, size_t size, const char *src)
{
    size_t n = strlen(src);
    if (n >= size) n = size - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

/* dev (বা তার কোনো partition / পুরো ডিস্ক) কোথাও mount আছে কিনা */
static int dc_in_use(struct block_device *dev)
{
    struct block_device *top = dev;
    size_t i;
    while (top->parent) top = top->parent;
    for (i = 0; i < vfs_mount_count(); i++) {
        const struct mount *m = vfs_mount_at(i);
        struct block_device *s;
        if (!m || !m->active || !m->source[0]) continue;
        s = block_find(m->source);
        if (!s) continue;
        if (s == dev || s == top) return 1;           /* ঠিক এটা, বা পুরো ডিস্কটাই */
        if (!dev->parent) {                           /* পুরো ডিস্ক চাওয়া: এর যেকোনো partition */
            while (s->parent) s = s->parent;
            if (s == dev) return 1;
        }
    }
    return 0;
}

static int64_t sys_diskctl(struct interrupt_frame *f, uint64_t op, uint64_t udev, uint64_t ubuf,
                           uint64_t len, uint64_t a5, uint64_t a6)
{
    char name[32];
    struct block_device *bd = NULL, *top;
    (void)f; (void)a5; (void)a6;
    if (op == 1) {                                      /* LIST */
        static const uint8_t zero[16];
        const struct bootinfo *bi = bootinfo();
        const uint8_t *boot_guid = NULL;
        struct diskctl_info *k;
        size_t i, n = 0, max = (size_t)(len / sizeof(struct diskctl_info));
        for (i = 0; i < bi->module_count; i++)
            if (memcmp(bi->modules[i].gpt_disk_uuid, zero, 16)) { boot_guid = bi->modules[i].gpt_disk_uuid; break; }
        if (max > block_device_count()) max = block_device_count();
        if (max == 0) return (int64_t)block_device_count();
        k = (struct diskctl_info *)kzalloc(max * sizeof(*k));
        if (!k) return -ENOMEM;
        for (i = 0; i < block_device_count() && n < max; i++) {
            struct block_device *d = block_device_at(i);
            struct diskctl_info *o = &k[n++];
            top = d;
            while (top->parent) top = top->parent;
            o->sector_count = d->sector_count;
            o->start_lba = d->start_lba;
            o->sector_size = d->sector_size ? d->sector_size : top->sector_size;
            o->part_number = d->part_number;
            o->removable = top->removable;
            o->read_only = top->read_only;
            o->offline = d->offline || top->offline;
            o->partitions = (int32_t)d->partitions;
            o->is_boot = boot_guid && !memcmp(top->disk_guid, boot_guid, 16);
            o->rotation = (int32_t)top->rotation;
            memcpy(o->disk_guid, top->disk_guid, 16);
            memcpy(o->part_guid, d->part_guid, 16);
            dc_copy(o->name, sizeof(o->name), d->name);
            dc_copy(o->parent, sizeof(o->parent), d->parent ? d->parent->name : "");
            dc_copy(o->table, sizeof(o->table), d->table);
            dc_copy(o->part_type, sizeof(o->part_type), d->part_type);
            dc_copy(o->part_label, sizeof(o->part_label), d->part_label);
            dc_copy(o->model, sizeof(o->model), top->model);
        }
        if (copy_to_user((void *)(uintptr_t)ubuf, k, n * sizeof(*k)) < 0) { kfree(k); return -EFAULT; }
        kfree(k);
        return (int64_t)n;
    }
    if (!cred_is_root()) return -EPERM;                 /* ধাপ ৪২ঢ: তালিকা সবাই পায়, বদল শুধু root */
    if (copy_string_from_user(name, (const char *)(uintptr_t)udev, sizeof(name)) < 0) return -EFAULT;
    bd = block_find(!strncmp(name, "/dev/", 5) ? name + 5 : name);
    if (!bd) return -ENODEV;
    top = bd;
    while (top->parent) top = top->parent;
    if (bd->offline || top->offline) return -ENODEV;
    if (op == 2) {                                      /* RESCAN */
        if (bd->parent) return -EINVAL;
        return partition_rescan(bd);
    }
    if (op == 3) {                                      /* MKEXT2 */
        char label[17];
        memset(label, 0, sizeof(label));
        if (!bd->parent) return -EINVAL;                /* শুধু partition-এ (ডিস্ক ভুল করে মুছে না) */
        if (top->read_only) return -EROFS;
        if (dc_in_use(bd)) return -EBUSY;
        if (ubuf && copy_string_from_user(label, (const char *)(uintptr_t)ubuf, sizeof(label)) < 0) return -EFAULT;
        if (len == 1) return ext2_mkfs_journal(bd, label);   /* ধাপ ৪১ধ */
        return ext2_mkfs(bd, label, NULL);
    }
    if (op == 4) return ext2_journal_status(bd);        /* ধাপ ৪১ধ */
    if (op == 5) return ext2_journal_add(bd);
    if (op == 6) return ext2_journal_remove(bd);
    if (op == 7) return ext2_grow(bd);                  /* ধাপ ৪১ফ */
    if (op == 8) {                                      /* ধাপ ৪১ল: EJECT — CD/DVD */
        size_t i;
        if (!top->optical) return -EINVAL;
        for (i = 0; i < vfs_mount_count(); i++) {
            const struct mount *m = vfs_mount_at(i);
            char path[VFS_PATH_MAX];
            int err;
            if (!m || !m->active || strcmp(m->source, top->name)) continue;
            strncpy(path, m->path, sizeof(path) - 1);
            path[sizeof(path) - 1] = '\0';
            if ((err = vfs_umount(path)) < 0) return err;   /* -EBUSY: ফাইল খোলা */
        }
        return usb_optical_eject(top);
    }
    return -EINVAL;
}

static int64_t sys_diskwrite(struct interrupt_frame *f, uint64_t udev, uint64_t on, uint64_t a3,
                             uint64_t a4, uint64_t a5, uint64_t a6)
{
    char name[32];
    struct block_device *bd, *top;
    struct { char path[VFS_PATH_MAX]; char fs[16]; char src[24]; } *list;
    size_t i, n = 0;
    int err = 0, old;
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (!cred_is_root()) return -EPERM;          /* ধাপ ৪২ঢ */
    if (copy_string_from_user(name, (const char *)(uintptr_t)udev, sizeof(name)) < 0) return -EFAULT;
    bd = block_find(!strncmp(name, "/dev/", 5) ? name + 5 : name);
    if (!bd) return -ENODEV;
    top = bd;
    while (top->parent) top = top->parent;
    if (top->optical) return -EROFS;             /* ধাপ ৪১ল: CD/DVD-তে লেখা যায় না */
    list = kzalloc(sizeof(*list) * 16);
    if (!list) return -ENOMEM;
    for (i = 0; i < vfs_mount_count() && n < 16; i++) {
        const struct mount *m = vfs_mount_at(i);
        struct block_device *s;
        if (!m || !m->active || !m->source[0]) continue;
        s = block_find(m->source);
        if (!s) continue;
        while (s->parent) s = s->parent;
        if (s != top) continue;
        if (!strcmp(m->path, "/")) { kfree(list); return -EBUSY; }
        strncpy(list[n].path, m->path, VFS_PATH_MAX - 1);
        strncpy(list[n].fs, m->fs->name, 15);
        strncpy(list[n].src, m->source, 23);
        n++;
    }
    for (i = 0; i < n; i++) {                        /* আগে সব umount (খোলা ফাইল থাকলে থামা) */
        err = vfs_umount(list[i].path);
        if (err < 0) {
            size_t k;
            for (k = 0; k < i; k++) vfs_mount(list[k].path, list[k].fs, list[k].src);
            kfree(list);
            return err;
        }
    }
    old = top->read_only;
    top->read_only = on ? 0 : 1;
    block_sync(top);
    for (i = 0; i < n; i++) {
        int e = vfs_mount(list[i].path, list[i].fs, list[i].src);
        if (e < 0) err = e;
    }
    kprintf("[disk] /dev/%s is now %s%s\n", top->name, top->read_only ? "read-only" : "writable",
            old == top->read_only ? " (no change)" : "");
    kfree(list);
    return err;
}

/* ধাপ ১৫খ: lsusb */
static int64_t sys_usblist(struct interrupt_frame *f, uint64_t ubuf, uint64_t len, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    char *k;
    int64_t n;
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (len == 0) return 0;
    if (len > 16384) len = 16384;
    k = (char *)kzalloc(len);
    if (!k) return -ENOMEM;
    n = usb_list(k, len);
    if (copy_to_user((void *)(uintptr_t)ubuf, k, (size_t)n + 1) < 0) n = -EFAULT;
    kfree(k);
    return n;
}

static int64_t sys_openpty(struct interrupt_frame *f, uint64_t ufds, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    int fds[2], r;
    (void)f; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    r = pty_open(fds);
    if (r < 0) return r;
    if (copy_to_user((void *)(uintptr_t)ufds, fds, sizeof(fds)) < 0) {
        vfs_close(fds[0]);
        vfs_close(fds[1]);
        return -EFAULT;
    }
    return 0;
}

struct k_pollfd {
    int32_t fd;
    int16_t events, revents;
};

#define POLL_MAX_FDS 1024     /* ধাপ ৪০থ: আগে 256 */

/* poll(fds, nfds, timeout_ms): timeout < 0 = চিরকাল, 0 = শুধু দেখা।
 * অপেক্ষা sched_relax() দিয়ে (devfs/pipe-এর মতো), প্রতিবার সব fd আবার দেখা। */
/* ধাপ ১৬ক: poll-এর অপেক্ষার অংশ আলাদা (select-ও ব্যবহার করে) — ফেরত তৈরি fd-এর
 * সংখ্যা বা -EINTR; k[i].revents ভরে দেয় */
static int poll_wait(struct k_pollfd *k, size_t nfds, int64_t tmo)
{
    uint64_t end = 0;
    int ready;
    size_t i;
    if (tmo > 0) end = timer_uptime_ms() + (uint64_t)tmo;
    for (;;) {
        /* ধাপ ৪১খ: শুধু এই fd-গুলোর ঘটনায় জাগা (sched.h)। চাবি আর গণনা fd দেখার আগে নেওয়া — মাঝের ঘটনা হারায় না */
        struct ev_set keys = EV_SET_INIT;
        uint64_t seen;
        if (tmo != 0) for (i = 0; i < nfds; i++) if (k[i].fd >= 0) vfs_poll_key(k[i].fd, &keys);
        seen = sched_event_seen(&keys);
        ready = 0;
        for (i = 0; i < nfds; i++) {
            int ev, want;
            k[i].revents = 0;
            if (k[i].fd < 0) continue;
            want = (uint16_t)k[i].events | VFS_POLLERR | VFS_POLLHUP | VFS_POLLNVAL;
            ev = vfs_poll_fd(k[i].fd, k[i].events);
            k[i].revents = (int16_t)(ev & want);
            if (k[i].revents) ready++;
        }
        if (ready || tmo == 0 || (tmo > 0 && timer_uptime_ms() >= end)) break;
        cpu_cli();
        if (sched_should_abort()) {
            cpu_sti();
            return -EINTR;
        }
        /* ধাপ ২০ঘ: ঘটনা পর্যন্ত ঘুম; সময়সীমা কাছে থাকলে ঠিক তখন জাগা */
        {
            uint64_t wait = keys.any ? SCHED_RELAX_MS : VFS_KEYED_WAIT_MS, now = timer_uptime_ms();
            if (tmo > 0 && end > now && end - now < wait) wait = end - now;
            sched_wait_event_key(&keys, seen, wait);     /* IF = 1 করে ফেরে */
        }
    }
    return ready;
}

static int64_t sys_poll(struct interrupt_frame *f, uint64_t ufds, uint64_t nfds, uint64_t timeout,
                        uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct k_pollfd *k;
    int64_t tmo = (int64_t)(int32_t)timeout;
    int ready;
    size_t bytes;
    (void)f; (void)a4; (void)a5; (void)a6;
    if (nfds > POLL_MAX_FDS) return -EINVAL;
    bytes = nfds * sizeof(*k);
    k = (struct k_pollfd *)kmalloc(bytes ? bytes : 1);
    if (!k) return -ENOMEM;
    if (bytes && copy_from_user(k, (const void *)(uintptr_t)ufds, bytes) < 0) {
        kfree(k);
        return -EFAULT;
    }
    ready = poll_wait(k, nfds, tmo);
    if (ready < 0) {
        kfree(k);
        return ready;
    }
    if (bytes && copy_to_user((void *)(uintptr_t)ufds, k, bytes) < 0) {
        kfree(k);
        return -EFAULT;
    }
    kfree(k);
    return ready;
}

/* ---------- ধাপ ৪০জ: eventfd, epoll, memfd_create ---------- */

static int64_t sys_eventfd2(struct interrupt_frame *f, uint64_t init, uint64_t flags, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if ((uint32_t)flags & ~(uint32_t)(1 | O_NONBLOCK | O_CLOEXEC)) return -EINVAL;
    return eventfd_create_fd((uint32_t)init, (int)flags);
}

static int64_t sys_eventfd(struct interrupt_frame *f, uint64_t init, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a2;
    return sys_eventfd2(f, init, 0, a3, a4, a5, a6);
}

static int64_t sys_epoll_create1(struct interrupt_frame *f, uint64_t flags, uint64_t a2, uint64_t a3,
                                 uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    if ((uint32_t)flags & ~(uint32_t)O_CLOEXEC) return -EINVAL;
    return epoll_create_fd((int)flags);
}

static int64_t sys_epoll_create(struct interrupt_frame *f, uint64_t size, uint64_t a2, uint64_t a3,
                                uint64_t a4, uint64_t a5, uint64_t a6)
{
    if ((int32_t)size <= 0) return -EINVAL;
    return sys_epoll_create1(f, 0, a2, a3, a4, a5, a6);
}

static int64_t sys_epoll_ctl(struct interrupt_frame *f, uint64_t epfd, uint64_t op, uint64_t fd, uint64_t uev,
                             uint64_t a5, uint64_t a6)
{
    struct epoll_ev ev = { 0, { 0, 0 } };
    (void)f; (void)a5; (void)a6;
    if ((int)op != 2 /* DEL */ && copy_from_user(&ev, (const void *)(uintptr_t)uev, sizeof(ev)) < 0) return -EFAULT;
    return epoll_ctl_fd((int)epfd, (int)op, (int)fd, &ev);
}

#define EPOLL_BATCH 256              /* এক ডাকে সর্বোচ্চ (বাকিরা পরের ডাকে) */

static int64_t sys_epoll_wait(struct interrupt_frame *f, uint64_t epfd, uint64_t uev, uint64_t max, uint64_t tmo,
                              uint64_t a5, uint64_t a6)
{
    struct epoll_ev *k;
    int n = (int)max, r;
    (void)f; (void)a5; (void)a6;
    if (n <= 0) return -EINVAL;
    if (n > EPOLL_BATCH) n = EPOLL_BATCH;
    if (!user_range_ok(uev, (size_t)n * sizeof(*k), 1)) return -EFAULT;
    k = (struct epoll_ev *)kmalloc((size_t)n * sizeof(*k));
    if (!k) return -ENOMEM;
    r = epoll_wait_fd((int)epfd, k, n, (int64_t)(int32_t)tmo);
    if (r > 0 && copy_to_user((void *)(uintptr_t)uev, k, (size_t)r * sizeof(*k)) < 0) r = -EFAULT;
    kfree(k);
    return r;
}

/* অপেক্ষার সময়টুকু অন্য signal mask (sigsuspend-এর নিয়মে: EINTR হলে ফেরার মুখে handler চলে, তারপর আগের mask) */
static int64_t sys_epoll_pwait(struct interrupt_frame *f, uint64_t epfd, uint64_t uev, uint64_t max, uint64_t tmo,
                               uint64_t umask, uint64_t size)
{
    struct thread *t = sched_current();
    uint64_t set;
    int64_t r;
    if (!umask) return sys_epoll_wait(f, epfd, uev, max, tmo, 0, 0);
    if (size != 8) return -EINVAL;
    if (copy_from_user(&set, (const void *)(uintptr_t)umask, sizeof(set)) < 0) return -EFAULT;
    t->saved_sigmask = t->sigmask;
    t->sigmask = set & ~((1ULL << 8) | (1ULL << 18));   /* SIGKILL, SIGSTOP নয় */
    r = sys_epoll_wait(f, epfd, uev, max, tmo, 0, 0);
    if (r == -EINTR) t->have_saved_mask = 1;
    else t->sigmask = t->saved_sigmask;
    return r;
}

static int64_t sys_memfd_create(struct interrupt_frame *f, uint64_t uname, uint64_t flags, uint64_t a3,
                                uint64_t a4, uint64_t a5, uint64_t a6)
{
    char name[250];                              /* নাম শুধু যাচাই — কোথাও দেখানো হয় না */
    int64_t r;
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if ((uint32_t)flags & ~(MFD_CLOEXEC | MFD_ALLOW_SEALING | MFD_NOEXEC_SEAL | MFD_EXEC)) return -EINVAL;
    r = copy_string_from_user(name, (const char *)(uintptr_t)uname, sizeof(name));
    if (r < 0) return r == -ENAMETOOLONG ? -EINVAL : -EFAULT;
    return shm_memfd_create((unsigned)flags);
}

/* ধাপ ১৬ক: select(nfds, read, write, except, timeval) — fd_set (1024 বিট) থেকে
 * pollfd-এর তালিকা বানিয়ে poll_wait; ফেরার সময় শুধু তৈরি fd-গুলোর বিট থাকে */
#define K_FD_SETSIZE 1024
#define K_POLLIN   0x001
#define K_POLLPRI  0x002
#define K_POLLOUT  0x004

static int64_t sys_select(struct interrupt_frame *f, uint64_t nfds, uint64_t urd, uint64_t uwr,
                          uint64_t uex, uint64_t utv, uint64_t a6)
{
    uint64_t rd[K_FD_SETSIZE / 64], wr[K_FD_SETSIZE / 64], ex[K_FD_SETSIZE / 64];
    struct k_pollfd *k;
    int64_t tmo = -1;
    size_t setbytes, n = 0, i;
    int ready, count = 0;
    (void)f; (void)a6;
    if ((int64_t)nfds < 0 || nfds > K_FD_SETSIZE) return -EINVAL;
    setbytes = ((nfds + 63) / 64) * 8;
    memset(rd, 0, sizeof(rd));
    memset(wr, 0, sizeof(wr));
    memset(ex, 0, sizeof(ex));
    if ((urd && copy_from_user(rd, (const void *)(uintptr_t)urd, setbytes) < 0) ||
        (uwr && copy_from_user(wr, (const void *)(uintptr_t)uwr, setbytes) < 0) ||
        (uex && copy_from_user(ex, (const void *)(uintptr_t)uex, setbytes) < 0)) {
        return -EFAULT;
    }
    if (utv) {
        int64_t tv[2];
        if (copy_from_user(tv, (const void *)(uintptr_t)utv, sizeof(tv)) < 0) return -EFAULT;
        if (tv[0] < 0 || tv[1] < 0) return -EINVAL;
        tmo = tv[0] * 1000 + tv[1] / 1000;
        if (tmo == 0 && tv[1] > 0) tmo = 1;
    }
    k = (struct k_pollfd *)kmalloc(nfds ? nfds * sizeof(*k) : sizeof(*k));
    if (!k) return -ENOMEM;
    for (i = 0; i < nfds; i++) {
        int ev = 0;
        uint64_t bit = 1ULL << (i % 64);
        if (rd[i / 64] & bit) ev |= K_POLLIN;
        if (wr[i / 64] & bit) ev |= K_POLLOUT;
        if (ex[i / 64] & bit) ev |= K_POLLPRI;
        if (!ev) continue;
        k[n].fd = (int32_t)i;
        k[n].events = (int16_t)ev;
        k[n].revents = 0;
        n++;
    }
    ready = poll_wait(k, n, tmo);
    if (ready < 0) {
        kfree(k);
        return ready;
    }
    memset(rd, 0, setbytes);
    memset(wr, 0, setbytes);
    memset(ex, 0, setbytes);
    for (i = 0; i < n; i++) {
        int fd = k[i].fd, re = k[i].revents;
        uint64_t bit = 1ULL << (fd % 64);
        if (re & VFS_POLLNVAL) {
            kfree(k);
            return -EBADF;
        }
        if ((k[i].events & K_POLLIN) && (re & (K_POLLIN | VFS_POLLHUP | VFS_POLLERR))) {
            rd[fd / 64] |= bit; count++;
        }
        if ((k[i].events & K_POLLOUT) && (re & (K_POLLOUT | VFS_POLLERR))) {
            wr[fd / 64] |= bit; count++;
        }
        if ((k[i].events & K_POLLPRI) && (re & K_POLLPRI)) {
            ex[fd / 64] |= bit; count++;
        }
    }
    kfree(k);
    if ((urd && copy_to_user((void *)(uintptr_t)urd, rd, setbytes) < 0) ||
        (uwr && copy_to_user((void *)(uintptr_t)uwr, wr, setbytes) < 0) ||
        (uex && copy_to_user((void *)(uintptr_t)uex, ex, setbytes) < 0)) {
        return -EFAULT;
    }
    return count;
}

static int fill_linux_stat(const struct vfs_stat *st, uint64_t ust)
{
    struct linux_stat ls;
    memset(&ls, 0, sizeof(ls));
    ls.st_dev = st->dev;                         /* ধাপ ৪১ঙ: আগে সব ডিস্কে ১ */
    ls.st_ino = st->inode;
    ls.st_nlink = st->nlink;
    ls.st_mode = (st->mode & 07777) |
                 (st->type == VNODE_DIR ? S_IFDIR : st->type == VNODE_CHARDEV ? S_IFCHR :
                  st->type == VNODE_SOCKET ? S_IFSOCK : st->type == VNODE_FIFO ? S_IFIFO :
                  st->type == VNODE_SYMLINK ? S_IFLNK : S_IFREG);   /* ধাপ ৪১ঞ */
    ls.st_uid = st->uid;                         /* ধাপ ৪২ড: আগে সবসময় 0 */
    ls.st_gid = st->gid;
    ls.st_size = (int64_t)st->size;
    ls.st_blksize = 4096;
    ls.st_blocks = (int64_t)((st->size + 511) / 512);
    ls.st_atime = ls.st_mtime = ls.st_ctime = st->mtime;
    if (st->atime) ls.st_atime = st->atime;      /* ধাপ ৩৮ছ: জানা থাকলে আসল শেষ পড়া */
    return copy_to_user((void *)(uintptr_t)ust, &ls, sizeof(ls));
}

/* ধাপ ৩৮ছ: Linux-এর struct statx (256 বাইট) — struct stat বদলায় না, তৈরির সময় এখানে */
struct linux_statx_ts { int64_t tv_sec; uint32_t tv_nsec; int32_t reserved; };
struct linux_statx {
    uint32_t stx_mask, stx_blksize;
    uint64_t stx_attributes;
    uint32_t stx_nlink, stx_uid, stx_gid;
    uint16_t stx_mode, spare0;
    uint64_t stx_ino, stx_size, stx_blocks, stx_attributes_mask;
    struct linux_statx_ts stx_atime, stx_btime, stx_ctime, stx_mtime;
    uint32_t stx_rdev_major, stx_rdev_minor, stx_dev_major, stx_dev_minor;
    uint64_t spare2[14];                        /* stx_mnt_id ... (রাখা হয় না) */
};
typedef char linux_statx_size_check[(sizeof(struct linux_statx) == 256) ? 1 : -1];

#define STATX_BASIC_STATS 0x7FFu
#define STATX_BTIME       0x800u
#define AT_FDCWD_X        (-100)
#define AT_EMPTY_PATH_X   0x1000

static int64_t sys_statx(struct interrupt_frame *f, uint64_t dirfd, uint64_t upath, uint64_t flags,
                         uint64_t mask, uint64_t ubuf, uint64_t a6)
{
    char path[VFS_PATH_MAX], first = 0;
    struct vfs_stat st;
    struct linux_statx sx;
    int err;
    (void)f; (void)mask; (void)a6;
    if (!ubuf) return -EFAULT;
    if (upath && copy_from_user(&first, (const void *)(uintptr_t)upath, 1) < 0) return -EFAULT;
    if (!upath || first == 0) {                  /* ফাঁকা পথ = dirfd নিজেই (AT_EMPTY_PATH) */
        if (!(flags & AT_EMPTY_PATH_X)) return -ENOENT;
        err = vfs_fstat((int)dirfd, &st);
    } else {
        if (first != '/' && (int)dirfd != AT_FDCWD_X) return -EINVAL;   /* dirfd-এর সাপেক্ষে পথ এখনো নেই */
        err = user_path(upath, path);
        if (err < 0) return err;
        err = (flags & 0x100) ? vfs_lstat(path, &st) : vfs_stat(path, &st);   /* ধাপ ৪১ঞ: AT_SYMLINK_NOFOLLOW */
    }
    if (err < 0) return err;
    memset(&sx, 0, sizeof(sx));
    sx.stx_mask = STATX_BASIC_STATS | (st.btime ? STATX_BTIME : 0);
    sx.stx_blksize = 4096;
    sx.stx_nlink = st.nlink;
    sx.stx_uid = st.uid;                         /* ধাপ ৪২ড */
    sx.stx_gid = st.gid;
    sx.stx_mode = (uint16_t)((st.mode & 07777) |
                  (st.type == VNODE_DIR ? S_IFDIR : st.type == VNODE_CHARDEV ? S_IFCHR :
                   st.type == VNODE_SOCKET ? S_IFSOCK : st.type == VNODE_FIFO ? S_IFIFO :
                   st.type == VNODE_SYMLINK ? S_IFLNK : S_IFREG));   /* ধাপ ৪১ঞ */
    sx.stx_ino = st.inode;
    sx.stx_size = st.size;
    sx.stx_blocks = (st.size + 511) / 512;
    sx.stx_mtime.tv_sec = sx.stx_ctime.tv_sec = (int64_t)st.mtime;
    sx.stx_atime.tv_sec = (int64_t)(st.atime ? st.atime : st.mtime);
    sx.stx_btime.tv_sec = (int64_t)st.btime;
    sx.stx_dev_minor = st.dev;                   /* ধাপ ৪১ঙ */
    return copy_to_user((void *)(uintptr_t)ubuf, &sx, sizeof(sx));
}

static int64_t sys_stat(struct interrupt_frame *f, uint64_t upath, uint64_t ust, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6)
{
    char path[VFS_PATH_MAX];
    struct vfs_stat st;
    int err = user_path(upath, path);
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (err < 0) {
        return err;
    }
    err = vfs_stat(path, &st);
    return err < 0 ? err : fill_linux_stat(&st, ust);
}

/* ধাপ ৪১ঞ: lstat (6) — আগে libc stat-ই ডাকত; শেষ অংশ symlink হলে সেটার নিজের তথ্য */
static int64_t sys_lstat(struct interrupt_frame *f, uint64_t upath, uint64_t ust, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    char path[VFS_PATH_MAX];
    struct vfs_stat st;
    int err = user_path(upath, path);
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (err < 0) return err;
    err = vfs_lstat(path, &st);
    return err < 0 ? err : fill_linux_stat(&st, ust);
}

/* ধাপ ৪১ঞ: link (86), symlink (88), readlink (89) */
static int64_t sys_link(struct interrupt_frame *f, uint64_t uold, uint64_t unew, uint64_t a3,
                        uint64_t a4, uint64_t a5, uint64_t a6)
{
    char a[VFS_PATH_MAX], b[VFS_PATH_MAX];
    int err = user_path(uold, a);
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (err < 0) return err;
    err = user_path(unew, b);
    return err < 0 ? err : vfs_link(a, b);
}

static int64_t sys_symlink(struct interrupt_frame *f, uint64_t utarget, uint64_t upath, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    char t[VFS_PATH_MAX], p[VFS_PATH_MAX];
    int64_t n = copy_string_from_user(t, (const char *)(uintptr_t)utarget, sizeof(t));   /* লেখা যেমন আছে (আপেক্ষিকও) */
    int err;
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (n < 0) return n;
    err = user_path(upath, p);
    return err < 0 ? err : vfs_symlink(t, p);
}

static int64_t sys_readlink(struct interrupt_frame *f, uint64_t upath, uint64_t ubuf, uint64_t size,
                            uint64_t a4, uint64_t a5, uint64_t a6)
{
    char p[VFS_PATH_MAX], t[VFS_PATH_MAX];
    int64_t n;
    int err = user_path(upath, p);
    (void)f; (void)a4; (void)a5; (void)a6;
    if (err < 0) return err;
    if ((int64_t)size <= 0) return -EINVAL;
    n = vfs_readlink(p, t, sizeof(t));
    if (n < 0) return n;
    if ((uint64_t)n > size) n = (int64_t)size;   /* POSIX: কেটে, শেষে '\0' নেই */
    return copy_to_user((void *)(uintptr_t)ubuf, t, (size_t)n) < 0 ? -EFAULT : n;
}

static int64_t sys_fstat(struct interrupt_frame *f, uint64_t fd, uint64_t ust, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vfs_stat st;
    int err = vfs_fstat((int)fd, &st);
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    return err < 0 ? err : fill_linux_stat(&st, ust);
}

/* struct linux_dirent64 { u64 ino; s64 off; u16 reclen; u8 type; char name[]; } */
/* ধাপ ৪১ছ: flock(fd, LOCK_SH/EX/UN [| LOCK_NB]) — আগে libc কিছু না করে ০ দিত */
static int64_t sys_flock(struct interrupt_frame *f, uint64_t fd, uint64_t op, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    return vfs_flock((int)fd, (int)op);
}

static int64_t sys_getdents64(struct interrupt_frame *f, uint64_t fd, uint64_t ubuf, uint64_t len,
                              uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vfs_dirent de;
    uint8_t rec[8 + 8 + 2 + 1 + VFS_NAME_MAX + 1 + 8];
    uint64_t used = 0;
    (void)f; (void)a4; (void)a5; (void)a6;

    for (;;) {
        int64_t pos = vfs_seek((int)fd, 0, SEEK_CUR);
        size_t nlen, reclen;
        uint64_t v64;
        uint16_t v16;
        int r;

        if (pos < 0) {
            return used ? (int64_t)used : pos;
        }
        r = vfs_readdir((int)fd, &de);
        if (r < 0) {
            return used ? (int64_t)used : r;
        }
        if (r == 0) {
            return (int64_t)used;
        }
        nlen = strlen(de.name);
        reclen = (19 + nlen + 1 + 7) & ~(size_t)7;
        if (used + reclen > len) {
            vfs_seek((int)fd, pos, SEEK_SET);   /* পরের ডাকে আবার এই এন্ট্রি */
            return used ? (int64_t)used : -EINVAL;
        }
        memset(rec, 0, reclen);
        v64 = de.inode;                 memcpy(rec, &v64, 8);
        v64 = (uint64_t)pos + 1;        memcpy(rec + 8, &v64, 8);
        v16 = (uint16_t)reclen;         memcpy(rec + 16, &v16, 2);
        rec[18] = de.type == VNODE_DIR ? DT_DIR : de.type == VNODE_CHARDEV ? DT_CHR :
                  de.type == VNODE_SYMLINK ? DT_LNK : DT_REG;   /* ধাপ ৪১ঞ */
        memcpy(rec + 19, de.name, nlen + 1);
        if (copy_to_user((void *)(uintptr_t)(ubuf + used), rec, reclen) < 0) {
            vfs_seek((int)fd, pos, SEEK_SET);
            return used ? (int64_t)used : -EFAULT;
        }
        used += reclen;
    }
}

/* "/a/./b/../c/" → "/a/c" */
static void normalize_path(const char *in, char *out, size_t size)
{
    size_t o = 0;
    const char *p = in;

    out[0] = '\0';
    while (*p) {
        const char *s;
        size_t n;
        while (*p == '/') p++;
        s = p;
        while (*p && *p != '/') p++;
        n = (size_t)(p - s);
        if (n == 0 || (n == 1 && s[0] == '.')) {
            continue;
        }
        if (n == 2 && s[0] == '.' && s[1] == '.') {
            while (o > 0 && out[o - 1] != '/') o--;
            if (o > 0) o--;
            out[o] = '\0';
            continue;
        }
        if (o + 1 + n + 1 > size) {
            break;
        }
        out[o++] = '/';
        memcpy(out + o, s, n);
        o += n;
        out[o] = '\0';
    }
    if (o == 0) {
        strcpy(out, "/");
    }
}

/* ধাপ ৪১ছ: chdir-এর ভেতরটা আলাদা — fchdir-ও এটা ব্যবহার করে */
static int64_t chdir_path(const char *path)
{
    struct vfs_stat st;
    struct process *p = proc_current();
    int err;
    err = vfs_stat(path, &st);
    if (err < 0) {
        return err;
    }
    if (st.type != VNODE_DIR) {
        return -ENOTDIR;
    }
    err = vfs_access(path, 1, 0);                /* ধাপ ৪২ঢ: ফোল্ডারে ঢোকা */
    if (err < 0) return err;
    {
        /* ধাপ ৩৪ঙ-৪: আগে আলাদা জায়গায় বানিয়ে তারপর lock-এ বসানো */
        char cwd[sizeof(p->cwd)];
        uint64_t fl;
        normalize_path(path, cwd, sizeof(cwd));
        fl = spin_lock_irqsave(&p->cwd_lock);
        memcpy(p->cwd, cwd, sizeof(cwd));
        spin_unlock_irqrestore(&p->cwd_lock, fl);
    }
    return 0;
}

static int64_t sys_chdir(struct interrupt_frame *f, uint64_t upath, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    char path[VFS_PATH_MAX];
    int err = user_path(upath, path);
    (void)f; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    if (err < 0) {
        return err;
    }
    return chdir_path(path);
}

/* ধাপ ৪১ছ: fchdir — খোলা ফোল্ডারের fd (আগে libc-তে ENOSYS) */
static int64_t sys_fchdir(struct interrupt_frame *f, uint64_t fd, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    char path[VFS_PATH_MAX];
    int err = vfs_fd_dirpath((int)fd, path, sizeof(path));
    (void)f; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return err < 0 ? err : chdir_path(path);
}

/* ধাপ ৪১ছ: utimensat(dirfd, path, times[2], flags) — path NULL হলে dirfd-এর ফাইল (futimens)। আগে ছিলই না (libc ENOSYS):
 * touch আর tar তারিখ বসাতে পারত না */
#define UTIME_NOW_X  ((1L << 30) - 1)
#define UTIME_OMIT_X ((1L << 30) - 2)
static int64_t sys_utimensat(struct interrupt_frame *f, uint64_t dirfd, uint64_t upath, uint64_t utimes,
                             uint64_t flags, uint64_t a5, uint64_t a6)
{
    char path[VFS_PATH_MAX], first = 0;
    int64_t t[2][2], now = (int64_t)clock_unix_time(), at = now, mt = now;
    int err, touch;
    (void)f; (void)flags; (void)a5; (void)a6;
    if (utimes) {
        if (copy_from_user(t, (const void *)(uintptr_t)utimes, sizeof(t)) < 0) return -EFAULT;
        at = t[0][1] == UTIME_OMIT_X ? VFS_TIME_OMIT : t[0][1] == UTIME_NOW_X ? now : t[0][0];
        mt = t[1][1] == UTIME_OMIT_X ? VFS_TIME_OMIT : t[1][1] == UTIME_NOW_X ? now : t[1][0];
        if ((at < 0 && at != VFS_TIME_OMIT) || (mt < 0 && mt != VFS_TIME_OMIT)) return -EINVAL;
    }
    touch = !utimes || (t[0][1] == UTIME_NOW_X && t[1][1] == UTIME_NOW_X);   /* ধাপ ৪২ঢ: "এখন" বসাতে লেখার অনুমতিই যথেষ্ট */
    if (!upath) return vfs_utimes(NULL, (int)dirfd, at, mt, touch);
    if (copy_from_user(&first, (const void *)(uintptr_t)upath, 1) < 0) return -EFAULT;
    if (first != '/' && (int)dirfd != AT_FDCWD_X) return -EINVAL;   /* dirfd-এর সাপেক্ষে পথ এখনো নেই (statx-এর মতো) */
    err = user_path(upath, path);
    if (err < 0) return err;
    return vfs_utimes(path, -1, at, mt, touch);
}

static int64_t sys_getcwd(struct interrupt_frame *f, uint64_t ubuf, uint64_t size, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct process *p = proc_current();
    char cwd[sizeof(p->cwd)];
    size_t n;
    uint64_t fl = spin_lock_irqsave(&p->cwd_lock);   /* ধাপ ৩৪ঙ-৪ */
    memcpy(cwd, p->cwd, sizeof(cwd));
    spin_unlock_irqrestore(&p->cwd_lock, fl);
    n = strlen(cwd) + 1;
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (size < n) {
        return -ERANGE;
    }
    if (copy_to_user((void *)(uintptr_t)ubuf, cwd, n) < 0) {
        return -EFAULT;
    }
    return (int64_t)n;
}

static int64_t sys_mkdir(struct interrupt_frame *f, uint64_t upath, uint64_t mode, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    char path[VFS_PATH_MAX];
    int err = user_path(upath, path);
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    return err < 0 ? err : vfs_mkdir_mode(path, (uint32_t)mode);   /* ধাপ ৪২ড: আগে mode উপেক্ষা */
}

static int64_t sys_rmdir(struct interrupt_frame *f, uint64_t upath, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    char path[VFS_PATH_MAX];
    int err = user_path(upath, path);
    (void)f; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return err < 0 ? err : vfs_rmdir(path);
}

static int64_t sys_unlink(struct interrupt_frame *f, uint64_t upath, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    char path[VFS_PATH_MAX];
    int err = user_path(upath, path);
    (void)f; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return err < 0 ? err : vfs_unlink(path);
}

/* ধাপ ১৫ক: rename(old, new) — একই ফাইলসিস্টেমে; না হলে -EXDEV (mv তখন কপি করে) */
static int64_t sys_rename(struct interrupt_frame *f, uint64_t uold, uint64_t unew, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    char a[VFS_PATH_MAX], b[VFS_PATH_MAX];
    int err = user_path(uold, a);
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    if (err < 0) return err;
    err = user_path(unew, b);
    return err < 0 ? err : vfs_rename(a, b);
}

static int64_t sys_truncate(struct interrupt_frame *f, uint64_t upath, uint64_t len, uint64_t a3,
                            uint64_t a4, uint64_t a5, uint64_t a6)
{
    char path[VFS_PATH_MAX];
    int err = user_path(upath, path);
    (void)f; (void)a3; (void)a4; (void)a5; (void)a6;
    return err < 0 ? err : vfs_truncate(path, len);
}

/* টার্মিনাল-সংক্রান্ত সামান্য সাপোর্ট: libc-র isatty() আর জানালার মাপ */
static int64_t sys_ioctl_l(struct interrupt_frame *f, uint64_t fd, uint64_t req, uint64_t arg,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    struct vfs_stat st;
    int err = vfs_fstat((int)fd, &st);
    (void)f; (void)a4; (void)a5; (void)a6;

    if (err < 0) {
        return err;
    }
    /* ধাপ ১৯ছ: chattr/lsattr — Linux-এর FS_IOC_GETFLAGS/SETFLAGS (মান int*), এখন শুধু
     * FS_IMMUTABLE_FL (0x10)। লক করা ফোল্ডারের .rozlock ফাইল এভাবে মোছা-রোধী হয় */
    if (req == 0x80086601UL || req == 0x40086602UL) {
        uint32_t v = 0;
        if (st.type != VNODE_FILE && st.type != VNODE_DIR) return -ENOTTY;
        if (req == 0x80086601UL) {
            err = vfs_getflags((int)fd, &v);
            if (err < 0) return err;
            return copy_to_user((void *)(uintptr_t)arg, &v, sizeof(v)) < 0 ? -EFAULT : 0;
        }
        if (copy_from_user(&v, (const void *)(uintptr_t)arg, sizeof(v)) < 0) return -EFAULT;
        return vfs_setflags((int)fd, v);
    }
    if (st.type != VNODE_CHARDEV) {
        return -ENOTTY;
    }
    {
        /* ধাপ ১৩: /dev/fb0-এর নিজস্ব ioctl; ধাপ ১৪: PTY, কনসোলের pgrp/termios */
        struct vnode *vn = vfs_fd_vnode((int)fd);
        if (vn && fbdev_is_vnode(vn)) {
            int r = fbdev_ioctl(vn, req, arg, copy_to_user);
            vnode_unref(vn);
            return r;
        }
        if (vn && pty_is_vnode(vn)) {
            int r = pty_ioctl(vn, req, arg, copy_from_user, copy_to_user);
            vnode_unref(vn);
            return r;
        }
        if (vn) {
            const char *nm = devfs_vnode_name(vn);
            vnode_unref(vn);
            if (nm && (!strcmp(nm, "dsp") || !strcmp(nm, "mixer")))     /* ধাপ ৩৩খ: শব্দ (OSS) */
                return hda_ioctl(!strcmp(nm, "mixer"), req, arg, copy_from_user, copy_to_user);
            if (nm && (!strcmp(nm, "console") || !strcmp(nm, "serial0"))) {
                int r = ttyctl_ioctl(!strcmp(nm, "console") ? console_ttyctl() : serial_ttyctl(),
                                     req, arg, copy_from_user, copy_to_user);
                if (r != -ENOTTY) return r;
            }
        }
    }
    if (req == TIOCGWINSZ) {
        uint16_t ws[4];
        ws[0] = console_rows ? console_rows : (tty_rows() ? (uint16_t)tty_rows() : 24);
        ws[1] = console_cols ? console_cols : (tty_cols() ? (uint16_t)tty_cols() : 80);
        ws[2] = ws[3] = 0;
        return copy_to_user((void *)(uintptr_t)arg, ws, sizeof(ws));
    }
    if (req == TIOCSWINSZ) {
        uint16_t ws[4];
        if (copy_from_user(ws, (const void *)(uintptr_t)arg, sizeof(ws)) < 0) {
            return -EFAULT;
        }
        if (ws[0] > 500 || ws[1] > 500) {
            return -EINVAL;
        }
        {
            int changed = console_rows != ws[0] || console_cols != ws[1];
            console_rows = ws[0];                /* 0 = আবার স্ক্রিনের মাপ */
            console_cols = ws[1];
            console_manual = ws[0] != 0;
            /* ধাপ ১৬খ-১: সামনের কাজকে SIGWINCH */
            if (changed && console_ttyctl()->fg_pgid > 0) proc_kill_group(console_ttyctl()->fg_pgid, SIGWINCH);
        }
        return 0;
    }
    if (req == TIOCROZSETFONT) {
        struct rozos_font_req fr;
        uint8_t *buf;
        size_t bytes;
        int r;
        if (copy_from_user(&fr, (const void *)(uintptr_t)arg, sizeof(fr)) < 0) return -EFAULT;
        if (fr.flags & 1) {
            font_reset();
            tty_font_changed();
            return 0;
        }
        if (fr.width == 0 || fr.width > 16 || fr.height == 0 || fr.height > 32) return -EINVAL;
        bytes = (size_t)256 * fr.height * ((fr.width + 7) / 8);
        buf = (uint8_t *)kmalloc(bytes);
        if (!buf) return -ENOMEM;
        if (copy_from_user(buf, (const void *)(uintptr_t)fr.data, bytes) < 0) {
            kfree(buf);
            return -EFAULT;
        }
        r = font_set(buf, fr.width, fr.height);
        kfree(buf);
        if (r < 0) return -EINVAL;
        tty_font_changed();
        console_rows = console_cols = 0;     /* টেক্সট মাপ বদলেছে */
        console_manual = 0;
        return 0;
    }
    if (req == TIOCROZDETECT || req == TIOCROZDETECT_FORCE) {
        uint16_t ws[4];
        uint32_t r, c;
        if (req == TIOCROZDETECT_FORCE || !console_manual) {
            if (console_query_size(&r, &c) == 0) {
                /* স্ক্রিন (ফ্রেমবাফার) থাকলে দুটোর ছোটটা — দুই জায়গাতেই ঠিক দেখায় */
                if (tty_rows() && r > tty_rows()) r = tty_rows();
                if (tty_cols() && c > tty_cols()) c = tty_cols();
                console_rows = (uint16_t)r;
                console_cols = (uint16_t)c;
                console_manual = 0;
            } else if (req == TIOCROZDETECT_FORCE) {
                console_rows = console_cols = 0;  /* উত্তর নেই: স্ক্রিনের মাপ */
                console_manual = 0;
            }
        }
        ws[0] = console_rows ? console_rows : (tty_rows() ? (uint16_t)tty_rows() : 24);
        ws[1] = console_cols ? console_cols : (tty_cols() ? (uint16_t)tty_cols() : 80);
        ws[2] = ws[3] = 0;
        return arg ? copy_to_user((void *)(uintptr_t)arg, ws, sizeof(ws)) : 0;
    }
    if (req == TCGETS) {
        uint8_t termios[60];
        memset(termios, 0, sizeof(termios));
        return copy_to_user((void *)(uintptr_t)arg, termios, sizeof(termios));
    }
    return -ENOTTY;
}

/* ধাপ ৪১খ: ioctl এখন নিজে BKL নেয় (আগে syscall-এর মুখে)। শব্দের "কতটুকু জায়গা/জমা আছে" প্রশ্ন ছাড়া — ভিডিও আর
 * ব্রাউজারের শব্দের থ্রেড এটা প্রতি কয়েক ms-এ করে, আর নতুন ট্যাবের fork/exit BKL ধরে রাখলে শব্দের জমা ফুরোত */
static int64_t sys_ioctl(struct interrupt_frame *f, uint64_t fd, uint64_t req, uint64_t arg,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    int64_t r;
    if (hda_ioctl_quick(req)) {
        struct vnode *vn = vfs_fd_vnode((int)fd);
        const char *nm = vn && vn->type == VNODE_CHARDEV ? devfs_vnode_name(vn) : NULL;
        int dsp = nm && !strcmp(nm, "dsp");
        if (vn) vnode_unref(vn);
        if (dsp) {
            sched_event_told();                  /* শুধু পড়া: কারও অপেক্ষা এতে শেষ হয় না */
            return hda_ioctl(0, req, arg, copy_from_user, copy_to_user);
        }
    }
    if (((req >> 8) & 0xFF) == 'V') {            /* ধাপ ৪২ছ: ক্যামেরা (V4L2) — ছবির অপেক্ষা আর কপি BKL ছাড়া */
        struct vnode *vn = vfs_fd_vnode((int)fd);
        const char *nm = vn && vn->type == VNODE_CHARDEV ? devfs_vnode_name(vn) : NULL;
        int cam = nm && !strcmp(nm, "video0"), gone = nm && !nm[0];
        if (vn) vnode_unref(vn);
        if (cam) return usb_video_ioctl(req, arg, (vfs_fd_flags((int)fd) & O_NONBLOCK) != 0, copy_from_user, copy_to_user);
        if (gone) return -ENODEV;                /* খোলা অবস্থায় ক্যামেরা টেনে খোলা */
    }
    sched_bkl_enter();
    r = sys_ioctl_l(f, fd, req, arg, a4, a5, a6);
    sched_bkl_exit();
    return r;
}

void sys_fs_register(void)
{
    syscall_register(SYS_read, sys_read, "read");
    syscall_register(SYS_write, sys_write, "write");
    syscall_register(SYS_writev, sys_writev, "writev");
    syscall_register(SYS_open, sys_open, "open");
    syscall_register(SYS_chmod, sys_chmod, "chmod");                  /* ধাপ ৪০ঝ */
    syscall_register(SYS_fchmod, sys_fchmod, "fchmod");
    syscall_register(SYS_close, sys_close, "close");
    syscall_register(SYS_lseek, sys_lseek, "lseek");
    syscall_register(SYS_dup, sys_dup, "dup");
    syscall_register(SYS_dup2, sys_dup2, "dup2");
    syscall_register(SYS_stat, sys_stat, "stat");
    syscall_register(SYS_fstat, sys_fstat, "fstat");
    syscall_register(6, sys_lstat, "lstat");                     /* ধাপ ৪১ঞ */
    syscall_register(86, sys_link, "link");
    syscall_register(88, sys_symlink, "symlink");
    syscall_register(89, sys_readlink, "readlink");
    syscall_register(SYS_statx, sys_statx, "statx");      /* ধাপ ৩৮ছ */
    syscall_register(SYS_getdents64, sys_getdents64, "getdents64");
    syscall_register(SYS_chdir, sys_chdir, "chdir");
    syscall_register(SYS_getcwd, sys_getcwd, "getcwd");
    syscall_register(SYS_mkdir, sys_mkdir, "mkdir");
    syscall_register(SYS_access, sys_access, "access");     /* ধাপ ৪২ঢ */
    syscall_register(SYS_faccessat2, sys_faccessat2, "faccessat2");
    syscall_register(SYS_chown, sys_chown, "chown");        /* ধাপ ৪২ড */
    syscall_register(SYS_fchown, sys_fchown, "fchown");
    syscall_register(SYS_lchown, sys_lchown, "lchown");
    syscall_register(SYS_rmdir, sys_rmdir, "rmdir");
    syscall_register(SYS_unlink, sys_unlink, "unlink");
    syscall_register(SYS_rename, sys_rename, "rename");     /* ধাপ ১৫ক */
    syscall_register(SYS_truncate, sys_truncate, "truncate");
    syscall_register(SYS_ioctl, sys_ioctl, "ioctl");
    syscall_register(SYS_pipe, sys_pipe, "pipe");          /* ধাপ ১৩ */
    syscall_register(SYS_pipe2, sys_pipe2, "pipe2");
    syscall_register(SYS_poll, sys_poll, "poll");
    syscall_register(SYS_rozos_openpty, sys_openpty, "openpty");   /* ধাপ ১৪ */
    syscall_register(SYS_init_module, sys_init_module, "init_module");       /* ধাপ ১৫ক */
    syscall_register(SYS_delete_module, sys_delete_module, "delete_module");
    syscall_register(SYS_rozos_modlist, sys_modlist, "modlist");
    syscall_register(SYS_mount, sys_mount, "mount");
    syscall_register(SYS_umount2, sys_umount2, "umount2");
    syscall_register(SYS_rozos_mounts, sys_mounts, "mounts");
    syscall_register(SYS_rozos_diskwrite, sys_diskwrite, "diskwrite");   /* ধাপ ২৪গ */
    syscall_register(SYS_rozos_diskctl, sys_diskctl, "diskctl");         /* ধাপ ৩০ক */
    syscall_register(SYS_statfs, sys_statfs, "statfs");                 /* ধাপ ১৯চ */
    syscall_register(SYS_rozos_usblist, sys_usblist, "usblist");      /* ধাপ ১৫খ */
    syscall_register(SYS_readv, sys_readv, "readv");                  /* ধাপ ১৬ক */
    syscall_register(SYS_pread64, sys_pread64, "pread64");
    syscall_register(SYS_pwrite64, sys_pwrite64, "pwrite64");
    syscall_register(SYS_select, sys_select, "select");
    syscall_register(SYS_fcntl, sys_fcntl, "fcntl");
    syscall_register(73, sys_flock, "flock");                    /* ধাপ ৪১ছ */
    syscall_register(81, sys_fchdir, "fchdir");                  /* ধাপ ৪১ছ */
    syscall_register(280, sys_utimensat, "utimensat");           /* ধাপ ৪১ছ */
    syscall_register(SYS_fsync, sys_fsync, "fsync");
    syscall_register(SYS_fdatasync, sys_fsync, "fdatasync");
    syscall_register(SYS_eventfd, sys_eventfd, "eventfd");            /* ধাপ ৪০জ */
    syscall_register(SYS_eventfd2, sys_eventfd2, "eventfd2");
    syscall_register(SYS_epoll_create, sys_epoll_create, "epoll_create");
    syscall_register(SYS_epoll_create1, sys_epoll_create1, "epoll_create1");
    syscall_register(SYS_epoll_ctl, sys_epoll_ctl, "epoll_ctl");
    syscall_register(SYS_epoll_wait, sys_epoll_wait, "epoll_wait");
    syscall_register(SYS_epoll_pwait, sys_epoll_pwait, "epoll_pwait");
    syscall_register(SYS_memfd_create, sys_memfd_create, "memfd_create");
    syscall_register(SYS_sync, sys_sync, "sync");          /* ধাপ ২৫খ */
}
