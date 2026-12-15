/* rozDroplet ভাগ ২ — জানালা (`rozdroplet` আর্গুমেন্ট ছাড়া, ডেস্কটপে)
 *
 * বাঁয়ে যন্ত্রের তালিকা (avatar, online বিন্দু, না-পড়া সংখ্যা, verified/new চিহ্ন), ডানে কথোপকথন:
 * বার্তার বুদবুদ (আমার = accent, ডানে; ✓ = পৌঁছেছে), ফাইলের কার্ড (অগ্রগতি, Accept/Decline,
 * Cancel, Show in Files), নিচে লেখার ঘর (Enter = পাঠাও) আর ফাইল জোড়ার বোতাম; জানালায় ফাইল
 * টেনে ছাড়লেও পাঠানো। সব কাজ daemon-এর মাধ্যমে (একই সকেট, WATCH) — জানালা বন্ধ হলেও
 * daemon চলে, বার্তা/ফাইল আসে; প্যানেলের আইকনে সংখ্যা।
 *
 * আঁকা rmgfx.c দিয়ে (rozmail-এর মসৃণ আকার/আইকন/থিমের রং — হুবহু কপি)। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/stat.h>
#include <poll.h>
#include <math.h>
#include "proto.h"
#include "rmgfx.h"

int gui_open_daemon(void);               /* rozdroplet.c — দরকারে daemon চালু করে, fd ফেরত */

#define MAXP 128
#define MAXITEMS 400
#define MAXX 64

struct gpeer {
    char hex[33], name[64], ip[20], trust[12], fp[32];
    int online, connected, unread, same;
};
struct gxfer {
    char tid[17], peer[33], dir[4], state[8], name[200], path[600];
    unsigned long long done, size;
};
struct item {                            /* ইতিহাসের এক লাইন */
    long long t;
    char kind;                           /* > < o i */
    char id[17];
    char *text;
    int delivered;
    char fstate[8], fpath[600];          /* ফাইলের শেষ অবস্থা (D/X লাইন থেকে) */
    int lay_w, lay_n, lay_bw;            /* ১.২: লাইন ভাঙার মাপ একবার — প্রতি ফ্রেমে নয় */
    int *lay_s, *lay_l;
};

static int dfd = -1;
static char rbuf[65536];
static int rlen;
static struct gpeer peers[MAXP], newp[MAXP];
static int np, nnewp;
static char lq[32];                      /* পাঠানো তালিকা-প্রশ্নের সারি: 'P' PEERS, 'X' XFERS (উত্তর একই ক্রমে, END দিয়ে শেষ) */
static int lqn;
static struct gxfer xf[MAXX], newx[MAXX];
static int nx, nnewx;
static struct item items[MAXITEMS];
static int nitems;
static char cur[33];                     /* খোলা কথোপকথনের যন্ত্র */
static char my_name[64], my_fp[32];
static char compose[DL_TEXT_MAX + 1];
static int scroll_px, at_bottom = 1, content_h;
static long typing_until;
static char toast[200];
static long toast_until;
static int need_hist, need_peers;
static gfx_font *F, *FS, *FB, *FBIG;

static const char *gui_dir(void);
static void avatar_forget(const char *key);

/* ---------------- daemon ---------------- */
static void dsend(const char *a, const char *b, const char *c)
{
    char line[DL_TEXT_MAX * 2 + 700];
    if (dfd < 0) return;
    snprintf(line, sizeof(line), "%s%s%s%s%s\n", a, b ? "\t" : "", b ? b : "", c ? "\t" : "", c ? c : "");
    if (write(dfd, line, strlen(line)) < 0) { close(dfd); dfd = -1; }
}

static int split(char *s, char **f, int max)
{
    int n = 0;
    f[n++] = s;
    while (n < max && (s = strchr(s, '\t')) != NULL) { *s++ = 0; f[n++] = s; }
    return n;
}

static void say(const char *msg)
{
    snprintf(toast, sizeof(toast), "%s", msg);
    toast_until = gfx_ticks_ms() + 4000;
}

static struct gpeer *peer_of(const char *hex)
{
    int i;
    for (i = 0; i < np; i++) if (!strcmp(peers[i].hex, hex)) return &peers[i];
    return NULL;
}

static void xfer_line(char **f, int n, struct gxfer *x)
{
    if (n < 9) return;
    snprintf(x->tid, sizeof(x->tid), "%s", f[1]);
    snprintf(x->peer, sizeof(x->peer), "%s", f[2]);
    snprintf(x->dir, sizeof(x->dir), "%s", f[3]);
    snprintf(x->state, sizeof(x->state), "%s", f[4]);
    x->done = strtoull(f[5], NULL, 10);
    x->size = strtoull(f[6], NULL, 10);
    dl_unesc(f[7]);
    dl_unesc(f[8]);
    snprintf(x->name, sizeof(x->name), "%s", f[7]);
    snprintf(x->path, sizeof(x->path), "%s", f[8]);
}

