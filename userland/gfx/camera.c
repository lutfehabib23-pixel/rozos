/*
 * camera — USB ক্যামেরা দেখা আর ছবি তোলা (ধাপ ৪২ছ)
 *
 * জানালা: `camera`। ছবি: Take photo (Space বা Enter) → ~/Pictures/Camera/photo-YYYY-MM-DD-HHMMSS.jpg।
 * Size: ক্যামেরার ধরন আর মাপ; Mirror: আয়নার মতো (শুধু দেখায়, ছবিতে নয়)।
 * শেল থেকে: camera -l (মাপের তালিকা), camera -o FILE.jpg [-s WxH] [-y] (একটা ছবি), camera -t SEC (গতি মাপা)।
 *
 * /dev/video0-এ V4L2 (linux/videodev2.h), USERPTR: DQBUF ছবিটা আমাদের বাফারে কপি করে। আলাদা থ্রেড ছবি নেয় আর
 * খোলে, জানালা শুধু নতুনটা আঁকে। MJPEG ছবি সেভ হয় ক্যামেরার নিজের JPEG হিসেবে, আবার চাপা নয় — শুধু
 * Huffman টেবিল না থাকলে (বেশিরভাগ webcam পাঠায় না) বসানো হয়।
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <linux/videodev2.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

#define DEV  "/dev/video0"
#define DIRP "Pictures/Camera"                   /* ধাপ ৪২ত: নিজের home-এ */
#define NBUF 2
#define MAXM 64

struct mode { uint32_t fmt; int w, h; };
static struct mode modes[MAXM];
static int nmodes, cur;
static char card[40];

static int fd = -1;
static unsigned char *buf[NBUF];
static uint32_t bufsz;

/* থ্রেড আর জানালার মাঝে */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_t th;
static volatile int th_on, th_stop, want_photo;
static int th_err;
static gfx_surface *shown, *fresh;                 /* fresh: নতুন, জানালা এখনো নেয়নি */
static volatile unsigned long npics, nbad;
static char photo_msg[300];
static int photo_ok;

/* JPEG-এর প্রমাণ Huffman টেবিল (ITU T.81, Annex K.3) */
static const unsigned char dht[432] = {
    0xFF,0xC4,0x00,0x1F,0x00,0x00,0x01,0x05,0x01,0x01,0x01,0x01,0x01,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0x02,
    0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,0xFF,0xC4,0x00,0xB5,0x10,0x00,0x02,0x01,0x03,0x03,0x02,0x04,0x03,0x05,0x05,
    0x04,0x04,0x00,0x00,0x01,0x7D,0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,0x22,0x71,
    0x14,0x32,0x81,0x91,0xA1,0x08,0x23,0x42,0xB1,0xC1,0x15,0x52,0xD1,0xF0,0x24,0x33,0x62,0x72,0x82,0x09,0x0A,0x16,0x17,0x18,
    0x19,0x1A,0x25,0x26,0x27,0x28,0x29,0x2A,0x34,0x35,0x36,0x37,0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4A,0x53,
    0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6A,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x83,
    0x84,0x85,0x86,0x87,0x88,0x89,0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,0xA8,0xA9,
    0xAA,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,0xC2,0xC3,0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,0xD5,0xD6,
    0xD7,0xD8,0xD9,0xDA,0xE1,0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xF1,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,0xF9,0xFA,
    0xFF,0xC4,0x00,0x1F,0x01,0x00,0x03,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0x02,
    0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,0xFF,0xC4,0x00,0xB5,0x11,0x00,0x02,0x01,0x02,0x04,0x04,0x03,0x04,0x07,0x05,
    0x04,0x04,0x00,0x01,0x02,0x77,0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,0x13,0x22,
    0x32,0x81,0x08,0x14,0x42,0x91,0xA1,0xB1,0xC1,0x09,0x23,0x33,0x52,0xF0,0x15,0x62,0x72,0xD1,0x0A,0x16,0x24,0x34,0xE1,0x25,
    0xF1,0x17,0x18,0x19,0x1A,0x26,0x27,0x28,0x29,0x2A,0x35,0x36,0x37,0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4A,
    0x53,0x54,0x55,0x56,0x57,0x58,0x59,0x5A,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6A,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,
    0x82,0x83,0x84,0x85,0x86,0x87,0x88,0x89,0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,
    0xA8,0xA9,0xAA,0xB2,0xB3,0xB4,0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,0xC2,0xC3,0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,
    0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,0xF9,0xFA
};

