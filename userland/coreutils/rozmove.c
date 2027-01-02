/* rozOS — rozmove: পুরোনো ফাইল (/home/Desktop, /home/.config ...) একজনের নিজের ফোল্ডারে (ধাপ ৪২ফ; help rozsetup)
 *
 * init (root) চালায়, চালুর একদম শুরুতে, কোনো প্রোগ্রাম বা সার্ভিসের আগে। কখন: rozsetup /var/lib/rozmove/ask-এ নাম লিখলে, আগেরবার
 * মাঝপথে থামলে (list), বা মাঝে root ডেস্কটপ চলে থাকলে (root-used: root-এর বানানো ফাইলের মালিকানা ফেরানো)।
 *
 *   ১. /home-এর যা যা root-এর, তার তালিকা  →  /var/lib/rozmove/list (fsync)
 *   ২. প্রতিটা: rename /home/X → /home/NAME/X, তারপর symlink /home/X → NAME/X (প্যাকেজে বাঁধা /home/X পথও চলে)
 *   ৩. ভেতরের root-এর সবকিছু NAME-এর; বাইরে যাওয়া আপেক্ষিক symlink পুরো পথে
 *   ৪. owner-এ নাম, তালিকা মোছা
 * প্রতিটা ধাপ আবার চালানো যায়: তালিকা ধরে যেটা হয়ে গেছে সেটা বাদ, তাই যেকোনো জায়গায় বিদ্যুৎ গেলেও পরের চালুতে বাকিটা।
 * কিছু মোছে না, কিছুর ওপরে লেখে না: একই নাম দুই জায়গায় থাকলে পুরোনোটা "নাম (old)" হয়ে পাশে।
 *
 *   rozmove --test DIR NAME UID [N]    systest: DIR-কে "/" ধরে; N বার বদলের পরে থেমে যায় (বিদ্যুৎ যাওয়ার নকল) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <dirent.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <rozos.h>

#define PMAX 2048
static char home[200], state[200], user[64];
static uid_t uid;
static gid_t gid;
static int first;                               /* আগে কখনো সরানো হয়নি: symlink ঠিক করা শুধু তখনই */
static long stop_at = -1, nmoved, nclash, nowned, nleft, nlinks;

static void changed(void) { if (stop_at >= 0 && stop_at-- == 0) _exit(9); }
static void left(const char *p, const char *why) { nleft++; printf("rozmove: left where it is: %s (%s)\n", p, why); }

static int join(char *o, const char *a, const char *b)
{
    if (snprintf(o, PMAX, "%s/%s", a, b) < PMAX) return 0;
    left(b, "the path is too long");
    return -1;
}

static void names_free(char **v) { size_t i; for (i = 0; v && v[i]; i++) free(v[i]); free(v); }

/* নামগুলো একসাথে পড়া (চলতে চলতে বদলালে readdir গুলিয়ে যায়); NULL-এ শেষ। পুরোটা পড়া না গেলে NULL, errno-তে কারণ (ধাপ ৪২ap) */
static char **names(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    char **v = NULL, **w;
    size_t n = 0, cap = 0;
    if (!d) return NULL;
    for (;;) {
        errno = 0;
        e = readdir(d);
        if (!e && errno) {
            int err = errno;
            closedir(d);
            if (v) { v[n] = NULL; names_free(v); }
            errno = err;
            return NULL;
        }
        if (e && (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))) continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 64;
            if (!(w = (char **)realloc(v, cap * sizeof(*v)))) { closedir(d); return NULL; }     /* ফাঁস হলেও ক্ষতি নেই: এখনই শেষ */
            v = w;
        }
        v[n] = e ? strdup(e->d_name) : NULL;
        if (!v[n++]) break;
    }
    closedir(d);
    return v;
}

static int sync_dir(const char *p)
{
    int fd = open(p, O_RDONLY), r;
    if (fd < 0) return -1;
    r = fsync(fd);
    close(fd);
    return r;
}