static void handle_line(char *line)
{
    char *f[12];
    int n = split(line, f, 12);
    if (!strcmp(f[0], "PEER") && n >= 10) {
        struct gpeer *p;
        if (nnewp >= MAXP) return;
        p = &newp[nnewp++];
        memset(p, 0, sizeof(*p));
        snprintf(p->hex, sizeof(p->hex), "%s", f[1]);
        dl_unesc(f[2]);
        snprintf(p->name, sizeof(p->name), "%s", f[2]);
        snprintf(p->ip, sizeof(p->ip), "%s", f[3]);
        p->online = atoi(f[4]);
        p->connected = atoi(f[5]);
        snprintf(p->trust, sizeof(p->trust), "%s", f[6]);
        snprintf(p->fp, sizeof(p->fp), "%s", f[7]);
        p->unread = atoi(f[8]);
        p->same = atoi(f[9]);
    } else if (!strcmp(f[0], "FILE")) {
        if (nnewx < MAXX) xfer_line(f, n, &newx[nnewx++]);
    } else if (!strcmp(f[0], "END") && lqn > 0) {
        if (lq[0] == 'P') {
            memcpy(peers, newp, sizeof(peers[0]) * (size_t)nnewp);
            np = nnewp;
            nnewp = 0;
        } else {
            memcpy(xf, newx, sizeof(xf[0]) * (size_t)nnewx);
            nx = nnewx;
            nnewx = 0;
        }
        memmove(lq, lq + 1, (size_t)--lqn);
    } else if (!strcmp(f[0], "ID") && n >= 3) {
        dl_unesc(f[1]);
        snprintf(my_name, sizeof(my_name), "%s", f[1]);
        snprintf(my_fp, sizeof(my_fp), "%s", f[2]);
    } else if (!strcmp(f[0], "ERR") && n >= 2) {
        say(f[1]);
    } else if (!strcmp(f[0], "SENT") || !strcmp(f[0], "FILESENT")) {
        need_hist = 1;
    } else if (!strcmp(f[0], "MSG") && n >= 2) {
        need_peers = 1;
        if (!strcmp(f[1], cur)) { need_hist = 1; typing_until = 0; }
    } else if (!strcmp(f[0], "DELIVERED") && n >= 2) {
        if (!strcmp(f[1], cur)) need_hist = 1;
    } else if (!strcmp(f[0], "TYPING") && n >= 2) {
        if (!strcmp(f[1], cur)) typing_until = gfx_ticks_ms() + 4000;
    } else if (!strcmp(f[0], "PEERUP") || !strcmp(f[0], "PEERDOWN") || !strcmp(f[0], "NEWPEER") || !strcmp(f[0], "SEEN")) {
        need_peers = 1;
    } else if (!strcmp(f[0], "AVATAR") && n >= 2) {        /* ১.২: কারও ছবি বদলেছে */
        avatar_forget(f[1]);
        if (!strcmp(f[1], "me")) { char t[600]; snprintf(t, sizeof(t), "%s/avatar-new.png", gui_dir()); unlink(t); }
    } else if (!strcmp(f[0], "XFER") && n >= 9) {
        struct gxfer x;
        int i;
        xfer_line(f, n, &x);
        for (i = 0; i < nx; i++) if (!strcmp(xf[i].tid, x.tid) && !strcmp(xf[i].dir, x.dir)) break;
        if (i == nx && nx < MAXX) nx++;
        if (i < MAXX) {
            int changed = strcmp(xf[i].state, x.state) != 0;
            xf[i] = x;
            if (changed) { need_peers = 1; if (!strcmp(x.peer, cur)) need_hist = 1; }
        }
    }
}

static void pump_daemon(void)
{
    for (;;) {
        ssize_t r;
        char *nl;
        struct pollfd pf;
        if (dfd < 0) return;
        pf.fd = dfd;                                /* O_NONBLOCK-এর ওপর ভরসা নয় — আগে দেখে নেওয়া */
        pf.events = POLLIN;
        pf.revents = 0;
        if (poll(&pf, 1, 0) <= 0 || !(pf.revents & (POLLIN | POLLHUP | POLLERR))) return;
        r = read(dfd, rbuf + rlen, sizeof(rbuf) - 1 - (size_t)rlen);
        if (r == 0) { close(dfd); dfd = -1; say("rozdropletd stopped - reopen this window"); return; }
        if (r < 0) return;                          /* EAGAIN */
        rlen += (int)r;
        rbuf[rlen] = 0;
        while ((nl = strchr(rbuf, '\n')) != NULL) {
            *nl = 0;
            handle_line(rbuf);
            rlen -= (int)(nl + 1 - rbuf);
            memmove(rbuf, nl + 1, (size_t)rlen + 1);
        }
        if (rlen >= (int)sizeof(rbuf) - 1) rlen = 0;   /* অতি লম্বা লাইন — বাদ */
    }
}

static void ask_list(char kind)
{
    if (lqn >= (int)sizeof(lq) || dfd < 0) return;
    if (kind == 'P' && memchr(lq, 'P', (size_t)lqn)) return;     /* আগেরটার উত্তর এখনো আসছে */
    lq[lqn++] = kind;
    dsend(kind == 'P' ? "PEERS" : "XFERS", NULL, NULL);
}

static void ask_peers(void)
{
    ask_list('P');
    need_peers = 0;
}

/* daemon-এর ফোল্ডার: HISTPATH চাইলে উত্তর অপেক্ষা করতে হতো — একই নিয়মে নিজে বানানো */
static const char *gui_dir(void)
{
    static char d[400];
    if (!d[0]) {
        const char *e = getenv("ROZDROPLET_DIR"), *h = getenv("HOME");
        if (e && *e) snprintf(d, sizeof(d), "%s", e);
        else snprintf(d, sizeof(d), "%s/.config/rozdroplet", h && *h ? h : "/home");
    }
    return d;
}

/* ---------------- ১.২: ছবি (নিজের আর অন্যদের) ---------------- */
#define AVC 48
static struct { char key[40]; int size; gfx_surface *img; } avc[AVC];   /* key = hex বা "me"; img NULL = ছবি নেই */
static int navc;
static gfx_surface *droplet_src;           /* ছবি না থাকলে: জলবিন্দুর আইকন */
static int droplet_tried;

static void avatar_forget(const char *key)
{
    int i;
    for (i = 0; i < navc; i++)
        if (!strcmp(avc[i].key, key)) { if (avc[i].img) gfx_surface_free(avc[i].img); avc[i] = avc[--navc]; i--; }
}

/* বর্গ করে কাটা (মাঝখান) আর গড় করে ছোট করা — nearest নয়, তাই ছবি মসৃণ */
static gfx_surface *square_scaled(const gfx_surface *src, int size)
{
    gfx_surface *d;
    int side = src->w < src->h ? src->w : src->h, ox = (src->w - side) / 2, oy = (src->h - side) / 2, x, y;
    if (side <= 0 || !(d = gfx_surface_new(size, size))) return NULL;
    for (y = 0; y < size; y++)
        for (x = 0; x < size; x++) {
            int x0 = ox + x * side / size, x1 = ox + (x + 1) * side / size, y0 = oy + y * side / size, y1 = oy + (y + 1) * side / size;
            unsigned long r = 0, g = 0, b = 0, a = 0, n = 0;
            int xx, yy;
            if (x1 <= x0) x1 = x0 + 1;
            if (y1 <= y0) y1 = y0 + 1;
            for (yy = y0; yy < y1; yy++)
                for (xx = x0; xx < x1; xx++) {
                    uint32_t c = src->px[yy * src->stride + xx];
                    a += c >> 24; r += (c >> 16) & 255; g += (c >> 8) & 255; b += c & 255; n++;
                }
            d->px[y * d->stride + x] = (uint32_t)((a / n) << 24 | (r / n) << 16 | (g / n) << 8 | (b / n));
        }
    return d;
}

