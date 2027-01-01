/* rozPaint 1.1 — rozOS-এর জন্য স্বচ্ছ (transparent) ব্যাকগ্রাউন্ডের ছবি আঁকার এডিটর + GIF অ্যানিমেশন
 *
 *   1.1: ক্যানভাস ৫১২×৫১২ পর্যন্ত (আইকন), zoom শতাংশে (১০–৩২০০%); যেকোনো ছবি (png jpg gif bmp tga ppm)
 *        ফ্রেম হিসেবে — অ্যানিমেটেড GIF-এর সব ফ্রেম, নম্বর-দেওয়া ছবির সারি; GIF রপ্তানি যেকোনো মাপে
 *        (১–২০৪৮), স্বচ্ছতা চালু/বন্ধ, পটভূমি/কিনারার রং, ২৫৫-র বেশি রঙে median-cut প্যালেট +
 *        dithering; অ্যানিমেটেড PNG (APNG) — পুরো opacity; PNG সংকুচিত (নিজস্ব deflate);
 *        `rozpaint FILE` = ছবি/GIF/.roza সরাসরি খোলা।
 *
 *   শুধু rozlibc (stdio/stdlib/string) + librozgfx + librozui — আর কিছু না।
 *   কম্পাইল:  tcc rozpaint.c -lrozui -lrozgfx -lm -o rozpaint
 *
 *   ক্যানভাস: প্রতিটা পিক্সেলের alpha থাকে; চেকারবোর্ড মানে স্বচ্ছ। প্রতিটা ফ্রেম আলাদা surface।
 *   টুল:  P পেন্সিল  L লাইন  R আয়তক্ষেত্র  O বৃত্ত/ডিম্বাকার  F ভরাট  E ইরেজার  I রং-তোলা
 *         ডান-ক্লিক = ওই টুল দিয়ে মোছা (স্বচ্ছ করা)
 *   অন্য কী: Space চালাও/থামাও   , .  আগের/পরের ফ্রেম   [ ]  ব্রাশ   G গ্রিড   + -  জুম
 *            Ctrl+Z আনডু   F1 সহায়তা   Ctrl+Q বের হওয়া
 *   এক্সপোর্ট: অ্যানিমেটেড GIF (স্বচ্ছতাসহ — নিজস্ব GIF এনকোডার), PNG (alpha সহ — নিজস্ব PNG লেখক),
 *             সব ফ্রেম PNG সিকোয়েন্স; প্রজেক্ট সেভ/খোলা (.roza)
 *   ইমপোর্ট: gfx_load_image দিয়ে (.png .gif .jpg .bmp .tga .ppm) নতুন ফ্রেম হিসেবে
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <rozui.h>
#include <rozhome.h>                            /* ধাপ ৪২al: জানালা নিজের ফোল্ডারে খোলে, /home-এ নয় */

#define APP_NAME   "rozPaint"
#define WIN_W      960
#define WIN_H      (700 + UI_MENUBAR_H)
#define MAXW       512            /* ক্যানভাসের সর্বোচ্চ চওড়া/উচ্চতা (1.1: ২৫৬ → ৫১২, আইকনের জন্য) */
#define MAXF       64             /* সর্বোচ্চ ফ্রেম */
#define UNDO_MAX   24
#define LW         112            /* বাঁ প্যানেলের চওড়া */
#define RW         196            /* ডান প্যানেলের চওড়া */
#define BH         140            /* নিচের ফ্রেম-ফিতার উচ্চতা (স্ট্যাটাসবারসহ) */
#define ROZA_MAGIC 0x415A4F52     /* "ROZA" */

#define CHK_A 0xFFFFFFFFu
#define CHK_B 0xFFC8C8C8u

enum { T_PENCIL, T_LINE, T_RECT, T_ELLIPSE, T_FILL, T_ERASER, T_PICK, T_COUNT };
static const char *TOOL_NAME[T_COUNT] = {
    "Pencil", "Line", "Rectangle", "Ellipse", "Fill", "Eraser", "Picker"
};
static const char *TOOL_BTN[T_COUNT] = {
    "Pencil (P)", "Line (L)", "Rectangle (R)", "Ellipse (O)", "Fill (F)", "Eraser (E)", "Picker (I)"
};

static const uint32_t PAL[16] = {
    GFX_RGB(0, 0, 0),       GFX_RGB(255, 255, 255), GFX_RGB(128, 128, 128), GFX_RGB(192, 192, 192),
    GFX_RGB(220, 40, 40),   GFX_RGB(255, 140, 0),   GFX_RGB(250, 210, 40),  GFX_RGB(40, 180, 70),
    GFX_RGB(0, 180, 180),   GFX_RGB(40, 90, 220),   GFX_RGB(130, 60, 200),  GFX_RGB(230, 90, 170),
    GFX_RGB(120, 70, 30),   GFX_RGB(85, 93, 80),    GFX_RGB(11, 18, 21),    GFX_RGB(255, 220, 177)
};

/* ---------- অবস্থা ---------- */
static int g_w = 64, g_h = 64;
static gfx_surface *g_fr[MAXF];
static int g_nf = 0, g_cur = 0;
static int g_delay = 10;                 /* GIF-এ প্রতি ফ্রেম, ১/১০০ সেকেন্ডে */
static int g_tool = T_PENCIL;
static int g_fill = 0, g_grid = 1, g_onion = 1, g_brush = 1;
static int col_r = 220, col_g = 40, col_b = 40, col_a = 255;
static int g_zoom = 0;                   /* 0 = পরের ফ্রেমে নিজে ঠিক করবে */
static int g_play_on = 0, g_play = 0;
static long g_last = 0;
static int g_drag = 0, g_erase = 0, g_sx = 0, g_sy = 0, g_lx = 0, g_ly = 0;
static int g_ts = 0;                     /* থাম্বনেইল ফিতার শুরু */
static int g_dirty = 0;
static char g_proj_path[512] = "";

static uint32_t g_snap[MAXW * MAXW];     /* শেপ-প্রিভিউর জন্য স্ট্রোক শুরুর ছবি */
static int g_stack[MAXW * MAXW];         /* flood fill */

