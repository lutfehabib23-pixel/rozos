/* rozOS — rozterm: টার্মিনাল উইন্ডো (ধাপ ১৪)
 *
 *   rozterm                 উইন্ডোতে shell (rozsh -l)
 *   rozterm -e 'COMMAND'    COMMAND চালায় (sh -c); শেষ হলে উইন্ডো বন্ধ
 *   rozterm -w -e 'COMMAND' শেষ হলে "press any key" — তারপর বন্ধ (মেনুর wait: yes)
 *
 * ভেতরে একটা PTY (openpty): shell আর তার প্রোগ্রামগুলো ভাবে তারা কনসোলে — rozterm তাদের
 * লেখা (ANSI/VT100: কার্সর, রং, পর্দা মোছা, alternate screen, মাউস-রিপোর্ট) নিজের অক্ষর-
 * গ্রিডে আঁকে, আর উইন্ডোর কী/মাউস PTY-তে পাঠায়। কার্নেলের কনসোলের (tty.c) মতোই আচরণ,
 * তাই edit, help, menu, kmon হুবহু চলে।
 *
 * স্ক্রল: মাউসের চাকা বা Shift+PgUp/PgDn দিয়ে আগের ১০০০ লাইন। কপি: মাউসে টেনে নির্বাচন
 * (ছাড়লেই কপি), ডান-ক্লিকে পেস্ট — ক্লিপবোর্ড /tmp/.clipboard (সব টার্মিনাল ভাগ করে)।
 * Ctrl+C: চলমান প্রোগ্রাম থামে (PTY → SIGINT)। উইন্ডোর মাপ বদলালে কলাম/সারিও বদলায়
 * (প্রোগ্রাম নতুন মাপ জানে TIOCGWINSZ-এ; এডিটরে Ctrl+L)।
 *
 * ধাপ ৪০ঙ: বাংলা। লেখা UTF-8 হিসেবে পড়া হয়; প্রতিটা ঘরে একটা Unicode অক্ষর আর তার সাথে লাগা
 * ০-চওড়া চিহ্ন (্, ু, ঁ ...)। কত ঘর নেবে তা libc-র wcwidth বলে (Linux-এর নিয়ম: বাংলা অক্ষর ১,
 * চিহ্ন ০, CJK ২) — তাই ls, edit, rozsh যে কলাম গোনে, পর্দাও তাই। এক সারির পাশাপাশি বাংলা ঘর
 * (একই রঙের) একসাথে সাজিয়ে (shaping — যুক্তাক্ষর, ি-কার আগে) আঁকা হয়; চওড়া বেশি হলে নিজের
 * ঘরগুলোর মধ্যে একটু চাপা হয়। Ctrl+Space = অভ্র phonetic (বাকি প্রোগ্রামের সাথে একই মোড):
 * শব্দ বদলালে আগের বাংলা যত অক্ষর, ততবার Backspace পাঠিয়ে নতুনটা লেখে — shell, edit সব জায়গায় চলে।
 * PSF ফন্টে (TTF না থাকলে) বাংলা ঘরে '?'। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <pty.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozbn.h>
#include <wchar.h>
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

#define PAD       4
#define MAXCOLS   240
#define MAXROWS   100
#define HISTORY   1000
#define CLIPFILE  "/tmp/.clipboard"

/* ধাপ ৪০ঙ: ch = Unicode অক্ষর (আগে এক বাইট); comb = এতে লাগা ০-চওড়া চিহ্ন */
#define NCOMB     3
#define WIDE_CONT 0xFFFFFFFFu           /* ২-ঘরের অক্ষরের দ্বিতীয় ঘর */
struct cell {
    uint32_t ch;
    unsigned short comb[NCOMB];
    unsigned char fg, bg;
};

static uint32_t palette[16] = {
    GFX_RGB(11, 18, 21),   GFX_RGB(60, 110, 200),   /* ধাপ ১৪খ: পটভূমি Obsidian #0B1215 */ GFX_RGB(110, 170, 90),  GFX_RGB(70, 170, 180),
    GFX_RGB(200, 80, 80),  GFX_RGB(170, 100, 190), GFX_RGB(190, 140, 70), GFX_RGB(200, 204, 212),
    GFX_RGB(95, 100, 112), GFX_RGB(97, 175, 239), GFX_RGB(152, 195, 121), GFX_RGB(86, 182, 194),
    GFX_RGB(224, 108, 117), GFX_RGB(198, 120, 221), GFX_RGB(229, 192, 123), GFX_RGB(240, 242, 246)
};
static const unsigned char ansi_to_vga[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };

static gfx_surface *S;
static gfx_font *font;
static int cw, ch;                      /* ঘরের মাপ */
static int cols, rows;
static struct cell grid[MAXROWS][MAXCOLS], alt_grid[MAXROWS][MAXCOLS];
static int alt_active;
static struct cell hist[HISTORY][MAXCOLS];
static int hist_cols[HISTORY];
static int hist_n, hist_head;           /* ঘুরন্ত: hist_head = সবচেয়ে পুরোনো */
static int view;                        /* কত লাইন ওপরে স্ক্রল করা (0 = নিচে) */
static int cx, cy, saved_cx, saved_cy, alt_cx, alt_cy;
static unsigned char cur_fg = 7, cur_bg = 0;
static int reverse, cursor_hidden;
static int mouse_mode;                  /* 1 ক্লিক, 2 টানা, 4 সব নড়া, 8 SGR */
static unsigned char dirty[MAXROWS];
static int master = -1;
static pid_t child;
static int child_done, wait_key, exit_status;
static int focused = 1;
static int blink_on = 1;                /* ধাপ ১৪খ: কার্সর ঝলকানো (৫০০ ms) */
static long blink_at;

static int last_x = -1, last_y = -1;    /* ধাপ ৪০ঙ: শেষ লেখা ঘর — পরের ০-চওড়া চিহ্ন এতে লাগে */
static int shaped;                      /* ধাপ ৪০ঙ: TTF ফন্ট — বাংলা সাজিয়ে আঁকা যায় */
static rozbn_comp bcomp;                /* ধাপ ৪০ঙ: অভ্রে চলতি শব্দ */
static char bn_last[256];               /* সেই শব্দের যে বাংলা শেষবার পাঠানো হয়েছে */

