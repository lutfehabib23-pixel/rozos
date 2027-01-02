/* rozOS — rozwm: window server আর ডেস্কটপ (ধাপ ১৪)
 *
 *   rozwm [-t] [-k]   ডেস্কটপ চালু (-t: শুরুতেই একটা টার্মিনাল; -k: কী শুধু কিবোর্ড থেকে,
 *                     serial বাদ — init বুটের সময় এভাবে চালায়, serial-এ তখন আলাদা shell)।
 *                     টেক্সট মোড থেকে হাতে: `desktop`; বন্ধ: `textmode` বা Start > Text mode।
 *
 * পুরো পর্দার মালিক rozwm (/dev/fb0)। প্রতিটা অ্যাপ (librozgfx) Unix socket ROZWM_SOCKET-এ
 * যুক্ত হয়ে উইন্ডো চায়; rozwm তাকে একটা shared memory বাফার দেয়, অ্যাপ সেখানে আঁকে আর
 * "এই অংশ বদলেছে" (WM_DAMAGE) জানায়। rozwm নিজের back buffer-এ পটভূমি, উইন্ডো (3D ফ্রেম,
 * শিরোনাম, [_] [□] [X]), প্যানেল, মেনু আর মাউস-তীর সাজিয়ে শুধু বদলানো আয়তক্ষেত্রগুলো
 * পর্দায় কপি করে — তাই আধা-আঁকা ছবি কখনো দেখা যায় না (ঝিকমিক নেই)।
 *
 * পর্দা: ওপরে প্যানেল (rozOS, সামনের উইন্ডোর নাম, ঘড়ি), নিচে taskbar (Start, খোলা
 * উইন্ডোর বোতাম), মাঝে ডেস্কটপ (আইকনে ডাবল-ক্লিক)। রং: rozui-র গাঢ় থিম।
 * উইন্ডো: শিরোনাম টেনে সরানো, ডান-নিচের কোণ টেনে মাপ বদল, শিরোনামে ডাবল-ক্লিক = বড়/আগের
 * মাপ, [X] = অ্যাপকে বন্ধ হতে বলা (৩ সেকেন্ডে না গেলে বন্ধ করে দেওয়া)।
 * Start মেনু: /usr/share/apps-এর .app ফাইল (বিভাগ ধরে); টেক্সট প্রোগ্রাম টার্মিনাল-উইন্ডোতে
 * চলে (rozterm -e), "window: yes" থাকলে সরাসরি। নিচে Terminal, Text mode, Restart, Shut down।
 * Text mode: rozwm বন্ধ হয় — init তখন আগের মতো টেক্সট কনসোলে shell চালায়।
 * সেটিং: /etc/rozos.conf (utc_offset=+06:00, wallpaper=/path.jpg)। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <dirent.h>
#include <time.h>
#include <poll.h>
#include <termios.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozwm_proto.h>
#include <rozlock.h>          /* ধাপ ১৯ছ: লক করা ফোল্ডার, .hidden */
#include <rozos.h>            /* ধাপ ২১: rozos_netinfo (tray) */
#include <rozbn.h>            /* ধাপ ২৩গ: বা/EN */
#include <sys/ioctl.h>
#include <sys/fb.h>           /* ধাপ ৪২ধ */
#include <sys/soundcard.h>     /* ধাপ ৩৩খ: tray-এর শব্দ (/dev/mixer) */
#include <math.h>              /* ধাপ ৩৩গ: ছায়ার দূরত্ব */
#include <rozglyph.h>          /* ধাপ ৩৬ঙ: মসৃণ tray-আইকন আর Windows 11-ধাঁচের মেনু */
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

#define MAXWIN    32
#define MAXCLI    32
#define BORDER    4
#define TITLE_H   24
#define PANEL_H   27            /* ওপরের প্যানেল + নিচের রেখা */
/* ধাপ ৩৬ঙ: নিচের taskbar-এর মাপ বদলায় — /etc/rozos.conf-এর taskbar_size=small|medium|large (৩৬চ থেকে ডিফল্ট
 * medium): আইকন ১৮ / ৩২ / ৬৪ px, উচ্চতা ৩০ / ৪৬ / ৮০ (small = আগের মাপ হুবহু) */
static int task_h = 46, tb_icon = 32;
#define TASK_H    task_h        /* নিচের taskbar (ওপরের রেখাসহ) */
#define MIN_W     120
#define MIN_H     40

struct client {
    int fd, pid, used;
    char prog[32];                  /* ধাপ ৩৮ঞ: প্রোগ্রামের নাম (WM_HELLO-র text; পুরনো প্যাকেজে ফাঁকা) */
    unsigned char rbuf[sizeof(struct wm_msg) * 4];
    size_t rlen;
};

struct window {
    int used, id;
    struct client *cl;
    char title[64];
    int x, y, w, h;                 /* ভেতরের (content) অংশ, পর্দার স্থানাঙ্কে */
    int minimized, maximized;
    int sx, sy, sw, sh;             /* বড় করার আগের মাপ */
    uint32_t *px;
    size_t size;
    int bw, bh;                     /* ধাপ ৪২aw: বাফারের মাপ (জানালা খোলার সময়ের পর্দা); পর্দা পরে বড় হলেও জানালা এর চেয়ে বড় নয় */
    char shm[48];
    int fixed;
    long close_at;                  /* [X]-এর পর কখন জোর করে বন্ধ */
    long anim_t0;                   /* ধাপ ৩২চ: Modern-এ খোলা/ফেরার animation শুরুর সময় (0 = নেই) */
    char geokey[64];                /* ধাপ ৩৮ঞ: মাপ/জায়গা মনে রাখার চাবি ("" = রাখা হয় না) */
    int fullscreen;                 /* ধাপ ৩৬ঝ: WMF_FULLSCREEN — পুরো পর্দা, ফ্রেম ছাড়া, সবার ওপরে */
    int cursor;                     /* ধাপ ৪০থ: GFX_CURSOR_* (WM_CURSOR) */
    int ctitle;                     /* ধাপ ৩৮ঞ: শিরোনাম-ফিতা অ্যাপের (WM_CTITLE) — rozwm ফিতা আঁকে না */
};
#define TH(w) ((w)->ctitle ? 0 : TITLE_H)   /* ধাপ ৩৮ঞ: এই জানালার শিরোনাম-ফিতার উচ্চতা */

static gfx_surface *S;
static int W, H;
static const struct ui_theme *T;
static struct client clients[MAXCLI];
static struct window wins[MAXWIN];
static int zorder[MAXWIN], nz;      /* নিচ থেকে ওপরে */
static int focus = -1;              /* wins[]-এর index */
static int desk_focus;              /* ডেস্কটপে শেষ ক্লিক — Delete তখন বাছাই করা আইকনের জন্য */
static int next_id = 1;
static int listen_fd = -1;
static int mx, my, mbuttons;
static int sec_fd = -1;                     /* ধাপ ৪২ধ: /dev/fb0 — কখন পুরোটা আবার আঁকতে হবে (FBIO_ROZ_DRAWN) */
static int mouse_mods;                    /* ধাপ ২৭ক-৩: শেষ মাউস-ঘটনার Shift/Ctrl/Alt (GFX_MOD) */
static int running = 1;
static int utc_offset_min;
static gfx_surface *wallpaper;
static char exit_action;            /* 't' text, 's' sign out (ধাপ ৪২প), 'r' restart, 'p' poweroff */
/* ধাপ ৩৪চ: কিবোর্ড — Windows কী (একা চেপে ছাড়লে Start, Win+E = Files), Shift (Shift+Tab) */
static int super_down, super_used, shift_down;
static int ptt_on;                         /* whisper ধাপ ঙ: Win+V চেপে রাখা (Rozy-র push-to-talk) */
/* ধাপ ৩৪চ: নিরাপদে বন্ধ — আগে সব জানালাকে বন্ধ হতে বলা (Save? জিজ্ঞেস করতে পারে), তারপর বের হওয়া */
static char exit_pending;
static long exit_t0;
static int exit_prompt;
static void begin_exit(char action);
static void lock_now(int idle);                  /* ধাপ ৪২y */
static void exit_answer(int go);
static void draw_exit_prompt(void);
static int exit_mouse(int type);
static int desk_key(int k);

/* ---------- damage ---------- */
#define MAXDMG 48
static struct { int x, y, w, h; } dmg[MAXDMG];
static int ndmg, dmg_full;

static void damage(int x, int y, int w, int h)
{
    int i;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0 || dmg_full) return;
    for (i = 0; i < ndmg; i++) {           /* ছোঁয়া/কাছের আয়তক্ষেত্র জোড়া লাগানো */
        int x0 = dmg[i].x < x ? dmg[i].x : x, y0 = dmg[i].y < y ? dmg[i].y : y;
        int x1 = dmg[i].x + dmg[i].w > x + w ? dmg[i].x + dmg[i].w : x + w;
        int y1 = dmg[i].y + dmg[i].h > y + h ? dmg[i].y + dmg[i].h : y + h;
        long area = (long)(x1 - x0) * (y1 - y0);
        if (area <= (long)dmg[i].w * dmg[i].h + (long)w * h + 4096) {
            dmg[i].x = x0; dmg[i].y = y0; dmg[i].w = x1 - x0; dmg[i].h = y1 - y0;
            return;
        }
    }
    if (ndmg == MAXDMG) { dmg_full = 1; return; }
    dmg[ndmg].x = x; dmg[ndmg].y = y; dmg[ndmg].w = w; dmg[ndmg].h = h;
    ndmg++;
}

static void damage_all(void) { dmg_full = 1; }

/* ---------- উইন্ডোর জ্যামিতি ---------- */
static void outer_rect(const struct window *w, int *x, int *y, int *ww, int *hh)
{
    if (w->fullscreen) { *x = 0; *y = 0; *ww = W; *hh = H; return; }   /* ধাপ ৩৬ঝ */
    *x = w->x - BORDER;
    *y = w->y - TH(w) - BORDER;
    *ww = w->w + 2 * BORDER;
    *hh = w->h + TH(w) + 2 * BORDER;
}

/* ধাপ ৩২ঘ: Modern থিমে জানালার চারপাশে ছায়া — ক্ষতির হিসাবে এই বাড়তি জায়গা */
#define SHADOW 7
static int modern(void) { return T && T->flat; }
static int shadow_margin(const struct window *w) { return modern() && !w->maximized && !w->fullscreen ? SHADOW : 0; }

static void render_rect(int x, int y, int w, int h);   /* ধাপ ৩৬ঝ: create_window-এ ডেস্কটপের ছবি */
static int shot_nocursor;                              /* (নিচে সংজ্ঞা — ধাপ ২৭ক) */

/* ধাপ ৩৬ঝ: পুরো-পর্দার জানালা (screen saver) — থাকলে তার index (ওপরেরটা), নইলে -1 */
static int fs_window(void)
{
    int i;
    for (i = nz - 1; i >= 0; i--)
        if (wins[zorder[i]].used && wins[zorder[i]].fullscreen && !wins[zorder[i]].minimized) return zorder[i];
    return -1;
}

static void damage_window(const struct window *w)
{
    int x, y, ww, hh, m = shadow_margin(w);
    outer_rect(w, &x, &y, &ww, &hh);
    damage(x - m, y - m, ww + 2 * m, hh + 2 * m + 2);
}

static int work_top(void) { return PANEL_H; }
static int work_bottom(void) { return H - TASK_H; }

/* শিরোনামের বোতাম: 0 [X], 1 [□], 2 [_] */
static void title_button_rect(const struct window *w, int which, int *bx, int *by, int *bw, int *bh)
{
    if (T && T->flat) {                          /* ধাপ ৩২ঘ: Modern — Win11-এর মতো চওড়া, ফিতার পুরো উচ্চতা */
        *bw = 34;
        *bh = TITLE_H - 2;
        *bx = w->x + w->w - (which + 1) * 34;
        *by = w->y - TITLE_H;
        return;
    }
    *bw = 22;
    *bh = 18;
    *bx = w->x + w->w - (which + 1) * 24 + 2;
    *by = w->y - TITLE_H + (TITLE_H - 2 - 18) / 2;     /* ধাপ ১৪খ: ফিতার ঠিক মাঝখানে */
}

/* ---------- সময় ---------- */
static long now_ms(void) { return gfx_ticks_ms(); }

/* ---------- ক্লায়েন্টকে বার্তা (কখনো আটকে নয়) ---------- */
static uint32_t msg_extra;                        /* ধাপ ২৭ক: পরের বার্তার reserved */

static void send_msg(struct client *c, uint32_t type, uint32_t win, int a, int b, int cc, int d,
                     uint32_t flags, const char *text)
{
    struct wm_msg m;
    if (!c || !c->used) return;
    memset(&m, 0, sizeof(m));
    m.type = type; m.win = win;
    m.a = a; m.b = b; m.c = cc; m.d = d;
    m.flags = flags;
    m.reserved = msg_extra;                       /* ধাপ ২৭ক: MOUSE_DOWN-এ ক্লিকের সংখ্যা */
    if (text) strncpy(m.text, text, sizeof(m.text) - 1);
    send(c->fd, &m, sizeof(m), MSG_DONTWAIT);     /* ভরা থাকলে বাদ — rozwm থামে না */
}

static void set_focus(int idx)
{
    int i, j;
    if (idx >= 0) desk_focus = 0;            /* জানালা focus পেলে Delete আর ডেস্কটপের নয় */
    if (idx == focus) {
        if (idx < 0) return;
    } else {
        if (focus >= 0 && wins[focus].used) {
            send_msg(wins[focus].cl, WM_FOCUS, (uint32_t)wins[focus].id, 0, 0, 0, 0, 0, NULL);
            damage_window(&wins[focus]);
        }
        focus = idx;
        if (idx >= 0) send_msg(wins[idx].cl, WM_FOCUS, (uint32_t)wins[idx].id, 1, 0, 0, 0, 0, NULL);
    }
    if (idx < 0) {
        damage(0, 0, W, PANEL_H);
        damage(0, H - TASK_H, W, TASK_H);
        return;
    }
    /* z-ক্রমে সবার ওপরে */
    for (i = 0; i < nz; i++) {
        if (zorder[i] == idx) {
            for (j = i; j < nz - 1; j++) zorder[j] = zorder[j + 1];
            zorder[nz - 1] = idx;
            break;
        }
    }
    damage_window(&wins[idx]);
    damage(0, 0, W, PANEL_H);
    damage(0, H - TASK_H, W, TASK_H);
}

static void focus_top_visible(void)
{
    int i;
    for (i = nz - 1; i >= 0; i--) {
        if (!wins[zorder[i]].minimized) {
            set_focus(zorder[i]);
            return;
        }
    }
    set_focus(-1);
}

/* ---------- ধাপ ৩৮ঞ: প্রতিটা প্রোগ্রামের জানালার মাপ, জায়গা আর বড়-করা অবস্থা মনে রাখা ----------
 * ~/.rozwm-windows, প্রতি লাইনে "চাবি<TAB>x<TAB>y<TAB>w<TAB>h<TAB>max"। চাবি = প্রোগ্রামের নাম + চাওয়া মাপ
 * (একই প্রোগ্রামের ছোট সাহায্য-জানালা আলাদা থাকে); পুরনো প্যাকেজ নাম পাঠায় না → শিরোনামের শেষ অংশ।
 * মাপ-স্থির (dialog) আর পুরো-পর্দার জানালা বাদ। জানালা বন্ধ হলে লেখা, খোলার সময় পড়া। */
#define GEO_FILE roz_home(".rozwm-windows")      /* ধাপ ৪২ত */
#define GEO_MAX  120

static void geo_key(char *out, size_t n, const struct client *c, const char *title, int rw, int rh)
{
    const char *k = c && c->prog[0] ? c->prog : NULL, *d;
    char tk[64];
    if (!k) {
        d = title ? strstr(title, " - ") : NULL;
        while (d && strstr(d + 3, " - ")) d = strstr(d + 3, " - ");
        snprintf(tk, sizeof(tk), "%s", d ? d + 3 : title ? title : "");
        k = tk;
    }
    snprintf(out, n, "%.40s:%dx%d", k, rw, rh);
}

static int geo_load(const char *key, int *x, int *y, int *w, int *h, int *mx2)
{
    FILE *f = fopen(GEO_FILE, "r");
    char line[200];
    int found = 0;
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        char *tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = '\0';
        if (strcmp(line, key)) continue;
        if (sscanf(tab + 1, "%d %d %d %d %d", x, y, w, h, mx2) == 5) found = 1;
    }
    fclose(f);
    return found;
}

static void geo_save(const struct window *w)
{
    char lines[GEO_MAX][200], line[200];
    int n = 0, k, x, y, ww, hh;
    FILE *f;
    if (!w->geokey[0]) return;
    if (w->maximized) { x = w->sx; y = w->sy; ww = w->sw; hh = w->sh; }
    else { x = w->x; y = w->y; ww = w->w; hh = w->h; }
    if (w->ctitle) { y += TITLE_H; hh -= TITLE_H; }   /* অ্যাপ-আঁকা ফিতা: সাধারণ জানালার মাপে রাখা */
    if (ww < 80 || hh < 40) return;
    if ((f = fopen(GEO_FILE, "r")) != NULL) {
        size_t kl = strlen(w->geokey);
        while (fgets(line, sizeof(line), f) && n < GEO_MAX - 1) {
            if (!strncmp(line, w->geokey, kl) && line[kl] == '\t') continue;
            snprintf(lines[n++], sizeof(lines[0]), "%s", line);
        }
        fclose(f);
    }
    if ((f = fopen(roz_home(".rozwm-windows.new"), "w")) == NULL) return;
    fprintf(f, "%s\t%d %d %d %d %d\n", w->geokey, x, y, ww, hh, w->maximized);
    for (k = 0; k < n; k++) fputs(lines[k], f);
    fclose(f);
    rename(roz_home(".rozwm-windows.new"), GEO_FILE);
}

static void destroy_window(int idx)
{
    struct window *w = &wins[idx];
    int i, j;
    if (!w->used) return;
    geo_save(w);                                 /* ধাপ ৩৮ঞ */
    if (!w->minimized) damage_window(w);
    if (w->px) munmap(w->px, w->size);
    shm_unlink(w->shm);
    w->used = 0;
    w->px = NULL;
    for (i = 0; i < nz; i++) {
        if (zorder[i] == idx) {
            for (j = i; j < nz - 1; j++) zorder[j] = zorder[j + 1];
            nz--;
            break;
        }
    }
    damage(0, H - TASK_H, W, TASK_H);
    damage(0, 0, W, PANEL_H);
    if (focus == idx) {
        focus = -1;
        focus_top_visible();
    }
}

static void drop_client(struct client *c)
{
    int i;
    for (i = 0; i < MAXWIN; i++) if (wins[i].used && wins[i].cl == c) destroy_window(i);
    close(c->fd);
    c->used = 0;
}

static void clamp_window(struct window *w)
{
    int top = work_top() + TH(w) + BORDER, bottom = work_bottom();
    if (w->w > W - 2 * BORDER) w->w = W - 2 * BORDER;
    if (w->h > bottom - top - BORDER) w->h = bottom - top - BORDER;
    if (w->bw && w->w > w->bw) w->w = w->bw;     /* ধাপ ৪২aw */
    if (w->bh && w->h > w->bh) w->h = w->bh;
    if (w->w < MIN_W) w->w = MIN_W;
    if (w->h < MIN_H) w->h = MIN_H;
    if (w->x < BORDER - w->w + 60) w->x = BORDER - w->w + 60;      /* অন্তত একটু দেখা যাক */
    if (w->x > W - 60) w->x = W - 60;
    if (w->y < top) w->y = top;
    if (w->y > bottom - 20) w->y = bottom - 20;
}

