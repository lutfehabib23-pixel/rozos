/* rozOS — librozthumb: থাম্বনেইলের RAM + ডিস্ক ক্যাশ আর EXIF (ধাপ ২৮চ-১) — rozthumb.h দেখো
 * ধাপ ২৮চ-২: পেছনের worker-থ্রেড (rozthumb_request — শেষে চাওয়া আগে, তাই দেখা ছবি আগে),
 * EXIF না থাকলে JPEG-এর DC থেকে ১/৮ মাপ (rozjpegdc.c — পুরো ছবি খোলার চেয়ে বহুগুণ দ্রুত),
 * EXIF orientation (ফোনের খাড়া ছবি ঠিক দিকে)। ক্যাশ ফাইল এখন "RZT2" (ঘোরানো)। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include "rozgfx.h"
#include "rozthumb.h"
#include "rozjpegdc.h"
#include <pthread.h>
#include <sched.h>
#include <signal.h>                             /* ধাপ ৪১ত: ভিডিওর ফ্রেম — ffmpeg */
#include <sys/wait.h>
#include <strings.h>

#define RAM_CAP     (96L * 1024 * 1024)     /* RAM-এ থাম্বনেইল (~২৫০০টা) */
#define DISK_CAP    (256LL * 1024 * 1024)   /* ইউজারের চাওয়া: ২৫৬ MB */
#define NBUCKET     4096
#define EXIF_READ   (128 * 1024)
#define DC_MAX      (64L * 1024 * 1024)      /* এর বড় JPEG-এ DC পথ নয় */
#define NJOB        4096
#define ST_PENDING  3                         /* ভেতরের: worker-এর তালিকায় */

struct ent {
    struct ent *next;
    char *path;
    long size, mtime;
    gfx_surface *s;
    unsigned char state;
    long used_ms;
    gfx_surface *fs;                            /* ২৮চ-৩: অন্য মাপে মসৃণ করে ছোট করা (Files) */
    int fw, fh;
};

static struct ent *bucket[NBUCKET];
static long ram_bytes;
static int n_ram, n_disk, n_exif, n_full;
static long long disk_bytes = -1;               /* -1 = এখনো গোনা হয়নি */
static int n_dc;                                /* ২৮চ-২: DC পথে তৈরি */

/* ধাপ ২৮চ-২: থ্রেড — mu: hash table, গণনা, কাজের তালিকা; dmu: ডিস্ক-ক্যাশের হিসাব */
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER, dmu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
struct job { char *path; long size, mtime; };
static struct job jobs[NJOB];
static int njob, inflight, worker_up;
static volatile long busy_ms;                   /* ২৮চ-৩: শেষ কবে ইউজার কিছু করল */
static volatile unsigned generation;            /* ২৮চ-৩: নতুন থাম্বনেইল এলে বাড়ে */

/* ---------- চাবি ---------- */
static uint64_t key_of(const char *path, long size, long mtime)
{
    uint64_t h = 1469598103934665603ULL;
    const unsigned char *p = (const unsigned char *)path;
    int i;
    while (*p) { h ^= *p++; h *= 1099511628211ULL; }
    for (i = 0; i < 8; i++) { h ^= (uint64_t)(((unsigned long)size >> (i * 8)) & 0xFF); h *= 1099511628211ULL; }
    for (i = 0; i < 8; i++) { h ^= (uint64_t)(((unsigned long)mtime >> (i * 8)) & 0xFF); h *= 1099511628211ULL; }
    return h;
}

static struct ent *find(const char *path, long size, long mtime, int create)
{
    uint64_t k = key_of(path, size, mtime);
    struct ent *e;
    for (e = bucket[k % NBUCKET]; e; e = e->next)
        if (e->size == size && e->mtime == mtime && !strcmp(e->path, path)) return e;
    if (!create) return NULL;
    e = (struct ent *)calloc(1, sizeof(*e));
    if (!e) return NULL;
    e->path = strdup(path);
    if (!e->path) { free(e); return NULL; }
    e->size = size;
    e->mtime = mtime;
    e->next = bucket[k % NBUCKET];
    bucket[k % NBUCKET] = e;
    return e;
}

