/* rozOS — print: ছোট Bluetooth thermal প্রিন্টারে ছাপা (ধাপ ৩৮ফ)
 *
 *   print "লেখা"                 লেখা ছাপা (বাংলাও — সিস্টেম ফন্ট, যুক্তাক্ষর ঠিক)
 *   print FILE.txt …             টেক্সট ফাইল;  print ছবি.png / .jpg / .bmp / .gif — ছবি
 *   কিছু না দিলে stdin-এর লেখা (যেমন  ls | print)
 *   -p NAME   প্রিন্টার (Bluetooth নাম বা তার অংশ, বা ঠিকানা); না দিলে /etc/print.conf-এর
 *             printer=…, তাও না থাকলে "YHK"।  print --set-printer NAME = মনে রাখা
 *   -s PX     লেখার মাপ (ডিফল্ট ২৪ px = ~৩ মিমি);  -m  সমান-চওড়া ফন্ট
 *   -d N      কালির গাঢ়ত্ব (প্রিন্টারের firmware অনুযায়ী, যেমন ১০/১৫/১৮/২৫/৩০); না দিলে প্রিন্টারের নিজের
 *   -r BPS    পাঠানোর হার (বাইট/সেকেন্ড, ডিফল্ট ১০০০০)
 *   -o FILE.png   না ছেপে ছাপার ছবি (৩৮৪ ডট চওড়া, সাদা-কালো) — দেখে নেওয়ার জন্য
 *   --job FILE    না ছেপে প্রিন্টারে যাওয়া বাইটগুলো ফাইলে (bt raw দিয়ে পরে পাঠানো যায়)
 *
 * ধাপ ৩৮ব — প্রিন্টারের তালিকা আর ড্রাইভার (পরে আসল প্রিন্টারও):
 *   /etc/printers.conf:  default NAME
 *                        printer NAME driver=escpos-bt device=YHK-182A [density=N] [rate=N]
 *   print --list | --add NAME DRIVER DEVICE | --remove NAME | --default NAME (= --set-printer)
 *   ড্রাইভার = আলাদা প্রোগ্রাম: /usr/lib/print/DRIVER (প্যাকেজের), নইলে /bin/printdrv-DRIVER (সিস্টেমের)।
 *     DRV info                      → key=value লাইন: name, dots (চওড়া ডট), dpi, paper, color, connection
 *     DRV print DEVICE FILE.pbm [density=N] [rate=N] [copies=N]
 *                                   → ১-বিট PBM (P4) ছাপা; অগ্রগতি stdout-এ, ০ = ছাপা হলো
 *   -p NAME তালিকায় না থাকলে আগের মতো escpos-bt, device = NAME (পুরোনো /etc/print.conf-ও পড়ে)।
 *   নতুন অপশন: --rotate (ছবি ৯০° ঘোরানো), -b N (ছবির উজ্জ্বলতা −১০০…১০০), -c N (কপি)
 *
 * প্রিন্টার: ৫৮ মিমি কাগজের "YHK" (WalkPrint অ্যাপের) cat printer — Classic Bluetooth, Serial Port
 * (SPP/RFCOMM), ESC/POS raster: [1D 49 F0 n ঘনত্ব] 1B 40, তারপর 1D 76 30 00 30 00 hL hH + প্রতি লাইনে
 * ৪৮ বাইট (৩৮৪ ডট, বাঁ দিকের ডট = বড় বিট, ১ = কালো), শেষে 0A 0A 0A 0A (কাগজ এগোনো)। ESC/POS raster
 * বোঝে এমন অন্য ৫৮ মিমি প্রিন্টারেও চলার কথা। পাঠানো `bt raw` (rozbtd) দিয়ে। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include <unistd.h>
#include <errno.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include "../lib/rozgfx.h"

#define MARGIN   8
#define CONF     "/etc/print.conf"       /* ৩৮ফ-এর পুরোনো (শুধু পড়া) */
#define MAXROWS  20000                   /* ~২.৫ মিটার — একবারে এর বেশি নয় */

