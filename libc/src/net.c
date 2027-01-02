/* rozlibc — socket wrapper, byte order, inet_*, DNS resolver (ধাপ ৯)
 *
 * নাম খোঁজার ক্রম: সংখ্যার ঠিকানা ("8.8.8.8") → /etc/hosts → DNS।
 * DNS: /etc/resolv.conf-এর "nameserver" (কার্নেল DHCP থেকে লেখে; না থাকলে 10.0.2.3,
 * QEMU-র DNS), UDP পোর্ট 53-এ A-রেকর্ডের প্রশ্ন, ২ সেকেন্ড অপেক্ষা, ৩ বার চেষ্টা।
 * ধাপ ৩৭থ: IPv6 — inet_pton/ntop, AAAA-রেকর্ড, resolv.conf-এর সব nameserver (IPv4 বা IPv6; প্রথমটা আগে),
 * getaddrinfo AF_INET6 (AF_UNSPEC-এ আগের মতো IPv4, নামের IPv4 না থাকলে তবেই IPv6), if_nametoindex। */

#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <unistd.h>
#include <sys/time.h>
#include <rozos.h>
#include <strings.h>                              /* ধাপ ৪১জ: strncasecmp */
#include <sys/random.h>                          /* ধাপ ৪১জ: DNS ID */

#define SYS_socket      41
#define SYS_connect     42
#define SYS_accept      43
#define SYS_sendto      44
#define SYS_recvfrom    45
#define SYS_sendmsg     46
#define SYS_recvmsg     47
#define SYS_shutdown    48
#define SYS_bind        49
#define SYS_listen      50
#define SYS_getsockname 51
#define SYS_getpeername 52
#define SYS_socketpair  53
#define SYS_setsockopt  54
#define SYS_getsockopt  55

#define SC(n, a, b, c, d, e, f) __syscall_ret(__syscall6((n), (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f)))

int socket(int d, int t, int p)                        { return (int)SC(SYS_socket, d, t, p, 0, 0, 0); }
int connect(int fd, const struct sockaddr *a, socklen_t l) { return (int)SC(SYS_connect, fd, a, l, 0, 0, 0); }
int bind(int fd, const struct sockaddr *a, socklen_t l)    { return (int)SC(SYS_bind, fd, a, l, 0, 0, 0); }
int listen(int fd, int b)                              { return (int)SC(SYS_listen, fd, b, 0, 0, 0, 0); }
int accept(int fd, struct sockaddr *a, socklen_t *l)   { return (int)SC(SYS_accept, fd, a, l, 0, 0, 0); }
int shutdown(int fd, int how)                          { return (int)SC(SYS_shutdown, fd, how, 0, 0, 0, 0); }
int getsockname(int fd, struct sockaddr *a, socklen_t *l) { return (int)SC(SYS_getsockname, fd, a, l, 0, 0, 0); }
int getpeername(int fd, struct sockaddr *a, socklen_t *l) { return (int)SC(SYS_getpeername, fd, a, l, 0, 0, 0); }
int setsockopt(int fd, int lv, int n, const void *v, socklen_t l) { return (int)SC(SYS_setsockopt, fd, lv, n, v, l, 0); }
int getsockopt(int fd, int lv, int n, void *v, socklen_t *l)      { return (int)SC(SYS_getsockopt, fd, lv, n, v, l, 0); }

/* ধাপ ৪০ছ */
int socketpair(int d, int t, int p, int sv[2])            { return (int)SC(SYS_socketpair, d, t, p, sv, 0, 0); }
ssize_t sendmsg(int fd, const struct msghdr *m, int flags) { return SC(SYS_sendmsg, fd, m, flags, 0, 0, 0); }
ssize_t recvmsg(int fd, struct msghdr *m, int flags)      { return SC(SYS_recvmsg, fd, m, flags, 0, 0, 0); }

ssize_t sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *to, socklen_t tl)
{
    return SC(SYS_sendto, fd, buf, len, flags, to, tl);
}

ssize_t recvfrom(int fd, void *buf, size_t len, int flags, struct sockaddr *from, socklen_t *fl)
{
    return SC(SYS_recvfrom, fd, buf, len, flags, from, fl);
}

ssize_t send(int fd, const void *buf, size_t len, int flags) { return sendto(fd, buf, len, flags, NULL, 0); }
ssize_t recv(int fd, void *buf, size_t len, int flags)       { return recvfrom(fd, buf, len, flags, NULL, NULL); }

int rozos_netinfo(int index, struct rozos_netinfo *out)
{
    return (int)SC(ROZOS_SYS_NETINFO, index, out, 0, 0, 0, 0);
}

int rozos_netconfig(unsigned ip, unsigned mask, unsigned gw, unsigned dns)
{
    return (int)SC(ROZOS_SYS_NETCONFIG, ip, mask, gw, dns, 0, 0);
}

