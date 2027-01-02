/* rozOS — rozinstall: পুরো একটা ডিস্কে (যেমন USB HDD) rozOS বসানো (ধাপ ৩০ক)
 *
 *   rozinstall               প্রশ্ন করে করে (ডিস্ক বাছাই → নতুন ইনস্টল বা Upgrade → নিশ্চিত)
 *   rozinstall -l            ডিস্কের তালিকা
 *   rozinstall --root-mib N  root ভাগের মাপ MiB-এ (ডিফল্ট ১০০ GiB; ছোট ডিস্কে পরীক্ষার জন্য)
 *   rozinstall --no-journal  নতুন ইনস্টলে root ভাগে journal ছাড়া, সাধারণ ext2 (ধাপ ৪১র: journal এখন ডিফল্ট; পরে:
 *                            `journal add/remove`)। --journal (৪১ধ) আগের মতো চলে
 *   ধাপ ৩০খ — প্রশ্ন ছাড়া (জানালার installer `rozinstall-gui` এভাবে চালায়):
 *   rozinstall --disk sdb --fresh --confirm sdb [--root-mib N] [--machine]
 *   rozinstall --disk sdb --upgrade --confirm upgrade [--machine]
 *     --confirm-এ নতুন ইনস্টলে ডিস্কের নামই, Upgrade-এ "upgrade" — না মিললে কিছুই হয় না।
 *     --account (ধাপ ৪২ai, শুধু --fresh): নতুন সিস্টেমের প্রথম অ্যাকাউন্ট, stdin-এ ৬ লাইনে (rozauthd --setup দেখো); ডিস্ক
 *     মোছার আগেই যাচাই হয়। না দিলে প্রথম চালুতে আগের মতো rozsetup জিজ্ঞেস করে। বসানো ব্যর্থ হলেও ইনস্টল ঠিক থাকে।
 *     --machine: অগ্রগতি যন্ত্রের পড়ার মতো সারিতেও ("@stage …", "@pct N", "@done", "@error …")।
 *     ধাপ ৩৬ছ: আরও "@all N" (পুরো কাজের %, কখনো পেছায় না) আর "@info …" (MiB/ফাইল/বাকি লেখা)।
 *   ধাপ ৩০খ: টার্মিনালে টাইপ করা উত্তর পর্দায় দেখায় (rozOS-এর কনসোল নিজে দেখায় না), Backspace চলে।
 *
 * নতুন ইনস্টল (ডিস্কের সব মুছে):
 *   GPT — ১ "rozOS boot" EFI System, FAT32, ২৫৬ MiB  (Limine UEFI, kernel, rescue initrd, মেনু)
 *         ২ "rozOS root" Linux data, ext2 + journal (ext3), ১০০ GiB (rozOS নিজে)
 *         ৩ "rozOS data" Microsoft basic data, exFAT, বাকিটা (Windows-ও পড়ে-লেখে; ১ GiB-এর কম হলে নেই)
 *         শেষ "BIOS boot" sector 34–2047 (ধাপ ৩৬ছ; Limine-এর BIOS stage 2, ফাইলসিস্টেম নয়)
 *   GPT-র disk GUID নতুন (র‍্যান্ডম) — এটাই "disk id": কার্নেল যে ডিস্ক থেকে বুট হলো তারই
 *   "rozOS root" নেয় (ধাপ ৩০ক), তাই একসাথে দুটো rozOS ডিস্ক থাকলেও গোলমাল নেই।
 * Upgrade (আগের rozOS-এর ডিস্কে): ফরম্যাট নয় — সিস্টেমের ফাইল নতুন করে লেখা, কিন্তু /home আর
 *   নিজের সেটিং (/etc/rozos.conf, rozpkg.conf, hosts, resolv.conf, passwd, group, console-font —
 *   persistence-এর একই তালিকা) থাকলে হাত দেওয়া হয় না; rozpkg-এর প্যাকেজ মোছে না। boot ভাগে নতুন
 *   factory kernel, rescue initrd, Limine; মেনু factory-তে ফেরে (নিজের kernel: পরে `kinstall -m`)।
 *
 * সিস্টেম কোথা থেকে: ISO থেকে বুট হলে /dev/bootinitrd (ISO-র পুরো initrd, হুবহু); ডিস্ক থেকে বুট হলে
 * (initrd তখন ছোট rescue) চলমান "/" কপি (/dev /tmp /mnt /boot বাদে) — এই কম্পিউটারের কপি।
 * boot ভাগের ফাইল আসে /usr/share/rozinstall/ থেকে (factory kernel, rescue initrd, BOOTX64.EFI,
 * limine.conf-এর ছাঁচ, ধাপ ৩৬ছ থেকে limine-bios.sys)।
 * ধাপ ৩৬ছ — BIOS বুটও: boot ভাগে limine-bios.sys, তারপর /bin/limine (Limine-এর নিজের installer,
 *   rozOS-এর জন্য বানানো) `bios-install /dev/sdX` — MBR-এর বুট কোড আর "BIOS boot" ভাগে stage 2।
 *   Upgrade-এ "BIOS boot" ভাগ না থাকলে GPT-র ফাঁকা ঘরে যোগ হয় (sector 34 থেকে প্রথম ভাগের আগ পর্যন্ত
 *   ফাঁকা থাকলে; নইলে শুধু UEFI)। BIOS-এর কাজ ব্যর্থ হলে সতর্কবার্তা, UEFI ঠিকই থাকে।
 *
 * কার্নেল থেকে লাগে (ধাপ ৩০ক): rozos_diskctl (তালিকা, partition আবার পড়া, ext2 বানানো),
 * /dev/bootinitrd। FAT32 আর exFAT এখানেই বানানো হয় (/dev/sdXN-এ সরাসরি লিখে)।
 *
 * ধাপ ৩৬ড — ISO ফাইল থেকে (পেন ড্রাইভ ছাড়া):
 *   rozinstall --iso-info FILE              ISO যাচাই: "@iso VERSION MiB" (বা "@error …")
 *   rozinstall --iso FILE --self --confirm upgrade [--machine]
 *       যে rozOS ডিস্ক থেকে চলছে সেটাকেই আপডেট — দুই ধাপে: এখন ISO-র initrd.tar → /.rozupgrade
 *       (একই root ভাগে) আর নতুন boot ফাইল /boot-এ; শেষে চিহ্ন /.rozupgrade/.ROZUPGRADE-READY।
 *       পরের চালুতে init (কিছু চলার আগে) ফাইলগুলো জায়গায় বসায় (/home আর নিজের সেটিং থাকে),
 *       তারপর নতুন init চালায়। চলমান সিস্টেমে লেখা হয় না।
 *   rozinstall --iso FILE --disk sdb --fresh|--upgrade ...   অন্য ডিস্কে, সিস্টেম ISO থেকে
 *   ISO পড়া এখানেই (ISO9660: boot/initrd.tar আর boot/rozos.elf, কপি নয় — সরাসরি পড়ে)। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/mount.h>
#include <sys/random.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <sys/statfs.h>
#include <rozos.h>
#include <rozauth.h>
#include <rozsetup.h>
#include "rozinstall-upcase.h"

#define VERSION      "1.2"
#define SECTOR       512u
#define MIB          (1024ull * 1024ull)
#define GIB          (1024ull * MIB)
#define BOOT_MIB     256ull
#define ROOT_DEFAULT (100ull * GIB)
#define DATA_MIN     (1ull * GIB)
#define MIN_DISK     (2ull * GIB)
#define MAXD         64
#define MNT_ROOT     "/mnt/.rozinstall-root"
#define MNT_BOOT     "/mnt/.rozinstall-boot"
#define SHARE        "/usr/share/rozinstall"
#define BUFSZ        (256 * 1024)
#define STAGE_DIR    "/.rozupgrade"                       /* ধাপ ৩৬ড: init-এও একই নাম */
#define STAGE_READY  STAGE_DIR "/.ROZUPGRADE-READY"

static struct rozos_diskinfo dk[MAXD];
static int ndk;
static unsigned long long root_bytes = ROOT_DEFAULT;
static unsigned char *iobuf;                       /* BUFSZ, ফাঁকা লেখা আর কপির জন্য */
static unsigned long want_journal = ROZOS_MKEXT2_JOURNAL;   /* ধাপ ৪১ধ; ৪১র: ডিফল্ট, --no-journal দিলে 0 */
static int journal_asked;                          /* ধাপ ৪১র: --journal লেখা হয়েছে */
static int machine;                                /* ধাপ ৩০খ: --machine */

/* ---------- ছোট সাহায্য ---------- */

static void die(const char *fmt, const char *a)
{
    if (machine) {
        printf("\n@error ");
        printf(fmt, a ? a : "");
        printf("\n");
        fflush(stdout);
    }
    fprintf(stderr, "\nrozinstall: ");
    fprintf(stderr, fmt, a ? a : "");
    fprintf(stderr, "\n");
    exit(1);
}

static void size_str(unsigned long long b, char *out, size_t n)
{
    if (b >= GIB) snprintf(out, n, "%llu.%llu GiB", b / GIB, (b % GIB) * 10 / GIB);
    else snprintf(out, n, "%llu MiB", b / MIB);
}

/* ধাপ ৩৬ছ: পুরো কাজের অগ্রগতি — প্রতিটা ধাপ মোটের একটা অংশ (base থেকে base+span %) */
static int ph_base, ph_span, all_shown = -1;

static void phase(int base, int span) { ph_base = base; ph_span = span; }

static void all_pct(int stage_pct)
{
    int a;
    if (stage_pct < 0) stage_pct = 0;
    if (stage_pct > 100) stage_pct = 100;
    a = ph_base + ph_span * stage_pct / 100;
    if (a < all_shown) a = all_shown;                  /* কখনো পেছায় না */
    all_shown = a;
    if (machine) printf("@all %d\n", a);
}

/* ধাপ ৩০খ: যন্ত্রের জন্য ধাপের নাম (--machine) */
static void stage(const char *text)
{
    printf("%s\n", text);
    if (machine) { printf("@stage %s\n", text); all_pct(0); }
    fflush(stdout);
}

static void ask(const char *q, char *ans, size_t n)
{
    size_t l;
    printf("%s", q);
    fflush(stdout);
    if (isatty(0)) {                               /* ধাপ ৩০খ: নিজে দেখানো (কনসোল দেখায় না) */
        rozos_tty_raw(0, 1);                       /* ধাপ ৩৮প: টার্মিনাল এখন নিজেও দেখায় — নিজেরটাই রাখা */
        l = 0;
        for (;;) {
            unsigned char c;
            if (read(0, &c, 1) != 1) break;
            if (c == '\r' || c == '\n') break;
            if (c == 8 || c == 127) {
                if (l) { l--; printf("\b \b"); fflush(stdout); }
                continue;
            }
            if (c == 3) { rozos_tty_raw(0, 0); printf("^C\n"); exit(1); }   /* Ctrl+C */
            if (c < 32 || l + 1 >= n) continue;
            ans[l++] = (char)c;
            putchar(c);
            fflush(stdout);
        }
        ans[l] = '\0';
        rozos_tty_raw(0, 0);
        printf("\n");
    } else if (!fgets(ans, (int)n, stdin)) { ans[0] = '\0'; return; }
    l = strlen(ans);
    while (l && (ans[l - 1] == '\n' || ans[l - 1] == '\r' || ans[l - 1] == ' ')) ans[--l] = '\0';
}

static void put16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void put32(unsigned char *p, unsigned long v)
{
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}
static void put64(unsigned char *p, unsigned long long v) { put32(p, (unsigned long)v); put32(p + 4, (unsigned long)(v >> 32)); }

