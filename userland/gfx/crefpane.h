/* rozOS — crefpane.h: C সহায়িকার পুরো UI (ধাপ ৩৮ঙ)
 *
 * আগে এটা শুধু crefview.c-তে ছিল (ধাপ ১৯ক: তালিকা, খোঁজা, পাতা, See also লিংক, Back/Index, Copy example,
 * Try it, Copy syntax)। এখন একই কোড দুই জায়গায়: crefview জানালা (পুরোটা জুড়ে) আর Code-এর ডানের পিন করা
 * প্যানেল (F9)। বোতামগুলো আইকন (মাউস রাখলে নাম)। একটা প্রোগ্রামে একটাই প্যানেল (static অবস্থা)।
 *
 *   cp_init(ui, mono)           শুরু (cref_load আগে)
 *   cp_open_arg(name)           crefview NAME-এর মতো — সেই পাতা বা খোঁজা
 *   cp_follow(word)             Code: কার্সরের শব্দ — খোঁজার ঘর ফাঁকা থাকলে সেই পাতা নিজে থেকে
 *   cp_frame(x, y, w, h)        আঁকা আর মাউস/কী (জানালার যেকোনো জায়গায়)
 *   cp_draw_tip()               ফ্রেমের শেষে (আইকনের নাম)
 *   cp_search_focused()         খোঁজার ঘরে লেখা চলছে কিনা (Code তখন কী এডিটরে পাঠায় না) */
#ifndef ROZOS_CREFPANE_H
#define ROZOS_CREFPANE_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <rozui.h>
#include <rozglyph.h>
#include <rozcref.h>

#define CP_MAXITEMS 2048
#define CP_MAXLINES 4000
#define CP_LIST_W 270
#define CP_TOOL_H 36
#define CP_STATUS_H 22

enum { CP_L_TEXT, CP_L_TITLE, CP_L_HEAD, CP_L_SYNTAX, CP_L_CODE, CP_L_LINKS, CP_L_GAP };

typedef struct { int kind; char *text; } cp_dline;

static ui_ctx *cpU;                             /* ৩৮ঙ: যে জানালার ui (crefview বা Code) */
static char cp_search[64], cp_last_search[64] = "\x01";
static const char *cp_items[CP_MAXITEMS];
static const cref_entry *cp_item_ent[CP_MAXITEMS];
static const char *cp_item_hdr[CP_MAXITEMS];          /* হেডারের সারি হলে হেডারের নাম */
static char *cp_item_buf[CP_MAXITEMS];
static int cp_nitems, cp_sel = -1, cp_list_top;
static char cp_last_built_search;                  /* আগের তালিকা খোঁজার ফল ছিল কিনা */
static const cref_entry *cp_cur;                   /* দেখানো পাতা (NULL = হেডারের সূচি/স্বাগত) */
static const char *cp_cur_hdr;
static cp_dline cp_lines[CP_MAXLINES];
static int cp_nlines, cp_scroll, cp_wrap_cols;
static const char *cp_back[64];
static int cp_nback;
static char cp_status[160];
static gfx_font *cp_mono;

/* ---------- তালিকা ---------- */

static void cp_free_items(void)
{
    int i;
    for (i = 0; i < cp_nitems; i++) free(cp_item_buf[i]);
    cp_nitems = 0;
}

static void cp_add_item(const char *label, const cref_entry *e, const char *hdr)
{
    if (cp_nitems >= CP_MAXITEMS) return;
    cp_item_buf[cp_nitems] = strdup(label);
    cp_items[cp_nitems] = cp_item_buf[cp_nitems] ? cp_item_buf[cp_nitems] : "";
    cp_item_ent[cp_nitems] = e;
    cp_item_hdr[cp_nitems] = hdr;
    cp_nitems++;
}

