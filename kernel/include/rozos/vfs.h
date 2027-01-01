/* rozOS — Virtual File System
 *
 * Unix-ধাঁচের নকশা:
 *   - প্রতিটি ফাইল/ডিরেক্টরি/ডিভাইস একটা vnode; ফাইলসিস্টেম (tmpfs, devfs, পরে ext2)
 *     vnode_ops দিয়ে আসল কাজ করে।
 *   - mount: কোনো ডিরেক্টরি vnode-এর ওপর অন্য ফাইলসিস্টেমের root বসানো।
 *   - পাথ সবসময় পরম ('/' দিয়ে শুরু); ".", ".." ও পরপর '/' বোঝে।
 *   - file descriptor: প্রতিটি প্রসেসের নিজস্ব টেবিল (ধাপ ৬); কার্নেলের থ্রেডগুলো
 *     একটা কার্নেল টেবিল ব্যবহার করে — vfs_open/read/... API আগের মতোই।
 *   - সব ফাংশন একটা recursive mutex দিয়ে সুরক্ষিত (ধাপ ৬)।
 * সব ফাংশন ব্যর্থ হলে -ERRNO (rozos/errno.h) দেয়। */
#ifndef ROZOS_VFS_H
#define ROZOS_VFS_H

#include <stdint.h>
#include <stddef.h>

#define VFS_NAME_MAX   255
#define VFS_PATH_MAX   1024
#define VFS_MAX_FDS    1024     /* প্রতি fd টেবিলে (ধাপ ৪০থ: আগে 256, ৪০ছ-র আগে 64; libc-র OPEN_MAX-এর সমান রাখতে হবে) */
#define VFS_MAX_FILES  4096     /* সব মিলিয়ে খোলা file description (ধাপ ৬; ৪০ছ: 1024, ৪০থ: 4096) */
#define VFS_MAX_MOUNTS 16

/* open() ফ্ল্যাগ — Linux-এর একই মান */
#define O_RDONLY    0x0000
#define O_WRONLY    0x0001
#define O_RDWR      0x0002
#define O_ACCMODE   0x0003
#define O_CREAT     0x0040
#define O_EXCL      0x0080
#define O_TRUNC     0x0200
#define O_APPEND    0x0400
#define O_NONBLOCK  0x0800      /* ধাপ ৩৬ঢ: pipe/socket/ডিভাইস-এ অপেক্ষা নয় (libc-র একই মান) */
#define O_CLOEXEC   0x80000     /* ধাপ ৪০গ: exec-এ বন্ধ (fd-এর চিহ্ন, description-এর নয়; libc-র একই মান) */
#define O_DIRECTORY 0x10000

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

enum vnode_type {
    VNODE_FILE = 1,
    VNODE_DIR  = 2,
    VNODE_CHARDEV = 3,
    VNODE_SOCKET = 4,            /* ধাপ ৯: নেটওয়ার্ক socket (kernel/net/socket.c) */
    VNODE_FIFO = 5,              /* ধাপ ১৩: pipe-এর এক মুখ (kernel/fs/pipe.c) */
    VNODE_SYMLINK = 6            /* ধাপ ৪১ঞ: symlink (read = লক্ষ্যের লেখা); পথ খোঁজার সময় অনুসরণ */
};

/* ধাপ ১৩: poll()-এর ঘটনা — Linux-এর একই মান */
#define VFS_POLLIN   0x0001      /* পড়ার মতো কিছু আছে (বা শেষ/EOF) */
#define VFS_POLLPRI  0x0002
#define VFS_POLLOUT  0x0004      /* আটকে না গিয়ে লেখা যাবে */
#define VFS_POLLERR  0x0008
#define VFS_POLLHUP  0x0010      /* অন্য মুখ বন্ধ */
#define VFS_POLLNVAL 0x0020      /* fd খোলা নেই */

struct vnode;
struct vfs_dirent;

