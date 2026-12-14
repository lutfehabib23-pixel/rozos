/* rozsaver 1.0.0 (rozpkg প্যাকেজ) — screen saver: ডেস্কটপের ছবির ওপরে একটা চরিত্র (হিরো)
 * taskbar-এর ওপর দিয়ে হেঁটে আসে, নিজে নিজে হাঁটে, লাফায়, ঘুষি-লাথি মারে, চলে যায়, আবার আসে।
 * লাগে rozOS 0.36.8+ (rozwm-এর WMF_FULLSCREEN)।
 *
 *   rozsaver                      রাখা হিরো (না থাকলে নমুনা /usr/share/games/fighter-hero.sprite)
 *   rozsaver my.sprite            এবার শুধু এই চরিত্র (রাখা হয় না)
 *   rozsaver -s 2                 দ্বিগুণ বড় (১–৪)
 *   rozsaver -t 30                ৩০ সেকেন্ড পরে নিজে বন্ধ (পরীক্ষার জন্য)
 *   rozsaver --settings           জানালা: হিরো বাছাই (rozsprite-এর .sprite), মাপ, Try it
 *   rozsaver --hero FILE|default [-s N]   টার্মিনাল থেকে হিরো আর মাপ রাখা
 * রাখা হয় $HOME/.config/rozsaver.conf-এ (hero=, scale=)।
 *
 * মাউস নাড়ালে, ক্লিক করলে বা যেকোনো কী চাপলে বন্ধ। Ctrl+Alt+Del = rozwm নিজে বন্ধ করে।
 *
 * কীভাবে: rozwm-এ WMF_FULLSCREEN জানালা (ফ্রেম/প্যানেল/taskbar ছাড়া, সবার ওপরে, সব মাউস-কী
 * এখানে); rozwm সেই জানালার বাফারে শুরুতেই এখনকার ডেস্কটপ এঁকে দেয় (আইকন, খোলা জানালা —
 * যা দেখা যাচ্ছিল সব, কার্সর ছাড়া) — সেটাই পটভূমি।
 * librozgfx-এর জানালা ব্যবহার করা হয়নি — rozwm-এর সাথে সরাসরি কথা (rozwm_proto.h), যাতে
 * librozgfx না বদলিয়েই পুরো-পর্দার পতাকা পাঠানো যায়। চরিত্র librozgame-এর game_sprite_*
 * (rozsprite-এর .sprite); আঁকা নিজের — শুধু চরিত্রের চারপাশের জায়গা প্রতি ফ্রেমে বদলায়। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include <math.h>
#include <sys/ioctl.h>
#include <sys/fb.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <rozgfx.h>
#include <rozgame.h>
#include <rozui.h>
#include "rozwm_proto.h"
#include <sys/stat.h>

#define FPS 30
#define DEFAULT_SPRITE "/usr/share/games/fighter-hero.sprite"
#define VERSION "1.0.0"

/* ---------- রাখা পছন্দ: হিরো আর মাপ ---------- */
static char cfg_hero[512];
static int cfg_scale = 1;

static void conf_path(char *out, size_t n)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s/.config/rozsaver.conf", home && *home ? home : "/home");
}

static void conf_load(void)
{
    char p[600], line[600];
    FILE *f;
    conf_path(p, sizeof(p));
    f = fopen(p, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "hero=", 5)) snprintf(cfg_hero, sizeof(cfg_hero), "%s", line + 5);
        else if (!strncmp(line, "scale=", 6)) cfg_scale = atoi(line + 6);
    }
    fclose(f);
    if (cfg_scale < 1) cfg_scale = 1;
    if (cfg_scale > 4) cfg_scale = 4;
}

static int conf_save(void)
{
    char p[600], dir[600], *sl;
    FILE *f;
    conf_path(p, sizeof(p));
    snprintf(dir, sizeof(dir), "%s", p);
    sl = strrchr(dir, '/');
    if (sl) { *sl = 0; mkdir(dir, 0755); }
    f = fopen(p, "w");
    if (!f) return -1;
    fprintf(f, "# rozsaver - rozsaver --settings\nhero=%s\nscale=%d\n", cfg_hero, cfg_scale);
    return fclose(f);
}

