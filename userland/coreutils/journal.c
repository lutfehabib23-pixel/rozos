/* rozOS — journal (ধাপ ৪১ধ): ext2 ডিস্কে ext3-এর journal যোগ করা, দেখা, সরানো
 *   journal                      mount করা প্রতিটা ext2 ডিস্কের journal-এর অবস্থা
 *   journal add /dev/sda2        যোগ: ফাইল থাকে, umount বা restart লাগে না ("/"-তেও), সাথে সাথে চালু
 *   journal remove /dev/sda2     আবার সাধারণ ext2
 *   -y                           প্রশ্ন ছাড়া
 * কাজটা কার্নেলের (fs/ext2.c, rozos_diskctl)। "/"-এ যোগের আগে /boot-এর জমা কার্নেলগুলো দেখা হয়: journal replay জানে না এমন
 * (0.41.13-এর আগের) কার্নেল হঠাৎ বন্ধ হওয়া journal-সহ ডিস্ক mount করতে পারে না। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <rozos.h>

static char mounts[8192];

static const char *why(int e)
{
    switch (e) {
    case ENODEV:     return "no such disk (see mount)";
    case ENXIO:      return "not a mounted ext2 disk (mount it first)";
    case EROFS:      return "the disk is read-only";
    case EBUSY:      return "a journal is being added right now";
    case EEXIST:     return "it already has a journal";
    case ENOENT:     return "it has no journal";
    case ENOSPC:     return "not enough free space";
    case EUCLEAN:    return "the disk has errors or was not checked - run e2fsck on a PC, or restart without nofsck";
    case EFBIG:      return "the disk is too large for its small block size";
    case EOPNOTSUPP: return "this old ext2 version cannot have a journal";
    case EINVAL:
    case ENOSYS:     return "this kernel cannot do it (update rozOS)";
    }
    return strerror(e);
}

/* ফাইলে journal replay-র কোড আছে কিনা (কার্নেলের নিজের বার্তা ধরে); পড়া না গেলে 1 (সাবধানবার্তা নয়) */
static int can_replay(const char *path)
{
    static const char key[] = "journal replayed in";
    static char buf[65536 + sizeof(key)];
    size_t keep = 0, k = sizeof(key) - 1;
    ssize_t n;
    int fd = open(path, O_RDONLY), found = 0;
    if (fd < 0) return 1;
    while (!found && (n = read(fd, buf + keep, 65536)) > 0) {
        size_t len = keep + (size_t)n, i;
        for (i = 0; i + k <= len; i++) {
            const char *p = memchr(buf + i, key[0], len - k + 1 - i);
            if (!p) break;
            i = (size_t)(p - buf);
            if (!memcmp(p, key, k)) { found = 1; break; }
        }
        keep = len < k - 1 ? len : k - 1;
        memmove(buf, buf + len - keep, keep);
    }
    close(fd);
    return found;
}

static int old_kernel(const char *path)
{
    if (can_replay(path)) return 0;
    printf("  %s\n", path);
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

/* mount তালিকার প্রতিটা সারি; want থাকলে শুধু সেটার জায়গা path-এ। ফেরত: পাওয়া গেছে */
static int each_mount(const char *want, char *path_out, size_t size)
{
    char *line = mounts;
    int found = 0;
    if (rozos_mounts(mounts, sizeof(mounts)) < 0) { perror("journal"); exit(1); }
    while (*line) {
        char dev[64] = "", path[256] = "", fs[32] = "";
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        sscanf(line, "%63s %255s %31s", dev, path, fs);
        if (!strcmp(fs, "ext2")) {
            const char *name = !strncmp(dev, "/dev/", 5) ? dev + 5 : dev;
            if (want) {
                if (!strcmp(name, want)) { snprintf(path_out, size, "%s", path); return 1; }
            } else {
                long r = rozos_diskctl(ROZOS_DISK_JOURNAL, name, NULL, 0);
                printf("/dev/%-8s %-18s ", name, path);
                if (r < 0) printf("%s\n", why(errno));
                else if (!r) printf("no journal (ext2)\n");
                else printf("journal %ld MiB, %s\n", r >> 8, r & ROZOS_JOURNAL_STOPPED ? "stopped after an error (disk is read-only)" :
                            r & ROZOS_JOURNAL_ACTIVE ? "on" : "not in use (see dmesg)");
                found++;
            }
        }
        if (!nl) break;
        line = nl + 1;
    }
    return found;
}

static int yes(const char *q)
{
    char b[16];
    printf("%s [y/N] ", q);
    fflush(stdout);
    return fgets(b, sizeof(b), stdin) && (b[0] == 'y' || b[0] == 'Y');
}

int main(int argc, char **argv)
{
    const char *dev;
    char path[256] = "";
    int add, force = 0, i, n;
    long r;
    if (argc == 1) {
        if (!each_mount(NULL, NULL, 0)) printf("no ext2 disk is mounted\n");
        return 0;
    }
    for (i = n = 1; i < argc; i++) {                    /* -y যেখানেই থাক */
        if (!strcmp(argv[i], "-y")) force = 1;
        else argv[n++] = argv[i];
    }
    argc = n;
    if (argc != 3 || ((add = !strcmp(argv[1], "add")) == 0 && strcmp(argv[1], "remove"))) {
        fprintf(stderr, "usage: journal                      show the journal of every ext2 disk\n"
                        "       journal add /dev/sda2 [-y]   add one (files stay, no restart)\n"
                        "       journal remove /dev/sda2 [-y]\n");
        return 2;
    }
    dev = !strncmp(argv[2], "/dev/", 5) ? argv[2] + 5 : argv[2];
    if (!each_mount(dev, path, sizeof(path))) {
        fprintf(stderr, "journal: /dev/%s: %s\n", dev, why(ENXIO));
        return 1;
    }
    if (add && !strcmp(path, "/") && rozos_diskctl(ROZOS_DISK_JOURNAL, dev, NULL, 0) == 0) {
        if (old_kernels()) {
            printf("These older kernels in /boot cannot start from a disk with a journal after a power cut.\n"
                   "Update them first if you want to keep them as a fallback (see: rozhelp journal).\n");
            if (!force && !yes("Add the journal anyway?")) { printf("nothing changed\n"); return 1; }
        }
    }
    printf("%s the journal on /dev/%s (%s), please wait...\n", add ? "Adding" : "Removing", dev, path);
    fflush(stdout);
    r = rozos_diskctl(add ? ROZOS_DISK_JOURNAL_ADD : ROZOS_DISK_JOURNAL_REMOVE, dev, NULL, 0);
    if (r < 0) {
        fprintf(stderr, "journal: /dev/%s: %s\n", dev, why(errno));
        return 1;
    }
    each_mount(NULL, NULL, 0);
    return 0;
}