/* ---------- ছোট সাহায্য ---------- */
static uint32_t over(uint32_t dst, uint32_t src, int a)
{
    int r, g, b;
    if (a >= 255) return 0xFF000000u | (src & 0xFFFFFFu);
    if (a <= 0) return dst;
    r = (int)((GFX_R(src) * a + GFX_R(dst) * (255 - a)) / 255);
    g = (int)((GFX_G(src) * a + GFX_G(dst) * (255 - a)) / 255);
    b = (int)((GFX_B(src) * a + GFX_B(dst) * (255 - a)) / 255);
    return GFX_RGB(r, g, b);
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
static uint32_t cur_color(void) { return GFX_RGBA(col_r, col_g, col_b, col_a); }

static int ext_is(const char *p, const char *e)
{
    size_t n = strlen(p), m = strlen(e), i;
    if (n < m) return 0;
    for (i = 0; i < m; i++) {
        char c = p[n - m + i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != e[i]) return 0;
    }
    return 1;
}

/* ---------- ফ্রেম ---------- */
static void frames_free(void)
{
    int i;
    for (i = 0; i < g_nf; i++) { gfx_surface_free(g_fr[i]); g_fr[i] = NULL; }
    g_nf = 0;
}

static void copy_surface(gfx_surface *dst, const gfx_surface *src)
{
    int y;
    for (y = 0; y < g_h; y++)
        memcpy(dst->px + y * dst->stride, src->px + y * src->stride, (size_t)g_w * 4);
}

static int frame_insert(int at, gfx_surface *s)      /* at-এর জায়গায় বসাও */
{
    int i;
    if (g_nf >= MAXF || !s) return 0;
    for (i = g_nf; i > at; i--) g_fr[i] = g_fr[i - 1];
    g_fr[at] = s;
    g_nf++;
    return 1;
}

/* ---------- আনডু ---------- */
static uint32_t *g_undo[UNDO_MAX];
static int g_undo_fr[UNDO_MAX];
static int g_undo_n = 0;

static void undo_clear(void)
{
    int i;
    for (i = 0; i < g_undo_n; i++) { free(g_undo[i]); g_undo[i] = NULL; }
    g_undo_n = 0;
}

static void undo_push(void)
{
    uint32_t *c;
    int y;
    gfx_surface *f = g_fr[g_cur];
    if (g_undo_n == UNDO_MAX) {
        int i;
        free(g_undo[0]);
        for (i = 1; i < UNDO_MAX; i++) { g_undo[i - 1] = g_undo[i]; g_undo_fr[i - 1] = g_undo_fr[i]; }
        g_undo_n--;
    }
    c = (uint32_t *)malloc((size_t)g_w * g_h * 4);
    if (!c) return;
    for (y = 0; y < g_h; y++) memcpy(c + y * g_w, f->px + y * f->stride, (size_t)g_w * 4);
    g_undo[g_undo_n] = c;
    g_undo_fr[g_undo_n] = g_cur;
    g_undo_n++;
}

static void undo_pop(void)
{
    int y, fi;
    gfx_surface *f;
    if (g_undo_n == 0) return;
    g_undo_n--;
    fi = g_undo_fr[g_undo_n];
    if (fi < g_nf) {
        f = g_fr[fi];
        for (y = 0; y < g_h; y++) memcpy(f->px + y * f->stride, g_undo[g_undo_n] + y * g_w, (size_t)g_w * 4);
        g_cur = fi;
    }
    free(g_undo[g_undo_n]);
    g_undo[g_undo_n] = NULL;
}

/* ---------- প্রজেক্ট ---------- */
static void project_new(int w, int h)
{
    undo_clear();
    frames_free();
    g_w = w; g_h = h;
    g_fr[0] = gfx_surface_new(w, h);
    g_nf = g_fr[0] ? 1 : 0;
    g_cur = 0; g_zoom = 0; g_play_on = 0; g_drag = 0; g_ts = 0;
}

static void canvas_resize(int nw, int nh)       /* সব ফ্রেম, বিষয়বস্তু বাঁ-উপরে রেখে */
{
    int i, y, cw = nw < g_w ? nw : g_w, ch = nh < g_h ? nh : g_h;
    undo_clear();
    for (i = 0; i < g_nf; i++) {
        gfx_surface *n = gfx_surface_new(nw, nh);
        if (!n) continue;
        for (y = 0; y < ch; y++)
            memcpy(n->px + y * n->stride, g_fr[i]->px + y * g_fr[i]->stride, (size_t)cw * 4);
        gfx_surface_free(g_fr[i]);
        g_fr[i] = n;
    }
    g_w = nw; g_h = nh; g_zoom = 0; g_drag = 0;
}

/* ---------- আঁকার মূল ফাংশন (সব নিজের — alpha সরাসরি px-এ বসে) ---------- */
static void put(gfx_surface *f, int x, int y, uint32_t c)
{
    if (x < 0 || y < 0 || x >= g_w || y >= g_h) return;
    f->px[y * f->stride + x] = c;
}

static void dab(gfx_surface *f, int cx, int cy, int size, uint32_t c)
{
    int i, j;
    for (j = 0; j < size; j++) {
        int dyc = 2 * j - (size - 1);
        for (i = 0; i < size; i++) {
            int dxc = 2 * i - (size - 1);
            if (dxc * dxc + dyc * dyc <= size * size)
                put(f, cx - size / 2 + i, cy - size / 2 + j, c);
        }
    }
}

static void line_brush(gfx_surface *f, int x0, int y0, int x1, int y1, int size, uint32_t c)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy, e2;
    for (;;) {
        dab(f, x0, y0, size, c);
        if (x0 == x1 && y0 == y1) break;
        e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static int ell_inside(int x, int y, int x0, int y0, int x1, int y1, int shrink)
{
    long long w = (long long)(x1 - x0 + 1) - 2 * shrink;
    long long h = (long long)(y1 - y0 + 1) - 2 * shrink;
    long long dx = 2LL * x - (x0 + x1), dy = 2LL * y - (y0 + y1);
    if (w <= 0 || h <= 0) return 0;
    return dx * dx * h * h + dy * dy * w * w <= w * w * h * h;
}

static void draw_shape(gfx_surface *f, int tool, int xa, int ya, int xb, int yb, uint32_t c)
{
    int x0 = xa < xb ? xa : xb, x1 = xa < xb ? xb : xa;
    int y0 = ya < yb ? ya : yb, y1 = ya < yb ? yb : ya;
    int x, y;
    if (tool == T_LINE) {
        line_brush(f, xa, ya, xb, yb, g_brush, c);
    } else if (tool == T_RECT) {
        if (g_fill) {
            for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) put(f, x, y, c);
        } else {
            line_brush(f, x0, y0, x1, y0, g_brush, c);
            line_brush(f, x0, y1, x1, y1, g_brush, c);
            line_brush(f, x0, y0, x0, y1, g_brush, c);
            line_brush(f, x1, y0, x1, y1, g_brush, c);
        }
    } else if (tool == T_ELLIPSE) {
        for (y = y0; y <= y1; y++)
            for (x = x0; x <= x1; x++) {
                if (!ell_inside(x, y, x0, y0, x1, y1, 0)) continue;
                if (g_fill || !ell_inside(x, y, x0, y0, x1, y1, g_brush)) put(f, x, y, c);
            }
    }
}

static void flood_fill(gfx_surface *f, int x, int y, uint32_t c)
{
    uint32_t target;
    int sp = 0;
    if (x < 0 || y < 0 || x >= g_w || y >= g_h) return;
    target = f->px[y * f->stride + x];
    if (target == c) return;
    f->px[y * f->stride + x] = c;
    g_stack[sp++] = y * g_w + x;
    while (sp > 0) {
        int p = g_stack[--sp], px = p % g_w, py = p / g_w, k;
        static const int ox[4] = { 1, -1, 0, 0 }, oy[4] = { 0, 0, 1, -1 };
        for (k = 0; k < 4; k++) {
            int nx = px + ox[k], ny = py + oy[k];
            if (nx < 0 || ny < 0 || nx >= g_w || ny >= g_h) continue;
            if (f->px[ny * f->stride + nx] != target) continue;
            f->px[ny * f->stride + nx] = c;
            g_stack[sp++] = ny * g_w + nx;
        }
    }
}

static void flip_frame(int horizontal)
{
    gfx_surface *f = g_fr[g_cur];
    int x, y;
    undo_push();
    if (horizontal) {
        for (y = 0; y < g_h; y++)
            for (x = 0; x < g_w / 2; x++) {
                uint32_t *a = &f->px[y * f->stride + x], *b = &f->px[y * f->stride + g_w - 1 - x];
                uint32_t t = *a; *a = *b; *b = t;
            }
    } else {
        for (y = 0; y < g_h / 2; y++)
            for (x = 0; x < g_w; x++) {
                uint32_t *a = &f->px[y * f->stride + x], *b = &f->px[(g_h - 1 - y) * f->stride + x];
                uint32_t t = *a; *a = *b; *b = t;
            }
    }
}

/* ---------- ক্যানভাস আঁকা: চেকারবোর্ড + (আগের ফ্রেমের হালকা ছায়া) + ফ্রেম ---------- */
static void draw_frame(gfx_surface *s, int ox, int oy, int dw, int dh, int tshift, int fi, int onion)
{
    static int xmap[4096];
    gfx_surface *f = g_fr[fi];
    gfx_surface *o = (onion >= 0 && onion < g_nf) ? g_fr[onion] : NULL;
    int x, y;
    if (dw <= 0 || dh <= 0 || dw > 4096) return;
    if (ox < 0 || oy < 0 || ox + dw > s->w || oy + dh > s->h) return;
    for (x = 0; x < dw; x++) xmap[x] = x * g_w / dw;
    for (y = 0; y < dh; y++) {
        int sy = y * g_h / dh, ty = y >> tshift;
        const uint32_t *fr = f->px + sy * f->stride;
        const uint32_t *orow = o ? o->px + sy * o->stride : NULL;
        uint32_t *d = s->px + (oy + y) * s->stride + ox;
        for (x = 0; x < dw; x++) {
            uint32_t c = (((x >> tshift) + ty) & 1) ? CHK_B : CHK_A;
            uint32_t p;
            if (orow) {
                p = orow[xmap[x]];
                if (GFX_A(p)) c = over(c, p, (int)(GFX_A(p) * 80 / 255));
            }
            p = fr[xmap[x]];
            if (GFX_A(p)) c = over(c, p, (int)GFX_A(p));
            d[x] = c;
        }
    }
}

/* ---------- deflate (zlib) — নিজস্ব, ছোট: LZ77 (hash) + স্থির Huffman ----------
 * PNG আর APNG-এর ছবির ডেটা সংকোচনের জন্য। rozlibc ছাড়া কিছু লাগে না। */
struct zout { unsigned char *b; size_t n, cap; uint32_t acc; int nb; int err; };

static void z_byte(struct zout *z, int v)
{
    if (z->n == z->cap) {
        size_t nc = z->cap ? z->cap * 2 : 65536;
        unsigned char *nb = (unsigned char *)realloc(z->b, nc);
        if (!nb) { z->err = 1; return; }
        z->b = nb; z->cap = nc;
    }
    z->b[z->n++] = (unsigned char)v;
}
static void z_bits(struct zout *z, uint32_t v, int n)          /* LSB আগে */
{
    z->acc |= v << z->nb;
    z->nb += n;
    while (z->nb >= 8) { z_byte(z, (int)(z->acc & 255)); z->acc >>= 8; z->nb -= 8; }
}
static void z_huff(struct zout *z, uint32_t code, int n)        /* Huffman কোড MSB আগে */
{
    uint32_t r = 0;
    int i;
    for (i = 0; i < n; i++) r |= ((code >> i) & 1u) << (n - 1 - i);
    z_bits(z, r, n);
}
static void z_lit(struct zout *z, int v)
{
    if (v < 144) z_huff(z, 0x30 + v, 8);
    else if (v < 256) z_huff(z, 0x190 + (v - 144), 9);
    else if (v < 280) z_huff(z, v - 256, 7);
    else z_huff(z, 0xC0 + (v - 280), 8);
}
static void z_match(struct zout *z, int len, int dist)
{
    static const int lb[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const int le[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const int db[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,
                                4097,6145,8193,12289,16385,24577 };
    static const int de[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    int i = 28, j = 29;
    while (lb[i] > len) i--;
    z_lit(z, 257 + i);
    if (le[i]) z_bits(z, (uint32_t)(len - lb[i]), le[i]);
    while (db[j] > dist) j--;
    z_huff(z, (uint32_t)j, 5);
    if (de[j]) z_bits(z, (uint32_t)(dist - db[j]), de[j]);
}

/* data → zlib stream (z->b, z->n)। ফেরত 0 = ঠিক আছে */
static int zlib_compress(const unsigned char *d, size_t n, struct zout *z)
{
    static int head[32768], prev[32768];
    uint32_t a = 1, b = 0;
    size_t i, k;
    memset(z, 0, sizeof(*z));
    for (k = 0; k < 32768; k++) head[k] = -1;
    z_byte(z, 0x78); z_byte(z, 0x01);
    z_bits(z, 1, 1); z_bits(z, 1, 2);                          /* শেষ ব্লক, স্থির Huffman */
    i = 0;
    while (i < n) {
        int best = 0, bdist = 0;
        if (i + 2 < n) {
            uint32_t h = ((uint32_t)d[i] * 506832829u ^ (uint32_t)d[i + 1] * 2654435761u ^ d[i + 2]) & 32767u;
            int p = head[h], tries = 24;
            while (p >= 0 && tries-- > 0 && (long)i - p <= 32768) {
                if (d[p] == d[i] && d[p + 1] == d[i + 1] && d[p + 2] == d[i + 2]) {
                    int l = 3, max = (int)((n - i) < 258 ? (n - i) : 258);
                    while (l < max && d[p + l] == d[i + l]) l++;
                    if (l > best) { best = l; bdist = (int)(i - p); if (l == 258) break; }
                }
                p = prev[p & 32767];
            }
            prev[i & 32767] = head[h];
            head[h] = (int)i;
        }
        if (best >= 3) {
            size_t e = i + best;
            z_match(z, best, bdist);
            for (i++; i < e; i++) {                             /* মাঝের অবস্থানও hash-এ */
                if (i + 2 < n) {
                    uint32_t h = ((uint32_t)d[i] * 506832829u ^ (uint32_t)d[i + 1] * 2654435761u ^ d[i + 2]) & 32767u;
                    prev[i & 32767] = head[h];
                    head[h] = (int)i;
                }
            }
        } else {
            z_lit(z, d[i]);
            i++;
        }
    }
    z_lit(z, 256);
    if (z->nb) z_bits(z, 0, 8 - z->nb);
    for (k = 0; k < n; k++) { a = (a + d[k]) % 65521u; b = (b + a) % 65521u; }
    z_byte(z, (int)(b >> 8)); z_byte(z, (int)(b & 255)); z_byte(z, (int)(a >> 8)); z_byte(z, (int)(a & 255));
    return z->err ? -1 : 0;
}

/* ---------- মাপ বদল: ক্যানভাসের ফ্রেম → যেকোনো মাপ (ছোট করলে গড়, বড় করলে পিক্সেল বড়) ---------- */
static void scale_rgba(const gfx_surface *src, int sw, int sh, uint32_t *dst, int ow, int oh)
{
    int x, y;
    if (ow >= sw && oh >= sh) {
        for (y = 0; y < oh; y++) {
            const uint32_t *r = src->px + (y * sh / oh) * src->stride;
            for (x = 0; x < ow; x++) dst[y * ow + x] = r[x * sw / ow];
        }
        return;
    }
    for (y = 0; y < oh; y++) {
        int y0 = y * sh / oh, y1 = (y + 1) * sh / oh;
        if (y1 <= y0) y1 = y0 + 1;
        for (x = 0; x < ow; x++) {
            int x0 = x * sw / ow, x1 = (x + 1) * sw / ow, xx, yy;
            unsigned long sr = 0, sg = 0, sb = 0, sa = 0, cnt = 0;
            if (x1 <= x0) x1 = x0 + 1;
            for (yy = y0; yy < y1; yy++)
                for (xx = x0; xx < x1; xx++) {
                    uint32_t c = src->px[yy * src->stride + xx];
                    unsigned long al = GFX_A(c);
                    sr += GFX_R(c) * al; sg += GFX_G(c) * al; sb += GFX_B(c) * al; sa += al; cnt++;
                }
            if (!sa) { dst[y * ow + x] = 0; continue; }
            dst[y * ow + x] = GFX_RGBA((int)(sr / sa), (int)(sg / sa), (int)(sb / sa), (int)(sa / cnt));
        }
    }
}

/* ---------- GIF এনকোডার (স্বচ্ছতা: প্যালেটের 0 নম্বর) ---------- */
static FILE *gf;
static unsigned char gbuf[255];
static int gbn = 0, gbits = 0;
static unsigned long gacc = 0;
static uint32_t gkeys[1024];
static unsigned char gvals[1024];
static int gexact = 1;

static void g_flushblock(void)
{
    if (gbn) { fputc(gbn, gf); fwrite(gbuf, 1, (size_t)gbn, gf); gbn = 0; }
}
static void g_byte(int b)
{
    gbuf[gbn++] = (unsigned char)b;
    if (gbn == 255) g_flushblock();
}
static void g_put(int code, int nbits)
{
    gacc |= (unsigned long)code << gbits;
    gbits += nbits;
    while (gbits >= 8) { g_byte((int)(gacc & 255)); gacc >>= 8; gbits -= 8; }
}

static void lzw_encode(const unsigned char *idx, int n)
{
    static int hkey[5003], hval[5003];
    int clear = 256, eoi = 257, next = 258, bits = 9, i, prefix;
    for (i = 0; i < 5003; i++) hkey[i] = -1;
    gbn = 0; gbits = 0; gacc = 0;
    g_put(clear, bits);
    prefix = idx[0];
    for (i = 1; i < n; i++) {
        int c = idx[i];
        int key = (prefix << 8) | c;
        int h = (int)((unsigned)key % 5003u);
        while (hkey[h] != -1 && hkey[h] != key) h = (h + 1) % 5003;
        if (hkey[h] == key) {
            prefix = hval[h];
        } else {
            g_put(prefix, bits);
            if (next < 4096) {
                hkey[h] = key; hval[h] = next++;
                if (next > (1 << bits)) bits++;
            } else {
                int k;
                g_put(clear, bits);
                for (k = 0; k < 5003; k++) hkey[k] = -1;
                next = 258; bits = 9;
            }
            prefix = c;
        }
    }
    g_put(prefix, bits);
    if (next >= (1 << bits) && bits < 12) bits++;
    g_put(eoi, bits);
    if (gbits > 0) g_byte((int)(gacc & 255));
    g_flushblock();
    fputc(0, gf);
}

static int gif_index(uint32_t c)
{
    if (GFX_A(c) < 128) return 0;
    if (gexact) {
        uint32_t rgb = c & 0xFFFFFFu, key = rgb | 0x1000000u;
        uint32_t h = (rgb * 2654435761u) >> 22;
        while (gkeys[h] && gkeys[h] != key) h = (h + 1) & 1023;
        return gkeys[h] ? gvals[h] : 0;
    } else {
        int r6 = (int)GFX_R(c) * 6 / 256, g7 = (int)GFX_G(c) * 7 / 256, b6 = (int)GFX_B(c) * 6 / 256;
        return 1 + r6 * 42 + g7 * 6 + b6;
    }
}

/* ধাপ: GIF রপ্তানি (rozPaint 1.1) — যেকোনো মাপ, স্বচ্ছতা চালু/বন্ধ, পটভূমির রং, ২৫৫-র বেশি রঙে
 * median-cut প্যালেট + ইচ্ছে হলে Floyd–Steinberg dithering। GIF-এ পিক্সেল হয় পুরো স্বচ্ছ নয় পুরো
 * অস্বচ্ছ — আধা-স্বচ্ছ পিক্সেল পটভূমির রঙের সাথে মিশে বসে (কিনারা মসৃণ)। পুরো opacity চাইলে APNG। */
static int ex_w = 0, ex_h = 0, ex_transp = 1, ex_dither = 1;
static uint32_t ex_matte = 0xFFFFFFu;
static int ex_ncol = 0;
static uint32_t q_hist[32768];
static unsigned long long q_sum[32768][3];
static int q_list[32768], q_axis;
static int16_t q_lut[32768];

static uint32_t gif_prep(uint32_t c)              /* 0 = স্বচ্ছ, নইলে 0xFFrrggbb */
{
    int a = (int)GFX_A(c);
    if (ex_transp && a < 128) return 0;
    if (a >= 255) return 0xFF000000u | (c & 0xFFFFFFu);
    return over(0xFF000000u | ex_matte, c, a);
}

static int q_chan(int bin, int axis) { return axis == 0 ? (bin >> 10) & 31 : axis == 1 ? (bin >> 5) & 31 : bin & 31; }
static int q_cmp(const void *a, const void *b) { return q_chan(*(const int *)a, q_axis) - q_chan(*(const int *)b, q_axis); }

/* q_hist থেকে median cut: pal[1..n] ভরে n ফেরত */
static int median_cut(unsigned char pal[256][3], int maxc)
{
    int lo[256], hi[256], nb = 0, nl = 0, i, k;
    for (i = 0; i < 32768; i++) if (q_hist[i]) q_list[nl++] = i;
    if (!nl) return 0;
    lo[0] = 0; hi[0] = nl; nb = 1;
    while (nb < maxc) {
        int best = -1, bax = 0;
        unsigned long long bscore = 0;
        for (k = 0; k < nb; k++) {
            int mn[3] = { 31, 31, 31 }, mx[3] = { 0, 0, 0 }, ax, ra = 0, a2 = 0;
            unsigned long long cnt = 0;
            if (hi[k] - lo[k] < 2) continue;
            for (i = lo[k]; i < hi[k]; i++) {
                for (ax = 0; ax < 3; ax++) {
                    int v = q_chan(q_list[i], ax);
                    if (v < mn[ax]) mn[ax] = v;
                    if (v > mx[ax]) mx[ax] = v;
                }
                cnt += q_hist[q_list[i]];
            }
            for (ax = 0; ax < 3; ax++) if (mx[ax] - mn[ax] > ra) { ra = mx[ax] - mn[ax]; a2 = ax; }
            if (ra && (unsigned long long)ra * cnt > bscore) { bscore = (unsigned long long)ra * cnt; best = k; bax = a2; }
        }
        if (best < 0) break;
        q_axis = bax;
        qsort(q_list + lo[best], (size_t)(hi[best] - lo[best]), sizeof(int), q_cmp);
        {
            unsigned long long tot = 0, run = 0;
            int m;
            for (i = lo[best]; i < hi[best]; i++) tot += q_hist[q_list[i]];
            for (m = lo[best]; m < hi[best] - 1; m++) {
                run += q_hist[q_list[m]];
                if (run * 2 >= tot) break;
            }
            m++;
            if (m <= lo[best]) m = lo[best] + 1;
            if (m >= hi[best]) m = hi[best] - 1;
            lo[nb] = m; hi[nb] = hi[best]; hi[best] = m; nb++;
        }
    }
    for (k = 0; k < nb; k++) {
        unsigned long long s[3] = { 0, 0, 0 }, c = 0;
        for (i = lo[k]; i < hi[k]; i++) {
            int b = q_list[i];
            s[0] += q_sum[b][0]; s[1] += q_sum[b][1]; s[2] += q_sum[b][2]; c += q_hist[b];
        }
        if (!c) c = 1;
        pal[k + 1][0] = (unsigned char)(s[0] / c); pal[k + 1][1] = (unsigned char)(s[1] / c);
        pal[k + 1][2] = (unsigned char)(s[2] / c);
    }
    return nb;
}

static int q_nearest(unsigned char pal[256][3], int n, int r, int g, int b)
{
    int bin = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3), i, best = 1;
    long bd = 0x7FFFFFFF;
    if (q_lut[bin] >= 0) return q_lut[bin];
    for (i = 1; i <= n; i++) {
        long dr = r - pal[i][0], dg = g - pal[i][1], db = b - pal[i][2], d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
        if (d < bd) { bd = d; best = i; }
    }
    q_lut[bin] = (int16_t)best;
    return best;
}

static int export_gif(const char *path)
{
    unsigned char pal[256][3], hdr[13], ext[19], gce[8], desc[10], *idx;
    int ow = ex_w > 0 ? ex_w : g_w, oh = ex_h > 0 ? ex_h : g_h;
    int ncol = 0, fi, x, y, i, np = ow * oh;
    uint32_t *sc;
    int *er = NULL;
    memset(gkeys, 0, sizeof gkeys);
    memset(pal, 0, sizeof pal);
    memset(q_hist, 0, sizeof q_hist);
    memset(q_sum, 0, sizeof q_sum);
    for (i = 0; i < 32768; i++) q_lut[i] = -1;
    gexact = 1;
    sc = (uint32_t *)malloc((size_t)np * 4);
    idx = (unsigned char *)malloc((size_t)np);
    if (!sc || !idx) { free(sc); free(idx); return -1; }

    /* ১ম পাস: রঙের হিসাব (হুবহু ≤২৫৫ হলে সেটাই প্যালেট) */
    for (fi = 0; fi < g_nf; fi++) {
        scale_rgba(g_fr[fi], g_w, g_h, sc, ow, oh);
        for (i = 0; i < np; i++) {
            uint32_t c = gif_prep(sc[i]), rgb, key, h;
            int bin;
            if (!c) continue;
            bin = (int)(((GFX_R(c) >> 3) << 10) | ((GFX_G(c) >> 3) << 5) | (GFX_B(c) >> 3));
            q_hist[bin]++;
            q_sum[bin][0] += GFX_R(c); q_sum[bin][1] += GFX_G(c); q_sum[bin][2] += GFX_B(c);
            if (!gexact) continue;
            rgb = c & 0xFFFFFFu; key = rgb | 0x1000000u;
            h = (rgb * 2654435761u) >> 22;
            while (gkeys[h] && gkeys[h] != key) h = (h + 1) & 1023;
            if (!gkeys[h]) {
                if (ncol >= 255) { gexact = 0; continue; }
                ncol++;
                gkeys[h] = key; gvals[h] = (unsigned char)ncol;
                pal[ncol][0] = (unsigned char)GFX_R(c); pal[ncol][1] = (unsigned char)GFX_G(c);
                pal[ncol][2] = (unsigned char)GFX_B(c);
            }
        }
    }
    if (!gexact) {
        memset(pal, 0, sizeof pal);
        ncol = median_cut(pal, 255);
        if (ex_dither) er = (int *)calloc((size_t)(ow + 2) * 6, sizeof(int));
    }
    ex_ncol = ncol;
    pal[0][0] = (unsigned char)GFX_R(ex_matte); pal[0][1] = (unsigned char)GFX_G(ex_matte);
    pal[0][2] = (unsigned char)GFX_B(ex_matte);

    gf = fopen(path, "wb");
    if (!gf) { free(sc); free(idx); free(er); return -1; }
    memcpy(hdr, "GIF89a", 6);
    hdr[6] = (unsigned char)(ow & 255); hdr[7] = (unsigned char)(ow >> 8);
    hdr[8] = (unsigned char)(oh & 255); hdr[9] = (unsigned char)(oh >> 8);
    hdr[10] = 0xF7; hdr[11] = 0; hdr[12] = 0;
    fwrite(hdr, 1, 13, gf);
    fwrite(pal, 1, 768, gf);
    ext[0] = 0x21; ext[1] = 0xFF; ext[2] = 0x0B;
    memcpy(ext + 3, "NETSCAPE2.0", 11);
    ext[14] = 3; ext[15] = 1; ext[16] = 0; ext[17] = 0; ext[18] = 0;   /* অসীম বার লুপ */
    fwrite(ext, 1, 19, gf);

    for (fi = 0; fi < g_nf; fi++) {
        gce[0] = 0x21; gce[1] = 0xF9; gce[2] = 4;
        gce[3] = ex_transp ? (unsigned char)((2 << 2) | 1)               /* পেছনে মুছে ফেলো + স্বচ্ছ রং */
                           : (unsigned char)(1 << 2);                     /* যেমন আছে রাখো, স্বচ্ছ নয় */
        gce[4] = (unsigned char)(g_delay & 255); gce[5] = (unsigned char)(g_delay >> 8);
        gce[6] = 0; gce[7] = 0;
        fwrite(gce, 1, 8, gf);
        desc[0] = 0x2C; desc[1] = 0; desc[2] = 0; desc[3] = 0; desc[4] = 0;
        desc[5] = (unsigned char)(ow & 255); desc[6] = (unsigned char)(ow >> 8);
        desc[7] = (unsigned char)(oh & 255); desc[8] = (unsigned char)(oh >> 8);
        desc[9] = 0;
        fwrite(desc, 1, 10, gf);
        scale_rgba(g_fr[fi], g_w, g_h, sc, ow, oh);
        if (er) memset(er, 0, (size_t)(ow + 2) * 6 * sizeof(int));
        for (y = 0; y < oh; y++) {
            int *cur = er ? er + ((y & 1) ? (ow + 2) * 3 : 0) : NULL;
            int *nxt = er ? er + ((y & 1) ? 0 : (ow + 2) * 3) : NULL;
            if (nxt) memset(nxt, 0, (size_t)(ow + 2) * 3 * sizeof(int));
            for (x = 0; x < ow; x++) {
                uint32_t c = gif_prep(sc[y * ow + x]);
                int r, g, b, k;
                if (!c) { idx[y * ow + x] = 0; continue; }
                if (gexact) { idx[y * ow + x] = (unsigned char)gif_index(c); continue; }
                r = (int)GFX_R(c); g = (int)GFX_G(c); b = (int)GFX_B(c);
                if (cur) {
                    r = clampi(r + cur[(x + 1) * 3] / 16, 0, 255);
                    g = clampi(g + cur[(x + 1) * 3 + 1] / 16, 0, 255);
                    b = clampi(b + cur[(x + 1) * 3 + 2] / 16, 0, 255);
                }
                k = q_nearest(pal, ncol, r, g, b);
                idx[y * ow + x] = (unsigned char)k;
                if (cur) {                                /* Floyd–Steinberg: ভুলটা পাশে আর নিচে ছড়ানো */
                    int e[3], j;
                    e[0] = r - pal[k][0]; e[1] = g - pal[k][1]; e[2] = b - pal[k][2];
                    for (j = 0; j < 3; j++) {
                        cur[(x + 2) * 3 + j] += e[j] * 7;
                        nxt[x * 3 + j] += e[j] * 3;
                        nxt[(x + 1) * 3 + j] += e[j] * 5;
                        nxt[(x + 2) * 3 + j] += e[j];
                    }
                }
            }
        }
        fputc(8, gf);
        lzw_encode(idx, np);
    }
    fputc(0x3B, gf);
    i = ferror(gf) ? -1 : 0;
    fclose(gf);
    free(idx); free(sc); free(er);
    return i;
}


/* ---------- PNG লেখক (RGBA, alpha সহ — stored deflate) ---------- */
static uint32_t crc_tab[256];
static int crc_ready = 0;

static uint32_t crc_run(uint32_t c, const unsigned char *b, size_t n)
{
    if (!crc_ready) {
        uint32_t i, k;
        for (i = 0; i < 256; i++) {
            uint32_t v = i;
            for (k = 0; k < 8; k++) v = (v & 1) ? (0xEDB88320u ^ (v >> 1)) : (v >> 1);
            crc_tab[i] = v;
        }
        crc_ready = 1;
    }
    while (n--) c = crc_tab[(c ^ *b++) & 255] ^ (c >> 8);
    return c;
}

static void be32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);  p[3] = (unsigned char)v;
}

static void png_chunk(FILE *f, const char *type, const unsigned char *data, uint32_t len)
{
    unsigned char h[8], t[4];
    uint32_t c = 0xFFFFFFFFu;
    be32(h, len); memcpy(h + 4, type, 4);
    fwrite(h, 1, 8, f);
    if (len) fwrite(data, 1, len, f);
    c = crc_run(c, (const unsigned char *)type, 4);
    if (len) c = crc_run(c, data, len);
    be32(t, c ^ 0xFFFFFFFFu);
    fwrite(t, 1, 4, f);
}

/* ---------- অ্যানিমেটেড PNG (APNG) — প্রতিটা পিক্সেলের পুরো opacity, যেকোনো মাপ ---------- */
static int png_rgba_rows(const uint32_t *px, int w, int h, unsigned char *raw)   /* Sub filter */
{
    int x, y;
    for (y = 0; y < h; y++) {
        unsigned char *r = raw + (size_t)y * (1 + (size_t)w * 4);
        r[0] = 1;
        for (x = 0; x < w; x++) {
            uint32_t c = px[y * w + x];
            unsigned char v[4];
            int k;
            v[0] = (unsigned char)GFX_R(c); v[1] = (unsigned char)GFX_G(c);
            v[2] = (unsigned char)GFX_B(c); v[3] = (unsigned char)GFX_A(c);
            if (!v[3]) v[0] = v[1] = v[2] = 0;             /* স্বচ্ছ পিক্সেলের রং শূন্য — ভালো সংকোচন */
            for (k = 0; k < 4; k++) r[1 + x * 4 + k] = v[k];
        }
        for (x = w * 4; x > 4; x--) r[x] = (unsigned char)(r[x] - r[x - 4]);   /* ডান থেকে বাঁয়ে Sub */
    }
    return 0;
}

static int export_apng(const char *path)
{
    int ow = ex_w > 0 ? ex_w : g_w, oh = ex_h > 0 ? ex_h : g_h, fi, ok = 0;
    size_t rawlen = (1 + (size_t)ow * 4) * (size_t)oh;
    unsigned char *raw = (unsigned char *)malloc(rawlen), ihdr[13], actl[8], fctl[26], *fd;
    uint32_t *sc = (uint32_t *)malloc((size_t)ow * oh * 4), seq = 0;
    FILE *f;
    if (!raw || !sc) { free(raw); free(sc); return -1; }
    f = fopen(path, "wb");
    if (!f) { free(raw); free(sc); return -1; }
    {
        static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
        fwrite(sig, 1, 8, f);
    }
    be32(ihdr, (uint32_t)ow); be32(ihdr + 4, (uint32_t)oh);
    ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    png_chunk(f, "IHDR", ihdr, 13);
    be32(actl, (uint32_t)g_nf); be32(actl + 4, 0);           /* অসীম বার */
    png_chunk(f, "acTL", actl, 8);
    for (fi = 0; fi < g_nf && !ok; fi++) {
        struct zout z;
        scale_rgba(g_fr[fi], g_w, g_h, sc, ow, oh);
        png_rgba_rows(sc, ow, oh, raw);
        if (zlib_compress(raw, rawlen, &z) != 0) { free(z.b); ok = -1; break; }
        be32(fctl, seq++); be32(fctl + 4, (uint32_t)ow); be32(fctl + 8, (uint32_t)oh);
        be32(fctl + 12, 0); be32(fctl + 16, 0);
        fctl[20] = (unsigned char)(g_delay >> 8); fctl[21] = (unsigned char)(g_delay & 255);
        fctl[22] = 0; fctl[23] = 100;                          /* দেরি = g_delay/100 সেকেন্ড */
        fctl[24] = 0; fctl[25] = 0;                            /* dispose none, blend source (পুরো ফ্রেম বদল) */
        png_chunk(f, "fcTL", fctl, 26);
        if (fi == 0) {
            png_chunk(f, "IDAT", z.b, (uint32_t)z.n);
        } else {
            fd = (unsigned char *)malloc(z.n + 4);
            if (!fd) { free(z.b); ok = -1; break; }
            be32(fd, seq++);
            memcpy(fd + 4, z.b, z.n);
            png_chunk(f, "fdAT", fd, (uint32_t)(z.n + 4));
            free(fd);
        }
        free(z.b);
    }
    png_chunk(f, "IEND", NULL, 0);
    if (ferror(f)) ok = -1;
    fclose(f);
    free(raw); free(sc);
    return ok;
}

static int save_png_alpha(int fi, const char *path)       /* 1.1: সংকুচিত (নিজস্ব deflate, Sub filter) */
{
    size_t rawlen = (1 + (size_t)g_w * 4) * (size_t)g_h;
    unsigned char *raw = (unsigned char *)malloc(rawlen), ihdr[13];
    uint32_t *px = (uint32_t *)malloc((size_t)g_w * g_h * 4);
    struct zout z;
    int y, ok;
    FILE *f;
    if (!raw || !px) { free(raw); free(px); return -1; }
    for (y = 0; y < g_h; y++) memcpy(px + y * g_w, g_fr[fi]->px + y * g_fr[fi]->stride, (size_t)g_w * 4);
    png_rgba_rows(px, g_w, g_h, raw);
    free(px);
    if (zlib_compress(raw, rawlen, &z) != 0) { free(raw); free(z.b); return -1; }
    free(raw);
    f = fopen(path, "wb");
    if (!f) { free(z.b); return -1; }
    {
        static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
        fwrite(sig, 1, 8, f);
    }
    be32(ihdr, (uint32_t)g_w); be32(ihdr + 4, (uint32_t)g_h);
    ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
    png_chunk(f, "IHDR", ihdr, 13);
    png_chunk(f, "IDAT", z.b, (uint32_t)z.n);
    png_chunk(f, "IEND", NULL, 0);
    ok = ferror(f) ? -1 : 0;
    fclose(f);
    free(z.b);
    return ok;
}

/* ---------- প্রজেক্ট ফাইল (.roza) ---------- */
static int project_save(const char *path)
{
    int32_t hdr[5];
    int i, y, ok;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    hdr[0] = ROZA_MAGIC; hdr[1] = g_w; hdr[2] = g_h; hdr[3] = g_nf; hdr[4] = g_delay;
    fwrite(hdr, sizeof(int32_t), 5, f);
    for (i = 0; i < g_nf; i++)
        for (y = 0; y < g_h; y++)
            fwrite(g_fr[i]->px + y * g_fr[i]->stride, 4, (size_t)g_w, f);
    ok = ferror(f) ? -1 : 0;
    fclose(f);
    return ok;
}

static int project_load(const char *path)
{
    int32_t hdr[5];
    int i, y, w, h, n;
    gfx_surface *nf[MAXF];
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fread(hdr, sizeof(int32_t), 5, f) != 5 || hdr[0] != ROZA_MAGIC) { fclose(f); return -2; }
    w = hdr[1]; h = hdr[2]; n = hdr[3];
    if (w < 1 || w > MAXW || h < 1 || h > MAXW || n < 1 || n > MAXF) { fclose(f); return -2; }
    for (i = 0; i < n; i++) {
        nf[i] = gfx_surface_new(w, h);
        if (!nf[i]) { while (i-- > 0) gfx_surface_free(nf[i]); fclose(f); return -1; }
        for (y = 0; y < h; y++)
            if (fread(nf[i]->px + y * nf[i]->stride, 4, (size_t)w, f) != (size_t)w) {
                for (; i >= 0; i--) gfx_surface_free(nf[i]);
                fclose(f);
                return -2;
            }
    }
    fclose(f);
    undo_clear();
    frames_free();
    g_w = w; g_h = h; g_nf = n;
    for (i = 0; i < n; i++) g_fr[i] = nf[i];
    g_delay = clampi(hdr[4], 2, 100);
    g_cur = 0; g_zoom = 0; g_play_on = 0; g_drag = 0; g_ts = 0;
    return 0;
}

