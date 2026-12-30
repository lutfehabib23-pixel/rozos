/* rozOS — Code: গ্রাফিক্যাল C এডিটর (ধাপ ১৪খ)
 *
 *   code [ফাইল]
 *
 * মেনু (File Edit Search Build View Help) — প্রতিটা কাজের পাশে শর্টকাট লেখা:
 *   Ctrl+N নতুন, Ctrl+O খোলো, Ctrl+S সেভ, F12 অন্য নামে সেভ, Ctrl+Q বন্ধ
 *   Ctrl+Z/Ctrl+Y undo/redo, Ctrl+X/C/V কাটা/কপি/পেস্ট, Ctrl+A সব
 *   Ctrl+F খোঁজা, F3 আবার, Ctrl+E বদলানো, Ctrl+G লাইনে যাও
 *   Ctrl+B (F7) কম্পাইল, Ctrl+R (F5) কম্পাইল করে চালাও — আলাদা টার্মিনাল-উইন্ডোতে
 *   F8 Output প্যানেল, F1 সাহায্য
 *   ধাপ ৩৮ঘ: F9 (৩৮দ থেকে F6; View > C reference panel) — ডানে C সহায়িকার প্যানেল: কার্সর যে শব্দে (printf …) তার পাতা
 *   নিজে থেকেই দেখায়; না মিললে সব নামের তালিকা (ক্লিকে পাতা)
 * C-র রঙিন লেখা (keyword, type, string, comment, #include), লাইন নম্বর, মাউসে কার্সর বসানো
 * ও টেনে বাছাই, ডাবল-ক্লিকে শব্দ, স্ক্রলবার, auto-indent। কম্পাইলের ভুলের লাইনে ক্লিক
 * করলে সেই লাইনে যায়। উইন্ডো বড়/ছোট (বা পুরো পর্দা) করলে সব নতুন মাপে বসে যায়।
 * ক্লিপবোর্ড টার্মিনালের সাথে এক (/tmp/.clipboard)। rozui-র উইজেট দিয়ে বানানো —
 * নিজের প্রোগ্রামে কীভাবে মেনু/ডায়ালগ বানাতে হয় তার উদাহরণও (help rozui)। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <stdarg.h>
#include <signal.h>
#include <pty.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozbn.h>
#include <rozcref.h>                             /* ধাপ ৩৮ঘ: ডানের C সহায়িকা প্যানেল */
#include "crefpane.h"                            /* ধাপ ৩৮ঙ: crefview-এর পুরো UI (খোঁজা, তালিকা, আইকন) */
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

#define TOOL_H   32
#define STATUS_H 22
#define OUT_ROWS 7
#define TABW     4
#define UNDO_MAX 64

struct line { char *s; int len, cap; unsigned char st; };
/* UTF-8: পরের বাইটগুলো (10xxxxxx) পর্দায় জায়গা নেয় না — পুরো অক্ষর একটা ঘর (ফন্টে বাংলা
 * নেই, তাই একটা বিন্দু-চিহ্ন দেখায়; ফাইলের বাইট যেমন ছিল তেমনই থাকে) */
#define CONT(c) ((((unsigned char)(c)) & 0xC0) == 0x80)

static struct line *L;
static int nl, capl;
static int cx, cy;                    /* কার্সর: বাইট, লাইন */
static int want_col = -1;             /* ওপর-নিচে যাওয়ার সময় কলাম মনে রাখা */
static int sel_on, sx, sy;            /* বাছাইয়ের শুরু (anchor) */
static int top, left;                 /* স্ক্রল: লাইন, কলাম */
static char path[512];
static int untitled, modified, makefile_mode;
static gfx_font *font;
static int cw = 8, chh = 16, font_px = 16;
static int show_numbers = 1, show_output;
static int show_cref;                            /* ধাপ ৩৮ঘ: ডানের C সহায়িকা প্যানেল (F6; ৩৮দ-এর আগে F9) */
/* ধাপ ৩৮ঙ: পুরো C reference জানালা ডানে পিন — এডিটর আর প্যানেল ভাগ (এডিটরের অংশ %, শুরুতে ৫০), মাঝের দাগ টেনে বদলানো,
 * মনে থাকে ~/.rozcode-split-এ */
#define SPLIT_CONF roz_home(".rozcode-split")
#define SPLIT_W 6
static int cref_split = 50, split_drag, cref_ready;
static char status_msg[160];
static char last_find[128], last_repl[128];
static int hl_dirty = 1;
static int follow_cursor;             /* পরের ফ্রেমে কার্সর দেখা যায় এমন স্ক্রল */
static int dragging;
static ui_ctx U;

static void bp_shift(int at, int delta);         /* ধাপ ৩৮দ: breakpoint লাইনের সাথে সরে */
static int bp_track = 1;                         /* set_text (undo, খোলা) চলার সময় সরানো নয় */
static void bp_new_file(void);                   /* অন্য ফাইল খোলা: debugging থামানো, breakpoint মোছা */
static void peek_close(void);                    /* ধাপ ৩৮প: লাইব্রেরির ফাইল দেখা বন্ধ — নিজের ফাইলে ফেরা */

/* Output প্যানেল */
static char *outl[400];
static int nout, out_sel = -1, out_top;

/* ---------- লাইন ---------- */
static void line_reserve(struct line *l, int need)
{
    if (need + 1 > l->cap) {
        int c = l->cap ? l->cap : 16;
        while (c < need + 1) c *= 2;
        l->s = (char *)realloc(l->s, (size_t)c);
        if (!l->s) { perror("code"); exit(1); }
        l->cap = c;
    }
}

static void insert_line(int at, const char *s, int len)
{
    if (nl + 1 > capl) {
        capl = capl ? capl * 2 : 256;
        L = (struct line *)realloc(L, sizeof(*L) * (size_t)capl);
        if (!L) { perror("code"); exit(1); }
    }
    memmove(&L[at + 1], &L[at], sizeof(*L) * (size_t)(nl - at));
    memset(&L[at], 0, sizeof(*L));
    bp_shift(at, 1);
    line_reserve(&L[at], len);
    if (len) memcpy(L[at].s, s, (size_t)len);
    L[at].len = len;
    L[at].s[len] = '\0';
    nl++;
}

static void delete_line(int at)
{
    bp_shift(at, -1);
    free(L[at].s);
    memmove(&L[at], &L[at + 1], sizeof(*L) * (size_t)(nl - at - 1));
    nl--;
}

static void clear_all(void)
{
    while (nl > 0) delete_line(nl - 1);
}

static char *join_text(size_t *len)
{
    size_t n = 0, o = 0;
    int i;
    char *t;
    for (i = 0; i < nl; i++) n += (size_t)L[i].len + 1;
    t = (char *)malloc(n + 1);
    if (!t) return NULL;
    for (i = 0; i < nl; i++) {
        memcpy(t + o, L[i].s, (size_t)L[i].len);
        o += (size_t)L[i].len;
        if (i + 1 < nl) t[o++] = '\n';
    }
    t[o] = '\0';
    *len = o;
    return t;
}

static void set_text(const char *t, size_t len)
{
    size_t i, st = 0;
    int keep = bp_track;
    bp_track = 0;                                /* ধাপ ৩৮দ: পুরো লেখা বদল — breakpoint যেমন আছে */
    clear_all();
    for (i = 0; i <= len; i++) {
        if (i == len || t[i] == '\n') {
            size_t e = i;
            if (e > st && t[e - 1] == '\r') e--;
            insert_line(nl, t + st, (int)(e - st));
            st = i + 1;
        }
    }
    if (nl == 0) insert_line(0, "", 0);
    bp_track = keep;
    hl_dirty = 1;
}

/* ---------- স্তম্ভ (ট্যাব বুঝে) ---------- */
/* ধাপ ২৩গ: বাংলা (ASCII-র বাইরের) অক্ষরের ঘর-সংখ্যা — পুরো অংশটা shaping-এ কত চওড়া হয়
 * (যুক্তাক্ষর সরু, রেফ/কার ০) সেই মাপে ভাগ করা; ফল cache-এ (অংশের লেখা + অবস্থান ধরে) */
static rozbn_comp bcomp;                         /* ধাপ ২৩গ: বাংলা টাইপের চলতি শব্দ */

static int bn_cells(const struct line *l, int i)
{
    static struct { unsigned key; short cells; short gen; } cache[1024];
    static int gen = 1, last_cw = -1;
    char tmp[600];
    int s = i, e = i, nx = i + 1, wa, wb;
    unsigned h = 2166136261u;
    if (!gfx_font_is_ttf(font)) return 1;
    if (cw != last_cw) { last_cw = cw; gen++; }                 /* ফন্ট বদলালে পুরোনো cache বাতিল */
    while (s > 0 && (unsigned char)l->s[s - 1] >= 0x80) s--;
    while (e < l->len && (unsigned char)l->s[e] >= 0x80) e++;
    while (nx < l->len && CONT(l->s[nx])) nx++;
    if (e - s >= (int)sizeof(tmp)) return 1;
    for (wa = s; wa < e; wa++) h = (h ^ (unsigned char)l->s[wa]) * 16777619u;
    h = (h ^ (unsigned)(i - s)) * 16777619u;
    {
        int slot = (int)(h % 1024);
        if (cache[slot].gen == gen && cache[slot].key == h) return cache[slot].cells;
        memcpy(tmp, l->s + s, (size_t)(i - s));
        tmp[i - s] = '\0';
        wa = i > s ? gfx_text_width(font, tmp) : 0;
        memcpy(tmp, l->s + s, (size_t)(nx - s));
        tmp[nx - s] = '\0';
        wb = gfx_text_width(font, tmp);
        cache[slot].key = h;
        cache[slot].gen = (short)gen;
        cache[slot].cells = (short)((wb + cw / 2) / cw - (wa + cw / 2) / cw);
        if (cache[slot].cells < 0) cache[slot].cells = 0;
        return cache[slot].cells;
    }
}

/* i বাইটের অক্ষর কত ঘর নেয় (r = এ পর্যন্ত ঘর, ট্যাবের জন্য) */
static int cell_w(const struct line *l, int i, int r)
{
    unsigned char c = (unsigned char)l->s[i];
    if (c == '\t') return TABW - r % TABW;
    if (CONT(c)) return 0;
    if (c >= 0x80) return bn_cells(l, i);
    return 1;
}

static int render_x(const struct line *l, int x)
{
    int i, r = 0;
    for (i = 0; i < x && i < l->len; i++) r += cell_w(l, i, r);
    return r;
}

static int byte_at_render(const struct line *l, int want)
{
    int i, r = 0;
    for (i = 0; i < l->len; i++) {
        int nr = r + cell_w(l, i, r);                          /* ধাপ ২৩গ */
        if (nr > want) {
            int k = (want - r) * 2 >= nr - r ? i + 1 : i;
            while (k < l->len && CONT(l->s[k])) k++;          /* অক্ষরের মাঝখানে নয় */
            return k;
        }
        r = nr;
    }
    return l->len;
}

static void clamp_cursor(void)
{
    if (cy >= nl) cy = nl - 1;
    if (cy < 0) cy = 0;
    if (cx > L[cy].len) cx = L[cy].len;
    if (cx < 0) cx = 0;
}

/* ---------- বাছাই ---------- */
static int sel_range(int *y1, int *x1, int *y2, int *x2)
{
    if (!sel_on || (sx == cx && sy == cy)) return 0;
    if (sy < cy || (sy == cy && sx < cx)) { *y1 = sy; *x1 = sx; *y2 = cy; *x2 = cx; }
    else { *y1 = cy; *x1 = cx; *y2 = sy; *x2 = sx; }
    if (*y1 >= nl) *y1 = nl - 1;
    if (*y2 >= nl) *y2 = nl - 1;
    if (*x1 > L[*y1].len) *x1 = L[*y1].len;
    if (*x2 > L[*y2].len) *x2 = L[*y2].len;
    return 1;
}

static char *get_text(int y1, int x1, int y2, int x2, int *len)
{
    int y, n = 0, o = 0;
    char *t;
    for (y = y1; y <= y2; y++) n += L[y].len + 1;
    t = (char *)malloc((size_t)n + 1);
    if (!t) return NULL;
    for (y = y1; y <= y2; y++) {
        int a = y == y1 ? x1 : 0, b = y == y2 ? x2 : L[y].len;
        memcpy(t + o, L[y].s + a, (size_t)(b - a));
        o += b - a;
        if (y < y2) t[o++] = '\n';
    }
    t[o] = '\0';
    *len = o;
    return t;
}

static void delete_range(int y1, int x1, int y2, int x2)
{
    struct line *a = &L[y1];
    int tail = L[y2].len - x2;
    line_reserve(a, x1 + tail);
    memmove(a->s + x1, L[y2].s + x2, (size_t)tail);
    a->len = x1 + tail;
    a->s[a->len] = '\0';
    while (y2 > y1) delete_line(y2--);
    cy = y1;
    cx = x1;
    modified = 1;
    hl_dirty = 1;
}

static int delete_selection(void)
{
    int y1, x1, y2, x2;
    if (!sel_range(&y1, &x1, &y2, &x2)) { sel_on = 0; return 0; }
    delete_range(y1, x1, y2, x2);
    sel_on = 0;
    return 1;
}

static void insert_text(const char *t, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        struct line *l = &L[cy];
        if (t[i] == '\r') continue;
        if (t[i] == '\n') {
            insert_line(cy + 1, l->s + cx, l->len - cx);
            l = &L[cy];
            l->len = cx;
            l->s[cx] = '\0';
            cy++;
            cx = 0;
        } else {
            line_reserve(l, l->len + 1);
            memmove(l->s + cx + 1, l->s + cx, (size_t)(l->len - cx + 1));
            l->s[cx++] = t[i];
            l->len++;
        }
    }
    modified = 1;
    hl_dirty = 1;
}

/* ---------- undo (পুরো লেখার ছবি — ছোট ফাইলের জন্য সহজ আর নির্ভরযোগ্য) ---------- */
struct snap { char *t; size_t len; int cx, cy; };
static struct snap undo_st[UNDO_MAX], redo_st[UNDO_MAX];
static int n_undo, n_redo, typing_run;

static void snap_take(struct snap *s)
{
    s->t = join_text(&s->len);
    s->cx = cx;
    s->cy = cy;
}

static void push_snap(struct snap *st, int *n)
{
    if (*n == UNDO_MAX) {
        free(st[0].t);
        memmove(&st[0], &st[1], sizeof(st[0]) * (UNDO_MAX - 1));
        (*n)--;
    }
    snap_take(&st[*n]);
    if (st[*n].t) (*n)++;
}

static void undo_point(int typing)
{
    if (typing && typing_run) return;
    typing_run = typing;
    while (n_redo > 0) free(redo_st[--n_redo].t);
    push_snap(undo_st, &n_undo);
}

static void do_undo(int redo)
{
    struct snap *from = redo ? redo_st : undo_st, *to = redo ? undo_st : redo_st;
    int *nf = redo ? &n_redo : &n_undo, *nt = redo ? &n_undo : &n_redo;
    if (*nf == 0) { snprintf(status_msg, sizeof(status_msg), "Nothing to %s", redo ? "redo" : "undo"); return; }
    push_snap(to, nt);
    (*nf)--;
    set_text(from[*nf].t, from[*nf].len);
    cx = from[*nf].cx;
    cy = from[*nf].cy;
    free(from[*nf].t);
    clamp_cursor();
    sel_on = 0;
    modified = 1;
    typing_run = 0;
    follow_cursor = 1;
}