/* নির্বাচন (স্ক্রিনের সারি/কলাম, view সহ যা দেখা যাচ্ছে) */
static int sel_on, sel_active, sel_x0, sel_y0, sel_x1, sel_y1;

/* ---------- PTY-তে লেখা ---------- */
/* ধাপ ৪১ঝ: master nonblocking — প্রোগ্রাম না পড়লে (PTY ভরা) বাকিটা এখানে জমা থাকে, POLLOUT হলে পাঠানো হয়।
 * আগে write আটকে থাকত: বড় লেখা paste করলে জানালা জমে যেত, Ctrl+C-ও যেত না */
#define PEND_MAX (8u << 20)                     /* ৮ MiB-এর বেশি জমা নয় */
static char *pend;
static size_t pend_off, pend_len, pend_cap;

static void pend_add(const char *s, size_t n)
{
    if (pend_off && pend_off == pend_len) pend_off = pend_len = 0;
    if (pend_len + n > pend_cap) {
        size_t nc;
        char *nb;
        if (pend_off) {                         /* পাঠানো অংশ বাদ দিয়ে সামনে আনা */
            memmove(pend, pend + pend_off, pend_len - pend_off);
            pend_len -= pend_off;
            pend_off = 0;
        }
        if (pend_len + n > PEND_MAX) n = PEND_MAX > pend_len ? PEND_MAX - pend_len : 0;
        nc = pend_cap ? pend_cap : 65536;
        while (nc < pend_len + n) nc *= 2;
        if (nc > pend_cap) {
            nb = (char *)realloc(pend, nc);
            if (!nb) return;
            pend = nb;
            pend_cap = nc;
        }
    }
    memcpy(pend + pend_len, s, n);
    pend_len += n;
}

/* জমা অংশ যতটা যায় পাঠানো; ১ = এখনো বাকি */
static int pend_flush(void)
{
    while (pend_off < pend_len) {
        ssize_t w = write(master, pend + pend_off, pend_len - pend_off);
        if (w <= 0) {
            if (w < 0 && errno != EAGAIN && errno != EINTR) pend_off = pend_len;   /* PTY বন্ধ — ফেলে দেওয়া */
            break;
        }
        pend_off += (size_t)w;
    }
    if (pend_off >= pend_len) pend_off = pend_len = 0;
    return pend_len > 0;
}

static void pty_write(const char *s, size_t n)
{
    if (n == 1 && s[0] == 3) {
        /* ধাপ ৪১ঝ: Ctrl+C — জমা paste বাদ, সাথে সাথে পাঠানো (কার্নেল ভরা PTY-তেও Ctrl+C নেয়) */
        int fl = fcntl(master, F_GETFL);
        pend_off = pend_len = 0;
        if (fl >= 0) fcntl(master, F_SETFL, fl & ~O_NONBLOCK);
        (void)write(master, s, 1);
        if (fl >= 0) fcntl(master, F_SETFL, fl);
        return;
    }
    if (pend_len > pend_off) { pend_add(s, n); return; }   /* ক্রম ঠিক রাখতে আগেরগুলোর পরে */
    while (n > 0) {
        ssize_t w = write(master, s, n);
        if (w <= 0) {
            if (w < 0 && (errno == EAGAIN || errno == EINTR)) pend_add(s, n);
            return;
        }
        s += w;
        n -= (size_t)w;
    }
}

static void pty_puts(const char *s) { pty_write(s, strlen(s)); }

/* ---------- গ্রিড ---------- */
static void mark_all(void) { memset(dirty, 1, sizeof(dirty)); }

/* ধাপ ৪০ঙ: ঘরে একটা অক্ষর (চিহ্ন মুছে) */
static void set_cell(struct cell *c, uint32_t chr, unsigned char fg, unsigned char bg)
{
    c->ch = chr;
    memset(c->comb, 0, sizeof(c->comb));
    c->fg = fg;
    c->bg = bg;
}

static void clear_cells(int row, int x0, int x1)
{
    int x;
    if (row < 0 || row >= rows) return;
    for (x = x0; x < x1 && x < cols; x++) set_cell(&grid[row][x], ' ', cur_fg, cur_bg);
    dirty[row] = 1;
}

static void push_history(int row)
{
    int slot;
    if (alt_active) return;
    if (hist_n < HISTORY) slot = (hist_head + hist_n++) % HISTORY;
    else { slot = hist_head; hist_head = (hist_head + 1) % HISTORY; }
    memcpy(hist[slot], grid[row], sizeof(grid[row]));
    hist_cols[slot] = cols;
}

static void scroll_up(void)
{
    int r;
    push_history(0);
    for (r = 0; r < rows - 1; r++) memcpy(grid[r], grid[r + 1], sizeof(grid[r]));
    clear_cells(rows - 1, 0, cols);
    if (last_y >= 0) last_y--;                    /* ধাপ ৪০ঙ: শেষ ঘরও এক সারি ওপরে */
    mark_all();
    if (view > 0 && view < hist_n) view++;        /* দেখা অংশ স্থির থাকুক */
}

static void newline(void)
{
    cx = 0;
    if (++cy >= rows) {
        cy = rows - 1;
        scroll_up();
    }
}

