/* rozOS — imgview: ছবি দেখা (ধাপ ১৩)
 *   imgview FILE...        .bmp বা .ppm (না দিলে /usr/share/images-এর ছবি)
 *   ← →  / Space           আগের / পরের ছবি
 *   + -  0                 বড় / ছোট / পর্দায় মাপমতো
 *   মাউসের চাকা           বড়-ছোট;  q / Esc  বের হওয়া
 *
 * ধাপ ১৯ঙ: থাম্বনেইল (ছোট ছবির গ্রিড) + rozui
 *   imgview                /usr/share/images-এর সব ছবি থাম্বনেইলে (ডেস্কটপের Images আইকন)
 *   imgview FOLDER         সেই ফোল্ডারের থাম্বনেইল
 *   imgview FILE           ছবিটা বড় করে; Back/Esc → তার ফোল্ডারের থাম্বনেইল, ← → সেই ফোল্ডারে
 *   imgview A B C ...      শুধু এই ছবিগুলো (আগের মতো)
 *   ছবি: jpg jpeg png bmp gif tga ppm pgm pnm (stb_image)
 *   থাম্বনেইলে: ক্লিক বা Enter = বড় করে দেখা, তীর = বাছাই সরানো, চাকা/PgUp/PgDn = স্ক্রল,
 *               "Folder..." = অন্য ফোল্ডার, Esc = বন্ধ
 *   বড় ছবিতে: Back বা Esc/Backspace = থাম্বনেইলে ফেরা; q সবসময় বন্ধ
 *   থাম্বনেইল একটা একটা করে লোড হয় (উইন্ডো সাথে সাথে আসে)।
 * ধাপ ২৮গ: থাম্বনেইলে ডান-ক্লিক মেনু — Open, Cut, Copy, Paste, Rename..., Delete...
 *   (Ctrl+X/C/V, F2, Del)। clipboard Files আর ডেস্কটপের সাথে একই (/tmp/.rozfiles-clip):
 *   এখানে Copy করে Files-এ বা ডেস্কটপে Paste, উল্টোটাও। Paste/Rename = `files --paste/--rename`,
 *   Delete = `deldlg` (জিজ্ঞেস করে) — শেষ হলে ফোল্ডার আবার পড়া হয়। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <signal.h>
#include <rozgfx.h>
#include <rozui.h>

#define MAX_FILES 512
#define CELL_W    150
#define CELL_H    136
#define THUMB_W   128
#define THUMB_H   100
#define TOP_H     34
#define INFO_H    28

static char *files[MAX_FILES];
static gfx_surface *thumbs[MAX_FILES];
static unsigned char thumb_state[MAX_FILES];     /* 0 লোড হয়নি, 1 আছে, 2 পড়া যায়নি */
static int nfiles;
static char folder[512] = "/usr/share/images";

static int is_image(const char *name)
{
    static const char *const ext[] = { ".jpg", ".jpeg", ".png", ".bmp", ".gif", ".tga", ".ppm", ".pgm", ".pnm" };
    const char *dot = strrchr(name, '.');
    size_t i;
    if (!dot) return 0;
    for (i = 0; i < sizeof(ext) / sizeof(ext[0]); i++)
        if (!strcasecmp(dot, ext[i])) return 1;
    return 0;
}

static int cmp_name(const void *a, const void *b)
{
    return strcasecmp(*(char *const *)a, *(char *const *)b);
}

static void clear_files(void)
{
    int i;
    for (i = 0; i < nfiles; i++) {
        free(files[i]);
        gfx_surface_free(thumbs[i]);
        thumbs[i] = NULL;
        thumb_state[i] = 0;
    }
    nfiles = 0;
}

static void add_file(const char *p)
{
    if (nfiles >= MAX_FILES) return;
    files[nfiles] = strdup(p);
    if (files[nfiles]) nfiles++;
}

static void add_dir(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    int first = nfiles;
    if (!d) return;
    while ((e = readdir(d)) && nfiles < MAX_FILES) {
        if (is_image(e->d_name)) {
            char *p = (char *)malloc(strlen(dir) + strlen(e->d_name) + 2);
            if (!p) break;
            sprintf(p, "%s%s%s", dir, dir[strlen(dir) - 1] == '/' ? "" : "/", e->d_name);
            files[nfiles++] = p;
        }
    }
    closedir(d);
    qsort(files + first, (size_t)(nfiles - first), sizeof(files[0]), cmp_name);
}

