/* rozOS — rozglyph: মসৃণ আঁকা, রেখা-আইকন, Acrylic আর Windows 11-ধাঁচের মেনু (ধাপ ৩৬ঙ) — rozglyph.h দেখো
 *
 * কৌশল: প্রতিটা পিক্সেলের কেন্দ্র থেকে আকারের দূরত্ব (signed distance) মেপে কতটা ঢাকা পড়ল (coverage) —
 * তাই কিনারা খাঁজকাটা নয়। আইকনের নকশা ২০×২০ এককে, যেকোনো মাপে আঁকা যায়। */
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include "rozglyph.h"
#include "rozui.h"

static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

static uint32_t opaque(uint32_t c) { return (c >> 24) ? c : (c | 0xFF000000u); }

uint32_t ug_mix(uint32_t a, uint32_t b, int pct)
{
    int ar = (int)GFX_R(a), ag = (int)GFX_G(a), ab = (int)GFX_B(a);
    int br = (int)GFX_R(b), bg = (int)GFX_G(b), bb = (int)GFX_B(b);
    return GFX_RGB(ar + (br - ar) * pct / 100, ag + (bg - ag) * pct / 100, ab + (bb - ab) * pct / 100);
}

static void blend_cov(gfx_surface *s, int x, int y, uint32_t c, float cov)
{
    int a;
    if (cov <= 0.003f) return;
    a = (int)(((c >> 24) & 255) * cov + 0.5f);
    if (a >= 255) gfx_pixel(s, x, y, c | 0xFF000000u);
    else if (a > 0) gfx_blend_pixel(s, x, y, (c & 0xFFFFFFu) | ((uint32_t)a << 24));
}

/* গোল-কোণ আয়তক্ষেত্রের signed distance (ভেতরে ঋণাত্মক) */
static float sd_rrect(float px, float py, float x, float y, float w, float h, float r)
{
    float cx = x + w * 0.5f, cy = y + h * 0.5f;
    float qx = fabsf(px - cx) - (w * 0.5f - r), qy = fabsf(py - cy) - (h * 0.5f - r);
    float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
    float in = qx > qy ? qx : qy;
    return sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - r;
}

void ug_fill_rrect(gfx_surface *s, int x, int y, int w, int h, int r, uint32_t c)
{
    int row, col, a;
    c = opaque(c);
    a = (int)((c >> 24) & 255);
    if (w <= 0 || h <= 0) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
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

void ug_stroke_rrect(gfx_surface *s, int x, int y, int w, int h, int r, uint32_t c)
{
    int row, col;
    c = opaque(c);
    if (w <= 1 || h <= 1) return;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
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

void ug_fill_circle(gfx_surface *s, float cx, float cy, float r, uint32_t c)
{
    int x0 = (int)floorf(cx - r - 1), x1 = (int)ceilf(cx + r + 1), y0 = (int)floorf(cy - r - 1), y1 = (int)ceilf(cy + r + 1);
    int x, y;
    c = opaque(c);
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            blend_cov(s, x, y, c, clampf(r - sqrtf(dx * dx + dy * dy) + 0.5f, 0, 1));
        }
}

void ug_shadow(gfx_surface *s, int x, int y, int w, int h, int r, int blur, int alpha)
{
    int row, col;
    if (blur < 1) return;
    for (row = -blur; row < h + blur; row++)
        for (col = -blur; col < w + blur; col++) {
            float d, t;
            if (row >= 0 && row < h && col >= r && col < w - r) { col = w - r - 1; continue; }   /* ভেতরে আঁকা নয় */
            d = sd_rrect(x + col + 0.5f, y + row + 0.5f, (float)x, (float)y, (float)w, (float)h, (float)r);
            if (d <= 0) continue;
            t = 1.0f - d / blur;
            if (t <= 0) continue;
            t = t * t;
            gfx_blend_pixel(s, x + col, y + row, GFX_RGBA(0, 0, 0, (int)(alpha * t)));
        }
}

/* ====================================================================== */
/*  আইকন: ২০×২০ নকশায় রেখা/চাপ/বৃত্ত/ত্রিভুজ                                 */
/* ====================================================================== */
enum { K_SEG, K_ARC, K_DISC, K_RR, K_TRI, K_FRR };
struct prim { int k; float a, b, c, d, e, f; };
static struct prim pr[80];
static int npr;

static void seg(float x1, float y1, float x2, float y2)
{
    if (npr >= 80) return;
    pr[npr].k = K_SEG; pr[npr].a = x1; pr[npr].b = y1; pr[npr].c = x2; pr[npr].d = y2; npr++;
}

static void path(const float *p, int n, int closed)
{
    int i;
    for (i = 0; i + 1 < n; i++) seg(p[i * 2], p[i * 2 + 1], p[i * 2 + 2], p[i * 2 + 3]);
    if (closed && n > 2) seg(p[n * 2 - 2], p[n * 2 - 1], p[0], p[1]);
}

/* চাপ: কোণ ডিগ্রিতে, y নিচের দিকে (০ = ডানে, ৯০ = নিচে, ২৭০ = ওপরে); a0 < a1, ঘড়ির কাঁটার দিকে */
static void arc(float cx, float cy, float r, float a0, float a1)
{
    if (npr >= 80) return;
    pr[npr].k = K_ARC; pr[npr].a = cx; pr[npr].b = cy; pr[npr].c = r;
    pr[npr].d = a0 * 3.14159265f / 180; pr[npr].e = a1 * 3.14159265f / 180; npr++;
}

static void ring(float cx, float cy, float r) { arc(cx, cy, r, 0, 360); }

static void disc(float cx, float cy, float r)
{
    if (npr >= 80) return;
    pr[npr].k = K_DISC; pr[npr].a = cx; pr[npr].b = cy; pr[npr].c = r; npr++;
}

static void rr(float x, float y, float w, float h, float r)
{
    if (npr >= 80) return;
    pr[npr].k = K_RR; pr[npr].a = x; pr[npr].b = y; pr[npr].c = w; pr[npr].d = h; pr[npr].e = r; npr++;
}

static void frr(float x, float y, float w, float h, float r)    /* ভরা */
{
    if (npr >= 80) return;
    pr[npr].k = K_FRR; pr[npr].a = x; pr[npr].b = y; pr[npr].c = w; pr[npr].d = h; pr[npr].e = r; npr++;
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
    if (a1 - a0 >= two - 0.001f) return fabsf(sqrtf(dx * dx + dy * dy) - q->c);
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

/* জমা আকারগুলো size×size জায়গায়; stroke = রেখার চওড়া (২০-এককে) */
static void raster(gfx_surface *s, int x, int y, int size, uint32_t c, float stroke)
{
    float sc = size / 20.0f, hw = stroke * sc * 0.5f;
    int ix, iy, i;
    c = opaque(c);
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
                case K_FRR: v = 0.5f - sd_rrect(ux, uy, q->a, q->b, q->c, q->d, q->e) * sc; break;
                default: v = 0.5f - sd_tri(ux, uy, q) * sc; break;
                }
                v = clampf(v, 0, 1);
                if (v > cov) cov = v;
            }
            blend_cov(s, x + ix, y + iy, c, cov);
        }
    npr = 0;
}