static void cp_build_items(void)
{
    char b[96];
    int i, old_top = cp_list_top, same = !cp_search[0] == !cp_last_built_search;
    cp_free_items();
    if (cp_search[0]) {
        static const cref_entry *hits[CP_MAXITEMS];
        int n = cref_search(cp_search, hits, CP_MAXITEMS);
        for (i = 0; i < n; i++) {
            snprintf(b, sizeof(b), "%s", hits[i]->name);
            cp_add_item(b, hits[i], NULL);
        }
    } else {
        const char *prev = NULL;
        for (i = 0; i < cref_count(); i++) {
            const cref_entry *e = cref_at(i);
            if (!prev || strcmp(prev, e->header)) {
                snprintf(b, sizeof(b), "[ %s ]", !strcmp(e->header, "c++") ? "C++ language" :   /* ধাপ ১৭গ */
                         strcmp(e->header, "language") ? e->header : "C language");
                cp_add_item(b, NULL, e->header);
                prev = e->header;
            }
            snprintf(b, sizeof(b), "   %s", e->name);
            cp_add_item(b, e, NULL);
        }
    }
    cp_sel = -1;
    cp_list_top = same ? old_top : 0;
    cp_last_built_search = cp_search[0];
    for (i = 0; i < cp_nitems; i++)
        if ((cp_cur && cp_item_ent[i] == cp_cur) || (!cp_cur && cp_cur_hdr && cp_item_hdr[i] == cp_cur_hdr)) { cp_sel = i; break; }
    /* বেছে নেওয়াটা তালিকায় দেখা না গেলে সেখানে সরানো (প্রায় ২৫ সারি দেখা যায়) */
    if (cp_sel >= 0 && (cp_sel < cp_list_top || cp_sel > cp_list_top + 24)) cp_list_top = cp_sel > 8 ? cp_sel - 8 : 0;
}

/* ---------- পাতা তৈরি ---------- */

static void cp_clear_lines(void)
{
    int i;
    for (i = 0; i < cp_nlines; i++) free(cp_lines[i].text);
    cp_nlines = 0;
}

static void cp_add_line(int kind, const char *s, size_t n)
{
    if (cp_nlines >= CP_MAXLINES) return;
    cp_lines[cp_nlines].kind = kind;
    cp_lines[cp_nlines].text = (char *)malloc(n + 1);
    if (cp_lines[cp_nlines].text) {
        memcpy(cp_lines[cp_nlines].text, s, n);
        cp_lines[cp_nlines].text[n] = 0;
    }
    cp_nlines++;
}

/* ধাপ ৪০ঞ: বাংলা (ASCII-র বাইরে) লাইন — বাইট নয়, আঁকা চওড়া মেপে শব্দে ভাঙা (অক্ষরের মাঝে কখনো নয়) */
static int cp_has_utf8(const char *s, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) if ((unsigned char)s[i] >= 0x80) return 1;
    return 0;
}

static void cp_wrap_utf8(int kind, const char *p, size_t len, int indent, int cols)
{
    char buf[600];
    const char *w = p, *end = p + len;
    int px = cols * gfx_font_width(cp_mono);
    while (w < end) {
        const char *brk = NULL, *q = w;
        size_t n;
        while (q < end) {                            /* পরের শব্দের শেষ পর্যন্ত মাপা */
            const char *e = q;
            while (e < end && *e == ' ') e++;
            while (e < end && *e != ' ') e++;
            n = (size_t)(e - w);
            if (n > sizeof(buf) - 20) break;
            memcpy(buf, w, n);
            buf[n] = 0;
            if (brk && gfx_text_width(cp_mono, buf) > px) break;
            brk = e;
            q = e;
        }
        if (!brk) brk = end;
        n = (size_t)(brk - w);
        if (n > sizeof(buf) - 20) {                  /* খুব লম্বা শব্দ: UTF-8 সীমায় কাটা */
            n = sizeof(buf) - 20;
            while (n > 0 && ((unsigned char)w[n] & 0xC0) == 0x80) n--;
            brk = w + n;
        }
        memset(buf, ' ', (size_t)indent);
        memcpy(buf + indent, w, n);
        cp_add_line(kind, buf, n + (size_t)indent);
        w = brk;
        while (w < end && *w == ' ') w++;
    }
}

