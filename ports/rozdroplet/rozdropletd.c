/* rozdropletd — rozDroplet-এর পেছনের daemon (ধাপ LAN ক)
 *
 * কাজ: নিজের পরিচয়-চাবি রাখা; LAN-এ UDP broadcast দিয়ে খোঁজা আর জানানো; TCP-তে Noise XX দিয়ে
 * এনক্রিপ্টেড সংযোগ; বার্তা পাঠানো/পাওয়া (পৌঁছানোর ACK, না পৌঁছালে সারিতে রেখে পরে); ইতিহাস;
 * প্রোগ্রামগুলো (rozdroplet টার্মিনাল, পরে জানালা) কথা বলে /tmp/.rozdropletd দিয়ে — লাইনের প্রোটোকল
 * (নিচে client_cmd দেখুন)। একটা থ্রেড + poll; সংযোগ খোলা (connect) ছোট থ্রেডে।
 *
 * ভাগ ২: ফাইল পাঠানো (প্রস্তাব → গ্রহণ → ২৫৬ KB জানালায় টুকরো → SHA-256 মিলিয়ে শেষ; ভাঙলে
 * যেখানে থেমেছিল সেখান থেকে), প্যানেলে আইকন আর নতুন-গোনা (/tmp/.rozpanel/rozdroplet)।
 *
 * ফাইল ($HOME/.config/rozdroplet, না থাকলে /home/.config/rozdroplet):
 *   identity  — X25519 গোপন চাবি (৩২ বাইট, 0600)
 *   name      — নিজের নাম
 *   peers     — চেনা যন্ত্র: "pubhex<TAB>trusted<TAB>name"
 *   history/<idhex>.log — "msTAB>|<|ATABmsgidTABtext"; ফাইল: o (পাঠানো) / i (আসা) "SIZE NAME",
 *                          D (শেষ, text = পথ বা ""), X (হলো না, text = কারণ)
 *   incoming/<tid>.part   — আসা ফাইলের অর্ধেক (আবার শুরুর জন্য); শেষে $HOME/Downloads/rozDroplet/NAME
 *   rozdropletd.log — খবর (-v ছাড়া)
 * পরীক্ষার জন্য env: ROZDROPLET_DIR, ROZDROPLET_SOCK, ROZDROPLET_PORT (TCP + শোনার UDP),
 *   ROZDROPLET_UDP_TO (যে UDP পোর্টে জানানো), ROZDROPLET_BCAST (ঠিকানা, ডিফল্ট 255.255.255.255) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdarg.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <poll.h>
#include <time.h>
#include <signal.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <bearssl.h>
#include "noise.h"
#include "proto.h"

#define MAXPEERS 64
#define MAXCONNS 32
#define MAXCLIENTS 16
#define MAXPEND 256
#define SEEN_IDS 64
#define FRAME_MAX (NOISE_MAXMSG + 2)
#define MAXXFER 32

typedef struct {
    int used;
    uint8_t pub[32];
    int have_pub;
    uint8_t id[16];                 /* SHA-256(pub)-এর প্রথম ১৬ বাইট (খোঁজার প্যাকেটে) */
    char name[DL_NAME_MAX + 1];
    int trusted;                    /* 0 = নতুন (মেলানো হয়নি), 1 = মেলানো */
    int samename;                   /* অন্য মেলানো যন্ত্রের একই নাম — সাবধান */
    uint32_t ip;                    /* network order */
    uint16_t port;
    long last_seen;                 /* খোঁজার প্যাকেট (ms) */
    long seen_at;                   /* rozOS ধাপ ৩৮ঞ (1.3.0): শেষ দেখা — ঘড়ির সময় (সেকেন্ড), `seen` ফাইলে থাকে */
    int conn;                       /* -1 = নেই */
    int unread;
    long last_try;                  /* শেষ connect চেষ্টা */
    uint64_t seen[SEEN_IDS];        /* পাওয়া বার্তার id (দুবার না দেখানো) */
    int nseen;
} peer;

enum { C_HS, C_READY };
typedef struct {
    int used, fd, initiator, state;
    noise_hs hs;
    noise_cipher tx, rx;
    uint8_t *rbuf;
    size_t rlen;
    int peer;                       /* handshake শেষে */
    uint32_t ip;
    long t0, last_rx, last_ping;
} conn;

typedef struct {
    int used, fd, watch;
    char buf[8192];
    size_t len;
} client;

typedef struct {
    int used;
    uint8_t id[16];
    uint64_t msgid;
    long t;
    char text[DL_TEXT_MAX + 1];
} pending;

/* ভাগ ২: একটা ফাইল পাঠানো/পাওয়া */
enum { XS_OFFER, XS_ASK, XS_RUN, XS_DONE, XS_FAIL, XS_REJECT, XS_CANCEL };
static const char *const xs_name[] = { "offer", "ask", "run", "done", "fail", "reject", "cancel" };
typedef struct {
    int used, out;                  /* out = 1: আমি পাঠাচ্ছি */
    uint64_t tid;
    uint8_t peer_id[16];
    char name[200];                 /* ফাইলের নাম (পথ ছাড়া) */
    char path[600];                 /* out: আসল ফাইল; in: .part, শেষে Downloads-এর পথ */
    unsigned long long size, done, acked, last_prog;
    int state, fd, done_sent;
    br_sha256_context sha;
    long last_ev, last_offer;
} xfer;

static xfer xfers[MAXXFER];
static char dl_dir[400];                /* $HOME/Downloads/rozDroplet */
static int panel_unread = -1;
static long panel_at;

static peer peers[MAXPEERS];
static conn conns[MAXCONNS];
static client clients[MAXCLIENTS];
static pending pend[MAXPEND];
static uint8_t my_priv[32], my_pub[32], my_id[16];
static char my_name[DL_NAME_MAX + 1], my_fp[32], dir[400], sockpath[200];
static int tcp_port = DL_PORT, udp_to = DL_PORT;
static uint32_t bcast_addr;
static int ufd = -1, tfd = -1, lfd = -1, cpipe[2] = { -1, -1 };
static volatile int quit;

static long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static long long wall_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return (long long)t.tv_sec * 1000LL + t.tv_nsec / 1000000L;
}

static void logf_(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void logf_(const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "rozdropletd: ");
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

/* ---------------- ফাইল ---------------- */
static void path_of(char *out, size_t n, const char *name) { snprintf(out, n, "%s/%s", dir, name); }

static void mkdirs(const char *p)
{
    char t[400], *s;
    snprintf(t, sizeof(t), "%s", p);
    for (s = t + 1; *s; s++)
        if (*s == '/') { *s = 0; mkdir(t, 0700); *s = '/'; }
    mkdir(t, 0700);
}

static void compute_id(const uint8_t pub[32], uint8_t id[16])
{
    uint8_t h[32];
    dl_sha256(pub, 32, h);
    memcpy(id, h, 16);
}

static void fp_of(const uint8_t pub[32], char *out, size_t n)
{
    uint8_t h[32];
    dl_sha256(pub, 32, h);
    dl_fingerprint(h, out, n);
}

static int load_identity(void)
{
    char p[500];
    FILE *f;
    path_of(p, sizeof(p), "identity");
    f = fopen(p, "rb");
    if (f) {
        size_t n = fread(my_priv, 1, 32, f);
        fclose(f);
        if (n != 32) return -1;
    } else {                                     /* প্রথম চালু: নতুন চাবি */
        int fd;
        if (dl_random(my_priv, 32) < 0) return -1;
        fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0 || write(fd, my_priv, 32) != 32) { if (fd >= 0) close(fd); return -1; }
        close(fd);
        logf_("new identity created");
    }
    dl_x25519_pub(my_pub, my_priv);
    compute_id(my_pub, my_id);
    fp_of(my_pub, my_fp, sizeof(my_fp));
    path_of(p, sizeof(p), "name");
    f = fopen(p, "r");
    my_name[0] = 0;
    if (f) {
        if (fgets(my_name, sizeof(my_name), f)) my_name[strcspn(my_name, "\r\n")] = 0;
        fclose(f);
    }
    if (!my_name[0]) snprintf(my_name, sizeof(my_name), "rozOS-%.4s", my_fp);
    return 0;
}

static void save_name(void)
{
    char p[500];
    FILE *f;
    path_of(p, sizeof(p), "name");
    f = fopen(p, "w");
    if (f) { fprintf(f, "%s\n", my_name); fclose(f); }
}

static void save_peers(void)
{
    char p[500], tmp[520], hx[65];
    FILE *f;
    int i;
    path_of(p, sizeof(p), "peers");
    snprintf(tmp, sizeof(tmp), "%s.tmp", p);
    f = fopen(tmp, "w");
    if (!f) return;
    for (i = 0; i < MAXPEERS; i++)
        if (peers[i].used && peers[i].have_pub) {
            dl_hex(peers[i].pub, 32, hx);
            fprintf(f, "%s\t%d\t%s\n", hx, peers[i].trusted, peers[i].name);
        }
    if (fclose(f) == 0) rename(tmp, p);
    /* 1.3.0: শেষ দেখার সময় আলাদা ফাইলে (peers-এর পুরনো ধাঁচ বদলায় না) — "pubhex<TAB>সেকেন্ড" */
    path_of(p, sizeof(p), "seen");
    snprintf(tmp, sizeof(tmp), "%s.tmp", p);
    if ((f = fopen(tmp, "w")) == NULL) return;
    for (i = 0; i < MAXPEERS; i++)
        if (peers[i].used && peers[i].have_pub) {
            dl_hex(peers[i].pub, 32, hx);
            fprintf(f, "%s\t%ld\n", hx, peers[i].seen_at);
        }
    if (fclose(f) == 0) rename(tmp, p);
}

static void update_samename(void)
{
    int i, k;
    for (i = 0; i < MAXPEERS; i++) {
        peers[i].samename = 0;
        if (!peers[i].used || peers[i].trusted) continue;
        for (k = 0; k < MAXPEERS; k++)
            if (k != i && peers[k].used && peers[k].trusted && !strcasecmp(peers[k].name, peers[i].name))
                peers[i].samename = 1;
    }
}

