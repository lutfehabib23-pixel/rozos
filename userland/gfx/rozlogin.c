/* rozOS — rozlogin: লগইন পর্দা আর ইউজারের ডেস্কটপ (ধাপ ৪২প; Windows-এর লগইন পর্দার মতো)
 *
 * `user login on` হলে init (root) rozwm-এর জায়গায় এটা চালায়। এটা দুই ভাগে:
 *   বাবা (root)     লগইন পর্দা খোলে, তারপর পর্দা-কীবোর্ড-মাউসের মালিকানা ইউজারকে দিয়ে তার নামে `rozwm -k` চালায়। ডেস্কটপ শেষ
 *                   হলে তার সব প্রোগ্রাম বন্ধ করে, /tmp-তে তার ফেলে যাওয়া ফাইল মোছে, আবার লগইন পর্দা।
 *   --greet (সন্তান) পর্দা আঁকে, পাসওয়ার্ড rozauthd-কে দিয়ে মেলায় (RA_VERIFY), নামটা fd 3-এ লিখে শেষ। আঁকতে গিয়ে মরলেও
 *                   বাবা থাকে; পরপর ৩ বার মরলে টেক্সট মোডে, সেখানেও login নাম আর পাসওয়ার্ড চায়।
 *   rozlogin --boot  init, কম্পিউটার চালুর পরে প্রথমবার: autologin=NAME থাকলে পর্দা ছাড়াই তার ডেস্কটপ (ধাপ ৪২ফ)
 *   rozlogin --test  দেখার জন্য (ডেস্কটপ বা টেক্সট মোড থেকে root): পাসওয়ার্ড মেলায়, কাউকে ঢোকায় না; Esc = বেরোনো
 *
 * exit code: 0 = টেক্সট মোড, 3 = মাঝে `user login off` হয়েছে, 4 = পর্দা আনা গেল না (init.c)।
 * পেছনের ছবি শুধু সিস্টেমের (/etc/rozos.conf, /usr/share-এর): ইউজারের ছবি root হয়ে খোলা হয় না।
 * static: লাইব্রেরি নষ্ট হলেও চলে। help rozlogin */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <dirent.h>
#include <pwd.h>
#include <grp.h>
#include <termios.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <rozos.h>
#include <rozui.h>
#include <rozglyph.h>
#include <rozauth.h>
#include <rozwm_proto.h>

#define LAST_FILE "/var/cache/rozlogin-last"     /* শেষ কে ঢুকেছিল: পরের বার সে-ই আগে বাছা */
#define USERS_MAX 32                             /* rozauthd ২০টার বেশি বানায় না */
#define IDLE_S 120                               /* এতক্ষণ কিছু না করলে আবার ঘড়ির পর্দা */

static void sys_conf(const char *key, char *out, size_t n)
{
    FILE *f = fopen("/etc/rozos.conf", "r");
    char l[300];
    size_t k = strlen(key);
    out[0] = 0;
    while (f && fgets(l, sizeof(l), f)) if (!strncmp(l, key, k) && l[k] == '=') {
        l[strcspn(l, "\r\n")] = 0;
        snprintf(out, n, "%s", l + k + 1);
    }
    if (f) fclose(f);
}
static int login_on(void) { char v[16]; sys_conf("login", v, sizeof(v)); return !strcmp(v, "on"); }

/* ==================== পর্দা (--greet) ==================== */

static gfx_font *f_clock, *f_date, *f_name, *f_face;
static gfx_surface *bg_clear, *bg_dim;           /* ঘড়ির পর্দার আর লগইনের (আবছা) পেছনটা */
static struct ra_acct who[USERS_MAX];
static int nwho;

static void shade(gfx_surface *s, int pct)
{
    int x, y;
    for (y = 0; y < s->h; y++) for (x = 0; x < s->w; x++) {
        uint32_t *c = &s->px[y * s->stride + x];
        *c = GFX_RGB((int)(*c >> 16 & 255) * pct / 100, (int)(*c >> 8 & 255) * pct / 100, (int)(*c & 255) * pct / 100);
    }
}