struct vnode_ops {
    int64_t (*read)(struct vnode *vn, uint64_t offset, void *buf, size_t len);
    int64_t (*write)(struct vnode *vn, uint64_t offset, const void *buf, size_t len);
    int     (*truncate)(struct vnode *vn, uint64_t size);
    /* ডিরেক্টরি অপারেশন */
    int     (*lookup)(struct vnode *dir, const char *name, struct vnode **out);
    int     (*create)(struct vnode *dir, const char *name, enum vnode_type type, struct vnode **out);
    int     (*unlink)(struct vnode *dir, const char *name);
    /* index-তম এন্ট্রি; ফেরত: 1 = পাওয়া গেছে, 0 = শেষ, <0 = ত্রুটি */
    int     (*readdir)(struct vnode *dir, uint64_t index, struct vfs_dirent *out);
    /* refcount শূন্য হলে (এবং ডিরেক্টরি থেকে সরানো থাকলে) মেমোরি ফেরত */
    void    (*release)(struct vnode *vn);
    /* ধাপ ১৩ (ঐচ্ছিক): এখনই কোন ঘটনা তৈরি (VFS_POLL*), আটকে থাকে না; NULL হলে
     * সাধারণ ফাইলের মতো সবসময় পড়া/লেখা যায় ধরা হয় */
    int     (*poll)(struct vnode *vn, int events);
    /* ধাপ ১৫ক (ঐচ্ছিক): olddir/oldname → newdir/newname, একই ফাইলসিস্টেমে। newname আগে
     * থাকলে ফাইল হলে বদলে যায়, ডিরেক্টরি হলে -EEXIST। NULL হলে vfs_rename -EXDEV দেয়
     * (mv তখন কপি করে) */
    int     (*rename)(struct vnode *olddir, const char *oldname, struct vnode *newdir, const char *newname);
    /* ধাপ ১৯ছ (ঐচ্ছিক): inode-এর flag বদলানো (এখন শুধু VN_IMMUTABLE) — ডিস্কে রাখে আর
     * vn->flags হালনাগাদ করে। NULL হলে ioctl FS_IOC_SETFLAGS -EOPNOTSUPP দেয় */
    int     (*setflags)(struct vnode *vn, uint32_t flags);
    /* ধাপ ৪০ঝ (ঐচ্ছিক): chmod — অনুমতির বিট (07777) ডিস্কে রাখে আর vn->mode হালনাগাদ করে। NULL হলে
     * (FAT, exFAT, NTFS ...) chmod আগের মতো কিছু না করে সফল */
    int     (*setmode)(struct vnode *vn, uint32_t mode);
};

/* ধাপ ১৯ছ: vnode->flags (Linux-এর FS_*_FL-এর একই মান) */
#define VN_IMMUTABLE 0x00000010u   /* মোছা, নাম বদল, লেখা, truncate — সব -EPERM */
#define VN_NOBKL     0x80000000u   /* ধাপ ৩৪ঙ-৫: কার্নেলের নিজের — এই vnode-এর op নিজের lock-এ (BKL নয়); ডিস্কে যায় না */

struct mount;

struct vnode {
    enum vnode_type type;
    uint32_t mode;               /* অনুমতি বিট (এখন তথ্য হিসেবে; যাচাই ধাপ ৬-এ) */
    uint64_t size;
    uint64_t inode;              /* ফাইলসিস্টেমের ভেতরে অনন্য নম্বর */
    uint64_t mtime;              /* শেষ পরিবর্তন: UNIX সময় (সেকেন্ড, UTC); 0 = অজানা (ধাপ ৫) */
    uint32_t refcount;
    uint32_t nlink;              /* কয়টা ডিরেক্টরি এন্ট্রি এটাকে দেখায় (0 = মুছে ফেলা) */
    const struct vnode_ops *ops;
    void *fs_data;               /* ফাইলসিস্টেমের নিজস্ব তথ্য */
    struct vnode *parent;        /* ".." — ডিরেক্টরির জন্য */
    struct mount *mount;         /* এই vnode কোন mount-এর */
    struct mount *covered_by;    /* এই ডিরেক্টরির ওপর কিছু mount করা থাকলে */
    uint32_t flags;              /* ধাপ ১৯ছ: VN_IMMUTABLE ইত্যাদি (ফাইলসিস্টেম ভরে) */
    uint64_t atime;              /* ধাপ ৩৮ছ: শেষ পড়া (UNIX সময়); 0 = অজানা (তখন mtime দেখানো হয়) */
    uint64_t btime;              /* ধাপ ৩৮ছ: তৈরির সময় (birth); 0 = অজানা (পুরনো ext2 ডিস্ক) */
    void *fmap;                  /* ধাপ ৪০জ: MAP_SHARED ম্যাপ থাকলে তার বস্তু (mm/shm.c); mount-এর lock ধরে */
    /* ধাপ ৪০জ: epoll-এর EPOLLET — বাড়ে যখন নতুন ডেটা আসে (rseq) / নতুন জায়গা হয় (wseq), বা ব্যবহারকারী
     * EAGAIN/ছোট পড়া-লেখা পায়। শুধু "বদলেছে কিনা" দেখা হয় */
    volatile uint32_t rseq, wseq;
    volatile uint32_t readers;   /* ধাপ ৪২ঝ: কয়জন mount-এর lock ছাড়া এর ডেটা কপি করছে (vfs.c) */
    uint32_t uid, gid;           /* ধাপ ৪২ড: মালিক আর গ্রুপ; মালিক রাখে না এমন ফাইলসিস্টেমে (FAT, NTFS, ISO) 0 = root */
};

