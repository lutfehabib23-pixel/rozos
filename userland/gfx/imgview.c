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
 *   Delete = `deldlg` (জিজ্ঞেস করে) — শেষ হলে ফোল্ডার আবার পড়া হয়।
 * ধাপ ২৮গ-২: একবার ক্লিক = বাছাই, ডাবল-ক্লিক/Enter = খোলা; Ctrl+ক্লিক = যোগ/বাদ, Shift+ক্লিক =
 *   পরিসর, Ctrl+A = সব, Esc = বাছাই মোছা (একটা থাকলে বন্ধ)। বাছাই করা সবগুলোতে Cut/Copy/Delete।
 *   "Rename all...": Habib#000 → Habib#001, Habib#002 ... (শূন্য যতগুলো, ততো ঘর; শেষের সংখ্যা
 *   শূন্য না হলে সেখান থেকে) — বাছাই করা একাধিক থাকলে সেগুলো, নইলে ফোল্ডারের সব ছবি।
 * ধাপ ৩৬ট: বড় ছবিতে সম্পাদনা —
 *   জুম: চাকা (মাউস যেখানে সেখানে), + - , 0 = মাপমতো, 1 = ১০০%; বড় হলে বাঁ বোতামে টেনে দেখা
 *   ঘোরানো: r (ডানে) l (বাঁয়ে); উল্টানো: h (আড়াআড়ি) v (খাড়া)
 *   Crop: c বা বোতাম — ছবির ওপর টেনে আয়তক্ষেত্র (কোণা/কিনারা টেনে মাপ, ভেতরে টেনে সরানো),
 *         Enter = কাটা, Esc = বাতিল
 *   Resize: চওড়া (উচ্চতা অনুপাতে), "WxH" বা "50%"
 *   Ctrl+Z = আগের অবস্থা; Ctrl+S = Save (একই ফাইলে, আগে জিজ্ঞেস করে); Save as = নতুন নাম
 *   (.png .jpg .bmp); না-রাখা বদল নিয়ে অন্য ছবিতে গেলে/বন্ধ করলে জিজ্ঞেস করে
 *   Delete = ছবি Trash-এ (থাম্বনেইলেও Delete এখন Trash-এ) */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <pthread.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozglyph.h>                            /* ধাপ ৩৭ঙ */
#include <rozthumb.h>
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

#define MAX_FILES 16384                          /* ধাপ ৪১ত: ৫১২ ছিল — বড় ফোল্ডারের শেষের ছবি তালিকায় আসত না */
#define CELL_W    150
#define CELL_H    136
#define THUMB_W   128
#define THUMB_H   100
#define TOP_H     34

/* ধাপ ৩৭ঠ: টুলবারের আইকন-বোতাম (৩০×২৬): মাউস রাখলে হালকা পটভূমি আর নাম (*tip), ক্লিকে 1।
 * glyph = -100: আইকনের বদলে "1:1" লেখা */
static int tb_icon(ui_ctx *u, gfx_surface *s, int x, int glyph, const char *label, const char **tip, int *tipx)
{
    const struct ui_theme *T = ui_theme_get();
    int hov = ui_hover(u, x, 4, 30, 26);
    if (hov) {
        ug_fill_rrect(s, x, 4, 30, 26, 5, ug_mix(T->face, T->text, 12));
        *tip = label;
        *tipx = x;
    }
    if (glyph == -100) gfx_text(s, NULL, x + (30 - gfx_text_width(NULL, "1:1")) / 2, 9, "1:1", T->text);
    else ug_glyph(s, glyph, x + 5, 7, 20, T->text);
    return ui_clicked(u, x, 4, 30, 26);
}
#define INFO_H    28

static char *files[MAX_FILES];
/* ধাপ ২৮চ-১: থাম্বনেইল এখন librozthumb-এ (RAM + ডিস্ক-ক্যাশ + EXIF) — এখানে শুধু চাবি:
 * মাপ আর বদলের সময় (ফোল্ডার আবার পড়লেও যেগুলো বদলায়নি সেগুলো সাথে সাথে দেখায়) */
static long fsize[MAX_FILES], fmtime[MAX_FILES];
static int nfiles;
static char folder[512] = "/usr/share/images";

static int is_image(const char *name)
{
    static const char *const ext[] = { ".jpg", ".jpeg", ".png", ".bmp", ".gif", ".tga", ".ppm", ".pgm", ".pnm", ".webp" };   /* ধাপ ৪২থ: webp */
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
        fsize[i] = fmtime[i] = 0;
    }
    nfiles = 0;
}

static void add_file(const char *p)
{
    if (nfiles >= MAX_FILES) return;
    files[nfiles] = strdup(p);
    if (files[nfiles]) {
        struct stat st;
        if (stat(p, &st) == 0) { fsize[nfiles] = (long)st.st_size; fmtime[nfiles] = (long)st.st_mtime; }
        nfiles++;
    }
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
    {                                            /* ধাপ ২৮চ-১: থাম্বনেইলের চাবি */
        int i;
        for (i = first; i < nfiles; i++) {
            struct stat st;
            if (stat(files[i], &st) == 0) { fsize[i] = (long)st.st_size; fmtime[i] = (long)st.st_mtime; }
        }
    }
}

/* ধাপ ৪১ত: খোলা ছবি ফোল্ডারের তালিকায় না থাকলে (তালিকা ভরা ছিল, বা নাম অন্যরকম) নামের ক্রমে ঢোকানো — আগে পুরো
 * তালিকা ফেলে শুধু সেই ছবি থাকত, তাই Next/Previous কিছু করত না। ফেরত তার জায়গা; জায়গা না থাকলে -1 */
static int insert_file(const char *p)
{
    int at = 0, k;
    if (nfiles >= MAX_FILES) return -1;
    while (at < nfiles && strcasecmp(files[at], p) < 0) at++;
    add_file(p);                                         /* শেষে যোগ, stat-সহ */
    if (at >= nfiles - 1) return nfiles - 1;
    {
        char *f = files[nfiles - 1];
        long sz = fsize[nfiles - 1], mt = fmtime[nfiles - 1];
        for (k = nfiles - 1; k > at; k--) { files[k] = files[k - 1]; fsize[k] = fsize[k - 1]; fmtime[k] = fmtime[k - 1]; }
        files[at] = f; fsize[at] = sz; fmtime[at] = mt;
    }
    return at;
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

enum { M_OPEN = 1, M_CUT, M_COPY, M_PASTE, M_RENAME, M_DELETE, M_REFRESH, M_RENALL, M_SELALL };

/* ধাপ ২৮গ-২: একাধিক বাছাই */
static unsigned char mk[MAX_FILES];
static int anchor = -1;

static int marked_count(void)
{
    int i, n = 0;
    for (i = 0; i < nfiles; i++) n += mk[i] != 0;
    return n;
}

static void mark_only(int i)
{
    memset(mk, 0, sizeof(mk));
    if (i >= 0 && i < MAX_FILES) mk[i] = 1;
}

static int folder_mode(void) { return folder[0] == '/'; }   /* "(3 files)" তালিকায় Paste নেই */

/* ---------- ধাপ ৩৭ঙ: ছবির লেখা clipboard-এ (rozocr প্যাকেজ) ----------
 * পেছনে `rozocr --copy FILE` — জানালা আটকায় না; শেষ হলে নিচের লাইনে খবর। */
static pid_t ocr_pid;
static char ocr_msg[160];
static long ocr_msg_at;

static void ocr_start(const char *path)
{
    pid_t pid;
    if (ocr_pid > 0) return;
    if (access("/usr/bin/rozocr", X_OK) != 0) {
        ui_msgbox("Images", "To copy the text in pictures, install the OCR package:\n\n    rozpkg install rozocr",
                  UI_MB_OK | UI_MB_INFO);
        return;
    }
    pid = fork();
    if (pid < 0) return;
    if (pid == 0) {
        int fd = open("/dev/null", O_RDWR);
        if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); }
        for (fd = 3; fd < 256; fd++) close(fd);
        execl("/usr/bin/rozocr", "rozocr", "--copy", path, (char *)NULL);
        _exit(127);
    }
    ocr_pid = pid;
    snprintf(ocr_msg, sizeof(ocr_msg), " Reading the text in the picture ... ");
    ocr_msg_at = gfx_ticks_ms();
}

static void ocr_poll(void)
{
    int st;
    if (ocr_pid <= 0 || waitpid(ocr_pid, &st, WNOHANG) != ocr_pid) return;
    ocr_pid = 0;
    if (WIFEXITED(st) && WEXITSTATUS(st) == 0) snprintf(ocr_msg, sizeof(ocr_msg), " The text is copied - paste it with Ctrl+V ");
    else if (WIFEXITED(st) && WEXITSTATUS(st) == 3) snprintf(ocr_msg, sizeof(ocr_msg), " No text found in this picture ");
    else snprintf(ocr_msg, sizeof(ocr_msg), " Could not read the text in this picture ");
    ocr_msg_at = gfx_ticks_ms();
}

