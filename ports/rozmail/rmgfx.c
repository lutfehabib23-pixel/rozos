/* rozmail 2.0 — মসৃণ আঁকা, আইকন, থিমের রং (rmgfx.h দেখো) */
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include "rmgfx.h"

struct rm_pal P;

uint32_t rm_mix(uint32_t a, uint32_t b, int pct)
{
    int ar = (a >> 16) & 255, ag = (a >> 8) & 255, ab = a & 255;
    int br = (b >> 16) & 255, bg = (b >> 8) & 255, bb = b & 255;
    return GFX_RGB(ar + (br - ar) * pct / 100, ag + (bg - ag) * pct / 100, ab + (bb - ab) * pct / 100);
}

uint32_t rm_alpha(uint32_t c, int a)
{
    if (a < 0) a = 0;
    if (a > 255) a = 255;
    return (c & 0xFFFFFFu) | ((uint32_t)a << 24);
}

static int lum(uint32_t c) { return (int)(((c >> 16) & 255) * 30 + ((c >> 8) & 255) * 59 + (c & 255) * 11) / 100; }

/* থিমের রং থেকে মেইলের রং — তিন থিমেই মেলে (Classic: Ebony/Obsidian, Modern: গাঢ় + নীল, Light: সাদা + নীল) */
void rm_palette_update(void)
{
    const struct ui_theme *T = ui_theme_get();
    P.classic = T->radius == 0;
    P.dark = lum(T->window_bg) < 128;
    P.radius = T->radius;
    P.flat = T->flat;
    P.text = T->text;
    P.dim = T->text_dim;
    P.accent = T->accent;
    P.field = T->field;
    P.field_text = T->field_text;
    if (P.classic) {                                   /* Ebony, Obsidian, Onyx, Jet Black */
        P.outer = T->menubar;
        P.pane = T->window_bg;
        P.list = rm_mix(T->field, T->window_bg, 35);
        P.page = T->field;
        P.card = T->face;
        P.hover = T->face_hover;
        P.sel = T->select;
        P.sel_text = GFX_RGB(255, 255, 255);
        P.line = T->light2;
        P.on_accent = GFX_RGB(20, 24, 18);
        P.chip = T->face;
        P.flag_bg = rm_mix(P.list, GFX_RGB(150, 120, 40), 22);
    } else if (P.dark) {                               /* Modern (Win11 dark) */
        P.outer = T->desktop;
        P.pane = T->window_bg;
        P.list = rm_mix(T->window_bg, GFX_RGB(255, 255, 255), 4);
        P.page = rm_mix(T->window_bg, GFX_RGB(255, 255, 255), 6);
        P.card = rm_mix(T->window_bg, GFX_RGB(255, 255, 255), 5);
        P.hover = rm_mix(P.list, GFX_RGB(255, 255, 255), 8);
        P.sel = rm_mix(P.list, T->accent, 24);
        P.sel_text = T->text;
        P.line = T->line;
        P.on_accent = GFX_RGB(0, 0, 0);
        P.chip = T->face;
        P.flag_bg = rm_mix(P.list, GFX_RGB(255, 196, 60), 12);
    } else {                                           /* Modern light */
        P.outer = rm_mix(T->desktop, T->accent, 7);
        P.pane = rm_mix(T->desktop, T->accent, 3);
        P.list = T->field;
        P.page = T->field;
        P.card = T->field;
        P.hover = rm_mix(T->field, T->accent, 6);
        P.sel = rm_mix(T->field, T->accent, 17);
        P.sel_text = T->text;
        P.line = T->line;
        P.on_accent = GFX_RGB(255, 255, 255);
        P.chip = rm_mix(T->field, T->desktop, 70);
        P.flag_bg = GFX_RGB(255, 249, 213);
    }
    P.text2 = rm_mix(P.text, P.list, 22);
    P.flag = P.dark ? GFX_RGB(255, 105, 90) : GFX_RGB(196, 43, 28);
}

/* ====================================================================== */
/*  মসৃণ আকার                                                              */
/* ====================================================================== */
static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

static void blend_cov(gfx_surface *s, int x, int y, uint32_t c, float cov)
{
    int a;
    if (cov <= 0.003f) return;
    a = (int)(((c >> 24) & 255) * cov + 0.5f);
    if (a >= 255) gfx_pixel(s, x, y, c | 0xFF000000u);
    else gfx_blend_pixel(s, x, y, rm_alpha(c, a));
}

