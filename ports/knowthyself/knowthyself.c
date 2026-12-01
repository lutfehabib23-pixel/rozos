/* Know Thyself 1.3 — rozOS সংস্করণ (rozOS.org)
 *
 * মূল প্রোগ্রাম: Lutfe Habib Tarun (২০০০)। Windows (Win32) সংস্করণ থেকে rozOS-এর
 * librozui + librozgfx-এ C99-এ নতুন করে লেখা — সব প্রশ্ন, উত্তর, কী আর ফলাফল আগের মতোই।
 *
 *   কী:  A B C D = উত্তর   Esc = প্রশ্ন বাদ/সামনে   P = আগের প্রশ্ন   F1 = সহায়তা
 *        Ctrl+O = চেহারা (rozOS dark / Default gray / White)   Ctrl+X বা Alt+F4 = বের হওয়া
 *
 *   বানানো (rozOS-এর ভেতরে):  make   (TCC)   বা   make CC=gcc
 *   লিংক: -lrozui -lrozgfx -lm
 */
#include <stdio.h>
#include <string.h>
#include <rozui.h>

#define APP_NAME  "Know Thyself"
#define QCOUNT    5
#define WIN_W     760
#define WIN_H     (540 + UI_MENUBAR_H)

static const char *QUESTIONS[QCOUNT] = {
    "Are you sensitive of any defect?",
    "Are you inclined to be self-appreciative?",
    "Do you suffer from lack of self-confidence?",
    "Do you feel strongly about social injustice?",
    "Are you touchy about your right?"
};
static const char *ANSWERS[4] = {
    "Not particularly", "To some extent", "No", "Yes"
};
static const char *RESULT_NORMAL   = "Thanks. You are a normal human being.";
static const char *RESULT_INFERIOR = "Sorry. You may have an inferiority complex.";

/* চেহারা: rozOS-এর গাঢ় থিম ডিফল্ট; আসল প্রোগ্রামের ধূসর আর সাদাও আছে (Ctrl+O) */
enum { DARK_THEME, DEFAULT_THEME, WHITE_THEME };
static int g_theme = DARK_THEME;

static int  g_current = 0;
static int  g_choices[QCOUNT] = { -1, -1, -1, -1, -1 };
static int  g_skipped[QCOUNT];
static int  g_finished = 0;
static int  g_summary_shown = 0;       /* Finish-এর সারাংশ একবার দেখানো হয়েছে */

static gfx_font *g_font, *g_title_font;
static int g_dirty;                    /* অবস্থা বদলেছে — আরেকটা ফ্রেম আঁকো */

/* ---------- রং (আসলটার bg/panel/fg/border, সাথে rozOS গাঢ়) ---------- */
static uint32_t rgb(int r, int g, int b) { return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b; }
static uint32_t bg(void)
{
    if (g_theme == DARK_THEME) return ui_theme_get()->window_bg;
    return g_theme == WHITE_THEME ? rgb(255, 255, 255) : rgb(224, 224, 224);
}
static uint32_t panel(void)
{
    if (g_theme == DARK_THEME) return ui_theme_get()->field;
    return g_theme == WHITE_THEME ? rgb(245, 245, 245) : rgb(210, 210, 210);
}
static uint32_t fg(void)      { return g_theme == DARK_THEME ? ui_theme_get()->text : rgb(20, 20, 20); }
static uint32_t dimc(void)    { return g_theme == DARK_THEME ? ui_theme_get()->text_dim : rgb(70, 70, 70); }
static uint32_t borderc(void) { return g_theme == DARK_THEME ? rgb(128, 128, 128) : rgb(90, 90, 90); }

/* ---------- গণনা ---------- */
static void count(int *normal, int *concern, int *skipped)
{
    int i;
    *normal = *concern = *skipped = 0;
    for (i = 0; i < QCOUNT; i++) {
        if (g_choices[i] == 0 || g_choices[i] == 2) (*normal)++;
        else if (g_choices[i] == 1 || g_choices[i] == 3) (*concern)++;
        else (*skipped)++;
    }
}

/* ---------- কাজ ---------- */
static void go_previous(void)
{
    g_dirty = 1;
    if (g_current > 0) { g_current--; g_finished = 0; }
}

static void choose(int c)
{
    g_dirty = 1;
    g_choices[g_current] = c;
    g_skipped[g_current] = 0;
    if (g_current < QCOUNT - 1) g_current++;
    else { g_finished = 1; g_summary_shown = 0; }
}

static void skip_question(void)          /* Esc */
{
    g_dirty = 1;
    g_skipped[g_current] = 1;
    if (g_current < QCOUNT - 1) g_current++;
}

