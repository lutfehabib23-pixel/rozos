/* rozOS — paint: মাউস দিয়ে আঁকা (ধাপ ১৩)
 *   বাঁ বোতাম টেনে আঁকা, ডান বোতাম মোছা (সাদা)। ওপরের সারি: রঙ, তুলির মাপ, বালতি (ভরাট),
 *   মুছে ফেলা, সংরক্ষণ।  কী: 1-9 রঙ, [ ] তুলি, f ভরাট, c মোছা, s সংরক্ষণ, q বের হওয়া
 *   paint FILE.bmp    ওই ছবি খুলে আঁকা (সংরক্ষণ সেখানেই); নইলে ~/drawing.bmp
 *   ধাপ ১৪খ: প্রথম সংরক্ষণে (বা S = Save as) ফাইল-ডায়ালগে নাম/ফোল্ডার বাছাই, তারপর
 *   ঠিক হল কিনা বার্তা-বাক্সে; o = অন্য ছবি খোলা (.bmp .png .jpg ...)। সংরক্ষণ BMP-তে।
 *
 * ধাপ ১৯ঘ: Windows Paint-এর মতো (সাদামাটা) — rozui দিয়ে নতুন করে:
 *   মেনু: File (New, Open, Save, Save as, Quit), Edit (Undo, Redo, Clear),
 *         Image (Flip, Rotate, Canvas size), Help
 *   বাঁ পাশে টুল: পেনসিল, তুলি, ইরেজার, বালতি, রং-তোলা, রেখা, আয়তক্ষেত্র, উপবৃত্ত, লেখা;
 *         নিচে মাপ (১/৩/৫/৮; লেখায় ১২–৪৮) আর আকারের ফাঁপা/ভরাট
 *   নিচে ২০টা রঙ: বাঁ-ক্লিক = রং ১, ডান-ক্লিক = রং ২ (ডিফল্ট সাদা — তাই ডান বোতামে
 *         আঁকা = আগের মতো মোছা)
 *   Undo/Redo (Ctrl+Z / Ctrl+Y, ১৬ ধাপ), স্ট্যাটাস বার, বেরোনোর আগে "Save changes?"
 *   সংরক্ষণ: নাম .png হলে PNG, .bmp হলে BMP (ডিফল্ট drawing.png)
 *   পুরোনো সব কী আগের মতো: 1-9 [ ] f c s S o q Esc, চাকা = তুলির মাপ;
 *   নতুন: p পেনসিল, b তুলি, e ইরেজার, i রং-তোলা, l রেখা, r আয়তক্ষেত্র, g উপবৃত্ত, t লেখা,
 *   তীর = বড় ছবি সরানো।
 *
 * ধাপ ২৮ঙ: Windows Paint-এর মতো আরও —
 *   বাছাই (আয়তক্ষেত্র): টেনে সরানো, Ctrl+টানা = কপি, Ctrl+X/C/V, Del, Ctrl+A, Crop,
 *     "Transparent" (রং ২ বাদ দিয়ে বসানো); ক্লিপবোর্ড /tmp/.rozpaint-clip (Paint-গুলোর মধ্যে ভাগ)
 *   নতুন টুল: বাছাই, এয়ারব্রাশ, ম্যাগনিফায়ার; আকার: গোল-কোণা আয়ত, ত্রিভুজ, সমকোণী ত্রিভুজ,
 *     রম্বস, পঞ্চভুজ, ষড়ভুজ, তীর, তারা — ফাঁপা / ভরাট / রেখা + রং ২-এ ভরাট; Shift = বর্গ/বৃত্ত/৪৫°
 *   Zoom ২৫%–৮০০% (Ctrl+চাকা, Ctrl+PgUp/PgDn, Ctrl+0), ৪০০%-এর ওপরে গ্রিড (Ctrl+G)
 *   Image: Resize/Skew (Ctrl+W), Rotate বাঁয়ে/১৮০, Crop, Invert colours, Image properties;
 *     বাছাই থাকলে Flip/Rotate/Resize বাছাইয়ে
 *   Edit colours (RGB/হেক্স) + ১০টা নিজের রং ($HOME/.rozpaint.conf); Paste from file */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <rozgfx.h>
#include <rozui.h>
#include <errno.h>
#include <math.h>

#define TOOLBAR_W 64
#define PALETTE_H 48
#define STATUS_H  22
#define UNDO_MAX  16

enum { T_PENCIL, T_BRUSH, T_ERASER, T_FILL, T_PICK, T_LINE, T_RECT, T_ELLIPSE, T_TEXT,
       /* ২৮ঙ */
       T_SELECT, T_AIRBRUSH, T_MAGNIFY, T_RRECT, T_TRIANGLE, T_RTRIANGLE, T_DIAMOND, T_PENTAGON,
       T_HEXAGON, T_ARROW, T_STAR, T_COUNT };
static const char *tool_names[T_COUNT] = {
    "Pencil", "Brush", "Eraser", "Fill", "Pick colour", "Line", "Rectangle", "Ellipse", "Text",
    "Select (drag to move, Ctrl+drag copies)", "Airbrush", "Magnifier (left: zoom in, right: out)",
    "Rounded rectangle", "Triangle", "Right triangle", "Diamond", "Pentagon", "Hexagon", "Arrow", "Star"
};
static int is_shape(int t) { return t == T_LINE || t == T_RECT || t == T_ELLIPSE || t >= T_RRECT; }

/* প্রথম ৯টা আগের প্যালেটের মতো (1-9 কী) */
static const uint32_t palette[20] = {
    GFX_RGB(0, 0, 0), GFX_RGB(255, 255, 255), GFX_RGB(220, 40, 40), GFX_RGB(250, 150, 30),
    GFX_RGB(250, 220, 40), GFX_RGB(40, 180, 70), GFX_RGB(40, 120, 230), GFX_RGB(140, 70, 200),
    GFX_RGB(120, 80, 40), GFX_RGB(128, 128, 128),
    GFX_RGB(64, 64, 64), GFX_RGB(192, 192, 192), GFX_RGB(255, 150, 160), GFX_RGB(255, 200, 140),
    GFX_RGB(255, 245, 160), GFX_RGB(170, 230, 120), GFX_RGB(130, 210, 240), GFX_RGB(110, 110, 220),
    GFX_RGB(200, 150, 220), GFX_RGB(0, 90, 70)
};
static const int sizes[4] = { 1, 3, 5, 8 };
static const int text_sizes[5] = { 12, 18, 24, 36, 48 };

static gfx_surface *canvas;
static uint32_t color = GFX_RGB(0, 0, 0), color2 = GFX_RGB(255, 255, 255);
static int brush = 3, tool = T_BRUSH, prev_tool = T_BRUSH, shape_fill, text_size = 24;
static char status[160] = "left: colour 1   right: colour 2 (white = erase)   Ctrl+Z undo";
static char path[512] = "/home/drawing.png";
static int named;                       /* ধাপ ১৪খ: নাম বাছাই হয়েছে (বা কমান্ডে দেওয়া) */
static int dirty;                       /* ধাপ ১৯ঘ: সংরক্ষণ না করা বদল */
static int scroll_x, scroll_y;
static gfx_ttf *font;

static gfx_surface *undo_st[UNDO_MAX], *redo_st[UNDO_MAX];
static int undo_n, redo_n;

/* ২৮ঙ */
static ui_ctx *UI;
static int zoom = 100, show_grid;                  /* % */
static int sel_on, sel_float, sel_x, sel_y, sel_w, sel_h, sel_transparent;
static gfx_surface *sel_img;                       /* ভাসমান বাছাই (সরানো/পেস্ট করা) */
static uint32_t custom[10];                        /* Edit colours-এর নিজের রং */
static int ncustom;
static uint32_t fill_other;                        /* রেখা + ভরাট: ভরাটের রং */

/* লেখা টুল: কোথায়, কী লেখা হচ্ছে */
static int text_on, text_x, text_y;
static char text_buf[200];

/* ---------- surface সাহায্য ---------- */

static gfx_surface *copy_surface(const gfx_surface *src)
{
    gfx_surface *d = gfx_surface_new(src->w, src->h);
    if (d) gfx_blit(d, 0, 0, src, 0, 0, -1, -1);
    return d;
}

static void free_stack(gfx_surface **st, int *n)
{
    while (*n > 0) gfx_surface_free(st[--*n]);
}

/* বদলানোর ঠিক আগে ডাকো */
static void push_undo(void)
{
    gfx_surface *c = copy_surface(canvas);
    if (!c) return;
    if (undo_n == UNDO_MAX) {
        gfx_surface_free(undo_st[0]);
        memmove(undo_st, undo_st + 1, sizeof(undo_st[0]) * (UNDO_MAX - 1));
        undo_n--;
    }
    undo_st[undo_n++] = c;
    free_stack(redo_st, &redo_n);
    dirty = 1;
}

static void undo(void)
{
    if (!undo_n) { snprintf(status, sizeof(status), "nothing to undo"); return; }
    if (redo_n == UNDO_MAX) { gfx_surface_free(redo_st[0]); memmove(redo_st, redo_st + 1, sizeof(redo_st[0]) * (UNDO_MAX - 1)); redo_n--; }
    redo_st[redo_n++] = canvas;
    canvas = undo_st[--undo_n];
    dirty = 1;
    snprintf(status, sizeof(status), "undo (%d more)", undo_n);
}

static void redo(void)
{
    if (!redo_n) { snprintf(status, sizeof(status), "nothing to redo"); return; }
    if (undo_n == UNDO_MAX) { gfx_surface_free(undo_st[0]); memmove(undo_st, undo_st + 1, sizeof(undo_st[0]) * (UNDO_MAX - 1)); undo_n--; }
    undo_st[undo_n++] = canvas;
    canvas = redo_st[--redo_n];
    dirty = 1;
    snprintf(status, sizeof(status), "redo");
}

/* ধাপ ৩১গ: 1 = মাপ ইউজার ঠিক করেছে (Canvas size, Crop, Resize, খোলা ছবি) — তখন উইন্ডো বড় হলে
 * কাগজ নিজে থেকে বড় হবে না (আগে ধূসর জায়গায় ক্লিকের পরে পুরো জায়গা আবার সাদা কাগজ হয়ে যেত) */
static int canvas_fixed;

static void replace_canvas(gfx_surface *n)
{
    gfx_surface_free(canvas);
    canvas = n;
    canvas_fixed = 1;
    scroll_x = scroll_y = 0;
}

/* ---------- আঁকার টুল ---------- */

static void fill_ellipse(gfx_surface *s, int cx, int cy, int rx, int ry, uint32_t c)
{
    int y;
    if (rx < 1 || ry < 1) { gfx_fill_rect(s, cx - rx, cy - ry, 2 * rx + 1, 2 * ry + 1, c); return; }
    for (y = -ry; y <= ry; y++) {
        double t = 1.0 - (double)y * y / ((double)ry * ry);
        int hw = t > 0 ? (int)(rx * sqrt(t) + 0.5) : 0;
        gfx_hline(s, cx - hw, cy + y, 2 * hw + 1, c);
    }
}