static void clear_undo(void)
{
    while (n_undo > 0) free(undo_st[--n_undo].t);
    while (n_redo > 0) free(redo_st[--n_redo].t);
    typing_run = 0;
}

/* ---------- ফাইল ---------- */
static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

static void update_title(void)
{
    char t[96];
    snprintf(t, sizeof(t), "%s%s - Code", modified ? "*" : "", base_name(path));   /* ধাপ ১৭গ: untitled.c বা untitled.cpp */
    gfx_set_title(t);
}

static void set_path(const char *p)
{
    char cwd[256];
    if (p[0] == '/' || !getcwd(cwd, sizeof(cwd))) snprintf(path, sizeof(path), "%s", p);
    else snprintf(path, sizeof(path), "%s/%s", strcmp(cwd, "/") ? cwd : "", p);
    {
        const char *b = base_name(path);
        size_t n = strlen(b);
        makefile_mode = !strcmp(b, "Makefile") || !strcmp(b, "makefile") || (n > 3 && !strcmp(b + n - 3, ".mk"));
    }
}

static int load_file(const char *p)
{
    FILE *f = fopen(p, "rb");
    char *buf;
    long n;
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = (char *)malloc((size_t)(n > 0 ? n : 0) + 1);
    if (!buf) { fclose(f); return -1; }
    n = (long)fread(buf, 1, (size_t)(n > 0 ? n : 0), f);
    fclose(f);
    peek_close();                                /* ধাপ ৩৮প */
    bp_new_file();                               /* ধাপ ৩৮দ */
    set_text(buf, (size_t)n);
    free(buf);
    set_path(p);
    untitled = 0;
    modified = 0;
    cx = cy = top = left = 0;
    sel_on = 0;
    clear_undo();
    snprintf(status_msg, sizeof(status_msg), "Opened %s (%d lines)", base_name(path), nl);
    return 0;
}

static int save_as(void);

static int save_file(void)
{
    size_t len;
    char *t;
    FILE *f;
    if (untitled) return save_as();
    t = join_text(&len);
    if (!t) return -1;
    f = fopen(path, "wb");
    if (!f) {
        char m[600];
        snprintf(m, sizeof(m), "Cannot save %s:\n%s", path, strerror(errno));
        ui_msgbox("Save", m, UI_MB_OK | UI_MB_ERROR);
        free(t);
        return -1;
    }
    fwrite(t, 1, len, f);
    if (len == 0 || t[len - 1] != '\n') fputc('\n', f);
    fclose(f);
    free(t);
    modified = 0;
    snprintf(status_msg, sizeof(status_msg), "Saved %s", path);
    return 0;
}

static int save_as(void)
{
    char p[512];
    snprintf(p, sizeof(p), "%s", path);
    if (!ui_filedlg("Save as", p, sizeof(p), 1)) return -1;
    set_path(p);
    untitled = 0;
    return save_file();
}

/* বদল থাকলে জিজ্ঞেস: 1 = এগোও, 0 = থামো */
static int confirm_discard(void)
{
    char m[300];
    int a;
    peek_close();                                /* ধাপ ৩৮প: নিজের ফাইলের বদলই জিজ্ঞেস করা */
    if (!modified) return 1;
    snprintf(m, sizeof(m), "Save changes to %s?", base_name(path));
    a = ui_msgbox("Code", m, UI_MB_YESNOCANCEL | UI_MB_QUESTION);
    if (a == UI_YES) return save_file() == 0;
    return a == UI_NO;
}

static void new_file(void)
{
    char cwd[256];
    if (!confirm_discard()) return;
    clear_all();
    insert_line(0, "", 0);
    if (!getcwd(cwd, sizeof(cwd))) snprintf(cwd, sizeof(cwd), "%s", roz_home(""));
    snprintf(path, sizeof(path), "%s/untitled.c", strcmp(cwd, "/") ? cwd : "");
    untitled = 1;
    modified = 0;
    makefile_mode = 0;
    cx = cy = top = left = 0;
    sel_on = 0;
    clear_undo();
    hl_dirty = 1;
    snprintf(status_msg, sizeof(status_msg), "New file - Ctrl+S asks for a name");
}

/* ধাপ ১৮খ: File > New game — /usr/share/templates/game.c দিয়ে শুরু (নামহীন)
 * ধাপ ৩০খ: smp = 1 হলে game-smp.c (File > New multi-core game)
 * ধাপ ৩৬জ: smp = 2 হলে fighter.c (File > New fighter game — rozsprite-এর .sprite চরিত্র) */
static void new_game_file_t(int smp)
{
    char cwd[256];
    const char *tmpl = smp == 2 ? "/usr/share/templates/fighter.c"
                     : smp ? "/usr/share/templates/game-smp.c" : "/usr/share/templates/game.c";
    if (!confirm_discard()) return;
    if (load_file(tmpl) < 0) {
        char msg[96];
        snprintf(msg, sizeof(msg), "%s is missing", tmpl);
        ui_msgbox("Code", msg, UI_MB_OK | UI_MB_ERROR);
        return;
    }
    if (!getcwd(cwd, sizeof(cwd))) snprintf(cwd, sizeof(cwd), "%s", roz_home(""));
    if (!strcmp(cwd, "/usr/share/templates") || !strcmp(cwd, "/")) snprintf(cwd, sizeof(cwd), "%s", roz_home(""));
    snprintf(path, sizeof(path), "%s/untitled.c", cwd);
    untitled = 1;
    modified = 1;
    snprintf(status_msg, sizeof(status_msg), "New game - F5 compiles and runs, Ctrl+S asks for a name");
}

static void new_game_file(void) { new_game_file_t(0); }

/* ধাপ ১৭গ: File > New C++ file — /usr/share/templates/hello.cpp দিয়ে শুরু (নামহীন .cpp) */
static void new_cpp_file(void)
{
    char cwd[256];
    if (!confirm_discard()) return;
    if (load_file("/usr/share/templates/hello.cpp") < 0) {
        clear_all();
        insert_line(0, "", 0);
    }
    if (!getcwd(cwd, sizeof(cwd))) snprintf(cwd, sizeof(cwd), "%s", roz_home(""));
    if (!strcmp(cwd, "/usr/share/templates") || !strcmp(cwd, "/")) snprintf(cwd, sizeof(cwd), "%s", roz_home(""));
    snprintf(path, sizeof(path), "%s/untitled.cpp", cwd);
    untitled = 1;
    modified = 1;
    hl_dirty = 1;
    snprintf(status_msg, sizeof(status_msg), "New C++ file - F5 compiles with g++ and runs, Ctrl+S asks for a name");
}

static void open_file(void)
{
    char p[512];
    if (!confirm_discard()) return;
    snprintf(p, sizeof(p), "%s", path);
    if (!ui_filedlg("Open", p, sizeof(p), 0)) return;
    if (load_file(p) < 0) {
        char m[600];
        snprintf(m, sizeof(m), "Cannot open %s:\n%s", p, strerror(errno));
        ui_msgbox("Open", m, UI_MB_OK | UI_MB_ERROR);
    }
}

/* ---------- ক্লিপবোর্ড ---------- */
static void copy_sel(int cut)
{
    int y1, x1, y2, x2, n = 0;
    char *t;
    if (!sel_range(&y1, &x1, &y2, &x2)) { snprintf(status_msg, sizeof(status_msg), "Nothing selected"); return; }
    t = get_text(y1, x1, y2, x2, &n);
    if (t) { ui_clip_set(t, n); free(t); }
    if (cut) { undo_point(0); delete_selection(); }
    snprintf(status_msg, sizeof(status_msg), "%d characters %s", n, cut ? "cut" : "copied");
}

static void paste(void)
{
    int n;
    char *t = ui_clip_get(&n);
    if (!t) { snprintf(status_msg, sizeof(status_msg), "Clipboard is empty"); return; }
    undo_point(0);
    delete_selection();
    insert_text(t, n);
    free(t);
    follow_cursor = 1;
}

/* ---------- খোঁজা ---------- */
static int find_next(const char *what, int from_y, int from_x)
{
    int y, pass;
    size_t wl = strlen(what);
    if (!wl) return 0;
    for (pass = 0; pass < 2; pass++) {
        for (y = pass ? 0 : from_y; y < nl && (!pass || y <= from_y); y++) {
            char *p = (y == from_y && !pass) ? L[y].s + from_x : L[y].s;
            char *hit = strstr(p, what);
            if (hit) {
                sy = y;
                sx = (int)(hit - L[y].s);
                cy = y;
                cx = sx + (int)wl;
                sel_on = 1;
                follow_cursor = 1;
                if (pass) snprintf(status_msg, sizeof(status_msg), "Search wrapped to the top");
                return 1;
            }
        }
    }
    snprintf(status_msg, sizeof(status_msg), "Not found: %s", what);
    return 0;
}

static void do_find(void)
{
    if (!ui_inputbox("Find", "Find what:", last_find, sizeof(last_find))) return;
    find_next(last_find, cy, cx);
}

static void do_replace(void)
{
    int y, count = 0;
    size_t fl, rl;
    if (!ui_inputbox("Replace", "Find what:", last_find, sizeof(last_find)) || !last_find[0]) return;
    if (!ui_inputbox("Replace", "Replace with:", last_repl, sizeof(last_repl))) return;
    fl = strlen(last_find);
    rl = strlen(last_repl);
    undo_point(0);
    for (y = 0; y < nl; y++) {
        int x = 0;
        char *hit;
        while ((hit = strstr(L[y].s + x, last_find))) {
            int at = (int)(hit - L[y].s), tail = L[y].len - at - (int)fl;
            line_reserve(&L[y], L[y].len - (int)fl + (int)rl);
            memmove(L[y].s + at + rl, L[y].s + at + fl, (size_t)tail + 1);
            memcpy(L[y].s + at, last_repl, rl);
            L[y].len += (int)rl - (int)fl;
            x = at + (int)rl;
            count++;
        }
    }
    if (count) { modified = 1; hl_dirty = 1; }
    clamp_cursor();
    sel_on = 0;
    snprintf(status_msg, sizeof(status_msg), "%d replaced", count);
}

static void do_goto(void)
{
    char b[16] = "";
    int n;
    if (!ui_inputbox("Go to line", "Line number:", b, sizeof(b))) return;
    n = atoi(b);
    if (n < 1) return;
    cy = n - 1;
    cx = 0;
    clamp_cursor();
    sel_on = 0;
    follow_cursor = 1;
}

/* ---------- কম্পাইল / চালানো ---------- */
static void out_clear(void)
{
    while (nout > 0) free(outl[--nout]);
    out_sel = -1;
    out_top = 0;
}

static void out_add(const char *s)
{
    if (nout < 400) outl[nout++] = strdup(s);
}

/* ---------- ধাপ ১৭গ: C++ (g++) আর C-র কম্পাইলার বাছাই ---------- */
static int c_use_gcc;                    /* 1 = .c ফাইল GCC দিয়ে (~/.rozcc-তে "gcc") */
#define CC_CONF roz_home(".rozcc")

static void cc_load(void)
{
    char b[16] = "";
    FILE *f = fopen(CC_CONF, "r");
    if (f) {
        if (!fgets(b, sizeof(b), f)) b[0] = '\0';
        fclose(f);
    }
    c_use_gcc = !strncmp(b, "gcc", 3);
}

static void cc_save(void)
{
    FILE *f = fopen(CC_CONF, "w");
    if (f) {
        fputs(c_use_gcc ? "gcc\n" : "tcc\n", f);
        fclose(f);
    }
}

/* PATH-এর ফোল্ডারে প্রোগ্রাম আছে কি (gcc/g++ প্যাকেজ /usr/bin-এ) */
static int have_prog(const char *name)
{
    static const char *const dirs[] = { "/bin/", "/usr/bin/", "/usr/local/bin/" };
    char p[128];
    int i;
    for (i = 0; i < 3; i++) {
        snprintf(p, sizeof(p), "%s%s", dirs[i], name);
        if (access(p, X_OK) == 0) return 1;
    }
    return 0;
}

static int ends_with(const char *s, const char *e)
{
    size_t a = strlen(s), b = strlen(e);
    return a > b && !strcmp(s + a - b, e);
}

/* C++ সোর্স: .cpp .cc .cxx .c++ .hpp */
static int is_cpp_path(const char *p)
{
    return ends_with(p, ".cpp") || ends_with(p, ".cc") || ends_with(p, ".cxx") || ends_with(p, ".c++") ||
           ends_with(p, ".hpp") || ends_with(p, ".hh");
}

static void exe_name(char *out, size_t size)
{
    size_t n;
    static const char *const ext[] = { ".cpp", ".cxx", ".c++", ".cc", ".c" };   /* ধাপ ১৭গ: C++-ও */
    int i;
    snprintf(out, size, "%s", path);
    n = strlen(out);
    for (i = 0; i < 5; i++) {
        if (ends_with(out, ext[i])) {
            out[n - strlen(ext[i])] = '\0';
            return;
        }
    }
    snprintf(out + n, size - n, ".out");
}

/* thread ব্যবহার করলে g++/gcc-এ -pthread */
static int uses_threads(const char *file)
{
    char line[512];
    int yes = 0;
    FILE *f = fopen(file, "r");
    if (!f) return 0;
    while (!yes && fgets(line, sizeof(line), f))
        if (strstr(line, "include") && (strstr(line, "<thread>") || strstr(line, "<mutex>") ||
            strstr(line, "<future>") || strstr(line, "<condition_variable>") || strstr(line, "<pthread.h>"))) yes = 1;
    fclose(f);
    return yes;
}

/* 0 = ঠিক আছে */
/* ধাপ ১৯গ: প্রোগ্রাম কোন হেডার #include করেছে দেখে বাড়তি লাইব্রেরি (C সহায়িকার উদাহরণ
 * সরাসরি চলে): rozhttp → -lrozhttp -lbearssl, lua/lauxlib → -llua, zlib → -lz, rozcref → -lrozcref */
static int extra_libs(const char *file, const char **libs, int max)
{
    static const struct { const char *inc, *lib1, *lib2; } t[] = {
        { "<rozhttp.h>", "-lrozhttp", "-lbearssl" }, { "<lua.h>", "-llua", NULL },
        { "<lauxlib.h>", "-llua", NULL }, { "<zlib.h>", "-lz", NULL }, { "<rozcref.h>", "-lrozcref", NULL },
        { "<rozlock.h>", "-lrozlock", "-lbearssl" }, { "<sqlite3.h>", "-lsqlite3", NULL },   /* ধাপ ১৯ছ */
    };
    char line[512];
    int n = 0, i, j, k;
    FILE *f = fopen(file, "r");
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        if (!strstr(line, "include")) continue;
        for (i = 0; i < (int)(sizeof(t) / sizeof(t[0])); i++) {
            const char *l[2];
            if (!strstr(line, t[i].inc)) continue;
            l[0] = t[i].lib1;
            l[1] = t[i].lib2;
            for (j = 0; j < 2 && l[j]; j++) {
                for (k = 0; k < n; k++) if (!strcmp(libs[k], l[j])) break;
                if (k == n && n < max) libs[n++] = l[j];
            }
        }
    }
    fclose(f);
    return n;
}