static void show_summary(void)
{
    int normal, concern, skipped;
    char summary[400];
    g_finished = 1;
    count(&normal, &concern, &skipped);
    snprintf(summary, sizeof summary,
             "Assessment summary\n\nNormal responses: %d\nConcern responses: %d\nSkipped: %d\n\n"
             "This is a simple self-reflection questionnaire, not a clinical assessment.",
             normal, concern, skipped);
    ui_msgbox("Know Thyself \xe2\x80\x94 Result", summary, UI_MB_OK | UI_MB_INFO);
    g_summary_shown = 1;
}

static void next_or_finish(void)         /* Next/Finish বোতাম */
{
    g_dirty = 1;
    if (g_current < QCOUNT - 1) { g_skipped[g_current] = 1; g_current++; }
    else show_summary();
}

static void show_help(void)
{
    ui_msgbox("Know Thyself \xe2\x80\x94 General Form",
        "KNOW THYSELF \xe2\x80\x94 HELP\n\n"
        "COMMANDS\n"
        "F1              Help\n"
        "A / B / C / D   Select an answer\n"
        "Esc             Skip the current question / move forward\n"
        "P               Previous question\n"
        "Ctrl+O          Appearance options\n"
        "Ctrl+X          Exit\n"
        "Alt+F4          Exit\n\n"
        "ANSWER OPTIONS\n"
        "A  Not particularly\n"
        "B  To some extent\n"
        "C  No\n"
        "D  Yes\n\n"
        "ABOUT\n"
        "Know Thyself \xe2\x80\x94 Version 1.3 (rozOS edition)\n"
        "Original program: Lutfe Habib Tarun\n"
        "rozOS.org, 2000\n"
        "Freeware logical questionnaire.",
        UI_MB_OK | UI_MB_INFO);
}

static void show_web_help(void)
{
    ui_msgbox("Know Thyself \xe2\x80\x94 Help Page",
        "KNOW THYSELF \xe2\x80\x94 HELP PAGE\n\n"
        "This page describes the same keyboard commands in a simple document view.\n\n"
        "Exit: Ctrl+X, Alt+F4 or the window's close button\n"
        "Help: F1\n"
        "Previous question: P\n"
        "Next / skip question: Esc\n"
        "Answer: A, B, C or D\n"
        "Appearance: Ctrl+O (rozOS dark / Default gray / White)\n\n"
        "Product: Know Thyself\nVersion: 1.3 beta\n"
        "Released: 18 September, 2000\n"
        "Designed by Lutfe Habib Tarun.\n"
        "rozOS.org",
        UI_MB_OK | UI_MB_INFO);
}

static void show_options(ui_ctx *u)
{
    static const struct ui_menuitem items[] = {
        { "rozOS dark",   NULL, 1 },
        { "Default gray", NULL, 2 },
        { "White",        NULL, 3 },
        { "-",            NULL, 0 },
        { "Keep current", NULL, 4 },
    };
    int r = ui_popup_menu(items, 5, u->w / 2 - 70, u->h / 2 - 60);
    if (r == 1) g_theme = DARK_THEME;
    else if (r == 2) g_theme = DEFAULT_THEME;
    else if (r == 3) g_theme = WHITE_THEME;
}

static int confirm_exit(void)
{
    return ui_msgbox("Exit", "Do you really want to exit Know Thyself?",
                     UI_MB_YESNO | UI_MB_QUESTION) == UI_YES;
}

/* ---------- আঁকা ---------- */
static void text_in(gfx_surface *s, gfx_font *f, int x, int y, int w, int h, const char *t, uint32_t c, int center)
{
    int fh = f ? gfx_font_height(f) : 16;
    int tw = gfx_text_width(f, t);
    int tx = center ? x + (w - tw) / 2 : x;
    gfx_text(s, f, tx, y + (h - fh) / 2, t, c);
}

static void draw_box(gfx_surface *s, int x, int y, int w, int h, const char *l1, const char *l2)
{
    int fh = g_font ? gfx_font_height(g_font) : 16;
    gfx_fill_rect(s, x, y, w, h, panel());
    gfx_rect(s, x, y, w, h, borderc());
    if (l2) {
        gfx_text(s, g_font, x + 10, y + (h - 2 * fh - 4) / 2, l1, fg());
        gfx_text(s, g_font, x + 10, y + (h - 2 * fh - 4) / 2 + fh + 4, l2, fg());
    } else
        text_in(s, g_font, x + 10, y, w - 20, h, l1, fg(), 0);
}

static const struct ui_menuitem file_items[] = { { "Exit", "Ctrl+X", 1 } };
static const struct ui_menuitem view_items[] = { { "Appearance...", "Ctrl+O", 2 } };
static const struct ui_menuitem help_items[] = {
    { "Help", "F1", 3 }, { "Help page", NULL, 4 }
};
static const struct ui_menu menus[] = {
    { "File", file_items, 1 }, { "View", view_items, 1 }, { "Help", help_items, 2 }
};