/* ২৮ঙ: বহুভুজ — ভরাট (even-odd, পিক্সেলের মাঝ ধরে) আর রেখা (তুলির মাপে) */
static void fill_polygon(gfx_surface *s, const float *px, const float *py, int n, uint32_t c)
{
    float ymin = py[0], ymax = py[0];
    int i, y;
    for (i = 1; i < n; i++) { if (py[i] < ymin) ymin = py[i]; if (py[i] > ymax) ymax = py[i]; }
    for (y = (int)floorf(ymin); y <= (int)ceilf(ymax); y++) {
        float xs[64], fy = (float)y + 0.5f;
        int nx = 0, a, b;
        for (i = 0; i < n && nx < 62; i++) {
            int j = (i + 1) % n;
            if ((py[i] <= fy && py[j] > fy) || (py[j] <= fy && py[i] > fy))
                xs[nx++] = px[i] + (fy - py[i]) * (px[j] - px[i]) / (py[j] - py[i]);
        }
        for (a = 1; a < nx; a++) { float t = xs[a]; b = a; while (b > 0 && xs[b - 1] > t) { xs[b] = xs[b - 1]; b--; } xs[b] = t; }
        for (a = 0; a + 1 < nx; a += 2) {
            int x0 = (int)ceilf(xs[a] - 0.5f), x1 = (int)floorf(xs[a + 1] - 0.5f);
            if (x1 >= x0) gfx_hline(s, x0, y, x1 - x0 + 1, c);
        }
    }
}

static void poly_outline(gfx_surface *s, const float *px, const float *py, int n, int w, uint32_t c)
{
    int i;
    for (i = 0; i < n; i++) {
        int j = (i + 1) % n;
        if (w <= 1) gfx_line(s, (int)px[i], (int)py[i], (int)px[j], (int)py[j], c);
        else {
            gfx_thick_line(s, (int)px[i], (int)py[i], (int)px[j], (int)py[j], w, c);
            if (w > 2) gfx_fill_circle(s, (int)px[i], (int)py[i], w / 2, c);
        }
    }
}

/* আকারের কোণগুলো (বাক্স lx,ty,w,h-এর ভেতরে); ফেরত কয়টা */
static int shape_points(int t, int lx, int ty, int w, int h, float *px, float *py)
{
    float l = (float)lx, tp = (float)ty, r = (float)(lx + w - 1), b = (float)(ty + h - 1);
    float cx = (l + r) / 2, cy = (tp + b) / 2, rx = (r - l) / 2, ry = (b - tp) / 2;
    int n = 0, i;
    switch (t) {
    case T_TRIANGLE: px[0] = cx; py[0] = tp; px[1] = r; py[1] = b; px[2] = l; py[2] = b; return 3;
    case T_RTRIANGLE: px[0] = l; py[0] = tp; px[1] = r; py[1] = b; px[2] = l; py[2] = b; return 3;
    case T_DIAMOND: px[0] = cx; py[0] = tp; px[1] = r; py[1] = cy; px[2] = cx; py[2] = b; px[3] = l; py[3] = cy; return 4;
    case T_PENTAGON: case T_HEXAGON: {
        int k = t == T_PENTAGON ? 5 : 6;
        for (i = 0; i < k; i++) {
            double a = -M_PI / 2 + i * 2 * M_PI / k;
            px[n] = cx + rx * (float)cos(a);
            py[n++] = cy + ry * (float)sin(a);
        }
        return n;
    }
    case T_ARROW: {
        float hx = l + (r - l) * 0.6f, q = (b - tp) / 4;
        px[0] = l; py[0] = cy - q; px[1] = hx; py[1] = cy - q; px[2] = hx; py[2] = tp; px[3] = r; py[3] = cy;
        px[4] = hx; py[4] = b; px[5] = hx; py[5] = cy + q; px[6] = l; py[6] = cy + q;
        return 7;
    }
    case T_STAR:
        for (i = 0; i < 10; i++) {
            double a = -M_PI / 2 + i * M_PI / 5;
            float k = i % 2 ? 0.4f : 1.0f;
            px[n] = cx + rx * k * (float)cos(a);
            py[n++] = cy + ry * k * (float)sin(a);
        }
        return n;
    case T_RRECT: {
        float rr = (r - l < b - tp ? r - l : b - tp) / 5;
        float ccx[4] = { r - rr, r - rr, l + rr, l + rr }, ccy[4] = { tp + rr, b - rr, b - rr, tp + rr };
        int q;
        for (q = 0; q < 4; q++)
            for (i = 0; i <= 6; i++) {
                double a = -M_PI / 2 + q * M_PI / 2 + i * (M_PI / 2) / 6;
                px[n] = ccx[q] + rr * (float)cos(a);
                py[n++] = ccy[q] + rr * (float)sin(a);
            }
        return n;
    }
    }
    return 0;
}

/* (x0,y0)-(x1,y1)-এর আয়তক্ষেত্র/উপবৃত্ত/রেখা s-এ; ox,oy = স্থানাঙ্ক সরানো (প্রিভিউর জন্য)
 * ২৮ঙ: shape_fill 0 = ফাঁপা, 1 = ভরাট, 2 = রেখা + fill_other-এ ভরাট; বাকি আকার বহুভুজে */
static void draw_shape(gfx_surface *s, int t, int x0, int y0, int x1, int y1, int ox, int oy, uint32_t c)
{
    int lx = (x0 < x1 ? x0 : x1) + ox, ty = (y0 < y1 ? y0 : y1) + oy;
    int w = abs(x1 - x0) + 1, h = abs(y1 - y0) + 1, k;
    if (t == T_LINE) {
        gfx_thick_line(s, x0 + ox, y0 + oy, x1 + ox, y1 + oy, brush, c);
        if (brush > 2) {
            gfx_fill_circle(s, x0 + ox, y0 + oy, brush / 2, c);
            gfx_fill_circle(s, x1 + ox, y1 + oy, brush / 2, c);
        }
    } else if (t == T_RECT) {
        if (shape_fill == 2) gfx_fill_rect(s, lx, ty, w, h, fill_other);
        if (shape_fill == 1) gfx_fill_rect(s, lx, ty, w, h, c);
        else for (k = 0; k < brush && 2 * k < w && 2 * k < h; k++) gfx_rect(s, lx + k, ty + k, w - 2 * k, h - 2 * k, c);
    } else if (t == T_ELLIPSE) {
        int rx = w / 2, ry = h / 2, cx = lx + rx, cy = ty + ry;
        if (shape_fill == 2) fill_ellipse(s, cx, cy, rx, ry, fill_other);
        if (shape_fill == 1) fill_ellipse(s, cx, cy, rx, ry, c);
        else for (k = 0; k < brush && k < rx && k < ry; k++) gfx_ellipse(s, cx, cy, rx - k, ry - k, c);
    } else if (t >= T_RRECT) {                                /* ২৮ঙ */
        float px[40], py[40];
        int n = shape_points(t, lx, ty, w, h, px, py);
        if (n < 3) return;
        if (shape_fill == 2) fill_polygon(s, px, py, n, fill_other);
        if (shape_fill == 1) fill_polygon(s, px, py, n, c);
        else poly_outline(s, px, py, n, brush, c);
    }
}

static void stroke(int t, int x0, int y0, int x1, int y1, uint32_t c)
{
    if (t == T_PENCIL) gfx_line(canvas, x0, y0, x1, y1, c);
    else if (t == T_ERASER) {
        int e = brush * 3 + 2;
        gfx_thick_line(canvas, x0, y0, x1, y1, e, color2);
        gfx_fill_rect(canvas, x1 - e / 2, y1 - e / 2, e, e, color2);
    } else {                                                /* তুলি: গোল মাথা */
        gfx_thick_line(canvas, x0, y0, x1, y1, brush, c);
        if (brush > 2) gfx_fill_circle(canvas, x1, y1, brush / 2, c);
    }
    dirty = 1;
}

static void commit_text(void)
{
    if (text_on && text_buf[0]) {
        push_undo();
        if (font) gfx_ttf_text(canvas, font, (float)text_size, text_x, text_y, text_buf, color);
        else gfx_text(canvas, NULL, text_x, text_y, text_buf, color);
        snprintf(status, sizeof(status), "text placed (Ctrl+Z takes it back)");
    }
    text_on = 0;
    text_buf[0] = '\0';
}

static void commit_sel(void);

static void set_tool(int t)
{
    if (tool != T_TEXT || t != T_TEXT) commit_text();
    if (t != T_SELECT) commit_sel();                    /* ২৮ঙ: অন্য টুলে গেলে বাছাই বসে যায় */
    if (t != T_PICK) prev_tool = t;
    tool = t;
    snprintf(status, sizeof(status), "%s", tool_names[t]);
}

/* ======================= ২৮ঙ: বাছাই, ক্লিপবোর্ড, রূপান্তর, Zoom, ডায়ালগ ======================= */

static void conf_save(void)
{
    char p[300];
    const char *h = getenv("HOME");
    FILE *f;
    int i;
    snprintf(p, sizeof(p), "%s/.rozpaint.conf", h && h[0] ? h : "/home");
    f = fopen(p, "w");
    if (!f) return;
    fprintf(f, "# rozOS Paint\ngrid=%d\ntransparent=%d\n", show_grid, sel_transparent);
    for (i = 0; i < ncustom; i++) fprintf(f, "custom=%06X\n", (unsigned)(custom[i] & 0xFFFFFF));
    fclose(f);
}

static void conf_load(void)
{
    char p[300], line[80];
    const char *h = getenv("HOME");
    FILE *f;
    snprintf(p, sizeof(p), "%s/.rozpaint.conf", h && h[0] ? h : "/home");
    f = fopen(p, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "grid=", 5)) show_grid = atoi(line + 5) != 0;
        else if (!strncmp(line, "transparent=", 12)) sel_transparent = atoi(line + 12) != 0;
        else if (!strncmp(line, "custom=", 7) && ncustom < 10) custom[ncustom++] = 0xFF000000u | (uint32_t)strtoul(line + 7, NULL, 16);
    }
    fclose(f);
}

/* src-কে dst-এ (x, y) বসানো; transparent হলে key রঙের পিক্সেল বাদ */
static void stamp(gfx_surface *dst, const gfx_surface *src, int x, int y, int transparent, uint32_t key)
{
    int i, j;
    for (j = 0; j < src->h; j++) {
        const uint32_t *sr = src->px + (size_t)j * src->stride;
        uint32_t *dr;
        if (y + j < 0 || y + j >= dst->h) continue;
        dr = dst->px + (size_t)(y + j) * dst->stride;
        for (i = 0; i < src->w; i++) {
            uint32_t p = sr[i] | 0xFF000000u;
            if (x + i < 0 || x + i >= dst->w) continue;
            if (transparent && (p & 0xFFFFFF) == (key & 0xFFFFFF)) continue;
            dr[x + i] = p;
        }
    }
}