/* গোল-কোণ আয়তক্ষেত্রের signed distance (ভেতরে ঋণাত্মক) — পিক্সেলের কেন্দ্রে */
static float sd_rrect(float px, float py, float x, float y, float w, float h, float r)
{
    float cx = x + w * 0.5f, cy = y + h * 0.5f;
    float qx = fabsf(px - cx) - (w * 0.5f - r), qy = fabsf(py - cy) - (h * 0.5f - r);
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    float in = qx > qy ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - r;
}

void rm_fill_rrect(gfx_surface *s, int x, int y, int w, int h, int r, uint32_t c)
{
    int row, col, a = (int)((c >> 24) & 255);
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r <= 0) {
        if (a >= 255) gfx_fill_rect(s, x, y, w, h, c);
        else gfx_fill_rect_alpha(s, x, y, w, h, c);
        return;
    }
    for (row = 0; row < h; row++) {
        if (row >= r && row < h - r) {                       /* মাঝের সারি: পুরো */
            if (a >= 255) gfx_hline(s, x, y + row, w, c);
            else gfx_fill_rect_alpha(s, x, y + row, w, 1, c);
            continue;
        }
        for (col = 0; col < w; col++) {
            if (col >= r && col < w - r) {
                if (a >= 255) gfx_hline(s, x + col, y + row, w - 2 * r, c);
                else gfx_fill_rect_alpha(s, x + col, y + row, w - 2 * r, 1, c);
                col = w - r - 1;
                continue;
            }
            blend_cov(s, x + col, y + row, c,
                      clampf(0.5f - sd_rrect(x + col + 0.5f, y + row + 0.5f, (float)x, (float)y, (float)w, (float)h, (float)r), 0, 1));
        }
    }
}

void rm_stroke_rrect(gfx_surface *s, int x, int y, int w, int h, int r, uint32_t c)
{
    int row, col;
    if (w <= 1 || h <= 1) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r <= 0) { gfx_rect(s, x, y, w, h, c); return; }
    for (row = 0; row < h; row++) {
        int band = row < r + 1 || row >= h - r - 1;
        for (col = 0; col < w; col++) {
            float d;
            if (!band && col > 1 && col < w - 2) { col = w - 3; continue; }
            if (band && row > 0 && row < h - 1 && col > r && col < w - r - 1) { col = w - r - 2; continue; }
            d = sd_rrect(x + col + 0.5f, y + row + 0.5f, x + 0.5f, y + 0.5f, w - 1.0f, h - 1.0f, (float)r);
            blend_cov(s, x + col, y + row, c, clampf(1.0f - fabsf(d), 0, 1));
        }
    }
}

void rm_fill_circle(gfx_surface *s, float cx, float cy, float r, uint32_t c)
{
    int x0 = (int)floorf(cx - r - 1), x1 = (int)ceilf(cx + r + 1), y0 = (int)floorf(cy - r - 1), y1 = (int)ceilf(cy + r + 1);
    int x, y;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            blend_cov(s, x, y, c, clampf(r - sqrtf(dx * dx + dy * dy) + 0.5f, 0, 1));
        }
}

void rm_shadow(gfx_surface *s, int x, int y, int w, int h, int r, int blur, int alpha)
{
    int row, col;
    if (blur < 1) return;
    for (row = -blur; row < h + blur; row++)
        for (col = -blur; col < w + blur; col++) {
            float d, t;
            if (row >= 0 && row < h && col >= r && col < w - r) { if (row > r) { col = w - r - 1; continue; } }
            d = sd_rrect(x + col + 0.5f, y + row + 0.5f, (float)x, (float)y, (float)w, (float)h, (float)r);
            if (d <= 0) continue;
            t = 1.0f - d / blur;
            if (t <= 0) continue;
            t = t * t;
            gfx_blend_pixel(s, x + col, y + row, GFX_RGBA(0, 0, 0, (int)(alpha * t)));
        }
}