struct vfs_dirent {
    char name[VFS_NAME_MAX + 1];
    enum vnode_type type;
    uint64_t inode;
    uint64_t size;
};

struct vfs_stat {
    enum vnode_type type;
    uint32_t mode;
    uint64_t size;
    uint64_t inode;
    uint64_t mtime;
    uint32_t nlink;
    const char *fs_name;         /* কোন ফাইলসিস্টেমে */
    uint64_t atime, btime;       /* ধাপ ৩৮ছ: শেষ পড়া, তৈরি (0 = অজানা) */
    uint32_t dev;                /* ধাপ ৪১ঙ: কোন mount (st_dev); pipe/socket = 0 */
    uint32_t uid, gid;           /* ধাপ ৪২ড */
};

/* df-এর জন্য ফাইলসিস্টেমের জায়গার হিসাব */
struct vfs_statfs {
    uint64_t block_size;
    uint64_t total_blocks;
    uint64_t free_blocks;
    uint64_t total_inodes;
    uint64_t free_inodes;
    int      read_only;
    char     source[32];         /* যেমন "sda" বা "ram" */
};

/* ফাইলসিস্টেম ড্রাইভার */
struct filesystem {
    const char *name;
    /* নতুন instance-এর root vnode বানায় (arg ফাইলসিস্টেম-নির্ভর) */
    int (*mount)(const void *arg, struct vnode **root);
    /* ঐচ্ছিক (ধাপ ৫): জায়গার হিসাব; NULL হলে শূন্য দেখায় */
    int (*statfs)(struct vnode *root, struct vfs_statfs *out);
    /* ঐচ্ছিক (ধাপ ১১খ): kmon-এর `disks`-এর জন্য বিস্তারিত বিবরণ kprintf দিয়ে */
    void (*info)(struct vnode *root);
    /* ঐচ্ছিক (ধাপ ১৫ক): umount-এর আগে — কোনো ফাইল খোলা থাকলে -EBUSY */
    int (*umount)(struct vnode *root);
    /* ঐচ্ছিক (ধাপ ২৪ঘ): ভলিউমের নাম ("My Passport", "Windows") — না থাকলে NULL/"" */
    const char *(*label)(struct vnode *root);
};

struct mount {
    char path[VFS_PATH_MAX];
    const struct filesystem *fs;
    struct vnode *root;          /* mount করা ফাইলসিস্টেমের root */
    struct vnode *covered;       /* যে ডিরেক্টরির ওপর বসানো (/ হলে NULL) */
    /* ধাপ ১৫ক */
    char source[24];             /* ডিভাইস (sda2, nvmea1 ...) বা ফাইলসিস্টেমের নাম */
    int active;                  /* umount হলে 0 (ঘর আবার ব্যবহার হয়) */
    uint32_t base_ref;           /* mount-এর পর root-এর refcount — বেশি হলে কেউ ব্যবহার করছে */
    uint32_t dev;                /* ধাপ ৪১ঙ: stat-এর st_dev — প্রতি mount-এ নতুন নম্বর (আগে সবার ১) */
    int everyone;                /* ধাপ ৪২ঢ: FAT/exFAT পেনড্রাইভ — মালিক রাখার জায়গা নেই, সবাই সব পারে (/boot আর EFI ভাগ নয়) */
    struct block_device *bdev;   /* ধাপ ৪১ঠ: ডিস্কের ফাইলসিস্টেম হলে তার ডিভাইস, নইলে NULL */
};

