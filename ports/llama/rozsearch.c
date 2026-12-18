/* rozOS — rozsearch: অর্থ দিয়ে ফাইল খোঁজা (ধাপ ৩৭ঘ), llama প্যাকেজের সাথে
 *
 *   rozsearch "cat pictures"          খোঁজা (rozsearch search ... -এর ছোট রূপ)
 *   rozsearch search [-n N] [--plain] QUERY...
 *   rozsearch index [-q] [DIR]        home (বা তার ভেতরের DIR) তালিকায় তোলা — শুধু বদলানো/নতুন ফাইল
 *   rozsearch status                  কতগুলো ফাইল, শেষ কবে, এখন চলছে কিনা
 *   rozsearch exclude DIR | include DIR | excluded
 *   rozsearch forget                  তালিকা মুছে ফেলা (ফাইল নয়)
 *
 * কীভাবে: প্রতিটা ফাইলের নাম আর (লেখার ফাইল হলে) লেখার টুকরো embeddinggemma দিয়ে সংখ্যার সারি (vector)
 * হয় — librozai-র rozai_embed_ex(ROZAI_EMBED_SEARCH)। সারিগুলো SQLite-এ sqlite-vec-এর vec0 টেবিলে
 * (~/.local/share/rozai/search.db)। খোঁজার কথাও vector হয়; সবচেয়ে কাছেরগুলো (cosine) = ফল।
 * ধাপ ৩৭ঙ: ছবির লেখা rozocr দিয়ে (rozocr প্যাকেজ বসানো থাকলে), PDF-এর লেখা rozocr বা rozpdf -t দিয়ে
 * (স্ক্যান করা পাতা হলে rozocr পাতার ছবি পড়ে)। এগুলো পরে বসালে ছবি/PDF আবার পড়া হয় (files.caps)।
 *
 * নিরাপত্তা: শুধু $HOME-এর ভেতরে; লুকানো (.) ফাইল/ফোল্ডার, symlink আর অন্য ডিস্কে (mount — NVMe, পেন
 * ড্রাইভ) কখনো যায় না (st_dev আলাদা হলে বাদ)। ফাইল শুধু পড়ে — কিছু বদলায় না।
 *
 * --plain (Files আর taskbar-এর খোঁজা এটা পড়ে), প্রতি লাইনে ট্যাবে ভাগ:
 *   R <score 0-100> <path> <snippet>      একটা ফল
 *   I <message>                           খবর (যেমন তালিকা বানানো চলছে)
 *   E <code> <message>                    ভুল; code: noengine, nomodel, other */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <signal.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sqlite3.h>
#include "rozai.h"

int sqlite3_vec_init(sqlite3 *db, char **pzErrMsg, const void *pApi);

#define MAX_FILES    20000
#define MAX_DEPTH    16
#define TEXT_READ    8192             /* প্রতিটা ফাইলের শুরু থেকে এটুকুই পড়া (বিষয় বোঝার জন্য যথেষ্ট) */
#define CHUNK        1000
/* প্রতি টুকরোয় মডেলের অনেক হিসাব (embeddinggemma: AVX2-তে ~০.৩–১ সেকেন্ড) — তাই কম টুকরো:
 * লেখা (txt, md, html ...) ৬টা পর্যন্ত, কোড/সেটিং/ডেটা ১টা (মাথার অংশ), নাম-ছাড়া লেখার ফাইল ২টা */
#define MAX_CHUNKS   6
#define MAX_DIM      4096
#define STALE_SEC    (15 * 60)

static char home[512], dbpath[600], lockpath[600], progpath[600], confpath[600];
static sqlite3 *db;
static int quiet, plain;
static char excl[32][512];
static int nexcl;
static dev_t home_dev;

/* ---------- সাহায্যকারী ---------- */

static void setup_paths(void)
{
    const char *h = getenv("HOME");
    char d[600];
    snprintf(home, sizeof(home), "%s", h && *h ? h : "/home");
    while (strlen(home) > 1 && home[strlen(home) - 1] == '/') home[strlen(home) - 1] = '\0';
    snprintf(d, sizeof(d), "%s/.local", home); mkdir(d, 0755);
    snprintf(d, sizeof(d), "%s/.local/share", home); mkdir(d, 0755);
    snprintf(d, sizeof(d), "%s/.local/share/rozai", home); mkdir(d, 0755);
    snprintf(dbpath, sizeof(dbpath), "%s/.local/share/rozai/search.db", home);
    snprintf(lockpath, sizeof(lockpath), "%s/.local/share/rozai/search.lock", home);
    snprintf(progpath, sizeof(progpath), "%s/.local/share/rozai/search.progress", home);
    snprintf(confpath, sizeof(confpath), "%s/.config/rozsearch.conf", home);
}

static void err_out(const char *code, const char *msg)
{
    if (plain) printf("E\t%s\t%s\n", code, msg);
    else fprintf(stderr, "rozsearch: %s\n", msg);
}

static void info_out(const char *msg)
{
    if (plain) printf("I\t%s\n", msg);
    else if (!quiet) printf("%s\n", msg);
}

/* librozai-র ভুল → ধরন */
static const char *ai_code(const char *e)
{
    if (strstr(e, "no search model")) return "nomodel";
    if (strstr(e, "not installed") || strstr(e, "could not run") || strstr(e, "did not start") ||
        strstr(e, "while starting")) return "noengine";
    return "other";
}

static void read_conf(void)
{
    FILE *f = fopen(confpath, "r");
    char line[600];
    nexcl = 0;
    while (f && fgets(line, sizeof(line), f) && nexcl < 32) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!strncmp(line, "exclude=", 8) && line[8] == '/') {
            snprintf(excl[nexcl], sizeof(excl[nexcl]), "%s", line + 8);
            while (strlen(excl[nexcl]) > 1 && excl[nexcl][strlen(excl[nexcl]) - 1] == '/')
                excl[nexcl][strlen(excl[nexcl]) - 1] = '\0';
            nexcl++;
        }
    }
    if (f) fclose(f);
}

