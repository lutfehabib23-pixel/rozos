/* rozlibc — net/if.h (ধাপ ৩৭থ): interface-এর নাম ↔ নম্বর (IPv6-এর sin6_scope_id, "fe80::1%eth0")
 * নম্বর কার্নেলের মতো: lo = 1, eth0 = 2, eth1 = 3 … */
#ifndef _NET_IF_H
#define _NET_IF_H
#ifdef __cplusplus
extern "C" {
#endif

#define IF_NAMESIZE 16
#define IFNAMSIZ    IF_NAMESIZE

unsigned if_nametoindex(const char *name);       /* না থাকলে 0 */
char    *if_indextoname(unsigned index, char *buf); /* buf ≥ IF_NAMESIZE; না থাকলে NULL */

#ifdef __cplusplus
}
#endif
#endif