static void file_shape(void)
{
    static const float F[] = { 5, 2.5f, 11.5f, 2.5f, 15.5f, 6.5f, 15.5f, 17.5f, 5, 17.5f };
    static const float G[] = { 11.5f, 2.5f, 11.5f, 6.5f, 15.5f, 6.5f };
    path(F, 5, 1);
    path(G, 3, 0);
}

static void search_shape(void)
{
    ring(8.5f, 8.5f, 5);
    seg(12.3f, 12.3f, 16.5f, 16.5f);
}

static void lock_body(void)
{
    rr(4, 9, 12, 8.5f, 1.8f);
    disc(10, 13.2f, 1.1f);
}

static void eye_shape(void)
{
    arc(10, 16, 9.6f, 218.7f, 321.3f);
    arc(10, 4, 9.6f, 38.7f, 141.3f);
    ring(10, 10, 2.6f);
}

static void speaker_body(void)
{
    static const float P[] = { 2.5f, 7.5f, 5.5f, 7.5f, 9.5f, 4, 9.5f, 16, 5.5f, 12.5f, 2.5f, 12.5f };
    path(P, 6, 1);
}

void ug_glyph(gfx_surface *s, int id, int x, int y, int size, uint32_t c)
{
    float stroke = 1.5f;
    npr = 0;
    switch (id) {
    case UG_ADD: ring(10, 10, 7.5f); seg(10, 6, 10, 14); seg(6, 10, 14, 10); break;
    case UG_FOLDER: { static const float P[] = { 2.5f, 4.5f, 7.5f, 4.5f, 9.5f, 6.5f, 17.5f, 6.5f, 17.5f, 15.5f, 2.5f, 15.5f };
        path(P, 6, 1); seg(2.5f, 8.5f, 17.5f, 8.5f); break; }
    case UG_FOLDER_OPEN: { static const float A[] = { 2.5f, 15.5f, 2.5f, 4.5f, 7.5f, 4.5f, 9.5f, 6.5f, 15, 6.5f, 15, 8.5f };
        static const float B[] = { 2.5f, 15.5f, 5, 8.5f, 18, 8.5f, 15.5f, 15.5f };
        path(A, 6, 0); path(B, 4, 1); break; }
    case UG_FILE: file_shape(); break;
    case UG_FILE_TEXT: file_shape(); seg(7.5f, 10, 13, 10); seg(7.5f, 12.5f, 13, 12.5f); seg(7.5f, 15, 11, 15); break;
    case UG_DOC: file_shape(); frr(7.5f, 8.5f, 5.5f, 3, 0.6f); seg(7.5f, 13.5f, 13, 13.5f); seg(7.5f, 15.5f, 11, 15.5f); break;
    case UG_CODE: seg(7, 6, 3, 10); seg(3, 10, 7, 14); seg(13, 6, 17, 10); seg(17, 10, 13, 14); seg(11.5f, 4.5f, 8.5f, 15.5f); break;
    case UG_GLOBE: ring(10, 10, 7.5f); seg(2.5f, 10, 17.5f, 10); arc(16, 10, 8.5f, 135, 225); arc(4, 10, 8.5f, -45, 45);
        seg(4.2f, 6.3f, 15.8f, 6.3f); seg(4.2f, 13.7f, 15.8f, 13.7f); break;
    case UG_OPEN: { static const float P[] = { 9, 4, 4, 4, 4, 16, 16, 16, 16, 11 };
        path(P, 5, 0); seg(10, 10, 16.5f, 3.5f); seg(11.5f, 3.5f, 16.5f, 3.5f); seg(16.5f, 3.5f, 16.5f, 8.5f); break; }
    case UG_CUT: ring(6, 14.5f, 2.5f); ring(14, 14.5f, 2.5f); seg(7.6f, 12.6f, 14.5f, 3); seg(12.4f, 12.6f, 5.5f, 3); break;
    case UG_COPY: { static const float P[] = { 3.5f, 13, 3.5f, 4.5f, 5, 3, 12.5f, 3 };
        path(P, 4, 0); rr(7, 6.5f, 10, 11.5f, 1.8f); break; }
    case UG_PASTE: rr(4, 4, 12, 14, 1.8f); frr(7, 2.5f, 6, 3, 1); seg(7, 10, 13, 10); seg(7, 13, 11.5f, 13); break;
    case UG_RENAME: { static const float P[] = { 13, 3.5f, 16.5f, 7, 7, 16.5f, 3.5f, 16.5f, 3.5f, 13 };
        path(P, 5, 1); seg(11.5f, 5, 15, 8.5f); break; }
    case UG_DELETE: { static const float A[] = { 8, 5, 8, 3, 12, 3, 12, 5 };
        static const float B[] = { 4.5f, 5, 5.5f, 17, 14.5f, 17, 15.5f, 5 };
        seg(3, 5, 17, 5); path(A, 4, 0); path(B, 4, 0); seg(8.3f, 8, 8.6f, 14); seg(11.7f, 8, 11.4f, 14); break; }
    case UG_REMOVE: ring(10, 10, 7.5f); seg(6, 10, 14, 10); break;
    case UG_LOCK: lock_body(); arc(10, 8, 3.5f, 180, 360); seg(6.5f, 8, 6.5f, 9); seg(13.5f, 8, 13.5f, 9); break;
    case UG_UNLOCK: lock_body(); arc(10, 6.5f, 3.5f, 180, 340); seg(6.5f, 6.5f, 6.5f, 9); break;
    case UG_EYE: eye_shape(); break;
    case UG_EYE_OFF: eye_shape(); seg(3.5f, 3.5f, 16.5f, 16.5f); break;
    case UG_PIN: { static const float P[] = { 7.5f, 3, 12.5f, 3, 12, 4, 12, 8.5f, 14.5f, 11, 5.5f, 11, 8, 8.5f, 8, 4 };
        path(P, 8, 1); seg(10, 11, 10, 17.5f); break; }
    case UG_IMAGE: { static const float P[] = { 3, 14.5f, 7, 10, 10.5f, 13.5f, 13, 11, 17, 14.5f };
        rr(2.5f, 4, 15, 12, 1.8f); ring(13, 7.8f, 1.5f); path(P, 5, 0); break; }
    case UG_SETTINGS: {                              /* গিয়ার: ৮টা দাঁত, ভেতরে বৃত্ত */
        float P[64];
        int k;
        for (k = 0; k < 8; k++) {
            float a = k * 45.0f, da[4] = { -17, -9, 9, 17 }, rd[4] = { 6.0f, 8.0f, 8.0f, 6.0f };
            int j;
            for (j = 0; j < 4; j++) {
                float t = (a + da[j]) * 3.14159265f / 180;
                P[(k * 4 + j) * 2] = 10 + rd[j] * cosf(t);
                P[(k * 4 + j) * 2 + 1] = 10 + rd[j] * sinf(t);
            }
        }
        path(P, 32, 1);
        ring(10, 10, 2.6f);
        break; }
    case UG_REFRESH: arc(10, 10, 6.5f, -40, 270); seg(10, 3.5f, 7.2f, 1.2f); seg(10, 3.5f, 7.2f, 5.8f); break;
    case UG_INFO: ring(10, 10, 7.5f); seg(10, 9, 10, 14); disc(10, 6.3f, 1.05f); break;
    case UG_SAVE: { static const float A[] = { 3.5f, 3.5f, 13.5f, 3.5f, 16.5f, 6.5f, 16.5f, 16.5f, 3.5f, 16.5f };
        static const float B[] = { 6.5f, 3.5f, 6.5f, 7, 12.5f, 7, 12.5f, 3.5f };
        static const float C[] = { 6, 16.5f, 6, 11, 14, 11, 14, 16.5f };
        path(A, 5, 1); path(B, 4, 0); path(C, 4, 0); break; }
    case UG_CLOSE: seg(5, 5, 15, 15); seg(15, 5, 5, 15); break;
    case UG_UNDO: { static const float P[] = { 7, 4, 3.5f, 7.5f, 7, 11 };
        path(P, 3, 0); seg(3.5f, 7.5f, 12, 7.5f); arc(12, 12, 4.5f, -90, 90); seg(12, 16.5f, 8, 16.5f); break; }
    case UG_REDO: { static const float P[] = { 13, 4, 16.5f, 7.5f, 13, 11 };
        path(P, 3, 0); seg(16.5f, 7.5f, 8, 7.5f); arc(8, 12, 4.5f, 90, 270); seg(8, 16.5f, 12, 16.5f); break; }
    case UG_SELECT: rr(3, 3, 14, 14, 1.8f); frr(6.5f, 6.5f, 7, 7, 1); break;
    case UG_SEARCH: search_shape(); break;
    case UG_PRINT: { static const float A[] = { 6, 7, 6, 3, 14, 3, 14, 7 };
        static const float B[] = { 6, 12, 6, 17, 14, 17, 14, 12 };
        path(A, 4, 0); rr(3, 7, 14, 7, 1.8f); path(B, 4, 1); break; }
    case UG_ZOOM_IN: search_shape(); seg(6, 8.5f, 11, 8.5f); seg(8.5f, 6, 8.5f, 11); break;
    case UG_ZOOM_OUT: search_shape(); seg(6, 8.5f, 11, 8.5f); break;
    case UG_HELP: ring(10, 10, 7.5f); arc(10, 7.8f, 2.6f, 180, 405); seg(11.84f, 9.64f, 10, 11); seg(10, 11, 10, 12);
        disc(10, 14.6f, 1.05f); break;
    case UG_TERMINAL: { static const float P[] = { 5.5f, 8, 8, 10.5f, 5.5f, 13 };
        rr(2.5f, 3.5f, 15, 13, 1.8f); path(P, 3, 0); seg(9.5f, 13, 13.5f, 13); break; }
    case UG_PLAY: { static const float P[] = { 6, 4, 16, 10, 6, 16 }; path(P, 3, 1); break; }
    case UG_DOWNLOAD: { static const float P[] = { 6, 9, 10, 13, 14, 9 };
        seg(10, 3, 10, 12.5f); path(P, 3, 0); seg(4, 16.5f, 16, 16.5f); break; }
    case UG_SORT: { static const float A[] = { 3, 13, 6, 16, 9, 13 }, B[] = { 11, 7, 14, 4, 17, 7 };
        seg(6, 4, 6, 16); path(A, 3, 0); seg(14, 16, 14, 4); path(B, 3, 0); break; }
    case UG_VIEW: rr(3, 3, 6, 6, 1); rr(11, 3, 6, 6, 1); rr(3, 11, 6, 6, 1); rr(11, 11, 6, 6, 1); break;
    case UG_ROTATE: arc(10, 11, 6, 0, 270); seg(10, 5, 7.2f, 2.7f); seg(10, 5, 7.2f, 7.3f); break;
    case UG_SHARE: ring(15, 5, 2.2f); ring(5, 10, 2.2f); ring(15, 15, 2.2f); seg(7, 9, 13, 6); seg(7, 11, 13, 14); break;
    case UG_APPS: { int i, j; for (i = 0; i < 3; i++) for (j = 0; j < 3; j++) disc(4.5f + i * 5.5f, 4.5f + j * 5.5f, 1.4f); break; }
    case UG_LAN: rr(3, 4, 14, 10, 1.8f); seg(6.5f, 6.8f, 6.5f, 8.8f); seg(8.8f, 6.8f, 8.8f, 8.8f); seg(11.2f, 6.8f, 11.2f, 8.8f);
        seg(13.5f, 6.8f, 13.5f, 8.8f); { static const float P[] = { 7.5f, 14, 7.5f, 16.5f, 12.5f, 16.5f, 12.5f, 14 }; path(P, 4, 0); } break;
    case UG_USB: { static const float A[] = { 8, 5.5f, 10, 3, 12, 5.5f }, B[] = { 10, 13, 5.5f, 10.5f, 5.5f, 8 },
                   C[] = { 10, 11, 14.5f, 8.5f, 14.5f, 7.5f };
        seg(10, 3.5f, 10, 15.5f); path(A, 3, 0); path(B, 3, 0); path(C, 3, 0);
        disc(5.5f, 7, 1.4f); frr(13.3f, 5.2f, 2.4f, 2.4f, 0.3f); disc(10, 16.3f, 1.7f); break; }
    case UG_BLUETOOTH: { static const float P[] = { 5.5f, 6.5f, 14, 13.5f, 10, 17, 10, 3, 14, 6.5f, 5.5f, 13.5f };
        path(P, 6, 0); break; }
    case UG_MIC: rr(7.5f, 2.5f, 5, 9.5f, 2.5f); arc(10, 9, 5, 0, 180); seg(10, 14, 10, 17); seg(7, 17, 13, 17); break;
    case UG_XMARK: seg(4, 4, 16, 16); seg(16, 4, 4, 16); stroke = 2.0f; break;
    case UG_SPEAKER: speaker_body(); break;
    case UG_CHEVRON: seg(8, 5, 13, 10); seg(13, 10, 8, 15); break;
    case UG_POWER: arc(10, 11, 6.5f, -55, 235); seg(10, 3, 10, 10); break;   /* ধাপ ৩৭ঠ */
    /* ধাপ ৩৭ঠ: Images-এর টুলবার */
    case UG_ARROW_LEFT: seg(16, 10, 4, 10); seg(4, 10, 9, 5); seg(4, 10, 9, 15); break;
    case UG_ARROW_RIGHT: seg(4, 10, 16, 10); seg(16, 10, 11, 5); seg(16, 10, 11, 15); break;
    case UG_ROTATE_L: arc(10, 11, 6, -90, 180); seg(10, 5, 12.8f, 2.7f); seg(10, 5, 12.8f, 7.3f); break;
    case UG_FLIP_H: { static const float A[] = { 8, 4.5f, 8, 15.5f, 2.5f, 15.5f };
        static const float B[] = { 12, 4.5f, 12, 15.5f, 17.5f, 15.5f };
        path(A, 3, 1); path(B, 3, 1); seg(10, 2.5f, 10, 4); seg(10, 6.5f, 10, 8); seg(10, 10.5f, 10, 12); seg(10, 14.5f, 10, 16); break; }
    case UG_FLIP_V: { static const float A[] = { 4.5f, 8, 15.5f, 8, 15.5f, 2.5f };
        static const float B[] = { 4.5f, 12, 15.5f, 12, 15.5f, 17.5f };
        path(A, 3, 1); path(B, 3, 1); seg(2.5f, 10, 4, 10); seg(6.5f, 10, 8, 10); seg(10.5f, 10, 12, 10); seg(14.5f, 10, 16, 10); break; }
    case UG_CROP: seg(6, 2.5f, 6, 14); seg(6, 14, 17.5f, 14); seg(2.5f, 6, 14, 6); seg(14, 6, 14, 17.5f); break;
    case UG_RESIZE: rr(3, 9, 8, 8, 1); seg(10, 10, 16.5f, 3.5f); seg(16.5f, 3.5f, 12, 3.5f); seg(16.5f, 3.5f, 16.5f, 8); break;
    case UG_FIT: seg(3, 7.5f, 3, 3); seg(3, 3, 7.5f, 3); seg(12.5f, 3, 17, 3); seg(17, 3, 17, 7.5f);
        seg(17, 12.5f, 17, 17); seg(17, 17, 12.5f, 17); seg(7.5f, 17, 3, 17); seg(3, 17, 3, 12.5f); break;
    /* ধাপ ৩৮জ: Files */
    case UG_ARROW_UP: seg(10, 16, 10, 4); seg(10, 4, 5, 9); seg(10, 4, 15, 9); break;
    case UG_HOME: { static const float P[] = { 3, 9.5f, 10, 3, 17, 9.5f };
        path(P, 3, 0); seg(5, 8, 5, 17); seg(15, 8, 15, 17); seg(5, 17, 15, 17); seg(8.5f, 17, 8.5f, 12); seg(8.5f, 12, 11.5f, 12); seg(11.5f, 12, 11.5f, 17); break; }
    case UG_MORE: ring(4.5f, 10, 1.1f); ring(10, 10, 1.1f); ring(15.5f, 10, 1.1f); break;
    case UG_PC: rr(2.5f, 3.5f, 15, 10, 1.2f); seg(10, 13.5f, 10, 16.5f); seg(6, 16.5f, 14, 16.5f); break;
    case UG_DETAILS: seg(3, 5, 4.5f, 5); seg(7, 5, 17, 5); seg(3, 10, 4.5f, 10); seg(7, 10, 17, 10); seg(3, 15, 4.5f, 15); seg(7, 15, 17, 15); break;
    case UG_SHORTCUT: rr(2.5f, 2.5f, 15, 15, 2); seg(7, 13, 13, 7); seg(13, 7, 9, 7); seg(13, 7, 13, 11); break;
    case UG_STAR: { float P[20]; int k;
        for (k = 0; k < 10; k++) { float a = (-90 + k * 36) * 3.14159265f / 180, r = (k & 1) ? 3.2f : 7.5f;
            P[k * 2] = 10 + r * cosf(a); P[k * 2 + 1] = 10.5f + r * sinf(a); }
        path(P, 10, 1); break; }
    default: return;
    }
    raster(s, x, y, size, c, stroke);
}