/* ধাপ ৪০ঙ: একটা Unicode অক্ষর — wcwidth ঘর নেয় (০ = আগের ঘরে লাগে, ২ = দুই ঘর) */
static void put_cp(uint32_t c)
{
    int w = c < 0x80 ? 1 : wcwidth((wchar_t)c);
    if (w < 0) return;                            /* C1 নিয়ন্ত্রণ-অক্ষর */
    if (w == 0) {
        if (last_x >= 0 && last_y >= 0 && last_y < rows && last_x < cols) {
            struct cell *p = &grid[last_y][last_x];
            int i;
            for (i = 0; i < NCOMB; i++)
                if (!p->comb[i]) { if (c <= 0xFFFF) p->comb[i] = (unsigned short)c; break; }
            dirty[last_y] = 1;
            return;
        }
        w = 1;                                    /* আগে কোনো ঘর নেই — নিজেই এক ঘর */
    }
    if (cx >= cols) newline();
    if (w == 2 && cx == cols - 1) {               /* শেষ কলামে জায়গা নেই — পরের লাইনে */
        clear_cells(cy, cx, cols);
        newline();
    }
    set_cell(&grid[cy][cx], c, cur_fg, cur_bg);
    last_x = cx;
    last_y = cy;
    if (w == 2) set_cell(&grid[cy][++cx], WIDE_CONT, cur_fg, cur_bg);
    dirty[cy] = 1;
    if (++cx >= cols) newline();                  /* কার্নেলের কনসোলের মতো সাথে সাথে মোড়া */
}

static void put_char(unsigned char c) { put_cp(c); }

static void set_alt(int on)
{
    if (on == alt_active) return;
    if (on) {
        memcpy(alt_grid, grid, sizeof(grid));
        alt_cx = cx; alt_cy = cy;
        alt_active = 1;
        {
            int r;
            for (r = 0; r < rows; r++) clear_cells(r, 0, cols);
        }
        cx = cy = 0;
    } else {
        memcpy(grid, alt_grid, sizeof(grid));
        cx = alt_cx; cy = alt_cy;
        alt_active = 0;
    }
    view = 0;
    mark_all();
}

/* ---------- ANSI পার্সার ---------- */
static int esc_state;                   /* 0 সাধারণ, 1 ESC পাওয়া, 2 CSI */
static int params[16], nparams, priv;

static int param(int i, int def) { return (i < nparams && params[i] > 0) ? params[i] : def; }

static void sgr(void)
{
    int i;
    if (nparams == 0) { nparams = 1; params[0] = 0; }
    for (i = 0; i < nparams; i++) {
        int p = params[i];
        unsigned char t;
        if (p == 0) {
            if (reverse) { t = cur_fg; cur_fg = cur_bg; cur_bg = t; reverse = 0; }
            cur_fg = 7; cur_bg = 0;
        } else if (p == 1) cur_fg |= 8;
        else if (p == 22) cur_fg &= 7;
        else if (p == 7 || p == 27) {
            if ((p == 7) != reverse) { t = cur_fg; cur_fg = cur_bg; cur_bg = t; reverse = p == 7; }
        } else if (p >= 30 && p <= 37) cur_fg = (unsigned char)((cur_fg & 8) | ansi_to_vga[p - 30]);
        else if (p >= 90 && p <= 97) cur_fg = (unsigned char)(8 | ansi_to_vga[p - 90]);
        else if (p == 39) cur_fg = 7;
        else if (p >= 40 && p <= 47) cur_bg = ansi_to_vga[p - 40];
        else if (p >= 100 && p <= 107) cur_bg = (unsigned char)(8 | ansi_to_vga[p - 100]);
        else if (p == 49) cur_bg = 0;
    }
}

static void csi(char c)
{
    int i;
    dirty[cy] = 1;
    if (c != 'm') last_x = last_y = -1;           /* ধাপ ৪০ঙ: কার্সর সরলে চিহ্ন আর আগের ঘরে নয় */
    if (priv) {
        for (i = 0; i < (nparams ? nparams : 1); i++) {
            int p = nparams ? params[i] : 0, on = c == 'h';
            if (c != 'h' && c != 'l') break;
            if (p == 25) cursor_hidden = !on;
            else if (p == 1049 || p == 1047 || p == 47) {
                if (p == 1049 && on) { saved_cx = cx; saved_cy = cy; }
                set_alt(on);
                if (p == 1049 && !on) { cx = saved_cx; cy = saved_cy; }
            }
            else if (p == 1000) mouse_mode = on ? mouse_mode | 1 : mouse_mode & ~1;
            else if (p == 1002) mouse_mode = on ? mouse_mode | 2 : mouse_mode & ~2;
            else if (p == 1003) mouse_mode = on ? mouse_mode | 4 : mouse_mode & ~4;
            else if (p == 1006) mouse_mode = on ? mouse_mode | 8 : mouse_mode & ~8;
        }
        return;
    }
    switch (c) {
    case 'H': case 'f':
        cy = param(0, 1) - 1; cx = param(1, 1) - 1; break;
    case 'A': cy -= param(0, 1); break;
    case 'B': cy += param(0, 1); break;
    case 'C': cx += param(0, 1); break;
    case 'D': cx -= param(0, 1); break;
    case 'G': cx = param(0, 1) - 1; break;
    case 'd': cy = param(0, 1) - 1; break;
    case 'J': {
        int mode = nparams ? params[0] : 0, r;
        if (mode == 2 || mode == 3) for (r = 0; r < rows; r++) clear_cells(r, 0, cols);
        else if (mode == 1) { for (r = 0; r < cy; r++) clear_cells(r, 0, cols); clear_cells(cy, 0, cx + 1); }
        else { clear_cells(cy, cx, cols); for (r = cy + 1; r < rows; r++) clear_cells(r, 0, cols); }
        break;
    }
    case 'K': {
        int mode = nparams ? params[0] : 0;
        if (mode == 2) clear_cells(cy, 0, cols);
        else if (mode == 1) clear_cells(cy, 0, cx + 1);
        else clear_cells(cy, cx, cols);
        break;
    }
    case 'm': sgr(); break;
    case 's': saved_cx = cx; saved_cy = cy; break;
    case 'u': cx = saved_cx; cy = saved_cy; break;
    case 'n':
        if (param(0, 0) == 6) {                   /* কার্সর কোথায়? */
            char b[32];
            snprintf(b, sizeof(b), "\x1b[%d;%dR", cy + 1, cx + 1);
            pty_puts(b);
        }
        break;
    }
    if (cx < 0) cx = 0;
    if (cy < 0) cy = 0;
    if (cx >= cols) cx = cols - 1;
    if (cy >= rows) cy = rows - 1;
    dirty[cy] = 1;
}

