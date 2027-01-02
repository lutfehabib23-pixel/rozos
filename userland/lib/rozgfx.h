/* rozOS — librozgfx: সহজ গ্রাফিক্স লাইব্রেরি (ধাপ ১৩)
 *
 *   #include <rozgfx.h>
 *   int main(void) {
 *       gfx_surface *s;
 *       gfx_event ev;
 *       if (gfx_init() < 0) return 1;            // /dev/fb0 খোলা, পর্দা গ্রাফিক্স মোডে
 *       s = gfx_screen();                        // আঁকার জায়গা (back buffer)
 *       gfx_clear(s, GFX_RGB(20, 30, 60));
 *       gfx_fill_circle(s, 200, 150, 80, GFX_RGB(255, 200, 0));
 *       gfx_text(s, NULL, 20, 20, "Hello, rozOS!", GFX_WHITE);
 *       gfx_present();                           // back buffer → পর্দা
 *       while (gfx_wait_event(&ev, -1) && !(ev.type == GFX_EV_KEY && ev.key == 'q')) { }
 *       gfx_quit();                              // টেক্সট কনসোল ফেরত
 *       return 0;
 *   }
 *   কম্পাইল (rozOS-এ):  tcc demo.c -lrozgfx -o demo
 *
 * রঙ: 0xAARRGGBB (GFX_RGB / GFX_RGBA)। alpha শুধু *_alpha ফাংশন আর TrueType-এ মানে রাখে;
 * সাধারণ আঁকায় উপেক্ষিত। সব আঁকা surface-এর clip আয়তক্ষেত্রে কাটা হয় (বাইরে কিছু হয় না)।
 * পর্দার পিক্সেল-বিন্যাস (RGB/BGR) gfx_present নিজে মেলায়।
 *
 * ইনপুট: কীবোর্ড /dev/console থেকে (QEMU-র উইন্ডো আর serial টার্মিনাল দুটোই), মাউস
 * /dev/mouse থেকে। gfx_poll_event / gfx_wait_event দুটোই poll() দিয়ে অপেক্ষা করে।
 * প্রোগ্রাম শেষ হলে (crash হলেও) কার্নেল টেক্সট কনসোল নিজেই ফেরায়।
 *
 * ধাপ ১৪: ডেস্কটপ (rozwm) চললে gfx_init() পুরো পর্দা নয়, একটা উইন্ডো খোলে — একই কোড
 * দুই জায়গাতেই চলে। [X] চাপলে GFX_EV_CLOSE আসে (৩ সেকেন্ডে বন্ধ না হলে rozwm বন্ধ করে)।
 * উইন্ডোর মাপ বদলালে GFX_EV_RESIZE — তারপর gfx_width()/gfx_height() নতুন মাপ দেয়।
 *
 * ছবি: BMP (24/32 বিট, সংকোচনহীন) আর PPM (P6/P3) পড়া; BMP লেখা। ধাপ ১৪: JPEG, PNG, GIF,
 * TGA-ও (stb_image)।
 * লেখা: PSF বিটম্যাপ ফন্ট (gfx_text, ডিফল্ট /usr/share/fonts/rozos-mono-16.psf) আর
 * TrueType (gfx_ttf_*, stb_truetype — যেকোনো মাপে, মসৃণ ধার)। UTF-8 পড়ে, কিন্তু বাংলার মতো
 * যুক্তাক্ষর সাজানো (shaping) এখনো নেই। */
#ifndef ROZGFX_H
#define ROZGFX_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GFX_RGBA(r, g, b, a) ((uint32_t)(((uint32_t)(a) << 24) | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b)))
#define GFX_RGB(r, g, b)     GFX_RGBA(r, g, b, 255)
#define GFX_R(c) (((c) >> 16) & 0xFF)
#define GFX_G(c) (((c) >> 8) & 0xFF)
#define GFX_B(c) ((c) & 0xFF)
#define GFX_A(c) (((c) >> 24) & 0xFF)

