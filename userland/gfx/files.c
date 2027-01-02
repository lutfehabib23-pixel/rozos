/* rozOS — Files: ফাইল ম্যানেজার (ধাপ ১৪খ)
 *
 *   files [ফোল্ডার]
 *
 * ফোল্ডার ঘোরা (ডাবল-ক্লিক / Enter, Backspace = ওপরে), বাঁ পাশে জায়গার তালিকা (Home, /,
 * Programs ...), ওপরে ঠিকানা লেখার ঘর। ডাবল-ক্লিকে খোলা: ফোল্ডার → ভেতরে, .c/.h/লেখা →
 * Code, ছবি → Images, প্রোগ্রাম → টার্মিনাল-উইন্ডোতে চালানো।
 * নতুন ফোল্ডার/ফাইল, নাম বদল (F2), মোছা (Delete — আগে জিজ্ঞেস করে), কপি/কাট/পেস্ট
 * (Ctrl+C/X/V — ফোল্ডারও, ভেতরের সবসহ), F5 আবার পড়া, "Terminal here"।
 * আইকনে ছবি দেওয়া যায়: /usr/share/icons/folder.png, file.png, c-file.png, image-file.png,
 * program.png (help icons)।
 * ধাপ ১৯ছ: ডান-ক্লিক মেনু (Open, Copy, Cut, Paste, Rename, Delete, Lock/Unlock, Hide/Unhide,
 * Properties)। লক করা ফোল্ডার (NAME.rozlock) তালার আইকনে "NAME" নামে দেখায়; খুললে secret
 * চায় (lockdlg), মোছা/নাম বদল/কাট যায় না। লুকানো = ফোল্ডারের .hidden তালিকা (নাম বদলায় না)।
 * ধাপ ২৮খ: দুই ভিউ — List (Name, Date modified, Size, Type; কলামের মাথায় ক্লিক = সাজানো,
 * আবার ক্লিক = উল্টো ক্রম) আর Thumbnails (ছবির ছোট ছবি, বাকিগুলোর বড় আইকন); বাঁ প্যানেল
 * টেনে চওড়া/সরু। পছন্দ মনে থাকে: $HOME/.rozfiles.conf
 * ধাপ ৩৬ট: Delete = Trash-এ সরানো (Shift+Delete = চিরতরে); বাঁয়ে "Trash", `files --trash`।
 * Trash-এর ভেতরে: Restore (আগের জায়গায়), Delete (চিরতরে), Empty Trash। অন্য ড্রাইভের জিনিস
 * (USB) Trash-এ যায় না — তখন জিজ্ঞেস করে সরাসরি মোছে।
 * ধাপ ৩৮জ: Windows 11-এর মতো চেহারা — ওপরে ← → ↑ ⟳, breadcrumb ঠিকানা (অংশে ক্লিক = সেখানে, ফাঁকায় ক্লিক =
 * লেখা), ডানে খোঁজা (লিখলে এই ফোল্ডারের নাম ছাঁকা, Enter = অর্থ দিয়ে খোঁজা); কমান্ড বার (New ▾, Cut, Copy,
 * Paste, Rename, Delete, Sort ▾, View ▾, … = আগের মেনুর সব); বাঁয়ে Home, পিন করা ফোল্ডার (Desktop,
 * Downloads, Documents, Pictures, Music, Videos + নিজের পিন — $HOME/.rozfiles-pins), Trash, This PC (Root /,
 * Programs … আর ডিস্কগুলো), Network; View: Large / Medium / Small icons, Details; ডান-ক্লিকে "Pin to Quick
 * access" আর "Send to Desktop (shortcut)" (~/Desktop/NAME.app, target: — rozwm খোলে)। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/statvfs.h>                         /* ধাপ ৩৮ট: This PC — ডিস্কের খালি জায়গা */
#include <rozgfx.h>
#include <rozui.h>
#include <rozglyph.h>                           /* ধাপ ৩৭ঘ */
#include <rozthumb.h>                           /* ধাপ ২৮চ-১ */
#include <rozos.h>                              /* ধাপ ২৪গ: rozos_mounts */
#include <rozlock.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <pthread.h>                             /* ধাপ ৪১ঠ: কপির কাজ আলাদা থ্রেডে */
#include <utime.h>

#include "files_phone.h"                        /* ধাপ ৪১ম: ফোন */
#include <rozauth.h>                         /* ধাপ ৪২দ: Eject root সার্ভিসে */
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

#define MAXENT   8192                            /* ধাপ ৪১ম: ফোনের Camera ফোল্ডারে হাজার হাজার ছবি (আগে 2048) */
#define ROW_H    22
#define TOOL_H   40                             /* ধাপ ৩৮জ: ← → ↑ ⟳, breadcrumb, খোঁজা */
#define ADDR_H   42                             /* ধাপ ৩৮জ: কমান্ড বার (আগে ঠিকানার সারি) */
#define PLACES_W 200
#define STATUS_H 26
#define NAV_ROW  28                             /* ধাপ ৩৮জ: বাঁ প্যানেলের এক সারি */
#define TAB_H    36                             /* ধাপ ৩৮ঝ: ট্যাবের সারি (সবার ওপরে) */
#define DET_W    280                            /* ধাপ ৩৮ঝ: ডানের Details প্যানেল */

struct ent {
    char *name;
    int isdir;
    long size;
    unsigned mode;
    char kind;                  /* ui_icon চিহ্ন */
    const char *image;          /* /usr/share/icons/<image> */
    const char *type;
    int locked;                 /* ধাপ ১৯ছ: NAME.rozlock */
    int hidden;                 /* .hidden তালিকায় (Hidden files চালু থাকলে দেখায়, ঝাপসা) */
    char *disp;                 /* দেখানো নাম (লক করা: ".rozlock" ছাড়া) */
    long mtime;                 /* ধাপ ২৮খ: শেষ বদল (UNIX সময়) */
    long long dsize;            /* ধাপ ৩৮ঘ: ফোল্ডারের মোট মাপ (ভেতরের সব ফাইল); -1 = এখনো গোনা হয়নি */
    char *loc;                  /* ধাপ ৩৮ঝ: Home/Gallery-তে কোন ফোল্ডারে (name তখন পুরো পথ) */
    long long dtot, dfree;      /* ধাপ ৩৮ট: This PC — ডিস্কের মোট আর খালি (বাইট, statvfs) */
    unsigned ph;                /* ধাপ ৪১ম: ফোনের তালিকায় নম্বর (struct phe-র id) */
};

/* ধাপ ২৮খ: ভিউ, সাজানো, বাঁ প্যানেলের চওড়া — $HOME/.rozfiles.conf-এ থাকে */
enum { SORT_NAME, SORT_DATE, SORT_SIZE, SORT_TYPE };
static int view_thumbs, sort_col = SORT_NAME, sort_desc, places_w = PLACES_W;
/* ধাপ ৩৮ঝ: page 0 = আসল ফোল্ডার, 1 = Home পাতা (Quick access + Recent/Favorites — সবসময় Details),
 * 2 = Gallery (ছবিগুলো — সবসময় আইকনের ছক)। GRID = এখন ছক আঁকা হবে কিনা (view_thumbs = ইউজারের পছন্দ) */
static int page;
/* ধাপ ৩৮ট: page 3 = This PC (ডিস্কগুলো — Windows-এর মতো বার আর "X free of Y") */
/* ধাপ ৪১ম: page 4 = ফোন; cwd তখন "::phone/1:/DCIM" (files_phone.h) */
static char cwd[512];
static const char *ph_label(const char *loc)     /* ফোনের জায়গার নাম: ফোল্ডার, storage বা ফোন নিজে */
{
    static char b[200];
    const char *p = ph_sub(loc), *sl = strrchr(p, '/');
    pthread_mutex_lock(&ph_mx);
    if (sl) snprintf(b, sizeof(b), "%s", sl + 1);
    else if (p[0] > '0' && p[0] - '1' < ph_nst && ph_nst > 1) snprintf(b, sizeof(b), "%s", ph_st[p[0] - '1'].name);
    else snprintf(b, sizeof(b), "%s", ph_name);
    pthread_mutex_unlock(&ph_mx);
    return b;
}
static const char *page_label(void) { return page == 1 ? "Home" : page == 2 ? "Gallery" : page == 4 ? ph_label(cwd) : "This PC"; }
static const char *page_loc(void) { return page == 1 ? "::home" : page == 2 ? "::gallery" : page == 4 ? cwd : "::pc"; }
/* ধাপ ৩৮ঞ: Details-এর কলামের চওড়া (Name, Date, Size, Type/Location) — টেনে বদল, মনে রাখা;
 * Name -1 = বাকি জায়গা। Home পাতার কলাম আলাদা। */
static int colw_norm[4] = { -1, 150, 90, 100 }, colw_home[4] = { -1, 150, 90, 260 };
static int details_on;                          /* ধাপ ৩৮ঝ: ডানে Details প্যানেল */
#define GRID (page == 1 ? 0 : page == 2 || page == 3 ? 1 : view_thumbs)
static long tz_off;                             /* /etc/rozos.conf-এর utc_offset (সেকেন্ড) */
/* ধাপ ৩৮জ: Large / Medium / Small icons — ঘরের মাপ চলতি (আগে স্থির 116x118, ছবি 100x76) */
static int cell_w = 124, cell_h = 140, thumb_w = 112, thumb_h = 96, icon_px = 96, view_size;  /* 0 বড়, 1 মাঝারি, 2 ছোট */
#define CELL_W  (page == 3 ? 300 : cell_w)     /* ধাপ ৩৮ট: This PC-তে চওড়া ডিস্কের ঘর */
#define CELL_H  (page == 3 ? 80 : cell_h)
#define THUMB_W thumb_w
#define THUMB_H thumb_h
static void set_view_size(int v)
{
    view_size = v < 0 || v > 2 ? 0 : v;
    /* ধাপ ৪০চ: Windows 11-এর মতো বড় — Large ৯৬ px (আগে ৪৮, ঘর ১১৬×১১৮), Medium ৬৪ px (আগে ৪০, ঘর ৯২×৯২) */
    if (view_size == 0) { cell_w = 124; cell_h = 140; thumb_w = 112; thumb_h = 96; icon_px = 96; }
    else if (view_size == 1) { cell_w = 100; cell_h = 100; thumb_w = 84; thumb_h = 64; icon_px = 64; }
    else { cell_w = 210; cell_h = 26; thumb_w = 16; thumb_h = 16; icon_px = 16; }
}

static struct ent E[MAXENT];
static int dnd_armed, dnd_px, dnd_py, dnd_collapse = -1;   /* ধাপ ৩৩ঞ: Drag and drop */
/* ধাপ ৩৮ঘ: মাউস টেনে বাছাই (rubber band) — ফাঁকা জায়গা থেকে (List-এ নামের ডানের কলাম থেকেও), Windows-এর মতো;
 * Ctrl চেপে শুরু করলে আগের বাছাই থাকে */
static int fb_on, fb_x0, fb_y0, fb_x1, fb_y1, fb_keep;
static unsigned char fb_base[MAXENT];
static int ne, sel = -1, top;
static char addr[512];
static char hist[16][512];
static int nhist;
static char fwd[16][512];                       /* ধাপ ৩৮জ: Forward (→) */
static int nfwd;
static char flt[200];                           /* ধাপ ৩৮জ: খোঁজার ঘরে লেখা = এই ফোল্ডারে নাম ছাঁকা */
static char sp_q[200];                          /* ধাপ ৩৭ঘ: খোঁজার ঘর (৩৮জ: অন্য ফোল্ডারে গেলে মোছে) */
#define MAXPIN 24
static char pins[MAXPIN][512];                  /* ধাপ ৩৮জ: বাঁ প্যানেলে পিন করা ফোল্ডার */
static int npins;
static int show_hidden;
static char clip_path[512];                     /* প্রথম জিনিস (আগের মতো; "আছে কিনা" দেখতে) */
static int clip_cut;
/* ধাপ ২৭ক-৩: একসাথে অনেক বাছাই — mk[i] = বাছা, sel = এখনকার (ফোকাস), anchor = Shift-এর শুরু;
 * clipboard-এ অনেক পথ */
static unsigned char mk[MAXENT];
static int anchor = -1;
static char **clipv;
static int nclip;
static char status_msg[200];
static int dir_err;                              /* ধাপ ৪২ap: ফোল্ডারটা (পুরো) পড়া যায়নি — errno; অবস্থা-লাইনে থাকে */
static ui_ctx U;
static pid_t child_pid;                         /* ধাপ ১৯ছ: চলমান lockdlg */
static char child_keep[256];                    /* শেষ হলে কোন নাম বাছাই থাকবে */

/* ---------- পথ ---------- */
static void join(char *out, size_t size, const char *dir, const char *name)
{
    if (name[0] == '/' || is_phone(name)) snprintf(out, size, "%s", name);   /* ৪১ম: ফোনের পথও পুরো পথ */
    else snprintf(out, size, "%s/%s", strcmp(dir, "/") ? dir : "", name);
}

static void parent_of(char *p)
{
    char *s = strrchr(p, '/');
    if (!s) return;
    if (s == p) p[1] = '\0';
    else *s = '\0';
}

static int has_ext(const char *n, const char *e)
{
    size_t a = strlen(n), b = strlen(e);
    return a > b && !strcasecmp(n + a - b, e);
}

/* ধাপ ৩২ক: ভিডিও ফাইল — rozplay (FFmpeg) দিয়ে খোলে */
static int is_video_file(const char *n)
{
    static const char *const ext[] = { ".mp4", ".m4v", ".mkv", ".webm", ".avi", ".mov", ".flv", ".mpg", ".mpeg",
                                       ".ts", ".m2ts", ".wmv", ".3gp", ".ogv", NULL };
    int i;
    for (i = 0; ext[i]; i++) if (has_ext(n, ext[i])) return 1;
    return 0;
}

/* ধাপ ৩৩চ: গান — rozmusic দিয়ে খোলে */
static int is_audio_file(const char *n)
{
    static const char *const ext[] = { ".mp3", ".wav", ".ogg", ".oga", ".opus", ".flac", ".m4a", ".aac", ".wma",
                                       ".aiff", ".aif", ".mka", ".mp2", NULL };
    int i;
    for (i = 0; ext[i]; i++) if (has_ext(n, ext[i])) return 1;
    return 0;
}

/* ধাপ ৩৩ক: ওয়েব পাতা — NetSurf দিয়ে খোলে (না থাকলে আগের মতো Code-এ) */
static int is_web_file(const char *n)
{
    return has_ext(n, ".html") || has_ext(n, ".htm") || has_ext(n, ".xhtml");
}

static void classify_base(struct ent *e)
{
    const char *n = e->name;
    if (e->isdir) { e->kind = 'f'; e->image = "folder"; e->type = "Folder"; return; }
    if (e->locked) { e->kind = 'l'; e->image = "locked-folder"; e->type = "Locked folder"; return; }
    if (has_ext(n, ".c") || has_ext(n, ".h") || has_ext(n, ".cpp") || has_ext(n, ".cc")) {
        e->kind = 'c'; e->image = "c-file"; e->type = "C source"; return;
    }
    if (has_ext(n, ".png") || has_ext(n, ".jpg") || has_ext(n, ".jpeg") || has_ext(n, ".bmp") ||
        has_ext(n, ".gif") || has_ext(n, ".ppm") || has_ext(n, ".tga") || has_ext(n, ".webp")) {   /* ধাপ ৪২থ: webp */
        e->kind = 'i'; e->image = "image-file"; e->type = "Image"; return;
    }
    if (has_ext(n, ".rwd")) {                    /* ধাপ ২৬ক: rozword-এর দলিল (rozpkg install rozword) */
        e->kind = 'd'; e->image = "file"; e->type = "rozword document"; return;
    }
    if (has_ext(n, ".docx")) {                   /* ধাপ ২৬খ-৩: Word (rozpkg install rozword) */
        e->kind = 'd'; e->image = "file"; e->type = "Word document"; return;
    }
    if (has_ext(n, ".rsh")) {                    /* ধাপ ৩৬ব: rozSheets-এর খাতা (rozpkg install rozsheets) */
        e->kind = 'd'; e->image = "file"; e->type = "rozSheets workbook"; return;
    }
    if (has_ext(n, ".xlsx")) {                   /* ধাপ ৩৬ব: Excel (rozpkg install rozsheets) */
        e->kind = 'd'; e->image = "file"; e->type = "Excel workbook"; return;
    }
    if (has_ext(n, ".pdf")) {                    /* ধাপ ২৬খ: PDF (rozpkg install rozpdf) */
        e->kind = 'd'; e->image = "file"; e->type = "PDF document"; return;
    }
    if (is_audio_file(n)) {                      /* ধাপ ৩৩চ: গান (rozpkg install rozmusic) */
        e->kind = 'd'; e->image = "audio-file"; e->type = "Audio"; return;
    }
    if (is_web_file(n)) {                        /* ধাপ ৩৩ক: ওয়েব পাতা (rozpkg install netsurf) */
        e->kind = 'd'; e->image = "file"; e->type = "Web page"; return;
    }
    if (is_video_file(n)) {                      /* ধাপ ৩২ক: ভিডিও (rozpkg install rozplay) */
        e->kind = 'd'; e->image = "file"; e->type = "Video"; return;
    }
    if (has_ext(n, ".log") || has_ext(n, ".ini") || has_ext(n, ".csv")) {   /* ধাপ ২৮ঘ: Notepad-এ খোলে */
        e->kind = 'd'; e->image = "file"; e->type = "Text"; return;
    }
    if (has_ext(n, ".txt") || has_ext(n, ".md") || has_ext(n, ".conf") || has_ext(n, ".app") ||
        has_ext(n, ".mk") || has_ext(n, ".sh") || !strcmp(n, "Makefile") || has_ext(n, ".S") || has_ext(n, ".ld")) {
        e->kind = 'd'; e->image = "file"; e->type = "Text"; return;
    }
    if (e->mode & 0111) { e->kind = 'p'; e->image = "program"; e->type = "Program"; return; }
    e->kind = 'd'; e->image = "file"; e->type = "File";
}

/* ধাপ ২৮চ-৩: ধরনের আইকন — text-file, pdf-file, doc-file … (ছবি থাকলে; নইলে আগের file/folder) */
/* ধাপ ৩৮ঞ: $HOME-এর পরিচিত ফোল্ডারের নিজস্ব আইকন (ইউজারের দেওয়া — Desktop, Documents, Downloads,
 * Music, Pictures, Videos); না হলে NULL */
static const char *home_dir(void);
static const char *known_icon(const char *full)
{
    static const char *const nm[6] = { "Desktop", "Documents", "Downloads", "Music", "Pictures", "Videos" };
    static const char *const ic[6] = { "folder-desktop", "folder-documents", "folder-downloads", "folder-music",
                                       "folder-pictures", "folder-videos" };
    const char *h = home_dir();
    size_t hl = strlen(h);
    int k;
    if (strncmp(full, h, hl) || full[hl] != '/') return NULL;
    for (k = 0; k < 6; k++) if (!strcmp(full + hl + 1, nm[k])) return ic[k];
    return NULL;
}

static void classify(struct ent *e)
{
    classify_base(e);
    if (!e->locked) e->image = ui_file_icon(e->name, e->isdir, (e->mode & 0111) != 0, NULL);
    if (e->isdir && !e->locked) {                /* ধাপ ৩৮ঞ */
        char p[700];
        const char *k;
        join(p, sizeof(p), cwd, e->name);
        if ((k = known_icon(p)) != NULL) e->image = k;
    }
}

static void free_ents(void)
{
    int i;
    for (i = 0; i < ne; i++) { free(E[i].name); free(E[i].disp); free(E[i].loc); }   /* থাম্বনেইল librozthumb-এর (২৮চ-১); ৩৮ঝ loc */
    ne = 0;
}

static int ent_cmp(const void *a, const void *b)
{
    const struct ent *x = (const struct ent *)a, *y = (const struct ent *)b;
    int fx = x->isdir || x->locked, fy = y->isdir || y->locked;   /* লক করা ফোল্ডারও ফোল্ডারের সাথে */
    int r = 0;
    if (fx != fy) return fy - fx;
    /* ধাপ ২৮খ: বাছা কলাম অনুযায়ী, সমান হলে নাম; উল্টো ক্রমেও ফোল্ডার আগে (Windows-এর মতো) */
    if (sort_col == SORT_DATE) r = x->mtime < y->mtime ? -1 : x->mtime > y->mtime;
    else if (sort_col == SORT_SIZE) r = fx ? 0 : x->size < y->size ? -1 : x->size > y->size;
    else if (sort_col == SORT_TYPE) r = strcasecmp(x->type ? x->type : "", y->type ? y->type : "");
    if (!r) r = strcasecmp(x->disp ? x->disp : x->name, y->disp ? y->disp : y->name);
    return sort_desc ? -r : r;
}

static void prefs_path(char *out, size_t n)
{
    snprintf(out, n, "%s/.rozfiles.conf", getenv("HOME") ? getenv("HOME") : "/home");
}

static void prefs_load(void)
{
    char p[300], line[128];
    FILE *f;
    prefs_path(p, sizeof(p));
    if ((f = fopen(p, "r")) != NULL) {
        while (fgets(line, sizeof(line), f)) {
            int v;
            if (sscanf(line, "view=%d", &v) == 1) view_thumbs = v != 0;
            else if (sscanf(line, "sort=%d", &v) == 1 && v >= 0 && v <= 3) sort_col = v;
            else if (sscanf(line, "desc=%d", &v) == 1) sort_desc = v != 0;
            else if (sscanf(line, "places_w=%d", &v) == 1 && v >= 100 && v <= 600) places_w = v;
            else if (sscanf(line, "iconsz=%d", &v) == 1) set_view_size(v);   /* ধাপ ৩৮জ */
            else if (sscanf(line, "details=%d", &v) == 1) details_on = v != 0;   /* ধাপ ৩৮ঝ */
            else if (!strncmp(line, "cols=", 5)) sscanf(line + 5, "%d,%d,%d,%d", &colw_norm[0], &colw_norm[1], &colw_norm[2], &colw_norm[3]);
            else if (!strncmp(line, "hcols=", 6)) sscanf(line + 6, "%d,%d,%d,%d", &colw_home[0], &colw_home[1], &colw_home[2], &colw_home[3]);
        }
        fclose(f);
    }
    if ((f = fopen("/etc/rozos.conf", "r")) != NULL) {     /* ডেস্কটপের ঘড়ির মতো স্থানীয় সময় */
        while (fgets(line, sizeof(line), f)) {
            if (!strncmp(line, "utc_offset=", 11)) {
                const char *q = line + 11;
                int sign = 1, hh = 0, mm = 0;
                if (*q == '-') { sign = -1; q++; } else if (*q == '+') q++;
                sscanf(q, "%d:%d", &hh, &mm);
                tz_off = sign * (hh * 3600L + mm * 60L);
            }
        }
        fclose(f);
    }
}

static void prefs_save(void)
{
    char p[300];
    FILE *f;
    prefs_path(p, sizeof(p));
    if ((f = fopen(p, "w")) == NULL) return;
    fprintf(f, "view=%d\nsort=%d\ndesc=%d\nplaces_w=%d\niconsz=%d\ndetails=%d\n", view_thumbs, sort_col, sort_desc, places_w, view_size, details_on);
    fprintf(f, "cols=%d,%d,%d,%d\nhcols=%d,%d,%d,%d\n", colw_norm[0], colw_norm[1], colw_norm[2], colw_norm[3],
            colw_home[0], colw_home[1], colw_home[2], colw_home[3]);   /* ধাপ ৩৮ঞ */
    fclose(f);
}

static void date_text(char *out, size_t n, long t)
{
    time_t lt = (time_t)(t + tz_off);
    struct tm tm;
    if (t <= 0) { snprintf(out, n, "-"); return; }
    gmtime_r(&lt, &tm);
    strftime(out, n, "%Y-%m-%d %H:%M", &tm);
}

static void ds_reset(void);                     /* ধাপ ৩৮ঘ: ফোল্ডারের মাপ (নিচে) */
/* ধাপ ৩৮ট: তালিকায় ফোল্ডারের মাপ গোনা বন্ধ (Windows-এর মতো Size ফাঁকা) — বড় ডিস্কে (NVMe/NTFS, Root /)
 * হাজার হাজার lstat কার্নেলের BKL আটকে রেখে পুরো ডেস্কটপ থামিয়ে দিত। মাপ: ডান-ক্লিক > Properties।
 * গোনার কোড (ds_step) রাখা আছে, শুধু ডাকা হয় না। */
#define FOLDER_SIZES 0

/* ---------- ধাপ ৩৮ঝ: Home পাতা (Recent / Favorites) আর Gallery — E-তে পুরো পথ (join পুরো পথ রাখে) ---------- */
static const char *home_dir(void);
static int home_tab;                            /* 0 = Recent, 1 = Favorites */
#define MAXFAV 100
static char favs[MAXFAV][512];
static int nfavs;

static void favs_path(char *out, size_t n);
static int add_abs(const char *full, long t)
{
    struct stat st;
    const char *b = strrchr(full, '/');
    struct ent *e;
    if (ne >= MAXENT || stat(full, &st) != 0) return -1;
    if (flt[0] && !strcasestr(b ? b + 1 : full, flt)) return -1;
    e = &E[ne];
    memset(e, 0, sizeof(*e));
    if (!(e->name = strdup(full))) return -1;
    e->disp = strdup(b && b[1] ? b + 1 : full);
    e->loc = b ? strndup(full, b == full ? 1 : (size_t)(b - full)) : strdup("");
    e->dsize = -1;
    e->isdir = S_ISDIR(st.st_mode);
    e->size = (long)st.st_size;
    e->mode = (unsigned)st.st_mode;
    e->mtime = t ? t : (long)st.st_mtime;
    {
        size_t L = strlen(full), X = strlen(ROZLOCK_EXT);
        if (!e->isdir && L > X && !strcmp(full + L - X, ROZLOCK_EXT) && rozlock_is_lockfile(full)) {
            e->locked = 1;
            if (e->disp && strlen(e->disp) > X) e->disp[strlen(e->disp) - X] = '\0';
        }
    }
    classify(e);
    ne++;
    return 0;
}

static void read_home(void)
{
    char p[320], line[700];
    FILE *f;
    if (home_tab == 0) {                         /* Recent: $HOME/.rozrecent (rozui-এর Open/Save আর Files) */
        snprintf(p, sizeof(p), "%s/.rozrecent", home_dir());
        if ((f = fopen(p, "r")) == NULL) return;
        while (fgets(line, sizeof(line), f) && ne < MAXENT) {
            char *tab = strchr(line, '\t');
            if (!tab) continue;
            *tab++ = '\0';
            tab[strcspn(tab, "\r\n")] = '\0';
            add_abs(tab, atol(line));            /* "Date accessed" = যখন খোলা হয়েছিল */
        }
        fclose(f);
    } else {
        int k;
        for (k = 0; k < nfavs; k++) add_abs(favs[k], 0);
    }
}

static int is_pic_name(const char *n)
{
    static const char *const ext[] = { ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".ppm", ".webp", ".tga", NULL };
    const char *d = strrchr(n, '.');
    int i;
    if (!d) return 0;
    for (i = 0; ext[i]; i++) if (!strcasecmp(d, ext[i])) return 1;
    return 0;
}

static void gallery_scan(const char *dir, int depth)
{
    DIR *d = opendir(dir);
    struct dirent *de;
    char p[700];
    if (!d) return;
    while ((de = readdir(d)) && ne < MAXENT) {
        if (de->d_name[0] == '.') continue;
        join(p, sizeof(p), dir, de->d_name);
        if (de->d_type == DT_DIR) { if (depth > 0) gallery_scan(p, depth - 1); }
        else if (is_pic_name(de->d_name)) add_abs(p, 0);
    }
    closedir(d);
}

static void read_gallery(void)
{
    char p[600];
    snprintf(p, sizeof(p), "%s/Pictures", home_dir());
    gallery_scan(p, 4);                          /* Pictures আর ভেতরের ফোল্ডার */
    snprintf(p, sizeof(p), "%s/Desktop", home_dir());
    gallery_scan(p, 0);
    snprintf(p, sizeof(p), "%s/Downloads", home_dir());
    gallery_scan(p, 0);
}

/* ধাপ ৩৮ট: This PC — rozOS-এর ডিস্ক (/) আর /mnt-এ mount করা প্রতিটা ডিস্ক; মাপ ফাইলসিস্টেমের নিজের হিসাব
 * (statvfs) থেকে — কিছু গোনা হয় না, তাই সাথে সাথে আসে */
static void pc_add(const char *path, const char *label, const char *icon, const char *type)
{
    struct statvfs v;
    struct ent *e;
    if (add_abs(path, 0) < 0) return;
    e = &E[ne - 1];
    free(e->disp);
    e->disp = strdup(label);
    e->image = icon;
    e->kind = 'f';
    e->type = type;
    if (statvfs(path, &v) == 0) {
        unsigned long long bs = v.f_frsize ? v.f_frsize : v.f_bsize;
        e->dtot = (long long)(v.f_blocks * bs);
        e->dfree = (long long)(v.f_bavail * bs);
    }
}

static int is_disc(const struct ent *e) { return e->image && !strcmp(e->image, "drive-cd"); }   /* ধাপ ৪১ল: This PC-র CD/DVD */

