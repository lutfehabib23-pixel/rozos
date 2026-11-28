/* rozOS — rozlog: সমস্যা খুঁজতে যা যা লাগে, এক ফাইলে (ধাপ ২৭ক-২)
 *
 *   rozlog            /var/log/rozlog-YYYY-MM-DD-HHMMSS.txt বানায়, আর দ্বিতীয় USB পেনড্রাইভ
 *                     (FAT/exFAT, বুটের নয়) লাগানো থাকলে তার rozOS-logs/-এ কপি করে —
 *                     সাথে /var/log/kernel.log আর আগের বুটগুলোর kernel.log.1-4
 *   rozlog -o FILE    নিজের দেওয়া নামে (কপি হয় না)
 *   rozlog -n         পেনড্রাইভে কপি নয়
 *
 * ভেতরে: সংস্করণ, সময়, মেমোরি, mounts, প্রসেস, আর কার্নেলের bootlog, usbstat, nic, netlog, net,
 * disks, df, lspci, pmm, heap, irq, শেষে dmesg (/dev/kmsg)। কার্নেলের অংশ rozos_kcmd দিয়ে
 * (kmon-এর একই কমান্ড, পর্দায় না দেখিয়ে)। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/sysinfo.h>
#include <rozos.h>

static FILE *out;
static char *big;
#define BIG (512 * 1024)

static void section(const char *title)
{
    fprintf(out, "\n==================== %s ====================\n", title);
}

static void kcmd(const char *cmd)
{
    long n;
    section(cmd);
    n = rozos_kcmd(cmd, big, BIG);
    if (n < 0) fprintf(out, "(not available)\n");
    else fwrite(big, 1, (size_t)n, out);
}

static void file_into(const char *path, const char *title)
{
    int fd = open(path, O_RDONLY);
    ssize_t n;
    section(title);
    if (fd < 0) { fprintf(out, "(cannot open %s)\n", path); return; }
    while ((n = read(fd, big, BIG)) > 0) fwrite(big, 1, (size_t)n, out);
    close(fd);
}

/* /etc/rozos.conf-এর utc_offset=+06:00 → সেকেন্ড (ডেস্কটপের ঘড়ির মতো) */
static long utc_offset(void)
{
    char line[200];
    long sec = 0;
    FILE *f = fopen("/etc/rozos.conf", "r");
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "utc_offset=", 11)) {
            const char *p = line + 11;
            int sign = 1, h = 0, m = 0;
            if (*p == '-') { sign = -1; p++; } else if (*p == '+') p++;
            while (*p >= '0' && *p <= '9') h = h * 10 + (*p++ - '0');
            if (*p == ':') { p++; while (*p >= '0' && *p <= '9') m = m * 10 + (*p++ - '0'); }
            sec = sign * (h * 3600L + m * 60L);
        }
    }
    fclose(f);
    return sec;
}

static void disk_of(const char *src, char *o, size_t n)
{
    size_t l = strlen(src);
    while (l > 0 && src[l - 1] >= '0' && src[l - 1] <= '9') l--;
    if (l >= n) l = n - 1;
    memcpy(o, src, l);
    o[l] = 0;
}

/* দ্বিতীয় পেনড্রাইভ: /mnt/usb*-এ fat/exfat, "/"-এর ডিস্কের নয় (librozgfx-এর gfx_usb_stick_dir-এর নিয়ম) */
static int usb_stick_dir(char *o, size_t size)
{
    char buf[4096], root[32] = "", src[64], path[200], fs[32], kind[32], d[32];
    long n = rozos_mounts(buf, sizeof(buf) - 1);
    const char *p;
    if (n <= 0) return -1;
    buf[n] = 0;
    for (p = buf; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL)
        if (sscanf(p, "%63s %199s %31s %31s", src, path, fs, kind) == 4 && !strcmp(path, "/")) disk_of(src, root, sizeof(root));
    for (p = buf; p && *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : NULL) {
        if (sscanf(p, "%63s %199s %31s %31s", src, path, fs, kind) == 4 && !strncmp(path, "/mnt/usb", 8) &&
            (!strcmp(fs, "fat") || !strcmp(fs, "exfat"))) {
            disk_of(src, d, sizeof(d));
            if (!root[0] || strcmp(d, root)) { snprintf(o, size, "%s", path); return 0; }
        }
    }
    return -1;
}

static int copy_file(const char *from, const char *to)
{
    int in = open(from, O_RDONLY), o, ok = 1;
    ssize_t r;
    if (in < 0) return -1;
    o = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (o < 0) { close(in); return -1; }
    while ((r = read(in, big, BIG)) > 0)
        if (write(o, big, (size_t)r) != r) { ok = 0; break; }
    if (r < 0) ok = 0;
    close(in);
    if (close(o) < 0) ok = 0;
    return ok ? 0 : -1;
}

