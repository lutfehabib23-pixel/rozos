/* rozOS — dmesg: কার্নেলের বার্তা (ধাপ ২৭ক-২)
 *
 *   dmesg          বুট থেকে কার্নেল যা যা লিখেছে (শেষ ২৫৬ KiB) — /dev/kmsg
 *   dmesg -p N     আগের বুটের (N = 1 আগেরটা … 4) — /var/log/kernel.log.N
 * এখনকার বুটের লেখা /var/log/kernel.log-এও থাকে (২ সেকেন্ড পরপর, বন্ধের আগে শেষবার)। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>

int main(int argc, char **argv)
{
    char buf[8192], path[64];
    const char *src = "/dev/kmsg";
    ssize_t n;
    int fd;
    if (argc > 2 && !strcmp(argv[1], "-p")) {
        int k = atoi(argv[2]);
        if (k < 1 || k > 4) { fprintf(stderr, "dmesg: -p 1..4 (earlier boots)\n"); return 2; }
        snprintf(path, sizeof(path), "/var/log/kernel.log.%d", k);
        src = path;
    } else if (argc > 1) {
        fprintf(stderr, "usage: dmesg [-p N]   kernel messages (N = an earlier boot, 1-4)\n");
        return 2;
    }
    fd = open(src, O_RDONLY);
    if (fd < 0) { perror(src); return 1; }
    while ((n = read(fd, buf, sizeof(buf))) > 0)
        if (write(1, buf, (size_t)n) != n) break;
    close(fd);
    return 0;
}