/* ধাপ ৩৮প: ফাইলে "// link: -dynamic -L. -lsq" লাইন — বাড়তি লিংক-ফ্ল্যাগ (নিজের .so ব্যবহার আর debug করা);
 * -dynamic থাকলে -Wl,-rpath=$ORIGIN-ও (প্রোগ্রামের পাশের .so খুঁজে পায়, LD_LIBRARY_PATH ছাড়াই) */
#define LINK_MAX 12
static int link_flags(const char *file, char store[][96], const char **flags, int max)
{
    char line[512];
    int n = 0, dyn = 0;
    FILE *f = fopen(file, "r");
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        char *p = line, *tok;
        while (*p == ' ' || *p == '\t') p++;
        if (strncmp(p, "// link:", 8)) continue;
        for (tok = strtok(p + 8, " \t\r\n"); tok && n < max - 1; tok = strtok(NULL, " \t\r\n")) {
            snprintf(store[n], 96, "%s", tok);
            flags[n] = store[n];
            if (!strcmp(tok, "-dynamic")) dyn = 1;
            n++;
        }
    }
    fclose(f);
    if (dyn && n < max) { snprintf(store[n], 96, "-Wl,-rpath=$ORIGIN"); flags[n] = store[n]; n++; }
    return n;
}

/* dbg = 1 (ধাপ ৩৮দ): debugger-এর জন্য -g (gcc/g++-এ -O0-ও) */
static int compile_ex(int dbg)
{
    char exe[512], dir[512], buf[512];
    const char *extra[8], *cc, *lflags[LINK_MAX];
    static char lstore[LINK_MAX][96];
    int pfd[2], st = 0, errors = 0, warnings = 0, nextra, i, cpp, threads, nlink;
    pid_t pid;
    FILE *f;
    if (modified || untitled) {
        if (save_file() < 0) return -1;
    }
    exe_name(exe, sizeof(exe));
    snprintf(dir, sizeof(dir), "%s", path);
    if (strrchr(dir, '/')) *strrchr(dir, '/') = '\0';
    if (!dir[0]) strcpy(dir, "/");
    out_clear();
    show_output = 1;
    /* ধাপ ১৭গ: কোন কম্পাইলার — C++ = g++ (না থাকলে বলে দেওয়া), C = TCC বা (বাছাই করলে) GCC */
    cpp = is_cpp_path(path);
    if (cpp) {
        cc = "g++";
        if (!have_prog("g++")) {
            out_add("C++ needs GCC, which is not installed yet. In a terminal:");
            out_add("    rozpkg update && rozpkg install binutils gcc");
            out_add("(help gcc) - then press F5 again.");
            snprintf(status_msg, sizeof(status_msg), "C++ needs: rozpkg install binutils gcc");
            return -1;
        }
    } else if (c_use_gcc && have_prog("gcc")) {
        cc = "gcc";
    } else {
        if (c_use_gcc) out_add("(GCC is not installed - using TCC; rozpkg install binutils gcc)");
        cc = "tcc";
    }
    threads = strcmp(cc, "tcc") && uses_threads(path);
    /* ধাপ ১৮ক: -lrozgame -lm — গেমও Build হয় (না লাগলে কিছু যোগ হয় না) */
    nextra = extra_libs(path, extra, 8);
    nlink = link_flags(path, lstore, lflags, LINK_MAX);   /* ধাপ ৩৮প */
    snprintf(buf, sizeof(buf), "%s%s -o %s %s", cc, dbg ? (strcmp(cc, "tcc") ? " -g -O0" : " -g") : "", base_name(exe), base_name(path));
    for (i = 0; i < nextra; i++) {
        strncat(buf, " ", sizeof(buf) - strlen(buf) - 1);
        strncat(buf, extra[i], sizeof(buf) - strlen(buf) - 1);
    }
    for (i = 0; i < nlink; i++) {
        strncat(buf, " ", sizeof(buf) - strlen(buf) - 1);
        strncat(buf, lflags[i], sizeof(buf) - strlen(buf) - 1);
    }
    strncat(buf, " -lrozui -lrozgame -lrozgfx -lm", sizeof(buf) - strlen(buf) - 1);
    if (threads) strncat(buf, " -pthread", sizeof(buf) - strlen(buf) - 1);
    out_add(buf);
    if (strcmp(cc, "tcc")) out_add("(GCC is thorough but slower than TCC - a few seconds is normal)");
    if (pipe(pfd) < 0) { out_add("cannot start the compiler (pipe)"); return -1; }
    pid = fork();
    if (pid == 0) {
        dup2(pfd[1], 1);
        dup2(pfd[1], 2);
        close(pfd[0]);
        close(pfd[1]);
        chdir(dir);
        {
            const char *av[20 + LINK_MAX];
            int n = 0;
            av[n++] = cc;
            if (dbg) { av[n++] = "-g"; if (strcmp(cc, "tcc")) av[n++] = "-O0"; }   /* ধাপ ৩৮দ */
            av[n++] = "-o"; av[n++] = base_name(exe); av[n++] = base_name(path);
            for (i = 0; i < nextra; i++) av[n++] = extra[i];
            for (i = 0; i < nlink; i++) av[n++] = lflags[i];   /* ধাপ ৩৮প: "// link:" */
            av[n++] = "-lrozui"; av[n++] = "-lrozgame"; av[n++] = "-lrozgfx"; av[n++] = "-lm";
            if (threads) av[n++] = "-pthread";
            av[n] = NULL;
            execvp(cc, (char *const *)av);
        }
        printf("cannot run %s: %s\n", cc, strerror(errno));
        _exit(127);
    }
    close(pfd[1]);
    f = fdopen(pfd[0], "r");
    while (f && fgets(buf, sizeof(buf), f)) {
        buf[strcspn(buf, "\r\n")] = '\0';
        if (strstr(buf, "error")) errors++;
        else if (strstr(buf, "warning")) warnings++;
        out_add(buf);
    }
    if (f) fclose(f); else close(pfd[0]);
    waitpid(pid, &st, 0);
    if (WIFEXITED(st) && WEXITSTATUS(st) == 0) {
        snprintf(buf, sizeof(buf), "OK - %s built%s", base_name(exe), warnings ? " (with warnings)" : "");
        out_add(buf);
        snprintf(status_msg, sizeof(status_msg), "Compiled: %s", base_name(exe));
        return 0;
    }
    snprintf(buf, sizeof(buf), "FAILED - %d error(s). Click an error line to jump to it.", errors ? errors : 1);
    out_add(buf);
    snprintf(status_msg, sizeof(status_msg), "Compile failed");
    return -1;
}

static int compile(void) { return compile_ex(0); }

static void run_program(void)
{
    char exe[512], dir[512], cmd[600];
    const char *argv[6];
    if (compile() != 0) return;
    exe_name(exe, sizeof(exe));
    snprintf(dir, sizeof(dir), "%s", path);
    if (strrchr(dir, '/')) *strrchr(dir, '/') = '\0';
    if (!dir[0]) strcpy(dir, "/");
    snprintf(cmd, sizeof(cmd), "./%s", base_name(exe));
    if (!gfx_windowed()) {
        ui_msgbox("Run", "Running needs the desktop.\nStart it with 'desktop'.", UI_MB_OK | UI_MB_INFO);
        return;
    }
    argv[0] = "rozterm"; argv[1] = "-w"; argv[2] = "-e"; argv[3] = cmd; argv[4] = NULL;
    ui_launch(argv, dir);
    snprintf(status_msg, sizeof(status_msg), "Running %s in a terminal window", base_name(exe));
}

/* "file.c:12: error: ..." → 12 */
static void jump_to_error(const char *s)
{
    const char *c = strchr(s, ':');
    if (!c || !isdigit((unsigned char)c[1])) return;
    cy = atoi(c + 1) - 1;
    cx = 0;
    clamp_cursor();
    sel_on = 0;
    follow_cursor = 1;
}

/* ---------- ধাপ ৩৮দ: Debugger (rozdbg --mi দিয়ে) ----------
 * F9 = এই লাইনে breakpoint (লাল বিন্দু), F5 = debug শুরু / চালিয়ে যাও (breakpoint না থাকলে আগের মতো Run),
 * F10 = পরের লাইন (debug চলার সময়; নইলে মেনু), F11 = ভেতরে ঢোকা (debug না চললে main-এ থেমে শুরু),
 * Shift+F11 = ফাংশন থেকে বেরোনো, Shift+F5 = থামানো, Ctrl+F5 = debug ছাড়া চালানো।
 * Code → rozdbg-এর stdin-এ কমান্ড; rozdbg-এর stdout "@ঘটনা\tkey=value…" লাইন। প্রোগ্রামের stdin/stdout
 * আলাদা পাইপে (rozdbg --io 3,4): আউটপুট Output ট্যাবে, ইনপুট নিচের ঘর থেকে। সব পাইপ non-blocking —
 * প্রতি ফ্রেমে (৫০ ms) পড়া, তাই প্রোগ্রাম চলার সময়ও Code চলে। */
#define DBG_MAXBP 256
static int bp_line[DBG_MAXBP], bp_id[DBG_MAXBP], nbp;   /* লাইন (০ থেকে), rozdbg-এর নম্বর (০ = এখনো নয়) */
static pid_t dbg_pid;
static int dbg_to = -1, dbg_from = -1, prog_to = -1, prog_from = -1;
static int dbg_state;                    /* 0 নেই, 1 চলছে, 2 থেমে আছে */
static int dbg_line = -1, dbg_crash;     /* থামার লাইন (এই ফাইলে, ০ থেকে); crash-এ থেমেছে */
static int prog_pty;                     /* প্রোগ্রামের stdin/stdout একটা pty — printf লাইনে লাইনে আসে, crash-এও হারায় না */
static char dbg_rb[8192], prog_rb[2048];
static int dbg_rn, prog_rn;
static int bottom_tab;                   /* 0 Output, 1 Locals, 2 Call stack, 3 Watch */
#define DBG_MAXL 300
static char *loc_items[DBG_MAXL], *stk_items[64], *wat_items[32];
static int nloc, nstk, stk_line[64], loc_sel = -1, loc_top, stk_sel = -1, stk_top, wat_sel = -1, wat_top;
static char stk_file[64][256];
static char watch_expr[16][96], watch_val[16][400];
static int nwatch;
static char prog_input[256], watch_new[96];
static int input_tb_id, watch_tb_id;     /* ui_do_textbox-এর id (আগের ফ্রেমের) — ফোকাস থাকলে লেখা এডিটরে যায় না */
/* উত্তরের ক্রম: rozdbg কমান্ড একটার পর একটা করে, তাই প্রতিটা প্রশ্নের ধরন সারিতে */
#define EXQ 128
static int exq_kind[EXQ], exq_arg[EXQ], exq_h, exq_t;
enum { EX_BP = 1, EX_LOCALS, EX_STACK, EX_WATCH, EX_OK };

static int bp_find(int ln)
{
    int i;
    for (i = 0; i < nbp; i++) if (bp_line[i] == ln) return i;
    return -1;
}

/* লাইন যোগ/মোছায় breakpoint সাথে সরে (insert_line / delete_line থেকে) */
static void bp_shift(int at, int delta)
{
    int i, j = 0;
    if (!bp_track) return;
    for (i = 0; i < nbp; i++) {
        if (delta < 0 && bp_line[i] == at) continue;          /* মোছা লাইনের breakpoint যায় */
        if (bp_line[i] >= at + (delta < 0)) bp_line[i] += delta;
        bp_line[j] = bp_line[i];
        bp_id[j] = bp_id[i];
        j++;
    }
    nbp = j;
}

static void exq_push(int kind, int arg)
{
    if ((exq_t + 1) % EXQ == exq_h) return;
    exq_kind[exq_t] = kind;
    exq_arg[exq_t] = arg;
    exq_t = (exq_t + 1) % EXQ;
}
static int exq_head(int *arg)
{
    if (exq_h == exq_t) return 0;
    if (arg) *arg = exq_arg[exq_h];
    return exq_kind[exq_h];
}
static void exq_pop(void) { if (exq_h != exq_t) exq_h = (exq_h + 1) % EXQ; }

static void dbg_send(const char *fmt, ...)
{
    char b[700];
    va_list ap;
    int n;
    if (dbg_to < 0) return;
    va_start(ap, fmt);
    n = vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (n > 0) write(dbg_to, b, (size_t)(n < (int)sizeof(b) ? n : (int)sizeof(b) - 1));
}

static void free_items(char **it, int *n)
{
    while (*n > 0) free(it[--(*n)]);
}

/* "@stopped\treason=x\tfile=..." থেকে key-র মান (না থাকলে "") */
static const char *field(const char *l, const char *key, char *out, size_t n)
{
    size_t k = strlen(key);
    const char *p = l;
    out[0] = '\0';
    while ((p = strchr(p, '\t'))) {
        p++;
        if (!strncmp(p, key, k) && p[k] == '=') {
            size_t m = strcspn(p + k + 1, "\t");
            if (m >= n) m = n - 1;
            memcpy(out, p + k + 1, m);
            out[m] = '\0';
            return out;
        }
    }
    return out;
}

/* ---------- ধাপ ৩৮প: লাইব্রেরির (.so) উৎস-ফাইল দেখা (peek) ----------
 * debugger নিজের ফাইলের বাইরে (যেমন নিজের লাইব্রেরির sq.c-তে) থামলে সেই ফাইলটা শুধু-পড়ার জন্য দেখানো;
 * নিজের ফাইলের সব (লেখা, কার্সর, বদল, undo, breakpoint) সরিয়ে রাখা থাকে, Esc বা নিজের ফাইলে থামলে ফেরে */
static struct {
    int on, cx, cy, top, left, untitled, modified, makefile_mode, nl, capl, dbg_line;
    struct line *L;
    char path[512];
} pk;

static const char *main_path(void) { return pk.on ? pk.path : path; }

static int same_file(const char *f)
{
    const char *p = main_path();
    return f[0] && (!strcmp(f, p) || !strcmp(base_name(f), base_name(p)));
}

static void peek_close(void)
{
    int keep = bp_track;
    if (!pk.on) return;
    bp_track = 0;                                /* নিজের ফাইলের breakpoint লাইন যেমন আছে */
    clear_all();
    bp_track = keep;
    free(L);
    L = pk.L; nl = pk.nl; capl = pk.capl;
    cx = pk.cx; cy = pk.cy; top = pk.top; left = pk.left;
    untitled = pk.untitled; modified = pk.modified; makefile_mode = pk.makefile_mode;
    snprintf(path, sizeof(path), "%s", pk.path);
    dbg_line = pk.dbg_line;                      /* নিজের ফাইলের থামার তীর */
    pk.on = 0;
    sel_on = 0;
    hl_dirty = 1;
    follow_cursor = 1;
}

/* f ফাইলের ln লাইন (১ থেকে) দেখানো; 0 = খোলা গেল */
static int peek_open(const char *f, int ln)
{
    FILE *fp;
    char *buf;
    long n;
    int keep = bp_track;
    if (!pk.on || strcmp(path, f)) {
        if (!(fp = fopen(f, "rb"))) return -1;
        fseek(fp, 0, SEEK_END);
        n = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        buf = (char *)malloc((size_t)(n > 0 ? n : 0) + 1);
        if (!buf) { fclose(fp); return -1; }
        n = (long)fread(buf, 1, (size_t)(n > 0 ? n : 0), fp);
        fclose(fp);
        rozbn_reset(&bcomp);
        bp_track = 0;
        if (!pk.on) {                            /* নিজের ফাইল সরিয়ে রাখা */
            pk.L = L; pk.nl = nl; pk.capl = capl;
            pk.cx = cx; pk.cy = cy; pk.top = top; pk.left = left;
            pk.untitled = untitled; pk.modified = modified; pk.makefile_mode = makefile_mode;
            snprintf(pk.path, sizeof(pk.path), "%s", path);
            pk.dbg_line = dbg_line;
            L = NULL; nl = capl = 0;
            pk.on = 1;
        }
        set_text(buf, (size_t)n);
        bp_track = keep;
        free(buf);
        set_path(f);
        untitled = 0;
        modified = 0;
        top = left = 0;
    }
    cy = ln > 0 && ln <= nl ? ln - 1 : 0;
    cx = 0;
    sel_on = 0;
    follow_cursor = 1;
    return 0;
}