#define GFX_BLACK   GFX_RGB(0, 0, 0)
#define GFX_WHITE   GFX_RGB(255, 255, 255)
#define GFX_RED     GFX_RGB(220, 40, 40)
#define GFX_GREEN   GFX_RGB(40, 180, 70)
#define GFX_BLUE    GFX_RGB(40, 90, 220)
#define GFX_YELLOW  GFX_RGB(250, 210, 40)
#define GFX_GRAY    GFX_RGB(128, 128, 128)

typedef struct gfx_surface {
    int w, h;
    int stride;                    /* এক লাইনে কয়টা পিক্সেল (≥ w) */
    uint32_t *px;                  /* px[y * stride + x] = 0xAARRGGBB */
    int clip_x, clip_y, clip_w, clip_h;
    int owns_pixels;
} gfx_surface;

/* ---------- পর্দা ---------- */
int  gfx_init(void);               /* 0 = ঠিক আছে, -1 = /dev/fb0 নেই (errno) */
/* ধাপ ১৪: শিরোনাম আর মাপসহ উইন্ডো (ডেস্কটপ না থাকলে পুরো পর্দা; w/h 0 = নিজে বাছো) */
int  gfx_init_window(const char *title, int w, int h);
int  gfx_init_fullscreen(void);    /* সবসময় সরাসরি /dev/fb0 (rozwm নিজে এটা ব্যবহার করে) */
/* ধাপ ৪২aw: পর্দার মোড বদলেছে কিনা দেখে (পুরো পর্দার প্রোগ্রাম); বদলালে নতুন করে ম্যাপ করে, gfx_screen()-এর একই
 * surface নতুন মাপ পায় (ফাঁকা)। 1 = বদলেছে, 0 = আগের মতো, -1 = ভুল (আগেরটাই থাকে) */
int  gfx_screen_changed(void);
int  gfx_windowed(void);           /* 1 = rozwm-এর উইন্ডোতে আছি */
void gfx_set_title(const char *title);
/* ধাপ ৩২ক: জানালার মাপ বদলাতে বলা (rozwm পর্দায় আঁটিয়ে GFX_EV_RESIZE পাঠায়); 0 = গেছে, −1 = জানালা নয় */
int  gfx_set_size(int w, int h);
/* ধাপ ৩৮ঞ: শিরোনাম-ফিতা অ্যাপ নিজে আঁকে (ট্যাব + — □ ✕) — rozwm তখন ফিতা আঁকে না আর জানালা ওপরে
 * ফিতার সমান বাড়ে (GFX_EV_RESIZE আসে)। gfx_window_action: GFX_WA_MOVE (চাপা অবস্থায় টেনে সরানো শুরু),
 * GFX_WA_MIN, GFX_WA_MAX (বড় / আগের মাপ), GFX_WA_CLOSE ([X]-এর মতো — GFX_EV_CLOSE আসে)।
 * gfx_window_maximized: এখন বড় করা কিনা। rozui-র ui_caption() এগুলো দিয়ে — □ ✕ আঁকে। */
#define GFX_WA_MOVE  1
#define GFX_WA_MIN   2
#define GFX_WA_MAX   3
#define GFX_WA_CLOSE 4
int  gfx_custom_title(int on);
int  gfx_window_action(int act);
int  gfx_window_maximized(void);
/* ধাপ ৪০থ: জানালার ওপর থাকা অবস্থায় মাউসের তীরের চেহারা (শুধু এই জানালার ভেতরে; ফিতা আর বাইরে সাধারণ
 * তীর)। বদলালেই ডাকো — একই চেহারা আবার দিলে কিছু পাঠায় না। ফেরত 0, −1 = জানালা নয় বা ভুল নম্বর */