static const char *PCONF = "/etc/printers.conf";   /* ৩৮ব: প্রিন্টারের তালিকা (env ROZ_PRINTERS = অন্য ফাইল, systest) */
static char pconf_tmp[300];
static int DOTS = 384;                   /* ৫৮ মিমি কাগজ, ৪৮ মিমি মাথা, ৮ ডট/মিমি — ৩৮ব: ড্রাইভার বলে */
#define ROWBYTES ((DOTS + 7) / 8)
static int rotate, bright;               /* ৩৮ব: ছবি ঘোরানো, উজ্জ্বলতা (−১০০…১০০) */

static unsigned char *bits;              /* rows × ROWBYTES */
static int rows;

static int add_rows(int n)
{
    unsigned char *nb;
    if (rows + n > MAXROWS) { fprintf(stderr, "print: too long (more than %d dot rows, about %d cm)\n", MAXROWS, MAXROWS / 80); return -1; }
    nb = (unsigned char *)realloc(bits, (size_t)(rows + n) * ROWBYTES);
    if (!nb) { fprintf(stderr, "print: out of memory\n"); return -1; }
    bits = nb;
    memset(bits + (size_t)rows * ROWBYTES, 0, (size_t)n * ROWBYTES);
    rows += n;
    return 0;
}

static void dot(int x, int y)
{
    bits[(size_t)y * ROWBYTES + (size_t)(x >> 3)] |= (unsigned char)(0x80 >> (x & 7));
}

/* একটা ছবি (সাদা পটে) → সাদা-কালো ডট; dither = Floyd–Steinberg (ছবি), নইলে সীমা (লেখা) */
static int add_surface(const gfx_surface *s, int dither, int threshold)
{
    int x, y, y0 = rows;
    float *err0, *err1;
    if (add_rows(s->h) < 0) return -1;
    err0 = (float *)calloc((size_t)DOTS + 2, sizeof(float));
    err1 = (float *)calloc((size_t)DOTS + 2, sizeof(float));
    if (!err0 || !err1) { free(err0); free(err1); fprintf(stderr, "print: out of memory\n"); return -1; }
    for (y = 0; y < s->h; y++) {
        float *t;
        for (x = 0; x < DOTS && x < s->w; x++) {
            uint32_t c = s->px[y * s->stride + x];
            int a = GFX_A(c);
            float l = 0.299f * GFX_R(c) + 0.587f * GFX_G(c) + 0.114f * GFX_B(c);
            l = (l * (float)a + 255.0f * (float)(255 - a)) / 255.0f;   /* স্বচ্ছ = সাদা */
            if (dither) {
                float v = l + (float)bright * 2.55f + err0[x + 1], e;   /* ৩৮ব: উজ্জ্বলতা */
                int black = v < 128.0f;
                if (black) dot(x, y0 + y);
                e = v - (black ? 0.0f : 255.0f);
                err0[x + 2] += e * 7.0f / 16.0f;
                err1[x]     += e * 3.0f / 16.0f;
                err1[x + 1] += e * 5.0f / 16.0f;
                err1[x + 2] += e * 1.0f / 16.0f;
            } else if (l < (float)threshold) dot(x, y0 + y);
        }
        t = err0; err0 = err1; err1 = t;
        memset(err1, 0, ((size_t)DOTS + 2) * sizeof(float));
    }
    free(err0);
    free(err1);
    return 0;
}

/* ---------- লেখা ---------- */
static gfx_font *font;
static int line_h;

static int utf8_len(unsigned char c)
{
    return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
}

static int text_line(const char *s)
{
    gfx_surface *sf = gfx_surface_new(DOTS, line_h);
    int r;
    if (!sf) return -1;
    gfx_clear(sf, GFX_WHITE);
    if (*s) gfx_text(sf, font, MARGIN, 0, s, GFX_BLACK);
    r = add_surface(sf, 0, 150);
    gfx_surface_free(sf);
    return r;
}