static void make_bg(int w, int h)
{
    char p[200], sty[16];
    gfx_surface *img = NULL;
    int y;
    if (!(bg_clear = gfx_surface_new(w, h)) || !(bg_dim = gfx_surface_new(w, h))) return;
    sys_conf("wallpaper", p, sizeof(p));
    sys_conf("wallpaper_style", sty, sizeof(sty));
    if (!strncmp(p, "/usr/share/", 11) && !strstr(p, "/../")) img = gfx_load_image(p);
    if (img && img->w > 0 && img->h > 0) {
        int dw = w, dh = h;
        if (!strcmp(sty, "fill")) {
            dh = (int)((long)img->h * w / img->w);
            if (dh < h) { dh = h; dw = (int)((long)img->w * h / img->h); }
        }
        gfx_blit_scaled_smooth(bg_clear, (w - dw) / 2, (h - dh) / 2, dw, dh, img);
    } else for (y = 0; y < h; y++) gfx_hline(bg_clear, 0, y, w, GFX_RGB(14 + 14 * y / h, 40 + 30 * y / h, 78 + 60 * y / h));
    if (img) gfx_surface_free(img);
    if ((img = gfx_surface_new(w / 40 + 1, h / 40 + 1))) {           /* ঝাপসা: খুব ছোট করে আবার বড়, তাই ছবির লেখা নামের সাথে মেশে না */
        gfx_blit_scaled_smooth(img, 0, 0, img->w, img->h, bg_clear);
        gfx_blit_scaled_smooth(bg_dim, 0, 0, w, h, img);
        gfx_surface_free(img);
    }
    shade(bg_clear, 75);                         /* সাদা লেখা পড়া যায় */
    shade(bg_dim, 60);
}

static void centre(gfx_surface *s, gfx_font *f, int cx, int y, const char *t, uint32_t c)
{
    gfx_text(s, f, cx - gfx_text_width(f, t) / 2, y, t, c);
}

static void pointer(gfx_surface *s, int x, int y)
{
    int i;
    for (i = 0; i < 17; i++) {
        int w = i < 12 ? i : 17 - i;
        gfx_hline(s, x, y + i, w + 1, GFX_RGB(0, 0, 0));
        if (w > 1) gfx_hline(s, x + 1, y + i, w - 1, GFX_RGB(255, 255, 255));
    }
}

static const char *shown(const struct ra_acct *a) { return a->full[0] ? a->full : a->name; }

static void face(gfx_surface *s, int cx, int cy, int r, const struct ra_acct *a, gfx_font *f)
{
    static const uint32_t col[] = { GFX_RGB(0, 120, 212), GFX_RGB(16, 124, 100), GFX_RGB(136, 82, 190), GFX_RGB(196, 88, 40), GFX_RGB(180, 50, 90), GFX_RGB(70, 98, 140) };
    unsigned h = 0;
    char t[2] = { a->name[0], 0 };
    const char *p;
    for (p = a->name; *p; p++) h = h * 31 + (unsigned char)*p;
    if (t[0] >= 'a' && t[0] <= 'z') t[0] = (char)(t[0] - 32);
    ug_fill_circle(s, (float)cx, (float)cy, (float)r, col[h % (sizeof(col) / sizeof(col[0]))]);
    gfx_text(s, f, cx - gfx_text_width(f, t) / 2, cy - (f == NULL ? 8 : r / 2 + r / 8), t, GFX_WHITE);
}

static int load_accounts(void)
{
    static char list[RA_MAX];
    const char *const none[RA_NSTR] = { 0 };
    const char *p = list;
    struct ra_acct a;
    int i, r = RA_ENOSERVICE;
    for (i = 0; i < 50 && (r = ra_call(NULL, RA_LIST, 0, none, list, sizeof(list))) == RA_ENOSERVICE; i++) usleep(100000);   /* বুটে সার্ভিস এখনো উঠছে */
    if (r < 0) return r;
    for (nwho = 0; nwho < USERS_MAX && ra_next(&p, &a); ) if (strcmp(a.name, RA_ADMIN)) who[nwho++] = a;
    return nwho ? 0 : RA_ENOACCT;
}

