/* rozOS — rozpkg: ছোট প্যাকেজ ম্যানেজার (ধাপ ১০)
 *
 * প্যাকেজ আসে একটা "repo" থেকে — সাধারণত একটা GitHub রিপোর Releases:
 *   https://github.com/OWNER/REPO/releases/latest/download/
 * সেখানে থাকে index.txt আর প্রতিটি প্যাকেজের .tar (USTAR, অসংকুচিত)।
 *
 * index.txt-এর প্রতি লাইন (ফাঁকা দিয়ে আলাদা; # = মন্তব্য):
 *   name version sha256 size filename description...
 *
 * ফাইল:
 *   /etc/rozpkg.conf                       repo <URL>
 *   /var/cache/rozpkg/index.txt            শেষ `rozpkg update`-এর index
 *   /var/cache/rozpkg/<filename>           ডাউনলোড করা প্যাকেজ (sha256 মিললে আবার ব্যবহার)
 *   /var/lib/rozpkg/installed/<name>.list  প্যাকেজের বসানো ফাইলের তালিকা
 *   /var/lib/rozpkg/installed/<name>.ver   বসানো সংস্করণ
 *
 * প্যাকেজের .tar-এর পথগুলো "/" থেকে আপেক্ষিক (usr/lib/libcjson.a ...)।
 * ধাপ ১৭খ: প্যাকেজ .tar.gz-ও হতে পারে (zlib-এর gzread সংকুচিত আর সাধারণ দুটোই পড়ে),
 * আর খোলার সময় কত MiB হলো তা দেখায়। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include "rozhttp.h"
#include <rozauth.h>            /* ধাপ ৪২দ: ইউজারের হয়ে root সার্ভিস বসায় */
#include "rozsign.h"            /* ধাপ ৩৯খ: index.txt-এর Ed25519 স্বাক্ষর */

/* ধাপ ১৭খ: tar পড়ার উৎস — zlib থাকলে gz* (.tar আর .tar.gz দুটোই), না থাকলে সাধারণ fd */
#ifdef ROZPKG_ZLIB
#include <zlib.h>
typedef gzFile tarin_t;
#define TIN_OPEN(p)       gzopen((p), "rb")
#define TIN_OK(t)         ((t) != NULL)
#define TIN_READ(t, b, n) ((long)gzread((t), (b), (unsigned)(n)))
#define TIN_SKIP(t, n)    gzseek((t), (z_off_t)(n), SEEK_CUR)
#define TIN_CLOSE(t)      gzclose(t)
#else
typedef int tarin_t;
#define TIN_OPEN(p)       open((p), O_RDONLY)
#define TIN_OK(t)         ((t) >= 0)
#define TIN_READ(t, b, n) ((long)read((t), (b), (size_t)(n)))
#define TIN_SKIP(t, n)    lseek((t), (off_t)(n), SEEK_CUR)
#define TIN_CLOSE(t)      close(t)
#endif

#define CONF_FILE   "/etc/rozpkg.conf"
#define CACHE_DIR   "/var/cache/rozpkg"
#define INDEX_FILE  CACHE_DIR "/index.txt"
#define INDEX_SIG   INDEX_FILE ".sig"                /* ধাপ ৪২দ: স্বাক্ষর মিললে তবেই থাকে (--signed দেখে) */
#define DB_DIR      "/var/lib/rozpkg/installed"
#define BUNDLED_FILE "/usr/share/rozos/bundled.txt"  /* ধাপ ৪২ac: সিস্টেমের সাথে আসা প্যাকেজ (GCC, binutils) — help rozpkg */
#define SERIAL_FILE "/var/lib/rozpkg/index-serial"   /* ধাপ ৩৯খ: শেষ মেনে নেওয়া স্বাক্ষরিত index-এর #serial; ধাপ ৪২ap: প্রতি রিপোর এক লাইন */
#define DEFAULT_REPO "https://github.com/OWNER/rozos-packages/releases/latest/download"

struct pkg {
    char name[64];
    char version[32];
    char sha256[65];
    long size;
    char file[128];
    char desc[256];
};

static struct pkg *idx;
static int n_idx;
static char repo[1024];
static const char *root = "/";        /* -r DIR: অন্য কোথাও বসানো (পরীক্ষার জন্য) */

/* ---------- ছোট সহায়ক ---------- */

static void mkdirs(const char *path)
{
    char tmp[1024], *p;
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    mkdir(tmp, 0755);
}

static void join_root(char *out, size_t size, const char *rel)
{
    if (!strcmp(root, "/")) snprintf(out, size, "/%s", rel);
    else snprintf(out, size, "%s/%s", root, rel);
}

static char *trim(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t') s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == '\n' || e[-1] == '\r' || e[-1] == ' ' || e[-1] == '\t')) *--e = '\0';
    return s;
}

static int valid_name(const char *s)
{
    if (!*s) return 0;
    for (; *s; s++) {
        if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_' || *s == '.' || *s == '+'))
            return 0;
    }
    return 1;
}

/* ---------- repo কনফিগ ---------- */

static void load_conf(void)
{
    FILE *f = fopen(CONF_FILE, "r");
    char line[1200];
    snprintf(repo, sizeof(repo), "%s", DEFAULT_REPO);
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *s = trim(line);
        if (!strncmp(s, "repo", 4) && (s[4] == ' ' || s[4] == '\t')) {
            snprintf(repo, sizeof(repo), "%s", trim(s + 4));
        }
    }
    fclose(f);
    while (strlen(repo) > 1 && repo[strlen(repo) - 1] == '/') repo[strlen(repo) - 1] = '\0';
}

/* ধাপ ৩৮জ: GitHub-এর "latest" অন্য রিলিজ হয়ে গেলে (যেমন rozOS-এর os-update) সেখানে index.txt থাকে না —
 * তখন ".../releases/latest/download" বদলে ".../releases/download/packages" (rozos-packages-এর আসল tag) */
#define LATEST_PART "/releases/latest/download"
static int repo_latest_alt(char *out, size_t n)
{
    size_t L = strlen(repo), P = strlen(LATEST_PART);
    if (L < P || strcmp(repo + L - P, LATEST_PART)) return 0;
    snprintf(out, n, "%.*s/releases/download/packages", (int)(L - P), repo);
    return 1;
}

/* ধাপ ১৯ছ: repo একটা ফোল্ডার হলে ("/mnt/usb/packages") ইন্টারনেট ছাড়াই সেখান থেকে —
 * rozhttp_get-এর মতোই out_fd-তে লেখে আর on_data ডাকে */
static int repo_get(const char *url, int out_fd, const struct rozhttp_opts *o, struct rozhttp_result *r)
{
    char buf[8192];
    ssize_t n;
    int fd;
    if (url[0] != '/') return rozhttp_get(url, out_fd, o, r);
    memset(r, 0, sizeof(*r));
    fd = open(url, O_RDONLY);
    if (fd < 0) {
        r->status = 404;
        snprintf(r->error, sizeof(r->error), "%s: %s", url, strerror(errno));
        return -1;
    }
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        if (out_fd >= 0 && write(out_fd, buf, (size_t)n) != n) { n = -1; break; }
        if (o->on_data) o->on_data(o->on_data_ctx, buf, (size_t)n);
        r->bytes += n;
    }
    close(fd);
    if (n < 0) { snprintf(r->error, sizeof(r->error), "read error: %s", strerror(errno)); return -1; }
    r->status = 200;
    return 0;
}

/* "OWNER/REPO" বা "OWNER/REPO@TAG" → GitHub Releases URL; পূর্ণ URL হলে যেমন আছে;
 * ধাপ ১৯ছ: "/" দিয়ে শুরু = rozOS-এর একটা ফোল্ডার (পেন ড্রাইভ ইত্যাদি) */