static void dbg_close_fds(void)
{
    if (dbg_to >= 0) close(dbg_to);
    if (dbg_from >= 0) close(dbg_from);
    if (prog_to >= 0) close(prog_to);
    if (prog_from >= 0) close(prog_from);
    dbg_to = dbg_from = prog_to = prog_from = -1;
}

static void dbg_end(void)
{
    int st, i;
    if (!dbg_pid) return;
    peek_close();                                /* ধাপ ৩৮প */
    dbg_send("kill\nquit\n");
    dbg_close_fds();
    for (i = 0; i < 50; i++) {                   /* ৫০০ ms পর্যন্ত নিজে বেরোক, নইলে জোর করে */
        if (waitpid(dbg_pid, &st, WNOHANG) == dbg_pid) break;
        usleep(10000);
    }
    if (i == 50) { kill(dbg_pid, SIGKILL); waitpid(dbg_pid, &st, 0); }
    dbg_pid = 0;
    dbg_state = 0;
    dbg_line = -1;
    exq_h = exq_t = 0;
    for (i = 0; i < nbp; i++) bp_id[i] = 0;
    free_items(loc_items, &nloc);
    free_items(stk_items, &nstk);
    if (bottom_tab == 1 || bottom_tab == 2) bottom_tab = 0;   /* শেষ: Output-এ ফল দেখা */
    U.tick_ms = 500;
}

static void prog_flush(int all)
{
    int i, s = 0, j = 0;
    for (i = 0; i < prog_rn; i++) if (prog_rb[i] != '\r') prog_rb[j++] = prog_rb[i];   /* pty-র \r\n */
    prog_rn = j;
    for (i = 0; i < prog_rn; i++) {
        if (prog_rb[i] == '\n') {
            prog_rb[i] = '\0';
            out_add(prog_rb + s);
            s = i + 1;
        }
    }
    if (all && s < prog_rn) {
        prog_rb[prog_rn] = '\0';
        out_add(prog_rb + s);
        s = prog_rn;
    }
    memmove(prog_rb, prog_rb + s, (size_t)(prog_rn - s));
    prog_rn -= s;
    if (prog_rn >= (int)sizeof(prog_rb) - 1) { prog_rb[prog_rn] = '\0'; out_add(prog_rb); prog_rn = 0; }
    out_top = nout > OUT_ROWS ? nout - OUT_ROWS : 0;
}

static void dbg_query(void)
{
    int i;
    free_items(loc_items, &nloc);
    free_items(stk_items, &nstk);
    dbg_send("locals\nbt\n");
    exq_push(EX_LOCALS, 0);
    exq_push(EX_STACK, 0);
    for (i = 0; i < nwatch; i++) {
        snprintf(watch_val[i], sizeof(watch_val[i]), "...");
        dbg_send("print %s\n", watch_expr[i]);
        exq_push(EX_WATCH, i);
    }
}

static void dbg_line_in(char *l)
{
    char a[512], b[512], c[256], d[128];
    int arg = 0, k = exq_head(&arg);
    if (!strncmp(l, "@stopped", 8)) {
        int ln = atoi(field(l, "line", a, sizeof(a)));
        prog_flush(1);
        dbg_state = 2;
        field(l, "file", b, sizeof(b));
        field(l, "func", d, sizeof(d));
        dbg_crash = !strcmp(field(l, "reason", c, sizeof(c)), "signal");
        if (same_file(b)) peek_close();          /* ধাপ ৩৮প: নিজের ফাইলে ফেরা */
        if (same_file(b) && ln > 0 && ln <= nl) {
            dbg_line = ln - 1;
            cy = dbg_line;
            cx = 0;
            sel_on = 0;
            follow_cursor = 1;
        } else if (!same_file(b) && ln > 0 && b[0] && (dbg_line = -1, peek_open(b, ln) == 0)) {
            dbg_line = cy;                       /* ধাপ ৩৮প: লাইব্রেরির ফাইলে — শুধু দেখা */
        } else {
            peek_close();
            dbg_line = -1;
        }
        if (dbg_crash) {
            int sig = atoi(field(l, "signal", c, sizeof(c)));
            snprintf(status_msg, sizeof(status_msg), "Program crashed: %s in %s at line %d - see Locals and Call stack",
                     sig == 11 ? "SIGSEGV (bad memory access)" : sig == 8 ? "SIGFPE (e.g. divide by zero)" :
                     sig == 6 ? "SIGABRT (abort)" : sig == 4 ? "SIGILL" : sig == 2 ? "Ctrl+C" : "a signal", d, ln);
            bottom_tab = 2;
        } else if (dbg_line >= 0 && pk.on)
            snprintf(status_msg, sizeof(status_msg), "Stopped in %s (%s:%d, read-only) - F10/F11 step, Shift+F11 back out, Esc shows your file",
                     d, base_name(b), ln);
        else if (dbg_line >= 0)
            snprintf(status_msg, sizeof(status_msg), "Stopped in %s, line %d - F5 continue, F10 next, F11 step into, Shift+F11 out", d, ln);
        else
            snprintf(status_msg, sizeof(status_msg), "Stopped in %s (%s:%d) - not this file; Shift+F11 goes back out", d, base_name(b), ln);
        dbg_query();
        return;
    }
    if (!strncmp(l, "@exited", 7)) {
        prog_flush(1);
        if (field(l, "signal", a, sizeof(a))[0]) snprintf(b, sizeof(b), "[Program ended by signal %s]", a);
        else snprintf(b, sizeof(b), "[Program exited with code %s]", field(l, "code", a, sizeof(a)));
        out_add(b);
        snprintf(status_msg, sizeof(status_msg), "Debugging ended: %s", b + 1);
        status_msg[strlen(status_msg) - 1] = '\0';
        dbg_end();
        return;
    }
    if (!strncmp(l, "@running", 8)) { dbg_state = 1; return; }
    if (!strncmp(l, "@breakpoint", 11)) {
        if (k == EX_BP) {
            int i = bp_find(arg);
            if (i >= 0) bp_id[i] = atoi(field(l, "id", a, sizeof(a)));
            exq_pop();
        }
        return;
    }
    if (!strncmp(l, "@var", 4) && k == EX_LOCALS && nloc < DBG_MAXL) {
        snprintf(b, sizeof(b), "%s = %s", field(l, "name", a, 128), field(l, "value", c, sizeof(c)));
        field(l, "type", a, sizeof(a));
        if (strlen(b) + strlen(a) + 8 < sizeof(b)) { strcat(b, "      ("); strcat(b, a); strcat(b, ")"); }
        loc_items[nloc++] = strdup(b);
        return;
    }
    if (!strncmp(l, "@frame", 6) && k == EX_STACK && nstk < 64) {
        field(l, "file", c, sizeof(c));
        snprintf(stk_file[nstk], sizeof(stk_file[nstk]), "%s", c);
        stk_line[nstk] = atoi(field(l, "line", a, sizeof(a)));
        snprintf(b, sizeof(b), "#%s  %s ()   %s:%d", field(l, "n", d, sizeof(d)), field(l, "func", a, sizeof(a)),
                 c[0] ? base_name(c) : "?", stk_line[nstk]);
        stk_items[nstk++] = strdup(b);
        return;
    }
    if (!strncmp(l, "@value", 6) && k == EX_WATCH) {
        if (arg < nwatch) snprintf(watch_val[arg], sizeof(watch_val[arg]), "%s", field(l, "value", b, sizeof(b)));
        exq_pop();
        return;
    }
    if (!strncmp(l, "@error", 6)) {
        field(l, "msg", b, sizeof(b));
        if (k == EX_WATCH) { if (arg < nwatch) snprintf(watch_val[arg], sizeof(watch_val[arg]), "<%s>", b); exq_pop(); }
        else if (k == EX_BP) { snprintf(status_msg, sizeof(status_msg), "Breakpoint on line %d: %s", arg + 1, b); exq_pop(); }
        else if (k == EX_LOCALS || k == EX_STACK || k == EX_OK) exq_pop();   /* "No debug information here" */
        else { snprintf(c, sizeof(c), "rozdbg: %s", b); out_add(c); }
        return;
    }
    if (!strncmp(l, "@ok", 3)) {
        if (k == EX_LOCALS || k == EX_STACK || k == EX_OK) exq_pop();
        return;
    }
    if (!strncmp(l, "@returned", 9)) {
        snprintf(status_msg, sizeof(status_msg), "%s returned %s", field(l, "func", a, sizeof(a)), field(l, "value", b, sizeof(b)));
        return;
    }
    if (l[0] && l[0] != '@') out_add(l);         /* rozdbg-এর নিজের অন্য লেখা (যেমন "cannot run") */
}

/* প্রতি ফ্রেমে: rozdbg আর প্রোগ্রামের পাইপ পড়া (কিছু না থাকলে সাথে সাথে ফেরে) */
static void dbg_poll(void)
{
    int got = 0;
    if (!dbg_pid) return;
    for (;;) {
        ssize_t n;
        if (prog_from >= 0 && prog_rn < (int)sizeof(prog_rb) - 1) {
            n = read(prog_from, prog_rb + prog_rn, sizeof(prog_rb) - 1 - (size_t)prog_rn);
            if (n > 0) { prog_rn += (int)n; prog_flush(0); got = 1; continue; }
        }
        n = dbg_from >= 0 ? read(dbg_from, dbg_rb + dbg_rn, sizeof(dbg_rb) - 1 - (size_t)dbg_rn) : -1;
        if (n == 0) {                            /* rozdbg শেষ */
            prog_flush(1);
            out_add("[rozdbg ended]");
            dbg_end();
            return;
        }
        if (n < 0) break;
        dbg_rn += (int)n;
        got = 1;
        for (;;) {
            char *e = memchr(dbg_rb, '\n', (size_t)dbg_rn);
            int len;
            if (!e) break;
            *e = '\0';
            len = (int)(e - dbg_rb) + 1;
            dbg_line_in(dbg_rb);
            if (!dbg_pid) return;
            memmove(dbg_rb, dbg_rb + len, (size_t)(dbg_rn - len));
            dbg_rn -= len;
        }
        if (dbg_rn >= (int)sizeof(dbg_rb) - 1) dbg_rn = 0;
    }
    if (got) ui_redraw(&U);
}

static void nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static int compile_ex(int dbg);

/* stop_main = 1: main-এর প্রথম লাইনে থামা (F11 দিয়ে শুরু) */
static void dbg_start(int stop_main)
{
    char exe[512], dir[512], run[600];
    int cmd[2], out[2], pin[2], pout[2], i, ptm = -1, pts = -1;
    if (dbg_pid) return;
    if (is_cpp_path(path) == 0 && makefile_mode) { snprintf(status_msg, sizeof(status_msg), "Debugging works on .c and .cpp files"); return; }
    if (!have_prog("rozdbg")) { ui_msgbox("Debug", "rozdbg is not installed.", UI_MB_OK | UI_MB_ERROR); return; }
    if (compile_ex(1) != 0) return;
    exe_name(exe, sizeof(exe));
    snprintf(dir, sizeof(dir), "%s", path);
    if (strrchr(dir, '/')) *strrchr(dir, '/') = '\0';
    if (!dir[0]) strcpy(dir, "/");
    snprintf(run, sizeof(run), "./%s", base_name(exe));
    if (pipe(cmd) < 0 || pipe(out) < 0) { out_add("cannot start the debugger (pipe)"); return; }
    /* প্রোগ্রামের জন্য terminal (pty): stdout তখন লাইনে লাইনে (পাইপে পুরো বাফার — crash-এ লেখা হারাত);
     * না পেলে পাইপ */
    prog_pty = openpty(&ptm, &pts, NULL, NULL, NULL) == 0;
    if (prog_pty) { pin[0] = pts; pin[1] = ptm; pout[0] = dup(ptm); pout[1] = dup(pts); }
    else if (pipe(pin) < 0 || pipe(pout) < 0) { out_add("cannot start the debugger (pipe)"); return; }
    dbg_pid = fork();
    if (dbg_pid == 0) {
        int keep[4];
        dup2(cmd[0], 0);
        dup2(out[1], 1);
        dup2(out[1], 2);
        keep[0] = dup(pin[0]);
        keep[1] = dup(pout[1]);
        dup2(keep[0], 3);
        dup2(keep[1], 4);
        for (i = 5; i < 256; i++) close(i);
        if (chdir(dir) < 0) _exit(127);
        execlp("rozdbg", "rozdbg", "--mi", "--io", "3,4", run, (char *)NULL);
        _exit(127);
    }
    close(cmd[0]);
    close(out[1]);
    close(pin[0]);
    close(pout[1]);
    if (dbg_pid < 0) {
        dbg_pid = 0;
        close(cmd[1]); close(out[0]); close(pin[1]); close(pout[0]);
        out_add("cannot start the debugger (fork)");
        return;
    }
    dbg_to = cmd[1];
    dbg_from = out[0];
    prog_to = pin[1];
    prog_from = pout[0];
    nonblock(dbg_from);
    nonblock(prog_from);
    dbg_rn = prog_rn = 0;
    exq_h = exq_t = 0;
    dbg_state = 1;
    dbg_line = -1;
    dbg_crash = 0;
    free_items(loc_items, &nloc);
    free_items(stk_items, &nstk);
    for (i = 0; i < nbp; i++) {
        bp_id[i] = 0;
        dbg_send("break %s:%d\n", path, bp_line[i] + 1);
        exq_push(EX_BP, bp_line[i]);
    }
    if (stop_main) dbg_send("tbreak main\n");
    dbg_send("run\n");
    show_output = 1;
    bottom_tab = 0;
    out_add("--- debugging (F5 continue, F10 next, F11 step into, Shift+F11 out, Shift+F5 stop) ---");
    snprintf(status_msg, sizeof(status_msg), "Debugging %s - running", base_name(exe));
    U.tick_ms = 50;
}

static void bp_new_file(void)
{
    if (dbg_pid) dbg_end();
    nbp = 0;
}

static void dbg_toggle_bp(int ln)
{
    int i;
    if (pk.on) {                                 /* ধাপ ৩৮প */
        snprintf(status_msg, sizeof(status_msg), "This library file is read-only here - Esc shows your file (in rozdbg: break %s:%d)",
                 base_name(path), ln + 1);
        return;
    }
    i = bp_find(ln);
    if (i >= 0) {
        if (dbg_pid && bp_id[i]) { dbg_send("delete %d\n", bp_id[i]); exq_push(EX_OK, 0); }
        bp_line[i] = bp_line[nbp - 1];
        bp_id[i] = bp_id[nbp - 1];
        nbp--;
        snprintf(status_msg, sizeof(status_msg), "Breakpoint on line %d removed", ln + 1);
        return;
    }
    if (nbp >= DBG_MAXBP) return;
    bp_line[nbp] = ln;
    bp_id[nbp] = 0;
    nbp++;
    if (dbg_pid) { dbg_send("break %s:%d\n", path, ln + 1); exq_push(EX_BP, ln); }
    snprintf(status_msg, sizeof(status_msg), "Breakpoint on line %d - F5 starts debugging", ln + 1);
}

