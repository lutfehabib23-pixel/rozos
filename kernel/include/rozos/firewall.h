/* rozOS — ফায়ারওয়াল (ধাপ ৩৯ঠ): বাইরে থেকে আসা নতুন সংযোগ ডিফল্টে আটকানো
 *
 * নীতি: আমরা যা শুরু করেছি তার উত্তর আসে; বাইরে থেকে নতুন কিছু শুধু অনুমতির তালিকার পোর্টে।
 *   TCP  — খোলা (listen) পোর্টে নতুন সংযোগ: অনুমতি না থাকলে চুপচাপ ফেলা (SYN-ACK/RST কিছুই নয়)
 *   UDP  — আমরা যাকে পাঠিয়েছি তার উত্তর (৬০ সে.-এর টেবিল) চলে; DHCP (68) / DHCPv6 (546) সবসময়;
 *          বাকিটা অনুমতির তালিকায় না থাকলে চুপচাপ ফেলা (port unreachable-ও নয়)
 *   ping — বাইরে থেকে echo request: ping lan (ডিফল্ট) / all / off; ICMP-র বাকি সব (NDP, RA, উত্তর) চলে
 *   loopback আর নিজের ঠিকানা থেকে সবসময় চলে; বাইরে যাওয়া আটকানো হয় না।
 * ডিফল্ট: on, ping lan, allow tcp 47474 lan, allow udp 47474 lan (rozDroplet)। cmdline `nofirewall` = বন্ধ।
 * নিয়ন্ত্রণ /dev/firewall: পড়লে অবস্থা (লেখা), লিখলে লাইন-কমান্ড (firewall.c-র fw_command দেখো)।
 * lwIP-র hook (lwipopts.h) আর udp.c-র দুই জায়গা এখানে ডাকে — সব net_lock ধরে। */
#ifndef ROZOS_FIREWALL_H
#define ROZOS_FIREWALL_H

#include <stddef.h>

void fw_init(void);                           /* net_init থেকে: ডিফল্ট নিয়ম + /dev/firewall */
int  fw_format(char *buf, size_t size);       /* অবস্থার লেখা (kmon fw, /dev/firewall পড়া) */

#endif
