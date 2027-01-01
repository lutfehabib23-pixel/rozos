/* rozOS — rozui (ধাপ ১৪, ১৪খ), rozui.h দেখুন */

#include <string.h>
#include <strings.h>                         /* ধাপ ৩৮ড: strcasecmp */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <errno.h>                           /* ধাপ ৩৬ট: Trash */
#include <time.h>
#include "rozglyph.h"                       /* ধাপ ৩৬ঙ: Windows 11-ধাঁচের ডান-ক্লিক মেনু */
#include "rozui.h"
#include "rozbn.h"
#include <rozos.h>                           /* ধাপ ৩৮ড: rozos_diskctl (ডিস্কের মডেল) */
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

/* ধাপ ১৪খ: ব্যবহারকারীর থিম — Ebony, Obsidian, Black, Dark Charcoal, Onyx, Jet Black,
 * White, Grey (আগের ধাপ ১৪ক-এর রং ছিল ওয়ালপেপার থেকে: #282C35 / #0D031B) */
static const struct ui_theme theme_classic = {
    GFX_RGB(11, 18, 21),      /* desktop — Obsidian #0B1215 */
    GFX_RGB(0, 0, 0),         /* panel — Black */
    GFX_RGB(0, 0, 0),         /* taskbar — Black */
    GFX_RGB(128, 128, 128),   /* line — Grey #808080 */
    GFX_RGB(53, 56, 57),      /* face — Onyx #353839 */
    GFX_RGB(68, 72, 73),      /* face_hover */
    GFX_RGB(40, 42, 43),      /* face_down */
    GFX_RGB(128, 128, 128),   /* light — Grey */
    GFX_RGB(82, 86, 87),      /* light2 */
    GFX_RGB(0, 0, 0),         /* dark — Black */
    GFX_RGB(30, 32, 33),      /* dark2 */
    GFX_RGB(255, 255, 255),   /* text — White */
    GFX_RGB(150, 150, 150),   /* text_dim — Grey */
    GFX_RGB(164, 176, 152),   /* accent — হালকা Ebony */
    GFX_RGB(85, 93, 80),      /* title_a1 — Ebony #555D50 */
    GFX_RGB(42, 46, 40),      /* title_a2 — গাঢ় Ebony */
    GFX_RGB(52, 52, 52),      /* title_i1 — Jet Black #343434 */
    GFX_RGB(34, 34, 34),      /* title_i2 */
    GFX_RGB(196, 43, 43),     /* close_hover */
    GFX_RGB(51, 51, 51),      /* window_bg — Dark Charcoal #333333 */
    GFX_RGB(85, 93, 80),      /* select — Ebony */
    GFX_RGB(11, 18, 21),      /* field — Obsidian */
    GFX_RGB(240, 240, 240),   /* field_text */
    GFX_RGB(52, 52, 52),      /* menubar — Jet Black */
    0, 0, "classic",
};

/* ধাপ ৩২গ: Modern — Windows 11-এর গাঢ় (dark) রূপের ধাঁচে: সমতল, সরু রেখা, গোল কোণ, নীল accent।
 * (হালকা রূপ পরের ধাপে — অনেক প্রোগ্রাম সাদা লেখা ধরে নেয়, সেগুলো আগে থিমের রঙে আনতে হবে) */
static const struct ui_theme theme_modern = {
    GFX_RGB(32, 32, 32),      /* desktop */
    GFX_RGB(28, 28, 28),      /* panel */
    GFX_RGB(28, 28, 28),      /* taskbar */
    GFX_RGB(60, 60, 60),      /* line */
    GFX_RGB(55, 55, 55),      /* face — বোতাম */
    GFX_RGB(66, 66, 66),      /* face_hover */
    GFX_RGB(45, 45, 45),      /* face_down */
    GFX_RGB(75, 75, 75),      /* light — সরু ধার */
    GFX_RGB(62, 62, 62),      /* light2 */
    GFX_RGB(24, 24, 24),      /* dark */
    GFX_RGB(36, 36, 36),      /* dark2 */
    GFX_RGB(255, 255, 255),   /* text */
    GFX_RGB(160, 160, 160),   /* text_dim */
    GFX_RGB(76, 194, 255),    /* accent — Win11 dark-এর নীল */
    GFX_RGB(32, 32, 32),      /* title_a1 — সমতল শিরোনাম */
    GFX_RGB(32, 32, 32),      /* title_a2 */
    GFX_RGB(43, 43, 43),      /* title_i1 */
    GFX_RGB(43, 43, 43),      /* title_i2 */
    GFX_RGB(196, 43, 28),     /* close_hover — Win11-এর লাল */
    GFX_RGB(39, 39, 39),      /* window_bg — Mica-র মতো গাঢ় ধূসর */
    GFX_RGB(0, 95, 184),      /* select — নীল */
    GFX_RGB(30, 30, 30),      /* field */
    GFX_RGB(240, 240, 240),   /* field_text */
    GFX_RGB(32, 32, 32),      /* menubar */
    6, 1, "modern",
};

/* ধাপ ৩২ঙ: Modern Light — Windows 11-এর হালকা রূপ: সাদা/হালকা ধূসর, কালো লেখা, নীল নির্বাচন
 * (নির্বাচনের ওপরে সাদা লেখা — তালিকা/মেনুর আগের নিয়মেই মেলে) */
static const struct ui_theme theme_light = {
    GFX_RGB(243, 243, 243),   /* desktop */
    GFX_RGB(238, 238, 238),   /* panel */
    GFX_RGB(238, 238, 238),   /* taskbar */
    GFX_RGB(218, 218, 218),   /* line */
    GFX_RGB(251, 251, 251),   /* face — বোতাম */
    GFX_RGB(240, 240, 240),   /* face_hover */
    GFX_RGB(228, 228, 228),   /* face_down */
    GFX_RGB(200, 200, 200),   /* light — সরু ধার */
    GFX_RGB(222, 222, 222),   /* light2 */
    GFX_RGB(180, 180, 180),   /* dark */
    GFX_RGB(236, 236, 236),   /* dark2 */
    GFX_RGB(26, 26, 26),      /* text */
    GFX_RGB(110, 110, 110),   /* text_dim */
    GFX_RGB(0, 103, 192),     /* accent — Win11 light-এর নীল */
    GFX_RGB(243, 243, 243),   /* title_a1 */
    GFX_RGB(243, 243, 243),   /* title_a2 */
    GFX_RGB(250, 250, 250),   /* title_i1 */
    GFX_RGB(250, 250, 250),   /* title_i2 */
    GFX_RGB(196, 43, 28),     /* close_hover */
    GFX_RGB(249, 249, 249),   /* window_bg */
    GFX_RGB(0, 103, 192),     /* select */
    GFX_RGB(255, 255, 255),   /* field */
    GFX_RGB(26, 26, 26),      /* field_text */
    GFX_RGB(243, 243, 243),   /* menubar */
    6, 1, "light",
};

const struct ui_theme *ui_theme_by_name(const char *name)
{
    if (!name) return NULL;
    if (!strcmp(name, "classic")) return &theme_classic;
    if (!strcmp(name, "modern")) return &theme_modern;
    if (!strcmp(name, "light")) return &theme_light;
    return NULL;
}

static const struct ui_theme *cur_theme;

/* প্রথমবার: ROZ_THEME, তারপর নিজের বা /etc/rozos.conf-এর theme=; না পেলে Classic (আগের মতো) */
static const struct ui_theme *theme_load(void)
{
    const char *e = getenv("ROZ_THEME");
    const struct ui_theme *t = ui_theme_by_name(e);
    if (!t) {
        char v[64] = "", *n;                     /* ধাপ ৪২ত: নিজেরটা আগে, না থাকলে সিস্টেমের */
        if (roz_conf_get("theme", v, sizeof v)) {
            if ((n = strpbrk(v, " \t"))) *n = 0;
            t = ui_theme_by_name(v);
        }
    }
    return t ? t : &theme_classic;
}

const struct ui_theme *ui_theme_get(void)
{
    if (!cur_theme) cur_theme = theme_load();
    return cur_theme;
}

void ui_theme_use(const struct ui_theme *t)
{
    if (t) cur_theme = t;
}

#define dark3d (*ui_theme_get())   /* ধাপ ৩২গ: আগের নাম — এখন চালু থিম */

#define FW 8                     /* ডিফল্ট ফন্টের ঘর */
#define FH 16

void ui_bevel(gfx_surface *s, int x, int y, int w, int h, int raised)
{
    const struct ui_theme *t = &dark3d;
    uint32_t tl = raised ? t->light : t->dark, br = raised ? t->dark : t->light;
    uint32_t tl2 = raised ? t->light2 : t->dark2, br2 = raised ? t->dark2 : t->light2;
    if (w < 2 || h < 2) return;
    if (t->flat) {                               /* ধাপ ৩২গ: Modern — ১-পিক্সেলের সরু রেখা */
        gfx_rect(s, x, y, w, h, raised ? t->light2 : t->line);
        return;
    }
    gfx_hline(s, x, y, w - 1, tl);
    gfx_vline(s, x, y, h - 1, tl);
    gfx_hline(s, x, y + h - 1, w, br);
    gfx_vline(s, x + w - 1, y, h, br);
    if (w > 4 && h > 4) {
        gfx_hline(s, x + 1, y + 1, w - 3, tl2);
        gfx_vline(s, x + 1, y + 1, h - 3, tl2);
        gfx_hline(s, x + 1, y + h - 2, w - 2, br2);
        gfx_vline(s, x + w - 2, y + 1, h - 2, br2);
    }
}

void ui_panel(gfx_surface *s, int x, int y, int w, int h, uint32_t face, int raised)
{
    gfx_fill_rect(s, x, y, w, h, face);
    ui_bevel(s, x, y, w, h, raised);
}

void ui_sunken(gfx_surface *s, int x, int y, int w, int h, uint32_t inside)
{
    gfx_fill_rect(s, x, y, w, h, inside);
    ui_bevel(s, x, y, w, h, 0);
}

void ui_label(gfx_surface *s, int x, int y, const char *text, uint32_t color)
{
    gfx_text(s, NULL, x, y, text, color);
}

void ui_label_center(gfx_surface *s, int x, int y, int w, int h, const char *text, uint32_t color)
{
    int tw = gfx_text_width(NULL, text), th = gfx_font_height(gfx_font_default());
    gfx_text(s, NULL, x + (w - tw) / 2, y + (h - th) / 2, text, color);
}

void ui_button(gfx_surface *s, int x, int y, int w, int h, const char *label, int state)
{
    const struct ui_theme *t = &dark3d;
    uint32_t face = state == UI_DOWN ? t->face_down : state == UI_HOVER ? t->face_hover : t->face;
    int off = state == UI_DOWN ? 1 : 0;
    if (t->flat && t->radius > 0 && w > 2 * t->radius && h > 2 * t->radius) {   /* ধাপ ৩২গ: গোল, সমতল */
        int r = t->radius > 4 ? 4 : t->radius;
        gfx_fill_round_rect(s, x, y, w, h, r, face);
        gfx_round_rect(s, x, y, w, h, r, state == UI_DOWN ? t->line : t->light);
        off = 0;
    } else
    ui_panel(s, x, y, w, h, face, state != UI_DOWN);
    if (label) ui_label_center(s, x + off, y + off, w, h, label,
                               state == UI_DISABLED ? t->text_dim : t->text);
}

void ui_menu_item(gfx_surface *s, int x, int y, int w, int h, const char *label, int selected)
{
    const struct ui_theme *t = &dark3d;
    if (selected) gfx_fill_rect(s, x, y, w, h, t->select);
    gfx_text(s, NULL, x + 8, y + (h - 16) / 2, label, selected ? GFX_WHITE : t->text);
}

void ui_separator(gfx_surface *s, int x, int y, int w)
{
    gfx_hline(s, x, y, w, dark3d.dark);
    gfx_hline(s, x, y + 1, w, dark3d.light2);
}

void ui_icon(gfx_surface *s, int x, int y, char k, uint32_t c)
{
    const struct ui_theme *t = &dark3d;
    switch (k) {
    case 't':                                    /* টার্মিনাল: কালো পর্দা, সবুজ প্রম্পট */
        gfx_fill_rect(s, x, y + 1, 16, 14, GFX_RGB(10, 10, 14));
        gfx_rect(s, x, y + 1, 16, 14, t->light);
        gfx_line(s, x + 3, y + 5, x + 6, y + 8, GFX_RGB(80, 220, 120));
        gfx_line(s, x + 6, y + 8, x + 3, y + 11, GFX_RGB(80, 220, 120));
        gfx_hline(s, x + 8, y + 11, 5, GFX_RGB(200, 200, 200));
        break;
    case 'g':                                    /* গ্রাফিক্স: রঙিন বৃত্ত-ত্রিভুজ */
        gfx_fill_circle(s, x + 6, y + 6, 5, GFX_RGB(240, 180, 40));
        gfx_fill_triangle(s, x + 6, y + 15, x + 11, y + 6, x + 15, y + 15, GFX_RGB(60, 190, 110));
        break;
    case 'f':                                    /* ফোল্ডার */
        gfx_fill_rect(s, x + 1, y + 3, 6, 3, GFX_RGB(230, 180, 70));
        gfx_fill_rect(s, x + 1, y + 5, 14, 9, GFX_RGB(240, 196, 90));
        break;
    case 'e':                                    /* এডিটর: কাগজ আর লাইন */
        gfx_fill_rect(s, x + 2, y + 1, 12, 14, GFX_RGB(235, 235, 240));
        gfx_hline(s, x + 4, y + 4, 8, GFX_RGB(80, 120, 200));
        gfx_hline(s, x + 4, y + 7, 6, GFX_RGB(120, 120, 130));
        gfx_hline(s, x + 4, y + 10, 8, GFX_RGB(120, 120, 130));
        break;
    case 's':                                    /* সিস্টেম: গিয়ারের মতো */
        gfx_fill_circle(s, x + 8, y + 8, 6, c);
        gfx_fill_circle(s, x + 8, y + 8, 2, t->dark);
        break;
    case 'n':                                    /* নেটওয়ার্ক: দুই বাক্স */
        gfx_fill_rect(s, x + 1, y + 2, 6, 5, c);
        gfx_fill_rect(s, x + 9, y + 9, 6, 5, c);
        gfx_line(s, x + 4, y + 7, x + 12, y + 9, c);
        break;
    case 'x':                                    /* বন্ধ */
        gfx_thick_line(s, x + 4, y + 4, x + 11, y + 11, 2, c);
        gfx_thick_line(s, x + 11, y + 4, x + 4, y + 11, 2, c);
        break;
    case '_':
        gfx_fill_rect(s, x + 4, y + 11, 8, 2, c);
        break;
    case 'o':
        gfx_rect(s, x + 3, y + 3, 10, 10, c);
        gfx_hline(s, x + 3, y + 4, 10, c);
        break;
    case 'r':
        gfx_rect(s, x + 5, y + 2, 8, 8, c);
        gfx_fill_rect(s, x + 2, y + 6, 8, 8, dark3d.face);
        gfx_rect(s, x + 2, y + 6, 8, 8, c);
        break;
    /* ধাপ ১৪খ */
    case 'd':                                    /* সাধারণ ফাইল: ভাঁজ করা কোণের কাগজ */
    case 'c':                                    /* C সোর্স: কাগজে নীল "C" */
        gfx_fill_rect(s, x + 3, y + 1, 8, 14, GFX_RGB(230, 230, 232));
        gfx_fill_rect(s, x + 11, y + 5, 3, 10, GFX_RGB(230, 230, 232));
        gfx_fill_triangle(s, x + 11, y + 1, x + 11, y + 5, x + 14, y + 5, GFX_RGB(170, 170, 176));
        if (k == 'c') gfx_text(s, NULL, x + 5, y, "C", GFX_RGB(40, 90, 200));
        else { gfx_hline(s, x + 5, y + 7, 7, GFX_RGB(140, 140, 150)); gfx_hline(s, x + 5, y + 10, 7, GFX_RGB(140, 140, 150)); }
        break;
    case 'i':                                    /* ছবি: ফ্রেমে পাহাড় আর সূর্য */
        gfx_fill_rect(s, x + 1, y + 2, 14, 12, GFX_RGB(70, 120, 180));
        gfx_rect(s, x + 1, y + 2, 14, 12, GFX_RGB(220, 220, 220));
        gfx_fill_circle(s, x + 11, y + 6, 2, GFX_RGB(250, 210, 60));
        gfx_fill_triangle(s, x + 2, y + 13, x + 7, y + 7, x + 12, y + 13, GFX_RGB(60, 160, 80));
        break;
    case 'u':                                    /* ওপরে ↑ */
        gfx_fill_triangle(s, x + 8, y + 2, x + 2, y + 9, x + 14, y + 9, c);
        gfx_fill_rect(s, x + 6, y + 9, 4, 5, c);
        break;
    case 'b':                                    /* পেছনে ← */
        gfx_fill_triangle(s, x + 2, y + 8, x + 9, y + 2, x + 9, y + 14, c);
        gfx_fill_rect(s, x + 9, y + 6, 5, 4, c);
        break;
    case 'h':                                    /* বাড়ি */
        gfx_fill_triangle(s, x + 8, y + 1, x + 1, y + 8, x + 15, y + 8, c);
        gfx_fill_rect(s, x + 3, y + 8, 10, 7, c);
        gfx_fill_rect(s, x + 7, y + 10, 3, 5, t->face);
        break;
    case 'l':                                    /* ধাপ ১৯ছ: লক করা ফোল্ডার — ফোল্ডার + তালা */
        gfx_fill_rect(s, x + 1, y + 3, 6, 3, GFX_RGB(230, 180, 70));
        gfx_fill_rect(s, x + 1, y + 5, 14, 9, GFX_RGB(240, 196, 90));
        /* ধাপ ২৪ক: তালা বড় আর স্পষ্ট — ধূসর-রুপালি কড়া (দুই পিক্সেল), গাঢ় বডি,
         * হালকা কিনারা আর সাদা চাবির ছিদ্র; হলুদ ফোল্ডারের ওপর আলাদা চোখে পড়ে */
        gfx_circle(s, x + 11, y + 6, 3, GFX_RGB(200, 205, 215));
        gfx_circle(s, x + 11, y + 6, 2, GFX_RGB(200, 205, 215));
        gfx_fill_rect(s, x + 6, y + 8, 10, 8, GFX_RGB(200, 205, 215));
        gfx_fill_rect(s, x + 7, y + 9, 8, 6, GFX_RGB(70, 72, 85));
        gfx_fill_rect(s, x + 10, y + 10, 2, 2, GFX_RGB(250, 250, 250));
        gfx_fill_rect(s, x + 10, y + 12, 2, 2, GFX_RGB(250, 250, 250));
        break;
    case 'k':                                    /* নতুন ফোল্ডার: ফোল্ডার + সবুজ যোগ */
        gfx_fill_rect(s, x + 1, y + 3, 6, 3, GFX_RGB(230, 180, 70));
        gfx_fill_rect(s, x + 1, y + 5, 14, 9, GFX_RGB(240, 196, 90));
        gfx_fill_rect(s, x + 9, y + 7, 6, 2, GFX_RGB(40, 150, 60));
        gfx_fill_rect(s, x + 11, y + 5, 2, 6, GFX_RGB(40, 150, 60));
        break;
    case 'm':                                    /* মুছুন: লাল ঝুড়ি */
        gfx_fill_rect(s, x + 3, y + 3, 10, 2, GFX_RGB(210, 70, 70));
        gfx_fill_rect(s, x + 6, y + 1, 4, 2, GFX_RGB(210, 70, 70));
        gfx_fill_rect(s, x + 4, y + 6, 8, 9, GFX_RGB(190, 60, 60));
        gfx_vline(s, x + 6, y + 7, 7, GFX_RGB(240, 150, 150));
        gfx_vline(s, x + 9, y + 7, 7, GFX_RGB(240, 150, 150));
        break;
    case 'v':                                    /* সেভ: ফ্লপি */
        gfx_fill_rect(s, x + 2, y + 2, 12, 12, GFX_RGB(70, 110, 190));
        gfx_fill_rect(s, x + 5, y + 2, 6, 4, GFX_RGB(220, 220, 225));
        gfx_fill_rect(s, x + 4, y + 9, 8, 5, GFX_RGB(235, 235, 240));
        break;
    case 'y':                                    /* চালাও ▶ */
        gfx_fill_triangle(s, x + 4, y + 2, x + 4, y + 14, x + 14, y + 8, GFX_RGB(80, 200, 110));
        break;
    case 'w':                                    /* কম্পাইল: হাতুড়ি-গিয়ার */
        gfx_fill_circle(s, x + 8, y + 8, 6, GFX_RGB(200, 170, 80));
        gfx_fill_circle(s, x + 8, y + 8, 3, t->face);
        gfx_fill_rect(s, x + 7, y + 1, 2, 3, GFX_RGB(200, 170, 80));
        gfx_fill_rect(s, x + 7, y + 12, 2, 3, GFX_RGB(200, 170, 80));
        break;
    default:                                     /* প্রোগ্রাম: ছোট উইন্ডো */
        gfx_fill_rect(s, x + 1, y + 2, 14, 12, t->window_bg);
        gfx_fill_rect(s, x + 1, y + 2, 14, 3, t->title_a1);
        gfx_rect(s, x + 1, y + 2, 14, 12, t->light);
        break;
    }
}