/* ---------- ইমপোর্ট ---------- */
static void paste_fit(gfx_surface *dst, const gfx_surface *im, int keep_alpha_fix)
{
    int fw = g_w, fh = im->h * g_w / im->w, ox, oy, x, y;
    if (fh > g_h) { fh = g_h; fw = im->w * g_h / im->h; }
    if (fw < 1) fw = 1;
    if (fh < 1) fh = 1;
    ox = (g_w - fw) / 2; oy = (g_h - fh) / 2;
    for (y = 0; y < fh; y++)
        for (x = 0; x < fw; x++) {
            uint32_t c = im->px[(y * im->h / fh) * im->stride + (x * im->w / fw)];
            if (keep_alpha_fix) c |= 0xFF000000u;
            dst->px[(oy + y) * dst->stride + ox + x] = c;
        }
}

static void err_msg(const char *title, const char *what);

/* ---------- ইমপোর্ট (rozPaint 1.1: যেকোনো ছবি, অ্যানিমেটেড GIF-এর সব ফ্রেম, নম্বর-দেওয়া ছবির সারি) ---------- */
static int g_maxw = MAXW;                                     /* -c (জানালা ছাড়া রূপান্তর) = ২০৪৮ */
static int g_cli = 0;
static void fit512(int w, int h, int *nw, int *nh)            /* অনুপাত ঠিক রেখে ৫১২-এর (-c: ২০৪৮) ভেতরে */
{
    *nw = w; *nh = h;
    if (*nw > g_maxw) { *nh = (int)((long)*nh * g_maxw / *nw); *nw = g_maxw; }
    if (*nh > g_maxw) { *nw = (int)((long)*nw * g_maxw / *nh); *nh = g_maxw; }
    if (*nw < 1) *nw = 1;
    if (*nh < 1) *nh = 1;
}