/* ধাপ ৪০ঙ: UTF-8 জোড়া লাগানো */
static int u8_need;
static uint32_t u8_cp, u8_min;

static void feed(unsigned char c)
{
    if (u8_need) {
        if ((c & 0xC0) == 0x80) {
            u8_cp = (u8_cp << 6) | (c & 0x3F);
            if (--u8_need == 0) {
                if (u8_cp < u8_min || u8_cp > 0x10FFFF || (u8_cp >= 0xD800 && u8_cp <= 0xDFFF)) u8_cp = 0xFFFD;
                put_cp(u8_cp);
            }
            return;
        }
        u8_need = 0;
        put_cp(0xFFFD);                           /* অসম্পূর্ণ — তারপর এই বাইট সাধারণভাবে */
    }
    if (esc_state == 1) {
        if (c == '[') { esc_state = 2; nparams = 0; priv = 0; memset(params, 0, sizeof(params)); return; }
        if (c == '7') { saved_cx = cx; saved_cy = cy; }
        else if (c == '8') { cx = saved_cx; cy = saved_cy; dirty[cy] = 1; }
        esc_state = 0;
        return;
    }
    if (esc_state == 2) {
        if (c == '?') { priv = 1; return; }
        if (c >= '0' && c <= '9') {
            if (nparams == 0) nparams = 1;
            params[nparams - 1] = params[nparams - 1] * 10 + (c - '0');
            return;
        }
        if (c == ';') {
            if (nparams == 0) nparams = 1;
            if (nparams < 16) nparams++;
            return;
        }
        esc_state = 0;
        csi((char)c);
        return;
    }
    switch (c) {
    case 0x1b: esc_state = 1; break;
    case '\n': dirty[cy] = 1; newline(); last_x = last_y = -1; break;
    case '\r': dirty[cy] = 1; cx = 0; last_x = last_y = -1; break;
    case '\b': if (cx > 0) cx--; dirty[cy] = 1; last_x = last_y = -1; break;
    case '\t': do put_char(' '); while (cx % 8 && cx < cols); break;
    case '\a': case 0: break;
    default:
        if (c >= 0x80) {                          /* ধাপ ৪০ঙ: UTF-8-এর প্রথম বাইট */
            if (c >= 0xC2 && c <= 0xDF) { u8_need = 1; u8_cp = c & 0x1F; u8_min = 0x80; }
            else if (c >= 0xE0 && c <= 0xEF) { u8_need = 2; u8_cp = c & 0x0F; u8_min = 0x800; }
            else if (c >= 0xF0 && c <= 0xF4) { u8_need = 3; u8_cp = c & 0x07; u8_min = 0x10000; }
            else put_cp(0xFFFD);
        } else if (c >= 32) put_char(c);
        break;
    }
}

/* ---------- আঁকা ---------- */

/* পর্দার সারি r-এ কোন লাইন দেখাবো (view অনুযায়ী): ইতিহাস বা গ্রিড */
static const struct cell *line_at(int r)
{
    int idx = r - view;
    if (idx >= 0) return grid[idx];
    idx = hist_n + idx;                           /* ঋণাত্মক → ইতিহাসের শেষ থেকে */
    if (idx < 0) return NULL;
    return hist[(hist_head + idx) % HISTORY];
}

static int in_sel(int x, int y)
{
    int a = sel_y0 * MAXCOLS + sel_x0, b = sel_y1 * MAXCOLS + sel_x1, p = y * MAXCOLS + x, t;
    if (!sel_on) return 0;
    if (a > b) { t = a; a = b; b = t; }
    return p >= a && p <= b;
}

/* ---------- ধাপ ৪০ঙ: Unicode আঁকা ---------- */

/* CP437 (PSF ফন্টের ক্রম) 128–255 → Unicode; উল্টো খুঁজে ঘরের অক্ষর ফন্টের index-এ */
static const unsigned short cp437_hi[128] = {
    0x00C7,0x00FC,0x00E9,0x00E2,0x00E4,0x00E0,0x00E5,0x00E7,0x00EA,0x00EB,0x00E8,0x00EF,0x00EE,0x00EC,0x00C4,0x00C5,
    0x00C9,0x00E6,0x00C6,0x00F4,0x00F6,0x00F2,0x00FB,0x00F9,0x00FF,0x00D6,0x00DC,0x00A2,0x00A3,0x00A5,0x20A7,0x0192,
    0x00E1,0x00ED,0x00F3,0x00FA,0x00F1,0x00D1,0x00AA,0x00BA,0x00BF,0x2310,0x00AC,0x00BD,0x00BC,0x00A1,0x00AB,0x00BB,
    0x2591,0x2592,0x2593,0x2502,0x2524,0x2561,0x2562,0x2556,0x2555,0x2563,0x2551,0x2557,0x255D,0x255C,0x255B,0x2510,
    0x2514,0x2534,0x252C,0x251C,0x2500,0x253C,0x255E,0x255F,0x255A,0x2554,0x2569,0x2566,0x2560,0x2550,0x256C,0x2567,
    0x2568,0x2564,0x2565,0x2559,0x2558,0x2552,0x2553,0x256B,0x256A,0x2518,0x250C,0x2588,0x2584,0x258C,0x2590,0x2580,
    0x03B1,0x00DF,0x0393,0x03C0,0x03A3,0x03C3,0x00B5,0x03C4,0x03A6,0x0398,0x03A9,0x03B4,0x221E,0x03C6,0x03B5,0x2229,
    0x2261,0x00B1,0x2265,0x2264,0x2320,0x2321,0x00F7,0x2248,0x00B0,0x2219,0x00B7,0x221A,0x207F,0x00B2,0x25A0,0x00A0
};