/* ---------- ধাপ ১৪খ: ছবি-আইকন ---------- */
/* ধাপ ৩৬ঞ: cache দরকারমতো বাড়ে (আগে স্থির ৪৮ ঘর — ভরে গেলে প্রতিবার আবার লোড হতো আর ফেরত
 * দেওয়া ছবি কেউ ছাড়ত না: অনেক প্যাকেজের পিসিতে rozwm প্রতি আঁকায় ~১০০ KB বাড়ত)। নাম+মাপের
 * জোড়া সীমিত, তাই মেমোরি একসময় থামে; ফেরত ছবি সবসময় cache-এর — কেউ free করে না। */
#define ICON_CACHE_STEP 64
struct icon_entry { char name[96]; int size; gfx_surface *img; };
static struct icon_entry *icache;
static int icache_n, icache_cap;
static gfx_surface *icon_spare;                  /* cache বাড়ানো না গেলে শেষ ছবিটা এখানে (পরেরবার ছাড়া হয়) */

/* ধাপ ৩৮ট: আইকন ছোট করা — ঘরের সব পিক্সেলের গড় (box filter, alpha-সহ premultiplied)। আগে nearest
 * (প্রতি ঘর থেকে একটা পিক্সেল) — ২৫৬px থেকে ২০/২৪px-এ রেখা ভাঙত, আইকন খসখসে দেখাত। */
static void icon_downscale(gfx_surface *dst, const gfx_surface *src)
{
    int dw = dst->w, dh = dst->h, x, y;
    for (y = 0; y < dh; y++) {
        int y0 = (int)((long)y * src->h / dh), y1 = (int)((long)(y + 1) * src->h / dh);
        if (y1 <= y0) y1 = y0 + 1;
        for (x = 0; x < dw; x++) {
            int x0 = (int)((long)x * src->w / dw), x1 = (int)((long)(x + 1) * src->w / dw), sx, sy;
            unsigned long a = 0, r = 0, g = 0, b = 0, n;
            if (x1 <= x0) x1 = x0 + 1;
            for (sy = y0; sy < y1; sy++) {
                const uint32_t *row = src->px + (size_t)sy * src->stride;
                for (sx = x0; sx < x1; sx++) {
                    uint32_t c = row[sx], ca = GFX_A(c);
                    a += ca;
                    r += ((c >> 16) & 0xFF) * ca;
                    g += ((c >> 8) & 0xFF) * ca;
                    b += (c & 0xFF) * ca;
                }
            }
            n = (unsigned long)(x1 - x0) * (unsigned long)(y1 - y0);
            dst->px[(size_t)y * dst->stride + x] = a ? ((uint32_t)((a + n / 2) / n) << 24) |
                ((uint32_t)((r + a / 2) / a) << 16) | ((uint32_t)((g + a / 2) / a) << 8) | (uint32_t)((b + a / 2) / a) : 0;
        }
    }
}

/* ধাপ ৩৮ন: fit = 1 — ছবির চারপাশের স্বচ্ছ ফাঁকা অংশ (alpha ≤ 32) বাদ দিয়ে আসল আঁকা অংশটাই
 * size×size-এ বসানো (অনুপাত ঠিক রেখে, মাঝখানে)। আইকনের ফাইলে ফাঁক কম-বেশি থাকায় taskbar-এ কোনোটা
 * বড় কোনোটা ছোট দেখাত; এভাবে সবগুলো দেখতে সমান। fit = 0 আগের মতো হুবহু। */
static gfx_surface *icon_try(const char *path, int size, int fit)
{
    gfx_surface *img = gfx_load_image(path), *sc;
    int i, opaque = 0;
    if (!img) return NULL;
    for (i = 0; i < img->w * img->h && !opaque; i++)
        if (GFX_A(img->px[(i / img->w) * img->stride + i % img->w])) opaque = 1;
    if (!opaque) {                               /* BMP-এর মতো alpha ছাড়া ছবি = পুরো অস্বচ্ছ */
        int x, y;
        for (y = 0; y < img->h; y++)
            for (x = 0; x < img->w; x++) img->px[y * img->stride + x] |= 0xFF000000u;
    }
    if (fit) {
        int x, y, x0 = img->w, y0 = img->h, x1 = -1, y1 = -1;
        for (y = 0; y < img->h; y++)
            for (x = 0; x < img->w; x++)
                if (GFX_A(img->px[y * img->stride + x]) > 32) {
                    if (x < x0) x0 = x;
                    if (x > x1) x1 = x;
                    if (y < y0) y0 = y;
                    if (y > y1) y1 = y;
                }
        if (x1 >= x0 && y1 >= y0) {
            int cw = x1 - x0 + 1, ch = y1 - y0 + 1, fw, fh;
            gfx_surface *crop = gfx_surface_new(cw, ch), *part;
            if (cw >= ch) { fw = size; fh = (ch * size + cw / 2) / cw; }
            else { fh = size; fw = (cw * size + ch / 2) / ch; }
            if (fw < 1) fw = 1;
            if (fh < 1) fh = 1;
            part = crop ? gfx_surface_new(fw, fh) : NULL;
            sc = part ? gfx_surface_new(size, size) : NULL;
            if (sc) {
                for (y = 0; y < ch; y++)
                    memcpy(crop->px + (size_t)y * crop->stride, img->px + (size_t)(y0 + y) * img->stride + x0,
                           (size_t)cw * sizeof(uint32_t));
                if (cw > fw || ch > fh) icon_downscale(part, crop);
                else gfx_blit_scaled(part, 0, 0, fw, fh, crop);
                for (y = 0; y < fh; y++)
                    memcpy(sc->px + (size_t)((size - fh) / 2 + y) * sc->stride + (size - fw) / 2,
                           part->px + (size_t)y * part->stride, (size_t)fw * sizeof(uint32_t));
            }
            gfx_surface_free(part);
            gfx_surface_free(crop);
            gfx_surface_free(img);
            return sc;
        }
    }
    sc = gfx_surface_new(size, size);
    if (sc) {
        if (img->w > size || img->h > size) icon_downscale(sc, img);   /* ৩৮ট: মসৃণ */
        else gfx_blit_scaled(sc, 0, 0, size, size, img);
    }
    gfx_surface_free(img);
    return sc;
}

/* cache-এ fit-এর ছবি size-এর জায়গায় −size দিয়ে রাখা (একই নামের সাধারণটার সাথে মেশে না) */
static gfx_surface *icon_get(const char *image, int size, int fit)
{
    static const char *const ext[] = { ".png", ".bmp", ".jpg", ".gif", ".tga", ".ppm" };
    gfx_surface *img = NULL;
    int i, key = fit ? -size : size;
    if (!image || !image[0] || size <= 0) return NULL;
    for (i = 0; i < icache_n; i++)
        if (icache[i].size == key && !strncmp(icache[i].name, image, sizeof(icache[0].name) - 1))   /* লম্বা পথও (কাটা নাম) মেলে */
            return icache[i].img;
    if (image[0] == '/') {
        img = icon_try(image, size, fit);
    } else {
        char path[160];
        if (ui_theme_get()->flat) {              /* ধাপ ৩২চ: Modern থিমের নিজের আইকন (থাকলে) আগে */
            snprintf(path, sizeof(path), "/usr/share/icons/modern/%s.png", image);
            if (access(path, R_OK) == 0) img = icon_try(path, size, fit);
        }
        for (i = 0; i < 6 && !img; i++) {
            snprintf(path, sizeof(path), "/usr/share/icons/%s%s", image, ext[i]);
            if (access(path, R_OK) == 0) img = icon_try(path, size, fit);
        }
    }
    if (icache_n == icache_cap) {                /* ধাপ ৩৬ঞ: জায়গা নেই — বাড়ানো */
        struct icon_entry *n = (struct icon_entry *)realloc(icache, (size_t)(icache_cap + ICON_CACHE_STEP) * sizeof(*n));
        if (n) { icache = n; icache_cap += ICON_CACHE_STEP; }
    }
    if (icache_n < icache_cap) {                 /* না পাওয়াও মনে রাখা — প্রতিবার ডিস্ক খোঁজা নয় */
        memset(&icache[icache_n], 0, sizeof(icache[0]));
        strncpy(icache[icache_n].name, image, sizeof(icache[0].name) - 1);
        icache[icache_n].size = key;
        icache[icache_n].img = img;
        icache_n++;
    } else if (img) {                            /* মেমোরি একদম নেই: হারাতে না দিয়ে পরেরবার ছাড়া */
        gfx_surface_free(icon_spare);
        icon_spare = img;
    }
    return img;
}

gfx_surface *ui_icon_image(const char *image, int size)
{
    return icon_get(image, size, 0);
}

/* ধাপ ৩৮ন: আসল আঁকা অংশ size×size-এ (taskbar — সব আইকন সমান দেখায়); ছবি না থাকলে ui_draw_icon-এর মতো */
gfx_surface *ui_icon_image_fit(const char *image, int size)
{
    return icon_get(image, size, 1);
}

void ui_draw_icon_fit(gfx_surface *s, int x, int y, int size, const char *image, char kind)
{
    gfx_surface *img = icon_get(image, size, 1);
    if (img) {
        gfx_blit_alpha(s, x, y, img, 0, 0, -1, -1);
        return;
    }
    ui_draw_icon(s, x, y, size, image, kind);
}

/* ধাপ ২৮চ-৩: ফাইলের ধরনের আইকন — নির্দিষ্ট ছবি না থাকলে সাধারণটায় ফেরা */
static int icon_file_exists(const char *name)
{
    static const char *const ext[] = { ".png", ".bmp", ".jpg", ".gif", ".tga", ".ppm" };
    static struct { char name[24]; signed char ok; } known[48];
    static int nknown;
    char path[160];
    int i, ok = 0;
    for (i = 0; i < nknown; i++) if (!strcmp(known[i].name, name)) return known[i].ok;
    if (ui_theme_get()->flat) {                  /* ধাপ ৩২চ */
        snprintf(path, sizeof(path), "/usr/share/icons/modern/%s.png", name);
        ok = access(path, R_OK) == 0;
    }
    for (i = 0; i < 6 && !ok; i++) {
        snprintf(path, sizeof(path), "/usr/share/icons/%s%s", name, ext[i]);
        ok = access(path, R_OK) == 0;
    }
    if (nknown < 48) {
        snprintf(known[nknown].name, sizeof(known[0].name), "%s", name);
        known[nknown++].ok = (signed char)ok;
    }
    return ok;
}

static int ext_in(const char *name, const char *const *list)
{
    const char *dot = strrchr(name, '.');
    int i;
    if (!dot || dot == name) return 0;
    for (i = 0; list[i]; i++) if (!strcasecmp(dot, list[i])) return 1;
    return 0;
}

const char *ui_file_icon(const char *name, int isdir, int exec, char *kind)
{
    static const char *const c_x[] = { ".c", ".h", ".cpp", ".cc", ".cxx", ".hpp", NULL };
    static const char *const img_x[] = { ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".ppm", ".pgm", ".tga", ".webp", NULL };
    static const char *const txt_x[] = { ".txt", ".md", ".log", ".conf", ".ini", ".csv", ".cfg", NULL };
    static const char *const pdf_x[] = { ".pdf", NULL };
    static const char *const doc_x[] = { ".docx", ".doc", ".rwd", ".odt", ".rtf", NULL };
    static const char *const sheet_x[] = { ".xlsx", ".xls", ".ods", NULL };
    static const char *const arc_x[] = { ".zip", ".tar", ".gz", ".tgz", ".xz", ".bz2", ".7z", ".rar", ".rozlock", NULL };
    static const char *const app_x[] = { ".app", NULL };
    static const char *const scr_x[] = { ".sh", ".lua", ".py", ".pl", ".mk", ".S", ".ld", NULL };
    static const char *const web_x[] = { ".html", ".htm", ".css", ".js", ".json", ".xml", NULL };
    static const char *const aud_x[] = { ".mp3", ".wav", ".ogg", ".flac", ".m4a", NULL };
    static const char *const vid_x[] = { ".mp4", ".mkv", ".avi", ".webm", ".mov", NULL };
    static const char *const font_x[] = { ".ttf", ".otf", ".psf", NULL };
    const char *want = NULL, *base = "file";
    char k = 'd';
    if (isdir) { if (kind) *kind = 'f'; return "folder"; }
    if (ext_in(name, c_x)) { base = "c-file"; k = 'c'; }
    else if (ext_in(name, img_x)) { base = "image-file"; k = 'i'; }
    else if (ext_in(name, txt_x)) want = "text-file";
    else if (ext_in(name, pdf_x)) want = "pdf-file";
    else if (ext_in(name, doc_x)) want = "doc-file";
    else if (ext_in(name, sheet_x)) want = "sheet-file";
    else if (ext_in(name, arc_x)) want = "archive-file";
    else if (ext_in(name, app_x)) want = "app-file";
    else if (ext_in(name, scr_x) || !strcmp(name, "Makefile")) want = "script-file";
    else if (ext_in(name, web_x)) want = "web-file";
    else if (ext_in(name, aud_x)) want = "audio-file";
    else if (ext_in(name, vid_x)) want = "video-file";
    else if (ext_in(name, font_x)) want = "font-file";
    else if (exec) { base = "program"; k = 'p'; }
    if (kind) *kind = k;
    if (want && icon_file_exists(want)) return want;
    return base;
}

void ui_draw_icon(gfx_surface *s, int x, int y, int size, const char *image, char kind)
{
    gfx_surface *img = ui_icon_image(image, size);
    if (img) {
        gfx_blit_alpha(s, x, y, img, 0, 0, -1, -1);
        return;
    }
    if (size >= 24) {
        ui_panel(s, x, y, size, size, dark3d.face, 1);
        ui_icon(s, x + (size - 16) / 2, y + (size - 16) / 2, kind, dark3d.text);
    } else {
        ui_icon(s, x + (size - 16) / 2, y + (size - 16) / 2, kind, dark3d.text);
    }
}

