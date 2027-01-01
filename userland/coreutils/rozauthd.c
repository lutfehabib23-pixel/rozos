/* rozOS — rozauthd: অ্যাকাউন্ট, পাসওয়ার্ড আর পুরো ক্ষমতা দেওয়ার একমাত্র root সার্ভিস (ধাপ ৪২ণ)
 *
 * init চালায়। বাকিরা (user, runas, login) /run/rozauthd-এ অনুরোধ পাঠায় (rozauth.h)। কে চাইছে তা কার্নেল
 * বলে (SO_PEERCRED), অনুরোধে লেখা কিছু থেকে নয়। প্রতি সংযোগ আলাদা প্রসেসে — একজনের আটকে থাকা বা ক্র্যাশ অন্যকে ছোঁয় না।
 *
 *   /etc/passwd   নাম, uid, home (সবাই পড়ে)        /etc/group   নিজের গ্রুপ, আর "admin" = Administrator-রা
 *   /etc/shadow   পাসওয়ার্ডের হ্যাশ (0600):  $pbkdf2-sha256$বার$salt$hash;  খালি = পাসওয়ার্ড নেই;  root-এর লাইন = আলাদা admin পাসওয়ার্ড
 *   /var/log/auth.log   কে কখন কী চাইল (0600)
 *
 * ফাইল বদলায় পাশে নতুন লিখে rename করে: মাঝে বিদ্যুৎ গেলে পুরোনোটা বা নতুনটা থাকে, আধা নয়।
 * ধাপ ৪২দ: RA_TASK — ছোট বাঁধা তালিকার কাজ (আপডেট, স্বাক্ষরিত প্যাকেজ, ঘড়ি, CD Eject) যেকোনো অ্যাকাউন্ট পাসওয়ার্ড ছাড়া চাইতে
 * পারে। কমান্ড আর তার পথ এখানেই লেখা; ইউজার শুধু যাচাই করা নাম বা সংখ্যা দেয়।
 *
 * ধাপ ৪২ধ: RA_RUN + RA_F_DIALOG — পাসওয়ার্ড অনুরোধে আসে না; root-এর জানালা /bin/rozconsent জিজ্ঞেস করে (কার্নেল ততক্ষণ বাকি সবার
 * পর্দা, কীবোর্ড, মাউস আলাদা রাখে)। কে চাইছে তা কার্নেলের কাছ থেকে (SO_PEERCRED-এর pid, rozos_proc_exe)।
 *
 * rozauthd --test DIR: সব ফাইল আর socket DIR-এর ভেতরে (systest)
 *
 * ধাপ ৪২ai: rozauthd --setup DIR — সার্ভিস নয়, একবারের কাজ: rozinstall-এর বসানো নতুন সিস্টেমে (DIR = তার "/") প্রথম অ্যাকাউন্ট,
 * লগইন পর্দা আর নিজে নিজে ঢোকা। --setup - : কিছু না লিখে শুধু যাচাই (ডিস্ক মোছার আগে)। তথ্য stdin-এ ৬ লাইনে, কমান্ডে নয়
 * (কমান্ড ps-এ সবাই দেখে): user name, পুরো নাম, পাসওয়ার্ড, admin পাসওয়ার্ড, standard|administrator, auto|ask। ভুল হলে কারণ stdout-এ।
 *
 * ধাপ ৪২ak: rozauthd --live [DIR] — init চালায়, ISO থেকে চলা বা নতুন পেন ড্রাইভে (কার্নেল /etc/rozos-live-এ "new" লেখে): "live",
 * পাসওয়ার্ড ছাড়া Administrator, নিজে নিজে ঢোকে। পাসওয়ার্ড ছাড়া Administrator-এর ক্ষমতা শুধু এরই, শুধু এই চিহ্ন থাকলে; আর তা-ও
 * ডেস্কটপ চললে শুধু অনুমতির জানালায় Yes দিয়ে (কোনো প্রোগ্রাম চুপচাপ নিতে পারে না)। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <time.h>
#include <poll.h>
#include <dirent.h>
#include <grp.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/mman.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/time.h>
#include <rozos.h>
#include <rozlock.h>
#include <rozauth.h>
#include <limits.h>

#define ITER      200000                         /* PBKDF2; হ্যাশের সাথে লেখা, তাই পরে বাড়ানো যায় */
#define UID_FIRST 1000
#define UID_LAST  59999
#define MAX_ACCT  20                             /* libc-র /etc/group লাইন ৫১২ বাইট */
#define FILE_MAX  65536
#define PER_UID   32                             /* এক ইউজারের একসাথে কয়টা সংযোগ (root বাদে) */
#define MAX_CONN  128
#define ADMIN_GID 27

static char base[200];                           /* "" বা --test-এর ফোল্ডার */
static long desk_uid(void);
static int live_add;                             /* ধাপ ৪২ak: do_add: সংরক্ষিত নাম "live", পাসওয়ার্ড ছাড়া Administrator */
static int setup;                                /* ধাপ ৪২ai: --setup; passwd-এ home-এর পথ নতুন সিস্টেমের চোখে */
static struct ra_req rq;
static const char *S[RA_NSTR];
static char **job_argv;
static int job_fd[4] = { -1, -1, -1, -1 }, conn = -1;
static uid_t caller;
static pid_t caller_pid;                         /* ধাপ ৪২ধ */
static int std_caller;                           /* ধাপ ৪২ধ: জানালায় চাওয়া-জন Standard */
static char caller_name[RA_NAME + 1];

/* ভুল পাসওয়ার্ডের হিসাব: কে (uid) কার নামে; সব সন্তান মিলে একটাই (MAP_SHARED) */
#define TRIES 64
struct try_ent { uint32_t used, uid; char name[RA_NAME + 1]; int fails; int64_t next_ms; };
static struct try_ent *tries;
/* ধাপ ৪২ধ: কোন প্রোগ্রাম কতবার পরপর "No" পেল; exe "" = ওই ইউজারের সব মিলে। একসাথে একটাই জানালা (dialog.lock), তাই এতেও ওটাই lock */
#define MUTES 64
struct mute_ent { uint32_t used, uid; char exe[128]; int no; int64_t until, last; };
static struct mute_ent *mutes;

/* ---------- ছোট জিনিস ---------- */
static void path_of(char *out, size_t n, const char *p) { snprintf(out, n, "%s%s", base, p); }

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static void sleep_ms(int64_t ms)
{
    if (ms > 0) usleep((unsigned)(ms * 1000));
}

/* প্রসেস-ভর lock (প্রসেস মরলে নিজে খোলে) */
static int lock_file(const char *p)
{
    char f[300];
    int fd;
    path_of(f, sizeof(f), p);
    fd = open(f, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd >= 0) while (flock(fd, LOCK_EX) < 0 && errno == EINTR) { }
    return fd;
}

static void log_line(const char *what, const char *detail, const char *result)
{
    char f[300], old[310], line[600], t[32];
    struct stat st;
    time_t now = time(NULL);
    int fd, n, i;
    path_of(f, sizeof(f), "/var/log/auth.log");
    if (stat(f, &st) == 0 && st.st_size > 256 * 1024) {      /* আগেরটা একটা রাখা */
        snprintf(old, sizeof(old), "%s.old", f);
        rename(f, old);
    }
    fd = open(f, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) return;
    strftime(t, sizeof(t), "%Y-%m-%d %H:%M:%S", localtime(&now));
    n = snprintf(line, sizeof(line) - 1, "%s %s(%u) %s %.400s: %s", t, caller_name, (unsigned)caller, what, detail, result);
    if (n > (int)sizeof(line) - 2) n = (int)sizeof(line) - 2;
    for (i = 0; i < n; i++) if ((unsigned char)line[i] < 32 || line[i] == 127) line[i] = '?';   /* নকল লাইন ঢোকানো যায় না */
    line[n++] = '\n';
    if (write(fd, line, (size_t)n) < 0) { }
    close(fd);
}

static int reply(int code, const char *text, size_t len, int status)
{
    struct ra_rep r;
    r.magic = RA_MAGIC; r.code = code; r.len = (uint32_t)len; r.status = status;
    if (ra_full_send(conn, &r, sizeof(r)) < 0) return -1;
    return len ? ra_full_send(conn, text, len) : 0;
}

/* ---------- /etc-র ফাইল: ':' দিয়ে ভাগ করা লাইন, প্রথম ঘর নাম ---------- */
static char *load(const char *p)
{
    char f[300], *b = (char *)calloc(1, FILE_MAX);
    int fd;
    size_t n = 0;
    ssize_t r;
    if (!b) return NULL;
    path_of(f, sizeof(f), p);
    fd = open(f, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (errno == ENOENT) return b;           /* নেই = খালি */
        free(b);
        return NULL;
    }
    while ((r = read(fd, b + n, FILE_MAX - 1 - n)) > 0) n += (size_t)r;
    close(fd);
    if (r < 0 || n >= FILE_MAX - 1) { free(b); return NULL; }   /* পড়া গেল না বা বেশি বড়: আধা ফাইল লিখে ফেলা নয় */
    return b;
}