void ug_wifi(gfx_surface *s, int x, int y, int size, int level, uint32_t c_on, uint32_t c_off)
{
    int pass;
    for (pass = 0; pass < 2; pass++) {               /* ০ = নিভানো দাগ, ১ = জ্বলা দাগ */
        int k;
        npr = 0;
        for (k = 0; k < 4; k++) {
            int on = k < level;
            if (on != pass) continue;
            if (k == 0) disc(10, 16, 1.6f);
            else arc(10, 16.5f, 4.2f * k, 225, 315);
        }
        if (npr) raster(s, x, y, size, pass ? c_on : c_off, 1.7f);
    }
}

void ug_speaker(gfx_surface *s, int x, int y, int size, int level, uint32_t c, uint32_t c_mute)
{
    npr = 0;
    speaker_body();
    if (level >= 1) arc(10, 10, 3.2f, -45, 45);
    if (level >= 2) arc(10, 10, 5.8f, -45, 45);
    if (level >= 3) arc(10, 10, 8.4f, -45, 45);
    raster(s, x, y, size, c, 1.5f);
    if (level < 0) {
        seg(12.5f, 7.5f, 17.5f, 12.5f);
        seg(17.5f, 7.5f, 12.5f, 12.5f);
        raster(s, x, y, size, c_mute, 1.6f);
    }
}