enum {
    GFX_CURSOR_ARROW = 0,
    GFX_CURSOR_HAND,               /* লিংক, বোতাম */
    GFX_CURSOR_TEXT,               /* লেখার জায়গা (I) */
    GFX_CURSOR_WAIT,               /* অপেক্ষা (বালিঘড়ি) */
    GFX_CURSOR_CROSS,              /* নিখুঁত বাছাই (+) */
    GFX_CURSOR_MOVE,               /* চার দিকে সরানো */
    GFX_CURSOR_SIZE_WE,            /* ↔ */
    GFX_CURSOR_SIZE_NS,            /* ↕ */
    GFX_CURSOR_SIZE_NWSE,          /* ⤡ */
    GFX_CURSOR_SIZE_NESW,          /* ⤢ */
    GFX_CURSOR_NO,                 /* নিষেধ */
    GFX_CURSOR_HIDDEN,             /* দেখা যায় না (ভিডিও, গেম) */
    GFX_CURSOR_COUNT
};
int  gfx_set_cursor(int shape);
/* ধাপ ১৪খ: GFX_EV_CLOSE পেয়ে যদি আগে প্রশ্ন করো ("Save changes?"), এটা ডাকো — নইলে
 * rozwm ৩ সেকেন্ড পরে প্রোগ্রাম বন্ধ করে দেয়। পরে নিজে gfx_quit()/exit করো। */
void gfx_keep_open(void);
/* poll()-এ নিজের fd-এর সাথে নজর রাখার জন্য (যেমন টার্মিনালের PTY): ঘটনার fd-গুলো;
 * এগুলোর কোনোটায় POLLIN হলে gfx_poll_event(&ev, 0) দিয়ে ঘটনা তুলে নাও। ফেরত: কয়টা */
int  gfx_event_fds(int *fds, int max);
/* ধাপ ১৪ (পুরো-পর্দা মোডে): কী শুধু PS/2 কিবোর্ড থেকে (/dev/kbd), serial বাদ — rozwm-কে
 * init এভাবে চালায়, যাতে serial-এ আলাদা shell থাকতে পারে। gfx_init-এর আগে ডাকো। */
void gfx_input_keyboard_only(int on);
void gfx_quit(void);
gfx_surface *gfx_screen(void);     /* back buffer — আঁকা দেখাতে gfx_present() */
int  gfx_width(void);
int  gfx_height(void);
void gfx_present(void);
void gfx_present_rect(int x, int y, int w, int h);
/* ধাপ ৩৬ঠ: gfx_present/gfx_present_rect যতবার ডাকা হয়েছে (বাড়তেই থাকে) */
unsigned long gfx_present_serial(void);

/* ---------- surface ---------- */
gfx_surface *gfx_surface_new(int w, int h);              /* শূন্য (কালো, alpha 0) */
gfx_surface *gfx_surface_wrap(uint32_t *px, int w, int h, int stride);   /* নিজের মেমোরি */
void gfx_surface_free(gfx_surface *s);
void gfx_set_clip(gfx_surface *s, int x, int y, int w, int h);
void gfx_reset_clip(gfx_surface *s);

/* ---------- আঁকা ---------- */
void     gfx_clear(gfx_surface *s, uint32_t color);
void     gfx_pixel(gfx_surface *s, int x, int y, uint32_t color);
uint32_t gfx_get_pixel(const gfx_surface *s, int x, int y);  /* বাইরে হলে 0 */
void     gfx_blend_pixel(gfx_surface *s, int x, int y, uint32_t color);   /* alpha মেশানো */
void gfx_hline(gfx_surface *s, int x, int y, int w, uint32_t color);
void gfx_vline(gfx_surface *s, int x, int y, int h, uint32_t color);
void gfx_line(gfx_surface *s, int x0, int y0, int x1, int y1, uint32_t color);
void gfx_thick_line(gfx_surface *s, int x0, int y0, int x1, int y1, int width, uint32_t color);
void gfx_rect(gfx_surface *s, int x, int y, int w, int h, uint32_t color);
void gfx_fill_rect(gfx_surface *s, int x, int y, int w, int h, uint32_t color);
void gfx_fill_rect_alpha(gfx_surface *s, int x, int y, int w, int h, uint32_t color);
void gfx_round_rect(gfx_surface *s, int x, int y, int w, int h, int r, uint32_t color);
void gfx_fill_round_rect(gfx_surface *s, int x, int y, int w, int h, int r, uint32_t color);
void gfx_gradient_v(gfx_surface *s, int x, int y, int w, int h, uint32_t top, uint32_t bottom);
void gfx_circle(gfx_surface *s, int cx, int cy, int r, uint32_t color);
void gfx_fill_circle(gfx_surface *s, int cx, int cy, int r, uint32_t color);
void gfx_ellipse(gfx_surface *s, int cx, int cy, int rx, int ry, uint32_t color);
void gfx_fill_triangle(gfx_surface *s, int x0, int y0, int x1, int y1, int x2, int y2, uint32_t color);
void gfx_flood_fill(gfx_surface *s, int x, int y, uint32_t color);