static void read_pc(void)
{
    static char mb[4096];
    long n;
    char *line, *save;
    pc_add("/", "rozOS (/)", "drive-system", "rozOS disk");
    n = rozos_mounts(mb, sizeof(mb) - 1);
    if (n <= 0) return;
    mb[n] = '\0';
    for (line = strtok_r(mb, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char dev[32], mp[96], fs[16], kind[16] = "-", label[48] = "-", nm[160];
        const char *kk;
        if (sscanf(line, "%31s %95s %15s %15s %47[^\n]", dev, mp, fs, kind, label) < 3 || strncmp(mp, "/mnt/", 5)) continue;
        kk = !strcmp(kind, "nvme") ? "NVMe" : !strcmp(kind, "sata") ? "SATA" : !strcmp(kind, "usb") ? "USB" : fs;
        (void)kk;
        ui_disk_name(dev, mp, fs, kind, label, nm, sizeof(nm));   /* ধাপ ৩৮ড: "JetFlash Transcend 4GB (USB)" */
        if (!strcmp(kind, "cd")) pc_add(mp, nm, "drive-cd", "CD/DVD");   /* ধাপ ৪১ল */
        else pc_add(mp, nm, !strcmp(kind, "usb") ? "drive-usb" : "drive", !strcmp(kind, "usb") ? "USB drive" : "Local disk");
    }
}

/* ---------- ধাপ ৪১ম: ফোন ---------- */
static unsigned ph_seen;                         /* কোন ph_rev পর্যন্ত তালিকায় বসানো */
static const char *work_dir(void) { return is_phone(cwd) ? home_dir() : cwd; }   /* প্রোগ্রাম চালানোর ফোল্ডার */

static struct ent *ph_ent(const char *name, const char *disp, int isdir)
{
    struct ent *e;
    if (ne >= MAXENT || (flt[0] && !strcasestr(disp ? disp : name, flt))) return NULL;
    e = &E[ne];
    memset(e, 0, sizeof(*e));
    if (!(e->name = strdup(name))) return NULL;
    if (disp) e->disp = strdup(disp);
    e->isdir = isdir;
    e->dsize = -1;
    ne++;
    return e;
}

static void ph_disk(int i, const char *name)     /* storage: ডিস্কের মতো (আইকন, বার) */
{
    char d[340];
    struct ent *e;
    snprintf(d, sizeof(d), "%s%s%s", ph_name, ph_nst > 1 ? " - " : "", ph_nst > 1 ? ph_st[i].name : "");
    if (!(e = ph_ent(name, d, 1))) return;
    e->kind = 'f';
    e->image = "drive-usb";
    e->type = "Phone storage";
    e->dtot = (long long)ph_st[i].capacity;
    e->dfree = (long long)ph_st[i].free_bytes;
}

static void read_pc_phone(void)                  /* This PC-তে; জায়গার হিসাব এলে আবার পড়া হয় (ph_rev) */
{
    int i;
    char nm[32];
    if (!ph_here()) return;
    ph_want_storages();
    pthread_mutex_lock(&ph_mx);
    for (i = 0; i < ph_nst; i++) { snprintf(nm, sizeof(nm), "::phone/%d:", i + 1); ph_disk(i, nm); }
    if (!ph_nst) {
        struct ent *e = ph_ent("::phone", ph_name, 1);
        if (e) { e->kind = 'f'; e->image = "drive-usb"; e->type = "Phone"; }
    }
    pthread_mutex_unlock(&ph_mx);
}

/* page 4-এর তালিকা: যা এসেছে তা-ই; বাকিটা আসতে থাকলে main() আবার ডাকে। বাছাই (keep ছাড়াও) আর স্ক্রল থাকে */
static void read_phone(const char *keep)
{
    static unsigned mark[MAXENT];
    unsigned cur = 0;
    int i, k, nm = 0, one = 0;
    char ks[256] = "";
    if (keep) snprintf(ks, sizeof(ks), "%s", keep);
    else {
        if (sel >= 0 && sel < ne) cur = E[sel].ph;
        for (i = 0; i < ne; i++) if (mk[i] && E[i].ph) mark[nm++] = E[i].ph;
    }
    free_ents();
    sel = -1;
    memset(mk, 0, sizeof(mk));
    if (!ph_sub(cwd)[0]) {                       /* "::phone": storage-গুলো; একটাই হলে সোজা ভেতরে */
        ph_want_storages();
        pthread_mutex_lock(&ph_mx);
        one = ph_nst == 1;
        for (i = 0; i < ph_nst && !one; i++) { char nm2[8]; snprintf(nm2, sizeof(nm2), "%d:", i + 1); ph_disk(i, nm2); }
        pthread_mutex_unlock(&ph_mx);
        if (one) snprintf(cwd, sizeof(cwd), "::phone/1:");
    }
    if (ph_sub(cwd)[0]) {
        struct phl *l;
        pthread_mutex_lock(&ph_mx);
        l = &ph_l[ph__get(cwd)];
        for (i = 0; i < l->n; i++) {
            struct ent *e;
            char safe[256];
            if (l->v[i].name[0] == '.' && !show_hidden) continue;
            mtp_safe_name(l->v[i].name, safe, sizeof(safe));
            if (!(e = ph_ent(l->v[i].name, strcmp(safe, l->v[i].name) ? safe : NULL, l->v[i].isdir))) continue;
            e->size = (long)l->v[i].size;
            e->mtime = l->v[i].mtime;
            e->ph = l->v[i].id;
            e->mode = 0644;
            e->hidden = l->v[i].name[0] == '.';
            classify_base(e);
            e->image = ui_file_icon(e->name, e->isdir, 0, NULL);
        }
        pthread_mutex_unlock(&ph_mx);
        qsort(E, (size_t)ne, sizeof(E[0]), ent_cmp);
    }
    for (i = 0; i < ne; i++) {
        if (ks[0] ? !strcmp(E[i].name, ks) : cur && E[i].ph == cur) sel = i;
        for (k = 0; k < nm; k++) if (mark[k] == E[i].ph) { mk[i] = 1; break; }
    }
    if (ks[0] && sel >= 0) mk[sel] = 1;
    anchor = sel;
    if (top > ne) top = 0;
    snprintf(addr, sizeof(addr), "%s", cwd);
}

static const char *ph_status(void)               /* খালি তালিকায় কী লেখা থাকবে */
{
    static char b[220];
    int i;
    const char *r = "(empty folder)";
    pthread_mutex_lock(&ph_mx);
    if (ph_note[0]) r = ph_note;
    else if (!ph_sub(cwd)[0]) r = ph_st_state == PL_ERROR ? ph_st_err : "Connecting to the phone...";
    else for (i = 0; i < PH_LISTS; i++)
        if (ph_l[i].state && !strcmp(ph_l[i].path, cwd)) { if (ph_l[i].state == PL_LOADING) r = "Reading from the phone..."; else if (ph_l[i].state == PL_ERROR) r = ph_l[i].err; else if (ph_seen != ph_rev) r = "Reading from the phone..."; }
    snprintf(b, sizeof(b), "%s%s", r == ph_st_err || (r[0] != '(' && !strstr(r, "...") && r != ph_note) ? "Phone: " : "", r);
    pthread_mutex_unlock(&ph_mx);
    return b;
}

static void read_dir(const char *keep)
{
    DIR *d;
    ds_reset();                                  /* ৩৮ঘ: আগের গোনা বাদ (তালিকা নতুন) */
    dir_err = 0;                                 /* ধাপ ৪২ap */
    if (page == 4) { read_phone(keep); return; }   /* ধাপ ৪১ম */
    if (page) {                                  /* ধাপ ৩৮ঝ */
        int i, sc = sort_col, sd = sort_desc;
        free_ents();
        sel = -1;
        if (page == 1) read_home(); else if (page == 3) { read_pc(); read_pc_phone(); } else read_gallery();   /* ৩৮ট: This PC */
        if (page == 2) { sort_col = SORT_DATE; sort_desc = 1; }   /* Gallery: নতুন ছবি আগে */
        if (!(page == 1 && home_tab == 0) && page != 3) qsort(E, (size_t)ne, sizeof(E[0]), ent_cmp);   /* Recent: খোলার ক্রমে */
        sort_col = sc; sort_desc = sd;
        if (keep) for (i = 0; i < ne; i++) if (!strcmp(E[i].name, keep)) sel = i;
        memset(mk, 0, sizeof(mk));
        if (sel >= 0) mk[sel] = 1;
        anchor = sel;
        if (top > ne) top = 0;
        snprintf(addr, sizeof(addr), "%s", page_label());
        return;
    }
    d = opendir(cwd);
    if (!d) dir_err = errno;
    struct dirent *de;
    struct rozhide hid;
    int i;
    free_ents();
    sel = -1;
    if (!d) {
        snprintf(status_msg, sizeof(status_msg), "Cannot open %s: %s", cwd, strerror(dir_err));
        return;
    }
    rozhide_load(&hid, cwd);
    while ((errno = 0, de = readdir(d)) && ne < MAXENT) {
        char p[700];
        struct stat st;
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") || !de->d_name[0]) continue;
        if (de->d_name[0] == '.' && !show_hidden) continue;
        if (!strcmp(de->d_name, ".hidden")) continue;          /* ধাপ ১৯ছ: তালিকাটা নিজে নয় */
        if (rozhide_has(&hid, de->d_name) && !show_hidden) continue;
        if (flt[0] && !strcasestr(de->d_name, flt)) continue;   /* ধাপ ৩৮জ: খোঁজার ঘরে লেখা নাম */
        join(p, sizeof(p), cwd, de->d_name);
        memset(&E[ne], 0, sizeof(E[ne]));
        E[ne].name = strdup(de->d_name);
        if (!E[ne].name) break;
        E[ne].hidden = de->d_name[0] == '.' || rozhide_has(&hid, de->d_name);
        E[ne].dsize = -1;                        /* ধাপ ৩৮ঘ */
        if (stat(p, &st) == 0) {
            E[ne].isdir = S_ISDIR(st.st_mode);
            E[ne].size = (long)st.st_size;
            E[ne].mode = (unsigned)st.st_mode;
            E[ne].mtime = (long)st.st_mtime;     /* ধাপ ২৮খ */
        }
        {
            size_t L = strlen(de->d_name), X = strlen(ROZLOCK_EXT);
            if (!E[ne].isdir && L > X && !strcmp(de->d_name + L - X, ROZLOCK_EXT) && rozlock_is_lockfile(p)) {
                E[ne].locked = 1;
                E[ne].disp = strdup(de->d_name);
                if (E[ne].disp) E[ne].disp[L - X] = '\0';
            }
        }
        classify(&E[ne]);
        ne++;
    }
    if (!de) dir_err = errno;                    /* ধাপ ৪২ap: 0 = সত্যিই শেষ */
    closedir(d);
    rozhide_free(&hid);
    qsort(E, (size_t)ne, sizeof(E[0]), ent_cmp);
    if (keep)
        for (i = 0; i < ne; i++) if (!strcmp(E[i].name, keep)) sel = i;
    memset(mk, 0, sizeof(mk));                   /* ধাপ ২৭ক-৩ */
    if (sel >= 0) mk[sel] = 1;
    anchor = sel;
    if (top > ne) top = 0;
    snprintf(addr, sizeof(addr), "%s", cwd);
}

/* ধাপ ৩৮ঝ: এখন কোথায় — ইতিহাস আর ট্যাবে এটাই থাকে ("::home", "::gallery" বা আসল পথ) */
static void cur_loc(char *out, size_t n)
{
    snprintf(out, n, "%s", page ? page_loc() : cwd);
}

static void hist_push(void)
{
    if (nhist == 16) { memmove(hist[0], hist[1], sizeof(hist[0]) * 15); nhist--; }
    cur_loc(hist[nhist], sizeof(hist[0]));
    nhist++;
}

static void go(const char *dir, int remember)
{
    char nd[512];
    struct stat st;
    if (!strcmp(dir, "::home") || !strcmp(dir, "::gallery") || !strcmp(dir, "::pc")) {   /* ধাপ ৩৮ঝ: Home পাতা / Gallery; ৩৮ট: This PC */
        int np = dir[2] == 'h' ? 1 : dir[2] == 'g' ? 2 : 3;
        if (remember && page != np) { hist_push(); nfwd = 0; }
        page = np;
        if (np == 1) snprintf(cwd, sizeof(cwd), "%s", home_dir());
        else if (np == 3) snprintf(cwd, sizeof(cwd), "/");
        else snprintf(cwd, sizeof(cwd), "%s/Pictures", home_dir());
        flt[0] = '\0';
        sp_q[0] = '\0';
        top = 0;
        read_dir(NULL);
        status_msg[0] = '\0';
        return;
    }
    join(nd, sizeof(nd), cwd, dir);
    /* ".." আর শেষের "/" সাফ */
    while (strlen(nd) > 1 && nd[strlen(nd) - 1] == '/') nd[strlen(nd) - 1] = '\0';
    if (is_phone(nd)) {                          /* ধাপ ৪১ম: ফোন (নেই হলে পাতাতেই লেখা থাকে) */
        if (remember && (page != 4 || strcmp(nd, cwd))) { hist_push(); nfwd = 0; }
        page = 4;
        free_ents();                             /* আগের জায়গার বাছাই যেন না থাকে */
        sel = -1;
        snprintf(cwd, sizeof(cwd), "%s", nd);
        flt[0] = sp_q[0] = '\0';
        top = 0;
        read_dir(NULL);
        status_msg[0] = '\0';
        return;
    }
    if (stat(nd, &st) != 0 || !S_ISDIR(st.st_mode)) {
        char m[600];
        snprintf(m, sizeof(m), "No such folder:\n%s", nd);
        ui_msgbox("Files", m, UI_MB_OK | UI_MB_ERROR);
        snprintf(addr, sizeof(addr), "%s", cwd);
        return;
    }
    if (remember && (page || strcmp(nd, cwd))) {
        hist_push();                             /* ৩৮ঝ: Home/Gallery-ও ইতিহাসে */
        nfwd = 0;                                /* ধাপ ৩৮জ: নতুন পথে গেলে Forward মোছে */
    }
    page = 0;                                    /* ধাপ ৩৮ঝ: আসল ফোল্ডার */
    flt[0] = '\0';                              /* ধাপ ৩৮জ: অন্য ফোল্ডারে খোঁজা নতুন করে */
    sp_q[0] = '\0';
    /* /a/b/.. → /a */
    {
        char *p;
        while ((p = strstr(nd, "/..")) && (p[3] == '/' || p[3] == '\0')) {
            char rest[512], *q;
            snprintf(rest, sizeof(rest), "%s", p + 3);
            *p = '\0';
            q = strrchr(nd, '/');
            if (q) *q = '\0';
            strncat(nd, rest, sizeof(nd) - strlen(nd) - 1);
            if (!nd[0]) strcpy(nd, "/");
        }
    }
    snprintf(cwd, sizeof(cwd), "%s", nd);
    top = 0;
    read_dir(NULL);
    status_msg[0] = '\0';
}

static void go_up(void)
{
    char p[512], name[256];
    const char *s;
    if (page == 4) {                             /* ধাপ ৪১ম */
        const char *q = ph_sub(cwd), *c = strrchr(q, '/');
        if (!q[0] || (!c && ph_nst < 2)) { go("::pc", 1); return; }
        snprintf(name, sizeof(name), "%s", c ? c + 1 : q);
        snprintf(p, sizeof(p), "%s", cwd);
        parent_of(p);
        go(p, 1);
        read_dir(name);
        return;
    }
    if (page) { go(cwd, 1); return; }            /* ধাপ ৩৮ঝ: Home/Gallery থেকে ওপরে = আসল ফোল্ডারটা */
    if (!strcmp(cwd, "/")) return;
    s = strrchr(cwd, '/');
    snprintf(name, sizeof(name), "%s", s ? s + 1 : "");
    snprintf(p, sizeof(p), "%s", cwd);
    parent_of(p);
    go(p, 1);
    read_dir(name);                              /* যে ফোল্ডার থেকে এলাম সেটা বাছাই করা */
}

static void go_back(void)
{
    if (nhist == 0) return;
    if (nfwd == 16) { memmove(fwd[0], fwd[1], sizeof(fwd[0]) * 15); nfwd--; }
    cur_loc(fwd[nfwd], sizeof(fwd[0]));          /* ধাপ ৩৮জ; ৩৮ঝ: Home/Gallery-ও */
    nfwd++;
    nhist--;
    go(hist[nhist], 0);
}

/* ধাপ ৩৮জ: → (Back-এর উল্টো) */
static void go_forward(void)
{
    char p[512];
    if (nfwd == 0) return;
    snprintf(p, sizeof(p), "%s", fwd[--nfwd]);
    hist_push();
    go(p, 0);
}

/* ---------- ধাপ ৩৮ঝ: ট্যাব — একই Files উইন্ডোতে কয়েকটা জায়গা (Windows 11-এর মতো) ----------
 * প্রতিটা ট্যাবের নিজের জায়গা, Back/Forward ইতিহাস, স্ক্রল আর বাছাই; বাকি সব (ভিউ, পিন, clipboard) এক।
 * + = নতুন ট্যাব (Home), × / Ctrl+W = বন্ধ (শেষটা বন্ধ = উইন্ডো বন্ধ), Ctrl+Tab = পরেরটা,
 * ফোল্ডারে ডান-ক্লিক > Open in new tab। (Ctrl+T আগের মতো Terminal here।) */
#define MAXTAB 12
static struct ftab {
    char loc[512], selname[256];
    char hist[16][512], fwd[16][512];
    int nhist, nfwd, top;
} tabs[MAXTAB];
static int ntabs = 1, cur_tab;

static void tab_save(int i)
{
    struct ftab *T = &tabs[i];
    cur_loc(T->loc, sizeof(T->loc));
    memcpy(T->hist, hist, sizeof(hist));
    memcpy(T->fwd, fwd, sizeof(fwd));
    T->nhist = nhist;
    T->nfwd = nfwd;
    T->top = top;
    snprintf(T->selname, sizeof(T->selname), "%s", sel >= 0 && sel < ne ? E[sel].name : "");
}

static void tab_load(int i)
{
    struct ftab *T = &tabs[i];
    int k;
    cur_tab = i;
    go(T->loc, 0);
    memcpy(hist, T->hist, sizeof(hist));
    memcpy(fwd, T->fwd, sizeof(fwd));
    nhist = T->nhist;
    nfwd = T->nfwd;
    if (T->selname[0])
        for (k = 0; k < ne; k++)
            if (!strcmp(E[k].name, T->selname)) { sel = anchor = k; memset(mk, 0, sizeof(mk)); mk[k] = 1; break; }
    top = T->top;
}

static void tab_switch(int i)
{
    if (i < 0 || i >= ntabs || i == cur_tab) return;
    tab_save(cur_tab);
    tab_load(i);
}

static void tab_new(const char *loc)
{
    if (ntabs >= MAXTAB) { snprintf(status_msg, sizeof(status_msg), "At most %d tabs", MAXTAB); return; }
    tab_save(cur_tab);
    memset(&tabs[ntabs], 0, sizeof(tabs[0]));
    snprintf(tabs[ntabs].loc, sizeof(tabs[0].loc), "%s", loc);
    ntabs++;
    tab_load(ntabs - 1);
}

static void tab_close(int i)
{
    if (ntabs <= 1) { ui_quit(&U); return; }     /* শেষ ট্যাব = উইন্ডো বন্ধ (Windows-এর মতো) */
    if (i != cur_tab) tab_save(cur_tab);
    memmove(&tabs[i], &tabs[i + 1], sizeof(tabs[0]) * (size_t)(ntabs - i - 1));
    ntabs--;
    if (i == cur_tab) { cur_tab = -1; tab_load(i < ntabs ? i : ntabs - 1); }
    else if (i < cur_tab) cur_tab--;
}

/* ট্যাবের নাম: ফোল্ডারের নাম, "Home", "Gallery" */
static void tab_label(int i, char *out, size_t n)
{
    char l[512];
    const char *b;
    if (i == cur_tab) cur_loc(l, sizeof(l)); else snprintf(l, sizeof(l), "%s", tabs[i].loc);
    if (!strcmp(l, "::home")) { snprintf(out, n, "Home"); return; }
    if (!strcmp(l, "::gallery")) { snprintf(out, n, "Gallery"); return; }
    if (!strcmp(l, "::pc")) { snprintf(out, n, "This PC"); return; }   /* ৩৮ট */
    if (is_phone(l)) { snprintf(out, n, "%s", ph_label(l)); return; }   /* ৪১ম */
    b = strrchr(l, '/');
    snprintf(out, n, "%s", b && b[1] ? b + 1 : "/");
}

/* ---------- ধাপ ৩৮জ: পিন করা ফোল্ডার ($HOME/.rozfiles-pins, এক লাইনে এক পথ) ---------- */
static const char *home_dir(void) { return getenv("HOME") ? getenv("HOME") : "/home"; }

static void pins_path(char *out, size_t n) { snprintf(out, n, "%s/.rozfiles-pins", home_dir()); }

/* ধাপ ৩৮ঝ: Favorites — $HOME/.rozfiles-favs (এক লাইনে এক পথ; ফাইল বা ফোল্ডার) */
static void favs_path(char *out, size_t n) { snprintf(out, n, "%s/.rozfiles-favs", home_dir()); }

static void favs_load(void)
{
    char p[300], line[600];
    FILE *f;
    nfavs = 0;
    favs_path(p, sizeof(p));
    if ((f = fopen(p, "r")) == NULL) return;
    while (fgets(line, sizeof(line), f) && nfavs < MAXFAV) {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] == '/') snprintf(favs[nfavs++], sizeof(favs[0]), "%s", line);
    }
    fclose(f);
}

static int fav_index(const char *path)
{
    int k;
    for (k = 0; k < nfavs; k++) if (!strcmp(favs[k], path)) return k;
    return -1;
}

static void fav_toggle(const char *path)
{
    char p[300];
    FILE *f;
    int k = fav_index(path);
    if (k >= 0) {
        memmove(favs[k], favs[k + 1], sizeof(favs[0]) * (size_t)(nfavs - k - 1));
        nfavs--;
        snprintf(status_msg, sizeof(status_msg), "Removed from Favorites");
    } else if (nfavs < MAXFAV) {
        snprintf(favs[nfavs++], sizeof(favs[0]), "%s", path);
        snprintf(status_msg, sizeof(status_msg), "Added to Favorites (Home > Favorites)");
    } else snprintf(status_msg, sizeof(status_msg), "Favorites is full (%d)", MAXFAV);
    favs_path(p, sizeof(p));
    if ((f = fopen(p, "w")) != NULL) {
        for (k = 0; k < nfavs; k++) fprintf(f, "%s\n", favs[k]);
        fclose(f);
    }
}

/* ধাপ ৩৮ঝ: Recent থেকে একটা বাদ ($HOME/.rozrecent আবার লেখা) */
static void recent_remove(const char *path)
{
    char rp[300], tp[310], line[700];
    FILE *in, *out;
    snprintf(rp, sizeof(rp), "%s/.rozrecent", home_dir());
    snprintf(tp, sizeof(tp), "%s.new", rp);
    if ((in = fopen(rp, "r")) == NULL) return;
    if ((out = fopen(tp, "w")) == NULL) { fclose(in); return; }
    while (fgets(line, sizeof(line), in)) {
        char *tab = strchr(line, '\t');
        char cp[700];
        if (!tab) continue;
        snprintf(cp, sizeof(cp), "%s", tab + 1);
        cp[strcspn(cp, "\r\n")] = '\0';
        if (strcmp(cp, path)) fputs(line, out);
    }
    fclose(in);
    fclose(out);
    rename(tp, rp);
}

static void pins_load(void)
{
    char p[300], line[600];
    FILE *f;
    npins = 0;
    pins_path(p, sizeof(p));
    if ((f = fopen(p, "r")) == NULL) {           /* প্রথমবার: Windows-এর মতো ছয়টা */
        static const char *const def[] = { "Desktop", "Downloads", "Documents", "Pictures", "Music", "Videos" };
        int k;
        for (k = 0; k < 6; k++) snprintf(pins[npins++], sizeof(pins[0]), "%s/%s", home_dir(), def[k]);
        return;
    }
    while (fgets(line, sizeof(line), f) && npins < MAXPIN) {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] == '/') snprintf(pins[npins++], sizeof(pins[0]), "%s", line);
    }
    fclose(f);
}

static void pins_save(void)
{
    char p[300];
    FILE *f;
    int k;
    pins_path(p, sizeof(p));
    if ((f = fopen(p, "w")) == NULL) return;
    for (k = 0; k < npins; k++) fprintf(f, "%s\n", pins[k]);
    fclose(f);
}

static int pin_index(const char *path)
{
    int k;
    for (k = 0; k < npins; k++) if (!strcmp(pins[k], path)) return k;
    return -1;
}

static void pin_toggle(const char *path)
{
    int k = pin_index(path);
    if (k >= 0) {
        memmove(pins[k], pins[k + 1], sizeof(pins[0]) * (size_t)(npins - k - 1));
        npins--;
        snprintf(status_msg, sizeof(status_msg), "Unpinned from Quick access");
    } else if (npins < MAXPIN) {
        snprintf(pins[npins++], sizeof(pins[0]), "%s", path);
        snprintf(status_msg, sizeof(status_msg), "Pinned to Quick access (left panel)");
    } else snprintf(status_msg, sizeof(status_msg), "Quick access is full (%d folders)", MAXPIN);
    pins_save();
}

/* ধাপ ৩৮জ: ডেস্কটপে শর্টকাট — ~/Desktop/NAME.app (target: আসল পথ); rozwm আইকনে তীর দেখায়, খুললে আসলটা */
static void send_to_desktop(const char *path)
{
    char out[700], name[256];
    const char *b = strrchr(path, '/');
    FILE *f;
    int n;
    const char *dd = roz_home_dir("Desktop");    /* ধাপ ৪২ত */
    snprintf(name, sizeof(name), "%s", b && b[1] ? b + 1 : path);
    if (strlen(name) > 4 && !strcmp(name + strlen(name) - 4, ".app")) name[strlen(name) - 4] = '\0';
    for (n = 1; n < 100; n++) {
        if (n == 1) snprintf(out, sizeof(out), "%s/%s.app", dd, name);
        else snprintf(out, sizeof(out), "%s/%s %d.app", dd, name, n);
        if (access(out, F_OK) != 0) break;
    }
    if ((f = fopen(out, "w")) == NULL) {
        snprintf(status_msg, sizeof(status_msg), "Cannot make the shortcut: %s", strerror(errno));
        return;
    }
    fprintf(f, "# shortcut made by Files - opens the file or folder below (help files)\nname: %s\ntarget: %s\n", name, path);
    fclose(f);
    snprintf(status_msg, sizeof(status_msg), "Shortcut to %s is on the desktop", name);
}

/* ---------- কাজ ---------- */
static void launch2(const char *prog, const char *arg)
{
    const char *argv[3];
    argv[0] = prog;
    argv[1] = arg;
    argv[2] = NULL;
    if (ui_launch(argv, work_dir()) < 0) snprintf(status_msg, sizeof(status_msg), "Cannot start %s", prog);
    else snprintf(status_msg, sizeof(status_msg), "Opening with %s", prog);
}

static void run_in_terminal(const char *p)
{
    const char *argv[5];
    argv[0] = "rozterm"; argv[1] = "-w"; argv[2] = "-e"; argv[3] = p; argv[4] = NULL;
    ui_launch(argv, work_dir());
    snprintf(status_msg, sizeof(status_msg), "Running %s", p);
}

/* ধাপ ১৯ছ: lockdlg চালানো — Files চলতে থাকে, শেষ হলে তালিকা আবার পড়া (frame()-এ দেখা হয়) */
static void run_lockdlg(const char *mode, const char *path, const char *keep)
{
    pid_t pid;
    if (child_pid > 0) { snprintf(status_msg, sizeof(status_msg), "Please finish the other lock window first"); return; }
    pid = fork();
    if (pid < 0) { snprintf(status_msg, sizeof(status_msg), "Cannot start lockdlg"); return; }
    if (pid == 0) {
        int fd;
        for (fd = 3; fd < 256; fd++) close(fd);
        execlp("lockdlg", "lockdlg", mode, path, (char *)NULL);
        _exit(127);
    }
    child_pid = pid;
    snprintf(child_keep, sizeof(child_keep), "%s", keep ? keep : "");
    U.tick_ms = 300;
    snprintf(status_msg, sizeof(status_msg), "%s ...", mode[0] == 'l' ? "Locking" : "Unlocking");
}

static void check_child(void)
{
    int st;
    char keep[300];
    if (child_pid <= 0 || waitpid(child_pid, &st, WNOHANG) != child_pid) return;
    child_pid = 0;
    U.tick_ms = 0;
    status_msg[0] = '\0';
    snprintf(keep, sizeof(keep), "%s", child_keep);
    read_dir(NULL);
    {   /* আগের নাম (ফোল্ডার) বা NAME.rozlock — যেটা এখন আছে সেটা বাছাই */
        int i;
        for (i = 0; i < ne; i++)
            if (!strcmp(E[i].name, keep) || (E[i].disp && !strcmp(E[i].disp, keep))) sel = i;
    }
}

/* ধাপ ২৮ঘ */
static int is_notepad_file(const char *n)
{
    return has_ext(n, ".txt") || has_ext(n, ".md") || has_ext(n, ".log") || has_ext(n, ".conf") ||
           has_ext(n, ".ini") || has_ext(n, ".csv");
}

/* একটা ফাইল তার ধরনের প্রোগ্রামে (ধাপ ৪১ম: open_entry থেকে আলাদা — ফোনের ফাইলের কপিও এভাবে খোলে) */
static void open_file(const char *p, const char *nm, int kind, int with_code)
{
    if (!with_code) {                            /* ধাপ ৩৮ঞ: ইউজারের পছন্দ / /etc/rozopen.conf আগে */
        char prog[200];
        if (ui_assoc_get(p, prog, sizeof(prog))) { launch2(prog, p); return; }
    }
    /* ধাপ ২৬ক: .rwd → rozword (প্যাকেজ বসানো থাকলে; না থাকলে আগের মতো Code-এ লেখা হিসেবে) */
    if (!with_code && has_ext(nm, ".rwd") && access("/usr/bin/rozword", X_OK) == 0) launch2("rozword", p);
    /* ধাপ ২৬খ-৩: .docx → rozword; না থাকলে বলে দেওয়া (ZIP — Code-এ খুলে লাভ নেই) */
    else if (!with_code && has_ext(nm, ".docx")) {
        if (access("/usr/bin/rozword", X_OK) == 0) launch2("rozword", p);
        else ui_msgbox("Files", "To open Word documents, install the word processor:\n\n    rozpkg install rozword",
                       UI_MB_OK | UI_MB_INFO);
    }
    /* ধাপ ৩৬ব: .rsh / .xlsx → rozSheets; না থাকলে বলে দেওয়া (.xlsx = ZIP — Code-এ খুলে লাভ নেই) */
    else if (!with_code && (has_ext(nm, ".rsh") || has_ext(nm, ".xlsx"))) {
        if (access("/usr/bin/rozsheets", X_OK) == 0) launch2("rozsheets", p);
        else ui_msgbox("Files", "To open spreadsheets, install rozSheets:\n\n    rozpkg install rozsheets",
                       UI_MB_OK | UI_MB_INFO);
    }
    /* ধাপ ৩৬ব: .csv → rozSheets (বসানো থাকলে; নইলে আগের মতো Notepad — ডান-ক্লিকে Notepad-এ খোলাও থাকে) */
    else if (!with_code && has_ext(nm, ".csv") && access("/usr/bin/rozsheets", X_OK) == 0) launch2("rozsheets", p);
    /* ধাপ ২৬খ: .pdf → rozpdf; না থাকলে বলে দেওয়া (Code-এ PDF খুলে লাভ নেই) */
    else if (!with_code && has_ext(nm, ".pdf")) {
        if (access("/usr/bin/rozpdf", X_OK) == 0) launch2("rozpdf", p);
        else ui_msgbox("Files", "To read PDF files, install the PDF reader:\n\n    rozpkg install rozpdf",
                       UI_MB_OK | UI_MB_INFO);
    }
    /* ধাপ ৩৩চ: গান → rozmusic; না থাকলে বলে দেওয়া */
    else if (!with_code && is_audio_file(nm)) {
        if (access("/usr/bin/rozmusic", X_OK) == 0) launch2("rozmusic", p);
        else ui_msgbox("Files", "To play music, install the music player:\n\n    rozpkg install rozmusic",
                       UI_MB_OK | UI_MB_INFO);
    }
    /* ধাপ ৩৩ক: .html → NetSurf (বসানো থাকলে; নইলে নিচের মতো Code-এ) */
    else if (!with_code && is_web_file(nm) && access("/usr/bin/netsurf", X_OK) == 0) launch2("netsurf", p);
    /* ধাপ ৩২ক: ভিডিও → rozplay; না থাকলে বলে দেওয়া */
    else if (!with_code && is_video_file(nm)) {
        if (access("/usr/bin/rozplay", X_OK) == 0) launch2("rozplay", p);
        else ui_msgbox("Files", "To play videos, install the video player:\n\n    rozpkg install rozplay",
                       UI_MB_OK | UI_MB_INFO);
    }
    /* ধাপ ২৮ঘ: লেখার ফাইল (.txt .md .log .conf .ini .csv) → Notepad (বড় ফাইলও খোলে); with_code 2 = Notepad-এ */
    else if (with_code == 2 || (!with_code && is_notepad_file(nm))) launch2("notepad", p);
    else if (with_code || kind == 'c' || kind == 'd') launch2("code", p);
    else if (kind == 'i') launch2("imgview", p);
    else if (kind == 'p') run_in_terminal(p);
    else {                                       /* ধাপ ৩৮ঞ: অচেনা ধরন — কোন প্রোগ্রামে, ইউজার বাছবে */
        const char *argv[4] = { "files", "--openwith", p, NULL };
        ui_launch(argv, work_dir());
    }
}

/* ---------- ধাপ ৪১ম: ফোনের ফাইল খোলা — আগে $HOME/.cache/rozphone-এ এক কপি (পেছনে), তারপর স্বাভাবিক প্রোগ্রামে ----------
 * একই ফাইল আবার খুললে আগের কপিই; এক দিনের পুরোনো কপি নতুন কিছু খোলার সময় মোছে। */
static struct { char name[256]; int kind, with; } po;

static void phone_launch(void)
{
    char m[300];
    if (po.with == 3) { const char *argv[4] = { "files", "--openwith", ph_o.path, NULL }; ui_launch(argv, work_dir()); }
    else open_file(ph_o.path, po.name, po.kind, po.with);
    snprintf(m, sizeof(m), "%.120s is a copy - changes do not go to the phone", po.name);
    snprintf(status_msg, sizeof(status_msg), "%s", m);
}

static void phone_open(int i, int with_code)
{
    char base[400], dir[600], old[900];
    struct stat st;
    struct statvfs v;
    DIR *d;
    struct dirent *de;
    if (E[i].isdir) return;
    if (ph_o.state) { snprintf(status_msg, sizeof(status_msg), "Another file is still coming from the phone (Esc stops it)"); return; }
    snprintf(base, sizeof(base), "%s/.cache", home_dir());
    mkdir(base, 0755);
    snprintf(base, sizeof(base), "%s/.cache/rozphone", home_dir());
    mkdir(base, 0700);
    if ((d = opendir(base)) != NULL) {
        while ((de = readdir(d))) {
            if (de->d_name[0] == '.') continue;
            snprintf(dir, sizeof(dir), "%s/%s", base, de->d_name);
            if (stat(dir, &st) == 0 && S_ISDIR(st.st_mode) && time(NULL) - st.st_mtime > 86400) {
                DIR *d2 = opendir(dir);
                struct dirent *f;
                while (d2 && (f = readdir(d2))) if (strcmp(f->d_name, ".") && strcmp(f->d_name, "..")) { snprintf(old, sizeof(old), "%s/%s", dir, f->d_name); unlink(old); }
                if (d2) closedir(d2);
                rmdir(dir);
            }
        }
        closedir(d);
    }
    snprintf(dir, sizeof(dir), "%s/%llx-%lx-%lx", base, ph_hash(cwd, E[i].name), (unsigned long)E[i].size, (unsigned long)E[i].mtime);
    mkdir(dir, 0700);
    mtp_safe_name(E[i].name, po.name, 250);
    po.kind = E[i].kind;
    po.with = with_code;
    snprintf(ph_o.path, sizeof(ph_o.path), "%s/%s", dir, po.name);
    snprintf(ph_o.part, sizeof(ph_o.part), "%s/.part", dir);
    if (stat(ph_o.path, &st) == 0 && (long)st.st_size == E[i].size) { phone_launch(); return; }
    if (statvfs(base, &v) == 0 && (unsigned long long)v.f_bavail * (v.f_frsize ? v.f_frsize : v.f_bsize) < (unsigned long long)E[i].size + (64u << 20)) {
        ui_msgbox("Files", "There is not enough space on this PC to open that file.", UI_MB_OK | UI_MB_WARN);
        return;
    }
    pthread_mutex_lock(&ph_mx);
    ph_o.cancel = 0;
    join(ph_o.src, sizeof(ph_o.src), cwd, E[i].name);
    ph_o.size = (uint64_t)E[i].size;
    ph_o.done = 0;
    ph_o.err[0] = '\0';
    ph_o.state = 1;
    ph__start();
    pthread_mutex_unlock(&ph_mx);
    snprintf(status_msg, sizeof(status_msg), "Getting %.120s from the phone ...", po.name);
}

static void phone_poll(void)                     /* প্রতি ফ্রেমে: খোলার কপিটা কতদূর */
{
    int st = ph_o.state;
    if (!st) return;
    if (st == 1) {
        if (U.key == GFX_KEY_ESC) { ph_o.cancel = 1; U.key = 0; }
        snprintf(status_msg, sizeof(status_msg), "Getting %.120s from the phone: %d%% (Esc stops)", po.name,
                 ph_o.size ? (int)(ph_o.done * 100 / ph_o.size) : 100);
        return;
    }
    ph_o.state = 0;
    if (st == 2) phone_launch();
    else if (ph_o.cancel) snprintf(status_msg, sizeof(status_msg), "Stopped");
    else {
        char m[500];
        snprintf(m, sizeof(m), "Cannot open %s:\n%s", po.name, ph_o.err);
        ui_msgbox("Phone", m, UI_MB_OK | UI_MB_ERROR);
    }
}

static void open_entry(int i, int with_code)
{
    char p[700];
    if (i < 0 || i >= ne) return;
    join(p, sizeof(p), cwd, E[i].name);
    if (page == 4 && !(E[i].isdir && !with_code)) { phone_open(i, with_code); return; }   /* ধাপ ৪১ম */
    if (E[i].locked) { run_lockdlg("unlock", p, E[i].disp); return; }      /* ধাপ ১৯ছ */
    if (!E[i].isdir) ui_recent_add(p);           /* ধাপ ৩৮ঝ: Home > Recent */
    if (E[i].isdir && !with_code) { go(E[i].name, 1); return; }
    open_file(p, E[i].name, E[i].kind, with_code);
}

/* ---------- ধাপ ২৭ক-৩: কাজের অগ্রগতি — Windows 11-এর মতো ----------
 * কপি/সরানো/মোছার সময় উইন্ডোর মাঝে একটা প্যানেল: কতটা হলো (%), কোন ফাইল, গতি, কত সময় বাকি,
 * কত জিনিস বাকি, আর Cancel (বা Esc)। আগে শুধু নিচের লাইনে "Copying ... KB"। */
static struct {
    int active, cancel, top_items;
    const char *verb;                            /* "Copying" / "Moving" / "Deleting" */
    unsigned long long total, done;              /* বাইট */
    int items, items_done;
    long start, last;
    char cur[256], from[160], to[160];
} job;

static int marked_count(void)
{
    int i, n = 0;
    for (i = 0; i < ne; i++) n += mk[i] ? 1 : 0;
    return n;
}

static void mark_only(int i)
{
    memset(mk, 0, sizeof(mk));
    if (i >= 0 && i < ne) mk[i] = 1;
}

static void count_tree(const char *p, unsigned long long *bytes, int *items)
{
    struct stat st;
    if (job.cancel) return;                      /* ধাপ ৪১ঠ: গোনার সময়েও Cancel */
    if (lstat(p, &st) != 0) return;
    (*items)++;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(p);
        struct dirent *de;
        if (!d) return;
        while ((de = readdir(d))) {
            char c[700];
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            join(c, sizeof(c), p, de->d_name);
            count_tree(c, bytes, items);
        }
        closedir(d);
    } else {
        *bytes += (unsigned long long)st.st_size;
    }
}

static void fmt_bytes(char *o, size_t n, unsigned long long b)
{
    if (b < 1024) snprintf(o, n, "%llu bytes", b);
    else if (b < 1024ull * 1024) snprintf(o, n, "%.1f KB", (double)b / 1024);
    else if (b < 1024ull * 1024 * 1024) snprintf(o, n, "%.1f MB", (double)b / (1024 * 1024));
    else snprintf(o, n, "%.2f GB", (double)b / (1024.0 * 1024 * 1024));
}

static void fmt_time(char *o, size_t n, long sec)
{
    if (sec < 60) snprintf(o, n, "about %ld second%s", sec < 1 ? 1 : sec, sec == 1 ? "" : "s");
    else if (sec < 3600) snprintf(o, n, "about %ld min %ld s", sec / 60, sec % 60);
    else snprintf(o, n, "about %ld h %ld min", sec / 3600, (sec % 3600) / 60);
}

static int helper_mode;                          /* ২৮ছ: files --paste — পুরো উইন্ডোটাই অগ্রগতির জানালা */

/* ধাপ ৩৩ঝ: helper জানালার (Paste / Rename) চেহারা Delete-এর বার্তা-বাক্সের মতো */
static void helper_icon(gfx_surface *s, int x, int y, const char *name)
{
    gfx_surface *img = ui_icon_image(name, 32);
    if (img) gfx_blit_alpha(s, x, y, img, 0, 0, img->w, img->h);
}

static const char *helper_icon_for(int type)
{
    return (type & UI_MB_ERROR) ? "dialog-error" : (type & UI_MB_WARN) ? "dialog-warning" :
           (type & UI_MB_QUESTION) ? "dialog-question" : "dialog-info";
}

/* জানালার ভেতরেই প্রশ্ন (আলাদা dialog-বাক্স নয়): text-এ '\n' = নতুন লাইন; nb বোতাম, vals[i] ফেরত;
 * Enter = প্রথম বোতাম, Esc/[X] = esc_val। ui_msgbox / ui_msgbox_ex-এর একই উত্তর। */
static int helper_ask(const char *text, int type, const char *const *labels, const int *vals, int nb, int esc_val)
{
    int answer = -1, i;
    char lines[8][200];
    int nl = 0, n = 0;
    const char *p;
    memset(lines, 0, sizeof(lines));
    for (p = text; *p && nl < 8; p++) {
        if (*p == '\n' || n >= (int)sizeof(lines[0]) - 1) { lines[nl][n] = 0; nl++; n = 0; if (*p == '\n') continue; }
        if (nl < 8) lines[nl][n++] = *p;
    }
    if (nl < 8 && n) nl++;
    ui_ask_before_close(&U, 1);
    U.want_focus = 1;
    while (answer < 0 && ui_run(&U)) {
        const struct ui_theme *t = ui_theme_get();
        int bx = U.w - nb * 92 - 10, ty = 20;
        gfx_fill_rect(U.s, 0, 0, U.w, U.h, t->face);
        helper_icon(U.s, 18, 16, helper_icon_for(type));
        for (i = 0; i < nl; i++, ty += 20) gfx_text(U.s, NULL, 66, ty, lines[i], t->text);
        for (i = 0; i < nb; i++)
            if (ui_do_button(&U, bx + i * 92, U.h - 40, 84, 28, labels[i])) answer = vals[i];
        if (U.key == '\n') answer = vals[0];
        else if (U.key == GFX_KEY_ESC || U.closing) answer = esc_val;
    }
    ui_ask_before_close(&U, 0);
    if (answer < 0) answer = esc_val;
    gfx_fill_rect(U.s, 0, 0, U.w, U.h, ui_theme_get()->face);
    return answer;
}

static void helper_msg(const char *text, int type)
{
    static const char *const ok[1] = { "OK" };
    static const int okv[1] = { UI_OK };
    helper_ask(text, type, ok, okv, 1, UI_OK);
}

/* ধাপ ৩৮ঞ: Windows 11-এর কপির জানালার মতো (ইউজারের স্ক্রিনশট) — "3% complete", "Copying N items from A to B",
 * বড় শতাংশ, ⏸ Pause / ▶ Resume আর ✕ Cancel; সবুজ গতির ছক (x = কতটা হলো, উচ্চতা = তখনকার গতি) আর
 * "Speed: 18.4 MB/s"-এর দাগ; Name, Time remaining, Items remaining; Fewer / More details।
 * কপি/সরানো (নিজের জানালায়, files --paste) আর মোছা (Files-এর ভেতরে প্যানেল) — দুটোতেই একই। */
static int job_paused, job_fewer;
static float job_hist[101], job_hmax;
static unsigned long long job_sdone;
static long job_st;
static float job_speed;                          /* এই মুহূর্তের গতি (বাইট/সেকেন্ড, মসৃণ) */
static int job_btn[3][4];                        /* pause, cancel, fewer/more — x y w h */

static void job_reset_graph(void)
{
    memset(job_hist, 0, sizeof(job_hist));
    job_hmax = 1;
    job_sdone = 0;
    job_st = 0;
    job_speed = 0;
    job_paused = 0;
}

static const char *job_base(const char *p)
{
    const char *b = strrchr(p, '/');
    return b && b[1] ? b + 1 : p[0] ? p : "/";
}