/* লেখা ভেঙে লাইনে (স্পেস দিয়ে শুরু লাইন — কোড/তালিকা — ভাঙা হয় না) */
static void cp_add_wrapped(int kind, const char *text, int indent)
{
    const char *p = text;
    char pad[16];
    int cols = cp_wrap_cols - indent;
    memset(pad, ' ', sizeof(pad));
    if (indent > 15) indent = 15;
    if (cols < 20) cols = 20;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char buf[600];
        if (len == 0) cp_add_line(kind == CP_L_CODE ? CP_L_CODE : CP_L_GAP, "", 0);   /* কোডের ফাঁকা লাইনেও পটভূমি */
        else if (p[0] != ' ' && cp_has_utf8(p, len)) cp_wrap_utf8(kind, p, len, indent, cols);   /* ধাপ ৪০ঞ */
        else if (p[0] == ' ' || (int)len <= cols) {
            size_t n = len < sizeof(buf) - 20 ? len : sizeof(buf) - 20;
            memcpy(buf, pad, (size_t)indent);
            memcpy(buf + indent, p, n);
            cp_add_line(kind, buf, n + (size_t)indent);
        } else {
            const char *w = p, *end = p + len;
            while (w < end) {
                const char *brk = w + cols < end ? w + cols : end, *q;
                if (brk < end) {
                    for (q = brk; q > w && *q != ' '; q--) {
                    }
                    if (q > w) brk = q;
                }
                memcpy(buf, pad, (size_t)indent);
                memcpy(buf + indent, w, (size_t)(brk - w));
                cp_add_line(kind, buf, (size_t)(brk - w) + (size_t)indent);
                w = brk;
                while (w < end && *w == ' ') w++;
            }
        }
        p = eol ? eol + 1 : p + len;
    }
}

static void cp_build_page(void)
{
    char b[256];
    int i;
    cp_clear_lines();
    cp_scroll = 0;
    if (cp_cur) {
        const cref_entry *e = cp_cur;
        cp_add_line(CP_L_TITLE, e->name, strlen(e->name));
        if (!strcmp(e->header, "c++")) snprintf(b, sizeof(b), "C++ language (g++)");      /* ধাপ ১৭গ */
        else snprintf(b, sizeof(b), strcmp(e->header, "language") ? "#include <%s>" : "C language", e->header);
        cp_add_line(CP_L_TEXT, b, strlen(b));
        if (*e->summary) cp_add_wrapped(CP_L_TEXT, e->summary, 0);
        if (*e->also) {
            snprintf(b, sizeof(b), cref_lang() ? "একই পাতা: %s" : "Also: %s", e->also);
            cp_add_wrapped(CP_L_TEXT, b, 0);
        }
        if (*e->syntax) {
            cp_add_line(CP_L_GAP, "", 0);
            if (cref_lang()) cp_add_line(CP_L_HEAD, "গঠন (Syntax)", strlen("গঠন (Syntax)"));   /* ধাপ ৪০ঞ */
            else cp_add_line(CP_L_HEAD, "Syntax", 6);
            cp_add_wrapped(CP_L_SYNTAX, e->syntax, 2);
        }
        if (*e->desc) {
            cp_add_line(CP_L_GAP, "", 0);
            if (cref_lang() && e->bn_text[1]) cp_add_line(CP_L_HEAD, "বিবরণ", strlen("বিবরণ"));
            else cp_add_line(CP_L_HEAD, "Description", 11);
            cp_add_wrapped(CP_L_TEXT, e->desc, 0);
        }
        if (*e->returns) {
            cp_add_line(CP_L_GAP, "", 0);
            if (cref_lang() && e->bn_text[2]) cp_add_line(CP_L_HEAD, "ফেরত দেয়", strlen("ফেরত দেয়"));
            else cp_add_line(CP_L_HEAD, "Returns", 7);
            cp_add_wrapped(CP_L_TEXT, e->returns, 0);
        }
        if (*e->see) {
            cp_add_line(CP_L_GAP, "", 0);
            if (cref_lang()) cp_add_line(CP_L_HEAD, "আরও দেখুন", strlen("আরও দেখুন"));
            else cp_add_line(CP_L_HEAD, "See also", 8);
            cp_add_line(CP_L_LINKS, e->see, strlen(e->see));
        }
        if (*e->example) {
            cp_add_line(CP_L_GAP, "", 0);
            if (cref_lang()) cp_add_line(CP_L_HEAD, "উদাহরণ  (Copy, বা Try it - তারপর Code-এ F5)",
                                         strlen("উদাহরণ  (Copy, বা Try it - তারপর Code-এ F5)"));
            else cp_add_line(CP_L_HEAD, "Example  (Copy, or Try it - then F5 in Code)", 44);
            cp_add_wrapped(CP_L_CODE, e->example, 1);
        }
    } else if (cp_cur_hdr) {
        snprintf(b, sizeof(b), strcmp(cp_cur_hdr, "language") ? "<%s>" : "The C language", cp_cur_hdr);
        cp_add_line(CP_L_TITLE, b, strlen(b));
        cp_add_line(CP_L_TEXT, "Click a name below, or pick one in the list.", 44);
        cp_add_line(CP_L_GAP, "", 0);
        for (i = 0; i < cref_count(); i++) {
            const cref_entry *e = cref_at(i);
            if (strcmp(e->header, cp_cur_hdr)) continue;
            cp_add_line(CP_L_LINKS, e->name, strlen(e->name));
            if (*e->summary) cp_add_wrapped(CP_L_TEXT, e->summary, 4);
        }
    } else {
        cp_add_line(CP_L_TITLE, "C reference", 11);
        cp_add_wrapped(CP_L_TEXT,
                    "Every function of the C library in rozOS with its syntax, what it does, what it returns "
                    "and a small program that uses it - like the help of Turbo C.\n\n"
                    "  - pick a name in the list on the left, or type in the search box\n"
                    "  - In Code and edit: Ctrl+F1 on a word opens its page, Shift+F1 this index\n"
                    "  - Copy puts the example on the clipboard; Try it opens it in Code (F5 runs it)\n"
                    "  - In a terminal: cref printf, cref -k string, cref -x printf > p.c\n\n"
                    "Start with the C language topics at the top of the list.", 0);
    }
}