/* ধাপ ৪১ঠ (ঐচ্ছিক): ফাইলের off থেকে ডিভাইসে পাশাপাশি কত বাইট (len পর্যন্ত), *dev_off = ডিভাইসে কোথায়; <=0 = জানা নেই।
 * পড়ার আগে lock ছেড়ে cache গরম করতে লাগে (vfs.c: wait_unlocked) */
typedef int64_t (*vfs_map_t)(struct vnode *vn, uint64_t off, size_t len, uint64_t *dev_off);
void vfs_map_ops(const struct vnode_ops *ops, vfs_map_t fn);
/* ধাপ ৪২ঝ: এই ফাইলসিস্টেমের ফাইল একসাথে অনেকে পড়তে পারে। fn = vfs_map_t-এর মতো, তবে 0 ফেরত মানে সাধারণ পথে পড়ো */
void vfs_share_ops(const struct vnode_ops *ops, vfs_map_t fn);
void vfs_share_wait(struct vnode *vn);           /* mount-এর lock ধরে, ডেটা বদলানোর আগে */
struct block_device *vfs_fd_bdev(int fd);        /* ধাপ ৪১ঠ: fd-র ফাইল কোন ডিস্কে (নেই = NULL) */

/* ---------- সেটআপ ---------- */
int  vfs_init(void);
int  vfs_register_filesystem(const struct filesystem *fs);
int  vfs_mount(const char *path, const char *fs_name, const void *arg);
int  vfs_umount(const char *path);           /* ধাপ ১৫ক: -EBUSY = ব্যবহার হচ্ছে */
size_t vfs_mount_count(void);
const struct mount *vfs_mount_at(size_t index);

/* ---------- ফাইল descriptor ---------- */
int     vfs_open(const char *path, int flags);
int     vfs_close(int fd);
int64_t vfs_read(int fd, void *buf, size_t len);
int64_t vfs_write(int fd, const void *buf, size_t len);
int64_t vfs_seek(int fd, int64_t offset, int whence);
/* ধাপ ৩৮গ: সাধারণ ফাইলে নির্দিষ্ট অবস্থান থেকে পড়া/লেখা (pread/pwrite) — একবার lock, f->offset ছোঁয় না।
 * সাধারণ ফাইল না হলে VFS_PIO_NOTFILE (ডাকা জায়গা আগের seek-পথে যায়) */
#define VFS_PIO_NOTFILE (-100000)
int64_t vfs_pread_file(int fd, void *buf, size_t len, uint64_t off);
int64_t vfs_vnode_read(struct vnode *vn, uint64_t off, void *buf, size_t len);   /* ধাপ ৪০ন: fcache — vfs_vn_hold(vn) ধরা অবস্থায় */
int64_t vfs_pwrite_file(int fd, const void *buf, size_t len, uint64_t off);
int     vfs_fstat(int fd, struct vfs_stat *st);
/* ডিরেক্টরি fd থেকে পরের এন্ট্রি: 1 = পাওয়া গেছে, 0 = শেষ, <0 = ত্রুটি
 * (ধাপ ৬: ডিরেক্টরিতে vfs_seek SEEK_SET/SEEK_CUR = এন্ট্রির index) */
int     vfs_readdir(int fd, struct vfs_dirent *out);
int     vfs_open_count(void);              /* সব মিলিয়ে খোলা description */

/* ---------- প্রতি-প্রসেস fd টেবিল (ধাপ ৬) ---------- */
struct vfs_fdtable;
/* চলমান থ্রেডের টেবিল যে দেয় (proc.c); NULL ফেরত দিলে কার্নেল টেবিল */
void vfs_set_fdtable_hook(struct vfs_fdtable *(*hook)(void));
struct vfs_fdtable *vfs_fdtable_create(void);
struct vfs_fdtable *vfs_fdtable_clone(void);          /* চলমান টেবিলের কপি (fork) */
void vfs_fdtable_destroy(struct vfs_fdtable *t);      /* সব fd বন্ধ করে মুক্ত */
int  vfs_fdtable_used(const struct vfs_fdtable *t);   /* NULL = কার্নেল টেবিল */
int  vfs_dup(int oldfd);
int  vfs_dup2(int oldfd, int newfd);
int  vfs_dup_from(int oldfd, int min, int cloexec);
/* ধাপ ৪০ঝ: chmod/fchmod; open(O_CREAT)-এর mode (umask 022) — নতুন ফাইলে */
int  vfs_chmod(const char *path, uint32_t mode);
int  vfs_fchmod(int fd, uint32_t mode);
/* ধাপ ৪২ঢ: অনুমতি। পথ ধরে যাওয়া, খোলা, বানানো, মোছার সময় vfs.c নিজেই দেখে — শুধু যখন পথটা ইউজারের
 * দেওয়া (sys_fs.c-র user_path থ্রেডের fs_user বসায়)। কার্নেলের নিজের vfs_open (লগ, crash, /etc/hostname) আটকায় না।
 * mode: 4 পড়া, 2 লেখা, 1 চালানো/ঢোকা, 0 = আছে কিনা। real = 1: euid নয়, আসল uid (access()) */