void ui_progress(gfx_surface *s, int x, int y, int w, int h, int percent)
{
    char t[8];
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    ui_sunken(s, x, y, w, h, dark3d.field);
    gfx_gradient_v(s, x + 2, y + 2, (w - 4) * percent / 100, h - 4, dark3d.accent, dark3d.title_a1);
    snprintf(t, sizeof(t), "%d%%", percent);
    ui_label_center(s, x, y, w, h, t, dark3d.text);
}

void ui_groupbox(gfx_surface *s, int x, int y, int w, int h, const char *title)
{
    int tw = title ? gfx_text_width(NULL, title) : 0;
    /* খোদাই করা রেখা: অন্ধকার + আলো */
    gfx_rect(s, x, y + 8, w - 1, h - 9, dark3d.dark);
    gfx_rect(s, x + 1, y + 9, w - 1, h - 9, dark3d.light2);
    if (title) {
        gfx_fill_rect(s, x + 8, y, tw + 8, FH, dark3d.window_bg);
        gfx_text(s, NULL, x + 12, y, title, dark3d.text);
    }
}

void ui_statusbar(gfx_surface *s, int x, int y, int w, int h, const char *text)
{
    ui_panel(s, x, y, w, h, dark3d.face, 1);
    ui_sunken(s, x + 2, y + 2, w - 4, h - 4, dark3d.face);
    if (text) {
        gfx_set_clip(s, x + 4, y, w - 8, h);
        gfx_text(s, NULL, x + 8, y + (h - FH) / 2, text, dark3d.text);
        gfx_reset_clip(s);
    }
}

/* ================= ধাপ ১৪খ: উইজেট ================= */

static gfx_surface *last_frame;          /* শেষ দেখানো ছবি — ডায়ালগের পেছনে */
/* ধাপ ৩৬ঠ: last_frame-এ পর্দার ঠিক ছবিটাই আছে কিনা (তখন শুধু বদলানো অংশ পাঠানো যায়) */
static int lf_valid;
static unsigned long lf_serial;
static int force_frame;                  /* ডায়ালগ বন্ধ হল — অ্যাপ আবার আঁকুক */
static int close_flag;                   /* ডায়ালগ চলার সময় [X] চাপা হয়েছিল */

void ui_init(ui_ctx *u)
{
    memset(u, 0, sizeof(*u));
    u->s = gfx_screen();
    u->w = gfx_width();
    u->h = gfx_height();
    u->blink = 1;
    u->now = u->blink_at = gfx_ticks_ms();
    u->mx = u->my = -1;
}

void ui_quit(ui_ctx *u) { u->quit = 1; }
void ui_redraw(ui_ctx *u) { u->need_frame = 1; }
void ui_ask_before_close(ui_ctx *u, int on) { u->ask_close = on; }
void ui_focus_next(ui_ctx *u) { u->want_focus = 1; u->focus = 0; }
void ui_tab_navigation(ui_ctx *u, int on) { u->no_tabnav = !on; }

/* ---------- ধাপ ৩৪চ: কিবোর্ডে ফোকাস ঘোরানো ----------
 * Tab = পরের উইজেট (want_focus = 2: বোতামও নেয়; 1 = আগের মতো শুধু লেখার ঘর/তালিকা)।
 * Shift+Tab = আগের: এই ফ্রেমে ফোকাসের আগে শেষ যে উইজেট দেখা গেছে (kprev) — পরের ফ্রেমে সে নেয়
 * (kgoto)। শেষটার পরে (বা প্রথমটার আগে) একটা "কেউ না" ধাপ — তখন কী অ্যাপের নিজের অংশে যায়
 * (যেমন Files-এর ফাইল-তালিকা); সেখান থেকে Tab = প্রথম, Shift+Tab = শেষ উইজেট (klast)। */
static void kb_tab(ui_ctx *u)
{
    if (u->no_tabnav) { ui_focus_next(u); return; }
    if (u->mods & GFX_MOD_SHIFT) {
        u->kgoto = u->kprev;                     /* 0 = "কেউ না" */
        u->kgoto_new = u->kprev != 0;
        u->want_focus = 0;
    } else {
        u->want_focus = 2;
    }
    u->focus = 0;
    u->need_frame = 1;
}

static void kb_note(ui_ctx *u, int id)
{
    if (u->focus == id) u->kseen = 1;
    else if (u->focus && !u->kseen) u->kprev = id;
    u->klast = id;
}

/* বোতামের চারপাশে ফোকাসের দাগ */
static void focus_ring(ui_ctx *u, int x, int y, int w, int h)
{
    gfx_rect(u->s, x - 2, y - 2, w + 4, h + 4, dark3d.accent);
}

static int frame_hwheel;                         /* ধাপ ৪০থ: ui_ctx-এ ঘর যোগ না করে — আগে বানানো প্রোগ্রাম librozui.so-র সাথে চলতে থাকে */

int ui_hwheel(void) { return frame_hwheel; }

static void apply_event(ui_ctx *u, const gfx_event *ev)
{
    switch (ev->type) {
    case GFX_EV_KEY:
        u->key = ev->key;
        u->mods = ev->mods;
        u->blink = 1;
        u->blink_at = u->now;
        u->had_input = 1;
        break;
    case GFX_EV_MOUSE_MOVE:
        u->mx = ev->x; u->my = ev->y; u->buttons = ev->buttons;
        if (ev->buttons) u->mods = ev->mods;     /* ধাপ ৩৮ঞ: টানার সময় Shift (Paint-এ বর্গ/বৃত্ত/সোজা রেখা) */
        break;
    case GFX_EV_MOUSE_DOWN:
        u->mx = ev->x; u->my = ev->y; u->buttons = ev->buttons;
        u->mods = ev->mods;                      /* ধাপ ২৭ক-৩: Ctrl/Shift+ক্লিক */
        if (ev->button == GFX_BUTTON_LEFT) {
            u->pressed = 1;
            /* ধাপ ২৭ক: ডেস্কটপে rozwm নিজেই মাপে (ঘটনা আসার মুহূর্তে) — অ্যাপ ব্যস্ত থাকলেও ঠিক।
             * আগে শুধু অ্যাপের নিজের সময় দেখা হত: প্রথম ক্লিকের পর আঁকতে দেরি হলে দ্বিতীয়টা
             * ৪৫০ ms পেরিয়ে যেত, ডাবল-ক্লিক ধরা পড়ত না। */
            if (ev->clicks) {
                u->dclick = ev->clicks >= 2;
                u->last_click = 0;
            } else if (u->now - u->last_click < 450 && abs(ev->x - u->last_cx) < 5 && abs(ev->y - u->last_cy) < 5) {
                u->dclick = 1;
                u->last_click = 0;
            } else {
                u->last_click = u->now;
                u->last_cx = ev->x;
                u->last_cy = ev->y;
            }
        } else if (ev->button == GFX_BUTTON_RIGHT) {
            u->rpressed = 1;
        }
        u->blink = 1;
        u->blink_at = u->now;
        u->had_input = 1;
        break;
    case GFX_EV_MOUSE_UP:
        u->mx = ev->x; u->my = ev->y; u->buttons = ev->buttons;
        if (ev->button == GFX_BUTTON_LEFT) u->released = 1;
        u->had_input = 1;
        break;
    case GFX_EV_MOUSE_WHEEL:
        u->wheel = ev->wheel;
        u->mods = ev->mods;                      /* ধাপ ২৭ক-৩: Ctrl+চাকা = zoom (rozpdf, rozword) */
        u->had_input = 1;
        break;
    case GFX_EV_MOUSE_HWHEEL:                    /* ধাপ ৪০থ: ui_hwheel() */
        frame_hwheel = ev->wheel;
        u->mods = ev->mods;
        u->had_input = 1;
        break;
    case GFX_EV_CLOSE:
        if (u->ask_close) {
            gfx_keep_open();
            u->closing = 1;
            u->had_input = 1;
        } else {
            u->quit = 1;
        }
        break;
    case GFX_EV_RESIZE:
        u->resized = 1;
        u->had_input = 1;
        break;
    case GFX_EV_DROP:                            /* ধাপ ৩৩ঞ */
        u->mx = ev->x; u->my = ev->y; u->buttons = 0;
        u->mods = ev->mods;
        u->drop = 1;
        u->had_input = 1;
        break;
    default:
        break;
    }
}

static void begin_frame(ui_ctx *u, const gfx_event *ev)
{
    u->s = gfx_screen();
    u->w = gfx_width();
    u->h = gfx_height();
    u->now = gfx_ticks_ms();
    u->pressed = u->released = u->rpressed = u->dclick = u->wheel = 0;
    frame_hwheel = 0;
    u->drop = 0;                                 /* ধাপ ৩৩ঞ */
    u->key = 0;
    if (!u->buttons) u->mods = 0;                /* ধাপ ৩৮ঞ: বোতাম চেপে টানার সময় Shift/Ctrl থাকে (ঘটনা ছাড়া ফ্রেমেও) */
    u->closing = u->resized = 0;
    u->had_input = 0;
    u->id = 0;
    u->hot = 0;
    u->block = 0;
    u->focus_claimed = 0;
    u->auto_tick = 0;
    u->kprev = u->klast = u->kseen = 0;           /* ধাপ ৩৪চ */
    if (u->now - u->blink_at >= 500) {
        u->blink = !u->blink;
        u->blink_at = u->now;
    }
    if (close_flag) {                            /* ডায়ালগের সময় [X] */
        gfx_event c;
        close_flag = 0;
        memset(&c, 0, sizeof(c));
        c.type = GFX_EV_CLOSE;
        apply_event(u, &c);
    }
    if (ev) apply_event(u, ev);
}

static void draw_menu_overlay(ui_ctx *u);