static void dbg_cmd(const char *c)
{
    if (!dbg_pid || dbg_state != 2) return;
    dbg_send("%s\n", c);
    dbg_state = 1;
    dbg_line = -1;
    dbg_crash = 0;
    snprintf(status_msg, sizeof(status_msg), "Running...");
}

/* F-কী (মেনুর আগে ধরা); 1 = নেওয়া হলো */
static int dbg_key(int k, int mods)
{
    int shift = mods & GFX_MOD_SHIFT, ctrl = mods & GFX_MOD_CTRL;
    if (k == GFX_KEY_F9 && !shift && !ctrl) { dbg_toggle_bp(cy); return 1; }
    if (k == GFX_KEY_F5) {
        if (shift) { if (dbg_pid) { out_add("[Debugging stopped]"); dbg_end(); snprintf(status_msg, sizeof(status_msg), "Debugging stopped"); } return 1; }
        if (ctrl) { if (!dbg_pid) run_program(); return 1; }
        if (dbg_pid) dbg_cmd("continue");
        else if (nbp) dbg_start(0);
        else run_program();                      /* breakpoint নেই: আগের মতো আলাদা জানালায় চালানো */
        return 1;
    }
    if (k == GFX_KEY_F10 && dbg_pid) { dbg_cmd("next"); return 1; }
    if (k == GFX_KEY_F11) {
        if (shift) dbg_cmd("finish");
        else if (dbg_pid) dbg_cmd("step");
        else dbg_start(1);
        return 1;
    }
    return 0;
}

/* ---------- রঙিন লেখা ---------- */
static const char *const kw[] = {
    "if", "else", "for", "while", "do", "switch", "case", "default", "break", "continue",
    "return", "goto", "sizeof", "typedef", "struct", "union", "enum", "static", "extern",
    "const", "volatile", "register", "inline", "auto", "restrict", NULL
};
/* ধাপ ১৭গ: C++ ফাইলে (.cpp …) বাড়তি keyword */
static const char *const cppkw[] = {
    "class", "namespace", "template", "typename", "public", "private", "protected", "virtual",
    "override", "final", "new", "delete", "this", "using", "try", "catch", "throw", "operator",
    "friend", "constexpr", "consteval", "noexcept", "nullptr", "true", "false", "static_cast",
    "dynamic_cast", "reinterpret_cast", "const_cast", "explicit", "mutable", "decltype", "concept",
    "requires", "co_await", "co_return", "co_yield", "export", "import", "module", NULL
};
static const char *const types[] = {
    "int", "char", "void", "short", "long", "float", "double", "signed", "unsigned", "size_t",
    "ssize_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "int8_t", "int16_t", "int32_t",
    "int64_t", "FILE", "pid_t", "off_t", "bool", "_Bool", "gfx_surface", "gfx_event", "ui_ctx", NULL
};
/* ধাপ ৩২ঙ: লেখার জায়গা সব থিমে গাঢ় (রঙিন C কোড গাঢ় পটভূমির জন্য বাছা) — আগে t->field (Classic-এ এই রংই) */
#define CODE_BG GFX_RGB(11, 18, 21)
#define C_TEXT  GFX_RGB(225, 225, 225)
#define C_KW    GFX_RGB(140, 175, 235)
#define C_TYPE  GFX_RGB(110, 200, 185)
#define C_STR   GFX_RGB(196, 214, 140)
#define C_NUM   GFX_RGB(235, 175, 105)
#define C_CMT   GFX_RGB(128, 138, 120)
#define C_PRE   GFX_RGB(205, 145, 205)

static int in_list(const char *const *list, const char *w, int n)
{
    int i;
    for (i = 0; list[i]; i++) if ((int)strlen(list[i]) == n && !strncmp(list[i], w, (size_t)n)) return 1;
    return 0;
}

/* একটা লাইনের প্রতিটা বাইটের রং; ফেরত: লাইন শেষে block comment চলছে কিনা */
static int color_line(const struct line *l, int st, uint32_t *col)
{
    int i = 0, n = l->len;
    const char *s = l->s;
    int pre = 0, j;
    for (j = 0; j < n && (s[j] == ' ' || s[j] == '\t'); j++) ;
    if (!st && j < n && s[j] == '#') pre = 1;
    while (i < n) {
        if (st) {                                  /* comment-এর ভেতরে */
            col[i] = C_CMT;
            if (s[i] == '*' && i + 1 < n && s[i + 1] == '/') { col[i + 1] = C_CMT; i += 2; st = 0; continue; }
            i++;
            continue;
        }
        if (s[i] == '/' && i + 1 < n && s[i + 1] == '/') { while (i < n) col[i++] = C_CMT; break; }
        if (s[i] == '/' && i + 1 < n && s[i + 1] == '*') { col[i] = col[i + 1] = C_CMT; i += 2; st = 1; continue; }
        if (s[i] == '"' || s[i] == '\'') {
            char q = s[i];
            col[i++] = C_STR;
            while (i < n && s[i] != q) {
                if (s[i] == '\\' && i + 1 < n) col[i++] = C_STR;
                col[i++] = C_STR;
            }
            if (i < n) col[i++] = C_STR;
            continue;
        }
        if (pre && s[i] == '<') {                  /* #include <...> */
            while (i < n && s[i] != '>') col[i++] = C_STR;
            if (i < n) col[i++] = C_STR;
            continue;
        }
        if (isdigit((unsigned char)s[i])) {
            while (i < n && (isalnum((unsigned char)s[i]) || s[i] == '.')) col[i++] = C_NUM;
            continue;
        }
        if (isalpha((unsigned char)s[i]) || s[i] == '_') {
            int b = i;
            uint32_t c;
            while (i < n && (isalnum((unsigned char)s[i]) || s[i] == '_')) i++;
            c = pre ? C_PRE : (in_list(kw, s + b, i - b) || (is_cpp_path(path) && in_list(cppkw, s + b, i - b))) ? C_KW : in_list(types, s + b, i - b) ? C_TYPE : C_TEXT;
            while (b < i) col[b++] = c;
            continue;
        }
        col[i++] = pre ? C_PRE : C_TEXT;
    }
    return st;
}

static void update_states(void)
{
    static uint32_t *tmp;
    static int tcap;
    int i, st = 0;
    if (!hl_dirty) return;
    for (i = 0; i < nl; i++) {
        L[i].st = (unsigned char)st;
        if (L[i].len + 1 > tcap) { tcap = L[i].len + 64; tmp = (uint32_t *)realloc(tmp, sizeof(uint32_t) * (size_t)tcap); }
        if (!tmp) break;
        st = color_line(&L[i], st, tmp);
    }
    hl_dirty = 0;
}

/* ---------- মেনু ---------- */
enum {
    M_NEW = 1, M_OPEN, M_SAVE, M_SAVEAS, M_QUIT, M_NEWGAME,
    M_UNDO, M_REDO, M_CUT, M_COPY, M_PASTE, M_ALL,
    M_FIND, M_NEXT, M_REPL, M_GOTO,
    M_COMPILE, M_RUN, M_COMPILE2, M_RUN2,
    M_NUMS, M_OUT, M_F16, M_F20, M_F24,
    M_KEYS, M_ABOUT,
    M_CREF_WORD, M_CREF_INDEX,                   /* ধাপ ১৯ক */
    M_NEWCPP, M_CC_TCC, M_CC_GCC,                /* ধাপ ১৭গ */
    M_NEWGAME_SMP,                               /* ধাপ ৩০খ */
    M_NEWGAME_FIGHT,                             /* ধাপ ৩৬জ */
    M_CREFPANE,                                  /* ধাপ ৩৮ঘ */
    M_DBG_START, M_DBG_MAIN, M_DBG_CONT, M_DBG_NEXT, M_DBG_STEP, M_DBG_OUT, M_DBG_STOP,   /* ধাপ ৩৮দ */
    M_DBG_BP, M_DBG_CLEAR, M_RUN_NODBG, M_DBG_HELP
};
static const struct ui_menuitem file_items[] = {
    { "New", "Ctrl+N", M_NEW }, { "New C++ file", NULL, M_NEWCPP }, { "New game", NULL, M_NEWGAME },
    { "New multi-core game", NULL, M_NEWGAME_SMP }, { "New fighter game", NULL, M_NEWGAME_FIGHT },
    { "Open...", "Ctrl+O", M_OPEN }, { "-", NULL, 0 },
    { "Save", "Ctrl+S", M_SAVE }, { "Save As...", "F12", M_SAVEAS }, { "-", NULL, 0 },
    { "Quit", "Ctrl+Q", M_QUIT }
};
static const struct ui_menuitem edit_items[] = {
    { "Undo", "Ctrl+Z", M_UNDO }, { "Redo", "Ctrl+Y", M_REDO }, { "-", NULL, 0 },
    { "Cut", "Ctrl+X", M_CUT }, { "Copy", "Ctrl+C", M_COPY }, { "Paste", "Ctrl+V", M_PASTE },
    { "-", NULL, 0 }, { "Select All", "Ctrl+A", M_ALL }
};
static const struct ui_menuitem search_items[] = {
    { "Find...", "Ctrl+F", M_FIND }, { "Find Next", "F3", M_NEXT },
    { "Replace...", "Ctrl+E", M_REPL }, { "-", NULL, 0 }, { "Go to Line...", "Ctrl+G", M_GOTO }
};
/* ধাপ ১৭গ: C ফাইলের কম্পাইলার বাছাই (C++ সবসময় g++) — menu_labels() লেবেল বদলায় */
static struct ui_menuitem build_items[] = {
    { "Compile", "Ctrl+B", M_COMPILE }, { "Compile and Run", "Ctrl+R", M_RUN }, { "-", NULL, 0 },
    { "Compile (F7)", "F7", M_COMPILE2 }, { "Run (F5)", "F5", M_RUN2 }, { "-", NULL, 0 },
    { "(o) C files: TCC (fast)", NULL, M_CC_TCC }, { "( ) C files: GCC", NULL, M_CC_GCC }
};
static struct ui_menuitem view_items[] = {
    { "[x] Line numbers", NULL, M_NUMS }, { "[ ] Output panel", "F8", M_OUT }, { "-", NULL, 0 },
    { "(o) Text size 16", NULL, M_F16 }, { "( ) Text size 20", NULL, M_F20 }, { "( ) Text size 24", NULL, M_F24 },
    { "-", NULL, 0 }, { "[ ] C reference panel", "F6", M_CREFPANE }   /* ধাপ ৩৮ঘ; ৩৮দ: F9 → F6 (F9 = breakpoint) */
};
/* ধাপ ৩৮দ: Debug মেনু — কী-গুলো frame()-এ মেনুর আগে ধরা হয় (Shift/Ctrl সহ), এখানে শুধু দেখানো */
static const struct ui_menuitem debug_items[] = {
    { "Start debugging", "F5", M_DBG_START }, { "Start, stop at main", "F11", M_DBG_MAIN },
    { "Run without debugging", "Ctrl+F5", M_RUN_NODBG }, { "-", NULL, 0 },
    { "Continue", "F5", M_DBG_CONT }, { "Step over (next line)", "F10", M_DBG_NEXT },
    { "Step into", "F11", M_DBG_STEP }, { "Step out", "Shift+F11", M_DBG_OUT },
    { "Stop debugging", "Shift+F5", M_DBG_STOP }, { "-", NULL, 0 },
    { "Toggle breakpoint", "F9", M_DBG_BP }, { "Delete all breakpoints", NULL, M_DBG_CLEAR }, { "-", NULL, 0 },
    { "How debugging works", NULL, M_DBG_HELP }
};
static const struct ui_menuitem help_items[] = {
    { "Keyboard shortcuts", "F1", M_KEYS },
    { "C reference: word at cursor", "Ctrl+F1", M_CREF_WORD },   /* ধাপ ১৯ক */
    { "C reference: index", "Shift+F1", M_CREF_INDEX },
    { "-", NULL, 0 }, { "About Code", NULL, M_ABOUT }
};
static const struct ui_menu menus[] = {
    { "File", file_items, 11 }, { "Edit", edit_items, 8 }, { "Search", search_items, 5 },
    { "Build", build_items, 8 }, { "Debug", debug_items, 14 },   /* ধাপ ৩৮দ */
    { "View", view_items, 8 }, { "Help", help_items, 5 }   /* ৩৮ঘ: View 6 → 8 */
};

static void set_font(int px)
{
    char p[80];
    gfx_font *f;
    snprintf(p, sizeof(p), "/usr/share/fonts/rozos-mono-%d.psf", px);
    if (gfx_font_is_ttf(gfx_font_mono())) {
        /* ধাপ ২৩ক: TrueType — 16 = Settings-এর মাপ, 20/24 = সেই অনুপাতে বড় */
        static gfx_font *big[2];
        int k = px == 24;
        if (px == 16) f = gfx_font_mono();
        else {
            if (!big[k]) big[k] = gfx_font_system(1, (gfx_font_height(gfx_font_mono()) * 3 / 4) * px / 16);
            f = big[k];
        }
        if (!f) snprintf(p, sizeof(p), "mono TrueType font at size %d", px);
    } else
    f = px == 16 ? gfx_font_default() : gfx_font_load(p);
    if (!f) { snprintf(status_msg, sizeof(status_msg), "Font not found: %s", p); return; }
    font = f;
    font_px = px;
    cw = gfx_font_width(f);
    chh = gfx_font_height(f);
    follow_cursor = 1;
}

static void menu_labels(void)
{
    view_items[0].label = show_numbers ? "[x] Line numbers" : "[ ] Line numbers";
    view_items[1].label = show_output ? "[x] Output panel" : "[ ] Output panel";
    view_items[3].label = font_px == 16 ? "(o) Text size 16" : "( ) Text size 16";
    view_items[4].label = font_px == 20 ? "(o) Text size 20" : "( ) Text size 20";
    view_items[5].label = font_px == 24 ? "(o) Text size 24" : "( ) Text size 24";
    view_items[7].label = show_cref ? "[x] C reference panel" : "[ ] C reference panel";   /* ৩৮ঘ */
    build_items[6].label = c_use_gcc ? "( ) C files: TCC (fast)" : "(o) C files: TCC (fast)";   /* ধাপ ১৭গ */
    build_items[7].label = c_use_gcc ? "(o) C files: GCC" : "( ) C files: GCC";
}

/* ধাপ ৩৮ঘ: কার্সরের শব্দ (cref_open-এর মতো নিয়ম) */
static void word_at_cursor(char *w, size_t n)
{
    w[0] = 0;
    if (cy >= 0 && cy < nl) {
        const struct line *l = &L[cy];
        int a = cx, b;
        if (a > l->len) a = l->len;
        if (a > 0 && (a == l->len || !(isalnum((unsigned char)l->s[a]) || l->s[a] == '_')) &&
            (isalnum((unsigned char)l->s[a - 1]) || l->s[a - 1] == '_')) a--;
        while (a > 0 && (isalnum((unsigned char)l->s[a - 1]) || l->s[a - 1] == '_')) a--;
        b = a;
        while (b < l->len && (isalnum((unsigned char)l->s[b]) || l->s[b] == '_')) b++;
        if (b > a && (size_t)(b - a) < n) {
            memcpy(w, l->s + a, (size_t)(b - a));
            w[b - a] = 0;
        }
    }
}