/* একটা অনুচ্ছেদ (নতুন লাইন ছাড়া): শব্দ ধরে ভাঙা, খুব লম্বা শব্দ অক্ষর ধরে */
static int text_para(const char *p)
{
    char line[2048];
    int n = 0, words = 0, maxw = DOTS - 2 * MARGIN;
    if (!*p) return text_line("");
    while (*p == ' ' && n < 40) line[n++] = *p++;         /* শুরুর ফাঁক (ট্যাব) প্রথম লাইনে থাকে */
    while (*p) {
        const char *w = p;
        int wl, k;
        char trial[2048];
        while (*w == ' ') w++;
        wl = 0;
        while (w[wl] && w[wl] != ' ') wl++;
        if (n + 1 + wl < (int)sizeof trial - 1) {
            memcpy(trial, line, (size_t)n);
            k = n;
            if (words) trial[k++] = ' ';
            memcpy(trial + k, w, (size_t)wl);
            trial[k + wl] = 0;
            if (gfx_text_width(font, trial) <= maxw) {
                memcpy(line, trial, (size_t)(k + wl) + 1);
                n = k + wl;
                words++;
                p = w + wl;
                continue;
            }
        }
        if (words) {                                      /* এই লাইন শেষ, শব্দটা পরের লাইনে */
            line[n] = 0;
            if (text_line(line) < 0) return -1;
            n = words = 0;
            p = w;
            continue;
        }
        /* একটা শব্দই লাইনের চেয়ে লম্বা: যতটা ধরে */
        k = 0;
        while (k < wl) {
            int cl = utf8_len((unsigned char)w[k]);
            if (k + cl > (int)sizeof line - 1) break;
            memcpy(trial, w, (size_t)(k + cl));
            trial[k + cl] = 0;
            if (k && gfx_text_width(font, trial) > maxw) break;
            k += cl;
        }
        memcpy(line, w, (size_t)k);
        line[k] = 0;
        if (text_line(line) < 0) return -1;
        n = words = 0;
        p = w + k;
    }
    if (words) { line[n] = 0; return text_line(line); }
    return 0;
}

static int add_text(const char *t)
{
    char para[2048];
    while (1) {
        const char *nl = strchr(t, '\n');
        size_t l = nl ? (size_t)(nl - t) : strlen(t);
        size_t i, o = 0;
        for (i = 0; i < l && o < sizeof para - 5; i++) {
            if (t[i] == '\t') { int k; for (k = 0; k < 4; k++) para[o++] = ' '; }
            else if (t[i] != '\r') para[o++] = t[i];
        }
        para[o] = 0;
        if (text_para(para) < 0) return -1;
        if (!nl || !nl[1]) break;
        t = nl + 1;
    }
    return 0;
}

static char *read_all(FILE *f, size_t *len)
{
    size_t cap = 4096, n = 0;
    char *b = (char *)malloc(cap);
    int c;
    if (!b) return NULL;
    while ((c = fgetc(f)) != EOF) {
        if (n + 2 > cap) {
            char *nb;
            if (cap > 4 * 1024 * 1024) break;
            nb = (char *)realloc(b, cap * 2);
            if (!nb) break;
            b = nb; cap *= 2;
        }
        b[n++] = (char)c;
    }
    b[n] = 0;
    if (len) *len = n;
    return b;
}

static int is_image(const char *p)
{
    const char *e = strrchr(p, '.');
    static const char *const ext[] = { ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".ppm", ".tga", NULL };
    int i;
    if (!e) return 0;
    for (i = 0; ext[i]; i++) if (!strcasecmp(e, ext[i])) return 1;
    return 0;
}

static int add_image(const char *path)
{
    gfx_surface *img = gfx_load_image(path), *sc;
    int h, r;
    if (!img) { fprintf(stderr, "print: cannot open the picture %s: %s\n", path, gfx_image_error()); return -1; }
    if (rotate) {                                         /* ৩৮ব: ৯০° ডানে ঘোরানো (আড়াআড়ি ছবি লম্বালম্বি ছাপা) */
        gfx_surface *ro = gfx_surface_new(img->h, img->w);
        int x, y;
        if (!ro) { gfx_surface_free(img); fprintf(stderr, "print: out of memory\n"); return -1; }
        for (y = 0; y < img->h; y++)
            for (x = 0; x < img->w; x++)
                ro->px[x * ro->stride + (img->h - 1 - y)] = img->px[y * img->stride + x];
        gfx_surface_free(img);
        img = ro;
    }
    h = (int)((long)img->h * DOTS / (img->w ? img->w : 1));
    if (h < 1) h = 1;
    if (h > MAXROWS) { fprintf(stderr, "print: the picture is too tall for the paper\n"); gfx_surface_free(img); return -1; }
    sc = gfx_surface_new(DOTS, h);
    if (!sc) { gfx_surface_free(img); fprintf(stderr, "print: out of memory\n"); return -1; }
    gfx_clear(sc, GFX_WHITE);
    gfx_blit_scaled(sc, 0, 0, DOTS, h, img);
    r = add_surface(sc, 1, 128);
    gfx_surface_free(sc);
    gfx_surface_free(img);
    return r;
}

