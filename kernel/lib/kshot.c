/* rozOS — কার্নেলের screenshot (ধাপ ২৭ক)
 *
 * কেন কার্নেলে: kmon আর টেক্সট কনসোলে (ডেস্কটপ নেই) rozwm নেই — Print Screen চাপলে বা
 * kmon-এ `screenshot` দিলে কার্নেল নিজেই ফ্রেমবাফার পড়ে PNG লেখে। ডেস্কটপ চলার সময়
 * (fb_graphics_mode) Print Screen rozwm সামলায়, কার্নেল কিছু করে না।
 *
 * PNG: RGB 8-বিট, deflate-এর "stored" ব্লক (চাপ দেওয়া নয় — কার্নেলে ছোট আর দ্রুত কোড;
 * ১৯২০×১০৮০ ≈ ৬ MB)। ফাইল: /home/Pictures/Screenshots/screenshot-YYYY-MM-DD-HHMMSS.png
 * (/etc/rozos.conf-এর utc_offset অনুযায়ী সময়, ডেস্কটপের ঘড়ির মতো), আর দ্বিতীয় USB
 * পেনড্রাইভ (FAT/exFAT, বুটের ডিস্ক নয়) লাগানো থাকলে তার rozOS-screenshots/-এও কপি। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/console.h>
#include <rozos/vfs.h>
#include <rozos/heap.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/clock.h>
#include <rozos/block.h>
#include <rozos/sched.h>
#include <rozos/timer.h>
#include <rozos/kshot.h>

/* ---------- CRC32 আর Adler-32 ---------- */

static uint32_t crc_table[256];

static void crc_init(void)
{
    uint32_t i, k, c;
    if (crc_table[1]) return;
    for (i = 0; i < 256; i++) {
        c = i;
        for (k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[i] = c;
    }
}

static uint32_t crc_update(uint32_t crc, const uint8_t *p, size_t n)
{
    while (n--) crc = crc_table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
    return crc;
}

/* ---------- মেমোরিতে PNG বানানো ---------- */

struct pngw {
    uint8_t *buf;
    size_t len, cap;
    uint32_t crc;                  /* চলতি chunk-এর */
    uint32_t a1, a2;               /* Adler-32 */
    size_t raw_left, block_left;   /* stored deflate */
};

static void out_raw(struct pngw *w, const void *p, size_t n)
{
    if (w->len + n > w->cap) return;               /* মাপ আগেই হিসাব করা — হবে না */
    memcpy(w->buf + w->len, p, n);
    w->len += n;
}

static void out_be32(struct pngw *w, uint32_t v)
{
    uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };
    out_raw(w, b, 4);
}

/* chunk-এর ভেতরের বাইট (CRC-তে যোগ হয়) */
static void out_c(struct pngw *w, const void *p, size_t n)
{
    w->crc = crc_update(w->crc, (const uint8_t *)p, n);
    out_raw(w, p, n);
}

static void chunk_begin(struct pngw *w, uint32_t len, const char *type)
{
    out_be32(w, len);
    w->crc = 0xFFFFFFFFu;
    out_c(w, type, 4);
}

static void chunk_end(struct pngw *w)
{
    out_be32(w, w->crc ^ 0xFFFFFFFFu);
}

/* ছবির কাঁচা বাইট → stored deflate ব্লক (প্রতিটা ≤ ৬৫৫৩৫) */
static void z_put(struct pngw *w, const uint8_t *p, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        w->a1 = (w->a1 + p[i]) % 65521u;
        w->a2 = (w->a2 + w->a1) % 65521u;
    }
    while (n) {
        size_t k;
        if (!w->block_left) {
            uint8_t h[5];
            size_t sz = w->raw_left < 65535 ? w->raw_left : 65535;
            h[0] = (uint8_t)(sz == w->raw_left ? 1 : 0);     /* শেষ ব্লক */
            h[1] = (uint8_t)sz; h[2] = (uint8_t)(sz >> 8);
            h[3] = (uint8_t)~sz; h[4] = (uint8_t)(~sz >> 8);
            out_c(w, h, 5);
            w->block_left = sz;
        }
        k = n < w->block_left ? n : w->block_left;
        out_c(w, p, k);
        p += k;
        n -= k;
        w->block_left -= k;
        w->raw_left -= k;
    }
}