/* DHT নেই এমন MJPEG-এ টেবিল বসানো; ফেরত malloc (মাপ *on), না লাগলে NULL */
static unsigned char *add_dht(const unsigned char *b, size_t n, size_t *on)
{
    size_t i = 2;
    unsigned char *o;
    while (i + 4 <= n && b[i] == 0xFF) {
        if (b[i + 1] == 0xC4) return NULL;
        if (b[i + 1] == 0xDA) {
            o = malloc(n + sizeof(dht));
            if (!o) return NULL;
            memcpy(o, b, i);
            memcpy(o + i, dht, sizeof(dht));
            memcpy(o + i + sizeof(dht), b + i, n - i);
            *on = n + sizeof(dht);
            return o;
        }
        i += 2 + ((size_t)b[i + 2] << 8 | b[i + 3]);
    }
    return NULL;
}

static int clip8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static gfx_surface *from_yuyv(const unsigned char *b, int w, int h)
{
    gfx_surface *s = gfx_surface_new(w, h);
    int x, y;
    if (!s) return NULL;
    for (y = 0; y < h; y++) {
        uint32_t *o = s->px + (size_t)y * s->stride;
        for (x = 0; x + 1 < w; x += 2, b += 4) {
            int u = b[1] - 128, v = b[3] - 128, r = 409 * v + 128, g = -100 * u - 208 * v + 128, bl = 516 * u + 128;
            int y0 = 298 * (b[0] - 16), y1 = 298 * (b[2] - 16);
            o[x] = GFX_RGB(clip8((y0 + r) >> 8), clip8((y0 + g) >> 8), clip8((y0 + bl) >> 8));
            o[x + 1] = GFX_RGB(clip8((y1 + r) >> 8), clip8((y1 + g) >> 8), clip8((y1 + bl) >> 8));
        }
    }
    return s;
}

static gfx_surface *decode(const struct mode *m, const unsigned char *b, size_t n)
{
    unsigned char *f;
    gfx_surface *s;
    size_t fn = n;
    if (m->fmt == V4L2_PIX_FMT_YUYV) return n >= (size_t)m->w * m->h * 2 ? from_yuyv(b, m->w, m->h) : NULL;
    f = add_dht(b, n, &fn);
    s = gfx_load_image_stb(f ? f : b, (long)fn);
    free(f);
    return s;
}

/* ফেরত 0 বা errno */
static int save_photo(const struct mode *m, const unsigned char *b, size_t n, const char *path)
{
    int r = 0;
    if (m->fmt == V4L2_PIX_FMT_MJPEG) {
        size_t fn = n;
        unsigned char *f = add_dht(b, n, &fn);
        int o = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        const unsigned char *p = f ? f : b;
        size_t at = 0;
        if (o < 0) r = errno;
        while (!r && at < fn) {
            ssize_t k = write(o, p + at, fn - at);
            if (k <= 0) r = k < 0 ? errno : EIO; else at += (size_t)k;
        }
        if (o >= 0 && close(o) < 0 && !r) r = errno;
        free(f);
    } else {
        gfx_surface *s = decode(m, b, n);
        errno = 0;
        if (!s) r = EIO;
        else if (gfx_save_jpg(s, path, 92) != 0) r = errno ? errno : EIO;
        if (s) gfx_surface_free(s);
    }
    if (r) unlink(path);
    return r;
}

