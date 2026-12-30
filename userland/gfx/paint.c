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
 *   Edit colours (RGB/হেক্স) + ১০টা নিজের রং ($HOME/.rozpaint.conf); Paste from file
 *
 * ধাপ ৩৭ভ: Windows 11 Paint-এর মতো নতুন চেহারা আর বাকি সব ফিচার (Copilot বাদে) —
 *   ওপরে File / Edit / View, Save, Share (Export), Undo, Redo; ডানে What's new, Account, Settings।
 *   রিবন: Selection (আয়ত / মুক্ত-হাতে / সব / উল্টো / মোছা / স্বচ্ছ), Image (Crop, Resize,
 *     Rotate, Flip, Remove background, Invert, Canvas size), Tools (পেনসিল, বালতি, লেখা, ইরেজার,
 *     রং-তোলা, ম্যাগনিফায়ার), Brushes (৯ রকম: Brush, Calligraphy ×২, Airbrush, Oil, Crayon,
 *     Marker, Natural pencil, Watercolour), Shapes (২৩টা: Curve, Polygon, তীর ×৪, তারা ×৩,
 *     Callout ×৩, Heart, Lightning … + Outline / Fill), Colours (৩ সারি গোল রং, রং ১/২, রঙের
 *     চাকা = Edit colours HSV), Layers প্যানেল (যোগ, কপি, মোছা, লুকানো, ওপরে/নিচে, Merge down)।
 *   বাঁয়ে খাড়া স্লাইডার: মাপ (১–১০০) আর Opacity (১–১০০%) — টুল ধরে আলাদা মনে রাখা।
 *   আঁকা anti-aliased (মসৃণ); আকার আঁকার পরে হাতল দিয়ে সরানো/মাপ বদল (বাইরে ক্লিক = বসানো)।
 *   লেখা: ফন্ট, মাপ, Bold/Italic/Underline/Strikethrough, পটভূমি, একাধিক লাইন।
 *   কাগজের হাতল টেনে মাপ বদল; রুলার, গ্রিড, স্ট্যাটাস বার, Full screen, Fit to window;
 *   নিচে Zoom স্লাইডার। Export: PNG / JPEG / BMP / PDF, Set as desktop background। সব থিমে
 *   (Classic, Modern, Light) রং থিম থেকে নেওয়া; Settings-এ অ্যাপের থিম আলাদা বাছা যায়।
 *   আগের সব কী, মেনুর কাজ আর ক্লিপবোর্ড আগের মতো। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozglyph.h>
#include <errno.h>
#include <math.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

#define UNDO_MAX  16
#define MAXL      16                      /* ধাপ ৩৭ভ: স্তর (layer) */
#define CMD_H     40                      /* ওপরের সারি (File Edit View ...) */
#define RIB_H     100                     /* রিবন */
#define STAT_H    34                      /* স্ট্যাটাস বার */
#define LAY_W     236                     /* Layers প্যানেল */
#define SLD_W     112                     /* বাঁয়ের দুই স্লাইডারের জায়গা */
#define RUL       20                      /* রুলারের পুরুত্ব */
#define MARGIN_X  16
#define MARGIN_Y  30

/* টুল (৩৭ভ: আকারগুলো T_SHAPE-এর ভেতরে, তুলিগুলো T_BRUSH-এর ভেতরে; আগের সব টুল আছে) */
enum { T_PENCIL, T_FILL, T_TEXT, T_ERASER, T_PICK, T_MAGNIFY, T_BRUSH, T_SELECT, T_SHAPE, T_COUNT };
static const char *const tool_names[T_COUNT] = {
    "Pencil", "Fill", "Text", "Eraser", "Colour picker", "Magnifier (left: zoom in, right: out)",
    "Brush", "Select (drag to move, Ctrl+drag copies)", "Shapes"
};

enum { BR_BRUSH, BR_CALLI1, BR_CALLI2, BR_AIR, BR_OIL, BR_CRAYON, BR_MARKER, BR_NATPENCIL, BR_WATER, BR_COUNT };
static const char *const brush_names[BR_COUNT] = {
    "Brush", "Calligraphy brush", "Calligraphy pen", "Airbrush", "Oil brush", "Crayon", "Marker",
    "Natural pencil", "Watercolour brush"
};

enum { SH_LINE, SH_CURVE, SH_OVAL, SH_RECT, SH_RRECT, SH_POLYGON, SH_TRIANGLE, SH_RTRIANGLE, SH_DIAMOND,
       SH_PENTAGON, SH_HEXAGON, SH_ARROW_R, SH_ARROW_L, SH_ARROW_U, SH_ARROW_D, SH_STAR4, SH_STAR5, SH_STAR6,
       SH_CALL_RECT, SH_CALL_OVAL, SH_CALL_CLOUD, SH_HEART, SH_LIGHTNING, SH_COUNT };
static const char *const shape_names[SH_COUNT] = {
    "Line", "Curve", "Oval", "Rectangle", "Rounded rectangle", "Polygon", "Triangle", "Right triangle",
    "Diamond", "Pentagon", "Hexagon", "Right arrow", "Left arrow", "Up arrow", "Down arrow",
    "4-point star", "5-point star", "6-point star", "Rounded rectangular callout", "Oval callout",
    "Cloud callout", "Heart", "Lightning"
};

/* প্রথম ৯টা আগের প্যালেটের মতো (1-9 কী) — আগের ২০টা রং এখনো কী দিয়ে পাওয়া যায় */
static const uint32_t palette[20] = {
    GFX_RGB(0, 0, 0), GFX_RGB(255, 255, 255), GFX_RGB(220, 40, 40), GFX_RGB(250, 150, 30),
    GFX_RGB(250, 220, 40), GFX_RGB(40, 180, 70), GFX_RGB(40, 120, 230), GFX_RGB(140, 70, 200),
    GFX_RGB(120, 80, 40), GFX_RGB(128, 128, 128),
    GFX_RGB(64, 64, 64), GFX_RGB(192, 192, 192), GFX_RGB(255, 150, 160), GFX_RGB(255, 200, 140),
    GFX_RGB(255, 245, 160), GFX_RGB(170, 230, 120), GFX_RGB(130, 210, 240), GFX_RGB(110, 110, 220),
    GFX_RGB(200, 150, 220), GFX_RGB(0, 90, 70)
};
/* ৩৭ভ: রিবনে দেখানো রং — Windows 11 Paint-এর দুই সারির মতো */
static const uint32_t ribbon_pal[20] = {
    GFX_RGB(0, 0, 0), GFX_RGB(127, 127, 127), GFX_RGB(136, 0, 21), GFX_RGB(237, 28, 36), GFX_RGB(255, 127, 39),
    GFX_RGB(255, 242, 0), GFX_RGB(34, 177, 76), GFX_RGB(0, 162, 232), GFX_RGB(63, 72, 204), GFX_RGB(163, 73, 164),
    GFX_RGB(255, 255, 255), GFX_RGB(195, 195, 195), GFX_RGB(185, 122, 87), GFX_RGB(255, 174, 201), GFX_RGB(255, 201, 14),
    GFX_RGB(239, 228, 176), GFX_RGB(181, 230, 29), GFX_RGB(153, 217, 234), GFX_RGB(112, 146, 190), GFX_RGB(200, 191, 231)
};
static const int text_sizes[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 32, 36, 48, 60, 72, 96 };
#define NTEXTSZ ((int)(sizeof(text_sizes) / sizeof(text_sizes[0])))

/* ---------- স্তর (layer) আর ছবি ---------- */
typedef struct { gfx_surface *img; int visible; char name[24]; gfx_surface *thumb; int thumb_ok; } Layer;
static Layer L[MAXL];
static int nl = 1, cur;                   /* কয়টা স্তর, কোনটায় আঁকা হচ্ছে (০ = Background, সবার নিচে) */
#define canvas (L[cur].img)               /* আগের কোডের "canvas" = এখনকার স্তর */
#define DW (L[0].img->w)                  /* ছবির মাপ (সব স্তর সমান) */
#define DH (L[0].img->h)
static gfx_surface *comp;                 /* সব দেখা স্তর মিশিয়ে (পর্দা, রং-তোলা, সংরক্ষণ) */
static int comp_full = 1, cdx0, cdy0, cdx1, cdy1;   /* কোন অংশ আবার মেশাতে হবে */

static uint32_t color = GFX_RGB(0, 0, 0), color2 = GFX_RGB(255, 255, 255);
static int tool = T_BRUSH, prev_tool = T_BRUSH, brush_type = BR_BRUSH, shape_type = SH_RECT;
static int tsize[T_COUNT] = { 1, 1, 24, 11, 1, 1, 5, 1, 3 };          /* টুল ধরে মাপ */
static int topa[T_COUNT] = { 100, 100, 100, 100, 100, 100, 100, 100, 100 };   /* টুল ধরে Opacity % */
#define brush (tsize[tool == T_TEXT || tool == T_PICK || tool == T_FILL || tool == T_MAGNIFY || tool == T_SELECT ? T_BRUSH : tool])
static int shape_outline = 1, shape_fillmode;      /* fill: 0 নেই, 1 = রং ২, 2 = রং ১ (আগের "ভরাট") */
static int text_size = 24, text_bold, text_italic, text_under, text_strike, text_bg, text_font;
static char status[200] = "left: colour 1   right: colour 2   Ctrl+Z undo";
static char path[512];                           /* main: ~/drawing.png */
static int named;                         /* ধাপ ১৪খ: নাম বাছাই হয়েছে (বা কমান্ডে দেওয়া) */
static int dirty;                         /* ধাপ ১৯ঘ: সংরক্ষণ না করা বদল */
static int scroll_x, scroll_y;
static gfx_ttf *font;                     /* লেখার টুলের ফন্ট (বাছাই করা) */
static gfx_font *UF;                      /* রিবন/মেনুর লেখা */
static int active_col = 1;                /* ৩৭ভ: প্যালেটে বাঁ-ক্লিক কোন রঙে যায় (১ বা ২) */

/* ২৮ঙ */
static ui_ctx *UI;
static int zoom = 100, show_grid;                  /* % */
static int sel_on, sel_float, sel_x, sel_y, sel_w, sel_h, sel_transparent;
static gfx_surface *sel_img;                       /* ভাসমান বাছাই (সরানো/পেস্ট করা); alpha 0 = বাছাইয়ের বাইরে */
static uint8_t *sel_mask;                          /* ৩৭ভ: মুক্ত-হাতে / উল্টো বাছাই (NULL = পুরো আয়ত) */
static int sel_free;                               /* ৩৭ভ: Selection: 0 আয়ত, 1 মুক্ত-হাতে */
static uint32_t custom[10];                        /* Edit colours-এর নিজের রং */
static int ncustom;
static int show_rulers, show_status = 1, show_layers, ribbon_min, theme_pref;   /* ৩৭ভ */
static char recent[5][300];
static int nrecent;
static const struct ui_theme *sys_theme;           /* rozOS-এর নিজের থিম (Settings: System) */

/* লেখা টুল: কোথায়, কী লেখা হচ্ছে */
static int text_on, text_x, text_y;
static char text_buf[1024];

/* ---------- রঙের হিসাব ---------- */
static uint32_t mix(uint32_t a, uint32_t b, int t)      /* t ০..২৫৬ (b-এর ভাগ) */
{
    uint32_t r = (((a >> 16) & 255) * (256 - t) + ((b >> 16) & 255) * t) >> 8;
    uint32_t g = (((a >> 8) & 255) * (256 - t) + ((b >> 8) & 255) * t) >> 8;
    uint32_t bl = ((a & 255) * (256 - t) + (b & 255) * t) >> 8;
    return 0xFF000000u | r << 16 | g << 8 | bl;
}
static int lum(uint32_t c) { return (int)((((c >> 16) & 255) * 30 + ((c >> 8) & 255) * 59 + (c & 255) * 11) / 100); }

/* dst-এর ওপরে col, ঢাকনা a (০..২৫৫); dst-এর নিজের alpha ধরে (straight alpha) */
static uint32_t over(uint32_t d, uint32_t c, int a)
{
    int da = (int)(d >> 24), oa;
    if (a <= 0) return d;
    if (a >= 255 || da == 0) return (c & 0xFFFFFFu) | ((uint32_t)(a >= 255 ? 255 : a) << 24);
    if (da == 255) return mix(d, c | 0xFF000000u, a + (a >> 7));
    oa = a + da * (255 - a) / 255;
    {
        int r = (int)(((c >> 16) & 255) * a + ((d >> 16) & 255) * da * (255 - a) / 255) / (oa ? oa : 1);
        int g = (int)(((c >> 8) & 255) * a + ((d >> 8) & 255) * da * (255 - a) / 255) / (oa ? oa : 1);
        int b = (int)((c & 255) * a + (d & 255) * da * (255 - a) / 255) / (oa ? oa : 1);
        return (uint32_t)oa << 24 | (uint32_t)(r > 255 ? 255 : r) << 16 | (uint32_t)(g > 255 ? 255 : g) << 8 | (uint32_t)(b > 255 ? 255 : b);
    }
}

/* ---------- surface সাহায্য ---------- */

static gfx_surface *copy_surface(const gfx_surface *src)
{
    gfx_surface *d = gfx_surface_new(src->w, src->h);
    if (d) memcpy(d->px, src->px, (size_t)src->stride * (size_t)src->h * 4);
    return d;
}

static void opaque_surface(gfx_surface *s)          /* ৩৭ভ: Background স্তর সবসময় অস্বচ্ছ (সাদার ওপরে) */
{
    int x, y;
    for (y = 0; y < s->h; y++) {
        uint32_t *r = s->px + (size_t)y * s->stride;
        for (x = 0; x < s->w; x++) if ((r[x] >> 24) != 255) r[x] = over(GFX_WHITE, r[x] | 0xFF000000u, (int)(r[x] >> 24));
    }
}

static void comp_mark(int x, int y, int w, int h)  /* এই অংশ আবার মেশাতে হবে */
{
    if (w <= 0 || h <= 0) return;
    if (cdx1 <= cdx0 || cdy1 <= cdy0) { cdx0 = x; cdy0 = y; cdx1 = x + w; cdy1 = y + h; return; }
    if (x < cdx0) cdx0 = x;
    if (y < cdy0) cdy0 = y;
    if (x + w > cdx1) cdx1 = x + w;
    if (y + h > cdy1) cdy1 = y + h;
}
static void comp_all(void) { comp_full = 1; }


/* স্তরগুলো মেশানো (দরকারি অংশ) */
static void compose(void)
{
    int x, y, i, x0, y0, x1, y1;
    if (!comp || comp->w != DW || comp->h != DH) {
        gfx_surface_free(comp);
        comp = gfx_surface_new(DW, DH);
        comp_full = 1;
        if (!comp) return;
    }
    if (comp_full) { x0 = 0; y0 = 0; x1 = DW; y1 = DH; }
    else { x0 = cdx0; y0 = cdy0; x1 = cdx1; y1 = cdy1; }
    comp_full = 0;
    cdx0 = cdy0 = cdx1 = cdy1 = 0;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > DW) x1 = DW;
    if (y1 > DH) y1 = DH;
    if (x1 <= x0 || y1 <= y0) return;
    L[cur].thumb_ok = 0;
    for (y = y0; y < y1; y++) {
        uint32_t *o = comp->px + (size_t)y * comp->stride;
        for (x = x0; x < x1; x++) {
            uint32_t p;
            if (L[0].visible) p = L[0].img->px[(size_t)y * L[0].img->stride + x] | 0xFF000000u;
            else p = ((x >> 3) + (y >> 3)) & 1 ? GFX_RGB(204, 204, 204) : GFX_WHITE;   /* লুকানো Background = দাবার ছক */
            for (i = 1; i < nl; i++) {
                uint32_t q;
                if (!L[i].visible) continue;
                q = L[i].img->px[(size_t)y * L[i].img->stride + x];
                if (q >> 24) p = over(p, q, (int)(q >> 24));
            }
            o[x] = p;
        }
    }
}

/* ছবি সংরক্ষণের জন্য সব দেখা স্তর এক করে (লুকানো Background = সাদা) */
static gfx_surface *flatten(void)
{
    gfx_surface *f = gfx_surface_new(DW, DH);
    int x, y, i;
    if (!f) return NULL;
    for (y = 0; y < DH; y++)
        for (x = 0; x < DW; x++) {
            uint32_t p = L[0].visible ? L[0].img->px[(size_t)y * L[0].img->stride + x] | 0xFF000000u : GFX_WHITE;
            for (i = 1; i < nl; i++) {
                uint32_t q;
                if (!L[i].visible) continue;
                q = L[i].img->px[(size_t)y * L[i].img->stride + x];
                if (q >> 24) p = over(p, q, (int)(q >> 24));
            }
            f->px[(size_t)y * f->stride + x] = p | 0xFF000000u;
        }
    return f;
}

/* ---------- Undo: একটা স্তরের ছবি, বা (মাপ/স্তর বদলালে) পুরো দলিল ---------- */
typedef struct { int n, cur; gfx_surface *img[MAXL]; int vis[MAXL]; char name[MAXL][24]; } DocSnap;
typedef struct { int layer; gfx_surface *img; DocSnap *doc; } UndoRec;
static UndoRec undo_st[UNDO_MAX], redo_st[UNDO_MAX];
static int undo_n, redo_n;

static void rec_free(UndoRec *r)
{
    int i;
    if (r->img) gfx_surface_free(r->img);
    if (r->doc) { for (i = 0; i < r->doc->n; i++) gfx_surface_free(r->doc->img[i]); free(r->doc); }
    r->img = NULL;
    r->doc = NULL;
}

static void free_stack(UndoRec *st, int *n)
{
    while (*n > 0) rec_free(&st[--*n]);
}

static DocSnap *doc_snap(void)
{
    DocSnap *d = (DocSnap *)calloc(1, sizeof(DocSnap));
    int i;
    if (!d) return NULL;
    d->n = nl;
    d->cur = cur;
    for (i = 0; i < nl; i++) {
        d->img[i] = copy_surface(L[i].img);
        if (!d->img[i]) { while (--i >= 0) gfx_surface_free(d->img[i]); free(d); return NULL; }
        d->vis[i] = L[i].visible;
        memcpy(d->name[i], L[i].name, sizeof(d->name[i]));
    }
    return d;
}

/* দলিল d-তে ফেরা (d-এর ছবিগুলোর মালিকানা নেয়; d মুক্ত) */
static void doc_restore(DocSnap *d)
{
    int i;
    for (i = 0; i < nl; i++) { gfx_surface_free(L[i].img); gfx_surface_free(L[i].thumb); L[i].thumb = NULL; L[i].img = NULL; }
    nl = d->n;
    cur = d->cur < nl ? d->cur : nl - 1;
    for (i = 0; i < nl; i++) {
        L[i].img = d->img[i];
        L[i].visible = d->vis[i];
        memcpy(L[i].name, d->name[i], sizeof(L[i].name));
        L[i].thumb_ok = 0;
    }
    free(d);
    comp_all();
}

static void push_rec(UndoRec r)
{
    if (undo_n == UNDO_MAX) {
        rec_free(&undo_st[0]);
        memmove(undo_st, undo_st + 1, sizeof(undo_st[0]) * (UNDO_MAX - 1));
        undo_n--;
    }
    undo_st[undo_n++] = r;
    free_stack(redo_st, &redo_n);
    dirty = 1;
}

/* বদলানোর ঠিক আগে ডাকো (এখনকার স্তর) */
static void push_undo(void)
{
    UndoRec r;
    memset(&r, 0, sizeof r);
    r.layer = cur;
    r.img = copy_surface(canvas);
    if (!r.img) return;
    push_rec(r);
}

/* ৩৭ভ: ছবির মাপ বা স্তরের সংখ্যা/ক্রম বদলানোর আগে */
static void push_undo_doc(void)
{
    UndoRec r;
    memset(&r, 0, sizeof r);
    r.doc = doc_snap();
    if (!r.doc) return;
    push_rec(r);
}

static void undo_redo(int redo)
{
    UndoRec *from = redo ? redo_st : undo_st, *to = redo ? undo_st : redo_st, r, back;
    int *nf = redo ? &redo_n : &undo_n, *nt = redo ? &undo_n : &redo_n;
    if (!*nf) { snprintf(status, sizeof(status), redo ? "nothing to redo" : "nothing to undo"); return; }
    r = from[--*nf];
    memset(&back, 0, sizeof back);
    if (r.doc) {
        back.doc = doc_snap();
        doc_restore(r.doc);
    } else {
        if (r.layer >= nl) { rec_free(&r); return; }
        back.layer = r.layer;
        back.img = L[r.layer].img;
        L[r.layer].img = r.img;
        L[r.layer].thumb_ok = 0;
        comp_all();
    }
    if (*nt == UNDO_MAX) { rec_free(&to[0]); memmove(to, to + 1, sizeof(to[0]) * (UNDO_MAX - 1)); (*nt)--; }
    if (back.img || back.doc) to[(*nt)++] = back;
    dirty = 1;
    if (redo) snprintf(status, sizeof(status), "redo");
    else snprintf(status, sizeof(status), "undo (%d more)", undo_n);
}
static void undo(void) { undo_redo(0); }
static void redo(void) { undo_redo(1); }

/* ধাপ ৩১গ: 1 = মাপ ইউজার ঠিক করেছে (Canvas size, Crop, Resize, খোলা ছবি) — তখন উইন্ডো বড় হলে
 * কাগজ নিজে থেকে বড় হবে না (আগে ধূসর জায়গায় ক্লিকের পরে পুরো জায়গা আবার সাদা কাগজ হয়ে যেত) */
static int canvas_fixed;

/* ৩৭ভ: সব স্তরের মাপ বদল — f(স্তর, পুরোনো ছবি) নতুন ছবি দেয় (NULL = ব্যর্থ, কিছু বদলায় না) */
static int doc_replace_each(gfx_surface *(*f)(int li, const gfx_surface *old, void *arg), void *arg)
{
    gfx_surface *n[MAXL];
    int i;
    for (i = 0; i < nl; i++) {
        n[i] = f(i, L[i].img, arg);
        if (!n[i]) { while (--i >= 0) gfx_surface_free(n[i]); return -1; }
    }
    for (i = 0; i < nl; i++) { gfx_surface_free(L[i].img); L[i].img = n[i]; L[i].thumb_ok = 0; }
    canvas_fixed = 1;
    scroll_x = scroll_y = 0;
    comp_all();
    return 0;
}

/* আগের replace_canvas: এক স্তরের দলিলে (নতুন ছবি / খোলা ছবি) */
static void replace_canvas(gfx_surface *n)
{
    int i;
    for (i = 1; i < nl; i++) { gfx_surface_free(L[i].img); gfx_surface_free(L[i].thumb); L[i].img = NULL; L[i].thumb = NULL; }
    gfx_surface_free(L[0].img);
    L[0].img = n;
    nl = 1;
    cur = 0;
    L[0].visible = 1;
    L[0].thumb_ok = 0;
    snprintf(L[0].name, sizeof(L[0].name), "Background");
    canvas_fixed = 1;
    scroll_x = scroll_y = 0;
    comp_all();
}

/* ======================= ৩৭ভ: আঁকার মাস্ক (মসৃণ তুলি, Opacity, স্তর) =======================
 * টানা শুরুর আগের স্তর (base = undo-র ছবি) অপরিবর্তিত থাকে; তুলি শুধু মাস্কে (০..২৫৫ ঢাকনা) আঁকে, তারপর
 * বদলানো অংশটুকু: স্তর = base-এর ওপরে রং × মাস্ক × Opacity। তাই একই টানে দুবার গেলেও Marker/Opacity
 * গাঢ় হয় না (Windows-এর মতো), আর আকারের প্রিভিউ/হাতলে টানা base থেকে আবার আঁকা যায়। */
static uint8_t *mk, *mk2;                 /* রেখার মাস্ক, ভরাটের মাস্ক (আকার) */
static int mk_w, mk_h;
static int bx0, by0, bx1, by1;            /* এই টানে মাস্কের ছোঁয়া অংশ */
static int qx0, qy0, qx1, qy1;            /* শেষ flush-এর পরে ছোঁয়া অংশ (শুধু এটুকু আবার হিসাব) */
static gfx_surface *base;                 /* টানার আগের স্তর (undo-র রেকর্ড; মালিক নয়) */
static uint32_t paint_col, fill_col;      /* এই টানের রং */
static int paint_opa = 255, erase_mode;   /* erase_mode: ইরেজার */

static int mask_begin(void)
{
    size_t n = (size_t)DW * (size_t)DH;
    if (!mk || mk_w != DW || mk_h != DH) {
        free(mk); free(mk2);
        mk = (uint8_t *)malloc(n);
        mk2 = (uint8_t *)malloc(n);
        mk_w = DW;
        mk_h = DH;
        if (!mk || !mk2) { free(mk); free(mk2); mk = mk2 = NULL; return -1; }
    }
    memset(mk, 0, n);
    memset(mk2, 0, n);
    bx0 = by0 = qx0 = qy0 = 1 << 30;
    bx1 = by1 = qx1 = qy1 = -1;
    return 0;
}

static void bb_add(int x0, int y0, int x1, int y1)          /* ছোঁয়া অংশ বড় করা (অন্তর্ভুক্ত) */
{
    if (x0 < bx0) bx0 = x0;
    if (y0 < by0) by0 = y0;
    if (x1 > bx1) bx1 = x1;
    if (y1 > by1) by1 = y1;
    if (x0 < qx0) qx0 = x0;
    if (y0 < qy0) qy0 = y0;
    if (x1 > qx1) qx1 = x1;
    if (y1 > qy1) qy1 = y1;
}

static void mk_max(uint8_t *m, int x, int y, int v)
{
    uint8_t *p;
    if ((unsigned)x >= (unsigned)mk_w || (unsigned)y >= (unsigned)mk_h || v <= 0) return;
    p = m + (size_t)y * mk_w + x;
    if (v > 255) v = 255;
    if (v > *p) *p = (uint8_t)v;
}
static void mk_addv(uint8_t *m, int x, int y, int v)
{
    uint8_t *p;
    int t;
    if ((unsigned)x >= (unsigned)mk_w || (unsigned)y >= (unsigned)mk_h || v <= 0) return;
    p = m + (size_t)y * mk_w + x;
    t = *p + v;
    *p = (uint8_t)(t > 255 ? 255 : t);
}

/* পিক্সেল-স্থির দানা (Crayon, পেনসিল, তেলরং) — ০..২৫৫ */
static int grain(int x, int y)
{
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (int)((h ^ (h >> 16)) & 255);
}

/* মসৃণ ক্যাপসুল (গোল মাথা রেখা), w পিক্সেল চওড়া, cov = সর্বোচ্চ ঢাকনা */
static void mk_capsule(uint8_t *m, float x0, float y0, float x1, float y1, float w, int cov)
{
    float hw = w * 0.5f, dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    int xa = (int)floorf((x0 < x1 ? x0 : x1) - hw - 1), xb = (int)ceilf((x0 > x1 ? x0 : x1) + hw + 1);
    int ya = (int)floorf((y0 < y1 ? y0 : y1) - hw - 1), yb = (int)ceilf((y0 > y1 ? y0 : y1) + hw + 1), x, y;
    if (xa < 0) xa = 0;
    if (ya < 0) ya = 0;
    if (xb >= mk_w) xb = mk_w - 1;
    if (yb >= mk_h) yb = mk_h - 1;
    if (xa > xb || ya > yb) return;
    bb_add(xa, ya, xb, yb);
    for (y = ya; y <= yb; y++)
        for (x = xa; x <= xb; x++) {
            float px = x + 0.5f - x0, py = y + 0.5f - y0, t = len2 > 0 ? (px * dx + py * dy) / len2 : 0, ex, ey, d, c;
            if (t < 0) t = 0;
            if (t > 1) t = 1;
            ex = px - t * dx;
            ey = py - t * dy;
            d = sqrtf(ex * ex + ey * ey);
            c = hw + 0.5f - d;
            if (w < 1.5f) c = 1.0f - d;                     /* সরু রেখা: পিক্সেলের কেন্দ্র থেকে দূরত্ব */
            if (c > 0) mk_max(m, x, y, (int)(cov * (c > 1 ? 1 : c)));
        }
}

/* শক্ত (anti-alias ছাড়া) গোল/বর্গ ছাপ — পেনসিল, ইরেজার */
static void mk_hard(uint8_t *m, int cx, int cy, int size, int square)
{
    int r = size / 2, x, y;
    bb_add(cx - r - 1, cy - r - 1, cx + r + 1, cy + r + 1);
    if (size <= 1) { mk_max(m, cx, cy, 255); return; }
    for (y = -r; y < size - r; y++)
        for (x = -r; x < size - r; x++)
            if (square || (2 * x + 1 - (size & 1 ? 1 : 0)) * (2 * x + 1 - (size & 1 ? 1 : 0)) +
                          (2 * y + 1 - (size & 1 ? 1 : 0)) * (2 * y + 1 - (size & 1 ? 1 : 0)) <= size * size)
                mk_max(m, cx + x, cy + y, 255);
}

/* ঘোরানো চ্যাপ্টা নিব (Calligraphy) — দৈর্ঘ্য len, পুরুত্ব th, কোণ ang রেডিয়ান */
static void mk_nib(uint8_t *m, float cx, float cy, float len, float th, float ang)
{
    float ca = cosf(ang), sa = sinf(ang), hl = len * 0.5f;
    mk_capsule(m, cx - ca * hl, cy - sa * hl, cx + ca * hl, cy + sa * hl, th, 255);
}