static int cmd_repo(int argc, char **argv)
{
    char url[1024];
    FILE *f;
    if (argc < 1) {
        printf("%s\n", repo);
        return 0;
    }
    if (!strncmp(argv[0], "http://", 7) || !strncmp(argv[0], "https://", 8) || argv[0][0] == '/') {
        snprintf(url, sizeof(url), "%s", argv[0]);
    } else {
        char tmp[512], *at;
        snprintf(tmp, sizeof(tmp), "%s", argv[0]);
        at = strchr(tmp, '@');
        if (!strchr(tmp, '/')) {
            fprintf(stderr, "rozpkg: repo must be a URL or OWNER/REPO[@TAG]\n");
            return 2;
        }
        if (at) {
            *at = '\0';
            snprintf(url, sizeof(url), "https://github.com/%s/releases/download/%s", tmp, at + 1);
        } else {
            snprintf(url, sizeof(url), "https://github.com/%s/releases/latest/download", tmp);
        }
    }
    while (strlen(url) > 1 && url[strlen(url) - 1] == '/') url[strlen(url) - 1] = '\0';
    f = fopen(CONF_FILE, "w");
    if (!f) {
        fprintf(stderr, "rozpkg: %s: %s\n", CONF_FILE, strerror(errno));
        return 1;
    }
    fprintf(f, "# rozpkg — প্যাকেজের উৎস (rozpkg repo দিয়ে বদলানো হয়েছে)\nrepo %s\n", url);
    fclose(f);
    printf("repo set to %s\nnow run: rozpkg update\n", url);
    return 0;
}

/* ---------- index ---------- */

static int parse_index_line(char *line, struct pkg *p)
{
    char *save = NULL, *t[6];
    int i;
    line = trim(line);
    if (!*line || *line == '#') return 0;
    for (i = 0; i < 5; i++) {
        t[i] = strtok_r(i ? NULL : line, " \t", &save);
        if (!t[i]) return 0;
    }
    t[5] = save ? trim(save) : (char *)"";
    if (!valid_name(t[0]) || strlen(t[2]) != 64 || strchr(t[4], '/')) return 0;
    memset(p, 0, sizeof(*p));
    snprintf(p->name, sizeof(p->name), "%s", t[0]);
    snprintf(p->version, sizeof(p->version), "%s", t[1]);
    snprintf(p->sha256, sizeof(p->sha256), "%s", t[2]);
    p->size = atol(t[3]);
    snprintf(p->file, sizeof(p->file), "%s", t[4]);
    snprintf(p->desc, sizeof(p->desc), "%s", t[5]);
    return 1;
}

static int load_index(int quiet)
{
    FILE *f = fopen(INDEX_FILE, "r");
    char line[1024];
    int cap = 0;
    if (!f) {
        if (!quiet) fprintf(stderr, "rozpkg: no package index yet - run `rozpkg update` first\n");
        return -1;
    }
    while (fgets(line, sizeof(line), f)) {
        struct pkg p;
        if (!parse_index_line(line, &p)) continue;
        if (n_idx == cap) {
            cap = cap ? cap * 2 : 32;
            idx = (struct pkg *)realloc(idx, (size_t)cap * sizeof(*idx));
            if (!idx) { fclose(f); return -1; }
        }
        idx[n_idx++] = p;
    }
    fclose(f);
    return 0;
}

static struct pkg *find_pkg(const char *name)
{
    int i;
    for (i = 0; i < n_idx; i++) {
        if (!strcmp(idx[i].name, name)) return &idx[i];
    }
    return NULL;
}

struct membuf {
    char *p;
    size_t len, cap;
};

static void mem_append(void *ctx, const void *data, size_t len)
{
    struct membuf *m = (struct membuf *)ctx;
    if (m->len + len + 1 > m->cap) {
        size_t nc = (m->len + len + 1) * 2;
        char *np = (char *)realloc(m->p, nc);
        if (!np) return;
        m->p = np;
        m->cap = nc;
    }
    memcpy(m->p + m->len, data, len);
    m->len += len;
    m->p[m->len] = '\0';
}

/* ধাপ ৩৯খ: index-এর "#serial N" (tools/rozos-sign.sh --index বসায়); না থাকলে 0 */
static unsigned long long index_serial(const char *p)
{
    const char *q = p;
    while ((q = strstr(q, "#serial ")) != NULL) {
        if (q == p || q[-1] == '\n') return strtoull(q + 8, NULL, 10);
        q++;
    }
    return 0;
}

/* আগের স্বাক্ষরিত index-এর serial — একই উৎসের হলে (নিজের রিপো = "official", নইলে repo-র URL) */
static unsigned long long saved_serial(const char *key)
{
    char l[1200], k[1100];
    unsigned long long n = 0;
    FILE *f = fopen(SERIAL_FILE, "r");
    if (!f) return 0;
    while (fgets(l, sizeof(l), f))               /* ধাপ ৪২ap: আগে শুধু প্রথম লাইন; পুরোনো এক লাইনের ফাইলও একই গড়ন */
        if (sscanf(l, "%llu %1099s", &n, k) == 2 && !strcmp(k, key)) { fclose(f); return n; }
    fclose(f);
    return 0;
}

/* ধাপ ৪২ap: এই রিপোর লাইন নতুন, বাকি রিপোর লাইন যেমন ছিল (আগে মুছে যেত: অন্য রিপো ঘুরে এলে পুরোনো তালিকা ঢুকতে পারত)।
 * নতুনটা সবার আগে — পুরোনো rozpkg শুধু প্রথম লাইন পড়ে। .new + fsync + rename: মাঝপথে বিদ্যুৎ গেলেও আগেরগুলো থাকে */
static int save_serial(const char *key, unsigned long long ser)
{
    char l[1200], k[1100];
    unsigned long long n;
    FILE *in, *f;
    int bad;
    mkdirs("/var/lib/rozpkg");
    if (!(f = fopen(SERIAL_FILE ".new", "w"))) return -1;
    fprintf(f, "%llu %s\n", ser, key);
    if ((in = fopen(SERIAL_FILE, "r")) != NULL) {
        while (fgets(l, sizeof(l), in))
            if (sscanf(l, "%llu %1099s", &n, k) == 2 && strcmp(k, key)) fprintf(f, "%llu %s\n", n, k);
        bad = ferror(in);
        fclose(in);
    } else bad = errno != ENOENT;
    bad |= fflush(f) != 0 || ferror(f) || fsync(fileno(f)) < 0;
    bad |= fclose(f) != 0;
    if (bad || rename(SERIAL_FILE ".new", SERIAL_FILE) < 0) { unlink(SERIAL_FILE ".new"); return -1; }
    return 0;
}

/* ধাপ ৩৯খ: index.txt.sig নামিয়ে যাচাই। 1 = স্বাক্ষর মিলেছে, 0 = স্বাক্ষর নেই/মেলেনি কিন্তু অন্য রিপো (সতর্কবার্তা দিয়ে চলে),
 * -1 = বাতিল (rozOS-এর নিজের রিপো: স্বাক্ষর বাধ্যতামূলক — ব্যবহারকারীর নিয়ম (ক))।
 * *which = কোন চাবি (0 এখনকার, 1 অতিরিক্ত) */
static char idx_sig[512];                        /* ধাপ ৪২দ: মেলা স্বাক্ষর, INDEX_SIG-এ রাখার জন্য */
static int only_signed;                          /* --signed: রিপো যা-ই হোক, স্বাক্ষর ছাড়া কিছু নয় (Standard user-এর জন্য) */

static int verify_index(const char *index_url, const struct membuf *m, int *which)
{
    char url[1300];
    struct rozhttp_opts o;
    struct rozhttp_result r;
    struct membuf s = { NULL, 0, 0 };
    int official = rozsign_official(repo), got, res;

    snprintf(url, sizeof(url), "%s.sig", index_url);
    memset(&o, 0, sizeof(o));
    o.header_fd = -1;
    o.on_data = mem_append;
    o.on_data_ctx = &s;
    got = repo_get(url, -1, &o, &r) >= 0 && r.status == 200 && s.p;
    res = got ? rozsign_check(m->p, m->len, s.p, s.len, which) : 1;
    idx_sig[0] = 0;
    if (res == 0 && s.len < sizeof(idx_sig)) { memcpy(idx_sig, s.p, s.len); idx_sig[s.len] = 0; }
    free(s.p);
    if (res == 0) return 1;
    if (only_signed && !official) {              /* ধাপ ৪২দ */
        fprintf(stderr, "rozpkg: this repo's package list is not signed by rozOS - only an administrator can use it\n");
        return -1;
    }
    if (official) {
        if (!got && r.status != 404)
            fprintf(stderr, "rozpkg: could not download the signature (index.txt.sig): %s\n", r.error[0] ? r.error : "no answer");
        else if (!got)
            fprintf(stderr, "rozpkg: the package list is not signed (no index.txt.sig) - refusing it\n");
        else if (res == -1)
            fprintf(stderr, "rozpkg: the package list's signature file is damaged - refusing it\n");
        else
            fprintf(stderr, "rozpkg: the package list's signature does not match rozOS's key - refusing it\n"
                            "rozpkg: someone may have changed it, or the repo is being updated right now (try again in a minute)\n");
        if (!rozsign_nkeys()) fprintf(stderr, "rozpkg: this rozOS was built without a signing key\n");
        fprintf(stderr, "rozpkg: keeping the old package list (help rozpkg)\n");
        return -1;
    }
    if (!got) printf("warning: this repo's package list is not signed - install only from repos you trust\n");
    else printf("warning: this repo's package list is not signed with rozOS's key - install only from repos you trust\n");
    return 0;
}