static int load_modes(void)
{
    struct v4l2_capability c;
    struct v4l2_fmtdesc f;
    struct v4l2_format g;
    int i;
    fd = open(DEV, O_RDWR);
    if (fd < 0) return errno;
    if (ioctl(fd, VIDIOC_QUERYCAP, &c) < 0) { i = errno; close(fd); fd = -1; return i; }
    snprintf(card, sizeof(card), "%s", (char *)c.card);
    nmodes = 0;
    for (memset(&f, 0, sizeof(f)); f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, ioctl(fd, VIDIOC_ENUM_FMT, &f) == 0; f.index++) {
        struct v4l2_frmsizeenum s;
        for (memset(&s, 0, sizeof(s)); s.pixel_format = f.pixelformat, ioctl(fd, VIDIOC_ENUM_FRAMESIZES, &s) == 0; s.index++) {
            if (nmodes >= MAXM) break;
            modes[nmodes].fmt = f.pixelformat;
            modes[nmodes].w = (int)s.discrete.width;
            modes[nmodes++].h = (int)s.discrete.height;
        }
    }
    memset(&g, 0, sizeof(g));
    g.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    cur = 0;
    if (ioctl(fd, VIDIOC_G_FMT, &g) == 0)
        for (i = 0; i < nmodes; i++)
            if (modes[i].fmt == g.fmt.pix.pixelformat && modes[i].w == (int)g.fmt.pix.width && modes[i].h == (int)g.fmt.pix.height) cur = i;
    return nmodes ? 0 : EINVAL;
}

static void stream_off(void)
{
    struct v4l2_requestbuffers q = { 0, V4L2_BUF_TYPE_VIDEO_CAPTURE, V4L2_MEMORY_USERPTR, 0, 0, { 0 } };
    int t = V4L2_BUF_TYPE_VIDEO_CAPTURE, i;
    ioctl(fd, VIDIOC_STREAMOFF, &t);
    ioctl(fd, VIDIOC_REQBUFS, &q);
    for (i = 0; i < NBUF; i++) { free(buf[i]); buf[i] = NULL; }
}

static int queue(int i)
{
    struct v4l2_buffer b;
    memset(&b, 0, sizeof(b));
    b.index = (uint32_t)i; b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_USERPTR;
    b.m.userptr = (unsigned long)buf[i]; b.length = bufsz;
    return ioctl(fd, VIDIOC_QBUF, &b);
}

static int stream_on(const struct mode *m)
{
    struct v4l2_format g;
    struct v4l2_requestbuffers q = { NBUF, V4L2_BUF_TYPE_VIDEO_CAPTURE, V4L2_MEMORY_USERPTR, 0, 0, { 0 } };
    int t = V4L2_BUF_TYPE_VIDEO_CAPTURE, i, e;
    memset(&g, 0, sizeof(g));
    g.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    g.fmt.pix.width = (uint32_t)m->w; g.fmt.pix.height = (uint32_t)m->h; g.fmt.pix.pixelformat = m->fmt;
    if (ioctl(fd, VIDIOC_S_FMT, &g) < 0 || ioctl(fd, VIDIOC_REQBUFS, &q) < 0) return errno;
    bufsz = g.fmt.pix.sizeimage;
    for (i = 0; i < NBUF; i++) {
        buf[i] = malloc(bufsz);
        if (!buf[i] || queue(i) < 0) { e = buf[i] ? errno : ENOMEM; stream_off(); return e; }
    }
    if (ioctl(fd, VIDIOC_STREAMON, &t) < 0) { e = errno; stream_off(); return e; }
    return 0;
}

/* একটা ছবি: ফেরত বাফারের নম্বর বা -errno */
static int next_picture(size_t *n)
{
    struct v4l2_buffer b;
    memset(&b, 0, sizeof(b));
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; b.memory = V4L2_MEMORY_USERPTR;
    if (ioctl(fd, VIDIOC_DQBUF, &b) < 0) return -errno;
    *n = b.flags & V4L2_BUF_FLAG_ERROR ? 0 : b.bytesused;
    return (int)b.index;
}