/* ---------- মোছা-রোধী (chattr +i): লক করা ফোল্ডার NAME.rozlock ---------- */
/* কার্নেল এগুলোর নাম বা মালিক বদলাতে দেয় না। তাই একটু সময়ের জন্য খোলা, আর inode নম্বর state/locked-এ আগে লেখা (fsync):
 * মাঝপথে বিদ্যুৎ গেলেও পরের চালু আবার মোছা-রোধী করে */
static ino_t *lk;
static size_t nlk;
static int is_lk(ino_t ino) { size_t i; for (i = 0; i < nlk; i++) if (lk[i] == ino) return 1; return 0; }
static int add_lk(ino_t ino)
{
    ino_t *n = (ino_t *)realloc(lk, (nlk + 1) * sizeof(*n));
    if (!n) return -1;
    (lk = n)[nlk++] = ino;
    return 0;
}
static void load_lk(void)
{
    char p[PMAX];
    unsigned long v;
    FILE *f;
    if (join(p, state, "locked") || !(f = fopen(p, "r"))) return;
    while (fscanf(f, "%lu", &v) == 1) if (!is_lk((ino_t)v)) add_lk((ino_t)v);
    fclose(f);
}
static int protect(const char *p, int on)        /* 1 = বদলেছে, 0 = আগেই তেমন, -1 = হয়নি */
{
    int fd = open(p, O_RDONLY | O_NOFOLLOW | O_NONBLOCK), fl = 0, r = -1;
    if (fd < 0) return -1;
    if (ioctl(fd, FS_IOC_GETFLAGS, &fl) == 0) {
        if (!(fl & FS_IMMUTABLE_FL) == !on) r = 0;
        else { fl ^= FS_IMMUTABLE_FL; r = ioctl(fd, FS_IOC_SETFLAGS, &fl) < 0 ? -1 : 1; }
    }
    close(fd);
    if (r == 1) changed();
    return r;
}
static int unprotect(const char *p)              /* 1 = মোছা-রোধী ছিল, এখন খোলা */
{
    struct stat st;
    char l[PMAX];
    int fd, fl = 0, r = 0;
    FILE *f;
    if (lstat(p, &st) < 0 || (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode)) || (fd = open(p, O_RDONLY | O_NOFOLLOW)) < 0) return 0;
    if (ioctl(fd, FS_IOC_GETFLAGS, &fl) < 0) fl = 0;
    close(fd);
    if (!(fl & FS_IMMUTABLE_FL)) return 0;
    if (!is_lk(st.st_ino)) {
        if (join(l, state, "locked") || !(f = fopen(l, "a"))) return 0;
        r = fprintf(f, "%lu\n", (unsigned long)st.st_ino) < 0 || fflush(f) || fsync(fileno(f));
        r |= fclose(f);
        if (r || sync_dir(state) < 0 || add_lk(st.st_ino)) return 0;
        changed();
    }
    return protect(p, 0) == 1;
}

/* ---------- একটা জিনিস সরানো ---------- */
static int free_name(char *to)                   /* to আছে: "a.txt" → "a (old).txt", "a (old 2).txt" ... */
{
    char b[PMAX], *base = strrchr(to, '/') + 1, *dot;
    struct stat st;
    int i;
    strcpy(b, to);
    dot = strrchr(b + (base - to), '.');
    if (dot && dot != b + (base - to)) *dot++ = 0;
    else dot = NULL;
    for (i = 1; i < 1000; i++) {
        char num[16] = "";
        if (i > 1) snprintf(num, sizeof(num), " %d", i);
        if (snprintf(to, PMAX, "%s (old%s)%s%s", b, num, dot ? "." : "", dot ? dot : "") >= PMAX) return -1;
        if (lstat(to, &st) < 0) return errno == ENOENT ? 0 : -1;
    }
    return -1;
}