static unsigned long crc_tab[256];
static unsigned long crc32_buf(const unsigned char *p, size_t n)
{
    unsigned long c = 0xFFFFFFFFul;
    size_t i;
    if (!crc_tab[1]) {
        unsigned long k, v;
        int j;
        for (k = 0; k < 256; k++) {
            v = k;
            for (j = 0; j < 8; j++) v = (v & 1) ? 0xEDB88320ul ^ (v >> 1) : v >> 1;
            crc_tab[k] = v;
        }
    }
    for (i = 0; i < n; i++) c = crc_tab[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return (c ^ 0xFFFFFFFFul) & 0xFFFFFFFFul;
}

static void random_bytes(unsigned char *p, size_t n)
{
    size_t got = 0;
    while (got < n) {
        ssize_t r = getrandom(p + got, n - got, 0);
        if (r <= 0) { while (got < n) p[got++] = (unsigned char)(rand() ^ time(NULL)); break; }
        got += (size_t)r;
    }
}

/* "C12A7328-F81F-11D2-BA4B-00A0C93EC93B" → ডিস্কের বাইট-ক্রম (প্রথম তিন অংশ little-endian) */
static void guid_parse(const char *s, unsigned char *g)
{
    unsigned char raw[16];
    int i = 0, k;
    for (; *s && i < 16; s++) {
        int hi, lo;
        if (*s == '-') continue;
        hi = (*s >= 'A') ? (*s - 'A' + 10) : (*s - '0');
        s++;
        lo = (*s >= 'A') ? (*s - 'A' + 10) : (*s - '0');
        raw[i++] = (unsigned char)(hi * 16 + lo);
    }
    g[0] = raw[3]; g[1] = raw[2]; g[2] = raw[1]; g[3] = raw[0];
    g[4] = raw[5]; g[5] = raw[4]; g[6] = raw[7]; g[7] = raw[6];
    for (k = 8; k < 16; k++) g[k] = raw[k];
}

static void guid_random(unsigned char *g)
{
    random_bytes(g, 16);
    g[7] = (unsigned char)((g[7] & 0x0F) | 0x40);   /* version 4 (তৃতীয় অংশ LE-তে বাইট 7) */
    g[8] = (unsigned char)((g[8] & 0x3F) | 0x80);   /* variant */
}

static void guid_str(const unsigned char *g, char *out)
{
    sprintf(out, "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
            g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
}

/* ---------- ডিভাইসে লেখা ---------- */

static int open_dev(const char *name, int wr)
{
    char path[32];
    int fd;
    snprintf(path, sizeof(path), "/dev/%s", name);
    fd = open(path, wr ? O_RDWR : O_RDONLY);
    if (fd < 0) die("cannot open %s", path);
    return fd;
}

static void pwrite_all(int fd, const void *buf, size_t n, unsigned long long off)
{
    const unsigned char *p = buf;
    while (n) {
        ssize_t w = pwrite(fd, p, n, (off_t)off);
        if (w <= 0) {
            fprintf(stderr, "\nrozinstall: write error at byte %llu: %s\n", off, strerror(errno));
            exit(1);
        }
        p += w; n -= (size_t)w; off += (unsigned long long)w;
    }
}

static void zero_range(int fd, unsigned long long off, unsigned long long len)
{
    memset(iobuf, 0, BUFSZ);
    while (len) {
        size_t n = len > BUFSZ ? BUFSZ : (size_t)len;
        pwrite_all(fd, iobuf, n, off);
        off += n; len -= n;
    }
}

/* ---------- ডিস্কের তালিকা ---------- */

static void load_disks(void)
{
    long n = rozos_diskctl(ROZOS_DISK_LIST, NULL, dk, sizeof(dk));
    if (n < 0) die("this kernel cannot list disks (needs rozOS 0.31 or newer): %s", strerror(errno));
    ndk = (int)n;
}

/* mounts: "src path fs kind label" সারি; ডিস্কের (বা তার partition-এর) mount-এর পথ বের করা */
static char mounts_buf[8192];
static int disk_mounts(const char *disk, char paths[][128], int max, int *root_here)
{
    char *line, *save = NULL;
    long n = rozos_mounts(mounts_buf, sizeof(mounts_buf) - 1);
    int cnt = 0;
    size_t dl = strlen(disk);
    *root_here = 0;
    if (n < 0) return 0;
    mounts_buf[n] = '\0';
    for (line = strtok_r(mounts_buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char src[64], path[128];
        if (sscanf(line, "%63s %127s", src, path) != 2) continue;
        if (strncmp(src, disk, dl) || (src[dl] && (src[dl] < '0' || src[dl] > '9'))) continue;
        if (!strcmp(path, "/") || !strcmp(path, "/boot")) *root_here = 1;
        if (cnt < max) { strncpy(paths[cnt], path, 127); paths[cnt][127] = '\0'; cnt++; }
    }
    return cnt;
}

static int has_rozos(const char *disk, char *boot, char *root)
{
    int i, b = 0, r = 0;
    for (i = 0; i < ndk; i++) {
        if (strcmp(dk[i].parent, disk) || dk[i].offline) continue;
        if (!strcmp(dk[i].part_label, "rozOS boot")) { strcpy(boot, dk[i].name); b = 1; }
        if (!strcmp(dk[i].part_label, "rozOS root")) { strcpy(root, dk[i].name); r = 1; }
    }
    return b && r;
}

static void list_disks(int numbered, int *map, int *count)
{
    int i, k = 0;
    for (i = 0; i < ndk; i++) {
        struct rozos_diskinfo *d = &dk[i];
        char sz[32], paths[8][128], what[160];
        int root_here = 0, j, np = 0;
        if (d->part_number || d->offline) continue;
        size_str(d->sector_count * d->sector_size, sz, sizeof(sz));
        disk_mounts(d->name, paths, 8, &root_here);
        what[0] = '\0';
        for (j = 0; j < ndk; j++) {
            if (strcmp(dk[j].parent, d->name) || dk[j].offline) continue;
            if (np++ < 4) {
                size_t l = strlen(what);
                snprintf(what + l, sizeof(what) - l, "%s%s", np > 1 ? ", " : "",
                         dk[j].part_label[0] ? dk[j].part_label : dk[j].part_type);
            }
        }
        if (!np) snprintf(what, sizeof(what), "empty (no partitions)");
        if (numbered) {
            printf("  %d) ", k + 1);
            if (map) map[k] = i;
        } else printf("  ");
        printf("%-7s %-24.24s %11s  %-4s %s\n", d->name, d->model[0] ? d->model : "-", sz,
               d->removable ? "USB" : "", what);
        if (root_here) printf("             ^ rozOS is running from this disk now - cannot install here\n");
        else if (d->read_only) printf("             ^ read-only (Settings > Disks > Allow writing)\n");
        k++;
    }
    if (count) *count = k;
}

/* ---------- GPT ---------- */

struct part_plan { unsigned long long start, count; const char *type, *name; unsigned char guid[16]; };

static void write_gpt(int fd, unsigned long long nsec, struct part_plan *pp, int np, unsigned char *disk_guid)
{
    unsigned char *ent = calloc(128, 128), hdr[512], mbr[512];
    unsigned long ecrc;
    unsigned long long last_usable = nsec - 34;
    int i, k;
    if (!ent) die("out of memory%s", "");
    for (i = 0; i < np; i++) {
        unsigned char *e = ent + i * 128;
        guid_parse(pp[i].type, e);
        memcpy(e + 16, pp[i].guid, 16);
        put64(e + 32, pp[i].start);
        put64(e + 40, pp[i].start + pp[i].count - 1);
        put64(e + 48, 0);
        for (k = 0; pp[i].name[k] && k < 36; k++) put16(e + 56 + k * 2, (unsigned char)pp[i].name[k]);
    }
    ecrc = crc32_buf(ent, 128 * 128);
    /* protective MBR */
    memset(mbr, 0, sizeof(mbr));
    mbr[446 + 1] = 0x00; mbr[446 + 2] = 0x02; mbr[446 + 3] = 0x00;
    mbr[446 + 4] = 0xEE;
    mbr[446 + 5] = 0xFF; mbr[446 + 6] = 0xFF; mbr[446 + 7] = 0xFF;
    put32(mbr + 446 + 8, 1);
    put32(mbr + 446 + 12, nsec - 1 > 0xFFFFFFFFull ? 0xFFFFFFFFul : (unsigned long)(nsec - 1));
    mbr[510] = 0x55; mbr[511] = 0xAA;
    /* আগের table-এর চিহ্ন মোছা: শুরু আর শেষের ১ MiB */
    zero_range(fd, 0, MIB);
    zero_range(fd, (nsec - 2048) * SECTOR, MIB);
    pwrite_all(fd, mbr, 512, 0);
    for (k = 0; k < 2; k++) {                          /* k 0 = মূল, 1 = শেষের কপি */
        unsigned long long my = k ? nsec - 1 : 1, alt = k ? 1 : nsec - 1, elba = k ? nsec - 33 : 2;
        memset(hdr, 0, sizeof(hdr));
        memcpy(hdr, "EFI PART", 8);
        put32(hdr + 8, 0x00010000ul);
        put32(hdr + 12, 92);
        put64(hdr + 24, my);
        put64(hdr + 32, alt);
        put64(hdr + 40, 34);
        put64(hdr + 48, last_usable);
        memcpy(hdr + 56, disk_guid, 16);
        put64(hdr + 72, elba);
        put32(hdr + 80, 128);
        put32(hdr + 84, 128);
        put32(hdr + 88, ecrc);
        put32(hdr + 16, crc32_buf(hdr, 92));
        pwrite_all(fd, ent, 128 * 128, elba * SECTOR);
        pwrite_all(fd, hdr, 512, my * SECTOR);
    }
    free(ent);
    fsync(fd);
}

/* ---------- FAT32 (boot ভাগ) — cluster ১ sector, mkdisk.sh-এর `mkfs.fat -F 32 -s 1`-এর মতো ---------- */

static void mkfs_fat32(const char *dev, unsigned long long start_lba, unsigned long long nsec, const char *label)
{
    int fd = open_dev(dev, 1);
    unsigned char bs[512], fsi[512], fat0[512], root[512];
    unsigned long rsv = 32, fatsz, clusters, id;
    unsigned long long tmp1, tmp2;
    char lab[12];
    int i;
    tmp1 = nsec - rsv;
    tmp2 = (256ull * 1 + 2) / 2;
    fatsz = (unsigned long)((tmp1 + tmp2 - 1) / tmp2);
    clusters = (unsigned long)((nsec - rsv - 2ull * fatsz) / 1);
    if (clusters < 65525) die("boot partition too small for FAT32%s", "");
    snprintf(lab, sizeof(lab), "%-11.11s", label);
    random_bytes((unsigned char *)&id, sizeof(id));

    memset(bs, 0, sizeof(bs));
    bs[0] = 0xEB; bs[1] = 0x58; bs[2] = 0x90;
    memcpy(bs + 3, "ROZOS   ", 8);
    put16(bs + 11, 512);
    bs[13] = 1;                                        /* sector/cluster */
    put16(bs + 14, (unsigned)rsv);
    bs[16] = 2;                                        /* FAT কয়টা */
    bs[21] = 0xF8;
    put16(bs + 24, 63);
    put16(bs + 26, 255);
    put32(bs + 28, (unsigned long)start_lba);
    put32(bs + 32, (unsigned long)nsec);
    put32(bs + 36, fatsz);
    put32(bs + 44, 2);                                 /* root cluster */
    put16(bs + 48, 1);                                 /* FSInfo */
    put16(bs + 50, 6);                                 /* backup boot */
    bs[64] = 0x80;
    bs[66] = 0x29;
    put32(bs + 67, id);
    memcpy(bs + 71, lab, 11);
    memcpy(bs + 82, "FAT32   ", 8);
    bs[510] = 0x55; bs[511] = 0xAA;

    memset(fsi, 0, sizeof(fsi));
    put32(fsi, 0x41615252ul);
    put32(fsi + 484, 0x61417272ul);
    put32(fsi + 488, clusters - 1);                    /* root-এর ১টা বাদে সব খালি */
    put32(fsi + 492, 3);
    put32(fsi + 508, 0xAA550000ul);

    memset(fat0, 0, sizeof(fat0));
    put32(fat0, 0x0FFFFFF8ul);
    put32(fat0 + 4, 0x0FFFFFFFul);
    put32(fat0 + 8, 0x0FFFFFFFul);                     /* root ডিরেক্টরি: এক cluster, শেষ */

    memset(root, 0, sizeof(root));
    memcpy(root, lab, 11);
    root[11] = 0x08;                                   /* volume label */

    zero_range(fd, 0, (unsigned long long)(rsv + 2ull * fatsz + 1) * 512);
    pwrite_all(fd, bs, 512, 0);
    pwrite_all(fd, fsi, 512, 512);
    pwrite_all(fd, bs, 512, 6 * 512);
    pwrite_all(fd, fsi, 512, 7 * 512);
    for (i = 0; i < 2; i++) pwrite_all(fd, fat0, 512, (unsigned long long)(rsv + (unsigned long)i * fatsz) * 512);
    pwrite_all(fd, root, 512, (unsigned long long)(rsv + 2ull * fatsz) * 512);
    fsync(fd);
    close(fd);
}

/* ---------- exFAT (data ভাগ) — Microsoft-এর exFAT নিয়ম (২০১৯-এর খোলা spec) ---------- */

static unsigned long exfat_sum_byte(unsigned long s, unsigned char b)
{
    return (((s & 1) ? 0x80000000ul : 0) + (s >> 1) + b) & 0xFFFFFFFFul;
}

static void mkfs_exfat(const char *dev, unsigned long long start_lba, unsigned long long nsec, const char *label)
{
    int fd = open_dev(dev, 1);
    const unsigned spc_shift = 8;                      /* ১২৮ KiB cluster (Windows-এর ২৫৬ GB+ ডিফল্ট) */
    const unsigned long spc = 1ul << spc_shift, csize = spc * 512;
    unsigned long fat_off = 2048, fat_len, heap_off, clusters, bitmap_bytes, bm_clu, up_clu = 1, root_clu;
    unsigned long c, upsum = 0, bootsum = 0, serial;
    unsigned char *boot = calloc(12, 512), *up = malloc(131072 + 8), dir[512];
    unsigned short *tab = malloc(65536 * sizeof(unsigned short));
    unsigned long upsize = 0;
    unsigned char *fatbuf = calloc(1, 4096);
    int i, k;
    size_t j;
    if (!boot || !up || !fatbuf || !tab) die("out of memory%s", "");
    /* ক্লাস্টার সংখ্যা: FAT-এর মাপ নিজের ওপর নির্ভর করে — দুবার হিসাব */
    clusters = (unsigned long)((nsec - fat_off) / spc);
    fat_len = (unsigned long)(((unsigned long long)(clusters + 2) * 4 + 511) / 512);
    heap_off = ((fat_off + fat_len + spc - 1) / spc) * spc;
    clusters = (unsigned long)((nsec - heap_off) / spc);
    bitmap_bytes = (clusters + 7) / 8;
    bm_clu = (bitmap_bytes + csize - 1) / csize;
    if (clusters < bm_clu + 4) die("data partition too small for exFAT%s", "");
    up_clu = 1;                                        /* সংকুচিত টেবিল ~৬ KB < এক cluster */
    root_clu = 2 + bm_clu + up_clu;
    random_bytes((unsigned char *)&serial, sizeof(serial));

    /* up-case টেবিল, spec-এর সংকুচিত রূপে (Windows-এর mkfs-এর মতো): নিজের-মতো-থাকা অক্ষরের
     * লম্বা সারি = 0xFFFF আর সারির দৈর্ঘ্য। (সংকোচন ছাড়া ১২৮ KiB-ও বৈধ, কিন্তু exfatprogs-এর
     * fsck তার মাপ ১৬-বিটে ধরে ভুল বলে — তাই সংকুচিত।) কার্নেলের exfat.c দুটোই পড়ে। */
    for (c = 0; c < 65536; c++) tab[c] = (unsigned short)c;
    for (j = 0; j < sizeof(upcase_runs) / sizeof(upcase_runs[0]); j++) {
        for (k = 0; k < upcase_runs[j].count; k++) {
            unsigned ch = upcase_runs[j].first + (unsigned)k * upcase_runs[j].step;
            tab[ch] = (unsigned short)((int)ch + upcase_runs[j].delta);
        }
    }
    for (c = 0; c < 65536;) {
        unsigned long run = 0;
        while (c + run < 65536 && tab[c + run] == c + run) run++;
        if (run >= 3) {
            put16(up + upsize, 0xFFFF); put16(up + upsize + 2, (unsigned)(run > 0xFFFF ? 0xFFFF : run));
            upsize += 4;
            c += run > 0xFFFF ? 0xFFFF : run;
        } else {
            put16(up + upsize, tab[c]);
            upsize += 2;
            c++;
        }
    }
    for (c = 0; c < upsize; c++) upsum = exfat_sum_byte(upsum, up[c]);

    /* boot অঞ্চল: sector 0 = boot, 1-8 = extended boot, 9 = OEM, 10 = খালি, 11 = checksum */
    memcpy(boot, "\xEB\x76\x90" "EXFAT   ", 11);
    put64(boot + 64, start_lba);
    put64(boot + 72, nsec);
    put32(boot + 80, fat_off);
    put32(boot + 84, fat_len);
    put32(boot + 88, heap_off);
    put32(boot + 92, clusters);
    put32(boot + 96, root_clu);
    put32(boot + 100, serial);
    put16(boot + 104, 0x0100);                         /* রিভিশন ১.০০ */
    put16(boot + 106, 0);                              /* VolumeFlags */
    boot[108] = 9;                                     /* ৫১২ বাইট sector */
    boot[109] = (unsigned char)spc_shift;
    boot[110] = 1;                                     /* FAT একটা */
    boot[111] = 0x80;
    boot[112] = 0;                                     /* PercentInUse */
    for (j = 120; j < 510; j++) boot[j] = 0xF4;        /* boot code: hlt */
    boot[510] = 0x55; boot[511] = 0xAA;
    for (i = 1; i <= 8; i++) { boot[i * 512 + 510] = 0x55; boot[i * 512 + 511] = 0xAA; }
    for (j = 0; j < 11 * 512; j++) {
        if (j == 106 || j == 107 || j == 112) continue;
        bootsum = exfat_sum_byte(bootsum, boot[j]);
    }
    for (j = 0; j < 512; j += 4) put32(boot + 11 * 512 + j, bootsum);

    /* শুরুর অঞ্চল আর FAT শূন্য, তারপর boot (মূল + কপি) */
    zero_range(fd, 0, (unsigned long long)(fat_off + fat_len) * 512);
    pwrite_all(fd, boot, 12 * 512, 0);
    pwrite_all(fd, boot, 12 * 512, 12 * 512);

    /* FAT: 0, 1 বিশেষ; তারপর bitmap, up-case, root-এর শিকল */
    {
        unsigned long chain_start[3], chain_len[3], e;
        unsigned long long fat_byte = (unsigned long long)fat_off * 512;
        chain_start[0] = 2; chain_len[0] = bm_clu;
        chain_start[1] = 2 + bm_clu; chain_len[1] = up_clu;
        chain_start[2] = root_clu; chain_len[2] = 1;
        memset(fatbuf, 0, 4096);
        put32(fatbuf, 0xFFFFFFF8ul);
        put32(fatbuf + 4, 0xFFFFFFFFul);
        for (i = 0; i < 3; i++) {
            for (e = 0; e < chain_len[i]; e++) {
                unsigned long cl = chain_start[i] + e, v = (e + 1 == chain_len[i]) ? 0xFFFFFFFFul : cl + 1;
                unsigned long long pos = (unsigned long long)cl * 4;
                if (pos + 4 <= 4096) put32(fatbuf + pos, v);
                else {                                 /* (খুব বড় bitmap — আলাদা লেখা) */
                    unsigned char b4[4];
                    put32(b4, v);
                    pwrite_all(fd, b4, 4, fat_byte + pos);
                }
            }
        }
        pwrite_all(fd, fatbuf, 4096 < (size_t)fat_len * 512 ? 4096 : (size_t)fat_len * 512, fat_byte);
    }

    /* cluster heap: bitmap (ব্যবহৃত cluster-এ ১), up-case, root */
    {
        unsigned long used = bm_clu + up_clu + 1, b;
        unsigned long long heap_byte = (unsigned long long)heap_off * 512;
        zero_range(fd, heap_byte, (unsigned long long)bm_clu * csize);
        memset(fatbuf, 0, 4096);
        for (b = 0; b < used; b++) fatbuf[b >> 3] |= (unsigned char)(1u << (b & 7));
        pwrite_all(fd, fatbuf, (used + 7) / 8, heap_byte);
        zero_range(fd, heap_byte + (unsigned long long)bm_clu * csize, (unsigned long long)up_clu * csize);
        pwrite_all(fd, up, upsize, heap_byte + (unsigned long long)bm_clu * csize);
        zero_range(fd, heap_byte + (unsigned long long)(root_clu - 2) * csize, csize);
        memset(dir, 0, sizeof(dir));
        dir[0] = 0x83;                                 /* Volume Label */
        for (k = 0; label[k] && k < 11; k++) put16(dir + 2 + k * 2, (unsigned char)label[k]);
        dir[1] = (unsigned char)k;
        dir[32] = 0x81;                                /* Allocation Bitmap */
        dir[33] = 0;
        put32(dir + 32 + 20, 2);
        put64(dir + 32 + 24, bitmap_bytes);
        dir[64] = 0x82;                                /* Up-case Table */
        put32(dir + 64 + 4, upsum);
        put32(dir + 64 + 20, 2 + bm_clu);
        put64(dir + 64 + 24, upsize);
        pwrite_all(fd, dir, 512, heap_byte + (unsigned long long)(root_clu - 2) * csize);
    }
    fsync(fd);
    close(fd);
    free(boot);
    free(up);
    free(tab);
    free(fatbuf);
}

/* ---------- ফাইল কপি ---------- */

static int upgrade_mode;
static unsigned long long copy_total, copy_done;
static long files_done, files_kept;
static time_t last_shown;
static int quiet;                                  /* boot ভাগের ছোট ফাইলে অগ্রগতি নয় */

static void progress(const char *what)
{
    time_t now = time(NULL);
    if (quiet || (now == last_shown && (!copy_total || copy_done < copy_total))) return;
    last_shown = now;
    if (machine && copy_total) {
        unsigned long long p = copy_done * 100 / copy_total;
        printf("@pct %llu %ld\n", p, files_done);
        all_pct((int)p);
        printf("@info %llu of %llu MiB, %ld files%s\n", copy_done / MIB, copy_total / MIB, files_done,
               files_kept ? " (your own files kept)" : "");
        fflush(stdout);
        return;
    }
    if (copy_total)
        printf("\r  %s %3llu%%  %llu / %llu MiB, %ld files   ", what, copy_done * 100 / copy_total,
               copy_done / MIB, copy_total / MIB, files_done);
    else
        printf("\r  %s %llu MiB, %ld files   ", what, copy_done / MIB, files_done);
    fflush(stdout);
}

/* persistence-এর (kernel/main.c persist_keep) একই তালিকা: আগে থাকলে Upgrade-এ বদলায় না */
static int keep_path(const char *p)
{
    static const char *const keep[] = {
        "/etc/rozos.conf", "/etc/rozpkg.conf", "/etc/hosts", "/etc/resolv.conf", "/etc/passwd",
        "/etc/group", "/etc/shadow", "/etc/console-font", NULL
    };
    int i;
    if (!strncmp(p, "/home/", 6)) return 1;
    for (i = 0; keep[i]; i++) if (!strcmp(p, keep[i])) return 1;
    return 0;
}

static void mkdir_p(const char *path, int mode)
{
    char tmp[1024];
    size_t i;
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (i = 1; tmp[i]; i++) {
        if (tmp[i] == '/') { tmp[i] = '\0'; mkdir(tmp, 0755); tmp[i] = '/'; }
    }
    mkdir(tmp, mode);
}

/* src fd থেকে n বাইট dst পথে (n < 0 = শেষ পর্যন্ত) */
static void copy_fd_to(int in, const char *dst, long long n, int mode)
{
    int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, mode & 0777 ? mode & 0777 : 0644);
    if (out < 0) {
        fprintf(stderr, "\nrozinstall: cannot create %s: %s\n", dst, strerror(errno));
        exit(1);
    }
    while (n != 0) {
        size_t want = (n < 0 || n > BUFSZ) ? BUFSZ : (size_t)n;
        ssize_t r = read(in, iobuf, want), w = 0;
        if (r < 0) die("read error: %s", strerror(errno));
        if (r == 0) {
            if (n > 0) die("unexpected end of the system image%s", "");
            break;
        }
        while (w < r) {
            ssize_t x = write(out, iobuf + w, (size_t)(r - w));
            if (x <= 0) { fprintf(stderr, "\nrozinstall: write %s: %s\n", dst, strerror(errno)); exit(1); }
            w += x;
        }
        copy_done += (unsigned long long)r;
        if (n > 0) n -= r;
        progress("copying");
    }
    if (close(out) < 0) die("close: %s", strerror(errno));
    files_done++;
}

static void skip_bytes(int in, long long n)
{
    while (n > 0) {
        ssize_t r = read(in, iobuf, n > BUFSZ ? BUFSZ : (size_t)n);
        if (r <= 0) die("unexpected end of the system image%s", "");
        n -= r;
        copy_done += (unsigned long long)r;
    }
}

static unsigned long long octal(const unsigned char *p, int n)
{
    unsigned long long v = 0;
    int i;
    for (i = 0; i < n && (p[i] == ' ' || p[i] == '0' || (p[i] >= '1' && p[i] <= '7')); i++)
        if (p[i] != ' ') v = v * 8 + (unsigned)(p[i] - '0');
    return v;
}

/* USTAR (কার্নেলের initrd-এর একই ফরম্যাট) → dest; ধাপ ৩৬ড: in = খোলা fd (ISO-র ভেতরের জায়গায়) */
static void extract_tar_fd(int in, const char *dest, unsigned long long size)
{
    unsigned char h[512];
    copy_total = size;
    copy_done = 0;
    for (;;) {
        char name[256], full[1200], rel[300], link[101];
        unsigned long long fsize;
        int mode, typ;
        size_t l;
        ssize_t r = read(in, h, 512);
        if (r != 512) break;
        copy_done += 512;
        if (!h[0]) break;                                  /* শেষ (শূন্য ব্লক) */
        if (h[345]) {
            snprintf(name, sizeof(name), "%.155s/%.100s", (char *)h + 345, (char *)h);
        } else {
            snprintf(name, sizeof(name), "%.100s", (char *)h);
        }
        fsize = octal(h + 124, 12);
        mode = (int)octal(h + 100, 8);
        typ = h[156];
        snprintf(link, sizeof(link), "%.100s", (char *)h + 157);
        /* "./bin/x" → "/bin/x" */
        { const char *p = name; while (p[0] == '.' && p[1] == '/') p += 2; while (*p == '/') p++;
          snprintf(rel, sizeof(rel), "/%s", p); }
        l = strlen(rel);
        while (l > 1 && rel[l - 1] == '/') rel[--l] = '\0';
        snprintf(full, sizeof(full), "%s%s", dest, strcmp(rel, "/") ? rel : "");
        if (typ == '5') {
            mkdir_p(full, mode & 0777 ? mode & 0777 : 0755);
        } else if (typ == '0' || typ == '\0') {
            if (upgrade_mode && keep_path(rel) && access(full, F_OK) == 0) {
                skip_bytes(in, (long long)fsize);
                files_kept++;
            } else {
                copy_fd_to(in, full, (long long)fsize, mode);
            }
            if (fsize % 512) skip_bytes(in, (long long)(512 - fsize % 512));
        } else if (typ == '1') {                           /* hard link: আগের ফাইলের কপি */
            char from[1200];
            const char *p = link;
            int src;
            while (p[0] == '.' && p[1] == '/') p += 2;
            while (*p == '/') p++;
            snprintf(from, sizeof(from), "%s/%s", dest, p);
            src = open(from, O_RDONLY);
            if (src >= 0) { unsigned long long keep_done = copy_done; copy_fd_to(src, full, -1, mode);
                            copy_done = keep_done; close(src); }
        } else {
            skip_bytes(in, (long long)((fsize + 511) / 512 * 512));   /* symlink ইত্যাদি rozOS-এ নেই */
        }
        progress("copying");
    }
    copy_done = copy_total;
    progress("copying");
    printf("\n");
}

static void extract_tar(const char *image, const char *dest, unsigned long long size)
{
    int in = open(image, O_RDONLY);
    if (in < 0) die("cannot open %s", image);
    extract_tar_fd(in, dest, size);
    close(in);
}

/* ================= ধাপ ৩৬ড: ISO ফাইল ================= */
static int iso_fd = -1;
static unsigned long long iso_tar_off, iso_tar_size, iso_elf_off, iso_elf_size;
static char iso_version[48];

/* ধাপ ৪১র: ISO-র rozOS 0.41.15-এর আগের (বা অজানা) হলে তার কার্নেল journal লেখে না, 0.41.13-এর আগেরটা বিদ্যুৎ যাওয়া
 * journal-সহ ডিস্ক mount-ই করতে পারে না — তাই তখন ডিফল্ট journal নয় */
static int iso_no_journal(const char *v)
{
    int a, b, c;
    if (sscanf(v, "%d.%d.%d", &a, &b, &c) != 3) return 1;
    return a * 1000000 + b * 1000 + c < 41015;
}

static unsigned long le32(const unsigned char *p)
{
    return (unsigned long)p[0] | (unsigned long)p[1] << 8 | (unsigned long)p[2] << 16 | (unsigned long)p[3] << 24;
}

/* ISO9660-এর নাম ("INITRD.TAR;1") আর চাওয়া নাম ("initrd.tar") মেলে কিনা */
static int iso_name_eq(const unsigned char *n, int len, const char *want)
{
    int i;
    size_t wl = strlen(want);
    for (i = 0; i < len; i++) if (n[i] == ';') { len = i; break; }   /* ";1" বাদ */
    while (len > 0 && n[len - 1] == '.') len--;                     /* "NAME." → "NAME" */
    if ((size_t)len != wl) return 0;
    for (i = 0; i < len; i++) {
        int a = n[i], b = (unsigned char)want[i];
        if (a >= 'a' && a <= 'z') a -= 32;
        if (b >= 'a' && b <= 'z') b -= 32;
        if (a != b) return 0;
    }
    return 1;
}

/* path ("boot/initrd.tar") → ISO-র ভেতরে কোথায় (বাইট) আর কত বড়; 0 = পাওয়া গেছে */
static int iso_find(int fd, const char *path, unsigned long long *off, unsigned long long *size)
{
    unsigned char pvd[2048], *dir = NULL;
    unsigned long long ext, len;
    char comp[128];
    const char *p = path;
    if (pread(fd, pvd, 2048, 16 * 2048) != 2048 || pvd[0] != 1 || memcmp(pvd + 1, "CD001", 5)) return -1;
    ext = le32(pvd + 156 + 2);
    len = le32(pvd + 156 + 10);
    while (*p) {
        const char *sl = strchr(p, '/');
        size_t cl = sl ? (size_t)(sl - p) : strlen(p);
        unsigned long long o = 0;
        int found = 0;
        if (cl >= sizeof(comp)) return -1;
        memcpy(comp, p, cl);
        comp[cl] = 0;
        if (len > 4 * MIB) return -1;
        free(dir);
        dir = malloc((size_t)len);
        if (!dir || pread(fd, dir, (size_t)len, (off_t)(ext * 2048)) != (ssize_t)len) { free(dir); return -1; }
        while (o + 34 <= len) {
            unsigned rl = dir[o];
            if (!rl) { o = (o / 2048 + 1) * 2048; continue; }      /* এই sector শেষ */
            if (o + rl > len) break;
            if (dir[o + 32] && iso_name_eq(dir + o + 33, dir[o + 32], comp)) {
                ext = le32(dir + o + 2);
                len = le32(dir + o + 10);
                found = 1;
                break;
            }
            o += rl;
        }
        if (!found) { free(dir); return -1; }
        p += cl;
        while (*p == '/') p++;
    }
    free(dir);
    *off = ext * 2048;
    *size = len;
    return 0;
}

/* ISO খোলা আর যাচাই: rozOS-এর ISO (boot/initrd.tar, boot/rozos.elf), কার্নেল থেকে সংস্করণ */
static void iso_open(const char *file)
{
    unsigned char buf[65536];
    unsigned long long pos = 0;
    iso_fd = open(file, O_RDONLY);
    if (iso_fd < 0) die("cannot open the ISO file: %s", strerror(errno));
    if (iso_find(iso_fd, "boot/initrd.tar", &iso_tar_off, &iso_tar_size) < 0 ||
        iso_find(iso_fd, "boot/rozos.elf", &iso_elf_off, &iso_elf_size) < 0)
        die("this is not a rozOS ISO (no boot/initrd.tar and boot/rozos.elf inside)%s", "");
    if (iso_tar_size < 24 * MIB) die("the system image in this ISO is too small - a broken ISO?%s", "");
    snprintf(iso_version, sizeof(iso_version), "unknown");
    while (pos < iso_elf_size) {                       /* কার্নেলের "0.36.12-phase36m" লেখা খোঁজা */
        ssize_t r = pread(iso_fd, buf, sizeof(buf), (off_t)(iso_elf_off + pos));
        unsigned char *m;
        if (r < 16) break;
        for (m = buf; (m = memchr(m, '-', (size_t)(buf + r - m))) != NULL && m + 6 < buf + r; m++) {
            unsigned char *a = m, *b = m + 6;
            if (memcmp(m, "-phase", 6)) continue;
            while (a > buf && ((a[-1] >= '0' && a[-1] <= '9') || a[-1] == '.')) a--;
            while (b < buf + r && ((*b >= '0' && *b <= '9') || (*b >= 'a' && *b <= 'z'))) b++;
            if (m - a >= 5 && b - a < (long)sizeof(iso_version)) {
                memcpy(iso_version, a, (size_t)(b - a));
                iso_version[b - a] = 0;
                pos = iso_elf_size;
                break;
            }
        }
        if (pos < iso_elf_size) pos += (unsigned long long)r > 64 ? (unsigned long long)r - 64 : (unsigned long long)r;
    }
}

/* চলমান "/" → dest (ডিস্ক থেকে বুট হলে); /dev /tmp /mnt /boot আর অন্য mount বাদ */
/* ধাপ ৪২ak: শুধু এই চলমান সিস্টেমের ফাইল, কপি হয় না। crash.dump মোছা আর বদলানো বন্ধ (immutable): অন্য rozOS ডিস্কে কপি দিয়ে Upgrade
 * সেখানে এসে মাঝপথে থামত; প্রতিটা সিস্টেম নিজেরটা বানায় */
static int skip_file(const char *rel)
{
    return !strcmp(rel, "/etc/.rozos-persist") || !strcmp(rel, "/etc/rozos-live") || !strcmp(rel, "/var/log/crash.dump");
}
/* ধাপ ৪২al: কপি দিয়ে অন্য rozOS ডিস্ক Upgrade: সেই ডিস্কের মানুষদের জিনিস সেখানেই থাকে, এই পিসির ফাইল, WiFi পাসওয়ার্ড,
 * জোড়া লাগানো Bluetooth বা হিসাব সেখানে যায় না। ISO থেকে Upgrade-এও এগুলো আসে না (ISO-তে নেই)। নতুন করে বসালে আগের মতোই সব যায় */
static int skip_own(const char *rel)
{
    static const char *const own[] = {
        "/home", "/var/log", "/var/lib/rozfaces", "/var/lib/rozmove", "/var/lib/rozauth", "/var/lib/rozupdate",
        "/etc/wifi", "/etc/bluetooth", "/etc/printers.conf", "/etc/print.conf", "/etc/firewall.conf",
        "/etc/rozupdate.conf", "/etc/rozos-volume", "/etc/autostart-disabled", NULL
    };
    int i;
    if (!upgrade_mode) return 0;
    for (i = 0; own[i]; i++) if (!strcmp(rel, own[i])) return 1;
    return 0;
}
static int skip_top(const char *rel)
{
    static const char *const skip[] = { "/dev", "/tmp", "/mnt", "/boot", "/proc", "/sys", NULL };
    int i;
    for (i = 0; skip[i]; i++) if (!strcmp(rel, skip[i])) return 1;
    return skip_file(rel) || skip_own(rel);
}

/* ধাপ ৪২ap: readdir/opendir-এর ভুল — অর্ধেক পড়া ফোল্ডার নিয়ে চুপচাপ এগোলে অসম্পূর্ণ rozOS বসত।
 * tree_size-ও দেখে, তাই সাধারণত কপি শুরুর আগেই ধরা পড়ে */
static void check_read(const char *src)
{
    if (errno == EIO) die("cannot read all of %s (I/O error) - the running disk is damaged, see help fsck", src);
}

static void clone_dir(const char *rel, const char *dest)
{
    char src[1024], dst[1200];
    DIR *d;
    struct dirent *e;
    snprintf(src, sizeof(src), "%s", rel[0] ? rel : "/");
    d = opendir(src);
    if (!d) { check_read(src); return; }
    while ((errno = 0, e = readdir(d))) {
        char crel[1024];
        struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(crel, sizeof(crel), "%s/%s", rel, e->d_name);
        if (skip_top(crel)) {
            snprintf(dst, sizeof(dst), "%s%s", dest, crel);
            if (!skip_file(crel) && !skip_own(crel)) mkdir_p(dst, 0755);   /* খালি ফোল্ডার থাকুক */
            continue;
        }
        if (stat(crel, &st) < 0) continue;
        snprintf(dst, sizeof(dst), "%s%s", dest, crel);
        if (S_ISDIR(st.st_mode)) {
            mkdir_p(dst, st.st_mode & 0777);
            if (st.st_uid || st.st_gid) lchown(dst, st.st_uid, st.st_gid);   /* ধাপ ৪২ণ: /home/NAME তার মালিকেরই থাকে */
            if (st.st_mode & 07022) chmod(dst, st.st_mode & 07777);          /* /home/Public 1777 থাকে (umask কাটে) */
            clone_dir(crel, dest);
        } else if (S_ISREG(st.st_mode)) {
            if (upgrade_mode && keep_path(crel) && access(dst, F_OK) == 0) { files_kept++; continue; }
            {
                int in = open(crel, O_RDONLY);
                if (in < 0) continue;
                copy_fd_to(in, dst, -1, st.st_mode);
                close(in);
                if (st.st_uid || st.st_gid) lchown(dst, st.st_uid, st.st_gid);   /* ধাপ ৪২ণ */
            }
        }
    }
    check_read(src);
    closedir(d);
}

static unsigned long long tree_size(const char *rel)
{
    char src[1024], crel[1024];
    DIR *d;
    struct dirent *e;
    unsigned long long total = 0;
    snprintf(src, sizeof(src), "%s", rel[0] ? rel : "/");
    d = opendir(src);
    if (!d) { check_read(src); return 0; }
    while ((errno = 0, e = readdir(d))) {
        struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(crel, sizeof(crel), "%s/%s", rel, e->d_name);
        if (skip_top(crel) || stat(crel, &st) < 0) continue;
        if (S_ISDIR(st.st_mode)) total += tree_size(crel);
        else if (S_ISREG(st.st_mode)) total += (unsigned long long)st.st_size;
    }
    check_read(src);
    closedir(d);
    return total;
}

static void copy_file(const char *from, const char *to)
{
    int in = open(from, O_RDONLY);
    if (in < 0) die("missing %s (this rozOS has no installer files)", from);
    copy_fd_to(in, to, -1, 0644);
    close(in);
}

/* ধাপ ৩৯ছ: ভুলে থামে না (আগের kernel রাখা না গেলে আপডেট তবুও চলে) — ০ = ঠিক */
static int try_copy(const char *from, const char *to)
{
    char buf[65536];
    int in = open(from, O_RDONLY), out;
    ssize_t r;
    if (in < 0) return -1;
    out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) { close(in); return -1; }
    while ((r = read(in, buf, sizeof(buf))) > 0)
        if (write(out, buf, (size_t)r) != r) { r = -1; break; }
    close(in);
    if (close(out) != 0) r = -1;
    if (r < 0) unlink(to);
    return r < 0 ? -1 : 0;
}

static void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    if (!f) die("cannot write %s", path);
    fputs(text, f);
    fclose(f);
}