static uint8_t *make_png(size_t *out_len)
{
    const struct fb_info_k *fi = fb_info();
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    struct pngw w;
    size_t raw, blocks, idat;
    uint32_t x, y;
    uint8_t *row;
    if (!fi || fi->bpp != 32 || !fi->width || !fi->height) return NULL;
    crc_init();
    raw = (size_t)fi->height * (1 + 3 * (size_t)fi->width);
    blocks = (raw + 65534) / 65535;
    idat = 2 + raw + 5 * blocks + 4;
    memset(&w, 0, sizeof(w));
    w.cap = 8 + 25 + 12 + idat + 12;
    w.buf = (uint8_t *)kmalloc(w.cap);
    row = (uint8_t *)kmalloc(1 + 3 * (size_t)fi->width);
    if (!w.buf || !row) { kfree(w.buf); kfree(row); return NULL; }
    out_raw(&w, sig, 8);
    {
        uint8_t ih[13];
        ih[0] = (uint8_t)(fi->width >> 24); ih[1] = (uint8_t)(fi->width >> 16); ih[2] = (uint8_t)(fi->width >> 8); ih[3] = (uint8_t)fi->width;
        ih[4] = (uint8_t)(fi->height >> 24); ih[5] = (uint8_t)(fi->height >> 16); ih[6] = (uint8_t)(fi->height >> 8); ih[7] = (uint8_t)fi->height;
        ih[8] = 8; ih[9] = 2; ih[10] = 0; ih[11] = 0; ih[12] = 0;   /* ৮-বিট RGB */
        chunk_begin(&w, 13, "IHDR");
        out_c(&w, ih, 13);
        chunk_end(&w);
    }
    chunk_begin(&w, (uint32_t)idat, "IDAT");
    {
        uint8_t zh[2] = { 0x78, 0x01 };
        out_c(&w, zh, 2);
    }
    w.a1 = 1;
    w.a2 = 0;
    w.raw_left = raw;
    for (y = 0; y < fi->height; y++) {
        const uint32_t *src = (const uint32_t *)(uintptr_t)(fi->virt + (uint64_t)y * fi->pitch);
        uint8_t *o = row;
        *o++ = 0;                                        /* filter: none */
        for (x = 0; x < fi->width; x++) {
            uint32_t p = src[x];
            *o++ = (uint8_t)(p >> fi->red_shift);
            *o++ = (uint8_t)(p >> fi->green_shift);
            *o++ = (uint8_t)(p >> fi->blue_shift);
        }
        z_put(&w, row, (size_t)(o - row));
    }
    out_be32(&w, (w.a2 << 16) | w.a1);                   /* Adler-32 (CRC-তে যোগ) */
    w.crc = crc_update(w.crc, w.buf + w.len - 4, 4);
    chunk_end(&w);
    chunk_begin(&w, 0, "IEND");
    chunk_end(&w);
    kfree(row);
    *out_len = w.len;
    return w.buf;
}

/* ---------- ফাইল ---------- */

static int write_file(const char *path, const uint8_t *d, size_t n)
{
    int fd = vfs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
    int64_t r = 0;
    size_t done = 0;
    if (fd < 0) return fd;
    while (done < n) {
        size_t k = n - done < 262144 ? n - done : 262144;
        r = vfs_write(fd, d + done, k);
        if (r <= 0) break;
        done += (size_t)r;
    }
    vfs_close(fd);
    return done == n ? 0 : (r < 0 ? (int)r : -5);
}

static const char *find_str(const char *h, const char *n)
{
    size_t l = strlen(n);
    for (; *h; h++) if (!strncmp(h, n, l)) return h;
    return NULL;
}

/* /etc/rozos.conf-এর utc_offset=+06:00 → মিনিট */
static int utc_offset_min(void)
{
    char b[1024];
    int fd = vfs_open("/etc/rozos.conf", O_RDONLY), sign = 1, h = 0, m = 0;
    int64_t n;
    const char *p;
    if (fd < 0) return 0;
    n = vfs_read(fd, b, sizeof(b) - 1);
    vfs_close(fd);
    if (n <= 0) return 0;
    b[n] = 0;
    p = find_str(b, "utc_offset=");
    if (!p) return 0;
    p += 11;
    if (*p == '-') { sign = -1; p++; } else if (*p == '+') p++;
    while (*p >= '0' && *p <= '9') h = h * 10 + (*p++ - '0');
    if (*p == ':') {
        p++;
        while (*p >= '0' && *p <= '9') m = m * 10 + (*p++ - '0');
    }
    return sign * (h * 60 + m);
}

