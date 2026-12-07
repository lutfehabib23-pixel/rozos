/* rozComic 2.0 — কমিক বই / সিরিজ বানানোর অ্যাপ (rozOS)
 *
 * ইউজারের rozComic 1.0-র (shape, টেক্সট, ছবি, রঙের picker, PNG/JPG/BMP/PDF export, .rzc)
 * ওপর ধাপ ৩১খ-এ:
 *  - JPEG আর PDF এখন librozgfx-এ (gfx_save_jpg, gfx_pdf_*) — PDF lossless হলে Flate (ছোট)
 *  - Undo/Redo, Cut/Copy/Paste (পাতা পেরিয়েও), এক ধাপ সামনে/পেছনে, পাতার মাঝে align
 *  - নতুন shape: Thought bubble, Burst (SFX), Line, Arrow; triangle/ellipse-এ ঠিক জায়গায় ক্লিক
 *  - প্যানেল লেআউট (১–৬ প্যানেল, মাঙ্গা), গ্রিড + snap
 *  - লেখা: ফন্ট (/usr/share/fonts), বাঁ/মাঝ/ডান, Bold, outline (SFX), বাংলা (Ctrl+Space)
 *  - ছবি ৯০° ঘোরানো, সব object-এ opacity
 *  - .rzc-র ভেতরেই ছবি (একাই সম্পূর্ণ), autosave + Restore, export 2× আর JPG quality
 *  - টার্মিনাল: rozcomic FILE.rzc, rozcomic -e FILE.rzc OUT.pdf|png|jpg|bmp [-q N] [-s 2]
 *
 *  বানানো:  tcc rozcomic.c -lrozui -lrozgfx -lm -o rozcomic
 */
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <rozui.h>

#define APP_NAME   "rozComic"
#define VERSION    "2.0"
#define WIN_W      1180
#define WIN_H      700
#define LEFT_W     156
#define RIGHT_W    292
#define MAX_PAGES  64
#define MAX_ELEM   128
#define MAX_IMG    64
#define MIN_PAGE   100
#define MAX_PAGE   6000
#define TEXT_MAX   512
#define FONT_MAX   48
#define MAX_UNDO   60
#define NITEMS(a)  ((int)(sizeof(a) / sizeof((a)[0])))

/* ====================================================================== */
/*  ডেটা                                                                   */
/* ====================================================================== */
enum { T_RECT = 0, T_ROUND, T_ELLIPSE, T_TRI, T_DIALOGUE, T_IMAGE, T_THOUGHT, T_BURST, T_LINE, T_ARROW, T_COUNT };

typedef struct {
    int type;
    float x, y, w, h;               /* পেজের স্থানাঙ্কে (পিক্সেল) */
    uint32_t fill, border, tcolor, ocolor;
    int bw;                         /* বর্ডার/রেখার চওড়া (0 = নেই) */
    int nofill;
    int flipx, flipy;               /* Line/Arrow: flipx = ডান-উপর থেকে বাঁ-নিচে */
    int tsize;                      /* লেখার মাপ (পেজ পিক্সেল) */
    int img;                        /* ছবির cache নম্বর, -1 = নেই */
    float tx, ty;                   /* dialogue/thought-এর লেজের ডগা (shape-এর বাঁ-উপর থেকে) */
    int align;                      /* 0 মাঝে, 1 বাঁয়ে, 2 ডানে */
    int bold;
    int outline;                    /* লেখার চারপাশে রেখা (পেজ পিক্সেল, 0 = নেই) */
    int opacity;                    /* 10-100 */
    int rot;                        /* ছবি: 0-3 (× ৯০° ঘড়ির কাঁটায়) */
    char font[FONT_MAX];            /* ফন্ট ফাইলের নাম ("" = সিস্টেমের) */
    char text[TEXT_MAX];
} elem;

typedef struct {
    int w, h;
    uint32_t bg;
    int n;
    elem el[MAX_ELEM];
} page;

typedef struct { char path[512]; gfx_surface *s; } imgc;

static page g_pages[MAX_PAGES];
static page s_tmp;
static int  g_np, g_cur, g_sel = -1;
static imgc g_img[MAX_IMG];
static int  g_nimg;

enum { TL_SELECT = 0, TL_RECT, TL_ROUND, TL_ELLIPSE, TL_TRI, TL_DIALOGUE, TL_THOUGHT, TL_BURST, TL_TEXT, TL_LINE,
       TL_ARROW, TL_COUNT };
static int   g_tool;
static float g_zoom = 0.5f;
static int   g_sx, g_sy;             /* scroll (পর্দার পিক্সেল) */
static int   g_fit = 1;
static int   g_target;               /* 0 fill, 1 border, 2 text, 3 outline, 4 page */
static char  g_proj[512];
static int   g_dirty;
static char  g_dir[512] = "/home";
static int   g_drag, g_handle;
static double g_ax, g_ay;
static elem  g_orig;
static int   g_ptop;
static char  g_pnames[MAX_PAGES][40];
static const char *g_pitems[MAX_PAGES];
static int   g_grid, g_snap;         /* গ্রিড দেখানো, snap */
static int   g_gridsz = 20;
static int   g_scale2;               /* export 2× */
static int   g_jpgq = 90;
static elem  g_clip;
static int   g_has_clip;

static const char *const TYPE_NAMES[T_COUNT] = {
    "Rectangle", "Rounded box", "Ellipse", "Triangle", "Speech bubble", "Image", "Thought bubble", "Burst", "Line", "Arrow"
};
static const char *const TOOL_NAMES[TL_COUNT] = {
    "Select", "Rect", "Rounded", "Ellipse", "Triangle", "Speech", "Thought", "Burst", "Text", "Line", "Arrow"
};
static const char *const TOOL_LONG[TL_COUNT] = {
    "Select / Move", "Rectangle", "Rounded box", "Ellipse", "Triangle", "Speech bubble", "Thought bubble",
    "Burst (sound effect)", "Text box", "Line", "Arrow"
};

/* ====================================================================== */
/*  ছোট সাহায্যকারী                                                        */
/* ====================================================================== */
static uint32_t opaque(uint32_t c) { return c | 0xFF000000u; }
static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }
static int is_line(int t) { return t == T_LINE || t == T_ARROW; }
static int has_text(int t) { return t != T_IMAGE && !is_line(t); }
static int has_tail(int t) { return t == T_DIALOGUE || t == T_THOUGHT; }

static void page_init(page *p, int w, int h)
{
    memset(p, 0, sizeof *p);
    p->w = w; p->h = h;
    p->bg = GFX_RGB(255, 255, 255);
}

static void elem_defaults(elem *e, int type)
{
    memset(e, 0, sizeof *e);
    e->type = type;
    e->fill = GFX_RGB(255, 255, 255);
    e->border = GFX_BLACK;
    e->tcolor = GFX_BLACK;
    e->ocolor = GFX_WHITE;
    e->bw = 3;
    e->tsize = 28;
    e->img = -1;
    e->opacity = 100;
}

static const char *home(void)
{
    const char *h = getenv("HOME");
    return h && *h ? h : "/home";
}

static void mkdir_p(const char *path)
{
    char tmp[600], *p;
    snprintf(tmp, sizeof tmp, "%s", path);
    for (p = tmp + 1; *p; p++) if (*p == '/') { *p = '\0'; mkdir(tmp, 0755); *p = '/'; }
    mkdir(tmp, 0755);
}

static void img_free_all(void)
{
    int i;
    for (i = 0; i < g_nimg; i++) { if (g_img[i].s) gfx_surface_free(g_img[i].s); g_img[i].s = NULL; }
    g_nimg = 0;
}

static int img_get(const char *path)
{
    int i;
    gfx_surface *s;
    for (i = 0; i < g_nimg; i++) if (strcmp(g_img[i].path, path) == 0) return i;
    if (g_nimg >= MAX_IMG) return -1;
    s = gfx_load_image(path);
    if (!s) return -1;
    snprintf(g_img[g_nimg].path, sizeof g_img[g_nimg].path, "%s", path);
    g_img[g_nimg].s = s;
    return g_nimg++;
}

static void remember_dir(const char *path)
{
    const char *sl = strrchr(path, '/');
    if (sl && sl != path) {
        size_t n = (size_t)(sl - path);
        if (n < sizeof g_dir) { memcpy(g_dir, path, n); g_dir[n] = '\0'; }
    }
}

static void ensure_ext(char *path, size_t size, const char *ext)
{
    size_t n = strlen(path), m = strlen(ext), i;
    int same = 0;
    if (n >= m) {
        same = 1;
        for (i = 0; i < m; i++)
            if (tolower((unsigned char)path[n - m + i]) != tolower((unsigned char)ext[i])) { same = 0; break; }
    }
    if (!same && n + m < size) snprintf(path + n, size - n, "%s", ext);
}

static int has_ext(const char *p, const char *ext)
{
    size_t n = strlen(p), m = strlen(ext), i;
    if (n < m) return 0;
    for (i = 0; i < m; i++) if (tolower((unsigned char)p[n - m + i]) != tolower((unsigned char)ext[i])) return 0;
    return 1;
}

/* ---------- টুকরো বাফার (সেভ, undo) ---------- */
typedef struct { char *p; size_t n, cap; } sbuf;

static void sb_add(sbuf *b, const char *s, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        size_t nc = (b->n + n + 1) * 2 + 1024;
        char *np = (char *)realloc(b->p, nc);
        if (!np) return;
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = '\0';
}

static void sb_printf(sbuf *b, const char *fmt, ...)
{
    char tmp[2048];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n > 0) sb_add(b, tmp, (size_t)(n < (int)sizeof tmp ? n : (int)sizeof tmp - 1));
}

/* ---------- রং ---------- */
static uint32_t hsv_rgb(double h, double s, double v)
{
    double r, g, b, f, p, q, t;
    int i;
    h = fmod(h, 360.0);
    if (h < 0) h += 360.0;
    h /= 60.0;
    i = (int)h;
    f = h - i;
    p = v * (1 - s); q = v * (1 - s * f); t = v * (1 - s * (1 - f));
    switch (i % 6) {
    case 0: r = v; g = t; b = p; break;
    case 1: r = q; g = v; b = p; break;
    case 2: r = p; g = v; b = t; break;
    case 3: r = p; g = q; b = v; break;
    case 4: r = t; g = p; b = v; break;
    default: r = v; g = p; b = q; break;
    }
    return GFX_RGB((int)(r * 255 + 0.5), (int)(g * 255 + 0.5), (int)(b * 255 + 0.5));
}

static void rgb_hsv(uint32_t c, double *h, double *s, double *v)
{
    double r = GFX_R(c) / 255.0, g = GFX_G(c) / 255.0, b = GFX_B(c) / 255.0;
    double mx = r > g ? r : g, mn = r < g ? r : g, d, hh;
    if (b > mx) mx = b;
    if (b < mn) mn = b;
    d = mx - mn;
    *v = mx;
    *s = mx > 0 ? d / mx : 0;
    if (d > 1e-9) {
        if (mx == r) hh = fmod((g - b) / d, 6.0);
        else if (mx == g) hh = (b - r) / d + 2.0;
        else hh = (r - g) / d + 4.0;
        hh *= 60.0;
        if (hh < 0) hh += 360.0;
        *h = hh;
    }
}

/* ====================================================================== */
/*  ফন্ট: /usr/share/fonts-এর TTF/OTF + মাপ অনুযায়ী cache                  */
/* ====================================================================== */
#define FONT_DIR "/usr/share/fonts"
static char g_fontnames[40][FONT_MAX];
static int  g_nfonts = -1;

static int name_cmp(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }

static void fonts_scan(void)
{
    DIR *d;
    struct dirent *de;
    g_nfonts = 0;
    d = opendir(FONT_DIR);
    if (!d) return;
    while ((de = readdir(d)) != NULL && g_nfonts < 40) {
        if ((has_ext(de->d_name, ".ttf") || has_ext(de->d_name, ".otf")) && strlen(de->d_name) < FONT_MAX)
            snprintf(g_fontnames[g_nfonts++], FONT_MAX, "%s", de->d_name);
    }
    closedir(d);
    qsort(g_fontnames, (size_t)g_nfonts, FONT_MAX, name_cmp);
}

/* "NotoSans-Bold.ttf" → "Noto Sans Bold" (মেনুতে দেখানোর জন্য) */
static void font_label(const char *file, char *out, size_t size)
{
    size_t n = 0;
    const char *p;
    for (p = file; *p && *p != '.' && n + 2 < size; p++) {
        if (*p == '-' || *p == '_') { out[n++] = ' '; continue; }
        if (n && isupper((unsigned char)*p) && islower((unsigned char)p[-1])) out[n++] = ' ';
        out[n++] = *p;
    }
    out[n] = '\0';
}

struct fcache { char name[FONT_MAX]; int px; gfx_font *f; long used; int tried; };
static struct fcache g_fc[48];
static long g_fclock;

static gfx_font *font_get(const char *name, int px)
{
    int i, lru = 0;
    char path[300];
    if (px < 6) px = 6;
    if (px > 400) px = 400;
    for (i = 0; i < NITEMS(g_fc); i++)
        if (g_fc[i].tried && g_fc[i].px == px && !strcmp(g_fc[i].name, name)) { g_fc[i].used = ++g_fclock; return g_fc[i].f; }
    for (i = 1; i < NITEMS(g_fc); i++) if (g_fc[i].used < g_fc[lru].used) lru = i;
    if (g_fc[lru].f) gfx_font_free(g_fc[lru].f);
    memset(&g_fc[lru], 0, sizeof g_fc[lru]);
    snprintf(g_fc[lru].name, FONT_MAX, "%s", name);
    g_fc[lru].px = px;
    g_fc[lru].tried = 1;
    g_fc[lru].used = ++g_fclock;
    if (name[0]) {
        snprintf(path, sizeof path, "%s/%s", FONT_DIR, name);
        g_fc[lru].f = gfx_font_load_ttf(path, px, 0);
    }
    if (!g_fc[lru].f) g_fc[lru].f = gfx_font_system(0, px);
    return g_fc[lru].f;              /* NULL হলে gfx_text নিজে UI/PSF ফন্ট নেয় */
}

/* ====================================================================== */
/*  আঁকা: সাধারণ জ্যামিতি                                                  */
/* ====================================================================== */
static int span_at(double cx, double cy, double rx, double ry, int yy, int *xa, int *xb)
{
    double dy, t, hw;
    if (rx <= 0 || ry <= 0) return 0;
    dy = (yy + 0.5 - cy) / ry;
    t = 1.0 - dy * dy;
    if (t <= 0) return 0;
    hw = rx * sqrt(t);
    *xa = (int)floor(cx - hw + 0.5);
    *xb = (int)floor(cx + hw + 0.5);
    return *xb > *xa;
}

static void fill_ellipse_c(gfx_surface *s, double cx, double cy, double rx, double ry, uint32_t c)
{
    int yy, y0 = (int)floor(cy - ry), y1 = (int)ceil(cy + ry), xa, xb;
    if (y0 < s->clip_y) y0 = s->clip_y;
    if (y1 > s->clip_y + s->clip_h) y1 = s->clip_y + s->clip_h;
    for (yy = y0; yy < y1; yy++)
        if (span_at(cx, cy, rx, ry, yy, &xa, &xb)) gfx_hline(s, xa, yy, xb - xa, c);
}

static void fill_ellipse(gfx_surface *s, int x, int y, int w, int h, uint32_t c)
{
    if (w <= 0 || h <= 0) return;
    fill_ellipse_c(s, x + w / 2.0, y + h / 2.0, w / 2.0, h / 2.0, c);
}