static void open_folder(const char *dir)
{
    char cwd[400];
    clear_files();
    /* ধাপ ২৮গ: সবসময় পুরো পথ ("." নয়) — Paste/Files-এর জন্য */
    if (dir[0] != '/' && getcwd(cwd, sizeof(cwd))) {
        if (!strcmp(dir, ".")) snprintf(folder, sizeof(folder), "%s", cwd);
        else snprintf(folder, sizeof(folder), "%s/%s", strcmp(cwd, "/") ? cwd : "", dir);
    } else snprintf(folder, sizeof(folder), "%s", dir);
    add_dir(folder);
}

/* ================= ধাপ ২৮গ: Cut/Copy/Paste/Rename/Delete ================= */
static const char *base_name(const char *p);
#define CLIP_FILE "/tmp/.rozfiles-clip"          /* Files আর ডেস্কটপের সাথে ভাগ করা */
static pid_t helper_pid;                         /* চলমান files --paste / --rename / deldlg */
static char keep_name[256];                      /* শেষ হলে কোনটা বাছাই থাকবে */
static char msg[200];

enum { M_OPEN = 1, M_CUT, M_COPY, M_PASTE, M_RENAME, M_DELETE, M_REFRESH };

static int folder_mode(void) { return folder[0] == '/'; }   /* "(3 files)" তালিকায় Paste নেই */

static void clip_write(int cut, const char *path)
{
    FILE *f = fopen(CLIP_FILE, "w");
    if (!f) { snprintf(msg, sizeof(msg), "Cannot write the clipboard"); return; }
    fprintf(f, "%s\n%s\n", cut ? "cut" : "copy", path);
    fclose(f);
    snprintf(msg, sizeof(msg), "%s %s - Paste here, in Files or on the desktop", cut ? "Cut" : "Copied",
             strrchr(path, '/') ? strrchr(path, '/') + 1 : path);
}

static int clip_has(void)
{
    struct stat st;
    return stat(CLIP_FILE, &st) == 0 && st.st_size > 5;
}

static void run_helper(const char *prog, const char *a1, const char *a2)
{
    pid_t p;
    if (helper_pid > 0) return;                  /* একটা শেষ হোক আগে */
    p = fork();
    if (p == 0) {
        execlp(prog, prog, a1, a2, (char *)NULL);
        _exit(127);
    }
    if (p > 0) helper_pid = p;
}

/* helper শেষ হলে 1 (তখন ফোল্ডার আবার পড়তে হবে) */
static int helper_done(void)
{
    int st;
    if (helper_pid <= 0) return 0;
    if (waitpid(helper_pid, &st, WNOHANG) == helper_pid) { helper_pid = 0; return 1; }
    return 0;
}

/* ফোল্ডার আবার পড়া; আগের নাম পেলে সেটাই বাছাই, নইলে কাছের ঘর */
static int reread(int old_sel)
{
    int i;
    if (!folder_mode()) return old_sel;
    open_folder(folder);
    for (i = 0; i < nfiles; i++)
        if (keep_name[0] && !strcmp(base_name(files[i]), keep_name)) return i;
    if (old_sel >= nfiles) old_sel = nfiles - 1;
    return old_sel < 0 ? 0 : old_sel;
}

