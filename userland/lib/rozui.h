/* rozOS — rozui: 3D ধাঁচের UI আর উইজেট (ধাপ ১৪, ১৪খ)
 *
 * থিম (ধাপ ১৪খ, ব্যবহারকারীর বাছাই): Ebony #555D50, Obsidian #0B1215, Black #000000,
 * Dark Charcoal #333333, Onyx #353839, Jet Black #343434, White, Grey #808080 — বোতাম আর
 * ফ্রেম উঁচু/বসানো 3D ধারে। সব রং এক জায়গায় (struct ui_theme, ui_theme_get())।
 *
 * দুই স্তর:
 *  ১) আঁকা (ধাপ ১৪ক): ui_bevel, ui_panel, ui_button ... — শুধু ছবি আঁকে।
 *  ২) উইজেট (ধাপ ১৪খ, "immediate mode"): প্রতিবার পর্দা আঁকার সময় উইজেট ডাকো; ক্লিক হলে
 *     ফাংশন নিজেই 1 ফেরত দেয় — আলাদা callback লাগে না:
 *
 *   #include <rozui.h>
 *   int main(void) {
 *       ui_ctx ui;
 *       char name[64] = "";
 *       int big = 0;
 *       if (gfx_init_window("Hello", 360, 200) < 0) return 1;
 *       ui_init(&ui);
 *       while (ui_run(&ui)) {                       // ঘটনার জন্য অপেক্ষা, তারপর নতুন ছবি
 *           gfx_clear(ui.s, ui_theme_get()->window_bg);
 *           ui_label(ui.s, 16, 20, "Your name:", ui_theme_get()->text);
 *           ui_do_textbox(&ui, 110, 16, 220, name, sizeof(name));
 *           ui_do_check(&ui, 16, 56, "Big letters", &big);
 *           if (ui_do_button(&ui, 16, 100, 100, 28, "Hello"))
 *               ui_msgbox("Hi", name[0] ? name : "nobody", UI_MB_OK | UI_MB_INFO);
 *           if (ui_do_button(&ui, 130, 100, 100, 28, "Quit")) ui_quit(&ui);
 *       }
 *       gfx_quit();
 *       return 0;
 *   }
 *   কম্পাইল: tcc hello.c -lrozui -lrozgfx -o hello
 *
 * আইকনে ছবি (ধাপ ১৪খ): ui_draw_icon(s, x, y, 32, "files", 'f') আগে খোঁজে
 * /usr/share/icons/files.png (.bmp .jpg .gif .tga) — থাকলে সেই ছবি (স্বচ্ছতাসহ, মাপমতো),
 * না থাকলে আঁকা চিহ্ন। ছবির নামের বদলে পুরো পথও দেওয়া যায় ("/home/me/x.png")।
 * লিংক: -lrozui -lrozgfx */
#ifndef ROZUI_H
#define ROZUI_H

#include <rozgfx.h>