/* ---------- মেনুর লেখা → আইকন ---------- */
static int has(const char *l, const char *w) { return strstr(l, w) != NULL; }
static int starts(const char *l, const char *w) { return !strncmp(l, w, strlen(w)); }

int ug_glyph_for_label(const char *label)
{
    char l[64];
    int i;
    if (!label || !label[0] || label[0] == '-') return UG_NONE;
    for (i = 0; label[i] && i < 63; i++) l[i] = (char)tolower((unsigned char)label[i]);
    l[i] = 0;
    if (has(l, "hidden icons")) return starts(l, "hide") ? UG_EYE_OFF : UG_EYE;
    if (starts(l, "unhide") || starts(l, "show hidden")) return UG_EYE;
    if (starts(l, "hide")) return UG_EYE_OFF;
    if (starts(l, "show in files") || starts(l, "open folder") || starts(l, "open containing")) return UG_FOLDER_OPEN;
    if (has(l, "folder") && !starts(l, "paste") && !starts(l, "lock") && !starts(l, "unlock")) return UG_FOLDER;
    if (has(l, "(.txt)") || starts(l, "text document") || starts(l, "new text")) return UG_FILE_TEXT;
    if (has(l, "(.c)") || has(l, "(.cpp)") || has(l, "source file")) return UG_CODE;
    if (has(l, "(.html)") || starts(l, "web page")) return UG_GLOBE;
    if (has(l, "(.rwd)") || has(l, "document")) return UG_DOC;
    if (starts(l, "add icon") || starts(l, "add to desktop")) return UG_PIN;
    if (!strcmp(l, "new") || starts(l, "new ") || starts(l, "new...") || starts(l, "add ")) return UG_ADD;
    if (starts(l, "open with") || starts(l, "open in")) return UG_APPS;
    if (starts(l, "open")) return UG_OPEN;
    if (starts(l, "cut")) return UG_CUT;
    if (starts(l, "copy")) return UG_COPY;
    if (starts(l, "paste")) return UG_PASTE;
    if (starts(l, "rename") || starts(l, "edit")) return UG_RENAME;
    if (starts(l, "remove from") || starts(l, "unpin")) return UG_REMOVE;
    if (starts(l, "delete") || starts(l, "move to trash") || starts(l, "remove")) return UG_DELETE;
    if (starts(l, "unlock")) return UG_UNLOCK;
    if (starts(l, "lock")) return UG_LOCK;
    if (starts(l, "pin")) return UG_PIN;
    if (has(l, "wallpaper") || has(l, "background") || has(l, "picture")) return UG_IMAGE;
    if (has(l, "settings") || starts(l, "options") || starts(l, "preferences")) return UG_SETTINGS;
    if (starts(l, "refresh") || starts(l, "reload")) return UG_REFRESH;
    if (starts(l, "about") || starts(l, "properties") || starts(l, "info")) return UG_INFO;
    if (starts(l, "save")) return UG_SAVE;
    if (starts(l, "close") || starts(l, "exit") || starts(l, "quit")) return UG_CLOSE;
    if (starts(l, "undo")) return UG_UNDO;
    if (starts(l, "redo")) return UG_REDO;
    if (starts(l, "select all")) return UG_SELECT;
    if (starts(l, "find") || starts(l, "search")) return UG_SEARCH;
    if (starts(l, "print")) return UG_PRINT;
    if (starts(l, "zoom in")) return UG_ZOOM_IN;
    if (starts(l, "zoom out")) return UG_ZOOM_OUT;
    if (starts(l, "help")) return UG_HELP;
    if (has(l, "terminal")) return UG_TERMINAL;
    if (starts(l, "play") || starts(l, "run")) return UG_PLAY;
    if (starts(l, "download")) return UG_DOWNLOAD;
    if (starts(l, "sort")) return UG_SORT;
    if (starts(l, "view")) return UG_VIEW;
    if (starts(l, "rotate")) return UG_ROTATE;
    if (starts(l, "send") || starts(l, "share")) return UG_SHARE;
    return UG_NONE;
}