static void job_paint(gfx_surface *s, const struct ui_theme *t, int x, int y, int w, int pct, long el)
{
    char a[400], b1[48], b2[48];
    int gx, gy, gw, gh, k, tx = x + 16, yy, ax;
    unsigned long long avg = el > 0 ? job.done * 1000ull / (unsigned long long)el : 0;
    /* from A to B — জায়গার নাম রঙিন (Windows-এর মতো) */
    snprintf(a, sizeof(a), "%s %d item%s %s ", job.verb, job.top_items, job.top_items == 1 ? "" : "s", job.to[0] ? "from" : "in");
    gfx_text(s, NULL, tx, y + 10, a, t->text);
    ax = tx + gfx_text_width(NULL, a);
    gfx_text(s, NULL, ax, y + 10, job_base(job.from), t->accent);
    if (job.to[0]) {
        ax += gfx_text_width(NULL, job_base(job.from));
        gfx_text(s, NULL, ax, y + 10, " to ", t->text);
        ax += gfx_text_width(NULL, " to ");
        gfx_text(s, NULL, ax, y + 10, job_base(job.to), t->accent);
    }
    /* বড় শতাংশ + ⏸ ✕ */
    snprintf(a, sizeof(a), job_paused ? "%d%% complete - paused" : "%d%% complete", pct);
    {
        static gfx_font *big;                    /* বড় লেখা (Windows-এর "3% complete") */
        if (!big) big = gfx_font_system(0, 24);
        gfx_text(s, big, tx, y + 36, a, t->text);
    }
    job_btn[0][0] = x + w - 84; job_btn[0][1] = y + 36; job_btn[0][2] = 32; job_btn[0][3] = 30;
    job_btn[1][0] = x + w - 46; job_btn[1][1] = y + 36; job_btn[1][2] = 32; job_btn[1][3] = 30;
    for (k = 0; k < 2; k++) {
        int bx = job_btn[k][0], by = job_btn[k][1];
        if (U.mx >= bx && U.mx < bx + 32 && U.my >= by && U.my < by + 30) gfx_fill_round_rect(s, bx, by, 32, 30, 5, t->face_hover);
    }
    if (job_paused) ug_glyph(s, UG_PLAY, job_btn[0][0] + 7, job_btn[0][1] + 6, 18, t->text);
    else { gfx_fill_rect(s, job_btn[0][0] + 11, job_btn[0][1] + 8, 4, 14, t->text); gfx_fill_rect(s, job_btn[0][0] + 18, job_btn[0][1] + 8, 4, 14, t->text); }
    ug_glyph(s, UG_CLOSE, job_btn[1][0] + 7, job_btn[1][1] + 6, 18, job.cancel ? t->text_dim : t->text);
    yy = y + 78;
    if (!job_fewer) {
        /* গতির ছক */
        gx = tx; gy = yy; gw = w - 32; gh = 84;
        gfx_fill_rect(s, gx, gy, gw, gh, t->field);
        for (k = 1; k < 10; k++) gfx_vline(s, gx + gw * k / 10, gy, gh, ug_mix(t->field, 0xFF3CB043u, 18));
        gfx_hline(s, gx, gy + gh / 2, gw, ug_mix(t->field, 0xFF3CB043u, 18));
        gfx_fill_rect(s, gx, gy, gw * pct / 100, gh, ug_mix(t->field, 0xFF3CB043u, 22));   /* হয়ে যাওয়া অংশ */
        for (k = 0; k <= pct && k <= 100; k++) {
            int bh = (int)(job_hist[k] * (gh - 6) / job_hmax), bx0 = gx + gw * k / 101, bw = gw / 101 + 1;
            if (bh > 0) gfx_fill_rect(s, bx0, gy + gh - bh, bw, bh, 0xFF3CB043u);
        }
        gfx_rect(s, gx, gy, gw, gh, ug_mix(t->field, 0xFF3CB043u, 55));
        if (job_speed > 0) {
            int ly2 = gy + gh - (int)(job_speed * (gh - 6) / job_hmax);
            if (ly2 < gy + 2) ly2 = gy + 2;
            gfx_hline(s, gx, ly2, gw, t->text);
            fmt_bytes(b1, sizeof(b1), (unsigned long long)job_speed);
            snprintf(a, sizeof(a), "Speed: %s/s", b1);
            gfx_text(s, NULL, gx + gw - gfx_text_width(NULL, a) - 6, ly2 - 18 < gy ? ly2 + 2 : ly2 - 18, a, t->text);
        }
        yy = gy + gh + 12;
        snprintf(a, sizeof(a), "Name:  %s", job.cur);
        gfx_set_clip(s, tx, yy, w - 32, 20);
        gfx_text(s, NULL, tx, yy, a, t->text);
        gfx_reset_clip(s);
        if (job_paused) snprintf(a, sizeof(a), "Time remaining:  paused");
        else if (job.total && avg && el >= 1000) {
            fmt_time(b1, sizeof(b1), (long)((job.total - (job.done < job.total ? job.done : job.total)) / avg));
            snprintf(a, sizeof(a), "Time remaining:  About %s", b1);
        } else snprintf(a, sizeof(a), "Time remaining:  Calculating...");
        gfx_text(s, NULL, tx, yy + 22, a, t->text);
        if (job.total) {
            fmt_bytes(b2, sizeof(b2), job.total - (job.done < job.total ? job.done : job.total));
            snprintf(a, sizeof(a), "Items remaining:  %d (%s)", job.items - job.items_done > 0 ? job.items - job.items_done : 0, b2);
        } else snprintf(a, sizeof(a), "Items remaining:  %d", job.items - job.items_done > 0 ? job.items - job.items_done : 0);
        gfx_text(s, NULL, tx, yy + 44, a, t->text);
        yy += 74;
    } else {
        ui_progress(s, tx, yy, w - 32, 10, pct);
        yy += 22;
    }
    gfx_hline(s, x + 1, yy, w - 2, t->dark);
    job_btn[2][0] = tx; job_btn[2][1] = yy + 6; job_btn[2][2] = 140; job_btn[2][3] = 26;
    if (U.mx >= tx && U.mx < tx + 140 && U.my >= yy + 6 && U.my < yy + 32) gfx_fill_round_rect(s, tx - 4, yy + 6, 140, 26, 4, t->face_hover);
    {
        int cx = tx + 4, cy = yy + 15;
        if (job_fewer) { gfx_line(s, cx, cy + 4, cx + 5, cy + 9, t->text); gfx_line(s, cx + 5, cy + 9, cx + 10, cy + 4, t->text); }
        else { gfx_line(s, cx, cy + 8, cx + 5, cy + 3, t->text); gfx_line(s, cx + 5, cy + 3, cx + 10, cy + 8, t->text); }
        gfx_text(s, NULL, tx + 22, yy + 10, job_fewer ? "More details" : "Fewer details", t->text);
    }
}

static int job_height(void) { return job_fewer ? 150 : 300; }

static void job_event(const gfx_event *ev)
{
    int k;
    if (ev->type == GFX_EV_MOUSE_MOVE) { U.mx = ev->x; U.my = ev->y; }
    if (ev->type == GFX_EV_MOUSE_DOWN) {
        U.mx = ev->x; U.my = ev->y;
        for (k = 0; k < 3; k++)
            if (ev->x >= job_btn[k][0] && ev->x < job_btn[k][0] + job_btn[k][2] && ev->y >= job_btn[k][1] && ev->y < job_btn[k][1] + job_btn[k][3]) {
                if (k == 0) job_paused = !job_paused;
                else if (k == 1) { job.cancel = 1; job_paused = 0; }
                else {
                    job_fewer = !job_fewer;
                    if (helper_mode) gfx_set_size(U.w, job_height());
                }
            }
    } else if (ev->type == GFX_EV_KEY && ev->key == GFX_KEY_ESC) { job.cancel = 1; job_paused = 0; }
    else if (ev->type == GFX_EV_KEY && ev->key == ' ') job_paused = !job_paused;
    else if (ev->type == GFX_EV_CLOSE) { job.cancel = 1; job_paused = 0; }
}

/* ---------- ধাপ ৪১ঠ: কাজ আলাদা থ্রেডে, জানালা নিজের থ্রেডে ----------
 * আগে একই থ্রেড ফাইল লিখত আর জানালা আঁকত — ডিস্ক এক লেখায় আটকালে জানালা, Pause, Cancel সব জমে থাকত।
 * এখন গোনা/কপি/সরানো/মোছা/শেষের sync কর্মী থ্রেডে; মূল থ্রেড শুধু আঁকে আর বোতাম শোনে। প্রশ্ন (Replace?) আর ভুলের
 * বার্তা আগের মতোই মূল থ্রেডে, দুই কাজের মাঝে। একসাথে একটাই কর্মী। চেহারা বা নিয়ম কিছু বদলায়নি। */
static pthread_mutex_t job_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t job_cv = PTHREAD_COND_INITIALIZER;
static pthread_t job_worker;
static volatile int job_worker_on, job_worker_done;
static char job_wcur[256];                       /* কর্মীর চলতি ফাইল; মূল থ্রেড আঁকার আগে job.cur-এ নেয় */
static int job_wcur_new;
static int job_rc, job_err;
static int job_guard = -1;                       /* এই কাজে লেখা প্রথম ফাইল — শেষে fsync: ডিস্ক কিছু হারালে EIO */

static int in_worker(void) { return job_worker_on && pthread_equal(pthread_self(), job_worker); }

static void job_name(const char *name)
{
    if (!in_worker()) { snprintf(job.cur, sizeof(job.cur), "%s", name); return; }
    pthread_mutex_lock(&job_mx);
    snprintf(job_wcur, sizeof(job_wcur), "%s", name);
    job_wcur_new = 1;
    pthread_mutex_unlock(&job_mx);
}

static void job_draw(int force)
{
    if (in_worker()) {                           /* ধাপ ৪১ঠ: কর্মী আঁকে না, শুধু Pause মানে */
        while (job_paused && !job.cancel) usleep(20000);
        return;
    }
    pthread_mutex_lock(&job_mx);
    if (job_wcur_new) { snprintf(job.cur, sizeof(job.cur), "%s", job_wcur); job_wcur_new = 0; }
    pthread_mutex_unlock(&job_mx);
    const struct ui_theme *t = ui_theme_get();
    gfx_surface *s;
    U.s = gfx_screen(); U.w = gfx_width(); U.h = gfx_height();   /* ৩৮ঞ: Fewer/More details-এ জানালার মাপ বদলায় */
    s = U.s;
    long now = gfx_ticks_ms(), el;
    int w = 480, h, x, y, pct;
    gfx_event ev;
    if (!job.active) return;
    if (!force && now - job.last < 150 && !job_paused) return;
    job.last = now;
    /* গতির নমুনা (আধা সেকেন্ডে একবার, মসৃণ) */
    if (!job_st) { job_st = now; job_sdone = job.done; }
    else if (now - job_st >= 500) {
        float sp = (float)(job.done - job_sdone) * 1000.0f / (float)(now - job_st);
        job_speed = job_speed > 0 ? job_speed * 0.6f + sp * 0.4f : sp;
        job_st = now;
        job_sdone = job.done;
    }
    pct = job.total ? (int)(job.done * 100 / job.total) : job.items ? job.items_done * 100 / job.items : 0;
    if (pct > 100) pct = 100;
    if (pct < 0) pct = 0;
    if (job_speed > job_hist[pct]) job_hist[pct] = job_speed;
    if (job_speed > job_hmax) job_hmax = job_speed * 1.15f;
    el = now - job.start;
    h = job_height();
    if (helper_mode) {
        static int last_pct = -1;
        char tt[64];
        x = y = 0; w = U.w;
        if (pct != last_pct || force) {          /* শিরোনামে/টাস্কবারে শতাংশ (২৮ছ) */
            snprintf(tt, sizeof(tt), "%d%% complete", pct);
            gfx_set_title(tt);
            last_pct = pct;
        }
        gfx_fill_rect(s, 0, 0, U.w, U.h, t->face);
        job_paint(s, t, 0, 0, U.w, pct, el);
        gfx_present_rect(0, 0, U.w, U.h);
    } else {
        if (w > U.w - 20) w = U.w - 20;
        x = (U.w - w) / 2;
        y = (U.h - h - 30) / 2;
        ui_panel(s, x, y, w, h + 30, t->face, 1);
        gfx_gradient_v(s, x + 3, y + 3, w - 6, 26, t->title_a1, t->title_a2);
        {
            char tt[64];
            snprintf(tt, sizeof(tt), "%d%% complete", pct);
            gfx_text(s, NULL, x + 12, y + 8, tt, t->text);
        }
        gfx_set_clip(s, x + 3, y + 30, w - 6, h);
        gfx_fill_rect(s, x + 3, y + 30, w - 6, h - 3, t->face);
        job_paint(s, t, x, y + 30, w, pct, el);
        gfx_reset_clip(s);
        gfx_present_rect(x, y, w, h + 30);
    }
    while (gfx_poll_event(&ev, 0)) job_event(&ev);   /* কাজের ফাঁকে: Pause, Cancel, Esc, [X], details */
    if (job_paused && !job.cancel) {             /* থামা: কাজ এখানে আটকে থাকে, সময় গোনা হয় না */
        long p0 = gfx_ticks_ms();
        while (job_paused && !job.cancel) {
            if (gfx_poll_event(&ev, 200)) job_event(&ev);
            job.last = 0;
            U.s = gfx_screen(); U.w = gfx_width(); U.h = gfx_height(); s = U.s; h = job_height();
            /* পুনরায় আঁকা (Resume/Cancel-এর চেহারা) */
            if (helper_mode) { gfx_fill_rect(s, 0, 0, U.w, U.h, t->face); job_paint(s, t, 0, 0, U.w, pct, el); gfx_present_rect(0, 0, U.w, U.h); }
            else { gfx_set_clip(s, x + 3, y + 30, w - 6, h); gfx_fill_rect(s, x + 3, y + 30, w - 6, h - 3, t->face); job_paint(s, t, x, y + 30, w, pct, el); gfx_reset_clip(s); gfx_present_rect(x, y, w, h + 30); }
        }
        job.start += gfx_ticks_ms() - p0;
        job_st = 0;
        job_speed = 0;
    }
}
/* fn(a, b) কর্মী থ্রেডে; শেষ না হওয়া পর্যন্ত জানালা সচল। ফল আর errno আগের মতোই ফেরে।
 * থ্রেড না পেলে (বা কাজের প্যানেল না থাকলে) আগের মতো এখানেই। */
struct job_call { int (*fn)(const char *, const char *); const char *a, *b; };
static void *job_thread(void *p)
{
    struct job_call *c = (struct job_call *)p;
    int rc, e;
    pthread_mutex_lock(&job_mx);                 /* মূল থ্রেড job_worker বসানো পর্যন্ত */
    pthread_mutex_unlock(&job_mx);
    errno = 0;
    rc = c->fn(c->a, c->b);
    e = errno;
    pthread_mutex_lock(&job_mx);
    job_rc = rc;
    job_err = e;
    job_worker_done = 1;
    pthread_cond_signal(&job_cv);
    pthread_mutex_unlock(&job_mx);
    return NULL;
}

static int job_run(int (*fn)(const char *, const char *), const char *a, const char *b)
{
    struct job_call c;
    pthread_attr_t at;
    int ok, done = 0;
    if (!job.active || in_worker()) return fn(a, b);
    c.fn = fn; c.a = a; c.b = b;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 8u << 20);    /* remove_tree গভীর ফোল্ডারে ধাপে ১৬ KiB নেয় — মূল স্ট্যাকের সমান */
    pthread_mutex_lock(&job_mx);
    job_worker_done = 0;
    ok = pthread_create(&job_worker, &at, job_thread, &c) == 0;
    job_worker_on = ok;
    pthread_mutex_unlock(&job_mx);
    pthread_attr_destroy(&at);
    if (!ok) return fn(a, b);
    while (!done) {
        struct timespec ts;
        gfx_event ev;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 15000000;
        if (ts.tv_nsec >= 1000000000) { ts.tv_nsec -= 1000000000; ts.tv_sec++; }
        pthread_mutex_lock(&job_mx);
        if (!job_worker_done) pthread_cond_timedwait(&job_cv, &job_mx, &ts);
        done = job_worker_done;
        pthread_mutex_unlock(&job_mx);
        if (done) break;
        while (gfx_poll_event(&ev, 0)) job_event(&ev);
        job_draw(0);
    }
    pthread_join(job_worker, NULL);
    job_worker_on = 0;
    errno = job_err;
    return job_rc;
}

/* কপি সত্যিই ডিস্কে গেছে কিনা (পেছনে লেখার ভুল পরে আসে, ধাপ ৪১ঠ) — লক্ষ্য ডিস্ক খালি হওয়া পর্যন্ত দাঁড়ায় */
static int job_flush(const char *a, const char *b)
{
    (void)a; (void)b;
    if (job_guard < 0) { sync(); return 0; }
    return fsync(job_guard) < 0 ? -1 : 0;
}

static void job_guard_close(void)
{
    if (job_guard >= 0) close(job_guard);
    job_guard = -1;
}

static int job_count(const char *p, const char *unused)
{
    (void)unused;
    count_tree(p, &job.total, &job.items);
    return 0;
}
static int remove_tree(const char *p);
static int phone_count(const char *src, const char *unused);   /* ধাপ ৪১ম */
static int job_remove(const char *p, const char *unused) { (void)unused; return remove_tree(p); }

static void job_begin(const char *verb, char *const *list, int n, const char *to)
{
    int i;
    const char *b;
    memset(&job, 0, sizeof(job));
    job.active = 1;
    job.verb = verb;
    job.top_items = n;
    if (n > 0) {
        snprintf(job.from, sizeof(job.from), "%s", list[0]);
        b = strrchr(job.from, '/');
        if (b && b != job.from) job.from[b - job.from] = '\0';
        else if (b) job.from[1] = '\0';
    }
    snprintf(job.to, sizeof(job.to), "%s", to ? to : "");
    snprintf(job.cur, sizeof(job.cur), "counting...");
    job_reset_graph();                           /* ধাপ ৩৮ঞ */
    job.start = gfx_ticks_ms();
    job_draw(1);
    for (i = 0; i < n; i++) job_run(is_phone(list[i]) ? phone_count : job_count, list[i], NULL);   /* ধাপ ৪১ঠ; ৪১ম: ফোন */
    job.start = gfx_ticks_ms();
    job_draw(1);
}

static void job_end(void)
{
    job.active = 0;
    job_guard_close();                           /* ধাপ ৪১ঠ */
    ui_redraw(&U);
}

static int remove_tree(const char *p)
{
    struct stat st;
    if (job.active) {                            /* ধাপ ২৭ক-৩ */
        if (job.cancel) { errno = ECANCELED; return -1; }
        job.items_done++;
        job_draw(0);
    }
    if (lstat(p, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(p);
        struct dirent *de;
        char names[64][256];
        int n, i, more = 1, rc = 0;
        /* ধাপে ধাপে: একবারে ৬৪টা নাম পড়ে মোছা (মুছতে মুছতে readdir নয়) */
        while (more && d) {
            n = 0;
            rewinddir(d);
            while ((de = readdir(d)) && n < 64) {
                if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
                snprintf(names[n++], 256, "%s", de->d_name);
            }
            more = n > 0;
            for (i = 0; i < n; i++) {
                char c[700];
                join(c, sizeof(c), p, names[i]);
                if (remove_tree(c) < 0) { rc = -1; more = 0; }
            }
        }
        if (d) closedir(d);
        if (rc < 0) return -1;
        return rmdir(p);
    }
    return unlink(p);
}

/* ধাপ ২৪ঘ: কপি চলার সময় নিচের status বারে অগ্রগতি (উইন্ডো "আটকে" না দেখায়) */
static long copy_last_draw;
static unsigned long long copy_done_total;

static void copy_progress(const char *name, unsigned long long done, unsigned long long size)
{
    char t[300];
    long now = gfx_ticks_ms();
    if (job.active) {                            /* ধাপ ২৭ক-৩: বড় প্যানেল */
        job_name(name);
        job_draw(0);
        return;
    }
    if (now - copy_last_draw < 250) return;
    copy_last_draw = now;
    if (size) snprintf(t, sizeof(t), "Copying %.60s ... %llu of %llu KB (%llu%%)", name, done / 1024, size / 1024,
                       done * 100 / size);
    else snprintf(t, sizeof(t), "Copying %.60s ...", name);
    ui_statusbar(U.s, 0, U.h - STATUS_H, U.w, STATUS_H, t);
    gfx_present_rect(0, U.h - STATUS_H, U.w, STATUS_H);
}

static int copy_file(const char *src, const char *dst)
{
    int in = open(src, O_RDONLY), out;
    static char *buf;
    const size_t bsz = 256 * 1024;                   /* ধাপ ২৪ঘ: বড় বাফার = কম, বড় লেখা */
    ssize_t n;
    struct stat st;
    unsigned long long done = 0;
    const char *base = strrchr(src, '/');
    base = base ? base + 1 : src;
    if (!buf) buf = (char *)malloc(bsz);
    if (!buf || in < 0) { if (in >= 0) close(in); return -1; }
    if (fstat(in, &st) != 0) { st.st_mode = 0644; st.st_size = 0; }
    out = open(dst, O_WRONLY | O_CREAT | O_TRUNC, (st.st_mode & 0777) | 0200);
    if (out < 0) { close(in); return -1; }
    if (job_guard < 0) job_guard = dup(out);         /* ধাপ ৪১ঠ: শেষে job_flush() এটা দিয়ে ভুল দেখে */
    copy_progress(base, 0, (unsigned long long)st.st_size);
    while ((n = read(in, buf, bsz)) > 0) {
        if (job.cancel) { errno = ECANCELED; n = -1; break; }   /* ধাপ ২৭ক-৩ */
        {
            /* ধাপ ৩৭ড: আধা লেখা হলে বাকিটা আবার — তখন কার্নেল আসল কারণ বলে (জায়গা নেই ENOSPC / ফাইল খুব বড়
             * EFBIG / EIO); কিছুই না লিখলে তবেই "জায়গা নেই" (২৮ছ-এর মতো)। আগে যেকোনো আধা লেখাই "জায়গা নেই" ছিল। */
            ssize_t w, put = 0;
            while (put < n) {
                w = write(out, buf + put, (size_t)(n - put));
                if (w < 0) break;
                if (w == 0) { errno = ENOSPC; w = -1; break; }
                put += w;
            }
            if (put != n) { n = -1; break; }
        }
        done += (unsigned long long)n;
        copy_done_total += (unsigned long long)n;
        job.done += (unsigned long long)n;
        copy_progress(base, done, (unsigned long long)st.st_size);
    }
    {
        int e = errno;
        close(in);
        if (close(out) != 0 && n >= 0) { e = errno; n = -1; }   /* ধাপ ২৭ক-৩: লেখার ভুল close-এ আসতে পারে */
        if (n < 0) unlink(dst);                  /* অর্ধেক-লেখা ফাইল রাখা নয় */
        errno = e;
    }
    if (job.active) job.items_done++;
    if (n >= 0 && rozlock_is_protected(src)) rozlock_protect(dst, 1);   /* ধাপ ১৯ছ: লক-ফাইলের কপিও মোছা-রোধী */
    return n < 0 ? -1 : 0;
}

static int pc_fail(const char *name, const char *why);

static int copy_tree(const char *src, const char *dst)
{
    struct stat st;
    if (stat(src, &st) != 0) return -1;
    if (S_ISDIR(st.st_mode)) {
        DIR *d;
        struct dirent *de;
        int rc = 0, e = 0;
        if (!strncmp(dst, src, strlen(src)) && (dst[strlen(src)] == '/' || !dst[strlen(src)])) {
            errno = EINVAL;                      /* নিজের ভেতরে নিজেকে কপি নয় */
            return -1;
        }
        if (mkdir(dst, 0755) != 0 && errno != EEXIST) return -1;
        if (job.active) job.items_done++;        /* ধাপ ২৭ক-৩ */
        d = opendir(src);
        if (!d) return -1;
        for (;;) {
            char a[700], b[700];
            errno = 0;
            if (!(de = readdir(d))) {            /* ধাপ ৪২ap: পড়ার ভুল মানে তালিকা অর্ধেক — কপি সফল নয়, Move উৎস মোছে না */
                if (errno) {
                    const char *n = strrchr(src, '/');
                    rc = pc_fail(n ? n + 1 : src, "some names in this folder cannot be read (I/O error).\nThe copy is not complete.");
                    e = errno;
                }
                break;
            }
            if (job.cancel) { rc = -1; e = ECANCELED; break; }
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            join(a, sizeof(a), src, de->d_name);
            join(b, sizeof(b), dst, de->d_name);
            if (copy_tree(a, b) < 0) { rc = -1; e = errno; if (job.cancel || e == EIO || e == ENOSPC) break; }
        }
        closedir(d);
        if (rc) errno = e;
        return rc;
    }
    return copy_file(src, dst);
}

/* ---------- ধাপ ৪১ম: ফোন থেকে আর ফোনে কপি — কপির জানালা (files --paste) নিজে ফোনটা খোলে ----------
 * job_run-এর কর্মী থ্রেডে চলে; অগ্রগতি, Pause আর Cancel অন্য কপির মতোই। ফোন থেকে কিছু মোছা হয় না। */
static struct mtp *pc_m;
static char pc_err[300];                         /* খালি না হলে strerror(errno)-এর বদলে এটা দেখানো */
static struct mtp_obj pc_dst;                    /* ফোনের গন্তব্য ফোল্ডার */
static char pc_dst_path[512], **pc_names;
static int pc_nnames, pc_bad;
static unsigned long long pc_was;
struct pcget { const char *dst; int count; };

static int pc_fail(const char *name, const char *why)
{
    snprintf(pc_err, sizeof(pc_err), "%.120s%s%s", name, name[0] ? ": " : "", why);
    errno = EIO;
    return -1;
}

static int pc_open(void)
{
    char err[200];
    int i;
    if (pc_m && !mtp_ok(pc_m)) { mtp_close(pc_m); pc_m = NULL; }
    if (!pc_m) pc_dst_path[0] = '\0';           /* নতুন সংযোগে ফোল্ডারের নম্বর বদলায় */
    for (i = 0; !pc_m && i < 600; i++) {         /* Files হয়তো এখনো তালিকা পড়ছে: একটু অপেক্ষা */
        if (job.cancel) { errno = ECANCELED; return -1; }
        pc_m = mtp_open(err, sizeof(err));
        if (pc_m) break;
        if (!strstr(err, "another program")) return pc_fail("", err);
        if (i == 5) job_name("waiting for the phone...");
        usleep(200000);
    }
    return pc_m ? 0 : pc_fail("", "another program is using the phone");
}

static void pc_close(void)
{
    int i;
    for (i = 0; i < pc_nnames; i++) free(pc_names[i]);
    free(pc_names);
    pc_names = NULL;
    pc_nnames = 0;
    pc_dst_path[0] = '\0';
    if (pc_m) mtp_close(pc_m);
    pc_m = NULL;
}

static int pc_prog(void *c, uint64_t done, uint64_t total)
{
    (void)c; (void)total;
    if (done > pc_was) { job.done += done - pc_was; pc_was = done; }
    job_draw(0);                                 /* কর্মী থ্রেডে: Pause মানা; নইলে আঁকা */
    return job.cancel;
}

static int pc_get_file(const struct mtp_obj *o, const char *dst)
{
    char name[256];
    int fd, r;
    mtp_safe_name(o->name, name, sizeof(name));
    copy_progress(name, 0, o->size);
    fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return pc_fail(name, strerror(errno));
    if (job_guard < 0) job_guard = dup(fd);
    pc_was = 0;
    mtp_set_progress(pc_m, pc_prog, NULL);
    r = mtp_get(pc_m, o, fd);
    mtp_set_progress(pc_m, NULL, NULL);
    if (r) pc_fail(name, mtp_error(pc_m));
    if (close(fd) != 0 && !r) r = pc_fail(name, strerror(errno));
    if (r) { unlink(dst); if (job.cancel) errno = ECANCELED; return -1; }
    if (o->mtime) { struct utimbuf u; u.actime = u.modtime = o->mtime; utime(dst, &u); }
    if (job.active) job.items_done++;
    return 0;
}

static int pc_get_cb(void *ctx, const struct mtp_obj *o)
{
    struct pcget *g = (struct pcget *)ctx, sub;
    char p[1024], name[256];
    if (job.cancel) return -1;
    if (g->count) {
        job.items++;
        job.total += o->size;
        sub = *g;
        return o->is_dir ? mtp_list(pc_m, pc_dst.storage, o->handle, pc_get_cb, &sub) : 0;
    }
    mtp_safe_name(o->name, name, sizeof(name));
    if (strlen(g->dst) + strlen(name) + 2 > sizeof(p)) { pc_fail(name, "the path is too long"); pc_bad++; return 0; }
    join(p, sizeof(p), g->dst, name);
    if (o->is_dir) {
        if (mkdir(p, 0755) != 0 && errno != EEXIST) return pc_fail(name, strerror(errno));
        job.items_done++;
        sub.dst = p;
        sub.count = 0;
        return mtp_list(pc_m, pc_dst.storage, o->handle, pc_get_cb, &sub);
    }
    if (pc_get_file(o, p) != 0) {                /* একটা ফাইল না এলে বাকিগুলো চলে; সংযোগ বা ডিস্কের সমস্যা হলে নয় */
        pc_bad++;
        if (job.cancel || !mtp_ok(pc_m) || strstr(pc_err, "cannot write")) return -1;
    }
    return 0;
}

static int phone_count(const char *src, const char *unused)
{
    struct mtp_obj *o = &pc_dst;                 /* storage এখানেই থাকে (নিচের তালিকায় লাগে) */
    struct pcget g;
    (void)unused;
    if (pc_open() < 0) return -1;
    if (mtp_find(pc_m, ph_sub(src), o) < 0) return pc_fail("", mtp_error(pc_m));
    g.dst = "";
    g.count = 1;
    job.items++;
    job.total += o->size;
    return o->is_dir ? mtp_list(pc_m, o->storage, o->handle, pc_get_cb, &g) : 0;
}

static int phone_get(const char *src, const char *dst)
{
    static struct mtp_obj o;
    struct pcget g;
    int r;
    pc_err[0] = '\0';
    pc_bad = 0;
    if (pc_open() < 0) return -1;
    if (mtp_find(pc_m, ph_sub(src), &o) < 0) return pc_fail("", mtp_error(pc_m));
    pc_dst.storage = o.storage;
    if (!o.is_dir) return pc_get_file(&o, dst);
    if (mkdir(dst, 0755) != 0 && errno != EEXIST) return pc_fail("", strerror(errno));
    job.items_done++;
    g.dst = dst;
    g.count = 0;
    r = mtp_list(pc_m, o.storage, o.handle, pc_get_cb, &g);
    if (r < 0 && !pc_err[0]) pc_fail("", mtp_error(pc_m));
    if (job.cancel) { errno = ECANCELED; return -1; }
    return r || pc_bad ? -1 : 0;
}

static int pc_name_cb(void *c, const struct mtp_obj *o)
{
    char **v;
    (void)c;
    if (job.cancel) return -1;
    if (pc_nnames % 256 == 0) {
        if (!(v = (char **)realloc(pc_names, (size_t)(pc_nnames + 256) * sizeof(char *)))) return -1;
        pc_names = v;
    }
    if ((pc_names[pc_nnames] = strdup(o->name)) != NULL) pc_nnames++;
    return 0;
}

/* ফেরত 0 = গেছে, 1 = ওই নামে ফোনে আগেই আছে (বদলানো নয়), -1 = ভুল। dst = গন্তব্য ফোল্ডার */
static int phone_put(const char *src, const char *dst)
{
    const char *b = strrchr(src, '/');
    struct stat st;
    int fd, r, i;
    b = b ? b + 1 : src;
    pc_err[0] = '\0';
    if (stat(src, &st) != 0) return pc_fail(b, strerror(errno));
    if (S_ISDIR(st.st_mode)) return pc_fail(b, "folders cannot be sent to a phone yet, only files");
    if (pc_open() < 0) return -1;
    if (strcmp(pc_dst_path, dst)) {              /* গন্তব্যের নামগুলো একবারই পড়া */
        for (i = 0; i < pc_nnames; i++) free(pc_names[i]);
        pc_nnames = 0;
        if (mtp_find(pc_m, ph_sub(dst), &pc_dst) < 0) return pc_fail("", mtp_error(pc_m));
        if (mtp_list(pc_m, pc_dst.storage, pc_dst.handle, pc_name_cb, NULL) != 0) return pc_fail("", mtp_error(pc_m));
        snprintf(pc_dst_path, sizeof(pc_dst_path), "%s", dst);
        mtp_names_checked(pc_m, 1);
    }
    for (i = 0; i < pc_nnames; i++) if (!strcasecmp(pc_names[i], b)) return 1;
    fd = open(src, O_RDONLY);
    if (fd < 0) return pc_fail(b, strerror(errno));
    copy_progress(b, 0, (unsigned long long)st.st_size);
    pc_was = 0;
    mtp_set_progress(pc_m, pc_prog, NULL);
    r = mtp_put(pc_m, pc_dst.storage, pc_dst.handle, b, fd, (uint64_t)st.st_size, st.st_mtime);
    mtp_set_progress(pc_m, NULL, NULL);
    close(fd);
    if (r) { pc_fail(b, mtp_error(pc_m)); if (job.cancel && !strcmp(mtp_error(pc_m), "stopped")) errno = ECANCELED; return -1; }
    if (job.active) job.items_done++;
    return 0;
}

/* ধাপ ১৫ক: আগে rename() (সঙ্গে সঙ্গে, ফোল্ডারও); অন্য ফাইলসিস্টেমে হলে কপি করে পুরোনোটা মোছা */
static int move_path(const char *a, const char *b)
{
    if (rename(a, b) == 0) return 0;
    if (errno != EXDEV && errno != ENOSYS) return -1;
    {
        /* ধাপ ৪১ঠ: উৎস মোছার আগে কপি ডিস্কে পৌঁছানো নিশ্চিত (mv-এর মতো) — নইলে মাঝপথে খোলা পেনড্রাইভে দুটোই যেত */
        int rc = copy_tree(a, b), e;
        if (rc == 0) rc = job_flush(NULL, NULL);
        e = errno;
        if (!job.active) job_guard_close();
        errno = e;
        if (rc != 0) return -1;
    }
    return remove_tree(a);
}

static void do_new(int folder)
{
    char name[256], p[700];
    snprintf(name, sizeof(name), "%s", folder ? "New folder" : "untitled.c");
    if (!ui_inputbox(folder ? "New folder" : "New file", "Name:", name, sizeof(name)) || !name[0]) return;
    join(p, sizeof(p), cwd, name);
    if (access(p, F_OK) == 0) { ui_msgbox("Files", "That name is already used.", UI_MB_OK | UI_MB_ERROR); return; }
    if (folder ? mkdir(p, 0755) : (close(open(p, O_WRONLY | O_CREAT, 0644)), access(p, F_OK))) {
        char m[600];
        snprintf(m, sizeof(m), "Cannot create %s:\n%s", name, strerror(errno));
        ui_msgbox("Files", m, UI_MB_OK | UI_MB_ERROR);
        return;
    }
    read_dir(name);
}

static void do_rename(void)
{
    char name[256], a[700], b[700];
    if (sel < 0) return;
    if (E[sel].locked) {                         /* ধাপ ১৯ছ */
        ui_msgbox("Rename", "A locked folder cannot be renamed.\nUnlock it first.", UI_MB_OK | UI_MB_WARN);
        return;
    }
    snprintf(name, sizeof(name), "%s", E[sel].name);
    if (!ui_inputbox("Rename", "New name:", name, sizeof(name)) || !name[0] || !strcmp(name, E[sel].name)) return;
    join(a, sizeof(a), cwd, E[sel].name);
    join(b, sizeof(b), cwd, name);
    if (access(b, F_OK) == 0) { ui_msgbox("Rename", "That name is already used.", UI_MB_OK | UI_MB_ERROR); return; }
    if (move_path(a, b) != 0) {
        char m[600];
        snprintf(m, sizeof(m), "Cannot rename:\n%s", strerror(errno));
        ui_msgbox("Rename", m, UI_MB_OK | UI_MB_ERROR);
        return;
    }
    read_dir(name);
}

/* ধাপ ২৮চ-১: "Rename all" — নাম+সংখ্যা (Images-এর মতো): শেষের অঙ্কগুলো = ঘর (Habib#000 →
 * Habib#001, #002 …; সংখ্যা ০ হলে ১ থেকে, নইলে সেখান থেকে; অঙ্ক না থাকলে ৩ ঘর)। একাধিক বাছাই
 * থাকলে সেগুলো, নইলে ফোল্ডারের সব ফাইল — এখনকার সাজানোর ক্রমে; ফোল্ডার আর তালাবন্ধ বাদ।
 * এক্সটেনশন থাকে। আগে অস্থায়ী নামে, তারপর আসল নামে; বাইরের ফাইলের নামের সাথে মিললে কিছুই নয়। */
static void rename_all(void)
{
    char pat[200], title[100], pre[200], m[700], (*newp)[700] = NULL, (*tmpp)[700] = NULL, (*oldp)[700] = NULL;
    int *idx, n = 0, i, j, width = 3, start = 1, bad = 0, done = 0, multi = marked_count() > 1;
    size_t L;
    idx = (int *)malloc((size_t)(ne ? ne : 1) * sizeof(int));
    if (!idx) return;
    for (i = 0; i < ne; i++)
        if ((!multi || mk[i]) && !E[i].isdir && !E[i].locked) idx[n++] = i;
    if (!n) { free(idx); ui_msgbox("Rename all", "There are no files to rename here (folders are not renamed).", UI_MB_OK | UI_MB_INFO); return; }
    snprintf(title, sizeof(title), "Rename %d files (%s)", n, multi ? "the selected ones" : "all in this folder");
    pat[0] = 0;
    if (!ui_inputbox(title, "New name (zeros = digits, Habib#000 = Habib#001, #002 ...):", pat, sizeof(pat)) || !pat[0]) {
        free(idx);
        return;
    }
    if (strchr(pat, '/')) { free(idx); ui_msgbox("Rename all", "A name cannot contain '/'.", UI_MB_OK | UI_MB_ERROR); return; }
    L = strlen(pat);
    j = (int)L;
    while (j > 0 && pat[j - 1] >= '0' && pat[j - 1] <= '9') j--;
    snprintf(pre, sizeof(pre), "%.*s", j, pat);
    if (j < (int)L) { width = (int)L - j; start = atoi(pat + j); if (start <= 0) start = 1; }
    newp = malloc((size_t)n * sizeof(*newp));
    tmpp = malloc((size_t)n * sizeof(*tmpp));
    oldp = malloc((size_t)n * sizeof(*oldp));
    if (!newp || !tmpp || !oldp) goto out;
    for (i = 0; i < n; i++) {
        const char *dot = strrchr(E[idx[i]].name, '.');
        char nm[300];
        if (dot == E[idx[i]].name) dot = NULL;              /* ".bashrc" — পুরোটা নাম */
        join(oldp[i], sizeof(oldp[i]), cwd, E[idx[i]].name);
        snprintf(nm, sizeof(nm), "%s%0*d%s", pre, width, start + i, dot ? dot : "");
        join(newp[i], sizeof(newp[i]), cwd, nm);
        snprintf(nm, sizeof(nm), ".rozren-%d-%d", (int)getpid(), i);
        join(tmpp[i], sizeof(tmpp[i]), cwd, nm);
    }
    for (i = 0; i < n; i++) {
        if (access(newp[i], F_OK) == 0) {
            int k, mine = 0;
            for (k = 0; k < n; k++) if (!strcmp(oldp[k], newp[i])) mine = 1;
            if (!mine) {
                snprintf(m, sizeof(m), "\"%s\" already exists in this folder.\nNothing was renamed - choose another name.",
                         strrchr(newp[i], '/') + 1);
                ui_msgbox("Rename all", m, UI_MB_OK | UI_MB_ERROR);
                goto out;
            }
        }
    }
    for (i = 0; i < n; i++) if (rename(oldp[i], tmpp[i]) != 0) { bad = i + 1; break; }
    if (bad) {
        int e = errno;
        for (i = 0; i < bad - 1; i++) rename(tmpp[i], oldp[i]);
        snprintf(m, sizeof(m), "Cannot rename %s:\n%s\nNothing was renamed.", strrchr(oldp[bad - 1], '/') + 1, strerror(e));
        ui_msgbox("Rename all", m, UI_MB_OK | UI_MB_ERROR);
        goto out;
    }
    for (i = 0; i < n; i++) if (rename(tmpp[i], newp[i]) == 0) done++;
    sync();
    snprintf(status_msg, sizeof(status_msg), done == n ? "Renamed %d files: %s ... %s" : "Renamed %d files - some failed (%s ... %s)",
             done, strrchr(newp[0], '/') + 1, strrchr(newp[n - 1], '/') + 1);
    read_dir(strrchr(newp[0], '/') + 1);
out:
    free(idx); free(newp); free(tmpp); free(oldp);
}

/* ধাপ ২৭ক-৩: বাছাই করা সব (না থাকলে এখনকার একটা) — পুরো পথ, malloc করা তালিকা */
static int selected_paths(char ***out)
{
    int i, n = 0, cnt = marked_count();
    char **v;
    if (!cnt && sel >= 0 && sel < ne) { mark_only(sel); cnt = 1; }
    if (!cnt) return 0;
    v = (char **)calloc((size_t)cnt, sizeof(char *));
    if (!v) return 0;
    for (i = 0; i < ne && n < cnt; i++) {
        char p[700];
        if (!mk[i]) continue;
        join(p, sizeof(p), cwd, E[i].name);
        v[n] = strdup(p);
        if (v[n]) n++;
    }
    *out = v;
    return n;
}

static void free_paths(char **v, int n)
{
    int i;
    for (i = 0; i < n; i++) free(v[i]);
    free(v);
}

/* ধাপ ৩৬ট: Trash-এর ফোল্ডার (main-এ ভরা) */
static char trash_files[500], trash_info[500];
static int in_trash(void) { return trash_files[0] && !strcmp(cwd, trash_files); }
static int permanent_delete(void);

/* ধাপ ৩৬ট: Delete = Trash-এ (Trash-এর ভেতরে বা Shift+Delete = আগের মতো চিরতরে) */
static void do_delete(void)
{
    char m[600], **v = NULL;
    int n, i, ok = 0, k, asked_all = 0;
    if (sel < 0 && !marked_count()) return;
    if (in_trash() || (U.mods & GFX_MOD_SHIFT) || !trash_files[0]) { permanent_delete(); return; }
    for (i = 0; i < ne; i++) {
        if ((mk[i] || (i == sel && !marked_count())) && E[i].locked) {
            ui_msgbox("Delete", "A locked folder cannot be deleted.\nUnlock it first.", UI_MB_OK | UI_MB_WARN);
            return;
        }
    }
    n = selected_paths(&v);
    if (!n) return;
    if (n == 1) {
        for (k = 0; k < ne && !mk[k]; k++) {}
        snprintf(m, sizeof(m), "Move \"%s\" to the Trash?\n\n(You can restore it from the Trash.\nShift+Delete deletes for ever.)",
                 k < ne ? E[k].name : "");
    } else {
        snprintf(m, sizeof(m), "Move these %d items to the Trash?\n\n(You can restore them from the Trash.\nShift+Delete deletes for ever.)", n);
    }
    if (ui_msgbox("Delete", m, UI_MB_YESNO | UI_MB_QUESTION) != UI_YES) { free_paths(v, n); return; }
    for (i = 0; i < n; i++) {
        const char *b = strrchr(v[i], '/');
        if (ui_trash_put(v[i]) == 0) { ok++; continue; }
        if (!asked_all) {                        /* অন্য ড্রাইভ (USB) — সেখানে Trash নেই */
            snprintf(m, sizeof(m), "\"%s\" cannot go to the Trash\n(%s).\n\nDelete it for ever instead?",
                     b ? b + 1 : v[i], errno == EXDEV ? "it is on another drive" : strerror(errno));
            if (ui_msgbox("Delete", m, UI_MB_YESNO | UI_MB_WARN) != UI_YES) break;
            asked_all = 1;
        }
        if (remove_tree(v[i]) != 0) {
            snprintf(m, sizeof(m), "Cannot delete %s:\n%s", b ? b + 1 : v[i], strerror(errno));
            ui_msgbox("Delete", m, UI_MB_OK | UI_MB_ERROR);
            break;
        }
        ok++;
    }
    snprintf(status_msg, sizeof(status_msg), "Moved %d item%s to the Trash", ok, ok == 1 ? "" : "s");
    free_paths(v, n);
    {
        int keep = sel;
        read_dir(NULL);
        sel = keep < ne ? keep : ne - 1;
        mark_only(sel);
        anchor = sel;
    }
}

/* ধাপ ৩৬ট: Trash থেকে ফেরত */
static void do_restore(void)
{
    char **v = NULL, dest[700], m[800];
    int n, i, ok = 0;
    if (!in_trash()) return;
    n = selected_paths(&v);
    for (i = 0; i < n; i++) {
        const char *b = strrchr(v[i], '/');
        if (ui_trash_restore(b ? b + 1 : v[i], dest, sizeof(dest)) == 0) ok++;
        else {
            snprintf(m, sizeof(m), "Cannot restore %s:\n%s", b ? b + 1 : v[i], strerror(errno));
            ui_msgbox("Restore", m, UI_MB_OK | UI_MB_ERROR);
            break;
        }
    }
    if (ok == 1 && n == 1) snprintf(status_msg, sizeof(status_msg), "Restored to %s", dest);
    else snprintf(status_msg, sizeof(status_msg), "Restored %d item%s", ok, ok == 1 ? "" : "s");
    free_paths(v, n);
    read_dir(NULL);
}

/* ধাপ ৩৬ট: Trash খালি করা (সব চিরতরে) */
static void empty_trash(void)
{
    DIR *d;
    struct dirent *e;
    char m[200];
    int n = 0, bad = 0;
    if (!trash_files[0]) return;
    if (!ui_trash_count()) { ui_msgbox("Empty Trash", "The Trash is already empty.", UI_MB_OK | UI_MB_INFO); return; }
    snprintf(m, sizeof(m), "Delete everything in the Trash (%d item%s) for ever?", ui_trash_count(), ui_trash_count() == 1 ? "" : "s");
    if (ui_msgbox("Empty Trash", m, UI_MB_YESNO | UI_MB_WARN) != UI_YES) return;
    for (;;) {                                   /* মুছতে মুছতে readdir নয় — একটা করে নাম নিয়ে আবার খোলা */
        char name[256] = "", p[800];
        if (!(d = opendir(trash_files))) break;
        while ((e = readdir(d))) if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) { snprintf(name, sizeof(name), "%s", e->d_name); break; }
        closedir(d);
        if (!name[0]) break;
        snprintf(p, sizeof(p), "%s/%s", trash_files, name);
        if (remove_tree(p) != 0) { bad++; break; }
        ui_trash_forget(name);
        n++;
    }
    if ((d = opendir(trash_info))) {             /* জিনিস ছাড়া পড়ে থাকা info */
        char names[64][256];
        int k = 0, i;
        while ((e = readdir(d)) && k < 64) if (strstr(e->d_name, ".trashinfo")) snprintf(names[k++], 256, "%s", e->d_name);
        closedir(d);
        for (i = 0; i < k; i++) {
            char p[800], f[800];
            struct stat st;
            snprintf(f, sizeof(f), "%s/%.*s", trash_files, (int)(strlen(names[i]) - 10), names[i]);
            snprintf(p, sizeof(p), "%s/%s", trash_info, names[i]);
            if (lstat(f, &st) != 0) unlink(p);
        }
    }
    if (bad) ui_msgbox("Empty Trash", "Some items could not be deleted\n(a locked folder inside?).", UI_MB_OK | UI_MB_WARN);
    snprintf(status_msg, sizeof(status_msg), "Deleted %d item%s for ever", n, n == 1 ? "" : "s");
    if (in_trash()) read_dir(NULL);
}

