/* rozOS — display: পর্দার মাপ দেখা আর বদলানো, গ্রাফিক্স কার্ডের চেনা তথ্য (ধাপ ৪২aw)
 *
 *   display              ড্রাইভার, এখনকার মাপ, যে মাপগুলো চলে, NVIDIA কার্ডের তথ্য (/dev/gpuinfo)
 *   display 1280x720     এখনই এই মাপ (মনে রাখা হয় না; স্থায়ী: Settings > Display)
 * বদলানো যায় শুধু ড্রাইভার থাকলে (এখন virtio-gpu); বুটলোডারের ফ্রেমবাফারে মাপ বাছা: kinstall --resolution */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/fb.h>

int main(int argc, char **argv)
{
    struct rozos_fb_info fi;
    struct rozos_fb_modes m;
    unsigned w, h, i;
    char line[200];
    FILE *f;
    int fd, can, tail = 0;
    if (argc > 2 || (argc == 2 && (sscanf(argv[1], "%ux%u%n", &w, &h, &tail) != 2 || argv[1][tail] || !w || !h || w > 65535 || h > 65535))) {
        fprintf(stderr, "usage: display              show the screen and the sizes it can have\n"
                        "       display 1280x720     change the size now\n");
        return 2;
    }
    fd = open("/dev/fb0", O_RDWR);
    if (fd < 0 || ioctl(fd, FBIO_ROZ_GETINFO, &fi) < 0 || ioctl(fd, FBIO_ROZ_MODES, &m) < 0) {
        fprintf(stderr, "display: /dev/fb0: %s\n", strerror(errno));
        return 1;
    }
    can = (fi.reserved[2] & ROZ_FB_CAN_SETMODE) != 0;
    if (argc == 2) {
        if (ioctl(fd, FBIO_ROZ_SETMODE, ROZ_FB_SIZE(w, h)) == 0) return 0;
        if (!can) fprintf(stderr, "display: the boot framebuffer has one size; choose it at boot with 'kinstall --resolution %ux%u'\n", w, h);
        else if (errno == EINVAL) fprintf(stderr, "display: %ux%u is not in the list ('display' shows it)\n", w, h);
        else fprintf(stderr, "display: %s\n", strerror(errno));
        return 1;
    }
    printf("Driver:  %s\nScreen:  %u x %u, %u buffer%s\n", m.driver, fi.width, fi.height, fi.reserved[0], fi.reserved[0] == 1 ? "" : "s");
    if (can) {
        printf("Sizes:  ");
        for (i = 0; i < m.count; i++) printf(" %ux%u%s", m.mode[i].width, m.mode[i].height, m.mode[i].width == fi.width && m.mode[i].height == fi.height ? "*" : "");
        printf("\n");
    }
    f = fopen("/dev/gpuinfo", "r");
    if (f) {
        printf("NVIDIA graphics card:\n");
        while (fgets(line, sizeof(line), f)) {
            char *e = strchr(line, '=');
            if (!e) continue;
            *e = 0;
            printf("  %-8s %s", line, e + 1);
        }
        fclose(f);
    }
    return 0;
}