static int new_peer(void)
{
    int i;
    for (i = 0; i < MAXPEERS; i++)
        if (!peers[i].used) {
            memset(&peers[i], 0, sizeof(peers[i]));
            peers[i].used = 1;
            peers[i].conn = -1;
            return i;
        }
    for (i = 0; i < MAXPEERS; i++)                  /* ভর্তি: চাবি-না-জানা পুরোনো খোঁজা বাদ */
        if (!peers[i].have_pub && peers[i].conn < 0) {
            memset(&peers[i], 0, sizeof(peers[i]));
            peers[i].used = 1;
            peers[i].conn = -1;
            return i;
        }
    return -1;
}

static void load_peers(void)
{
    char p[500], line[256];
    FILE *f;
    path_of(p, sizeof(p), "peers");
    f = fopen(p, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *t1 = strchr(line, '\t'), *t2;
        int i;
        if (!t1) continue;
        t2 = strchr(t1 + 1, '\t');
        if (!t2 || t1 - line != 64) continue;
        line[strcspn(line, "\r\n")] = 0;
        if ((i = new_peer()) < 0) break;
        if (dl_unhex(line, peers[i].pub, 32) < 0) { peers[i].used = 0; continue; }
        peers[i].have_pub = 1;
        compute_id(peers[i].pub, peers[i].id);
        peers[i].trusted = atoi(t1 + 1) ? 1 : 0;
        snprintf(peers[i].name, sizeof(peers[i].name), "%s", t2 + 1);
        peers[i].seen_at = (long)time(NULL);     /* 1.3.0: `seen` ফাইলে না থাকলে আজ থেকে গোনা */
    }
    fclose(f);
    path_of(p, sizeof(p), "seen");
    if ((f = fopen(p, "r")) != NULL) {
        while (fgets(line, sizeof(line), f)) {
            uint8_t pub[32];
            int i;
            if (strlen(line) < 66 || line[64] != '\t' || dl_unhex(line, pub, 32) < 0) continue;
            for (i = 0; i < MAXPEERS; i++)
                if (peers[i].used && peers[i].have_pub && !memcmp(peers[i].pub, pub, 32)) peers[i].seen_at = atol(line + 65);
        }
        fclose(f);
    }
    update_samename();
}

static void history_add(const peer *p, char dirc, uint64_t msgid, const char *text)
{
    char path[520], hx[33], *esc;
    FILE *f;
    dl_hex(p->id, 16, hx);
    snprintf(path, sizeof(path), "%s/history/%s.log", dir, hx);
    f = fopen(path, "a");
    if (!f) return;
    esc = malloc(strlen(text) * 2 + 2);
    if (esc) {
        dl_esc(text, esc, strlen(text) * 2 + 2);
        fprintf(f, "%lld\t%c\t%016llx\t%s\n", wall_ms(), dirc, (unsigned long long)msgid, esc);
        free(esc);
    }
    fclose(f);
}

/* ভাগ ২: একই ফাইলের প্রস্তাব আবার এলে (daemon আবার চালু হয়েছিল) ইতিহাসে দ্বিতীয় লাইন নয় */
static int history_has(const peer *p, char dirc, uint64_t msgid)
{
    char path[520], hx[33], want[24], line[512];
    FILE *f;
    int found = 0;
    dl_hex(p->id, 16, hx);
    snprintf(path, sizeof(path), "%s/history/%s.log", dir, hx);
    snprintf(want, sizeof(want), "\t%c\t%016llx\t", dirc, (unsigned long long)msgid);
    if (!(f = fopen(path, "r"))) return 0;
    while (!found && fgets(line, sizeof(line), f)) if (strstr(line, want)) found = 1;
    fclose(f);
    return found;
}

/* ---------------- প্রোগ্রামদের খবর ---------------- */
static void client_send(client *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void client_send(client *c, const char *fmt, ...)
{
    char buf[9000];
    va_list ap;
    int n;
    size_t o = 0;
    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof(buf) - 2) n = (int)sizeof(buf) - 2;
    buf[n++] = '\n';
    while (o < (size_t)n) {
        ssize_t w = write(c->fd, buf + o, (size_t)n - o);
        if (w <= 0) return;                         /* বন্ধ হলে poll-এ ধরা পড়বে */
        o += (size_t)w;
    }
}

#define BROADCAST(...) do { int _i; for (_i = 0; _i < MAXCLIENTS; _i++) \
    if (clients[_i].used && clients[_i].watch) client_send(&clients[_i], __VA_ARGS__); } while (0)

static void peer_hex(const peer *p, char *hx) { dl_hex(p->id, 16, hx); }

/* ---------------- সংযোগ ---------------- */
static int frame_send(conn *c, const uint8_t *msg, int n)
{
    uint8_t hdr[2];
    size_t o = 0;
    hdr[0] = (uint8_t)(n >> 8);
    hdr[1] = (uint8_t)n;
    if (write(c->fd, hdr, 2) != 2) return -1;
    while (o < (size_t)n) {
        ssize_t w = write(c->fd, msg + o, (size_t)n - o);
        if (w <= 0) return -1;
        o += (size_t)w;
    }
    return 0;
}

static size_t tlv_put(uint8_t *b, size_t o, size_t cap, int tag, const void *v, size_t len)
{
    if (o + 3 + len > cap || len > 65535) return o;
    b[o] = (uint8_t)tag;
    b[o + 1] = (uint8_t)(len >> 8);
    b[o + 2] = (uint8_t)len;
    memcpy(b + o + 3, v, len);
    return o + 3 + len;
}

static size_t msg_head(uint8_t *b, int type, uint64_t id)
{
    int i;
    b[0] = (uint8_t)type;
    for (i = 0; i < 8; i++) b[1 + i] = (uint8_t)(id >> (56 - 8 * i));
    return 9;
}

static uint64_t rand64(void)
{
    uint64_t v = 0;
    dl_random(&v, sizeof(v));
    return v;
}

/* ---------------- ১.২: প্রোফাইল ছবি ---------------- */
static uint8_t my_avhash[8];
static int have_avatar;

/* ফাইলের পুরোটা (≤ max) — ফেরত মাপ, না পারলে বা বেশি বড় হলে -1 */
static long read_small(const char *path, uint8_t *buf, size_t max)
{
    int fd = open(path, O_RDONLY);
    long n = 0;
    ssize_t r;
    uint8_t extra;
    if (fd < 0) return -1;
    while ((size_t)n < max && (r = read(fd, buf + n, max - (size_t)n)) > 0) n += r;
    if (read(fd, &extra, 1) > 0) n = -1;
    close(fd);
    return n;
}

static int write_small(const char *path, const uint8_t *buf, size_t n)
{
    char tmp[600];
    int fd;
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    if (write(fd, buf, n) != (ssize_t)n) { close(fd); unlink(tmp); return -1; }
    close(fd);
    return rename(tmp, path);
}

static void load_my_avatar(void)
{
    static uint8_t buf[DL_AVATAR_MAX];
    uint8_t h[32];
    char p[520];
    long n;
    snprintf(p, sizeof(p), "%s/avatar.png", dir);
    n = read_small(p, buf, sizeof(buf));
    have_avatar = n > 0;
    if (have_avatar) { dl_sha256(buf, (size_t)n, h); memcpy(my_avhash, h, 8); }
}

static size_t hello_payload(uint8_t *b, size_t cap)
{
    size_t o = msg_head(b, DLM_HELLO, 0);
    if (have_avatar) o = tlv_put(b, o, cap, DLT_AVHASH, my_avhash, 8);   /* ১.২ */
    o = tlv_put(b, o, cap, DLT_NAME, my_name, strlen(my_name));
    o = tlv_put(b, o, cap, DLT_DEVICE, "rozOS", 5);
    o = tlv_put(b, o, cap, DLT_VERSION, DL_VERSION, strlen(DL_VERSION));
    return o;
}

/* TLV খোঁজা: ফেরত = মান, *len = মাপ */
static const uint8_t *tlv_get(const uint8_t *b, size_t n, int tag, size_t *len)
{
    size_t o = 9;
    while (o + 3 <= n) {
        size_t l = ((size_t)b[o + 1] << 8) | b[o + 2];
        if (o + 3 + l > n) return NULL;
        if (b[o] == tag) { *len = l; return b + o + 3; }
        o += 3 + l;
    }
    return NULL;
}

static uint64_t msg_id(const uint8_t *b)
{
    uint64_t v = 0;
    int i;
    for (i = 0; i < 8; i++) v = (v << 8) | b[1 + i];
    return v;
}

static int conn_send_msg(conn *c, const uint8_t *plain, size_t n)
{
    static uint8_t out[NOISE_MAXMSG];
    int m = noise_encrypt(&c->tx, NULL, 0, plain, n, out, sizeof(out));
    if (m < 0) return -1;
    return frame_send(c, out, m);
}

static void xfer_conn_lost(int pi);
static void xfer_conn_ready(int pi);
static void xfer_msg(int pi, const uint8_t *b, size_t n);

static void conn_close(int ci, const char *why)
{
    conn *c = &conns[ci];
    if (!c->used) return;
    if (c->state == C_READY && c->peer >= 0 && peers[c->peer].conn == ci) {
        char hx[33];
        peers[c->peer].conn = -1;
        xfer_conn_lost(c->peer);
        peer_hex(&peers[c->peer], hx);
        BROADCAST("PEERDOWN\t%s\t%s", hx, peers[c->peer].name);
    }
    if (why && *why) logf_("connection closed: %s", why);
    close(c->fd);
    noise_hs_clear(&c->hs);
    dl_wipe(&c->tx, sizeof(c->tx));
    dl_wipe(&c->rx, sizeof(c->rx));
    free(c->rbuf);
    memset(c, 0, sizeof(*c));
}

static int conn_new(int fd, int initiator, uint32_t ip)
{
    int i, one = 1;
    for (i = 0; i < MAXCONNS; i++)
        if (!conns[i].used) {
            conn *c = &conns[i];
            memset(c, 0, sizeof(*c));
            c->rbuf = malloc(FRAME_MAX);
            if (!c->rbuf) return -1;
            c->used = 1;
            c->fd = fd;
            c->initiator = initiator;
            c->state = C_HS;
            c->peer = -1;
            c->ip = ip;
            c->t0 = c->last_rx = c->last_ping = now_ms();
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            noise_hs_init(&c->hs, initiator, my_priv, (const uint8_t *)DL_PROLOGUE, strlen(DL_PROLOGUE));
            if (initiator) {                            /* -> e */
                uint8_t m[64];
                int n = noise_hs_write(&c->hs, NULL, 0, m, sizeof(m));
                if (n < 0 || frame_send(c, m, n) < 0) { conn_close(i, "handshake send"); return -1; }
            }
            return i;
        }
    close(fd);
    return -1;
}