/* ---------- প্রিন্টারের বাইট ---------- */
static int write_job(const char *path, int density)
{
    FILE *f = fopen(path, "wb");
    int y = 0;
    if (!f) { fprintf(stderr, "print: cannot write %s: %s\n", path, strerror(errno)); return -1; }
    if (density > 0) { fputc(0x1D, f); fputc(0x49, f); fputc(0xF0, f); fputc(density & 255, f); }
    fputc(0x1B, f); fputc(0x40, f);                       /* ESC @ */
    while (y < rows) {                                    /* GS v 0, ২৫৬ লাইন করে */
        int n = rows - y > 256 ? 256 : rows - y;
        unsigned char h[8] = { 0x1D, 0x76, 0x30, 0x00, ROWBYTES & 255, ROWBYTES >> 8, 0, 0 };
        h[6] = (unsigned char)(n & 255); h[7] = (unsigned char)(n >> 8);
        fwrite(h, 1, 8, f);
        fwrite(bits + (size_t)y * ROWBYTES, 1, (size_t)n * ROWBYTES, f);
        y += n;
    }
    fputs("\n\n\n\n", f);                                 /* 0A × ৪: কাগজ বেরিয়ে আসে */
    if (fclose(f) != 0) { fprintf(stderr, "print: cannot write %s\n", path); return -1; }
    return 0;
}

static int save_png(const char *path)
{
    gfx_surface *s = gfx_surface_new(DOTS, rows);
    int x, y, r;
    if (!s) return -1;
    for (y = 0; y < rows; y++)
        for (x = 0; x < DOTS; x++)
            s->px[y * s->stride + x] = bits[(size_t)y * ROWBYTES + (size_t)(x >> 3)] & (0x80 >> (x & 7)) ? GFX_BLACK : GFX_WHITE;
    r = gfx_save_png(s, path);
    gfx_surface_free(s);
    if (r) fprintf(stderr, "print: cannot write %s\n", path);
    return r;
}

/* ---------- ৩৮ব: প্রিন্টারের তালিকা (/etc/printers.conf) আর ড্রাইভার ---------- */
#define MAXP 32
struct prn { char name[64], driver[32], device[64]; int density, rate; };
static struct prn P[MAXP];
static int np, pdef = -1;

static void conf_printer(char *out, size_t n)              /* ৩৮ফ-এর /etc/print.conf (পুরোনো) */
{
    FILE *f = fopen(CONF, "r");
    char l[200];
    snprintf(out, n, "YHK");
    if (!f) return;
    while (fgets(l, sizeof l, f)) {
        char *v;
        if (strncmp(l, "printer=", 8)) continue;
        v = l + 8;
        v[strcspn(v, "\r\n")] = 0;
        if (*v) snprintf(out, n, "%s", v);
    }
    fclose(f);
}

static int good_word(const char *s)
{
    if (!*s || strlen(s) > 60) return 0;
    for (; *s; s++) if (*s == ' ' || *s == '\t' || *s == '\n' || *s == '=' || *s == '#') return 0;
    return 1;
}