static void photo_path(char *p, size_t n)
{
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    int k;
    const char *dir = roz_home_dir(DIRP);
    snprintf(p, n, "%s/photo-%04d-%02d-%02d-%02d%02d%02d.jpg", dir, tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
             tm->tm_hour, tm->tm_min, tm->tm_sec);
    for (k = 2; access(p, F_OK) == 0 && k < 100; k++)
        snprintf(p, n, "%s/photo-%04d-%02d-%02d-%02d%02d%02d-%d.jpg", dir, tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
                 tm->tm_hour, tm->tm_min, tm->tm_sec, k);
}

static void *grab(void *arg)
{
    struct mode m = *(struct mode *)arg;
    int e = stream_on(&m);
    pthread_mutex_lock(&mu); th_err = e; pthread_mutex_unlock(&mu);
    while (!e && !th_stop) {
        size_t n = 0;
        int i = next_picture(&n);
        gfx_surface *s;
        if (i == -EINTR) continue;
        if (i < 0) { pthread_mutex_lock(&mu); th_err = -i; pthread_mutex_unlock(&mu); break; }
        if (n && want_photo) {
            char p[200];
            int r;
            photo_path(p, sizeof(p));
            r = save_photo(&m, buf[i], n, p);
            pthread_mutex_lock(&mu);
            photo_ok = !r;
            if (r) snprintf(photo_msg, sizeof(photo_msg), "The photo was not saved: %s", strerror(r));
            else snprintf(photo_msg, sizeof(photo_msg), "Saved: %s", p);
            pthread_mutex_unlock(&mu);
            want_photo = 0;
        }
        s = n ? decode(&m, buf[i], n) : NULL;
        if (queue(i) < 0 && !th_stop) { pthread_mutex_lock(&mu); th_err = errno; pthread_mutex_unlock(&mu); if (s) gfx_surface_free(s); break; }
        if (!s) { nbad++; continue; }
        pthread_mutex_lock(&mu);
        if (fresh) gfx_surface_free(fresh);
        fresh = s;
        npics++;
        pthread_mutex_unlock(&mu);
    }
    if (!e) stream_off();
    return NULL;
}

static void cam_stop(void)
{
    if (th_on) { th_stop = 1; pthread_join(th, NULL); th_on = 0; }
    want_photo = 0;
}

static void cam_start(void)
{
    static struct mode m;
    cam_stop();
    th_stop = 0; th_err = 0;
    m = modes[cur];
    th_on = pthread_create(&th, NULL, grab, &m) == 0;
    if (!th_on) th_err = EAGAIN;
}

static void cam_close(void)
{
    cam_stop();
    if (fd >= 0) close(fd);
    fd = -1;
}

static const char *why(int e)
{
    switch (e) {
    case ENOENT: case ENODEV: return "No camera found. Plug in a USB camera (help camera).";
    case EBUSY: return "Another program is using the camera.";
    case ENOSPC: return "Not enough USB bandwidth - choose a smaller size.";
    case ENOMEM: return "Not enough memory for this size.";
    case EIO: return "The camera sends no picture - try another size, or plug it in again.";
    }
    return "The camera could not be started.";
}

static const char *mode_name(const struct mode *m, char *t, size_t n)
{
    snprintf(t, n, "%d x %d  %s", m->w, m->h, m->fmt == V4L2_PIX_FMT_MJPEG ? "MJPEG" : "YUY2");
    return t;
}