static void ellipse_ring(gfx_surface *s, int x, int y, int w, int h, int bw, uint32_t c)
{
    int yy, y0 = y, y1 = y + h, xa, xb, ia, ib;
    double cx, cy, rx, ry;
    if (w <= 0 || h <= 0 || bw <= 0) return;
    cx = x + w / 2.0; cy = y + h / 2.0; rx = w / 2.0; ry = h / 2.0;
    if (y0 < s->clip_y) y0 = s->clip_y;
    if (y1 > s->clip_y + s->clip_h) y1 = s->clip_y + s->clip_h;
    for (yy = y0; yy < y1; yy++) {
        if (!span_at(cx, cy, rx, ry, yy, &xa, &xb)) continue;
        if (span_at(cx, cy, rx - bw, ry - bw, yy, &ia, &ib)) {
            if (ia > xa) gfx_hline(s, xa, yy, ia - xa, c);
            if (xb > ib) gfx_hline(s, ib, yy, xb - ib, c);
        } else
            gfx_hline(s, xa, yy, xb - xa, c);
    }
}

static void rect_frame(gfx_surface *s, int x, int y, int w, int h, int bw, uint32_t c)
{
    if (bw <= 0) return;
    if (bw * 2 >= w || bw * 2 >= h) { gfx_fill_rect(s, x, y, w, h, c); return; }
    gfx_fill_rect(s, x, y, w, bw, c);
    gfx_fill_rect(s, x, y + h - bw, w, bw, c);
    gfx_fill_rect(s, x, y + bw, bw, h - 2 * bw, c);
    gfx_fill_rect(s, x + w - bw, y + bw, bw, h - 2 * bw, c);
}

/* বহুভুজ ভরাট (even-odd, স্ক্যানলাইন) */
static void fill_poly(gfx_surface *s, const double *px, const double *py, int n, uint32_t c)
{
    double ymin = py[0], ymax = py[0];
    int i, yy, y0, y1;
    for (i = 1; i < n; i++) { if (py[i] < ymin) ymin = py[i]; if (py[i] > ymax) ymax = py[i]; }
    y0 = (int)floor(ymin); y1 = (int)ceil(ymax);
    if (y0 < s->clip_y) y0 = s->clip_y;
    if (y1 > s->clip_y + s->clip_h) y1 = s->clip_y + s->clip_h;
    for (yy = y0; yy < y1; yy++) {
        double xs[64], sy = yy + 0.5;
        int k = 0, a, b;
        for (i = 0; i < n && k < 64; i++) {
            int j = (i + 1) % n;
            if ((py[i] <= sy && py[j] > sy) || (py[j] <= sy && py[i] > sy))
                xs[k++] = px[i] + (sy - py[i]) * (px[j] - px[i]) / (py[j] - py[i]);
        }
        for (a = 1; a < k; a++) { double t = xs[a]; b = a - 1; while (b >= 0 && xs[b] > t) { xs[b + 1] = xs[b]; b--; } xs[b + 1] = t; }
        for (a = 0; a + 1 < k; a += 2) {
            int xa = (int)floor(xs[a] + 0.5), xb = (int)floor(xs[a + 1] + 0.5);
            if (xb > xa) gfx_hline(s, xa, yy, xb - xa, c);
        }
    }
}

static void poly_outline(gfx_surface *s, const double *px, const double *py, int n, int bw, uint32_t c)
{
    int i;
    if (bw <= 0) return;
    for (i = 0; i < n; i++) {
        int j = (i + 1) % n;
        gfx_thick_line(s, (int)floor(px[i] + 0.5), (int)floor(py[i] + 0.5), (int)floor(px[j] + 0.5), (int)floor(py[j] + 0.5), bw, c);
        if (bw >= 3) gfx_fill_circle(s, (int)floor(px[i] + 0.5), (int)floor(py[i] + 0.5), bw / 2, c);
    }
}

/* dialogue-র লেজ: ডগা আর গোড়ার দুই বিন্দু (পর্দার স্থানাঙ্কে) */
static void tail_geom(const elem *e, int x, int y, int w, int h, float z,
                      int *tipx, int *tipy, int *b1x, int *b1y, int *b2x, int *b2y)
{
    double tx = e->flipx ? e->w - e->tx : e->tx;
    double ty = e->flipy ? e->h - e->ty : e->ty;
    double cx = x + w / 2.0, cy = y + h / 2.0, rx = w / 2.0, ry = h / 2.0;
    double px = x + tx * z, py = y + ty * z;
    double dx = px - cx, dy = py - cy, len = sqrt(dx * dx + dy * dy);
    double ux, uy, r, bx, by, hw, nx, ny;
    if (len < 1.0) { dx = 0; dy = 1; len = 1; px = cx; py = cy + 1; }
    ux = dx / len; uy = dy / len;
    r = 1.0 / sqrt((ux / rx) * (ux / rx) + (uy / ry) * (uy / ry));
    bx = cx + ux * r * 0.8; by = cy + uy * r * 0.8;
    hw = (rx < ry ? rx : ry) * 0.28;
    nx = -uy; ny = ux;
    *tipx = (int)floor(px + 0.5); *tipy = (int)floor(py + 0.5);
    *b1x = (int)floor(bx + nx * hw + 0.5); *b1y = (int)floor(by + ny * hw + 0.5);
    *b2x = (int)floor(bx - nx * hw + 0.5); *b2y = (int)floor(by - ny * hw + 0.5);
}

static void ellipse_cross(int bx, int by, int tx, int ty, double cx, double cy, double rx, double ry, int *ox, int *oy)
{
    double lo = 0, hi = 1;
    int i;
    for (i = 0; i < 14; i++) {
        double m = (lo + hi) / 2, px = bx + (tx - bx) * m, py = by + (ty - by) * m;
        double a = (px - cx) / rx, b = (py - cy) / ry;
        if (a * a + b * b < 1.0) lo = m; else hi = m;
    }
    *ox = (int)floor(bx + (tx - bx) * hi + 0.5);
    *oy = (int)floor(by + (ty - by) * hi + 0.5);
}

/* ছবি: nearest-neighbour, flip, ৯০° ঘোরানো, alpha */
static void draw_image(gfx_surface *s, const gfx_surface *src, int dx, int dy, int dw, int dh, int fx, int fy, int rot)
{
    int x0 = dx, x1 = dx + dw, y0 = dy, y1 = dy + dh, xx, yy;
    if (dw <= 0 || dh <= 0 || !src || src->w <= 0 || src->h <= 0) return;
    if (x0 < s->clip_x) x0 = s->clip_x;
    if (y0 < s->clip_y) y0 = s->clip_y;
    if (x1 > s->clip_x + s->clip_w) x1 = s->clip_x + s->clip_w;
    if (y1 > s->clip_y + s->clip_h) y1 = s->clip_y + s->clip_h;
    for (yy = y0; yy < y1; yy++) {
        uint32_t *drow = &s->px[yy * s->stride];
        double v = (yy - dy + 0.5) / dh;
        if (fy) v = 1.0 - v;
        for (xx = x0; xx < x1; xx++) {
            double u = (xx - dx + 0.5) / dw, su, sv;
            int sx, sy, a;
            uint32_t c;
            if (fx) u = 1.0 - u;
            switch (rot & 3) {                      /* দেখানো (u,v) → মূল ছবির (su,sv) */
            case 1: su = v; sv = 1.0 - u; break;
            case 2: su = 1.0 - u; sv = 1.0 - v; break;
            case 3: su = 1.0 - v; sv = u; break;
            default: su = u; sv = v; break;
            }
            sx = (int)(su * src->w); sy = (int)(sv * src->h);
            if (sx < 0) sx = 0;
            if (sy < 0) sy = 0;
            if (sx >= src->w) sx = src->w - 1;
            if (sy >= src->h) sy = src->h - 1;
            c = src->px[sy * src->stride + sx];
            a = (int)(c >> 24);
            if (a == 255) drow[xx] = c;
            else if (a > 0) gfx_blend_pixel(s, xx, yy, c);
        }
    }
}

/* ---------- লেখা: শব্দ ভেঙে লাইন ('|' = জোর করে নতুন লাইন) ---------- */
static int wrap_lines(gfx_font *f, const char *t, int maxw, int *ls, int *ll, int maxl)
{
    int n = 0, len = (int)strlen(t), i = 0, cs = -1, ce = -1;
    char tmp[TEXT_MAX + 8];
    while (i <= len) {
        if (i == len || t[i] == '|' || t[i] == '\n') {
            if (i == len && cs < 0) break;
            if (n < maxl) { ls[n] = cs < 0 ? i : cs; ll[n] = cs < 0 ? 0 : ce - cs; n++; }
            cs = ce = -1;
            i++;
            continue;
        }
        if (t[i] == ' ') { i++; continue; }
        {
            int ws = i, we, cl;
            while (i < len && t[i] != ' ' && t[i] != '|' && t[i] != '\n') i++;
            we = i;
            if (cs < 0) { cs = ws; ce = we; }
            else {
                cl = we - cs;
                if (cl > TEXT_MAX) cl = TEXT_MAX;
                memcpy(tmp, t + cs, (size_t)cl); tmp[cl] = '\0';
                if (gfx_text_width(f, tmp) <= maxw) ce = we;
                else {
                    if (n < maxl) { ls[n] = cs; ll[n] = ce - cs; n++; }
                    cs = ws; ce = we;
                }
            }
        }
    }
    return n;
}

static void text_at(gfx_surface *s, gfx_font *f, int x, int y, const char *t, uint32_t c, int bold)
{
    gfx_text(s, f, x, y, t, c);
    if (bold) {
        int k;
        for (k = 1; k <= bold; k++) gfx_text(s, f, x + k, y, t, c);
    }
}

static void draw_text(gfx_surface *s, const elem *e, int x, int y, int w, int h, float z)
{
    int px = (int)(e->tsize * z + 0.5f), fh, n, i, ax, ay, aw, ah, total, ty;
    int pad = (int)(6 * z), ls[64], ll[64], ow = e->outline > 0 ? imax(1, (int)(e->outline * z + 0.5f)) : 0;
    int bold = e->bold ? imax(1, px / 18) : 0;
    gfx_font *f;
    char tmp[TEXT_MAX + 8];
    if (px < 5 || !e->text[0]) return;
    f = font_get(e->font, px);
    fh = f ? gfx_font_height(f) : 16;
    if (e->type == T_ELLIPSE || e->type == T_DIALOGUE || e->type == T_THOUGHT) {
        aw = (int)(w * 0.74); ah = (int)(h * 0.74);
        ax = x + (w - aw) / 2; ay = y + (h - ah) / 2;
    } else if (e->type == T_BURST) {
        aw = (int)(w * 0.62); ah = (int)(h * 0.62);
        ax = x + (w - aw) / 2; ay = y + (h - ah) / 2;
    } else if (e->type == T_TRI) {
        aw = w / 2; ah = (int)(h * 0.6);
        ax = x + w / 4; ay = e->flipy ? y + (int)(h * 0.1) : y + (int)(h * 0.38);
    } else {
        aw = w - 2 * pad; ah = h - 2 * pad; ax = x + pad; ay = y + pad;
    }
    if (aw < 4) aw = 4;
    n = wrap_lines(f, e->text, aw - bold - 2 * ow, ls, ll, 64);
    total = n * fh;
    ty = ay + (ah - total) / 2;
    for (i = 0; i < n; i++) {
        int len = ll[i], tw, tx;
        if (len > TEXT_MAX) len = TEXT_MAX;
        memcpy(tmp, e->text + ls[i], (size_t)len); tmp[len] = '\0';
        tw = gfx_text_width(f, tmp) + bold;
        tx = e->align == 1 ? ax + ow : e->align == 2 ? ax + aw - tw - ow : ax + (aw - tw) / 2;
        if (ow) {                                   /* outline: চারদিকে সরিয়ে আঁকা */
            int k, steps = ow <= 2 ? 8 : 16;
            for (k = 0; k < steps; k++) {
                double a = k * 6.283185307179586 / steps;
                text_at(s, f, tx + (int)floor(cos(a) * ow + 0.5), ty + i * fh + (int)floor(sin(a) * ow + 0.5), tmp, opaque(e->ocolor), bold);
            }
        }
        text_at(s, f, tx, ty + i * fh, tmp, opaque(e->tcolor), bold);
    }
}

/* ---------- নতুন shape ---------- */
static void draw_thought(gfx_surface *s, const elem *e, int x, int y, int w, int h, int bw, float z, uint32_t fill, uint32_t border)
{
    double cx = x + w / 2.0, cy = y + h / 2.0, rx = w / 2.0, ry = h / 2.0, perim, rb;
    int nb, i, pass;
    perim = 3.14159265 * (3 * (rx + ry) - sqrt((3 * rx + ry) * (rx + 3 * ry)));
    nb = (int)(perim / ((rx < ry ? rx : ry) * 0.55));
    if (nb < 7) nb = 7;
    if (nb > 18) nb = 18;
    rb = perim / nb * 0.62;
    for (pass = 0; pass < 2; pass++) {           /* ০ = বর্ডার (বড় বৃত্ত), ১ = ভরাট (ছোট) */
        double grow = pass == 0 ? 0 : -bw;
        uint32_t c = pass == 0 ? border : fill;
        if (pass == 0 && bw <= 0) continue;
        if (pass == 1 && e->nofill) continue;
        for (i = 0; i < nb; i++) {
            double a = i * 6.283185307179586 / nb, bx = cx + cos(a) * (rx - rb * 0.55), by = cy + sin(a) * (ry - rb * 0.55);
            if (rb + grow > 0) fill_ellipse_c(s, bx, by, rb + grow, rb + grow, c);
        }
        if (rx - rb * 0.6 + grow > 0 && ry - rb * 0.6 + grow > 0)
            fill_ellipse_c(s, cx, cy, rx - rb * 0.6 + (pass ? 0 : bw), ry - rb * 0.6 + (pass ? 0 : bw), c);
        {   /* লেজ: ছোট হতে থাকা তিনটে বৃত্ত */
            double tx = x + (e->flipx ? e->w - e->tx : e->tx) * z, ty = y + (e->flipy ? e->h - e->ty : e->ty) * z;
            double dx = tx - cx, dy = ty - cy, len = sqrt(dx * dx + dy * dy), ux, uy, rr, ex, ey;
            int k;
            if (len < 1) continue;
            ux = dx / len; uy = dy / len;
            rr = 1.0 / sqrt((ux / rx) * (ux / rx) + (uy / ry) * (uy / ry));
            ex = cx + ux * rr; ey = cy + uy * rr;
            for (k = 0; k < 3; k++) {
                double t = (k + 1) / 3.5, r0 = rb * (0.55 - k * 0.15);
                double bx = ex + (tx - ex) * t, by = ey + (ty - ey) * t;
                if (k == 2) { bx = tx; by = ty; }
                if (r0 < 2) r0 = 2;
                if (pass == 0) fill_ellipse_c(s, bx, by, r0 + bw, r0 + bw, c);
                else fill_ellipse_c(s, bx, by, r0, r0, c);
            }
        }
    }
}

static int burst_points(int x, int y, int w, int h, double *px, double *py)
{
    int k = 14, i;
    double cx = x + w / 2.0, cy = y + h / 2.0, rx = w / 2.0, ry = h / 2.0;
    for (i = 0; i < 2 * k; i++) {
        double a = i * 3.14159265358979 / k - 1.5707963, r = (i & 1) ? 0.66 + 0.06 * ((i * 7) % 3) : 1.0;
        px[i] = cx + cos(a) * rx * r;
        py[i] = cy + sin(a) * ry * r;
    }
    return 2 * k;
}

static void line_ends(const elem *e, int x, int y, int w, int h, int *x0, int *y0, int *x1, int *y1)
{
    if (e->flipx) { *x0 = x + w; *y0 = y; *x1 = x; *y1 = y + h; }
    else { *x0 = x; *y0 = y; *x1 = x + w; *y1 = y + h; }
    if (e->flipy) { int t = *x0; *x0 = *x1; *x1 = t; t = *y0; *y0 = *y1; *y1 = t; }    /* তীরের দিক উল্টো */
}