static int write_conf(void)
{
    char d[600], tmp[620];
    FILE *f;
    int i;
    snprintf(d, sizeof(d), "%s/.config", home);
    mkdir(d, 0755);
    snprintf(tmp, sizeof(tmp), "%s.tmp", confpath);
    f = fopen(tmp, "w");
    if (!f) return -1;
    fprintf(f, "# rozsearch - folders left out of search by meaning (rozsearch exclude/include)\n");
    for (i = 0; i < nexcl; i++) fprintf(f, "exclude=%s\n", excl[i]);
    if (fclose(f) != 0) return -1;
    return rename(tmp, confpath);
}

static int excluded(const char *p)
{
    int i;
    for (i = 0; i < nexcl; i++) {
        size_t l = strlen(excl[i]);
        if (!strncmp(p, excl[i], l) && (p[l] == '\0' || p[l] == '/')) return 1;
    }
    return 0;
}

/* p কি home-এর ভেতরে (বা home নিজে) */
static int in_home(const char *p)
{
    size_t l = strlen(home);
    return !strncmp(p, home, l) && (p[l] == '\0' || p[l] == '/');
}

static int has_ext(const char *name, const char *const *list)
{
    const char *dot = strrchr(name, '.');
    int i;
    if (!dot || dot == name) return 0;
    for (i = 0; list[i]; i++) if (!strcasecmp(dot + 1, list[i])) return 1;
    return 0;
}

static const char *const prose_ext[] = {
    "txt", "md", "markdown", "rst", "org", "tex", "html", "htm", "srt", "vtt", NULL
};
static const char *const text_ext[] = {
    "txt", "md", "markdown", "rst", "log", "c", "h", "cpp", "hpp", "cc", "cxx", "hh", "py", "js", "ts", "lua",
    "rs", "go", "java", "kt", "cs", "rb", "pl", "php", "sh", "rsh_txt", "asm", "s", "inc", "mk", "cmake",
    "json", "xml", "yml", "yaml", "toml", "ini", "conf", "cfg", "csv", "tsv", "html", "htm", "css", "sql",
    "tex", "srt", "vtt", "org", "rozsh", "bas", "f", "pas", NULL
};
static const char *const pic_ext[] = { "png", "jpg", "jpeg", "gif", "bmp", "webp", "ppm", "pgm", "tga", "ico", "svg", NULL };
static const char *const music_ext[] = { "mp3", "ogg", "wav", "flac", "m4a", "opus", "aac", "mid", NULL };
static const char *const video_ext[] = { "mp4", "mkv", "webm", "avi", "mov", "m4v", "mpg", "mpeg", NULL };
static const char *const doc_ext[] = { "docx", "rwd", "odt", "rtf", "doc", NULL };
static const char *const sheet_ext[] = { "xlsx", "rsh", "ods", "xls", NULL };
static const char *const arch_ext[] = { "zip", "tar", "gz", "xz", "bz2", "7z", "tgz", "zst", NULL };

static const char *kind_word(const char *name, int isdir, mode_t mode)
{
    if (isdir) return "folder";
    if (has_ext(name, pic_ext)) return "picture (photo, image)";
    if (has_ext(name, music_ext)) return "music (song, audio)";
    if (has_ext(name, video_ext)) return "video (movie, film)";
    if (has_ext(name, doc_ext)) return "document (Word)";
    if (has_ext(name, sheet_ext)) return "spreadsheet (table)";
    if (!strcasecmp(strrchr(name, '.') ? strrchr(name, '.') : "", ".pdf")) return "PDF document";
    if (has_ext(name, arch_ext)) return "archive (compressed)";
    if (mode & 0111) return "program";
    return "file";
}

/* ---------- ধাপ ৩৭ঙ: ছবি আর PDF-এর লেখা (rozocr / rozpdf) ---------- */
static int have_ocr = -1, have_pdf = -1;

static int is_pdf(const char *name)
{
    const char *d = strrchr(name, '.');
    return d && !strcasecmp(d, ".pdf");
}

/* এই ফাইলটা কোন সাহায্যকারী দিয়ে পড়া যায় (বিট: ১ = rozocr, ২ = rozpdf) — বদলালে আবার পড়া */
static int want_caps(const char *name)
{
    if (have_ocr < 0) { have_ocr = access("/usr/bin/rozocr", X_OK) == 0; have_pdf = access("/usr/bin/rozpdf", X_OK) == 0; }
    if (has_ext(name, pic_ext)) return have_ocr ? 1 : 0;
    if (is_pdf(name)) return (have_ocr ? 1 : 0) | (have_pdf ? 2 : 0);
    return 0;
}

/* প্রোগ্রাম চালিয়ে stdout (সর্বোচ্চ max বাইট) buf-এ; ফেরত বাইট, ভুলে -1 */
static long run_capture(char *const argv[], char *buf, long max)
{
    int pfd[2], st;
    long len = 0;
    pid_t pid;
    if (pipe(pfd) < 0) return -1;
    pid = fork();
    if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
    if (pid == 0) {
        int fd;
        dup2(pfd[1], 1);
        fd = open("/dev/null", O_RDWR);
        if (fd >= 0) { dup2(fd, 0); dup2(fd, 2); }
        for (fd = 3; fd < 256; fd++) close(fd);
        execv(argv[0], argv);
        _exit(127);
    }
    close(pfd[1]);
    for (;;) {
        char junk[4096];
        ssize_t r = len < max ? read(pfd[0], buf + len, (size_t)(max - len)) : read(pfd[0], junk, sizeof(junk));
        if (r <= 0) break;
        if (len < max) len += r;
    }
    close(pfd[0]);
    waitpid(pid, &st, 0);
    return len;
}