static gfx_surface *avatar_img(const char *key, int size)
{
    char path[600];
    gfx_surface *src, *img;
    int i;
    for (i = 0; i < navc; i++) if (avc[i].size == size && !strcmp(avc[i].key, key)) return avc[i].img;
    if (!strcmp(key, "me")) snprintf(path, sizeof(path), "%s/avatar.png", gui_dir());
    else snprintf(path, sizeof(path), "%s/avatars/%s.png", gui_dir(), key);
    src = gfx_load_image(path);
    img = src ? square_scaled(src, size) : NULL;
    if (src) gfx_surface_free(src);
    if (navc == AVC) avatar_forget(avc[0].key);
    snprintf(avc[navc].key, sizeof(avc[0].key), "%s", key);
    avc[navc].size = size;
    avc[navc].img = img;
    navc++;
    return img;
}

/* গোল ছবি (কিনারা মসৃণ); ছবি না থাকলে জলবিন্দু */
static void draw_avatar(gfx_surface *S, int x0, int y0, int size, const char *key)
{
    gfx_surface *img = avatar_img(key, size);
    float r = size / 2.0f, cx = r - 0.5f, cy = r - 0.5f;
    int x, y;
    if (!img) {
        int i;
        for (i = 0; i < navc; i++) if (avc[i].size == size && !strcmp(avc[i].key, "\x01drop")) { img = avc[i].img; break; }
        if (!img) {
            if (!droplet_tried) { droplet_tried = 1; droplet_src = gfx_load_image("/usr/share/icons/rozdroplet.png"); }
            if (!droplet_src) { rm_fill_circle(S, x0 + r, y0 + r, r, P.accent); return; }
            img = square_scaled(droplet_src, size);
            if (navc == AVC) avatar_forget(avc[0].key);
            snprintf(avc[navc].key, sizeof(avc[0].key), "\x01drop");
            avc[navc].size = size;
            avc[navc].img = img;
            navc++;
            if (!img) return;
        }
    }
    for (y = 0; y < size; y++)
        for (x = 0; x < size; x++) {
            float dx = x - cx, dy = y - cy, d = r - sqrtf(dx * dx + dy * dy);
            uint32_t c = img->px[y * img->stride + x];
            int cov;
            if (d <= -0.5f) continue;
            cov = d >= 0.5f ? 255 : (int)((d + 0.5f) * 255);
            cov = cov * (int)(c >> 24) / 255;
            if (cov <= 0) continue;
            gfx_blend_pixel(S, x0 + x, y0 + y, ((uint32_t)cov << 24) | (c & 0xFFFFFF));
        }
}

/* নিজের ছবি বাছাই: যেকোনো ছবি → মাঝখান থেকে বর্গ, ৯৬×৯৬ PNG → daemon (SETAVATAR) */
static void say(const char *msg);
static void dsend(const char *a, const char *b, const char *c);
static void choose_avatar(void)
{
    static const char *const lab[] = { "Choose a picture", "Remove picture", "Cancel" };
    char p[600], out[600], esc[1300];
    const char *h = getenv("HOME");
    int r = ui_msgbox_ex("Your picture", "Others see this picture next to your name.\n"
                         "Without a picture they see the rozDroplet droplet.", UI_MB_YESNOCANCEL | UI_MB_QUESTION, lab);
    if (r == UI_NO) { dsend("CLEARAVATAR", NULL, NULL); return; }
    if (r != UI_YES) return;
    snprintf(p, sizeof(p), "%s/", h && *h ? h : "/");
    if (ui_filedlg("Choose a picture", p, sizeof(p), 0) && p[0]) {
        gfx_surface *src = gfx_load_image(p), *sq;
        if (!src) { say("That is not a picture rozOS can open"); return; }
        sq = square_scaled(src, 96);
        gfx_surface_free(src);
        if (!sq) { say("Not enough memory"); return; }
        snprintf(out, sizeof(out), "%s/avatar-new.png", gui_dir());
        if (gfx_save_png(sq, out) != 0) { gfx_surface_free(sq); say("Could not save the picture"); return; }
        gfx_surface_free(sq);
        dl_esc(out, esc, sizeof(esc));
        dsend("SETAVATAR", esc, NULL);
    }
}

/* ১.২: টার্মিনাল থেকে — `rozdroplet picture FILE` (বর্গ, ৯৬×৯৬ PNG বানিয়ে তার পথ ফেরত; 0 = ঠিক) */
int gui_make_picture(const char *src_path, char *out, int outsize)
{
    gfx_surface *src = gfx_load_image(src_path), *sq;
    if (!src) return -1;
    sq = square_scaled(src, 96);
    gfx_surface_free(src);
    if (!sq) return -1;
    mkdir(gui_dir(), 0700);
    snprintf(out, (size_t)outsize, "%s/avatar-new.png", gui_dir());
    if (gfx_save_png(sq, out) != 0) { gfx_surface_free(sq); return -1; }
    gfx_surface_free(sq);
    return 0;
}

/* ---------------- ইতিহাস ---------------- */
static void clear_items(void)
{
    int i;
    for (i = 0; i < nitems; i++) { free(items[i].text); free(items[i].lay_s); free(items[i].lay_l); }
    nitems = 0;
}

static struct item *item_by_id(const char *id, int file)
{
    int i;
    for (i = nitems - 1; i >= 0; i--)
        if (!strcmp(items[i].id, id) && ((items[i].kind == 'o' || items[i].kind == 'i') == file)) return &items[i];
    return NULL;
}

static void load_history(void)
{
    char path[600], line[DL_TEXT_MAX * 2 + 256], *f[4];
    FILE *fp;
    struct stat st;
    clear_items();
    need_hist = 0;
    if (!cur[0]) return;
    snprintf(path, sizeof(path), "%s/history/%s.log", gui_dir(), cur);
    if (!(fp = fopen(path, "r"))) return;
    if (fstat(fileno(fp), &st) == 0 && st.st_size > 512 * 1024) fseek(fp, st.st_size - 512 * 1024, SEEK_SET);
    while (fgets(line, sizeof(line), fp)) {
        struct item *it;
        line[strcspn(line, "\n")] = 0;
        if (split(line, f, 4) < 4 || !f[1][0]) continue;
        if (f[1][0] == 'A') { if ((it = item_by_id(f[2], 0))) it->delivered = 1; continue; }
        if (f[1][0] == 'D' || f[1][0] == 'X') {
            if ((it = item_by_id(f[2], 1))) {
                dl_unesc(f[3]);
                snprintf(it->fstate, sizeof(it->fstate), "%s", f[1][0] == 'D' ? "done" : "fail");
                snprintf(it->fpath, sizeof(it->fpath), "%s", f[3]);
            }
            continue;
        }
        if (!strchr("<>oi", f[1][0])) continue;
        if (nitems == MAXITEMS) {                   /* পুরোনোটা বাদ */
            free(items[0].text);
            free(items[0].lay_s);
            free(items[0].lay_l);
            memmove(items, items + 1, sizeof(items[0]) * (MAXITEMS - 1));
            nitems--;
        }
        it = &items[nitems++];
        memset(it, 0, sizeof(*it));
        it->t = atoll(f[0]);
        it->kind = f[1][0];
        snprintf(it->id, sizeof(it->id), "%s", f[2]);
        dl_unesc(f[3]);
        it->text = strdup(f[3]);
        if (!it->text) nitems--;
    }
    fclose(fp);
}