static void flush_pending(int pi)
{
    int i;
    peer *p = &peers[pi];
    if (p->conn < 0 || conns[p->conn].state != C_READY) return;
    for (i = 0; i < MAXPEND; i++)
        if (pend[i].used && !memcmp(pend[i].id, p->id, 16)) {
            uint8_t b[DL_TEXT_MAX + 64];
            size_t o = msg_head(b, DLM_TEXT, pend[i].msgid);
            long long t = pend[i].t;
            uint8_t tb[8];
            int k;
            for (k = 0; k < 8; k++) tb[k] = (uint8_t)((unsigned long long)t >> (56 - 8 * k));
            o = tlv_put(b, o, sizeof(b), DLT_TEXT, pend[i].text, strlen(pend[i].text));
            o = tlv_put(b, o, sizeof(b), DLT_TIME, tb, 8);
            if (conn_send_msg(&conns[p->conn], b, o) < 0) { conn_close(p->conn, "send"); return; }
            /* ACK পেলে সারি থেকে বাদ */
        }
}

/* ১.২: আমার ছবি এক সংযোগে (নেই = DATA ছাড়া — অপর দিক মুছে দেয়) */
static void send_avatar(conn *c)
{
    static uint8_t png[DL_AVATAR_MAX], b[DL_AVATAR_MAX + 64];
    char p[520];
    long n = -1;
    size_t o = msg_head(b, DLM_AVATAR, rand64());
    if (have_avatar) {
        snprintf(p, sizeof(p), "%s/avatar.png", dir);
        n = read_small(p, png, sizeof(png));
    }
    if (n > 0) o = tlv_put(b, o, sizeof(b), DLT_DATA, png, (size_t)n);
    conn_send_msg(c, b, o);
}

static void peer_avatar_path(const peer *p, char *out, size_t n)
{
    char hx[33];
    dl_hex(p->id, 16, hx);
    snprintf(out, n, "%s/avatars/%s.png", dir, hx);
}

/* HELLO-র AVHASH আর আমার কাছে রাখা ছবি: আলাদা হলে চাওয়া, অপর দিকে ছবি না থাকলে মুছে ফেলা */
static void avatar_check(int ci, const uint8_t *hello, size_t hlen)
{
    static uint8_t buf[DL_AVATAR_MAX];
    peer *p = &peers[conns[ci].peer];
    size_t hl = 0;
    const uint8_t *h = hello && hlen > 9 ? tlv_get(hello, hlen, DLT_AVHASH, &hl) : NULL;
    char path[560], hx[33];
    long n;
    uint8_t mine[32];
    peer_avatar_path(p, path, sizeof(path));
    n = read_small(path, buf, sizeof(buf));
    if (!h || hl != 8) {
        if (n >= 0) {
            unlink(path);
            dl_hex(p->id, 16, hx);
            BROADCAST("AVATAR\t%s", hx);
        }
        return;
    }
    if (n > 0) {
        dl_sha256(buf, (size_t)n, mine);
        if (!memcmp(mine, h, 8)) return;            /* একই ছবি আগেই আছে */
    }
    {
        uint8_t q[16];
        size_t o = msg_head(q, DLM_AVREQ, rand64());
        conn_send_msg(&conns[ci], q, o);
    }
}

/* handshake শেষ: অপর পক্ষের চাবি দিয়ে যন্ত্র খোঁজা/বানানো */
static void conn_ready(int ci, const uint8_t *hello, size_t hlen)
{
    conn *c = &conns[ci];
    uint8_t id[16];
    const uint8_t *nm;
    size_t nl = 0;
    int i, pi = -1, isnew = 0;
    char hx[33], fp[32];
    compute_id(c->hs.rs, id);
    if (!memcmp(c->hs.rs, my_pub, 32)) { conn_close(ci, "talking to myself"); return; }
    noise_hs_split(&c->hs, &c->tx, &c->rx);
    for (i = 0; i < MAXPEERS; i++)
        if (peers[i].used && !memcmp(peers[i].id, id, 16)) { pi = i; break; }
    if (pi < 0) { pi = new_peer(); isnew = 1; }
    if (pi < 0) { conn_close(ci, "too many peers"); return; }
    peer *p = &peers[pi];
    if (!p->have_pub) isnew = 1;
    memcpy(p->pub, c->hs.rs, 32);
    memcpy(p->id, id, 16);
    p->have_pub = 1;
    p->ip = c->ip;
    nm = hello && hlen > 9 && hello[0] == DLM_HELLO ? tlv_get(hello, hlen, DLT_NAME, &nl) : NULL;
    if (nm && nl > 0) {
        if (nl > DL_NAME_MAX) nl = DL_NAME_MAX;
        memcpy(p->name, nm, nl);
        p->name[nl] = 0;
    }
    if (!p->name[0]) snprintf(p->name, sizeof(p->name), "unknown");
    noise_hs_clear(&c->hs);
    c->state = C_READY;
    c->peer = pi;
    if (p->conn >= 0 && p->conn != ci && conns[p->conn].used && conns[p->conn].state == C_READY) {
        /* দুই দিক একসাথে জুড়েছে: যার initiator-এর চাবি ছোট সেই সংযোগ থাকে (দুই পাশে একই সিদ্ধান্ত) */
        int keep_new = memcmp(c->initiator ? my_pub : p->pub, c->initiator ? p->pub : my_pub, 32) < 0;
        if (!keep_new) { c->peer = -1; conn_close(ci, NULL); return; }
        conns[p->conn].peer = -1;
        conn_close(p->conn, NULL);
    }
    p->conn = ci;
    save_peers();
    update_samename();
    peer_hex(p, hx);
    fp_of(p->pub, fp, sizeof(fp));
    if (isnew) BROADCAST("NEWPEER\t%s\t%s\t%s", hx, p->name, fp);
    BROADCAST("PEERUP\t%s\t%s", hx, p->name);
    logf_("connected to %s (%s)", p->name, p->trusted ? "verified" : "not verified");
    flush_pending(pi);
    xfer_conn_ready(pi);                            /* ভাগ ২: না-শেষ ফাইল আবার প্রস্তাব */
    avatar_check(ci, hello, hlen);                  /* ১.২: ছবি বদলেছে? */
}

static void handle_msg(int ci, const uint8_t *b, size_t n)
{
    conn *c = &conns[ci];
    peer *p;
    char hx[33];
    uint64_t id;
    int k;
    if (c->peer < 0 || n < 9) return;
    p = &peers[c->peer];
    peer_hex(p, hx);
    id = msg_id(b);
    switch (b[0]) {
    case DLM_TEXT: {
        size_t tl = 0;
        const uint8_t *t = tlv_get(b, n, DLT_TEXT, &tl);
        char text[DL_TEXT_MAX + 1], esc[DL_TEXT_MAX * 2 + 2];
        uint8_t ack[32];
        size_t o;
        int dup = 0;
        if (!t) return;
        if (tl > DL_TEXT_MAX) tl = DL_TEXT_MAX;
        memcpy(text, t, tl);
        text[tl] = 0;
        o = msg_head(ack, DLM_ACK, rand64());
        {
            uint8_t rb[8];
            for (k = 0; k < 8; k++) rb[k] = (uint8_t)(id >> (56 - 8 * k));
            o = tlv_put(ack, o, sizeof(ack), DLT_REF, rb, 8);
        }
        conn_send_msg(c, ack, o);                   /* আবার এলে আবার ACK — আগেরটা হারিয়ে থাকতে পারে */
        for (k = 0; k < p->nseen; k++) if (p->seen[k] == id) dup = 1;
        if (dup) return;
        if (p->nseen < SEEN_IDS) p->seen[p->nseen++] = id;
        else { memmove(p->seen, p->seen + 1, sizeof(p->seen[0]) * (SEEN_IDS - 1)); p->seen[SEEN_IDS - 1] = id; }
        history_add(p, '<', id, text);
        p->unread++;
        dl_esc(text, esc, sizeof(esc));
        BROADCAST("MSG\t%s\t%s\t%lld\t%016llx\t%s", hx, p->name, wall_ms(), (unsigned long long)id, esc);
        break;
    }
    case DLM_ACK: {
        size_t rl = 0;
        const uint8_t *r = tlv_get(b, n, DLT_REF, &rl);
        uint64_t ref = 0;
        int i;
        if (!r || rl != 8) return;
        for (k = 0; k < 8; k++) ref = (ref << 8) | r[k];
        for (i = 0; i < MAXPEND; i++)
            if (pend[i].used && pend[i].msgid == ref && !memcmp(pend[i].id, p->id, 16)) {
                pend[i].used = 0;
                history_add(p, 'A', ref, "");
                BROADCAST("DELIVERED\t%s\t%016llx", hx, (unsigned long long)ref);
            }
        break;
    }
    case DLM_PING: {
        uint8_t pong[16];
        size_t o = msg_head(pong, DLM_PONG, id);
        conn_send_msg(c, pong, o);
        break;
    }
    case DLM_TYPING:
        BROADCAST("TYPING\t%s\t%s", hx, p->name);
        break;
    case DLM_BYE:
        conn_close(ci, NULL);
        break;
    case DLM_AVREQ:                                 /* ১.২ */
        send_avatar(c);
        break;
    case DLM_AVATAR: {                              /* ১.২: ছবি এল (DATA নেই = সরানো) */
        size_t dl = 0;
        const uint8_t *d = tlv_get(b, n, DLT_DATA, &dl);
        char path[560], ad[520];
        peer_avatar_path(p, path, sizeof(path));
        if (d && dl > 8 && dl <= DL_AVATAR_MAX && !memcmp(d, "\x89PNG", 4)) {
            snprintf(ad, sizeof(ad), "%s/avatars", dir);
            mkdir(ad, 0700);
            if (write_small(path, d, dl) < 0) break;
        } else if (!d || dl == 0) {
            unlink(path);
        } else {
            break;                                  /* PNG নয় / বেশি বড় — বাদ */
        }
        BROADCAST("AVATAR\t%s", hx);
        break;
    }
    default:
        if (b[0] >= DLM_FOFFER && b[0] <= DLM_FCANCEL) xfer_msg(c->peer, b, n);   /* ভাগ ২: ফাইল */
        /* অজানা (নতুন সংস্করণের) — চুপচাপ বাদ */
        break;
    }
}