static int cmd_update(void)
{
    char url[1200];
    struct rozhttp_opts o;
    struct rozhttp_result r;
    struct membuf m = { NULL, 0, 0 };
    int fd, count = 0, sig, which = 0;
    unsigned long long ser = 0;
    char *line, *save = NULL, key[1024];

    snprintf(key, sizeof(key), "%s", rozsign_official(repo) ? "official" : repo);   /* ধাপ ৪২ap: নিচে "latest" বদলে অন্য URL হওয়ার আগে */
    if (strstr(repo, "github.com/OWNER/")) {
        fprintf(stderr, "rozpkg: no repo configured yet - set yours first, e.g.\n"
                        "    rozpkg repo YOUR-GITHUB-NAME/rozos-packages\n"
                        "(see `help rozpkg` for how to publish packages)\n");
        return 1;
    }
    snprintf(url, sizeof(url), "%s/index.txt", repo);
    printf("fetching %s\n", url);
    memset(&o, 0, sizeof(o));
    o.header_fd = -1;
    o.on_data = mem_append;
    o.on_data_ctx = &m;
    if (repo_get(url, -1, &o, &r) < 0) {
        char alt[1100];
        if (r.status == 404 && repo_latest_alt(alt, sizeof(alt))) {   /* ধাপ ৩৮জ */
            free(m.p);
            m.p = NULL; m.len = m.cap = 0;
            snprintf(repo, sizeof(repo), "%s", alt);
            snprintf(url, sizeof(url), "%s/index.txt", repo);
            printf("no index in the newest release - fetching %s\n", url);
            if (repo_get(url, -1, &o, &r) >= 0) goto got;
        }
        fprintf(stderr, "rozpkg: update failed: %s\n", r.error);
        if (r.status == 404) fprintf(stderr, "rozpkg: is the repo right? (rozpkg repo - see `help rozpkg`)\n");
        free(m.p);
        return 1;
    }
got:
    if (!m.p) {
        fprintf(stderr, "rozpkg: the index is empty\n");
        return 1;
    }
    /* ধাপ ৩৯খ: স্বাক্ষর আর পুরোনো তালিকা ফেরত পাঠানো (serial) যাচাই — বাতিল হলে আগের index থাকে */
    sig = verify_index(url, &m, &which);
    if (sig < 0) { free(m.p); return 1; }
    if (sig > 0) {
        ser = index_serial(m.p);
        if (ser < saved_serial(key)) {
            fprintf(stderr, "rozpkg: this package list is older than the one you already have - refusing it\n"
                            "rozpkg: (someone may be sending an old list on purpose) keeping yours\n");
            free(m.p);
            return 1;
        }
    }
    mkdirs(CACHE_DIR);
    /* ধাপ ৪১জ: আগে index.txt সরাসরি খালি করে লেখা হতো — মাঝপথে বিদ্যুৎ গেলে তালিকা ভাঙা। এখন .new-তে লিখে
     * fsync, তারপর rename (পুরোনোটা শেষ মুহূর্ত পর্যন্ত অক্ষত) */
    unlink(INDEX_SIG);                           /* ধাপ ৪২দ */
    fd = open(INDEX_FILE ".new", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0 || write(fd, m.p, m.len) != (ssize_t)m.len || fsync(fd) < 0 || close(fd) < 0 ||
        rename(INDEX_FILE ".new", INDEX_FILE) < 0) {
        fprintf(stderr, "rozpkg: cannot write %s: %s\n", INDEX_FILE, strerror(errno));
        if (fd >= 0) close(fd);
        unlink(INDEX_FILE ".new");
        free(m.p);
        return 1;
    }
    if (sig > 0) {   /* ধাপ ৩৯খ */
        FILE *sf;
        if (save_serial(key, ser) < 0) fprintf(stderr, "rozpkg: cannot write %s: %s\n", SERIAL_FILE, strerror(errno));
        sf = fopen(INDEX_SIG, "w");              /* ধাপ ৪২দ */
        if (sf) { fputs(idx_sig, sf); fclose(sf); }
    }
    for (line = strtok_r(m.p, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        struct pkg p;
        count += parse_index_line(line, &p);
    }
    free(m.p);
    printf("%d package%s available%s%s\n", count, count == 1 ? "" : "s", r.tls ? " (verified over TLS)" : "",
           sig > 0 ? (which ? " (signed by rozOS - spare key)" : " (signed by rozOS)") : "");
    return 0;
}

/* ধাপ ৪২দ: রাখা index এখনো স্বাক্ষরের সাথে মেলে? (Administrator স্বাক্ষরহীন রিপোর index নামিয়ে থাকলে মেলে না) */
static int slurp(const char *path, char **b, size_t *n)
{
    struct stat st;
    int fd = open(path, O_RDONLY);
    ssize_t r;
    *b = NULL; *n = 0;
    if (fd < 0) return -1;
    if (fstat(fd, &st) < 0 || st.st_size > 8 * 1024 * 1024 || !(*b = (char *)malloc((size_t)st.st_size + 1))) { close(fd); return -1; }
    while (*n < (size_t)st.st_size && (r = read(fd, *b + *n, (size_t)st.st_size - *n)) > 0) *n += (size_t)r;
    close(fd);
    return 0;
}
static int index_signed(void)
{
    char *a, *b;
    size_t n, m;
    int ok = slurp(INDEX_FILE, &a, &n) == 0;
    if (slurp(INDEX_SIG, &b, &m) < 0) ok = 0;
    if (ok) ok = rozsign_check(a, n, b, m, NULL) == 0;
    free(a);
    free(b);
    return ok;
}
static int need_signed(void)
{
    if (!only_signed || index_signed()) return 0;
    if (cmd_update() == 0 && index_signed()) return 0;
    fprintf(stderr, "rozpkg: no package list signed by rozOS - not installing anything\n");
    return -1;
}

static int is_administrator(void)                /* শুধু পথ বাছতে; আসল যাচাই rozauthd-এ */
{
    gid_t g[32];
    int n = getgroups(32, g);
    while (n > 0) if (g[--n] == 27) return 1;
    return 0;
}

/* ধাপ ৪২ধ: ডেস্কটপে থাকলে অনুমতির জানালায় জিজ্ঞেস করে পুরো ক্ষমতায় নিজেকেই চালানো; জানালা না হলে -1 (আগের কথাটাই ছাপা হয়) */
static int by_window(const char *cmd, int argc, char **argv)
{
    char *av[48];
    const int io[3] = { 0, 1, 2 };
    int i, r, st = 0;
    if (argc > 40 || ra_desk_uid() != (long)geteuid()) return -1;
    av[0] = (char *)(uintptr_t)"/bin/rozpkg";
    av[1] = (char *)(uintptr_t)cmd;
    for (i = 0; i < argc; i++) av[i + 2] = argv[i];
    av[argc + 2] = NULL;
    r = ra_dialog(NULL, av, io, &st);
    if (r == RA_ENO || r == RA_EMUTED || r == RA_EASKING) { fprintf(stderr, "rozpkg: %s\n", ra_strerror(r)); return 1; }
    return r < 0 ? -1 : st;
}

/* ইউজারের হয়ে: update, install, reinstall, upgrade rozauthd করে (সবসময় --signed); বাকি বদল Administrator-এর */
static int ask_service(const char *cmd, int argc, char **argv)
{
    char *av[44], t[24];
    const int io[3] = { 0, 1, 2 };
    int i, r, st = 0;
    if (!strcmp(cmd, "remove") || !strcmp(cmd, "fix-modes") || (!strcmp(cmd, "repo") && argc > 0)) {
        if ((r = by_window(cmd, argc, argv)) >= 0) return r;             /* ধাপ ৪২ধ */
        fprintf(stderr, "rozpkg: only an administrator can do that: runas rozpkg %s%s%s\n", cmd, argc ? " " : "", argc ? argv[0] : "");
        return 1;
    }
    if (strcmp(cmd, "update") && strcmp(cmd, "install") && strcmp(cmd, "reinstall") && strcmp(cmd, "upgrade")) return -1;
    if (!strcmp(cmd, "update") || !strcmp(cmd, "upgrade")) argc = 0;
    else if (argc < 1 || argc > 40) { fprintf(stderr, "usage: rozpkg %s NAME... (up to 40)\n", cmd); return 2; }
    /* ধাপ ৪২ধ: রিপো rozOS-এর নয় (স্বাক্ষর নেই): Administrator জানালায় হ্যাঁ বলে বসাতে পারে; Standard পারে না (rozauthd ROZ_STANDARD দেয়) */
    if (!rozsign_official(repo) && is_administrator() && (r = by_window(cmd, argc, argv)) >= 0) return r;
    snprintf(t, sizeof(t), "pkg-%s", cmd);
    av[0] = t;
    for (i = 0; i < argc; i++) av[i + 1] = argv[i];
    av[argc + 1] = NULL;
    r = ra_task(av, io, &st);
    if (r < 0) fprintf(stderr, "rozpkg: %s\n", r == RA_ETASK ? "bad package name" : ra_strerror(r));
    return r < 0 ? 1 : st;
}

/* ---------- ইনস্টল-ডাটাবেস ---------- */

static int installed_version(const char *name, char *ver, size_t size)
{
    char path[256];
    FILE *f;
    snprintf(path, sizeof(path), DB_DIR "/%s.ver", name);
    f = fopen(path, "r");
    if (!f) return 0;
    if (!fgets(ver, (int)size, f)) ver[0] = '\0';
    fclose(f);
    snprintf(ver, size, "%s", trim(ver));
    return 1;
}

static int cmd_list(int only_installed)
{
    int i, shown = 0;
    if (only_installed) {
        DIR *d = opendir(DB_DIR);
        struct dirent *e;
        if (!d) { printf("no packages installed\n"); return 0; }
        while ((e = readdir(d))) {
            size_t l = strlen(e->d_name);
            char name[128], ver[64];
            if (l < 5 || strcmp(e->d_name + l - 4, ".ver")) continue;
            snprintf(name, sizeof(name), "%.*s", (int)(l - 4), e->d_name);
            installed_version(name, ver, sizeof(ver));
            printf("  %-16s %s\n", name, ver);
            shown++;
        }
        closedir(d);
        if (!shown) printf("no packages installed\n");
        return 0;
    }
    if (load_index(0) < 0) return 1;
    for (i = 0; i < n_idx; i++) {
        char ver[64];
        int inst = installed_version(idx[i].name, ver, sizeof(ver));
        printf("  %-16s %-10s %s %s\n", idx[i].name, idx[i].version,
               !inst ? "   " : !strcmp(ver, idx[i].version) ? "[i]" : "[u]", idx[i].desc);
    }
    printf("%d packages   [i] installed   [u] update available\n", n_idx);
    return 0;
}

static int cmd_search(const char *word)
{
    int i, found = 0;
    if (load_index(0) < 0) return 1;
    for (i = 0; i < n_idx; i++) {
        if (strstr(idx[i].name, word) || strstr(idx[i].desc, word)) {
            printf("  %-16s %-10s %s\n", idx[i].name, idx[i].version, idx[i].desc);
            found++;
        }
    }
    if (!found) printf("nothing matches '%s'\n", word);
    return found ? 0 : 1;
}

static int cmd_info(const char *name)
{
    char ver[64], path[256], line[1024];
    struct pkg *p;
    FILE *f;
    load_index(1);
    p = find_pkg(name);
    if (!p && !installed_version(name, ver, sizeof(ver))) {
        fprintf(stderr, "rozpkg: no package '%s'\n", name);
        return 1;
    }
    printf("name:        %s\n", name);
    if (p) {
        printf("version:     %s\n", p->version);
        printf("description: %s\n", p->desc);
        printf("file:        %s (%ld bytes)\n", p->file, p->size);
        printf("sha256:      %s\n", p->sha256);
    }
    if (installed_version(name, ver, sizeof(ver))) {
        printf("installed:   %s\nfiles:\n", ver);
        snprintf(path, sizeof(path), DB_DIR "/%s.list", name);
        if ((f = fopen(path, "r"))) {
            while (fgets(line, sizeof(line), f)) printf("  /%s", line);
            fclose(f);
        }
    } else {
        printf("installed:   no\n");
    }
    return 0;
}

/* ---------- USTAR খোলা ---------- */

static long octal(const char *s, int n)
{
    long v = 0;
    while (n-- > 0 && (*s == ' ' || *s == '0' || (*s >= '1' && *s <= '7'))) {
        if (*s != ' ') v = v * 8 + (*s - '0');
        s++;
    }
    return v;
}

static int safe_path(const char *p)
{
    const char *s = p;
    if (*p == '/' || !*p) return 0;
    while (*s) {
        if (s[0] == '.' && s[1] == '.' && (s[2] == '/' || s[2] == '\0') && (s == p || s[-1] == '/')) return 0;
        s++;
    }
    return 1;
}

/* ---------- ধাপ ৪১জ: কোন ফাইল কার (সিস্টেম বা অন্য প্যাকেজ) ---------- */

#define SYS_FILES   "/usr/share/rozinstall/files.list"
#define STAGE_SUFFIX ".rozpkg-new"

/* "পথ\0মালিক" স্ট্রিং, পথ অনুযায়ী সাজানো */
struct pathset { char **v; int n, cap; };

static int ps_add(struct pathset *ps, const char *path, const char *owner)
{
    size_t lp = strlen(path), lo = strlen(owner);
    char *e;
    if (ps->n == ps->cap) {
        int nc = ps->cap ? ps->cap * 2 : 1024;
        char **nv = (char **)realloc(ps->v, (size_t)nc * sizeof(char *));
        if (!nv) return -1;
        ps->v = nv;
        ps->cap = nc;
    }
    e = (char *)malloc(lp + lo + 2);
    if (!e) return -1;
    memcpy(e, path, lp + 1);
    memcpy(e + lp + 1, owner, lo + 1);
    ps->v[ps->n++] = e;
    return 0;
}

static int ps_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }
static void ps_sort(struct pathset *ps) { if (ps->n) qsort(ps->v, (size_t)ps->n, sizeof(char *), ps_cmp); }