static void end_frame(ui_ctx *u)
{
    /* ধাপ ৩৪চ: কেউ না নেওয়া Tab (ফোকাস কোথাও নেই) = প্রথম (Shift+Tab: শেষ) উইজেটে যাওয়া */
    if (u->want_focus == 2) u->want_focus = 0;    /* শেষ উইজেটের পরে Tab = "কেউ না" */
    if (u->key == '\t' && !u->block && !u->no_tabnav && !u->mb_open && u->klast) {
        if (u->mods & GFX_MOD_SHIFT) { u->kgoto = u->klast; u->kgoto_new = 1; u->focus = 0; }
        else { u->want_focus = 2; u->focus = 0; }
        u->need_frame = 1;
    }
    if (u->kgoto && !u->kgoto_new) u->kgoto = 0;   /* এক ফ্রেমেও কেউ নিল না (উইজেট বদলেছে) */
    u->kgoto_new = 0;
    draw_menu_overlay(u);
    if (u->pressed && !u->focus_claimed) u->focus = 0;      /* অন্য কোথাও ক্লিক = ফোকাস গেল */
    if (!(u->buttons & GFX_BUTTON_LEFT)) u->active = 0;
    /* ডায়ালগের পেছনে দেখানোর জন্য শেষ ছবিটা রাখা */
    if (!last_frame || last_frame->w != u->w || last_frame->h != u->h) {
        if (last_frame) gfx_surface_free(last_frame);
        last_frame = gfx_surface_new(u->w, u->h);
        lf_valid = 0;
    }
    if (u->skip_present) {                       /* ধাপ ২৮চ-৩: কিছু বদলায়নি — আগের ছবিই থাকুক */
        u->skip_present = 0;
        return;
    }
    if (u->had_input) u->need_frame = 1;         /* ক্লিক/কী-র পরে আরেকবার — নতুন অবস্থা দেখাতে */
    /* ধাপ ৩৬ঠ: আগে প্রতি ফ্রেমে পুরো জানালা পাঠানো হতো — মাউস একটু নড়লেই (হোভার) rozwm-কে পুরো
     * জানালা আবার বসাতে হতো (Settings খোলা থাকলে rozwm ৬০–৮০% CPU)। এখন আগের ছবির সাথে মিলিয়ে
     * শুধু বদলানো আয়তক্ষেত্র; কিছু না বদলালে কিছুই নয়। অন্য কেউ মাঝে পাঠালে (ডায়ালগ, অ্যাপ নিজে)
     * বা মাপ বদলালে আগের মতো পুরোটা। */
    if (last_frame && lf_valid && lf_serial == gfx_present_serial() && u->s->w == u->w && u->s->h == u->h) {
        int y, y0 = -1, y1 = -1, x0 = u->w, x1 = -1;
        size_t rowb = (size_t)u->w * 4;
        for (y = 0; y < u->h; y++)
            if (memcmp(u->s->px + (size_t)y * u->s->stride, last_frame->px + (size_t)y * last_frame->stride, rowb)) { y0 = y; break; }
        if (y0 < 0) return;                      /* হুবহু একই — পাঠানোর কিছু নেই */
        for (y = u->h - 1; y >= y0; y--)
            if (memcmp(u->s->px + (size_t)y * u->s->stride, last_frame->px + (size_t)y * last_frame->stride, rowb)) { y1 = y; break; }
        for (y = y0; y <= y1; y++) {             /* বদলানো সারিগুলোর বাঁ-ডান সীমা */
            const uint32_t *a = u->s->px + (size_t)y * u->s->stride, *b = last_frame->px + (size_t)y * last_frame->stride;
            int x;
            for (x = 0; x < x0; x++) if (a[x] != b[x]) { x0 = x; break; }
            for (x = u->w - 1; x > x1; x--) if (a[x] != b[x]) { x1 = x; break; }
        }
        if (x1 < x0) { x0 = 0; x1 = u->w - 1; }
        for (y = y0; y <= y1; y++)
            memcpy(last_frame->px + (size_t)y * last_frame->stride + x0, u->s->px + (size_t)y * u->s->stride + x0, (size_t)(x1 - x0 + 1) * 4);
        gfx_present_rect(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
        lf_serial = gfx_present_serial();
        return;
    }
    if (last_frame) gfx_blit(last_frame, 0, 0, u->s, 0, 0, u->w, u->h);
    gfx_present();
    lf_valid = last_frame != NULL;
    lf_serial = gfx_present_serial();
}

int ui_run(ui_ctx *u)
{
    gfx_event ev;
    int got = 0;
    if (!u->started) {
        u->started = 1;
        begin_frame(u, NULL);
        return !u->quit;
    }
    end_frame(u);
    if (u->quit) return 0;
    if (u->has_pending) {
        ev = u->pending;
        u->has_pending = 0;
        got = 1;
    } else {
        int timeout = -1;
        if (u->need_frame || force_frame) timeout = 0;
        else {
            if (u->tick_ms > 0) timeout = u->tick_ms;
            if (u->auto_tick) {
                int left = 500 - (int)(gfx_ticks_ms() - u->blink_at);
                if (left < 1) left = 1;
                if (timeout < 0 || left < timeout) timeout = left;
            }
        }
        got = gfx_poll_event(&ev, timeout);
    }
    u->need_frame = 0;
    force_frame = 0;
    if (got && ev.type == GFX_EV_MOUSE_MOVE) {   /* অনেক নড়াচড়া একসাথে = একটা ফ্রেম */
        gfx_event nx;
        while (gfx_poll_event(&nx, 0)) {
            if (nx.type == GFX_EV_MOUSE_MOVE) { ev = nx; continue; }
            u->pending = nx;
            u->has_pending = 1;
            break;
        }
    }
    begin_frame(u, got ? &ev : NULL);
    return !u->quit;
}

int ui_hover(ui_ctx *u, int x, int y, int w, int h)
{
    return !u->block && u->mx >= x && u->mx < x + w && u->my >= y && u->my < y + h;
}

int ui_clicked(ui_ctx *u, int x, int y, int w, int h)
{
    return u->pressed && ui_hover(u, x, y, w, h);
}

/* সাধারণ বোতাম-আচরণ: চাপা + ভেতরে ছাড়া = ক্লিক */
static int button_logic(ui_ctx *u, int id, int x, int y, int w, int h, int *state)
{
    int over = ui_hover(u, x, y, w, h), click = 0;
    /* ধাপ ৩৪চ: Tab-এ ফোকাস; Enter/Space = ক্লিক, Tab/Shift+Tab = পরের/আগের */
    if (u->kgoto == id) { u->focus = id; u->kgoto = 0; }
    else if (u->want_focus == 2 && u->focus == 0 && !u->no_tabnav) { u->want_focus = 0; u->focus = id; }
    kb_note(u, id);
    if (u->focus == id && u->key && !u->block) {
        int k = u->key;
        if (k == '\n' || k == '\r' || k == ' ') { u->key = 0; click = 1; }
        else if (k == '\t') { u->key = 0; kb_tab(u); }
    }
    if (over) u->hot = id;
    if (over && u->pressed) u->active = id;
    if (u->active == id && u->released) {
        if (over) click = 1;
        u->active = 0;
    }
    *state = (u->active == id && over) ? UI_DOWN : over ? UI_HOVER : UI_NORMAL;
    return click;
}

int ui_do_button(ui_ctx *u, int x, int y, int w, int h, const char *label)
{
    int id = ++u->id, st, c = button_logic(u, id, x, y, w, h, &st);
    ui_button(u->s, x, y, w, h, label, st);
    if (u->focus == id) focus_ring(u, x, y, w, h);   /* ধাপ ৩৪চ */
    return c;
}

/* ধাপ ৪২y: গোল আইকন-বোতাম (d = ব্যাস, glyph = enum ug_glyph)। fill 0 = ছুঁলে তবেই গোল পটভূমি। Tab, Enter আর Space চলে */
int ui_do_round_icon(ui_ctx *u, int x, int y, int d, int glyph, int fill)
{
    int id = ++u->id, st, c = button_logic(u, id, x, y, d, d, &st), g = d * 9 / 20;
    const struct ui_theme *t = &dark3d;
    float r = (float)d / 2;
    if (st != UI_NORMAL || fill) ug_fill_circle(u->s, (float)x + r, (float)y + r, r, st == UI_DOWN ? t->accent : st == UI_HOVER ? t->face_hover : t->face);
    if (u->focus == id) ug_stroke_rrect(u->s, x - 2, y - 2, d + 4, d + 4, d / 2 + 2, t->accent);
    ug_glyph(u->s, glyph, x + (d - g) / 2, y + (d - g) / 2, g, GFX_WHITE);
    return c;
}

int ui_do_tool(ui_ctx *u, int x, int y, int w, int h, const char *image, char kind, const char *label)
{
    int id = ++u->id, st, c = button_logic(u, id, x, y, w, h, &st), off = st == UI_DOWN;
    const struct ui_theme *t = &dark3d;
    if (st == UI_NORMAL) gfx_fill_rect(u->s, x, y, w, h, t->face);     /* টুলবারে সমতল, ছুঁলে 3D */
    else ui_button(u->s, x, y, w, h, NULL, st);
    if (label) {
        ui_draw_icon(u->s, x + 5 + off, y + (h - 16) / 2 + off, 16, image, kind);
        gfx_text(u->s, NULL, x + 25 + off, y + (h - FH) / 2 + off, label, t->text);
    } else {
        ui_draw_icon(u->s, x + (w - 16) / 2 + off, y + (h - 16) / 2 + off, 16, image, kind);
    }
    if (u->focus == id) focus_ring(u, x, y, w, h);   /* ধাপ ৩৪চ */
    return c;
}

int ui_do_check(ui_ctx *u, int x, int y, const char *label, int *value)
{
    int id = ++u->id, st, w = 20 + (label ? gfx_text_width(NULL, label) + 6 : 0);
    int c = button_logic(u, id, x, y, w, 18, &st);
    ui_sunken(u->s, x, y + 1, 16, 16, st == UI_HOVER ? dark3d.face_hover : dark3d.field);
    if (*value) {
        gfx_thick_line(u->s, x + 4, y + 9, x + 7, y + 12, 2, dark3d.accent);
        gfx_thick_line(u->s, x + 7, y + 12, x + 12, y + 5, 2, dark3d.accent);
    }
    if (label) gfx_text(u->s, NULL, x + 22, y + 1, label, dark3d.text);
    if (u->focus == id) focus_ring(u, x, y, w, 18);  /* ধাপ ৩৪চ */
    if (c) *value = !*value;
    return c;
}

int ui_do_radio(ui_ctx *u, int x, int y, const char *label, int *value, int mine)
{
    int id = ++u->id, st, w = 20 + (label ? gfx_text_width(NULL, label) + 6 : 0);
    int c = button_logic(u, id, x, y, w, 18, &st);
    gfx_fill_circle(u->s, x + 8, y + 9, 7, dark3d.light);
    gfx_fill_circle(u->s, x + 8, y + 9, 6, st == UI_HOVER ? dark3d.face_hover : dark3d.field);
    if (*value == mine) gfx_fill_circle(u->s, x + 8, y + 9, 3, dark3d.accent);
    if (label) gfx_text(u->s, NULL, x + 22, y + 1, label, dark3d.text);
    if (u->focus == id) focus_ring(u, x, y, w, 18);  /* ধাপ ৩৪চ */
    if (c && *value != mine) { *value = mine; return 1; }
    return 0;
}

/* ফোকাস নেওয়া (ক্লিক বা Tab) */
static int take_focus(ui_ctx *u, int id, int over)
{
    if (u->kgoto == id) {                        /* ধাপ ৩৪চ: Shift+Tab-এ এখানে */
        u->kgoto = 0;
        u->focus = id;
        u->want_focus = 0;
        kb_note(u, id);
        return 1;
    }
    kb_note(u, id);
    if (over && u->pressed && u->focus != id) {
        u->focus = id;
        u->focus_claimed = 1;
        return 1;
    }
    if (u->want_focus && u->focus == 0) {
        u->want_focus = 0;
        u->focus = id;
        return 1;
    }
    if (u->focus == id && u->pressed && over) u->focus_claimed = 1;
    return 0;
}

static int tb_pill, tb_rpad;             /* ধাপ ৪২y: গোল (pill) ঘর: উচ্চতা (0 = সাধারণ), ডানে ফাঁকা */
static int pw_mask;                      /* ধাপ ১৯ছ: ui_do_password চলার সময় 1 */
static rozbn_comp tb_comp;               /* ধাপ ২৩গ: বাংলা টাইপের চলতি শব্দ */
static int tb_comp_id;
#define U8CONT(c) ((((unsigned char)(c)) & 0xC0) == 0x80)
static gfx_font *list_font;              /* ধাপ ২৩ক: ui_do_list-এর ফন্ট (NULL = UI ফন্ট) */

void ui_list_font(gfx_font *f) { list_font = f; }

/* ধাপ ২৩ক: UI ফন্ট আনুপাতিক — লেখার প্রথম n বাইটের পিক্সেল চওড়া (ঘরের লেখা ASCII) */
static int tw_n(const char *str, int n)
{
    char tmp[1024];
    if (n <= 0) return 0;
    if (n > (int)sizeof(tmp) - 1) n = (int)sizeof(tmp) - 1;
    memcpy(tmp, str, (size_t)n);
    tmp[n] = '\0';
    return gfx_text_width(NULL, tmp);
}

/* পিক্সেল px-এর সবচেয়ে কাছের অক্ষর-সীমা (from থেকে গুনে) */
static int tw_hit(const char *str, int from, int len, int px)
{
    int i, best = from, bd = 1 << 30;
    for (i = from; i <= len; i++) {
        int d;
        if (i < len && U8CONT(str[i])) continue;      /* ধাপ ২৩গ: UTF-8 অক্ষরের মাঝে নয় */
        d = tw_n(str + from, i - from) - px;
        if (d < 0) d = -d;
        if (d < bd) { bd = d; best = i; }
        else break;
    }
    return best;
}

int ui_do_textbox(ui_ctx *u, int x, int y, int w, char *buf, int size)
{
    int id = ++u->id, h = tb_pill ? tb_pill : UI_TEXTBOX_H, pad = tb_pill ? tb_pill / 2 : 5, over = ui_hover(u, x, y, w - tb_rpad, h), len = (int)strlen(buf);
    int ret = 0, cur, room = tb_pill ? w - tb_rpad - pad - 4 : w - 12;
    const struct ui_theme *t = &dark3d;
    char stars[256];
    const char *disp = buf;                      /* ধাপ ২৩ক: যা দেখানো হয় (password হলে *) */
    if (pw_mask) {
        int i, n = len < (int)sizeof(stars) - 1 ? len : (int)sizeof(stars) - 1;
        for (i = 0; i < n; i++) stars[i] = '*';
        stars[n] = '\0';
        disp = stars;
    }
    if (take_focus(u, id, over)) {
        u->tb_cur = len;
        u->tb_off = 0;
        if (over && u->pressed)                  /* ক্লিকের জায়গায় কার্সর */
            u->tb_cur = tw_hit(disp, 0, len, u->mx - x - pad);
    } else if (u->focus == id && over && u->pressed) {
        u->tb_cur = tw_hit(disp, u->tb_off, len, u->mx - x - pad);
        u->focus_claimed = 1;
    }
    if (u->focus == id) {
        u->focus_claimed |= u->pressed && over;
        if (u->tb_cur > len) u->tb_cur = len;
        cur = u->tb_cur;
        if (tb_comp_id != id || u->pressed) { rozbn_reset(&tb_comp); tb_comp_id = id; }   /* ধাপ ২৩গ */
        if (u->key && !u->block) {
            int k = u->key, del = 0;
            char ins[256];
            u->key = 0;
            if (rozbn_is_toggle_key(k, u->mods)) {            /* ধাপ ২৩গ: Ctrl+Space = বাংলা/ইংরেজি */
                rozbn_toggle();
                rozbn_reset(&tb_comp);
            } else if (!pw_mask && rozbn_mode() && rozbn_key(&tb_comp, k, &del, ins, sizeof(ins))) {
                int n = (int)strlen(ins);
                if (del > cur) del = cur;
                memmove(buf + cur - del, buf + cur, (size_t)(len - cur + 1));
                cur -= del;
                len -= del;
                if (len + n >= size) n = size - 1 - len;
                if (n > 0) {
                    memmove(buf + cur + n, buf + cur, (size_t)(len - cur + 1));
                    memcpy(buf + cur, ins, (size_t)n);
                    cur += n;
                }
                ret = 1;
            } else if (k == '\n') ret = 2;
            else if (k == '\t') kb_tab(u);              /* ধাপ ৩৪চ: Shift+Tab = আগের */
            else if (k == '\b') {
                if (cur > 0) {                       /* ধাপ ২৩গ: পুরো UTF-8 অক্ষর */
                    int n = 1;
                    while (n < cur && U8CONT(buf[cur - n])) n++;
                    memmove(buf + cur - n, buf + cur, (size_t)(len - cur + 1)); cur -= n; ret = 1;
                }
            } else if (k == GFX_KEY_DELETE) {
                if (cur < len) {
                    int n = 1;
                    while (cur + n < len && U8CONT(buf[cur + n])) n++;
                    memmove(buf + cur, buf + cur + n, (size_t)(len - cur - n + 1)); ret = 1;
                }
            } else if (k == GFX_KEY_LEFT) { if (cur > 0) { cur--; while (cur > 0 && U8CONT(buf[cur])) cur--; } }
            else if (k == GFX_KEY_RIGHT) { if (cur < len) { cur++; while (cur < len && U8CONT(buf[cur])) cur++; } }
            else if (k == GFX_KEY_HOME) cur = 0;
            else if (k == GFX_KEY_END) cur = len;
            else if (k == 21) { buf[0] = '\0'; cur = 0; ret = 1; }          /* Ctrl+U: সব মোছো */
            else if (k == 3) { if (!pw_mask) ui_clip_set(buf, len); }       /* Ctrl+C (secret নয়) */
            else if (k == 22) {                                             /* Ctrl+V */
                int n = 0, i;
                char *c = ui_clip_get(&n);
                for (i = 0; c && i < n && len + 1 < size; i++) {
                    if ((unsigned char)c[i] < 32 || c[i] == 127) continue;     /* ধাপ ২৩গ: UTF-8-ও */
                    memmove(buf + cur + 1, buf + cur, (size_t)(len - cur + 1));
                    buf[cur++] = c[i];
                    len++;
                    ret = 1;
                }
                free(c);
            } else if (k >= 32 && k < 127 && len + 1 < size) {
                memmove(buf + cur + 1, buf + cur, (size_t)(len - cur + 1));
                buf[cur++] = (char)k;
                ret = 1;
            } else {
                u->key = k;                      /* অন্য কী অ্যাপের জন্য রেখে দাও */
            }
            len = (int)strlen(buf);
            if (pw_mask) {
                int i, n = len < (int)sizeof(stars) - 1 ? len : (int)sizeof(stars) - 1;
                for (i = 0; i < n; i++) stars[i] = '*';
                stars[n] = '\0';
            }
        }
        u->tb_cur = cur;
        if (u->tb_off > len) u->tb_off = len;
        if (cur < u->tb_off) u->tb_off = cur;
        while (u->tb_off < cur && tw_n(disp + u->tb_off, cur - u->tb_off) > room) {
            u->tb_off++;
            while (u->tb_off < cur && U8CONT(disp[u->tb_off])) u->tb_off++;
        }
        u->auto_tick = 1;                        /* কার্সর ঝলকানো — ৫০০ ms পরপর ফ্রেম */
    }
    if (tb_pill) {
        ug_fill_rrect(u->s, x, y, w, h, h / 2, t->field);
        ug_stroke_rrect(u->s, x, y, w, h, h / 2, u->focus == id ? t->accent : t->line);
        gfx_set_clip(u->s, x + pad - 2, y + 2, room + 4, h - 4);
    } else {
        ui_sunken(u->s, x, y, w, h, t->field);
        gfx_set_clip(u->s, x + 3, y + 2, w - 6, h - 4);
    }
    /* ধাপ ১৯ছ: password হলে লেখার বদলে * (disp) */
    gfx_text(u->s, NULL, x + pad, y + (h - FH) / 2, disp + (u->focus == id ? u->tb_off : 0), t->field_text);
    if (u->focus == id && u->blink)
        gfx_fill_rect(u->s, x + pad + tw_n(disp + u->tb_off, u->tb_cur - u->tb_off), y + (tb_pill ? (h - 20) / 2 : 4), 2, tb_pill ? 20 : h - 8, dark3d.field_text);
    gfx_reset_clip(u->s);
    return ret;
}

/* ধাপ ১৯ছ: লেখা দেখা যায় না (*), কপি হয় না */
int ui_do_password(ui_ctx *u, int x, int y, int w, char *buf, int size)
{
    int r;
    pw_mask = 1;
    r = ui_do_textbox(u, x, y, w, buf, size);
    pw_mask = 0;
    return r;
}

/* ধাপ ৪২y: দুই মাথা গোল পাসওয়ার্ডের ঘর (লগইন আর লক পর্দা); ডানে rpad পিক্সেল বোতামের জন্য */
int ui_do_password_pill(ui_ctx *u, int x, int y, int w, int h, int rpad, char *buf, int size)
{
    int r;
    tb_pill = h;
    tb_rpad = rpad;
    r = ui_do_password(u, x, y, w, buf, size);
    tb_pill = tb_rpad = 0;
    return r;
}

/* ---------- ধাপ ৩০গ: কয়েক লাইনের লেখার ঘর ----------
 * Enter = নতুন লাইন, Ctrl+Enter = ফেরত 2 ("পাঠাও"), Tab = ৪ ফাঁকা, ↑↓ PgUp PgDn Home End,
 * Ctrl+V-তে নতুন লাইন আর indent থাকে (ট্যাব → ৪ ফাঁকা), Ctrl+C সব কপি, Ctrl+U সব মোছা,
 * বাংলা (Ctrl+Space) textbox-এর মতোই। ফেরত: 0, 1 = বদলেছে, 2 = Ctrl+Enter। */
static int ta_id, ta_top, ta_xoff;

static int ta_line_start(const char *b, int pos) { while (pos > 0 && b[pos - 1] != '\n') pos--; return pos; }
static int ta_line_end(const char *b, int pos, int len) { while (pos < len && b[pos] != '\n') pos++; return pos; }

/* row নম্বরের লাইনের শুরু (না থাকলে শেষ লাইনের) */
static int ta_row_start(const char *b, int len, int row)
{
    int pos = 0;
    while (row > 0) {
        int e = ta_line_end(b, pos, len);
        if (e >= len) break;
        pos = e + 1;
        row--;
    }
    return pos;
}

static int ta_row_of(const char *b, int pos)
{
    int i, r = 0;
    for (i = 0; i < pos; i++) if (b[i] == '\n') r++;
    return r;
}

/* লাইনের ভেতরে পিক্সেল px-এর কাছের জায়গা */
static int ta_hit_line(const char *b, int ls, int le, int px)
{
    if (px <= 0) return ls;
    if (le - ls > 1000) le = ls + 1000;
    return tw_hit(b, ls, le, px);
}

static int ta_insert(char *buf, int size, int *cur, int *len, const char *s, int n)
{
    if (*len + n >= size) n = size - 1 - *len;
    if (n <= 0) return 0;
    memmove(buf + *cur + n, buf + *cur, (size_t)(*len - *cur + 1));
    memcpy(buf + *cur, s, (size_t)n);
    *cur += n;
    *len += n;
    return 1;
}

int ui_do_textarea(ui_ctx *u, int x, int y, int w, int h, char *buf, int size)
{
    int id = ++u->id, over = ui_hover(u, x, y, w, h), len = (int)strlen(buf), ret = 0, cur;
    int lh = FH + 2, rows = (h - 6) / lh, r, pos;
    const struct ui_theme *t = &dark3d;
    char tmp[1024];
    if (rows < 1) rows = 1;
    if (ta_id != id) { ta_id = id; ta_top = 0; ta_xoff = 0; }
    if (take_focus(u, id, over) || (u->focus == id && over && u->pressed)) {
        if (over && u->pressed) {                    /* ক্লিকের জায়গায় কার্সর */
            int ls = ta_row_start(buf, len, ta_top + (u->my - y - 3) / lh);
            u->tb_cur = ta_hit_line(buf, ls, ta_line_end(buf, ls, len), u->mx - x - 5 + ta_xoff);
        } else u->tb_cur = len;
    }
    if (u->focus == id) {
        if (u->tb_cur > len) u->tb_cur = len;
        cur = u->tb_cur;
        if (tb_comp_id != id || u->pressed) { rozbn_reset(&tb_comp); tb_comp_id = id; }
        if (u->key && !u->block) {
            int k = u->key, del = 0;
            char ins[256];
            u->key = 0;
            if (rozbn_is_toggle_key(k, u->mods)) {
                rozbn_toggle();
                rozbn_reset(&tb_comp);
            } else if (k == '\n' && (u->mods & GFX_MOD_CTRL)) {
                ret = 2;                             /* Ctrl+Enter */
            } else if (rozbn_mode() && rozbn_key(&tb_comp, k, &del, ins, sizeof(ins))) {
                if (del > cur) del = cur;
                memmove(buf + cur - del, buf + cur, (size_t)(len - cur + 1));
                cur -= del;
                len -= del;
                ta_insert(buf, size, &cur, &len, ins, (int)strlen(ins));
                ret = 1;
            } else if (k == '\n') {
                ret = ta_insert(buf, size, &cur, &len, "\n", 1);
            } else if (k == '\t') {
                ret = ta_insert(buf, size, &cur, &len, "    ", 4);
            } else if (k == '\b') {
                if (cur > 0) {
                    int n = 1;
                    while (n < cur && U8CONT(buf[cur - n])) n++;
                    memmove(buf + cur - n, buf + cur, (size_t)(len - cur + 1)); cur -= n; len -= n; ret = 1;
                }
            } else if (k == GFX_KEY_DELETE) {
                if (cur < len) {
                    int n = 1;
                    while (cur + n < len && U8CONT(buf[cur + n])) n++;
                    memmove(buf + cur, buf + cur + n, (size_t)(len - cur - n + 1)); len -= n; ret = 1;
                }
            } else if (k == GFX_KEY_LEFT) { if (cur > 0) { cur--; while (cur > 0 && U8CONT(buf[cur])) cur--; } }
            else if (k == GFX_KEY_RIGHT) { if (cur < len) { cur++; while (cur < len && U8CONT(buf[cur])) cur++; } }
            else if (k == GFX_KEY_HOME) cur = ta_line_start(buf, cur);
            else if (k == GFX_KEY_END) cur = ta_line_end(buf, cur, len);
            else if (k == GFX_KEY_UP || k == GFX_KEY_DOWN || k == GFX_KEY_PAGE_UP || k == GFX_KEY_PAGE_DOWN) {
                int ls = ta_line_start(buf, cur), px = tw_n(buf + ls, cur - ls);
                int row = ta_row_of(buf, cur), nrow = row;
                if (k == GFX_KEY_UP) nrow = row - 1;
                else if (k == GFX_KEY_DOWN) nrow = row + 1;
                else if (k == GFX_KEY_PAGE_UP) nrow = row - rows;
                else nrow = row + rows;
                if (nrow < 0) nrow = 0;
                if (nrow != row) {
                    int ns = ta_row_start(buf, len, nrow);
                    if (ta_row_of(buf, ns) != row) cur = ta_hit_line(buf, ns, ta_line_end(buf, ns, len), px);
                }
            }
            else if (k == 21) { buf[0] = '\0'; cur = len = 0; ret = 1; }   /* Ctrl+U */
            else if (k == 3) ui_clip_set(buf, len);                         /* Ctrl+C: সব */
            else if (k == 22) {                                             /* Ctrl+V: লাইন আর indent সহ */
                int n = 0, i;
                char *c = ui_clip_get(&n);
                for (i = 0; c && i < n && len + 1 < size; i++) {
                    if (c[i] == '\t') { ta_insert(buf, size, &cur, &len, "    ", 4); ret = 1; continue; }
                    if (c[i] != '\n' && ((unsigned char)c[i] < 32 || c[i] == 127)) continue;
                    ta_insert(buf, size, &cur, &len, c + i, 1);
                    ret = 1;
                }
                free(c);
            } else if (k >= 32 && k < 127) {
                char ch = (char)k;
                ret = ta_insert(buf, size, &cur, &len, &ch, 1);
            } else {
                u->key = k;                          /* অন্য কী অ্যাপের জন্য */
            }
            len = (int)strlen(buf);
        }
        u->tb_cur = cur;
        u->auto_tick = 1;
        /* কার্সর দেখা যাক: সারি আর পাশ */
        r = ta_row_of(buf, cur);
        if (r < ta_top) ta_top = r;
        if (r >= ta_top + rows) ta_top = r - rows + 1;
        {
            int ls = ta_line_start(buf, cur), cx = tw_n(buf + ls, cur - ls);
            if (cx - ta_xoff > w - 14) ta_xoff = cx - (w - 14) + 40;
            if (cx < ta_xoff) ta_xoff = cx > 40 ? cx - 40 : 0;
        }
    }
    ui_sunken(u->s, x, y, w, h, t->field);
    gfx_set_clip(u->s, x + 3, y + 2, w - 6, h - 4);
    pos = ta_row_start(buf, len, ta_top);
    for (r = 0; r < rows && pos <= len; r++) {
        int e = ta_line_end(buf, pos, len), n = e - pos;
        if (n > (int)sizeof(tmp) - 1) n = (int)sizeof(tmp) - 1;
        memcpy(tmp, buf + pos, (size_t)n);
        tmp[n] = '\0';
        gfx_text(u->s, NULL, x + 5 - ta_xoff, y + 3 + r * lh, tmp, t->field_text);
        if (u->focus == id && u->blink && u->tb_cur >= pos && u->tb_cur <= e)
            gfx_fill_rect(u->s, x + 5 - ta_xoff + tw_n(buf + pos, u->tb_cur - pos), y + 4 + r * lh, 2, lh - 3, dark3d.field_text);
        if (e >= len) break;
        pos = e + 1;
    }
    gfx_reset_clip(u->s);
    return ret;
}

int ui_do_vscroll(ui_ctx *u, int x, int y, int w, int h, int *pos, int total, int page)
{
    int id = ++u->id, old = *pos, track = h - 2 * w, th, ty, maxpos = total - page;
    int st;
    const struct ui_theme *t = &dark3d;
    if (maxpos < 0) maxpos = 0;
    /* ওপর-নিচের তীর-বোতাম */
    ++u->id;
    if (button_logic(u, id + 1, x, y, w, w, &st)) (*pos)--;
    ui_button(u->s, x, y, w, w, NULL, st);
    gfx_fill_triangle(u->s, x + w / 2, y + 5, x + 4, y + w - 6, x + w - 5, y + w - 6, t->text);
    ++u->id;
    if (button_logic(u, id + 2, x, y + h - w, w, w, &st)) (*pos)++;
    ui_button(u->s, x, y + h - w, w, w, NULL, st);
    gfx_fill_triangle(u->s, x + w / 2, y + h - 6, x + 4, y + h - w + 5, x + w - 5, y + h - w + 5, t->text);
    ui_sunken(u->s, x, y + w, w, track, t->dark2);
    th = total > 0 ? track * page / (total > page ? total : page) : track;
    if (th < 16) th = 16;
    if (th > track) th = track;
    ty = y + w + (maxpos > 0 ? (track - th) * *pos / maxpos : 0);
    if (ui_hover(u, x, ty, w, th) && u->pressed) { u->active = id; u->drag_off = u->my - ty; }
    else if (ui_hover(u, x, y + w, w, track) && u->pressed) *pos += u->my < ty ? -page : page;
    if (u->active == id && (u->buttons & GFX_BUTTON_LEFT) && track > th)
        *pos = (int)((long)(u->my - u->drag_off - y - w) * maxpos / (track - th));
    if (*pos > maxpos) *pos = maxpos;
    if (*pos < 0) *pos = 0;
    ty = y + w + (maxpos > 0 ? (track - th) * *pos / maxpos : 0);
    ui_panel(u->s, x, ty, w, th, u->active == id ? t->face_down : t->face, 1);
    return *pos != old;
}

/* ধাপ ৩৬ঠ: বাঁ পাশের পাতা-তালিকা — আঁকা Settings-এর আগের মতোই (বাছাই = select, হোভার = face_hover) */
int ui_do_nav(ui_ctx *u, int x, int y, int w, int step, int h, const char *const *items, int n, int *sel)
{
    const struct ui_theme *t = ui_theme_get();
    int id = ++u->id, i, old = *sel;
    if (u->kgoto == id) { u->focus = id; u->kgoto = 0; }
    else if (u->want_focus == 2 && u->focus == 0 && !u->no_tabnav) { u->want_focus = 0; u->focus = id; }
    kb_note(u, id);
    for (i = 0; i < n; i++)
        if (ui_clicked(u, x, y + i * step, w, h)) { *sel = i; u->focus = id; u->focus_claimed = 1; }
    if (u->focus == id && u->key && !u->block && n > 0) {
        int k = u->key;
        if (k == GFX_KEY_UP) { u->key = 0; if (*sel > 0) (*sel)--; }
        else if (k == GFX_KEY_DOWN) { u->key = 0; if (*sel < n - 1) (*sel)++; }
        else if (k == GFX_KEY_HOME) { u->key = 0; *sel = 0; }
        else if (k == GFX_KEY_END) { u->key = 0; *sel = n - 1; }
        else if (k == '\t') { u->key = 0; kb_tab(u); }
        else if (k == GFX_KEY_RIGHT || k == '\n' || k == '\r') {   /* পাতার ভেতরে — প্রথম উইজেট */
            u->key = 0;
            u->focus = 0;
            u->want_focus = 2;
            u->need_frame = 1;
        }
    }
    if (*sel < 0) *sel = 0;
    if (*sel >= n) *sel = n - 1;
    for (i = 0; i < n; i++) {
        int by = y + i * step;
        if (i == *sel) gfx_fill_rect(u->s, x, by, w, h, t->select);
        else if (ui_hover(u, x, by, w, h)) gfx_fill_rect(u->s, x, by, w, h, t->face_hover);
        ui_label(u->s, x + 10, by + 7, items[i], t->text);
    }
    if (u->focus == id && *sel >= 0) focus_ring(u, x, y + *sel * step, w, h);
    return *sel != old;
}

int ui_do_list(ui_ctx *u, int x, int y, int w, int h, const char *const *items, int n, int *sel, int *top)
{
    int id = ++u->id, rowh = 20, vis = (h - 4) / rowh, sb = n > vis ? 16 : 0, i, ret = 0, old = *sel;
    int over = ui_hover(u, x, y, w - sb, h);
    const struct ui_theme *t = &dark3d;
    take_focus(u, id, over);
    if (over && u->pressed) {
        int r = (u->my - y - 2) / rowh + *top;
        if (r >= 0 && r < n) {
            *sel = r;
            if (u->dclick) ret = 2;
        }
        u->focus_claimed = 1;
    }
    if (over && u->wheel) *top += u->wheel * 3;
    if (u->focus == id && u->key && !u->block) {
        int k = u->key;
        u->key = 0;
        if (k == GFX_KEY_UP) (*sel)--;
        else if (k == GFX_KEY_DOWN) (*sel)++;
        else if (k == GFX_KEY_PAGE_UP) *sel -= vis;
        else if (k == GFX_KEY_PAGE_DOWN) *sel += vis;
        else if (k == GFX_KEY_HOME) *sel = 0;
        else if (k == GFX_KEY_END) *sel = n - 1;
        else if (k == '\n' && *sel >= 0) ret = 2;
        else if (k == '\t') kb_tab(u);                  /* ধাপ ৩৪চ */
        else u->key = k;
        if (*sel >= n) *sel = n - 1;
        if (*sel < 0 && n > 0) *sel = 0;
        if (*sel >= 0 && *sel < *top) *top = *sel;
        if (*sel >= *top + vis) *top = *sel - vis + 1;
    }
    if (*top > n - vis) *top = n - vis;
    if (*top < 0) *top = 0;
    ui_sunken(u->s, x, y, w - sb, h, t->field);
    gfx_set_clip(u->s, x + 2, y + 2, w - sb - 4, h - 4);
    for (i = 0; i < vis + 1 && *top + i < n; i++) {
        int r = *top + i, ry = y + 2 + i * rowh;
        if (r == *sel) gfx_fill_rect(u->s, x + 2, ry, w - sb - 4, rowh, t->select);
        if (r == *sel && u->focus == id) gfx_rect(u->s, x + 2, ry, w - sb - 4, rowh, t->accent);
        gfx_text(u->s, list_font, x + 6, ry + 2, items[r], r == *sel ? GFX_WHITE : t->field_text);
    }
    gfx_reset_clip(u->s);
    if (sb) ui_do_vscroll(u, x + w - sb, y, sb, h, top, n, vis);
    if (!ret && *sel != old) ret = 1;
    return ret;
}

int ui_do_slider(ui_ctx *u, int x, int y, int w, int *value, int min, int max)
{
    int id = ++u->id, old = *value, kx;
    const struct ui_theme *t = &dark3d;
    if (max <= min) max = min + 1;
    if (ui_hover(u, x, y, w, 20) && u->pressed) u->active = id;
    if (u->active == id && (u->buttons & GFX_BUTTON_LEFT))
        *value = min + (int)((long)(u->mx - x - 5) * (max - min) / (w - 10));
    if (*value < min) *value = min;
    if (*value > max) *value = max;
    ui_sunken(u->s, x, y + 8, w, 5, t->dark2);
    kx = x + 5 + (int)((long)(*value - min) * (w - 10) / (max - min));
    ui_panel(u->s, kx - 5, y, 11, 20, u->active == id ? t->face_down : t->face_hover, 1);
    return *value != old;
}

/* ---------- মেনু-ফিতা ---------- */

int ui_shortcut_key(const char *sc)
{
    if (!sc || !sc[0]) return 0;
    if (!strncmp(sc, "Ctrl+", 5) && sc[5] && !sc[6]) {
        char c = sc[5];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c >= 'A' && c <= 'Z') return c - 'A' + 1;
        return 0;
    }
    if (sc[0] == 'F' && sc[1] >= '1' && sc[1] <= '9') {
        int n = atoi(sc + 1);
        if (n >= 1 && n <= 12) return GFX_KEY_F1 + n - 1;
    }
    if (!strcmp(sc, "Del")) return GFX_KEY_DELETE;
    if (!strcmp(sc, "Esc")) return GFX_KEY_ESC;
    return 0;
}

