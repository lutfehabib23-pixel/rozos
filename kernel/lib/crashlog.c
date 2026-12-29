/* rozOS — ধাপ ৩৭প: ক্র্যাশ-লগ (কার্নেল প্যানিকের শেষ কথা ডিস্কে)
 *
 * সমস্যা: প্যানিকে সিস্টেম থামে; /var/log/kernel.log-এ klogd ২ সেকেন্ড পরপর লেখে, তাই শেষ মুহূর্ত আর প্যানিকের
 * বার্তা কখনো ডিস্কে পৌঁছায় না — আবার চালু করলে কী হয়েছিল জানা যায় না।
 *
 * উপায়: বুটে (klogd) /var/log/crash.dump — ৬৪ KiB, আগে থেকে ব্লক বরাদ্দ করা, ডিস্কে sync করা, তারপর chattr +i
 * (মোছা/লেখা/নাম বদল যায় না, তাই ব্লকগুলো অন্য ফাইল পায় না)। তার ব্লকগুলো আসল ডিস্কের কোন sector-এ (vfs_bmap)
 * মনে রাখা হয়। প্যানিকে ফাইলসিস্টেম/cache/lock কিছুই না ছুঁয়ে সরাসরি ডিস্কের ড্রাইভারের panic_write দিয়ে
 * (ইন্টারাপ্ট বন্ধ — polling; ড্রাইভারের lock অন্য কেউ ধরে থাকলে লেখা হয় না) কার্নেল লগের শেষ অংশ ওই sector-এ।
 * পরের বুটে klogd তা পেলে /var/log/crash.log-এ যোগ করে, সতর্কবার্তা দেয়, তারপর dump আবার খালি করে।
 *
 * শুধু ext2 ফাইলসিস্টেম আর SATA (AHCI) / NVMe ডিস্কে; USB ডিস্কে নয় (প্যানিকের সময় USB চালানো নিরাপদ নয়)।
 * লেখা ব্যর্থ হলেও প্যানিকের বার্তা আগেই পর্দায় — ক্ষতি নেই। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/vfs.h>
#include <rozos/journal.h>                              /* ধাপ ৪১থ: fs_sync */
#include <rozos/block.h>
#include <rozos/printf.h>
#include <rozos/string.h>
#include <rozos/errno.h>
#include <rozos/timer.h>
#include <rozos/crashlog.h>

#define CRASH_DUMP   "/var/log/crash.dump"
#define CRASH_LOG    "/var/log/crash.log"
#define CRASH_SIZE   (64 * 1024)
#define CRASH_HDR    64                     /* প্রথম লাইন: "ROZCRASH1 <len> <sum>\n", ফাঁকা দিয়ে ভরা */
#define CRASH_MAXRUN 128                    /* ব্লক (১ KiB ব্লকে ৬৪টা) */
#define CRASH_LOG_MAX (256 * 1024)          /* crash.log এর বেশি হলে নতুন করে */

size_t klog_read(uint64_t from, char *out, size_t len, uint64_t *next);
uint64_t klog_total(void);

static struct block_device *cdisk;
static uint64_t clba[CRASH_MAXRUN];
static uint32_t cnsec[CRASH_MAXRUN];
static int cruns, armed, saving;
static char cbuf[CRASH_SIZE];               /* বুটে পড়া আর প্যানিকে লেখার বাফার (প্যানিকে kmalloc নয়) */

static uint32_t sum32(const char *p, size_t n)
{
    uint32_t s = 0x9E3779B9u;
    size_t i;
    for (i = 0; i < n; i++) s = (s << 5) + s + (uint8_t)p[i];
    return s;
}

/* আগের বুটের প্যানিক থাকলে crash.log-এ */
static void collect_previous(void)
{
    int fd = vfs_open(CRASH_DUMP, O_RDONLY), lfd;
    int64_t n;
    unsigned long len = 0, sum = 0;
    const char *p;
    if (fd < 0) return;
    n = vfs_read(fd, cbuf, sizeof(cbuf));
    vfs_close(fd);
    if (n < CRASH_HDR || memcmp(cbuf, "ROZCRASH1 ", 10) != 0) return;
    p = cbuf + 10;
    while (*p >= '0' && *p <= '9') len = len * 10 + (unsigned long)(*p++ - '0');
    if (*p++ != ' ') return;
    while (*p >= '0' && *p <= '9') sum = sum * 10 + (unsigned long)(*p++ - '0');
    if (len == 0 || len > (unsigned long)(n - CRASH_HDR) || sum != sum32(cbuf + CRASH_HDR, len)) {
        kprintf("[crash] %s has a damaged record - ignored\n", CRASH_DUMP);
        return;
    }
    lfd = vfs_open(CRASH_LOG, O_WRONLY | O_CREAT | O_APPEND);
    if (lfd >= 0) {
        struct vfs_stat st;
        if (vfs_fstat(lfd, &st) == 0 && st.size > CRASH_LOG_MAX) {   /* বড় হলে নতুন করে */
            vfs_close(lfd);
            lfd = vfs_open(CRASH_LOG, O_WRONLY | O_CREAT | O_TRUNC);
        }
    }
    if (lfd >= 0) {
        static const char sep[] = "\n======== kernel panic in an earlier boot (last kernel messages) ========\n";
        vfs_write(lfd, sep, sizeof(sep) - 1);
        vfs_write(lfd, cbuf + CRASH_HDR, (size_t)len);
        vfs_write(lfd, "\n", 1);
        vfs_close(lfd);
    }
    kprintf("[WARN] the previous boot ended in a KERNEL PANIC - its last messages are in %s\n", CRASH_LOG);
}

