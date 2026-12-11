/* rozOS — NetSurf-এ বাংলা লেখা (ধাপ ৩৩ঝ)
 *
 * NetSurf-এর framebuffer লেখা একটা একটা অক্ষর বসায় (FreeType-এর glyph, shaping নেই) — বাংলায়
 * যুক্তাক্ষর ভাঙে, কার/ফলা ভুল জায়গায়, আর Noto Sans-এ বাংলা নেই বলে ফাঁকা ঘর। যে লেখায় বাংলা
 * অক্ষর (U+0980–U+09FF) আছে শুধু সেটা librozgfx দিয়ে: FreeType + kb_text_shape (rozOS-এর বাকি
 * জানালার একই যুক্তাক্ষর) আর Noto Sans Bengali fallback। বাকি সব লেখা আগের পথেই (অপরিবর্তিত, দ্রুত)।
 * মাপা (width/position/split) আর আঁকা একই ফন্টে, তাই লেআউট আর ছবি মেলে। */
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "utils/errors.h"
#include <libnsfb.h>
#include <libnsfb_plot.h>
#include <rozgfx.h>

#include "netsurf/inttypes.h"
#include "netsurf/browser.h"
#include "netsurf/plot_style.h"
#include "utils/errors.h"
#include "framebuffer/rozbn_font.h"

#define BOLD_WEIGHT 700
#define NCACHE 24
#define FONTDIR "/usr/share/fonts/"

/* NetSurf-এর ফন্ট (build-netsurf.sh-এর NETSURF_FB_FONT_*-এর একই ফাইল) */
static const char *face_file(const plot_font_style_t *fs)
{
    int bold = fs->weight >= BOLD_WEIGHT, ital = (fs->flags & (FONTF_ITALIC | FONTF_OBLIQUE)) != 0;
    switch (fs->family) {
    case PLOT_FONT_FAMILY_SERIF:     return bold ? "SourceSerif4.ttf" : "NotoSerif.ttf";
    case PLOT_FONT_FAMILY_MONOSPACE: return bold ? "JetBrainsMono-Bold.ttf" : "DejaVuSansMono.ttf";
    case PLOT_FONT_FAMILY_CURSIVE:
    case PLOT_FONT_FAMILY_FANTASY:   return "NotoSans.ttf";
    default:
        if (ital) return bold ? "Inter-Bold.ttf" : "Inter-Italic.ttf";
        return bold ? "Inter-Bold.ttf" : "NotoSans.ttf";
    }
}

static struct { const char *file; int px; gfx_font *f; unsigned long used; } cache[NCACHE];
static unsigned long tick;

static gfx_font *font_for(const plot_font_style_t *fs)
{
    const char *file = face_file(fs);
    int px = (int)((long)fs->size * browser_get_dpi() / (72L * PLOT_STYLE_SCALE));
    int i, old = 0;
    char path[160];
    if (px < 4) px = 4;
    if (px > 200) px = 200;
    for (i = 0; i < NCACHE; i++)
        if (cache[i].f && cache[i].px == px && cache[i].file == file) { cache[i].used = ++tick; return cache[i].f; }
    for (i = 1; i < NCACHE; i++) if (!cache[i].f || cache[i].used < cache[old].used) old = i;
    for (i = 0; i < NCACHE; i++) if (!cache[i].f) { old = i; break; }
    if (cache[old].f) gfx_font_free(cache[old].f);
    strcpy(path, FONTDIR);
    strcat(path, file);
    cache[old].f = gfx_font_load_ttf(path, px, 0);
    if (!cache[old].f) cache[old].f = gfx_font_load_ttf(FONTDIR "NotoSans.ttf", px, 0);
    cache[old].file = file;
    cache[old].px = px;
    cache[old].used = ++tick;
    return cache[old].f;
}

/* বাংলা অক্ষর আছে কিনা (UTF-8-এ U+0980–U+09FF = E0 A6 80 – E0 A7 BF) */
bool rozbn_complex(const char *s, size_t len)
{
    size_t i;
    for (i = 0; i + 2 < len; i++)
        if ((unsigned char)s[i] == 0xE0 && ((unsigned char)s[i + 1] == 0xA6 || (unsigned char)s[i + 1] == 0xA7))
            return true;
    return false;
}

/* len বাইটের NUL-যুক্ত কপি (ছোট হলে স্ট্যাকের বাফারে) */
static char *dup_n(const char *s, size_t len, char *sbuf, size_t ss)
{
    char *d = len + 1 <= ss ? sbuf : malloc(len + 1);
    if (!d) return NULL;
    memcpy(d, s, len);
    d[len] = 0;
    return d;
}

static int width_of(gfx_font *f, const char *s, size_t len)
{
    char sbuf[512], *nb = dup_n(s, len, sbuf, sizeof sbuf);
    int w;
    if (!nb) return 0;
    w = gfx_text_width(f, nb);
    if (nb != sbuf) free(nb);
    return w;
}