static int move(const char *from, const char *to)        /* 0 = from আর নেই */
{
    struct stat a, b;
    char f[PMAX], t[PMAX], **v;
    int i, bad = 0;
    if (lstat(from, &a) < 0) return errno == ENOENT ? 0 : -1;
    if (lstat(to, &b) == 0) {
        if (S_ISDIR(a.st_mode) && S_ISDIR(b.st_mode)) {
            if (rmdir(to) == 0) changed();       /* নতুন অ্যাকাউন্টের ফাঁকা Desktop ইত্যাদি */
            else {
                if (!(v = names(from))) { left(from, "cannot read it"); return -1; }
                for (i = 0; v[i]; i++) if (join(f, from, v[i]) || join(t, to, v[i]) || move(f, t)) bad = 1;
                names_free(v);
                if (bad || rmdir(from) < 0) return -1;
                changed();
                return 0;
            }
        } else {
            snprintf(t, sizeof(t), "%s", to);
            if (free_name(t)) { left(from, "no free name"); return -1; }
            nclash++;
            to = t;
        }
    } else if (errno != ENOENT) return -1;
    if (rename(from, to) < 0) {
        int e = errno, u = e == EPERM && unprotect(from);
        if (!u || rename(from, to) < 0) {
            left(from, strerror(e));
            if (u) protect(from, 1);
            return -1;
        }
    }
    nmoved++;
    changed();
    return 0;
}

static void move_top(const char *n)
{
    char from[PMAX], to[PMAX], link[PMAX], cur[PMAX];
    struct stat st;
    ssize_t k;
    if (join(from, home, n) || snprintf(to, sizeof(to), "%s/%s/%s", home, user, n) >= PMAX || snprintf(link, sizeof(link), "%s/%s", user, n) >= PMAX) return;
    if (lstat(from, &st) == 0) {
        if (S_ISLNK(st.st_mode)) {
            k = readlink(from, cur, sizeof(cur) - 1);
            cur[k > 0 ? k : 0] = 0;
            if (strcmp(cur, link)) left(from, "it is a link");
            return;
        }
        if (move(from, to)) return;
    }
    if (lstat(to, &st) < 0) return;              /* একই নামে সরেনি (যেমন "x (old)"): তাহলেও আসল নাম আছে, নইলে কিছুই ছিল না */
    if (symlink(link, from) < 0) printf("rozmove: %s: no link: %s\n", from, strerror(errno));
    else { if (lchown(from, 0, 0) < 0) { } nlinks++; changed(); }
}

/* ---------- মালিকানা ---------- */
/* একাধিক নামের ফাইল (hard link): সব নাম এই ফোল্ডারেই থাকলে তবে মালিক বদলায়, নইলে বাইরের কোনো সিস্টেম ফাইলও তার হয়ে যেত */
static struct seen { ino_t ino; unsigned n; } *seen;
static size_t nseen, cseen;
static unsigned see(ino_t ino, int add)
{
    size_t i;
    for (i = 0; i < nseen; i++) if (seen[i].ino == ino) return add ? ++seen[i].n : seen[i].n;
    if (!add) return 0;
    if (nseen == cseen) {
        struct seen *s = (struct seen *)realloc(seen, (cseen = cseen ? cseen * 2 : 256) * sizeof(*seen));
        if (!s) { cseen = nseen; return 0; }
        seen = s;
    }
    seen[nseen].ino = ino;
    seen[nseen].n = 1;
    return seen[nseen++].n;
}

/* আপেক্ষিক symlink যেটা /home-এর বাইরে যেত ("../../usr/x"): এক ধাপ নিচে নামায় ভুল জায়গায় যেত, তাই পুরো পথ। depth = /home/NAME থেকে কত নিচে */
static void fix_link(const char *p, int depth)
{
    char t[PMAX], n[PMAX], tmp[PMAX];
    const char *s = t;
    int up = 0;
    ssize_t k = readlink(p, t, sizeof(t) - 1);
    if (k <= 0) return;
    t[k] = 0;
    while (!strncmp(s, "../", 3) || !strcmp(s, "..")) { up++; s += s[2] ? 3 : 2; while (*s == '/') s++; }
    if (up < depth) return;                      /* /home-এর ভেতরেই ছিল: সবাই একসাথে নেমেছে, পথ একই */
    if (snprintf(n, sizeof(n), "/%s", s) >= PMAX || snprintf(tmp, sizeof(tmp), "%s.rozmove", p) >= PMAX) return;
    unlink(tmp);
    if (symlink(n, tmp) < 0) return;
    if (lchown(tmp, uid, gid) < 0 || rename(tmp, p) < 0) { unlink(tmp); return; }
    changed();
}