/* ---------- Acrylic ---------- */
gfx_surface *ug_acrylic(const gfx_surface *src, int x, int y, int w, int h, uint32_t tint, int tint_pct)
{
    enum { B = 12 };
    int bw, bh, bx, by, xx, yy, tr = (int)GFX_R(tint), tg = (int)GFX_G(tint), tb = (int)GFX_B(tint);
    uint32_t *avg;
    gfx_surface *o;
    if (!src || w <= 0 || h <= 0) return NULL;
    bw = w / B + 2; bh = h / B + 2;
    avg = (uint32_t *)calloc((size_t)bw * (size_t)bh, sizeof(uint32_t));
    o = gfx_surface_new(w, h);
    if (!avg || !o) { free(avg); if (o) gfx_surface_free(o); return NULL; }
    for (by = 0; by < bh; by++)                      /* খোপের গড় (২ খোপ চওড়া জায়গা = বেশি ঝাপসা) */
        for (bx = 0; bx < bw; bx++) {
            unsigned long r = 0, g = 0, b = 0, n = 0;
            int x0 = x + bx * B - B, y0 = y + by * B - B;
            for (yy = y0; yy < y0 + 2 * B; yy += 3)
                for (xx = x0; xx < x0 + 2 * B; xx += 3) {
                    uint32_t c;
                    if (xx < 0 || yy < 0 || xx >= src->w || yy >= src->h) continue;
                    c = src->px[(size_t)yy * src->stride + xx];
                    r += GFX_R(c); g += GFX_G(c); b += GFX_B(c); n++;
                }
            if (!n) { avg[by * bw + bx] = tint; continue; }
            avg[by * bw + bx] = GFX_RGB(r / n, g / n, b / n);
        }
    for (yy = 0; yy < h; yy++) {                      /* bilinear বড় করা + রঙে মেশানো */
        int fy = (yy + B / 2) % B, cy = (yy + B / 2) / B;
        for (xx = 0; xx < w; xx++) {
            int fx = (xx + B / 2) % B, cx = (xx + B / 2) / B, k, ch[3], tc[3] = { tr, tg, tb };
            uint32_t c00 = avg[cy * bw + cx], c10 = avg[cy * bw + cx + 1];
            uint32_t c01 = avg[(cy + 1) * bw + cx], c11 = avg[(cy + 1) * bw + cx + 1];
            for (k = 0; k < 3; k++) {
                int sh = 16 - 8 * k;
                int a = (int)((c00 >> sh) & 255) * (B - fx) + (int)((c10 >> sh) & 255) * fx;
                int b2 = (int)((c01 >> sh) & 255) * (B - fx) + (int)((c11 >> sh) & 255) * fx;
                int v = (a * (B - fy) + b2 * fy) / (B * B);
                ch[k] = (v * (100 - tint_pct) + tc[k] * tint_pct) / 100;
            }
            o->px[(size_t)yy * o->stride + xx] = GFX_RGB(ch[0], ch[1], ch[2]);
        }
    }
    free(avg);
    return o;
}

