/* rozOS — TTY: অক্ষর-গ্রিড, কার্সর, স্ক্রল ও রঙ
 *
 * সব লেখা প্রথমে একটা স্ট্যাটিক অক্ষর-গ্রিডে যায়, তারপর বেছে নেওয়া ব্যাকএন্ডে
 * (ফ্রেমবাফার বা VGA) আঁকা হয়। প্রতিটি অক্ষর serial-এও পাঠানো হয়, যাতে স্ক্রিন না
 * থাকলেও লগ হারায় না। heap ছাড়াই কাজ করে (ধাপ ৩-এর আগেও)।
 *
 * ধাপ ৭: স্ক্রিনের জন্য ছোট ANSI/VT100 escape-পার্সার (shell ও এডিটরের জন্য) —
 * কার্সর সরানো (H f A B C D G), মোছা (J K), রঙ (m), কার্সর লুকানো (?25l/h)।
 * serial-এ বাইটগুলো যেমন আছে তেমনই যায়, তাই হোস্টের টার্মিনাল নিজেই বোঝে।
 *
 * ধাপ ১২: alternate screen (ESC[?1049h/l, ?1047, ?47) — এডিটর আলাদা পর্দায় খোলে, বন্ধ
 * হলে আগের পর্দা হুবহু ফেরে; ESC 7 / ESC 8 আর CSI s / u (কার্সর রাখা/ফেরানো);
 * মাউস-মোড (?1000 ?1002 ?1003 ?1006) মনে রাখা — devfs PS/2 মাউসের ঘটনা তখন
 * xterm-এর SGR ভাষায় পাঠায়; ফ্রেমবাফারে মাউস-কার্সর (উল্টো রঙের ঘর)। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/console.h>
#include <rozos/serial.h>
#include <rozos/string.h>

/* সর্বোচ্চ গ্রিড: 3840x2160 স্ক্রিনে 8x16 ফন্টে 480x135 */
#define TTY_MAX_COLS 480
#define TTY_MAX_ROWS 135
#define TTY_TAB_WIDTH 8

struct tty_cell {
    char    ch;
    uint8_t fg;
    uint8_t bg;
    uint8_t reserved;
};

static struct tty_cell grid[TTY_MAX_COLS * TTY_MAX_ROWS];
static enum tty_backend backend = TTY_BACKEND_NONE;
static uint32_t n_cols, n_rows;
static uint32_t cur_col, cur_row;
static uint8_t  cur_fg = TTY_COLOR_LIGHT_GREY;
static uint8_t  cur_bg = TTY_COLOR_BLACK;
static int      cursor_hidden;            /* ধাপ ৭: ESC[?25l */
static int      reverse_video;            /* ধাপ ৭: ESC[7m */
/* ধাপ ১২ */
static struct tty_cell alt_saved[TTY_MAX_COLS * TTY_MAX_ROWS];
static int      alt_active;
static uint32_t alt_col, alt_row;
static uint8_t  alt_fg, alt_bg;
static uint32_t saved_col, saved_row;     /* ESC 7 / CSI s */
static int      mouse_mode;               /* TTY_MOUSE_* বিট */
static int      ptr_visible;
static uint32_t ptr_col, ptr_row;

/* ---------- ব্যাকএন্ড-নিরপেক্ষ আঁকা ---------- */

static void draw_cell(uint32_t col, uint32_t row)
{
    const struct tty_cell *c = &grid[row * n_cols + col];
    uint8_t fg = c->fg, bg = c->bg;
    if (ptr_visible && col == ptr_col && row == ptr_row) {
        fg = c->bg ^ 0x0F;                       /* ধাপ ১২: মাউস-কার্সরের ঘর উল্টো রঙে */
        bg = (uint8_t)(c->fg == c->bg ? TTY_COLOR_WHITE : c->fg);
        if (fg == bg) fg = TTY_COLOR_BLACK;
    }
    if (backend == TTY_BACKEND_FB) {
        fb_put_cell(col, row, c->ch, fg, bg);
    } else if (backend == TTY_BACKEND_VGA) {
        vga_put_cell(col, row, c->ch, fg, bg);
    }
}