int  vfs_access(const char *path, int mode, int real);
/* ধাপ ৪২ড: ফাইলের মালিক। uid/gid = VFS_KEEP_ID (Linux-এর -1) মানে সেটা একই থাকে। fd >= 0 হলে path লাগে না */
#define VFS_KEEP_ID 0xFFFFFFFFu
int  vfs_chown(const char *path, uint32_t uid, uint32_t gid, int follow);
int  vfs_fchown(int fd, uint32_t uid, uint32_t gid);
typedef int (*vfs_setowner_t)(struct vnode *vn, uint32_t uid, uint32_t gid);
void vfs_setowner_ops(const struct vnode_ops *ops, vfs_setowner_t fn);
void vfs_new_owner(struct vnode *vn);     /* নতুন ফাইল: যে বানাচ্ছে তার euid/egid (কার্নেল নিজে = root) */
int  vfs_open_mode(const char *path, int flags, uint32_t mode);   /* ধাপ ৪০ছ: F_DUPFD — min বা তার পরের প্রথম খালি fd */
uint64_t vfs_lock_contended(void);
/* ধাপ ৯: ফাইলসিস্টেমের বাইরের vnode (যেমন socket) চলমান টেবিলে fd হিসেবে বসানো —
 * vnode-এর একটা ref fd নিয়ে নেয়; ফেরত fd বা -ERRNO */
int  vfs_install_vnode(struct vnode *vn, int flags);
/* fd-এর vnode (ref বাড়িয়ে; শেষে vnode_unref) — না থাকলে NULL */
struct vnode *vfs_fd_vnode(int fd);
int  vfs_fd_is_stream(int fd);                 /* ধাপ ৪১ঙ */
/* ধাপ ৪১ছ: ফাইল lock */
struct vfs_flock_req { int type, whence; int64_t start, len; int pid; };   /* type: 0 RD, 1 WR, 2 UNLCK */
int  vfs_posix_lock(int fd, int cmd, struct vfs_flock_req *r);             /* cmd: 5 GETLK, 6 SETLK, 7 SETLKW */
int  vfs_flock(int fd, int op);
int  vfs_fd_dirpath(int fd, char *out, size_t n);                           /* fchdir */
int  vfs_fd_check_wberr(int fd);                                            /* ধাপ ৪১জ: fsync -EIO */
#define VFS_TIME_OMIT (-1LL)
typedef int (*vfs_settimes_t)(struct vnode *vn, int64_t atime, int64_t mtime);   /* সেকেন্ড; VFS_TIME_OMIT = নয় */
void vfs_settimes_ops(const struct vnode_ops *ops, vfs_settimes_t fn);
int  vfs_utimes(const char *path, int fd, int64_t atime, int64_t mtime, int touch);   /* path NULL হলে fd */
/* ধাপ ৪১ঞ: symlink আর hard link — ফাইলসিস্টেম নিবন্ধন করে (struct vnode_ops বদলায় না); নেই = -EPERM */
typedef int (*vfs_symlink_t)(struct vnode *dir, const char *name, const char *target);
typedef int (*vfs_link_t)(struct vnode *dir, const char *name, struct vnode *target);
void vfs_link_ops(const struct vnode_ops *ops, vfs_symlink_t symlink_fn, vfs_link_t link_fn);
int  vfs_symlink(const char *target, const char *path);
int  vfs_link(const char *oldpath, const char *newpath);
int64_t vfs_readlink(const char *path, char *buf, size_t size);
int  vfs_lstat(const char *path, struct vfs_stat *st);          /* শেষ অংশ symlink হলে সেটাই */
int  pipe_set_nonblock(struct vnode *vn, int on);   /* ধাপ ৪১ঙ: fs/pipe.c; ১ = pipe-এর মুখ */
/* ধাপ ৪০ছ: SCM_RIGHTS — fd-এর description নিজেই (offset, flag সহ) এক প্রসেস থেকে আরেকটায়।
 * get ref বাড়ায় (না থাকলে NULL), install চলমান টেবিলে নতুন fd দেয় (নিজের ref নেয়), drop ref ছাড়ে */