/* RAM বেশি হলে — ৩ সেকেন্ড দেখা হয়নি এমন পুরোনোগুলো ছাড়া (এই ফ্রেমের কোনোটা নয়) */
static void ram_trim(void)
{
    long now = gfx_ticks_ms();
    while (ram_bytes > RAM_CAP) {
        struct ent *old = NULL, *e;
        int b;
        for (b = 0; b < NBUCKET; b++)
            for (e = bucket[b]; e; e = e->next)
                if (e->s && now - e->used_ms > 3000 && (!old || e->used_ms < old->used_ms)) old = e;
        if (!old) return;
        ram_bytes -= (long)old->s->w * old->s->h * 4;
        gfx_surface_free(old->s);
        old->s = NULL;
        if (old->fs) { gfx_surface_free(old->fs); old->fs = NULL; }
        old->state = ROZTHUMB_NONE;
        n_ram--;
    }
}

/* ---------- ছোট করা: অনুপাত ঠিক রেখে, ক্ষেত্রফলের গড় (ঝকঝকে) ---------- */
static gfx_surface *fit(const gfx_surface *img, int bw, int bh)
{
    int tw = bw, th = bh, x, y;
    gfx_surface *t;
    if (img->w * th > img->h * tw) th = img->h * tw / img->w; else tw = img->w * th / img->h;
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    if (img->w <= tw && img->h <= th) { tw = img->w; th = img->h; }
    t = gfx_surface_new(tw, th);
    if (!t) return NULL;
    for (y = 0; y < th; y++) {
        int y0 = y * img->h / th, y1 = (y + 1) * img->h / th;
        if (y1 <= y0) y1 = y0 + 1;
        for (x = 0; x < tw; x++) {
            int x0 = x * img->w / tw, x1 = (x + 1) * img->w / tw, sx, sy, n = 0;
            unsigned long r = 0, g = 0, b = 0;
            if (x1 <= x0) x1 = x0 + 1;
            for (sy = y0; sy < y1; sy += (y1 - y0 > 4 ? (y1 - y0) / 4 : 1))
                for (sx = x0; sx < x1; sx += (x1 - x0 > 4 ? (x1 - x0) / 4 : 1)) {
                    uint32_t c = img->px[(size_t)sy * img->stride + sx];
                    r += GFX_R(c); g += GFX_G(c); b += GFX_B(c);
                    n++;
                }
            t->px[(size_t)y * t->stride + x] = GFX_RGB(r / n, g / n, b / n);
        }
    }
    return t;
}

/* ---------- ধাপ ২৮চ-২: EXIF orientation অনুযায়ী ঘোরানো/উল্টানো (নতুন surface, পুরোনোটা ছাড়া) ---------- */
gfx_surface *rozthumb_orient(gfx_surface *s, int o)
{
    gfx_surface *t;
    int x, y, w, h, swap;
    if (!s || o < 2 || o > 8) return s;
    swap = o >= 5;
    w = swap ? s->h : s->w;
    h = swap ? s->w : s->h;
    t = gfx_surface_new(w, h);
    if (!t) return s;
    for (y = 0; y < s->h; y++)
        for (x = 0; x < s->w; x++) {
            int nx, ny;
            switch (o) {
            case 2: nx = s->w - 1 - x; ny = y; break;                 /* আয়না */
            case 3: nx = s->w - 1 - x; ny = s->h - 1 - y; break;      /* ১৮০° */
            case 4: nx = x; ny = s->h - 1 - y; break;
            case 5: nx = y; ny = x; break;
            case 6: nx = s->h - 1 - y; ny = x; break;                 /* ৯০° ডানে */
            case 7: nx = s->h - 1 - y; ny = s->w - 1 - x; break;
            default: nx = y; ny = s->w - 1 - x; break;                /* 8: ৯০° বাঁয়ে */
            }
            t->px[(size_t)ny * t->stride + nx] = s->px[(size_t)y * s->stride + x];
        }
    gfx_surface_free(s);
    return t;
}