static void clip_write(int cut, const char *path)
{
    FILE *f = roz_private(CLIP_FILE);
    int i, n = 0;
    if (!f) { snprintf(msg, sizeof(msg), "Cannot write the clipboard"); return; }
    fprintf(f, "%s\n", cut ? "cut" : "copy");
    /* ধাপ ২৮গ-২: বাছাই করা সব (একটার বেশি হলে), নইলে এই একটা */
    if (marked_count() > 1) {
        for (i = 0; i < nfiles; i++) if (mk[i]) { fprintf(f, "%s\n", files[i]); n++; }
    } else { fprintf(f, "%s\n", path); n = 1; }
    fclose(f);
    if (n > 1) snprintf(msg, sizeof(msg), "%s %d pictures - Paste here, in Files or on the desktop", cut ? "Cut" : "Copied", n);
    else snprintf(msg, sizeof(msg), "%s %s - Paste here, in Files or on the desktop", cut ? "Cut" : "Copied",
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
    memset(mk, 0, sizeof(mk));                   /* ধাপ ২৮গ-২ */
    for (i = 0; i < nfiles; i++)
        if (keep_name[0] && !strcmp(base_name(files[i]), keep_name)) return i;
    if (old_sel >= nfiles) old_sel = nfiles - 1;
    return old_sel < 0 ? 0 : old_sel;
}

/* ধাপ ২৮গ-২: "Rename all" — নাম+সংখ্যা: শেষের অঙ্কগুলো = ঘর (Habib#000 → ৩ ঘর, ১ থেকে);
 * অঙ্ক না থাকলে ৩ ঘর যোগ। প্রতিটার নিজের এক্সটেনশন থাকে। আগে অস্থায়ী নামে, তারপর আসল নামে
 * (যাতে নতুন নাম পুরোনো কোনোটার সাথে মিলে গেলেও কিছু না হারায়)। */
static void rename_all(void)
{
    char pat[200], title[80], pre[200], q[700], (*newp)[600] = NULL, (*tmpp)[600] = NULL;
    int idx[MAX_FILES], n = 0, i, j, width = 3, start = 1, bad = 0, done = 0;
    size_t L;
    if (!folder_mode() || !nfiles) return;
    if (marked_count() > 1) { for (i = 0; i < nfiles; i++) if (mk[i]) idx[n++] = i; }
    else for (i = 0; i < nfiles; i++) idx[n++] = i;
    snprintf(title, sizeof(title), "Rename %d pictures (%s)", n, marked_count() > 1 ? "the selected ones" : "all in this folder");
    pat[0] = 0;                                  /* খালি — নিজের নাম লেখো */
    if (!ui_inputbox(title, "New name (zeros = digits, Habib#000 = Habib#001, #002 ...):", pat, sizeof(pat)) || !pat[0]) return;
    if (strchr(pat, '/')) { ui_msgbox("Rename all", "A name cannot contain '/'.", UI_MB_OK | UI_MB_ERROR); return; }
    /* শেষের অঙ্কের সারি */
    L = strlen(pat);
    j = (int)L;
    while (j > 0 && pat[j - 1] >= '0' && pat[j - 1] <= '9') j--;
    snprintf(pre, sizeof(pre), "%.*s", j, pat);
    if (j < (int)L) {
        width = (int)L - j;
        start = atoi(pat + j);
        if (start <= 0) start = 1;
    }
    newp = malloc((size_t)n * sizeof(*newp));
    tmpp = malloc((size_t)n * sizeof(*tmpp));
    if (!newp || !tmpp) { free(newp); free(tmpp); return; }
    for (i = 0; i < n; i++) {
        const char *b = base_name(files[idx[i]]), *dot = strrchr(b, '.');
        struct stat st;
        int k, mine = 0;
        snprintf(newp[i], sizeof(newp[i]), "%s/%s%0*d%s", folder, pre, width, start + i, dot ? dot : "");
        snprintf(tmpp[i], sizeof(tmpp[i]), "%s/.rozren-%d-%d%s", folder, (int)getpid(), i, dot ? dot : "");
        /* নতুন নামটা আগে থেকে আছে আর সেটা এই দলের কোনো ছবি নয় → থামা */
        if (stat(newp[i], &st) == 0) {
            for (k = 0; k < n; k++) if (!strcmp(files[idx[k]], newp[i])) mine = 1;
            if (!mine) {
                snprintf(q, sizeof(q), "\"%s\" already exists in this folder.\nNothing was renamed - choose another name.",
                         base_name(newp[i]));
                ui_msgbox("Rename all", q, UI_MB_OK | UI_MB_ERROR);
                free(newp); free(tmpp);
                return;
            }
        }
    }
    for (i = 0; i < n; i++) if (rename(files[idx[i]], tmpp[i]) != 0) { bad = i + 1; break; }
    if (bad) {                                   /* প্রথম ধাপেই সমস্যা — যা সরানো হয়েছিল ফেরত */
        for (i = 0; i < bad - 1; i++) rename(tmpp[i], files[idx[i]]);
        snprintf(q, sizeof(q), "Cannot rename %s:\n%s\nNothing was renamed.", base_name(files[idx[bad - 1]]), strerror(errno));
        ui_msgbox("Rename all", q, UI_MB_OK | UI_MB_ERROR);
        free(newp); free(tmpp);
        return;
    }
    for (i = 0; i < n; i++) if (rename(tmpp[i], newp[i]) == 0) done++;
    sync();
    snprintf(keep_name, sizeof(keep_name), "%s", base_name(newp[0]));
    snprintf(msg, sizeof(msg), done == n ? "Renamed %d pictures: %s ... %s" : "Renamed %d pictures - some failed (%s ... %s)",
             done, base_name(newp[0]), base_name(newp[n - 1]));
    free(newp); free(tmpp);
    memset(mk, 0, sizeof(mk));
    reread(0);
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
        if (marked_count() > 1) {                /* ধাপ ২৮গ-২: অনেকগুলো — একবার জিজ্ঞেস করে */
            char q[160];
            int i, n = marked_count(), done = 0;
            snprintf(q, sizeof(q), "Move %d pictures to the Trash?\n\n(You can restore them from Files > Trash.)", n);   /* ধাপ ৩৬ট */
            if (ui_msgbox("Delete", q, UI_MB_YESNO | UI_MB_QUESTION) != UI_YES) break;
            for (i = 0; i < nfiles; i++) if (mk[i] && ui_trash_put(files[i]) == 0) done++;
            sync();
            reread(sel);
            memset(mk, 0, sizeof(mk));
            snprintf(msg, sizeof(msg), done == n ? "Moved %d pictures to the Trash" : "Moved %d pictures to the Trash - some could not be moved (another drive?)", done);
        } else if (f) run_helper("deldlg", f, NULL);
        break;
    case M_RENALL:
        rename_all();
        break;
    }
}

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s ? s + 1 : p;
}

/* ধাপ ২৮চ-১: একটা থাম্বনেইল তৈরি — আগে পর্দায় দেখা ঘরগুলো (first..last), তারপর বাকিগুলো
 * ক্রমে; আর বাকি থাকলে 1। ছোট করার কাজ (make_thumb) librozthumb-এ গেছে */
/* ধাপ ২৮চ-২: তৈরি এখন পেছনের থ্রেডে (rozthumb_request) — উইন্ডো একটুও থামে না। প্রতি ফ্রেমে
 * দেখা ঘরগুলো চাওয়া (তালিকার ওপরে ওঠে), তালিকা প্রায় খালি হলে বাকিগুলো থেকে ১৬টা; ফেরত:
 * এখনো কাজ বাকি থাকলে 1 (তখন একটু পরে আবার আঁকা) */
static int load_next_thumb(int first, int last)
{
    int i, st, added = 0;
    if (rozthumb_pending() < 8)
        for (i = 0; i < nfiles && added < 16; i++) {
            if (i >= first && i <= last) continue;
            rozthumb_peek(files[i], fsize[i], fmtime[i], &st);
            if (st == ROZTHUMB_NONE) { rozthumb_request(files[i], fsize[i], fmtime[i]); added++; }
        }
    for (i = last; i >= first; i--) {            /* শেষে চাওয়া আগে হয় — তাই নিচ থেকে ওপরে চাওয়া */
        if (i < 0 || i >= nfiles) continue;
        rozthumb_peek(files[i], fsize[i], fmtime[i], &st);
        if (st == ROZTHUMB_NONE || st == ROZTHUMB_PENDING) rozthumb_request(files[i], fsize[i], fmtime[i]);
    }
    return rozthumb_pending() > 0 || added > 0;
}

/* ================= ধাপ ২৮চ-২: বড় ছবি আগে থেকে (prefetch) =================
 * পেছনের থ্রেড এখনকার ছবি, তারপর পরের আর আগেরটা খুলে RAM-এ রাখে (সর্বোচ্চ ৫টা, ~২৫৬ MB) —
 * ← → চাপলে সাথে সাথে বদলায়। চাবি = পথ (ফোল্ডার আবার পড়লেও টেকে)। EXIF orientation মানা হয়।
 * না হওয়া পর্যন্ত থাম্বনেইল বড় করে দেখায়। */
#define PF_N   5
#define PF_CAP (256L * 1024 * 1024)
static struct { char *path; gfx_surface *s; int state; } pf[PF_N];   /* state 0 খালি, 1 খোলা হচ্ছে, 2 আছে, 3 পড়া যায়নি */
static char *pf_want[3];
static pthread_mutex_t pf_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pf_cv = PTHREAD_COND_INITIALIZER;
static int pf_up;

static int pf_wanted(const char *p)
{
    int k;
    for (k = 0; k < 3; k++) if (pf_want[k] && !strcmp(pf_want[k], p)) return 1;
    return 0;
}

static int pf_find(const char *p)
{
    int k;
    for (k = 0; k < PF_N; k++) if (pf[k].path && !strcmp(pf[k].path, p)) return k;
    return -1;
}

static long pf_bytes(void)
{
    long b = 0;
    int k;
    for (k = 0; k < PF_N; k++) if (pf[k].s) b += (long)pf[k].s->w * pf[k].s->h * 4;
    return b;
}

static void pf_drop(int k)
{
    if (pf[k].s) gfx_surface_free(pf[k].s);
    free(pf[k].path);
    pf[k].path = NULL;
    pf[k].s = NULL;
    pf[k].state = 0;
}

