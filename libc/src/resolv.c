/* rozlibc — resolv.h-এর ফাংশন (ধাপ ৪২as): res_query আর DNS নাম পড়া/লেখা
 *
 * প্রশ্ন পাঠানো net.c-র __roz_dns_exchange (getaddrinfo-র একই পথ: resolv.conf-এর সার্ভার, UDP, random ID, উত্তরের
 * ঠিকানা/ID/প্রশ্ন যাচাই) — এখানে শুধু যেকোনো class/type, আর উত্তরের বাইট যেমন আছে তেমন ফেরত।
 * dn_comp নাম চাপে (compress) না — dnptrs উপেক্ষা করে পুরো নাম লেখে (বৈধ DNS, শুধু একটু বড়)। */
#include <resolv.h>
#include <netdb.h>
#include <string.h>
#include <errno.h>

int __roz_dns_exchange(const char *name, int qclass, int qtype, unsigned char *r, int rcap, int *rlen);

struct __res_state _res;

int res_init(void)
{
    _res.options |= RES_INIT | RES_DEFAULT;
    _res.retrans = 2;
    _res.retry = 3;
    return 0;
}

int res_query(const char *dname, int klass, int type, unsigned char *answer, int anslen)
{
    unsigned char r[NS_PACKETSZ];
    int n = 0, e, an;
    if (!dname || !answer || anslen < HFIXEDSZ) {
        h_errno = NO_RECOVERY;
        errno = EINVAL;
        return -1;
    }
    e = __roz_dns_exchange(dname, klass, type, r, (int)sizeof(r), &n);
    if (e) {
        h_errno = e == EAI_NONAME ? HOST_NOT_FOUND : TRY_AGAIN;   /* EAI_FAIL = SERVFAIL ইত্যাদি (glibc-ও TRY_AGAIN) */
        return -1;
    }
    memcpy(answer, r, (size_t)(n < anslen ? n : anslen));
    an = (r[6] << 8) | r[7];
    if ((r[3] & 0x0F) == NXDOMAIN) { h_errno = HOST_NOT_FOUND; return -1; }
    if (an == 0) { h_errno = NO_DATA; return -1; }
    return n;                                   /* anslen-এর বেশি হলে পুরো মাপ (ডাকা জন বড় বাফারে আবার ডাকে) */
}

int res_search(const char *dname, int klass, int type, unsigned char *answer, int anslen)
{
    return res_query(dname, klass, type, answer, anslen);   /* search domain নেই */
}

int res_ninit(res_state statp)
{
    if (!statp) { errno = EINVAL; return -1; }
    memset(statp, 0, sizeof(*statp));
    statp->options = RES_INIT | RES_DEFAULT;
    statp->retrans = 2;
    statp->retry = 3;
    return 0;
}

int res_nquery(res_state statp, const char *dname, int klass, int type, unsigned char *answer, int anslen)
{
    int r = res_query(dname, klass, type, answer, anslen);
    if (statp) statp->res_h_errno = r < 0 ? h_errno : 0;
    return r;
}

int res_nsearch(res_state statp, const char *dname, int klass, int type, unsigned char *answer, int anslen)
{
    return res_nquery(statp, dname, klass, type, answer, anslen);
}

void res_nclose(res_state statp)
{
    (void)statp;                                /* খোলা রাখা কিছু নেই */
}

/* msg-এর ভেতরের নাম src থেকে লেখায় ("mail.example.com"); ফেরত src-এ নামটা কত বাইট, বা -1 */
int dn_expand(const unsigned char *msg, const unsigned char *eom, const unsigned char *src, char *dst, int dstsiz)
{
    const unsigned char *p = src;
    int len = -1, out = 0, hops = 0;
    if (!msg || !eom || !src || !dst || dstsiz < 1 || src < msg || src >= eom) { errno = EMSGSIZE; return -1; }
    for (;;) {
        unsigned c;
        if (p >= eom) goto bad;
        c = *p;
        if ((c & 0xC0) == 0xC0) {               /* pointer: বার্তার অন্য জায়গায় বাকি নাম */
            unsigned off;
            if (p + 1 >= eom) goto bad;
            off = ((c & 0x3F) << 8) | p[1];
            if (len < 0) len = (int)(p + 2 - src);
            if (++hops > 64 || msg + off >= eom) goto bad;       /* ঘুরপাক বা বাইরে */
            p = msg + off;
            continue;
        }
        if (c & 0xC0) goto bad;                 /* 0x40/0x80: অজানা ধরন */
        if (c == 0) {
            if (len < 0) len = (int)(p + 1 - src);
            break;
        }
        if (p + 1 + c > eom) goto bad;
        if (out) {
            if (out + 1 >= dstsiz) goto bad;
            dst[out++] = '.';
        }
        {
            unsigned i;
            for (i = 1; i <= c; i++) {
                unsigned char ch = p[i];
                if (ch == '.' || ch == '\\') {  /* নামের অংশে '.' থাকলে "\." */
                    if (out + 2 >= dstsiz) goto bad;
                    dst[out++] = '\\';
                }
                if (out + 1 >= dstsiz) goto bad;
                dst[out++] = (char)ch;
            }
        }
        p += 1 + c;
    }
    dst[out] = '\0';                            /* মূল (root) নাম = "" */
    return len;
bad:
    errno = EMSGSIZE;
    return -1;
}

/* নাম পার হতে কত বাইট (pointer থাকলে সেখানেই শেষ), বা -1 */
int dn_skipname(const unsigned char *src, const unsigned char *eom)
{
    const unsigned char *p = src;
    if (!src || !eom) return -1;
    while (p < eom) {
        unsigned c = *p;
        if (c == 0) return (int)(p + 1 - src);
        if ((c & 0xC0) == 0xC0) return p + 2 <= eom ? (int)(p + 2 - src) : -1;
        if (c & 0xC0) return -1;
        p += 1 + c;
    }
    return -1;
}

/* "a.b.c" → 1a1b1c0 (চাপা ছাড়া); ফেরত লেখা বাইট, বা -1 */
int dn_comp(const char *src, unsigned char *dst, int dstsiz, unsigned char **dnptrs, unsigned char **lastdnptr)
{
    int n = 0;
    (void)dnptrs; (void)lastdnptr;
    if (!src || !dst || dstsiz < 1) { errno = EMSGSIZE; return -1; }
    if (src[0] == '.' && src[1] == '\0') src++;
    while (*src) {
        unsigned char lab[64];
        int l = 0;
        while (*src && *src != '.') {
            if (*src == '\\' && src[1]) src++;  /* "\." = নামের ভেতরের '.' */
            if (l >= 63) { errno = EMSGSIZE; return -1; }
            lab[l++] = (unsigned char)*src++;
        }
        if (l == 0) { errno = EMSGSIZE; return -1; }   /* ".." */
        if (*src == '.') src++;
        if (n + 1 + l + 1 > dstsiz || n + 1 + l > NS_MAXCDNAME) { errno = EMSGSIZE; return -1; }
        dst[n++] = (unsigned char)l;
        memcpy(dst + n, lab, (size_t)l);
        n += l;
    }
    if (n + 1 > dstsiz) { errno = EMSGSIZE; return -1; }
    dst[n++] = 0;
    return n;
}
