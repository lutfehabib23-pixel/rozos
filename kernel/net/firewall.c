/* rozOS — ফায়ারওয়াল (ধাপ ৩৯ঠ) — নীতি আর নিয়ম rozos/firewall.h-এ
 *
 * কোথা থেকে ডাকা (সব lwIP-এর ভেতর, net_lock ধরা):
 *   rozos_fw_ip4_input / ip6_input — LWIP_HOOK_IP4/IP6_INPUT: শুধু বাইরে থেকে আসা echo request (ping)
 *   rozos_fw_tcp_input              — LWIP_HOOK_TCP_INPACKET_PCB: খোলা (LISTEN) পোর্টে নতুন সংযোগ
 *   rozos_fw_udp_input / udp_output — udp.c-র দুই জায়গা (rozOS চিহ্ন দেওয়া): আসা ডেটাগ্রাম / পাঠানো লিখে রাখা
 * /dev/firewall-এর লেখা কমান্ড (প্রতি লাইনে একটা, '#' থেকে মন্তব্য):
 *   on | off | reset (ডিফল্ট নিয়মে) | clear (অনুমতির তালিকা খালি)
 *   allow tcp|udp PORT[-PORT] [lan] | deny tcp|udp PORT[-PORT] (মেলা নিয়ম সরানো)
 *   ping lan|all|off | boot (এই লেখায় `nofirewall` থাকলে "on" মানা হবে না — init-এর conf পড়া)
 *   check tcp|udp|ping [PORT] ADDR — নিয়ম অনুযায়ী কী হতো (পড়ার "check:" লাইনে; systest-এর জন্য)
 * ধাপ ৪০প — প্রোগ্রাম-ভিত্তিক নিয়ম (পরিচয় = প্রোগ্রামের পুরো পথ, process->exe; socket বানানোর সময় socket-এ লেখা):
 *   app PATH [out allow|deny|default] [in allow|lan|deny|default] | app PATH remove
 *     out deny  — এই প্রোগ্রাম বাইরে যেতে পারে না: TCP connect() আর UDP/ping পাঠানো → EACCES (ডিফল্ট: সব চলে)
 *     in allow  — এর খোলা পোর্টে বাইরে থেকে আসা চলে (পোর্টের নিয়ম ছাড়াই); lan = শুধু LAN থেকে
 *     in deny   — পোর্টের অনুমতি থাকলেও এর পোর্টে বাইরে থেকে কিছু আসে না (নিজের পাঠানোর উত্তর আসে)
 *   সবসময় চলে: loopback/নিজের ঠিকানা, DNS (পোর্ট 53), Unix socket (এখানে আসেই না), কার্নেলের নিজের DHCP
 *   check out PATH tcp|udp PORT ADDR | check in PATH tcp|udp PORT ADDR — নিয়ম অনুযায়ী কী হতো
 *   clear আর reset প্রোগ্রামের নিয়মও মোছে; firewall off হলে এগুলোও বন্ধ
 * ধাপ ৪০ব — "অনুমতি দেবেন?" (fwask, ডেস্কটপের সাথে চালু; /dev/firewall-ask পড়ে জানালা দেখায়):
 *   ask in on|off   (ডিফল্ট on)  নিয়মহীন প্রোগ্রামের খোলা পোর্টে বাইরে থেকে কেউ এল, আটকানো হলো — জিজ্ঞাসা
 *                   (অপেক্ষা নয়: প্যাকেট ফেলা হয়, ওপাশ আবার চেষ্টা করলে উত্তর অনুযায়ী চলে)
 *   ask out on|off  (ডিফল্ট off) নিয়মহীন প্রোগ্রাম প্রথম বাইরে যাচ্ছে — উত্তর না আসা পর্যন্ত (৩০ সে.) connect/পাঠানো
 *                   অপেক্ষা করে; উত্তর নেই বা "না" = এবারের মতো EACCES (পরের ৬০ সে. আর জিজ্ঞাসা নয়)
 *   জিজ্ঞাসা হয় শুধু যদি fwask শেষ ২ সেকেন্ডে /dev/firewall-ask পড়েছে (না থাকলে আগের মতো, কিছু আটকায় না)
 *   app PATH ... temp — "এই চালুর জন্য" নিয়ম: conf-এ যায় না, `clear` মোছে না (reset মোছে)
 *   /dev/firewall-ask: পড়লে "ID out|in PATH tcp|udp|ping ADDR PORT" (উত্তর বাকি এমন), লিখলে "answer ID allow|deny" */
#include <stdint.h>
#include <stddef.h>
#include <rozos/firewall.h>
#include <rozos/net.h>
#include <rozos/devfs.h>
#include <rozos/timer.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/proc.h>                  /* ধাপ ৪০প: PROC_EXE_MAX */

#include "lwip/ip_addr.h"
#include "lwip/ip.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"
#include "lwip/prot/ip4.h"
#include "lwip/prot/ip6.h"
#include "lwip/prot/icmp.h"
#include "lwip/prot/icmp6.h"
#include "lwip/prot/tcp.h"

int kernel_cmdline_has(const char *word);   /* main.c */
const char *sock_fw_exe(const void *arg);    /* ধাপ ৪০প: socket.c — খোলা pcb-এর প্রোগ্রাম */
int rozos_fw_out(const char *exe, const ip_addr_t *dst, uint16_t dport, int proto);

#define FW_MAXRULE  32
#define FW_TRACK    256                      /* UDP: আমরা কাকে পাঠিয়েছি (উত্তরের জন্য) */
#define FW_TRACK_MS 60000
#define FW_RECENT   16
#define FW_DROPLET  47474                    /* rozDroplet (ports/rozdroplet/proto.h DL_PORT) */
#define FW_MAXAPP   32                       /* ধাপ ৪০প: প্রোগ্রামের নিয়ম */