static int menu_title_x(ui_ctx *u, int k)
{
    int i, x = u->mb_x + 4;
    for (i = 0; i < k; i++) x += gfx_text_width(NULL, u->mb[i].title) + 16;
    return x;
}

static void menu_drop_rect(ui_ctx *u, int m, int *x, int *y, int *w, int *h)
{
    const struct ui_menu *mm = &u->mb[m];
    int i, lw = 0, sw = 0, hh = 6;
    for (i = 0; i < mm->n; i++) {
        const struct ui_menuitem *it = &mm->items[i];
        if (!strcmp(it->label, "-")) { hh += 8; continue; }
        if (gfx_text_width(NULL, it->label) > lw) lw = gfx_text_width(NULL, it->label);
        if (it->shortcut && gfx_text_width(NULL, it->shortcut) > sw) sw = gfx_text_width(NULL, it->shortcut);
        hh += 22;
    }
    *x = menu_title_x(u, m);
    *y = u->mb_y + UI_MENUBAR_H;
    *w = lw + sw + 48;
    *h = hh;
    if (*x + *w > u->w) *x = u->w - *w;
    if (*x < 0) *x = 0;
}

/* (মাউস) কোন আইটেমের ওপরে: index, নইলে -1 */
static int menu_item_at(ui_ctx *u, int m, int px, int py)
{
    int x, y, w, h, i, yy;
    menu_drop_rect(u, m, &x, &y, &w, &h);
    if (px < x || px >= x + w || py < y || py >= y + h) return -1;
    yy = y + 3;
    for (i = 0; i < u->mb[m].n; i++) {
        int ih = !strcmp(u->mb[m].items[i].label, "-") ? 8 : 22;
        if (py >= yy && py < yy + ih) return ih == 8 ? -1 : i;
        yy += ih;
    }
    return -1;
}

static int menu_next_item(ui_ctx *u, int m, int from, int dir)
{
    int n = u->mb[m].n, i, k = from;
    for (i = 0; i < n; i++) {
        k = (k + dir + n) % n;
        if (strcmp(u->mb[m].items[k].label, "-")) return k;
    }
    return from;
}