/* ধাপ ৩৭থ: IPv6 তথ্য — একই syscall, তৃতীয় মান 6 */
int rozos_netinfo6(int index, struct rozos_netinfo6 *out)
{
    return (int)SC(ROZOS_SYS_NETINFO, index, out, 6, 0, 0, 0);
}

const struct in6_addr in6addr_any = IN6ADDR_ANY_INIT;
const struct in6_addr in6addr_loopback = IN6ADDR_LOOPBACK_INIT;

/* ধাপ ৩৭থ: interface নম্বর (sin6_scope_id) — কার্নেলের মতো: lo = 1, eth0 = 2, eth1 = 3 … (Linux-এর মতোই) */
#include <net/if.h>
unsigned if_nametoindex(const char *name)
{
    struct rozos_netinfo ni;
    int i;
    if (!name) return 0;
    if (!strcmp(name, "lo")) return 1;
    for (i = 0; i < 8 && rozos_netinfo(i, &ni) == 0; i++) {
        if (!strcmp(ni.name, name)) return (unsigned)i + 2;
    }
    errno = ENXIO;
    return 0;
}

char *if_indextoname(unsigned index, char *buf)
{
    struct rozos_netinfo ni;
    if (index == 1) { strcpy(buf, "lo"); return buf; }
    if (index < 2 || rozos_netinfo((int)index - 2, &ni) != 0) { errno = ENXIO; return NULL; }
    strncpy(buf, ni.name, IF_NAMESIZE - 1);
    buf[IF_NAMESIZE - 1] = '\0';
    return buf;
}

/* ---------- byte order (x86 = little endian) ---------- */

uint16_t htons(uint16_t v) { return (uint16_t)((v >> 8) | (v << 8)); }
uint16_t ntohs(uint16_t v) { return htons(v); }
uint32_t htonl(uint32_t v)
{
    return (v >> 24) | ((v >> 8) & 0xFF00) | ((v << 8) & 0xFF0000) | (v << 24);
}
uint32_t ntohl(uint32_t v) { return htonl(v); }

/* ---------- inet_* ---------- */

int inet_aton(const char *s, struct in_addr *out)
{
    unsigned long part[4];
    int n = 0;
    const char *p = s;
    for (;;) {
        char *end;
        if (!isdigit((unsigned char)*p)) return 0;
        part[n] = strtoul(p, &end, 10);
        if (part[n] > 255) return 0;
        n++;
        p = end;
        if (*p == '\0') break;
        if (*p != '.' || n == 4) return 0;
        p++;
    }
    if (n != 4) return 0;
    out->s_addr = htonl((uint32_t)((part[0] << 24) | (part[1] << 16) | (part[2] << 8) | part[3]));
    return 1;
}

in_addr_t inet_addr(const char *s)
{
    struct in_addr a;
    return inet_aton(s, &a) ? a.s_addr : INADDR_NONE;
}

/* ধাপ ৩৭থ: IPv6 লেখা (RFC 5952): সবচেয়ে লম্বা শূন্যের সারি (≥ ২ ঘর) "::", ছোট হাতের hex, ::ffff:a.b.c.d */
static const char *ntop6(const unsigned char *b, char *dst, socklen_t size)
{
    char t[INET6_ADDRSTRLEN + 4];
    int w[8], i, best = -1, bestlen = 0, cur = -1, curlen = 0, n = 0;
    for (i = 0; i < 8; i++) w[i] = b[2 * i] << 8 | b[2 * i + 1];
    for (i = 0; i < 8; i++) {
        if (w[i] == 0) {
            if (cur < 0) { cur = i; curlen = 0; }
            if (++curlen > bestlen) { best = cur; bestlen = curlen; }
        } else {
            cur = -1;
        }
    }
    if (bestlen < 2) best = -1;
    if (best == 0 && bestlen == 5 && w[5] == 0xffff) {
        n = snprintf(t, sizeof t, "::ffff:%u.%u.%u.%u", b[12], b[13], b[14], b[15]);
    } else {
        for (i = 0; i < 8; i++) {
            if (i == best) {
                n += snprintf(t + n, sizeof t - (size_t)n, "::");
                i += bestlen - 1;
                continue;
            }
            if (n && t[n - 1] != ':') t[n++] = ':';
            n += snprintf(t + n, sizeof t - (size_t)n, "%x", w[i]);
        }
        t[n] = '\0';
    }
    if ((socklen_t)strlen(t) >= size) { errno = ENOSPC; return NULL; }
    strcpy(dst, t);
    return dst;
}

