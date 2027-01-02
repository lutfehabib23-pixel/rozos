/* rozOS — settings: ডেস্কটপ আর সিস্টেমের সেটিং ও তথ্য (ধাপ ১৯চ)
 *
 *   settings [wallpaper|icons|system|performance|processes|disks|network|wifi|bluetooth|fonts|time|appearance]
 *            (আরও: startup, defaultapps, firewall — ধাপ ৩৯ঠ)
 *
 *   Wallpaper      /usr/share/images-এর ছবি থাম্বনেইলে, ক্লিকেই বসে; Browse..., None;
 *                  ধরন Stretch / Fill; শুরুতে লোগো (splash) চালু/বন্ধ → /etc/rozos.conf
 *                  (rozwm প্রতি সেকেন্ডে দেখে, তাই সাথে সাথে বদলায়)
 *   Desktop icons  Start মেনুর প্রোগ্রাম ডেস্কটপে যোগ, নিজের কমান্ড যোগ, মোছা — /home/Desktop-এর .app ফাইল
 *   System         rozOS সংস্করণ, চালু থাকার সময়, RAM (sysinfo), প্রসেস, CPU-র নাম আর কোর
 *   Performance    ধাপ ২০গ: মোট CPU আর প্রতিটা কোরের ব্যস্ততা (৬০ সেকেন্ডের গ্রাফ), মেমোরি, disk cache,
 *                  প্রসেস/থ্রেড, প্রতি সেকেন্ডে থ্রেড-বদল/syscall/interrupt, ডিস্ক আর নেটের গতি (rozos_sysstat)
 *   Processes      চলমান প্রসেস (rozos_proc_list), প্রতি সেকেন্ডে হালনাগাদ, End process
 *   Disks          mount করা ডিস্ক — মাপ, ব্যবহার, খালি (statvfs)
 *   Network        নেটওয়ার্ক কার্ড — ঠিকানা, MAC, প্যাকেট (rozos_netinfo)
 *   WiFi           ধাপ ৩৬ঘ: আশেপাশের WiFi, পাসওয়ার্ড দিয়ে যুক্ত হওয়া, সংরক্ষিত নেটওয়ার্ক ভুলে যাওয়া (rozwifid)
 *   Fonts          ধাপ ২৩ক: UI ফন্ট আর টার্মিনাল/Code ফন্ট, মাপ, নমুনা → /etc/rozos.conf;
 *                  ধাপ ২৩খ: বাংলা ফন্ট (bengali_font) বোতামে বদলায়
 *                  (ui_font, ui_font_size, mono_font, mono_font_size; নতুন খোলা জানালায় লাগে)
 *   Startup apps   ধাপ ৩৬ট: ডেস্কটপের সাথে চালু হওয়া প্রোগ্রাম (/usr/share/autostart, ~/.config/autostart)
 *                  চালু/বন্ধ — বন্ধ = চলে না (পেছনেও নয়) আর ওপরের বারে তার জিনিস দেখায় না; বন্ধ করলে
 *                  এখনই থামে, চালু করলে rozwm চালায়। ঘড়ি আর তারিখ সবসময় থাকে।
 *                  → $HOME/.config/autostart-disabled
 * ডেস্কটপে ডান-ক্লিক → "Change wallpaper..." / "Add icon..." / "Settings..." এটা খোলে। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <dirent.h>
#include <time.h>
#include <sys/time.h>                                  /* ধাপ ৪১জ */
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/fb.h>             /* ধাপ ৪২aw */
#include <sys/utsname.h>
#include <sys/sysinfo.h>
#include <sys/statvfs.h>
#include <arpa/inet.h>
#include <rozos.h>
#include <rozui.h>
#include <rozglyph.h>                                  /* ধাপ ৩৯ছ: আগের সংস্করণে ফেরার আইকন */
#include <rozlang.h>                                    /* ধাপ ৪০ড: help আর C reference-এর ভাষা */
#include <poll.h>
#include "../net/btproto.h"
#include "../net/wifiproto.h"                          /* ধাপ ৩৬ঘ */
#include <rozface.h>                         /* ধাপ ৪২aa */
#include <rozauth.h>                         /* ধাপ ৪২দ: ইউজারের হয়ে ঘড়ির কাজ */
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

#define DESKTOP_DIR roz_home("Desktop")          /* ধাপ ৪২ত */
#define IMAGES_DIR  "/usr/share/images"
#define APPS_DIR    "/usr/share/apps"
#define NAV_W       150
#define MAXIMG      64
#define MAXAPP      96
#define MAXROW      256         /* ধাপ ৩৬ভ: ১২৮ → ২৫৬ (কার্নেলের PROC_MAX ২৫৬) */

enum { S_WALL, S_ICONS, S_SYSTEM, S_PERF, S_PROC, S_DISKS, S_NET, S_WIFI, S_BT, S_FONTS, S_TIME, S_APPEAR, S_START, S_DEFAPPS, S_FW, S_ACCT, S_DISP, S_COUNT };   /* ৪২aw Display */   /* ৪২y Accounts */   /* ৩৯ঠ Firewall (শেষে — আগের নম্বর অপরিবর্তিত) */   /* ৩৮ঞ Default apps */   /* ৩৬ট Startup apps */   /* ৩৬ঘ WiFi */   /* ৩৫খ Bluetooth */   /* ২৩ক Fonts, ২৮ক Date & Time, ২০গ Performance, ৩২গ Appearance */
static const char *const sections[S_COUNT] = { "Wallpaper", "Desktop icons", "System", "Performance", "Processes", "Disks",
                                               "Network", "WiFi", "Bluetooth", "Fonts", "Date & Time", "Appearance",
                                               "Startup apps", "Default apps", "Firewall", "Accounts", "Display" };
static int section, nav_top;
static char status[200];

/* ================= /etc/rozos.conf ================= */

static void conf_get(const char *key, char *out, size_t size, const char *def)
{
    snprintf(out, size, "%s", def);
    roz_conf_get(key, out, size);                /* ধাপ ৪২ত: চেহারার সেটিং নিজেরটা, না থাকলে সিস্টেমের */
}

/* key=value বসানো/বদলানো; অন্য সব লাইন যেমন ছিল তেমন */
static int conf_set(const char *key, const char *value)
{
    char file[400], tmp[410];                    /* ধাপ ৪২ত: কার ফাইলে তা rozhome.h বলে */
    FILE *f, *o;
    char line[300];
    size_t kl = strlen(key);
    int done = 0;
    snprintf(file, sizeof(file), "%s", roz_conf_file(key));
    snprintf(tmp, sizeof(tmp), "%s.new", file);
    f = fopen(file, "r");
    o = fopen(tmp, "w");
    if (!o) { if (f) fclose(f); return -1; }
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            if (!strncmp(line, key, kl) && line[kl] == '=') {
                if (!done) fprintf(o, "%s=%s\n", key, value);
                done = 1;
            } else {
                fputs(line, o);
            }
        }
        fclose(f);
    }
    if (!done) fprintf(o, "%s=%s\n", key, value);
    if (fclose(o) != 0) return -1;
    unlink(file);
    return rename(tmp, file);
}

/* ================= Wallpaper ================= */

static char *imgs[MAXIMG];
static gfx_surface *thumbs[MAXIMG];
static int nimgs, thumbs_done;
static char cur_wall[200];
static int cur_fill, cur_splash;

static int is_picture(const char *n)
{
    static const char *const ext[] = { ".jpg", ".jpeg", ".png", ".bmp", ".gif", ".tga", ".ppm", ".webp" };   /* ধাপ ৪২থ: webp */
    const char *dot = strrchr(n, '.');
    size_t i;
    if (!dot) return 0;
    for (i = 0; i < sizeof(ext) / sizeof(ext[0]); i++) if (!strcasecmp(dot, ext[i])) return 1;
    return 0;
}

static int cmp_str(const void *a, const void *b) { return strcasecmp(*(char *const *)a, *(char *const *)b); }

static void read_wall_conf(void)
{
    char v[200];
    conf_get("wallpaper", cur_wall, sizeof(cur_wall), "");
    conf_get("wallpaper_style", v, sizeof(v), "stretch");
    cur_fill = !strcmp(v, "fill");
    conf_get("splash", v, sizeof(v), "/usr/share/images/rozos-boot.jpg");
    cur_splash = v[0] != '\0';
}

static void load_images(void)
{
    DIR *d = opendir(IMAGES_DIR);
    struct dirent *e;
    if (!d) return;
    while ((e = readdir(d)) && nimgs < MAXIMG) {
        if (!is_picture(e->d_name)) continue;
        imgs[nimgs] = (char *)malloc(strlen(IMAGES_DIR) + strlen(e->d_name) + 2);
        if (!imgs[nimgs]) break;
        sprintf(imgs[nimgs], "%s/%s", IMAGES_DIR, e->d_name);
        nimgs++;
    }
    closedir(d);
    qsort(imgs, (size_t)nimgs, sizeof(imgs[0]), cmp_str);
}

static gfx_surface *small_copy(const gfx_surface *img, int bw, int bh)
{
    int w = bw, h = bh;
    gfx_surface *t;
    if (img->w * bh > img->h * bw) h = img->h * bw / img->w; else w = img->w * bh / img->h;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    t = gfx_surface_new(w, h);
    if (t) gfx_blit_scaled(t, 0, 0, w, h, img);
    return t;
}

static int load_next_thumb(void)
{
    gfx_surface *img;
    if (thumbs_done >= nimgs) return 0;
    img = gfx_load_image(imgs[thumbs_done]);
    if (img) {
        thumbs[thumbs_done] = small_copy(img, 112, 70);
        gfx_surface_free(img);
    }
    thumbs_done++;
    return 1;
}

static void apply_wallpaper(const char *path)
{
    if (conf_set("wallpaper", path) == 0) {
        snprintf(cur_wall, sizeof(cur_wall), "%s", path);
        snprintf(status, sizeof(status), path[0] ? "Wallpaper: %s" : "Wallpaper: none (plain colour)", path);
    } else {
        snprintf(status, sizeof(status), "Cannot write %s: %s", roz_conf_file("wallpaper"), strerror(errno));
    }
}

static void page_wallpaper(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    int cols = (w - 10) / 124, i, gy = y + 36, rows;
    if (cols < 1) cols = 1;
    if (load_next_thumb()) ui_redraw(u);
    ui_label(u->s, x, y + 4, "Click a picture to use it as the desktop background:", T->text);
    for (i = 0; i < nimgs; i++) {
        int cx = x + (i % cols) * 124, cy = gy + (i / cols) * 104, sel = !strcmp(cur_wall, imgs[i]);
        const char *b = strrchr(imgs[i], '/');
        char name[16];
        if (cy + 100 > y + h - 120) break;
        if (sel) gfx_fill_rect(u->s, cx, cy, 120, 100, T->select);
        else if (ui_hover(u, cx, cy, 120, 100)) gfx_fill_rect(u->s, cx, cy, 120, 100, T->face_hover);
        ui_sunken(u->s, cx + 2, cy + 4, 116, 74, GFX_RGB(20, 20, 24));
        if (i < thumbs_done && thumbs[i])
            gfx_blit(u->s, cx + 4 + (112 - thumbs[i]->w) / 2, cy + 6 + (70 - thumbs[i]->h) / 2, thumbs[i], 0, 0, -1, -1);
        else ui_label_center(u->s, cx, cy + 6, 120, 70, i < thumbs_done ? "?" : "...", T->text_dim);
        snprintf(name, sizeof(name), "%s", b ? b + 1 : imgs[i]);
        if (strlen(b ? b + 1 : imgs[i]) > 14) { name[12] = '.'; name[13] = '.'; name[14] = '\0'; }
        ui_label_center(u->s, cx, cy + 80, 120, 18, name, T->text);
        if (ui_clicked(u, cx, cy, 120, 100)) apply_wallpaper(imgs[i]);
    }
    rows = y + h - 110;
    ui_separator(u->s, x, rows, w - 10);
    if (ui_do_button(u, x, rows + 10, 100, 26, "Browse...")) {
        char p[256];
        snprintf(p, sizeof(p), "%s", cur_wall[0] ? cur_wall : roz_home(""));
        if (ui_filedlg("Choose a picture", p, sizeof(p), 0)) apply_wallpaper(p);
    }
    if (ui_do_button(u, x + 110, rows + 10, 140, 26, "None (plain)")) apply_wallpaper("");
    ui_label(u->s, x, rows + 48, "Style:", T->text);
    {
        int fill = cur_fill;
        if (ui_do_radio(u, x + 60, rows + 46, "Stretch (fill the screen)", &fill, 0) ||
            ui_do_radio(u, x + 320, rows + 46, "Fill (keep the shape)", &fill, 1)) {
            cur_fill = fill;
            conf_set("wallpaper_style", fill ? "fill" : "stretch");
            snprintf(status, sizeof(status), "Style: %s", fill ? "fill" : "stretch");
        }
    }
    {
        int sp = cur_splash;
        if (ui_do_check(u, x, rows + 76, "Show the rozOS logo before the desktop starts", &sp)) {
            cur_splash = sp;
            conf_set("splash", sp ? "/usr/share/images/rozos-boot.jpg" : "");
            snprintf(status, sizeof(status), "Start logo %s", sp ? "on" : "off");
        }
    }
}

/* ================= Desktop icons ================= */

struct appent { char name[64], file[128]; };
static struct appent apps[MAXAPP], mine[MAXAPP];
static const char *app_names[MAXAPP], *mine_names[MAXAPP];
static int napps, nmine, app_sel = -1, app_top, mine_sel = -1, mine_top;
static char cust_name[48], cust_cmd[160];
static int cust_window = 1;

static void app_name_of(const char *path, char *out, size_t size)
{
    FILE *f = fopen(path, "r");
    char line[256];
    const char *b = strrchr(path, '/');
    snprintf(out, size, "%s", b ? b + 1 : path);
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "name:", 5)) {
            char *v = line + 5;
            while (*v == ' ') v++;
            v[strcspn(v, "\r\n")] = '\0';
            snprintf(out, size, "%s", v);
            break;
        }
    }
    fclose(f);
}

static int cmp_app(const void *a, const void *b) { return strcasecmp(((const struct appent *)a)->name, ((const struct appent *)b)->name); }

static int scan_apps(const char *dir, struct appent *list, const char **names)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int n = 0, i;
    if (!d) return 0;
    while ((e = readdir(d)) && n < MAXAPP) {
        size_t l = strlen(e->d_name);
        if (l < 5 || strcmp(e->d_name + l - 4, ".app")) continue;
        snprintf(list[n].file, sizeof(list[n].file), "%s/%s", dir, e->d_name);
        app_name_of(list[n].file, list[n].name, sizeof(list[n].name));
        n++;
    }
    closedir(d);
    qsort(list, (size_t)n, sizeof(list[0]), cmp_app);
    for (i = 0; i < n; i++) names[i] = list[i].name;
    return n;
}

static void rescan_icons(void)
{
    napps = scan_apps(APPS_DIR, apps, app_names);
    nmine = scan_apps(DESKTOP_DIR, mine, mine_names);
    if (mine_sel >= nmine) mine_sel = nmine - 1;
}

static int copy_file(const char *src, const char *dst)
{
    char buf[1024];
    size_t n;
    FILE *a = fopen(src, "rb"), *b;
    if (!a) return -1;
    b = fopen(dst, "wb");
    if (!b) { fclose(a); return -1; }
    while ((n = fread(buf, 1, sizeof(buf), a)) > 0) fwrite(buf, 1, n, b);
    fclose(a);
    return fclose(b);
}

static void page_icons(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    int lw = (w - 30) / 2, lh = h - 200;
    ui_label(u->s, x, y + 4, "Programs (Start menu):", T->text);
    ui_label(u->s, x + lw + 20, y + 4, "Your icons on the desktop:", T->text);
    ui_do_list(u, x, y + 24, lw, lh, app_names, napps, &app_sel, &app_top);
    ui_do_list(u, x + lw + 20, y + 24, lw, lh, mine_names, nmine, &mine_sel, &mine_top);
    if (ui_do_button(u, x, y + 30 + lh, 150, 26, "Add to desktop") && app_sel >= 0) {
        char dst[256];
        const char *b = strrchr(apps[app_sel].file, '/');
        roz_home_dir("Desktop");
        snprintf(dst, sizeof(dst), "%s/%s", DESKTOP_DIR, b ? b + 1 : apps[app_sel].file);
        if (copy_file(apps[app_sel].file, dst) == 0) snprintf(status, sizeof(status), "Added %s to the desktop", apps[app_sel].name);
        else snprintf(status, sizeof(status), "Cannot write %s", dst);
        rescan_icons();
    }
    if (ui_do_button(u, x + lw + 20, y + 30 + lh, 150, 26, "Remove") && mine_sel >= 0) {
        snprintf(status, sizeof(status), "Removed %s", mine[mine_sel].name);
        unlink(mine[mine_sel].file);
        rescan_icons();
    }
    {
        int cy = y + 70 + lh;
        ui_separator(u->s, x, cy - 6, w - 10);
        ui_label(u->s, x, cy + 4, "Your own program:   name", T->text);
        ui_do_textbox(u, x + 200, cy, 200, cust_name, sizeof(cust_name));
        ui_label(u->s, x, cy + 36, "command (e.g. snake, or ~/bin/hello)", T->text);
        ui_do_textbox(u, x + 330, cy + 32, w - 350, cust_cmd, sizeof(cust_cmd));
        ui_do_check(u, x, cy + 66, "It opens its own window (otherwise it runs in a terminal)", &cust_window);
        if (ui_do_button(u, x, cy + 94, 150, 26, "Add own icon")) {
            if (!cust_name[0] || !cust_cmd[0]) {
                snprintf(status, sizeof(status), "Give a name and a command first");
            } else {
                char dst[256], safe[48];
                int i;
                FILE *f;
                for (i = 0; cust_name[i] && i < (int)sizeof(safe) - 1; i++)
                    safe[i] = (cust_name[i] == '/' || cust_name[i] == ' ') ? '-' : cust_name[i];
                safe[i] = '\0';
                roz_home_dir("Desktop");
                snprintf(dst, sizeof(dst), "%s/%s.app", DESKTOP_DIR, safe);
                f = fopen(dst, "w");
                if (f) {
                    fprintf(f, "# rozOS desktop icon (Settings)\nname: %s\nrun: %s\nwindow: %s\n", cust_name, cust_cmd,
                            cust_window ? "yes" : "no");
                    fclose(f);
                    snprintf(status, sizeof(status), "Added %s to the desktop", cust_name);
                    cust_name[0] = cust_cmd[0] = '\0';
                } else {
                    snprintf(status, sizeof(status), "Cannot write %s", dst);
                }
                rescan_icons();
            }
        }
    }
}

/* ================= System ================= */

static void human(char *out, size_t size, unsigned long long bytes)
{
    if (bytes >= 1024ULL * 1024 * 1024) snprintf(out, size, "%.1f GiB", bytes / (1024.0 * 1024 * 1024));
    else if (bytes >= 1024ULL * 1024) snprintf(out, size, "%.1f MiB", bytes / (1024.0 * 1024));
    else snprintf(out, size, "%llu KiB", bytes / 1024);
}