static void do_cmd(int c, int sel)
{
    const char *f = sel >= 0 && sel < nfiles ? files[sel] : NULL;
    keep_name[0] = 0;
    switch (c) {
    case M_CUT: if (f) clip_write(1, f); break;
    case M_COPY: if (f) clip_write(0, f); break;
    case M_PASTE:
        if (!folder_mode()) { snprintf(msg, sizeof(msg), "Paste needs a folder - use Folder..."); break; }
        if (!clip_has()) { snprintf(msg, sizeof(msg), "Nothing to paste - Copy or Cut something first"); break; }
        if (f) snprintf(keep_name, sizeof(keep_name), "%s", base_name(f));
        run_helper("files", "--paste", folder);
        break;
    case M_RENAME:
        if (!f) break;
        snprintf(keep_name, sizeof(keep_name), "%s", base_name(f));
        run_helper("files", "--rename", f);
        break;
    case M_DELETE:
        if (f) run_helper("deldlg", f, NULL);
        break;
    }
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

/* বড় ছবি থেকে থাম্বনেইল: অনুপাত ঠিক রেখে, ক্ষেত্রফলের গড় নিয়ে ছোট করা (ঝকঝকে) */
static gfx_surface *make_thumb(const gfx_surface *img)
{
    int tw = THUMB_W, th = THUMB_H, x, y;
    gfx_surface *t;
    if (img->w * th > img->h * tw) th = img->h * tw / img->w; else tw = img->w * th / img->h;
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    if (img->w <= tw && img->h <= th) { tw = img->w; th = img->h; }
    t = gfx_surface_new(tw, th);
    if (!t) return NULL;
    for (y = 0; y < th; y++) {
        int y0 = y * img->h / th, y1 = (y + 1) * img->h / th;
        if (y1 <= y0) y1 = y0 + 1;
        for (x = 0; x < tw; x++) {
            int x0 = x * img->w / tw, x1 = (x + 1) * img->w / tw, sx, sy, n = 0;
            unsigned long r = 0, g = 0, b = 0;
            if (x1 <= x0) x1 = x0 + 1;
            for (sy = y0; sy < y1; sy += (y1 - y0 > 4 ? (y1 - y0) / 4 : 1))
                for (sx = x0; sx < x1; sx += (x1 - x0 > 4 ? (x1 - x0) / 4 : 1)) {
                    uint32_t c = img->px[(size_t)sy * img->stride + sx];
                    r += GFX_R(c); g += GFX_G(c); b += GFX_B(c);
                    n++;
                }
            t->px[(size_t)y * t->stride + x] = GFX_RGB(r / n, g / n, b / n);
        }
    }
    return t;
}

/* লোড না হওয়া প্রথম থাম্বনেইল লোড করা; আর বাকি থাকলে 1 */
static int load_next_thumb(void)
{
    int i;
    for (i = 0; i < nfiles; i++) {
        if (thumb_state[i] == 0) {
            gfx_surface *img = gfx_load_image(files[i]);
            if (img) {
                thumbs[i] = make_thumb(img);
                gfx_surface_free(img);
            }
            thumb_state[i] = thumbs[i] ? 1 : 2;
            return 1;
        }
    }
    return 0;
}

/* নামটা ঘরের চওড়ায় কাটা */
static void short_name(char *out, size_t size, const char *name, int max_chars)
{
    size_t n = strlen(name);
    if ((int)n <= max_chars) { snprintf(out, size, "%s", name); return; }
    snprintf(out, size, "%.*s..", max_chars - 2, name);
}

int main(int argc, char **argv)
{
    ui_ctx ui;
    gfx_surface *img = NULL;
    int i, cur = 0, loaded = -1, zoom = 0;     /* zoom 0 = মাপমতো, নইলে শতাংশ */
    int viewing = 0, sel = 0, scroll = 0, want_sel_visible = 0;
    struct stat st;

    if (argc == 2 && stat(argv[1], &st) == 0 && S_ISDIR(st.st_mode)) {
        open_folder(argv[1]);                              /* ফোল্ডার → থাম্বনেইল */
    } else if (argc == 2) {                                /* একটা ছবি → বড় করে, ফোল্ডারসহ */
        char dir[512], *sl;
        snprintf(dir, sizeof(dir), "%s", argv[1]);
        sl = strrchr(dir, '/');
        if (sl == dir) dir[1] = '\0';
        else if (sl) *sl = '\0';
        else strcpy(dir, ".");
        open_folder(dir);
        for (i = 0; i < nfiles; i++)
            if (!strcmp(base_name(files[i]), base_name(argv[1]))) break;
        if (i == nfiles) {                                 /* ফোল্ডারে না পেলে (নাম অন্যরকম) */
            clear_files();
            add_file(argv[1]);
            i = 0;
        }
        cur = sel = i;
        viewing = 1;
    } else if (argc > 2) {                                 /* কয়েকটা ফাইল (আগের মতো) */
        for (i = 1; i < argc && nfiles < MAX_FILES; i++) add_file(argv[i]);
        snprintf(folder, sizeof(folder), "(%d files)", nfiles);
        viewing = 1;
    } else {
        open_folder(folder);                               /* /usr/share/images */
    }
    if (gfx_init_window("Images", 0, 0) < 0) {
        perror("imgview: /dev/fb0");
        return 1;
    }
    ui_init(&ui);

    while (ui_run(&ui)) {
        const struct ui_theme *T = ui_theme_get();
        gfx_surface *s = ui.s;
        int W = ui.w, H = ui.h, k = ui.key;
        char info[320];

        if (viewing && nfiles > 0) {
            /* ================= বড় ছবি (আগের ভিউয়ার) ================= */
            int dw, dh, pct, ah = H - TOP_H - INFO_H;
            if (loaded != cur) {
                gfx_surface_free(img);
                img = gfx_load_image(files[cur]);
                loaded = cur;
                zoom = 0;
            }
            gfx_clear(s, GFX_RGB(30, 30, 34));
            if (img) {
                if (zoom == 0) {
                    pct = 100;
                    if (img->w * pct / 100 > W - 20) pct = (W - 20) * 100 / img->w;
                    if (img->h * pct / 100 > ah - 10) pct = (ah - 10) * 100 / img->h;
                    if (pct < 1) pct = 1;
                } else {
                    pct = zoom;
                }
                dw = img->w * pct / 100;
                dh = img->h * pct / 100;
                gfx_set_clip(s, 0, TOP_H, W, ah);
                if (pct == 100) gfx_blit(s, (W - dw) / 2, TOP_H + (ah - dh) / 2, img, 0, 0, -1, -1);
                else gfx_blit_scaled(s, (W - dw) / 2, TOP_H + (ah - dh) / 2, dw, dh, img);
                gfx_reset_clip(s);
                snprintf(info, sizeof(info), " %s  %dx%d  %d%%  (%d/%d)   <- -> next   + - 0 zoom   Esc back   q quit ",
                         base_name(files[cur]), img->w, img->h, pct, cur + 1, nfiles);
            } else {
                snprintf(info, sizeof(info), " %s: cannot read (%s)   Esc back   q quit ", base_name(files[cur]),
                         gfx_image_error() ? gfx_image_error() : "unknown format");
            }
            ui_panel(s, 0, 0, W, TOP_H, T->face, 1);
            if (ui_do_button(&ui, 6, 4, 80, 26, "< Back")) viewing = 0;
            if (ui_do_button(&ui, 92, 4, 32, 26, "<")) cur = (cur + nfiles - 1) % nfiles;
            if (ui_do_button(&ui, 128, 4, 32, 26, ">")) cur = (cur + 1) % nfiles;
            ui_label(s, 172, 10, files[cur], T->text);
            ui_statusbar(s, 0, H - INFO_H, W, INFO_H, info);

            if (k == 'q') ui_quit(&ui);
            else if (k == GFX_KEY_ESC || k == GFX_KEY_BACKSPACE) viewing = 0;
            else if (k == GFX_KEY_RIGHT || k == ' ' || k == GFX_KEY_PAGE_DOWN) cur = (cur + 1) % nfiles;
            else if (k == GFX_KEY_LEFT || k == GFX_KEY_PAGE_UP) cur = (cur + nfiles - 1) % nfiles;
            else if (k == '+' || k == '=') zoom = (zoom ? zoom : 100) * 5 / 4;
            else if (k == '-') { zoom = (zoom ? zoom : 100) * 4 / 5; if (zoom < 5) zoom = 5; }
            else if (k == '0') zoom = 0;
            if (ui.wheel) {
                zoom = (zoom ? zoom : 100);
                zoom = ui.wheel < 0 ? zoom * 5 / 4 : zoom * 4 / 5;
                if (zoom < 5) zoom = 5;
            }
            if (!viewing) { sel = cur; want_sel_visible = 1; }
            continue;
        }

        /* ================= থাম্বনেইল ================= */
        {
            int cols = (W - 24) / CELL_W, rows, gx, gy = TOP_H + 6, gh = H - TOP_H - INFO_H - 6, total, pending;
            if (cols < 1) cols = 1;
            rows = (nfiles + cols - 1) / cols;
            total = rows * CELL_H;
            gx = (W - 16 - cols * CELL_W) / 2;
            if (gx < 4) gx = 4;

            /* একটা থাম্বনেইল লোড (প্রতি ফ্রেমে একটা — উইন্ডো সাড়া দিতে থাকে) */
            pending = load_next_thumb();
            if (pending) ui_redraw(&ui);

            /* ধাপ ২৮গ: helper (Paste/Rename/Delete) শেষ → আবার পড়া */
            ui.tick_ms = helper_pid > 0 ? 300 : 0;
            if (helper_done()) {
                char was[256];
                snprintf(was, sizeof(was), "%s", keep_name);
                sel = reread(sel);
                snprintf(keep_name, sizeof(keep_name), "%s", was);
                want_sel_visible = 1;
                snprintf(msg, sizeof(msg), "%d pictures", nfiles);
            }
            /* ধাপ ২৮গ: শর্টকাট */
            if (k == 24 || k == 3) { do_cmd(k == 24 ? M_CUT : M_COPY, sel); k = 0; }   /* Ctrl+X / Ctrl+C */
            else if (k == 22) { do_cmd(M_PASTE, sel); k = 0; }                         /* Ctrl+V */
            else if (k == GFX_KEY_F2) { do_cmd(M_RENAME, sel); k = 0; }
            else if (k == GFX_KEY_DELETE) { do_cmd(M_DELETE, sel); k = 0; }
            else if (k == GFX_KEY_F5) { sel = reread(sel); k = 0; }
            /* কী */
            if (k == 'q' || k == GFX_KEY_ESC) ui_quit(&ui);
            else if (nfiles > 0) {
                if (k == GFX_KEY_RIGHT) sel++;
                else if (k == GFX_KEY_LEFT) sel--;
                else if (k == GFX_KEY_DOWN) sel += cols;
                else if (k == GFX_KEY_UP) sel -= cols;
                else if (k == GFX_KEY_HOME) sel = 0;
                else if (k == GFX_KEY_END) sel = nfiles - 1;
                else if (k == GFX_KEY_PAGE_DOWN) scroll += gh;
                else if (k == GFX_KEY_PAGE_UP) scroll -= gh;
                else if (k == GFX_KEY_ENTER || k == ' ') { cur = sel; viewing = 1; ui_redraw(&ui); }
                if (sel < 0) sel = 0;
                if (sel >= nfiles) sel = nfiles - 1;
                if (k == GFX_KEY_RIGHT || k == GFX_KEY_LEFT || k == GFX_KEY_DOWN || k == GFX_KEY_UP ||
                    k == GFX_KEY_HOME || k == GFX_KEY_END) want_sel_visible = 1;
            }
            if (ui.wheel) scroll += ui.wheel * 60;
            if (want_sel_visible && nfiles > 0) {
                int ry = (sel / cols) * CELL_H;
                if (ry < scroll) scroll = ry;
                if (ry + CELL_H > scroll + gh) scroll = ry + CELL_H - gh;
                want_sel_visible = 0;
            }
            if (scroll > total - gh) scroll = total - gh;
            if (scroll < 0) scroll = 0;

            gfx_clear(s, T->window_bg);
            gfx_set_clip(s, 0, gy, W - 16, gh);
            for (i = 0; i < nfiles; i++) {
                int cx = gx + (i % cols) * CELL_W, cy = gy + (i / cols) * CELL_H - scroll;
                char name[40];
                if (cy + CELL_H < gy || cy > gy + gh) continue;
                if (i == sel) gfx_fill_rect(s, cx + 2, cy + 2, CELL_W - 4, CELL_H - 4, T->select);
                else if (ui_hover(&ui, cx, cy, CELL_W, CELL_H) && ui.my >= gy && ui.my < gy + gh)
                    gfx_fill_rect(s, cx + 2, cy + 2, CELL_W - 4, CELL_H - 4, T->face_hover);
                ui_sunken(s, cx + (CELL_W - THUMB_W) / 2 - 3, cy + 6, THUMB_W + 6, THUMB_H + 6, GFX_RGB(20, 20, 24));
                if (thumb_state[i] == 1) {
                    gfx_surface *t = thumbs[i];
                    gfx_blit(s, cx + (CELL_W - t->w) / 2, cy + 9 + (THUMB_H - t->h) / 2, t, 0, 0, -1, -1);
                } else {
                    ui_label_center(s, cx, cy + 9, CELL_W, THUMB_H, thumb_state[i] == 2 ? "(cannot read)" : "loading...",
                                    T->text_dim);
                }
                short_name(name, sizeof(name), base_name(files[i]), (CELL_W - 8) / 8);
                ui_label_center(s, cx, cy + THUMB_H + 14, CELL_W, 16, name, T->text);
                if (ui.my >= gy && ui.my < gy + gh && ui_clicked(&ui, cx, cy, CELL_W, CELL_H)) {
                    sel = cur = i;
                    viewing = 1;
                    ui_redraw(&ui);
                }
            }
            if (nfiles == 0) ui_label_center(s, 0, gy, W - 16, gh, "No pictures in this folder.", T->text_dim);
            gfx_reset_clip(s);
            /* ধাপ ২৮গ: ডান-ক্লিক — ছবির ওপর হলে সেটার মেনু, ফাঁকা জায়গায় Paste/Refresh */
            if (ui.rpressed && ui.my >= gy && ui.my < gy + gh && ui.mx < W - 16) {
                int hit = -1, a;
                for (i = 0; i < nfiles; i++) {
                    int cx = gx + (i % cols) * CELL_W, cy = gy + (i / cols) * CELL_H - scroll;
                    if (ui.mx >= cx && ui.mx < cx + CELL_W && ui.my >= cy && ui.my < cy + CELL_H) hit = i;
                }
                if (hit >= 0) {
                    struct ui_menuitem m[8];
                    int n = 0;
                    sel = hit;
                    m[n].label = "Open"; m[n].shortcut = "Enter"; m[n++].id = M_OPEN;
                    m[n].label = "-"; m[n].shortcut = NULL; m[n++].id = 0;
                    m[n].label = "Cut"; m[n].shortcut = "Ctrl+X"; m[n++].id = M_CUT;
                    m[n].label = "Copy"; m[n].shortcut = "Ctrl+C"; m[n++].id = M_COPY;
                    m[n].label = "Paste"; m[n].shortcut = "Ctrl+V"; m[n++].id = folder_mode() && clip_has() ? M_PASTE : -1;
                    m[n].label = "-"; m[n].shortcut = NULL; m[n++].id = 0;
                    m[n].label = "Rename..."; m[n].shortcut = "F2"; m[n++].id = M_RENAME;
                    m[n].label = "Delete..."; m[n].shortcut = "Del"; m[n++].id = M_DELETE;
                    a = ui_popup_menu(m, n, ui.mx, ui.my);
                } else {
                    struct ui_menuitem m[2];
                    m[0].label = "Paste"; m[0].shortcut = "Ctrl+V"; m[0].id = folder_mode() && clip_has() ? M_PASTE : -1;
                    m[1].label = "Refresh"; m[1].shortcut = "F5"; m[1].id = M_REFRESH;
                    a = ui_popup_menu(m, 2, ui.mx, ui.my);
                }
                if (a == M_OPEN) { cur = sel; viewing = 1; ui_redraw(&ui); }
                else if (a == M_REFRESH) sel = reread(sel);
                else if (a > 0) do_cmd(a, sel);
                ui_redraw(&ui);
            }
            {
                int page = gh, maxpos = total - gh > 0 ? total - gh : 0, pos = scroll;
                if (ui_do_vscroll(&ui, W - 16, gy, 16, gh, &pos, total > gh ? total : gh, page)) scroll = pos;
                (void)maxpos;
            }

            ui_panel(s, 0, 0, W, TOP_H, T->face, 1);
            if (ui_do_button(&ui, 6, 4, 90, 26, "Folder...")) {
                char p[512];
                snprintf(p, sizeof(p), "%s/", folder);
                if (ui_filedlg("Choose a picture in the folder", p, sizeof(p), 0)) {
                    char *sl = strrchr(p, '/');
                    if (sl && sl != p) *sl = '\0';
                    else if (sl) sl[1] = '\0';
                    open_folder(p);
                    sel = scroll = 0;
                }
            }
            ui_label(s, 106, 10, folder, T->text);
            {
                int done = 0;
                for (i = 0; i < nfiles; i++) if (thumb_state[i]) done++;
                if (msg[0] && !ui.pressed) snprintf(info, sizeof(info), " %s", msg);   /* ধাপ ২৮গ */
                else if (done < nfiles)
                    snprintf(info, sizeof(info), " %d pictures   loading %d/%d ...", nfiles, done, nfiles);
                else
                    snprintf(info, sizeof(info), " %d pictures   click or Enter: open   arrows: choose   right-click: copy, rename, delete"
                             "   Esc / q: quit", nfiles);
                if (ui.pressed) msg[0] = 0;
            }
            ui_statusbar(s, 0, H - INFO_H, W, INFO_H, info);
        }
    }
    gfx_surface_free(img);
    clear_files();
    gfx_quit();
    return 0;
}