enum { P_TCP = 1, P_UDP = 2, P_PING = 3 };
enum { PING_OFF = 0, PING_LAN = 1, PING_ALL = 2 };

struct fw_rule  { uint8_t proto, lan; uint16_t lo, hi; };
struct fw_track { uint16_t lport, rport; ip_addr_t rip; uint64_t ms; };
struct fw_event { uint64_t ms; uint8_t proto; uint16_t sport, dport; ip_addr_t src;
                  uint8_t out; char who[24]; };   /* ধাপ ৪০প: out = বাইরে যাওয়া আটকানো (src = গন্তব্য); who = প্রোগ্রাম */

/* ধাপ ৪০প: প্রোগ্রামের নিয়ম */
enum { A_DEFAULT = 0, A_ALLOW = 1, A_DENY = 2, A_LAN = 3 };
struct fw_app { char path[PROC_EXE_MAX]; uint32_t h; uint8_t out, in, temp; uint64_t blk_out, blk_in; };   /* ৪০ব: temp */
static struct fw_app apps[FW_MAXAPP];
static int fw_napp;
static uint64_t blk_out;

/* ধাপ ৪০ব: জিজ্ঞাসার সারি */
#define FW_ASKS      8
#define FW_ASK_MS    30000                   /* বাইরে যাওয়ার উত্তরের অপেক্ষা */
#define FW_QUIET_MS  60000                   /* "না"/সময় শেষের পরে এতক্ষণ আর জিজ্ঞাসা নয় (আটকানো) */
#define FW_INQ_MS    120000                  /* ভেতরে আসার জিজ্ঞাসা একই প্রোগ্রামে এতক্ষণে একবার */
struct fw_ask { unsigned id; uint8_t used, out, proto, answered, deny; uint16_t port; int waiters;
                uint64_t ms; char path[PROC_EXE_MAX]; char addr[IPADDR_STRLEN_MAX]; };
struct fw_quiet { uint32_t h; uint8_t out; uint64_t ms; };
static struct fw_ask asks[FW_ASKS];
static struct fw_quiet quiet[FW_ASKS];
static unsigned ask_next = 1, quiet_n;
static int ask_in = 1, ask_out = 0;
static uint64_t asker_ms;                    /* fwask শেষ কখন পড়েছে */

static int fw_on = 1, fw_ping = PING_LAN, fw_nrule;
static struct fw_rule rules[FW_MAXRULE];
static struct fw_track track[FW_TRACK];
static struct fw_event recent[FW_RECENT];
static unsigned recent_n;
static uint64_t blk_tcp, blk_udp, blk_ping, pass_tcp, pass_udp, pass_ping;
static uint64_t log_ms;                      /* শেষ লগ লাইন (সেকেন্ডে একটা) */
static unsigned log_skipped;
static char check_res[96] = "-";

static void fw_defaults(void)
{
    fw_napp = 0;                                 /* ধাপ ৪০প */
    ask_in = 1; ask_out = 0;                     /* ধাপ ৪০ব */
    fw_ping = PING_LAN;
    fw_nrule = 2;
    rules[0].proto = P_TCP; rules[0].lo = rules[0].hi = FW_DROPLET; rules[0].lan = 1;
    rules[1].proto = P_UDP; rules[1].lo = rules[1].hi = FW_DROPLET; rules[1].lan = 1;
}

/* ---------- ঠিকানা চেনা ---------- */

/* নিজের কার্ডের ঠিকানা বা loopback — সবসময় চলে */
static int is_self(const ip_addr_t *a)
{
    struct netif *n;
    if (IP_IS_V6(a)) {
        if (ip6_addr_isloopback(ip_2_ip6(a))) return 1;
        NETIF_FOREACH(n) if (netif_get_ip6_addr_match(n, ip_2_ip6(a)) >= 0) return 1;
        return 0;
    }
    if (ip4_addr_isloopback(ip_2_ip4(a))) return 1;
    NETIF_FOREACH(n) if (!ip4_addr_isany_val(*netif_ip4_addr(n)) && ip4_addr_eq(ip_2_ip4(a), netif_ip4_addr(n))) return 1;
    return 0;
}

/* LAN: ব্যক্তিগত ঠিকানা (10/8, 172.16/12, 192.168/16, 169.254/16; fe80::/10, fc00::/7) বা কোনো কার্ডের নিজের subnet */
static int is_lan(const ip_addr_t *a)
{
    struct netif *n;
    if (IP_IS_V6(a)) {
        const ip6_addr_t *s = ip_2_ip6(a);
        return ip6_addr_islinklocal(s) || ip6_addr_isuniquelocal(s);
    }
    {
        uint32_t h = lwip_ntohl(ip4_addr_get_u32(ip_2_ip4(a)));
        if ((h >> 24) == 10 || (h >> 20) == 0xac1 || (h >> 16) == 0xc0a8 || (h >> 16) == 0xa9fe) return 1;
    }
    NETIF_FOREACH(n) {
        if (ip4_addr_isany_val(*netif_ip4_addr(n)) || ip4_addr_isany_val(*netif_ip4_netmask(n))) continue;
        if (ip4_addr_net_eq(ip_2_ip4(a), netif_ip4_addr(n), netif_ip4_netmask(n))) return 1;
    }
    return 0;
}

/* বাইরে থেকে নতুন কিছু — চলবে কিনা (ping-এ port নেই) */
static int fw_decide(int proto, unsigned port, const ip_addr_t *src)
{
    int i;
    if (!fw_on || is_self(src)) return 1;
    if (proto == P_PING) return fw_ping == PING_ALL || (fw_ping == PING_LAN && is_lan(src));
    for (i = 0; i < fw_nrule; i++)
        if (rules[i].proto == proto && port >= rules[i].lo && port <= rules[i].hi && (!rules[i].lan || is_lan(src))) return 1;
    return 0;
}