/* রাখা হিরো, না থাকলে/না খুললে নমুনা */
static const char *hero_path(void)
{
    struct stat st;
    if (cfg_hero[0] && stat(cfg_hero, &st) == 0) return cfg_hero;
    return DEFAULT_SPRITE;
}

static int W, H, ground;                 /* পর্দা; ground = পায়ের রেখা (taskbar-এর ঠিক ওপরে) */
static uint32_t *desk;                   /* ডেস্কটপের ছবি (স্থির) */
static uint32_t *back;                   /* তৈরি হওয়া ফ্রেম */
static uint32_t *shm_px;                 /* rozwm-এর বাফার (stride = W) */
static int wm_fd = -1;
static uint32_t wm_win;
static unsigned char rbuf[sizeof(struct wm_msg) * 8];
static size_t rlen;
static unsigned rnd_state;

static long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static int rnd(int lo, int hi)           /* lo..hi দুটোই সহ */
{
    rnd_state = rnd_state * 1103515245u + 12345u;
    return lo + (int)((rnd_state >> 8) % (unsigned)(hi - lo + 1));
}

/* ---------- পর্দার মাপ ---------- */
static int screen_size(void)
{
    struct rozos_fb_info fi;
    int fd = open("/dev/fb0", O_RDONLY);
    if (fd < 0 || ioctl(fd, FBIO_ROZ_GETINFO, &fi) < 0 || fi.bpp != 32) {
        if (fd >= 0) close(fd);
        return -1;
    }
    close(fd);
    W = (int)fi.width;
    H = (int)fi.height;
    desk = malloc((size_t)W * H * 4);
    back = malloc((size_t)W * H * 4);
    return desk && back ? 0 : -1;
}

/* taskbar-এর উচ্চতা — rozwm-এর মতোই /etc/rozos.conf-এর taskbar_size থেকে */
static int taskbar_height(void)
{
    FILE *f = fopen("/etc/rozos.conf", "r");
    char line[256];
    int h = 46;                                    /* medium (ডিফল্ট) */
    if (!f) return h;
    while (fgets(line, sizeof(line), f)) {
        char *v = strchr(line, '=');
        if (!v || strncmp(line, "taskbar_size", 12)) continue;
        v++;
        while (*v == ' ') v++;
        h = !strncmp(v, "small", 5) ? 30 : !strncmp(v, "large", 5) ? 80 : 46;
    }
    fclose(f);
    return h;
}