/* ফাইলের EXIF orientation (না থাকলে 1) — Images-এর বড় ছবির জন্যও */
int rozthumb_file_orientation(const char *path)
{
    unsigned char *b;
    int fd, o = 1;
    ssize_t r;
    const unsigned char *th;
    long tl;
    if ((fd = open(path, O_RDONLY)) < 0) return 1;
    b = (unsigned char *)malloc(EXIF_READ);
    if (b) {
        r = read(fd, b, EXIF_READ);
        if (r > 4) rozjpeg_exif(b, (long)r, &o, &th, &tl);
        free(b);
    }
    close(fd);
    return o;
}

/* ---------- ডিস্ক-ক্যাশ ---------- */
/* ফাইল: "RZT2" (২৮চ-১-এ "RZT1") | u16 w | u16 h | u16 পথের মাপ | i64 size | i64 mtime | পথ | w*h*3 RGB */
static void cache_dir(char *out, size_t n)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s/.cache/thumbnails", home && home[0] ? home : "/home");
}

static void cache_file(char *out, size_t n, const char *path, long size, long mtime)
{
    char d[300];
    cache_dir(d, sizeof(d));
    snprintf(out, n, "%s/%016llx.rzt", d, (unsigned long long)key_of(path, size, mtime));
}

/* লুকানো (নামের কোনো অংশ '.' দিয়ে শুরু) — ডিস্কে রাখা নয় */
static int private_path(const char *path)
{
    const char *p = path;
    while ((p = strchr(p, '/')) != NULL) {
        p++;
        if (*p == '.') return 1;
    }
    return 0;
}

static gfx_surface *disk_load(const char *path, long size, long mtime)
{
    char f[400];
    unsigned char h[18];
    int fd, w, hh, pl;
    gfx_surface *s = NULL;
    unsigned char *rgb = NULL;
    char *pp = NULL;
    long long sz, mt;
    cache_file(f, sizeof(f), path, size, mtime);
    fd = open(f, O_RDONLY);
    if (fd < 0) return NULL;
    if (read(fd, h, 18) != 18 || memcmp(h, "RZT2", 4)) goto out;   /* ২৮চ-২: RZT1 = না-ঘোরানো, নতুন করে */
    w = h[4] | h[5] << 8;
    hh = h[6] | h[7] << 8;
    pl = h[8] | h[9] << 8;
    memcpy(&sz, h + 10, 8);
    if (w < 1 || hh < 1 || w > 512 || hh > 512 || pl > 4096) goto out;
    if (read(fd, &mt, 8) != 8 || sz != size || mt != mtime) goto out;
    pp = (char *)malloc((size_t)pl + 1);
    rgb = (unsigned char *)malloc((size_t)w * hh * 3);
    if (!pp || !rgb) goto out;
    if (read(fd, pp, (size_t)pl) != pl) goto out;
    pp[pl] = 0;
    if (strcmp(pp, path)) goto out;                   /* hash মিলেছে কিন্তু অন্য ছবি */
    if (read(fd, rgb, (size_t)w * hh * 3) != (ssize_t)((size_t)w * hh * 3)) goto out;
    s = gfx_surface_new(w, hh);
    if (s) {
        int x, y;
        const unsigned char *q = rgb;
        for (y = 0; y < hh; y++)
            for (x = 0; x < w; x++, q += 3) s->px[(size_t)y * s->stride + x] = GFX_RGB(q[0], q[1], q[2]);
    }
out:
    free(pp);
    free(rgb);
    close(fd);
    return s;
}

static int by_mtime(const void *a, const void *b)
{
    long x = *(const long *)a, y = *(const long *)b;
    return x < y ? -1 : x > y;
}

