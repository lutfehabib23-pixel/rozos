/* rozOS — rozfaceswap-এর জানালা "Face Swap" (ধাপ ৩৭চ)
 * বাঁয়ে উৎস মুখ, ডানে যে ছবিতে বসবে (বা একটা ফোল্ডার — sprite-এর ফ্রেম)। সব কাজ আইকনে (মাউস রাখলে নাম);
 * ভারী কাজ (মুখ খোঁজা, বদল) পেছনের থ্রেডে — জানালা আটকায় না। ফাইল টেনে এনে ছাড়লেও চলে।
 * মডেল না থাকলে "Download the models" আইকন (টার্মিনালে rozfaceswap pull), নামানো হলে নিজেই ধরে। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <dirent.h>
#include <pthread.h>
#include <sys/stat.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozglyph.h>
#include "faceswap.h"

int fs_load_image(const char *path, struct fs_img *im);
int fs_save_image(const char *path, const struct fs_img *im);

#define TOP_H 48
#define BOT_H 30
#define MAXF 32

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_t worker;
static int busy, cancel;                       /* পেছনের কাজ চলছে / থামাতে বলা হয়েছে */

/* উৎস */
static char src_path[600];
static struct fs_img src_im;
static struct fs_face src_faces[MAXF];
static int src_n = -1, src_dirty;
static float emb[512];
static int have_emb;
/* লক্ষ্য */
static char dst_path[600], dst_dir[600];        /* dst_dir খালি না হলে ফোল্ডার */
static struct fs_img dst_im, res_im;            /* আসল আর বদলানো */
static struct fs_face dst_faces[MAXF];
static int dst_n = -1, dst_dirty, pick = 0, all_faces, have_res, show_before;
static int enhance = 1;
static char status[300], out_dir[600];
static int fold_done, fold_total;

static gfx_surface *src_s, *dst_s;
static const char *tip;
static int tip_x, tip_y;

static void set_status(const char *s)
{
    pthread_mutex_lock(&mu);
    snprintf(status, sizeof(status), "%s", s);
    pthread_mutex_unlock(&mu);
}

static gfx_surface *to_surface(const struct fs_img *im)
{
    gfx_surface *s;
    int x, y;
    if (!im->rgb) return NULL;
    s = gfx_surface_new(im->w, im->h);
    if (!s) return NULL;
    for (y = 0; y < im->h; y++)
        for (x = 0; x < im->w; x++) {
            const unsigned char *p = im->rgb + ((size_t)y * im->w + x) * 3;
            s->px[(size_t)y * s->stride + x] = GFX_RGB(p[0], p[1], p[2]);
        }
    return s;
}

static int is_picture(const char *n)
{
    static const char *const ext[] = { ".jpg", ".jpeg", ".png", ".bmp", ".gif", ".tga", ".ppm" };
    const char *dot = strrchr(n, '.');
    size_t i;
    if (!dot) return 0;
    for (i = 0; i < sizeof(ext) / sizeof(ext[0]); i++) if (!strcasecmp(dot, ext[i])) return 1;
    return 0;
}

/* ---------- পেছনের কাজ ---------- */

enum { J_SRC = 1, J_DST, J_SWAP, J_FOLDER };
static int job;