/* ধাপ ৩৭থ: IPv6 পড়া — "::", শেষে IPv4 ("::ffff:1.2.3.4"); % নয় (scope getaddrinfo দেখে) */
static int pton6(const char *s, unsigned char *out)
{
    unsigned char a[16];
    int n = 0, gap = -1;
    memset(a, 0, sizeof a);
    if (s[0] == ':') {
        if (s[1] != ':') return 0;
        s++;
    }
    while (*s) {
        if (*s == ':') {
            if (gap >= 0) return 0;               /* দুবার "::" নয় */
            gap = n;
            s++;
            if (!*s) break;
            continue;
        }
        if (strchr(s, '.') && !strchr(s, ':')) { /* শেষে IPv4 */
            struct in_addr v4;
            if (n > 12 || !inet_aton(s, &v4)) return 0;
            memcpy(a + n, &v4.s_addr, 4);
            n += 4;
            break;
        }
        {
            unsigned v = 0;
            int k = 0;
            while (isxdigit((unsigned char)*s)) {
                if (++k > 4) return 0;
                v = v * 16 + (unsigned)(isdigit((unsigned char)*s) ? *s - '0' : (tolower((unsigned char)*s) - 'a' + 10));
                s++;
            }
            if (!k || n > 14) return 0;
            a[n++] = (unsigned char)(v >> 8);
            a[n++] = (unsigned char)v;
            if (*s == ':') {
                s++;
                if (!*s) return 0;                /* শেষে একা ':' নয় */
                if (*s == ':') continue;          /* "::" — উপরে ধরা হবে */
            } else if (*s) {
                return 0;
            }
        }
    }
    if (gap >= 0) {
        int tail = n - gap;
        if (n == 16) return 0;
        memmove(a + 16 - tail, a + gap, (size_t)tail);
        memset(a + gap, 0, (size_t)(16 - n));
    } else if (n != 16) {
        return 0;
    }
    memcpy(out, a, 16);
    return 1;
}

const char *inet_ntop(int af, const void *src, char *dst, socklen_t size)
{
    const unsigned char *b = (const unsigned char *)src;
    if (af == AF_INET6) return ntop6(b, dst, size);   /* ধাপ ৩৭থ */
    if (af != AF_INET) { errno = EAFNOSUPPORT; return NULL; }
    if (snprintf(dst, size, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]) >= (int)size) {
        errno = ENOSPC;
        return NULL;
    }
    return dst;
}

char *inet_ntoa(struct in_addr a)
{
    static char buf[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &a, buf, sizeof(buf));
    return buf;
}

int inet_pton(int af, const char *s, void *dst)
{
    if (af == AF_INET6) return pton6(s, (unsigned char *)dst);   /* ধাপ ৩৭থ */
    if (af != AF_INET) { errno = EAFNOSUPPORT; return -1; }
    return inet_aton(s, (struct in_addr *)dst);
}

/* ---------- নাম খোঁজা ---------- */

int h_errno;

static int lookup_hosts(const char *name, uint32_t *ip)
{
    FILE *f = fopen("/etc/hosts", "r");
    char line[256];
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        char *save, *addr, *tok;
        struct in_addr a;
        line[strcspn(line, "#\n")] = '\0';
        addr = strtok_r(line, " \t", &save);
        if (!addr || !inet_aton(addr, &a)) continue;
        while ((tok = strtok_r(NULL, " \t", &save))) {
            if (!strcasecmp(tok, name)) {
                *ip = a.s_addr;
                fclose(f);
                return 1;
            }
        }
    }
    fclose(f);
    return 0;
}

/* ধাপ ৩৭থ: /etc/hosts-এর IPv6 সারি */
static int lookup_hosts6(const char *name, unsigned char *ip6)
{
    FILE *f = fopen("/etc/hosts", "r");
    char line[256];
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        char *save, *addr, *tok;
        unsigned char a[16];
        line[strcspn(line, "#\n")] = '\0';
        addr = strtok_r(line, " \t", &save);
        if (!addr || !pton6(addr, a)) continue;
        while ((tok = strtok_r(NULL, " \t", &save))) {
            if (!strcasecmp(tok, name)) {
                memcpy(ip6, a, 16);
                fclose(f);
                return 1;
            }
        }
    }
    fclose(f);
    return 0;
}

/* ধাপ ৩৭থ: resolv.conf-এর সব nameserver (সর্বোচ্চ ৩; IPv4 বা IPv6), লেখার ক্রমে। না থাকলে 10.0.2.3।
 * আগের nameserver() (নিচে) থাকল — প্রথম IPv4-টা দেয়। */
struct ns_addr { int v6; unsigned char a[16]; };