/* ২৫৬ MB পেরোলে পুরোনোগুলো (তৈরির সময় ধরে) মুছে ২০০ MB-তে নামানো */
static void disk_trim(void)
{
    char d[300], p[600];
    DIR *dd;
    struct dirent *de;
    struct stat st;
    long *ages = NULL;
    int n = 0, cap = 0;
    long long total = 0;
    cache_dir(d, sizeof(d));
    if ((dd = opendir(d)) == NULL) { disk_bytes = 0; return; }
    while ((de = readdir(dd)) != NULL) {
        if (!strstr(de->d_name, ".rzt")) continue;
        snprintf(p, sizeof(p), "%s/%s", d, de->d_name);
        if (stat(p, &st) < 0) continue;
        total += st.st_size;
        if (n >= cap) {
            long *na;
            cap = cap ? cap * 2 : 256;
            na = (long *)realloc(ages, (size_t)cap * sizeof(long));
            if (!na) break;
            ages = na;
        }
        ages[n++] = (long)st.st_mtime;
    }
    closedir(dd);
    disk_bytes = total;
    if (total > DISK_CAP && n) {
        long limit;
        long long want = total - DISK_CAP * 200 / 256, freed = 0;
        qsort(ages, (size_t)n, sizeof(long), by_mtime);
        limit = ages[n / 3];                         /* প্রথমে পুরোনো এক-তৃতীয়াংশ পর্যন্ত */
        if ((dd = opendir(d)) != NULL) {
            while ((de = readdir(dd)) != NULL && freed < want) {
                if (!strstr(de->d_name, ".rzt")) continue;
                snprintf(p, sizeof(p), "%s/%s", d, de->d_name);
                if (stat(p, &st) == 0 && (long)st.st_mtime <= limit && unlink(p) == 0) freed += st.st_size;
            }
            closedir(dd);
        }
        disk_bytes = total - freed;
    }
    free(ages);
}

static void disk_save(const char *path, long size, long mtime, const gfx_surface *s)
{
    char f[400], tmp[420], d[300];
    unsigned char *buf;
    size_t pl = strlen(path), n = 26 + pl + (size_t)s->w * s->h * 3, o;
    long long sz = size, mt = mtime;
    int fd, x, y;
    if (private_path(path) || pl > 4096) return;
    pthread_mutex_lock(&dmu);
    if (disk_bytes < 0) disk_trim();
    pthread_mutex_unlock(&dmu);
    cache_dir(d, sizeof(d));
    {
        char parent[300];
        snprintf(parent, sizeof(parent), "%s", d);
        *strrchr(parent, '/') = 0;                   /* $HOME/.cache */
        mkdir(parent, 0700);
        mkdir(d, 0700);
    }
    buf = (unsigned char *)malloc(n);
    if (!buf) return;
    memcpy(buf, "RZT2", 4);
    buf[4] = (unsigned char)s->w; buf[5] = (unsigned char)(s->w >> 8);
    buf[6] = (unsigned char)s->h; buf[7] = (unsigned char)(s->h >> 8);
    buf[8] = (unsigned char)pl; buf[9] = (unsigned char)(pl >> 8);
    memcpy(buf + 10, &sz, 8);
    memcpy(buf + 18, &mt, 8);
    memcpy(buf + 26, path, pl);
    o = 26 + pl;
    for (y = 0; y < s->h; y++)
        for (x = 0; x < s->w; x++) {
            uint32_t c = s->px[(size_t)y * s->stride + x];
            buf[o++] = (unsigned char)GFX_R(c);
            buf[o++] = (unsigned char)GFX_G(c);
            buf[o++] = (unsigned char)GFX_B(c);
        }
    cache_file(f, sizeof(f), path, size, mtime);
    snprintf(tmp, sizeof(tmp), "%s.%d", f, (int)getpid());
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        int ok = write(fd, buf, n) == (ssize_t)n;
        if (close(fd) != 0) ok = 0;
        if (ok && rename(tmp, f) == 0) {
            pthread_mutex_lock(&dmu);
            disk_bytes += (long long)n;
            if (disk_bytes > DISK_CAP) disk_trim();
            pthread_mutex_unlock(&dmu);
        } else unlink(tmp);
    }
    free(buf);
}