/* একটা element আঁকা (opacity ছাড়া): (ox, oy) = পেজের বাঁ-উপর, z = zoom */
static void draw_elem_raw(gfx_surface *s, const elem *e, int ox, int oy, float z)
{
    int x = ox + (int)floor(e->x * z + 0.5), y = oy + (int)floor(e->y * z + 0.5);
    int w = imax(1, (int)floor(e->w * z + 0.5)), h = imax(1, (int)floor(e->h * z + 0.5));
    int bw = e->bw > 0 ? imax(1, (int)(e->bw * z + 0.5f)) : 0, i;
    uint32_t fill = opaque(e->fill), border = opaque(e->border);

    switch (e->type) {
    case T_RECT:
        if (!e->nofill) gfx_fill_rect(s, x, y, w, h, fill);
        rect_frame(s, x, y, w, h, bw, border);
        break;
    case T_ROUND: {
        int rr = (int)(imin(w, h) * 0.18);
        if (!e->nofill) gfx_fill_round_rect(s, x, y, w, h, rr, fill);
        for (i = 0; i < bw && i < imin(w, h) / 2; i++)
            gfx_round_rect(s, x + i, y + i, w - 2 * i, h - 2 * i, rr - i > 0 ? rr - i : 0, border);
        break;
    }
    case T_ELLIPSE:
        if (!e->nofill) fill_ellipse(s, x, y, w, h, fill);
        ellipse_ring(s, x, y, w, h, bw, border);
        break;
    case T_TRI: {
        int ax = x + w / 2, ay = e->flipy ? y + h : y, bx = x, by = e->flipy ? y : y + h, cx = x + w, cy = by;
        if (!e->nofill) gfx_fill_triangle(s, ax, ay, bx, by, cx, cy, fill);
        if (bw) {
            gfx_thick_line(s, ax, ay, bx, by, bw, border);
            gfx_thick_line(s, bx, by, cx, cy, bw, border);
            gfx_thick_line(s, cx, cy, ax, ay, bw, border);
            if (bw >= 2) {
                gfx_fill_circle(s, ax, ay, bw / 2, border);
                gfx_fill_circle(s, bx, by, bw / 2, border);
                gfx_fill_circle(s, cx, cy, bw / 2, border);
            }
        }
        break;
    }
    case T_DIALOGUE: {
        int tipx, tipy, b1x, b1y, b2x, b2y, c1x, c1y, c2x, c2y;
        double cx = x + w / 2.0, cy = y + h / 2.0, rx = w / 2.0, ry = h / 2.0;
        tail_geom(e, x, y, w, h, z, &tipx, &tipy, &b1x, &b1y, &b2x, &b2y);
        if (!e->nofill) fill_ellipse(s, x, y, w, h, fill);
        ellipse_ring(s, x, y, w, h, bw, border);
        if (!e->nofill) gfx_fill_triangle(s, b1x, b1y, b2x, b2y, tipx, tipy, fill);
        if (bw) {
            ellipse_cross(b1x, b1y, tipx, tipy, cx, cy, rx, ry, &c1x, &c1y);
            ellipse_cross(b2x, b2y, tipx, tipy, cx, cy, rx, ry, &c2x, &c2y);
            gfx_thick_line(s, c1x, c1y, tipx, tipy, bw, border);
            gfx_thick_line(s, c2x, c2y, tipx, tipy, bw, border);
            if (bw >= 2) gfx_fill_circle(s, tipx, tipy, bw / 2, border);
        }
        break;
    }
    case T_THOUGHT:
        draw_thought(s, e, x, y, w, h, bw, z, fill, border);
        break;
    case T_BURST: {
        double px[40], py[40];
        int n = burst_points(x, y, w, h, px, py);
        if (!e->nofill) fill_poly(s, px, py, n, fill);
        poly_outline(s, px, py, n, bw, border);
        break;
    }
    case T_LINE:
    case T_ARROW: {
        int x0, y0, x1, y1, lw = bw > 0 ? bw : 1;
        line_ends(e, x, y, w, h, &x0, &y0, &x1, &y1);
        if (e->type == T_ARROW) {
            double dx = x1 - x0, dy = y1 - y0, len = sqrt(dx * dx + dy * dy), hl, hw2;
            if (len > 1) {
                double ux = dx / len, uy = dy / len, hx[3], hy[3];
                hl = lw * 4.0 + 8 * z;
                if (hl > len * 0.6) hl = len * 0.6;
                hw2 = hl * 0.55;
                hx[0] = x1; hy[0] = y1;
                hx[1] = x1 - ux * hl - uy * hw2; hy[1] = y1 - uy * hl + ux * hw2;
                hx[2] = x1 - ux * hl + uy * hw2; hy[2] = y1 - uy * hl - ux * hw2;
                gfx_thick_line(s, x0, y0, (int)(x1 - ux * hl * 0.8), (int)(y1 - uy * hl * 0.8), lw, border);
                fill_poly(s, hx, hy, 3, border);
            }
        } else {
            gfx_thick_line(s, x0, y0, x1, y1, lw, border);
            if (lw >= 3) { gfx_fill_circle(s, x0, y0, lw / 2, border); gfx_fill_circle(s, x1, y1, lw / 2, border); }
        }
        break;
    }
    case T_IMAGE:
        if (e->img >= 0 && e->img < g_nimg && g_img[e->img].s)
            draw_image(s, g_img[e->img].s, x, y, w, h, e->flipx, e->flipy, e->rot);
        else {
            gfx_fill_rect(s, x, y, w, h, GFX_RGB(160, 160, 160));
            gfx_line(s, x, y, x + w, y + h, GFX_BLACK);
            gfx_line(s, x + w, y, x, y + h, GFX_BLACK);
            rect_frame(s, x, y, w, h, 2, GFX_BLACK);
        }
        break;
    default:
        break;
    }
    if (has_text(e->type)) draw_text(s, e, x, y, w, h, z);
}

/* element-এর পর্দায় দখল করা জায়গা (লেজ, বর্ডার সহ) */
static void elem_bounds(const elem *e, int ox, int oy, float z, int *bx0, int *by0, int *bx1, int *by1)
{
    double x0 = e->x, y0 = e->y, x1 = e->x + e->w, y1 = e->y + e->h, m = e->bw + 4 + e->outline + e->tsize * 0.2;
    if (has_tail(e->type)) {
        double tx = e->x + (e->flipx ? e->w - e->tx : e->tx), ty = e->y + (e->flipy ? e->h - e->ty : e->ty);
        if (tx < x0) x0 = tx;
        if (tx > x1) x1 = tx;
        if (ty < y0) y0 = ty;
        if (ty > y1) y1 = ty;
        m += e->w * 0.1;
    }
    *bx0 = ox + (int)floor((x0 - m) * z);
    *by0 = oy + (int)floor((y0 - m) * z);
    *bx1 = ox + (int)ceil((x1 + m) * z) + 2;
    *by1 = oy + (int)ceil((y1 + m) * z) + 2;
}

static void draw_elem(gfx_surface *s, const elem *e, int ox, int oy, float z)
{
    int bx0, by0, bx1, by1, w, h, xx, yy, op = e->opacity <= 0 ? 100 : e->opacity;
    gfx_surface *t;
    if (op >= 100) { draw_elem_raw(s, e, ox, oy, z); return; }
    /* আলাদা স্বচ্ছ পাতায় আঁকা, তারপর opacity দিয়ে মেশানো */
    elem_bounds(e, ox, oy, z, &bx0, &by0, &bx1, &by1);
    if (bx0 < s->clip_x) bx0 = s->clip_x;
    if (by0 < s->clip_y) by0 = s->clip_y;
    if (bx1 > s->clip_x + s->clip_w) bx1 = s->clip_x + s->clip_w;
    if (by1 > s->clip_y + s->clip_h) by1 = s->clip_y + s->clip_h;
    w = bx1 - bx0; h = by1 - by0;
    if (w <= 0 || h <= 0) return;
    t = gfx_surface_new(w, h);
    if (!t) { draw_elem_raw(s, e, ox, oy, z); return; }
    gfx_reset_clip(t);
    draw_elem_raw(t, e, ox - bx0, oy - by0, z);
    for (yy = 0; yy < h; yy++)
        for (xx = 0; xx < w; xx++) {
            uint32_t c = t->px[yy * t->stride + xx];
            int a = (int)(c >> 24) * op / 100;
            if (a > 0) gfx_blend_pixel(s, bx0 + xx, by0 + yy, (c & 0xFFFFFFu) | ((uint32_t)a << 24));
        }
    gfx_surface_free(t);
}

static void draw_page_elems(gfx_surface *s, const page *pg, int ox, int oy, float z)
{
    int i;
    for (i = 0; i < pg->n; i++) draw_elem(s, &pg->el[i], ox, oy, z);
}

static gfx_surface *render_page(const page *pg, float scale)
{
    int W = (int)(pg->w * scale + 0.5f), H = (int)(pg->h * scale + 0.5f);
    gfx_surface *s = gfx_surface_new(W, H);
    if (!s) return NULL;
    gfx_reset_clip(s);
    gfx_clear(s, opaque(pg->bg));
    draw_page_elems(s, pg, 0, 0, scale);
    return s;
}

/* ====================================================================== */
/*  প্রজেক্ট ফাইল (.rzc) — লেখা আর পড়া                                     */
/*  ROZCOMIC 2 <pages>                                                      */
/*  IMG <n> <ext> <bytes>  + base64 লাইন + "."   (ছবি ফাইলের ভেতরেই)        */
/*  P w h bg n / E ... / I @n|path|- / F font|- / T text                    */
/* ====================================================================== */
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void b64_lines(sbuf *b, const unsigned char *d, size_t n)
{
    size_t i;
    int col = 0;
    char q[4];
    for (i = 0; i < n; i += 3) {
        unsigned v = (unsigned)d[i] << 16;
        if (i + 1 < n) v |= (unsigned)d[i + 1] << 8;
        if (i + 2 < n) v |= d[i + 2];
        q[0] = B64[(v >> 18) & 63]; q[1] = B64[(v >> 12) & 63];
        q[2] = i + 1 < n ? B64[(v >> 6) & 63] : '=';
        q[3] = i + 2 < n ? B64[v & 63] : '=';
        sb_add(b, q, 4);
        if ((col += 4) >= 76) { sb_add(b, "\n", 1); col = 0; }
    }
    if (col) sb_add(b, "\n", 1);
}