/* ছবি/PDF-এর লেখা buf-এ (malloc করা, TEXT_READ পর্যন্ত); নেই = NULL */
static char *helper_text(const char *path, const char *name, long *n)
{
    char *buf = malloc(TEXT_READ + 1), *argv[8];
    *n = 0;
    if (!buf) return NULL;
    if (has_ext(name, pic_ext) && have_ocr) {
        argv[0] = "/usr/bin/rozocr"; argv[1] = "-q"; argv[2] = (char *)path; argv[3] = NULL;
        *n = run_capture(argv, buf, TEXT_READ);
    } else if (is_pdf(name) && have_ocr) {                  /* লেখা থাকলে সেটা, স্ক্যান হলে ছবি পড়ে */
        argv[0] = "/usr/bin/rozocr"; argv[1] = "-q"; argv[2] = "-p"; argv[3] = "3"; argv[4] = (char *)path; argv[5] = NULL;
        *n = run_capture(argv, buf, TEXT_READ);
    } else if (is_pdf(name) && have_pdf) {
        argv[0] = "/usr/bin/rozpdf"; argv[1] = "-t"; argv[2] = (char *)path; argv[3] = "1"; argv[4] = "3"; argv[5] = NULL;
        *n = run_capture(argv, buf, TEXT_READ);
    }
    if (*n <= 0) { free(buf); *n = 0; return NULL; }
    buf[*n] = '\0';
    return buf;
}

/* প্রথম ৪KB-তে NUL নেই আর বেশিরভাগ ছাপার অক্ষর = লেখা */
static int looks_text(const unsigned char *b, size_t n)
{
    size_t i, bad = 0;
    if (n > 4096) n = 4096;
    for (i = 0; i < n; i++) {
        if (b[i] == 0) return 0;
        if (b[i] < 9 || (b[i] > 13 && b[i] < 32 && b[i] != 27)) bad++;
    }
    return bad * 20 <= n;
}

/* নামের _ - . জায়গায় ফাঁকা (মডেল শব্দ ভালো বোঝে) */
static void pretty_name(const char *name, char *out, size_t size)
{
    size_t i;
    snprintf(out, size, "%s", name);
    for (i = 0; out[i]; i++) if (out[i] == '_' || out[i] == '-') out[i] = ' ';
}

/* ---------- ডাটাবেস ---------- */

static int db_exec(const char *sql)
{
    char *e = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &e) != SQLITE_OK) {
        if (!quiet) fprintf(stderr, "rozsearch: sql: %s\n", e ? e : "?");
        sqlite3_free(e);
        return -1;
    }
    return 0;
}

static int db_open(int create)
{
    struct stat st;
    if (!create && stat(dbpath, &st) != 0) return 1;            /* এখনো নেই */
    sqlite3_auto_extension((void (*)(void))sqlite3_vec_init);
    if (sqlite3_open(dbpath, &db) != SQLITE_OK) {
        err_out("other", "cannot open the search index");
        return -1;
    }
    sqlite3_busy_timeout(db, 8000);
    if (db_exec("CREATE TABLE IF NOT EXISTS meta(k TEXT PRIMARY KEY, v TEXT);"
                "CREATE TABLE IF NOT EXISTS files(id INTEGER PRIMARY KEY, path TEXT UNIQUE, mtime INTEGER, size INTEGER, seen INTEGER);"
                "CREATE TABLE IF NOT EXISTS chunks(id INTEGER PRIMARY KEY, file INTEGER, text TEXT);"
                "CREATE INDEX IF NOT EXISTS chunks_file ON chunks(file);") < 0) return -1;
    /* ধাপ ৩৭ঙ: কোন সাহায্যকারী (rozocr/rozpdf) দিয়ে পড়া হয়েছিল — আগে থেকে থাকলে ভুল আসে, সেটা ঠিক আছে */
    sqlite3_exec(db, "ALTER TABLE files ADD COLUMN caps INTEGER DEFAULT 0", NULL, NULL, NULL);
    return 0;
}

static long meta_get(const char *k)
{
    sqlite3_stmt *st;
    long v = 0;
    if (sqlite3_prepare_v2(db, "SELECT v FROM meta WHERE k=?", -1, &st, NULL) != SQLITE_OK) return 0;
    sqlite3_bind_text(st, 1, k, -1, SQLITE_STATIC);
    if (sqlite3_step(st) == SQLITE_ROW) v = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return v;
}

static void meta_set(const char *k, long v)
{
    sqlite3_stmt *st;
    if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO meta(k,v) VALUES(?,?)", -1, &st, NULL) != SQLITE_OK) return;
    sqlite3_bind_text(st, 1, k, -1, SQLITE_STATIC);
    sqlite3_bind_int64(st, 2, v);
    sqlite3_step(st);
    sqlite3_finalize(st);
}

static long count_rows(const char *table)
{
    char sql[80];
    sqlite3_stmt *st;
    long n = 0;
    snprintf(sql, sizeof(sql), "SELECT count(*) FROM %s", table);
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) return 0;
    if (sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return n;
}

/* vec0 টেবিল (মাত্রা প্রথম vector দেখে); মডেল বদলে মাত্রা বদলালে পুরো তালিকা নতুন করে */
static int ensure_vecs(int dim)
{
    long have = meta_get("dim");
    char sql[160];
    if (have == dim) return 0;
    if (have) {
        info_out("the search model changed - building the index again");
        db_exec("DROP TABLE IF EXISTS vecs; DELETE FROM chunks; DELETE FROM files;");
    }
    snprintf(sql, sizeof(sql), "CREATE VIRTUAL TABLE IF NOT EXISTS vecs USING vec0(embedding float[%d] distance_metric=cosine)", dim);
    if (db_exec(sql) < 0) return -1;
    meta_set("dim", dim);
    return 0;
}