/* 0 = কেউ ঢুকেছে (নাম fd 3-এ), 1 = পর্দা হলো না, 2 = --test শেষ */
static int greet(const char *note, int clock_first, int testing)
{
    char pw[RA_PW + 1] = "", msg[160], last[RA_NAME + 2] = "", l[80], utc[16];
    int r, i, sel = 0, clock = clock_first, off = 0, ask = 0, focus = 1, bad = 0;
    FILE *f;
    long idle, start;
    ui_ctx u;
    if ((r = load_accounts()) < 0) { fprintf(stderr, "rozlogin: %s\n", ra_strerror(r)); return 1; }
    if ((f = fopen(LAST_FILE, "r"))) { if (fgets(last, sizeof(last), f)) last[strcspn(last, "\r\n")] = 0; fclose(f); }
    for (i = 0; i < nwho; i++) if (!strcmp(who[i].name, last)) sel = i;
    sys_conf("utc_offset", utc, sizeof(utc));
    if (utc[0]) {
        int hh = 0, mm = 0;
        sscanf(utc + (*utc == '-' || *utc == '+'), "%d:%d", &hh, &mm);
        off = (*utc == '-' ? -1 : 1) * (hh * 60 + mm);
    }
    snprintf(msg, sizeof(msg), "%s", note);
    gfx_input_keyboard_only(1);
    if (gfx_init_fullscreen() < 0) return 1;
    ui_init(&u);
    f_clock = gfx_font_system(0, 88);
    f_date = gfx_font_system(0, 26);
    f_name = gfx_font_system(0, 28);
    f_face = gfx_font_system(0, 64);
    u.tick_ms = 500;
    start = idle = gfx_ticks_ms();
    while (ui_run(&u)) {
        time_t now = time(NULL) + off * 60;
        struct tm *t = gmtime(&now);
        int cx = u.w / 2, y, go = 0, power = 0;
        char ampm = t->tm_hour >= 12 ? 'P' : 'A';
        if (!bg_clear) { make_bg(u.w, u.h); start = gfx_ticks_ms(); u.key = u.pressed = 0; }
        if (u.had_input) idle = gfx_ticks_ms();
        else if (!clock && gfx_ticks_ms() - idle > IDLE_S * 1000L) { clock = 1; ask = 0; ra_wipe(pw, sizeof(pw)); }
        if (testing && u.key == GFX_KEY_ESC && clock) return 2;
        if (clock) {                             /* ---------- ঘড়ি ---------- */
            if (bg_clear) gfx_blit(u.s, 0, 0, bg_clear, 0, 0, u.w, u.h);
            snprintf(l, sizeof(l), "%d:%02d", t->tm_hour % 12 ? t->tm_hour % 12 : 12, t->tm_min);
            y = u.h / 5;
            centre(u.s, f_clock, cx, y, l, GFX_WHITE);
            snprintf(l, sizeof(l), "%cM", ampm);
            centre(u.s, f_date, cx, y + 104, l, GFX_RGB(220, 225, 235));
            strftime(l, sizeof(l), "%A, %d %B %Y", t);
            centre(u.s, f_date, cx, y + 142, l, GFX_WHITE);
            centre(u.s, NULL, cx, u.h - 60, "Press a key or click to sign in", GFX_RGB(210, 215, 225));
            if ((u.key || u.pressed) && gfx_ticks_ms() - start > 500) {      /* বুটের সময় জমে থাকা কী নয় */
                clock = 0;
                focus = 1;
                u.key = 0;
                ui_redraw(&u);
            }
            pointer(u.s, u.mx, u.my);
            continue;
        }
        /* ---------- নাম আর পাসওয়ার্ড ---------- */
        if (bg_dim) gfx_blit(u.s, 0, 0, bg_dim, 0, 0, u.w, u.h);
        if (u.key == GFX_KEY_ESC) {
            if (ask) ask = 0;
            else { clock = 1; ra_wipe(pw, sizeof(pw)); msg[0] = 0; ui_redraw(&u); continue; }
        }
        snprintf(l, sizeof(l), "%d:%02d %cM", t->tm_hour % 12 ? t->tm_hour % 12 : 12, t->tm_min, ampm);
        gfx_text(u.s, NULL, u.w - 24 - gfx_text_width(NULL, l), 20, l, GFX_WHITE);
        y = u.h / 2 - 170;
        if (y < 40) y = 40;
        face(u.s, cx, y + 62, 62, &who[sel], f_face);
        centre(u.s, f_name, cx, y + 142, shown(&who[sel]), GFX_WHITE);
        if (who[sel].admin) centre(u.s, NULL, cx, y + 176, "Administrator", GFX_RGB(190, 198, 212));
        y += 206;
        if (who[sel].haspw) {
            if (focus) ui_focus_next(&u);
            if (ui_do_password(&u, cx - 140, y, 240, pw, (int)sizeof(pw)) == 2) go = 1;
            if (ui_do_button(&u, cx + 106, y, 34, UI_TEXTBOX_H, "")) go = 1;
            ug_glyph(u.s, UG_ARROW_RIGHT, cx + 114, y + (UI_TEXTBOX_H - 18) / 2, 18, ui_theme_get()->text);
        } else {
            if (ui_do_button(&u, cx - 60, y, 120, 32, "Sign in")) go = 1;
            else if (u.key == '\n' || u.key == '\r') go = 1;
        }
        focus = 0;
        if (go && !ask) {
            const char *s[RA_NSTR] = { 0 };
            if (who[sel].haspw && !pw[0]) { snprintf(msg, sizeof(msg), "Type the password."); r = 1; }
            else {
                centre(u.s, NULL, cx, y + 44, who[sel].haspw ? "Checking..." : "Signing in...", GFX_WHITE);
                gfx_present();
                s[RA_USER] = who[sel].name;
                s[RA_USERPW] = pw;
                /* পাসওয়ার্ড ছাড়া অ্যাকাউন্ট: তালিকাটা এখনই আবার দেখা, মাঝে কেউ পাসওয়ার্ড দিয়ে থাকতে পারে */
                if (who[sel].haspw) r = ra_call(NULL, RA_VERIFY, 0, s, NULL, 0);
                else {
                    char nm[RA_NAME + 1];
                    strcpy(nm, who[sel].name);
                    r = load_accounts();
                    for (i = 0; r == 0 && i < nwho && strcmp(who[i].name, nm); i++) { }
                    if (r == 0) { sel = i < nwho ? i : 0; r = i < nwho && !who[sel].haspw ? 0 : 1; }
                    if (r == 1) snprintf(msg, sizeof(msg), "This account has changed. Try again.");
                }
                ra_wipe(pw, sizeof(pw));
                if (r == 0 && testing) snprintf(msg, sizeof(msg), "Correct. (Only a test: press Esc twice to leave.)");
                else if (r == 0) {
                    r = (int)strlen(who[sel].name);
                    return write(3, who[sel].name, (size_t)r) == r ? 0 : 1;
                } else if (r == RA_EWRONG) {
                    snprintf(msg, sizeof(msg), "The password is wrong. Try again.%s", ++bad >= 3 ? " (Is Caps Lock on?)" : "");
                } else if (r < 0) snprintf(msg, sizeof(msg), "%.150s", ra_strerror(r));
            }
            focus = 1;
            ui_redraw(&u);
        }
        if (msg[0]) centre(u.s, NULL, cx, y + 44, msg, GFX_RGB(255, 205, 150));
        /* নিচে বাঁয়ে সব অ্যাকাউন্ট */
        if (nwho > 1) {
            int h = 44, rows = (u.h - 80) / h, cols = (nwho + rows - 1) / rows;
            if (rows > nwho) rows = nwho;
            for (i = 0; i < nwho; i++) {
                int bx = 20 + (i / rows) * 230, by = u.h - 20 - (rows - i % rows) * h;
                if (cols > 1 && bx + 220 > cx - 150) break;      /* মাঝের ঘরের ওপরে নয় */
                if (i == sel) ug_fill_rrect(u.s, bx, by, 220, h - 4, 6, GFX_RGB(0, 95, 170));
                else if (ui_hover(&u, bx, by, 220, h - 4)) ug_fill_rrect(u.s, bx, by, 220, h - 4, 6, GFX_RGB(70, 78, 92));
                face(u.s, bx + 22, by + 20, 15, &who[i], NULL);
                gfx_set_clip(u.s, bx, by, 212, h);
                gfx_text(u.s, NULL, bx + 48, by + 12, shown(&who[i]), GFX_WHITE);
                gfx_reset_clip(u.s);
                if (ui_clicked(&u, bx, by, 220, h - 4) && i != sel) {
                    sel = i;
                    ra_wipe(pw, sizeof(pw));
                    msg[0] = 0;
                    focus = 1;
                    ui_redraw(&u);
                }
            }
            if ((u.key == GFX_KEY_UP || u.key == GFX_KEY_DOWN) && !ask) {
                sel = (sel + (u.key == GFX_KEY_UP ? nwho - 1 : 1)) % nwho;
                ra_wipe(pw, sizeof(pw));
                msg[0] = 0;
                focus = 1;
                ui_redraw(&u);
            }
        }
        /* নিচে ডানে Restart, Shut down: ভুল ক্লিকে নয়, একবার জিজ্ঞেস করে */
        if (ask) {
            const char *q = ask == 'r' ? "Restart this PC?" : "Shut down this PC?";
            gfx_text(u.s, NULL, u.w - 250 - gfx_text_width(NULL, q), u.h - 45, q, GFX_WHITE);
            if (ui_do_button(&u, u.w - 236, u.h - 52, 104, 32, "Yes")) power = ask;
            if (ui_do_button(&u, u.w - 124, u.h - 52, 104, 32, "No")) { ask = 0; focus = 1; ui_redraw(&u); }
        } else {
            if (ui_do_button(&u, u.w - 236, u.h - 52, 104, 32, "Restart")) ask = 'r';
            if (ui_do_button(&u, u.w - 124, u.h - 52, 104, 32, "Shut down")) ask = 'p';
            if (ask) ui_redraw(&u);
        }
        if (power && !testing) {
            pid_t c;
            gfx_clear(u.s, GFX_RGB(0, 0, 0));
            centre(u.s, f_date, cx, u.h / 2 - 16, power == 'r' ? "Restarting..." : "Shutting down...", GFX_WHITE);
            gfx_present();
            if ((c = fork()) == 0) {
                if (power == 'r') execl("/bin/reboot", "reboot", (char *)NULL);
                else execl("/bin/poweroff", "poweroff", (char *)NULL);
                _exit(127);
            }
            if (c > 0) waitpid(c, NULL, 0);
            sleep(5);
        }
        if (power) ask = 0;
        pointer(u.s, u.mx, u.my);
    }
    return testing ? 2 : 1;
}