/* NULL = নেই, নইলে মালিকের নাম */
static const char *ps_find(const struct pathset *ps, const char *path)
{
    int lo = 0, hi = ps->n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2, c = strcmp(path, ps->v[mid]);
        if (!c) return ps->v[mid] + strlen(ps->v[mid]) + 1;
        if (c < 0) hi = mid - 1; else lo = mid + 1;
    }
    return NULL;
}

static void ps_free(struct pathset *ps)
{
    int i;
    for (i = 0; i < ps->n; i++) free(ps->v[i]);
    free(ps->v);
    memset(ps, 0, sizeof(*ps));
}

/* একটা তালিকা-ফাইল (প্রতি লাইনে পথ; '/' দিয়ে শুরু হলে বাদ দিয়ে; শেষে '/' = ফোল্ডার, বাদ) */
static void ps_load_list(struct pathset *ps, const char *file, const char *owner)
{
    char line[1100];
    FILE *f = fopen(file, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *s = trim(line);
        size_t l = strlen(s);
        while (*s == '/') { s++; l--; }
        if (!l || s[l - 1] == '/') continue;
        ps_add(ps, s, owner);
    }
    fclose(f);
}

/* সিস্টেমের files.list আর বাকি সব বসানো প্যাকেজের ফাইল (self বাদে) */
static void load_owners(struct pathset *ps, const char *self)
{
    char p[1200], name[256];
    DIR *d;
    struct dirent *de;
    join_root(p, sizeof(p), SYS_FILES + 1);
    ps_load_list(ps, p, "the rozOS system");
    d = opendir(DB_DIR);                                 /* বাকি rozpkg-এর মতো (DB_DIR সবসময় আসল) */
    while (d && (de = readdir(d)) != NULL) {
        size_t l = strlen(de->d_name);
        if (l < 6 || strcmp(de->d_name + l - 5, ".list") || l - 5 >= sizeof(name)) continue;
        memcpy(name, de->d_name, l - 5);
        name[l - 5] = '\0';
        if (!strcmp(name, self)) continue;
        snprintf(p, sizeof(p), DB_DIR "/%s", de->d_name);
        ps_load_list(ps, p, name);
    }
    if (d) closedir(d);
    ps_sort(ps);
}

