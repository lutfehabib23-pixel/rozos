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
 * লক (ধাপ ৪২y): rozwm fd 3-এ 'L' দিলে বাবা FBIO_ROZ_SECURE 2 (fbdev.c) দিয়ে পর্দা আর কীবোর্ড ডেস্কটপের কাছ থেকে সরায়, তারপর
 * `--greet lock NAME`: একই পর্দা, শুধু ওই একজনের। সেটা মরলে আবার আনে; ঠিক পাসওয়ার্ড না হওয়া পর্যন্ত কিছু খোলে না।
 *
 * exit code: 0 = টেক্সট মোড, 3 = মাঝে `user login off` হয়েছে, 4 = পর্দা আনা গেল না (init.c)।
 * পেছনের ছবি শুধু সিস্টেমের (/etc/rozos.conf, /usr/share-এর): ইউজারের ছবি root হয়ে খোলা হয় না।
 * ইউজারের নিজের ছবি (ধাপ ৪২aa) আসে rozauthd-এর রাখা কাঁচা পিক্সেল থেকে (rozface.h), তার ছবির ফাইল থেকে নয়।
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
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/fb.h>
#include <poll.h>
#include <rozos.h>
#include <rozui.h>
#include <rozglyph.h>
#include <rozauth.h>
#include <rozface.h>
#include <rozwm_proto.h>

#define LAST_FILE "/var/cache/rozlogin-last"     /* শেষ কে ঢুকেছিল: পরের বার সে-ই আগে বাছা */
#define USERS_MAX 32                             /* rozauthd ২০টার বেশি বানায় না */
#define PILL_H 40                                /* ধাপ ৪২y: পাসওয়ার্ডের গোল ঘর */
#define ICON_D 44                                /* Restart আর Shut down-এর গোল আইকন */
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

/* ধাপ ৪২ab: ৮ বিটে নামানোর আগে ০-২৫৫ মাপের হালকা দানা (interleaved gradient noise), নইলে গাঢ় রঙের ঢাল ধাপ ধাপ রেখা হয়ে দেখায় */
static unsigned grain(int x, int y) { return (unsigned)((((unsigned)x * 4397u + (unsigned)y * 382u) & 0xFFFF) * 3391u >> 6 & 0xFFFF) >> 8; }

static void shade(gfx_surface *s, int pct)
{
    int x, y;
    for (y = 0; y < s->h; y++) for (x = 0; x < s->w; x++) {
        uint32_t *c = &s->px[y * s->stride + x];
        unsigned n = grain(x, y), k = (unsigned)pct * 256 / 100;
        *c = GFX_RGB(((*c >> 16 & 255) * k + n) >> 8, ((*c >> 8 & 255) * k + n) >> 8, ((*c & 255) * k + n) >> 8);
    }
}

/* এক সারি বা কলামে চলন্ত গড় (দুপাশে r ঘর); ধারে শেষ রংটাই */
static void box(uint16_t *p, int n, int step, int r, uint16_t *t)
{
    unsigned sum = 0;
    int i;
    for (i = 0; i < n; i++) t[i] = p[i * step];
    for (i = -r; i <= r; i++) sum += t[i < 0 ? 0 : i < n ? i : n - 1];
    for (i = 0; i < n; i++) {
        int a = i - r, b = i + r + 1;
        p[i * step] = (uint16_t)((sum + (unsigned)r) / (unsigned)(2 * r + 1));
        sum += t[b < n ? b : n - 1];
        sum -= t[a < 0 ? 0 : a];
    }
}

/* ধাপ ৪২ab: সত্যিকারের ঝাপসা: ৮ ভাগের এক মাপে তিনবার গড় (প্রায় Gaussian), হিসাব ১৬ বিটে, তারপর বড় করা। আগে ৪০ ভাগ ছোট করে সরাসরি বড় করা
 * হতো, তাতে চৌকো দাগ দেখা যেত। ছবির লেখা নামের সাথে মেশে না, আগের মতোই। ফেরত -1 = মেমোরি নেই */