/* ছবি (বা GIF-এর সব ফ্রেম) পড়া — ims-এ n টা, delay_ms (GIF হলে প্রথম ফ্রেমের দেরি, নইলে 0) */
static int load_any(const char *path, gfx_surface ***ims, int *delay_ms)
{
    *ims = NULL;
    *delay_ms = 0;
    if (ext_is(path, ".gif")) {
        int *dl = NULL, n = gfx_load_gif_anim(path, ims, &dl);
        if (n > 0) { *delay_ms = dl[0]; free(dl); return n; }
    }
    {
        gfx_surface *im = gfx_load_image(path);
        if (!im) return 0;
        *ims = (gfx_surface **)malloc(sizeof(gfx_surface *));
        if (!*ims) { gfx_surface_free(im); return 0; }
        (*ims)[0] = im;
        return 1;
    }
}

static void free_list(gfx_surface **ims, int n)
{
    int i;
    for (i = 0; i < n; i++) if (ims[i]) gfx_surface_free(ims[i]);
    free(ims);
}

/* ims-কে ফ্রেম হিসেবে বর্তমান ফ্রেমের পরে বসানো। replace = নতুন প্রজেক্ট, ক্যানভাস ছবির মাপে (প্রশ্ন নয়) */
static void import_list(gfx_surface **ims, int n, int fix, int replace, int delay_ms)
{
    int i, added = 0, nw, nh, skipped = 0;
    if (n < 1) return;
    fit512(ims[0]->w, ims[0]->h, &nw, &nh);
    if (replace) {
        project_new(nw, nh);
    } else if (ims[0]->w != g_w || ims[0]->h != g_h) {
        char msg[320];
        int r;
        snprintf(msg, sizeof msg,
                 "Image is %dx%d%s, canvas is %dx%d.\n\nYes = make the canvas %dx%d%s\n"
                 "No = fit the image inside the canvas\nCancel = do nothing",
                 ims[0]->w, ims[0]->h, n > 1 ? " (all frames)" : "", g_w, g_h, nw, nh,
                 (nw != ims[0]->w || nh != ims[0]->h) ? " (largest size up to 512, same shape)" : "");
        r = ui_msgbox("Import image", msg, UI_MB_YESNOCANCEL | UI_MB_QUESTION);
        if (r == UI_CANCEL) return;
        if (r == UI_YES) canvas_resize(nw, nh);
    }
    if (delay_ms > 0 && (replace || n > 1)) g_delay = clampi(delay_ms / 10, 2, 100);
    undo_clear();
    for (i = 0; i < n; i++) {
        gfx_surface *nf;
        if (g_nf >= MAXF) { skipped = n - i; break; }
        nf = gfx_surface_new(g_w, g_h);
        if (!nf) break;
        paste_fit(nf, ims[i], fix);
        if (frame_insert(g_cur + 1, nf)) { g_cur++; added++; }
        else { gfx_surface_free(nf); break; }
    }
    if (replace && added > 0 && g_nf > added) {               /* project_new-এর খালি ফ্রেম সরানো */
        gfx_surface_free(g_fr[0]);
        for (i = 0; i < g_nf - 1; i++) g_fr[i] = g_fr[i + 1];
        g_fr[--g_nf] = NULL;
        g_cur = 0;
    }
    if (skipped) {
        char m[120];
        snprintf(m, sizeof m, "%d frame(s) were not added (max %d frames).", skipped, MAXF);
        if (g_cli) fprintf(stderr, "rozpaint: %s\n", m);
        else ui_msgbox("Import", m, UI_MB_OK | UI_MB_WARN);
    }
}

