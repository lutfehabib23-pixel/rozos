/* rozOS — rozglyph: মসৃণ (anti-aliased) আঁকা, রেখা-আইকন, Acrylic আর Windows 11-ধাঁচের মেনু (ধাপ ৩৬ঙ)
 *
 * librozui-র ভেতরে (rozglyph.c)। rozwm-এর tray আর ডান-ক্লিক মেনু, আর rozui-র ui_popup_menu এটা ব্যবহার করে।
 * আইকন ২০×২০ নকশায় রেখা/চাপ/বৃত্ত/ত্রিভুজ — প্রতি পিক্সেলে দূরত্ব মেপে মসৃণ (rozmail-এর rmgfx-এর একই কৌশল),
 * তাই যেকোনো মাপে (১৬, ২৪, ৩২ …) পরিষ্কার। রং: alpha 0 দিলে পুরো অস্বচ্ছ ধরা হয়। */
#ifndef ROZOS_ROZGLYPH_H
#define ROZOS_ROZGLYPH_H
#include "rozgfx.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- মসৃণ আকার ---------- */
void ug_fill_rrect(gfx_surface *s, int x, int y, int w, int h, int r, uint32_t c);
void ug_stroke_rrect(gfx_surface *s, int x, int y, int w, int h, int r, uint32_t c);
void ug_fill_circle(gfx_surface *s, float cx, float cy, float r, uint32_t c);
void ug_shadow(gfx_surface *s, int x, int y, int w, int h, int r, int blur, int alpha);
uint32_t ug_mix(uint32_t a, uint32_t b, int pct);          /* a থেকে b-র দিকে pct% */

/* ---------- রেখা-আইকন ---------- */
enum ug_glyph {
    UG_NONE = -1,
    UG_ADD, UG_FOLDER, UG_FOLDER_OPEN, UG_FILE, UG_FILE_TEXT, UG_CODE, UG_GLOBE, UG_DOC,
    UG_OPEN, UG_CUT, UG_COPY, UG_PASTE, UG_RENAME, UG_DELETE, UG_REMOVE, UG_LOCK, UG_UNLOCK,
    UG_EYE, UG_EYE_OFF, UG_PIN, UG_IMAGE, UG_SETTINGS, UG_REFRESH, UG_INFO, UG_SAVE, UG_CLOSE,
    UG_UNDO, UG_REDO, UG_SELECT, UG_SEARCH, UG_PRINT, UG_ZOOM_IN, UG_ZOOM_OUT, UG_HELP,
    UG_TERMINAL, UG_PLAY, UG_DOWNLOAD, UG_SORT, UG_VIEW, UG_ROTATE, UG_SHARE, UG_APPS,
    /* tray */
    UG_LAN, UG_USB, UG_BLUETOOTH, UG_MIC, UG_XMARK, UG_SPEAKER, UG_CHEVRON,
    UG_POWER,                              /* ধাপ ৩৭ঠ: বন্ধ করা (Start মেনু) — শেষে যোগ, আগের নম্বর অপরিবর্তিত */
    UG_ARROW_LEFT, UG_ARROW_RIGHT, UG_ROTATE_L, UG_FLIP_H, UG_FLIP_V, UG_CROP, UG_RESIZE, UG_FIT,   /* ধাপ ৩৭ঠ: Images */
    UG_ARROW_UP, UG_HOME, UG_MORE, UG_PC, UG_DETAILS, UG_SHORTCUT, UG_STAR,   /* ধাপ ৩৮জ: Files (Windows 11-এর মতো) */
    UG_COUNT
};
void ug_glyph(gfx_surface *s, int id, int x, int y, int size, uint32_t c);
/* WiFi: level ০–৪ দাগ c_on রঙে, বাকিগুলো c_off রঙে */
void ug_wifi(gfx_surface *s, int x, int y, int size, int level, uint32_t c_on, uint32_t c_off);
/* স্পিকার: level −১ = বন্ধ (c_mute রঙে x), ০ = ঢেউ নেই, ১–৩ = ঢেউ */
void ug_speaker(gfx_surface *s, int x, int y, int size, int level, uint32_t c, uint32_t c_mute);
/* মেনুর লেখা দেখে আইকন ("New", "Copy", "Settings..." …); না চিনলে UG_NONE */
int ug_glyph_for_label(const char *label);

/* ---------- Acrylic: src-এর (x,y,w,h) অংশ খুব ঝাপসা করে tint-এর সাথে মেশানো (নতুন surface) ---------- */
gfx_surface *ug_acrylic(const gfx_surface *src, int x, int y, int w, int h, uint32_t tint, int tint_pct);

/* ---------- Windows 11-ধাঁচের মেনু ---------- */
#define UG_MENU_ROW    32                 /* এক সারির উচ্চতা */
#define UG_MENU_SEP    9                  /* বিভাজক */
#define UG_MENU_PAD    5                  /* চারপাশের ফাঁক */
#define UG_MENU_R      8                  /* কোণের গোলাই */
#define UG_MENU_SHADOW 14                 /* বাইরে ছায়ার বিস্তার (damage-এ যোগ করো) */
struct ug_menu_colors { uint32_t bg, border, hover, text, dim, hover_text; int tint_pct; };
void ug_menu_colors(struct ug_menu_colors *c);              /* চালু থিম থেকে */
/* তৈরি acrylic (ug_menu_acrylic) থাকলে সেটা, না থাকলে সাদামাটা পটভূমি */
gfx_surface *ug_menu_acrylic(const gfx_surface *src, int x, int y, int w, int h);
void ug_menu_frame(gfx_surface *s, int x, int y, int w, int h, const gfx_surface *acr);
/* glyph: −2 = লেখা দেখে নিজে বাছো, UG_NONE = আইকন নেই; disabled = ধূসর; submenu = ডানে › */
void ug_menu_row(gfx_surface *s, int x, int y, int w, const char *label, const char *shortcut,
                 int hover, int disabled, int submenu, int glyph);
void ug_menu_sep(gfx_surface *s, int x, int y, int w);
int  ug_menu_width(const char *label, const char *shortcut, int submenu);   /* সারির দরকারি চওড়া */

#ifdef __cplusplus
}
#endif
#endif