static void draw_cursor(void)
{
    if (cursor_hidden) {
        return;
    }
    if (backend == TTY_BACKEND_FB) {
        fb_draw_cursor(cur_col, cur_row, cur_fg);
    } else if (backend == TTY_BACKEND_VGA) {
        vga_set_cursor(cur_col, cur_row);
    }
}

static void redraw_all(void)
{
    uint32_t r, c;
    for (r = 0; r < n_rows; r++) {
        for (c = 0; c < n_cols; c++) {
            draw_cell(c, r);
        }
    }
    draw_cursor();
}

static void clear_grid(void)
{
    uint32_t i;
    for (i = 0; i < n_cols * n_rows; i++) {
        grid[i].ch = ' ';
        grid[i].fg = cur_fg;
        grid[i].bg = cur_bg;
        grid[i].reserved = 0;
    }
    cur_col = 0;
    cur_row = 0;
}

static void use_backend(enum tty_backend b, uint32_t cols, uint32_t rows)
{
    backend = b;
    n_cols = (cols > TTY_MAX_COLS) ? TTY_MAX_COLS : cols;
    n_rows = (rows > TTY_MAX_ROWS) ? TTY_MAX_ROWS : rows;
    clear_grid();
    redraw_all();
}

/* ---------- পাবলিক ইন্টারফেস ---------- */

/* ধাপ ১৩: setfont-এর পর — নতুন কলাম/সারি, পর্দা মুছে নতুন করে */
void tty_font_changed(void)
{
    if (backend != TTY_BACKEND_FB && fb_is_ready() && fb_relayout()) {     /* ধাপ ৪২aw: বুটে ফ্রেমবাফার ছিল না, ড্রাইভার পরে দিল */
        use_backend(TTY_BACKEND_FB, fb_cols(), fb_rows());
        return;
    }
    if (backend == TTY_BACKEND_FB && fb_relayout()) {
        alt_active = 0;                       /* পুরোনো মাপের সংরক্ষিত পর্দা আর চলে না */
        fb_clear(cur_bg);
        use_backend(TTY_BACKEND_FB, fb_cols(), fb_rows());
    }
}

/* ধাপ ৪২aw: পর্দার মাপ বদলেছে (display.c)। একই কলাম/সারি হলে শুধু আঁকা; নইলে কার্সরের লাইনসহ নিচের যতটা আঁটে থাকে */
void tty_resized(void)
{
    uint32_t oc = n_cols, or = n_rows, nc = fb_cols(), nr = fb_rows(), r, c, from, cc = cur_col, cr = cur_row;
    if (backend != TTY_BACKEND_FB) {
        if (nc && nr) use_backend(TTY_BACKEND_FB, nc, nr);
        return;
    }
    if (nc > TTY_MAX_COLS) nc = TTY_MAX_COLS;
    if (nr > TTY_MAX_ROWS) nr = TTY_MAX_ROWS;
    if (!nc || !nr) return;
    if (nc != oc || nr != or) {
        memcpy(alt_saved, grid, sizeof(grid));   /* ধার: সংরক্ষিত পর্দা পুরোনো মাপের, আর চলে না */
        alt_active = 0;
        ptr_visible = 0;
        n_cols = nc;
        n_rows = nr;
        clear_grid();
        from = cr >= nr ? cr - nr + 1 : 0;
        for (r = 0; r < nr && r + from < or; r++)
            for (c = 0; c < nc && c < oc; c++) grid[r * nc + c] = alt_saved[(r + from) * oc + c];
        cur_row = cr - from;
        cur_col = cc < nc ? cc : nc - 1;
        saved_col = saved_row = 0;
    }
    tty_refresh();
}