static void *work(void *arg)
{
    int j = job, n, k;
    char msg[300];
    (void)arg;
    if (j == J_SRC) {
        struct fs_img im = { 0, 0, NULL };
        set_status("Finding the face ...");
        if (fs_load_image(src_path, &im) < 0) { set_status("Cannot read that picture"); goto done; }
        n = fs_detect(&im, src_faces, MAXF);
        if (n > 0 && fs_embed(&im, &src_faces[0], emb) == 0) {
            pthread_mutex_lock(&mu);
            have_emb = 1;
            pthread_mutex_unlock(&mu);
        }
        pthread_mutex_lock(&mu);
        free(src_im.rgb);
        src_im = im;
        src_n = n;
        src_dirty = 1;
        if (n < 0) snprintf(status, sizeof(status), "%s", fs_error());
        else if (n == 0) snprintf(status, sizeof(status), "No face found in this picture - try one where the face is clear and from the front");
        else snprintf(status, sizeof(status), "Face ready%s", n > 1 ? " (the biggest one of the faces)" : "");
        pthread_mutex_unlock(&mu);
    } else if (j == J_DST) {
        struct fs_img im = { 0, 0, NULL };
        set_status("Finding the faces ...");
        if (fs_load_image(dst_path, &im) < 0) { set_status("Cannot read that picture"); goto done; }
        n = fs_detect(&im, dst_faces, MAXF);
        pthread_mutex_lock(&mu);
        free(dst_im.rgb);
        free(res_im.rgb);
        res_im.rgb = NULL;
        have_res = 0;
        dst_im = im;
        dst_n = n;
        pick = 0;
        dst_dirty = 1;
        if (n < 0) snprintf(status, sizeof(status), "%s", fs_error());
        else if (n == 0) snprintf(status, sizeof(status), "No face found in this picture");
        else snprintf(status, sizeof(status), "%d face%s found%s", n, n == 1 ? "" : "s", n > 1 ? " - click one to choose it" : "");
        pthread_mutex_unlock(&mu);
    } else if (j == J_SWAP) {
        struct fs_img im;
        int done = 0;
        im.w = dst_im.w; im.h = dst_im.h;
        im.rgb = malloc((size_t)im.w * im.h * 3);
        if (!im.rgb) { set_status("Out of memory"); goto done; }
        memcpy(im.rgb, dst_im.rgb, (size_t)im.w * im.h * 3);
        for (k = 0; k < dst_n && !cancel; k++) {
            if (!all_faces && k != pick) continue;
            snprintf(msg, sizeof(msg), "Swapping%s%s ...", all_faces && dst_n > 1 ? " the faces" : " the face",
                     enhance && fs_have(FS_ENH) ? " and sharpening it" : "");
            set_status(msg);
            if (fs_swap(&im, &dst_faces[k], emb, enhance && fs_have(FS_ENH) ? 80 : 0) < 0) {
                set_status(fs_error());
                free(im.rgb);
                goto done;
            }
            done++;
        }
        pthread_mutex_lock(&mu);
        free(res_im.rgb);
        res_im = im;
        have_res = 1;
        show_before = 0;
        dst_dirty = 1;
        snprintf(status, sizeof(status), "Done - %d face%s swapped. Save it with the save icon.", done, done == 1 ? "" : "s");
        pthread_mutex_unlock(&mu);
    } else if (j == J_FOLDER) {
        DIR *d = opendir(dst_dir);
        struct dirent *e;
        int ok = 0, none = 0;
        char names[512][128];
        int nn = 0, i;
        if (!d) { set_status("Cannot open the folder"); goto done; }
        while ((e = readdir(d)) && nn < 512)
            if (e->d_name[0] != '.' && is_picture(e->d_name) && strlen(e->d_name) < 128) snprintf(names[nn++], 128, "%s", e->d_name);
        closedir(d);
        snprintf(out_dir, sizeof(out_dir), "%s-swapped", dst_dir);
        mkdir(out_dir, 0755);
        pthread_mutex_lock(&mu);
        fold_total = nn; fold_done = 0;
        pthread_mutex_unlock(&mu);
        for (i = 0; i < nn && !cancel; i++) {
            char ip[800], op[800];
            struct fs_img im;
            struct fs_face f[MAXF];
            const char *dot = strrchr(names[i], '.');
            snprintf(ip, sizeof(ip), "%s/%s", dst_dir, names[i]);
            snprintf(op, sizeof(op), "%s/%.*s.png", out_dir, (int)(dot - names[i]), names[i]);
            snprintf(msg, sizeof(msg), "Picture %d of %d: %s", i + 1, nn, names[i]);
            set_status(msg);
            if (fs_load_image(ip, &im) < 0) continue;
            n = fs_detect(&im, f, MAXF);
            if (n <= 0) none++;
            for (k = 0; k < n; k++) {
                if (!all_faces && k) continue;
                if (fs_swap(&im, &f[k], emb, enhance && fs_have(FS_ENH) ? 80 : 0) < 0) break;
            }
            if (n > 0 && fs_save_image(op, &im) == 0) ok++;
            pthread_mutex_lock(&mu);
            free(res_im.rgb);
            res_im = im;                                /* এখনকারটা দেখানো */
            have_res = 1;
            show_before = 0;
            dst_dirty = 1;
            fold_done = i + 1;
            pthread_mutex_unlock(&mu);
        }
        snprintf(msg, sizeof(msg), "%s: %d pictures swapped, %d without a face - saved in %s", cancel ? "Stopped" : "Done", ok, none, out_dir);
        set_status(msg);
    }
done:
    pthread_mutex_lock(&mu);
    busy = 0;
    pthread_mutex_unlock(&mu);
    return NULL;
}

