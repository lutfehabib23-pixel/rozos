/* rozOS — screenshot: পুরো পর্দা PNG হিসেবে সেভ (ধাপ ২৭ক)
 *
 *   screenshot            এখনই
 *   screenshot -d 5       ৫ সেকেন্ড পরে (মেনু খুলে রাখার সময় দিতে)
 *   screenshot -o FILE    নিজের দেওয়া নামে (USB-তে কপি হয় না)
 *
 * ডেস্কটপ আর টেক্সট কনসোল দুটোতেই চলে: /dev/fb0 পড়ে (mmap নয় — তাতে কনসোল আঁকা থামত)।
 * ফাইল: ~/Pictures/Screenshots/screenshot-YYYY-MM-DD-HHMMSS.png, আর দ্বিতীয় USB
 * পেনড্রাইভ (FAT/exFAT) লাগানো থাকলে তার rozOS-screenshots/-এ কপি (librozgfx-এর
 * gfx_save_screenshot)। ডেস্কটপে Print Screen / Alt+Print Screen চাপলেও একই কাজ (rozwm)।
 *
 * ধাপ ২৭ক-৩: `screenshot --from RAW --result RES` — rozwm-এর তোলা ছবি (/tmp-এ "RZSH" w h আর
 * পিক্সেল) পেছনে বসে PNG করা, সেভ, USB-তে কপি; ফলের এক লাইন RES-এ (rozwm দেখায়)। এতে
 * পেনড্রাইভ ধীর/খারাপ হলেও ডেস্কটপ আটকায় না। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/fb.h>
#include <rozgfx.h>
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

/* ধাপ ২৭ক-৩: rozwm-এর তোলা ছবি থেকে */
static int from_raw(const char *raw, const char *res)
{
    FILE *f = fopen(raw, "rb"), *r;
    int32_t hd[3];
    gfx_surface *s = NULL;
    char saved[256], usb[256], dir[256], msg[300];
    int row, ok = 0, had_stick;
    if (f && fread(hd, sizeof(hd), 1, f) == 1 && hd[0] == 0x48535a52 && hd[1] > 0 && hd[2] > 0 &&
        hd[1] <= 16384 && hd[2] <= 16384 && (s = gfx_surface_new(hd[1], hd[2])) != NULL) {
        ok = 1;
        for (row = 0; row < hd[2] && ok; row++)
            if (fread(s->px + (size_t)row * s->stride, 4, (size_t)hd[1], f) != (size_t)hd[1]) ok = 0;
    }
    if (f) fclose(f);
    unlink(raw);
    had_stick = gfx_usb_stick_dir(dir, sizeof(dir)) == 0;
    if (!ok || gfx_save_screenshot(s, saved, sizeof(saved), usb, sizeof(usb)) != 0) {
        snprintf(msg, sizeof(msg), "Screenshot could not be saved");
        ok = 0;
    } else {
        const char *b = strrchr(saved, '/');
        snprintf(msg, sizeof(msg), "Screenshot saved: %s%s", b ? b + 1 : saved,
                 usb[0] ? " (also on the USB stick)" : had_stick ? " - the USB stick did not take the copy" : "");
    }
    if (s) gfx_surface_free(s);
    r = fopen(res, "w");
    if (r) { fprintf(r, "%s\n", msg); fclose(r); }
    return ok ? 0 : 1;
}

static void usage(void)
{
    fprintf(stderr, "usage: screenshot [-d SECONDS] [-o FILE.png]\n"
                    "  saves the whole screen as PNG in ~/Pictures/Screenshots\n"
                    "  (and on a second USB stick, if one is plugged in)\n");
}

int main(int argc, char **argv)
{
    struct rozos_fb_info fi;
    const char *out = NULL;
    int delay = 0, fd, i;
    gfx_surface *s;
    unsigned char *row;
    char saved[256], usb[256];
    if (argc == 5 && !strcmp(argv[1], "--from") && !strcmp(argv[3], "--result")) return from_raw(argv[2], argv[4]);
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-d") && i + 1 < argc) delay = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else { usage(); return 2; }
    }
    if (delay > 0) {
        printf("screenshot in %d second%s...\n", delay, delay == 1 ? "" : "s");
        fflush(stdout);
        sleep((unsigned)delay);
    }
    fd = open("/dev/fb0", O_RDONLY);
    if (fd < 0 || ioctl(fd, FBIO_ROZ_GETINFO, &fi) < 0 || fi.bpp != 32) {
        fprintf(stderr, "screenshot: no framebuffer (/dev/fb0)\n");
        return 1;
    }
    s = gfx_surface_new((int)fi.width, (int)fi.height);
    row = (unsigned char *)malloc(fi.pitch);
    if (!s || !row) { fprintf(stderr, "screenshot: out of memory\n"); return 1; }
    for (i = 0; i < (int)fi.height; i++) {
        uint32_t *src = (uint32_t *)row, x;
        if (pread(fd, row, fi.pitch, (off_t)i * fi.pitch) != (ssize_t)fi.pitch) {
            fprintf(stderr, "screenshot: cannot read the screen\n");
            return 1;
        }
        for (x = 0; x < fi.width; x++) {
            uint32_t p = src[x];
            s->px[(size_t)i * s->stride + x] = 0xFF000000u | (((p >> fi.red_shift) & 255) << 16) |
                                               (((p >> fi.green_shift) & 255) << 8) | ((p >> fi.blue_shift) & 255);
        }
    }
    close(fd);
    if (out) {
        char dir[256];
        if (gfx_save_png(s, out) != 0) { fprintf(stderr, "screenshot: cannot write %s\n", out); return 1; }
        printf("saved %s\n", out);
        if (gfx_usb_stick_dir(dir, sizeof(dir)) == 0) printf("(a USB stick is at %s - copy it there with cp)\n", dir);
        sync();
        return 0;
    }
    if (gfx_save_screenshot(s, saved, sizeof(saved), usb, sizeof(usb)) != 0) {
        fprintf(stderr, "screenshot: cannot save in %s\n", roz_home("Pictures/Screenshots"));
        return 1;
    }
    printf("saved %s\n", saved);
    if (usb[0]) printf("copied to %s\n", usb);
    else printf("(no second USB stick - plug in a FAT32/exFAT one to get a copy there)\n");
    return 0;
}