/* ধাপ ১৩: গ্রাফিক্স প্রোগ্রাম শেষ হলে টেক্সট কনসোল ফেরত */
void tty_refresh(void)
{
    if (backend == TTY_BACKEND_FB) {
        fb_clear(cur_bg);
    }
    redraw_all();
}

void tty_init(void)
{
    if (fb_is_ready()) {
        use_backend(TTY_BACKEND_FB, fb_cols(), fb_rows());
    } else if (vga_is_ready()) {
        use_backend(TTY_BACKEND_VGA, VGA_COLS, VGA_ROWS);
    } else {
        backend = TTY_BACKEND_NONE;
        n_cols = 0;
        n_rows = 0;
    }
}

void tty_attach_vga(volatile void *virt_base)
{
    /* ফ্রেমবাফার থাকলে সেটাই প্রাধান্য পায়; VGA শুধু বিকল্প */
    if (vga_init(virt_base) && backend == TTY_BACKEND_NONE) {
        use_backend(TTY_BACKEND_VGA, VGA_COLS, VGA_ROWS);
    }
}

enum tty_backend tty_backend(void) { return backend; }
uint32_t tty_cols(void) { return n_cols; }
uint32_t tty_rows(void) { return n_rows; }

const char *tty_backend_name(void)
{
    switch (backend) {
    case TTY_BACKEND_FB:  return "framebuffer";
    case TTY_BACKEND_VGA: return "VGA text mode";
    default:              return "serial only";
    }
}

static void scroll_up(void)
{
    uint32_t i;
    memmove(&grid[0], &grid[n_cols], (size_t)n_cols * (n_rows - 1) * sizeof(grid[0]));
    for (i = 0; i < n_cols; i++) {
        struct tty_cell *c = &grid[(n_rows - 1) * n_cols + i];
        c->ch = ' ';
        c->fg = cur_fg;
        c->bg = cur_bg;
    }
    redraw_all();
}

static void newline(void)
{
    cur_col = 0;
    if (++cur_row >= n_rows) {
        cur_row = n_rows - 1;
        scroll_up();
    }
}

static void screen_putc(char c)
{
    uint32_t old_col = cur_col, old_row = cur_row;
    struct tty_cell *cell;

    if (backend == TTY_BACKEND_NONE) {
        return;
    }

    switch (c) {
    case '\n':
        newline();
        break;
    case '\r':
        cur_col = 0;
        break;
    case '\t':
        do {
            screen_putc(' ');
        } while (cur_col % TTY_TAB_WIDTH);
        return;
    case '\b':
        if (cur_col > 0) {
            cur_col--;
        }
        break;
    default:
        cell = &grid[cur_row * n_cols + cur_col];
        cell->ch = c;
        cell->fg = cur_fg;
        cell->bg = cur_bg;
        draw_cell(cur_col, cur_row);
        if (++cur_col >= n_cols) {
            newline();
        }
        break;
    }

    /* পুরনো জায়গার কার্সর মুছে নতুন জায়গায় আঁকা */
    if ((old_col != cur_col || old_row != cur_row) && old_row < n_rows) {
        draw_cell(old_col, old_row);
    }
    draw_cursor();
}

/* ---------- ধাপ ৭: ANSI escape sequence ---------- */

#define ANSI_MAX_PARAMS 8

static enum { ANSI_NORMAL, ANSI_ESC, ANSI_CSI } ansi_state;
static int ansi_params[ANSI_MAX_PARAMS];
static int ansi_nparams;
static int ansi_private;                  /* '?' */

/* ANSI রঙের ক্রম (কালো লাল সবুজ হলুদ নীল বেগুনি সায়ান সাদা) → VGA-র ক্রম */
static const uint8_t ansi_to_vga[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };

static void move_cursor(uint32_t col, uint32_t row)
{
    uint32_t oc = cur_col, orow = cur_row;
    if (n_cols == 0 || n_rows == 0) {
        return;
    }
    cur_col = col < n_cols ? col : n_cols - 1;
    cur_row = row < n_rows ? row : n_rows - 1;
    if (orow < n_rows && oc < n_cols) {
        draw_cell(oc, orow);
    }
    draw_cursor();
}

static void clear_cells(uint32_t from, uint32_t to)   /* গ্রিডের সূচক, [from, to) */
{
    uint32_t i;
    for (i = from; i < to && i < n_cols * n_rows; i++) {
        grid[i].ch = ' ';
        grid[i].fg = cur_fg;
        grid[i].bg = cur_bg;
        draw_cell(i % n_cols, i / n_cols);
    }
    draw_cursor();
}

/* ধাপ ১২: alternate screen — on: পর্দা (আর save_cursor হলে কার্সর) জমা রেখে খালি পর্দা;
 * off: জমা রাখা পর্দা হুবহু ফেরানো */
static void set_alt_screen(int on, int save_cursor)
{
    if (backend == TTY_BACKEND_NONE || on == alt_active) {
        return;
    }
    if (on) {
        memcpy(alt_saved, grid, (size_t)n_cols * n_rows * sizeof(grid[0]));
        alt_col = cur_col;
        alt_row = cur_row;
        alt_fg = cur_fg;
        alt_bg = cur_bg;
        alt_active = 1;
        clear_cells(0, n_cols * n_rows);
        (void)save_cursor;
    } else {
        memcpy(grid, alt_saved, (size_t)n_cols * n_rows * sizeof(grid[0]));
        alt_active = 0;
        cur_fg = alt_fg;
        cur_bg = alt_bg;
        cur_col = alt_col < n_cols ? alt_col : n_cols - 1;
        cur_row = alt_row < n_rows ? alt_row : n_rows - 1;
        redraw_all();
    }
}

static int param(int i, int def)
{
    return (i < ansi_nparams && ansi_params[i] > 0) ? ansi_params[i] : def;
}

static void apply_sgr(void)
{
    int i;
    if (ansi_nparams == 0) {
        ansi_params[0] = 0;
        ansi_nparams = 1;
    }
    for (i = 0; i < ansi_nparams; i++) {
        int p = ansi_params[i];
        uint8_t t;
        if (p == 0) {
            if (reverse_video) {
                reverse_video = 0;
            }
            cur_fg = TTY_COLOR_LIGHT_GREY;
            cur_bg = TTY_COLOR_BLACK;
        } else if (p == 1) {
            cur_fg |= 0x08;                       /* উজ্জ্বল */
        } else if (p == 7 || p == 27) {
            if ((p == 7) != reverse_video) {
                t = cur_fg; cur_fg = cur_bg; cur_bg = t;
                reverse_video = (p == 7);
            }
        } else if (p >= 30 && p <= 37) {
            cur_fg = (uint8_t)((cur_fg & 0x08) | ansi_to_vga[p - 30]);
        } else if (p >= 90 && p <= 97) {
            cur_fg = (uint8_t)(0x08 | ansi_to_vga[p - 90]);
        } else if (p == 39) {
            cur_fg = TTY_COLOR_LIGHT_GREY;
        } else if (p >= 40 && p <= 47) {
            cur_bg = ansi_to_vga[p - 40];
        } else if (p >= 100 && p <= 107) {
            cur_bg = (uint8_t)(0x08 | ansi_to_vga[p - 100]);
        } else if (p == 49) {
            cur_bg = TTY_COLOR_BLACK;
        }
    }
}