static int glyph_index(uint32_t c)
{
    int i;
    if (c < 0x80) return (int)c;
    if (shaped && c >= 0x100) return (int)c;      /* TTF: rozft_cell ২৫৬-এর ওপরে Unicode নেয় */
    for (i = 0; i < 128; i++) if (cp437_hi[i] == c) return 128 + i;
    return '?';
}

static int is_bn(uint32_t c) { return (c >= 0x0980 && c <= 0x09FF) || c == 0x0964 || c == 0x0965; }

static int utf8_put(uint32_t c, char *o)
{
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | (c >> 6)); o[1] = (char)(0x80 | (c & 0x3F)); return 2; }
    if (c < 0x10000) {
        o[0] = (char)(0xE0 | (c >> 12)); o[1] = (char)(0x80 | ((c >> 6) & 0x3F)); o[2] = (char)(0x80 | (c & 0x3F));
        return 3;
    }
    o[0] = (char)(0xF0 | (c >> 18)); o[1] = (char)(0x80 | ((c >> 12) & 0x3F));
    o[2] = (char)(0x80 | ((c >> 6) & 0x3F)); o[3] = (char)(0x80 | (c & 0x3F));
    return 4;
}

/* ঘরের অক্ষর আর চিহ্ন UTF-8-এ (o-তে অন্তত ১৬ বাইট); ২-ঘরের দ্বিতীয় ঘর = কিছু না */
static int cell_utf8(const struct cell *p, char *o)
{
    int n = 0, i;
    uint32_t c = p->ch;
    if (c == WIDE_CONT) return 0;
    n = utf8_put(c ? c : ' ', o);
    for (i = 0; i < NCOMB && p->comb[i]; i++) n += utf8_put(p->comb[i], o + n);
    return n;
}

/* ঘরের অক্ষর আর রং (নির্বাচন সহ; কার্সর বাদে) */
static void cell_look(const struct cell *ln, int x, int r, uint32_t *c, uint32_t *f, uint32_t *b)
{
    unsigned char fg = ln ? ln[x].fg : 7, bg = ln ? ln[x].bg : 0;
    *c = ln ? ln[x].ch : ' ';
    if (*c == 0) *c = ' ';
    *f = palette[fg & 15];
    *b = palette[bg & 15];
    if (in_sel(x, r)) { *f = GFX_WHITE; *b = GFX_RGB(85, 93, 80); }      /* Ebony */
}

/* সাজানো লেখা (চওড়া nat) avail পিক্সেলে — বেশি হলে চেপে (পাশাপাশি পিক্সেলের গড়); শুধু
 * [from, to) কলামগুলো পর্দায় */
static void bn_paint(const char *txt, int nat, int avail, uint32_t f, uint32_t b, int dx, int dy,
                     int from, int to)
{
    int tw = nat > avail ? nat : avail, X, Y;
    gfx_surface *t = gfx_surface_new(tw, ch);
    if (!t) return;
    gfx_fill_rect(t, 0, 0, tw, ch, b);
    gfx_text(t, font, nat >= avail ? 0 : (avail - nat) / 2, 0, txt, f);
    for (Y = 0; Y < ch; Y++) {
        int yy = dy + Y;
        if (yy < 0 || yy >= S->h) continue;
        for (X = from; X < to; X++) {
            int xx = dx + X, s0, s1, k;
            unsigned rr = 0, gg = 0, bb = 0;
            if (xx < 0 || xx >= S->w) continue;
            if (nat <= avail) { S->px[(size_t)yy * S->stride + xx] = t->px[(size_t)Y * t->stride + X]; continue; }
            s0 = (int)((long)X * nat / avail);
            s1 = (int)((long)(X + 1) * nat / avail);
            if (s1 <= s0) s1 = s0 + 1;
            for (k = s0; k < s1; k++) {
                uint32_t p = t->px[(size_t)Y * t->stride + k];
                rr += (p >> 16) & 255; gg += (p >> 8) & 255; bb += p & 255;
            }
            k = s1 - s0;
            S->px[(size_t)yy * S->stride + xx] = 0xFF000000u | ((rr / k) << 16) | ((gg / k) << 8) | (bb / k);
        }
    }
    gfx_surface_free(t);
}

/* x0..x1 ঘরের বাংলা একসাথে; কার্সর এর ভেতরে থাকলে সেই ঘরটা উল্টো রঙে আবার */
static void draw_bn_run(const struct cell *ln, int x0, int x1, int y, uint32_t f, uint32_t b, int curx)
{
    char txt[MAXCOLS * 16 + 1];
    int n = 0, x, nat, avail = (x1 - x0) * cw;
    for (x = x0; x < x1; x++) n += cell_utf8(&ln[x], txt + n);
    txt[n] = '\0';
    nat = gfx_text_width(font, txt);
    if (nat < 1) nat = 1;
    bn_paint(txt, nat, avail, f, b, PAD + x0 * cw, y, 0, avail);
    if (curx >= x0 && curx < x1)
        bn_paint(txt, nat, avail, palette[0], GFX_WHITE, PAD + x0 * cw, y, (curx - x0) * cw, (curx - x0 + 1) * cw);
}

static void draw_row(int r)
{
    const struct cell *ln = line_at(r);
    int x, y = PAD + r * ch, curx = -1;
    int cur_here = r == cy + view && view >= 0 && cy + view < rows && !cursor_hidden && !child_done;
    /* কার্সর: সামনে থাকলে ঝলকানো সাদা ভরা ঘর, পেছনে থাকলে ফাঁপা বাক্স */
    if (cur_here && focused && blink_on) curx = cx < cols ? cx : cols - 1;
    for (x = 0; x < cols; ) {
        uint32_t c, f, b;
        cell_look(ln, x, r, &c, &f, &b);
        if (shaped && ln && is_bn(c)) {           /* ধাপ ৪০ঙ: পাশাপাশি বাংলা ঘর একসাথে সাজিয়ে */
            int e = x + 1;
            while (e < cols) {
                uint32_t c2, f2, b2;
                cell_look(ln, e, r, &c2, &f2, &b2);
                if (!is_bn(c2) || f2 != f || b2 != b) break;
                e++;
            }
            draw_bn_run(ln, x, e, y, f, b, curx);
            x = e;
            continue;
        }
        if (x == curx) { f = palette[0]; b = GFX_WHITE; }
        if (c == WIDE_CONT) c = ' ';              /* আগের অর্ধেক মোছা হয়ে গেছে */
        if (c >= 0x80 && x + 1 < cols && ln && ln[x + 1].ch == WIDE_CONT) {   /* ২-ঘরের অক্ষর */
            gfx_fill_rect(S, PAD + x * cw, y, 2 * cw, ch, b);
            if (shaped) gfx_glyph(S, font, PAD + x * cw + cw / 2, y, (int)c, f, b);
            else gfx_glyph(S, font, PAD + x * cw, y, '?', f, b);
            x += 2;
            continue;
        }
        gfx_glyph(S, font, PAD + x * cw, y, glyph_index(c), f, b);
        x++;
    }
    if (cur_here && !focused) gfx_rect(S, PAD + cx * cw, y, cw, ch, palette[7]);
}