/* ==================== বাবা ==================== */

/* ওই ইউজার হয়ে: kill = তার সব প্রোগ্রাম; নইলে /tmp-তে তার সব ফাইল। তার ক্ষমতায় চলে, তাই অন্য কারও কিছুতে হাত পড়ে না */
static void rm_own(const char *p, uid_t uid, int depth)
{
    DIR *d = opendir(p);
    struct dirent *e;
    struct stat st;
    char f[1024];
    if (!d) return;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (snprintf(f, sizeof(f), "%s/%s", p, e->d_name) >= (int)sizeof(f) || lstat(f, &st) < 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (st.st_uid == uid) chmod(f, 0700);
            if (depth < 30 && (st.st_uid == uid || depth == 0)) rm_own(f, uid, depth + 1);
            if (st.st_uid == uid) rmdir(f);
        } else if (st.st_uid == uid) unlink(f);
    }
    closedir(d);
}

static int kill_own(int sig)
{
    static char b[65536];
    long n = rozos_proc_list(b, sizeof(b) - 1);
    char *p = b;
    int left = 0;
    if (n < 0) return 0;
    b[n] = 0;
    while (p && *p) {
        int pid = atoi(p);
        if (pid > 1 && pid != getpid() && kill(pid, sig) == 0) left++;
        p = strchr(p, '\n');
        if (p) p++;
    }
    return left;
}