static void csi_command(char c)
{
    uint32_t pos = cur_row * n_cols + cur_col;

    if (ansi_private) {
        int i;
        if (c != 'l' && c != 'h') return;
        for (i = 0; i < (ansi_nparams ? ansi_nparams : 1); i++) {
            int p = ansi_params[i];
            if (p == 25) {
                cursor_hidden = (c == 'l');
                draw_cell(cur_col, cur_row);
                draw_cursor();
            } else if (p == 1049 || p == 1047 || p == 47) {
                set_alt_screen(c == 'h', p == 1049);
            } else if (p == 1000) {
                mouse_mode = c == 'h' ? (mouse_mode | TTY_MOUSE_CLICKS) : (mouse_mode & ~TTY_MOUSE_CLICKS);
            } else if (p == 1002) {
                mouse_mode = c == 'h' ? (mouse_mode | TTY_MOUSE_DRAG) : (mouse_mode & ~TTY_MOUSE_DRAG);
            } else if (p == 1003) {
                mouse_mode = c == 'h' ? (mouse_mode | TTY_MOUSE_MOTION) : (mouse_mode & ~TTY_MOUSE_MOTION);
            } else if (p == 1006) {
                mouse_mode = c == 'h' ? (mouse_mode | TTY_MOUSE_SGR) : (mouse_mode & ~TTY_MOUSE_SGR);
            }
        }
        return;
    }
    switch (c) {
    case 'H':
    case 'f':
        move_cursor((uint32_t)param(1, 1) - 1, (uint32_t)param(0, 1) - 1);
        break;
    case 'A':
        move_cursor(cur_col, cur_row >= (uint32_t)param(0, 1) ? cur_row - (uint32_t)param(0, 1) : 0);
        break;
    case 'B':
        move_cursor(cur_col, cur_row + (uint32_t)param(0, 1));
        break;
    case 'C':
        move_cursor(cur_col + (uint32_t)param(0, 1), cur_row);
        break;
    case 'D':
        move_cursor(cur_col >= (uint32_t)param(0, 1) ? cur_col - (uint32_t)param(0, 1) : 0, cur_row);
        break;
    case 'G':
        move_cursor((uint32_t)param(0, 1) - 1, cur_row);
        break;
    case 'J':
        if (ansi_nparams && ansi_params[0] == 2) {
            clear_cells(0, n_cols * n_rows);
        } else if (ansi_nparams && ansi_params[0] == 1) {
            clear_cells(0, pos + 1);
        } else {
            clear_cells(pos, n_cols * n_rows);
        }
        break;
    case 'K':
        if (ansi_nparams && ansi_params[0] == 2) {
            clear_cells(cur_row * n_cols, (cur_row + 1) * n_cols);
        } else if (ansi_nparams && ansi_params[0] == 1) {
            clear_cells(cur_row * n_cols, pos + 1);
        } else {
            clear_cells(pos, (cur_row + 1) * n_cols);
        }
        break;
    case 'm':
        apply_sgr();
        break;
    case 's':                                     /* ধাপ ১২: কার্সর রাখা/ফেরানো */
        saved_col = cur_col;
        saved_row = cur_row;
        break;
    case 'u':
        move_cursor(saved_col, saved_row);
        break;
    case 'd':                                     /* সারিতে যাওয়া (VPA) */
        move_cursor(cur_col, (uint32_t)param(0, 1) - 1);
        break;
    default:
        break;                                    /* অজানা — উপেক্ষা */
    }
}

/* ধাপ ৪০ঙ: পর্দার PSF ফন্টে শুধু ASCII/CP437 — UTF-8 অক্ষর (বাংলা ইত্যাদি) এলে তার জায়গায় '?'
 * (২-ঘরের অক্ষরে "??", ্ ু ঁ-এর মতো ০-চওড়া চিহ্নে কিছু না), যাতে কলাম libc-র wcwidth-এর সাথে
 * মেলে (edit, rozsh সেভাবেই গোনে)। তালিকাটা libc-র ছোট রূপ। serial আর bootlog-এ বাইট যেমন ছিল। */
static int u8_need;
static uint32_t u8_cp;