static void cp_open_entry(const cref_entry *e, int remember)
{
    if (!e) return;
    if (remember && (cp_cur || cp_cur_hdr) && cp_nback < 64) cp_back[cp_nback++] = cp_cur ? cp_cur->name : cp_cur_hdr;
    cp_cur = e;
    cp_cur_hdr = NULL;
    cp_build_page();
    cp_build_items();
    cp_status[0] = 0;
}

static void cp_open_header(const char *h, int remember)
{
    if (remember && (cp_cur || cp_cur_hdr) && cp_nback < 64) cp_back[cp_nback++] = cp_cur ? cp_cur->name : cp_cur_hdr;
    cp_cur = NULL;
    cp_cur_hdr = h;
    cp_build_page();
    cp_build_items();
}

static void cp_go_back(void)
{
    const char *n;
    const cref_entry *e;
    int i;
    if (cp_nback == 0) return;
    n = cp_back[--cp_nback];
    e = cref_find(n);
    if (e && !strcmp(e->name, n)) { cp_open_entry(e, 0); return; }
    for (i = 0; i < cref_count(); i++)
        if (!strcmp(cref_at(i)->header, n)) { cp_open_header(cref_at(i)->header, 0); return; }
}

static void cp_try_it(void)
{
    char path[128], name[48];
    const char *argv[3];
    FILE *f;
    int i, j = 0, lua, cpp;
    if (!cp_cur || !*cp_cur->example) return;
    for (i = 0; cp_cur->name[i] && j < (int)sizeof(name) - 1; i++)
        name[j++] = isalnum((unsigned char)cp_cur->name[i]) ? cp_cur->name[i] : '_';
    name[j] = 0;
    /* ধাপ ১৯গ: Lua-র game মডিউলের পাতা (header "lua game") — .lua ফাইল, luagame দিয়ে চালানো */
    lua = !strcmp(cp_cur->header, "lua game");
    cpp = cref_is_cpp(cp_cur);                      /* ধাপ ১৭গ: C++ — .cpp, Code g++ দিয়ে বানায় */
    snprintf(path, sizeof(path), "/tmp/cref-%s.%s", name, lua ? "lua" : cpp ? "cpp" : "c");
    f = fopen(path, "w");
    if (!f) {
        snprintf(cp_status, sizeof(cp_status), "cannot write %s", path);
        return;
    }
    fprintf(f, "%s\n", cp_cur->example);
    fclose(f);
    if (lua) {
        argv[0] = "luagame";
        argv[1] = path;
        argv[2] = NULL;
        ui_launch(argv, "/tmp");
        snprintf(cp_status, sizeof(cp_status), "Running %s with luagame (edit it in Code, run: luagame %s)", path, path);
        return;
    }
    argv[0] = "code";
    argv[1] = path;
    argv[2] = NULL;
    ui_launch(argv, "/tmp");
    snprintf(cp_status, sizeof(cp_status), cpp ? "Opened %s in Code - F5 compiles with g++ (rozpkg install binutils gcc) and runs"
                                         : "Opened %s in Code - press F5 to compile and run", path);
}

/* ---------- আঁকা ---------- */