/* ---------- ধাপ ৪২ai: প্রথম অ্যাকাউন্ট ---------- */
static char account[RS_MAX];                           /* ৬ লাইন; "" = প্রথম চালুতে (rozsetup) */

static int yes(const char *q, int def)
{
    char a[16];
    ask(q, a, sizeof(a));
    return a[0] ? a[0] == 'y' || a[0] == 'Y' : def;
}

static void ask_account(void)                          /* টার্মিনালে; ভুল হলে আবার */
{
    char name[32], full[128], pw[RA_PW + 1], pw2[RA_PW + 1], ad[RA_PW + 1], err[200];
    int admin, autol;
    printf("\nYour account on the new disk. With your own account a bad program or a mistake cannot break rozOS.\n");
    if (!yes("Make it now? (Enter = yes, n = later, when the new disk starts): ", 1)) return;
    for (;;) {
        ask("  User name (a-z 0-9 _ -): ", name, sizeof(name));
        ask("  Your name (shown on the login screen, Enter = none): ", full, sizeof(full));
        admin = yes("  Administrator? (Enter = no, Standard: updates and signed programs, no system changes; y = yes): ", 0);
        for (;;) {
            ra_getpass(admin ? "  Password: " : "  Password (Enter = none): ", pw);
            ra_getpass("  Password again: ", pw2);
            if (!strcmp(pw, pw2)) break;
            printf("  The two passwords are not the same.\n");
        }
        ad[0] = 0;
        while (!admin) {
            printf("  Admin password: asked only for big changes (firewall, disks). Not the same as yours.\n");
            ra_getpass("  Admin password: ", ad);
            ra_getpass("  Admin password again: ", pw2);
            if (!strcmp(ad, pw2)) break;
            printf("  The two passwords are not the same.\n");
        }
        autol = yes("  Sign in by itself when the computer starts? (Enter = yes, n = no): ", 1);
        snprintf(account, sizeof(account), "%s\n%s\n%s\n%s\n%s\n%s\n", name, full, pw, ad, admin ? "administrator" : "standard", autol ? "auto" : "ask");
        ra_wipe(pw, sizeof(pw)); ra_wipe(pw2, sizeof(pw2)); ra_wipe(ad, sizeof(ad));
        if (rs_run("-", account, err, sizeof(err)) == 0) return;
        ra_wipe(account, sizeof(account));
        printf("\n  %s\n", err);
        if (!yes("  Try again? (Enter = yes, n = later): ", 1)) return;
    }
}