/* ---------- তৈরি (lock ছাড়া — worker বা ডাকা থ্রেডে) ---------- */
/* src: 1 ডিস্ক-ক্যাশ, 2 EXIF, 3 JPEG-DC, 4 পুরো ছবি */
/* ---------- ধাপ ৪১ত: ভিডিওর থাম্বনেইল ----------
 * ffmpeg প্যাকেজ থাকলে (/usr/bin/ffmpeg) একটা ফ্রেম ছোট BMP-তে বের করে নেওয়া — ৩ সেকেন্ডের মাথায়, ছোট ভিডিওতে শুরু থেকে।
 * ffmpeg না থাকলে বা ১৫ সেকেন্ডে শেষ না হলে NULL (আগের মতো আইকন)। ফল ডিস্ক-ক্যাশে থাকে, তাই প্রতিবার চলে না। */
static int is_video_path(const char *p)
{
    static const char *const ext[] = { ".mp4", ".m4v", ".mkv", ".webm", ".avi", ".mov", ".flv", ".mpg", ".mpeg",
                                       ".ts", ".m2ts", ".wmv", ".3gp", ".ogv", NULL };
    size_t a = strlen(p), b;
    int i;
    for (i = 0; ext[i]; i++) {
        b = strlen(ext[i]);
        if (a > b && !strcasecmp(p + a - b, ext[i])) return 1;
    }
    return 0;
}

static gfx_surface *video_frame_at(const char *path, const char *ss, const char *tmp)
{
    gfx_surface *img = NULL;
    struct stat st;
    pid_t pid;
    long t0;
    unlink(tmp);
    pid = fork();
    if (pid == 0) {
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); if (nul > 2) close(nul); }
        execl("/usr/bin/ffmpeg", "ffmpeg", "-nostdin", "-loglevel", "error", "-ss", ss, "-i", path,
              "-frames:v", "1", "-vf", "scale=320:-2", "-y", tmp, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) return NULL;
    for (t0 = gfx_ticks_ms();;) {
        int stt;
        pid_t r = waitpid(pid, &stt, WNOHANG);
        if (r == pid || r < 0) break;
        if (gfx_ticks_ms() - t0 > 15000) {           /* আটকে গেছে — থামানো */
            kill(pid, SIGKILL);
            waitpid(pid, &stt, 0);
            unlink(tmp);
            return NULL;
        }
        usleep(30000);
    }
    if (stat(tmp, &st) == 0 && st.st_size > 0) img = gfx_load_image(tmp);
    unlink(tmp);
    return img;
}

static gfx_surface *video_thumb(const char *path)
{
    static volatile int seq;
    char tmp[64];
    gfx_surface *img, *t = NULL;
    if (access("/usr/bin/ffmpeg", F_OK) != 0) return NULL;
    snprintf(tmp, sizeof(tmp), "/tmp/.rozthumb-%d-%d.bmp", (int)getpid(), __sync_fetch_and_add(&seq, 1));
    img = video_frame_at(path, "3", tmp);
    if (!img) img = video_frame_at(path, "0", tmp);    /* ৩ সেকেন্ডের ছোট ভিডিও */
    if (img) {
        t = fit(img, ROZTHUMB_W, ROZTHUMB_H);
        gfx_surface_free(img);
    }
    return t;
}

