/* rozlibc — netdb.h: নাম থেকে ঠিকানা (DNS, /etc/hosts; শুধু IPv4) */
#ifndef _NETDB_H
#define _NETDB_H
#ifdef __cplusplus
extern "C" {
#endif

#include <netinet/in.h>

struct hostent {
    char  *h_name;
    char **h_aliases;
    int    h_addrtype;
    int    h_length;
    char **h_addr_list;
};
#define h_addr h_addr_list[0]

struct addrinfo {
    int              ai_flags;
    int              ai_family;
    int              ai_socktype;
    int              ai_protocol;
    socklen_t        ai_addrlen;
    struct sockaddr *ai_addr;
    char            *ai_canonname;
    struct addrinfo *ai_next;
};

#define AI_PASSIVE     0x01
#define AI_CANONNAME   0x02
#define AI_NUMERICHOST 0x04

#define EAI_AGAIN   -3
#define EAI_FAIL    -4
#define EAI_FAMILY  -6
#define EAI_MEMORY  -10
#define EAI_NONAME  -2
#define EAI_SERVICE -8
#define EAI_SYSTEM  -11
#define EAI_BADFLAGS -1                /* ধাপ ৪২aw: hints-এর ai_flags অজানা (glibc-র মান) */

#define HOST_NOT_FOUND 1
#define TRY_AGAIN      2
#define NO_RECOVERY    3               /* ধাপ ৪২as: res_query (resolv.h) */
#define NO_DATA        4               /* নাম আছে, চাওয়া ধরনের রেকর্ড নেই */
#define NO_ADDRESS     NO_DATA
extern int h_errno;

struct hostent *gethostbyname(const char *name);
int  getaddrinfo(const char *node, const char *service, const struct addrinfo *hints,
                 struct addrinfo **res);
void freeaddrinfo(struct addrinfo *res);
const char *gai_strerror(int err);

/* ধাপ ৪০জ: সেবার নাম ↔ পোর্ট (libc-র ভেতরের তালিকা, /etc/services নয়)। s_port নেটওয়ার্কের বাইট-ক্রমে।
 * ফেরত স্থির জায়গা — পরের ডাকে বদলায় (থ্রেড-প্রতি নয়) */
struct servent {
    char  *s_name;
    char **s_aliases;
    int    s_port;
    char  *s_proto;
};
struct servent *getservbyname(const char *name, const char *proto);
struct servent *getservbyport(int port, const char *proto);

/* ধাপ ৩২ক: getnameinfo (শুধু সংখ্যায় — reverse DNS নেই) */
#define NI_NUMERICHOST 0x01
#define NI_NUMERICSERV 0x02
#define NI_NOFQDN      0x04
#define NI_NAMEREQD    0x08
#define NI_DGRAM       0x10
#define NI_MAXHOST     1025
#define NI_MAXSERV     32
int getnameinfo(const struct sockaddr *sa, socklen_t salen, char *host, socklen_t hostlen,
                char *serv, socklen_t servlen, int flags);

#ifdef __cplusplus
}
#endif
#endif
