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
 *   শূন্য না হলে সেখান থেকে) — বাছাই করা একাধিক থাকলে সেগুলো, নইলে ফোল্ডারের সব ছবি। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <pthread.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozthumb.h>

#define MAX_FILES 512
#define CELL_W    150
#define CELL_H    136
#define THUMB_W   128
#define THUMB_H   100
#define TOP_H     34
#define INFO_H    28

static char *files[MAX_FILES];
/* ধাপ ২৮চ-১: থাম্বনেইল এখন librozthumb-এ (RAM + ডিস্ক-ক্যাশ + EXIF) — এখানে শুধু চাবি:
 * মাপ আর বদলের সময় (ফোল্ডার আবার পড়লেও যেগুলো বদলায়নি সেগুলো সাথে সাথে দেখায়) */
static long fsize[MAX_FILES], fmtime[MAX_FILES];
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

static void clip_write(int cut, const char *path)
{
    FILE *f = fopen(CLIP_FILE, "w");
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
            snprintf(q, sizeof(q), "Delete %d pictures?\n\nThey are removed from the disk (there is no recycle bin).", n);
            if (ui_msgbox("Delete", q, UI_MB_YESNO | UI_MB_WARN) != UI_YES) break;
            for (i = 0; i < nfiles; i++) if (mk[i] && unlink(files[i]) == 0) done++;
            sync();
            reread(sel);
            memset(mk, 0, sizeof(mk));
            snprintf(msg, sizeof(msg), done == n ? "Deleted %d pictures" : "Deleted %d pictures - some could not be deleted", done);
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
/* অ্যানিমেটেড GIF: দেখা ছবিটা .gif আর একাধিক ফ্রেম হলে সব ফ্রেম মেমোরিতে রেখে পালা করে দেখানো */
static int an_for = -1, an_n, an_i;
static gfx_surface **an_fr;
static int *an_dl;
static long an_next;

static int name_is_gif(const char *p)
{
    size_t n = strlen(p);
    return n > 4 && (strcmp(p + n - 4, ".gif") == 0 || strcmp(p + n - 4, ".GIF") == 0);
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
        if (name_is_gif(files[cur]) && fsize[cur] < 64L * 1024 * 1024) {
            an_n = gfx_load_gif_anim(files[cur], &an_fr, &an_dl);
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
                    if (i == nfiles) { clear_files(); add_file(dl[0]); i = 0; }
                    cur = sel = i;
                    viewing = 1;
                }
                loaded = -1;
                scroll = 0;
            }
            ui_drop_free(dl, dn);
        }

        if (viewing && nfiles > 0) {
            /* ================= বড় ছবি (আগের ভিউয়ার) ================= */
            int dw, dh, pct, ah = H - TOP_H - INFO_H, pst;
            if (loaded != cur) {                 /* ২৮চ-২: পেছনের থ্রেডে, আগে-পরেরটাসহ */
                pf_request(cur);
                loaded = cur;
                zoom = 0;
            }
            pst = pf_get(files[cur], &img);
            ui.tick_ms = pst == 1 ? 100 : 0;
            gfx_clear(s, GFX_RGB(30, 30, 34));
            if (pst == 1) {                      /* খোলা হচ্ছে — থাম্বনেইল বড় করে */
                int tst;
                const gfx_surface *t = rozthumb_peek(files[cur], fsize[cur], fmtime[cur], &tst);
                if (t) {
                    int tw = W - 20, th = t->h * (W - 20) / t->w;
                    if (th > ah - 10) { th = ah - 10; tw = t->w * th / t->h; }
                    gfx_blit_scaled(s, (W - tw) / 2, TOP_H + (ah - th) / 2, tw, th, t);
                }
                snprintf(info, sizeof(info), " %s  opening...  (%d/%d)   <- -> next   Esc back   q quit ",
                         base_name(files[cur]), cur + 1, nfiles);
            } else if (img) {
                int atick = 0;
                gfx_surface *af = anim_frame(cur, ui.now, &atick);     /* অ্যানিমেটেড GIF */
                if (af && af->w == img->w && af->h == img->h) {
                    img = af;
                    ui.tick_ms = atick;
                }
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
                if (an_n > 1 && an_for == cur)
                    snprintf(info, sizeof(info), " %s  %dx%d  %d%%  frame %d/%d  (%d/%d)   <- -> next   + - 0 zoom   Esc back   q quit ",
                             base_name(files[cur]), img->w, img->h, pct, an_i + 1, an_n, cur + 1, nfiles);
                else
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
            if (!viewing) { sel = cur; want_sel_visible = 1; anim_drop(); }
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
                    m[n].label = "Delete..."; m[n].shortcut = "Del"; m[n++].id = M_DELETE;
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
