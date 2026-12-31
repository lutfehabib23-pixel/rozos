/* rozOS — volume: শব্দের ভলিউম দেখা/বদলানো (/dev/mixer, ধাপ ৩৩খ)
 *   volume            এখনকার ভলিউম
 *   volume 70         দুই দিকেই ৭০%
 *   volume 80 60      বাম ৮০%, ডান ৬০%
 *   volume mute / unmute */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/soundcard.h>

int main(int argc, char **argv)
{
    int m = open("/dev/mixer", O_RDWR), v = 0;
    const char *saved = "/etc/rozos-volume", *h = getenv("HOME");
    char own[300];
    if (geteuid() != 0 && h && h[0]) {           /* ধাপ ৪২প: ইউজার /etc-তে লিখতে পারে না, নিজেরটা নিজের ফোল্ডারে */
        snprintf(own, sizeof(own), "%s/.config", h);
        mkdir(own, 0755);
        snprintf(own, sizeof(own), "%s/.config/volume", h);
        saved = own;
    }
    if (m < 0) { fprintf(stderr, "volume: no sound card driver (help sound)\n"); return 1; }
    if (ioctl(m, SOUND_MIXER_READ_VOLUME, &v) < 0) { perror("volume"); return 1; }
    if (argc >= 2) {
        int l, r;
        if (!strcmp(argv[1], "mute")) {
            FILE *f = fopen(saved, "w");
            if (f) { fprintf(f, "%d\n", v); fclose(f); }
            l = r = 0;
        } else if (!strcmp(argv[1], "unmute")) {
            FILE *f = fopen(saved, "r");
            int old = 0x6464;
            if (f) { if (fscanf(f, "%d", &old) != 1) old = 0x6464; fclose(f); }
            l = old & 0xFF; r = (old >> 8) & 0xFF;
            if (l == 0 && r == 0) l = r = 100;
        } else {
            l = atoi(argv[1]);
            r = argc >= 3 ? atoi(argv[2]) : l;
            if (l < 0 || l > 100 || r < 0 || r > 100) { fprintf(stderr, "usage: volume [0-100 [0-100]] | mute | unmute\n"); return 2; }
        }
        v = l | (r << 8);
        if (ioctl(m, SOUND_MIXER_WRITE_VOLUME, &v) < 0) { perror("volume"); return 1; }
    }
    printf("volume: %d%%", v & 0xFF);
    if ((v & 0xFF) != ((v >> 8) & 0xFF)) printf(" (left) %d%% (right)", (v >> 8) & 0xFF);
    printf("%s\n", v == 0 ? " - muted" : "");
    close(m);
    return 0;
}