static void open_chat(const char *hex)
{
    snprintf(cur, sizeof(cur), "%s", hex);
    load_history();
    at_bottom = 1;
    typing_until = 0;
    compose[0] = 0;
    dsend("READ", hex, NULL);                       /* দেখা হলো — প্যানেলের সংখ্যাও কমে */
    need_peers = 1;
}

/* ---------------- আঁকার ছোট কাজ ---------------- */
static void human(unsigned long long b, char *out, size_t n)
{
    if (b >= 1024ULL * 1024 * 1024) snprintf(out, n, "%.1f GB", b / 1073741824.0);
    else if (b >= 1024 * 1024) snprintf(out, n, "%.1f MB", b / 1048576.0);
    else if (b >= 1024) snprintf(out, n, "%.0f KB", b / 1024.0);
    else snprintf(out, n, "%llu B", b);
}

static void fmt_time(long long ms, char *out, size_t n)
{
    time_t t = (time_t)(ms / 1000 + dl_utc_offset());   /* ঘড়ির মতো স্থানীয় সময় */
    struct tm *tm = gmtime(&t);
    if (tm) strftime(out, n, "%H:%M", tm);
    else snprintf(out, n, "--:--");
}

static void fmt_day(long long ms, char *out, size_t n)
{
    time_t t = (time_t)(ms / 1000 + dl_utc_offset());   /* ঘড়ির মতো স্থানীয় সময় */
    struct tm *tm = gmtime(&t);
    if (tm) strftime(out, n, "%A, %d %B %Y", tm);
    else out[0] = 0;
}

/* লেখা ছোট করে "…" (চওড়া w-এ) */
static void fit(gfx_font *f, const char *s, int w, char *out, size_t n)
{
    size_t l;
    snprintf(out, n, "%s", s);
    if (gfx_text_width(f, out) <= w) return;
    l = strlen(out);
    while (l > 0) {
        l--;
        while (l > 0 && ((unsigned char)out[l] & 0xC0) == 0x80) l--;
        out[l] = 0;
        if (l + 4 < n) strcat(out, "...");
        if (gfx_text_width(f, out) <= w) return;
        out[l] = 0;
    }
}

/* শব্দ ধরে লাইন ভাঙা: লাইনের শুরুর সূচি starts[]-এ, ফেরত লাইন-সংখ্যা।
 * ১.২: আগে প্রতিটা অক্ষর যোগ করে পুরো লাইনের চওড়া আবার মাপা হতো (লম্বা বার্তায় খুব ধীর) — এখন
 * অক্ষরের চওড়া যোগ করা (ASCII-র চওড়া একবার মেপে রাখা) */
static int glyph_w(gfx_font *f, const char *s, int len)
{
    static gfx_font *wf;
    static short aw[128];
    char t[8];
    if (len == 1 && (unsigned char)s[0] < 128) {
        if (wf != f) { memset(aw, -1, sizeof(aw)); wf = f; }
        if (aw[(unsigned char)s[0]] < 0) { t[0] = s[0]; t[1] = 0; aw[(unsigned char)s[0]] = (short)gfx_text_width(f, t); }
        return aw[(unsigned char)s[0]];
    }
    if (len > 6) len = 6;
    memcpy(t, s, (size_t)len);
    t[len] = 0;
    return gfx_text_width(f, t);
}

static int wrap(gfx_font *f, const char *s, int w, int *starts, int *lens, int max)
{
    int n = 0, pos = 0, len = (int)strlen(s);
    while (pos < len && n < max) {
        int end = pos, last_sp = -1, nlp, tw = 0;
        const char *nl = strchr(s + pos, '\n');
        nlp = nl ? (int)(nl - s) : len;
        while (end < nlp) {
            int nx = end + 1, gw;
            while (nx < nlp && ((unsigned char)s[nx] & 0xC0) == 0x80) nx++;
            gw = glyph_w(f, s + end, nx - end);
            if (tw + gw > w && end > pos) break;
            tw += gw;
            if (s[end] == ' ') last_sp = end;
            end = nx;
        }
        if (end < nlp && last_sp > pos) end = last_sp + 1;
        starts[n] = pos;
        lens[n] = end - pos;
        n++;
        pos = end;
        if (pos == nlp && nl) pos++;                /* '\n' বাদ */
    }
    if (n == 0) { starts[0] = 0; lens[0] = 0; n = 1; }
    return n;
}

/* ১.২: এক বার্তার মাপ একবার (চওড়া বদলালে আবার) */
static void layout(struct item *it, int w)
{
    static int st[200], ln[200];
    char seg[DL_TEXT_MAX + 1];
    int k, n;
    if (it->lay_w == w && it->lay_s) return;
    n = wrap(F, it->text, w, st, ln, 200);
    free(it->lay_s);
    free(it->lay_l);
    it->lay_s = malloc(sizeof(int) * (size_t)n);
    it->lay_l = malloc(sizeof(int) * (size_t)n);
    if (!it->lay_s || !it->lay_l) { free(it->lay_s); free(it->lay_l); it->lay_s = it->lay_l = NULL; it->lay_n = 0; return; }
    memcpy(it->lay_s, st, sizeof(int) * (size_t)n);
    memcpy(it->lay_l, ln, sizeof(int) * (size_t)n);
    it->lay_n = n;
    it->lay_bw = 0;
    for (k = 0; k < n; k++) {
        int tw;
        memcpy(seg, it->text + st[k], (size_t)ln[k]);
        seg[ln[k]] = 0;
        tw = gfx_text_width(F, seg);
        if (tw > it->lay_bw) it->lay_bw = tw;
    }
    it->lay_w = w;
}