/* ---------- Windows 11-ধাঁচের মেনু ---------- */
static int lum(uint32_t c) { return (int)(GFX_R(c) * 30 + GFX_G(c) * 59 + GFX_B(c) * 11) / 100; }

void ug_menu_colors(struct ug_menu_colors *m)
{
    const struct ui_theme *T = ui_theme_get();
    int dark = lum(T->window_bg) < 128;
    m->text = T->text;
    m->dim = T->text_dim;
    if (T->radius == 0) {                            /* Classic: থিমের রং, বাছাই accent-এ */
        m->bg = T->face;
        m->border = T->light;
        m->hover = T->select;
        m->hover_text = GFX_RGB(255, 255, 255);
        m->tint_pct = 86;
    } else if (dark) {                               /* Modern dark */
        m->bg = ug_mix(T->window_bg, GFX_RGB(255, 255, 255), 7);
        m->border = ug_mix(m->bg, GFX_RGB(255, 255, 255), 14);
        m->hover = ug_mix(m->bg, GFX_RGB(255, 255, 255), 10);
        m->hover_text = T->text;
        m->tint_pct = 78;
    } else {                                         /* Modern light */
        m->bg = ug_mix(T->window_bg, GFX_RGB(255, 255, 255), 70);
        m->border = ug_mix(m->bg, GFX_RGB(0, 0, 0), 13);
        m->hover = ug_mix(m->bg, GFX_RGB(0, 0, 0), 6);
        m->hover_text = T->text;
        m->tint_pct = 80;
    }
}