static void *pf_worker(void *arg)
{
    (void)arg;
    for (;;) {
        char *path = NULL;
        int k, slot = -1;
        gfx_surface *img;
        pthread_mutex_lock(&pf_mu);
        for (;;) {                               /* চাওয়া তালিকার প্রথম যেটা এখনো নেই */
            for (k = 0; k < 3 && !path; k++)
                if (pf_want[k] && pf_find(pf_want[k]) < 0) path = strdup(pf_want[k]);
            if (path) break;
            pthread_cond_wait(&pf_cv, &pf_mu);
        }
        for (k = 0; k < PF_N; k++) if (!pf[k].path) { slot = k; break; }
        if (slot < 0)                            /* চাওয়া নয় এমন একটা সরানো */
            for (k = 0; k < PF_N; k++) if (pf[k].state != 1 && !pf_wanted(pf[k].path)) { pf_drop(k); slot = k; break; }
        if (slot < 0) { free(path); pthread_cond_wait(&pf_cv, &pf_mu); pthread_mutex_unlock(&pf_mu); continue; }
        pf[slot].path = path;
        pf[slot].state = 1;
        pthread_mutex_unlock(&pf_mu);
        img = gfx_load_image(path);              /* ধীর কাজ — lock ছাড়া */
        if (img) img = rozthumb_orient(img, rozthumb_file_orientation(path));
        pthread_mutex_lock(&pf_mu);
        pf[slot].s = img;
        pf[slot].state = img ? 2 : 3;
        /* মেমোরি বেশি হলে চাওয়া নয় এমনগুলো ছাড়া */
        for (k = 0; k < PF_N && pf_bytes() > PF_CAP; k++)
            if (k != slot && pf[k].state >= 2 && !pf_wanted(pf[k].path)) pf_drop(k);
        pthread_mutex_unlock(&pf_mu);
    }
    return NULL;
}

/* এখনকার ছবি cur: চাওয়া = cur, পরেরটা, আগেরটা (সেই ক্রমে) */
static void pf_request(int cur)
{
    int k, idx[3];
    idx[0] = cur;
    idx[1] = nfiles > 1 ? (cur + 1) % nfiles : -1;
    idx[2] = nfiles > 2 ? (cur + nfiles - 1) % nfiles : -1;
    pthread_mutex_lock(&pf_mu);
    for (k = 0; k < 3; k++) {
        free(pf_want[k]);
        pf_want[k] = idx[k] >= 0 ? strdup(files[idx[k]]) : NULL;
    }
    if (!pf_up) {
        pthread_t th;
        if (pthread_create(&th, NULL, pf_worker, NULL) == 0) { pthread_detach(th); pf_up = 1; }
    }
    pthread_cond_signal(&pf_cv);
    pthread_mutex_unlock(&pf_mu);
}

/* এখনকার ছবি: 2 = আছে (*out), 1 = খোলা হচ্ছে, 3 = পড়া যায়নি। থ্রেড না থাকলে এখানেই খোলা */
static int pf_get(const char *path, gfx_surface **out)
{
    int k, st;
    *out = NULL;
    pthread_mutex_lock(&pf_mu);
    k = pf_find(path);
    st = k >= 0 ? pf[k].state : 1;
    if (st == 2) *out = pf[k].s;
    if (!pf_up && k < 0) {                       /* থ্রেড নেই — আগের মতো সরাসরি */
        int slot;
        for (slot = 0; slot < PF_N && pf[slot].path; slot++) {}
        if (slot == PF_N) { pf_drop(0); slot = 0; }
        pf[slot].path = strdup(path);
        pf[slot].s = gfx_load_image(path);
        if (pf[slot].s) pf[slot].s = rozthumb_orient(pf[slot].s, rozthumb_file_orientation(path));
        pf[slot].state = pf[slot].s ? 2 : 3;
        st = pf[slot].state;
        *out = pf[slot].s;
    }
    pthread_mutex_unlock(&pf_mu);
    return st;
}

/* নামটা ঘরের চওড়ায় কাটা */
/* অ্যানিমেটেড GIF: দেখা ছবিটা .gif আর একাধিক ফ্রেম হলে সব ফ্রেম মেমোরিতে রেখে পালা করে দেখানো
 * (ধাপ ৪২থ: চলমান .webp-ও একইভাবে) */
static int an_for = -1, an_n, an_i;
static gfx_surface **an_fr;
static int *an_dl;
static long an_next;

static int name_is_gif(const char *p)
{
    size_t n = strlen(p);
    return n > 4 && (strcmp(p + n - 4, ".gif") == 0 || strcmp(p + n - 4, ".GIF") == 0);
}

static int name_is_webp(const char *p)          /* ধাপ ৪২থ */
{
    size_t n = strlen(p);
    return n > 5 && strcasecmp(p + n - 5, ".webp") == 0;
}

static void anim_drop(void)
{
    if (an_fr) gfx_free_gif_anim(an_fr, an_dl, an_n);
    an_fr = NULL; an_dl = NULL; an_n = 0; an_i = 0; an_for = -1;
}

/* cur-এর অ্যানিমেশন (দরকার হলে পড়া); একক-ফ্রেম বা GIF না হলে NULL */
static gfx_surface *anim_frame(int cur, long now, int *tick)
{
    if (an_for != cur) {
        anim_drop();
        an_for = cur;
        if ((name_is_gif(files[cur]) || name_is_webp(files[cur])) && fsize[cur] < 64L * 1024 * 1024) {
            an_n = name_is_webp(files[cur]) ? gfx_load_webp_anim(files[cur], &an_fr, &an_dl)
                                            : gfx_load_gif_anim(files[cur], &an_fr, &an_dl);
            if (an_n > 0 && (long)an_fr[0]->w * an_fr[0]->h * an_n > 64L * 1024 * 1024) {   /* > ২৫৬ MB নয় */
                gfx_free_gif_anim(an_fr, an_dl, an_n);
                an_fr = NULL; an_dl = NULL; an_n = 0;
            }
            an_next = now + (an_n > 1 ? an_dl[0] : 0);
        }
    }
    if (an_n < 2) return NULL;
    if (now >= an_next) {
        an_i = (an_i + 1) % an_n;
        an_next = now + (an_dl[an_i] < 20 ? 20 : an_dl[an_i]);
    }
    *tick = (int)(an_next - now) > 10 ? (int)(an_next - now) : 10;
    return an_fr[an_i];
}

/* ================= ধাপ ৩৬ট: বড় ছবিতে সম্পাদনা ================= */
#define UNDO_N 8
static gfx_surface *ed;                  /* সম্পাদিত কপি (NULL = মূল ছবিই দেখানো) */
static int ed_for = -1, ed_dirty;
static gfx_surface *undo_st[UNDO_N];
static int undo_n;
static gfx_surface *view_cache;          /* ছোট করে দেখানোর জন্য মসৃণ কপি */
static const gfx_surface *vc_src;
static int vc_w, vc_h, vc_gen, ed_gen;
static char img_title[300];              /* জানালার শিরোনামে এখনকার ছবির পথ */

static gfx_surface *surf_copy(const gfx_surface *a)
{
    gfx_surface *d = gfx_surface_new(a->w, a->h);
    int y;
    if (!d) return NULL;
    for (y = 0; y < a->h; y++) memcpy(d->px + (size_t)y * d->stride, a->px + (size_t)y * a->stride, (size_t)a->w * 4);
    return d;
}

static void undo_clear(void)
{
    int i;
    for (i = 0; i < undo_n; i++) gfx_surface_free(undo_st[i]);
    undo_n = 0;
}

static void ed_drop(void)
{
    undo_clear();
    if (ed) gfx_surface_free(ed);
    ed = NULL;
    ed_for = -1;
    ed_dirty = 0;
    ed_gen++;
}

/* নতুন ফল বসানো: আগেরটা undo-তে (বেশি হলে সবচেয়ে পুরোনোটা বাদ; বড় ছবিতে কম ধাপ) */
static void ed_commit(gfx_surface *now, const gfx_surface *base, int cur)
{
    long px = (long)now->w * now->h, budget = 64L * 1024 * 1024 / 4 * 4;   /* ~২৫৬ MB পিক্সেলে */
    gfx_surface *old = ed ? ed : surf_copy(base);
    if (old) {
        if (undo_n == UNDO_N || (long)(undo_n + 1) * px > budget) {
            if (undo_n > 0) { gfx_surface_free(undo_st[0]); memmove(undo_st, undo_st + 1, sizeof(undo_st[0]) * (size_t)(undo_n - 1)); undo_n--; }
        }
        if ((long)(undo_n + 1) * px <= budget || undo_n == 0) undo_st[undo_n++] = old;
        else gfx_surface_free(old);
    }
    ed = now;
    ed_for = cur;
    ed_dirty = 1;
    ed_gen++;
}

static gfx_surface *rotate90(const gfx_surface *a, int right)
{
    gfx_surface *d = gfx_surface_new(a->h, a->w);
    int x, y;
    if (!d) return NULL;
    for (y = 0; y < a->h; y++)
        for (x = 0; x < a->w; x++) {
            uint32_t c = a->px[(size_t)y * a->stride + x];
            if (right) d->px[(size_t)x * d->stride + (a->h - 1 - y)] = c;
            else d->px[(size_t)(a->w - 1 - x) * d->stride + y] = c;
        }
    return d;
}

static gfx_surface *flipped(const gfx_surface *a, int horiz)
{
    gfx_surface *d = gfx_surface_new(a->w, a->h);
    int x, y;
    if (!d) return NULL;
    for (y = 0; y < a->h; y++)
        for (x = 0; x < a->w; x++)
            d->px[(size_t)y * d->stride + x] = horiz ? a->px[(size_t)y * a->stride + (a->w - 1 - x)]
                                                     : a->px[(size_t)(a->h - 1 - y) * a->stride + x];
    return d;
}

