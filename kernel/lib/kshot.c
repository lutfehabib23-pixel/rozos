/* rozOS — কার্নেলের screenshot (ধাপ ২৭ক)
 *
 * কেন কার্নেলে: kmon আর টেক্সট কনসোলে (ডেস্কটপ নেই) rozwm নেই — Print Screen চাপলে বা
 * kmon-এ `screenshot` দিলে কার্নেল নিজেই ফ্রেমবাফার পড়ে PNG লেখে। ডেস্কটপ চলার সময়
 * (fb_graphics_mode) Print Screen rozwm সামলায়, কার্নেল কিছু করে না।
 *
 * PNG: RGB 8-বিট, ধাপ ২৭ক-৩ থেকে আসল deflate (fixed Huffman + LZ77) — আগে "stored" ব্লক
 * ছিল (চাপ ছাড়া, ১৯২০×১০৮০ ≈ ৬ MB)। ফাইল: /home/Pictures/Screenshots/screenshot-YYYY-MM-DD-HHMMSS.png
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
#include <rozos/journal.h>                              /* ধাপ ৪১থ: fs_sync */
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
/* ধাপ ২৭ক-৩: আসল deflate (fixed Huffman + LZ77, ৩২ KiB window, hash chain) — আগে "stored"
 * ব্লক ছিল (চাপ ছাড়া, ১৯২০×১০৮০ ≈ ৬ MB)। পর্দায় একই রঙ/অক্ষর বারবার আসে, তাই ছবি
 * কয়েকশো KB বা তারও কম হয়। প্রতি সারিতে PNG "Sub" filter (বাঁয়ের পিক্সেল থেকে পার্থক্য)। */

struct zw {
    uint8_t *out;
    size_t len, cap;
    uint32_t bits;
    int nbits;
};

static void zw_bits(struct zw *z, uint32_t v, int n)
{
    z->bits |= v << z->nbits;
    z->nbits += n;
    while (z->nbits >= 8) {
        if (z->len < z->cap) z->out[z->len++] = (uint8_t)z->bits;
        z->bits >>= 8;
        z->nbits -= 8;
    }
}

/* Huffman কোড MSB আগে যায়, তাই উল্টে */
static void zw_huff(struct zw *z, uint32_t code, int n)
{
    uint32_t r = 0;
    int i;
    for (i = 0; i < n; i++) r |= ((code >> i) & 1u) << (n - 1 - i);
    zw_bits(z, r, n);
}

static void zw_lit(struct zw *z, int v)
{
    if (v < 144) zw_huff(z, 0x30u + (uint32_t)v, 8);
    else if (v < 256) zw_huff(z, 0x190u + (uint32_t)(v - 144), 9);
    else if (v < 280) zw_huff(z, (uint32_t)(v - 256), 7);
    else zw_huff(z, 0xC0u + (uint32_t)(v - 280), 8);
}