static void toggle_max(int idx);
static void winact_move(int i);   /* ধাপ ৩৮ঞ */
static void minimize(int idx);
static void request_close(int idx);
static void create_window(struct client *c, const struct wm_msg *m)
{
    int geo_max = 0;                             /* ধাপ ৩৮ঞ */
    static int cascade;
    struct window *w = NULL;
    int i, fd, idx = -1;
    for (i = 0; i < MAXWIN; i++) if (!wins[i].used) { w = &wins[i]; idx = i; break; }
    if (!w) return;
    memset(w, 0, sizeof(*w));
    w->id = next_id++;
    w->cl = c;
    strncpy(w->title, m->text[0] ? m->text : "window", sizeof(w->title) - 1);
    w->w = m->a > 0 ? m->a : W * 3 / 4;
    w->h = m->b > 0 ? m->b : (work_bottom() - work_top()) * 3 / 4;
    w->fixed = (m->flags & WMF_FIXED_SIZE) != 0;
    w->fullscreen = (m->flags & WMF_FULLSCREEN) != 0;   /* ধাপ ৩৬ঝ */
    if (!w->fixed && !w->fullscreen && !(m->flags & WMF_CENTER) && !(m->c >= 0 && m->d >= 0))
        geo_key(w->geokey, sizeof(w->geokey), c, w->title, m->a, m->b);   /* ধাপ ৩৮ঞ */
    if (w->fullscreen) {
        w->x = 0; w->y = 0; w->w = W; w->h = H; w->fixed = 1;
    } else if (m->c >= 0 && m->d >= 0) {
        w->x = m->c;
        w->y = m->d;
    } else {
        w->x = 120 + cascade * 28;                   /* ধাপ ১৪খ: ডেস্কটপ-আইকনের ডানে */
        w->y = work_top() + TITLE_H + BORDER + 20 + cascade * 28;
        cascade = (cascade + 1) % 8;
        if ((m->flags & WMF_CENTER) || w->x + w->w > W - 10) {
            w->x = (W - w->w) / 2;
            w->y = work_top() + (work_bottom() - work_top() - w->h - TITLE_H) / 2 + TITLE_H;
        }
    }
    if (w->geokey[0]) {                          /* ধাপ ৩৮ঞ: আগের বারের মাপ আর জায়গা */
        int gx, gy, gw, gh, gm, k2;
        if (geo_load(w->geokey, &gx, &gy, &gw, &gh, &gm)) {
            if (gw > W - 2 * BORDER) gw = W - 2 * BORDER;
            if (gh > work_bottom() - work_top() - TITLE_H - 2 * BORDER) gh = work_bottom() - work_top() - TITLE_H - 2 * BORDER;
            w->w = gw; w->h = gh; w->x = gx; w->y = gy;
            for (k2 = 0; k2 < MAXWIN; k2++)        /* একই প্রোগ্রামের আরেকটা খোলা — একটু সরে */
                if (wins[k2].used && &wins[k2] != w && !strcmp(wins[k2].geokey, w->geokey) &&
                    abs(wins[k2].x - w->x) < 8 && abs(wins[k2].y - w->y) < 8) { w->x += 28; w->y += 28; k2 = -1; }
            geo_max = gm;
        }
    }
    if (!w->fullscreen) clamp_window(w);
    if (!w->fullscreen && w->y + w->h + BORDER > work_bottom()) {   /* ধাপ ৩৬ব: নতুন জানালার নিচটা taskbar-এর তলায় নয় */
        int top = work_top() + TITLE_H + BORDER;
        w->y = work_bottom() - w->h - BORDER;
        if (w->y < top) w->y = top;
    }
    snprintf(w->shm, sizeof(w->shm), "/rozwm-%d-%d", c->pid, w->id);
    w->size = (size_t)W * (size_t)H * 4;
    w->bw = W;
    w->bh = H;
    shm_unlink(w->shm);
    fd = shm_open(w->shm, O_CREAT | O_RDWR, 0600);
    if (fd < 0 || ftruncate(fd, (off_t)w->size) < 0) {
        if (fd >= 0) close(fd);
        return;
    }
    w->px = (uint32_t *)mmap(NULL, w->size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (w->px == (uint32_t *)MAP_FAILED) {
        w->px = NULL;
        shm_unlink(w->shm);
        return;
    }
    if (w->fullscreen) {
        /* ধাপ ৩৬ঝ: পুরো-পর্দার জানালার বাফারে শুরুতে এখনকার ডেস্কটপ (আইকন, জানালা — কার্সর ছাড়া);
         * screen saver এটাকেই পটভূমি হিসেবে নেয় */
        shot_nocursor = 1;
        render_rect(0, 0, W, H);
        shot_nocursor = 0;
        for (i = 0; i < H; i++) memcpy(w->px + (size_t)i * W, S->px + (size_t)i * S->stride, (size_t)W * 4);
    } else {
        for (i = 0; i < W * H; i++) w->px[i] = T->window_bg;
    }
    w->used = 1;
    w->anim_t0 = modern() && !w->fullscreen ? now_ms() : 0;     /* ধাপ ৩২চ: খোলার animation */
    zorder[nz++] = idx;
    send_msg(c, WM_CREATED, (uint32_t)w->id, w->w, w->h, W, H, 0, w->shm);
    set_focus(idx);
    if (geo_max) toggle_max(idx);                /* ধাপ ৩৮ঞ: আগের বার বড় করা ছিল */
}

static int find_win(struct client *c, uint32_t id)
{
    int i;
    for (i = 0; i < MAXWIN; i++) if (wins[i].used && wins[i].cl == c && (uint32_t)wins[i].id == id) return i;
    return -1;
}

static void dnd_begin(int src_win, int src_icon, const char *label);   /* ধাপ ৩৩ঞ */

static void handle_msg(struct client *c, const struct wm_msg *m)
{
    int i;
    switch (m->type) {
    case WM_HELLO:
        c->pid = m->a;
        snprintf(c->prog, sizeof(c->prog), "%.31s", m->text);   /* ধাপ ৩৮ঞ */
        break;
    case WM_CREATE:
        create_window(c, m);
        break;
    case WM_DAMAGE:
        i = find_win(c, m->win);
        if (i >= 0 && !wins[i].minimized) {
            int x = m->a, y = m->b, ww = m->c, hh = m->d;
            if (x < 0) { ww += x; x = 0; }
            if (y < 0) { hh += y; y = 0; }
            if (x + ww > wins[i].w) ww = wins[i].w - x;
            if (y + hh > wins[i].h) hh = wins[i].h - y;
            damage(wins[i].x + x, wins[i].y + y, ww, hh);
        }
        break;
    case WM_TITLE:
        i = find_win(c, m->win);
        if (i >= 0) {
            strncpy(wins[i].title, m->text, sizeof(wins[i].title) - 1);
            wins[i].title[sizeof(wins[i].title) - 1] = '\0';
            damage_window(&wins[i]);
            damage(0, 0, W, PANEL_H);
            damage(0, H - TASK_H, W, TASK_H);
        }
        break;
    case WM_DESTROY:
        i = find_win(c, m->win);
        if (i >= 0) destroy_window(i);
        break;
    case WM_QUIT:
        if (m->a == 'l') { lock_now(0); break; }     /* ধাপ ৪২y */
        begin_exit((char)m->a);                  /* ধাপ ৩৪চ: আগে খোলা জানালাগুলো নিরাপদে বন্ধ */
        break;
    case WM_KEEP_OPEN:                               /* ধাপ ১৪খ: অ্যাপ "Save?" জিজ্ঞেস করছে */
        i = find_win(c, m->win);
        if (i >= 0) wins[i].close_at = 0;
        break;
    case WM_SETSIZE:                                 /* ধাপ ৩২ক: অ্যাপ নিজে মাপ বদলায় (SDL, ভিডিও) */
        i = find_win(c, m->win);
        if (i >= 0 && m->a > 0 && m->b > 0) {
            struct window *w = &wins[i];
            if (!w->maximized && (m->a != w->w || m->b != w->h)) {
                damage_window(w);
                w->w = m->a;
                w->h = m->b;
                clamp_window(w);
                if (w->x + w->w > W - BORDER) w->x = W - BORDER - w->w;   /* বড় হলে ডানে না বেরোক */
                if (w->x < BORDER) w->x = BORDER;
                damage_window(w);
            }
            send_msg(c, WM_RESIZE, (uint32_t)w->id, w->w, w->h, w->maximized, 0, 0, NULL);   /* আসল মাপ (৩৮ঞ: c = বড়) */
        }
        break;
    case WM_DRAG_START:                              /* ধাপ ৩৩ঞ: অ্যাপ টানা শুরু করল */
        i = find_win(c, m->win);
        if (i >= 0) dnd_begin(i, -1, m->text);
        break;
    case WM_CTITLE:                                  /* ধাপ ৩৮ঞ: শিরোনাম-ফিতা অ্যাপের — জায়গাটা অ্যাপকে দেওয়া */
        i = find_win(c, m->win);
        if (i >= 0 && !wins[i].fullscreen && wins[i].ctitle != (m->a != 0)) {
            struct window *w = &wins[i];
            int d = m->a ? TITLE_H : -TITLE_H;
            damage_window(w);
            w->ctitle = m->a != 0;
            w->y -= d; w->h += d;
            if (w->maximized) { w->sy -= d; w->sh += d; }
            damage_window(w);
            send_msg(c, WM_RESIZE, (uint32_t)w->id, w->w, w->h, w->maximized, 0, 0, NULL);
        }
        break;
    case WM_CURSOR:                                  /* ধাপ ৪০থ: জানালার ভেতরে তীরের চেহারা (আঁকা: cursor_update) */
        i = find_win(c, m->win);
        if (i >= 0 && m->a >= 0 && m->a < GFX_CURSOR_COUNT) wins[i].cursor = m->a;
        break;
    case WM_WINACT:                                  /* ধাপ ৩৮ঞ: অ্যাপের আঁকা ফিতা থেকে — সরানো, ছোট, বড়, বন্ধ */
        i = find_win(c, m->win);
        if (i < 0) break;
        if (m->a == WMA_MOVE) winact_move(i);
        else if (m->a == WMA_MIN) minimize(i);
        else if (m->a == WMA_MAX) toggle_max(i);
        else if (m->a == WMA_CLOSE) request_close(i);
        break;
    }
}

static void read_client(struct client *c)
{
    ssize_t n = recv(c->fd, c->rbuf + c->rlen, sizeof(c->rbuf) - c->rlen, MSG_DONTWAIT);
    if (n == 0 || (n < 0 && errno != EAGAIN)) {
        drop_client(c);
        return;
    }
    if (n < 0) return;
    c->rlen += (size_t)n;
    while (c->rlen >= sizeof(struct wm_msg)) {
        struct wm_msg m;
        memcpy(&m, c->rbuf, sizeof(m));
        memmove(c->rbuf, c->rbuf + sizeof(m), c->rlen - sizeof(m));
        c->rlen -= sizeof(m);
        handle_msg(c, &m);
        if (!c->used) return;
    }
}

/* ---------- অ্যাপ চালানো ---------- */

static void spawn(const char *cmd)
{
    pid_t pid = fork();
    if (pid == 0) {
        int fd;
        setsid();
        for (fd = 3; fd < 256; fd++) close(fd);     /* ধাপ ৪০ছ: আগে 64 (প্রতি প্রসেসে এখন ২৫৬ fd) */
        setenv("ROZWM_SERVER", "0", 1);
        chdir(getenv("HOME") ? getenv("HOME") : "/home");
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
}

static void spawn_terminal(const char *cmd, int wait_key)
{
    char buf[600];
    if (!cmd) {
        spawn("exec rozterm");
        return;
    }
    snprintf(buf, sizeof(buf), "exec rozterm %s-e '%s'", wait_key ? "-w " : "", cmd);
    spawn(buf);
}

/* ---------- Start মেনু ---------- */
#define MAXAPPS 256                   /* ধাপ ৩৮ব-২: ৬৪ ছিল — প্যাকেজসহ ৬৫টা হলে Print বাদ পড়ছিল */
#define MAXCATS 24
struct app {
    char name[48], category[24], run[160], about[96];
    char icon[64];                    /* ধাপ ১৪খ: icon: নাম (/usr/share/icons/নাম.png) বা পুরো পথ */
    int wait, window, admin;          /* admin: yes (ধাপ ৪২ফ) = পুরো ক্ষমতা লাগে, সাধারণ ইউজার হলে অনুমতির জানালা দিয়ে */
};
static struct app apps[MAXAPPS];
static int napps;

static void app_start_admin(int i)               /* ধাপ ৪২ধ: Run as administrator */
{
    char cmd[600];
    if (apps[i].window) snprintf(cmd, sizeof(cmd), "exec runas -g %s", apps[i].run);
    else snprintf(cmd, sizeof(cmd), "exec runas -g rozterm -w -e '%s'", apps[i].run);
    spawn(cmd);
}
static void app_start(int i)
{
    if (apps[i].admin && geteuid() != 0) app_start_admin(i);
    else if (apps[i].window) spawn(apps[i].run);
    else spawn_terminal(apps[i].run, apps[i].wait);
}
static char cats[MAXCATS][24];
static int ncats;

static void load_apps(void)
{
    DIR *d = opendir("/usr/share/apps");
    struct dirent *e;
    napps = ncats = 0;
    if (!d) return;
    while ((e = readdir(d))) {
        char path[300], line[256];
        FILE *f;
        struct app *a = &apps[napps];
        size_t n = strlen(e->d_name);
        if (n < 5 || strcmp(e->d_name + n - 4, ".app")) continue;
        if (napps >= MAXAPPS) {                       /* ধাপ ৩৮ব-২: চুপচাপ হারায় না — লগে বলে */
            fprintf(stderr, "rozwm: Start menu is full (%d apps) - %s is not shown\n", MAXAPPS, e->d_name);
            continue;
        }
        snprintf(path, sizeof(path), "/usr/share/apps/%s", e->d_name);
        f = fopen(path, "r");
        if (!f) continue;
        memset(a, 0, sizeof(*a));
        while (fgets(line, sizeof(line), f)) {
            char *v = strchr(line, ':');
            if (line[0] == '#' || !v) continue;
            *v++ = '\0';
            while (*v == ' ') v++;
            v[strcspn(v, "\r\n")] = '\0';
            if (!strcmp(line, "name")) strncpy(a->name, v, sizeof(a->name) - 1);
            else if (!strcmp(line, "category")) strncpy(a->category, v, sizeof(a->category) - 1);
            else if (!strcmp(line, "run")) strncpy(a->run, v, sizeof(a->run) - 1);
            else if (!strcmp(line, "about")) strncpy(a->about, v, sizeof(a->about) - 1);
            else if (!strcmp(line, "wait")) a->wait = (v[0] == 'y');
            else if (!strcmp(line, "window")) a->window = (v[0] == 'y');
            else if (!strcmp(line, "admin")) a->admin = (v[0] == 'y');
            else if (!strcmp(line, "icon")) strncpy(a->icon, v, sizeof(a->icon) - 1);
        }
        fclose(f);
        if (!a->name[0] || !a->run[0]) continue;
        if (!a->category[0]) strcpy(a->category, "Other");
        if (!strcmp(a->category, "Graphics")) a->window = 1;
        {
            int i, found = 0;
            for (i = 0; i < ncats; i++) if (!strcmp(cats[i], a->category)) found = 1;
            if (!found && ncats < MAXCATS) strcpy(cats[ncats++], a->category);
            else if (!found) fprintf(stderr, "rozwm: too many Start menu groups - \"%s\" (%s) is not shown\n", a->category, a->name);
        }
        napps++;
    }
    closedir(d);
    /* বিভাগ আর অ্যাপ নাম ধরে সাজানো (ছোট তালিকা — সাধারণ বাছাই) */
    {
        int i, j;
        for (i = 0; i < ncats; i++)
            for (j = i + 1; j < ncats; j++)
                if (strcmp(cats[i], cats[j]) > 0) {
                    char t[24];
                    strcpy(t, cats[i]); strcpy(cats[i], cats[j]); strcpy(cats[j], t);
                }
        for (i = 0; i < napps; i++)
            for (j = i + 1; j < napps; j++)
                if (strcmp(apps[i].name, apps[j].name) > 0) {
                    struct app t = apps[i]; apps[i] = apps[j]; apps[j] = t;
                }
    }
}

#define MENU_W   200
#define SUB_W    260
#define ITEM_H   24
enum { FIXED_TERM = 0, FIXED_ABOUT, FIXED_TEXT, FIXED_LOCK, FIXED_SIGNOUT, FIXED_RESTART, FIXED_OFF, NFIXED };   /* ধাপ ২১: About; ধাপ ৪২প: Sign out */
static const char *const fixed_names[NFIXED] = { "Terminal", "About rozOS", "Text mode", "Lock", "Sign out", "Restart", "Shut down" };
/* ধাপ ৪২প: মেনুতে যেগুলো দেখায়, পরপর। Lock (৪২y) আর Sign out শুধু লগইন পর্দা দিয়ে ঢুকলে (rozlogin ROZ_SESSION দেয়); বাকিদের আগের পাঁচটাই */
static int fixv[NFIXED] = { FIXED_TERM, FIXED_ABOUT, FIXED_TEXT, FIXED_RESTART, FIXED_OFF }, nfix = NFIXED - 2;
static void begin_exit(char action);

static void fixed_setup(void)
{
    int i;
    if (!getenv("ROZ_SESSION")) return;
    for (i = 0; i < NFIXED; i++) fixv[i] = i;
    nfix = NFIXED;
}

/* নিচের বোতাম: মেনুর k-তমটা */
static void fixed_run(int k)
{
    int f = k >= 0 && k < nfix ? fixv[k] : -1;
    if (f == FIXED_TERM) spawn_terminal(NULL, 0);
    else if (f == FIXED_ABOUT) spawn("about");
    else if (f == FIXED_LOCK) lock_now(0);
    else if (f >= 0) begin_exit(f == FIXED_TEXT ? 't' : f == FIXED_SIGNOUT ? 's' : f == FIXED_RESTART ? 'r' : 'p');   /* ৩৪চ: নিরাপদে */
}
static int menu_open, menu_hover = -1, sub_cat = -1, sub_hover = -1;
static int menu_x, menu_y, menu_h, sub_x, sub_y, sub_h, sub_n;
/* ধাপ ৩২ঘ: Modern Start — মাঝখানে বড় প্যানেল: সব অ্যাপ ঘরে ঘরে (আইকন + নাম), নিচে Terminal/About/
 * Text mode/Restart/Shut down। Classic মেনু অপরিবর্তিত। */
#define MCOLS   6
#define MCELL_W 92
#define MCELL_H 78
#define MBAR_H  44
static int menu_w = 200, mgrid_rows;
/* ধাপ ৩২চ: Start-এ খোঁজা (টাইপ করলে নামে মেলে এমন অ্যাপ) আর চাকা দিয়ে স্ক্রল */
static char mq[32];
static int mq_len, mscroll, mlist[MAXAPPS], mlist_n;
/* ধাপ ৩৬চ: taskbar-এর খোঁজার প্যানেল (নিচে srch_*) */
static int srch_open, sq_len;
static char sq[48];
static void draw_search(void);
static gfx_surface *mica;
static void blit_round(const gfx_surface *src, int x, int y, int w, int h, int r);

static void menu_filter(void)
{
    int i;
    mlist_n = 0;
    for (i = 0; i < napps; i++) {
        const char *n = apps[i].name;
        int ok = 1;
        if (mq_len) {
            size_t a, b = (size_t)mq_len, ln = strlen(n);
            ok = 0;
            for (a = 0; a + b <= ln && !ok; a++) if (!strncasecmp(n + a, mq, b)) ok = 1;
        }
        if (ok) mlist[mlist_n++] = i;
    }
    mscroll = 0;
}
static int in_start(int px, int py);
static int modern(void);

/* প্রধান মেনুর সারি: 0..ncats-1 বিভাগ, তারপর বিভাজক, তারপর NFIXED */
static int menu_rows(void) { return ncats + nfix; }

static void menu_geometry(void)
{
    if (modern()) {                              /* ধাপ ৩২ঘ */
        int maxrows = (H - TASK_H - PANEL_H - 44 - MBAR_H - 24) / MCELL_H, rows = (napps + MCOLS - 1) / MCOLS;
        if (rows > maxrows) rows = maxrows;
        if (rows < 1) rows = 1;
        mgrid_rows = rows;
        menu_w = MCOLS * MCELL_W + 32;
        menu_h = 44 + rows * MCELL_H + 12 + MBAR_H;
        menu_x = (W - menu_w) / 2;
        menu_y = H - TASK_H - menu_h - 8;
        if (menu_y < PANEL_H) menu_y = PANEL_H;
        return;
    }
    menu_w = MENU_W;
    menu_h = menu_rows() * ITEM_H + 8 + 10 + 30;     /* +বিভাজক +শিরোনাম-ফিতা */
    menu_x = 2;
    menu_y = H - TASK_H - menu_h;
    if (menu_y < PANEL_H) menu_y = PANEL_H;
}

static void sub_geometry(void)
{
    int i;
    sub_n = 0;
    if (sub_cat < 0) return;
    for (i = 0; i < napps; i++) if (!strcmp(apps[i].category, cats[sub_cat])) sub_n++;
    sub_h = sub_n * ITEM_H + 8;
    sub_x = menu_x + MENU_W - 2;
    sub_y = menu_y + 30 + 4 + sub_cat * ITEM_H - 4;
    if (sub_y + sub_h > H - TASK_H) sub_y = H - TASK_H - sub_h;
    if (sub_y < PANEL_H) sub_y = PANEL_H;
}

static int sub_app(int row)
{
    int i, k = 0;
    for (i = 0; i < napps; i++) {
        if (!strcmp(apps[i].category, cats[sub_cat])) {
            if (k == row) return i;
            k++;
        }
    }
    return -1;
}

static void damage_menu(void)
{
    damage(menu_x, menu_y, menu_w, menu_h);
    if (sub_cat >= 0) damage(sub_x, sub_y, SUB_W, sub_h);
}

/* ধাপ ৩৩ঘ: Acrylic (Windows 11-এর Start) — খোলার মুহূর্তে মেনুর নিচে পর্দায় যা আছে (জানালাসহ)
 * তার খুব ঝাপসা কপি, থিমের রঙে মেশানো: পেছনের জানালার আভাস হালকা বোঝা যায় */
static gfx_surface *acrylic;
static int modern(void);

static void build_acrylic(void)
{
    enum { B = 16 };
    int bw, bh, bx, by, x, y;
    uint32_t *avg;
    gfx_surface_free(acrylic);
    acrylic = NULL;
    if (!modern() || menu_w <= 0 || menu_h <= 0) return;
    bw = menu_w / B + 2; bh = menu_h / B + 2;
    avg = (uint32_t *)calloc((size_t)bw * bh, sizeof(uint32_t));
    acrylic = gfx_surface_new(menu_w, menu_h);
    if (!avg || !acrylic) { free(avg); gfx_surface_free(acrylic); acrylic = NULL; return; }
    for (by = 0; by < bh; by++)
        for (bx = 0; bx < bw; bx++) {
            unsigned long r = 0, g = 0, b = 0, n = 0;
            int x0 = menu_x + bx * B - B, y0 = menu_y + by * B - B, xx, yy;
            for (yy = y0; yy < y0 + 2 * B; yy += 3)              /* ২ খোপ চওড়া জায়গা = বেশি ঝাপসা */
                for (xx = x0; xx < x0 + 2 * B; xx += 3) {
                    uint32_t c;
                    if (xx < 0 || yy < 0 || xx >= W || yy >= H) continue;
                    c = S->px[yy * S->stride + xx];
                    r += GFX_R(c); g += GFX_G(c); b += GFX_B(c); n++;
                }
            if (!n) n = 1;
            avg[by * bw + bx] = GFX_RGB(r / n, g / n, b / n);
        }
    for (y = 0; y < menu_h; y++) {
        int fy = (y + B / 2) % B, cy = (y + B / 2) / B;
        for (x = 0; x < menu_w; x++) {
            int fx = (x + B / 2) % B, cx = (x + B / 2) / B, k, ch[3];
            uint32_t c00 = avg[cy * bw + cx], c10 = avg[cy * bw + cx + 1];
            uint32_t c01 = avg[(cy + 1) * bw + cx], c11 = avg[(cy + 1) * bw + cx + 1];
            for (k = 0; k < 3; k++) {
                int sh = 16 - 8 * k;
                int a = (int)((c00 >> sh) & 255) * (B - fx) + (int)((c10 >> sh) & 255) * fx;
                int b2 = (int)((c01 >> sh) & 255) * (B - fx) + (int)((c11 >> sh) & 255) * fx;
                int v = (a * (B - fy) + b2 * fy) / (B * B);
                int t = (int)((T->title_a1 >> sh) & 255);
                ch[k] = (v * 32 + t * 68) / 100;              /* ৩২% পেছনের ছবি, ৬৮% থিমের রং */
            }
            acrylic->px[y * acrylic->stride + x] = GFX_RGB(ch[0], ch[1], ch[2]);
        }
    }
    free(avg);
}

static void srch_show(int on);
static void open_menu(int on)
{
    if (on && srch_open) srch_show(0);          /* ধাপ ৩৬চ: Start খুললে খোঁজার প্যানেল বন্ধ */
    if (menu_open) damage_menu();
    menu_open = on;
    menu_hover = sub_hover = -1;
    sub_cat = -1;
    if (on) {
        load_apps();
        mq_len = 0; mq[0] = 0;                   /* ধাপ ৩২চ */
        menu_filter();
        menu_geometry();
        build_acrylic();                         /* ধাপ ৩৩ঘ: S-এ এখনো মেনু ছাড়া আগের ছবি */
        damage_menu();
    }
    damage(0, H - TASK_H, W, TASK_H);           /* ধাপ ৩২ঘ: Modern-এ Start মাঝখানে */
}

/* Modern Start-এর ঘর আর নিচের বোতাম */
static void mcell_rect(int i, int *x, int *y)
{
    *x = menu_x + 16 + (i % MCOLS) * MCELL_W;
    *y = menu_y + 44 + (i / MCOLS) * MCELL_H;
}

static void mfixed_rect(int f, int *x, int *y, int *w, int *h)
{
    int bw = (menu_w - 32) / nfix;
    *x = menu_x + 16 + f * bw;
    *y = menu_y + menu_h - MBAR_H + 8;
    *w = bw - 6;
    *h = MBAR_H - 16;
}

/* খোঁজা/স্ক্রলের পরে k-তম ঘরে কোন অ্যাপ (−1 = নেই) */
static int mcell_app(int k)
{
    int j = mscroll * MCOLS + k;
    return k < mgrid_rows * MCOLS && j >= 0 && j < mlist_n ? mlist[j] : -1;
}

static void draw_menu_modern(void)
{
    int i, n = mgrid_rows * MCOLS, sx = menu_x + menu_w - 236;
    if (acrylic && acrylic->w == menu_w && acrylic->h == menu_h) {    /* ধাপ ৩৩ঘ: Acrylic */
        gfx_surface sub = *acrylic;
        int row;
        for (row = 0; row < menu_h; row++) {               /* গোল কোণ (blit_round-এর মতো, কিন্তু নিজের মাপের ছবি) */
            int in = 0, r = 8;
            if (row < r) in = r - (int)sqrt((double)(r * r - (r - row) * (r - row)));
            else if (row >= menu_h - r) in = r - (int)sqrt((double)(r * r - (row - (menu_h - r - 1)) * (row - (menu_h - r - 1))));
            sub.px = acrylic->px + row * acrylic->stride;
            sub.h = 1;
            gfx_blit(S, menu_x + in, menu_y + row, &sub, in, 0, menu_w - 2 * in, 1);
        }
    }
    else if (mica) blit_round(mica, menu_x, menu_y, menu_w, menu_h, 8);   /* ধাপ ৩২চ: Mica */
    else gfx_fill_round_rect(S, menu_x, menu_y, menu_w, menu_h, 8, T->window_bg);
    gfx_round_rect(S, menu_x, menu_y, menu_w, menu_h, 8, T->light);
    gfx_text(S, NULL, menu_x + 20, menu_y + 14, mq_len ? "Search results" : "All apps", T->text);
    /* খোঁজার ঘর (টাইপ করলেই) */
    gfx_fill_round_rect(S, sx, menu_y + 9, 220, 26, 6, T->field);
    /* ধাপ ৩৩গ: ঘর সবসময় "সক্রিয়" — কার্সর দেখা যায় (খালি থাকলে শুরুতে, পাশে হালকা লেখা), টাইপ করা লেখা ঘরের রঙে */
    gfx_round_rect(S, sx, menu_y + 9, 220, 26, 6, T->accent);
    gfx_fill_rect(S, sx + 6, menu_y + 33, 208, 2, T->accent);
    gfx_set_clip(S, sx + 4, menu_y + 10, 212, 24);
    if (mq_len) {
        int tw = gfx_text_width(NULL, mq), tx = sx + 10;
        if (tx + tw > sx + 206) tx = sx + 206 - tw;          /* লম্বা হলে শেষটা দেখা যায় */
        gfx_text(S, NULL, tx, menu_y + 14, mq, T->field_text);
        gfx_fill_rect(S, tx + tw + 1, menu_y + 13, 2, 18, T->field_text);
    } else {
        gfx_fill_rect(S, sx + 10, menu_y + 13, 2, 18, T->field_text);
        gfx_text(S, NULL, sx + 16, menu_y + 14, "Type to search", T->text_dim);
    }
    gfx_reset_clip(S);
    if (!mlist_n) gfx_text(S, NULL, menu_x + 20, menu_y + 60, "No program with that name.", T->text_dim);
    if (mscroll > 0) gfx_text(S, NULL, menu_x + menu_w / 2 - 4, menu_y + 30, "^", T->text_dim);
    if ((mscroll + mgrid_rows) * MCOLS < mlist_n)
        gfx_text(S, NULL, menu_x + menu_w / 2 - 4, menu_y + menu_h - MBAR_H - 18, "v", T->text_dim);
    for (i = 0; i < n; i++) {
        int x, y, tw, a = mcell_app(i);
        char nm[16];
        if (a < 0) break;
        mcell_rect(i, &x, &y);
        if (i == menu_hover) gfx_fill_round_rect(S, x, y, MCELL_W - 4, MCELL_H - 4, 6, T->face_hover);
        ui_draw_icon(S, x + (MCELL_W - 4 - 32) / 2, y + 8, 32, apps[a].icon,
                     !strcmp(apps[a].icon, "code") ? 'e' : !strcmp(apps[a].icon, "files") ? 'f' : apps[a].window ? 'g' : 't');
        snprintf(nm, sizeof(nm), "%s", apps[a].name);
        while ((tw = gfx_text_width(NULL, nm)) > MCELL_W - 10 && strlen(nm) > 3) {
            size_t l = strlen(nm);
            nm[l - 1] = 0;
            if (l > 4) { nm[l - 2] = '.'; nm[l - 3] = '.'; }
        }
        gfx_text(S, NULL, x + (MCELL_W - 4 - tw) / 2, y + 48, nm, T->text);
    }
    gfx_fill_rect(S, menu_x + 1, menu_y + menu_h - MBAR_H, menu_w - 2, MBAR_H - 8, T->face);
    gfx_fill_round_rect(S, menu_x + 1, menu_y + menu_h - 16, menu_w - 2, 15, 7, T->face);
    gfx_hline(S, menu_x + 1, menu_y + menu_h - MBAR_H, menu_w - 2, T->line);
    /* ধাপ ৩৭ঠ: লেখার বোতামের বদলে আইকন (জায়গা আর কাজ একই); নামটা আইকনের পাশে ছোট করে,
     * আর ওপর দিয়ে গেলে বারের ওপরে পুরো নাম */
    for (i = 0; i < nfix; i++) {
        static const int glyph[NFIXED] = { UG_TERMINAL, UG_INFO, UG_FILE_TEXT, UG_LOCK, UG_ARROW_RIGHT, UG_REFRESH, UG_POWER };
        int f = fixv[i], x, y, w, h, tw = gfx_text_width(NULL, fixed_names[f]), hov = menu_hover == 1000 + i;
        uint32_t ic = hov && f == FIXED_OFF ? GFX_WHITE : T->text;
        mfixed_rect(i, &x, &y, &w, &h);
        if (hov) gfx_fill_round_rect(S, x, y, w, h, 4, f == FIXED_OFF ? T->close_hover : T->face_hover);
        if (tw + 26 <= w && nfix < NFIXED) {                 /* জায়গা আছে: আইকন + নাম (৪২y: সাতটা হলে সবগুলোই শুধু আইকন) */
            int gx = x + (w - (tw + 26)) / 2;
            ug_glyph(S, glyph[f], gx, y + (h - 20) / 2, 20, ic);
            gfx_text(S, NULL, gx + 26, y + (h - 16) / 2, fixed_names[f], ic);
        } else {                                             /* সরু: শুধু আইকন, নাম ওপরে */
            ug_glyph(S, glyph[f], x + (w - 20) / 2, y + (h - 20) / 2, 20, ic);
            if (hov) {
                int bx = x + w / 2 - (tw + 16) / 2;
                if (bx < menu_x + 4) bx = menu_x + 4;
                if (bx + tw + 16 > menu_x + menu_w - 4) bx = menu_x + menu_w - 4 - (tw + 16);
                gfx_fill_round_rect(S, bx, y - 30, tw + 16, 24, 6, T->window_bg);
                gfx_round_rect(S, bx, y - 30, tw + 16, 24, 6, T->light);
                gfx_text(S, NULL, bx + 8, y - 26, fixed_names[f], T->text);
            }
        }
    }
}

static void draw_menu(void)
{
    int i, y;
    if (!menu_open) return;
    if (modern()) { draw_menu_modern(); return; }   /* ধাপ ৩২ঘ */
    ui_panel(S, menu_x, menu_y, MENU_W, menu_h, T->face, 1);
    gfx_gradient_v(S, menu_x + 3, menu_y + 3, MENU_W - 6, 26, T->title_a1, T->title_a2);
    gfx_text(S, NULL, menu_x + 12, menu_y + 8, "rozOS", GFX_WHITE);
    y = menu_y + 34;
    for (i = 0; i < ncats; i++, y += ITEM_H) {
        ui_menu_item(S, menu_x + 4, y, MENU_W - 8, ITEM_H, cats[i], i == menu_hover || i == sub_cat);
        gfx_text(S, NULL, menu_x + MENU_W - 20, y + 4, ">", T->text_dim);
    }
    ui_separator(S, menu_x + 6, y + 4, MENU_W - 12);
    y += 10;
    for (i = 0; i < nfix; i++, y += ITEM_H) {
        ui_menu_item(S, menu_x + 4, y, MENU_W - 8, ITEM_H, fixed_names[fixv[i]], ncats + i == menu_hover);
    }
    if (sub_cat >= 0 && sub_n > 0) {
        ui_panel(S, sub_x, sub_y, SUB_W, sub_h, T->face, 1);
        for (i = 0; i < sub_n; i++) {
            int a = sub_app(i);
            if (a >= 0) {
                int iy = sub_y + 4 + i * ITEM_H;
                /* ধাপ ১৪খ: নামের আগে ছোট আইকন (ছবি থাকলে ছবি); ধাপ ২৭ক-২: আইকন আর নামের মাঝে ফাঁক —
                 * আগে নামের আগে তিনটা ফাঁকা অক্ষর ছিল, আনুপাতিক ফন্টে তা আইকনের সমানই চওড়া */
                ui_menu_item(S, sub_x + 4, iy, SUB_W - 8, ITEM_H, "", i == sub_hover);
                gfx_text(S, NULL, sub_x + 9 + 16 + 8, iy + (ITEM_H - 16) / 2, apps[a].name,
                         i == sub_hover ? GFX_WHITE : T->text);
                ui_draw_icon(S, sub_x + 9, iy + (ITEM_H - 16) / 2, 16, apps[a].icon,
                             !strcmp(apps[a].icon, "code") ? 'e' : !strcmp(apps[a].icon, "files") ? 'f'
                             : apps[a].window ? 'g' : 't');
            }
        }
    }
}

/* ধাপ ৩৪চ: Modern Start-এর একটা ঘর/নিচের বোতাম চালু (মাউস আর কিবোর্ড একই পথে) */
static void menu_activate_modern(int hit)
{
    int a = hit >= 0 && hit < 1000 ? mcell_app(hit) : -1;
    open_menu(0);
    if (hit < 0) return;
    if (hit < 1000) {
        if (a >= 0) app_start(a);
    } else {
        int f = hit - 1000;
        fixed_run(f);
    }
}

/* ধাপ ৩৪চ: হাইলাইট সরানো — abs = খোঁজার ফলের পুরো তালিকায় নম্বর (দরকারে স্ক্রল), বা নিচের বোতাম */
static void menu_hover_abs(int abs)
{
    int row = abs / MCOLS;
    if (row < mscroll) mscroll = row;
    if (row >= mscroll + mgrid_rows) mscroll = row - mgrid_rows + 1;
    menu_hover = abs - mscroll * MCOLS;
}

static void menu_nav_modern(int k)
{
    int abs = menu_hover >= 0 && menu_hover < 1000 ? mscroll * MCOLS + menu_hover : -1;
    int f = menu_hover >= 1000 ? menu_hover - 1000 : -1, back = k == '\t' && shift_down;
    if (k == GFX_KEY_LEFT || back) {
        if (abs > 0) menu_hover_abs(abs - 1);
        else if (f > 0) menu_hover = 1000 + f - 1;
        else if (f == 0 && mlist_n) menu_hover_abs(mlist_n - 1);
        else if (abs == 0 || (abs < 0 && f < 0)) menu_hover = 1000 + nfix - 1;
    } else if (k == GFX_KEY_RIGHT || k == '\t') {
        if (abs >= 0 && abs + 1 < mlist_n) menu_hover_abs(abs + 1);
        else if (abs >= 0 || (f < 0 && !mlist_n)) menu_hover = 1000;
        else if (f >= 0 && f + 1 < nfix) menu_hover = 1000 + f + 1;
        else if (mlist_n) menu_hover_abs(0);
        else menu_hover = 1000;
    } else if (k == GFX_KEY_DOWN) {
        if (abs < 0 && f < 0) { if (mlist_n) menu_hover_abs(0); else menu_hover = 1000; }
        else if (abs >= 0 && abs + MCOLS < mlist_n) menu_hover_abs(abs + MCOLS);
        else if (abs >= 0) menu_hover = 1000 + (abs % MCOLS) * nfix / MCOLS;
    } else if (k == GFX_KEY_UP) {
        if (abs >= MCOLS) menu_hover_abs(abs - MCOLS);
        else if (f >= 0 && mlist_n) {
            int last = (mlist_n - 1) / MCOLS * MCOLS, col = f * MCOLS / nfix;
            menu_hover_abs(last + col < mlist_n ? last + col : mlist_n - 1);
        }
    }
    damage_menu();
}

/* ধাপ ৩২চ: Start খোলা থাকলে কী — লেখা = খোঁজা, Backspace, Enter = হাইলাইট করা (না থাকলে প্রথমটা) চালু
 * ধাপ ৩৪চ: Tab/Shift+Tab আর তীর দিয়ে হাইলাইট সরানো */
static void menu_key(int k)
{
    if (k == '\t' || k == GFX_KEY_LEFT || k == GFX_KEY_RIGHT || k == GFX_KEY_UP || k == GFX_KEY_DOWN) {
        menu_nav_modern(k);
        return;
    }
    if (k == '\b' || k == 127) { if (mq_len) mq[--mq_len] = 0; }
    else if (k == '\n' || k == '\r') {
        if (menu_hover >= 0) { menu_activate_modern(menu_hover); return; }   /* ৩৪চ */
        if (mlist_n) {                           /* আগের মতো: খোঁজার প্রথম ফল (স্ক্রল যাই হোক) */
            int a = mlist[0];
            open_menu(0);
            app_start(a);
        }
        return;
    } else if (k >= 32 && k < 127 && mq_len < (int)sizeof(mq) - 1) { mq[mq_len++] = (char)k; mq[mq_len] = 0; }
    else return;
    menu_filter();
    menu_hover = -1;
    damage_menu();
}

/* ধাপ ৩৪চ: Classic Start-এ কিবোর্ড — ওপর/নিচ/Tab = সারি (বিভাগে গেলে পাশের তালিকা খোলে), ডান/Enter =
 * তালিকায় ঢোকা, বাঁ = বেরোনো, Enter = চালু */
static void classic_open_sub(int row)
{
    sub_cat = row < ncats ? row : -1;
    sub_hover = -1;
    sub_geometry();
}

static void menu_key_classic(int k)
{
    int rows = menu_rows(), back = (k == '\t' && shift_down) || k == GFX_KEY_UP;
    damage_menu();
    if (sub_hover >= 0) {                        /* পাশের তালিকার ভেতরে */
        if (k == GFX_KEY_LEFT) sub_hover = -1;
        else if (k == '\n' || k == '\r' || k == GFX_KEY_RIGHT) {
            int a = sub_app(sub_hover);
            if (k == GFX_KEY_RIGHT) { damage_menu(); return; }
            open_menu(0);
            if (a >= 0) app_start(a);
            return;
        } else if (k == '\t' || k == GFX_KEY_UP || k == GFX_KEY_DOWN) {
            sub_hover = back ? (sub_hover + sub_n - 1) % sub_n : (sub_hover + 1) % sub_n;
        }
        damage_menu();
        return;
    }
    if (k == '\t' || k == GFX_KEY_UP || k == GFX_KEY_DOWN) {
        if (menu_hover < 0) menu_hover = back ? rows - 1 : 0;
        else menu_hover = back ? (menu_hover + rows - 1) % rows : (menu_hover + 1) % rows;
        classic_open_sub(menu_hover);
    } else if ((k == GFX_KEY_RIGHT || k == '\n' || k == '\r') && menu_hover >= 0 && menu_hover < ncats) {
        if (sub_cat != menu_hover) classic_open_sub(menu_hover);
        if (sub_n > 0) sub_hover = 0;
    } else if ((k == '\n' || k == '\r') && menu_hover >= ncats) {
        int f = menu_hover - ncats;
        open_menu(0);
        fixed_run(f);
        return;
    }
    damage_menu();
}

static void menu_wheel(int dir)
{
    int max = (mlist_n + MCOLS - 1) / MCOLS - mgrid_rows;
    if (max < 0) max = 0;
    mscroll += dir;
    if (mscroll < 0) mscroll = 0;
    if (mscroll > max) mscroll = max;
    menu_hover = -1;
    damage_menu();
}

/* ধাপ ৪২ধ: Start মেনুতে (x, y)-এ কোন প্রোগ্রাম; না থাকলে -1 */
static int start_app_at(int x, int y)
{
    int i, cx, cy;
    if (modern()) {
        for (i = 0; i < mgrid_rows * MCOLS && mcell_app(i) >= 0; i++) {
            mcell_rect(i, &cx, &cy);
            if (x >= cx && x < cx + MCELL_W - 4 && y >= cy && y < cy + MCELL_H - 4) return mcell_app(i);
        }
        return -1;
    }
    if (sub_cat < 0 || x < sub_x || x >= sub_x + SUB_W || y < sub_y + 4 || y >= sub_y + sub_h) return -1;
    i = (y - sub_y - 4) / ITEM_H;
    return i < sub_n ? sub_app(i) : -1;
}

static int menu_mouse_modern(int type, int x, int y)
{
    int hit = -1, i, n = mgrid_rows * MCOLS;
    if (x >= menu_x && x < menu_x + menu_w && y >= menu_y && y < menu_y + menu_h) {
        for (i = 0; i < n && hit < 0; i++) {
            if (mcell_app(i) < 0) break;
            int cx, cy;
            mcell_rect(i, &cx, &cy);
            if (x >= cx && x < cx + MCELL_W - 4 && y >= cy && y < cy + MCELL_H - 4) hit = i;
        }
        for (i = 0; i < nfix && hit < 0; i++) {
            int fx, fy, fw, fh;
            mfixed_rect(i, &fx, &fy, &fw, &fh);
            if (x >= fx && x < fx + fw && y >= fy && y < fy + fh) hit = 1000 + i;
        }
        if (hit != menu_hover) { menu_hover = hit; damage_menu(); }
        if (type == GFX_EV_MOUSE_UP && hit >= 0) menu_activate_modern(hit);   /* ৩৪চ: কিবোর্ডের সাথে একই পথ */
        return 1;
    }
    if (menu_hover != -1) { menu_hover = -1; damage_menu(); }
    if (type == GFX_EV_MOUSE_DOWN) {
        open_menu(0);
        return in_start(x, y);
    }
    return 0;
}

/* মেনুতে মাউস: 1 = মেনুর ওপরে ছিল (ঘটনা শেষ) */
static int menu_mouse(int type, int x, int y)
{
    int row = -1, srow = -1, in_main, in_sub;
    if (!menu_open) return 0;
    if (modern()) return menu_mouse_modern(type, x, y);   /* ধাপ ৩২ঘ */
    in_main = x >= menu_x && x < menu_x + MENU_W && y >= menu_y && y < menu_y + menu_h;
    in_sub = sub_cat >= 0 && x >= sub_x && x < sub_x + SUB_W && y >= sub_y && y < sub_y + sub_h;
    if (in_sub) {
        srow = (y - sub_y - 4) / ITEM_H;
        if (srow < 0 || srow >= sub_n) srow = -1;
        if (srow != sub_hover) { sub_hover = srow; damage_menu(); }
        if (type == GFX_EV_MOUSE_UP && srow >= 0) {
            int a = sub_app(srow);
            open_menu(0);
            if (a >= 0) app_start(a);
        }
        return 1;
    }
    if (in_main) {
        int yy = y - menu_y - 34;
        if (yy >= 0 && yy < ncats * ITEM_H) row = yy / ITEM_H;
        else if (yy >= ncats * ITEM_H + 10) {
            int f = (yy - ncats * ITEM_H - 10) / ITEM_H;
            if (f < nfix) row = ncats + f;
        }
        if (row != menu_hover) {
            damage_menu();
            menu_hover = row;
            if (row >= 0 && row < ncats && row != sub_cat) {
                sub_cat = row;
                sub_hover = -1;
                sub_geometry();
            } else if (row >= ncats) {
                sub_cat = -1;
            }
            damage_menu();
        }
        if (type == GFX_EV_MOUSE_UP && row >= ncats) {
            int f = row - ncats;
            open_menu(0);
            fixed_run(f);
        }
        return 1;
    }
    if (type == GFX_EV_MOUSE_DOWN) {
        open_menu(0);
        return in_start(x, y);                      /* Start-এ আবার চাপা = শুধু বন্ধ */
    }
    return 0;
}

/* ---------- ডেস্কটপের আইকন ---------- */
/* ধাপ ১৪খ: image = /usr/share/icons/<image>.png (বা .bmp/.jpg) থাকলে সেই ছবি, না থাকলে আঁকা চিহ্ন */
struct dicon { const char *label; char kind; const char *cmd; int term; const char *image; };
static const struct dicon icons[] = {
    { "Terminal",   't', NULL, 1, "terminal" },
    { "Files",      'f', "files", 0, "files" },
    { "Code",       'e', "code", 0, "code" },
    { "Calculator", 'g', "gcalc", 0, "calculator" },
    { "Paint",      'g', "paint", 0, "paint" },
    { "Images",     'g', "imgview", 0, "images" },
    { "Help",       'e', "help", 1, "help" },
    { "Trash",      'f', "files --trash", 0, "trash" },   /* ধাপ ৩৬ট: মোছা জিনিস — Files-এ খোলে */
};
#define NICONS ((int)(sizeof(icons) / sizeof(icons[0])))
static int icon_sel = -1;

/* ধাপ ১৯চ: নিজের আইকন — ~/Desktop-এর ফাইল। .app = প্রোগ্রামের শর্টকাট (Start মেনুর মতো
 * name/run/icon/window), ফোল্ডার → Files, ছবি → imgview, অন্য ফাইল → Code। আগের ৭টার পরে বসে। */
#define DESKTOP_DIR roz_home("Desktop")          /* ধাপ ৪২ত: আগে সবার জন্য /home/Desktop */
#define MAXUSER 48
enum { UK_APP, UK_DIR, UK_IMAGE, UK_FILE, UK_LOCKED };   /* ধাপ ১৯ছ: UK_LOCKED = NAME.rozlock */
struct uicon { char label[40], path[200], run[200], image[64]; int kind, window, hidden;
               char target[200]; };   /* ধাপ ৩৮জ: শর্টকাট (.app-এ "target:") — খুললে এই ফাইল/ফোল্ডার */
static struct uicon uicons[MAXUSER];
static int nuser;
static unsigned long desk_sig;         /* ফোল্ডারের নামগুলোর ছাপ — বদলালে আবার পড়া */
static int desk_show_hidden;           /* ধাপ ১৯ছ: ডান-ক্লিক > Show hidden icons */

static int nicons_total(void) { return NICONS + nuser; }

/* ধাপ ৩৮ঘ: ডেস্কটপে একাধিক বাছাই — icon_mk[i] = বাছা (icon_sel = ফোকাস/শুরু, সেটাও বাছা দেখায়);
 * Ctrl+ক্লিক = যোগ/বাদ, Shift+ক্লিক = মাঝের সব, ফাঁকা জায়গায় চেপে টানা = বাক্সের ভেতরের সব (rubber band),
 * Ctrl+A = সব। ডান-ক্লিক মেনুর Open/Cut/Copy/Delete/Properties আর টেনে নেওয়া বাছা সবগুলোতে। */
static unsigned char icon_mk[NICONS + MAXUSER];
static int band_on, band_x0, band_y0, band_x1, band_y1, click_reduce = -1;

static int icon_marked(int i) { return i >= 0 && i < nicons_total() && (i == icon_sel || icon_mk[i]); }

static int is_picture(const char *n)
{
    static const char *const ext[] = { ".jpg", ".jpeg", ".png", ".bmp", ".gif", ".tga", ".ppm", ".webp" };   /* ধাপ ৪২থ: webp */
    const char *dot = strrchr(n, '.');
    size_t i;
    if (!dot) return 0;
    for (i = 0; i < sizeof(ext) / sizeof(ext[0]); i++) if (!strcasecmp(dot, ext[i])) return 1;
    return 0;
}

static int cmp_uicon(const void *a, const void *b)
{
    return strcasecmp(((const struct uicon *)a)->label, ((const struct uicon *)b)->label);
}

static void read_app_file(struct uicon *u)
{
    FILE *f = fopen(u->path, "r");
    char line[256];
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *v = strchr(line, ':');
        if (line[0] == '#' || !v) continue;
        *v++ = '\0';
        while (*v == ' ') v++;
        v[strcspn(v, "\r\n")] = '\0';
        if (!strcmp(line, "name")) snprintf(u->label, sizeof(u->label), "%s", v);
        else if (!strcmp(line, "run")) snprintf(u->run, sizeof(u->run), "%s", v);
        else if (!strcmp(line, "icon")) snprintf(u->image, sizeof(u->image), "%s", v);
        else if (!strcmp(line, "window")) u->window = !strcmp(v, "yes");
        else if (!strcmp(line, "target")) snprintf(u->target, sizeof(u->target), "%s", v);   /* ধাপ ৩৮জ */
    }
    fclose(f);
}

/* ~/Desktop পড়া; বদলেছে কিনা ফেরত (তাহলে আইকন আবার আঁকা লাগে) */
static int load_user_icons(void)
{
    DIR *d = opendir(DESKTOP_DIR);
    struct dirent *e;
    unsigned long sig = 5381;
    int n = 0, i;
    struct uicon tmp[MAXUSER];
    struct rozhide hid;
    rozhide_load(&hid, DESKTOP_DIR);             /* ধাপ ১৯ছ: লুকানো নামের তালিকা */
    for (i = 0; i < hid.n; i++) {
        const char *c;
        for (c = hid.names[i]; *c; c++) sig = sig * 31 + (unsigned char)*c;
    }
    sig = sig * 7 + (unsigned long)desk_show_hidden;
    if (d) {
        while ((e = readdir(d)) && n < MAXUSER) {
            struct uicon *u = &tmp[n];
            const char *c;
            size_t L = strlen(e->d_name);
            int hidden = rozhide_has(&hid, e->d_name);
            if (e->d_name[0] == '.') continue;
            if (hidden && !desk_show_hidden) continue;
            for (c = e->d_name; *c; c++) sig = sig * 33 + (unsigned char)*c;
            sig = sig * 33 + (unsigned long)e->d_type;
            memset(u, 0, sizeof(*u));
            u->hidden = hidden;
            snprintf(u->path, sizeof(u->path), "%s/%s", DESKTOP_DIR, e->d_name);
            snprintf(u->label, sizeof(u->label), "%s", e->d_name);
            if (e->d_type == DT_DIR) u->kind = UK_DIR;
            else if (L > strlen(ROZLOCK_EXT) && !strcmp(e->d_name + L - strlen(ROZLOCK_EXT), ROZLOCK_EXT) &&
                     rozlock_is_lockfile(u->path)) {
                u->kind = UK_LOCKED;
                rozlock_display_name(e->d_name, u->label, sizeof(u->label));
            }
            else if (strlen(e->d_name) > 4 && !strcmp(e->d_name + strlen(e->d_name) - 4, ".app")) {
                u->kind = UK_APP;
                u->label[strlen(u->label) - 4] = '\0';
                read_app_file(u);
            } else if (is_picture(e->d_name)) u->kind = UK_IMAGE;
            else u->kind = UK_FILE;
            n++;
        }
        closedir(d);
    }
    rozhide_free(&hid);
    if (sig == desk_sig && n == nuser) return 0;
    desk_sig = sig;
    qsort(tmp, (size_t)n, sizeof(tmp[0]), cmp_uicon);
    memcpy(uicons, tmp, sizeof(tmp[0]) * (size_t)n);
    nuser = n;
    if (icon_sel >= nicons_total()) icon_sel = -1;
    memset(icon_mk, 0, sizeof(icon_mk));         /* ৩৮ঘ: তালিকা বদলেছে — বাছাই নতুন করে */
    return 1;
}

static void icon_rect(int i, int *x, int *y, int *w, int *h)
{
    int per = (H - TASK_H - PANEL_H - 12) / 72;       /* ধাপ ১৪খ: জায়গা না হলে পাশের কলামে */
    if (per < 1) per = 1;
    *x = 16 + (i / per) * 84;
    *y = PANEL_H + 12 + (i % per) * 72;
    *w = 72;
    *h = 66;
}

static const char *icon_label(int i) { return i < NICONS ? icons[i].label : uicons[i - NICONS].label; }

static void draw_icons(void)
{
    int i;
    for (i = 0; i < nicons_total(); i++) {
        int x, y, w, h, tw;
        char lbl[16];
        icon_rect(i, &x, &y, &w, &h);
        if (icon_marked(i)) gfx_fill_round_rect(S, x, y, w, h, 6, T->select);   /* ৩৮ঘ: সব বাছা */
        /* ধাপ ১৪খ: ছবি থাকলে ৩২x৩২ ছবি, নইলে 3D বাক্সে আঁকা চিহ্ন */
        if (i < NICONS) ui_draw_icon(S, x + 20, y + 6, 32, icons[i].image, icons[i].kind);
        else {
            const struct uicon *u = &uicons[i - NICONS];
            char k = u->kind == UK_DIR ? 'f' : u->kind == UK_IMAGE ? 'i' : u->kind == UK_FILE ? 'd' :
                     u->kind == UK_LOCKED ? 'l' : u->window ? 'g' : 't';
            /* ধাপ ২৮চ-৩: নিজের ফাইল/ফোল্ডারে ধরনের আইকন (folder, text-file, pdf-file … — help icons) */
            const char *img = u->kind == UK_IMAGE ? u->path : u->kind == UK_LOCKED ? "locked-folder" :
                              u->kind == UK_DIR ? "folder" : u->kind == UK_FILE ? ui_file_icon(u->label, 0, 0, NULL) : u->image;
            if (u->kind == UK_APP && u->target[0]) {     /* ধাপ ৩৮জ: শর্টকাট — আসল জিনিসের আইকন + কোণে তীর */
                struct stat tst;
                int isdir = stat(u->target, &tst) == 0 && S_ISDIR(tst.st_mode);
                k = isdir ? 'f' : is_picture(u->target) ? 'i' : 'd';
                img = isdir ? "folder" : is_picture(u->target) ? u->target : ui_file_icon(u->target, 0, 0, NULL);
            }
            ui_draw_icon(S, x + 20, y + 6, 32, img, k);
            if (u->kind == UK_APP && u->target[0]) {
                gfx_fill_round_rect(S, x + 18, y + 26, 14, 14, 3, GFX_WHITE);
                ug_glyph(S, UG_SHORTCUT, x + 18, y + 26, 14, GFX_RGBA(20, 90, 200, 255));
            }
        }
        /* ধাপ ১৯চ: লম্বা নাম কেটে */
        snprintf(lbl, sizeof(lbl), "%s", icon_label(i));
        if (strlen(icon_label(i)) > 11) { lbl[9] = '.'; lbl[10] = '.'; lbl[11] = '\0'; }   /* আগের ৭টার নাম পুরো */
        tw = gfx_text_width(NULL, lbl);
        if (modern()) {                          /* ধাপ ৩২ঙ: Modern — ছবির ওপরে সাদা লেখা + ছায়া (হালকা থিমেও পড়া যায়) */
            gfx_text(S, NULL, x + (w - tw) / 2 + 1, y + 45, lbl, GFX_RGBA(0, 0, 0, 255));
            gfx_text(S, NULL, x + (w - tw) / 2, y + 44, lbl,
                     (i >= NICONS && uicons[i - NICONS].hidden) ? GFX_RGB(190, 190, 190) : GFX_WHITE);
        } else
        gfx_text(S, NULL, x + (w - tw) / 2, y + 44, lbl, icon_marked(i) ? GFX_WHITE :
                 (i >= NICONS && uicons[i - NICONS].hidden) ? T->text_dim : T->text);   /* ধাপ ১৯ছ: লুকানো = ঝাপসা */
    }
}

static int icon_at(int px, int py)
{
    int i;
    for (i = 0; i < nicons_total(); i++) {
        int x, y, w, h;
        icon_rect(i, &x, &y, &w, &h);
        if (px >= x && px < x + w && py >= y && py < y + h) return i;
    }
    return -1;
}

/* ধাপ ৩৬চ: ফাইল/ফোল্ডার ধরন অনুযায়ী খোলা (আগে launch_icon-এর ভেতরে ছিল; এখন খোঁজার প্যানেলও ব্যবহার করে) */
static void open_by_type(const char *path, int isdir, int isimage)
{
    char cmd[480], prog[200];
    if (!isdir && ui_assoc_get(path, prog, sizeof(prog))) {   /* ধাপ ৩৮ঞ: ইউজারের পছন্দ / /etc/rozopen.conf */
        snprintf(cmd, sizeof(cmd), "%s '%s'", prog, path);
        spawn(cmd);
        return;
    }
    /* ধাপ ২৮ঘ: লেখার ফাইল (.txt .md .log .conf .ini .csv) Notepad-এ, বাকি Code-এ */
    {
        const char *dot = strrchr(path, '.');
        int note = dot && (!strcasecmp(dot, ".txt") || !strcasecmp(dot, ".md") || !strcasecmp(dot, ".log") ||
                           !strcasecmp(dot, ".conf") || !strcasecmp(dot, ".ini") || !strcasecmp(dot, ".csv"));
        /* ধাপ ৩২ক: ভিডিও → rozplay (প্যাকেজ বসানো থাকলে) */
        int video = dot && !isdir && access("/usr/bin/rozplay", X_OK) == 0 &&
                    (!strcasecmp(dot, ".mp4") || !strcasecmp(dot, ".m4v") || !strcasecmp(dot, ".mkv") ||
                     !strcasecmp(dot, ".webm") || !strcasecmp(dot, ".avi") || !strcasecmp(dot, ".mov") ||
                     !strcasecmp(dot, ".flv") || !strcasecmp(dot, ".mpg") || !strcasecmp(dot, ".mpeg") ||
                     !strcasecmp(dot, ".ts") || !strcasecmp(dot, ".wmv") || !strcasecmp(dot, ".3gp") ||
                     !strcasecmp(dot, ".ogv"));
        /* ধাপ ৩৩ক: ওয়েব পাতা → NetSurf (প্যাকেজ বসানো থাকলে) */
        int web = dot && !isdir && access("/usr/bin/netsurf", X_OK) == 0 &&
                  (!strcasecmp(dot, ".html") || !strcasecmp(dot, ".htm") || !strcasecmp(dot, ".xhtml"));
        /* ধাপ ৩৩চ: গান → rozmusic */
        int music = dot && !isdir && access("/usr/bin/rozmusic", X_OK) == 0 &&
                    (!strcasecmp(dot, ".mp3") || !strcasecmp(dot, ".wav") || !strcasecmp(dot, ".ogg") ||
                     !strcasecmp(dot, ".opus") || !strcasecmp(dot, ".flac") || !strcasecmp(dot, ".m4a") ||
                     !strcasecmp(dot, ".aac") || !strcasecmp(dot, ".wma"));
        /* ধাপ ৩৭ঠ: খাতা → rozSheets (প্যাকেজ বসানো থাকলে) — Files-এর মতো (.csv না থাকলে আগের মতো Notepad) */
        int sheet = dot && !isdir && access("/usr/bin/rozsheets", X_OK) == 0 &&
                    (!strcasecmp(dot, ".rsh") || !strcasecmp(dot, ".xlsx") || !strcasecmp(dot, ".csv"));
        snprintf(cmd, sizeof(cmd), "%s '%s'", isdir ? "files" : isimage ? "imgview" :
                 video ? "rozplay" : music ? "rozmusic" : web ? "netsurf" : sheet ? "rozsheets" : note ? "notepad" : "code", path);
    }
    spawn(cmd);
}

static void launch_icon(int i)
{
    char cmd[480];
    const struct uicon *u;
    if (i < NICONS) {
        if (icons[i].term) spawn_terminal(icons[i].cmd, 0);
        else spawn(icons[i].cmd);
        return;
    }
    u = &uicons[i - NICONS];
    if (u->kind == UK_APP && u->target[0]) {     /* ধাপ ৩৮জ: শর্টকাট */
        struct stat tst;
        if (stat(u->target, &tst) != 0) {        /* আসলটা সরানো/মোছা হয়েছে */
            snprintf(cmd, sizeof(cmd), "files --missing '%s'", u->target);
            spawn(cmd);
            return;
        }
        open_by_type(u->target, S_ISDIR(tst.st_mode), is_picture(u->target));
        return;
    }
    if (u->kind == UK_APP) {
        if (!u->run[0]) return;
        if (u->window) spawn(u->run);
        else spawn_terminal(u->run, 1);
        return;
    }
    if (u->kind == UK_LOCKED) {                  /* ধাপ ১৯ছ: secret চেয়ে খোলা, তারপর Files-এ */
        snprintf(cmd, sizeof(cmd), "lockdlg unlock '%s' -o", u->path);
        spawn(cmd);
        return;
    }
    open_by_type(u->path, u->kind == UK_DIR, u->kind == UK_IMAGE);
}

static void damage_icons(void) { damage(0, PANEL_H, W, H - PANEL_H - TASK_H); }

/* ধাপ ৩৮ঘ: বাছাইয়ের সাহায্য */
static void marks_clear(void)
{
    int i, x, y, w, h;
    for (i = 0; i < nicons_total(); i++)
        if (icon_mk[i]) { icon_mk[i] = 0; icon_rect(i, &x, &y, &w, &h); damage(x, y, w, h); }
}

static void icon_damage(int i)
{
    int x, y, w, h;
    if (i < 0 || i >= nicons_total()) return;
    icon_rect(i, &x, &y, &w, &h);
    damage(x, y, w, h);
}

/* বাছা নিজের ফাইল/ফোল্ডারের (অ্যাপের শর্টকাট নয়) নম্বর; ফেরত কয়টা */
static int marked_files(int *out, int max)
{
    int i, n = 0;
    for (i = NICONS; i < nicons_total() && n < max; i++)
        if (icon_marked(i) && uicons[i - NICONS].kind != UK_APP) out[n++] = i;
    return n;
}

static int marked_count(void)
{
    int i, n = 0;
    for (i = 0; i < nicons_total(); i++) if (icon_marked(i)) n++;
    return n;
}

/* rubber band: বাক্সের সাথে মেলা আইকন বাছা */
static void band_update(void)
{
    int i, bx = band_x0 < band_x1 ? band_x0 : band_x1, by = band_y0 < band_y1 ? band_y0 : band_y1;
    int bw = abs(band_x1 - band_x0), bh = abs(band_y1 - band_y0);
    for (i = 0; i < nicons_total(); i++) {
        int x, y, w, h, in;
        icon_rect(i, &x, &y, &w, &h);
        in = x < bx + bw && x + w > bx && y < by + bh && y + h > by;
        if (in != (icon_mk[i] != 0)) { icon_mk[i] = (unsigned char)in; damage(x, y, w, h); }
    }
}

static void band_damage(void)
{
    int bx = band_x0 < band_x1 ? band_x0 : band_x1, by = band_y0 < band_y1 ? band_y0 : band_y1;
    damage(bx - 1, by - 1, abs(band_x1 - band_x0) + 3, abs(band_y1 - band_y0) + 3);
}

static void draw_band(void)
{
    int bx, by, bw, bh;
    if (!band_on) return;
    bx = band_x0 < band_x1 ? band_x0 : band_x1;
    by = band_y0 < band_y1 ? band_y0 : band_y1;
    bw = abs(band_x1 - band_x0);
    bh = abs(band_y1 - band_y0);
    if (bw < 2 || bh < 2) return;
    gfx_fill_rect_alpha(S, bx, by, bw, bh, (T->accent & 0x00FFFFFF) | 0x40000000u);
    gfx_rect(S, bx, by, bw, bh, T->accent);
}

/* ধাপ ৩৪চ: ডেস্কটপে কিবোর্ড — Tab/Shift+Tab = পরের/আগের আইকন, তীর = ওপর-নিচ (কলামের ভেতরে) আর পাশের
 * কলাম, Enter = খোলা। 1 = কী নেওয়া হলো */
static int desk_key(int k)
{
    int n = nicons_total(), per = (H - TASK_H - PANEL_H - 12) / 72, sel = icon_sel, x, y, w, h;
    if (n <= 0) return 0;
    if (per < 1) per = 1;
    if (k == '\n' || k == '\r') {
        if (sel < 0) return 0;
        launch_icon(sel);
        return 1;
    }
    if (k == '\t') sel = sel < 0 ? (shift_down ? n - 1 : 0) : shift_down ? (sel + n - 1) % n : (sel + 1) % n;
    else if (k == GFX_KEY_DOWN) sel = sel < 0 ? 0 : sel + 1 < n ? sel + 1 : sel;
    else if (k == GFX_KEY_UP) sel = sel < 0 ? 0 : sel > 0 ? sel - 1 : 0;
    else if (k == GFX_KEY_RIGHT) sel = sel < 0 ? 0 : sel + per < n ? sel + per : sel;
    else if (k == GFX_KEY_LEFT) sel = sel < 0 ? 0 : sel - per >= 0 ? sel - per : sel;
    else return 0;
    if (icon_sel >= 0) { icon_rect(icon_sel, &x, &y, &w, &h); damage(x, y, w, h); }
    marks_clear();                               /* ধাপ ৩৮ঘ: তীর/Tab-এ একটাই বাছা */
    icon_sel = sel;
    icon_rect(icon_sel, &x, &y, &w, &h);
    damage(x, y, w, h);
    desk_focus = 1;
    return 1;
}

/* ---------- ধাপ ১৯চ: ডেস্কটপের ডান-ক্লিক মেনু ---------- */
enum { CX_NEWTEXT = 1, CX_NEWFOLDER, CX_ADDICON, CX_WALLPAPER, CX_SETTINGS, CX_REFRESH,
       CX_OPEN, CX_REMOVE, CX_SHOWFILES,
       CX_LOCK, CX_UNLOCK, CX_HIDE, CX_SHOWHIDDEN,                   /* ধাপ ১৯ছ */
       CX_ABOUT,                                                      /* ধাপ ২১ */
       CX_DELETE,                                                     /* ধাপ ২৪ক */
       CX_CUT, CX_COPY, CX_PASTE, CX_PASTE_IN, CX_RENAME,             /* ধাপ ২৮ক */
       CX_NEWMENU, CX_NEWC, CX_NEWCPP, CX_NEWRWD, CX_NEWHTML,        /* ধাপ ৩৩গ: New ▸ */
       CX_PROPS, CX_SELALL,                                           /* ধাপ ৩৮ঘ */
       CX_OPENWITH,
       CX_APPOPEN, CX_APPADMIN };                                     /* ধাপ ৪২ধ: Start মেনুর ডান-ক্লিক */
#define CTX_START (-2)                          /* ctx_show: Start মেনুর প্রোগ্রাম (ctx_app_i) */
static int ctx_app_i;
                                               /* ধাপ ৩৮ঞ */
struct ctxitem { const char *label; int id; };
static const struct ctxitem ctx_desktop[] = {
    { "New", CX_NEWMENU }, { "-", 0 },                         /* ধাপ ৩৩গ: পাশে খোলে (ctx_new) */
    { "Add icon...", CX_ADDICON }, { "Change wallpaper...", CX_WALLPAPER }, { "Settings...", CX_SETTINGS },
    { "-", 0 }, { "Show hidden icons", CX_SHOWHIDDEN }, { "Refresh", CX_REFRESH }, { "About rozOS", CX_ABOUT },
    { "Select all", CX_SELALL }                                     /* ধাপ ৩৮ঘ */
};
static const struct ctxitem ctx_startapp[] = { { "Open", CX_APPOPEN }, { "Run as administrator", CX_APPADMIN } };
static const struct ctxitem ctx_builtin[] = { { "Open", CX_OPEN } };
static const struct ctxitem ctx_app[] = { { "Open", CX_OPEN }, { "Remove from desktop", CX_REMOVE } };
/* ধাপ ২৮ক: নিজের ফাইল/ফোল্ডারে Cut, Copy, Paste (ফোল্ডারের ভেতরে), Rename... */
static const struct ctxitem ctx_file[] = { { "Open", CX_OPEN }, { "Open with...", CX_OPENWITH },   /* ৩৮ঞ */
                                           { "Show in Files", CX_SHOWFILES }, { "-", 0 },
                                           { "Cut", CX_CUT }, { "Copy", CX_COPY }, { "-", 0 },
                                           { "Rename...", CX_RENAME }, { "Delete...", CX_DELETE },
                                           { "-", 0 }, { "Properties", CX_PROPS } };          /* ৩৮ঘ */
/* ধাপ ১৯ছ: ফোল্ডার আর লক করা ফোল্ডার; সবশেষে Hide/Unhide যোগ হয় (ctx_show) */
static const struct ctxitem ctx_dir[] = { { "Open", CX_OPEN }, { "Show in Files", CX_SHOWFILES }, { "-", 0 },
                                          { "Cut", CX_CUT }, { "Copy", CX_COPY }, { "Paste into folder", CX_PASTE_IN },
                                          { "-", 0 }, { "Rename...", CX_RENAME },
                                          { "Lock...", CX_LOCK }, { "Delete...", CX_DELETE },
                                          { "-", 0 }, { "Properties", CX_PROPS } };           /* ৩৮ঘ */
/* ধাপ ২৪ক: তালা দেওয়া ফোল্ডারেও Delete... — deldlg বলে দেয় যে আগে Unlock করতে হবে */
static const struct ctxitem ctx_locked[] = { { "Unlock...", CX_UNLOCK }, { "Show in Files", CX_SHOWFILES }, { "-", 0 },
                                             { "Copy", CX_COPY }, { "-", 0 },   /* ২৮ক: তালা থাকলে সরানো নয়, কপি চলে */
                                             { "Delete...", CX_DELETE }, { "-", 0 },
                                             { "Properties", CX_PROPS } };                    /* ৩৮ঘ */
static struct ctxitem ctx_dyn[20];
/* ধাপ ৩৩গ: "New" — ডানে খোলা ছোট মেনু (rozword থাকলে তার দলিলও) */
static const struct ctxitem ctx_new[] = {
    { "Folder", CX_NEWFOLDER }, { "-", 0 }, { "Text document (.txt)", CX_NEWTEXT },
    { "C source file (.c)", CX_NEWC }, { "C++ source file (.cpp)", CX_NEWCPP },
    { "Web page (.html)", CX_NEWHTML }, { "rozword document (.rwd)", CX_NEWRWD }
};
static int nsub_open, nsub_x, nsub_y, nsub_h, nsub_n, nsub_hover = -1;
/* ধাপ ৩৬ঙ: Windows 11-ধাঁচের মেনু (rozglyph) — চওড়া লেখা অনুযায়ী, পেছনে Acrylic, চারপাশে ছায়া */
static int nsub_w = 250, ctx_w = 230;
static gfx_surface *ctx_acr, *nsub_acr;
#define NSUB_W nsub_w
#define CLIP_FILE "/tmp/.rozfiles-clip"          /* ধাপ ২৮ক: Files-এর সাথে ভাগ করা clipboard */
#define CTX_W ctx_w
static const struct ctxitem *ctx_items;
static int ctx_n, ctx_open, ctx_x, ctx_y, ctx_h, ctx_hover = -1, ctx_icon = -1;
/* ধাপ ২৮ক: মেনু যে ক্লিকে খুলল, তার বোতাম ছাড়া কোনো আইটেম চালাবে না — নিচের দিকের আইকনে
 * মেনু ওপরে সরে কার্সরের নিচে আসে, আগে তখন ছাড়ার মুহূর্তেই (যেমন) Delete... চালু হয়ে যেত */
static int ctx_skip_up, ctx_px, ctx_py;

static int ctx_row_y(int r)
{
    int i, y = ctx_y + UG_MENU_PAD;
    for (i = 0; i < r; i++) y += ctx_items[i].label[0] == '-' ? UG_MENU_SEP : UG_MENU_ROW;
    return y;
}

/* ৩৬ঙ: মেনুর জায়গা + বাইরের ছায়া */
static void menu_damage(int x, int y, int w, int h)
{
    damage(x - UG_MENU_SHADOW, y - UG_MENU_SHADOW, w + 2 * UG_MENU_SHADOW, h + 2 * UG_MENU_SHADOW + 4);
}

static void nsub_close(void);

static void ctx_close(void)
{
    if (ctx_open) menu_damage(ctx_x, ctx_y, CTX_W, ctx_h);
    ctx_open = 0;
    nsub_close();
    if (ctx_acr) { gfx_surface_free(ctx_acr); ctx_acr = NULL; }
}

static void ctx_show(int x, int y, int icon)
{
    ctx_close();
    ctx_icon = icon;
    if (icon == CTX_START) { ctx_items = ctx_startapp; ctx_n = 2; }
    else if (icon < 0) {
        int i, k = 0;
        struct stat cst;
        int have_clip = stat(CLIP_FILE, &cst) == 0;
        for (i = 0; i < (int)(sizeof(ctx_desktop) / sizeof(ctx_desktop[0])); i++) {
            ctx_dyn[k] = ctx_desktop[i];
            if (ctx_dyn[k].id == CX_SHOWHIDDEN && desk_show_hidden) ctx_dyn[k].label = "Hide hidden icons";
            k++;
            /* ২৮ক: কিছু কপি করা থাকলে; ৩৩ঝ বাগ-ফিক্স: ৩৩গ-এ "New folder" সাবমেনুতে গেল বলে Paste আর
             * আসত না — এখন "New ▸"-এর পরে */
            if ((ctx_desktop[i].id == CX_NEWFOLDER || ctx_desktop[i].id == CX_NEWMENU) && have_clip) {
                ctx_dyn[k].label = "Paste";
                ctx_dyn[k++].id = CX_PASTE;
            }
        }
        ctx_n = k;
        ctx_items = ctx_dyn;
    }
    else if (icon < NICONS) { ctx_items = ctx_builtin; ctx_n = 1; }
    else {                                       /* ধাপ ১৯ছ: নিজের আইকন — ধরন অনুযায়ী, শেষে Hide/Unhide */
        const struct uicon *u = &uicons[icon - NICONS];
        const struct ctxitem *src = u->kind == UK_APP ? ctx_app : u->kind == UK_DIR ? ctx_dir :
                                    u->kind == UK_LOCKED ? ctx_locked : ctx_file;
        int n = u->kind == UK_APP ? 2 : u->kind == UK_DIR ? 12 : u->kind == UK_LOCKED ? 8 : 11;   /* ২৪ক Delete, ২৮ক Cut/Copy/..., ৩৮ঘ Properties, ৩৮ঞ Open with */
        memcpy(ctx_dyn, src, sizeof(ctx_dyn[0]) * (size_t)n);
        if (src[n - 1].label[0] != '-') { ctx_dyn[n].label = "-"; ctx_dyn[n++].id = 0; }
        ctx_dyn[n].label = u->hidden ? "Unhide" : "Hide";
        ctx_dyn[n++].id = CX_HIDE;
        ctx_items = ctx_dyn;
        ctx_n = n;
    }
    ctx_open = 1;
    ctx_hover = -1;
    ctx_skip_up = 1;
    ctx_px = x;
    ctx_py = y;
    {                                            /* ৩৬ঙ: চওড়া = সবচেয়ে লম্বা লেখা */
        int i, mw = 220;
        for (i = 0; i < ctx_n; i++)
            if (ctx_items[i].label[0] != '-') {
                int w2 = ug_menu_width(ctx_items[i].label, NULL, ctx_items[i].id == CX_NEWMENU) + 2 * UG_MENU_PAD;
                if (w2 > mw) mw = w2;
            }
        ctx_w = mw;
    }
    ctx_y = 0;
    ctx_h = ctx_row_y(ctx_n) - ctx_y + UG_MENU_PAD;
    ctx_x = x + CTX_W > W ? W - CTX_W : x;
    ctx_y = y + ctx_h > H - TASK_H ? H - TASK_H - ctx_h : y;
    if (ctx_acr) { gfx_surface_free(ctx_acr); ctx_acr = NULL; }   /* প্রথম পুরো আঁকায় নতুন (draw_ctx) */
    menu_damage(ctx_x, ctx_y, CTX_W, ctx_h);
}

/* ধাপ ৩৬ঙ: Windows 11-ধাঁচ — গোল কোণ, Acrylic পটভূমি, ছায়া, প্রতি সারিতে আইকন; "New" ডানে › (৩৩গ) */
/* Acrylic তৈরি শুধু যখন এই আঁকায় মেনুর পুরো জায়গা নতুন করে আঁকা (clip-এর ভেতরে) — তখন S-এ মেনুর নিচের
 * ছবি আছে, কার্সর বা আগের মেনু নয় */
static int clip_covers(int x, int y, int w, int h)
{
    return S->clip_x <= x && S->clip_y <= y && S->clip_x + S->clip_w >= x + w && S->clip_y + S->clip_h >= y + h;
}

static void draw_ctx(void)
{
    int i;
    if (!ctx_open) return;
    if (!ctx_acr && clip_covers(ctx_x, ctx_y, CTX_W, ctx_h)) ctx_acr = ug_menu_acrylic(S, ctx_x, ctx_y, CTX_W, ctx_h);
    ug_menu_frame(S, ctx_x, ctx_y, CTX_W, ctx_h, ctx_acr);
    for (i = 0; i < ctx_n; i++) {
        int y = ctx_row_y(i);
        if (ctx_items[i].label[0] == '-') ug_menu_sep(S, ctx_x + UG_MENU_PAD, y, CTX_W - 2 * UG_MENU_PAD);
        else ug_menu_row(S, ctx_x + UG_MENU_PAD, y, CTX_W - 2 * UG_MENU_PAD, ctx_items[i].label, NULL,
                         i == ctx_hover || (ctx_items[i].id == CX_NEWMENU && nsub_open), 0, ctx_items[i].id == CX_NEWMENU, -2);
    }
    if (nsub_open) {
        int k, yy = nsub_y + UG_MENU_PAD;
        if (!nsub_acr && clip_covers(nsub_x, nsub_y, NSUB_W, nsub_h)) nsub_acr = ug_menu_acrylic(S, nsub_x, nsub_y, NSUB_W, nsub_h);
        ug_menu_frame(S, nsub_x, nsub_y, NSUB_W, nsub_h, nsub_acr);
        for (k = 0; k < nsub_n; k++) {
            if (ctx_new[k].label[0] == '-') { ug_menu_sep(S, nsub_x + UG_MENU_PAD, yy, NSUB_W - 2 * UG_MENU_PAD); yy += UG_MENU_SEP; continue; }
            ug_menu_row(S, nsub_x + UG_MENU_PAD, yy, NSUB_W - 2 * UG_MENU_PAD, ctx_new[k].label, NULL, k == nsub_hover, 0, 0, -2);
            yy += UG_MENU_ROW;
        }
    }
}

static void nsub_show(int row)
{
    int k, hh = 2 * UG_MENU_PAD, mw = 220;
    nsub_n = (int)(sizeof(ctx_new) / sizeof(ctx_new[0]));
    if (access("/usr/bin/rozword", X_OK) != 0) nsub_n--;       /* rozword বসানো না থাকলে .rwd নয় */
    for (k = 0; k < nsub_n; k++) {
        hh += ctx_new[k].label[0] == '-' ? UG_MENU_SEP : UG_MENU_ROW;
        if (ctx_new[k].label[0] != '-') {
            int w2 = ug_menu_width(ctx_new[k].label, NULL, 0) + 2 * UG_MENU_PAD;
            if (w2 > mw) mw = w2;
        }
    }
    if (nsub_open) return;                       /* ৩৬ঙ: আগেই খোলা — Acrylic আবার নয় */
    nsub_w = mw;
    nsub_h = hh;
    nsub_x = ctx_x + CTX_W - 2;
    if (nsub_x + NSUB_W > W) nsub_x = ctx_x - NSUB_W + 2;
    nsub_y = ctx_row_y(row) - UG_MENU_PAD;
    if (nsub_y + nsub_h > H - TASK_H) nsub_y = H - TASK_H - nsub_h;
    if (nsub_acr) { gfx_surface_free(nsub_acr); nsub_acr = NULL; }
    nsub_open = 1;
    nsub_hover = -1;
    menu_damage(nsub_x, nsub_y, NSUB_W, nsub_h);
}

static void nsub_close(void)
{
    if (nsub_open) menu_damage(nsub_x, nsub_y, NSUB_W, nsub_h);
    nsub_open = 0;
    if (nsub_acr) { gfx_surface_free(nsub_acr); nsub_acr = NULL; }
}

/* নতুন নাম যা আগে নেই: "New text file.txt", "New text file 2.txt" ... */
static void unique_name(char *out, size_t size, const char *base, const char *ext)
{
    int n;
    struct stat st;
    for (n = 1; n < 1000; n++) {
        if (n == 1) snprintf(out, size, "%s/%s%s", DESKTOP_DIR, base, ext);
        else snprintf(out, size, "%s/%s %d%s", DESKTOP_DIR, base, n, ext);
        if (stat(out, &st) < 0) return;
    }
}

static void load_config(void);

/* ধাপ ৩৮ঘ: একাধিক বাছা থাকলে Open/Cut/Copy/Delete/Properties সবগুলোতে — হয়ে গেলে 1 */
static int ctx_do_multi(int id)
{
    static char cmd[16384];
    int idx[MAXUSER], n, i;
    size_t L;
    if (id != CX_OPEN && id != CX_CUT && id != CX_COPY && id != CX_DELETE && id != CX_PROPS) return 0;
    if (marked_count() < 2 || !icon_marked(ctx_icon)) return 0;
    if (id == CX_OPEN) {
        for (i = 0; i < nicons_total(); i++) if (icon_marked(i)) launch_icon(i);
        return 1;
    }
    n = marked_files(idx, MAXUSER);
    if (n == 0) return 1;
    if (id == CX_CUT || id == CX_COPY) {
        FILE *f = roz_private(CLIP_FILE);
        if (f) {
            fprintf(f, "%s\n", id == CX_CUT ? "cut" : "copy");
            for (i = 0; i < n; i++)
                if (!(id == CX_CUT && uicons[idx[i] - NICONS].kind == UK_LOCKED)) fprintf(f, "%s\n", uicons[idx[i] - NICONS].path);
            fclose(f);
        }
        return 1;
    }
    L = (size_t)snprintf(cmd, sizeof(cmd), "%s", id == CX_DELETE ? "deldlg" : "propdlg");
    for (i = 0; i < n && L + 220 < sizeof(cmd); i++)
        L += (size_t)snprintf(cmd + L, sizeof(cmd) - L, " '%s'", uicons[idx[i] - NICONS].path);
    spawn(cmd);
    return 1;
}

static void ctx_do(int id)
{
    char path[240], cmd[480];
    int ic = ctx_icon;
    roz_home_dir("Desktop");
    if (ctx_do_multi(id)) {                      /* ধাপ ৩৮ঘ */
        if (load_user_icons()) damage_icons();
        return;
    }
    switch (id) {
    case CX_APPOPEN:                             /* ধাপ ৪২ধ */
        app_start(ctx_app_i);
        break;
    case CX_APPADMIN:
        app_start_admin(ctx_app_i);
        break;
    case CX_PROPS:                               /* ধাপ ৩৮ঘ: Properties-এর জানালা */
        if (ic >= NICONS) {
            snprintf(cmd, sizeof(cmd), "propdlg '%s'", uicons[ic - NICONS].path);
            spawn(cmd);
        }
        break;
    case CX_SELALL: {                            /* ধাপ ৩৮ঘ */
        int i;
        for (i = 0; i < nicons_total(); i++) icon_mk[i] = 1;
        damage_icons();
        break;
    }
    case CX_NEWTEXT: {
        int fd;
        unique_name(path, sizeof(path), "New text file", ".txt");
        fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd >= 0) close(fd);
        snprintf(cmd, sizeof(cmd), "notepad '%s'", path);   /* ধাপ ২৮ঘ: আগে Code */
        spawn(cmd);
        break;
    }
    case CX_NEWFOLDER:
        unique_name(path, sizeof(path), "New folder", "");
        mkdir(path, 0755);
        break;
    case CX_NEWC:                                /* ধাপ ৩৩গ: New ▸ C / C++ / ওয়েব পাতা → Code-এ */
    case CX_NEWCPP:
    case CX_NEWHTML: {
        int fd;
        unique_name(path, sizeof(path), id == CX_NEWHTML ? "New page" : "New program",
                    id == CX_NEWC ? ".c" : id == CX_NEWCPP ? ".cpp" : ".html");
        fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd >= 0) {
            const char *t = id == CX_NEWC ? "#include <stdio.h>\n\nint main(void)\n{\n    printf(\"Hello, rozOS!\\n\");\n    return 0;\n}\n" :
                            id == CX_NEWCPP ? "#include <iostream>\n\nint main()\n{\n    std::cout << \"Hello, rozOS!\" << std::endl;\n    return 0;\n}\n" :
                            "<!DOCTYPE html>\n<html>\n<head>\n<meta charset=\"utf-8\">\n<title>New page</title>\n</head>\n<body>\n<h1>Hello, rozOS!</h1>\n</body>\n</html>\n";
            if (write(fd, t, strlen(t)) < 0) { }
            close(fd);
        }
        snprintf(cmd, sizeof(cmd), "code '%s'", path);
        spawn(cmd);
        break;
    }
    case CX_NEWRWD:                              /* rozword নিজে নতুন দলিল বানায় (নাম না থাকলে) */
        unique_name(path, sizeof(path), "New document", ".rwd");
        snprintf(cmd, sizeof(cmd), "rozword '%s'", path);
        spawn(cmd);
        break;
    case CX_ADDICON: spawn("settings icons"); break;
    case CX_WALLPAPER: spawn("settings wallpaper"); break;
    case CX_SETTINGS: spawn("settings"); break;
    case CX_REFRESH: desk_sig = 0; load_config(); damage(0, 0, W, H); break;
    case CX_OPEN: if (ic >= 0) launch_icon(ic); break;
    case CX_REMOVE:
        if (ic >= NICONS && uicons[ic - NICONS].kind == UK_APP) unlink(uicons[ic - NICONS].path);
        break;
    case CX_SHOWFILES: snprintf(cmd, sizeof(cmd), "files '%s'", DESKTOP_DIR); spawn(cmd); break;
    case CX_OPENWITH:                            /* ধাপ ৩৮ঞ: কোন প্রোগ্রামে খুলবে — Files-এর জানালা */
        if (ic >= NICONS) { snprintf(cmd, sizeof(cmd), "files --openwith '%s'", uicons[ic - NICONS].path); spawn(cmd); }
        break;
    case CX_LOCK:                                /* ধাপ ১৯ছ */
    case CX_UNLOCK:
        if (ic >= NICONS) {
            snprintf(cmd, sizeof(cmd), "lockdlg %s '%s'%s", id == CX_LOCK ? "lock" : "unlock",
                     uicons[ic - NICONS].path, id == CX_LOCK ? "" : " -o");
            spawn(cmd);
        }
        break;
    case CX_HIDE:
        if (ic >= NICONS) rozhide_set(uicons[ic - NICONS].path, !uicons[ic - NICONS].hidden);
        break;
    case CX_SHOWHIDDEN: desk_show_hidden = !desk_show_hidden; break;
    case CX_ABOUT: spawn("about"); break;
    case CX_CUT:                                 /* ধাপ ২৮ক: ভাগ করা clipboard-এ লেখা */
    case CX_COPY:
        if (ic >= NICONS && uicons[ic - NICONS].kind != UK_APP) {
            FILE *f = roz_private(CLIP_FILE);
            if (f) {
                fprintf(f, "%s\n%s\n", id == CX_CUT ? "cut" : "copy", uicons[ic - NICONS].path);
                fclose(f);
            }
        }
        break;
    case CX_PASTE:
        snprintf(cmd, sizeof(cmd), "files --paste '%s'", DESKTOP_DIR);
        spawn(cmd);
        break;
    case CX_PASTE_IN:
        if (ic >= NICONS && uicons[ic - NICONS].kind == UK_DIR) {
            snprintf(cmd, sizeof(cmd), "files --paste '%s'", uicons[ic - NICONS].path);
            spawn(cmd);
        }
        break;
    case CX_RENAME:
        if (ic >= NICONS && uicons[ic - NICONS].kind != UK_APP && uicons[ic - NICONS].kind != UK_LOCKED) {
            snprintf(cmd, sizeof(cmd), "files --rename '%s'", uicons[ic - NICONS].path);
            spawn(cmd);
        }
        break;
    case CX_DELETE:                              /* ধাপ ২৪ক: "Are you sure?" তারপর মোছা */
        if (ic >= NICONS && uicons[ic - NICONS].kind != UK_APP) {
            snprintf(cmd, sizeof(cmd), "deldlg '%s'", uicons[ic - NICONS].path);
            spawn(cmd);
        }
        break;
    }
    if (load_user_icons()) damage_icons();
}