int ui_menubar(ui_ctx *u, int x, int y, int w, const struct ui_menu *menus, int n)
{
    const struct ui_theme *t = &dark3d;
    int i, result = 0, on_bar = u->mx >= x && u->mx < x + w && u->my >= y && u->my < y + UI_MENUBAR_H;
    u->mb = menus;
    u->mb_n = n;
    u->mb_x = x;
    u->mb_y = y;
    /* শর্টকাট (মেনু বন্ধ থাকলে) */
    if (!u->mb_open && u->key) {
        int m, k;
        if (u->key == GFX_KEY_F10 && n > 0) {
            u->mb_open = 1;
            u->mb_item = menu_next_item(u, 0, -1, 1);
            u->key = 0;
        }
        for (m = 0; m < n && u->key; m++)
            for (k = 0; k < menus[m].n; k++)
                if (menus[m].items[k].shortcut && ui_shortcut_key(menus[m].items[k].shortcut) == u->key) {
                    result = menus[m].items[k].id;
                    u->key = 0;
                    break;
                }
    }
    /* মাউস */
    if (on_bar) {
        int over = -1;
        for (i = 0; i < n; i++) {
            int tx = menu_title_x(u, i), tw = gfx_text_width(NULL, menus[i].title) + 16;
            if (u->mx >= tx - 4 && u->mx < tx - 4 + tw) over = i;
        }
        if (u->pressed) {
            if (over >= 0 && u->mb_open != over + 1) { u->mb_open = over + 1; u->mb_item = -1; }
            else u->mb_open = 0;
            u->pressed = 0;
            u->block = 1;
        } else if (u->mb_open && over >= 0 && u->mb_open != over + 1) {
            u->mb_open = over + 1;
            u->mb_item = -1;
        }
    } else if (u->mb_open) {
        int m = u->mb_open - 1, it = menu_item_at(u, m, u->mx, u->my);
        if (it >= 0) u->mb_item = it;
        if ((u->released || u->pressed) && it >= 0) {
            if (u->released) { result = menus[m].items[it].id; u->mb_open = 0; }
        } else if (u->pressed && it < 0) {
            int dx, dy, dw, dh;
            menu_drop_rect(u, m, &dx, &dy, &dw, &dh);
            if (!(u->mx >= dx && u->mx < dx + dw && u->my >= dy && u->my < dy + dh)) u->mb_open = 0;
        }
        u->block = 1;
    }
    /* কীবোর্ড (মেনু খোলা) */
    if (u->mb_open && u->key) {
        int m = u->mb_open - 1, k = u->key;
        u->key = 0;
        if (k == GFX_KEY_ESC || k == GFX_KEY_F10) u->mb_open = 0;
        else if (k == GFX_KEY_DOWN) u->mb_item = menu_next_item(u, m, u->mb_item, 1);
        else if (k == GFX_KEY_UP) u->mb_item = menu_next_item(u, m, u->mb_item < 0 ? 0 : u->mb_item, -1);
        else if (k == GFX_KEY_RIGHT || k == GFX_KEY_LEFT) {
            m = (m + (k == GFX_KEY_RIGHT ? 1 : n - 1)) % n;
            u->mb_open = m + 1;
            u->mb_item = menu_next_item(u, m, -1, 1);
        } else if (k == '\n' && u->mb_item >= 0) {
            result = menus[m].items[u->mb_item].id;
            u->mb_open = 0;
        }
    }
    if (u->mb_open) u->block = 1;
    if (result) u->block = 1;
    /* ফিতা আঁকা */
    gfx_fill_rect(u->s, x, y, w, UI_MENUBAR_H - 1, t->menubar);
    gfx_hline(u->s, x, y + UI_MENUBAR_H - 1, w, t->dark);
    for (i = 0; i < n; i++) {
        int tx = menu_title_x(u, i), tw = gfx_text_width(NULL, menus[i].title) + 16;
        int hov = on_bar && u->mx >= tx - 4 && u->mx < tx - 4 + tw;
        if (u->mb_open == i + 1) ui_sunken(u->s, tx - 4, y + 1, tw, UI_MENUBAR_H - 2, t->face_down);
        else if (hov) ui_panel(u->s, tx - 4, y + 1, tw, UI_MENUBAR_H - 2, t->face_hover, 1);
        gfx_text(u->s, NULL, tx + 4, y + (UI_MENUBAR_H - FH) / 2, menus[i].title, t->text);
    }
    return result;
}

static void draw_menu_overlay(ui_ctx *u)
{
    const struct ui_theme *t = &dark3d;
    int m, x, y, w, h, i, yy;
    if (!u->mb_open || !u->mb || u->mb_open > u->mb_n) return;
    m = u->mb_open - 1;
    menu_drop_rect(u, m, &x, &y, &w, &h);
    ui_panel(u->s, x, y, w, h, t->face, 1);
    yy = y + 3;
    for (i = 0; i < u->mb[m].n; i++) {
        const struct ui_menuitem *it = &u->mb[m].items[i];
        if (!strcmp(it->label, "-")) {
            ui_separator(u->s, x + 4, yy + 3, w - 8);
            yy += 8;
            continue;
        }
        ui_menu_item(u->s, x + 3, yy, w - 6, 22, it->label, i == u->mb_item);
        if (it->shortcut)
            gfx_text(u->s, NULL, x + w - 10 - gfx_text_width(NULL, it->shortcut), yy + 3, it->shortcut,
                     i == u->mb_item ? GFX_WHITE : t->text_dim);
        yy += 22;
    }
}

/* ================= ধাপ ১৪খ: ডায়ালগ ================= */

struct dlg {
    ui_ctx u;
    gfx_surface *snap;
    int x, y, w, h;
};

static void dlg_open(struct dlg *d, int w, int h)
{
    gfx_surface *scr = gfx_screen();
    ui_init(&d->u);
    ui_ask_before_close(&d->u, 1);
    d->snap = gfx_surface_new(scr->w, scr->h);
    if (d->snap) {
        if (last_frame && last_frame->w == scr->w && last_frame->h == scr->h)
            gfx_blit(d->snap, 0, 0, last_frame, 0, 0, -1, -1);
        else
            gfx_blit(d->snap, 0, 0, scr, 0, 0, -1, -1);
    }
    d->w = w;
    d->h = h;
}

/* প্রতি ফ্রেমে: পেছনের ছবি (একটু অন্ধকার), তারপর ডায়ালগের ফ্রেম আর শিরোনাম */
static void dlg_frame(struct dlg *d, const char *title)
{
    const struct ui_theme *t = &dark3d;
    gfx_surface *s = d->u.s;
    if (d->w > d->u.w - 8) d->w = d->u.w - 8;
    if (d->h > d->u.h - 8) d->h = d->u.h - 8;
    d->x = (d->u.w - d->w) / 2;
    d->y = (d->u.h - d->h) / 2;
    if (d->snap) gfx_blit(s, 0, 0, d->snap, 0, 0, -1, -1);
    else gfx_clear(s, t->window_bg);
    gfx_fill_rect_alpha(s, 0, 0, d->u.w, d->u.h, GFX_RGBA(0, 0, 0, 90));
    if (t->flat) {                               /* ধাপ ৩৩গ: Modern — Win11-এর dialog: গোল, সমতল */
        int r = t->radius ? t->radius : 8;
        /* ধাপ ৩৩ঙ: ছোট জানালায় (যেমন কপির অগ্রগতি) বাক্স প্রায় পুরোটা নেয় — তখন জানালাটাই dialog:
         * ফ্রেম/অন্ধকার পর্দা ছাড়া পুরো জানালা জুড়ে, যেন জানালার ভেতরে আরেক জানালা না দেখায় */
        if (d->w > d->u.w * 7 / 10 || d->h > d->u.h * 6 / 10) {
            d->x = 0; d->y = 0; d->w = d->u.w; d->h = d->u.h;
            gfx_fill_rect(s, 0, 0, d->u.w, d->u.h, t->window_bg);
            gfx_fill_rect(s, 0, d->h - 52, d->w, 52, t->face);
            gfx_hline(s, 0, d->h - 52, d->w, t->line);
            gfx_text(s, NULL, 16, 10, title ? title : "", t->text);
            return;
        }
        /* নরম ছায়া: সত্যিকারের alpha মেশানো (আগের সরু কালো রেখাগুলো নয়) */
        {
            int i;
            for (i = 1; i <= 5; i++)
                gfx_fill_rect_alpha(s, d->x - i + 2, d->y - i + 4, d->w + 2 * i - 4, d->h + 2 * i - 4, GFX_RGBA(0, 0, 0, 9));
        }
        gfx_fill_round_rect(s, d->x, d->y, d->w, d->h, r, t->window_bg);
        gfx_round_rect(s, d->x, d->y, d->w, d->h, r, t->line);
        gfx_fill_rect(s, d->x + 1, d->y + d->h - 52, d->w - 2, 44, t->face);     /* বোতামের সারি */
        gfx_fill_round_rect(s, d->x + 1, d->y + d->h - 16, d->w - 2, 15, r, t->face);
        gfx_set_clip(s, d->x + 3, d->y + 3, d->w - 6, 24);
        gfx_text(s, NULL, d->x + 16, d->y + 10, title ? title : "", t->text);
        gfx_reset_clip(s);
        return;
    }
    ui_panel(s, d->x, d->y, d->w, d->h, t->face, 1);
    gfx_gradient_v(s, d->x + 3, d->y + 3, d->w - 6, 22, t->title_a1, t->title_a2);
    gfx_set_clip(s, d->x + 3, d->y + 3, d->w - 6, 22);
    gfx_text(s, NULL, d->x + 10, d->y + 6, title ? title : "", dark3d.text);
    gfx_reset_clip(s);
}

static void dlg_close(struct dlg *d)
{
    if (d->snap) {
        gfx_blit(gfx_screen(), 0, 0, d->snap, 0, 0, -1, -1);
        /* পরের ডায়ালগের পেছনে যেন এই ডায়ালগের ছবি না থাকে */
        if (last_frame && last_frame->w == d->snap->w && last_frame->h == d->snap->h)
            gfx_blit(last_frame, 0, 0, d->snap, 0, 0, -1, -1);
        gfx_surface_free(d->snap);
    }
    gfx_present();
    force_frame = 1;
}

/* বার্তা-বাক্সের ছোট চিহ্ন */
static void mb_symbol(gfx_surface *s, int x, int y, int type)
{
    /* ধাপ ৩৩গ: আসল আইকন (/usr/share/icons/dialog-*.png) — না থাকলে নিচের আঁকা চিহ্ন */
    {
        gfx_surface *img = ui_icon_image((type & UI_MB_ERROR) ? "dialog-error" : (type & UI_MB_WARN) ? "dialog-warning" :
                                         (type & UI_MB_QUESTION) ? "dialog-question" : "dialog-info", 32);
        if (img) {
            gfx_blit_alpha(s, x, y, img, 0, 0, img->w, img->h);
            return;
        }
    }
    uint32_t c = (type & UI_MB_ERROR) ? GFX_RGB(200, 50, 50) : (type & UI_MB_WARN) ? GFX_RGB(220, 170, 40)
               : (type & UI_MB_QUESTION) ? GFX_RGB(85, 120, 170) : GFX_RGB(85, 93, 80);
    const char *ch = (type & UI_MB_ERROR) ? "x" : (type & UI_MB_WARN) ? "!" : (type & UI_MB_QUESTION) ? "?" : "i";
    if (type & UI_MB_WARN) {
        gfx_fill_triangle(s, x + 16, y + 1, x + 1, y + 30, x + 31, y + 30, c);
        gfx_text(s, NULL, x + 12, y + 12, ch, GFX_BLACK);
    } else {
        gfx_fill_circle(s, x + 16, y + 16, 15, c);
        gfx_circle(s, x + 16, y + 16, 15, GFX_RGB(220, 220, 220));
        gfx_text(s, NULL, x + 12, y + 8, ch, GFX_WHITE);
    }
}

int ui_msgbox(const char *title, const char *text, int type)
{
    return ui_msgbox_ex(title, text, type, NULL);
}

/* ধাপ ৩৩গ: নিজের বোতামের নাম (labels[0..2], NULL = সাধারণ নাম) — ফেরত তবুও UI_YES/UI_NO/UI_CANCEL
 * (প্রথম/দ্বিতীয়/তৃতীয় বোতাম), যেমন Replace / Skip / Stop */
int ui_msgbox_ex(const char *title, const char *text, int type, const char *const *labels)
{
    static const char *const names[4][3] = {
        { "OK", NULL, NULL }, { "OK", "Cancel", NULL }, { "Yes", "No", NULL }, { "Yes", "No", "Cancel" }
    };
    static const int vals[4][3] = {
        { UI_OK, 0, 0 }, { UI_OK, UI_CANCEL, 0 }, { UI_YES, UI_NO, 0 }, { UI_YES, UI_NO, UI_CANCEL }
    };
    struct dlg d;
    int kind = type & 3, nb = kind == 0 ? 1 : kind == 3 ? 3 : 2, icon = (type & 0xF0) != 0;
    int lines = 1, longest = 0, cur = 0, answer = -1, i;
    const char *p;
    if (!text) text = "";
    for (p = text; *p; p++) {                    /* লাইন গোনা (৭০ অক্ষরে ভাঙা) */
        if (*p == '\n' || cur >= 70) { lines++; cur = 0; if (*p == '\n') continue; }
        cur++;
        if (cur > longest) longest = cur;
    }
    dlg_open(&d, (longest * FW + 60 + (icon ? 48 : 0)) > nb * 92 + 30 ? longest * FW + 60 + (icon ? 48 : 0) : nb * 92 + 30,
             lines * 18 + 100);
    if (d.w < 300) d.w = 300;
    while (answer < 0 && ui_run(&d.u)) {
        int tx, ty, bx;
        dlg_frame(&d, title);
        tx = d.x + 20 + (icon ? 48 : 0);
        ty = d.y + 44;
        if (icon) mb_symbol(d.u.s, d.x + 18, d.y + 40, type);
        {
            char line[80];
            int n = 0;
            for (p = text;; p++) {
                if (*p == '\n' || *p == '\0' || n >= 70) {
                    line[n] = '\0';
                    gfx_text(d.u.s, NULL, tx, ty, line, dark3d.text);
                    ty += 18;
                    n = 0;
                    if (*p == '\0') break;
                    if (*p == '\n') continue;
                }
                line[n++] = *p;
            }
        }
        bx = d.x + d.w - nb * 92 - 10;
        for (i = 0; i < nb; i++)
            if (ui_do_button(&d.u, bx + i * 92, d.y + d.h - 40, 84, 28,
                             labels && labels[i] ? labels[i] : names[kind][i])) answer = vals[kind][i];
        if (d.u.key == '\n') answer = vals[kind][0];
        else if (d.u.key == GFX_KEY_ESC) answer = kind == 0 ? UI_OK : kind == 2 ? UI_NO : UI_CANCEL;
        else if ((d.u.key == 'y' || d.u.key == 'Y') && kind >= 2) answer = UI_YES;
        else if ((d.u.key == 'n' || d.u.key == 'N') && kind >= 2) answer = UI_NO;
        if (d.u.closing) { close_flag = 1; answer = kind == 0 ? UI_OK : kind == 2 ? UI_NO : UI_CANCEL; }
    }
    if (answer < 0) answer = UI_CANCEL;
    dlg_close(&d);
    return answer;
}

/* ধাপ ২৪খ: নিজের ছোট উইন্ডোতে বার্তা — যে প্রোগ্রামের আর কোনো উইন্ডো নেই (deldlg ইত্যাদি)।
 * ui_msgbox উইন্ডোর ভেতরে আরেকটা বাক্স আঁকে; এটা উইন্ডোটাই বাক্স: শিরোনাম = title,
 * মাপ লেখা অনুযায়ী। gfx_init_window আর gfx_quit নিজেই করে। ফেরত ui_msgbox-এর মতো। */
int ui_msgbox_window(const char *title, const char *text, int type)
{
    static const char *const names[4][3] = {
        { "OK", NULL, NULL }, { "OK", "Cancel", NULL }, { "Yes", "No", NULL }, { "Yes", "No", "Cancel" }
    };
    static const int vals[4][3] = {
        { UI_OK, 0, 0 }, { UI_OK, UI_CANCEL, 0 }, { UI_YES, UI_NO, 0 }, { UI_YES, UI_NO, UI_CANCEL }
    };
    ui_ctx u;
    char lines[12][96];
    int kind = type & 3, nb = kind == 0 ? 1 : kind == 3 ? 3 : 2, icon = (type & 0xF0) != 0;
    int nl = 0, n = 0, longest = 0, w, h, answer = -1, i;
    const char *p;
    if (!text) text = "";
    for (p = text;; p++) {                       /* লাইনে ভাগ (৯০ অক্ষরে ভাঙা) */
        if (*p == '\n' || *p == '\0' || n >= 90) {
            if (nl < 12) { lines[nl][n] = '\0'; nl++; }
            n = 0;
            if (*p == '\0') break;
            if (*p == '\n') continue;
        }
        if (nl < 12) lines[nl][n++] = *p;
    }
    for (i = 0; i < nl; i++) {
        int tw = gfx_text_width(NULL, lines[i]);
        if (tw > longest) longest = tw;
    }
    w = longest + 50 + (icon ? 48 : 0);
    if (w < nb * 92 + 30) w = nb * 92 + 30;
    if (w < 320) w = 320;
    h = nl * 20 + 80;
    if (h < 120) h = 120;
    if (gfx_init_window(title ? title : "", w, h) < 0) return UI_CANCEL;   /* লেখা মেপে ঠিক মাপে */
    ui_init(&u);
    u.want_focus = 1;
    ui_ask_before_close(&u, 1);
    while (answer < 0 && ui_run(&u)) {
        int tx = 20 + (icon ? 48 : 0), ty = 20, bx;
        gfx_clear(u.s, dark3d.face);
        if (icon) mb_symbol(u.s, 18, 16, type);
        for (i = 0; i < nl; i++, ty += 20) gfx_text(u.s, NULL, tx, ty, lines[i], dark3d.text);
        bx = u.w - nb * 92 - 10;
        for (i = 0; i < nb; i++)
            if (ui_do_button(&u, bx + i * 92, u.h - 40, 84, 28, names[kind][i])) answer = vals[kind][i];
        if (u.key == '\n') answer = vals[kind][0];
        else if (u.key == GFX_KEY_ESC) answer = kind == 0 ? UI_OK : kind == 2 ? UI_NO : UI_CANCEL;
        else if ((u.key == 'y' || u.key == 'Y') && kind >= 2) answer = UI_YES;
        else if ((u.key == 'n' || u.key == 'N') && kind >= 2) answer = UI_NO;
        if (u.closing) answer = kind == 0 ? UI_OK : kind == 2 ? UI_NO : UI_CANCEL;
    }
    if (answer < 0) answer = UI_CANCEL;
    gfx_quit();
    return answer;
}