/* ---------- avatar ---------- */
void rm_avatar(gfx_surface *s, gfx_font *f, int x, int y, int d, const char *name, const char *email)
{
    static const uint32_t C[] = {
        GFX_RGB(0, 120, 212), GFX_RGB(135, 100, 184), GFX_RGB(202, 80, 16), GFX_RGB(0, 153, 188),
        GFX_RGB(16, 124, 16), GFX_RGB(194, 57, 179), GFX_RGB(160, 110, 0), GFX_RGB(209, 52, 56),
        GFX_RGB(0, 120, 120), GFX_RGB(92, 46, 145)
    };
    unsigned h = 5381;
    const char *k = email && *email ? email : (name ? name : "?");
    char ini[16];
    int n = 0, word = 1, tw;
    const unsigned char *p = (const unsigned char *)(name && *name ? name : (email ? email : "?"));
    for (; *k; k++) h = h * 33 + (unsigned char)tolower((unsigned char)*k);
    rm_fill_circle(s, x + d / 2.0f, y + d / 2.0f, d / 2.0f, C[h % 10]);
    /* প্রথম দুই শব্দের প্রথম অক্ষর (UTF-8 অক্ষর পুরো) */
    for (; *p && n < 2; p++) {
        if (*p == ' ' || *p == '.' || *p == '_' || *p == '"' || *p == '\'' || *p == '<') { word = 1; continue; }
        if (*p == '@') break;
        if (word && (*p & 0xC0) != 0x80) {
            if (*p < 128) ini[n * 4] = (char)toupper(*p), ini[n * 4 + 1] = 0;
            else {
                int j = 0;
                ini[n * 4 + j++] = (char)*p;
                while (j < 3 && (p[j] & 0xC0) == 0x80) { ini[n * 4 + j] = (char)p[j]; j++; }
                ini[n * 4 + j] = 0;
            }
            n++;
            word = 0;
        }
    }
    {
        char out[16] = "";
        if (n > 0) strcat(out, ini);
        if (n > 1) strcat(out, ini + 4);
        if (!out[0]) strcpy(out, "?");
        tw = gfx_text_width(f, out);
        gfx_text(s, f, x + (d - tw) / 2, y + (d - gfx_font_height(f)) / 2, out, GFX_RGB(255, 255, 255));
    }
}

/* ====================================================================== */
/*  আইকন: ২০×২০ নকশায় রেখা/বৃত্ত/চাপ/ভরাট — পিক্সেলে দূরত্ব মেপে মসৃণ                  */
/* ====================================================================== */
enum { K_SEG, K_ARC, K_DISC, K_RR, K_TRI };
struct prim { int k; float a, b, c, d, e, f; };
static struct prim pr[64];
static int npr;
static float g_rot, g_rcx = 10, g_rcy = 10;          /* ঘোরানো (পিন) */

static void rot(float *x, float *y)
{
    float dx = *x - g_rcx, dy = *y - g_rcy, cs = cosf(g_rot), sn = sinf(g_rot);
    if (g_rot == 0) return;
    *x = g_rcx + dx * cs - dy * sn;
    *y = g_rcy + dx * sn + dy * cs;
}

static void seg(float x1, float y1, float x2, float y2)
{
    if (npr >= 64) return;
    rot(&x1, &y1); rot(&x2, &y2);
    pr[npr].k = K_SEG; pr[npr].a = x1; pr[npr].b = y1; pr[npr].c = x2; pr[npr].d = y2; npr++;
}

static void path(const float *p, int n, int closed)
{
    int i;
    for (i = 0; i + 1 < n; i++) seg(p[i * 2], p[i * 2 + 1], p[i * 2 + 2], p[i * 2 + 3]);
    if (closed && n > 2) seg(p[n * 2 - 2], p[n * 2 - 1], p[0], p[1]);
}

/* চাপ: কোণ ডিগ্রিতে, y নিচের দিকে (০ = ডানে, ৯০ = নিচে) */
static void arc(float cx, float cy, float r, float a0, float a1)
{
    if (npr >= 64) return;
    pr[npr].k = K_ARC; pr[npr].a = cx; pr[npr].b = cy; pr[npr].c = r;
    pr[npr].d = a0 * 3.14159265f / 180; pr[npr].e = a1 * 3.14159265f / 180; npr++;
}

static void ring(float cx, float cy, float r) { arc(cx, cy, r, 0, 360); }