static gfx_surface *build_thumb(const char *path, long size, long mtime, int *src)
{
    gfx_surface *t = NULL, *img;
    int fd, orient = 1, jpeg = 0;
    *src = 0;
    if (!private_path(path) && (t = disk_load(path, size, mtime)) != NULL) { *src = 1; return t; }
    if (is_video_path(path)) {                                /* ধাপ ৪১ত */
        if ((t = video_thumb(path)) != NULL) { *src = 4; disk_save(path, size, mtime, t); }
        return t;
    }
    fd = open(path, O_RDONLY);
    if (fd >= 0) {
        long want = size > 0 && size <= DC_MAX ? size : EXIF_READ;
        unsigned char *b = (unsigned char *)malloc((size_t)(want > EXIF_READ ? want : EXIF_READ));
        if (b) {
            long got = 0;
            ssize_t r;
            const unsigned char *th = NULL;
            long tl = 0;
            /* প্রথম ১২৮ KB — EXIF; JPEG হলে বাকিটাও (DC পথের জন্য) */
            while (got < EXIF_READ && (r = read(fd, b + got, (size_t)(EXIF_READ - got))) > 0) got += r;
            /* ২৮চ-৩: বাকিটা ২৫৬ KB করে (নিচে) — একবারে বড় পড়া কার্নেলের ফাইল-lock ধরে রাখে */
            jpeg = got > 4 && b[0] == 0xFF && b[1] == 0xD8;
            if (jpeg) {
                rozjpeg_exif(b, got, &orient, &th, &tl);
                if (th && (img = gfx_load_image_stb(th, tl)) != NULL) {
                    if (img->w >= 64) { t = fit(img, ROZTHUMB_W, ROZTHUMB_H); *src = 2; }
                    gfx_surface_free(img);
                }
                if (!t && want > EXIF_READ) {
                    while (got < want && (r = read(fd, b + got, (size_t)(want - got > 262144 ? 262144 : want - got))) > 0) {
                        got += r;
                        if (gfx_ticks_ms() - busy_ms < 200) usleep(20000);   /* ইউজার কাজ করছে — জায়গা দেওয়া */
                    }
                    {
                        int w, h;
                        unsigned char *rgb;
                        if (rozjpeg_dc(b, got, &w, &h, &rgb)) {
                            gfx_surface *dc = gfx_surface_new(w, h);
                            if (dc) {
                                int i;
                                for (i = 0; i < w * h; i++)
                                    dc->px[(size_t)(i / w) * dc->stride + i % w] = GFX_RGB(rgb[i * 3], rgb[i * 3 + 1], rgb[i * 3 + 2]);
                                t = fit(dc, ROZTHUMB_W, ROZTHUMB_H);
                                gfx_surface_free(dc);
                                if (t) *src = 3;
                            }
                            free(rgb);
                        }
                    }
                }
            }
            free(b);
        }
        close(fd);
    }
    if (!t && (img = gfx_load_image(path)) != NULL) {         /* progressive JPEG, PNG, BMP ... */
        t = fit(img, ROZTHUMB_W, ROZTHUMB_H);
        gfx_surface_free(img);
        if (t) *src = 4;
    }
    if (t && orient > 1) t = rozthumb_orient(t, orient);
    if (t) disk_save(path, size, mtime, t);
    return t;
}

/* mu হাতে রেখে: তৈরি হওয়াটা বসানো */
static int store(const char *path, long size, long mtime, gfx_surface *t, int src)
{
    struct ent *e = find(path, size, mtime, 1);
    if (!e) { if (t) gfx_surface_free(t); return ROZTHUMB_BAD; }
    if (e->state == ROZTHUMB_OK) { if (t) gfx_surface_free(t); return ROZTHUMB_OK; }
    if (!t) { e->state = ROZTHUMB_BAD; generation++; return ROZTHUMB_BAD; }
    e->s = t;
    e->state = ROZTHUMB_OK;
    e->used_ms = gfx_ticks_ms();
    ram_bytes += (long)t->w * t->h * 4;
    n_ram++;
    if (src == 1) n_disk++;
    else if (src == 2) n_exif++;
    else if (src == 3) n_dc++;
    else n_full++;
    generation++;
    ram_trim();
    return ROZTHUMB_OK;
}

static void *worker(void *arg)
{
    (void)arg;
    for (;;) {
        struct job j;
        gfx_surface *t;
        int src;
        /* ২৮চ-৩: ইউজার এইমাত্র কিছু করেছে (স্ক্রল, ক্লিক, কী) — ২০০ ms থেমে থাকা: CPU একটাই */
        while (gfx_ticks_ms() - busy_ms < 200) usleep(30000);
        pthread_mutex_lock(&mu);
        while (!njob) pthread_cond_wait(&cv, &mu);
        j = jobs[--njob];                        /* শেষে চাওয়া আগে — পর্দায় যা এখন */
        inflight++;
        pthread_mutex_unlock(&mu);
        t = build_thumb(j.path, j.size, j.mtime, &src);
        pthread_mutex_lock(&mu);
        store(j.path, j.size, j.mtime, t, src);
        inflight--;
        pthread_mutex_unlock(&mu);
        free(j.path);
        sched_yield();                           /* ২৮চ-৩: প্রতিটার পরে UI-কে সুযোগ */
    }
    return NULL;
}