/* নরম গোল ছাপ (জলরং, এয়ারব্রাশের ছায়া): মাঝে v, কিনারায় ০ */
static void mk_soft(uint8_t *m, float cx, float cy, float r, int v, int additive)
{
    int xa = (int)floorf(cx - r - 1), xb = (int)ceilf(cx + r + 1), ya = (int)floorf(cy - r - 1), yb = (int)ceilf(cy + r + 1), x, y;
    bb_add(xa, ya, xb, yb);
    for (y = ya; y <= yb; y++)
        for (x = xa; x <= xb; x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = sqrtf(dx * dx + dy * dy) / (r > 0.5f ? r : 0.5f);
            int c;
            if (d >= 1.0f) continue;
            c = (int)(v * (1.0f - d * d));
            if (additive) mk_addv(m, x, y, c);
            else mk_max(m, x, y, c);
        }
}

/* এক টুকরো টান (x0,y0)→(x1,y1), এখনকার টুল/তুলি দিয়ে মাস্কে */
static void stroke_seg(int t, int bt, float x0, float y0, float x1, float y1, int size)
{
    float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy), step, k;
    int n, i;
    if (t == T_PENCIL || t == T_ERASER) {                   /* শক্ত ছাপ, প্রতি পিক্সেলে */
        n = (int)len + 1;
        for (i = 0; i <= n; i++) {
            float f = n ? (float)i / n : 0;
            mk_hard(mk, (int)floorf(x0 + dx * f + 0.5f), (int)floorf(y0 + dy * f + 0.5f), size, t == T_ERASER);
        }
        return;
    }
    switch (bt) {
    case BR_BRUSH:
        mk_capsule(mk, x0 + 0.5f, y0 + 0.5f, x1 + 0.5f, y1 + 0.5f, (float)size, 255);
        break;
    case BR_CALLI1: case BR_CALLI2: {
        float ang = bt == BR_CALLI1 ? -0.785f : 0.785f, th = size > 6 ? size / 5.0f : 1.4f;
        step = 0.7f;
        n = (int)(len / step) + 1;
        for (i = 0; i <= n; i++) {
            k = n ? (float)i / n : 0;
            mk_nib(mk, x0 + dx * k + 0.5f, y0 + dy * k + 0.5f, (float)(size < 2 ? 2 : size), th, ang);
        }
        break;
    }
    case BR_AIR: break;                                      /* আলাদা (চেপে রাখলেও ছিটায়) */
    case BR_OIL: {                                           /* কয়েকটা আঁশ, দানাদার, কিনারা গাঢ় */
        float nx = len > 0 ? -dy / len : 0, ny = len > 0 ? dx / len : 1, hw = size * 0.5f;
        int b, nb = size < 4 ? 2 : size / 2 + 1;
        if (len == 0) { nx = 0; ny = 1; }
        for (b = 0; b < nb; b++) {
            float o = nb > 1 ? -hw + 2 * hw * b / (nb - 1) : 0;
            int cov = 150 + (grain(b * 7, (int)x0 / 9) % 105);
            mk_capsule(mk, x0 + nx * o + 0.5f, y0 + ny * o + 0.5f, x1 + nx * o + 0.5f, y1 + ny * o + 0.5f,
                       (float)(size > 6 ? size / 3 : 2), cov);
        }
        break;
    }
    case BR_CRAYON: {                                        /* দানা: কিছু পিক্সেল ফাঁকা */
        int xa, xb, ya, yb, x, y;
        float hw = size * 0.5f + 0.5f, l2 = len * len;
        xa = (int)floorf((x0 < x1 ? x0 : x1) - hw); xb = (int)ceilf((x0 > x1 ? x0 : x1) + hw);
        ya = (int)floorf((y0 < y1 ? y0 : y1) - hw); yb = (int)ceilf((y0 > y1 ? y0 : y1) + hw);
        bb_add(xa, ya, xb, yb);
        for (y = ya; y <= yb; y++)
            for (x = xa; x <= xb; x++) {
                float px = x - x0, py = y - y0, tt = l2 > 0 ? (px * dx + py * dy) / l2 : 0, ex, ey;
                if (tt < 0) tt = 0;
                if (tt > 1) tt = 1;
                ex = px - tt * dx; ey = py - tt * dy;
                if (ex * ex + ey * ey <= hw * hw && grain(x, y) > 95) mk_max(mk, x, y, 140 + grain(y, x) / 3);
            }
        break;
    }
    case BR_MARKER:                                          /* চ্যাপ্টা, আধা-স্বচ্ছ (ঢাকনা টানে একবারই) */
        step = 0.8f;
        n = (int)(len / step) + 1;
        for (i = 0; i <= n; i++) {
            k = n ? (float)i / n : 0;
            mk_nib(mk, x0 + dx * k + 0.5f, y0 + dy * k + 0.5f, (float)(size < 2 ? 2 : size), (float)(size < 4 ? 2 : size / 2), 1.5708f);
        }
        break;
    case BR_NATPENCIL: {                                     /* সরু, দানাদার গ্রাফাইট */
        int xa, xb, ya, yb, x, y;
        float hw = (size > 2 ? size * 0.5f : 1.0f), l2 = len * len;
        xa = (int)floorf((x0 < x1 ? x0 : x1) - hw - 1); xb = (int)ceilf((x0 > x1 ? x0 : x1) + hw + 1);
        ya = (int)floorf((y0 < y1 ? y0 : y1) - hw - 1); yb = (int)ceilf((y0 > y1 ? y0 : y1) + hw + 1);
        bb_add(xa, ya, xb, yb);
        for (y = ya; y <= yb; y++)
            for (x = xa; x <= xb; x++) {
                float px = x + 0.5f - x0, py = y + 0.5f - y0, tt = l2 > 0 ? (px * dx + py * dy) / l2 : 0, ex, ey, d;
                if (tt < 0) tt = 0;
                if (tt > 1) tt = 1;
                ex = px - tt * dx; ey = py - tt * dy;
                d = sqrtf(ex * ex + ey * ey);
                if (d < hw + 0.5f) mk_max(mk, x, y, (int)((hw + 0.5f - d > 1 ? 1 : hw + 0.5f - d) * (110 + grain(x, y) * 145 / 255)));
            }
        break;
    }
    case BR_WATER:                                           /* নরম, ওপরে ওপরে জমে */
        step = size / 4.0f > 1 ? size / 4.0f : 1;
        n = (int)(len / step);
        for (i = 1; i <= n || (n == 0 && i == 1); i++) {
            k = n ? (float)i / n : 1;
            mk_soft(mk, x0 + dx * k + 0.5f, y0 + dy * k + 0.5f, size * 0.6f + 1, 34, 1);
        }
        break;
    }
}

/* এয়ারব্রাশ: এক ঝাঁক ফোঁটা (চেপে রাখলেও প্রতি ৩০ ms) */
static void airbrush_spray(int cx, int cy, int size)
{
    int r = size * 2 + 4, n = r * r / 6 + 2, j;
    bb_add(cx - r, cy - r, cx + r, cy + r);
    for (j = 0; j < n; j++) {
        int ax = rand() % (2 * r + 1) - r, ay = rand() % (2 * r + 1) - r;
        if (ax * ax + ay * ay <= r * r) mk_max(mk, cx + ax, cy + ay, 255);
    }
}

/* মাস্ক থেকে স্তরে: (x0..x1, y0..y1) অন্তর্ভুক্ত অংশ base থেকে আবার হিসাব */
static void mask_apply(int x0, int y0, int x1, int y1)
{
    int x, y, bg = cur == 0;
    gfx_surface *dst = canvas;
    if (!base || !mk) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= DW) x1 = DW - 1;
    if (y1 >= DH) y1 = DH - 1;
    if (x1 < x0 || y1 < y0) return;
    for (y = y0; y <= y1; y++) {
        const uint32_t *b = base->px + (size_t)y * base->stride;
        uint32_t *o = dst->px + (size_t)y * dst->stride;
        const uint8_t *m = mk + (size_t)y * mk_w, *m2 = mk2 + (size_t)y * mk_w;
        for (x = x0; x <= x1; x++) {
            uint32_t p = b[x];
            int a = m[x] * paint_opa / 255, f = m2[x] * paint_opa / 255;
            if (erase_mode) {
                if (a) {
                    if (bg) p = over(p | 0xFF000000u, fill_col, a);
                    else { int na = (int)(p >> 24) * (255 - a) / 255; p = na ? (p & 0xFFFFFFu) | (uint32_t)na << 24 : 0; }
                }
            } else {
                if (f) p = over(p, fill_col, f);
                if (a) p = over(p, paint_col, a);
            }
            o[x] = bg ? p | 0xFF000000u : p;
        }
    }
    comp_mark(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
    dirty = 1;
}

/* টানা শুরু (undo রাখা, মাস্ক খালি); c = এই টানের রং */
static int stroke_begin(uint32_t c, int opa, int erase, uint32_t fillc)
{
    push_undo();
    if (!undo_n || !undo_st[undo_n - 1].img) return -1;
    base = undo_st[undo_n - 1].img;
    if (mask_begin() < 0) { base = NULL; return -1; }
    paint_col = c;
    fill_col = fillc;
    paint_opa = opa * 255 / 100;
    erase_mode = erase;
    return 0;
}

static void stroke_flush(void)                     /* এই পর্যন্ত মাস্কের বদল স্তরে */
{
    if (qx1 >= qx0 && qy1 >= qy0) mask_apply(qx0, qy0, qx1, qy1);
    qx0 = qy0 = 1 << 30;
    qx1 = qy1 = -1;
}

/* মাস্ক পুরো খালি (আকার আবার আঁকার আগে) — আগের ছোঁয়া অংশ flush-এ base-এ ফেরে */
static void mask_clear(void)
{
    int y;
    if (!mk || bx1 < bx0) return;
    for (y = by0 < 0 ? 0 : by0; y <= by1 && y < mk_h; y++) {
        int xa = bx0 < 0 ? 0 : bx0, xb = bx1 >= mk_w ? mk_w - 1 : bx1;
        if (xb >= xa) { memset(mk + (size_t)y * mk_w + xa, 0, (size_t)(xb - xa + 1)); memset(mk2 + (size_t)y * mk_w + xa, 0, (size_t)(xb - xa + 1)); }
    }
    if (bx0 < qx0) qx0 = bx0;
    if (by0 < qy0) qy0 = by0;
    if (bx1 > qx1) qx1 = bx1;
    if (by1 > qy1) qy1 = by1;
    bx0 = by0 = 1 << 30;
    bx1 = by1 = -1;
}

static void stroke_end(void)
{
    stroke_flush();
    base = NULL;
}

/* ======================= ৩৭ভ: আকার (Shapes) =======================
 * সব আকার বাক্স (l,t)-(r,b)-এর ভেতরে এক বা একাধিক বন্ধ রেখা (contour) — ভরাট মসৃণ (প্রতি পিক্সেলে
 * ৪টা উপ-সারি), রেখা মসৃণ ক্যাপসুলে। Line আর Curve খোলা রেখা। Polygon-এর বিন্দু বাক্সের অনুপাতে রাখা,
 * তাই হাতলে মাপ বদলালে সাথে বদলায়। */
#define SPMAX 400
typedef struct { float x[SPMAX], y[SPMAX]; int start[8], cnt[8], nc, n; } Contours;

static void ct_begin(Contours *c) { c->nc = 0; c->n = 0; }
static void ct_new(Contours *c) { if (c->nc < 8) { c->start[c->nc] = c->n; c->cnt[c->nc] = 0; c->nc++; } }
static void ct_pt(Contours *c, float x, float y)
{
    if (c->n >= SPMAX || !c->nc) return;
    c->x[c->n] = x;
    c->y[c->n] = y;
    c->n++;
    c->cnt[c->nc - 1]++;
}

static float poly_nx[64], poly_ny[64];             /* Polygon: বাক্সের অনুপাতে (০..১) */
static int poly_n;

static void ell_pts(Contours *c, float cx, float cy, float rx, float ry, int n)
{
    int i;
    ct_new(c);
    for (i = 0; i < n; i++) {
        double a = 2 * M_PI * i / n;
        ct_pt(c, cx + rx * (float)cos(a), cy + ry * (float)sin(a));
    }
}

/* t-এর আকারের কনট্যুর (বাক্সে); খোলা রেখা হলে 1 ফেরত */
static int shape_contours(int t, float l, float tp, float r, float b, Contours *c)
{
    float w = r - l, h = b - tp, cx = (l + r) / 2, cy = (tp + b) / 2, rx = w / 2, ry = h / 2;
    int i, k;
    ct_begin(c);
    switch (t) {
    case SH_OVAL: ell_pts(c, cx, cy, rx, ry, 120); break;
    case SH_RECT: ct_new(c); ct_pt(c, l, tp); ct_pt(c, r, tp); ct_pt(c, r, b); ct_pt(c, l, b); break;
    case SH_RRECT: case SH_CALL_RECT: {
        float bb = t == SH_CALL_RECT ? tp + h * 0.72f : b, hh = bb - tp;
        float rr = (w < hh ? w : hh) / 6, ccx[4], ccy[4];
        int q;
        ccx[0] = r - rr; ccy[0] = tp + rr; ccx[1] = r - rr; ccy[1] = bb - rr;
        ccx[2] = l + rr; ccy[2] = bb - rr; ccx[3] = l + rr; ccy[3] = tp + rr;
        ct_new(c);
        for (q = 0; q < 4; q++) {
            for (i = 0; i <= 8; i++) {
                double a = -M_PI / 2 + q * M_PI / 2 + i * (M_PI / 2) / 8;
                ct_pt(c, ccx[q] + rr * (float)cos(a), ccy[q] + rr * (float)sin(a));
            }
            if (q == 1 && t == SH_CALL_RECT) {           /* নিচের ধারে লেজ (ডান থেকে বাঁয়ে যাওয়ার পথে) */
                ct_pt(c, l + w * 0.42f, bb);
                ct_pt(c, l + w * 0.12f, b);
                ct_pt(c, l + w * 0.24f, bb);
            }
        }
        break;
    }
    case SH_TRIANGLE: ct_new(c); ct_pt(c, cx, tp); ct_pt(c, r, b); ct_pt(c, l, b); break;
    case SH_RTRIANGLE: ct_new(c); ct_pt(c, l, tp); ct_pt(c, r, b); ct_pt(c, l, b); break;
    case SH_DIAMOND: ct_new(c); ct_pt(c, cx, tp); ct_pt(c, r, cy); ct_pt(c, cx, b); ct_pt(c, l, cy); break;
    case SH_PENTAGON: case SH_HEXAGON:
        k = t == SH_PENTAGON ? 5 : 6;
        ct_new(c);
        for (i = 0; i < k; i++) {
            double a = (t == SH_HEXAGON ? 0 : -M_PI / 2) + i * 2 * M_PI / k;
            ct_pt(c, cx + rx * (float)cos(a), cy + ry * (float)sin(a));
        }
        break;
    case SH_ARROW_R: case SH_ARROW_L: case SH_ARROW_U: case SH_ARROW_D: {
        static const float ax[7] = { 0, 0.6f, 0.6f, 1, 0.6f, 0.6f, 0 }, ay[7] = { 0.25f, 0.25f, 0, 0.5f, 1, 0.75f, 0.75f };
        ct_new(c);
        for (i = 0; i < 7; i++) {
            float u = ax[i], v = ay[i], px, py;
            if (t == SH_ARROW_R) { px = u; py = v; }
            else if (t == SH_ARROW_L) { px = 1 - u; py = v; }
            else if (t == SH_ARROW_D) { px = v; py = u; }
            else { px = v; py = 1 - u; }
            ct_pt(c, l + w * px, tp + h * py);
        }
        break;
    }
    case SH_STAR4: case SH_STAR5: case SH_STAR6: {
        int pts = t == SH_STAR4 ? 4 : t == SH_STAR5 ? 5 : 6;
        float in = t == SH_STAR4 ? 0.38f : t == SH_STAR5 ? 0.4f : 0.55f;
        ct_new(c);
        for (i = 0; i < 2 * pts; i++) {
            double a = -M_PI / 2 + i * M_PI / pts;
            float kk = i % 2 ? in : 1.0f;
            ct_pt(c, cx + rx * kk * (float)cos(a), cy + ry * kk * (float)sin(a));
        }
        break;
    }
    case SH_CALL_OVAL: {                                     /* উপবৃত্ত + নিচে-বাঁয়ে লেজ, একটাই ধার */
        float ecy = tp + h * 0.38f, ery = h * 0.38f;
        double a1 = 1.95, a2 = 2.35;                         /* রেডিয়ান: লেজের দুই গোড়া */
        ct_new(c);
        for (i = 0; i <= 100; i++) {
            double a = a2 + (2 * M_PI - (a2 - a1)) * i / 100;
            ct_pt(c, cx + rx * (float)cos(a), ecy + ery * (float)sin(a));
        }
        ct_pt(c, l + w * 0.12f, b);
        break;
    }
    case SH_CALL_CLOUD: {                                    /* ঢেউ খেলানো মেঘ + দুটো ছোট বুদবুদ */
        float ecy = tp + h * 0.37f, ery = h * 0.37f;
        ct_new(c);
        for (i = 0; i < 160; i++) {
            double a = 2 * M_PI * i / 160;
            float bump = 1.0f + 0.10f * (float)fabs(sin(a * 5));
            ct_pt(c, cx + rx * 0.92f * bump * (float)cos(a), ecy + ery * 0.9f * bump * (float)sin(a));
        }
        ell_pts(c, l + w * 0.24f, tp + h * 0.82f, w * 0.06f, h * 0.05f, 28);
        ell_pts(c, l + w * 0.13f, tp + h * 0.94f, w * 0.035f, h * 0.03f, 20);
        break;
    }
    case SH_HEART:
        ct_new(c);
        for (i = 0; i < 120; i++) {
            double a = 2 * M_PI * i / 120, sx = 16 * pow(sin(a), 3);
            double sy = 13 * cos(a) - 5 * cos(2 * a) - 2 * cos(3 * a) - cos(4 * a);
            ct_pt(c, cx + (float)(sx / 16.5) * rx, tp + (float)((12.5 - sy) / 30.0) * h);
        }
        break;
    case SH_LIGHTNING: {
        static const float lx[11] = { 0.00f, 0.36f, 0.52f, 0.45f, 0.74f, 0.66f, 1.00f, 0.50f, 0.58f, 0.22f, 0.31f };
        static const float ly[11] = { 0.20f, 0.00f, 0.32f, 0.35f, 0.60f, 0.64f, 1.00f, 0.73f, 0.69f, 0.48f, 0.43f };
        ct_new(c);
        for (i = 0; i < 11; i++) ct_pt(c, l + w * lx[i], tp + h * ly[i]);
        break;
    }
    case SH_POLYGON:
        ct_new(c);
        for (i = 0; i < poly_n; i++) ct_pt(c, l + w * poly_nx[i], tp + h * poly_ny[i]);
        break;
    }
    return 0;
}

/* মসৃণ ভরাট (even-odd, সব কনট্যুর মিলে) */
static void mk_fill_contours(uint8_t *m, const Contours *c, int cov)
{
    float ymin = 1e9f, ymax = -1e9f, xmin = 1e9f, xmax = -1e9f;
    static float acc[8192];
    int i, y, sub;
    if (!c->n) return;
    for (i = 0; i < c->n; i++) {
        if (c->y[i] < ymin) ymin = c->y[i];
        if (c->y[i] > ymax) ymax = c->y[i];
        if (c->x[i] < xmin) xmin = c->x[i];
        if (c->x[i] > xmax) xmax = c->x[i];
    }
    if (ymin < 0) ymin = 0;
    if (ymax > mk_h) ymax = (float)mk_h;
    if (xmin < 0) xmin = 0;
    if (xmax > mk_w) xmax = (float)mk_w;
    if (xmax - xmin > 8000) return;
    bb_add((int)xmin - 1, (int)ymin - 1, (int)xmax + 1, (int)ymax + 1);
    for (y = (int)floorf(ymin); y <= (int)ceilf(ymax) && y < mk_h; y++) {
        int x0 = (int)floorf(xmin), x1 = (int)ceilf(xmax), x;
        if (y < 0) continue;
        for (x = x0; x <= x1 && x - x0 < 8192; x++) acc[x - x0] = 0;
        for (sub = 0; sub < 4; sub++) {
            float fy = (float)y + 0.125f + sub * 0.25f, xs[SPMAX];
            int nx = 0, a, bq, ci;
            for (ci = 0; ci < c->nc; ci++) {
                int s0 = c->start[ci], n = c->cnt[ci];
                for (i = 0; i < n && nx < SPMAX - 1; i++) {
                    int p = s0 + i, q = s0 + (i + 1) % n;
                    float ya = c->y[p], yb = c->y[q];
                    if ((ya <= fy && yb > fy) || (yb <= fy && ya > fy))
                        xs[nx++] = c->x[p] + (fy - ya) * (c->x[q] - c->x[p]) / (yb - ya);
                }
            }
            for (a = 1; a < nx; a++) { float tt = xs[a]; bq = a; while (bq > 0 && xs[bq - 1] > tt) { xs[bq] = xs[bq - 1]; bq--; } xs[bq] = tt; }
            for (a = 0; a + 1 < nx; a += 2) {
                float sa = xs[a], sb = xs[a + 1];
                int px;
                if (sa < x0) sa = (float)x0;
                if (sb > x1 + 1) sb = (float)(x1 + 1);
                for (px = (int)floorf(sa); px < (int)ceilf(sb); px++) {
                    float lo = sa > px ? sa : (float)px, hi = sb < px + 1 ? sb : (float)(px + 1);
                    if (hi > lo && px - x0 >= 0 && px - x0 < 8192) acc[px - x0] += (hi - lo) * 0.25f;
                }
            }
        }
        for (x = x0; x <= x1 && x - x0 < 8192; x++)
            if (acc[x - x0] > 0) mk_max(m, x, y, (int)(acc[x - x0] * cov + 0.5f));
    }
}

static void mk_outline_contours(uint8_t *m, const Contours *c, float w, int closed)
{
    int ci, i;
    for (ci = 0; ci < c->nc; ci++) {
        int s0 = c->start[ci], n = c->cnt[ci];
        for (i = 0; i < (closed ? n : n - 1); i++) {
            int p = s0 + i, q = s0 + (i + 1) % n;
            mk_capsule(m, c->x[p], c->y[p], c->x[q], c->y[q], w, 255);
        }
    }
}

/* ---------- আঁকা আকার (বসানোর আগে হাতল দিয়ে বদলানো যায়) ---------- */
static int shp_on;                        /* 1 = আকার আছে, বসানো হয়নি */
static int shp_type, shp_swap;            /* swap: ডান বোতামে আঁকা (রং ১ আর ২ উল্টো) */
static float shp_x0, shp_y0, shp_x1, shp_y1;      /* বাক্স (Line: দুই মাথা) */
static float crv_x[4], crv_y[4];          /* Curve: মাথা, নিয়ন্ত্রণ ১, নিয়ন্ত্রণ ২, মাথা */
static int crv_stage;                     /* ০ = রেখা টানা, ১/২ = বাঁকানো */
static float pl_x[64], pl_y[64];          /* Polygon আঁকার সময় (ছবির স্থানাঙ্ক) */
static int pl_n, pl_on;

static void shape_render(void)
{
    Contours *c = (Contours *)malloc(sizeof(Contours));
    float l = shp_x0 < shp_x1 ? shp_x0 : shp_x1, r = shp_x0 < shp_x1 ? shp_x1 : shp_x0;
    float t = shp_y0 < shp_y1 ? shp_y0 : shp_y1, b = shp_y0 < shp_y1 ? shp_y1 : shp_y0;
    float lw = (float)tsize[T_SHAPE];
    if (!c) return;
    mask_clear();
    paint_col = shp_swap ? color2 : color;
    fill_col = shape_fillmode == 2 ? paint_col : shp_swap ? color : color2;
    paint_opa = topa[T_SHAPE] * 255 / 100;
    if (shp_type == SH_LINE) {
        ct_begin(c); ct_new(c); ct_pt(c, shp_x0 + 0.5f, shp_y0 + 0.5f); ct_pt(c, shp_x1 + 0.5f, shp_y1 + 0.5f);
        mk_outline_contours(mk, c, lw, 0);
    } else if (shp_type == SH_CURVE) {
        int i;
        ct_begin(c); ct_new(c);
        for (i = 0; i <= 64; i++) {
            float u = i / 64.0f, v = 1 - u;
            ct_pt(c, v * v * v * crv_x[0] + 3 * v * v * u * crv_x[1] + 3 * v * u * u * crv_x[2] + u * u * u * crv_x[3] + 0.5f,
                  v * v * v * crv_y[0] + 3 * v * v * u * crv_y[1] + 3 * v * u * u * crv_y[2] + u * u * u * crv_y[3] + 0.5f);
        }
        mk_outline_contours(mk, c, lw, 0);
    } else {
        shape_contours(shp_type, l + 0.5f, t + 0.5f, r + 0.5f, b + 0.5f, c);
        if (shape_fillmode) mk_fill_contours(mk2, c, 255);
        if (shape_outline || !shape_fillmode) mk_outline_contours(mk, c, lw, 1);
    }
    free(c);
    stroke_flush();
}

/* বসানো: মাস্ক আর base ছেড়ে দেওয়া (স্তরে আগেই আঁকা আছে) */
static void shape_commit(void)
{
    if (!shp_on) return;
    shp_on = 0;
    crv_stage = 0;
    base = NULL;
    snprintf(status, sizeof(status), "%s placed", shape_names[shp_type]);
}

/* Del: এখনো না-বসানো আকার মুছে ফেলা */
static void shape_cancel(void)
{
    if (!shp_on) return;
    mask_clear();
    stroke_flush();
    shp_on = 0;
    crv_stage = 0;
    base = NULL;
}

/* ======================= বালতি, রং-তোলা, লেখা, পটভূমি সরানো ======================= */

/* ৩৭ভ: ভরাট মাস্কে (এক রঙের জোড়া অংশ, স্তরের পিক্সেল দেখে) — তারপর Opacity দিয়ে মেশানো */
static void fill_at(int x, int y, uint32_t c)
{
    int *stk, sp = 0, cap, w = DW, h = DH;
    uint32_t target;
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    if (stroke_begin(c, topa[T_FILL], 0, c) < 0) return;
    target = base->px[(size_t)y * base->stride + x];
    if (cur == 0) target |= 0xFF000000u;
    cap = w * 4 + 64;
    stk = (int *)malloc(sizeof(int) * 2 * (size_t)cap);
    if (!stk) { stroke_end(); return; }
    stk[sp++] = x; stk[sp++] = y;
    while (sp > 0) {
        int yy = stk[--sp], xx = stk[--sp], xl, xr, i, up = 0, dn = 0;
        const uint32_t *row = base->px + (size_t)yy * base->stride;
        uint8_t *mr = mk + (size_t)yy * mk_w;
#define SAMEPX(p) (((cur == 0 ? (p) | 0xFF000000u : (p))) == target)
        if (mr[xx] || !SAMEPX(row[xx])) continue;
        xl = xx; xr = xx;
        while (xl > 0 && !mr[xl - 1] && SAMEPX(row[xl - 1])) xl--;
        while (xr < w - 1 && !mr[xr + 1] && SAMEPX(row[xr + 1])) xr++;
        memset(mr + xl, 255, (size_t)(xr - xl + 1));
        bb_add(xl, yy, xr, yy);
        for (i = xl; i <= xr; i++) {
            if (yy > 0) {
                const uint32_t *ra = base->px + (size_t)(yy - 1) * base->stride;
                int ok = !mk[(size_t)(yy - 1) * mk_w + i] && SAMEPX(ra[i]);
                if (ok && !up && sp + 2 < 2 * cap) { stk[sp++] = i; stk[sp++] = yy - 1; }
                up = ok;
            }
            if (yy < h - 1) {
                const uint32_t *rb = base->px + (size_t)(yy + 1) * base->stride;
                int ok = !mk[(size_t)(yy + 1) * mk_w + i] && SAMEPX(rb[i]);
                if (ok && !dn && sp + 2 < 2 * cap) { stk[sp++] = i; stk[sp++] = yy + 1; }
                dn = ok;
            }
        }
#undef SAMEPX
    }
    free(stk);
    stroke_end();
}

/* যা দেখা যাচ্ছে তার রং (সব স্তর মিলিয়ে) */
static uint32_t pick_at(int x, int y)
{
    compose();
    if (!comp || x < 0 || y < 0 || x >= DW || y >= DH) return color;
    return comp->px[(size_t)y * comp->stride + x] | 0xFF000000u;
}

/* লেখার ফন্টগুলো (/usr/share/fonts-এর .ttf) */
static char font_files[24][96];
static char font_names[24][40];
static int nfonts;

static void fonts_scan(void)
{
    DIR *d = opendir("/usr/share/fonts");
    struct dirent *e;
    nfonts = 0;
    if (d) {
        while ((e = readdir(d)) && nfonts < 24) {
            size_t n = strlen(e->d_name);
            if (n > 4 && !strcasecmp(e->d_name + n - 4, ".ttf")) {
                snprintf(font_files[nfonts], sizeof(font_files[0]), "/usr/share/fonts/%s", e->d_name);
                snprintf(font_names[nfonts], sizeof(font_names[0]), "%.*s", (int)(n - 4 < 39 ? n - 4 : 39), e->d_name);
                nfonts++;
            }
        }
        closedir(d);
    }
    if (!nfonts) { snprintf(font_files[0], sizeof(font_files[0]), "/usr/share/fonts/DejaVuSans.ttf"); snprintf(font_names[0], sizeof(font_names[0]), "DejaVuSans"); nfonts = 1; }
    text_font = 0;
    {
        int i;
        for (i = 0; i < nfonts; i++) if (!strcmp(font_names[i], "DejaVuSans")) text_font = i;
    }
}