static void own(const char *p, int depth, int pass, dev_t dev);
static void own1(const char *p, int depth, int pass, dev_t dev)
{
    struct stat st;
    char f[PMAX], **v;
    int i;
    if (lstat(p, &st) < 0 || st.st_dev != dev) return;
    if (S_ISDIR(st.st_mode)) {
        if ((v = names(p))) for (i = 0; v[i]; i++) if (!join(f, p, v[i])) own(f, depth + 1, pass, dev);
        if (!v && pass == 2) { nleft++; printf("rozmove: %s: %s\n", p, strerror(errno)); }
        names_free(v);
    } else if (st.st_nlink > 1) {
        if (pass == 1) { see(st.st_ino, 1); return; }
        if (see(st.st_ino, 0) != st.st_nlink) return;
    }
    if (pass == 1) return;
    if (first && st.st_uid == 0 && S_ISLNK(st.st_mode)) fix_link(p, depth);
    if (lstat(p, &st) < 0 || st.st_uid != 0) return;
    if (lchown(p, uid, gid) < 0 && !(errno == EPERM && unprotect(p) && lchown(p, uid, gid) == 0)) {
        nleft++;
        printf("rozmove: %s: %s\n", p, strerror(errno));
        return;
    }
    if (++nowned % 5000 == 0) { printf("rozmove: %ld files...\n", nowned); fflush(stdout); }
    changed();
}

static void own(const char *p, int depth, int pass, dev_t dev)
{
    struct stat st;
    own1(p, depth, pass, dev);
    if (pass == 2 && nlk && lstat(p, &st) == 0 && st.st_dev == dev && (S_ISREG(st.st_mode) || S_ISDIR(st.st_mode)) && is_lk(st.st_ino) && protect(p, 1) < 0)
        printf("rozmove: %s: can be deleted now (chattr +i failed)\n", p);
}

/* ---------- তালিকা ---------- */
static int make_list(const char *list)
{
    char p[PMAX], tmp[PMAX], **v = names(home);
    struct stat st;
    FILE *f;
    int i, r;
    if (!v) printf("rozmove: cannot read %s: %s - nothing moved (help logs)\n", home, strerror(errno));   /* ধাপ ৪২ap: পরের চালুতে আবার চেষ্টা */
    if (!v || join(tmp, state, "list.new") || !(f = fopen(tmp, "w"))) return -1;
    for (i = 0; v[i]; i++) {
        if (!strcmp(v[i], user) || !strcmp(v[i], "Public") || !strcmp(v[i], ".keep") || !strcmp(v[i], "lost+found")) continue;
        if (join(p, home, v[i]) || lstat(p, &st) < 0) continue;
        if (st.st_uid != 0) continue;            /* আরেকজনের ফোল্ডার, বা মোছা অ্যাকাউন্টের রেখে দেওয়াটা */
        if (S_ISLNK(st.st_mode)) {               /* আগেই সরানো; লক্ষ্য না থাকলে (অ্যাকাউন্ট ফাইলসহ মোছা) বাদ */
            if (stat(p, &st) < 0) {
                char t[PMAX];
                ssize_t k = readlink(p, t, sizeof(t) - 1);
                t[k > 0 ? k : 0] = 0;
                if (strchr(t, '/') && !strcmp(strchr(t, '/') + 1, v[i])) unlink(p);
            }
            continue;
        }
        fwrite(v[i], 1, strlen(v[i]) + 1, f);    /* '\0' দিয়ে আলাদা: নামে নতুন লাইনও থাকতে পারে */
    }
    names_free(v);
    r = fflush(f) || ferror(f) || fsync(fileno(f));
    r |= fclose(f);
    if (r || rename(tmp, list) < 0) return -1;
    return sync_dir(state);
}