/* list_fd-এ প্রতিটি বসানো ফাইল/ডিরেক্টরির আপেক্ষিক পথ।
 * ধাপ ৪১জ: ফাইল আসল নামে নয়, "<পথ>.rozpkg-new" নামে লেখা আর fsync — install_one সব ঠিক হলে তবেই rename করে
 * (আগে পুরোনো প্যাকেজ মুছে সরাসরি লেখা হতো; মাঝপথে থামলে দুটোই যেত)। owners-এ থাকা ফাইল (সিস্টেম বা অন্য
 * প্যাকেজের) force ছাড়া নয়। শেষের শূন্য ব্লক না পেলে (কাটা .tar) ব্যর্থ */
static int extract_tar(const char *tarfile, int list_fd, int *nfiles, const struct pathset *owners, int force)
{
    tarin_t fd = TIN_OPEN(tarfile);
    int out, ended = 0;
    long done = 0, shown = -1;            /* ধাপ ১৭খ: খোলার অগ্রগতি (MiB) */
    unsigned char hdr[512];
    char name[256], dest[1200], *buf;
    long size, left;

    if (!TIN_OK(fd)) return -1;
    buf = (char *)malloc(16384);
    if (!buf) { TIN_CLOSE(fd); return -1; }
    *nfiles = 0;
    for (;;) {
        if (TIN_READ(fd, hdr, 512) != 512) break;
        if (!hdr[0]) { ended = 1; break; }                    /* শেষের ফাঁকা ব্লক */
        if (memcmp(hdr + 257, "ustar", 5)) {
            fprintf(stderr, "rozpkg: %s: not a USTAR archive\n", tarfile);
            goto fail;
        }
        if (hdr[345]) snprintf(name, sizeof(name), "%.155s/%.100s", (char *)hdr + 345, (char *)hdr);
        else snprintf(name, sizeof(name), "%.100s", (char *)hdr);
        size = octal((char *)hdr + 124, 12);
        while (!strncmp(name, "./", 2)) memmove(name, name + 2, strlen(name + 2) + 1);
        if (name[0] && name[strlen(name) - 1] == '/') name[strlen(name) - 1] = '\0';
        if (!name[0]) { TIN_SKIP(fd, (size + 511) / 512 * 512); continue; }
        if (!safe_path(name)) {
            fprintf(stderr, "rozpkg: refusing unsafe path '%s'\n", name);
            goto fail;
        }
        join_root(dest, sizeof(dest), name);
        if (hdr[156] == '5') {
            mkdirs(dest);
            dprintf(list_fd, "%s/\n", name);
            continue;
        }
        if (hdr[156] != '0' && hdr[156] != '\0') {
            fprintf(stderr, "rozpkg: skipping '%s' (unsupported tar entry type '%c')\n", name, hdr[156]);
            TIN_SKIP(fd, (size + 511) / 512 * 512);
            continue;
        }
        {
            const char *who = owners ? ps_find(owners, name) : NULL;   /* ধাপ ৪১জ */
            if (who && !force) {
                fprintf(stderr, "rozpkg: '/%s' belongs to %s - not overwriting it\n"
                                "rozpkg: (`rozpkg reinstall` overwrites anyway)\n", name, who);
                goto fail;
            }
        }
        {
            char dir[1200], *slash;
            snprintf(dir, sizeof(dir), "%s", dest);
            if ((slash = strrchr(dir, '/')) && slash != dir) { *slash = '\0'; mkdirs(dir); }
        }
        if (strlen(dest) + sizeof(STAGE_SUFFIX) > sizeof(dest)) {
            fprintf(stderr, "rozpkg: path too long: %s\n", dest);
            goto fail;
        }
        strcat(dest, STAGE_SUFFIX);                           /* ধাপ ৪১জ: আগে অস্থায়ী নামে */
        out = open(dest, O_WRONLY | O_CREAT | O_TRUNC, (int)(octal((char *)hdr + 100, 8) & 0777) | 0600);
        if (out < 0) {
            fprintf(stderr, "rozpkg: %s: %s\n", dest, strerror(errno));
            goto fail;
        }
        left = size;
        while (left > 0) {
            long want = left > 16384 ? 16384 : left;
            long n = TIN_READ(fd, buf, want);
            if (n <= 0 || write(out, buf, (size_t)n) != n) {
                close(out);
                unlink(dest);
                fprintf(stderr, "rozpkg: %s: short read/write\n", dest);
                goto fail;
            }
            left -= n;
            done += n;
            if (done >> 20 != shown) {     /* প্রতি MiB-এ এক লাইন হালনাগাদ */
                shown = done >> 20;
                printf("\r  unpacking %ld MiB", shown);
                fflush(stdout);
            }
        }
        if (fsync(out) < 0 || close(out) < 0) {               /* ধাপ ৪১জ: ডিস্কে পৌঁছেছে নিশ্চিত */
            fprintf(stderr, "rozpkg: %s: %s\n", dest, strerror(errno));
            unlink(dest);
            goto fail;
        }
        if (size % 512) TIN_SKIP(fd, 512 - size % 512);
        dprintf(list_fd, "%s\n", name);
        (*nfiles)++;
    }
    if (!ended) {                                             /* ধাপ ৪১জ: আগে কাটা .tar-ও "সফল" */
        if (shown >= 0) printf("\n");
        fprintf(stderr, "rozpkg: %s is cut short (no end-of-archive block) - download it again\n", tarfile);
        free(buf);
        TIN_CLOSE(fd);
        return -1;
    }
    if (shown >= 0) printf("\r  unpacked %ld MiB   \n", shown);
    free(buf);
    TIN_CLOSE(fd);
    return 0;
fail:
    if (shown >= 0) printf("\n");
    free(buf);
    TIN_CLOSE(fd);
    return -1;
}

/* ---------- ডাউনলোড + যাচাই ---------- */

static int file_sha256(const char *path, char hex[65], long *size)
{
    struct rozhttp_sha256 s;
    char buf[8192];
    ssize_t n;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    rozhttp_sha256_init(&s);
    *size = 0;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        rozhttp_sha256_update(&s, buf, (size_t)n);
        *size += n;
    }
    close(fd);
    rozhttp_sha256_hex(&s, hex);
    return 0;
}

static void sha_cb(void *ctx, const void *data, size_t len)
{
    rozhttp_sha256_update((struct rozhttp_sha256 *)ctx, data, len);
}

/* ধাপ ২৫ক: ফাইল কপি (বড় বাফারে — ডিস্কে কম কমান্ড) */
static int copy_file(const char *from, const char *to)
{
    char *buf = (char *)malloc(256 * 1024);
    int in, out, ok = 1;
    ssize_t n;
    if (!buf) return -1;
    in = open(from, O_RDONLY);
    out = in >= 0 ? open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1;
    if (in < 0 || out < 0) ok = 0;
    while (ok && (n = read(in, buf, 256 * 1024)) > 0) {
        if (write(out, buf, (size_t)n) != n) ok = 0;
    }
    if (in >= 0) close(in);
    if (out >= 0) close(out);
    free(buf);
    if (!ok) unlink(to);
    return ok ? 0 : -1;
}

/* ধাপ ২৫ক: RAM-এ (/tmp) নামানোর মতো জায়গা আছে কি — প্যাকেজের ৩ গুণ + ৬৪ MiB খালি থাকতে হবে।
 * তাহলে নেটওয়ার্ক পেন ড্রাইভের ধীর লেখার জন্য অপেক্ষা করে না।
 * ধাপ ৩৬ফ: /tmp-এ একটা ফাইল সর্বোচ্চ 256 MiB (tmpfs) — তার বড় প্যাকেজ (whisper-model-turbo)
 * অর্ধেক লেখা হয়ে খুলতে ব্যর্থ হতো; 192 MiB-এর বেশি হলে সরাসরি ডিস্কে। */
#define RAM_PKG_MAX (192L * 1024 * 1024)
static int fits_in_ram(long size)
{
    struct sysinfo si;
    unsigned long free_b;
    if (size <= 0 || size > RAM_PKG_MAX || sysinfo(&si) != 0) return 0;
    free_b = si.freeram * (si.mem_unit ? si.mem_unit : 1);
    return free_b > (unsigned long)size * 3 + 64ul * 1024 * 1024;
}