static int cli(int argc, char **argv)
{
    const char *out = NULL;
    int i, list = 0, secs = 0, w = 0, h = 0, yuy = 0, e, n = 0, bad = 0;
    size_t len = 0, bytes = 0;
    struct timespec a, b;
    char t[60];
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-l")) list = 1;
        else if (!strcmp(argv[i], "-y")) yuy = 1;
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) secs = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc && sscanf(argv[i + 1], "%dx%d", &w, &h) == 2) i++;
        else {
            fprintf(stderr, "usage: camera                          the window\n"
                            "       camera -l                       list the camera's sizes\n"
                            "       camera -o FILE.jpg [-s WxH] [-y]   take one photo (-y: YUY2)\n"
                            "       camera -t SECONDS [-s WxH] [-y]    measure pictures per second\n");
            return 2;
        }
    }
    e = load_modes();
    if (e) { fprintf(stderr, "camera: %s\n", why(e)); return 1; }
    if (list) {
        printf("%s\n", card);
        for (i = 0; i < nmodes; i++) printf("  %s%s\n", mode_name(&modes[i], t, sizeof(t)), i == cur ? "  (now)" : "");
        return 0;
    }
    if (w || yuy) {
        for (i = 0; i < nmodes; i++)
            if ((!w || (modes[i].w == w && modes[i].h == h)) && (modes[i].fmt == V4L2_PIX_FMT_YUYV) == yuy) break;
        if (i == nmodes) { fprintf(stderr, "camera: no such size (camera -l lists them)\n"); return 1; }
        cur = i;
    }
    e = stream_on(&modes[cur]);
    if (e) { fprintf(stderr, "camera: %s (%s)\n", why(e), strerror(e)); return 1; }
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (;;) {
        i = next_picture(&len);
        if (i < 0) { fprintf(stderr, "camera: %s\n", why(-i)); stream_off(); return 1; }
        if (!len) bad++;
        n++; bytes += len;
        clock_gettime(CLOCK_MONOTONIC, &b);
        if (secs && b.tv_sec - a.tv_sec >= secs) break;
        if (!secs && n >= 5 && len) break;         /* প্রথম কয়েকটায় আলো ঠিক হয় */
        queue(i);
    }
    e = 0;
    if (secs) {
        double d = (double)(b.tv_sec - a.tv_sec) + (double)(b.tv_nsec - a.tv_nsec) / 1e9;
        printf("%s: %d pictures in %.1f s = %.1f per second, %.1f MB/s, %d bad\n", mode_name(&modes[cur], t, sizeof(t)), n, d,
               n / d, (double)bytes / d / 1e6, bad);
    }
    if (out) {
        e = save_photo(&modes[cur], buf[i], len, out);
        if (e) fprintf(stderr, "camera: %s: %s\n", out, strerror(e));
        else printf("%s: %s\n", out, mode_name(&modes[cur], t, sizeof(t)));
    }
    stream_off();
    return e != 0;
}