/* আগের Delete — এখন Trash-এর ভেতরে আর Shift+Delete-এ (চিরতরে) */
static int permanent_delete(void)
{
    char m[600], **v = NULL;
    int n, i, ok = 0, k;
    if (sel < 0 && !marked_count()) return 0;
    for (i = 0; i < ne; i++) {
        if ((mk[i] || (i == sel && !marked_count())) && E[i].locked) {   /* ধাপ ১৯ছ */
            ui_msgbox("Delete", "A locked folder cannot be deleted.\nUnlock it first.", UI_MB_OK | UI_MB_WARN);
            return 0;
        }
    }
    n = selected_paths(&v);
    if (!n) return 0;
    if (n == 1) {
        for (k = 0; k < ne && !mk[k]; k++) {}
        snprintf(m, sizeof(m), k < ne && E[k].isdir ? "Delete the folder \"%s\"\nand everything in it for ever?" : "Delete \"%s\" for ever?",
                 k < ne ? E[k].name : "");
    } else {
        snprintf(m, sizeof(m), "Delete these %d items for ever\n(folders with everything in them)?", n);
    }
    if (ui_msgbox("Delete", m, UI_MB_YESNO | UI_MB_WARN) != UI_YES) { free_paths(v, n); return 0; }
    job_begin("Deleting", v, n, NULL);
    for (i = 0; i < n; i++) {
        const char *b = strrchr(v[i], '/');
        snprintf(job.cur, sizeof(job.cur), "%s", b ? b + 1 : v[i]);
        if (job_run(job_remove, v[i], NULL) != 0) {   /* ধাপ ৪১ঠ */
            if (job.cancel) break;
            if (errno == EPERM) snprintf(m, sizeof(m), "Cannot delete everything:\nthere is a locked folder inside.\nUnlock it first.");
            else snprintf(m, sizeof(m), "Cannot delete %s:\n%s", b ? b + 1 : v[i], strerror(errno));
            ui_msgbox("Delete", m, UI_MB_OK | UI_MB_ERROR);
            break;
        }
        if (in_trash()) ui_trash_forget(b ? b + 1 : v[i]);   /* ধাপ ৩৬ট: তার info-ও */
        ok++;
    }
    job_end();
    if (job.cancel) snprintf(status_msg, sizeof(status_msg), "Stopped - deleted %d of %d", ok, n);
    else snprintf(status_msg, sizeof(status_msg), "Deleted %d item%s", ok, ok == 1 ? "" : "s");
    free_paths(v, n);
    {
        int keep = sel;
        read_dir(NULL);
        sel = keep < ne ? keep : ne - 1;
        mark_only(sel);
        anchor = sel;
    }
    return ok;
}

/* ধাপ ২৮ক: ভাগ করা clipboard — /tmp/.rozfiles-clip: প্রথম লাইন "copy" বা "cut", তারপর
 * প্রতি লাইনে একটা পুরো পথ। ডেস্কটপ (rozwm), Files আর Images একই ফাইল পড়ে-লেখে, তাই
 * এক জায়গায় Copy করে অন্য জায়গায় Paste করা যায়। */
#define CLIP_FILE "/tmp/.rozfiles-clip"
/* ধাপ ৩৩ঞ: files --paste-list (Drag and drop) একই নিয়মের অন্য ফাইল পড়ে — ভাগ করা clipboard অক্ষত */
static const char *clip_file = CLIP_FILE;
static long clip_mtime = -1;

static void clip_save(void)
{
    FILE *f = roz_private(clip_file);
    int i;
    struct stat st;
    if (!f) return;
    fprintf(f, "%s\n", clip_cut ? "cut" : "copy");
    for (i = 0; i < nclip; i++) fprintf(f, "%s\n", clipv[i]);
    fclose(f);
    if (stat(clip_file, &st) == 0) clip_mtime = (long)st.st_mtime;
}

/* অন্য প্রোগ্রাম বদলালে আবার পড়া (না থাকলে খালি) */
static void clip_load(void)
{
    struct stat st;
    FILE *f;
    char line[700];
    int cap = 0;
    if (stat(clip_file, &st) < 0) {
        if (clip_mtime != -1 || nclip) {
            free_paths(clipv, nclip);
            clipv = NULL;
            nclip = 0;
            clip_path[0] = '\0';
        }
        clip_mtime = -1;
        return;
    }
    if ((long)st.st_mtime == clip_mtime) return;
    clip_mtime = (long)st.st_mtime;
    f = fopen(clip_file, "r");
    if (!f) return;
    free_paths(clipv, nclip);
    clipv = NULL;
    nclip = 0;
    clip_path[0] = '\0';
    clip_cut = 0;
    if (fgets(line, sizeof(line), f)) clip_cut = !strncmp(line, "cut", 3);
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) continue;
        if (nclip >= cap) {
            char **nv;
            cap = cap ? cap * 2 : 16;
            nv = (char **)realloc(clipv, (size_t)cap * sizeof(char *));
            if (!nv) break;
            clipv = nv;
        }
        clipv[nclip] = strdup(line);
        if (!clipv[nclip]) break;
        nclip++;
    }
    fclose(f);
    if (nclip) snprintf(clip_path, sizeof(clip_path), "%s", clipv[0]);
}

static void clip_clear(void)
{
    free_paths(clipv, nclip);
    clipv = NULL;
    nclip = 0;
    clip_path[0] = '\0';
    unlink(clip_file);
    clip_mtime = -1;
}

static void do_copy(int cut)
{
    int i, n;
    if (sel < 0 && !marked_count()) return;
    for (i = 0; i < ne && cut; i++) {
        if ((mk[i] || (i == sel && !marked_count())) && E[i].locked) {   /* ধাপ ১৯ছ: সরানো নয় (কপি চলে — কপিও লক থাকে) */
            ui_msgbox("Cut", "A locked folder cannot be moved.\nUnlock it first, or use Copy.", UI_MB_OK | UI_MB_WARN);
            return;
        }
    }
    free_paths(clipv, nclip);
    clipv = NULL;
    nclip = 0;
    n = selected_paths(&clipv);
    if (!n) return;
    nclip = n;
    snprintf(clip_path, sizeof(clip_path), "%s", clipv[0]);
    clip_cut = cut;
    clip_save();                                 /* ধাপ ২৮ক: ডেস্কটপ/Images-ও দেখবে */
    if (n == 1) {
        const char *b = strrchr(clipv[0], '/');
        snprintf(status_msg, sizeof(status_msg), "%s %s - now Paste (Ctrl+V) in another folder", cut ? "Cut" : "Copied",
                 b ? b + 1 : clipv[0]);
    } else {
        snprintf(status_msg, sizeof(status_msg), "%s %d items - now Paste (Ctrl+V) in another folder", cut ? "Cut" : "Copied", n);
    }
}

static void do_paste(void)
{
    char dst[700], name[256], m[900], first[256] = "";
    const char *b;
    int rc = 0, i, done = 0, skipped = 0, stop = 0, ph_to;
    long t0;
    clip_load();                                 /* ধাপ ২৮ক: হয়তো ডেস্কটপ বা Images-এ কপি করা */
    if (!nclip) { snprintf(status_msg, sizeof(status_msg), "Nothing to paste"); return; }
    ph_to = is_phone(cwd);                       /* ধাপ ৪১ম: ফোন জড়িত হলে সবসময় কপি (উৎস মোছে না) */
    if (ph_to || is_phone(clipv[0])) {
        clip_cut = 0;
        if (ph_to && (is_phone(clipv[0]) || !ph_sub(cwd)[0])) {
            const char *why = is_phone(clipv[0]) ? "Files cannot be copied from the phone to the phone.\nCopy them to this PC first." : "Open a folder on the phone first.";
            if (helper_mode) helper_msg(why, UI_MB_WARN); else ui_msgbox("Paste", why, UI_MB_OK | UI_MB_WARN);
            snprintf(status_msg, sizeof(status_msg), "Stopped");
            return;
        }
    }
    pc_err[0] = '\0';
    t0 = gfx_ticks_ms();
    job_begin(clip_cut ? "Moving" : "Copying", clipv, nclip, cwd);
    for (i = 0; i < nclip && !stop; i++) {
        if (job.cancel) break;                   /* ধাপ ৪১ঠ: গোনার সময় Cancel */
        b = strrchr(clipv[i], '/');
        snprintf(name, sizeof(name), "%s", b ? b + 1 : clipv[i]);
        if (is_phone(clipv[i])) mtp_safe_name(b ? b + 1 : clipv[i], name, sizeof(name));   /* ৪১ম */
        join(dst, sizeof(dst), cwd, name);
        if (!strcmp(dst, clipv[i])) {
            if (clip_cut) { skipped++; continue; }   /* একই জায়গায় সরানো = কিছু নয় */
            snprintf(name, sizeof(name), "copy of %s", b ? b + 1 : clipv[i]);
            join(dst, sizeof(dst), cwd, name);
        }
        if (!ph_to && access(dst, F_OK) == 0) {
            int r;
            /* ধাপ ৩৩গ: বোতামেই কাজের নাম (Replace / Skip / Stop) — আলাদা ব্যাখ্যার লাইন লাগে না */
            static const char *const rlab[3] = { "Replace", "Skip", "Stop" };
            snprintf(m, sizeof(m), "\"%s\" already exists here.\nReplace it?", name);
            if (helper_mode) {                   /* ধাপ ৩৩ঝ: Delete-এর মতো চেহারা, একই উত্তর */
                static const int rval[3] = { UI_YES, UI_NO, UI_CANCEL };
                r = helper_ask(m, UI_MB_WARN, rlab, rval, 3, UI_CANCEL);
            } else
                r = ui_msgbox_ex("Paste", m, UI_MB_YESNOCANCEL | UI_MB_WARN, rlab);
            job_draw(1);
            if (r == UI_CANCEL) break;
            if (r != UI_YES) { skipped++; continue; }
            job_run(job_remove, dst, NULL);
        }
        snprintf(job.cur, sizeof(job.cur), "%s", name);
        if (clip_cut) rc = job_run(move_path, clipv[i], dst);   /* ধাপ ৪১ঠ */
        else if (ph_to) rc = job_run(phone_put, clipv[i], cwd);   /* ধাপ ৪১ম */
        else if (is_phone(clipv[i])) rc = job_run(phone_get, clipv[i], dst);
        else rc = job_run(copy_tree, clipv[i], dst);
        if (ph_to && rc == 1) { skipped++; continue; }
        if (rc != 0) {
            if (job.cancel) break;
            snprintf(m, sizeof(m), "%s failed: %s\n%s%s", clip_cut ? "Moving" : "Copying", name, pc_err[0] ? pc_err : strerror(errno),
                     errno == EIO && !pc_err[0] ? "\n\nThe drive did not accept the data (see `dmesg`)." : "");
            if (helper_mode && pc_err[0]) helper_msg(m, UI_MB_ERROR);   /* ৪১ম */
            else ui_msgbox("Paste", m, UI_MB_OK | UI_MB_ERROR);
            stop = 1;
            break;
        }
        if (!first[0]) snprintf(first, sizeof(first), "%s", name);
        done++;
    }
    if (!strncmp(cwd, "/mnt/", 5)) {             /* ধাপ ২৭ক-৩: পেনড্রাইভে সত্যিই লেখা শেষ হোক */
        snprintf(job.cur, sizeof(job.cur), "writing the last data to the drive...");
        job_draw(1);
        /* ধাপ ৪১ঠ: শেষের লেখাতেও জানালা সচল; ড্রাইভ ডেটা হারালে তা বলা (আগে "Copied" বলত) */
        if (job_run(job_flush, NULL, NULL) != 0 && !job.cancel && !stop) {
            snprintf(m, sizeof(m), "%s failed: %s\n\nThe drive did not accept the data (see `dmesg`).", clip_cut ? "Moving" : "Copying", strerror(errno));
            ui_msgbox("Paste", m, UI_MB_OK | UI_MB_ERROR);
            stop = 1;
        }
    }
    pc_close();                                  /* ধাপ ৪১ম: ফোন ছাড়া */
    job_end();
    if (ph_to && skipped && !job.cancel) {
        snprintf(m, sizeof(m), "%d file%s skipped:\na file with the same name is already on the phone.", skipped, skipped == 1 ? " was" : "s were");
        if (helper_mode) helper_msg(m, UI_MB_INFO); else ui_msgbox("Paste", m, UI_MB_OK | UI_MB_INFO);
    }
    {
        char sz[48];
        long secs = (gfx_ticks_ms() - t0 + 500) / 1000;
        fmt_bytes(sz, sizeof(sz), job.done);
        if (job.cancel) snprintf(status_msg, sizeof(status_msg), "Stopped - %d of %d done", done, nclip);
        else snprintf(status_msg, sizeof(status_msg), "%s %d item%s (%s) in %ld s%s", clip_cut ? "Moved" : "Copied", done,
                      done == 1 ? "" : "s", sz, secs, skipped ? " - some were skipped" : "");
    }
    if (clip_cut && !job.cancel && !stop) {
        clip_clear();                            /* ২৮ক: সরানো শেষ — ভাগ করা ফাইলও মোছা */
    }
    if (ph_to) {                                 /* ধাপ ৪১ম: কপির আলাদা জানালায় (page 0) তালিকা লাগে না */
        ph_forget(cwd);
        if (page != 4) return;
    }
    read_dir(first[0] ? first : NULL);
}

/* ---------- ২৮ছ: পেছনে পেস্ট — আলাদা "files --paste DIR" উইন্ডোতে (Windows-এর কপির জানালার মতো);
 * Files চলতে থাকে, একসাথে কয়েকটা কপি চলতে পারে; লক্ষ্য ফোল্ডার খোলা থাকলে তালিকা মাঝে মাঝে আবার পড়া ---------- */
#define MAX_BG 8
static pid_t bg_pid[MAX_BG];
static char bg_dst[MAX_BG][512];
static long bg_last_read;

static int bg_running(void)
{
    int i, n = 0;
    for (i = 0; i < MAX_BG; i++) n += bg_pid[i] > 0;
    return n;
}

static void paste_bg(void)
{
    int slot = -1, i;
    pid_t pid;
    clip_load();
    if (!nclip) { snprintf(status_msg, sizeof(status_msg), "Nothing to paste"); return; }
    for (i = 0; i < MAX_BG; i++) if (bg_pid[i] <= 0) { slot = i; break; }
    if (slot < 0) { do_paste(); return; }        /* অনেক কাজ চলছে: আগের মতো এখানেই */
    pid = fork();
    if (pid < 0) { do_paste(); return; }         /* আলাদা প্রসেস না হলে আগের মতো এখানেই */
    if (pid == 0) {
        int fd;
        for (fd = 3; fd < 256; fd++) close(fd);
        execlp("files", "files", "--paste", cwd, (char *)NULL);
        _exit(127);
    }
    bg_pid[slot] = pid;
    snprintf(bg_dst[slot], sizeof(bg_dst[slot]), "%s", cwd);
    snprintf(status_msg, sizeof(status_msg), "%s %d item%s in the background - see its window", clip_cut && !is_phone(cwd) ? "Moving" : "Copying",
             nclip, nclip == 1 ? "" : "s");
    bg_last_read = gfx_ticks_ms();
}

/* ধাপ ৩৩ঞ: টেনে আনা জিনিস dir-এ (rozwm-এর একই নিয়ম: Ctrl = কপি, Shift = সরানো, নইলে একই
 * ডিস্কে সরানো / অন্য ডিস্কে কপি) — আলাদা "files --paste-list" জানালায় (অগ্রগতি, Replace) */
static void dnd_volume(const char *p, char *out, size_t n)
{
    if (is_phone(p)) { snprintf(out, n, "::phone"); return; }   /* ধাপ ৪১ম */
    if (!strncmp(p, "/mnt/", 5)) {
        const char *e = strchr(p + 5, '/');
        snprintf(out, n, "%.*s", e ? (int)(e - p) : (int)strlen(p), p);
    } else snprintf(out, n, "/");
}

static void drop_into(const char *dir, int mods)
{
    char **l = NULL, job[64], v1[256], v2[256];
    int n = ui_drop_files(&l), i, k = 0, slot = -1, copy;
    FILE *f;
    pid_t pid;
    static int jobs;
    if (n <= 0) return;
    snprintf(job, sizeof(job), "/tmp/.rozdnd-files-%d-%d", (int)getpid(), ++jobs);
    if (!(f = fopen(job, "w"))) { ui_drop_free(l, n); return; }
    dnd_volume(l[0], v1, sizeof(v1));
    dnd_volume(dir, v2, sizeof(v2));
    copy = (mods & GFX_MOD_CTRL) ? 1 : (mods & GFX_MOD_SHIFT) ? 0 : strcmp(v1, v2) != 0;
    if (is_phone(l[0]) || is_phone(dir)) copy = 1;   /* ধাপ ৪১ম */
    fprintf(f, "%s\n", copy ? "copy" : "cut");
    for (i = 0; i < n; i++) {
        size_t len = strlen(l[i]);
        const char *sl = strrchr(l[i], '/');
        if (!strcmp(l[i], dir) || (!strncmp(dir, l[i], len) && dir[len] == '/')) continue;   /* নিজের ভেতরে নয় */
        if (sl && (size_t)(sl - l[i]) == strlen(dir) && !strncmp(l[i], dir, strlen(dir))) continue;   /* একই ফোল্ডার */
        fprintf(f, "%s\n", l[i]);
        k++;
    }
    fclose(f);
    ui_drop_free(l, n);
    if (!k) { unlink(job); return; }
    for (i = 0; i < MAX_BG; i++) if (bg_pid[i] <= 0) { slot = i; break; }
    pid = slot >= 0 ? fork() : -1;
    if (pid == 0) {
        int fd;
        for (fd = 3; fd < 256; fd++) close(fd);
        execlp("files", "files", "--paste-list", job, dir, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) { unlink(job); snprintf(status_msg, sizeof(status_msg), "Too many copies running - try again"); return; }
    bg_pid[slot] = pid;
    snprintf(bg_dst[slot], sizeof(bg_dst[slot]), "%s", cwd);       /* এখানে কিছু বদলাবে (এলো বা গেল) */
    snprintf(status_msg, sizeof(status_msg), "%s %d item%s - see its window", copy ? "Copying" : "Moving", k, k == 1 ? "" : "s");
    bg_last_read = gfx_ticks_ms();
}

static void check_bg(void)
{
    int i, st, here = 0, ended = 0;
    long now = gfx_ticks_ms();
    for (i = 0; i < MAX_BG; i++) {
        if (bg_pid[i] <= 0) continue;
        if (!strcmp(bg_dst[i], cwd)) here = 1;
        if (waitpid(bg_pid[i], &st, WNOHANG) == bg_pid[i]) {
            bg_pid[i] = 0;
            ended = 1;
            if (WIFEXITED(st) && WEXITSTATUS(st) == 127) do_paste();   /* "files" চালানো যায়নি: এখানেই */
            else if (!bg_running()) snprintf(status_msg, sizeof(status_msg), "Paste finished");
        }
    }
    if (ended || (here && now - bg_last_read > 1500)) {   /* নতুন ফাইলগুলো আসতে দেখা যায় */
        char keep[256] = "";
        if (sel >= 0 && sel < ne) snprintf(keep, sizeof(keep), "%s", E[sel].name);
        bg_last_read = now;
        if (page == 4 && ended) ph_forget(cwd);      /* ধাপ ৪১ম: ফোনে নতুন ফাইল */
        else if (page == 4) return;
        if (ended || here) read_dir(keep[0] ? keep : NULL);
    }
    if (bg_running() && (U.tick_ms == 0 || U.tick_ms > 500)) U.tick_ms = 500;
}

/* ধাপ ৩৮ঘ: ফোল্ডারের মাপ — তালিকা খোলা রেখেই পেছনে একটু একটু করে (প্রতি ফ্রেমে ~১২ ms), একটার পর একটা ফোল্ডার।
 * অন্য ডিস্কে (mount, যেমন /mnt/nvmea3) ঢোকা হয় না — পুরো ডিস্ক গুনতে অনেক সময়; /proc /dev /sys-ও নয়।
 * ফোল্ডার বদলালে আগের গোনা বাদ। ফল নাম মিলিয়ে বসে (সাজানো বদলালেও ঠিক থাকে)। */
#define DS_STACK 2048
static char ds_root[700], ds_name[256], *ds_stk[DS_STACK];
static int ds_n, ds_active;
static long long ds_total;
static char ds_mounts[24][96];
static int ds_nm;
static long ds_mount_ms;

static void ds_load_mounts(void)
{
    static char mb[4096];
    long n;
    char *line, *save;
    if (ds_mount_ms && gfx_ticks_ms() - ds_mount_ms < 5000) return;
    ds_mount_ms = gfx_ticks_ms();
    ds_nm = 0;
    n = rozos_mounts(mb, sizeof(mb) - 1);
    if (n <= 0) return;
    mb[n] = '\0';
    for (line = strtok_r(mb, "\n", &save); line && ds_nm < 24; line = strtok_r(NULL, "\n", &save)) {
        char dev[32], mp[96];
        if (sscanf(line, "%31s %95s", dev, mp) == 2 && strcmp(mp, "/")) snprintf(ds_mounts[ds_nm++], sizeof(ds_mounts[0]), "%s", mp);
    }
}

static int ds_skip(const char *p)
{
    int i;
    if (!strcmp(p, "/proc") || !strcmp(p, "/dev") || !strcmp(p, "/sys")) return 1;
    for (i = 0; i < ds_nm; i++) if (!strcmp(p, ds_mounts[i])) return 1;
    return 0;
}

static void ds_reset(void)
{
    while (ds_n) free(ds_stk[--ds_n]);
    ds_active = 0;
}

static void ds_push(const char *p)
{
    if (ds_n < DS_STACK) { ds_stk[ds_n] = strdup(p); if (ds_stk[ds_n]) ds_n++; }
}

/* ফ্রেমে একবার: শেষ হলে পরের ফোল্ডার; গোনা বাকি থাকলে ১ (ঘড়ি চালু রাখতে) */
static int ds_step(void)
{
    long t0 = gfx_ticks_ms();
    int i;
    if (!ds_active) {
        char p[700];
        for (i = 0; i < ne; i++) if (E[i].isdir && !E[i].locked && E[i].dsize < 0) break;
        if (i == ne) return 0;
        ds_load_mounts();
        join(p, sizeof(p), cwd, E[i].name);
        snprintf(ds_root, sizeof(ds_root), "%s", p);
        snprintf(ds_name, sizeof(ds_name), "%s", E[i].name);
        ds_total = 0;
        ds_active = 1;
        if (ds_skip(p)) { E[i].dsize = -2; ds_active = 0; return 1; }   /* -2 = অন্য ডিস্ক: "-" */
        ds_push(p);
    }
    while (ds_n && gfx_ticks_ms() - t0 < 12) {
        char *dir = ds_stk[--ds_n];
        DIR *d = opendir(dir);
        struct dirent *de;
        while (d && (de = readdir(d)) != NULL) {
            char q[1024];
            struct stat st;
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            snprintf(q, sizeof(q), "%s/%s", strcmp(dir, "/") ? dir : "", de->d_name);
            if (lstat(q, &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) { if (!ds_skip(q)) ds_push(q); }
            else ds_total += (long long)st.st_size;
        }
        if (d) closedir(d);
        free(dir);
    }
    if (!ds_n) {                                  /* এই ফোল্ডার শেষ — নাম মিলিয়ে বসানো (ফোল্ডার বদলালে নয়) */
        char p[700];
        for (i = 0; i < ne; i++) {
            if (!E[i].isdir || strcmp(E[i].name, ds_name)) continue;
            join(p, sizeof(p), cwd, E[i].name);
            if (!strcmp(p, ds_root)) E[i].dsize = ds_total;
        }
        ds_active = 0;
    }
    return 1;
}

static void size_text(char *out, size_t n, const struct ent *e)
{
    if (e->dtot > 0) {                           /* ধাপ ৩৮ট: This PC-র ডিস্ক */
        char a[32], b[32];
        fmt_bytes(a, sizeof(a), (unsigned long long)e->dfree);
        fmt_bytes(b, sizeof(b), (unsigned long long)e->dtot);
        if (is_disc(e)) snprintf(out, n, "%s, read-only", b);   /* ধাপ ৪১ল */
        else snprintf(out, n, "%s free of %s", a, b);
    } else if (e->isdir && e->dsize >= 0) {      /* ধাপ ৩৮ঘ: ফোল্ডারের মোট মাপ */
        long long v = e->dsize;
        if (v < 1024) snprintf(out, n, "%lld B", v);
        else if (v < 1024LL * 1024) snprintf(out, n, "%lld KB", (v + 1023) / 1024);
        else if (v < 1024LL * 1024 * 1024) snprintf(out, n, "%lld.%lld MB", v / (1024 * 1024), (v % (1024 * 1024)) * 10 / (1024 * 1024));
        else snprintf(out, n, "%lld.%lld GB", v / (1024LL * 1024 * 1024), (v % (1024LL * 1024 * 1024)) * 10 / (1024LL * 1024 * 1024));
    } else if (FOLDER_SIZES && e->isdir && e->dsize == -1 && !e->locked) snprintf(out, n, "...");   /* ৩৮ঘ: গোনা চলছে */
    else if (e->isdir) { if (n) out[0] = '\0'; }   /* ৩৮ট: ফাঁকা (Windows-এর মতো) */
    else if (e->size < 1024) snprintf(out, n, "%ld B", e->size);
    else if (e->size < 1024 * 1024) snprintf(out, n, "%ld KB", (e->size + 1023) / 1024);
    else snprintf(out, n, "%ld.%ld MB", e->size / (1024 * 1024), (e->size % (1024 * 1024)) * 10 / (1024 * 1024));
}

/* ধাপ ৩৮ঘ: Properties এখন নিজের জানালায় (propdlg — Windows-এর General পাতার মতো; একাধিক বাছাই হলে মোট)।
 * propdlg চালানো না গেলে নিচের আগের বার্তা-বাক্স। */
static int props_window(void)
{
    const char *argv[66];
    static char pbuf[64][1100];
    int i, n = 0;
    argv[n++] = "propdlg";
    for (i = 0; i < ne && n < 65; i++) {
        if (!(mk[i] || (i == sel && !marked_count()))) continue;
        join(pbuf[n - 1], sizeof(pbuf[0]), cwd, E[i].name);   /* ধাপ ৩৮ঝ: Home/Gallery-তে name = পুরো পথ */
        argv[n] = pbuf[n - 1];
        n++;
        if (n - 1 >= 64) break;
    }
    if (n == 1) return -1;
    argv[n] = NULL;
    return ui_launch(argv, work_dir());
}

static void do_props(void)
{
    char m[900], sz[32];
    if (sel < 0 && !marked_count()) return;
    if (props_window() >= 0) return;          /* ৩৮ঘ */
    if (sel < 0) return;
    size_text(sz, sizeof(sz), &E[sel]);
    snprintf(m, sizeof(m), "Name:   %s\nFolder: %s\nType:   %s\nSize:   %s (%ld bytes)\nMode:   %03o\nHidden: %s%s",
             E[sel].name, cwd, E[sel].type, sz, E[sel].size, E[sel].mode & 0777, E[sel].hidden ? "yes" : "no",
             E[sel].locked ? "\nLocked: yes (encrypted, cannot be deleted)" : "");
    ui_msgbox("Properties", m, UI_MB_OK | UI_MB_INFO);
}

/* ধাপ ১৯ছ */
static void do_lock(void)
{
    char p[700];
    if (sel < 0) return;
    join(p, sizeof(p), cwd, E[sel].name);
    if (E[sel].locked) run_lockdlg("unlock", p, E[sel].disp);
    else if (E[sel].isdir) run_lockdlg("lock", p, E[sel].name);
    else ui_msgbox("Lock", "Only folders can be locked.\nPut the file in a folder, then lock the folder.", UI_MB_OK | UI_MB_INFO);
}

static void do_hide(void)
{
    char p[700];
    int r;
    if (sel < 0) return;
    if (E[sel].name[0] == '.') {
        ui_msgbox("Hide", "Names starting with a dot are always hidden.\nRename it to show it.", UI_MB_OK | UI_MB_INFO);
        return;
    }
    join(p, sizeof(p), cwd, E[sel].name);
    r = rozhide_set(p, !E[sel].hidden);
    if (r < 0) {
        char m[300];
        snprintf(m, sizeof(m), "Cannot change:\n%s", rozlock_strerror(r));
        ui_msgbox("Hide", m, UI_MB_OK | UI_MB_ERROR);
        return;
    }
    snprintf(status_msg, sizeof(status_msg), "%s %s%s", E[sel].hidden ? "Showing" : "Hidden:",
             E[sel].disp ? E[sel].disp : E[sel].name, E[sel].hidden || show_hidden ? "" : "  (View > Hidden files shows it)");
    {
        char keep[256];
        snprintf(keep, sizeof(keep), "%s", E[sel].name);
        read_dir(keep);
    }
}

static void terminal_here(void)
{
    const char *argv[2];
    argv[0] = "rozterm";
    argv[1] = NULL;
    ui_launch(argv, work_dir());
}

/* ---------- ধাপ ৩৭ঙ: ছবি/PDF-এর লেখা clipboard-এ — পেছনে `rozocr --copy`, শেষে নিচের লাইনে খবর ---------- */
static pid_t ocr_pid;
static char ocr_name[256];

static void ocr_start(const char *path)
{
    pid_t pid;
    const char *b = strrchr(path, '/');
    if (ocr_pid > 0) return;
    if (access("/usr/bin/rozocr", X_OK) != 0) {
        ui_msgbox("Files", "To copy the text in pictures and scanned PDF files, install the OCR package:\n\n    rozpkg install rozocr",
                  UI_MB_OK | UI_MB_INFO);
        return;
    }
    pid = fork();
    if (pid < 0) { snprintf(status_msg, sizeof(status_msg), "Cannot start rozocr"); return; }
    if (pid == 0) {
        int fd = open("/dev/null", O_RDWR);
        if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); }
        for (fd = 3; fd < 256; fd++) close(fd);
        execl("/usr/bin/rozocr", "rozocr", "--copy", path, (char *)NULL);
        _exit(127);
    }
    ocr_pid = pid;
    snprintf(ocr_name, sizeof(ocr_name), "%s", b ? b + 1 : path);
    snprintf(status_msg, sizeof(status_msg), "Reading the text in %s ...", ocr_name);
}