static void render(void)
{
    int r, y0 = -1, y1 = -1;
    for (r = 0; r < rows; r++) {
        if (!dirty[r]) continue;
        draw_row(r);
        dirty[r] = 0;
        if (y0 < 0) y0 = r;
        y1 = r;
    }
    if (y0 >= 0) gfx_present_rect(0, PAD + y0 * ch, gfx_width(), (y1 - y0 + 1) * ch);
}

static void full_redraw(void)
{
    gfx_fill_rect(S, 0, 0, gfx_width(), gfx_height(), palette[0]);
    mark_all();
    render();
    gfx_present();
}

/* ---------- মাপ ---------- */
static void resize_to_window(void)
{
    struct winsize ws;
    int nc = (gfx_width() - 2 * PAD) / cw, nr = (gfx_height() - 2 * PAD) / ch, r, x;
    if (nc < 10) nc = 10;
    if (nr < 3) nr = 3;
    if (nc > MAXCOLS) nc = MAXCOLS;
    if (nr > MAXROWS) nr = MAXROWS;
    /* নতুন কলাম ফাঁকা দিয়ে ভরা; সারি কমলে ওপরের লাইন ইতিহাসে */
    for (r = 0; r < MAXROWS; r++)
        for (x = (r < rows ? cols : 0); x < MAXCOLS; x++) {
            set_cell(&grid[r][x], ' ', 7, 0);
        }
    while (cy >= nr) {
        int k;
        push_history(0);
        for (k = 0; k < rows - 1; k++) memcpy(grid[k], grid[k + 1], sizeof(grid[k]));
        cy--;
    }
    last_x = last_y = -1;
    cols = nc;
    rows = nr;
    if (cx >= cols) cx = cols - 1;
    view = 0;
    ws.ws_row = (unsigned short)rows;
    ws.ws_col = (unsigned short)cols;
    ws.ws_xpixel = ws.ws_ypixel = 0;
    if (master >= 0) ioctl(master, TIOCSWINSZ, &ws);
    full_redraw();
}

/* ---------- কী → PTY ---------- */
static void send_key(int key, int mods)
{
    char b[16];
    const char *seq = NULL;
    int m = mods ? mods + 1 : 0;
    if (view && !(mods & GFX_MOD_SHIFT)) { view = 0; mark_all(); }
    if ((mods & GFX_MOD_SHIFT) && (key == GFX_KEY_PAGE_UP || key == GFX_KEY_PAGE_DOWN)) {
        view += key == GFX_KEY_PAGE_UP ? rows - 1 : -(rows - 1);
        if (view > hist_n) view = hist_n;
        if (view < 0) view = 0;
        mark_all();
        return;
    }
    if (key < 0x100) {
        char c = (char)key;
        pty_write(&c, 1);
        return;
    }
    switch (key) {
    case GFX_KEY_UP:    seq = "A"; break;
    case GFX_KEY_DOWN:  seq = "B"; break;
    case GFX_KEY_RIGHT: seq = "C"; break;
    case GFX_KEY_LEFT:  seq = "D"; break;
    case GFX_KEY_HOME:  seq = "H"; break;
    case GFX_KEY_END:   seq = "F"; break;
    }
    if (seq) {
        if (m) snprintf(b, sizeof(b), "\x1b[1;%d%s", m, seq);
        else snprintf(b, sizeof(b), "\x1b[%s", seq);
        pty_puts(b);
        return;
    }
    {
        int n = 0;
        switch (key) {
        case GFX_KEY_INSERT: n = 2; break;
        case GFX_KEY_DELETE: n = 3; break;
        case GFX_KEY_PAGE_UP: n = 5; break;
        case GFX_KEY_PAGE_DOWN: n = 6; break;
        case GFX_KEY_F5: n = 15; break;
        case GFX_KEY_F6: n = 17; break;
        case GFX_KEY_F7: n = 18; break;
        case GFX_KEY_F8: n = 19; break;
        case GFX_KEY_F9: n = 20; break;
        case GFX_KEY_F10: n = 21; break;
        case GFX_KEY_F11: n = 23; break;
        case GFX_KEY_F12: n = 24; break;
        }
        if (n) {
            if (m) snprintf(b, sizeof(b), "\x1b[%d;%d~", n, m);
            else snprintf(b, sizeof(b), "\x1b[%d~", n);
            pty_puts(b);
            return;
        }
        if (key >= GFX_KEY_F1 && key <= GFX_KEY_F4) {
            /* ধাপ ১৯ক: Shift/Ctrl/Alt থাকলে xterm-এর মতো ESC[1;<m>P (edit-এর Ctrl+F1) */
            if (m) snprintf(b, sizeof(b), "\x1b[1;%d%c", m, 'P' + (key - GFX_KEY_F1));
            else snprintf(b, sizeof(b), "\x1bO%c", 'P' + (key - GFX_KEY_F1));
            pty_puts(b);
        }
    }
}