static void disc(float cx, float cy, float r)
{
    if (npr >= 64) return;
    rot(&cx, &cy);
    pr[npr].k = K_DISC; pr[npr].a = cx; pr[npr].b = cy; pr[npr].c = r; npr++;
}

static void rr(float x, float y, float w, float h, float r)
{
    if (npr >= 64) return;
    pr[npr].k = K_RR; pr[npr].a = x; pr[npr].b = y; pr[npr].c = w; pr[npr].d = h; pr[npr].e = r; npr++;
}

static void tri(float x1, float y1, float x2, float y2, float x3, float y3)
{
    if (npr >= 64) return;
    rot(&x1, &y1); rot(&x2, &y2); rot(&x3, &y3);
    pr[npr].k = K_TRI; pr[npr].a = x1; pr[npr].b = y1; pr[npr].c = x2; pr[npr].d = y2; pr[npr].e = x3; pr[npr].f = y3; npr++;
}

static float d_seg(float px, float py, float ax, float ay, float bx, float by)
{
    float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay;
    float l = vx * vx + vy * vy, t = l > 0 ? (wx * vx + wy * vy) / l : 0;
    t = clampf(t, 0, 1);
    wx = px - (ax + vx * t); wy = py - (ay + vy * t);
    return sqrtf(wx * wx + wy * wy);
}

static float d_arc(float px, float py, const struct prim *q)
{
    float dx = px - q->a, dy = py - q->b, ang = atan2f(dy, dx), a0 = q->d, a1 = q->e, two = 6.2831853f;
    float span = a1 - a0;
    if (span >= two - 0.001f) return fabsf(sqrtf(dx * dx + dy * dy) - q->c);
    while (ang < a0) ang += two;
    while (ang >= a0 + two) ang -= two;
    if (ang <= a1) return fabsf(sqrtf(dx * dx + dy * dy) - q->c);
    {
        float e0x = q->a + q->c * cosf(a0) - px, e0y = q->b + q->c * sinf(a0) - py;
        float e1x = q->a + q->c * cosf(a1) - px, e1y = q->b + q->c * sinf(a1) - py;
        float d0 = sqrtf(e0x * e0x + e0y * e0y), d1 = sqrtf(e1x * e1x + e1y * e1y);
        return d0 < d1 ? d0 : d1;
    }
}

static float sd_tri(float px, float py, const struct prim *q)
{
    float d = d_seg(px, py, q->a, q->b, q->c, q->d), e;
    float s1 = (q->c - q->a) * (py - q->b) - (q->d - q->b) * (px - q->a);
    float s2 = (q->e - q->c) * (py - q->d) - (q->f - q->d) * (px - q->c);
    float s3 = (q->a - q->e) * (py - q->f) - (q->b - q->f) * (px - q->e);
    e = d_seg(px, py, q->c, q->d, q->e, q->f); if (e < d) d = e;
    e = d_seg(px, py, q->e, q->f, q->a, q->b); if (e < d) d = e;
    if ((s1 >= 0 && s2 >= 0 && s3 >= 0) || (s1 <= 0 && s2 <= 0 && s3 <= 0)) return -d;
    return d;
}

static void raster(gfx_surface *s, int x, int y, int size, uint32_t c, float stroke)
{
    float sc = size / 20.0f, hw = stroke * sc * 0.5f;
    int ix, iy, i;
    for (iy = 0; iy < size; iy++)
        for (ix = 0; ix < size; ix++) {
            float ux = (ix + 0.5f) / sc, uy = (iy + 0.5f) / sc, cov = 0, v;
            for (i = 0; i < npr && cov < 1; i++) {
                const struct prim *q = &pr[i];
                switch (q->k) {
                case K_SEG: v = hw + 0.5f - d_seg(ux, uy, q->a, q->b, q->c, q->d) * sc; break;
                case K_ARC: v = hw + 0.5f - d_arc(ux, uy, q) * sc; break;
                case K_DISC: { float dx = ux - q->a, dy = uy - q->b; v = 0.5f + (q->c - sqrtf(dx * dx + dy * dy)) * sc; break; }
                case K_RR: v = hw + 0.5f - fabsf(sd_rrect(ux, uy, q->a, q->b, q->c, q->d, q->e)) * sc; break;
                default: v = 0.5f - sd_tri(ux, uy, q) * sc; break;
                }
                v = clampf(v, 0, 1);
                if (v > cov) cov = v;
            }
            blend_cov(s, x + ix, y + iy, c, cov);
        }
}