static void cp_draw_page(int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    int lh = gfx_font_height(cp_mono) + 2, cw = gfx_font_width(cp_mono), rows = (h - 12) / lh, i, yy;
    int cols = (w - 34) / cw;
    if (cols != cp_wrap_cols && cols > 20) {
        cp_wrap_cols = cols;
        cp_build_page();
    }
    ui_sunken(cpU->s, x, y, w, h, T->field);
    if (cpU->wheel && ui_hover(cpU, x, y, w, h)) cp_scroll += cpU->wheel * 3;
    if (cp_scroll > cp_nlines - rows) cp_scroll = cp_nlines - rows;
    if (cp_scroll < 0) cp_scroll = 0;
    gfx_set_clip(cpU->s, x + 2, y + 2, w - 20, h - 4);
    yy = y + 8;
    for (i = cp_scroll; i < cp_nlines && yy < y + h - lh; i++, yy += lh) {
        cp_dline *l = &cp_lines[i];
        int tx = x + 12;
        switch (l->kind) {
        case CP_L_TITLE:
            gfx_fill_rect(cpU->s, x + 2, yy - 4, w - 22, lh + 4, T->select);
            gfx_text(cpU->s, cp_mono, tx, yy, l->text, GFX_RGB(255, 230, 140));
            break;
        case CP_L_HEAD:
            gfx_text(cpU->s, cp_mono, tx, yy, l->text, GFX_RGB(120, 200, 255));
            gfx_hline(cpU->s, tx, yy + lh - 2, (int)strlen(l->text) * cw, GFX_RGB(70, 120, 170));
            break;
        case CP_L_SYNTAX:
            gfx_text(cpU->s, cp_mono, tx, yy, l->text, GFX_RGB(255, 220, 120));
            break;
        case CP_L_CODE:
            gfx_fill_rect(cpU->s, x + 6, yy - 1, w - 30, lh, GFX_RGB(16, 22, 28));
            gfx_text(cpU->s, cp_mono, tx, yy, l->text, GFX_RGB(170, 235, 170));
            break;
        case CP_L_LINKS: {
            /* প্রতিটা শব্দ আলাদা লিংক */
            char word[64];
            const char *p = l->text;
            int lx = tx;
            while (*p) {
                int n = 0;
                while (*p == ' ') p++;
                while (*p && *p != ' ' && n < 63) word[n++] = *p++;
                word[n] = 0;
                if (!n) break;
                {
                    int ww = n * cw, hov = ui_hover(cpU, lx, yy, ww, lh);
                    gfx_text(cpU->s, cp_mono, lx, yy, word, hov ? GFX_RGB(255, 255, 255) : GFX_RGB(110, 190, 255));
                    gfx_hline(cpU->s, lx, yy + lh - 3, ww, GFX_RGB(80, 140, 220));
                    if (ui_clicked(cpU, lx, yy, ww, lh)) {
                        const cref_entry *e = cref_find(word);
                        if (e) {
                            gfx_reset_clip(cpU->s);
                            cp_open_entry(e, 1);
                            return;
                        }
                        snprintf(cp_status, sizeof(cp_status), "no page for '%s'", word);
                    }
                    lx += ww + 2 * cw;
                }
            }
            break;
        }
        case CP_L_GAP:
            break;
        default:
            gfx_text(cpU->s, cp_mono, tx, yy, l->text, T->field_text);
            break;
        }
    }
    gfx_reset_clip(cpU->s);
    if (cp_nlines > rows) ui_do_vscroll(cpU, x + w - 18, y + 2, 16, h - 4, &cp_scroll, cp_nlines, rows);
    /* কী: পাতা স্ক্রল (খোঁজার ঘরে লেখার সময় নয়) */
    if (cpU->key == GFX_KEY_PAGE_DOWN) { cp_scroll += rows - 2; cpU->key = 0; }
    else if (cpU->key == GFX_KEY_PAGE_UP) { cp_scroll -= rows - 2; cpU->key = 0; }
}

/* ---------- ধাপ ৩৮ঙ: আইকন-বোতাম আর নাম ---------- */
static const char *cp_tip;
static int cp_tip_x, cp_tip_y, cp_search_id;