static void ocr_poll(void)
{
    int st;
    if (ocr_pid <= 0 || waitpid(ocr_pid, &st, WNOHANG) != ocr_pid) return;
    ocr_pid = 0;
    if (WIFEXITED(st) && WEXITSTATUS(st) == 0) snprintf(status_msg, sizeof(status_msg), "The text in %s is copied - paste it with Ctrl+V", ocr_name);
    else if (WIFEXITED(st) && WEXITSTATUS(st) == 3) snprintf(status_msg, sizeof(status_msg), "No text found in %s", ocr_name);
    else snprintf(status_msg, sizeof(status_msg), "Could not read the text in %s", ocr_name);
}

/* ---------- মেনু ---------- */
enum {
    A_OPEN = 1, A_CODE, A_NOTEPAD, A_RUN, A_NEWDIR, A_NEWFILE, A_RENAME, A_DELETE, A_PROPS, A_QUIT,
    A_COPY, A_CUT, A_PASTE, A_REFRESH, A_HIDDEN, A_BACK, A_UP, A_HOME, A_ROOT, A_TERM, A_ABOUT,
    A_LOCK, A_HIDE,                              /* ধাপ ১৯ছ */
    A_SELALL,                                    /* ধাপ ২৭ক-৩ */
    A_VLIST, A_VTHUMB, A_SNAME, A_SDATE, A_SSIZE, A_STYPE,  /* ধাপ ২৮খ */
    A_RENALL,                                    /* ধাপ ২৮চ-১ */
    A_RESTORE, A_EMPTY, A_TRASH,                 /* ধাপ ৩৬ট */
    A_TRANSCRIBE,                                /* whisper ধাপ খ: rozvoice */
    A_OCR,                                       /* ধাপ ৩৭ঙ: ছবি/PDF-এর লেখা কপি (rozocr) */
    A_FWD, A_PIN, A_SHORTCUT, A_VMED, A_VSMALL, A_ASC, A_DESC, A_MORE,  /* ধাপ ৩৮জ */
    A_NEWTAB, A_CLOSETAB, A_NEXTTAB, A_OPENTAB, A_FAV, A_RMRECENT, A_OPENLOC, A_DETAILS,  /* ধাপ ৩৮ঝ */
    A_CLRRECENT, A_OPENWITH, A_CHOOSEAPP, A_RUNADMIN,                                                 /* ধাপ ৩৮ঞ */
    A_EJECT                                      /* ধাপ ৪১ল: CD/DVD */
};
static const struct ui_menuitem file_items[] = {
    { "Open", NULL, A_OPEN }, { "Open with Code", NULL, A_CODE }, { "Open with Notepad", NULL, A_NOTEPAD },
    { "Run in terminal", NULL, A_RUN },
    { "-", NULL, 0 }, { "New folder...", "Ctrl+N", A_NEWDIR }, { "New file...", NULL, A_NEWFILE },
    { "Rename...", "F2", A_RENAME }, { "Rename all...", NULL, A_RENALL }, { "Delete (to Trash)", "Del", A_DELETE },
    { "Open Trash", NULL, A_TRASH }, { "Empty Trash...", NULL, A_EMPTY },   /* ধাপ ৩৬ট */
    { "Properties", NULL, A_PROPS },
    { "Lock / Unlock...", "Ctrl+L", A_LOCK }, { "Hide / Unhide", NULL, A_HIDE },
    { "-", NULL, 0 }, { "Terminal here", "Ctrl+T", A_TERM }, { "Close", "Ctrl+Q", A_QUIT }
};
static const struct ui_menuitem edit_items[] = {
    { "Copy", "Ctrl+C", A_COPY }, { "Cut", "Ctrl+X", A_CUT }, { "Paste", "Ctrl+V", A_PASTE },
    { "-", NULL, 0 }, { "Select all", "Ctrl+A", A_SELALL }      /* ধাপ ২৭ক-৩ */
};
static struct ui_menuitem view_items[] = {
    { "Refresh", "F5", A_REFRESH }, { "[ ] Hidden files", NULL, A_HIDDEN }, { "-", NULL, 0 },
    { "( ) List", "Ctrl+1", A_VLIST }, { "( ) Thumbnails", "Ctrl+2", A_VTHUMB }, { "-", NULL, 0 },
    { "Sort by name", NULL, A_SNAME }, { "Sort by date modified", NULL, A_SDATE },
    { "Sort by size", NULL, A_SSIZE }, { "Sort by type", NULL, A_STYPE }
};
static const struct ui_menuitem go_items[] = {
    { "Back", NULL, A_BACK }, { "Up", NULL, A_UP }, { "Home", NULL, A_HOME }, { "Root /", NULL, A_ROOT }
};
/* ধাপ ৩৮জ: মেনুবার নেই (Windows 11) — এই মেনুগুলো এখন কীবোর্ড-শর্টকাট আর "…" মেনুর জন্য */
static const struct ui_menuitem help_items[] = { { "About Files", "F1", A_ABOUT } };
static const struct ui_menu menus[] = {
    { "File", file_items, 18 }, { "Edit", edit_items, 5 }, { "View", view_items, 10 },
    { "Go", go_items, 4 }, { "Help", help_items, 1 }
};

/* ধাপ ২৮খ: একই কলাম আবার = উল্টো ক্রম; বাছাই আর ফোকাস একই জিনিসে থাকে */
static void set_sort(int c)
{
    char keep[256] = "";
    int i;
    unsigned char *old = (unsigned char *)malloc((size_t)ne + 1);
    char **names = (char **)calloc((size_t)ne + 1, sizeof(char *));
    if (sort_col == c) sort_desc = !sort_desc;
    else { sort_col = c; sort_desc = c == SORT_DATE || c == SORT_SIZE; }   /* তারিখ/মাপ: নতুন/বড় আগে */
    if (sel >= 0 && sel < ne) snprintf(keep, sizeof(keep), "%s", E[sel].name);
    if (old && names) for (i = 0; i < ne; i++) { old[i] = mk[i]; names[i] = E[i].name; }
    qsort(E, (size_t)ne, sizeof(E[0]), ent_cmp);
    memset(mk, 0, sizeof(mk));
    sel = -1;
    for (i = 0; i < ne; i++) {
        int j;
        if (keep[0] && !strcmp(E[i].name, keep)) sel = i;
        if (old && names)
            for (j = 0; j < ne; j++) if (old[j] && names[j] == E[i].name) { mk[i] = 1; break; }
    }
    anchor = sel;
    free(old);
    free(names);
    prefs_save();
}

/* whisper ধাপ খ: শব্দ/ভিডিও ফাইল — rozvoice (whisper প্যাকেজ) থাকলে "Transcribe to text" */
static int is_media_name(const char *n)
{
    static const char *const ext[] = { ".wav", ".mp3", ".flac", ".ogg", ".opus", ".m4a", ".aac", ".wma",
                                       ".mp4", ".mkv", ".webm", ".avi", ".mov", ".m4v", ".3gp", NULL };
    const char *d = strrchr(n, '.');
    int i;
    if (!d) return 0;
    for (i = 0; ext[i]; i++) if (!strcasecmp(d, ext[i])) return 1;
    return 0;
}

static void transcribe_entry(int i)
{
    char p[700];
    const char *argv[3];
    if (i < 0 || i >= ne || E[i].isdir) return;
    join(p, sizeof(p), cwd, E[i].name);
    argv[0] = "/usr/bin/rozvoice"; argv[1] = p; argv[2] = NULL;
    if (ui_launch(argv, work_dir()) < 0) snprintf(status_msg, sizeof(status_msg), "Cannot start rozvoice (rozpkg install whisper)");
}

/* ধাপ ৪১ল: CD/DVD umount করে দরজা খোলা; path = "/mnt/cd" ... (দরজা খুলতে এক-দুই সেকেন্ড লাগে) */
static int do_eject(const char *dev)
{
    int r = (int)rozos_diskctl(ROZOS_DISK_EJECT, dev, NULL, 0);
    if (r == 0 || errno != EPERM || geteuid() == 0) return r;
    r = ra_task_quiet("eject", dev);             /* ধাপ ৪২দ */
    if (r) errno = r == 3 ? EBUSY : EIO;
    return r ? -1 : 0;
}

static void eject_disc(const char *path)
{
    static char mb[4096];
    long n;
    char *line, *save, dev[32] = "";
    if (!page && !strncmp(cwd, path, strlen(path)) && (cwd[strlen(path)] == '/' || !cwd[strlen(path)])) go("::pc", 1);
    n = rozos_mounts(mb, sizeof(mb) - 1);
    mb[n > 0 ? n : 0] = '\0';
    for (line = strtok_r(mb, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char d[32], mp[96];
        if (sscanf(line, "%31s %95s", d, mp) == 2 && !strcmp(mp, path)) snprintf(dev, sizeof(dev), "%s", d);
    }
    if (dev[0] && do_eject(dev) == 0) {
        if (page == 3) read_dir(NULL);
        snprintf(status_msg, sizeof(status_msg), "The disc can be taken out");
    } else snprintf(status_msg, sizeof(status_msg), !dev[0] ? "The disc is not there any more" : errno == EBUSY ?
                    "A file on the disc is open - close it and try again" : "The drive did not open: %s", strerror(errno));
}

static void action(int a)
{
    if (a == A_EJECT) {                          /* ধাপ ৪১ল */
        char p[160];
        if (page != 3 || sel < 0 || sel >= ne || !is_disc(&E[sel])) return;
        snprintf(p, sizeof(p), "%s", E[sel].name);
        eject_disc(p);
        return;
    }
    /* ধাপ ৩৮ঝ: Home/Gallery-তে এখানে-ফোল্ডার-ধরা কাজ নয় (নতুন, পেস্ট, নাম বদল, লক, লুকানো; Home-এ মোছাও) */
    if (page == 1 && a == A_DELETE) a = home_tab ? A_FAV : A_RMRECENT;   /* ধাপ ৩৮ঞ: Home-এ Del = তালিকা থেকে সরানো */
    if (page == 3 && a == A_PROPS && sel >= 0 && sel < ne && is_phone(E[sel].name)) a = A_OPEN;   /* ৪১ম */
    if (page == 3 && (a == A_DELETE || a == A_CUT || a == A_COPY || a == A_OPENLOC || a == A_CODE || a == A_NOTEPAD ||
                      a == A_RUN || a == A_OPENWITH || a == A_TRANSCRIBE || a == A_OCR || a == A_RMRECENT || a == A_CLRRECENT)) {
        snprintf(status_msg, sizeof(status_msg), "Open the disk first (double-click it)");   /* ধাপ ৩৮ট: ডিস্ক মোছা/সরানো নয় */
        return;
    }
    if (page == 4) {                             /* ধাপ ৪১ম: ফোনের ফাইল এখান থেকে বদলায় না */
        if (a == A_DELETE || a == A_CUT || a == A_RENAME || a == A_RENALL || a == A_NEWDIR || a == A_NEWFILE || a == A_LOCK || a == A_HIDE) {
            snprintf(status_msg, sizeof(status_msg), "Files on the phone cannot be deleted, moved or renamed from here - only copied");
            return;
        }
        if (a == A_RUN || a == A_TRANSCRIBE || a == A_OCR || a == A_FAV || a == A_PIN || a == A_SHORTCUT || a == A_RESTORE || a == A_OPENLOC) {
            snprintf(status_msg, sizeof(status_msg), "Copy it to this PC first");
            return;
        }
        if (a == A_COPY && !ph_sub(cwd)[0]) { snprintf(status_msg, sizeof(status_msg), "Open the storage first (double-click it)"); return; }
        if (a == A_REFRESH) ph_forget(cwd);
        if (a == A_OPENWITH) { if (sel >= 0 && sel < ne) phone_open(sel, 3); return; }
        if (a == A_PROPS) {
            char m[900], sz[32], dt[32];
            if (sel < 0 || sel >= ne) return;
            size_text(sz, sizeof(sz), &E[sel]);
            date_text(dt, sizeof(dt), E[sel].mtime);
            snprintf(m, sizeof(m), "Name:   %s\nFolder: %s\nType:   %s\nSize:   %s\nChanged: %s", E[sel].disp ? E[sel].disp : E[sel].name, ph_label(cwd), E[sel].type, sz[0] ? sz : "-", dt);
            ui_msgbox("Properties", m, UI_MB_OK | UI_MB_INFO);
            return;
        }
    }
    if (page == 3 && a == A_REFRESH) ph_forget("::pc");   /* ৪১ম: খালি জায়গা আবার জানা */
    if (page && page != 4 && (a == A_NEWDIR || a == A_NEWFILE || a == A_PASTE || a == A_RENAME || a == A_RENALL ||
                 a == A_LOCK || a == A_HIDE || a == A_RESTORE)) {
        snprintf(status_msg, sizeof(status_msg), "Open the folder first (right-click > Open file location)");
        return;
    }
    switch (a) {
    case A_NEWTAB: tab_new("::home"); break;    /* ধাপ ৩৮ঝ */
    case A_CLOSETAB: tab_close(cur_tab); break;
    case A_NEXTTAB: if (ntabs > 1) tab_switch((cur_tab + ((U.mods & GFX_MOD_SHIFT) ? ntabs - 1 : 1)) % ntabs); break;
    case A_OPENTAB:
        if (sel >= 0 && sel < ne && E[sel].isdir && !E[sel].locked) { char p[700]; join(p, sizeof(p), cwd, E[sel].name); tab_new(p); }
        break;
    case A_FAV: {                                /* ধাপ ৩৮ঞ: বাছাই করা সবগুলো একসাথে */
        char **pv = NULL;
        int n = selected_paths(&pv), k, allfav = n > 0;
        for (k = 0; k < n; k++) if (fav_index(pv[k]) < 0) allfav = 0;
        if (page == 1 && home_tab == 1) allfav = 1;   /* Favorites-এর ভেতরে = সরানো */
        for (k = 0; k < n; k++) if ((fav_index(pv[k]) >= 0) == allfav) fav_toggle(pv[k]);
        if (n > 1) snprintf(status_msg, sizeof(status_msg), allfav ? "%d removed from Favorites" : "%d added to Favorites", n);
        free_paths(pv, n);
        if (page == 1 && home_tab == 1) read_dir(NULL);
        break;
    }
    case A_RMRECENT:
        if (page == 1) {                         /* ধাপ ৩৮ঞ: বাছাই করা সবগুলো (আসল ফাইল মোছে না) */
            char **pv = NULL;
            int n = selected_paths(&pv), k;
            for (k = 0; k < n; k++) recent_remove(pv[k]);
            if (n) snprintf(status_msg, sizeof(status_msg), "%d removed from Recent (the files are not deleted)", n);
            free_paths(pv, n);
            read_dir(NULL);
        }
        break;
    case A_CLRRECENT: {
        char rp[300];
        if (ui_msgbox("Clear Recent", "Remove every file from the Recent list?\n(The files themselves are not deleted.)",
                      UI_MB_YESNO | UI_MB_QUESTION) != UI_YES) break;
        snprintf(rp, sizeof(rp), "%s/.rozrecent", home_dir());
        unlink(rp);
        if (page == 1) read_dir(NULL);
        snprintf(status_msg, sizeof(status_msg), "Recent list cleared");
        break;
    }
    case A_OPENLOC:                              /* ফাইল যে ফোল্ডারে আছে সেখানে, ফাইলটা বাছাই করা */
        if (sel >= 0 && sel < ne && E[sel].loc) {
            char nm[512], dir[512];
            const char *b = strrchr(E[sel].name, '/');
            snprintf(nm, sizeof(nm), "%s", b ? b + 1 : E[sel].name);
            snprintf(dir, sizeof(dir), "%s", E[sel].loc);
            go(dir, 1);
            read_dir(nm);
        }
        break;
    case A_DETAILS: details_on = !details_on; prefs_save(); break;
    case A_OPENWITH:                             /* ধাপ ৩৮ঞ */
        if (sel >= 0 && sel < ne && !E[sel].isdir && !E[sel].locked) {
            char p[700];
            const char *argv[4];
            join(p, sizeof(p), cwd, E[sel].name);
            argv[0] = "files"; argv[1] = "--openwith"; argv[2] = p; argv[3] = NULL;
            ui_launch(argv, work_dir());
        }
        break;
    case A_TRANSCRIBE: transcribe_entry(sel); break;   /* whisper ধাপ খ */
    case A_OPEN: open_entry(sel, 0); break;
    case A_CODE: if (sel >= 0 && !E[sel].isdir) open_entry(sel, 1); break;
    case A_NOTEPAD: if (sel >= 0 && !E[sel].isdir && !E[sel].locked) open_entry(sel, 2); break;   /* ধাপ ২৮ঘ */
    case A_RUN:
        if (sel >= 0 && !E[sel].isdir) { char p[700]; join(p, sizeof(p), cwd, E[sel].name); run_in_terminal(p); }
        break;
    case A_RUNADMIN:                             /* ধাপ ৪২ধ: অনুমতির জানালা, তারপর টার্মিনালে পুরো ক্ষমতায় */
        if (sel >= 0 && !E[sel].isdir) {
            char p[700];
            const char *av[8] = { "runas", "-g", "rozterm", "-w", "-e", p, NULL };
            join(p, sizeof(p), cwd, E[sel].name);
            ui_launch(av, work_dir());
        }
        break;
    case A_NEWDIR: do_new(1); break;
    case A_NEWFILE: do_new(0); break;
    case A_RENAME: if (marked_count() > 1) rename_all(); else do_rename(); break;   /* ২৮চ-১: একাধিকে F2 */
    case A_RENALL: rename_all(); break;
    case A_DELETE: do_delete(); break;
    case A_RESTORE: do_restore(); break;           /* ধাপ ৩৬ট */
    case A_EMPTY: empty_trash(); break;
    case A_TRASH: if (trash_files[0]) go(trash_files, 1); break;
    case A_PROPS: do_props(); break;
    case A_OCR: if (sel >= 0 && sel < ne) { char p[700]; join(p, sizeof(p), cwd, E[sel].name); ocr_start(p); } break;   /* ৩৭ঙ */
    case A_QUIT: ui_quit(&U); break;
    case A_COPY: do_copy(0); break;
    case A_CUT: do_copy(1); break;
    case A_PASTE: paste_bg(); break;                /* ২৮ছ: পেছনে */
    case A_REFRESH: read_dir(sel >= 0 && sel < ne ? E[sel].name : NULL); break;
    case A_HIDDEN: show_hidden = !show_hidden; read_dir(NULL); break;
    case A_VLIST: case A_VTHUMB:                 /* ধাপ ২৮খ */
        view_thumbs = a == A_VTHUMB;
        if (a == A_VTHUMB) set_view_size(0);     /* ধাপ ৩৮জ: Thumbnails = Large icons */
        top = 0;
        prefs_save();
        break;
    case A_SNAME: case A_SDATE: case A_SSIZE: case A_STYPE: {
        int c = a == A_SNAME ? SORT_NAME : a == A_SDATE ? SORT_DATE : a == A_SSIZE ? SORT_SIZE : SORT_TYPE;
        set_sort(c);
        break;
    }
    case A_BACK: go_back(); break;
    case A_FWD: go_forward(); break;             /* ধাপ ৩৮জ */
    case A_PIN:
        if (sel >= 0 && sel < ne && E[sel].isdir && !E[sel].locked) { char p[700]; join(p, sizeof(p), cwd, E[sel].name); pin_toggle(p); }
        else if (sel < 0) pin_toggle(cwd);       /* কিছু বাছা নেই = এই ফোল্ডার */
        break;
    case A_SHORTCUT: {
        char **pv = NULL;
        int n = selected_paths(&pv), k;
        if (n <= 0) send_to_desktop(cwd);
        for (k = 0; k < n; k++) send_to_desktop(pv[k]);
        if (n > 1) snprintf(status_msg, sizeof(status_msg), "%d shortcuts are on the desktop", n);
        free_paths(pv, n);
        break;
    }
    case A_VMED: case A_VSMALL:
        view_thumbs = 1;
        set_view_size(a == A_VMED ? 1 : 2);
        top = 0;
        prefs_save();
        break;
    case A_ASC: case A_DESC:
        if (sort_desc != (a == A_DESC)) set_sort(sort_col);   /* একই কলাম আবার = উল্টো ক্রম */
        break;
    case A_UP: go_up(); break;
    case A_HOME: go(getenv("HOME") ? getenv("HOME") : "/home", 1); break;
    case A_ROOT: go("/", 1); break;
    case A_TERM: terminal_here(); break;
    case A_LOCK: do_lock(); break;
    case A_HIDE: do_hide(); break;
    case A_SELALL:                               /* ধাপ ২৭ক-৩ */
        memset(mk, 1, (size_t)ne);
        if (sel < 0 && ne) sel = 0;
        break;
    case A_ABOUT:
        ui_msgbox("About Files",
                  "Files - the rozOS file manager (phase 14b)\n\n"
                  "Double-click or Enter: open   Backspace: up\n"
                  "F2 rename   Del delete   Ctrl+C/X/V copy/cut/paste\n"
                  "Ctrl+click / Shift+click / Ctrl+A: select several   Esc: none\n"
                  "Ctrl+N new folder   Ctrl+T terminal here   F5 refresh\n"
                  "Right-click: menu (Lock/Unlock, Hide/Unhide ...)   Ctrl+L lock/unlock\n"
                  "Source: /usr/src/gfx/files.c",
                  UI_MB_OK | UI_MB_INFO);
        break;
    }
}

/* ---------- আঁকা ---------- */
static const struct { const char *label; const char *path; char kind; } places[] = {
    { "Home", NULL, 'h' }, { "Root /", "/", 'f' }, { "Programs", "/bin", 'p' },
    { "Sources", "/usr/src", 'c' }, { "Images", "/usr/share/images", 'i' },
    { "Help pages", "/usr/share/help", 'e' }, { "Icons", "/usr/share/icons", 'g' }, { "Temp", "/tmp", 'f' },
    { "Disks /mnt", "/mnt", 'n' },                /* ধাপ ১৫ক: mount করা ডিস্ক */
    { "Trash", "", 'm' }                          /* ধাপ ৩৬ট: path "" = trash_files */
};
#define NPLACES ((int)(sizeof(places) / sizeof(places[0])))

/* ধাপ ২৮খ: ছকের মাপ (frame ঠিক করে, hit_index/draw_thumbs পড়ে) */
static int g_cols = 1, g_lx, g_ly, per_page = 1;

/* মাউসের নিচে কোন জিনিস (-1 = ফাঁকা) — List আর Thumbnails দুটোতেই */
static int hit_index(int mx, int my)
{
    int r;
    if (GRID) {
        int c = (mx - g_lx - 2) / CELL_W, row = (my - g_ly - 2) / CELL_H;
        if (mx < g_lx + 2 || my < g_ly + 2 || c >= g_cols) return -1;
        r = top + row * g_cols + c;
    } else {
        if (my < g_ly + 2) return -1;
        r = (my - g_ly - 2) / ROW_H + top;
    }
    return r >= 0 && r < ne ? r : -1;
}

/* ---------- ধাপ ৪১ত: ফোল্ডারের ভেতরের প্রথম ছবি (Windows 11-এর মতো) ----------
 * বড়/মাঝারি আইকনের ছকে ফোল্ডারের আইকনে ভেতরের নামের ক্রমে প্রথম ছবি (না থাকলে ভিডিও) উঁকি দেয়। খোঁজা পেছনের থ্রেডে
 * (প্রথম FP_SCAN-টা নাম), ফল ফোল্ডারের mtime ধরে মনে রাখা — ভেতরে কিছু বদলালে আবার। থাম্বনেইল librozthumb-এর। */
#define FP_N    256
#define FP_SCAN 300
struct fpeek { char *dir; long mtime; char *pick; long psize, pmtime; int state; unsigned used; };   /* state 0 খালি, 1 অপেক্ষায়, 2 খোঁজা চলছে, 3 শেষ */
static struct fpeek fpk[FP_N];
static pthread_mutex_t fp_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t fp_cv = PTHREAD_COND_INITIALIZER;
static int fp_up;
static unsigned fp_clock;
static volatile unsigned fp_gen;                 /* নতুন ফল এলে বাড়ে — আবার আঁকা */

static void *fp_worker(void *arg)
{
    (void)arg;
    for (;;) {
        char dir[300], best[300] = "", bestv[300] = "";
        int k, slot = -1, n = 0;
        unsigned u = 0;
        DIR *d;
        struct dirent *de;
        pthread_mutex_lock(&fp_mx);
        for (;;) {
            for (k = 0; k < FP_N; k++) if (fpk[k].state == 1 && (slot < 0 || fpk[k].used > u)) { slot = k; u = fpk[k].used; }
            if (slot >= 0) break;
            pthread_cond_wait(&fp_cv, &fp_mx);
        }
        fpk[slot].state = 2;
        snprintf(dir, sizeof(dir), "%s", fpk[slot].dir);
        pthread_mutex_unlock(&fp_mx);
        if ((d = opendir(dir)) != NULL) {
            while ((de = readdir(d)) != NULL && n++ < FP_SCAN) {
                const char *nm = de->d_name;
                if (nm[0] == '.') continue;
                if (has_ext(nm, ".png") || has_ext(nm, ".jpg") || has_ext(nm, ".jpeg") || has_ext(nm, ".bmp") ||
                    has_ext(nm, ".gif") || has_ext(nm, ".ppm") || has_ext(nm, ".tga") || has_ext(nm, ".webp")) {
                    if (!best[0] || strcasecmp(nm, best) < 0) snprintf(best, sizeof(best), "%s", nm);
                } else if (is_video_file(nm)) {
                    if (!bestv[0] || strcasecmp(nm, bestv) < 0) snprintf(bestv, sizeof(bestv), "%s", nm);
                }
            }
            closedir(d);
        }
        {
            char full[620];
            struct stat st;
            int ok = 0;
            if (best[0] || bestv[0]) {
                snprintf(full, sizeof(full), "%s/%s", dir, best[0] ? best : bestv);
                ok = stat(full, &st) == 0 && S_ISREG(st.st_mode) && (!best[0] || st.st_size <= 40L * 1024 * 1024);
            }
            pthread_mutex_lock(&fp_mx);
            if (fpk[slot].state == 2) {
                free(fpk[slot].pick);
                fpk[slot].pick = ok ? strdup(full) : NULL;
                fpk[slot].psize = ok ? (long)st.st_size : 0;
                fpk[slot].pmtime = ok ? (long)st.st_mtime : 0;
                fpk[slot].state = 3;
                fp_gen++;
            }
            pthread_mutex_unlock(&fp_mx);
        }
    }
    return NULL;
}

/* dir-এর উঁকি দেওয়া ছবি: 1 = আছে (*pick ... কপি), 0 = নেই, 2 = এখনো খোঁজা হচ্ছে */
static int fp_get(const char *dir, long mtime, char *pick, size_t n, long *psize, long *pmtime)
{
    int k, slot = -1, r;
    pthread_mutex_lock(&fp_mx);
    for (k = 0; k < FP_N; k++) if (fpk[k].dir && !strcmp(fpk[k].dir, dir)) { slot = k; break; }
    if (slot >= 0 && fpk[slot].state == 3 && fpk[slot].mtime != mtime) fpk[slot].state = 1;   /* ভেতরে বদলেছে */
    if (slot < 0) {
        unsigned old = ~0u;
        for (k = 0; k < FP_N; k++) {
            if (!fpk[k].dir) { slot = k; break; }
            if (fpk[k].state == 3 && fpk[k].used < old) { old = fpk[k].used; slot = k; }
        }
        if (slot < 0) { pthread_mutex_unlock(&fp_mx); return 0; }
        free(fpk[slot].dir);
        free(fpk[slot].pick);
        fpk[slot].pick = NULL;
        fpk[slot].dir = strdup(dir);
        fpk[slot].state = fpk[slot].dir ? 1 : 0;
    }
    fpk[slot].mtime = mtime;
    fpk[slot].used = ++fp_clock;
    if (fpk[slot].state == 1) {
        if (!fp_up) {
            pthread_t th;
            if (pthread_create(&th, NULL, fp_worker, NULL) == 0) { pthread_detach(th); fp_up = 1; }
        }
        pthread_cond_signal(&fp_cv);
    }
    r = fpk[slot].state == 3 ? (fpk[slot].pick ? 1 : 0) : fpk[slot].state ? 2 : 0;
    if (r == 1) {
        snprintf(pick, n, "%s", fpk[slot].pick);
        *psize = fpk[slot].psize;
        *pmtime = fpk[slot].pmtime;
    }
    pthread_mutex_unlock(&fp_mx);
    return r;
}

/* ভিডিওর থাম্বনেইলের মাঝে ছোট ▶ */
static void draw_play_mark(gfx_surface *s, int bx, int by, int tw, int th)
{
    int sz = tw < th ? tw : th, r = sz > 60 ? 13 : 9, cx = bx + tw / 2, cy = by + th / 2, y;
    gfx_fill_rect(s, cx - r, cy - r, 2 * r, 2 * r, GFX_RGB(20, 20, 24));
    gfx_rect(s, cx - r, cy - r, 2 * r, 2 * r, GFX_RGB(230, 230, 230));
    for (y = -r / 2; y <= r / 2; y++) {          /* ডান দিকে মুখ করা ত্রিভুজ */
        int w = (r / 2 - (y < 0 ? -y : y)) * 2 + 1;
        gfx_fill_rect(s, cx - r / 3, cy + y, w, 1, GFX_WHITE);
    }
}

/* ফোল্ডারের আইকনে ছবি: আইকন, তার ওপরে সাদা-কিনারার ছবি, শেষে আইকনের সামনের অংশ (নিচের দিক) আবার — ছবি ভেতরে ঢোকানো দেখায় */
static void draw_folder_peek(gfx_surface *s, int ix, int iy, int px, const gfx_surface *th)
{
    int front = iy + px * 40 / 100, fh = iy + px - front, maxw = px * 64 / 100, maxh = px * 48 / 100, tw, thh, bx, by, y;   /* আইকনের সামনের অংশ ~৩৯% থেকে */
    uint32_t *save;
    ui_draw_icon(s, ix, iy, px, "folder", 'f');
    if (fh <= 0 || ix < 0 || ix + px > s->w || iy < 0 || iy + px > s->h) return;   /* কিনারায় কাটা — শুধু আইকন */
    save = (uint32_t *)malloc((size_t)px * fh * 4);
    if (!save) return;
    for (y = 0; y < fh; y++) memcpy(save + (size_t)y * px, s->px + (size_t)(front + y) * s->stride + ix, (size_t)px * 4);
    tw = th->w; thh = th->h;
    if (tw * maxh > thh * maxw) { thh = thh * maxw / tw; tw = maxw; } else { tw = tw * maxh / thh; thh = maxh; }
    if (tw < 4 || thh < 4) { free(save); return; }
    bx = ix + (px - tw) / 2;
    by = front + px * 10 / 100 - thh;            /* নিচের অংশ সামনের ঢাকনার পেছনে, ওপরটা পেছনের অংশ ছাড়িয়ে */
    if (by < iy + 2) by = iy + 2;
    gfx_fill_rect(s, bx - 2, by - 2, tw + 4, thh + 4, GFX_WHITE);
    gfx_blit_scaled(s, bx, by, tw, thh, th);
    for (y = 0; y < fh; y++)                     /* সামনের ঢাকনা আবার ওপরে */
        memcpy(s->px + (size_t)(front + y) * s->stride + ix, save + (size_t)y * px, (size_t)px * 4);
    free(save);
}

static void draw_thumbs(gfx_surface *s, const struct ui_theme *t, int lx, int ly, int lw, int lh)
{
    int i, loaded = 0;
    for (i = 0; i < per_page + g_cols && top + i < ne; i++) {
        int idx = top + i, cx = lx + 2 + (i % g_cols) * CELL_W, cy = ly + 2 + (i / g_cols) * CELL_H;
        struct ent *e = &E[idx];
        char nm[40], full[300];
        const char *name = e->disp ? e->disp : e->name;
        int maxc = view_size == 1 ? 11 : 15;
        if (cy > ly + lh) break;
        if (mk[idx]) gfx_fill_rect(s, cx + 2, cy + 2, CELL_W - 4, CELL_H - 4, t->select);
        if (idx == sel) gfx_rect(s, cx + 2, cy + 2, CELL_W - 5, CELL_H - 5, mk[idx] ? GFX_WHITE : t->select);
        if (page == 3) {                         /* ধাপ ৩৮ট: ডিস্কের ঘর — আইকন, নাম, ভরা-বার, "X free of Y" */
            int bx = cx + 76, bw = CELL_W - 92, used = 0;
            char sz[64];
            uint32_t fg = mk[idx] ? GFX_WHITE : t->field_text;
            ui_draw_icon(s, cx + 12, cy + 16, 48, e->image, e->kind);
            gfx_set_clip(s, bx, cy, bw, CELL_H);
            gfx_text(s, NULL, bx, cy + 12, name, fg);
            gfx_set_clip(s, lx + 2, ly + 2, lw - 4, lh - 4);
            if (e->dtot > 0 && !is_disc(e)) {    /* ধাপ ৪১ল: ডিস্কে লেখা যায় না, "ভরা" লাল বার নয় */
                used = (int)((e->dtot - e->dfree) * 1000 / e->dtot);
                gfx_fill_rect(s, bx, cy + 34, bw, 12, t->dark);
                gfx_fill_rect(s, bx, cy + 34, bw * used / 1000, 12, used >= 900 ? GFX_RGB(218, 38, 38) : t->accent);
                gfx_rect(s, bx, cy + 34, bw, 12, t->light2);
            }
            size_text(sz, sizeof(sz), e);
            gfx_text(s, NULL, bx, cy + 52, e->dtot > 0 ? sz : is_phone(e->name) ? (ph_note[0] ? "Unlock it and tap Allow" : "Phone") : "size unknown", mk[idx] ? GFX_WHITE : t->text_dim);
            continue;
        }
        if (view_size == 2) {                    /* ধাপ ৩৮জ: Small icons — ছোট আইকন আর পাশে নাম, সারি ধরে */
            ui_draw_icon(s, cx + 6, cy + 5, 16, e->image, e->kind);
            gfx_set_clip(s, cx + 26, cy, CELL_W - 30, CELL_H);
            gfx_text(s, NULL, cx + 28, cy + 5, name, mk[idx] ? GFX_WHITE : e->hidden ? t->text_dim : t->field_text);
            gfx_set_clip(s, lx + 2, ly + 2, lw - 4, lh - 4);
            continue;
        }
        /* ছবি: দেখা দিলে তবেই, প্রতি ফ্রেমে একটা তৈরি (উইন্ডো সাড়া দিতে থাকে)। ধাপ ২৮চ-১:
         * librozthumb — RAM-এ থাকলে সাথে সাথে (ফোল্ডার আবার পড়লেও), নইলে ডিস্ক-ক্যাশ/EXIF */
        {
            const gfx_surface *th = NULL;
            int tst = ROZTHUMB_BAD;
            int vid = e->kind == 'd' && is_video_file(e->name);   /* ধাপ ৪১ত: ভিডিওরও (ffmpeg থাকলে) */
            if (page == 4) {                     /* ধাপ ৪১ম: ফোনের ছবি — ছোটটা আগে /tmp-তে আসে */
                long ts = 0;
                int pr = e->kind == 'i' ? ph_thumb(cwd, e->ph, full, sizeof(full), &ts) : 0;
                if (pr == 2) loaded = 1;
                if (pr == 1) {
                    th = rozthumb_peek_fit(full, ts, e->mtime, THUMB_W, THUMB_H, &tst);
                    if (tst == ROZTHUMB_NONE || tst == ROZTHUMB_PENDING) { rozthumb_request(full, ts, e->mtime); loaded = 1; }
                }
            } else if ((e->kind == 'i' && e->size <= 40L * 1024 * 1024) || vid) {
                join(full, sizeof(full), cwd, e->name);
                th = rozthumb_peek_fit(full, e->size, e->mtime, THUMB_W, THUMB_H, &tst);   /* ২৮চ-৩: মসৃণ ছোট */
                /* ২৮চ-২: পেছনের থ্রেডে — দেখা ঘর চাইলে তালিকার ওপরে ওঠে */
                if (tst == ROZTHUMB_NONE || tst == ROZTHUMB_PENDING) { rozthumb_request(full, e->size, e->mtime); loaded = 1; }
            }
            if (th) {
                int tw = th->w, thh = th->h, bx, by;
                if (tw > THUMB_W || thh > THUMB_H) {               /* (peek_fit-এর পরে হয় না — নিরাপত্তা) */
                    if (tw * THUMB_H > thh * THUMB_W) { thh = thh * THUMB_W / tw; tw = THUMB_W; }
                    else { tw = tw * THUMB_H / thh; thh = THUMB_H; }
                }
                bx = cx + (CELL_W - tw) / 2;
                by = cy + 8 + (THUMB_H - thh) / 2;
                if (tw == th->w && thh == th->h) gfx_blit(s, bx, by, th, 0, 0, -1, -1);
                else gfx_blit_scaled(s, bx, by, tw, thh, th);
                gfx_rect(s, bx - 1, by - 1, tw + 2, thh + 2, t->dark);
                if (vid) draw_play_mark(s, bx, by, tw, thh);   /* ধাপ ৪১ত */
            } else if (e->kind == 'f' && e->isdir && !e->locked && page != 2 && page != 4) {   /* ধাপ ৪১ত: ফোল্ডারে ভেতরের ছবি */
                char pk[620];
                long psz = 0, pmt = 0;
                const gfx_surface *pt = NULL;
                int fr, pst = ROZTHUMB_BAD;
                join(full, sizeof(full), cwd, e->name);
                fr = fp_get(full, e->mtime, pk, sizeof(pk), &psz, &pmt);
                if (fr == 2) loaded = 1;
                if (fr == 1) {
                    pt = rozthumb_peek_fit(pk, psz, pmt, ROZTHUMB_W, ROZTHUMB_H, &pst);
                    if (pst == ROZTHUMB_NONE || pst == ROZTHUMB_PENDING) { rozthumb_request(pk, psz, pmt); loaded = 1; }
                }
                if (pt) draw_folder_peek(s, cx + (CELL_W - icon_px) / 2, cy + 8 + (THUMB_H - icon_px) / 2, icon_px, pt);
                else ui_draw_icon(s, cx + (CELL_W - icon_px) / 2, cy + 8 + (THUMB_H - icon_px) / 2, icon_px, e->image, e->kind);
            } else {
                ui_draw_icon(s, cx + (CELL_W - icon_px) / 2, cy + 8 + (THUMB_H - icon_px) / 2, icon_px, e->image, e->kind);
            }
        }
        if ((int)strlen(name) > maxc) snprintf(nm, sizeof(nm), "%.*s..", maxc - 2, name);
        else snprintf(nm, sizeof(nm), "%s", name);
        ui_label_center(s, cx, cy + THUMB_H + (view_size == 1 ? 10 : 14), CELL_W, 20, nm,
                        mk[idx] ? GFX_WHITE : e->hidden ? t->text_dim : t->field_text);
    }
    /* ২৮চ-২: থ্রেড কাজ করছে — ১০০ ms পরপর আবার আঁকা (lockdlg চললে তার নিজের tick) */
    if (!child_pid) U.tick_ms = loaded || rozthumb_pending() ? 100 : 0;
}

/* ---------- ধাপ ৩৭ঘ: অর্থ দিয়ে খোঁজা ----------
 * ঠিকানার সারির ডানে খোঁজার ঘর; Enter → পেছনে `rozsearch search --plain` (llama প্যাকেজ), ফল ঘরের নিচে
 * ভাসমান প্যানেলে। সারিতে ক্লিক = খোলা (ফাইলের ধরন অনুযায়ী), ফোল্ডারের আইকন = ফোল্ডারে দেখানো। */
#define SP_MAX 10
static int sp_click;
#define SP_ROW 54
static int sp_open, sp_fd = -1, sp_len, sp_n, sp_x, sp_y, sp_w, sp_h, sp_bx, sp_bw;
static pid_t sp_pid, sp_reap;
static long sp_t0;
static char sp_buf[8192], sp_msg[200], sp_code[16];
static struct { char path[512]; char snip[160]; int score, isdir; } sp_res[SP_MAX];

static void sp_cancel(void)
{
    if (sp_fd >= 0) { close(sp_fd); sp_fd = -1; }
    if (sp_pid > 0) { kill(sp_pid, SIGKILL); waitpid(sp_pid, NULL, 0); sp_pid = 0; }
}

static void sp_start(void)
{
    int pfd[2];
    pid_t pid;
    sp_cancel();
    sp_open = 1;
    sp_n = 0;
    sp_len = 0;
    sp_msg[0] = sp_code[0] = '\0';
    if (access("/usr/bin/rozsearch", X_OK) != 0) {
        snprintf(sp_code, sizeof(sp_code), "noengine");
        snprintf(sp_msg, sizeof(sp_msg), "Search by meaning needs the AI engine (the llama package, with rozsearch).");
        return;
    }
    if (pipe(pfd) < 0) { snprintf(sp_msg, sizeof(sp_msg), "Cannot start the search"); return; }
    pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); snprintf(sp_msg, sizeof(sp_msg), "Cannot start the search"); return; }
    if (pid == 0) {
        int fd;
        dup2(pfd[1], 1);
        fd = open("/dev/null", O_RDWR);
        if (fd >= 0) { dup2(fd, 0); dup2(fd, 2); }
        for (fd = 3; fd < 256; fd++) close(fd);
        execl("/usr/bin/rozsearch", "rozsearch", "search", "--plain", "-n", "10", "--", sp_q, (char *)NULL);
        _exit(127);
    }
    close(pfd[1]);
    fcntl(pfd[0], F_SETFL, fcntl(pfd[0], F_GETFL) | O_NONBLOCK);
    sp_fd = pfd[0];
    sp_pid = pid;
    sp_t0 = gfx_ticks_ms();
}