static int nameservers(struct ns_addr *ns, int max)
{
    FILE *f = fopen("/etc/resolv.conf", "r");
    char line[128];
    int n = 0;
    if (f) {
        while (n < max && fgets(line, sizeof(line), f)) {
            char a[64];
            struct in_addr v4;
            if (sscanf(line, "nameserver %63s", a) != 1) continue;
            if (inet_aton(a, &v4)) { ns[n].v6 = 0; memcpy(ns[n].a, &v4.s_addr, 4); n++; }
            else if (pton6(a, ns[n].a)) { ns[n].v6 = 1; n++; }
        }
        fclose(f);
    }
    if (n == 0) {
        uint32_t q = htonl(0x0A000203);           /* 10.0.2.3: QEMU user-mode DNS */
        ns[0].v6 = 0;
        memcpy(ns[0].a, &q, 4);
        n = 1;
    }
    return n;
}

static __attribute__((unused)) uint32_t nameserver(void)   /* ধাপ ৩৭থ: আর ডাকা হয় না (nameservers() নিচে) */
{
    FILE *f = fopen("/etc/resolv.conf", "r");
    char line[128];
    struct in_addr a;
    a.s_addr = htonl(0x0A000203);                 /* 10.0.2.3: QEMU user-mode DNS */
    if (!f) return a.s_addr;
    while (fgets(line, sizeof(line), f)) {
        char ns[64];
        if (sscanf(line, "nameserver %63s", ns) == 1 && inet_aton(ns, &a)) break;
    }
    fclose(f);
    return a.s_addr;
}

/* DNS নাম লেখা: "www.google.com" → 3www6google3com0 */
static int encode_name(const char *name, unsigned char *out, int max)
{
    int n = 0;
    while (*name) {
        const char *dot = strchr(name, '.');
        int len = dot ? (int)(dot - name) : (int)strlen(name);
        if (len == 0 || len > 63 || n + len + 2 > max) return -1;
        out[n++] = (unsigned char)len;
        memcpy(out + n, name, (size_t)len);
        n += len;
        name += len;
        if (*name == '.') name++;
    }
    out[n++] = 0;
    return n;
}

/* উত্তরের ভেতরের নাম পার হওয়া (compression pointer সহ); ফেরত নতুন অবস্থান বা -1 */
static int skip_name(const unsigned char *m, int len, int pos)
{
    while (pos < len) {
        unsigned char c = m[pos];
        if (c == 0) return pos + 1;
        if ((c & 0xC0) == 0xC0) return pos + 2;
        pos += c + 1;
    }
    return -1;
}

/* ধাপ ৩৭থ: resolv.conf-এর প্রতিটা সার্ভার পালা করে (মোট চেষ্টা = max(৩, সার্ভারের সংখ্যা); একটা সার্ভার হলে আগের মতোই
 * ৩ বার)। ধাপ ৪২as: প্রশ্ন পাঠানো আর উত্তর যাচাই এখানে আলাদা — dns_query_t (A/AAAA) আর res_query (resolv.c, যেকোনো
 * ধরন) দুজনেই ডাকে। qclass 1 = IN। ফেরত 0 = r-এ উত্তর (*rlen বাইট; rcode 0 বা 3 = NXDOMAIN — ডাকা জন দেখে),
 * নইলে EAI_NONAME (নাম লেখা যায় না), EAI_FAIL (সার্ভার ভুল বলল) বা EAI_AGAIN (উত্তর নেই) */