static void mail_shape(float x, float y, float w, float h)
{
    rr(x, y, w, h, 1.6f);
    seg(x + 0.8f, y + 1.0f, x + w / 2, y + h * 0.55f);
    seg(x + w / 2, y + h * 0.55f, x + w - 0.8f, y + 1.0f);
}

static void reply_shape(float dx)
{
    seg(8 + dx, 5, 3.5f + dx, 9.5f); seg(3.5f + dx, 9.5f, 8 + dx, 14);
    seg(3.5f + dx, 9.5f, 12 + dx, 9.5f);
    arc(12 + dx, 13.5f, 4, -90, 0);
    seg(16 + dx, 13.5f, 16 + dx, 16.5f);
}

static void flag_shape(int fill)
{
    static const float F[] = { 5, 3.5f, 15.5f, 3.5f, 12.5f, 7.5f, 15.5f, 11.5f, 5, 11.5f };
    seg(5, 2.5f, 5, 17.5f);
    path(F, 5, 0);
    if (fill) { tri(5, 3.5f, 15.5f, 3.5f, 12.5f, 7.5f); tri(5, 3.5f, 12.5f, 7.5f, 5, 11.5f); tri(12.5f, 7.5f, 15.5f, 11.5f, 5, 11.5f); }
}

static void pin_shape(int fill)
{
    g_rot = 0.7854f;                                 /* ৪৫° */
    seg(7, 3, 13, 3);
    seg(8, 3, 8, 8); seg(12, 3, 12, 8);
    seg(8, 8, 5.5f, 10.5f); seg(12, 8, 14.5f, 10.5f); seg(5.5f, 10.5f, 14.5f, 10.5f);
    seg(10, 10.5f, 10, 17.5f);
    if (fill) { tri(8, 3, 12, 3, 12, 8); tri(8, 3, 12, 8, 8, 8); tri(8, 8, 12, 8, 14.5f, 10.5f); tri(8, 8, 14.5f, 10.5f, 5.5f, 10.5f); }
    g_rot = 0;
}