/* 1 = মেনুর ব্যাপার ছিল (ঘটনা শেষ) */
static int ctx_mouse(int type, int x, int y)
{
    int in, r = -1, i;
    if (!ctx_open) return 0;
    if (nsub_open && x >= nsub_x && x < nsub_x + NSUB_W && y >= nsub_y && y < nsub_y + nsub_h) {   /* ধাপ ৩৩গ */
        int k, yy = nsub_y + UG_MENU_PAD, sr = -1;
        for (k = 0; k < nsub_n; k++) {
            if (ctx_new[k].label[0] == '-') { yy += UG_MENU_SEP; continue; }
            if (y >= yy && y < yy + UG_MENU_ROW) sr = k;
            yy += UG_MENU_ROW;
        }
        if (sr != nsub_hover) { nsub_hover = sr; damage(nsub_x, nsub_y, NSUB_W, nsub_h); }
        if (type == GFX_EV_MOUSE_DOWN) ctx_skip_up = 0;
        if (type == GFX_EV_MOUSE_UP && sr >= 0 && !ctx_skip_up) {
            int id = ctx_new[sr].id;
            ctx_close();
            ctx_do(id);
        }
        return 1;
    }
    in = x >= ctx_x && x < ctx_x + CTX_W && y >= ctx_y && y < ctx_y + ctx_h;
    if (in)
        for (i = 0; i < ctx_n; i++)
            if (ctx_items[i].label[0] != '-' && y >= ctx_row_y(i) && y < ctx_row_y(i) + UG_MENU_ROW) r = i;
    if (r != ctx_hover) {
        ctx_hover = r;
        damage(ctx_x, ctx_y, CTX_W, ctx_h);
        if (r >= 0 && ctx_items[r].id == CX_NEWMENU) nsub_show(r);          /* ধাপ ৩৩গ: New ▸ খোলা */
        else if (r >= 0) nsub_close();
    }
    if (type == GFX_EV_MOUSE_DOWN && !in) { ctx_close(); return 0; }    /* বাইরে ক্লিক: বন্ধ, ক্লিক চলবে */
    if (ctx_skip_up && (abs(x - ctx_px) > 4 || abs(y - ctx_py) > 4)) ctx_skip_up = 0;   /* ২৮ক: সরেছে = বাছাই */
    if (type == GFX_EV_MOUSE_DOWN) ctx_skip_up = 0;
    if (type == GFX_EV_MOUSE_UP && ctx_skip_up) {                     /* ২৮ক: খোলার ক্লিকেরই ছাড়া */
        ctx_skip_up = 0;
        return 1;
    }
    if (type == GFX_EV_MOUSE_UP && in && r >= 0) {
        int id = ctx_items[r].id;
        if (id == CX_NEWMENU) { if (!nsub_open) nsub_show(r); return 1; }
        ctx_close();
        ctx_do(id);
    }
    return in;
}

/* ---------- আঁকা ---------- */

/* ধাপ ২৭ক-২: শিরোনামের আইকন — নিচে সংজ্ঞা */
static void win_icon(struct client *cl, const char *t, const char **img, char *kind);

/* ধাপ ৩২ঘ: Modern — নরম ছায়া (শুধু ধারের সরু রেখাগুলো, ভেতরটা জানালা ঢাকবে), গোল কোণ, সমতল ফিতা */
/* ধাপ ৩৩গ: গোল কোণের আয়তক্ষেত্র থেকে দূরত্ব ধরে প্রতিটা পিক্সেলের ছায়া — কোণে দুই দিকের রেখা
 * আর একসাথে মেশে না (আগে মিশে কোণে গাঢ় দাগ হতো), Windows 11-এর মতো মসৃণ ঝাপসা */
static unsigned char shadow_lut[(SHADOW + 1) * 16];

static void draw_shadow(int x, int y, int w, int h)
{
    const int R = 8, oy = 2;                      /* জানালার কোণের ব্যাসার্ধ, ছায়া একটু নিচে */
    int px, py;
    if (!shadow_lut[0]) {
        int i;
        for (i = 0; i < (int)sizeof(shadow_lut); i++) {
            double t = 1.0 - (double)i / (SHADOW * 16.0);
            shadow_lut[i] = (unsigned char)(t <= 0 ? 1 : 1 + 54 * t * t);
        }
    }
    for (py = y + oy - SHADOW; py < y + oy + h + SHADOW; py++) {
        int inside_row = py >= y + oy + R && py < y + oy + h - R;
        for (px = x - SHADOW; px < x + w + SHADOW; px++) {
            double dx, dy, d;
            int k;
            if (px >= x && px < x + w && py >= y && py < y + h) { px = x + w - 1; continue; }   /* জানালা ঢাকবে */
            if (inside_row) {
                d = px < x ? x - px : px - (x + w - 1);
            } else {
                double cx = px < x + R ? x + R : px > x + w - 1 - R ? x + w - 1 - R : px;
                double cy = py < y + oy + R ? y + oy + R : y + oy + h - 1 - R;
                dx = px - cx; dy = py - cy;
                d = sqrt(dx * dx + dy * dy) - R;
                if (px >= x + R && px <= x + w - 1 - R) d = py < y + oy ? (y + oy) - py : py - (y + oy + h - 1);
            }
            if (d <= 0) continue;
            k = (int)(d * 16);
            if (k >= (int)sizeof(shadow_lut)) continue;
            gfx_blend_pixel(S, px, py, GFX_RGBA(0, 0, 0, shadow_lut[k] - 1));
        }
    }
}