static void start(int j)
{
    pthread_mutex_lock(&mu);
    if (busy) { pthread_mutex_unlock(&mu); return; }
    busy = 1;
    cancel = 0;
    job = j;
    pthread_mutex_unlock(&mu);
    if (pthread_create(&worker, NULL, work, NULL) != 0) { busy = 0; set_status("Cannot start the work"); return; }
    pthread_detach(worker);
}

static void set_target(const char *p)
{
    struct stat st;
    if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
        snprintf(dst_dir, sizeof(dst_dir), "%s", p);
        dst_path[0] = 0;
        dst_n = -1;
        set_status("A folder: every picture in it gets the face (saved in a new -swapped folder)");
        return;
    }
    dst_dir[0] = 0;
    snprintf(dst_path, sizeof(dst_path), "%s", p);
    start(J_DST);
}

/* ---------- আঁকা ---------- */

static int icon(ui_ctx *u, int x, int y, int sz, int glyph, const char *t, int on, int disabled)
{
    const struct ui_theme *th = ui_theme_get();
    int hov = ui_hover(u, x, y, sz, sz) && !disabled;
    uint32_t col = disabled ? th->text_dim : on ? th->accent : th->text;
    if (on) ug_fill_rrect(u->s, x, y, sz, sz, 8, ug_mix(th->window_bg, th->accent, 25));
    else if (hov) ug_fill_rrect(u->s, x, y, sz, sz, 8, ug_mix(th->window_bg, th->text, 12));
    ug_glyph(u->s, glyph, x + (sz - 20) / 2, y + (sz - 20) / 2, 20, col);
    if (ui_hover(u, x, y, sz, sz) && t) { tip = t; tip_x = x + sz / 2; tip_y = y + sz + 6; }
    return !disabled && ui_clicked(u, x, y, sz, sz);
}

static void draw_tip(ui_ctx *u)
{
    const struct ui_theme *t = ui_theme_get();
    int w, x;
    if (!tip) return;
    w = gfx_text_width(NULL, tip) + 16;
    x = tip_x - w / 2;
    if (x + w > u->w - 4) x = u->w - 4 - w;
    if (x < 4) x = 4;
    ug_shadow(u->s, x, tip_y, w, 24, 6, 6, 40);
    ug_fill_rrect(u->s, x, tip_y, w, 24, 6, ug_mix(t->window_bg, t->text, 85));
    gfx_text(u->s, NULL, x + 8, tip_y + 4, tip, t->window_bg);
}

/* ছবিটা জায়গায় মাপমতো; মুখের বাক্স (hi = বাছাই করা, -1 = কোনোটাই নয়); ফেরত ক্লিক করা মুখ বা -১ */
static int draw_pic(ui_ctx *u, gfx_surface *s, int x, int y, int w, int h, const struct fs_face *f, int nf, int hi, int all, int clickable)
{
    const struct ui_theme *t = ui_theme_get();
    float sc;
    int dw, dh, ox, oy, k, hit = -1;
    if (!s) return -1;
    sc = (float)w / s->w;
    if ((float)h / s->h < sc) sc = (float)h / s->h;
    if (sc > 1) sc = 1;
    dw = (int)(s->w * sc); dh = (int)(s->h * sc);
    ox = x + (w - dw) / 2; oy = y + (h - dh) / 2;
    gfx_blit_scaled(u->s, ox, oy, dw, dh, s);
    for (k = 0; k < nf; k++) {
        int bx = ox + (int)(f[k].box[0] * sc), by = oy + (int)(f[k].box[1] * sc);
        int bw = (int)((f[k].box[2] - f[k].box[0]) * sc), bh = (int)((f[k].box[3] - f[k].box[1]) * sc);
        int sel = all || k == hi;
        uint32_t c = sel ? t->accent : GFX_RGB(230, 230, 230);
        gfx_rect(u->s, bx, by, bw, bh, c);
        gfx_rect(u->s, bx + 1, by + 1, bw - 2, bh - 2, c);
        if (nf > 1) {
            char num[8];
            snprintf(num, sizeof(num), "%d", k + 1);
            ug_fill_rrect(u->s, bx, by - 20 > y ? by - 20 : by, 20, 18, 4, c);
            gfx_text(u->s, NULL, bx + 6, (by - 20 > y ? by - 20 : by) + 1, num, GFX_BLACK);
        }
        if (clickable && ui_clicked(u, bx, by, bw, bh)) hit = k;
    }
    return hit;
}