int main(int argc, char **argv)
{
    char path[256], name[96], stamp[64], dir[256];
    const char *custom = NULL;
    int nocopy = 0, i;
    time_t t = time(NULL) + utc_offset();
    struct tm *tm = gmtime(&t);
    struct utsname u;
    struct sysinfo si;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) custom = argv[++i];
        else if (!strcmp(argv[i], "-n")) nocopy = 1;
        else {
            fprintf(stderr, "usage: rozlog [-o FILE] [-n]\n"
                            "  collects version, memory, mounts, processes, USB, network and kernel\n"
                            "  messages in one file (/var/log/rozlog-...txt) and copies it, with\n"
                            "  /var/log/kernel.log*, to a second USB stick (-n: no copy)\n");
            return 2;
        }
    }
    big = (char *)malloc(BIG);
    if (!big) { fprintf(stderr, "rozlog: out of memory\n"); return 1; }
    snprintf(stamp, sizeof(stamp), "%04d-%02d-%02d-%02d%02d%02d", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
             tm->tm_hour, tm->tm_min, tm->tm_sec);
    snprintf(name, sizeof(name), "rozlog-%s.txt", stamp);
    mkdir("/var", 0755);
    mkdir("/var/log", 0755);
    if (custom) snprintf(path, sizeof(path), "%s", custom);
    else snprintf(path, sizeof(path), "/var/log/%s", name);
    out = fopen(path, "w");
    if (!out) { perror(path); return 1; }

    fprintf(out, "rozlog %s (local time, utc_offset from /etc/rozos.conf)\n", stamp);
    if (uname(&u) == 0) fprintf(out, "%s %s %s %s %s\n", u.sysname, u.release, u.version, u.machine, u.nodename);
    if (sysinfo(&si) == 0)
        fprintf(out, "uptime %ld s, RAM %lu MiB, free %lu MiB, processes %u\n", (long)si.uptime,
                (unsigned long)(si.totalram * si.mem_unit >> 20), (unsigned long)(si.freeram * si.mem_unit >> 20),
                (unsigned)si.procs);
    section("mounts (device path fs kind label)");
    {
        long n = rozos_mounts(big, BIG - 1);
        if (n > 0) fwrite(big, 1, (size_t)n, out);
    }
    section("processes (pid ppid state cpu_ms threads mem_kib name)");
    {
        long n = rozos_proc_list(big, BIG - 1);
        if (n > 0) fwrite(big, 1, (size_t)n, out);
    }
    section("USB devices");
    {
        long n = rozos_usb_list(big, BIG - 1);
        if (n > 0) fwrite(big, 1, (size_t)n, out);
    }
    kcmd("usbstat");
    kcmd("disks");
    kcmd("df");
    kcmd("net");
    kcmd("nic");
    kcmd("netlog");
    kcmd("lspci");
    kcmd("pmm");
    kcmd("heap");
    kcmd("irq");
    kcmd("ps");
    kcmd("bootlog");
    file_into("/dev/kmsg", "dmesg (kernel messages since boot)");
    fclose(out);
    printf("saved %s\n", path);

    if (!custom && !nocopy) {
        if (usb_stick_dir(dir, sizeof(dir)) == 0) {
            char to[400], from[64];
            size_t l = strlen(dir);
            int k, copied = 0;
            snprintf(dir + l, sizeof(dir) - l, "/rozOS-logs");
            mkdir(dir, 0755);
            snprintf(to, sizeof(to), "%s/%s", dir, name);
            if (copy_file(path, to) == 0) { printf("copied to %s\n", to); copied++; }
            /* kernel.log আর আগের বুটগুলো — নামে সময় যোগ করে (আগের কপি মুছে না যায়) */
            for (k = 0; k <= 4; k++) {
                if (k) snprintf(from, sizeof(from), "/var/log/kernel.log.%d", k);
                else snprintf(from, sizeof(from), "/var/log/kernel.log");
                if (access(from, F_OK) != 0) continue;
                if (k) snprintf(to, sizeof(to), "%s/kernel-%s-boot-%d.log", dir, stamp, k);
                else snprintf(to, sizeof(to), "%s/kernel-%s.log", dir, stamp);
                if (copy_file(from, to) == 0) copied++;
            }
            printf("%d file%s on the USB stick in %s\n", copied, copied == 1 ? "" : "s", dir);
        } else {
            printf("(no second USB stick - plug in a FAT32/exFAT one to get a copy there)\n");
        }
    }
    sync();
    return 0;
}