#ifdef __cplusplus
extern "C" {
#endif

struct ui_theme {
    uint32_t desktop;        /* ডেস্কটপের পটভূমি */
    uint32_t panel;          /* ওপরের প্যানেল */
    uint32_t taskbar;        /* নিচের taskbar */
    uint32_t line;           /* প্যানেলের সরু রেখা */
    uint32_t face;           /* বোতাম/ফ্রেমের মুখ */
    uint32_t face_hover;
    uint32_t face_down;
    uint32_t light;          /* 3D-র আলো-পড়া ধার */
    uint32_t light2;         /* ভেতরের আলো ধার */
    uint32_t dark;           /* ছায়া ধার */
    uint32_t dark2;          /* ভেতরের ছায়া */
    uint32_t text;
    uint32_t text_dim;
    uint32_t accent;         /* উজ্জ্বল চিহ্ন (লোগো, টিক) */
    uint32_t title_a1, title_a2;   /* সক্রিয় উইন্ডোর শিরোনাম (ঢাল) */
    uint32_t title_i1, title_i2;   /* নিষ্ক্রিয় */
    uint32_t close_hover;    /* [X]-এর ওপর মাউস */
    uint32_t window_bg;      /* উইন্ডোর ভেতরের ডিফল্ট */
    /* ধাপ ১৪খ */
    uint32_t select;         /* নির্বাচিত সারি/লেখার পটভূমি */
    uint32_t field;          /* লেখার ঘর, তালিকার ভেতর */
    uint32_t field_text;
    uint32_t menubar;        /* উইন্ডোর মেনু-ফিতা */
    /* ধাপ ৩২গ: Modern (Win11-ধাঁচ) থিম */
    int radius;              /* বোতাম/মেনু/জানালার কোণের গোলাই (০ = Classic) */
    int flat;                /* 1 = 3D ধার নয়, সরু ১-পিক্সেল রেখা */
    const char *name;        /* "classic", "modern" */
};

/* থিম: /etc/rozos.conf-এর theme=classic|modern (বা env ROZ_THEME) — প্রোগ্রাম শুরুতে একবার পড়া।
 * Settings > Appearance বদলায়; নতুন জানালা সাথে সাথে, ডেস্কটপ Restart-এর পরে। */
const struct ui_theme *ui_theme_get(void);
const struct ui_theme *ui_theme_by_name(const char *name);   /* NULL = অচেনা */
void ui_theme_use(const struct ui_theme *t);                 /* এই প্রোগ্রামে এখনই বদলানো (Settings) */

enum { UI_NORMAL = 0, UI_HOVER, UI_DOWN, UI_DISABLED };

/* ---------- আঁকা (শুধু ছবি) ---------- */
void ui_bevel(gfx_surface *s, int x, int y, int w, int h, int raised);      /* দুই স্তরের 3D ধার */
void ui_panel(gfx_surface *s, int x, int y, int w, int h, uint32_t face, int raised);
void ui_sunken(gfx_surface *s, int x, int y, int w, int h, uint32_t inside);
void ui_button(gfx_surface *s, int x, int y, int w, int h, const char *label, int state);
void ui_label(gfx_surface *s, int x, int y, const char *text, uint32_t color);
void ui_label_center(gfx_surface *s, int x, int y, int w, int h, const char *text, uint32_t color);
void ui_menu_item(gfx_surface *s, int x, int y, int w, int h, const char *label, int selected);
void ui_separator(gfx_surface *s, int x, int y, int w);
/* ছোট ছবির-চিহ্ন (16x16): 't' টার্মিনাল, 'g' গ্রাফিক্স, 'f' ফোল্ডার, 'p' প্রোগ্রাম,
 * 'x' বন্ধ, '_' ছোট করা, 'o' বড় করা, 'r' আগের মাপ, 's' সিস্টেম, 'n' নেটওয়ার্ক, 'e' এডিটর;
 * ধাপ ১৪খ: 'd' কাগজ (ফাইল), 'c' C সোর্স, 'i' ছবি, 'u' ওপরে (↑), 'b' পেছনে (←),
 * 'h' বাড়ি, 'k' নতুন ফোল্ডার, 'm' মুছুন, 'v' সেভ, 'y' চালাও (▶), 'w' কম্পাইল;
 * ধাপ ১৯ছ: 'l' লক করা ফোল্ডার (তালা) */
void ui_icon(gfx_surface *s, int x, int y, char kind, uint32_t color);
/* ধাপ ১৪খ: আইকন — ছবি (/usr/share/icons/<image>.png ইত্যাদি) থাকলে ছবি, না থাকলে
 * size ≥ 24 হলে 3D বাক্সে আঁকা চিহ্ন, ছোট হলে শুধু চিহ্ন। image NULL/"" = সরাসরি চিহ্ন */
void ui_draw_icon(gfx_surface *s, int x, int y, int size, const char *image, char kind);
/* ধাপ ২৮চ-৩: ফাইলের নাম দেখে আইকনের নাম — আলাদা ধরনের ছবি (pdf-file, text-file, …) থাকলে
 * সেটা, নইলে সাধারণটা (file / folder); kind-এ আঁকা চিহ্ন (ছবি না থাকলে)। help icons */
const char *ui_file_icon(const char *name, int isdir, int exec, char *kind);
gfx_surface *ui_icon_image(const char *image, int size);   /* ছবি (cache-এ); না পেলে NULL */
/* ধাপ ৩৮ন: ছবির স্বচ্ছ কিনারা বাদ দিয়ে আসল আঁকা অংশ size×size-এ (অনুপাত ঠিক রেখে) — taskbar-এর মতো
 * জায়গায় সব আইকন সমান দেখায়; ছবি না থাকলে ui_draw_icon-এর মতো */
gfx_surface *ui_icon_image_fit(const char *image, int size);
void ui_draw_icon_fit(gfx_surface *s, int x, int y, int size, const char *image, char kind);
void ui_progress(gfx_surface *s, int x, int y, int w, int h, int percent);
void ui_groupbox(gfx_surface *s, int x, int y, int w, int h, const char *title);
void ui_statusbar(gfx_surface *s, int x, int y, int w, int h, const char *text);

/* ---------- উইজেট (ধাপ ১৪খ) ---------- */
#define UI_MENUBAR_H 22
#define UI_TEXTBOX_H 24

struct ui_menuitem {
    const char *label;       /* "-" = বিভাজক রেখা */
    const char *shortcut;    /* "Ctrl+S", "F5", NULL — দেখানো হয় আর চাপলেও কাজ করে */
    int id;                  /* > 0; ui_menubar এটাই ফেরত দেয় */
};
struct ui_menu {
    const char *title;
    const struct ui_menuitem *items;
    int n;
};

typedef struct ui_ctx {
    /* এই ফ্রেমের অবস্থা — পড়ো, বদলিও না */
    gfx_surface *s;          /* আঁকার জায়গা (= gfx_screen()) */
    int w, h;                /* উইন্ডোর মাপ */
    int mx, my, buttons;     /* মাউস (উইন্ডোর ভেতরের স্থানাঙ্ক) */
    int pressed, released;   /* বাঁ বোতাম এই ফ্রেমে চাপা/ছাড়া হল */
    int rpressed;            /* ডান বোতাম চাপা হল */
    int dclick;              /* ডাবল-ক্লিক */
    int wheel;               /* −1 ওপরে, +1 নিচে */
    int key, mods;           /* চাপা কী (0 = নেই); কোনো উইজেট নিলে 0 হয়ে যায় */
    int closing;             /* [X] চাপা হয়েছে (ui_ask_before_close চালু থাকলে) */
    int resized;             /* উইন্ডোর মাপ বদলেছে */
    int blink;               /* লেখার কার্সর এখন দেখা যাবে কিনা (৫০০ ms পরপর বদলায়) */
    long now;                /* ms */
    int tick_ms;             /* > 0 হলে ঘটনা না এলেও এতক্ষণ পরপর নতুন ফ্রেম */
    /* ভেতরের হিসাব */
    int id, hot, active, focus, focus_claimed, want_focus, block, auto_tick;
    int started, quit, ask_close, need_frame, had_input;
    gfx_event pending;
    int has_pending;
    long last_click, blink_at;
    int last_cx, last_cy;
    int tb_cur, tb_off, drag_off;
    const struct ui_menu *mb;
    int mb_n, mb_x, mb_y, mb_open, mb_item;
    /* ধাপ ২৮চ-৩: 1 = এই ফ্রেমে কিছু বদলায়নি — পর্দায় পাঠানো নয় (আগের ছবিই থাকে); পরের ফ্রেমে নিজে 0 */
    int skip_present;
    /* ধাপ ৩৩ঞ: এই ফ্রেমে কিছু টেনে এনে ছাড়া হয়েছে (mx, my = কোথায়, mods = Ctrl/Shift) — ui_drop_files */
    int drop;
    /* ধাপ ৩৪চ: কিবোর্ডে চলাফেরা — Tab/Shift+Tab বোতাম, চেকবক্স, লেখার ঘর, তালিকার মধ্যে ঘোরে;
     * ফোকাস করা বোতামে Enter/Space = চাপা। no_tabnav = 1 (ui_tab_navigation(u, 0)) হলে বন্ধ —
     * যে অ্যাপ Tab নিজে ব্যবহার করে (কোড এডিটর ইত্যাদি)। বাকিগুলো ভেতরের হিসাব। */
    int no_tabnav;
    int kprev, klast, kseen, kgoto, kgoto_new;
} ui_ctx;

void ui_init(ui_ctx *u);                 /* gfx_init / gfx_init_window-এর পরে */
int  ui_run(ui_ctx *u);                  /* আগের ফ্রেম দেখাও, ঘটনার অপেক্ষা; 0 = শেষ করো */
void ui_quit(ui_ctx *u);                 /* পরের ui_run 0 ফেরত দেবে */
void ui_redraw(ui_ctx *u);               /* ঘটনা ছাড়াই আরেকটা ফ্রেম */
/* [X] চাপলে সরাসরি শেষ না করে u->closing = 1 (যেমন "Save changes?" জিজ্ঞেস করতে);
 * তারপর নিজে ui_quit() ডাকো */
void ui_ask_before_close(ui_ctx *u, int on);

int  ui_hwheel(void);        /* ধাপ ৪০থ: পাশের চাকা এই ফ্রেমে — −1 বাঁয়ে, +1 ডানে, 0 */
int ui_hover(ui_ctx *u, int x, int y, int w, int h);      /* মাউস এর ওপরে (মেনু খোলা থাকলে 0) */
int ui_clicked(ui_ctx *u, int x, int y, int w, int h);    /* এই ফ্রেমে এখানে বাঁ-ক্লিক */
int ui_do_button(ui_ctx *u, int x, int y, int w, int h, const char *label);
/* টুলবারের বোতাম: আইকন (ছবি বা চিহ্ন) + লেখা (label NULL হলে শুধু আইকন) */
int ui_do_tool(ui_ctx *u, int x, int y, int w, int h, const char *image, char kind, const char *label);
int ui_do_check(ui_ctx *u, int x, int y, const char *label, int *value);          /* বদলালে 1 */
int ui_do_radio(ui_ctx *u, int x, int y, const char *label, int *value, int mine);
/* এক লাইনের লেখার ঘর (উচ্চতা UI_TEXTBOX_H): 1 = বদলেছে, 2 = Enter চাপা হয়েছে */
int ui_do_textbox(ui_ctx *u, int x, int y, int w, char *buf, int size);
/* ধাপ ১৯ছ: secret-এর ঘর — লেখা দেখায় * , Ctrl+C কাজ করে না; ফেরত ui_do_textbox-এর মতো */
int ui_do_password(ui_ctx *u, int x, int y, int w, char *buf, int size);
int ui_do_password_pill(ui_ctx *u, int x, int y, int w, int h, int rpad, char *buf, int size);   /* ধাপ ৪২y: গোল ঘর */
int ui_do_round_icon(ui_ctx *u, int x, int y, int d, int glyph, int fill);   /* ধাপ ৪২y: গোল আইকন-বোতাম (rozglyph.h) */
void ui_focus_next(ui_ctx *u);           /* পরের লেখার ঘর/তালিকায় ফোকাস */
/* ধাপ ৩৪চ: Tab দিয়ে উইজেট থেকে উইজেটে যাওয়া (চালু থাকে); 0 = বন্ধ, অ্যাপ নিজে Tab নেয় */
void ui_tab_navigation(ui_ctx *u, int on);
/* ধাপ ৩০গ: কয়েক লাইনের লেখার ঘর (h পিক্সেল উঁচু) — Enter নতুন লাইন, Ctrl+Enter = ফেরত 2,
 * Ctrl+V-তে লাইন আর indent থাকে, বাংলা টাইপ চলে। ফেরত 1 = বদলেছে */
int ui_do_textarea(ui_ctx *u, int x, int y, int w, int h, char *buf, int size);
/* ধাপ ৩৬ঠ: বাঁ পাশের পাতা-তালিকা (Settings-এর মতো) — সারি i: y + i*step, উঁচু h।
 * ক্লিক বা Tab-এ ফোকাস; ফোকাস থাকলে ↑ ↓ Home End = পাতা বদল, → বা Enter = পাতার প্রথম উইজেটে,
 * Tab/Shift+Tab = পরের/আগের উইজেট। ফেরত 1 = *sel বদলেছে */
int ui_do_nav(ui_ctx *u, int x, int y, int w, int step, int h, const char *const *items, int n, int *sel);
/* তালিকা: 1 = নির্বাচন বদলেছে, 2 = ডাবল-ক্লিক বা Enter */
int ui_do_list(ui_ctx *u, int x, int y, int w, int h, const char *const *items, int n, int *sel, int *top);
/* ধাপ ২৩ক: এরপরের ui_do_list কোন ফন্টে লিখবে — সারি স্পেস দিয়ে কলামে সাজানো হলে
 * gfx_font_default() (সমান চওড়া, ১৬ px সারি); NULL = আবার মসৃণ UI ফন্ট */
void ui_list_font(gfx_font *font);
/* খাড়া স্ক্রলবার: pos 0..total-page; বদলালে 1 */
int ui_do_vscroll(ui_ctx *u, int x, int y, int w, int h, int *pos, int total, int page);
int ui_do_slider(ui_ctx *u, int x, int y, int w, int *value, int min, int max);
/* মেনু-ফিতা (উচ্চতা UI_MENUBAR_H) — ফ্রেমের শুরুতে ডাকো (অন্য উইজেটের আগে)।
 * বেছে নেওয়া (বা শর্টকাট চাপা) আইটেমের id ফেরত দেয়, নইলে 0। F10 = প্রথম মেনু খোলে */
int ui_menubar(ui_ctx *u, int x, int y, int w, const struct ui_menu *menus, int n);
int ui_shortcut_key(const char *shortcut);   /* "Ctrl+S" → 19, "F5" → GFX_KEY_F5 */

/* ---------- ডায়ালগ (ধাপ ১৪খ) — উত্তর না দেওয়া পর্যন্ত অপেক্ষা করে ---------- */
#define UI_MB_OK          0
#define UI_MB_OKCANCEL    1
#define UI_MB_YESNO       2
#define UI_MB_YESNOCANCEL 3
#define UI_MB_INFO     0x10
#define UI_MB_WARN     0x20
#define UI_MB_ERROR    0x40
#define UI_MB_QUESTION 0x80
enum { UI_CANCEL = 0, UI_OK = 1, UI_YES = 2, UI_NO = 3 };
int ui_msgbox(const char *title, const char *text, int type);
/* ধাপ ৩৩গ: বোতামের নিজের নাম (labels[0..2]; NULL = OK/Yes/No/Cancel); ফেরত একই মানে */
int ui_msgbox_ex(const char *title, const char *text, int type, const char *const *labels);
/* ধাপ ২৪খ: উইন্ডো ছাড়া প্রোগ্রামের জন্য — বার্তাটাই নিজের ছোট উইন্ডো (gfx_init_window/gfx_quit নিজে) */
int ui_msgbox_window(const char *title, const char *text, int type);
int ui_inputbox(const char *title, const char *prompt, char *buf, int size);   /* 1 = OK */
/* ধাপ ১৯ছ: secret চাওয়া (* দেখায়); confirm = 1 হলে দুবার লিখতে হয়। 1 = OK (buf-এ secret) */
int ui_passwordbox(const char *title, const char *prompt, char *buf, int size, int confirm);
/* ধাপ ১৯ছ: ডান-ক্লিকের মেনু (x, y-তে) — বাছাই করা id, বাইরে ক্লিক/Esc = 0।
 * id < 0 = ধূসর আইটেম (দেখায়, চাপা যায় না); label "-" = রেখা */
int ui_popup_menu(const struct ui_menuitem *items, int n, int x, int y);
/* ফাইল বাছাই: path-এ শুরুর ফোল্ডার বা ফাইল; ফেরত 1 হলে path = বাছাই করা ফাইল।
 * save = 1: নতুন নাম লেখা যায়, আগে থাকলে "Replace?" জিজ্ঞেস করে */
int ui_filedlg(const char *title, char *path, int size, int save);
/* ধাপ ৩৮ঝ: সাম্প্রতিক ফাইলের তালিকায় যোগ ($HOME/.rozrecent — Files-এর Home > Recent) */
void ui_recent_add(const char *path);
/* ধাপ ৩৮ঞ: অ্যাপের আঁকা শিরোনাম-ফিতা (gfx_custom_title(1)-এর পরে) — ডানে — □ ✕ আঁকে (y থেকে h উঁচু),
 * আর [drag_x, drag_x+drag_w) ফাঁকা জায়গা টানলে জানালা সরে, ডাবল-ক্লিকে বড়/আগের মাপ। ফেরত: বোতামগুলোর
 * বাঁ কিনারা (ট্যাব এর আগে শেষ করো)। */
#define UI_CAPTION_W 138
int ui_caption(ui_ctx *u, int drag_x, int drag_w, int y, int h);
/* ধাপ ৩৮ঞ: কোন ধরনের ফাইল কোন প্রোগ্রামে খুলবে — $HOME/.rozopen (ইউজারের পছন্দ) আগে, তারপর
 * /etc/rozopen.conf (rozOS-এর ডিফল্ট); প্রতি লাইনে ".ext PROGRAM"। প্রোগ্রাম বসানো না থাকলে বাদ।
 * ui_assoc_get: পাওয়া গেলে 1 আর prog-এ নাম; ui_assoc_set: prog NULL/"" = ইউজারের পছন্দ মোছা।
 * ui_assoc_ext: পথ থেকে ছোট-হাতের ".ext" (না থাকলে "") */
int ui_assoc_get(const char *path, char *prog, int n);
int ui_assoc_set(const char *ext, const char *prog);

/* ধাপ ৩৮ড: ডিস্কের দেখানোর নাম (Files-এর This PC/বাঁ তালিকা, rozwm-এর USB বার্তা) — rozos_mounts-এর এক
 * লাইনের অংশ থেকে: নাম (label) থাকলে "PENTEST (USB)"; USB-তে নাম না থাকলে মডেল "JetFlash Transcend 4GB (USB)";
 * নইলে আগের মতো "NVMe nvmea3 (ntfs)" */
void ui_disk_name(const char *dev, const char *mp, const char *fs, const char *kind, const char *label, char *out, size_t n);
void ui_assoc_ext(const char *path, char *ext, int n);

/* ---------- সাহায্য (ধাপ ১৪খ) ---------- */
/* প্রোগ্রাম আলাদা চালানো (অপেক্ষা না করে); dir = কাজের ফোল্ডার (NULL = এখানেই) */
int  ui_launch(const char *const argv[], const char *dir);
/* ধাপ ৩৬ট: Trash (Recycle Bin) — $HOME/.local/share/Trash/files (জিনিস) আর info/NAME.trashinfo
 * (আগের জায়গা Path= আর DeletionDate=, freedesktop-এর মতো)। নিজে খালি না করা পর্যন্ত থাকে।
 * ui_trash_dirs: ফোল্ডার দুটো (দরকারে বানায়), 0 = ঠিক।
 * ui_trash_put: path Trash-এ সরানো (একই নাম থাকলে " (2)" ...), 0 = ঠিক; -1 + errno
 *   (EXDEV = অন্য ড্রাইভে — সেখানে Trash নেই, ডাকা প্রোগ্রাম জিজ্ঞেস করে সরাসরি মোছে)।
 * ui_trash_restore: Trash-এর NAME আগের জায়গায় (সেখানে একই নাম থাকলে নতুন নাম; ফোল্ডার না থাকলে
 *   বানায়); dest-এ কোথায় গেল; 0 = ঠিক।
 * ui_trash_forget: NAME-এর info মোছা (জিনিসটা চিরতরে মোছার পরে)।
 * ui_trash_count: Trash-এ কয়টা জিনিস। */
int  ui_trash_dirs(char *files, int fsize, char *info, int isize);
int  ui_trash_put(const char *path);
int  ui_trash_restore(const char *name, char *dest, int dsize);
void ui_trash_forget(const char *name);
int  ui_trash_count(void);
/* ক্লিপবোর্ড — /tmp/.clipboard, rozterm-এর সাথে একই */
/* ধাপ ৩৩ঞ: Drag and drop — ফাইল/ফোল্ডারের পথ টেনে নেওয়া শুরু (বাঁ বোতাম চাপা থাকতে, মাউস একটু
 * সরলে ডাকো); 0 = শুরু হলো। ছাড়ার পরে লক্ষ্য-জানালায় u->drop = 1, ui_drop_files দিয়ে তালিকা
 * (malloc — ui_drop_free দিয়ে ছাড়ো); ফেরত সংখ্যা (০ = কিছু নেই) */
int  ui_drag_files(ui_ctx *u, const char *const *paths, int n);
int  ui_drop_files(char ***list);
void ui_drop_free(char **list, int n);
int  ui_clip_set(const char *text, int len);
char *ui_clip_get(int *len);             /* malloc করা (free করো); খালি হলে NULL */

#ifdef __cplusplus
}
#endif

#endif
