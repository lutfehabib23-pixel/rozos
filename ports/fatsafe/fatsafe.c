/* rozOS — FAT-এর সরঞ্জামের ডিস্ক-নিরাপত্তা (ধাপ ৪২aq): fatsafe.h দেখুন। dosfstools আর mtools দুটোর সাথেই লিংক হয় */
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <sys/stat.h>
#include <unistd.h>
#include <rozos.h>
#include "fatsafe.h"

static const char *base(const char *p)
{
    const char *b = strrchr(p, '/');
    return b ? b + 1 : p;
}

/* a আর b একই ডিস্কের? (sda আর sda2, nvmea আর nvmea1 …) */
static int same_disk(const char *a, const char *b)
{
    size_t la = strlen(a), lb = strlen(b);
    if (!strcmp(a, b)) return 1;
    if (la < lb && !strncmp(a, b, la) && (isdigit((unsigned char)b[la]) || b[la] == 'p')) return 1;
    if (lb < la && !strncmp(a, b, lb) && (isdigit((unsigned char)a[lb]) || a[lb] == 'p')) return 1;
    return 0;
}

int fatsafe_busy(const char *path, char *why, size_t n)
{
    static char buf[8192];
    static struct rozos_diskinfo di[64];
    struct stat st;
    const char *name;
    long k;
    int i;
    if (stat(path, &st) < 0 || S_ISREG(st.st_mode)) return 0;           /* ছবি-ফাইল (বা নেই: পরে নিজেই ভুল বলবে) */
    name = base(path);
    if (rozos_mounts(buf, sizeof(buf)) >= 0) {
        char *line = buf;
        while (*line) {
            char dev[64] = "", where[256] = "";
            char *nl = strchr(line, '\n');
            if (nl) *nl = 0;
            if (sscanf(line, "%63s %255s", dev, where) == 2 && same_disk(base(dev), name)) {
                snprintf(why, n, "%s is mounted on %s - umount it first (help fat-tools)", dev, where);
                return 1;
            }
            if (!nl) break;
            line = nl + 1;
        }
    }
    k = rozos_diskctl(ROZOS_DISK_LIST, NULL, di, sizeof(di));
    for (i = 0; i < k && i < 64; i++)
        if (di[i].is_boot && (same_disk(di[i].name, name) || (di[i].parent[0] && same_disk(di[i].parent, name)))) {
            snprintf(why, n, "rozOS runs from this disk (%s) - never here", di[i].name);
            return 1;
        }
    return 0;
}

const struct rozos_diskinfo *fatsafe_disk(int fd)
{
    static struct rozos_diskinfo di[64];
    struct stat me, st;
    char path[48];
    long k;
    int i;
    if (fstat(fd, &me) < 0 || S_ISREG(me.st_mode) || S_ISDIR(me.st_mode)) return NULL;
    k = rozos_diskctl(ROZOS_DISK_LIST, NULL, di, sizeof(di));
    for (i = 0; i < k && i < 64; i++) {
        snprintf(path, sizeof(path), "/dev/%s", di[i].name);
        if (stat(path, &st) == 0 && st.st_ino == me.st_ino) return &di[i];
    }
    return NULL;
}
