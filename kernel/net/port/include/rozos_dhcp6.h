/* rozOS ধাপ ৩৮ভ — নিজের DHCPv6 client (kernel/net/dhcp6c.c), RFC 8415
 * lwIP-এর dhcp6.c (শুধু stateless) বন্ধই থাকে (LWIP_IPV6_DHCP6 0)। সব ডাক net_lock ধরে, netd থেকে। */
#ifndef ROZOS_DHCP6_H
#define ROZOS_DHCP6_H

struct netif;

/* অবস্থা (rozos_netinfo6.dhcp6-এ যায় — ifconfig/Settings) */
#define ROZOS_DHCP6_OFF        0          /* রাউটার চায়নি (RA-তে M/O নেই) */
#define ROZOS_DHCP6_INFO       1          /* শুধু DNS চাওয়া হচ্ছে (O পতাকা, Information-Request) */
#define ROZOS_DHCP6_INFO_DONE  2          /* DNS পাওয়া গেছে */
#define ROZOS_DHCP6_SOLICIT    3          /* সার্ভার খোঁজা (M পতাকা) */
#define ROZOS_DHCP6_REQUEST    4          /* ঠিকানা চাওয়া */
#define ROZOS_DHCP6_BOUND      5          /* ঠিকানা পাওয়া */
#define ROZOS_DHCP6_RENEW      6          /* মেয়াদ বাড়ানো (একই সার্ভার) */
#define ROZOS_DHCP6_REBIND     7          /* মেয়াদ বাড়ানো (যেকোনো সার্ভার) */

void dhcp6c_ra(struct netif *nif, int managed, int other);   /* nd6.c: রাউটারের RA এলে */
void dhcp6c_tick(void);                                      /* netd-র প্রতি ঘুরে */
int  dhcp6c_is_lease(struct netif *nif, int idx);            /* nd6.c: এই ঘর DHCPv6-এর ঠিকানা (SLAAC ছোঁবে না) */
int  dhcp6c_state(struct netif *nif);                        /* ROZOS_DHCP6_* */
void dhcp6c_reset(struct netif *nif);                        /* MAC বদল/link নামা: lease বাদ, নতুন RA-র অপেক্ষা */
void dhcp6c_release_all(void);                               /* বন্ধের আগে: সার্ভারকে ঠিকানা ফেরত */

/* DNS: lwIP-এর ঘর ০–১ DHCP (IPv4), ২ RA-র RDNSS, ৩ DHCPv6 */
#define ROZOS_DHCP6_DNS_SLOT   3

#endif