/* src-এর (sx,sy,w,h) অংশ dst-এর (dx,dy)-তে; w/h < 0 = পুরো src */
void gfx_blit(gfx_surface *dst, int dx, int dy, const gfx_surface *src, int sx, int sy, int w, int h);
void gfx_blit_alpha(gfx_surface *dst, int dx, int dy, const gfx_surface *src, int sx, int sy, int w, int h);
void gfx_blit_scaled(gfx_surface *dst, int dx, int dy, int dw, int dh, const gfx_surface *src);
/* ধাপ ৪০য: একই, কিন্তু মসৃণ — ছোট করলে এলাকার গড়, বড় করলে bilinear (ওয়ালপেপার; ধীর, একবার আঁকার জন্য)।
 * মেমোরি না পেলে আগের gfx_blit_scaled-এর মতো আঁকে */
void gfx_blit_scaled_smooth(gfx_surface *dst, int dx, int dy, int dw, int dh, const gfx_surface *src);

/* ---------- ছবি ---------- */
gfx_surface *gfx_load_image(const char *path);   /* .bmp .ppm .jpg .png .gif .tga .webp (ধাপ ৪২থ); ব্যর্থ হলে NULL */
/* অ্যানিমেটেড GIF-এর সব ফ্রেম + দেরি (ms); ফেরত ফ্রেম-সংখ্যা, ব্যর্থ 0। gfx_free_gif_anim দিয়ে মুক্তি */
int  gfx_load_gif_anim(const char *path, gfx_surface ***frames, int **delays_ms);
void gfx_free_gif_anim(gfx_surface **frames, int *delays_ms, int n);
/* ধাপ ৪২থ: চলমান WebP — gfx_load_gif_anim-এর মতো (স্থির WebP = ১ ফ্রেম); মুক্তিও gfx_free_gif_anim।
 * libwebp ছাড়া বানানো rozOS-এ 0। gfx_load_image() নিজেই .webp পড়ে (চলমান হলে প্রথম ফ্রেম) */
int  gfx_load_webp_anim(const char *path, gfx_surface ***frames, int **delays_ms);
int  gfx_load_webp_anim_mem(const unsigned char *data, long size, gfx_surface ***frames, int **delays_ms);
int  gfx_is_webp(const unsigned char *data, long size);   /* "RIFF....WEBP" দিয়ে শুরু */
const char *gfx_image_error(void);               /* ধাপ ১৪: শেষ ব্যর্থতার কারণ (JPEG/PNG ইত্যাদি) */
gfx_surface *gfx_load_image_stb(const unsigned char *data, long size);   /* ভেতরের কাজে */
gfx_surface *gfx_load_image_webp(const unsigned char *data, long size);  /* ধাপ ৪২থ: ভেতরের কাজে (stb-এর পথ এটা ডাকে) */
int gfx_save_bmp(const gfx_surface *s, const char *path);   /* 0 = ঠিক আছে */
int gfx_save_png(const gfx_surface *s, const char *path);   /* ধাপ ১৯ঘ: PNG (RGB, alpha নয়); 0 = ঠিক আছে */
/* ধাপ ৩১খ: JPEG (baseline, 4:2:0, quality 1-100; ৮৫-৯০ ভালো) — 0 = ঠিক আছে */
int gfx_save_jpg(const gfx_surface *s, const char *path, int quality);
/* একই, মেমোরিতে: *out malloc করা (free করো), *len মাপ */
int gfx_encode_jpg(const gfx_surface *s, int quality, unsigned char **out, size_t *len);
/* ধাপ ৩১খ: বহু-পাতার PDF, প্রতি পাতায় একটা ছবি (ছবি, কমিক, স্ক্যান, স্ক্রিনশট)।
 *   gfx_pdf *p = gfx_pdf_open("out.pdf", "My comic");     (title NULL = নেই)
 *   gfx_pdf_add_page(p, surface, w_pt, h_pt, quality);    পাতার মাপ point-এ (1 pt = 1/72 ইঞ্চি;
 *       w_pt বা h_pt 0 = ছবির পিক্সেল × 0.75); quality 1-100 = JPEG, 0 = lossless (Flate)
 *   gfx_pdf_close(p);                                      0 = সব ঠিকঠাক লেখা হয়েছে */