static void font_use(int i)
{
    gfx_ttf *f;
    if (i < 0 || i >= nfonts) return;
    f = gfx_ttf_load(font_files[i]);
    if (!f) { snprintf(status, sizeof(status), "cannot load %s", font_files[i]); return; }
    gfx_ttf_free(font);
    font = f;
    text_font = i;
}

/* লেখার মাপ (ছবির পিক্সেলে): চওড়া, উচ্চতা */
static void text_extent(int *w, int *h)
{
    const char *p = text_buf;
    int lines = 1, mw = 0, lh = text_size * 6 / 5;
    char line[1024];
    while (1) {
        const char *e = strchr(p, '\n');
        int n = e ? (int)(e - p) : (int)strlen(p), lw;
        snprintf(line, sizeof line, "%.*s", n, p);
        lw = font ? gfx_ttf_width(font, (float)text_size, line) : (int)strlen(line) * 8;
        lw += text_bold ? text_size / 16 + 1 : 0;
        lw += text_italic ? text_size / 4 : 0;
        if (lw > mw) mw = lw;
        if (!e) break;
        p = e + 1;
        lines++;
    }
    *w = mw + 4;
    *h = lines * lh + 4;
}

/* লেখা s-এ (x,y) থেকে: মাস্ক বানিয়ে (Bold = দুবার, Italic = হেলানো, দাগ) রং মেশানো।
 * to_layer = 1: এখনকার স্তরে (undo সহ), নইলে পর্দায় প্রিভিউ (zoom-এ বড়) */
static gfx_surface *text_mask(float scale, int *mw, int *mh)
{
    int w, h, x, y, lh, ln = 0;
    gfx_surface *t;
    const char *p = text_buf;
    char line[1024];
    float sz = text_size * scale;
    text_extent(&w, &h);
    w = (int)(w * scale) + 4;
    h = (int)(h * scale) + 4;
    if (w < 2) w = 2;
    if (h < 2) h = 2;
    t = gfx_surface_new(w, h);
    if (!t) return NULL;
    gfx_clear(t, GFX_RGB(0, 0, 0));
    lh = (int)(text_size * 6 / 5 * scale);
    while (1) {
        const char *e = strchr(p, '\n');
        int n = e ? (int)(e - p) : (int)strlen(p), ty = 2 + ln * lh, ex;
        snprintf(line, sizeof line, "%.*s", n, p);
        if (font) {
            ex = gfx_ttf_text(t, font, sz, 2, ty, line, GFX_WHITE);
            if (text_bold) gfx_ttf_text(t, font, sz, 2 + (int)(sz / 16 + 1), ty, line, GFX_WHITE);
        } else ex = gfx_text(t, NULL, 2, ty, line, GFX_WHITE);
        if (text_under) gfx_fill_rect(t, 2, ty + (int)(sz * 1.02f), ex - 2, sz > 20 ? (int)(sz / 18) : 1, GFX_WHITE);
        if (text_strike) gfx_fill_rect(t, 2, ty + (int)(sz * 0.55f), ex - 2, sz > 20 ? (int)(sz / 18) : 1, GFX_WHITE);
        if (!e) break;
        p = e + 1;
        ln++;
    }
    if (text_italic) {                                       /* ডানে হেলানো (নিচের সারি কম সরে) */
        for (y = 0; y < h; y++) {
            int sh = (int)((h - y) * 0.2f);
            uint32_t *r = t->px + (size_t)y * t->stride;
            if (!sh) continue;
            for (x = w - 1; x >= 0; x--) r[x] = x - sh >= 0 ? r[x - sh] : GFX_RGB(0, 0, 0);
        }
    }
    *mw = w;
    *mh = h;
    return t;
}

static void commit_text(void)
{
    if (text_on && text_buf[0]) {
        int w, h, x, y;
        gfx_surface *t = text_mask(1.0f, &w, &h);
        if (t && stroke_begin(color, topa[T_TEXT], 0, color2) == 0) {
            if (text_bg) {
                int tw, th;
                text_extent(&tw, &th);
                for (y = 0; y < th; y++) for (x = 0; x < tw; x++) mk_max(mk2, text_x + x, text_y + y, 255);
                bb_add(text_x, text_y, text_x + tw, text_y + th);
            }
            for (y = 0; y < h; y++)
                for (x = 0; x < w; x++) {
                    uint32_t p = t->px[(size_t)y * t->stride + x];
                    int v = (int)((p >> 8) & 255);                  /* সবুজ = ঢাকনা */
                    if (v) mk_max(mk, text_x - 2 + x, text_y - 2 + y, v);
                }
            bb_add(text_x - 2, text_y - 2, text_x - 2 + w, text_y - 2 + h);
            stroke_end();
            snprintf(status, sizeof(status), "text placed (Ctrl+Z takes it back)");
        }
        gfx_surface_free(t);
    }
    text_on = 0;
    text_buf[0] = '\0';
}

/* ৩৭ভ: Remove background — ছবির চার কোণ থেকে মেলানো (কাছাকাছি) রঙের জোড়া অংশ: Background স্তরে রং ২,
 * অন্য স্তরে স্বচ্ছ। সাদামাটা উপায় (AI নয়): এক রঙের পটভূমিতে ভালো কাজ করে। */
static void remove_background(void)
{
    int w = DW, h = DH, k, *q, qn = 0, changed = 0;
    uint8_t *seen;
    gfx_surface *s = canvas;
    static const int cxs[4] = { 0, 1, 0, 1 }, cys[4] = { 0, 0, 1, 1 };
    seen = (uint8_t *)calloc((size_t)w * h, 1);
    q = (int *)malloc(sizeof(int) * (size_t)w * h);
    if (!seen || !q) { free(seen); free(q); return; }
    push_undo();
    for (k = 0; k < 4; k++) {
        int sx = cxs[k] ? w - 1 : 0, sy = cys[k] ? h - 1 : 0;
        uint32_t ref = s->px[(size_t)sy * s->stride + sx];
        if (seen[(size_t)sy * w + sx]) continue;
        qn = 0;
        q[qn++] = sy * w + sx;
        seen[(size_t)sy * w + sx] = 1;
        while (qn > 0) {
            int id = q[--qn], px = id % w, py = id / w, d;
            uint32_t p = s->px[(size_t)py * s->stride + px];
            int dr = (int)((p >> 16) & 255) - (int)((ref >> 16) & 255), dg = (int)((p >> 8) & 255) - (int)((ref >> 8) & 255);
            int db = (int)(p & 255) - (int)(ref & 255);
            int clear = cur && (p >> 24) == 0;               /* স্তরে আগে থেকেই স্বচ্ছ = পটভূমি */
            if (!clear && dr * dr + dg * dg + db * db > 40 * 40) continue;
            s->px[(size_t)py * s->stride + px] = cur == 0 ? color2 | 0xFF000000u : 0;
            changed++;
            for (d = 0; d < 4; d++) {
                int nx = px + (d == 0) - (d == 1), ny = py + (d == 2) - (d == 3);
                if (nx < 0 || ny < 0 || nx >= w || ny >= h || seen[(size_t)ny * w + nx]) continue;
                seen[(size_t)ny * w + nx] = 1;
                q[qn++] = ny * w + nx;
            }
        }
    }
    free(seen);
    free(q);
    comp_all();
    snprintf(status, sizeof(status), changed ? "background removed (%d pixels)%s" : "nothing removed%s", changed,
             cur == 0 ? " - filled with colour 2; on a layer it becomes transparent" : "");
}

static void commit_sel(void);
static void conf_save(void);

static void set_tool(int t)
{
    if (tool != T_TEXT || t != T_TEXT) commit_text();
    if (t != T_SELECT) commit_sel();                    /* ২৮ঙ: অন্য টুলে গেলে বাছাই বসে যায় */
    if (t != T_SHAPE || tool != T_SHAPE) shape_commit();   /* ৩৭ভ */
    pl_on = 0;
    if (t != T_PICK) prev_tool = t;
    tool = t;
    snprintf(status, sizeof(status), "%s", t == T_BRUSH ? brush_names[brush_type] : t == T_SHAPE ? shape_names[shape_type] : tool_names[t]);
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
    /* ৩৭ভ */
    fprintf(f, "rulers=%d\nstatusbar=%d\nlayers=%d\nribbon_min=%d\ntheme=%d\n", show_rulers, show_status, show_layers, ribbon_min, theme_pref);
    for (i = 0; i < nrecent; i++) fprintf(f, "recent=%s\n", recent[i]);
    fclose(f);
}

static void conf_load(void)
{
    char p[300], line[340];
    const char *h = getenv("HOME");
    FILE *f;
    snprintf(p, sizeof(p), "%s/.rozpaint.conf", h && h[0] ? h : "/home");
    f = fopen(p, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *nlc = strpbrk(line, "\r\n");
        if (nlc) *nlc = 0;
        if (!strncmp(line, "grid=", 5)) show_grid = atoi(line + 5) != 0;
        else if (!strncmp(line, "transparent=", 12)) sel_transparent = atoi(line + 12) != 0;
        else if (!strncmp(line, "custom=", 7) && ncustom < 10) custom[ncustom++] = 0xFF000000u | (uint32_t)strtoul(line + 7, NULL, 16);
        else if (!strncmp(line, "rulers=", 7)) show_rulers = atoi(line + 7) != 0;
        else if (!strncmp(line, "statusbar=", 10)) show_status = atoi(line + 10) != 0;
        else if (!strncmp(line, "layers=", 7)) show_layers = atoi(line + 7) != 0;
        else if (!strncmp(line, "ribbon_min=", 11)) ribbon_min = atoi(line + 11) != 0;
        else if (!strncmp(line, "theme=", 6)) theme_pref = atoi(line + 6);
        else if (!strncmp(line, "recent=", 7) && nrecent < 5 && line[7]) snprintf(recent[nrecent++], sizeof(recent[0]), "%s", line + 7);
    }
    fclose(f);
}

static void recent_add(const char *p)
{
    int i, j;
    for (i = 0; i < nrecent; i++) if (!strcmp(recent[i], p)) break;
    if (i == nrecent) { if (nrecent < 5) nrecent++; i = nrecent - 1; }
    for (j = i; j > 0; j--) memcpy(recent[j], recent[j - 1], sizeof(recent[0]));
    snprintf(recent[0], sizeof(recent[0]), "%s", p);
    conf_save();
}

/* src-কে dst-এ (x, y) বসানো; transparent হলে key রঙের পিক্সেল বাদ। ৩৭ভ: src-এর alpha মানা হয় (মুক্ত-হাতে
 * বাছাইয়ের বাইরের অংশ alpha ০); dst Background হলে ফল অস্বচ্ছ */
static void stamp(gfx_surface *dst, const gfx_surface *src, int x, int y, int transparent, uint32_t key)
{
    int i, j, opaque = dst == L[0].img;
    for (j = 0; j < src->h; j++) {
        const uint32_t *sr = src->px + (size_t)j * src->stride;
        uint32_t *dr;
        if (y + j < 0 || y + j >= dst->h) continue;
        dr = dst->px + (size_t)(y + j) * dst->stride;
        for (i = 0; i < src->w; i++) {
            uint32_t p = sr[i];
            int a = (int)(p >> 24);
            if (x + i < 0 || x + i >= dst->w || !a) continue;
            if (transparent && (p & 0xFFFFFF) == (key & 0xFFFFFF)) continue;
            dr[x + i] = a == 255 ? p : over(dr[x + i], p, a);
            if (opaque) dr[x + i] |= 0xFF000000u;
        }
    }
    comp_mark(x, y, src->w, src->h);
}

/* স্তরের অংশ কপি; Background হলে অস্বচ্ছ। mask থাকলে তার বাইরে alpha ০ */
static gfx_surface *copy_region(const gfx_surface *src, int x, int y, int w, int h)
{
    gfx_surface *d = gfx_surface_new(w > 0 ? w : 1, h > 0 ? h : 1);
    int i, j;
    if (!d) return NULL;
    gfx_clear(d, src == L[0].img ? color2 : 0);
    gfx_blit(d, 0, 0, src, x, y, w, h);
    if (src == L[0].img) for (j = 0; j < d->h; j++) for (i = 0; i < d->w; i++) d->px[(size_t)j * d->stride + i] |= 0xFF000000u;
    if (sel_mask)
        for (j = 0; j < d->h; j++)
            for (i = 0; i < d->w; i++)
                if (!sel_mask[(size_t)j * sel_w + i]) d->px[(size_t)j * d->stride + i] = 0;
    return d;
}

/* বাছাইয়ের ভেতরটা মোছা (Background-এ রং ২, স্তরে স্বচ্ছ) */
static void clear_region(int x, int y, int w, int h)
{
    int i, j;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++) {
            if (x + i < 0 || y + j < 0 || x + i >= DW || y + j >= DH) continue;
            if (sel_mask && !sel_mask[(size_t)j * sel_w + i]) continue;
            canvas->px[(size_t)(y + j) * canvas->stride + x + i] = cur == 0 ? color2 | 0xFF000000u : 0;
        }
    comp_mark(x, y, w, h);
}

static void clamp_sel(void)
{
    if (sel_w < 0) { sel_x += sel_w; sel_w = -sel_w; }
    if (sel_h < 0) { sel_y += sel_h; sel_h = -sel_h; }
    if (sel_float) return;                              /* ভাসমান বাছাই বাইরেও যেতে পারে */
    if (sel_mask) return;                               /* ৩৭ভ: মাস্কের মাপ বাক্সের সাথে বাঁধা */
    if (sel_x < 0) { sel_w += sel_x; sel_x = 0; }
    if (sel_y < 0) { sel_h += sel_y; sel_y = 0; }
    if (sel_x + sel_w > DW) sel_w = DW - sel_x;
    if (sel_y + sel_h > DH) sel_h = DH - sel_y;
    if (sel_w < 1 || sel_h < 1) sel_on = 0;
}

static void sel_mask_free(void) { free(sel_mask); sel_mask = NULL; }

/* ভাসমান বাছাই ছবিতে বসিয়ে বাছাই শেষ */
static void commit_sel(void)
{
    if (sel_float && sel_img) { stamp(canvas, sel_img, sel_x, sel_y, sel_transparent, color2); dirty = 1; }
    if (sel_img) gfx_surface_free(sel_img);
    sel_img = NULL;
    sel_float = sel_on = 0;
    sel_mask_free();
}

/* বাছাই তুলে ভাসানো (সরানোর আগে); keep = 1: নিচে যেমন ছিল থাকে (কপি) */
static int lift_sel(int keep)
{
    if (!sel_on) return -1;
    if (sel_float) return 0;
    push_undo();
    sel_img = copy_region(canvas, sel_x, sel_y, sel_w, sel_h);
    if (!sel_img) return -1;
    if (!keep) clear_region(sel_x, sel_y, sel_w, sel_h);
    sel_float = 1;
    sel_mask_free();                                    /* এখন sel_img-এর alpha-ই মাস্ক */
    return 0;
}

/* ৩৭ভ: মুক্ত-হাতে বাছাই — টানা পথের বিন্দু (ছবির স্থানাঙ্ক) থেকে মাস্ক */
static int fr_x[4096], fr_y[4096], fr_n;

static void free_sel_finish(void)
{
    int i, x, y, minx = 1 << 30, miny = 1 << 30, maxx = -1, maxy = -1;
    if (fr_n < 3) { sel_on = 0; return; }
    for (i = 0; i < fr_n; i++) {
        if (fr_x[i] < minx) minx = fr_x[i];
        if (fr_y[i] < miny) miny = fr_y[i];
        if (fr_x[i] > maxx) maxx = fr_x[i];
        if (fr_y[i] > maxy) maxy = fr_y[i];
    }
    if (minx < 0) minx = 0;
    if (miny < 0) miny = 0;
    if (maxx >= DW) maxx = DW - 1;
    if (maxy >= DH) maxy = DH - 1;
    if (maxx < minx || maxy < miny) { sel_on = 0; return; }
    sel_x = minx; sel_y = miny; sel_w = maxx - minx + 1; sel_h = maxy - miny + 1;
    sel_mask_free();
    sel_mask = (uint8_t *)calloc((size_t)sel_w * sel_h, 1);
    if (!sel_mask) { sel_on = 0; return; }
    for (y = 0; y < sel_h; y++) {
        float fy = (float)(sel_y + y) + 0.5f, xs[512];
        int nx = 0, a, bq;
        for (i = 0; i < fr_n && nx < 510; i++) {
            int j = (i + 1) % fr_n;
            float ya = fr_y[i] + 0.5f, yb = fr_y[j] + 0.5f;
            if ((ya <= fy && yb > fy) || (yb <= fy && ya > fy)) xs[nx++] = fr_x[i] + 0.5f + (fy - ya) * (fr_x[j] - fr_x[i]) / (yb - ya);
        }
        for (a = 1; a < nx; a++) { float t = xs[a]; bq = a; while (bq > 0 && xs[bq - 1] > t) { xs[bq] = xs[bq - 1]; bq--; } xs[bq] = t; }
        for (a = 0; a + 1 < nx; a += 2)
            for (x = (int)ceilf(xs[a] - 0.5f) - sel_x; x <= (int)floorf(xs[a + 1] - 0.5f) - sel_x; x++)
                if (x >= 0 && x < sel_w) sel_mask[(size_t)y * sel_w + x] = 1;
    }
    sel_on = 1;
}

/* ৩৭ভ: Invert selection — যা বাছাই নেই সেটাই বাছাই (পুরো ছবির মাপে মাস্ক) */
static void invert_sel(void)
{
    uint8_t *m;
    int x, y, ox, oy, ow, oh;
    if (sel_float) commit_sel();
    m = (uint8_t *)malloc((size_t)DW * DH);
    if (!m) return;
    memset(m, 1, (size_t)DW * DH);
    if (sel_on) {
        ox = sel_x; oy = sel_y; ow = sel_w; oh = sel_h;
        for (y = 0; y < oh; y++)
            for (x = 0; x < ow; x++)
                if (ox + x >= 0 && oy + y >= 0 && ox + x < DW && oy + y < DH && (!sel_mask || sel_mask[(size_t)y * ow + x]))
                    m[(size_t)(oy + y) * DW + ox + x] = 0;
    }
    sel_mask_free();
    sel_mask = m;
    tool = T_SELECT;
    sel_on = 1;
    sel_x = sel_y = 0;
    sel_w = DW;
    sel_h = DH;
    snprintf(status, sizeof(status), "selection inverted");
}

#define CLIP_PATH "/tmp/.rozpaint-clip"
static void clip_put(const gfx_surface *img)
{
    FILE *f = roz_private(CLIP_PATH);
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
    int wh[2], y, x, anyalpha = 0;
    gfx_surface *s = NULL;
    if (!f) return NULL;
    if (fread(m, 1, 4, f) == 4 && !memcmp(m, "RZPC", 4) && fread(wh, sizeof(int), 2, f) == 2 &&
        wh[0] > 0 && wh[1] > 0 && wh[0] <= 8192 && wh[1] <= 8192 && (s = gfx_surface_new(wh[0], wh[1])) != NULL)
        for (y = 0; y < wh[1]; y++)
            if (fread(s->px + (size_t)y * s->stride, 4, (size_t)wh[0], f) != (size_t)wh[0]) { gfx_surface_free(s); s = NULL; break; }
    fclose(f);
    if (s) {                                     /* ৩৭ভ: আগের Paint-এর কপি (alpha সব ০) = অস্বচ্ছ */
        for (y = 0; y < s->h && !anyalpha; y++) for (x = 0; x < s->w; x++) if (s->px[(size_t)y * s->stride + x] >> 24) { anyalpha = 1; break; }
        if (!anyalpha) for (y = 0; y < s->h; y++) for (x = 0; x < s->w; x++) s->px[(size_t)y * s->stride + x] |= 0xFF000000u;
    }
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
        if (sel_float) { gfx_surface_free(sel_img); sel_img = NULL; sel_float = 0; dirty = 1; comp_all(); }
        else { push_undo(); clear_region(sel_x, sel_y, sel_w, sel_h); }
        sel_on = 0;
        sel_mask_free();
    }
    snprintf(status, sizeof(status), cut ? "cut %dx%d" : "copied %dx%d", sel_w, sel_h);
}

static int doc_resize(int nw, int nh, int ox, int oy);