static void load_printers(void)
{
    FILE *f = fopen(PCONF, "r");
    char l[300], defname[64] = "";
    int i;
    np = 0; pdef = -1;
    while (f && fgets(l, sizeof l, f)) {
        char *t = strtok(l, " \t\r\n");
        if (!t || t[0] == '#') continue;
        if (!strcmp(t, "default")) { t = strtok(NULL, " \t\r\n"); if (t) snprintf(defname, sizeof defname, "%s", t); continue; }
        if (strcmp(t, "printer") || np >= MAXP || !(t = strtok(NULL, " \t\r\n"))) continue;
        memset(&P[np], 0, sizeof P[np]);
        snprintf(P[np].name, sizeof P[np].name, "%s", t);
        snprintf(P[np].driver, sizeof P[np].driver, "escpos-bt");
        while ((t = strtok(NULL, " \t\r\n")) != NULL) {
            if (!strncmp(t, "driver=", 7)) snprintf(P[np].driver, sizeof P[np].driver, "%s", t + 7);
            else if (!strncmp(t, "device=", 7)) snprintf(P[np].device, sizeof P[np].device, "%s", t + 7);
            else if (!strncmp(t, "density=", 8)) P[np].density = atoi(t + 8);
            else if (!strncmp(t, "rate=", 5)) P[np].rate = atoi(t + 5);
        }
        if (!P[np].device[0]) snprintf(P[np].device, sizeof P[np].device, "%s", P[np].name);
        np++;
    }
    if (f) fclose(f);
    for (i = 0; i < np; i++) if (!strcmp(P[i].name, defname)) pdef = i;
    if (pdef < 0 && np) pdef = 0;
}

static int save_printers(void)
{
    FILE *f;
    snprintf(pconf_tmp, sizeof pconf_tmp, "%s.tmp", PCONF);
    f = fopen(pconf_tmp, "w");
    int i;
    if (!f) { fprintf(stderr, "print: cannot write %s: %s\n", PCONF, strerror(errno)); return -1; }
    fprintf(f, "# printers (help print): default NAME / printer NAME driver=DRIVER device=DEVICE [density=N] [rate=N]\n");
    if (pdef >= 0 && pdef < np) fprintf(f, "default %s\n", P[pdef].name);
    for (i = 0; i < np; i++) {
        fprintf(f, "printer %s driver=%s device=%s", P[i].name, P[i].driver, P[i].device);
        if (P[i].density) fprintf(f, " density=%d", P[i].density);
        if (P[i].rate) fprintf(f, " rate=%d", P[i].rate);
        fputc('\n', f);
    }
    if (fclose(f) != 0 || rename(pconf_tmp, PCONF) != 0) { fprintf(stderr, "print: cannot write %s\n", PCONF); return -1; }
    return 0;
}

static int find_printer(const char *name)
{
    int i;
    for (i = 0; i < np; i++) if (!strcmp(P[i].name, name)) return i;
    for (i = 0; i < np; i++) if (!strcasecmp(P[i].name, name)) return i;
    return -1;
}

/* ড্রাইভারের প্রোগ্রাম: /usr/lib/print/DRIVER, নইলে /bin/printdrv-DRIVER */
static int driver_path(const char *drv, char *out, size_t n)
{
    if (!good_word(drv) || strchr(drv, '/')) return -1;
    snprintf(out, n, "/usr/lib/print/%s", drv);
    if (access(out, X_OK) == 0) return 0;
    snprintf(out, n, "/bin/printdrv-%s", drv);
    return access(out, X_OK) == 0 ? 0 : -1;
}

/* ড্রাইভারের "info" থেকে চওড়া (ডট) */
static int driver_dots(const char *drv)
{
    char path[200], l[200];
    int fd[2], dots = 0;
    pid_t pid;
    FILE *f;
    if (driver_path(drv, path, sizeof path) < 0 || pipe(fd) < 0) return 0;
    pid = fork();
    if (pid == 0) {
        dup2(fd[1], 1); close(fd[0]); close(fd[1]);
        execl(path, path, "info", (char *)NULL);
        _exit(127);
    }
    close(fd[1]);
    f = fdopen(fd[0], "r");
    while (f && fgets(l, sizeof l, f)) if (!strncmp(l, "dots=", 5)) dots = atoi(l + 5);
    if (f) fclose(f); else close(fd[0]);
    if (pid > 0) waitpid(pid, NULL, 0);
    return dots >= 8 && dots <= 20000 ? dots : 0;
}