static void bar(gfx_surface *s, int x, int y, int w, int h, unsigned long long used, unsigned long long total)
{
    const struct ui_theme *T = ui_theme_get();
    int fw = total ? (int)((double)used * (w - 4) / (double)total) : 0;
    ui_sunken(s, x, y, w, h, T->field);
    gfx_fill_rect(s, x + 2, y + 2, fw, h - 4, used * 10 > total * 9 ? GFX_RGB(210, 70, 60) : GFX_RGB(70, 150, 220));
}

static char cpu_name[64];                    /* ধাপ ২০গ: System আর Performance */
static void cpu_brand(char *out, size_t n);

static void page_system(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    struct utsname un;
    struct sysinfo si;
    char line[200], a[32], b[32], c[32];
    int yy = y + 4;
    time_t now = time(NULL);
    struct tm tm;
    char off[16], when[64];
    (void)h;
    /* ডেস্কটপের ঘড়ির মতো /etc/rozos.conf-এর utc_offset অনুযায়ী স্থানীয় সময় */
    conf_get("utc_offset", off, sizeof(off), "+00:00");
    {
        int sign = off[0] == '-' ? -1 : 1, hh = 0, mm = 0;
        sscanf(off + (off[0] == '+' || off[0] == '-'), "%d:%d", &hh, &mm);
        now += (time_t)sign * (hh * 3600 + mm * 60);
    }
    gmtime_r(&now, &tm);
    strftime(when, sizeof(when), "%A %d %B %Y, %H:%M:%S", &tm);
    if (uname(&un) == 0) {
        snprintf(line, sizeof(line), "%s %s (%s) on %s", un.sysname, un.release, un.machine, un.nodename);
        ui_label(u->s, x, yy, line, T->text);
        yy += 24;
    }
    snprintf(line, sizeof(line), "%s  (UTC%s)", when, off);
    ui_label(u->s, x, yy, line, T->text_dim);
    yy += 30;
    if (sysinfo(&si) == 0) {
        unsigned long long total = (unsigned long long)si.totalram * si.mem_unit,
                           freeb = (unsigned long long)si.freeram * si.mem_unit;
        snprintf(line, sizeof(line), "Running for %ldh %02ldm %02lds", si.uptime / 3600, si.uptime / 60 % 60, si.uptime % 60);
        ui_label(u->s, x, yy, line, T->text);
        yy += 34;
        ui_groupbox(u->s, x, yy, w - 10, 92, "Memory (RAM)");
        human(a, sizeof(a), total - freeb);
        human(b, sizeof(b), freeb);
        human(c, sizeof(c), total);
        snprintf(line, sizeof(line), "used %s   free %s   of %s  (%d%%)", a, b, c,
                 total ? (int)((total - freeb) * 100 / total) : 0);
        ui_label(u->s, x + 12, yy + 24, line, T->text);
        bar(u->s, x + 12, yy + 50, w - 34, 22, total - freeb, total);
        yy += 108;
        snprintf(line, sizeof(line), "Processes: %u", (unsigned)si.procs);
        ui_label(u->s, x, yy, line, T->text);
        yy += 24;
    }
    {
        /* ধাপ ২০গ: আসল কোর-সংখ্যা (আগে "one core" লেখা ছিল) */
        long cores = sysconf(_SC_NPROCESSORS_ONLN);
        if (!cpu_name[0]) cpu_brand(cpu_name, sizeof(cpu_name));
        snprintf(line, sizeof(line), "CPU: %s, %ld core%s in use", cpu_name, cores, cores == 1 ? "" : "s");
        ui_label(u->s, x, yy, line, T->text);
        yy += 34;
    }
    if (ui_do_button(u, x + 160, yy, 150, 28, "Performance...")) section = S_PERF;
    /* ধাপ ২১: ভার্সন, বিল্ড নম্বর, CPU-র নাম — About উইন্ডোতে */
    if (ui_do_button(u, x, yy, 150, 28, "About rozOS...")) {
        const char *argv[2];
        argv[0] = "about";
        argv[1] = NULL;
        ui_launch(argv, NULL);
    }
    {   /* ধাপ ৩৯ছ: আপডেটের আগের সংস্করণ রাখা থাকলে — আইকন (বোতাম নয়); নিশ্চিত করা rozupdate --rollback-এ */
        FILE *pf = fopen("/.rozprevious/.ROZPREVIOUS", "r");
        char ver[64] = "";
        if (pf) {
            int iy = yy + 44, iw = 420;
            if (fgets(ver, sizeof(ver), pf)) ver[strcspn(ver, "\n")] = 0;
            fclose(pf);
            if (ui_hover(u, x, iy, iw, 30)) gfx_fill_round_rect(u->s, x, iy, iw, 30, 5, T->face_hover);
            ug_glyph(u->s, UG_UNDO, x + 8, iy + 6, 18, T->accent);
            snprintf(line, sizeof(line), "Go back to the previous version (%s)", ver);
            ui_label(u->s, x + 34, iy + 7, line, T->text);
            if (ui_clicked(u, x, iy, iw, 30)) {
                const char *argv[3];
                argv[0] = "rozupdate";
                argv[1] = "--rollback";
                argv[2] = NULL;
                ui_launch(argv, NULL);
            }
        }
    }
}

/* ================= Performance (ধাপ ২০গ) =================
 * প্রতি সেকেন্ডে rozos_sysstat (syscall 512) পড়ে আগের বারের সাথে পার্থক্য: কোর-প্রতি ব্যস্ততা, মোট CPU,
 * মেমোরি, ডিস্ক/নেটের গতি, প্রতি সেকেন্ডে থ্রেড-বদল/syscall/interrupt। শেষ ৬০ সেকেন্ডের গ্রাফ। */

#define HIST 60
static struct rozos_sysstat st_now, st_prev;
static int st_have, st_ok = 1;
static long st_last;
static unsigned char hist_cpu[HIST], hist_mem[HIST];
static unsigned char hist_core[ROZOS_SYSSTAT_CPUS][HIST];
static int hist_n;
static int core_pct[ROZOS_SYSSTAT_CPUS], core_wait[ROZOS_SYSSTAT_CPUS], total_pct, total_wait;
static unsigned long long rate_switch, rate_sys, rate_irq, rate_dr, rate_dw, rate_rx, rate_tx, rate_wake, rate_apsys;
static void cpu_brand(char *out, size_t n)          /* about.c-র মতো (cpuid 0x80000002..4) */
{
    unsigned r[12], i, a, b, c, d;
    __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u), "c"(0));
    if (a < 0x80000004u) { snprintf(out, n, "x86-64 CPU"); return; }
    for (i = 0; i < 3; i++) {
        __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000002u + i), "c"(0));
        r[i * 4] = a; r[i * 4 + 1] = b; r[i * 4 + 2] = c; r[i * 4 + 3] = d;
    }
    {
        const char *s = (const char *)r;
        size_t k = 0;
        while (*s == ' ') s++;
        for (; k + 1 < n && *s && s < (const char *)r + 48; s++) out[k++] = *s;
        while (k && out[k - 1] == ' ') k--;
        out[k] = '\0';
    }
}

static void push_hist(unsigned char *h, int v)
{
    memmove(h, h + 1, HIST - 1);
    h[HIST - 1] = (unsigned char)(v < 0 ? 0 : v > 100 ? 100 : v);
}

static unsigned long long per_sec(unsigned long long now, unsigned long long prev, unsigned long long ms)
{
    return now >= prev && ms ? (now - prev) * 1000ULL / ms : 0;
}

static void sample_stats(void)
{
    unsigned i, n;
    unsigned long long ms, busy_sum = 0, all_sum = 0, wait_sum = 0;
    if (rozos_sysstat(&st_now) < 0) {
        st_ok = 0;
        return;
    }
    st_ok = 1;
    if (!cpu_name[0]) cpu_brand(cpu_name, sizeof(cpu_name));
    n = st_now.ncpu > ROZOS_SYSSTAT_CPUS ? ROZOS_SYSSTAT_CPUS : st_now.ncpu;
    if (st_have) {
        ms = st_now.uptime_ms - st_prev.uptime_ms;
        for (i = 0; i < n; i++) {
            unsigned long long b = st_now.cpu_busy_ms[i] - st_prev.cpu_busy_ms[i],
                               d = st_now.cpu_idle_ms[i] - st_prev.cpu_idle_ms[i];
            unsigned long long wt = st_now.cpu_wait_ms[i] - st_prev.cpu_wait_ms[i];
            core_pct[i] = b + d ? (int)(b * 100 / (b + d)) : 0;
            core_wait[i] = b + d ? (int)(wt * 100 / (b + d)) : 0;
            busy_sum += b;
            wait_sum += wt;
            all_sum += b + d;
            push_hist(hist_core[i], core_pct[i]);
        }
        total_pct = all_sum ? (int)(busy_sum * 100 / all_sum) : 0;
        total_wait = all_sum ? (int)(wait_sum * 100 / all_sum) : 0;
        rate_switch = per_sec(st_now.switches, st_prev.switches, ms);
        rate_sys = per_sec(st_now.syscalls, st_prev.syscalls, ms);
        rate_irq = per_sec(st_now.interrupts, st_prev.interrupts, ms);
        rate_wake = per_sec(st_now.wakeups, st_prev.wakeups, ms);
        rate_apsys = per_sec(st_now.ap_syscalls, st_prev.ap_syscalls, ms);
        rate_dr = per_sec(st_now.disk_read, st_prev.disk_read, ms);
        rate_dw = per_sec(st_now.disk_write, st_prev.disk_write, ms);
        rate_rx = per_sec(st_now.net_rx, st_prev.net_rx, ms);
        rate_tx = per_sec(st_now.net_tx, st_prev.net_tx, ms);
        push_hist(hist_cpu, total_pct);
        push_hist(hist_mem, st_now.mem_total ? (int)((st_now.mem_total - st_now.mem_free) * 100 / st_now.mem_total) : 0);
        if (hist_n < HIST) hist_n++;
    }
    st_prev = st_now;
    st_have = 1;
}

/* গ্রাফ: ডান দিকে নতুন, ০-১০০% */
static void graph(gfx_surface *s, int x, int y, int w, int h, const unsigned char *hv, int count, uint32_t col, uint32_t fill)
{
    const struct ui_theme *T = ui_theme_get();
    int i, px = -1, py = 0, gy;
    ui_sunken(s, x, y, w, h, T->field);
    /* ধাপ ৩৩গ: ঘরের রেখা থিমের পটভূমি আর লেখার মাঝামাঝি হালকা ধূসর (হালকা থিমে কালো নয়) */
    {
        uint32_t a = T->field, b = T->text_dim, gc;
        gc = GFX_RGB((GFX_R(a) * 5 + GFX_R(b)) / 6, (GFX_G(a) * 5 + GFX_G(b)) / 6, (GFX_B(a) * 5 + GFX_B(b)) / 6);
        for (gy = 1; gy < 4; gy++) gfx_fill_rect(s, x + 2, y + gy * h / 4, w - 4, 1, gc);
    }
    if (count > HIST) count = HIST;
    if (GFX_R(T->field) + GFX_G(T->field) + GFX_B(T->field) > 3 * 128)    /* ধাপ ৩৩গ: হালকা থিমে হালকা ভরাট */
        fill = GFX_RGB((GFX_R(col) * 3 + GFX_R(T->field) * 7) / 10, (GFX_G(col) * 3 + GFX_G(T->field) * 7) / 10,
                       (GFX_B(col) * 3 + GFX_B(T->field) * 7) / 10);
    for (i = HIST - count; i < HIST; i++) {
        int cx = x + 2 + (int)((long)(i) * (w - 5) / (HIST - 1));
        int cy = y + h - 3 - hv[i] * (h - 6) / 100;
        if (px >= 0) {
            int xx;
            for (xx = px + 1; xx <= cx; xx++) {
                int yy = py + (cy - py) * (xx - px) / (cx - px ? cx - px : 1);
                gfx_fill_rect(s, xx, yy, 1, y + h - 2 - yy, fill);
            }
            gfx_line(s, px, py, cx, cy, col);
        }
        px = cx;
        py = cy;
    }
}

static void rate_text(char *out, size_t n, unsigned long long bps)
{
    if (bps >= 1024ULL * 1024) snprintf(out, n, "%.1f MiB/s", bps / (1024.0 * 1024));
    else if (bps >= 1024) snprintf(out, n, "%.1f KiB/s", bps / 1024.0);
    else snprintf(out, n, "%llu B/s", bps);
}

static void page_performance(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    char line[200], a[32], b[32], c[32];
    unsigned i, n, cols, rows;
    int yy = y + 2, cw, ch, gw = w - 10;
    static const char *const mode[4] = { "one core", "programs on all cores, kernel on CPU 0",
                                         "smpidle - programs only on CPU 0", "nosmp - only CPU 0 started" };
    if (!st_have || u->now - st_last >= 1000) {
        sample_stats();
        st_last = u->now;
    }
    if (!st_ok) {
        ui_label(u->s, x, yy, "This kernel has no performance counters (syscall 512) - update rozOS.", T->text);
        return;
    }
    n = st_now.ncpu > ROZOS_SYSSTAT_CPUS ? ROZOS_SYSSTAT_CPUS : st_now.ncpu;

    /* --- CPU: মোট + ইতিহাস --- */
    snprintf(line, sizeof(line), "CPU  %d%%   %s", hist_n ? total_pct : 0, cpu_name);
    if (hist_n && total_wait > 0) {
        /* ধাপ ২০গ: কার্নেলের অপেক্ষাগুলো এখনো ঘুমায় না, ঘুরে দেখে (polling) — সেই অংশ আলাদা */
        char wt[48];
        snprintf(wt, sizeof(wt), "  (%d%% of it is waiting)", total_wait);
        strncat(line, wt, sizeof(line) - strlen(line) - 1);
    }
    ui_label(u->s, x, yy, line, T->text);
    yy += 20;
    snprintf(line, sizeof(line), "%u of %u cores online (%s)", st_now.online, st_now.ncpu, mode[st_now.smp_mode & 3]);
    ui_label(u->s, x, yy, line, T->text_dim);
    yy += 22;
    graph(u->s, x, yy, gw, 70, hist_cpu, hist_n, GFX_RGB(90, 170, 240), GFX_RGB(30, 70, 110));
    yy += 76;

    /* --- কোর-প্রতি ঘর: ৮টা পর্যন্ত এক সারিতে --- */
    cols = n > 8 ? 8 : (n ? n : 1);
    rows = (n + cols - 1) / cols;
    cw = gw / (int)cols;
    ch = rows > 2 ? 30 : 46;
    for (i = 0; i < n; i++) {
        int cx = x + (int)(i % cols) * cw, cy = yy + (int)(i / cols) * (ch + 4);
        graph(u->s, cx, cy, cw - 4, ch, hist_core[i], hist_n, GFX_RGB(90, 170, 240), GFX_RGB(30, 70, 110));
        if (hist_n && core_wait[i] > 0)
            snprintf(line, sizeof(line), "%u: %d%% (w %d)", i, core_pct[i], core_wait[i]);
        else
            snprintf(line, sizeof(line), "%u: %d%%", i, hist_n ? core_pct[i] : 0);
        gfx_text(u->s, NULL, cx + 4, cy + 3, line, T->text);   /* ধাপ ৩৬ঞ: মসৃণ UI ফন্ট (আগে PSF) */
    }
    yy += (int)rows * (ch + 4) + 6;

    /* --- মেমোরি (বাঁ) আর সিস্টেম (ডান) --- */
    {
        int half = gw / 2 - 4, gh = y + h - yy - 4, ly, rx = x + half + 8;
        unsigned long long used = st_now.mem_total - st_now.mem_free;
        if (gh < 150) gh = 150;
        ui_groupbox(u->s, x, yy, half, gh, "Memory");
        ly = yy + 22;
        human(a, sizeof(a), used);
        human(b, sizeof(b), st_now.mem_total);
        snprintf(line, sizeof(line), "%s of %s (%d%%)", a, b,
                 st_now.mem_total ? (int)(used * 100 / st_now.mem_total) : 0);
        ui_label(u->s, x + 10, ly, line, T->text);
        ly += 22;
        graph(u->s, x + 10, ly, half - 20, 40, hist_mem, hist_n, GFX_RGB(180, 120, 230), GFX_RGB(70, 45, 95));
        ly += 46;
        human(a, sizeof(a), st_now.mem_free);
        human(b, sizeof(b), st_now.mem_heap);
        snprintf(line, sizeof(line), "free %s   kernel %s", a, b);
        ui_label(u->s, x + 10, ly, line, T->text_dim);
        ly += 20;
        human(a, sizeof(a), st_now.mem_cache);
        human(c, sizeof(c), st_now.mem_dirty);
        snprintf(line, sizeof(line), "disk cache %s (to write %s)", a, c);
        ui_label(u->s, x + 10, ly, line, T->text_dim);

        ui_groupbox(u->s, rx, yy, half, gh, "System");
        ly = yy + 22;
        snprintf(line, sizeof(line), "up %lluh %02llum %02llus", st_now.uptime_ms / 3600000,
                 st_now.uptime_ms / 60000 % 60, st_now.uptime_ms / 1000 % 60);
        ui_label(u->s, rx + 10, ly, line, T->text);
        ly += 20;
        snprintf(line, sizeof(line), "%u processes, %u threads (%u kernel)", st_now.nproc, st_now.nthread,
                 st_now.nthread - st_now.nuser_thread);
        ui_label(u->s, rx + 10, ly, line, T->text);
        ly += 20;
        if (rate_apsys)                          /* ধাপ ২০চ */
            snprintf(line, sizeof(line), "%llu switches/s  %llu syscalls/s (%llu on own core)", rate_switch,
                     rate_sys, rate_apsys);
        else
            snprintf(line, sizeof(line), "%llu switches/s  %llu syscalls/s", rate_switch, rate_sys);
        ui_label(u->s, rx + 10, ly, line, T->text_dim);
        ly += 20;
        snprintf(line, sizeof(line), "%llu interrupts/s  %llu wake-ups/s", rate_irq, rate_wake);
        ui_label(u->s, rx + 10, ly, line, T->text_dim);
        ly += 20;
        rate_text(a, sizeof(a), rate_dr);
        rate_text(b, sizeof(b), rate_dw);
        snprintf(line, sizeof(line), "disk  read %s  write %s", a, b);
        ui_label(u->s, rx + 10, ly, line, T->text);
        ly += 20;
        rate_text(a, sizeof(a), rate_rx);
        rate_text(b, sizeof(b), rate_tx);
        snprintf(line, sizeof(line), "net   in %s  out %s", a, b);
        ui_label(u->s, rx + 10, ly, line, T->text);
    }
}

/* ================= Processes ================= */

struct prow { int pid, ppid, threads; char state[16], name[40]; unsigned long long ms, kib; int pct; };
static struct prow procs[MAXROW];
static char proc_lines[MAXROW][96];
static const char *proc_ptrs[MAXROW];
static int nprocs, proc_sel = -1, proc_top;
static long last_proc_read;
static int proc_sort;                    /* ধাপ ৩০গ: 0 PID, 1 CPU, 2 মেমরি, 3 নাম */