int ui_inputbox(const char *title, const char *prompt, char *buf, int size)
{
    struct dlg d;
    int answer = -1;
    dlg_open(&d, 420, 140);
    d.u.want_focus = 1;
    while (answer < 0 && ui_run(&d.u)) {
        int r;
        dlg_frame(&d, title);
        gfx_text(d.u.s, NULL, d.x + 16, d.y + 38, prompt ? prompt : "", dark3d.text);
        r = ui_do_textbox(&d.u, d.x + 16, d.y + 60, d.w - 32, buf, size);
        if (r == 2) answer = 1;
        if (ui_do_button(&d.u, d.x + d.w - 192, d.y + d.h - 40, 84, 28, "OK")) answer = 1;
        if (ui_do_button(&d.u, d.x + d.w - 100, d.y + d.h - 40, 84, 28, "Cancel")) answer = 0;
        if (d.u.key == GFX_KEY_ESC) answer = 0;
        if (d.u.key == '\n') answer = 1;
        if (d.u.closing) { close_flag = 1; answer = 0; }
    }
    if (answer < 0) answer = 0;
    dlg_close(&d);
    return answer;
}

/* ধাপ ১৯ছ: secret চাওয়া; confirm = 1 হলে দুবার (মিলতে হবে) */
int ui_passwordbox(const char *title, const char *prompt, char *buf, int size, int confirm)
{
    struct dlg d;
    char again[256] = "";
    int answer = -1, bad = 0;
    dlg_open(&d, 420, confirm ? 200 : 150);
    d.u.want_focus = 1;
    buf[0] = '\0';
    while (answer < 0 && ui_run(&d.u)) {
        int r1, r2 = 0, ok = 0, yy;
        dlg_frame(&d, title);
        gfx_text(d.u.s, NULL, d.x + 16, d.y + 38, prompt ? prompt : "Secret:", dark3d.text);
        r1 = ui_do_password(&d.u, d.x + 16, d.y + 58, d.w - 32, buf, size);
        yy = d.y + 88;
        if (confirm) {
            gfx_text(d.u.s, NULL, d.x + 16, yy, "Again:", dark3d.text);
            r2 = ui_do_password(&d.u, d.x + 16, yy + 20, d.w - 32, again, (int)sizeof(again));
            yy += 50;
            if (r1 == 2) ui_focus_next(&d.u);
        }
        if (bad) gfx_text(d.u.s, NULL, d.x + 16, yy, bad == 1 ? "The two are not the same." : "Write something first.",
                          GFX_RGB(240, 110, 100));
        if (ui_do_button(&d.u, d.x + d.w - 192, d.y + d.h - 40, 84, 28, "OK")) ok = 1;
        if (ui_do_button(&d.u, d.x + d.w - 100, d.y + d.h - 40, 84, 28, "Cancel")) answer = 0;
        if ((confirm ? r2 : r1) == 2 || d.u.key == '\n') ok = 1;
        if (d.u.key == GFX_KEY_ESC) answer = 0;
        if (d.u.closing) { close_flag = 1; answer = 0; }
        if (ok && answer < 0) {
            if (!buf[0]) bad = 2;
            else if (confirm && strcmp(buf, again)) { bad = 1; again[0] = '\0'; }
            else answer = 1;
            ui_redraw(&d.u);
        }
    }
    memset(again, 0, sizeof(again));
    if (answer < 0) answer = 0;
    if (!answer) memset(buf, 0, (size_t)size);
    dlg_close(&d);
    return answer;
}

/* ধাপ ১৯ছ: ডান-ক্লিকের মেনু (x, y = উইন্ডোর ভেতরে, সাধারণত u.mx/u.my)। বাছাই করা আইটেমের
 * id ফেরত, বাইরে ক্লিক বা Esc = 0। id < 0 = ধূসর (চাপা যায় না), label "-" = রেখা */
/* ধাপ ৩৬ঙ: Windows 11-ধাঁচ (rozglyph) — গোল কোণ, পেছনের জানালার ঝাপসা ছবি (Acrylic), ছায়া, সারিতে আইকন
 * (লেখা দেখে: New, Copy, Paste, Delete, Settings …); কাজ আগের মতো (কী, Esc, বাইরে ক্লিক, ধূসর সারি) */
/* ধাপ ৩৬ব: নিচে জায়গা না থাকলে মেনু ক্লিকের ওপরে খোলে (Windows-এর মতো), আর জানালার চেয়ে লম্বা
 * মেনু জানালার ভেতরে থেকে চাকা / তীর-কী দিয়ে সরে (ওপরে-নিচে ছোট তীর) — আগে নিচের সারিগুলো জানালা আর
 * পর্দার বাইরে চলে যেত, চাপা যেত না */
int ui_popup_menu(const struct ui_menuitem *items, int n, int x, int y)
{
    struct dlg d;
    gfx_surface *acr = NULL;
    int answer = -1, sel = -1, w = 200, h = 2 * UG_MENU_PAD, i, first = 1, apx = -1, apy = -1;
    int full_h, sc = 0;                          /* ৩৬ব: পুরো মেনুর উচ্চতা, সরানো (পিক্সেল) */
    for (i = 0; i < n; i++) {
        int tw;
        if (!strcmp(items[i].label, "-")) { h += UG_MENU_SEP; continue; }
        h += UG_MENU_ROW;
        tw = ug_menu_width(items[i].label, items[i].shortcut, 0) + 2 * UG_MENU_PAD;
        if (tw > w) w = tw;
    }
    full_h = h;
    dlg_open(&d, w, h);
    while (answer < 0 && ui_run(&d.u)) {
        int px = x, py = y, yy, over = -1, maxsc;
        gfx_surface *s = d.u.s;
        h = full_h <= d.u.h - 4 ? full_h : d.u.h - 4;        /* ৩৬ব: জানালার চেয়ে বড় নয় */
        if (h < UG_MENU_ROW + 2 * UG_MENU_PAD) h = UG_MENU_ROW + 2 * UG_MENU_PAD;
        maxsc = full_h - h;
        if (px + w > d.u.w - 2) px = d.u.w - 2 - w;
        if (py + h > d.u.h - 2) py = y - h >= 2 ? y - h : d.u.h - 2 - h;   /* ৩৬ব: নিচে জায়গা নেই — ওপরে */
        if (px < 0) px = 0;
        if (py < 0) py = 0;
        if (maxsc > 0 && d.u.wheel) {            /* ৩৬ব: চাকায় সরানো */
            sc += d.u.wheel * UG_MENU_ROW;
            ui_redraw(&d.u);
        }
        if (d.snap) gfx_blit(s, 0, 0, d.snap, 0, 0, -1, -1);
        if (px != apx || py != apy) {            /* পেছনের ছবি ঝাপসা করে (জায়গা বদলালে আবার) */
            if (acr) gfx_surface_free(acr);
            acr = d.snap ? ug_menu_acrylic(d.snap, px, py, w, h) : NULL;
            apx = px; apy = py;
        }
        if (d.u.key == GFX_KEY_DOWN || d.u.key == GFX_KEY_UP) {
            int k, dir = d.u.key == GFX_KEY_DOWN ? 1 : -1;
            for (k = 0; k < n; k++) {
                sel = (sel + dir + n) % n;
                if (strcmp(items[sel].label, "-") && items[sel].id > 0) break;
            }
            if (maxsc > 0 && sel >= 0) {         /* ৩৬ব: বাছাই করা সারি দেখা যাক */
                int ry = UG_MENU_PAD;
                for (i = 0; i < sel; i++) ry += !strcmp(items[i].label, "-") ? UG_MENU_SEP : UG_MENU_ROW;
                if (ry - sc < UG_MENU_PAD) sc = ry - UG_MENU_PAD;
                if (ry + UG_MENU_ROW - sc > h - UG_MENU_PAD) sc = ry + UG_MENU_ROW - h + UG_MENU_PAD;
            }
        }
        if (sc > maxsc) sc = maxsc;
        if (sc < 0) sc = 0;
        yy = py + UG_MENU_PAD - sc;
        for (i = 0; i < n; i++) {
            int ih = !strcmp(items[i].label, "-") ? UG_MENU_SEP : UG_MENU_ROW;
            if (ih == UG_MENU_ROW && items[i].id > 0 && d.u.mx >= px && d.u.mx < px + w && d.u.my >= yy && d.u.my < yy + ih &&
                d.u.my >= py && d.u.my < py + h) over = i;
            yy += ih;
        }
        if (over >= 0) sel = over;
        if (d.u.key == '\n' && sel >= 0) answer = items[sel].id;
        if (d.u.key == GFX_KEY_ESC) answer = 0;
        /* প্রথম ফ্রেমের ঘটনা = যে ডান-ক্লিকে মেনু খুলেছে, সেটা গোনা নয় */
        if (!first && (d.u.pressed || d.u.rpressed)) {
            if (over >= 0 && d.u.pressed) answer = items[over].id;
            else if (!(d.u.mx >= px && d.u.mx < px + w && d.u.my >= py && d.u.my < py + h)) answer = 0;
        }
        if (d.u.closing) { close_flag = 1; answer = 0; }
        first = 0;
        ug_menu_frame(s, px, py, w, h, acr);
        if (maxsc > 0) gfx_set_clip(s, px, py + 2, w, h - 4);   /* ৩৬ব: শুধু মেনুর ভেতরে */
        yy = py + UG_MENU_PAD - sc;
        for (i = 0; i < n; i++) {
            if (!strcmp(items[i].label, "-")) {
                ug_menu_sep(s, px + UG_MENU_PAD, yy, w - 2 * UG_MENU_PAD);
                yy += UG_MENU_SEP;
                continue;
            }
            ug_menu_row(s, px + UG_MENU_PAD, yy, w - 2 * UG_MENU_PAD, items[i].label, items[i].shortcut,
                        i == sel && items[i].id > 0, items[i].id <= 0, 0, -2);
            yy += UG_MENU_ROW;
        }
        if (maxsc > 0) {                         /* ৩৬ব: আরও আছে — ওপরে/নিচে ছোট তীর */
            const struct ui_theme *t = ui_theme_get();
            int cx = px + w / 2;
            gfx_reset_clip(s);
            if (sc > 0) { gfx_line(s, cx - 4, py + 6, cx, py + 2, t->text_dim); gfx_line(s, cx, py + 2, cx + 4, py + 6, t->text_dim); }
            if (sc < maxsc) { gfx_line(s, cx - 4, py + h - 7, cx, py + h - 3, t->text_dim); gfx_line(s, cx, py + h - 3, cx + 4, py + h - 7, t->text_dim); }
        }
    }
    if (acr) gfx_surface_free(acr);
    if (answer < 0) answer = 0;
    dlg_close(&d);
    return answer;
}

/* ---------- ফাইল বাছাই ---------- */

#define FD_MAX 1024
struct fd_list {
    char *names[FD_MAX];
    const char *shown[FD_MAX];
    char isdir[FD_MAX];
    int n;
};

static void fd_free(struct fd_list *l)
{
    int i;
    for (i = 0; i < l->n; i++) free(l->names[i]);
    l->n = 0;
}

static int fd_cmp(const struct fd_list *l, int a, int b)
{
    if (l->isdir[a] != l->isdir[b]) return l->isdir[b] - l->isdir[a];
    return strcmp(l->names[a], l->names[b]);
}

static void fd_read(struct fd_list *l, const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int i, j;
    fd_free(l);
    if (!d) return;
    while ((e = readdir(d)) && l->n < FD_MAX) {
        char p[512], *nm;
        struct stat st;
        size_t len;
        if (!strcmp(e->d_name, ".") || e->d_name[0] == '\0') continue;
        if (e->d_name[0] == '.' && strcmp(e->d_name, "..")) continue;     /* লুকানো ফাইল বাদ */
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        len = strlen(e->d_name);
        nm = (char *)malloc(len + 2);
        if (!nm) break;
        strcpy(nm, e->d_name);
        l->isdir[l->n] = (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) || !strcmp(e->d_name, "..");
        if (l->isdir[l->n]) strcat(nm, "/");
        l->names[l->n++] = nm;
    }
    closedir(d);
    if (strcmp(dir, "/")) {                      /* ".." সবসময় ওপরে (readdir না দিলেও) */
        int have = 0;
        for (i = 0; i < l->n; i++) if (!strcmp(l->names[i], "../")) have = 1;
        if (!have && l->n < FD_MAX) { l->names[l->n] = strdup("../"); l->isdir[l->n] = 1; l->n++; }
    }
    for (i = 0; i < l->n; i++)                   /* সাধারণ বাছাই: ফোল্ডার আগে */
        for (j = i + 1; j < l->n; j++) {
            int up_i = !strcmp(l->names[i], "../"), up_j = !strcmp(l->names[j], "../");
            if (up_j || (!up_i && fd_cmp(l, i, j) > 0)) {
                char *t = l->names[i]; char td = l->isdir[i];
                l->names[i] = l->names[j]; l->isdir[i] = l->isdir[j];
                l->names[j] = t; l->isdir[j] = td;
            }
        }
    for (i = 0; i < l->n; i++) l->shown[i] = l->names[i];
}

/* dir + name → out (".." আর "." বুঝে) */
static void path_join(char *out, int size, const char *dir, const char *name)
{
    char tmp[512];
    if (name[0] == '/') snprintf(tmp, sizeof(tmp), "%s", name);
    else snprintf(tmp, sizeof(tmp), "%s/%s", strcmp(dir, "/") ? dir : "", name);
    /* সরলীকরণ: // . .. */
    {
        char *parts[64], *q, *save = tmp + 1;
        int np = 0, i, o = 0;
        while ((q = strtok_r(np == 0 ? save : NULL, "/", &save)) && np < 64) {
            if (!strcmp(q, ".")) continue;
            if (!strcmp(q, "..")) { if (np > 0) np--; continue; }
            parts[np++] = q;
        }
        if (size > 0) out[0] = '\0';
        for (i = 0; i < np && o < size - 1; i++) o += snprintf(out + o, (size_t)(size - o), "/%s", parts[i]);
        if (np == 0 && size > 1) strcpy(out, "/");
    }
}