static int b64v(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static int read_file(const char *path, unsigned char **d, size_t *n)
{
    FILE *f = fopen(path, "rb");
    sbuf b = { 0 };
    char buf[65536];
    size_t r;
    if (!f) return -1;
    while ((r = fread(buf, 1, sizeof buf, f)) > 0) sb_add(&b, buf, r);
    fclose(f);
    if (!b.p) { b.p = (char *)malloc(1); if (b.p) b.p[0] = 0; }
    *d = (unsigned char *)b.p;
    *n = b.n;
    return b.p ? 0 : -1;
}

/* embed = 1: ছবি ফাইলের ভেতরে (সেভ); 0: শুধু পথ (undo, autosave) */
static void project_write(sbuf *b, int embed)
{
    int i, j, used[MAX_IMG];
    memset(used, 0, sizeof used);
    sb_printf(b, "ROZCOMIC 2 %d\n", g_np);
    if (!embed && g_proj[0]) sb_printf(b, "N %s\n", g_proj);
    for (i = 0; i < g_np; i++)
        for (j = 0; j < g_pages[i].n; j++)
            if (g_pages[i].el[j].type == T_IMAGE && g_pages[i].el[j].img >= 0 && g_pages[i].el[j].img < g_nimg) used[g_pages[i].el[j].img] = 1;
    if (embed)
        for (i = 0; i < g_nimg; i++) {
            unsigned char *d;
            size_t n;
            const char *ext = strrchr(g_img[i].path, '.');
            if (!used[i] || read_file(g_img[i].path, &d, &n) < 0) { used[i] = 0; continue; }
            sb_printf(b, "IMG %d %s %lu\n", i, ext && strlen(ext) < 8 ? ext + 1 : "png", (unsigned long)n);
            b64_lines(b, d, n);
            sb_add(b, ".\n", 2);
            free(d);
            used[i] = 2;
        }
    for (i = 0; i < g_np; i++) {
        const page *pg = &g_pages[i];
        sb_printf(b, "P %d %d %08x %d\n", pg->w, pg->h, (unsigned)pg->bg, pg->n);
        for (j = 0; j < pg->n; j++) {
            const elem *e = &pg->el[j];
            sb_printf(b, "E %d %g %g %g %g %08x %08x %08x %08x %d %d %d %d %d %g %g %d %d %d %d %d\n", e->type, e->x, e->y,
                      e->w, e->h, (unsigned)e->fill, (unsigned)e->border, (unsigned)e->tcolor, (unsigned)e->ocolor, e->bw,
                      e->nofill, e->flipx, e->flipy, e->tsize, e->tx, e->ty, e->align, e->bold, e->outline, e->opacity, e->rot);
            if (e->img >= 0 && e->img < g_nimg) {
                if (embed && used[e->img] == 2) sb_printf(b, "I @%d\n", e->img);
                else sb_printf(b, "I %s\n", g_img[e->img].path);
            } else sb_printf(b, "I -\n");
            sb_printf(b, "F %s\n", e->font[0] ? e->font : "-");
            sb_printf(b, "T %s\n", e->text);
        }
    }
}

static int write_whole(const char *path, const char *d, size_t n)
{
    char tmp[600];
    FILE *f;
    int ok;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    f = fopen(tmp, "wb");
    if (!f) return -1;
    ok = fwrite(d, 1, n, f) == n;
    if (fclose(f) != 0) ok = 0;
    if (!ok) { unlink(tmp); return -1; }
    return rename(tmp, path) == 0 ? 0 : -1;
}

static int project_save(const char *path)
{
    sbuf b = { 0 };
    int r;
    project_write(&b, 1);
    r = b.p ? write_whole(path, b.p, b.n) : -1;
    free(b.p);
    return r;
}

static void project_clear(void)
{
    img_free_all();
    g_np = 0; g_cur = 0; g_sel = -1; g_drag = 0;
}

static void project_new(void)
{
    project_clear();
    page_init(&g_pages[0], 800, 1200);
    g_np = 1;
    g_proj[0] = '\0';
    g_dirty = 0;
    g_fit = 1;
}

/* ফাইলের ভেতরের ছবি → ~/.cache/rozcomic/img/<hash>.<ext> (পথ সবসময় বেঁচে থাকে) */
static int embedded_image(const unsigned char *d, size_t n, const char *ext)
{
    char dir[400], path[500];
    unsigned long hsh = 2166136261ul;
    size_t i;
    struct stat st;
    for (i = 0; i < n; i++) hsh = (hsh ^ d[i]) * 16777619ul;
    snprintf(dir, sizeof dir, "%s/.cache/rozcomic/img", home());
    mkdir_p(dir);
    snprintf(path, sizeof path, "%s/%08lx-%lu.%s", dir, hsh & 0xFFFFFFFFul, (unsigned long)n, ext);
    if (stat(path, &st) != 0 || (size_t)st.st_size != n) write_whole(path, (const char *)d, n);
    return img_get(path);
}

/* ফাইল/undo-র লেখা থেকে প্রজেক্ট; 0 = ঠিক, -2 = rozComic নয় */
static int project_parse(char *txt)
{
    char *line = txt, *next;
    int np = 0, ver = 0, pi = -1, ei = -1, map[256];
    int i;
    for (i = 0; i < 256; i++) map[i] = -1;
    next = strchr(line, '\n');
    if (next) *next++ = '\0';
    if (sscanf(line, "ROZCOMIC %d %d", &ver, &np) != 2 || np < 1 || np > MAX_PAGES) return -2;
    project_clear();
    for (line = next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = '\0';
        if (line[0] && line[strlen(line) - 1] == '\r') line[strlen(line) - 1] = '\0';
        if (!strncmp(line, "IMG ", 4)) {
            int idx = -1;
            char ext[12] = "png";
            unsigned long n = 0;
            unsigned char *d;
            size_t o = 0;
            unsigned v = 0;
            int bits = 0;
            sscanf(line + 4, "%d %11s %lu", &idx, ext, &n);
            d = (unsigned char *)malloc(n + 4);
            while (next && *next && strncmp(next, ".\n", 2) && strcmp(next, ".")) {     /* base64 লাইন */
                char *p = next;
                next = strchr(p, '\n');
                if (next) *next++ = '\0';
                for (; *p && d; p++) {
                    int c = b64v((unsigned char)*p);
                    if (c < 0) continue;
                    v = (v << 6) | (unsigned)c;
                    bits += 6;
                    if (bits >= 8) { bits -= 8; if (o < n) d[o++] = (unsigned char)(v >> bits); }
                }
            }
            if (next && *next == '.') { next = strchr(next, '\n'); if (next) next++; }
            if (d && idx >= 0 && idx < 256) map[idx] = embedded_image(d, o, ext);
            free(d);
        } else if (line[0] == 'N' && line[1] == ' ') {
            snprintf(g_proj, sizeof g_proj, "%s", line + 2);
        } else if (line[0] == 'P') {
            int w, h, n;
            unsigned bg;
            if (sscanf(line + 1, "%d %d %x %d", &w, &h, &bg, &n) == 4 && g_np < MAX_PAGES) {
                page_init(&g_pages[g_np], imax(MIN_PAGE, imin(MAX_PAGE, w)), imax(MIN_PAGE, imin(MAX_PAGE, h)));
                g_pages[g_np].bg = bg | 0xFF000000u;
                pi = g_np++;
                ei = -1;
            }
        } else if (line[0] == 'E' && pi >= 0) {
            page *pg = &g_pages[pi];
            ei = -1;
            if (pg->n < MAX_ELEM) {
                elem *e = &pg->el[pg->n];
                unsigned a, b2, c, oc;
                int k;
                elem_defaults(e, 0);
                if (ver >= 2)
                    k = sscanf(line + 1, "%d %f %f %f %f %x %x %x %x %d %d %d %d %d %f %f %d %d %d %d %d", &e->type, &e->x,
                               &e->y, &e->w, &e->h, &a, &b2, &c, &oc, &e->bw, &e->nofill, &e->flipx, &e->flipy, &e->tsize,
                               &e->tx, &e->ty, &e->align, &e->bold, &e->outline, &e->opacity, &e->rot) == 21;
                else {                              /* rozComic 1.0-র ফাইল */
                    k = sscanf(line + 1, "%d %f %f %f %f %x %x %x %d %d %d %d %d %f %f", &e->type, &e->x, &e->y, &e->w,
                               &e->h, &a, &b2, &c, &e->bw, &e->nofill, &e->flipx, &e->flipy, &e->tsize, &e->tx, &e->ty) == 15;
                    oc = 0xFFFFFF;
                }
                if (k) {
                    e->fill = a | 0xFF000000u; e->border = b2 | 0xFF000000u; e->tcolor = c | 0xFF000000u; e->ocolor = oc | 0xFF000000u;
                    if (e->type < 0 || e->type >= T_COUNT) e->type = T_RECT;
                    if (e->opacity <= 0 || e->opacity > 100) e->opacity = 100;
                    e->img = -1;
                    ei = pg->n++;
                }
            }
        } else if (line[0] == 'I' && pi >= 0 && ei >= 0 && strlen(line) >= 3) {
            const char *v = line + 2;
            if (v[0] == '@') { int k = atoi(v + 1); g_pages[pi].el[ei].img = k >= 0 && k < 256 ? map[k] : -1; }
            else if (strcmp(v, "-") != 0) g_pages[pi].el[ei].img = img_get(v);
        } else if (line[0] == 'F' && pi >= 0 && ei >= 0 && strlen(line) >= 3) {
            if (strcmp(line + 2, "-")) snprintf(g_pages[pi].el[ei].font, FONT_MAX, "%s", line + 2);
        } else if (line[0] == 'T' && pi >= 0 && ei >= 0) {
            snprintf(g_pages[pi].el[ei].text, TEXT_MAX, "%s", strlen(line) >= 2 ? line + 2 : "");
        }
    }
    if (g_np == 0) { page_init(&g_pages[0], 800, 1200); g_np = 1; }
    g_cur = 0; g_sel = -1;
    return 0;
}

static int project_load(const char *path)
{
    unsigned char *d;
    size_t n;
    int r;
    if (read_file(path, &d, &n) < 0) return -1;
    r = project_parse((char *)d);
    free(d);
    return r;
}

/* ====================================================================== */
/*  Undo / Redo (পুরো প্রজেক্টের লেখা — ছবি পথ দিয়ে)                       */
/* ====================================================================== */
static char *g_undo[MAX_UNDO], *g_redo[MAX_UNDO];
static int g_nundo, g_nredo;
static char g_undo_key[64];

static char *snapshot(void)
{
    sbuf b = { 0 };
    project_write(&b, 0);
    return b.p;
}

static void stack_push(char **st, int *n, char *s)
{
    if (!s) return;
    if (*n == MAX_UNDO) { free(st[0]); memmove(st, st + 1, sizeof(char *) * (MAX_UNDO - 1)); (*n)--; }
    st[(*n)++] = s;
}

/* বদলের আগে ডাকো। key একই থাকলে (একটানা টাইপ/স্লাইডার) একটাই ধাপ */
static void undo_mark(const char *key)
{
    int i;
    if (key && key[0] && !strcmp(key, g_undo_key)) return;
    snprintf(g_undo_key, sizeof g_undo_key, "%s", key ? key : "");
    stack_push(g_undo, &g_nundo, snapshot());
    for (i = 0; i < g_nredo; i++) free(g_redo[i]);
    g_nredo = 0;
}

static void undo_restore(char *snap)
{
    int cur = g_cur, sel = g_sel;
    char proj[512];
    snprintf(proj, sizeof proj, "%s", g_proj);
    project_parse(snap);
    snprintf(g_proj, sizeof g_proj, "%s", proj);
    g_cur = cur < g_np ? cur : g_np - 1;
    g_sel = sel < g_pages[g_cur].n ? sel : -1;        /* বাছাই থাকে (একই জায়গায় থাকলে) */
    g_dirty = 1;
    g_undo_key[0] = '\0';
}

static void do_undo(int redo)
{
    char **from = redo ? g_redo : g_undo, **to = redo ? g_undo : g_redo;
    int *nf = redo ? &g_nredo : &g_nundo, *nt = redo ? &g_nundo : &g_nredo;
    char *snap;
    if (*nf == 0) return;
    stack_push(to, nt, snapshot());
    snap = from[--(*nf)];
    undo_restore(snap);
    free(snap);
}

static void undo_clear(void)
{
    int i;
    for (i = 0; i < g_nundo; i++) free(g_undo[i]);
    for (i = 0; i < g_nredo; i++) free(g_redo[i]);
    g_nundo = g_nredo = 0;
    g_undo_key[0] = '\0';
}

/* ====================================================================== */
/*  autosave (~/.cache/rozcomic/autosave.rzc)                              */
/* ====================================================================== */
static long g_last_auto;

static void autosave_path(char *out, size_t size) { snprintf(out, size, "%s/.cache/rozcomic/autosave.rzc", home()); }

static void autosave(void)
{
    char path[400], dir[400];
    char *s = snapshot();
    snprintf(dir, sizeof dir, "%s/.cache/rozcomic", home());
    mkdir_p(dir);
    autosave_path(path, sizeof path);
    if (s) write_whole(path, s, strlen(s));
    free(s);
}

static void autosave_remove(void)
{
    char path[400];
    autosave_path(path, sizeof path);
    unlink(path);
}

/* ====================================================================== */
/*  element-এর কাজ                                                         */
/* ====================================================================== */
static double snapv(double v)
{
    if (!g_snap || g_gridsz <= 0) return v;
    return floor(v / g_gridsz + 0.5) * g_gridsz;
}

static int add_elem(page *pg, int type, double x, double y, double w, double h)
{
    elem *e;
    if (pg->n >= MAX_ELEM) return -1;
    e = &pg->el[pg->n];
    elem_defaults(e, type);
    e->x = (float)x; e->y = (float)y; e->w = (float)w; e->h = (float)h;
    e->tx = (float)(w * 0.3); e->ty = (float)(h * 1.3);
    if (type == T_BURST) { e->fill = GFX_RGB(255, 214, 0); e->tcolor = GFX_RGB(220, 20, 20); e->outline = 3; e->bold = 1; }
    if (is_line(type)) e->bw = 4;
    return pg->n++;
}

static int add_image_elem(page *pg, int img)
{
    elem *e;
    gfx_surface *s = g_img[img].s;
    double k = 1.0, mw = pg->w * 0.7, mh = pg->h * 0.7;
    if (pg->n >= MAX_ELEM) return -1;
    if (s->w > mw) k = mw / s->w;
    if (s->h * k > mh) k = mh / s->h;
    e = &pg->el[pg->n];
    elem_defaults(e, T_IMAGE);
    e->img = img;
    e->w = (float)(s->w * k); e->h = (float)(s->h * k);
    e->x = (pg->w - e->w) / 2; e->y = (pg->h - e->h) / 2;
    return pg->n++;
}

static void delete_elem(page *pg, int i)
{
    if (i < 0 || i >= pg->n) return;
    memmove(&pg->el[i], &pg->el[i + 1], (size_t)(pg->n - i - 1) * sizeof(elem));
    pg->n--;
}

/* (px,py) কি shape-এর ভেতরে (আকার মেনে — শুধু চারকোনা বাক্স নয়) */
static int elem_contains(const elem *e, double px, double py)
{
    double lx = px - e->x, ly = py - e->y, w = e->w, h = e->h;
    double slack = 4.0 / (g_zoom > 0.05f ? g_zoom : 0.05f);
    if (is_line(e->type)) {
        double x0 = e->flipx ? w : 0, y0 = 0, x1 = e->flipx ? 0 : w, y1 = h, dx = x1 - x0, dy = y1 - y0;
        double t = dx * dx + dy * dy > 0 ? ((lx - x0) * dx + (ly - y0) * dy) / (dx * dx + dy * dy) : 0, qx, qy;
        if (t < 0) t = 0;
        if (t > 1) t = 1;
        qx = x0 + t * dx - lx; qy = y0 + t * dy - ly;
        return sqrt(qx * qx + qy * qy) <= e->bw / 2.0 + slack + 2;
    }
    if (lx < -slack || ly < -slack || lx > w + slack || ly > h + slack) return 0;
    if (e->type == T_ELLIPSE || e->type == T_DIALOGUE || e->type == T_THOUGHT || e->type == T_BURST) {
        double a = (lx - w / 2) / (w / 2 + slack), b = (ly - h / 2) / (h / 2 + slack);
        return a * a + b * b <= 1.0;
    }
    if (e->type == T_TRI) {
        double ty = e->flipy ? h - ly : ly, half = w / 2 * (ty / (h > 0 ? h : 1));
        return ty >= -slack && fabs(lx - w / 2) <= half + slack;
    }
    return 1;
}

static int hit_elem(const page *pg, double px, double py)
{
    int i;
    for (i = pg->n - 1; i >= 0; i--)
        if (elem_contains(&pg->el[i], px, py)) return i;
    return -1;
}

static void handle_pos(const elem *e, int h, int ox, int oy, float z, int *hx, int *hy)
{
    double x0 = ox + e->x * z, y0 = oy + e->y * z, x1 = x0 + e->w * z, y1 = y0 + e->h * z;
    double xm = (x0 + x1) / 2, ym = (y0 + y1) / 2, px = x0, py = y0;
    switch (h) {
    case 0: px = x0; py = y0; break;
    case 1: px = xm; py = y0; break;
    case 2: px = x1; py = y0; break;
    case 3: px = x1; py = ym; break;
    case 4: px = x1; py = y1; break;
    case 5: px = xm; py = y1; break;
    case 6: px = x0; py = y1; break;
    default: px = x0; py = ym; break;
    }
    *hx = (int)floor(px + 0.5); *hy = (int)floor(py + 0.5);
}

static void do_resize(elem *e, int h, double px, double py, const elem *o, int keep_aspect)
{
    double l = o->x, t = o->y, r = o->x + o->w, b = o->y + o->h, MINV = 8.0;
    int L = (h == 0 || h == 6 || h == 7), R = (h == 2 || h == 3 || h == 4);
    int T = (h == 0 || h == 1 || h == 2), B = (h == 4 || h == 5 || h == 6);
    px = snapv(px); py = snapv(py);
    if (L) l = px;
    if (R) r = px;
    if (T) t = py;
    if (B) b = py;
    if (L && l > r - MINV) l = r - MINV;
    if (R && r < l + MINV) r = l + MINV;
    if (T && t > b - MINV) t = b - MINV;
    if (B && b < t + MINV) b = t + MINV;
    if (keep_aspect && (h == 0 || h == 2 || h == 4 || h == 6) && o->w > 0) {
        double ar = o->h / o->w, nw = r - l, nh = nw * ar;
        if (T) t = b - nh; else b = t + nh;
    }
    /* লেজের ডগা shape-এর সাথে সমানুপাতে */
    if (o->w > 0 && o->h > 0) { e->tx = (float)(o->tx * (r - l) / o->w); e->ty = (float)(o->ty * (b - t) / o->h); }
    e->x = (float)l; e->y = (float)t; e->w = (float)(r - l); e->h = (float)(b - t);
}

static void tail_tip_page(const elem *e, double *px, double *py)
{
    *px = e->x + (e->flipx ? e->w - e->tx : e->tx);
    *py = e->y + (e->flipy ? e->h - e->ty : e->ty);
}

/* ---------- প্যানেল লেআউট ---------- */
static void panel_layout(page *pg, int kind)
{
    /* প্রতি লেআউট: সারিগুলোর আনুপাতিক উচ্চতা আর প্রতি সারিতে কয়টা প্যানেল */
    static const struct { int rows; float rh[4]; int cols[4]; } L[] = {
        { 1, { 1 }, { 1 } },                          /* ১ প্যানেল */
        { 2, { 1, 1 }, { 1, 1 } },                    /* ২ সারি */
        { 3, { 1, 1, 1 }, { 1, 1, 1 } },              /* ৩ সারি */
        { 1, { 1 }, { 2 } },                          /* ২ কলাম */
        { 2, { 1, 1 }, { 2, 2 } },                    /* ২×২ */
        { 3, { 1, 1, 1 }, { 2, 2, 2 } },              /* ৩×২ */
        { 3, { 1.3f, 1, 1 }, { 1, 2, 2 } },           /* মাঙ্গা ৫: বড় ওপরে */
        { 2, { 1.4f, 1 }, { 1, 3 } },                 /* বড় ওপরে + নিচে ৩ */
        { 3, { 1, 1.2f, 1 }, { 2, 1, 2 } },           /* ২-১-২ */
    };
    double m = (pg->w < pg->h ? pg->w : pg->h) * 0.04, gut = m * 0.5, total = 0, y;
    int r, c, bw = imax(2, (int)(m * 0.12));
    if (kind < 0 || kind >= NITEMS(L)) return;
    for (r = 0; r < L[kind].rows; r++) total += L[kind].rh[r];
    y = m;
    for (r = 0; r < L[kind].rows; r++) {
        double hh = (pg->h - 2 * m - gut * (L[kind].rows - 1)) * L[kind].rh[r] / total;
        int nc = L[kind].cols[r];
        double ww = (pg->w - 2 * m - gut * (nc - 1)) / nc;
        for (c = 0; c < nc; c++) {
            int k = add_elem(pg, T_RECT, m + c * (ww + gut), y, ww, hh);
            if (k < 0) return;
            pg->el[k].nofill = 1;
            pg->el[k].bw = bw;
        }
        y += hh + gut;
    }
}

/* ====================================================================== */
/*  রঙের picker                                                            */
/* ====================================================================== */
static double g_h = 0, g_sat = 1, g_val = 1;
static int g_pdrag;
static const unsigned PAL[24] = {
    0x000000, 0xFFFFFF, 0x808080, 0xC0C0C0, 0xFF0000, 0xFF8000, 0xFFFF00, 0x80FF00, 0x00C000, 0x00FFFF, 0x0080FF, 0x0000FF,
    0x8000FF, 0xFF00FF, 0xFF80C0, 0x804000, 0xFFE0BD, 0xF1C27D, 0xC68642, 0x8D5524, 0x1A237E, 0xB71C1C, 0xFFF9C4, 0x263238 };
#define PICKER_H 206

static int color_picker(ui_ctx *u, int x, int y, int w, uint32_t *col)
{
    gfx_surface *s = u->s;
    const struct ui_theme *t = ui_theme_get();
    int changed = 0, i, svh = 56, hy = y + svh + 4, pay = hy + 12 + 6, sy2 = pay + 40 + 4, r, g, b, ch2 = 0;
    char txt[32];
    int cw = w / 12;

    if (!g_pdrag) rgb_hsv(*col, &g_h, &g_sat, &g_val);
    for (i = 0; i < w; i++) gfx_gradient_v(s, x + i, y, 1, svh, hsv_rgb(g_h, i / (double)(w - 1), 1.0), GFX_BLACK);
    gfx_rect(s, x - 1, y - 1, w + 2, svh + 2, GFX_GRAY);
    for (i = 0; i < w; i++) gfx_vline(s, x + i, hy, 12, hsv_rgb(i * 360.0 / (w - 1), 1.0, 1.0));
    gfx_rect(s, x - 1, hy - 1, w + 2, 14, GFX_GRAY);

    if (u->pressed) {
        if (ui_hover(u, x, y, w, svh)) g_pdrag = 1;
        else if (ui_hover(u, x, hy, w, 12)) g_pdrag = 2;
    }
    if (!(u->buttons & GFX_BUTTON_LEFT)) g_pdrag = 0;
    if (g_pdrag == 1) {
        int mx = u->mx - x, my = u->my - y;
        if (mx < 0) mx = 0;
        if (mx > w - 1) mx = w - 1;
        if (my < 0) my = 0;
        if (my > svh - 1) my = svh - 1;
        g_sat = mx / (double)(w - 1);
        g_val = 1.0 - my / (double)(svh - 1);
        *col = hsv_rgb(g_h, g_sat, g_val);
        changed = 1;
    } else if (g_pdrag == 2) {
        int mx = u->mx - x;
        if (mx < 0) mx = 0;
        if (mx > w - 1) mx = w - 1;
        g_h = mx * 360.0 / (w - 1);
        *col = hsv_rgb(g_h, g_sat, g_val);
        changed = 1;
    }
    {
        int mxp = x + (int)(g_sat * (w - 1)), myp = y + (int)((1.0 - g_val) * (svh - 1));
        gfx_circle(s, mxp, myp, 5, GFX_BLACK);
        gfx_circle(s, mxp, myp, 4, GFX_WHITE);
        gfx_rect(s, x + (int)(g_h / 360.0 * (w - 1)) - 2, hy - 1, 5, 14, GFX_WHITE);
    }
    for (i = 0; i < 24; i++) {
        int px = x + (i % 12) * cw, py = pay + (i / 12) * 20;
        gfx_fill_rect(s, px, py, cw - 2, 18, opaque(PAL[i]));
        gfx_rect(s, px, py, cw - 2, 18, GFX_GRAY);
        if (ui_clicked(u, px, py, cw - 2, 18)) { *col = opaque(PAL[i]); changed = 1; }
    }
    r = (int)GFX_R(*col); g = (int)GFX_G(*col); b = (int)GFX_B(*col);
    ui_label(s, x, sy2 + 2, "R", t->text);
    if (ui_do_slider(u, x + 16, sy2, w - 16 - 40, &r, 0, 255)) ch2 = 1;
    snprintf(txt, sizeof txt, "%3d", r); ui_label(s, x + w - 32, sy2 + 2, txt, t->text_dim);
    ui_label(s, x, sy2 + 22, "G", t->text);
    if (ui_do_slider(u, x + 16, sy2 + 20, w - 16 - 40, &g, 0, 255)) ch2 = 1;
    snprintf(txt, sizeof txt, "%3d", g); ui_label(s, x + w - 32, sy2 + 22, txt, t->text_dim);
    ui_label(s, x, sy2 + 42, "B", t->text);
    if (ui_do_slider(u, x + 16, sy2 + 40, w - 16 - 40, &b, 0, 255)) ch2 = 1;
    snprintf(txt, sizeof txt, "%3d", b); ui_label(s, x + w - 32, sy2 + 42, txt, t->text_dim);
    if (ch2) { *col = GFX_RGB(r, g, b); changed = 1; }

    gfx_fill_rect(s, x, sy2 + 62, 44, 20, opaque(*col));
    gfx_rect(s, x, sy2 + 62, 44, 20, GFX_GRAY);
    snprintf(txt, sizeof txt, "#%02X%02X%02X", (unsigned)GFX_R(*col), (unsigned)GFX_G(*col), (unsigned)GFX_B(*col));
    ui_label(s, x + 54, sy2 + 64, txt, t->text);
    if (ui_do_button(u, x + w - 70, sy2 + 60, 70, 22, "#hex...")) {
        char hb[16];
        unsigned v;
        snprintf(hb, sizeof hb, "%02X%02X%02X", (unsigned)GFX_R(*col), (unsigned)GFX_G(*col), (unsigned)GFX_B(*col));
        if (ui_inputbox("Colour", "Colour as hex (RRGGBB):", hb, sizeof hb) && sscanf(hb[0] == '#' ? hb + 1 : hb, "%x", &v) == 1) {
            *col = opaque(v & 0xFFFFFF);
            changed = 1;
        }
    }
    return changed;
}

/* ====================================================================== */
/*  ডায়ালগ / export / import                                              */
/* ====================================================================== */
static int confirm_discard(void)
{
    if (!g_dirty) return 1;
    return ui_msgbox("Unsaved changes", "Discard the unsaved changes?", UI_MB_YESNO | UI_MB_QUESTION) == UI_YES;
}

static void set_page_size(page *pg, int w, int h)
{
    pg->w = imax(MIN_PAGE, imin(MAX_PAGE, w));
    pg->h = imax(MIN_PAGE, imin(MAX_PAGE, h));
    g_dirty = 1;
    g_fit = 1;
}

static void do_import(page *pg, double at_x, double at_y, int use_pos)
{
    char path[512];
    int idx, e;
    snprintf(path, sizeof path, "%s", g_dir);
    if (!ui_filedlg("Import image (PNG, JPG, BMP, GIF)", path, sizeof path, 0)) return;
    remember_dir(path);
    idx = img_get(path);
    if (idx < 0) {
        const char *er = gfx_image_error();
        ui_msgbox("Import failed", er ? er : "Cannot open this image (or too many images).", UI_MB_OK | UI_MB_ERROR);
        return;
    }
    undo_mark(NULL);
    e = add_image_elem(pg, idx);
    if (e < 0) { ui_msgbox("Page full", "Too many objects on this page.", UI_MB_OK | UI_MB_WARN); return; }
    if (use_pos) { pg->el[e].x = (float)(at_x - pg->el[e].w / 2); pg->el[e].y = (float)(at_y - pg->el[e].h / 2); }
    g_sel = e;
    g_tool = TL_SELECT;
    g_dirty = 1;
}

/* fmt: 0 png, 1 jpg, 2 bmp */
static int export_page(const page *pg, const char *path, int fmt, float scale, int q)
{
    gfx_surface *s = render_page(pg, scale);
    int r;
    if (!s) return -1;
    if (fmt == 0) r = gfx_save_png(s, path);
    else if (fmt == 1) r = gfx_save_jpg(s, path, q);
    else r = gfx_save_bmp(s, path);
    gfx_surface_free(s);
    return r;
}

/* quality 0 = lossless */
static int write_pdf(const char *path, float scale, int quality)
{
    const char *nm = g_proj[0] ? strrchr(g_proj, '/') : NULL;
    char title[300];
    gfx_pdf *p;
    int i, ok = 1;
    snprintf(title, sizeof title, "%s", nm ? nm + 1 : "rozComic");
    if (has_ext(title, ".rzc")) title[strlen(title) - 4] = '\0';
    p = gfx_pdf_open(path, title);
    if (!p) return -1;
    for (i = 0; i < g_np && ok; i++) {
        gfx_surface *s = render_page(&g_pages[i], scale);
        if (!s || gfx_pdf_add_page(p, s, g_pages[i].w * 0.75, g_pages[i].h * 0.75, quality) < 0) ok = 0;
        if (s) gfx_surface_free(s);
    }
    if (gfx_pdf_close(p) < 0) ok = 0;
    return ok ? 0 : -1;
}

static const char *const FMT_EXT[3] = { ".png", ".jpg", ".bmp" };
static const char *const FMT_NAME[3] = { "PNG", "JPG", "BMP" };

static float exp_scale(void) { return g_scale2 ? 2.0f : 1.0f; }

static int ask_quality(void)
{
    char b[16];
    snprintf(b, sizeof b, "%d", g_jpgq);
    if (!ui_inputbox("JPG quality", "Quality 10-100 (90 = sharp lines, 75 = small file):", b, sizeof b)) return 0;
    g_jpgq = imax(10, imin(100, atoi(b)));
    return 1;
}

static void export_images(int all, int fmt)
{
    char path[512], title[64];
    if (fmt == 1 && !ask_quality()) return;
    snprintf(title, sizeof title, "Export as %s", FMT_NAME[fmt]);
    snprintf(path, sizeof path, "%s/comic%s", g_dir, FMT_EXT[fmt]);
    if (!ui_filedlg(title, path, sizeof path, 1)) return;
    remember_dir(path);
    ensure_ext(path, sizeof path, FMT_EXT[fmt]);
    if (!all) {
        if (export_page(&g_pages[g_cur], path, fmt, exp_scale(), g_jpgq) == 0) {
            char m[600];
            snprintf(m, sizeof m, "Saved:\n%s", path);
            ui_msgbox("Export", m, UI_MB_OK | UI_MB_INFO);
        } else
            ui_msgbox("Export", "Could not save the file.", UI_MB_OK | UI_MB_ERROR);
    } else {
        char base[512], out[560], m[600];
        int i, bad = 0;
        size_t n = strlen(path), el = strlen(FMT_EXT[fmt]);
        snprintf(base, sizeof base, "%s", path);
        if (n > el) base[n - el] = '\0';
        for (i = 0; i < g_np; i++) {
            snprintf(out, sizeof out, "%s-%03d%s", base, i + 1, FMT_EXT[fmt]);
            if (export_page(&g_pages[i], out, fmt, exp_scale(), g_jpgq) != 0) bad++;
        }
        if (bad) snprintf(m, sizeof m, "%d of %d pages could not be saved.", bad, g_np);
        else snprintf(m, sizeof m, "Saved %d pages:\n%s-001%s ...", g_np, base, FMT_EXT[fmt]);
        ui_msgbox("Export", m, bad ? (UI_MB_OK | UI_MB_ERROR) : (UI_MB_OK | UI_MB_INFO));
    }
}

static void export_pdf(int jpeg)
{
    char path[512];
    if (jpeg && !ask_quality()) return;
    snprintf(path, sizeof path, "%s/comic.pdf", g_dir);
    if (!ui_filedlg("Export all pages as PDF", path, sizeof path, 1)) return;
    remember_dir(path);
    ensure_ext(path, sizeof path, ".pdf");
    if (write_pdf(path, exp_scale(), jpeg ? g_jpgq : 0) == 0) {
        char m[600];
        snprintf(m, sizeof m, "Saved %d page(s):\n%s", g_np, path);
        ui_msgbox("PDF", m, UI_MB_OK | UI_MB_INFO);
    } else
        ui_msgbox("PDF", "Could not write the PDF file.", UI_MB_OK | UI_MB_ERROR);
}

static void do_save_as(void)
{
    char path[512];
    if (g_proj[0]) snprintf(path, sizeof path, "%s", g_proj);
    else snprintf(path, sizeof path, "%s/comic.rzc", g_dir);
    if (!ui_filedlg("Save project", path, sizeof path, 1)) return;
    remember_dir(path);
    ensure_ext(path, sizeof path, ".rzc");
    if (project_save(path) == 0) { snprintf(g_proj, sizeof g_proj, "%s", path); g_dirty = 0; autosave_remove(); }
    else ui_msgbox("Save", "Could not save the project.", UI_MB_OK | UI_MB_ERROR);
}

static void edit_text(elem *e)
{
    char tmp[TEXT_MAX];
    if (!e || !has_text(e->type)) return;
    snprintf(tmp, sizeof tmp, "%s", e->text);
    if (ui_inputbox("Text", "Text inside the shape (| = new line, Ctrl+Space = Bangla):", tmp, sizeof tmp)) {
        undo_mark(NULL);
        snprintf(e->text, TEXT_MAX, "%s", tmp);
        g_dirty = 1;
    }
}

static void page_size_menu(ui_ctx *u, int all)
{
    static const struct ui_menuitem items[] = {
        { "A4 portrait (794 x 1123)", NULL, 1 },
        { "A5 portrait (559 x 794)", NULL, 7 },
        { "US comic (1050 x 1600)", NULL, 2 },
        { "Manga B5 (1000 x 1414)", NULL, 3 },
        { "Square (1000 x 1000)", NULL, 4 },
        { "Landscape 16:9 (1280 x 720)", NULL, 5 },
        { "Webtoon strip (800 x 4000)", NULL, 8 },
        { "-", NULL, 0 },
        { "Custom...", NULL, 6 },
    };
    int r = ui_popup_menu(items, NITEMS(items), u->mx, u->my), w = 0, h = 0, i;
    page *pg = &g_pages[g_cur];
    if (r == 1) { w = 794; h = 1123; }
    else if (r == 7) { w = 559; h = 794; }
    else if (r == 2) { w = 1050; h = 1600; }
    else if (r == 3) { w = 1000; h = 1414; }
    else if (r == 4) { w = 1000; h = 1000; }
    else if (r == 5) { w = 1280; h = 720; }
    else if (r == 8) { w = 800; h = 4000; }
    else if (r == 6) {
        char buf[64];
        snprintf(buf, sizeof buf, "%d x %d", pg->w, pg->h);
        if (ui_inputbox("Page size", "Width x Height in pixels (100 - 6000):", buf, sizeof buf)) {
            for (i = 0; buf[i]; i++) if (!isdigit((unsigned char)buf[i])) buf[i] = ' ';
            if (sscanf(buf, "%d %d", &w, &h) != 2) { w = h = 0; ui_msgbox("Page size", "Please type two numbers.", UI_MB_OK | UI_MB_WARN); }
        }
    }
    if (w > 0 && h > 0) {
        undo_mark(NULL);
        if (all) for (i = 0; i < g_np; i++) set_page_size(&g_pages[i], w, h);
        else set_page_size(pg, w, h);
    }
}

static void layout_menu(ui_ctx *u)
{
    static const struct ui_menuitem items[] = {
        { "1 panel", NULL, 1 }, { "2 rows", NULL, 2 }, { "3 rows", NULL, 3 }, { "2 columns", NULL, 4 },
        { "2 x 2 grid", NULL, 5 }, { "3 x 2 grid", NULL, 6 }, { "Manga: big top + 4", NULL, 7 },
        { "Big top + 3 below", NULL, 8 }, { "2 - 1 - 2", NULL, 9 }
    };
    int r = ui_popup_menu(items, NITEMS(items), u->mx, u->my);
    if (r > 0) {
        undo_mark(NULL);
        panel_layout(&g_pages[g_cur], r - 1);
        g_dirty = 1;
        g_sel = -1;
    }
}

static void font_menu(ui_ctx *u, elem *e)
{
    static struct ui_menuitem items[42];
    static char labels[42][64];
    int n = 0, i, r;
    if (g_nfonts < 0) fonts_scan();
    items[n].label = "System font (default)"; items[n].shortcut = NULL; items[n].id = 1; n++;
    items[n].label = "-"; items[n].shortcut = NULL; items[n].id = 0; n++;
    for (i = 0; i < g_nfonts && n < 42; i++) {
        font_label(g_fontnames[i], labels[n], sizeof labels[n]);
        items[n].label = labels[n]; items[n].shortcut = NULL; items[n].id = 100 + i; n++;
    }
    r = ui_popup_menu(items, n, u->mx, u->my);
    if (r == 1) { undo_mark(NULL); e->font[0] = '\0'; g_dirty = 1; }
    else if (r >= 100) { undo_mark(NULL); snprintf(e->font, FONT_MAX, "%s", g_fontnames[r - 100]); g_dirty = 1; }
}

static void show_help(void)
{
    const char *a[] = { "help", "rozcomic", NULL };
    if (ui_launch(a, NULL) < 0)
        ui_msgbox("rozComic - Help",
            "TOOLS (left): pick a shape, then drag on the page (a click = default size).\n"
            "Select tool: click to pick, drag to move, 8 handles to resize (images keep their\n"
            "shape; Shift = stretch). Orange dot of a Speech/Thought bubble = its tail.\n"
            "Double-click or F2: text. | = new line. Ctrl+Space = Bangla typing.\n"
            "Panels: a ready layout of frames. Grid/Snap: View menu.\n\n"
            "KEYS: Ctrl+Z/Y undo/redo, Ctrl+C/X/V copy/cut/paste, Ctrl+D duplicate, Del,\n"
            "arrows nudge (Shift = 10px), Esc deselect, PgUp/PgDn page.\n"
            "EXPORT: File menu (PNG/JPG/BMP per page, PDF of all pages; 2x for print).",
            UI_MB_OK | UI_MB_INFO);
}

/* ====================================================================== */
/*  মেনু                                                                   */
/* ====================================================================== */
enum {
    A_NEW = 1, A_OPEN, A_SAVE, A_SAVEAS, A_EXP_PNG, A_EXP_JPG, A_EXP_BMP, A_ALL_PNG, A_ALL_JPG, A_ALL_BMP,
    A_PDF_JPG, A_PDF_RAW, A_QUIT,
    A_DUP, A_DEL, A_FRONT, A_BACK, A_FLIPX, A_FLIPY, A_EDITTEXT,
    A_PADD, A_PDUP, A_PDEL, A_PSIZE, A_PSIZEALL, A_IMPORT, A_PPREV, A_PNEXT, A_PUP, A_PDOWN,
    A_ZIN, A_ZOUT, A_FIT, A_100, A_HELP, A_ABOUT,
    A_UNDO, A_REDO, A_COPY, A_CUT, A_PASTE, A_FWD, A_BWD, A_CENTER_H, A_CENTER_V, A_ROT, A_LAYOUT,
    A_GRID, A_SNAP, A_SCALE2, A_FONT
};

static struct ui_menuitem file_items[] = {
    { "New project", "Ctrl+N", A_NEW }, { "Open project...", "Ctrl+O", A_OPEN },
    { "Save project", "Ctrl+S", A_SAVE }, { "Save project as...", NULL, A_SAVEAS }, { "-", NULL, 0 },
    { "Export page as PNG...", "Ctrl+E", A_EXP_PNG }, { "Export page as JPG...", NULL, A_EXP_JPG },
    { "Export page as BMP...", NULL, A_EXP_BMP }, { "-", NULL, 0 },
    { "Export all pages as PNG files", NULL, A_ALL_PNG }, { "Export all pages as JPG files", NULL, A_ALL_JPG },
    { "Export all pages as BMP files", NULL, A_ALL_BMP }, { "-", NULL, 0 },
    { "Export all pages as PDF (small)", "Ctrl+P", A_PDF_JPG }, { "Export all pages as PDF (lossless)", NULL, A_PDF_RAW },
    { "[ ] Export at 2x size (print)", NULL, A_SCALE2 },
    { "-", NULL, 0 }, { "Quit", "Ctrl+Q", A_QUIT }
};
static const struct ui_menuitem edit_items[] = {
    { "Undo  (Ctrl+Z)", NULL, A_UNDO }, { "Redo  (Ctrl+Y)", NULL, A_REDO }, { "-", NULL, 0 },
    { "Cut  (Ctrl+X)", NULL, A_CUT }, { "Copy  (Ctrl+C)", NULL, A_COPY }, { "Paste  (Ctrl+V)", NULL, A_PASTE },
    { "Duplicate", "Ctrl+D", A_DUP }, { "Delete  (Del)", NULL, A_DEL }, { "-", NULL, 0 },
    { "Edit text...", "F2", A_EDITTEXT }, { "Font...", NULL, A_FONT }, { "-", NULL, 0 },
    { "Bring to front", NULL, A_FRONT }, { "Bring forward", NULL, A_FWD }, { "Send backward", NULL, A_BWD },
    { "Send to back", NULL, A_BACK }, { "-", NULL, 0 },
    { "Flip horizontally", NULL, A_FLIPX }, { "Flip vertically", NULL, A_FLIPY }, { "Rotate image 90", "F3", A_ROT },
    { "-", NULL, 0 }, { "Centre on page (across)", NULL, A_CENTER_H }, { "Centre on page (up-down)", NULL, A_CENTER_V }
};
static const struct ui_menuitem page_items[] = {
    { "Add page", NULL, A_PADD }, { "Duplicate page", NULL, A_PDUP }, { "Delete page", NULL, A_PDEL }, { "-", NULL, 0 },
    { "Move page up", NULL, A_PUP }, { "Move page down", NULL, A_PDOWN }, { "-", NULL, 0 },
    { "Page size...", NULL, A_PSIZE }, { "Make all pages this size", NULL, A_PSIZEALL },
    { "Panel layout...", "Ctrl+L", A_LAYOUT }, { "-", NULL, 0 },
    { "Import image...", "Ctrl+G", A_IMPORT }, { "-", NULL, 0 },
    { "Previous page  (PgUp)", NULL, A_PPREV }, { "Next page  (PgDn)", NULL, A_PNEXT }
};
static struct ui_menuitem view_items[] = {
    { "Zoom in", NULL, A_ZIN }, { "Zoom out", NULL, A_ZOUT }, { "Fit page", NULL, A_FIT }, { "Actual size (100%)", NULL, A_100 },
    { "-", NULL, 0 }, { "[ ] Show grid", NULL, A_GRID }, { "[ ] Snap to grid", NULL, A_SNAP }
};
static const struct ui_menuitem help_items[] = { { "Help", "F1", A_HELP }, { "About", NULL, A_ABOUT } };
static const struct ui_menu menus[] = {
    { "File", file_items, NITEMS(file_items) }, { "Edit", edit_items, NITEMS(edit_items) },
    { "Page", page_items, NITEMS(page_items) }, { "View", view_items, NITEMS(view_items) },
    { "Help", help_items, NITEMS(help_items) }
};

static void menu_checks(void)
{
    file_items[15].label = g_scale2 ? "[x] Export at 2x size (print)" : "[ ] Export at 2x size (print)";
    view_items[5].label = g_grid ? "[x] Show grid" : "[ ] Show grid";
    view_items[6].label = g_snap ? "[x] Snap to grid" : "[ ] Snap to grid";
}

static void do_action(ui_ctx *u, int act)
{
    page *pg = &g_pages[g_cur];
    elem *se = (g_sel >= 0 && g_sel < pg->n) ? &pg->el[g_sel] : NULL;
    char path[512];
    int r;

    switch (act) {
    case A_NEW:
        if (confirm_discard()) { project_new(); undo_clear(); autosave_remove(); }
        break;
    case A_OPEN:
        if (!confirm_discard()) break;
        snprintf(path, sizeof path, "%s", g_dir);
        if (ui_filedlg("Open project", path, sizeof path, 0)) {
            remember_dir(path);
            r = project_load(path);
            if (r == 0) { snprintf(g_proj, sizeof g_proj, "%s", path); g_dirty = 0; g_fit = 1; undo_clear(); }
            else {
                ui_msgbox("Open", r == -1 ? "Cannot open the file." : "This is not a rozComic project.", UI_MB_OK | UI_MB_ERROR);
                if (g_np == 0) project_new();
            }
        }
        break;
    case A_SAVE:
        if (!g_proj[0]) { do_save_as(); break; }
        if (project_save(g_proj) == 0) { g_dirty = 0; autosave_remove(); }
        else ui_msgbox("Save", "Could not save the project.", UI_MB_OK | UI_MB_ERROR);
        break;
    case A_SAVEAS: do_save_as(); break;
    case A_EXP_PNG: export_images(0, 0); break;
    case A_EXP_JPG: export_images(0, 1); break;
    case A_EXP_BMP: export_images(0, 2); break;
    case A_ALL_PNG: export_images(1, 0); break;
    case A_ALL_JPG: export_images(1, 1); break;
    case A_ALL_BMP: export_images(1, 2); break;
    case A_PDF_JPG: export_pdf(1); break;
    case A_PDF_RAW: export_pdf(0); break;
    case A_SCALE2: g_scale2 = !g_scale2; break;
    case A_QUIT: u->closing = 1; break;

    case A_UNDO: do_undo(0); break;
    case A_REDO: do_undo(1); break;
    case A_COPY: case A_CUT:
        if (se) {
            g_clip = *se;
            g_has_clip = 1;
            if (act == A_CUT) { undo_mark(NULL); delete_elem(pg, g_sel); g_sel = -1; g_dirty = 1; }
        }
        break;
    case A_PASTE:
        if (g_has_clip && pg->n < MAX_ELEM) {
            undo_mark(NULL);
            pg->el[pg->n] = g_clip;
            pg->el[pg->n].x += 20; pg->el[pg->n].y += 20;
            g_clip.x += 20; g_clip.y += 20;
            g_sel = pg->n++;
            g_dirty = 1;
        }
        break;
    case A_DUP:
        if (se && pg->n < MAX_ELEM) {
            undo_mark(NULL);
            pg->el[pg->n] = *se;
            pg->el[pg->n].x += 20; pg->el[pg->n].y += 20;
            g_sel = pg->n++;
            g_dirty = 1;
        }
        break;
    case A_DEL:
        if (se) { undo_mark(NULL); delete_elem(pg, g_sel); g_sel = -1; g_dirty = 1; }
        break;
    case A_FRONT:
        if (se && g_sel < pg->n - 1) {
            elem tmp = *se;
            undo_mark(NULL);
            memmove(&pg->el[g_sel], &pg->el[g_sel + 1], (size_t)(pg->n - g_sel - 1) * sizeof(elem));
            pg->el[pg->n - 1] = tmp;
            g_sel = pg->n - 1; g_dirty = 1;
        }
        break;
    case A_BACK:
        if (se && g_sel > 0) {
            elem tmp = *se;
            undo_mark(NULL);
            memmove(&pg->el[1], &pg->el[0], (size_t)g_sel * sizeof(elem));
            pg->el[0] = tmp;
            g_sel = 0; g_dirty = 1;
        }
        break;
    case A_FWD:
        if (se && g_sel < pg->n - 1) {
            elem tmp = *se;
            undo_mark(NULL);
            pg->el[g_sel] = pg->el[g_sel + 1]; pg->el[g_sel + 1] = tmp; g_sel++; g_dirty = 1;
        }
        break;
    case A_BWD:
        if (se && g_sel > 0) {
            elem tmp = *se;
            undo_mark(NULL);
            pg->el[g_sel] = pg->el[g_sel - 1]; pg->el[g_sel - 1] = tmp; g_sel--; g_dirty = 1;
        }
        break;
    case A_FLIPX: if (se) { undo_mark(NULL); se->flipx = !se->flipx; g_dirty = 1; } break;
    case A_FLIPY: if (se) { undo_mark(NULL); se->flipy = !se->flipy; g_dirty = 1; } break;
    case A_ROT:
        if (se && se->type == T_IMAGE) {
            float cx = se->x + se->w / 2, cy = se->y + se->h / 2, t = se->w;
            undo_mark(NULL);
            se->rot = (se->rot + 1) & 3;
            se->w = se->h; se->h = t;
            se->x = cx - se->w / 2; se->y = cy - se->h / 2;
            g_dirty = 1;
        }
        break;
    case A_CENTER_H: if (se) { undo_mark(NULL); se->x = (pg->w - se->w) / 2; g_dirty = 1; } break;
    case A_CENTER_V: if (se) { undo_mark(NULL); se->y = (pg->h - se->h) / 2; g_dirty = 1; } break;
    case A_EDITTEXT: edit_text(se); break;
    case A_FONT: if (se && has_text(se->type)) font_menu(u, se); break;
    case A_LAYOUT: layout_menu(u); break;

    case A_PADD:
        if (g_np < MAX_PAGES) {
            int w = pg->w, h = pg->h;
            uint32_t bg = pg->bg;
            undo_mark(NULL);
            memmove(&g_pages[g_cur + 2], &g_pages[g_cur + 1], (size_t)(g_np - g_cur - 1) * sizeof(page));
            page_init(&g_pages[g_cur + 1], w, h);
            g_pages[g_cur + 1].bg = bg;
            g_np++; g_cur++; g_sel = -1; g_dirty = 1; g_fit = 1;
        } else ui_msgbox("Pages", "Too many pages.", UI_MB_OK | UI_MB_WARN);
        break;
    case A_PDUP:
        if (g_np < MAX_PAGES) {
            undo_mark(NULL);
            memmove(&g_pages[g_cur + 2], &g_pages[g_cur + 1], (size_t)(g_np - g_cur - 1) * sizeof(page));
            memcpy(&g_pages[g_cur + 1], &g_pages[g_cur], sizeof(page));
            g_np++; g_cur++; g_sel = -1; g_dirty = 1; g_fit = 1;
        } else ui_msgbox("Pages", "Too many pages.", UI_MB_OK | UI_MB_WARN);
        break;
    case A_PDEL:
        if (g_np > 1 && ui_msgbox("Delete page", "Delete this page?", UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) {
            undo_mark(NULL);
            memmove(&g_pages[g_cur], &g_pages[g_cur + 1], (size_t)(g_np - g_cur - 1) * sizeof(page));
            g_np--;
            if (g_cur >= g_np) g_cur = g_np - 1;
            g_sel = -1; g_dirty = 1; g_fit = 1;
        } else if (g_np <= 1) ui_msgbox("Delete page", "A project needs at least one page.", UI_MB_OK | UI_MB_INFO);
        break;
    case A_PUP:
        if (g_cur > 0) {
            undo_mark(NULL);
            memcpy(&s_tmp, &g_pages[g_cur], sizeof(page));
            memcpy(&g_pages[g_cur], &g_pages[g_cur - 1], sizeof(page));
            memcpy(&g_pages[g_cur - 1], &s_tmp, sizeof(page));
            g_cur--; g_dirty = 1;
        }
        break;
    case A_PDOWN:
        if (g_cur < g_np - 1) {
            undo_mark(NULL);
            memcpy(&s_tmp, &g_pages[g_cur], sizeof(page));
            memcpy(&g_pages[g_cur], &g_pages[g_cur + 1], sizeof(page));
            memcpy(&g_pages[g_cur + 1], &s_tmp, sizeof(page));
            g_cur++; g_dirty = 1;
        }
        break;
    case A_PSIZE: page_size_menu(u, 0); break;
    case A_PSIZEALL: {
        int i, w = pg->w, h = pg->h;
        undo_mark(NULL);
        for (i = 0; i < g_np; i++) set_page_size(&g_pages[i], w, h);
        break;
    }
    case A_IMPORT: do_import(pg, 0, 0, 0); break;
    case A_PPREV: if (g_cur > 0) { g_cur--; g_sel = -1; g_fit = 1; } break;
    case A_PNEXT: if (g_cur < g_np - 1) { g_cur++; g_sel = -1; g_fit = 1; } break;
    case A_ZIN: g_zoom *= 1.25f; if (g_zoom > 4.0f) g_zoom = 4.0f; break;
    case A_ZOUT: g_zoom /= 1.25f; if (g_zoom < 0.05f) g_zoom = 0.05f; break;
    case A_FIT: g_fit = 1; break;
    case A_100: g_zoom = 1.0f; g_sx = g_sy = 0; break;
    case A_GRID: g_grid = !g_grid; break;
    case A_SNAP: g_snap = !g_snap; break;
    case A_HELP: show_help(); break;
    case A_ABOUT:
        ui_msgbox("About rozComic",
                  "rozComic " VERSION "\nComic book / series page maker for rozOS.\n\n"
                  "Shapes, speech and thought bubbles, panels, pictures, Bangla text,\n"
                  "PNG / JPG / BMP / PDF export. Built with librozui + librozgfx.",
                  UI_MB_OK | UI_MB_INFO);
        break;
    default: break;
    }
}

/* ====================================================================== */
/*  ক্যানভাস আঁকা                                                          */
/* ====================================================================== */
static void draw_canvas(ui_ctx *u, page *pg, int cx, int cy, int cvw, int cvh, int pox, int poy)
{
    gfx_surface *s = u->s;
    float z = g_zoom;
    int pwpx = (int)(pg->w * z + 0.5f), phpx = (int)(pg->h * z + 0.5f);
    int ix0 = imax(cx, pox), iy0 = imax(cy, poy);
    int ix1 = imin(cx + cvw, pox + pwpx), iy1 = imin(cy + cvh, poy + phpx);

    gfx_set_clip(s, cx, cy, cvw, cvh);
    gfx_fill_rect(s, cx, cy, cvw, cvh, GFX_RGB(58, 60, 64));
    gfx_fill_rect(s, pox + 6, poy + 6, pwpx, phpx, GFX_RGB(30, 31, 33));
    if (ix1 > ix0 && iy1 > iy0) {
        gfx_set_clip(s, ix0, iy0, ix1 - ix0, iy1 - iy0);
        gfx_fill_rect(s, pox, poy, pwpx, phpx, opaque(pg->bg));
        if (g_grid && g_gridsz * z >= 4) {
            int k;
            uint32_t gc = GFX_RGBA(80, 120, 200, 60);
            for (k = 0; k * g_gridsz <= pg->w; k++) {
                int gx = pox + (int)(k * g_gridsz * z), yy;
                for (yy = iy0; yy < iy1; yy++) gfx_blend_pixel(s, gx, yy, gc);
            }
            for (k = 0; k * g_gridsz <= pg->h; k++) {
                int gy = poy + (int)(k * g_gridsz * z), xx;
                for (xx = ix0; xx < ix1; xx++) gfx_blend_pixel(s, xx, gy, gc);
            }
        }
        draw_page_elems(s, pg, pox, poy, z);
    }
    gfx_set_clip(s, cx, cy, cvw, cvh);
    gfx_rect(s, pox - 1, poy - 1, pwpx + 2, phpx + 2, GFX_RGB(120, 120, 120));
    if (g_sel >= 0 && g_sel < pg->n) {
        const elem *se = &pg->el[g_sel];
        int x = pox + (int)floor(se->x * z + 0.5), y = poy + (int)floor(se->y * z + 0.5);
        int w = (int)floor(se->w * z + 0.5), h = (int)floor(se->h * z + 0.5), hh, hx, hy;
        gfx_rect(s, x - 1, y - 1, w + 2, h + 2, GFX_RGB(255, 170, 0));
        gfx_rect(s, x - 2, y - 2, w + 4, h + 4, GFX_RGB(255, 170, 0));
        for (hh = 0; hh < 8; hh++) {
            handle_pos(se, hh, pox, poy, z, &hx, &hy);
            gfx_fill_rect(s, hx - 4, hy - 4, 9, 9, GFX_WHITE);
            gfx_rect(s, hx - 4, hy - 4, 9, 9, GFX_BLACK);
        }
        if (has_tail(se->type)) {
            double tpx, tpy;
            tail_tip_page(se, &tpx, &tpy);
            gfx_fill_circle(s, pox + (int)(tpx * z), poy + (int)(tpy * z), 6, GFX_RGB(255, 140, 0));
            gfx_circle(s, pox + (int)(tpx * z), poy + (int)(tpy * z), 6, GFX_BLACK);
        }
    }
    gfx_reset_clip(s);
}

/* ====================================================================== */
/*  টার্মিনাল থেকে export                                                  */
/* ====================================================================== */
static int cli_export(int argc, char **argv)
{
    const char *in = NULL, *out = NULL;
    int q = 90, i, r;
    float sc = 1.0f;
    for (i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "-q") && i + 1 < argc) q = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) sc = (float)atof(argv[++i]);
        else if (!in) in = argv[i];
        else out = argv[i];
    }
    if (!in || !out || sc <= 0 || sc > 4) {
        fprintf(stderr, "usage: rozcomic -e PROJECT.rzc OUT.pdf|OUT.png|OUT.jpg|OUT.bmp [-q QUALITY] [-s SCALE]\n"
                        "  PNG/JPG/BMP with several pages: OUT-001.png, OUT-002.png ...\n"
                        "  -q 0 with .pdf = lossless\n");
        return 2;
    }
    r = project_load(in);
    if (r < 0) { fprintf(stderr, "rozcomic: %s: %s\n", in, r == -1 ? "cannot open" : "not a rozComic project"); return 1; }
    snprintf(g_proj, sizeof g_proj, "%s", in);
    if (has_ext(out, ".pdf")) r = write_pdf(out, sc, q);
    else {
        int fmt = has_ext(out, ".jpg") || has_ext(out, ".jpeg") ? 1 : has_ext(out, ".bmp") ? 2 : 0;
        if (g_np == 1) r = export_page(&g_pages[0], out, fmt, sc, q);
        else {
            char base[512], o[560];
            const char *dot = strrchr(out, '.');
            snprintf(base, sizeof base, "%.*s", dot ? (int)(dot - out) : (int)strlen(out), out);
            for (i = 0, r = 0; i < g_np; i++) {
                snprintf(o, sizeof o, "%s-%03d%s", base, i + 1, dot ? dot : ".png");
                if (export_page(&g_pages[i], o, fmt, sc, q) < 0) r = -1;
                else printf("%s\n", o);
            }
        }
    }
    if (r < 0) { fprintf(stderr, "rozcomic: could not write %s\n", out); return 1; }
    printf("%s: %d page(s) -> %s\n", in, g_np, out);
    return 0;
}