int __roz_dns_exchange(const char *name, int qclass, int qtype, unsigned char *r, int rcap, int *rlen)
{
    unsigned char q[512];
    struct ns_addr nsl[3];
    struct timeval tv;
    int fd = -1, qlen, n, tries, nns, ntries, fail = EAI_AGAIN;
    uint16_t id;

    /* ধাপ ৪১জ: ID আন্দাজ করা না যায় — getrandom (আগে সময় ^ pid; বাইরের কেউ ভুল উত্তর ঢোকাতে পারত) */
    if (getrandom(&id, sizeof(id), 0) != (ssize_t)sizeof(id)) id = (uint16_t)(rozos_now_ms() ^ getpid());

    memset(q, 0, 12);
    q[0] = (unsigned char)(id >> 8);
    q[1] = (unsigned char)id;
    q[2] = 0x01;                                  /* recursion desired */
    q[5] = 1;                                     /* ১টা প্রশ্ন */
    n = encode_name(name, q + 12, (int)sizeof(q) - 16);
    if (n < 0) return EAI_NONAME;
    qlen = 12 + n;
    q[qlen++] = (unsigned char)(qtype >> 8); q[qlen++] = (unsigned char)qtype;    /* type: A (1), AAAA (28) ... */
    q[qlen++] = (unsigned char)(qclass >> 8); q[qlen++] = (unsigned char)qclass;  /* class IN (1) */

    nns = nameservers(nsl, 3);
    ntries = nns > 3 ? nns : 3;
    tv.tv_sec = 2;
    tv.tv_usec = 0;

    for (tries = 0; tries < ntries; tries++) {
        const struct ns_addr *srv = &nsl[tries % nns];
        struct sockaddr_in ns4;
        struct sockaddr_in6 ns6;
        if (fd >= 0) close(fd);
        fd = socket(srv->v6 ? AF_INET6 : AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) continue;                     /* এই ধরনের socket নেই — পরের সার্ভার */
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        if (srv->v6) {
            memset(&ns6, 0, sizeof(ns6));
            ns6.sin6_family = AF_INET6;
            ns6.sin6_port = htons(53);
            memcpy(&ns6.sin6_addr, srv->a, 16);
            if (sendto(fd, q, (size_t)qlen, 0, (struct sockaddr *)&ns6, sizeof(ns6)) < 0) continue;
        } else {
            memset(&ns4, 0, sizeof(ns4));
            ns4.sin_family = AF_INET;
            ns4.sin_port = htons(53);
            memcpy(&ns4.sin_addr.s_addr, srv->a, 4);
            if (sendto(fd, q, (size_t)qlen, 0, (struct sockaddr *)&ns4, sizeof(ns4)) < 0) continue;
        }
        /* ধাপ ৪১জ: উত্তর যাচাই — যাকে প্রশ্ন পাঠানো হয়েছে সেই ঠিকানা আর port 53 থেকে, ID আর প্রশ্ন হুবহু, QR বিট;
         * না মিললে ফেলে দিয়ে আবার শোনা (সর্বোচ্চ ৮টা)। আগে যেকোনো ঠিকানার ID-মেলা উত্তর মেনে নেওয়া হতো */
        {
            int got = 0, k;
            for (k = 0; k < 8 && !got; k++) {
                struct sockaddr_storage from;
                socklen_t fl = sizeof(from);
                n = (int)recvfrom(fd, r, (size_t)rcap, 0, (struct sockaddr *)&from, &fl);
                if (n < 0) break;                 /* সময় শেষ */
                if (n < qlen || r[0] != q[0] || r[1] != q[1] || !(r[2] & 0x80)) continue;
                if (r[4] != 0 || r[5] != 1 || strncasecmp((const char *)r + 12, (const char *)q + 12, (size_t)(qlen - 12)))
                    continue;                     /* প্রশ্ন মেলে না */
                if (srv->v6) {
                    const struct sockaddr_in6 *f6 = (const struct sockaddr_in6 *)&from;
                    if (from.ss_family != AF_INET6 || f6->sin6_port != htons(53) || memcmp(&f6->sin6_addr, srv->a, 16))
                        continue;
                } else {
                    const struct sockaddr_in *f4 = (const struct sockaddr_in *)&from;
                    if (from.ss_family != AF_INET || f4->sin_port != htons(53) || memcmp(&f4->sin_addr.s_addr, srv->a, 4))
                        continue;
                }
                got = 1;
            }
            if (!got) continue;                   /* সময় শেষ বা শুধু ভুল উত্তর — আবার / পরের সার্ভার */
        }
        if ((r[3] & 0x0F) != 0 && (r[3] & 0x0F) != 3) { fail = EAI_FAIL; continue; }   /* ধাপ ৪১জ: SERVFAIL ইত্যাদি — পরের সার্ভার */
        close(fd);
        *rlen = n;
        return 0;
    }
    if (fd >= 0) close(fd);
    return fail;
}

/* ধাপ ৩৭থ: qtype 1 (A, ৪ বাইট) বা 28 (AAAA, ১৬ বাইট)।
 * আগে: dns_query(name, uint32_t *ip) — শুধু A, শুধু nameserver()-এর IPv4 সার্ভার */
static int dns_query_t(const char *name, int qtype, unsigned char *out)
{
    unsigned char r[512];
    int n, pos, an, i, alen = qtype == 28 ? 16 : 4;
    int e = __roz_dns_exchange(name, 1, qtype, r, (int)sizeof(r), &n);
    if (e) return e;
    if ((r[3] & 0x0F) == 3) return EAI_NONAME;   /* NXDOMAIN */
    an = (r[6] << 8) | r[7];
    pos = skip_name(r, n, 12);
    if (pos < 0) return EAI_AGAIN;               /* আগের মতো: ভাঙা উত্তর = আর চেষ্টা নয় */
    pos += 4;
    for (i = 0; i < an && pos > 0 && pos + 10 <= n; i++) {
        int type, rdlen;
        pos = skip_name(r, n, pos);
        if (pos < 0 || pos + 10 > n) break;
        type = (r[pos] << 8) | r[pos + 1];
        rdlen = (r[pos + 8] << 8) | r[pos + 9];
        pos += 10;
        if (type == qtype && rdlen == alen && pos + alen <= n) {   /* A/AAAA রেকর্ড (CNAME পার হয়ে) */
            memcpy(out, r + pos, (size_t)alen);
            return 0;
        }
        pos += rdlen;
    }
    return EAI_NONAME;
}

static int dns_query(const char *name, uint32_t *ip)
{
    return dns_query_t(name, 1, (unsigned char *)ip);
}