/* ধাপ ৪০ঙ: বাংলা মোডে অভ্র — 1 = সামলানো হয়েছে। শব্দ বদলালে আগে পাঠানো বাংলার যত অক্ষর
 * (codepoint), ততবার Backspace — shell/edit/tty প্রতি Backspace-এ এক অক্ষর মোছে */
static int bangla_key(int key, int mods)
{
    int del = 0, n = 0, len;
    char ins[256];
    const char *p;
    if (key >= 0x100 || (mods & (GFX_MOD_CTRL | GFX_MOD_ALT)) || !rozbn_mode()) {
        rozbn_reset(&bcomp);
        bn_last[0] = '\0';
        return 0;
    }
    if (!rozbn_key(&bcomp, key, &del, ins, sizeof(ins))) { bn_last[0] = '\0'; return 0; }
    if (view) { view = 0; mark_all(); }
    len = (int)strlen(bn_last);
    if (del > 0 && del == len) {
        for (p = bn_last; *p; p++) if (((unsigned char)*p & 0xC0) != 0x80) n++;
    } else n = del;
    while (n-- > 0) pty_write("\b", 1);
    if (ins[0]) pty_write(ins, strlen(ins));
    snprintf(bn_last, sizeof(bn_last), "%s", ins);
    return 1;
}

/* ---------- মাউস ---------- */
static void mouse_report(int b, int x, int y, int press)
{
    char s[40];
    if (!(mouse_mode & 8)) return;                 /* শুধু SGR ভাষা (rozOS-এর প্রোগ্রাম এটাই চায়) */
    snprintf(s, sizeof(s), "\x1b[<%d;%d;%d%c", b, x + 1, y + 1, press ? 'M' : 'm');
    pty_puts(s);
}

static void copy_selection(void)
{
    FILE *f;
    int a, b, t, p;
    if (!sel_on) return;
    a = sel_y0 * MAXCOLS + sel_x0;
    b = sel_y1 * MAXCOLS + sel_x1;
    if (a > b) { t = a; a = b; b = t; }
    f = roz_private(CLIPFILE);
    if (!f) return;
    for (p = a; p <= b; p++) {
        int x = p % MAXCOLS, y = p / MAXCOLS;
        const struct cell *ln;
        if (x >= cols) continue;
        ln = line_at(y);
        if (ln) {                                 /* ধাপ ৪০ঙ: UTF-8-এ (চিহ্ন সহ) */
            char u[16];
            int k = cell_utf8(&ln[x], u);
            fwrite(u, 1, (size_t)k, f);
        } else fputc(' ', f);
        if (x == cols - 1 && p != b) {
            fputc('\n', f);
            p = (y + 1) * MAXCOLS - 1;
        }
    }
    fclose(f);
}

static void paste(void)
{
    FILE *f = fopen(CLIPFILE, "r");
    char b[256];
    size_t n;
    if (!f) return;
    while ((n = fread(b, 1, sizeof(b), f)) > 0) pty_write(b, n);
    fclose(f);
}

static void handle_mouse(const gfx_event *ev)
{
    int x = (ev->x - PAD) / cw, y = (ev->y - PAD) / ch;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= cols) x = cols - 1;
    if (y >= rows) y = rows - 1;
    if (ev->type == GFX_EV_MOUSE_WHEEL) {
        if (mouse_mode && view == 0) {
            mouse_report(ev->wheel < 0 ? 64 : 65, x, y, 1);
            return;
        }
        if (!alt_active) {
            view += ev->wheel < 0 ? 3 : -3;
            if (view > hist_n) view = hist_n;
            if (view < 0) view = 0;
            mark_all();
        }
        return;
    }
    if (mouse_mode && view == 0) {                 /* প্রোগ্রাম নিজে মাউস চায় (edit, help) */
        int b = ev->button == GFX_BUTTON_RIGHT ? 2 : ev->button == GFX_BUTTON_MIDDLE ? 1 : 0;
        if (ev->type == GFX_EV_MOUSE_DOWN) mouse_report(b, x, y, 1);
        else if (ev->type == GFX_EV_MOUSE_UP) mouse_report(b, x, y, 0);
        else if (ev->type == GFX_EV_MOUSE_MOVE && (ev->buttons & 1) && (mouse_mode & 6))
            mouse_report(32, x, y, 1);
        return;
    }
    /* নিজের নির্বাচন */
    if (ev->type == GFX_EV_MOUSE_DOWN && ev->button == GFX_BUTTON_LEFT) {
        sel_on = 0;
        sel_active = 1;
        sel_x0 = sel_x1 = x;
        sel_y0 = sel_y1 = y;
        mark_all();
    } else if (ev->type == GFX_EV_MOUSE_MOVE && sel_active) {
        if (x != sel_x1 || y != sel_y1) {
            sel_x1 = x; sel_y1 = y;
            sel_on = 1;
            mark_all();
        }
    } else if (ev->type == GFX_EV_MOUSE_UP && ev->button == GFX_BUTTON_LEFT) {
        sel_active = 0;
        if (sel_on) copy_selection();
    } else if (ev->type == GFX_EV_MOUSE_DOWN && ev->button == GFX_BUTTON_RIGHT) {
        if (sel_on) { sel_on = 0; mark_all(); }
        paste();
    }
}

/* ---------- শুরু ---------- */
static void start_child(const char *cmd)
{
    int slave;
    struct winsize ws;
    ws.ws_row = (unsigned short)rows;
    ws.ws_col = (unsigned short)cols;
    ws.ws_xpixel = ws.ws_ypixel = 0;
    if (openpty(&master, &slave, NULL, NULL, &ws) < 0) {
        perror("rozterm: openpty");
        exit(1);
    }
    child = fork();
    if (child == 0) {
        int fd;
        setsid();
        ioctl(slave, TIOCSCTTY, 0);
        dup2(slave, 0);
        dup2(slave, 1);
        dup2(slave, 2);
        for (fd = 3; fd < 256; fd++) close(fd);
        setenv("TERM", "rozos", 1);
        signal(SIGINT, SIG_DFL);
        if (cmd) execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        else execl("/bin/rozsh", "rozsh", "-l", (char *)NULL);
        _exit(127);
    }
    close(slave);
    {                                           /* ধাপ ৪১ঝ: লেখা আটকে থাকবে না (pend_add) */
        int fl = fcntl(master, F_GETFL);
        if (fl >= 0) fcntl(master, F_SETFL, fl | O_NONBLOCK);
    }
}