static gfx_surface *copy_region(const gfx_surface *src, int x, int y, int w, int h)
{
    gfx_surface *d = gfx_surface_new(w > 0 ? w : 1, h > 0 ? h : 1);
    if (!d) return NULL;
    gfx_clear(d, color2);
    gfx_blit(d, 0, 0, src, x, y, w, h);
    return d;
}

static void clamp_sel(void)
{
    if (sel_w < 0) { sel_x += sel_w; sel_w = -sel_w; }
    if (sel_h < 0) { sel_y += sel_h; sel_h = -sel_h; }
    if (sel_float) return;                              /* ভাসমান বাছাই বাইরেও যেতে পারে */
    if (sel_x < 0) { sel_w += sel_x; sel_x = 0; }
    if (sel_y < 0) { sel_h += sel_y; sel_y = 0; }
    if (sel_x + sel_w > canvas->w) sel_w = canvas->w - sel_x;
    if (sel_y + sel_h > canvas->h) sel_h = canvas->h - sel_y;
    if (sel_w < 1 || sel_h < 1) sel_on = 0;
}

/* ভাসমান বাছাই ছবিতে বসিয়ে বাছাই শেষ */
static void commit_sel(void)
{
    if (sel_float && sel_img) { stamp(canvas, sel_img, sel_x, sel_y, sel_transparent, color2); dirty = 1; }
    if (sel_img) gfx_surface_free(sel_img);
    sel_img = NULL;
    sel_float = sel_on = 0;
}

/* বাছাই তুলে ভাসানো (সরানোর আগে); keep = 1: নিচে যেমন ছিল থাকে (কপি) */
static int lift_sel(int keep)
{
    if (!sel_on) return -1;
    if (sel_float) return 0;
    push_undo();
    sel_img = copy_region(canvas, sel_x, sel_y, sel_w, sel_h);
    if (!sel_img) return -1;
    if (!keep) gfx_fill_rect(canvas, sel_x, sel_y, sel_w, sel_h, color2);
    sel_float = 1;
    return 0;
}

#define CLIP_PATH "/tmp/.rozpaint-clip"
static void clip_put(const gfx_surface *img)
{
    FILE *f = fopen(CLIP_PATH, "wb");
    int y, wh[2];
    if (!f) return;
    wh[0] = img->w;
    wh[1] = img->h;
    fwrite("RZPC", 1, 4, f);
    fwrite(wh, sizeof(int), 2, f);
    for (y = 0; y < img->h; y++) fwrite(img->px + (size_t)y * img->stride, 4, (size_t)img->w, f);
    fclose(f);
}

static gfx_surface *clip_take(void)
{
    FILE *f = fopen(CLIP_PATH, "rb");
    char m[4];
    int wh[2], y;
    gfx_surface *s = NULL;
    if (!f) return NULL;
    if (fread(m, 1, 4, f) == 4 && !memcmp(m, "RZPC", 4) && fread(wh, sizeof(int), 2, f) == 2 &&
        wh[0] > 0 && wh[1] > 0 && wh[0] <= 8192 && wh[1] <= 8192 && (s = gfx_surface_new(wh[0], wh[1])) != NULL)
        for (y = 0; y < wh[1]; y++)
            if (fread(s->px + (size_t)y * s->stride, 4, (size_t)wh[0], f) != (size_t)wh[0]) { gfx_surface_free(s); s = NULL; break; }
    fclose(f);
    return s;
}

static void copy_sel(int cut)
{
    gfx_surface *img;
    if (!sel_on) { snprintf(status, sizeof(status), "select a part first (Select tool or Ctrl+A)"); return; }
    img = sel_float ? sel_img : copy_region(canvas, sel_x, sel_y, sel_w, sel_h);
    if (!img) return;
    clip_put(img);
    if (!sel_float) gfx_surface_free(img);
    if (cut) {
        if (sel_float) { gfx_surface_free(sel_img); sel_img = NULL; sel_float = 0; dirty = 1; }
        else { push_undo(); gfx_fill_rect(canvas, sel_x, sel_y, sel_w, sel_h, color2); }
        sel_on = 0;
    }
    snprintf(status, sizeof(status), cut ? "cut %dx%d" : "copied %dx%d", sel_w, sel_h);
}

/* ছবি ভাসমান বাছাই হিসেবে বসানো (img-এর মালিকানা নেয়) */
static void paste_img(gfx_surface *img)
{
    commit_sel();
    commit_text();
    if (img->w > canvas->w || img->h > canvas->h) {
        if (ui_msgbox("Paint", "The picture you are pasting is bigger than the canvas.\nMake the canvas bigger?",
                      UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) {
            gfx_surface *n = gfx_surface_new(img->w > canvas->w ? img->w : canvas->w, img->h > canvas->h ? img->h : canvas->h);
            if (n) {
                push_undo();
                gfx_clear(n, GFX_WHITE);
                gfx_blit(n, 0, 0, canvas, 0, 0, -1, -1);
                gfx_surface_free(canvas);
                canvas = n;
            }
        }
    }
    push_undo();
    tool = T_SELECT;
    sel_img = img;
    sel_float = sel_on = 1;
    sel_x = scroll_x;
    sel_y = scroll_y;
    sel_w = img->w;
    sel_h = img->h;
    dirty = 1;
    snprintf(status, sizeof(status), "pasted %dx%d - drag it, click outside to place", img->w, img->h);
}

static void paste_clip(void)
{
    gfx_surface *img = clip_take();
    if (!img) { snprintf(status, sizeof(status), "nothing to paste (copy a part of a picture first)"); return; }
    paste_img(img);
}

static void paste_file(void)
{
    char p[512];
    gfx_surface *img;
    snprintf(p, sizeof(p), "%s", path);
    if (!ui_filedlg("Paste from", p, sizeof(p), 0)) return;
    img = gfx_load_image(p);
    if (!img) { ui_msgbox("Paint", "Cannot open that picture.", UI_MB_OK | UI_MB_ERROR); return; }
    paste_img(img);
}

static void delete_sel(void)
{
    if (!sel_on) return;
    if (sel_float) { gfx_surface_free(sel_img); sel_img = NULL; sel_float = 0; }
    else { push_undo(); gfx_fill_rect(canvas, sel_x, sel_y, sel_w, sel_h, color2); }
    sel_on = 0;
    dirty = 1;
}

static void select_all(void)
{
    commit_sel();
    commit_text();
    tool = T_SELECT;
    sel_on = 1;
    sel_x = sel_y = 0;
    sel_w = canvas->w;
    sel_h = canvas->h;
}

static void crop_sel(void)
{
    gfx_surface *n;
    int x, y, w, h;
    if (!sel_on) { snprintf(status, sizeof(status), "select a part first, then Crop"); return; }
    x = sel_x; y = sel_y; w = sel_w; h = sel_h;
    commit_sel();
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > canvas->w) w = canvas->w - x;
    if (y + h > canvas->h) h = canvas->h - y;
    if (w < 1 || h < 1) return;
    n = copy_region(canvas, x, y, w, h);
    if (!n) return;
    push_undo();
    replace_canvas(n);
    snprintf(status, sizeof(status), "cropped to %dx%d", w, h);
}

/* ---------- রূপান্তর (ছবি বা বাছাই) ---------- */
static void flip_surface(gfx_surface *s, int horizontal)
{
    int x, y;
    for (y = 0; y < s->h; y++) {
        uint32_t *r = s->px + (size_t)y * s->stride;
        if (horizontal) {
            for (x = 0; x < s->w / 2; x++) { uint32_t t = r[x]; r[x] = r[s->w - 1 - x]; r[s->w - 1 - x] = t; }
        } else if (y < s->h / 2) {
            uint32_t *o = s->px + (size_t)(s->h - 1 - y) * s->stride;
            for (x = 0; x < s->w; x++) { uint32_t t = r[x]; r[x] = o[x]; o[x] = t; }
        }
    }
}

/* q = ঘড়ির কাঁটার দিকে কত চতুর্থাংশ (1 ডানে, 2 = ১৮০, 3 বাঁয়ে) */
static gfx_surface *rotate_surface(const gfx_surface *s, int q)
{
    gfx_surface *n = q == 2 ? gfx_surface_new(s->w, s->h) : gfx_surface_new(s->h, s->w);
    int x, y;
    if (!n) return NULL;
    for (y = 0; y < s->h; y++)
        for (x = 0; x < s->w; x++) {
            uint32_t p = s->px[(size_t)y * s->stride + x];
            if (q == 1) n->px[(size_t)x * n->stride + (s->h - 1 - y)] = p;
            else if (q == 3) n->px[(size_t)(s->w - 1 - x) * n->stride + y] = p;
            else n->px[(size_t)(s->h - 1 - y) * n->stride + (s->w - 1 - x)] = p;
        }
    return n;
}

static uint32_t lerp_px(uint32_t a, uint32_t b, int t)          /* t 0..256 */
{
    uint32_t r = (((a >> 16) & 255) * (256 - t) + ((b >> 16) & 255) * t) >> 8;
    uint32_t g = (((a >> 8) & 255) * (256 - t) + ((b >> 8) & 255) * t) >> 8;
    uint32_t bl = ((a & 255) * (256 - t) + (b & 255) * t) >> 8;
    return 0xFF000000u | r << 16 | g << 8 | bl;
}

/* মাপ বদল: বড় করায় bilinear, ছোট করায় বাক্সের গড় */
static gfx_surface *resize_surface(const gfx_surface *s, int nw, int nh)
{
    gfx_surface *n = gfx_surface_new(nw, nh);
    int x, y;
    if (!n) return NULL;
    for (y = 0; y < nh; y++)
        for (x = 0; x < nw; x++) {
            uint32_t out;
            if (nw >= s->w && nh >= s->h) {
                int fx = (int)(((long long)x * 256 * (s->w - 1)) / (nw > 1 ? nw - 1 : 1));
                int fy = (int)(((long long)y * 256 * (s->h - 1)) / (nh > 1 ? nh - 1 : 1));
                int x0 = fx >> 8, y0 = fy >> 8, x1 = x0 + 1 < s->w ? x0 + 1 : x0, y1 = y0 + 1 < s->h ? y0 + 1 : y0;
                uint32_t a = lerp_px(s->px[(size_t)y0 * s->stride + x0], s->px[(size_t)y0 * s->stride + x1], fx & 255);
                uint32_t b = lerp_px(s->px[(size_t)y1 * s->stride + x0], s->px[(size_t)y1 * s->stride + x1], fx & 255);
                out = lerp_px(a, b, fy & 255);
            } else {
                int sx0 = (int)((long long)x * s->w / nw), sx1 = (int)((long long)(x + 1) * s->w / nw);
                int sy0 = (int)((long long)y * s->h / nh), sy1 = (int)((long long)(y + 1) * s->h / nh), i, j, c = 0;
                unsigned long r = 0, g = 0, b = 0;
                if (sx1 <= sx0) sx1 = sx0 + 1;
                if (sy1 <= sy0) sy1 = sy0 + 1;
                for (j = sy0; j < sy1 && j < s->h; j++)
                    for (i = sx0; i < sx1 && i < s->w; i++) {
                        uint32_t p = s->px[(size_t)j * s->stride + i];
                        r += (p >> 16) & 255; g += (p >> 8) & 255; b += p & 255; c++;
                    }
                if (!c) c = 1;
                out = 0xFF000000u | (uint32_t)(r / c) << 16 | (uint32_t)(g / c) << 8 | (uint32_t)(b / c);
            }
            n->px[(size_t)y * n->stride + x] = out;
        }
    return n;
}