static int resolve(const char *name, uint32_t *ip)
{
    struct in_addr a;
    if (inet_aton(name, &a)) { *ip = a.s_addr; return 0; }
    if (!strcasecmp(name, "localhost")) { *ip = htonl(INADDR_LOOPBACK); return 0; }
    if (lookup_hosts(name, ip)) return 0;
    return dns_query(name, ip);
}

/* ধাপ ৩৭থ: নাম → IPv6 (সংখ্যা, "localhost" = ::1, /etc/hosts, DNS AAAA) */
static int resolve6(const char *name, unsigned char *ip6)
{
    if (pton6(name, ip6)) return 0;
    if (!strcasecmp(name, "localhost")) { memcpy(ip6, &in6addr_loopback, 16); return 0; }
    if (lookup_hosts6(name, ip6)) return 0;
    return dns_query_t(name, 28, ip6);
}

struct hostent *gethostbyname(const char *name)
{
    static struct hostent he;
    static char namebuf[256];
    static uint32_t addr;
    static char *list[2];
    static char *aliases[1];
    int r = resolve(name, &addr);
    if (r != 0) {
        h_errno = r == EAI_AGAIN ? TRY_AGAIN : HOST_NOT_FOUND;
        return NULL;
    }
    strncpy(namebuf, name, sizeof(namebuf) - 1);
    list[0] = (char *)&addr;
    list[1] = NULL;
    aliases[0] = NULL;
    he.h_name = namebuf;
    he.h_aliases = aliases;
    he.h_addrtype = AF_INET;
    he.h_length = 4;
    he.h_addr_list = list;
    return &he;
}

/* ---------- ধাপ ৪০জ: getservbyname / getservbyport ---------- */

static const struct { const char *name, *alias; unsigned short port; char tcp, udp; } services[] = {
    { "echo", NULL, 7, 1, 1 },          { "discard", "sink", 9, 1, 1 },     { "daytime", NULL, 13, 1, 1 },
    { "chargen", "ttytst", 19, 1, 1 },  { "ftp-data", NULL, 20, 1, 0 },     { "ftp", NULL, 21, 1, 0 },
    { "ssh", NULL, 22, 1, 0 },          { "telnet", NULL, 23, 1, 0 },       { "smtp", "mail", 25, 1, 0 },
    { "time", "timserver", 37, 1, 1 },  { "domain", NULL, 53, 1, 1 },       { "bootps", NULL, 67, 0, 1 },
    { "bootpc", NULL, 68, 0, 1 },       { "tftp", NULL, 69, 0, 1 },         { "gopher", NULL, 70, 1, 0 },
    { "finger", NULL, 79, 1, 0 },       { "http", "www", 80, 1, 0 },        { "kerberos", "kerberos5", 88, 1, 1 },
    { "pop3", "pop-3", 110, 1, 0 },     { "sunrpc", "portmapper", 111, 1, 1 }, { "nntp", "readnews", 119, 1, 0 },
    { "ntp", NULL, 123, 0, 1 },         { "netbios-ns", NULL, 137, 0, 1 },  { "netbios-dgm", NULL, 138, 0, 1 },
    { "netbios-ssn", NULL, 139, 1, 0 }, { "imap2", "imap", 143, 1, 0 },     { "snmp", NULL, 161, 1, 1 },
    { "snmp-trap", "snmptrap", 162, 1, 1 }, { "irc", NULL, 194, 1, 1 },     { "ldap", NULL, 389, 1, 1 },
    { "https", NULL, 443, 1, 1 },       { "microsoft-ds", NULL, 445, 1, 1 }, { "submissions", "smtps", 465, 1, 0 },
    { "syslog", NULL, 514, 0, 1 },      { "printer", "spooler", 515, 1, 0 }, { "dhcpv6-client", NULL, 546, 0, 1 },
    { "dhcpv6-server", NULL, 547, 0, 1 }, { "submission", NULL, 587, 1, 0 }, { "ipp", NULL, 631, 1, 0 },
    { "ldaps", NULL, 636, 1, 1 },       { "rsync", NULL, 873, 1, 0 },       { "ftps", NULL, 990, 1, 0 },
    { "imaps", NULL, 993, 1, 0 },       { "pop3s", NULL, 995, 1, 0 },       { "socks", NULL, 1080, 1, 0 },
    { "nfs", NULL, 2049, 1, 1 },        { "mysql", NULL, 3306, 1, 0 },      { "postgresql", "postgres", 5432, 1, 0 },
    { "mdns", NULL, 5353, 0, 1 },       { "x11", "x11-0", 6000, 1, 0 },     { "http-alt", "webcache", 8080, 1, 0 },
};

