/* rozOS — lwIP-র কনফিগারেশন (ধাপ ৯)
 *
 * NO_SYS = 1: lwIP-এর নিজের থ্রেড/সেমাফোর নেই। rozOS-এর কার্নেল মাঝপথে থামে না
 * (শুধু ইউজার-মোড preempt হয়) আর NIC poll হয় "netd" কার্নেল-থ্রেডে, ইন্টারাপ্টে নয় —
 * তাই netd ও syscall (socket) দুজনেই সরাসরি raw API ডাকতে পারে, lock ছাড়াই। */
#ifndef ROZOS_LWIPOPTS_H
#define ROZOS_LWIPOPTS_H

#define NO_SYS                      1
#define SYS_LIGHTWEIGHT_PROT        0
#define LWIP_NETCONN                0
#define LWIP_SOCKET                 0
#define LWIP_TIMERS                 1

/* মেমোরি: lwIP-এর নিজস্ব heap (স্ট্যাটিক) ও pool */
#define MEM_ALIGNMENT               8
#define MEM_SIZE                    (4 * 1024 * 1024)   /* ধাপ ৪১ঙ: ১ → ৪ MiB (অনেক সংযোগ একসাথে পাঠায়); ধাপ ৩৬ব: ৫১২ KiB → ১ MiB */
#define MEMP_NUM_PBUF               64
#define MEMP_NUM_RAW_PCB            8
/* ধাপ ৪১ঙ: আগে UDP ১৬, TCP ৩২, LISTEN ৮ — ৩৩ নম্বর TCP socket-এ "no buffer space"; ব্রাউজারের কয়েক ট্যাবেই ফুরাত */
#define MEMP_NUM_UDP_PCB            128
#define MEMP_NUM_TCP_PCB            512
#define MEMP_NUM_TCP_PCB_LISTEN     32
#define MEMP_NUM_TCP_SEG            4096        /* ধাপ ৪১ঙ: ১০২৪ → ৪০৯৬ (অনেক সংযোগ); ধাপ ৩৬ব: ২৫৬ → ১০২৪ */
#define MEMP_NUM_SYS_TIMEOUT        16
#define PBUF_POOL_SIZE              1024        /* ধাপ ৪১ঙ: ৫১২ → ১০২৪ (~১.৬ MiB); ধাপ ২৫ক: ২৫৬ → ৫১২, বড় window-এর জন্য */
#define PBUF_POOL_BUFSIZE           1600

/* প্রোটোকল */
#define LWIP_IPV4                   1
/* ধাপ ৩৭থ: IPv6 চালু (dual-stack)। আগে: #define LWIP_IPV6 0 */
#define LWIP_IPV6                   1
#define LWIP_ARP                    1
#define LWIP_ETHERNET               1
#define LWIP_ICMP                   1
#define LWIP_RAW                    1
#define LWIP_UDP                    1
#define LWIP_TCP                    1
#define LWIP_DHCP                   1
#define LWIP_DHCP_DOES_ACD_CHECK    0
#define LWIP_ACD                    0
#define LWIP_AUTOIP                 0
#define LWIP_IGMP                   0
#define LWIP_DNS                    1
/* ধাপ ৩৭থ: ২ → ৩ ঘর — ০, ১ DHCP-র (IPv4), ২ রাউটারের RA-র (IPv6 RDNSS; nd6.c-তে rozOS বদল)। আগে: DNS_MAX_SERVERS 2 */
/* ধাপ ৩৮ভ: ৩ → ৪ — ঘর ৩ DHCPv6-এর (rozos_dhcp6.h ROZOS_DHCP6_DNS_SLOT)। আগে: DNS_MAX_SERVERS 3 */
#define DNS_MAX_SERVERS             4
#define LWIP_DHCP_MAX_DNS_SERVERS   2
#define LWIP_ND6_RDNSS_MAX_DNS_SERVERS 1
#define ROZOS_RDNSS_FIRST           2
#define IP_REASSEMBLY               1
#define IP_FRAG                     1
#define ETH_PAD_SIZE                0
#define SO_REUSE                    1

/* ধাপ ৩৭থ: IPv6 — link-local (fe80::), রাউটারের RA থেকে SLAAC ঠিকানা, ND (প্রতিবেশী খোঁজা), MLD, ICMPv6 (ping),
 * fragment। প্রতি কার্ডে ৩টা ঠিকানা (link-local + ২টা prefix)। DHCPv6 নয় (DNS আসে RA-র RDNSS বা IPv4 থেকে)। */