/* হেলানো (skew): ah = আনুভূমিক কোণ, av = খাড়া কোণ (ডিগ্রি, −৮৯..৮৯) */
static gfx_surface *skew_surface(const gfx_surface *s, int ah, int av, uint32_t bg)
{
    double th = tan(ah * M_PI / 180), tv = tan(av * M_PI / 180);
    int ex = (int)(fabs(th) * s->h + 0.5), ey = (int)(fabs(tv) * s->w + 0.5), x, y;
    int nw = s->w + ex, nh = s->h + ey;
    gfx_surface *n;
    if (nw > 8192 || nh > 8192) return NULL;
    n = gfx_surface_new(nw, nh);
    if (!n) return NULL;
    gfx_clear(n, bg);
    for (y = 0; y < s->h; y++)
        for (x = 0; x < s->w; x++) {
            int dx = x + (int)(th >= 0 ? th * (s->h - 1 - y) : -th * y);
            int dy = y + (int)(tv >= 0 ? tv * x : -tv * (s->w - 1 - x));
            if (dx >= 0 && dx < nw && dy >= 0 && dy < nh) n->px[(size_t)dy * n->stride + dx] = s->px[(size_t)y * s->stride + x];
        }
    return n;
}

static void invert_surface(gfx_surface *s)
{
    int x, y;
    for (y = 0; y < s->h; y++)
        for (x = 0; x < s->w; x++) {
            uint32_t *p = s->px + (size_t)y * s->stride + x;
            *p = (*p & 0xFF000000u) | (~*p & 0xFFFFFF);
        }
}

/* বাছাই থাকলে বাছাইয়ে (ভাসিয়ে), নইলে পুরো ছবিতে; new_surface: বদলানো নতুন ছবি (NULL = জায়গায় বদলেছে) */
static void apply_transform(int kind, int a, int b)
{
    gfx_surface *src, *n = NULL;
    commit_text();
    if (sel_on) {
        if (lift_sel(0) < 0) return;
        src = sel_img;
    } else {
        push_undo();
        src = canvas;
    }
    switch (kind) {
    case 0: flip_surface(src, a); break;
    case 1: n = rotate_surface(src, a); break;
    case 2: invert_surface(src); break;
    case 3: n = resize_surface(src, a, b); break;
    case 4: n = skew_surface(src, a, b, color2); break;
    }
    if (n) {
        if (sel_on) {
            gfx_surface_free(sel_img);
            sel_img = n;
            sel_w = n->w;
            sel_h = n->h;
        } else replace_canvas(n);
    }
    dirty = 1;
}

/* ---------- Zoom ---------- */
static int view_w = 1, view_h = 1;
static const int zoom_steps[] = { 25, 50, 100, 200, 300, 400, 600, 800 };

static void set_zoom(int z, int ax, int ay)        /* ax, ay = যে জায়গা স্থির থাকবে (দেখার ভেতরে পিক্সেল) */
{
    int cx, cy;
    if (z < 25) z = 25;
    if (z > 800) z = 800;
    if (ax < 0) { ax = view_w / 2; ay = view_h / 2; }
    cx = scroll_x + ax * 100 / zoom;
    cy = scroll_y + ay * 100 / zoom;
    zoom = z;
    scroll_x = cx - ax * 100 / zoom;
    scroll_y = cy - ay * 100 / zoom;
    if (scroll_x < 0) scroll_x = 0;
    if (scroll_y < 0) scroll_y = 0;
    snprintf(status, sizeof(status), "zoom %d%%", zoom);
}

static void zoom_step(int dir, int ax, int ay)
{
    int i, n = (int)(sizeof(zoom_steps) / sizeof(zoom_steps[0]));
    if (dir > 0) { for (i = 0; i < n; i++) if (zoom_steps[i] > zoom) { set_zoom(zoom_steps[i], ax, ay); return; } }
    else for (i = n - 1; i >= 0; i--) if (zoom_steps[i] < zoom) { set_zoom(zoom_steps[i], ax, ay); return; }
}

/* ছবির (ছবি-স্থানাঙ্কের) অংশ পর্দায় zoom অনুযায়ী (কাছের পিক্সেল); transparent হলে key রং বাদ */
static void blit_zoomed(gfx_surface *s, int vx, int vy, int vw, int vh, const gfx_surface *src, int ix, int iy,
                        int transparent, uint32_t key)
{
    int sx0 = vx + (ix - scroll_x) * zoom / 100, sy0 = vy + (iy - scroll_y) * zoom / 100;
    int dw = src->w * zoom / 100, dh = src->h * zoom / 100, x, y, xa, xb, ya, yb;
    xa = sx0 > vx ? sx0 : vx;
    ya = sy0 > vy ? sy0 : vy;
    xb = sx0 + dw < vx + vw ? sx0 + dw : vx + vw;
    yb = sy0 + dh < vy + vh ? sy0 + dh : vy + vh;
    if (xb > s->w) xb = s->w;
    if (yb > s->h) yb = s->h;
    for (y = ya; y < yb; y++) {
        int sy = (y - sy0) * 100 / zoom;
        const uint32_t *sr;
        uint32_t *dr = s->px + (size_t)y * s->stride;
        if (sy >= src->h) sy = src->h - 1;
        sr = src->px + (size_t)sy * src->stride;
        for (x = xa; x < xb; x++) {
            int sx = (x - sx0) * 100 / zoom;
            uint32_t p;
            if (sx >= src->w) sx = src->w - 1;
            p = sr[sx] | 0xFF000000u;
            if (transparent && (p & 0xFFFFFF) == (key & 0xFFFFFF)) continue;
            dr[x] = p;
        }
    }
}

/* বাছাইয়ের দাগ (চলমান ড্যাশ নয় — সাদা-কালো ড্যাশ) */
static void dashed_rect(gfx_surface *s, int x, int y, int w, int h)
{
    int i;
    for (i = 0; i < w; i++) {
        uint32_t c = (i / 4) % 2 ? GFX_RGB(255, 255, 255) : GFX_RGB(0, 0, 0);
        gfx_pixel(s, x + i, y, c);
        gfx_pixel(s, x + i, y + h - 1, c);
    }
    for (i = 0; i < h; i++) {
        uint32_t c = (i / 4) % 2 ? GFX_RGB(255, 255, 255) : GFX_RGB(0, 0, 0);
        gfx_pixel(s, x, y + i, c);
        gfx_pixel(s, x + w - 1, y + i, c);
    }
}

/* ---------- ডায়ালগ (মূল ui ধরে ছোট লুপ) ---------- */
static void dlg_frame(int x, int y, int w, int h, const char *title)
{
    const struct ui_theme *T = ui_theme_get();
    ui_panel(UI->s, x, y, w, h, T->window_bg, 1);
    gfx_fill_rect(UI->s, x + 2, y + 2, w - 4, 24, T->title_a1);
    ui_label(UI->s, x + 10, y + 6, title, T->text);
}

/* Edit colours: RGB আর হেক্স; ফেরত 1 = বেছে নেওয়া (*out) */
static int edit_colours(uint32_t *out)
{
    int r = (int)(*out >> 16 & 255), g = (int)(*out >> 8 & 255), b = (int)(*out & 255), done = 0, ok = 0, i;
    char hex[16], last_hex[16];
    snprintf(hex, sizeof(hex), "%02X%02X%02X", r, g, b);
    snprintf(last_hex, sizeof(last_hex), "%s", hex);
    while (!done && ui_run(UI)) {
        const struct ui_theme *T = ui_theme_get();
        int w = 420, h = 300, x = (UI->w - w) / 2, y = (UI->h - h) / 2;
        uint32_t c;
        char lb[24];
        dlg_frame(x, y, w, h, "Edit colours");
        ui_label(UI->s, x + 16, y + 44, "Red", T->text);
        ui_do_slider(UI, x + 70, y + 40, 220, &r, 0, 255);
        ui_label(UI->s, x + 16, y + 78, "Green", T->text);
        ui_do_slider(UI, x + 70, y + 74, 220, &g, 0, 255);
        ui_label(UI->s, x + 16, y + 112, "Blue", T->text);
        ui_do_slider(UI, x + 70, y + 108, 220, &b, 0, 255);
        snprintf(lb, sizeof(lb), "%d", r); ui_label(UI->s, x + 300, y + 44, lb, T->text);
        snprintf(lb, sizeof(lb), "%d", g); ui_label(UI->s, x + 300, y + 78, lb, T->text);
        snprintf(lb, sizeof(lb), "%d", b); ui_label(UI->s, x + 300, y + 112, lb, T->text);
        if (strcmp(hex, last_hex) == 0) snprintf(hex, sizeof(hex), "%02X%02X%02X", r, g, b);
        ui_label(UI->s, x + 16, y + 150, "Hex  #", T->text);
        if (ui_do_textbox(UI, x + 70, y + 146, 100, hex, sizeof(hex))) {
            unsigned v;
            if (strlen(hex) == 6 && sscanf(hex, "%x", &v) == 1) { r = (int)(v >> 16 & 255); g = (int)(v >> 8 & 255); b = (int)(v & 255); }
        }
        snprintf(last_hex, sizeof(last_hex), "%02X%02X%02X", r, g, b);
        if (strcmp(hex, last_hex) && strlen(hex) != 6) snprintf(last_hex, sizeof(last_hex), "%s", hex);
        c = GFX_RGB(r, g, b);
        gfx_fill_rect(UI->s, x + 340, y + 40, 60, 90, c);
        gfx_rect(UI->s, x + 340, y + 40, 60, 90, T->dark);
        ui_label(UI->s, x + 16, y + 186, "Custom colours:", T->text);
        for (i = 0; i < 10; i++) {
            int bx = x + 16 + i * 26, by = y + 206;
            gfx_fill_rect(UI->s, bx, by, 22, 22, i < ncustom ? custom[i] : T->field);
            gfx_rect(UI->s, bx, by, 22, 22, T->dark);
            if (i < ncustom && ui_clicked(UI, bx, by, 22, 22)) {
                r = (int)(custom[i] >> 16 & 255); g = (int)(custom[i] >> 8 & 255); b = (int)(custom[i] & 255);
                snprintf(hex, sizeof(hex), "%02X%02X%02X", r, g, b);
                snprintf(last_hex, sizeof(last_hex), "%s", hex);
            }
        }
        if (ui_do_button(UI, x + 286, y + 204, 118, 26, "Add to custom")) {
            if (ncustom == 10) { memmove(custom, custom + 1, 9 * sizeof(custom[0])); ncustom = 9; }
            custom[ncustom++] = c;
            conf_save();
        }
        if (ui_do_button(UI, x + w - 200, y + h - 40, 88, 28, "OK") || UI->key == '\n') { *out = c; ok = done = 1; }
        if (ui_do_button(UI, x + w - 100, y + h - 40, 88, 28, "Cancel") || UI->key == GFX_KEY_ESC || UI->closing) {
            UI->closing = 0;
            done = 1;
        }
    }
    return ok;
}