/* ---------- ধাপ ৪০প: প্রোগ্রামের নিয়ম ---------- */

static uint32_t path_hash(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) h = (h ^ (uint8_t)*s++) * 16777619u;
    return h;
}

static struct fw_app *find_app(const char *exe)
{
    uint32_t h;
    int i;
    if (!fw_napp || !exe || !exe[0]) return NULL;
    h = path_hash(exe);
    for (i = 0; i < fw_napp; i++) if (apps[i].h == h && !strcmp(apps[i].path, exe)) return &apps[i];
    return NULL;
}

/* বাইরে থেকে নতুন কিছু, কোনো প্রোগ্রামের খোলা পোর্টে: প্রোগ্রামের নিয়ম আগে, তারপর পোর্টের */
static int fw_decide_in(int proto, unsigned port, const ip_addr_t *src, const struct fw_app *a)
{
    if (!fw_on || is_self(src)) return 1;
    if (a && a->in == A_DENY) return 0;
    if (a && (a->in == A_ALLOW || (a->in == A_LAN && is_lan(src)))) return 1;
    return fw_decide(proto, port, src);
}

static void ask_in_post(const char *exe, const struct fw_app *a, int proto, const ip_addr_t *src, unsigned port);   /* ধাপ ৪০ব */

/* শেষ অংশ (নাম) — লগ আর "recent"-এর জন্য */
static const char *exe_name(const char *exe)
{
    const char *b = exe, *q;
    for (q = exe; *q; q++) if (*q == '/' && q[1]) b = q + 1;
    return b;
}

static void fw_blocked(int proto, const ip_addr_t *src, unsigned sport, unsigned dport, const char *exe, int out)
{
    struct fw_event *e = &recent[recent_n++ % FW_RECENT];
    uint64_t now = timer_uptime_ms();
    e->ms = now; e->proto = (uint8_t)proto; e->sport = (uint16_t)sport; e->dport = (uint16_t)dport;
    ip_addr_copy(e->src, *src);
    e->out = (uint8_t)out;                       /* ধাপ ৪০প */
    e->who[0] = 0;
    if (exe && exe[0]) strncpy(e->who, exe_name(exe), sizeof(e->who) - 1);
    e->who[sizeof(e->who) - 1] = 0;
    if (out) blk_out++;
    else if (proto == P_TCP) blk_tcp++; else if (proto == P_UDP) blk_udp++; else blk_ping++;
    if (now - log_ms >= 1000) {              /* লগ ভরে না যায়: সেকেন্ডে একটা লাইন */
        char a[IPADDR_STRLEN_MAX];
        ipaddr_ntoa_r(src, a, sizeof(a));
        if (out) kprintf("[fw] blocked %s going out: %s %s:%u", exe, proto == P_TCP ? "tcp" : proto == P_UDP ? "udp" : "ping", a, dport);
        else if (proto == P_PING) kprintf("[fw] blocked ping from %s", a);
        else kprintf("[fw] blocked %s %s:%u -> :%u%s%s", proto == P_TCP ? "tcp" : "udp", a, sport, dport,
                     e->who[0] ? " for " : "", e->who);
        if (log_skipped) kprintf(" (+%u more)", log_skipped);
        kprintf("\n");
        log_ms = now; log_skipped = 0;
    } else {
        log_skipped++;
    }
}

/* ---------- lwIP-এর hook ---------- */

/* বাইরে থেকে ping (IPv4 echo request) — বাকি সব ছেড়ে দেওয়া; 1 = খাওয়া (pbuf ছেড়েছি) */
int rozos_fw_ip4_input(struct pbuf *p, struct netif *inp)
{
    const struct ip_hdr *h = (const struct ip_hdr *)p->payload;
    unsigned hl;
    ip4_addr_t s4;
    ip_addr_t src;
    (void)inp;
    if (!fw_on || p->len < IP_HLEN) return 0;
    hl = IPH_HL_BYTES(h);
    if (IPH_PROTO(h) != IP_PROTO_ICMP || (lwip_ntohs(IPH_OFFSET(h)) & IP_OFFMASK) != 0 || p->len < hl + 1) return 0;
    if (((const uint8_t *)p->payload)[hl] != ICMP_ECHO) return 0;
    ip4_addr_copy(s4, h->src);
    ip_addr_copy_from_ip4(src, s4);
    if (fw_decide(P_PING, 0, &src)) { pass_ping++; return 0; }
    fw_blocked(P_PING, &src, 0, 0, NULL, 0);
    pbuf_free(p);
    return 1;
}

/* IPv6 echo request (সরাসরি ICMPv6, বা প্রথম fragment-এর ভেতরে); NDP/RA/MLD ছোঁয়া হয় না */
int rozos_fw_ip6_input(struct pbuf *p, struct netif *inp)
{
    const struct ip6_hdr *h = (const struct ip6_hdr *)p->payload;
    const uint8_t *b = (const uint8_t *)p->payload;
    unsigned off = IP6_HLEN, nh;
    ip6_addr_t s6;
    ip_addr_t src;
    (void)inp;
    if (!fw_on || p->len < IP6_HLEN + 8) return 0;
    nh = IP6H_NEXTH(h);
    if (nh == IP6_NEXTH_FRAGMENT) {
        if (p->len < IP6_HLEN + 8 + 1) return 0;
        if (((((unsigned)b[off + 2] << 8) | b[off + 3]) & 0xfff8) != 0) return 0;   /* পরের টুকরো */
        nh = b[off];
        off += 8;
    }
    if (nh != IP6_NEXTH_ICMP6 || p->len < off + 1 || b[off] != ICMP6_TYPE_EREQ) return 0;
    ip6_addr_copy_from_packed(s6, h->src);
    ip_addr_copy_from_ip6(src, s6);
    if (fw_decide(P_PING, 0, &src)) { pass_ping++; return 0; }
    fw_blocked(P_PING, &src, 0, 0, NULL, 0);
    pbuf_free(p);
    return 1;
}