/* ====================================================================== */
/*  main                                                                   */
/* ====================================================================== */
int main(int argc, char **argv)
{
    ui_ctx ui;
    ui_ctx *u = &ui;
    char title[700] = "";

    if (argc > 1 && (!strcmp(argv[1], "-e") || !strcmp(argv[1], "--export"))) return cli_export(argc, argv);
    if (argc > 1 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        printf("rozComic %s - comic page maker\n  rozcomic [PROJECT.rzc]\n  rozcomic -e PROJECT.rzc OUT.pdf|png|jpg|bmp [-q N] [-s SCALE]\n", VERSION);
        return 0;
    }
    if (gfx_init_window(APP_NAME, WIN_W, WIN_H) < 0) {
        fprintf(stderr, "rozcomic: needs the rozOS desktop (or: rozcomic -e FILE.rzc OUT.pdf)\n");
        return 1;
    }
    ui_init(u);
    ui_ask_before_close(u, 1);
    project_new();
    snprintf(g_dir, sizeof g_dir, "%s", home());
    if (argc > 1) {
        int r = project_load(argv[1]);
        if (r == 0) { snprintf(g_proj, sizeof g_proj, "%s", argv[1]); remember_dir(argv[1]); }
        else { ui_msgbox("rozComic", r == -1 ? "Cannot open the file." : "This is not a rozComic project.", UI_MB_OK | UI_MB_ERROR); project_new(); }
    } else {
        char ap[400];
        struct stat st;
        autosave_path(ap, sizeof ap);
        if (stat(ap, &st) == 0 &&
            ui_msgbox("rozComic", "rozComic was closed without saving last time.\nRestore that work?", UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) {
            if (project_load(ap) == 0) g_dirty = 1;
            else project_new();
        } else autosave_remove();
    }
    g_last_auto = gfx_ticks_ms();

    while (ui_run(u)) {
        gfx_surface *s = u->s;
        const struct ui_theme *t = ui_theme_get();
        int W = u->w, H = u->h, oy = UI_MENUBAR_H;
        int act = 0, i, y, block = 0, redraw = 0;
        int cx = LEFT_W + 8, cy = oy + 34;
        int cvw = W - LEFT_W - RIGHT_W - 16 - 18, cvh = H - cy - 22 - 22;
        int pox, poy, pwpx, phpx, maxx, maxy, over;
        page *pg;
        elem *e;
        char buf[300];

        if (cvw < 80) cvw = 80;
        if (cvh < 80) cvh = 80;
        gfx_clear(s, t->window_bg);
        menu_checks();
        act = ui_menubar(u, 0, 0, W, menus, NITEMS(menus));
        u->tick_ms = g_dirty ? 30000 : 0;                /* autosave-এর জন্য মাঝে মাঝে জাগা */

        /* ----- বাঁ প্যানেল: টুল (দুই কলাম) ----- */
        y = oy + 8;
        ui_label(s, 10, y, "TOOLS", t->text_dim);
        y += 18;
        for (i = 0; i < TL_COUNT; i++) {
            int bx = 6 + (i % 2) * 73, by = y + (i / 2) * 28;
            if (g_tool == i) gfx_fill_rect(s, bx - 2, by - 2, 73, 28, t->accent);
            if (ui_do_button(u, bx, by, 69, 24, TOOL_NAMES[i])) g_tool = i;
        }
        if (ui_do_button(u, 6 + 73, y + 5 * 28, 69, 24, "Panels")) act = A_LAYOUT;
        y += 6 * 28 + 4;
        if (ui_do_tool(u, 6, y, LEFT_W - 12, 26, NULL, 'i', "Import image...")) act = A_IMPORT;
        y += 34;
        /* পেজ তালিকা */
        ui_label(s, 10, y, "PAGES", t->text_dim);
        y += 18;
        for (i = 0; i < g_np; i++) {
            snprintf(g_pnames[i], sizeof g_pnames[i], "Page %d  (%d)", i + 1, g_pages[i].n);
            g_pitems[i] = g_pnames[i];
        }
        {
            int sel = g_cur, lh = H - y - 22 - 66;
            if (lh < 60) lh = 60;
            if (ui_do_list(u, 6, y, LEFT_W - 12, lh, g_pitems, g_np, &sel, &g_ptop) && sel >= 0 && sel < g_np && sel != g_cur) {
                g_cur = sel; g_sel = -1; g_fit = 1; block = 1;
            }
            y += lh + 6;
        }
        if (ui_do_button(u, 6, y, 46, 24, "Add")) act = A_PADD;
        if (ui_do_button(u, 55, y, 46, 24, "Copy")) act = A_PDUP;
        if (ui_do_button(u, 104, y, 46, 24, "Del")) act = A_PDEL;
        y += 28;
        if (ui_do_button(u, 6, y, 70, 24, "Up")) act = A_PUP;
        if (ui_do_button(u, 80, y, 70, 24, "Down")) act = A_PDOWN;

        pg = &g_pages[g_cur];
        if (g_sel >= pg->n) g_sel = -1;
        e = (g_sel >= 0) ? &pg->el[g_sel] : NULL;

        if (g_fit) {
            double zx = (cvw - 40.0) / pg->w, zy = (cvh - 40.0) / pg->h;
            g_zoom = (float)(zx < zy ? zx : zy);
            if (g_zoom > 4.0f) g_zoom = 4.0f;
            if (g_zoom < 0.05f) g_zoom = 0.05f;
            g_sx = g_sy = 0;
            g_fit = 0;
        }

        /* ----- ওপরের বার: জুম, undo, গ্রিড ----- */
        if (ui_do_button(u, cx, oy + 4, 28, 24, "-")) act = A_ZOUT;
        if (ui_do_button(u, cx + 32, oy + 4, 28, 24, "+")) act = A_ZIN;
        if (ui_do_button(u, cx + 64, oy + 4, 44, 24, "Fit")) act = A_FIT;
        if (ui_do_button(u, cx + 112, oy + 4, 54, 24, "100%")) act = A_100;
        snprintf(buf, sizeof buf, "%d%%", (int)(g_zoom * 100 + 0.5f));
        ui_label(s, cx + 172, oy + 9, buf, t->text);
        if (ui_do_button(u, cx + 216, oy + 4, 56, 24, "Undo")) act = A_UNDO;
        if (ui_do_button(u, cx + 276, oy + 4, 56, 24, "Redo")) act = A_REDO;
        if (ui_do_check(u, cx + 344, oy + 8, "Grid", &g_grid)) redraw = 1;
        if (ui_do_check(u, cx + 410, oy + 8, "Snap", &g_snap)) redraw = 1;

        /* ----- জুম/স্ক্রল (চাকা) ----- */
        over = ui_hover(u, cx, cy, cvw, cvh);
        if (over && u->wheel) {
            if (u->mods & GFX_MOD_CTRL) {
                g_zoom *= (u->wheel < 0) ? 1.15f : 1.0f / 1.15f;
                if (g_zoom > 4.0f) g_zoom = 4.0f;
                if (g_zoom < 0.05f) g_zoom = 0.05f;
            } else if (u->mods & GFX_MOD_SHIFT) g_sx += u->wheel * 60;
            else g_sy += u->wheel * 60;
        }
        pwpx = (int)(pg->w * g_zoom + 0.5f);
        phpx = (int)(pg->h * g_zoom + 0.5f);
        maxx = imax(0, pwpx + 40 - cvw);
        maxy = imax(0, phpx + 40 - cvh);
        if (g_sx < 0) g_sx = 0;
        if (g_sx > maxx) g_sx = maxx;
        if (g_sy < 0) g_sy = 0;
        if (g_sy > maxy) g_sy = maxy;
        if (maxy > 0) ui_do_vscroll(u, cx + cvw + 2, cy, 16, cvh, &g_sy, phpx + 40, cvh);
        if (maxx > 0) ui_do_slider(u, cx, cy + cvh + 3, cvw, &g_sx, 0, maxx);
        pox = (pwpx + 40 <= cvw) ? cx + (cvw - pwpx) / 2 : cx + 20 - g_sx;
        poy = (phpx + 40 <= cvh) ? cy + (cvh - phpx) / 2 : cy + 20 - g_sy;

        /* ----- ক্যানভাসে মাউস ----- */
        {
            double mxp = (u->mx - pox) / (double)g_zoom, myp = (u->my - poy) / (double)g_zoom;
            if (u->pressed && over && !block) {
                u->focus = 0;                            /* লেখার ঘর থেকে ফোকাস সরানো — Del/তীর এবার object-এ */
                if (g_tool == TL_SELECT) {
                    int hit = -1, hh;
                    if (e) {
                        for (hh = 0; hh < 8; hh++) {
                            int hx, hy;
                            handle_pos(e, hh, pox, poy, g_zoom, &hx, &hy);
                            if (abs(u->mx - hx) <= 6 && abs(u->my - hy) <= 6) {
                                undo_mark(NULL);
                                g_drag = 2; g_handle = hh; g_orig = *e; hit = -2;
                                break;
                            }
                        }
                        if (hit == -1 && has_tail(e->type)) {
                            double tpx, tpy;
                            tail_tip_page(e, &tpx, &tpy);
                            if (abs(u->mx - (pox + (int)(tpx * g_zoom))) <= 8 && abs(u->my - (poy + (int)(tpy * g_zoom))) <= 8) {
                                undo_mark(NULL);
                                g_drag = 4; hit = -2;
                            }
                        }
                    }
                    if (hit == -1) {
                        int idx = hit_elem(pg, mxp, myp);
                        if (idx >= 0) {
                            g_sel = idx;
                            e = &pg->el[idx];
                            if (u->dclick && has_text(e->type)) { g_drag = 0; edit_text(e); redraw = 1; }
                            else {
                                undo_mark(NULL);
                                g_drag = 1;
                                g_ax = mxp - e->x; g_ay = myp - e->y;
                            }
                        } else g_sel = -1;
                    }
                } else {
                    static const int TT[TL_COUNT] = { 0, T_RECT, T_ROUND, T_ELLIPSE, T_TRI, T_DIALOGUE, T_THOUGHT, T_BURST,
                                                      T_RECT, T_LINE, T_ARROW };
                    int idx;
                    undo_mark(NULL);
                    idx = add_elem(pg, TT[g_tool], snapv(mxp), snapv(myp), 1, 1);
                    if (idx < 0) ui_msgbox("Page full", "Too many objects on this page.", UI_MB_OK | UI_MB_WARN);
                    else {
                        g_sel = idx; e = &pg->el[idx];
                        if (g_tool == TL_TEXT) { e->nofill = 1; e->bw = 0; }
                        g_drag = 3; g_ax = snapv(mxp); g_ay = snapv(myp); g_dirty = 1;
                    }
                }
            }
            if (g_drag && e && (u->buttons & GFX_BUTTON_LEFT)) {
                if (g_drag == 1) {
                    float nx = (float)snapv(mxp - g_ax), ny = (float)snapv(myp - g_ay);
                    if (nx != e->x || ny != e->y) { e->x = nx; e->y = ny; g_dirty = 1; }
                } else if (g_drag == 2) {
                    do_resize(e, g_handle, mxp, myp, &g_orig, e->type == T_IMAGE && !(u->mods & GFX_MOD_SHIFT));
                    g_dirty = 1;
                } else if (g_drag == 3) {
                    double sx = snapv(mxp), sy = snapv(myp);
                    e->x = (float)(sx < g_ax ? sx : g_ax); e->y = (float)(sy < g_ay ? sy : g_ay);
                    e->w = (float)fabs(sx - g_ax); e->h = (float)fabs(sy - g_ay);
                    if (is_line(e->type)) {             /* টানার দিক = রেখার দিক */
                        e->flipx = (sx < g_ax) != (sy < g_ay);
                        e->flipy = sy < g_ay;
                    }
                    e->tx = e->w * 0.3f; e->ty = e->h * 1.3f;
                } else if (g_drag == 4) {
                    double rx = mxp - e->x, ry = myp - e->y;
                    e->tx = (float)(e->flipx ? e->w - rx : rx);
                    e->ty = (float)(e->flipy ? e->h - ry : ry);
                    g_dirty = 1;
                }
            }
            if (g_drag && !(u->buttons & GFX_BUTTON_LEFT)) {
                if (g_drag == 3 && e) {
                    if ((is_line(e->type) && e->w < 6 && e->h < 6) || (!is_line(e->type) && (e->w < 10 || e->h < 10))) {
                        e->x = (float)g_ax; e->y = (float)g_ay;
                        if (e->type == T_TRI) { e->w = 200; e->h = 180; }
                        else if (e->type == T_DIALOGUE || e->type == T_THOUGHT) { e->w = 260; e->h = 140; }
                        else if (e->type == T_BURST) { e->w = 260; e->h = 200; snprintf(e->text, TEXT_MAX, "BOOM!"); e->tsize = 44; }
                        else if (is_line(e->type)) { e->w = 200; e->h = 0.01f; e->flipx = e->flipy = 0; }
                        else if (g_tool == TL_TEXT) { e->w = 260; e->h = 80; }
                        else { e->w = 240; e->h = 150; }
                        e->tx = e->w * 0.3f; e->ty = e->h * 1.3f;
                    }
                    if (is_line(e->type) && e->h < 0.01f) e->h = 0.01f;
                    g_tool = TL_SELECT;
                }
                g_drag = 0;
            }
        }

        /* ----- ডান প্যানেল ----- */
        {
            int rx = W - RIGHT_W + 10, rw = RIGHT_W - 20, ry = oy + 6, eff;
            uint32_t *tc;
            static const char *const TN[5] = { "Fill colour", "Border / line colour", "Text colour", "Text outline colour", "Page colour" };

            gfx_vline(s, W - RIGHT_W, oy, H - oy - 22, t->line);
            snprintf(buf, sizeof buf, "Page %d of %d:  %d x %d px", g_cur + 1, g_np, pg->w, pg->h);
            ui_label(s, rx, ry, buf, t->text);
            if (ui_do_button(u, rx, ry + 18, rw / 2 - 3, 24, "Page size...")) act = A_PSIZE;
            if (ui_do_button(u, rx + rw / 2 + 3, ry + 18, rw / 2 - 3, 24, "Panel layout...")) act = A_LAYOUT;
            ry += 48;
            ui_do_radio(u, rx, ry, "Fill", &g_target, 0);
            ui_do_radio(u, rx + 90, ry, "Border", &g_target, 1);
            ui_do_radio(u, rx + 186, ry, "Text", &g_target, 2);
            ui_do_radio(u, rx, ry + 22, "Outline", &g_target, 3);
            ui_do_radio(u, rx + 90, ry + 22, "Page", &g_target, 4);
            ry += 46;
            eff = g_target;
            if (!e || e->type == T_IMAGE) eff = 4;
            else if (is_line(e->type)) eff = 1;
            if (eff == 4) tc = &pg->bg;
            else tc = eff == 0 ? &e->fill : eff == 1 ? &e->border : eff == 2 ? &e->tcolor : &e->ocolor;
            snprintf(buf, sizeof buf, "Editing: %s", TN[eff]);
            ui_label(s, rx, ry, buf, t->text_dim);
            ry += 20;
            {
                uint32_t before = *tc;
                char key[32];
                if (color_picker(u, rx, ry, rw, tc)) {
                    uint32_t nv = opaque(*tc);
                    *tc = before;                        /* undo-র ছবি আগের রঙে */
                    snprintf(key, sizeof key, "col%d-%d-%d", eff, g_cur, g_sel);
                    undo_mark(key);
                    *tc = nv;
                    g_dirty = 1;
                }
            }
            ry += PICKER_H;

            if (e) {
                char key[32];
                snprintf(buf, sizeof buf, "%s  (%d x %d)", TYPE_NAMES[e->type], (int)e->w, (int)e->h);
                ui_label(s, rx, ry, buf, t->text);
                ry += 18;
                if (has_text(e->type)) {
                    char before[TEXT_MAX];
                    int ts, bwv, olv, opv;
                    memcpy(before, e->text, TEXT_MAX);
                    if (ui_do_textbox(u, rx, ry, rw, e->text, TEXT_MAX)) {
                        char now[TEXT_MAX];
                        memcpy(now, e->text, TEXT_MAX);
                        memcpy(e->text, before, TEXT_MAX);
                        snprintf(key, sizeof key, "txt%d-%d", g_cur, g_sel);
                        undo_mark(key);
                        memcpy(e->text, now, TEXT_MAX);
                        g_dirty = 1;
                    }
                    ry += 28;
                    ts = e->tsize; bwv = e->bw; olv = e->outline; opv = e->opacity;
                    snprintf(buf, sizeof buf, "Text size %d", e->tsize);
                    ui_label(s, rx, ry, buf, t->text);
                    if (ui_do_slider(u, rx + 104, ry, rw - 104, &ts, 8, 200)) { snprintf(key, sizeof key, "ts%d-%d", g_cur, g_sel); undo_mark(key); e->tsize = ts; g_dirty = 1; }
                    ry += 22;
                    snprintf(buf, sizeof buf, "Border %d", e->bw);
                    ui_label(s, rx, ry, buf, t->text);
                    if (ui_do_slider(u, rx + 104, ry, rw - 104, &bwv, 0, 30)) { snprintf(key, sizeof key, "bw%d-%d", g_cur, g_sel); undo_mark(key); e->bw = bwv; g_dirty = 1; }
                    ry += 22;
                    snprintf(buf, sizeof buf, "Outline %d", e->outline);
                    ui_label(s, rx, ry, buf, t->text);
                    if (ui_do_slider(u, rx + 104, ry, rw - 104, &olv, 0, 12)) { snprintf(key, sizeof key, "ol%d-%d", g_cur, g_sel); undo_mark(key); e->outline = olv; g_dirty = 1; }
                    ry += 22;
                    snprintf(buf, sizeof buf, "Opacity %d%%", e->opacity);
                    ui_label(s, rx, ry, buf, t->text);
                    if (ui_do_slider(u, rx + 104, ry, rw - 104, &opv, 10, 100)) { snprintf(key, sizeof key, "op%d-%d", g_cur, g_sel); undo_mark(key); e->opacity = opv; g_dirty = 1; }
                    ry += 24;
                    {
                        char fl[64];
                        if (e->font[0]) font_label(e->font, fl, sizeof fl); else snprintf(fl, sizeof fl, "System font");
                        if (ui_do_button(u, rx, ry, rw - 96, 24, fl)) act = A_FONT;
                        if (ui_do_button(u, rx + rw - 90, ry, 28, 24, "L") && e->align != 1) { undo_mark(NULL); e->align = 1; g_dirty = 1; }
                        if (ui_do_button(u, rx + rw - 60, ry, 28, 24, "C") && e->align != 0) { undo_mark(NULL); e->align = 0; g_dirty = 1; }
                        if (ui_do_button(u, rx + rw - 30, ry, 28, 24, "R") && e->align != 2) { undo_mark(NULL); e->align = 2; g_dirty = 1; }
                        {
                            int ax2 = rx + rw - 90 + (e->align == 1 ? 0 : e->align == 0 ? 30 : 60);
                            gfx_hline(s, ax2 + 4, ry + 22, 20, t->accent);
                        }
                    }
                    ry += 28;
                    {
                        int bo = e->bold, nf = e->nofill;
                        if (ui_do_check(u, rx, ry, "Bold", &bo)) { undo_mark(NULL); e->bold = bo; g_dirty = 1; }
                        if (ui_do_check(u, rx + 80, ry, "No fill", &nf)) { undo_mark(NULL); e->nofill = nf; g_dirty = 1; }
                    }
                } else {
                    int bwv = e->bw, opv = e->opacity;
                    if (is_line(e->type)) {
                        snprintf(buf, sizeof buf, "Thickness %d", e->bw);
                        ui_label(s, rx, ry, buf, t->text);
                        if (ui_do_slider(u, rx + 104, ry, rw - 104, &bwv, 1, 30)) { snprintf(key, sizeof key, "bw%d-%d", g_cur, g_sel); undo_mark(key); e->bw = bwv; g_dirty = 1; }
                        ry += 22;
                    }
                    snprintf(buf, sizeof buf, "Opacity %d%%", e->opacity);
                    ui_label(s, rx, ry, buf, t->text);
                    if (ui_do_slider(u, rx + 104, ry, rw - 104, &opv, 10, 100)) { snprintf(key, sizeof key, "op%d-%d", g_cur, g_sel); undo_mark(key); e->opacity = opv; g_dirty = 1; }
                    ry += 24;
                    if (e->type == T_IMAGE) {
                        if (ui_do_button(u, rx, ry, rw, 24, "Rotate 90  (F3)")) act = A_ROT;
                        ry += 28;
                    }
                }
                ry += 22;
                {
                    int fx = e->flipx, fy = e->flipy;
                    if (ui_do_check(u, rx, ry, "Flip X", &fx)) { undo_mark(NULL); e->flipx = fx; g_dirty = 1; }
                    if (ui_do_check(u, rx + 80, ry, "Flip Y", &fy)) { undo_mark(NULL); e->flipy = fy; g_dirty = 1; }
                }
                ry += 24;
                if (ui_do_button(u, rx, ry, 64, 24, "Front")) act = A_FRONT;
                if (ui_do_button(u, rx + 68, ry, 64, 24, "Back")) act = A_BACK;
                if (ui_do_button(u, rx + 136, ry, 64, 24, "Copy")) act = A_DUP;
                if (ui_do_button(u, rx + 204, ry, 64, 24, "Delete")) act = A_DEL;
            } else {
                ui_label(s, rx, ry, "No object selected.", t->text_dim);
                ui_label(s, rx, ry + 18, "Pick a tool and drag on the page,", t->text_dim);
                ui_label(s, rx, ry + 36, "or Panels for a ready layout.", t->text_dim);
            }
        }

        /* ----- ক্যানভাস আঁকা (প্যানেলের পরিবর্তন ধরার জন্য শেষে) ----- */
        draw_canvas(u, pg, cx, cy, cvw, cvh, pox, poy);

        /* ----- স্ট্যাটাস বার ----- */
        if (e) snprintf(buf, sizeof buf, "Page %d/%d   |   %s at %d,%d size %d x %d   |   Del delete, arrows nudge, F2 text, Ctrl+Z undo",
                        g_cur + 1, g_np, TYPE_NAMES[e->type], (int)e->x, (int)e->y, (int)e->w, (int)e->h);
        else if (g_tool) snprintf(buf, sizeof buf, "Page %d/%d   |   %s: drag on the page to draw (click = default size)",
                                  g_cur + 1, g_np, TOOL_LONG[g_tool]);
        else snprintf(buf, sizeof buf, "Page %d/%d   |   %d x %d px   |   Select tool: click an object", g_cur + 1, g_np, pg->w, pg->h);
        ui_statusbar(s, 0, H - 22, W, 22, buf);

        /* ----- কী (কোনো উইজেট না নিলে) ----- */
        if (u->key && !act) {
            int key = u->key;
            if (key == GFX_KEY_DELETE && e) act = A_DEL;
            else if (key == GFX_KEY_ESC) { g_sel = -1; g_tool = TL_SELECT; redraw = 1; }
            else if (key == GFX_KEY_F2 && e) act = A_EDITTEXT;
            else if (key == GFX_KEY_F3 && e) act = A_ROT;
            else if (key == GFX_KEY_PAGE_UP) act = A_PPREV;
            else if (key == GFX_KEY_PAGE_DOWN) act = A_PNEXT;
            else if (key == 26) act = A_UNDO;            /* Ctrl+Z */
            else if (key == 25) act = A_REDO;            /* Ctrl+Y */
            else if (key == 3) act = A_COPY;             /* Ctrl+C */
            else if (key == 24) act = A_CUT;             /* Ctrl+X */
            else if (key == 22) act = A_PASTE;           /* Ctrl+V */
            else if (e && (key == GFX_KEY_LEFT || key == GFX_KEY_RIGHT || key == GFX_KEY_UP || key == GFX_KEY_DOWN)) {
                float st = (u->mods & GFX_MOD_SHIFT) ? 10.0f : 1.0f;
                undo_mark("nudge");
                if (key == GFX_KEY_LEFT) e->x -= st;
                else if (key == GFX_KEY_RIGHT) e->x += st;
                else if (key == GFX_KEY_UP) e->y -= st;
                else e->y += st;
                g_dirty = 1; redraw = 1;
            }
        }
        if (u->pressed && !over) {                       /* ক্যানভাসের বাইরে ক্লিক = নতুন undo ধাপ */
            if (strcmp(g_undo_key, "nudge") == 0) g_undo_key[0] = '\0';
        }

        /* ----- শিরোনাম ----- */
        {
            const char *nm = g_proj[0] ? strrchr(g_proj, '/') : NULL;
            char want[700];
            snprintf(want, sizeof want, "%s%s - %s", g_dirty ? "* " : "", nm ? nm + 1 : (g_proj[0] ? g_proj : "untitled"), APP_NAME);
            if (strcmp(want, title) != 0) { snprintf(title, sizeof title, "%s", want); gfx_set_title(title); }
        }

        /* ----- কাজ (ডায়ালগসহ) শেষে ----- */
        if (act) { do_action(u, act); redraw = 1; }

        /* ----- autosave (প্রতি মিনিটে, বদল থাকলে) ----- */
        if (g_dirty && gfx_ticks_ms() - g_last_auto > 60000 && !g_drag) { autosave(); g_last_auto = gfx_ticks_ms(); }

        if (u->closing) {
            u->closing = 0;
            if (confirm_discard()) { autosave_remove(); ui_quit(u); }
            redraw = 1;
        }
        if (redraw) ui_redraw(u);
    }
    undo_clear();
    img_free_all();
    gfx_quit();
    return 0;
}