/* ধাপ ৩২চ: Mica — ওয়ালপেপারের খুব ঝাপসা, থিমের রঙে মেশানো কপি (Win11-এর মতো সক্রিয় জানালার ফিতা,
 * Start আর taskbar-এর পেছনে)। ওয়ালপেপার বদলালে একবারই বানানো (৩২×৩২ খোপের গড় → bilinear বড়)। */

static void build_mica(void)
{
    int bw, bh, bx, by, x, y;
    uint32_t *avg;
    gfx_surface_free(mica);
    mica = NULL;
    if (!modern() || !wallpaper) return;
    bw = W / 32 + 2; bh = H / 32 + 2;
    avg = (uint32_t *)calloc((size_t)bw * bh, sizeof(uint32_t));
    mica = gfx_surface_new(W, H);
    if (!avg || !mica) { free(avg); gfx_surface_free(mica); mica = NULL; return; }
    for (by = 0; by < bh; by++)
        for (bx = 0; bx < bw; bx++) {
            unsigned long r = 0, g = 0, b = 0, n = 0;
            int x0 = bx * 32 - 16, y0 = by * 32 - 16, xx, yy;
            for (yy = y0; yy < y0 + 32; yy += 2)
                for (xx = x0; xx < x0 + 32; xx += 2) {
                    uint32_t c;
                    if (xx < 0 || yy < 0 || xx >= W || yy >= H) continue;
                    c = wallpaper->px[yy * wallpaper->stride + xx];
                    r += GFX_R(c); g += GFX_G(c); b += GFX_B(c); n++;
                }
            if (!n) n = 1;
            avg[by * bw + bx] = GFX_RGB(r / n, g / n, b / n);
        }
    for (y = 0; y < H; y++) {
        int fy = (y + 16) % 32, cy = (y + 16) / 32;
        for (x = 0; x < W; x++) {
            int fx = (x + 16) % 32, cx = (x + 16) / 32, k;
            uint32_t c00 = avg[cy * bw + cx], c10 = avg[cy * bw + cx + 1];
            uint32_t c01 = avg[(cy + 1) * bw + cx], c11 = avg[(cy + 1) * bw + cx + 1];
            int ch[3];
            for (k = 0; k < 3; k++) {
                int sh = 16 - 8 * k;
                int a = (int)((c00 >> sh) & 255) * (32 - fx) + (int)((c10 >> sh) & 255) * fx;
                int b2 = (int)((c01 >> sh) & 255) * (32 - fx) + (int)((c11 >> sh) & 255) * fx;
                int v = (a * (32 - fy) + b2 * fy) / 1024;
                int t = (int)((T->title_a1 >> sh) & 255);
                ch[k] = (v * 30 + t * 70) / 100;              /* ৩০% ছবি, ৭০% থিমের রং */
            }
            mica->px[y * mica->stride + x] = GFX_RGB(ch[0], ch[1], ch[2]);
        }
    }
    free(avg);
}

/* গোল কোণের আয়তক্ষেত্রে src-এর একই জায়গার পিক্সেল (সারি ধরে, কোণে ভেতরে সরে) */
static void blit_round(const gfx_surface *src, int x, int y, int w, int h, int r)
{
    int row;
    for (row = 0; row < h; row++) {
        int in = 0, d = row < r ? r - row : row >= h - r ? row - (h - r - 1) : 0;
        if (d > 0) { int q = 0; while ((q + 1) * (q + 1) <= r * r - (d - 1) * (d - 1)) q++; in = r - q; }
        if (w - 2 * in > 0) gfx_blit(S, x + in, y + row, src, x + in, y + row, w - 2 * in, 1);
    }
}

#define ANIM_MS 170
/* খোলার/ফেরার animation: ছোট (৯০%) থেকে পুরো মাপে, কোণ গোল, ছায়া/বোতাম পরে */
static int draw_window_anim(int idx)
{
    struct window *w = &wins[idx];
    long t = now_ms() - w->anim_t0;
    int ox, oy, ow, oh, dx, dy, dw, dh, num;
    gfx_surface src;
    if (!w->anim_t0 || t >= ANIM_MS || t < 0) { w->anim_t0 = 0; return 0; }
    num = 900 + (int)(100 * (1000 - (1000 - t * 1000 / ANIM_MS) * (1000 - t * 1000 / ANIM_MS) / 1000) / 1000);
    outer_rect(w, &ox, &oy, &ow, &oh);
    dw = ow * num / 1000; dh = oh * num / 1000;
    dx = ox + (ow - dw) / 2; dy = oy + (oh - dh) / 2;
    gfx_fill_round_rect(S, dx, dy, dw, dh, 8, T->title_a1);
    src.w = w->w; src.h = w->h; src.stride = w->bw; src.px = w->px;
    src.clip_x = src.clip_y = 0; src.clip_w = w->w; src.clip_h = w->h; src.owns_pixels = 0;
    gfx_blit_scaled(S, dx + (w->x - ox) * num / 1000, dy + (w->y - oy) * num / 1000,
                    w->w * num / 1000, w->h * num / 1000, &src);
    gfx_round_rect(S, dx, dy, dw, dh, 8, T->light);
    return 1;
}

/* animation চলছে এমন জানালা ১৫ ms পরপর আবার আঁকা; ফেরত 1 = কোনো animation চলছে */
static int anim_tick(void)
{
    static long last;
    int i, any = 0;
    long t = now_ms();
    for (i = 0; i < MAXWIN; i++) {
        if (!wins[i].used || !wins[i].anim_t0) continue;
        any = 1;
        if (t - last >= 15 || t - wins[i].anim_t0 >= ANIM_MS) damage_window(&wins[i]);
        if (t - wins[i].anim_t0 >= ANIM_MS + 30) wins[i].anim_t0 = 0;   /* শেষ ফ্রেম আঁকার পরে */
    }
    if (any && t - last >= 15) last = t;
    return any;
}

static void draw_window_modern(int idx)
{
    struct window *w = &wins[idx];
    int ox, oy, ow, oh, active = idx == focus, b, r = w->maximized ? 0 : (T->radius > 2 ? T->radius + 2 : 6);
    uint32_t bar = active ? T->title_a1 : T->title_i1;
    gfx_surface src;
    if (draw_window_anim(idx)) return;           /* ধাপ ৩২চ */
    outer_rect(w, &ox, &oy, &ow, &oh);
    if (!w->maximized) draw_shadow(ox, oy, ow, oh);
    if (active && mica) {                        /* ধাপ ৩২চ: Mica — সক্রিয় জানালার ফিতা/ধারে ওয়ালপেপারের আভা */
        if (r) blit_round(mica, ox, oy, ow, oh, r); else gfx_blit(S, ox, oy, mica, ox, oy, ow, oh);
    } else if (r) gfx_fill_round_rect(S, ox, oy, ow, oh, r, bar); else gfx_fill_rect(S, ox, oy, ow, oh, bar);
    {
        const char *img;
        char kind;
        win_icon(w->cl, w->title, &img, &kind);
        if (!w->ctitle) ui_draw_icon(S, w->x + 6, w->y - TITLE_H + (TITLE_H - 2 - 16) / 2, 16, img, kind);
    }
    if (!w->ctitle) {                            /* ধাপ ৩৮ঞ: অ্যাপ-আঁকা ফিতায় rozwm-এর লেখা/বোতাম নয় */
        char t[64];
        int maxc = (w->w - 30 - 3 * 34 - 8) / 8;
        if (maxc < 0) maxc = 0;
        snprintf(t, sizeof(t), "%.*s", maxc > 63 ? 63 : maxc, w->title);
        gfx_text(S, NULL, w->x + 30, w->y - TITLE_H + (TITLE_H - 2 - 16) / 2, t, active ? T->text : T->text_dim);
    }
    for (b = 0; b < 3 && !w->ctitle; b++) {
        int bx, by, bw, bh, hover;
        title_button_rect(w, b, &bx, &by, &bw, &bh);
        hover = mx >= bx && mx < bx + bw && my >= by && my < by + bh;
        if (hover) gfx_fill_rect(S, bx, by, bw, bh, b == 0 ? T->close_hover : ((mbuttons & 1) ? T->face_down : T->face_hover));
        ui_icon(S, bx + (bw - 16) / 2, by + (bh - 16) / 2, b == 0 ? 'x' : b == 1 ? (w->maximized ? 'r' : 'o') : '_',
                hover && b == 0 ? GFX_WHITE : (active ? T->text : T->text_dim));
    }
    src.w = w->w; src.h = w->h; src.stride = w->bw; src.px = w->px;
    src.clip_x = src.clip_y = 0; src.clip_w = w->w; src.clip_h = w->h; src.owns_pixels = 0;
    gfx_blit(S, w->x, w->y, &src, 0, 0, w->w, w->h);
    if (r) gfx_round_rect(S, ox, oy, ow, oh, r, active ? T->light : T->line);
    else gfx_rect(S, ox, oy, ow, oh, T->line);
}

static void draw_window(int idx)
{
    struct window *w = &wins[idx];
    int ox, oy, ow, oh, active = idx == focus, b;
    gfx_surface src;
    if (modern()) { draw_window_modern(idx); return; }   /* ধাপ ৩২ঘ */
    outer_rect(w, &ox, &oy, &ow, &oh);
    /* ফ্রেম: বাইরের 3D ধার + মুখ */
    ui_panel(S, ox, oy, ow, oh, T->face, 1);
    /* শিরোনাম-ফিতা */
    if (!w->ctitle) gfx_gradient_v(S, w->x, w->y - TITLE_H, w->w, TITLE_H - 2,
                   active ? T->title_a1 : T->title_i1, active ? T->title_a2 : T->title_i2);
    if (!w->ctitle) {                            /* ধাপ ২৭ক-২: প্রোগ্রামের নিজের আইকন (taskbar-এর মতো) */
        const char *img;
        char kind;
        win_icon(w->cl, w->title, &img, &kind);
        ui_draw_icon(S, w->x + 4, w->y - TITLE_H + (TITLE_H - 2 - 16) / 2, 16, img, kind);
    }
    if (!w->ctitle) {
        char t[64];
        int maxc = (w->w - 24 - 3 * 24 - 8) / 8;
        if (maxc < 0) maxc = 0;
        snprintf(t, sizeof(t), "%.*s", maxc > 63 ? 63 : maxc, w->title);
        gfx_text(S, NULL, w->x + 26, w->y - TITLE_H + (TITLE_H - 2 - 16) / 2, t, active ? GFX_WHITE : T->text_dim);
    }
    for (b = 0; b < 3 && !w->ctitle; b++) {
        int bx, by, bw, bh, hover;
        title_button_rect(w, b, &bx, &by, &bw, &bh);
        hover = mx >= bx && mx < bx + bw && my >= by && my < by + bh;
        if (b == 0 && hover) {
            gfx_fill_rect(S, bx, by, bw, bh, T->close_hover);
            ui_bevel(S, bx, by, bw, bh, !(mbuttons & 1));
        } else {
            ui_button(S, bx, by, bw, bh, NULL, hover ? ((mbuttons & 1) ? UI_DOWN : UI_HOVER) : UI_NORMAL);
        }
        ui_icon(S, bx + (bw - 16) / 2, by + (bh - 16) / 2, b == 0 ? 'x' : b == 1 ? (w->maximized ? 'r' : 'o') : '_', T->text);
    }
    /* ভেতরের অংশ: বসানো ধার, তারপর অ্যাপের পিক্সেল */
    ui_bevel(S, w->x - 2, w->y - 2, w->w + 4, w->h + 4, 0);
    src.w = w->w; src.h = w->h; src.stride = w->bw; src.px = w->px;
    src.clip_x = src.clip_y = 0; src.clip_w = w->w; src.clip_h = w->h; src.owns_pixels = 0;
    gfx_blit(S, w->x, w->y, &src, 0, 0, w->w, w->h);
    /* মাপ বদলানোর কোণ */
    if (!w->fixed && !w->maximized) {
        int k;
        for (k = 0; k < 3; k++) gfx_line(S, ox + ow - 3 - k * 4, oy + oh - 2, ox + ow - 2, oy + oh - 3 - k * 4, T->light);
    }
}

/* ---------- ধাপ ৩০ঘ: প্যানেলের ছোট তথ্য ("applet", যেমন আবহাওয়া) ----------
 * প্যাকেজ /tmp/.rozpanel/NAME ফাইলে লেখে (key=value সারি):
 *   icon=/usr/share/…/sun.png   (১৮×১৮ PNG, স্বচ্ছতা সহ; না থাকলে শুধু লেখা)
 *   text=31°C                   click=weather   (ক্লিকে চালানোর কমান্ড)
 *   osd=N বার্তা                (whisper ধাপ ঙ, Rozy: N বদলালে বার্তাটা পর্দায় ৪ সেকেন্ড — OSD)
 * ঘড়ির বাঁয়ে ডান থেকে বাঁয়ে (নামের ক্রমে) আঁকা; ১ ঘণ্টার বেশি পুরোনো ফাইল দেখানো হয় না (লেখক
 * বন্ধ/প্যাকেজ মুছে গেছে)। .pid/.tmp/. দিয়ে শুরু ফাইল বাদ। */
#define PANEL_DIR   "/tmp/.rozpanel"
#define MAX_APPLETS 6
struct applet {
    char name[32], icon[128], text[48], click[160];
    char osd[200];                             /* whisper ধাপ ঙ */
    gfx_surface *img;
    int x, w;                                  /* শেষবার কোথায় আঁকা (ক্লিকের জন্য) */
};
static struct applet applets[MAX_APPLETS];
static int napplets;
static char applet_sig[1200];                  /* আগেরবারের সব তথ্য — বদল ধরতে */
static int clock_x;                            /* ঘড়ির বাঁ ধার */

static int applet_cmp(const void *a, const void *b)
{
    return strcmp(((const struct applet *)a)->name, ((const struct applet *)b)->name);
}

/* ফেরত 1 = কিছু বদলেছে (প্যানেল আবার আঁকা) */
static int is_disabled_panel(const char *name);   /* ধাপ ৩৬ট (নিচে) */
static void set_osd(const char *t);               /* whisper ধাপ ঙ (নিচে) */

static int load_applets(void)
{
    struct applet nw[MAX_APPLETS];
    char sig[sizeof(applet_sig)];
    int n = 0, i;
    size_t sl = 0;
    time_t now = time(NULL);
    DIR *d = opendir(PANEL_DIR);
    struct dirent *e;
    memset(nw, 0, sizeof(nw));
    while (d && (e = readdir(d)) && n < MAX_APPLETS) {
        char path[300], line[256];
        struct stat st;
        FILE *f;
        size_t nl = strlen(e->d_name);
        if (e->d_name[0] == '.' || (nl > 4 && (!strcmp(e->d_name + nl - 4, ".pid") || !strcmp(e->d_name + nl - 4, ".tmp"))))
            continue;
        snprintf(path, sizeof(path), "%s/%s", PANEL_DIR, e->d_name);
        if (stat(path, &st) < 0 || !S_ISREG(st.st_mode) || now - st.st_mtime > 3600) continue;
        if (is_disabled_panel(e->d_name)) continue;   /* ধাপ ৩৬ট: Settings > Startup apps-এ বন্ধ */
        f = fopen(path, "r");
        if (!f) continue;
        snprintf(nw[n].name, sizeof(nw[n].name), "%s", e->d_name);
        while (fgets(line, sizeof(line), f)) {
            size_t l = strlen(line);
            while (l && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            if (!strncmp(line, "icon=", 5)) snprintf(nw[n].icon, sizeof(nw[n].icon), "%s", line + 5);
            else if (!strncmp(line, "text=", 5)) snprintf(nw[n].text, sizeof(nw[n].text), "%s", line + 5);
            else if (!strncmp(line, "click=", 6)) snprintf(nw[n].click, sizeof(nw[n].click), "%s", line + 6);
            else if (!strncmp(line, "osd=", 4)) snprintf(nw[n].osd, sizeof(nw[n].osd), "%s", line + 4);   /* ধাপ ঙ */
        }
        fclose(f);
        if (nw[n].text[0] || nw[n].icon[0]) n++;
    }
    if (d) closedir(d);
    qsort(nw, (size_t)n, sizeof(nw[0]), applet_cmp);
    sig[0] = '\0';
    for (i = 0; i < n; i++)
        sl += (size_t)snprintf(sig + sl, sl < sizeof(sig) ? sizeof(sig) - sl : 0, "%s|%s|%s|%s|%s\n",
                               nw[i].name, nw[i].icon, nw[i].text, nw[i].click, nw[i].osd);
    if (sl >= sizeof(sig)) sig[sizeof(sig) - 1] = '\0';
    if (!strcmp(sig, applet_sig) && n == napplets) return 0;
    for (i = 0; i < n; i++) {                  /* whisper ধাপ ঙ: নতুন osd= বার্তা (আগের ক্রমিক নম্বর থেকে আলাদা) */
        int j, seen = 0;
        char *msg;
        if (!nw[i].osd[0]) continue;
        for (j = 0; j < napplets; j++)
            if (!strcmp(applets[j].name, nw[i].name)) { seen = !strcmp(applets[j].osd, nw[i].osd); break; }
        if (j == napplets && applet_sig[0] == 0) seen = 1;   /* প্রথমবার পড়া: পুরোনো বার্তা নয় */
        msg = strchr(nw[i].osd, ' ');
        if (!seen && msg && msg[1]) set_osd(msg + 1);
    }
    for (i = 0; i < napplets; i++) if (applets[i].img) gfx_surface_free(applets[i].img);
    for (i = 0; i < n; i++) nw[i].img = nw[i].icon[0] ? gfx_load_image(nw[i].icon) : NULL;
    memcpy(applets, nw, sizeof(nw));
    napplets = n;
    snprintf(applet_sig, sizeof(applet_sig), "%s", sig);
    return 1;
}

/* ক্লিক কোনো applet-এ পড়লে তার কমান্ড চালু, 1 */
static int applet_click(int mx)
{
    int i;
    for (i = 0; i < napplets; i++) {
        if (applets[i].w > 0 && mx >= applets[i].x - 4 && mx < applets[i].x + applets[i].w + 4) {
            if (applets[i].click[0]) spawn(applets[i].click);
            return 1;
        }
    }
    return 0;
}

/* whisper ধাপ ঙ: Rozy-র push-to-talk — Win+V চাপা/ছাড়া = Rozy-কে SIGUSR1/SIGUSR2 (না চললে চালু করা) */
static void rozy_ptt(int down)
{
    FILE *f = fopen(PANEL_DIR "/rozy.pid", "r");
    int pid = 0;
    if (f) { if (fscanf(f, "%d", &pid) != 1) pid = 0; fclose(f); }
    if (pid > 0 && kill(pid, 0) == 0) { kill(pid, down ? SIGUSR1 : SIGUSR2); return; }
    if (down && access("/usr/bin/rozy", X_OK) == 0) {
        spawn("exec rozy");
        set_osd("Starting Rozy (voice commands) - press Win+V again in a moment");
    } else if (down) set_osd("Voice commands need the whisper package: rozpkg install whisper");
}

/* ধাপ ৩৬ষ: Rozy-র আইকন আর বার্তা সাথে সাথে (প্রতি সেকেন্ডের অপেক্ষা নয়) — ছোট ফাইলটা বদলালে 1 */
static int rozy_changed(void)
{
    static char last[400];
    char buf[400];
    size_t n = 0;
    FILE *f = fopen(PANEL_DIR "/rozy", "r");
    if (f) { n = fread(buf, 1, sizeof(buf) - 1, f); fclose(f); }
    buf[n] = 0;
    if (!strcmp(buf, last)) return 0;
    memcpy(last, buf, n + 1);
    return 1;
}

/* whisper ধাপ ঙ: Rozy-র কাজ (PANEL_DIR/.wmcmd-এ এক লাইনে একটা): close, screenshot, shutdown, restart */
static void request_close(int idx);
static void take_screenshot(int window_only);
static void wm_commands(void)
{
    char line[64];
    FILE *f = fopen(PANEL_DIR "/.wmcmd", "r");
    if (!f) return;
    unlink(PANEL_DIR "/.wmcmd");
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strcmp(line, "close")) {
            if (focus >= 0 && wins[focus].used && !wins[focus].minimized) request_close(focus);
        } else if (!strcmp(line, "screenshot")) take_screenshot(0);
        else if (!strcmp(line, "shutdown")) begin_exit('p');
        else if (!strcmp(line, "restart")) begin_exit('r');
    }
    fclose(f);
}

/* ধাপ ৩০ঘ: /usr/share/autostart আর $HOME/.config/autostart-এর .app ফাইলের run: — একবার করে চালু
 * (ডেস্কটপ শুরুতে আর পরে নতুন প্যাকেজ এলে)। প্রোগ্রাম নিজে নিশ্চিত করবে যেন দুটো না চলে। */
static char autostarted[32][64];
static int nautostarted;

/* ধাপ ৩৬ট: Settings > Startup apps-এ বন্ধ করা — $HOME/.config/autostart-disabled (প্রতি লাইনে একটা
 * .app-এর নাম)। বন্ধ = চালু হয় না, আর প্যানেলে তার applet দেখায় না (.app-এর "panel:" নাম, না থাকলে
 * .app ছাড়া ফাইলের নাম)। ঘড়ি আর তারিখ rozwm-এর নিজের — সবসময় থাকে। */
#define MAXDIS 32
static char dis_app[MAXDIS][64], dis_panel[MAXDIS][64];
static int ndis;
static time_t dis_mtime = -1;
static off_t dis_size = -1;

static int is_disabled_app(const char *app)
{
    int i;
    for (i = 0; i < ndis; i++) if (!strcmp(dis_app[i], app)) return 1;
    return 0;
}

static int is_disabled_panel(const char *name)
{
    int i;
    for (i = 0; i < ndis; i++) if (!strcmp(dis_panel[i], name)) return 1;
    return 0;
}

/* .app ফাইলের panel: (না থাকলে নাম থেকে) */
static void app_panel_name(const char *app, char *out, size_t n)
{
    static const char *const dirs[2] = { "/usr/share/autostart", NULL };
    char path[300], line[256], home[200];
    const char *h = getenv("HOME");
    int d;
    snprintf(out, n, "%.*s", (int)(strlen(app) > 4 ? strlen(app) - 4 : strlen(app)), app);
    snprintf(home, sizeof(home), "%s/.config/autostart", h && *h ? h : "/home");
    for (d = 0; d < 2; d++) {
        FILE *f;
        snprintf(path, sizeof(path), "%s/%s", d ? home : dirs[0], app);
        if (!(f = fopen(path, "r"))) continue;
        while (fgets(line, sizeof(line), f)) {
            size_t l = strlen(line);
            while (l && (line[l - 1] == '\n' || line[l - 1] == '\r' || line[l - 1] == ' ')) line[--l] = '\0';
            if (!strncmp(line, "panel:", 6)) {
                const char *v = line + 6;
                while (*v == ' ') v++;
                if (*v) snprintf(out, n, "%s", v);
            }
        }
        fclose(f);
        return;
    }
}

/* ফাইল বদলালে আবার পড়া; ফেরত 1 = বদলেছে। আবার চালু করা অ্যাপ autostarted থেকে সরে — পরের খোঁজায় চালু হয় */
static int load_disabled(void)
{
    char path[256], line[128], old[MAXDIS][64];
    const char *h = getenv("HOME");
    struct stat st;
    FILE *f;
    int nold = ndis, i, j;
    snprintf(path, sizeof(path), "%s/.config/autostart-disabled", h && *h ? h : "/home");
    if (stat(path, &st) != 0) { st.st_mtime = 0; st.st_size = 0; }
    if (st.st_mtime == dis_mtime && st.st_size == dis_size) return 0;
    dis_mtime = st.st_mtime;
    dis_size = st.st_size;
    memcpy(old, dis_app, sizeof(old));
    ndis = 0;
    if ((f = fopen(path, "r"))) {
        while (ndis < MAXDIS && fgets(line, sizeof(line), f)) {
            size_t l = strlen(line);
            while (l && (line[l - 1] == '\n' || line[l - 1] == '\r' || line[l - 1] == ' ')) line[--l] = '\0';
            if (l < 5) continue;
            snprintf(dis_app[ndis], sizeof(dis_app[0]), "%s", line);
            app_panel_name(dis_app[ndis], dis_panel[ndis], sizeof(dis_panel[0]));
            ndis++;
        }
        fclose(f);
    }
    for (i = 0; i < nold; i++) {                 /* আবার চালু করা: পরের autostart_scan চালাবে */
        if (is_disabled_app(old[i])) continue;
        for (j = 0; j < nautostarted; j++)
            if (!strcmp(autostarted[j], old[i])) { memmove(autostarted[j], autostarted[j + 1], sizeof(autostarted[0]) * (size_t)(nautostarted - j - 1)); nautostarted--; break; }
    }
    return 1;
}

static void autostart_dir(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        char path[300], line[256], run[200] = "";
        size_t nl = strlen(e->d_name);
        int i, seen = 0;
        FILE *f;
        if (nl < 5 || strcmp(e->d_name + nl - 4, ".app")) continue;
        for (i = 0; i < nautostarted; i++) if (!strcmp(autostarted[i], e->d_name)) seen = 1;
        if (seen || nautostarted >= 32) continue;
        if (is_disabled_app(e->d_name)) continue;   /* ধাপ ৩৬ট: Settings-এ বন্ধ */
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        f = fopen(path, "r");
        if (!f) continue;
        while (fgets(line, sizeof(line), f)) {
            size_t l = strlen(line);
            while (l && (line[l - 1] == '\n' || line[l - 1] == '\r' || line[l - 1] == ' ')) line[--l] = '\0';
            if (!strncmp(line, "run:", 4)) {
                const char *v = line + 4;
                while (*v == ' ') v++;
                snprintf(run, sizeof(run), "%s", v);
            }
        }
        fclose(f);
        snprintf(autostarted[nautostarted++], sizeof(autostarted[0]), "%s", e->d_name);
        if (run[0]) spawn(run);
    }
    if (d) closedir(d);
}

static void autostart_scan(void)
{
    char dir[256];
    const char *home = getenv("HOME");
    autostart_dir("/usr/share/autostart");
    snprintf(dir, sizeof(dir), "%s/.config/autostart", home && *home ? home : "/home");
    autostart_dir(dir);
}

/* ---------- ধাপ ৪১ক: উপরের বারে আপডেটের অবস্থা ("rozOS"-এর ১০ px ডানে) ----------
 * rozupdate /tmp/.rozupdate-status লেখে: "অবস্থা pid মোট-বাইট .part-পথ"। চলমান অবস্থা (checking, progress,
 * verifying, downloading) ঘোরা ডটসহ (০.৪ s-এ একটা করে, তিনটার পরে আবার একটা); বাকিগুলো ২ s দেখিয়ে ১ s-এ বারের
 * রঙে মিলিয়ে যায়। rozupdate না থাকলে (মরে গেলে; root-এর হলে EPERM = আছে) চলমান লেখা সরে যায়। */
static char upd_state[16];
static long upd_since, upd_total;
static int upd_pid;
static char upd_path[160];
static char upd_shown[64];                   /* শেষ আঁকা লেখা + রঙের মাত্রা — বদলালে তবেই আঁকা */
static int upd_alpha;                        /* ০–২৫৬ */

static int upd_running_state(void)
{
    return !strcmp(upd_state, "checking") || !strcmp(upd_state, "progress") || !strcmp(upd_state, "verifying");
}

/* এখন কী লেখা আর কতটা দৃশ্যমান (০ = কিছু নয়); accent = রঙ */
static int upd_text(long t, char *out, size_t n, int *accent)
{
    long age = t - upd_since;
    static const char *dots[] = { ".", "..", "..." };
    const char *d = dots[(t / 400) % 3];
    int a = 256;
    *accent = 0;
    out[0] = 0;
    if (!upd_state[0] || !strcmp(upd_state, "hide")) return 0;
    if (upd_running_state() || !strcmp(upd_state, "downloading")) {
        if (upd_pid > 0 && kill(upd_pid, 0) != 0 && errno == ESRCH) return 0;   /* rozupdate নেই */
    }
    if (!strcmp(upd_state, "checking")) snprintf(out, n, "- checking for rozOS update%s", d);
    else if (!strcmp(upd_state, "verifying")) snprintf(out, n, "- checking the download%s", d);
    else if (!strcmp(upd_state, "progress")) {
        struct stat st;
        long long have = stat(upd_path, &st) == 0 ? (long long)st.st_size : 0;
        int pct = upd_total > 0 ? (int)(have * 100 / upd_total) : 0;
        if (pct > 100) pct = 100;
        snprintf(out, n, "- downloaded %d%% %s", pct, d);
        *accent = 1;
    } else {
        if (!strcmp(upd_state, "none")) snprintf(out, n, "- update not available");
        else if (!strcmp(upd_state, "failed")) snprintf(out, n, "- update check failed");
        else if (!strcmp(upd_state, "found")) { snprintf(out, n, "- update found"); *accent = 1; }
        else if (!strcmp(upd_state, "downloading")) snprintf(out, n, "- downloading%s", d);
        else if (!strcmp(upd_state, "ready")) { snprintf(out, n, "- update ready"); *accent = 1; }
        else if (!strcmp(upd_state, "available")) { snprintf(out, n, "- update available"); *accent = 1; }
        else if (!strcmp(upd_state, "nospace")) snprintf(out, n, "- not enough free space for the update");
        else return 0;
        if (age >= 3000) { out[0] = 0; return 0; }
        if (age > 2000) a = (int)(256 - (age - 2000) * 256 / 1000);
    }
    return a;
}

static uint32_t upd_mix(uint32_t c, uint32_t bg, int a)
{
    uint32_t r = 0;
    int sh;
    for (sh = 0; sh < 24; sh += 8) {
        int x = (int)((c >> sh) & 255), y = (int)((bg >> sh) & 255);
        r |= (uint32_t)((x * a + y * (256 - a)) >> 8) << sh;
    }
    return r | (c & 0xFF000000u);
}

/* প্রায় প্রতি ১০০ ms (main loop): ফাইল পড়া, আর লেখা/রঙ বদলালে বারের ওই অংশ আবার আঁকা */
static void upd_tick(long t)
{
    char line[256], st[16] = "", path[160] = "", txt[64];
    int pid = 0, acc;
    long long total = 0;
    FILE *f = fopen("/tmp/.rozupdate-status", "r");
    if (f) {
        if (fgets(line, sizeof(line), f) && sscanf(line, "%15s %d %lld %159s", st, &pid, &total, path) >= 3) {
            if (strcmp(st, upd_state) || pid != upd_pid) {
                snprintf(upd_state, sizeof(upd_state), "%s", st);
                upd_pid = pid;
                upd_since = t;
            }
            upd_total = (long)total;
            snprintf(upd_path, sizeof(upd_path), "%s", path);
        }
        fclose(f);
    }
    upd_alpha = upd_text(t, txt, sizeof(txt), &acc);
    {
        char key[80];
        snprintf(key, sizeof(key), "%s|%d", txt, upd_alpha / 16);
        if (strcmp(key, upd_shown)) {
            snprintf(upd_shown, sizeof(upd_shown), "%s", key);
            damage(0, 0, W / 2, PANEL_H);
        }
    }
}

static void draw_upd_status(int title_x)
{
    char txt[64];
    int acc, a, x = 10 + gfx_text_width(NULL, "rozOS") + 10;
    a = upd_text(now_ms(), txt, sizeof(txt), &acc);
    if (a <= 0 || !txt[0]) return;
    if (title_x > 0 && x + gfx_text_width(NULL, txt) > title_x - 8) return;   /* জানালার নামের ওপর নয় */
    gfx_text(S, NULL, x, 5, txt, upd_mix(acc ? T->accent : T->text_dim, T->panel, a));
}

static void draw_panel(void)
{
    char clock[48];
    int i, ax;
    time_t t = time(NULL) + (time_t)utc_offset_min * 60;
    struct tm *tm = gmtime(&t);
    gfx_fill_rect(S, 0, 0, W, PANEL_H - 1, T->panel);
    gfx_hline(S, 0, PANEL_H - 1, W, T->line);
    gfx_text(S, NULL, 10, 5, "rozOS", T->accent);
    if (focus >= 0 && wins[focus].used) {
        int tw = gfx_text_width(NULL, wins[focus].title);
        gfx_text(S, NULL, (W - tw) / 2, 5, wins[focus].title, T->text);
        draw_upd_status((W - tw) / 2);           /* ধাপ ৪১ক */
    } else {
        draw_upd_status(0);
    }
    strftime(clock, sizeof(clock), "%a %d %b  %H:%M", tm);
    clock_x = W - 10 - gfx_text_width(NULL, clock);
    gfx_text(S, NULL, clock_x, 5, clock, T->text);
    /* ধাপ ৩০ঘ: applet — ঘড়ির বাঁয়ে */
    ax = clock_x - 16;
    for (i = napplets - 1; i >= 0; i--) {
        struct applet *a = &applets[i];
        int tw = a->text[0] ? gfx_text_width(NULL, a->text) : 0;
        int iw = a->img ? (a->img->w < 22 ? a->img->w : 22) : 0;
        a->w = iw + (iw && tw ? 4 : 0) + tw;
        ax -= a->w;
        a->x = ax;
        if (a->img) {
            if (a->img->w <= 22 && a->img->h <= PANEL_H - 3)
                gfx_blit_alpha(S, ax, (PANEL_H - 1 - a->img->h) / 2, a->img, 0, 0, -1, -1);
            else
                gfx_blit_scaled(S, ax, 2, 22, PANEL_H - 5, a->img);
        }
        if (tw) gfx_text(S, NULL, ax + iw + (iw ? 4 : 0), 5, a->text, T->text);
        ax -= 14;
    }
}

/* ---------- ধাপ ২১: taskbar — Start | পিন করা ৩টা | খোলা উইন্ডো (শুধু আইকন) | tray ----------
 * পিন: Terminal, Files, Code — চালু না থাকলে ক্লিকে চালু, চালু থাকলে সামনে/ছোট (একাধিক হলে
 * পালা করে); ডান-ক্লিকে নতুন একটা। নিচে রঙিন দাগ = চালু আছে। নাম দেখা যায় মাউস রাখলে
 * (tooltip)। tray: নেটওয়ার্ক (IP থাকলে উজ্জ্বল, ক্লিকে Settings > Network), শব্দ (ড্রাইভার নেই) */
struct pin { const char *label, *image; char kind; const char *cmd; const char *match; };
static const struct pin pins[] = {
    { "Terminal", "terminal", 't', NULL,    "Terminal" },
    { "Files",    "files",    'f', "files", "Files" },
    { "Code",     "code",     'e', "code",  "Code" },
};
#define NPINS   ((int)(sizeof(pins) / sizeof(pins[0])))
#define PIN_X   108
#define PIN_W   (tb_icon + 20)              /* ৩৬ঙ: আইকনের মাপ অনুযায়ী (small-এ আগের ৩৮) */
#define WIN_X   (PIN_X + NPINS * PIN_W + 12)
#define WBTN_W  (tb_icon + 22)              /* small-এ ৪০ */
#define TB_PAD  (tb_icon <= 18 ? 4 : tb_icon <= 32 ? 5 : 6)   /* বোতামের ওপরে-নিচে ফাঁক */
/* ধাপ ৩৮ন: taskbar-এর আইকন আর Start-এর লোগো দেখতে কত বড় (Win11-এর মতো: ৪৬ px-এর বারে ২৪ px) — ছবির স্বচ্ছ
 * কিনারা বাদ দিয়ে আসল অংশ এই মাপে (ui_draw_icon_fit), তাই সব আইকন সমান; বারের ওপরে-নিচে সমান ফাঁক */
#define TB_FIT  (tb_icon <= 18 ? 16 : tb_icon * 3 / 4)
/* ধাপ ৩৬ঙ: tray-এর আইকন (মসৃণ, rozglyph) — মাপ taskbar-এর সাথে; ঘরের চওড়া small-এ আগের মতো */
#define TRAY_I  (tb_icon <= 18 ? 16 : tb_icon <= 32 ? 20 : 26)
#define TC_LANG (TRAY_I + 16)                /* বা/EN (small ৩২) */
#define TC_NET  (TRAY_I + 16)                /* LAN (৩২) */
#define TC_SND  (TRAY_I + 24)                /* শব্দ (৪০) */
#define TC_USB  (TRAY_I + 16)                /* ৩২ */
#define TC_BT   (TRAY_I + 10)                /* ২৬ */
#define TC_WIFI (TRAY_I + 10)                /* ২৬ */
#define TC_MIC  (TRAY_I + 12)                /* ২৮ */
#define TRAY_W  (TC_LANG + TC_NET + TC_SND)  /* ধাপ ২৩গ: বা/EN + নেটওয়ার্ক + শব্দ (small-এ ১০৪) */
static int bn_state = -1;                  /* ধাপ ২৩গ: বাংলা টাইপ মোড */
static char tip[96];                    /* এখন দেখানো tooltip ("" = নেই) */
static int tip_x, tip_w;
static int net_state = -1;              /* ধাপ ২৪ক: 0 = কার্ড নেই, 1 = তার/লিংক নেই, 2 = লিংক আছে কিন্তু ঠিকানা নেই, 3 = চালু */
static char net_ip[20];
/* ধাপ ৩৪চ: tray-এর বাঁয়ে বাড়তি আইকন — USB যন্ত্র (পেন ড্রাইভ/অডিও/অন্য; কিবোর্ড-মাউস-hub বাদে) আর মাইক */
static int usb_n = -1, mic_on = -1, bt_on = -1;     /* ধাপ ৩৫ক: Bluetooth অ্যাডাপ্টার */
/* ধাপ ৩৬ঘ: WiFi — wifi_on = ডোঙ্গল আছে; wifi_st 0 = যুক্ত নয়, 1 = যুক্ত হচ্ছে, 2 = যুক্ত (rozwifid-এর /tmp/.rozwifi) */
static int wifi_on = -1, wifi_st = -1, wifi_rssi;
static char wifi_ssid[40], wifi_ip[20];
static char usb_names[96];
#define TRAY_EXTRA ((usb_n > 0 ? TC_USB : 0) + (mic_on > 0 ? TC_MIC : 0) + (bt_on > 0 ? TC_BT : 0) + (wifi_on > 0 ? TC_WIFI : 0))
#define TRAY_L     (W - TRAY_W - TRAY_EXTRA)       /* tray শুরু (বাড়তি আইকনসহ) */