typedef struct gfx_pdf gfx_pdf;
gfx_pdf *gfx_pdf_open(const char *path, const char *title);
int gfx_pdf_add_page(gfx_pdf *p, const gfx_surface *s, double w_pt, double h_pt, int quality);
int gfx_pdf_close(gfx_pdf *p);
/* ধাপ ২৭ক: screenshot সেভ — ~/Pictures/Screenshots/screenshot-YYYY-MM-DD-HHMMSS.png
 * (সময় /etc/rozos.conf-এর utc_offset), দ্বিতীয় USB পেনড্রাইভ (FAT/exFAT, বুটের নয়) থাকলে
 * তার rozOS-screenshots/-এও কপি, তারপর sync। saved/usb = পথ ("" = হয়নি); 0 = ঠিক আছে */
int gfx_save_screenshot(const gfx_surface *s, char *saved, size_t saved_size, char *usb, size_t usb_size);
/* দ্বিতীয় পেনড্রাইভের mount পথ (উপরের নিয়মে) — out-এ; 0 = আছে, -1 = নেই */
int gfx_usb_stick_dir(char *out, size_t size);

/* ---------- বিটম্যাপ ফন্ট (PSF) ---------- */
typedef struct gfx_font gfx_font;
gfx_font *gfx_font_load(const char *path);       /* .psf (PSF1/PSF2) */
gfx_font *gfx_font_default(void);                /* rozos-mono-16 (প্রথমবার পড়ে নেয়) */
void gfx_font_free(gfx_font *f);
int  gfx_font_width(const gfx_font *f);          /* একটা অক্ষরের চওড়া */
int  gfx_font_height(const gfx_font *f);
/* ধাপ ৩৩ঝ: gfx_text(..., y, ...)-এ বেসলাইন y থেকে কত পিক্সেল নিচে (font NULL = UI ফন্ট) */
int  gfx_font_baseline(const gfx_font *f);
/* font NULL = ডিফল্ট; '\n' নতুন লাইন; ফেরত: শেষ x */
int  gfx_text(gfx_surface *s, gfx_font *font, int x, int y, const char *str, uint32_t color);
int  gfx_text_bg(gfx_surface *s, gfx_font *font, int x, int y, const char *str, uint32_t fg, uint32_t bg);
int  gfx_text_width(gfx_font *font, const char *str);
/* ধাপ ১৪: একটা গ্লিফ সরাসরি নম্বর দিয়ে (0-255, CP437 — টার্মিনালের জন্য), পেছনে bg */
void gfx_glyph(gfx_surface *s, gfx_font *font, int x, int y, int index, uint32_t fg, uint32_t bg);

/* ধাপ ২৩ক: মসৃণ TrueType সিস্টেম ফন্ট (FreeType)। /etc/rozos.conf-এ বদলানো যায়:
 *   ui_font=/usr/share/fonts/Inter-Regular.ttf  ui_font_size=14
 *   mono_font=/usr/share/fonts/JetBrainsMono-Regular.ttf  mono_font_size=15
 * gfx_text/gfx_text_width-এ font = NULL দিলে UI ফন্ট (আনুপাতিক, ১৬ px লাইনের বাক্সে)।
 * gfx_font_default() আগের মতো 8×16 PSF-ই থাকে (গেম ইত্যাদির লেআউটের জন্য)। */