static void conn_frame(int ci, const uint8_t *f, size_t n)
{
    conn *c = &conns[ci];
    uint8_t pl[NOISE_MAXMSG];
    int m;
    c->last_rx = now_ms();
    if (c->state == C_HS) {
        m = noise_hs_read(&c->hs, f, n, pl, sizeof(pl));
        if (m < 0) { conn_close(ci, "bad handshake"); return; }
        if (noise_hs_done(&c->hs)) { conn_ready(ci, pl, (size_t)m); return; }   /* responder: ৩য় বার্তা */
        {
            uint8_t hp[256], out[512];
            size_t hl = hello_payload(hp, sizeof(hp));
            int w = noise_hs_write(&c->hs, hp, hl, out, sizeof(out));
            if (w < 0 || frame_send(c, out, w) < 0) { conn_close(ci, "handshake send"); return; }
            /* initiator: ২য় বার্তা পড়ে ৩য় পাঠাল — শেষ; HELLO ছিল ২য় বার্তায় (pl) */
            if (noise_hs_done(&c->hs)) conn_ready(ci, pl, (size_t)m);
        }
        return;
    }
    m = noise_decrypt(&c->rx, NULL, 0, f, n, pl, sizeof(pl));
    if (m < 0) { conn_close(ci, "bad message"); return; }
    handle_msg(ci, pl, (size_t)m);
}

static void conn_readable(int ci)
{
    conn *c = &conns[ci];
    ssize_t r = read(c->fd, c->rbuf + c->rlen, FRAME_MAX - c->rlen);
    if (r <= 0) { conn_close(ci, NULL); return; }
    c->rlen += (size_t)r;
    while (conns[ci].used && c->rlen >= 2) {
        size_t n = ((size_t)c->rbuf[0] << 8) | c->rbuf[1];
        if (c->rlen < 2 + n) break;
        {
            uint8_t *f = malloc(n ? n : 1);
            if (!f) { conn_close(ci, "memory"); return; }
            memcpy(f, c->rbuf + 2, n);
            memmove(c->rbuf, c->rbuf + 2 + n, c->rlen - 2 - n);
            c->rlen -= 2 + n;
            conn_frame(ci, f, n);
            free(f);
        }
    }
}

/* ---------------- connect (থ্রেডে) ---------------- */
typedef struct { uint32_t ip; uint16_t port; } conn_req;

static void *connect_thread(void *arg)
{
    conn_req *r = arg;
    struct sockaddr_in a;
    int fd = socket(AF_INET, SOCK_STREAM, 0), res[2];
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = r->ip;
    a.sin_port = htons(r->port);
    if (fd >= 0 && connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0) { close(fd); fd = -1; }
    res[0] = fd;
    res[1] = (int)r->ip;
    if (write(cpipe[1], res, sizeof(res)) != sizeof(res) && fd >= 0) close(fd);
    free(r);
    return NULL;
}

static void start_connect(uint32_t ip, uint16_t port)
{
    pthread_t th;
    conn_req *r = malloc(sizeof(*r));
    if (!r) return;
    r->ip = ip;
    r->port = port;
    if (pthread_create(&th, NULL, connect_thread, r) != 0) { free(r); return; }
    pthread_detach(th);
}

static void try_connect_peer(int pi)
{
    peer *p = &peers[pi];
    long t = now_ms();
    if (p->conn >= 0 || !p->ip || t - p->last_try < 4000) return;
    p->last_try = t;
    start_connect(p->ip, p->port ? p->port : DL_PORT);
}

/* ---------------- খোঁজা (UDP) ---------------- */
static void send_announce(uint32_t to, int ask)
{
    uint8_t b[128];
    size_t o = 0, nl = strlen(my_name);
    struct sockaddr_in a;
    memcpy(b, DL_MAGIC, 4);
    o = 4;
    b[o++] = DL_DISC_VER;
    b[o++] = (uint8_t)(ask ? DL_DISC_ASK : 0);
    b[o++] = (uint8_t)(tcp_port >> 8);
    b[o++] = (uint8_t)tcp_port;
    memcpy(b + o, my_id, 16);
    o += 16;
    if (nl > DL_NAME_MAX) nl = DL_NAME_MAX;
    b[o++] = (uint8_t)nl;
    memcpy(b + o, my_name, nl);
    o += nl;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = to;
    a.sin_port = htons((uint16_t)udp_to);
    sendto(ufd, b, o, 0, (struct sockaddr *)&a, sizeof(a));
}

static int has_pending(const uint8_t id[16]);

/* 1.3.0 (rozOS ধাপ ৩৮ঞ): চুপ যন্ত্র তালিকা থেকে সরানো — যার সাথে কখনো কথা হয়নি (মেলানো নয়, ইতিহাস নেই)
 * সে ১০ মিনিট না দেখা গেলে; যার সাথে কথা হয়েছে বা মেলানো, সে ৩০ দিন না দেখা গেলে। ইতিহাস মোছে না —
 * আবার দেখা দিলে নতুন হিসেবে আসে, ইতিহাস ফিরে পায়। সংযুক্ত বা পাঠানোর-বাকি যন্ত্র কখনো নয়। */
#define PRUNE_NEW_SEC   (10 * 60)
#define PRUNE_KNOWN_SEC (30L * 24 * 3600)
static int peer_talked(const peer *p)
{
    char path[520], hx[33];
    if (p->trusted) return 1;
    dl_hex(p->id, 16, hx);
    snprintf(path, sizeof(path), "%s/history/%s.log", dir, hx);
    return access(path, F_OK) == 0;
}

static void prune_peers(void)
{
    long now = (long)time(NULL), t = now_ms();
    int i, gone = 0;
    for (i = 0; i < MAXPEERS; i++) {
        peer *p = &peers[i];
        long quiet;
        if (!p->used || p->conn >= 0 || has_pending(p->id)) continue;
        if (!p->seen_at) p->seen_at = now - (t - p->last_seen) / 1000;
        quiet = now - p->seen_at;
        if (t - p->last_seen < 20000) continue;  /* এখনো খোঁজায় আসছে */
        if (quiet > (peer_talked(p) ? PRUNE_KNOWN_SEC : PRUNE_NEW_SEC)) {
            char hx[33];
            peer_hex(p, hx);
            logf_("forgetting %s (%s): not seen for %ld minutes", p->name, hx, quiet / 60);
            BROADCAST("PEERDOWN\t%s\t%s", hx, p->name);
            memset(p, 0, sizeof(*p));
            gone++;
        }
    }
    save_peers();                                /* শেষ দেখার সময়ও লেখা */
    if (gone) update_samename();
}

static int has_pending(const uint8_t id[16])
{
    int i;
    for (i = 0; i < MAXPEND; i++) if (pend[i].used && !memcmp(pend[i].id, id, 16)) return 1;
    for (i = 0; i < MAXXFER; i++)                   /* ভাগ ২: না-শেষ ফাইলের জন্যও সংযোগ চাই */
        if (xfers[i].used && !memcmp(xfers[i].peer_id, id, 16) &&
            (xfers[i].out ? xfers[i].state == XS_OFFER || xfers[i].state == XS_RUN : xfers[i].state == XS_RUN))
            return 1;
    return 0;
}

static void udp_readable(void)
{
    uint8_t b[256];
    struct sockaddr_in a;
    socklen_t al = sizeof(a);
    ssize_t n = recvfrom(ufd, b, sizeof(b), 0, (struct sockaddr *)&a, &al);
    int i, pi = -1, nl, fresh;
    peer *p;
    if (n < 25 || memcmp(b, DL_MAGIC, 4) || b[4] != DL_DISC_VER) return;
    if (!memcmp(b + 8, my_id, 16)) return;          /* নিজের */
    nl = b[24];
    if (25 + nl > n || nl > DL_NAME_MAX) return;
    for (i = 0; i < MAXPEERS; i++)
        if (peers[i].used && !memcmp(peers[i].id, b + 8, 16)) { pi = i; break; }
    if (pi < 0 && (pi = new_peer()) < 0) return;
    p = &peers[pi];
    fresh = now_ms() - p->last_seen > 20000;
    memcpy(p->id, b + 8, 16);
    p->ip = a.sin_addr.s_addr;
    p->port = (uint16_t)((b[6] << 8) | b[7]);
    p->last_seen = now_ms();
    p->seen_at = (long)time(NULL);                  /* 1.3.0 */
    if (!p->have_pub || !p->trusted) {              /* মেলানো যন্ত্রের নাম handshake-এর HELLO থেকে */
        memcpy(p->name, b + 25, (size_t)nl);
        p->name[nl] = 0;
    }
    if (fresh) {
        char hx[33];
        peer_hex(p, hx);
        BROADCAST("SEEN\t%s\t%s\t%s", hx, p->name, inet_ntoa(a.sin_addr));
    }
    if (b[5] & DL_DISC_ASK) send_announce(a.sin_addr.s_addr, 0);   /* নতুন যে এল তাকে সরাসরি জানানো */
    if (has_pending(p->id)) try_connect_peer(pi);
}

/* ================= ভাগ ২: ফাইল ================= */
static int peer_by_id(const uint8_t id[16])
{
    int i;
    for (i = 0; i < MAXPEERS; i++) if (peers[i].used && !memcmp(peers[i].id, id, 16)) return i;
    return -1;
}

static conn *peer_conn(int pi)
{
    if (pi < 0 || peers[pi].conn < 0) return NULL;
    return conns[peers[pi].conn].used && conns[peers[pi].conn].state == C_READY ? &conns[peers[pi].conn] : NULL;
}

static void put64(uint8_t *b, unsigned long long v)
{
    int k;
    for (k = 0; k < 8; k++) b[k] = (uint8_t)(v >> (56 - 8 * k));
}

static unsigned long long get64(const uint8_t *b)
{
    unsigned long long v = 0;
    int k;
    for (k = 0; k < 8; k++) v = (v << 8) | b[k];
    return v;
}

static xfer *xfer_find(uint64_t tid, const uint8_t peer_id[16], int out)
{
    int i;
    for (i = 0; i < MAXXFER; i++)
        if (xfers[i].used && xfers[i].tid == tid && xfers[i].out == out && !memcmp(xfers[i].peer_id, peer_id, 16))
            return &xfers[i];
    return NULL;
}