/* শিরোনাম "NAME" বা "... - NAME" */
static int title_is(const char *t, const char *app)
{
    size_t a = strlen(t), b = strlen(app);
    return !strcmp(t, app) || (a > b + 3 && !strcmp(t + a - b, app) && !strncmp(t + a - b - 3, " - ", 3));
}

static int win_pin(int i)
{
    int p;
    for (p = 0; p < NPINS; p++) if (title_is(wins[i].title, pins[p].match)) return p;
    return -1;
}

/* ধাপ ৪২ao: জানালার প্রোগ্রামের নাম (WM_HELLO-র text; পুরোনো প্যাকেজে ফাঁকা — তখন একবার pid থেকে পড়ে রাখা) */
static const char *win_prog(struct client *cl)
{
    const char *b;
    if (!cl) return "";
    if (!cl->prog[0] && cl->pid > 0) {
        char exe[256];
        if (rozos_proc_exe(cl->pid, exe, sizeof(exe)) >= 0) snprintf(cl->prog, sizeof(cl->prog), "%.31s", exe);
        if (!cl->prog[0]) snprintf(cl->prog, sizeof(cl->prog), "?");           /* আর খোঁজা নয় */
    }
    b = strrchr(cl->prog, '/');
    return b ? b + 1 : cl->prog;
}

/* ধাপ ৪২ao: .app-এর run: প্রথম শব্দ (আগে "exec " থাকলে তার পরেরটা), শুধু নাম; exact = শুধু এই শব্দ, আর কিছু নেই */
static int app_runs(const struct app *a, const char *prog, int exact)
{
    const char *r = a->run, *e, *b;
    size_t n;
    while (*r == ' ') r++;
    if (!strncmp(r, "exec ", 5)) r += 5;
    for (e = r; *e && *e != ' '; e++) { }
    if (exact && *e) return 0;
    for (b = e; b > r && b[-1] != '/'; b--) { }
    n = (size_t)(e - b);
    return n && n == strlen(prog) && !strncmp(b, prog, n);
}

/* উইন্ডোর আইকন শিরোনাম দেখে (চেনা না গেলে সাধারণ প্রোগ্রাম-চিহ্ন)
 * ধাপ ৪২ao: বাঁধা তালিকার পরে আগে প্রোগ্রামের নাম দিয়ে .app-এর run: মেলানো (rozmusic, rozplay, browser-এর শিরোনামে
 * .app-এর name: থাকে না), তারপর আগের মতো শিরোনামে name: */
static void win_icon(struct client *cl, const char *t, const char **img, char *kind)
{
    int a, pass;
    const char *prog;
    static const struct { const char *m, *img; char k; } map[] = {
        { "Paint", "paint", 'g' }, { "Calculator", "calculator", 'g' }, { "Images", "images", 'g' },
        { "Help", "help", 'e' }, { "Settings", "settings", 's' }, { "Terminal", "terminal", 't' },
        { "Files", "files", 'f' }, { "Code", "code", 'e' }, { "Lock folder", "locked-folder", 'l' },
        { "Unlock folder", "locked-folder", 'l' }, { "About rozOS", "about", 's' },
        { " Properties", "information", 's' },                            /* ধাপ ৩৮ঘ: propdlg ("NAME Properties") */
        { "rozOS update", "rozinstall", 'g' }                             /* ধাপ ৩৮চ: rozupdate-এর বার্তা */
    };
    size_t i;
    for (i = 0; i < sizeof(map) / sizeof(map[0]); i++)
        if (title_is(t, map[i].m) || strstr(t, map[i].m)) { *img = map[i].img; *kind = map[i].k; return; }
    prog = win_prog(cl);
    if (prog[0] && strcmp(prog, "?") && strcmp(prog, "rozterm"))      /* rozterm: টার্মিনালের app-গুলো একই প্রোগ্রাম */
        for (pass = 1; pass >= 0; pass--)        /* আগে run: হুবহু এই প্রোগ্রাম, তারপর প্রোগ্রাম + কিছু */
            for (a = 0; a < napps; a++)
                if (apps[a].icon[0] && apps[a].window && app_runs(&apps[a], prog, pass)) {
                    *img = apps[a].icon;
                    *kind = 'g';
                    return;
                }
    for (a = 0; a < napps; a++)                  /* ধাপ ২৭ক-২: Start মেনুর .app-এর icon: (rozword, rozpdf, গেম ...) */
        if (apps[a].icon[0] && apps[a].name[0] && strstr(t, apps[a].name)) {
            *img = apps[a].icon;
            *kind = apps[a].window ? 'g' : 't';
            return;
        }
    *img = "program";
    *kind = 'p';
}

/* ধাপ ৩২ঘ: Modern — Start, পিন আর খোলা উইন্ডো একসাথে taskbar-এর মাঝখানে (Win11-এর মতো) */
#define MSTART_W (tb_icon + 22)                 /* ৩৬ঙ: small-এ ৪০ */
#define MSEARCH_W (120 + 2 * tb_icon)           /* ধাপ ৩৪চ: Start-এর পাশে খোঁজার বাক্স (Win11-এর মতো); small-এ ১৫৬ */
static int task_count(void);
static int tb_x0(void)
{
    int gw = MSTART_W + MSEARCH_W + NPINS * PIN_W + 8 + task_count() * WBTN_W, x0 = (W - gw) / 2;
    if (x0 + gw > TRAY_L - 6) x0 = TRAY_L - 6 - gw;
    if (x0 < 4) x0 = 4;
    return x0;
}

static void start_rect(int *x, int *y, int *w, int *h)
{
    *y = H - TASK_H + TB_PAD;
    *h = TASK_H - 2 * TB_PAD + 1;
    if (modern()) { *x = tb_x0(); *w = MSTART_W - 4; }
    else { *x = 4; *w = 96; }
}

static int in_start(int px, int py)
{
    int x, y, w, h;
    start_rect(&x, &y, &w, &h);
    return py >= H - TASK_H && px >= x - 2 && px < x + w + 2;
}

/* ধাপ ৩৪চ: Modern-এ খোঁজার বাক্স (Classic-এ নেই) */
static int in_search(int px, int py)
{
    int x;
    if (!modern() || py < H - TASK_H) return 0;
    x = tb_x0() + MSTART_W;
    return px >= x && px < x + MSEARCH_W - 6;
}

static void pin_rect(int p, int *x, int *y, int *w, int *h)
{
    *x = (modern() ? tb_x0() + MSTART_W + MSEARCH_W - PIN_X : 0) + PIN_X + p * PIN_W;   /* ৩৪চ: খোঁজার বাক্সের পরে */
    *y = H - TASK_H + TB_PAD;
    *w = PIN_W - 4;
    *h = TASK_H - 2 * TB_PAD + 1;
}

/* k-তম (পিনের বাইরের) উইন্ডোর বোতাম; জায়গা না থাকলে 0 */
static int taskbar_button_rect(int k, int n, int *x, int *y, int *w, int *h)
{
    (void)n;
    *x = (modern() ? tb_x0() + MSTART_W + MSEARCH_W + NPINS * PIN_W + 8 - WIN_X : 0) + WIN_X + k * WBTN_W;   /* ধাপ ৩২ঘ/৩৪চ */
    *y = H - TASK_H + TB_PAD;
    *w = WBTN_W - 4;
    *h = TASK_H - 2 * TB_PAD + 1;
    return *x + *w <= TRAY_L - 6;                /* ৩৪চ: বাড়তি tray আইকনের আগে থামা */
}

static int task_count(void)
{
    int i, n = 0;
    for (i = 0; i < MAXWIN; i++) if (wins[i].used && win_pin(i) < 0) n++;
    return n;
}

/* ধাপ ৩৩খ: শব্দ — −1 = ড্রাইভার নেই, নইলে ভলিউম ০–১০০ (বাম) */
static int snd_vol = -1, snd_saved = 0x6464;
static int snd_hp;                               /* ধাপ ৩৯ঙ: হেডফোন লাগানো (tooltip-এ লেখা) */

static void update_snd(void)
{
    int m = open("/dev/mixer", O_RDONLY), v = -1;
    if (m >= 0) {
        int x = 0;
        if (ioctl(m, SOUND_MIXER_READ_VOLUME, &x) == 0) v = x & 0xFF;
        close(m);
    }
    if (v != snd_vol) {
        snd_vol = v;
        damage(W - TRAY_W, H - TASK_H, TRAY_W, TASK_H);
    }
}

/* ধাপ ৩৪চ: USB যন্ত্র আর মাইক — প্রতি সেকেন্ডে দেখা; বদলালে পুরো taskbar আবার আঁকা (জায়গা বদলায়) */
static void update_usb(void)
{
    static char buf[2048];
    char names[96] = "";
    long len = rozos_usb_list(buf, sizeof(buf) - 1);
    int n = 0, mic = 0, m, bt = 0, wl = 0;
    if (len > 0) {
        char *line = buf, *nl;
        buf[len] = 0;
        for (; line && *line; line = nl) {
            char kind[16] = "", *p = line;
            int f;
            nl = strchr(line, '\n');
            if (nl) *nl++ = 0;
            for (f = 0; f < 5 && p; f++) { p = strchr(p, ' '); if (p) p++; }   /* ৬ষ্ঠ ঘর = ধরন */
            if (!p) continue;
            sscanf(p, "%15s", kind);
            if (!strcmp(kind, "bluetooth")) { bt = 1; continue; }        /* ধাপ ৩৫ক: আলাদা আইকন */
            if (!strcmp(kind, "wifi")) { wl = 1; continue; }             /* ধাপ ৩৬ক: পেন ড্রাইভ নয়; ৩৬ঘ: নিজের আইকন */
            if (!strcmp(kind, "keyboard") || !strcmp(kind, "mouse") || !strcmp(kind, "hub")) continue;
            n++;
            {                                    /* শেষের ঘর = পণ্যের নাম ("[3.2] " বাদ দিয়ে) */
                char *q = p, *nm;
                for (f = 0; f < 2 && q; f++) { q = strchr(q, ' '); if (q) q++; }
                nm = q ? q : "?";
                if (*nm == '[') { char *e = strchr(nm, ' '); if (e) nm = e + 1; }
                if (strlen(names) + strlen(nm) + 3 < sizeof(names)) {
                    if (names[0]) strcat(names, ", ");
                    strcat(names, nm);
                }
            }
        }
    }
    m = open("/dev/mixer", O_RDONLY);
    if (m >= 0) {
        int v = 0;
        if (ioctl(m, 0x80044DF0, &v) == 0) mic = v & 1;   /* rozOS: bit0 = USB মাইক আছে */
        snd_hp = (v & 4) != 0;                       /* ধাপ ৩৯ঙ: bit2 = হেডফোন লাগানো */
        close(m);
    }
    if (n != usb_n || mic != mic_on || bt != bt_on || wl != wifi_on || strcmp(names, usb_names)) {
        int newx = 0;
        if ((n > 0) != (usb_n > 0) || mic != mic_on || bt != bt_on || wl != wifi_on) newx = 1;
        usb_n = n;
        mic_on = mic;
        bt_on = bt;
        wifi_on = wl;
        snprintf(usb_names, sizeof(usb_names), "%s", names);
        if (newx) damage(0, H - TASK_H, W, TASK_H);
        else damage(TRAY_L, H - TASK_H, W - TRAY_L, TASK_H);
    }
}

/* ক্লিক: mute ↔ আগের ভলিউম; চাকা: ±১০% */
static void snd_change(int click, int step)
{
    int m = open("/dev/mixer", O_RDWR), v = 0, l;
    if (m < 0) return;
    if (ioctl(m, SOUND_MIXER_READ_VOLUME, &v) == 0) {
        if (click) {
            if ((v & 0xFF) || (v >> 8)) { snd_saved = v; v = 0; }
            else v = snd_saved ? snd_saved : 0x6464;
        } else {
            l = (v & 0xFF) + step;
            if (l < 0) l = 0;
            if (l > 100) l = 100;
            v = l | (l << 8);
        }
        ioctl(m, SOUND_MIXER_WRITE_VOLUME, &v);
    }
    close(m);
    update_snd();
}

static int net_usb;                                      /* ধাপ ৪১ষ: net_ip ফোনের (USB) কার্ডের */

static void update_net(void)
{
    struct rozos_netinfo ni;
    int us = 0, ip_link = 0;
    char uip[20] = "";
    int st = 0, i, ws = 0, wr = 0;
    char ip[20] = "", wip[20] = "", wsid[40] = "";
    for (i = 0; rozos_netinfo(i, &ni) == 0; i++) {           /* ধাপ ৩৬খ: LAN আইকন = প্রথম তারের কার্ড (wlan0 নয়) */
        if (!strcmp(ni.driver, "wifi")) {
            if (ni.configured && ni.ip && ni.link_up)
                snprintf(wip, sizeof(wip), "%u.%u.%u.%u", ni.ip & 255, (ni.ip >> 8) & 255, (ni.ip >> 16) & 255, ni.ip >> 24);
            continue;
        }
        if (!strcmp(ni.driver, "usb-net")) {             /* ধাপ ৪১ষ: তার লাগানো না থাকলে নিচে এটাই দেখানো */
            if (!ni.link_up) continue;
            us = ni.configured && ni.ip ? 3 : 2;
            if (us == 3)
                snprintf(uip, sizeof(uip), "%u.%u.%u.%u", ni.ip & 255, (ni.ip >> 8) & 255, (ni.ip >> 16) & 255, ni.ip >> 24);
            continue;
        }
        if (st) continue;
        st = ni.configured && ni.ip ? 3 : ni.link_up ? 2 : 1;
        ip_link = ni.link_up;                            /* ধাপ ৪১ষ: তার খুললেও ঠিকানা থেকে যায় */
        if (st == 3)
            snprintf(ip, sizeof(ip), "%u.%u.%u.%u", ni.ip & 255, (ni.ip >> 8) & 255, (ni.ip >> 16) & 255, ni.ip >> 24);
    }
    if (us > (st == 3 && !ip_link ? 1 : st)) { st = us; snprintf(ip, sizeof(ip), "%s", uip); net_usb = 1; }   /* ধাপ ৪১ষ */
    else net_usb = 0;
    {                                                    /* ধাপ ৩৬ঘ: WiFi-র অবস্থা (rozwifid লেখে) */
        FILE *f = fopen("/tmp/.rozwifi", "r");
        char w[16] = "", line[100];
        if (f) {
            if (fgets(line, sizeof(line), f)) {
                int off = 0;
                if (sscanf(line, "%15s %d %n", w, &wr, &off) >= 2) {
                    char *nl = strchr(line + off, '\n');
                    if (nl) *nl = 0;
                    snprintf(wsid, sizeof(wsid), "%s", line + off);
                }
            }
            fclose(f);
        }
        ws = !strcmp(w, "up") ? 2 : !strcmp(w, "connecting") ? 1 : 0;
        if (ws != wifi_st || wr / 4 != wifi_rssi / 4 || strcmp(wsid, wifi_ssid) || strcmp(wip, wifi_ip)) {
            wifi_st = ws;
            wifi_rssi = wr;
            snprintf(wifi_ssid, sizeof(wifi_ssid), "%s", wsid);
            snprintf(wifi_ip, sizeof(wifi_ip), "%s", wip);
            if (wifi_on > 0) damage(TRAY_L, H - TASK_H, W - TRAY_L, TASK_H);
        }
    }
    if (rozbn_mode() != bn_state) {                      /* ধাপ ২৩গ */
        bn_state = rozbn_mode();
        damage(W - TRAY_W, H - TASK_H, TRAY_W, TASK_H);
    }
    if (st != net_state || strcmp(ip, net_ip)) {
        net_state = st;
        snprintf(net_ip, sizeof(net_ip), "%s", ip);
        damage(W - TRAY_W, H - TASK_H, TRAY_W, TASK_H);
    }
}

/* ধাপ ৩৬ঙ: tray-এর লেখার (বা/EN) ফন্ট — বড় taskbar-এ বড় অক্ষর; small-এ আগের মতো ডিফল্ট */
static gfx_font *tray_font;
static int tray_font_px;

static gfx_font *tray_text_font(void)
{
    int px = TRAY_I <= 16 ? 0 : TRAY_I <= 20 ? 17 : 20;
    if (px != tray_font_px) {
        if (tray_font) gfx_font_free(tray_font);
        tray_font = px ? gfx_font_system(0, px) : NULL;
        tray_font_px = px;
    }
    return tray_font;
}

/* ধাপ ৩৬ঙ: সব tray-আইকন rozglyph দিয়ে মসৃণ (আগে পিক্সেলের রেখা), মাপ taskbar অনুযায়ী; অর্থ আর রং আগের মতো */
static void draw_tray(void)
{
    int ti = TRAY_I, gy = H - TASK_H + (TASK_H - ti) / 2, x = W - TRAY_W;
    uint32_t red = GFX_RGB(220, 80, 70);
    {                                            /* ধাপ ৩৪চ: USB (প্লাগ) আর মাইক আইকন */
        int ex = TRAY_L;
        if (TRAY_EXTRA) gfx_vline(S, TRAY_L, H - TASK_H + 5, TASK_H - 10, T->dark);
        if (usb_n > 0) {                         /* USB-এর চিহ্ন; একাধিক হলে পাশে সংখ্যা */
            ug_glyph(S, UG_USB, ex + (TC_USB - ti) / 2 - (usb_n > 1 ? 4 : 0), gy, ti, T->text);
            if (usb_n > 1) {
                char t[8];
                snprintf(t, sizeof(t), "%d", usb_n);
                gfx_text(S, NULL, ex + TC_USB - 12, gy + ti - 14, t, T->text_dim);
            }
            ex += TC_USB;
        }
        if (bt_on > 0) {                         /* ধাপ ৩৫ক: Bluetooth-এর চিহ্ন (ᛒ) */
            ug_glyph(S, UG_BLUETOOTH, ex + (TC_BT - ti) / 2, gy, ti, T->text);
            ex += TC_BT;
        }
        if (wifi_on > 0) {                       /* ধাপ ৩৬ঘ: WiFi — সংকেত অনুযায়ী দাগ, হলুদ = যুক্ত হচ্ছে/ঠিকানা নেই */
            int bars = wifi_st == 2 ? (wifi_rssi >= -55 ? 4 : wifi_rssi >= -67 ? 3 : wifi_rssi >= -75 ? 2 : 1) : wifi_st == 1 ? 2 : 0;
            uint32_t on = wifi_st == 2 && wifi_ip[0] ? T->text : wifi_st >= 1 ? GFX_RGB(235, 190, 60) : T->text_dim;
            ug_wifi(S, ex + (TC_WIFI - ti) / 2, gy, ti, bars, on, ug_mix(T->text_dim, T->taskbar, 35));
            ex += TC_WIFI;
        }
        if (mic_on > 0)                          /* মাইক */
            ug_glyph(S, UG_MIC, ex + (TC_MIC - ti) / 2, gy, ti, T->text);
    }
    /* ধাপ ২৪ক: LAN আইকনের রং — সাদা = চালু, হলুদ = লিংক আছে ঠিকানা নেই,
     * লাল = তার/লিংক নেই, ধূসর = কার্ড নেই */
    uint32_t c = net_state == 3 ? T->text : net_state == 2 ? GFX_RGB(235, 190, 60) :
                 net_state == 1 ? red : T->text_dim;
    gfx_vline(S, W - TRAY_W, H - TASK_H + 5, TASK_H - 10, T->dark);
    /* ধাপ ২৩গ: টাইপের ভাষা — বা (অভ্র phonetic) / EN */
    {
        const char *lg = bn_state == 1 ? "বা" : "EN";
        gfx_font *f = tray_text_font();
        int fh = gfx_font_height(f);
        if (fh <= 0) fh = 16;
        gfx_text(S, f, x + (TC_LANG - gfx_text_width(f, lg)) / 2, H - TASK_H + (TASK_H - fh) / 2, lg,
                 bn_state == 1 ? T->accent : T->text_dim);
    }
    x += TC_LANG;
    /* ধাপ ২৪ক: নেটওয়ার্ক = LAN (RJ45) পোর্ট; লিংক বা কার্ড না থাকলে কোণে লাল x */
    ug_glyph(S, UG_LAN, x + (TC_NET - ti) / 2, gy, ti, c);
    if (net_state < 2) ug_glyph(S, UG_XMARK, x + (TC_NET - ti) / 2 + ti / 2, gy + ti / 2, ti / 2 + 1, red);
    /* শব্দ: স্পিকার; ড্রাইভার নেই বা mute হলে লাল x, নইলে ভলিউম অনুযায়ী ১–৩টা ঢেউ (ধাপ ৩৩খ) */
    x += TC_NET;
    ug_speaker(S, x + (TC_SND - ti) / 2, gy, ti, snd_vol <= 0 ? -1 : snd_vol > 66 ? 3 : snd_vol > 33 ? 2 : 1,
               snd_vol < 0 ? T->text_dim : T->text, red);
}

/* ধাপ ৩২ঘ: Modern taskbar — সমতল, মাঝখানে; হোভার/সক্রিয় = গোল হালকা পটভূমি, চালু = ছোট নীল দাগ */
static void tb_cell(int x, int y, int w, int h, int active, int hover)
{
    if (active || hover) {
        gfx_fill_round_rect(S, x, y, w, h, 4, active ? T->face_hover : T->face);
        if (active) gfx_round_rect(S, x, y, w, h, 4, T->light2);
    }
}

/* ধাপ ৪১ঘ: Start-এর লোগো (Modern) — accent রঙের গোল-কোণা বাক্স (কোণ মাপের ০.২), ভেতরে rozOS ওয়ালপেপারের লোগোর দুটো
 * হেলানো দাগ কাটা (সেখানে পেছনের রং দেখা যায়)। মাপ ওয়ালপেপারের লোগো থেকে মাপা, উৎস-পিক্সেলে: দাগের নিচ-বাম আর ওপর-বাম
 * কোণ আর আনুভূমিক চওড়া; পুরো জোড়া বাক্সের ০.৬৬ চওড়া, মাঝখানে। প্রতি পিক্সেলে ৪×৪ নমুনা — ২৪ px-এও মসৃণ কিনারা */
static const float slogo_bar[2][5] = { { 40, 270, 240, 48, 135 }, { 165, 325, 335, 128, 135 } };
#define SLOGO_X0 40.0f
#define SLOGO_X1 470.0f
#define SLOGO_Y0 48.0f
#define SLOGO_Y1 325.0f

static int slogo_inside(float u, float v)        /* u, v: বাক্সের ভেতরে ০..১ */
{
    const float r = 0.2f, k = 0.66f / (SLOGO_X1 - SLOGO_X0);
    float ox = 0.5f - 0.33f, oy = 0.5f - (SLOGO_Y1 - SLOGO_Y0) * k / 2;
    float dx = u < r ? r - u : u > 1 - r ? u - (1 - r) : 0, dy = v < r ? r - v : v > 1 - r ? v - (1 - r) : 0;
    float px, py;
    int i;
    if (u < 0 || u > 1 || v < 0 || v > 1 || dx * dx + dy * dy > r * r) return 0;
    px = SLOGO_X0 + (u - ox) / k;                /* উৎস-পিক্সেলে */
    py = SLOGO_Y0 + (v - oy) / k;
    for (i = 0; i < 2; i++) {
        const float *b = slogo_bar[i];
        float xl;
        if (py < b[3] || py > b[1]) continue;
        xl = b[0] + (b[2] - b[0]) * (b[1] - py) / (b[1] - b[3]);
        if (px >= xl && px <= xl + b[4]) return 0;   /* দাগ: কাটা */
    }
    return 1;
}

static void draw_start_logo(int x0, int y0, int n, uint32_t color)
{
    int x, y, i, j;
    if (n < 4) return;
    for (y = 0; y < n; y++) {
        int sy2 = y0 + y;
        if (sy2 < S->clip_y || sy2 >= S->clip_y + S->clip_h || sy2 < 0 || sy2 >= S->h) continue;
        for (x = 0; x < n; x++) {
            int sx2 = x0 + x, cov = 0;
            uint32_t *p;
            if (sx2 < S->clip_x || sx2 >= S->clip_x + S->clip_w || sx2 < 0 || sx2 >= S->w) continue;
            for (j = 0; j < 4; j++)
                for (i = 0; i < 4; i++)
                    cov += slogo_inside((x + (i + 0.5f) / 4) / n, (y + (j + 0.5f) / 4) / n);
            if (!cov) continue;
            p = &S->px[sy2 * S->stride + sx2];
            *p = cov == 16 ? color : upd_mix(color, *p, cov * 16);
        }
    }
}

static void draw_taskbar_modern(void)
{
    int i, k = 0, n = task_count(), p, sx, sy, sw, sh;
    if (mica) gfx_blit(S, 0, H - TASK_H, mica, 0, H - TASK_H, W, TASK_H);   /* ধাপ ৩২চ: Mica */
    else gfx_fill_rect(S, 0, H - TASK_H, W, TASK_H, T->taskbar);
    gfx_hline(S, 0, H - TASK_H, W, T->line);
    start_rect(&sx, &sy, &sw, &sh);
    tb_cell(sx, sy, sw, sh, menu_open, in_start(mx, my));
    {                                            /* Start: rozOS-এর লোগো (accent রঙে); ৩৬ঙ: মাপ আইকনের সাথে */
        /* ধাপ ৪১ঘ: আগে চার খোপ (Windows 11-এর লোগোর মতো) — এখন নিজের: গোল-কোণা বাক্সে ওয়ালপেপারের দুটো হেলানো দাগ */
        int cx = sx + sw / 2, cy = sy + sh / 2, g = tb_icon <= 18 ? 1 : 2, q = (TB_FIT - g) / 2;   /* ৩৮ন: আইকনের সমান উঁচু */
        int lo = q + g / 2 + (g & 1);              /* small: আগের মতো −৮ */
        draw_start_logo(cx - lo, cy - lo, 2 * q + g, T->accent);
    }
    {                                            /* ধাপ ৩৪চ: খোঁজার বাক্স — চাপলে Start খোলে, সেখানে লিখলেই খোঁজা */
        /* ৩৬ঙ: বড় taskbar-এ বাক্স বড় কিন্তু বোতামের চেয়ে নিচু (Win11-এর মতো), মসৃণ কোণ আর খোঁজার চিহ্ন */
        int bx = sx + MSTART_W, bw = MSEARCH_W - 6, bh = sh - 4, by, hov = in_search(mx, my), gi;
        if (bh > tb_icon / 2 + 14) bh = tb_icon / 2 + 14;
        by = sy + (sh - bh) / 2;
        gi = bh * 11 / 20 < 14 ? 14 : bh * 11 / 20;   /* ৩৮ন: বাক্সের মাপে, আগের চেয়ে স্পষ্ট (Win11-এর মতো) */
        ug_fill_rrect(S, bx, by, bw, bh, bh / 2, srch_open ? T->field : hov ? T->face_hover : T->face);
        ug_stroke_rrect(S, bx, by, bw, bh, bh / 2, srch_open ? T->accent : T->light2);
        ug_glyph(S, UG_SEARCH, bx + bh / 2 - 2, by + (bh - gi) / 2, gi, T->text);
        if (srch_open) {                         /* ধাপ ৩৬চ: বাক্সেই লেখা আর কার্সর (লম্বা হলে শেষটা) */
            int tx = bx + bh / 2 + gi + 4, tw = gfx_text_width(NULL, sq), room = bw - (tx - bx) - bh / 2;
            gfx_set_clip(S, tx, by + 2, room, bh - 4);
            if (tw > room - 4) tx -= tw - (room - 4);
            if (sq_len) gfx_text(S, NULL, tx, by + (bh - 16) / 2, sq, T->field_text);
            else gfx_text(S, NULL, tx + 4, by + (bh - 16) / 2, "Type here to search", T->text_dim);
            gfx_fill_rect(S, tx + tw + 1, by + (bh - 18) / 2, 2, 18, T->field_text);
            gfx_reset_clip(S);
        } else
            gfx_text(S, NULL, bx + bh / 2 + gi + 4, by + (bh - 16) / 2, menu_open && mq_len ? mq : "Search", T->text_dim);
    }
    for (p = 0; p < NPINS; p++) {
        int x, y, w, h, running = 0, active = 0, hov;
        pin_rect(p, &x, &y, &w, &h);
        for (i = 0; i < MAXWIN; i++)
            if (wins[i].used && win_pin(i) == p) { running = 1; if (i == focus && !wins[i].minimized) active = 1; }
        hov = mx >= x && mx < x + w && my >= y && my < y + h;
        tb_cell(x, y, w, h, active, hov);
        ui_draw_icon_fit(S, x + (w - TB_FIT) / 2, y + (h - TB_FIT) / 2, TB_FIT, pins[p].image, pins[p].kind);   /* ৩৮ন */
        if (running) gfx_fill_rect(S, x + w / 2 - (active ? 7 : 3), y + h - 2, active ? 14 : 6, 2, active ? T->accent : T->text_dim);
    }
    for (i = 0; i < MAXWIN; i++) {
        int x, y, w, h, hov, active;
        const char *img;
        char kind;
        if (!wins[i].used || win_pin(i) >= 0) continue;
        if (!taskbar_button_rect(k++, n, &x, &y, &w, &h)) break;
        hov = mx >= x && mx < x + w && my >= y && my < y + h;
        active = i == focus && !wins[i].minimized;
        tb_cell(x, y, w, h, active, hov);
        win_icon(wins[i].cl, wins[i].title, &img, &kind);
        ui_draw_icon_fit(S, x + (w - TB_FIT) / 2, y + (h - TB_FIT) / 2, TB_FIT, img, kind);   /* ৩৮ন */
        gfx_fill_rect(S, x + w / 2 - (active ? 7 : 3), y + h - 2, active ? 14 : 6, 2, active ? T->accent : T->text_dim);
    }
    draw_tray();
}

static void draw_taskbar(void)
{
    int i, k = 0, n = task_count(), p;
    int start_hover = in_start(mx, my);
    if (modern()) { draw_taskbar_modern(); return; }
    gfx_fill_rect(S, 0, H - TASK_H, W, TASK_H, T->taskbar);
    gfx_hline(S, 0, H - TASK_H, W, T->line);
    ui_button(S, 4, H - TASK_H + TB_PAD, 96, TASK_H - 2 * TB_PAD + 1, NULL,
              menu_open ? UI_DOWN : start_hover ? UI_HOVER : UI_NORMAL);
    if (tb_icon <= 18) {                         /* small: আগের মতো হুবহু */
        gfx_fill_circle(S, 18, H - TASK_H / 2 + 1, 6, T->accent);
        gfx_fill_circle(S, 18, H - TASK_H / 2 + 1, 3, T->taskbar);
    } else {                                     /* ৩৬ঙ: বড় taskbar-এ মসৃণ, একটু বড় বৃত্ত */
        ug_fill_circle(S, 21.0f, H - TASK_H / 2.0f + 1, 9.0f, T->accent);
        ug_fill_circle(S, 21.0f, H - TASK_H / 2.0f + 1, 4.5f, T->taskbar);
    }
    gfx_text(S, NULL, tb_icon <= 18 ? 30 : 36, H - TASK_H / 2 - 7, "Start", T->text);
    /* পিন */
    for (p = 0; p < NPINS; p++) {
        int x, y, w, h, running = 0, active = 0, hov;
        pin_rect(p, &x, &y, &w, &h);
        for (i = 0; i < MAXWIN; i++)
            if (wins[i].used && win_pin(i) == p) { running = 1; if (i == focus && !wins[i].minimized) active = 1; }
        hov = mx >= x && mx < x + w && my >= y && my < y + h;
        ui_button(S, x, y, w, h, NULL, active ? UI_DOWN : hov ? UI_HOVER : UI_NORMAL);
        ui_draw_icon_fit(S, x + (w - TB_FIT) / 2, y + (h - TB_FIT) / 2, TB_FIT, pins[p].image, pins[p].kind);   /* ৩৮ন */
        if (running) gfx_fill_rect(S, x + 8, y + h - 3, w - 16, 2, T->accent);
    }
    gfx_vline(S, WIN_X - 7, H - TASK_H + 6, TASK_H - 12, T->dark);
    gfx_vline(S, WIN_X - 6, H - TASK_H + 6, TASK_H - 12, T->light2);
    /* বাকি খোলা উইন্ডো — শুধু আইকন */
    for (i = 0; i < MAXWIN; i++) {
        int x, y, w, h, hov;
        const char *img;
        char kind;
        if (!wins[i].used || win_pin(i) >= 0) continue;
        if (!taskbar_button_rect(k++, n, &x, &y, &w, &h)) break;
        hov = mx >= x && mx < x + w && my >= y && my < y + h;
        ui_button(S, x, y, w, h, NULL, (i == focus && !wins[i].minimized) ? UI_DOWN : hov ? UI_HOVER : UI_NORMAL);
        win_icon(wins[i].cl, wins[i].title, &img, &kind);
        ui_draw_icon_fit(S, x + (w - TB_FIT) / 2, y + (h - TB_FIT) / 2, TB_FIT, img, kind);   /* ৩৮ন */
        if (wins[i].minimized) gfx_fill_rect(S, x + 10, y + h - 3, w - 20, 2, T->text_dim);
    }
    draw_tray();
}

/* tooltip: taskbar-এর ঠিক ওপরে, মাউস যার ওপরে তার নাম */
static void draw_tooltip(void)
{
    int y = H - TASK_H - 26;
    if (!tip[0]) return;
    ui_panel(S, tip_x, y, tip_w, 22, T->face, 1);
    gfx_text(S, NULL, tip_x + 6, y + 3, tip, T->text);
}

static void set_tip(const char *t, int cx)
{
    int w = t[0] ? gfx_text_width(NULL, t) + 12 : 0, x = cx - w / 2;
    if (x + w > W - 2) x = W - 2 - w;
    if (x < 2) x = 2;
    if (!strcmp(t, tip) && (!t[0] || x == tip_x)) return;
    if (tip[0]) damage(tip_x, H - TASK_H - 26, tip_w, 22);
    snprintf(tip, sizeof(tip), "%s", t);
    tip_x = x;
    tip_w = w;
    if (tip[0]) damage(tip_x, H - TASK_H - 26, tip_w, 22);
}

/* মাউস taskbar-এ: কোন জিনিসের ওপরে — tooltip ঠিক করা */
static void taskbar_hover(void)
{
    int i, k = 0, n = task_count(), p;
    char t[96];
    if (my < H - TASK_H || menu_open || srch_open) { set_tip("", 0); return; }   /* ৩৬চ: খোঁজার প্যানেলের ওপরে tooltip নয় */
    if (in_search(mx, my)) { if (!srch_open) set_tip("Search apps and files - click and type", mx); else set_tip("", 0); return; }   /* ৩৪চ */
    for (p = 0; p < NPINS; p++) {
        int x, y, w, h;
        pin_rect(p, &x, &y, &w, &h);
        if (mx >= x && mx < x + w) { set_tip(pins[p].label, x + w / 2); return; }
    }
    for (i = 0; i < MAXWIN; i++) {
        int x, y, w, h;
        if (!wins[i].used || win_pin(i) >= 0) continue;
        if (!taskbar_button_rect(k++, n, &x, &y, &w, &h)) break;
        if (mx >= x && mx < x + w) { set_tip(wins[i].title, x + w / 2); return; }
    }
    if (mx >= TRAY_L && mx < W - TRAY_W) {                    /* ধাপ ৩৪চ: USB / মাইক */
        int ux = TRAY_L;
        if (usb_n > 0 && mx < ux + TC_USB) {
            snprintf(t, sizeof(t), "USB: %s - click to open Files", usb_names[0] ? usb_names : "device");
            set_tip(t, mx);
            return;
        }
        if (bt_on > 0 && mx < ux + (usb_n > 0 ? TC_USB : 0) + TC_BT) { set_tip("Bluetooth - click for devices, pairing and connecting", mx); return; }
        {                                                     /* ধাপ ৩৬ঘ */
            int wx = ux + (usb_n > 0 ? TC_USB : 0) + (bt_on > 0 ? TC_BT : 0);
            if (wifi_on > 0 && mx >= wx && mx < wx + TC_WIFI) {
                if (wifi_st == 2) snprintf(t, sizeof(t), "WiFi: %s (%d dBm), %s - click for WiFi settings", wifi_ssid, wifi_rssi,
                                           wifi_ip[0] ? wifi_ip : "no address yet (DHCP)");
                else if (wifi_st == 1) snprintf(t, sizeof(t), "WiFi: connecting to %s...", wifi_ssid);
                else snprintf(t, sizeof(t), "WiFi: not connected - click to pick a network");
                set_tip(t, mx);
                return;
            }
        }
        set_tip("Microphone connected (USB) - click to record (rozrec)", mx);
        return;
    }
    if (mx >= W - TRAY_W && mx < W - TRAY_W + TC_LANG) {     /* ধাপ ২৩গ */
        set_tip(bn_state == 1 ? "Typing: Bangla (Avro phonetic) - click or Ctrl+Space for English"
                              : "Typing: English - click or Ctrl+Space for Bangla (Avro phonetic)", mx);
        return;
    }
    if (mx >= W - TRAY_W + TC_LANG && mx < W - TRAY_W + TC_LANG + TC_NET) {
        if (net_state == 3) snprintf(t, sizeof(t), net_usb ? "Network: connected through the phone (USB), %s" : "Network: connected, %s", net_ip);
        else snprintf(t, sizeof(t), "%s", net_state == 2 && net_usb ? "Network: phone connected (USB), no address yet (DHCP)" :
                      net_state == 2 ? "Network: cable connected, no address yet (DHCP)" :
                      net_state == 1 ? "Network: cable unplugged / no link" : "Network: no supported network card");
        set_tip(t, mx);
        return;
    }
    if (mx >= W - TRAY_W + TC_LANG + TC_NET) {                /* ধাপ ৩৩খ */
        char tip[96];
        if (snd_vol < 0) snprintf(tip, sizeof(tip), "Sound: no sound card driver (help sound)");
        else if (snd_vol == 0) snprintf(tip, sizeof(tip), "Sound: muted%s - click to unmute", snd_hp ? " (headphones)" : "");
        else snprintf(tip, sizeof(tip), "Sound: %d%%%s - click to mute, wheel = louder/softer", snd_vol,
                      snd_hp ? " (headphones)" : "");   /* ধাপ ৩৯ঙ: হেডফোনে বাজছে */
        set_tip(tip, mx);
        return;
    }
    set_tip("", 0);
}