static int soften(gfx_surface *d, const gfx_surface *src, int pct)
{
    int w = d->w / 8 + 2, h = d->h / 8 + 2, i, k, x, y, c, m = w > h ? w : h;
    unsigned mul = (unsigned)pct * 256 / 100;
    gfx_surface *q = gfx_surface_new(w, h);
    uint16_t *v = (uint16_t *)malloc(sizeof(uint16_t) * 3 * (size_t)w * (size_t)h), *t = (uint16_t *)malloc(sizeof(uint16_t) * (size_t)m);
    if (!q || !v || !t) { if (q) gfx_surface_free(q); free(v); free(t); return -1; }
    gfx_blit_scaled_smooth(q, 0, 0, w, h, src);
    for (i = 0; i < w * h; i++) for (c = 0; c < 3; c++) v[i * 3 + c] = (uint16_t)((q->px[i / w * q->stride + i % w] >> (16 - 8 * c) & 255) << 8);
    for (k = 0; k < 3; k++) for (c = 0; c < 3; c++) {
        for (y = 0; y < h; y++) box(v + y * w * 3 + c, w, 3, 3, t);
        for (x = 0; x < w; x++) box(v + x * 3 + c, h, w * 3, 3, t);
    }
    for (y = 0; y < d->h; y++) {
        unsigned fy = (unsigned)y * (unsigned)(h - 1) * 256u / (unsigned)d->h, gy = fy & 255;
        const uint16_t *r0 = v + (fy >> 8) * (unsigned)w * 3, *r1 = r0 + w * 3;
        for (x = 0; x < d->w; x++) {
            unsigned fx = (unsigned)x * (unsigned)(w - 1) * 256u / (unsigned)d->w, gx = fx & 255, n = grain(x, y), o[3];
            const uint16_t *a = r0 + (fx >> 8) * 3, *b = r1 + (fx >> 8) * 3;
            for (c = 0; c < 3; c++) {
                unsigned up = (a[c] * (256 - gx) + a[c + 3] * gx) >> 8, lo = (b[c] * (256 - gx) + b[c + 3] * gx) >> 8;
                o[c] = ((((up * (256 - gy) + lo * gy) >> 8) * mul >> 8) + n) >> 8;
            }
            d->px[y * d->stride + x] = GFX_RGB(o[0], o[1], o[2]);
        }
    }
    gfx_surface_free(q);
    free(v);
    free(t);
    return 0;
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
    if (soften(bg_dim, bg_clear, 60) < 0) { gfx_blit(bg_dim, 0, 0, bg_clear, 0, 0, w, h); shade(bg_dim, 35); }
    shade(bg_clear, 75);                         /* সাদা লেখা পড়া যায় */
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

/* ধাপ ৪২aa: নিজের ছবি (rozface.h: বাঁধা মাপের কাঁচা পিক্সেল, ছবির ফাইল নয়), না থাকলে আগের মতো রঙিন গোলে প্রথম অক্ষর */
static void face(gfx_surface *s, int cx, int cy, int r, const struct ra_acct *a, gfx_font *f)
{
    static struct { char name[RA_NAME + 1]; gfx_surface *pic; } c[USERS_MAX];
    int i;
    for (i = 0; i < USERS_MAX - 1 && c[i].name[0] && strcmp(c[i].name, a->name); i++) { }
    if (strcmp(c[i].name, a->name)) {
        if (c[i].pic) gfx_surface_free(c[i].pic);
        strcpy(c[i].name, a->name);
        c[i].pic = roz_face_load(a->name);
    }
    roz_face_draw(s, cx, cy, r, a->name, c[i].pic, f);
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

static int only(const char *name)
{
    int i;
    for (i = 0; i < nwho; i++) if (!strcmp(who[i].name, name)) { who[0] = who[i]; nwho = 1; return 0; }
    return -1;
}

/* 0 = কেউ ঢুকেছে (নাম fd 3-এ), 1 = পর্দা হলো না, 2 = --test শেষ */
static int greet(const char *note, int clock_first, int testing, const char *lock)
{
    char pw[RA_PW + 1] = "", msg[160], last[RA_NAME + 2] = "", l[80], utc[16];
    int r, i, sel = 0, clock = clock_first, off = 0, ask = 0, focus = 1, bad = 0;
    FILE *f;
    long idle, start;
    ui_ctx u;
    if ((r = load_accounts()) < 0) { fprintf(stderr, "rozlogin: %s\n", ra_strerror(r)); return 1; }
    if ((f = fopen(LAST_FILE, "r"))) { if (fgets(last, sizeof(last), f)) last[strcspn(last, "\r\n")] = 0; fclose(f); }
    if (lock) {                                  /* ধাপ ৪২y: শুধু যার পর্দা */
        int fb = open("/dev/fb0", O_RDWR | O_CLOEXEC);
        if (only(lock) < 0) { fprintf(stderr, "rozlogin: no account %s\n", lock); return 1; }
        if (fb < 0 || ioctl(fb, FBIO_ROZ_SECURE, 3) < 0) { perror("rozlogin: lock"); return 1; }
    }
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
            centre(u.s, NULL, cx, u.h - 60, lock ? "Locked - press a key or click to unlock" : "Press a key or click to sign in", GFX_RGB(210, 215, 225));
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
        if (lock) centre(u.s, NULL, cx, y + 176, "Locked", GFX_RGB(190, 198, 212));
        else if (who[sel].admin) centre(u.s, NULL, cx, y + 176, "Administrator", GFX_RGB(190, 198, 212));
        y += 206;
        if (who[sel].haspw) {
            if (focus || (!u.focus && !ask)) ui_focus_next(&u);      /* ৪২y: খালি জায়গায় ক্লিকের পরেও লেখা যায় */
            /* ধাপ ৪২y: দুই মাথা গোল ঘর, তীরটা তার ভেতরে */
            if (ui_do_password_pill(&u, cx - 140, y, 280, PILL_H, PILL_H, pw, (int)sizeof(pw)) == 2) go = 1;
            if (ui_do_round_icon(&u, cx + 140 - PILL_H + 4, y + 4, PILL_H - 8, UG_ARROW_RIGHT, 1)) go = 1;
        } else {
            if (ui_do_button(&u, cx - 60, y, 120, 32, lock ? "Unlock" : "Sign in")) go = 1;
            else if (u.key == '\n' || u.key == '\r') go = 1;
        }
        focus = 0;
        if (go && !ask) {
            const char *s[RA_NSTR] = { 0 };
            if (who[sel].haspw && !pw[0]) { snprintf(msg, sizeof(msg), "Type the password."); r = 1; }
            else {
                centre(u.s, NULL, cx, y + 44, who[sel].haspw ? "Checking..." : lock ? "Unlocking..." : "Signing in...", GFX_WHITE);
                gfx_present();
                s[RA_USER] = who[sel].name;
                s[RA_USERPW] = pw;
                /* পাসওয়ার্ড ছাড়া অ্যাকাউন্ট: তালিকাটা এখনই আবার দেখা, মাঝে কেউ পাসওয়ার্ড দিয়ে থাকতে পারে */
                if (who[sel].haspw) r = ra_call(NULL, RA_VERIFY, 0, s, NULL, 0);
                else {
                    char nm[RA_NAME + 1];
                    strcpy(nm, who[sel].name);
                    r = load_accounts();
                    if (r == 0 && lock && only(lock) < 0) r = RA_ENOUSER;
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
            const char *q = lock ? (ask == 'r' ? "Restart? Open programs close without saving." : "Shut down? Open programs close without saving.") :
                            ask == 'r' ? "Restart this PC?" : "Shut down this PC?";
            gfx_text(u.s, NULL, u.w - 250 - gfx_text_width(NULL, q), u.h - 45, q, GFX_WHITE);
            if (ui_do_button(&u, u.w - 236, u.h - 52, 104, 32, "Yes")) power = ask;
            if (ui_do_button(&u, u.w - 124, u.h - 52, 104, 32, "No")) { ask = 0; focus = 1; ui_redraw(&u); }
        } else {
            /* ধাপ ৪২y: লেখার বোতামের বদলে আইকন; মাউস নিলে ওপরে নাম */
            int by = u.h - 64, r1 = u.w - 120, r2 = u.w - 64, h1 = ui_hover(&u, r1, by, ICON_D, ICON_D), h2 = ui_hover(&u, r2, by, ICON_D, ICON_D);
            if (ui_do_round_icon(&u, r1, by, ICON_D, UG_REFRESH, 0)) ask = 'r';
            if (ui_do_round_icon(&u, r2, by, ICON_D, UG_POWER, 0)) ask = 'p';
            if (h1 || h2) {
                const char *q = h1 ? "Restart" : "Shut down";
                int tw = gfx_text_width(NULL, q), tx = (h1 ? r1 : r2) + ICON_D / 2 - tw / 2;
                if (tx + tw > u.w - 20) tx = u.w - 20 - tw;
                ug_fill_rrect(u.s, tx - 10, by - 34, tw + 20, 26, 6, GFX_RGB(40, 46, 58));
                gfx_text(u.s, NULL, tx, by - 29, q, GFX_WHITE);
            }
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

/* ধাপ ৪২y: পর্দা লক। যতক্ষণ না ওই ইউজারের ঠিক পাসওয়ার্ড, ততক্ষণ পর্দা কার্নেলে আমাদের নামে ধরা (SECURE 2), তাই লক পর্দা মরলেও ডেস্কটপ
 * খোলে না। ফেরত 1 = এর মাঝে ডেস্কটপ শেষ (*st), 0 = খোলা হয়েছে, -1 = লক করা গেল না */
static int lock_screen(const char *name, pid_t wm, int *st)
{
    int fb = open("/dev/fb0", O_RDWR | O_CLOEXEC), s, r = -1, fast = 0;
    pid_t c, w;
    if (fb < 0 || ioctl(fb, FBIO_ROZ_SECURE, 2) < 0) { if (fb >= 0) close(fb); return -1; }
    while (r < 0) {
        long t0 = (long)time(NULL);
        int fd[2];
        char got[RA_NAME + 1] = "";
        if (pipe(fd) < 0) { sleep(1); continue; }
        if ((c = fork()) == 0) {
            close(fd[0]);
            if (fd[1] != 3) { dup2(fd[1], 3); close(fd[1]); }
            execl("/bin/rozlogin", "rozlogin", "--greet", "lock", name, (char *)NULL);
            _exit(127);
        }
        close(fd[1]);
        while (c > 0) {
            w = waitpid(-1, &s, 0);
            if (w < 0 && errno != EINTR) break;
            if (w == wm) {                       /* ডেস্কটপ শেষ বা ক্র্যাশ: লক পর্দা বন্ধ, লগইন পর্দা আসবে */
                *st = s;
                kill(c, SIGKILL);
                while (waitpid(c, &s, 0) < 0 && errno == EINTR) { }
                r = 1;
                break;
            }
            if (w == c) {
                ssize_t n = read(fd[0], got, RA_NAME);
                got[n > 0 ? n : 0] = 0;
                if (WIFEXITED(s) && WEXITSTATUS(s) == 0 && !strcmp(got, name)) r = 0;
                break;
            }
        }
        close(fd[0]);
        if (r < 0) {                             /* লক পর্দা মরেছে: আবার; পরপর মরলে ধীরে, কিন্তু কখনো খোলা নয় */
            printf("rozlogin: the lock screen stopped - starting it again\n");
            fast = (long)time(NULL) - t0 > 30 ? 0 : fast + 1;
            sleep(fast > 5 ? 5 : 1);
        }
    }
    ioctl(fb, FBIO_ROZ_SECURE, 0);
    close(fb);
    return r;
}

/* ডেস্কটপ শেষ হওয়া পর্যন্ত; মাঝে rozwm লক চাইলে লক */
static void watch(const char *name, pid_t wm, int fd, int *st)
{
    char b[16];
    for (;;) {
        struct pollfd p = { fd, POLLIN, 0 };
        pid_t w = waitpid(wm, st, WNOHANG);
        if (w == wm || (w < 0 && errno != EINTR)) return;
        if (fd < 0) { usleep(300000); continue; }
        if (poll(&p, 1, 1000) <= 0) continue;
        if (p.revents & POLLIN) {
            int r;
            if (read(fd, b, sizeof(b)) <= 0) { fd = -1; continue; }
            if ((r = lock_screen(name, wm, st)) == 1) return;
            if (r == 0) while (poll(&p, 1, 0) > 0 && (p.revents & POLLIN) && read(fd, b, sizeof(b)) > 0) { }       /* লক থাকতে জমা চাওয়া */
            if (r < 0 && write(fd, "E", 1) < 0) { }
        } else fd = -1;                          /* rozwm বন্ধ করেছে */
    }
}

/* ফেরত rozwm-এর exit code, signal হলে 128+n, শুরুই না হলে -1 */
static int session(const char *name)
{
    static char e_home[200], e_user[40], e_log[40], e_path[260], e_shell[80];
    static char *env[] = { e_path, e_home, e_user, e_log, e_shell, (char *)(uintptr_t)"TERM=rozos", (char *)(uintptr_t)"ROZ_SESSION=1", NULL, NULL };
    struct passwd *p = getpwnam(name);
    struct group *g = getgrnam(RA_ADMIN);
    uid_t uid;
    gid_t gid, ag = g ? g->gr_gid : 0;
    int st = 0, i, admin = 0, lk[2] = { -1, -1 };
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
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, lk) < 0) lk[0] = lk[1] = -1;      /* ধাপ ৪২y: লক চাওয়ার পথ; না হলে শুধু লক নেই */
    env[7] = lk[1] >= 0 ? (char *)(uintptr_t)"ROZ_LOCKFD=3" : NULL;
    c = fork();
    if (c == 0) {
        static char *const av[] = { "rozwm", "-k", NULL };
        signal(SIGINT, SIG_DFL);
        if (lk[1] >= 0 && lk[1] != 3) dup2(lk[1], 3);
        for (i = lk[1] >= 0 ? 4 : 3; i < 64; i++) close(i);
        umask(022);
        if (setgroups(admin && ag ? 1 : 0, &ag) < 0 || setgid(gid) < 0 || setuid(uid) < 0 || getuid() != uid) _exit(126);
        if (chdir(e_home + 5) < 0 && chdir("/") < 0) { }
        execve("/bin/rozwm", av, env);
        _exit(127);
    }
    if (lk[1] >= 0) close(lk[1]);
    if (c > 0) watch(name, c, lk[0], &st);
    if (lk[0] >= 0) close(lk[0]);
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
    if (argc == 2 && !strcmp(argv[1], "--test")) return greet("This is only a test.", 1, 1, NULL) == 2 ? 0 : 1;
    if (argc == 4 && !strcmp(argv[1], "--greet")) {
        int lock = !strcmp(argv[2], "lock");
        return greet(lock ? "" : argv[3], lock || !strcmp(argv[2], "clock"), 0, lock ? argv[3] : NULL);
    }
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
