/* rozOS — /bin/kmon: কার্নেল মনিটর (kmon) ডাকা (ধাপ ৭)
 *
 * kmon কার্নেলের ভেতরে আলাদা থ্রেডে চলে; kmon-এ "exit" দিলে এখানে ফেরে।
 * (পরে Ctrl+K দিয়েও ডাকা যাবে।)
 * ধাপ ১৪: kmon সরাসরি কনসোলে (পর্দা আর কিবোর্ড) কথা বলে — ডেস্কটপের টার্মিনাল-উইন্ডো
 * (PTY) থেকে নয়। তাই stdin কনসোল বা serial না হলে বুঝিয়ে বলে থামে। */

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <rozos.h>
#include <sys/stat.h>

/* stdin কি /dev/console বা /dev/serial0? */
static int on_console(void)
{
    struct stat a, b;
    if (fstat(0, &a) < 0) return 0;
    if (stat("/dev/console", &b) == 0 && a.st_ino == b.st_ino) return 1;
    if (stat("/dev/serial0", &b) == 0 && a.st_ino == b.st_ino) return 1;
    return 0;
}

/* ধাপ ৪১গ: kmon locks — একটা পড়ার-কমান্ডের উত্তর এখানেই (টার্মিনাল-উইন্ডো, পাইপ বা ফাইলে) */
static int one_command(int argc, char **argv)
{
    static char out[256 * 1024];
    char cmd[128] = "";
    int i;
    long n;
    for (i = 1; i < argc; i++) {
        if (strlen(cmd) + strlen(argv[i]) + 2 > sizeof(cmd)) break;
        if (i > 1) strcat(cmd, " ");
        strcat(cmd, argv[i]);
    }
    n = i < argc ? -1 : rozos_kcmd(cmd, out, sizeof(out));
    if (n < 0) {
        fprintf(stderr, "kmon: \"%s\" can only be used inside kmon (see: help kmon)\n", cmd);
        return 1;
    }
    fwrite(out, 1, (size_t)n, stdout);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1) return one_command(argc, argv);
    if (!on_console()) {
        fprintf(stderr, "kmon: the kernel monitor talks to the text console directly, not to a\n"
                        "terminal window. Use the serial terminal (make run-serial), or go to the\n"
                        "text console: Start > Text mode (or `textmode`), then run kmon.\n");
        return 1;
    }
    fflush(stdout);
    if (rozos_kmon() < 0) {
        fprintf(stderr, "kmon: %s\n", errno == EBUSY ? "already running" : strerror(errno));
        return 1;
    }
    return 0;
}