/* ধাপ ৩৮ঘ: ডানের C সহায়িকা প্যানেল — কার্সরের শব্দের পাতা নিজে থেকে, Index-এ সব নাম।
 * ধাপ ৩৮ঙ: এখন crefview-এর পুরো UI (crefpane.h) — খোঁজার ঘর, তালিকা, Back/Index/Copy/Try it/Copy syntax আইকন;
 * কার্সর অনুসরণ আগের মতো (cp_follow: খোঁজার ঘর ফাঁকা থাকলে); ওপরের ডানে × = বন্ধ। */
/* ধাপ ৩৮ছ: একই ফাইলের দ্বিতীয় সারিতে View-এর অবস্থা — "view NUMBERS OUTPUT CREF FONTPX"
 * (Line numbers, Output panel F8, C reference F9, Text size); নতুন করে Code খুললে আগের মতো */
static int view_saved[5] = { -1, -1, -1, -1, -1 };

static void split_load(void)
{
    FILE *f = fopen(SPLIT_CONF, "r");
    int v = 0, n, o, c, px;
    if (f) {
        if (fscanf(f, "%d", &v) == 1 && v >= 20 && v <= 80) cref_split = v;
        if (fscanf(f, " view %d %d %d %d", &n, &o, &c, &px) == 4) {
            show_numbers = n != 0;
            show_output = o != 0;
            show_cref = c != 0;
            if (px == 20 || px == 24) set_font(px);
        }
        fclose(f);
    }
    view_saved[0] = cref_split; view_saved[1] = show_numbers; view_saved[2] = show_output;
    view_saved[3] = show_cref; view_saved[4] = font_px;
}

static void split_save(void)
{
    FILE *f = fopen(SPLIT_CONF, "w");
    if (f) {
        fprintf(f, "%d\nview %d %d %d %d\n", cref_split, show_numbers, show_output, show_cref, font_px);
        fclose(f);
    }
    view_saved[0] = cref_split; view_saved[1] = show_numbers; view_saved[2] = show_output;
    view_saved[3] = show_cref; view_saved[4] = font_px;
}

/* ধাপ ৩৮ছ: F8/F9/×/View মেনু — যেখান থেকেই বদলাক, ফ্রেমের শেষে বদল থাকলে লেখা (টানার সময় নয়) */
static void view_save_if_changed(void)
{
    if (split_drag) return;
    if (view_saved[0] != cref_split || view_saved[1] != show_numbers || view_saved[2] != show_output ||
        view_saved[3] != show_cref || view_saved[4] != font_px) split_save();
}

static void cref_pane(gfx_surface *s, const struct ui_theme *t, int x, int y, int w, int h)
{
    char wd[64];
    (void)s;
    (void)t;
    if (!cref_ready) {
        if (cref_load(NULL) > 0) {
            cp_init(&U, gfx_font_mono());
            cp_start();
            cref_ready = 1;
        } else
            cref_ready = -1;
    }
    if (cref_ready < 0) {
        ui_panel(U.s, x, y, w, h, t->face, 1);
        gfx_text(U.s, NULL, x + 10, y + 12, "C reference not found (/usr/share/cref)", t->text_dim);
        return;
    }
    word_at_cursor(wd, sizeof(wd));
    cp_follow(wd);
    cp_frame(x, y, w, h);
    if (cp_icon(x + w - 32, y + 4, 28, UG_XMARK, "Close the C reference (F6)", 1)) show_cref = 0;
}

/* ধাপ ১৯ক: C সহায়িকা (crefview) — word = 1 হলে কার্সরের শব্দের পাতা */
static void cref_open(int word)
{
    char w[64] = "";
    const char *argv[3];
    if (word && cy >= 0 && cy < nl) {
        const struct line *l = &L[cy];
        int a = cx, b;
        if (a > l->len) a = l->len;
        if (a > 0 && (a == l->len || !(isalnum((unsigned char)l->s[a]) || l->s[a] == '_')) &&
            (isalnum((unsigned char)l->s[a - 1]) || l->s[a - 1] == '_')) a--;
        while (a > 0 && (isalnum((unsigned char)l->s[a - 1]) || l->s[a - 1] == '_')) a--;
        b = a;
        while (b < l->len && (isalnum((unsigned char)l->s[b]) || l->s[b] == '_')) b++;
        if (b > a && (size_t)(b - a) < sizeof(w)) {
            memcpy(w, l->s + a, (size_t)(b - a));
            w[b - a] = 0;
        }
    }
    argv[0] = "crefview";
    argv[1] = w[0] ? w : NULL;
    argv[2] = NULL;
    if (ui_launch(argv, NULL) < 0) ui_msgbox("Code", "Cannot start crefview", UI_MB_OK | UI_MB_ERROR);
    else if (word && !w[0]) snprintf(status_msg, sizeof(status_msg), "Put the cursor on a word (like printf) for Ctrl+F1");
}

static void do_action(int id)
{
    /* ধাপ ৩৮প: লাইব্রেরির ফাইল দেখার সময় শুধু দেখা/খোঁজা/debug চলে; বাকি সব নিজের ফাইলে ফিরে */
    if (pk.on && id != M_COPY && id != M_ALL && id != M_FIND && id != M_NEXT && id != M_GOTO && id != M_NUMS &&
        id != M_OUT && id != M_F16 && id != M_F20 && id != M_F24 && id != M_KEYS && id != M_ABOUT &&
        id != M_CREF_WORD && id != M_CREF_INDEX && id != M_CREFPANE && id != M_DBG_START && id != M_DBG_CONT &&
        id != M_DBG_NEXT && id != M_DBG_STEP && id != M_DBG_OUT && id != M_DBG_BP && id != M_DBG_HELP)
        peek_close();
    switch (id) {
    case M_NEW: new_file(); break;
    case M_NEWGAME: new_game_file(); break;
    case M_NEWGAME_SMP: new_game_file_t(1); break;
    case M_NEWGAME_FIGHT: new_game_file_t(2); break;
    case M_NEWCPP: new_cpp_file(); break;                      /* ধাপ ১৭গ */
    case M_CC_TCC: case M_CC_GCC:
        c_use_gcc = id == M_CC_GCC;
        cc_save();
        snprintf(status_msg, sizeof(status_msg), "C files compile with %s%s", c_use_gcc ? "GCC" : "TCC",
                 c_use_gcc && !have_prog("gcc") ? " - not installed yet: rozpkg install binutils gcc" : "");
        break;
    case M_OPEN: open_file(); break;
    case M_SAVE: save_file(); break;
    case M_SAVEAS: save_as(); break;
    case M_QUIT: if (confirm_discard()) ui_quit(&U); break;
    case M_UNDO: do_undo(0); break;
    case M_REDO: do_undo(1); break;
    case M_CUT: copy_sel(1); break;
    case M_COPY: copy_sel(0); break;
    case M_PASTE: paste(); break;
    case M_ALL: sel_on = 1; sx = 0; sy = 0; cy = nl - 1; cx = L[cy].len; break;
    case M_FIND: do_find(); break;
    case M_NEXT: if (last_find[0]) find_next(last_find, cy, cx); else do_find(); break;
    case M_REPL: do_replace(); break;
    case M_GOTO: do_goto(); break;
    case M_COMPILE: case M_COMPILE2: compile(); break;
    case M_RUN: case M_RUN2: run_program(); break;
    case M_NUMS: show_numbers = !show_numbers; break;
    case M_OUT: show_output = !show_output; break;
    case M_CREFPANE: show_cref = !show_cref; break;   /* ধাপ ৩৮ঘ */
    /* ধাপ ৩৮দ: debugger */
    case M_DBG_START: if (!dbg_pid) dbg_start(0); else dbg_cmd("continue"); break;
    case M_DBG_MAIN: if (!dbg_pid) dbg_start(1); break;
    case M_RUN_NODBG: if (!dbg_pid) run_program(); break;
    case M_DBG_CONT: dbg_cmd("continue"); break;
    case M_DBG_NEXT: dbg_cmd("next"); break;
    case M_DBG_STEP: if (dbg_pid) dbg_cmd("step"); else dbg_start(1); break;
    case M_DBG_OUT: dbg_cmd("finish"); break;
    case M_DBG_STOP: if (dbg_pid) { out_add("[Debugging stopped]"); dbg_end(); snprintf(status_msg, sizeof(status_msg), "Debugging stopped"); } break;
    case M_DBG_BP: dbg_toggle_bp(cy); break;
    case M_DBG_CLEAR:
        while (nbp) dbg_toggle_bp(bp_line[nbp - 1]);
        snprintf(status_msg, sizeof(status_msg), "All breakpoints deleted");
        break;
    case M_DBG_HELP:
        ui_msgbox("Debugging in Code",
                  "F9 puts a breakpoint (red dot) on the cursor line - or click a line number.\n"
                  "F5 compiles with -g and runs until a breakpoint (without breakpoints F5 runs\n"
                  "the program in a terminal window as before; Ctrl+F5 always does that).\n"
                  "F11 starts and stops at the first line of main.\n"
                  "While stopped (yellow line): F5 continue, F10 next line, F11 into a function,\n"
                  "Shift+F11 out of the function, Shift+F5 stop.\n"
                  "Below: Output (the program's text; type input for it there), Locals,\n"
                  "Call stack (click a line to go there) and Watch (add any expression).\n"
                  "A crash stops at its line. Uses rozdbg - help rozdbg. C reference panel: F6.",
                  UI_MB_OK | UI_MB_INFO);
        break;
    case M_F16: set_font(16); break;
    case M_F20: set_font(20); break;
    case M_F24: set_font(24); break;
    case M_KEYS:
        ui_msgbox("Keyboard shortcuts",
                  "Ctrl+N new   Ctrl+O open   Ctrl+S save   F12 save as   Ctrl+Q quit\n"
                  "Ctrl+Z undo  Ctrl+Y redo   Ctrl+X/C/V cut/copy/paste   Ctrl+A all\n"
                  "Ctrl+F find  F3 find next  Ctrl+E replace   Ctrl+G go to line\n"
                  "Ctrl+B or F7 compile        Ctrl+R or Ctrl+F5 compile and run\n"
                  "F9 breakpoint   F5 debug/continue   F10 next   F11 step into   Shift+F11 out\n"
                  "Shift+F5 stop debugging   (F5 without breakpoints = run as before)\n"
                  "F8 output panel   F6 C reference panel   F10 menu   Shift+arrows select\n"
                  "Ctrl+F1 C help for the word   Shift+F1 C reference index\n"
                  "Ctrl+Left/Right word   Ctrl+Home/End start/end of file\n"
                  "Mouse: click, drag to select, double-click a word, wheel to scroll",
                  UI_MB_OK | UI_MB_INFO);
        break;
    case M_CREF_WORD: cref_open(1); break;
    case M_CREF_INDEX: cref_open(0); break;
    case M_ABOUT:
        ui_msgbox("About Code",
                  "Code - the rozOS C editor (phase 14b)\n"
                  "Built with rozui widgets; compiles with TinyCC.\n"
                  "Source: /usr/src/gfx/code.c",
                  UI_MB_OK | UI_MB_INFO);
        break;
    }
}

/* ---------- কী ---------- */
static int is_word(int c) { return isalnum(c) || c == '_'; }

static void move_word(int dir)
{
    if (dir < 0) {
        if (cx == 0) { if (cy > 0) { cy--; cx = L[cy].len; } return; }
        while (cx > 0 && !is_word((unsigned char)L[cy].s[cx - 1])) cx--;
        while (cx > 0 && is_word((unsigned char)L[cy].s[cx - 1])) cx--;
    } else {
        if (cx == L[cy].len) { if (cy + 1 < nl) { cy++; cx = 0; } return; }
        while (cx < L[cy].len && !is_word((unsigned char)L[cy].s[cx])) cx++;
        while (cx < L[cy].len && is_word((unsigned char)L[cy].s[cx])) cx++;
    }
}