static int store(const char *p, const char *b, mode_t mode)
{
    char f[300], t[310];
    size_t l = strlen(b), k = 0;
    int fd, e = 0;
    path_of(f, sizeof(f), p);
    snprintf(t, sizeof(t), "%s.new", f);
    unlink(t);
    fd = open(t, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return -errno;
    while (k < l) {
        ssize_t r = write(fd, b + k, l - k);
        if (r <= 0) { e = errno ? errno : EIO; break; }
        k += (size_t)r;
    }
    if (!e && (fchmod(fd, mode) < 0 || fsync(fd) < 0)) e = errno;
    if (close(fd) < 0 && !e) e = errno;
    if (!e && rename(t, f) < 0) e = errno;
    if (e) unlink(t);
    return -e;
}

/* p-র পরের লাইন out-এ; ফেরত পরের জায়গা বা NULL */
static const char *next_line(const char *p, char *out, size_t n)
{
    const char *e;
    size_t l;
    if (!*p) return NULL;
    e = strchr(p, '\n');
    l = e ? (size_t)(e - p) : strlen(p);
    snprintf(out, n, "%.*s", (int)(l < n ? l : n - 1), p);
    return e ? e + 1 : p + l;
}
static int is_line(const char *line, const char *name)
{
    size_t l = strlen(name);
    return !strncmp(line, name, l) && line[l] == ':';
}
static void col(const char *line, int k, char *out, size_t n)
{
    size_t l;
    while (k-- > 0) {
        line = strchr(line, ':');
        if (!line) { if (n) out[0] = 0; return; }
        line++;
    }
    l = strcspn(line, ":\r\n");
    snprintf(out, n, "%.*s", (int)l, line);
}
static int find_line(const char *file, const char *name, char *out, size_t n)
{
    char *b = load(file);
    const char *p = b;
    int ok = 0;
    if (!b) return 0;
    while (!ok && (p = next_line(p, out, n))) ok = is_line(out, name);
    ra_wipe(b, FILE_MAX);
    free(b);
    return ok;
}

/* name-এর লাইন বদলানো (line), মোছা (line = NULL) বা শেষে যোগ */
static int set_line(const char *file, const char *name, const char *line, mode_t mode)
{
    char *b = load(file), *o;
    const char *p, *q;
    char l[1024];
    size_t k = 0;
    int r, done = 0;
    if (!b) return -EIO;
    if (!(o = (char *)calloc(1, FILE_MAX + 2048))) { free(b); return -ENOMEM; }
    for (p = b; *p; p = q) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) + 1 : strlen(p);
        q = p + n;
        if (is_line(p, name)) {
            if (line && !done) k += (size_t)sprintf(o + k, "%s\n", line);
            done = 1;
            continue;
        }
        memcpy(o + k, p, n);
        k += n;
        if (!e) o[k++] = '\n';
    }
    if (line && !done) {
        snprintf(l, sizeof(l), "%s\n", line);
        strcpy(o + k, l);
    }
    r = store(file, o, mode);
    ra_wipe(b, FILE_MAX);
    ra_wipe(o, FILE_MAX + 2048);
    free(b);
    free(o);
    return r;
}

/* ---------- অ্যাকাউন্ট ---------- */
struct acct { char name[RA_NAME + 1], full[124], home[160], shell[64]; uid_t uid; gid_t gid; };

static int parse_acct(const char *line, struct acct *a)
{
    char n[64];
    memset(a, 0, sizeof(*a));
    col(line, 0, n, sizeof(n));
    if (!n[0] || n[0] == '#' || strlen(n) > RA_NAME) return 0;
    strcpy(a->name, n);
    col(line, 2, n, sizeof(n)); a->uid = (uid_t)strtoul(n, NULL, 10);
    if (!n[0]) return 0;
    col(line, 3, n, sizeof(n)); a->gid = (gid_t)strtoul(n, NULL, 10);
    col(line, 4, a->full, sizeof(a->full));
    col(line, 5, a->home, sizeof(a->home));
    col(line, 6, a->shell, sizeof(a->shell));
    return 1;
}
/* মানুষের অ্যাকাউন্ট (root বা সার্ভিসের নয়) */
static int human(const struct acct *a) { return a->uid >= UID_FIRST && a->uid <= UID_LAST; }

static int get_acct(const char *name, struct acct *a)
{
    char l[1024];
    return name[0] && find_line("/etc/passwd", name, l, sizeof(l)) && parse_acct(l, a) && human(a);
}

static int is_admin(const char *name)
{
    char l[1024], m[600], *t;
    if (!find_line("/etc/group", RA_ADMIN, l, sizeof(l))) return 0;
    col(l, 3, m, sizeof(m));
    for (t = strtok(m, ","); t; t = strtok(NULL, ",")) if (!strcmp(t, name)) return 1;
    return 0;
}
static int set_admin(const char *name, int on)
{
    char l[1024], m[600] = "", o[700], *t;
    size_t k;
    if (find_line("/etc/group", RA_ADMIN, l, sizeof(l))) col(l, 3, m, sizeof(m));
    k = (size_t)snprintf(o, sizeof(o), "%s:x:%d:", RA_ADMIN, ADMIN_GID);
    for (t = strtok(m, ","); t; t = strtok(NULL, ","))
        if (strcmp(t, name)) k += (size_t)snprintf(o + k, sizeof(o) - k, "%s%s", o[k - 1] == ':' ? "" : ",", t);
    if (on) snprintf(o + k, sizeof(o) - k, "%s%s", o[k - 1] == ':' ? "" : ",", name);
    return set_line("/etc/group", RA_ADMIN, o, 0644);
}

/* হ্যাশ out-এ: 1 = পাসওয়ার্ড আছে, 0 = নেই (খালি), -1 = ঢোকা যাবে না (লাইন নেই, বা "!") */
static int get_hash(const char *name, char *out, size_t n)
{
    char l[1024];
    int r;
    out[0] = 0;
    if (!find_line("/etc/shadow", name, l, sizeof(l))) return -1;
    col(l, 1, out, n);
    r = !out[0] ? 0 : out[0] == '$' ? 1 : -1;
    ra_wipe(l, sizeof(l));
    return r;
}
static int has_pw(const char *name)
{
    char h[200];
    int r = get_hash(name, h, sizeof(h));
    ra_wipe(h, sizeof(h));
    return r;
}
#define LIVE "live"
#define LIVE_MARK "/etc/rozos-live"              /* kernel/main.c, runas.c-এও */
static int is_live(const char *name)             /* ধাপ ৪২ak: ISO-র পাসওয়ার্ড ছাড়া Administrator */
{
    char p[300];
    path_of(p, sizeof(p), LIVE_MARK);
    return !strcmp(name, LIVE) && access(p, F_OK) == 0 && is_admin(name) && has_pw(name) == 0;
}
static int have_admin_pw(void) { return has_pw("root") == 1; }

static int count(int admins)                     /* কয়টা অ্যাকাউন্ট, বা কয়জন Administrator */
{
    char *b = load("/etc/passwd"), l[1024];
    const char *p = b;
    struct acct a;
    int n = 0;
    if (!b) return MAX_ACCT;
    while ((p = next_line(p, l, sizeof(l)))) if (parse_acct(l, &a) && human(&a) && (!admins || is_admin(a.name))) n++;
    free(b);
    return n;
}

/* ---------- পাসওয়ার্ড ---------- */
static void hex(const uint8_t *b, int n, char *o) { int i; for (i = 0; i < n; i++) sprintf(o + 2 * i, "%02x", b[i]); }
static int unhex(const char *s, uint8_t *b, int n)
{
    int i;
    unsigned v;
    for (i = 0; i < n; i++) {
        char t[3];
        if (!s[2 * i] || !s[2 * i + 1]) return -1;
        t[0] = s[2 * i]; t[1] = s[2 * i + 1]; t[2] = 0;
        if (sscanf(t, "%2x", &v) != 1) return -1;
        b[i] = (uint8_t)v;
    }
    return s[2 * n] ? -1 : 0;
}

static int pw_ok(const char *p) { return strlen(p) <= RA_PW && !strpbrk(p, "\r\n"); }

/* shadow-এ বসানো; pw খালি = পাসওয়ার্ড ছাড়া, NULL = ঢোকা যাবে না */
static int set_pw(const char *name, const char *pw)
{
    uint8_t salt[16], key[32];
    char sh[33], kh[65], line[300];
    int r;
    if (pw && !pw_ok(pw)) return RA_EPW;
    if (!pw || !pw[0]) {
        snprintf(line, sizeof(line), "%s:%s:%ld:0:99999:7:::", name, pw ? "" : "!", (long)(time(NULL) / 86400));
        return set_line("/etc/shadow", name, line, 0600);
    }
    if (getrandom(salt, sizeof(salt), 0) != (ssize_t)sizeof(salt)) return -EIO;
    if (rozlock_pbkdf2(pw, salt, ITER, key) < 0) return RA_ENOCRYPTO;
    hex(salt, 16, sh);
    hex(key, 32, kh);
    snprintf(line, sizeof(line), "%s:$pbkdf2-sha256$%d$%s$%s:%ld:0:99999:7:::", name, ITER, sh, kh, (long)(time(NULL) / 86400));
    r = set_line("/etc/shadow", name, line, 0600);
    ra_wipe(key, sizeof(key));
    ra_wipe(line, sizeof(line));
    return r;
}

static int hash_match(const char *h, const char *pw)
{
    uint8_t salt[16], want[32], got[32];
    char sh[40], kh[72];
    unsigned iter = 0;
    int i, d = 0;
    if (sscanf(h, "$pbkdf2-sha256$%u$%39[0-9a-f]$%71[0-9a-f]", &iter, sh, kh) != 3 || !iter || iter > 20000000 ||
        unhex(sh, salt, 16) < 0 || unhex(kh, want, 32) < 0) return 0;
    if (rozlock_pbkdf2(pw, salt, iter, got) < 0) return 0;
    for (i = 0; i < 32; i++) d |= got[i] ^ want[i];          /* সবসময় ৩২টাই দেখা */
    ra_wipe(got, sizeof(got));
    ra_wipe(want, sizeof(want));
    return d == 0;
}

static int64_t delay_for(int fails)              /* 1 1 1 2 4 8 16 30 30 ... সেকেন্ড */
{
    if (fails <= 3) return 1000;
    return fails >= 8 ? 30000 : 1000LL << (fails - 3);
}

/* এই চাওয়া-জনের জন্য নামটার ঘর; ভরা থাকলে সবচেয়ে পুরোনোটা */
static struct try_ent *try_of(const char *name)
{
    int i, k = 0;
    for (i = 0; i < TRIES; i++) if (tries[i].used && tries[i].uid == caller && !strcmp(tries[i].name, name)) return &tries[i];
    for (i = 0; i < TRIES; i++) {
        if (!tries[i].used) { k = i; break; }
        if (tries[i].next_ms < tries[k].next_ms) k = i;
    }
    memset(&tries[k], 0, sizeof(tries[k]));
    tries[k].used = 1;
    tries[k].uid = caller;
    strcpy(tries[k].name, name);
    return &tries[k];
}

/* পাসওয়ার্ড যাচাই। shadow_name = shadow-এর লাইন। আগে "ভুল" ধরে নিয়ে পরের চেষ্টার সময় লেখা হয়, ঠিক হলে মোছা — তাই একসাথে
 * অনেক সংযোগ খুলেও দ্রুত আন্দাজ করা যায় না। নাম না থাকলেও একই সময় লাগে, একই উত্তর */