static void make_account(void)
{
    char err[200], name[32];
    if (!account[0]) return;
    snprintf(name, sizeof(name), "%.*s", (int)strcspn(account, "\n"), account);
    stage("Making your account...");
    if (access(MNT_ROOT "/bin/rozlogin", X_OK) != 0) snprintf(err, sizeof(err), "this rozOS version has no login screen");
    else if (rs_run(MNT_ROOT, account, err, sizeof(err)) == 0) err[0] = 0;
    ra_wipe(account, sizeof(account));
    if (err[0]) printf("  the account %s could not be made: %s\n  rozOS itself is fine: it asks for your account when the new disk starts.\n", name, err);
    else printf("  account %s is ready\n", name);
    if (machine) printf("@account %s%s\n", err[0] ? "no " : "ok ", err[0] ? err : name);
}

/* ---------- কাজ ---------- */

static void umount_all(const char *disk)
{
    char paths[16][128];
    int root_here, n, i;
    n = disk_mounts(disk, paths, 16, &root_here);
    for (i = n - 1; i >= 0; i--) {
        if (umount2(paths[i], 0) < 0) {
            fprintf(stderr, "rozinstall: cannot unmount %s (%s) - close the programs using it\n",
                    paths[i], strerror(errno));
            exit(1);
        }
        printf("  unmounted %s\n", paths[i]);
    }
}