/* TCP: শুধু LISTEN pcb (নতুন সংযোগ) দেখা; 0 = চলবে, -1 = ফেলা (lwIP pbuf ছাড়ে, উত্তর পাঠায় না) */
int rozos_fw_tcp_input(struct tcp_pcb *pcb, const void *tcphdr)
{
    struct fw_app *a;
    if (!fw_on || pcb->state != LISTEN) return 0;
    a = find_app(sock_fw_exe(pcb->callback_arg));    /* ধাপ ৪০প: কোন প্রোগ্রামের পোর্ট */
    if (fw_decide_in(P_TCP, pcb->local_port, ip_current_src_addr(), a)) { pass_tcp++; return 0; }
    if (a) a->blk_in++;
    ask_in_post(sock_fw_exe(pcb->callback_arg), a, P_TCP, ip_current_src_addr(), pcb->local_port);   /* ধাপ ৪০ব */
    fw_blocked(P_TCP, ip_current_src_addr(), ((const struct tcp_hdr *)tcphdr)->src /* tcp_input আগেই host order করেছে */, pcb->local_port,
               sock_fw_exe(pcb->callback_arg), 0);
    return -1;
}

static unsigned track_slot(uint16_t lport, uint16_t rport, const ip_addr_t *rip)
{
    uint32_t h = (uint32_t)lport * 2654435761u ^ (uint32_t)rport * 40503u;
    if (IP_IS_V6(rip)) h ^= ip_2_ip6(rip)->addr[3] ^ ip_2_ip6(rip)->addr[0];
    else h ^= ip4_addr_get_u32(ip_2_ip4(rip));
    return (h ^ (h >> 16)) & (FW_TRACK - 1);
}

/* UDP পাঠানো: (নিজের পোর্ট, ওপাশ) মনে রাখা — উত্তর এলে চলবে। ৮ ঘর খুঁজে মেলা/খালি/সবচেয়ে পুরোনো */
void rozos_fw_udp_output(struct udp_pcb *pcb, const ip_addr_t *dst, uint16_t dport)
{
    unsigned s = track_slot(pcb->local_port, dport, dst), i, best = s;
    uint64_t now = timer_uptime_ms();
    for (i = 0; i < 8; i++) {
        struct fw_track *t = &track[(s + i) & (FW_TRACK - 1)];
        if (t->ms && t->lport == pcb->local_port && t->rport == dport && ip_addr_eq(&t->rip, dst)) { t->ms = now; return; }
        if (track[best].ms && (!t->ms || t->ms < track[best].ms)) best = (s + i) & (FW_TRACK - 1);
    }
    track[best].lport = pcb->local_port; track[best].rport = dport;
    ip_addr_copy(track[best].rip, *dst);
    track[best].ms = now;
}

static int track_hit(uint16_t lport, uint16_t rport, const ip_addr_t *rip)
{
    unsigned s = track_slot(lport, rport, rip), i;
    uint64_t now = timer_uptime_ms();
    for (i = 0; i < 8; i++) {
        struct fw_track *t = &track[(s + i) & (FW_TRACK - 1)];
        if (t->ms && now - t->ms < FW_TRACK_MS && t->lport == lport && t->rport == rport && ip_addr_eq(&t->rip, rip)) {
            t->ms = now;
            return 1;
        }
    }
    return 0;
}

/* UDP আসা: 1 = চলবে। pcb NULL (কেউ শুনছে না) আর আটকানো — চুপচাপ, গোনা/লগ ছাড়া (LAN-এর broadcast-এর শব্দ) */
int rozos_fw_udp_input(struct udp_pcb *pcb, uint16_t dport, uint16_t sport)
{
    const ip_addr_t *src = ip_current_src_addr();
    struct fw_app *a;
    if (!fw_on) return 1;
    if ((!IP_IS_V6(src) && dport == 68) || (IP_IS_V6(src) && dport == 546)) return 1;   /* DHCP, DHCPv6 */
    if (track_hit(dport, sport, src)) { if (pcb) pass_udp++; return 1; }
    a = pcb ? find_app(sock_fw_exe(pcb->recv_arg)) : NULL;   /* ধাপ ৪০প */
    if (fw_decide_in(P_UDP, dport, src, a)) { if (pcb) pass_udp++; return 1; }
    if (a) a->blk_in++;
    if (pcb) ask_in_post(sock_fw_exe(pcb->recv_arg), a, P_UDP, src, dport);   /* ধাপ ৪০ব */
    if (pcb) fw_blocked(P_UDP, src, sport, dport, sock_fw_exe(pcb->recv_arg), 0);
    return 0;
}

/* ধাপ ৪০প: socket.c — প্রোগ্রাম বাইরে কিছু পাঠাচ্ছে (TCP connect, UDP/ping পাঠানো; proto 1 tcp, 2 udp, 3 ping)।
 * 0 = চলবে, -EACCES = এই প্রোগ্রামের বাইরে যাওয়া নিষেধ। loopback/নিজের ঠিকানা আর DNS (53) সবসময় চলে। */
/* ---------- ধাপ ৪০ব: জিজ্ঞাসা ---------- */

static int asker_alive(void) { return asker_ms && timer_uptime_ms() - asker_ms < 2000; }

/* h-এর প্রোগ্রাম চুপ থাকার সময়ে (out: আটকানো; in: আর জিজ্ঞাসা নয়) */
static int quiet_hit(uint32_t h, int out)
{
    unsigned i;
    uint64_t now = timer_uptime_ms();
    for (i = 0; i < FW_ASKS; i++)
        if (quiet[i].ms && quiet[i].h == h && quiet[i].out == out && now - quiet[i].ms < (out ? FW_QUIET_MS : FW_INQ_MS)) return 1;
    return 0;
}