static int work(void)
{
    char list[PMAX], owner[PMAX], p[PMAX], n[300];
    struct stat st;
    FILE *f;
    size_t k = 0;
    int c;
    if (join(list, state, "list") || join(owner, state, "owner") || join(p, home, user)) return 1;
    if (lstat(p, &st) < 0 || !S_ISDIR(st.st_mode) || st.st_uid != uid) { printf("rozmove: %s is not the folder of %s\n", p, user); return 1; }
    if (lstat(list, &st) < 0 && make_list(list)) { printf("rozmove: cannot write %s: %s\n", list, strerror(errno)); return 1; }
    first = lstat(owner, &st) < 0;
    load_lk();
    changed();
    if (!(f = fopen(list, "r"))) return 1;
    while ((c = fgetc(f)) != EOF) {
        if (k < sizeof(n)) n[k++] = (char)c;
        if (c) continue;
        if (n[k - 1] == 0 && n[0]) move_top(n);
        k = 0;
    }
    fclose(f);
    sync();
    if (lstat(p, &st) == 0) { own(p, 0, 1, st.st_dev); own(p, 0, 2, st.st_dev); }
    sync();
    if (first) {
        if (!(f = fopen(owner, "w"))) return 1;
        fprintf(f, "%s\n", user);
        fflush(f);
        fsync(fileno(f));
        fclose(f);
        sync_dir(state);
        changed();
    }
    join(p, state, "locked"); if (unlink(p) == 0) changed();
    join(p, state, "ask"); if (unlink(p) == 0) changed();
    join(p, state, "root-used"); if (unlink(p) == 0) changed();
    unlink(list);                                /* সবার শেষে: এটা থাকা মানে কাজ বাকি */
    sync();
    printf("rozmove: %ld moved, %ld kept twice as \"(old)\", %ld links, %ld files given to %s, %ld left\n", nmoved, nclash, nlinks, nowned, user, nleft);
    return 0;
}

int main(int argc, char **argv)
{
    char p[PMAX];
    struct passwd *w;
    FILE *f;
    if (geteuid() != 0) { fprintf(stderr, "rozmove: init runs this at the start (help rozsetup)\n"); return 1; }
    if (argc >= 5 && !strcmp(argv[1], "--test")) {
        snprintf(home, sizeof(home), "%s/home", argv[2]);
        snprintf(state, sizeof(state), "%s/state", argv[2]);
        snprintf(user, sizeof(user), "%s", argv[3]);
        uid = gid = (uid_t)atoi(argv[4]);
        if (argc > 5) stop_at = atol(argv[5]);
        return work();
    }
    if (argc != 1 || getppid() != 1) { fprintf(stderr, "rozmove: init runs this at the start (help rozsetup)\n"); return 2; }
    strcpy(home, "/home");
    strcpy(state, "/var/lib/rozmove");
    join(p, state, "ask");
    if (!(f = fopen(p, "r"))) { join(p, state, "owner"); f = fopen(p, "r"); }
    if (!f || !fgets(user, sizeof(user), f)) return 1;
    fclose(f);
    user[strcspn(user, "\r\n")] = 0;
    if (!user[0] || strchr(user, '/') || !(w = getpwnam(user)) || w->pw_uid < 1000) {
        char **v = names(home), t[PMAX];
        int i;
        for (i = 0; v && v[i]; i++) {            /* অ্যাকাউন্ট আর নেই: কোথাও না যাওয়া symlink বাদ, বাকি যেমন আছে */
            struct stat st;
            ssize_t k;
            if (join(p, home, v[i]) || lstat(p, &st) < 0 || !S_ISLNK(st.st_mode) || stat(p, &st) == 0) continue;
            k = readlink(p, t, sizeof(t) - 1);
            t[k > 0 ? k : 0] = 0;
            if (!strncmp(t, user, strlen(user)) && t[strlen(user)] == '/') unlink(p);
        }
        join(p, state, "ask"); unlink(p);
        join(p, state, "root-used"); unlink(p);
        join(p, state, "list"); unlink(p);
        printf("rozmove: there is no account %s - nothing moved\n", user);
        return 1;
    }
    uid = w->pw_uid;
    gid = w->pw_gid;
    printf("rozmove: putting the files of /home into /home/%s (do not switch off; if the power goes, the next start goes on)\n", user);
    fflush(stdout);
    return work();
}