/* ---------- API ---------- */
const gfx_surface *rozthumb_peek(const char *path, long size, long mtime, int *state)
{
    struct ent *e;
    const gfx_surface *r = NULL;
    int st = ROZTHUMB_NONE;
    pthread_mutex_lock(&mu);
    e = find(path, size, mtime, 0);
    if (e) {
        e->used_ms = gfx_ticks_ms();
        st = e->state;
        if (st == ROZTHUMB_OK) r = e->s;
    }
    pthread_mutex_unlock(&mu);
    if (state) *state = st;
    return r;
}

void rozthumb_request(const char *path, long size, long mtime)
{
    struct ent *e;
    pthread_mutex_lock(&mu);
    e = find(path, size, mtime, 1);
    if (e && e->state == ST_PENDING) {           /* আগেই চাওয়া — তালিকার ওপরে তোলা (এখন দেখা যাচ্ছে) */
        int k;
        for (k = njob - 1; k >= 0; k--)
            if (jobs[k].size == size && jobs[k].mtime == mtime && !strcmp(jobs[k].path, path)) {
                struct job jj = jobs[k];
                memmove(jobs + k, jobs + k + 1, (size_t)(njob - k - 1) * sizeof(jobs[0]));
                jobs[njob - 1] = jj;
                break;
            }
    } else if (e && e->state == ROZTHUMB_NONE) {
        char *p = strdup(path);
        if (p) {
            if (njob == NJOB) {                  /* ভরা — সবচেয়ে পুরোনো চাওয়া বাদ (আবার চাওয়া যাবে) */
                struct ent *o = find(jobs[0].path, jobs[0].size, jobs[0].mtime, 0);
                if (o && o->state == ST_PENDING) o->state = ROZTHUMB_NONE;
                free(jobs[0].path);
                memmove(jobs, jobs + 1, (NJOB - 1) * sizeof(jobs[0]));
                njob--;
            }
            jobs[njob].path = p;
            jobs[njob].size = size;
            jobs[njob].mtime = mtime;
            njob++;
            e->state = ST_PENDING;
            if (!worker_up) {
                pthread_t th;
                if (pthread_create(&th, NULL, worker, NULL) == 0) { pthread_detach(th); worker_up = 1; }
            }
            pthread_cond_signal(&cv);
        }
    }
    pthread_mutex_unlock(&mu);
    if (!worker_up) {                            /* থ্রেড না হলে এখানেই (আগের মতো) */
        pthread_mutex_lock(&mu);
        if (njob) { free(jobs[njob - 1].path); njob--; }
        if (e && e->state == ST_PENDING) e->state = ROZTHUMB_NONE;
        pthread_mutex_unlock(&mu);
        rozthumb_make(path, size, mtime);
    }
}

int rozthumb_pending(void)
{
    int n;
    pthread_mutex_lock(&mu);
    n = njob + inflight;
    pthread_mutex_unlock(&mu);
    return n;
}

int rozthumb_make(const char *path, long size, long mtime)
{
    struct ent *e;
    gfx_surface *t;
    int src, st;
    pthread_mutex_lock(&mu);
    e = find(path, size, mtime, 1);
    if (!e) { pthread_mutex_unlock(&mu); return ROZTHUMB_BAD; }
    if (e->state == ROZTHUMB_OK || e->state == ROZTHUMB_BAD) { st = e->state; pthread_mutex_unlock(&mu); return st; }
    e->state = ST_PENDING;                       /* worker যেন একই সাথে না বানায় */
    pthread_mutex_unlock(&mu);
    t = build_thumb(path, size, mtime, &src);
    pthread_mutex_lock(&mu);
    e->state = ROZTHUMB_NONE;
    st = store(path, size, mtime, t, src);
    pthread_mutex_unlock(&mu);
    return st;
}