static void quiet_add(uint32_t h, int out)
{
    struct fw_quiet *q = &quiet[quiet_n++ % FW_ASKS];
    q->h = h; q->out = (uint8_t)out; q->ms = timer_uptime_ms();
    if (!q->ms) q->ms = 1;
}

/* একই প্রোগ্রাম/দিকের খোলা জিজ্ঞাসা, না থাকলে নতুন; NULL = সারি ভরা */
static struct fw_ask *ask_post(const char *exe, int out, int proto, const ip_addr_t *addr, unsigned port)
{
    struct fw_ask *k, *free_k = NULL;
    int i;
    for (i = 0; i < FW_ASKS; i++) {
        k = &asks[i];
        if (k->used && k->out == out && !k->answered && !strcmp(k->path, exe)) return k;
        if (!k->used && !free_k) free_k = k;
    }
    if (!(k = free_k)) return NULL;
    memset(k, 0, sizeof(*k));
    k->used = 1;
    k->id = ask_next++;
    k->out = (uint8_t)out;
    k->proto = (uint8_t)proto;
    k->port = (uint16_t)port;
    k->ms = timer_uptime_ms();
    strncpy(k->path, exe, sizeof(k->path) - 1);
    ipaddr_ntoa_r(addr, k->addr, sizeof(k->addr));
    return k;
}

/* ভেতরে আসা আটকানো হলো (lwIP-এর ভেতর, অপেক্ষা চলে না) — নিয়মহীন প্রোগ্রাম হলে জিজ্ঞাসা রেখে দেওয়া */
static void ask_in_post(const char *exe, const struct fw_app *a, int proto, const ip_addr_t *src, unsigned port)
{
    uint32_t h;
    if (!ask_in || !exe || !exe[0] || (a && a->in != A_DEFAULT) || !asker_alive()) return;
    h = path_hash(exe);
    if (quiet_hit(h, 0)) return;
    if (ask_post(exe, 0, proto, src, port)) quiet_add(h, 0);
}

/* বাইরে যাওয়ার জিজ্ঞাসা: উত্তর বা নিয়মের অপেক্ষা (net_lock ছেড়ে ঘুম)। 0 = চলবে, -EACCES = না */
static int ask_out_wait(const char *exe, int proto, const ip_addr_t *dst, unsigned dport)
{
    struct fw_ask *k = ask_post(exe, 1, proto, dst, dport);
    uint64_t t0 = timer_uptime_ms();
    unsigned id;
    int r = -EACCES;
    if (!k) return 0;                            /* সারি ভরা — আগের মতো চলতে দেওয়া */
    id = k->id;
    k->waiters++;
    for (;;) {
        struct fw_app *a;
        unsigned d = net_unlock_all();
        sched_sleep_ms(100);
        net_relock(d);
        a = find_app(exe);                       /* জানালা নিয়ম বসিয়েছে ("সবসময়" / "এই চালুর জন্য") */
        if (a && a->out == A_ALLOW) { r = 0; break; }
        if (a && a->out == A_DENY) break;
        if (k->id != id || !k->used) break;      /* হবে না (waiters থাকতে মোছা হয় না) */
        if (k->answered) { r = k->deny ? -EACCES : 0; break; }
        if (!fw_on || !ask_out) { r = 0; break; }
        if (!asker_alive()) { r = 0; break; }    /* fwask বন্ধ হয়ে গেছে — আগের মতো */
        if (timer_uptime_ms() - t0 >= FW_ASK_MS) break;
        {
            struct process *cp = proc_current();     /* kill করা হয়েছে — অপেক্ষা নয় */
            if (cp && (cp->killed || cp->exiting)) break;
        }
    }
    if (r < 0) quiet_add(path_hash(exe), 1);
    if (--k->waiters <= 0) { k->answered = 1; k->used = 0; }
    return r;
}

int rozos_fw_out(const char *exe, const ip_addr_t *dst, uint16_t dport, int proto)
{
    struct fw_app *a;
    int p = proto == 1 ? P_TCP : proto == 2 ? P_UDP : P_PING;
    if (!fw_on || (!fw_napp && !ask_out) || !exe || !exe[0]) return 0;
    if (!dst || ip_addr_isany(dst) || is_self(dst) || (proto != 3 && dport == 53)) return 0;
    a = find_app(exe);
    if (a && a->out == A_ALLOW) return 0;
    if (!(a && a->out == A_DENY)) {             /* ধাপ ৪০ব: নিয়ম নেই — জিজ্ঞাসা চালু থাকলে */
        if (!ask_out || !asker_alive()) return 0;
        if (!quiet_hit(path_hash(exe), 1) && ask_out_wait(exe, p, dst, dport) == 0) return 0;
        a = find_app(exe);
    }
    if (a) a->blk_out++;
    fw_blocked(p, dst, 0, dport, exe, 1);
    return -EACCES;
}

static const char *mode_name(int m, int in)
{
    return m == A_ALLOW ? "allow" : m == A_DENY ? "deny" : m == A_LAN && in ? "lan" : "default";
}

/* ---------- অবস্থা আর কমান্ড ---------- */