/* ফেরত: 0 = path-এ (cache) তৈরি, 1 = path-এ /tmp-এর ফাইল (install_one পরে cache-এ কপি করে), -1 = ভুল */
static int fetch_pkg(const struct pkg *p, char *path, size_t size)
{
    char url[1400], hex[65];
    struct rozhttp_sha256 s;
    struct rozhttp_opts o;
    struct rozhttp_result r;
    long have;
    int fd, in_tmp = 0;

    mkdirs(CACHE_DIR);
    snprintf(path, size, CACHE_DIR "/%s", p->file);
    if (file_sha256(path, hex, &have) == 0 && !strcmp(hex, p->sha256)) {
        printf("  using cached %s\n", p->file);
        return 0;
    }
    snprintf(url, sizeof(url), "%s/%s", repo, p->file);
    if (fits_in_ram(p->size)) {                       /* ধাপ ২৫ক */
        snprintf(path, size, "/tmp/rozpkg-%s", p->file);
        in_tmp = 1;
    }
    printf("  downloading %s (%ld KiB)%s\n", p->file, (p->size + 1023) / 1024, in_tmp ? " into RAM" : "");
    unlink(path);                                      /* ধাপ ৪২দ: /tmp-এ অন্যের আগে থেকে রাখা ফাইলে লেখা নয় (পরে বদলে দিতে পারত) */
    fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) {
        fprintf(stderr, "rozpkg: %s: %s\n", path, strerror(errno));
        return -1;
    }
    rozhttp_sha256_init(&s);
    memset(&o, 0, sizeof(o));
    o.header_fd = -1;
    o.progress = 1;
    o.on_data = sha_cb;
    o.on_data_ctx = &s;
    if (repo_get(url, fd, &o, &r) < 0) {
        char alt[1100];
        if (r.status == 404 && repo_latest_alt(alt, sizeof(alt)) &&        /* ধাপ ৩৮জ: "latest" অন্য রিলিজ */
            ftruncate(fd, 0) == 0 && lseek(fd, 0, SEEK_SET) == 0) {
            snprintf(repo, sizeof(repo), "%s", alt);
            snprintf(url, sizeof(url), "%s/%s", repo, p->file);
            rozhttp_sha256_init(&s);
            if (repo_get(url, fd, &o, &r) >= 0) goto fetched;
        }
        close(fd);
        unlink(path);
        fprintf(stderr, "rozpkg: download failed: %s\n", r.error);
        return -1;
    }
fetched:
    close(fd);
    {                                                  /* ধাপ ৩৬ফ: যা এসেছে তা পুরোটা ফাইলে লেখা হলো কি */
        struct stat st;
        long long have_b = stat(path, &st) == 0 ? (long long)st.st_size : -1;
        if (have_b != (long long)r.bytes) {
            unlink(path);
            fprintf(stderr, "rozpkg: %s: could not save the download (%lld of %lld bytes written - disk or RAM full?)\n",
                    p->file, have_b < 0 ? 0LL : have_b, (long long)r.bytes);
            return -1;
        }
    }
    rozhttp_sha256_hex(&s, hex);
    if (strcmp(hex, p->sha256) || (p->size > 0 && r.bytes != p->size)) {
        unlink(path);
        fprintf(stderr, "rozpkg: %s: checksum mismatch - refusing to install\n  expected %s\n  got      %s\n",
                p->file, p->sha256, hex);
        return -1;
    }
    printf("  sha256 ok\n");
    return in_tmp;
}

/* ---------- remove ---------- */

static int remove_pkg(const char *name, int verbose)
{
    char path[256], line[1024], dest[1200], ver[64];
    char **dirs = NULL;
    int ndirs = 0, nfiles = 0, i;
    FILE *f;

    if (!installed_version(name, ver, sizeof(ver))) {
        fprintf(stderr, "rozpkg: '%s' is not installed\n", name);
        return -1;
    }
    snprintf(path, sizeof(path), DB_DIR "/%s.list", name);
    if ((f = fopen(path, "r"))) {
        while (fgets(line, sizeof(line), f)) {
            char *s = trim(line);
            size_t l = strlen(s);
            if (!l || !safe_path(s)) continue;
            if (s[l - 1] == '/') {
                char **nd = (char **)realloc(dirs, (size_t)(ndirs + 1) * sizeof(char *));
                if (nd) { dirs = nd; s[l - 1] = '\0'; dirs[ndirs++] = strdup(s); }
                continue;
            }
            join_root(dest, sizeof(dest), s);
            if (unlink(dest) == 0) nfiles++;
        }
        fclose(f);
    }
    /* ডিরেক্টরি — গভীরগুলো আগে; খালি না হলে (অন্য প্যাকেজের ফাইল) থেকে যায় */
    for (i = ndirs - 1; i >= 0; i--) {
        join_root(dest, sizeof(dest), dirs[i]);
        rmdir(dest);
        free(dirs[i]);
    }
    free(dirs);
    unlink(path);
    snprintf(path, sizeof(path), DB_DIR "/%s.ver", name);
    unlink(path);
    sync();                                      /* ধাপ ২৫খ: পেন ড্রাইভে সাথে সাথে */
    if (verbose) printf("removed %s %s (%d files)\n", name, ver, nfiles);
    return 0;
}

/* ---------- install ---------- */

/* ধাপ ৪১জ: ব্যর্থ হলে — তালিকার সব "<পথ>.rozpkg-new" মোছা আর এবার তৈরি হওয়া খালি ফোল্ডার (পুরোনো প্যাকেজ অক্ষত) */
static void unstage(const char *newlist)
{
    char line[1100], dest[1200];
    char **dirs = NULL;
    int ndirs = 0, i;
    FILE *f = fopen(newlist, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *s = trim(line);
        size_t l = strlen(s);
        if (!l || !safe_path(s)) continue;
        if (s[l - 1] == '/') {
            char **nd = (char **)realloc(dirs, (size_t)(ndirs + 1) * sizeof(char *));
            if (nd) { dirs = nd; s[l - 1] = '\0'; dirs[ndirs++] = strdup(s); }
            continue;
        }
        join_root(dest, sizeof(dest), s);
        if (strlen(dest) + sizeof(STAGE_SUFFIX) <= sizeof(dest)) {
            strcat(dest, STAGE_SUFFIX);
            unlink(dest);
        }
    }
    fclose(f);
    for (i = ndirs - 1; i >= 0; i--) {                   /* খালি হলে তবেই (rmdir) */
        if (dirs[i]) {
            join_root(dest, sizeof(dest), dirs[i]);
            rmdir(dest);
            free(dirs[i]);
        }
    }
    free(dirs);
}

/* ধাপ ৪১জ: সব নতুন ফাইল লেখা শেষ — এবার একে একে rename (প্রতিটা এক ধাপে পুরোনোটার জায়গায়), তারপর শুধু পুরোনো
 * সংস্করণে থাকা ফাইল/ফোল্ডার মোছা, শেষে তালিকা। ফেরত: কয়টা rename ব্যর্থ */