/* ধাপ ৩৮ভ: ৩ → ৪ — link-local + SLAAC + DHCPv6 + একটা বাড়তি। আগে: LWIP_IPV6_NUM_ADDRESSES 3 */
#define LWIP_IPV6_NUM_ADDRESSES     4
#define LWIP_IPV6_AUTOCONFIG        1
#define LWIP_IPV6_SEND_ROUTER_SOLICIT 1
#define LWIP_IPV6_MLD               1
#define MEMP_NUM_MLD6_GROUP         16          /* প্রতি কার্ড: all-nodes + ঠিকানা-প্রতি solicited-node */
#define LWIP_ICMP6                  1
#define LWIP_IPV6_FRAG              1
#define LWIP_IPV6_REASS             1
#define IPV6_FRAG_COPYHEADER        1           /* 64-বিট: ip6_reass_helper (পয়েন্টার) ৮ বাইটের হেডারে আঁটে না */
#define LWIP_IPV6_DHCP6             0           /* lwIP-এরটা শুধু stateless — ধাপ ৩৮ভ থেকে নিজের kernel/net/dhcp6c.c */
#define LWIP_IPV6_DUP_DETECT_ATTEMPTS 1
#define LWIP_ND6_NUM_NEIGHBORS      16
#define LWIP_ND6_NUM_DESTINATIONS   16

/* TCP */
#define TCP_MSS                     1460
/* ধাপ ২৫ক: window scaling — দূরের সার্ভার (GitHub) থেকে দ্রুত নামানো।
 * আগে TCP_WND ১৬ × MSS (~২৩ KiB) ছিল: গতি ≤ window / RTT (২০০ ms-এ ~১১৫ KiB/s)।
 * এখন ২৫৬ KiB (scale 3 → সর্বোচ্চ ৫১২ KiB); pbuf pool-ও তাই বড় (নিচে)। */
#define LWIP_WND_SCALE              1
#define TCP_RCV_SCALE               3
#define TCP_WND                     (256 * 1024)
/* আগে: #define TCP_WND (16 * TCP_MSS) */
/* ধাপ ৩৬ব: পাঠানোর বাফার ১৬ × MSS (~২৩ KiB) → ৬৪ × MSS (~৯১ KiB)। আগে আপলোড গতি ≤ ২৩ KiB / RTT
 * (২০০ ms-এ ~১১৫ KiB/s) — rozdroplet, rozmail, git push, scp ধীর। আগে: (16 * TCP_MSS) */
#define TCP_SND_BUF                 (64 * TCP_MSS)
#define TCP_SND_QUEUELEN            (4 * TCP_SND_BUF / TCP_MSS)
#define TCP_LISTEN_BACKLOG          1
#define LWIP_TCP_KEEPALIVE          1

/* netif — loopback: 127.0.0.1 আর নিজের ঠিকানায় পাঠানো প্যাকেট (netd netif_poll_all() চালায়) */
#define LWIP_HAVE_LOOPIF            1
#define LWIP_NETIF_LOOPBACK         1
#define LWIP_LOOPBACK_MAX_PBUFS     64
#define LWIP_NETIF_STATUS_CALLBACK  1
#define LWIP_NETIF_LINK_CALLBACK    1
#define LWIP_NETIF_HOSTNAME         1

/* checksum সফটওয়্যারে (QEMU-র e1000 offload এখন ব্যবহার নয়) */
#define LWIP_CHKSUM_ALGORITHM       3

/* পরিসংখ্যান ও ডিবাগ বন্ধ (ifconfig-এর গণনা ড্রাইভার রাখে) */
#define LWIP_STATS                  0
#define LWIP_DEBUG                  0

/* random: TCP পোর্ট/ISN, DHCP xid */
#include <stdint.h>
uint32_t rozos_net_rand(void);
#define LWIP_RAND()                 rozos_net_rand()

/* ধাপ ৩৯ঠ: ফায়ারওয়াল (kernel/net/firewall.c, rozos/firewall.h) — বাইরে থেকে নতুন সংযোগ ডিফল্টে আটকানো।
 * IP hook: শুধু echo request (ping) দেখে; TCP hook: LISTEN pcb-তে নতুন সংযোগ; UDP: udp.c-র দুই জায়গা (rozOS চিহ্ন)। */
struct pbuf;
struct netif;
struct tcp_pcb;
struct udp_pcb;
int  rozos_fw_ip4_input(struct pbuf *p, struct netif *inp);
int  rozos_fw_ip6_input(struct pbuf *p, struct netif *inp);
int  rozos_fw_tcp_input(struct tcp_pcb *pcb, const void *tcphdr);
#define LWIP_HOOK_IP4_INPUT(p, inp)  rozos_fw_ip4_input((p), (inp))
#define LWIP_HOOK_IP6_INPUT(p, inp)  rozos_fw_ip6_input((p), (inp))
#define LWIP_HOOK_TCP_INPACKET_PCB(pcb, hdr, optlen, opt1len, opt2, p) ((err_t)rozos_fw_tcp_input((struct tcp_pcb *)(pcb), (hdr)))
#define ROZOS_FW_UDP                1   /* udp.c: rozos_fw_udp_input / rozos_fw_udp_output (প্রোটোটাইপ সেখানে) */

#endif
