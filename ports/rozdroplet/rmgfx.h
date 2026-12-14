/* rozmail 2.0 — মসৃণ (anti-aliased) আঁকা, আইকন আর থিমের রং
 *
 * librozgfx-এর আকারগুলোর ধার খাঁজকাটা; এখানে signed-distance দিয়ে প্রতিটা পিক্সেলের ঢাকা অংশ মেপে
 * gfx_blend_pixel দিয়ে মেশানো হয় — Fluent-ধাঁচের সরু রেখার আইকন, গোল avatar, গোল কোণের কার্ড।
 * রং সবসময় rozOS-এর চালু থিম (Classic / Modern / Light) থেকে বানানো (rm_palette)। */
#ifndef ROZMAIL_RMGFX_H
#define ROZMAIL_RMGFX_H

#include <rozgfx.h>
#include <rozui.h>

/* থিম থেকে বানানো রং — rm_palette_update() প্রতি ফ্রেমে (থিম বদলালেও মেলে) */
struct rm_pal {
    uint32_t outer;        /* জানালার বাইরের পটভূমি (আইকন-সারি, ওপরের সারি) */
    uint32_t pane;         /* ফোল্ডারের প্যানেল */
    uint32_t list;         /* মেইলের তালিকা */
    uint32_t page;         /* পড়ার পাতা */
    uint32_t card;         /* ribbon / কার্ড */
    uint32_t hover;
    uint32_t sel;          /* বাছাই করা সারি */
    uint32_t sel_text;
    uint32_t line;
    uint32_t text, text2, dim;
    uint32_t accent;       /* নীল (Classic-এ Ebony আভা) */
    uint32_t on_accent;    /* accent-এর ওপরে লেখা */
    uint32_t flag_bg;      /* flag দেওয়া মেইলের আভা */
    uint32_t flag;         /* flag-এর লাল */
    uint32_t chip;         /* অ্যাটাচমেন্ট, খোঁজার বাক্স */
    uint32_t field, field_text;
    int radius;            /* ০ = Classic (চৌকো) */
    int flat, dark, classic;
};
extern struct rm_pal P;
void rm_palette_update(void);

uint32_t rm_mix(uint32_t a, uint32_t b, int pct);          /* a → b, pct% */
uint32_t rm_alpha(uint32_t c, int a);                     /* একই রং, alpha a (০–২৫৫) */

/* ---------- মসৃণ আকার ---------- */
void rm_fill_rrect(gfx_surface *s, int x, int y, int w, int h, int r, uint32_t c);   /* c-তে alpha মানে রাখে */
void rm_stroke_rrect(gfx_surface *s, int x, int y, int w, int h, int r, uint32_t c);
void rm_fill_circle(gfx_surface *s, float cx, float cy, float r, uint32_t c);
void rm_shadow(gfx_surface *s, int x, int y, int w, int h, int r, int blur, int alpha);  /* নরম ছায়া */

/* গোল avatar: নামের প্রথম অক্ষর(গুলো), রং ঠিকানা থেকে (একই মানুষ = একই রং) */
void rm_avatar(gfx_surface *s, gfx_font *f, int x, int y, int d, const char *name, const char *email);

/* ---------- আইকন (২০×২০ নকশা, size px-এ আঁকা) ---------- */
enum rm_icon {
    RI_MAIL, RI_CALENDAR, RI_SETTINGS, RI_HELP, RI_MENU, RI_NEWMAIL, RI_DELETE, RI_ARCHIVE, RI_JUNK,
    RI_MOVE, RI_REPLY, RI_REPLYALL, RI_FORWARD, RI_READ, RI_UNREAD, RI_FLAG, RI_FLAG_FILL, RI_PIN,
    RI_PIN_FILL, RI_UNDO, RI_MORE, RI_REFRESH, RI_SEARCH, RI_FILTER, RI_CHEV_DOWN, RI_CHEV_RIGHT,
    RI_INBOX, RI_SENT, RI_DRAFTS, RI_FOLDER, RI_STAR, RI_ALLMAIL, RI_ATTACH, RI_PANE, RI_READPANE,
    RI_PERSON, RI_CLOSE, RI_COPY, RI_SAVE, RI_ADD, RI_CHEV_UP, RI_IMPORTANT, RI_INFO,
    RI_COUNT
};
void rm_icon(gfx_surface *s, int id, int x, int y, int size, uint32_t c);

/* ধাপের জন্য: একটা icon-বোতাম (hover আভা, চাপলে 1); tip = অবস্থা-বারে নাম (hover হলে *hint-এ) */
int rm_icon_button(ui_ctx *u, int id, int x, int y, int w, int h, int active, const char *tip, const char **hint);

#endif