int  gfx_have_freetype(void);                    /* 1 = FreeType আছে */
gfx_font *gfx_font_ui(void);                     /* UI ফন্ট; না থাকলে NULL (তখন PSF) */
gfx_font *gfx_font_mono(void);                   /* সমান-চওড়া ঘরের ফন্ট; না থাকলে PSF */
/* .ttf/.otf, px = em মাপ, mono = 1 হলে প্রতিটা অক্ষর এক ঘরে; ব্যর্থ হলে NULL */
gfx_font *gfx_font_load_ttf(const char *path, int px, int mono);
int  gfx_font_is_ttf(const gfx_font *font);
/* সিস্টেম ফন্টের ফাইল অন্য মাপে (নতুন বস্তু — gfx_font_free দিয়ে ছাড়া): mono 0 = UI,
 * 1 = সমান-চওড়া; px 0 = Settings-এর মাপ */
gfx_font *gfx_font_system(int mono, int px);

/* ---------- TrueType ---------- */
typedef struct gfx_ttf gfx_ttf;
gfx_ttf *gfx_ttf_load(const char *path);         /* যেমন /usr/share/fonts/DejaVuSans.ttf */
void gfx_ttf_free(gfx_ttf *t);
/* (x, y) = লেখার বাঁ-উপর কোণ; size = পিক্সেলে লাইনের উচ্চতা; UTF-8; ফেরত: শেষ x */
int  gfx_ttf_text(gfx_surface *s, gfx_ttf *t, float size, int x, int y, const char *utf8, uint32_t color);
int  gfx_ttf_width(gfx_ttf *t, float size, const char *utf8);

/* ---------- ইনপুট ---------- */
enum {
    GFX_EV_NONE = 0,
    GFX_EV_KEY,            /* key: ASCII বা GFX_KEY_* */
    GFX_EV_MOUSE_MOVE,     /* x, y, dx, dy, buttons */
    GFX_EV_MOUSE_DOWN,     /* button: চাপা বোতাম (GFX_BUTTON_*) */
    GFX_EV_MOUSE_UP,
    GFX_EV_MOUSE_WHEEL,    /* wheel: −1 ওপরে, +1 নিচে */
    GFX_EV_CLOSE,          /* ধাপ ১৪: উইন্ডোর [X] — প্রোগ্রাম শেষ করো */
    GFX_EV_RESIZE,         /* ধাপ ১৪: নতুন মাপ x, y-তে (= gfx_width/gfx_height) */
    GFX_EV_FOCUS,          /* ধাপ ১৪: key = 1 সামনে এল, 0 পেছনে গেল */
    GFX_EV_KEY_DOWN,       /* ধাপ ১৮ক: কাঁচা কী চাপা (gfx_raw_keys(1) দিলে) — key = মূল কোড,
                              repeat = 1 মানে চেপে রাখায় আবার এল */
    GFX_EV_KEY_UP,         /* ধাপ ১৮ক: কাঁচা কী ছাড়া — key = মূল কোড */
    GFX_EV_DROP,           /* ধাপ ৩৩ঞ: টেনে আনা জিনিস ছাড়া হলো — x, y, mods; তালিকা GFX_DND_FILE-এ */
    GFX_EV_MOUSE_HWHEEL    /* ধাপ ৪০থ: পাশের চাকা (বা চাকা কাত করা) — wheel: −1 বাঁয়ে, +1 ডানে */
};
enum {
    GFX_KEY_UP = 0x100, GFX_KEY_DOWN, GFX_KEY_LEFT, GFX_KEY_RIGHT,
    GFX_KEY_HOME, GFX_KEY_END, GFX_KEY_PAGE_UP, GFX_KEY_PAGE_DOWN,
    GFX_KEY_INSERT, GFX_KEY_DELETE,
    GFX_KEY_F1, GFX_KEY_F2, GFX_KEY_F3, GFX_KEY_F4, GFX_KEY_F5, GFX_KEY_F6,
    GFX_KEY_F7, GFX_KEY_F8, GFX_KEY_F9, GFX_KEY_F10, GFX_KEY_F11, GFX_KEY_F12,
    GFX_KEY_PRINT                  /* ধাপ ২৭ক: Print Screen (rozwm নিজে নেয় — screenshot) */
};
/* ধাপ ১৮ক: শুধু GFX_EV_KEY_DOWN/UP-এ আসে (modifier আর lock কী নিজেরাই কী) */
enum {
    GFX_KEY_LSHIFT = 0x120, GFX_KEY_RSHIFT, GFX_KEY_LCTRL, GFX_KEY_RCTRL,
    GFX_KEY_LALT, GFX_KEY_RALT, GFX_KEY_CAPSLOCK, GFX_KEY_NUMLOCK, GFX_KEY_SCROLLLOCK,
    GFX_KEY_LSUPER, GFX_KEY_RSUPER, GFX_KEY_MENU   /* ধাপ ৩৪চ: Windows কী (rozwm নিজে নেয়: Start, Win+E) */
};
#define GFX_KEY_SPACE ' '
#define GFX_KEY_COUNT 0x140         /* সব কাঁচা কোড এর নিচে (কী-অবস্থার টেবিলের মাপ) */
#define GFX_KEY_ESC       27
#define GFX_KEY_ENTER     '\n'
#define GFX_KEY_BACKSPACE '\b'
#define GFX_KEY_TAB       '\t'
#define GFX_BUTTON_LEFT   0x01
#define GFX_BUTTON_RIGHT  0x02
#define GFX_BUTTON_MIDDLE 0x04