static int text_h(void) { return gfx_font_height(F) + 3; }

static void text_at(gfx_surface *s, gfx_font *f, int x, int y, const char *t, uint32_t c)
{
    gfx_text(s, f, x, y, t, c);
}

static void chip(gfx_surface *s, int x, int y, const char *t, uint32_t bg, uint32_t fg)
{
    int w = gfx_text_width(FS, t) + 12;
    rm_fill_rrect(s, x, y, w, 18, P.radius ? 9 : 0, bg);
    text_at(s, FS, x + 6, y + 1, t, fg);
}

static int pill_button(ui_ctx *u, int x, int y, const char *label, int primary)
{
    int w = gfx_text_width(FS, label) + 22, h = 26, hov = ui_hover(u, x, y, w, h);
    uint32_t bg = primary ? (hov ? rm_mix(P.accent, 0xFFFFFF, 12) : P.accent) : (hov ? P.hover : P.card);
    rm_fill_rrect(u->s, x, y, w, h, P.radius ? 13 : 0, bg);
    if (!primary) rm_stroke_rrect(u->s, x, y, w, h, P.radius ? 13 : 0, P.line);
    text_at(u->s, FS, x + 11, y + 5, label, primary ? P.on_accent : P.text);
    return ui_clicked(u, x, y, w, h);
}

static int pill_w(const char *label) { return gfx_text_width(FS, label) + 22; }

/* ---------------- কাজ ---------------- */
static void send_text(void)
{
    char esc[DL_TEXT_MAX * 2 + 4];
    char *s = compose;
    while (*s == ' ') s++;
    if (!*s || !cur[0]) return;
    dl_esc(compose, esc, sizeof(esc));
    dsend("SEND", cur, esc);
    compose[0] = 0;
    at_bottom = 1;
}

static void send_file(const char *path)
{
    char esc[1300];
    if (!cur[0]) { say("Pick a device on the left first"); return; }
    dl_esc(path, esc, sizeof(esc));
    dsend("SENDFILE", cur, esc);
    at_bottom = 1;
}

static void show_in_files(const char *path)
{
    char d[600], *sl;
    snprintf(d, sizeof(d), "%s", path);
    sl = strrchr(d, '/');
    if (sl && sl != d) *sl = 0;
    {
        const char *a[] = { "files", d, NULL };
        if (ui_launch(a, NULL) < 0) say("Could not open Files");
    }
}

static void do_verify(struct gpeer *p)
{
    char txt[600];
    static const char *const lab[] = { "They match", "Not now", NULL };
    if (!strcmp(p->fp, "-")) { say("Not linked yet - send a message first"); return; }
    snprintf(txt, sizeof(txt),
             "%s's safety number:\n\n      %s\n\nYour safety number:\n\n      %s\n\n"
             "On %s, open rozDroplet (or run `rozdroplet id`).\n"
             "If the numbers there are exactly the same,\nnobody is in the middle - press \"They match\".",
             p->name, p->fp, my_fp, p->name);
    if (ui_msgbox_ex("Verify device", txt, UI_MB_YESNO | UI_MB_QUESTION, lab) == UI_YES) { dsend("VERIFY", p->hex, NULL); say("Verified"); need_peers = 1; }
}

static void do_forget(struct gpeer *p)
{
    char txt[300];
    static const char *const lab[] = { "Forget", "Cancel", NULL };
    snprintf(txt, sizeof(txt), "Forget %s?\n\nThe chat history stays on disk. If it comes back it will be shown as new "
             "and you should verify it again.", p->name);
    if (ui_msgbox_ex("Forget device", txt, UI_MB_YESNO | UI_MB_WARN, lab) == UI_YES) {
        dsend("FORGET", p->hex, NULL);
        cur[0] = 0;
        clear_items();
        need_peers = 1;
    }
}

static void do_add(void)
{
    char a[64] = "";
    if (ui_inputbox("Add a device", "IP address of the other rozOS computer (for example 192.168.1.20):", a, sizeof(a)) && a[0]) {
        dsend("ADD", a, NULL);
        say("Connecting...");
        need_peers = 1;
    }
}

static void do_attach(void)
{
    char p[600] = "";
    const char *h = getenv("HOME");
    snprintf(p, sizeof(p), "%s/", h && *h ? h : "/");
    if (ui_filedlg("Send a file", p, sizeof(p), 0) && p[0]) send_file(p);
}

static struct gxfer *xfer_of(const char *tid, int out)
{
    int i;
    for (i = 0; i < nx; i++) if (!strcmp(xf[i].tid, tid) && !strcmp(xf[i].dir, out ? "out" : "in")) return &xf[i];
    return NULL;
}

/* ---------------- আঁকা ---------------- */
#define SIDE 290
#define HEAD 64
#define COMP 64