static void mount_or_die(const char *dev, const char *path, const char *fs)
{
    char src[32];
    snprintf(src, sizeof(src), "/dev/%s", dev);
    mkdir_p(path, 0755);
    if (mount(src, path, fs, 0, NULL) < 0) {
        fprintf(stderr, "rozinstall: cannot mount %s on %s (%s): %s\n", src, path, fs, strerror(errno));
        exit(1);
    }
}

/* ---------- ধাপ ৪২ac: সিস্টেমের সাথে আসা প্যাকেজ (GCC, binutils) ----------
 * ISO-র boot/bundle-এ: bundled.txt (index-এর মতো লাইন) আর ক্রমে PKG1.DAT, PKG2.DAT ... (ISO9660-এর সাধারণ নামে আসল নাম টেকে না)।
 * এখানে শুধু নতুন সিস্টেমের /var/cache/rozpkg-এ কপি; বসায় প্রথম চালুতে init (`rozpkg bundled --offline`), sha256 মিলিয়ে।
 * কিছু না পেলে বা জায়গা না থাকলে শুধু একটা লাইন: সিস্টেম তবুও ঠিক থাকে, পরে `runas rozpkg bundled` নামিয়ে বসায়। */
static char bundle_skip[16];                           /* যে ডিস্কে বসানো হচ্ছে: সেটা মিডিয়া হিসেবে খোঁজা নয় */

static void copy_bundle(int fd, const char *root)
{
    char list[8192], *line, *save = NULL, dir[320], to[400], part[410], name[24];
    unsigned long long off, size, done;
    int n = 0, got = 0, out;
    ssize_t r;
    if (iso_find(fd, "boot/bundle/bundled.txt", &off, &size) < 0) return;
    if (size >= sizeof(list) || pread(fd, list, (size_t)size, (off_t)off) != (ssize_t)size) return;
    list[size] = 0;
    snprintf(dir, sizeof(dir), "%s/var/cache/rozpkg", root);
    mkdir_p(dir, 0755);
    stage("Copying the compilers that come with rozOS (GCC, binutils)...");
    for (line = strtok_r(list, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char pname[64], ver[32], sha[72], file[128];
        unsigned long long want;
        while (*line == ' ' || *line == '\t') line++;
        if (!*line || *line == '#') continue;
        n++;
        if (sscanf(line, "%63s %31s %71s %llu %127s", pname, ver, sha, &want, file) != 5 || strchr(file, '/')) continue;
        snprintf(name, sizeof(name), "boot/bundle/PKG%d.DAT", n);
        if (iso_find(fd, name + 0, &off, &size) < 0 || size != want) continue;
        snprintf(to, sizeof(to), "%s/%s", dir, file);
        {
            struct stat st;
            if (stat(to, &st) == 0 && (unsigned long long)st.st_size == size) { got++; continue; }   /* আগের বার কপি হয়ে আছে */
        }
        snprintf(part, sizeof(part), "%s.part", to);
        out = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out < 0) continue;
        for (done = 0; done < size; done += (unsigned long long)r) {
            size_t want_n = size - done > BUFSZ ? BUFSZ : (size_t)(size - done);
            r = pread(fd, iobuf, want_n, (off_t)(off + done));
            if (r <= 0 || write(out, iobuf, (size_t)r) != r) break;
        }
        if (done == size && fsync(out) == 0 && close(out) == 0 && rename(part, to) == 0) { got++; printf("  %s %s\n", pname, ver); }
        else { close(out); unlink(part); printf("  %s %s: could not copy (%s) - later: runas rozpkg bundled\n", pname, ver, strerror(errno)); }
    }
    if (n && !got) printf("  (none copied - later: runas rozpkg bundled)\n");
}

/* লাইভ বুট (ISO ফাইল নয়): যে CD বা পেন ড্রাইভ থেকে চালু, সেটা খোঁজা — তার boot/initrd.tar-এর মাপ চলমান initrd-এর সমান */
static int find_boot_medium(unsigned long long initrd_size)
{
    static const char *const cds[] = { "cda", "cdb", "cdc", "cdd" };
    unsigned long long off, size;
    char dev[40];
    int i, fd;
    for (i = 0; i < ndk + 4; i++) {
        const char *nm = i < ndk ? dk[i].name : cds[i - ndk];
        if (i < ndk && (dk[i].part_number || dk[i].offline)) continue;
        if (!strcmp(nm, bundle_skip)) continue;
        snprintf(dev, sizeof(dev), "/dev/%s", nm);
        if ((fd = open(dev, O_RDONLY)) < 0) continue;
        if (iso_find(fd, "boot/initrd.tar", &off, &size) == 0 && size == initrd_size &&
            iso_find(fd, "boot/bundle/bundled.txt", &off, &size) == 0) return fd;
        close(fd);
    }
    return -1;
}