static void sp_parse(void)
{
    char *line = sp_buf, *nl;
    sp_buf[sp_len] = '\0';
    while ((nl = strchr(line, '\n'))) {
        char *f[4] = { line, NULL, NULL, NULL }, *c;
        int k = 1;
        *nl = '\0';
        for (c = line; *c && k < 4; c++) if (*c == '\t') { *c = '\0'; f[k++] = c + 1; }
        if (f[0][0] == 'R' && k >= 3 && sp_n < SP_MAX && f[2][0] == '/') {
            struct stat st;
            snprintf(sp_res[sp_n].path, sizeof(sp_res[sp_n].path), "%s", f[2]);
            snprintf(sp_res[sp_n].snip, sizeof(sp_res[sp_n].snip), "%s", k >= 4 ? f[3] : "");
            sp_res[sp_n].score = atoi(f[1]);
            sp_res[sp_n].isdir = stat(f[2], &st) == 0 && S_ISDIR(st.st_mode);
            sp_n++;
        } else if (f[0][0] == 'I' && k >= 2) {
            snprintf(sp_msg, sizeof(sp_msg), "%s", f[1]);
        } else if (f[0][0] == 'E' && k >= 3) {
            snprintf(sp_code, sizeof(sp_code), "%s", f[1]);
            snprintf(sp_msg, sizeof(sp_msg), "%s", f[2]);
        }
        line = nl + 1;
    }
}

static void sp_poll(void)
{
    if (sp_reap > 0 && waitpid(sp_reap, NULL, WNOHANG) != 0) sp_reap = 0;
    if (sp_fd < 0) return;
    for (;;) {
        ssize_t n = read(sp_fd, sp_buf + sp_len, sizeof(sp_buf) - 1 - (size_t)sp_len);
        if (n > 0) { sp_len += (int)n; if (sp_len < (int)sizeof(sp_buf) - 1) continue; n = 0; }
        if (n == 0) {
            close(sp_fd);
            sp_fd = -1;
            if (waitpid(sp_pid, NULL, WNOHANG) == 0) sp_reap = sp_pid;
            sp_pid = 0;
            sp_parse();
            if (!sp_n && !sp_msg[0]) snprintf(sp_msg, sizeof(sp_msg), "nothing found by meaning");
        }
        break;
    }
    if (sp_fd >= 0 && gfx_ticks_ms() - sp_t0 > 30000) {
        sp_cancel();
        snprintf(sp_msg, sizeof(sp_msg), "The search took too long - try again");
    }
}

/* ফলের ফোল্ডারে গিয়ে ফাইলটা বাছাই; open = খোলাও */
static void sp_go(int i, int open)
{
    char dir[512];
    const char *sl = strrchr(sp_res[i].path, '/'), *name;
    int k;
    if (!sl) return;
    snprintf(dir, sizeof(dir), "%.*s", sl == sp_res[i].path ? 1 : (int)(sl - sp_res[i].path), sp_res[i].path);
    name = sl + 1;
    sp_open = 0;
    go(dir, 1);
    for (k = 0; k < ne; k++) if (!strcmp(E[k].name, name)) { sel = k; mark_only(k); break; }
    if (k < ne && open) open_entry(k, 0);
}

/* লেখা w চওড়ায় এক লাইনে (UTF-8 না কেটে), শেষে .. */
static void sp_text(gfx_surface *s, int x, int y, int w, const char *txt, uint32_t col)
{
    gfx_set_clip(s, x, y - 2, w, 20);
    gfx_text(s, NULL, x, y, txt, col);
    gfx_reset_clip(s);
}

static void sp_draw(gfx_surface *s, const struct ui_theme *t, int click)
{
    int i, y, hit = -1, folder_hit = -1, rows = sp_n;
    uint32_t bg = t->window_bg, line = ug_mix(t->window_bg, t->text, 18);
    int msg_h = (sp_fd >= 0 || sp_msg[0]) ? (sp_code[0] && strcmp(sp_code, "other") ? 92 : 40) : 0;
    sp_h = 36 + rows * SP_ROW + msg_h + 8;
    if (sp_y + sp_h > U.h - STATUS_H) sp_h = U.h - STATUS_H - sp_y;
    ug_shadow(s, sp_x, sp_y, sp_w, sp_h, 8, 12, 60);
    ug_fill_rrect(s, sp_x, sp_y, sp_w, sp_h, 8, bg);
    ug_stroke_rrect(s, sp_x, sp_y, sp_w, sp_h, 8, line);
    ug_glyph(s, UG_SEARCH, sp_x + 12, sp_y + 10, 16, t->text_dim);
    {
        char h[240];
        snprintf(h, sizeof(h), "By meaning: %s", sp_q);
        sp_text(s, sp_x + 36, sp_y + 10, sp_w - 80, h, t->text_dim);
    }
    {                                                       /* বন্ধের আইকন */
        int cx = sp_x + sp_w - 30, cy = sp_y + 6, hov = ui_hover(&U, cx, cy, 24, 24);
        if (hov) ug_fill_rrect(s, cx, cy, 24, 24, 6, ug_mix(bg, t->text, 12));
        ug_glyph(s, UG_CLOSE, cx + 4, cy + 4, 16, t->text);
        if (hov && click) { sp_open = 0; sp_cancel(); return; }
    }
    y = sp_y + 36;
    gfx_set_clip(s, sp_x + 1, sp_y + 1, sp_w - 2, sp_h - 2);
    for (i = 0; i < rows && y + SP_ROW <= sp_y + sp_h; i++, y += SP_ROW) {
        const char *sl = strrchr(sp_res[i].path, '/'), *img;
        char kind = 'd', dir[512];
        int hov = ui_hover(&U, sp_x + 4, y, sp_w - 8, SP_ROW - 2), fx = sp_x + sp_w - 40, fh;
        snprintf(dir, sizeof(dir), "%.*s", sl ? (int)(sl - sp_res[i].path) : 0, sp_res[i].path);
        fh = ui_hover(&U, fx, y + 13, 28, 28);
        if (hov) { ug_fill_rrect(s, sp_x + 4, y, sp_w - 8, SP_ROW - 2, 6, ug_mix(bg, t->text, 10)); hit = i; }
        img = ui_file_icon(sl ? sl + 1 : sp_res[i].path, sp_res[i].isdir, 0, &kind);
        ui_draw_icon(s, sp_x + 12, y + 11, 32, img, kind);
        sp_text(s, sp_x + 54, y + 4, sp_w - 110, sl ? sl + 1 : sp_res[i].path, t->text);
        sp_text(s, sp_x + 54, y + 20, sp_w - 110, sp_res[i].snip[0] ? sp_res[i].snip : dir, t->text_dim);
        if (sp_res[i].snip[0]) sp_text(s, sp_x + 54, y + 36, sp_w - 110, dir, ug_mix(t->text_dim, bg, 35));
        if (hov) {                                          /* ফোল্ডারে দেখানোর আইকন */
            if (fh) { ug_fill_rrect(s, fx, y + 13, 28, 28, 6, ug_mix(bg, t->text, 20)); folder_hit = i; }
            ug_glyph(s, UG_FOLDER_OPEN, fx + 5, y + 18, 18, t->text);
        }
    }
    if (msg_h) {
        int my = y + 6;
        if (sp_fd >= 0) {
            ug_glyph(s, UG_SEARCH, sp_x + 14, my + 2, 16, t->text_dim);
            sp_text(s, sp_x + 38, my + 2, sp_w - 52, "Searching by meaning...", t->text_dim);
        } else {
            sp_text(s, sp_x + 14, my + 2, sp_w - 28, sp_msg, t->text_dim);
            if (!strcmp(sp_code, "nomodel") || !strcmp(sp_code, "noengine")) {
                int ix = sp_x + 14, iy = my + 30, hov = ui_hover(&U, ix, iy, sp_w - 28, 40);
                const char *cap = !strcmp(sp_code, "nomodel") ? "Download the search model (334 MB, once)"
                                                             : "Install or update the AI engine";
                if (hov) ug_fill_rrect(s, ix, iy, sp_w - 28, 40, 8, ug_mix(bg, t->text, 10));
                ug_glyph(s, UG_DOWNLOAD, ix + 8, iy + 10, 20, t->accent);
                sp_text(s, ix + 38, iy + 12, sp_w - 80, cap, t->accent);
                if (hov && click) {
                    const char *av[5];
                    av[0] = "rozterm"; av[1] = "-w"; av[2] = "-e";
                    av[3] = !strcmp(sp_code, "nomodel") ? "rozai pull embeddinggemma" : "rozpkg update && rozpkg install llama";
                    av[4] = NULL;
                    ui_launch(av, NULL);
                    sp_open = 0;
                }
            }
        }
    }
    gfx_reset_clip(s);
    if (click && folder_hit >= 0) sp_go(folder_hit, 0);
    else if (click && hit >= 0) sp_go(hit, 1);
}

/* ---------- ধাপ ৩৮জ: Windows 11-ধাঁচের ছোট আইকন-বোতাম (hover-এ নাম), বাঁ প্যানেলের সারি ---------- */
static const char *tip_txt;
static int tip_x, tip_y;

static int ficon(int x, int y, int w, int h, int glyph, const char *label, const char *tip, int enabled)
{
    const struct ui_theme *t = ui_theme_get();
    int hov = ui_hover(&U, x, y, w, h);
    uint32_t col = enabled ? t->text : t->text_dim;
    if (hov && enabled) gfx_fill_round_rect(U.s, x, y, w, h, 5, t->face_hover);
    if (hov && tip) { tip_txt = tip; tip_x = x; tip_y = y + h + 4; }
    if (label) {
        ug_glyph(U.s, glyph, x + 8, y + (h - 18) / 2, 18, enabled ? t->accent : col);
        gfx_text(U.s, NULL, x + 32, y + (h - 16) / 2, label, col);
    } else ug_glyph(U.s, glyph, x + (w - 18) / 2, y + (h - 18) / 2, 18, col);
    return enabled && hov && U.pressed;
}

static void draw_tip(void)
{
    const struct ui_theme *t = ui_theme_get();
    int tw, x;
    if (!tip_txt) return;
    tw = gfx_text_width(NULL, tip_txt) + 14;
    x = tip_x + tw > U.w - 4 ? U.w - 4 - tw : tip_x;
    gfx_fill_round_rect(U.s, x, tip_y, tw, 24, 4, t->face);
    gfx_rect(U.s, x, tip_y, tw, 24, t->dark);
    gfx_text(U.s, NULL, x + 7, tip_y + 4, tip_txt, t->text);
    tip_txt = NULL;
}

/* বাঁ প্যানেলের এক সারি: glyph (বা image/kind আইকন) আর নাম; flags 1 = ডানে পিন চিহ্ন, 2 = path দিয়ে শুরু হলেও
 * "এখানে" দেখানো (ডিস্ক)। ফেরত: 1 = বাঁ-ক্লিক, 2 = ডান-ক্লিক, 0 = কিছু না */
static int nav_item(int x, int py, int w, int glyph, const char *image, char kind, const char *label,
                    const char *path, int flags, int ly, int lh)
{
    const struct ui_theme *t = ui_theme_get();
    size_t L = strlen(path);
    int cur = !strcmp(path, "::home") ? page == 1 : !strcmp(path, "::gallery") ? page == 2 :   /* ধাপ ৩৮ঝ */
              !strcmp(path, "::pc") ? page == 3 :                                          /* ধাপ ৩৮ট */
              (!page || page == 4) && path[0] && (!strcmp(path, cwd) ||
              ((flags & 2) && !strncmp(cwd, path, L) && (cwd[L] == '\0' || cwd[L] == '/')));
    int vis = py + NAV_ROW > ly && py < ly + lh;
    int hov = vis && U.my >= ly && U.my < ly + lh && ui_hover(&U, 4, py, w - 8, NAV_ROW - 2);
    if (!vis) return 0;
    if (cur || hov) gfx_fill_round_rect(U.s, 4, py, w - 8, NAV_ROW - 2, 4, cur ? t->select : t->face_hover);
    if (cur) gfx_fill_rect(U.s, 4, py + 7, 3, NAV_ROW - 16, t->accent);
    if (glyph != UG_NONE) ug_glyph(U.s, glyph, x + 14, py + 4, 18, cur ? GFX_WHITE : t->text);
    else if (image) ui_draw_icon(U.s, x + 14, py + 5, 16, image, kind);
    else ui_icon(U.s, x + 14, py + 5, kind, t->text);
    gfx_text(U.s, NULL, x + 40, py + 5, label, cur ? GFX_WHITE : t->text);
    if (flags & 1) ug_glyph(U.s, UG_PIN, w - 26, py + 6, 14, t->text_dim);
    if (hov && U.pressed) { U.pressed = 0; return 1; }
    if (hov && U.rpressed) { U.rpressed = 0; return 2; }
    return 0;
}

/* ---------- ধাপ ৩৮ঝ: Home পাতার ওপরের অংশ আর Details প্যানেল ---------- */
static int col_x[4], col_w3, det_x, det_y, det_h;

/* Quick access (পিন করা ফোল্ডার বড় করে) আর Recent | Favorites — কত উচ্চতা নিল তা ফেরত */
static int home_section(gfx_surface *s, const struct ui_theme *t, int x, int y, int w)
{
    int cols, k, tw = 230, th = 56, rows, yy = y + 8, nqs = 0;
    char go_to[512] = "";
    static unsigned qa_sel;                      /* ধাপ ৩৮ঞ: Ctrl+ক্লিকে কয়েকটা টাইল বাছাই (bit = পিনের ক্রম) */
    for (k = 0; k < npins && k < 32; k++) if (qa_sel & (1u << k)) nqs++;
    gfx_text(s, NULL, x + 12, yy, "Quick access", t->text);
    yy += 26;
    cols = (w - 16) / (tw + 8);
    if (cols < 1) cols = 1;
    for (k = 0; k < npins; k++) {
        int cx = x + 10 + (k % cols) * (tw + 8), cy = yy + (k / cols) * (th + 6);
        int hov = ui_hover(&U, cx, cy, tw, th);
        const char *b = strrchr(pins[k], '/');
        const char *nm = !strcmp(pins[k], home_dir()) ? "Home folder" : b && b[1] ? b + 1 : pins[k];
        if (k < 32 && (qa_sel & (1u << k))) gfx_fill_round_rect(s, cx, cy, tw, th, 6, t->select);   /* ৩৮ঞ */
        else if (hov) gfx_fill_round_rect(s, cx, cy, tw, th, 6, t->face_hover);
        ui_draw_icon(s, cx + 8, cy + 8, 40, known_icon(pins[k]) ? known_icon(pins[k]) : "folder", 'f');   /* ৩৮ঞ */
        gfx_set_clip(s, cx + 56, cy, tw - 60, th);
        gfx_text(s, NULL, cx + 58, cy + 9, nm, t->text);
        gfx_text(s, NULL, cx + 76, cy + 30, "Pinned", t->text_dim);
        gfx_reset_clip(s);
        ug_glyph(s, UG_PIN, cx + 58, cy + 31, 14, t->text_dim);
        if (hov && U.pressed && (U.mods & GFX_MOD_CTRL) && k < 32) { U.pressed = 0; qa_sel ^= 1u << k; }   /* ৩৮ঞ */
        else if (hov && U.pressed) { U.pressed = 0; qa_sel = 0; snprintf(go_to, sizeof(go_to), "%s", pins[k]); }
        else if (hov && U.rpressed && k < 32 && (qa_sel & (1u << k)) && nqs > 1) {   /* ৩৮ঞ: বাছাই করা সব একসাথে */
            struct ui_menuitem um[1];
            char lb[64];
            int j;
            snprintf(lb, sizeof(lb), "Unpin %d folders from Quick access", nqs);
            um[0].label = lb; um[0].shortcut = NULL; um[0].id = 1;
            U.rpressed = 0;
            if (ui_popup_menu(um, 1, U.mx, U.my) == 1) {
                char rm[32][512];
                int nr = 0;
                for (j = 0; j < npins && j < 32; j++) if (qa_sel & (1u << j)) snprintf(rm[nr++], sizeof(rm[0]), "%s", pins[j]);
                for (j = 0; j < nr; j++) pin_toggle(rm[j]);
                snprintf(status_msg, sizeof(status_msg), "%d folders unpinned", nr);
                qa_sel = 0;
                break;
            }
        }
        else if (hov && U.rpressed) {
            static const struct ui_menuitem qm[] = { { "Open", NULL, 1 }, { "Open in new tab", NULL, 2 },
                                                     { "Unpin from Quick access", NULL, 3 } };
            int a = ui_popup_menu(qm, 3, U.mx, U.my);
            char pk[512];
            U.rpressed = 0;
            snprintf(pk, sizeof(pk), "%s", pins[k]);
            if (a == 1) snprintf(go_to, sizeof(go_to), "%s", pk);
            else if (a == 2) tab_new(pk);
            else if (a == 3) { pin_toggle(pk); qa_sel = 0; break; }
        }
    }
    rows = (npins + cols - 1) / cols;
    yy += rows * (th + 6) + 8;
    for (k = 0; k < 2; k++) {                    /* Recent | Favorites */
        static const char *const lab[2] = { "Recent", "Favorites" };
        int bx = x + 10 + k * 116, on = home_tab == k, hov = ui_hover(&U, bx, yy, 110, 30);
        gfx_fill_round_rect(s, bx, yy, 110, 30, 15, on ? t->accent : hov ? t->face_hover : t->face);
        ug_glyph(s, k ? UG_STAR : UG_REFRESH, bx + 12, yy + 7, 16, on ? GFX_WHITE : t->text);
        gfx_text(s, NULL, bx + 36, yy + 7, lab[k], on ? GFX_WHITE : t->text);
        if (hov && U.pressed && !on) { U.pressed = 0; home_tab = k; read_dir(NULL); }
    }
    yy += 40;
    if (go_to[0]) go(go_to, 1);
    return yy - y;
}

static void draw_details(gfx_surface *s, const struct ui_theme *t)
{
    int x = det_x, y = det_y, w = U.w - det_x, h = det_h, yy, nm = marked_count();
    char p[700], v[64];
    if (!details_on || w < 120) return;
    gfx_fill_rect(s, x, y, w, h, t->face);
    gfx_vline(s, x, y, h, t->dark);
    gfx_set_clip(s, x + 1, y, w - 1, h);
    yy = y + 16;
    if (nm > 1) {                                /* কয়েকটা বাছা: কয়টা আর মোট মাপ */
        unsigned long long tot = 0;
        int j, nd = 0;
        for (j = 0; j < ne; j++) if (mk[j]) { if (E[j].isdir) nd++; else tot += (unsigned long long)E[j].size; }
        ug_glyph(s, UG_COPY, x + (w - 64) / 2, yy, 64, t->text_dim);
        yy += 84;
        snprintf(p, sizeof(p), "%d items selected", nm);
        gfx_text(s, NULL, x + 16, yy, p, t->text);
        fmt_bytes(v, sizeof(v), tot);
        snprintf(p, sizeof(p), "%s in files%s", v, nd ? ", plus folders" : "");
        gfx_text(s, NULL, x + 16, yy + 24, p, t->text_dim);
    } else if (sel >= 0 && sel < ne) {
        struct ent *e = &E[sel];
        static char last[700];
        static struct statx sx;
        static int have;
        const gfx_surface *th = NULL;
        int tst = ROZTHUMB_BAD, k;
        join(p, sizeof(p), cwd, e->name);
        if (strcmp(last, p)) {
            snprintf(last, sizeof(last), "%s", p);
            have = statx(AT_FDCWD, p, 0, STATX_BASIC_STATS | STATX_BTIME, &sx) == 0;
        }
        if (page == 4) {                         /* ধাপ ৪১ম */
            char tp[200];
            long ts = 0;
            int pr = e->kind == 'i' ? ph_thumb(cwd, e->ph, tp, sizeof(tp), &ts) : 0;
            if (pr == 1) {
                th = rozthumb_peek_fit(tp, ts, e->mtime, w - 32, 180, &tst);
                if (tst == ROZTHUMB_NONE || tst == ROZTHUMB_PENDING) { rozthumb_request(tp, ts, e->mtime); if (!child_pid) U.tick_ms = 100; }
            }
        } else if (e->kind == 'i' && e->size <= 40L * 1024 * 1024) {
            th = rozthumb_peek_fit(p, e->size, e->mtime, w - 32, 180, &tst);
            if (tst == ROZTHUMB_NONE || tst == ROZTHUMB_PENDING) { rozthumb_request(p, e->size, e->mtime); if (!child_pid) U.tick_ms = 100; }
        }
        if (th) {
            gfx_blit(s, x + (w - th->w) / 2, yy, th, 0, 0, -1, -1);
            yy += th->h + 16;
        } else {
            ui_draw_icon(s, x + (w - 96) / 2, yy, 96, e->image, e->kind);
            yy += 112;
        }
        gfx_text(s, NULL, x + 16, yy, e->disp ? e->disp : e->name, t->text);
        yy += 24;
        gfx_text(s, NULL, x + 16, yy, e->type, t->text_dim);
        yy += 34;
        gfx_hline(s, x + 16, yy - 8, w - 32, t->dark);
        {
            const char *lab[5] = { "Size", "Created", "Modified", "Accessed", "Location" };
            for (k = 0; k < 5; k++) {
                char val[700];
                if (k == 0) { size_text(val, sizeof(val), e); if (!val[0]) snprintf(val, sizeof(val), "Right-click > Properties"); }   /* ৩৮ট */
                else if (k == 1) { if (have && (sx.stx_mask & STATX_BTIME)) date_text(val, sizeof(val), (long)sx.stx_btime.tv_sec); else snprintf(val, sizeof(val), "-"); }
                else if (k == 2) date_text(val, sizeof(val), have ? (long)sx.stx_mtime.tv_sec : e->mtime);
                else if (k == 3) date_text(val, sizeof(val), have ? (long)sx.stx_atime.tv_sec : 0);
                else snprintf(val, sizeof(val), "%s", e->loc ? e->loc : page == 4 ? ph_label(cwd) : cwd);
                gfx_text(s, NULL, x + 16, yy, lab[k], t->text_dim);
                gfx_text(s, NULL, x + 96, yy, val, t->text);
                yy += 24;
            }
        }
    } else {                                     /* কিছু বাছা নেই: এই জায়গা */
        const char *b = strrchr(cwd, '/');
        ui_draw_icon(s, x + (w - 96) / 2, yy, 96, page == 2 ? "image-file" : page == 3 ? "this-pc" : "folder", page == 2 ? 'i' : 'f');
        yy += 112;
        gfx_text(s, NULL, x + 16, yy, page ? page_label() : b && b[1] ? b + 1 : "/", t->text);
        snprintf(p, sizeof(p), "%d items", ne);
        gfx_text(s, NULL, x + 16, yy + 24, p, t->text_dim);
        gfx_text(s, NULL, x + 16, yy + 56, "Select a file to see its details.", t->text_dim);
    }
    gfx_reset_clip(s);
}

static int ph_present;                           /* ধাপ ৪১ম: /dev/mtp0 আছে (main দেখে) */