static void import_image(void)
{
    char path[512];
    gfx_surface **ims;
    int n, dl;
    if (g_nf >= MAXF) { ui_msgbox("Import", "Too many frames (max 64).", UI_MB_OK | UI_MB_WARN); return; }
    snprintf(path, sizeof path, "%s/", roz_home(""));
    if (!ui_filedlg("Import image", path, sizeof path, 0)) return;
    n = load_any(path, &ims, &dl);
    if (n < 1) {
        const char *e = gfx_image_error();
        ui_msgbox("Import", e && e[0] ? e : "Could not load this image.", UI_MB_OK | UI_MB_ERROR);
        return;
    }
    import_list(ims, n, ext_is(path, ".bmp") || ext_is(path, ".ppm"), 0, dl);
    free_list(ims, n);
}

/* নম্বর-দেওয়া সারি: প্রথম ফাইল বাছাই (যেমন walk-001.png) → walk-002.png, -003 ... যতক্ষণ আছে */
static void import_sequence(void)
{
    char path[512], pre[512], name[600];
    const char *dot, *d0;
    gfx_surface *ims[MAXF];
    int n = 0, num, width, i;
    snprintf(path, sizeof path, "%s/", roz_home(""));
    if (!ui_filedlg("Import image sequence (choose the first file)", path, sizeof path, 0)) return;
    dot = strrchr(path, '.');
    if (!dot) dot = path + strlen(path);
    d0 = dot;
    while (d0 > path && d0[-1] >= '0' && d0[-1] <= '9') d0--;
    if (d0 == dot) {
        ui_msgbox("Import sequence", "The file name must end in a number, like walk-001.png.", UI_MB_OK | UI_MB_WARN);
        return;
    }
    width = (int)(dot - d0);
    num = atoi(d0);
    memcpy(pre, path, (size_t)(d0 - path));
    pre[d0 - path] = 0;
    for (i = 0; n < MAXF; i++) {
        gfx_surface *im;
        snprintf(name, sizeof name, "%s%0*d%s", pre, width, num + i, dot);
        im = gfx_load_image(name);
        if (!im) break;
        ims[n++] = im;
    }
    if (!n) { err_msg("Import sequence", "Could not load the first image."); return; }
    {
        gfx_surface **list = (gfx_surface **)malloc((size_t)n * sizeof(*list));
        if (!list) { for (i = 0; i < n; i++) gfx_surface_free(ims[i]); return; }
        for (i = 0; i < n; i++) list[i] = ims[i];
        import_list(list, n, ext_is(path, ".bmp") || ext_is(path, ".ppm"), 0, 0);
        free_list(list, n);
    }
}

/* রপ্তানির মাপ আর (GIF হলে) স্বচ্ছতা, পটভূমির রং, dithering — শেষ বাছাই মনে থাকে */
static int ex_cw, ex_ch;
static int export_options(const char *title, int gif)
{
    char b[40], *p;
    int w, h, r;
    if (ex_cw != g_w || ex_ch != g_h) { ex_w = g_w; ex_h = g_h; ex_cw = g_w; ex_ch = g_h; }
    snprintf(b, sizeof b, "%dx%d", ex_w, ex_h);
    if (!ui_inputbox(title, "Size in pixels: WIDTHxHEIGHT (1-2048),\nor one number = width, same shape:", b, sizeof b))
        return 0;
    w = atoi(b);
    p = strchr(b, 'x');
    if (!p) p = strchr(b, 'X');
    h = p ? atoi(p + 1) : (int)((long)w * g_h / g_w);
    if (w < 1 || w > 2048 || h < 1 || h > 2048) {
        ui_msgbox(title, "Size must be between 1 and 2048.", UI_MB_OK | UI_MB_WARN);
        return 0;
    }
    ex_w = w; ex_h = h;
    if (!gif) return 1;
    r = ui_msgbox(title, "Transparent background?\n\nYes = transparent pixels stay transparent\n"
                  "No = fill them with a background colour\n\n"
                  "GIF has no half-transparency: soft edges are mixed with\n"
                  "the background colour. For full opacity use\nFile > Export animated PNG.",
                  UI_MB_YESNOCANCEL | UI_MB_QUESTION);
    if (r == UI_CANCEL) return 0;
    ex_transp = (r == UI_YES);
    snprintf(b, sizeof b, "#%06X", (unsigned)(ex_matte & 0xFFFFFFu));
    if (!ui_inputbox(title, ex_transp ? "Edge colour for soft edges (#RRGGBB):" : "Background colour (#RRGGBB):",
                     b, sizeof b))
        return 0;
    p = b[0] == '#' ? b + 1 : b;
    ex_matte = (uint32_t)strtoul(p, NULL, 16) & 0xFFFFFFu;
    r = ui_msgbox(title, "Dither colours?\n\nOnly used when the animation has more than 255 colours\n"
                  "(photos): Yes = smoother gradients, No = flat areas.",
                  UI_MB_YESNOCANCEL | UI_MB_QUESTION);
    if (r == UI_CANCEL) return 0;
    ex_dither = (r == UI_YES);
    return 1;
}