static int set_printer(const char *name)
{
    int i;
    if (!good_word(name)) { fprintf(stderr, "print: give the printer's name, Bluetooth name or address (no spaces)\n"); return 1; }
    load_printers();
    i = find_printer(name);
    if (i < 0) {                                          /* ৩৮ফ-এর মতো: Bluetooth নাম = নতুন escpos-bt প্রিন্টার */
        if (np >= MAXP) { fprintf(stderr, "print: too many printers\n"); return 1; }
        i = np++;
        memset(&P[i], 0, sizeof P[i]);
        snprintf(P[i].name, sizeof P[i].name, "%s", name);
        snprintf(P[i].driver, sizeof P[i].driver, "escpos-bt");
        snprintf(P[i].device, sizeof P[i].device, "%s", name);
    }
    pdef = i;
    if (save_printers() < 0) return 1;
    printf("print: the printer is now \"%s\"\n", P[i].name);
    return 0;
}

static int list_printers(void)
{
    int i;
    load_printers();
    if (!np) {
        char legacy[100];
        conf_printer(legacy, sizeof legacy);
        printf("No printers in %s - printing goes to the Bluetooth printer \"%s\" (driver escpos-bt).\n"
               "Add one: print --add NAME escpos-bt BLUETOOTH-NAME\n", PCONF, legacy);
        return 0;
    }
    for (i = 0; i < np; i++)
        printf("%c %-20s driver=%-12s device=%s%s\n", i == pdef ? '*' : ' ', P[i].name, P[i].driver, P[i].device,
               driver_path(P[i].driver, (char[200]){0}, 200) < 0 ? "  (driver not installed)" : "");
    return 0;
}

static int add_printer(const char *name, const char *drv, const char *dev)
{
    int i;
    char path[200];
    if (!good_word(name) || !good_word(drv) || !good_word(dev)) { fprintf(stderr, "print: names cannot have spaces\n"); return 1; }
    if (driver_path(drv, path, sizeof path) < 0) { fprintf(stderr, "print: no driver \"%s\" (in /usr/lib/print or /bin/printdrv-*)\n", drv); return 1; }
    load_printers();
    i = find_printer(name);
    if (i < 0) {
        if (np >= MAXP) { fprintf(stderr, "print: too many printers\n"); return 1; }
        i = np++;
    }
    memset(&P[i], 0, sizeof P[i]);
    snprintf(P[i].name, sizeof P[i].name, "%s", name);
    snprintf(P[i].driver, sizeof P[i].driver, "%s", drv);
    snprintf(P[i].device, sizeof P[i].device, "%s", dev);
    if (pdef < 0) pdef = i;
    if (save_printers() < 0) return 1;
    printf("print: added \"%s\" (%s, %s)%s\n", name, drv, dev, pdef == i ? " - the default printer" : "");
    return 0;
}

static int remove_printer(const char *name)
{
    int i, defkeep;
    char keep[64] = "";
    load_printers();
    i = find_printer(name);
    if (i < 0) { fprintf(stderr, "print: no printer \"%s\" (print --list)\n", name); return 1; }
    defkeep = pdef != i && pdef >= 0;
    if (defkeep) snprintf(keep, sizeof keep, "%s", P[pdef].name);
    memmove(&P[i], &P[i + 1], (size_t)(np - i - 1) * sizeof P[0]);
    np--;
    pdef = defkeep ? find_printer(keep) : (np ? 0 : -1);
    if (save_printers() < 0) return 1;
    printf("print: removed \"%s\"\n", name);
    return 0;
}

/* ১-বিট PBM (P4) — ড্রাইভারের জন্য */
static int write_pbm(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) { fprintf(stderr, "print: cannot write %s: %s\n", path, strerror(errno)); return -1; }
    fprintf(f, "P4\n%d %d\n", DOTS, rows);
    fwrite(bits, 1, (size_t)rows * ROWBYTES, f);
    if (fclose(f) != 0) { fprintf(stderr, "print: cannot write %s\n", path); return -1; }
    return 0;
}

