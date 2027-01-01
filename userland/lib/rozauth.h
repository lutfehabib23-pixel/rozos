/* rozOS — rozauth.h: rozauthd-এর সাথে কথা (ধাপ ৪২ণ)
 *
 * rozauthd = একমাত্র root সার্ভিস যে পাসওয়ার্ড দেখে, অ্যাকাউন্ট বদলায় আর পুরো ক্ষমতা দেয় (setuid/sudo নেই)।
 * দুই দিকই SO_PEERCRED দেখে: সার্ভিস জানে কে চাইছে, আর এখানে দেখা হয় ওপাশে সত্যিই root কিনা — তা না হলে
 * কেউ একই নামে নকল সার্ভিস খুলে পাসওয়ার্ড নিতে পারত।
 *
 * অনুরোধ: struct ra_req, তারপর len বাইট = '\0'-শেষ লেখা পরপর (RA_AUTH ... RA_NSTR, তারপর argv)।
 * উত্তর:  struct ra_rep, তারপর len বাইট লেখা। RUN/LOGIN: প্রথমে 0 (চালু হলো), শেষ হলে আরেকটা (status)।
 * সব static — user, runas, login, systest (পরে লগইন স্ক্রিন, লক, Settings) এটাই include করে। */
#ifndef ROZAUTH_H
#define ROZAUTH_H

#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <rozwm_proto.h>                         /* ROZWM_SOCKET */

#define RA_SOCK    "/run/rozauthd"               /* কার্নেল: /run/ নামে শুধু root bind করে */
#define RA_MAGIC   0x31415A52u                   /* "RZA1" */
#define RA_MAX     98304                         /* একটা অনুরোধ বা উত্তরের লেখা */
#define RA_NAME    20                            /* নামের অক্ষর (Windows-এর মতো) */
#define RA_PW      127
#define RA_ADMIN   "admin"                       /* আলাদা admin পাসওয়ার্ড; এই নামে অ্যাকাউন্ট হয় না */

enum { RA_LIST = 1, RA_ADD, RA_DEL, RA_PASSWD, RA_TYPE, RA_VERIFY, RA_RUN, RA_LOGIN, RA_TASK,
       RA_SCREEN,
       RA_AUTO,
       RA_SHOWN, RA_FACE };                                /* ধাপ ৪২প: লগইন পর্দা চালু (RA_F_ADMIN) বা বন্ধ; ধাপ ৪২ফ: চালুতে নিজে নিজে ঢোকে USER ("" = কেউ না) — দুটোই Administrator */
/* RA_TASK (ধাপ ৪২দ): বাঁধা তালিকার কাজ, পাসওয়ার্ড ছাড়াই — rozauthd.c-র task_plan দেখো। argv = কাজের নাম আর তথ্য;
 * কমান্ড নিজে নয়: কী চলবে তা সার্ভিস ঠিক করে */
/* লেখার ঘর: কার পাসওয়ার্ডে অনুমতি, সেটা; কোন অ্যাকাউন্ট, তার নতুন/নিজের পাসওয়ার্ড; পুরো নাম;
 * প্রথম Standard অ্যাকাউন্টের সাথে admin পাসওয়ার্ড; TERM */
enum { RA_AUTH, RA_AUTHPW, RA_USER, RA_USERPW, RA_FULL, RA_ADMINPW, RA_TERM, RA_NSTR };

/* ধাপ ৪২aa: RA_SHOWN = দেখানোর নাম (RA_FULL), RA_FACE = ছবি (RA_FULL = ra_face_pack-এর লেখা, "" = মোছা); নিজেরটা পাসওয়ার্ড ছাড়া, অন্যেরটা
 * Administrator। ছবি সবসময় একই মাপের কাঁচা RGB: ইউজারের প্রোগ্রাম নিজে তার ছবির ফাইল খুলে এই রূপে আনে, root কখনো ছবির ফাইল খোলে না।
 * জমা থাকে RA_FACES/NAME-এ: "RZFACE1\n" + RA_FACE_RGB বাইট; মাপ না মিললে নেই ধরা */