/* অক্ষরের শুরু, আর পরেরটা কার/ফলা/হসন্ত/চিহ্ন নয় (যুক্তাক্ষরের মাঝখানে কাটা নয়) */
static bool cluster_edge(const char *s, size_t len, size_t i)
{
    unsigned cp;
    if (i == 0 || i >= len) return true;
    if (((unsigned char)s[i] & 0xC0) == 0x80) return false;
    if ((unsigned char)s[i] == 0xE2 && i + 2 < len && (unsigned char)s[i + 1] == 0x80 &&
        ((unsigned char)s[i + 2] == 0x8C || (unsigned char)s[i + 2] == 0x8D)) return false;   /* ZWNJ/ZWJ */
    if ((unsigned char)s[i] != 0xE0 || i + 2 >= len) return true;
    cp = (((unsigned)s[i] & 0x0F) << 12) | (((unsigned)s[i + 1] & 0x3F) << 6) | ((unsigned)s[i + 2] & 0x3F);
    if ((cp >= 0x0981 && cp <= 0x0983) || cp == 0x09BC || (cp >= 0x09BE && cp <= 0x09CD) || cp == 0x09D7 ||
        cp == 0x09E2 || cp == 0x09E3) return false;               /* চিহ্ন, কার, হসন্ত */
    /* আগের অক্ষর হসন্ত (্ = E0 A7 8D) হলে এটা যুক্তাক্ষরের অংশ */
    if (i >= 3 && (unsigned char)s[i - 3] == 0xE0 && (unsigned char)s[i - 2] == 0xA7 && (unsigned char)s[i - 1] == 0x8D)
        return false;
    return true;
}

nserror rozbn_width(const plot_font_style_t *fs, const char *s, size_t len, int *width)
{
    gfx_font *f = font_for(fs);
    *width = f ? width_of(f, s, len) : 0;
    return NSERROR_OK;
}

nserror rozbn_position(const plot_font_style_t *fs, const char *s, size_t len, int x, size_t *off, int *actual_x)
{
    gfx_font *f = font_for(fs);
    size_t i, best = 0;
    int bx = 0;
    if (!f) { *off = 0; *actual_x = 0; return NSERROR_OK; }
    for (i = 1; i <= len; i++) {
        int w;
        if (!cluster_edge(s, len, i)) continue;
        w = width_of(f, s, i);
        if (w > x) {
            if (w - x < x - bx) { best = i; bx = w; }
            break;
        }
        best = i; bx = w;
    }
    *off = best;
    *actual_x = bx;
    return NSERROR_OK;
}

nserror rozbn_split(const plot_font_style_t *fs, const char *s, size_t len, int x, size_t *off, int *actual_x)
{
    gfx_font *f = font_for(fs);
    size_t i, last = 0;
    int lastx = 0;
    if (!f) { *off = len; *actual_x = 0; return NSERROR_OK; }
    for (i = 1; i < len; i++) {
        int w;
        if (s[i] != ' ') continue;
        w = width_of(f, s, i);
        if (w > x) {
            if (last) { *off = last; *actual_x = lastx; }
            else { *off = i; *actual_x = w; }            /* প্রথম ফাঁকেই উপচে গেছে — সেখানেই ভাঙা */
            return NSERROR_OK;
        }
        last = i; lastx = w;
    }
    *off = len;
    *actual_x = width_of(f, s, len);
    return NSERROR_OK;
}

nserror rozbn_plot(nsfb_t *nsfb, const plot_font_style_t *fs, int x, int y, const char *s, size_t len)
{
    gfx_font *f = font_for(fs);
    uint8_t *buf;
    int linelen, w = 0, h = 0;
    nsfb_bbox_t clip;
    gfx_surface *surf;
    char sbuf[512], *nb;
    colour c = fs->foreground;
    if (!f || nsfb_get_buffer(nsfb, &buf, &linelen) != 0 || !buf) return NSERROR_OK;
    nsfb_get_geometry(nsfb, &w, &h, NULL);
    if (!(surf = gfx_surface_wrap((uint32_t *)buf, w, h, linelen / 4))) return NSERROR_OK;
    if (nsfb_plot_get_clip(nsfb, &clip)) gfx_set_clip(surf, clip.x0, clip.y0, clip.x1 - clip.x0, clip.y1 - clip.y0);
    if ((nb = dup_n(s, len, sbuf, sizeof sbuf)) != NULL) {
        /* NetSurf-এর রং 0xBBGGRR; y = বেসলাইন */
        gfx_text(surf, f, x, y - gfx_font_baseline(f), nb, GFX_RGB(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF));
        if (nb != sbuf) free(nb);
    }
    gfx_surface_free(surf);
    return NSERROR_OK;
}