gfx_surface *ug_menu_acrylic(const gfx_surface *src, int x, int y, int w, int h)
{
    struct ug_menu_colors m;
    ug_menu_colors(&m);
    return ug_acrylic(src, x, y, w, h, m.bg, m.tint_pct);
}

void ug_menu_frame(gfx_surface *s, int x, int y, int w, int h, const gfx_surface *acr)
{
    struct ug_menu_colors m;
    const struct ui_theme *T = ui_theme_get();
    int dark = lum(T->window_bg) < 128, r = UG_MENU_R;
    ug_menu_colors(&m);
    ug_shadow(s, x, y + 3, w, h, r, UG_MENU_SHADOW - 2, dark ? 95 : 50);
    if (acr && acr->w == w && acr->h == h) {
        int row, col;
        for (row = 0; row < h; row++) {
            const uint32_t *sp = acr->px + (size_t)row * acr->stride;
            if (row >= r && row < h - r) {           /* মাঝের সারি: সরাসরি কপি */
                gfx_surface line = *acr;
                line.px = (uint32_t *)sp;
                line.h = 1;
                gfx_blit(s, x, y + row, &line, 0, 0, w, 1);
                continue;
            }
            for (col = 0; col < w; col++) {
                float cov = clampf(0.5f - sd_rrect(col + 0.5f, row + 0.5f, 0, 0, (float)w, (float)h, (float)r), 0, 1);
                blend_cov(s, x + col, y + row, sp[col] | 0xFF000000u, cov);
            }
        }
    } else ug_fill_rrect(s, x, y, w, h, r, m.bg);
    ug_stroke_rrect(s, x, y, w, h, r, m.border);
}

