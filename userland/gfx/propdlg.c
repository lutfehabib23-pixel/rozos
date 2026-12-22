/* rozOS — propdlg: ফাইল/ফোল্ডারের Properties জানালা (ধাপ ৩৮ঘ)
 *
 *   propdlg PATH [PATH ...]
 *
 * Windows-এর Properties-এর "General" পাতার মতো: আইকন আর নাম, ধরন (Type), কিসে খোলে (Opens with), কোথায়
 * (Location), মাপ (Size) আর ডিস্কে জায়গা (Size on disk), ফোল্ডারে ভেতরে কয়টা ফাইল/ফোল্ডার (Contains), তারিখ।
 * Attributes (Read-only/Hidden) ইচ্ছে করে নেই। ফোল্ডারের মাপ গোনা চলে জানালা খোলা রেখেই (একটু একটু করে —
 * বড় ফোল্ডারেও জানালা আটকায় না)। কয়েকটা জিনিস একসাথে দিলে (ডেস্কটপ/Files-এ একাধিক বাছাই) মোট হিসাব।
 * ext2-এ "তৈরির সময়" রাখা হয় না — তাই Created নয়, Modified আর Accessed। Files আর ডেস্কটপের ডান-ক্লিক মেনু
 * এটা চালায়। help properties
 * ধাপ ৩৮ছ: Created (statx-এর stx_btime — নতুন ext2 ডিস্কের 256-বাইট inode, FAT, exFAT, NTFS, tmpfs;
 * পুরনো 128-বাইট inode-এর ext2 ডিস্কে "-") আর Accessed এখন আসল শেষ পড়া (relatime)। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/statvfs.h>                         /* ধাপ ৩৮ট: ডিস্কের Used/Free */
#include <fcntl.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozos.h>                               /* ধাপ ৩৮ট: rozos_mounts */

#define MAXP   256
#define STACK  4096

static ui_ctx U;
static char *paths[MAXP];
static int np;
static long tz_off;

/* হিসাব */
static unsigned long long tot_size, tot_disk;
static unsigned long nfiles, ndirs;
static int counting, all_dirs, any_dir;
static char *stk[STACK];
static int nstk;
static unsigned long skipped;
/* ধাপ ৩৮ট: গোনা থামা যায় এক ফোল্ডারের মাঝখানেও (cur_d খোলা থাকে) — বড় ফোল্ডারেও প্রতি ধাপ ছোট,
 * অন্য প্রোগ্রাম (rozwm) কার্নেল পায়; অন্য ডিস্কের mount-এ ঢোকা নয় (শুরুর পথ নিজে ছাড়া) */
static DIR *cur_d;
static char *cur_dir;
static char mnts[24][96];
static int nmnts;
static int is_disk;                              /* একটা পথ, আর সেটা একটা ডিস্ক (/ বা mount) */
static unsigned long long disk_tot, disk_free;

static const char *base_name(const char *p)
{
    const char *b = strrchr(p, '/');
    return b && b[1] ? b + 1 : p;
}

static void load_tz(void)
{
    FILE *f = fopen("/etc/rozos.conf", "r");
    char line[128];
    while (f && fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "utc_offset=", 11)) {
            const char *q = line + 11;
            int sign = 1, hh = 0, mm = 0;
            if (*q == '-') { sign = -1; q++; } else if (*q == '+') q++;
            sscanf(q, "%d:%d", &hh, &mm);
            tz_off = sign * (hh * 3600L + mm * 60L);
        }
    }
    if (f) fclose(f);
}

/* 71741256 → "71,741,256" */
static void commas(char *out, size_t n, unsigned long long v)
{
    char t[32];
    int len, i, j = 0;
    snprintf(t, sizeof(t), "%llu", v);
    len = (int)strlen(t);
    for (i = 0; i < len && j < (int)n - 1; i++) {
        if (i && (len - i) % 3 == 0 && j < (int)n - 2) out[j++] = ',';
        out[j++] = t[i];
    }
    out[j] = '\0';
}