void rm_icon(gfx_surface *s, int id, int x, int y, int size, uint32_t c)
{
    float stroke = 1.45f;
    npr = 0;
    g_rot = 0;
    switch (id) {
    case RI_MAIL: mail_shape(2, 4.5f, 16, 11); break;
    case RI_UNREAD: mail_shape(2, 5, 14, 11); disc(16.2f, 4.6f, 2.6f); break;
    case RI_NEWMAIL: mail_shape(1.5f, 5.5f, 13, 10); seg(15.5f, 1.5f, 15.5f, 8.5f); seg(12, 5, 19, 5); break;
    case RI_CALENDAR:
        rr(3, 4, 14, 13, 2); seg(3, 8, 17, 8); seg(7, 2.2f, 7, 5.5f); seg(13, 2.2f, 13, 5.5f);
        disc(7, 11.3f, 0.95f); disc(10, 11.3f, 0.95f); disc(13, 11.3f, 0.95f); disc(7, 14.2f, 0.95f); disc(10, 14.2f, 0.95f);
        break;
    case RI_SETTINGS: {
        int k;
        ring(10, 10, 2.6f);
        ring(10, 10, 5.6f);
        for (k = 0; k < 8; k++) {
            float a = k * 0.7854f;
            seg(10 + 5.6f * cosf(a), 10 + 5.6f * sinf(a), 10 + 8 * cosf(a), 10 + 8 * sinf(a));
        }
        stroke = 1.6f;
        break;
    }
    case RI_HELP: ring(10, 10, 7.5f); arc(10, 8, 2.5f, 180, 400); seg(10, 10.5f, 10, 12); disc(10, 14.4f, 0.95f); break;
    case RI_INFO: ring(10, 10, 7.5f); seg(10, 9, 10, 14); disc(10, 6.3f, 0.95f); break;
    case RI_MENU: seg(3, 5.5f, 17, 5.5f); seg(3, 10, 17, 10); seg(3, 14.5f, 17, 14.5f); break;
    case RI_DELETE:
        seg(3, 5.5f, 17, 5.5f);
        { static const float L[] = { 7.8f, 5.5f, 7.8f, 3, 12.2f, 3, 12.2f, 5.5f }; path(L, 4, 0); }
        { static const float B[] = { 5, 5.5f, 6, 17, 14, 17, 15, 5.5f }; path(B, 4, 0); }
        seg(8.6f, 8.5f, 8.6f, 14); seg(11.4f, 8.5f, 11.4f, 14);
        break;
    case RI_ARCHIVE:
        rr(2.5f, 3.5f, 15, 4, 1);
        { static const float B[] = { 4, 7.5f, 4, 16.5f, 16, 16.5f, 16, 7.5f }; path(B, 4, 0); }
        seg(8, 10.5f, 12, 10.5f);
        break;
    case RI_JUNK: {
        static const float S[] = { 10, 2.5f, 16.5f, 5, 16, 11, 10, 17.5f, 4, 11, 3.5f, 5 };
        path(S, 6, 1);
        seg(10, 6.8f, 10, 10.8f);
        disc(10, 13.4f, 0.95f);
        break;
    }
    case RI_MOVE: {
        static const float F[] = { 2.5f, 5, 7.5f, 5, 9, 6.5f, 17.5f, 6.5f, 17.5f, 16, 2.5f, 16 };
        path(F, 6, 1);
        seg(6.5f, 11.3f, 13, 11.3f); seg(10.8f, 9, 13, 11.3f); seg(10.8f, 13.6f, 13, 11.3f);
        break;
    }
    case RI_REPLY: reply_shape(0); break;
    case RI_REPLYALL: reply_shape(1.5f); seg(5.5f, 5, 1, 9.5f); seg(1, 9.5f, 5.5f, 14); break;
    case RI_FORWARD:
        seg(12, 5, 16.5f, 9.5f); seg(16.5f, 9.5f, 12, 14); seg(16.5f, 9.5f, 8, 9.5f);
        arc(8, 13.5f, 4, 180, 270); seg(4, 13.5f, 4, 16.5f);
        break;
    case RI_READ: {
        static const float E[] = { 2.5f, 8.5f, 10, 3.5f, 17.5f, 8.5f, 17.5f, 16.5f, 2.5f, 16.5f };
        path(E, 5, 1);
        seg(2.5f, 8.5f, 10, 13.2f); seg(10, 13.2f, 17.5f, 8.5f);
        break;
    }
    case RI_FLAG: flag_shape(0); break;
    case RI_FLAG_FILL: flag_shape(1); break;
    case RI_PIN: pin_shape(0); break;
    case RI_PIN_FILL: pin_shape(1); break;
    case RI_UNDO:
        seg(7, 3.8f, 3.5f, 7.5f); seg(3.5f, 7.5f, 7, 11.2f); seg(3.5f, 7.5f, 11.5f, 7.5f);
        arc(11.5f, 12, 4.5f, -90, 90); seg(11.5f, 16.5f, 7, 16.5f);
        break;
    case RI_MORE: disc(4.5f, 10, 1.35f); disc(10, 10, 1.35f); disc(15.5f, 10, 1.35f); break;
    case RI_REFRESH:
        arc(10, 10, 6, -40, 250);
        seg(14.6f, 6.1f, 14.6f, 2.4f); seg(14.6f, 6.1f, 10.9f, 6.1f);
        break;
    case RI_SEARCH: ring(8.5f, 8.5f, 5.3f); seg(12.4f, 12.4f, 17, 17); stroke = 1.6f; break;
    case RI_FILTER: seg(3, 5.5f, 17, 5.5f); seg(5.5f, 10, 14.5f, 10); seg(8, 14.5f, 12, 14.5f); break;
    case RI_CHEV_DOWN: seg(5.5f, 7.5f, 10, 12); seg(10, 12, 14.5f, 7.5f); break;
    case RI_CHEV_UP: seg(5.5f, 12.5f, 10, 8); seg(10, 8, 14.5f, 12.5f); break;
    case RI_CHEV_RIGHT: seg(7.5f, 5.5f, 12, 10); seg(12, 10, 7.5f, 14.5f); break;
    case RI_INBOX: {
        static const float L[] = { 2.5f, 11, 6.5f, 11, 7.6f, 13.5f, 12.4f, 13.5f, 13.5f, 11, 17.5f, 11 };
        rr(2.5f, 3.5f, 15, 13, 2);
        path(L, 6, 0);
        break;
    }
    case RI_SENT: {
        static const float A[] = { 2.5f, 3.5f, 17.5f, 10, 2.5f, 16.5f, 5, 10 };
        path(A, 4, 1);
        seg(5, 10, 11, 10);
        break;
    }
    case RI_DRAFTS: {
        static const float L[] = { 3.5f, 16.5f, 4.2f, 13, 13.3f, 3.9f, 16.1f, 6.7f, 7, 15.8f, 3.5f, 16.5f };
        path(L, 6, 0);
        seg(11.4f, 5.8f, 14.2f, 8.6f);
        break;
    }
    case RI_FOLDER: {
        static const float F[] = { 2.5f, 5, 7.5f, 5, 9, 6.5f, 17.5f, 6.5f, 17.5f, 16, 2.5f, 16 };
        path(F, 6, 1);
        break;
    }
    case RI_STAR: {
        float p[20];
        int k;
        for (k = 0; k < 10; k++) {
            float a = -1.5708f + k * 0.62832f, r = (k & 1) ? 3.2f : 7.6f;
            p[k * 2] = 10 + r * cosf(a);
            p[k * 2 + 1] = 10.6f + r * sinf(a);
        }
        path(p, 10, 1);
        break;
    }
    case RI_IMPORTANT: seg(10, 4, 10, 12); disc(10, 15.5f, 1.1f); stroke = 1.8f; break;
    case RI_ALLMAIL: mail_shape(2, 6.5f, 13.5f, 10); seg(4.5f, 4, 17.5f, 4); seg(17.5f, 4, 17.5f, 13.5f); break;
    case RI_ATTACH:
        arc(10, 13.5f, 3.3f, 0, 180); seg(6.7f, 13.5f, 6.7f, 6); arc(9.4f, 6, 2.7f, 180, 360);
        seg(12.1f, 6, 12.1f, 13.2f); arc(10.6f, 13.2f, 1.5f, 0, 180); seg(9.1f, 13.2f, 9.1f, 7.2f);
        break;
    case RI_PANE: rr(2.5f, 3.5f, 15, 13, 2); seg(7.5f, 3.5f, 7.5f, 16.5f); break;
    case RI_READPANE: rr(2.5f, 3.5f, 15, 13, 2); seg(10.5f, 3.5f, 10.5f, 16.5f); seg(12.5f, 7, 15.5f, 7); seg(12.5f, 10, 15.5f, 10); break;
    case RI_PERSON: ring(10, 6.8f, 3.5f); arc(10, 18.5f, 7, 205, 335); break;
    case RI_CLOSE: seg(5, 5, 15, 15); seg(15, 5, 5, 15); break;
    case RI_ADD: seg(10, 4, 10, 16); seg(4, 10, 16, 10); break;
    case RI_COPY: {
        static const float L[] = { 3, 13.5f, 3, 3, 13.5f, 3 };
        rr(6, 6, 11.5f, 11.5f, 1.6f);
        path(L, 3, 0);
        break;
    }
    case RI_SAVE: rr(3, 3, 14, 14, 1.6f); rr(6.5f, 3, 7, 4.5f, 0.5f); rr(6, 11, 8, 6, 0.5f); break;
    default: return;
    }
    raster(s, x, y, size, c, stroke);
}

int rm_icon_button(ui_ctx *u, int id, int x, int y, int w, int h, int active, const char *tip, const char **hint)
{
    int hov = ui_hover(u, x, y, w, h), is = h - 12 > 22 ? 22 : (h - 12 < 16 ? 16 : h - 12);
    uint32_t bg = 0;
    if (active) bg = P.sel;
    else if (hov && (u->buttons & GFX_BUTTON_LEFT)) bg = rm_mix(P.hover, P.text, 8);
    else if (hov) bg = P.hover;
    if (bg) rm_fill_rrect(u->s, x, y, w, h, P.radius ? 4 : 0, bg);
    if (P.classic && hov) gfx_rect(u->s, x, y, w, h, P.line);
    rm_icon(u->s, id, x + (w - is) / 2, y + (h - is) / 2, is, active ? P.accent : P.text);
    if (hov && tip && hint) *hint = tip;
    return ui_clicked(u, x, y, w, h);
}