#define RA_FACES    "/var/lib/rozfaces"
#define RA_FACE_N   128
#define RA_FACE_RGB (RA_FACE_N * RA_FACE_N * 3)
#define RA_FACE_TXT (RA_FACE_RGB / 3 * 4)
#define RA_FACE_MAGIC "RZFACE1\n"

static inline void ra_face_pack(const unsigned char *rgb, char *t)      /* ৩ বাইট = ৪ অক্ষর ('0' + ৬ বিট); t: RA_FACE_TXT + 1 */
{
    int i;
    for (i = 0; i < RA_FACE_RGB; i += 3, t += 4) {
        unsigned v = (unsigned)rgb[i] << 16 | (unsigned)rgb[i + 1] << 8 | rgb[i + 2];
        t[0] = (char)('0' + (v >> 18)); t[1] = (char)('0' + (v >> 12 & 63)); t[2] = (char)('0' + (v >> 6 & 63)); t[3] = (char)('0' + (v & 63));
    }
    *t = 0;
}
static inline int ra_face_unpack(const char *t, unsigned char *rgb)     /* 0 = ঠিক */
{
    int i, k;
    if (strlen(t) != RA_FACE_TXT) return -1;
    for (i = 0; i < RA_FACE_RGB; i += 3, t += 4) {
        unsigned v = 0;
        for (k = 0; k < 4; k++) { if (t[k] < '0' || t[k] > '0' + 63) return -1; v = v << 6 | (unsigned)(t[k] - '0'); }
        rgb[i] = (unsigned char)(v >> 16); rgb[i + 1] = (unsigned char)(v >> 8); rgb[i + 2] = (unsigned char)v;
    }
    return 0;
}

#define RA_F_ADMIN 1                             /* ADD, TYPE: Administrator (না থাকলে Standard) */
#define RA_F_FILES 2                             /* DEL: ফাইলও */
#define RA_F_FG    4                             /* RUN, LOGIN: টার্মিনালের সামনের কাজ */
#define RA_F_DIALOG 8                            /* RUN (ধাপ ৪২ধ): অনুরোধে পাসওয়ার্ড নেই — অনুমতির জানালা (rozconsent) জিজ্ঞেস করবে */

struct ra_req { uint32_t magic, op, flags, len; };
struct ra_rep { uint32_t magic; int32_t code; uint32_t len; int32_t status; };

/* code: 0 = ঠিক, < 0 = -errno, বা নিচের একটা */
enum {
    RA_EWRONG = -1000, RA_EDENIED = -1001, RA_ENOUSER = -1002, RA_EEXIST = -1003, RA_ENAME = -1004,
    RA_ENEEDADMIN = -1005, RA_ELASTADMIN = -1006, RA_EADMINPW = -1007, RA_EBUSY = -1008, RA_EHOME = -1009,
    RA_EFULL = -1010, RA_EFAKE = -1011, RA_ENOCRYPTO = -1012, RA_EBLANK = -1013, RA_EPROTO = -1014,
    RA_ENOSERVICE = -1015, RA_EPW = -1016, RA_ETASK = -1017, RA_ETASKBUSY = -1018,
    RA_ENO = -1019, RA_ENODESK = -1020, RA_EMUTED = -1021, RA_EASKING = -1022,
    RA_ENOACCT = -1023, RA_EDESKUP = -1024, RA_EFACE = -1025
};