int main(int argc, char **argv)
{
    const char *cmd = NULL, *title = "Terminal";
    char tbuf[64];
    int i, running = 1;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-w")) wait_key = 1;
        else if (!strcmp(argv[i], "-e") && i + 1 < argc) cmd = argv[++i];
    }
    font = gfx_font_mono();                      /* ধাপ ২৩ক: JetBrains Mono (না থাকলে PSF) */
    if (!font) {
        fprintf(stderr, "rozterm: no font (/usr/share/fonts/rozos-mono-16.psf)\n");
        return 1;
    }
    cw = gfx_font_width(font);
    ch = gfx_font_height(font);
    shaped = gfx_font_is_ttf(font);              /* ধাপ ৪০ঙ */
    if (cmd) {
        snprintf(tbuf, sizeof(tbuf), "%.56s", cmd);
        title = tbuf;
    }
    if (gfx_init_window(title, 92 * cw + 2 * PAD, 28 * ch + 2 * PAD) < 0) {
        perror("rozterm: no screen");
        return 1;
    }
    if (!gfx_windowed()) {
        gfx_quit();
        fprintf(stderr, "rozterm: needs the desktop (rozwm) - run 'desktop'\n");
        return 1;
    }
    S = gfx_screen();
    cols = (gfx_width() - 2 * PAD) / cw;
    rows = (gfx_height() - 2 * PAD) / ch;
    if (cols > MAXCOLS) cols = MAXCOLS;
    if (rows > MAXROWS) rows = MAXROWS;
    {
        int r, x;
        for (r = 0; r < MAXROWS; r++) for (x = 0; x < MAXCOLS; x++) set_cell(&grid[r][x], ' ', 7, 0);
    }
    signal(SIGPIPE, SIG_IGN);
    start_child(cmd);
    full_redraw();

    while (running) {
        struct pollfd p[4];
        int np = 0, evfd[2], nev = gfx_event_fds(evfd, 2), k;
        gfx_event ev;
        for (k = 0; k < nev; k++) { p[np].fd = evfd[k]; p[np].events = POLLIN; p[np].revents = 0; np++; }
        if (!child_done) {
            p[np].fd = master;
            p[np].events = (short)(POLLIN | (pend_len > pend_off ? POLLOUT : 0));   /* ধাপ ৪১ঝ */
            p[np].revents = 0;
            np++;
        }
        /* ধাপ ১৪খ: সামনে থাকলে ৫০০ ms পরপর জেগে কার্সর ঝলকানো */
        {
            int tmo = -1;
            if (focused && !child_done && !cursor_hidden) {
                tmo = 500 - (int)(gfx_ticks_ms() - blink_at);
                if (tmo < 0) tmo = 0;
            }
            if (poll(p, (unsigned long)np, tmo) == 0 && tmo >= 0) {
                blink_on = !blink_on;
                blink_at = gfx_ticks_ms();
                if (cy + view < rows) dirty[cy + view] = 1;
            }
        }

        if (!child_done && (p[np - 1].revents & POLLOUT)) pend_flush();   /* ধাপ ৪১ঝ */
        if (!child_done && (p[np - 1].revents & (POLLIN | POLLHUP))) {
            unsigned char buf[4096];
            ssize_t n = read(master, buf, sizeof(buf));
            if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
                /* ধাপ ৪১ঝ: nonblocking — এখনো কিছু নেই */
            } else if (n > 0) {
                ssize_t j;
                if (view) { view = 0; mark_all(); }
                for (j = 0; j < n; j++) feed(buf[j]);
            } else {
                int st = 0;
                child_done = 1;
                waitpid(child, &st, 0);
                exit_status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
                if (!wait_key) running = 0;
                else {
                    const char *msg = "\r\n[finished - press any key to close]";
                    while (*msg) feed((unsigned char)*msg++);
                    gfx_set_title("finished - press a key");
                }
            }
        }
        while (gfx_poll_event(&ev, 0)) {
            switch (ev.type) {
            case GFX_EV_CLOSE:
                running = 0;
                break;
            case GFX_EV_KEY:
                if (child_done) { running = 0; break; }
                blink_on = 1;                            /* টাইপের সময় কার্সর সবসময় দেখা যায় */
                blink_at = gfx_ticks_ms();
                if (sel_on) { sel_on = 0; mark_all(); }
                if (rozbn_is_toggle_key(ev.key, ev.mods)) {      /* ধাপ ৪০ঙ: Ctrl+Space = বাংলা/ইংরেজি */
                    rozbn_reset(&bcomp);
                    bn_last[0] = '\0';
                    rozbn_toggle();
                    break;
                }
                if (bangla_key(ev.key, ev.mods)) break;
                send_key(ev.key, ev.mods);
                break;
            case GFX_EV_RESIZE:
                resize_to_window();
                break;
            case GFX_EV_FOCUS:
                focused = ev.key;
                rozbn_reset(&bcomp);                     /* ধাপ ৪০ঙ: অন্য জানালায় গেলে শব্দ শেষ */
                bn_last[0] = '\0';
                dirty[cy] = 1;
                break;
            default:
                if (child_done && ev.type == GFX_EV_MOUSE_DOWN) { running = 0; break; }
                if (ev.type == GFX_EV_MOUSE_DOWN) { rozbn_reset(&bcomp); bn_last[0] = '\0'; }   /* ধাপ ৪০ঙ */
                handle_mouse(&ev);
                break;
            }
        }
        render();
    }
    if (!child_done && child > 0) {
        kill(-child, SIGHUP);                     /* ভেতরের shell আর তার প্রোগ্রাম */
        kill(child, SIGHUP);
    }
    gfx_quit();
    return exit_status;
}
