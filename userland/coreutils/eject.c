/* rozOS — eject [DEVICE | FOLDER] (ধাপ ৪১ল): CD/DVD umount করে ড্রাইভের দরজা খোলা
 *   eject            প্রথম CD/DVD
 *   eject cda        বা /dev/cda, বা /mnt/cd */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <rozos.h>

int main(int argc, char **argv)
{
    static struct rozos_diskinfo di[64];
    static char mb[8192];
    char dev[32] = "";
    long i, n;
    if (argc > 2 || (argc == 2 && argv[1][0] == '-')) { fprintf(stderr, "usage: eject [cda | /mnt/cd]\n"); return 2; }
    if (argc == 2) {
        char *line, *save;
        snprintf(dev, sizeof(dev), "%s", !strncmp(argv[1], "/dev/", 5) ? argv[1] + 5 : argv[1]);
        n = rozos_mounts(mb, sizeof(mb) - 1);
        mb[n > 0 ? n : 0] = '\0';
        for (line = strtok_r(mb, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            char d[32], mp[256];
            if (sscanf(line, "%31s %255s", d, mp) == 2 && !strcmp(mp, argv[1])) snprintf(dev, sizeof(dev), "%s", d);
        }
    } else {
        n = rozos_diskctl(ROZOS_DISK_LIST, NULL, di, sizeof(di));
        for (i = 0; i < n && i < 64 && !dev[0]; i++)
            if (!strncmp(di[i].name, "cd", 2) && !di[i].offline) snprintf(dev, sizeof(dev), "%s", di[i].name);
        if (!dev[0]) { fprintf(stderr, "eject: there is no disc in a CD/DVD drive\n"); return 1; }
    }
    if (rozos_diskctl(ROZOS_DISK_EJECT, dev, NULL, 0) < 0) {
        fprintf(stderr, "eject: %s: %s\n", dev, errno == EBUSY ? "a file on the disc is open - close it and try again" :
                errno == EINVAL ? "not a CD/DVD drive" : errno == ENODEV ? "no such drive, or no disc in it" : strerror(errno));
        return 1;
    }
    printf("eject: %s is open\n", dev);
    return 0;
}