/* নামের শেষের সংখ্যা বাদ = ডিস্ক (sda9 → sda, nvmea1 → nvmea) */
static void disk_of(const char *src, char *out, size_t n)
{
    size_t l = strlen(src);
    while (l > 0 && src[l - 1] >= '0' && src[l - 1] <= '9') l--;
    if (l >= n) l = n - 1;
    memcpy(out, src, l);
    out[l] = 0;
}

/* দ্বিতীয় পেনড্রাইভ: /mnt/usb* -এ FAT/exFAT, বুটের ("/") ডিস্কের নয়; না থাকলে NULL */
const char *kshot_usb_dir(void)
{
    static char mp[VFS_PATH_MAX];
    char root_disk[24] = "", d[24];
    size_t i;
    for (i = 0; i < vfs_mount_count(); i++) {
        const struct mount *m = vfs_mount_at(i);
        if (m && m->active && !strcmp(m->path, "/")) disk_of(m->source, root_disk, sizeof(root_disk));
    }
    for (i = 0; i < vfs_mount_count(); i++) {
        const struct mount *m = vfs_mount_at(i);
        if (!m || !m->active || strncmp(m->path, "/mnt/usb", 8) || !m->fs) continue;
        if (strcmp(m->fs->name, "fat") && strcmp(m->fs->name, "exfat")) continue;
        disk_of(m->source, d, sizeof(d));
        if (root_disk[0] && !strcmp(d, root_disk)) continue;        /* বুটের পেনড্রাইভের EFI ভাগ */
        strncpy(mp, m->path, sizeof(mp) - 1);
        mp[sizeof(mp) - 1] = 0;
        return mp;
    }
    return NULL;
}

int kshot_save(char *saved, size_t saved_size, char *usb, size_t usb_size)
{
    struct clock_tm tm;
    char name[64], path[160];
    const char *ud;
    uint8_t *png;
    size_t len = 0;
    int64_t t = clock_unix_time();
    int r;
    if (saved_size) saved[0] = 0;
    if (usb_size) usb[0] = 0;
    png = make_png(&len);
    if (!png) return -19;                                  /* ENODEV: ফ্রেমবাফার নেই */
    if (t) t += (int64_t)utc_offset_min() * 60;
    clock_to_tm(t, &tm);
    ksnprintf(name, sizeof(name), "screenshot-%04d-%02d-%02d-%02d%02d%02d.png",
              tm.year, tm.month, tm.day, tm.hour, tm.minute, tm.second);
    vfs_mkdir_p(KSHOT_DIR);
    ksnprintf(path, sizeof(path), "%s/%s", KSHOT_DIR, name);
    r = write_file(path, png, len);
    if (r == 0 && saved_size) ksnprintf(saved, saved_size, "%s", path);
    ud = kshot_usb_dir();
    if (ud) {
        char dir[96], up[200];
        ksnprintf(dir, sizeof(dir), "%s/rozOS-screenshots", ud);
        vfs_mkdir_p(dir);
        ksnprintf(up, sizeof(up), "%s/%s", dir, name);
        if (write_file(up, png, len) == 0 && usb_size) ksnprintf(usb, usb_size, "%s", up);
    }
    kfree(png);
    block_sync(NULL);                                      /* পেনড্রাইভ টেনে খুললেও থাকে */
    return r;
}

/* ---------- টেক্সট কনসোলে Print Screen ---------- */

static volatile int shot_wanted;
static int shot_thread_started;

static int kshot_thread(void *arg)
{
    (void)arg;
    for (;;) {
        if (shot_wanted) {
            char a[160], b[200];
            int r;
            shot_wanted = 0;
            r = kshot_save(a, sizeof(a), b, sizeof(b));
            if (r == 0) kprintf("[screenshot] saved %s%s%s\n", a, b[0] ? " and " : "", b);
            else kprintf("[screenshot] could not save (error %d)\n", r);
        }
        timer_sleep_ms(100);
    }
    return 0;
}

void kshot_start(void)
{
    if (shot_thread_started) return;
    shot_thread_started = 1;
    sched_create_kthread("kshot", kshot_thread, NULL);
}

/* কিবোর্ডের ইন্টারাপ্ট থেকে — শুধু টেক্সট কনসোলে (ডেস্কটপে rozwm নিজে করে) */
void kshot_key(void)
{
    if (shot_thread_started && fb_info() && !fb_graphics_mode()) shot_wanted = 1;
}