/* "68.4 MB (71,741,256 bytes)" */
static void size_line(char *out, size_t n, unsigned long long v)
{
    char c[40];
    commas(c, sizeof(c), v);
    if (v < 1024) snprintf(out, n, "%llu bytes", v);
    else if (v < 1024ULL * 1024) snprintf(out, n, "%.1f KB (%s bytes)", (double)v / 1024.0, c);
    else if (v < 1024ULL * 1024 * 1024) snprintf(out, n, "%.1f MB (%s bytes)", (double)v / (1024.0 * 1024.0), c);
    else snprintf(out, n, "%.2f GB (%s bytes)", (double)v / (1024.0 * 1024.0 * 1024.0), c);
}

/* "Monday, December 14, 2026, 12:20:54 AM" (স্থানীয় সময়, /etc/rozos.conf-এর utc_offset) */
static void date_line(char *out, size_t n, time_t t)
{
    static const char *wd[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    static const char *mo[] = { "January", "February", "March", "April", "May", "June", "July", "August",
                                "September", "October", "November", "December" };
    struct tm tm;
    time_t lt = t + tz_off;
    int h;
    if (!gmtime_r(&lt, &tm)) { snprintf(out, n, "-"); return; }
    h = tm.tm_hour % 12;
    if (h == 0) h = 12;
    snprintf(out, n, "%s, %s %d, %d, %d:%02d:%02d %s", wd[tm.tm_wday % 7], mo[tm.tm_mon % 12], tm.tm_mday,
             tm.tm_year + 1900, h, tm.tm_min, tm.tm_sec, tm.tm_hour < 12 ? "AM" : "PM");
}

static int has_ext(const char *n, const char *e)
{
    size_t a = strlen(n), b = strlen(e);
    return a > b && !strcasecmp(n + a - b, e);
}

/* ধরন আর কিসে খোলে (Files-এর classify-এর মতো নাম) */
static void type_of(const char *path, const struct stat *st, char *type, size_t tn, const char **app)
{
    const char *n = base_name(path), *dot = strrchr(n, '.');
    static const struct { const char *ext, *type, *app; } T[] = {
        { ".txt", "Text Document", "Notepad" }, { ".md", "Markdown document", "Notepad" },
        { ".log", "Log file", "Notepad" }, { ".ini", "Settings file", "Notepad" }, { ".conf", "Settings file", "Notepad" },
        { ".csv", "CSV table", "Notepad" }, { ".json", "JSON file", "Notepad" },
        { ".c", "C source file", "Code" }, { ".h", "C header file", "Code" }, { ".cpp", "C++ source file", "Code" },
        { ".hpp", "C++ header file", "Code" }, { ".cc", "C++ source file", "Code" }, { ".lua", "Lua script", "Code" },
        { ".sh", "Shell script", "Code" }, { ".S", "Assembly source", "Code" }, { ".py", "Python script", "Code" },
        { ".png", "PNG image", "Images" }, { ".jpg", "JPEG image", "Images" }, { ".jpeg", "JPEG image", "Images" },
        { ".bmp", "Bitmap image", "Images" }, { ".gif", "GIF image", "Images" }, { ".webp", "WebP image", "Images" },
        { ".pdf", "PDF document", "rozpdf" }, { ".docx", "Word document", "rozword" }, { ".rwd", "rozword document", "rozword" },
        { ".xlsx", "Excel workbook", "rozsheets" }, { ".rsh", "rozSheets workbook", "rozsheets" },
        { ".mp3", "MP3 audio", "rozmusic" }, { ".wav", "WAV audio", "rozmusic" }, { ".ogg", "OGG audio", "rozmusic" },
        { ".flac", "FLAC audio", "rozmusic" }, { ".m4a", "M4A audio", "rozmusic" },
        { ".mp4", "MP4 video", "rozplay" }, { ".mkv", "MKV video", "rozplay" }, { ".webm", "WebM video", "rozplay" },
        { ".avi", "AVI video", "rozplay" }, { ".mov", "QuickTime video", "rozplay" },
        { ".html", "Web page", "NetSurf" }, { ".htm", "Web page", "NetSurf" },
        { ".iso", "Disc image", NULL }, { ".tar", "tar archive", NULL }, { ".gz", "gzip archive", NULL },
        { ".zip", "ZIP archive", NULL }, { ".rozlock", "Locked folder", NULL }, { ".ttf", "TrueType font", "Font viewer" },
        { ".otf", "OpenType font", "Font viewer" }, { ".gguf", "AI model (GGUF)", "rozAI" },
    };
    size_t i;
    *app = NULL;
    if (S_ISDIR(st->st_mode)) { snprintf(type, tn, "File folder"); return; }
    for (i = 0; dot && i < sizeof(T) / sizeof(T[0]); i++)
        if (has_ext(n, T[i].ext)) {
            snprintf(type, tn, "%s (%s)", T[i].type, T[i].ext);
            *app = T[i].app;
            return;
        }
    if (!strcmp(n, "Makefile")) { snprintf(type, tn, "Makefile"); *app = "Code"; return; }
    if (st->st_mode & 0111) { snprintf(type, tn, "Program"); return; }
    if (dot && dot != n) snprintf(type, tn, "%s file (%s)", dot + 1, dot);
    else snprintf(type, tn, "File");
}

static unsigned long long on_disk(const struct stat *st)
{
    if (st->st_blocks > 0) return (unsigned long long)st->st_blocks * 512ULL;
    return ((unsigned long long)st->st_size + 4095) & ~4095ULL;   /* ব্লকের হিসাব না থাকলে ৪ KiB-এ গোল */
}

static void push(const char *p)
{
    if (nstk >= STACK) { skipped++; return; }
    stk[nstk] = strdup(p);
    if (stk[nstk]) nstk++;
}

static void load_mounts(void)
{
    static char mb[4096];
    long n = rozos_mounts(mb, sizeof(mb) - 1);
    char *line, *save;
    if (n <= 0) return;
    mb[n] = '\0';
    for (line = strtok_r(mb, "\n", &save); line && nmnts < 24; line = strtok_r(NULL, "\n", &save)) {
        char dev[32], mp[96];
        if (sscanf(line, "%31s %95s", dev, mp) == 2 && strcmp(mp, "/")) snprintf(mnts[nmnts++], sizeof(mnts[0]), "%s", mp);
    }
}

static int other_mount(const char *p)
{
    int i;
    if (!strcmp(p, "/proc") || !strcmp(p, "/dev") || !strcmp(p, "/sys")) return 1;
    for (i = 0; i < nmnts; i++) if (!strcmp(p, mnts[i])) return 1;
    return 0;
}

/* একটু গোনা (প্রায় budget_ms সময় ধরে) — শেষ হলে counting = 0। ধাপ ৩৮ট: সময় দেখা হয় প্রতি ১৬টা
 * জিনিসে (আগে শুধু এক ফোল্ডার শেষ হলে — হাজার ফাইলের ফোল্ডারে এক ধাক্কায় অনেকক্ষণ আটকে থাকত) */
static void count_step(long budget_ms)
{
    long t0 = gfx_ticks_ms();
    int k = 0;
    for (;;) {
        struct dirent *de;
        char p[1024];
        struct stat st;
        if (!cur_d) {
            if (!nstk || gfx_ticks_ms() - t0 >= budget_ms) break;
            cur_dir = stk[--nstk];
            cur_d = opendir(cur_dir);
            if (!cur_d) { free(cur_dir); cur_dir = NULL; continue; }
        }
        if ((++k & 15) == 0 && gfx_ticks_ms() - t0 >= budget_ms) break;
        de = readdir(cur_d);
        if (!de) { closedir(cur_d); cur_d = NULL; free(cur_dir); cur_dir = NULL; continue; }
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        snprintf(p, sizeof(p), "%s/%s", strcmp(cur_dir, "/") ? cur_dir : "", de->d_name);
        if (lstat(p, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            ndirs++;
            if (!other_mount(p)) push(p);
        } else {
            nfiles++;
            tot_size += (unsigned long long)st.st_size;
            tot_disk += on_disk(&st);
        }
    }
    if (!nstk && !cur_d) counting = 0;
}

static void row(int y, const char *key, const char *val)
{
    const struct ui_theme *t = ui_theme_get();
    ui_label(U.s, 20, y, key, t->text);
    ui_label(U.s, 130, y, val, t->text);
}

int main(int argc, char **argv)
{
    struct stat st0;
    time_t btime0 = 0;                           /* ধাপ ৩৮ছ: 0 = অজানা */
    char type[120], loc[600], name[300], line[200];
    const char *app = NULL;
    int i, multi;

    for (i = 1; i < argc && np < MAXP; i++) paths[np++] = argv[i];
    if (np == 0) {
        fprintf(stderr, "usage: propdlg PATH [PATH ...]\n");
        return 2;
    }
    if (stat(paths[0], &st0) != 0) {
        fprintf(stderr, "propdlg: %s: cannot read\n", paths[0]);
        return 2;
    }
    load_tz();
    {                                            /* ধাপ ৩৮ছ: তৈরির সময় আর শেষ পড়া */
        struct statx sx;
        if (statx(AT_FDCWD, paths[0], 0, STATX_BTIME | STATX_ATIME, &sx) == 0) {
            if (sx.stx_mask & STATX_BTIME) btime0 = (time_t)sx.stx_btime.tv_sec;
            if (sx.stx_mask & STATX_ATIME) st0.st_atime = (time_t)sx.stx_atime.tv_sec;
        }
    }
    multi = np > 1;
    load_mounts();                               /* ধাপ ৩৮ট */
    if (!multi && S_ISDIR(st0.st_mode) && (!strcmp(paths[0], "/") || other_mount(paths[0]))) {
        struct statvfs v;                        /* ডিস্ক: Windows-এর মতো Used/Free/Capacity, গোনা নয় */
        if (statvfs(paths[0], &v) == 0) {
            unsigned long long bs = v.f_frsize ? v.f_frsize : v.f_bsize;
            is_disk = 1;
            disk_tot = (unsigned long long)v.f_blocks * bs;
            disk_free = (unsigned long long)v.f_bavail * bs;
        }
    }
    all_dirs = 1;
    for (i = 0; i < np; i++) {
        struct stat st;
        if (stat(paths[i], &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            any_dir = 1;
            if (multi) ndirs++;
            if (!is_disk) push(paths[i]);        /* ৩৮ট: ডিস্ক গোনা নয় */
        } else {
            all_dirs = 0;
            if (multi) nfiles++;
            tot_size += (unsigned long long)st.st_size;
            tot_disk += on_disk(&st);
        }
    }
    counting = nstk > 0;
    type_of(paths[0], &st0, type, sizeof(type), &app);
    if (is_disk) snprintf(type, sizeof(type), "%s", !strcmp(paths[0], "/") ? "rozOS disk" : "Local disk");   /* ৩৮ট */
    if (multi) {
        int same = 1;
        for (i = 1; i < np && same; i++) {
            struct stat st;
            char t2[120];
            const char *a2;
            if (stat(paths[i], &st) != 0) continue;
            type_of(paths[i], &st, t2, sizeof(t2), &a2);
            if (strcmp(t2, type)) same = 0;
        }
        if (same) { char t3[160]; snprintf(t3, sizeof(t3), "All of type %s", type); snprintf(type, sizeof(type), "%s", t3); }
        else snprintf(type, sizeof(type), "Multiple types");
        snprintf(name, sizeof(name), "%d items", np);
    } else
        snprintf(name, sizeof(name), "%s", base_name(paths[0]));
    {
        const char *b = strrchr(paths[0], '/');
        if (b && b != paths[0]) snprintf(loc, sizeof(loc), "%.*s", (int)(b - paths[0]), paths[0]);
        else snprintf(loc, sizeof(loc), "/");
    }
    snprintf(line, sizeof(line), "%s Properties", multi ? name : base_name(paths[0]));
    if (gfx_init_window(line, 440, 496) < 0) {   /* ধাপ ৩৮ছ: Created-এর সারি (+26) */
        fprintf(stderr, "propdlg: needs the desktop\n");
        return 2;
    }
    ui_init(&U);
    U.want_focus = 1;
    while (ui_run(&U)) {
        const struct ui_theme *t = ui_theme_get();
        char v[200];
        int y = 52;
        if (counting) { count_step(30); U.tick_ms = 60; } else U.tick_ms = 0;
        gfx_clear(U.s, t->window_bg);
        /* "General" ট্যাব (একটাই) */
        ui_label(U.s, 22, 14, "General", t->text);
        gfx_fill_rect(U.s, 18, 34, gfx_text_width(NULL, "General") + 10, 2, t->accent);
        ui_separator(U.s, 10, 38, U.w - 20);
        ui_draw_icon(U.s, 20, y, 32, multi ? (any_dir ? "folder" : "file") : is_disk ? (!strcmp(paths[0], "/") ? "drive-system" : "drive") : (S_ISDIR(st0.st_mode) ? "folder" : ui_file_icon(paths[0], 0, (st0.st_mode & 0111) != 0, NULL)),
                     S_ISDIR(st0.st_mode) ? 'f' : 'd');
        gfx_fill_rect(U.s, 130, y + 6, U.w - 150, 24, ui_theme_get()->window_bg);
        ui_label(U.s, 136, y + 10, name, t->text);
        gfx_fill_rect(U.s, 130, y + 30, U.w - 150, 1, t->text_dim);
        y += 52;
        ui_separator(U.s, 20, y, U.w - 40);
        y += 14;
        row(y, "Type:", type); y += 26;
        if (!multi && !S_ISDIR(st0.st_mode)) { row(y, "Opens with:", app ? app : "-"); y += 26; }
        ui_separator(U.s, 20, y, U.w - 40);
        y += 14;
        row(y, "Location:", loc); y += 26;
        if (is_disk) {                           /* ধাপ ৩৮ট: ডিস্ক — বার আর Used/Free/Capacity */
            unsigned long long used = disk_tot > disk_free ? disk_tot - disk_free : 0;
            int bw = U.w - 40;
            size_line(v, sizeof(v), used);
            row(y, "Used space:", v); y += 26;
            size_line(v, sizeof(v), disk_free);
            row(y, "Free space:", v); y += 26;
            size_line(v, sizeof(v), disk_tot);
            row(y, "Capacity:", v); y += 26;
            gfx_fill_rect(U.s, 20, y + 2, bw, 14, t->dark);
            if (disk_tot) gfx_fill_rect(U.s, 20, y + 2, (int)(bw * (used * 1000 / disk_tot) / 1000), 14,
                                        used * 10 >= disk_tot * 9 ? GFX_RGB(218, 38, 38) : t->accent);
            gfx_rect(U.s, 20, y + 2, bw, 14, t->light2);
            y += 24;
        } else {
        size_line(v, sizeof(v), tot_size);
        row(y, "Size:", counting ? (strcat(v, " ..."), v) : v); y += 26;
        size_line(v, sizeof(v), tot_disk);
        row(y, "Size on disk:", v); y += 26;
        if (any_dir) {
            char a[40], b[40];
            commas(a, sizeof(a), nfiles);
            commas(b, sizeof(b), ndirs - (multi ? 0 : 0));
            snprintf(v, sizeof(v), "%s Files, %s Folders%s", a, b, counting ? "  (counting...)" : skipped ? "  (very deep - not all counted)" : "");
            row(y, "Contains:", v); y += 26;
        }
        }                                        /* ৩৮ট: is_disk-এর else শেষ */
        ui_separator(U.s, 20, y, U.w - 40);
        y += 14;
        if (!multi) {
            if (btime0 > 0) date_line(v, sizeof(v), btime0);   /* ধাপ ৩৮ছ */
            else snprintf(v, sizeof(v), "-  (this disk does not keep it)");
            row(y, "Created:", v); y += 26;
            date_line(v, sizeof(v), st0.st_mtime);
            row(y, "Modified:", v); y += 26;
            date_line(v, sizeof(v), st0.st_atime);
            row(y, "Accessed:", v); y += 26;
        }
        if (ui_do_button(&U, U.w - 196, U.h - 44, 84, 28, "OK")) ui_quit(&U);
        if (ui_do_button(&U, U.w - 104, U.h - 44, 84, 28, "Cancel")) ui_quit(&U);
        if (U.key == GFX_KEY_ESC || U.key == '\n') ui_quit(&U);
    }
    gfx_quit();
    return 0;
}