static xfer *xfer_new(void)
{
    int i, old = -1;
    for (i = 0; i < MAXXFER; i++) if (!xfers[i].used) break;
    if (i == MAXXFER)                               /* ভর্তি: শেষ হয়ে যাওয়া পুরোনোটা */
        for (i = 0; i < MAXXFER; i++)
            if (xfers[i].state >= XS_DONE && (old < 0 || xfers[i].last_ev < xfers[old].last_ev)) old = i;
    if (i == MAXXFER) { if (old < 0) return NULL; i = old; }
    memset(&xfers[i], 0, sizeof(xfers[i]));
    xfers[i].used = 1;
    xfers[i].fd = -1;
    return &xfers[i];
}

static void xfer_event(xfer *x, int force)
{
    char hx[33], en[420], ep[1300];
    long t = now_ms();
    if (!force && t - x->last_ev < 300) return;     /* অগ্রগতি সেকেন্ডে ~৩ বার */
    x->last_ev = t;
    dl_hex(x->peer_id, 16, hx);
    dl_esc(x->name, en, sizeof(en));
    dl_esc(x->path, ep, sizeof(ep));
    BROADCAST("XFER\t%016llx\t%s\t%s\t%s\t%llu\t%llu\t%s\t%s", (unsigned long long)x->tid, hx, x->out ? "out" : "in",
              xs_name[x->state], x->done, x->size, en, ep);
}

static void xfer_hist(xfer *x, char kind, const char *text)
{
    int pi = peer_by_id(x->peer_id);
    if (pi >= 0) history_add(&peers[pi], kind, x->tid, text);
}

static void xfer_finish(xfer *x, int state, const char *why)
{
    if (x->fd >= 0) { close(x->fd); x->fd = -1; }
    x->state = state;
    if (state == XS_DONE) xfer_hist(x, 'D', x->out ? "" : x->path);
    else xfer_hist(x, 'X', why ? why : xs_name[state]);
    xfer_event(x, 1);
}

static int send_simple(conn *c, int type, uint64_t ref, int tag, const void *v, size_t vl)
{
    uint8_t b[64], rb[8];
    size_t o = msg_head(b, type, rand64());
    put64(rb, ref);
    o = tlv_put(b, o, sizeof(b), DLT_REF, rb, 8);
    if (tag) o = tlv_put(b, o, sizeof(b), tag, v, vl);
    return conn_send_msg(c, b, o);
}

static void xfer_send_offer(xfer *x)
{
    conn *c = peer_conn(peer_by_id(x->peer_id));
    uint8_t b[400], sz[8];
    size_t o;
    if (!c) return;
    o = msg_head(b, DLM_FOFFER, x->tid);
    o = tlv_put(b, o, sizeof(b), DLT_FNAME, x->name, strlen(x->name));
    put64(sz, x->size);
    o = tlv_put(b, o, sizeof(b), DLT_FSIZE, sz, 8);
    conn_send_msg(c, b, o);
    x->last_offer = now_ms();
    logf_("offered %s (%llu bytes)", x->name, x->size);
}

/* SHA-256 আবার গোনা: ফাইলের প্রথম n বাইট (আবার শুরুর আগে) */
static int hash_prefix(int fd, br_sha256_context *h, unsigned long long n)
{
    static uint8_t buf[65536];
    br_sha256_init(h);
    if (lseek(fd, 0, SEEK_SET) < 0) return -1;
    while (n > 0) {
        ssize_t r = read(fd, buf, n > sizeof(buf) ? sizeof(buf) : (size_t)n);
        if (r <= 0) return -1;
        br_sha256_update(h, buf, (size_t)r);
        n -= (unsigned long long)r;
    }
    return 0;
}

/* সংযোগ গেলে: চলতি পাঠানো আবার "প্রস্তাব" অবস্থায় — পরের সংযোগে যেখানে থেমেছিল সেখান থেকে */
static void xfer_conn_lost(int pi)
{
    int i;
    for (i = 0; i < MAXXFER; i++) {
        xfer *x = &xfers[i];
        if (!x->used || memcmp(x->peer_id, peers[pi].id, 16)) continue;
        if (x->out && x->state == XS_RUN) {
            if (x->fd >= 0) { close(x->fd); x->fd = -1; }
            x->state = XS_OFFER;
            x->done_sent = 0;
            xfer_event(x, 1);
        }
    }
}

static void xfer_accept(xfer *x);

/* সংযোগ হলে: আমার না-শেষ প্রস্তাবগুলো আবার */
static void xfer_conn_ready(int pi)
{
    int i;
    for (i = 0; i < MAXXFER; i++) {
        if (!xfers[i].used || memcmp(xfers[i].peer_id, peers[pi].id, 16)) continue;
        if (xfers[i].out && xfers[i].state == XS_OFFER) xfer_send_offer(&xfers[i]);
        /* ১.২: আমি নিচ্ছিলাম — নিজেই আবার চাওয়া; প্রেরক এটা ভুলে গেলে (daemon আবার চালু) FCANCEL দেবে,
         * তখন আর অপেক্ষা নয় (আগে প্রতি ৫ সেকেন্ডে সংযোগের চেষ্টা চলতেই থাকত) */
        else if (!xfers[i].out && xfers[i].state == XS_RUN) xfer_accept(&xfers[i]);
    }
}

static int dir_part_path(uint64_t tid, char *out, size_t n)
{
    return snprintf(out, n, "%s/incoming/%016llx.part", dir, (unsigned long long)tid) < (int)n ? 0 : -1;
}

/* নিরাপদ নাম: পথ, শুরুর বিন্দু আর নিয়ন্ত্রণ-অক্ষর বাদ */
static void safe_name(const uint8_t *v, size_t l, char *out, size_t n)
{
    size_t i, o = 0;
    for (i = 0; i < l && o + 1 < n; i++) {
        uint8_t ch = v[i];
        if (ch == '/' || ch == '\\' || ch < 32 || ch == 127) ch = '_';
        if (o == 0 && ch == '.') ch = '_';
        out[o++] = (char)ch;
    }
    out[o] = 0;
    if (!out[0]) snprintf(out, n, "file");
}

static void final_path(const char *name, char *out, size_t n)
{
    struct stat st;
    int k;
    const char *dot = strrchr(name, '.');
    int base = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
    snprintf(out, n, "%s/%s", dl_dir, name);
    for (k = 1; stat(out, &st) == 0 && k < 1000; k++)
        snprintf(out, n, "%s/%.*s (%d)%s", dl_dir, base, name, k, dot && dot != name ? dot : "");
}

/* আমার দিকের গ্রহণ: .part থেকে যতটা আছে তার পর থেকে */
static void xfer_accept(xfer *x)
{
    conn *c = peer_conn(peer_by_id(x->peer_id));
    uint8_t ob[8];
    struct stat st;
    if (x->fd < 0) {
        mkdirs(dl_dir);
        x->fd = open(x->path, O_RDWR | O_CREAT, 0600);
        if (x->fd < 0) { xfer_finish(x, XS_FAIL, "cannot write the file"); return; }
        x->done = fstat(x->fd, &st) == 0 && (unsigned long long)st.st_size <= x->size ? (unsigned long long)st.st_size : 0;
        if (x->done && hash_prefix(x->fd, &x->sha, x->done) < 0) x->done = 0;
        if (!x->done) { br_sha256_init(&x->sha); if (ftruncate(x->fd, 0) < 0) { /* নতুন ফাইল — খালিই */ } }
        lseek(x->fd, (off_t)x->done, SEEK_SET);
        x->last_prog = x->done;
        if (x->done) logf_("resuming %s at %llu bytes", x->name, x->done);
    }
    x->state = XS_RUN;
    xfer_event(x, 1);
    if (!c) return;                                 /* সংযোগ এলে প্রস্তাব আবার আসবে, তখন পাঠানো */
    put64(ob, x->done);
    send_simple(c, DLM_FACCEPT, x->tid, DLT_OFFSET, ob, 8);
}

/* পাঠানোর দিক: জানালা অনুযায়ী কয়েকটা টুকরো; ফেরত 1 = আরো কাজ বাকি (poll অপেক্ষা ছোট) */
static int xfer_pump(void)
{
    static uint8_t b[DL_CHUNK + 64], data[DL_CHUNK];
    int i, busy = 0;
    for (i = 0; i < MAXXFER; i++) {
        xfer *x = &xfers[i];
        conn *c;
        int n;
        if (!x->used || !x->out) continue;
        if (x->state == XS_OFFER) {                 /* প্রস্তাব হারাতে পারে (দুই সংযোগ একসাথে) — ১৫ সেকেন্ডে আবার */
            if (now_ms() - x->last_offer >= 15000) xfer_send_offer(x);
            continue;
        }
        if (x->state != XS_RUN) continue;
        c = peer_conn(peer_by_id(x->peer_id));
        if (!c) continue;
        for (n = 0; n < 4 && x->done < x->size && x->done - x->acked < DL_WINDOW; n++) {
            size_t want = x->size - x->done > DL_CHUNK ? DL_CHUNK : (size_t)(x->size - x->done), o;
            ssize_t r = read(x->fd, data, want);
            uint8_t ob[8];
            if (r <= 0) { send_simple(c, DLM_FCANCEL, x->tid, 0, NULL, 0); xfer_finish(x, XS_FAIL, "cannot read the file"); break; }
            br_sha256_update(&x->sha, data, (size_t)r);
            o = msg_head(b, DLM_FCHUNK, x->tid);
            put64(ob, x->done);
            o = tlv_put(b, o, sizeof(b), DLT_OFFSET, ob, 8);
            o = tlv_put(b, o, sizeof(b), DLT_DATA, data, (size_t)r);
            if (conn_send_msg(c, b, o) < 0) { conn_close(peers[peer_by_id(x->peer_id)].conn, "send"); break; }
            x->done += (unsigned long long)r;
        }
        if (!x->used || x->state != XS_RUN || !peer_conn(peer_by_id(x->peer_id))) continue;
        if (x->done >= x->size && !x->done_sent) {  /* সব গেছে: পুরো ফাইলের hash */
            uint8_t h[32];
            size_t o;
            br_sha256_out(&x->sha, h);
            o = msg_head(b, DLM_FDONE, x->tid);
            o = tlv_put(b, o, sizeof(b), DLT_SHA256, h, 32);
            conn_send_msg(c, b, o);
            x->done_sent = 1;
        }
        xfer_event(x, 0);
        if (x->done < x->size && x->done - x->acked < DL_WINDOW) busy = 1;
    }
    return busy;
}

