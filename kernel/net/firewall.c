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
 *   check tcp|udp|ping [PORT] ADDR — নিয়ম অনুযায়ী কী হতো (পড়ার "check:" লাইনে; systest-এর জন্য) */
#include <stdint.h>
#include <stddef.h>
#include <rozos/firewall.h>
#include <rozos/net.h>
#include <rozos/devfs.h>
#include <rozos/timer.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>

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

#define FW_MAXRULE  32
#define FW_TRACK    256                      /* UDP: আমরা কাকে পাঠিয়েছি (উত্তরের জন্য) */
#define FW_TRACK_MS 60000
#define FW_RECENT   16
#define FW_DROPLET  47474                    /* rozDroplet (ports/rozdroplet/proto.h DL_PORT) */

enum { P_TCP = 1, P_UDP = 2, P_PING = 3 };
enum { PING_OFF = 0, PING_LAN = 1, PING_ALL = 2 };

struct fw_rule  { uint8_t proto, lan; uint16_t lo, hi; };
struct fw_track { uint16_t lport, rport; ip_addr_t rip; uint64_t ms; };
struct fw_event { uint64_t ms; uint8_t proto; uint16_t sport, dport; ip_addr_t src; };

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

static void fw_blocked(int proto, const ip_addr_t *src, unsigned sport, unsigned dport)
{
    struct fw_event *e = &recent[recent_n++ % FW_RECENT];
    uint64_t now = timer_uptime_ms();
    e->ms = now; e->proto = (uint8_t)proto; e->sport = (uint16_t)sport; e->dport = (uint16_t)dport;
    ip_addr_copy(e->src, *src);
    if (proto == P_TCP) blk_tcp++; else if (proto == P_UDP) blk_udp++; else blk_ping++;
    if (now - log_ms >= 1000) {              /* লগ ভরে না যায়: সেকেন্ডে একটা লাইন */
        char a[IPADDR_STRLEN_MAX];
        ipaddr_ntoa_r(src, a, sizeof(a));
        if (proto == P_PING) kprintf("[fw] blocked ping from %s", a);
        else kprintf("[fw] blocked %s %s:%u -> :%u", proto == P_TCP ? "tcp" : "udp", a, sport, dport);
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
    fw_blocked(P_PING, &src, 0, 0);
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
    fw_blocked(P_PING, &src, 0, 0);
    pbuf_free(p);
    return 1;
}

/* TCP: শুধু LISTEN pcb (নতুন সংযোগ) দেখা; 0 = চলবে, -1 = ফেলা (lwIP pbuf ছাড়ে, উত্তর পাঠায় না) */
int rozos_fw_tcp_input(struct tcp_pcb *pcb, const void *tcphdr)
{
    if (!fw_on || pcb->state != LISTEN) return 0;
    if (fw_decide(P_TCP, pcb->local_port, ip_current_src_addr())) { pass_tcp++; return 0; }
    fw_blocked(P_TCP, ip_current_src_addr(), ((const struct tcp_hdr *)tcphdr)->src /* tcp_input আগেই host order করেছে */, pcb->local_port);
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
    if (!fw_on) return 1;
    if ((!IP_IS_V6(src) && dport == 68) || (IP_IS_V6(src) && dport == 546)) return 1;   /* DHCP, DHCPv6 */
    if (track_hit(dport, sport, src) || fw_decide(P_UDP, dport, src)) { if (pcb) pass_udp++; return 1; }
    if (pcb) fw_blocked(P_UDP, src, sport, dport);
    return 0;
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
    PUT("blocked: tcp %llu udp %llu ping %llu\n", (unsigned long long)blk_tcp, (unsigned long long)blk_udp, (unsigned long long)blk_ping);
    PUT("passed: tcp %llu udp %llu ping %llu\n", (unsigned long long)pass_tcp, (unsigned long long)pass_udp, (unsigned long long)pass_ping);
    PUT("udp-replies: %d/%d\n", used, FW_TRACK);
    PUT("check: %s\n", check_res);
    cnt = recent_n < FW_RECENT ? recent_n : FW_RECENT;
    PUT("recent: %u\n", cnt);
    for (k = 0; k < cnt; k++) {
        const struct fw_event *e = &recent[(recent_n - 1 - k) % FW_RECENT];
        char a[IPADDR_STRLEN_MAX];
        ipaddr_ntoa_r(&e->src, a, sizeof(a));
        if (e->proto == P_PING) PUT("  %llus ago ping from %s\n", (unsigned long long)((now - e->ms) / 1000), a);
        else if (e->proto == P_TCP) PUT("  %llus ago tcp %s:%u -> :%u\n", (unsigned long long)((now - e->ms) / 1000), a, e->sport, e->dport);
        else PUT("  %llus ago udp %s:%u -> :%u\n", (unsigned long long)((now - e->ms) / 1000), a, e->sport, e->dport);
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
    if (!strcmp(w, "clear")) { fw_nrule = 0; return 0; }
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
        int proto;
        if (!next_word(&p, pr, sizeof(pr))) return -EINVAL;
        proto = !strcmp(pr, "tcp") ? P_TCP : !strcmp(pr, "udp") ? P_UDP : !strcmp(pr, "ping") ? P_PING : 0;
        if (!proto) return -EINVAL;
        if (proto != P_PING) {
            const char *q = w;
            if (!next_word(&p, w, sizeof(w))) return -EINVAL;
            port = parse_num(&q);
            if (*q || port == 0 || port > 65535) return -EINVAL;
        }
        if (!next_word(&p, w, sizeof(w)) || !ipaddr_aton(w, &a)) return -EINVAL;
        if (proto == P_PING) ksnprintf(check_res, sizeof(check_res), "ping %s %s", w, fw_decide(proto, 0, &a) ? "allowed" : "blocked");
        else ksnprintf(check_res, sizeof(check_res), "%s %u %s %s", pr, port, w, fw_decide(proto, port, &a) ? "allowed" : "blocked");
        return 0;
    }
    return -EINVAL;
}

static char rd_buf[4096];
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
    char line[128];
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

void fw_init(void)
{
    fw_defaults();
    if (kernel_cmdline_has("nofirewall")) {
        fw_on = 0;
        kprintf("[fw] firewall OFF (nofirewall)\n");
    }
    devfs_register("firewall", fw_dev_read, fw_dev_write, NULL);
}