/* name NULL হলে port দিয়ে (হোস্টের বাইট-ক্রমে) */
static struct servent *find_service(const char *name, int port, const char *proto)
{
    static struct servent se;
    static char *aliases[2];
    size_t i;
    int tcp = !proto || !strcmp(proto, "tcp"), udp = !proto || !strcmp(proto, "udp");
    for (i = 0; i < sizeof(services) / sizeof(services[0]); i++) {
        if (!((tcp && services[i].tcp) || (udp && services[i].udp))) continue;
        if (name ? strcmp(name, services[i].name) && (!services[i].alias || strcmp(name, services[i].alias))
                 : port != services[i].port) continue;
        aliases[0] = (char *)(uintptr_t)services[i].alias;
        se.s_name = (char *)(uintptr_t)services[i].name;
        se.s_aliases = aliases;
        se.s_port = htons(services[i].port);
        se.s_proto = tcp && services[i].tcp ? "tcp" : "udp";
        return &se;
    }
    return NULL;
}

struct servent *getservbyname(const char *name, const char *proto) { return find_service(name, 0, proto); }
struct servent *getservbyport(int port, const char *proto) { return find_service(NULL, ntohs((uint16_t)port), proto); }

/* নাম → পোর্ট; -1 = জানা নেই (getaddrinfo — থ্রেডে নিরাপদ, স্থির জায়গা ছোঁয় না) */
static int service_port(const char *name)
{
    size_t i;
    for (i = 0; i < sizeof(services) / sizeof(services[0]); i++) {
        if (!strcmp(name, services[i].name) || (services[i].alias && !strcmp(name, services[i].alias))) return services[i].port;
    }
    return -1;
}

/* ধাপ ৩৭থ: AF_INET6 ও AF_UNSPEC-এ IPv6। AF_UNSPEC-এ আগের মতোই আগে IPv4 — নামের IPv4 না থাকলে (NONAME) তবেই
 * AAAA (এতে পুরোনো প্রোগ্রামের আচরণ আর গতি বদলায় না)। সংখ্যার IPv6 ("::1", "fe80::1%eth0") সরাসরি।
 * আগে: hints-এ AF_INET ছাড়া কিছু হলে EAI_FAMILY। */
int getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                struct addrinfo **res)
{
    struct addrinfo *ai;
    struct sockaddr_in *sa;
    uint32_t ip = 0;
    long port = 0;
    int r, fam = hints ? hints->ai_family : AF_UNSPEC, use6 = 0;
    unsigned char ip6[16];
    unsigned scope = 0;

    if (fam != AF_UNSPEC && fam != AF_INET && fam != AF_INET6) return EAI_FAMILY;
    if (fam == AF_INET6) use6 = 1;
    if (service) {
        char *end;
        port = strtol(service, &end, 10);
        if (*end) {
            port = service_port(service);        /* ধাপ ৪০জ: আগে শুধু http, https, domain */
            if (port < 0) return EAI_SERVICE;
        }
    }
    if (node) {
        char host[INET6_ADDRSTRLEN + IF_NAMESIZE + 2];
        const char *pct = strchr(node, '%');
        struct in_addr a;
        /* সংখ্যার IPv6, শেষে "%eth0" বা "%2" (link-local-এর কার্ড) থাকতে পারে */
        if (strlen(node) < sizeof(host)) {
            strcpy(host, node);
            if (pct) host[pct - node] = '\0';
        } else {
            host[0] = '\0';
        }
        if (host[0] && pton6(host, ip6)) {
            if (fam == AF_INET) return EAI_NONAME;
            use6 = 1;
            if (pct) {
                char *end;
                scope = (unsigned)strtoul(pct + 1, &end, 10);
                if (*end || end == pct + 1) scope = if_nametoindex(pct + 1);
                if (!scope) return EAI_NONAME;
            }
        } else if (inet_aton(node, &a)) {
            if (fam == AF_INET6) return EAI_NONAME;
            ip = a.s_addr;
        } else if (hints && (hints->ai_flags & AI_NUMERICHOST)) {
            return EAI_NONAME;
        } else if (use6) {
            if ((r = resolve6(node, ip6)) != 0) return r;
        } else if ((r = resolve(node, &ip)) != 0) {
            if (r != EAI_NONAME || fam == AF_INET || resolve6(node, ip6) != 0) return r;
            use6 = 1;                            /* নামের শুধু IPv6 আছে */
        }
    } else if (use6) {
        memcpy(ip6, (hints && (hints->ai_flags & AI_PASSIVE)) ? &in6addr_any : &in6addr_loopback, 16);
    } else {
        ip = (hints && (hints->ai_flags & AI_PASSIVE)) ? INADDR_ANY : htonl(INADDR_LOOPBACK);
    }
    if (use6) {
        struct sockaddr_in6 *s6;
        ai = (struct addrinfo *)calloc(1, sizeof(*ai) + sizeof(*s6));
        if (!ai) return EAI_MEMORY;
        s6 = (struct sockaddr_in6 *)(ai + 1);
        s6->sin6_family = AF_INET6;
        s6->sin6_port = htons((uint16_t)port);
        memcpy(&s6->sin6_addr, ip6, 16);
        s6->sin6_scope_id = scope;
        ai->ai_family = AF_INET6;
        ai->ai_addrlen = sizeof(*s6);
        ai->ai_addr = (struct sockaddr *)s6;
    } else {
        ai = (struct addrinfo *)calloc(1, sizeof(*ai) + sizeof(*sa));
        if (!ai) return EAI_MEMORY;
        sa = (struct sockaddr_in *)(ai + 1);
        sa->sin_family = AF_INET;
        sa->sin_port = htons((uint16_t)port);
        sa->sin_addr.s_addr = ip;
        ai->ai_family = AF_INET;
        ai->ai_addrlen = sizeof(*sa);
        ai->ai_addr = (struct sockaddr *)sa;
    }
    ai->ai_socktype = hints && hints->ai_socktype ? hints->ai_socktype : SOCK_STREAM;
    ai->ai_protocol = hints ? hints->ai_protocol : 0;
    if (node && hints && (hints->ai_flags & AI_CANONNAME)) ai->ai_canonname = strdup(node);
    *res = ai;
    return 0;
}