int fw_format(char *buf, size_t size)
{
    size_t n = 0;
    int i, used = 0;
    unsigned k, cnt;
    uint64_t now = timer_uptime_ms();
#define PUT(...) do { if (n < size) n += (size_t)ksnprintf(buf + n, size - n, __VA_ARGS__); } while (0)
    PUT("firewall: %s\n", fw_on ? "on" : "off");
    PUT("ping: %s\n", fw_ping == PING_ALL ? "all" : fw_ping == PING_LAN ? "lan" : "off");
    for (i = 0; i < fw_nrule; i++) {
        if (rules[i].lo == rules[i].hi) PUT("allow %s %u%s\n", rules[i].proto == P_TCP ? "tcp" : "udp", rules[i].lo, rules[i].lan ? " lan" : "");
        else PUT("allow %s %u-%u%s\n", rules[i].proto == P_TCP ? "tcp" : "udp", rules[i].lo, rules[i].hi, rules[i].lan ? " lan" : "");
    }
    for (i = 0; i < FW_TRACK; i++) if (track[i].ms && now - track[i].ms < FW_TRACK_MS) used++;
    for (i = 0; i < fw_napp; i++)                /* ধাপ ৪০প */
        PUT("app %s out %s in %s blocked %llu %llu%s\n", apps[i].path, mode_name(apps[i].out, 0), mode_name(apps[i].in, 1),
            (unsigned long long)apps[i].blk_out, (unsigned long long)apps[i].blk_in, apps[i].temp ? " temp" : "");
    PUT("ask: in %s out %s%s\n", ask_in ? "on" : "off", ask_out ? "on" : "off",
        asker_alive() ? "" : " (nobody asks - fwask is not running)");   /* ধাপ ৪০ব */
    PUT("blocked: tcp %llu udp %llu ping %llu\n", (unsigned long long)blk_tcp, (unsigned long long)blk_udp, (unsigned long long)blk_ping);
    PUT("blocked-out: %llu\n", (unsigned long long)blk_out);   /* ধাপ ৪০প: প্রোগ্রামের নিষেধে আটকানো বাইরে যাওয়া */
    PUT("passed: tcp %llu udp %llu ping %llu\n", (unsigned long long)pass_tcp, (unsigned long long)pass_udp, (unsigned long long)pass_ping);
    PUT("udp-replies: %d/%d\n", used, FW_TRACK);
    PUT("check: %s\n", check_res);
    cnt = recent_n < FW_RECENT ? recent_n : FW_RECENT;
    PUT("recent: %u\n", cnt);
    for (k = 0; k < cnt; k++) {
        const struct fw_event *e = &recent[(recent_n - 1 - k) % FW_RECENT];
        char a[IPADDR_STRLEN_MAX];
        ipaddr_ntoa_r(&e->src, a, sizeof(a));
        if (e->out) PUT("  %llus ago %s going out: %s %s:%u\n", (unsigned long long)((now - e->ms) / 1000), e->who,
                        e->proto == P_TCP ? "tcp" : e->proto == P_UDP ? "udp" : "ping", a, e->dport);   /* ধাপ ৪০প */
        else if (e->proto == P_PING) PUT("  %llus ago ping from %s\n", (unsigned long long)((now - e->ms) / 1000), a);
        else if (e->proto == P_TCP) PUT("  %llus ago tcp %s:%u -> :%u%s%s\n", (unsigned long long)((now - e->ms) / 1000), a, e->sport, e->dport,
                                        e->who[0] ? " for " : "", e->who);
        else PUT("  %llus ago udp %s:%u -> :%u%s%s\n", (unsigned long long)((now - e->ms) / 1000), a, e->sport, e->dport,
                 e->who[0] ? " for " : "", e->who);
    }
#undef PUT
    return (int)(n < size ? n : size);
}

static unsigned parse_num(const char **pp)
{
    unsigned v = 0;
    while (**pp >= '0' && **pp <= '9') v = v * 10 + (unsigned)(*(*pp)++ - '0');
    return v;
}

/* পরের শব্দ (ফাঁকা দিয়ে আলাদা) w-তে; শব্দ না থাকলে 0 */
static int next_word(const char **pp, char *w, size_t wn)
{
    size_t i = 0;
    while (**pp == ' ' || **pp == '\t') (*pp)++;
    while (**pp && **pp != ' ' && **pp != '\t') { if (i + 1 < wn) w[i++] = **pp; (*pp)++; }
    w[i] = 0;
    return i > 0;
}