static int check_pw(const char *shadow_name, const char *pw)
{
    static const char dummy[] = "$pbkdf2-sha256$200000$00000000000000000000000000000000$"
                                "0000000000000000000000000000000000000000000000000000000000000000";
    char h[200];
    const char *key;
    struct try_ent *t;
    int64_t wait, mine;
    int k = get_hash(shadow_name, h, sizeof(h)), ok, lk;
    if (k == 0) return pw[0] ? RA_EWRONG : 0;
    key = k == 1 ? shadow_name : "?";
    for (;;) {
        lk = lock_file("/var/lib/rozauth/tries.lock");
        if (lk < 0) return -EIO;
        t = try_of(key);
        wait = t->next_ms - now_ms();
        if (wait <= 0) break;
        close(lk);
        sleep_ms(wait > 1000 ? 1000 : wait);
    }
    t->fails++;
    t->next_ms = mine = now_ms() + delay_for(t->fails);
    close(lk);
    ok = hash_match(k == 1 ? h : dummy, pw) && k == 1;
    ra_wipe(h, sizeof(h));
    if (!ok) {
        sleep_ms(mine - now_ms());
        return RA_EWRONG;
    }
    if ((lk = lock_file("/var/lib/rozauth/tries.lock")) >= 0) {
        t = try_of(key);
        t->fails = 0;
        t->next_ms = 0;
        close(lk);
    }
    return 0;
}

/* পুরো ক্ষমতার অনুমতি: root এমনিতেই; বাকিরা একজন Administrator-এর (নিজে হলে নিজের) বা আলাদা admin পাসওয়ার্ড দিয়ে */
static int authorize(void)
{
    const char *a = S[RA_AUTH];
    if (caller == 0) return 0;
    if (!strcmp(a, RA_ADMIN)) return have_admin_pw() ? check_pw("root", S[RA_AUTHPW]) : RA_EDENIED;
    {
        struct acct u;
        if (!get_acct(a, &u) || !is_admin(a)) return RA_EDENIED;
        if (is_live(a) && !strcmp(caller_name, LIVE)) return desk_uid() < 0 ? 0 : RA_EDENIED;     /* ৪২ak: ডেস্কটপ থাকলে শুধু জানালায় */
        if (has_pw(a) != 1) return RA_EDENIED;   /* পাসওয়ার্ড ছাড়া Administrator: হাতে লেখা shadow — ক্ষমতা নেই */
    }
    return check_pw(a, S[RA_AUTHPW]);
}

/* ---------- কাজ ---------- */
static int conf_put(const char *key, const char *val);
static void conf_val(const char *key, char *out, size_t n, const char *def);
static int do_list(void)
{
    char *b = load("/etc/passwd"), l[1024], *o;
    const char *p = b;
    struct acct a;
    size_t k;
    if (!b || !(o = (char *)malloc(RA_MAX))) return -ENOMEM;
    k = (size_t)snprintf(o, RA_MAX, "%s\tA\t%d\t\n", RA_ADMIN, have_admin_pw());
    while ((p = next_line(p, l, sizeof(l))))
        if (parse_acct(l, &a) && human(&a) && k < RA_MAX - 300)
            k += (size_t)snprintf(o + k, RA_MAX - k, "%s\t%c\t%d\t%s\n", a.name, is_admin(a.name) ? 'A' : 'S', has_pw(a.name) != 0, a.full);
    reply(0, o, k, 0);
    return 1;                                    /* উত্তর দেওয়া হয়েছে */
}

static int name_ok(const char *n)
{
    static const char *const no[] = { RA_ADMIN, "root", "public", "live", "guest", "daemon", "nobody", "system", "users", NULL };
    size_t i, l = strlen(n);
    if (!l || l > RA_NAME || n[0] < 'a' || n[0] > 'z') return 0;
    for (i = 0; i < l; i++) if (!((n[i] >= 'a' && n[i] <= 'z') || (n[i] >= '0' && n[i] <= '9') || n[i] == '_' || n[i] == '-')) return 0;
    for (i = 0; no[i]; i++) if (!strcmp(n, no[i])) return 0;
    return 1;
}
static int full_ok(const char *f)
{
    if (strlen(f) > 120) return 0;
    for (; *f; f++) if ((unsigned char)*f < 32 || *f == 127 || *f == ':' || *f == ',') return 0;
    return 1;
}

static int uid_used(uid_t u)
{
    char *b = load("/etc/passwd"), l[1024];
    const char *p = b;
    struct acct a;
    int r = 0;
    if (!b) return 1;
    while ((p = next_line(p, l, sizeof(l)))) if (parse_acct(l, &a) && (a.uid == u || a.gid == u)) r = 1;
    free(b);
    return r;
}

/* নতুন uid: সবচেয়ে বড়টার পরেরটা; মুছে ফেলা অ্যাকাউন্টের রেখে দেওয়া ফোল্ডারের uid-ও বাদ, নইলে নতুনজন সেগুলো পেয়ে যেত */
static uid_t new_uid(void)
{
    char *b = load("/etc/passwd"), l[1024], h[300];
    const char *p = b;
    struct acct a;
    struct dirent *e;
    struct stat st;
    uid_t top = UID_FIRST - 1;
    DIR *d;
    if (!b) return 0;
    while ((p = next_line(p, l, sizeof(l)))) if (parse_acct(l, &a) && human(&a) && a.uid > top) top = a.uid;
    free(b);
    path_of(h, sizeof(h), "/home");
    if ((d = opendir(h))) {
        while ((e = readdir(d))) {
            snprintf(l, sizeof(l), "%s/%s", h, e->d_name);
            if (e->d_name[0] != '.' && lstat(l, &st) == 0 && st.st_uid <= UID_LAST && st.st_uid > top) top = st.st_uid;
        }
        closedir(d);
    }
    return top < UID_LAST ? top + 1 : 0;
}

static int make_home(const struct acct *a)
{
    static const char *const sub[] = { "Desktop", "Documents", "Downloads", "Music", "Pictures", "Videos", NULL };
    char p[300];
    int i;
    if (mkdir(a->home, 0700) < 0) return -errno;
    for (i = 0; sub[i]; i++) {
        snprintf(p, sizeof(p), "%s/%s", a->home, sub[i]);
        if (mkdir(p, 0755) < 0 || lchown(p, a->uid, a->gid) < 0) return -errno;
    }
    if (chown(a->home, a->uid, a->gid) < 0) return -errno;   /* শেষে: এর আগে ভেতরটা শুধু root-এর */
    return 0;
}

static void drop_face(const char *name)         /* ধাপ ৪২aa */
{
    char f[300];
    snprintf(f, sizeof(f), "%s" RA_FACES "/%s", base, name);
    unlink(f);
}

static void drop_lines(const char *name)
{
    drop_face(name);                             /* একই নামে পরে নতুন কেউ এলে আগেরজনের ছবি নয় */
    set_line("/etc/passwd", name, NULL, 0644);
    set_admin(name, 0);
    set_line("/etc/group", name, NULL, 0644);
    set_line("/etc/shadow", name, NULL, 0600);
}

static int do_add(void)
{
    const char *n = S[RA_USER];
    int admin = (rq.flags & RA_F_ADMIN) != 0, r, made = 0;
    struct acct a;
    struct stat st;
    char l[400], pub[300];
    if (!live_add && !name_ok(n)) return RA_ENAME;
    if (!full_ok(S[RA_FULL]) || !pw_ok(S[RA_USERPW]) || !pw_ok(S[RA_ADMINPW])) return RA_EPW;
    if (find_line("/etc/passwd", n, l, sizeof(l)) || find_line("/etc/group", n, l, sizeof(l))) return RA_EEXIST;
    if (count(0) >= MAX_ACCT) return RA_EFULL;
    if (admin && !S[RA_USERPW][0] && !live_add) return RA_EADMINPW;
    if (!admin && !count(1) && !have_admin_pw() && !S[RA_ADMINPW][0]) return RA_ENEEDADMIN;
    memset(&a, 0, sizeof(a));
    strcpy(a.name, n);
    snprintf(a.home, sizeof(a.home), "%.120s/home/%s", base, n);
    if (lstat(a.home, &st) == 0) {
        /* মুছে ফেলা অ্যাকাউন্টের রাখা ফোল্ডার হলে সেটাই (একই uid); root-এর বা অন্যের হলে নয় */
        if (!S_ISDIR(st.st_mode) || st.st_uid < UID_FIRST || st.st_uid > UID_LAST || uid_used(st.st_uid)) return RA_EHOME;
        a.uid = st.st_uid;
    } else {
        a.uid = new_uid();
        if (!a.uid) return RA_EFULL;
        made = 1;
    }
    a.gid = a.uid;
    if (S[RA_ADMINPW][0] && !have_admin_pw() && (r = set_pw("root", S[RA_ADMINPW])) < 0) return r;
    path_of(pub, sizeof(pub), "/home/Public");
    if (mkdir(pub, 0755) == 0) chmod(pub, 01777);             /* সবার; মোছা যায় শুধু নিজেরটা */
    drop_lines(n);                                            /* আগের কোনো আধা-যোগের বাকি */
    if (made && (r = make_home(&a)) < 0) goto undo;
    if ((r = set_pw(n, S[RA_USERPW])) < 0) goto undo;
    snprintf(l, sizeof(l), "%s:x:%u:", n, (unsigned)a.gid);
    if ((r = set_line("/etc/group", n, l, 0644)) < 0) goto undo;
    if (admin && (r = set_admin(n, 1)) < 0) goto undo;
    snprintf(l, sizeof(l), "%s:x:%u:%u:%s:%s:/bin/rozsh", n, (unsigned)a.uid, (unsigned)a.gid, S[RA_FULL], a.home + (setup ? strlen(base) : 0));
    if ((r = set_line("/etc/passwd", n, l, 0644)) < 0) goto undo;    /* সবার শেষে: এই লাইনেই অ্যাকাউন্ট শুরু */
    sync();
    return made ? 0 : 1000;                                   /* 1000 = আগের ফোল্ডার ফিরে পেল */
undo:
    drop_lines(n);
    if (made) {
        static const char *const sub[] = { "Desktop", "Documents", "Downloads", "Music", "Pictures", "Videos", NULL };
        int i;
        for (i = 0; sub[i]; i++) { snprintf(l, sizeof(l), "%s/%s", a.home, sub[i]); rmdir(l); }
        rmdir(a.home);
    }
    return r;
}