struct file;
struct file *vfs_file_get(int fd);
int  vfs_file_install(struct file *f, int cloexec);
void vfs_file_drop(struct file *f);
/* ধাপ ৪০জ: epoll (fs/epoll.c) — এগুলো mount-এর lock নেয় না (বড় ফাইল লেখার সময়ও epoll_wait আটকায় না) */
struct file *vfs_file_grab(int fd);              /* vfs_file_get-এর মতোই (ধাপ ৪১স থেকে দুটোই fd_lock-এ) */
int  vfs_file_tryref(struct file *f);            /* ref বাড়ানো; বন্ধ হচ্ছে এমন হলে 0 */
int  vfs_file_poll(struct file *f, int events);  /* VFS_POLL* (ref ধরে ডাকা) */
struct vnode *vfs_file_vnode(struct file *f);
void vfs_file_watch(struct file *f, int delta);  /* কয়টা epoll-এ আছে — শেষ বন্ধে epoll_file_gone(f) */
void epoll_file_gone(struct file *f);
int  epoll_create_fd(int flags);                 /* fd বা -ERRNO; flags: O_CLOEXEC */
struct epoll_ev { uint32_t events, data[2]; };   /* Linux x86-64-এর packed epoll_event (১২ বাইট) */
int  epoll_ctl_fd(int epfd, int op, int fd, const struct epoll_ev *ev);
int  epoll_wait_fd(int epfd, struct epoll_ev *out, int max, int64_t tmo_ms);
int  eventfd_create_fd(uint32_t init, int flags);   /* fs/eventfd.c; flags: O_CLOEXEC, O_NONBLOCK, 1 = EFD_SEMAPHORE */
int  eventfd_is_vnode(const struct vnode *vn);
/* ধাপ ৪১খ: poll/select/epoll-এর অপেক্ষার চাবি (sched.h-এর sched_event_key_of) */
struct ev_set;
void vfs_vnode_key(struct vnode *vn, struct ev_set *w);   /* ডিভাইস আর pty: EVK_ANY (শুধু সাধারণ sched_event() জানায়) */
void vfs_poll_key(int fd, struct ev_set *w);
int  epoll_is_vnode(const struct vnode *vn);
void epoll_key(struct vnode *vn, struct ev_set *w);
#define VFS_KEYED_WAIT_MS 250                   /* সব fd-র চাবি জানা থাকলে এর বেশি ঘুম নয় (নিরাপত্তা); না হলে SCHED_RELAX_MS */
void eventfd_set_nonblock(struct vnode *vn, int on);
/* ধাপ ৪১স (আগে vfs_lock_hold/drop, সবার এক lock): একটা vnode-এর বা একটা ডিস্কের mount-এর lock ধরা; ফেরত যেটা ধরা হলো,
 * vfs_hold_drop দিয়ে ছাড়া। dev কোথাও mount না থাকলে vfs_lock। একটা ধরে আরেকটা নেওয়া নিষেধ (নিয়ম vfs.c-র শুরুতে) */
struct kmutex;
struct kmutex *vfs_vn_hold(const struct vnode *vn);
void vfs_vn_prefetch(const struct vnode *vn, uint64_t off, uint64_t len, struct kmutex *l);   /* ধাপ ৪৩ক: ডিস্কের অপেক্ষা l ছেড়ে */
struct kmutex *vfs_dev_hold(const struct block_device *dev);
void vfs_hold_drop(struct kmutex *l);
/* ধাপ ১৯ছ: VN_IMMUTABLE পড়া/বসানো (ফাইলসিস্টেম সমর্থন না করলে -EOPNOTSUPP) */
int vfs_getflags(int fd, uint32_t *out);
int vfs_setflags(int fd, uint32_t flags);
/* ধাপ ৩৭প: ফাইলের lblock-তম ব্লক ডিস্কের কোথায় — *disk = আসল ডিস্ক (partition-এর parent), *lba = তার sector,
 * *nsec = কয়টা sector। শুধু ext2 (অন্যটায় -EOPNOTSUPP), ফাঁকা (hole) হলে -ENOENT। ক্র্যাশ-লগের জন্য */