static gfx_surface *cropped(const gfx_surface *a, int cx, int cy, int cw, int ch)
{
    gfx_surface *d;
    int y;
    if (cx < 0) { cw += cx; cx = 0; }
    if (cy < 0) { ch += cy; cy = 0; }
    if (cx + cw > a->w) cw = a->w - cx;
    if (cy + ch > a->h) ch = a->h - cy;
    if (cw < 1 || ch < 1 || !(d = gfx_surface_new(cw, ch))) return NULL;
    for (y = 0; y < ch; y++) memcpy(d->px + (size_t)y * d->stride, a->px + (size_t)(cy + y) * a->stride + cx, (size_t)cw * 4);
    return d;
}

/* মাপ বদল: ছোট করতে ঘরের গড় (মসৃণ), বড় করতে bilinear */
static gfx_surface *resampled(const gfx_surface *a, int nw, int nh)
{
    gfx_surface *d;
    int x, y;
    if (nw < 1 || nh < 1 || nw > 16384 || nh > 16384 || !(d = gfx_surface_new(nw, nh))) return NULL;
    for (y = 0; y < nh; y++)
        for (x = 0; x < nw; x++) {
            uint32_t out;
            if (nw <= a->w && nh <= a->h) {
                int x0 = (int)((long)x * a->w / nw), x1 = (int)((long)(x + 1) * a->w / nw);
                int y0 = (int)((long)y * a->h / nh), y1 = (int)((long)(y + 1) * a->h / nh), xx, yy;
                unsigned long r = 0, g = 0, b = 0, al = 0, n = 0;
                if (x1 <= x0) x1 = x0 + 1;
                if (y1 <= y0) y1 = y0 + 1;
                for (yy = y0; yy < y1; yy++)
                    for (xx = x0; xx < x1; xx++) {
                        uint32_t c = a->px[(size_t)yy * a->stride + xx];
                        al += c >> 24; r += (c >> 16) & 255; g += (c >> 8) & 255; b += c & 255; n++;
                    }
                out = (uint32_t)((al / n) << 24 | (r / n) << 16 | (g / n) << 8 | (b / n));
            } else {
                float fx = (x + 0.5f) * a->w / nw - 0.5f, fy = (y + 0.5f) * a->h / nh - 0.5f, tx, ty;
                int ix, iy, ix1, iy1, k;
                uint32_t c00, c10, c01, c11;
                if (fx < 0) fx = 0;
                if (fy < 0) fy = 0;
                ix = (int)fx; iy = (int)fy;
                ix1 = ix + 1 < a->w ? ix + 1 : ix;
                iy1 = iy + 1 < a->h ? iy + 1 : iy;
                tx = fx - ix; ty = fy - iy;
                c00 = a->px[(size_t)iy * a->stride + ix]; c10 = a->px[(size_t)iy * a->stride + ix1];
                c01 = a->px[(size_t)iy1 * a->stride + ix]; c11 = a->px[(size_t)iy1 * a->stride + ix1];
                out = 0;
                for (k = 0; k < 32; k += 8) {
                    float v0 = ((c00 >> k) & 255) * (1 - tx) + ((c10 >> k) & 255) * tx;
                    float v1 = ((c01 >> k) & 255) * (1 - tx) + ((c11 >> k) & 255) * tx;
                    out |= (uint32_t)(v0 * (1 - ty) + v1 * ty + 0.5f) << k;
                }
            }
            d->px[(size_t)y * d->stride + x] = out;
        }
    return d;
}

/* ছবি আঁকা: (ox, oy) পর্দায় ছবির কোণা, sc গুণ; শুধু দেখা অংশ (বড় জুমেও দ্রুত)।
 * ছোট করে দেখাতে আগে একবার মসৃণ কপি (view_cache) — তারপর এক-এক পিক্সেল */
static void draw_image(gfx_surface *s, const gfx_surface *im, int ax, int ay, int aw, int ah, double sc, int ox, int oy, uint32_t bg)
{
    static int *sxt;
    static int sxt_n;
    int dw = (int)(im->w * sc + 0.5), dh = (int)(im->h * sc + 0.5), x0, x1, y0, y1, x, y;
    const gfx_surface *src = im;
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    if (sc < 0.999) {
        if (!view_cache || vc_src != im || vc_w != dw || vc_h != dh || vc_gen != ed_gen) {
            if (view_cache) gfx_surface_free(view_cache);
            view_cache = resampled(im, dw, dh);
            vc_src = im; vc_w = dw; vc_h = dh; vc_gen = ed_gen;
        }
        if (view_cache) src = view_cache;
    }
    x0 = ox > ax ? ox : ax; x1 = ox + dw < ax + aw ? ox + dw : ax + aw;
    y0 = oy > ay ? oy : ay; y1 = oy + dh < ay + ah ? oy + dh : ay + ah;
    if (x1 <= x0 || y1 <= y0) return;
    if (sxt_n < x1 - x0) { free(sxt); sxt = malloc(sizeof(int) * (size_t)(x1 - x0)); sxt_n = sxt ? x1 - x0 : 0; if (!sxt) return; }
    for (x = x0; x < x1; x++) {
        int v = src == im ? (int)((x - ox) / sc) : x - ox;
        sxt[x - x0] = v < 0 ? 0 : v >= src->w ? src->w - 1 : v;
    }
    for (y = y0; y < y1; y++) {
        int sy = src == im ? (int)((y - oy) / sc) : y - oy;
        const uint32_t *row;
        uint32_t *out = s->px + (size_t)y * s->stride;
        if (sy < 0) sy = 0;
        if (sy >= src->h) sy = src->h - 1;
        row = src->px + (size_t)sy * src->stride;
        for (x = x0; x < x1; x++) {
            uint32_t c = row[sxt[x - x0]], a = c >> 24;
            if (a == 255) out[x] = c;
            else {                               /* স্বচ্ছ অংশ পটভূমির ওপর */
                uint32_t r = (((c >> 16) & 255) * a + ((bg >> 16) & 255) * (255 - a)) / 255;
                uint32_t g = (((c >> 8) & 255) * a + ((bg >> 8) & 255) * (255 - a)) / 255;
                uint32_t b = ((c & 255) * a + (bg & 255) * (255 - a)) / 255;
                out[x] = 0xFF000000u | r << 16 | g << 8 | b;
            }
        }
    }
}

static int has_ext(const char *p, const char *e)
{
    const char *d = strrchr(p, '.');
    return d && !strcasecmp(d, e);
}