/* ওই ইউজারের কোনো প্রোগ্রাম চলছে? uid বদলে kill(pid, 0) — যাকে পারা যায় সে তার */
static int user_busy(const struct acct *a)
{
    int st = 0;
    pid_t c = fork();
    if (c == 0) {
        static char b[65536];
        long n = rozos_proc_list(b, sizeof(b) - 1);
        char *p = b;
        if (n < 0) _exit(1);
        b[n] = 0;
        if (setgroups(0, NULL) < 0 || setgid(a->gid) < 0 || setuid(a->uid) < 0) _exit(1);
        while (*p) {
            int pid = atoi(p);
            if (pid > 1 && pid != getpid() && kill(pid, 0) == 0) _exit(1);
            p = strchr(p, '\n');
            if (!p) break;
            p++;
        }
        _exit(0);
    }
    if (c < 0 || waitpid(c, &st, 0) != c) return 1;
    return !WIFEXITED(st) || WEXITSTATUS(st);
}

static int rm_inside(const char *p)              /* p-র ভেতরের সব; symlink ধরে যায় না */
{
    DIR *d = opendir(p);
    struct dirent *e;
    struct stat st;
    char f[1024];
    int bad = 0;
    if (!d) return 1;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (snprintf(f, sizeof(f), "%s/%s", p, e->d_name) >= (int)sizeof(f) || lstat(f, &st) < 0) { bad = 1; continue; }
        if (S_ISDIR(st.st_mode)) { chmod(f, 0700); bad |= rm_inside(f); bad |= rmdir(f) < 0; }
        else bad |= unlink(f) < 0;
    }
    closedir(d);
    return bad;
}

static int do_del(void)
{
    struct acct a;
    int st = 0;
    pid_t c;
    if (!get_acct(S[RA_USER], &a)) return RA_ENOUSER;
    if (is_admin(a.name) && count(1) == 1 && !have_admin_pw()) return RA_ELASTADMIN;
    if (!base[0] && user_busy(&a)) return RA_EBUSY;   /* ধাপ ৪২ae: --test-এর নকল অ্যাকাউন্টের uid আসল কারও হতে পারে (systest) */
    drop_lines(a.name);
    if (get_acct(S[RA_USER], &a)) return -EIO;
    {   /* ধাপ ৪২ফ: তার নামে নিজে নিজে ঢোকা নয়; /home-এর symlink থাকলে রাখা বা বাদ rozmove ঠিক করে */
        char v[64];
        conf_val("autologin", v, sizeof(v), "");
        if (!strcmp(v, S[RA_USER])) conf_put("autologin", "");
        if (!base[0] && access("/var/lib/rozmove/owner", F_OK) == 0) close(open("/var/lib/rozmove/root-used", O_WRONLY | O_CREAT, 0600));
    }
    if (!count(0)) conf_put("login", "off");     /* ধাপ ৪২প: কেউ নেই, তাই লগইন পর্দায় ঢোকার কেউ থাকত না */
    if (rq.flags & RA_F_FILES) {
        /* ওই ইউজার হয়েই মোছা: তার ফোল্ডারে যা-ই থাকুক, বাইরের কিছুতে হাত পড়ে না */
        c = fork();
        if (c == 0) {
            if (setgroups(0, NULL) < 0 || setgid(a.gid) < 0 || setuid(a.uid) < 0) _exit(1);
            _exit(rm_inside(a.home));
        }
        if (c > 0) waitpid(c, &st, 0);
        if (rmdir(a.home) < 0) return 1001;      /* অ্যাকাউন্ট নেই, কিছু ফাইল রয়ে গেছে */
    }
    sync();
    return 0;
}

/* ধাপ ৪২প: লগইন পর্দা — /etc/rozos.conf-এর login=on|off; init আর rozlogin পড়ে */
static int do_screen(void)
{
    int on = (rq.flags & RA_F_ADMIN) != 0;
    if (on && !count(0)) return RA_ENOACCT;
    return conf_put("login", on ? "on" : "off");
}

/* ধাপ ৪২ফ: autologin=NAME — কম্পিউটার চালু হলে (শুধু তখন, Sign out-এর পরে নয়) লগইন পর্দা ছাড়াই তার ডেস্কটপ */
static int do_auto(void)
{
    struct acct a;
    if (S[RA_USER][0] && !get_acct(S[RA_USER], &a)) return RA_ENOUSER;
    return conf_put("autologin", S[RA_USER]);
}

static int do_type(void)
{
    struct acct a;
    int on = (rq.flags & RA_F_ADMIN) != 0;
    if (!get_acct(S[RA_USER], &a)) return RA_ENOUSER;
    if (is_admin(a.name) == on) return 0;
    if (on && has_pw(a.name) != 1) return RA_EADMINPW;
    if (!on && count(1) == 1 && !have_admin_pw()) return RA_ELASTADMIN;
    return set_admin(a.name, on);
}

static int do_passwd(void)
{
    const char *n = S[RA_USER], *pw = S[RA_USERPW];
    struct acct a;
    if (!pw_ok(pw)) return RA_EPW;
    if (!strcmp(n, RA_ADMIN)) {
        if (!pw[0] && count(0) && !count(1)) return RA_ELASTADMIN;
        return set_pw("root", pw[0] ? pw : NULL);
    }
    if (!get_acct(n, &a)) return RA_ENOUSER;
    if (!pw[0] && is_admin(n)) return RA_EADMINPW;
    return set_pw(n, pw);
}

/* ---------- ধাপ ৪২aa: দেখানোর নাম আর ছবি ---------- */
static int auth_self(void)                       /* নিজেরটা এমনিতেই; বাকিদেরটা Administrator */
{
    struct acct a;
    if (caller && get_acct(S[RA_USER], &a) && a.uid == caller) return 0;
    return authorize();
}

static int do_shown(void)
{
    struct acct a;
    char l[600];
    if (!full_ok(S[RA_FULL])) return RA_EPW;
    if (!get_acct(S[RA_USER], &a)) return RA_ENOUSER;
    snprintf(l, sizeof(l), "%s:x:%u:%u:%s:%s:%s", a.name, (unsigned)a.uid, (unsigned)a.gid, S[RA_FULL], a.home, a.shell);
    return set_line("/etc/passwd", a.name, l, 0644);
}

static int do_face(void)
{
    static unsigned char b[sizeof(RA_FACE_MAGIC) - 1 + RA_FACE_RGB];
    const size_t h = sizeof(RA_FACE_MAGIC) - 1;
    struct acct a;
    char f[300], t[310];
    int fd, e = 0;
    if (!get_acct(S[RA_USER], &a)) return RA_ENOUSER;
    if (!S[RA_FULL][0]) { drop_face(a.name); return 0; }
    memcpy(b, RA_FACE_MAGIC, h);
    if (ra_face_unpack(S[RA_FULL], b + h) < 0) return RA_EFACE;
    path_of(f, sizeof(f), RA_FACES);
    mkdir(f, 0755);
    snprintf(f, sizeof(f), "%s" RA_FACES "/%s", base, a.name);
    snprintf(t, sizeof(t), "%s.new", f);         /* নামে '.' হয় না, তাই অন্য কারও ছবির নাম নয় */
    unlink(t);
    fd = open(t, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd < 0) return -errno;
    errno = 0;
    if (write(fd, b, sizeof(b)) != (ssize_t)sizeof(b) || fsync(fd) < 0) e = errno ? errno : ENOSPC;
    if (close(fd) < 0 && !e) e = errno;
    if (!e && rename(t, f) < 0) e = errno;
    if (e) unlink(t);
    return -e;
}

/* নিজের পাসওয়ার্ড নিজে: পুরোনোটা দিয়ে (AUTH = নিজের নাম); বাকি সব Administrator-এর */
static int auth_passwd(void)
{
    struct acct a;
    if (caller && get_acct(S[RA_USER], &a) && a.uid == caller && !strcmp(S[RA_AUTH], a.name))
        return has_pw(a.name) < 0 ? RA_EDENIED : check_pw(a.name, S[RA_AUTHPW]);
    return authorize();
}

static int do_verify(void)                       /* লগইন আর লক স্ক্রিনের জন্য: root, বা নিজেরটা */
{
    struct acct a;
    if (!get_acct(S[RA_USER], &a)) return caller ? RA_EDENIED : RA_EWRONG;
    if (caller && a.uid != caller) return RA_EDENIED;
    return has_pw(a.name) < 0 ? RA_EWRONG : check_pw(a.name, S[RA_USERPW]);
}

/* ---------- চালানো (RUN = root হয়ে, LOGIN = ওই ইউজার হয়ে) ---------- */
static int chld_pipe[2];
static void on_chld(int s)
{
    int e = errno;
    (void)s;
    if (write(chld_pipe[1], "x", 1) < 0) { }
    errno = e;
}

static void set_sigs(void (*h)(int)) { signal(SIGPIPE, h); signal(SIGHUP, h); signal(SIGINT, h); signal(SIGTERM, SIG_DFL); }

