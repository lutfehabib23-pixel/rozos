/* rozlibc — netinet/in.h */
#ifndef _NETINET_IN_H
#define _NETINET_IN_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <sys/socket.h>

typedef uint16_t in_port_t;
typedef uint32_t in_addr_t;

struct in_addr {
    in_addr_t s_addr;            /* network byte order */
};

struct sockaddr_in {
    sa_family_t    sin_family;
    in_port_t      sin_port;     /* network byte order */
    struct in_addr sin_addr;
    unsigned char  sin_zero[8];
};

#define IPPROTO_IP   0
#define IPPROTO_ICMP 1
#define IPPROTO_TCP  6
#define IPPROTO_UDP  17

#define IP_TOS       1   /* ধাপ ৩২ক: মান Linux-এর (কার্নেল উপেক্ষা করতে পারে) */
/* ধাপ ৪২as: TTL আর multicast (Linux-এর মান; glib-এর GSocket)। rozOS-এর কার্নেল এগুলো না চিনলে setsockopt ভুল ফেরায় */
#define IP_TTL             2
#define IP_MULTICAST_IF    32
#define IP_MULTICAST_TTL   33
#define IP_MULTICAST_LOOP  34
#define IP_ADD_MEMBERSHIP  35
#define IP_DROP_MEMBERSHIP 36
#define IP_ADD_SOURCE_MEMBERSHIP  39
#define IP_DROP_SOURCE_MEMBERSHIP 40
struct ip_mreq {
    struct in_addr imr_multiaddr;    /* গ্রুপ */
    struct in_addr imr_interface;    /* কোন interface (INADDR_ANY = যেকোনো) */
};
struct ip_mreq_source {
    struct in_addr imr_multiaddr;
    struct in_addr imr_interface;
    struct in_addr imr_sourceaddr;
};
#define IN_MULTICAST(a) ((((in_addr_t)(a)) & 0xf0000000) == 0xe0000000)   /* a host order-এ */

#define INADDR_ANY       ((in_addr_t)0x00000000)
#define INADDR_BROADCAST ((in_addr_t)0xffffffff)
#define INADDR_NONE      ((in_addr_t)0xffffffff)
#define INADDR_LOOPBACK  ((in_addr_t)0x7f000001)   /* host order */

/* ধাপ ১৭খ: IPv6-এর ধরন। ধাপ ৩৭থ: কার্নেলে IPv6 চালু (AF_INET6 socket, ping6) */
struct in6_addr {
    union {
        uint8_t  __s6_addr[16];
        uint16_t __s6_addr16[8];
        uint32_t __s6_addr32[4];
    } __in6_union;
};
#define s6_addr   __in6_union.__s6_addr
#define s6_addr16 __in6_union.__s6_addr16
#define s6_addr32 __in6_union.__s6_addr32

struct sockaddr_in6 {
    sa_family_t     sin6_family;
    in_port_t       sin6_port;
    uint32_t        sin6_flowinfo;
    struct in6_addr sin6_addr;
    uint32_t        sin6_scope_id;
};
#define IPPROTO_IPV6 41
#define INET6_ADDRSTRLEN 46
#define IN6ADDR_ANY_INIT      { { { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 } } }
#define IN6ADDR_LOOPBACK_INIT { { { 0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1 } } }