static int cp_icon(int x, int y, int sz, int glyph, const char *tip, int enabled)
{
    const struct ui_theme *T = ui_theme_get();
    int hov = ui_hover(cpU, x, y, sz, sz);
    uint32_t col = enabled ? T->text : T->text_dim;
    if (hov && enabled) ug_fill_rrect(cpU->s, x, y, sz, sz, 6, ug_mix(T->face, T->text, 14));
    ug_glyph(cpU->s, glyph, x + (sz - 18) / 2, y + (sz - 18) / 2, 18, col);
    if (hov && tip) { cp_tip = tip; cp_tip_x = x + sz / 2; cp_tip_y = y + sz + 4; }
    return enabled && ui_clicked(cpU, x, y, sz, sz);
}

/* ধাপ ৪০ঞ: লেখার আইকন (বাংলা/ইংরেজি বদল — "বা" বা "EN") */
static int cp_text_icon(int x, int y, int sz, const char *label, const char *tip)
{
    const struct ui_theme *T = ui_theme_get();
    int hov = ui_hover(cpU, x, y, sz, sz), tw = gfx_text_width(NULL, label);
    if (hov) ug_fill_rrect(cpU->s, x, y, sz, sz, 6, ug_mix(T->face, T->text, 14));
    gfx_text(cpU->s, NULL, x + (sz - tw) / 2, y + (sz - gfx_font_height(NULL)) / 2, label, T->text);
    if (hov && tip) { cp_tip = tip; cp_tip_x = x + sz / 2; cp_tip_y = y + sz + 4; }
    return ui_clicked(cpU, x, y, sz, sz);
}

static void cp_draw_tip(void)
{
    const struct ui_theme *T = ui_theme_get();
    int w, x;
    if (!cp_tip) return;
    w = gfx_text_width(NULL, cp_tip) + 16;
    x = cp_tip_x - w / 2;
    if (x + w > cpU->w - 4) x = cpU->w - 4 - w;
    if (x < 4) x = 4;
    ug_fill_rrect(cpU->s, x, cp_tip_y, w, 24, 6, ug_mix(T->window_bg, T->text, 85));
    gfx_text(cpU->s, NULL, x + 8, cp_tip_y + 4, cp_tip, T->window_bg);
    cp_tip = NULL;
}

static void cp_init(ui_ctx *u, gfx_font *m)
{
    cpU = u;
    cp_mono = m;
    cp_wrap_cols = 80;
}

/* crefview NAME (ধাপ ১৯ক-এর main-এর অংশ) */
__attribute__((unused)) static void cp_open_arg(const char *name)
{
    const cref_entry *e = cref_find(name), *hits[1];
    if (!e && cref_search(name, hits, 1) == 1) e = hits[0];
    if (e) cp_open_entry(e, 0);
    else {
        snprintf(cp_search, sizeof(cp_search), "%s", name);
        snprintf(cp_status, sizeof(cp_status), "no page called '%s' - these mention it", name);
    }
}

static void cp_start(void)
{
    if (!cp_cur) cp_build_page();
    cp_build_items();
}

/* Code: কার্সরের শব্দ বদলালে (আর খোঁজার ঘর ফাঁকা হলে) সেই পাতা — Back-এ আগেরটায় ফেরা যায় */
__attribute__((unused)) static void cp_follow(const char *word)
{
    static char lastw[64];
    const cref_entry *e;
    if (!strcmp(word, lastw)) return;
    snprintf(lastw, sizeof(lastw), "%s", word);
    if (cp_search[0] || !word[0]) return;
    e = cref_find(word);
    if (e && e != cp_cur && !strcmp(e->name, word)) cp_open_entry(e, 1);
}

__attribute__((unused)) static int cp_search_focused(void) { return cp_search_id && cpU->focus == cp_search_id; }