typedef struct gfx_event {
    int type;
    int key;                       /* GFX_EV_KEY */
    int x, y, dx, dy;              /* মাউস: পিক্সেলে */
    int buttons;                   /* এখন চাপা আছে যেগুলো */
    int button;                    /* DOWN/UP: কোনটা বদলাল */
    int wheel;
    int mods;                      /* ধাপ ১৪: GFX_KEY: GFX_MOD_SHIFT/ALT/CTRL (তীর ইত্যাদির সাথে) */
    int repeat;                    /* ধাপ ১৮ক: GFX_EV_KEY_DOWN — auto-repeat */
    int clicks;                    /* ধাপ ২৭ক: MOUSE_DOWN — 1 একবার, 2 ডাবল-ক্লিক (rozwm মাপে); 0 = অজানা */
} gfx_event;
#define GFX_MOD_SHIFT 1
#define GFX_MOD_ALT   2
#define GFX_MOD_CTRL  4

/* timeout_ms: 0 = শুধু দেখা, −1 = চিরকাল; ঘটনা পেলে 1, না পেলে 0 */
int  gfx_poll_event(gfx_event *ev, int timeout_ms);
int  gfx_wait_event(gfx_event *ev, int timeout_ms);   /* gfx_poll_event-এর আরেক নাম */
void gfx_mouse_pos(int *x, int *y);
/* ধাপ ১৮ক: কাঁচা কী-ঘটনা (চাপা + ছাড়া) চালু — গেমের জন্য। টেক্সট মোডে /dev/keyev থেকে,
 * ডেস্কটপে rozwm-এর WM_RAWKEY থেকে। সাধারণ GFX_EV_KEY আগের মতোই আসতে থাকে।
 * ফেরত: 1 = কাঁচা ঘটনা পাওয়া যাবে, 0 = যাবে না (শুধু serial ইত্যাদি) */
int  gfx_raw_keys(int on);
/* ধাপ ৩৩ঞ: Drag and drop। টানা শুরু (বাঁ বোতাম চাপা অবস্থায়): আগে GFX_DND_FILE-এ পথগুলো লেখো
 * (প্রতি লাইনে একটা), তারপর gfx_drag_start("নাম")। rozwm মাউস নেয়; যে জানালায় ছাড়া হয় সে
 * GFX_EV_DROP পায় (ডেস্কটপে ছাড়লে rozwm নিজে সরায়/কপি করে)। শেষে উৎস একটা MOUSE_UP পায়।
 * ফেরত 0 = শুরু হলো, −1 = ডেস্কটপ নেই */
#define GFX_DND_FILE "/tmp/.rozdnd"
int  gfx_drag_start(const char *label);
/* মাউস-তীর আঁকা (s-এ); নিচের পিক্সেল gfx_cursor_restore-এর জন্য রেখে দেয় */
void gfx_cursor_draw(gfx_surface *s, int x, int y);
void gfx_cursor_restore(gfx_surface *s);

/* ---------- সময় ---------- */
long gfx_ticks_ms(void);           /* বুট থেকে মিলিসেকেন্ড */
void gfx_sleep_ms(int ms);

#ifdef __cplusplus
}
#endif

#endif