/* বার্তা (handle_msg থেকে) */
static void xfer_msg(int pi, const uint8_t *b, size_t n)
{
    peer *p = &peers[pi];
    conn *c = peer_conn(pi);
    uint64_t id = msg_id(b), ref = 0;
    size_t l = 0;
    const uint8_t *v = tlv_get(b, n, DLT_REF, &l);
    xfer *x;
    if (v && l == 8) ref = get64(v);
    switch (b[0]) {
    case DLM_FOFFER: {
        const uint8_t *nm = tlv_get(b, n, DLT_FNAME, &l);
        size_t sl = 0;
        const uint8_t *sz = tlv_get(b, n, DLT_FSIZE, &sl);
        char name[200], text[260];
        if (!nm || !sz || sl != 8) return;
        logf_("%s offers a file (%llu bytes)", p->name, get64(sz));
        x = xfer_find(id, p->id, 0);
        if (x && (x->state == XS_REJECT || x->state == XS_CANCEL || x->state == XS_FAIL)) {
            x->state = XS_ASK;                      /* ১.২: আগে বাতিল/ভুল হয়েছিল, এখন আবার পাঠাল — নতুন করে জিজ্ঞেস */
            {
                struct stat st;
                x->done = stat(x->path, &st) == 0 && (unsigned long long)st.st_size <= x->size ? (unsigned long long)st.st_size : 0;
            }
            p->unread++;
            xfer_event(x, 1);
            return;
        }
        if (x) {                                    /* একই ফাইল আবার: সংযোগ ভেঙেছিল */
            if (x->state == XS_RUN) xfer_accept(x);
            else if (x->state == XS_DONE && c) { uint8_t ok = 1; send_simple(c, DLM_FRESULT, id, DLT_OK, &ok, 1); }
            else if (x->state == XS_REJECT && c) send_simple(c, DLM_FREJECT, id, 0, NULL, 0);
            return;
        }
        if (!(x = xfer_new())) { if (c) send_simple(c, DLM_FREJECT, id, 0, NULL, 0); return; }
        safe_name(nm, l, name, sizeof(name));
        x->out = 0;
        x->tid = id;
        memcpy(x->peer_id, p->id, 16);
        snprintf(x->name, sizeof(x->name), "%s", name);
        x->size = get64(sz);
        dir_part_path(id, x->path, sizeof(x->path));
        {
            struct stat st;                         /* আগে অর্ধেক এসেছিল? (daemon আবার চালু হয়েছিল) */
            if (stat(x->path, &st) == 0 && (unsigned long long)st.st_size <= x->size) x->done = (unsigned long long)st.st_size;
        }
        x->state = XS_ASK;
        snprintf(text, sizeof(text), "%llu %s", x->size, x->name);
        if (!history_has(p, 'i', id)) { history_add(p, 'i', id, text); p->unread++; }
        xfer_event(x, 1);
        break;
    }
    case DLM_FACCEPT: {
        size_t ol = 0;
        const uint8_t *ov = tlv_get(b, n, DLT_OFFSET, &ol);
        unsigned long long off = ov && ol == 8 ? get64(ov) : 0;
        x = xfer_find(ref, p->id, 1);
        if (!x || (x->state != XS_OFFER && x->state != XS_RUN)) { if (c) send_simple(c, DLM_FCANCEL, ref, 0, NULL, 0); return; }
        if (x->state == XS_RUN) return;             /* ১.২: একই সংযোগে দ্বিতীয় ACCEPT (প্রস্তাব আবার + গ্রাহক নিজে) — চলছেই */
        if (off > x->size) off = 0;
        if (x->fd >= 0) close(x->fd);
        x->fd = open(x->path, O_RDONLY);
        if (x->fd < 0 || hash_prefix(x->fd, &x->sha, off) < 0) {
            if (c) send_simple(c, DLM_FCANCEL, ref, 0, NULL, 0);
            xfer_finish(x, XS_FAIL, "cannot read the file");
            return;
        }
        x->done = x->acked = off;
        x->done_sent = 0;
        x->state = XS_RUN;
        xfer_event(x, 1);
        break;
    }
    case DLM_FREJECT:
        if ((x = xfer_find(ref, p->id, 1)) && x->state < XS_DONE) xfer_finish(x, XS_REJECT, "declined");
        break;
    case DLM_FCANCEL:
        if ((x = xfer_find(ref, p->id, 1)) && x->state < XS_DONE) xfer_finish(x, XS_CANCEL, "cancelled");
        if ((x = xfer_find(ref, p->id, 0)) && x->state < XS_DONE) xfer_finish(x, XS_CANCEL, "cancelled");
        break;
    case DLM_FCHUNK: {
        size_t ol = 0, dl = 0;
        const uint8_t *ov = tlv_get(b, n, DLT_OFFSET, &ol), *d = tlv_get(b, n, DLT_DATA, &dl);
        x = xfer_find(id, p->id, 0);
        if (!x || x->state != XS_RUN || x->fd < 0 || !ov || ol != 8 || !d) return;
        if (get64(ov) != x->done || x->done + dl > x->size) return;     /* পুরোনো/ভুল টুকরো — বাদ */
        if (write(x->fd, d, dl) != (ssize_t)dl) {
            if (c) send_simple(c, DLM_FCANCEL, id, 0, NULL, 0);
            xfer_finish(x, XS_FAIL, "disk full?");
            return;
        }
        br_sha256_update(&x->sha, d, dl);
        x->done += dl;
        if (c && (x->done - x->last_prog >= DL_WINDOW / 4 || x->done == x->size)) {
            uint8_t ob[8];
            put64(ob, x->done);
            send_simple(c, DLM_FPROGRESS, id, DLT_OFFSET, ob, 8);
            x->last_prog = x->done;
        }
        xfer_event(x, 0);
        break;
    }
    case DLM_FPROGRESS: {
        size_t ol = 0;
        const uint8_t *ov = tlv_get(b, n, DLT_OFFSET, &ol);
        if ((x = xfer_find(ref, p->id, 1)) && ov && ol == 8 && x->state == XS_RUN) {
            unsigned long long a = get64(ov);
            if (a > x->acked && a <= x->done) x->acked = a;
        }
        break;
    }
    case DLM_FDONE: {
        size_t hl = 0;
        const uint8_t *h = tlv_get(b, n, DLT_SHA256, &hl);
        uint8_t mine[32], ok;
        char dest[600];
        x = xfer_find(id, p->id, 0);
        if (!x || x->state != XS_RUN || !h || hl != 32) return;
        br_sha256_out(&x->sha, mine);
        ok = x->done == x->size && !memcmp(mine, h, 32);
        if (c) send_simple(c, DLM_FRESULT, id, DLT_OK, &ok, 1);
        close(x->fd);
        x->fd = -1;
        if (!ok) { unlink(x->path); x->done = 0; xfer_finish(x, XS_FAIL, "the file arrived damaged - send it again"); return; }
        mkdirs(dl_dir);
        final_path(x->name, dest, sizeof(dest));
        if (rename(x->path, dest) == 0) snprintf(x->path, sizeof(x->path), "%s", dest);
        p->unread++;
        xfer_finish(x, XS_DONE, NULL);
        logf_("received %s (%llu bytes) from %s", x->name, x->size, p->name);
        break;
    }
    case DLM_FRESULT: {
        size_t kl = 0;
        const uint8_t *k = tlv_get(b, n, DLT_OK, &kl);
        if ((x = xfer_find(ref, p->id, 1)) && (x->state == XS_RUN || x->state == XS_OFFER)) {
            if (k && kl == 1 && k[0] == 1) { x->done = x->acked = x->size; xfer_finish(x, XS_DONE, NULL); }
            else xfer_finish(x, XS_FAIL, "the file arrived damaged - send it again");
        }
        break;
    }
    }
}

static void xfer_list(client *c)
{
    int i;
    for (i = 0; i < MAXXFER; i++)
        if (xfers[i].used) {
            char hx[33], en[420], ep[1300];
            xfer *x = &xfers[i];
            dl_hex(x->peer_id, 16, hx);
            dl_esc(x->name, en, sizeof(en));
            dl_esc(x->path, ep, sizeof(ep));
            client_send(c, "FILE\t%016llx\t%s\t%s\t%s\t%llu\t%llu\t%s\t%s", (unsigned long long)x->tid, hx,
                        x->out ? "out" : "in", xs_name[x->state], x->done, x->size, en, ep);
        }
    client_send(c, "END");
}

static xfer *xfer_by_tid(const char *s)
{
    unsigned long long t = strtoull(s, NULL, 16);
    int i;
    for (i = 0; i < MAXXFER; i++) if (xfers[i].used && xfers[i].tid == t) return &xfers[i];
    return NULL;
}

/* প্যানেলের আইকন: না-পড়া বার্তা + গ্রহণের অপেক্ষার ফাইল */
static void panel_update(int force)
{
    int i, n = 0;
    long t = now_ms();
    FILE *f;
    for (i = 0; i < MAXPEERS; i++) if (peers[i].used) n += peers[i].unread;
    if (!force && n == panel_unread && t - panel_at < 600000) return;   /* ১০ মিনিটে একবার নতুন (পুরোনো applet লুকায়) */
    panel_unread = n;
    panel_at = t;
    mkdir("/tmp/.rozpanel", 0755);
    f = fopen("/tmp/.rozpanel/rozdroplet.tmp", "w");
    if (!f) return;
    fprintf(f, "icon=/usr/share/icons/rozdroplet-tray.png\nclick=rozdroplet\n");
    if (n) fprintf(f, "text=%d\n", n);                /* নতুন বার্তা/ফাইলের সংখ্যা */
    fclose(f);
    rename("/tmp/.rozpanel/rozdroplet.tmp", "/tmp/.rozpanel/rozdroplet");
}

/* ---------------- প্রোগ্রামের কমান্ড ---------------- */
static int find_peer(const char *q)
{
    int i, hit = -1, n = 0;
    char hx[33];
    size_t ql = strlen(q);
    if (!ql) return -1;
    for (i = 0; i < MAXPEERS; i++)
        if (peers[i].used && !strcasecmp(peers[i].name, q)) { hit = i; n++; }
    if (n == 1) return hit;
    if (n > 1) return -2;
    for (i = 0; i < MAXPEERS; i++) {
        if (!peers[i].used) continue;
        peer_hex(&peers[i], hx);
        if (ql >= 4 && !strncasecmp(hx, q, ql)) { hit = i; n++; }
    }
    return n == 1 ? hit : n > 1 ? -2 : -1;
}

