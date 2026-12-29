/* rozOS — growfs (ধাপ ৪১ফ): ext2 ফাইলসিস্টেমকে তার partition-এর শেষ পর্যন্ত বড় করা, ফাইল রেখে, চলতি অবস্থায় ("/"-ও)
 *   growfs /dev/sda2 [-y]
 * কাজটা কার্নেলের (fs/ext2.c ext2_grow, rozos_diskctl)। journal লাগে, যাতে মাঝে বিদ্যুৎ গেলে হয় পুরোনো মাপ থাকে নয় নতুন;
 * না থাকলে (বা নতুন মাপের জন্য ছোট হলে) আগে বানানো হয়, আর থেকে যায়। partition-টা এ বড় করে না। */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/statvfs.h>
#include <rozos.h>

static const char *why(int e)
{
    switch (e) {
    case ENODEV:     return "no such disk (see mount)";
    case ENXIO:      return "not a mounted ext2 disk (mount it first)";
    case EROFS:      return "the disk is read-only";
    case EBUSY:      return "a journal is being added, or it is growing right now";
    case EALREADY:   return "it already fills its partition, nothing to do";
    case ENOSPC:     return "the disk is full; delete some files first (about 200 MB, for the journal)";
    case EUCLEAN:    return "the disk has errors or was not checked - run e2fsck on a PC, or restart without nofsck";
    case EOPNOTSUPP: return "only disks formatted by rozOS can grow here; on Linux use resize2fs";
    case ENOLINK:    return "the journal is not in use (started with nojournal? see dmesg)";
    case E2BIG:      return "the journal is too small for the new size";
    case EINVAL:
    case ENOSYS:     return "this kernel cannot do it (update rozOS)";
    }
    return strerror(e);
}

/* কার্নেল ফাইলটা বড় করা ডিস্ক চেনে কিনা (কার্নেলের নিজের বার্তা ধরে); পড়া না গেলে 1 (সাবধানবার্তা নয়) */
static int knows(const char *path, const char *key)
{
    static char buf[65536 + 64];
    size_t keep = 0, k = strlen(key);
    ssize_t n;
    int fd = open(path, O_RDONLY), found = 0;
    if (fd < 0) return 1;
    while (!found && (n = read(fd, buf + keep, 65536)) > 0) {
        size_t len = keep + (size_t)n;
        char *p = buf;
        while (len - (size_t)(p - buf) >= k && (p = memchr(p, key[0], len - k + 1 - (size_t)(p - buf))) != NULL) {
            if (!memcmp(p, key, k)) { found = 1; break; }
            p++;
        }
        keep = len < k - 1 ? len : k - 1;
        memmove(buf, buf + len - keep, keep);
    }
    close(fd);
    return found;
}

static int old_kernel(const char *path)
{
    int replay = knows(path, "journal replayed in");
    if (replay && knows(path, ": grown from ")) return 0;
    printf("  %s%s\n", path, replay ? "" : "  (cannot start from this disk after a power cut)");
    return 1;
}

static int old_kernels(void)
{
    DIR *d;
    struct dirent *e;
    char p[300];
    int n = old_kernel("/boot/rozos-factory.elf") + old_kernel("/boot/rozos-previous.elf");
    if ((d = opendir("/boot/kernels")) != NULL) {
        while ((e = readdir(d)) != NULL) {
            size_t l = strlen(e->d_name);
            if (l < 5 || strcmp(e->d_name + l - 4, ".elf")) continue;
            snprintf(p, sizeof(p), "/boot/kernels/%s", e->d_name);
            n += old_kernel(p);
        }
        closedir(d);
    }
    return n;
}

/* dev কোথায় mount করা (ext2)। ফেরত: পাওয়া গেছে */
static int find_mount(const char *want, char *out, size_t size)
{
    static char mounts[8192];
    char *line = mounts;
    if (rozos_mounts(mounts, sizeof(mounts)) < 0) return 0;
    while (*line) {
        char dev[64] = "", path[256] = "", fs[32] = "";
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        sscanf(line, "%63s %255s %31s", dev, path, fs);
        if (!strcmp(fs, "ext2") && !strcmp(!strncmp(dev, "/dev/", 5) ? dev + 5 : dev, want)) { snprintf(out, size, "%s", path); return 1; }
        if (!nl) break;
        line = nl + 1;
    }
    return 0;
}

static void show(const char *what, const char *path)
{
    struct statvfs v;
    if (statvfs(path, &v) == 0)
        printf("%s: %.1f GiB, %.1f GiB free\n", what, (double)v.f_blocks * v.f_frsize / (1 << 30), (double)v.f_bfree * v.f_frsize / (1 << 30));
}

int main(int argc, char **argv)
{
    const char *dev;
    char path[256] = "", b[16];
    int force = 0, i, n;
    long r;
    for (i = n = 1; i < argc; i++) {                    /* -y যেখানেই থাক */
        if (!strcmp(argv[i], "-y")) force = 1;
        else argv[n++] = argv[i];
    }
    if (n != 2 || argv[1][0] == '-') {
        fprintf(stderr, "usage: growfs /dev/sda2 [-y]   make an ext2 disk as large as its partition\n"
                        "                               (files stay, no restart, / too)\n");
        return 2;
    }
    dev = !strncmp(argv[1], "/dev/", 5) ? argv[1] + 5 : argv[1];
    if (!find_mount(dev, path, sizeof(path))) {
        fprintf(stderr, "growfs: /dev/%s: %s\n", dev, why(ENXIO));
        return 1;
    }
    show("now", path);
    if (!force) {
        if (!strcmp(path, "/") && old_kernels())
            printf("These older kernels in /boot can use the larger disk, but do not repair it at boot\n"
                   "(see: rozhelp growfs).\n");
        printf("Make /dev/%s (%s) as large as its partition? It gets a journal if it has none.\n"
               "Copy important files to another disk first. [y/N] ", dev, path);
        fflush(stdout);
        if (!fgets(b, sizeof(b), stdin) || (b[0] != 'y' && b[0] != 'Y')) { printf("nothing changed\n"); return 1; }
    }
    printf("Growing /dev/%s, please wait...\n", dev);
    fflush(stdout);
    r = rozos_diskctl(ROZOS_DISK_GROW, dev, NULL, 0);
    if (r < 0 && (errno == ENOLINK || errno == E2BIG)) {
        int small = errno == E2BIG, have = rozos_diskctl(ROZOS_DISK_JOURNAL, dev, NULL, 0) > 0;
        r = 0;
        if (small) r = rozos_diskctl(ROZOS_DISK_JOURNAL_REMOVE, dev, NULL, 0);
        else if (have) { errno = ENOLINK; r = -1; }     /* আছে, কিন্তু চালু নয় */
        if (r == 0 && (r = rozos_diskctl(ROZOS_DISK_JOURNAL_ADD, dev, NULL, 0)) == 0) {
            printf("journal %s\n", small ? "replaced by a larger one" : "added");
            r = rozos_diskctl(ROZOS_DISK_GROW, dev, NULL, 0);
        } else if (small) fprintf(stderr, "growfs: the old journal was removed (see: journal)\n");
    }
    if (r < 0) {
        fprintf(stderr, "growfs: /dev/%s: %s\n", dev, why(errno));
        return errno == EALREADY ? 0 : 1;
    }
    show("new", path);
    return 0;
}