/* মাউস-তীর (12x19) — সবশেষে আঁকা */
static const char *const arrow[] = {
    "#           ", "##          ", "#.#         ", "#..#        ", "#...#       ",
    "#....#      ", "#.....#     ", "#......#    ", "#.......#   ", "#........#  ",
    "#.........# ", "#..........#", "#......#####", "#...#..#    ", "#..# #..#   ",
    "#.#  #..#   ", "##    #..#  ", "      #..#  ", "       ##   "
};

/* ধাপ ২৭ক: ছোট বার্তা (screenshot সেভ হলো) — প্যানেলের নিচে ডানে, ৪ সেকেন্ড */
static char osd[200];
static long osd_until;
static int shot_nocursor;

static void osd_rect(int *x, int *y, int *w, int *h)
{
    *w = gfx_text_width(NULL, osd) + 20;
    *h = 26;
    *x = W - *w - 8;
    *y = PANEL_H + 8;
}

static void draw_osd(void)
{
    int x, y, w, h;
    if (!osd[0]) return;
    osd_rect(&x, &y, &w, &h);
    ui_panel(S, x, y, w, h, T->face, 1);
    gfx_text(S, NULL, x + 10, y + 5, osd, T->text);
}

static void set_osd(const char *t)
{
    int x, y, w, h;
    if (osd[0]) { osd_rect(&x, &y, &w, &h); damage(x, y, w, h); }
    snprintf(osd, sizeof(osd), "%s", t);
    osd_until = now_ms() + 4000;
    if (osd[0]) { osd_rect(&x, &y, &w, &h); damage(x, y, w, h); }
}

/* ---------- ধাপ ৪২y: পর্দা লক ----------
 * লক করে rozlogin (root, আমাদের বাবা): fd ROZ_LOCKFD-তে 'L' পাঠালেই সে কার্নেলকে দিয়ে পর্দা-কীবোর্ড-মাউস সরিয়ে লক পর্দা আনে। পারলে কিছু
 * বলে না (আমরা চলতেই থাকি, লুকানো কপিতে আঁকি), না পারলে 'E'। lock_after মিনিট (নিজের rozos.conf) কিছু না ছুঁলে নিজে থেকে। */
static int lock_fd = -1, lock_min, lock_idle;
static long last_input;

static void lock_setup(void)
{
    const char *e = getenv("ROZ_LOCKFD");
    last_input = now_ms();
    if (!e) return;
    lock_fd = atoi(e);
    unsetenv("ROZ_LOCKFD");
    if (lock_fd < 3 || fcntl(lock_fd, F_SETFD, FD_CLOEXEC) < 0) lock_fd = -1;
    else fcntl(lock_fd, F_SETFL, O_NONBLOCK);
}

static void lock_now(int idle)
{
    if (exit_pending) return;
    if (lock_fd < 0) {
        if (!idle) set_osd("Nothing to lock: you did not sign in (Start > System > Set up my account)");
        return;
    }
    if (menu_open) open_menu(0);
    if (srch_open) srch_show(0);
    if (ctx_open) ctx_close();
    super_down = shift_down = 0;
    lock_idle = idle;
    last_input = now_ms();
    if (write(lock_fd, "L", 1) != 1 && !idle) set_osd("The screen could not be locked");
}

static void lock_tick(void)                      /* সেকেন্ডে একবার */
{
    char ch;
    if (lock_fd < 0) return;
    while (read(lock_fd, &ch, 1) == 1) if (ch == 'E') {
        if (!lock_idle) set_osd("The screen could not be locked");
        else if (lock_min > 0) last_input = now_ms() - (lock_min * 60 - 30) * 1000L;      /* যেমন অনুমতির জানালা খোলা: ৩০ সেকেন্ড পরে আবার */
    }
    /* পুরো-পর্দার জানালা (ভিডিও, খেলা) থাকলে নিজে থেকে নয় */
    if (lock_min > 0 && fs_window() < 0 && now_ms() - last_input > lock_min * 60000L) lock_now(1);
}

/* ধাপ ৩৮ঠ: USB ড্রাইভ লাগানো/খোলা — mount তালিকা সেকেন্ডে একবার দেখে ছোট বার্তা (Files নিজে হালনাগাদ হয়)।
 * প্রথমবার শুধু মনে রাখা (বুটে আগে থেকে লাগানো ড্রাইভের বার্তা নয়) */
static void usb_mount_watch(void)
{
    static char prev[1024];
    static int primed;
    static long last;
    static char mb[4096];
    char cur[1024], msg[200];
    char *line, *save;
    long n, t = now_ms();
    size_t cl = 0;
    if (t - last < 1000) return;
    last = t;
    n = rozos_mounts(mb, sizeof(mb) - 1);
    if (n < 0) return;
    mb[n] = '\0';
    cur[0] = '\0';
    msg[0] = '\0';
    for (line = strtok_r(mb, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char dev[32], mp[96], fs[16], kind[16] = "-", label[48] = "-";
        if (sscanf(line, "%31s %95s %15s %15s %47[^\n]", dev, mp, fs, kind, label) < 3 || (strcmp(kind, "usb") && strcmp(kind, "cd"))) continue;   /* ৪১ল: CD/DVD-ও */
        if (!strncmp(mp, "/mnt/", 5) && cl + strlen(mp) + 2 < sizeof(cur)) {
            cl += (size_t)snprintf(cur + cl, sizeof(cur) - cl, "%s\n", mp);
            if (primed && !strstr(prev, mp))
            {
                char nm[96];                     /* ধাপ ৩৮ড: "JetFlash Transcend 4GB (USB)" */
                ui_disk_name(dev, mp, fs, kind, label, nm, sizeof(nm));
                snprintf(msg, sizeof(msg), "%s: %s - %s (Files > This PC)", !strcmp(kind, "cd") ? "Disc inserted" : "USB drive connected", nm, mp);
            }
        }
    }
    if (primed && !msg[0]) {                     /* কোনটা চলে গেল */
        char tmp[1024], *l2, *s2;
        snprintf(tmp, sizeof(tmp), "%s", prev);
        for (l2 = strtok_r(tmp, "\n", &s2); l2; l2 = strtok_r(NULL, "\n", &s2))
            if (!strstr(cur, l2)) { snprintf(msg, sizeof(msg), "%s removed: %s", !strncmp(l2, "/mnt/cd", 7) ? "Disc" : "USB drive", l2); break; }
    }
    if (msg[0]) set_osd(msg);
    snprintf(prev, sizeof(prev), "%s", cur);
    primed = 1;
}

enum { DRAG_NONE, DRAG_MOVE, DRAG_RESIZE, DRAG_CONTENT, DRAG_TBUTTON, DRAG_DND };
static int drag, drag_win = -1, drag_dx, drag_dy, drag_btn;

/* ধাপ ৪০থ: অ্যাপের চাওয়া চেহারা (gfx_set_cursor)। '#' কালো, '.' সাদা, ফাঁকা = স্বচ্ছ; hx, hy = ঠিক কোন
 * পিক্সেলটা "মাউসের জায়গা" */
static const char *const cur_size_we[] = {
    "    ###       ###    ",
    "   ##.#       #.##   ",
    "  ##..#       #..##  ",
    " ##...#       #...## ",
    "##....#########....##",
    "#...................#",
    "##....#########....##",
    " ##...#       #...## ",
    "  ##..#       #..##  ",
    "   ##.#       #.##   ",
    "    ###       ###    ",
};
static const char *const cur_size_ns[] = {
    "    ###    ",
    "   ##.##   ",
    "  ##...##  ",
    " ##.....## ",
    "##.......##",
    "#.........#",
    "#####.#####",
    "    #.#    ",
    "    #.#    ",
    "    #.#    ",
    "    #.#    ",
    "    #.#    ",
    "    #.#    ",
    "    #.#    ",
    "#####.#####",
    "#.........#",
    "##.......##",
    " ##.....## ",
    "  ##...##  ",
    "   ##.##   ",
    "    ###    ",
};
static const char *const cur_size_nwse[] = {
    "#########        ",
    "#.......#        ",
    "#......##        ",
    "#.....##         ",
    "#....##          ",
    "#...#.##         ",
    "#..###.##        ",
    "#.## ##.##       ",
    "###   ##.##   ###",
    "       ##.## ##.#",
    "        ##.###..#",
    "         ##.#...#",
    "          ##....#",
    "         ##.....#",
    "        ##......#",
    "        #.......#",
    "        #########",
};
static const char *const cur_size_nesw[] = {
    "        #########",
    "        #.......#",
    "        ##......#",
    "         ##.....#",
    "          ##....#",
    "         ##.#...#",
    "        ##.###..#",
    "       ##.## ##.#",
    "###   ##.##   ###",
    "#.## ##.##       ",
    "#..###.##        ",
    "#...#.##         ",
    "#....##          ",
    "#.....##         ",
    "#......##        ",
    "#.......#        ",
    "#########        ",
};
static const char *const cur_move[] = {
    "         ###         ",
    "        ##.##        ",
    "       ##...##       ",
    "      ##.....##      ",
    "      #.......#      ",
    "      ####.####      ",
    "   ###   #.#   ###   ",
    "  ##.#   #.#   #.##  ",
    " ##..#   #.#   #..## ",
    "##...#####.#####...##",
    "#...................#",
    "##...#####.#####...##",
    " ##..#   #.#   #..## ",
    "  ##.#   #.#   #.##  ",
    "   ###   #.#   ###   ",
    "      ####.####      ",
    "      #.......#      ",
    "      ##.....##      ",
    "       ##...##       ",
    "        ##.##        ",
    "         ###         ",
};
static const char *const cur_cross[] = {
    "        ###        ",
    "        #.#        ",
    "        #.#        ",
    "        #.#        ",
    "        #.#        ",
    "        #.#        ",
    "        #.#        ",
    "        #.#        ",
    "###################",
    "#.......#.#.......#",
    "###################",
    "        #.#        ",
    "        #.#        ",
    "        #.#        ",
    "        #.#        ",
    "        #.#        ",
    "        #.#        ",
    "        #.#        ",
    "        ###        ",
};
static const char *const cur_no[] = {
    "       #####       ",
    "    ####...####    ",
    "   ##.........##   ",
    "  ##...........##  ",
    " ##....#####....## ",
    " #.....##  ##....# ",
    " #......##  ##...# ",
    "##..##...##  ##..##",
    "#...###...##  #...#",
    "#...# ##...## #...#",
    "#...#  ##...###...#",
    "##..##  ##...##..##",
    " #...##  ##......# ",
    " #....##  ##.....# ",
    " ##....#####....## ",
    "  ##...........##  ",
    "   ##.........##   ",
    "    ####...####    ",
    "       #####       ",
};
static const char *const cur_text[] = {
    " ####### ",
    " #..#..# ",
    " ###.### ",
    "   #.#   ",
    "   #.#   ",
    "   #.#   ",
    "   #.#   ",
    "   #.#   ",
    "   #.#   ",
    "   #.#   ",
    "   #.#   ",
    "   #.#   ",
    "   #.#   ",
    "   #.#   ",
    " ###.### ",
    " #..#..# ",
    " ####### ",
};
static const char *const cur_hand[] = {
    "     ##         ",
    "    #..#        ",
    "    #..#        ",
    "    #..#        ",
    "    #..###      ",
    "    #..#..###   ",
    "    #..#..#..## ",
    " ## #..#..#..#.#",
    "#..##........#.#",
    "#...#........#.#",
    " #..#..........#",
    "  #............#",
    "  #...........# ",
    "   #..........# ",
    "    #........#  ",
    "    #........#  ",
    "    ##########  ",
};
static const char *const cur_wait[] = {
    "#############",
    "#...........#",
    "#############",
    " #.........# ",
    " #.#######.# ",
    " #..#####..# ",
    "  #..###..#  ",
    "   #..#..#   ",
    "    #...#    ",
    "   #..#..#   ",
    "  #...#...#  ",
    " #...###...# ",
    " #..#####..# ",
    " #.#######.# ",
    "#############",
    "#...........#",
    "#############",
};
static const struct { const char *const *px; int w, h, hx, hy; } cursors[GFX_CURSOR_COUNT] = {
    [GFX_CURSOR_ARROW]     = { arrow, 12, 19, 0, 0 },
    [GFX_CURSOR_SIZE_WE] = { cur_size_we, 21, 11, 10, 5 },
    [GFX_CURSOR_SIZE_NS] = { cur_size_ns, 11, 21, 5, 10 },
    [GFX_CURSOR_SIZE_NWSE] = { cur_size_nwse, 17, 17, 8, 8 },
    [GFX_CURSOR_SIZE_NESW] = { cur_size_nesw, 17, 17, 8, 8 },
    [GFX_CURSOR_MOVE] = { cur_move, 21, 21, 10, 10 },
    [GFX_CURSOR_CROSS] = { cur_cross, 19, 19, 9, 9 },
    [GFX_CURSOR_NO] = { cur_no, 19, 19, 9, 9 },
    [GFX_CURSOR_TEXT] = { cur_text, 9, 17, 4, 8 },
    [GFX_CURSOR_HAND] = { cur_hand, 16, 17, 5, 0 },
    [GFX_CURSOR_WAIT] = { cur_wait, 13, 17, 6, 8 },
    [GFX_CURSOR_HIDDEN]    = { arrow, 0, 0, 0, 0 },
};
static int cur_shape, cur_x, cur_y;                  /* এখন পর্দায় যা আঁকা */

static int window_at(int x, int y);

/* মাউসের নিচের জানালা যা চেয়েছে; ফিতা, কিনারা, প্যানেল, মেনু আর টানার সময় সাধারণ তীর */
static int cursor_wanted(void)
{
    int i = drag == DRAG_CONTENT ? drag_win : drag == DRAG_NONE ? window_at(mx, my) : -1;
    const struct window *w;
    if (i < 0 || !wins[i].used || wins[i].cursor == GFX_CURSOR_ARROW) return GFX_CURSOR_ARROW;
    w = &wins[i];
    if (drag == DRAG_CONTENT) return w->cursor;      /* লেখা বাছতে বাছতে জানালার বাইরে গেলেও একই */
    if (menu_open || srch_open || ctx_open || exit_prompt) return GFX_CURSOR_ARROW;
    if (mx < w->x || my < w->y || mx >= w->x + w->w || my >= w->y + w->h) return GFX_CURSOR_ARROW;
    return w->cursor;
}

/* আঁকার আগে: জায়গা বা চেহারা বদলালে আগেরটা আর নতুনটা — দুই জায়গাই আবার আঁকা */
static void cursor_update(void)
{
    int s = cursor_wanted();
    if (s == cur_shape && mx == cur_x && my == cur_y) return;
    damage(cur_x - cursors[cur_shape].hx, cur_y - cursors[cur_shape].hy, cursors[cur_shape].w, cursors[cur_shape].h);
    cur_shape = s;
    cur_x = mx;
    cur_y = my;
    damage(mx - cursors[s].hx, my - cursors[s].hy, cursors[s].w, cursors[s].h);
}

static void draw_cursor(void)
{
    int i, j, x0 = cur_x - cursors[cur_shape].hx, y0 = cur_y - cursors[cur_shape].hy;
    if (shot_nocursor) return;
    for (j = 0; j < cursors[cur_shape].h; j++)
        for (i = 0; i < cursors[cur_shape].w; i++) {
            char c = cursors[cur_shape].px[j][i];
            if (c == '#') gfx_pixel(S, x0 + i, y0 + j, GFX_BLACK);
            else if (c == '.') gfx_pixel(S, x0 + i, y0 + j, GFX_WHITE);
        }
}

/* ---------- ধাপ ৩৩ঞ: Drag and drop ----------
 * উৎস: অ্যাপ (WM_DRAG_START, বাঁ বোতাম চাপা অবস্থায়) বা ডেস্কটপের নিজের ফাইল/ফোল্ডারের আইকন।
 * পথের তালিকা ROZWM_DND_FILE-এ। টানার সময় কার্সরের পাশে নামের চিপ; ছাড়লে নিচের জানালায়
 * WM_DROP, ডেস্কটপে (বা ডেস্কটপের ফোল্ডার-আইকনে) ছাড়লে files --paste-list দিয়ে সরানো/কপি
 * (Ctrl = কপি, Shift = সরানো; না চাপলে একই ডিস্কে সরানো, অন্য ডিস্কে — /mnt/... — কপি)। */
static int dnd_src = -1, dnd_icon = -1, dnd_pend_icon = -1, dnd_px, dnd_py, dnd_jobs;
static char dnd_label[64];
#define DND_W 240
#define DND_H 26

static void dnd_damage_at(int x, int y) { damage(x + 8, y + 12, DND_W + 16, DND_H + 16); }   /* ছায়াসহ */

static void draw_dnd(void)
{
    char t[96];
    int tw, x = mx + 14, y = my + 18, w;
    if (drag != DRAG_DND) return;
    snprintf(t, sizeof(t), "%s%s", (mouse_mods & GFX_MOD_CTRL) ? "+ Copy: " : "", dnd_label);
    tw = gfx_text_width(NULL, t);
    while (tw + 34 > DND_W && strlen(t) > 4) {         /* লম্বা নাম — শেষে "..." (clip নয়: render-এর clip থাকে) */
        size_t l = strlen(t) - 4;
        while (l > 0 && (t[l] & 0xC0) == 0x80) l--;
        strcpy(t + l, "...");
        tw = gfx_text_width(NULL, t);
    }
    w = tw + 34;
    gfx_fill_rect_alpha(S, x + 2, y + 3, w, DND_H, GFX_RGBA(0, 0, 0, 60));
    gfx_fill_round_rect(S, x, y, w, DND_H, 6, T->face);
    gfx_round_rect(S, x, y, w, DND_H, 6, T->accent);
    ui_draw_icon(S, x + 6, y + 5, 16, "file", 'f');
    gfx_text(S, NULL, x + 26, y + 5, t, T->text);
}

static void render_rect(int x, int y, int w, int h)
{
    int i, fsw = fs_window();
    gfx_set_clip(S, x, y, w, h);
    if (fsw >= 0) {                              /* ধাপ ৩৬ঝ: পুরো-পর্দার জানালা — শুধু সেটাই (কার্সরও নয়) */
        gfx_surface src;
        src.w = wins[fsw].bw < W ? wins[fsw].bw : W; src.h = wins[fsw].bh < H ? wins[fsw].bh : H;      /* ৪২aw */
        src.stride = wins[fsw].bw; src.px = wins[fsw].px;
        if (src.w < W || src.h < H) gfx_fill_rect(S, x, y, w, h, 0x000000);
        src.clip_x = src.clip_y = 0; src.clip_w = src.w; src.clip_h = src.h; src.owns_pixels = 0;
        gfx_blit(S, 0, 0, &src, 0, 0, src.w, src.h);
        gfx_reset_clip(S);
        gfx_present_rect(x, y, w, h);
        return;
    }
    if (wallpaper) gfx_blit(S, 0, 0, wallpaper, 0, 0, -1, -1);
    else gfx_fill_rect(S, x, y, w, h, T->desktop);
    draw_icons();
    draw_band();                                 /* ধাপ ৩৮ঘ: টেনে বাছাইয়ের বাক্স */
    for (i = 0; i < nz; i++) {
        struct window *wn = &wins[zorder[i]];
        int ox, oy, ow, oh;
        if (wn->minimized) continue;
        outer_rect(wn, &ox, &oy, &ow, &oh);
        {                                         /* ধাপ ৩২ঘ: Modern-এর ছায়াও */
            int m = shadow_margin(wn);
            ox -= m; oy -= m; ow += 2 * m; oh += 2 * m + 2;
        }
        if (ox >= x + w || oy >= y + h || ox + ow <= x || oy + oh <= y) continue;
        draw_window(zorder[i]);
    }
    if (y < PANEL_H) draw_panel();
    if (y + h > H - TASK_H) draw_taskbar();
    draw_menu();
    draw_search();                               /* ধাপ ৩৬চ */
    draw_ctx();                                  /* ধাপ ১৯চ */
    draw_tooltip();                              /* ধাপ ২১ */
    draw_osd();                                  /* ধাপ ২৭ক */
    draw_exit_prompt();                          /* ধাপ ৩৪চ */
    draw_dnd();                                  /* ধাপ ৩৩ঞ */
    draw_cursor();
    gfx_reset_clip(S);
    gfx_present_rect(x, y, w, h);
}

/* ধাপ ২৭ক: Print Screen = পুরো পর্দা, Alt+Print Screen = সামনের উইন্ডো (কার্সর বাদ)
 * ধাপ ২৭ক-৩: rozwm শুধু ছবিটা তুলে /tmp-এ (মেমোরি — সাথে সাথে) রাখে; PNG বানানো, সেভ আর USB-তে
 * কপি করে পেছনের `screenshot --from` প্রসেস। আগে rozwm নিজে করত — পেনড্রাইভ ধীর বা খারাপ হলে
 * পুরো ডেস্কটপ আটকে যেত। শেষ হলে সে /tmp/.rozshot-N.res-এ ফল লেখে, rozwm সেটা দেখায়।
 * চেপে রাখলে কী বারবার আসে — ১.৫ সেকেন্ডে একটাই। */
static long shot_last_ms;
static int shot_seq, shot_wait[8], shot_nwait;

static void shot_poll(void)
{
    int i;
    for (i = 0; i < shot_nwait;) {
        char res[64], msg[200];
        FILE *f;
        snprintf(res, sizeof(res), "/tmp/.rozshot-%d.res", shot_wait[i]);
        f = fopen(res, "r");
        if (!f) { i++; continue; }
        msg[0] = 0;
        if (fgets(msg, sizeof(msg), f)) msg[strcspn(msg, "\r\n")] = 0;
        fclose(f);
        unlink(res);
        set_osd(msg[0] ? msg : "Screenshot saved");
        shot_wait[i] = shot_wait[--shot_nwait];
    }
}

static void take_screenshot(int window_only)
{
    int x = 0, y = 0, w = W, h = H, r = -1;
    char path[96] = "", cmd[200];
    gfx_surface *sub;
    long now = now_ms();
    if (shot_last_ms && now - shot_last_ms < 1500) { shot_last_ms = now; return; }
    shot_last_ms = now;
    if (window_only && focus >= 0 && wins[focus].used && !wins[focus].minimized) {
        outer_rect(&wins[focus], &x, &y, &w, &h);
        if (x < 0) { w += x; x = 0; }
        if (y < 0) { h += y; y = 0; }
        if (x + w > W) w = W - x;
        if (y + h > H) h = H - y;
    }
    if (osd[0]) { osd[0] = 0; }                    /* আগের বার্তা ছবিতে না আসে */
    shot_nocursor = 1;
    render_rect(0, 0, W, H);
    shot_nocursor = 0;
    sub = w > 0 && h > 0 ? gfx_surface_new(w, h) : NULL;
    if (sub) {
        FILE *f;
        int32_t hd[3];
        gfx_blit(sub, 0, 0, S, x, y, w, h);
        shot_seq++;
        snprintf(path, sizeof(path), "/tmp/.rozshot-%d-%d.raw", (int)getpid(), shot_seq);
        f = roz_private(path);                       /* ধাপ ৪২ত: পর্দার ছবি শুধু নিজের */
        if (f) {
            int row;
            hd[0] = 0x48535a52;                          /* "RZSH" */
            hd[1] = w;
            hd[2] = h;
            r = fwrite(hd, sizeof(hd), 1, f) == 1 ? 0 : -1;
            for (row = 0; row < h && r == 0; row++)
                if (fwrite(sub->px + (size_t)row * sub->stride, 4, (size_t)w, f) != (size_t)w) r = -1;
            if (fclose(f) != 0) r = -1;
        }
        gfx_surface_free(sub);
    }
    dmg_full = 1;
    if (r == 0) {
        int id = (int)getpid() * 1000 + shot_seq % 1000;
        snprintf(cmd, sizeof(cmd), "exec screenshot --from %s --result /tmp/.rozshot-%d.res", path, id);
        spawn(cmd);
        if (shot_nwait < 8) shot_wait[shot_nwait++] = id;
        set_osd("Screenshot taken - saving...");
    } else {
        if (path[0]) unlink(path);
        set_osd("Screenshot could not be saved (/tmp is full?)");
    }
}

static void render(void)
{
    int i;
    cursor_update();                             /* ধাপ ৪০থ */
    if (dmg_full) {
        render_rect(0, 0, W, H);
    } else {
        for (i = 0; i < ndmg; i++) render_rect(dmg[i].x, dmg[i].y, dmg[i].w, dmg[i].h);
    }
    ndmg = 0;
    dmg_full = 0;
}

/* ---------- মাউস ---------- */

/* (DRAG_* আর drag — ধাপ ৩৩ঞ থেকে ওপরে, Drag and drop-এর আঁকার আগে) */
static long last_click_ms;
static int last_click_x, last_click_y;

static int window_at(int x, int y)
{
    int i;
    for (i = nz - 1; i >= 0; i--) {
        struct window *w = &wins[zorder[i]];
        int ox, oy, ow, oh;
        if (w->minimized) continue;
        outer_rect(w, &ox, &oy, &ow, &oh);
        if (x >= ox && x < ox + ow && y >= oy && y < oy + oh) return zorder[i];
    }
    return -1;
}

static void send_mouse(int idx, int type, int button_or_wheel)
{
    struct window *w = &wins[idx];
    uint32_t keep = msg_extra;
    msg_extra = (keep & 0xFF) | ((uint32_t)(mouse_mods & 0xFF) << 8);   /* ধাপ ২৭ক-৩: modifier সাথে */
    send_msg(w->cl, WM_MOUSE, (uint32_t)w->id, mx - w->x, my - w->y, mbuttons, button_or_wheel,
             (uint32_t)type, NULL);
    msg_extra = keep;
}

/* ---------- ধাপ ৩৩ঞ: Drag and drop — শুরু আর ছাড়া ---------- */
static void dnd_begin(int src_win, int src_icon, const char *label)
{
    if (drag == DRAG_DND) return;
    if (src_win >= 0 && !(drag == DRAG_CONTENT && drag_win == src_win && (mbuttons & GFX_BUTTON_LEFT))) return;
    drag = DRAG_DND;
    drag_win = -1;
    dnd_src = src_win;
    dnd_icon = src_icon;
    snprintf(dnd_label, sizeof(dnd_label), "%s", label && *label ? label : "item");
    dnd_damage_at(mx, my);
}

/* পথের "ডিস্ক" — /mnt/NAME/... হলে /mnt/NAME, নইলে "/" (একই ডিস্কে সরানো, অন্যটায় কপি) */
static void dnd_volume(const char *p, char *out, size_t n)
{
    if (!strncmp(p, "/mnt/", 5)) {
        const char *e = strchr(p + 5, '/');
        snprintf(out, n, "%.*s", e ? (int)(e - p) : (int)strlen(p), p);
    } else snprintf(out, n, "/");
}

static void dnd_to_folder(const char *dir)
{
    FILE *in = fopen(ROZWM_DND_FILE, "r"), *out;
    char line[1024], first[1024] = "", job[64], cmd[1400], v1[256], v2[256];
    int n = 0, copy;
    if (!in) return;
    snprintf(job, sizeof(job), "/tmp/.rozdnd-job-%d", ++dnd_jobs);
    if (!(out = fopen(job, "w"))) { fclose(in); return; }
    while (fgets(line, sizeof(line), in)) {
        size_t l;
        line[strcspn(line, "\r\n")] = '\0';
        if (!line[0]) continue;
        l = strlen(line);
        if (!strcmp(line, dir) || (!strncmp(dir, line, l) && dir[l] == '/')) continue;   /* নিজের ভেতরে নয় */
        {                                            /* একই ফোল্ডারেই আছে — কিছু করার নেই */
            const char *sl = strrchr(line, '/');
            if (sl && (size_t)(sl - line) == strlen(dir) && !strncmp(line, dir, strlen(dir))) continue;
            if (sl == line && !strcmp(dir, "/")) continue;
        }
        if (!n) {
            snprintf(first, sizeof(first), "%s", line);
            fprintf(out, "%s\n", "MODE");             /* পরে বদলানো হবে */
        }
        fprintf(out, "%s\n", line);
        n++;
    }
    fclose(in);
    fclose(out);
    if (!n) { unlink(job); return; }
    dnd_volume(first, v1, sizeof(v1));
    dnd_volume(dir, v2, sizeof(v2));
    copy = (mouse_mods & GFX_MOD_CTRL) ? 1 : (mouse_mods & GFX_MOD_SHIFT) ? 0 : strcmp(v1, v2) != 0;
    {                                                /* প্রথম লাইনে cut/copy (files --paste-এর clipboard-এর নিয়ম) */
        FILE *f = fopen(job, "r+");
        if (f) { fputs(copy ? "copy" : "cut ", f); fclose(f); }
    }
    snprintf(cmd, sizeof(cmd), "files --paste-list '%s' '%s'", job, dir);
    spawn(cmd);
}

static void dnd_drop(void)
{
    int idx = window_at(mx, my);
    damage(mx - 40, my - 40, DND_W + 80, DND_H + 80);
    if (my < PANEL_H || my >= H - TASK_H) return;                       /* প্যানেল/টাস্কবার — বাতিল */
    if (idx >= 0) {
        struct window *w = &wins[idx];
        if (mx >= w->x && mx < w->x + w->w && my >= w->y && my < w->y + w->h) {
            if (idx != focus) set_focus(idx);
            send_msg(w->cl, WM_DROP, (uint32_t)w->id, mx - w->x, my - w->y, mouse_mods & 0xFF, 0, 0, dnd_label);
        }
        return;
    }
    {
        int ic = icon_at(mx, my);
        if (ic >= NICONS && ic < nicons_total() && ic != dnd_icon && uicons[ic - NICONS].kind == UK_DIR)
            dnd_to_folder(uicons[ic - NICONS].path);
        else if (dnd_src >= 0)                       /* অ্যাপ থেকে খালি ডেস্কটপে */
            dnd_to_folder(DESKTOP_DIR);
    }
}

static void request_close(int idx)
{
    send_msg(wins[idx].cl, WM_CLOSE, (uint32_t)wins[idx].id, 0, 0, 0, 0, 0, NULL);
    if (!wins[idx].close_at) wins[idx].close_at = now_ms() + 3000;
}

/* ---------- ধাপ ৩৪চ: নিরাপদে বন্ধ / রিস্টার্ট / টেক্সট মোড ----------
 * আগে সাথে সাথে বের হতো (অ্যাপগুলো SIGTERM পেত) — না-সেভ করা লেখা হারাত। এখন প্রতিটা জানালাকে [X]-এর
 * মতো বন্ধ হতে বলা হয়: সাড়া না দিলে ৩ সেকেন্ডে জোর করে (আগের নিয়ম), "Save changes?" জিজ্ঞেস করলে
 * ইউজারের উত্তরের অপেক্ষা। সব জানালা গেলে বের হওয়া; তারপর /bin/poweroff বাকি প্রসেস নিরাপদে থামায়।
 * ৮ সেকেন্ডেও জানালা থাকলে প্রশ্ন: "তবুও বন্ধ" (Enter) / "বাতিল" (Esc)। */
#define EXIT_W 470
#define EXIT_H 150
static int nwins_open(void)
{
    int i, n = 0;
    for (i = 0; i < MAXWIN; i++) if (wins[i].used) n++;
    return n;
}

static void exit_rect(int *x, int *y) { *x = (W - EXIT_W) / 2; *y = PANEL_H + 40; }   /* ওপরে — অ্যাপের "Save?" মাঝে থাকে */
static void exit_btn_rect(int b, int *x, int *y, int *w, int *h)
{
    int ex, ey;
    exit_rect(&ex, &ey);
    *w = b ? 100 : 170; *h = 28;
    *x = b ? ex + EXIT_W - 16 - 100 : ex + EXIT_W - 16 - 100 - 10 - 170;
    *y = ey + EXIT_H - 16 - 28;
}

static void begin_exit(char action)
{
    int i;
    if (menu_open) open_menu(0);
    if (exit_pending) return;
    if (!nwins_open()) { exit_action = action; running = 0; return; }
    exit_pending = action;
    exit_t0 = now_ms();
    exit_prompt = 0;
    for (i = 0; i < MAXWIN; i++) if (wins[i].used) request_close(i);
    set_osd(action == 'p' ? "Shutting down - closing programs..." : action == 'r' ? "Restarting - closing programs..."
                          : action == 's' ? "Signing out - closing programs..."
                          : "Closing programs...");
}

static void exit_answer(int go)
{
    int x, y;
    exit_rect(&x, &y);
    damage(x, y, EXIT_W, EXIT_H);
    exit_prompt = 0;
    if (go) { exit_action = exit_pending; running = 0; }   /* বাকিদের shutdown_clients থামায় */
    else { exit_pending = 0; set_osd("Cancelled"); }
}

static void draw_exit_prompt(void)
{
    int x, y, i, k = 0, b;
    char line[160] = "";
    if (!exit_prompt) return;
    exit_rect(&x, &y);
    ui_panel(S, x, y, EXIT_W, EXIT_H, T->face, 1);
    gfx_text(S, NULL, x + 16, y + 14, "Some programs are still open:", T->text);
    for (i = 0; i < MAXWIN && k < 3; i++) {
        if (!wins[i].used) continue;
        if (k) strncat(line, ", ", sizeof(line) - strlen(line) - 1);
        strncat(line, wins[i].title, sizeof(line) - strlen(line) - 1);
        k++;
    }
    if (nwins_open() > 3) strncat(line, " ...", sizeof(line) - strlen(line) - 1);
    gfx_set_clip(S, x + 16, y + 38, EXIT_W - 32, 20);
    gfx_text(S, NULL, x + 16, y + 40, line, T->text_dim);
    gfx_reset_clip(S);
    gfx_text(S, NULL, x + 16, y + 66, "Unsaved work in them may be lost.", T->text);
    for (b = 0; b < 2; b++) {
        int bx, by, bw, bh, hov, tw;
        const char *t = b ? "Cancel" : exit_pending == 'p' ? "Shut down anyway" : exit_pending == 'r' ? "Restart anyway"
                      : exit_pending == 's' ? "Sign out anyway"
                                                                                    : "Close anyway";
        exit_btn_rect(b, &bx, &by, &bw, &bh);
        hov = mx >= bx && mx < bx + bw && my >= by && my < by + bh;
        ui_button(S, bx, by, bw, bh, NULL, hov ? UI_HOVER : UI_NORMAL);
        if (!b) gfx_rect(S, bx - 2, by - 2, bw + 4, bh + 4, T->accent);   /* Enter-এর বোতাম */
        tw = gfx_text_width(NULL, t);
        gfx_text(S, NULL, bx + (bw - tw) / 2, by + 6, t, T->text);
    }
}

/* প্রশ্নের ওপরে মাউস: 1 = নেওয়া হলো (প্রশ্ন খোলা থাকলে বাকি ডেস্কটপে ক্লিক যায় না) */
static int exit_mouse(int type)
{
    int b, x, y;
    if (!exit_prompt) return 0;
    exit_rect(&x, &y);
    damage(x, y, EXIT_W, EXIT_H);
    if (type == GFX_EV_MOUSE_UP) {
        for (b = 0; b < 2; b++) {
            int bx, by, bw, bh;
            exit_btn_rect(b, &bx, &by, &bw, &bh);
            if (mx >= bx && mx < bx + bw && my >= by && my < by + bh) { exit_answer(!b); break; }
        }
    }
    return 1;
}

/* প্রতি ঘুরে: সব জানালা বন্ধ হলো কিনা, না হলে ৮ সেকেন্ড পরে প্রশ্ন */
static void exit_check(void)
{
    if (!exit_pending || !running) return;
    if (!nwins_open()) { exit_action = exit_pending; running = 0; return; }
    if (!exit_prompt && now_ms() - exit_t0 > 8000) {
        int x, y;
        exit_prompt = 1;
        exit_rect(&x, &y);
        damage(x, y, EXIT_W, EXIT_H);
    }
}

static void fit_buffer(struct window *w)          /* ধাপ ৪২aw: বড় পর্দায় পুরোনো জানালা যতটা পারে ততটাই */
{
    if (w->w > w->bw) w->w = w->bw;
    if (w->h > w->bh) w->h = w->bh;
}

static void toggle_max(int idx)
{
    struct window *w = &wins[idx];
    damage_window(w);
    if (w->fixed) return;
    if (w->maximized) {
        w->x = w->sx; w->y = w->sy; w->w = w->sw; w->h = w->sh;
        w->maximized = 0;
    } else {
        w->sx = w->x; w->sy = w->y; w->sw = w->w; w->sh = w->h;
        w->x = BORDER;
        w->y = work_top() + TH(w) + BORDER;
        w->w = W - 2 * BORDER;
        w->h = work_bottom() - w->y - BORDER;
        fit_buffer(w);
        w->maximized = 1;
    }
    damage_window(w);
    send_msg(w->cl, WM_RESIZE, (uint32_t)w->id, w->w, w->h, w->maximized, 0, 0, NULL);   /* ৩৮ঞ: c = বড় করা */
}

/* ধাপ ৩৮ঞ: অ্যাপের আঁকা শিরোনাম-ফিতা টানা — বড় অবস্থায় আগের মাপে ফিরে কার্সরের নিচে, তারপর সাধারণ সরানো */
/* ধাপ ৩৮ঞ: app-আঁকা শিরোনাম টানা। প্রথম চাপে rozwm টানা ধরে নেয়, তাই app দুবার-চাপ দেখে না —
 * দুবার-চাপ (৪৫০ ms, ৬ px-এর মধ্যে) এখানেই ধরা হয়। বড় জানালা চাপেই ছোট হয় না, ৪ px সরালে তবে। */
static int wa_last_win = -1, wa_sx, wa_sy;
static unsigned press_seq, wa_seq;               /* একই চাপে দুবার WA_MOVE এলে দুবার-চাপ নয় */
static long wa_last_t;
static void winact_unmax_drag(int i)
{
    struct window *w = &wins[i];
    int fx = w->w ? (mx - w->x) * 1000 / w->w : 500;
    toggle_max(i);
    damage_window(w);
    w->x = mx - w->w * fx / 1000;
    w->y = my - 12;
    clamp_window(w);
    damage_window(w);
    drag_dx = mx - w->x;
    drag_dy = my - w->y;
}

static void winact_move(int i)
{
    struct window *w = &wins[i];
    long t = now_ms();
    if (wa_last_win == wins[i].id && press_seq == wa_seq) return;   /* একই চাপ */
    if (wa_last_win == wins[i].id && t - wa_last_t < 450 && abs(mx - wa_sx) < 6 && abs(my - wa_sy) < 6) {
        wa_last_t = 0; wa_seq = press_seq;       /* একই চাপের পরের WA_MOVE উপেক্ষা */
        if (!w->fixed) toggle_max(i);
        return;
    }
    wa_last_win = wins[i].id; wa_last_t = t; wa_sx = mx; wa_sy = my; wa_seq = press_seq;
    if (mbuttons & 1) { drag = DRAG_MOVE; drag_win = i; drag_dx = mx - w->x; drag_dy = my - w->y; }
}

static void minimize(int idx)
{
    damage_window(&wins[idx]);
    wins[idx].minimized = 1;
    if (focus == idx) {
        int i, best = -1;
        for (i = 0; i < nz; i++) if (zorder[i] != idx && !wins[zorder[i]].minimized) best = zorder[i];
        if (best >= 0) set_focus(best);
        else {
            send_msg(wins[idx].cl, WM_FOCUS, (uint32_t)wins[idx].id, 0, 0, 0, 0, 0, NULL);
            focus = -1;
        }
    }
    damage(0, 0, W, PANEL_H);
    damage(0, H - TASK_H, W, TASK_H);
}

static void pin_launch(int p)
{
    if (!pins[p].cmd) spawn_terminal(NULL, 0);
    else spawn(pins[p].cmd);
}

/* ধাপ ২১: পিনে ক্লিক — না চললে চালু; একটাই সামনে থাকলে ছোট; নইলে পরেরটা সামনে */
static void pin_click(int p, int right)
{
    int i, list[MAXWIN], n = 0, cur = -1;
    if (right) { pin_launch(p); return; }
    for (i = 0; i < MAXWIN; i++)
        if (wins[i].used && win_pin(i) == p) {
            if (i == focus && !wins[i].minimized) cur = n;
            list[n++] = i;
        }
    if (!n) { pin_launch(p); return; }
    if (cur >= 0 && n == 1) { minimize(list[0]); return; }
    i = list[cur >= 0 ? (cur + 1) % n : 0];
    if (wins[i].minimized && modern()) wins[i].anim_t0 = now_ms();   /* ধাপ ৩২চ */
    wins[i].minimized = 0;
    set_focus(i);
}

/* ---------- ধাপ ৩৬চ: Windows 11-এর মতো খোঁজার প্যানেল (Modern-এর taskbar-এর Search বাক্স) ----------
 * বাক্সে ক্লিক = বাক্সেই কার্সর, টাইপ করলে ওপরে আলাদা প্যানেল: বাঁয়ে "Best match", Apps, Files (/home-এর
 * নাম মেলে এমন ফাইল/ফোল্ডার), ডানে বাছাই করাটার বড় আইকন আর Open। ওপর/নিচ = বাছাই, Enter = খোলা,
 * Esc বা বাইরে ক্লিক = বন্ধ। খালি থাকলে "Top apps"। Start-এর নিজের খোঁজার ঘর আগের মতোই থাকে। */
#define SR_MAX   40
#define SR_ROW   34
#define FIDX_MAX 4000
struct sres { int kind, app; char path[256]; int isdir, score; char snip[100]; };   /* kind 0 = অ্যাপ, 1 = ফাইল, 2 = ফোল্ডার, 3 = অর্থে মেলা (৩৭ঘ) */
static struct sres sr[SR_MAX];
static int sr_n, sr_sel, sr_top, srch_x, srch_y, srch_w, srch_h;
static int fidx_step(int budget_ms);
static char *fidx[FIDX_MAX];
static unsigned char fidx_dir[FIDX_MAX];
static int fidx_n;
static long fidx_ms;
static gfx_surface *srch_acr;

/* ধাপ ৩৭ঘ: অর্থ দিয়ে খোঁজা — লেখা থামার ~০.৭ সেকেন্ড পরে পেছনে `rozsearch search --plain` (llama প্যাকেজ);
 * ফল পাইপে আসে, rozwm আটকায় না। নামে মেলাগুলোর পরে "By meaning" দলে। */
#define SEM_MAX 6
static struct sres sem[SEM_MAX];
static int sem_n, sem_fd = -1, sem_len;
static pid_t sem_pid;
static long sem_due, sem_t0;
static char sem_q[48], sem_buf[4096], sem_msg[120];

static void sem_cancel(void)
{
    if (sem_fd >= 0) { close(sem_fd); sem_fd = -1; }
    if (sem_pid > 0) { kill(sem_pid, SIGKILL); sem_pid = 0; }        /* বাকিটা waitpid(-1)-এ */
    sem_due = 0;
}

static void sem_start(void)
{
    int pfd[2];
    pid_t pid;
    sem_due = 0;
    if (access("/usr/bin/rozsearch", X_OK) != 0) { sem_msg[0] = 0; return; }   /* ইঞ্জিন বসানো নেই — চুপচাপ */
    if (pipe(pfd) < 0) return;
    pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return; }
    if (pid == 0) {
        int fd;
        setsid();
        dup2(pfd[1], 1);
        fd = open("/dev/null", O_RDWR);
        if (fd >= 0) { dup2(fd, 0); dup2(fd, 2); }
        for (fd = 3; fd < 256; fd++) close(fd);     /* ধাপ ৪০ছ */
        setenv("ROZWM_SERVER", "0", 1);
        execl("/usr/bin/rozsearch", "rozsearch", "search", "--plain", "-n", "6", "--", sq, (char *)NULL);
        _exit(127);
    }
    close(pfd[1]);
    fcntl(pfd[0], F_SETFL, fcntl(pfd[0], F_GETFL) | O_NONBLOCK);
    sem_fd = pfd[0];
    sem_pid = pid;
    sem_len = 0;
    sem_n = 0;
    sem_msg[0] = 0;
    sem_t0 = now_ms();
    snprintf(sem_q, sizeof(sem_q), "%s", sq);
}