static void draw_sidebar(ui_ctx *u, const char **hint)
{
    gfx_surface *S = u->s;
    int i, y, rowh = 62;
    static int top;
    gfx_fill_rect(S, 0, 0, SIDE, u->h, P.pane);
    gfx_fill_rect(S, SIDE - 1, 0, 1, u->h, P.line);
    text_at(S, FBIG, 18, 16, "rozDroplet", P.text);
    if (rm_icon_button(u, RI_REFRESH, SIDE - 84, 14, 32, 30, 0, "Look for devices on this network", hint)) { dsend("SCAN", NULL, NULL); need_peers = 1; say("Looking..."); }
    if (rm_icon_button(u, RI_ADD, SIDE - 46, 14, 32, 30, 0, "Add a device by IP address", hint)) do_add();
    {
        char me[120], fm[120];
        int hov = ui_hover(u, 14, 41, SIDE - 110, 22);
        snprintf(me, sizeof(me), "You: %s", my_name[0] ? my_name : "...");
        fit(FS, me, SIDE - 140, fm, sizeof(fm));
        draw_avatar(S, 18, 42, 20, "me");               /* ১.২: নিজের ছবি — ক্লিক = বদলানো */
        text_at(S, FS, 44, 44, fm, hov ? P.text : P.text2);
        if (hov) *hint = "Your picture - click to change it";
        if (ui_clicked(u, 14, 41, SIDE - 110, 22)) choose_avatar();
    }
    y = HEAD + 8;
    if (np == 0) {
        text_at(S, F, 18, y + 10, "No devices yet", P.text);
        text_at(S, FS, 18, y + 34, "Start rozDroplet on another rozOS", P.dim);
        text_at(S, FS, 18, y + 52, "computer on this network, or press +", P.dim);
        text_at(S, FS, 18, y + 70, "to add one by its IP address.", P.dim);
        return;
    }
    if (ui_hover(u, 0, y, SIDE, u->h - y) && u->wheel) {
        top += u->wheel * rowh;
        u->wheel = 0;
    }
    if (top > np * rowh - (u->h - y)) top = np * rowh - (u->h - y);
    if (top < 0) top = 0;
    gfx_set_clip(S, 0, y, SIDE - 1, u->h - y);
    for (i = 0; i < np; i++) {
        struct gpeer *p = &peers[i];
        int ry = y + i * rowh - top, sel = !strcmp(p->hex, cur), hov;
        char nm[80], st[80];
        if (ry + rowh < y || ry > u->h) continue;
        hov = ui_hover(u, 8, ry, SIDE - 16, rowh - 4);
        if (sel || hov) rm_fill_rrect(S, 8, ry, SIDE - 16, rowh - 4, P.radius ? 8 : 0, sel ? P.sel : P.hover);
        if (sel && P.radius) rm_fill_rrect(S, 8, ry + 18, 3, rowh - 40, 1, P.accent);
        draw_avatar(S, 18, ry + 10, 38, p->hex);         /* ১.২: ছবি বা জলবিন্দু */
        /* online বিন্দু */
        rm_fill_circle(S, 18 + 33, ry + 10 + 33, 6.5f, P.pane);
        rm_fill_circle(S, 18 + 33, ry + 10 + 33, 4.5f, p->connected ? GFX_RGB(16, 160, 60) : p->online ? GFX_RGB(230, 160, 20) : GFX_RGB(140, 140, 140));
        fit(FB, p->name, SIDE - 140, nm, sizeof(nm));
        text_at(S, FB, 66, ry + 10, nm, sel ? P.sel_text : P.text);
        if (p->same) snprintf(st, sizeof(st), "%.8s", p->hex);
        else snprintf(st, sizeof(st), "%s", p->connected ? "connected" : p->online ? "on this network" : "offline");
        text_at(S, FS, 66, ry + 32, st, P.text2);
        if (!strcmp(p->trust, "verified")) chip(S, SIDE - 96, ry + 10, "verified", rm_mix(P.pane, GFX_RGB(16, 160, 60), 18), P.text);
        else if (!strcmp(p->trust, "new")) chip(S, SIDE - 76, ry + 10, "new", rm_mix(P.pane, GFX_RGB(230, 160, 20), 25), P.text);
        if (p->unread > 0) {
            char nb[12];
            int bw;
            snprintf(nb, sizeof(nb), "%d", p->unread > 99 ? 99 : p->unread);
            bw = gfx_text_width(FS, nb) + 12;
            if (bw < 20) bw = 20;
            rm_fill_rrect(S, SIDE - 24 - bw, ry + 32, bw, 20, 10, P.accent);
            text_at(S, FS, SIDE - 24 - bw + (bw - gfx_text_width(FS, nb)) / 2, ry + 33, nb, P.on_accent);
        }
        if (ui_clicked(u, 8, ry, SIDE - 16, rowh - 4) && strcmp(p->hex, cur)) open_chat(p->hex);
    }
    gfx_reset_clip(S);
}

/* একটা ফাইলের কার্ড — ফেরত উচ্চতা; draw = 0 হলে শুধু মাপ */
static int file_card(ui_ctx *u, struct item *it, int x, int y, int w, int draw)
{
    gfx_surface *S = u->s;
    int out = it->kind == 'o', h = 96, bx;
    struct gxfer *x2 = xfer_of(it->id, out);
    const char *state = x2 ? x2->state : it->fstate[0] ? it->fstate : out ? "offer" : "ask";
    unsigned long long size = strtoull(it->text, NULL, 10), done = x2 ? x2->done : 0;
    const char *name = strchr(it->text, ' ');
    char nm[220], sz[32], ds[32], line2[120];
    if (!draw) return h;
    name = name ? name + 1 : it->text;
    if (!x2 && it->fstate[0] && !strcmp(it->fstate, "done")) done = size;
    rm_shadow(S, x, y, w, h, P.radius ? 12 : 0, 6, 40);
    rm_fill_rrect(S, x, y, w, h, P.radius ? 12 : 0, out ? rm_mix(P.card, P.accent, 10) : P.card);
    rm_stroke_rrect(S, x, y, w, h, P.radius ? 12 : 0, P.line);
    rm_fill_rrect(S, x + 12, y + 12, 40, 40, P.radius ? 8 : 0, rm_mix(P.card, P.accent, 18));
    rm_icon(S, RI_ATTACH, x + 20, y + 20, 24, P.accent);
    fit(FB, name, w - 76, nm, sizeof(nm));
    text_at(S, FB, x + 62, y + 12, nm, P.text);
    human(size, sz, sizeof(sz));
    human(done, ds, sizeof(ds));
    if (!strcmp(state, "run")) snprintf(line2, sizeof(line2), "%s of %s - %s", ds, sz, out ? "sending" : "receiving");
    else if (!strcmp(state, "offer")) snprintf(line2, sizeof(line2), "%s - waiting for them to accept", sz);
    else if (!strcmp(state, "ask")) snprintf(line2, sizeof(line2), "%s - wants to send you this%s", sz, done ? " (part is here already)" : "");
    else if (!strcmp(state, "done")) snprintf(line2, sizeof(line2), "%s - %s", sz, out ? "received" : "saved, checked (SHA-256)");
    else if (!strcmp(state, "reject")) snprintf(line2, sizeof(line2), "%s - declined", sz);
    else if (!strcmp(state, "cancel")) snprintf(line2, sizeof(line2), "%s - cancelled", sz);
    else snprintf(line2, sizeof(line2), "%s - failed%s", sz, out ? "" : ", it arrived damaged");
    text_at(S, FS, x + 62, y + 34, line2, !strcmp(state, "fail") ? P.flag : P.text2);
    if (!strcmp(state, "run") || (!strcmp(state, "ask") && done)) {
        int pw = w - 24, fill = size ? (int)((double)done / (double)size * pw) : 0;
        rm_fill_rrect(S, x + 12, y + 62, pw, 6, 3, P.line);
        if (fill > 0) rm_fill_rrect(S, x + 12, y + 62, fill < 6 ? 6 : fill, 6, 3, P.accent);
    }
    bx = x + w - 12;
    if (!out && !strcmp(state, "ask")) {
        bx -= pill_w("Decline");
        if (pill_button(u, bx, y + h - 34, "Decline", 0)) dsend("REJECT", it->id, NULL);
        bx -= pill_w("Accept") + 8;
        if (pill_button(u, bx, y + h - 34, "Accept", 1)) dsend("ACCEPT", it->id, NULL);
    } else if (!strcmp(state, "run") || !strcmp(state, "offer")) {
        bx -= pill_w("Cancel");
        if (pill_button(u, bx, y + h - 34, "Cancel", 0)) dsend("CANCEL", it->id, NULL);
    } else if (!out && !strcmp(state, "done")) {
        const char *p = x2 ? x2->path : it->fpath;
        bx -= pill_w("Show in Files");
        if (pill_button(u, bx, y + h - 34, "Show in Files", 0)) show_in_files(p);
    } else if (out && !strcmp(state, "fail")) {
        const char *p = x2 ? x2->path : NULL;
        if (p && *p) {
            bx -= pill_w("Send again");
            if (pill_button(u, bx, y + h - 34, "Send again", 1)) send_file(p);
        }
    }
    return h;
}