static void frame(void)
{
    const struct ui_theme *t = ui_theme_get();
    gfx_surface *s = U.s;
    int W = U.w, H = U.h, x, y, ly, lh, lx, lw, rows, i, saved_key = 0, saved_mods = 0;
    clip_load();                                 /* ধাপ ২৮ক: অন্য প্রোগ্রামের Copy/Cut */
    /* ধাপ ২৮চ-৩: ইউজার কিছু করলে থাম্বনেইলের থ্রেড থামে; Thumbnails-এ শুধু অপেক্ষার tick আর
     * নতুন থাম্বনেইল আসেনি — আঁকা/পাঠানো বাদ (Files-এর পুরো উইন্ডো আঁকা ভারী) */
    {
        static unsigned last_gen;
        static int lmx = -1, lmy = -1;
        unsigned gen = rozthumb_generation() + fp_gen + ph_rev;   /* ৪১ত: ফোল্ডারের ছবির খোঁজ শেষ হলেও আবার আঁকা */
        int input = U.key || U.pressed || U.released || U.rpressed || U.wheel || U.resized || U.mx != lmx || U.my != lmy ||
                    U.mb_open;
        lmx = U.mx;
        lmy = U.my;
        if (input) rozthumb_busy();
        if (GRID && !input && gen == last_gen && !U.focus && !child_pid && sp_fd < 0 && ocr_pid <= 0 && rozthumb_pending()) {
            U.skip_present = 1;
            return;
        }
        last_gen = gen;
    }
    if (U.pressed || U.key) status_msg[0] = '\0';    /* নতুন কাজে পুরোনো বার্তা মুছে যায় */
    {                                            /* ধাপ ৩৭ঘ: খোঁজার প্যানেলের ক্লিক তালিকায় যায় না */
        sp_poll();
        ocr_poll();                              /* ধাপ ৩৭ঙ */
        phone_poll();                            /* ধাপ ৪১ম */
        sp_click = 0;
        if (sp_open && (U.pressed || U.released || U.rpressed || U.wheel)) {
            int in = U.mx >= sp_x && U.mx < sp_x + sp_w && U.my >= sp_y && U.my < sp_y + sp_h;
            int inbox = U.mx >= sp_bx && U.mx < sp_bx + sp_bw && U.my >= TAB_H && U.my < TAB_H + TOOL_H;   /* ধাপ ৩৮জ/ঝ: খোঁজার ঘর ট্যাবের নিচের সারিতে */
            if (in) { sp_click = U.pressed; U.pressed = U.released = U.rpressed = 0; U.wheel = 0; }
            else if (U.pressed && !inbox) sp_open = 0;
        }
        if (sp_open && U.key == GFX_KEY_ESC) { sp_open = 0; sp_cancel(); U.key = 0; }
    }
    /* লেখার ঘরে টাইপ চলছে: কী মেনুর শর্টকাটে নয়, ঘরেই যাবে (Delete যেন ফাইল না মোছে) */
    /* ধাপ ২৮খ; ২৮চ-৩: Ctrl+1/Ctrl+2 লেখার ঘরে (Location) কার্সর থাকলেও — এটা লেখা নয় */
    if ((U.mods & GFX_MOD_CTRL) && U.key >= '1' && U.key <= '4') {   /* ধাপ ৩৮জ: 3 = মাঝারি, 4 = ছোট আইকন */
        view_thumbs = U.key != '1';
        if (U.key != '1') set_view_size(U.key == '2' ? 0 : U.key == '3' ? 1 : 2);
        top = 0;
        prefs_save();
        U.key = 0;
    }
    /* ধাপ ৩৮জ: মেনুবার নেই (Windows 11) — আগের মেনুর শর্টকাট (Ctrl+C, F2, Del, F5 …) এখানে ধরা;
     * F10 = "…" মেনু; Alt+← / Alt+→ / Alt+↑ = Back / Forward / Up; Ctrl+F = খোঁজার ঘর */
    {
        static int more_req;
        (void)saved_key; (void)saved_mods;
        view_items[1].label = show_hidden ? "[x] Hidden files" : "[ ] Hidden files";
        view_items[3].label = GRID ? "( ) List" : "(o) List";             /* ধাপ ২৮খ */
        view_items[4].label = GRID ? "(o) Thumbnails" : "( ) Thumbnails";
        if (U.key && !U.focus) {
            int m2, k2, hit = 0;
            if (U.key == GFX_KEY_F10) { more_req = 1; U.key = 0; }
            else if ((U.mods & GFX_MOD_ALT) && U.key == GFX_KEY_LEFT) { go_back(); U.key = 0; }
            else if ((U.mods & GFX_MOD_ALT) && U.key == GFX_KEY_RIGHT) { go_forward(); U.key = 0; }
            else if ((U.mods & GFX_MOD_ALT) && U.key == GFX_KEY_UP) { go_up(); U.key = 0; }
            else if (U.key == 6) { U.focus = 0; U.kgoto = U.id + 2; U.key = 0; }   /* Ctrl+F: ঠিকানার পরের ঘর = খোঁজা */
            else if (U.key == 23) { action(A_CLOSETAB); U.key = 0; }  /* ধাপ ৩৮ঝ: Ctrl+W = ট্যাব বন্ধ */
            else if ((U.mods & GFX_MOD_ALT) && (U.mods & GFX_MOD_SHIFT) && (U.key == 'p' || U.key == 'P')) { action(A_DETAILS); U.key = 0; }
            else if (U.key == '\t' && (U.mods & GFX_MOD_CTRL)) { action(A_NEXTTAB); U.key = 0; }   /* Ctrl+Tab */
            for (m2 = 0; m2 < 5 && U.key && !hit; m2++)
                for (k2 = 0; k2 < menus[m2].n; k2++)
                    if (menus[m2].items[k2].shortcut && ui_shortcut_key(menus[m2].items[k2].shortcut) == U.key) {
                        U.key = 0;
                        hit = 1;
                        action(menus[m2].items[k2].id);
                        break;
                    }
        }
        gfx_fill_rect(s, 0, 0, W, H, t->window_bg);
        /* ---- ধাপ ৩৮ঝ: ট্যাবের সারি — প্রতিটা ট্যাবে আইকন, নাম, ×; শেষে + ---- */
        {
            int k, tw = ntabs ? (W - 60 - UI_CAPTION_W) / ntabs : 200, tx = 6, closing = -1, to = -1;   /* ৩৮ঞ: ডানে — □ ✕ */
            if (tw > 230) tw = 230;
            if (tw < 90) tw = 90;
            gfx_fill_rect(s, 0, 0, W, TAB_H, ug_mix(t->window_bg, 0xFF000000u, 35));
            for (k = 0; k < ntabs && tx + 40 < W - UI_CAPTION_W; k++, tx += tw + 2) {
                char lb[256];
                int act = k == cur_tab, hov = ui_hover(&U, tx, 4, tw, TAB_H - 4);
                int xh = ui_hover(&U, tx + tw - 28, 8, 22, 22);
                const char *l = k == cur_tab ? NULL : tabs[k].loc;
                int gl = UG_FOLDER;
                tab_label(k, lb, sizeof(lb));
                if (act ? page == 1 : !strcmp(l, "::home")) gl = UG_HOME;
                else if (act ? page == 2 : !strcmp(l, "::gallery")) gl = UG_IMAGE;
                else if (act ? page == 3 : !strcmp(l, "::pc")) gl = UG_PC;   /* ৩৮ট */
                else if (act ? page == 4 : is_phone(l)) gl = UG_USB;   /* ৪১ম */
                if (act || hov) gfx_fill_round_rect(s, tx, 4, tw, TAB_H + 6, 7, act ? t->face : t->face_hover);
                ug_glyph(s, gl, tx + 10, 12, 16, act ? t->accent : t->text_dim);
                gfx_set_clip(s, tx + 32, 4, tw - 64, TAB_H - 4);
                gfx_text(s, NULL, tx + 34, 12, lb, act ? t->text : t->text_dim);
                gfx_reset_clip(s);
                if (act || hov) {
                    if (xh) gfx_fill_round_rect(s, tx + tw - 28, 8, 22, 22, 4, t->face_hover);
                    ug_glyph(s, UG_CLOSE, tx + tw - 25, 11, 16, t->text_dim);
                }
                if (hov && xh) { tip_txt = "Close tab (Ctrl+W)"; tip_x = tx + tw - 28; tip_y = TAB_H + 2; }
                if (U.pressed && xh) closing = k;
                else if (U.pressed && hov) to = k;
            }
            if (tx + 34 < W - UI_CAPTION_W && ficon(tx + 2, 5, 30, 28, UG_ADD, NULL, "New tab", ntabs < MAXTAB)) { U.pressed = 0; action(A_NEWTAB); }
            /* ধাপ ৩৮ঞ: ট্যাব জানালার শিরোনাম-ফিতাতেই (Windows 11) — ফাঁকা জায়গা টানলে জানালা সরে, ডানে — □ ✕ */
            ui_caption(&U, tx + 36, W - UI_CAPTION_W - tx - 36, 0, TAB_H);
            if (closing >= 0) { U.pressed = 0; tab_close(closing); }
            else if (to >= 0) { U.pressed = 0; tab_switch(to); }
        }
        /* ---- সারি ১: ← → ↑ ⟳ | breadcrumb | খোঁজা ---- */
        ui_panel(s, 0, TAB_H, W, TOOL_H, t->face, 0);
        x = 6;
        y = TAB_H + 4;
        if (ficon(x, y, 32, 32, UG_ARROW_LEFT, NULL, "Back (Alt+Left)", nhist > 0)) go_back();
        x += 34;
        if (ficon(x, y, 32, 32, UG_ARROW_RIGHT, NULL, "Forward (Alt+Right)", nfwd > 0)) go_forward();
        x += 34;
        if (ficon(x, y, 32, 32, UG_ARROW_UP, NULL, "Up (Backspace)", strcmp(cwd, "/") != 0)) go_up();
        x += 34;
        if (ficon(x, y, 32, 32, UG_REFRESH, NULL, "Refresh (F5)", 1)) action(A_REFRESH);
        x += 40;
        sp_bw = W >= 700 ? (W >= 1000 ? 300 : 230) : 0;   /* ধাপ ৩৭ঘ: ডানে খোঁজার ঘর (সরু উইন্ডোতে নয়) */
        sp_bx = W - 8 - sp_bw;
        {
            static int editing;
            int bw = (sp_bw ? sp_bx - 8 : W - 8) - x, aid = U.id + 1;
            ui_sunken(s, x, y + 2, bw, 28, t->field);
            if (editing && U.focus != aid && U.kgoto != aid) editing = 0;
            if (editing) {
                if (U.key == GFX_KEY_ESC) { editing = 0; U.focus = 0; U.key = 0; snprintf(addr, sizeof(addr), "%s", cwd); U.id++; }
                else if (ui_do_textbox(&U, x + 2, y + 4, bw - 4, addr, sizeof(addr)) == 2) { U.focus = 0; editing = 0; go(addr, 1); }
            } else {
                /* breadcrumb: 🖥 > home > Downloads >  — অংশে ক্লিক = সেখানে, ফাঁকায় ক্লিক = লেখা */
                char segs[24][128], tmp[512];
                int ns = 0, k, bx = x + 30, first = 0, total = 0;
                const char *h = home_dir();
                size_t hl = strlen(h);
                U.id++;                          /* লেখার ঘরের id যেন বদলায় না (খোঁজার ঘর একই থাকে) */
                ug_glyph(s, page == 1 ? UG_HOME : page == 2 ? UG_IMAGE : page == 4 ? UG_USB : UG_PC, x + 6, y + 7, 18, t->text_dim);   /* page 3 = UG_PC */
                snprintf(tmp, sizeof(tmp), "%s", cwd);
                if (page == 4) {                 /* ধাপ ৪১ম: ফোনের নাম > (storage) > ফোল্ডার... */
                    char *q = tmp + (ph_sub(cwd) - cwd), *sl;
                    snprintf(segs[ns++], sizeof(segs[0]), "%s", ph_label("::phone"));
                    while (*q && ns < 24) {
                        sl = strchr(q, '/');
                        if (sl) *sl = '\0';
                        if (ns == 1) { int d1 = q[0] - '1'; pthread_mutex_lock(&ph_mx); snprintf(segs[ns++], sizeof(segs[0]), "%s", d1 >= 0 && d1 < ph_nst ? ph_st[d1].name : "Storage"); pthread_mutex_unlock(&ph_mx); }
                        else snprintf(segs[ns++], sizeof(segs[0]), "%s", q);
                        if (!sl) break;
                        q = sl + 1;
                    }
                } else if (page) snprintf(segs[ns++], sizeof(segs[0]), "%s", page_label());   /* ধাপ ৩৮ঝ, ৩৮ট */
                else {
                    char *q = tmp, *sl;
                    if (!strncmp(cwd, h, hl) && (cwd[hl] == '\0' || cwd[hl] == '/') && hl > 1) {
                        snprintf(segs[ns++], sizeof(segs[0]), "Home");
                        q = tmp + hl;
                    } else snprintf(segs[ns++], sizeof(segs[0]), "/");
                    while (*q == '/') q++;
                    while (*q && ns < 24) {
                        sl = strchr(q, '/');
                        if (sl) *sl = '\0';
                        snprintf(segs[ns++], sizeof(segs[0]), "%s", q);
                        if (!sl) break;
                        q = sl + 1;
                    }
                }
                for (k = 0; k < ns; k++) total += gfx_text_width(NULL, segs[k]) + 26;
                while (first < ns - 1 && total > bw - 40) { total -= gfx_text_width(NULL, segs[first]) + 26; first++; }
                if (first) { gfx_text(s, NULL, bx, y + 8, "..", t->text_dim); bx += 18; }
                gfx_set_clip(s, x + 2, y + 2, bw - 4, 28);
                for (k = first; k < ns; k++) {
                    int tw = gfx_text_width(NULL, segs[k]), hov = ui_hover(&U, bx - 4, y + 4, tw + 8, 24);
                    if (hov) gfx_fill_round_rect(s, bx - 4, y + 4, tw + 8, 24, 4, t->face_hover);
                    gfx_text(s, NULL, bx, y + 8, segs[k], t->field_text);
                    if (hov && U.pressed) {      /* এই অংশ পর্যন্ত পথ */
                        char to[512];
                        int j;
                        if (page) snprintf(to, sizeof(to), "%s", page_loc());   /* ধাপ ৩৮ঝ, ৩৮ট */
                        else if (!strcmp(segs[0], "Home")) snprintf(to, sizeof(to), "%s", h);
                        else snprintf(to, sizeof(to), "/");
                        for (j = 1; j <= k; j++) {
                            size_t L = strlen(to);
                            snprintf(to + L, sizeof(to) - L, "%s%s", L > 1 ? "/" : "", segs[j]);
                        }
                        if (page == 4) {         /* ধাপ ৪১ম: cwd-র প্রথম k টুকরো (দেখানো নাম আর পথ এক নয়) */
                            char *e4;
                            snprintf(to, sizeof(to), "%s", cwd);
                            for (j = 0, e4 = to; j <= k && e4; j++) e4 = strchr(e4 + 1, '/');
                            if (e4) *e4 = '\0';
                        }
                        U.pressed = 0;
                        go(to, 1);
                        break;
                    }
                    bx += tw + 8;
                    ug_glyph(s, UG_CHEVRON, bx, y + 10, 12, t->text_dim);
                    bx += 18;
                }
                gfx_reset_clip(s);
                if (U.pressed && ui_hover(&U, x, y + 2, bw, 28)) {   /* ফাঁকা জায়গা: লিখে যাওয়া */
                    editing = 1;
                    snprintf(addr, sizeof(addr), "%s", cwd);
                    U.focus = 0;
                    U.kgoto = aid;               /* ৩৮ঞ: কার্সর লেখার শেষে (আগে শুরুতে বসত) */
                    U.pressed = 0;
                }
            }
        }
        if (sp_bw) {                             /* ধাপ ৩৮জ: লিখলে নাম ছাঁকা; Enter = অর্থ দিয়ে খোঁজা (৩৭ঘ) */
            char ph[160];
            const char *bn = strrchr(cwd, '/');
            int r, sid;
            ui_sunken(s, sp_bx, y + 2, sp_bw, 28, t->field);
            r = ui_do_textbox(&U, sp_bx + 28, y + 4, sp_bw - 30, sp_q, sizeof(sp_q));
            sid = U.id;
            ug_glyph(s, UG_SEARCH, sp_bx + 6, y + 7, 18, U.focus == sid ? t->accent : t->text_dim);
            snprintf(ph, sizeof(ph), "Search %s", page ? page_label() : bn && bn[1] ? bn + 1 : "/");
            if (!sp_q[0] && U.focus != sid) gfx_text(s, NULL, sp_bx + 34, y + 9, ph, t->text_dim);
            if (strcmp(flt, sp_q)) {             /* লেখা বদলেছে — এই ফোল্ডার আবার পড়া, ছাঁকা */
                snprintf(flt, sizeof(flt), "%s", sp_q);
                read_dir(NULL);
            }
            if (U.focus == sid && sp_q[0] && !sp_open)
                snprintf(status_msg, sizeof(status_msg), "Showing names with \"%s\" - Enter searches inside files by meaning", sp_q);
            if (r == 2 && sp_q[0]) {
                sp_x = sp_bx - 200 > 8 ? sp_bx - 200 : 8;
                sp_w = W - 8 - sp_x;
                sp_y = TAB_H + TOOL_H;
                sp_start();
            }
        }
        /* ---- সারি ২: কমান্ড বার ---- */
        y = TAB_H + TOOL_H;
        ui_panel(s, 0, y, W, ADDR_H, t->face, 1);
        x = 8;
        y += 5;
        {
            int has = sel >= 0 && sel < ne, lk = has && E[sel].locked, bx0, nb;
            if (ficon(x, y, 76, 32, UG_ADD, "New", "New folder or file", !in_trash() && !page)) {
                static const struct ui_menuitem nm[] = { { "Folder", "Ctrl+N", A_NEWDIR }, { "Text file", NULL, A_NEWFILE } };
                int r = ui_popup_menu(nm, 2, x, y + 34);
                if (r > 0) action(r);
            }
            gfx_line(s, x + 62, y + 14, x + 66, y + 18, t->text_dim); gfx_line(s, x + 66, y + 18, x + 70, y + 14, t->text_dim);
            x += 84;
            gfx_vline(s, x, y + 4, 24, t->dark);
            x += 8;
            if (ficon(x, y, 36, 32, UG_CUT, NULL, "Cut (Ctrl+X)", has && !lk && page != 4)) do_copy(1);
            x += 38;
            if (ficon(x, y, 36, 32, UG_COPY, NULL, "Copy (Ctrl+C)", has)) action(A_COPY);
            x += 38;
            if (ficon(x, y, 36, 32, UG_PASTE, NULL, "Paste (Ctrl+V)", nclip > 0 && !in_trash() && (!page || page == 4))) paste_bg();   /* ২৮ছ */
            x += 38;
            if (ficon(x, y, 36, 32, UG_RENAME, NULL, "Rename (F2)", has && !lk && !page)) action(A_RENAME);
            x += 38;
            if (ficon(x, y, 36, 32, UG_DELETE, NULL, page == 1 ? (home_tab ? "Remove from Favorites (Del)" : "Remove from Recent (Del)") :
                      in_trash() ? "Delete for ever (Del)" : "Move to Trash (Del)", has && !lk && page != 4)) action(A_DELETE);   /* ৩৮ঞ */
            x += 42;
            if (in_trash()) {                    /* ধাপ ৩৬ট: Trash-এর ভেতরে */
                if (ficon(x, y, 100, 32, UG_UNDO, "Restore", "Put back where it was", has)) do_restore();
                x += 104;
                if (ficon(x, y, 126, 32, UG_REMOVE, "Empty Trash", "Delete everything in the Trash for ever", ne > 0)) empty_trash();
                x += 130;
            }
            gfx_vline(s, x, y + 4, 24, t->dark);
            x += 8;
            if (ficon(x, y, 78, 32, UG_SORT, "Sort", "Sort by name, date, size or type", 1)) {
                struct ui_menuitem sm[7] = {
                    { sort_col == SORT_NAME ? "(o) Name" : "( ) Name", NULL, A_SNAME },
                    { sort_col == SORT_DATE ? "(o) Date modified" : "( ) Date modified", NULL, A_SDATE },
                    { sort_col == SORT_SIZE ? "(o) Size" : "( ) Size", NULL, A_SSIZE },
                    { sort_col == SORT_TYPE ? "(o) Type" : "( ) Type", NULL, A_STYPE },
                    { "-", NULL, 0 },
                    { sort_desc ? "( ) Ascending" : "(o) Ascending", NULL, A_ASC },
                    { sort_desc ? "(o) Descending" : "( ) Descending", NULL, A_DESC } };
                int r = ui_popup_menu(sm, 7, x, y + 34);
                if (r > 0) action(r);
            }
            gfx_line(s, x + 64, y + 14, x + 68, y + 18, t->text_dim); gfx_line(s, x + 68, y + 18, x + 72, y + 14, t->text_dim);
            x += 82;
            if (ficon(x, y, 80, 32, UG_VIEW, "View", "Large, medium or small icons, details", 1)) {
                struct ui_menuitem vm[6] = {
                    { GRID && view_size == 0 ? "(o) Large icons" : "( ) Large icons", "Ctrl+2", A_VTHUMB },
                    { GRID && view_size == 1 ? "(o) Medium icons" : "( ) Medium icons", "Ctrl+3", A_VMED },
                    { GRID && view_size == 2 ? "(o) Small icons" : "( ) Small icons", "Ctrl+4", A_VSMALL },
                    { !GRID ? "(o) Details" : "( ) Details", "Ctrl+1", A_VLIST },
                    { "-", NULL, 0 },
                    { show_hidden ? "[x] Hidden files" : "[ ] Hidden files", NULL, A_HIDDEN } };
                int r = ui_popup_menu(vm, 6, x, y + 34);
                if (r > 0) action(r);
            }
            gfx_line(s, x + 66, y + 14, x + 70, y + 18, t->text_dim); gfx_line(s, x + 70, y + 18, x + 74, y + 14, t->text_dim);
            x += 86;
            gfx_vline(s, x, y + 4, 24, t->dark);
            x += 8;
            bx0 = x;
            if (ficon(x, y, 36, 32, UG_MORE, NULL, "See more (F10)", 1) || more_req) {
                /* ধাপ ৩৮জ: আগের মেনুবারের সব কাজ এখানে (কিছু বাদ নেই) */
                struct ui_menuitem mm[40];
                int dir = has && E[sel].isdir;
                char pinp[700];
                nb = 0;
                if (has) join(pinp, sizeof(pinp), cwd, E[sel].name); else snprintf(pinp, sizeof(pinp), "%s", cwd);
#define MM(l, sc, i) do { mm[nb].label = (l); mm[nb].shortcut = (sc); mm[nb].id = (i); nb++; } while (0)
                MM("Open", "Enter", has ? A_OPEN : -1);
                MM("Open with...", NULL, has && !dir && !lk ? A_OPENWITH : -1);   /* ধাপ ৩৮ঞ */
                MM("Open with Code", NULL, has && !dir && !lk ? A_CODE : -1);
                MM("Open with Notepad", NULL, has && !dir && !lk ? A_NOTEPAD : -1);
                MM("Run in terminal", NULL, has && !dir ? A_RUN : -1);
                MM("-", NULL, 0);
                MM(pin_index(pinp) >= 0 ? "Unpin from Quick access" : "Pin to Quick access", NULL,
                   (dir && !lk) || !has ? A_PIN : -1);
                MM("Send to Desktop (shortcut)", NULL, in_trash() ? -1 : A_SHORTCUT);
                MM("-", NULL, 0);
                MM("Open in new tab", NULL, dir && !lk ? A_OPENTAB : -1);   /* ধাপ ৩৮ঝ */
                MM("New tab", NULL, A_NEWTAB);
                MM(has && fav_index(pinp) >= 0 ? "Remove from Favorites" : "Add to Favorites", NULL, has ? A_FAV : -1);
                MM("-", NULL, 0);
                if (page == 1) MM("Clear Recent...", NULL, A_CLRRECENT);   /* ধাপ ৩৮ঞ */
                MM("Select all", "Ctrl+A", A_SELALL);
                MM("Rename all...", NULL, A_RENALL);
                MM("Lock / Unlock...", "Ctrl+L", has ? A_LOCK : -1);
                MM("Hide / Unhide", NULL, has ? A_HIDE : -1);
                MM("Properties", NULL, has ? A_PROPS : -1);
                MM("-", NULL, 0);
                MM("Terminal here", "Ctrl+T", A_TERM);
                MM("Open Trash", NULL, trash_files[0] ? A_TRASH : -1);
                MM("Empty Trash...", NULL, A_EMPTY);
                MM("-", NULL, 0);
                MM("About Files", "F1", A_ABOUT);
                MM("Close", "Ctrl+Q", A_QUIT);
#undef MM
                more_req = 0;
                {
                    int r = ui_popup_menu(mm, nb, bx0, y + 34);
                    if (r > 0) action(r);
                }
            }
            x += 40;
            if (x + 130 < W && ficon(W - 150, y, 36, 32, UG_TERMINAL, NULL, "Terminal here (Ctrl+T)", 1)) terminal_here();
            /* ধাপ ৩৮ঝ: Details প্যানেল চালু/বন্ধ (Windows 11-এর মতো ডানে) */
            if (details_on) gfx_fill_round_rect(s, W - 108, y, 100, 32, 5, t->select);
            if (x + 100 < W && ficon(W - 108, y, 100, 32, UG_INFO, "Details", "Show or hide the details pane (Alt+Shift+P)", 1)) action(A_DETAILS);
        }
    }
    /* ---- ধাপ ৩৮জ: বাঁ প্যানেল — Home, পিন, Trash, This PC (জায়গা + ডিস্ক), Network ---- */
    ly = TAB_H + TOOL_H + ADDR_H;
    lh = H - ly - STATUS_H;
    /* ধাপ ২৮খ: বাঁ প্যানেলের ডান কিনারা টেনে চওড়া/সরু */
    {
        static int dragging;
        int maxw = W / 2 > 120 ? W / 2 : 120;
        if (U.pressed && U.mx >= places_w - 3 && U.mx <= places_w + 4 && U.my >= ly && U.my < ly + lh) {
            dragging = 1;
            U.pressed = 0;                       /* তালিকায় ক্লিক হিসেবে নয় */
        }
        if (dragging) {
            places_w = U.mx < 100 ? 100 : U.mx > maxw ? maxw : U.mx;
            if (!(U.buttons & 1)) { dragging = 0; prefs_save(); }
        }
        if (places_w > maxw) places_w = maxw;
    }
    gfx_fill_rect(s, 0, ly, places_w, lh, t->face);
    {
        static int nav_top, pc_open = 1;
        static char mbuf[4096];
        static long last_ms;
        static int nd;
        static char dpath[12][64], dlabel[12][48];
        static int dcd[12];                      /* ধাপ ৪১ল: CD/DVD */
        long now = gfx_ticks_ms();
        int py = ly + 6 - nav_top, k, content_h;
        /* ধাপ ২৪গ: Disks — mount করা প্রতিটা ডিস্ক (/mnt/...), ২ সেকেন্ড পরপর তালিকা (পেন ড্রাইভ আসা-যাওয়া) */
        if (!last_ms || now - last_ms > 2000) {
            long n = rozos_mounts(mbuf, sizeof(mbuf) - 1);
            char *line, *save;
            last_ms = now;
            nd = 0;
            if (n > 0) {
                mbuf[n] = '\0';
                for (line = strtok_r(mbuf, "\n", &save); line && nd < 12; line = strtok_r(NULL, "\n", &save)) {
                    char dev[32], mp[64], fs[16], kind[16] = "-", label[48] = "-";
                    const char *kk;
                    if (sscanf(line, "%31s %63s %15s %15s %47[^\n]", dev, mp, fs, kind, label) < 3 ||
                        strncmp(mp, "/mnt/", 5)) continue;
                    /* ধাপ ২৪ঘ: নাম থাকলে নাম ("My Passport"), নইলে ধরন; পাশে USB/NVMe/SATA */
                    kk = !strcmp(kind, "nvme") ? "NVMe" : !strcmp(kind, "sata") ? "SATA" : !strcmp(kind, "usb") ? "USB" : fs;
                    snprintf(dpath[nd], sizeof(dpath[nd]), "%s", mp);
                    dcd[nd] = !strcmp(kind, "cd");
                    (void)kk;                    /* ধাপ ৩৮ড: নাম ui_disk_name থেকে (USB-তে মডেল) */
                    ui_disk_name(dev, mp, fs, kind, label, dlabel[nd], sizeof(dlabel[nd]));
                    nd++;
                }
            }
        }
        if (ui_hover(&U, 0, ly, places_w, lh) && U.wheel) nav_top += U.wheel * NAV_ROW;
        gfx_set_clip(s, 0, ly, places_w - 2, lh);
        /* Home */
        if (nav_item(4, py, places_w, UG_HOME, NULL, 0, "Home", "::home", 0, ly, lh) == 1) go("::home", 1);   /* ধাপ ৩৮ঝ: Home পাতা */
        py += NAV_ROW;
        if (nav_item(4, py, places_w, UG_NONE, "folder-pictures", 'f', "Gallery", "::gallery", 0, ly, lh) == 1) go("::gallery", 1);
        py += NAV_ROW + 4;
        gfx_hline(s, 12, py, places_w - 24, t->dark);
        py += 6;
        /* পিন করা ফোল্ডার (ডান-ক্লিক = Unpin) */
        for (k = 0; k < npins; k++) {
            const char *b = strrchr(pins[k], '/');
            const char *nm = !strcmp(pins[k], home_dir()) ? "Home folder" : b && b[1] ? b + 1 : pins[k];
            const char *ki = known_icon(pins[k]);   /* ধাপ ৩৮ঞ */
            int r = nav_item(4, py, places_w, UG_NONE, ki ? ki : "folder", 'f', nm, pins[k], 1, ly, lh);
            if (r == 1) go(pins[k], 1);
            else if (r == 2) {
                static const struct ui_menuitem pm[] = { { "Open", NULL, 1 }, { "Unpin from Quick access", NULL, 2 },
                                                         { "Send to Desktop (shortcut)", NULL, 3 } };
                int a2 = ui_popup_menu(pm, 3, U.mx, U.my);
                char pk[512];
                snprintf(pk, sizeof(pk), "%s", pins[k]);
                if (a2 == 1) go(pk, 1);
                else if (a2 == 2) { pin_toggle(pk); break; }
                else if (a2 == 3) send_to_desktop(pk);
            }
            py += NAV_ROW;
        }
        if (trash_files[0]) {                    /* ধাপ ৩৬ট */
            if (nav_item(4, py, places_w, UG_DELETE, NULL, 0, "Trash", trash_files, 0, ly, lh) == 1) go(trash_files, 1);
            py += NAV_ROW;
        }
        py += 4;
        gfx_hline(s, 12, py, places_w - 24, t->dark);
        py += 6;
        /* This PC — ভেতরে আগের জায়গাগুলো আর ডিস্ক */
        {
            int r = nav_item(4, py, places_w, UG_NONE, "this-pc", 'f', "This PC", "::pc", 0, ly, lh);   /* ৩৮ঞ: নিজের আইকন; ৩৮ট: This PC পাতা */
            int chx = 8, chy = py + 8;
            if (pc_open) { gfx_line(s, chx, chy + 3, chx + 4, chy + 7, t->text_dim); gfx_line(s, chx + 4, chy + 7, chx + 8, chy + 3, t->text_dim); }
            else { gfx_line(s, chx + 2, chy + 1, chx + 6, chy + 5, t->text_dim); gfx_line(s, chx + 6, chy + 5, chx + 2, chy + 9, t->text_dim); }
            if (r == 1) {
                if (U.mx < 22) pc_open = !pc_open;   /* তীরে ক্লিক = খোলা/বন্ধ */
                else { pc_open = 1; go("::pc", 1); }   /* ধাপ ৩৮ট: ডিস্কগুলোর পাতা (আগে Root /) */
            }
            py += NAV_ROW;
        }
        if (ph_present) {                        /* ধাপ ৪১ম: লাগানো ফোন (ওপরে, যাতে না স্ক্রল করেই দেখা যায়) */
            if (nav_item(20, py, places_w, UG_USB, NULL, 0, ph_label("::phone"), "::phone", 2, ly, lh) == 1) go("::phone", 1);
            py += NAV_ROW;
        }
        if (pc_open) {
            for (k = 0; k < NPLACES; k++) {
                const char *pp = places[k].path;
                if (!pp || !pp[0]) continue;     /* Home আর Trash ওপরে আছে */
                if (nav_item(20, py, places_w, UG_NONE, NULL, places[k].kind, places[k].label, pp, 0, ly, lh) == 1) go(pp, 1);
                py += NAV_ROW;
            }
            for (k = 0; k < nd; k++) {
                int r = nav_item(20, py, places_w, dcd[k] ? UG_NONE : UG_USB, dcd[k] ? "drive-cd" : NULL, dcd[k] ? 'f' : 0, dlabel[k], dpath[k], 2, ly, lh);
                if (r == 1) go(dpath[k], 1);
                else if (r == 2 && dcd[k]) {     /* ধাপ ৪১ল */
                    static const struct ui_menuitem cm[] = { { "Open", NULL, 1 }, { "Eject", NULL, 2 } };
                    int a2 = ui_popup_menu(cm, 2, U.mx, U.my);
                    if (a2 == 1) go(dpath[k], 1);
                    else if (a2 == 2) { eject_disc(dpath[k]); last_ms = 0; }
                }
                py += NAV_ROW;
            }
        }
        if (nav_item(4, py, places_w, UG_LAN, NULL, 0, "Network", "", 0, ly, lh) == 1)
            snprintf(status_msg, sizeof(status_msg), "Network: other computers will be shown here later");
        py += NAV_ROW;
        gfx_reset_clip(s);
        content_h = py + nav_top - ly + 6;
        if (nav_top > content_h - lh) nav_top = content_h - lh;
        if (nav_top < 0) nav_top = 0;
    }
    /* ফাইলের তালিকা (কলাম: নাম, তারিখ, মাপ, ধরন) — ধাপ ২৮খ: মাথায় ক্লিক = সাজানো */
    gfx_vline(s, places_w, ly + 4, lh - 8, t->dark);                 /* টানার দাগ */
    gfx_vline(s, places_w + 1, ly + 4, lh - 8, t->light2);
    lx = places_w + 2;
    lw = W - lx - 16 - (details_on && W - lx > DET_W + 300 ? DET_W : 0);   /* ধাপ ৩৮ঝ: ডানে Details */
    det_x = lx + lw + 16; det_y = ly; det_h = lh;
    if (page == 1) {                             /* ধাপ ৩৮ঝ: Home পাতা — Quick access আর Recent/Favorites */
        int used = home_section(s, t, lx, ly, lw + 16);
        ly += used;
        lh -= used;
    }
    ui_panel(s, lx, ly, lw, 22, t->face, 1);
    if (page == 3) gfx_text(s, NULL, lx + 12, ly + 3, "Devices and drives", t->text);   /* ধাপ ৩৮ট: কলাম নয় (সাজানো বদলায় না) */
    else {
        /* ধাপ ৩৮ঝ: Home-এ "Date accessed" আর "Location" (চওড়া) */
        const char *cname[4] = { "Name", page == 1 && home_tab == 0 ? "Date accessed" : "Date modified", "Size", page == 1 ? "Location" : "Type" };
        int cx[4], cw[4], c, *cv = page == 1 ? colw_home : colw_norm, d;
        static int col_drag, col_grab;           /* ধাপ ৩৮ঞ: কোন দাগ টানা হচ্ছে (1..4), ধরার জায়গা */
        for (c = 1; c < 4; c++) { if (cv[c] < 40) cv[c] = 40; if (cv[c] > 2000) cv[c] = 2000; }
        cw[1] = cv[1]; cw[2] = cv[2]; cw[3] = cv[3];
        cw[0] = cv[0] > 0 ? cv[0] : lw - 30 - cw[1] - cw[2] - cw[3] - 12;   /* -1 = বাকি সব */
        if (cw[0] < 80) cw[0] = 80;
        cx[0] = lx + 30;
        cx[1] = cx[0] + cw[0] + 6;
        cx[2] = cx[1] + cw[1];
        cx[3] = cx[2] + cw[2];
        col_x[0] = cx[0]; col_x[1] = cx[1]; col_x[2] = cx[2]; col_x[3] = cx[3]; col_w3 = cw[3];
        /* ধাপ ৩৮ঞ: কলামের ডান কিনারা টেনে চওড়া/সরু (Windows-এর মতো); ডাবল-ক্লিক = লেখা অনুযায়ী */
        if (!GRID) {
            int dx[4] = { cx[1] - 6, cx[2] - 6, cx[3] - 6, cx[3] + cw[3] - 6 };
            for (d = 0; d < 4; d++) {
                if (dx[d] > lx + lw) continue;
                if (ui_hover(&U, dx[d] - 3, ly, 7, 22)) gfx_vline(s, dx[d], ly + 2, 18, t->accent);
                if (ui_hover(&U, dx[d] - 3, ly, 7, 22) && U.pressed && !col_drag) {
                    U.pressed = 0;
                    if (U.dclick) {              /* লেখা অনুযায়ী মাপ */
                        int i2, best = 40, wv;
                        char b2[64];
                        for (i2 = 0; i2 < ne; i2++) {
                            if (d == 0) wv = gfx_text_width(NULL, E[i2].disp ? E[i2].disp : E[i2].name);
                            else if (d == 1) { date_text(b2, sizeof(b2), E[i2].mtime); wv = gfx_text_width(NULL, b2); }
                            else if (d == 2) { size_text(b2, sizeof(b2), &E[i2]); wv = gfx_text_width(NULL, b2); }
                            else wv = gfx_text_width(NULL, page == 1 && E[i2].loc ? E[i2].loc : E[i2].type);
                            if (wv + 16 > best) best = wv + 16;
                        }
                        cv[d] = best;
                        prefs_save();
                    } else { col_drag = d + 1; col_grab = U.mx - dx[d]; }
                }
            }
            if (col_drag) {
                int st = col_drag == 1 ? cx[0] : col_drag == 2 ? cx[1] : col_drag == 3 ? cx[2] : cx[3];
                int nw = U.mx - col_grab - st + (col_drag == 1 ? 0 : 6);
                cv[col_drag - 1] = nw < 40 ? 40 : nw;
                if (!(U.buttons & 1)) { col_drag = 0; prefs_save(); }
                U.pressed = 0;
            }
        }
        for (c = 0; c < 4; c++) {
            char hdr[48];
            int hx = c ? cx[c] - 6 : lx;
            int hw = c ? cw[c] + 6 : cx[1] - 6 - lx;
            if (ui_hover(&U, hx, ly, hw, 22)) gfx_fill_rect(s, hx + 1, ly + 1, hw - 2, 20, t->face_hover);
            if (ui_clicked(&U, hx, ly, hw, 22)) { set_sort(c); U.pressed = 0; }
            snprintf(hdr, sizeof(hdr), "%s%s", cname[c], sort_col == c ? (sort_desc ? "  v" : "  ^") : "");
            gfx_text(s, NULL, cx[c], ly + 3, hdr, sort_col == c ? t->accent : t->text);
            if (c) gfx_vline(s, hx, ly + 3, 16, t->dark);
        }
        (void)cw;
    }
    ly += 22;
    lh -= 22;
    rows = (lh - 4) / ROW_H;
    if (rows < 1) rows = 1;
    /* ধাপ ২৮খ: Thumbnails-এ ছক — cols ঘর পাশাপাশি; per_page = এক পাতায় কয়টা জিনিস */
    {
        int cols = GRID ? (lw - 4) / CELL_W : 1, vrows = GRID ? (lh - 4) / CELL_H : rows;
        if (cols < 1) cols = 1;
        if (vrows < 1) vrows = 1;
        g_cols = cols;
        g_lx = lx; g_ly = ly;
        per_page = vrows * cols;
    }
    if (ui_hover(&U, lx, ly, lw, lh)) {
        if (U.wheel) top += U.wheel * (GRID ? g_cols : 3);
        if (U.pressed) {
            int r = hit_index(U.mx, U.my), i2;
            U.focus = 0;                         /* লেখার ঘর থেকে ফোকাস সরানো */
            /* ধাপ ২৭ক-৩: Ctrl+ক্লিক = যোগ/বাদ, Shift+ক্লিক = পরিসর, শুধু ক্লিক = একটাই */
            /* ধাপ ৩৮ঘ: ফাঁকা জায়গা বা (List-এ) নামের ডানের কলাম — টেনে বাছাই শুরু */
            if (!U.dclick && (r < 0 || r >= ne || (!GRID && U.mx > col_x[1] - 10))) {
                fb_on = 1;
                fb_x0 = fb_x1 = U.mx;
                fb_y0 = fb_y1 = U.my;
                fb_keep = (U.mods & GFX_MOD_CTRL) != 0;
                if (!fb_keep) mark_only(-1);
                memcpy(fb_base, mk, sizeof(fb_base));
                if (r >= 0 && r < ne && !fb_keep) r = -1;      /* কলামে চাপ = আগে বাছাই মোছা, তারপর টানা */
            }
            if (fb_on && (r < 0 || r >= ne)) {
                sel = -1;
                if (!fb_keep) mark_only(-1);
                anchor = -1;
            } else if (r < 0 || r >= ne) {
                sel = -1;
                mark_only(-1);
                anchor = -1;
            } else if (U.mods & GFX_MOD_CTRL) {
                mk[r] = !mk[r];
                sel = r;
                anchor = r;
            } else if ((U.mods & GFX_MOD_SHIFT) && anchor >= 0 && anchor < ne) {
                int a0 = anchor < r ? anchor : r, a1 = anchor < r ? r : anchor;
                mark_only(-1);
                for (i2 = a0; i2 <= a1; i2++) mk[i2] = 1;
                sel = r;
            } else {
                /* ধাপ ৩৩ঞ: বাছাই করা কয়েকটার একটায় চাপলে বাছাই থাকে (টেনে সব নেওয়া যায়);
                 * না টেনে ছাড়লে তখন শুধু এটা */
                if (!(U.dclick && mk[r])) {
                    if (mk[r] && marked_count() > 1) dnd_collapse = r;
                    else mark_only(r);
                }
                sel = r;
                anchor = r;
                if (U.dclick) open_entry(sel, 0);
            }
            if (page != 3 && r >= 0 && r < ne && !U.dclick && !fb_on && !(U.mods & (GFX_MOD_CTRL | GFX_MOD_SHIFT))) {   /* ৩৮ট: ডিস্ক টেনে সরানো নয় */
                dnd_armed = 1; dnd_px = U.mx; dnd_py = U.my;          /* ধাপ ৩৩ঞ */
            }
        }
        /* ধাপ ৩৮ঘ: টেনে বাছাই চলছে — দেখা যাওয়া জিনিসের মধ্যে বাক্সে যা পড়ে তা বাছা */
        if (fb_on && (U.buttons & GFX_BUTTON_LEFT)) {
            int i4, bx, by, bw, bh, first = -1;
            fb_x1 = U.mx < lx ? lx : U.mx > lx + lw ? lx + lw : U.mx;
            fb_y1 = U.my < ly ? ly : U.my > ly + lh ? ly + lh : U.my;
            bx = fb_x0 < fb_x1 ? fb_x0 : fb_x1; by = fb_y0 < fb_y1 ? fb_y0 : fb_y1;
            bw = abs(fb_x1 - fb_x0); bh = abs(fb_y1 - fb_y0);
            for (i4 = 0; i4 < per_page + g_cols && top + i4 < ne; i4++) {
                int idx = top + i4, ex, ey2, ew2, eh2, in;
                if (GRID) { ex = lx + 2 + (i4 % g_cols) * CELL_W; ey2 = ly + 2 + (i4 / g_cols) * CELL_H; ew2 = CELL_W; eh2 = CELL_H; }
                else { ex = lx + 2; ey2 = ly + 2 + i4 * ROW_H; ew2 = lw - 4; eh2 = ROW_H; }
                in = (bw > 3 || bh > 3) && ex < bx + bw && ex + ew2 > bx && ey2 < by + bh && ey2 + eh2 > by;
                mk[idx] = (unsigned char)(in || fb_base[idx]);
                if (in && first < 0) first = idx;
            }
            if (first >= 0) { sel = first; anchor = first; }
        } else if (fb_on) fb_on = 0;
        /* ধাপ ৩৩ঞ: Drag and drop — চেপে ৬ px সরালে বাছাই করা সব টেনে নেওয়া; ছাড়লে এখানে এলে
         * নিচের ফোল্ডারে (বা এই ফোল্ডারে) */
        if (dnd_armed && (U.buttons & GFX_BUTTON_LEFT) && (abs(U.mx - dnd_px) > 6 || abs(U.my - dnd_py) > 6)) {
            const char *pv[256];
            char *buf[256];
            int i3, np = 0;
            dnd_armed = 0;
            dnd_collapse = -1;
            for (i3 = 0; i3 < ne && np < 256; i3++)
                if (mk[i3] || (i3 == sel && !marked_count())) {
                    char b2[700];
                    join(b2, sizeof(b2), cwd, E[i3].name);
                    if ((buf[np] = strdup(b2)) != NULL) { pv[np] = buf[np]; np++; }
                }
            if (np) ui_drag_files(&U, pv, np);
            for (i3 = 0; i3 < np; i3++) free(buf[i3]);
        }
        if (U.released) {
            if (dnd_collapse >= 0 && dnd_collapse < ne) { mark_only(dnd_collapse); sel = dnd_collapse; }
            dnd_collapse = -1;
            dnd_armed = 0;
        }
        if (U.drop) {
            int r = hit_index(U.mx, U.my);
            char d2[700];
            if (r >= 0 && r < ne && E[r].isdir && !E[r].locked) join(d2, sizeof(d2), cwd, E[r].name);
            else snprintf(d2, sizeof(d2), "%s", cwd);
            drop_into(d2, U.mods);
        }
        if (U.rpressed) {                        /* ধাপ ১৯ছ: ডান-ক্লিক মেনু (আগে সরাসরি Properties) */
            int r = hit_index(U.mx, U.my), a;
            sel = r >= 0 && r < ne ? r : -1;
            if (sel >= 0 && !mk[sel]) { mark_only(sel); anchor = sel; }   /* ধাপ ২৭ক-৩: বাছাইয়ের বাইরে = শুধু এটা */
            if (sel >= 0) {
                struct ui_menuitem m[32];
                int n = 0, lk = E[sel].locked, dir = E[sel].isdir;
                m[n].label = lk ? "Unlock..." : "Open"; m[n].shortcut = "Enter"; m[n++].id = A_OPEN;
                if (page == 3 && is_disc(&E[sel])) { m[n].label = "Eject"; m[n].shortcut = NULL; m[n++].id = A_EJECT; }   /* ধাপ ৪১ল */
                if (!dir && !lk && (E[sel].mode & 0111) && geteuid() != 0 && page != 3) {   /* ধাপ ৪২ধ */
                    m[n].label = "Run as administrator"; m[n].shortcut = NULL; m[n++].id = A_RUNADMIN;
                }
                if (!dir && !lk) { m[n].label = "Open with..."; m[n].shortcut = NULL; m[n++].id = A_OPENWITH; }   /* ৩৮ঞ */
                if (!dir && !lk) { m[n].label = "Open with Code"; m[n].shortcut = NULL; m[n++].id = A_CODE; }
                if (!dir && !lk) { m[n].label = "Open with Notepad"; m[n].shortcut = NULL; m[n++].id = A_NOTEPAD; }
                if (!dir && !lk && is_media_name(E[sel].name) && access("/usr/bin/rozvoice", X_OK) == 0) {   /* whisper ধাপ খ */
                    m[n].label = "Transcribe to text"; m[n].shortcut = NULL; m[n++].id = A_TRANSCRIBE;
                }
                if (!dir && !lk && (E[sel].kind == 'i' || has_ext(E[sel].name, ".pdf"))) {   /* ধাপ ৩৭ঙ */
                    m[n].label = "Copy text from picture"; m[n].shortcut = NULL; m[n++].id = ocr_pid > 0 ? -1 : A_OCR;
                }
                m[n].label = "-"; m[n].shortcut = NULL; m[n++].id = 0;
                m[n].label = "Copy"; m[n].shortcut = "Ctrl+C"; m[n++].id = A_COPY;
                m[n].label = "Cut"; m[n].shortcut = "Ctrl+X"; m[n++].id = lk ? -1 : A_CUT;
                m[n].label = "Paste"; m[n].shortcut = "Ctrl+V"; m[n++].id = nclip ? A_PASTE : -1;
                m[n].label = "-"; m[n].shortcut = NULL; m[n++].id = 0;
                m[n].label = "Rename..."; m[n].shortcut = "F2"; m[n++].id = lk || marked_count() > 1 ? -1 : A_RENAME;
                m[n].label = "Rename all..."; m[n].shortcut = NULL; m[n++].id = A_RENALL;   /* ধাপ ২৮চ-১ */
                if (in_trash()) { m[n].label = "Restore"; m[n].shortcut = NULL; m[n++].id = A_RESTORE; }   /* ধাপ ৩৬ট */
                m[n].label = in_trash() ? "Delete for ever" : "Move to Trash"; m[n].shortcut = "Del"; m[n++].id = lk ? -1 : A_DELETE;
                m[n].label = "-"; m[n].shortcut = NULL; m[n++].id = 0;
                if (dir) { m[n].label = "Lock..."; m[n].shortcut = NULL; m[n++].id = A_LOCK; }
                if (lk) { m[n].label = "Unlock..."; m[n].shortcut = NULL; m[n++].id = A_LOCK; }
                m[n].label = E[sel].hidden ? "Unhide" : "Hide"; m[n].shortcut = NULL; m[n++].id = A_HIDE;
                if (!in_trash()) {                   /* ধাপ ৩৮জ */
                    char pp[700];
                    join(pp, sizeof(pp), cwd, E[sel].name);
                    if (dir && !lk) {
                        m[n].label = pin_index(pp) >= 0 ? "Unpin from Quick access" : "Pin to Quick access";
                        m[n].shortcut = NULL; m[n++].id = A_PIN;
                    }
                    m[n].label = "Send to Desktop (shortcut)"; m[n].shortcut = NULL; m[n++].id = A_SHORTCUT;
                    /* ধাপ ৩৮ঝ */
                    if (dir && !lk) { m[n].label = "Open in new tab"; m[n].shortcut = NULL; m[n++].id = A_OPENTAB; }
                    m[n].label = fav_index(pp) >= 0 || (page == 1 && home_tab == 1) ? (marked_count() > 1 ? "Remove selected from Favorites" : "Remove from Favorites")
                                 : (marked_count() > 1 ? "Add selected to Favorites" : "Add to Favorites"); m[n].shortcut = NULL; m[n++].id = A_FAV;
                    if (page && page != 4) { m[n].label = "Open file location"; m[n].shortcut = NULL; m[n++].id = A_OPENLOC; }
                    if (page == 1 && home_tab == 0) {
                        m[n].label = marked_count() > 1 ? "Remove selected from Recent" : "Remove from Recent"; m[n].shortcut = "Del"; m[n++].id = A_RMRECENT;
                        m[n].label = "Clear Recent..."; m[n].shortcut = NULL; m[n++].id = A_CLRRECENT;   /* ধাপ ৩৮ঞ */
                    }
                }
                m[n].label = "Properties"; m[n].shortcut = NULL; m[n++].id = A_PROPS;
                if (page == 4) {                     /* ধাপ ৪১ম: ফোনে যা হয় না তা ধূসর */
                    int q;
                    for (q = 0; q < n; q++) {
                        int d4 = m[q].id;
                        if (d4 != A_OPEN && d4 != A_OPENWITH && d4 != A_CODE && d4 != A_NOTEPAD && d4 != A_COPY && d4 != A_PASTE && d4 != A_OPENTAB && d4 != A_PROPS && d4 != 0) m[q].id = -1;
                    }
                } else if (page) {                   /* ধাপ ৩৮ঝ: Home/Gallery-তে এখানে-ফোল্ডার-ধরা কাজ ধূসর */
                    int q;
                    for (q = 0; q < n; q++)
                        if (m[q].id == A_PASTE || m[q].id == A_RENAME || m[q].id == A_RENALL || m[q].id == A_LOCK ||
                            m[q].id == A_HIDE || m[q].id == A_RESTORE || (page == 1 && m[q].id == A_DELETE) ||
                            (page == 3 && (m[q].id == A_DELETE || m[q].id == A_CUT || m[q].id == A_COPY || m[q].id == A_OPENLOC))) m[q].id = -1;   /* ৩৮ট */
                }
                a = ui_popup_menu(m, n, U.mx, U.my);
            } else {
                struct ui_menuitem bg[] = {
                    { "New folder...", "Ctrl+N", A_NEWDIR }, { "New file...", NULL, A_NEWFILE },
                    { "Paste", "Ctrl+V", A_PASTE }, { "-", NULL, 0 }, { "Refresh", "F5", A_REFRESH },
                    { "Hidden files (show/hide)", NULL, A_HIDDEN }, { "Terminal here", "Ctrl+T", A_TERM },
                    { "-", NULL, 0 },                    /* ধাপ ৩৮জ: এই ফোল্ডারটাই */
                    { pin_index(cwd) >= 0 ? "Unpin this folder" : "Pin this folder to Quick access", NULL, A_PIN },
                    { "Send this folder to Desktop (shortcut)", NULL, A_SHORTCUT }
                };
                static const struct ui_menuitem tbg[] = {   /* ধাপ ৩৬ট */
                    { "Empty Trash", NULL, A_EMPTY }, { "-", NULL, 0 }, { "Refresh", "F5", A_REFRESH }
                };
                static const struct ui_menuitem pbg[] = {   /* ধাপ ৪১ম: ফোনে */
                    { "Paste", "Ctrl+V", A_PASTE }, { "-", NULL, 0 }, { "Refresh", "F5", A_REFRESH }, { "Hidden files (show/hide)", NULL, A_HIDDEN }
                };
                a = page == 4 ? ui_popup_menu(pbg, 4, U.mx, U.my) : in_trash() ? ui_popup_menu(tbg, 3, U.mx, U.my) : ui_popup_menu(bg, 10, U.mx, U.my);
                if (a == A_SHORTCUT || a == A_PIN) mark_only(-1);   /* ধাপ ৩৮জ: ফাঁকায় = এই ফোল্ডার */
            }
            if (a > 0) action(a);
        }
    }
    /* কী (লেখার ঘরে ফোকাস না থাকলে) */
    if (U.key && !U.focus && U.key != '\t') {   /* ধাপ ৩৪চ: Tab = বোতাম/ঘরে যাওয়া (rozui), তালিকা নেয় না */
        int k = U.key;
        U.key = 0;
        int moved = 1;
        int step = GRID ? g_cols : 1;     /* ধাপ ২৮খ: ছকে ওপর/নিচ = এক সারি */
        if (k == GFX_KEY_DOWN) sel = sel + step < ne ? sel + step : (GRID ? sel : sel);
        else if (k == GFX_KEY_UP) sel = sel - step >= 0 ? sel - step : (GRID ? sel : 0);
        else if (GRID && k == GFX_KEY_RIGHT) sel = sel + 1 < ne ? sel + 1 : sel;
        else if (GRID && k == GFX_KEY_LEFT) sel = sel > 0 ? sel - 1 : 0;
        else if (k == GFX_KEY_PAGE_DOWN) sel = sel + per_page < ne ? sel + per_page : ne - 1;
        else if (k == GFX_KEY_PAGE_UP) sel = sel - per_page > 0 ? sel - per_page : 0;
        else if (k == GFX_KEY_HOME) sel = ne ? 0 : -1;
        else if (k == GFX_KEY_END) sel = ne - 1;
        else moved = 0;
        if (moved && sel >= 0) {                 /* ধাপ ২৭ক-৩: Shift+তীর = পরিসর বাড়ানো */
            if ((U.mods & GFX_MOD_SHIFT) && anchor >= 0 && anchor < ne) {
                int a0 = anchor < sel ? anchor : sel, a1 = anchor < sel ? sel : anchor, i2;
                mark_only(-1);
                for (i2 = a0; i2 <= a1; i2++) mk[i2] = 1;
            } else {
                mark_only(sel);
                anchor = sel;
            }
        }
        if (moved) {
            /* তীর/PgUp/Home ইত্যাদি — ওপরেই হলো */
        } else if (k == 27) { mark_only(sel); anchor = sel; }   /* ধাপ ২৭ক-৩: Esc = বাছাই শুধু এখনকারটা */
        else if (k == '\n') open_entry(sel, 0);
        else if (k == '\b') go_up();
        else if (k == 14) action(A_NEWDIR);      /* Ctrl+N (৪১ম: action পাতা দেখে) */
        else if (k == 20) terminal_here();       /* Ctrl+T */
        else if (k == GFX_KEY_F1) action(A_ABOUT);
        else if (k > 32 && k < 127) {            /* অক্ষর চাপলে সেই অক্ষরের প্রথম নাম */
            int j;
            for (j = 1; j <= ne; j++) {
                int c = (sel + j) % ne;
                if (tolower((unsigned char)E[c].name[0]) == tolower(k)) { sel = c; break; }
            }
        }
        if (sel >= 0 && sel < top) top = sel - sel % g_cols;          /* ২৮খ: ছকে সারির শুরু */
        if (sel >= top + per_page) top = (sel / g_cols - per_page / g_cols + 1) * g_cols;
    }
    if (GRID) {
        int last_top = ((ne + g_cols - 1) / g_cols - per_page / g_cols) * g_cols;
        if (top > last_top) top = last_top;
        if (top < 0) top = 0;
        top -= top % g_cols;
    } else if (top > ne - rows) top = ne - rows;
    if (top < 0) top = 0;
    ui_sunken(s, lx, ly, lw, lh, t->field);
    gfx_set_clip(s, lx + 2, ly + 2, lw - 4, lh - 4);
    if (GRID) draw_thumbs(s, t, lx, ly, lw, lh);
    else if (!child_pid) U.tick_ms = 0;          /* ২৮চ-২: List-এ থাম্বনেইলের জন্য আঁকা নয় */
    for (i = 0; !GRID && i <= rows && top + i < ne; i++) {
        struct ent *e = &E[top + i];
        int ry = ly + 2 + i * ROW_H;
        char sz[32];
        if (mk[top + i]) gfx_fill_rect(s, lx + 2, ry, lw - 4, ROW_H, t->select);   /* ধাপ ২৭ক-৩: সব বাছাই */
        if (top + i == sel) gfx_rect(s, lx + 2, ry, lw - 5, ROW_H - 1, mk[top + i] ? GFX_WHITE : t->select);
        ui_draw_icon(s, lx + 8, ry + 3, 16, e->image, e->kind);
        gfx_set_clip(s, lx + 2, ly + 2, col_x[1] - 10 - lx, lh - 4);   /* ধাপ ৩৮ঝ: কলামের মাপ চলতি */
        gfx_text(s, NULL, lx + 30, ry + 3, e->disp ? e->disp : e->name,
                 mk[top + i] ? GFX_WHITE : e->hidden ? t->text_dim : t->field_text);   /* ধাপ ১৯ছ */
        gfx_set_clip(s, lx + 2, ly + 2, lw - 4, lh - 4);
        size_text(sz, sizeof(sz), e);
        {
            char dt[32];
            date_text(dt, sizeof(dt), e->mtime);      /* ধাপ ২৮খ */
            gfx_text(s, NULL, col_x[1], ry + 3, dt, t->text_dim);
        }
        gfx_text(s, NULL, col_x[2], ry + 3, sz, t->text_dim);
        gfx_set_clip(s, col_x[3], ly + 2, col_w3 - 4, lh - 4);
        gfx_text(s, NULL, col_x[3], ry + 3, page == 1 && e->loc ? e->loc : e->type, t->text_dim);   /* ৩৮ঝ: Home = কোথায় */
        gfx_set_clip(s, lx + 2, ly + 2, lw - 4, lh - 4);
    }
    if (ne == 0) gfx_text(s, NULL, lx + 30, ly + 10,
                          page == 1 ? (home_tab ? "No favorites yet - right-click a file or folder > Add to Favorites"
                                                : "No recent files yet - files you open show up here")
                          : page == 2 ? "No pictures in Pictures, Desktop or Downloads" : page == 4 ? ph_status()
                          : dir_err ? "This folder could not be read" : "(empty folder)", t->text_dim);
    if (fb_on && (abs(fb_x1 - fb_x0) > 3 || abs(fb_y1 - fb_y0) > 3)) {   /* ধাপ ৩৮ঘ: টেনে বাছাইয়ের বাক্স */
        int bx = fb_x0 < fb_x1 ? fb_x0 : fb_x1, by = fb_y0 < fb_y1 ? fb_y0 : fb_y1;
        gfx_fill_rect_alpha(s, bx, by, abs(fb_x1 - fb_x0), abs(fb_y1 - fb_y0), (t->select & 0x00FFFFFF) | 0x50000000u);
        gfx_rect(s, bx, by, abs(fb_x1 - fb_x0), abs(fb_y1 - fb_y0), t->select);
    }
    gfx_reset_clip(s);
    if (GRID) {                           /* ধাপ ২৮খ: সারি ধরে স্ক্রল */
        int prow = top / g_cols, nrow = (ne + g_cols - 1) / g_cols;
        ui_do_vscroll(&U, lx + lw, ly - 22, 16, lh + 22, &prow, nrow, per_page / g_cols);
        top = prow * g_cols;
    } else ui_do_vscroll(&U, lx + lw, ly - 22, 16, lh + 22, &top, ne, rows);
    /* অবস্থা-লাইন */
    {
        char st[300], sz[32];
        int nm = marked_count();
        if (status_msg[0]) snprintf(st, sizeof(st), "%s", status_msg);
        else if (nm > 1) {                       /* ধাপ ২৭ক-৩ */
            unsigned long long tot = 0;
            int j, nd = 0;
            for (j = 0; j < ne; j++) if (mk[j]) { if (E[j].isdir) nd++; else tot += (unsigned long long)E[j].size; }
            fmt_bytes(sz, sizeof(sz), tot);
            snprintf(st, sizeof(st), "%d items  |  %d selected  (%s in files%s)", ne, nm, sz, nd ? ", plus folders" : "");
        } else if (sel >= 0 && sel < ne) {
            size_text(sz, sizeof(sz), &E[sel]);
            char dt[32];
            date_text(dt, sizeof(dt), E[sel].mtime);   /* ধাপ ২৮খ */
            snprintf(st, sizeof(st), "%d items  |  %s  -  %s  %s  -  modified %s", ne, E[sel].disp ? E[sel].disp : E[sel].name,
                     E[sel].type, E[sel].isdir ? "" : sz, dt);
        } else snprintf(st, sizeof(st), "%d items", ne);
        if (dir_err && !status_msg[0]) {         /* ধাপ ৪২ap: আগে অর্ধেক তালিকা চুপচাপ দেখাত */
            char t2[300];
            snprintf(t2, sizeof(t2), "%s (%s)  |  %s", ne ? "Some names are missing" : "Cannot read this folder", strerror(dir_err), st);
            snprintf(st, sizeof(st), "%s", t2);
        }
        ui_statusbar(s, 0, H - STATUS_H, W, STATUS_H, st);
        /* ধাপ ৩৮জ: ডানে Details / Large icons (Windows 11-এর মতো) */
        gfx_fill_rect(s, W - 74, H - STATUS_H + 1, 72, STATUS_H - 2, t->face);
        if (ficon(W - 72, H - STATUS_H + 1, 32, STATUS_H - 2, UG_DETAILS, NULL, "Details (Ctrl+1)", 1)) action(A_VLIST);
        if (!GRID) gfx_hline(s, W - 66, H - 3, 20, t->accent);
        if (ficon(W - 38, H - STATUS_H + 1, 32, STATUS_H - 2, UG_APPS, NULL, "Large icons (Ctrl+2)", 1)) action(A_VTHUMB);
        if (GRID && view_size == 0) gfx_hline(s, W - 32, H - 3, 20, t->accent);
        if (tip_txt && tip_y > H - STATUS_H) tip_y = H - STATUS_H - 28;   /* নিচের নামের লেখা ওপরে */
    }
    if (ocr_pid > 0 && !child_pid) U.tick_ms = 300;   /* ধাপ ৩৭ঙ: rozocr শেষ হলো কিনা */
    if (sp_open && sp_bw) {                      /* ধাপ ৩৭ঘ: সবার ওপরে */
        sp_draw(s, t, sp_click);
        if (sp_fd >= 0 && !child_pid) U.tick_ms = 100;
    }
    draw_details(s, t);                          /* ধাপ ৩৮ঝ */
    draw_tip();                                  /* ধাপ ৩৮জ: আইকনের নাম (সবার ওপরে) */
}