static void job_child(const struct acct *u, int tty)
{
    /* পরিবেশ নতুন করে লেখা, চাওয়া-জনেরটা নয়: LD_PRELOAD, LD_LIBRARY_PATH, PATH দিয়ে নিজের কোড root-এ ঢোকানো যেত */
    char e_home[200], e_user[40], e_log[40], e_path[260], e_term[48], e_shell[80], e_for[32];
    char *env[] = { e_path, e_home, e_user, e_log, e_shell, e_term, NULL, NULL, NULL };
    char *sh[] = { "rozsh", "-l", NULL };
    const char *t = S[RA_TERM], *home = u ? u->home : "/home", *shell = u ? u->shell : "/bin/rozsh";
    sigset_t none;
    size_t l = strspn(t, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-");
    int i;
    signal(SIGCHLD, SIG_DFL);
    set_sigs(SIG_DFL);
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    if (tty >= 0) tcsetpgrp(tty, getpid());
    if (rq.op == RA_TASK) {                      /* ধাপ ৪২দ: চাওয়া-জনের ফোল্ডার আর stdin নয় */
        i = open("/dev/null", O_RDWR);
        if (i >= 0) job_fd[0] = i;
        if (chdir("/") < 0) { }
    } else if (u ? 0 : fchdir(job_fd[3]) < 0) { if (chdir("/") < 0) { } }
    for (i = 0; i < 3; i++) if (dup2(job_fd[i], i) < 0) _exit(126);
    for (i = 3; i < 64; i++) close(i);
    umask(022);
    if (access(shell, X_OK) < 0) shell = "/bin/rozsh";
    snprintf(e_home, sizeof(e_home), "HOME=%s", home);
    snprintf(e_user, sizeof(e_user), "USER=%s", u ? u->name : "root");
    snprintf(e_log, sizeof(e_log), "LOGNAME=%s", u ? u->name : "root");
    snprintf(e_path, sizeof(e_path), "PATH=/bin:/usr/bin:/usr/local/bin:%s/bin", home);
    snprintf(e_shell, sizeof(e_shell), "SHELL=%s", shell);
    snprintf(e_term, sizeof(e_term), "TERM=%s", l && l < 32 && !t[l] ? t : "rozos");
    if (u) {
        gid_t g[1];
        g[0] = ADMIN_GID;
        /* "admin" গ্রুপ শুধু চিহ্ন (Files, Settings দেখাতে); ক্ষমতা আসে rozauthd থেকে, গ্রুপ থেকে নয় */
        if (setgroups(is_admin(u->name) ? 1 : 0, g) < 0 || setgid(u->gid) < 0 || setuid(u->uid) < 0 || getuid() != u->uid) _exit(126);
        if (chdir(home) < 0 && chdir("/") < 0) { }
        environ = env;
        execv(shell, sh);
        fprintf(stderr, "login: %s: %s\n", shell, strerror(errno));
        _exit(127);
    }
    if (caller && rq.op == RA_RUN) {            /* ধাপ ৪২ধ; ধাপ ৪২ae: টার্মিনালের `runas`-এও — নইলে root হয়ে চলা প্রোগ্রাম (যেমন systest)
                                                 * /tmp/.clipboard-এর মালিক root করে দিত, আর ইউজার রিবুট পর্যন্ত কপি-পেস্ট করতে পারত না */
        snprintf(e_for, sizeof(e_for), "ROZ_RAISED_FOR=%u", (unsigned)caller);   /* rozhome.h: clipboard ইত্যাদি ডেস্কটপের ইউজারেরই থাকে */
        env[6] = e_for;
        if (std_caller && (rq.flags & RA_F_DIALOG)) env[7] = (char *)(uintptr_t)"ROZ_STANDARD=1";   /* rozpkg: স্বাক্ষর ছাড়া প্যাকেজ নয় */
    }
    environ = env;                               /* execvp এই PATH-ই দেখে */
    execvp(job_argv[0], job_argv);
    fprintf(stderr, "runas: %s: %s\n", job_argv[0], errno == ENOENT ? "command not found" : strerror(errno));
    _exit(errno == ENOENT ? 127 : 126);
}

/* ---------- ধাপ ৪২দ: বাঁধা তালিকার কাজ ---------- */
#define OS_ISO "/var/cache/rozupdate/rozos-update.iso"      /* rozupdate-এর সার্ভিস স্বাক্ষর আর sha256 মিলিয়ে তবে এই নামে রাখে */

static void conf_val(const char *key, char *out, size_t n, const char *def)
{
    char *b = load("/etc/rozos.conf"), l[400];
    const char *p = b;
    size_t k = strlen(key);
    snprintf(out, n, "%s", def);
    while (b && (p = next_line(p, l, sizeof(l)))) if (!strncmp(l, key, k) && l[k] == '=') { l[strcspn(l, "\r")] = 0; snprintf(out, n, "%s", l + k + 1); }
    free(b);
}
static int conf_put(const char *key, const char *val)
{
    char *b = load("/etc/rozos.conf"), *o;
    const char *p, *q;
    size_t k = strlen(key), n = 0;
    int r, done = 0;
    if (!b) return -EIO;
    if (!(o = (char *)calloc(1, FILE_MAX + 256))) { free(b); return -ENOMEM; }
    for (p = b; *p; p = q) {
        const char *e = strchr(p, '\n');
        size_t l = e ? (size_t)(e - p) + 1 : strlen(p);
        q = p + l;
        if (!strncmp(p, key, k) && p[k] == '=') {
            if (!done) n += (size_t)sprintf(o + n, "%s=%s\n", key, val);
            done = 1;
            continue;
        }
        memcpy(o + n, p, l);
        n += l;
        if (!e) o[n++] = '\n';
    }
    if (!done) sprintf(o + n, "%s=%s\n", key, val);
    r = store("/etc/rozos.conf", o, 0644);
    free(b);
    free(o);
    return r;
}
static int offset_ok(const char *s, long *sec)          /* +06:00 */
{
    int i;
    long h, m;
    if (strlen(s) != 6 || (s[0] != '+' && s[0] != '-') || s[3] != ':') return 0;
    for (i = 1; i < 6; i++) if (i != 3 && (s[i] < '0' || s[i] > '9')) return 0;
    h = (s[1] - '0') * 10 + s[2] - '0';
    m = (s[4] - '0') * 10 + s[5] - '0';
    if (h > 14 || m > 59) return 0;
    *sec = (h * 3600 + m * 60) * (s[0] == '-' ? -1 : 1);
    return 1;
}
static int pkg_ok(const char *s)
{
    size_t l = strlen(s);
    return l && l < 64 && s[0] != '-' && s[0] != '.' && strspn(s, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._+-") == l;
}

/* কাজটা চেনা আর তথ্য ঠিক কিনা। চালানোর কমান্ড cmd-এ (1), বা এখানেই করা হলো (0), বা < 0 ভুল; *lock = একসাথে একটাই */
static int task_plan(int n, char **cmd, int max, int *lock)
{
    static char iso[] = OS_ISO;
    const char *t = job_argv[0], *a = n > 1 ? job_argv[1] : "";
    struct timespec ts;
    struct stat st;
    long off = 0;
    int i, k = 0;
#define C(x) cmd[k++] = (char *)(uintptr_t)(x)
    *lock = 0;
    if (!strcmp(t, "pkg-update") && n == 1) { C("/bin/rozpkg"); C("--signed"); C("update"); *lock = 1; }
    else if (!strcmp(t, "pkg-upgrade") && n == 1) { C("/bin/rozpkg"); C("--signed"); C("upgrade"); *lock = 1; }
    else if ((!strcmp(t, "pkg-install") || !strcmp(t, "pkg-reinstall")) && n > 1 && n < max - 4) {
        C("/bin/rozpkg"); C("--signed"); C(t + 4);
        for (i = 1; i < n; i++) { if (!pkg_ok(job_argv[i])) return RA_ETASK; C(job_argv[i]); }
        *lock = 1;
    }
    else if (!strcmp(t, "os-check") && n == 1) { C("/bin/rozupdate"); C("--fetch"); }
    else if (!strcmp(t, "os-install") && n == 1) {
        if (stat(OS_ISO, &st) < 0 || !S_ISREG(st.st_mode) || st.st_uid != 0) return -ENOENT;
        C("/bin/rozinstall"); C("--iso"); C(iso); C("--self"); C("--confirm"); C("upgrade"); C("--machine");
        *lock = 1;
    }
    else if (!strcmp(t, "eject") && n == 2) {
        if (strlen(a) != 3 || strncmp(a, "cd", 2) || a[2] < 'a' || a[2] > 'z') return RA_ETASK;
        C("/bin/eject"); C(a);
    }
    else if ((!strcmp(t, "reboot") || !strcmp(t, "poweroff") || !strcmp(t, "halt")) && n == 1) {
        /* ধাপ ৪২ab: বন্ধ বা আবার চালু root হয়ে (stopall.h দেখো); --test-এ শুধু "হ্যাঁ" */
        if (!base[0]) { C(t[0] == 'r' ? "/bin/reboot" : "/bin/poweroff"); if (t[0] == 'h') C("-h"); }
    }
    else if (!strcmp(t, "clock-now") && n == 1) { if (!base[0]) unlink("/tmp/.rozntp"); C("/bin/rozntp"); }
    else if (!strcmp(t, "desktop") && n == 1) {  /* ধাপ ৪২প: টেক্সট মোড থেকে `desktop` — init লগইন পর্দা খোলে */
        if (desk_uid() >= 0) return RA_EDESKUP;
        if (!base[0] && kill(1, SIGUSR1) < 0) return -errno;
    }
    else if (!strcmp(t, "clock-offset") && n == 2) {
        struct timezone tz;
        if (!offset_ok(a, &off)) return RA_ETASK;
        if ((i = conf_put("utc_offset", a)) < 0) return i;
        tz.tz_minuteswest = (int)(-off / 60);
        tz.tz_dsttime = 0;
        if (!base[0]) settimeofday(NULL, &tz);
    }
    else if (!strcmp(t, "clock-ntp") && n == 2) {
        if (strcmp(a, "on") && strcmp(a, "off")) return RA_ETASK;
        return conf_put("ntp", a);
    }
    else if (!strcmp(t, "clock-rtc") && n == 2) {
        char was[16], o[16];
        if (strcmp(a, "local") && strcmp(a, "utc")) return RA_ETASK;
        conf_val("rtc", was, sizeof(was), "utc");
        conf_val("utc_offset", o, sizeof(o), "+00:00");
        if ((i = conf_put("rtc", a)) < 0) return i;
        if (!base[0] && strcmp(was, a) && offset_ok(o, &off) && clock_gettime(CLOCK_REALTIME, &ts) == 0) {   /* Settings-এর মতো: এখনই ঠিক */
            ts.tv_sec += !strcmp(a, "local") ? -off : off;
            if (clock_settime(CLOCK_REALTIME, &ts) < 0) return -errno;
        }
    }
    else if (!strcmp(t, "clock-set") && n == 2) {
        size_t l = strlen(a);
        if (l < 9 || l > 10 || strspn(a, "0123456789") != l) return RA_ETASK;
        ts.tv_sec = (time_t)strtoll(a, NULL, 10);
        ts.tv_nsec = 0;
        if (ts.tv_sec < 1577836800LL || ts.tv_sec > 4102444800LL) return RA_ETASK;     /* ২০২০ – ২১০০ */
        if (!base[0] && clock_settime(CLOCK_REALTIME, &ts) < 0) return -errno;
    }
    else return RA_ETASK;
#undef C
    cmd[k] = NULL;
    return k > 0;
}
static int task_allowed(void)                    /* root বা একটা সত্যিকার অ্যাকাউন্ট (সার্ভিসের uid নয়) */
{
    struct acct a;
    return caller == 0 || (get_acct(caller_name, &a) && a.uid == caller && human(&a));
}

/* ---------- ধাপ ৪২ধ: অনুমতির জানালা ---------- */
#define ASK_MS  75000                            /* জানালা নিজে ৬০ সেকেন্ডে "No" ধরে; আটকে গেলে এটা */
#define MUTE_MS 300000

static const char *base_of(const char *p) { const char *b = strrchr(p, '/'); return b && b[1] ? b + 1 : p; }

static long desk_uid(void)                       /* --test: "desk" ফাইল থাকলে ডেস্কটপ আছে ধরা */
{
    struct stat st;
    char f[300];
    if (!base[0]) return ra_desk_uid();
    path_of(f, sizeof(f), "/desk");
    return stat(f, &st) == 0 ? (long)caller : -1;
}

/* কে চাইছে: runas বা শেল শুধু বাহক, তাই তাদের মা (Files, rozwm, টার্মিনাল) */
static void asker(char *out, size_t n)
{
    static const char *const via[] = { "runas", "sh", "rozsh", NULL };
    char e[256];
    int pid = caller_pid, i, k, pp;
    snprintf(out, n, "?");
    for (k = 0; k < 5 && pid > 1; k++, pid = pp) {
        pp = rozos_proc_exe(pid, e, sizeof(e));
        if (pp < 0 || !e[0]) return;
        if (k && (!strcmp(base_of(e), "rozauthd") || !strcmp(base_of(e), "init") || !strcmp(base_of(e), "login"))) return;   /* শেলটাই সবার ওপরে */
        snprintf(out, n, "%s", e);
        for (i = 0; via[i] && strcmp(base_of(e), via[i]); i++) { }
        if (!via[i]) return;
    }
}

/* argv[0]-এর পুরো পথ, job_child যেটা চালাবে সেটাই (একই PATH; '/' থাকলে চাওয়া-জনের ফোল্ডার থেকে) */
static int find_cmd(char *out, size_t n)
{
    static const char *const dirs[] = { "/bin", "/usr/bin", "/usr/local/bin", "/home/bin", NULL };
    const char *c = job_argv[0];
    char rp[PATH_MAX];
    struct stat st;
    int i;
    if (strchr(c, '/')) {
        if (c[0] != '/' && fchdir(job_fd[3]) < 0) return -1;
        if (!realpath(c, rp) || stat(rp, &st) < 0 || !S_ISREG(st.st_mode) || strlen(rp) >= n) return -1;
        strcpy(out, rp);
        return 0;
    }
    for (i = 0; dirs[i]; i++) {
        snprintf(out, n, "%s/%s", dirs[i], c);
        if (stat(out, &st) == 0 && S_ISREG(st.st_mode) && access(out, X_OK) == 0) return 0;
    }
    return -1;
}

static struct mute_ent *mute_of(const char *exe)
{
    int i, k = 0;
    for (i = 0; i < MUTES; i++) if (mutes[i].used && mutes[i].uid == caller && !strncmp(mutes[i].exe, exe, 127)) return &mutes[i];
    for (i = 0; i < MUTES; i++) {
        if (!mutes[i].used) { k = i; break; }
        if (mutes[i].last < mutes[k].last) k = i;
    }
    memset(&mutes[k], 0, sizeof(mutes[k]));
    mutes[k].used = 1;
    mutes[k].uid = caller;
    snprintf(mutes[k].exe, sizeof(mutes[k].exe), "%s", exe);
    return &mutes[k];
}
static void note_answer(const char *exe, int yes)
{
    struct mute_ent *m[2];
    int i;
    for (i = 0; i < 2; i++) {
        m[i] = mute_of(i ? "" : exe);
        if (now_ms() - m[i]->last > MUTE_MS) m[i]->no = 0;
        m[i]->last = now_ms();
        m[i]->no = yes ? 0 : m[i]->no + 1;
        if (m[i]->no >= (i ? 8 : 3)) { m[i]->until = now_ms() + MUTE_MS; m[i]->no = 0; }
    }
}

/* কার পাসওয়ার্ডে: নিজে Administrator হলে "" (শুধু Yes/No); নইলে admin পাসওয়ার্ড, না থাকলে প্রথম Administrator। নেই = -1 */
static int pick_admin(char out[RA_NAME + 1])
{
    char *b, l[1024];
    const char *p;
    struct acct a;
    int r = -1;
    out[0] = 0;
    if (is_admin(caller_name)) return has_pw(caller_name) == 1 || is_live(caller_name) ? 0 : -1;     /* authorize-এর মতো: পাসওয়ার্ড ছাড়া Administrator-এর ক্ষমতা নেই */
    if (have_admin_pw()) { strcpy(out, RA_ADMIN); return 0; }
    p = b = load("/etc/passwd");
    while (b && r < 0 && (p = next_line(p, l, sizeof(l))))
        if (parse_acct(l, &a) && human(&a) && is_admin(a.name) && has_pw(a.name) == 1) { strcpy(out, a.name); r = 0; }
    free(b);
    return r;
}

/* জানালা দেখিয়ে উত্তর: 0 = Yes। জানালা (root) পাঠায় "Y", "N", "T" (সময় শেষ), "E" (দেখানো গেল না) বা "P<পাসওয়ার্ড>"; পাসওয়ার্ডের জবাব "1" / "0" */
static int ask_window(const char *what)
{
    char adm[RA_NAME + 1], who[256], cmd[PATH_MAX], prog[300], note[700], b[RA_PW + 8];
    static char *av[RA_MAX / 2 + 16];
    char *env[] = { (char *)(uintptr_t)"PATH=/bin:/usr/bin", (char *)(uintptr_t)"HOME=/home", (char *)(uintptr_t)"USER=root", NULL };
    int to[2], from[2], lk, i, n = 0, r = RA_ENO, yes = 0, k = 0;
    int64_t until;
    struct mute_ent *m;
    const char *res = "no";
    pid_t c;
    if (!task_allowed()) return RA_EDENIED;
    if (desk_uid() != (long)caller) return RA_ENODESK;
    if (pick_admin(adm) < 0) return RA_EDENIED;
    std_caller = adm[0] != 0;
    if (find_cmd(cmd, sizeof(cmd)) < 0) return -ENOENT;
    asker(who, sizeof(who));
    snprintf(note, sizeof(note), "%s asks: %s", who, what);
    path_of(prog, sizeof(prog), "/var/lib/rozauth/dialog.lock");
    lk = open(prog, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (lk < 0) return -errno;
    if (flock(lk, LOCK_EX | LOCK_NB) < 0) { close(lk); return RA_EASKING; }
    m = mute_of("");
    if (m->until <= now_ms()) m = mute_of(who);
    if (m->until > now_ms()) { close(lk); log_line("dialog", note, "refused (too many No)"); return RA_EMUTED; }
    if (pipe2(to, O_CLOEXEC) < 0) { close(lk); return -EMFILE; }
    if (pipe2(from, O_CLOEXEC) < 0) { close(to[0]); close(to[1]); close(lk); return -EMFILE; }
    if (base[0]) path_of(prog, sizeof(prog), "/rozconsent");
    else strcpy(prog, "/bin/rozconsent");
    av[n++] = (char *)(uintptr_t)"rozconsent";
    av[n++] = (char *)(uintptr_t)"--ask";
    av[n++] = adm[0] ? adm : (char *)(uintptr_t)"-";
    av[n++] = caller_name;
    av[n++] = who;
    av[n++] = cmd;
    for (i = 0; job_argv[i]; i++) av[n++] = job_argv[i];
    av[n] = NULL;
    c = fork();
    if (c == 0) {
        setsid();
        set_sigs(SIG_DFL);
        if (dup2(to[0], 0) < 0 || dup2(from[1], 1) < 0) _exit(126);
        i = open("/dev/null", O_RDWR);
        if (i >= 0) dup2(i, 2);
        for (i = 3; i < 64; i++) close(i);
        if (chdir("/") < 0) { }
        environ = env;
        execv(prog, av);
        _exit(127);
    }
    close(to[0]);
    close(from[1]);
    until = now_ms() + ASK_MS;
    while (c > 0) {
        struct pollfd p[2];
        int64_t left = until - now_ms();
        char ch;
        if (left <= 0) { res = "no answer"; break; }
        p[0].fd = from[0]; p[0].events = POLLIN; p[0].revents = 0;
        p[1].fd = conn; p[1].events = POLLIN; p[1].revents = 0;
        if (poll(p, 2, (int)left) <= 0) continue;
        if (p[1].revents) { res = "the program that asked is gone"; r = -EPIPE; break; }     /* চাওয়া-জন মারা গেছে বা নিয়ম ভেঙেছে */
        if (!p[0].revents) continue;
        if (read(from[0], &ch, 1) != 1) { res = "the window closed"; r = -EIO; break; }
        if (ch != '\n') { if (k < (int)sizeof(b) - 1) b[k++] = ch; continue; }
        b[k] = 0;
        k = 0;
        if (b[0] == 'P' && adm[0]) {
            i = check_pw(!strcmp(adm, RA_ADMIN) ? "root" : adm, b + 1);
            ra_wipe(b, sizeof(b));
            if (i == 0) yes = 1;
            else log_line("dialog", note, "wrong password");
            if (write(to[1], i == 0 ? "1" : "0", 1) != 1) { yes = 0; r = -EIO; res = "the window closed"; break; }
            if (yes) break;
            until = now_ms() + ASK_MS;
            continue;
        }
        if (b[0] == 'Y' && !adm[0]) yes = 1;
        else if (b[0] == 'T') res = "no answer";
        else if (b[0] == 'E') { r = -EIO; res = "the window could not open"; }
        break;
    }
    ra_wipe(b, sizeof(b));
    /* জানালা পুরো শেষ হওয়া পর্যন্ত: তার আগে কাজ শুরু হলে নতুন উইন্ডো লুকানো পর্দায় খুলত */
    for (i = 0; c > 0 && i < 40 && waitpid(c, NULL, WNOHANG) == 0; i++) usleep(50000);
    if (c > 0 && i == 40) { kill(c, SIGKILL); waitpid(c, NULL, 0); }
    close(from[0]);
    close(to[1]);
    if (c < 0) r = -EAGAIN;
    if (yes || r == RA_ENO) note_answer(who, yes);
    close(lk);
    log_line("dialog", note, yes ? "yes" : res);
    if (!yes) return r;
    if (strchr(job_argv[0], '/')) {              /* যেটা দেখানো হলো ঠিক সেটাই চলে (মাঝে symlink ঘোরালেও) */
        if (!(job_argv[0] = strdup(cmd))) return -ENOMEM;
    }
    return 0;
}

static int run_job(const struct acct *u)
{
    int st = 0, tty = -1, i, code;
    pid_t c;
    if (pipe(chld_pipe) < 0) return -errno;
    for (i = 0; i < 2; i++) { fcntl(chld_pipe[i], F_SETFD, FD_CLOEXEC); fcntl(chld_pipe[i], F_SETFL, O_NONBLOCK); }
    if (rq.flags & RA_F_FG) for (i = 0; i < 3 && tty < 0; i++) if (isatty(job_fd[i])) tty = job_fd[i];
    signal(SIGCHLD, on_chld);
    c = fork();
    if (c == 0) {
        setsid();
        job_child(u, tty);
    }
    if (c < 0) return -errno;
    if (reply(0, NULL, 0, 0) < 0) { kill(c, SIGKILL); return 1; }
    for (i = 0; i < 4; i++) { close(job_fd[i]); job_fd[i] = -1; }    /* pipe-এর অপর পক্ষ যেন EOF পায় */
    for (;;) {
        struct pollfd p[2];
        char b[64];
        if (waitpid(c, &st, WNOHANG) == c) break;
        p[0].fd = chld_pipe[0]; p[0].events = POLLIN; p[0].revents = 0;
        p[1].fd = conn; p[1].events = POLLIN; p[1].revents = 0;
        if (poll(p, 2, -1) < 0) continue;
        if (p[0].revents) while (read(chld_pipe[0], b, sizeof(b)) > 0) { }
        if (p[1].revents && read(conn, b, sizeof(b)) <= 0) {     /* runas/login বন্ধ বা মারা গেছে: কাজটাকেও জানানো */
            kill(-c, SIGHUP);
            return 1;
        }
    }
    code = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
    reply(0, NULL, 0, code);
    return 1;
}

static int do_login(struct acct *u)
{
    int k;
    if (!get_acct(S[RA_USER], u)) { check_pw("?", S[RA_USERPW]); return RA_EWRONG; }
    k = has_pw(u->name);
    /* Windows-এর মতো: পাসওয়ার্ড ছাড়া অ্যাকাউন্টে ঢোকা যায় শুধু লগইন স্ক্রিন (root) থেকে, অন্য ইউজারের প্রোগ্রাম থেকে নয় */
    if (k == 0 && caller && caller != u->uid) return RA_EBLANK;
    if (k < 0) { check_pw("?", S[RA_USERPW]); return RA_EWRONG; }
    return check_pw(u->name, S[RA_USERPW]);
}

/* ---------- একটা সংযোগ ---------- */
static int read_timed(void *buf, size_t n, int64_t until)
{
    char *p = (char *)buf;
    while (n) {
        struct pollfd f;
        int64_t left = until - now_ms();
        ssize_t r;
        f.fd = conn; f.events = POLLIN; f.revents = 0;
        if (left <= 0 || poll(&f, 1, (int)left) <= 0) return -1;
        r = read(conn, p, n);
        if (r <= 0) return -1;
        p += r; n -= (size_t)r;
    }
    return 0;
}

static int get_request(void)
{
    static char b[RA_MAX + 1];
    static char *av[RA_MAX / 2 + 2];
    int64_t until = now_ms() + 10000;            /* চুপচাপ খোলা রেখে জায়গা আটকানো নয় */
    struct msghdr m;
    struct iovec v;
    struct cmsghdr *h;
    struct pollfd f;
    union { struct cmsghdr h; char b[CMSG_SPACE(4 * sizeof(int))]; } c;
    size_t k;
    int i, n = 0;
    ssize_t r;
    memset(&m, 0, sizeof(m));
    v.iov_base = &rq; v.iov_len = sizeof(rq);
    m.msg_iov = &v; m.msg_iovlen = 1;
    m.msg_control = &c; m.msg_controllen = sizeof(c.b);
    f.fd = conn; f.events = POLLIN; f.revents = 0;
    if (poll(&f, 1, 10000) <= 0) return -1;
    r = recvmsg(conn, &m, MSG_CMSG_CLOEXEC);
    if (r < 1) return -1;
    h = CMSG_FIRSTHDR(&m);
    if (h && h->cmsg_level == SOL_SOCKET && h->cmsg_type == SCM_RIGHTS && h->cmsg_len == CMSG_LEN(4 * sizeof(int)))
        memcpy(job_fd, CMSG_DATA(h), sizeof(job_fd));
    if ((size_t)r < sizeof(rq) && read_timed((char *)&rq + r, sizeof(rq) - (size_t)r, until) < 0) return -1;
    if (rq.magic != RA_MAGIC || !rq.len || rq.len > RA_MAX || read_timed(b, rq.len, until) < 0 || b[rq.len - 1]) return -1;
    for (k = 0, i = 0; k < rq.len; k += strlen(b + k) + 1, i++) {
        if (i < RA_NSTR) S[i] = b + k;
        else av[n++] = b + k;
    }
    av[n] = NULL;
    job_argv = av;
    if (strlen(S[RA_USER] ? S[RA_USER] : "") > RA_NAME || strlen(S[RA_AUTH] ? S[RA_AUTH] : "") > RA_NAME) return -1;
    return i >= RA_NSTR ? n : -1;
}

static void serve(void)
{
    static const char *const names[] = { "?", "list", "add", "del", "password", "type", "verify", "runas", "login", "task", "login-screen", "autologin", "shown-name", "picture" };
    char what[500];
    struct acct u;
    int r = 0, n = get_request(), lk = -1, i;
    size_t k;
    if (n < 0) return;
    if (rq.op == RA_LIST) {
        r = do_list();
        if (r < 0) reply(r, NULL, 0, 0);
        return;
    }
    if (rq.op < RA_ADD || rq.op > RA_FACE) { reply(RA_EPROTO, NULL, 0, 0); return; }
    if (rq.op >= RA_RUN && rq.op <= RA_TASK && (job_fd[3] < 3 || (rq.op != RA_LOGIN && !n))) { reply(RA_EPROTO, NULL, 0, 0); return; }
    k = 0;
    what[0] = 0;
    if (rq.op == RA_RUN || rq.op == RA_TASK) for (i = 0; i < n && k < sizeof(what) - 1; i++) k += (size_t)snprintf(what + k, sizeof(what) - k, "%s%s", i ? " " : "", job_argv[i]);
    else if (rq.op == RA_SCREEN) strcpy(what, rq.flags & RA_F_ADMIN ? "on" : "off");
    else snprintf(what, sizeof(what), "%s%s", S[RA_USER], (rq.flags & RA_F_ADMIN) ? " (administrator)" : "");

    if (rq.op == RA_TASK) {                      /* ধাপ ৪২দ */
        static char *cmd[48];
        int one = 0;
        r = task_allowed() ? task_plan(n, cmd, 48, &one) : RA_EDENIED;
        if (r > 0 && one) {                      /* দুটো বসানো একসাথে চললে ফাইল মিশে যেত; প্রসেস শেষে নিজে খোলে */
            char f[300];
            path_of(f, sizeof(f), "/var/lib/rozauth/install.lock");
            lk = open(f, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
            if (lk < 0) r = -errno;
            else if (flock(lk, LOCK_EX | LOCK_NB) < 0) r = RA_ETASKBUSY;
        }
        log_line(names[rq.op], what, r < 0 ? ra_strerror(r) : r ? "started" : "ok");
        if (r > 0) { job_argv = cmd; r = run_job(NULL); }
        else if (r == 0) { reply(0, NULL, 0, 0); reply(0, NULL, 0, 0); }
        if (r < 0) reply(r, NULL, 0, 0);
        return;
    }
    if (rq.op == RA_VERIFY) r = do_verify();
    else if (rq.op == RA_LOGIN) r = do_login(&u);
    else if (rq.op == RA_PASSWD) r = auth_passwd();
    else if (rq.op == RA_SHOWN || rq.op == RA_FACE) r = auth_self();      /* ধাপ ৪২aa */
    else if (rq.op == RA_RUN && (rq.flags & RA_F_DIALOG) && caller) r = ask_window(what);   /* ধাপ ৪২ধ */
    else r = authorize();
    if (r < 0) {
        log_line(names[rq.op], what, ra_strerror(r));
        reply(r, NULL, 0, 0);
        return;
    }
    if (rq.op == RA_RUN || rq.op == RA_LOGIN) {
        log_line(names[rq.op], what, "started");
        ra_wipe((void *)(uintptr_t)S[RA_AUTHPW], strlen(S[RA_AUTHPW]));
        ra_wipe((void *)(uintptr_t)S[RA_USERPW], strlen(S[RA_USERPW]));
        r = run_job(rq.op == RA_LOGIN ? &u : NULL);
        if (r < 0) reply(r, NULL, 0, 0);
        return;
    }
    if (rq.op != RA_VERIFY) {
        lk = lock_file("/etc/.pwd.lock");        /* একসাথে দুজন ফাইল বদলালে একজনেরটা হারাত */
        if (lk < 0) r = -EIO;
        else r = rq.op == RA_ADD ? do_add() : rq.op == RA_DEL ? do_del() : rq.op == RA_TYPE ? do_type() : rq.op == RA_SCREEN ? do_screen() : rq.op == RA_AUTO ? do_auto() :
                 rq.op == RA_SHOWN ? do_shown() : rq.op == RA_FACE ? do_face() : do_passwd();
        if (lk >= 0) close(lk);
    }
    log_line(names[rq.op], what, r < 0 ? ra_strerror(r) : "ok");
    reply(r, NULL, 0, 0);
}

static void who_is_caller(void)
{
    char *b = load("/etc/passwd"), l[1024];
    const char *p = b;
    struct acct a;
    strcpy(caller_name, "?");
    while (b && (p = next_line(p, l, sizeof(l)))) if (parse_acct(l, &a) && a.uid == caller) { strcpy(caller_name, a.name); break; }
    free(b);
}

static void make_dirs(void)
{
    static const char *const dirs[] = { "/etc", "/home", "/var", "/var/log", "/var/lib", "/var/lib/rozauth", NULL };
    char p[300];
    int i;
    for (i = 0; dirs[i]; i++) { path_of(p, sizeof(p), dirs[i]); mkdir(p, i == 5 ? 0700 : 0755); }
    path_of(p, sizeof(p), "/etc/shadow");        /* হাতে বানানো বা পুরোনো কপিও শুধু root-এর */
    if (chown(p, 0, 0) == 0) chmod(p, 0600);
}

/* ---------- ধাপ ৪২ai: ইনস্টলের সময় প্রথম অ্যাকাউন্ট ---------- */
#define MOVE_DIR "/var/lib/rozmove"              /* rozsetup, rozmove আর init-এ একই */

static int setup_check(int admin)                /* do_add-এর নিয়মই, কিন্তু কোনো ডিস্ক ছাড়া: নতুন সিস্টেমে কেউ নেই */
{
    const char *p;
    char *b, l[1024], g[16];
    int bad = 0;
    if (!name_ok(S[RA_USER])) return RA_ENAME;
    if (!full_ok(S[RA_FULL]) || !pw_ok(S[RA_USERPW]) || !pw_ok(S[RA_ADMINPW])) return RA_EPW;
    if (admin && !S[RA_USERPW][0]) return RA_EADMINPW;
    if (!admin && !S[RA_ADMINPW][0]) return RA_ENEEDADMIN;
    if (!(p = b = load("/etc/group"))) return 0;              /* সিস্টেমের গ্রুপের নাম নয়; এখানকার ইউজারদের নাম চলে */
    while (!bad && (p = next_line(p, l, sizeof(l)))) if (is_line(l, S[RA_USER])) { col(l, 2, g, sizeof(g)); bad = atoi(g) < UID_FIRST; }
    free(b);
    return bad ? RA_ENAME : 0;
}

static int setup_work(int autol)
{
    static const char *const sub[] = { "Desktop", "Documents", "Downloads", "Music", "Pictures", "Videos", NULL };
    char p[300], ask[300], t[RA_NAME + 2];
    int i, r;
    make_dirs();
    r = do_add();
    if (r == RA_EEXIST && live_add) r = 0;       /* আগের চালু এখানে মাঝপথে থেমেছিল */
    if (r < 0) return r;
    if (S[RA_ADMINPW][0] && (r = set_pw("root", S[RA_ADMINPW])) < 0) return r;      /* কপিতে আগের একটা থাকলেও এখন লেখাটাই */
    /* প্রথম চালুতে rozmove /home-এর বাকিটা তার ফোল্ডারে নেয় আর পুরোনো পথে (/home/Desktop ...) লিঙ্ক রাখে, rozsetup-এর মতোই */
    for (i = 0; sub[i]; i++) { snprintf(p, sizeof(p), "%s/home/%s", base, sub[i]); mkdir(p, 0755); }
    path_of(p, sizeof(p), MOVE_DIR);
    mkdir(p, 0755);
    snprintf(t, sizeof(t), "%s\n", S[RA_USER]);
    if ((r = store(MOVE_DIR "/ask", t, 0600)) < 0) return r;
    path_of(ask, sizeof(ask), MOVE_DIR "/ask");
    rq.flags = RA_F_ADMIN;                       /* do_screen: চালু */
    if (!autol) S[RA_USER] = "";
    if ((r = do_auto()) < 0 || (r = do_screen()) < 0) { unlink(ask); return r; }
    store(MOVE_DIR "/asked", "1\n", 0600);       /* প্রথম-সেটআপ জানালা আর লাগবে না */
    sync();
    return 0;
}

static int setup_main(const char *dir)
{
    static char b[1024];
    static const int slot[] = { RA_USER, RA_FULL, RA_USERPW, RA_ADMINPW };
    const char *f[6];
    char *p = b;
    size_t n = 0;
    ssize_t k;
    int i, r, admin, check = !strcmp(dir, "-");
    umask(022);
    while (n + 1 < sizeof(b) && (k = read(0, b + n, sizeof(b) - 1 - n)) > 0) n += (size_t)k;
    for (i = 0; i < RA_NSTR; i++) S[i] = "";
    for (i = 0; i < 6; i++) {
        char *e = strchr(p, '\n');
        if (!e) { printf("the account was not given completely\n"); return 1; }
        *e = 0;
        f[i] = p;
        p = e + 1;
    }
    for (i = 0; i < 4; i++) S[slot[i]] = f[i];
    admin = !strcmp(f[4], "administrator");
    if (admin) S[RA_ADMINPW] = "";
    rq.flags = admin ? RA_F_ADMIN : 0;
    strcpy(caller_name, "rozinstall");
    r = (!admin && strcmp(f[4], "standard")) || (strcmp(f[5], "auto") && strcmp(f[5], "ask")) ? RA_EPROTO : setup_check(admin);
    if (r == 0 && !check) {
        setup = 1;
        strcpy(base, dir);
        r = setup_work(!strcmp(f[5], "auto"));
        log_line("setup", f[0], r < 0 ? ra_strerror(r) : "ok");
    }
    if (r < 0) printf("%s\n", ra_strerror(r));
    ra_wipe(b, sizeof(b));
    return r < 0;
}

static int live_main(void)                       /* ধাপ ৪২ak */
{
    int i, r;
    umask(022);
    for (i = 0; i < RA_NSTR; i++) S[i] = "";
    S[RA_USER] = LIVE;
    S[RA_FULL] = "rozOS live";
    rq.flags = RA_F_ADMIN;
    setup = live_add = 1;
    strcpy(caller_name, "init");
    r = setup_work(1);
    if (r >= 0) r = store(LIVE_MARK, "ready\n", 0644);
    log_line("live", LIVE, r < 0 ? ra_strerror(r) : "ok");
    if (r < 0) printf("rozauthd: the live account: %s\n", ra_strerror(r));
    return r < 0;
}

int main(int argc, char **argv)
{
    static struct { pid_t pid; uid_t uid; } kid[MAX_CONN];
    struct sockaddr_un a;
    int s, i, fd;
    if (geteuid() != 0) {
        fprintf(stderr, "rozauthd: only root starts this (init does it)\n");
        return 1;
    }
    if (argc == 3 && !strcmp(argv[1], "--setup") && (!strcmp(argv[2], "-") || (argv[2][0] == '/' && argv[2][1] && strlen(argv[2]) < 80)))
        return setup_main(argv[2]);              /* ধাপ ৪২ai */
    if ((argc == 2 || (argc == 3 && argv[2][0] == '/' && strlen(argv[2]) < 80)) && !strcmp(argv[1], "--live")) {      /* ধাপ ৪২ak */
        if (argc == 3) strcpy(base, argv[2]);
        return live_main();
    }
    if (argc == 3 && !strcmp(argv[1], "--test") && argv[2][0] == '/' && strlen(argv[2]) < 80) strcpy(base, argv[2]);
    else if (argc != 1) {
        fprintf(stderr, "usage: rozauthd [--test DIR | --setup DIR | --live [DIR]]\n");
        return 1;
    }
    while ((fd = open("/dev/null", O_RDWR)) >= 0 && fd < 3) { }     /* 0-2 সবসময় খোলা: পাওয়া fd ৩ থেকে */
    if (fd > 2) close(fd);
    umask(022);
    make_dirs();
    mutes = (struct mute_ent *)mmap(NULL, sizeof(*mutes) * MUTES, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);   /* ৪২ধ */
    if (mutes == (struct mute_ent *)MAP_FAILED) return 1;
    tries = (struct try_ent *)mmap(NULL, sizeof(*tries) * TRIES, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    if (tries == (struct try_ent *)MAP_FAILED) return 1;
    s = socket(AF_UNIX, SOCK_STREAM, 0);
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    if (base[0]) snprintf(a.sun_path, sizeof(a.sun_path), "%s/sock", base);
    else strcpy(a.sun_path, RA_SOCK);
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(s, 16) < 0) {
        fprintf(stderr, "rozauthd: %s: %s\n", a.sun_path, strerror(errno));
        return 2;
    }
    fcntl(s, F_SETFD, FD_CLOEXEC);
    set_sigs(SIG_IGN);
    for (;;) {
        struct pollfd f;
        struct ucred u;
        socklen_t l = sizeof(u);
        int n = 0, mine = 0, slot = -1;
        pid_t c;
        f.fd = s; f.events = POLLIN; f.revents = 0;
        i = poll(&f, 1, 1000);
        while ((c = waitpid(-1, NULL, WNOHANG)) > 0) for (n = 0; n < MAX_CONN; n++) if (kid[n].pid == c) kid[n].pid = 0;
        if (i <= 0) continue;
        conn = accept(s, NULL, NULL);
        if (conn < 0) continue;
        fcntl(conn, F_SETFD, FD_CLOEXEC);
        if (getsockopt(conn, SOL_SOCKET, SO_PEERCRED, &u, &l) < 0) { close(conn); continue; }
        for (i = n = 0; i < MAX_CONN; i++) {
            if (!kid[i].pid) slot = i;
            else { n++; mine += kid[i].uid == u.uid; }
        }
        if (slot < 0 || (u.uid && (mine >= PER_UID || n > MAX_CONN - 16))) { close(conn); continue; }   /* root-এর জন্য জায়গা থাকে */
        c = fork();
        if (c == 0) {
            close(s);
            caller = u.uid;
            caller_pid = u.pid;
            who_is_caller();
            serve();
            _exit(0);
        }
        if (c > 0) { kid[slot].pid = c; kid[slot].uid = u.uid; }
        close(conn);
    }
}
