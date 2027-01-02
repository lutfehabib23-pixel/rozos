/* rozlibc — resolv.h (ধাপ ৪২as): DNS-এ সরাসরি প্রশ্ন (BIND/glibc-র ফাংশন) — SRV, MX, TXT ... রেকর্ড
 *
 *   #include <resolv.h>
 *   unsigned char ans[NS_PACKETSZ];
 *   char name[NS_MAXDNAME];
 *   int n = res_query("gmail.com", C_IN, T_MX, ans, sizeof ans);    // উত্তরের বাইট, বা -1 (h_errno)
 *   const unsigned char *p = ans + HFIXEDSZ;
 *   p += dn_skipname(p, ans + n) + QFIXEDSZ;                         // প্রশ্নটা পার
 *   dn_expand(ans, ans + n, p, name, sizeof name);                   // প্রথম উত্তরের নাম
 *
 * সার্ভার /etc/resolv.conf-এর nameserver (getaddrinfo-র মতো, UDP, উত্তর ৫১২ বাইট পর্যন্ত)। ভুলে -1, আর h_errno
 * (netdb.h): HOST_NOT_FOUND (নাম নেই), NO_DATA (নাম আছে, এই ধরনের রেকর্ড নেই), TRY_AGAIN (উত্তর আসেনি),
 * NO_RECOVERY (সার্ভার ভুল বলল)। res_init কিছু করে না (প্রতিবার resolv.conf পড়া হয়); _res শুধু নামের জন্য। */
#ifndef _RESOLV_H
#define _RESOLV_H
#ifdef __cplusplus
extern "C" {
#endif

#include <sys/types.h>
#include <netinet/in.h>
#include <arpa/nameser.h>
#include <netdb.h>

#define MAXNS       3
#define MAXDNSRCH   6
#define RES_INIT    0x00000001
#define RES_RECURSE 0x00000040
#define RES_DEFNAMES 0x00000080
#define RES_DNSRCH  0x00000200
#define RES_DEFAULT (RES_RECURSE | RES_DEFNAMES | RES_DNSRCH)

struct __res_state {
    int retrans;
    int retry;
    unsigned long options;
    int nscount;
    struct sockaddr_in nsaddr_list[MAXNS];
    unsigned short id;
    char *dnsrch[MAXDNSRCH + 1];
    char defdname[256];
    unsigned long pfcode;
    int res_h_errno;
};
typedef struct __res_state *res_state;
extern struct __res_state _res;

int res_init(void);
int res_query(const char *dname, int klass, int type, unsigned char *answer, int anslen);
int res_search(const char *dname, int klass, int type, unsigned char *answer, int anslen);
int res_ninit(res_state statp);
int res_nquery(res_state statp, const char *dname, int klass, int type, unsigned char *answer, int anslen);
int res_nsearch(res_state statp, const char *dname, int klass, int type, unsigned char *answer, int anslen);
void res_nclose(res_state statp);
int dn_expand(const unsigned char *msg, const unsigned char *eom, const unsigned char *src, char *dst, int dstsiz);
int dn_skipname(const unsigned char *src, const unsigned char *eom);
int dn_comp(const char *src, unsigned char *dst, int dstsiz, unsigned char **dnptrs, unsigned char **lastdnptr);

#ifdef __cplusplus
}
#endif
#endif