/* কমান্ড লাইন: rozpaint FILE (.roza = প্রজেক্ট, বাকি = ছবি/GIF → নতুন প্রজেক্ট সেই মাপে) */
static void open_arg(const char *path)
{
    gfx_surface **ims;
    int n, dl;
    if (ext_is(path, ".roza")) {
        if (project_load(path) == 0) snprintf(g_proj_path, sizeof g_proj_path, "%s", path);
        return;
    }
    n = load_any(path, &ims, &dl);
    if (n > 0) {
        import_list(ims, n, ext_is(path, ".bmp") || ext_is(path, ".ppm"), 1, dl);
        free_list(ims, n);
    }
}

/* zoom: শতাংশের ধাপ */
static const int ZLV[] = { 10, 25, 33, 50, 67, 100, 200, 300, 400, 600, 800, 1200, 1600, 2400, 3200 };
#define NZLV ((int)(sizeof(ZLV) / sizeof(ZLV[0])))
static int fit_pct(int aw, int ah)                             /* জায়গায় আঁটে এমন সবচেয়ে বড় ধাপ */
{
    int i;
    for (i = NZLV - 1; i > 0; i--)
        if ((long)g_w * ZLV[i] / 100 <= aw && (long)g_h * ZLV[i] / 100 <= ah) return ZLV[i];
    return ZLV[0];
}
static int zoom_step(int z, int dir)
{
    int i;
    if (dir > 0) { for (i = 0; i < NZLV; i++) if (ZLV[i] > z) return ZLV[i]; return ZLV[NZLV - 1]; }
    for (i = NZLV - 1; i >= 0; i--) if (ZLV[i] < z) return ZLV[i];
    return ZLV[0];
}

/* ---------- ডায়ালগ ---------- */
static int ask_size(const char *title, int *w, int *h)
{
    char bw[16], bh[16];
    int nw, nh;
    snprintf(bw, sizeof bw, "%d", *w);
    snprintf(bh, sizeof bh, "%d", *h);
    if (!ui_inputbox(title, "Width (1-512):", bw, sizeof bw)) return 0;
    if (!ui_inputbox(title, "Height (1-512):", bh, sizeof bh)) return 0;
    nw = atoi(bw); nh = atoi(bh);
    if (nw < 1 || nw > MAXW || nh < 1 || nh > MAXW) {
        ui_msgbox(title, "Size must be between 1 and 512.", UI_MB_OK | UI_MB_WARN);
        return 0;
    }
    *w = nw; *h = nh;
    return 1;
}

static void show_help(void)
{
    ui_msgbox("rozPaint \xe2\x80\x94 Help",
        "ROZPAINT \xe2\x80\x94 transparent canvas + GIF animation\n\n"
        "The checkerboard means transparent. Alpha slider = pixel opacity.\n"
        "Right mouse button erases (makes transparent) with the current tool.\n\n"
        "TOOLS\n"
        "P pencil   L line   R rectangle   O ellipse\n"
        "F fill     E eraser   I colour picker\n\n"
        "KEYS\n"
        "Space           Play / stop animation\n"
        ", and .         Previous / next frame\n"
        "[ and ]         Brush size\n"
        "+ and -         Zoom\n"
        "G               Grid\n"
        "Ctrl+Z          Undo\n"
        "Ctrl+N / O / S  New / open / save project\n"
        "Ctrl+E          Export animated GIF\n"
        "Ctrl+Q          Exit\n\n"
        "IMPORT (File menu)\n"
        "Any image: png jpg gif bmp tga ppm. An animated GIF brings\n"
        "all its frames. Image sequence: choose walk-001.png and\n"
        "walk-002.png, -003 ... come too. Canvas up to 512x512.\n\n"
        "EXPORT\n"
        "GIF: any size (1-2048), transparent or a background colour,\n"
        "a good palette for photos (more than 255 colours) with\n"
        "optional dithering. GIF supports only fully transparent or\n"
        "fully opaque pixels: alpha below 128 becomes transparent,\n"
        "soft edges are mixed with the edge colour.\n"
        "Animated PNG (APNG) and PNG keep full alpha (opacity).\n\n"
        "NOTES\n"
        "Frame add/delete/move cannot be undone.\n"
        "Command line: rozpaint FILE (image, GIF or .roza).",
        UI_MB_OK | UI_MB_INFO);
}

static void show_about(void)
{
    ui_msgbox("About rozPaint",
        "rozPaint 1.1\nTransparent image editor and GIF animator for rozOS.\nrozOS.org",
        UI_MB_OK | UI_MB_INFO);
}

static void err_msg(const char *title, const char *what)
{
    ui_msgbox(title, what, UI_MB_OK | UI_MB_ERROR);
}

/* ---------- মেনু ---------- */
static const struct ui_menuitem file_items[] = {
    { "New...", "Ctrl+N", 1 }, { "Open project...", "Ctrl+O", 2 }, { "Save project...", "Ctrl+S", 3 },
    { "-", NULL, 0 },
    { "Import image as frame...", "F3", 4 }, { "Import image sequence...", NULL, 40 },
    { "-", NULL, 0 },
    { "Export animated GIF...", "Ctrl+E", 5 }, { "Export animated PNG...", NULL, 41 },
    { "Export frame as PNG...", "F6", 6 },
    { "Export all frames as PNG...", NULL, 7 },
    { "-", NULL, 0 },
    { "Exit", "Ctrl+Q", 8 }
};
static const struct ui_menuitem edit_items[] = {
    { "Undo", "Ctrl+Z", 10 }, { "Clear frame", "F8", 11 }, { "-", NULL, 0 },
    { "Flip horizontal", NULL, 12 }, { "Flip vertical", NULL, 13 }, { "-", NULL, 0 },
    { "Canvas size...", "F4", 14 }
};
static const struct ui_menuitem frame_items[] = {
    { "Add blank frame", "F2", 20 }, { "Duplicate frame", NULL, 21 }, { "Delete frame", NULL, 22 },
    { "Move frame left", NULL, 23 }, { "Move frame right", NULL, 24 }, { "-", NULL, 0 },
    { "Play / Stop", "F5", 25 }
};
static const struct ui_menuitem help_items[] = { { "Help", "F1", 30 }, { "About", NULL, 31 } };
static const struct ui_menu menus[] = {
    { "File", file_items, 13 }, { "Edit", edit_items, 7 },
    { "Frame", frame_items, 7 }, { "Help", help_items, 2 }
};

/* ---------- কাজ ---------- */
static void do_action(ui_ctx *u, int act)
{
    char path[512];
    int w, h, i;
    gfx_surface *n;
    if (!act) return;
    g_dirty = 1;
    switch (act) {
    case 1:
        w = g_w; h = g_h;
        if (!ask_size("New project", &w, &h)) break;
        if (ui_msgbox("New project", "Discard the current project?", UI_MB_YESNO | UI_MB_QUESTION) != UI_YES) break;
        project_new(w, h);
        g_proj_path[0] = 0;
        break;
    case 2:
        if (g_proj_path[0]) snprintf(path, sizeof path, "%s", g_proj_path);
        else snprintf(path, sizeof path, "%s/", roz_home(""));
        if (!ui_filedlg("Open project", path, sizeof path, 0)) break;
        i = project_load(path);
        if (i == 0) snprintf(g_proj_path, sizeof g_proj_path, "%s", path);
        else err_msg("Open project", i == -2 ? "Not a valid rozPaint project file." : "Could not open the file.");
        break;
    case 3:
        snprintf(path, sizeof path, "%s", g_proj_path[0] ? g_proj_path : roz_home("project.roza"));
        if (!ui_filedlg("Save project", path, sizeof path, 1)) break;
        if (project_save(path) == 0) snprintf(g_proj_path, sizeof g_proj_path, "%s", path);
        else err_msg("Save project", "Could not write the file.");
        break;
    case 4: import_image(); break;
    case 5:
        if (!export_options("Export animated GIF", 1)) break;
        snprintf(path, sizeof path, "%s", roz_home("animation.gif"));
        if (!ui_filedlg("Export animated GIF", path, sizeof path, 1)) break;
        if (export_gif(path) == 0) {
            char m[200];
            snprintf(m, sizeof m, "Saved %d frame(s), %dx%d, %d colours%s%s.", g_nf, ex_w, ex_h, ex_ncol,
                     gexact ? "" : " (more than 255: best palette chosen", gexact ? "" : (ex_dither ? ", dithered)" : ")"));
            ui_msgbox("Export GIF", m, UI_MB_OK | UI_MB_INFO);
        } else err_msg("Export GIF", "Could not write the file.");
        break;
    case 40: import_sequence(); break;
    case 41:
        if (!export_options("Export animated PNG", 0)) break;
        snprintf(path, sizeof path, "%s", roz_home("animation.png"));
        if (!ui_filedlg("Export animated PNG (full opacity)", path, sizeof path, 1)) break;
        if (export_apng(path) == 0) {
            char m[200];
            snprintf(m, sizeof m, "Saved %d frame(s), %dx%d, with full transparency.\n"
                     "Web browsers play it; most viewers show the first frame.", g_nf, ex_w, ex_h);
            ui_msgbox("Export animated PNG", m, UI_MB_OK | UI_MB_INFO);
        } else err_msg("Export animated PNG", "Could not write the file.");
        break;
    case 6:
        snprintf(path, sizeof path, "%s", roz_home("image.png"));
        if (!ui_filedlg("Export frame as PNG", path, sizeof path, 1)) break;
        if (save_png_alpha(g_cur, path) == 0)
            ui_msgbox("Export PNG", "Saved (with transparency).", UI_MB_OK | UI_MB_INFO);
        else err_msg("Export PNG", "Could not write the file.");
        break;
    case 7: {
        char base[512], name[560];
        int fail = 0;
        snprintf(path, sizeof path, "%s", roz_home("frame.png"));
        if (!ui_filedlg("Export all frames as PNG", path, sizeof path, 1)) break;
        snprintf(base, sizeof base, "%s", path);
        if (ext_is(base, ".png")) base[strlen(base) - 4] = 0;
        for (i = 0; i < g_nf; i++) {
            snprintf(name, sizeof name, "%s-%03d.png", base, i + 1);
            if (save_png_alpha(i, name) != 0) fail = 1;
        }
        if (fail) err_msg("Export PNG", "Some files could not be written.");
        else ui_msgbox("Export PNG", "All frames saved.", UI_MB_OK | UI_MB_INFO);
        break;
    }
    case 8: u->closing = 1; break;
    case 10: undo_pop(); break;
    case 11: undo_push(); memset(g_snap, 0, 0); for (i = 0; i < g_h; i++) memset(g_fr[g_cur]->px + i * g_fr[g_cur]->stride, 0, (size_t)g_w * 4); break;
    case 12: flip_frame(1); break;
    case 13: flip_frame(0); break;
    case 14:
        w = g_w; h = g_h;
        if (ask_size("Canvas size", &w, &h)) canvas_resize(w, h);
        break;
    case 20:
        n = gfx_surface_new(g_w, g_h);
        undo_clear();
        if (frame_insert(g_cur + 1, n)) g_cur++;
        else { if (n) gfx_surface_free(n); ui_msgbox("Frame", "Too many frames (max 64).", UI_MB_OK | UI_MB_WARN); }
        break;
    case 21:
        n = gfx_surface_new(g_w, g_h);
        if (n) copy_surface(n, g_fr[g_cur]);
        undo_clear();
        if (frame_insert(g_cur + 1, n)) g_cur++;
        else { if (n) gfx_surface_free(n); ui_msgbox("Frame", "Too many frames (max 64).", UI_MB_OK | UI_MB_WARN); }
        break;
    case 22:
        if (g_nf <= 1) { ui_msgbox("Frame", "At least one frame must remain.", UI_MB_OK | UI_MB_INFO); break; }
        undo_clear();
        gfx_surface_free(g_fr[g_cur]);
        for (i = g_cur; i < g_nf - 1; i++) g_fr[i] = g_fr[i + 1];
        g_fr[--g_nf] = NULL;
        if (g_cur >= g_nf) g_cur = g_nf - 1;
        break;
    case 23:
        if (g_cur > 0) { n = g_fr[g_cur]; g_fr[g_cur] = g_fr[g_cur - 1]; g_fr[g_cur - 1] = n; g_cur--; undo_clear(); }
        break;
    case 24:
        if (g_cur < g_nf - 1) { n = g_fr[g_cur]; g_fr[g_cur] = g_fr[g_cur + 1]; g_fr[g_cur + 1] = n; g_cur++; undo_clear(); }
        break;
    case 25:
        g_play_on = !g_play_on;
        g_play = g_cur;
        g_last = u->now;
        g_drag = 0;
        break;
    case 30: show_help(); break;
    case 31: show_about(); break;
    }
}