static void install_system(int from_initrd, unsigned long long initrd_size)
{
    struct utsname u;
    char info[512];
    time_t t = time(NULL);
    files_done = files_kept = 0;
    if (upgrade_mode) {                                /* ধাপ ৩৬ঢ: আগের ফাইল-তালিকা রাখা — প্রথম চালুতে init মিলিয়ে
                                                        * নতুন সংস্করণে বাদ পড়া ফাইল মোছে (না থাকলে খালি) */
        if (rename(MNT_ROOT "/usr/share/rozinstall/files.list", MNT_ROOT "/usr/share/rozinstall/files.list.old") != 0)
            write_text(MNT_ROOT "/usr/share/rozinstall/files.list.old", "");
    }
    if (iso_fd >= 0) {                                 /* ধাপ ৩৬ড: ISO ফাইলের ভেতরের initrd */
        char m[120];
        snprintf(m, sizeof(m), "Copying the system (from the ISO file, %s, %llu MiB)...", iso_version, iso_tar_size / MIB);
        stage(m);
        if (lseek(iso_fd, (off_t)iso_tar_off, SEEK_SET) < 0) die("cannot read the ISO: %s", strerror(errno));
        extract_tar_fd(iso_fd, MNT_ROOT, iso_tar_size);
    } else if (from_initrd) {
        char m[96];
        snprintf(m, sizeof(m), "Copying the system (from the boot image, %llu MiB)...", initrd_size / MIB);
        stage(m);
        extract_tar("/dev/bootinitrd", MNT_ROOT, initrd_size);
    } else {
        stage("Copying this rozOS (the running system)...");
        copy_total = tree_size("");
        copy_done = 0;
        clone_dir("", MNT_ROOT);
        copy_done = copy_total;
        progress("copying");
        printf("\n");
    }
    if (iso_fd >= 0) copy_bundle(iso_fd, MNT_ROOT);   /* ধাপ ৪২ac */
    else if (from_initrd) {
        int m = find_boot_medium(initrd_size);
        if (m >= 0) { copy_bundle(m, MNT_ROOT); close(m); }
    }
    if (files_kept) printf("  kept %ld of your own files (/home and settings)\n", files_kept);
    mkdir_p(MNT_ROOT "/tmp", 01777);
    mkdir_p(MNT_ROOT "/dev", 0755);
    mkdir_p(MNT_ROOT "/boot", 0755);
    mkdir_p(MNT_ROOT "/mnt", 0755);
    uname(&u);
    snprintf(info, sizeof(info), "rozOS %s installed by rozinstall %s on %s",
             u.release, VERSION, ctime(&t));
    write_text(MNT_ROOT "/etc/rozos-install", info);
}

/* ধাপ ৩৬ড: কোথা থেকে (নতুন সিস্টেমের root) কোথায় (boot ভাগ) — নিজেকে আপডেটে /.rozupgrade → /boot */
static void install_boot_to(const char *src_root, const char *boot, int fresh)
{
    char a[400], b[400];
    stage("Writing the boot partition (UEFI and BIOS)...");
    copy_total = 0;
    quiet = 1;
#define BP(x) (snprintf(b, sizeof(b), "%s%s", boot, x), b)
#define SP(x) (snprintf(a, sizeof(a), "%s" SHARE "%s", src_root, x), a)
    mkdir_p(BP("/EFI/BOOT"), 0755);
    mkdir_p(BP("/kernels"), 0755);
    SP("/BOOTX64.EFI"); copy_file(a, BP("/EFI/BOOT/BOOTX64.EFI"));
    SP("/rozos-factory.elf"); copy_file(a, BP("/rozos-factory.elf"));
    SP("/initrd-rescue.tar"); copy_file(a, BP("/initrd.tar"));
    if (access(SP("/limine-bios.sys"), F_OK) == 0)                                  /* ধাপ ৩৬ছ: BIOS বুট */
        copy_file(a, BP("/limine-bios.sys"));
    /* মেনু: নতুন ইনস্টলে ছাঁচ; Upgrade-এ নতুন factory-ই ডিফল্ট (নিজের kernel-গুলো kernels/-এ থাকে,
     * rozOS থেকে `kinstall -m` দিলে মেনুতে ফেরে) — disk-menu.sh-এর নিয়মের মতো */
    SP("/limine.conf"); copy_file(a, BP("/limine.conf"));
    write_text(BP("/kernels/default"), "factory\n");
    if (fresh || access(BP("/kernels/list"), F_OK) != 0) write_text(BP("/kernels/list"), "");
#undef BP
#undef SP
    quiet = 0;
}

static void install_boot(int fresh)
{
    install_boot_to(MNT_ROOT, MNT_BOOT, fresh);
}

/* ধাপ ৩৬ছ: sync পেছনে (সন্তান প্রসেসে), আর এখানে কতটা লেখা বাকি (block cache-এর dirty) দেখানো */
static unsigned long long dirty_bytes(void)
{
    struct rozos_sysstat st;
    memset(&st, 0, sizeof(st));
    if (rozos_sysstat(&st) < 0) return 0;
    return st.mem_dirty;
}

/* ধাপ ৩৭ঠ: ext2 বানানো একটা লম্বা কার্নেল-ডাক (বড় ডিস্কে/ধীর USB-তে কয়েক মিনিট) — আগে তখন অগ্রগতি একদম
 * নড়ত না, জানালা "আটকে গেছে" মনে হতো। কাজ একই (একই ডাক, একই ফল), শুধু আলাদা প্রসেসে; এর মধ্যে
 * প্রতি আধা সেকেন্ডে কেটে যাওয়া সময় আর আন্দাজি % (কখনো ১০০ নয়, শেষ হলে তবেই ১০০) */
static int mkext2_with_progress(const char *part, unsigned long long gib)
{
    pid_t pid = fork();
    int stt, ticks = 0;
    if (pid < 0) return rozos_diskctl(ROZOS_DISK_MKEXT2, part, "rozos", want_journal);   /* আগের মতো সরাসরি */
    if (pid == 0) _exit(rozos_diskctl(ROZOS_DISK_MKEXT2, part, "rozos", want_journal) < 0 ? (errno ? errno : EIO) : 0);
    for (;;) {
        pid_t w = waitpid(pid, &stt, WNOHANG);
        if (w == pid) break;
        if (w < 0 && errno != EINTR) { stt = 0; break; }
        if (ticks % 2 == 0) {
            int sec = ticks / 2, p = sec * 100 / (sec + 20);          /* ২০ সেকেন্ডে ৫০%, তারপর ধীরে */
            if (p > 95) p = 95;
            if (machine) {
                all_pct(p);
                printf("@info formatting %llu GiB - %d:%02d elapsed - do not unplug the disk\n", gib, sec / 60, sec % 60);
            } else {
                printf("\r  %d:%02d elapsed   ", sec / 60, sec % 60);
            }
            fflush(stdout);
        }
        ticks++;
        usleep(500000);
    }
    if (machine) all_pct(100);
    else printf("\r                    \r");
    fflush(stdout);
    if (WIFEXITED(stt) && WEXITSTATUS(stt)) { errno = WEXITSTATUS(stt); return -1; }
    if (!WIFEXITED(stt)) { errno = EIO; return -1; }
    return 0;
}

static void sync_with_progress(void)
{
    unsigned long long d0 = dirty_bytes(), dn;
    pid_t pid = fork();
    int stt;
    if (pid < 0) { sync(); return; }
    if (pid == 0) { sync(); _exit(0); }
    for (;;) {
        pid_t w = waitpid(pid, &stt, WNOHANG);
        int p;
        if (w == pid || (w < 0 && errno != EINTR)) break;
        dn = dirty_bytes();
        if (dn > d0) d0 = dn;
        p = d0 ? (int)((d0 - dn) * 100 / d0) : 100;
        if (machine) {
            printf("@pct %d\n", p);
            all_pct(p);
            printf("@info %llu MiB left to write\n", (dn + MIB - 1) / MIB);
        } else {
            printf("\r  %3d%%  %llu MiB left to write   ", p, (dn + MIB - 1) / MIB);
        }
        fflush(stdout);
        usleep(300000);
    }
    if (machine) { printf("@pct 100\n"); all_pct(100); }
    else printf("\r  100%%  done                       \n");
    fflush(stdout);
}

/* ধাপ ৩৬ছ: Upgrade-এ "BIOS boot" ভাগ নেই — GPT-তে sector 34-এর পরের ফাঁকা জায়গায় যোগ (দুই কপিই) */
#define BIOS_BOOT_TYPE "21686148-6449-6E6F-744E-656564454649"
static unsigned long long get64(const unsigned char *p)
{
    unsigned long long v = 0;
    int i;
    for (i = 7; i >= 0; i--) v = (v << 8) | p[i];
    return v;
}
static unsigned long get32(const unsigned char *p)
{
    return (unsigned long)p[0] | (unsigned long)p[1] << 8 | (unsigned long)p[2] << 16 | (unsigned long)p[3] << 24;
}

static int add_bios_part(const char *disk)
{
    unsigned char hdr[512], type[16], zero[16];
    unsigned char *ent;
    unsigned long long elba, alt, first = ~0ull;
    unsigned long n, esz;
    int fd = open_dev(disk, 1), i, slot = -1, k;
    guid_parse(BIOS_BOOT_TYPE, type);
    memset(zero, 0, sizeof(zero));
    if (pread(fd, hdr, 512, SECTOR) != 512 || memcmp(hdr, "EFI PART", 8)) { close(fd); return -1; }
    elba = get64(hdr + 72); n = get32(hdr + 80); esz = get32(hdr + 84); alt = get64(hdr + 32);
    if (esz != 128 || n == 0 || n > 128 || elba != 2) { close(fd); return -1; }
    ent = calloc(n, esz);
    if (!ent) { close(fd); return -1; }
    if (pread(fd, ent, n * esz, elba * SECTOR) != (ssize_t)(n * esz)) { free(ent); close(fd); return -1; }
    for (i = 0; i < (int)n; i++) {
        unsigned char *e = ent + i * esz;
        if (!memcmp(e, zero, 16)) { if (slot < 0) slot = i; continue; }
        if (!memcmp(e, type, 16)) { free(ent); close(fd); return 0; }     /* আগেই আছে */
        if (get64(e + 32) < first) first = get64(e + 32);
    }
    /* sector 34 থেকে প্রথম ভাগের আগ পর্যন্ত, অন্তত ৩২ KiB (Limine-এর শর্ত); সর্বোচ্চ 2047 */
    if (slot < 0 || first == ~0ull || first < 34 + 64) { free(ent); close(fd); return -1; }
    {
        unsigned char *e = ent + slot * esz;
        unsigned long long end = (first > 2048 ? 2048 : first) - 1;
        const char *nm = "BIOS boot";
        memset(e, 0, esz);
        memcpy(e, type, 16);
        guid_random(e + 16);
        put64(e + 32, 34);
        put64(e + 40, end);
        for (k = 0; nm[k]; k++) put16(e + 56 + k * 2, (unsigned char)nm[k]);
        zero_range(fd, 34 * SECTOR, (end - 34 + 1) * SECTOR);
    }
    {
        unsigned long ecrc = crc32_buf(ent, n * esz);
        unsigned char h2[512];
        /* শেষের কপি আগে, তারপর মূল (মাঝপথে থামলে অন্তত মূলটা পুরোনো ও বৈধ থাকে) */
        if (pread(fd, h2, 512, alt * SECTOR) == 512 && !memcmp(h2, "EFI PART", 8)) {
            unsigned long long e2 = get64(h2 + 72);
            pwrite_all(fd, ent, n * esz, e2 * SECTOR);
            put32(h2 + 88, ecrc);
            put32(h2 + 16, 0);
            put32(h2 + 16, crc32_buf(h2, get32(h2 + 12)));
            pwrite_all(fd, h2, 512, alt * SECTOR);
        }
        pwrite_all(fd, ent, n * esz, elba * SECTOR);
        put32(hdr + 88, ecrc);
        put32(hdr + 16, 0);
        put32(hdr + 16, crc32_buf(hdr, get32(hdr + 12)));
        pwrite_all(fd, hdr, 512, SECTOR);
    }
    free(ent);
    fsync(fd);
    close(fd);
    return 1;
}

/* ধাপ ৩৬ছ: /bin/limine bios-install /dev/DISK — ব্যর্থ হলে শুধু সতর্কতা (UEFI তো আছেই) */
static int bios_ok = -1;                               /* -1 চেষ্টা হয়নি, 0 না, 1 হ্যাঁ */
static void install_bios(const char *disk, int fresh)
{
    char dev[32];
    pid_t pid;
    int stt;
    stage("Making the disk start on older (BIOS) computers too...");
    bios_ok = 0;
    if (access("/bin/limine", X_OK) != 0) {
        printf("  (no /bin/limine - only UEFI)\n");
        return;
    }
    if (!fresh) {
        int a = add_bios_part(disk);
        if (a < 0) {
            printf("  no free room for a BIOS boot partition on /dev/%s - only UEFI\n", disk);
            if (machine) printf("@info no room for BIOS boot - UEFI only\n");
            fflush(stdout);
            return;
        }
        if (a == 1) printf("  added a small \"BIOS boot\" partition (sectors 34-2047)\n");
    }
    snprintf(dev, sizeof(dev), "/dev/%s", disk);
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        int nul = open("/dev/null", O_WRONLY);
        if (nul >= 0) { dup2(nul, 1); close(nul); }
        execl("/bin/limine", "limine", "bios-install", dev, "--quiet", "--no-gpt-to-mbr-isohybrid-conversion", (char *)NULL);
        _exit(127);
    }
    if (pid > 0 && waitpid(pid, &stt, 0) == pid && WIFEXITED(stt) && WEXITSTATUS(stt) == 0) bios_ok = 1;
    if (bios_ok) printf("  BIOS boot code written (Limine)\n");
    else {
        printf("  BIOS boot could not be set up - the disk still starts with UEFI\n");
        if (machine) printf("@info BIOS boot failed - UEFI only\n");
    }
    fflush(stdout);
}

