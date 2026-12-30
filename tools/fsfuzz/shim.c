/* rozOS fs fuzz harness: kernel API shim over an in-memory disk image (host, ASan) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>

struct block_device {
    char name[16]; char model[41]; uint32_t sector_size; uint64_t sector_count;
    const void *ops; void *driver_data; uint64_t reads, writes, cache_hits, cache_misses;
    struct block_device *parent; uint64_t start_lba; uint32_t part_number; char part_type[24];
    char part_label[40]; char table[8]; uint32_t partitions; int read_only; int removable;
    char pad[256];
};
static uint8_t *img; static size_t img_size; static struct block_device dev;
int quiet = 1;
struct block_device *block_find(const char *n) { (void)n; return &dev; }
int block_is_read_only(struct block_device *d) { (void)d; return 0; }
int block_read_bytes(struct block_device *d, uint64_t off, void *buf, size_t len)
{ (void)d; if (off > img_size || len > img_size - off) return -22; memcpy(buf, img + off, len); return 0; }
int block_write_bytes(struct block_device *d, uint64_t off, const void *buf, size_t len)
{ (void)d; if (off > img_size || len > img_size - off) return -22; memcpy(img + off, buf, len); return 0; }
int block_write_direct(struct block_device *d, uint64_t off, const void *buf, size_t len) { return block_write_bytes(d, off, buf, len); }
static int dev_flush(struct block_device *d) { (void)d; return 0; }   /* ৪১থ: ডিস্কের নিজের cache-এর FLUSH */
static int dev_rd(struct block_device *d, uint64_t lba, uint32_t n, void *b) { return block_read_bytes(d, lba * 512, b, (size_t)n * 512); }
static int dev_wr(struct block_device *d, uint64_t lba, uint32_t n, const void *b) { return block_write_direct(d, lba * 512, b, (size_t)n * 512); }
static const struct { int (*read)(struct block_device *, uint64_t, uint32_t, void *); int (*write)(struct block_device *, uint64_t, uint32_t, const void *);
                      int (*flush)(struct block_device *); void *panic; } dev_ops = { dev_rd, dev_wr, dev_flush, NULL };
void block_batch_begin(void) {} void block_batch_end(void) {}
int block_sync(struct block_device *d) { (void)d; return 0; }
void *kmalloc(size_t n) { return n > (256u << 20) ? NULL : malloc(n ? n : 1); }
void *kzalloc(size_t n) { return n > (256u << 20) ? NULL : calloc(1, n ? n : 1); }
void kfree(void *p) { free(p); }
int kprintf(const char *f, ...) { va_list a; if (quiet) return 0; va_start(a, f); vprintf(f, a); va_end(a); return 0; }
int64_t clock_unix_time(void) { return 1766000000; }
int kernel_cmdline_has(const char *w) { (void)w; return 0; }
uint64_t timer_uptime_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
void clock_format(int64_t t, char *b, size_t n) { snprintf(b, n, "%lld", (long long)t); }
struct rtm { int year, month, day, hour, minute, second; };
void clock_to_tm(int64_t t, struct rtm *tm) { (void)t; memset(tm, 0, sizeof(*tm)); tm->year = 2026; tm->month = 12; tm->day = 18; }
void random_get(void *b, size_t n) { memset(b, 0x5a, n); }
void vfs_nobkl_ops(const void *o) { (void)o; }

/* vnode (layout from rozos/vfs.h) */
struct vnode_ops;
struct vnode { int type; uint32_t mode; uint64_t size, inode, mtime; uint32_t refcount, nlink;
               const struct vnode_ops *ops; void *fs_data; struct vnode *parent; void *mount, *covered_by; uint32_t flags; };