static int tool_btn(ui_ctx *u, int x, int y, int w, int h, const char *label, int sel)
{
    if (sel) {
        ui_button(u->s, x, y, w, h, label, UI_DOWN);
        return ui_clicked(u, x, y, w, h);
    }
    return ui_do_button(u, x, y, w, h, label);
}

/* ---------- জানালা ছাড়া রূপান্তর: rozpaint -c IN OUT [বিকল্প] ----------
 * IN: যেকোনো ছবি (png jpg gif bmp tga ppm; অ্যানিমেটেড GIF-এর সব ফ্রেম) বা .roza
 * OUT: .gif (অ্যানিমেটেড GIF) বা .png (APNG — পুরো opacity; এক ফ্রেম হলে সাধারণ PNG-এর মতোই খোলে) */
static int cli_convert(int argc, char **argv)
{
    const char *in = argv[2], *out = argv[3];
    int i, r;
    g_cli = 1;
    g_maxw = 2048;
    ex_transp = 1; ex_dither = 1; ex_matte = 0xFFFFFFu;
    project_new(1, 1);
    open_arg(in);
    if (g_nf < 1 || (g_w == 1 && g_h == 1 && !ext_is(in, ".roza"))) {
        fprintf(stderr, "rozpaint: cannot read %s (%s)\n", in, gfx_image_error() ? gfx_image_error() : "?");
        return 1;
    }
    ex_w = g_w; ex_h = g_h;
    for (i = 4; i < argc; i++) {
        if (!strcmp(argv[i], "-s") && i + 1 < argc) {
            char *p;
            ex_w = atoi(argv[++i]);
            p = strchr(argv[i], 'x');
            ex_h = p ? atoi(p + 1) : (int)((long)ex_w * g_h / g_w);
        } else if (!strcmp(argv[i], "-o")) ex_transp = 0;
        else if (!strcmp(argv[i], "-n")) ex_dither = 0;
        else if (!strcmp(argv[i], "-b") && i + 1 < argc) {
            const char *p = argv[++i];
            if (*p == '#') p++;
            ex_matte = (uint32_t)strtoul(p, NULL, 16) & 0xFFFFFFu;
        } else if (!strcmp(argv[i], "-d") && i + 1 < argc) g_delay = clampi(atoi(argv[++i]) / 10, 2, 100);
        else { fprintf(stderr, "rozpaint: unknown option %s\n", argv[i]); return 2; }
    }
    if (ex_w < 1 || ex_w > 2048 || ex_h < 1 || ex_h > 2048) { fprintf(stderr, "rozpaint: size 1-2048\n"); return 2; }
    if (ext_is(out, ".gif")) r = export_gif(out);
    else if (ext_is(out, ".png")) r = export_apng(out);
    else { fprintf(stderr, "rozpaint: OUT must end in .gif or .png\n"); return 2; }
    if (r != 0) { fprintf(stderr, "rozpaint: cannot write %s\n", out); return 1; }
    printf("%s: %d frame(s), %dx%d", out, g_nf, ex_w, ex_h);
    if (ext_is(out, ".gif")) printf(", %d colours%s", ex_ncol, gexact ? "" : (ex_dither ? " (dithered)" : ""));
    printf("\n");
    frames_free();
    return 0;
}

