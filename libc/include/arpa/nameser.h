/* rozlibc — arpa/nameser.h (ধাপ ৪২as): DNS বার্তার গঠন আর নম্বর (BIND/glibc-র নাম) — res_query-র উত্তর পড়ার জন্য
 *
 *   unsigned char ans[1024];
 *   int n = res_query("_imaps._tcp.gmail.com", C_IN, T_SRV, ans, sizeof ans);   // resolv.h
 *   const HEADER *h = (const HEADER *)ans;  int answers = ntohs(h->ancount);   // গোনাগুলো network ক্রমে
 *
 * উত্তরের ভেতরের সংখ্যা network (big-endian) ক্রমে: GETSHORT/GETLONG (বা NS_GET16/NS_GET32) পড়ে আর পয়েন্টার
 * এগোয়। নাম পড়তে dn_expand, পার হতে dn_skipname (resolv.h)। */
#ifndef _ARPA_NAMESER_H
#define _ARPA_NAMESER_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <sys/types.h>

#ifndef _ROZ_U_CHAR
#define _ROZ_U_CHAR
typedef unsigned char  u_char;
typedef unsigned short u_short;
typedef unsigned int   u_int;
typedef unsigned long  u_long;
#endif

#define NS_PACKETSZ  512     /* UDP-র সাধারণ সীমা */
#define NS_MAXDNAME  1025    /* নামের সবচেয়ে বড় লেখা */
#define NS_MAXCDNAME 255     /* চাপা (compressed) নাম */
#define NS_MAXLABEL  63
#define NS_HFIXEDSZ  12      /* HEADER */
#define NS_QFIXEDSZ  4       /* প্রশ্নের type + class */
#define NS_RRFIXEDSZ 10      /* রেকর্ডের type, class, ttl, rdlength */
#define NS_INT32SZ   4
#define NS_INT16SZ   2
#define NS_INT8SZ    1
#define NS_INADDRSZ  4
#define NS_IN6ADDRSZ 16
#define NS_DEFAULTPORT 53

#define PACKETSZ  NS_PACKETSZ
#define MAXDNAME  NS_MAXDNAME
#define MAXCDNAME NS_MAXCDNAME
#define MAXLABEL  NS_MAXLABEL
#define HFIXEDSZ  NS_HFIXEDSZ
#define QFIXEDSZ  NS_QFIXEDSZ
#define RRFIXEDSZ NS_RRFIXEDSZ
#define INT32SZ   NS_INT32SZ
#define INT16SZ   NS_INT16SZ
#define INADDRSZ  NS_INADDRSZ
#define IN6ADDRSZ NS_IN6ADDRSZ
#define NAMESERVER_PORT NS_DEFAULTPORT

typedef enum __ns_class {
    ns_c_invalid = 0, ns_c_in = 1, ns_c_chaos = 3, ns_c_hs = 4, ns_c_none = 254, ns_c_any = 255
} ns_class;

typedef enum __ns_type {
    ns_t_invalid = 0, ns_t_a = 1, ns_t_ns = 2, ns_t_cname = 5, ns_t_soa = 6, ns_t_ptr = 12,
    ns_t_hinfo = 13, ns_t_mx = 15, ns_t_txt = 16, ns_t_aaaa = 28, ns_t_srv = 33, ns_t_naptr = 35,
    ns_t_opt = 41, ns_t_ds = 43, ns_t_rrsig = 46, ns_t_dnskey = 48, ns_t_https = 65, ns_t_caa = 257,
    ns_t_any = 255
} ns_type;

typedef enum __ns_rcode {
    ns_r_noerror = 0, ns_r_formerr = 1, ns_r_servfail = 2, ns_r_nxdomain = 3, ns_r_notimpl = 4, ns_r_refused = 5
} ns_rcode;

/* পুরোনো (arpa/nameser_compat.h) নাম */
#define C_IN    ns_c_in
#define C_CHAOS ns_c_chaos
#define C_HS    ns_c_hs
#define C_ANY   ns_c_any
#define T_A     ns_t_a
#define T_NS    ns_t_ns
#define T_CNAME ns_t_cname
#define T_SOA   ns_t_soa
#define T_PTR   ns_t_ptr
#define T_HINFO ns_t_hinfo
#define T_MX    ns_t_mx
#define T_TXT   ns_t_txt
#define T_AAAA  ns_t_aaaa
#define T_SRV   ns_t_srv
#define T_NAPTR ns_t_naptr
#define T_ANY   ns_t_any
#define NOERROR  ns_r_noerror
#define FORMERR  ns_r_formerr
#define SERVFAIL ns_r_servfail
#define NXDOMAIN ns_r_nxdomain
#define NOTIMP   ns_r_notimpl
#define REFUSED  ns_r_refused

/* বার্তার প্রথম ১২ বাইট (x86: little-endian bitfield ক্রম — glibc-র মতো) */
typedef struct {
    unsigned id :16;
    unsigned rd :1;         /* recursion চাওয়া */
    unsigned tc :1;         /* কেটে ছোট করা (truncated) */
    unsigned aa :1;         /* authoritative */
    unsigned opcode :4;
    unsigned qr :1;         /* 1 = উত্তর */
    unsigned rcode :4;      /* ns_r_* */
    unsigned cd :1;
    unsigned ad :1;
    unsigned unused :1;
    unsigned ra :1;         /* recursion আছে */
    unsigned qdcount :16;   /* network ক্রমে — ntohs */
    unsigned ancount :16;
    unsigned nscount :16;
    unsigned arcount :16;
} HEADER;

#define NS_GET16(s, cp) do { \
    const u_char *t_cp_ = (const u_char *)(cp); \
    (s) = (uint16_t)(((uint16_t)t_cp_[0] << 8) | (uint16_t)t_cp_[1]); \
    (cp) += NS_INT16SZ; \
} while (0)
#define NS_GET32(l, cp) do { \
    const u_char *t_cp_ = (const u_char *)(cp); \
    (l) = ((uint32_t)t_cp_[0] << 24) | ((uint32_t)t_cp_[1] << 16) | ((uint32_t)t_cp_[2] << 8) | (uint32_t)t_cp_[3]; \
    (cp) += NS_INT32SZ; \
} while (0)
#define NS_PUT16(s, cp) do { \
    uint16_t t_s_ = (uint16_t)(s); u_char *t_cp_ = (u_char *)(cp); \
    *t_cp_++ = (u_char)(t_s_ >> 8); *t_cp_ = (u_char)t_s_; (cp) += NS_INT16SZ; \
} while (0)
#define NS_PUT32(l, cp) do { \
    uint32_t t_l_ = (uint32_t)(l); u_char *t_cp_ = (u_char *)(cp); \
    *t_cp_++ = (u_char)(t_l_ >> 24); *t_cp_++ = (u_char)(t_l_ >> 16); *t_cp_++ = (u_char)(t_l_ >> 8); *t_cp_ = (u_char)t_l_; \
    (cp) += NS_INT32SZ; \
} while (0)
#define GETSHORT NS_GET16
#define GETLONG  NS_GET32
#define PUTSHORT NS_PUT16
#define PUTLONG  NS_PUT32

#ifdef __cplusplus
}
#endif
#endif