static int as_user(uid_t uid, gid_t gid, int what)
{
    int st = 0, i;
    pid_t c = fork();
    if (c == 0) {
        if (setgroups(0, NULL) < 0 || setgid(gid) < 0 || setuid(uid) < 0 || getuid() != uid) _exit(1);
        if (what == 't') { rm_own("/tmp", uid, 0); _exit(0); }
        if (kill_own(SIGTERM)) for (i = 0; i < 20 && kill_own(0); i++) usleep(100000);       /* ২ সেকেন্ড নিজে বন্ধ হওয়ার */
        for (i = 0; i < 50 && kill_own(SIGKILL); i++) usleep(50000);
        _exit(0);
    }
    if (c > 0) while (waitpid(c, &st, 0) < 0 && errno == EINTR) { }
    return st;
}

/* ডেস্কটপের ভাগ করা ফাইলের নাম বাঁধা; আগে অন্য কেউ (root ডেস্কটপ, বা বিদ্যুৎ যাওয়ার আগের ইউজার) বানিয়ে থাকলে এই ইউজার কপি-পেস্ট করতে পারত না */
static void free_names(uid_t uid)
{
    static const char *const n[] = { ".clipboard", ".rozdnd", ".rozfiles-clip", ".rozpaint-clip", ".rozbn-mode", ".rozwm", ".rozai", ".rozphone-thumbs", NULL };
    struct stat st;
    char p[64];
    int i;
    for (i = 0; n[i]; i++) {
        snprintf(p, sizeof(p), "/tmp/%s", n[i]);
        if (lstat(p, &st) < 0 || st.st_uid == uid) continue;
        if (!S_ISDIR(st.st_mode)) unlink(p);
        else if (st.st_uid == 0) { rm_own(p, 0, 1); rmdir(p); }
        else as_user(st.st_uid, st.st_gid, 't');
    }
}