static void draw_chat(ui_ctx *u, const char **hint)
{
    gfx_surface *S = u->s;
    struct gpeer *p = peer_of(cur);
    int cx = SIDE, cw = u->w - SIDE, top = HEAD, bot = u->h - COMP, y, i, maxb, lh = text_h(), view;
    char last_day[64] = "";
    gfx_fill_rect(S, cx, 0, cw, u->h, P.page);
    if (!p) {
        int mx = cx + cw / 2;
        rm_fill_circle(S, mx, u->h / 2 - 60, 44, rm_mix(P.page, P.accent, 14));
        rm_icon(S, RI_SENT, mx - 20, u->h / 2 - 80, 40, P.accent);
        text_at(S, FBIG, mx - gfx_text_width(FBIG, "Messages and files, end-to-end encrypted") / 2, u->h / 2, "Messages and files, end-to-end encrypted", P.text);
        text_at(S, FS, mx - gfx_text_width(FS, "Pick a device on the left. Nothing leaves your network.") / 2, u->h / 2 + 34,
                "Pick a device on the left. Nothing leaves your network.", P.text2);
        return;
    }
    /* ওপরের সারি */
    gfx_fill_rect(S, cx, 0, cw, HEAD, P.page);
    gfx_fill_rect(S, cx, HEAD - 1, cw, 1, P.line);
    draw_avatar(S, cx + 18, 13, 38, p->hex);
    text_at(S, FB, cx + 66, 13, p->name, P.text);
    {
        char st[120];
        if (typing_until > gfx_ticks_ms()) snprintf(st, sizeof(st), "typing...");
        else snprintf(st, sizeof(st), "%s%s%s", p->connected ? "connected" : p->online ? "on this network" : "offline - messages wait until it is back",
                      strcmp(p->ip, "-") ? "  -  " : "", strcmp(p->ip, "-") ? p->ip : "");
        text_at(S, FS, cx + 66, 35, st, typing_until > gfx_ticks_ms() ? P.accent : P.text2);
    }
    if (rm_icon_button(u, RI_DELETE, u->w - 50, 16, 34, 32, 0, "Forget this device", hint)) { do_forget(p); return; }
    if (rm_icon_button(u, RI_INFO, u->w - 90, 16, 34, 32, 0, "Verify safety number", hint)) do_verify(p);
    if (strcmp(p->trust, "verified")) {
        int bw = pill_w("Verify");
        if (pill_button(u, u->w - 100 - bw, 19, "Verify", 0)) do_verify(p);
    }

    /* বার্তার জায়গা */
    view = bot - top;
    maxb = cw * 62 / 100;
    if (maxb > 560) maxb = 560;
    if (ui_hover(u, cx, top, cw, view) && u->wheel) { scroll_px += u->wheel * 60; at_bottom = 0; u->wheel = 0; }
    if (at_bottom) scroll_px = content_h - view;
    if (scroll_px > content_h - view) scroll_px = content_h - view;
    if (scroll_px < 0) scroll_px = 0;
    if (scroll_px >= content_h - view - 4) at_bottom = 1;
    gfx_set_clip(S, cx, top, cw, view);
    y = top + 16 - scroll_px;
    for (i = 0; i < nitems; i++) {
        struct item *it = &items[i];
        int mine = it->kind == '>' || it->kind == 'o', h;
        char day[64], tm[16];
        fmt_day(it->t, day, sizeof(day));
        if (strcmp(day, last_day)) {                /* দিনের ভাগ */
            int tw = gfx_text_width(FS, day) + 20;
            if (y > top - 40 && y < bot) {
                rm_fill_rrect(S, cx + (cw - tw) / 2, y, tw, 22, 11, P.card);
                text_at(S, FS, cx + (cw - tw) / 2 + 10, y + 3, day, P.text2);
            }
            y += 34;
            snprintf(last_day, sizeof(last_day), "%s", day);
        }
        fmt_time(it->t, tm, sizeof(tm));
        if (it->kind == 'o' || it->kind == 'i') {
            int w = maxb < 300 ? maxb : 380, x = mine ? u->w - 24 - w : cx + 24;
            h = file_card(u, it, x, y, w, 0);
            if (y + h > top && y < bot) file_card(u, it, x, y, w, 1);
            if (y + h + 16 > top && y < bot) text_at(S, FS, mine ? x + w - gfx_text_width(FS, tm) - 4 : x + 4, y + h + 3, tm, P.dim);
            y += h + 26;
            continue;
        }
        {
            int nl, k, bw, x, bh, *starts, *lens;
            char seg[DL_TEXT_MAX + 1], meta[32];
            layout(it, maxb - 28);                  /* ১.২: আগে মাপা থাকলে আবার নয় */
            if (!it->lay_s) continue;
            nl = it->lay_n;
            starts = it->lay_s;
            lens = it->lay_l;
            bw = it->lay_bw;
            snprintf(meta, sizeof(meta), "%s%s", tm, mine ? (it->delivered ? "  \xE2\x9C\x93" : "  ...") : "");
            if (bw < gfx_text_width(FS, meta) + 4) bw = gfx_text_width(FS, meta) + 4;
            bw += 28;
            bh = nl * lh + 16 + 18;
            x = mine ? u->w - 24 - bw : cx + 24;
            if (y + bh > top && y < bot) {
                uint32_t bg = mine ? P.accent : P.card, fg = mine ? P.on_accent : P.text;
                rm_fill_rrect(S, x, y, bw, bh, P.radius ? 14 : 0, bg);
                if (!mine) rm_stroke_rrect(S, x, y, bw, bh, P.radius ? 14 : 0, P.line);
                for (k = 0; k < nl; k++) {
                    memcpy(seg, it->text + starts[k], (size_t)lens[k]);
                    seg[lens[k]] = 0;
                    text_at(S, F, x + 14, y + 8 + k * lh, seg, fg);
                }
                text_at(S, FS, x + bw - 14 - gfx_text_width(FS, meta), y + bh - 22, meta, mine ? rm_mix(P.on_accent, bg, 30) : P.dim);
                if (ui_hover(u, x, y, bw, bh) && u->rpressed) {   /* ডান-ক্লিক = লেখা কপি */
                    ui_clip_set(it->text, (int)strlen(it->text));
                    say("Copied");
                }
            }
            y += bh + 8;
        }
    }
    if (nitems == 0) {
        const char *t = strcmp(p->trust, "verified") ? "Say hello - and check the safety number with Verify." : "No messages yet.";
        text_at(S, FS, cx + (cw - gfx_text_width(FS, t)) / 2, top + view / 2, t, P.text2);
    }
    content_h = y + scroll_px - top + 8;
    gfx_reset_clip(S);

    /* লেখার ঘর */
    gfx_fill_rect(S, cx, bot, cw, COMP, P.page);
    gfx_fill_rect(S, cx, bot, cw, 1, P.line);
    if (rm_icon_button(u, RI_ATTACH, cx + 12, bot + 16, 36, 34, 0, "Send a file (or drop files on this window)", hint)) do_attach();
    {
        int tx = cx + 56, tw = cw - 56 - 64, r = ui_do_textbox(u, tx, bot + (COMP - UI_TEXTBOX_H) / 2, tw, compose, sizeof(compose));
        static long last_typing;
        if (r == 2) send_text();
        else if (r == 1 && compose[0] && gfx_ticks_ms() - last_typing > 3000) {
            dsend("TYPING", cur, NULL);
            last_typing = gfx_ticks_ms();
        }
    }
    if (rm_icon_button(u, RI_FORWARD, u->w - 52, bot + 16, 40, 34, compose[0] != 0, "Send (Enter)", hint)) send_text();
}