/* ---------- main ---------- */
int main(int argc, char **argv)
{
    ui_ctx ui;
    ui_ctx *u = &ui;

    if (argc >= 2 && (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help"))) {
        printf("rozpaint [FILE]                  open an image, GIF or .roza project\n"
               "rozpaint -c IN OUT [options]     convert without a window\n"
               "  IN : png jpg gif bmp tga ppm (all frames of an animated GIF) or .roza\n"
               "  OUT: .gif (animated GIF) or .png (animated PNG, full transparency)\n"
               "  -s WxH   size (1-2048; -s W keeps the shape)   -o  no transparency\n"
               "  -b RRGGBB background/edge colour   -n  no dithering   -d MS  ms per frame\n");
        return 0;
    }
    if (argc >= 4 && !strcmp(argv[1], "-c")) return cli_convert(argc, argv);

    if (gfx_init_window(APP_NAME, WIN_W, WIN_H) < 0) {
        fprintf(stderr, "rozpaint: needs the rozOS desktop\n");
        return 1;
    }
    ui_init(u);
    ui_ask_before_close(u, 1);
    project_new(64, 64);
    if (g_nf == 0) { gfx_quit(); return 1; }
    if (argc > 1) open_arg(argv[1]);                 /* 1.1: rozpaint FILE */

    while (ui_run(u)) {
        gfx_surface *s = u->s;
        const struct ui_theme *th = ui_theme_get();
        int W = u->w, H = u->h, oy = UI_MENUBAR_H;
        int act = 0, act2 = 0, i, key;
        int RX = W - RW - 8, BY = H - BH;
        int ax = LW + 20, ay = oy + 8, aw = RX - 8 - ax, ah = BY - 8 - ay;
        int maxz, zoom, cx0, cy0, cw, ch, hov, ix = 0, iy = 0, playing, vf;
        char buf[160];

        gfx_clear(s, th->window_bg);
        act = ui_menubar(u, 0, 0, W, menus, 4);

        /* ---- অ্যানিমেশন চালানো ---- */
        if (g_play_on && g_nf > 1 && u->now - g_last >= g_delay * 10) {
            g_last = u->now;
            g_play = (g_play + 1) % g_nf;
        }
        u->tick_ms = g_play_on ? (g_delay * 10 < 20 ? 20 : g_delay * 10) : 0;
        playing = g_play_on;
        if (g_cur >= g_nf) g_cur = g_nf - 1;
        if (g_play >= g_nf) g_play = 0;
        vf = playing ? g_play : g_cur;

        /* ---- জুম আর ক্যানভাসের জায়গা ---- */
        if (aw < 1) aw = 1;
        if (ah < 1) ah = 1;
        maxz = fit_pct(aw, ah);                      /* 1.1: শতাংশ — বড় ক্যানভাস ছোট করে দেখা যায় */
        if (g_zoom <= 0) g_zoom = maxz;
        g_zoom = clampi(g_zoom, ZLV[0], maxz);
        zoom = g_zoom;
        cw = (int)((long)g_w * zoom / 100); ch = (int)((long)g_h * zoom / 100);
        if (cw < 1) cw = 1;
        if (ch < 1) ch = 1;
        cx0 = ax + (aw - cw) / 2; cy0 = ay + (ah - ch) / 2;
        if (cx0 < 0) cx0 = 0;
        if (cy0 < 0) cy0 = 0;

        /* ---- ক্যানভাসে মাউস ---- */
        hov = !playing && ui_hover(u, cx0, cy0, cw, ch);
        if (hov) {
            ix = clampi((u->mx - cx0) * g_w / cw, 0, g_w - 1);
            iy = clampi((u->my - cy0) * g_h / ch, 0, g_h - 1);
        }
        if (!playing) {
            gfx_surface *f = g_fr[g_cur];
            uint32_t dc;
            if (!g_drag && hov && (u->pressed || u->rpressed)) {
                g_erase = (u->rpressed && !u->pressed);
                dc = (g_tool == T_ERASER || g_erase) ? 0u : cur_color();
                if (g_tool == T_PICK) {
                    uint32_t c = f->px[iy * f->stride + ix];
                    col_r = (int)GFX_R(c); col_g = (int)GFX_G(c); col_b = (int)GFX_B(c); col_a = (int)GFX_A(c);
                    if (col_a == 0) col_a = 255;
                    g_dirty = 1;
                } else {
                    undo_push();
                    if (g_tool == T_FILL) {
                        flood_fill(f, ix, iy, dc);
                    } else {
                        for (i = 0; i < g_h; i++) memcpy(g_snap + i * g_w, f->px + i * f->stride, (size_t)g_w * 4);
                        g_drag = 1;
                        g_sx = g_lx = ix; g_sy = g_ly = iy;
                        if (g_tool == T_PENCIL || g_tool == T_ERASER) dab(f, ix, iy, g_brush, dc);
                        else draw_shape(f, g_tool, ix, iy, ix, iy, dc);
                    }
                }
            } else if (g_drag) {
                int mx2 = clampi((u->mx - cx0) * g_w / cw, 0, g_w - 1);
                int my2 = clampi((u->my - cy0) * g_h / ch, 0, g_h - 1);
                if (u->mx < cx0) mx2 = 0;
                if (u->my < cy0) my2 = 0;
                dc = (g_tool == T_ERASER || g_erase) ? 0u : cur_color();
                if (g_tool == T_PENCIL || g_tool == T_ERASER) {
                    line_brush(f, g_lx, g_ly, mx2, my2, g_brush, dc);
                } else {
                    for (i = 0; i < g_h; i++) memcpy(f->px + i * f->stride, g_snap + i * g_w, (size_t)g_w * 4);
                    draw_shape(f, g_tool, g_sx, g_sy, mx2, my2, dc);
                }
                g_lx = mx2; g_ly = my2;
                if (!(u->buttons & (GFX_BUTTON_LEFT | GFX_BUTTON_RIGHT))) g_drag = 0;
            }
        }

        /* ---- ক্যানভাস আঁকা ---- */
        gfx_rect(s, cx0 - 1, cy0 - 1, cw + 2, ch + 2, th->text_dim);
        draw_frame(s, cx0, cy0, cw, ch, 3, vf, (g_onion && !playing && g_cur > 0) ? g_cur - 1 : -1);
        if (g_grid && zoom >= 600 && !playing) {
            for (i = 1; i < g_w; i++) gfx_fill_rect_alpha(s, cx0 + i * cw / g_w, cy0, 1, ch, GFX_RGBA(0, 0, 0, 40));
            for (i = 1; i < g_h; i++) gfx_fill_rect_alpha(s, cx0, cy0 + i * ch / g_h, cw, 1, GFX_RGBA(0, 0, 0, 40));
        }

        /* ---- বাঁ প্যানেল: টুল ---- */
        {
            int y = oy + 8;
            for (i = 0; i < T_COUNT; i++, y += 30)
                if (tool_btn(u, 8, y, LW, 26, TOOL_BTN[i], g_tool == i)) { g_tool = i; g_dirty = 1; }
            y += 6;
            if (ui_do_check(u, 8, y, "Filled shapes", &g_fill)) g_dirty = 1;
            y += 24;
            if (ui_do_check(u, 8, y, "Grid (G)", &g_grid)) g_dirty = 1;
            y += 24;
            if (ui_do_check(u, 8, y, "Onion skin", &g_onion)) g_dirty = 1;
            y += 30;
            snprintf(buf, sizeof buf, "Brush: %d", g_brush);
            ui_label(s, 8, y, buf, th->text);
            y += 20;
            if (ui_do_slider(u, 8, y, LW, &g_brush, 1, 16)) g_dirty = 1;
            y += 34;
            snprintf(buf, sizeof buf, "Zoom: %d%%", zoom);
            ui_label(s, 8, y, buf, th->text);
            y += 20;
            if (ui_do_button(u, 8, y, 50, 26, "-")) { g_zoom = zoom_step(zoom, -1); g_dirty = 1; }
            if (ui_do_button(u, 8 + 58, y, 50, 26, "+")) { g_zoom = zoom_step(zoom, 1); g_dirty = 1; }
        }

        /* ---- ডান প্যানেল: রং ---- */
        {
            int y = oy + 8, x = RX, k, px, py;
            int *chan[4];
            static const char *cname[4] = { "R", "G", "B", "A" };
            chan[0] = &col_r; chan[1] = &col_g; chan[2] = &col_b; chan[3] = &col_a;
            ui_label(s, x, y, "Colour", th->text);
            y += 20;
            for (py = 0; py < 40; py += 1) {          /* প্রিভিউ: চেকারবোর্ডের ওপর রং */
                for (px = 0; px < 60; px += 10) {
                    uint32_t cc = ((((px / 10) + (py / 10)) & 1)) ? CHK_B : CHK_A;
                    gfx_fill_rect(s, x + px, y + py, 10, 1, cc);
                }
            }
            gfx_fill_rect_alpha(s, x, y, 60, 40, cur_color());
            gfx_rect(s, x - 1, y - 1, 62, 42, th->text_dim);
            snprintf(buf, sizeof buf, "#%02X%02X%02X a=%d", col_r, col_g, col_b, col_a);
            ui_label(s, x + 68, y + 12, buf, th->text_dim);
            y += 52;
            for (k = 0; k < 4; k++) {
                snprintf(buf, sizeof buf, "%s: %d", cname[k], *chan[k]);
                ui_label(s, x, y, buf, th->text);
                y += 18;
                if (ui_do_slider(u, x, y, RW, chan[k], 0, 255)) g_dirty = 1;
                y += 30;
            }
            ui_label(s, x, y, "Palette", th->text);
            y += 20;
            for (k = 0; k < 16; k++) {
                int sx = x + (k % 8) * 24, sy = y + (k / 8) * 24;
                gfx_fill_rect(s, sx, sy, 22, 22, PAL[k]);
                gfx_rect(s, sx, sy, 22, 22, th->text_dim);
                if (ui_clicked(u, sx, sy, 22, 22)) {
                    col_r = (int)GFX_R(PAL[k]); col_g = (int)GFX_G(PAL[k]); col_b = (int)GFX_B(PAL[k]);
                    col_a = 255;
                    g_dirty = 1;
                }
            }
            y += 56;
            if (ui_do_button(u, x, y, 96, 26, "Transparent")) { col_a = 0; g_dirty = 1; }
            if (ui_do_button(u, x + 100, y, 96, 26, "Opaque")) { col_a = 255; g_dirty = 1; }
        }

        /* ---- নিচের ফিতা: থাম্বনেইল ---- */
        {
            int nvis = (W - 16) / 58, x, tw, th2;
            if (nvis < 1) nvis = 1;
            if (g_cur < g_ts) g_ts = g_cur;
            if (g_cur >= g_ts + nvis) g_ts = g_cur - nvis + 1;
            if (g_ts > g_nf - nvis) g_ts = g_nf - nvis;
            if (g_ts < 0) g_ts = 0;
            if (g_w >= g_h) { tw = 52; th2 = 52 * g_h / g_w; } else { th2 = 52; tw = 52 * g_w / g_h; }
            if (tw < 1) tw = 1;
            if (th2 < 1) th2 = 1;
            for (i = g_ts; i < g_nf && i < g_ts + nvis; i++) {
                x = 8 + (i - g_ts) * 58;
                draw_frame(s, x, BY + 8, tw, th2, 2, i, -1);
                gfx_rect(s, x - 1, BY + 7, tw + 2, th2 + 2, i == g_cur ? th->accent : th->text_dim);
                if (i == g_cur) gfx_rect(s, x - 2, BY + 6, tw + 4, th2 + 4, th->accent);
                snprintf(buf, sizeof buf, "%d", i + 1);
                ui_label(s, x, BY + 8 + 54, buf, th->text_dim);
                if (ui_clicked(u, x, BY + 8, tw, th2)) { g_cur = i; g_play_on = 0; g_dirty = 1; }
            }
        }

        /* ---- নিচের ফিতা: ফ্রেমের বোতাম ---- */
        {
            int y = BY + 84, x = 8;
            if (ui_do_button(u, x, y, 70, 28, "Add"))      act2 = 20;
            x += 74;
            if (ui_do_button(u, x, y, 70, 28, "Copy"))     act2 = 21;
            x += 74;
            if (ui_do_button(u, x, y, 70, 28, "Delete"))   act2 = 22;
            x += 74;
            if (ui_do_button(u, x, y, 70, 28, "< Move"))   act2 = 23;
            x += 74;
            if (ui_do_button(u, x, y, 70, 28, "Move >"))   act2 = 24;
            x += 82;
            if (ui_do_button(u, x, y, 80, 28, g_play_on ? "Stop" : "Play (Space)")) act2 = 25;
            x += 92;
            snprintf(buf, sizeof buf, "Delay: %d ms/frame", g_delay * 10);
            ui_label(s, x, y + 6, buf, th->text);
            x += 160;
            if (ui_do_slider(u, x, y + 4, 160, &g_delay, 2, 100)) g_dirty = 1;
        }

        /* ---- স্ট্যাটাসবার ---- */
        if (hov) snprintf(buf, sizeof buf, "%dx%d  |  Frame %d/%d  |  Zoom %d%%  |  %s  |  x=%d y=%d  |  %d fps",
                          g_w, g_h, g_cur + 1, g_nf, zoom, TOOL_NAME[g_tool], ix, iy, 100 / g_delay);
        else snprintf(buf, sizeof buf, "%dx%d  |  Frame %d/%d  |  Zoom %d%%  |  %s  |  %d fps  |  F1: help",
                      g_w, g_h, g_cur + 1, g_nf, zoom, TOOL_NAME[g_tool], 100 / g_delay);
        ui_statusbar(s, 0, H - 22, W, 22, buf);

        /* ---- কীবোর্ড ---- */
        key = u->key;
        if (!act && !act2 && key) {
            switch (key) {
            case 'p': case 'P': g_tool = T_PENCIL; g_dirty = 1; break;
            case 'l': case 'L': g_tool = T_LINE; g_dirty = 1; break;
            case 'r': case 'R': g_tool = T_RECT; g_dirty = 1; break;
            case 'o': case 'O': g_tool = T_ELLIPSE; g_dirty = 1; break;
            case 'f': case 'F': g_tool = T_FILL; g_dirty = 1; break;
            case 'e': case 'E': g_tool = T_ERASER; g_dirty = 1; break;
            case 'i': case 'I': g_tool = T_PICK; g_dirty = 1; break;
            case 'g': case 'G': g_grid = !g_grid; g_dirty = 1; break;
            case ' ': act2 = 25; break;
            case ',': if (g_cur > 0) { g_cur--; g_play_on = 0; g_dirty = 1; } break;
            case '.': if (g_cur < g_nf - 1) { g_cur++; g_play_on = 0; g_dirty = 1; } break;
            case '[': if (g_brush > 1) { g_brush--; g_dirty = 1; } break;
            case ']': if (g_brush < 16) { g_brush++; g_dirty = 1; } break;
            case '+': case '=': g_zoom = zoom_step(zoom, 1); g_dirty = 1; break;
            case '-': case '_': g_zoom = zoom_step(zoom, -1); g_dirty = 1; break;
            case 17: act = 8; break;                          /* Ctrl+Q */
            case GFX_KEY_ESC: if (g_play_on) { g_play_on = 0; g_dirty = 1; } break;
            default: break;
            }
        }
        if (act) do_action(u, act);
        if (act2) do_action(u, act2);

        if (u->closing) {                                    /* [X], Alt+F4, Ctrl+Q */
            u->closing = 0;
            if (ui_msgbox("Exit", "Do you really want to exit rozPaint?\nUnsaved work will be lost.",
                          UI_MB_YESNO | UI_MB_QUESTION) == UI_YES)
                ui_quit(u);
            g_dirty = 1;
        }
        if (g_dirty) { g_dirty = 0; ui_redraw(u); }
    }
    undo_clear();
    frames_free();
    gfx_quit();
    return 0;
}