static inline const char *ra_strerror(int c)
{
    switch (c) {
    case 0:             return "ok";
    case RA_EWRONG:     return "wrong password";
    case RA_EDENIED:    return "only an administrator can do that";
    case RA_ENOUSER:    return "no such account";
    case RA_EEXIST:     return "that name is already used";
    case RA_ENAME:      return "a name is 1-20 of a-z 0-9 _ - and starts with a letter (some names are reserved)";
    case RA_ENEEDADMIN: return "without an Administrator account an admin password is needed";
    case RA_ELASTADMIN: return "this is the last administrator - make another one or set an admin password first (user password admin)";
    case RA_EADMINPW:   return "an Administrator needs a password";
    case RA_EBUSY:      return "programs of that user are still running";
    case RA_EHOME:      return "a folder with that name is already in /home";
    case RA_EFULL:      return "too many accounts";
    case RA_EFAKE:      return "the program answering is not the rozOS account service - not sending it a password";
    case RA_ENOCRYPTO:  return "this rozOS was built without BearSSL, so there are no passwords";
    case RA_EBLANK:     return "an account without a password can only sign in on the login screen";
    case RA_ENOSERVICE: return "the account service (rozauthd) is not running";
    case RA_EPW:        return "a password has at most 127 bytes and no line breaks; a full name at most 120 and no ':' or ','";
    case RA_ETASK:      return "that is not a job a Standard user can ask for";
    case RA_ETASKBUSY:  return "another installation is running - try again when it is done";
    case RA_ENO:        return "the answer was No";
    case RA_ENODESK:    return "the permission window needs your own desktop - in a terminal use: runas COMMAND";
    case RA_EMUTED:     return "the answer was No several times - this program may ask again in a few minutes";
    case RA_EASKING:    return "another permission window is open";
    case RA_ENOACCT:    return "make an account first: user add NAME";
    case RA_EDESKUP:    return "the desktop is already running";
    case RA_EFACE:      return "that is not a picture in the form the account service takes";
    case RA_EPROTO:     return "the account service gave a strange answer";
    }
    return c < 0 && c > -1000 ? strerror(-c) : "unknown error";
}

static inline void ra_wipe(void *p, size_t n) { volatile char *c = (volatile char *)p; while (n--) *c++ = 0; }

static inline int ra_full_read(int fd, void *buf, size_t n)
{
    char *p = (char *)buf;
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        p += r; n -= (size_t)r;
    }
    return 0;
}
static inline int ra_full_send(int fd, const void *buf, size_t n)
{
    const char *p = (const char *)buf;
    while (n) {
        ssize_t r = send(fd, p, n, MSG_NOSIGNAL);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        p += r; n -= (size_t)r;
    }
    return 0;
}

static inline int ra_connect(const char *sock)
{
    struct sockaddr_un a;
    struct ucred u;
    socklen_t l = sizeof(u);
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -errno;
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    snprintf(a.sun_path, sizeof(a.sun_path), "%s", sock ? sock : RA_SOCK);
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0) { close(fd); return RA_ENOSERVICE; }
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &u, &l) < 0 || u.uid != 0) { close(fd); return RA_EFAKE; }
    return fd;
}

/* ধাপ ৪২ধ: ডেস্কটপে এখন কে (rozwm-এর socket-এর মালিক, কার্নেলের কথা); ডেস্কটপ না চললে -1 */
static inline long ra_desk_uid(void)
{
    struct sockaddr_un a;
    struct ucred u;
    socklen_t l = sizeof(u);
    long r = -1;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    strcpy(a.sun_path, ROZWM_SOCKET);
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0 && getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &u, &l) == 0) r = (long)u.uid;
    close(fd);
    return r;
}

/* একটা উত্তর; লেখা out-এ (জায়গা কম হলে কাটা) */
static inline int ra_reply(int fd, char *out, size_t size, int *status)
{
    struct ra_rep r;
    char c;
    size_t i;
    if (ra_full_read(fd, &r, sizeof(r)) < 0 || r.magic != RA_MAGIC || r.len > RA_MAX) return RA_EPROTO;
    for (i = 0; i < r.len; i++) {
        if (ra_full_read(fd, &c, 1) < 0) return RA_EPROTO;
        if (out && i + 1 < size) out[i] = c;
    }
    if (out && size) out[r.len < size ? r.len : size - 1] = 0;
    if (status) *status = r.status;
    return r.code;
}

