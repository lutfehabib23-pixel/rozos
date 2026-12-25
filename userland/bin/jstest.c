/* rozOS — jstest: গেমপ্যাড/জয়স্টিক দেখা (ধাপ ৪০খ; /dev/js0..3, <sys/joystick.h>)
 *
 *   jstest            লাগানো গেমপ্যাডের তালিকা, তারপর প্রথমটার অক্ষ/বোতাম/hat চলমান (Ctrl+C = থামা)
 *   jstest N          /dev/jsN চলমান
 *   jstest -1 [N]     একবার ছেপে বের হওয়া (স্ক্রিপ্ট/systest) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/joystick.h>

static int read_js(int n, struct rozos_js_state *s)
{
    char path[16];
    int fd, r;
    snprintf(path, sizeof(path), "/dev/js%d", n);
    fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    r = (int)pread(fd, s, sizeof(*s), 0);
    close(fd);
    return r == (int)sizeof(*s) && s->magic == ROZOS_JS_MAGIC ? 0 : -1;
}

static void print_line(int n, const struct rozos_js_state *s, int live)
{
    int k;
    char hat[8];
    printf("%sjs%d:", live ? "\r" : "", n);
    for (k = 0; k < s->naxes; k++) printf(" %c%+6d", "XYZxyzsd"[s->axis_usage[k] >= 0x30 && s->axis_usage[k] <= 0x37
                                                         ? s->axis_usage[k] - 0x30 : 0], s->axes[k]);
    for (k = 0; k < s->nhats; k++) {
        int h = s->hats[k], i = 0;
        if (h & ROZOS_JS_HAT_UP) hat[i++] = 'U';
        if (h & ROZOS_JS_HAT_DOWN) hat[i++] = 'D';
        if (h & ROZOS_JS_HAT_LEFT) hat[i++] = 'L';
        if (h & ROZOS_JS_HAT_RIGHT) hat[i++] = 'R';
        if (!i) hat[i++] = '-';
        hat[i] = 0;
        printf("  hat %-2s", hat);
    }
    printf("  buttons ");
    for (k = 0; k < s->nbuttons; k++) putchar((s->buttons | s->pressed) & (1u << k) ? '0' + (k + 1) % 10 : '.');
    printf(live ? "   " : "\n");
    fflush(stdout);
}

int main(int argc, char **argv)
{
    struct rozos_js_state s;
    int once = 0, n = -1, i, any = 0;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-1")) once = 1;
        else if (argv[i][0] >= '0' && argv[i][0] <= '3' && !argv[i][1]) n = argv[i][0] - '0';
        else { fprintf(stderr, "usage: jstest [-1] [0-3]\n"); return 2; }
    }
    for (i = 0; i < ROZOS_JS_MAX; i++) {
        if (read_js(i, &s) < 0 || !s.connected) continue;
        any = 1;
        printf("js%d: \"%s\" %04x:%04x, %s, %u axes, %u buttons, %u hat(s)\n", i, s.name, s.vendor, s.product,
               s.gamepad ? "gamepad" : "joystick", s.naxes, s.nbuttons, s.nhats);
        if (n < 0) n = i;
    }
    if (!any) {
        printf("no gamepad - plug in a USB gamepad (Xbox controllers: not yet). help joystick\n");
        return 1;
    }
    if (n < 0 || read_js(n, &s) < 0 || !s.connected) { fprintf(stderr, "jstest: /dev/js%d: nothing plugged in\n", n); return 1; }
    if (once) { print_line(n, &s, 0); return 0; }
    printf("js%d live - press the buttons, move the sticks; Ctrl+C stops\n", n);
    for (;;) {
        if (read_js(n, &s) < 0 || !s.connected) { printf("\njs%d: unplugged\n", n); return 0; }
        print_line(n, &s, 1);
        usleep(50000);
    }
}