static void sem_parse(void)
{
    char *line = sem_buf, *nl;
    sem_buf[sem_len] = 0;
    while ((nl = strchr(line, '\n'))) {
        char *f[4] = { line, NULL, NULL, NULL }, *c;
        int k = 1;
        *nl = 0;
        for (c = line; *c && k < 4; c++) if (*c == '\t') { *c = 0; f[k++] = c + 1; }
        if (f[0][0] == 'R' && k >= 3 && sem_n < SEM_MAX && f[2][0] == '/') {
            struct stat st;
            struct sres *r = &sem[sem_n];
            memset(r, 0, sizeof(*r));
            r->kind = 3; r->app = -1;
            r->score = atoi(f[1]);
            snprintf(r->path, sizeof(r->path), "%s", f[2]);
            snprintf(r->snip, sizeof(r->snip), "%s", k >= 4 ? f[3] : "");
            r->isdir = stat(r->path, &st) == 0 && S_ISDIR(st.st_mode);
            sem_n++;
        } else if (f[0][0] == 'I' && k >= 2) {
            snprintf(sem_msg, sizeof(sem_msg), "%s", f[1]);
        } else if (f[0][0] == 'E' && k >= 3) {
            if (!strcmp(f[1], "nomodel")) snprintf(sem_msg, sizeof(sem_msg), "Search by meaning needs the search model: rozai pull embeddinggemma");
            else if (!strcmp(f[1], "noengine")) snprintf(sem_msg, sizeof(sem_msg), "Search by meaning: the AI engine could not start");
            else snprintf(sem_msg, sizeof(sem_msg), "%s", f[2]);
        }
        line = nl + 1;
    }
}

/* প্রতি ঘুরে: 1 = ফল এল (তালিকা নতুন করে) */
static int sem_poll(void)
{
    long t = now_ms();
    if (sem_due && t >= sem_due && sem_fd < 0) sem_start();
    if (sem_fd < 0) return 0;
    for (;;) {
        ssize_t n = read(sem_fd, sem_buf + sem_len, sizeof(sem_buf) - 1 - (size_t)sem_len);
        if (n > 0) { sem_len += (int)n; if (sem_len >= (int)sizeof(sem_buf) - 1) n = 0; else continue; }
        if (n == 0) {                                              /* শেষ */
            close(sem_fd);
            sem_fd = -1;
            sem_pid = 0;
            sem_parse();
            return 1;
        }
        break;                                                     /* এখনো আসছে (EAGAIN) */
    }
    if (t - sem_t0 > 30000) {                                      /* খুব দেরি — থামা */
        sem_cancel();
        snprintf(sem_msg, sizeof(sem_msg), "Search by meaning took too long");
        return 1;
    }
    return 0;
}

/* ফাইলের তালিকা অল্প অল্প করে (প্রতি ঘুরে ~১০ ms) — প্যানেল সাথে সাথে খোলে, ফাইলের ফল পরে আসতে থাকে */
#define FQ_MAX 700
static char *fq[FQ_MAX];
static unsigned char fq_depth[FQ_MAX];
static int fq_n, fq_dirs;

static void fidx_build(void)                          /* ৩০ সেকেন্ডের পুরোনো হলে নতুন করে শুরু */
{
    int i;
    if (fq_n || (fidx_n && now_ms() - fidx_ms < 30000)) return;
    for (i = 0; i < fidx_n; i++) free(fidx[i]);
    fidx_n = 0;
    fq_dirs = 0;
    fq[0] = strdup(roz_home(""));
    fq_depth[0] = 0;
    fq_n = fq[0] ? 1 : 0;
}

/* 1 = নতুন ফাইল যোগ হলো */
static int fidx_step(int budget_ms)
{
    long end = now_ms() + budget_ms;
    int added = 0;
    while (fq_n && now_ms() < end && fidx_n < FIDX_MAX) {
        char *dir = fq[--fq_n];
        int depth = fq_depth[fq_n];
        DIR *d = opendir(dir);
        struct dirent *e;
        fq_dirs++;
        while (d && (e = readdir(d)) && fidx_n < FIDX_MAX) {
            char p[256];
            int isdir;
            if (e->d_name[0] == '.') continue;             /* লুকানো (আর . ..) বাদ */
            if ((int)strlen(dir) + (int)strlen(e->d_name) + 2 > (int)sizeof(p)) continue;
            snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
            isdir = e->d_type == DT_DIR;
            if (e->d_type == 0) { struct stat st; isdir = stat(p, &st) == 0 && S_ISDIR(st.st_mode); }
            fidx[fidx_n] = strdup(p);
            if (!fidx[fidx_n]) break;
            fidx_dir[fidx_n++] = (unsigned char)isdir;
            added = 1;
            if (isdir && depth < 5 && fq_n < FQ_MAX && fq_dirs < 600) {
                fq[fq_n] = strdup(p);
                if (fq[fq_n]) fq_depth[fq_n++] = (unsigned char)(depth + 1);
            }
        }
        if (d) closedir(d);
        free(dir);
    }
    if (fidx_n >= FIDX_MAX) while (fq_n) free(fq[--fq_n]);
    if (!fq_n) fidx_ms = now_ms();
    return added;
}

static int sq_match(const char *name, int *prefix)
{
    size_t a, b = (size_t)sq_len, ln = strlen(name);
    for (a = 0; a + b <= ln; a++)
        if (!strncasecmp(name + a, sq, b)) { *prefix = a == 0; return 1; }
    return 0;
}

static void srch_filter(void)
{
    int pass, i;
    sr_n = 0;
    sr_sel = 0;
    sr_top = 0;
    if (!sq_len) return;
    for (pass = 0; pass < 4 && sr_n < SR_MAX; pass++) {      /* অ্যাপ (শুরুতে মেলে) → অ্যাপ → ফাইল (শুরুতে) → ফাইল */
        if (pass < 2) {
            for (i = 0; i < napps && sr_n < SR_MAX; i++) {
                int pre;
                if (!sq_match(apps[i].name, &pre) || pre != (pass == 0)) continue;
                sr[sr_n].kind = 0; sr[sr_n].app = i; sr[sr_n].path[0] = 0; sr_n++;
            }
        } else {
            for (i = 0; i < fidx_n && sr_n < SR_MAX; i++) {
                const char *b = strrchr(fidx[i], '/');
                int pre;
                b = b ? b + 1 : fidx[i];
                if (!sq_match(b, &pre) || pre != (pass == 2)) continue;
                sr[sr_n].kind = fidx_dir[i] ? 2 : 1; sr[sr_n].app = -1;
                snprintf(sr[sr_n].path, sizeof(sr[sr_n].path), "%s", fidx[i]);
                sr_n++;
            }
        }
    }
    if (!strcmp(sem_q, sq)) {                                 /* ধাপ ৩৭ঘ: অর্থে মেলা — নামে আগেই পাওয়া গেলে বাদ */
        for (i = 0; i < sem_n && sr_n < SR_MAX; i++) {
            int k, dup = 0;
            for (k = 0; k < sr_n; k++) if (sr[k].kind && !strcmp(sr[k].path, sem[i].path)) dup = 1;
            if (!dup) sr[sr_n++] = sem[i];
        }
    }
}

static void srch_geometry(void)
{
    srch_w = W - 40 < 680 ? W - 40 : 680;
    srch_h = H - TASK_H - PANEL_H - 24 < 470 ? H - TASK_H - PANEL_H - 24 : 470;
    srch_x = (W - srch_w) / 2;
    srch_y = H - TASK_H - srch_h - 10;
}

static void srch_damage(void)
{
    menu_damage(srch_x, srch_y, srch_w, srch_h);
    damage(0, H - TASK_H, W, TASK_H);
}

static void srch_show(int on)
{
    if (srch_open) srch_damage();
    srch_open = on;
    if (srch_acr) { gfx_surface_free(srch_acr); srch_acr = NULL; }
    sem_cancel();                                             /* ধাপ ৩৭ঘ */
    sem_n = 0; sem_q[0] = 0; sem_msg[0] = 0;
    if (!on) return;
    if (menu_open) open_menu(0);
    set_tip("", 0);
    load_apps();
    fidx_build();
    sq_len = 0; sq[0] = 0;
    srch_filter();
    srch_geometry();
    srch_damage();
}

static const char *sr_name(const struct sres *r)
{
    const char *b;
    if (r->kind == 0) return apps[r->app].name;
    b = strrchr(r->path, '/');
    return b ? b + 1 : r->path;
}

static void sr_icon(const struct sres *r, int x, int y, int size)
{
    if (r->kind == 0) {
        const struct app *a = &apps[r->app];
        ui_draw_icon(S, x, y, size, a->icon, !strcmp(a->icon, "code") ? 'e' : !strcmp(a->icon, "files") ? 'f' : a->window ? 'g' : 't');
    } else {
        char k = 'd';
        const char *img = ui_file_icon(sr_name(r), r->kind == 2 || (r->kind == 3 && r->isdir), 0, &k);
        ui_draw_icon(S, x, y, size, img, k);
    }
}

static void srch_activate(int i)
{
    struct sres r;
    if (i < 0 || i >= sr_n) return;
    r = sr[i];
    srch_show(0);
    if (r.kind == 0) {
        app_start(r.app);
    } else if (r.kind == 3) open_by_type(r.path, r.isdir, !r.isdir && is_picture(r.path));   /* ৩৭ঘ */
    else open_by_type(r.path, r.kind == 2, r.kind == 1 && is_picture(r.path));
}

/* বাঁয়ের তালিকার k-তম সারির y (শিরোনাম "Best match"/"Apps"/"Files" বাদ দিয়ে); −1 = দেখা যায় না */
static int sr_row_y(int k)
{
    int y = srch_y + 56, i, lim = srch_y + srch_h - 10;
    for (i = sr_top; i < sr_n; i++) {
        if (i == sr_top || (i > sr_top && (i == 1 || sr[i].kind != sr[i - 1].kind || (sr[i].kind == 2) != (sr[i - 1].kind == 2))))
            y += 24;                                           /* দলের শিরোনাম */
        if (i == k) return y + SR_ROW <= lim ? y : -1;
        y += SR_ROW;
        if (i == 0 && sr_top == 0) y += 4;
    }
    return -1;
}

/* ধাপ ৩৭ঘ: লেখা w চওড়ায় ভেঙে (শব্দের ফাঁকে, UTF-8 না কেটে) সর্বোচ্চ maxl লাইন */
static void sem_wrap(int x, int y, int w, const char *p, uint32_t col, int maxl)
{
    int line;
    for (line = 0; line < maxl && *p; line++) {
        char buf[128];
        int n = 0, fit = 0, sp = 0;
        while (p[n] && n < (int)sizeof(buf) - 5) {
            unsigned char c = (unsigned char)p[n];
            int cl = (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1, j;
            for (j = 0; j < cl && p[n + j]; j++) buf[n + j] = p[n + j];
            if (j < cl) break;
            buf[n + cl] = 0;
            if (gfx_text_width(NULL, buf) > w) break;
            n += cl;
            fit = n;
            if (c == ' ') sp = n;
        }
        if (!fit) break;
        if (p[fit] && sp && line + 1 < maxl) fit = sp;           /* শব্দের মাঝে নয় (শেষ লাইন বাদে) */
        buf[fit] = 0;
        gfx_set_clip(S, x, y + line * 20, w, 20);
        gfx_text(S, NULL, x, y + line * 20, buf, col);
        gfx_reset_clip(S);
        p += fit;
        while (*p == ' ') p++;
    }
}

static void draw_search(void)
{
    struct ug_menu_colors mc;
    int lw, i, rx;
    if (!srch_open) return;
    ug_menu_colors(&mc);
    if (!srch_acr && clip_covers(srch_x, srch_y, srch_w, srch_h)) srch_acr = ug_menu_acrylic(S, srch_x, srch_y, srch_w, srch_h);
    ug_menu_frame(S, srch_x, srch_y, srch_w, srch_h, srch_acr);
    if (!sq_len) {                                           /* খালি: Top apps */
        int n = napps < 12 ? napps : 12, cw = (srch_w - 40) / 6;
        gfx_text(S, NULL, srch_x + 22, srch_y + 18, "Top apps", mc.text);
        for (i = 0; i < n; i++) {
            struct sres r;
            int x = srch_x + 20 + (i % 6) * cw, y = srch_y + 50 + (i / 6) * 92, tw;
            char nm[16];
            r.kind = 0; r.app = i;
            if (i == sr_sel - 1000) ug_fill_rrect(S, x, y, cw - 6, 86, 6, mc.hover);
            sr_icon(&r, x + (cw - 6 - 40) / 2, y + 8, 40);
            snprintf(nm, sizeof(nm), "%s", apps[i].name);
            tw = gfx_text_width(NULL, nm);
            gfx_text(S, NULL, x + (cw - 6 - tw) / 2, y + 56, nm, mc.text);
        }
        {
            char hint[460];
            snprintf(hint, sizeof(hint), "Type to search apps and files in %s", roz_home(""));
            gfx_text(S, NULL, srch_x + 22, srch_y + srch_h - 36, hint, mc.dim);
        }
        return;
    }
    lw = srch_w * 52 / 100;
    rx = srch_x + lw;
    gfx_vline(S, rx, srch_y + 12, srch_h - 24, mc.border);
    if (sq_len >= 3 && (sem_fd >= 0 || sem_due || sem_msg[0])) {   /* ধাপ ৩৭ঘ: অর্থ দিয়ে খোঁজার খবর (নিচে) */
        if (sem_fd >= 0 || sem_due) {                         /* ডান পাশের নিচে */
            ug_glyph(S, UG_SEARCH, rx + 20, srch_y + srch_h - 29, 16, mc.dim);
            gfx_text(S, NULL, rx + 42, srch_y + srch_h - 28, "Searching by meaning...", mc.dim);
        } else sem_wrap(rx + 20, srch_y + srch_h - 48, srch_w - lw - 40, sem_msg, mc.dim, 2);
    }
    if (!sr_n) {
        gfx_text(S, NULL, srch_x + 22, srch_y + 22, "No results", mc.text);
        gfx_text(S, NULL, srch_x + 22, srch_y + 46, "Try another name.", mc.dim);
        return;
    }
    gfx_text(S, NULL, srch_x + 22, srch_y + 18, "Search results", mc.dim);
    for (i = sr_top; i < sr_n; i++) {
        int y = sr_row_y(i), hdr = i == sr_top || i == 1 || sr[i].kind != sr[i - 1].kind ||
                                   (sr[i].kind == 2) != (sr[i - 1].kind == 2);
        if (y < 0) break;
        if (hdr) gfx_text(S, NULL, srch_x + 22, y - 21, i == 0 ? "Best match" : sr[i].kind == 0 ? "Apps" :
                          sr[i].kind == 2 ? "Folders" : sr[i].kind == 3 ? "By meaning" : "Files", mc.text);
        if (i == sr_sel) ug_fill_rrect(S, srch_x + 12, y, lw - 22, SR_ROW - 2, 5, mc.hover);
        sr_icon(&sr[i], srch_x + 22, y + (SR_ROW - 2 - 24) / 2, 24);
        gfx_set_clip(S, srch_x + 54, y, lw - 66, SR_ROW);
        gfx_text(S, NULL, srch_x + 56, y + (SR_ROW - 2 - 16) / 2, sr_name(&sr[i]), i == sr_sel ? mc.hover_text : mc.text);
        gfx_reset_clip(S);
    }
    if (sr_sel >= 0 && sr_sel < sr_n) {                      /* ডানে বাছাই করাটা বড় করে */
        const struct sres *r = &sr[sr_sel];
        int cx = rx + (srch_w - lw) / 2, tw, by;
        const char *nm = sr_name(r), *kind = r->kind == 0 ? "App" : r->kind == 2 ? "Folder" : r->kind == 3 ? "Found by meaning" : "File";
        sr_icon(r, cx - 32, srch_y + 50, 64);
        gfx_set_clip(S, rx + 10, srch_y + 120, srch_w - lw - 20, 60);
        tw = gfx_text_width(NULL, nm);
        gfx_text(S, NULL, cx - tw / 2 > rx + 12 ? cx - tw / 2 : rx + 12, srch_y + 126, nm, mc.text);
        tw = gfx_text_width(NULL, kind);
        gfx_text(S, NULL, cx - tw / 2, srch_y + 148, kind, mc.dim);
        gfx_reset_clip(S);
        if (r->kind) {
            char dir[256], *sl;
            snprintf(dir, sizeof(dir), "%s", r->path);
            sl = strrchr(dir, '/');
            if (sl) *sl = 0;
            gfx_set_clip(S, rx + 10, srch_y + 168, srch_w - lw - 20, 22);
            tw = gfx_text_width(NULL, dir);
            gfx_text(S, NULL, cx - tw / 2 > rx + 12 ? cx - tw / 2 : rx + 12, srch_y + 170, dir, mc.dim);
            gfx_reset_clip(S);
        }
        gfx_hline(S, rx + 20, srch_y + 202, srch_w - lw - 40, mc.border);
        by = srch_y + 214;
        if (mx >= rx + 20 && mx < srch_x + srch_w - 20 && my >= by && my < by + 32) ug_fill_rrect(S, rx + 20, by, srch_w - lw - 40, 32, 5, mc.hover);
        else ug_stroke_rrect(S, rx + 20, by, srch_w - lw - 40, 32, 5, mc.border);
        ug_glyph(S, r->kind == 2 || (r->kind == 3 && r->isdir) ? UG_FOLDER_OPEN : UG_OPEN, rx + 32, by + 7, 18, mc.text);
        gfx_text(S, NULL, rx + 62, by + 8, "Open", mc.text);
        if (r->kind == 3 && r->snip[0])                      /* ধাপ ৩৭ঘ: কোন লেখাটা মিলেছে (৩ লাইন পর্যন্ত) */
            sem_wrap(rx + 20, by + 46, srch_w - lw - 40, r->snip, mc.dim, 3);
    }
}

/* কী: 1 = নিলাম */
static int srch_key(int k)
{
    if (!srch_open) return 0;
    if (k == GFX_KEY_ESC) { srch_show(0); return 1; }
    if (k == '\n' || k == '\r') {
        if (!sq_len && sr_sel >= 1000) {                      /* Top apps থেকে */
            int a = sr_sel - 1000;
            srch_show(0);
            if (a < napps) app_start(a);
        } else srch_activate(sr_sel);
        return 1;
    }
    if (k == GFX_KEY_DOWN || k == GFX_KEY_UP || k == '\t') {
        int dir = k == GFX_KEY_UP ? -1 : 1;
        if (!sq_len) {
            int n = napps < 12 ? napps : 12, c = sr_sel >= 1000 ? sr_sel - 1000 : -1;
            c = c < 0 ? 0 : (c + dir + n) % (n ? n : 1);
            sr_sel = 1000 + c;
        } else if (sr_n) {
            sr_sel = (sr_sel + dir + sr_n) % sr_n;
            while (sr_sel < sr_top) sr_top--;
            while (sr_row_y(sr_sel) < 0 && sr_top < sr_sel) sr_top++;
        }
        srch_damage();
        return 1;
    }
    if (k == '\b' || k == 127) { if (sq_len) sq[--sq_len] = 0; }
    else if (k >= 32 && k < 127 && sq_len < (int)sizeof(sq) - 1) { sq[sq_len++] = (char)k; sq[sq_len] = 0; }
    else return 1;                                            /* অন্য কী প্যানেল খোলা থাকলে অ্যাপে নয় */
    sem_cancel();                                             /* ধাপ ৩৭ঘ: লেখা থামলে অর্থ দিয়ে খোঁজা */
    sem_msg[0] = 0;
    if (sq_len >= 3) sem_due = now_ms() + 700;
    srch_filter();
    srch_damage();
    return 1;
}

/* মাউস: 1 = নিলাম */
static int srch_mouse(int type, int x, int y)
{
    int in, i;
    if (!srch_open) return 0;
    in = x >= srch_x && x < srch_x + srch_w && y >= srch_y && y < srch_y + srch_h;
    if (type == GFX_EV_MOUSE_WHEEL) return in;
    if (!in) {
        if (type == GFX_EV_MOUSE_DOWN && !in_search(x, y)) { srch_show(0); return 0; }   /* বাইরে: বন্ধ, ক্লিক চলবে */
        return 0;
    }
    if (!sq_len) {                                           /* Top apps */
        int n = napps < 12 ? napps : 12, cw = (srch_w - 40) / 6, hit = -1;
        for (i = 0; i < n; i++) {
            int bx = srch_x + 20 + (i % 6) * cw, by = srch_y + 50 + (i / 6) * 92;
            if (x >= bx && x < bx + cw - 6 && y >= by && y < by + 86) hit = i;
        }
        if (hit >= 0 && 1000 + hit != sr_sel) { sr_sel = 1000 + hit; srch_damage(); }
        if (type == GFX_EV_MOUSE_UP && hit >= 0) srch_key('\n');
        return 1;
    }
    {
        int lw = srch_w * 52 / 100, hit = -1, by = srch_y + 214;
        for (i = sr_top; i < sr_n; i++) {
            int ry = sr_row_y(i);
            if (ry < 0) break;
            if (x < srch_x + lw && y >= ry && y < ry + SR_ROW) hit = i;
        }
        if (hit >= 0 && hit != sr_sel) { sr_sel = hit; srch_damage(); }
        if (type == GFX_EV_MOUSE_MOVE && x >= srch_x + lw) srch_damage();       /* Open-এর হোভার */
        if (type == GFX_EV_MOUSE_UP) {
            if (hit >= 0) srch_activate(hit);
            else if (x >= srch_x + lw + 20 && x < srch_x + srch_w - 20 && y >= by && y < by + 32) srch_activate(sr_sel);
        }
    }
    return 1;
}

static void taskbar_click(int x, int y, int button)
{
    int i, k = 0, n = task_count(), p;
    if (in_start(x, y)) {
        open_menu(!menu_open);
        return;
    }
    if (in_search(x, y)) {                       /* ধাপ ৩৬চ: খোঁজার বাক্স → নিজের প্যানেল, বাক্সেই লেখা (৩৪চ-এ Start খুলত) */
        srch_show(!srch_open);
        return;
    }
    if (x >= TRAY_L && x < W - TRAY_W) {         /* ধাপ ৩৪চ: USB → Files (/mnt), মাইক → rozrec */
        if (usb_n > 0 && x < TRAY_L + TC_USB) spawn("files /mnt");
        else if (bt_on > 0 && x < TRAY_L + (usb_n > 0 ? TC_USB : 0) + TC_BT) spawn("settings bluetooth");   /* ধাপ ৩৫খ (৩৫ক-তে bt scan) */
        else if (wifi_on > 0 && x < TRAY_L + (usb_n > 0 ? TC_USB : 0) + (bt_on > 0 ? TC_BT : 0) + TC_WIFI) spawn("settings wifi");   /* ধাপ ৩৬ঘ */
        else if (mic_on > 0) spawn("rozrec");
        return;
    }
    for (p = 0; p < NPINS; p++) {
        int bx, by, bw, bh;
        pin_rect(p, &bx, &by, &bw, &bh);
        if (x >= bx && x < bx + bw && y >= by && y < by + bh) {
            pin_click(p, button == GFX_BUTTON_RIGHT);
            damage(0, H - TASK_H, W, TASK_H);
            return;
        }
    }
    if (x >= W - TRAY_W) {                       /* tray: বা/EN বদল, নেটওয়ার্ক → Settings */
        if (x < W - TRAY_W + TC_LANG) {
            rozbn_toggle();
            update_net();
        } else if (x < W - TRAY_W + TC_LANG + TC_NET) spawn("settings network");
        else snd_change(1, 0);                   /* ধাপ ৩৩খ: শব্দ mute/unmute */
        return;
    }
    for (i = 0; i < MAXWIN; i++) {
        int bx, by, bw, bh;
        if (!wins[i].used || win_pin(i) >= 0) continue;
        if (!taskbar_button_rect(k++, n, &bx, &by, &bw, &bh)) break;
        if (x >= bx && x < bx + bw && y >= by && y < by + bh) {
            if (i == focus && !wins[i].minimized) minimize(i);
            else {
                if (wins[i].minimized && modern()) wins[i].anim_t0 = now_ms();   /* ধাপ ৩২চ */
                wins[i].minimized = 0;
                set_focus(i);
            }
            return;
        }
    }
}

static void mouse_event(const gfx_event *ev)
{
    int oldx = mx, oldy = my, idx;
    mouse_mods = ev->mods;                      /* ধাপ ২৭ক-৩ */
    if (ev->type == GFX_EV_MOUSE_MOVE || ev->type == GFX_EV_MOUSE_DOWN || ev->type == GFX_EV_MOUSE_UP) {
        mx = ev->x; my = ev->y;
    }
    if ((ev->buttons & 1) && !(mbuttons & 1)) press_seq++;   /* ধাপ ৩৮ঞ: বাম চাপ গোনা */
    mbuttons = ev->buttons;
    if ((idx = fs_window()) >= 0) {             /* ধাপ ৩৬ঝ: পুরো-পর্দার জানালা সব মাউস পায় */
        send_mouse(idx, ev->type, ev->type == GFX_EV_MOUSE_WHEEL || ev->type == GFX_EV_MOUSE_HWHEEL ? ev->wheel : ev->button);
        return;
    }
    if (mx != oldx || my != oldy) {
        /* শিরোনামের বোতাম আর taskbar-এ হোভার রং */
        if (oldy >= H - TASK_H || my >= H - TASK_H) damage(0, H - TASK_H, W, TASK_H);   /* ধাপ ২১: পিন/উইন্ডোর হোভার */
        taskbar_hover();
        /* ধাপ ৩৩গ: Modern-এর বোতাম চওড়া (৩ × ৩৪) — পুরোটা আবার আঁকা, নইলে minimize-এর অর্ধেক থেকে যেত */
        {
            int bw3 = modern() ? 3 * 34 + 2 : 80;
            idx = window_at(mx, my);
            if (idx >= 0) damage(wins[idx].x + wins[idx].w - bw3, wins[idx].y - TITLE_H, bw3, TITLE_H);
            idx = window_at(oldx, oldy);
            if (idx >= 0) damage(wins[idx].x + wins[idx].w - bw3, wins[idx].y - TITLE_H, bw3, TITLE_H);
        }
    }

    /* ধাপ ৩৩ঞ: Drag and drop চলছে — চিপ নড়ে, ছাড়লে dnd_drop */
    if (drag == DRAG_DND) {
        if (ev->type == GFX_EV_MOUSE_MOVE) {
            dnd_damage_at(oldx, oldy);
            dnd_damage_at(mx, my);
            return;
        }
        if (ev->type == GFX_EV_MOUSE_UP && !(mbuttons & GFX_BUTTON_LEFT)) {
            int src = dnd_src;
            dnd_damage_at(mx, my);
            dnd_drop();
            drag = DRAG_NONE;
            drag_win = -1;
            dnd_src = dnd_icon = -1;
            if (src >= 0 && wins[src].used) send_mouse(src, GFX_EV_MOUSE_UP, GFX_BUTTON_LEFT);   /* উৎসের চাপা-অবস্থা শেষ */
            return;
        }
        if (ev->type == GFX_EV_MOUSE_DOWN || ev->type == GFX_EV_MOUSE_WHEEL) return;
    }
    /* ধাপ ৩৮ঘ: টেনে বাছাই (rubber band) চলছে */
    if (band_on) {
        if (ev->type == GFX_EV_MOUSE_MOVE) {
            band_damage();
            band_x1 = mx;
            band_y1 = my < PANEL_H ? PANEL_H : my >= H - TASK_H ? H - TASK_H - 1 : my;
            band_update();
            band_damage();
            return;
        }
        if (ev->type == GFX_EV_MOUSE_UP || !(mbuttons & GFX_BUTTON_LEFT)) {
            band_damage();
            band_on = 0;
            if (ev->type == GFX_EV_MOUSE_UP) return;
        }
    }
    /* ধাপ ৩৮ঘ: দলের একটায় ক্লিক করে না টেনে ছাড়া — শুধু সেটাই বাছা থাকে */
    if (ev->type == GFX_EV_MOUSE_UP && click_reduce >= 0 && drag == DRAG_NONE) {
        int keep = click_reduce;
        click_reduce = -1;
        marks_clear();
        icon_sel = keep;
        icon_damage(keep);
    }
    /* ধাপ ৩৩ঞ: ডেস্কটপের আইকন চেপে ৬ px সরালে টানা শুরু */
    if (drag == DRAG_NONE && dnd_pend_icon >= 0) {
        if (!(mbuttons & GFX_BUTTON_LEFT)) dnd_pend_icon = -1;
        else if (ev->type == GFX_EV_MOUSE_MOVE && (abs(mx - dnd_px) > 6 || abs(my - dnd_py) > 6)) {
            int ic = dnd_pend_icon;
            dnd_pend_icon = -1;
            click_reduce = -1;                       /* ধাপ ৩৮ঘ: টানা শুরু — দল থাকে */
            if (ic >= NICONS && ic < nicons_total() && uicons[ic - NICONS].kind != UK_APP) {
                FILE *f = roz_private(ROZWM_DND_FILE);
                if (f) {
                    const char *b = strrchr(uicons[ic - NICONS].path, '/');
                    int idx[MAXUSER], n = icon_marked(ic) ? marked_files(idx, MAXUSER) : 0, k;
                    char lab[48];
                    if (n > 1) {                     /* ধাপ ৩৮ঘ: বাছা সবগুলো একসাথে */
                        for (k = 0; k < n; k++) fprintf(f, "%s\n", uicons[idx[k] - NICONS].path);
                        snprintf(lab, sizeof(lab), "%d items", n);
                    } else
                        fprintf(f, "%s\n", uicons[ic - NICONS].path);
                    fclose(f);
                    dnd_begin(-1, ic, n > 1 ? lab : b ? b + 1 : uicons[ic - NICONS].path);
                    return;
                }
            }
        }
    }

    /* টেনে চলছে */
    if (drag != DRAG_NONE && drag_win >= 0 && wins[drag_win].used) {
        struct window *w = &wins[drag_win];
        if (ev->type == GFX_EV_MOUSE_MOVE) {
            if (drag == DRAG_MOVE) {
                if (w->maximized) {              /* ধাপ ৩৮ঞ: বড় জানালা — সরালে তবে ছোট */
                    if (w->fixed || (abs(mx - wa_sx) < 4 && abs(my - wa_sy) < 4)) return;
                    winact_unmax_drag(drag_win);
                    wa_last_win = -1;
                }
                damage_window(w);
                w->x = mx - drag_dx;
                w->y = my - drag_dy;
                clamp_window(w);
                damage_window(w);
            } else if (drag == DRAG_RESIZE) {
                int nw = mx - w->x - drag_dx, nh = my - w->y - drag_dy;
                if (nw != w->w || nh != w->h) {
                    damage_window(w);
                    w->w = nw;
                    w->h = nh;
                    clamp_window(w);
                    damage_window(w);
                    send_msg(w->cl, WM_RESIZE, (uint32_t)w->id, w->w, w->h, 0, 0, 0, NULL);
                }
            } else if (drag == DRAG_CONTENT) {
                send_mouse(drag_win, GFX_EV_MOUSE_MOVE, 0);
            }
            return;
        }
        if (ev->type == GFX_EV_MOUSE_UP) {
            if (drag == DRAG_CONTENT) send_mouse(drag_win, GFX_EV_MOUSE_UP, ev->button);
            if (drag == DRAG_TBUTTON) {
                int bx, by, bw, bh;
                title_button_rect(w, drag_btn, &bx, &by, &bw, &bh);
                if (mx >= bx && mx < bx + bw && my >= by && my < by + bh) {
                    if (drag_btn == 0) request_close(drag_win);
                    else if (drag_btn == 1) toggle_max(drag_win);
                    else minimize(drag_win);
                }
                damage_window(w);
            }
            if (!mbuttons) { drag = DRAG_NONE; drag_win = -1; }
            return;
        }
    }

    if (exit_mouse(ev->type)) return;            /* ধাপ ৩৪চ: নিরাপদে বন্ধের প্রশ্ন */
    if (menu_open && modern() && ev->type == GFX_EV_MOUSE_WHEEL) { menu_wheel(ev->wheel); return; }   /* ধাপ ৩২চ */
    if (ev->type == GFX_EV_MOUSE_WHEEL && my >= H - TASK_H && mx >= W - TRAY_W + TC_LANG + TC_NET && snd_vol >= 0) {
        snd_change(0, ev->wheel < 0 ? 10 : -10);       /* ধাপ ৩৩খ: tray-এর স্পিকারে চাকা = ভলিউম */
        return;
    }
    if (srch_mouse(ev->type, mx, my)) return;    /* ধাপ ৩৬চ */
    if (menu_open && ev->button == GFX_BUTTON_RIGHT && geteuid() != 0) {       /* ধাপ ৪২ধ: প্রোগ্রামে ডান-ক্লিক */
        int a = start_app_at(mx, my);
        if (a >= 0 && ev->type == GFX_EV_MOUSE_DOWN) return;
        if (a >= 0 && ev->type == GFX_EV_MOUSE_UP) {
            open_menu(0);
            ctx_app_i = a;
            ctx_show(mx, my, CTX_START);
            ctx_skip_up = 0;                     /* বোতাম ছাড়ার পরে খুলেছে */
            return;
        }
    }
    if (menu_mouse(ev->type, mx, my)) return;
    if (ctx_mouse(ev->type, mx, my)) return;     /* ধাপ ১৯চ */

    if (ev->type == GFX_EV_MOUSE_DOWN) {
        int dbl = now_ms() - last_click_ms < 400 && abs(mx - last_click_x) < 6 && abs(my - last_click_y) < 6;
        last_click_ms = now_ms();
        last_click_x = mx; last_click_y = my;
        if (my >= H - TASK_H) {
            taskbar_click(mx, my, ev->button);
            return;
        }
        if (my < PANEL_H) {
            /* ধাপ ৩০ঘ: আগে applet (যেমন আবহাওয়া → তার অ্যাপ) */
            if (ev->button == GFX_BUTTON_LEFT && applet_click(mx)) return;
            /* ধাপ ২৮ক: ঘড়িতে ক্লিক → ক্যালেন্ডার (তারিখ, মাস, Date & Time সেটিং) */
            if (mx > W - 200 && ev->button == GFX_BUTTON_LEFT) spawn("calendar");
            return;
        }
        idx = window_at(mx, my);
        if (idx < 0) {
            int ic = icon_at(mx, my);
            int ctrl = (ev->mods & GFX_MOD_CTRL) != 0, shift = (ev->mods & GFX_MOD_SHIFT) != 0;
            click_reduce = -1;
            if (ev->button == GFX_BUTTON_RIGHT) {        /* ধাপ ১৯চ: ডান-ক্লিক মেনু */
                /* ৩৮ঘ: বাছা দলের একটার ওপর হলে দল থাকে (মেনুর কাজ সবগুলোতে) */
                if (!(ic >= 0 && icon_marked(ic) && marked_count() > 1)) {
                    marks_clear();
                    if (ic != icon_sel) {
                        int x, y, w, h;
                        if (icon_sel >= 0) { icon_rect(icon_sel, &x, &y, &w, &h); damage(x, y, w, h); }
                        icon_sel = ic;
                        if (ic >= 0) { icon_rect(ic, &x, &y, &w, &h); damage(x, y, w, h); }
                    }
                } else if (icon_sel >= 0 && !icon_mk[icon_sel]) { icon_mk[icon_sel] = 1; }
                ctx_show(mx, my, ic);
                return;
            }
            /* ধাপ ৩৮ঘ: Ctrl = যোগ/বাদ, Shift = মাঝের সব, দলের একটায় সাধারণ ক্লিক = (ছাড়ার সময়) শুধু সেটা */
            if (ic >= 0 && ctrl && ev->button == GFX_BUTTON_LEFT) {
                if (icon_sel >= 0 && !icon_mk[icon_sel]) icon_mk[icon_sel] = 1;
                icon_mk[ic] = (unsigned char)!icon_marked(ic);
                if (icon_mk[ic]) icon_sel = ic;
                else if (ic == icon_sel) icon_sel = -1;
                icon_damage(ic);
                desk_focus = 1;
                return;
            }
            if (ic >= 0 && shift && icon_sel >= 0 && ev->button == GFX_BUTTON_LEFT) {
                int a = icon_sel < ic ? icon_sel : ic, b = icon_sel < ic ? ic : icon_sel, k;
                marks_clear();
                for (k = a; k <= b; k++) { icon_mk[k] = 1; icon_damage(k); }
                desk_focus = 1;
                return;
            }
            if (ic >= 0 && icon_marked(ic) && marked_count() > 1 && !dbl) {
                click_reduce = ic;                   /* টানলে দল যায়; না টেনে ছাড়লে শুধু এটা */
            } else if (!ctrl) marks_clear();
            if (ic != icon_sel) {
                int x, y, w, h;
                if (icon_sel >= 0) { icon_rect(icon_sel, &x, &y, &w, &h); damage(x, y, w, h); }
                icon_sel = ic;
                if (ic >= 0) { icon_rect(ic, &x, &y, &w, &h); damage(x, y, w, h); }
            }
            if (ic < 0 && ev->button == GFX_BUTTON_LEFT) {   /* ৩৮ঘ: ফাঁকা জায়গা — টেনে বাছাই শুরু */
                band_on = 1;
                band_x0 = band_x1 = mx;
                band_y0 = band_y1 = my;
            }
            desk_focus = 1;
            if (ic >= 0 && dbl) launch_icon(ic);
            else if (ic >= NICONS && ev->button == GFX_BUTTON_LEFT) {   /* ধাপ ৩৩ঞ: টানার প্রস্তুতি */
                dnd_pend_icon = ic; dnd_px = mx; dnd_py = my;
            }
            return;
        }
        desk_focus = 0;
        if (idx != focus) set_focus(idx);
        {
            struct window *w = &wins[idx];
            int b, ox, oy, ow, oh;
            outer_rect(w, &ox, &oy, &ow, &oh);
            for (b = 0; b < 3; b++) {
                int bx, by, bw, bh;
                title_button_rect(w, b, &bx, &by, &bw, &bh);
                if (!w->ctitle && mx >= bx && mx < bx + bw && my >= by && my < by + bh) {   /* ৩৮ঞ */
                    drag = DRAG_TBUTTON; drag_win = idx; drag_btn = b;
                    damage_window(w);
                    return;
                }
            }
            if (!w->fixed && !w->maximized && mx >= ox + ow - 14 && my >= oy + oh - 14) {
                drag = DRAG_RESIZE; drag_win = idx;
                drag_dx = mx - w->x - w->w;
                drag_dy = my - w->y - w->h;
                return;
            }
            if (my < w->y && my >= w->y - TH(w)) {
                if (dbl) { toggle_max(idx); return; }
                if (!w->maximized) { drag = DRAG_MOVE; drag_win = idx; drag_dx = mx - w->x; drag_dy = my - w->y; }
                return;
            }
            if (mx >= w->x && mx < w->x + w->w && my >= w->y && my < w->y + w->h) {
                drag = DRAG_CONTENT; drag_win = idx;
                msg_extra = ev->button == GFX_BUTTON_LEFT ? (dbl ? 2u : 1u) : 0u;   /* ধাপ ২৭ক */
                send_mouse(idx, GFX_EV_MOUSE_DOWN, ev->button);
                msg_extra = 0;
            }
        }
        return;
    }
    if (ev->type == GFX_EV_MOUSE_MOVE || ev->type == GFX_EV_MOUSE_WHEEL || ev->type == GFX_EV_MOUSE_HWHEEL) {
        int wh = ev->type != GFX_EV_MOUSE_MOVE;          /* চাকা — ৪০থ: পাশের চাকাও */
        idx = window_at(mx, my);
        /* ধাপ ২৫গ: চাকা কার্সরের নিচের উইন্ডোতে (সামনের না হলেও — Windows-এর মতো) */
        if (idx >= 0 && (idx == focus || wh)) {
            struct window *w = &wins[idx];
            if (mx >= w->x && mx < w->x + w->w && my >= w->y && my < w->y + w->h)
                send_mouse(idx, ev->type, wh ? ev->wheel : 0);
        }
    }
}

/* ---------- শুরু, লুপ, শেষ ---------- */

/* ধাপ ১৯খ: ডেস্কটপ আসার আগে বুট ছবি (splash) — /etc/rozos.conf-এর splash= (খালি = বন্ধ)।
 * ছবি অনুপাত ঠিক রেখে পর্দায় বসে, চারপাশ কালো।
 * ধাপ ১৯খ-২: কালো পর্দায় ছবি ধীরে ধীরে ফুটে ওঠে — splash_fade_ms= (ডিফল্ট 2500; 0 = সাথে সাথে)।
 * splash_ms= ছবি শুরু থেকে কমপক্ষে কতক্ষণ থাকবে (ডিফল্ট 0 = ফেড শেষ হলেই ডেস্কটপ)। */
static long splash_until;

/* src-এর উজ্জ্বলতা a/256 করে S-এর (x, y)-তে (R আর B একসাথে, G আলাদা গুণ) */
static void splash_frame(const gfx_surface *src, int x, int y, unsigned a)
{
    int r, c;
    for (r = 0; r < src->h; r++) {
        const uint32_t *in = src->px + (long)r * src->stride;
        uint32_t *out = S->px + (long)(y + r) * S->stride + x;
        for (c = 0; c < src->w; c++) {
            uint32_t p = in[c];
            out[c] = ((((p & 0xff00ffu) * a) >> 8) & 0xff00ffu) | ((((p & 0x00ff00u) * a) >> 8) & 0x00ff00u);
        }
    }
    gfx_present_rect(x, y, src->w, src->h);
}

static void show_splash(void)
{
    FILE *f = fopen("/etc/rozos.conf", "r");
    char line[256], path[200] = "/usr/share/images/rozos-boot.jpg";
    int ms = 0, fade = 2500;
    gfx_surface *img, *pic;
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            char *v = strchr(line, '=');
            if (line[0] == '#' || !v) continue;
            *v++ = '\0';
            v[strcspn(v, "\r\n")] = '\0';
            if (!strcmp(line, "splash")) snprintf(path, sizeof(path), "%s", v);
            else if (!strcmp(line, "splash_ms")) ms = atoi(v);
            else if (!strcmp(line, "splash_fade_ms")) fade = atoi(v);
        }
        fclose(f);
    }
    if (!path[0] || !(img = gfx_load_image(path))) return;
    {
        int dw = W, dh = (int)((long)img->h * W / img->w), x, y;
        long t0, el;
        if (dh > H) { dh = H; dw = (int)((long)img->w * H / img->h); }
        x = (W - dw) / 2;
        y = (H - dh) / 2;
        gfx_fill_rect(S, 0, 0, W, H, 0x000000);
        gfx_present();                                /* আগে পুরো কালো পর্দা */
        pic = gfx_surface_new(dw, dh);                /* একবারই পর্দার মাপে */
        if (pic) gfx_blit_scaled(pic, 0, 0, dw, dh, img);
        gfx_surface_free(img);
        if (!pic) return;
        t0 = gfx_ticks_ms();
        if (fade > 0) {
            while ((el = gfx_ticks_ms() - t0) < fade) {
                double k = (double)el / fade;
                k = k * k * (3.0 - 2.0 * k);          /* ধীরে শুরু, ধীরে শেষ */
                splash_frame(pic, x, y, (unsigned)(k * 256.0));
                gfx_sleep_ms(5);
            }
        }
        splash_frame(pic, x, y, 256);                 /* শেষে পুরো উজ্জ্বল */
        gfx_surface_free(pic);
        splash_until = t0 + ms;
    }
}