static void usage(void)
{
    printf("usage: print [options] \"TEXT\" | FILE.txt | PICTURE.png/.jpg ...   (nothing = read text from stdin)\n"
           "  -p NAME     the printer (print --list); a name that is not in the list = a Bluetooth\n"
           "              printer with that name (default: the default printer, else \"YHK\")\n"
           "  -s PX       text size in dots (default 24 = about 3 mm)    -m  fixed-width font\n"
           "  -d N        darkness (depends on the printer, e.g. 10, 15, 18, 25, 30; default: the printer's)\n"
           "  -b N        brightness of pictures, -100 (darker) ... 100 (lighter)\n"
           "  --rotate    turn pictures 90 degrees (wide pictures print along the paper)\n"
           "  -c N        copies (default 1)\n"
           "  -r BPS      sending speed in bytes per second (Bluetooth printers, default 10000)\n"
           "  -o FILE.png do not print - save what would be printed as a picture\n"
           "  --job FILE  do not print - save the ESC/POS bytes (send later: bt raw NAME 10000 FILE)\n"
           "printers:  print --list            the printers (* = default)\n"
           "           print --add NAME DRIVER DEVICE    e.g. print --add Pocket escpos-bt YHK-182A\n"
           "           print --remove NAME     print --default NAME (or --set-printer NAME)\n"
           "Pair a Bluetooth printer once first: bt scan, then bt pair NAME (PIN 0000 if it asks). See `help print`.\n");
}