/* অনুরোধ পাঠানো; fds = stdin, stdout, stderr, চলতি ফোল্ডার (RUN, LOGIN)। ফেরত খোলা socket বা ভুল */
static inline int ra_send(const char *sock, int op, unsigned flags, const char *const s[RA_NSTR], char *const argv[], const int fds[4])
{
    struct ra_req q;
    struct msghdr m;
    struct iovec v;
    union { struct cmsghdr h; char b[CMSG_SPACE(4 * sizeof(int))]; } c;
    char *b = (char *)malloc(RA_MAX);
    size_t n = 0, l;
    int i, fd = -ENOMEM, r;
    if (!b) return fd;
    for (i = 0; i < RA_NSTR || (argv && argv[i - RA_NSTR]); i++) {
        const char *t = i < RA_NSTR ? (s[i] ? s[i] : "") : argv[i - RA_NSTR];
        l = strlen(t) + 1;
        if (n + l > RA_MAX) { fd = -E2BIG; goto out; }
        memcpy(b + n, t, l);
        n += l;
    }
    if ((fd = ra_connect(sock)) < 0) goto out;
    q.magic = RA_MAGIC; q.op = (uint32_t)op; q.flags = flags; q.len = (uint32_t)n;
    memset(&m, 0, sizeof(m));
    v.iov_base = &q; v.iov_len = sizeof(q);
    m.msg_iov = &v; m.msg_iovlen = 1;
    if (fds) {
        memset(&c, 0, sizeof(c));
        m.msg_control = &c; m.msg_controllen = sizeof(c.b);
        c.h.cmsg_len = CMSG_LEN(4 * sizeof(int));
        c.h.cmsg_level = SOL_SOCKET; c.h.cmsg_type = SCM_RIGHTS;
        memcpy(CMSG_DATA(&c.h), fds, 4 * sizeof(int));
    }
    r = (int)sendmsg(fd, &m, MSG_NOSIGNAL);
    if (r != (int)sizeof(q) || ra_full_send(fd, b, n) < 0) { close(fd); fd = RA_EPROTO; }
out:
    ra_wipe(b, RA_MAX);
    free(b);
    return fd;
}

static inline int ra_call(const char *sock, int op, unsigned flags, const char *const s[RA_NSTR], char *out, size_t size)
{
    int fd = ra_send(sock, op, flags, s, NULL, NULL), r;
    if (fd < 0) return fd;
    r = ra_reply(fd, out, size, NULL);
    close(fd);
    return r;
}

/* RUN বা LOGIN: চালানো আর শেষ পর্যন্ত অপেক্ষা। 0 = চলেছে, *status = exit code (signal হলে 128+n) */
static inline int ra_run_fl(const char *sock, int op, unsigned fl, const char *const s[RA_NSTR], char *const argv[], const int io[3], int *status)
{
    int fds[4], fd, r, fg = -1, i;
    for (i = 0; i < 3; i++) {
        fds[i] = io[i];
        if (fg < 0 && isatty(io[i]) && tcgetpgrp(io[i]) == getpgrp()) { fg = io[i]; fl |= RA_F_FG; }
    }
    fds[3] = open(".", O_RDONLY | O_CLOEXEC);
    if (fds[3] < 0) fds[3] = open("/", O_RDONLY | O_CLOEXEC);
    if (fds[3] < 0) return -errno;
    fd = ra_send(sock, op, fl, s, argv, fds);
    close(fds[3]);
    if (fd < 0) return fd;
    r = ra_reply(fd, NULL, 0, NULL);
    if (r == 0) {
        r = ra_reply(fd, NULL, 0, status);
        if (fg >= 0) tcsetpgrp(fg, getpgrp());   /* টার্মিনাল আবার নিজের */
    }
    close(fd);
    return r;
}

static inline int ra_run(const char *sock, int op, const char *const s[RA_NSTR], char *const argv[], const int io[3], int *status)
{
    return ra_run_fl(sock, op, 0, s, argv, io, status);
}
/* ধাপ ৪২ধ: একটা কমান্ড পুরো ক্ষমতায়, অনুমতির জানালায় জিজ্ঞেস করে (root হলে জানালা ছাড়াই)। ফেরত 0 = চলেছে */
static inline int ra_dialog(const char *sock, char *const argv[], const int io[3], int *status)
{
    const char *s[RA_NSTR] = { 0 };
    int st = 0, r;
    s[RA_TERM] = getenv("TERM");
    r = ra_run_fl(sock, RA_RUN, RA_F_DIALOG, s, argv, io, &st);
    if (status) *status = st;
    return r;
}