/* Resize and Skew (Ctrl+W) */
static void resize_dialog(void)
{
    int pixels = 0, keep = 1, done = 0, ok = 0, bw = sel_on ? sel_w : canvas->w, bh = sel_on ? sel_h : canvas->h;
    char hs[16] = "100", vs[16] = "100", sh[16] = "0", sv[16] = "0";
    while (!done && ui_run(UI)) {
        const struct ui_theme *T = ui_theme_get();
        int w = 380, h = 330, x = (UI->w - w) / 2, y = (UI->h - h) / 2, old = pixels, r;
        dlg_frame(x, y, w, h, sel_on ? "Resize and Skew (selection)" : "Resize and Skew");
        ui_groupbox(UI->s, x + 12, y + 34, w - 24, 150, "Resize");
        ui_do_radio(UI, x + 24, y + 56, "Percentage", &pixels, 0);
        ui_do_radio(UI, x + 170, y + 56, "Pixels", &pixels, 1);
        if (old != pixels) {
            if (pixels) { snprintf(hs, sizeof(hs), "%d", bw * atoi(hs) / 100); snprintf(vs, sizeof(vs), "%d", bh * atoi(vs) / 100); }
            else { snprintf(hs, sizeof(hs), "%d", atoi(hs) * 100 / (bw ? bw : 1)); snprintf(vs, sizeof(vs), "%d", atoi(vs) * 100 / (bh ? bh : 1)); }
        }
        ui_label(UI->s, x + 24, y + 90, "Horizontal:", T->text);
        r = ui_do_textbox(UI, x + 130, y + 86, 90, hs, sizeof(hs));
        if (r == 1 && keep) {
            if (pixels) snprintf(vs, sizeof(vs), "%d", (int)((long)atoi(hs) * bh / (bw ? bw : 1)));
            else snprintf(vs, sizeof(vs), "%s", hs);
        }
        ui_label(UI->s, x + 24, y + 122, "Vertical:", T->text);
        r = ui_do_textbox(UI, x + 130, y + 118, 90, vs, sizeof(vs));
        if (r == 1 && keep) {
            if (pixels) snprintf(hs, sizeof(hs), "%d", (int)((long)atoi(vs) * bw / (bh ? bh : 1)));
            else snprintf(hs, sizeof(hs), "%s", vs);
        }
        ui_do_check(UI, x + 24, y + 154, "Maintain aspect ratio", &keep);
        ui_groupbox(UI->s, x + 12, y + 192, w - 24, 84, "Skew (degrees)");
        ui_label(UI->s, x + 24, y + 216, "Horizontal:", T->text);
        ui_do_textbox(UI, x + 130, y + 212, 90, sh, sizeof(sh));
        ui_label(UI->s, x + 24, y + 248, "Vertical:", T->text);
        ui_do_textbox(UI, x + 130, y + 244, 90, sv, sizeof(sv));
        if (ui_do_button(UI, x + w - 200, y + h - 40, 88, 28, "OK") || UI->key == '\n') ok = done = 1;
        if (ui_do_button(UI, x + w - 100, y + h - 40, 88, 28, "Cancel") || UI->key == GFX_KEY_ESC || UI->closing) {
            UI->closing = 0;
            done = 1;
        }
    }
    if (ok) {
        int nw = pixels ? atoi(hs) : bw * atoi(hs) / 100, nh = pixels ? atoi(vs) : bh * atoi(vs) / 100;
        int ah = atoi(sh), av = atoi(sv);
        if (nw < 1 || nh < 1 || nw > 8192 || nh > 8192 || ah < -89 || ah > 89 || av < -89 || av > 89) {
            ui_msgbox("Paint", "Size must be 1 to 8192 pixels and skew -89 to 89 degrees.", UI_MB_OK | UI_MB_WARN);
            return;
        }
        if (nw != bw || nh != bh) apply_transform(3, nw, nh);
        if (ah || av) {
            if (nw != bw || nh != bh) { /* একই undo ধাপে নয় — দুটো আলাদা ধাপ */ }
            apply_transform(4, ah, av);
        }
        snprintf(status, sizeof(status), "now %dx%d", sel_on ? sel_w : canvas->w, sel_on ? sel_h : canvas->h);
    }
}

static void image_properties(void)
{
    char m[700];
    const char *name = strrchr(path, '/');
    snprintf(m, sizeof(m), "File: %s%s\nSize: %d x %d pixels\nZoom: %d%%\n%s\n\nUse Image > Canvas size... to change the canvas,\n"
             "or Resize/Skew (Ctrl+W) to scale the picture.", name ? name + 1 : path, named ? "" : " (not saved yet)",
             canvas->w, canvas->h, zoom, dirty ? "Changed since the last save" : "No unsaved changes");
    ui_msgbox("Image properties", m, UI_MB_OK | UI_MB_INFO);
}

/* ---------- ছবি বদল (Image মেনু) ---------- */

static void flip(int horizontal)
{
    int x, y;
    push_undo();
    for (y = 0; y < canvas->h; y++) {
        uint32_t *r = canvas->px + (size_t)y * canvas->stride;
        if (horizontal) {
            for (x = 0; x < canvas->w / 2; x++) { uint32_t t = r[x]; r[x] = r[canvas->w - 1 - x]; r[canvas->w - 1 - x] = t; }
        } else if (y < canvas->h / 2) {
            uint32_t *o = canvas->px + (size_t)(canvas->h - 1 - y) * canvas->stride;
            for (x = 0; x < canvas->w; x++) { uint32_t t = r[x]; r[x] = o[x]; o[x] = t; }
        }
    }
}

static void rotate_right(void)
{
    gfx_surface *n = gfx_surface_new(canvas->h, canvas->w);
    int x, y;
    if (!n) return;
    push_undo();
    for (y = 0; y < canvas->h; y++)
        for (x = 0; x < canvas->w; x++)
            n->px[(size_t)x * n->stride + (canvas->h - 1 - y)] = canvas->px[(size_t)y * canvas->stride + x];
    replace_canvas(n);
}

static void canvas_size(void)
{
    char b[40];
    int w, h;
    gfx_surface *n;
    snprintf(b, sizeof(b), "%dx%d", canvas->w, canvas->h);
    if (!ui_inputbox("Canvas size", "Width x Height (e.g. 800x600):", b, sizeof(b))) return;
    if (sscanf(b, "%dx%d", &w, &h) != 2 || w < 1 || h < 1 || w > 4096 || h > 4096) {
        ui_msgbox("Paint", "Give the size like 800x600 (1 to 4096).", UI_MB_OK | UI_MB_WARN);
        return;
    }
    n = gfx_surface_new(w, h);
    if (!n) return;
    push_undo();
    gfx_clear(n, color2);
    gfx_blit(n, 0, 0, canvas, 0, 0, -1, -1);
    replace_canvas(n);
}

/* ---------- ফাইল ---------- */

/* ধাপ ১৪খ: .bmp না থাকলে যোগ করা; ধাপ ১৯ঘ: .png-ও চলে (অন্য সব নাম → .png) */
static void force_bmp(char *p, size_t size)
{
    size_t n = strlen(p);
    if (n >= 4 && (!strcasecmp(p + n - 4, ".bmp") || !strcasecmp(p + n - 4, ".png"))) return;
    {
        char *dot = strrchr(p, '.'), *sl = strrchr(p, '/');
        if (dot && (!sl || dot > sl)) *dot = '\0';
        strncat(p, ".png", size - strlen(p) - 1);
    }
}

static int is_png(const char *p)
{
    size_t n = strlen(p);
    return n >= 4 && !strcasecmp(p + n - 4, ".png");
}

static int save(int ask)
{
    char m[700];
    int r;
    commit_text();
    if (ask || !named) {
        char p[512];
        snprintf(p, sizeof(p), "%s", path);
        if (!ui_filedlg("Save picture (.png or .bmp)", p, sizeof(p), 1)) { snprintf(status, sizeof(status), "not saved"); return -1; }
        force_bmp(p, sizeof(p));
        snprintf(path, sizeof(path), "%s", p);
        named = 1;
    }
    r = is_png(path) ? gfx_save_png(canvas, path) : gfx_save_bmp(canvas, path);
    if (r == 0) {
        dirty = 0;
        snprintf(status, sizeof(status), "saved %s", path);
        snprintf(m, sizeof(m), "Saved:\n%s (%dx%d)", path, canvas->w, canvas->h);
        ui_msgbox("Paint", m, UI_MB_OK | UI_MB_INFO);
        return 0;
    }
    snprintf(status, sizeof(status), "cannot save %s", path);
    snprintf(m, sizeof(m), "Cannot save %s:\n%s", path, strerror(errno));
    ui_msgbox("Paint", m, UI_MB_OK | UI_MB_ERROR);
    return -1;
}

/* বদল থাকলে জিজ্ঞেস করা; 1 = এগোনো যায় */
static int may_discard(void)
{
    int a;
    commit_text();
    if (!dirty) return 1;
    a = ui_msgbox("Paint", "Save changes to the picture?", UI_MB_YESNOCANCEL | UI_MB_QUESTION);
    if (a == UI_YES) return save(0) == 0;
    return a == UI_NO;
}

static void load_into_canvas(gfx_surface *img)
{
    gfx_surface *n = gfx_surface_new(img->w > canvas->w ? img->w : canvas->w, img->h > canvas->h ? img->h : canvas->h);
    if (!n) return;
    gfx_clear(n, GFX_WHITE);
    gfx_blit(n, 0, 0, img, 0, 0, -1, -1);
    replace_canvas(n);
    free_stack(undo_st, &undo_n);
    free_stack(redo_st, &redo_n);
}

static void open_picture(void)
{
    char p[512];
    gfx_surface *img;
    if (!may_discard()) return;
    snprintf(p, sizeof(p), "%s", path);
    if (!ui_filedlg("Open picture", p, sizeof(p), 0)) return;
    img = gfx_load_image(p);
    if (!img) {
        char m[700];
        snprintf(m, sizeof(m), "Cannot open %s:\n%s", p, gfx_image_error() ? gfx_image_error() : "unknown format");
        ui_msgbox("Paint", m, UI_MB_OK | UI_MB_ERROR);
        return;
    }
    load_into_canvas(img);
    gfx_surface_free(img);
    snprintf(path, sizeof(path), "%s", p);
    force_bmp(path, sizeof(path));             /* .jpg খুললে সংরক্ষণ হবে একই নামের .png-তে */
    named = 1;
    dirty = 0;
    snprintf(status, sizeof(status), "opened %s", p);
}

