/*
 * calendar — ঘড়িতে ক্লিক করলে ছোট ক্যালেন্ডার (ধাপ ২৮ক)
 *
 * ওপরে বড় করে এখনকার সময় আর তারিখ (/etc/rozos.conf-এর utc_offset অনুযায়ী, ডেস্কটপের
 * ঘড়ির মতো), নিচে মাসের ছক — আজকের দিন রঙিন। < > মাস বদলায়, Today আজকে ফেরে,
 * "Date & time settings..." = Settings > Date & Time। Esc বা q = বন্ধ।
 */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "rozgfx.h"
#include "rozui.h"

static long utc_offset(void)
{
    FILE *f = fopen("/etc/rozos.conf", "r");
    char line[128];
    long off = 0;
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "utc_offset=", 11)) {
            const char *p = line + 11;
            int sign = 1, hh = 0, mm = 0;
            if (*p == '-') { sign = -1; p++; } else if (*p == '+') p++;
            sscanf(p, "%d:%d", &hh, &mm);
            off = sign * (hh * 3600L + mm * 60L);
        }
    }
    fclose(f);
    return off;
}

static int days_in(int y, int m)       /* m 0-11 */
{
    static const int d[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (m == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return d[m];
}

static int weekday_of_first(int y, int m)   /* 0 = রবিবার */
{
    struct tm t;
    time_t tt;
    memset(&t, 0, sizeof(t));
    t.tm_year = y - 1900;
    t.tm_mon = m;
    t.tm_mday = 1;
    tt = timegm(&t);
    gmtime_r(&tt, &t);
    return t.tm_wday;
}

int main(void)
{
    ui_ctx ui;
    long off = utc_offset();
    int view_y = -1, view_m = 0;
    gfx_font *big;
    static const char *const wd[7] = { "Su", "Mo", "Tu", "We", "Th", "Fr", "Sa" };
    static const char *const mon[12] = { "January", "February", "March", "April", "May", "June", "July",
                                         "August", "September", "October", "November", "December" };
    if (gfx_init_window("Calendar", 320, 400) < 0) {
        perror("calendar: /dev/fb0");
        return 1;
    }
    ui_init(&ui);
    big = gfx_font_system(0, 34);
    ui.tick_ms = 1000;
    while (ui_run(&ui)) {
        const struct ui_theme *T = ui_theme_get();
        time_t now = time(NULL) + off;
        struct tm tm;
        char buf[80];
        int x0 = 14, y = 10, cw = (ui.w - 28) / 7, i, first, n, row, col;
        gmtime_r(&now, &tm);
        if (view_y < 0) { view_y = tm.tm_year + 1900; view_m = tm.tm_mon; }
        gfx_clear(ui.s, T->window_bg);
        strftime(buf, sizeof(buf), "%H:%M:%S", &tm);
        gfx_text(ui.s, big, x0, y, buf, T->text);
        strftime(buf, sizeof(buf), "%A, %d %B %Y", &tm);
        ui_label(ui.s, x0, y + 46, buf, T->text_dim);
        y += 78;
        gfx_hline(ui.s, x0, y, ui.w - 28, T->line);
        y += 8;
        snprintf(buf, sizeof(buf), "%s %d", mon[view_m], view_y);
        ui_label(ui.s, x0 + 4, y + 6, buf, T->text);
        if (ui_do_button(&ui, ui.w - 14 - 64, y, 30, 26, "<")) {
            if (--view_m < 0) { view_m = 11; view_y--; }
        }
        if (ui_do_button(&ui, ui.w - 14 - 30, y, 30, 26, ">")) {
            if (++view_m > 11) { view_m = 0; view_y++; }
        }
        y += 34;
        for (i = 0; i < 7; i++) ui_label_center(ui.s, x0 + i * cw, y, cw, 20, wd[i], T->text_dim);
        y += 22;
        first = weekday_of_first(view_y, view_m);
        n = days_in(view_y, view_m);
        for (i = 1; i <= n; i++) {
            int cell = first + i - 1, today = view_y == tm.tm_year + 1900 && view_m == tm.tm_mon && i == tm.tm_mday;
            row = cell / 7;
            col = cell % 7;
            snprintf(buf, sizeof(buf), "%d", i);
            if (today) gfx_fill_rect(ui.s, x0 + col * cw + 2, y + row * 28, cw - 4, 26, T->accent);
            ui_label_center(ui.s, x0 + col * cw, y + row * 28, cw, 26, buf, today ? T->window_bg : T->text);
        }
        y += 6 * 28 + 4;
        if (ui_do_button(&ui, x0, ui.h - 38, 70, 28, "Today")) {
            view_y = tm.tm_year + 1900;
            view_m = tm.tm_mon;
        }
        if (ui_do_button(&ui, ui.w - 14 - 190, ui.h - 38, 190, 28, "Date & time settings...")) {
            const char *argv[3] = { "settings", "time", NULL };
            ui_launch(argv, NULL);
        }
        if (ui.key == 'q' || ui.key == GFX_KEY_ESC) ui_quit(&ui);
    }
    gfx_quit();
    return 0;
}