static void splash_wait(void)
{
    long left = splash_until - gfx_ticks_ms();
    if (splash_until && left > 0) gfx_sleep_ms((int)left);
}

/* ধাপ ১৯চ: wallpaper_style= stretch (পর্দা জুড়ে টেনে, আগের মতো) বা fill (অনুপাত ঠিক রেখে ভরানো,
 * কিনারা কাটা); conf বদলালে (Settings) প্রতি সেকেন্ডের পরীক্ষায় আবার পড়া হয় */
static long conf_mtime;
static long conf_size = -1;

static void set_wallpaper(const char *path, int fill)
{
    gfx_surface *img;
    gfx_surface_free(wallpaper);
    wallpaper = NULL;
    if (!path[0] || !(img = gfx_load_image(path))) return;
    wallpaper = gfx_surface_new(W, H);                 /* একবারই পর্দার মাপে বড়-ছোট করা */
    if (wallpaper) {
        if (fill && img->w > 0 && img->h > 0) {
            int dw = W, dh = (int)((long)img->h * W / img->w);
            if (dh < H) { dh = H; dw = (int)((long)img->w * H / img->h); }
            gfx_blit_scaled_smooth(wallpaper, (W - dw) / 2, (H - dh) / 2, dw, dh, img);   /* ধাপ ৪০য: মসৃণ */
        } else {
            gfx_blit_scaled_smooth(wallpaper, 0, 0, W, H, img);
        }
    }
    gfx_surface_free(img);
    build_mica();                                /* ধাপ ৩২চ */
}

static int conf_changed(void)
{
    struct stat st;
    long mt = 0, sz = 0;
    if (stat(ROZ_CONF, &st) == 0) { mt = (long)st.st_mtime; sz = (long)st.st_size; }
    if (geteuid() != 0 && stat(roz_home(".config/rozos.conf"), &st) == 0) {   /* ধাপ ৪২ত: নিজেরটাও */
        mt = mt * 31 + (long)st.st_mtime;
        sz = sz * 31 + (long)st.st_size;
    }
    if (!mt || (mt == conf_mtime && sz == conf_size)) return 0;
    conf_mtime = mt;
    conf_size = sz;
    return 1;
}

/* ধাপ ৩৬ঙ: taskbar-এর মাপ (small = আগের ৩০ px, medium = ডিফল্ট (৩৬চ), large = ৬৪ px আইকন); বড় করা জানালা নতুন মাপে */
static void set_taskbar_size(const char *v)
{
    int icon = !strcmp(v, "small") ? 18 : !strcmp(v, "large") ? 64 : 32;
    int h = icon == 18 ? 30 : icon == 32 ? 46 : 80, i;
    if (icon == tb_icon && h == task_h) return;
    tb_icon = icon;
    task_h = h;
    for (i = 0; i < MAXWIN; i++) {
        struct window *w = &wins[i];
        if (!w->used || !w->maximized) continue;
        damage_window(w);
        w->h = work_bottom() - w->y - BORDER;
        fit_buffer(w);
        damage_window(w);
        send_msg(w->cl, WM_RESIZE, (uint32_t)w->id, w->w, w->h, 0, 0, 0, NULL);
    }
    damage(0, 0, W, H);
}

/* ধাপ ৪২aw: পর্দার মোড বদলেছে (Settings > Display, display কমান্ড) — নতুন মাপে সব আবার সাজানো। ওয়ালপেপার ডাকা
 * ফাংশন আবার বানায়। 1 = বদলেছে */
static int screen_changed(void)
{
    int i;
    if (gfx_screen_changed() != 1) return 0;
    S = gfx_screen();
    W = gfx_width();
    H = gfx_height();
    if (menu_open) open_menu(0);
    if (ctx_open) ctx_close();
    drag = DRAG_NONE;
    drag_win = -1;
    if (mx >= W) mx = W - 1;
    if (my >= H) my = H - 1;
    for (i = 0; i < MAXWIN; i++) {
        struct window *w = &wins[i];
        int ow = w->w, oh = w->h;
        if (!w->used) continue;
        if (w->fullscreen) { request_close(i); continue; }        /* screen saver, ভিডিও: পুরোনো মাপের */
        if (w->maximized) {
            w->x = BORDER;
            w->y = work_top() + TH(w) + BORDER;
            w->w = W - 2 * BORDER;
            w->h = work_bottom() - w->y - BORDER;
            fit_buffer(w);
        } else {                                 /* ছোট পর্দায়ও পুরো জানালা দেখা যাক (বন্ধের বোতাম ডানে) */
            clamp_window(w);
            if (w->x + w->w > W - BORDER) w->x = W - BORDER - w->w;
            if (w->x < BORDER) w->x = BORDER;
            if (w->y + w->h > work_bottom() - BORDER) w->y = work_bottom() - BORDER - w->h;
            clamp_window(w);
        }
        if (w->w != ow || w->h != oh) send_msg(w->cl, WM_RESIZE, (uint32_t)w->id, w->w, w->h, w->maximized, 0, 0, NULL);
    }
    damage_icons();
    dmg_full = 1;
    return 1;
}

static void want_resolution(void)
{
    static char last[32];
    struct rozos_fb_info fi;
    char v[32] = "";
    int w = 0, h = 0, fd;
    roz_conf_get("resolution", v, sizeof(v));
    if (!strcmp(v, last)) return;                /* শুধু সেটিং বদলালে: display কমান্ডে বসানো মাপ অন্য সেটিং-এ হারায় না */
    snprintf(last, sizeof(last), "%s", v);
    if (sscanf(v, "%dx%d", &w, &h) != 2 || w < 640 || h < 400 || w > 16384 || h > 16384) return;
    fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0) return;
    if (ioctl(fd, FBIO_ROZ_GETINFO, &fi) == 0 && (fi.reserved[2] & ROZ_FB_CAN_SETMODE) && ((int)fi.width != w || (int)fi.height != h) &&
        ioctl(fd, FBIO_ROZ_SETMODE, ROZ_FB_SIZE(w, h)) == 0)
        screen_changed();
    close(fd);
}

static void load_config(void)
{
    FILE *f = fopen("/etc/rozos.conf", "r");
    char line[256], wp[200] = "", tbs[16] = "medium", sty[16] = "", lk[16] = "";
    conf_changed();
    want_resolution();                           /* ধাপ ৪২aw: ওয়ালপেপারের আগে */
    /* ধাপ ৪২ত: চেহারার তিনটা নিজেরটা, না থাকলে সিস্টেমের; সময় সবার এক */
    roz_conf_get("wallpaper", wp, sizeof(wp));
    roz_conf_get("wallpaper_style", sty, sizeof(sty));
    roz_conf_get("taskbar_size", tbs, sizeof(tbs));
    set_taskbar_size(tbs);
    roz_conf_get("lock_after", lk, sizeof(lk));  /* ধাপ ৪২y: মিনিট; 0 = নিজে থেকে নয় */
    lock_min = atoi(lk);
    if (lock_min < 0 || lock_min > 1440) lock_min = 0;
    set_wallpaper(wp, !strcmp(sty, "fill"));
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *v = strchr(line, '=');
        if (line[0] == '#' || !v) continue;
        *v++ = '\0';
        v[strcspn(v, "\r\n")] = '\0';
        if (!strcmp(line, "utc_offset")) {
            int sign = 1, hh = 0, mm = 0;
            if (*v == '-') { sign = -1; v++; } else if (*v == '+') v++;
            sscanf(v, "%d:%d", &hh, &mm);
            utc_offset_min = sign * (hh * 60 + mm);
        }
    }
    fclose(f);
}

static void accept_client(void)
{
    int fd = accept(listen_fd, NULL, NULL), i;
    if (fd < 0) return;
    for (i = 0; i < MAXCLI; i++) {
        if (!clients[i].used) {
            memset(&clients[i], 0, sizeof(clients[i]));
            clients[i].used = 1;
            clients[i].fd = fd;
            return;
        }
    }
    close(fd);
}

static void shutdown_clients(void)
{
    int i;
    for (i = 0; i < MAXCLI; i++) {
        if (clients[i].used && clients[i].pid > 0) kill(-clients[i].pid, SIGTERM);
    }
    for (i = 0; i < MAXCLI; i++) if (clients[i].used) drop_client(&clients[i]);
}

int main(int argc, char **argv)
{
    struct sockaddr_un a;
    struct termios tio;
    long last_clock = 0;
    int start_term = 0, i0, autostart_tick = 0;

    for (i0 = 1; i0 < argc; i0++) {
        if (!strcmp(argv[i0], "-t")) start_term = 1;
        else if (!strcmp(argv[i0], "-k")) gfx_input_keyboard_only(1);   /* init: serial আলাদা */
    }
    setenv("ROZWM_SERVER", "1", 1);
    fixed_setup();                               /* ধাপ ৪২প */
    lock_setup();                                /* ধাপ ৪২y */
    if (gfx_init_fullscreen() < 0) {
        perror("rozwm: /dev/fb0");
        return 1;
    }
    gfx_raw_keys(1);          /* ধাপ ১৮ক: কাঁচা কী (চাপা/ছাড়া) → সামনের উইন্ডোতে WM_RAWKEY */
    S = gfx_screen();
    W = gfx_width();
    H = gfx_height();
    T = ui_theme_get();
    /* কনসোলের Ctrl+C আমাদের জন্য সাধারণ কী (সামনের টার্মিনালে যাবে) */
    if (tcgetattr(0, &tio) == 0) {
        tio.c_lflag &= ~ISIG;
        tcsetattr(0, TCSANOW, &tio);
    }
    signal(SIGINT, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    want_resolution();                           /* ধাপ ৪২aw: লোগোর আগেই, মাঝখানে পর্দা না বদলায় */
    show_splash();
    load_config();
    load_user_icons();                           /* ধাপ ১৯চ: /home/Desktop */

    listen_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    strcpy(a.sun_path, ROZWM_SOCKET);
    if (listen_fd < 0 || bind(listen_fd, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(listen_fd, 16) < 0) {
        gfx_quit();
        fprintf(stderr, "rozwm: %s: %s (is rozwm already running?)\n", ROZWM_SOCKET, strerror(errno));
        return 1;
    }
    sec_fd = open("/dev/fb0", O_RDONLY | O_CLOEXEC);      /* ধাপ ৪২ধ */
    splash_wait();
    load_applets();                              /* ধাপ ৩০ঘ: প্যানেলের তথ্য */
    load_disabled();                             /* ধাপ ৩৬ট: আগে — বন্ধগুলো চালু নয় */
    load_apps();                                 /* ধাপ ৩৮ঙ: taskbar/title-এর .app icon — Start খোলার আগেও */
    {                                            /* ধাপ ৩৮জ: Files-এর বাঁ প্যানেলের ফোল্ডারগুলো (না থাকলে) */
        static const char *const ud[] = { "Desktop", "Downloads", "Documents", "Pictures", "Music", "Videos" };
        unsigned k;
        for (k = 0; k < sizeof(ud) / sizeof(ud[0]); k++) roz_home_dir(ud[k]);
    }
    autostart_scan();                            /* ধাপ ৩০ঘ: /usr/share/autostart */
    mx = W / 2;
    my = H / 2;
    damage_all();
    render();
    if (start_term) spawn_terminal(NULL, 0);

    while (running) {
        struct pollfd p[MAXCLI + 4];
        int np = 0, i, k, evfds[4], nev;
        int cli_index[MAXCLI + 4];
        long t = now_ms();
        gfx_event ev;

        nev = gfx_event_fds(evfds, 4);
        for (i = 0; i < nev; i++) { p[np].fd = evfds[i]; p[np].events = POLLIN; p[np].revents = 0; cli_index[np++] = -1; }
        p[np].fd = listen_fd; p[np].events = POLLIN; p[np].revents = 0; cli_index[np++] = -2;
        for (i = 0; i < MAXCLI; i++) {
            if (!clients[i].used) continue;
            p[np].fd = clients[i].fd; p[np].events = POLLIN; p[np].revents = 0; cli_index[np++] = i;
        }
        {
            int anim = anim_tick();              /* ধাপ ৩২চ: জানালার animation */
            poll(p, (unsigned long)np, ndmg || dmg_full ? 0 : anim || (srch_open && fq_n) ? 15 :
                 srch_open && (sem_due || sem_fd >= 0) ? 50 : upd_alpha > 0 ? 100 : 250);   /* ৩৬চ; ৩৭ঘ; ৪১ক: বারের লেখা চললে */
        }
        if (srch_open && sem_poll()) {                    /* ধাপ ৩৭ঘ: অর্থে মেলার ফল */
            int keep = sr_sel;
            srch_filter();
            if (keep < sr_n) sr_sel = keep;
            srch_damage();
        }
        if (srch_open && fq_n && fidx_step(10) && sq_len && sr_n < SR_MAX) {   /* ধাপ ৩৬চ: ফাইলের তালিকা পেছনে */
            int keep = sr_sel;
            srch_filter();
            if (keep < sr_n) sr_sel = keep;
            srch_damage();
        }

        for (k = 0; k < np; k++) {
            if (!(p[k].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            if (cli_index[k] == -2) accept_client();
            else if (cli_index[k] >= 0 && clients[cli_index[k]].used) read_client(&clients[cli_index[k]]);
        }
        {   /* ধাপ ৪২ধ: অনুমতির জানালা খুলল বা বন্ধ হলো — কার্নেল পর্দা বদলেছে, তাই পুরোটা একবার */
            static int gen;
            int g = ioctl(sec_fd, FBIO_ROZ_DRAWN, gen);
            if (g > 0 && g != gen) {
                gen = g;
                if (screen_changed()) load_config();      /* ধাপ ৪২aw */
                damage_all();
                render();
                ioctl(sec_fd, FBIO_ROZ_DRAWN, gen);
            }
        }
        while (gfx_poll_event(&ev, 0)) {
            last_input = now_ms();                       /* ধাপ ৪২y */
            /* ধাপ ৩৪চ: নিরাপদে বন্ধের প্রশ্ন খোলা — Enter = তবুও বন্ধ, Esc = বাতিল */
            if (exit_prompt && ev.type == GFX_EV_KEY) {
                if (ev.key == '\n' || ev.key == '\r') exit_answer(1);
                else if (ev.key == GFX_KEY_ESC) exit_answer(0);
                continue;
            }
            /* ধাপ ৩৪চ: Windows কী চেপে রাখা অবস্থায় অন্য কী = শর্টকাট (Win+E = Files), অ্যাপে যায় না */
            if (super_down && ev.type == GFX_EV_KEY) {
                super_used = 1;
                if (ev.key == 'e' || ev.key == 'E' || ev.key == 5) {
                    if (menu_open) open_menu(0);
                    spawn("files");
                } else if (ev.key == 'l' || ev.key == 'L' || ev.key == 12) lock_now(0);     /* ধাপ ৪২y: Win+L */
                continue;
            }
            /* ধাপ ৩৬ঝ: পুরো-পর্দার জানালা (screen saver) সব কী পায়; Ctrl+Alt+Del = সেটা বন্ধ করা */
            if (ev.type == GFX_EV_KEY && fs_window() >= 0) {
                int fsw = fs_window();
                if ((ev.mods & GFX_MOD_CTRL) && (ev.mods & GFX_MOD_ALT) && ev.key == GFX_KEY_DELETE) request_close(fsw);
                else send_msg(wins[fsw].cl, WM_KEY, (uint32_t)wins[fsw].id, ev.key, ev.mods, 0, 0, 0, NULL);
                continue;
            }
            if (ev.type == GFX_EV_KEY && ev.key == GFX_KEY_PRINT) {
                take_screenshot((ev.mods & GFX_MOD_ALT) != 0);   /* ধাপ ২৭ক */
            } else if (ev.type == GFX_EV_KEY && (((ev.mods & GFX_MOD_CTRL) && (ev.mods & GFX_MOD_SHIFT) &&
                                                  ev.key == GFX_KEY_ESC) ||
                                                 ((ev.mods & GFX_MOD_CTRL) && (ev.mods & GFX_MOD_ALT) &&
                                                  ev.key == GFX_KEY_DELETE))) {
                /* ধাপ ৩০গ: Ctrl+Shift+Esc / Ctrl+Alt+Del = Task Manager (Settings > Processes) — আটকে
                 * থাকা প্রোগ্রাম বন্ধ করতে; সামনের উইন্ডো এই কী পায় না */
                if (menu_open) open_menu(0);
                spawn("settings processes");
            } else if (ev.type == GFX_EV_KEY && ev.key == GFX_KEY_ESC && (ev.mods & GFX_MOD_CTRL) &&
                       !(ev.mods & (GFX_MOD_SHIFT | GFX_MOD_ALT))) {
                open_menu(!menu_open);                   /* ধাপ ৩২চ: Ctrl+Esc = Start (Windows-এর মতো) */
            } else if (ev.type == GFX_EV_KEY && ev.key == GFX_KEY_F4 && (ev.mods & GFX_MOD_ALT) &&
                       !(ev.mods & (GFX_MOD_CTRL | GFX_MOD_SHIFT))) {
                /* ধাপ ৩৬চ: Alt+F4 = সামনের জানালা বন্ধ ([X]-এর মতো — অ্যাপ "Save?" জিজ্ঞেস করতে পারে);
                 * মেনু খোলা থাকলে আগে মেনু বন্ধ। অ্যাপে যায় না */
                if (menu_open) open_menu(0);
                else if (ctx_open) ctx_close();
                else if (focus >= 0 && wins[focus].used && !wins[focus].minimized) request_close(focus);
            } else if (ev.type == GFX_EV_KEY) {
                if (srch_key(ev.key)) { }                /* ধাপ ৩৬চ: খোঁজার প্যানেল খোলা */
                else if (menu_open && ev.key == GFX_KEY_ESC) open_menu(0);
                else if (menu_open && modern()) menu_key(ev.key);   /* ধাপ ৩২চ: Start-এ খোঁজা */
                else if (menu_open) menu_key_classic(ev.key);       /* ধাপ ৩৪চ: Classic-এ কিবোর্ড */
                /* ধাপ ৩৪চ: ডেস্কটপে (জানালা ফোকাসে না থাকলে) Tab/তীর = আইকন বাছাই, Enter = খোলা */
                else if ((desk_focus || focus < 0) && desk_key(ev.key)) { }
                else if (desk_focus && !menu_open && ev.key == 1) {   /* ধাপ ৩৮ঘ: Ctrl+A = সব বাছাই */
                    ctx_icon = -1;
                    ctx_do(CX_SELALL);
                }
                else if (desk_focus && !menu_open && ev.key == GFX_KEY_DELETE && marked_count() > 1) {
                    int idx[MAXUSER];
                    if (marked_files(idx, MAXUSER) > 0) { ctx_icon = idx[0]; ctx_do(CX_DELETE); }   /* ৩৮ঘ: সব বাছা */
                }
                else if (desk_focus && !menu_open && ev.key == GFX_KEY_DELETE && icon_sel >= NICONS &&
                         icon_sel < nicons_total()) {
                    ctx_icon = icon_sel;                 /* ডান-ক্লিক মেনুর "Delete..." — deldlg জিজ্ঞেস করে */
                    ctx_do(CX_DELETE);
                }
                else if (desk_focus && !menu_open && (ev.key == 3 || ev.key == 24) && marked_count() > 1) {
                    int idx[MAXUSER];
                    if (marked_files(idx, MAXUSER) > 0) { ctx_icon = idx[0]; ctx_do(ev.key == 3 ? CX_COPY : CX_CUT); }   /* ৩৮ঘ */
                }
                /* ধাপ ৩৩ঝ: ডেস্কটপে Ctrl+C / Ctrl+X / Ctrl+V / F2 (ডান-ক্লিক মেনুর একই কাজ) */
                else if (desk_focus && !menu_open && (ev.key == 3 || ev.key == 24 || ev.key == GFX_KEY_F2) &&
                         icon_sel >= NICONS && icon_sel < nicons_total() && uicons[icon_sel - NICONS].kind != UK_APP &&
                         !(ev.key == 24 && uicons[icon_sel - NICONS].kind == UK_LOCKED)) {   /* তালায় শুধু কপি */
                    ctx_icon = icon_sel;
                    ctx_do(ev.key == 3 ? CX_COPY : ev.key == 24 ? CX_CUT : CX_RENAME);
                }
                else if (desk_focus && !menu_open && ev.key == 22) {
                    struct stat cst;
                    if (stat(CLIP_FILE, &cst) == 0) { ctx_icon = -1; ctx_do(CX_PASTE); }
                }
                else if (focus >= 0 && wins[focus].used)
                    send_msg(wins[focus].cl, WM_KEY, (uint32_t)wins[focus].id, ev.key,
                             ev.mods | (ev.key == '\t' && shift_down ? GFX_MOD_SHIFT : 0), 0, 0, 0, NULL);   /* ৩৪চ: Shift+Tab */
            } else if (ev.type == GFX_EV_KEY_DOWN || ev.type == GFX_EV_KEY_UP) {
                /* ধাপ ৩৪চ: Shift আর Windows কীর অবস্থা */
                if (ev.key == GFX_KEY_LSHIFT || ev.key == GFX_KEY_RSHIFT) shift_down = ev.type == GFX_EV_KEY_DOWN;
                if (ev.key == GFX_KEY_LSUPER || ev.key == GFX_KEY_RSUPER) {
                    if (ev.type == GFX_EV_KEY_DOWN && !ev.repeat && !super_down) { super_down = 1; super_used = 0; }
                    else if (ev.type == GFX_EV_KEY_UP) {
                        if (ptt_on) { ptt_on = 0; rozy_ptt(0); }            /* whisper ধাপ ঙ */
                        if (super_down && !super_used && !exit_pending) open_menu(!menu_open);   /* একা চাপা = Start */
                        super_down = 0;
                    }
                    continue;                            /* অ্যাপে যায় না */
                }
                /* whisper ধাপ ঙ: Win+V চেপে ধরে কথা = Rozy (ছাড়লে শেষ) */
                if ((ev.key == 'v' || ev.key == 'V') && ((super_down && ev.type == GFX_EV_KEY_DOWN) || ptt_on)) {
                    if (ev.type == GFX_EV_KEY_DOWN && !ev.repeat && !ptt_on) { ptt_on = 1; super_used = 1; rozy_ptt(1); }
                    else if (ev.type == GFX_EV_KEY_UP && ptt_on) { ptt_on = 0; rozy_ptt(0); }
                    continue;
                }
                if (super_down && ev.type == GFX_EV_KEY_DOWN && ev.key != GFX_KEY_LSHIFT && ev.key != GFX_KEY_RSHIFT &&
                    ev.key != GFX_KEY_LCTRL && ev.key != GFX_KEY_RCTRL && ev.key != GFX_KEY_LALT && ev.key != GFX_KEY_RALT) {
                    super_used = 1;
                    continue;
                }
                /* ধাপ ১৮ক: কার্নেলের মতো করেই বাঁধা (বিট 16-18 Shift 1/Ctrl 2/Alt 4) */
                int32_t raw = ev.key | (ev.type == GFX_EV_KEY_UP ? 0x40000000 : 0) | (ev.repeat ? 0x20000000 : 0) |
                              (((ev.mods & GFX_MOD_SHIFT) ? 1 : 0) | ((ev.mods & GFX_MOD_CTRL) ? 2 : 0) |
                               ((ev.mods & GFX_MOD_ALT) ? 4 : 0)) << 16;
                if (!menu_open && focus >= 0 && wins[focus].used)
                    send_msg(wins[focus].cl, WM_RAWKEY, (uint32_t)wins[focus].id, raw, 0, 0, 0, 0, NULL);
            } else {
                mouse_event(&ev);
            }
        }
        exit_check();                                   /* ধাপ ৩৪চ */
        if (shot_nwait) shot_poll();                    /* ধাপ ২৭ক-৩: পেছনের সেভ শেষ হলো কিনা */
        if (shot_nwait && now_ms() - shot_last_ms > 120000) shot_nwait = 0;   /* সেভকারী সাড়া দেয়নি */
        if (osd[0] && now_ms() > osd_until && !shot_nwait) set_osd("");   /* ধাপ ২৭ক */
        usb_mount_watch();                              /* ধাপ ৩৮ঠ */
        /* [X]-এর পর সাড়া না দেওয়া অ্যাপ */
        for (i = 0; i < MAXWIN; i++) {
            if (wins[i].used && wins[i].close_at && t > wins[i].close_at) {
                struct client *c = wins[i].cl;
                if (c && c->pid > 0) kill(-c->pid, SIGKILL), kill(c->pid, SIGKILL);
                wins[i].close_at = 0;
                if (c) drop_client(c);
            }
        }
        while (waitpid(-1, NULL, WNOHANG) > 0) {
        }
        {                                        /* ধাপ ৪১ক: উপরের বারে আপডেটের অবস্থা (প্রতি ~১০০ ms) */
            static long last_upd;
            if (t - last_upd >= 100) { last_upd = t; upd_tick(t); }
        }
        {                                        /* ধাপ ৩৬ষ: Rozy (প্রতি ~২৫০ ms) */
            static long last_rozy;
            if (t - last_rozy >= 200) {
                last_rozy = t;
                if (rozy_changed() && load_applets()) damage(0, 0, W, PANEL_H);
                wm_commands();
            }
        }
        if (t - last_clock > 1000) {
            last_clock = t;
            lock_tick();                         /* ধাপ ৪২y */
            damage(W - 220, 0, 220, PANEL_H);
            /* ধাপ ১৯চ: Settings-এ বদল (ওয়ালপেপার) আর /home/Desktop-এ নতুন/মোছা আইকন */
            if (conf_changed()) { load_config(); damage(0, 0, W, H); }
            if (load_user_icons()) damage_icons();
            update_net();                        /* ধাপ ২১: tray-এর নেটওয়ার্ক চিহ্ন */
            update_snd();                        /* ধাপ ৩৩খ: শব্দ (volume কমান্ডে বদলালেও) */
            update_usb();                        /* ধাপ ৩৪চ: USB যন্ত্র / মাইক আইকন */
            if (load_disabled()) { applet_sig[0] = 0; autostart_scan(); }   /* ধাপ ৩৬ট: Startup apps বদলেছে */
            if (load_applets()) damage(0, 0, W, PANEL_H);   /* ধাপ ৩০ঘ */
            wm_commands();                       /* whisper ধাপ ঙ: Rozy (জানালা বন্ধ, screenshot, shutdown) */
            if (++autostart_tick >= 10) { autostart_tick = 0; autostart_scan(); }
        }
        render();
    }

    shutdown_clients();
    close(listen_fd);
    gfx_quit();
    if (exit_action == 'r' || exit_action == 'p') setenv("ROZ_DESK_DOWN", "1", 1);       /* ধাপ ৪২ab: stopall.h */
    if (exit_action == 'r') execl("/bin/reboot", "reboot", (char *)NULL);
    if (exit_action == 'p') execl("/bin/poweroff", "poweroff", (char *)NULL);
    if (exit_action == 's') return ROZWM_SIGNOUT;    /* ধাপ ৪২প: rozlogin আবার লগইন পর্দা দেখায় */
    return 0;
}