static int commit_pkg(const char *name, const char *newlist)
{
    char line[1100], dest[1200], tmp[1200], oldlist[256];
    struct pathset keep;
    char **dirs = NULL;
    int ndirs = 0, bad = 0, i;
    FILE *f;

    memset(&keep, 0, sizeof(keep));
    ps_load_list(&keep, newlist, name);
    if ((f = fopen(newlist, "r"))) {                     /* নতুন ফোল্ডারও রাখার তালিকায় */
        while (fgets(line, sizeof(line), f)) {
            char *s = trim(line);
            size_t l = strlen(s);
            if (l > 1 && s[l - 1] == '/') { s[l - 1] = '\0'; ps_add(&keep, s, name); }
        }
        fclose(f);
    }
    ps_sort(&keep);
    if ((f = fopen(newlist, "r"))) {
        while (fgets(line, sizeof(line), f)) {
            char *s = trim(line);
            size_t l = strlen(s);
            if (!l || s[l - 1] == '/' || !safe_path(s)) continue;
            join_root(dest, sizeof(dest), s);
            snprintf(tmp, sizeof(tmp), "%s" STAGE_SUFFIX, dest);
            if (rename(tmp, dest) < 0) {
                fprintf(stderr, "rozpkg: %s: %s\n", dest, strerror(errno));
                bad++;
            }
        }
        fclose(f);
    }
    snprintf(oldlist, sizeof(oldlist), DB_DIR "/%s.list", name);
    if ((f = fopen(oldlist, "r"))) {
        while (fgets(line, sizeof(line), f)) {
            char *s = trim(line);
            size_t l = strlen(s);
            if (!l || !safe_path(s)) continue;
            if (s[l - 1] == '/') {
                char **nd;
                s[l - 1] = '\0';
                if (ps_find(&keep, s)) continue;
                nd = (char **)realloc(dirs, (size_t)(ndirs + 1) * sizeof(char *));
                if (nd) { dirs = nd; dirs[ndirs++] = strdup(s); }
                continue;
            }
            if (ps_find(&keep, s)) continue;
            join_root(dest, sizeof(dest), s);
            unlink(dest);
        }
        fclose(f);
    }
    for (i = ndirs - 1; i >= 0; i--) {                   /* গভীরগুলো আগে; খালি না হলে থেকে যায় */
        if (dirs[i]) {
            join_root(dest, sizeof(dest), dirs[i]);
            rmdir(dest);
            free(dirs[i]);
        }
    }
    free(dirs);
    ps_free(&keep);
    if (rename(newlist, oldlist) < 0) bad++;
    return bad;
}

static int install_one(const char *name, int force)
{
    char ver[64], tar[256], path[256], newlist[256];
    struct pkg *p = find_pkg(name);
    struct pathset owners;
    int lfd, nfiles, from_tmp;

    if (!p) {
        fprintf(stderr, "rozpkg: no package '%s' (try `rozpkg search`, or `rozpkg update`)\n", name);
        return -1;
    }
    if (installed_version(name, ver, sizeof(ver))) {
        if (!strcmp(ver, p->version) && !force) {
            printf("%s %s is already installed\n", name, ver);
            return 0;
        }
        printf("replacing %s %s with %s\n", name, ver, p->version);
    }
    printf("installing %s %s\n", p->name, p->version);
    if ((from_tmp = fetch_pkg(p, tar, sizeof(tar))) < 0) return -1;
    /* ধাপ ৪১জ: পুরোনো সংস্করণ আগে মোছা নয় (আগে remove_pkg এখানে) — নতুনটা পুরো লেখা হলে commit_pkg বদলায় */
    mkdirs(DB_DIR);
    memset(&owners, 0, sizeof(owners));
    load_owners(&owners, name);
    snprintf(newlist, sizeof(newlist), DB_DIR "/%s.list.new", name);
    lfd = open(newlist, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (lfd < 0) {
        fprintf(stderr, "rozpkg: %s: %s\n", newlist, strerror(errno));
        ps_free(&owners);
        return -1;
    }
    if (extract_tar(tar, lfd, &nfiles, &owners, force) < 0 || fsync(lfd) < 0) {
        close(lfd);
        ps_free(&owners);
        unstage(newlist);
        unlink(newlist);
        fprintf(stderr, "rozpkg: unpacking %s failed - nothing was changed\n", p->file);
        if (from_tmp) unlink(tar);
        return -1;
    }
    close(lfd);
    ps_free(&owners);
    if (commit_pkg(name, newlist)) {
        fprintf(stderr, "rozpkg: some files of %s could not be put in place\n", p->name);
    }
    /* ধাপ ২৫ক: RAM-এ নামানো হলে একটা কপি cache-এ (পরে reinstall-এ আবার নামাতে হয় না) */
    if (from_tmp) {
        char cached[256];
        snprintf(cached, sizeof(cached), CACHE_DIR "/%s", p->file);
        printf("  keeping a copy in " CACHE_DIR "\n");
        if (copy_file(tar, cached) < 0) fprintf(stderr, "rozpkg: could not keep a copy (%s)\n", strerror(errno));
        unlink(tar);
    }
    snprintf(path, sizeof(path), DB_DIR "/%s.ver.new", name);   /* ধাপ ৪১জ: .new → rename */
    lfd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (lfd >= 0) {
        char fin[256];
        dprintf(lfd, "%s\n", p->version);
        fsync(lfd);
        close(lfd);
        snprintf(fin, sizeof(fin), DB_DIR "/%s.ver", name);
        rename(path, fin);
    }
    sync();                                      /* ধাপ ২৫খ: পেন ড্রাইভে সাথে সাথে */
    printf("installed %s %s (%d files) - see `rozpkg info %s`\n", p->name, p->version, nfiles, p->name);
    return 0;
}

/* ধাপ ৪১ঠ: kernel 40ঝ-এর আগে open()-এর mode উপেক্ষা হতো — তখন বসানো সব প্যাকেজের প্রোগ্রাম 0644 (x বিট নেই)।
 * 0.41.5 থেকে access(X_OK) সত্যিই x বিট দেখে, তাই Files/`which` সেগুলোকে "নেই" ভাবত। বসানো প্যাকেজের তালিকায় থাকা
 * bin-ফোল্ডারের যে ফাইল সত্যিই প্রোগ্রাম (ELF বা "#!") অথচ x বিট নেই, তাতে x বিট বসানো। আর কিছু ছোঁয় না। */
static int prog_dir_path(const char *s)
{
    return !strncmp(s, "usr/bin/", 8) || !strncmp(s, "bin/", 4) || !strncmp(s, "usr/local/bin/", 14) ||
           !strncmp(s, "usr/sbin/", 9) || !strncmp(s, "sbin/", 5) || !strncmp(s, "usr/libexec/", 12);
}

static int looks_runnable(const char *path)
{
    unsigned char m[4];
    int fd = open(path, O_RDONLY), ok = 0;
    if (fd < 0) return 0;
    if (read(fd, m, 4) == 4)
        ok = (m[0] == 0x7F && m[1] == 'E' && m[2] == 'L' && m[3] == 'F') || (m[0] == '#' && m[1] == '!');
    close(fd);
    return ok;
}

/* ধাপ ৪২ae: ইউজার আসার আগে (ধাপ ৪২ড-র আগে) বসানো প্যাকেজের ফাইল বা ফোল্ডার শুধু root-এর হতে পারে (পুরোনো কার্নেল mode মানত না),
 * তখন সাধারণ ইউজারের gcc "cc1: permission denied"। মালিকের r আর x বাকিদেরও দেওয়া — umask 022-এ বসালে যা হতো (0700 → 0755,
 * 0600 → 0644)। শুধু root-এর সাধারণ ফাইল আর ফোল্ডার; w কখনো নয়। ফেরত 1 = বদলেছে */
static int open_for_all(const char *p)
{
    struct stat st;
    mode_t m, want;
    if (lstat(p, &st) != 0 || st.st_uid != 0 || (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode))) return 0;
    m = st.st_mode & 07777;
    want = m | (((m >> 6) & 5) * 011);
    return want != m && chmod(p, want) == 0;
}

static int fix_modes(int verbose)
{
    char line[1100], p[1200], list[1200];
    DIR *d = opendir(DB_DIR);
    struct dirent *de;
    int n = 0, opened = 0;
    while (d && (de = readdir(d)) != NULL) {
        size_t l = strlen(de->d_name);
        FILE *f;
        if (l < 6 || strcmp(de->d_name + l - 5, ".list")) continue;
        snprintf(list, sizeof(list), DB_DIR "/%s", de->d_name);
        if (!(f = fopen(list, "r"))) continue;
        while (fgets(line, sizeof(line), f)) {
            char *s = trim(line);
            struct stat st;
            while (*s == '/') s++;
            l = strlen(s);
            if (l) {                                 /* ধাপ ৪২ae: নিজে আর তার ওপরের ফোল্ডারগুলো */
                char *e;
                join_root(p, sizeof(p), s);
                e = p + strlen(p);
                while (e > p + 1 && e[-1] == '/') *--e = 0;
                for (;;) {
                    opened += open_for_all(p);
                    if (!(e = strrchr(p, '/')) || e == p || (strcmp(root, "/") && (size_t)(e - p) <= strlen(root))) break;
                    *e = 0;
                }
            }
            if (!l || s[l - 1] == '/' || !prog_dir_path(s)) continue;
            join_root(p, sizeof(p), s);
            if (stat(p, &st) != 0 || !S_ISREG(st.st_mode) || (st.st_mode & 0111) || !looks_runnable(p)) continue;
            if (chmod(p, (st.st_mode & 07777) | 0111) == 0) {
                n++;
                if (verbose) printf("  +x /%s\n", s);
            } else if (verbose) {
                fprintf(stderr, "rozpkg: /%s: %s\n", s, strerror(errno));
            }
        }
        fclose(f);
    }
    if (d) closedir(d);
    if (n) printf("rozpkg: %d installed program(s) can be run again (they had been installed without the x bit)\n", n);
    if (opened) printf("rozpkg: %d installed file(s) and folder(s) can be read by every user now (they were root's only)\n", opened);
    else if (verbose) printf("rozpkg: all installed programs already have the x bit\n");
    return n;
}