/* ধাপ ২৮চ-৩: ইউজার কাজ করছে — থ্রেড একটু থামবে */
void rozthumb_busy(void)
{
    busy_ms = gfx_ticks_ms();
}

unsigned rozthumb_generation(void)
{
    return generation;
}

/* ধাপ ২৮চ-৩: maxw×maxh-এ ঢোকানো মসৃণ (ক্ষেত্রফলের গড়) কপি — একবার বানিয়ে মনে রাখা */
const gfx_surface *rozthumb_peek_fit(const char *path, long size, long mtime, int maxw, int maxh, int *state)
{
    struct ent *e;
    const gfx_surface *r = NULL;
    int st = ROZTHUMB_NONE;
    pthread_mutex_lock(&mu);
    e = find(path, size, mtime, 0);
    if (e) {
        e->used_ms = gfx_ticks_ms();
        st = e->state;
        if (st == ROZTHUMB_OK) {
            if (e->s->w <= maxw && e->s->h <= maxh) r = e->s;
            else {
                if (!e->fs || e->fw != maxw || e->fh != maxh) {
                    if (e->fs) gfx_surface_free(e->fs);
                    e->fs = fit(e->s, maxw, maxh);
                    e->fw = maxw;
                    e->fh = maxh;
                }
                r = e->fs ? e->fs : e->s;
            }
        }
    }
    pthread_mutex_unlock(&mu);
    if (state) *state = st;
    return r;
}

void rozthumb_forget_dir(const char *dir)
{
    char d[300], p[600], pre[600];
    DIR *dd;
    struct dirent *de;
    size_t L;
    int b;
    snprintf(pre, sizeof(pre), "%s/", dir);
    L = strlen(pre);
    pthread_mutex_lock(&mu);
    for (b = 0; b < NBUCKET; b++) {
        struct ent *e;
        for (e = bucket[b]; e; e = e->next)
            if (!strncmp(e->path, pre, L) && e->s) {
                ram_bytes -= (long)e->s->w * e->s->h * 4;
                gfx_surface_free(e->s);
                e->s = NULL;
                e->state = ROZTHUMB_NONE;
                n_ram--;
                if (e->fs) { gfx_surface_free(e->fs); e->fs = NULL; }
            }
    }
    pthread_mutex_unlock(&mu);
    cache_dir(d, sizeof(d));
    if ((dd = opendir(d)) == NULL) return;
    while ((de = readdir(dd)) != NULL) {
        unsigned char h[26];
        int fd, pl;
        char *pp;
        if (!strstr(de->d_name, ".rzt")) continue;
        snprintf(p, sizeof(p), "%s/%s", d, de->d_name);
        if ((fd = open(p, O_RDONLY)) < 0) continue;
        if (read(fd, h, 26) == 26 && (!memcmp(h, "RZT1", 4) || !memcmp(h, "RZT2", 4))) {
            pl = h[8] | h[9] << 8;
            pp = (char *)malloc((size_t)pl + 1);
            if (pp && read(fd, pp, (size_t)pl) == pl) {
                pp[pl] = 0;
                if (!strncmp(pp, pre, L)) { close(fd); fd = -1; unlink(p); }
            }
            free(pp);
        }
        if (fd >= 0) close(fd);
    }
    closedir(dd);
    pthread_mutex_lock(&dmu);
    disk_bytes = -1;
    pthread_mutex_unlock(&dmu);
}

void rozthumb_stats(int *in_ram, int *from_disk, int *from_exif, int *from_full)
{
    pthread_mutex_lock(&mu);
    if (in_ram) *in_ram = n_ram;
    if (from_disk) *from_disk = n_disk;
    if (from_exif) *from_exif = n_exif;
    if (from_full) *from_full = n_full + n_dc;   /* ২৮চ-২: DC-ও "খুলে বানানো" */
    pthread_mutex_unlock(&mu);
}