/* ধাপ ৩৭থ: IPv6-এর বাকি (Linux-এর মান) */
extern const struct in6_addr in6addr_any;
extern const struct in6_addr in6addr_loopback;
#define IPPROTO_ICMPV6      58
#define IPV6_UNICAST_HOPS   16
#define IPV6_MULTICAST_HOPS 18
#define IPV6_V6ONLY         26
#define IPV6_MULTICAST_IF   17   /* ধাপ ৪২as: multicast আর traffic class (Linux-এর মান; glib-এর GSocket) */
#define IPV6_MULTICAST_LOOP 19
#define IPV6_JOIN_GROUP     20
#define IPV6_LEAVE_GROUP    21
#define IPV6_ADD_MEMBERSHIP  IPV6_JOIN_GROUP
#define IPV6_DROP_MEMBERSHIP IPV6_LEAVE_GROUP
#define IPV6_TCLASS         67
struct ipv6_mreq {
    struct in6_addr ipv6mr_multiaddr;
    unsigned int    ipv6mr_interface;
};
#define IN6_IS_ADDR_UNSPECIFIED(a) (((const uint32_t *)(const void *)(a))[0] == 0 && \
    ((const uint32_t *)(const void *)(a))[1] == 0 && ((const uint32_t *)(const void *)(a))[2] == 0 && \
    ((const uint32_t *)(const void *)(a))[3] == 0)
#define IN6_IS_ADDR_LOOPBACK(a) (((const uint32_t *)(const void *)(a))[0] == 0 && \
    ((const uint32_t *)(const void *)(a))[1] == 0 && ((const uint32_t *)(const void *)(a))[2] == 0 && \
    ((const uint8_t *)(const void *)(a))[12] == 0 && ((const uint8_t *)(const void *)(a))[13] == 0 && \
    ((const uint8_t *)(const void *)(a))[14] == 0 && ((const uint8_t *)(const void *)(a))[15] == 1)
#define IN6_IS_ADDR_MULTICAST(a) (((const uint8_t *)(const void *)(a))[0] == 0xff)
#define IN6_IS_ADDR_LINKLOCAL(a) (((const uint8_t *)(const void *)(a))[0] == 0xfe && \
    (((const uint8_t *)(const void *)(a))[1] & 0xc0) == 0x80)
#define IN6_IS_ADDR_SITELOCAL(a) (((const uint8_t *)(const void *)(a))[0] == 0xfe && \
    (((const uint8_t *)(const void *)(a))[1] & 0xc0) == 0xc0)
#define IN6_IS_ADDR_V4MAPPED(a) (((const uint32_t *)(const void *)(a))[0] == 0 && \
    ((const uint32_t *)(const void *)(a))[1] == 0 && \
    ((const uint8_t *)(const void *)(a))[8] == 0 && ((const uint8_t *)(const void *)(a))[9] == 0 && \
    ((const uint8_t *)(const void *)(a))[10] == 0xff && ((const uint8_t *)(const void *)(a))[11] == 0xff)
#define IN6_ARE_ADDR_EQUAL(a, b) (__builtin_memcmp((a), (b), 16) == 0)
/* ধাপ ৪২as: multicast ঠিকানার পরিসর (ff0X:: — X = 1 node, 2 link, 5 site, 8 org, e global) */
#define IN6_IS_ADDR_MC_SCOPE_(a, s) (IN6_IS_ADDR_MULTICAST(a) && (((const uint8_t *)(const void *)(a))[1] & 0xf) == (s))
#define IN6_IS_ADDR_MC_NODELOCAL(a) IN6_IS_ADDR_MC_SCOPE_(a, 0x1)
#define IN6_IS_ADDR_MC_LINKLOCAL(a) IN6_IS_ADDR_MC_SCOPE_(a, 0x2)
#define IN6_IS_ADDR_MC_SITELOCAL(a) IN6_IS_ADDR_MC_SCOPE_(a, 0x5)
#define IN6_IS_ADDR_MC_ORGLOCAL(a)  IN6_IS_ADDR_MC_SCOPE_(a, 0x8)
#define IN6_IS_ADDR_MC_GLOBAL(a)    IN6_IS_ADDR_MC_SCOPE_(a, 0xe)

#define INET_ADDRSTRLEN 16

uint16_t htons(uint16_t v);
uint16_t ntohs(uint16_t v);
uint32_t htonl(uint32_t v);
uint32_t ntohl(uint32_t v);

#ifdef __cplusplus
}
#endif
#endif