static void finish(void)
{
    stage("Writing everything to the disk (sync)...");
    sync_with_progress();
    umount2(MNT_BOOT, 0);
    umount2(MNT_ROOT, 0);
    sync();
    rmdir(MNT_BOOT);
    rmdir(MNT_ROOT);
}

/* ================= ধাপ ৩৬ড: চলমান rozOS-কে ISO থেকে আপডেট (দুই ধাপ) ================= */
static void rm_tree(const char *p)
{
    struct stat st;
    if (lstat(p, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        for (;;) {                                     /* মুছতে মুছতে readdir নয়: একটা নাম, আবার খোলা */
            DIR *d = opendir(p);
            struct dirent *e;
            char child[1200] = "";
            if (!d) break;
            while ((e = readdir(d)))
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) { snprintf(child, sizeof(child), "%s/%s", p, e->d_name); break; }
            closedir(d);
            if (!child[0]) break;
            rm_tree(child);
            if (lstat(child, &st) == 0) break;         /* মোছা গেল না — আটকে না থাকা */
        }
        rmdir(p);
    } else {
        unlink(p);
    }
}

/* "/" কোন partition থেকে (যেমন "sda2") — ডিস্ক থেকে না চললে 0 */
static int root_source(char *part, size_t n)
{
    static char buf[8192];
    char *line, *save = NULL;
    long r = rozos_mounts(buf, sizeof(buf) - 1);
    if (r < 0) return 0;
    buf[r] = '\0';
    for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char src[64], path[128];
        if (sscanf(line, "%63s %127s", src, path) != 2) continue;
        if (!strcmp(path, "/")) { snprintf(part, n, "%s", src); return 1; }
    }
    return 0;
}

static void self_update(const char *opt_confirm)
{
    int keep_prev;                                     /* ধাপ ৩৯ছ */
    char part[64], disk[64] = "", m[200];
    struct statfs fs;
    unsigned long long freeb;
    int i, has_bios = 0;
    struct utsname u;
    FILE *f;
    if (!root_source(part, sizeof(part))) die("cannot find where / comes from%s", "");
    load_disks();
    for (i = 0; i < ndk; i++)                          /* "/" যে partition, তার ডিস্ক আর তার "rozOS root" নাম */
        if (!strcmp(dk[i].name, part) && dk[i].part_number && !strcmp(dk[i].part_label, "rozOS root"))
            snprintf(disk, sizeof(disk), "%s", dk[i].parent);
    if (!disk[0])
        die("rozOS is not running from an installed disk (from a pen drive / ISO use the normal Upgrade)%s", "");
    if (access("/boot/limine.conf", F_OK) != 0) die("the boot partition is not on /boot%s", "");
    uname(&u);
    printf("\n  Update this rozOS (/dev/%s, now %s) to %s from the ISO file.\n", disk, u.release, iso_version);
    printf("  Step 1 now: the new system is copied next to the running one; step 2 when\n"
           "  rozOS starts next time: it is put in place. /home, your settings and packages stay.\n");
    if (strcmp(opt_confirm ? opt_confirm : "", "upgrade")) die("--self needs --confirm upgrade - nothing changed%s", "");
    if (statfs("/", &fs) != 0) die("cannot read the free space: %s", strerror(errno));
    freeb = (unsigned long long)fs.f_bavail * (unsigned long long)fs.f_bsize;
    /* ধাপ ৩৯ছ: আগের সংস্করণ রাখতে আরও প্রায় এক সিস্টেম লাগে (পুরোনো ফাইল মোছা নয়, /.rozprevious-এ) */
    keep_prev = freeb >= 2 * iso_tar_size + 256 * MIB;
    if (freeb < iso_tar_size + 256 * MIB) {
        char a[32], b[32];
        size_str(iso_tar_size + 256 * MIB, a, sizeof(a));
        size_str(freeb, b, sizeof(b));
        snprintf(m, sizeof(m), "not enough free space on rozOS root: needs %s, free %s", a, b);
        die("%s", m);
    }
    for (i = 0; i < ndk; i++)
        if (!strcmp(dk[i].parent, disk) && !strcmp(dk[i].part_label, "BIOS boot")) has_bios = 1;

    phase(0, 2);
    stage("Removing an older unfinished update...");
    rm_tree(STAGE_DIR);
    if (mkdir(STAGE_DIR, 0755) != 0) die("cannot make " STAGE_DIR ": %s", strerror(errno));
    phase(2, 80);
    snprintf(m, sizeof(m), "Copying the new system (%s, %llu MiB) next to the running one...", iso_version, iso_tar_size / MIB);
    stage(m);
    files_done = files_kept = 0;
    if (lseek(iso_fd, (off_t)iso_tar_off, SEEK_SET) < 0) die("cannot read the ISO: %s", strerror(errno));
    extract_tar_fd(iso_fd, STAGE_DIR, iso_tar_size);
    copy_bundle(iso_fd, "");                           /* ধাপ ৪২ac: /var আপডেটে থাকে; পরের চালুতে init বসায় */
    phase(82, 4);
    /* ধাপ ৩৯ছ: এখনকার kernel আর rescue initrd "previous" হিসেবে রাখা — বুট মেনুতে "rozOS previous version" */
    if (keep_prev && access("/boot/rozos-factory.elf", F_OK) == 0) {
        stage("Keeping the running version's kernel (to go back if the update fails)...");
        if (try_copy("/boot/rozos-factory.elf", "/boot/rozos-previous.elf") != 0 ||
            try_copy("/boot/initrd.tar", "/boot/initrd-previous.tar") != 0) {
            unlink("/boot/rozos-previous.elf");
            unlink("/boot/initrd-previous.tar");
            keep_prev = 0;
        } else {
            char rel[80];
            snprintf(rel, sizeof(rel), "%s\n", u.release);
            write_text("/boot/kernels/previous", rel);
        }
    }
    if (!keep_prev) {                                  /* রাখা যাচ্ছে না — পুরোনো "previous" আর মেলে না */
        unlink("/boot/rozos-previous.elf");
        unlink("/boot/initrd-previous.tar");
        unlink("/boot/kernels/previous");
        write_text(STAGE_DIR "/.NO-PREVIOUS", "no room to keep the previous version\n");
        printf("\n  Not enough free space to keep the running version - this update cannot be undone.\n");
    }
    install_boot_to(STAGE_DIR, "/boot", 0);           /* নতুন factory kernel, rescue, Limine, মেনু */
    if (keep_prev) {                                   /* ৩৯ছ: মেনুর শেষে আগের সংস্করণ (kinstall -m-ও রাখে) */
        FILE *mf = fopen("/boot/limine.conf", "a");
        if (mf) {
            fprintf(mf, "\n/rozOS previous version (%s) - undo the update\n"
                        "    protocol: limine\n"
                        "    path: boot():/rozos-previous.elf\n"
                        "    cmdline: console=fb,serial rollback\n"
                        "    module_path: boot():/initrd-previous.tar\n"
                        "    module_cmdline: initrd\n", u.release);
            fclose(mf);
        }
    }
    if (has_bios && access("/bin/limine", X_OK) == 0) {   /* BIOS ভাগ আগে থেকে থাকলে শুধু নতুন বুট কোড */
        char dev[32];
        pid_t pid;
        int stt;
        phase(86, 2);
        stage("Updating the BIOS boot code...");
        snprintf(dev, sizeof(dev), "/dev/%s", disk);
        fflush(stdout);
        pid = fork();
        if (pid == 0) {
            int nul = open("/dev/null", O_WRONLY);
            if (nul >= 0) { dup2(nul, 1); close(nul); }
            execl("/bin/limine", "limine", "bios-install", dev, "--quiet", "--no-gpt-to-mbr-isohybrid-conversion", (char *)NULL);
            _exit(127);
        }
        if (pid > 0 && waitpid(pid, &stt, 0) == pid && WIFEXITED(stt) && WEXITSTATUS(stt) == 0) bios_ok = 1;
        else bios_ok = 0;
    }
    phase(88, 10);
    stage("Writing everything to the disk (sync)...");
    sync_with_progress();
    {   /* সব লেখা হয়ে গেলে তবেই চিহ্ন — অর্ধেক কপি কখনো বসানো হয় না */
        f = fopen(STAGE_READY, "w");
        if (!f) die("cannot write " STAGE_READY ": %s", strerror(errno));
        fprintf(f, "rozOS %s from %s (rozinstall %s)\n", iso_version, u.release, VERSION);
        if (fclose(f) != 0) die("cannot write " STAGE_READY ": %s", strerror(errno));
        sync();
    }
    if (machine) { printf("@all 100\n@self\n%s@done\n", bios_ok == 1 ? "@bios ok\n" : "@bios no\n"); fflush(stdout); }
    printf("\nReady. Restart rozOS: while it starts, the update (%s) is put in place (a minute),\n"
           "then the new version starts. /home, your settings and packages stay.\n", iso_version);
}