/* ছবি ভাসমান বাছাই হিসেবে বসানো (img-এর মালিকানা নেয়) */
static void paste_img(gfx_surface *img)
{
    commit_sel();
    commit_text();
    shape_commit();
    if (img->w > DW || img->h > DH) {
        if (ui_msgbox("Paint", "The picture you are pasting is bigger than the canvas.\nMake the canvas bigger?",
                      UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) {
            push_undo_doc();
            doc_resize(img->w > DW ? img->w : DW, img->h > DH ? img->h : DH, 0, 0);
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
    if (sel_float) { gfx_surface_free(sel_img); sel_img = NULL; sel_float = 0; comp_all(); }
    else { push_undo(); clear_region(sel_x, sel_y, sel_w, sel_h); }
    sel_on = 0;
    sel_mask_free();
    dirty = 1;
}

static void select_all(void)
{
    commit_sel();
    commit_text();
    shape_commit();
    tool = T_SELECT;
    sel_on = 1;
    sel_x = sel_y = 0;
    sel_w = DW;
    sel_h = DH;
}

/* ৩৭ভ: সব স্তরের মাপ বদল (নতুন জায়গা: Background-এ রং ২, অন্য স্তরে স্বচ্ছ); ox, oy = পুরোনো ছবি কোথায় বসবে */
struct dr_arg { int nw, nh, ox, oy; };
static gfx_surface *dr_one(int li, const gfx_surface *old, void *a)
{
    struct dr_arg *d = (struct dr_arg *)a;
    gfx_surface *n = gfx_surface_new(d->nw, d->nh);
    if (!n) return NULL;
    gfx_clear(n, li == 0 ? color2 | 0xFF000000u : 0);
    gfx_blit(n, d->ox, d->oy, old, 0, 0, -1, -1);
    return n;
}
static int doc_resize(int nw, int nh, int ox, int oy)
{
    struct dr_arg a;
    a.nw = nw; a.nh = nh; a.ox = ox; a.oy = oy;
    if (nw < 1 || nh < 1 || nw > 8192 || nh > 8192) return -1;
    return doc_replace_each(dr_one, &a);
}

static void crop_sel(void)
{
    int x, y, w, h;
    if (!sel_on) { snprintf(status, sizeof(status), "select a part first, then Crop"); return; }
    x = sel_x; y = sel_y; w = sel_w; h = sel_h;
    commit_sel();
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > DW) w = DW - x;
    if (y + h > DH) h = DH - y;
    if (w < 1 || h < 1) return;
    push_undo_doc();
    doc_resize(w, h, -x, -y);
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

static uint32_t lerp_px(uint32_t a, uint32_t b, int t)          /* t 0..256 (৩৭ভ: alpha-ও) */
{
    uint32_t r = (((a >> 16) & 255) * (256 - t) + ((b >> 16) & 255) * t) >> 8;
    uint32_t g = (((a >> 8) & 255) * (256 - t) + ((b >> 8) & 255) * t) >> 8;
    uint32_t bl = ((a & 255) * (256 - t) + (b & 255) * t) >> 8;
    uint32_t al = (((a >> 24) & 255) * (256 - t) + ((b >> 24) & 255) * t) >> 8;
    return al << 24 | r << 16 | g << 8 | bl;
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
                unsigned long r = 0, g = 0, b = 0, al = 0;
                if (sx1 <= sx0) sx1 = sx0 + 1;
                if (sy1 <= sy0) sy1 = sy0 + 1;
                for (j = sy0; j < sy1 && j < s->h; j++)
                    for (i = sx0; i < sx1 && i < s->w; i++) {
                        uint32_t p = s->px[(size_t)j * s->stride + i];
                        r += (p >> 16) & 255; g += (p >> 8) & 255; b += p & 255; al += p >> 24; c++;
                    }
                if (!c) c = 1;
                out = (uint32_t)(al / c) << 24 | (uint32_t)(r / c) << 16 | (uint32_t)(g / c) << 8 | (uint32_t)(b / c);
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

/* ৩৭ভ: পুরো ছবির রূপান্তর সব স্তরে */
struct tf_arg { int kind, a, b; };
static gfx_surface *tf_one(int li, const gfx_surface *old, void *ap)
{
    struct tf_arg *t = (struct tf_arg *)ap;
    gfx_surface *n = NULL;
    switch (t->kind) {
    case 0: n = copy_surface(old); if (n) flip_surface(n, t->a); break;
    case 1: n = rotate_surface(old, t->a); break;
    case 2: n = copy_surface(old); if (n && li == cur) invert_surface(n); break;   /* Invert: শুধু এখনকার স্তর */
    case 3: n = resize_surface(old, t->a, t->b); break;
    case 4: n = skew_surface(old, t->a, t->b, li == 0 ? color2 | 0xFF000000u : 0); break;
    }
    if (n && li == 0) opaque_surface(n);
    return n;
}

/* বাছাই থাকলে বাছাইয়ে (ভাসিয়ে), নইলে পুরো ছবিতে (৩৭ভ: সব স্তরে) */
static void apply_transform(int kind, int a, int b)
{
    gfx_surface *n = NULL, *src;
    commit_text();
    shape_commit();
    if (sel_on) {
        if (lift_sel(0) < 0) return;
        src = sel_img;
        switch (kind) {
        case 0: flip_surface(src, a); break;
        case 1: n = rotate_surface(src, a); break;
        case 2: invert_surface(src); break;
        case 3: n = resize_surface(src, a, b); break;
        case 4: n = skew_surface(src, a, b, 0); break;
        }
        if (n) {
            gfx_surface_free(sel_img);
            sel_img = n;
            sel_w = n->w;
            sel_h = n->h;
        }
    } else {
        struct tf_arg t;
        t.kind = kind; t.a = a; t.b = b;
        push_undo_doc();
        doc_replace_each(tf_one, &t);
    }
    dirty = 1;
    comp_all();
}

/* আগের Image মেনুর কাজ (বাছাই না থাকলে পুরো ছবি) */
static void flip(int horizontal) { apply_transform(0, horizontal, 0); }
static void rotate_right(void) { apply_transform(1, 1, 0); }

/* ---------- Zoom আর দেখা ---------- */
static int view_x, view_y, view_w = 1, view_h = 1;     /* ছবি দেখার জায়গা (পর্দায়) */
static int org_x, org_y;                              /* ছবির (scroll_x, scroll_y) পর্দার কোথায় */
static const int zoom_steps[] = { 13, 25, 33, 50, 67, 75, 100, 125, 150, 200, 300, 400, 500, 600, 700, 800 };
#define NZ ((int)(sizeof(zoom_steps) / sizeof(zoom_steps[0])))

static void set_zoom(int z, int ax, int ay)        /* ax, ay = যে জায়গা স্থির থাকবে (দেখার ভেতরে পিক্সেল) */
{
    int cx, cy;
    if (z < 13) z = 13;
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
    int i;
    if (dir > 0) { for (i = 0; i < NZ; i++) if (zoom_steps[i] > zoom) { set_zoom(zoom_steps[i], ax, ay); return; } }
    else for (i = NZ - 1; i >= 0; i--) if (zoom_steps[i] < zoom) { set_zoom(zoom_steps[i], ax, ay); return; }
}

static void zoom_fit(void)                         /* ৩৭ভ: পুরো ছবি জানালায় */
{
    int zx = (view_w - 2 * MARGIN_X) * 100 / (DW > 0 ? DW : 1), zy = (view_h - 2 * MARGIN_Y) * 100 / (DH > 0 ? DH : 1);
    int z = zx < zy ? zx : zy;
    if (z > 800) z = 800;
    if (z < 13) z = 13;
    zoom = z;
    scroll_x = scroll_y = 0;
    snprintf(status, sizeof(status), "zoom %d%% (fit to window)", zoom);
}

/* ছবির (ছবি-স্থানাঙ্কের) অংশ পর্দায় zoom অনুযায়ী (কাছের পিক্সেল); transparent হলে key রং বাদ;
 * ৩৭ভ: alpha মেশানো (ভাসমান বাছাই স্তর থেকে) */
static void blit_zoomed(gfx_surface *s, int vx, int vy, int vw, int vh, const gfx_surface *src, int ix, int iy,
                        int transparent, uint32_t key)
{
    int sx0 = org_x + (ix - scroll_x) * zoom / 100, sy0 = org_y + (iy - scroll_y) * zoom / 100;
    int dw = src->w * zoom / 100, dh = src->h * zoom / 100, x, y, xa, xb, ya, yb;
    xa = sx0 > vx ? sx0 : vx;
    ya = sy0 > vy ? sy0 : vy;
    xb = sx0 + dw < vx + vw ? sx0 + dw : vx + vw;
    yb = sy0 + dh < vy + vh ? sy0 + dh : vy + vh;
    if (xb > s->w) xb = s->w;
    if (yb > s->h) yb = s->h;
    if (xa < 0) xa = 0;
    if (ya < 0) ya = 0;
    for (y = ya; y < yb; y++) {
        int sy = (y - sy0) * 100 / zoom;
        const uint32_t *sr;
        uint32_t *dr = s->px + (size_t)y * s->stride;
        if (sy >= src->h) sy = src->h - 1;
        sr = src->px + (size_t)sy * src->stride;
        for (x = xa; x < xb; x++) {
            int sx = (x - sx0) * 100 / zoom, a;
            uint32_t p;
            if (sx >= src->w) sx = src->w - 1;
            p = sr[sx];
            a = (int)(p >> 24);
            if (!a) continue;
            if (transparent && (p & 0xFFFFFF) == (key & 0xFFFFFF)) continue;
            dr[x] = a == 255 ? p : over(dr[x], p, a);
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

/* ======================= ৩৭ভ: চেহারা — থিম থেকে রং, মসৃণ আঁকা, আইকন ======================= */
static struct {
    uint32_t bar, rib, work, card, line, text, dim, hover, press, acc, accbg, handle, shadow;
    int dark;
} K;

static void theme_colors(void)
{
    const struct ui_theme *T = ui_theme_get();
    K.dark = lum(T->window_bg) < 128;
    K.text = T->text;
    K.dim = T->text_dim;
    K.acc = T->accent;
    if (K.dark) {
        K.bar = mix(T->menubar, GFX_RGB(0, 0, 0), 20);
        K.rib = mix(T->window_bg, GFX_WHITE, 14);
        K.work = mix(T->window_bg, GFX_RGB(0, 0, 0), 30);
        K.card = mix(T->window_bg, GFX_WHITE, 22);
        K.line = mix(T->window_bg, GFX_WHITE, 46);
        K.hover = mix(K.rib, GFX_WHITE, 26);
        K.press = mix(K.rib, GFX_WHITE, 16);
        K.accbg = mix(K.rib, K.acc, 70);
        K.shadow = 0x40000000u;
    } else {
        K.bar = GFX_RGB(243, 243, 243);
        K.rib = GFX_RGB(249, 249, 249);
        K.work = mix(GFX_RGB(236, 240, 246), K.acc, 8);
        K.card = GFX_RGB(252, 252, 252);
        K.line = GFX_RGB(224, 224, 224);
        K.hover = GFX_RGB(234, 234, 234);
        K.press = GFX_RGB(228, 228, 228);
        K.accbg = mix(GFX_WHITE, K.acc, 34);
        K.shadow = 0x22000000u;
        if (lum(T->window_bg) < 200) {                  /* হালকা কিন্তু অন্য রকম থিম: থিমের মুখ থেকে */
            K.bar = T->menubar; K.rib = T->window_bg; K.card = T->field; K.line = T->line;
        }
    }
    K.handle = K.dark ? GFX_RGB(200, 200, 200) : GFX_RGB(60, 60, 60);
}

static gfx_surface *S;                       /* এখন যেখানে আঁকা হচ্ছে (পর্দা) */

static uint32_t aa_col(uint32_t c, float cov)
{
    unsigned a = (c >> 24) & 255;
    if (!a) a = 255;
    if (cov <= 0.0f) return 0;
    if (cov > 1.0f) cov = 1.0f;
    return (c & 0xFFFFFFu) | ((uint32_t)(a * cov + 0.5f) << 24);
}

static void aa_seg(float x0, float y0, float x1, float y1, float w, uint32_t c)
{
    float minx = (x0 < x1 ? x0 : x1) - w - 1, maxx = (x0 > x1 ? x0 : x1) + w + 1;
    float miny = (y0 < y1 ? y0 : y1) - w - 1, maxy = (y0 > y1 ? y0 : y1) + w + 1;
    float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy, hw = w * 0.5f;
    int x, y;
    for (y = (int)floorf(miny); y <= (int)ceilf(maxy); y++)
        for (x = (int)floorf(minx); x <= (int)ceilf(maxx); x++) {
            float px = x + 0.5f - x0, py = y + 0.5f - y0, t = len2 > 0 ? (px * dx + py * dy) / len2 : 0, ex, ey, d;
            if (t < 0) t = 0;
            if (t > 1) t = 1;
            ex = px - t * dx; ey = py - t * dy;
            d = sqrtf(ex * ex + ey * ey);
            if (d < hw + 0.5f) gfx_blend_pixel(S, x, y, aa_col(c, hw + 0.5f - d));
        }
}

static void aa_ring(float cx, float cy, float r, float w, uint32_t c)
{
    int x, y;
    float hw = w * 0.5f;
    for (y = (int)floorf(cy - r - w - 1); y <= (int)ceilf(cy + r + w + 1); y++)
        for (x = (int)floorf(cx - r - w - 1); x <= (int)ceilf(cx + r + w + 1); x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = fabsf(sqrtf(dx * dx + dy * dy) - r);
            if (d < hw + 0.5f) gfx_blend_pixel(S, x, y, aa_col(c, hw + 0.5f - d));
        }
}

static void aa_disc(float cx, float cy, float r, uint32_t c)
{
    int x, y;
    for (y = (int)floorf(cy - r - 1); y <= (int)ceilf(cy + r + 1); y++)
        for (x = (int)floorf(cx - r - 1); x <= (int)ceilf(cx + r + 1); x++) {
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = sqrtf(dx * dx + dy * dy) - r;
            if (d < 0.5f) gfx_blend_pixel(S, x, y, aa_col(c, 0.5f - d));
        }
}

static void aa_rrect(int x, int y, int w, int h, float r, uint32_t c)
{
    int px, py;
    if (w <= 0 || h <= 0) return;
    if (r < 0.75f) { gfx_fill_rect_alpha(S, x, y, w, h, c); return; }
    if (r * 2 > w) r = w / 2.0f;
    if (r * 2 > h) r = h / 2.0f;
    for (py = 0; py < h; py++)
        for (px = 0; px < w; px++) {
            float qx = fabsf(px + 0.5f - w / 2.0f) - (w / 2.0f - r), qy = fabsf(py + 0.5f - h / 2.0f) - (h / 2.0f - r), d;
            float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
            if (qx < -1 && qy < -1) { gfx_blend_pixel(S, x + px, y + py, c); continue; }
            d = sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0 ? qx : 0) : (qy < 0 ? qy : 0)) - r;
            if (d < 0.5f) gfx_blend_pixel(S, x + px, y + py, aa_col(c, 0.5f - d));
        }
}

/* গোল কোণার ফ্রেম (ভেতর fill, ধার border) */
static void card(int x, int y, int w, int h, float r, uint32_t fill, uint32_t border)
{
    aa_rrect(x, y, w, h, r, border);
    aa_rrect(x + 1, y + 1, w - 2, h - 2, r - 1 > 0 ? r - 1 : 0, fill);
}

static void text_at(int x, int y, const char *t, uint32_t c) { gfx_text(S, UF, x, y, t, c); }
static int text_w(const char *t) { return gfx_text_width(UF, t); }
static int fh(void) { return gfx_font_height(UF); }
static void text_center(int x, int y, int w, const char *t, uint32_t c) { text_at(x + (w - text_w(t)) / 2, y, t, c); }

/* ছোট ⌄ চিহ্ন */
static void chevron(int x, int y, uint32_t c)
{
    aa_seg(x + 0.5f, y + 0.5f, x + 4.0f, y + 4.0f, 1.2f, c);
    aa_seg(x + 4.0f, y + 4.0f, x + 7.5f, y + 0.5f, 1.2f, c);
}

/* ---------- আইকন (২৪ এককের ঘরে; sz পিক্সেল) ---------- */
static int ix, iy;
static float isz;
#define P(v) ((v) * isz / 24.0f)
static void IL(float x0, float y0, float x1, float y1, float w, uint32_t c) { aa_seg(ix + P(x0), iy + P(y0), ix + P(x1), iy + P(y1), w * isz / 24.0f, c); }
static void IC(float cx, float cy, float r, float w, uint32_t c) { aa_ring(ix + P(cx), iy + P(cy), P(r), w * isz / 24.0f, c); }
static void ID(float cx, float cy, float r, uint32_t c) { aa_disc(ix + P(cx), iy + P(cy), P(r), c); }
static void IR(float x, float y, float w, float h, float lw, uint32_t c)
{
    IL(x, y, x + w, y, lw, c); IL(x + w, y, x + w, y + h, lw, c); IL(x + w, y + h, x, y + h, lw, c); IL(x, y + h, x, y, lw, c);
}
static void IDASH(float x, float y, float w, float h, uint32_t c)   /* ড্যাশ দেওয়া আয়ত */
{
    float d;
    for (d = 0; d < w; d += 4) { IL(x + d, y, x + (d + 2 < w ? d + 2 : w), y, 1.4f, c); IL(x + d, y + h, x + (d + 2 < w ? d + 2 : w), y + h, 1.4f, c); }
    for (d = 0; d < h; d += 4) { IL(x, y + d, x, y + (d + 2 < h ? d + 2 : h), 1.4f, c); IL(x + w, y + d, x + w, y + (d + 2 < h ? d + 2 : h), 1.4f, c); }
}

enum { IC_SELRECT, IC_SELFREE, IC_IMAGE, IC_PENCIL, IC_FILL, IC_TEXT, IC_ERASER, IC_PICK, IC_MAGNIFY, IC_BRUSH,
       IC_SHAPES, IC_LAYERS, IC_NEWS, IC_ACCOUNT, IC_SIZE, IC_OPACITY, IC_POINTER, IC_FIT, IC_CANVAS, IC_EYE, IC_EYEOFF,
       IC_PLUS, IC_TOOLS, IC_OUTLINE, IC_FILLSH, IC_CROP, IC_RESIZE, IC_ROTATE, IC_FLIP, IC_REMOVEBG };

static void icon(int id, int x, int y, int sz, uint32_t c)
{
    float w = 1.6f;
    ix = x; iy = y; isz = (float)sz;
    switch (id) {
    case IC_SELRECT: IDASH(3, 5, 18, 14, c); break;
    case IC_SELFREE: {
        float a, px = 0, py = 0;
        int i = 0;
        for (a = 0; a <= 6.3f; a += 0.35f, i++) {
            float rx = 9 + 1.5f * sinf(a * 3), xx = 12 + rx * cosf(a), yy = 12 + 7 * sinf(a);
            if (i && i % 2) IL(px, py, xx, yy, 1.4f, c);
            px = xx; py = yy;
        }
        break;
    }
    case IC_IMAGE:
        IR(3, 5, 16, 13, w, c); IC(8, 9.5f, 1.6f, 1.3f, c);
        IL(4, 17, 9, 12, w, c); IL(9, 12, 12, 15, w, c); IL(12, 15, 15, 11, w, c); IL(15, 11, 18, 14, w, c);
        IL(17, 3, 17, 7, w, c); IL(15, 5, 19, 5, w, c);
        break;
    case IC_PENCIL:
        IL(5, 19, 17, 7, 4.2f, c); IL(5, 19, 17, 7, 1.6f, K.rib);
        IL(17, 7, 19, 5, 4.2f, c); IL(4, 20, 6, 18, 2.5f, c);
        break;
    case IC_FILL:
        IL(11, 4, 19, 12, w, c); IL(19, 12, 12, 19, w, c); IL(12, 19, 4, 11, w, c); IL(4, 11, 11, 4, w, c);
        IL(8, 3, 11, 6, w, c); ID(20, 18, 1.8f, c); IL(20, 14.5f, 20, 17, 1.6f, c);
        break;
    case IC_TEXT:
        IL(6, 19, 12, 4, 2.0f, c); IL(12, 4, 18, 19, 2.0f, c); IL(8.5f, 13.5f, 15.5f, 13.5f, 1.8f, c);
        break;
    case IC_ERASER:
        IL(9, 19, 20, 8, w, c); IL(20, 8, 15, 3, w, c); IL(15, 3, 4, 14, w, c); IL(4, 14, 9, 19, w, c);
        IL(9.5f, 8.5f, 14.5f, 13.5f, w, c); IL(9, 19, 20, 19, w, c);
        break;
    case IC_PICK:
        IL(5, 19, 13, 11, w, c); IL(4, 20, 5.5f, 18.5f, 2.2f, c); IL(11, 9, 15, 13, 2.2f, c);
        ID(17, 7, 3.4f, c); IL(13, 11, 15, 9, 2.4f, c);
        break;
    case IC_MAGNIFY: IC(10, 10, 5.5f, w, c); IL(14, 14, 20, 20, 2.4f, c); break;
    case IC_BRUSH:
        IL(19, 4, 11, 12, 2.2f, c);
        { int k; for (k = 0; k < 3; k++) ID(7.5f - k * 0.8f, 16 + k * 0.8f, 3.2f - k * 0.6f, c); }
        IL(5, 19, 3.5f, 21, 2.2f, c);
        break;
    case IC_SHAPES: IC(9, 9, 5, w, c); IR(10, 10, 10, 10, w, c); break;
    case IC_LAYERS:
        IL(12, 4, 20, 8.5f, w, c); IL(20, 8.5f, 12, 13, w, c); IL(12, 13, 4, 8.5f, w, c); IL(4, 8.5f, 12, 4, w, c);
        IL(4, 12.5f, 12, 17, w, c); IL(12, 17, 20, 12.5f, w, c);
        IL(4, 16.5f, 12, 21, w, c); IL(12, 21, 20, 16.5f, w, c);
        break;
    case IC_NEWS:                                            /* মাইক্রোফোন-চোঙা (What's new) */
        IL(5, 10, 5, 15, w, c); IL(5, 10, 9, 10, w, c); IL(5, 15, 9, 15, w, c);
        IL(9, 10, 18, 5, w, c); IL(9, 15, 18, 20, w, c); IL(18, 5, 18, 20, w, c);
        IL(8, 15, 9.5f, 20, w, c);
        break;
    case IC_ACCOUNT:
        ID(12, 12, 10, K.dark ? mix(K.rib, GFX_WHITE, 40) : GFX_RGB(226, 226, 226));
        IC(12, 9.5f, 3.2f, w, c);
        IL(6.5f, 18, 8.5f, 15, w, c); IL(8.5f, 15, 15.5f, 15, w, c); IL(15.5f, 15, 17.5f, 18, w, c);
        break;
    case IC_SIZE:
        IL(4, 6, 20, 6, 1.0f, c); IL(4, 10, 20, 10, 1.6f, c); IL(4, 14.5f, 20, 14.5f, 2.4f, c); IL(4, 19.5f, 20, 19.5f, 3.2f, c);
        break;
    case IC_OPACITY: {
        int k;
        for (k = 0; k < 10; k++) IL(12 - k * 0.55f, 4 + k * 1.1f, 12 + k * 0.55f, 4 + k * 1.1f, 1.0f, c);
        ID(12, 15.5f, 5.5f, c);
        ID(12, 15.5f, 3.8f, K.card);
        IL(8.5f, 15.5f, 15.5f, 15.5f, 0.1f, c);
        ID(12, 17.5f, 3.8f, c);
        break;
    }
    case IC_POINTER: IL(7, 4, 7, 18, w, c); IL(7, 18, 11, 14, w, c); IL(11, 14, 17, 14, w, c); IL(17, 14, 7, 4, w, c); break;
    case IC_FIT: IR(4, 5, 16, 14, w, c); IL(8, 9, 11, 9, w, c); IL(8, 9, 8, 12, w, c); IL(16, 15, 13, 15, w, c); IL(16, 15, 16, 12, w, c); break;
    case IC_CANVAS: IR(4, 4, 16, 16, w, c); IL(4, 20, 20, 4, 1.0f, c); break;
    case IC_EYE: case IC_EYEOFF:
        IL(3, 12, 8, 7, w, c); IL(8, 7, 16, 7, w, c); IL(16, 7, 21, 12, w, c);
        IL(3, 12, 8, 17, w, c); IL(8, 17, 16, 17, w, c); IL(16, 17, 21, 12, w, c); IC(12, 12, 2.6f, w, c);
        if (id == IC_EYEOFF) IL(4, 20, 20, 4, w, c);
        break;
    case IC_PLUS: IL(12, 5, 12, 19, w, c); IL(5, 12, 19, 12, w, c); break;
    case IC_TOOLS: IL(5, 19, 15, 9, 3.4f, c); IL(5, 19, 15, 9, 1.2f, K.rib); IL(14, 4, 20, 10, w, c); IL(10, 14, 20, 4, w, c); break;
    case IC_OUTLINE: IR(4, 6, 16, 12, 2.4f, c); break;
    case IC_FILLSH: IR(4, 6, 16, 12, 1.4f, c); { int k; for (k = 0; k < 5; k++) IL(6, 8 + k * 2, 18, 8 + k * 2, 1.0f, c); } break;
    case IC_CROP: IL(7, 3, 7, 17, w, c); IL(7, 17, 21, 17, w, c); IL(3, 7, 17, 7, w, c); IL(17, 7, 17, 21, w, c); break;
    case IC_RESIZE: IR(3, 9, 12, 12, w, c); IL(11, 4, 20, 4, w, c); IL(20, 4, 20, 13, w, c); IL(12, 12, 20, 4, w, c); break;
    case IC_ROTATE:
        { float a, px = 0, py = 0; int i = 0;
          for (a = 0.3f; a <= 5.2f; a += 0.25f, i++) { float xx = 12 + 7 * cosf(a), yy = 12 + 7 * sinf(a); if (i) IL(px, py, xx, yy, w, c); px = xx; py = yy; }
          IL(px, py, px + 3, py - 0.5f, w, c); IL(px, py, px + 0.5f, py + 3, w, c); }
        break;
    case IC_FLIP: IL(12, 3, 12, 21, 1.0f, c); IL(10, 6, 4, 18, w, c); IL(4, 18, 10, 18, w, c); IL(10, 18, 10, 6, w, c);
        IL(14, 6, 20, 18, w, c); IL(20, 18, 14, 18, w, c); IL(14, 18, 14, 6, w, c); break;
    case IC_REMOVEBG: IR(4, 4, 16, 16, 1.2f, c); ID(12, 10, 3, c); IL(7, 19, 9, 15, 3, c); IL(9, 15, 15, 15, 3, c); IL(15, 15, 17, 19, 3, c); break;
    }
}

/* আকারের ছোট ছবি (গ্যালারি, রিবন) — আসল আকারের কনট্যুর দিয়ে */
static void shape_icon(int t, int x, int y, int sz, uint32_t c)
{
    Contours *ct = (Contours *)malloc(sizeof(Contours));
    int ci, i;
    float m = sz * 0.12f;
    if (!ct) return;
    if (t == SH_LINE) { aa_seg(x + m, y + sz - m, x + sz - m, y + m, 1.3f, c); free(ct); return; }
    if (t == SH_CURVE) {
        float px = x + m, py = y + sz - m;
        for (i = 1; i <= 20; i++) {
            float u = i / 20.0f, v = 1 - u, xx, yy;
            xx = v * v * v * (x + m) + 3 * v * v * u * (x + sz * 0.3f) + 3 * v * u * u * (x + sz * 0.7f) + u * u * u * (x + sz - m);
            yy = v * v * v * (y + sz - m) + 3 * v * v * u * (y - sz * 0.2f) + 3 * v * u * u * (y + sz * 1.2f) + u * u * u * (y + m);
            aa_seg(px, py, xx, yy, 1.3f, c);
            px = xx; py = yy;
        }
        free(ct);
        return;
    }
    if (t == SH_POLYGON) {
        static const float pxs[6] = { 0.15f, 0.55f, 0.9f, 0.7f, 0.3f, 0.1f }, pys[6] = { 0.3f, 0.1f, 0.35f, 0.9f, 0.8f, 0.55f };
        for (i = 0; i < 6; i++) { int j = (i + 1) % 6; aa_seg(x + pxs[i] * sz, y + pys[i] * sz, x + pxs[j] * sz, y + pys[j] * sz, 1.3f, c); }
        free(ct);
        return;
    }
    shape_contours(t, x + m, y + m, x + sz - m, y + sz - m, ct);
    for (ci = 0; ci < ct->nc; ci++)
        for (i = 0; i < ct->cnt[ci]; i++) {
            int p = ct->start[ci] + i, q = ct->start[ci] + (i + 1) % ct->cnt[ci];
            aa_seg(ct->x[p], ct->y[p], ct->x[q], ct->y[q], 1.3f, c);
        }
    free(ct);
}

/* ---------- ডায়ালগ (মূল ui ধরে ছোট লুপ) ---------- */
static int dlg_first;                     /* ৩৭ভ: প্রথম ফ্রেমে পেছনটা একবার ঝাপসা-গাঢ় */
static void dlg_frame(int x, int y, int w, int h, const char *title)
{
    const struct ui_theme *T = ui_theme_get();
    S = UI->s;
    theme_colors();
    if (dlg_first) { gfx_fill_rect_alpha(S, 0, 0, UI->w, UI->h, 0x50000000u); dlg_first = 0; }
    aa_rrect(x + 2, y + 4, w, h, 9, 0x30000000u);
    card(x, y, w, h, 8, K.dark ? K.card : GFX_WHITE, K.line);
    text_at(x + 18, y + 14, title, T->text);
}

static void rgb_to_hsv(uint32_t c, float *h, float *s, float *v)
{
    float r = ((c >> 16) & 255) / 255.0f, g = ((c >> 8) & 255) / 255.0f, b = (c & 255) / 255.0f;
    float mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b), d = mx - mn;
    *v = mx;
    *s = mx > 0 ? d / mx : 0;
    if (d <= 0) *h = 0;
    else if (mx == r) *h = 60 * fmodf((g - b) / d, 6);
    else if (mx == g) *h = 60 * ((b - r) / d + 2);
    else *h = 60 * ((r - g) / d + 4);
    if (*h < 0) *h += 360;
}
static uint32_t hsv_to_rgb(float h, float s, float v)
{
    float c = v * s, x = c * (1 - fabsf(fmodf(h / 60, 2) - 1)), m = v - c, r, g, b;
    if (h < 60) { r = c; g = x; b = 0; } else if (h < 120) { r = x; g = c; b = 0; } else if (h < 180) { r = 0; g = c; b = x; }
    else if (h < 240) { r = 0; g = x; b = c; } else if (h < 300) { r = x; g = 0; b = c; } else { r = c; g = 0; b = x; }
    return GFX_RGB((int)((r + m) * 255 + 0.5f), (int)((g + m) * 255 + 0.5f), (int)((b + m) * 255 + 0.5f));
}

/* Edit colours: ৩৭ভ — রঙের বর্গ (Saturation × Value) + Hue দাগ, আর আগের মতো RGB/হেক্স; ফেরত 1 = বেছে নেওয়া (*out) */
static int edit_colours(uint32_t *out)
{
    int r = (int)(*out >> 16 & 255), g = (int)(*out >> 8 & 255), b = (int)(*out & 255), done = 0, ok = 0, i, drag = 0;
    char hex[16], last_hex[16];
    float hh, ss, vv;
    rgb_to_hsv(*out, &hh, &ss, &vv);
    snprintf(hex, sizeof(hex), "%02X%02X%02X", r, g, b);
    snprintf(last_hex, sizeof(last_hex), "%s", hex);
    dlg_first = 1;
    while (!done && ui_run(UI)) {
        const struct ui_theme *T = ui_theme_get();
        int w = 520, h = 380, x = (UI->w - w) / 2, y = (UI->h - h) / 2, sx = x + 20, sy = y + 46, sw = 220, shh = 180;
        int hx = sx + sw + 12, px, py, orr = r, og = g, ob = b;
        uint32_t c;
        char lb[24];
        dlg_frame(x, y, w, h, "Edit colours");
        /* বর্গ আর Hue দাগ */
        for (py = 0; py < shh; py++)
            for (px = 0; px < sw; px++) gfx_pixel(S, sx + px, sy + py, hsv_to_rgb(hh, (float)px / (sw - 1), 1.0f - (float)py / (shh - 1)));
        for (py = 0; py < shh; py++) gfx_hline(S, hx, sy + py, 18, hsv_to_rgb(360.0f * py / shh, 1, 1));
        if (UI->pressed && ui_hover(UI, sx, sy, sw, shh)) drag = 1;
        if (UI->pressed && ui_hover(UI, hx, sy, 18, shh)) drag = 2;
        if (!(UI->buttons & GFX_BUTTON_LEFT)) drag = 0;
        if (drag == 1) {
            ss = (float)(UI->mx - sx) / (sw - 1); vv = 1.0f - (float)(UI->my - sy) / (shh - 1);
            if (ss < 0) ss = 0;
            if (ss > 1) ss = 1;
            if (vv < 0) vv = 0;
            if (vv > 1) vv = 1;
        } else if (drag == 2) {
            hh = 360.0f * (UI->my - sy) / shh;
            if (hh < 0) hh = 0;
            if (hh > 359.9f) hh = 359.9f;
        }
        if (drag) { c = hsv_to_rgb(hh, ss, vv); r = (int)(c >> 16 & 255); g = (int)(c >> 8 & 255); b = (int)(c & 255); }
        S = UI->s;
        aa_ring(sx + ss * (sw - 1) + 0.5f, sy + (1 - vv) * (shh - 1) + 0.5f, 5, 1.6f, vv > 0.5f ? GFX_RGB(0, 0, 0) : GFX_WHITE);
        gfx_rect(S, hx - 2, sy + (int)(hh / 360.0f * shh) - 2, 22, 5, T->text);
        /* RGB */
        ui_label(S, hx + 34, sy + 4, "Red", T->text);
        ui_do_slider(UI, hx + 84, sy, 120, &r, 0, 255);
        ui_label(S, hx + 34, sy + 38, "Green", T->text);
        ui_do_slider(UI, hx + 84, sy + 34, 120, &g, 0, 255);
        ui_label(S, hx + 34, sy + 72, "Blue", T->text);
        ui_do_slider(UI, hx + 84, sy + 68, 120, &b, 0, 255);
        snprintf(lb, sizeof(lb), "%d", r); ui_label(S, hx + 212, sy + 4, lb, T->text);
        snprintf(lb, sizeof(lb), "%d", g); ui_label(S, hx + 212, sy + 38, lb, T->text);
        snprintf(lb, sizeof(lb), "%d", b); ui_label(S, hx + 212, sy + 72, lb, T->text);
        if (strcmp(hex, last_hex) == 0) snprintf(hex, sizeof(hex), "%02X%02X%02X", r, g, b);
        ui_label(S, hx + 34, sy + 110, "Hex  #", T->text);
        if (ui_do_textbox(UI, hx + 90, sy + 106, 100, hex, sizeof(hex))) {
            unsigned v;
            if (strlen(hex) == 6 && sscanf(hex, "%x", &v) == 1) { r = (int)(v >> 16 & 255); g = (int)(v >> 8 & 255); b = (int)(v & 255); }
        }
        snprintf(last_hex, sizeof(last_hex), "%02X%02X%02X", r, g, b);
        if (strcmp(hex, last_hex) && strlen(hex) != 6) snprintf(last_hex, sizeof(last_hex), "%s", hex);
        c = GFX_RGB(r, g, b);
        if (!drag && (r != orr || g != og || b != ob)) rgb_to_hsv(c, &hh, &ss, &vv);
        aa_rrect(hx + 34, sy + 140, 80, 40, 6, c);
        aa_rrect(hx + 118, sy + 140, 80, 40, 6, *out | 0xFF000000u);
        ui_label(S, hx + 40, sy + 184, "New", T->text_dim);
        ui_label(S, hx + 124, sy + 184, "Current", T->text_dim);
        ui_label(S, x + 20, y + 250, "Custom colours:", T->text);
        for (i = 0; i < 10; i++) {
            int bx = x + 20 + i * 30, by = y + 272;
            if (i < ncustom) aa_disc(bx + 12, by + 12, 11, custom[i]);
            aa_ring(bx + 12, by + 12, 11, 1, K.line);
            if (i < ncustom && ui_clicked(UI, bx, by, 24, 24)) {
                r = (int)(custom[i] >> 16 & 255); g = (int)(custom[i] >> 8 & 255); b = (int)(custom[i] & 255);
                snprintf(hex, sizeof(hex), "%02X%02X%02X", r, g, b);
                snprintf(last_hex, sizeof(last_hex), "%s", hex);
                rgb_to_hsv(GFX_RGB(r, g, b), &hh, &ss, &vv);
            }
        }
        if (ui_do_button(UI, x + 336, y + 270, 150, 28, "Add to custom")) {
            if (ncustom == 10) { memmove(custom, custom + 1, 9 * sizeof(custom[0])); ncustom = 9; }
            custom[ncustom++] = c;
            conf_save();
        }
        if (ui_do_button(UI, x + w - 212, y + h - 46, 92, 30, "OK") || UI->key == '\n') { *out = c; ok = done = 1; }
        if (ui_do_button(UI, x + w - 112, y + h - 46, 92, 30, "Cancel") || UI->key == GFX_KEY_ESC || UI->closing) {
            UI->closing = 0;
            done = 1;
        }
    }
    return ok;
}

/* Resize and Skew (Ctrl+W) */
static void resize_dialog(void)
{
    int pixels = 0, keep = 1, done = 0, ok = 0, bw = sel_on ? sel_w : DW, bh = sel_on ? sel_h : DH;
    char hs[16] = "100", vs[16] = "100", sh[16] = "0", sv[16] = "0";
    dlg_first = 1;
    while (!done && ui_run(UI)) {
        const struct ui_theme *T = ui_theme_get();
        int w = 400, h = 360, x = (UI->w - w) / 2, y = (UI->h - h) / 2, old = pixels, r;
        dlg_frame(x, y, w, h, sel_on ? "Resize and skew (selection)" : "Resize and skew");
        ui_groupbox(UI->s, x + 16, y + 44, w - 32, 150, "Resize");
        ui_do_radio(UI, x + 28, y + 66, "Percentage", &pixels, 0);
        ui_do_radio(UI, x + 174, y + 66, "Pixels", &pixels, 1);
        if (old != pixels) {
            if (pixels) { snprintf(hs, sizeof(hs), "%d", bw * atoi(hs) / 100); snprintf(vs, sizeof(vs), "%d", bh * atoi(vs) / 100); }
            else { snprintf(hs, sizeof(hs), "%d", atoi(hs) * 100 / (bw ? bw : 1)); snprintf(vs, sizeof(vs), "%d", atoi(vs) * 100 / (bh ? bh : 1)); }
        }
        ui_label(UI->s, x + 28, y + 100, "Horizontal:", T->text);
        r = ui_do_textbox(UI, x + 134, y + 96, 90, hs, sizeof(hs));
        if (r == 1 && keep) {
            if (pixels) snprintf(vs, sizeof(vs), "%d", (int)((long)atoi(hs) * bh / (bw ? bw : 1)));
            else snprintf(vs, sizeof(vs), "%s", hs);
        }
        ui_label(UI->s, x + 28, y + 132, "Vertical:", T->text);
        r = ui_do_textbox(UI, x + 134, y + 128, 90, vs, sizeof(vs));
        if (r == 1 && keep) {
            if (pixels) snprintf(hs, sizeof(hs), "%d", (int)((long)atoi(vs) * bw / (bh ? bh : 1)));
            else snprintf(hs, sizeof(hs), "%s", vs);
        }
        ui_do_check(UI, x + 28, y + 164, "Maintain aspect ratio", &keep);
        ui_groupbox(UI->s, x + 16, y + 202, w - 32, 84, "Skew (degrees)");
        ui_label(UI->s, x + 28, y + 226, "Horizontal:", T->text);
        ui_do_textbox(UI, x + 134, y + 222, 90, sh, sizeof(sh));
        ui_label(UI->s, x + 28, y + 258, "Vertical:", T->text);
        ui_do_textbox(UI, x + 134, y + 254, 90, sv, sizeof(sv));
        if (ui_do_button(UI, x + w - 212, y + h - 46, 92, 30, "OK") || UI->key == '\n') ok = done = 1;
        if (ui_do_button(UI, x + w - 112, y + h - 46, 92, 30, "Cancel") || UI->key == GFX_KEY_ESC || UI->closing) {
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
        if (ah || av) apply_transform(4, ah, av);                 /* একই undo ধাপে নয় — দুটো আলাদা ধাপ */
        snprintf(status, sizeof(status), "now %dx%d", sel_on ? sel_w : DW, sel_on ? sel_h : DH);
    }
}

static void image_properties(void)
{
    char m[800];
    const char *name = strrchr(path, '/');
    snprintf(m, sizeof(m), "File: %s%s\nSize: %d x %d pixels\nLayers: %d\nZoom: %d%%\n%s\n\nUse Image > Canvas size... (or drag the canvas handles)\n"
             "to change the canvas, or Resize and skew (Ctrl+W) to scale the picture.", name ? name + 1 : path, named ? "" : " (not saved yet)",
             DW, DH, nl, zoom, dirty ? "Changed since the last save" : "No unsaved changes");
    ui_msgbox("Image properties", m, UI_MB_OK | UI_MB_INFO);
}

static void canvas_size(void)
{
    char b[40];
    int w, h;
    snprintf(b, sizeof(b), "%dx%d", DW, DH);
    if (!ui_inputbox("Canvas size", "Width x Height (e.g. 800x600):", b, sizeof(b))) return;
    if (sscanf(b, "%dx%d", &w, &h) != 2 || w < 1 || h < 1 || w > 4096 || h > 4096) {
        ui_msgbox("Paint", "Give the size like 800x600 (1 to 4096).", UI_MB_OK | UI_MB_WARN);
        return;
    }
    push_undo_doc();
    doc_resize(w, h, 0, 0);
}

/* ৩৭ভ: Settings (গিয়ার) — অ্যাপের থিম, গ্রিড, রুলার, স্ট্যাটাস বার, স্বচ্ছ বাছাই */
static void apply_theme_pref(void)
{
    const struct ui_theme *t = theme_pref == 1 ? ui_theme_by_name("light") : theme_pref == 2 ? ui_theme_by_name("modern") : sys_theme;
    if (t) ui_theme_use(t);
    theme_colors();
}

static void settings_dialog(void)
{
    int done = 0, tp = theme_pref, g = show_grid, ru = show_rulers, st = show_status, tr = sel_transparent;
    dlg_first = 1;
    while (!done && ui_run(UI)) {
        const struct ui_theme *T = ui_theme_get();
        int w = 440, h = 360, x = (UI->w - w) / 2, y = (UI->h - h) / 2;
        dlg_frame(x, y, w, h, "Settings");
        ui_label(UI->s, x + 24, y + 50, "App theme", T->text);
        ui_do_radio(UI, x + 34, y + 76, "Use the rozOS theme", &tp, 0);
        ui_do_radio(UI, x + 34, y + 102, "Light", &tp, 1);
        ui_do_radio(UI, x + 34, y + 128, "Dark", &tp, 2);
        ui_label(UI->s, x + 24, y + 166, "View", T->text);
        ui_do_check(UI, x + 34, y + 192, "Gridlines (zoom 400% and more)", &g);
        ui_do_check(UI, x + 34, y + 218, "Rulers", &ru);
        ui_do_check(UI, x + 34, y + 244, "Status bar", &st);
        ui_do_check(UI, x + 34, y + 270, "Transparent selection (leave colour 2 out)", &tr);
        if (ui_do_button(UI, x + w - 212, y + h - 46, 92, 30, "OK") || UI->key == '\n') {
            theme_pref = tp; show_grid = g; show_rulers = ru; show_status = st; sel_transparent = tr;
            apply_theme_pref();
            conf_save();
            done = 1;
        }
        if (ui_do_button(UI, x + w - 112, y + h - 46, 92, 30, "Cancel") || UI->key == GFX_KEY_ESC || UI->closing) {
            UI->closing = 0;
            done = 1;
        }
    }
}

static void whats_new(void)
{
    ui_msgbox("What's new in Paint",
              "Paint for rozOS - phase 37x\n\n"
              "- A new look, like Windows 11 Paint, in every rozOS theme\n"
              "- Layers: add, duplicate, hide, move, merge, delete\n"
              "- 9 brushes: calligraphy, airbrush, oil, crayon, marker,\n"
              "  natural pencil, watercolour; size and opacity sliders\n"
              "- 23 shapes with outline and fill; move and resize them\n"
              "  with the handles before they are placed\n"
              "- Free-form and inverted selection, Remove background\n"
              "- Text: fonts, bold, italic, underline, strikethrough\n"
              "- Drag the canvas handles, rulers, fit to window, full screen\n"
              "- Export as PNG, JPEG, BMP or PDF; set as desktop background",
              UI_MB_OK | UI_MB_INFO);
}

static void account_info(void)
{
    char m[400];
    const char *u = getenv("USER"), *h = getenv("HOME");
    snprintf(m, sizeof(m), "Signed in to rozOS as: %s\nHome folder: %s\n\nPaint keeps your settings and custom colours in\n%s/.rozpaint.conf",
             u && u[0] ? u : "root", h && h[0] ? h : "/home", h && h[0] ? h : "/home");
    ui_msgbox("Account", m, UI_MB_OK | UI_MB_INFO);
}

/* ---------- ফাইল ---------- */

static int has_ext(const char *p, const char *e)
{
    size_t n = strlen(p), m = strlen(e);
    return n >= m && !strcasecmp(p + n - m, e);
}

/* ধাপ ১৪খ: .bmp না থাকলে যোগ করা; ধাপ ১৯ঘ: .png-ও চলে (অন্য সব নাম → .png); ৩৭ভ: Save as-এ .jpg-ও */
static void force_ext(char *p, size_t size, int allow_jpg)
{
    if (has_ext(p, ".bmp") || has_ext(p, ".png")) return;
    if (allow_jpg && (has_ext(p, ".jpg") || has_ext(p, ".jpeg"))) return;
    {
        char *dot = strrchr(p, '.'), *sl = strrchr(p, '/');
        if (dot && (!sl || dot > sl)) *dot = '\0';
        strncat(p, ".png", size - strlen(p) - 1);
    }
}
static void force_bmp(char *p, size_t size) { force_ext(p, size, 0); }

static int is_png(const char *p) { return has_ext(p, ".png"); }

/* ছবি (সব স্তর এক করে) ফাইলে — নামের শেষ দেখে PNG / JPEG / BMP / PDF */
static int write_picture(const char *p)
{
    gfx_surface *f = flatten();
    int r = -1;
    if (!f) return -1;
    if (has_ext(p, ".jpg") || has_ext(p, ".jpeg")) r = gfx_save_jpg(f, p, 92);
    else if (has_ext(p, ".pdf")) {
        gfx_pdf *pd = gfx_pdf_open(p, "Paint");
        if (pd) {
            r = gfx_pdf_add_page(pd, f, f->w * 0.75, f->h * 0.75, 92) == 0 ? 0 : -1;
            if (gfx_pdf_close(pd) != 0) r = -1;
        }
    } else if (is_png(p)) r = gfx_save_png(f, p);
    else r = gfx_save_bmp(f, p);
    gfx_surface_free(f);
    return r;
}

static int save(int ask)
{
    char m[700];
    int r;
    commit_text();
    commit_sel();
    shape_commit();
    if (ask || !named) {
        char p[512];
        snprintf(p, sizeof(p), "%s", path);
        if (!ui_filedlg("Save picture (.png, .jpg, .bmp or .pdf)", p, sizeof(p), 1)) { snprintf(status, sizeof(status), "not saved"); return -1; }
        force_ext(p, sizeof(p), 1);
        snprintf(path, sizeof(path), "%s", p);
        named = 1;
    }
    r = write_picture(path);
    if (r == 0) {
        dirty = 0;
        snprintf(status, sizeof(status), "saved %s", path);
        snprintf(m, sizeof(m), "Saved:\n%s (%dx%d)%s", path, DW, DH, nl > 1 ? "\n(the layers were joined into one picture)" : "");
        recent_add(path);
        ui_msgbox("Paint", m, UI_MB_OK | UI_MB_INFO);
        return 0;
    }
    snprintf(status, sizeof(status), "cannot save %s", path);
    snprintf(m, sizeof(m), "Cannot save %s:\n%s", path, strerror(errno));
    ui_msgbox("Paint", m, UI_MB_OK | UI_MB_ERROR);
    return -1;
}

/* ৩৭ভ: Export (Share) — অন্য নামে/ধরনে কপি, এই ছবির নাম বদলায় না */
static void export_as(const char *ext)
{
    char p[512], m[700];
    char *dot;
    snprintf(p, sizeof(p), "%s", path);
    dot = strrchr(p, '.');
    if (dot && dot > strrchr(p, '/')) *dot = 0;
    strncat(p, ext, sizeof(p) - strlen(p) - 1);
    if (!ui_filedlg("Export picture", p, sizeof(p), 1)) return;
    if (!has_ext(p, ext)) strncat(p, ext, sizeof(p) - strlen(p) - 1);
    commit_text();
    commit_sel();
    shape_commit();
    if (write_picture(p) == 0) { snprintf(m, sizeof(m), "Exported:\n%s", p); ui_msgbox("Paint", m, UI_MB_OK | UI_MB_INFO); }
    else { snprintf(m, sizeof(m), "Cannot write %s:\n%s", p, strerror(errno)); ui_msgbox("Paint", m, UI_MB_OK | UI_MB_ERROR); }
}

/* ৩৭ভ: Set as desktop background — ~/Pictures/paint-background.png আর rozos.conf-এর wallpaper= (rozhome.h: কার ফাইলে) */
static int conf_set(const char *file, const char *key, const char *value)
{
    char tmp[300], line[400];
    FILE *f = fopen(file, "r"), *o;
    size_t kl = strlen(key);
    int done = 0;
    snprintf(tmp, sizeof tmp, "%s.new", file);
    o = fopen(tmp, "w");
    if (!o) { if (f) fclose(f); return -1; }
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            if (!strncmp(line, key, kl) && line[kl] == '=') { if (!done) fprintf(o, "%s=%s\n", key, value); done = 1; }
            else fputs(line, o);
        }
        fclose(f);
    }
    if (!done) fprintf(o, "%s=%s\n", key, value);
    if (fclose(o) != 0) return -1;
    unlink(file);
    return rename(tmp, file);
}

static void set_background(void)
{
    char p[400];
    char m[400];
    snprintf(p, sizeof(p), "%s/paint-background.png", roz_home_dir("Pictures"));
    commit_text();
    commit_sel();
    shape_commit();
    if (write_picture(p) != 0 || conf_set(roz_conf_file("wallpaper"), "wallpaper", p) != 0) {
        snprintf(m, sizeof(m), "Cannot set the background:\n%s", strerror(errno));
        ui_msgbox("Paint", m, UI_MB_OK | UI_MB_ERROR);
        return;
    }
    snprintf(status, sizeof(status), "desktop background: %s", p);
}

/* বদল থাকলে জিজ্ঞেস করা; 1 = এগোনো যায় */
static int may_discard(void)
{
    int a;
    commit_text();
    shape_commit();
    if (!dirty) return 1;
    a = ui_msgbox("Paint", "Save changes to the picture?", UI_MB_YESNOCANCEL | UI_MB_QUESTION);
    if (a == UI_YES) return save(0) == 0;
    return a == UI_NO;
}

static void load_into_canvas(gfx_surface *img)
{
    gfx_surface *n = gfx_surface_new(img->w, img->h);
    if (!n) return;
    gfx_clear(n, GFX_WHITE);
    gfx_blit(n, 0, 0, img, 0, 0, -1, -1);
    {                                                        /* স্বচ্ছ PNG: সাদার ওপরে */
        int x, y;
        for (y = 0; y < img->h; y++)
            for (x = 0; x < img->w; x++) {
                uint32_t p = img->px[(size_t)y * img->stride + x];
                n->px[(size_t)y * n->stride + x] = over(GFX_WHITE, p | 0xFF000000u, (int)(p >> 24));
            }
    }
    replace_canvas(n);
    free_stack(undo_st, &undo_n);
    free_stack(redo_st, &redo_n);
}

static void open_path(const char *p)
{
    gfx_surface *img = gfx_load_image(p);
    if (!img) {
        char m[700];
        snprintf(m, sizeof(m), "Cannot open %s:\n%s", p, gfx_image_error() ? gfx_image_error() : "unknown format");
        ui_msgbox("Paint", m, UI_MB_OK | UI_MB_ERROR);
        return;
    }
    commit_sel();
    load_into_canvas(img);
    gfx_surface_free(img);
    snprintf(path, sizeof(path), "%s", p);
    recent_add(p);
    force_bmp(path, sizeof(path));             /* .jpg খুললে সংরক্ষণ হবে একই নামের .png-তে */
    named = 1;
    dirty = 0;
    snprintf(status, sizeof(status), "opened %s", p);
}

static void open_picture(void)
{
    char p[512];
    if (!may_discard()) return;
    snprintf(p, sizeof(p), "%s", path);
    if (!ui_filedlg("Open picture", p, sizeof(p), 0)) return;
    open_path(p);
}

static void new_picture(int w, int h)
{
    gfx_surface *n;
    if (!may_discard()) return;
    commit_sel();
    n = gfx_surface_new(w > 0 ? w : 1, h > 0 ? h : 1);
    if (!n) return;
    gfx_clear(n, GFX_WHITE);
    replace_canvas(n);
    canvas_fixed = 0;                            /* নতুন ছবি জানালার মাপে — জানালার সাথে বাড়ে */
    free_stack(undo_st, &undo_n);
    free_stack(redo_st, &redo_n);
    snprintf(path, sizeof(path), "%s", roz_home("drawing.png"));
    named = 0;
    dirty = 0;
    snprintf(status, sizeof(status), "new picture %dx%d", n->w, n->h);
}

static void clear_picture(void)
{
    commit_text();
    shape_commit();
    push_undo();
    gfx_clear(canvas, cur == 0 ? GFX_WHITE : 0);
    comp_all();
    snprintf(status, sizeof(status), "cleared (Ctrl+Z brings it back)");
}

/* ---------- ৩৭ভ: স্তর (Layers) ---------- */
static void layer_add(void)
{
    gfx_surface *n;
    int i;
    if (nl >= MAXL) { snprintf(status, sizeof(status), "at most %d layers", MAXL); return; }
    commit_sel(); commit_text(); shape_commit();
    n = gfx_surface_new(DW, DH);
    if (!n) return;
    push_undo_doc();
    gfx_clear(n, 0);
    for (i = nl; i > cur + 1; i--) L[i] = L[i - 1];
    memset(&L[cur + 1], 0, sizeof(Layer));
    L[cur + 1].img = n;
    L[cur + 1].visible = 1;
    snprintf(L[cur + 1].name, sizeof(L[0].name), "Layer %d", nl);
    nl++;
    cur++;
    comp_all();
    snprintf(status, sizeof(status), "new layer - it is transparent until you draw on it");
}

static void layer_duplicate(void)
{
    gfx_surface *n;
    int i;
    if (nl >= MAXL) { snprintf(status, sizeof(status), "at most %d layers", MAXL); return; }
    commit_sel(); commit_text(); shape_commit();
    n = copy_surface(canvas);
    if (!n) return;
    push_undo_doc();
    for (i = nl; i > cur + 1; i--) L[i] = L[i - 1];
    memset(&L[cur + 1], 0, sizeof(Layer));
    L[cur + 1].img = n;
    L[cur + 1].visible = 1;
    snprintf(L[cur + 1].name, sizeof(L[0].name), "%.17s copy", L[cur].name);
    nl++;
    cur++;
    comp_all();
}

static void layer_delete(void)
{
    int i;
    if (nl <= 1) { snprintf(status, sizeof(status), "the only layer cannot be deleted (use Clear picture)"); return; }
    commit_sel(); commit_text(); shape_commit();
    push_undo_doc();
    gfx_surface_free(L[cur].img);
    gfx_surface_free(L[cur].thumb);
    for (i = cur; i < nl - 1; i++) L[i] = L[i + 1];
    nl--;
    memset(&L[nl], 0, sizeof(Layer));
    if (cur >= nl) cur = nl - 1;
    if (cur == 0 || nl == 1) opaque_surface(L[0].img);      /* নিচে নামা স্তর এখন Background */
    comp_all();
}

static void layer_move(int dir)                    /* +1 ওপরে, −1 নিচে */
{
    int to = cur + dir;
    Layer t;
    if (to < 0 || to >= nl) return;
    commit_sel(); commit_text(); shape_commit();
    push_undo_doc();
    t = L[cur]; L[cur] = L[to]; L[to] = t;
    cur = to;
    opaque_surface(L[0].img);                      /* সবার নিচের স্তর অস্বচ্ছ (Background) */
    comp_all();
}

static void layer_merge_down(void)
{
    int i;
    if (cur == 0) { snprintf(status, sizeof(status), "the bottom layer has nothing below it"); return; }
    commit_sel(); commit_text(); shape_commit();
    push_undo_doc();
    if (L[cur].visible) stamp(L[cur - 1].img, L[cur].img, 0, 0, 0, 0);
    gfx_surface_free(L[cur].img);
    gfx_surface_free(L[cur].thumb);
    for (i = cur; i < nl - 1; i++) L[i] = L[i + 1];
    nl--;
    memset(&L[nl], 0, sizeof(Layer));
    cur--;
    comp_all();
}

static void layer_toggle(int i)
{
    if (i < 0 || i >= nl) return;
    L[i].visible = !L[i].visible;
    comp_all();
    dirty = 1;
}

/* ছোট ছবি (Layers প্যানেল) */
static gfx_surface *layer_thumb(int i, int tw, int th)
{
    Layer *l = &L[i];
    int x, y;
    if (l->thumb && l->thumb_ok && l->thumb->w == tw && l->thumb->h == th) return l->thumb;
    if (!l->thumb || l->thumb->w != tw || l->thumb->h != th) { gfx_surface_free(l->thumb); l->thumb = gfx_surface_new(tw, th); }
    if (!l->thumb) return NULL;
    for (y = 0; y < th; y++)
        for (x = 0; x < tw; x++) {
            int sx = x * DW / tw, sy = y * DH / th;
            uint32_t p = l->img->px[(size_t)sy * l->img->stride + sx];
            uint32_t bgc = ((x >> 2) + (y >> 2)) & 1 ? GFX_RGB(210, 210, 210) : GFX_WHITE;
            l->thumb->px[(size_t)y * l->thumb->stride + x] = i == 0 ? p | 0xFF000000u : over(bgc, p, (int)(p >> 24));
        }
    l->thumb_ok = 1;
    return l->thumb;
}

/* ---------- মেনু ---------- */

enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVEAS, M_QUIT, M_UNDO, M_REDO, M_CLEAR,
       M_FLIPH, M_FLIPV, M_ROT, M_SIZE, M_KEYS,
       /* ২৮ঙ */
       M_CUT, M_COPY, M_PASTE, M_PASTEFILE, M_SELALL, M_DELSEL, M_CROP, M_ROTL, M_ROT180, M_RESIZE, M_INVERT,
       M_PROPS, M_ZIN, M_ZOUT, M_Z100, M_GRID, M_COLOURS, M_TRANSP,
       /* ৩৭ভ */
       M_SELRECT, M_SELFREE, M_SELINV, M_REMOVEBG, M_FIT, M_RULERS, M_STATUS, M_LAYERS, M_FULL,
       M_EXP_PNG, M_EXP_JPG, M_EXP_BMP, M_EXP_PDF, M_WALL, M_LADD, M_LDUP, M_LDEL, M_LUP, M_LDOWN, M_LMERGE, M_LHIDE,
       M_SETTINGS, M_NEWS, M_ACCOUNT, M_RECENT0, M_RECENT4 = M_RECENT0 + 4, M_ZOOM0 };

static const struct ui_menuitem edit_items[] = {
    { "Undo", "Ctrl+Z", M_UNDO }, { "Redo", "Ctrl+Y", M_REDO }, { "-", NULL, 0 },
    { "Cut", "Ctrl+X", M_CUT }, { "Copy", "Ctrl+C", M_COPY }, { "Paste", "Ctrl+V", M_PASTE },
    { "Paste from...", NULL, M_PASTEFILE }, { "Delete selection", "Del", M_DELSEL }, { "Select all", "Ctrl+A", M_SELALL },
    { "Invert selection", NULL, M_SELINV }, { "-", NULL, 0 }, { "Edit colours...", NULL, M_COLOURS },
    { "Clear picture", NULL, M_CLEAR }
};
static const struct ui_menuitem image_items[] = {
    { "Crop", NULL, M_CROP }, { "Resize and skew...", "Ctrl+W", M_RESIZE }, { "-", NULL, 0 },
    { "Rotate right 90", NULL, M_ROT }, { "Rotate left 90", NULL, M_ROTL }, { "Rotate 180", NULL, M_ROT180 },
    { "Flip vertical", NULL, M_FLIPV }, { "Flip horizontal", NULL, M_FLIPH }, { "-", NULL, 0 },
    { "Remove background", NULL, M_REMOVEBG }, { "Invert colours", NULL, M_INVERT }, { "-", NULL, 0 },
    { "Canvas size...", NULL, M_SIZE }, { "Image properties...", "Ctrl+E", M_PROPS }
};
static const struct ui_menuitem share_items[] = {
    { "Export as PNG...", NULL, M_EXP_PNG }, { "Export as JPEG...", NULL, M_EXP_JPG },
    { "Export as BMP...", NULL, M_EXP_BMP }, { "Export as PDF...", NULL, M_EXP_PDF }, { "-", NULL, 0 },
    { "Set as desktop background", NULL, M_WALL }
};
/* শর্টকাট (মেনু খোলা ছাড়াই) */
static const struct { const char *sc; int id; } shortcuts[] = {
    { "Ctrl+N", M_NEW }, { "Ctrl+O", M_OPEN }, { "Ctrl+S", M_SAVE }, { "F12", M_SAVEAS }, { "Ctrl+Q", M_QUIT },
    { "Ctrl+Z", M_UNDO }, { "Ctrl+Y", M_REDO }, { "Ctrl+X", M_CUT }, { "Ctrl+C", M_COPY }, { "Ctrl+V", M_PASTE },
    { "Ctrl+A", M_SELALL }, { "Ctrl+W", M_RESIZE }, { "Ctrl+E", M_PROPS }, { "Ctrl+G", M_GRID }, { "Ctrl+R", M_RULERS },
    { "F1", M_KEYS }, { "F11", M_FULL }, { "Ctrl+L", M_LAYERS }
};

static int menu_popup_file(int x, int y)
{
    struct ui_menuitem it[24];
    char lab[5][80];
    int n = 0, i;
    it[n].label = "New"; it[n].shortcut = "Ctrl+N"; it[n++].id = M_NEW;
    it[n].label = "Open..."; it[n].shortcut = "Ctrl+O"; it[n++].id = M_OPEN;
    for (i = 0; i < nrecent; i++) {
        const char *b = strrchr(recent[i], '/');
        snprintf(lab[i], sizeof(lab[i]), "   %s", b ? b + 1 : recent[i]);
        it[n].label = lab[i]; it[n].shortcut = NULL; it[n++].id = M_RECENT0 + i;
    }
    it[n].label = "-"; it[n].shortcut = NULL; it[n++].id = 0;
    it[n].label = "Save"; it[n].shortcut = "Ctrl+S"; it[n++].id = M_SAVE;
    it[n].label = "Save as..."; it[n].shortcut = "F12"; it[n++].id = M_SAVEAS;
    for (i = 0; i < 4; i++) { it[n] = share_items[i]; n++; }
    it[n].label = "Set as desktop background"; it[n].shortcut = NULL; it[n++].id = M_WALL;
    it[n].label = "-"; it[n].shortcut = NULL; it[n++].id = 0;
    it[n].label = "Image properties..."; it[n].shortcut = "Ctrl+E"; it[n++].id = M_PROPS;
    it[n].label = "Settings..."; it[n].shortcut = NULL; it[n++].id = M_SETTINGS;
    it[n].label = "-"; it[n].shortcut = NULL; it[n++].id = 0;
    it[n].label = "Quit"; it[n].shortcut = "Ctrl+Q"; it[n++].id = M_QUIT;
    return ui_popup_menu(it, n, x, y);
}

static int menu_popup_view(int x, int y)
{
    struct ui_menuitem it[16];
    int n = 0;
    it[n].label = "Zoom in"; it[n].shortcut = "Ctrl+PgUp"; it[n++].id = M_ZIN;
    it[n].label = "Zoom out"; it[n].shortcut = "Ctrl+PgDn"; it[n++].id = M_ZOUT;
    it[n].label = "100%"; it[n].shortcut = "Ctrl+0"; it[n++].id = M_Z100;
    it[n].label = "Fit to window"; it[n].shortcut = NULL; it[n++].id = M_FIT;
    it[n].label = "-"; it[n].shortcut = NULL; it[n++].id = 0;
    it[n].label = show_rulers ? "[x] Rulers" : "[ ] Rulers"; it[n].shortcut = "Ctrl+R"; it[n++].id = M_RULERS;
    it[n].label = show_grid ? "[x] Gridlines" : "[ ] Gridlines"; it[n].shortcut = "Ctrl+G"; it[n++].id = M_GRID;
    it[n].label = show_status ? "[x] Status bar" : "[ ] Status bar"; it[n].shortcut = NULL; it[n++].id = M_STATUS;
    it[n].label = show_layers ? "[x] Layers" : "[ ] Layers"; it[n].shortcut = "Ctrl+L"; it[n++].id = M_LAYERS;
    it[n].label = "Full screen"; it[n].shortcut = "F11"; it[n++].id = M_FULL;
    it[n].label = "-"; it[n].shortcut = NULL; it[n++].id = 0;
    it[n].label = "Keys and tools"; it[n].shortcut = "F1"; it[n++].id = M_KEYS;
    return ui_popup_menu(it, n, x, y);
}

static int menu_popup_select(int x, int y)
{
    struct ui_menuitem it[10];
    int n = 0;
    it[n].label = sel_free ? "   Rectangle" : "* Rectangle"; it[n].shortcut = NULL; it[n++].id = M_SELRECT;
    it[n].label = sel_free ? "* Free-form" : "   Free-form"; it[n].shortcut = NULL; it[n++].id = M_SELFREE;
    it[n].label = "-"; it[n].shortcut = NULL; it[n++].id = 0;
    it[n].label = "Select all"; it[n].shortcut = "Ctrl+A"; it[n++].id = M_SELALL;
    it[n].label = "Invert selection"; it[n].shortcut = NULL; it[n++].id = M_SELINV;
    it[n].label = sel_on ? "Delete" : "Delete"; it[n].shortcut = "Del"; it[n++].id = sel_on ? M_DELSEL : -M_DELSEL;
    it[n].label = "-"; it[n].shortcut = NULL; it[n++].id = 0;
    it[n].label = sel_transparent ? "[x] Transparent selection" : "[ ] Transparent selection"; it[n].shortcut = NULL; it[n++].id = M_TRANSP;
    return ui_popup_menu(it, n, x, y);
}

static const char *keys_text =
    "Left button: colour 1, right button: colour 2 (white = erase).\n"
    "Tools: p pencil  b brush  e eraser  f fill  i pick colour\n"
    "       l line  r rectangle  g ellipse  t text\n"
    "1-9 colour 1   [ ] or wheel: size   arrows: move a big picture\n"
    "c clear   s save   S save as   o open   q / Esc quit\n"
    "Ctrl+Z undo   Ctrl+Y redo   Ctrl+N new   Ctrl+S save   F12 save as\n"
    "Text: click, type (Enter = new line), click outside to place it.\n"
    "Save as name.png (PNG), name.jpg (JPEG) or name.bmp (BMP).\n"
    "k select  a airbrush  z magnifier  (shapes: the Shapes gallery)\n"
    "Select: drag to move, Ctrl+drag to copy, Ctrl+X/C/V, Del, Ctrl+A,\n"
    "  Esc / Enter places it (Esc quits when nothing is selected).\n"
    "Shapes: Shift = square/circle/45 degrees; drag the handles to change\n"
    "  a shape, click outside (or Enter) to place it, Del removes it.\n"
    "Polygon: click the corners, double-click (or Enter) to close it.\n"
    "Curve: drag a line, then drag twice to bend it.\n"
    "Ctrl+wheel or Ctrl+PgUp/PgDn zoom, Ctrl+0 100%, Ctrl+G grid, Ctrl+W resize/skew,\n"
    "Ctrl+R rulers, Ctrl+L layers, F11 full screen.";

/* ======================= ৩৭ভ: জানালার অংশগুলো আঁকা ======================= */
enum { FLY_NONE, FLY_TOOLS, FLY_BRUSHES, FLY_SHAPES };
static int fly, fly_x, fly_y, fly_w, fly_h;       /* খোলা ঝুলন্ত প্যানেল */
static int fly_click;                             /* এই ফ্রেমে প্যানেলের ভেতরে ক্লিক (অন্যরা দেখবে না) */
static int pending_menu;                          /* বোতাম থেকে বাছাই করা কাজ (main-এ চালানো) */
static int full_screen;
static int sld_drag;                              /* ১ = মাপ, ২ = Opacity, ৩ = zoom স্লাইডার টানা */
static const char *tip;                           /* মাউসের নিচের বোতামের নাম (স্ট্যাটাস বারে) */
static uint8_t *bsample[BR_COUNT];                /* তুলির নমুনা টান (গ্যালারি) */
#define BS_W 56
#define BS_H 26

static int in_rect(int x, int y, int w, int h) { return UI->mx >= x && UI->mx < x + w && UI->my >= y && UI->my < y + h; }

/* ফ্ল্যাট বোতাম: hover-এ হালকা, on = বাছাই (accent ধার) — ক্লিক হলে 1 */
static int flat_btn(int x, int y, int w, int h, int on, const char *name)
{
    int hov = in_rect(x, y, w, h) && !UI->mb_open;
    if (on) { aa_rrect(x, y, w, h, 5, K.acc); aa_rrect(x + 1, y + 1, w - 2, h - 2, 4, K.accbg); }
    else if (hov) aa_rrect(x, y, w, h, 5, UI->buttons & GFX_BUTTON_LEFT ? K.press : K.hover);
    if (hov && name) tip = name;
    return hov && UI->pressed;
}

static void brush_samples(void)
{
    uint8_t *smk = mk, *smk2 = mk2;
    int sw = mk_w, sh = mk_h, b, i, sbx0 = bx0, sby0 = by0, sbx1 = bx1, sby1 = by1;
    for (b = 0; b < BR_COUNT; b++) {
        bsample[b] = (uint8_t *)calloc(BS_W * BS_H, 1);
        if (!bsample[b]) continue;
        mk = bsample[b]; mk2 = bsample[b]; mk_w = BS_W; mk_h = BS_H;
        if (b == BR_AIR) {
            for (i = 0; i < 14; i++) airbrush_spray(6 + i * 3, (int)(13 + 6 * sinf(i * 0.45f)), 2);
        } else {
            float px = 4, py = 13;
            for (i = 1; i <= 24; i++) {
                float x = 4 + i * 2.0f, y = 13 + 7 * sinf(i * 0.26f);
                stroke_seg(T_BRUSH, b, px, py, x, y, b == BR_NATPENCIL ? 2 : 7);
                px = x; py = y;
            }
        }
    }
    mk = smk; mk2 = smk2; mk_w = sw; mk_h = sh;
    bx0 = sbx0; by0 = sby0; bx1 = sbx1; by1 = sby1;
}

static void draw_sample(int b, int x, int y, uint32_t c)
{
    int i, j;
    if (!bsample[b]) return;
    for (j = 0; j < BS_H; j++)
        for (i = 0; i < BS_W; i++) {
            int v = bsample[b][j * BS_W + i];
            if (v) gfx_blend_pixel(S, x + i, y + j, (c & 0xFFFFFFu) | (uint32_t)(v * (b == BR_MARKER ? 150 : b == BR_WATER ? 255 : 255) / 255) << 24);
        }
}

/* ---------- ওপরের সারি ---------- */
static void draw_cmdbar(int W)
{
    int x = 8, y = (CMD_H - 32) / 2, i;
    static const char *const names[3] = { "File", "Edit", "View" };
    gfx_fill_rect(S, 0, 0, W, CMD_H, K.bar);
    for (i = 0; i < 3; i++) {
        int w = text_w(names[i]) + 22;
        if (flat_btn(x, y, w, 32, 0, NULL)) pending_menu = -1 - i;
        text_at(x + 11, y + (32 - fh()) / 2, names[i], K.text);
        x += w + 2;
    }
    gfx_vline(S, x + 6, y + 8, 16, K.line);
    x += 14;
    if (flat_btn(x, y, 36, 32, 0, "Save (Ctrl+S)")) pending_menu = M_SAVE;
    ug_glyph(S, UG_SAVE, x + 8, y + 6, 20, K.text);
    x += 38;
    if (flat_btn(x, y, 36, 32, 0, "Share - export or set as background")) pending_menu = -10;
    ug_glyph(S, UG_SHARE, x + 8, y + 6, 20, K.text);
    x += 42;
    gfx_vline(S, x, y + 8, 16, K.line);
    x += 8;
    if (flat_btn(x, y, 36, 32, 0, "Undo (Ctrl+Z)")) pending_menu = M_UNDO;
    ug_glyph(S, UG_UNDO, x + 8, y + 6, 20, undo_n ? K.text : K.dim);
    x += 38;
    if (flat_btn(x, y, 36, 32, 0, "Redo (Ctrl+Y)")) pending_menu = M_REDO;
    ug_glyph(S, UG_REDO, x + 8, y + 6, 20, redo_n ? K.text : K.dim);
    /* ডানে */
    x = W - 8 - 36;
    if (flat_btn(x, y, 36, 32, 0, "Settings")) pending_menu = M_SETTINGS;
    ug_glyph(S, UG_SETTINGS, x + 8, y + 6, 20, K.text);
    x -= 40;
    if (flat_btn(x, y, 36, 32, 0, "Account")) pending_menu = M_ACCOUNT;
    icon(IC_ACCOUNT, x + 6, y + 4, 24, K.text);
    x -= 40;
    if (flat_btn(x, y, 36, 32, 0, "What's new")) pending_menu = M_NEWS;
    icon(IC_NEWS, x + 7, y + 5, 22, K.text);
}

/* ---------- রিবন ---------- */
static void group_label(int x, int w, const char *t) { text_center(x, CMD_H + RIB_H - fh() - 6, w, t, K.dim); }
static void group_sep(int x) { gfx_vline(S, x, CMD_H + 10, RIB_H - 20, K.line); }

/* বড় বোতাম + ⌄ (দুই ভাগ): ফেরত 1 = ওপরের ভাগ, 2 = ⌄ */
static int split_btn(int x, int y, int w, int on, int ic, int shape, const char *name)
{
    int r = 0, hov_top = in_rect(x, y, w, 36), hov_chev = in_rect(x, y + 36, w, 18);
    if (on) { aa_rrect(x, y, w, 54, 5, K.acc); aa_rrect(x + 1, y + 1, w - 2, 52, 4, K.accbg); }
    else if (hov_top || hov_chev) aa_rrect(x, y, w, 54, 5, K.hover);
    if (hov_top && !on) aa_rrect(x, y, w, 36, 5, K.press);
    if (hov_top || hov_chev) tip = name;
    if (shape >= 0) shape_icon(shape, x + (w - 24) / 2, y + 6, 24, K.text);
    else icon(ic, x + (w - 26) / 2, y + 5, 26, K.text);
    chevron(x + w / 2 - 4, y + 40, K.text);
    if (UI->pressed && hov_top) r = 1;
    if (UI->pressed && hov_chev) r = 2;
    return r;
}

static void tool_grid(int x, int y, int cell)
{
    static const int order[6] = { T_PENCIL, T_FILL, T_TEXT, T_ERASER, T_PICK, T_MAGNIFY };
    static const int ics[6] = { IC_PENCIL, IC_FILL, IC_TEXT, IC_ERASER, IC_PICK, IC_MAGNIFY };
    int i;
    for (i = 0; i < 6; i++) {
        int bx = x + (i % 3) * (cell + 2), by = y + (i / 3) * (cell + 2);
        if (flat_btn(bx, by, cell, cell, tool == order[i], tool_names[order[i]])) { set_tool(order[i]); fly = FLY_NONE; }
        icon(ics[i], bx + (cell - 22) / 2, by + (cell - 22) / 2, 22, K.text);
    }
}

static void shape_grid(int x, int y, int cols, int cell)
{
    int i;
    for (i = 0; i < SH_COUNT; i++) {
        int bx = x + (i % cols) * cell, by = y + (i / cols) * cell;
        if (flat_btn(bx, by, cell - 2, cell - 2, tool == T_SHAPE && shape_type == i, shape_names[i])) {
            if (tool != T_SHAPE || shape_type != i) { shape_commit(); pl_on = 0; }
            shape_type = i;
            set_tool(T_SHAPE);
            fly = FLY_NONE;
        }
        shape_icon(i, bx + (cell - 2 - 18) / 2, by + (cell - 2 - 18) / 2, 18, K.text);
    }
}

static void outline_fill_menus(int x, int y)
{
    static const struct ui_menuitem om[] = { { "No outline", NULL, 1 }, { "Solid colour (colour 1)", NULL, 2 } };
    static const struct ui_menuitem fm[] = { { "No fill", NULL, 1 }, { "Solid colour (colour 2)", NULL, 2 }, { "Same as outline (colour 1)", NULL, 3 } };
    if (flat_btn(x, y, 96, 26, 0, "Shape outline")) {
        int r = ui_popup_menu(om, 2, x, y + 28);
        if (r) { shape_outline = r == 2; if (!shape_outline && !shape_fillmode) shape_fillmode = 1; if (shp_on) shape_render(); }
    }
    icon(IC_OUTLINE, x + 4, y + 3, 20, K.text);
    text_at(x + 28, y + (26 - fh()) / 2, "Outline", K.text);
    chevron(x + 84, y + 11, K.text);
    if (flat_btn(x, y + 30, 96, 26, 0, "Shape fill")) {
        int r = ui_popup_menu(fm, 3, x, y + 58);
        if (r) { shape_fillmode = r - 1; if (!shape_fillmode) shape_outline = 1; if (shp_on) shape_render(); }
    }
    icon(IC_FILLSH, x + 4, y + 33, 20, K.text);
    text_at(x + 28, y + 30 + (26 - fh()) / 2, "Fill", K.text);
    chevron(x + 84, y + 41, K.text);
}

static void colour_dot(int cx, int cy, int r, uint32_t c, int empty)
{
    if (!empty) aa_disc(cx + 0.5f, cy + 0.5f, r, c | 0xFF000000u);
    aa_ring(cx + 0.5f, cy + 0.5f, r, 1.0f, K.dark ? mix(K.line, GFX_WHITE, 40) : GFX_RGB(160, 160, 160));
}

static int draw_colours(int x, int y0)
{
    int i, cy = y0 + 12;
    /* রং ১ / রং ২ */
    if (active_col == 1) aa_ring(x + 20.5f, cy + 18.5f, 19, 2.0f, K.acc);
    colour_dot(x + 20, cy + 18, 15, color, 0);
    if (in_rect(x + 2, cy, 36, 36)) { tip = "Colour 1 (left button) - click, then pick a colour"; if (UI->pressed) active_col = 1; }
    if (active_col == 2) aa_ring(x + 20.5f, cy + 58.5f, 17, 2.0f, K.acc);
    colour_dot(x + 20, cy + 58, 13, color2, 0);
    if (in_rect(x + 4, cy + 42, 32, 32)) { tip = "Colour 2 (right button, eraser) - click, then pick a colour"; if (UI->pressed) active_col = 2; }
    x += 48;
    for (i = 0; i < 30; i++) {
        int bx = x + (i % 10) * 24, by = cy + (i / 10) * 24, empty = i >= 20 && i - 20 >= ncustom;
        uint32_t c = i < 20 ? ribbon_pal[i] : i - 20 < ncustom ? custom[i - 20] : 0;
        colour_dot(bx + 11, by + 11, 9, c, empty);
        if (in_rect(bx, by, 22, 22) && !empty) {
            tip = i < 20 ? "Left click: colour 1 (or the chosen one), right click: colour 2" : "Custom colour";
            if (UI->pressed) { if (active_col == 2) color2 = c; else color = c; if (shp_on) shape_render(); }
            if (UI->rpressed) { color2 = c; if (shp_on) shape_render(); }
        }
        if (in_rect(bx, by, 22, 22) && empty && UI->pressed) pending_menu = M_COLOURS;
    }
    x += 10 * 24 + 6;
    /* রঙের চাকা + */
    {
        int k;
        for (k = 0; k < 36; k++) {
            float a0 = k * (float)M_PI / 18, a1 = (k + 1) * (float)M_PI / 18;
            aa_seg(x + 14 + 9 * cosf(a0), cy + 30 + 9 * sinf(a0), x + 14 + 9 * cosf(a1), cy + 30 + 9 * sinf(a1), 5.5f,
                   hsv_to_rgb(k * 10.0f, 0.85f, 1.0f));
        }
        aa_disc(x + 22, cy + 21, 5, K.rib);
        aa_ring(x + 22, cy + 21, 4.5f, 1.0f, K.text);
        aa_seg(x + 22, cy + 18.5f, x + 22, cy + 23.5f, 1.0f, K.text);
        aa_seg(x + 19.5f, cy + 21, x + 24.5f, cy + 21, 1.0f, K.text);
        if (flat_btn(x - 2, cy + 12, 34, 36, 0, "Edit colours")) pending_menu = M_COLOURS;
    }
    return x + 34;
}

/* রিবনের অংশগুলোর চওড়া হিসাব করে আঁকা */
static void draw_ribbon(int W)
{
    int y0 = CMD_H, x = 10, wide_tools, wide_shapes, need, by = y0 + 8;
    gfx_fill_rect(S, 0, y0, W, RIB_H, K.rib);
    gfx_hline(S, 0, y0 + RIB_H - 1, W, K.line);
    need = 74 + 70 + 70 + 342 + 66 + 40;                 /* Selection, Image, Brushes, Colours, Layers, ⌃ */
    wide_shapes = W >= need + 120 + 304;
    wide_tools = W >= need + 120 + 70;
    /* Selection */
    {
        int r = split_btn(x + 12, by, 46, tool == T_SELECT, sel_free ? IC_SELFREE : IC_SELRECT, -1, "Selection");
        if (r == 1) set_tool(T_SELECT);
        if (r == 2) pending_menu = -11;
        group_label(x, 70, "Selection");
        x += 70; group_sep(x); x += 4;
    }
    /* Image */
    {
        int r = split_btn(x + 10, by, 46, 0, IC_IMAGE, -1, "Image");
        if (r) pending_menu = -12;
        group_label(x, 66, "Image");
        x += 66; group_sep(x); x += 4;
    }
    /* Tools */
    if (wide_tools) {
        tool_grid(x + 6, by, 34);
        group_label(x, 116, "Tools");
        x += 116; group_sep(x); x += 4;
    } else {
        int t = tool <= T_MAGNIFY ? tool : T_PENCIL;
        static const int ics[6] = { IC_PENCIL, IC_FILL, IC_TEXT, IC_ERASER, IC_PICK, IC_MAGNIFY };
        int r = split_btn(x + 10, by, 46, tool <= T_MAGNIFY, ics[t], -1, "Tools");
        if (r == 1) set_tool(t);
        if (r == 2) { fly = fly == FLY_TOOLS ? FLY_NONE : FLY_TOOLS; fly_x = x + 10; fly_y = by + 56; fly_w = 3 * 36 + 16; fly_h = 2 * 36 + 16; }
        group_label(x, 66, "Tools");
        x += 66; group_sep(x); x += 4;
    }
    /* Brushes */
    {
        int r, bx = x + 10;
        if (tool == T_BRUSH) { aa_rrect(bx, by, 46, 54, 5, K.acc); aa_rrect(bx + 1, by + 1, 44, 52, 4, K.accbg); }
        else if (in_rect(bx, by, 46, 54)) aa_rrect(bx, by, 46, 54, 5, K.hover);
        if (in_rect(bx, by, 46, 54)) tip = "Brushes";
        icon(IC_BRUSH, bx + 10, by + 5, 26, K.text);
        chevron(bx + 19, by + 40, K.text);
        r = UI->pressed && in_rect(bx, by, 46, 36) ? 1 : UI->pressed && in_rect(bx, by + 36, 46, 18) ? 2 : 0;
        if (r == 1) set_tool(T_BRUSH);
        if (r == 2) { fly = fly == FLY_BRUSHES ? FLY_NONE : FLY_BRUSHES; fly_x = bx; fly_y = by + 56; fly_w = 3 * (BS_W + 14) + 12; fly_h = 3 * (BS_H + 14) + 12; }
        group_label(x, 66, "Brushes");
        x += 66; group_sep(x); x += 4;
    }
    /* Shapes */
    if (wide_shapes) {
        shape_grid(x + 6, by - 4, 8, 23);
        outline_fill_menus(x + 6 + 8 * 23 + 8, by);
        group_label(x, 300, "Shapes");
        x += 300; group_sep(x); x += 4;
    } else {
        int r = split_btn(x + 10, by, 46, tool == T_SHAPE, 0, tool == T_SHAPE ? shape_type : SH_OVAL, "Shapes");
        if (r == 1) set_tool(T_SHAPE);
        if (r == 2) { fly = fly == FLY_SHAPES ? FLY_NONE : FLY_SHAPES; fly_x = x + 10; fly_y = by + 56; fly_w = 6 * 30 + 16 + 110; fly_h = 4 * 30 + 16; }
        group_label(x, 66, "Shapes");
        x += 66; group_sep(x); x += 4;
    }
    /* Colours */
    {
        int x0 = x;
        x = draw_colours(x + 8, CMD_H);
        group_label(x0, x - x0, "Colours");
        x += 6; group_sep(x); x += 4;
    }
    /* Layers */
    {
        if (flat_btn(x + 10, by, 46, 54, show_layers, "Layers (Ctrl+L)")) pending_menu = M_LAYERS;
        icon(IC_LAYERS, x + 20, by + 12, 26, K.text);
        group_label(x, 66, "Layers");
        x += 66;
    }
    /* রিবন গুটানো */
    if (flat_btn(W - 34, CMD_H + RIB_H - 30, 26, 24, 0, "Collapse the ribbon")) pending_menu = -13;
    aa_seg(W - 26.0f, CMD_H + RIB_H - 15.0f, W - 21.5f, CMD_H + RIB_H - 19.5f, 1.2f, K.text);
    aa_seg(W - 21.5f, CMD_H + RIB_H - 19.5f, W - 17.0f, CMD_H + RIB_H - 15.0f, 1.2f, K.text);
}

/* রিবন গুটানো থাকলে: সারিতে ছোট একটা ⌄ */
static void draw_ribbon_min(int W)
{
    if (flat_btn(W - 34 - 3 * 40 - 12, (CMD_H - 26) / 2, 26, 26, 0, "Show the ribbon")) pending_menu = -13;
    chevron(W - 34 - 3 * 40 - 12 + 9, (CMD_H - 26) / 2 + 11, K.text);
}

/* ঝুলন্ত প্যানেল (Tools / Brushes / Shapes) */
static void draw_flyout(void)
{
    int i;
    if (fly == FLY_NONE) return;
    aa_rrect(fly_x + 2, fly_y + 4, fly_w, fly_h, 9, 0x30000000u);
    card(fly_x, fly_y, fly_w, fly_h, 8, K.dark ? K.card : GFX_WHITE, K.line);
    if (fly == FLY_TOOLS) tool_grid(fly_x + 8, fly_y + 8, 34);
    else if (fly == FLY_BRUSHES) {
        for (i = 0; i < BR_COUNT; i++) {
            int bx = fly_x + 8 + (i % 3) * (BS_W + 14), byy = fly_y + 8 + (i / 3) * (BS_H + 14);
            if (flat_btn(bx, byy, BS_W + 10, BS_H + 10, tool == T_BRUSH && brush_type == i, brush_names[i])) {
                brush_type = i;
                set_tool(T_BRUSH);
                fly = FLY_NONE;
            }
            draw_sample(i, bx + 5, byy + 5, K.text);
        }
    } else if (fly == FLY_SHAPES) {
        shape_grid(fly_x + 8, fly_y + 8, 6, 30);
        outline_fill_menus(fly_x + 8 + 6 * 30 + 6, fly_y + 10);
    }
}

/* ---------- বাঁয়ের খাড়া স্লাইডার ---------- */
static void vslider(int x, int y, int h, int ic, int *val, int mn, int mx, int id, const char *name)
{
    int ty = y + 38, th = h - 56, ky, f;
    card(x, y, 40, h, 8, K.card, K.line);
    icon(ic, x + 9, y + 8, 22, K.text);
    if (UI->pressed && in_rect(x, ty - 8, 40, th + 16)) sld_drag = id;
    if (sld_drag == id && (UI->buttons & GFX_BUTTON_LEFT)) {
        int v = mn + (ty + th - UI->my) * (mx - mn) / (th > 0 ? th : 1);
        *val = v < mn ? mn : v > mx ? mx : v;
        if (shp_on) shape_render();
    }
    f = (*val - mn) * th / (mx - mn > 0 ? mx - mn : 1);
    ky = ty + th - f;
    aa_rrect(x + 18, ty, 4, th - f, 2, K.dark ? mix(K.card, GFX_WHITE, 60) : GFX_RGB(140, 140, 140));
    aa_rrect(x + 18, ky, 4, f, 2, K.acc);
    aa_disc(x + 20.5f, ky + 0.5f, 8, K.dark ? K.card : GFX_WHITE);
    aa_ring(x + 20.5f, ky + 0.5f, 8, 1.0f, K.line);
    aa_disc(x + 20.5f, ky + 0.5f, 5, K.acc);
    if (in_rect(x, y, 40, h)) {
        static char tb[80];
        snprintf(tb, sizeof tb, "%s: %d%s", name, *val, id == 2 ? "%" : " px");
        tip = tb;
    }
}

/* ---------- Layers প্যানেল ---------- */
static void draw_layers(int x, int y, int w, int h)
{
    int i, row = 70, top = y + 48;
    card(x + 6, y + 6, w - 12, h - 12, 8, K.card, K.line);
    text_at(x + 20, y + 20, "Layers", K.text);
    if (flat_btn(x + w - 46, y + 14, 30, 28, 0, "Add layer")) pending_menu = M_LADD;
    icon(IC_PLUS, x + w - 42, y + 17, 22, K.text);
    for (i = nl - 1; i >= 0; i--) {
        int ry = top + (nl - 1 - i) * row, tw = 72, tht = 48;
        gfx_surface *t;
        if (ry + row > y + h - 52) break;
        if (i == cur) { aa_rrect(x + 14, ry, w - 28, row - 6, 6, K.acc); aa_rrect(x + 15, ry + 1, w - 30, row - 8, 5, K.accbg); }
        else if (in_rect(x + 14, ry, w - 28, row - 6)) aa_rrect(x + 14, ry, w - 28, row - 6, 6, K.hover);
        if (DW * tht > DH * tw) tht = DH * tw / (DW > 0 ? DW : 1); else tw = DW * tht / (DH > 0 ? DH : 1);
        if (tw < 4) tw = 4;
        if (tht < 4) tht = 4;
        t = layer_thumb(i, tw, tht);
        if (t) gfx_blit(S, x + 22 + (72 - tw) / 2, ry + 6 + (48 - tht) / 2, t, 0, 0, -1, -1);
        gfx_rect(S, x + 21 + (72 - tw) / 2, ry + 5 + (48 - tht) / 2, tw + 2, tht + 2, K.line);
        text_at(x + 104, ry + 10, L[i].name, K.text);
        text_at(x + 104, ry + 12 + fh(), L[i].visible ? "Visible" : "Hidden", K.dim);
        if (flat_btn(x + w - 50, ry + 16, 30, 28, 0, L[i].visible ? "Hide layer" : "Show layer")) { layer_toggle(i); UI->pressed = 0; }
        icon(L[i].visible ? IC_EYE : IC_EYEOFF, x + w - 46, ry + 19, 22, K.text);
        if (in_rect(x + 14, ry, w - 28, row - 6)) {
            if (UI->pressed) { if (i != cur) { commit_sel(); commit_text(); shape_commit(); cur = i; } }
            if (UI->rpressed) { cur = i; pending_menu = -14; }
        }
    }
    /* নিচে ছোট বোতাম */
    {
        int bx = x + 16, byy = y + h - 46;
        if (flat_btn(bx, byy, 30, 28, 0, "Duplicate layer")) pending_menu = M_LDUP;
        ug_glyph(S, UG_COPY, bx + 6, byy + 5, 18, K.text);
        bx += 34;
        if (flat_btn(bx, byy, 30, 28, 0, "Merge down")) pending_menu = M_LMERGE;
        aa_seg(bx + 15, byy + 6, bx + 15, byy + 20, 1.5f, K.text); aa_seg(bx + 10, byy + 15, bx + 15, byy + 20, 1.5f, K.text);
        aa_seg(bx + 20, byy + 15, bx + 15, byy + 20, 1.5f, K.text); aa_seg(bx + 8, byy + 23, bx + 22, byy + 23, 1.5f, K.text);
        bx += 34;
        if (flat_btn(bx, byy, 30, 28, 0, "Move layer up")) pending_menu = M_LUP;
        aa_seg(bx + 15, byy + 7, bx + 15, byy + 21, 1.5f, K.text); aa_seg(bx + 10, byy + 12, bx + 15, byy + 7, 1.5f, K.text);
        aa_seg(bx + 20, byy + 12, bx + 15, byy + 7, 1.5f, K.text);
        bx += 34;
        if (flat_btn(bx, byy, 30, 28, 0, "Move layer down")) pending_menu = M_LDOWN;
        aa_seg(bx + 15, byy + 7, bx + 15, byy + 21, 1.5f, K.text); aa_seg(bx + 10, byy + 16, bx + 15, byy + 21, 1.5f, K.text);
        aa_seg(bx + 20, byy + 16, bx + 15, byy + 21, 1.5f, K.text);
        bx += 34;
        if (flat_btn(bx, byy, 30, 28, 0, "Delete layer")) pending_menu = M_LDEL;
        ug_glyph(S, UG_DELETE, bx + 6, byy + 5, 18, K.text);
    }
}

/* ---------- স্ট্যাটাস বার ---------- */
static int zoom_to_slider(int z) { return (int)(log((double)z / 13.0) / log(800.0 / 13.0) * 1000 + 0.5); }
static int slider_to_zoom(int v) { return (int)(13.0 * pow(800.0 / 13.0, v / 1000.0) + 0.5); }

static void draw_status(int W, int H, int over, int cx, int cy)
{
    int y = H - STAT_H, x = 12, ty = y + (STAT_H - fh()) / 2;
    char b[96];
    gfx_fill_rect(S, 0, y, W, STAT_H, K.bar);
    gfx_hline(S, 0, y, W, K.line);
    icon(IC_POINTER, x, y + 7, 20, K.text);
    if (over) { snprintf(b, sizeof b, "%d, %dpx", cx, cy); text_at(x + 24, ty, b, K.text); }
    x += 120;
    gfx_vline(S, x, y + 9, 16, K.line);
    x += 10;
    icon(IC_SELRECT, x, y + 7, 20, K.text);
    if (sel_on && sel_w > 0) { snprintf(b, sizeof b, "%d x %dpx", sel_w, sel_h); text_at(x + 24, ty, b, K.text); }
    else if (shp_on) { snprintf(b, sizeof b, "%d x %dpx", (int)fabsf(shp_x1 - shp_x0) + 1, (int)fabsf(shp_y1 - shp_y0) + 1); text_at(x + 24, ty, b, K.text); }
    x += 120;
    gfx_vline(S, x, y + 9, 16, K.line);
    x += 10;
    icon(IC_CANVAS, x, y + 7, 20, K.text);
    snprintf(b, sizeof b, "%d x %dpx", DW, DH);
    text_at(x + 24, ty, b, K.text);
    x += 120;
    {                                                     /* বার্তা (মাঝে, জায়গা থাকলে) */
        const char *name = strrchr(path, '/');
        char m[300];
        int room = W - 360 - x;
        snprintf(m, sizeof m, "%s%s   %s", name ? name + 1 : path, dirty ? " *" : "", tip ? tip : status);
        if (room > 80) {
            gfx_set_clip(S, x, y, room, STAT_H);
            text_at(x + 8, ty, m, K.dim);
            gfx_reset_clip(S);
        }
    }
    /* ডানে zoom */
    x = W - 12 - 24;
    if (flat_btn(x - 2, y + 4, 28, 26, 0, "Zoom in")) zoom_step(1, -1, -1);
    ug_glyph(S, UG_ZOOM_IN, x + 2, y + 8, 18, K.text);
    x -= 142;
    {
        int sx = x + 6, sw = 128, v = zoom_to_slider(zoom), kx;
        if (UI->pressed && in_rect(sx - 6, y + 6, sw + 12, 22)) sld_drag = 3;
        if (sld_drag == 3 && (UI->buttons & GFX_BUTTON_LEFT)) {
            int nv = (UI->mx - sx) * 1000 / sw;
            set_zoom(slider_to_zoom(nv < 0 ? 0 : nv > 1000 ? 1000 : nv), -1, -1);
            v = zoom_to_slider(zoom);
        }
        kx = sx + v * sw / 1000;
        aa_rrect(sx, y + STAT_H / 2 - 2, kx - sx, 4, 2, K.acc);
        aa_rrect(kx, y + STAT_H / 2 - 2, sx + sw - kx, 4, 2, K.dark ? mix(K.bar, GFX_WHITE, 60) : GFX_RGB(140, 140, 140));
        aa_disc(kx + 0.5f, y + STAT_H / 2 + 0.5f, 7, K.dark ? K.card : GFX_WHITE);
        aa_ring(kx + 0.5f, y + STAT_H / 2 + 0.5f, 7, 1.0f, K.line);
        aa_disc(kx + 0.5f, y + STAT_H / 2 + 0.5f, 4, K.acc);
        if (in_rect(sx - 6, y, sw + 12, STAT_H)) tip = "Zoom";
    }
    x -= 32;
    if (flat_btn(x - 2, y + 4, 28, 26, 0, "Zoom out")) zoom_step(-1, -1, -1);
    ug_glyph(S, UG_ZOOM_OUT, x + 2, y + 8, 18, K.text);
    x -= 96;
    snprintf(b, sizeof b, "%d%%", zoom);
    card(x, y + 5, 88, 24, 4, K.dark ? K.card : GFX_WHITE, K.line);
    text_at(x + 10, ty, b, K.text);
    chevron(x + 72, y + 16, K.text);
    if (in_rect(x, y + 5, 88, 24) && UI->pressed) pending_menu = -15;
    x -= 36;
    if (flat_btn(x - 2, y + 4, 28, 26, 0, "Fit to window")) zoom_fit();
    icon(IC_FIT, x + 1, y + 7, 20, K.text);
}

/* ---------- রুলার ---------- */
static void draw_rulers(int vx, int vy, int vw, int vh)
{
    int step = zoom >= 400 ? 10 : zoom >= 100 ? 50 : zoom >= 50 ? 100 : 200, v;
    char b[16];
    gfx_fill_rect(S, vx, vy, vw, RUL, K.bar);
    gfx_fill_rect(S, vx, vy, RUL, vh, K.bar);
    gfx_hline(S, vx, vy + RUL - 1, vw, K.line);
    gfx_vline(S, vx + RUL - 1, vy, vh, K.line);
    for (v = (scroll_x / step) * step; ; v += step / 5 > 0 ? step / 5 : 1) {
        int sx = org_x + (v - scroll_x) * zoom / 100;
        if (sx > vx + vw) break;
        if (sx < vx + RUL) continue;
        gfx_vline(S, sx, vy + (v % step ? RUL - 5 : 4), v % step ? 4 : RUL - 4, K.dim);
        if (!(v % step)) { snprintf(b, sizeof b, "%d", v); gfx_text(S, UF, sx + 2, vy + 2, b, K.dim); }
    }
    for (v = (scroll_y / step) * step; ; v += step / 5 > 0 ? step / 5 : 1) {
        int sy = org_y + (v - scroll_y) * zoom / 100;
        if (sy > vy + vh) break;
        if (sy < vy + RUL) continue;
        gfx_hline(S, vx + (v % step ? RUL - 5 : 4), sy, v % step ? 4 : RUL - 4, K.dim);
    }
    if (in_rect(vx + RUL, vy + RUL, vw - RUL, vh - RUL)) {    /* মাউসের জায়গা দাগ */
        gfx_vline(S, UI->mx, vy, RUL, K.acc);
        gfx_hline(S, vx, UI->my, RUL, K.acc);
    }
}

/* ======================= কাজ (মেনু, বোতাম, শর্টকাট) ======================= */
static int running = 1;

static void do_action(int act)
{
    switch (act) {
    case M_NEW: commit_sel(); new_picture(view_w - 2 * MARGIN_X, view_h - 2 * MARGIN_Y); break;
    case M_OPEN: commit_sel(); open_picture(); break;
    case M_SAVE: commit_sel(); save(0); break;
    case M_SAVEAS: commit_sel(); save(1); break;
    case M_QUIT: commit_sel(); if (may_discard()) running = 0; break;
    case M_UNDO:                                              /* ২৮ঙ: ভাসমান বাছাই থাকলে সেটা বাতিল + undo */
        commit_text();
        if (shp_on || pl_on) { shp_on = 0; pl_on = 0; crv_stage = 0; base = NULL; }
        if (sel_float) { gfx_surface_free(sel_img); sel_img = NULL; sel_float = 0; }
        sel_on = 0;
        sel_mask_free();
        undo();
        break;
    case M_REDO: commit_sel(); shape_commit(); redo(); break;
    case M_CLEAR: commit_sel(); clear_picture(); break;
    case M_FLIPH: flip(1); break;
    case M_FLIPV: flip(0); break;
    case M_ROT: rotate_right(); break;
    case M_SIZE: commit_sel(); commit_text(); shape_commit(); canvas_size(); break;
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
    case M_RESIZE: commit_text(); shape_commit(); resize_dialog(); break;
    case M_INVERT: apply_transform(2, 0, 0); break;
    case M_PROPS: image_properties(); break;
    case M_ZIN: zoom_step(1, -1, -1); break;
    case M_ZOUT: zoom_step(-1, -1, -1); break;
    case M_Z100: set_zoom(100, -1, -1); break;
    case M_GRID: show_grid = !show_grid; if (show_grid && zoom < 400) snprintf(status, sizeof(status), "gridlines show from 400%% zoom"); conf_save(); break;
    case M_COLOURS: {
        uint32_t c = active_col == 2 ? color2 : color;
        if (edit_colours(&c)) { if (active_col == 2) color2 = c; else color = c; if (shp_on) shape_render(); }
        break;
    }
    case M_TRANSP: sel_transparent = !sel_transparent; conf_save(); break;
    /* ৩৭ভ */
    case M_SELRECT: sel_free = 0; set_tool(T_SELECT); break;
    case M_SELFREE: sel_free = 1; set_tool(T_SELECT); break;
    case M_SELINV: commit_text(); shape_commit(); invert_sel(); break;
    case M_REMOVEBG: commit_sel(); commit_text(); shape_commit(); remove_background(); break;
    case M_FIT: zoom_fit(); break;
    case M_RULERS: show_rulers = !show_rulers; conf_save(); break;
    case M_STATUS: show_status = !show_status; conf_save(); break;
    case M_LAYERS: show_layers = !show_layers; conf_save(); break;
    case M_FULL: full_screen = 1; break;
    case M_EXP_PNG: export_as(".png"); break;
    case M_EXP_JPG: export_as(".jpg"); break;
    case M_EXP_BMP: export_as(".bmp"); break;
    case M_EXP_PDF: export_as(".pdf"); break;
    case M_WALL: set_background(); break;
    case M_LADD: layer_add(); break;
    case M_LDUP: layer_duplicate(); break;
    case M_LDEL: layer_delete(); break;
    case M_LUP: layer_move(1); break;
    case M_LDOWN: layer_move(-1); break;
    case M_LMERGE: layer_merge_down(); break;
    case M_LHIDE: layer_toggle(cur); break;
    case M_SETTINGS: settings_dialog(); break;
    case M_NEWS: whats_new(); break;
    case M_ACCOUNT: account_info(); break;
    default:
        if (act >= M_RECENT0 && act <= M_RECENT4 && act - M_RECENT0 < nrecent) {
            char p[300];
            snprintf(p, sizeof p, "%s", recent[act - M_RECENT0]);
            if (may_discard()) open_path(p);
        } else if (act > M_ZOOM0 && act <= M_ZOOM0 + 800) set_zoom(act - M_ZOOM0, -1, -1);
        break;
    }
}

/* বোতামগুলোর ঝুলে থাকা মেনু (−১ File … −১৫ zoom) */
static void run_pending(int W)
{
    int p = pending_menu, r = 0, i;
    pending_menu = 0;
    if (p > 0) { do_action(p); return; }
    switch (p) {
    case -1: r = menu_popup_file(8, CMD_H - 2); break;
    case -2: r = ui_popup_menu(edit_items, (int)(sizeof(edit_items) / sizeof(edit_items[0])), 8 + text_w("File") + 24, CMD_H - 2); break;
    case -3: r = menu_popup_view(8 + text_w("File") + text_w("Edit") + 48, CMD_H - 2); break;
    case -10: r = ui_popup_menu(share_items, (int)(sizeof(share_items) / sizeof(share_items[0])), 8 + text_w("File") + text_w("Edit") + text_w("View") + 106, CMD_H - 2); break;
    case -11: r = menu_popup_select(22, CMD_H + 64); break;
    case -12: r = ui_popup_menu(image_items, (int)(sizeof(image_items) / sizeof(image_items[0])), 88, CMD_H + 64); break;
    case -13: ribbon_min = !ribbon_min; conf_save(); break;
    case -14: {
        struct ui_menuitem it[8];
        int n = 0;
        it[n].label = "Add layer"; it[n].shortcut = NULL; it[n++].id = M_LADD;
        it[n].label = "Duplicate layer"; it[n].shortcut = NULL; it[n++].id = nl < MAXL ? M_LDUP : -M_LDUP;
        it[n].label = "Merge down"; it[n].shortcut = NULL; it[n++].id = cur > 0 ? M_LMERGE : -M_LMERGE;
        it[n].label = "Move up"; it[n].shortcut = NULL; it[n++].id = cur < nl - 1 ? M_LUP : -M_LUP;
        it[n].label = "Move down"; it[n].shortcut = NULL; it[n++].id = cur > 0 ? M_LDOWN : -M_LDOWN;
        it[n].label = L[cur].visible ? "Hide layer" : "Show layer"; it[n].shortcut = NULL; it[n++].id = M_LHIDE;
        it[n].label = "Delete layer"; it[n].shortcut = NULL; it[n++].id = nl > 1 ? M_LDEL : -M_LDEL;
        r = ui_popup_menu(it, n, UI->mx, UI->my);
        break;
    }
    case -15: {
        static const int zl[] = { 800, 700, 600, 500, 400, 300, 200, 150, 125, 100, 75, 67, 50, 33, 25, 13 };
        static char lab[16][12];
        struct ui_menuitem it[18];
        int n = 0;
        for (i = 0; i < 16; i++) { snprintf(lab[i], sizeof lab[i], "%d%%", zl[i]); it[n].label = lab[i]; it[n].shortcut = NULL; it[n++].id = M_ZOOM0 + zl[i]; }
        it[n].label = "-"; it[n].shortcut = NULL; it[n++].id = 0;
        it[n].label = "Fit to window"; it[n].shortcut = NULL; it[n++].id = M_FIT;
        r = ui_popup_menu(it, n, W - 250, UI->h - STAT_H);
        break;
    }
    }
    if (r > 0) do_action(r);
}

/* ======================= main ======================= */

/* পর্দা ↔ ছবি স্থানাঙ্ক (নিচের দিকে গোল করা) */
static int img_x(int sx) { int d = (sx - org_x) * 100; return scroll_x + (d >= 0 ? d / zoom : -((-d + zoom - 1) / zoom)); }
static int img_y(int sy) { int d = (sy - org_y) * 100; return scroll_y + (d >= 0 ? d / zoom : -((-d + zoom - 1) / zoom)); }
static int scr_x(float ix0) { return org_x + (int)floorf((ix0 - scroll_x) * zoom / 100.0f); }
static int scr_y(float iy0) { return org_y + (int)floorf((iy0 - scroll_y) * zoom / 100.0f); }

/* আকারের হাতল: ০–৭ বাক্সের কোণ/মাঝ (Line: ০ আর ১ = দুই মাথা); −১ = নেই */
static void shp_handle_pos(int k, int *hx, int *hy)
{
    float l = shp_x0 < shp_x1 ? shp_x0 : shp_x1, r = (shp_x0 < shp_x1 ? shp_x1 : shp_x0) + 1;
    float t = shp_y0 < shp_y1 ? shp_y0 : shp_y1, b = (shp_y0 < shp_y1 ? shp_y1 : shp_y0) + 1;
    static const float fx[8] = { 0, 0.5f, 1, 1, 1, 0.5f, 0, 0 }, fy[8] = { 0, 0, 0, 0.5f, 1, 1, 1, 0.5f };
    if (shp_type == SH_LINE) { *hx = scr_x(k ? shp_x1 + 0.5f : shp_x0 + 0.5f); *hy = scr_y(k ? shp_y1 + 0.5f : shp_y0 + 0.5f); return; }
    *hx = scr_x(l + (r - l) * fx[k]);
    *hy = scr_y(t + (b - t) * fy[k]);
}
static int shp_handle_at(int mx, int my)
{
    int k, n = shp_type == SH_LINE ? 2 : 8, hx, hy;
    for (k = 0; k < n; k++) { shp_handle_pos(k, &hx, &hy); if (abs(mx - hx) <= 6 && abs(my - hy) <= 6) return k; }
    return -1;
}

/* কাগজের হাতল (০–৭, ঘড়ির কাঁটার দিকে বাঁ-ওপর থেকে) */
static void cv_handle_pos(int k, int *hx, int *hy)
{
    static const int fx[8] = { 0, 1, 2, 2, 2, 1, 0, 0 }, fy[8] = { 0, 0, 0, 1, 2, 2, 2, 1 };
    int x0 = scr_x(0) - 5, y0 = scr_y(0) - 5, x1 = scr_x((float)DW) + 4, y1 = scr_y((float)DH) + 4;
    *hx = fx[k] == 0 ? x0 : fx[k] == 1 ? (x0 + x1) / 2 : x1;
    *hy = fy[k] == 0 ? y0 : fy[k] == 1 ? (y0 + y1) / 2 : y1;
}

static void poly_preview(int mx, int my)                 /* আঁকার সময়ের Polygon: খোলা রেখা */
{
    Contours *c = (Contours *)malloc(sizeof(Contours));
    int i;
    if (!c) return;
    mask_clear();
    paint_col = shp_swap ? color2 : color;
    paint_opa = topa[T_SHAPE] * 255 / 100;
    ct_begin(c); ct_new(c);
    for (i = 0; i < pl_n; i++) ct_pt(c, pl_x[i] + 0.5f, pl_y[i] + 0.5f);
    ct_pt(c, mx + 0.5f, my + 0.5f);
    mk_outline_contours(mk, c, (float)tsize[T_SHAPE], 0);
    free(c);
    stroke_flush();
}

static void poly_finish(void)                           /* Polygon বন্ধ করে সাধারণ (হাতলওয়ালা) আকার */
{
    float l = 1e9f, t = 1e9f, r = -1e9f, b = -1e9f;
    int i;
    pl_on = 0;
    if (pl_n < 3) { shape_cancel(); shp_on = 0; mask_clear(); stroke_flush(); base = NULL; return; }
    for (i = 0; i < pl_n; i++) {
        if (pl_x[i] < l) l = pl_x[i];
        if (pl_x[i] > r) r = pl_x[i];
        if (pl_y[i] < t) t = pl_y[i];
        if (pl_y[i] > b) b = pl_y[i];
    }
    if (r - l < 1) r = l + 1;
    if (b - t < 1) b = t + 1;
    poly_n = pl_n;
    for (i = 0; i < pl_n; i++) { poly_nx[i] = (pl_x[i] - l) / (r - l); poly_ny[i] = (pl_y[i] - t) / (b - t); }
    shp_type = SH_POLYGON;
    shp_x0 = l; shp_y0 = t; shp_x1 = r; shp_y1 = b;
    shp_on = 1;
    shape_render();
    snprintf(status, sizeof(status), "polygon - drag the handles, click outside to place it");
}

int main(int argc, char **argv)
{
    ui_ctx ui;
    int drag = 0, lx = 0, ly = 0, sx0 = 0, sy0 = 0;
    int sel_drag = 0, sel_ox = 0, sel_oy = 0;          /* ২৮ঙ: 1 = নতুন বাছাই টানা, 2 = বাছাই সরানো; ৩৭ভ: 3 = মুক্ত-হাতে */
    int shp_drag = 0;                                  /* ৩৭ভ: 1 = নতুন আকার টানা, 2 = সরানো, 3+k = হাতল k */
    float sh_ox = 0, sh_oy = 0, sh_bx0 = 0, sh_by0 = 0, sh_bx1 = 0, sh_by1 = 0;
    int cv_drag = 0, cv_nw = 0, cv_nh = 0, cv_ox = 0, cv_oy = 0;   /* ৩৭ভ: কাগজের হাতল (1+k) */
    int sb_drag = 0, sb_off = 0;                       /* ৩৭ভ: স্ক্রলবার (১ খাড়া, ২ আড়া) */
    int poly_click_pending = 0;

    snprintf(path, sizeof(path), "%s", roz_home("drawing.png"));
    if (argc > 1) { snprintf(path, sizeof(path), "%s", argv[1]); named = 1; }
    if (gfx_init_window("Paint", 1000, 720) < 0 && gfx_init_window("Paint", 0, 0) < 0) {
        perror("paint: /dev/fb0");
        return 1;
    }
    ui_init(&ui);
    UI = &ui;
    ui_ask_before_close(&ui, 1);
    sys_theme = ui_theme_get();
    conf_load();
    apply_theme_pref();
    UF = gfx_font_ui();
    if (!UF) UF = gfx_font_default();
    fonts_scan();
    font_use(text_font);
    {
        int vw = gfx_width() - SLD_W - 2 * MARGIN_X - 14, vh = gfx_height() - CMD_H - (ribbon_min ? 0 : RIB_H) - STAT_H - 2 * MARGIN_Y - 14;
        L[0].img = gfx_surface_new(vw > 64 ? vw : 640, vh > 64 ? vh : 480);
        L[0].visible = 1;
        snprintf(L[0].name, sizeof(L[0].name), "Background");
    }
    if (!L[0].img) { gfx_quit(); return 1; }
    gfx_clear(canvas, GFX_WHITE);
    brush_samples();
    if (argc > 1) {
        gfx_surface *img = gfx_load_image(path);
        if (img) {
            load_into_canvas(img);
            gfx_surface_free(img);
            recent_add(path);
        }
        force_bmp(path, sizeof(path));
    }

    while (ui_run(&ui)) {
        int W = ui.w, H = ui.h, top, bottom, right, vx, vy, vw, vh, cx, cy, over, k;
        int ctrl = ui.mods & GFX_MOD_CTRL, shift = ui.mods & GFX_MOD_SHIFT, i;
        int sliders = tool == T_PENCIL || tool == T_BRUSH || tool == T_ERASER || tool == T_SHAPE || tool == T_FILL || tool == T_TEXT;
        int tb_x = 0, tb_y = 0, tb_w = 0, tb_h = 0;      /* লেখার টুলবার */
        int vsb = 0, hsb = 0;

        theme_colors();
        S = ui.s;
        tip = NULL;
        top = CMD_H + (ribbon_min ? 0 : RIB_H);
        bottom = H - (show_status ? STAT_H : 0);
        right = W - (show_layers ? LAY_W : 0);
        vx = SLD_W;
        vy = top;
        vw = right - vx;
        vh = bottom - top;
        if (vw < 16) vw = 16;
        if (vh < 16) vh = 16;
        /* স্ক্রলবার দরকার? */
        if (DH * zoom / 100 + 2 * MARGIN_Y > vh - (show_rulers ? RUL : 0)) vsb = 1;
        if (DW * zoom / 100 + 2 * MARGIN_X > vw - (show_rulers ? RUL : 0) - (vsb ? 12 : 0)) hsb = 1;
        view_x = vx + (show_rulers ? RUL : 0);
        view_y = vy + (show_rulers ? RUL : 0);
        view_w = vw - (show_rulers ? RUL : 0) - (vsb ? 12 : 0);
        view_h = vh - (show_rulers ? RUL : 0) - (hsb ? 12 : 0);
        if (view_w < 8) view_w = 8;
        if (view_h < 8) view_h = 8;
        {
            int cvw = (view_w - 2 * MARGIN_X) * 100 / zoom, cvh = (view_h - 2 * MARGIN_Y) * 100 / zoom;
            if (scroll_x > DW - cvw) scroll_x = DW - cvw > 0 ? DW - cvw : 0;
            if (scroll_y > DH - cvh) scroll_y = DH - cvh > 0 ? DH - cvh : 0;
            if (scroll_x < 0) scroll_x = 0;
            if (scroll_y < 0) scroll_y = 0;
        }
        org_x = view_x + MARGIN_X;
        org_y = view_y + MARGIN_Y;
        /* ধাপ ১৪: উইন্ডো বড় হলে কাগজও বড় (সাদা দিয়ে)।
         * ধাপ ৩৮ঞ: ইউজারের কথায় বন্ধ — maximize করলে পুরো জানালা সাদা কাগজ হয়ে যেত; কাগজের মাপ এখন শুধু
         * শুরুর মাপ বা ইউজার যা দেয় (Image > Canvas size / Resize) */
        if (0 && ui.resized && !canvas_fixed && nl == 1 && !drag && !shp_on && !sel_on) {
            int nw = view_w - 2 * MARGIN_X, nh = view_h - 2 * MARGIN_Y;
            if (nw > DW || nh > DH) doc_resize(nw > DW ? nw : DW, nh > DH ? nh : DH, 0, 0);
            canvas_fixed = 0;
        }
        cx = img_x(ui.mx);
        cy = img_y(ui.my);

        if (ui.closing) {
            commit_sel();
            if (may_discard()) running = 0;
            ui.closing = 0;
        }

        /* ----- Full screen: শুধু ছবি; যেকোনো কী/ক্লিকে ফেরা ----- */
        if (full_screen) {
            int zx, zy, z, ox, oy;
            compose();
            gfx_clear(S, GFX_RGB(0, 0, 0));
            zx = W * 100 / DW; zy = H * 100 / DH; z = zx < zy ? zx : zy;
            if (z > 100) z = 100;
            if (z < 1) z = 1;
            ox = (W - DW * z / 100) / 2; oy = (H - DH * z / 100) / 2;
            {
                int y, x;
                for (y = 0; y < DH * z / 100 && oy + y < H; y++)
                    for (x = 0; x < DW * z / 100 && ox + x < W; x++)
                        S->px[(size_t)(oy + y) * S->stride + ox + x] = comp->px[(size_t)(y * 100 / z) * comp->stride + x * 100 / z];
            }
            if (ui.key || ui.pressed || ui.rpressed) { full_screen = 0; ui.key = 0; ui.pressed = 0; ui.rpressed = 0; }
            if (!gfx_windowed()) gfx_cursor_draw(S, ui.mx, ui.my);
            if (!running) ui_quit(&ui);
            continue;
        }

        /* ----- ঝুলন্ত প্যানেল: ভেতরের ক্লিক শুধু প্যানেলের, বাইরের ক্লিক বন্ধ করে ----- */
        fly_click = 0;
        if (fly != FLY_NONE && (ui.pressed || ui.rpressed)) {
            if (in_rect(fly_x, fly_y, fly_w, fly_h)) { fly_click = ui.pressed ? 1 : 2; ui.pressed = 0; ui.rpressed = 0; }
            else { fly = FLY_NONE; ui.pressed = 0; ui.rpressed = 0; }
        }
        if (fly != FLY_NONE && ui.key == GFX_KEY_ESC) { fly = FLY_NONE; ui.key = 0; }

        /* ----- লেখা টুলে কী (মেনুর পরে, অন্য সবকিছুর আগে) ----- */
        if (text_on && ui.key && !ctrl) {
            size_t n = strlen(text_buf);
            if (ui.key == GFX_KEY_ENTER || ui.key == '\n') { if (n < sizeof(text_buf) - 1) { text_buf[n] = '\n'; text_buf[n + 1] = '\0'; } }
            else if (ui.key == GFX_KEY_ESC) { text_on = 0; text_buf[0] = '\0'; }
            else if (ui.key == GFX_KEY_BACKSPACE) { if (n) text_buf[n - 1] = '\0'; }
            else if (ui.key >= 32 && ui.key < 127 && n < sizeof(text_buf) - 1) { text_buf[n] = (char)ui.key; text_buf[n + 1] = '\0'; }
            ui.key = 0;
        }

        /* ----- শর্টকাট (মেনুর কাজ) ----- */
        if (ui.key) {
            for (i = 0; i < (int)(sizeof(shortcuts) / sizeof(shortcuts[0])); i++)
                if (ui_shortcut_key(shortcuts[i].sc) == ui.key) {
                    int a = shortcuts[i].id;
                    if (a == M_QUIT && ui.key == 17) { ui.key = 0; do_action(a); break; }
                    ui.key = 0;
                    do_action(a);
                    break;
                }
        }

        /* ----- কীবোর্ড (আগের সব কী + নতুন) ----- */
        k = ui.key;
        if (k) {
            if (pl_on && (k == GFX_KEY_ENTER || k == '\n')) poly_finish();
            else if (pl_on && k == GFX_KEY_ESC) { pl_on = 0; shape_cancel(); mask_clear(); stroke_flush(); base = NULL; }
            else if (shp_on && (k == GFX_KEY_ENTER || k == '\n' || k == GFX_KEY_ESC)) shape_commit();
            else if (shp_on && k == GFX_KEY_DELETE) shape_cancel();
            else if (sel_on && (k == GFX_KEY_ESC || k == GFX_KEY_ENTER || k == '\n')) commit_sel();   /* ২৮ঙ: বাছাই বসানো */
            else if (sel_on && k == GFX_KEY_DELETE) delete_sel();
            else if (ctrl && k == GFX_KEY_PAGE_UP) zoom_step(1, -1, -1);
            else if (ctrl && k == GFX_KEY_PAGE_DOWN) zoom_step(-1, -1, -1);
            else if (ctrl && k == '0') set_zoom(100, -1, -1);
            else if (k == 'q' || k == GFX_KEY_ESC || k == 17) { if (may_discard()) running = 0; }
            else if (k >= '1' && k <= '9') { color = palette[k - '1']; if (shp_on) shape_render(); }
            else if (k == '[') { int *sz = &brush; *sz = *sz > 1 ? *sz - 1 : 1; if (shp_on) shape_render(); }
            else if (k == ']') { int *sz = &brush; *sz = *sz < 100 ? *sz + 1 : 100; if (shp_on) shape_render(); }
            else if (k == 'f') set_tool(tool == T_FILL ? prev_tool : T_FILL);
            else if (k == 'c') clear_picture();
            else if (k == 's') save(0);
            else if (k == 'S') save(1);            /* ধাপ ১৪খ: অন্য নামে */
            else if (k == 'o') open_picture();
            else if (k == 'p') set_tool(T_PENCIL);
            else if (k == 'b') { brush_type = BR_BRUSH; set_tool(T_BRUSH); }
            else if (k == 'e') set_tool(T_ERASER);
            else if (k == 'i') set_tool(T_PICK);
            else if (k == 'l') { shape_commit(); shape_type = SH_LINE; set_tool(T_SHAPE); }
            else if (k == 'r') { shape_commit(); shape_type = SH_RECT; set_tool(T_SHAPE); }
            else if (k == 'g') { shape_commit(); shape_type = SH_OVAL; set_tool(T_SHAPE); }
            else if (k == 't') set_tool(T_TEXT);
            else if (k == 'k') set_tool(T_SELECT);                     /* ২৮ঙ */
            else if (k == 'a') { brush_type = BR_AIR; set_tool(T_BRUSH); }
            else if (k == 'z') set_tool(T_MAGNIFY);
            else if (k == GFX_KEY_LEFT) scroll_x = scroll_x > 40 ? scroll_x - 40 : 0;
            else if (k == GFX_KEY_RIGHT) scroll_x += 40;
            else if (k == GFX_KEY_UP) scroll_y = scroll_y > 40 ? scroll_y - 40 : 0;
            else if (k == GFX_KEY_DOWN) scroll_y += 40;
        }
        /* চাকা: Ctrl = Zoom (মাউসের জায়গা স্থির), বাঁয়ের স্লাইডারের ওপরে = মাপ, ছবির ওপরে = সরানো (Shift = পাশে) */
        over = in_rect(view_x, view_y, view_w, view_h) && fly == FLY_NONE;
        if (ui.wheel && ctrl && over) {
            zoom_step(ui.wheel < 0 ? 1 : -1, ui.mx - org_x, ui.my - org_y);
        } else if (ui.wheel && sliders && in_rect(0, top, SLD_W, bottom - top)) {
            int *sz = in_rect(56, top, 56, bottom - top) ? &topa[tool] : &brush;
            *sz -= ui.wheel;
            if (*sz < 1) *sz = 1;
            if (*sz > 100) *sz = 100;
            if (shp_on) shape_render();
        } else if (ui.wheel && over) {
            if (shift) scroll_x += ui.wheel * 40 * 100 / zoom; else scroll_y += ui.wheel * 40 * 100 / zoom;
            if (scroll_x < 0) scroll_x = 0;
            if (scroll_y < 0) scroll_y = 0;
        }

        /* ----- লেখার টুলবার (লেখার বাক্সের ওপরে) ----- */
        if (text_on) {
            int bw, bh;
            text_extent(&bw, &bh);
            tb_w = 392; tb_h = 38;
            tb_x = scr_x((float)text_x);
            tb_y = scr_y((float)text_y) - tb_h - 10;
            if (tb_y < view_y + 4) tb_y = scr_y((float)(text_y + bh)) + 10;
            if (tb_x + tb_w > view_x + view_w) tb_x = view_x + view_w - tb_w;
            if (tb_x < view_x) tb_x = view_x;
        }
        if (tb_w && in_rect(tb_x, tb_y, tb_w, tb_h)) over = 0;

        /* ======================= ছবির ওপরে মাউস ======================= */
        if ((ui.pressed || ui.rpressed) && fly == FLY_NONE && !fly_click) {
            int right_b = ui.rpressed && !ui.pressed, hit = -1;
            /* স্ক্রলবার */
            if (ui.pressed && vsb && in_rect(vx + vw - 12, vy, 12, vh - (hsb ? 12 : 0))) sb_drag = 1;
            else if (ui.pressed && hsb && in_rect(vx, vy + vh - 12, vw - (vsb ? 12 : 0), 12)) sb_drag = 2;
            /* কাগজের হাতল */
            else if (ui.pressed && !shp_on && !sel_on && !text_on && !pl_on && in_rect(vx, vy, vw, vh)) {
                /* হাতল শুধু দেখার জায়গার ভেতরে (Layers প্যানেলের নিচে ঢাকা হাতল নয়) */
                for (i = 0; i < 8; i++) {
                    int hx, hy;
                    cv_handle_pos(i, &hx, &hy);
                    if (abs(ui.mx - hx) <= 6 && abs(ui.my - hy) <= 6 && hx >= view_x - 6 && hx < view_x + view_w + 6 && hy >= view_y - 6 && hy < view_y + view_h + 6) hit = i;
                }
                if (hit >= 0) { cv_drag = 1 + hit; cv_nw = DW; cv_nh = DH; cv_ox = cv_oy = 0; }
            }
            if (sb_drag) {
                sb_off = sb_drag == 1 ? ui.my : ui.mx;
            } else if (cv_drag) {
                /* কিছু না — টানা নিচে */
            } else if (over && tool == T_FILL) {
                fill_at(cx, cy, right_b ? color2 : color);
            } else if (over && tool == T_PICK) {
                uint32_t p = pick_at(cx, cy);
                if (right_b) color2 = p; else color = p;
                set_tool(prev_tool);
            } else if (over && tool == T_TEXT) {
                int bw, bh;
                text_extent(&bw, &bh);
                if (!(text_on && cx >= text_x && cx < text_x + bw && cy >= text_y && cy < text_y + bh)) {
                    commit_text();
                    text_on = 1;
                    text_x = cx;
                    text_y = cy;
                    text_buf[0] = '\0';
                    snprintf(status, sizeof(status), "type the text (Enter = new line), click outside to place it, Esc cancels");
                }
            } else if (over && tool == T_MAGNIFY) {                  /* ২৮ঙ */
                zoom_step(right_b ? -1 : 1, ui.mx - org_x, ui.my - org_y);
            } else if (over && tool == T_SELECT && !right_b) {       /* ২৮ঙ */
                int inside = sel_on && cx >= sel_x && cx < sel_x + sel_w && cy >= sel_y && cy < sel_y + sel_h;
                if (inside && sel_float && sel_img && !(sel_img->px[(size_t)(cy - sel_y) * sel_img->stride + (cx - sel_x)] >> 24)) inside = 0;
                if (inside && !sel_float && sel_mask && !sel_mask[(size_t)(cy - sel_y) * sel_w + (cx - sel_x)]) inside = 0;
                if (inside) {
                    if (sel_float && ctrl) { stamp(canvas, sel_img, sel_x, sel_y, sel_transparent, color2); dirty = 1; }   /* কপি রেখে যাওয়া */
                    else if (!sel_float) lift_sel(ctrl);
                    sel_drag = 2;
                    sel_ox = cx - sel_x;
                    sel_oy = cy - sel_y;
                } else {
                    commit_sel();
                    sel_on = 1;
                    if (sel_free) { sel_drag = 3; fr_n = 0; fr_x[fr_n] = cx; fr_y[fr_n++] = cy; sel_w = sel_h = 0; }
                    else { sel_drag = 1; sel_x = cx; sel_y = cy; sel_w = 0; sel_h = 0; sx0 = cx; sy0 = cy; }
                }
            } else if (over && tool == T_SHAPE) {
                int h = shp_on ? shp_handle_at(ui.mx, ui.my) : -1;
                float l = shp_x0 < shp_x1 ? shp_x0 : shp_x1, r = shp_x0 < shp_x1 ? shp_x1 : shp_x0;
                float t = shp_y0 < shp_y1 ? shp_y0 : shp_y1, b = shp_y0 < shp_y1 ? shp_y1 : shp_y0;
                if (pl_on) {
                    if (ui.dclick || (pl_n >= 3 && abs(scr_x(pl_x[0]) - ui.mx) <= 6 && abs(scr_y(pl_y[0]) - ui.my) <= 6)) poly_finish();
                    else if (pl_n < 64) { pl_x[pl_n] = (float)cx; pl_y[pl_n] = (float)cy; pl_n++; poly_click_pending = 1; }
                } else if (crv_stage && shp_on && shp_type == SH_CURVE) {
                    shp_drag = 1;                                    /* নিয়ন্ত্রণ বিন্দু টানা */
                    crv_x[crv_stage] = (float)cx; crv_y[crv_stage] = (float)cy;
                    shape_render();
                } else if (shp_on && h >= 0 && !right_b) {
                    shp_drag = 3 + h;
                    sh_bx0 = shp_x0; sh_by0 = shp_y0; sh_bx1 = shp_x1; sh_by1 = shp_y1;
                } else if (shp_on && !right_b && shp_type != SH_LINE && cx >= l && cx <= r && cy >= t && cy <= b) {
                    shp_drag = 2;
                    sh_ox = cx - shp_x0; sh_oy = cy - shp_y0;
                } else {
                    shape_commit();
                    if (stroke_begin(right_b ? color2 : color, topa[T_SHAPE], 0, color2) == 0) {
                        shp_swap = right_b;
                        shp_type = shape_type;
                        if (shape_type == SH_POLYGON) {
                            pl_on = 1; pl_n = 1; pl_x[0] = (float)cx; pl_y[0] = (float)cy;
                            poly_click_pending = 1;
                        } else {
                            shp_on = 1;
                            shp_x0 = shp_x1 = (float)cx;
                            shp_y0 = shp_y1 = (float)cy;
                            crv_stage = 0;
                            crv_x[0] = crv_x[1] = crv_x[2] = crv_x[3] = (float)cx;
                            crv_y[0] = crv_y[1] = crv_y[2] = crv_y[3] = (float)cy;
                            shp_drag = 1;
                            shape_render();
                        }
                    }
                }
            } else if (over && (tool == T_PENCIL || tool == T_BRUSH || tool == T_ERASER)) {
                uint32_t c = right_b ? color2 : color;
                if (stroke_begin(tool == T_ERASER ? color2 : c, tool == T_ERASER ? 100 : topa[tool], tool == T_ERASER, color2) == 0) {
                    drag = right_b ? GFX_BUTTON_RIGHT : GFX_BUTTON_LEFT;
                    lx = cx;
                    ly = cy;
                    if (tool == T_BRUSH && brush_type == BR_AIR) airbrush_spray(cx, cy, tsize[T_BRUSH]);
                    else stroke_seg(tool, brush_type, (float)cx, (float)cy, (float)cx, (float)cy, tsize[tool]);
                    stroke_flush();
                }
            }
        } else if (sb_drag && (ui.buttons & GFX_BUTTON_LEFT)) {          /* স্ক্রলবার টানা */
            int d = (sb_drag == 1 ? ui.my : ui.mx) - sb_off;
            if (sb_drag == 1) scroll_y += d * (DH + 2 * MARGIN_Y) / (vh > 1 ? vh : 1);
            else scroll_x += d * (DW + 2 * MARGIN_X) / (vw > 1 ? vw : 1);
            if (scroll_x < 0) scroll_x = 0;
            if (scroll_y < 0) scroll_y = 0;
            sb_off = sb_drag == 1 ? ui.my : ui.mx;
        } else if (sb_drag) {
            sb_drag = 0;
        } else if (cv_drag && (ui.buttons & GFX_BUTTON_LEFT)) {          /* কাগজের মাপ টানা */
            int k8 = cv_drag - 1, mxi = img_x(ui.mx), myi = img_y(ui.my);
            static const int fx[8] = { 0, 1, 2, 2, 2, 1, 0, 0 }, fy[8] = { 0, 0, 0, 1, 2, 2, 2, 1 };
            cv_nw = DW; cv_nh = DH; cv_ox = cv_oy = 0;
            if (fx[k8] == 2) cv_nw = mxi < 1 ? 1 : mxi;
            if (fy[k8] == 2) cv_nh = myi < 1 ? 1 : myi;
            if (fx[k8] == 0) { cv_ox = -mxi; cv_nw = DW - mxi; if (cv_nw < 1) { cv_nw = 1; cv_ox = 1 - DW; } }
            if (fy[k8] == 0) { cv_oy = -myi; cv_nh = DH - myi; if (cv_nh < 1) { cv_nh = 1; cv_oy = 1 - DH; } }
            if (cv_nw > 8192) cv_nw = 8192;
            if (cv_nh > 8192) cv_nh = 8192;
            snprintf(status, sizeof(status), "canvas %d x %d", cv_nw, cv_nh);
        } else if (cv_drag) {
            if (cv_nw != DW || cv_nh != DH) {
                push_undo_doc();
                doc_resize(cv_nw, cv_nh, cv_ox, cv_oy);
                snprintf(status, sizeof(status), "canvas %dx%d", DW, DH);
            }
            cv_drag = 0;
        } else if (sel_drag && (ui.buttons & GFX_BUTTON_LEFT)) {      /* ২৮ঙ: বাছাই টানা/সরানো */
            if (sel_drag == 1) {
                int ex = cx < 0 ? 0 : cx > DW ? DW : cx, ey = cy < 0 ? 0 : cy > DH ? DH : cy;
                sel_x = sx0 < ex ? sx0 : ex;
                sel_y = sy0 < ey ? sy0 : ey;
                sel_w = abs(ex - sx0);
                sel_h = abs(ey - sy0);
            } else if (sel_drag == 3) {
                if (fr_n < 4096 && (cx != fr_x[fr_n - 1] || cy != fr_y[fr_n - 1])) { fr_x[fr_n] = cx; fr_y[fr_n++] = cy; }
            } else {
                comp_mark(sel_x, sel_y, sel_w, sel_h);
                sel_x = cx - sel_ox;
                sel_y = cy - sel_oy;
                dirty = 1;
            }
        } else if (sel_drag) {
            if (sel_drag == 1) {
                clamp_sel();
                if (sel_on) snprintf(status, sizeof(status), "selected %dx%d - drag inside to move, Ctrl+drag copies", sel_w, sel_h);
            } else if (sel_drag == 3) {
                free_sel_finish();
                if (sel_on) snprintf(status, sizeof(status), "free-form selection %dx%d - drag inside to move", sel_w, sel_h);
            }
            sel_drag = 0;
        } else if (shp_drag && (ui.buttons & GFX_BUTTON_LEFT || ui.buttons & GFX_BUTTON_RIGHT)) {   /* আকার টানা */
            if (shp_drag == 1 && crv_stage) {
                crv_x[crv_stage] = (float)cx; crv_y[crv_stage] = (float)cy;
            } else if (shp_drag == 1) {
                float ex2 = (float)cx, ey2 = (float)cy;
                if (shift) {                                         /* ২৮ঙ: Shift = বর্গ/বৃত্ত/৪৫° */
                    float dx = cx - shp_x0, dy = cy - shp_y0, m = fabsf(dx) > fabsf(dy) ? fabsf(dx) : fabsf(dy);
                    if (shp_type == SH_LINE || shp_type == SH_CURVE) {
                        if (fabsf(dx) > 2 * fabsf(dy)) ey2 = shp_y0;
                        else if (fabsf(dy) > 2 * fabsf(dx)) ex2 = shp_x0;
                        else { ex2 = shp_x0 + (dx < 0 ? -m : m); ey2 = shp_y0 + (dy < 0 ? -m : m); }
                    } else { ex2 = shp_x0 + (dx < 0 ? -m : m); ey2 = shp_y0 + (dy < 0 ? -m : m); }
                }
                shp_x1 = ex2; shp_y1 = ey2;
                if (shp_type == SH_CURVE) {
                    crv_x[3] = ex2; crv_y[3] = ey2;
                    crv_x[1] = shp_x0 + (ex2 - shp_x0) / 3; crv_y[1] = shp_y0 + (ey2 - shp_y0) / 3;
                    crv_x[2] = shp_x0 + 2 * (ex2 - shp_x0) / 3; crv_y[2] = shp_y0 + 2 * (ey2 - shp_y0) / 3;
                }
            } else if (shp_drag == 2) {
                float w = shp_x1 - shp_x0, h = shp_y1 - shp_y0;
                shp_x0 = cx - sh_ox; shp_y0 = cy - sh_oy;
                shp_x1 = shp_x0 + w; shp_y1 = shp_y0 + h;
            } else {
                int hk = shp_drag - 3;
                if (shp_type == SH_LINE) { if (hk) { shp_x1 = (float)cx; shp_y1 = (float)cy; } else { shp_x0 = (float)cx; shp_y0 = (float)cy; } }
                else {
                    /* বাক্স l,t,r,b ধরে কিনারা সরানো */
                    float l = sh_bx0 < sh_bx1 ? sh_bx0 : sh_bx1, r = sh_bx0 < sh_bx1 ? sh_bx1 : sh_bx0;
                    float t = sh_by0 < sh_by1 ? sh_by0 : sh_by1, b = sh_by0 < sh_by1 ? sh_by1 : sh_by0;
                    if (hk == 0 || hk == 6 || hk == 7) l = (float)cx;
                    if (hk == 2 || hk == 3 || hk == 4) r = (float)cx;
                    if (hk == 0 || hk == 1 || hk == 2) t = (float)cy;
                    if (hk == 4 || hk == 5 || hk == 6) b = (float)cy;
                    shp_x0 = l; shp_y0 = t; shp_x1 = r; shp_y1 = b;
                }
            }
            shape_render();
        } else if (shp_drag) {
            if (shp_type == SH_CURVE) {
                if (crv_stage == 0) {
                    crv_stage = 1;
                    snprintf(status, sizeof(status), "curve: drag to bend it (two times)");
                } else if (crv_stage == 1) crv_stage = 2;
                else shape_commit();
            } else if (shp_drag == 1) {
                if (fabsf(shp_x1 - shp_x0) < 1 && fabsf(shp_y1 - shp_y0) < 1) shape_cancel();
                else snprintf(status, sizeof(status), "%s - drag the handles or move it, click outside to place it", shape_names[shp_type]);
            }
            shp_drag = 0;
        } else if (pl_on && (ui.buttons & GFX_BUTTON_LEFT || ui.buttons & GFX_BUTTON_RIGHT) && poly_click_pending) {
            poly_preview(cx, cy);                                  /* প্রথম রেখা টানা */
        } else if (pl_on) {
            if (poly_click_pending && pl_n == 1 && (abs((int)pl_x[0] - cx) > 2 || abs((int)pl_y[0] - cy) > 2)) { pl_x[pl_n] = (float)cx; pl_y[pl_n] = (float)cy; pl_n++; }
            poly_click_pending = 0;
            poly_preview(cx, cy);                                  /* মাউসের দিকে রেখা */
        } else if (drag && (ui.buttons & drag)) {               /* টানা চলছে */
            if (tool == T_BRUSH && brush_type == BR_AIR) {
                airbrush_spray(cx, cy, tsize[T_BRUSH]);
                ui.tick_ms = 30;
            } else if (cx != lx || cy != ly) {
                stroke_seg(tool, brush_type, (float)lx, (float)ly, (float)cx, (float)cy, tsize[tool]);
            }
            stroke_flush();
            lx = cx;
            ly = cy;
        } else if (drag) {                                      /* ছাড়া হলো */
            stroke_end();
            if (tool == T_BRUSH && brush_type == BR_AIR) ui.tick_ms = 0;
            drag = 0;
        }

        /* ======================= আঁকা ======================= */
        compose();
        gfx_fill_rect(S, 0, top, W, bottom - top, K.work);
        gfx_set_clip(S, view_x, view_y, view_w, view_h);
        {                                                       /* কাগজের ছায়া আর ছবি */
            int px0 = scr_x(0), py0 = scr_y(0), pw = DW * zoom / 100, ph = DH * zoom / 100;
            gfx_fill_rect_alpha(S, px0 + 2, py0 + 2, pw + 1, ph + 1, K.shadow);
            if (zoom == 100) gfx_blit(S, org_x, org_y, comp, scroll_x, scroll_y, DW - scroll_x, DH - scroll_y);
            else blit_zoomed(S, view_x, view_y, view_w, view_h, comp, 0, 0, 0, 0);
        }
        if (sel_float && sel_img) blit_zoomed(S, view_x, view_y, view_w, view_h, sel_img, sel_x, sel_y, sel_transparent, color2);
        if (show_grid && zoom >= 400) {
            int step = zoom / 100, gx, gy, ew = (DW - scroll_x) * zoom / 100, eh = (DH - scroll_y) * zoom / 100;
            if (ew > view_w) ew = view_w;
            if (eh > view_h) eh = view_h;
            for (gx = 0; gx <= ew; gx += step) gfx_fill_rect_alpha(S, org_x + gx, org_y, 1, eh, 0x50808080u);
            for (gy = 0; gy <= eh; gy += step) gfx_fill_rect_alpha(S, org_x, org_y + gy, ew, 1, 0x50808080u);
        }
        if (sel_on && sel_drag == 3 && fr_n > 1) {               /* মুক্ত-হাতে বাছাইয়ের পথ */
            for (i = 1; i < fr_n; i++) gfx_line(S, scr_x(fr_x[i - 1] + 0.5f), scr_y(fr_y[i - 1] + 0.5f), scr_x(fr_x[i] + 0.5f), scr_y(fr_y[i] + 0.5f), (i / 3) % 2 ? GFX_WHITE : GFX_RGB(0, 0, 0));
        } else if (sel_on && sel_w > 0 && sel_h > 0)
            dashed_rect(S, scr_x((float)sel_x) - 1, scr_y((float)sel_y) - 1, sel_w * zoom / 100 + 2, sel_h * zoom / 100 + 2);
        if (shp_on && !crv_stage && shp_type != SH_CURVE) {      /* আকারের বাক্স আর হাতল */
            int n = shp_type == SH_LINE ? 2 : 8, hx, hy;
            if (shp_type != SH_LINE) {
                float l = shp_x0 < shp_x1 ? shp_x0 : shp_x1, r = (shp_x0 < shp_x1 ? shp_x1 : shp_x0) + 1;
                float t = shp_y0 < shp_y1 ? shp_y0 : shp_y1, b = (shp_y0 < shp_y1 ? shp_y1 : shp_y0) + 1;
                dashed_rect(S, scr_x(l), scr_y(t), (int)((r - l) * zoom / 100) + 1, (int)((b - t) * zoom / 100) + 1);
            }
            for (i = 0; i < n; i++) {
                shp_handle_pos(i, &hx, &hy);
                aa_disc(hx + 0.5f, hy + 0.5f, 4.5f, GFX_WHITE);
                aa_ring(hx + 0.5f, hy + 0.5f, 4.5f, 1.2f, K.acc);
            }
        }
        if (text_on) {                                          /* লেখার প্রিভিউ + কার্সর */
            int mw, mh, ex = scr_x((float)text_x), ey = scr_y((float)text_y), bw, bh, x, y;
            gfx_surface *t = text_mask(zoom / 100.0f, &mw, &mh);
            text_extent(&bw, &bh);
            if (text_bg) gfx_fill_rect(S, ex, ey, bw * zoom / 100, bh * zoom / 100, color2);
            if (t) {
                for (y = 0; y < mh; y++)
                    for (x = 0; x < mw; x++) {
                        int v = (int)((t->px[(size_t)y * t->stride + x] >> 8) & 255) * topa[T_TEXT] / 100;
                        if (v) gfx_blend_pixel(S, ex - 2 + x, ey - 2 + y, (color & 0xFFFFFFu) | (uint32_t)v << 24);
                    }
                gfx_surface_free(t);
            }
            {                                                   /* শেষ লাইনের শেষে কার্সর */
                const char *last = strrchr(text_buf, '\n');
                int lines = 0, cxp;
                const char *q;
                for (q = text_buf; *q; q++) if (*q == '\n') lines++;
                last = last ? last + 1 : text_buf;
                cxp = font ? gfx_ttf_width(font, text_size * zoom / 100.0f, last) : (int)strlen(last) * 8;
                if (ui.blink) gfx_vline(S, ex + cxp + 1, ey + lines * text_size * 6 / 5 * zoom / 100, text_size * zoom / 100 + 2, K.acc);
            }
            dashed_rect(S, ex - 4, ey - 4, bw * zoom / 100 + 8, bh * zoom / 100 + 8);
            ui.tick_ms = 500;
        } else if (!(drag && tool == T_BRUSH && brush_type == BR_AIR)) ui.tick_ms = 0;
        if (!shp_on && !sel_on && !text_on && !pl_on) {         /* কাগজের হাতল */
            for (i = 0; i < 8; i++) {
                int hx, hy;
                cv_handle_pos(i, &hx, &hy);
                gfx_fill_rect(S, hx - 3, hy - 3, 7, 7, K.dark ? K.card : GFX_WHITE);
                gfx_rect(S, hx - 3, hy - 3, 7, 7, K.handle);
            }
        }
        if (cv_drag) {                                          /* নতুন মাপের দাগ */
            int ax = scr_x((float)-cv_ox), ay = scr_y((float)-cv_oy);
            dashed_rect(S, ax, ay, cv_nw * zoom / 100, cv_nh * zoom / 100);
        }
        if (over && (tool == T_BRUSH || tool == T_ERASER || tool == T_PENCIL) && !drag && tsize[tool] * zoom / 100 >= 4) {
            int r = tsize[tool] * zoom / 200;                   /* তুলির মাপের বৃত্ত (মাউসের চারপাশে) */
            aa_ring(ui.mx + 0.5f, ui.my + 0.5f, (float)r, 1.0f, 0x90808080u);
        }
        gfx_reset_clip(S);
        if (show_rulers) draw_rulers(vx, vy, vw - (vsb ? 12 : 0), vh - (hsb ? 12 : 0));
        if (vsb) {                                              /* স্ক্রলবার (সরু, গোল) */
            int total = DH * zoom / 100 + 2 * MARGIN_Y, th = (vh - 12) * view_h / (total > 1 ? total : 1), ty;
            if (th < 24) th = 24;
            ty = vy + scroll_y * zoom / 100 * (vh - 12 - th) / (total - view_h > 1 ? total - view_h : 1);
            aa_rrect(vx + vw - 9, ty, 6, th, 3, K.dark ? mix(K.work, GFX_WHITE, 90) : GFX_RGB(140, 140, 140));
        }
        if (hsb) {
            int total = DW * zoom / 100 + 2 * MARGIN_X, tw = (vw - 12) * view_w / (total > 1 ? total : 1), tx;
            if (tw < 24) tw = 24;
            tx = vx + scroll_x * zoom / 100 * (vw - 12 - tw) / (total - view_w > 1 ? total - view_w : 1);
            aa_rrect(tx, vy + vh - 9, tw, 6, 3, K.dark ? mix(K.work, GFX_WHITE, 90) : GFX_RGB(140, 140, 140));
        }
        /* বাঁয়ের স্লাইডার */
        if (!(ui.buttons & GFX_BUTTON_LEFT)) sld_drag = 0;
        if (sliders) {
            int sh = bottom - top - 60 > 380 ? 380 : bottom - top - 60;
            int sy = top + (bottom - top - sh) / 2;
            if (sh > 120) {
                if (tool != T_FILL && tool != T_TEXT) vslider(12, sy, sh, IC_SIZE, &tsize[tool], 1, 100, 1, "Size");
                if (tool != T_ERASER) vslider(60, sy, sh, IC_OPACITY, &topa[tool], 1, 100, 2, "Opacity");
            }
        }
        /* লেখার টুলবার */
        if (text_on && tb_w) {
            int bx = tb_x + 6, byy = tb_y + 5;
            char sb[16];
            aa_rrect(tb_x + 2, tb_y + 3, tb_w, tb_h, 8, 0x30000000u);
            card(tb_x, tb_y, tb_w, tb_h, 7, K.dark ? K.card : GFX_WHITE, K.line);
            if (flat_btn(bx, byy, 150, 28, 0, "Font")) {
                struct ui_menuitem it[24];
                int n, r;
                for (n = 0; n < nfonts; n++) { it[n].label = font_names[n]; it[n].shortcut = NULL; it[n].id = n + 1; }
                r = ui_popup_menu(it, n, bx, byy + 30);
                if (r > 0) font_use(r - 1);
            }
            gfx_set_clip(S, bx, byy, 130, 28);
            text_at(bx + 8, byy + (28 - fh()) / 2, font_names[text_font], K.text);
            gfx_reset_clip(S);
            chevron(bx + 136, byy + 12, K.text);
            bx += 156;
            if (flat_btn(bx, byy, 60, 28, 0, "Size")) {
                struct ui_menuitem it[NTEXTSZ];
                static char lab[NTEXTSZ][8];
                int n, r;
                for (n = 0; n < NTEXTSZ; n++) { snprintf(lab[n], sizeof lab[n], "%d", text_sizes[n]); it[n].label = lab[n]; it[n].shortcut = NULL; it[n].id = n + 1; }
                r = ui_popup_menu(it, n, bx, byy + 30);
                if (r > 0) text_size = text_sizes[r - 1];
            }
            snprintf(sb, sizeof sb, "%d", text_size);
            text_at(bx + 8, byy + (28 - fh()) / 2, sb, K.text);
            chevron(bx + 46, byy + 12, K.text);
            bx += 66;
            if (flat_btn(bx, byy, 28, 28, text_bold, "Bold")) text_bold = !text_bold;
            text_at(bx + 9, byy + (28 - fh()) / 2, "B", K.text); text_at(bx + 10, byy + (28 - fh()) / 2, "B", K.text);
            bx += 30;
            if (flat_btn(bx, byy, 28, 28, text_italic, "Italic")) text_italic = !text_italic;
            aa_seg(bx + 16, byy + 7, bx + 12, byy + 21, 1.4f, K.text);
            bx += 30;
            if (flat_btn(bx, byy, 28, 28, text_under, "Underline")) text_under = !text_under;
            text_at(bx + 9, byy + 4, "U", K.text); gfx_hline(S, bx + 8, byy + 22, 12, K.text);
            bx += 30;
            if (flat_btn(bx, byy, 28, 28, text_strike, "Strikethrough")) text_strike = !text_strike;
            text_at(bx + 9, byy + (28 - fh()) / 2, "S", K.text); gfx_hline(S, bx + 7, byy + 14, 14, K.text);
            bx += 30;
            if (flat_btn(bx, byy, 28, 28, text_bg, "Fill background with colour 2")) text_bg = !text_bg;
            aa_rrect(bx + 6, byy + 7, 16, 14, 2, color2 | 0xFF000000u);
            gfx_rect(S, bx + 6, byy + 7, 16, 14, K.text);
            if (in_rect(tb_x, tb_y, tb_w, tb_h)) { ui.pressed = 0; }
        }
        /* ওপরের অংশ, রিবন, Layers, স্ট্যাটাস */
        draw_cmdbar(W);
        if (ribbon_min) draw_ribbon_min(W);
        else draw_ribbon(W);
        if (show_layers) draw_layers(right, top, LAY_W, bottom - top);
        if (show_status) draw_status(W, H, over, cx, cy);
        if (fly != FLY_NONE) {
            if (fly_click == 1) ui.pressed = 1;
            if (fly_click == 2) ui.rpressed = 1;
            draw_flyout();
        }
        if (!gfx_windowed()) gfx_cursor_draw(S, ui.mx, ui.my);   /* পুরো পর্দায় নিজের মাউস-তীর (আগের মতো) */
        if (pending_menu) run_pending(W);
        if (!running) ui_quit(&ui);
    }
    commit_sel();
    free_stack(undo_st, &undo_n);
    free_stack(redo_st, &redo_n);
    gfx_ttf_free(font);
    {
        int li;
        for (li = 0; li < nl; li++) { gfx_surface_free(L[li].img); gfx_surface_free(L[li].thumb); }
    }
    gfx_surface_free(comp);
    gfx_quit();
    return 0;
}