static void empty_panel(ui_ctx *u, int x, int y, int w, int h, int glyph, const char *l1, const char *l2)
{
    const struct ui_theme *t = ui_theme_get();
    int tw;
    ug_stroke_rrect(u->s, x + 10, y + 10, w - 20, h - 20, 12, ug_mix(t->window_bg, t->text, 25));
    ug_glyph(u->s, glyph, x + w / 2 - 24, y + h / 2 - 50, 48, t->text_dim);
    tw = gfx_text_width(NULL, l1);
    gfx_text(u->s, NULL, x + (w - tw) / 2, y + h / 2 + 10, l1, t->text);
    tw = gfx_text_width(NULL, l2);
    gfx_text(u->s, NULL, x + (w - tw) / 2, y + h / 2 + 32, l2, t->text_dim);
}

static void choose(int target)
{
    char p[600];
    const char *h = getenv("HOME");
    snprintf(p, sizeof(p), "%s", target ? (dst_path[0] ? dst_path : dst_dir[0] ? dst_dir : h ? h : "/home") :
                                    (src_path[0] ? src_path : h ? h : "/home"));
    if (!ui_filedlg(target ? "The picture to change" : "A picture of the face", p, sizeof(p), 0)) return;
    if (target) set_target(p);
    else { snprintf(src_path, sizeof(src_path), "%s", p); have_emb = 0; start(J_SRC); }
}

static void choose_folder(void)
{
    char p[600];
    char *sl;
    const char *h = getenv("HOME");
    snprintf(p, sizeof(p), "%s", dst_dir[0] ? dst_dir : h ? h : "/home");
    if (!ui_filedlg("Choose any picture in the folder", p, sizeof(p), 0)) return;
    sl = strrchr(p, '/');
    if (sl && sl != p) *sl = 0;
    set_target(p);
}

static void save_result(void)
{
    char p[700];
    const char *dot = strrchr(dst_path, '.');
    int r;
    if (!have_res) return;
    if (dot) snprintf(p, sizeof(p), "%.*s-swapped.png", (int)(dot - dst_path), dst_path);
    else snprintf(p, sizeof(p), "%s-swapped.png", dst_path);
    if (!ui_filedlg("Save the new picture", p, sizeof(p), 1)) return;
    pthread_mutex_lock(&mu);
    r = fs_save_image(p, &res_im);
    pthread_mutex_unlock(&mu);
    if (r < 0) ui_msgbox("Face Swap", "Could not save the picture.", UI_MB_OK | UI_MB_ERROR);
    else { char m[760]; snprintf(m, sizeof(m), "Saved %s", p); set_status(m); }
}