int main(int argc, char **argv)
{
    int map[MAXD], count = 0, i, choice, fresh = 1, from_initrd = 0;
    char ans[64], sz[32], bootp[16] = "", rootp[16] = "";
    struct rozos_diskinfo *d;
    struct stat st;
    unsigned long long initrd_size = 0;
    int root_here;
    char paths[16][128];
    const char *opt_disk = NULL, *opt_confirm = NULL;
    int opt_mode = 0;                                  /* 1 = --fresh, 2 = --upgrade */
    const char *opt_iso = NULL;                        /* ধাপ ৩৬ড */
    int opt_self = 0, opt_isoinfo = 0, opt_account = 0;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-l")) {
            load_disks();
            list_disks(0, NULL, NULL);
            return 0;
        } else if (!strcmp(argv[i], "--root-mib") && i + 1 < argc) {
            root_bytes = strtoull(argv[++i], NULL, 10) * MIB;
            if (root_bytes < 512 * MIB) die("--root-mib: at least 512%s", "");
        } else if (!strcmp(argv[i], "--disk") && i + 1 < argc) {
            opt_disk = argv[++i];
            if (!strncmp(opt_disk, "/dev/", 5)) opt_disk += 5;
        } else if (!strcmp(argv[i], "--confirm") && i + 1 < argc) {
            opt_confirm = argv[++i];
        } else if (!strcmp(argv[i], "--journal")) {        /* ধাপ ৪১ধ */
            want_journal = ROZOS_MKEXT2_JOURNAL;
            journal_asked = 1;
        } else if (!strcmp(argv[i], "--no-journal")) {     /* ধাপ ৪১র */
            want_journal = 0;
            journal_asked = 0;
        } else if (!strcmp(argv[i], "--fresh")) {
            opt_mode = 1;
        } else if (!strcmp(argv[i], "--upgrade")) {
            opt_mode = 2;
        } else if (!strcmp(argv[i], "--machine")) {
            machine = 1;
        } else if (!strcmp(argv[i], "--iso") && i + 1 < argc) {     /* ধাপ ৩৬ড */
            opt_iso = argv[++i];
        } else if (!strcmp(argv[i], "--iso-info") && i + 1 < argc) {
            opt_iso = argv[++i];
            opt_isoinfo = 1;
        } else if (!strcmp(argv[i], "--account")) {        /* ধাপ ৪২ai */
            opt_account = 1;
        } else if (!strcmp(argv[i], "--self")) {
            opt_self = 1;
        } else {
            fprintf(stderr, "usage: rozinstall [-l] [--root-mib N] [--no-journal]\n"
                            "       rozinstall --disk NAME --fresh --confirm NAME [--root-mib N] [--no-journal] [--account] [--machine]\n"
                            "       rozinstall --disk NAME --upgrade --confirm upgrade [--machine]\n"
                            "       rozinstall --iso FILE --self --confirm upgrade [--machine]   (update this rozOS)\n"
                            "       rozinstall --iso FILE --disk NAME ...   (the system from an ISO file)\n"
                            "       rozinstall --iso-info FILE\n"
                            "       (help rozinstall)\n");
            return 2;
        }
    }
    iobuf = malloc(BUFSZ);
    if (!iobuf) die("out of memory%s", "");
    if (opt_account) {                                 /* ধাপ ৪২ai */
        char err[200];
        size_t n = 0;
        ssize_t r;
        if (!opt_disk || opt_mode != 1) die("--account needs --disk NAME --fresh%s", "");
        while (n + 1 < sizeof(account) && (r = read(0, account + n, sizeof(account) - 1 - n)) > 0) n += (size_t)r;
        if (rs_run("-", account, err, sizeof(err)) < 0) die("the account: %s - nothing changed", err);
    }
    if (opt_iso) {                                     /* ধাপ ৩৬ড */
        iso_open(opt_iso);
        if (opt_isoinfo) { printf("@iso %s %llu\n", iso_version, iso_tar_size / MIB); return 0; }
        if (opt_self) { self_update(opt_confirm); return 0; }
        if (!journal_asked && iso_no_journal(iso_version)) want_journal = 0;   /* ধাপ ৪১র */
    } else if (opt_self || opt_isoinfo) {
        die("--self and --iso-info need --iso FILE%s", "");
    }

    printf("\nrozOS installer %s - puts rozOS on a whole disk (UEFI and BIOS boot)\n\n", VERSION);
    load_disks();
    list_disks(1, map, &count);
    if (!count) die("no disks found%s", "");
    if (opt_disk) {                                    /* ধাপ ৩০খ: প্রশ্ন ছাড়া */
        d = NULL;
        for (i = 0; i < count; i++) if (!strcmp(dk[map[i]].name, opt_disk)) d = &dk[map[i]];
        if (!d) die("no disk %s", opt_disk);
        if (!opt_confirm || !opt_mode) die("--disk needs --fresh or --upgrade, and --confirm%s", "");
    } else {
        ask("\nWhich disk? (number, or q to quit): ", ans, sizeof(ans));
        if (!ans[0] || ans[0] == 'q') { printf("Nothing changed.\n"); return 0; }
        choice = atoi(ans);
        if (choice < 1 || choice > count) die("no disk number %s", ans);
        d = &dk[map[choice - 1]];
    }

    /* যাচাই */
    disk_mounts(d->name, paths, 16, &root_here);
    if (root_here) die("rozOS is running from /dev/%s - choose another disk", d->name);
    if (d->sector_size != SECTOR) die("only 512-byte sector disks are supported%s", "");
    if (d->sector_count * SECTOR < MIN_DISK) die("the disk is too small (needs at least 2 GiB)%s", "");

    /* সিস্টেম কোথা থেকে */
    if (stat("/dev/bootinitrd", &st) == 0) {
        int fd = open("/dev/bootinitrd", O_RDONLY);
        if (fd >= 0) {
            off_t end = lseek(fd, 0, SEEK_END);
            initrd_size = end > 0 ? (unsigned long long)end : 0;
            close(fd);
        }
        if (!initrd_size) {                            /* devfs মাপ না দিলে পড়ে গোনা */
            int fd2 = open("/dev/bootinitrd", O_RDONLY);
            ssize_t r;
            while (fd2 >= 0 && (r = read(fd2, iobuf, BUFSZ)) > 0) initrd_size += (unsigned long long)r;
            if (fd2 >= 0) close(fd2);
        }
        from_initrd = initrd_size >= 24 * MIB;         /* ISO-র পুরো initrd (ডিস্কে শুধু ~৫ MB rescue) */
    }
    if (iso_fd < 0 && access(SHARE "/BOOTX64.EFI", F_OK) != 0)   /* ISO থেকে হলে ফাইলগুলো ISO-তে */
        die("this rozOS has no installer files in %s (needs 0.31 or newer)", SHARE);

    if (opt_disk) {
        int has = has_rozos(d->name, bootp, rootp);
        if (opt_mode == 2 && !has) die("/dev/%s has no rozOS to upgrade", d->name);
        fresh = opt_mode == 1;
    } else if (has_rozos(d->name, bootp, rootp)) {
        printf("\n/dev/%s already has rozOS.\n"
               "  1) Upgrade - new system files; /home, your settings and installed packages stay\n"
               "  2) Erase the whole disk and install fresh\n"
               "  q) Cancel\n", d->name);
        ask("Choose: ", ans, sizeof(ans));
        if (!strcmp(ans, "1")) fresh = 0;
        else if (strcmp(ans, "2")) { printf("Nothing changed.\n"); return 0; }
    }

    if (fresh) {
        unsigned long long nsec = d->sector_count, boot_s = BOOT_MIB * MIB / SECTOR, root_s, data_s, end;
        struct part_plan pp[4];
        unsigned char disk_guid[16];
        char gs[40], b1[32], b2[32], b3[32];
        int np;
        end = ((nsec - 34) / 2048) * 2048;             /* শেষ পূর্ণ MiB পর্যন্ত */
        root_s = root_bytes / SECTOR;
        if (2048 + boot_s + root_s > end) root_s = end - 2048 - boot_s;
        data_s = end - (2048 + boot_s + root_s);
        if (data_s * SECTOR < DATA_MIN) { root_s += data_s; data_s = 0; }
        memset(pp, 0, sizeof(pp));
        pp[0].start = 2048; pp[0].count = boot_s;
        pp[0].type = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"; pp[0].name = "rozOS boot";
        pp[1].start = 2048 + boot_s; pp[1].count = root_s;
        pp[1].type = "0FC63DAF-8483-4772-8E79-3D69D8477DE4"; pp[1].name = "rozOS root";
        pp[2].start = 2048 + boot_s + root_s; pp[2].count = data_s;
        pp[2].type = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7"; pp[2].name = "rozOS data";
        np = data_s ? 3 : 2;
        /* ধাপ ৩৬ছ: BIOS boot (Limine-এর stage 2) — sector 34–2047, ফাইলসিস্টেম নয়, তাই শেষ নম্বরে */
        pp[np].start = 34; pp[np].count = 2048 - 34;
        pp[np].type = BIOS_BOOT_TYPE; pp[np].name = "BIOS boot";
        np++;
        for (i = 0; i < np; i++) guid_random(pp[i].guid);
        guid_random(disk_guid);
        guid_str(disk_guid, gs);
        size_str(nsec * SECTOR, sz, sizeof(sz));
        size_str(boot_s * SECTOR, b1, sizeof(b1));
        size_str(root_s * SECTOR, b2, sizeof(b2));
        size_str(data_s * SECTOR, b3, sizeof(b3));
        printf("\nPlan for /dev/%s (%s, %s):\n", d->name, d->model[0] ? d->model : "disk", sz);
        printf("  %s1  rozOS boot  FAT32  %s   (Limine UEFI, kernel)\n", d->name, b1);
        printf("  %s2  rozOS root  %s   %s   (rozOS%s)\n", d->name, want_journal ? "ext3" : "ext2", b2, want_journal ? ", with a journal" : "");
        if (data_s) printf("  %s3  rozOS data  exFAT  %s   (your files - Windows can use it too)\n", d->name, b3);
        printf("  %s%d  BIOS boot   -      1007 KiB (starts older BIOS computers)\n", d->name, np);
        printf("  disk id %s\n", gs);
        if (iso_fd < 0 && !from_initrd) {              /* ধাপ ৪২ai: চলমান সিস্টেমের কপি তার অ্যাকাউন্টসহ যায় */
            char who[200];
            if (rs_accounts(who, sizeof(who))) {
                if (opt_account) die("the copy of this rozOS brings its accounts along (%s): leave out --account - nothing changed", who);
                printf("  accounts that come along: %s\n", who);
            } else if (!opt_disk && isatty(0)) ask_account();
        } else if (iso_fd >= 0 && !rs_version_ok(iso_version)) {
            if (opt_account) die("rozOS %s has no login screen: leave out --account - nothing changed", iso_version);
        } else if (!opt_disk && isatty(0)) ask_account();
        printf("\n  EVERYTHING on /dev/%s will be ERASED.\n", d->name);
        if (opt_confirm) snprintf(ans, sizeof(ans), "%s", opt_confirm);
        else ask("  Type the disk name to continue (or anything else to cancel): ", ans, sizeof(ans));
        if (strcmp(ans, d->name)) {
            if (opt_confirm) die("--confirm must be the disk name (%s) - nothing changed", d->name);
            printf("Nothing changed.\n");
            return 0;
        }

        if (d->read_only && rozos_diskwrite(d->name, 1) < 0) die("cannot allow writing: %s", strerror(errno));
        umount_all(d->name);
        phase(0, 2);
        stage("Writing the partition table (GPT)...");
        {
            int fd = open_dev(d->name, 1);
            for (i = 0; i < np; i++)                   /* পুরোনো ফাইলসিস্টেমের চিহ্ন (BIOS boot-এ write_gpt নিজে মোছে) */
                if (pp[i].start >= 2048) zero_range(fd, pp[i].start * SECTOR, MIB);
            write_gpt(fd, nsec, pp, np, disk_guid);
            close(fd);
        }
        if (rozos_diskctl(ROZOS_DISK_RESCAN, d->name, NULL, 0) < 0) die("cannot re-read the partitions: %s", strerror(errno));
        load_disks();
        if (!has_rozos(d->name, bootp, rootp)) die("the new partitions did not appear%s", "");
        snprintf(sz, sizeof(sz), "Formatting %s (FAT32)...", bootp);
        phase(2, 1);
        stage(sz);
        mkfs_fat32(bootp, pp[0].start, pp[0].count, "ROZOSBOOT");
        { char m[80]; snprintf(m, sizeof(m), "Formatting %s (ext2%s, this can take a minute)...", rootp, want_journal ? " with a journal" : ""); phase(3, 9); stage(m); }
        if (mkext2_with_progress(rootp, (pp[1].count * 512ULL) >> 30) < 0) die("ext2: %s", strerror(errno));   /* ধাপ ৩৭ঠ */
        if (data_s) {
            char datap[16];
            snprintf(datap, sizeof(datap), "%s3", d->name);
            { char m[64]; snprintf(m, sizeof(m), "Formatting %s (exFAT)...", datap); phase(12, 3); stage(m); }
            mkfs_exfat(datap, pp[2].start, pp[2].count, "rozOS data");
        }
    } else {
        printf("\n  Upgrade /dev/%s: system files are replaced, /home and settings stay.\n", d->name);
        if (opt_confirm) snprintf(ans, sizeof(ans), "%s", opt_confirm);
        else ask("  Type upgrade to continue: ", ans, sizeof(ans));
        if (strcmp(ans, "upgrade")) {
            if (opt_confirm) die("--confirm must be upgrade - nothing changed%s", "");
            printf("Nothing changed.\n");
            return 0;
        }
        if (d->read_only && rozos_diskwrite(d->name, 1) < 0) die("cannot allow writing: %s", strerror(errno));
        phase(0, 2);
        stage("Preparing the disk (unmounting)...");
        umount_all(d->name);
        upgrade_mode = 1;
    }

    snprintf(bundle_skip, sizeof(bundle_skip), "%s", d->name);      /* ধাপ ৪২ac */
    mount_or_die(rootp, MNT_ROOT, "ext2");
    mount_or_die(bootp, MNT_BOOT, "fat");
    phase(fresh ? 15 : 2, fresh ? 70 : 83);
    install_system(from_initrd, initrd_size);
    if (fresh) make_account();                         /* ধাপ ৪২ai */
    phase(85, 3);
    install_boot(fresh);
    phase(88, 2);
    install_bios(d->name, fresh);
    phase(90, 10);
    finish();
    if (machine) { printf("@all 100\n%s@done\n", bios_ok == 1 ? "@bios ok\n" : "@bios no\n"); fflush(stdout); }
    printf("\nDone. rozOS is on /dev/%s.\n"
           "Restart, press the boot-menu key (F12 on most boards) and choose this disk (%s).\n"
           "help rozinstall - what is where, upgrading, problems.\n", d->name,
           bios_ok == 1 ? "UEFI, or BIOS/legacy on older computers" : "UEFI");
    return 0;
}