int main(int argc, char **argv)
{
    ui_ctx U, *u = &U;
    int mirror = 1, e, flash = 0;
    unsigned long last_n = 0;
    double fps = 0;
    struct timespec t0, now;
    if (argc > 1) return cli(argc, argv);
    if (gfx_init_window("Camera", 660, 570) < 0) { fprintf(stderr, "camera: needs the desktop (or use: camera -o FILE.jpg)\n"); return 1; }
    ui_init(u);
    e = load_modes();
    if (!e) cam_start();
    clock_gettime(CLOCK_MONOTONIC, &t0);
    while (ui_run(u)) {
        const struct ui_theme *T = ui_theme_get();
        gfx_surface *s = u->s;
        int W = u->w, H = u->h, k = u->key, vh = H - 74, by = H - 66, err, ok;
        char line[340], msg[300];
        double d;

        pthread_mutex_lock(&mu);
        if (fresh) { if (shown) gfx_surface_free(shown); shown = fresh; fresh = NULL; }
        err = th_err;
        snprintf(msg, sizeof(msg), "%s", photo_msg);
        ok = photo_ok;
        pthread_mutex_unlock(&mu);
        clock_gettime(CLOCK_MONOTONIC, &now);
        d = (double)(now.tv_sec - t0.tv_sec) + (double)(now.tv_nsec - t0.tv_nsec) / 1e9;
        if (d >= 1) {
            fps = (double)(npics - last_n) / d;
            last_n = npics;
            t0 = now;
            if (e == ENOENT || e == ENODEV || err == ENODEV || err == EBUSY) {   /* পরে লাগালে বা ছাড়া পেলে নিজে শুরু */
                cam_close();
                e = load_modes();
                if (!e) cam_start();
                err = 0;
            }
        }
        gfx_clear(s, T->window_bg);
        gfx_fill_rect(s, 0, 0, W, vh, GFX_RGB(16, 16, 18));
        if (e || err) {
            const char *m = why(e ? e : err);
            if (shown) { gfx_surface_free(shown); shown = NULL; }
            gfx_text(s, NULL, (W - gfx_text_width(NULL, m)) / 2, vh / 2 - 8, m, GFX_RGB(230, 230, 230));
        } else if (shown) {
            int dw = W, dh = (int)((long)W * shown->h / shown->w), x, y;
            if (dh > vh) { dh = vh; dw = (int)((long)vh * shown->w / shown->h); }
            gfx_blit_scaled(s, (W - dw) / 2, (vh - dh) / 2, dw, dh, shown);
            if (mirror)
                for (y = (vh - dh) / 2; y < (vh - dh) / 2 + dh; y++) {
                    uint32_t *r = s->px + (size_t)y * s->stride + (W - dw) / 2;
                    for (x = 0; x < dw / 2; x++) { uint32_t c = r[x]; r[x] = r[dw - 1 - x]; r[dw - 1 - x] = c; }
                }
            if (flash > 0) { gfx_rect(s, 0, 0, W, vh, T->accent); gfx_rect(s, 1, 1, W - 2, vh - 2, T->accent); flash--; }
        } else gfx_text(s, NULL, W / 2 - 60, vh / 2 - 8, "Starting the camera...", GFX_RGB(200, 200, 200));

        if ((ui_do_button(u, 12, by, 120, 32, "Take photo") || k == ' ' || k == '\n' || k == '\r') && !e && !err && shown) {
            want_photo = 1;
            flash = 6;
        }
        if (nmodes && fd >= 0) mode_name(&modes[cur], line, sizeof(line)); else snprintf(line, sizeof(line), "Size");
        if (ui_do_button(u, 140, by, 180, 32, line) && nmodes && fd >= 0) {
            static struct ui_menuitem it[MAXM];
            static char lab[MAXM][40];
            int i, c;
            memset(it, 0, sizeof(it));
            for (i = 0; i < nmodes; i++) { it[i].label = mode_name(&modes[i], lab[i], sizeof(lab[i])); it[i].id = i + 1; }
            c = ui_popup_menu(it, nmodes, 140, by - 2);
            if (c > 0 && c - 1 != cur) { cur = c - 1; if (shown) { gfx_surface_free(shown); shown = NULL; } cam_start(); }
        }
        ui_do_check(u, 334, by + 8, "Mirror", &mirror);
        if (ui_do_button(u, W - 122, by, 110, 32, "Open folder")) {
            pid_t p;
            const char *dir = roz_home_dir(DIRP);
            p = fork();
            if (p == 0) { execl("/bin/files", "files", dir, (char *)NULL); _exit(127); }
        }
        if (msg[0]) snprintf(line, sizeof(line), "%s", msg);
        else if (!e && !err && fps < 1) snprintf(line, sizeof(line), "%s", card);
        else if (!e && !err) snprintf(line, sizeof(line), "%s, %.0f pictures per second", card, fps);
        else line[0] = 0;
        gfx_text(s, NULL, 14, H - 26, line, msg[0] && !ok ? GFX_RGB(200, 60, 50) : T->text_dim);
        if (k == 27 || k == 'q' || k == 'Q') ui_quit(u);
        while (waitpid(-1, NULL, WNOHANG) > 0) { }
        u->tick_ms = e || err ? 500 : 25;
    }
    cam_close();
    gfx_quit();
    return 0;
}