/* বুটে (klogd থেকে, /var/log তৈরি হওয়ার পরে) */
void crashlog_boot(void)
{
    int fd, i, nblk;
    uint32_t fl = 0;
    struct block_device *d0 = NULL;
    collect_previous();

    /* আগের বারের +i সরিয়ে খালি ৬৪ KiB লেখা (ব্লক বরাদ্দ, কোনো ফাঁক নয়) */
    fd = vfs_open(CRASH_DUMP, O_RDONLY);
    if (fd >= 0) {
        if (vfs_getflags(fd, &fl) == 0 && (fl & VN_IMMUTABLE)) vfs_setflags(fd, 0);
        vfs_close(fd);
    }
    fd = vfs_open(CRASH_DUMP, O_WRONLY | O_CREAT);
    if (fd < 0) { kprintf("[crash] crash log not armed: cannot create %s (%d)\n", CRASH_DUMP, fd); return; }
    memset(cbuf, 0, sizeof(cbuf));
    memcpy(cbuf, "ROZCRASH0 (empty - written only on a kernel panic)\n", 52);
    if (vfs_write(fd, cbuf, sizeof(cbuf)) != (int64_t)sizeof(cbuf)) {
        vfs_close(fd);
        kprintf("[crash] crash log not armed: cannot write %s\n", CRASH_DUMP);
        return;
    }
    vfs_close(fd);
    fs_sync(NULL);                                     /* cache-এ পুরোনো কিছু না থাকে (পরে আমাদের লেখা ঢাকবে না) */

    fd = vfs_open(CRASH_DUMP, O_RDONLY);
    if (fd < 0) return;
    cruns = 0;
    for (i = 0, nblk = 0; nblk * 512 < CRASH_SIZE && cruns < CRASH_MAXRUN; i++) {
        struct block_device *d;
        uint64_t lba;
        uint32_t ns;
        int r = vfs_bmap(fd, (uint64_t)i, &d, &lba, &ns);
        if (r < 0 || (d0 && d != d0)) {
            vfs_close(fd);
            if (r == -EOPNOTSUPP) kprintf("[crash] crash log not armed: /var/log is not on an ext2 disk\n");
            else kprintf("[crash] crash log not armed: block map failed (%d)\n", r);
            return;
        }
        d0 = d;
        clba[cruns] = lba;
        cnsec[cruns] = ns;
        cruns++;
        nblk += (int)(ns * (d->sector_size ? d->sector_size : 512) / 512);
    }
    if (nblk * 512 < CRASH_SIZE || !d0 || !d0->ops || !d0->ops->panic_write || d0->read_only) {
        vfs_close(fd);
        kprintf("[crash] crash log not armed: the disk (%s) cannot be written during a panic\n", d0 ? d0->name : "?");
        return;
    }
    vfs_setflags(fd, VN_IMMUTABLE);                       /* মোছা যাবে না — ব্লক অন্য ফাইলকে যায় না */
    vfs_close(fd);
    cdisk = d0;
    armed = 1;
    kprintf("[crash] crash log armed: a kernel panic is saved to %s (disk %s)\n", CRASH_DUMP, cdisk->name);
}

/* kpanic থেকে: বার্তা পর্দায় দেখানোর পরে */
void crashlog_panic_save(void)
{
    uint64_t tot, from;
    size_t n, pos;
    int i;
    uint32_t sum;
    char *b = cbuf;
    if (!armed || saving) return;
    saving = 1;
    memset(cbuf, 0, sizeof(cbuf));
    tot = klog_total();
    from = tot > (uint64_t)(CRASH_SIZE - CRASH_HDR) ? tot - (CRASH_SIZE - CRASH_HDR) : 0;
    n = klog_read(from, cbuf + CRASH_HDR, CRASH_SIZE - CRASH_HDR, NULL);
    sum = sum32(cbuf + CRASH_HDR, n);
    ksnprintf(cbuf, CRASH_HDR, "ROZCRASH1 %lu %lu\n", (unsigned long)n, (unsigned long)sum);
    for (i = (int)strlen(cbuf); i < CRASH_HDR - 1; i++) cbuf[i] = ' ';
    cbuf[CRASH_HDR - 1] = '\n';
    kprintf("Saving the crash log to disk %s... ", cdisk->name);
    for (i = 0, pos = 0; i < cruns && pos < CRASH_SIZE; i++) {
        int r = cdisk->ops->panic_write(cdisk, clba[i], cnsec[i], b + pos);
        if (r < 0) {
            kprintf("failed (%d)\n", r);
            return;
        }
        pos += (size_t)cnsec[i] * (cdisk->sector_size ? cdisk->sector_size : 512);
    }
    kprintf("done - after restarting, see %s\n", CRASH_LOG);
}

int crashlog_armed(void) { return armed; }