/* এক লাইন — 0 = ঠিক, -EINVAL = বোঝা যায়নি */
static int fw_command(const char *line, int boot)
{
    char w[64], pr[8];
    const char *p = line;
    if (!next_word(&p, w, sizeof(w))) return 0;
    if (!strcmp(w, "on"))    { if (!(boot && kernel_cmdline_has("nofirewall"))) fw_on = 1; return 0; }
    if (!strcmp(w, "off"))   { fw_on = 0; return 0; }
    if (!strcmp(w, "reset")) { fw_defaults(); return 0; }
    if (!strcmp(w, "clear")) {               /* ধাপ ৪০প: প্রোগ্রামের নিয়মও (৪০ব: "এই চালুর জন্য" নিয়ম থাকে) */
        int i, k = 0;
        fw_nrule = 0;
        for (i = 0; i < fw_napp; i++) if (apps[i].temp) apps[k++] = apps[i];
        fw_napp = k;
        return 0;
    }
    if (!strcmp(w, "ask")) {                 /* ধাপ ৪০ব: ask in|out on|off */
        char d[8];
        int v;
        if (!next_word(&p, d, sizeof(d)) || !next_word(&p, w, sizeof(w))) return -EINVAL;
        if (!strcmp(w, "on")) v = 1; else if (!strcmp(w, "off")) v = 0; else return -EINVAL;
        if (!strcmp(d, "in")) ask_in = v; else if (!strcmp(d, "out")) ask_out = v; else return -EINVAL;
        return 0;
    }
    if (!strcmp(w, "app")) {                 /* ধাপ ৪০প: app PATH [out M] [in M] | app PATH remove */
        char path[PROC_EXE_MAX], k[16];
        int out = -1, in = -1, rm = 0, i, any = 0, temp = 0;
        struct fw_app *a;
        if (!next_word(&p, path, sizeof(path)) || path[0] != '/' || strlen(path) >= PROC_EXE_MAX - 1) return -EINVAL;
        while (next_word(&p, k, sizeof(k))) {
            any = 1;
            if (!strcmp(k, "remove")) { rm = 1; continue; }
            if (!strcmp(k, "temp")) { temp = 1; continue; }   /* ধাপ ৪০ব */
            if (strcmp(k, "out") && strcmp(k, "in")) return -EINVAL;
            if (!next_word(&p, w, sizeof(w))) return -EINVAL;
            if (k[0] == 'o') {
                out = !strcmp(w, "allow") ? A_ALLOW : !strcmp(w, "deny") ? A_DENY : !strcmp(w, "default") ? A_DEFAULT : -1;
                if (out < 0) return -EINVAL;
            } else {
                in = !strcmp(w, "allow") ? A_ALLOW : !strcmp(w, "deny") ? A_DENY : !strcmp(w, "lan") ? A_LAN :
                     !strcmp(w, "default") ? A_DEFAULT : -1;
                if (in < 0) return -EINVAL;
            }
        }
        if (!any) return -EINVAL;
        a = find_app(path);
        if (!a && !rm) {
            if (fw_napp >= FW_MAXAPP) return -ENOSPC;
            a = &apps[fw_napp++];
            memset(a, 0, sizeof(*a));
            strcpy(a->path, path);
            a->h = path_hash(path);
        }
        if (a && !rm) {
            if (out >= 0) a->out = (uint8_t)out;
            if (in >= 0) a->in = (uint8_t)in;
            a->temp = (uint8_t)temp;             /* ধাপ ৪০ব: conf থেকে আসা লাইন স্থায়ী করে */
        }
        if (a && (rm || (a->out == A_DEFAULT && a->in == A_DEFAULT))) {   /* কিছুই বাকি নেই — তালিকা থেকে সরানো */
            i = (int)(a - apps);
            apps[i] = apps[--fw_napp];
        }
        return 0;
    }
    if (!strcmp(w, "ping")) {
        if (!next_word(&p, w, sizeof(w))) return -EINVAL;
        if (!strcmp(w, "lan")) fw_ping = PING_LAN;
        else if (!strcmp(w, "all")) fw_ping = PING_ALL;
        else if (!strcmp(w, "off")) fw_ping = PING_OFF;
        else return -EINVAL;
        return 0;
    }
    if (!strcmp(w, "allow") || !strcmp(w, "deny")) {
        int allow = w[0] == 'a', proto, lan = 0, i;
        unsigned lo, hi;
        const char *q;
        if (!next_word(&p, pr, sizeof(pr)) || !next_word(&p, w, sizeof(w))) return -EINVAL;
        proto = !strcmp(pr, "tcp") ? P_TCP : !strcmp(pr, "udp") ? P_UDP : 0;
        q = w;
        lo = parse_num(&q);
        hi = lo;
        if (*q == '-') { q++; hi = parse_num(&q); }
        if (!proto || *q || lo == 0 || hi < lo || hi > 65535) return -EINVAL;
        if (next_word(&p, w, sizeof(w))) { if (strcmp(w, "lan")) return -EINVAL; lan = 1; }
        for (i = 0; i < fw_nrule; i++) {     /* একই পোর্ট-সীমা আগে থাকলে সরানো (allow-এ নতুনটা বসে) */
            if (rules[i].proto == proto && rules[i].lo == lo && rules[i].hi == hi) {
                rules[i] = rules[--fw_nrule];
                i--;
            }
        }
        if (!allow) return 0;
        if (fw_nrule >= FW_MAXRULE) return -ENOSPC;
        rules[fw_nrule].proto = (uint8_t)proto; rules[fw_nrule].lo = (uint16_t)lo;
        rules[fw_nrule].hi = (uint16_t)hi; rules[fw_nrule].lan = (uint8_t)lan;
        fw_nrule++;
        return 0;
    }
    if (!strcmp(w, "check")) {               /* check tcp|udp PORT ADDR | check ping ADDR */
        ip_addr_t a;
        unsigned port = 0;
        int proto, dir = 0;                      /* ধাপ ৪০প: check out|in PATH tcp|udp PORT ADDR */
        char path[PROC_EXE_MAX] = "";
        if (!next_word(&p, pr, sizeof(pr))) return -EINVAL;
        if (!strcmp(pr, "out") || !strcmp(pr, "in") || !strcmp(pr, "ask-in")) {
            dir = pr[0] == 'o' ? 1 : pr[0] == 'a' ? 3 : 2;
            if (!next_word(&p, path, sizeof(path)) || !next_word(&p, pr, sizeof(pr))) return -EINVAL;
            if (strcmp(pr, "tcp") && strcmp(pr, "udp")) return -EINVAL;
        }
        proto = !strcmp(pr, "tcp") ? P_TCP : !strcmp(pr, "udp") ? P_UDP : !strcmp(pr, "ping") ? P_PING : 0;
        if (!proto) return -EINVAL;
        if (proto != P_PING) {
            const char *q = w;
            if (!next_word(&p, w, sizeof(w))) return -EINVAL;
            port = parse_num(&q);
            if (*q || port == 0 || port > 65535) return -EINVAL;
        }
        if (!next_word(&p, w, sizeof(w)) || !ipaddr_aton(w, &a)) return -EINVAL;
        if (dir == 1) {                          /* ধাপ ৪০প: গণনা/লগ ছাড়া, rozos_fw_out-এর একই নিয়ম */
            const struct fw_app *ap = find_app(path);
            int ok = !fw_on || !ap || ap->out != A_DENY || ip_addr_isany(&a) || is_self(&a) || port == 53;
            ksnprintf(check_res, sizeof(check_res), "out %s %u %s %s", pr, port, w, ok ? "allowed" : "blocked");
            return 0;
        }
        if (dir == 3) {                          /* ধাপ ৪০ব (systest): আটকানো ভেতরে আসার জিজ্ঞাসা যেমন হতো */
            ask_in_post(path, find_app(path), proto, &a, port);
            ksnprintf(check_res, sizeof(check_res), "ask-in %s %u %s posted", pr, port, w);
            return 0;
        }
        if (dir == 2) {
            ksnprintf(check_res, sizeof(check_res), "in %s %u %s %s", pr, port, w,
                      fw_decide_in(proto, port, &a, find_app(path)) ? "allowed" : "blocked");
            return 0;
        }
        if (proto == P_PING) ksnprintf(check_res, sizeof(check_res), "ping %s %s", w, fw_decide(proto, 0, &a) ? "allowed" : "blocked");
        else ksnprintf(check_res, sizeof(check_res), "%s %u %s %s", pr, port, w, fw_decide(proto, port, &a) ? "allowed" : "blocked");
        return 0;
    }
    return -EINVAL;
}