int fs_gui_main(const char *target)
{
    ui_ctx u;
    int models_ok, last_check = 0;
    if (gfx_init_window("Face Swap", 1040, 660) < 0) {
        fprintf(stderr, "rozfaceswap: needs the desktop - in a terminal use: rozfaceswap FACE.jpg PICTURE.jpg\n");
        return 1;
    }
    ui_init(&u);
    models_ok = fs_have(FS_DET) && fs_have(FS_REC) && fs_have(FS_SWAP);
    snprintf(status, sizeof(status), models_ok ? "Choose a picture of the face (left), then the picture to change (right)" :
                                                 "The models are not downloaded yet");
    if (target && target[0]) set_target(target);
    while (ui_run(&u)) {
        const struct ui_theme *t = ui_theme_get();
        gfx_surface *s = u.s;
        int W = u.w, H = u.h, pw = (W - 30) / 2, ph = H - TOP_H - BOT_H - 20, x, b, can_swap;
        char st[300];
        tip = NULL;
        u.tick_ms = busy ? 150 : models_ok ? 0 : 1000;
        if (!models_ok && u.now - last_check > 1000) {           /* টার্মিনালে নামানো হলো কিনা */
            last_check = (int)u.now;
            models_ok = fs_have(FS_DET) && fs_have(FS_REC) && fs_have(FS_SWAP);
            if (models_ok) set_status("Models ready - choose a picture of the face (left)");
        }
        pthread_mutex_lock(&mu);
        b = busy;
        if (src_dirty) { gfx_surface_free(src_s); src_s = to_surface(&src_im); src_dirty = 0; }
        if (dst_dirty) {
            gfx_surface_free(dst_s);
            dst_s = to_surface(have_res && !show_before ? &res_im : &dst_im);
            dst_dirty = 0;
        }
        snprintf(st, sizeof(st), "%s", status);
        pthread_mutex_unlock(&mu);
        if (u.drop) {                                            /* টেনে এনে ছাড়া */
            char **list = NULL;
            int n = ui_drop_files(&list), k;
            if (n > 0 && !b) {
                if (u.mx < W / 2 && is_picture(list[0])) { snprintf(src_path, sizeof(src_path), "%s", list[0]); have_emb = 0; start(J_SRC); }
                else if (u.mx >= W / 2) set_target(list[0]);
            }
            for (k = 0; k < n; k++) free(list[k]);
            free(list);
        }
        gfx_clear(s, t->window_bg);
        /* ---- ওপরের আইকন ---- */
        x = 12;
        if (icon(&u, x, 6, 36, UG_FOLDER_OPEN, "Choose the picture of the face", 0, b || !models_ok)) choose(0);
        x += 44;
        gfx_vline(s, x, 12, 24, ug_mix(t->window_bg, t->text, 25));
        x += 10;
        if (icon(&u, x, 6, 36, UG_IMAGE, "Choose the picture to change", 0, b || !models_ok)) choose(1);
        x += 40;
        if (icon(&u, x, 6, 36, UG_FOLDER, "Choose a folder - every picture in it (sprite frames)", dst_dir[0] != 0, b || !models_ok)) choose_folder();
        x += 40;
        if (icon(&u, x, 6, 36, UG_SELECT, all_faces ? "All faces in the picture (click: only one)" : "Only the chosen face (click: all faces)",
                 all_faces, b)) all_faces = !all_faces;
        x += 40;
        if (icon(&u, x, 6, 36, UG_ZOOM_IN, !fs_have(FS_ENH) ? "Sharpen the new face - needs GFPGAN (rozfaceswap pull)" :
                 enhance ? "Sharpen the new face: on (GFPGAN)" : "Sharpen the new face: off", enhance && fs_have(FS_ENH), b || !fs_have(FS_ENH)))
            enhance = !enhance;
        x += 52;
        can_swap = models_ok && have_emb && !b && ((dst_dir[0] != 0) || (dst_n > 0 && dst_im.rgb));
        {                                                        /* বদলানোর আইকন — বড়, রঙিন */
            int hov = ui_hover(&u, x, 4, 40, 40) && can_swap;
            ug_fill_circle(s, x + 20, 24, 20, can_swap ? (hov ? ug_mix(t->accent, GFX_WHITE, 20) : t->accent) : ug_mix(t->window_bg, t->text, 15));
            ug_glyph(s, UG_PLAY, x + 10, 14, 20, can_swap ? GFX_WHITE : t->text_dim);
            if (ui_hover(&u, x, 4, 40, 40)) { tip = dst_dir[0] ? "Swap the face in every picture of the folder" : "Swap the face"; tip_x = x + 20; tip_y = 50; }
            if (can_swap && ui_clicked(&u, x, 4, 40, 40)) start(dst_dir[0] ? J_FOLDER : J_SWAP);
        }
        x += 52;
        if (b && job == J_FOLDER && icon(&u, x, 6, 36, UG_XMARK, "Stop after this picture", 0, 0)) cancel = 1;
        if (b && job == J_FOLDER) x += 40;
        if (icon(&u, x, 6, 36, UG_EYE, show_before ? "Showing the original (click: the new one)" : "Compare with the original",
                 show_before, !have_res || b || dst_dir[0])) { show_before = !show_before; dst_dirty = 1; }
        x += 40;
        if (icon(&u, x, 6, 36, UG_SAVE, "Save the new picture", 0, !have_res || b || dst_dir[0])) save_result();
        if (icon(&u, W - 48, 6, 36, UG_HELP, "Help", 0, 0)) {
            const char *av[] = { "rozhelp", "faceswap", NULL };
            ui_launch(av, NULL);
        }
        /* ---- দুই পাশ ---- */
        if (!models_ok) {
            int cx = W / 2, cy = TOP_H + ph / 2, tw;
            const char *l1 = "Face Swap needs its models once (about 1 GB):";
            const char *l2 = "the InsightFace models are for non-commercial use only.";
            tw = gfx_text_width(NULL, l1); gfx_text(s, NULL, cx - tw / 2, cy - 70, l1, t->text);
            tw = gfx_text_width(NULL, l2); gfx_text(s, NULL, cx - tw / 2, cy - 46, l2, t->text_dim);
            if (icon(&u, cx - 20, cy - 10, 40, UG_DOWNLOAD, "Opens a terminal: rozfaceswap pull", 0, 0)) {
                const char *av[] = { "rozterm", "-w", "-e", "rozfaceswap pull", NULL };
                ui_launch(av, NULL);
            }
            tw = gfx_text_width(NULL, "Download the models");
            gfx_text(s, NULL, cx - tw / 2, cy + 38, "Download the models", t->accent);
        } else {
            int y0 = TOP_H + 10, hit;
            gfx_text(s, NULL, 16, y0 - 4, "The face", t->text_dim);
            gfx_text(s, NULL, 20 + pw, y0 - 4, dst_dir[0] ? "The folder" : "The picture", t->text_dim);
            if (src_s) draw_pic(&u, src_s, 10, y0 + 16, pw, ph - 16, src_faces, src_n > 0 ? 1 : 0, 0, 0, 0);
            else {
                empty_panel(&u, 10, y0 + 16, pw, ph - 16, UG_FOLDER_OPEN, "A picture of the face", "click here, or drag a picture here");
                if (!b && ui_clicked(&u, 10, y0 + 16, pw, ph - 16)) choose(0);
            }
            if (dst_dir[0] && !(have_res && dst_s)) {
                char l[700];
                snprintf(l, sizeof(l), "%s", dst_dir);
                empty_panel(&u, 20 + pw, y0 + 16, pw, ph - 16, UG_FOLDER, l, "every picture in it gets the face");
            } else if (dst_s) {
                hit = draw_pic(&u, dst_s, 20 + pw, y0 + 16, pw, ph - 16, have_res && !show_before ? NULL : dst_faces,
                               have_res && !show_before ? 0 : (dst_n > 0 ? dst_n : 0), pick, all_faces, !b);
                if (hit >= 0) { pick = hit; all_faces = 0; }
            } else {
                empty_panel(&u, 20 + pw, y0 + 16, pw, ph - 16, UG_IMAGE, "The picture to change", "click here, or drag a picture or a folder here");
                if (!b && ui_clicked(&u, 20 + pw, y0 + 16, pw, ph - 16)) choose(1);
            }
        }
        /* ---- নিচের লাইন ---- */
        ug_fill_rrect(s, 0, H - BOT_H, W, BOT_H, 0, ug_mix(t->window_bg, t->text, 6));
        if (b) ug_glyph(s, UG_REFRESH, 10, H - BOT_H + 6, 18, t->accent);
        gfx_set_clip(s, b ? 36 : 12, H - BOT_H, W - 50, BOT_H);
        gfx_text(s, NULL, b ? 36 : 12, H - BOT_H + 6, st, t->text);
        gfx_reset_clip(s);
        if (b && job == J_FOLDER && fold_total > 0) {
            int bw = 160, bx = W - bw - 12;
            ug_fill_rrect(s, bx, H - BOT_H + 10, bw, 10, 5, ug_mix(t->window_bg, t->text, 18));
            ug_fill_rrect(s, bx, H - BOT_H + 10, bw * fold_done / fold_total, 10, 5, t->accent);
        }
        draw_tip(&u);
    }
    cancel = 1;
    return 0;
}