struct vfs_dirent { char name[256]; int type; uint64_t inode, size; };
struct vnode_ops {
    int64_t (*read)(struct vnode *, uint64_t, void *, size_t);
    int64_t (*write)(struct vnode *, uint64_t, const void *, size_t);
    int (*truncate)(struct vnode *, uint64_t);
    int (*lookup)(struct vnode *, const char *, struct vnode **);
    int (*create)(struct vnode *, const char *, int, struct vnode **);
    int (*unlink)(struct vnode *, const char *);
    int (*readdir)(struct vnode *, uint64_t, struct vfs_dirent *);
    void (*release)(struct vnode *);
    int (*poll)(struct vnode *, int);
    int (*rename)(struct vnode *, const char *, struct vnode *, const char *);
    int (*setflags)(struct vnode *, uint32_t);
};
void vnode_ref(struct vnode *v) { if (v) v->refcount++; }
void vnode_unref(struct vnode *v)
{ if (!v || !v->refcount) return; if (--v->refcount == 0 && v->nlink == 0 && v->ops && v->ops->release) v->ops->release(v); }
struct filesystem { const char *name; int (*mount)(const void *, struct vnode **); void *statfs, *info; int (*umount)(struct vnode *); void *label; };
extern const struct filesystem ext2_filesystem, fat_filesystem, exfat_filesystem, ntfs_filesystem;
extern const struct filesystem iso9660_filesystem __attribute__((weak));   /* ধাপ ৪১ল: শুধু run.sh-এ থাকে */

static long ops; static uint8_t rbuf[65536];
static void walk(struct vnode *d, int depth, int write)
{
    struct vfs_dirent e; uint64_t i;
    for (i = 0; i < 400; i++) {
        struct vnode *c = NULL;
        int r = d->ops->readdir(d, i, &e);
        ops++;
        if (r <= 0) break;
        e.name[255] = 0;
        if (d->ops->lookup(d, e.name, &c) < 0 || !c) continue;
        if (c->type == 2 /*VNODE_DIR*/) { if (depth < 6) walk(c, depth + 1, write); }
        else { uint64_t off; for (off = 0; off < (1u << 20); off += sizeof(rbuf)) if (c->ops->read(c, off, rbuf, sizeof(rbuf)) <= 0) break;
               if (write && c->ops->write && (i & 3) == 0) { c->ops->write(c, 100, "hello", 5); c->ops->truncate(c, 3000); } }
        vnode_unref(c);
    }
    if (write && d->ops->create) {
        struct vnode *n = NULL, *m = NULL;
        if (d->ops->create(d, "fz_new.txt", 1, &n) == 0 && n) {
            static uint8_t big[70000]; memset(big, 'z', sizeof big);
            n->ops->write(n, 0, big, sizeof big); n->ops->truncate(n, 10); vnode_unref(n);
            d->ops->unlink(d, "fz_new.txt");
        }
        if (d->ops->create(d, "fz_dir", 2, &m) == 0 && m) { vnode_unref(m); d->ops->unlink(d, "fz_dir"); }
    }
}
static void on_alarm(int s) { (void)s; fprintf(stderr, "HANG (timeout)\n"); _exit(3); }
int main(int argc, char **argv)
{
    const struct filesystem *fs; struct vnode *root = NULL; FILE *f; int r, write = argc > 3 && argv[3][0] == 'w';
    if (argc < 3) return 2;
    fs = !strcmp(argv[1], "ext2") ? &ext2_filesystem : !strcmp(argv[1], "fat") ? &fat_filesystem :
         !strcmp(argv[1], "exfat") ? &exfat_filesystem : !strcmp(argv[1], "iso9660") ? &iso9660_filesystem : &ntfs_filesystem;
    if (getenv("FZ_LOUD")) quiet = 0;
    f = fopen(argv[2], "rb"); if (!f) return 2;
    fseek(f, 0, SEEK_END); img_size = ftell(f); fseek(f, 0, SEEK_SET);
    img = malloc(img_size); if (fread(img, 1, img_size, f) != img_size) return 2; fclose(f);
    strcpy(dev.name, "fz"); dev.ops = &dev_ops; dev.sector_size = 512; dev.sector_count = img_size / 512;
    signal(SIGALRM, on_alarm); alarm(atoi(getenv("FZ_TIMEOUT") ? getenv("FZ_TIMEOUT") : "10"));
    r = fs->mount("fz", &root);
    if (r < 0 || !root) { printf("mount %d\n", r); return 0; }
    if (getenv("FZ_POP")) {                     /* populate: a dir, nested dir, files (kept) */
        struct vnode *d = NULL, *d2 = NULL, *n = NULL; int k; char nm[32]; static uint8_t big[200000];
        memset(big, 'p', sizeof big);
        if (root->ops->create(root, "Some Folder", 2, &d) == 0) {
            if (d->ops->create(d, "inner", 2, &d2) == 0) { if (d2->ops->create(d2, "big.dat", 1, &n) == 0) { n->ops->write(n, 0, big, sizeof big); vnode_unref(n); } vnode_unref(d2); }
            for (k = 0; k < 30; k++) { snprintf(nm, sizeof nm, "file number %d.txt", k); if (d->ops->create(d, nm, 1, &n) == 0) { n->ops->write(n, 0, nm, strlen(nm)); vnode_unref(n); } }
            vnode_unref(d);
        }
    }
    walk(root, 0, write);
    printf("ok ops=%ld\n", ops);
    if (argc > 4) { f = fopen(argv[4], "wb"); fwrite(img, 1, img_size, f); fclose(f); }
    return 0;
}