static const uint16_t len_base[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59,
                                       67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const uint8_t len_extra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t dist_base[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
                                        1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t dist_extra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11,
                                        12, 12, 13, 13 };

static void zw_match(struct zw *z, int len, int dist)
{
    int i = 28, j = 29;
    while (len_base[i] > len) i--;
    zw_lit(z, 257 + i);
    if (len_extra[i]) zw_bits(z, (uint32_t)(len - len_base[i]), len_extra[i]);
    while (dist_base[j] > dist) j--;
    zw_huff(z, (uint32_t)j, 5);
    if (dist_extra[j]) zw_bits(z, (uint32_t)(dist - dist_base[j]), dist_extra[j]);
}

#define ZW_WIN   32768
#define ZW_HASH  65536
#define ZW_CHAIN 24

/* in[0..n) → zlib stream (header + একটা fixed-Huffman ব্লক + Adler-32); ফেরত মাপ, 0 = ব্যর্থ */
static size_t zlib_compress(const uint8_t *in, size_t n, uint8_t *out, size_t cap)
{
    struct zw z;
    int32_t *head = (int32_t *)kmalloc(ZW_HASH * sizeof(int32_t));
    int32_t *prev = (int32_t *)kmalloc(ZW_WIN * sizeof(int32_t));
    size_t i = 0, k;
    uint32_t a1 = 1, a2 = 0;
    if (!head || !prev) { kfree(head); kfree(prev); return 0; }
    for (k = 0; k < ZW_HASH; k++) head[k] = -1;
    memset(&z, 0, sizeof(z));
    z.out = out;
    z.cap = cap;
    out[0] = 0x78; out[1] = 0x01;
    z.len = 2;
    zw_bits(&z, 1, 1);                                   /* BFINAL */
    zw_bits(&z, 1, 2);                                   /* fixed Huffman */
    while (i < n) {
        int best = 0, bdist = 0;
        if (i + 3 <= n) {
            uint32_t h = ((uint32_t)in[i] << 10 ^ (uint32_t)in[i + 1] << 5 ^ in[i + 2]) & (ZW_HASH - 1);
            int32_t c = head[h];
            int chain = ZW_CHAIN;
            size_t maxl = n - i < 258 ? n - i : 258;
            while (c >= 0 && chain-- > 0 && i - (size_t)c <= ZW_WIN - 1) {
                const uint8_t *p = in + c, *q = in + i;
                size_t l = 0;
                if (p[best] == q[best]) {
                    while (l < maxl && p[l] == q[l]) l++;
                    if ((int)l > best) { best = (int)l; bdist = (int)(i - (size_t)c); if (l == maxl) break; }
                }
                c = prev[c & (ZW_WIN - 1)];
            }
            prev[i & (ZW_WIN - 1)] = head[h];
            head[h] = (int32_t)i;
        }
        if (best >= 3) {
            size_t e = i + (size_t)best;
            zw_match(&z, best, bdist);
            for (i++; i < e; i++) {                      /* মাঝের অবস্থানগুলোও hash-এ */
                if (i + 3 <= n) {
                    uint32_t h = ((uint32_t)in[i] << 10 ^ (uint32_t)in[i + 1] << 5 ^ in[i + 2]) & (ZW_HASH - 1);
                    prev[i & (ZW_WIN - 1)] = head[h];
                    head[h] = (int32_t)i;
                }
            }
        } else {
            zw_lit(&z, in[i]);
            i++;
        }
        if (z.len + 16 >= z.cap) break;                  /* হবে না (cap বড়), তবু */
    }
    zw_lit(&z, 256);                                     /* ব্লক শেষ */
    if (z.nbits) zw_bits(&z, 0, 8 - z.nbits);
    for (k = 0; k < n; k++) {                            /* Adler-32 */
        a1 = (a1 + in[k]) % 65521u;
        a2 = (a2 + a1) % 65521u;
    }
    kfree(head);
    kfree(prev);
    if (z.len + 4 > z.cap || i < n) return 0;
    out[z.len++] = (uint8_t)(a2 >> 8); out[z.len++] = (uint8_t)a2;
    out[z.len++] = (uint8_t)(a1 >> 8); out[z.len++] = (uint8_t)a1;
    return z.len;
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

/* chunk: len(4) type(4) data crc(4) — o-তে লিখে নতুন অবস্থান */
static size_t put_chunk(uint8_t *o, const char *type, const uint8_t *data, size_t n)
{
    put_be32(o, (uint32_t)n);
    memcpy(o + 4, type, 4);
    if (n && data != o + 8) memcpy(o + 8, data, n);
    put_be32(o + 8 + n, crc_update(0xFFFFFFFFu, o + 4, 4 + n) ^ 0xFFFFFFFFu);
    return 12 + n;
}

static uint8_t *make_png(size_t *out_len)
{
    const struct fb_info_k *fi = fb_info();
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    size_t raw_n, cap, zn, o = 0;
    uint32_t x, y, rowb;
    uint8_t *raw, *png, ih[13];
    if (!fi || fi->bpp != 32 || !fi->width || !fi->height) return NULL;
    crc_init();
    rowb = 1 + 3 * fi->width;
    raw_n = (size_t)fi->height * rowb;
    raw = (uint8_t *)kmalloc(raw_n);
    if (!raw) return NULL;
    for (y = 0; y < fi->height; y++) {
        const uint32_t *src = (const uint32_t *)(uintptr_t)(fi->virt + (uint64_t)y * fi->pitch);
        uint8_t *r = raw + (size_t)y * rowb;
        uint8_t pr = 0, pg = 0, pb = 0;
        *r++ = 1;                                        /* filter: Sub */
        for (x = 0; x < fi->width; x++) {
            uint32_t p = src[x];
            uint8_t cr = (uint8_t)(p >> fi->red_shift), cg = (uint8_t)(p >> fi->green_shift), cb = (uint8_t)(p >> fi->blue_shift);
            *r++ = (uint8_t)(cr - pr); *r++ = (uint8_t)(cg - pg); *r++ = (uint8_t)(cb - pb);
            pr = cr; pg = cg; pb = cb;
        }
    }
    cap = 8 + 25 + 12 + 12 + raw_n + raw_n / 4 + 1024;  /* fixed Huffman-এ সবচেয়ে খারাপ ৯/৮ */
    png = (uint8_t *)kmalloc(cap);
    if (!png) { kfree(raw); return NULL; }
    memcpy(png, sig, 8);
    o = 8;
    put_be32(ih, fi->width);
    put_be32(ih + 4, fi->height);
    ih[8] = 8; ih[9] = 2; ih[10] = 0; ih[11] = 0; ih[12] = 0;   /* ৮-বিট RGB */
    o += put_chunk(png + o, "IHDR", ih, 13);
    zn = zlib_compress(raw, raw_n, png + o + 8, cap - o - 8 - 12 - 12);
    kfree(raw);
    if (!zn) { kfree(png); return NULL; }
    o += put_chunk(png + o, "IDAT", png + o + 8, zn);
    o += put_chunk(png + o, "IEND", NULL, 0);
    *out_len = o;
    return png;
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
    fs_sync(NULL);                                      /* পেনড্রাইভ টেনে খুললেও থাকে */
    return r;
}

/* ---------- টেক্সট কনসোলে Print Screen ---------- */

static volatile int shot_wanted;
static volatile int shot_busy;                 /* ধাপ ২৭ক-৩: সেভ চলছে */
static volatile uint64_t shot_last_ms;         /* শেষ চাপ (চেপে রাখলে কী-পুনরাবৃত্তি বাদ) */
static int shot_thread_started;

static int kshot_thread(void *arg)
{
    (void)arg;
    for (;;) {
        if (shot_wanted) {
            char a[160], b[200];
            int r;
            shot_wanted = 0;
            shot_busy = 1;
            r = kshot_save(a, sizeof(a), b, sizeof(b));
            shot_busy = 0;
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
    uint64_t now = timer_uptime_ms();
    /* ধাপ ২৭ক-৩: চেপে রাখলে কিবোর্ড কী-টা বারবার পাঠায় — ২ সেকেন্ডে একটাই, সেভ চলাকালীন নয় */
    if (shot_busy || shot_wanted || (shot_last_ms && now - shot_last_ms < 2000)) {
        shot_last_ms = now;
        return;
    }
    shot_last_ms = now;
    if (shot_thread_started && fb_info() && !fb_graphics_mode()) shot_wanted = 1;
}