int gui_main(void)
{
    ui_ctx U, *u = &U;
    long last_peers = 0;
    if (gfx_init_window("rozDroplet", 960, 640) < 0) return -2;
    if ((dfd = gui_open_daemon()) < 0) {
        ui_msgbox("rozDroplet", "Could not start rozdropletd.", 0);
        return 1;
    }
    fcntl(dfd, F_SETFL, fcntl(dfd, F_GETFL) | O_NONBLOCK);
    ui_init(u);
    F = gfx_font_system(0, 15);
    FS = gfx_font_system(0, 13);
    FBIG = gfx_font_system(0, 20);
    FB = gfx_font_load_ttf("/usr/share/fonts/Inter-SemiBold.ttf", 15, 0);
    if (!FS) FS = F;
    if (!FBIG) FBIG = F;
    if (!FB) FB = F;
    dsend("WATCH", NULL, NULL);
    dsend("ID", NULL, NULL);
    ask_peers();
    ask_list('X');
    last_peers = gfx_ticks_ms();
    while (ui_run(u)) {
        const char *hint = NULL;
        long now = gfx_ticks_ms();
        rm_palette_update();
        pump_daemon();
        if ((need_peers && now - last_peers > 400) || now - last_peers > 10000) { ask_peers(); last_peers = now; }
        if (need_hist) {
            int keep = at_bottom;
            load_history();
            at_bottom = keep;
            if (cur[0]) dsend("READ", cur, NULL);   /* খোলা থাকলে নতুনগুলোও পড়া */
        }
        if (u->drop) {                              /* ফাইল টেনে ছাড়া */
            char **list;
            int n = ui_drop_files(&list), i;
            for (i = 0; i < n; i++) send_file(list[i]);
            if (n > 0) ui_drop_free(list, n);
        }
        gfx_clear(u->s, P.page);
        draw_sidebar(u, &hint);
        draw_chat(u, &hint);
        if (toast_until > now) {
            int tw = gfx_text_width(FS, toast) + 28, tx = SIDE + (u->w - SIDE - tw) / 2;
            rm_shadow(u->s, tx, u->h - COMP - 52, tw, 34, 17, 8, 60);
            rm_fill_rrect(u->s, tx, u->h - COMP - 52, tw, 34, 17, P.dark ? GFX_RGB(60, 60, 64) : GFX_RGB(40, 40, 44));
            text_at(u->s, FS, tx + 14, u->h - COMP - 44, toast, GFX_RGB(240, 240, 240));
        } else if (hint) {
            int tw = gfx_text_width(FS, hint) + 16;
            int tx = u->mx + 12 + tw > u->w ? u->w - tw - 4 : u->mx + 12, ty = u->my + 22 > u->h - 26 ? u->my - 28 : u->my + 22;
            rm_fill_rrect(u->s, tx, ty, tw, 24, 6, P.card);
            rm_stroke_rrect(u->s, tx, ty, tw, 24, 6, P.line);
            text_at(u->s, FS, tx + 8, ty + 4, hint, P.text);
        }
        if (u->key == 17) ui_quit(u);               /* Ctrl+Q */
        if (u->key == GFX_KEY_F1) { const char *a[] = { "help", "rozdroplet", NULL }; ui_launch(a, NULL); }
        {   /* ১.২: আগে সবসময় ১৫০ ms-এ পুরো জানালা আঁকা হতো (সেকেন্ডে ~৭ বার) — CPU আর rozwm ব্যস্ত থাকত।
             * এখন শুধু ফাইল চলার সময় বা "typing..." দেখানোর সময় দ্রুত; বাকি সময় সেকেন্ডে একবার daemon দেখা */
            int busy = typing_until > now || toast_until > now, i;
            for (i = 0; i < nx && !busy; i++) if (!strcmp(xf[i].state, "run")) busy = 1;
            u->tick_ms = dfd < 0 ? 0 : busy ? 250 : 1000;
        }
    }
    if (dfd >= 0) close(dfd);
    return 0;
}