static void drop_file_rows(long fid)
{
    sqlite3_stmt *q, *d;
    if (sqlite3_prepare_v2(db, "SELECT id FROM chunks WHERE file=?", -1, &q, NULL) != SQLITE_OK) return;
    if (meta_get("dim") && sqlite3_prepare_v2(db, "DELETE FROM vecs WHERE rowid=?", -1, &d, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(q, 1, fid);
        while (sqlite3_step(q) == SQLITE_ROW) {
            sqlite3_bind_int64(d, 1, sqlite3_column_int64(q, 0));
            sqlite3_step(d);
            sqlite3_reset(d);
        }
        sqlite3_finalize(d);
    }
    sqlite3_finalize(q);
    if (sqlite3_prepare_v2(db, "DELETE FROM chunks WHERE file=?", -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(q, 1, fid);
        sqlite3_step(q);
        sqlite3_finalize(q);
    }
}

/* ---------- তালিকায় তোলা ---------- */

static float vbuf[MAX_DIM];
static long n_done, n_total, n_new, n_err;
static char last_err[300];
static int fatal;                                 /* ইঞ্জিন/মডেল নেই — থামা */

static void progress(void)
{
    FILE *f = fopen(progpath, "w");
    if (f) { fprintf(f, "%ld %ld\n", n_done, n_total); fclose(f); }
}

/* একটা টুকরো → vector → chunks + vecs */
static int add_chunk(long fid, const char *doc, const char *keep)
{
    sqlite3_stmt *st;
    long cid;
    int dim = rozai_embed_ex(doc, ROZAI_EMBED_SEARCH, vbuf, MAX_DIM);
    if (dim < 0) {
        snprintf(last_err, sizeof(last_err), "%s", rozai_error());
        if (strcmp(ai_code(last_err), "other")) fatal = 1;
        return -1;
    }
    if (dim > MAX_DIM || ensure_vecs(dim) < 0) { fatal = 1; snprintf(last_err, sizeof(last_err), "bad vector size %d", dim); return -1; }
    if (sqlite3_prepare_v2(db, "INSERT INTO chunks(file,text) VALUES(?,?)", -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_int64(st, 1, fid);
    sqlite3_bind_text(st, 2, keep, -1, SQLITE_TRANSIENT);
    sqlite3_step(st);
    sqlite3_finalize(st);
    cid = (long)sqlite3_last_insert_rowid(db);
    if (sqlite3_prepare_v2(db, "INSERT INTO vecs(rowid, embedding) VALUES(?,?)", -1, &st, NULL) != SQLITE_OK) return -1;
    sqlite3_bind_int64(st, 1, cid);
    sqlite3_bind_blob(st, 2, vbuf, dim * (int)sizeof(float), SQLITE_TRANSIENT);
    if (sqlite3_step(st) != SQLITE_DONE) { sqlite3_finalize(st); return -1; }
    sqlite3_finalize(st);
    return 0;
}

/* লেখা পরিষ্কার: নিয়ন্ত্রণ-অক্ষর → ফাঁকা, ভাঙা UTF-8-এর শেষ অংশ বাদ */
static size_t clean_text(char *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)b[i];
        if (c < 32 && c != '\n' && c != '\t') b[i] = ' ';
    }
    while (n > 0 && ((unsigned char)b[n - 1] & 0xC0) == 0x80) n--;          /* শেষের অর্ধেক অক্ষর */
    if (n > 0 && (unsigned char)b[n - 1] >= 0xC0) n--;
    b[n] = '\0';
    return n;
}

/* UTF-8-এর মাঝে না কেটে CHUNK-এর কাছাকাছি একটা ভাঙার জায়গা (লাইনের শেষ পছন্দ) */
static size_t cut_at(const char *b, size_t n)
{
    size_t i, best = 0;
    if (n <= CHUNK) return n;
    for (i = CHUNK / 2; i < CHUNK; i++) if (b[i] == '\n') best = i + 1;
    if (!best) for (i = CHUNK - 1; i > CHUNK / 2; i--) if (b[i] == ' ') { best = i + 1; break; }
    if (!best) {
        best = CHUNK;
        while (best > 0 && ((unsigned char)b[best] & 0xC0) == 0x80) best--;
    }
    return best;
}

static void index_one(const char *path, const char *name, const struct stat *st, int isdir)
{
    sqlite3_stmt *q;
    long fid = 0, om = -1, os = -1, oc = 0, wc = want_caps(name);
    char nice[300], doc[CHUNK + 600], keep[CHUNK + 8], parent[200];
    const char *sl;
    int chunks = 0;

    if (sqlite3_prepare_v2(db, "SELECT id, mtime, size, caps FROM files WHERE path=?", -1, &q, NULL) != SQLITE_OK) return;
    sqlite3_bind_text(q, 1, path, -1, SQLITE_STATIC);
    if (sqlite3_step(q) == SQLITE_ROW) {
        fid = sqlite3_column_int64(q, 0);
        om = sqlite3_column_int64(q, 1);
        os = sqlite3_column_int64(q, 2);
        oc = sqlite3_column_int64(q, 3);
    }
    sqlite3_finalize(q);
    if (fid && om == (long)st->st_mtime && os == (long)st->st_size && oc == wc) {   /* বদলায়নি (৩৭ঙ: সাহায্যকারীও একই) */
        if (sqlite3_prepare_v2(db, "UPDATE files SET seen=1 WHERE id=?", -1, &q, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(q, 1, fid);
            sqlite3_step(q);
            sqlite3_finalize(q);
        }
        return;
    }
    db_exec("SAVEPOINT one");
    if (fid) drop_file_rows(fid);
    else {
        if (sqlite3_prepare_v2(db, "INSERT INTO files(path,mtime,size,seen) VALUES(?,-1,-1,1)", -1, &q, NULL) != SQLITE_OK) {
            db_exec("ROLLBACK TO one; RELEASE one");
            return;
        }
        sqlite3_bind_text(q, 1, path, -1, SQLITE_STATIC);
        sqlite3_step(q);
        sqlite3_finalize(q);
        fid = (long)sqlite3_last_insert_rowid(db);
    }

    pretty_name(name, nice, sizeof(nice));
    sl = strrchr(path, '/');
    {
        const char *pb = path;
        size_t pl = sl ? (size_t)(sl - path) : 0;
        const char *ps;
        char pd[600];
        snprintf(pd, sizeof(pd), "%.*s", (int)pl, pb);
        ps = strrchr(pd, '/');
        snprintf(parent, sizeof(parent), "%s", ps ? ps + 1 : pd);
    }
    /* ১) নাম আর ধরন — সব ফাইল/ফোল্ডারের */
    snprintf(doc, sizeof(doc), "title: %s | text: %s named %s, in the folder %s", nice, kind_word(name, isdir, st->st_mode), nice, parent);
    snprintf(keep, sizeof(keep), "%s", "");
    if (add_chunk(fid, doc, keep) == 0) chunks++;

    /* ২ক) ধাপ ৩৭ঙ: ছবি আর PDF-এর লেখা (rozocr / rozpdf) — লেখার মতোই টুকরো, MAX_CHUNKS পর্যন্ত */
    if (!fatal && !isdir && wc && st->st_size > 0 && st->st_size < 64L * 1024 * 1024) {
        long hn;
        char *buf = helper_text(path, name, &hn);
        if (buf) {
            size_t len = clean_text(buf, (size_t)hn), pos = 0;
            int k = 0;
            while (pos < len && k < MAX_CHUNKS && !fatal) {
                size_t c = cut_at(buf + pos, len - pos), j, nonsp = 0;
                for (j = 0; j < c; j++) if (buf[pos + j] != ' ' && buf[pos + j] != '\n' && buf[pos + j] != '\t') nonsp++;
                if (nonsp >= 4) {
                    snprintf(keep, sizeof(keep), "%.*s", (int)c, buf + pos);
                    snprintf(doc, sizeof(doc), "title: %s | text: %s", nice, keep);
                    if (add_chunk(fid, doc, keep) == 0) chunks++;
                    k++;
                }
                pos += c;
            }
            free(buf);
        }
    }

    /* ২) লেখার ফাইল হলে লেখার টুকরো */
    if (!fatal && !isdir && st->st_size > 0) {
        int maybe = has_ext(name, text_ext) || !strchr(name, '.');
        if (maybe && !has_ext(name, pic_ext)) {
            int fd = open(path, O_RDONLY);
            if (fd >= 0) {
                char *buf = malloc(TEXT_READ + 1);
                ssize_t n = 0, r;
                while (buf && n < TEXT_READ && (r = read(fd, buf + n, (size_t)(TEXT_READ - n))) > 0) n += r;
                close(fd);
                if (buf && n > 0 && looks_text((unsigned char *)buf, (size_t)n)) {
                    size_t len = clean_text(buf, (size_t)n), pos = 0;
                    int k = 0, lim = has_ext(name, prose_ext) ? MAX_CHUNKS : strchr(name, '.') ? 1 : 2;
                    while (pos < len && k < lim && !fatal) {
                        size_t c = cut_at(buf + pos, len - pos), j, nonsp = 0;
                        for (j = 0; j < c; j++) if (buf[pos + j] != ' ' && buf[pos + j] != '\n' && buf[pos + j] != '\t') nonsp++;
                        if (nonsp >= 8) {
                            snprintf(keep, sizeof(keep), "%.*s", (int)c, buf + pos);
                            snprintf(doc, sizeof(doc), "title: %s | text: %s", nice, keep);
                            if (add_chunk(fid, doc, keep) == 0) chunks++;
                            k++;
                        }
                        pos += c;
                    }
                }
                free(buf);
            }
        }
    }
    if (fatal || !chunks) {                       /* কিছুই হলো না — পরের বার আবার চেষ্টা (mtime -1 থাকে) */
        db_exec("ROLLBACK TO one; RELEASE one");
        if (!fatal) n_err++;
        return;
    }
    if (sqlite3_prepare_v2(db, "UPDATE files SET mtime=?, size=?, seen=1, caps=? WHERE id=?", -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(q, 1, (long)st->st_mtime);
        sqlite3_bind_int64(q, 2, (long)st->st_size);
        sqlite3_bind_int64(q, 3, wc);
        sqlite3_bind_int64(q, 4, fid);
        sqlite3_step(q);
        sqlite3_finalize(q);
    }
    db_exec("RELEASE one");
    n_new++;
}

/* ফোল্ডার ঘোরা — প্রথমে গোনা (count=1), তারপর তোলা */
static void walk(const char *dir, int depth, int count)
{
    DIR *d;
    struct dirent *e;
    if (depth > MAX_DEPTH || fatal || n_total >= MAX_FILES) return;
    d = opendir(dir);
    if (!d) return;
    while ((e = readdir(d)) && !fatal) {
        char p[1024];
        struct stat st;
        int isdir;
        if (e->d_name[0] == '.') continue;                        /* লুকানো, . আর .. */
        if (strlen(dir) + strlen(e->d_name) + 2 > sizeof(p)) continue;
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        if (lstat(p, &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue;                         /* symlink-এর পেছনে যায় না */
        if (st.st_dev != home_dev) continue;                       /* অন্য ডিস্ক (mount) নয় */
        if (excluded(p)) continue;
        isdir = S_ISDIR(st.st_mode);
        if (!isdir && !S_ISREG(st.st_mode)) continue;
        if (count) {
            if (n_total >= MAX_FILES) break;
            n_total++;
        } else {
            if (n_done >= MAX_FILES) break;
            index_one(p, e->d_name, &st, isdir);
            n_done++;
            {                                                      /* মাঝে মাঝে জমা (খোঁজা যেন আটকে না থাকে) */
                static time_t last;
                time_t now = time(NULL);
                if (n_done % 20 == 0 || now - last >= 2) {
                    db_exec("COMMIT; BEGIN");
                    progress();
                    last = now;
                    if (!quiet && isatty(1)) { printf("\r  %ld of %ld", n_done, n_total); fflush(stdout); }
                }
            }
        }
        if (isdir) walk(p, depth + 1, count);
    }
    closedir(d);
}

static int lock_take(void)
{
    int fd, tries;
    for (tries = 0; tries < 2; tries++) {
        fd = open(lockpath, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd >= 0) {
            char b[32];
            int n = snprintf(b, sizeof(b), "%d\n", (int)getpid());
            if (write(fd, b, (size_t)n) < 0) { /* কিছু নয় */ }
            close(fd);
            return 0;
        }
        {
            FILE *f = fopen(lockpath, "r");
            int pid = 0;
            if (f) { if (fscanf(f, "%d", &pid) != 1) pid = 0; fclose(f); }
            if (pid > 0 && kill(pid, 0) == 0) return -1;           /* সত্যিই চলছে */
            unlink(lockpath);                                      /* পুরোনো (বন্ধ হয়ে যাওয়া) */
        }
    }
    return -1;
}

static int index_running(long *done, long *total)
{
    FILE *f = fopen(lockpath, "r");
    int pid = 0;
    if (!f) return 0;
    if (fscanf(f, "%d", &pid) != 1) pid = 0;
    fclose(f);
    if (pid <= 0 || kill(pid, 0) != 0) return 0;
    *done = *total = 0;
    f = fopen(progpath, "r");
    if (f) { if (fscanf(f, "%ld %ld", done, total) != 2) *done = *total = 0; fclose(f); }
    return 1;
}

static int cmd_index(const char *arg)
{
    char root[1024], rp[1024];
    struct stat st;
    time_t t0 = time(NULL);
    sqlite3_stmt *q;
    long removed = 0;

    if (stat(home, &st) != 0) { err_out("other", "no home folder"); return 1; }
    home_dev = st.st_dev;
    snprintf(root, sizeof(root), "%s", arg && *arg ? arg : home);
    if (!realpath(root, rp)) { err_out("other", "no such folder"); return 1; }
    if (!in_home(rp)) { err_out("other", "only folders inside your home folder can be searched"); return 1; }
    if (stat(rp, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_dev != home_dev) { err_out("other", "not a folder on the home disk"); return 1; }
    read_conf();
    if (excluded(rp)) { err_out("other", "that folder is excluded (rozsearch include DIR)"); return 1; }
    if (lock_take() < 0) { info_out("the index is already being updated"); return 0; }
    setenv("ROZAI_NO_PRELOAD", "1", 1);
    if (db_open(1) != 0) { unlink(lockpath); return 1; }

    walk(rp, 0, 1);
    progress();
    if (!quiet) printf("indexing %ld files and folders in %s ...\n", n_total, rp);
    db_exec("BEGIN");
    {
        size_t l = strlen(rp);
        if (sqlite3_prepare_v2(db, "UPDATE files SET seen=0 WHERE path=?1 OR substr(path,1,?2)=?1||'/'", -1, &q, NULL) == SQLITE_OK) {
            sqlite3_bind_text(q, 1, rp, -1, SQLITE_STATIC);
            sqlite3_bind_int64(q, 2, (long)l + 1);
            sqlite3_step(q);
            sqlite3_finalize(q);
        }
    }
    walk(rp, 0, 0);
    if (!fatal) {                                     /* আর নেই এমন ফাইল বাদ (শুধু এই ফোল্ডারের ভেতরে) */
        size_t l = strlen(rp);
        if (sqlite3_prepare_v2(db, "SELECT id FROM files WHERE seen=0 AND (path=?1 OR substr(path,1,?2)=?1||'/')", -1, &q, NULL) == SQLITE_OK) {
            sqlite3_stmt *d;
            sqlite3_bind_text(q, 1, rp, -1, SQLITE_STATIC);
            sqlite3_bind_int64(q, 2, (long)l + 1);
            if (sqlite3_prepare_v2(db, "DELETE FROM files WHERE id=?", -1, &d, NULL) == SQLITE_OK) {
                while (sqlite3_step(q) == SQLITE_ROW) {
                    long fid = sqlite3_column_int64(q, 0);
                    drop_file_rows(fid);
                    sqlite3_bind_int64(d, 1, fid);
                    sqlite3_step(d);
                    sqlite3_reset(d);
                    removed++;
                }
                sqlite3_finalize(d);
            }
            sqlite3_finalize(q);
        }
        if (!strcmp(rp, home)) meta_set("last", (long)time(NULL));   /* পুরো home হলেই "হালনাগাদ" */
    }
    db_exec("COMMIT");
    sqlite3_close(db);
    unlink(progpath);
    unlink(lockpath);
    if (fatal) {
        err_out(ai_code(last_err), last_err);
        return 2;
    }
    if (!quiet && isatty(1)) printf("\n");
    if (!quiet) printf("done in %ld s: %ld new or changed, %ld removed, %ld could not be read\n",
                       (long)(time(NULL) - t0), n_new, removed, n_err);
    return 0;
}

/* পেছনে "rozsearch index -q" (একটাই চলে — lock) */
static void spawn_index(void)
{
    pid_t p = fork();
    if (p < 0) return;
    if (p == 0) {
        pid_t q;
        setsid();
        q = fork();
        if (q == 0) {
            int fd;
            for (fd = 3; fd < 256; fd++) close(fd);
            fd = open("/dev/null", O_RDWR);
            if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd); }
            execl("/usr/bin/rozsearch", "rozsearch", "index", "-q", (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    waitpid(p, NULL, 0);
}

/* ---------- খোঁজা ---------- */

struct hit { long fid; float score; char snip[160]; };

static void one_line(const char *in, char *out, size_t size)
{
    size_t i = 0, o = 0;
    int sp = 0;
    while (in[i] && o + 1 < size) {
        unsigned char c = (unsigned char)in[i++];
        if (c == '\n' || c == '\t' || c == '\r' || c == ' ') { if (!sp && o) { out[o++] = ' '; sp = 1; } continue; }
        sp = 0;
        out[o++] = (char)c;
    }
    while (o > 0 && ((unsigned char)out[o - 1] & 0xC0) == 0x80) o--;           /* কাটা অক্ষর বাদ */
    if (o > 0 && (unsigned char)out[o - 1] >= 0xC0) o--;
    while (o > 0 && out[o - 1] == ' ') o--;
    out[o] = '\0';
}

static int cmd_search(const char *query, int nmax)
{
    char qdoc[2200];
    int dim, i, nh = 0, k, rc, running;
    long last, d0, t0;
    sqlite3_stmt *st, *cq, *fq;
    struct hit *h;
    struct stat hs;

    if (!query[0]) { err_out("other", "nothing to search for"); return 1; }
    if (stat(home, &hs) == 0) home_dev = hs.st_dev;
    setenv("ROZAI_NO_PRELOAD", "1", 1);
    running = index_running(&d0, &t0);
    rc = db_open(0);
    if (rc < 0) return 1;
    if (rc == 1 || !meta_get("dim")) {                             /* প্রথমবার */
        if (rc == 0) sqlite3_close(db);
        if (!running) {
            /* আগে দেখা: ইঞ্জিন আর খোঁজার মডেল আছে কিনা (নইলে পেছনে চালিয়ে লাভ নেই) */
            if (rozai_embed_ex("title: test | text: test", ROZAI_EMBED_SEARCH, vbuf, MAX_DIM) < 0) {
                err_out(ai_code(rozai_error()), rozai_error());
                return 2;
            }
            spawn_index();
        }
        if (running && t0) {
            char m[160];
            snprintf(m, sizeof(m), "building the search index for the first time (%ld of %ld) - try again soon", d0, t0);
            info_out(m);
        } else info_out("building the search index for the first time - try again in a few minutes");
        return 0;
    }
    last = meta_get("last");
    if (!running && (last == 0 || time(NULL) - last > STALE_SEC)) spawn_index();   /* পুরোনো হলে পেছনে হালনাগাদ */

    snprintf(qdoc, sizeof(qdoc), "task: search result | query: %s", query);
    dim = rozai_embed_ex(qdoc, ROZAI_EMBED_SEARCH, vbuf, MAX_DIM);
    if (dim < 0) { err_out(ai_code(rozai_error()), rozai_error()); sqlite3_close(db); return 2; }
    if (dim != meta_get("dim")) {
        err_out("other", "the search model changed - the index is being built again");
        sqlite3_close(db);
        if (!running) spawn_index();
        return 2;
    }
    h = calloc((size_t)nmax * 4 + 8, sizeof(*h));
    if (!h) { sqlite3_close(db); return 1; }
    if (sqlite3_prepare_v2(db, "SELECT rowid, distance FROM vecs WHERE embedding MATCH ? AND k = ?", -1, &st, NULL) != SQLITE_OK ||
        sqlite3_prepare_v2(db, "SELECT file, text FROM chunks WHERE id=?", -1, &cq, NULL) != SQLITE_OK ||
        sqlite3_prepare_v2(db, "SELECT path FROM files WHERE id=? AND mtime>=0", -1, &fq, NULL) != SQLITE_OK) {
        err_out("other", sqlite3_errmsg(db));
        free(h);
        sqlite3_close(db);
        return 1;
    }
    sqlite3_bind_blob(st, 1, vbuf, dim * (int)sizeof(float), SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 2, 200);
    while (sqlite3_step(st) == SQLITE_ROW && nh < nmax * 4) {
        long cid = sqlite3_column_int64(st, 0), fid;
        float sim = 1.0f - (float)sqlite3_column_double(st, 1);
        const unsigned char *txt;
        sqlite3_bind_int64(cq, 1, cid);
        if (sqlite3_step(cq) != SQLITE_ROW) { sqlite3_reset(cq); continue; }
        fid = sqlite3_column_int64(cq, 0);
        txt = sqlite3_column_text(cq, 1);
        for (k = 0; k < nh && h[k].fid != fid; k++) {}
        if (k == nh) {                                                  /* ফাইলের সেরা টুকরোটাই (ক্রমে আগে আসে) */
            h[nh].fid = fid;
            h[nh].score = sim;
            one_line(txt ? (const char *)txt : "", h[nh].snip, sizeof(h[nh].snip));
            nh++;
        }
        sqlite3_reset(cq);
    }
    sqlite3_finalize(st);
    sqlite3_finalize(cq);
    /* নাম মিলেছে (টুকরো খালি) — ফাইলের প্রথম লেখার টুকরোটা দেখানো */
    if (sqlite3_prepare_v2(db, "SELECT text FROM chunks WHERE file=? AND text<>'' ORDER BY id LIMIT 1", -1, &cq, NULL) == SQLITE_OK) {
        for (i = 0; i < nh; i++) {
            if (h[i].snip[0]) continue;
            sqlite3_bind_int64(cq, 1, h[i].fid);
            if (sqlite3_step(cq) == SQLITE_ROW) one_line((const char *)sqlite3_column_text(cq, 0), h[i].snip, sizeof(h[i].snip));
            sqlite3_reset(cq);
        }
        sqlite3_finalize(cq);
    }

    {                                                   /* নামে খোঁজার কথা থাকলে একটু ওপরে */
        for (i = 0; i < nh; i++) {
            sqlite3_bind_int64(fq, 1, h[i].fid);
            if (sqlite3_step(fq) == SQLITE_ROW) {
                const char *p = (const char *)sqlite3_column_text(fq, 0), *b = p ? strrchr(p, '/') : NULL;
                if (b && strcasestr(b + 1, query)) h[i].score += 0.15f;
            } else h[i].score = -1;                                     /* মুছে যাওয়া/অর্ধেক */
            sqlite3_reset(fq);
        }
        for (i = 1; i < nh; i++) {                                      /* ক্রম (insertion) */
            struct hit x = h[i];
            for (k = i - 1; k >= 0 && h[k].score < x.score; k--) h[k + 1] = h[k];
            h[k + 1] = x;
        }
    }
    {
        int shown = 0;
        for (i = 0; i < nh && shown < nmax; i++) {
            const char *p;
            int sc;
            if (h[i].score < 0.25f) break;                              /* খুব দূরের — দেখানো নয় */
            sqlite3_bind_int64(fq, 1, h[i].fid);
            if (sqlite3_step(fq) != SQLITE_ROW) { sqlite3_reset(fq); continue; }
            p = (const char *)sqlite3_column_text(fq, 0);
            sc = (int)(h[i].score * 100 + 0.5f);
            if (sc > 100) sc = 100;
            if (p && access(p, F_OK) == 0) {
                if (plain) printf("R\t%d\t%s\t%s\n", sc, p, h[i].snip);
                else {
                    printf("%3d%%  %s\n", sc, p);
                    if (h[i].snip[0]) printf("      %.100s\n", h[i].snip);
                }
                shown++;
            }
            sqlite3_reset(fq);
        }
        if (!shown) info_out("nothing found by meaning");
        if (running && t0 && !plain && !quiet) printf("(the index is being updated: %ld of %ld)\n", d0, t0);
    }
    sqlite3_finalize(fq);
    free(h);
    sqlite3_close(db);
    return 0;
}

static int cmd_status(void)
{
    long d0, t0, last;
    int running = index_running(&d0, &t0), i, rc = db_open(0);
    struct stat st;
    read_conf();
    if (rc < 0) return 1;
    if (rc == 1) printf("no search index yet - run: rozsearch index   (needs the search model: rozai pull embeddinggemma)\n");
    else {
        char tb[64] = "never";
        time_t lt;
        last = meta_get("last");
        lt = (time_t)last;
        if (last) strftime(tb, sizeof(tb), "%Y-%m-%d %H:%M", localtime(&lt));
        printf("index:    %s (%ld KB)\n", dbpath, stat(dbpath, &st) == 0 ? (long)(st.st_size / 1024) : 0L);
        printf("files:    %ld files and folders, %ld pieces\n", count_rows("files"), count_rows("chunks"));
        printf("updated:  %s\n", tb);
        sqlite3_close(db);
    }
    if (running) printf("now:      updating (%ld of %ld)\n", d0, t0);
    printf("searched: %s (hidden files, links and other disks are never read)\n", home);
    want_caps("");                                    /* ধাপ ৩৭ঙ */
    printf("pictures: %s\n", have_ocr ? "their text is read (rozocr)" : "by name only - rozpkg install rozocr reads their text");
    printf("PDF:      %s\n", have_ocr ? "text and scanned pages (rozocr)" : have_pdf ? "text pages (rozpdf); scanned pages need rozocr" :
                                     "by name only - rozpkg install rozpdf rozocr");
    for (i = 0; i < nexcl; i++) printf("excluded: %s\n", excl[i]);
    return 0;
}

static int cmd_exclude(const char *dir, int add)
{
    char rp[1024];
    int i;
    read_conf();
    if (!realpath(dir, rp)) snprintf(rp, sizeof(rp), "%s", dir);
    if (rp[0] != '/') { fprintf(stderr, "rozsearch: give a full path\n"); return 1; }
    for (i = 0; i < nexcl; i++) if (!strcmp(excl[i], rp)) break;
    if (add) {
        if (i < nexcl) { printf("already excluded: %s\n", rp); return 0; }
        if (nexcl >= 32) { fprintf(stderr, "rozsearch: too many excluded folders\n"); return 1; }
        snprintf(excl[nexcl++], sizeof(excl[0]), "%s", rp);
    } else {
        if (i == nexcl) { printf("not excluded: %s\n", rp); return 0; }
        for (; i + 1 < nexcl; i++) memcpy(excl[i], excl[i + 1], sizeof(excl[i]));
        nexcl--;
    }
    if (write_conf() < 0) { fprintf(stderr, "rozsearch: cannot write %s\n", confpath); return 1; }
    printf("%s %s - run rozsearch index to update\n", add ? "excluded" : "included again:", rp);
    return 0;
}

static void usage(void)
{
    printf("rozsearch - search your files by meaning (local AI, nothing leaves the computer)\n"
           "  rozsearch \"QUERY\"                 search (same as: rozsearch search QUERY)\n"
           "  rozsearch search [-n N] [--plain] QUERY\n"
           "  rozsearch index [-q] [DIR]        update the index (home, or a folder inside it)\n"
           "  rozsearch status                  what is indexed\n"
           "  rozsearch exclude DIR | include DIR | excluded\n"
           "  rozsearch forget                  delete the index (not your files)\n"
           "Needs the search model once: rozai pull embeddinggemma.  Help: help rozsearch\n");
}

int main(int argc, char **argv)
{
    int i, nmax = 10;
    const char *cmd;
    char q[2000] = "";
    signal(SIGPIPE, SIG_IGN);
    setup_paths();
    if (argc < 2 || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help") || !strcmp(argv[1], "help")) { usage(); return argc < 2; }
    cmd = argv[1];
    if (!strcmp(cmd, "index")) {
        const char *dir = NULL;
        for (i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "-q")) quiet = 1;
            else dir = argv[i];
        }
        return cmd_index(dir);
    }
    if (!strcmp(cmd, "status")) return cmd_status();
    if (!strcmp(cmd, "exclude") && argc == 3) return cmd_exclude(argv[2], 1);
    if (!strcmp(cmd, "include") && argc == 3) return cmd_exclude(argv[2], 0);
    if (!strcmp(cmd, "excluded")) {
        read_conf();
        for (i = 0; i < nexcl; i++) printf("%s\n", excl[i]);
        if (!nexcl) printf("(nothing excluded)\n");
        return 0;
    }
    if (!strcmp(cmd, "forget")) {
        long d0, t0;
        if (index_running(&d0, &t0)) { fprintf(stderr, "rozsearch: the index is being updated - try again later\n"); return 1; }
        if (unlink(dbpath) < 0 && errno != ENOENT) { fprintf(stderr, "rozsearch: cannot delete %s\n", dbpath); return 1; }
        {
            char j[640];
            snprintf(j, sizeof(j), "%s-journal", dbpath);
            unlink(j);
        }
        printf("the search index is deleted (your files are untouched)\n");
        return 0;
    }
    i = !strcmp(cmd, "search") ? 2 : 1;
    for (; i < argc; i++) {
        if (!strcmp(argv[i], "--plain")) { plain = 1; continue; }
        if (!strcmp(argv[i], "-n") && i + 1 < argc) { nmax = atoi(argv[++i]); continue; }
        if (!strcmp(argv[i], "--")) { i++; for (; i < argc; i++) { if (q[0]) strncat(q, " ", sizeof(q) - strlen(q) - 1); strncat(q, argv[i], sizeof(q) - strlen(q) - 1); } break; }
        if (q[0]) strncat(q, " ", sizeof(q) - strlen(q) - 1);
        strncat(q, argv[i], sizeof(q) - strlen(q) - 1);
    }
    if (nmax < 1) nmax = 1;
    if (nmax > 50) nmax = 50;
    return cmd_search(q, nmax);
}