static void cp_frame(int X, int Y, int W, int H)
{
    const struct ui_theme *T = ui_theme_get();
    int x, r, listh, list_w, sw;
    if (strcmp(cp_search, cp_last_search)) {
        snprintf(cp_last_search, sizeof(cp_last_search), "%s", cp_search);
        cp_build_items();
    }
    /* তালিকার চওড়া: বড় জানালায় আগের মতো ২৭০, সরু প্যানেলে ৩৫% (কমপক্ষে ১৬০) */
    list_w = W >= 760 ? CP_LIST_W : W * 35 / 100;
    if (list_w < 160) list_w = 160;

    gfx_fill_rect(cpU->s, X, Y, W, H, T->face);  /* ফাঁকগুলোতে আগের ছবি (tooltip) যেন না থাকে */
    /* টুলবার: খোঁজার ঘর + আইকন */
    ui_panel(cpU->s, X, Y, W, CP_TOOL_H, T->face, 1);
    ug_glyph(cpU->s, UG_SEARCH, X + 8, Y + 9, 18, T->text_dim);
    sw = list_w - 34;
    if (sw > 260) sw = 260;
    cp_search_id = cpU->id + 1;                  /* পরের উইজেটটাই খোঁজার ঘর */
    r = ui_do_textbox(cpU, X + 30, Y + 6, sw, cp_search, sizeof(cp_search));
    if (r == 2) {                                        /* Enter: প্রথম মিল খোলা */
        const cref_entry *e = cref_find(cp_search), *hits[1];
        if (!e && cref_search(cp_search, hits, 1) == 1) e = hits[0];
        if (e) cp_open_entry(e, 1);
        else snprintf(cp_status, sizeof(cp_status), "nothing found for '%s'", cp_search);
    }
    x = X + 30 + sw + 8;
    if (cp_icon(x, Y + 4, 28, UG_ARROW_LEFT, "Back (Alt+Left)", cp_nback > 0) ||
        (cpU->key == GFX_KEY_LEFT && (cpU->mods & GFX_MOD_ALT))) cp_go_back();
    x += 32;
    if (cp_icon(x, Y + 4, 28, UG_APPS, "Index - every page", 1)) {
        cp_search[0] = 0;
        cp_cur = NULL;
        cp_cur_hdr = NULL;
        cp_nback = 0;
        cp_build_page();
        cp_build_items();
    }
    x += 32;
    if (cp_icon(x, Y + 4, 28, UG_COPY, "Copy example", cp_cur && *cp_cur->example)) {
        ui_clip_set(cp_cur->example, (int)strlen(cp_cur->example));
        snprintf(cp_status, sizeof(cp_status), "Example copied - paste it with Ctrl+V in Code or edit");
    }
    x += 32;
    if (cp_icon(x, Y + 4, 28, UG_PLAY, "Try it - open the example in Code (F5 runs it)", cp_cur && *cp_cur->example)) cp_try_it();
    x += 32;
    if (cp_icon(x, Y + 4, 28, UG_CODE, "Copy syntax", cp_cur && *cp_cur->syntax)) {
        ui_clip_set(cp_cur->syntax, (int)strlen(cp_cur->syntax));
        snprintf(cp_status, sizeof(cp_status), "Syntax copied");
    }
    x += 32;                                     /* ধাপ ৪০ঞ: বাংলা/ইংরেজি — এখন যেটা, সেটাই দেখায় */
    if (cp_text_icon(x, Y + 4, 28, cref_lang() ? "বা" : "EN",
                     cref_lang() ? "বাংলা - click for English" : "English - click for Bangla (বাংলা)")) {
        cref_set_lang(!cref_lang());
        cref_save_lang();
        cp_build_page();
        cp_build_items();
        if (cref_lang()) snprintf(cp_status, sizeof(cp_status), "বাংলা: %d টা পাতা বাংলায়, বাকিগুলো ইংরেজিতে",
                                  cref_bn_count());
        else snprintf(cp_status, sizeof(cp_status), "English");
    }

    /* বাঁয়ে তালিকা, ডানে পাতা */
    listh = H - CP_TOOL_H - CP_STATUS_H - 8;
    r = ui_do_list(cpU, X + 4, Y + CP_TOOL_H + 4, list_w, listh, cp_items, cp_nitems, &cp_sel, &cp_list_top);
    if (r && cp_sel >= 0 && cp_sel < cp_nitems) {
        if (cp_item_ent[cp_sel] && cp_item_ent[cp_sel] != cp_cur) cp_open_entry(cp_item_ent[cp_sel], 1);
        else if (cp_item_hdr[cp_sel] && cp_item_hdr[cp_sel] != cp_cur_hdr) cp_open_header(cp_item_hdr[cp_sel], 1);
    }
    cp_draw_page(X + list_w + 8, Y + CP_TOOL_H + 4, W - list_w - 12, listh);

    {
        char st[200];
        if (cp_status[0]) snprintf(st, sizeof(st), "%s", cp_status);
        else snprintf(st, sizeof(st), "%d pages - Alt+Left goes back, PageUp/PageDown scroll", cref_count());
        ui_statusbar(cpU->s, X, Y + H - CP_STATUS_H, W, CP_STATUS_H, st);
    }
}

#endif