/* ধাপ ৪২দ: বাঁধা তালিকার একটা কাজ করানো আর শেষ পর্যন্ত অপেক্ষা; ফেরত 0 = চলেছে (*status = exit code) */
static inline int ra_task(char *const argv[], const int io[3], int *status)
{
    const char *const none[RA_NSTR] = { 0 };
    int st = 0, r = ra_run(NULL, RA_TASK, none, argv, io, &st);
    if (status) *status = st;
    return r;
}
/* একই, চুপচাপ (লেখা /dev/null-এ); ফেরত 0 = কাজ হয়েছে, > 0 = exit code, < 0 = ra_strerror */
static inline int ra_task_quiet(const char *a, const char *b)
{
    char *av[3];
    int io[3], st = 0, r;
    av[0] = (char *)(uintptr_t)a; av[1] = (char *)(uintptr_t)b; av[2] = NULL;
    io[0] = io[1] = io[2] = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (io[0] < 0) return -errno;
    r = ra_task(av, io, &st);
    close(io[0]);
    return r < 0 ? r : st;
}

/* ---------- তালিকা: প্রতি লাইন "name \t A|S \t 0|1 (পাসওয়ার্ড আছে) \t পুরো নাম"; প্রথমটা "admin" (আলাদা পাসওয়ার্ড) ---------- */
struct ra_acct { char name[RA_NAME + 1], full[124]; int admin, haspw; };

static inline int ra_next(const char **p, struct ra_acct *a)
{
    const char *s = *p, *e = strchr(s, '\n'), *t;
    size_t l;
    if (!e) return 0;
    memset(a, 0, sizeof(*a));
    t = strchr(s, '\t');
    if (!t || t > e || (l = (size_t)(t - s)) > RA_NAME || e - t < 5) return 0;
    memcpy(a->name, s, l);
    a->admin = t[1] == 'A';
    a->haspw = t[3] == '1';
    l = (size_t)(e - (t + 5));
    if (l >= sizeof(a->full)) l = sizeof(a->full) - 1;
    memcpy(a->full, t + 5, l);
    *p = e + 1;
    return 1;
}
static inline int ra_find(const char *list, const char *name, struct ra_acct *a)
{
    while (ra_next(&list, a)) if (!strcmp(a->name, name)) return 1;
    return 0;
}

/* পাসওয়ার্ড পড়া (টার্মিনালে না দেখিয়ে; pipe থেকে হলে এক লাইন) */
static inline void ra_getpass(const char *prompt, char out[RA_PW + 1])
{
    char *p = getpass(prompt);
    snprintf(out, RA_PW + 1, "%s", p ? p : "");
    if (p) ra_wipe(p, strlen(p));
}

/* root ছাড়া কেউ হলে: কার পাসওয়ার্ড লাগবে বেছে নিয়ে জিজ্ঞেস করা (Administrator = নিজের; Standard = admin পাসওয়ার্ড,
 * না থাকলে প্রথম Administrator-এর; want = নাম বলে দেওয়া) */
static inline int ra_ask_admin(const char *want, char auth[RA_NAME + 1], char pw[RA_PW + 1])
{
    static char list[RA_MAX];
    const char *const none[RA_NSTR] = { 0 };
    const char *p = list;
    struct ra_acct a;
    struct passwd *me;
    char prompt[64];
    int r;
    auth[0] = pw[0] = 0;
    if (geteuid() == 0) return 0;
    if ((r = ra_call(NULL, RA_LIST, 0, none, list, sizeof(list))) < 0) return r;
    me = getpwuid(geteuid());
    if (want) snprintf(auth, RA_NAME + 1, "%s", want);
    else if (me && ra_find(list, me->pw_name, &a) && a.admin) strcpy(auth, a.name);
    else if (ra_find(list, RA_ADMIN, &a) && a.haspw) strcpy(auth, RA_ADMIN);
    else while (ra_next(&p, &a)) if (a.admin && strcmp(a.name, RA_ADMIN)) { strcpy(auth, a.name); break; }
    if (!auth[0]) return RA_EDENIED;
    if (!strcmp(auth, RA_ADMIN)) snprintf(prompt, sizeof(prompt), "Admin password: ");
    else snprintf(prompt, sizeof(prompt), "Password of %s: ", auth);
    ra_getpass(prompt, pw);
    return 0;
}

#endif