static void new_picture(int w, int h)
{
    gfx_surface *n;
    if (!may_discard()) return;
    n = gfx_surface_new(w > 0 ? w : 1, h > 0 ? h : 1);
    if (!n) return;
    gfx_clear(n, GFX_WHITE);
    replace_canvas(n);
    canvas_fixed = 0;                            /* নতুন ছবি জানালার মাপে — জানালার সাথে বাড়ে */
    free_stack(undo_st, &undo_n);
    free_stack(redo_st, &redo_n);
    snprintf(path, sizeof(path), "/home/drawing.png");
    named = 0;
    dirty = 0;
    snprintf(status, sizeof(status), "new picture %dx%d", n->w, n->h);
}

static void clear_picture(void)
{
    commit_text();
    push_undo();
    gfx_clear(canvas, GFX_WHITE);
    snprintf(status, sizeof(status), "cleared (Ctrl+Z brings it back)");
}

/* ---------- টুলবারের ছোট ছবি ---------- */

static void tool_icon(gfx_surface *s, int t, int x, int y, uint32_t c)
{
    switch (t) {
    case T_PENCIL:  gfx_line(s, x + 4, y + 16, x + 16, y + 4, c); gfx_line(s, x + 5, y + 16, x + 16, y + 5, c);
                    gfx_fill_triangle(s, x + 3, y + 17, x + 3, y + 14, x + 6, y + 17, c); break;
    case T_BRUSH:   gfx_thick_line(s, x + 9, y + 11, x + 16, y + 3, 3, c); gfx_fill_circle(s, x + 6, y + 14, 4, c); break;
    case T_ERASER:  gfx_fill_rect(s, x + 4, y + 8, 12, 8, c); gfx_rect(s, x + 4, y + 4, 12, 12, c); break;
    case T_FILL:    gfx_rect(s, x + 3, y + 7, 10, 9, c); gfx_fill_rect(s, x + 4, y + 11, 8, 5, c);
                    gfx_fill_circle(s, x + 16, y + 13, 2, c); break;
    case T_PICK:    gfx_thick_line(s, x + 4, y + 16, x + 13, y + 7, 2, c); gfx_fill_circle(s, x + 15, y + 5, 3, c); break;
    case T_LINE:    gfx_thick_line(s, x + 3, y + 16, x + 17, y + 4, 2, c); break;
    case T_RECT:    gfx_rect(s, x + 3, y + 5, 14, 10, c); gfx_rect(s, x + 4, y + 6, 12, 8, c); break;
    case T_ELLIPSE: gfx_ellipse(s, x + 10, y + 10, 7, 5, c); gfx_ellipse(s, x + 10, y + 10, 6, 4, c); break;
    case T_TEXT:    gfx_text(s, NULL, x + 6, y + 2, "A", c); gfx_hline(s, x + 4, y + 17, 12, c); break;
    /* ২৮ঙ */
    case T_SELECT: {
        int i;
        for (i = 0; i < 14; i += 3) { gfx_hline(s, x + 3 + i, y + 4, 2, c); gfx_hline(s, x + 3 + i, y + 15, 2, c); }
        for (i = 0; i < 11; i += 3) { gfx_vline(s, x + 3, y + 4 + i, 2, c); gfx_vline(s, x + 16, y + 4 + i, 2, c); }
        break;
    }
    case T_AIRBRUSH: {
        static const int d[][2] = { {4,6},{8,4},{12,7},{6,10},{10,11},{15,10},{5,14},{9,16},{13,14},{16,5},{7,7},{12,12} };
        int i;
        for (i = 0; i < 12; i++) gfx_fill_rect(s, x + d[i][0], y + d[i][1], 2, 2, c);
        break;
    }
    case T_MAGNIFY: gfx_circle(s, x + 8, y + 8, 5, c); gfx_circle(s, x + 8, y + 8, 4, c);
                    gfx_thick_line(s, x + 12, y + 12, x + 17, y + 17, 3, c); break;
    default: {
        float px[40], py[40];
        int n = shape_points(t, x + 2, y + 3, 17, 14, px, py);
        if (n >= 3) poly_outline(s, px, py, n, 1, c);
        break;
    }
    }
}

/* ---------- মেনু ---------- */

enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVEAS, M_QUIT, M_UNDO, M_REDO, M_CLEAR,
       M_FLIPH, M_FLIPV, M_ROT, M_SIZE, M_KEYS,
       /* ২৮ঙ */
       M_CUT, M_COPY, M_PASTE, M_PASTEFILE, M_SELALL, M_DELSEL, M_CROP, M_ROTL, M_ROT180, M_RESIZE, M_INVERT,
       M_PROPS, M_ZIN, M_ZOUT, M_Z100, M_GRID, M_COLOURS, M_TRANSP };
static const struct ui_menuitem file_items[] = {
    { "New", "Ctrl+N", M_NEW }, { "Open...", "Ctrl+O", M_OPEN }, { "Save", "Ctrl+S", M_SAVE },
    { "Save as...", NULL, M_SAVEAS }, { "-", NULL, 0 }, { "Image properties...", "Ctrl+E", M_PROPS },
    { "-", NULL, 0 }, { "Quit", "Ctrl+Q", M_QUIT }
};
static const struct ui_menuitem edit_items[] = {
    { "Undo", "Ctrl+Z", M_UNDO }, { "Redo", "Ctrl+Y", M_REDO }, { "-", NULL, 0 },
    { "Cut", "Ctrl+X", M_CUT }, { "Copy", "Ctrl+C", M_COPY }, { "Paste", "Ctrl+V", M_PASTE },
    { "Paste from...", NULL, M_PASTEFILE }, { "Delete selection", "Del", M_DELSEL }, { "Select all", "Ctrl+A", M_SELALL },
    { "-", NULL, 0 }, { "Clear picture", NULL, M_CLEAR }
};
static const struct ui_menuitem image_items[] = {
    { "Flip horizontal", NULL, M_FLIPH }, { "Flip vertical", NULL, M_FLIPV },
    { "Rotate 90 right", NULL, M_ROT }, { "Rotate 90 left", NULL, M_ROTL }, { "Rotate 180", NULL, M_ROT180 },
    { "-", NULL, 0 }, { "Resize and Skew...", "Ctrl+W", M_RESIZE }, { "Crop to selection", NULL, M_CROP },
    { "Invert colours", NULL, M_INVERT }, { "-", NULL, 0 }, { "Canvas size...", NULL, M_SIZE }
};
static struct ui_menuitem view_items[] = {
    { "Zoom in   Ctrl+PgUp", NULL, M_ZIN }, { "Zoom out   Ctrl+PgDn", NULL, M_ZOUT }, { "100%   Ctrl+0", NULL, M_Z100 },
    { "-", NULL, 0 }, { "[ ] Gridlines", "Ctrl+G", M_GRID }
};
static struct ui_menuitem colour_items[] = {
    { "Edit colours...", NULL, M_COLOURS }, { "-", NULL, 0 }, { "[ ] Transparent selection", NULL, M_TRANSP }
};
static const struct ui_menuitem help_items[] = { { "Keys and tools", "F1", M_KEYS } };
static const struct ui_menu menus[] = {
    { "File", file_items, 8 }, { "Edit", edit_items, 11 }, { "Image", image_items, 11 }, { "View", view_items, 5 },
    { "Colours", colour_items, 3 }, { "Help", help_items, 1 }
};

static const char *keys_text =
    "Left button: colour 1, right button: colour 2 (white = erase).\n"
    "Tools: p pencil  b brush  e eraser  f fill  i pick colour\n"
    "       l line  r rectangle  g ellipse  t text\n"
    "1-9 colour 1   [ ] or wheel: size   arrows: move a big picture\n"
    "c clear   s save   S save as   o open   q / Esc quit\n"
    "Ctrl+Z undo   Ctrl+Y redo   Ctrl+N new   Ctrl+S save\n"
    "Text: click, type, Enter (or click elsewhere) to place it.\n"
    "Save as name.png (PNG) or name.bmp (BMP).\n"
    "k select  a airbrush  z magnifier  (shapes: buttons on the left)\n"
    "Select: drag to move, Ctrl+drag to copy, Ctrl+X/C/V, Del, Ctrl+A,\n"
    "  Esc / Enter places it (Esc quits when nothing is selected).\n"
    "Shapes: Shift = square/circle/45 degrees; outline, filled, or outline + colour 2.\n"
    "Ctrl+wheel or Ctrl+PgUp/PgDn zoom, Ctrl+0 100%, Ctrl+G grid, Ctrl+W resize/skew.";

/* ---------- main ---------- */