static void handle_key(int k, int mods, int page)
{
    int shift = mods & GFX_MOD_SHIFT, ctrl = mods & GFX_MOD_CTRL;
    int nav = k >= GFX_KEY_UP && k <= GFX_KEY_PAGE_DOWN;
    if (rozbn_is_toggle_key(k, mods)) {             /* ধাপ ২৩গ: Ctrl+Space = বাংলা/ইংরেজি */
        rozbn_reset(&bcomp);
        snprintf(status_msg, sizeof(status_msg), rozbn_toggle() ? "Bangla typing (Avro phonetic) - Ctrl+Space for English"
                                                                : "English typing - Ctrl+Space for Bangla");
        return;
    }
    if (pk.on && !nav && k != 2 && k != 18 && k != GFX_KEY_F6 && k != GFX_KEY_F8) {   /* ধাপ ৩৮প: শুধু পড়া */
        if (k == GFX_KEY_ESC) {
            peek_close();
            snprintf(status_msg, sizeof(status_msg), "Back to %s (the program is still stopped in the library)", base_name(path));
        } else
            snprintf(status_msg, sizeof(status_msg), "%s is a library file, read-only here - Esc shows your file", base_name(path));
        return;
    }
    if (nav) {
        rozbn_reset(&bcomp);
        if (shift && !sel_on) { sel_on = 1; sx = cx; sy = cy; }
        if (!shift) sel_on = 0;
        typing_run = 0;
        if (k != GFX_KEY_UP && k != GFX_KEY_DOWN && k != GFX_KEY_PAGE_UP && k != GFX_KEY_PAGE_DOWN) want_col = -1;
        else if (want_col < 0) want_col = render_x(&L[cy], cx);
        switch (k) {
        case GFX_KEY_LEFT:
            if (ctrl) move_word(-1);
            else if (cx > 0) { cx--; while (cx > 0 && CONT(L[cy].s[cx])) cx--; }
            else if (cy > 0) { cy--; cx = L[cy].len; }
            break;
        case GFX_KEY_RIGHT:
            if (ctrl) move_word(1);
            else if (cx < L[cy].len) { cx++; while (cx < L[cy].len && CONT(L[cy].s[cx])) cx++; }
            else if (cy + 1 < nl) { cy++; cx = 0; }
            break;
        case GFX_KEY_UP: if (cy > 0) cy--; cx = byte_at_render(&L[cy], want_col); break;
        case GFX_KEY_DOWN: if (cy + 1 < nl) cy++; cx = byte_at_render(&L[cy], want_col); break;
        case GFX_KEY_PAGE_UP: cy -= page; top -= page; if (cy < 0) cy = 0; cx = byte_at_render(&L[cy], want_col); break;
        case GFX_KEY_PAGE_DOWN: cy += page; top += page; if (cy >= nl) cy = nl - 1; cx = byte_at_render(&L[cy], want_col); break;
        case GFX_KEY_HOME: {
            int ind = 0;
            if (ctrl) { cy = 0; cx = 0; break; }
            while (ind < L[cy].len && (L[cy].s[ind] == ' ' || L[cy].s[ind] == '\t')) ind++;
            cx = cx == ind ? 0 : ind;                 /* প্রথমে লেখার শুরুতে, আবার চাপলে একদম বাঁয়ে */
            break;
        }
        case GFX_KEY_END:
            if (ctrl) cy = nl - 1;
            cx = L[cy].len;
            break;
        }
        clamp_cursor();
        follow_cursor = 1;
        return;
    }
    want_col = -1;
    if (rozbn_mode() && !ctrl) {                     /* ধাপ ২৩গ: অভ্র phonetic — শব্দটা আবার বাংলা করে বসানো */
        int del = 0;
        char ins[256];
        int had = bcomp.rlen > 0;
        if (rozbn_key(&bcomp, k, &del, ins, sizeof(ins))) {
            undo_point(1);
            if (!had) delete_selection();
            if (del > cx) del = cx;
            if (del) delete_range(cy, cx - del, cy, cx);
            if (ins[0]) insert_text(ins, (int)strlen(ins));
            follow_cursor = 1;
            return;
        }
    } else {
        rozbn_reset(&bcomp);
    }
    switch (k) {
    case 2: do_action(M_COMPILE); return;            /* Ctrl+B / Ctrl+R — মেনুতেও আছে */
    case 18: do_action(M_RUN); return;
    case GFX_KEY_ESC: sel_on = 0; return;
    case GFX_KEY_F8: show_output = !show_output; return;
    case GFX_KEY_F6: show_cref = !show_cref; return;  /* ধাপ ৩৮ঘ; ৩৮দ: F9 → F6 (F9 = breakpoint, frame()-এ) */
    case '\n': {
        int ind = 0;
        char pad[128];
        undo_point(0);
        delete_selection();
        while (ind < L[cy].len && ind < 120 && ind < cx && (L[cy].s[ind] == ' ' || L[cy].s[ind] == '\t')) {
            pad[ind] = L[cy].s[ind];
            ind++;
        }
        if (cx > 0 && L[cy].s[cx - 1] == '{' && ind < 120) {        /* { পরে এক ধাপ ভেতরে */
            if (makefile_mode) pad[ind++] = '\t';
            else { int t; for (t = 0; t < TABW && ind < 124; t++) pad[ind++] = ' '; }
        }
        insert_text("\n", 1);
        insert_text(pad, ind);
        break;
    }
    case '\b':
        undo_point(1);
        if (!delete_selection()) {
            if (cx > 0) {
                int n = 1;
                /* শুধু স্পেসের ইনডেন্টে এক ধাপ (৪টা) একসাথে মোছা */
                if (cx % TABW == 0) {
                    int i, all = 1;
                    for (i = 0; i < cx; i++) if (L[cy].s[i] != ' ') all = 0;
                    if (all && cx >= TABW) n = TABW;
                }
                while (n < cx && CONT(L[cy].s[cx - n])) n++;     /* পুরো UTF-8 অক্ষর */
                delete_range(cy, cx - n, cy, cx);
            } else if (cy > 0) {
                int px = L[cy - 1].len;
                delete_range(cy - 1, px, cy, 0);
            }
        }
        break;
    case GFX_KEY_DELETE:
        undo_point(0);
        if (!delete_selection()) {
            if (cx < L[cy].len) {
                int e = cx + 1;
                while (e < L[cy].len && CONT(L[cy].s[e])) e++;
                delete_range(cy, cx, cy, e);
            }
            else if (cy + 1 < nl) delete_range(cy, cx, cy + 1, 0);
        }
        break;
    case '\t':
        undo_point(1);
        delete_selection();
        if (makefile_mode) insert_text("\t", 1);
        else insert_text("    ", TABW - render_x(&L[cy], cx) % TABW);
        break;
    default:
        if (k >= 32 && k < 127) {
            char c = (char)k;
            undo_point(1);
            delete_selection();
            if (c == '}') {                              /* শুধু ফাঁকার পরে } = এক ধাপ বাঁয়ে */
                int i, all = 1;
                for (i = 0; i < cx; i++) if (L[cy].s[i] != ' ') all = 0;
                if (all && cx >= TABW) delete_range(cy, cx - TABW, cy, cx);
            }
            insert_text(&c, 1);
        } else {
            return;
        }
        break;
    }
    if (k != '\b' && !(k >= 32 && k < 127) && k != '\t') typing_run = 0;
    follow_cursor = 1;
}

/* ---------- আঁকা ---------- */
/* gfx_glyph অক্ষরের পেছনও আঁকে — তাই জায়গার রং (বাছাই / চলতি লাইন / সাধারণ) দিয়ে */
static uint32_t field_bg(int curline, int sel)
{
    const struct ui_theme *t = ui_theme_get();
    if (sel) return t->select;
    return curline ? GFX_RGB(20, 30, 34) : CODE_BG;
}

static void draw_editor(int ex, int ey, int ew, int eh, int gut)
{
    const struct ui_theme *t = ui_theme_get();
    gfx_surface *s = U.s;
    static uint32_t *col;
    static int ccap;
    int rows = eh / chh + 1, r, y1 = 0, x1 = 0, y2 = -1, x2 = 0, has = sel_range(&y1, &x1, &y2, &x2);
    update_states();
    ui_sunken(s, ex, ey, ew, eh, CODE_BG);
    if (gut) gfx_fill_rect(s, ex + 2, ey + 2, gut, eh - 4, GFX_RGB(22, 26, 28));
    gfx_set_clip(s, ex + 2, ey + 2, ew - 4, eh - 4);
    for (r = 0; r < rows && top + r < nl; r++) {
        int ln = top + r, y = ey + 2 + r * chh, i, rx = 0, x0 = ex + 2 + gut + 6;
        struct line *l = &L[ln];
        if (ln == cy && !has) gfx_fill_rect(s, x0 - 4, y, ew - gut - 6, chh, GFX_RGB(20, 30, 34));
        if (ln == dbg_line)                      /* ধাপ ৩৮দ: debugger এখানে থেমে আছে (crash হলে লালচে) */
            gfx_fill_rect(s, x0 - 4, y, ew - gut - 6, chh, dbg_crash ? GFX_RGB(70, 22, 22) : GFX_RGB(70, 62, 14));
        if (gut && show_numbers) {
            char num[16];
            snprintf(num, sizeof(num), "%*d", gut / cw - 1, ln + 1);
            gfx_text(s, font, ex + 2, y, num, ln == cy ? GFX_WHITE : GFX_RGB(110, 116, 106));
        }
        if (gut) {                               /* ধাপ ৩৮দ: breakpoint = লাল বিন্দু, থামার লাইন = হলুদ তীর */
            int r0 = (chh < cw * 2 ? chh : cw * 2) / 2 - 2, cxp = ex + 2 + cw / 2 + 2, cyp = y + chh / 2;
            if (r0 < 3) r0 = 3;
            if (!pk.on && bp_find(ln) >= 0) gfx_fill_circle(s, cxp, cyp, r0, GFX_RGB(220, 50, 50));   /* ৩৮প */
            if (ln == dbg_line) {
                int k;
                for (k = 0; k <= r0; k++) gfx_vline(s, cxp - r0 / 2 + k, cyp - (r0 - k), 2 * (r0 - k) + 1,
                                                    dbg_crash ? GFX_RGB(255, 120, 120) : GFX_RGB(255, 214, 60));
            }
        }
        if (l->len + 1 > ccap) { ccap = l->len + 64; col = (uint32_t *)realloc(col, sizeof(uint32_t) * (size_t)ccap); }
        if (!col) break;
        color_line(l, l->st, col);
        gfx_set_clip(s, x0 - 2, ey + 2, ew - gut - 8, eh - 4);
        for (i = 0; i <= l->len; i++) {
            int w = i < l->len ? cell_w(l, i, rx) : 1;          /* ধাপ ২৩গ */
            int sel = 0, px = x0 + (rx - left) * cw;
            if (has && ((ln > y1 || (ln == y1 && i >= x1)) && (ln < y2 || (ln == y2 && i < x2)))) sel = 1;
            if (has && i == l->len && ln >= y1 && ln < y2) sel = 1;        /* লাইনের শেষ ভাঙনও বাছাইয়ে */
            if (rx + w > left && px < ex + ew) {
                if (sel) gfx_fill_rect(s, px, y, w * cw, chh, t->select);
                if (i < l->len && (unsigned char)l->s[i] >= 0x80 && !CONT(l->s[i]) && gfx_font_is_ttf(font)) {
                    /* ধাপ ২৩গ: বাংলা অংশের শুরু হলে পুরো অংশ একসাথে সাজিয়ে (যুক্তাক্ষর) আঁকা */
                    if (i == 0 || (unsigned char)l->s[i - 1] < 0x80) {
                        char run[600];
                        int e = i;
                        while (e < l->len && (unsigned char)l->s[e] >= 0x80 && e - i < (int)sizeof(run) - 1) e++;
                        memcpy(run, l->s + i, (size_t)(e - i));
                        run[e - i] = '\0';
                        gfx_text(s, font, px, y, run, col[i]);
                    }
                } else if (i < l->len && l->s[i] != '\t' && l->s[i] != ' ' && w > 0) {
                    unsigned char g = (unsigned char)l->s[i];
                    if (g >= 0x80) g = 0xF9;                 /* PSF ফন্টে UTF-8 অক্ষর: বিন্দু */
                    gfx_glyph(s, font, px, y, g, col[i], ln == dbg_line && !sel ? (dbg_crash ? GFX_RGB(70, 22, 22) : GFX_RGB(70, 62, 14))
                                                                     : field_bg(ln == cy && !has, sel));   /* ৩৮দ */
                }
            }
            rx += w;
        }
        /* কার্সর: ২ পিক্সেলের সাদা দাগ, ঝলকায় */
        if (ln == cy && U.blink) {
            int px = x0 + (render_x(l, cx) - left) * cw;
            gfx_fill_rect(s, px - 1, y, 2, chh, GFX_WHITE);
        }
        gfx_set_clip(s, ex + 2, ey + 2, ew - 4, eh - 4);
    }
    gfx_reset_clip(s);
}