static int cmd_install(int argc, char **argv, int force)
{
    int i, bad = 0;
    if (argc < 1) {
        fprintf(stderr, "usage: rozpkg install NAME...\n");
        return 2;
    }
    if (need_signed() < 0 || load_index(0) < 0) return 1;
    for (i = 0; i < argc; i++) bad |= install_one(argv[i], force) < 0;
    fix_modes(0);                                /* ধাপ ৪১ঠ: আগে বসানোগুলোর x বিটও */
    return bad;
}

static int cmd_upgrade(void)
{
    int i, n = 0, bad = 0;
    char ver[64];
    if (need_signed() < 0 || load_index(0) < 0) return 1;
    for (i = 0; i < n_idx; i++) {
        if (installed_version(idx[i].name, ver, sizeof(ver)) && strcmp(ver, idx[i].version)) {
            bad |= install_one(idx[i].name, 0) < 0;
            n++;
        }
    }
    if (!n) printf("everything is up to date\n");
    fix_modes(0);                                /* ধাপ ৪১ঠ */
    return bad;
}

/* ধাপ ৪২ac: সিস্টেমের সাথে আসা প্যাকেজ (BUNDLED_FILE, index-এর মতো লাইন — ISO-র boot/bundle/bundled.txt-এর কপি)।
 * ফাইলগুলো rozinstall (ISO থেকে বসানো বা OTA আপডেট) আর disk-update আগেই CACHE_DIR-এ রাখে; তাই এখানে ইন্টারনেট লাগে না।
 * লাইনটা সিস্টেমের ছবির অংশ (ISO-র initrd), তাই আলাদা স্বাক্ষর লাগে না; ফাইল মেলে তার sha256 দিয়ে।
 *   --offline   init, প্রতি চালুতে: শুধু cache-এ sha256 মেলা ফাইল; যা বসানো আছে তাতে হাত নেই, কিছু না থাকলে চুপ
 *   (কিছু না)   হাতে: cache-এ না থাকলে repo থেকে নামায়
 * ফেরত 0 = সব বসানো, 1 = কোনোটা হয়নি, 3 = --offline-এ কোনোটার ফাইল নেই (পরে আবার) */
static int cmd_bundled(int offline)
{
    FILE *f = fopen(BUNDLED_FILE, "r");
    char line[1024], ver[64], path[320], hex[65];
    int i, bad = 0, missing = 0, said = 0;
    long have;
    if (!f) {
        if (!offline) printf("rozpkg: this rozOS has no bundled packages (" BUNDLED_FILE ")\n");
        return 0;
    }
    while (fgets(line, sizeof(line), f)) {
        struct pkg p;
        if (!parse_index_line(line, &p)) continue;
        if (n_idx % 8 == 0) {
            struct pkg *n = (struct pkg *)realloc(idx, (size_t)(n_idx + 8) * sizeof(*idx));
            if (!n) { fclose(f); return 1; }
            idx = n;
        }
        idx[n_idx++] = p;
    }
    fclose(f);
    for (i = 0; i < n_idx; i++) {
        struct pkg *p = &idx[i];
        if (installed_version(p->name, ver, sizeof(ver)) && !strcmp(ver, p->version)) {
            if (!offline) printf("%s %s is installed\n", p->name, ver);
            continue;
        }
        snprintf(path, sizeof(path), CACHE_DIR "/%s", p->file);
        if (offline && (file_sha256(path, hex, &have) != 0 || strcmp(hex, p->sha256))) {
            missing = 1;                             /* লাইভ ISO বা ফাইল ছাড়া বানানো সিস্টেম: চুপচাপ */
            continue;
        }
        if (offline && !said++) {
            printf("rozpkg: installing the compilers that came with rozOS (once, about a minute)...\n");
            fflush(stdout);
        }
        bad |= install_one(p->name, 0) < 0;
    }
    if (said) fix_modes(0);
    else if (offline && access(DB_DIR "/../modes-42ae", F_OK) != 0) {    /* ধাপ ৪২ae: আগে বসানো প্যাকেজ একবার সবার জন্য খোলা */
        int fd;
        fix_modes(0);
        if ((fd = open(DB_DIR "/../modes-42ae", O_WRONLY | O_CREAT, 0644)) >= 0) close(fd);
    }
    return bad ? 1 : missing ? 3 : 0;
}

static void usage(void)
{
    fprintf(stderr,
            "usage: rozpkg [-r ROOT] COMMAND [ARGS]\n"
            "  update              download the package index from the repo (checks its signature)\n"
            "  list                all packages ([i] installed, [u] update available)\n"
            "  search WORD         find packages by name or description\n"
            "  info NAME           details and installed files\n"
            "  install NAME...     download, verify (sha256) and install\n"
            "  reinstall NAME...   install again even if the same version\n"
            "  remove NAME...      delete a package's files\n"
            "  upgrade             install newer versions of installed packages\n"
            "  installed           list installed packages\n"
            "  repo [URL|OWNER/REPO[@TAG]|/FOLDER]   show or set the package source\n"
            "  fix-modes           give installed programs back their x bit (programs\n"
            "                      installed by older rozOS versions had none)\n"
            "  bundled [--offline] install the packages that come with rozOS (GCC,\n"
            "                      binutils) from the copies on this disk\n"
            "see: help rozpkg\n");
}

int main(int argc, char **argv)
{
    const char *cmd;
    int i, bad = 0;

    if (argc > 2 && !strcmp(argv[1], "-r")) {
        root = argv[2];
        argv += 2;
        argc -= 2;
    }
    if (argc < 2 || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help") || !strcmp(argv[1], "help")) {
        usage();
        return argc < 2 ? 2 : 0;
    }
    if (argc > 2 && !strcmp(argv[1], "--signed")) { only_signed = 1; argv++; argc--; }   /* ধাপ ৪২দ */
    if (getenv("ROZ_STANDARD")) only_signed = 1;                /* ধাপ ৪২ধ: Standard user, admin পাসওয়ার্ড দিয়েও স্বাক্ষর ছাড়া নয় */
    load_conf();
    cmd = argv[1];
    argc -= 2;
    argv += 2;
    if (!strcmp(cmd, "bundled") && argc <= 1) {   /* ধাপ ৪২ac */
        if (geteuid() != 0) { fprintf(stderr, "rozpkg: bundled needs full access: runas rozpkg bundled\n"); return 2; }
        if (argc == 1 && strcmp(argv[0], "--offline")) { usage(); return 2; }
        return cmd_bundled(argc == 1);
    }
    if (geteuid() != 0 && !strcmp(root, "/") && (i = ask_service(cmd, argc, argv)) >= 0) return i;   /* ধাপ ৪২দ */
    if (!strcmp(cmd, "update")) return cmd_update();
    if (!strcmp(cmd, "list")) return cmd_list(0);
    if (!strcmp(cmd, "installed")) return cmd_list(1);
    if (!strcmp(cmd, "search") && argc == 1) return cmd_search(argv[0]);
    if (!strcmp(cmd, "info") && argc == 1) return cmd_info(argv[0]);
    if (!strcmp(cmd, "install")) return cmd_install(argc, argv, 0);
    if (!strcmp(cmd, "reinstall")) return cmd_install(argc, argv, 1);
    if (!strcmp(cmd, "upgrade")) return cmd_upgrade();
    if (!strcmp(cmd, "repo")) return cmd_repo(argc, argv);
    if (!strcmp(cmd, "fix-modes")) { fix_modes(1); return 0; }   /* ধাপ ৪১ঠ */
    if (!strcmp(cmd, "remove") && argc >= 1) {
        for (i = 0; i < argc; i++) bad |= remove_pkg(argv[i], 1) < 0;
        return bad;
    }
    usage();
    return 2;
}