/* ধাপ ২৮ক: ডেস্কটপ (rozwm) আর Images-এর জন্য ছোট কাজ — নিজের ছোট উইন্ডোতে, শেষে বেরিয়ে যায়:
 *   files --paste DIR    ভাগ করা clipboard DIR-এ (অগ্রগতির প্যানেল, নাম মিললে প্রশ্ন)
 *   files --rename PATH  নতুন নাম চেয়ে বদলানো */
/* ---------- ধাপ ৩৮ঞ: Open with — কোন প্রোগ্রামে খুলবে (files --openwith PATH; Files আর ডেস্কটপ চালায়) ----------
 * Start মেনুর সব প্রোগ্রাম (/usr/share/apps-এর .app) আইকনসহ; ওপরে এখনকার পছন্দ আর এই ধরনের জন্য মানানসই;
 * নিচে নিজে প্রোগ্রামের নাম লেখার ঘর; "Always use this app to open .ext files" = $HOME/.rozopen-এ লেখা। */
struct owapp { char name[64], prog[64], icon[64]; int rec; };
static int ow_cmp(const void *a, const void *b)
{
    const struct owapp *x = a, *y = b;
    if (x->rec != y->rec) return y->rec - x->rec;
    return strcasecmp(x->name, y->name);
}

static int openwith_main(const char *path)
{
    static struct owapp app[160];
    int na = 0, sel = -1, top = 0, always = 0, k;
    char ext[40], cur[200] = "", typed[200] = "", title[300];
    const char *b = strrchr(path, '/');
    DIR *d;
    struct dirent *de;
    ui_assoc_ext(path, ext, sizeof(ext));
    ui_assoc_get(path, cur, sizeof(cur));
    if ((d = opendir("/usr/share/apps")) != NULL) {
        while ((de = readdir(d)) && na < 160) {
            char fp[400], line[300];
            FILE *f;
            struct owapp *a = &app[na];
            size_t L = strlen(de->d_name);
            if (L < 5 || strcmp(de->d_name + L - 4, ".app")) continue;
            snprintf(fp, sizeof(fp), "/usr/share/apps/%s", de->d_name);
            if ((f = fopen(fp, "r")) == NULL) continue;
            memset(a, 0, sizeof(*a));
            while (fgets(line, sizeof(line), f)) {
                char *v = strchr(line, ':');
                if (line[0] == '#' || !v) continue;
                *v++ = '\0';
                while (*v == ' ') v++;
                v[strcspn(v, "\r\n")] = '\0';
                if (!strcmp(line, "name")) snprintf(a->name, sizeof(a->name), "%s", v);
                else if (!strcmp(line, "run")) { snprintf(a->prog, sizeof(a->prog), "%s", v); a->prog[strcspn(a->prog, " ")] = '\0'; }
                else if (!strcmp(line, "icon")) snprintf(a->icon, sizeof(a->icon), "%s", v);
            }
            fclose(f);
            if (!a->name[0] || !a->prog[0]) continue;
            for (k = 0; k < na; k++) if (!strcmp(app[k].prog, a->prog)) break;
            if (k < na) continue;                /* একই প্রোগ্রাম দুবার নয় */
            a->rec = !strcmp(a->prog, cur) ? 3 : (!strcmp(a->prog, "notepad") || !strcmp(a->prog, "code")) ? 1 : 0;
            if (!strcmp(a->prog, "imgview") && ui_file_icon(path, 0, 0, NULL) && !strcmp(ui_file_icon(path, 0, 0, NULL), "image-file")) a->rec = 2;
            na++;
        }
        closedir(d);
    }
    qsort(app, (size_t)na, sizeof(app[0]), ow_cmp);
    if (na && app[0].rec == 3) sel = 0;
    snprintf(title, sizeof(title), "Open %s with", b ? b + 1 : path);
    if (gfx_init_window(title, 460, 540) < 0) return 1;
    ui_init(&U);
    while (ui_run(&U)) {
        const struct ui_theme *t = ui_theme_get();
        int W = U.w, H = U.h, ly = 64, lh = H - ly - 150, rows = lh / 40, i, go_now = 0;
        gfx_clear(U.s, t->window_bg);
        gfx_text(U.s, NULL, 16, 12, "How do you want to open this file?", t->text);
        gfx_text(U.s, NULL, 16, 36, b ? b + 1 : path, t->text_dim);
        ui_sunken(U.s, 12, ly, W - 24, lh, t->field);
        if (U.wheel && ui_hover(&U, 12, ly, W - 24, lh)) top += U.wheel;
        if (top > na - rows) top = na - rows;
        if (top < 0) top = 0;
        gfx_set_clip(U.s, 14, ly + 2, W - 28, lh - 4);
        for (i = top; i < na && i < top + rows + 1; i++) {
            int ry = ly + 2 + (i - top) * 40, hov = ui_hover(&U, 14, ry, W - 28, 40) && U.my < ly + lh;
            if (i == sel) gfx_fill_round_rect(U.s, 16, ry + 1, W - 32, 38, 5, t->select);
            else if (hov) gfx_fill_round_rect(U.s, 16, ry + 1, W - 32, 38, 5, t->face_hover);
            ui_draw_icon(U.s, 24, ry + 4, 32, app[i].icon[0] ? app[i].icon : "program", 'p');
            gfx_text(U.s, NULL, 66, ry + 4, app[i].name, i == sel ? GFX_WHITE : t->field_text);
            gfx_text(U.s, NULL, 66, ry + 21, app[i].rec == 3 ? "now opens it" : app[i].rec ? "suggested" : app[i].prog,
                     i == sel ? GFX_WHITE : t->text_dim);
            if (hov && U.pressed) { sel = i; typed[0] = '\0'; if (U.dclick) go_now = 1; }
        }
        gfx_reset_clip(U.s);
        gfx_text(U.s, NULL, 16, H - 140, "Or another program (its name in /bin):", t->text_dim);
        ui_sunken(U.s, 12, H - 118, W - 24, 28, t->field);
        if (ui_do_textbox(&U, 14, H - 116, W - 28, typed, sizeof(typed)) == 2 && typed[0]) go_now = 1;
        if (typed[0]) sel = -1;
        if (ext[0]) {
            char cl[120];
            snprintf(cl, sizeof(cl), "Always use this app to open %s files", ext);
            ui_do_check(&U, 16, H - 80, cl, &always);
        }
        if (ui_do_button(&U, W - 200, H - 44, 90, 30, "OK") || (U.key == '\n' && sel >= 0)) go_now = 1;
        if (ui_do_button(&U, W - 102, H - 44, 90, 30, "Cancel") || U.key == GFX_KEY_ESC) break;
        if (go_now && (sel >= 0 || typed[0])) {
            const char *prog = typed[0] ? typed : app[sel].prog, *av[3];
            av[0] = prog; av[1] = path; av[2] = NULL;
            if (always && ext[0]) ui_assoc_set(ext, prog);
            if (ui_launch(av, "/") < 0) { ui_msgbox("Open with", "Cannot start that program.", UI_MB_OK | UI_MB_ERROR); continue; }
            ui_recent_add(path);
            break;
        }
    }
    gfx_quit();
    return 0;
}

static int helper_main(const char *what, const char *arg)
{
    if (!strcmp(what, "--openwith")) return openwith_main(arg);   /* ধাপ ৩৮ঞ */
    if (!strcmp(what, "--paste")) {
        if (gfx_init_window("Paste", 480, 300) < 0) return 1;   /* ২৮ছ: শুধু অগ্রগতির জানালা; ৩৮ঞ: Windows 11-এর মাপ */
        ui_init(&U);
        gfx_set_size(480, job_height());         /* ৩৮ঞ: rozwm আগের মাপ মনে রাখলেও এই জানালা নিজের মাপে */
        helper_mode = 1;
        snprintf(cwd, sizeof(cwd), "%s", arg);
        clip_load();
        if (!nclip) {
            helper_msg("Nothing to paste - Copy or Cut something first.", UI_MB_INFO);
        } else {
            gfx_clear(U.s, ui_theme_get()->window_bg);
            do_paste();
            if (strncmp(status_msg, "Copied", 6) && strncmp(status_msg, "Moved", 5) && strncmp(status_msg, "Stopped", 7))
                helper_msg(status_msg, UI_MB_INFO);
        }
    } else if (!strcmp(what, "--rename")) {
        char dir[512], name[256], old[256], b[700];
        const char *sl = strrchr(arg, '/');
        if (!sl) return 1;
        snprintf(dir, sizeof(dir), "%.*s", (int)(sl - arg) ? (int)(sl - arg) : 1, arg);
        snprintf(old, sizeof(old), "%s", sl + 1);
        snprintf(name, sizeof(name), "%s", old);
        /* ধাপ ৩১গ: জানালাটাই প্রশ্নের বাক্স (আগে জানালার ভেতরে আরেকটা ui_inputbox দেখাত) */
        if (gfx_init_window("Rename", 460, 140) < 0) return 1;
        ui_init(&U);
        U.want_focus = 1;
        {
            int answer = -1;
            while (answer < 0 && ui_run(&U)) {
                const struct ui_theme *T = ui_theme_get();
                int r;
                char q[320];
                /* ধাপ ৩৩ঝ (শুধু চেহারা): Delete-এর মতো — বাঁয়ে আইকন, লেখা, নিচে ডানে বোতাম */
                gfx_fill_rect(U.s, 0, 0, U.w, U.h, T->face);
                helper_icon(U.s, 18, 16, "files");
                snprintf(q, sizeof(q), "New name for \"%s\":", old);
                gfx_set_clip(U.s, 66, 0, U.w - 84, U.h);
                gfx_text(U.s, NULL, 66, 20, q, T->text);
                gfx_reset_clip(U.s);
                r = ui_do_textbox(&U, 66, 46, U.w - 84, name, sizeof(name));
                if (r == 2) answer = 1;
                if (ui_do_button(&U, U.w - 192, U.h - 42, 84, 28, "OK")) answer = 1;
                if (ui_do_button(&U, U.w - 100, U.h - 42, 84, 28, "Cancel")) answer = 0;
                if (U.key == GFX_KEY_ESC) answer = 0;
                if (U.key == '\n') answer = 1;
            }
            if (answer < 0) answer = 0;
            if (!answer) name[0] = '\0';
        }
        if (name[0] && strcmp(name, old)) {
            join(b, sizeof(b), dir, name);
            if (strchr(name, '/')) helper_msg("A name cannot contain '/'.", UI_MB_ERROR);
            else if (access(b, F_OK) == 0) helper_msg("That name is already used.", UI_MB_ERROR);
            else if (move_path(arg, b) != 0) {
                char m[600];
                snprintf(m, sizeof(m), "Cannot rename:\n%s", strerror(errno));
                helper_msg(m, UI_MB_ERROR);
            }
        }
    } else if (!strcmp(what, "--missing")) {     /* ধাপ ৩৮জ: ডেস্কটপের শর্টকাটের আসলটা নেই */
        char m[700];
        if (gfx_init_window("Shortcut", 460, 150) < 0) return 1;
        ui_init(&U);
        helper_mode = 1;
        snprintf(m, sizeof(m), "This shortcut does not work any more:\n%s\nwas moved, renamed or deleted.", arg);
        helper_msg(m, UI_MB_WARN);
    } else return 2;
    gfx_quit();
    return 0;
}

int main(int argc, char **argv)
{
    const char *start = argc > 1 ? argv[1] : NULL;
    char title[96];
    if (argc > 2 && (!strcmp(argv[1], "--paste") || !strcmp(argv[1], "--rename") || !strcmp(argv[1], "--missing") ||
                     !strcmp(argv[1], "--openwith")))
        return helper_main(argv[1], argv[2]);
    if (argc > 3 && !strcmp(argv[1], "--paste-list")) {         /* ধাপ ৩৩ঞ: Drag and drop (rozwm/Files থেকে) */
        int r;
        clip_file = argv[2];
        r = helper_main("--paste", argv[3]);
        unlink(argv[2]);                                         /* কপি হলে তালিকা থেকে যেত */
        return r;
    }
    if (gfx_init_window("Files", 880, 600) < 0) {
        perror("files: no screen");
        return 1;
    }
    if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, "/");
    if (ui_trash_dirs(trash_files, sizeof(trash_files), trash_info, sizeof(trash_info)) < 0) trash_files[0] = 0;   /* ধাপ ৩৬ট */
    if (start && !strcmp(start, "--trash")) start = trash_files[0] ? trash_files : NULL;
    if (!start) start = "::home";                /* ধাপ ৩৮ঝ: Windows 11-এর মতো Home পাতা দিয়ে শুরু */
    else if (!strcmp(start, "--gallery")) start = "::gallery";
    prefs_load();                                /* ধাপ ২৮খ */
    {                                            /* ধাপ ৩৮জ: বাঁ প্যানেলের ফোল্ডার না থাকলে বানানো */
        static const char *const ud[] = { "Desktop", "Downloads", "Documents", "Pictures", "Music", "Videos" };
        char p2[600];
        unsigned k;
        for (k = 0; k < sizeof(ud) / sizeof(ud[0]); k++) {
            snprintf(p2, sizeof(p2), "%s/%s", home_dir(), ud[k]);
            mkdir(p2, 0755);
        }
    }
    pins_load();
    favs_load();                                 /* ধাপ ৩৮ঝ */
    ui_init(&U);
    gfx_custom_title(1);                         /* ধাপ ৩৮ঞ: শিরোনাম-ফিতায় ট্যাব (Windows 11-এর মতো) */
    go(start, 0);
    while (ui_run(&U)) {
        int ds_more;
        check_child();                           /* ধাপ ১৯ছ */
        check_bg();                              /* ২৮ছ: পেছনের পেস্ট */
        ds_more = FOLDER_SIZES ? ds_step() : 0;  /* ধাপ ৩৮ঘ: ফোল্ডারের মাপ (৩৮ট: বন্ধ) */
        {                                        /* ধাপ ৩৮ঠ: ডিস্ক/পেন ড্রাইভ লাগানো-খোলা — নিজে হালনাগাদ */
            static long mlast;
            static unsigned msig;
            static char mb[4096];
            long tnow = gfx_ticks_ms();
            if (tnow - mlast >= 1500) {
                long n = rozos_mounts(mb, sizeof(mb) - 1), k;
                unsigned h = 5381;
                mlast = tnow;
                if (n < 0) n = 0;
                mb[n] = '\0';
                for (k = 0; k < n; k++) h = h * 33u + (unsigned char)mb[k];
                if (msig && h != msig) {
                    if (page == 3) read_dir(NULL);
                    else if (!page && !strncmp(cwd, "/mnt/", 5)) {
                        char mp[160], pat[170];
                        const char *sl = strchr(cwd + 5, '/');
                        snprintf(mp, sizeof(mp), "%.*s", sl ? (int)(sl - cwd) : (int)strlen(cwd), cwd);
                        snprintf(pat, sizeof(pat), " %s ", mp);
                        if (!strstr(mb, pat)) {  /* যে ডিস্কে ছিলাম সেটা খুলে ফেলা হয়েছে */
                            go("::pc", 0);
                            snprintf(status_msg, sizeof(status_msg), "%s was removed", mp);
                        }
                    }
                }
                msig = h;
            }
        }
        {                                        /* ধাপ ৪১ম: ফোন লাগানো-খোলা, আর পেছন থেকে আসা তালিকা */
            static long plast, rlast;
            long tnow = gfx_ticks_ms();
            if (!plast || tnow - plast >= 1000) {
                int h = ph_here();
                plast = tnow;
                if (h != ph_present) {
                    ph_present = h;
                    ph_forget(NULL);
                    if (!h && page == 4) { go("::pc", 0); snprintf(status_msg, sizeof(status_msg), "The phone was unplugged"); }
                    else if (page == 3 || page == 4) read_dir(NULL);
                }
            }
            if (ph_seen != ph_rev && (page == 3 || page == 4) && tnow - rlast >= 300) {
                char keep[256] = "";
                ph_seen = ph_rev;
                if (page == 3 && sel >= 0 && sel < ne) snprintf(keep, sizeof(keep), "%s", E[sel].name);
                read_dir(keep[0] ? keep : NULL);
                rlast = gfx_ticks_ms();
            }
        }
        ph_keep = page == 4;
        frame();
        if ((page == 3 || page == 4 || ph_o.state) && (ph_busy() || ph_seen != ph_rev) && (U.tick_ms == 0 || U.tick_ms > 150)) U.tick_ms = 150;   /* ৪১ম */
        if (U.tick_ms == 0 || U.tick_ms > 1500) U.tick_ms = 1500;   /* ৩৮ঠ: ডিস্ক বদল দেখতে (frame()-এর পরে) */
        if (ds_more && (U.tick_ms == 0 || U.tick_ms > 40)) U.tick_ms = 40;
        if (bg_running() && (U.tick_ms == 0 || U.tick_ms > 500)) U.tick_ms = 500;
        if (page) snprintf(title, sizeof(title), "%s - Files", page_label());   /* ধাপ ৩৮ঝ, ৩৮ট */
        else snprintf(title, sizeof(title), "%s - Files", cwd);
        {
            static char last[96];
            if (strcmp(last, title)) { gfx_set_title(title); snprintf(last, sizeof(last), "%s", title); }
        }
    }
    ph_stop();                                   /* ধাপ ৪১ম */
    free_ents();
    gfx_quit();
    return 0;
}