static int is_dir(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

int ui_filedlg(const char *title, char *path, int size, int save)
{
    static struct fd_list l;
    struct dlg d;
    char dir[512], name[256], dirbox[512];
    int sel = -1, top = 0, answer = -1, reload = 1;
    if (path && path[0] && is_dir(path)) {
        path_join(dir, sizeof(dir), "/", path);
        name[0] = '\0';
    } else if (path && path[0] && strchr(path, '/')) {
        const char *sl = strrchr(path, '/');
        char tmp[512];
        snprintf(tmp, sizeof(tmp), "%.*s", (int)(sl - path), path);
        if (!tmp[0]) strcpy(tmp, "/");
        if (tmp[0] != '/') { char cwd[256]; getcwd(cwd, sizeof(cwd)); path_join(dir, sizeof(dir), cwd, tmp); }
        else path_join(dir, sizeof(dir), "/", tmp);
        snprintf(name, sizeof(name), "%s", sl + 1);
    } else {
        if (!getcwd(dir, sizeof(dir))) strcpy(dir, "/");
        snprintf(name, sizeof(name), "%s", path ? path : "");
    }
    dlg_open(&d, 600, 440);
    d.u.want_focus = 0;
    while (answer < 0 && ui_run(&d.u)) {
        int r, lx, ly, lw, lh, accept = 0;
        if (reload) {
            fd_read(&l, dir);
            snprintf(dirbox, sizeof(dirbox), "%s", dir);
            sel = -1;
            top = 0;
            reload = 0;
        }
        dlg_frame(&d, title);
        gfx_text(d.u.s, NULL, d.x + 14, d.y + 40, "Folder:", dark3d.text);
        r = ui_do_textbox(&d.u, d.x + 80, d.y + 36, d.w - 80 - 52, dirbox, sizeof(dirbox));
        if (r == 2) {
            char nd[512];
            path_join(nd, sizeof(nd), dir, dirbox);
            if (is_dir(nd)) { snprintf(dir, sizeof(dir), "%s", nd); reload = 1; }
            else ui_msgbox("Folder", "No such folder.", UI_MB_OK | UI_MB_ERROR);
        }
        if (ui_do_tool(&d.u, d.x + d.w - 46, d.y + 36, 32, UI_TEXTBOX_H, "up", 'u', NULL) && strcmp(dir, "/")) {
            char nd[512];
            path_join(nd, sizeof(nd), dir, "..");
            snprintf(dir, sizeof(dir), "%s", nd);
            reload = 1;
        }
        lx = d.x + 14; ly = d.y + 70; lw = d.w - 28; lh = d.h - 70 - 86;
        r = ui_do_list(&d.u, lx, ly, lw, lh, l.shown, l.n, &sel, &top);
        if (r && sel >= 0 && sel < l.n && !l.isdir[sel]) snprintf(name, sizeof(name), "%s", l.names[sel]);
        if (r == 2 && sel >= 0 && sel < l.n) {
            if (l.isdir[sel]) {
                char nd[512], nm[256];
                snprintf(nm, sizeof(nm), "%s", l.names[sel]);
                nm[strlen(nm) - 1] = '\0';
                path_join(nd, sizeof(nd), dir, nm);
                snprintf(dir, sizeof(dir), "%s", nd);
                reload = 1;
            } else {
                accept = 1;
            }
        }
        gfx_text(d.u.s, NULL, d.x + 14, d.y + d.h - 76, "Name:", dark3d.text);
        if (ui_do_textbox(&d.u, d.x + 80, d.y + d.h - 80, d.w - 94, name, sizeof(name)) == 2) accept = 1;
        if (ui_do_button(&d.u, d.x + d.w - 192, d.y + d.h - 40, 84, 28, save ? "Save" : "Open")) accept = 1;
        if (ui_do_button(&d.u, d.x + d.w - 100, d.y + d.h - 40, 84, 28, "Cancel")) answer = 0;
        if (d.u.key == GFX_KEY_ESC) answer = 0;
        if (d.u.key == '\n') accept = 1;              /* কোনো ঘরে ফোকাস নেই: Enter = Open/Save */
        if (d.u.closing) { close_flag = 1; answer = 0; }
        if (accept && name[0]) {
            char full[512];
            path_join(full, sizeof(full), dir, name);
            if (is_dir(full)) {
                snprintf(dir, sizeof(dir), "%s", full);
                name[0] = '\0';
                reload = 1;
            } else if (!save && access(full, F_OK) != 0) {
                ui_msgbox(title, "File not found.", UI_MB_OK | UI_MB_ERROR);
            } else if (save && access(full, F_OK) == 0 &&
                       ui_msgbox(title, "The file already exists.\nReplace it?", UI_MB_YESNO | UI_MB_WARN) != UI_YES) {
                /* না — আবার বাছাই */
            } else {
                snprintf(path, (size_t)size, "%s", full);
                answer = 1;
            }
        }
    }
    fd_free(&l);
    if (answer < 0) answer = 0;
    dlg_close(&d);
    if (answer == 1) ui_recent_add(path);       /* ধাপ ৩৮ঝ: Files-এর Home > Recent */
    return answer;
}

/* ধাপ ৩৮ঞ: অ্যাপের আঁকা শিরোনাম-ফিতার — □ ✕ আর টেনে সরানো (rozui.h দেখো) */
int ui_caption(ui_ctx *u, int drag_x, int drag_w, int y, int h)
{
    const struct ui_theme *t = ui_theme_get();
    int bx0 = u->w - UI_CAPTION_W, k, mx2 = gfx_window_maximized();
    for (k = 0; k < 3; k++) {
        int bx = bx0 + k * 46, hov = ui_hover(u, bx, y, 46, h), cx = bx + 23, cy = y + h / 2;
        uint32_t col = t->text;
        if (hov) gfx_fill_rect(u->s, bx, y, 46, h, k == 2 ? t->close_hover : ((u->buttons & 1) ? t->face_down : t->face_hover));
        if (hov && k == 2) col = GFX_WHITE;
        if (k == 0) gfx_hline(u->s, cx - 5, cy, 11, col);
        else if (k == 1) {
            if (mx2) { gfx_rect(u->s, cx - 5, cy - 3, 8, 8, col); gfx_hline(u->s, cx - 3, cy - 5, 8, col); gfx_vline(u->s, cx + 5, cy - 5, 8, col); }
            else gfx_rect(u->s, cx - 5, cy - 5, 10, 10, col);
        } else { gfx_line(u->s, cx - 5, cy - 5, cx + 5, cy + 5, col); gfx_line(u->s, cx - 5, cy + 5, cx + 5, cy - 5, col); }
        if (hov && u->pressed) {
            u->pressed = 0;
            gfx_window_action(k == 0 ? GFX_WA_MIN : k == 1 ? GFX_WA_MAX : GFX_WA_CLOSE);
        }
    }
    if (drag_w > 0 && ui_hover(u, drag_x, y, drag_w, h) && u->pressed) {
        u->pressed = 0;
        gfx_window_action(u->dclick ? GFX_WA_MAX : GFX_WA_MOVE);
    }
    return bx0;
}

/* ধাপ ৩৮ঞ: ফাইলের ধরন → প্রোগ্রাম (rozui.h দেখো) */
void ui_assoc_ext(const char *path, char *ext, int n)
{
    const char *b = strrchr(path, '/'), *d;
    int i;
    b = b ? b + 1 : path;
    d = strrchr(b, '.');
    if (!d || d == b || n < 2) { if (n > 0) ext[0] = '\0'; return; }
    for (i = 0; d[i] && i < n - 1; i++) ext[i] = (char)((d[i] >= 'A' && d[i] <= 'Z') ? d[i] + 32 : d[i]);
    ext[i] = '\0';
}

static void assoc_user_path(char *out, size_t n)
{
    const char *h = getenv("HOME");
    snprintf(out, n, "%s/.rozopen", h && h[0] ? h : "/home");
}

static int prog_exists(const char *prog)
{
    char p[300];
    if (prog[0] == '/') return access(prog, X_OK) == 0;
    snprintf(p, sizeof(p), "/usr/bin/%s", prog);
    if (access(p, X_OK) == 0) return 1;
    snprintf(p, sizeof(p), "/bin/%s", prog);
    return access(p, X_OK) == 0;
}

static int assoc_lookup(const char *file, const char *ext, char *prog, int n)
{
    FILE *f = fopen(file, "r");
    char line[300], e[40], pr[200];
    int found = 0;
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || sscanf(line, "%39s %199s", e, pr) != 2) continue;
        if (!strcmp(e, ext)) { snprintf(prog, (size_t)n, "%s", pr); found = 1; }
    }
    fclose(f);
    return found;
}

int ui_assoc_get(const char *path, char *prog, int n)
{
    char ext[40], up[300];
    ui_assoc_ext(path, ext, sizeof(ext));
    if (!ext[0]) return 0;
    assoc_user_path(up, sizeof(up));
    if (assoc_lookup(up, ext, prog, n) && prog_exists(prog)) return 1;
    if (assoc_lookup("/etc/rozopen.conf", ext, prog, n) && prog_exists(prog)) return 1;
    return 0;
}

int ui_assoc_set(const char *ext, const char *prog)
{
    char up[300], tp[310], line[300], e[40];
    FILE *in, *out;
    if (!ext || ext[0] != '.') return -1;
    assoc_user_path(up, sizeof(up));
    snprintf(tp, sizeof(tp), "%s.new", up);
    if ((out = fopen(tp, "w")) == NULL) return -1;
    if ((in = fopen(up, "r")) != NULL) {
        while (fgets(line, sizeof(line), in)) {
            if (sscanf(line, "%39s", e) == 1 && !strcmp(e, ext)) continue;
            fputs(line, out);
        }
        fclose(in);
    } else fprintf(out, "# rozOS: your own \"open with\" choices (.ext PROGRAM) - Files writes this; help files\n");
    if (prog && prog[0]) fprintf(out, "%s %s\n", ext, prog);
    fclose(out);
    return rename(tp, up);
}

/* ধাপ ৩৮ঝ: সাম্প্রতিক ফাইল — $HOME/.rozrecent, প্রতি লাইনে "UNIXTIME<TAB>PATH", নতুনটা ওপরে, ৬০টা পর্যন্ত,
 * একই পথ একবারই। Open/Save জানালা আর Files-এ খোলা ফাইল এখানে আসে; Files-এর Home পাতা দেখায়। */
void ui_recent_add(const char *path)
{
    char rp[300], tp[310], line[700];
    const char *h = getenv("HOME");
    FILE *in, *out;
    int n = 0;
    if (!path || path[0] != '/') return;
    snprintf(rp, sizeof(rp), "%s/.rozrecent", h && h[0] ? h : "/home");
    snprintf(tp, sizeof(tp), "%s.new", rp);
    if ((out = fopen(tp, "w")) == NULL) return;
    fprintf(out, "%ld\t%s\n", (long)time(NULL), path);
    if ((in = fopen(rp, "r")) != NULL) {
        while (fgets(line, sizeof(line), in) && n < 59) {
            char *tab = strchr(line, '\t');
            if (!tab) continue;
            *tab++ = '\0';
            tab[strcspn(tab, "\r\n")] = '\0';
            if (!strcmp(tab, path)) continue;
            fprintf(out, "%s\t%s\n", line, tab);
            n++;
        }
        fclose(in);
    }
    fclose(out);
    rename(tp, rp);
}

/* ================= ধাপ ১৪খ: সাহায্য ================= */

int ui_launch(const char *const argv[], const char *dir)
{
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        int fd;
        setsid();
        for (fd = 3; fd < 256; fd++) close(fd);
        if (dir) chdir(dir);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    return 0;
}

/* ---------- ধাপ ৩৩ঞ: Drag and drop ---------- */
int ui_drag_files(ui_ctx *u, const char *const *paths, int n)
{
    FILE *f;
    char label[64];
    int i;
    (void)u;
    if (n <= 0) return -1;
    if (!(f = roz_private(GFX_DND_FILE))) return -1;
    for (i = 0; i < n; i++) fprintf(f, "%s\n", paths[i]);
    fclose(f);
    if (n == 1) {
        const char *b = strrchr(paths[0], '/');
        snprintf(label, sizeof(label), "%s", b && b[1] ? b + 1 : paths[0]);
    } else snprintf(label, sizeof(label), "%d items", n);
    return gfx_drag_start(label);
}

int ui_drop_files(char ***list)
{
    FILE *f = fopen(GFX_DND_FILE, "r");
    char line[1024];
    char **l = NULL;
    int n = 0, cap = 0;
    *list = NULL;
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!line[0]) continue;
        if (n == cap) {
            char **nl = realloc(l, (size_t)(cap ? cap * 2 : 16) * sizeof(char *));
            if (!nl) break;
            l = nl;
            cap = cap ? cap * 2 : 16;
        }
        if (!(l[n] = strdup(line))) break;
        n++;
    }
    fclose(f);
    *list = l;
    return n;
}

void ui_drop_free(char **list, int n)
{
    int i;
    for (i = 0; i < n; i++) free(list[i]);
    free(list);
}

#define CLIPFILE "/tmp/.clipboard"

int ui_clip_set(const char *text, int len)
{
    FILE *f = roz_private(CLIPFILE);             /* ধাপ ৪২ত: 0600, আগে সবাই পড়তে পারত */
    int fd, done = 0;
    if (!f) return -1;
    fd = fileno(f);
    while (done < len) {
        ssize_t n = write(fd, text + done, (size_t)(len - done));
        if (n <= 0) break;
        done += (int)n;
    }
    fclose(f);
    return done == len ? 0 : -1;
}

char *ui_clip_get(int *len)
{
    FILE *f = fopen(CLIPFILE, "rb");
    char *b = NULL;
    long n;
    *len = 0;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n > 0 && n < (1 << 22)) {
        b = (char *)malloc((size_t)n + 1);
        if (b) {
            *len = (int)fread(b, 1, (size_t)n, f);
            b[*len] = '\0';
        }
    }
    fclose(f);
    if (b && *len == 0) { free(b); b = NULL; }
    return b;
}

/* ---------- ধাপ ৩৬ট: Trash ---------- */

static void trash_mkdirs(const char *p)
{
    char t[600], *q;
    snprintf(t, sizeof(t), "%s", p);
    for (q = t + 1; *q; q++)
        if (*q == '/') { *q = 0; mkdir(t, 0755); *q = '/'; }
    mkdir(t, 0755);
}

int ui_trash_dirs(char *files, int fsize, char *info, int isize)
{
    const char *h = getenv("HOME");
    char base[400];
    struct stat st;
    snprintf(base, sizeof(base), "%s/.local/share/Trash", h && *h ? h : "/home");
    snprintf(files, (size_t)fsize, "%s/files", base);
    snprintf(info, (size_t)isize, "%s/info", base);
    trash_mkdirs(files);
    trash_mkdirs(info);
    return stat(files, &st) == 0 && S_ISDIR(st.st_mode) && stat(info, &st) == 0 ? 0 : -1;
}

int ui_trash_put(const char *path)
{
    char files[500], info[500], abs[600], name[256], dst[800], ip[800];
    const char *b;
    struct stat st;
    int k, fd, e;
    if (!path || !*path || lstat(path, &st) != 0) return -1;
    if (ui_trash_dirs(files, sizeof(files), info, sizeof(info)) < 0) return -1;
    if (path[0] == '/') snprintf(abs, sizeof(abs), "%s", path);
    else {
        char cwd[400];
        if (!getcwd(cwd, sizeof(cwd))) snprintf(cwd, sizeof(cwd), "/");
        snprintf(abs, sizeof(abs), "%s/%s", strcmp(cwd, "/") ? cwd : "", path);
    }
    if (!strncmp(abs, files, strlen(files)) && (abs[strlen(files)] == '/' || !abs[strlen(files)])) {
        errno = EINVAL;                          /* Trash-এর ভেতরের জিনিস আবার Trash-এ নয় */
        return -1;
    }
    {
        size_t l = strlen(abs);
        while (l > 1 && abs[l - 1] == '/') abs[--l] = 0;
    }
    b = strrchr(abs, '/');
    snprintf(name, sizeof(name), "%s", b ? b + 1 : abs);
    for (k = 1; k < 10000; k++) {                /* খালি নাম খোঁজা: info-ও না থাকা চাই */
        char nm[300];
        if (k == 1) snprintf(nm, sizeof(nm), "%s", name);
        else {
            const char *dot = st.st_mode & S_IFDIR ? NULL : strrchr(name, '.');
            if (dot && dot != name) snprintf(nm, sizeof(nm), "%.*s (%d)%s", (int)(dot - name), name, k, dot);
            else snprintf(nm, sizeof(nm), "%s (%d)", name, k);
        }
        snprintf(dst, sizeof(dst), "%s/%s", files, nm);
        snprintf(ip, sizeof(ip), "%s/%s.trashinfo", info, nm);
        if (lstat(dst, &st) != 0 && lstat(ip, &st) != 0) break;
    }
    fd = open(ip, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    {
        char buf[900], ts[32];
        time_t t = time(NULL);
        struct tm *tm = localtime(&t);
        if (tm) strftime(ts, sizeof(ts), "%Y-%m-%dT%H:%M:%S", tm);
        else snprintf(ts, sizeof(ts), "1970-01-01T00:00:00");
        snprintf(buf, sizeof(buf), "[Trash Info]\nPath=%s\nDeletionDate=%s\n", abs, ts);
        if (write(fd, buf, strlen(buf)) < 0) { close(fd); unlink(ip); return -1; }
    }
    close(fd);
    if (rename(abs, dst) != 0) {
        e = errno;
        unlink(ip);
        errno = e;
        return -1;
    }
    return 0;
}

int ui_trash_restore(const char *name, char *dest, int dsize)
{
    char files[500], info[500], src[800], ip[800], line[700], orig[700] = "", d[700];
    FILE *f;
    struct stat st;
    int k;
    if (ui_trash_dirs(files, sizeof(files), info, sizeof(info)) < 0) return -1;
    snprintf(src, sizeof(src), "%s/%s", files, name);
    snprintf(ip, sizeof(ip), "%s/%s.trashinfo", info, name);
    if ((f = fopen(ip, "r"))) {
        while (fgets(line, sizeof(line), f))
            if (!strncmp(line, "Path=", 5)) { line[strcspn(line, "\r\n")] = 0; snprintf(orig, sizeof(orig), "%s", line + 5); }
        fclose(f);
    }
    if (!orig[0]) {                              /* info নেই: Home-এ ফেরত */
        const char *h = getenv("HOME");
        snprintf(orig, sizeof(orig), "%s/%s", h && *h ? h : "/home", name);
    }
    snprintf(d, sizeof(d), "%s", orig);
    for (k = 2; lstat(d, &st) == 0 && k < 10000; k++) snprintf(d, sizeof(d), "%s (%d)", orig, k);
    {
        char parent[700], *sl;
        snprintf(parent, sizeof(parent), "%s", d);
        sl = strrchr(parent, '/');
        if (sl && sl != parent) { *sl = 0; trash_mkdirs(parent); }
    }
    if (rename(src, d) != 0) return -1;
    unlink(ip);
    if (dest) snprintf(dest, (size_t)dsize, "%s", d);
    return 0;
}

void ui_trash_forget(const char *name)
{
    char files[500], info[500], ip[800];
    if (ui_trash_dirs(files, sizeof(files), info, sizeof(info)) < 0) return;
    snprintf(ip, sizeof(ip), "%s/%s.trashinfo", info, name);
    unlink(ip);
}

int ui_trash_count(void)
{
    char files[500], info[500];
    DIR *dd;
    struct dirent *e;
    int n = 0;
    if (ui_trash_dirs(files, sizeof(files), info, sizeof(info)) < 0 || !(dd = opendir(files))) return 0;
    while ((e = readdir(dd))) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) n++;
    closedir(dd);
    return n;
}

/* ধাপ ৩৮ড: ডিস্কের দেখানোর নাম (rozui.h দেখুন) */
void ui_disk_name(const char *dev, const char *mp, const char *fs, const char *kind, const char *label, char *out, size_t n)
{
    const char *kk = !strcmp(kind, "nvme") ? "NVMe" : !strcmp(kind, "sata") ? "SATA" : !strcmp(kind, "usb") ? "USB" : !strcmp(kind, "cd") ? "CD/DVD" : !strcmp(kind, "virtio") ? "virtual disk" : fs;   /* ৪১ল, ৪২ট */
    const char *tail = !strncmp(mp, "/mnt/", 5) ? mp + 5 : mp;
    if (!n) return;
    if (label && label[0] && strcmp(label, "-") && strcasecmp(label, "NO NAME")) {   /* FAT-এর ফাঁকা নাম "NO NAME" = নাম নেই */
        snprintf(out, n, "%s (%s)", label, kk);
        return;
    }
    if (!strcmp(kind, "usb") || !strcmp(kind, "cd")) {
        static struct rozos_diskinfo di[64];
        long k, c = rozos_diskctl(ROZOS_DISK_LIST, NULL, di, sizeof(di));
        for (k = 0; k < c && k < 64; k++) {
            if (!strcmp(di[k].name, dev) && di[k].model[0]) {
                char m[48];
                int e;
                snprintf(m, sizeof(m), "%s", di[k].model);
                for (e = (int)strlen(m) - 1; e >= 0 && m[e] == ' '; e--) m[e] = '\0';
                if (m[0]) {
                    snprintf(out, n, "%s (%s)", m, kk);
                    return;
                }
            }
        }
    }
    snprintf(out, n, "%s %s (%s)", kk, tail, fs);
}