static void frame(void)
{
    const struct ui_theme *t = ui_theme_get();
    gfx_surface *s;
    int act, W, H, ey, eh, ew, gut, outh, page, i;
    menu_labels();
    dbg_poll();                                  /* ধাপ ৩৮দ: rozdbg আর প্রোগ্রামের লেখা */
    if (U.key && dbg_key(U.key, U.mods)) U.key = 0;   /* ধাপ ৩৮দ: F5/F9/F10/F11 (Shift/Ctrl সহ) মেনুর আগে */
    /* ধাপ ১৯ক: Ctrl+F1 / Shift+F1 — মেনুর "F1"-এর আগে ধরা */
    if (U.key == GFX_KEY_F1 && (U.mods & (GFX_MOD_CTRL | GFX_MOD_SHIFT))) {
        cref_open((U.mods & GFX_MOD_CTRL) != 0);
        U.key = 0;
    }
    act = ui_menubar(&U, 0, 0, U.w, menus, 7);   /* ধাপ ৩৮দ: Debug মেনু */
    if (act) do_action(act);
    s = U.s;
    W = U.w;
    H = U.h;
    /* টুলবার */
    ui_panel(s, 0, UI_MENUBAR_H, W, TOOL_H, t->face, 1);
    {
        int x = 4, y = UI_MENUBAR_H + 3, h = TOOL_H - 6;
        if (ui_do_tool(&U, x, y, 64, h, "new", 'd', "New")) do_action(M_NEW);
        x += 66;
        if (ui_do_tool(&U, x, y, 70, h, "open", 'f', "Open")) do_action(M_OPEN);
        x += 72;
        if (ui_do_tool(&U, x, y, 70, h, "save", 'v', "Save")) do_action(M_SAVE);
        x += 76;
        gfx_vline(s, x, y + 2, h - 4, t->dark); gfx_vline(s, x + 1, y + 2, h - 4, t->light2);
        x += 6;
        if (ui_do_tool(&U, x, y, 90, h, "compile", 'w', "Compile")) do_action(M_COMPILE);
        x += 92;
        if (ui_do_tool(&U, x, y, 64, h, "run", 'y', "Run")) do_action(M_RUN);
        x += 70;
        /* ধাপ ৩৮দ: debug — চলার সময় চালিয়ে যাও/পরের লাইন/ভেতরে/বাইরে/থামাও, নইলে Debug */
        if (!dbg_pid) {
            if (ui_do_tool(&U, x, y, 78, h, "debug", 'y', "Debug")) do_action(M_DBG_START);
            x += 84;
        } else {
            int on = dbg_state == 2;
            if (ui_do_tool(&U, x, y, 30, h, "debug-continue", 'y', NULL) && on) do_action(M_DBG_CONT);
            x += 32;
            if (ui_do_tool(&U, x, y, 30, h, "debug-stepover", 'r', NULL) && on) do_action(M_DBG_NEXT);
            x += 32;
            if (ui_do_tool(&U, x, y, 30, h, "debug-stepinto", 'u', NULL) && on) do_action(M_DBG_STEP);
            x += 32;
            if (ui_do_tool(&U, x, y, 30, h, "debug-stepout", 'b', NULL) && on) do_action(M_DBG_OUT);
            x += 32;
            if (ui_do_tool(&U, x, y, 30, h, "debug-stop", 'x', NULL)) do_action(M_DBG_STOP);
            x += 36;
        }
        gfx_vline(s, x, y + 2, h - 4, t->dark); gfx_vline(s, x + 1, y + 2, h - 4, t->light2);
        x += 6;
        if (ui_do_tool(&U, x, y, 70, h, "find", 'e', "Find")) do_action(M_FIND);
    }
    /* মাপ — প্রতি ফ্রেমে উইন্ডো থেকে (বড় করলে সব নিজে বসে যায়) */
    ey = UI_MENUBAR_H + TOOL_H;
    outh = show_output ? OUT_ROWS * 20 + 4 + 22 : 0;
    if (show_output && (dbg_pid || nloc || nstk || nwatch)) outh += 2 * 20 + UI_TEXTBOX_H + 6;   /* ধাপ ৩৮দ: ট্যাব + লেখার ঘর */
    eh = H - ey - STATUS_H - outh;
    if (eh < chh * 3) { eh = chh * 3; }
    ew = W - 16;
    if (show_cref) {                             /* ধাপ ৩৮ঘ: ডানে C সহায়িকা; ৩৮ঙ: ভাগ টেনে বদলানো (শুরুতে ৫০%) */
        static int loaded;
        int pw;
        if (!loaded) { loaded = 1; }             /* ধাপ ৩৮ছ: split_load এখন main-এ (শুরুতেই) */
        if (split_drag) {
            if (U.buttons & GFX_BUTTON_LEFT) {
                int v = W > 0 ? U.mx * 100 / W : 50;
                cref_split = v < 20 ? 20 : v > 80 ? 80 : v;
            } else {
                split_drag = 0;
                split_save();
            }
        }
        pw = W - W * cref_split / 100;
        if (pw < 300) pw = 300;
        if (pw > W - 260) pw = W - 260;
        if (pw > 120) ew -= pw + SPLIT_W;
        else show_cref = 0;
    }
    gut = 0;
    if (show_numbers) {
        int d = 1, n = nl;
        while (n >= 10) { n /= 10; d++; }
        if (d < 3) d = 3;
        gut = (d + 1) * cw;
    }
    if (!gut && (nbp || dbg_pid)) gut = 2 * cw;  /* ধাপ ৩৮দ: breakpoint-এর বিন্দুর জায়গা */
    if (gut) gut += cw;                          /* ধাপ ৩৮দ: বাঁয়ে breakpoint/তীরের ঘর */
    page = (eh - 4) / chh;
    if (page < 1) page = 1;
    /* কী — ধাপ ৩৮ঙ: C reference-এর খোঁজার ঘরে লেখা চললে কী সেখানে যায় (F9 বন্ধ করে, Esc এডিটরে ফেরায়) */
    if (U.key && show_cref && cref_ready > 0 && cp_search_focused() && U.key != GFX_KEY_F6) {
        if (U.key == GFX_KEY_ESC) { U.focus = 0; U.key = 0; }
    } else if (U.key && U.focus && (U.focus == input_tb_id || U.focus == watch_tb_id)) {
        if (U.key == GFX_KEY_ESC) { U.focus = 0; U.key = 0; }   /* ধাপ ৩৮দ: নিচের লেখার ঘরে টাইপ — এডিটরে নয় */
    } else if (U.key) {
        handle_key(U.key, U.mods, page);
        U.key = 0;
    }
    /* মাউস — লেখার জায়গায় */
    {
        int x0 = 2 + gut + 6, over = ui_hover(&U, 0, ey, ew, eh);
        if (over && U.wheel) top += U.wheel * 3;
        if (over && U.pressed) rozbn_reset(&bcomp);          /* ধাপ ২৩গ: ক্লিকে শব্দ শেষ */
        if (over && U.pressed && show_cref) U.focus = 0;     /* ধাপ ৩৮ঙ: এডিটরে ক্লিক = লেখা আবার এডিটরে */
        if ((over && U.pressed) || (dragging && (U.buttons & GFX_BUTTON_LEFT))) {
            int ln = top + (U.my - ey - 2) / chh, colr;
            if (U.my < ey + 2 && dragging) ln = top - 1;
            if (ln >= nl) ln = nl - 1;
            if (ln < 0) ln = 0;
            colr = (U.mx - x0) / cw + left;
            if (colr < 0) colr = 0;
            if (U.pressed && gut && U.mx < gut + 2 && !U.dclick) {   /* ধাপ ৩৮দ: লাইন নম্বরে ক্লিক = breakpoint */
                dbg_toggle_bp(ln);
                dragging = 0;
            } else if (U.pressed) {
                cy = ln;
                cx = byte_at_render(&L[ln], colr);
                sel_on = 1; sx = cx; sy = cy;
                dragging = 1;
                typing_run = 0;
                want_col = -1;
                if (U.dclick) {                        /* শব্দ বাছাই */
                    int a = cx, b = cx;
                    while (a > 0 && is_word((unsigned char)L[cy].s[a - 1])) a--;
                    while (b < L[cy].len && is_word((unsigned char)L[cy].s[b])) b++;
                    sx = a; sy = cy; cx = b;
                    dragging = 0;
                }
            } else {
                cy = ln;
                cx = byte_at_render(&L[ln], colr);
                follow_cursor = 1;
            }
        }
        if (!(U.buttons & GFX_BUTTON_LEFT)) dragging = 0;
    }
    /* কার্সর দেখা যায় এমন স্ক্রল */
    if (follow_cursor) {
        int vis_cols = (ew - gut - 12) / cw, rx = render_x(&L[cy], cx);
        if (cy < top) top = cy;
        if (cy >= top + page) top = cy - page + 1;
        if (rx < left) left = rx;
        if (vis_cols > 4 && rx >= left + vis_cols) left = rx - vis_cols + 1;
        follow_cursor = 0;
    }
    if (top > nl - 1) top = nl - 1;
    if (top < 0) top = 0;
    draw_editor(0, ey, ew, eh, gut);
    ui_do_vscroll(&U, ew, ey, 16, eh, &top, nl + page - 1, page);
    if (show_cref) {                             /* ধাপ ৩৮ঘ; ৩৮ঙ: মাঝের দাগ (টেনে ভাগ বদলানো) */
        int sx = ew + 16, hov = ui_hover(&U, sx, ey, SPLIT_W, eh) || split_drag;
        gfx_fill_rect(s, sx, ey, SPLIT_W, eh, hov ? t->accent : t->face);
        gfx_vline(s, sx + SPLIT_W / 2, ey + eh / 2 - 12, 24, hov ? t->window_bg : t->text_dim);
        if (ui_hover(&U, sx, ey, SPLIT_W, eh) && U.pressed) split_drag = 1;
        cref_pane(s, t, sx + SPLIT_W, ey, W - sx - SPLIT_W, eh);
    }
    /* Output প্যানেল */
    if (show_output && !(dbg_pid || nloc || nstk || nwatch)) {
        int oy = ey + eh, r;
        ui_panel(s, 0, oy, W, 22, t->face, 1);
        gfx_text(s, NULL, 8, oy + 3, "Output", t->text);
        if (ui_do_tool(&U, W - 26, oy + 2, 20, 18, NULL, 'x', NULL)) show_output = 0;
        r = ui_do_list(&U, 0, oy + 22, W, outh - 22, (const char *const *)outl, nout, &out_sel, &out_top);
        if (r && out_sel >= 0 && out_sel < nout) jump_to_error(outl[out_sel]);
    } else if (show_output) {                    /* ধাপ ৩৮দ: debugging — Output | Locals | Call stack | Watch */
        input_tb_id = watch_tb_id = 0;
        static const char *const tabs[4] = { "Output", "Locals", "Call stack", "Watch" };
        int oy = ey + eh, r, tx = 6, lh = outh - 22 - UI_TEXTBOX_H - 6, k;
        ui_panel(s, 0, oy, W, 22, t->face, 1);
        for (k = 0; k < 4; k++) {
            int tw = gfx_text_width(NULL, tabs[k]) + 18;
            if (k == bottom_tab) gfx_fill_rect(s, tx - 2, oy + 2, tw, 19, t->window_bg);
            gfx_text(s, NULL, tx + 7, oy + 3, tabs[k], k == bottom_tab ? t->text : t->text_dim);
            if (ui_clicked(&U, tx - 2, oy, tw, 22)) bottom_tab = k;
            tx += tw + 4;
        }
        if (dbg_pid)
            gfx_text(s, NULL, tx + 12, oy + 3, dbg_state == 2 ? (dbg_crash ? "crashed - stopped" : "stopped") : "running...",
                     dbg_crash ? GFX_RGB(255, 120, 120) : dbg_state == 2 ? GFX_RGB(255, 214, 60) : t->text_dim);
        if (ui_do_tool(&U, W - 26, oy + 2, 20, 18, NULL, 'x', NULL)) show_output = 0;
        gfx_fill_rect(s, 0, oy + 22 + lh, W, UI_TEXTBOX_H + 6, t->face);   /* নিচের সারি (ট্যাব বদলালে আগেরটা মুছে) */
        if (bottom_tab == 0) {
            r = ui_do_list(&U, 0, oy + 22, W, lh, (const char *const *)outl, nout, &out_sel, &out_top);
            if (r && out_sel >= 0 && out_sel < nout) jump_to_error(outl[out_sel]);
            /* প্রোগ্রামকে লেখা দেওয়া (scanf, fgets) — Enter = এক লাইন পাঠানো */
            gfx_text(s, NULL, 8, oy + 22 + lh + 7, "Input:", t->text_dim);
            input_tb_id = U.id + 1;
            if (ui_do_textbox(&U, 64, oy + 22 + lh + 3, W - 64 - 200, prog_input, sizeof(prog_input)) == 2 ||
                ui_do_button(&U, W - 130, oy + 22 + lh + 3, 56, UI_TEXTBOX_H, "Send")) {
                if (prog_to >= 0) {
                    char ln[300];
                    prog_flush(1);                   /* "your name? "-এর মতো অসম্পূর্ণ লাইন আগে */
                    int n = snprintf(ln, sizeof(ln), "%s\n", prog_input);
                    if (write(prog_to, ln, (size_t)n) > 0 && !prog_pty) { snprintf(ln, sizeof(ln), "> %s", prog_input); out_add(ln); }
                    /* pty হলে terminal নিজেই লেখাটা ফেরত দেখায় (echo) */
                    prog_input[0] = '\0';
                } else snprintf(status_msg, sizeof(status_msg), "The program is not running");
            }
            if (ui_do_button(&U, W - 70, oy + 22 + lh + 3, 64, UI_TEXTBOX_H, "End") && prog_to >= 0) {
                if (prog_pty) {                  /* terminal-এ Ctrl+D = ইনপুট শেষ */
                    char eof = 4;
                    if (write(prog_to, &eof, 1) < 0) { }
                } else {
                    close(prog_to);              /* EOF: "শেষ" (Ctrl+D-র মতো) */
                    prog_to = -1;
                }
                out_add("[input ended]");
            }
        } else if (bottom_tab == 1) {
            ui_do_list(&U, 0, oy + 22, W, lh + UI_TEXTBOX_H + 6, (const char *const *)loc_items, nloc, &loc_sel, &loc_top);
            if (!nloc) gfx_text(s, NULL, 12, oy + 30, dbg_state == 2 ? "No local variables here" : "Variables show when the program stops", t->text_dim);
        } else if (bottom_tab == 2) {
            r = ui_do_list(&U, 0, oy + 22, W, lh + UI_TEXTBOX_H + 6, (const char *const *)stk_items, nstk, &stk_sel, &stk_top);
            if (r && stk_sel >= 0 && stk_sel < nstk) {   /* ক্লিক: সেই লাইনে, আর Locals সেই ফ্রেমের */
                if (same_file(stk_file[stk_sel])) peek_close();   /* ধাপ ৩৮প */
                if (same_file(stk_file[stk_sel]) && stk_line[stk_sel] > 0 && stk_line[stk_sel] <= nl) {
                    cy = stk_line[stk_sel] - 1; cx = 0; sel_on = 0; follow_cursor = 1;
                } else if (!same_file(stk_file[stk_sel]) && stk_line[stk_sel] > 0 &&
                           peek_open(stk_file[stk_sel], stk_line[stk_sel]) == 0) {
                    dbg_line = stk_sel == 0 ? cy : -1;   /* ধাপ ৩৮প: লাইব্রেরির ফ্রেম — শুধু দেখা */
                }
                if (dbg_state == 2) {
                    free_items(loc_items, &nloc);
                    dbg_send("frame %d\nlocals\n", stk_sel);
                    exq_push(EX_OK, 0);
                    exq_push(EX_LOCALS, 0);
                }
            }
            if (!nstk) gfx_text(s, NULL, 12, oy + 30, "The call stack shows when the program stops", t->text_dim);
        } else {
            char *items[16];
            for (k = 0; k < nwatch; k++) {
                char b[520];
                snprintf(b, sizeof(b), "%s = %s", watch_expr[k], watch_val[k]);
                if (wat_items[k]) free(wat_items[k]);
                wat_items[k] = strdup(b);
                items[k] = wat_items[k];
            }
            ui_do_list(&U, 0, oy + 22, W, lh, (const char *const *)items, nwatch, &wat_sel, &wat_top);
            gfx_text(s, NULL, 8, oy + 22 + lh + 7, "Watch:", t->text_dim);
            watch_tb_id = U.id + 1;
            if ((ui_do_textbox(&U, 64, oy + 22 + lh + 3, W - 64 - 220, watch_new, sizeof(watch_new)) == 2 ||
                 ui_do_button(&U, W - 150, oy + 22 + lh + 3, 64, UI_TEXTBOX_H, "Add")) && watch_new[0] && nwatch < 16) {
                snprintf(watch_expr[nwatch], sizeof(watch_expr[nwatch]), "%s", watch_new);
                snprintf(watch_val[nwatch], sizeof(watch_val[nwatch]), dbg_state == 2 ? "..." : "(when stopped)");
                if (dbg_state == 2) { dbg_send("print %s\n", watch_new); exq_push(EX_WATCH, nwatch); }
                nwatch++;
                watch_new[0] = '\0';
            }
            if (ui_do_button(&U, W - 80, oy + 22 + lh + 3, 74, UI_TEXTBOX_H, "Remove") && wat_sel >= 0 && wat_sel < nwatch) {
                for (k = wat_sel; k + 1 < nwatch; k++) {
                    memcpy(watch_expr[k], watch_expr[k + 1], sizeof(watch_expr[k]));
                    memcpy(watch_val[k], watch_val[k + 1], sizeof(watch_val[k]));
                }
                nwatch--;
                wat_sel = -1;
            }
        }
    }
    /* অবস্থা-লাইন */
    {
        char st[256];
        int y1, x1, y2, x2;
        if (sel_range(&y1, &x1, &y2, &x2))
            snprintf(st, sizeof(st), "Ln %d, Col %d  |  %d lines selected  |  %s", cy + 1, render_x(&L[cy], cx) + 1,
                     y2 - y1 + 1, status_msg);
        else
            snprintf(st, sizeof(st), "Ln %d, Col %d  |  %d lines  |  %s%s", cy + 1, render_x(&L[cy], cx) + 1, nl,
                     modified ? "modified  |  " : "", status_msg);
        ui_statusbar(s, 0, H - STATUS_H, W, STATUS_H, st);
    }
    (void)i;
}

int main(int argc, char **argv)
{
    int was_modified = -1, was_untitled = -1;
    char was_path[512] = "";
    if (gfx_init_window("Code", 960, 660) < 0) {
        perror("code: no screen");
        return 1;
    }
    font = gfx_font_mono();                      /* ধাপ ২৩ক: JetBrains Mono (না থাকলে PSF) */
    cc_load();                                   /* ধাপ ১৭গ: C ফাইলের কম্পাইলার (TCC/GCC) */
    cw = gfx_font_width(font);
    chh = gfx_font_height(font);
    if (argc > 1) {
        if (load_file(argv[1]) < 0) {           /* নেই = এই নামে নতুন ফাইল */
            clear_all();
            insert_line(0, "", 0);
            set_path(argv[1]);
            untitled = 0;
            snprintf(status_msg, sizeof(status_msg), "New file %s", base_name(path));
        }
    } else {
        char cwd[256];
        insert_line(0, "", 0);
        if (!getcwd(cwd, sizeof(cwd))) snprintf(cwd, sizeof(cwd), "%s", roz_home(""));
        snprintf(path, sizeof(path), "%s/untitled.c", strcmp(cwd, "/") ? cwd : "");
        untitled = 1;
        snprintf(status_msg, sizeof(status_msg), "F10 or click the menu - Ctrl+S saves, F5 runs");
    }
    split_load();                                /* ধাপ ৩৮ছ: আগের View (F8, F9, line numbers, text size, ভাগ) */
    ui_init(&U);
    ui_tab_navigation(&U, 0);                  /* ধাপ ৩৪চ: Tab = এডিটরে ইনডেন্ট, উইজেট বদল নয় */
    ui_ask_before_close(&U, 1);
    U.tick_ms = 500;                             /* কার্সর ঝলকানো */
    while (ui_run(&U)) {
        if (U.closing) {
            if (confirm_discard()) { ui_quit(&U); continue; }
        }
        frame();
        if (show_cref && cref_ready > 0) cp_draw_tip();   /* ধাপ ৩৮ঙ: C reference-এর আইকনের নাম (সবার ওপরে) */
        view_save_if_changed();                  /* ধাপ ৩৮ছ */
        if (modified != was_modified || untitled != was_untitled || strcmp(path, was_path)) {
            was_modified = modified;
            was_untitled = untitled;
            snprintf(was_path, sizeof(was_path), "%s", path);
            update_title();
        }
    }
    dbg_end();                                   /* ধাপ ৩৮দ: debug চলছিল — প্রোগ্রাম আর rozdbg বন্ধ */
    gfx_quit();
    return 0;
}