void freeaddrinfo(struct addrinfo *res)
{
    while (res) {
        struct addrinfo *next = res->ai_next;
        free(res->ai_canonname);
        free(res);
        res = next;
    }
}

const char *gai_strerror(int err)
{
    switch (err) {
    case 0:           return "success";
    case EAI_NONAME:  return "name not found";
    case EAI_AGAIN:   return "DNS server did not answer (try again)";
    case EAI_FAIL:    return "DNS failure";
    case EAI_FAMILY:  return "address family not supported";
    case EAI_MEMORY:  return "out of memory";
    case EAI_SERVICE: return "unknown service";
    case EAI_SYSTEM:  return "system error";
    }
    return "unknown error";
}

/* ধাপ ৩২ক: getnameinfo — ঠিকানা → লেখা। শুধু সংখ্যায় (rozOS-এ reverse DNS নেই): নাম চাইলেও
 * সংখ্যা দেয়, শুধু NI_NAMEREQD দিলে EAI_NONAME। IPv4 (AF_INET)। ধাপ ৩৭থ: AF_INET6-ও ("fe80::1%eth0")। */
int getnameinfo(const struct sockaddr *sa, socklen_t salen, char *host, socklen_t hostlen,
                char *serv, socklen_t servlen, int flags)
{
    const struct sockaddr_in *in = (const struct sockaddr_in *)sa;
    if (sa && sa->sa_family == AF_INET6 && salen >= (socklen_t)sizeof(struct sockaddr_in6)) {
        const struct sockaddr_in6 *in6 = (const struct sockaddr_in6 *)sa;
        if (host && hostlen) {
            char ifn[IF_NAMESIZE];
            if (flags & NI_NAMEREQD) return EAI_NONAME;
            if (!inet_ntop(AF_INET6, &in6->sin6_addr, host, hostlen)) return EAI_SYSTEM;
            if (in6->sin6_scope_id && IN6_IS_ADDR_LINKLOCAL(&in6->sin6_addr)) {
                size_t l = strlen(host);
                if (!if_indextoname(in6->sin6_scope_id, ifn)) snprintf(ifn, sizeof ifn, "%u", in6->sin6_scope_id);
                if (snprintf(host + l, hostlen - l, "%%%s", ifn) >= (int)(hostlen - l)) return EAI_SYSTEM;
            }
        }
        if (serv && servlen) {
            if (snprintf(serv, servlen, "%u", (unsigned)ntohs(in6->sin6_port)) >= (int)servlen) return EAI_SYSTEM;
        }
        return 0;
    }
    if (!sa || salen < (socklen_t)sizeof(struct sockaddr_in) || sa->sa_family != AF_INET) return EAI_FAMILY;
    if (host && hostlen) {
        if (flags & NI_NAMEREQD) return EAI_NONAME;
        if (!inet_ntop(AF_INET, &in->sin_addr, host, hostlen)) return EAI_SYSTEM;
    }
    if (serv && servlen) {
        if (snprintf(serv, servlen, "%u", (unsigned)ntohs(in->sin_port)) >= (int)servlen) return EAI_SYSTEM;
    }
    return 0;
}

/* ---------- ধাপ ১০: র‍্যান্ডম ---------- */

#include <sys/random.h>

ssize_t getrandom(void *buf, size_t len, unsigned flags)
{
    return __syscall_ret(__syscall3(318, buf, len, flags));
}

int getentropy(void *buf, size_t len)
{
    if (len > 256) {
        errno = EIO;
        return -1;
    }
    return getrandom(buf, len, 0) == (ssize_t)len ? 0 : -1;
}