/* ফেরত 0 = রাখা হয়েছে */
static int save_surface(const gfx_surface *im, const char *path)
{
    int r;
    if (has_ext(path, ".jpg") || has_ext(path, ".jpeg")) r = gfx_save_jpg(im, path, 92);
    else if (has_ext(path, ".bmp")) r = gfx_save_bmp(im, path);
    else r = gfx_save_png(im, path);
    sync();
    return r;
}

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
    int i, cur = 0, loaded = -1;              /* ধাপ ৩৬ট: জুম এখন বড় ছবির অংশে (zf) */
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
        if (i == nfiles && (i = insert_file(argv[1])) < 0) {   /* ফোল্ডারে না পেলে (নাম অন্যরকম); ৪১ত: তালিকায় ঢোকানো */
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

        if (ui.drop) {                                     /* ধাপ ৩৩ঞ: টেনে আনা ফোল্ডার বা ছবি */
            char **dl = NULL;
            int dn = ui_drop_files(&dl);
            if (dn > 0 && stat(dl[0], &st) == 0) {
                if (S_ISDIR(st.st_mode)) {
                    open_folder(dl[0]);
                    viewing = 0; sel = 0; cur = 0;
                } else {                                   /* শুরুর argc == 2-এর একই নিয়ম */
                    char dir[512], *sl;
                    snprintf(dir, sizeof(dir), "%s", dl[0]);
                    sl = strrchr(dir, '/');
                    if (sl == dir) dir[1] = '\0';
                    else if (sl) *sl = '\0';
                    else strcpy(dir, ".");
                    open_folder(dir);
                    for (i = 0; i < nfiles; i++)
                        if (!strcmp(base_name(files[i]), base_name(dl[0]))) break;
                    if (i == nfiles && (i = insert_file(dl[0])) < 0) { clear_files(); add_file(dl[0]); i = 0; }   /* ৪১ত */
                    cur = sel = i;
                    viewing = 1;
                }
                loaded = -1;
                scroll = 0;
            }
            ui_drop_free(dl, dn);
        }

        if (viewing && nfiles > 0) {
            /* ================= বড় ছবি — ধাপ ৩৬ট: জুম/টেনে দেখা আর সম্পাদনা ================= */
            static double zf;                    /* 0 = মাপমতো, নইলে গুণ (1 = ১০০%) */
            static int panx, pany, dragging, dmx, dmy, dpx, dpy;
            static int crop, cmode, cx0, cy0, cx1, cy1, cgx, cgy, cg0x, cg0y, cg1x, cg1y;
            int ah = H - TOP_H - INFO_H, pst, prev_cur = cur, ask_leave = 0;
            double sc = 1;
            int dw = 0, dh = 0, ox = 0, oy = 0;
            gfx_surface *show;
            if (loaded != cur) {                 /* ২৮চ-২: পেছনের থ্রেডে, আগে-পরেরটাসহ */
                pf_request(cur);
                loaded = cur;
                zf = 0; panx = pany = 0; crop = 0;
                if (ed_for != cur) ed_drop();
            }
            pst = pf_get(files[cur], &img);
            ui.tick_ms = pst == 1 ? 100 : 0;
            ui_ask_before_close(&ui, ed_dirty);  /* না-রাখা বদল থাকলে [X]-এ জিজ্ঞেস */
            gfx_clear(s, GFX_RGB(30, 30, 34));
            show = ed && ed_for == cur ? ed : img;
            if (pst == 1 && !show) {             /* খোলা হচ্ছে — থাম্বনেইল বড় করে */
                int tst;
                const gfx_surface *t = rozthumb_peek(files[cur], fsize[cur], fmtime[cur], &tst);
                if (t) {
                    int tw = W - 20, th = t->h * (W - 20) / t->w;
                    if (th > ah - 10) { th = ah - 10; tw = t->w * th / t->h; }
                    gfx_blit_scaled(s, (W - tw) / 2, TOP_H + (ah - th) / 2, tw, th, t);
                }
                snprintf(info, sizeof(info), " %s  opening...  (%d/%d)   <- -> next   Esc back   q quit ",
                         base_name(files[cur]), cur + 1, nfiles);
            } else if (show) {
                int atick = 0;
                gfx_surface *af = show == img ? anim_frame(cur, ui.now, &atick) : NULL;   /* অ্যানিমেটেড GIF */
                if (af && af->w == img->w && af->h == img->h) {
                    show = af;
                    ui.tick_ms = atick;
                }
                {   /* মাপমতো গুণ */
                    double fit = 1;
                    if (show->w > W - 20) fit = (double)(W - 20) / show->w;
                    if (show->h * fit > ah - 10) fit = (double)(ah - 10) / show->h;
                    if (fit <= 0) fit = 0.01;
                    sc = zf > 0 ? zf : fit;
                }
                /* চাকা: মাউসের নিচের বিন্দু একই জায়গায় রেখে জুম */
                if (ui.wheel && !crop) {
                    double nsc = ui.wheel < 0 ? sc * 1.25 : sc / 1.25, ix, iy;
                    int cdw = (int)(show->w * sc + 0.5), cdh = (int)(show->h * sc + 0.5), ndw, ndh;
                    int cox = (W - cdw) / 2 + panx, coy = TOP_H + (ah - cdh) / 2 + pany;
                    if (nsc < 0.02) nsc = 0.02;
                    if (nsc > 32) nsc = 32;
                    ix = (ui.mx - cox) / sc; iy = (ui.my - coy) / sc;
                    ndw = (int)(show->w * nsc + 0.5); ndh = (int)(show->h * nsc + 0.5);
                    panx = (int)(ui.mx - ix * nsc) - (W - ndw) / 2;
                    pany = (int)(ui.my - iy * nsc) - (TOP_H + (ah - ndh) / 2);
                    sc = zf = nsc;
                }
                dw = (int)(show->w * sc + 0.5); dh = (int)(show->h * sc + 0.5);
                if (dw <= W) panx = 0;           /* ছোট হলে মাঝখানে; বড় হলে কিনারা পেরিয়ে নয় */
                else { int lim = (dw - W) / 2 + 1; if (panx > lim) panx = lim; if (panx < -lim) panx = -lim; }
                if (dh <= ah) pany = 0;
                else { int lim = (dh - ah) / 2 + 1; if (pany > lim) pany = lim; if (pany < -lim) pany = -lim; }
                ox = (W - dw) / 2 + panx;
                oy = TOP_H + (ah - dh) / 2 + pany;
                /* টেনে দেখা (crop না চললে, ছবি জায়গার চেয়ে বড় হলে) */
                if (!crop && ui.pressed && ui.my >= TOP_H && ui.my < TOP_H + ah && (dw > W || dh > ah)) {
                    dragging = 1; dmx = ui.mx; dmy = ui.my; dpx = panx; dpy = pany;
                }
                if (dragging) {
                    if (ui.buttons & 1) { panx = dpx + ui.mx - dmx; pany = dpy + ui.my - dmy; ui.tick_ms = 0; }
                    else dragging = 0;
                    ox = (W - dw) / 2 + panx;
                    oy = TOP_H + (ah - dh) / 2 + pany;
                }
                draw_image(s, show, 0, TOP_H, W, ah, sc, ox, oy, GFX_RGB(30, 30, 34));
                /* Crop: ছবির স্থানাঙ্কে আয়তক্ষেত্র */
                if (crop) {
                    int sx0, sy0, sx1, sy1, hs = 7;
                    int mix = (int)((ui.mx - ox) / sc), miy = (int)((ui.my - oy) / sc);
                    if (ui.pressed && ui.my >= TOP_H && ui.my < TOP_H + ah) {
                        int px0 = ox + (int)(cx0 * sc), py0 = oy + (int)(cy0 * sc), px1 = ox + (int)(cx1 * sc), py1 = oy + (int)(cy1 * sc);
                        int nl = abs(ui.mx - px0) <= hs + 2, nr = abs(ui.mx - px1) <= hs + 2;
                        int nt = abs(ui.my - py0) <= hs + 2, nb = abs(ui.my - py1) <= hs + 2;
                        int inx = ui.mx > px0 && ui.mx < px1, iny = ui.my > py0 && ui.my < py1;
                        cg0x = cx0; cg0y = cy0; cg1x = cx1; cg1y = cy1; cgx = mix; cgy = miy;
                        if ((nl || nr || inx) && (nt || nb || iny) && (nl || nr || nt || nb))
                            cmode = (nl ? 1 : 0) | (nr ? 2 : 0) | (nt ? 4 : 0) | (nb ? 8 : 0);   /* কোণা/কিনারা */
                        else if (inx && iny) cmode = 16;                                          /* সরানো */
                        else { cmode = 32; cx0 = cx1 = mix; cy0 = cy1 = miy; }                    /* নতুন */
                    }
                    if (cmode && (ui.buttons & 1)) {
                        int dx = mix - cgx, dy = miy - cgy;
                        if (cmode == 32) { cx0 = cgx; cy0 = cgy; cx1 = mix; cy1 = miy; }
                        else if (cmode == 16) {
                            int w = cg1x - cg0x, h = cg1y - cg0y;
                            cx0 = cg0x + dx; cy0 = cg0y + dy;
                            if (cx0 < 0) cx0 = 0;
                            if (cy0 < 0) cy0 = 0;
                            if (cx0 + w > show->w) cx0 = show->w - w;
                            if (cy0 + h > show->h) cy0 = show->h - h;
                            cx1 = cx0 + w; cy1 = cy0 + h;
                        } else {
                            if (cmode & 1) cx0 = cg0x + dx;
                            if (cmode & 2) cx1 = cg1x + dx;
                            if (cmode & 4) cy0 = cg0y + dy;
                            if (cmode & 8) cy1 = cg1y + dy;
                        }
                    } else if (cmode) {
                        cmode = 0;
                    }
                    {   /* ক্রম ঠিক রাখা আর ছবির ভেতরে রাখা */
                        int t;
                        if (cx1 < cx0) { t = cx0; cx0 = cx1; cx1 = t; }
                        if (cy1 < cy0) { t = cy0; cy0 = cy1; cy1 = t; }
                        if (cx0 < 0) cx0 = 0;
                        if (cy0 < 0) cy0 = 0;
                        if (cx1 > show->w) cx1 = show->w;
                        if (cy1 > show->h) cy1 = show->h;
                    }
                    sx0 = ox + (int)(cx0 * sc); sy0 = oy + (int)(cy0 * sc);
                    sx1 = ox + (int)(cx1 * sc); sy1 = oy + (int)(cy1 * sc);
                    {   /* বাইরের অংশ আবছা */
                        int y, x, ya = oy > TOP_H ? oy : TOP_H, yb = oy + dh < TOP_H + ah ? oy + dh : TOP_H + ah;
                        int xa = ox > 0 ? ox : 0, xb = ox + dw < W ? ox + dw : W;
                        for (y = ya; y < yb; y++) {
                            uint32_t *row = s->px + (size_t)y * s->stride;
                            for (x = xa; x < xb; x++)
                                if (x < sx0 || x >= sx1 || y < sy0 || y >= sy1) row[x] = (row[x] >> 1) & 0x7F7F7F7Fu;
                        }
                    }
                    gfx_rect(s, sx0, sy0, sx1 - sx0, sy1 - sy0, GFX_WHITE);
                    gfx_rect(s, sx0 + (sx1 - sx0) / 3, sy0, 1, sy1 - sy0, GFX_RGB(200, 200, 200));
                    gfx_rect(s, sx0 + 2 * (sx1 - sx0) / 3, sy0, 1, sy1 - sy0, GFX_RGB(200, 200, 200));
                    gfx_rect(s, sx0, sy0 + (sy1 - sy0) / 3, sx1 - sx0, 1, GFX_RGB(200, 200, 200));
                    gfx_rect(s, sx0, sy0 + 2 * (sy1 - sy0) / 3, sx1 - sx0, 1, GFX_RGB(200, 200, 200));
                    {
                        int hx[4] = { sx0, sx1, sx0, sx1 }, hy[4] = { sy0, sy0, sy1, sy1 }, q;
                        for (q = 0; q < 4; q++) gfx_fill_rect(s, hx[q] - 4, hy[q] - 4, 9, 9, GFX_WHITE);
                    }
                    snprintf(info, sizeof(info), " Crop: %d x %d   drag the corners or the edges, drag inside to move, drag outside for a new one   Enter = crop   Esc = cancel ",
                             cx1 - cx0, cy1 - cy0);
                } else if (an_n > 1 && an_for == cur && show != ed)
                    snprintf(info, sizeof(info), " %s  %dx%d  %d%%  frame %d/%d  (%d/%d)   <- -> next   wheel zoom   Esc back   q quit ",
                             base_name(files[cur]), show->w, show->h, (int)(sc * 100 + 0.5), an_i + 1, an_n, cur + 1, nfiles);
                else
                    snprintf(info, sizeof(info), " %s%s  %dx%d  %d%%  (%d/%d)   wheel/+ - zoom, drag to look around   r l rotate  h v flip  c crop   Ctrl+Z undo   Ctrl+S save   Del = Trash ",
                             ed_dirty ? "* " : "", base_name(files[cur]), show->w, show->h, (int)(sc * 100 + 0.5), cur + 1, nfiles);
            } else {
                snprintf(info, sizeof(info), " %s: cannot read (%s)   Esc back   q quit ", base_name(files[cur]),
                         gfx_image_error() ? gfx_image_error() : "unknown format");
            }

            /* ---------- ওপরের সারি ---------- */
            {
                int x = 6, op = 0;               /* op: 1 rotL 2 rotR 3 flipH 4 flipV 5 crop 6 resize 7 undo 8 save 9 saveas 10 delete 11 apply 12 cancel */
#define TB(wid, lab, code) do { if (x + (wid) <= W - 6) { if (ui_do_button(&ui, x, 4, (wid), 26, (lab))) op = (code); } x += (wid) + 4; } while (0)
                /* ধাপ ৩৭ঠ: বোতামের বদলে আইকন (কাজ একই) — মাউস রাখলে নিচে নাম। শুধু Apply crop / Cancel বোতাম */
                const char *tip = NULL;
                int tipx = 0;
#define TI(glyph, label, code) do { if (x + 30 <= W - 6) { if (tb_icon(&ui, s, x, (glyph), (label), &tip, &tipx)) op = (code); } x += 32; } while (0)
                ui_panel(s, 0, 0, W, TOP_H, T->face, 1);
                if (tb_icon(&ui, s, x, UG_APPS, "Back to all pictures", &tip, &tipx)) { if (ed_dirty) ask_leave = 1; else viewing = 0; }
                x += 40;
                if (tb_icon(&ui, s, x, UG_ARROW_LEFT, "Previous picture", &tip, &tipx)) cur = (cur + nfiles - 1) % nfiles;
                x += 32;
                if (tb_icon(&ui, s, x, UG_ARROW_RIGHT, "Next picture", &tip, &tipx)) cur = (cur + 1) % nfiles;
                x += 44;
                if (crop) {
                    TB(100, "Apply crop", 11);
                    TB(70, "Cancel", 12);
                } else if (show) {
                    if (x + 30 <= W - 6 && tb_icon(&ui, s, x, UG_ZOOM_OUT, "Zoom out", &tip, &tipx)) { zf = sc / 1.25; if (zf < 0.02) zf = 0.02; }
                    x += 32;
                    if (x + 30 <= W - 6 && tb_icon(&ui, s, x, UG_ZOOM_IN, "Zoom in", &tip, &tipx)) { zf = sc * 1.25; if (zf > 32) zf = 32; }
                    x += 32;
                    if (x + 30 <= W - 6 && tb_icon(&ui, s, x, UG_FIT, "Fit to the window", &tip, &tipx)) { zf = 0; panx = pany = 0; }
                    x += 32;
                    if (x + 30 <= W - 6 && tb_icon(&ui, s, x, -100, "Actual size (100%)", &tip, &tipx)) zf = 1;
                    x += 44;
                    TI(UG_ROTATE_L, "Rotate left", 1);
                    TI(UG_ROTATE, "Rotate right", 2);
                    TI(UG_FLIP_H, "Flip horizontally", 3);
                    TI(UG_FLIP_V, "Flip vertically", 4);
                    TI(UG_CROP, "Crop", 5);
                    TI(UG_RESIZE, "Resize", 6);
                    TI(UG_UNDO, "Undo", 7);
                    x += 12;
                    TI(UG_SAVE, "Save", 8);
                    TI(UG_DOWNLOAD, "Save as...", 9);
                    TI(UG_DELETE, "Delete", 10);
                }
                if (tip) {                           /* নাম: টুলবারের ঠিক নিচে */
                    int tw = gfx_text_width(NULL, tip) + 16, tx = tipx;
                    if (tx + tw > W - 4) tx = W - 4 - tw;
                    if (tx < 4) tx = 4;
                    ug_fill_rrect(s, tx, TOP_H + 4, tw, 24, 6, ug_mix(T->face, T->text, 85));
                    gfx_text(s, NULL, tx + 8, TOP_H + 8, tip, T->face);
                }
#undef TI
#undef TB
                if (show && !crop) {                 /* ধাপ ৩৭ঙ: লেখা কপি — ছবির ওপরে ডান কোণে ভাসমান আইকন
                                                      * (ওপরের সারিতে জায়গা নেই; বোতাম নয়), মাউস রাখলে নাম */
                    int bx = W - 48, by = TOP_H + 10, hov = ui_hover(&ui, bx, by, 36, 36);
                    ug_shadow(s, bx, by, 36, 36, 18, 6, 50);
                    ug_fill_circle(s, bx + 18, by + 18, 18, ug_mix(T->face, T->text, hov || ocr_pid > 0 ? 25 : 8));
                    ug_glyph(s, UG_FILE_TEXT, bx + 8, by + 8, 20, T->text);
                    if (hov) {
                        const char *tip = "Copy the text in this picture";
                        int tw = gfx_text_width(NULL, tip) + 16, tx = bx - 8 - tw;
                        if (tx < 4) tx = 4;
                        ug_fill_rrect(s, tx, by + 6, tw, 24, 6, ug_mix(T->face, T->text, 85));
                        gfx_text(s, NULL, tx + 8, by + 10, tip, T->face);
                    }
                    if (ui_clicked(&ui, bx, by, 36, 36)) ocr_start(files[cur]);
                    by += 44;                        /* ধাপ ৩৭চ: মুখ বদল — Face Swap জানালায় এই ছবিটা */
                    hov = ui_hover(&ui, bx, by, 36, 36);
                    ug_shadow(s, bx, by, 36, 36, 18, 6, 50);
                    ug_fill_circle(s, bx + 18, by + 18, 18, ug_mix(T->face, T->text, hov ? 25 : 8));
                    ug_glyph(s, UG_REFRESH, bx + 8, by + 8, 20, T->text);
                    if (hov) {
                        const char *tip = "Swap a face in this picture (Face Swap)";
                        int tw = gfx_text_width(NULL, tip) + 16, tx = bx - 8 - tw;
                        if (tx < 4) tx = 4;
                        ug_fill_rrect(s, tx, by + 6, tw, 24, 6, ug_mix(T->face, T->text, 85));
                        gfx_text(s, NULL, tx + 8, by + 10, tip, T->face);
                    }
                    if (ui_clicked(&ui, bx, by, 36, 36)) {
                        if (access("/usr/bin/rozfaceswap", X_OK) != 0)
                            ui_msgbox("Images", "To swap faces, install Face Swap:\n\n    rozpkg install rozfaceswap\n\n"
                                      "(then it downloads its models once: rozfaceswap pull)", UI_MB_OK | UI_MB_INFO);
                        else {
                            const char *av[] = { "rozfaceswap", "--window", files[cur], NULL };
                            ui_launch(av, NULL);
                        }
                    }
                }
                ocr_poll();                          /* ধাপ ৩৭ঙ */
                if (ocr_msg[0] && (ocr_pid > 0 || gfx_ticks_ms() - ocr_msg_at < 6000)) {
                    snprintf(info, sizeof(info), "%s", ocr_msg);
                    if (ui.tick_ms == 0) ui.tick_ms = 300;          /* শেষ হলো কিনা / খবর সরানো */
                }
                ui_statusbar(s, 0, H - INFO_H, W, INFO_H, info);
                {   /* ওপরের সারিতে আগে পুরো পথ ছিল — এখন বোতামের জায়গা, তাই পথ জানালার শিরোনামে */
                    char t[300];
                    snprintf(t, sizeof(t), "%s - Images", files[cur]);
                    if (strcmp(t, img_title)) { gfx_set_title(t); snprintf(img_title, sizeof(img_title), "%s", t); }
                }

                /* কী */
                if (k && !op) {
                    if (crop) {
                        if (k == GFX_KEY_ENTER) op = 11;
                        else if (k == GFX_KEY_ESC) op = 12;
                        k = 0;
                    } else if (k == 26) op = 7;                      /* Ctrl+Z */
                    else if (k == 19) op = 8;                        /* Ctrl+S */
                    else if (k == 'r') op = 2;
                    else if (k == 'l') op = 1;
                    else if (k == 'h') op = 3;
                    else if (k == 'v') op = 4;
                    else if (k == 'c') op = 5;
                    else if (k == GFX_KEY_DELETE) op = 10;
                }
                if (op && show && (op <= 6 || op >= 11)) {
                    gfx_surface *res = NULL;
                    switch (op) {
                    case 1: res = rotate90(show, 0); break;
                    case 2: res = rotate90(show, 1); break;
                    case 3: res = flipped(show, 1); break;
                    case 4: res = flipped(show, 0); break;
                    case 5:
                        crop = 1; cmode = 0;
                        cx0 = show->w / 10; cy0 = show->h / 10; cx1 = show->w - cx0; cy1 = show->h - cy0;
                        break;
                    case 6: {
                        char b[40], *xp;
                        int nw = 0, nh = 0;
                        snprintf(b, sizeof(b), "%d", show->w);
                        if (!ui_inputbox("Resize", "New width in pixels (the height follows),\nor WIDTHxHEIGHT, or a percent like 50%:", b, sizeof(b))) break;
                        if (strchr(b, '%')) { int pc = atoi(b); nw = show->w * pc / 100; nh = show->h * pc / 100; }
                        else if ((xp = strchr(b, 'x')) || (xp = strchr(b, 'X'))) { nw = atoi(b); nh = atoi(xp + 1); }
                        else { nw = atoi(b); nh = nw > 0 ? (int)((long)show->h * nw / show->w) : 0; }
                        if (nw < 1 || nh < 1 || nw > 16384 || nh > 16384) { snprintf(msg, sizeof(msg), "Resize: not a size"); ui_msgbox("Resize", "That is not a size (1 to 16384 pixels).", UI_MB_OK | UI_MB_WARN); break; }
                        res = resampled(show, nw, nh);
                        break;
                    }
                    case 11:
                        res = cx1 - cx0 >= 1 && cy1 - cy0 >= 1 ? cropped(show, cx0, cy0, cx1 - cx0, cy1 - cy0) : NULL;
                        crop = 0;
                        break;
                    case 12: crop = 0; break;
                    }
                    if (res) { ed_commit(res, show, cur); zf = 0; panx = pany = 0; }
                    else if (op <= 4 || op == 6) { if (op != 6) ui_msgbox("Images", "Not enough memory for this.", UI_MB_OK | UI_MB_WARN); }
                } else if (op == 7) {                                /* Undo */
                    if (undo_n > 0) {
                        if (ed) gfx_surface_free(ed);
                        ed = undo_st[--undo_n];
                        ed_dirty = undo_n > 0;
                        ed_gen++;
                        zf = 0; panx = pany = 0;
                    }
                } else if ((op == 8 || op == 9) && show) {           /* Save / Save as */
                    char path[512];
                    int ok = 1;
                    snprintf(path, sizeof(path), "%s", files[cur]);
                    if (op == 8 && !(has_ext(path, ".png") || has_ext(path, ".jpg") || has_ext(path, ".jpeg") || has_ext(path, ".bmp"))) op = 9;
                    if (op == 8) {
                        char q[400];
                        snprintf(q, sizeof(q), "Save the changes into \"%s\"?\nThe original picture is replaced.", base_name(path));
                        ok = ui_msgbox("Save", q, UI_MB_YESNO | UI_MB_QUESTION) == UI_YES;
                    } else {
                        char *dot = strrchr(path, '.'), *sl = strrchr(path, '/');
                        if (dot && (!sl || dot > sl)) snprintf(dot, sizeof(path) - (size_t)(dot - path), "-edited.png");
                        ok = ui_filedlg("Save picture as (.png .jpg .bmp)", path, sizeof(path), 1);
                    }
                    if (ok) {
                        if (save_surface(show, path) != 0) ui_msgbox("Save", "Could not save the picture.", UI_MB_OK | UI_MB_ERROR);
                        else {
                            int kk;
                            pthread_mutex_lock(&pf_mu);           /* পুরোনো ছবি cache-এ না থাকুক */
                            kk = pf_find(path);
                            if (kk >= 0 && pf[kk].state != 1) pf_drop(kk);
                            pthread_mutex_unlock(&pf_mu);
                            ed_dirty = 0;
                            undo_clear();
                            snprintf(msg, sizeof(msg), "Saved %s", base_name(path));
                            if (op == 9 && folder_mode()) {       /* নতুন ফাইল তালিকায় — সেটাই দেখানো */
                                char keep[256];
                                snprintf(keep, sizeof(keep), "%s", base_name(path));
                                ed_drop();
                                open_folder(folder);
                                for (kk = 0; kk < nfiles; kk++) if (!strcmp(base_name(files[kk]), keep)) { cur = sel = kk; break; }
                                loaded = -1;
                            } else {
                                struct stat st2;
                                if (stat(files[cur], &st2) == 0) { fsize[cur] = (long)st2.st_size; fmtime[cur] = (long)st2.st_mtime; }
                            }
                        }
                    }
                } else if (op == 10) {                               /* Delete → Trash */
                    char q[400];
                    snprintf(q, sizeof(q), "Move \"%s\" to the Trash?\n(You can restore it from Files > Trash.)", base_name(files[cur]));
                    if (ui_msgbox("Delete", q, UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) {
                        if (ui_trash_put(files[cur]) != 0) {
                            snprintf(q, sizeof(q), "\"%s\" cannot go to the Trash\n(%s).\n\nDelete it for ever instead?", base_name(files[cur]),
                                     errno == EXDEV ? "it is on another drive" : strerror(errno));
                            if (ui_msgbox("Delete", q, UI_MB_YESNO | UI_MB_WARN) != UI_YES || unlink(files[cur]) != 0) goto no_delete;
                        }
                        ed_drop();
                        anim_drop();
                        {
                            int kk, was = cur;
                            pthread_mutex_lock(&pf_mu);
                            kk = pf_find(files[cur]);
                            if (kk >= 0 && pf[kk].state != 1) pf_drop(kk);
                            pthread_mutex_unlock(&pf_mu);
                            free(files[cur]);
                            for (kk = cur; kk + 1 < nfiles; kk++) { files[kk] = files[kk + 1]; fsize[kk] = fsize[kk + 1]; fmtime[kk] = fmtime[kk + 1]; }
                            nfiles--;
                            if (nfiles == 0) { viewing = 0; cur = sel = 0; }
                            else cur = sel = was < nfiles ? was : nfiles - 1;
                            loaded = -1;
                            snprintf(msg, sizeof(msg), "Moved to the Trash");
                        }
                    }
                no_delete:;
                }
            }
            if (k == 'q') { if (ed_dirty) ask_leave = 2; else ui_quit(&ui); }
            else if (k == GFX_KEY_ESC || k == GFX_KEY_BACKSPACE) { if (ed_dirty) ask_leave = 1; else viewing = 0; }
            else if (nfiles > 0 && (k == GFX_KEY_RIGHT || k == ' ' || k == GFX_KEY_PAGE_DOWN)) cur = (cur + 1) % nfiles;
            else if (nfiles > 0 && (k == GFX_KEY_LEFT || k == GFX_KEY_PAGE_UP)) cur = (cur + nfiles - 1) % nfiles;
            else if (k == '+' || k == '=') { zf = sc * 1.25; if (zf > 32) zf = 32; }
            else if (k == '-') { zf = sc / 1.25; if (zf < 0.02) zf = 0.02; }
            else if (k == '0') { zf = 0; panx = pany = 0; }
            else if (k == '1') zf = 1;
            if (ui.closing) ask_leave = 2;       /* [X] — শুধু না-রাখা বদল থাকলে আসে */
            /* না-রাখা বদল: অন্য ছবি / ফেরা / বন্ধ — আগে জিজ্ঞেস */
            if (ed_dirty && (cur != prev_cur || ask_leave)) {
                static const char *const lab[] = { "Save", "Don't save", "Cancel" };
                char q[300];
                int r;
                snprintf(q, sizeof(q), "\"%s\" has changes that are not saved.", base_name(files[prev_cur]));
                r = ui_msgbox_ex("Images", q, UI_MB_YESNOCANCEL | UI_MB_WARN, lab);
                if (r == UI_YES) {
                    const gfx_surface *sv = ed;
                    char path[512];
                    snprintf(path, sizeof(path), "%s", files[prev_cur]);
                    if (!(has_ext(path, ".png") || has_ext(path, ".jpg") || has_ext(path, ".jpeg") || has_ext(path, ".bmp"))) {
                        char *dot = strrchr(path, '.');
                        if (dot) snprintf(dot, sizeof(path) - (size_t)(dot - path), ".png");
                        if (!ui_filedlg("Save picture as (.png .jpg .bmp)", path, sizeof(path), 1)) r = UI_CANCEL;
                    }
                    if (r == UI_YES && sv && save_surface(sv, path) != 0) { ui_msgbox("Save", "Could not save the picture.", UI_MB_OK | UI_MB_ERROR); r = UI_CANCEL; }
                    if (r == UI_YES) {
                        int kk;
                        pthread_mutex_lock(&pf_mu);
                        kk = pf_find(path);
                        if (kk >= 0 && pf[kk].state != 1) pf_drop(kk);
                        pthread_mutex_unlock(&pf_mu);
                    }
                }
                if (r == UI_CANCEL) { cur = prev_cur; ask_leave = 0; }
                else {
                    ed_drop();
                    if (ask_leave == 1) viewing = 0;
                    else if (ask_leave == 2) ui_quit(&ui);
                    if (folder_mode()) {                 /* নতুন নামে রাখলে তালিকায় আসুক */
                        char keep[256];
                        int kk;
                        snprintf(keep, sizeof(keep), "%s", base_name(files[cur]));
                        open_folder(folder);
                        for (kk = 0; kk < nfiles; kk++) if (!strcmp(base_name(files[kk]), keep)) { cur = sel = kk; break; }
                        loaded = -1;
                    }
                }
            } else if (ui.closing) {
                ui_quit(&ui);
            }
            /* ধাপ ৪১ঠ: Next/Previous ছবি আঁকার পরে cur বদলায় — আগে পরের ঘটনা (মাউস নাড়ানো) না আসা পর্যন্ত পর্দা
             * পুরোনো ছবিতেই থাকত (ছবি খোলা থাকলে জানালা অপেক্ষা করে); এখন সাথে সাথে আরেকটা ফ্রেম */
            if (cur != prev_cur || loaded != cur) ui_redraw(&ui);
            if (!viewing) { sel = cur; want_sel_visible = 1; anim_drop(); ed_drop(); gfx_set_title("Images"); img_title[0] = 0; }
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
            {                                    /* ২৮চ-১: দেখা সারিগুলো আগে */
                int r0 = scroll / CELL_H, r1 = (scroll + gh) / CELL_H;
                pending = load_next_thumb(r0 * cols, (r1 + 1) * cols - 1);
            }
            /* ধাপ ২৮গ: helper (Paste/Rename/Delete) শেষ → আবার পড়া; ২৮চ-২: থ্রেডের কাজ চললে ১০০ ms পরপর আঁকা */
            ui.tick_ms = helper_pid > 0 ? 300 : pending ? 100 : 0;
            if (helper_done()) {
                char was[256];
                snprintf(was, sizeof(was), "%s", keep_name);
                sel = reread(sel);
                snprintf(keep_name, sizeof(keep_name), "%s", was);
                want_sel_visible = 1;
                snprintf(msg, sizeof(msg), "%d pictures", nfiles);
            }
            /* ধাপ ২৮চ-৩: ইউজার কিছু করলে পেছনের থ্রেড থামে; কিছুই না বদলালে (শুধু অপেক্ষার tick,
             * নতুন থাম্বনেইল আসেনি) আঁকা আর পর্দায় পাঠানো বাদ — লোডের সময় ল্যাগ কমে */
            {
                static unsigned last_gen;
                static int lmx = -1, lmy = -1;
                unsigned gen = rozthumb_generation();
                int input = k || ui.pressed || ui.released || ui.rpressed || ui.wheel || ui.resized ||
                            ui.mx != lmx || ui.my != lmy;
                lmx = ui.mx;
                lmy = ui.my;
                if (input) rozthumb_busy();
                if (!input && gen == last_gen && helper_pid <= 0 && pending) { ui.skip_present = 1; continue; }
                last_gen = gen;
            }
            /* ধাপ ২৮গ: শর্টকাট */
            if (k == 24 || k == 3) { do_cmd(k == 24 ? M_CUT : M_COPY, sel); k = 0; }   /* Ctrl+X / Ctrl+C */
            else if (k == 22) { do_cmd(M_PASTE, sel); k = 0; }                         /* Ctrl+V */
            else if (k == GFX_KEY_F2) { do_cmd(marked_count() > 1 ? M_RENALL : M_RENAME, sel); k = 0; }   /* ২৮গ-২ */
            else if (k == GFX_KEY_DELETE) { do_cmd(M_DELETE, sel); k = 0; }
            else if (k == GFX_KEY_F5) { sel = reread(sel); k = 0; }
            /* কী */
            if (k == 1 && nfiles) { memset(mk, 1, (size_t)nfiles); k = 0; }            /* ২৮গ-২: Ctrl+A */
            if (k == GFX_KEY_ESC && marked_count() > 1) { mark_only(sel); k = 0; }      /* ২৮গ-২: আগে বাছাই মোছা */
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
                    k == GFX_KEY_HOME || k == GFX_KEY_END) {
                    want_sel_visible = 1;
                    if ((ui.mods & GFX_MOD_SHIFT) && anchor >= 0 && anchor < nfiles) {   /* ২৮গ-২: Shift+তীর */
                        int a0 = anchor < sel ? anchor : sel, a1 = anchor < sel ? sel : anchor, q2;
                        memset(mk, 0, sizeof(mk));
                        for (q2 = a0; q2 <= a1; q2++) mk[q2] = 1;
                    } else { mark_only(sel); anchor = sel; }
                }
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
                if (mk[i] || (i == sel && !marked_count())) gfx_fill_rect(s, cx + 2, cy + 2, CELL_W - 4, CELL_H - 4, T->select);
                else if (ui_hover(&ui, cx, cy, CELL_W, CELL_H) && ui.my >= gy && ui.my < gy + gh)
                    gfx_fill_rect(s, cx + 2, cy + 2, CELL_W - 4, CELL_H - 4, T->face_hover);
                ui_sunken(s, cx + (CELL_W - THUMB_W) / 2 - 3, cy + 6, THUMB_W + 6, THUMB_H + 6, GFX_RGB(20, 20, 24));
                const gfx_surface *t;
                int tst;
                t = rozthumb_peek(files[i], fsize[i], fmtime[i], &tst);   /* ধাপ ২৮চ-১ */
                if (t) {
                    gfx_blit(s, cx + (CELL_W - t->w) / 2, cy + 9 + (THUMB_H - t->h) / 2, t, 0, 0, -1, -1);
                } else {
                    ui_label_center(s, cx, cy + 9, CELL_W, THUMB_H, tst == ROZTHUMB_BAD ? "(cannot read)" : "loading...",
                                    T->text_dim);
                }
                short_name(name, sizeof(name), base_name(files[i]), (CELL_W - 8) / 8);
                ui_label_center(s, cx, cy + THUMB_H + 14, CELL_W, 16, name, T->text);
                if (i == sel && marked_count() > 1) gfx_rect(s, cx + 2, cy + 2, CELL_W - 5, CELL_H - 5, GFX_WHITE);
                /* ধাপ ২৮গ-২: ক্লিক = বাছাই, ডাবল-ক্লিক = খোলা, Ctrl/Shift = একাধিক */
                if (ui.my >= gy && ui.my < gy + gh && ui_clicked(&ui, cx, cy, CELL_W, CELL_H)) {
                    if (ui.mods & GFX_MOD_CTRL) {
                        if (!marked_count() && sel >= 0 && sel < nfiles) mk[sel] = 1;
                        mk[i] = !mk[i];
                        sel = anchor = i;
                    } else if ((ui.mods & GFX_MOD_SHIFT) && anchor >= 0 && anchor < nfiles) {
                        int a0 = anchor < i ? anchor : i, a1 = anchor < i ? i : anchor, q2;
                        memset(mk, 0, sizeof(mk));
                        for (q2 = a0; q2 <= a1; q2++) mk[q2] = 1;
                        sel = i;
                    } else {
                        if (!(ui.dclick && mk[i])) mark_only(i);
                        sel = anchor = i;
                        if (ui.dclick) { cur = i; viewing = 1; }
                    }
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
                    struct ui_menuitem m[10];
                    int n = 0;
                    if (!mk[hit]) mark_only(hit);       /* ২৮গ-২: বাছাইয়ের বাইরে = শুধু এটা */
                    sel = hit;
                    m[n].label = "Open"; m[n].shortcut = "Enter"; m[n++].id = M_OPEN;
                    m[n].label = "-"; m[n].shortcut = NULL; m[n++].id = 0;
                    m[n].label = "Cut"; m[n].shortcut = "Ctrl+X"; m[n++].id = M_CUT;
                    m[n].label = "Copy"; m[n].shortcut = "Ctrl+C"; m[n++].id = M_COPY;
                    m[n].label = "Paste"; m[n].shortcut = "Ctrl+V"; m[n++].id = folder_mode() && clip_has() ? M_PASTE : -1;
                    m[n].label = "-"; m[n].shortcut = NULL; m[n++].id = 0;
                    m[n].label = "Rename..."; m[n].shortcut = "F2"; m[n++].id = marked_count() > 1 ? -1 : M_RENAME;
                    m[n].label = "Rename all..."; m[n].shortcut = NULL; m[n++].id = folder_mode() ? M_RENALL : -1;
                    m[n].label = "Move to Trash..."; m[n].shortcut = "Del"; m[n++].id = M_DELETE;
                    a = ui_popup_menu(m, n, ui.mx, ui.my);
                } else {
                    struct ui_menuitem m[5];
                    m[0].label = "Paste"; m[0].shortcut = "Ctrl+V"; m[0].id = folder_mode() && clip_has() ? M_PASTE : -1;
                    m[1].label = "Select all"; m[1].shortcut = "Ctrl+A"; m[1].id = nfiles ? M_SELALL : -1;   /* ২৮গ-২ */
                    m[2].label = "Rename all..."; m[2].shortcut = NULL; m[2].id = folder_mode() && nfiles ? M_RENALL : -1;
                    m[3].label = "-"; m[3].shortcut = NULL; m[3].id = 0;
                    m[4].label = "Refresh"; m[4].shortcut = "F5"; m[4].id = M_REFRESH;
                    memset(mk, 0, sizeof(mk));
                    a = ui_popup_menu(m, 5, ui.mx, ui.my);
                }
                if (a == M_OPEN) { cur = sel; viewing = 1; ui_redraw(&ui); }
                else if (a == M_REFRESH) sel = reread(sel);
                else if (a == M_SELALL) memset(mk, 1, (size_t)nfiles);
                else if (a > 0) do_cmd(a, sel);
                ui_redraw(&ui);
            }
            {
                int page = gh, maxpos = total - gh > 0 ? total - gh : 0, pos = scroll;
                if (ui_do_vscroll(&ui, W - 16, gy, 16, gh, &pos, total > gh ? total : gh, page)) scroll = pos;
                (void)maxpos;
            }

            ui_panel(s, 0, 0, W, TOP_H, T->face, 1);
            int fclick;
            {   /* ধাপ ৩৭ঠ: "Folder..." বোতামের বদলে আইকন (কাজ একই) */
                const char *ftip = NULL;
                int ftx = 0;
                fclick = tb_icon(&ui, s, 6, UG_FOLDER_OPEN, "Open a folder of pictures...", &ftip, &ftx);
                if (ftip) {
                    int tw = gfx_text_width(NULL, ftip) + 16;
                    ug_fill_rrect(s, 6, TOP_H + 4, tw, 24, 6, ug_mix(T->face, T->text, 85));
                    gfx_text(s, NULL, 14, TOP_H + 8, ftip, T->face);
                }
            }
            if (fclick) {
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
                for (i = 0; i < nfiles; i++) {
                    int tst;
                    rozthumb_peek(files[i], fsize[i], fmtime[i], &tst);
                    if (tst != ROZTHUMB_NONE) done++;
                }
                if (msg[0] && !ui.pressed) snprintf(info, sizeof(info), " %s", msg);   /* ধাপ ২৮গ */
                else if (marked_count() > 1)                                           /* ধাপ ২৮গ-২ */
                    snprintf(info, sizeof(info), " %d pictures   %d selected   Ctrl+C / Ctrl+X / Del, right-click: Rename all",
                             nfiles, marked_count());
                else if (done < nfiles)
                    snprintf(info, sizeof(info), " %d pictures   loading %d/%d ...", nfiles, done, nfiles);
                else
                    snprintf(info, sizeof(info), " %d pictures   double-click or Enter: open   arrows: choose   Ctrl/Shift+click: more   right-click: menu"
                             "   Esc / q: quit", nfiles);
                if (ui.pressed) msg[0] = 0;
            }
            ui_statusbar(s, 0, H - INFO_H, W, INFO_H, info);
        }
    }
    {                                            /* ২৮চ-২: prefetch-এর ছবি (img এদেরই একটা) */
        int k;
        pthread_mutex_lock(&pf_mu);
        for (k = 0; k < PF_N; k++) if (pf[k].state != 1) pf_drop(k);
        pthread_mutex_unlock(&pf_mu);
    }
    clear_files();
    gfx_quit();
    return 0;
}