static int u8_zero_width(uint32_t c)
{
    return (c >= 0x0300 && c <= 0x036F) || c == 0x0981 || c == 0x09BC || (c >= 0x09C1 && c <= 0x09C4) ||
           c == 0x09CD || (c >= 0x09E2 && c <= 0x09E3) || c == 0x09FE || (c >= 0x0900 && c <= 0x0902) ||
           c == 0x093C || (c >= 0x0941 && c <= 0x0948) || c == 0x094D || (c >= 0x200B && c <= 0x200F) ||
           (c >= 0x20D0 && c <= 0x20F0) || (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF;
}

static int u8_wide(uint32_t c)
{
    return (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7A3) ||
           (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFF60) ||
           (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F300 && c <= 0x1F64F) || (c >= 0x1F900 && c <= 0x1F9FF) ||
           (c >= 0x20000 && c <= 0x3FFFD);
}

static void u8_show(uint32_t c)
{
    if (u8_zero_width(c)) return;
    screen_putc('?');
    if (u8_wide(c)) screen_putc('?');
}

static void ansi_feed(char c)
{
    unsigned char b = (unsigned char)c;
    if (u8_need) {                                /* ধাপ ৪০ঙ */
        if ((b & 0xC0) == 0x80) {
            u8_cp = (u8_cp << 6) | (b & 0x3F);
            if (--u8_need == 0) u8_show(u8_cp);
            return;
        }
        u8_need = 0;
        screen_putc('?');                         /* অসম্পূর্ণ — তারপর এই বাইট সাধারণভাবে */
    }
    switch (ansi_state) {
    case ANSI_NORMAL:
        if (c == 0x1B) {
            ansi_state = ANSI_ESC;
        } else if (b >= 0xC2 && b <= 0xF4) {      /* ধাপ ৪০ঙ: UTF-8-এর প্রথম বাইট */
            u8_need = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : 1;
            u8_cp = b & (b >= 0xF0 ? 0x07 : b >= 0xE0 ? 0x0F : 0x1F);
        } else if (b >= 0x80 && b <= 0xBF) {
            screen_putc('?');                     /* একা ধারাবাহিক বাইট */
        } else {
            screen_putc(c);
        }
        break;
    case ANSI_ESC:
        if (c == '[') {
            ansi_state = ANSI_CSI;
            ansi_nparams = 0;
            ansi_private = 0;
            memset(ansi_params, 0, sizeof(ansi_params));
        } else if (c == '7') {                    /* ধাপ ১২: DECSC / DECRC */
            saved_col = cur_col;
            saved_row = cur_row;
            ansi_state = ANSI_NORMAL;
        } else if (c == '8') {
            move_cursor(saved_col, saved_row);
            ansi_state = ANSI_NORMAL;
        } else {
            ansi_state = ANSI_NORMAL;             /* ESC + অন্য কিছু: উপেক্ষা */
        }
        break;
    case ANSI_CSI:
        if (c == '?') {
            ansi_private = 1;
        } else if (c >= '0' && c <= '9') {
            if (ansi_nparams == 0) {
                ansi_nparams = 1;
            }
            if (ansi_params[ansi_nparams - 1] < 10000) {
                ansi_params[ansi_nparams - 1] = ansi_params[ansi_nparams - 1] * 10 + (c - '0');
            }
        } else if (c == ';') {
            if (ansi_nparams == 0) {
                ansi_nparams = 1;
            }
            if (ansi_nparams < ANSI_MAX_PARAMS) {
                ansi_nparams++;
            }
        } else {
            ansi_state = ANSI_NORMAL;
            if (backend != TTY_BACKEND_NONE) {
                csi_command(c);
            }
        }
        break;
    }
}

/* ---------- ধাপ ২৪ক: শান্ত বুট ----------
 * বুটের সময় পর্দায় শুধু "Starting rozOS ... ....." — প্রতিটা [ OK ]-এর জন্য একটা বিন্দু।
 * সব লেখা serial-এ যায় আর bootlog বাফারে জমে (kmon "bootlog"); [WARN]/FAIL/PANIC লাইন
 * পর্দাতেও দেখায়। কমান্ড লাইনে "bootdebug" থাকলে আগের মতো সব দেখায়। */
static int quiet;
static int quiet_col;                     /* এই লাইনে বিন্দু/লেখা আছে কিনা */
static char qline[256];
static size_t qline_len;
static char bootlog[32768];
static size_t bootlog_len;
static int bootlog_closed;

static int qline_has(const char *w)
{
    size_t n = strlen(w), i;
    if (qline_len < n) return 0;
    for (i = 0; i + n <= qline_len; i++) {
        if (!memcmp(qline + i, w, n)) return 1;
    }
    return 0;
}

static void quiet_line_done(void)
{
    if (qline_has("[WARN]") || qline_has("FAIL") || qline_has("PANIC") || qline_has("[ERR")) {
        size_t i;
        uint8_t fg = cur_fg;
        if (quiet_col) ansi_feed('\n');
        cur_fg = TTY_COLOR_YELLOW;
        for (i = 0; i < qline_len; i++) ansi_feed(qline[i]);
        ansi_feed('\n');
        cur_fg = fg;
        quiet_col = 0;
    }
    qline_len = 0;
}

void tty_set_quiet(int q)
{
    if (quiet && !q) {
        qline_len = 0;
        quiet_col = 0;
    }
    quiet = q;
}

int tty_quiet(void) { return quiet; }

/* শান্ত অবস্থায় সরাসরি পর্দায় (serial/bootlog-এ নয়) */
void tty_screen_puts(const char *s)
{
    while (*s) {
        ansi_feed(*s);
        quiet_col = (*s != '\n');
        s++;
    }
}

void tty_quiet_dot(void)
{
    if (quiet) {
        ansi_feed('.');
        quiet_col = 1;
    }
}

const char *tty_bootlog(size_t *len)
{
    *len = bootlog_len;
    return bootlog;
}

void tty_bootlog_close(void) { bootlog_closed = 1; }

/* bootdebug: জমে থাকা লেখা পর্দায় আবার দেখানো */
void tty_bootlog_replay(void)
{
    size_t i;
    for (i = 0; i < bootlog_len; i++) ansi_feed(bootlog[i]);
}

void tty_putc(char c)
{
    serial_putc(c);
    if (!bootlog_closed && bootlog_len < sizeof(bootlog)) {
        bootlog[bootlog_len++] = c;
    }
    if (quiet) {
        if (c == '\n') {
            quiet_line_done();
        } else if (qline_len < sizeof(qline)) {
            qline[qline_len++] = c;
        }
        return;
    }
    ansi_feed(c);
}

void tty_write(const char *s, size_t n)
{
    while (n--) {
        tty_putc(*s++);
    }
}

/* ---------- ধাপ ১২: মাউস ---------- */

int tty_mouse_mode(void) { return mouse_mode; }

void tty_mouse_pointer(int visible, uint32_t col, uint32_t row)
{
    uint32_t oc = ptr_col, orow = ptr_row;
    int was = ptr_visible;
    if (backend != TTY_BACKEND_FB || n_cols == 0) {
        return;
    }
    if (col >= n_cols) col = n_cols - 1;
    if (row >= n_rows) row = n_rows - 1;
    ptr_visible = visible;
    ptr_col = col;
    ptr_row = row;
    if (was && (oc != col || orow != row || !visible) && orow < n_rows && oc < n_cols) {
        draw_cell(oc, orow);
        if (oc == cur_col && orow == cur_row) draw_cursor();
    }
    if (visible) {
        draw_cell(col, row);
    }
}

void tty_set_color(uint8_t fg, uint8_t bg)
{
    cur_fg = fg & 0x0F;
    cur_bg = bg & 0x0F;
}

void tty_clear(void)
{
    if (backend == TTY_BACKEND_NONE) {
        return;
    }
    clear_grid();
    redraw_all();
}