static void give_devices(uid_t uid)
{
    static const char *const d[] = { "/dev/fb0", "/dev/kbd", "/dev/keyev", "/dev/mouse", NULL };
    int i;
    for (i = 0; d[i]; i++) if (chown(d[i], uid, 0) < 0 && errno != ENOENT) fprintf(stderr, "rozlogin: %s: %s\n", d[i], strerror(errno));
}

/* ফেরত rozwm-এর exit code, signal হলে 128+n, শুরুই না হলে -1 */
static int session(const char *name)
{
    static char e_home[200], e_user[40], e_log[40], e_path[260], e_shell[80];
    static char *env[] = { e_path, e_home, e_user, e_log, e_shell, (char *)(uintptr_t)"TERM=rozos", (char *)(uintptr_t)"ROZ_SESSION=1", NULL };
    struct passwd *p = getpwnam(name);
    struct group *g = getgrnam(RA_ADMIN);
    uid_t uid;
    gid_t gid, ag = g ? g->gr_gid : 0;
    int st = 0, i, admin = 0;
    pid_t c;
    FILE *f;
    if (!p || p->pw_uid < 1000) return -1;
    uid = p->pw_uid; gid = p->pw_gid;
    for (i = 0; g && g->gr_mem && g->gr_mem[i]; i++) if (!strcmp(g->gr_mem[i], name)) admin = 1;
    snprintf(e_home, sizeof(e_home), "HOME=%s", p->pw_dir);
    snprintf(e_user, sizeof(e_user), "USER=%s", name);
    snprintf(e_log, sizeof(e_log), "LOGNAME=%s", name);
    snprintf(e_path, sizeof(e_path), "PATH=/bin:/usr/bin:/usr/local/bin:%s/bin", p->pw_dir);
    snprintf(e_shell, sizeof(e_shell), "SHELL=%s", p->pw_shell && access(p->pw_shell, X_OK) == 0 ? p->pw_shell : "/bin/rozsh");
    if ((f = fopen(LAST_FILE, "w"))) { fprintf(f, "%s\n", name); fclose(f); }
    free_names(uid);
    give_devices(uid);
    c = fork();
    if (c == 0) {
        static char *const av[] = { "rozwm", "-k", NULL };
        signal(SIGINT, SIG_DFL);
        for (i = 3; i < 64; i++) close(i);
        umask(022);
        if (setgroups(admin && ag ? 1 : 0, &ag) < 0 || setgid(gid) < 0 || setuid(uid) < 0 || getuid() != uid) _exit(126);
        if (chdir(e_home + 5) < 0 && chdir("/") < 0) { }
        execve("/bin/rozwm", av, env);
        _exit(127);
    }
    if (c > 0) while (waitpid(c, &st, 0) < 0 && errno == EINTR) { }
    give_devices(0);
    as_user(uid, gid, 'k');
    as_user(uid, gid, 't');
    if (c < 0) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
}