void ug_menu_sep(gfx_surface *s, int x, int y, int w)
{
    struct ug_menu_colors m;
    ug_menu_colors(&m);
    gfx_hline(s, x + 6, y + UG_MENU_SEP / 2, w - 12, m.border);
}

int ug_menu_width(const char *label, const char *shortcut, int submenu)
{
    int w = 40 + gfx_text_width(NULL, label ? label : "") + 18;
    if (shortcut) w += gfx_text_width(NULL, shortcut) + 30;
    if (submenu) w += 22;
    return w;
}

void ug_menu_row(gfx_surface *s, int x, int y, int w, const char *label, const char *shortcut,
                 int hover, int disabled, int submenu, int glyph)
{
    struct ug_menu_colors m;
    uint32_t tc, ic;
    int th = gfx_font_height(NULL), ty;
    ug_menu_colors(&m);
    if (hover && !disabled) ug_fill_rrect(s, x, y + 1, w, UG_MENU_ROW - 2, 4, m.hover);
    tc = disabled ? m.dim : hover ? m.hover_text : m.text;
    ic = disabled ? m.dim : hover ? m.hover_text : m.text;
    if (glyph == -2) glyph = ug_glyph_for_label(label);
    if (glyph >= 0) ug_glyph(s, glyph, x + 11, y + (UG_MENU_ROW - 18) / 2, 18, ic);
    if (th <= 0) th = 16;
    ty = y + (UG_MENU_ROW - th) / 2;
    gfx_text(s, NULL, x + 40, ty, label ? label : "", tc);
    if (shortcut)
        gfx_text(s, NULL, x + w - 12 - (submenu ? 22 : 0) - gfx_text_width(NULL, shortcut), ty, shortcut,
                 hover && !disabled ? m.hover_text : m.dim);
    if (submenu) ug_glyph(s, UG_CHEVRON, x + w - 24, y + (UG_MENU_ROW - 14) / 2, 14, ic);
}