/* ---------- rozwm ---------- */
static int wm_send(uint32_t type, int a, int b, int c, int d, uint32_t flags, const char *text)
{
    struct wm_msg m;
    size_t done = 0;
    memset(&m, 0, sizeof(m));
    m.type = type;
    m.win = wm_win;
    m.a = a; m.b = b; m.c = c; m.d = d;
    m.flags = flags;
    if (text) strncpy(m.text, text, sizeof(m.text) - 1);
    while (done < sizeof(m)) {
        ssize_t n = write(wm_fd, (char *)&m + done, sizeof(m) - done);
        if (n <= 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

/* 1 = বার্তা পাওয়া, 0 = এখন নেই, -1 = rozwm বন্ধ */
static int wm_recv(struct wm_msg *m, int timeout_ms)
{
    for (;;) {
        struct pollfd p;
        ssize_t n;
        if (rlen >= sizeof(*m)) {
            memcpy(m, rbuf, sizeof(*m));
            memmove(rbuf, rbuf + sizeof(*m), rlen - sizeof(*m));
            rlen -= sizeof(*m);
            return 1;
        }
        p.fd = wm_fd; p.events = POLLIN; p.revents = 0;
        if (poll(&p, 1, timeout_ms) <= 0) return 0;
        n = read(wm_fd, rbuf + rlen, sizeof(rbuf) - rlen);
        if (n <= 0) return -1;
        rlen += (size_t)n;
        timeout_ms = 0;
    }
}

static int wm_open(void)
{
    struct sockaddr_un a;
    struct wm_msg m;
    int shm;
    wm_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (wm_fd < 0) return -1;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    strcpy(a.sun_path, ROZWM_SOCKET);
    if (connect(wm_fd, (struct sockaddr *)&a, sizeof(a)) < 0) return -1;
    wm_send(WM_HELLO, (int)getpid(), 0, 0, 0, 0, NULL);
    wm_send(WM_CREATE, W, H, 0, 0, WMF_FULLSCREEN | WMF_FIXED_SIZE, "rozsaver");
    for (;;) {
        int r = wm_recv(&m, 5000);
        if (r <= 0) return -1;
        if (m.type == WM_CREATED) break;
    }
    wm_win = m.win;
    if (m.a != W || m.b != H || m.c != W) {        /* পুরোনো rozwm: সাধারণ জানালা দিয়েছে */
        fprintf(stderr, "rozsaver: this desktop cannot show a full-screen window yet - update rozOS (0.36.8+)\n");
        return -2;
    }
    shm = shm_open(m.text, O_RDWR, 0);
    if (shm < 0) return -1;
    shm_px = mmap(NULL, (size_t)W * H * 4, PROT_READ | PROT_WRITE, MAP_SHARED, shm, 0);
    close(shm);
    if (shm_px == (uint32_t *)MAP_FAILED) { shm_px = NULL; return -1; }
    memcpy(desk, shm_px, (size_t)W * H * 4);       /* rozwm-এর আঁকা ডেস্কটপ */
    memcpy(back, desk, (size_t)W * H * 4);
    return 0;
}

static void present(int x, int y, int w, int h)
{
    int r;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > W) w = W - x;
    if (y + h > H) h = H - y;
    if (w <= 0 || h <= 0) return;
    for (r = y; r < y + h; r++) memcpy(shm_px + (size_t)r * W + x, back + (size_t)r * W + x, (size_t)w * 4);
    wm_send(WM_DAMAGE, x, y, w, h, 0, NULL);
}

/* ---------- আঁকা ---------- */
typedef struct { int x, y, w, h; } rect;

static rect rect_union(rect a, rect b)
{
    rect r;
    if (a.w <= 0 || a.h <= 0) return b;
    if (b.w <= 0 || b.h <= 0) return a;
    r.x = a.x < b.x ? a.x : b.x;
    r.y = a.y < b.y ? a.y : b.y;
    r.w = (a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w) - r.x;
    r.h = (a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h) - r.y;
    return r;
}

static void restore(rect r)
{
    int y;
    if (r.x < 0) { r.w += r.x; r.x = 0; }
    if (r.y < 0) { r.h += r.y; r.y = 0; }
    if (r.x + r.w > W) r.w = W - r.x;
    if (r.y + r.h > H) r.h = H - r.y;
    if (r.w <= 0 || r.h <= 0) return;              /* পুরোটা পর্দার বাইরে */
    for (y = r.y; y < r.y + r.h; y++) memcpy(back + (size_t)y * W + r.x, desk + (size_t)y * W + r.x, (size_t)r.w * 4);
}

static inline uint32_t blend(uint32_t d, uint32_t s, uint32_t a)
{
    uint32_t ia = 255 - a;
    uint32_t rr = (((s >> 16) & 255) * a + ((d >> 16) & 255) * ia) / 255;
    uint32_t gg = (((s >> 8) & 255) * a + ((d >> 8) & 255) * ia) / 255;
    uint32_t bb = ((s & 255) * a + (d & 255) * ia) / 255;
    return 0xFF000000u | (rr << 16) | (gg << 8) | bb;
}

/* পায়ের নিচে ছায়া (লাফে ছোট আর হালকা) */
static rect draw_shadow(int cx, int cy, int rx, int alpha)
{
    rect r = { cx - rx, cy - rx / 4, 2 * rx + 1, rx / 2 + 1 };
    int ry = rx / 4 > 1 ? rx / 4 : 1, x, y;
    for (y = -ry; y <= ry; y++)
        for (x = -rx; x <= rx; x++) {
            float d = (float)x * x / ((float)rx * rx) + (float)y * y / ((float)ry * ry);
            int px = cx + x, py = cy + y;
            if (d > 1 || px < 0 || py < 0 || px >= W || py >= H) continue;
            back[(size_t)py * W + px] = blend(back[(size_t)py * W + px], 0, (uint32_t)(alpha * (1 - d)));
        }
    return r;
}

/* চরিত্রের এখনকার ফ্রেম: (fx, fy) = পা, scale = পূর্ণসংখ্যা গুণ; ফেরত = বদলানো জায়গা */
static rect draw_sprite(const game_sprite *s, int fx, int fy, int scale)
{
    rect r = { 0, 0, 0, 0 };
    const game_sprite_def *d = s->def;
    const game_sheet *sh;
    const gfx_surface *src;
    int f, sx0, sy0, ax, x, y, flip = s->flip & GAME_FLIP_X;
    if (!d || !d->nactions) return r;
    sh = d->act[s->action].sheet;
    if (!sh || !sh->img || !sh->img->surf || sh->count <= 0) return r;
    src = sh->img->surf;
    f = game_sprite_frame(s) % sh->count;
    sx0 = (f % sh->cols) * sh->fw;
    sy0 = (f / sh->cols) * sh->fh;
    ax = flip ? d->cell_w - d->ax : d->ax;
    r.x = fx - ax * scale;
    r.y = fy - d->ay * scale;
    r.w = sh->fw * scale;
    r.h = sh->fh * scale;
    for (y = 0; y < r.h; y++) {
        int py = r.y + y;
        const uint32_t *srow;
        if (py < 0 || py >= H) continue;
        srow = src->px + (size_t)(sy0 + y / scale) * src->stride + sx0;
        for (x = 0; x < r.w; x++) {
            int px = r.x + x, sx = x / scale;
            uint32_t p, a;
            if (px < 0 || px >= W) continue;
            p = srow[flip ? sh->fw - 1 - sx : sx];
            a = p >> 24;
            if (!a) continue;
            back[(size_t)py * W + px] = a == 255 ? (p | 0xFF000000u) : blend(back[(size_t)py * W + px], p, a);
        }
    }
    return r;
}

/* ---------- চরিত্রের পরিচালক ---------- */
enum { ST_WAIT, ST_ENTER, ST_ACT, ST_LEAVE };

typedef struct {
    game_sprite_def *def;
    game_sprite spr;
    float x, hop;                 /* পায়ের x; লাফের উচ্চতা (পিক্সেল, ওপরে ধনাত্মক) */
    int state, face;              /* face +1 ডানে, -1 বাঁয়ে */
    float target, speed;          /* হাঁটার লক্ষ্য */
    float t_act, t_left;          /* এই কাজে কতক্ষণ বাকি; দৃশ্যে কতক্ষণ বাকি */
    float jump_t, jump_len, jump_vx;
    int combo;                    /* বাকি ঘুষি/লাথি */
    int scale;
} actor;

static int has(const actor *a, const char *n) { return game_sprite_find(a->def, n) >= 0; }

static void play(actor *a, const char *n, int restart)
{
    if (!has(a, n)) n = has(a, "idle") ? "idle" : a->def->act[0].name;
    game_sprite_play(&a->spr, n);
    if (restart) game_sprite_restart(&a->spr);
}

static int is_action(const actor *a, const char *n) { return !strcmp(game_sprite_action_name(&a->spr), n); }

static void set_face(actor *a, int f)
{
    a->face = f;
    a->spr.flip = f < 0 ? GAME_FLIP_X : 0;
}

static float half_w(const actor *a) { return a->def->cell_w * a->scale * 0.5f; }

static void walk_to(actor *a, float tx)
{
    a->target = tx;
    set_face(a, tx >= a->x ? 1 : -1);
    play(a, "walk", 0);
}

/* দৃশ্যের ভেতরে পরের কাজ বাছাই */
static void next_action(actor *a)
{
    int r = rnd(0, 99);
    float lo = W * 0.12f, hi = W * 0.88f;
    a->target = -1e9f;
    if (a->combo > 0) {                                     /* ঘুষি-লাথির ধারা চলছে */
        a->combo--;
        play(a, rnd(0, 2) ? "punch" : "kick", 1);
        return;
    }
    if (r < 16) {                                           /* একটু দূরে হেঁটে যাওয়া (১–৩ চরিত্র-চওড়া) */
        float d = (float)rnd(a->def->cell_w * a->scale, 3 * a->def->cell_w * a->scale), tx;
        tx = a->x + (rnd(0, 1) ? d : -d);
        if (tx < lo) tx = a->x + d;
        if (tx > hi) tx = a->x - d;
        if (tx < lo) tx = lo;
        if (tx > hi) tx = hi;
        walk_to(a, tx);
    } else if (r < 40 && has(a, "punch")) {                 /* ঘুষির ধারা */
        a->combo = rnd(0, 2);
        play(a, "punch", 1);
    } else if (r < 55 && has(a, "kick")) {
        a->combo = rnd(0, 1);
        play(a, "kick", 1);
    } else if (r < 70 && has(a, "jump")) {                  /* লাফ — কখনো সামনে */
        const game_sprite_action *ac = &a->def->act[game_sprite_find(a->def, "jump")];
        play(a, "jump", 1);
        a->jump_t = 0;
        a->jump_len = ac->count / (ac->fps > 0 ? ac->fps : 12);
        if (a->jump_len < 0.4f) a->jump_len = 0.4f;
        a->jump_vx = rnd(0, 1) ? a->face * a->speed * 1.3f : 0;
    } else if (r < 78 && has(a, "crouch")) {
        play(a, "crouch", 1);
        a->t_act = rnd(6, 14) / 10.0f;
    } else if (r < 84 && has(a, "hurt")) {                  /* যেন কেউ মারল */
        play(a, "hurt", 1);
    } else if (r < 90) {                                    /* ঘুরে দাঁড়ানো */
        set_face(a, -a->face);
        play(a, "idle", 0);
        a->t_act = rnd(5, 12) / 10.0f;
    } else {
        play(a, "idle", 0);
        a->t_act = rnd(10, 25) / 10.0f;
    }
}

static void actor_start(actor *a)
{
    float hw = half_w(a);
    int from_left = rnd(0, 1);
    a->x = from_left ? -hw : W + hw;
    a->hop = 0;
    a->combo = 0;
    a->state = ST_ENTER;
    a->t_left = rnd(20, 40);                                /* দৃশ্যে ২০–৪০ সেকেন্ড */
    walk_to(a, from_left ? (float)rnd(W / 6, W / 2) : (float)rnd(W / 2, W * 5 / 6));
}

static void actor_update(actor *a, float dt)
{
    float hw = half_w(a);
    switch (a->state) {
    case ST_WAIT:
        a->t_act -= dt;
        if (a->t_act <= 0) actor_start(a);
        return;
    case ST_ENTER:
    case ST_LEAVE:
    case ST_ACT:
        break;
    }
    a->t_left -= dt;

    /* হাঁটা (ঢোকা, বেরোনো, দৃশ্যের ভেতরে) */
    if (a->target > -1e8f) {
        float step = a->speed * dt;
        if (fabsf(a->target - a->x) <= step) {
            a->x = a->target;
            a->target = -1e9f;
            if (a->state == ST_LEAVE) {                     /* পর্দার বাইরে — একটু পরে আবার */
                a->state = ST_WAIT;
                a->t_act = rnd(15, 40) / 10.0f;
                return;
            }
            a->state = ST_ACT;
            play(a, "idle", 0);
            a->t_act = rnd(5, 12) / 10.0f;
        } else {
            a->x += a->target > a->x ? step : -step;
        }
    } else if (is_action(a, "jump") && a->jump_len > 0) {   /* লাফ: ওপরে-নিচে কোডে */
        float u;
        a->jump_t += dt;
        u = a->jump_t / a->jump_len;
        if (u >= 1) { u = 1; a->jump_len = 0; }
        a->hop = 4 * u * (1 - u) * a->def->cell_h * a->scale * 0.55f;
        a->x += a->jump_vx * dt;
        if (a->x < hw) a->x = hw;
        if (a->x > W - hw) a->x = W - hw;
    } else if (a->state == ST_ACT) {
        int done = game_sprite_done(&a->spr);
        int looping = !done && (is_action(a, "idle") || is_action(a, "crouch") || is_action(a, "walk"));
        if (looping) a->t_act -= dt;
        if (done || (looping && a->t_act <= 0)) {
            a->hop = 0;
            if (a->t_left <= 0) {                           /* দৃশ্য শেষ: কাছের পাশ দিয়ে বেরিয়ে যাওয়া */
                a->state = ST_LEAVE;
                walk_to(a, a->x < W / 2 ? -hw * 1.2f : W + hw * 1.2f);
            } else {
                next_action(a);
            }
        }
    }
    game_sprite_update(&a->spr, dt);
}

/* ---------- --settings: হিরো বাছাইয়ের জানালা ---------- */
static void checker(gfx_surface *s, int x, int y, int w, int h)
{
    int a, b;
    for (b = 0; b < h; b += 8)
        for (a = 0; a < w; a += 8)
            gfx_fill_rect(s, x + a, y + b, a + 8 > w ? w - a : 8, b + 8 > h ? h - b : 8,
                          ((a + b) / 8) & 1 ? GFX_RGB(200, 200, 205) : GFX_RGB(235, 235, 240));
}

static int settings_gui(void)
{
    ui_ctx uc, *u = &uc;
    const struct ui_theme *T;
    game_sprite_def *def = NULL;
    game_sprite spr;
    char status[200] = "", acts[200];
    int scale, reload = 1, i;
    long last = 0;
    if (gfx_init_window("Screen saver", 560, 400) < 0) { fprintf(stderr, "rozsaver: needs the screen\n"); return 1; }
    ui_init(u);
    T = ui_theme_get();
    scale = cfg_scale;
    while (ui_run(u)) {
        gfx_surface *s = u->s;
        int x = 16, y = 16;
        u->tick_ms = 80;
        if (reload) {
            game_sprite_free(def);
            def = game_sprite_load(hero_path());
            if (def) {
                game_sprite_init(&spr, def);
                if (game_sprite_find(def, "walk") >= 0) game_sprite_play(&spr, "walk");
                acts[0] = 0;
                for (i = 0; i < def->nactions; i++) {
                    size_t n = strlen(acts);
                    snprintf(acts + n, sizeof(acts) - n, "%s%s", i ? " " : "", def->act[i].name);
                }
            } else snprintf(acts, sizeof(acts), "(cannot load)");
            reload = 0;
        }
        if (def && u->now - last >= 1000 / 12) {
            float dt = (u->now - last) / 1000.0f;
            game_sprite_update(&spr, dt > 0.2f ? 0.08f : dt);
            last = u->now;
        }
        gfx_clear(s, T->window_bg);
        ui_label(s, x, y, "Hero (the character that walks on the taskbar):", T->text);
        y += 24;
        ui_label(s, x, y, cfg_hero[0] ? cfg_hero : "the sample hero (Fighter)", T->text_dim);
        y += 28;
        checker(s, x, y, 160, 160);
        if (def) {                                   /* চলন্ত ছবি */
            const game_sheet *sh = def->act[spr.action].sheet;
            if (sh && sh->img && sh->img->surf && sh->count > 0) {
                int f = game_sprite_frame(&spr) % sh->count;
                gfx_blit_alpha(s, x + (160 - sh->fw) / 2, y + (160 - sh->fh) / 2, sh->img->surf,
                               (f % sh->cols) * sh->fw, (f / sh->cols) * sh->fh, sh->fw, sh->fh);
            }
        }
        gfx_rect(s, x - 1, y - 1, 162, 162, T->dark);
        {
            int bx = x + 180, by = y;
            if (ui_do_button(u, bx, by, 160, 28, "Choose hero...")) {
                char p[512];
                snprintf(p, sizeof(p), "%s", cfg_hero[0] ? cfg_hero : "/home");
                if (ui_filedlg("Choose a hero (.sprite)", p, sizeof(p), 0)) {
                    game_sprite_def *t = game_sprite_load(p);
                    if (!t) ui_msgbox("Screen saver", "This is not a character file.\nChoose a .sprite made by rozsprite.", UI_MB_OK | UI_MB_ERROR);
                    else {
                        game_sprite_free(t);
                        snprintf(cfg_hero, sizeof(cfg_hero), "%s", p);
                        snprintf(status, sizeof(status), conf_save() == 0 ? "Saved." : "Could not save the settings.");
                        reload = 1;
                    }
                }
            }
            if (ui_do_button(u, bx, by + 36, 160, 28, "Sample hero")) {
                cfg_hero[0] = 0;
                snprintf(status, sizeof(status), conf_save() == 0 ? "Saved." : "Could not save the settings.");
                reload = 1;
            }
            ui_label(s, bx, by + 80, "Size:", T->text);
            for (i = 1; i <= 4; i++) {
                char l[8];
                snprintf(l, sizeof(l), "%dx", i);
                if (ui_do_radio(u, bx + 50 + (i - 1) * 60, by + 80, l, &scale, i)) {
                    cfg_scale = scale;
                    snprintf(status, sizeof(status), conf_save() == 0 ? "Saved." : "Could not save the settings.");
                }
            }
            if (ui_do_button(u, bx, by + 116, 160, 28, "Try it")) {
                const char *argv2[] = { "rozsaver", NULL };
                ui_launch(argv2, NULL);
            }
        }
        y += 176;
        {
            char t[260];
            snprintf(t, sizeof(t), "Actions: %s", acts);
            ui_label(s, x, y, t, T->text_dim);
            if (def && game_sprite_find(def, "walk") < 0)
                ui_label(s, x, y + 20, "This hero has no \"walk\" - it cannot walk in.", GFX_RGB(220, 60, 60));
        }
        ui_label(s, x, y + 48, "Make your own hero from videos with rozsprite (help rozsprite).", T->text_dim);
        ui_label(s, x, y + 68, "Move the mouse or press a key to stop the screen saver.", T->text_dim);
        ui_statusbar(s, 0, u->h - 24, u->w, 24, status[0] ? status : "rozsaver " VERSION);
    }
    game_sprite_free(def);
    return 0;
}

static void usage(void)
{
    fprintf(stderr, "usage: rozsaver [-s 1-4] [-t SECONDS] [CHARACTER.sprite]\n"
                    "       rozsaver --settings                 choose the hero in a window\n"
                    "       rozsaver --hero FILE|default [-s N]  keep a hero (and size)\n"
                    "  a character walks on the taskbar and plays its actions; move the mouse to stop\n");
}

int main(int argc, char **argv)
{
    const char *path = NULL, *set_hero = NULL;
    actor A;
    rect prev = { 0, 0, 0, 0 };
    long t0, last, quit_after = 0;
    int i, scale = 0, have_mouse = 0, first_mx = 0, first_my = 0, r;

    conf_load();
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--settings")) return settings_gui();
        if (!strcmp(argv[i], "--version")) { printf("rozsaver %s\n", VERSION); return 0; }
        if (!strcmp(argv[i], "--hero") && i + 1 < argc) set_hero = argv[++i];
        else if (!strcmp(argv[i], "-s") && i + 1 < argc) scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-t") && i + 1 < argc) quit_after = atol(argv[++i]) * 1000L;
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) { usage(); return 0; }
        else if (argv[i][0] == '-') { usage(); return 2; }
        else path = argv[i];
    }
    if (set_hero) {                                         /* --hero: রাখা, চালানো নয় */
        if (!strcmp(set_hero, "default")) cfg_hero[0] = 0;
        else {
            game_sprite_def *t = game_sprite_load(set_hero);
            if (!t) { fprintf(stderr, "rozsaver: %s is not a character (.sprite) file\n", set_hero); return 1; }
            game_sprite_free(t);
            if (set_hero[0] == '/') snprintf(cfg_hero, sizeof(cfg_hero), "%s", set_hero);
            else {
                char cwd[300];
                if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, "/");
                snprintf(cfg_hero, sizeof(cfg_hero), "%s/%s", cwd, set_hero);
            }
        }
        if (scale) cfg_scale = scale < 1 ? 1 : scale > 4 ? 4 : scale;
        if (conf_save() < 0) { fprintf(stderr, "rozsaver: cannot save the settings\n"); return 1; }
        printf("hero: %s, size %dx\n", cfg_hero[0] ? cfg_hero : DEFAULT_SPRITE " (sample)", cfg_scale);
        return 0;
    }
    if (!path) path = hero_path();
    if (!scale) scale = cfg_scale;
    if (scale < 1) scale = 1;
    if (scale > 4) scale = 4;

    memset(&A, 0, sizeof(A));
    A.def = game_sprite_load(path);
    if (!A.def) { fprintf(stderr, "rozsaver: cannot load %s\n", path); return 1; }
    if (screen_size() < 0) { fprintf(stderr, "rozsaver: needs the desktop (/dev/fb0)\n"); return 1; }
    r = wm_open();
    if (r < 0) {
        if (r == -1) fprintf(stderr, "rozsaver: needs the desktop (rozwm)\n");
        return 1;
    }
    rnd_state = (unsigned)now_ms() ^ ((unsigned)getpid() << 16);
    ground = H - taskbar_height() + 1;                     /* taskbar-এর ওপরের রেখায় দাঁড়ানো */
    A.scale = scale;
    A.speed = A.def->cell_w * scale * 0.62f;               /* প্রতি সেকেন্ডে পিক্সেল */
    game_sprite_init(&A.spr, A.def);
    actor_start(&A);
    present(0, 0, W, H);                                   /* প্রথমে পুরো ডেস্কটপ */

    t0 = last = now_ms();
    for (;;) {
        struct wm_msg m;
        long now = now_ms(), wait;
        int quit = 0;
        float dt;
        rect cur = { 0, 0, 0, 0 }, sh, dirty;

        /* ঘটনা: মাউস নাড়া/ক্লিক বা কী = বন্ধ (শুরুর ০.৭ সেকেন্ড বাদে — খোলার ক্লিক/কী) */
        wait = 1000 / FPS - (now - last);
        if (wait < 0) wait = 0;
        while ((r = wm_recv(&m, (int)wait)) != 0) {
            if (r < 0) { quit = 1; break; }
            wait = 0;
            if (m.type == WM_CLOSE) quit = 1;
            else if (now_ms() - t0 < 700) {
                if (m.type == WM_MOUSE) { have_mouse = 1; first_mx = m.a; first_my = m.b; }
            } else if (m.type == WM_KEY || m.type == WM_RAWKEY) quit = 1;
            else if (m.type == WM_MOUSE) {
                if (m.flags == GFX_EV_MOUSE_DOWN || m.flags == GFX_EV_MOUSE_WHEEL) quit = 1;
                else if (!have_mouse) { have_mouse = 1; first_mx = m.a; first_my = m.b; }
                else if (abs(m.a - first_mx) > 4 || abs(m.b - first_my) > 4) quit = 1;
            }
            if (quit) break;
        }
        if (quit) break;
        now = now_ms();
        if (quit_after && now - t0 >= quit_after) break;
        if (now - last < 1000 / FPS) continue;
        dt = (now - last) / 1000.0f;
        if (dt > 0.1f) dt = 0.1f;
        last = now;

        actor_update(&A, dt);
        restore(prev);
        if (A.state != ST_WAIT) {
            float k = 1 - A.hop / (A.def->cell_h * scale * 0.7f);
            int rx = (int)(A.def->cell_w * scale * 0.22f * (k > 0.4f ? k : 0.4f));
            sh = draw_shadow((int)A.x, ground - 2, rx, (int)(90 * (k > 0.3f ? k : 0.3f)));
            cur = draw_sprite(&A.spr, (int)A.x, ground - (int)A.hop, scale);
            cur = rect_union(cur, sh);
        }
        dirty = rect_union(prev, cur);
        if (dirty.w > 0 && dirty.h > 0) present(dirty.x, dirty.y, dirty.w, dirty.h);
        prev = cur;
    }
    wm_send(WM_DESTROY, 0, 0, 0, 0, 0, NULL);
    close(wm_fd);
    game_sprite_free(A.def);
    return 0;
}