struct block_device;
int vfs_bmap(int fd, uint64_t lblock, struct block_device **disk, uint64_t *lba, uint32_t *nsec);
int ext2_bmap(struct vnode *vn, uint64_t lblock, struct block_device **disk, uint64_t *lba, uint32_t *nsec);
void ext2_mark_clean_all(void);             /* ধাপ ৩৭প: restart/poweroff-এর আগে (fs/ext2.c) */
/* ধাপ ১৩: fd-এর খোলার ফ্ল্যাগ (O_ACCMODE ইত্যাদি) — না থাকলে -EBADF */
int  vfs_fd_flags(int fd);
/* ধাপ ৪০গ: FD_CLOEXEC */
int  vfs_fd_get_cloexec(int fd);
int  vfs_fd_set_cloexec(int fd, int on);
void vfs_close_on_exec(void);
/* ধাপ ৩৬ঢ: F_SETFL — O_NONBLOCK আর O_APPEND বদলায় (খোলার মোড একই থাকে); socket-কেও জানায় */
int  vfs_fd_setfl(int fd, int flags);
/* ধাপ ১৩: pipe — fds[0] পড়ার মুখ, fds[1] লেখার মুখ (kernel/fs/pipe.c) */
int  vfs_pipe(int fds[2]);
/* ধাপ ১৩: fd-এ এখন কোন ঘটনা তৈরি (VFS_POLL*); খোলা না থাকলে VFS_POLLNVAL */
int  vfs_poll_fd(int fd, int events);
/* ধাপ ৩৪ঙ-৪: এই op টেবিলের vnode BKL ছাড়া চলতে পারে (নিজের অবস্থা mount-এর lock/নিজের lock-এ) —
 * ফাইলসিস্টেম mount-এ, pipe/unix তৈরির সময় জানায়; বাকিদের op-এ vfs নিজে BKL নেয় */
void vfs_nobkl_ops(const struct vnode_ops *ops);
/* ধাপ ৪১ছ: readdir-এর অবস্থান মোছায় না-বদলানো একটা সংখ্যা (*pos; ০ = শুরু; fn নিজে পরেরটায় সরায়)। আগে শুধু "কত নম্বর"
 * (ops->readdir) — পড়তে পড়তে মুছলে প্রতি দুটোয় একটা বাদ পড়ত (৫০০টায় ২৫৬টা মুছত)। ফাইলসিস্টেম mount-এ নিবন্ধন করে;
 * না করলে আগের readdir */
typedef int (*vfs_readdir_pos_t)(struct vnode *dir, uint64_t *pos, struct vfs_dirent *out);
void vfs_readdir_pos_ops(const struct vnode_ops *ops, vfs_readdir_pos_t fn);
/* ধাপ ১৩: খোলা fd-এর মাপ বদলানো (ftruncate) */
int  vfs_ftruncate(int fd, uint64_t size);

/* ---------- পাথ অপারেশন ---------- */
int vfs_stat(const char *path, struct vfs_stat *st);
int vfs_mkdir(const char *path);
int vfs_mkdir_mode(const char *path, uint32_t mode);   /* ধাপ ৪২ড: mode & ~umask; mode 0 = আগের 0755 */
int vfs_mkdir_p(const char *path);            /* মাঝের সব ডিরেক্টরিও বানায় */
int vfs_unlink(const char *path);             /* ফাইল বা ডিভাইস */
int vfs_rmdir(const char *path);              /* খালি ডিরেক্টরি */
int vfs_rename(const char *oldpath, const char *newpath);   /* ধাপ ১৫ক */
int vfs_truncate(const char *path, uint64_t size);
int vfs_statfs(const char *path, struct vfs_statfs *st);   /* যে mount-এ path আছে তার হিসাব */

/* ফাইলসিস্টেম ড্রাইভারদের জন্য */
int  vfs_lookup(const char *path, struct vnode **out);   /* refcount বাড়ায় */
void vnode_ref(struct vnode *vn);
void vnode_unref(struct vnode *vn);

/* সহায়ক: পাথের শেষ অংশ আলাদা করা ("/a/b/c" → parent "/a/b", name "c") */
int vfs_split_path(const char *path, char *parent, size_t parent_size, char *name, size_t name_size);

#endif