int main(int argc, char **argv)
{
    ui_ctx ui;
    int running = 1, drag = 0, sx0 = 0, sy0 = 0, lx = 0, ly = 0;
    uint32_t drag_col = 0;
    gfx_surface *drag_base = NULL;                     /* ২৮ঙ: আকার টানার আগের ছবি (প্রিভিউ এর ওপর) */
    int sel_drag = 0, sel_ox = 0, sel_oy = 0;          /* ২৮ঙ: 1 = নতুন বাছাই টানা, 2 = বাছাই সরানো */

    if (argc > 1) { snprintf(path, sizeof(path), "%s", argv[1]); named = 1; }
    if (gfx_init_window("Paint", 0, 0) < 0) {
        perror("paint: /dev/fb0");
        return 1;
    }
    ui_init(&ui);
    UI = &ui;
    ui_ask_before_close(&ui, 1);
    conf_load();
    font = gfx_ttf_load("/usr/share/fonts/DejaVuSans.ttf");
    {
        int vw = gfx_width() - TOOLBAR_W, vh = gfx_height() - UI_MENUBAR_H - PALETTE_H - STATUS_H;
        canvas = gfx_surface_new(vw > 1 ? vw : 1, vh > 1 ? vh : 1);
    }
    if (!canvas) { gfx_quit(); return 1; }
    gfx_clear(canvas, GFX_WHITE);
    if (argc > 1) {
        gfx_surface *img = gfx_load_image(path);
        if (img) {
            load_into_canvas(img);
            gfx_surface_free(img);
        }
        force_bmp(path, sizeof(path));
    }

    while (ui_run(&ui)) {
        const struct ui_theme *T = ui_theme_get();
        gfx_surface *s = ui.s;
        int W = ui.w, H = ui.h, x0 = TOOLBAR_W, y0 = UI_MENUBAR_H;
        int vw = W - TOOLBAR_W, vh = H - UI_MENUBAR_H - PALETTE_H - STATUS_H, py = y0 + vh;
        int act, i, cx, cy, over, k = 0, ctrl = ui.mods & GFX_MOD_CTRL, shift = ui.mods & GFX_MOD_SHIFT;
        char st[240];

        if (vw < 1) vw = 1;
        if (vh < 1) vh = 1;
        view_w = vw;
        view_h = vh;
        /* ধাপ ১৪: উইন্ডো বড় হলে কাগজও বড় (সাদা দিয়ে) */
        if (ui.resized && !canvas_fixed && (vw > canvas->w || vh > canvas->h) && !drag) {
            gfx_surface *n = gfx_surface_new(vw > canvas->w ? vw : canvas->w, vh > canvas->h ? vh : canvas->h);
            if (n) {
                gfx_clear(n, GFX_WHITE);
                gfx_blit(n, 0, 0, canvas, 0, 0, -1, -1);
                gfx_surface_free(canvas);
                canvas = n;
            }
        }
        {
            int cvw = vw * 100 / zoom, cvh = vh * 100 / zoom;      /* ২৮ঙ: দেখা অংশ ছবির পিক্সেলে */
            if (scroll_x > canvas->w - cvw) scroll_x = canvas->w - cvw > 0 ? canvas->w - cvw : 0;
            if (scroll_y > canvas->h - cvh) scroll_y = canvas->h - cvh > 0 ? canvas->h - cvh : 0;
        }

        if (ui.closing) {
            commit_sel();
            if (may_discard()) running = 0;
            ui.closing = 0;
        }

        gfx_clear(s, T->window_bg);
        view_items[4].label = show_grid ? "[x] Gridlines" : "[ ] Gridlines";
        colour_items[2].label = sel_transparent ? "[x] Transparent selection" : "[ ] Transparent selection";
        act = ui_menubar(&ui, 0, 0, W, menus, 6);

        /* ----- লেখা টুলে কী (মেনুর পরে, অন্য সবকিছুর আগে) ----- */
        if (text_on && ui.key && !(ui.mods & GFX_MOD_CTRL)) {
            size_t n = strlen(text_buf);
            if (ui.key == GFX_KEY_ENTER) commit_text();
            else if (ui.key == GFX_KEY_ESC) { text_on = 0; text_buf[0] = '\0'; }
            else if (ui.key == GFX_KEY_BACKSPACE) { if (n) text_buf[n - 1] = '\0'; }
            else if (ui.key >= 32 && ui.key < 127 && n < sizeof(text_buf) - 1) { text_buf[n] = (char)ui.key; text_buf[n + 1] = '\0'; }
            ui.key = 0;
        }

        /* ----- কীবোর্ড (আগের সব কী + নতুন) ----- */
        k = ui.key;
        if (k) {
            if (sel_on && (k == GFX_KEY_ESC || k == GFX_KEY_ENTER)) commit_sel();   /* ২৮ঙ: বাছাই বসানো */
            else if (sel_on && k == GFX_KEY_DELETE) delete_sel();
            else if (ctrl && k == GFX_KEY_PAGE_UP) zoom_step(1, -1, -1);
            else if (ctrl && k == GFX_KEY_PAGE_DOWN) zoom_step(-1, -1, -1);
            else if (ctrl && k == '0') set_zoom(100, -1, -1);
            else if (k == 'q' || k == GFX_KEY_ESC || k == 17) { if (may_discard()) running = 0; }
            else if (k >= '1' && k <= '9') color = palette[k - '1'];
            else if (k == '[') brush = brush > 1 ? brush - 1 : 1;
            else if (k == ']') brush = brush < 40 ? brush + 1 : 40;
            else if (k == 'f') set_tool(tool == T_FILL ? prev_tool : T_FILL);
            else if (k == 'c') clear_picture();
            else if (k == 's') save(0);
            else if (k == 'S') save(1);            /* ধাপ ১৪খ: অন্য নামে */
            else if (k == 'o') open_picture();
            else if (k == 'p') set_tool(T_PENCIL);
            else if (k == 'b') set_tool(T_BRUSH);
            else if (k == 'e') set_tool(T_ERASER);
            else if (k == 'i') set_tool(T_PICK);
            else if (k == 'l') set_tool(T_LINE);
            else if (k == 'r') set_tool(T_RECT);
            else if (k == 'g') set_tool(T_ELLIPSE);
            else if (k == 't') set_tool(T_TEXT);
            else if (k == 'k') set_tool(T_SELECT);                     /* ২৮ঙ */
            else if (k == 'a') set_tool(T_AIRBRUSH);
            else if (k == 'z') set_tool(T_MAGNIFY);
            else if (k == GFX_KEY_LEFT) scroll_x = scroll_x > 40 ? scroll_x - 40 : 0;
            else if (k == GFX_KEY_RIGHT) scroll_x += 40;
            else if (k == GFX_KEY_UP) scroll_y = scroll_y > 40 ? scroll_y - 40 : 0;
            else if (k == GFX_KEY_DOWN) scroll_y += 40;
        }
        if (ui.wheel && ctrl && ui_hover(&ui, x0, y0, vw, vh)) {          /* ২৮ঙ: Ctrl+চাকা = Zoom (মাউসের জায়গা স্থির) */
            zoom_step(ui.wheel < 0 ? 1 : -1, ui.mx - x0, ui.my - y0);
        } else if (ui.wheel && !ui_hover(&ui, 0, py, W, PALETTE_H + STATUS_H)) {
            brush += ui.wheel < 0 ? 1 : -1;
            if (brush < 1) brush = 1;
            if (brush > 40) brush = 40;
        }

        switch (act) {
        case M_NEW: commit_sel(); new_picture(vw, vh); break;
        case M_OPEN: commit_sel(); open_picture(); break;
        case M_SAVE: commit_sel(); save(0); break;
        case M_SAVEAS: commit_sel(); save(1); break;
        case M_QUIT: commit_sel(); if (may_discard()) running = 0; break;
        case M_UNDO:                                              /* ২৮ঙ: ভাসমান বাছাই থাকলে সেটা বাতিল + undo */
            commit_text();
            if (sel_float) { gfx_surface_free(sel_img); sel_img = NULL; sel_float = 0; }
            sel_on = 0;
            undo();
            break;
        case M_REDO: commit_sel(); redo(); break;
        case M_CLEAR: commit_sel(); clear_picture(); break;
        case M_FLIPH: if (sel_on) apply_transform(0, 1, 0); else { commit_text(); flip(1); } break;
        case M_FLIPV: if (sel_on) apply_transform(0, 0, 0); else { commit_text(); flip(0); } break;
        case M_ROT: if (sel_on) apply_transform(1, 1, 0); else { commit_text(); rotate_right(); } break;
        case M_SIZE: commit_sel(); commit_text(); canvas_size(); break;
        case M_KEYS: ui_msgbox("Paint - keys", keys_text, UI_MB_OK | UI_MB_INFO); break;
        /* ২৮ঙ */
        case M_CUT: copy_sel(1); break;
        case M_COPY: copy_sel(0); break;
        case M_PASTE: paste_clip(); break;
        case M_PASTEFILE: paste_file(); break;
        case M_DELSEL: delete_sel(); break;
        case M_SELALL: select_all(); break;
        case M_CROP: crop_sel(); break;
        case M_ROTL: apply_transform(1, 3, 0); break;
        case M_ROT180: apply_transform(1, 2, 0); break;
        case M_RESIZE: commit_text(); resize_dialog(); break;
        case M_INVERT: apply_transform(2, 0, 0); break;
        case M_PROPS: image_properties(); break;
        case M_ZIN: zoom_step(1, -1, -1); break;
        case M_ZOUT: zoom_step(-1, -1, -1); break;
        case M_Z100: set_zoom(100, -1, -1); break;
        case M_GRID: show_grid = !show_grid; conf_save(); break;
        case M_COLOURS: { uint32_t c = color; if (edit_colours(&c)) color = c; break; }
        case M_TRANSP: sel_transparent = !sel_transparent; conf_save(); break;
        }

        /* ----- কাগজ ----- */
        gfx_fill_rect(s, x0, y0, vw, vh, GFX_RGB(120, 124, 130));
        over = ui_hover(&ui, x0, y0, vw, vh);
        cx = scroll_x + (ui.mx - x0) * 100 / zoom;        /* ২৮ঙ: zoom ধরে ছবির স্থানাঙ্ক */
        cy = scroll_y + (ui.my - y0) * 100 / zoom;

        /* চাপ শুরু */
        if (!drag && !sel_drag && over && (ui.pressed || ui.rpressed)) {
            int right = ui.rpressed && !ui.pressed;
            uint32_t c = right ? color2 : color;
            if (tool == T_FILL) {
                push_undo();
                gfx_flood_fill(canvas, cx, cy, c);
            } else if (tool == T_PICK) {
                uint32_t p = gfx_get_pixel(canvas, cx, cy) | 0xFF000000u;
                if (right) color2 = p; else color = p;
                set_tool(prev_tool);
            } else if (tool == T_TEXT) {
                commit_text();
                text_on = 1;
                text_x = cx;
                text_y = cy;
                text_buf[0] = '\0';
                snprintf(status, sizeof(status), "type the text, Enter places it, Esc cancels");
            } else if (tool == T_MAGNIFY) {                          /* ২৮ঙ */
                zoom_step(right ? -1 : 1, ui.mx - x0, ui.my - y0);
            } else if (tool == T_SELECT) {                           /* ২৮ঙ */
                if (!right && sel_on && cx >= sel_x && cx < sel_x + sel_w && cy >= sel_y && cy < sel_y + sel_h) {
                    if (sel_float && ctrl) stamp(canvas, sel_img, sel_x, sel_y, sel_transparent, color2);   /* কপি রেখে যাওয়া */
                    else if (!sel_float) lift_sel(ctrl);
                    sel_drag = 2;
                    sel_ox = cx - sel_x;
                    sel_oy = cy - sel_y;
                } else if (!right) {
                    commit_sel();
                    sel_drag = 1;
                    sel_on = 1;
                    sel_x = cx; sel_y = cy; sel_w = 0; sel_h = 0;
                    sx0 = cx; sy0 = cy;
                }
            } else {
                push_undo();
                drag_base = undo_n ? undo_st[undo_n - 1] : NULL;
                drag = right ? GFX_BUTTON_RIGHT : GFX_BUTTON_LEFT;
                drag_col = c;
                fill_other = right ? color : color2;
                sx0 = lx = cx;
                sy0 = ly = cy;
                if (tool == T_PENCIL || tool == T_BRUSH || tool == T_ERASER) stroke(tool, cx, cy, cx, cy, c);
            }
        } else if (sel_drag && (ui.buttons & GFX_BUTTON_LEFT)) {      /* ২৮ঙ: বাছাই টানা/সরানো */
            if (sel_drag == 1) {
                int ex = cx < 0 ? 0 : cx > canvas->w ? canvas->w : cx, ey = cy < 0 ? 0 : cy > canvas->h ? canvas->h : cy;
                sel_x = sx0 < ex ? sx0 : ex;
                sel_y = sy0 < ey ? sy0 : ey;
                sel_w = abs(ex - sx0);
                sel_h = abs(ey - sy0);
            } else {
                sel_x = cx - sel_ox;
                sel_y = cy - sel_oy;
                dirty = 1;
            }
        } else if (sel_drag) {
            if (sel_drag == 1) {
                clamp_sel();
                if (sel_on) snprintf(status, sizeof(status), "selected %dx%d - drag inside to move, Ctrl+drag copies", sel_w, sel_h);
            }
            sel_drag = 0;
        } else if (drag && (ui.buttons & drag)) {               /* টানা চলছে */
            int ex2 = cx, ey2 = cy;
            if (shift && is_shape(tool)) {                     /* ২৮ঙ: Shift = বর্গ/বৃত্ত/৪৫° */
                int dx = cx - sx0, dy = cy - sy0, m = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
                if (tool == T_LINE) {
                    if (abs(dx) > 2 * abs(dy)) ey2 = sy0;
                    else if (abs(dy) > 2 * abs(dx)) ex2 = sx0;
                    else { ex2 = sx0 + (dx < 0 ? -m : m); ey2 = sy0 + (dy < 0 ? -m : m); }
                } else { ex2 = sx0 + (dx < 0 ? -m : m); ey2 = sy0 + (dy < 0 ? -m : m); }
            }
            if (tool == T_PENCIL || tool == T_BRUSH || tool == T_ERASER) {
                if (cx != lx || cy != ly) stroke(tool, lx, ly, cx, cy, drag_col);
                lx = cx;
                ly = cy;
            } else if (tool == T_AIRBRUSH) {                    /* ২৮ঙ: ছিটানো রং (চেপে রাখলেও চলে) */
                int r = brush * 2 + 4, n = r * r / 6 + 2, j;
                for (j = 0; j < n; j++) {
                    int ax = rand() % (2 * r + 1) - r, ay = rand() % (2 * r + 1) - r;
                    if (ax * ax + ay * ay <= r * r) gfx_pixel(canvas, cx + ax, cy + ay, drag_col);
                }
                dirty = 1;
                ui.tick_ms = 30;
            } else if (drag_base) {                             /* ২৮ঙ: আকারের প্রিভিউ ছবিতেই (zoom-এ ঠিক থাকে) */
                gfx_blit(canvas, 0, 0, drag_base, 0, 0, -1, -1);
                draw_shape(canvas, tool, sx0, sy0, ex2, ey2, 0, 0, drag_col);
            }
            lx = ex2;
            ly = ey2;
        } else if (drag) {                                      /* ছাড়া হলো */
            if (is_shape(tool)) {
                if (drag_base) gfx_blit(canvas, 0, 0, drag_base, 0, 0, -1, -1);
                draw_shape(canvas, tool, sx0, sy0, lx, ly, 0, 0, drag_col);
                dirty = 1;
            }
            if (tool == T_AIRBRUSH) ui.tick_ms = 0;
            drag = 0;
            drag_base = NULL;
        }

        /* ছবি পর্দায় (zoom সহ), তারপর ভাসমান বাছাই, গ্রিড, দাগ */
        gfx_set_clip(s, x0, y0, vw, vh);
        if (zoom == 100) gfx_blit(s, x0, y0, canvas, scroll_x, scroll_y, canvas->w - scroll_x, canvas->h - scroll_y);
        else blit_zoomed(s, x0, y0, vw, vh, canvas, 0, 0, 0, 0);
        if (sel_float && sel_img) blit_zoomed(s, x0, y0, vw, vh, sel_img, sel_x, sel_y, sel_transparent, color2);
        if (show_grid && zoom >= 400) {
            int step = zoom / 100, gx, gy, ew = (canvas->w - scroll_x) * zoom / 100, eh = (canvas->h - scroll_y) * zoom / 100;
            if (ew > vw) ew = vw;
            if (eh > vh) eh = vh;
            for (gx = 0; gx <= ew; gx += step) gfx_fill_rect_alpha(s, x0 + gx, y0, 1, eh, 0x50808080u);
            for (gy = 0; gy <= eh; gy += step) gfx_fill_rect_alpha(s, x0, y0 + gy, ew, 1, 0x50808080u);
        }
        if (sel_on && sel_w > 0 && sel_h > 0)
            dashed_rect(s, x0 + (sel_x - scroll_x) * zoom / 100 - 1, y0 + (sel_y - scroll_y) * zoom / 100 - 1,
                        sel_w * zoom / 100 + 2, sel_h * zoom / 100 + 2);
        if (text_on) {                                          /* লেখার প্রিভিউ + কার্সর */
            int ex = x0 + (text_x - scroll_x) * zoom / 100, ey = y0 + (text_y - scroll_y) * zoom / 100, tw;
            float tz = (float)text_size * zoom / 100;
            if (font) tw = gfx_ttf_text(s, font, tz, ex, ey, text_buf, color);
            else tw = gfx_text(s, NULL, ex, ey, text_buf, color);
            if (ui.blink) gfx_vline(s, tw + 1, ey, (int)tz, GFX_RGB(255, 0, 0));
            gfx_rect(s, ex - 2, ey - 2, (tw - ex) + 6, (int)tz + 4, GFX_RGB(80, 80, 200));
        }
        gfx_reset_clip(s);

        /* ----- বাঁ পাশের টুলবার ----- */
        ui_panel(s, 0, y0, TOOLBAR_W, vh, T->face, 1);
        for (i = 0; i < T_COUNT; i++) {
            int bx = 4 + (i % 2) * 29, by = y0 + 4 + (i / 2) * 29;
            if (ui_do_button(&ui, bx, by, 27, 27, "")) set_tool(i);
            if (i == tool) {
                gfx_fill_rect(s, bx + 2, by + 2, 23, 23, T->select);
                gfx_rect(s, bx, by, 27, 27, T->accent);
            }
            tool_icon(s, i, bx + 3, by + 3, T->text);
        }
        {
            int oy = y0 + 4 + ((T_COUNT + 1) / 2) * 29 + 6;
            ui_separator(s, 4, oy - 4, TOOLBAR_W - 8);
            if (tool == T_TEXT) {
                for (i = 0; i < 5; i++) {
                    char b[8];
                    int by = oy + i * 20;
                    snprintf(b, sizeof(b), "%d", text_sizes[i]);
                    if (ui_clicked(&ui, 4, by, TOOLBAR_W - 8, 18)) text_size = text_sizes[i];
                    if (text_size == text_sizes[i]) gfx_fill_rect(s, 4, by, TOOLBAR_W - 8, 18, T->select);
                    ui_label(s, 12, by + 1, b, T->text);
                }
            } else if (tool == T_SELECT) {                         /* ২৮ঙ: স্বচ্ছ বাছাই */
                if (ui_clicked(&ui, 4, oy, TOOLBAR_W - 8, 22)) { sel_transparent = 0; conf_save(); }
                if (ui_clicked(&ui, 4, oy + 26, TOOLBAR_W - 8, 22)) { sel_transparent = 1; conf_save(); }
                gfx_fill_rect(s, 4, sel_transparent ? oy + 26 : oy, TOOLBAR_W - 8, 22, T->select);
                ui_label(s, 8, oy + 3, "Solid", T->text);
                ui_label(s, 8, oy + 29, "Clear", T->text);
            } else {
                for (i = 0; i < 4; i++) {
                    int by = oy + i * 18;
                    if (ui_clicked(&ui, 4, by, TOOLBAR_W - 8, 16)) brush = sizes[i];
                    if (brush == sizes[i]) gfx_fill_rect(s, 4, by, TOOLBAR_W - 8, 16, T->select);
                    gfx_fill_rect(s, 10, by + 8 - sizes[i] / 2, TOOLBAR_W - 20, sizes[i], T->text);
                }
                if (tool == T_RECT || tool == T_ELLIPSE || tool >= T_RRECT) {
                    int by = oy + 4 * 18 + 6;
                    if (ui_clicked(&ui, 2, by, 19, 22)) shape_fill = 0;
                    if (ui_clicked(&ui, 22, by, 19, 22)) shape_fill = 1;
                    if (ui_clicked(&ui, 42, by, 19, 22)) shape_fill = 2;           /* ২৮ঙ: রেখা + ভরাট */
                    gfx_fill_rect(s, 2 + shape_fill * 20, by, 19, 22, T->select);
                    gfx_rect(s, 5, by + 4, 13, 14, T->text);
                    gfx_fill_rect(s, 25, by + 4, 13, 14, T->text);
                    gfx_fill_rect(s, 45, by + 4, 13, 14, color2);
                    gfx_rect(s, 45, by + 4, 13, 14, T->text);
                }
            }
        }

        /* ----- নিচে রঙ ----- */
        ui_panel(s, 0, py, W, PALETTE_H, T->face, 1);
        gfx_fill_rect(s, 20, py + 18, 22, 22, color2);
        gfx_rect(s, 20, py + 18, 22, 22, T->dark);
        gfx_fill_rect(s, 8, py + 6, 22, 22, color);
        gfx_rect(s, 8, py + 6, 22, 22, T->light);
        for (i = 0; i < 20; i++) {
            int bx = 54 + (i % 10) * 21, by = py + 4 + (i / 10) * 21;
            gfx_fill_rect(s, bx, by, 19, 19, palette[i]);
            gfx_rect(s, bx, by, 19, 19, T->dark);
            if (ui_hover(&ui, bx, by, 19, 19)) {
                if (ui.pressed) color = palette[i];
                if (ui.rpressed) color2 = palette[i];
            }
        }
        {                                                       /* ২৮ঙ: নিজের রং + Edit colours */
            int cx0 = 54 + 10 * 21 + 8;
            for (i = 0; i < 10; i++) {
                int bx = cx0 + (i % 5) * 21, by = py + 4 + (i / 5) * 21;
                gfx_fill_rect(s, bx, by, 19, 19, i < ncustom ? custom[i] : T->field);
                gfx_rect(s, bx, by, 19, 19, T->dark);
                if (i < ncustom && ui_hover(&ui, bx, by, 19, 19)) {
                    if (ui.pressed) color = custom[i];
                    if (ui.rpressed) color2 = custom[i];
                }
            }
            if (ui_do_button(&ui, cx0 + 5 * 21 + 6, py + 10, 100, 26, "Edit colours")) {
                uint32_t c = color;
                if (edit_colours(&c)) color = c;
            }
            snprintf(st, sizeof(st), "size %d", tool == T_TEXT ? text_size : brush);
            ui_label(s, cx0 + 5 * 21 + 116, py + 16, st, T->text);
        }

        /* ----- স্ট্যাটাস ----- */
        {
            const char *name = strrchr(path, '/');
            char sz[40] = "", zm[16] = "";
            if (sel_on && sel_w > 0) snprintf(sz, sizeof(sz), "   sel %dx%d", sel_w, sel_h);
            if (zoom != 100) snprintf(zm, sizeof(zm), "   %d%%", zoom);
            if (over) snprintf(st, sizeof(st), "%d,%d   %dx%d%s%s   %s%s   %s", cx, cy, canvas->w, canvas->h, sz, zm,
                               name ? name + 1 : path, dirty ? " *" : "", status);
            else snprintf(st, sizeof(st), "%dx%d%s%s   %s%s   %s", canvas->w, canvas->h, sz, zm, name ? name + 1 : path,
                          dirty ? " *" : "", status);
            ui_statusbar(s, 0, H - STATUS_H, W, STATUS_H, st);
        }
        if (!gfx_windowed()) gfx_cursor_draw(s, ui.mx, ui.my);   /* পুরো পর্দায় নিজের মাউস-তীর (আগের মতো) */
        if (!running) ui_quit(&ui);
    }
    commit_sel();
    free_stack(undo_st, &undo_n);
    free_stack(redo_st, &redo_n);
    gfx_ttf_free(font);
    gfx_surface_free(canvas);
    gfx_quit();
    return 0;
}