/* লগইন পর্দা; name-এ কে। 0 = ঠিক, 1 = প্রোগ্রামটা মরেছে বা পর্দা পায়নি */
static int ask_who(const char *note, int first, char name[RA_NAME + 1])
{
    int fd[2], st = 0;
    ssize_t n;
    pid_t c;
    name[0] = 0;
    if (pipe(fd) < 0) return 1;
    c = fork();
    if (c == 0) {
        close(fd[0]);
        if (fd[1] != 3) { dup2(fd[1], 3); close(fd[1]); }
        execl("/bin/rozlogin", "rozlogin", "--greet", first ? "clock" : "name", note, (char *)NULL);
        _exit(127);
    }
    close(fd[1]);
    n = c > 0 ? read(fd[0], name, RA_NAME) : -1;
    name[n > 0 ? n : 0] = 0;
    close(fd[0]);
    if (c > 0) while (waitpid(c, &st, 0) < 0 && errno == EINTR) { }
    return !name[0] || st != 0;
}

int main(int argc, char **argv)
{
    char name[RA_NAME + 1];
    const char *note = "";
    struct termios tio;
    int fails = 0, first = 1, boot = argc == 2 && !strcmp(argv[1], "--boot"), r;
    if (geteuid() != 0) {
        fprintf(stderr, "rozlogin: started by init when the login screen is on (user login on)\n");
        return 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--test")) return greet("This is only a test.", 1, 1) == 2 ? 0 : 1;
    if (argc == 4 && !strcmp(argv[1], "--greet")) return greet(argv[3], !strcmp(argv[2], "clock"), 0);
    if ((argc != 1 && !boot) || getppid() != 1) {
        fprintf(stderr, "usage: rozlogin --test   (help rozlogin)\n");
        return 2;
    }
    signal(SIGINT, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    if (tcgetattr(0, &tio) == 0) {               /* কনসোলে লেখা অক্ষর যেন টেক্সট মোডে জমে না থাকে, দেখাও না যায় */
        struct termios t = tio;
        t.c_lflag &= ~(tcflag_t)(ECHO | ICANON | ISIG);
        tcsetattr(0, TCSANOW, &t);
    }
    give_devices(0);
    for (;;) {
        long t0 = (long)time(NULL);
        if (!login_on()) { r = 3; break; }
        name[0] = 0;
        if (boot) {                              /* ধাপ ৪২ফ: শুধু কম্পিউটার চালুর পরে প্রথমবার; Sign out বা ক্র্যাশের পরে নয় */
            struct passwd *p;
            char v[64];
            sys_conf("autologin", v, sizeof(v));
            if (v[0] && strlen(v) <= RA_NAME && (p = getpwnam(v)) && p->pw_uid >= 1000) strcpy(name, v);
            boot = 0;
        }
        if (!name[0] && ask_who(note, first, name)) {
            if ((long)time(NULL) - t0 > 30) fails = 0;
            if (++fails >= 3) { printf("rozlogin: the login screen does not start - text mode\n"); r = 4; break; }
            sleep(1);
            continue;
        }
        fails = first = 0;
        r = session(name);
        printf("rozlogin: the desktop of %s ended (code %d)\n", name, r);
        if (r == 0) break;                       /* Start > Text mode, `textmode` */
        note = r == ROZWM_SIGNOUT ? "" : "The desktop stopped unexpectedly. Please sign in again.";
    }
    if (tcgetattr(0, &tio) == 0) {
        tio.c_lflag |= ECHO | ICANON | ISIG;
        tcsetattr(0, TCSAFLUSH, &tio);
    }
    return r;
}