static int online(const peer *p) { return p->conn >= 0 || now_ms() - p->last_seen < 20000; }

static void client_cmd(client *c, char *line)
{
    char *f[4] = { NULL, NULL, NULL, NULL }, *s = line;
    int nf = 0, pi;
    while (nf < 4) {
        f[nf++] = s;
        if (nf == 3 && !strcmp(f[0], "SEND")) break;     /* বার্তার ভেতরে (ঢাকা) ট্যাব থাকে না, তবু শেষ ঘর পুরোটা */
        s = strchr(s, '\t');
        if (!s) break;
        *s++ = 0;
    }
    if (!strcmp(f[0], "ID")) {
        char hx[65];
        dl_hex(my_pub, 32, hx);
        client_send(c, "ID\t%s\t%s\t%s\t%d", my_name, my_fp, hx, tcp_port);
    } else if (!strcmp(f[0], "NAME") && nf >= 2) {
        dl_unesc(f[1]);
        if (!f[1][0] || strlen(f[1]) > DL_NAME_MAX) { client_send(c, "ERR\tname must be 1-%d bytes", DL_NAME_MAX); return; }
        snprintf(my_name, sizeof(my_name), "%s", f[1]);
        save_name();
        send_announce(bcast_addr, 0);
        client_send(c, "OK");
    } else if (!strcmp(f[0], "PEERS")) {
        int i;
        for (i = 0; i < MAXPEERS; i++) {
            peer *p = &peers[i];
            char hx[33], fp[32] = "-";
            struct in_addr ia;
            if (!p->used) continue;
            peer_hex(p, hx);
            if (p->have_pub) fp_of(p->pub, fp, sizeof(fp));
            ia.s_addr = p->ip;
            client_send(c, "PEER\t%s\t%s\t%s\t%d\t%d\t%s\t%s\t%d\t%d", hx, p->name, p->ip ? inet_ntoa(ia) : "-",
                        online(p), p->conn >= 0, p->have_pub ? (p->trusted ? "verified" : "new") : "seen", fp,
                        p->unread, p->samename);
        }
        client_send(c, "END");
    } else if (!strcmp(f[0], "SEND") && nf >= 3) {
        int i, slot = -1;
        if ((pi = find_peer(f[1])) < 0) { client_send(c, pi == -2 ? "ERR\tmore than one matches %s" : "ERR\tno such peer: %s", f[1]); return; }
        dl_unesc(f[2]);
        if (!f[2][0] || strlen(f[2]) > DL_TEXT_MAX) { client_send(c, "ERR\tmessage must be 1-%d bytes", DL_TEXT_MAX); return; }
        for (i = 0; i < MAXPEND; i++) if (!pend[i].used) { slot = i; break; }
        if (slot < 0) { client_send(c, "ERR\ttoo many messages waiting"); return; }
        pend[slot].used = 1;
        memcpy(pend[slot].id, peers[pi].id, 16);
        pend[slot].msgid = rand64();
        pend[slot].t = (long)(wall_ms() / 1000);
        snprintf(pend[slot].text, sizeof(pend[slot].text), "%s", f[2]);
        history_add(&peers[pi], '>', pend[slot].msgid, f[2]);
        client_send(c, "SENT\t%016llx\t%s", (unsigned long long)pend[slot].msgid,
                    peers[pi].conn >= 0 ? "now" : "queued");
        if (peers[pi].conn >= 0) flush_pending(pi);
        else try_connect_peer(pi);
    } else if (!strcmp(f[0], "TYPING") && nf >= 2) {
        if ((pi = find_peer(f[1])) >= 0 && peers[pi].conn >= 0 && conns[peers[pi].conn].state == C_READY) {
            uint8_t b[16];
            size_t o = msg_head(b, DLM_TYPING, rand64());
            conn_send_msg(&conns[peers[pi].conn], b, o);
        }
    } else if ((!strcmp(f[0], "VERIFY") || !strcmp(f[0], "FORGET") || !strcmp(f[0], "READ")) && nf >= 2) {
        if ((pi = find_peer(f[1])) < 0) { client_send(c, pi == -2 ? "ERR\tmore than one matches %s" : "ERR\tno such peer: %s", f[1]); return; }
        if (f[0][0] == 'R') { peers[pi].unread = 0; client_send(c, "OK"); return; }
        if (f[0][0] == 'V') {
            if (!peers[pi].have_pub) { client_send(c, "ERR\tnot connected yet - send a message first"); return; }
            peers[pi].trusted = 1;
        } else {
            int i;
            if (peers[pi].conn >= 0) conn_close(peers[pi].conn, NULL);
            for (i = 0; i < MAXPEND; i++) if (pend[i].used && !memcmp(pend[i].id, peers[pi].id, 16)) pend[i].used = 0;
            memset(&peers[pi], 0, sizeof(peers[pi]));
        }
        save_peers();
        update_samename();
        client_send(c, "OK");
    } else if (!strcmp(f[0], "ADD") && nf >= 2) {
        char host[64], *colon;
        struct in_addr ia;
        int port = DL_PORT;
        snprintf(host, sizeof(host), "%s", f[1]);
        if ((colon = strchr(host, ':')) != NULL) { *colon = 0; port = atoi(colon + 1); }
        if (inet_pton(AF_INET, host, &ia) != 1 || port <= 0 || port > 65535) { client_send(c, "ERR\tbad address %s", f[1]); return; }
        start_connect(ia.s_addr, (uint16_t)port);
        client_send(c, "OK");
    } else if (!strcmp(f[0], "WATCH")) {
        c->watch = 1;
        client_send(c, "OK");
    } else if (!strcmp(f[0], "SCAN")) {
        send_announce(bcast_addr, 1);
        client_send(c, "OK");
    } else if (!strcmp(f[0], "HISTPATH") && nf >= 2) {
        char hx[33];
        if ((pi = find_peer(f[1])) < 0) { client_send(c, "ERR\tno such peer: %s", f[1]); return; }
        peer_hex(&peers[pi], hx);
        client_send(c, "PATH\t%s/history/%s.log\t%s", dir, hx, peers[pi].name);
    } else if (!strcmp(f[0], "SENDFILE") && nf >= 3) {           /* ভাগ ২ */
        struct stat st;
        xfer *x;
        const char *base;
        uint8_t h[32];
        br_sha256_context tc;
        char text[260];
        if ((pi = find_peer(f[1])) < 0) { client_send(c, pi == -2 ? "ERR\tmore than one matches %s" : "ERR\tno such peer: %s", f[1]); return; }
        dl_unesc(f[2]);
        if (stat(f[2], &st) < 0 || !S_ISREG(st.st_mode)) { client_send(c, "ERR\tnot a file: %s", f[2]); return; }
        if (!(x = xfer_new())) { client_send(c, "ERR\ttoo many files at once"); return; }
        base = strrchr(f[2], '/');
        base = base ? base + 1 : f[2];
        x->out = 1;
        memcpy(x->peer_id, peers[pi].id, 16);
        snprintf(x->name, sizeof(x->name), "%s", base);
        snprintf(x->path, sizeof(x->path), "%s", f[2]);
        x->size = (unsigned long long)st.st_size;
        br_sha256_init(&tc);                        /* tid: একই ফাইল আবার পাঠালে একই (অপর দিকে আবার শুরু) */
        br_sha256_update(&tc, my_pub, 32);
        br_sha256_update(&tc, x->name, strlen(x->name));
        br_sha256_update(&tc, &x->size, sizeof(x->size));
        br_sha256_update(&tc, &st.st_mtime, sizeof(st.st_mtime));
        br_sha256_out(&tc, h);
        x->tid = get64(h);
        {
            int k;
            for (k = 0; k < MAXXFER; k++)           /* একই tid আগের পাঠানো থাকলে সেটা সরিয়ে */
                if (&xfers[k] != x && xfers[k].used && xfers[k].out && xfers[k].tid == x->tid &&
                    !memcmp(xfers[k].peer_id, x->peer_id, 16)) {
                    if (xfers[k].fd >= 0) close(xfers[k].fd);
                    xfers[k].used = 0;
                }
        }
        x->state = XS_OFFER;
        snprintf(text, sizeof(text), "%llu %s", x->size, x->name);
        history_add(&peers[pi], 'o', x->tid, text);
        client_send(c, "FILESENT\t%016llx\t%s", (unsigned long long)x->tid, peers[pi].conn >= 0 ? "now" : "queued");
        xfer_event(x, 1);
        if (peer_conn(pi)) xfer_send_offer(x);
        else try_connect_peer(pi);
    } else if ((!strcmp(f[0], "ACCEPT") || !strcmp(f[0], "REJECT") || !strcmp(f[0], "CANCEL")) && nf >= 2) {
        xfer *x = xfer_by_tid(f[1]);
        conn *pc;
        if (!x) { client_send(c, "ERR\tno such file transfer %s", f[1]); return; }
        pc = peer_conn(peer_by_id(x->peer_id));
        if (f[0][0] == 'A') {
            if (x->out || (x->state != XS_ASK && x->state != XS_FAIL)) { client_send(c, "ERR\tnothing to accept"); return; }
            xfer_accept(x);
        } else if (f[0][0] == 'R') {
            if (x->out || x->state != XS_ASK) { client_send(c, "ERR\tnothing to decline"); return; }
            if (pc) send_simple(pc, DLM_FREJECT, x->tid, 0, NULL, 0);
            xfer_finish(x, XS_REJECT, "declined");
        } else {
            if (x->state >= XS_DONE) { client_send(c, "ERR\talready finished"); return; }
            if (pc) send_simple(pc, DLM_FCANCEL, x->tid, 0, NULL, 0);
            if (!x->out) unlink(x->path);           /* অর্ধেক আসা ফাইল ফেলে দেওয়া */
            xfer_finish(x, XS_CANCEL, "cancelled");
        }
        client_send(c, "OK");
    } else if (!strcmp(f[0], "XFERS")) {
        xfer_list(c);
    } else if (!strcmp(f[0], "SETAVATAR") || !strcmp(f[0], "CLEARAVATAR")) {   /* ১.২ */
        static uint8_t buf[DL_AVATAR_MAX];
        char p[520];
        long len = 0;
        int k;
        snprintf(p, sizeof(p), "%s/avatar.png", dir);
        if (f[0][0] == 'S') {
            if (nf < 2) { client_send(c, "ERR\tusage: SETAVATAR path"); return; }
            dl_unesc(f[1]);
            len = read_small(f[1], buf, sizeof(buf));
            if (len < 8 || memcmp(buf, "\x89PNG", 4)) { client_send(c, "ERR\tthe picture must be a PNG under %d KB", DL_AVATAR_MAX / 1000); return; }
            if (write_small(p, buf, (size_t)len) < 0) { client_send(c, "ERR\tcannot save the picture"); return; }
        } else {
            unlink(p);
        }
        load_my_avatar();
        for (k = 0; k < MAXCONNS; k++)              /* এখন জোড়া সবাইকে নতুন ছবি */
            if (conns[k].used && conns[k].state == C_READY && conns[k].peer >= 0) send_avatar(&conns[k]);
        client_send(c, "OK");
        BROADCAST("AVATAR\tme");
    } else if (!strcmp(f[0], "STOP")) {
        client_send(c, "OK");
        quit = 1;
    } else client_send(c, "ERR\tunknown command %s", f[0]);
}