static char rd_buf[8192];                    /* ধাপ ৪০প: ৪০৯৬ → ৮১৯২ (প্রোগ্রামের নিয়ম) */
static size_t rd_len;

static int64_t fw_dev_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    (void)ctx;
    net_lock_enter();
    if (off == 0) rd_len = (size_t)fw_format(rd_buf, sizeof(rd_buf));   /* নতুন পড়া — তাজা লেখা */
    net_lock_exit();
    if (off >= rd_len) return 0;
    if (len > rd_len - off) len = rd_len - (size_t)off;
    memcpy(buf, rd_buf + off, len);
    return (int64_t)len;
}

/* লেখা: লাইনে লাইনে কমান্ড; একটা ভুল লাইনে -EINVAL (আগের লাইনগুলো বসে গেছে) */
static int64_t fw_dev_write(void *ctx, uint64_t off, const void *buf, size_t len)
{
    const char *s = (const char *)buf;
    char line[320];                          /* ধাপ ৪০প: ১২৮ → ৩২০ (app-এর পথ) */
    size_t i = 0, k = 0;
    int boot = 0, rc = 0;
    (void)ctx; (void)off;
    net_lock_enter();
    while (i <= len) {
        char c = i < len ? s[i] : '\n';
        i++;
        if (c == '\n' || c == '\r') {
            char *h;
            line[k] = 0;
            k = 0;
            for (h = line; *h; h++) if (*h == '#') { *h = 0; break; }
            if (!strcmp(line, "boot")) { boot = 1; continue; }
            if (line[0] && (rc = fw_command(line, boot)) < 0) break;
            continue;
        }
        if (k + 1 < sizeof(line)) line[k++] = c;
    }
    net_lock_exit();
    return rc < 0 ? rc : (int64_t)len;
}

/* ---------- ধাপ ৪০ব: /dev/firewall-ask ---------- */

static char ask_buf[FW_ASKS * (PROC_EXE_MAX + IPADDR_STRLEN_MAX + 48)];
static size_t ask_len;

static int64_t ask_dev_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    (void)ctx;
    net_lock_enter();
    if (off == 0) {
        int i;
        uint64_t now = timer_uptime_ms();
        asker_ms = now ? now : 1;                /* fwask আছে */
        ask_len = 0;
        for (i = 0; i < FW_ASKS; i++) {
            struct fw_ask *k = &asks[i];
            if (k->used && !k->out && now - k->ms >= FW_ASK_MS) k->used = 0;   /* ভেতরে আসার পুরোনো জিজ্ঞাসা */
            if (!k->used || k->answered) continue;
            ask_len += (size_t)ksnprintf(ask_buf + ask_len, sizeof(ask_buf) - ask_len, "%u %s %s %s %s %u\n", k->id,
                                         k->out ? "out" : "in", k->path,
                                         k->proto == P_TCP ? "tcp" : k->proto == P_UDP ? "udp" : "ping", k->addr, k->port);
            if (ask_len >= sizeof(ask_buf)) { ask_len = sizeof(ask_buf); break; }
        }
    }
    net_lock_exit();
    if (off >= ask_len) return 0;
    if (len > ask_len - off) len = ask_len - (size_t)off;
    memcpy(buf, ask_buf + off, len);
    return (int64_t)len;
}

/* "answer ID allow|deny" — ভেতরে আসার জিজ্ঞাসা শুধু সারি থেকে সরে (নিয়ম fwask `firewall` দিয়ে বসায়) */
static int64_t ask_dev_write(void *ctx, uint64_t off, const void *buf, size_t len)
{
    char line[64], w[16];
    const char *p = line;
    unsigned id;
    int i, rc = -EINVAL;
    (void)ctx; (void)off;
    if (len >= sizeof(line)) return -EINVAL;
    memcpy(line, buf, len);
    line[len] = 0;
    for (i = 0; line[i]; i++) if (line[i] == '\r' || line[i] == '\n') { line[i] = 0; break; }   /* প্রথম লাইনটাই */
    if (!next_word(&p, w, sizeof(w)) || strcmp(w, "answer") || !next_word(&p, w, sizeof(w))) return -EINVAL;
    { const char *q = w; id = parse_num(&q); if (*q || !id) return -EINVAL; }
    if (!next_word(&p, w, sizeof(w)) || (strcmp(w, "allow") && strcmp(w, "deny"))) return -EINVAL;
    net_lock_enter();
    rc = 0;
    for (i = 0; i < FW_ASKS; i++) {
        struct fw_ask *k = &asks[i];
        if (!k->used || k->id != id) continue;
        k->answered = 1;
        k->deny = w[0] == 'd';
        if (!k->waiters) k->used = 0;            /* কেউ অপেক্ষায় নেই — এখনই খালি */
    }
    net_lock_exit();
    return rc < 0 ? rc : (int64_t)len;
}

void fw_init(void)
{
    fw_defaults();
    if (kernel_cmdline_has("nofirewall")) {
        fw_on = 0;
        kprintf("[fw] firewall OFF (nofirewall)\n");
    }
    devfs_register("firewall", fw_dev_read, fw_dev_write, NULL);
    devfs_register("firewall-ask", ask_dev_read, ask_dev_write, NULL);   /* ধাপ ৪০ব */
}