int main(void)
{
    ui_ctx ui;
    ui_ctx *u = &ui;

    if (gfx_init_window(APP_NAME, WIN_W, WIN_H) < 0) {
        fprintf(stderr, "knowthyself: needs the rozOS desktop\n");
        return 1;
    }
    ui_init(u);
    ui_ask_before_close(u, 1);
    g_font = gfx_font_system(0, 16);
    g_title_font = gfx_font_system(0, 26);
    if (!g_title_font) g_title_font = g_font;

    while (ui_run(u)) {
        gfx_surface *s = u->s;
        int W = u->w, H = u->h, oy = UI_MENUBAR_H;
        int margin = 24, content = W - margin * 2, top = oy + 105;
        int bw = (content - 30) / 4, by = top + 150;
        int act = 0, i, key;
        char q[256], a[160], status[256], label[100];

        gfx_clear(s, bg());
        act = ui_menubar(u, 0, 0, W, menus, 3);

        /* পটভূমি: ফ্রেম, শিরোনাম, উপশিরোনাম, footer */
        gfx_rect(s, 18, oy + 18, W - 36, H - oy - 36, borderc());
        text_in(s, g_title_font, 30, oy + 32, W - 60, 38, "Know Thyself", fg(), 0);
        text_in(s, g_font, 30, oy + 72, W - 60, 23, "Version 1.3  |  rozOS.org", dimc(), 0);
        text_in(s, g_font, 24, H - 45, W - 48, 23,
                "rozOS.org     \xe2\x80\xa2     Freeware logical questionnaire", dimc(), 1);

        /* প্রশ্ন আর উত্তর */
        snprintf(q, sizeof q, "Question %d of %d", g_current + 1, QCOUNT);
        draw_box(s, margin, top, content, 58, q, QUESTIONS[g_current]);
        if (g_choices[g_current] >= 0)
            snprintf(a, sizeof a, "Your answer: %c \xe2\x80\x94 %s", 'A' + g_choices[g_current], ANSWERS[g_choices[g_current]]);
        else if (g_skipped[g_current]) snprintf(a, sizeof a, "Your answer: Skipped");
        else snprintf(a, sizeof a, "Your answer: Not answered yet");
        draw_box(s, margin, top + 72, content, 58, a, NULL);

        /* উত্তরের বোতাম */
        for (i = 0; i < 4; i++) {
            snprintf(label, sizeof label, "[%c] %s", 'A' + i, ANSWERS[i]);
            if (ui_do_button(u, margin + i * (bw + 10), by, bw, 34, label)) choose(i);
        }
        /* Previous (প্রথম প্রশ্নে বন্ধ) আর Next/Finish */
        if (g_current > 0) {
            if (ui_do_button(u, margin, by + 55, 170, 32, "Previous question (P)")) go_previous();
        } else
            ui_button(s, margin, by + 55, 170, 32, "Previous question (P)", UI_DISABLED);
        if (ui_do_button(u, W - margin - 130, by + 55, 130, 32,
                         g_current == QCOUNT - 1 ? "Finish" : "Next  (Esc)"))
            next_or_finish();

        /* অবস্থা */
        if (g_finished) {
            int normal, concern, skipped;
            count(&normal, &concern, &skipped);
            if (!g_summary_shown && g_choices[QCOUNT - 1] >= 0)
                snprintf(status, sizeof status, "All five questions answered. Select Finish to view your summary.");
            else
                snprintf(status, sizeof status, "Completed. Normal responses: %d   Concern responses: %d   Skipped: %d",
                         normal, concern, skipped);
        } else if (g_choices[g_current] >= 0)
            snprintf(status, sizeof status, "%s",
                     (g_choices[g_current] == 0 || g_choices[g_current] == 2) ? RESULT_NORMAL : RESULT_INFERIOR);
        else if (g_skipped[g_current])
            snprintf(status, sizeof status, "This question was skipped.");
        else
            snprintf(status, sizeof status, "Choose A, B, C or D.  Esc: skip  |  P: previous  |  F1: help");
        draw_box(s, margin, by + 105, content, 50, status, NULL);

        /* মেনু আর কী */
        key = u->key;
        if (!act && key) {
            if (key == GFX_KEY_F1) act = 3;
            else if (key == GFX_KEY_ESC) skip_question();
            else if (key == 'p' || key == 'P') go_previous();
            else if (key >= 'a' && key <= 'd') choose(key - 'a');
            else if (key >= 'A' && key <= 'D') choose(key - 'A');
            else if (key == 24) act = 1;              /* Ctrl+X */
            else if (key == 15) act = 2;              /* Ctrl+O */
        }
        if (act == 1) u->closing = 1;
        else if (act == 2) { show_options(u); g_dirty = 1; }
        else if (act == 3) show_help();
        else if (act == 4) show_web_help();

        if (u->closing) {                               /* [X], Alt+F4, Ctrl+X */
            u->closing = 0;
            if (confirm_exit()) ui_quit(u);
            g_dirty = 1;
        }
        if (g_dirty) { g_dirty = 0; ui_redraw(u); }
    }
    gfx_quit();
    return 0;
}