static void client_readable(int i)
{
    client *c = &clients[i];
    ssize_t r = read(c->fd, c->buf + c->len, sizeof(c->buf) - 1 - c->len);
    char *nl;
    if (r <= 0) { close(c->fd); memset(c, 0, sizeof(*c)); return; }
    c->len += (size_t)r;
    c->buf[c->len] = 0;
    while (clients[i].used && (nl = memchr(c->buf, '\n', c->len)) != NULL) {
        size_t l = (size_t)(nl - c->buf);
        char line[8192];
        memcpy(line, c->buf, l);
        line[l] = 0;
        memmove(c->buf, nl + 1, c->len - l - 1);
        c->len -= l + 1;
        if (l && line[l - 1] == '\r') line[l - 1] = 0;
        if (line[0]) client_cmd(c, line);
    }
    if (clients[i].used && c->len >= sizeof(c->buf) - 1) { close(c->fd); memset(c, 0, sizeof(*c)); }
}

/* ---------------- শুরু ---------------- */
static int open_sockets(void)
{
    struct sockaddr_in a;
    struct sockaddr_un u;
    int one = 1;
    ufd = socket(AF_INET, SOCK_DGRAM, 0);
    tfd = socket(AF_INET, SOCK_STREAM, 0);
    lfd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (ufd < 0 || tfd < 0 || lfd < 0) return -1;
    setsockopt(ufd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
    setsockopt(ufd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    setsockopt(tfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons((uint16_t)tcp_port);
    if (bind(ufd, (struct sockaddr *)&a, sizeof(a)) < 0) { logf_("cannot use UDP port %d", tcp_port); return -1; }
    if (bind(tfd, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(tfd, 8) < 0) { logf_("cannot use TCP port %d", tcp_port); return -1; }
    memset(&u, 0, sizeof(u));
    u.sun_family = AF_UNIX;
    snprintf(u.sun_path, sizeof(u.sun_path), "%s", sockpath);
    unlink(sockpath);
    if (bind(lfd, (struct sockaddr *)&u, sizeof(u)) < 0 || listen(lfd, 8) < 0) { logf_("cannot create %s", sockpath); return -1; }
    return 0;
}

int main(int argc, char **argv)
{
    const char *e;
    long last_ann = 0, last_prune = 0;   /* 1.3.0 */
    int i;
    int verbose = argc > 1 && !strcmp(argv[1], "-v");
    if (argc > 1 && !verbose) {
        fprintf(stderr, "usage: rozdropletd [-v]   (started by the desktop or by rozdroplet; -v = news on the screen; help rozdroplet)\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    if ((e = getenv("ROZDROPLET_DIR")) && *e) snprintf(dir, sizeof(dir), "%s", e);
    else snprintf(dir, sizeof(dir), "%s/.config/rozdroplet", (e = getenv("HOME")) && *e ? e : "/home");
    snprintf(sockpath, sizeof(sockpath), "%s", (e = getenv("ROZDROPLET_SOCK")) && *e ? e : DL_SOCK);
    if ((e = getenv("ROZDROPLET_PORT")) && atoi(e) > 0) tcp_port = udp_to = atoi(e);
    if ((e = getenv("ROZDROPLET_UDP_TO")) && atoi(e) > 0) udp_to = atoi(e);
    bcast_addr = htonl(INADDR_BROADCAST);
    if ((e = getenv("ROZDROPLET_BCAST")) && *e) { struct in_addr ia; if (inet_pton(AF_INET, e, &ia) == 1) bcast_addr = ia.s_addr; }
    mkdirs(dir);
    {
        char h[500];
        path_of(h, sizeof(h), "history");
        mkdir(h, 0700);
        path_of(h, sizeof(h), "incoming");         /* ভাগ ২ */
        mkdir(h, 0700);
    }
    snprintf(dl_dir, sizeof(dl_dir), "%s/Downloads/rozDroplet", (e = getenv("HOME")) && *e ? e : "/home");
    if (!verbose) {                                     /* খবর ফাইলে (শেষ ~২৫৬ KB); -v = পর্দায় */
        char lp[500];
        struct stat st;
        path_of(lp, sizeof(lp), "rozdropletd.log");
        if (stat(lp, &st) == 0 && st.st_size > 256 * 1024) unlink(lp);
        if (!freopen(lp, "a", stderr)) { /* না পারলে আগের মতো */ }
        setvbuf(stderr, NULL, _IONBF, 0);              /* প্রতিটা লাইন সাথে সাথে ফাইলে */
    }
    if (load_identity() < 0) { logf_("cannot read or create the identity in %s", dir); return 1; }
    load_my_avatar();                               /* ১.২ */
    load_peers();
    if (pipe(cpipe) < 0 || open_sockets() < 0) return 1;
    logf_("%s (%s) on port %d", my_name, my_fp, tcp_port);
    send_announce(bcast_addr, 1);
    last_ann = now_ms();

    while (!quit) {
        struct pollfd pf[4 + MAXCONNS + MAXCLIENTS];
        int map[4 + MAXCONNS + MAXCLIENTS], np = 0;
        long t;
        pf[np].fd = ufd; pf[np].events = POLLIN; map[np++] = -1;
        pf[np].fd = tfd; pf[np].events = POLLIN; map[np++] = -2;
        pf[np].fd = lfd; pf[np].events = POLLIN; map[np++] = -3;
        pf[np].fd = cpipe[0]; pf[np].events = POLLIN; map[np++] = -4;
        for (i = 0; i < MAXCONNS; i++) if (conns[i].used) { pf[np].fd = conns[i].fd; pf[np].events = POLLIN; map[np++] = i; }
        for (i = 0; i < MAXCLIENTS; i++) if (clients[i].used) { pf[np].fd = clients[i].fd; pf[np].events = POLLIN; map[np++] = 1000 + i; }
        for (i = 0; i < np; i++) pf[i].revents = 0;
        poll(pf, (unsigned)np, xfer_pump() ? 0 : 1000);  /* ভাগ ২: পাঠানোর কাজ থাকলে অপেক্ষা নয় */
        for (i = 0; i < np; i++) {
            if (!pf[i].revents) continue;
            if (map[i] == -1) udp_readable();
            else if (map[i] == -2) {
                struct sockaddr_in a;
                socklen_t al = sizeof(a);
                int fd = accept(tfd, (struct sockaddr *)&a, &al);
                if (fd >= 0) conn_new(fd, 0, a.sin_addr.s_addr);
            } else if (map[i] == -3) {
                int fd = accept(lfd, NULL, NULL), k;
                if (fd < 0) continue;
                for (k = 0; k < MAXCLIENTS; k++) if (!clients[k].used) break;
                if (k == MAXCLIENTS) { close(fd); continue; }
                memset(&clients[k], 0, sizeof(clients[k]));
                clients[k].used = 1;
                clients[k].fd = fd;
            } else if (map[i] == -4) {
                int res[2];
                if (read(cpipe[0], res, sizeof(res)) == sizeof(res) && res[0] >= 0) conn_new(res[0], 1, (uint32_t)res[1]);
            } else if (map[i] >= 1000) {
                if (clients[map[i] - 1000].used) client_readable(map[i] - 1000);
            } else if (conns[map[i]].used) conn_readable(map[i]);
        }
        t = now_ms();
        panel_update(0);
        if (t - last_prune >= 60000) { prune_peers(); last_prune = t; }   /* 1.3.0: মিনিটে একবার */
        if (t - last_ann >= 5000) {                     /* ৫ সেকেন্ডে একবার জানানো */
            send_announce(bcast_addr, 0);
            last_ann = t;
            for (i = 0; i < MAXPEERS; i++)
                if (peers[i].used && peers[i].conn < 0 && has_pending(peers[i].id) && t - peers[i].last_seen < 20000)
                    try_connect_peer(i);
        }
        for (i = 0; i < MAXCONNS; i++) {
            conn *c = &conns[i];
            if (!c->used) continue;
            if (c->state == C_HS && t - c->t0 > 10000) conn_close(i, "handshake timeout");
            else if (c->state == C_READY && t - c->last_rx > 90000) conn_close(i, "peer silent");
            else if (c->state == C_READY && t - c->last_ping > 30000) {   /* চুপ থাকলে ping — PONG-এ last_rx নতুন */
                uint8_t b[16];
                size_t o = msg_head(b, DLM_PING, rand64());
                c->last_ping = t;
                if (conn_send_msg(c, b, o) < 0) conn_close(i, "send");
            }
        }
    }
    for (i = 0; i < MAXCONNS; i++) if (conns[i].used) {
        uint8_t b[16];
        size_t o = msg_head(b, DLM_BYE, 0);
        if (conns[i].state == C_READY) conn_send_msg(&conns[i], b, o);
        conn_close(i, NULL);
    }
    for (i = 0; i < MAXXFER; i++) if (xfers[i].used && xfers[i].fd >= 0) close(xfers[i].fd);
    unlink("/tmp/.rozpanel/rozdroplet");            /* প্যানেল থেকে সরানো */
    unlink(sockpath);
    dl_wipe(my_priv, sizeof(my_priv));
    return 0;
}