/* ধাপ ৪১ঠ: ড্রাইভারের নতুন নিবন্ধন (৪১ছ-৪১ঠ) — এখানে লাগে না, শুধু link হতে */
int clock_tz_offset_min(void) { return 360; }
void vfs_readdir_pos_ops(const void *o, void *f) { (void)o; (void)f; }
void vfs_settimes_ops(const void *o, void *f) { (void)o; (void)f; }
void vfs_link_ops(const void *o, void *a, void *b) { (void)o; (void)a; (void)b; }
void vfs_setowner_ops(const void *o, void *f) { (void)o; (void)f; }                  /* ধাপ ৪২ড */
void vfs_new_owner(struct vnode *v) { (void)v; }                                     /* ডাকার আগেই 0 = root */
void vfs_map_ops(const void *o, void *f) { (void)o; (void)f; }
void vfs_share_ops(const void *o, void *f) { (void)o; (void)f; }                     /* ধাপ ৪২ঝ */

/* ধাপ ৪১ঢ: fsck-এর "#নম্বর" নাম */
int ksnprintf(char *b, size_t n, const char *f, ...) { va_list a; int r; va_start(a, f); r = vsnprintf(b, n, f, a); va_end(a); return r; }

/* ধাপ ৪১থ: journal.c — থ্রেড নেই, commit ডাকা জায়গাতেই হয় */
static int lock_depth;
void *vfs_dev_hold(const void *d) { (void)d; lock_depth++; return &lock_depth; }   /* ধাপ ৪১স: mount-এর lock */
void vfs_hold_drop(void *l) { (void)l; lock_depth--; }
void kmutex_lock(void *m) { (void)m; }                                             /* ছোট তালিকার lock (journal.c, ext2.c) */
void kmutex_unlock(void *m) { (void)m; }
uint32_t block_dev_err_seq(struct block_device *d) { (void)d; return 0; }
int sched_can_sleep(void) { return 0; }
void sched_sleep_ms(uint64_t ms) { (void)ms; }
void *sched_create_kthread(const char *n, void *f, void *a) { (void)n; (void)f; (void)a; return NULL; }
void sched_wq_wait(volatile uint64_t *g, uint64_t s, uint64_t ms) { (void)g; (void)s; (void)ms; fprintf(stderr, "HANG (wait)\n"); _exit(3); }
void sched_wq_wake(volatile uint64_t *g) { (*g)++; }