static int prow_cmp(const void *a, const void *b)
{
    const struct prow *x = a, *y = b;
    if (proc_sort == 1 && x->pct != y->pct) return y->pct - x->pct;
    if (proc_sort == 2 && x->kib != y->kib) return y->kib > x->kib ? 1 : -1;
    if (proc_sort == 3) { int c = strcmp(x->name, y->name); if (c) return c; }
    return x->pid - y->pid;
}

static void read_procs(void)
{
    static char buf[32768];                   /* ধাপ ৩৬ভ: ১৬ → ৩২ KiB (২৫৬ প্রসেস; কার্নেলের সীমাও ৩২ KiB) */
    char *line, *save;
    long n = rozos_proc_list(buf, sizeof(buf) - 1);
    int sel_pid = proc_sel >= 0 && proc_sel < nprocs ? procs[proc_sel].pid : -1, i;
    /* ধাপ ২০গ: CPU % = আগের পড়ার পরে কত ms CPU (সব থ্রেড) / কত ms সময় পেরোল (১০০% = এক কোর পুরো) */
    static int old_pid[MAXROW];
    static unsigned long long old_ms[MAXROW];
    static int nold;
    static long old_at;
    long now_ms;
    struct timespec ts;
    long elapsed;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    now_ms = (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    elapsed = old_at ? now_ms - old_at : 0;
    nold = nprocs;
    for (i = 0; i < nprocs; i++) { old_pid[i] = procs[i].pid; old_ms[i] = procs[i].ms; }
    old_at = now_ms;
    nprocs = 0;
    if (n < 0) return;
    buf[n] = '\0';
    for (line = strtok_r(buf, "\n", &save); line && nprocs < MAXROW; line = strtok_r(NULL, "\n", &save)) {
        struct prow *p = &procs[nprocs];
        if (sscanf(line, "%d %d %15s %llu %d %llu %39[^\n]", &p->pid, &p->ppid, p->state, &p->ms, &p->threads,
                   &p->kib, p->name) != 7) continue;
        p->pct = 0;
        for (i = 0; i < nold; i++) {
            if (old_pid[i] == p->pid && p->ms >= old_ms[i] && elapsed > 0) {
                p->pct = (int)((p->ms - old_ms[i]) * 100 / (unsigned long long)elapsed);
                break;
            }
        }
        nprocs++;
    }
    qsort(procs, (size_t)nprocs, sizeof(procs[0]), prow_cmp);   /* ধাপ ৩০গ: সাজানো */
    for (i = 0; i < nprocs; i++) {
        struct prow *p = &procs[i];
        snprintf(proc_lines[i], sizeof(proc_lines[0]), "%5d  %-16.16s %-9s %7llu.%01llu s %3d %7llu KiB %4d%%",
                 p->pid, p->name, p->state, p->ms / 1000, p->ms / 100 % 10, p->threads, p->kib, p->pct);
        proc_ptrs[i] = proc_lines[i];
    }
    proc_sel = -1;
    for (i = 0; i < nprocs; i++) if (procs[i].pid == sel_pid) proc_sel = i;
}

static void page_processes(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    if (u->now - last_proc_read >= 1000 || !nprocs) {
        read_procs();
        last_proc_read = u->now;
    }
    /* ধাপ ২৩ক: কলামগুলো স্পেস দিয়ে সাজানো — সমান-চওড়া ফন্টে; ধাপ ৩৩গ: মসৃণ (TTF mono, না থাকলে PSF) */
    gfx_text(u->s, gfx_font_mono(), x, y + 4, "  PID  NAME             STATE        CPU time THR      MEMORY   CPU", T->text_dim);
    ui_list_font(gfx_font_mono());
    ui_do_list(u, x, y + 24, w - 10, h - 80, proc_ptrs, nprocs, &proc_sel, &proc_top);
    ui_list_font(NULL);
    {
        /* ধাপ ৩০গ: End process (SIGTERM — প্রোগ্রাম গুছিয়ে বন্ধ হয়), Force end (SIGKILL — আটকে
         * থাকা প্রোগ্রামও সাথে সাথে), Delete কী = End process, Sort বোতাম */
        static const char *const sort_names[4] = { "Sort: PID", "Sort: CPU", "Sort: memory", "Sort: name" };
        int end = ui_do_button(u, x, y + h - 46, 120, 26, "End process");
        int force = ui_do_button(u, x + 128, y + h - 46, 110, 26, "Force end");
        if (u->key == GFX_KEY_DELETE && proc_sel >= 0) { u->key = 0; end = 1; }
        if (ui_do_button(u, x + 246, y + h - 46, 120, 26, sort_names[proc_sort])) {
            proc_sort = (proc_sort + 1) % 4;
            last_proc_read = 0;
        }
        if ((end || force) && proc_sel >= 0) {
            struct prow *p = &procs[proc_sel];
            char q[200];
            if (p->pid == 1) {
                ui_msgbox("Settings", "init (pid 1) keeps rozOS running - it cannot be ended.", UI_MB_OK | UI_MB_WARN);
            } else {
                int desk = !strcmp(p->name, "rozwm");
                snprintf(q, sizeof(q), "%s %s (pid %d)?\n%s", force ? "Force end" : "End", p->name, p->pid,
                         desk ? "This is the desktop - all windows close (it starts again)." :
                         force ? "It stops at once; unsaved work in it is lost." : "Unsaved work in it is lost.");
                if (ui_msgbox(force ? "Force end" : "End process", q, UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) {
                    if (kill(p->pid, force ? SIGKILL : SIGTERM) == 0)
                        snprintf(status, sizeof(status), "Sent %s to %s (%d)%s", force ? "SIGKILL" : "SIGTERM", p->name,
                                 p->pid, force ? "" : " - still there? use Force end");
                    else snprintf(status, sizeof(status), "Cannot end %d: %s", p->pid, strerror(errno));
                    last_proc_read = 0;
                }
            }
        } else if (end || force) {
            snprintf(status, sizeof(status), "Choose a process in the list first.");
        }
    }
    {
        char t[64];
        snprintf(t, sizeof(t), "%d processes", nprocs);
        ui_label(u->s, x + 376, y + h - 40, t, T->text_dim);
    }
}

/* ================= Disks ================= */

static void page_disks(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    static char buf[4096];
    char *line, *save;
    long n = rozos_mounts(buf, sizeof(buf) - 1);
    int yy = y + 4;
    if (n < 0) { ui_label(u->s, x, yy, "cannot read the mount list", T->text); return; }
    buf[n] = '\0';
    for (line = strtok_r(buf, "\n", &save); line && yy + 70 < y + h; line = strtok_r(NULL, "\n", &save)) {
        char dev[64], path[128], fs[32], kind[16] = "ram", label[64] = "-", t[260], a[32], b[32], c[32];
        const char *kname;
        struct statvfs v;
        unsigned long long total, freeb;
        if (sscanf(line, "%63s %127s %31s %15s %63[^\n]", dev, path, fs, kind, label) < 3) continue;
        if (statvfs(path, &v) < 0) continue;
        total = (unsigned long long)v.f_blocks * v.f_frsize;
        freeb = (unsigned long long)v.f_bfree * v.f_frsize;
        /* ধাপ ২৪ঘ: Windows-এর মতো পরিচয় — ভলিউমের নাম আর ডিস্কের ধরন */
        kname = !strcmp(kind, "nvme") ? "NVMe SSD" : !strcmp(kind, "sata") ? "SATA disk" :
                !strcmp(kind, "usb") ? "USB drive" : !strcmp(kind, "cd") ? "CD/DVD" :   /* ৪১ল */
                !strcmp(kind, "virtio") ? "Virtual disk" :   /* ৪২ট */
                !strcmp(kind, "rozos-usb") ? "rozOS pen drive - your files" :
                !strcmp(fs, "tmpfs") ? "RAM" : "memory";   /* ধাপ ৩৬ঞ: tmpfs-এর মাপ = পুরো RAM, তাই নাম RAM */
        snprintf(t, sizeof(t), "%s%s%s  -  %s  (%s, %s)%s", strcmp(label, "-") ? "\"" : "",
                 strcmp(label, "-") ? label : "", strcmp(label, "-") ? "\"  " : "", kname, path,
                 strcmp(dev, "-") ? dev : fs, v.f_flag & ST_RDONLY ? "  read-only" : "");
        ui_label(u->s, x, yy, t, T->text);
        /* ধাপ ২৪গ: ডিস্কে লেখা চালু/বন্ধ (NTFS সবসময় শুধু পড়া; "/" বদলানো যায় না) */
        if (strcmp(dev, "-") && strcmp(path, "/") && strcmp(path, "/boot") && strcmp(fs, "ntfs") && strcmp(kind, "cd") && strcmp(fs, "tmpfs") && strcmp(fs, "devfs")) {
            int ro = (v.f_flag & ST_RDONLY) != 0;
            if (ui_do_button(u, x + w - 170, yy - 4, 150, 24, ro ? "Allow writing" : "Make read-only")) {
                char q[200];
                snprintf(q, sizeof(q), ro ? "Allow writing to the whole disk of /dev/%s?\n"
                                            "Only do this if you are sure - it may belong to another OS."
                                          : "Make the whole disk of /dev/%s read-only?", dev);
                if (ui_msgbox("Disks", q, UI_MB_YESNO | (ro ? UI_MB_WARN : UI_MB_QUESTION)) == UI_YES &&
                    rozos_diskwrite(dev, ro) < 0) {
                    snprintf(q, sizeof(q), "Could not change /dev/%s:\n%s", dev,
                             errno == EBUSY ? "files are open on it - close them first" : strerror(errno));
                    ui_msgbox("Disks", q, UI_MB_OK | UI_MB_ERROR);
                }
            }
        } else if (!strcmp(fs, "ntfs")) {
            ui_label(u->s, x + w - 170, yy, "NTFS: read-only", T->text_dim);
        } else if (!strcmp(kind, "cd")) {        /* ধাপ ৪১ল */
            ui_label(u->s, x + w - 170, yy, "disc: read-only", T->text_dim);
        }
        human(a, sizeof(a), total - freeb);
        human(b, sizeof(b), freeb);
        human(c, sizeof(c), total);
        if (total) {
            snprintf(t, sizeof(t), "used %s, free %s of %s", a, b, c);
            ui_label(u->s, x + 16, yy + 20, t, T->text_dim);
            bar(u->s, x + 16, yy + 40, w - 40, 16, total - freeb, total);
            yy += 70;
        } else {
            ui_label(u->s, x + 16, yy + 20, "(no size - a special file system)", T->text_dim);
            yy += 46;
        }
    }
}

/* ================= Network ================= */

/* ধাপ ৩৯ঠ: ফায়ারওয়াল — /dev/firewall থেকে পড়া (সেকেন্ডে একবার); বদল `firewall` প্রোগ্রাম দিয়ে (conf-এ লেখে) */
static char fw_text[8192];                  /* ধাপ ৪০প: ৪০৯৬ → ৮১৯২ (প্রোগ্রামের নিয়ম) */
static time_t fw_read_at;

static void fw_refresh(int now)
{
    int fd, n, k = 0;
    if (!now && fw_text[0] && time(NULL) == fw_read_at) return;
    fw_read_at = time(NULL);
    fd = open("/dev/firewall", O_RDONLY);
    if (fd < 0) { fw_text[0] = 0; return; }
    while ((n = (int)read(fd, fw_text + k, sizeof(fw_text) - 1 - (size_t)k)) > 0) k += n;
    close(fd);
    fw_text[k] = 0;
}

static void fw_run(const char *a1, const char *a2, const char *a3, const char *a4)
{
    const char *argv[8] = { "runas", "-g", "firewall", a1, a2, a3, a4, NULL };
    ui_launch(geteuid() ? argv : argv + 2, NULL);    /* ধাপ ৪২ধ: root না হলে অনুমতির জানালা হয়ে */
}

/* আইকন (বোতাম নয়): ঢাল = তালা আইকনে চালু/বন্ধ; প্রতি অনুমতির পাশে মোছার আইকন; + দিয়ে নতুন পোর্ট */
static int fw_section(ui_ctx *u, int x, int y, int w)
{
    const struct ui_theme *T = ui_theme_get();
    char t[200], l[96];
    const char *p;
    int on, yy = y, iw = w - 20 < 560 ? w - 20 : 560;
    fw_refresh(0);
    if (!fw_text[0]) return y;
    on = strstr(fw_text, "firewall: on") != NULL;
    if (ui_hover(u, x, yy, iw, 30)) gfx_fill_round_rect(u->s, x, yy, iw, 30, 5, T->face_hover);
    ug_glyph(u->s, on ? UG_LOCK : UG_UNLOCK, x + 8, yy + 6, 18, on ? T->accent : T->text_dim);
    ui_label(u->s, x + 34, yy + 7, on ? "On - new connections from outside are blocked (click to turn off)"
                                      : "Off - everything from outside can come in (click to turn on)", T->text);
    if (ui_clicked(u, x, yy, iw, 30)) {
        if (!on) fw_run("on", NULL, NULL, NULL);
        else if (ui_msgbox("Firewall", "Turn the firewall off? Every program that listens on a port can then be reached from outside.",
                           UI_MB_YESNO | UI_MB_WARN) == UI_YES) fw_run("off", NULL, NULL, NULL);
        fw_text[0] = 0;
    }
    yy += 34;
    {
        unsigned long long bt = 0, bu = 0, bp = 0, bo = 0;
        char pg[8] = "?";
        p = strstr(fw_text, "ping: ");
        if (p) sscanf(p, "ping: %7s", pg);
        p = strstr(fw_text, "blocked: ");
        if (p) sscanf(p, "blocked: tcp %llu udp %llu ping %llu", &bt, &bu, &bp);
        p = strstr(fw_text, "blocked-out: ");    /* ধাপ ৪০প */
        if (p) sscanf(p, "blocked-out: %llu", &bo);
        snprintf(t, sizeof(t), "answer ping: %s   -   blocked so far: tcp %llu, udp %llu, ping %llu, going out %llu", pg, bt, bu, bp, bo);
        ui_label(u->s, x + 16, yy, t, T->text_dim);
        yy += 24;
    }
    for (p = fw_text; (p = strstr(p, "\nallow ")) != NULL; ) {
        char pr[8] = "", ps[24] = "", lan[8] = "";
        size_t n = strcspn(p + 1, "\n");
        snprintf(l, sizeof(l), "%.*s", (int)(n < sizeof(l) - 1 ? n : sizeof(l) - 1), p + 1);
        p += 1 + n;
        if (sscanf(l, "allow %7s %23s %7s", pr, ps, lan) < 2) continue;
        snprintf(t, sizeof(t), "%s %s %s%s", pr, ps, lan[0] ? "only from the local network" : "from anywhere",
                 !strcmp(ps, "47474") ? "  (rozDroplet)" : "");
        if (ui_hover(u, x + 16, yy, 28, 26)) gfx_fill_round_rect(u->s, x + 16, yy, 28, 26, 5, T->face_hover);
        ug_glyph(u->s, UG_DELETE, x + 21, yy + 4, 18, T->text_dim);
        ui_label(u->s, x + 52, yy + 5, t, T->text);
        if (ui_clicked(u, x + 16, yy, 28, 26)) {
            char q[160];
            snprintf(q, sizeof(q), "Stop allowing %s %s from outside?", pr, ps);
            if (ui_msgbox("Firewall", q, UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) fw_run("deny", pr, ps, NULL);
            fw_text[0] = 0;
            break;
        }
        yy += 28;
    }
    if (ui_hover(u, x + 16, yy, 260, 26)) gfx_fill_round_rect(u->s, x + 16, yy, 260, 26, 5, T->face_hover);
    ug_glyph(u->s, UG_ADD, x + 21, yy + 4, 18, T->accent);
    ui_label(u->s, x + 52, yy + 5, "Allow a port from outside...", T->text);
    if (ui_clicked(u, x + 16, yy, 260, 26)) {
        char in[64] = "tcp 8080 lan", pr[8] = "", ps[24] = "", lan[8] = "";
        if (ui_inputbox("Firewall", "tcp or udp, the port (or 1000-2000), and \"lan\" for the local network only:", in, sizeof(in)) &&
            sscanf(in, "%7s %23s %7s", pr, ps, lan) >= 2) fw_run("allow", pr, ps, lan[0] ? lan : NULL);
        fw_text[0] = 0;
    }
    return yy + 32;
}

static void page_network(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    struct rozos_netinfo ni;
    int i, k0, yy = y + 4, any = 0;
    (void)w;
    /* ধাপ ৪১ষ: আগে যেগুলো লাগানো (link up), পরে বাকিগুলো — নইলে ফোনের usb0 (শেষ কার্ড) ছোট জানালায় পড়ে না */
    for (k0 = 0; k0 < 12 && yy + 140 < y + h; k0++) {   /* ধাপ ৩৭থ: ১২০ → ১৪০ (IPv6-এর সারি) */
        struct in_addr a;
        char t[160], ip[20], gw[20], dns[20], mask[20];
        i = k0 % 6;
        if (rozos_netinfo(i, &ni) < 0) continue;
        any = 1;
        if ((ni.link_up ? 0 : 1) != k0 / 6) continue;
        a.s_addr = ni.ip; snprintf(ip, sizeof(ip), "%s", inet_ntoa(a));
        a.s_addr = ni.netmask; snprintf(mask, sizeof(mask), "%s", inet_ntoa(a));
        a.s_addr = ni.gateway; snprintf(gw, sizeof(gw), "%s", inet_ntoa(a));
        a.s_addr = ni.dns; snprintf(dns, sizeof(dns), "%s", inet_ntoa(a));
        snprintf(t, sizeof(t), "%s  (%s)   link %s", ni.name, !strcmp(ni.driver, "usb-net") ? "phone or USB network" : ni.driver, ni.link_up ? "up" : "down");
        ui_label(u->s, x, yy, t, T->text);
        snprintf(t, sizeof(t), "address %s / %s   %s", ip, mask, ni.dhcp ? "(DHCP)" : "(fixed)");
        ui_label(u->s, x + 16, yy + 22, t, T->text);
        snprintf(t, sizeof(t), "gateway %s   DNS %s", gw, dns);
        ui_label(u->s, x + 16, yy + 42, t, T->text);
        snprintf(t, sizeof(t), "MAC %02x:%02x:%02x:%02x:%02x:%02x", ni.mac[0], ni.mac[1], ni.mac[2], ni.mac[3], ni.mac[4], ni.mac[5]);
        ui_label(u->s, x + 16, yy + 62, t, T->text);
        {   /* ধাপ ৩৭থ: IPv6 — রাউটারের দেওয়া ঠিকানা (না থাকলে link-local) */
            struct rozos_netinfo6 v6;
            char a6[INET6_ADDRSTRLEN];
            int k, best = -1;
            if (rozos_netinfo6(i, &v6) == 0) {
                for (k = 0; k < v6.naddr && k < ROZOS_NET6_ADDRS; k++) {
                    int ll = v6.addr[k].a[0] == 0xfe && (v6.addr[k].a[1] & 0xc0) == 0x80;
                    if (v6.addr[k].state != ROZOS_IP6_PREFERRED) continue;
                    if (best < 0 || !ll) best = k;
                    if (!ll) break;
                }
            }
            if (best >= 0) {
                int ll = v6.addr[best].a[0] == 0xfe && (v6.addr[best].a[1] & 0xc0) == 0x80;
                inet_ntop(AF_INET6, v6.addr[best].a, a6, sizeof(a6));
                /* ধাপ ৩৮ভ: DHCPv6-এর ঠিকানা আলাদা লেখা */
                snprintf(t, sizeof(t), "IPv6 %s   %s", a6, ll ? (v6.dhcp6 >= 3 ? "(this network only - waiting for the DHCPv6 server)"
                                                                   : "(this network only - the router gives no IPv6)")
                                                        : v6.addr[best].origin == ROZOS_IP6_FROM_DHCP6 ? "(from the DHCPv6 server)" : "(from the router)");
            } else {
                snprintf(t, sizeof(t), "IPv6 -");
            }
            ui_label(u->s, x + 16, yy + 82, t, T->text);
        }
        snprintf(t, sizeof(t), "received %lu packets (%lu KiB), sent %lu packets (%lu KiB)", ni.rx_packets,
                 ni.rx_bytes / 1024, ni.tx_packets, ni.tx_bytes / 1024);
        ui_label(u->s, x + 16, yy + 102, t, T->text_dim);   /* ধাপ ৩৭থ: ৮২ → ১০২ */
        yy += 136;                                          /* ধাপ ৩৭থ: ১১৬ → ১৩৬ */
    }
    if (!any) ui_label(u->s, x, yy, "No network card found.", T->text);
}

/* ধাপ ৪০প: প্রোগ্রামের নিয়ম — প্রতি সারিতে তালা আইকন (ক্লিকে বাইরে যাওয়া আটকানো/ছাড়া), মোছার আইকন; + দিয়ে নতুন */
static int fw_apps_section(ui_ctx *u, int x, int y, int w)
{
    const struct ui_theme *T = ui_theme_get();
    char t[260], l[260];
    const char *p;
    int yy = y, iw = w - 20 < 560 ? w - 20 : 560;
    ui_label(u->s, x, yy, "Programs:", T->text);
    yy += 24;
    for (p = fw_text; (p = strstr(p, "\napp ")) != NULL; ) {
        char pth[160] = "", o[16] = "", in[16] = "";
        const char *nm;
        unsigned long long bo = 0, bi = 0;
        size_t n = strcspn(p + 1, "\n");
        int blocked;
        snprintf(l, sizeof(l), "%.*s", (int)(n < sizeof(l) - 1 ? n : sizeof(l) - 1), p + 1);
        p += 1 + n;
        if (sscanf(l, "app %159s out %15s in %15s blocked %llu %llu", pth, o, in, &bo, &bi) < 3) continue;
        nm = strrchr(pth, '/');
        nm = nm && nm[1] ? nm + 1 : pth;
        blocked = !strcmp(o, "deny");
        if (ui_hover(u, x + 16, yy, 28, 26)) gfx_fill_round_rect(u->s, x + 16, yy, 28, 26, 5, T->face_hover);
        ug_glyph(u->s, blocked ? UG_LOCK : UG_UNLOCK, x + 21, yy + 4, 18, blocked ? T->accent : T->text_dim);
        if (ui_hover(u, x + 48, yy, 28, 26)) gfx_fill_round_rect(u->s, x + 48, yy, 28, 26, 5, T->face_hover);
        ug_glyph(u->s, UG_DELETE, x + 53, yy + 4, 18, T->text_dim);
        snprintf(t, sizeof(t), "%s - going out: %s, coming in: %s", nm, blocked ? "blocked" : o,
                 !strcmp(in, "lan") ? "local network" : in);
        ui_label(u->s, x + 84, yy + 5, t, T->text);
        snprintf(t, sizeof(t), "%s   (blocked %llu out, %llu in)", pth, bo, bi);
        ui_label(u->s, x + 84, yy + 25, t, T->text_dim);
        if (ui_clicked(u, x + 16, yy, 28, 26)) {
            char q[220];
            snprintf(q, sizeof(q), blocked ? "Let %s go out to the network again?" : "Block %s from going out to the network?", nm);
            if (ui_msgbox("Firewall", q, UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) fw_run(blocked ? "unblock" : "block", pth, NULL, NULL);
            fw_text[0] = 0;
            break;
        }
        if (ui_clicked(u, x + 48, yy, 28, 26)) {
            char q[220];
            snprintf(q, sizeof(q), "Remove the rules for %s?", nm);
            if (ui_msgbox("Firewall", q, UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) fw_run("app", pth, "remove", NULL);
            fw_text[0] = 0;
            break;
        }
        yy += 46;
    }
    if (ui_hover(u, x + 16, yy, 260, 26)) gfx_fill_round_rect(u->s, x + 16, yy, 260, 26, 5, T->face_hover);
    ug_glyph(u->s, UG_ADD, x + 21, yy + 4, 18, T->accent);
    ui_label(u->s, x + 52, yy + 5, "Block a program from going out...", T->text);
    if (ui_clicked(u, x + 16, yy, 260, 26)) {
        char in[160] = "/usr/bin/";
        if (ui_inputbox("Firewall", "The program (its full path, or just its name):", in, sizeof(in)) && in[0])
            fw_run("block", in, NULL, NULL);
        fw_text[0] = 0;
    }
    (void)iw;
    yy += 34;
    {   /* ধাপ ৪০ব: "অনুমতি দেবেন?" জানালা — প্রশ্ন-আইকন (চালু হলে accent রঙে); ক্লিকে বদল */
        char ai[8] = "on", ao[8] = "off";
        int k;
        p = strstr(fw_text, "ask: ");
        if (p) sscanf(p, "ask: in %7s out %7s", ai, ao);
        for (k = 0; k < 2 && p; k++) {
            int on2 = !strcmp(k ? ao : ai, "on");
            snprintf(t, sizeof(t), k ? "Ask when a program without a rule goes out for the first time: %s"
                                     : "Ask when someone from outside wants to reach a program: %s", on2 ? "on" : "off");
            if (ui_hover(u, x + 16, yy, iw, 26)) gfx_fill_round_rect(u->s, x + 16, yy, iw, 26, 5, T->face_hover);
            ug_glyph(u->s, UG_HELP, x + 21, yy + 4, 18, on2 ? T->accent : T->text_dim);
            ui_label(u->s, x + 52, yy + 5, t, T->text);
            if (ui_clicked(u, x + 16, yy, iw, 26)) {
                fw_run("ask", k ? "out" : "in", on2 ? "off" : "on", NULL);
                fw_text[0] = 0;
                break;
            }
            yy += 28;
        }
        if (p && strstr(p, "nobody asks") && strstr(p, "nobody asks") < strchr(p, '\n')) {
            ui_label(u->s, x + 52, yy, "(the question window is not running - Settings > Startup apps: Firewall questions)", T->text_dim);
            yy += 22;
        }
    }
    return yy + 6;
}

/* ধাপ ৩৯ঠ: Settings → Firewall */
static void page_firewall(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    char t[200];
    const char *p;
    int yy;
    (void)h;
    yy = fw_section(u, x, y + 4, w);
    if (!fw_text[0]) { ui_label(u->s, x, y + 4, "No firewall in this kernel (/dev/firewall is missing).", T->text); return; }
    if (strstr(fw_text, "\napp ") || strstr(fw_text, "firewall: on")) yy = fw_apps_section(u, x, yy, w);   /* ধাপ ৪০প */
    ui_label(u->s, x, yy, "Your own connections and their answers work, unless you block that program.", T->text_dim);
    yy += 22;
    ui_label(u->s, x, yy, "Last blocked:", T->text);
    yy += 22;
    p = strstr(fw_text, "recent: ");
    if (p) p = strchr(p, '\n');
    if (!p || p[1] != ' ') ui_label(u->s, x + 16, yy, "nothing yet", T->text_dim);
    while (p && p[1] == ' ' && yy + 20 < y + h) {
        size_t n = strcspn(p + 1, "\n");
        snprintf(t, sizeof(t), "%.*s", (int)(n < sizeof(t) - 1 ? n : sizeof(t) - 1), p + 1);
        ui_label(u->s, x + 16, yy, t, T->text_dim);
        yy += 20;
        p = strchr(p + 1, '\n');
    }
}

/* ================= Fonts (ধাপ ২৩ক) ================= */

#define FONT_DIR "/usr/share/fonts"
#define MAXFONT  48
static char *ui_files[MAXFONT], *mono_files[MAXFONT];
static char ui_names[MAXFONT][48], mono_names[MAXFONT][48];
static const char *ui_ptrs[MAXFONT], *mono_ptrs[MAXFONT];
static int n_ui, n_mono, ui_sel = -1, ui_top, mono_sel = -1, mono_top, ui_px = 14, mono_px = 15;
static int fonts_scanned;
static gfx_font *prev_ui, *prev_mono;
static int prev_ui_key = -1, prev_mono_key = -1;

static void font_label(const char *file, char *out, size_t n)
{
    char *dash;
    snprintf(out, n, "%s", file);
    if ((dash = strrchr(out, '.')) != NULL) *dash = '\0';
    if ((dash = strstr(out, "-Regular")) != NULL) *dash = '\0';
}

static void scan_fonts(void)
{
    DIR *d = opendir(FONT_DIR);
    struct dirent *e;
    char cur_ui[200], cur_mono[200], v[16];
    int i;
    fonts_scanned = 1;
    if (!d) return;
    while ((e = readdir(d)) != NULL) {
        const char *n = e->d_name, *dot = strrchr(n, '.');
        char *path;
        int mono;
        if (!dot || (strcasecmp(dot, ".ttf") && strcasecmp(dot, ".otf"))) continue;
        /* মোটা/তেরছা রূপ আলাদা দেখানো হয় না; বাংলা ফন্ট ধাপ ২৩খ-এর পরে */
        if (strchr(n, '-') && !strstr(n, "-Regular")) continue;
        if (strstr(n, "Bengali") || strstr(n, "Bangla") || strstr(n, "Siliguri")) continue;
        mono = strstr(n, "Mono") || strstr(n, "Code");
        if ((mono ? n_mono : n_ui) >= MAXFONT) continue;
        path = (char *)malloc(strlen(FONT_DIR) + strlen(n) + 2);
        if (!path) break;
        sprintf(path, "%s/%s", FONT_DIR, n);
        if (mono) { mono_files[n_mono] = path; font_label(n, mono_names[n_mono], 48); n_mono++; }
        else { ui_files[n_ui] = path; font_label(n, ui_names[n_ui], 48); n_ui++; }
    }
    closedir(d);
    conf_get("ui_font", cur_ui, sizeof(cur_ui), FONT_DIR "/Inter-Regular.ttf");
    conf_get("mono_font", cur_mono, sizeof(cur_mono), FONT_DIR "/JetBrainsMono-Regular.ttf");
    conf_get("ui_font_size", v, sizeof(v), "14");
    ui_px = atoi(v) >= 11 && atoi(v) <= 16 ? atoi(v) : 14;
    conf_get("mono_font_size", v, sizeof(v), "15");
    mono_px = atoi(v) >= 10 && atoi(v) <= 24 ? atoi(v) : 15;
    for (i = 0; i < n_ui; i++) { ui_ptrs[i] = ui_names[i]; if (!strcmp(ui_files[i], cur_ui)) ui_sel = i; }
    for (i = 0; i < n_mono; i++) { mono_ptrs[i] = mono_names[i]; if (!strcmp(mono_files[i], cur_mono)) mono_sel = i; }
}

/* − মাপ + */
static void size_box(ui_ctx *u, int x, int y, int *px, int lo, int hi)
{
    const struct ui_theme *T = ui_theme_get();
    char t[16];
    ui_label(u->s, x, y + 5, "Size", T->text_dim);
    if (ui_do_button(u, x + 44, y, 28, 26, "-") && *px > lo) (*px)--;
    snprintf(t, sizeof(t), "%d px", *px);
    ui_label(u->s, x + 80, y + 5, t, T->text);
    if (ui_do_button(u, x + 132, y, 28, 26, "+") && *px < hi) (*px)++;
}

static void preview(ui_ctx *u, gfx_font **f, int *key, const char *path, int px, int mono,
                    int x, int y, int w, int h, const char *text)
{
    const struct ui_theme *T = ui_theme_get();
    int k = px * 1000 + (path ? (int)(strlen(path) * 31 + path[strlen(path) - 5]) : 0);
    if (k != *key) {
        if (*f) gfx_font_free(*f);
        *f = path ? gfx_font_load_ttf(path, px, mono) : NULL;
        *key = k;
    }
    ui_sunken(u->s, x, y, w, h, T->field);
    gfx_set_clip(u->s, x + 2, y + 2, w - 4, h - 4);
    if (*f) gfx_text(u->s, *f, x + 10, y + 8, text, T->field_text);
    else ui_label(u->s, x + 10, y + 10, path ? "Cannot load this font." : "No TrueType support (FreeType).", T->text_dim);
    gfx_reset_clip(u->s);
}

static void page_fonts(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    int lw = 210, half = (h - 50) / 2;
    if (!fonts_scanned) scan_fonts();
    ui_label(u->s, x, y + 4, "Menus, buttons and titles", T->text);
    ui_do_list(u, x, y + 24, lw, half - 30, ui_ptrs, n_ui, &ui_sel, &ui_top);
    size_box(u, x + lw + 16, y + 24, &ui_px, 11, 16);
    preview(u, &prev_ui, &prev_ui_key, ui_sel >= 0 ? ui_files[ui_sel] : NULL, ui_px, 0,
            x + lw + 16, y + 58, w - lw - 26, half - 64,
            "The quick brown fox jumps over the lazy dog.\nFiles  Settings  Shut down  0123456789\n"
            "বাংলা: আমি, ক্ষমা, শিক্ষা, স্ত্রী, রাষ্ট্র, কার্তিক");

    y += half;
    ui_label(u->s, x, y + 4, "Terminal and Code", T->text);
    ui_do_list(u, x, y + 24, lw, half - 30, mono_ptrs, n_mono, &mono_sel, &mono_top);
    size_box(u, x + lw + 16, y + 24, &mono_px, 10, 24);
    preview(u, &prev_mono, &prev_mono_key, mono_sel >= 0 ? mono_files[mono_sel] : NULL, mono_px, 1,
            x + lw + 16, y + 58, w - lw - 26, half - 64,
            "int main(void) {\n    puts(\"Hello, rozOS!\");\n}   // 0O 1lI {}[]");

    y += half;
    if (ui_do_button(u, x, y + 6, 120, 28, "Apply")) {
        char v[16];
        int ok = 1;
        if (ui_sel >= 0) ok &= conf_set("ui_font", ui_files[ui_sel]) == 0;
        snprintf(v, sizeof(v), "%d", ui_px);
        ok &= conf_set("ui_font_size", v) == 0;
        if (mono_sel >= 0) ok &= conf_set("mono_font", mono_files[mono_sel]) == 0;
        snprintf(v, sizeof(v), "%d", mono_px);
        ok &= conf_set("mono_font_size", v) == 0;
        if (ok) snprintf(status, sizeof(status), "Saved. New windows use it; Start > Restart for the whole desktop.");
        else snprintf(status, sizeof(status), "Could not write %s: %s", roz_conf_file("ui_font"), strerror(errno));
    }
    {
        /* ধাপ ২৩খ: বাংলা লেখার ফন্ট — বোতাম চাপলে পরেরটা, সাথে সাথে /etc/rozos.conf-এ */
        static const char *const bn_file[] = { "NotoSansBengali.ttf", "NotoSerifBengali.ttf",
                                               "HindSiliguri-Regular.ttf", "TiroBangla-Regular.ttf" };
        static const char *const bn_name[] = { "Noto Sans Bengali", "Noto Serif Bengali", "Hind Siliguri",
                                               "Tiro Bangla" };
        static int bn = -1;
        char lab[64], cur[200];
        int i;
        if (bn < 0) {
            conf_get("bengali_font", cur, sizeof(cur), FONT_DIR "/NotoSansBengali.ttf");
            bn = 0;
            for (i = 0; i < 4; i++) if (strstr(cur, bn_file[i])) bn = i;
        }
        snprintf(lab, sizeof(lab), "Bengali: %s", bn_name[bn]);
        if (ui_do_button(u, x + 260, y + 6, w - 270 > 300 ? 300 : w - 270, 28, lab)) {
            char path[200];
            bn = (bn + 1) % 4;
            snprintf(path, sizeof(path), FONT_DIR "/%s", bn_file[bn]);
            if (conf_set("bengali_font", path) == 0) snprintf(status, sizeof(status), "Bengali text now uses %s in new windows.", bn_name[bn]);
            else snprintf(status, sizeof(status), "Could not write %s", roz_conf_file("bengali_font"));
        }
    }
    if (ui_do_button(u, x + 130, y + 6, 120, 28, "Defaults")) {
        int i;
        ui_px = 14;
        mono_px = 15;
        for (i = 0; i < n_ui; i++) if (strstr(ui_files[i], "/Inter-Regular.ttf")) ui_sel = i;
        for (i = 0; i < n_mono; i++) if (strstr(mono_files[i], "/JetBrainsMono-Regular.ttf")) mono_sel = i;
        snprintf(status, sizeof(status), "Inter 14 and JetBrains Mono 15 - press Apply to keep them.");
    }
}

/* ================= Date & Time (ধাপ ২৮ক) ================= */

static long off_seconds(const char *off)
{
    int sign = off[0] == '-' ? -1 : 1, hh = 0, mm = 0;
    sscanf(off + (off[0] == '+' || off[0] == '-'), "%d:%d", &hh, &mm);
    return sign * (hh * 3600L + mm * 60L);
}

static void fmt_off(long s, char *out, size_t n)
{
    long a = s < 0 ? -s : s;
    snprintf(out, n, "%c%02ld:%02ld", s < 0 ? '-' : '+', a / 3600, a / 60 % 60);
}

/* ধাপ ৪২দ: ঘড়ির সেটিং পুরো পিসির। root নিজে লেখে; অন্য ইউজারের হয়ে rozauthd (পাসওয়ার্ড ছাড়া) */
static int clock_conf(const char *key, const char *task, const char *val)
{
    int r;
    if (geteuid() == 0) return conf_set(key, val);
    if ((r = ra_task_quiet(task, val)) == 0) return 0;
    snprintf(status, sizeof(status), "Could not change it: %s", r < 0 ? ra_strerror(r) : "failed");
    return -1;
}
static int clock_put(const struct timespec *ts)
{
    char b[32];
    if (geteuid() == 0) return clock_settime(CLOCK_REALTIME, ts);
    snprintf(b, sizeof(b), "%lld", (long long)ts->tv_sec);
    return ra_task_quiet("clock-set", b) == 0 ? 0 : -1;
}

static long ntp_old, ntp_oldt;                             /* "Update now" চাপার সময়ের পুরনো ফলের সময় */
static int time_inited, ntp_on = 1, rtc_local, ntp_asked;
static char manual[40];

static void page_time(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    char off[16], v[32], line[200], when[80];
    time_t now = time(NULL);
    struct tm tm;
    long os;
    int yy = y + 4, old;
    FILE *f;
    (void)h;
    conf_get("utc_offset", off, sizeof(off), "+00:00");
    os = off_seconds(off);
    if (!time_inited) {
        time_inited = 1;
        conf_get("ntp", v, sizeof(v), "on");
        ntp_on = strcmp(v, "off") != 0;
        conf_get("rtc", v, sizeof(v), "utc");
        rtc_local = !strcmp(v, "local");
    }
    now += os;
    gmtime_r(&now, &tm);
    strftime(when, sizeof(when), "%H:%M:%S", &tm);
    {
        static gfx_font *big;
        if (!big) big = gfx_font_system(0, 40);
        gfx_text(u->s, big, x, yy, when, T->text);
    }
    strftime(when, sizeof(when), "%A, %d %B %Y", &tm);
    snprintf(line, sizeof(line), "%s   (UTC%s)", when, off);
    ui_label(u->s, x, yy + 56, line, T->text);
    yy += 92;

    /* সময় অঞ্চল */
    ui_groupbox(u->s, x, yy, w - 10, 62, "Time zone (offset from UTC)");
    ui_label(u->s, x + 12, yy + 28, off, T->text);
    {
        long ns = os;
        if (ui_do_button(u, x + 90, yy + 22, 34, 26, "-")) ns -= 1800;
        if (ui_do_button(u, x + 128, yy + 22, 34, 26, "+")) ns += 1800;
        if (ns != os && ns >= -12 * 3600 && ns <= 14 * 3600) {
            fmt_off(ns, off, sizeof(off));
            if (clock_conf("utc_offset", "clock-offset", off) == 0) {
                struct timezone tz = { (int)(-ns / 60), 0 };   /* ধাপ ৪১জ: কার্নেলও (FAT/exFAT-এর সময়) */
                settimeofday(NULL, &tz);
                snprintf(status, sizeof(status), "Time zone UTC%s saved - the desktop clock follows within a minute", off);
            }
        }
    }
    if (ui_do_button(u, x + 176, yy + 22, 160, 26, "Dhaka (UTC+06:00)")) {
        if (clock_conf("utc_offset", "clock-offset", "+06:00") == 0) {
            struct timezone tz = { -360, 0 };       /* ধাপ ৪১জ */
            settimeofday(NULL, &tz);
            snprintf(status, sizeof(status), "Time zone: Dhaka, UTC+06:00");
        }
    }
    yy += 74;

    /* পিসির ঘড়ি (RTC) */
    ui_groupbox(u->s, x, yy, w - 10, 84, "The PC's own clock (RTC)");
    old = rtc_local;
    ui_do_radio(u, x + 12, yy + 24, "keeps local time (Windows on the same PC does this)", &rtc_local, 1);
    ui_do_radio(u, x + 12, yy + 50, "keeps UTC (Linux, QEMU)", &rtc_local, 0);
    if (old != rtc_local) {
        struct timespec ts;
        /* এখনই ঠিক করা: local হলে ঘড়ি থেকে offset বাদ, utc হলে যোগ */
        if (geteuid() == 0 && clock_gettime(CLOCK_REALTIME, &ts) == 0) {   /* ধাপ ৪২দ: ইউজারের হলে clock-rtc এটাও করে */
            ts.tv_sec += rtc_local ? -os : os;
            clock_settime(CLOCK_REALTIME, &ts);
        }
        if (clock_conf("rtc", "clock-rtc", rtc_local ? "local" : "utc") < 0) rtc_local = old;
        else snprintf(status, sizeof(status), "Saved rtc=%s - the clock is corrected now and at every start",
                 rtc_local ? "local" : "utc");
    }
    yy += 96;

    /* ইন্টারনেট থেকে */
    ui_groupbox(u->s, x, yy, w - 10, 92, "Internet time");
    if (ui_do_check(u, x + 12, yy + 24, "Set the time from the internet at every start", &ntp_on))
        if (clock_conf("ntp", "clock-ntp", ntp_on ? "on" : "off") < 0) ntp_on = !ntp_on;
    if (ui_do_button(u, x + 12, yy + 52, 120, 28, "Update now")) {
        const char *argv[2] = { "rozntp", NULL };
        struct stat st;
        unlink("/tmp/.rozntp");
        ntp_old = stat("/tmp/.rozntp", &st) == 0 ? (long)st.st_ino : -1;
        ntp_oldt = ntp_old == -1 ? 0 : (long)st.st_mtime;   /* ধাপ ৪২দ: root-এর ফাইল ইউজার মুছতে পারে না */
        ui_launch(argv, NULL);
        ntp_asked = 1;
        snprintf(status, sizeof(status), "Asking a time server...");
    }
    line[0] = 0;
    if ((f = fopen("/tmp/.rozntp", "r")) != NULL && ntp_asked) {
        struct stat st;
        if (fstat(fileno(f), &st) == 0 && (long)st.st_ino == ntp_old && (long)st.st_mtime == ntp_oldt) { fclose(f); f = NULL; }
        else ntp_old = -1;
    }
    if (f) {
        char srv[64];
        long long t = 0, d = 0;
        if (fscanf(f, "ok %63s %lld %lld", srv, &t, &d) == 3) {
            time_t lt = (time_t)t + os;
            struct tm t2;
            gmtime_r(&lt, &t2);
            strftime(when, sizeof(when), "%H:%M", &t2);
            snprintf(line, sizeof(line), "last update %s from %s (was off by %lld s)", when, srv, d);
            if (ntp_asked) { ntp_asked = 0; snprintf(status, sizeof(status), "The clock is now right (%s)", srv); }
        } else {
            snprintf(line, sizeof(line), "no answer from a time server (network?)");
            if (ntp_asked) { ntp_asked = 0; snprintf(status, sizeof(status), "No answer from a time server"); }
        }
        fclose(f);
    } else if (!ntp_asked) {
        snprintf(line, sizeof(line), "not updated from the internet in this session");
    }
    ui_label(u->s, x + 146, yy + 58, line, T->text_dim);
    yy += 104;

    /* হাতে বসানো */
    ui_label(u->s, x, yy + 6, "Set by hand (local):", T->text);
    if (!manual[0]) {
        strftime(manual, sizeof(manual), "%Y-%m-%d %H:%M", &tm);
    }
    ui_do_textbox(u, x + 170, yy, 170, manual, sizeof(manual));
    if (ui_do_button(u, x + 350, yy, 70, 28, "Set")) {
        struct tm m;
        memset(&m, 0, sizeof(m));
        if (sscanf(manual, "%d-%d-%d %d:%d", &m.tm_year, &m.tm_mon, &m.tm_mday, &m.tm_hour, &m.tm_min) == 5) {
            struct timespec ts;
            m.tm_year -= 1900;
            m.tm_mon -= 1;
            ts.tv_sec = timegm(&m) - os;
            ts.tv_nsec = 0;
            if (clock_put(&ts) == 0)
                snprintf(status, sizeof(status), "Clock set (until the next start - the PC clock is not changed)");
            else snprintf(status, sizeof(status), "Could not set the clock");
        } else snprintf(status, sizeof(status), "Write it like 2026-11-29 23:45");
    }
}

/* ================= ধাপ ৩২গ: Appearance — Classic / Modern থিম ================= */

/* ================= Bluetooth (ধাপ ৩৫খ) — rozbtd-এর সাথে socket-এ, জানালা আটকায় না ================= */

#define BT_MAXD 48
static int bt_fd = -1, bt_busy, bt_nd, bt_sel = -1, bt_top, bt_vis, bt_noad, bt_newd;
static long bt_spawned;
static char bt_in[8192], bt_adapter[160], bt_cmd[24];
static int bt_inn;
static char bt_row[BT_MAXD][160], bt_addr[BT_MAXD][20], bt_state[BT_MAXD][12], bt_name[BT_MAXD][64];
static char bt_trow[BT_MAXD][160], bt_taddr[BT_MAXD][20], bt_tstate[BT_MAXD][12], bt_tname[BT_MAXD][64];

static long bt_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int bt_send(const char *cmd)
{
    char b[400];
    if (bt_busy) { snprintf(status, sizeof(status), "Bluetooth is busy - wait a moment"); return -1; }
    if (bt_fd < 0) bt_fd = btd_connect();
    if (bt_fd < 0) {
        if (bt_now() - bt_spawned > 4000) { btd_spawn(); bt_spawned = bt_now(); }
        snprintf(status, sizeof(status), geteuid() ? "The Bluetooth service is not running (an administrator can turn it on in Startup apps)" : "Starting the Bluetooth service...");
        return -1;
    }
    snprintf(b, sizeof(b), "%s\n", cmd);
    if (write(bt_fd, b, strlen(b)) < 0) { close(bt_fd); bt_fd = -1; return -1; }
    snprintf(bt_cmd, sizeof(bt_cmd), "%.23s", cmd);
    bt_busy = 1; bt_newd = 0;
    return 0;
}

static void bt_line(char *l)
{
    if (!strncmp(l, "DEV ", 4)) {
        char a[32], type[16], rssi[8], kind[32], st[16];
        int off = 0;
        if (bt_newd < BT_MAXD && sscanf(l + 4, "%31s %15s %7s %31s %15s %n", a, type, rssi, kind, st, &off) >= 5) {
            snprintf(bt_tname[bt_newd], 64, "%s", l + 4 + off);
            snprintf(bt_taddr[bt_newd], 20, "%s", a);
            snprintf(bt_tstate[bt_newd], 12, "%s", st);
            snprintf(bt_trow[bt_newd], 160, "%-22.22s %-15.15s %-10s %-8s %s", bt_tname[bt_newd], kind, st, type, a);
            bt_newd++;
        }
    } else if (!strncmp(l, "MSG ", 4)) snprintf(status, sizeof(status), "%s", l + 4);
    else if (!strncmp(l, "ADAPTER ", 8)) {
        char *p;
        snprintf(bt_adapter, sizeof(bt_adapter), "%s", l + 8);
        for (p = bt_adapter; *p; p++) if (*p == '|') *p = ' ';
        bt_noad = 0;
    } else if (!strcmp(l, "NOADAPTER")) bt_noad = 1;
    else if (!strncmp(l, "VISIBLE ", 8)) bt_vis = atoi(l + 8);
    else if (!strncmp(l, "OK", 2) || !strncmp(l, "ERR", 3)) {
        int i, was_list = !strcmp(bt_cmd, "devices") || !strncmp(bt_cmd, "scan", 4);
        if (!strncmp(l, "ERR", 3)) { snprintf(status, sizeof(status), "%s", l + 4); if (strstr(l, "no Bluetooth adapter")) bt_noad = 1; }
        else if (l[2] && strcmp(bt_cmd, "devices")) snprintf(status, sizeof(status), "%s", l + 3);
        if (was_list && !strncmp(l, "OK", 2)) {
            for (i = 0; i < bt_newd; i++) {
                memcpy(bt_row[i], bt_trow[i], 160); memcpy(bt_addr[i], bt_taddr[i], 20);
                memcpy(bt_state[i], bt_tstate[i], 12); memcpy(bt_name[i], bt_tname[i], 64);
            }
            bt_nd = bt_newd;
            if (bt_sel >= bt_nd) bt_sel = bt_nd - 1;
        }
        bt_busy = 0;
        if (!was_list && strcmp(bt_cmd, "status")) bt_send("devices");      /* বদলের পরে তালিকা নতুন */
    }
}

static void bt_poll(void)
{
    struct pollfd pf;
    if (bt_fd < 0) return;
    pf.fd = bt_fd; pf.events = POLLIN; pf.revents = 0;
    while (poll(&pf, 1, 0) > 0) {
        char *nl;
        int r = (int)read(bt_fd, bt_in + bt_inn, sizeof(bt_in) - 1 - (size_t)bt_inn);
        if (r <= 0) { close(bt_fd); bt_fd = -1; bt_busy = 0; bt_inn = 0; snprintf(status, sizeof(status), "The Bluetooth service stopped"); return; }
        bt_inn += r; bt_in[bt_inn] = 0;
        while ((nl = strchr(bt_in, '\n'))) {
            *nl = 0;
            bt_line(bt_in);
            memmove(bt_in, nl + 1, strlen(nl + 1) + 1);
            bt_inn = (int)strlen(bt_in);
        }
        if (bt_inn >= (int)sizeof(bt_in) - 1) bt_inn = 0;
    }
}

static void page_bluetooth(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    static int started;
    const char *items[BT_MAXD];
    char t[200];
    int i, yy = y + 4, lh, bx;
    if (!started || (bt_fd < 0 && !bt_busy && bt_now() - bt_spawned > 1500)) {
        if (bt_send("status") == 0) started = 1;
    }
    bt_poll();
    if (bt_noad) ui_label(u->s, x, yy, "No Bluetooth adapter - plug in the USB Bluetooth dongle.", T->text);
    else if (bt_adapter[0]) { snprintf(t, sizeof(t), "Adapter: %s", bt_adapter); ui_label(u->s, x, yy, t, T->text); }
    else ui_label(u->s, x, yy, "Bluetooth: starting...", T->text_dim);
    yy += 30;
    if (ui_do_button(u, x, yy, 170, 28, bt_busy && !strncmp(bt_cmd, "scan", 4) ? "Searching..." : "Search for devices")) {
        if (bt_send("scan 10") == 0) snprintf(status, sizeof(status), "Searching for 10 seconds - put the device in pairing mode");
    }
    if (ui_do_button(u, x + 180, yy, 210, 28, bt_vis ? "Visible to phones: on" : "Visible to phones: off"))
        bt_send(bt_vis ? "visible off" : "visible on");
    if (ui_do_button(u, x + 400, yy, 90, 28, "Refresh")) bt_send("devices");
    yy += 40;
    gfx_text(u->s, gfx_font_mono(), x, yy, "NAME                   KIND            STATE      TYPE     ADDRESS", T->text_dim);
    yy += 20;
    for (i = 0; i < bt_nd; i++) items[i] = bt_row[i];
    lh = h - (yy - y) - 56;
    if (lh < 80) lh = 80;
    ui_list_font(gfx_font_mono());
    ui_do_list(u, x, yy, w, lh, items, bt_nd, &bt_sel, &bt_top);
    ui_list_font(NULL);
    yy += lh + 10;
    bx = x;
    if (bt_sel >= 0 && bt_sel < bt_nd) {
        char c[120];
        const char *st = bt_state[bt_sel], *a = bt_addr[bt_sel];
        if (!strcmp(st, "found")) {
            if (ui_do_button(u, bx, yy, 90, 28, "Pair")) { snprintf(c, sizeof(c), "pair %s", a); if (bt_send(c) == 0) snprintf(status, sizeof(status), "Pairing with %s...", bt_name[bt_sel]); }
            bx += 100;
        }
        if (!strcmp(st, "paired")) {
            if (ui_do_button(u, bx, yy, 90, 28, "Connect")) { snprintf(c, sizeof(c), "connect %s", a); if (bt_send(c) == 0) snprintf(status, sizeof(status), "Connecting to %s...", bt_name[bt_sel]); }
            bx += 100;
        }
        if (!strcmp(st, "paired") || !strcmp(st, "connected")) {          /* ৩৫গ: স্পিকারে শব্দ */
            if (ui_do_button(u, bx, yy, 110, 28, "Play sound")) {
                snprintf(c, sizeof(c), "audio %s", a);
                if (bt_send(c) == 0) snprintf(status, sizeof(status), "Sending sound to %s...", bt_name[bt_sel]);
            }
            bx += 120;
        }
        if (!strcmp(st, "audio")) {
            if (ui_do_button(u, bx, yy, 110, 28, "Stop sound")) bt_send("audio off");
            bx += 120;
        }
        if (!strcmp(st, "connected") || !strcmp(st, "audio")) {
            if (ui_do_button(u, bx, yy, 100, 28, "Disconnect")) { snprintf(c, sizeof(c), "disconnect %s", a); bt_send(c); }
            bx += 110;
        }
        if (strcmp(st, "found")) {
            if (ui_do_button(u, bx, yy, 90, 28, "Forget")) { snprintf(c, sizeof(c), "remove %s", a); bt_send(c); }
            bx += 100;
        }
        if (strcmp(st, "found") && strcmp(bt_state[bt_sel], "audio")) {     /* ৩৫ঘ: ফোনে/কম্পিউটারে ফাইল */
            static char fp[300];
            if (ui_do_button(u, bx, yy, 100, 28, "Send file")) {
                if (!fp[0]) snprintf(fp, sizeof(fp), "%s/", roz_home(""));
                if (ui_filedlg("Send a file over Bluetooth", fp, sizeof(fp), 0)) {
                    char sc[360];
                    snprintf(sc, sizeof(sc), "send %s %s", a, fp);
                    if (bt_send(sc) == 0) snprintf(status, sizeof(status), "Sending to %s - accept it on the device", bt_name[bt_sel]);
                }
            }
            bx += 110;
        }
        if (ui_do_button(u, bx, yy, 90, 28, "Services")) {
            snprintf(c, sizeof(c), "services %s", a);
            if (bt_send(c) == 0) snprintf(status, sizeof(status), "Asking %s - the full list: bt services in a terminal", bt_name[bt_sel]);
        }
    } else {
        ui_label(u->s, x, yy + 6, "Pick a device. Phones: open Bluetooth on the phone, then \"Visible to phones\" here.", T->text_dim);
    }
}

/* ================= WiFi (ধাপ ৩৬ঘ) — rozwifid-এর সাথে socket-এ, জানালা আটকায় না ================= */

#define WF_MAXN 64
static int wf_fd = -1, wf_busy, wf_n, wf_sel = -1, wf_top, wf_noad, wf_newn, wf_qn, wf_nsaved;
static long wf_spawned, wf_last;
static char wf_in[8192], wf_adapter[160], wf_conn[200], wf_cmd[24], wf_connssid[40], wf_pass[70];
static char wf_user[121], wf_epass[121];                       /* ধাপ ৩৮র: WPA2-Enterprise — username, password */
static int wf_inn;
static char wf_q[4][1400];                                   /* ৩৮র: ৪০০ → ১৪০০ (Enterprise-এর লগইন-তথ্য) */
static char wf_row[WF_MAXN][120], wf_ssid[WF_MAXN][40], wf_sec[WF_MAXN][12];
static int wf_saved_f[WF_MAXN];
static char wf_tssid[WF_MAXN][40], wf_tsec[WF_MAXN][12];
static int wf_trssi[WF_MAXN], wf_tch[WF_MAXN];
static char wf_saved[32][40], wf_savedsec[32][12];          /* ৩৮র: ৮ → ১২ ("WPA2-ENT") */

static int wf_send_now(const char *cmd)
{
    static char b[1420];                                        /* ৩৮র: ৪২০ → ১৪২০ */
    if (wf_fd < 0) wf_fd = wifid_connect();
    if (wf_fd < 0) {
        if (bt_now() - wf_spawned > 4000) { wifid_spawn(); wf_spawned = bt_now(); }
        snprintf(status, sizeof(status), geteuid() ? "The WiFi service is not running (an administrator can turn it on in Startup apps)" : "Starting the WiFi service...");
        return -1;
    }
    snprintf(b, sizeof(b), "%s\n", cmd);
    if (write(wf_fd, b, strlen(b)) < 0) { close(wf_fd); wf_fd = -1; return -1; }
    snprintf(wf_cmd, sizeof(wf_cmd), "%.23s", cmd);
    wf_busy = 1;
    if (!strcmp(wf_cmd, "list") || !strncmp(wf_cmd, "scan", 4)) wf_newn = 0;
    if (!strcmp(wf_cmd, "saved")) wf_nsaved = 0;
    return 0;
}

static void wf_send(const char *cmd)                  /* এক এক করে (কোনোটা চললে সারিতে) */
{
    int i;
    for (i = 0; i < wf_qn; i++) if (!strcmp(wf_q[i], cmd)) return;
    if (!wf_busy && wf_qn == 0) { wf_send_now(cmd); return; }
    if (wf_qn < 4) snprintf(wf_q[wf_qn++], sizeof(wf_q[0]), "%s", cmd);
}

static void wf_rows(void)                             /* পাওয়া নেটওয়ার্ক + সংরক্ষিত (কাছে নেই এমন) */
{
    int i, k, n = 0;
    for (i = 0; i < wf_newn && n < WF_MAXN; i++) {
        int sv = 0, dup = 0, b = wf_trssi[i] >= -55 ? 4 : wf_trssi[i] >= -67 ? 3 : wf_trssi[i] >= -75 ? 2 : wf_trssi[i] >= -85 ? 1 : 0;
        char bars[5];
        for (k = 0; k < n; k++) if (!strcmp(wf_ssid[k], wf_tssid[i])) dup = 1;   /* একই নামের কয়েকটা AP — জোরালোটা */
        if (dup || !strcmp(wf_tssid[i], "(hidden)")) continue;
        for (k = 0; k < wf_nsaved; k++) if (!strcmp(wf_saved[k], wf_tssid[i])) sv = 1;
        for (k = 0; k < 4; k++) bars[k] = k < b ? '#' : '.';
        bars[4] = 0;
        snprintf(wf_ssid[n], 40, "%s", wf_tssid[i]);
        snprintf(wf_sec[n], 12, "%s", wf_tsec[i]);
        wf_saved_f[n] = sv;
        snprintf(wf_row[n], 120, "%-26.26s %s %4d %3d  %-8s %s", wf_tssid[i], bars, wf_trssi[i], wf_tch[i], wf_tsec[i],
                 !strcmp(wf_connssid, wf_tssid[i]) ? "connected" : sv ? "saved" : "");
        n++;
    }
    for (k = 0; k < wf_nsaved && n < WF_MAXN; k++) {
        int here = 0;
        for (i = 0; i < n; i++) if (!strcmp(wf_ssid[i], wf_saved[k])) here = 1;
        if (here) continue;
        snprintf(wf_ssid[n], 40, "%s", wf_saved[k]);
        snprintf(wf_sec[n], 12, "%s", wf_savedsec[k]);
        wf_saved_f[n] = 1;
        snprintf(wf_row[n], 120, "%-26.26s %s %4s %3s  %-8s %s", wf_saved[k], "    ", "", "", wf_savedsec[k], "saved, not in range");
        n++;
    }
    wf_n = n;
    if (wf_sel >= wf_n) wf_sel = wf_n - 1;
}

static void wf_line(char *l)
{
    if (!strncmp(l, "NET ", 4)) {
        char b[32], sec[16];
        int ch, rssi, off = 0;
        if (wf_newn < WF_MAXN && sscanf(l + 4, "%31s %d %d %15s %n", b, &ch, &rssi, sec, &off) >= 4) {
            snprintf(wf_tssid[wf_newn], 40, "%s", l + 4 + off);
            snprintf(wf_tsec[wf_newn], 12, "%s", sec);
            wf_trssi[wf_newn] = rssi;
            wf_tch[wf_newn] = ch;
            wf_newn++;
        }
    } else if (!strncmp(l, "SAVED ", 6)) {
        const char *sp = strchr(l + 6, ' ');                  /* ৩৮র: নিরাপত্তার লেখা ৪ অক্ষরের বেশিও (WPA2-ENT) — আগে l + 11 / "%.4s" */
        if (wf_nsaved < 32 && sp && sp[1]) {
            snprintf(wf_saved[wf_nsaved], 40, "%s", sp + 1);
            snprintf(wf_savedsec[wf_nsaved], 12, "%.*s", (int)(sp - (l + 6)) < 11 ? (int)(sp - (l + 6)) : 11, l + 6);
            wf_nsaved++;
        }
    } else if (!strncmp(l, "MSG ", 4)) snprintf(status, sizeof(status), "%s", l + 4);
    else if (!strncmp(l, "ADAPTER ", 8)) {
        char *p;
        snprintf(wf_adapter, sizeof(wf_adapter), "%s", l + 8);
        for (p = wf_adapter; *p; p++) if (*p == '|') *p = ' ';
        wf_noad = 0;
    } else if (!strcmp(l, "NOADAPTER")) { wf_noad = 1; wf_conn[0] = 0; wf_connssid[0] = 0; }
    else if (!strncmp(l, "CONN ", 5)) {
        char *f[8], *q = l + 5;
        int k;
        for (k = 0; k < 8; k++) { f[k] = q; q = q ? strchr(q, '|') : NULL; if (q) *q++ = 0; }
        wf_connssid[0] = 0;
        if (!f[7]) snprintf(wf_conn, sizeof(wf_conn), "Not connected");
        else if (!strcmp(f[0], "up")) {
            snprintf(wf_connssid, sizeof(wf_connssid), "%s", f[1]);
            snprintf(wf_conn, sizeof(wf_conn), "Connected to %s (%s), channel %s, %s dBm, %s Mb/s", f[1], f[5], f[3], f[4], f[6]);
        } else if (strcmp(f[0], "idle")) snprintf(wf_conn, sizeof(wf_conn), "Connecting to %s: %s...", f[1], f[0]);
        else snprintf(wf_conn, sizeof(wf_conn), "Not connected%s%s", strcmp(f[7], "-") ? " - last: " : "", strcmp(f[7], "-") ? f[7] : "");
    } else if (!strncmp(l, "OK", 2) || !strncmp(l, "ERR", 3)) {
        int list = !strcmp(wf_cmd, "list") || !strncmp(wf_cmd, "scan", 4);
        if (!strncmp(l, "ERR", 3)) { snprintf(status, sizeof(status), "%s", l + 4); if (strstr(l, "no WiFi dongle")) wf_noad = 1; }
        else if (l[2] && strcmp(wf_cmd, "status") && strcmp(wf_cmd, "saved") && strcmp(wf_cmd, "list")) snprintf(status, sizeof(status), "%s", l + 3);
        if (list || !strcmp(wf_cmd, "saved")) wf_rows();
        wf_busy = 0;
        if (!strncmp(wf_cmd, "connect", 7) || !strcmp(wf_cmd, "disconnect") || !strncmp(wf_cmd, "forget", 6)) {
            wf_send("status");
            wf_send("saved");
        }
        if (!strcmp(wf_cmd, "saved") || !strcmp(wf_cmd, "status")) wf_rows();
    }
}

static void wf_poll(void)
{
    struct pollfd pf;
    if (wf_fd >= 0) {
        pf.fd = wf_fd; pf.events = POLLIN; pf.revents = 0;
        while (poll(&pf, 1, 0) > 0) {
            char *nl;
            int r = (int)read(wf_fd, wf_in + wf_inn, sizeof(wf_in) - 1 - (size_t)wf_inn);
            if (r <= 0) { close(wf_fd); wf_fd = -1; wf_busy = 0; wf_inn = 0; wf_qn = 0; snprintf(status, sizeof(status), "The WiFi service stopped"); return; }
            wf_inn += r; wf_in[wf_inn] = 0;
            while ((nl = strchr(wf_in, '\n'))) {
                *nl = 0;
                wf_line(wf_in);
                memmove(wf_in, nl + 1, strlen(nl + 1) + 1);
                wf_inn = (int)strlen(wf_in);
            }
            if (wf_inn >= (int)sizeof(wf_in) - 1) wf_inn = 0;
        }
    }
    if (!wf_busy && wf_qn > 0) {
        static char c[1400];                                    /* ৩৮র: ৪০০ → ১৪০০ */
        int i;
        snprintf(c, sizeof(c), "%s", wf_q[0]);
        for (i = 1; i < wf_qn; i++) memcpy(wf_q[i - 1], wf_q[i], sizeof(wf_q[0]));
        wf_qn--;
        if (wf_send_now(c) < 0) wf_qn = 0;
    }
}

static void page_wifi(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    static int started;
    static char lastsel[40];
    const char *items[WF_MAXN];
    char t[240];
    int i, yy = y + 4, lh;
    if (!started || (wf_fd < 0 && !wf_busy && bt_now() - wf_spawned > 1500)) {
        if (wf_send_now("status") == 0) { started = 1; wf_send("saved"); wf_send("list"); wf_last = bt_now(); }
    }
    if (started && wf_fd >= 0 && !wf_busy && !wf_qn && bt_now() - wf_last > 3000) { wf_last = bt_now(); wf_send("status"); }
    wf_poll();
    if (wf_noad) ui_label(u->s, x, yy, "No WiFi dongle - plug in the USB WiFi (RTL8188EU or RTL8188FU). Saved networks are kept.", T->text);
    else if (wf_adapter[0]) { snprintf(t, sizeof(t), "Adapter: %s", wf_adapter); ui_label(u->s, x, yy, t, T->text); }
    else ui_label(u->s, x, yy, "WiFi: starting...", T->text_dim);
    yy += 22;
    ui_label(u->s, x, yy, wf_conn[0] ? wf_conn : "", wf_connssid[0] ? T->accent : T->text_dim);
    yy += 28;
    if (ui_do_button(u, x, yy, 190, 28, wf_busy && !strncmp(wf_cmd, "scan", 4) ? "Searching..." : "Search for networks")) {
        wf_send("scan");
        snprintf(status, sizeof(status), "Listening on 13 channels (about 3 seconds)...");
    }
    if (ui_do_button(u, x + 200, yy, 90, 28, "Refresh")) { wf_send("status"); wf_send("saved"); wf_send("list"); }
    if (wf_connssid[0] && ui_do_button(u, x + 300, yy, 110, 28, "Disconnect")) wf_send("disconnect");
    if (!wf_noad && ui_do_button(u, x + 420, yy, 150, 28, "Hidden network...")) {   /* ৩৭ত: নাম দিয়ে (তালিকায় "(hidden)") */
        char hn[40] = "", hpw[70] = "", c[400], hs[70], hp[140];
        if (ui_inputbox("Hidden network", "Name of the network (SSID):", hn, sizeof(hn)) && hn[0] &&
            ui_passwordbox("Hidden network", "Password (leave empty for an open network):", hpw, sizeof(hpw), 0)) {
            size_t pl = strlen(hpw);
            if (pl && (pl < 8 || pl > 63)) snprintf(status, sizeof(status), "A WPA2 password is 8 to 63 characters");
            else {
                wifid_hex(hn, hs);
                hp[0] = 0;
                if (pl) wifid_hex(hpw, hp);
                snprintf(c, sizeof(c), "connect %s%s%s", hs, hp[0] ? " " : "", hp);
                wf_send(c);
                snprintf(status, sizeof(status), "Looking for the hidden network %s...", hn);
            }
        }
        memset(hpw, 0, sizeof(hpw));
    }
    yy += 40;
    gfx_text(u->s, gfx_font_mono(), x, yy, "NAME (SSID)                SIGNAL    CH  SECURITY", T->text_dim);
    yy += 20;
    for (i = 0; i < wf_n; i++) items[i] = wf_row[i];
    lh = h - (yy - y) - 92;
    if (lh < 80) lh = 80;
    ui_list_font(gfx_font_mono());
    ui_do_list(u, x, yy, w, lh, items, wf_n, &wf_sel, &wf_top);
    ui_list_font(NULL);
    yy += lh + 10;
    if (wf_sel >= 0 && wf_sel < wf_n) {
        static char c[1400], hs[70], hp[1300];                     /* ৩৮র: Enterprise-এর লগইন-তথ্য hex-এ — আগে c[400], hp[140] */
        const char *ss = wf_ssid[wf_sel];
        int open = !strcmp(wf_sec[wf_sel], "OPEN") || !strcmp(wf_sec[wf_sel], "open");
        int wpa2 = !strcmp(wf_sec[wf_sel], "WPA2") || !strcmp(wf_sec[wf_sel], "WPA2/3");
        int wpa3 = !strcmp(wf_sec[wf_sel], "WPA3");                /* ৩৮র: WPA3-Personal-ও এখানে (৩৭ন থেকে চলে) */
        int ent = !strcmp(wf_sec[wf_sel], "WPA2-ENT");             /* ৩৮র: WPA2-Enterprise */
        int bx = x;
        if (strcmp(lastsel, ss)) { snprintf(lastsel, sizeof(lastsel), "%s", ss); memset(wf_pass, 0, sizeof(wf_pass)); memset(wf_epass, 0, sizeof(wf_epass)); }
        if (!open && (wpa2 || wpa3) && !wf_saved_f[wf_sel]) {
            ui_label(u->s, x, yy + 5, "Password:", T->text);
            ui_do_password(u, x + 90, yy, 260, wf_pass, sizeof(wf_pass));
            yy += 36;
        } else if (ent && !wf_saved_f[wf_sel]) {                   /* ৩৮র: username + password (PEAP/MSCHAPv2 বা TTLS) */
            ui_label(u->s, x, yy + 5, "Username:", T->text);
            ui_do_textbox(u, x + 90, yy, 260, wf_user, sizeof(wf_user));
            yy += 34;
            ui_label(u->s, x, yy + 5, "Password:", T->text);
            ui_do_password(u, x + 90, yy, 260, wf_epass, sizeof(wf_epass));
            yy += 30;
            ui_label(u->s, x, yy + 4, "Office login (802.1X). The server's certificate is not checked - for more: help wifi", T->text_dim);
            yy += 24;
        } else if (!open && !wpa2 && !wpa3 && !ent && !wf_saved_f[wf_sel]) {
            snprintf(t, sizeof(t), "%s uses %s - only open, WPA2, WPA2-Enterprise and WPA3 networks work for now.", ss, wf_sec[wf_sel]);
            ui_label(u->s, x, yy + 5, t, T->text_dim);
            yy += 36;
        }
        if (strcmp(wf_connssid, ss) && (open || wpa2 || wpa3 || ent || wf_saved_f[wf_sel])) {
            if (ui_do_button(u, bx, yy, 100, 28, "Connect")) {
                if (ent && !wf_saved_f[wf_sel]) {                  /* ৩৮র */
                    static char cred[620];
                    if (!wf_user[0] || !wf_epass[0]) snprintf(status, sizeof(status), "Give the username and the password");
                    else if (strchr(wf_user, '\n') || strchr(wf_epass, '\n')) snprintf(status, sizeof(status), "No line breaks in the username or password");
                    else {
                        snprintf(cred, sizeof(cred), "\001eap\nidentity=%s\npassword=%s\n", wf_user, wf_epass);
                        wifid_hex(ss, hs);
                        wifid_hex(cred, hp);
                        snprintf(c, sizeof(c), "connect %s %s", hs, hp);
                        wf_send(c);
                        memset(cred, 0, sizeof(cred)); memset(hp, 0, sizeof(hp)); memset(wf_epass, 0, sizeof(wf_epass));
                        snprintf(status, sizeof(status), "Logging in to %s...", ss);
                    }
                } else if (!open && !wf_saved_f[wf_sel] && wpa3 && !wf_pass[0]) snprintf(status, sizeof(status), "Give the WPA3 password");
                else if (!open && !wf_saved_f[wf_sel] && !wpa3 && strlen(wf_pass) < 8) snprintf(status, sizeof(status), "A WPA2 password is 8 to 63 characters");
                else {
                    wifid_hex(ss, hs);
                    hp[0] = 0;
                    if (!open && wf_pass[0]) wifid_hex(wf_pass, hp);
                    snprintf(c, sizeof(c), "connect %s%s%s", hs, hp[0] ? " " : "", hp);
                    wf_send(c);
                    memset(wf_pass, 0, sizeof(wf_pass));
                    snprintf(status, sizeof(status), "Connecting to %s...", ss);
                }
            }
            bx += 110;
        }
        if (wf_saved_f[wf_sel] && ui_do_button(u, bx, yy, 150, 28, "Forget network")) {
            snprintf(t, sizeof(t), "Forget \"%s\" and its password?", ss);
            if (ui_msgbox("WiFi", t, UI_MB_QUESTION | UI_MB_YESNO) == UI_YES) {
                wifid_hex(ss, hs);
                snprintf(c, sizeof(c), "forget %s", hs);
                wf_send(c);
            }
        }
    } else {
        ui_label(u->s, x, yy + 6, "Pick a network. Saved networks connect by themselves when they are in range.", T->text_dim);
    }
}

/* একটা ছোট নমুনা-জানালা সেই থিমের রঙে (শিরোনাম, বোতাম, লেখার ঘর) */
static void theme_sample(gfx_surface *s, const struct ui_theme *t, int x, int y, int w, int h, int chosen)
{
    int r = t->radius, by;
    if (chosen) gfx_round_rect(s, x - 3, y - 3, w + 6, h + 6, r + 3, t->accent);
    if (r) gfx_fill_round_rect(s, x, y, w, h, r, t->window_bg); else gfx_fill_rect(s, x, y, w, h, t->window_bg);
    if (r) gfx_fill_round_rect(s, x, y, w, 26, r, t->title_a1); else gfx_gradient_v(s, x, y, w, 26, t->title_a1, t->title_a2);
    if (r) gfx_fill_rect(s, x, y + 26 - r, w, r, t->title_a1);
    gfx_text(s, NULL, x + 10, y + 5, !strcmp(t->name, "light") ? "Light" : t->flat ? "Modern" : "Classic", t->text);
    gfx_fill_rect(s, x + w - 30, y + 4, 24, 18, t->close_hover);
    by = y + 40;
    if (r) { gfx_fill_round_rect(s, x + 12, by, 90, 28, 4, t->face); gfx_round_rect(s, x + 12, by, 90, 28, 4, t->light); }
    else { gfx_fill_rect(s, x + 12, by, 90, 28, t->face); gfx_rect(s, x + 12, by, 90, 28, t->light); gfx_hline(s, x + 12, by + 27, 90, t->dark); }
    gfx_text(s, NULL, x + 34, by + 6, "Button", t->text);
    gfx_fill_rect(s, x + 112, by + 2, w - 124, 24, t->field);
    gfx_rect(s, x + 112, by + 2, w - 124, 24, t->flat ? t->line : t->dark);
    gfx_text(s, NULL, x + 118, by + 6, "Text", t->field_text);
    gfx_fill_rect(s, x + 12, by + 40, w - 24, 22, t->select);
    gfx_text(s, NULL, x + 18, by + 43, "Selected row", GFX_WHITE);
    if (r) gfx_round_rect(s, x, y, w, h, r, t->line); else gfx_rect(s, x, y, w, h, t->dark);
}

static void page_appearance(ui_ctx *u, int x, int y, int w, int h)
{
    static int chosen = -1;
    static const char *const names[3] = { "classic", "modern", "light" };
    static const char *const labels[3] = { "Classic (rozOS 3D)", "Modern dark", "Modern light" };
    const struct ui_theme *T = ui_theme_get();
    int cw = (w - 40) / 3, chh = 150, i;
    (void)h;
    if (chosen < 0) chosen = !strcmp(T->name, "light") ? 2 : T->flat ? 1 : 0;
    ui_label(u->s, x, y + 4, "Theme for windows, buttons, menus, the panel and the taskbar", T->text);
    for (i = 0; i < 3; i++) {
        int sx = x + 4 + i * (cw + 16);
        theme_sample(u->s, ui_theme_by_name(names[i]), sx, y + 36, cw - 8, chh, chosen == i);
        if (ui_clicked(u, sx, y + 36, cw - 8, chh)) chosen = i;
        ui_do_radio(u, sx, y + chh + 50, labels[i], &chosen, i);
    }
    ui_label(u->s, x, y + chh + 86, "Modern: like Windows 11 - flat buttons with round corners, round windows with a", T->text_dim);
    ui_label(u->s, x, y + chh + 106, "shadow, the taskbar in the middle and a big Start panel.", T->text_dim);
    if (ui_do_button(u, x, y + chh + 140, 120, 28, "Apply")) {
        const char *name = names[chosen];
        if (conf_set("theme", name) == 0) {
            ui_theme_use(ui_theme_by_name(name));             /* Settings নিজে সাথে সাথে */
            snprintf(status, sizeof(status), "Theme: %s. New windows use it now; Start > Restart for the desktop.", name);
        } else {
            snprintf(status, sizeof(status), "Could not write %s: %s", roz_conf_file("theme"), strerror(errno));
        }
    }
    {                                            /* ধাপ ৩৬ঙ: taskbar-এর মাপ — বাছলেই বদলায় (rozwm conf দেখে) */
        static int tbs = -1, shown = -1;
        static const char *const tnames[3] = { "small", "medium", "large" };
        static const char *const tlabels[3] = { "Small (icons 18 px)", "Medium (32 px)", "Large (64 px)" };
        int ty = y + chh + 190;
        if (tbs < 0) {
            char v[16];
            conf_get("taskbar_size", v, sizeof(v), "medium");    /* ৩৬চ: ডিফল্ট medium */
            tbs = !strcmp(v, "small") ? 0 : !strcmp(v, "large") ? 2 : 1;
            shown = tbs;
        }
        ui_label(u->s, x, ty, "Taskbar size", T->text);
        for (i = 0; i < 3; i++) ui_do_radio(u, x + i * (cw + 16), ty + 26, tlabels[i], &tbs, i);
        if (tbs != shown) {
            if (conf_set("taskbar_size", tnames[tbs]) == 0) {
                snprintf(status, sizeof(status), "Taskbar: %s", tlabels[tbs]);
                shown = tbs;
            } else {
                snprintf(status, sizeof(status), "Could not write %s: %s", roz_conf_file("theme"), strerror(errno));
                tbs = shown;
            }
        }
    }
    {                                            /* ধাপ ৪০ড: সাহায্যের ভাষা — help আর C reference একসাথে */
        static int lang = -1, lshown = -1;
        int ly = y + chh + 254;
        if (lang < 0) lang = lshown = rozlang_get();
        ui_label(u->s, x, ly, "Help and C reference language (সাহায্যের ভাষা)", T->text);
        ui_do_radio(u, x, ly + 24, "English", &lang, 0);
        ui_do_radio(u, x + cw + 16, ly + 24, "বাংলা (Bangla)", &lang, 1);
        ui_label(u->s, x, ly + 52, "help, crefview and Code's C reference panel; pages not yet in Bangla stay English.",
                 T->text_dim);
        if (lang != lshown) {
            if (rozlang_save(lang) == 0) {
                snprintf(status, sizeof(status), "Help and C reference: %s (help -b / -e in a terminal does the same)",
                         lang ? "Bangla" : "English");
                lshown = lang;
            } else {
                snprintf(status, sizeof(status), "Could not write ~/.config/rozlang.conf: %s", strerror(errno));
                lang = lshown;
            }
        }
    }
}

/* ================= ধাপ ৩৬ট: Startup apps ================= */
/* ধাপ ৪২দ: "service:" = init root হয়ে চালায়, সব ইউজারের জন্য একটাই; বন্ধের তালিকা SVC_OFF-এ (init প্রতি সেকেন্ডে দেখে),
 * বদলানো Administrator-এর। "run:" = ডেস্কটপ চালায়, নিজের তালিকায় (~/.config/autostart-disabled) */
#define MAXSTART 32
#define SVC_OFF "/etc/autostart-disabled"
struct startapp { char file[64], name[96], run[200], panel[64], service[160]; int on; };
static struct startapp sapps[MAXSTART];
static int nsapps, sapps_read, start_top;
static long svc_until;                           /* ধাপ ৪২ধ: ততক্ষণ সেকেন্ডে একবার তালিকা আবার পড়া */

static void disabled_path(char *out, size_t n)
{
    const char *h = getenv("HOME");
    snprintf(out, n, "%s/.config/autostart-disabled", h && *h ? h : "/home");
}

static void read_start_dir(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d)) && nsapps < MAXSTART) {
        char path[400], line[256];
        size_t nl = strlen(e->d_name);
        struct startapp *a;
        FILE *f;
        int i, dup = 0;
        if (nl < 5 || strcmp(e->d_name + nl - 4, ".app")) continue;
        for (i = 0; i < nsapps; i++) if (!strcmp(sapps[i].file, e->d_name)) dup = 1;   /* rozwm-এর মতো: প্রথমটাই */
        if (dup) continue;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        if (!(f = fopen(path, "r"))) continue;
        a = &sapps[nsapps];
        memset(a, 0, sizeof(*a));
        snprintf(a->file, sizeof(a->file), "%s", e->d_name);
        snprintf(a->panel, sizeof(a->panel), "%.*s", (int)(nl - 4), e->d_name);
        while (fgets(line, sizeof(line), f)) {
            size_t l = strlen(line);
            const char *v;
            while (l && (line[l - 1] == '\n' || line[l - 1] == '\r' || line[l - 1] == ' ')) line[--l] = '\0';
            v = strchr(line, ':');
            if (!v || line[0] == '#') continue;
            v++;
            while (*v == ' ') v++;
            if (!strncmp(line, "name:", 5)) snprintf(a->name, sizeof(a->name), "%s", v);
            else if (!strncmp(line, "run:", 4)) snprintf(a->run, sizeof(a->run), "%s", v);
            else if (!strncmp(line, "service:", 8)) snprintf(a->service, sizeof(a->service), "%s", v);
            else if (!strncmp(line, "panel:", 6) && *v) snprintf(a->panel, sizeof(a->panel), "%s", v);
        }
        fclose(f);
        if (!a->name[0]) snprintf(a->name, sizeof(a->name), "%s", a->panel);
        a->on = 1;
        nsapps++;
    }
    if (d) closedir(d);
}

static void read_startapps(void)
{
    char dir[300], path[300], line[128];
    const char *h = getenv("HOME");
    FILE *f;
    int i, k;
    nsapps = 0;
    read_start_dir("/usr/share/autostart");
    snprintf(dir, sizeof(dir), "%s/.config/autostart", h && *h ? h : "/home");
    read_start_dir(dir);
    disabled_path(path, sizeof(path));
    for (k = 0; k < 2; k++) if ((f = fopen(k ? SVC_OFF : path, "r"))) {
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n ")] = 0;
            for (i = 0; i < nsapps; i++) if (!strcmp(sapps[i].file, line) && !sapps[i].service[0] == !k) sapps[i].on = 0;
        }
        fclose(f);
    }
    sapps_read = 1;
}

static int write_disabled(void)
{
    char path[300], tmp[320], dir[300];
    const char *h = getenv("HOME");
    FILE *f;
    int i;
    snprintf(dir, sizeof(dir), "%s/.config", h && *h ? h : "/home");
    mkdir(dir, 0755);
    disabled_path(path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if (!(f = fopen(tmp, "w"))) return -1;
    for (i = 0; i < nsapps; i++) if (!sapps[i].on) fprintf(f, "%s\n", sapps[i].file);
    if (fclose(f) != 0) return -1;
    if (rename(tmp, path) != 0) return -1;
    if (geteuid() != 0) return 0;
    if (!(f = fopen(SVC_OFF ".new", "w"))) return -1;   /* ধাপ ৪২দ */
    for (i = 0; i < nsapps; i++) if (!sapps[i].on && sapps[i].service[0]) fprintf(f, "%s\n", sapps[i].file);
    if (fclose(f) != 0) return -1;
    return rename(SVC_OFF ".new", SVC_OFF);
}

/* ধাপ ৪২ধ: "settings --service FILE on|off" (root) — ইউজারের Settings অনুমতির জানালা হয়ে এটা চালায় */
static int stop_startapp(const struct startapp *a);
static int service_main(const char *file, int on)
{
    char line[128];
    FILE *f, *o;
    int i, k = -1;
    read_startapps();
    for (i = 0; i < nsapps; i++) if (!strcmp(sapps[i].file, file) && sapps[i].service[0]) k = i;
    if (geteuid() != 0 || k < 0) { fprintf(stderr, "settings: %s\n", k < 0 ? "no such service" : "only an administrator can do that"); return 1; }
    if (!(o = fopen(SVC_OFF ".new", "w"))) { perror(SVC_OFF); return 1; }
    if ((f = fopen(SVC_OFF, "r"))) {             /* বাকিগুলো যেমন আছে */
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n ")] = 0;
            if (line[0] && strcmp(line, file)) fprintf(o, "%s\n", line);
        }
        fclose(f);
    }
    if (!on) fprintf(o, "%s\n", file);
    if (fclose(o) != 0 || rename(SVC_OFF ".new", SVC_OFF) != 0) { perror(SVC_OFF); return 1; }
    if (!on) stop_startapp(&sapps[k]);
    return 0;
}

/* বন্ধ করা: চলমান প্রসেস (run-এর প্রথম শব্দের নাম) থামানো আর ওপরের বারের ফাইল সরানো */
static int stop_startapp(const struct startapp *a)
{
    static char buf[65536];
    char prog[64], *p, *q;
    const char *b;
    long n;
    int killed = 0;
    snprintf(prog, sizeof(prog), "%s", a->service[0] ? a->service : a->run);
    prog[strcspn(prog, " \t")] = 0;
    b = strrchr(prog, '/');
    b = b ? b + 1 : prog;
    n = rozos_proc_list(buf, sizeof(buf) - 1);
    if (n > 0 && *b) {
        buf[n] = 0;
        for (p = strtok_r(buf, "\n", &q); p; p = strtok_r(NULL, "\n", &q)) {
            int pid, ppid, th;
            char st[16], name[64];
            unsigned long long ms, kib;
            if (sscanf(p, "%d %d %15s %llu %d %llu %63s", &pid, &ppid, st, &ms, &th, &kib, name) != 7) continue;
            if (pid > 1 && pid != getpid() && !strcmp(name, b) && kill(pid, SIGTERM) == 0) killed++;
        }
    }
    {
        char pf[200];
        snprintf(pf, sizeof(pf), "/tmp/.rozpanel/%s", a->panel);
        unlink(pf);
    }
    return killed;
}

static void page_startup(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    int i, ly = y + 74, rowh = 46, vis;
    static long svc_last;
    if (!sapps_read) read_startapps();
    if (svc_until > u->now && u->now - svc_last > 900) { svc_last = u->now; read_startapps(); }     /* ধাপ ৪২ধ */
    ui_label(u->s, x, y + 4, "Programs that start with the desktop (and their items in the top bar)", T->text);
    ui_label(u->s, x, y + 26, "Off = it does not run at all, not even in the background, and its item leaves the top bar.", T->text_dim);
    ui_label(u->s, x, y + 46, "The clock and the date always stay.", T->text_dim);
    vis = (h - (ly - y) - 44) / rowh;
    if (vis < 1) vis = 1;
    if (u->wheel && ui_hover(u, x, ly, w, vis * rowh)) start_top += u->wheel;
    if (start_top > nsapps - vis) start_top = nsapps - vis;
    if (start_top < 0) start_top = 0;
    if (nsapps == 0) ui_label(u->s, x, ly + 8, "No startup programs are installed.", T->text_dim);
    for (i = start_top; i < nsapps && i < start_top + vis; i++) {
        struct startapp *a = &sapps[i];
        int ry = ly + (i - start_top) * rowh, was = a->on;
        char sub[260];
        if (i > start_top) gfx_fill_rect(u->s, x, ry - 4, w - 10, 1, T->face_hover);
        ui_do_check(u, x + 4, ry, a->name, &a->on);
        snprintf(sub, sizeof(sub), "%s   (%s%s)", a->service[0] ? a->service : a->run, a->file, a->service[0] ? ", for all users" : "");
        ui_label(u->s, x + 30, ry + 20, sub, T->text_dim);
        if (a->on != was) {
            if (a->service[0] && geteuid() != 0) {   /* ধাপ ৪২দ */
                const char *av[7] = { "runas", "-g", "settings", "--service", a->file, a->on ? "on" : "off", NULL };
                a->on = was;                     /* ধাপ ৪২ধ: অনুমতির জানালা; তালিকা ফাইল থেকে আবার পড়া হয় */
                ui_launch(av, NULL);
                svc_until = u->now + 90000;
                snprintf(status, sizeof(status), "This one runs for all users - an administrator has to allow it");
            } else if (write_disabled() != 0) {
                a->on = was;
                snprintf(status, sizeof(status), "Could not save the startup list: %s", strerror(errno));
            } else if (!a->on) {
                int k = stop_startapp(a);
                snprintf(status, sizeof(status), "%s is off%s", a->name, k ? " - stopped now" : "");
            } else {
                snprintf(status, sizeof(status), "%s is on - %s starts it in a moment", a->name, a->service[0] ? "rozOS" : "the desktop");
            }
        }
    }
    if (ui_do_button(u, x, y + h - 46, 100, 26, "Refresh")) { read_startapps(); snprintf(status, sizeof(status), "%d startup programs", nsapps); }
}

/* ================= ধাপ ৩৮ঞ: Default apps — কোন ধরনের ফাইল কোন প্রোগ্রামে খোলে =================
 * rozOS-এর ডিফল্ট /etc/rozopen.conf; ইউজারের নিজের পছন্দ ~/.rozopen (Files > Open with... > "Always use
 * this app")। এখানে সব ধরন দেখা যায়; ইউজারের পছন্দ মুছলে (Reset) আবার rozOS-এর ডিফল্ট। */
struct defapp { char ext[32], prog[64]; int mine; };
static struct defapp dapps[200];
static int ndapps, dapps_read, dapps_top;

static void read_defapps(void)
{
    const char *files[2] = { "/etc/rozopen.conf", NULL };
    char up[300], line[300], e[32], pr[64];
    int f2, k;
    const char *h = getenv("HOME");
    snprintf(up, sizeof(up), "%s/.rozopen", h && h[0] ? h : "/home");
    files[1] = up;
    ndapps = 0;
    for (f2 = 0; f2 < 2; f2++) {
        FILE *f = fopen(files[f2], "r");
        while (f && fgets(line, sizeof(line), f)) {
            if (line[0] == '#' || sscanf(line, "%31s %63s", e, pr) != 2) continue;
            for (k = 0; k < ndapps; k++) if (!strcmp(dapps[k].ext, e)) break;
            if (k == ndapps) { if (ndapps >= 200) break; ndapps++; }
            snprintf(dapps[k].ext, sizeof(dapps[k].ext), "%s", e);
            snprintf(dapps[k].prog, sizeof(dapps[k].prog), "%s", pr);
            dapps[k].mine = f2 == 1;
        }
        if (f) fclose(f);
    }
    {                                            /* ধাপ ৩৮ঞ: ব্যবহারকারীর নিজের বাছাই আগে (ক্রম ঠিক রেখে) */
        int a, b;
        for (a = 1; a < ndapps; a++)
            for (b = a; b > 0 && dapps[b].mine && !dapps[b - 1].mine; b--) {
                struct defapp t = dapps[b]; dapps[b] = dapps[b - 1]; dapps[b - 1] = t;
            }
    }
    dapps_read = 1;
}

static void page_defapps(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    int i, ly = y + 74, rowh = 30, vis, nmine = 0;
    if (!dapps_read) read_defapps();
    ui_label(u->s, x, y + 4, "Which program opens which kind of file", T->text);
    ui_label(u->s, x, y + 26, "Change: right-click a file in Files > Open with... > tick \"Always use this app\".", T->text_dim);
    ui_label(u->s, x, y + 46, "Yours are marked; Reset gives that kind back to the rozOS default.", T->text_dim);
    vis = (h - (ly - y) - 44) / rowh;
    if (vis < 1) vis = 1;
    if (u->wheel && ui_hover(u, x, ly, w, vis * rowh)) dapps_top += u->wheel;
    if (dapps_top > ndapps - vis) dapps_top = ndapps - vis;
    if (dapps_top < 0) dapps_top = 0;
    for (i = 0; i < ndapps; i++) if (dapps[i].mine) nmine++;
    for (i = dapps_top; i < ndapps && i < dapps_top + vis; i++) {
        int ry = ly + (i - dapps_top) * rowh;
        if (i > dapps_top) gfx_fill_rect(u->s, x, ry - 3, w - 10, 1, T->face_hover);
        ui_label(u->s, x + 4, ry + 3, dapps[i].ext, T->text);
        ui_label(u->s, x + 110, ry + 3, dapps[i].prog, dapps[i].mine ? T->accent : T->text);
        ui_label(u->s, x + 300, ry + 3, dapps[i].mine ? "your choice" : "rozOS default", T->text_dim);
        if (dapps[i].mine && ui_do_button(u, x + w - 100, ry, 80, 24, "Reset")) {
            ui_assoc_set(dapps[i].ext, NULL);
            snprintf(status, sizeof(status), "%s files open with the rozOS default again", dapps[i].ext);
            read_defapps();
            break;
        }
    }
    if (ndapps > vis) {                          /* পাশে স্ক্রলবার — চাকা বা টেনে */
        int sh = vis * rowh - 6, th = sh * vis / ndapps, ty;
        if (th < 20) th = 20;
        if (u->buttons && ui_hover(u, x + w - 18, ly - 3, 16, sh)) {
            dapps_top = (u->my - ly - th / 2) * (ndapps - vis) / (sh - th > 0 ? sh - th : 1);
            if (dapps_top < 0) dapps_top = 0;
            if (dapps_top > ndapps - vis) dapps_top = ndapps - vis;
        }
        ty = ly - 3 + (sh - th) * dapps_top / (ndapps - vis);
        gfx_fill_rect(u->s, x + w - 12, ly - 3, 6, sh, T->face);
        gfx_fill_rect(u->s, x + w - 12, ty, 6, th, T->text_dim);
    }
    if (ui_do_button(u, x, y + h - 46, 100, 26, "Refresh")) { read_defapps(); snprintf(status, sizeof(status), "%d file types", ndapps); }
    if (nmine && ui_do_button(u, x + 110, y + h - 46, 150, 26, "Reset all mine")) {
        const char *hm = getenv("HOME");
        char up[300];
        if (ui_msgbox("Default apps", "Forget all your own choices?\nEvery kind of file opens with the rozOS default again.",
                      UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) {
            snprintf(up, sizeof(up), "%s/.rozopen", hm && hm[0] ? hm : "/home");
            unlink(up);
            read_defapps();
            snprintf(status, sizeof(status), "All file types open with the rozOS defaults");
        }
    }
}

/* ================= ধাপ ৪২y: Accounts — এখন শুধু পর্দা লক ================= */
/* ধাপ ৪২aa: নিজের অ্যাকাউন্ট — ছবি, দেখানোর নাম, পাসওয়ার্ড, নিজে নিজে ঢোকা; বাকিদেরটা rozaccounts (root, অনুমতির জানালা হয়ে) */
static struct ra_acct ac_me;
static gfx_surface *ac_pic;
static char ac_full[121], ac_old[RA_PW + 1], ac_new[RA_PW + 1], ac_new2[RA_PW + 1];
static int ac_ok, ac_pwview, ac_auto;
static long ac_next;

static void ac_load(const char *name)            /* সেকেন্ডে একবার: Manage accounts বা `user` মাঝে বদলাতে পারে */
{
    static char list[RA_MAX];
    const char *const none[RA_NSTR] = { 0 };
    struct ra_acct was = ac_me;
    char v[64] = "";
    ac_ok = ra_call(NULL, RA_LIST, 0, none, list, sizeof(list)) == 0 && ra_find(list, name, &ac_me);
    if (ac_ok && (!was.name[0] || strcmp(was.full, ac_me.full))) snprintf(ac_full, sizeof(ac_full), "%s", ac_me.full);
    if (ac_pic) gfx_surface_free(ac_pic);
    ac_pic = roz_face_load(name);
    roz_conf_get("autologin", v, sizeof(v));
    ac_auto = !strcmp(v, name);
}

static void ac_forget(void)
{
    ra_wipe(ac_old, sizeof(ac_old)); ra_wipe(ac_new, sizeof(ac_new)); ra_wipe(ac_new2, sizeof(ac_new2));
}

static void ac_manage(void)
{
    const char *av[] = { "runas", "-g", "rozaccounts", NULL };
    ui_launch(geteuid() ? av : av + 2, NULL);
}

static void page_password(ui_ctx *u, int x, int y)
{
    const struct ui_theme *T = ui_theme_get();
    const char *a[RA_NSTR] = { 0 };
    static int focus = 1;
    int go = 0, r;
    ui_label(u->s, x, y + 4, ac_me.haspw ? "Change your password" : "Choose a password", T->text);
    y += 36;
    if (focus) { ui_focus_next(u); focus = 0; }
    if (ac_me.haspw) {
        ui_label(u->s, x, y + 4, "Password now", T->text);
        if (ui_do_password(u, x + 150, y, 240, ac_old, (int)sizeof(ac_old)) == 2) go = 1;
        y += 34;
    }
    ui_label(u->s, x, y + 4, "New password", T->text);
    if (ui_do_password(u, x + 150, y, 240, ac_new, (int)sizeof(ac_new)) == 2) go = 1;
    y += 34;
    ui_label(u->s, x, y + 4, "The same again", T->text);
    if (ui_do_password(u, x + 150, y, 240, ac_new2, (int)sizeof(ac_new2)) == 2) go = 1;
    y += 34;
    ui_label(u->s, x, y + 4, ac_me.admin ? "An Administrator needs a password." : "Empty = no password: whoever uses this PC can then open your files.", T->text_dim);
    y += 34;
    if (ui_do_button(u, x + 150, y, 110, 28, "Change")) go = 1;
    if (ui_do_button(u, x + 270, y, 110, 28, "Cancel") || u->key == GFX_KEY_ESC) {
        u->key = 0;
        go = ac_pwview = 0;
        focus = 1;
        ac_forget();
        ui_redraw(u);
        return;
    }
    if (!go) return;
    ui_redraw(u);
    focus = 1;
    if (strcmp(ac_new, ac_new2)) { snprintf(status, sizeof(status), "The two new passwords are not the same"); return; }
    if (!ac_new[0] && ac_me.admin) { snprintf(status, sizeof(status), "An Administrator needs a password"); return; }
    if (!ac_new[0] && ui_msgbox("No password", "Without a password whoever uses this PC can open your files,\nand the lock screen keeps nobody out.\n\nGo on?", UI_MB_YESNO | UI_MB_WARN) != UI_YES) return;
    a[RA_AUTH] = a[RA_USER] = ac_me.name;
    a[RA_AUTHPW] = ac_old;
    a[RA_USERPW] = ac_new;
    r = ra_call(NULL, RA_PASSWD, 0, a, NULL, 0);
    if (r < 0) {
        snprintf(status, sizeof(status), "%s", r == RA_EWRONG ? "The password now is wrong, nothing changed" : ra_strerror(r));
        ra_wipe(ac_old, sizeof(ac_old));
        return;
    }
    snprintf(status, sizeof(status), ac_new[0] ? "Your password is changed" : "Your account has no password now");
    ac_forget();
    ac_pwview = 0;
    ac_next = 0;
}

static void page_accounts(ui_ctx *u, int x, int y, int w, int h)
{
    static const int mins[] = { 0, 5, 10, 15, 30 };
    const struct ui_theme *T = ui_theme_get();
    static int sel = -1;
    static gfx_font *big;
    struct passwd *p = geteuid() ? getpwuid(geteuid()) : NULL;
    const char *a[RA_NSTR] = { 0 };
    char v[16] = "0", l[200];
    int i, was, r;
    (void)h;
    if (!p) {
        ui_label(u->s, x, y + 4, "You did not sign in: this desktop runs as root.", T->text);
        ui_label(u->s, x, y + 26, "Start > System > Set up my account makes your own account (help rozsetup).", T->text_dim);
        if (ui_do_button(u, x, y + 60, 160, 28, "Manage accounts...")) ac_manage();
        return;
    }
    if (sel < 0) {
        roz_conf_get("lock_after", v, sizeof(v));
        for (sel = i = 0; i < 5; i++) if (mins[i] == atoi(v)) sel = i;
    }
    if (!big) big = gfx_font_system(0, 40);
    if (u->now >= ac_next) { ac_load(p->pw_name); ac_next = u->now + 1000; }
    if (!ac_ok) { ui_label(u->s, x, y + 4, ra_strerror(RA_ENOSERVICE), T->text); return; }
    if (ac_pwview) { page_password(u, x, y); return; }

    /* ---------- নিজের ---------- */
    roz_face_draw(u->s, x + 40, y + 44, 40, ac_me.name, ac_pic, big);
    ui_label(u->s, x + 98, y + 8, ac_me.full[0] ? ac_me.full : ac_me.name, T->text);
    snprintf(l, sizeof(l), "%s, %s, %s", ac_me.name, ac_me.admin ? "Administrator" : "Standard", ac_me.haspw ? "has a password" : "no password");
    ui_label(u->s, x + 98, y + 28, l, T->text_dim);
    if (ui_do_button(u, x + 98, y + 54, 140, 28, "Choose picture...")) {
        static char file[300];
        if (!file[0]) snprintf(file, sizeof(file), "%s/", roz_home("Pictures"));
        if (ui_filedlg("Choose your picture", file, sizeof(file), 0)) {
            r = roz_face_set_file(ac_me.name, file);
            snprintf(status, sizeof(status), "%s", r == 0 ? "Your picture is changed" : r == 1 ? "That file is not a picture rozOS can open" : ra_strerror(r));
        }
        ac_next = 0;
        ui_redraw(u);
    }
    if (ac_pic && ui_do_button(u, x + 248, y + 54, 130, 28, "Remove picture")) {
        r = roz_face_set_file(ac_me.name, NULL);
        snprintf(status, sizeof(status), "%s", r == 0 ? "Your picture is removed" : ra_strerror(r));
        ac_next = 0;
        ui_redraw(u);
    }
    ui_label(u->s, x, y + 108, "Name to show", T->text);
    r = ui_do_textbox(u, x + 110, y + 104, 268, ac_full, (int)sizeof(ac_full));
    if ((ui_do_button(u, x + 388, y + 102, 80, 28, "Save") || r == 2) && strcmp(ac_full, ac_me.full)) {
        a[RA_USER] = ac_me.name;
        a[RA_FULL] = ac_full;
        r = ra_call(NULL, RA_SHOWN, 0, a, NULL, 0);
        snprintf(status, sizeof(status), "%s", r == 0 ? "Your name is changed" : ra_strerror(r));
        ac_next = 0;
        ui_redraw(u);
    }
    if (ui_do_button(u, x, y + 142, 160, 28, ac_me.haspw ? "Change password..." : "Choose a password...")) { ac_pwview = 1; status[0] = 0; ui_redraw(u); }
    i = ac_auto;
    if (ui_do_check(u, x + 180, y + 147, "Sign in by itself when the computer starts", &i)) {
        const char *on[] = { "runas", "-g", "user", "autologin", "on", ac_me.name, NULL }, *off[] = { "runas", "-g", "user", "autologin", "off", NULL };
        ui_launch(i ? on : off, NULL);           /* কম্পিউটারের সবার জন্য খাটে, তাই অনুমতির জানালা; ঘরটা কাজ হলে বদলায় */
    }

    /* ---------- লক (ধাপ ৪২y) ---------- */
    ui_separator(u->s, x, y + 186, w - 10);
    ui_label(u->s, x, y + 200, "Lock the screen", T->text);
    ui_label(u->s, x, y + 220, "Your programs keep running. Unlock with your password. Also: Win+L, Start > Lock.", T->text_dim);
    if (ui_do_button(u, x, y + 244, 110, 28, "Lock now")) {
        const char *av[] = { "textmode", "-l", NULL };
        ui_launch(av, NULL);
    }
    ui_label(u->s, x, y + 288, "Lock by itself when nobody touches the keyboard or the mouse:", T->text);
    was = sel;
    for (i = 0; i < 5; i++) {
        if (mins[i]) snprintf(l, sizeof(l), "%d minutes", mins[i]);
        else snprintf(l, sizeof(l), "Never");
        ui_do_radio(u, x + 4 + i * 112, y + 312, l, &sel, i);
    }
    ui_label(u->s, x, y + 340, "Not while a program fills the whole screen (a video, a game).", T->text_dim);
    if (sel != was) {
        snprintf(v, sizeof(v), "%d", mins[sel]);
        if (conf_set("lock_after", v) == 0) snprintf(status, sizeof(status), mins[sel] ? "The screen locks after %d minutes" : "The screen does not lock by itself", mins[sel]);
        else { snprintf(status, sizeof(status), "Cannot write %s: %s", roz_conf_file("lock_after"), strerror(errno)); sel = was; }
    }

    /* ---------- বাকিদের ---------- */
    ui_separator(u->s, x, y + 372, w - 10);
    ui_label(u->s, x, y + 386, "Other people on this PC", T->text);
    ui_label(u->s, x, y + 406, "Add or delete accounts, types, passwords, the login screen. Asks for permission.", T->text_dim);
    if (ui_do_button(u, x, y + 430, 160, 28, "Manage accounts...")) ac_manage();
}

/* ================= Display (ধাপ ৪২aw) ================= */

/* পর্দার মাপ। মোড এখানেই বদলায় (rozwm নতুন মাপ নিজে দেখে), আর resolution= লেখা হয়, তাই পরের সাইন-ইনেও একই */
static void page_display(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    struct rozos_fb_info fi;
    struct rozos_fb_modes m;
    char l[200], v[32];
    int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC), i, cur = -1, sel, rows;
    FILE *f;
    memset(&m, 0, sizeof(m));
    if (fd < 0 || ioctl(fd, FBIO_ROZ_GETINFO, &fi) < 0 || ioctl(fd, FBIO_ROZ_MODES, &m) < 0) {
        ui_label(u->s, x, y + 4, "The screen does not answer.", T->text);
        if (fd >= 0) close(fd);
        return;
    }
    snprintf(l, sizeof(l), "Now: %u x %u, %s", fi.width, fi.height, m.driver);
    ui_label(u->s, x, y + 4, l, T->text);
    if (!(fi.reserved[2] & ROZ_FB_CAN_SETMODE)) {
        ui_label(u->s, x, y + 30, "The computer's firmware chose this size at start, and rozOS cannot change it", T->text_dim);
        ui_label(u->s, x, y + 48, "while running: there is no driver for this graphics card yet.", T->text_dim);
    } else {
        ui_label(u->s, x, y + 30, "Resolution:", T->text);
        for (i = 0; i < (int)m.count; i++) if (m.mode[i].width == fi.width && m.mode[i].height == fi.height) cur = i;
        sel = cur;
        rows = (h - 190) / 26;
        if (rows < 4) rows = 4;
        for (i = 0; i < (int)m.count; i++) {
            snprintf(l, sizeof(l), "%u x %u", m.mode[i].width, m.mode[i].height);
            ui_do_radio(u, x + 4 + (i / rows) * 150, y + 54 + (i % rows) * 26, l, &sel, i);
        }
        if (sel != cur && sel >= 0) {
            snprintf(v, sizeof(v), "%ux%u", m.mode[sel].width, m.mode[sel].height);
            if (ioctl(fd, FBIO_ROZ_SETMODE, ROZ_FB_SIZE(m.mode[sel].width, m.mode[sel].height)) < 0)
                snprintf(status, sizeof(status), "The screen did not take %s: %s", v, strerror(errno));
            else if (conf_set("resolution", v) == 0) snprintf(status, sizeof(status), "Resolution: %u x %u", m.mode[sel].width, m.mode[sel].height);
            else snprintf(status, sizeof(status), "Cannot write %s: %s", roz_conf_file("resolution"), strerror(errno));
        }
    }
    close(fd);
    f = fopen("/dev/gpuinfo", "r");
    if (f) {
        int ly = y + h - 120;
        ui_separator(u->s, x, ly - 10, w - 10);
        ui_label(u->s, x, ly, "NVIDIA graphics card:", T->text);
        ly += 20;
        while (fgets(l, sizeof(l), f) && ly < y + h - 10) {
            char *e = strchr(l, '='), t[240];
            const char *name;
            if (!e) continue;
            *e++ = 0;
            e[strcspn(e, "\n")] = 0;
            name = !strcmp(l, "chip") ? "Chip" : !strcmp(l, "vram_mb") ? "Video memory" : !strcmp(l, "pcie") ? "PCI Express" : !strcmp(l, "driver") ? "Driver" : NULL;
            if (!name) continue;
            snprintf(t, sizeof(t), "%s: %s%s", name, e, !strcmp(l, "vram_mb") ? " MiB" : "");
            ui_label(u->s, x, ly, t, T->text_dim);
            ly += 20;
        }
        fclose(f);
    }
}

/* ================= main ================= */

int main(int argc, char **argv)
{
    ui_ctx ui;
    int i;
    if (argc == 4 && !strcmp(argv[1], "--service")) return service_main(argv[2], !strcmp(argv[3], "on"));   /* ধাপ ৪২ধ */
    if (argc > 1) {
        static const char *const keys[S_COUNT] = { "wallpaper", "icons", "system", "performance", "processes", "disks",
                                                   "network", "wifi", "bluetooth", "fonts", "time", "appearance", "startup", "defaultapps", "firewall", "accounts", "display" };
        for (i = 0; i < S_COUNT; i++) if (!strcmp(argv[1], keys[i])) section = i;
    }
    if (gfx_init_window("Settings", 780, 540) < 0) {
        perror("settings: /dev/fb0");
        return 1;
    }
    ui_init(&ui);
    read_wall_conf();
    load_images();
    rescan_icons();
    snprintf(status, sizeof(status), "rozOS settings");
    while (ui_run(&ui)) {
        const struct ui_theme *T = ui_theme_get();
        int W = ui.w, H = ui.h, px = NAV_W + 16, py = 12, pw = W - NAV_W - 26, ph = H - 12 - 34;
        gfx_clear(ui.s, T->window_bg);
        ui_panel(ui.s, 0, 0, NAV_W, H - 26, T->face, 1);
        /* ধাপ ৩৬ঠ: আগের মতোই দেখতে, এখন Tab-এ ফোকাস পায় আর ↑ ↓ দিয়ে পাতা বদলায় (→/Enter = পাতার ভেতরে) */
        /* ধাপ ৩৯ঠ: ১৫টা পাতা — ধাপ ৩৪ → ৩৩ যাতে শেষটা নিচের status-এর ওপরে থাকে। আগে: step 34 */
        /* ধাপ ৪২y: ১৬টা পাতা — ৩৩ → ৩১; ধাপ ৪২aw: ১৭টা — ২৯ */
        ui_do_nav(&ui, 6, 10, NAV_W - 12, 29, 27, sections, S_COUNT, &section);
        (void)nav_top;
        /* প্রসেস/সিস্টেম পাতায় প্রতি সেকেন্ডে নতুন ছবি */
        ui.tick_ms = section == S_PROC || section == S_SYSTEM || section == S_NET || section == S_TIME ||
                     section == S_PERF || section == S_FW || section == S_ACCT || section == S_DISP || (section == S_START && svc_until > ui.now) ? 1000 : section == S_BT || section == S_WIFI ? 250 : 0;
        if (section != S_ACCT && ac_pwview) { ac_pwview = 0; ac_forget(); }      /* ধাপ ৪২aa: আধা-লেখা পাসওয়ার্ড রেখে যাওয়া নয় */
        switch (section) {
        case S_WALL: page_wallpaper(&ui, px, py, pw, ph); break;
        case S_ICONS: page_icons(&ui, px, py, pw, ph); break;
        case S_SYSTEM: page_system(&ui, px, py, pw, ph); break;
        case S_PERF: page_performance(&ui, px, py, pw, ph); break;
        case S_PROC: page_processes(&ui, px, py, pw, ph); break;
        case S_DISKS: page_disks(&ui, px, py, pw, ph); break;
        case S_NET: page_network(&ui, px, py, pw, ph); break;
        case S_WIFI: page_wifi(&ui, px, py, pw, ph); break;
        case S_BT: page_bluetooth(&ui, px, py, pw, ph); break;
        case S_FONTS: page_fonts(&ui, px, py, pw, ph); break;
        case S_TIME: page_time(&ui, px, py, pw, ph); break;
        case S_APPEAR: page_appearance(&ui, px, py, pw, ph); break;
        case S_START: page_startup(&ui, px, py, pw, ph); break;
        case S_DEFAPPS: page_defapps(&ui, px, py, pw, ph); break;   /* ধাপ ৩৮ঞ */
        case S_FW: page_firewall(&ui, px, py, pw, ph); break;       /* ধাপ ৩৯ঠ */
        case S_ACCT: page_accounts(&ui, px, py, pw, ph); break;     /* ধাপ ৪২y */
        case S_DISP: page_display(&ui, px, py, pw, ph); break;      /* ধাপ ৪২aw */
        }
        ui_statusbar(ui.s, 0, H - 26, W, 26, status);
        /* লেখার ঘর কী নিলে ui.key = 0 হয়ে যায় — তাই শেষে দেখা */
        if (ui.key == 'q' || ui.key == GFX_KEY_ESC) ui_quit(&ui);
    }
    gfx_quit();
    return 0;
}