int main(int argc, char **argv)
{
    char printer[100], job[64], drv[32] = "escpos-bt", dev[64], dpath[200];
    const char *png = NULL, *jobout = NULL, *pname = NULL;
    int size = 24, mono = 0, density = 0, rate = 0, copies = 1, i, nin = 0, rc, pi = -1, d;
    char **in = (char **)calloc((size_t)argc + 1, sizeof(char *));
    if (getenv("ROZ_PRINTERS") && *getenv("ROZ_PRINTERS")) PCONF = getenv("ROZ_PRINTERS");
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(); return 0; }
        if (!strcmp(a, "--version")) { printf("print 1.1 (rozOS)\n"); return 0; }
        if (!strcmp(a, "--set-printer") || !strcmp(a, "--default")) { if (i + 1 >= argc) { usage(); return 1; } return set_printer(argv[i + 1]); }
        if (!strcmp(a, "--list")) return list_printers();
        if (!strcmp(a, "--add")) { if (i + 3 >= argc) { usage(); return 1; } return add_printer(argv[i + 1], argv[i + 2], argv[i + 3]); }
        if (!strcmp(a, "--remove")) { if (i + 1 >= argc) { usage(); return 1; } return remove_printer(argv[i + 1]); }
        if (!strcmp(a, "-m")) { mono = 1; continue; }
        if (!strcmp(a, "--rotate")) { rotate = 1; continue; }
        if ((!strcmp(a, "-p") || !strcmp(a, "-s") || !strcmp(a, "-d") || !strcmp(a, "-r") || !strcmp(a, "-o") ||
             !strcmp(a, "-b") || !strcmp(a, "-c") || !strcmp(a, "--job")) && i + 1 < argc) {
            const char *v = argv[++i];
            if (a[1] == 'p') pname = v;
            else if (a[1] == 's') size = atoi(v);
            else if (a[1] == 'd') density = atoi(v);
            else if (a[1] == 'r') rate = atoi(v);
            else if (a[1] == 'o') png = v;
            else if (a[1] == 'b') bright = atoi(v);
            else if (a[1] == 'c') copies = atoi(v);
            else jobout = v;
            continue;
        }
        if (a[0] == '-' && a[1]) { fprintf(stderr, "print: unknown option %s\n", a); usage(); return 1; }
        in[nin++] = argv[i];
    }
    if (size < 8) size = 8;
    if (size > 200) size = 200;
    if (density < 0 || density > 255) density = 0;
    if (bright < -100) bright = -100;
    if (bright > 100) bright = 100;
    if (copies < 1) copies = 1;
    if (copies > 50) copies = 50;
    /* কোন প্রিন্টার (৩৮ব): -p তালিকায় → তার ড্রাইভার; নইলে Bluetooth নাম (escpos-bt); না দিলে default */
    load_printers();
    if (pname) pi = find_printer(pname);
    else if (pdef >= 0) pi = pdef;
    if (pi >= 0) {
        snprintf(printer, sizeof printer, "%s", P[pi].name);
        snprintf(drv, sizeof drv, "%s", P[pi].driver);
        snprintf(dev, sizeof dev, "%s", P[pi].device);
        if (!density) density = P[pi].density;
        if (!rate) rate = P[pi].rate;
    } else {
        if (pname) snprintf(printer, sizeof printer, "%s", pname);
        else conf_printer(printer, sizeof printer);
        snprintf(dev, sizeof dev, "%s", printer);
    }
    if (!rate) rate = 10000;
    if (!jobout && (d = driver_dots(drv)) > 0) DOTS = d;   /* --job = ESC/POS, ৩৮৪ */
    font = gfx_font_system(mono, size);
    if (!font) font = mono ? gfx_font_mono() : gfx_font_ui();
    if (!font) font = gfx_font_default();
    line_h = gfx_font_height(font);
    if (line_h < 8) line_h = 8;
    if (!nin) {                                           /* stdin থেকে লেখা */
        char *t;
        if (isatty(0)) { usage(); return 1; }
        t = read_all(stdin, NULL);
        if (!t || add_text(t) < 0) return 1;
        free(t);
    }
    for (i = 0; i < nin; i++) {
        struct stat st;
        const char *a = in[i];
        if (stat(a, &st) == 0 && S_ISREG(st.st_mode)) {
            if (is_image(a)) { if (add_image(a) < 0) return 1; }
            else {
                FILE *f = fopen(a, "r");
                char *t;
                if (!f) { fprintf(stderr, "print: cannot open %s: %s\n", a, strerror(errno)); return 1; }
                t = read_all(f, NULL);
                fclose(f);
                if (!t || add_text(t) < 0) return 1;
                free(t);
            }
        } else if (is_image(a) && !strchr(a, ' ')) {      /* ছবির নামের মতো, কিন্তু নেই */
            fprintf(stderr, "print: no such picture: %s\n", a);
            return 1;
        } else if (add_text(a) < 0) return 1;             /* ফাইল নয় = লেখা */
        if (i + 1 < nin && add_rows(line_h / 2) < 0) return 1;
    }
    if (!rows) { fprintf(stderr, "print: nothing to print\n"); return 1; }
    if (png) return save_png(png) ? 1 : (printf("print: %d x %d dots (%d.%d cm) -> %s\n", DOTS, rows, rows / 80, rows % 80 / 8, png), 0);
    if (jobout) {
        int k;
        if (copies > 1) {                                  /* কপি: পুরো ছবি বারবার */
            int one = rows;
            for (k = 1; k < copies; k++) {
                if (add_rows(one) < 0) return 1;
                memcpy(bits + (size_t)k * one * ROWBYTES, bits, (size_t)one * ROWBYTES);
            }
        }
        return write_job(jobout, density) ? 1 : (printf("print: %d dot rows -> %s\n", rows, jobout), 0);
    }
    if (driver_path(drv, dpath, sizeof dpath) < 0) {
        fprintf(stderr, "print: the driver \"%s\" of %s is not installed\n", drv, printer);
        return 1;
    }
    snprintf(job, sizeof job, "/tmp/.print-%d.pbm", (int)getpid());
    if (write_pbm(job) < 0) return 1;
    if (copies > 1) printf("print: %d copies of %d.%d cm of paper to %s\n", copies, rows / 80, rows % 80 / 8, printer);
    else printf("print: %d.%d cm of paper to %s\n", rows / 80, rows % 80 / 8, printer);
    fflush(stdout);
    {
        pid_t pid = fork();
        char ds[24], rs[24], cs[24];
        snprintf(ds, sizeof ds, "density=%d", density);
        snprintf(rs, sizeof rs, "rate=%d", rate < 500 ? 500 : rate);
        snprintf(cs, sizeof cs, "copies=%d", copies);
        if (pid == 0) {
            execl(dpath, dpath, "print", dev, job, ds, rs, cs, (char *)NULL);
            fprintf(stderr, "print: cannot run %s: %s\n", dpath, strerror(errno));
            _exit(127);
        }
        rc = 1;
        if (pid > 0) {
            int st = 0;
            if (waitpid(pid, &st, 0) == pid && WIFEXITED(st)) rc = WEXITSTATUS(st);
        } else fprintf(stderr, "print: fork: %s\n", strerror(errno));
    }
    unlink(job);
    if (rc) fprintf(stderr, "print: not printed - is the printer on and paired? (bt pair %s)\n", dev);
    return rc ? 1 : 0;
}
