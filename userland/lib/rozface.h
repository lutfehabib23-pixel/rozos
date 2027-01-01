/* rozOS — rozface.h: অ্যাকাউন্টের ছবি (ধাপ ৪২aa; help rozaccounts)
 *
 * RA_FACES/NAME = বাঁধা মাপের কাঁচা RGB (rozauth.h)। পড়তে কোনো ছবির ফরম্যাট খুলতে হয় না, তাই root-এর পাতাও (লগইন, লক) নিরাপদে
 * দেখাতে পারে; মাপ বা শুরুটা না মিললে ছবি নেই ধরা হয়। ছবির ফাইল খোলে শুধু roz_face_set_file, ইউজারের নিজের প্রোগ্রামে। */
#ifndef ROZFACE_H
#define ROZFACE_H

#include <rozauth.h>
#include <rozgfx.h>
#include <rozglyph.h>

static inline gfx_surface *roz_face_load(const char *name)      /* RA_FACE_N x RA_FACE_N, বা NULL */
{
    const int h = (int)sizeof(RA_FACE_MAGIC) - 1, all = h + RA_FACE_RGB;
    char p[80];
    unsigned char *b = (unsigned char *)malloc((size_t)all + 1);
    gfx_surface *s = NULL;
    int fd, n = 0, r, i;
    if (!b) return NULL;
    snprintf(p, sizeof(p), RA_FACES "/%.20s", name);
    fd = open(p, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        while (n <= all && (r = (int)read(fd, b + n, (size_t)(all + 1 - n))) > 0) n += r;
        close(fd);
    }
    if (n == all && !memcmp(b, RA_FACE_MAGIC, (size_t)h) && (s = gfx_surface_new(RA_FACE_N, RA_FACE_N)))
        for (i = 0; i < RA_FACE_N * RA_FACE_N; i++)
            s->px[i / RA_FACE_N * s->stride + i % RA_FACE_N] = GFX_RGB(b[h + i * 3], b[h + i * 3 + 1], b[h + i * 3 + 2]);
    free(b);
    return s;
}

/* গোল করে আঁকা (কিনারা মসৃণ, ছোট করলে এলাকার গড়); pic NULL = রঙিন গোলে নামের প্রথম অক্ষর, f-এ */
static inline void roz_face_draw(gfx_surface *s, int cx, int cy, int r, const char *name, const gfx_surface *pic, gfx_font *f)
{
    static const uint32_t col[] = { GFX_RGB(0, 120, 212), GFX_RGB(16, 124, 100), GFX_RGB(136, 82, 190), GFX_RGB(196, 88, 40), GFX_RGB(180, 50, 90), GFX_RGB(70, 98, 140) };
    gfx_surface *t = NULL;
    unsigned h = 0;
    char l[2];
    const char *p;
    int x, y;
    if (pic) {                                   /* সরু ধার: গাঢ় ছবি গাঢ় পেছনে মিশে যায় না */
        ug_fill_circle(s, (float)cx, (float)cy, (float)r, GFX_RGB(132, 140, 154));
        r -= r > 30 ? 2 : 1;
        t = gfx_surface_new(2 * r, 2 * r);
    }
    if (t) {
        gfx_blit_scaled_smooth(t, 0, 0, 2 * r, 2 * r, pic);
        for (y = 0; y < 2 * r; y++) for (x = 0; x < 2 * r; x++) {
            int k, in = 0;
            for (k = 0; k < 16; k++) {           /* ৪x৪ বিন্দুর কয়টা গোলের ভেতরে */
                int dx = 8 * (x - r) + 2 * (k & 3) + 1, dy = 8 * (y - r) + 2 * (k >> 2) + 1;
                in += dx * dx + dy * dy <= 64 * r * r;
            }
            if (in) gfx_blend_pixel(s, cx - r + x, cy - r + y, (t->px[y * t->stride + x] & 0xFFFFFF) | (uint32_t)(in * 255 / 16) << 24);
        }
        gfx_surface_free(t);
        return;
    }
    l[0] = name[0]; l[1] = 0;
    for (p = name; *p; p++) h = h * 31 + (unsigned char)*p;
    if (l[0] >= 'a' && l[0] <= 'z') l[0] = (char)(l[0] - 32);
    ug_fill_circle(s, (float)cx, (float)cy, (float)r, col[h % (sizeof(col) / sizeof(col[0]))]);
    gfx_text(s, f, cx - gfx_text_width(f, l) / 2, cy - (f == NULL ? 8 : r / 2 + r / 8), l, GFX_WHITE);
}

/* ছবির ফাইলের মাঝের চৌকো অংশ name-এর ছবি (file NULL = ছবি মোছা)। ফেরত 0, 1 = ফাইলটা ছবি নয়, < 0 = ra_strerror।
 * অন্যের ফাইল root হয়ে এতে দেওয়া যাবে না: ছবি এই প্রোগ্রামের ক্ষমতায় খোলে */
static inline int roz_face_set_file(const char *name, const char *file)
{
    const char *a[RA_NSTR] = { 0 };
    unsigned char *rgb = NULL;
    char *txt = NULL;
    gfx_surface *img, *sq = NULL, *t = NULL;
    int side, i, r = -ENOMEM;
    a[RA_USER] = name;
    if (!file) return ra_call(NULL, RA_FACE, 0, a, NULL, 0);
    img = gfx_load_image(file);
    if (!img) return 1;
    side = img->w < img->h ? img->w : img->h;
    if (side > 0 && (sq = gfx_surface_new(side, side)) && (t = gfx_surface_new(RA_FACE_N, RA_FACE_N)) &&
        (rgb = (unsigned char *)malloc(RA_FACE_RGB)) && (txt = (char *)malloc(RA_FACE_TXT + 1))) {
        gfx_clear(sq, GFX_WHITE);                /* স্বচ্ছ জায়গা সাদা */
        gfx_blit_alpha(sq, 0, 0, img, (img->w - side) / 2, (img->h - side) / 2, side, side);
        gfx_blit_scaled_smooth(t, 0, 0, RA_FACE_N, RA_FACE_N, sq);
        for (i = 0; i < RA_FACE_N * RA_FACE_N; i++) {
            uint32_t c = t->px[i / RA_FACE_N * t->stride + i % RA_FACE_N];
            rgb[i * 3] = (unsigned char)(c >> 16); rgb[i * 3 + 1] = (unsigned char)(c >> 8); rgb[i * 3 + 2] = (unsigned char)c;
        }
        ra_face_pack(rgb, txt);
        a[RA_FULL] = txt;
        r = ra_call(NULL, RA_FACE, 0, a, NULL, 0);
    }
    free(rgb); free(txt);
    if (t) gfx_surface_free(t);
    if (sq) gfx_surface_free(sq);
    gfx_surface_free(img);
    return r;
}

#endif
