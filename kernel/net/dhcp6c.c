/* rozOS ধাপ ৩৮ভ — DHCPv6 client (RFC 8415), প্রতিটা কার্ডে আলাদা
 *
 * রাউটারের RA-তে:
 *   M পতাকা (managed)  → stateful: Solicit → Advertise → Request → Reply = একটা IPv6 ঠিকানা (/128) + DNS;
 *                         T1-এ Renew (একই সার্ভার), T2-এ Rebind (যেকোনো সার্ভার), মেয়াদ ফুরোলে আবার Solicit।
 *                         Rapid Commit (Solicit → Reply সরাসরি) সার্ভার চাইলে।
 *   শুধু O পতাকা       → stateless: Information-Request → Reply = DNS (২৪ ঘণ্টা বা সার্ভারের বলা সময় পরে আবার)।
 * ঠিকানা lwIP-এর netif-এ বসে (DAD lwIP করে; "duplicate" হলে Decline পাঠিয়ে আবার খোঁজা); মেয়াদ lwIP-এর
 * nd6 টাইমারই কমায়। SLAAC (nd6.c) এই ঘর ছোঁয় না (dhcp6c_is_lease)। DNS যায় lwIP-এর ঘর ৩-এ।
 * বন্ধ/রিস্টার্টের আগে Release (dhcp6c_release_all)। সব ডাক net_lock ধরে (netd বা syscall)।
 *
 * পুনরায় পাঠানো (RFC 8415 §15): RT = IRT ± ১০%, তারপর দ্বিগুণ (± ১০%), সর্বোচ্চ MRT।
 * Solicit/Information-Request-এর MRT এখানে ১২০ s (RFC-র ৩৬০০ s-এর বদলে — রাউটার পরে চালু হলে দ্রুত পাওয়া)। */

#include <stdint.h>
#include <stdarg.h>
#include <stddef.h>
#include <rozos/timer.h>
#include <rozos/string.h>
#include <rozos/printf.h>

#include "lwip/netif.h"
#include "lwip/udp.h"
#include "lwip/ip.h"
#include "lwip/dns.h"
#include "lwip/pbuf.h"
#include "lwip/ip6_addr.h"
#include "rozos_dhcp6.h"

extern uint32_t rozos_net_rand(void);                  /* net.c */
extern void net_log_event(const char *fmt, ...);       /* net.c: kmon-এর net ঘটনা */

#define D6_CLIENT_PORT 546
#define D6_SERVER_PORT 547

/* বার্তা */
#define M_SOLICIT   1
#define M_ADVERTISE 2
#define M_REQUEST   3
#define M_RENEW     5
#define M_REBIND    6
#define M_REPLY     7
#define M_RELEASE   8
#define M_DECLINE   9
#define M_INFOREQ   11

/* option */
#define O_CLIENTID  1
#define O_SERVERID  2
#define O_IA_NA     3
#define O_IAADDR    5
#define O_ORO       6
#define O_PREF      7
#define O_ELAPSED   8
#define O_STATUS    13
#define O_RAPID     14
#define O_DNS       23
#define O_DOMAINS   24
#define O_INFO_REFRESH 32

/* status */
#define S_SUCCESS     0
#define S_NOADDRS     2
#define S_NOBINDING   3
#define S_USEMULTICAST 5

#define MAX_IF   4
#define SID_MAX  128
#define BUF_MAX  1280

struct d6 {
    struct netif *nif;
    int state;
    uint32_t xid;
    uint64_t start_ms;                    /* এই আদান-প্রদানের শুরু (Elapsed Time) */
    uint64_t next_ms;                     /* পরের পাঠানো */
    uint32_t rt_ms, irt_ms, mrt_ms;
    int tries, mrc;
    int sent_once;                        /* এই আদান-প্রদানে অন্তত একবার পাঠানো (Solicit-এর প্রথম RT) */
    /* সার্ভার */
    uint8_t sid[SID_MAX];
    int sid_len;
    int adv_pref;                         /* -1 = কোনো Advertise নেই */
    /* lease */
    int bound;
    uint8_t addr[16];
    uint32_t t1, t2, pref, valid;
    uint64_t bound_ms;
    int slot;                             /* netif-এর ঠিকানার ঘর, -1 = নেই */
    uint64_t retry_ms;                    /* NoAddrsAvail/Decline-এর পরে আবার Solicit */
    uint64_t info_refresh_ms;
    int dns_set;
    int told;                             /* ঠিকানার বার্তা দেখানো হয়েছে */
};

static struct d6 d6s[MAX_IF];
static struct udp_pcb *pcb;
static uint8_t rx[BUF_MAX];

static uint64_t now_ms(void) { return timer_uptime_ms(); }

static struct d6 *d6_find(struct netif *nif, int create)
{
    int i;
    for (i = 0; i < MAX_IF; i++) if (d6s[i].nif == nif) return &d6s[i];
    if (!create) return NULL;
    for (i = 0; i < MAX_IF; i++)
        if (!d6s[i].nif) {
            memset(&d6s[i], 0, sizeof(d6s[i]));
            d6s[i].nif = nif;
            d6s[i].slot = -1;
            d6s[i].adv_pref = -1;
            return &d6s[i];
        }
    return NULL;
}

static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* DUID-LL (type 3, hardware 1 = Ethernet, MAC) */
static int duid(const struct d6 *d, uint8_t *out)
{
    put16(out, 3);
    put16(out + 2, 1);
    memcpy(out + 4, d->nif->hwaddr, 6);
    return 10;
}

static uint32_t iaid(const struct d6 *d)
{
    const uint8_t *m = d->nif->hwaddr;
    return (uint32_t)m[2] << 24 | (uint32_t)m[3] << 16 | (uint32_t)m[4] << 8 | m[5];
}

/* ±১০% (first = শুধু ধনাত্মক, Solicit-এর প্রথম বার) */
static uint32_t jitter(uint32_t base, int first)
{
    int r = (int)(rozos_net_rand() % 2001u) - 1000;      /* -1000..1000 = ±১০% (×১০০০০) */
    int64_t v;
    if (first && r < 0) r = -r;
    v = (int64_t)base + (int64_t)base * r / 10000;
    return v < 1 ? 1 : (uint32_t)v;
}

static const char *ifname(const struct d6 *d)
{
    static char n[4];
    n[0] = d->nif->name[0];
    n[1] = d->nif->name[1];
    n[2] = (char)('0' + d->nif->num % 10);
    n[3] = 0;
    return n;
}

/* ---------- পাঠানো ---------- */
static int opt(uint8_t *b, int n, uint16_t code, const void *data, uint16_t len)
{
    if (n + 4 + len > BUF_MAX) return n;
    put16(b + n, code);
    put16(b + n + 2, len);
    if (len) memcpy(b + n + 4, data, len);
    return n + 4 + len;
}

static void d6_send(struct d6 *d, int type)
{
    uint8_t b[512], t[64];
    int n = 4, k;
    uint32_t el;
    ip_addr_t dst;
    struct pbuf *p;

    if (!pcb) return;
    b[0] = (uint8_t)type;
    b[1] = (uint8_t)(d->xid >> 16);
    b[2] = (uint8_t)(d->xid >> 8);
    b[3] = (uint8_t)d->xid;
    k = duid(d, t);
    n = opt(b, n, O_CLIENTID, t, (uint16_t)k);
    el = d->sent_once ? (uint32_t)((now_ms() - d->start_ms) / 10) : 0;
    if (el > 0xffff) el = 0xffff;
    put16(t, (uint16_t)el);
    n = opt(b, n, O_ELAPSED, t, 2);
    if (type != M_RELEASE && type != M_DECLINE) {
        put16(t, O_DNS);
        put16(t + 2, O_DOMAINS);
        k = 4;
        if (type == M_INFOREQ) { put16(t + 4, O_INFO_REFRESH); k = 6; }
        n = opt(b, n, O_ORO, t, (uint16_t)k);
    }
    if (type == M_REQUEST || type == M_RENEW || type == M_RELEASE || type == M_DECLINE)
        n = opt(b, n, O_SERVERID, d->sid, (uint16_t)d->sid_len);
    if (type == M_SOLICIT) n = opt(b, n, O_RAPID, NULL, 0);
    if (type != M_INFOREQ) {                              /* IA_NA (Renew/Rebind/Release/Decline-এ ঠিকানাসহ) */
        uint8_t ia[12 + 4 + 24];
        int il = 12;
        put32(ia, iaid(d));
        put32(ia + 4, 0);                                 /* T1/T2: সার্ভার ঠিক করুক */
        put32(ia + 8, 0);
        if (d->bound && type != M_SOLICIT) {
            put16(ia + 12, O_IAADDR);
            put16(ia + 14, 24);
            memcpy(ia + 16, d->addr, 16);
            put32(ia + 32, 0);
            put32(ia + 36, 0);
            il = 40;
        }
        n = opt(b, n, O_IA_NA, ia, (uint16_t)il);
    }
    p = pbuf_alloc(PBUF_TRANSPORT, (u16_t)n, PBUF_RAM);
    if (!p) return;
    pbuf_take(p, b, (u16_t)n);
    IP_ADDR6_HOST(&dst, 0xFF020000UL, 0, 0, 0x00010002UL);   /* All_DHCP_Relay_Agents_and_Servers */
    ip6_addr_assign_zone(ip_2_ip6(&dst), IP6_MULTICAST, d->nif);
    udp_sendto_if(pcb, p, &dst, D6_SERVER_PORT, d->nif);
    pbuf_free(p);
    d->sent_once = 1;
}

/* নতুন আদান-প্রদান শুরু (delay_ms = প্রথম পাঠানোর আগে) */
static void d6_begin(struct d6 *d, int state, uint32_t irt_s, uint32_t mrt_s, int mrc, uint32_t delay_ms)
{
    d->state = state;
    d->xid = rozos_net_rand() & 0xffffffu;
    d->irt_ms = irt_s * 1000u;
    d->mrt_ms = mrt_s * 1000u;
    d->rt_ms = 0;
    d->mrc = mrc;
    d->tries = 0;
    d->sent_once = 0;
    d->start_ms = now_ms();
    d->next_ms = d->start_ms + delay_ms;
    if (state == ROZOS_DHCP6_SOLICIT) { d->adv_pref = -1; d->sid_len = 0; }
}

static void d6_transmit(struct d6 *d)
{
    static const int type_of[] = { 0, M_INFOREQ, 0, M_SOLICIT, M_REQUEST, 0, M_RENEW, M_REBIND };
    if (!d->sent_once) d->start_ms = now_ms();
    if (d->rt_ms == 0) d->rt_ms = jitter(d->irt_ms, d->state == ROZOS_DHCP6_SOLICIT);
    else {
        uint64_t r = (uint64_t)d->rt_ms * 2;
        r = jitter((uint32_t)(r > 0xffffffffu ? 0xffffffffu : r), 0);
        if (d->mrt_ms && r > d->mrt_ms) r = jitter(d->mrt_ms, 0);
        d->rt_ms = (uint32_t)r;
    }
    d->tries++;
    d6_send(d, type_of[d->state]);
    d->next_ms = now_ms() + d->rt_ms;
}

/* ---------- ঠিকানা ---------- */
static void dns_clear(struct d6 *d)
{
    if (d->dns_set) { dns_setserver(ROZOS_DHCP6_DNS_SLOT, NULL); d->dns_set = 0; }
}

static void lease_drop(struct d6 *d, const char *why)
{
    if (d->slot >= 0 && d->slot < LWIP_IPV6_NUM_ADDRESSES &&
        !memcmp(&netif_ip6_addr(d->nif, d->slot)->addr[0], d->addr, 16))
        netif_ip6_addr_set_state(d->nif, (s8_t)d->slot, IP6_ADDR_INVALID);
    if (d->bound) net_log_event("%s: DHCPv6 address dropped (%s)", ifname(d), why);
    d->bound = 0;
    d->slot = -1;
    d->told = 0;
}

static void lease_set(struct d6 *d, const uint8_t *a, uint32_t pref, uint32_t valid, uint32_t t1, uint32_t t2)
{
    ip6_addr_t ip;
    int i, slot = -1, isnew = 0;

    if (d->bound && memcmp(d->addr, a, 16)) lease_drop(d, "the server gave another");
    memcpy(&ip.addr[0], a, 16);
    ip6_addr_clear_zone(&ip);
    for (i = 1; i < LWIP_IPV6_NUM_ADDRESSES; i++)          /* ঘর ০ = link-local */
        if (!ip6_addr_isinvalid(netif_ip6_addr_state(d->nif, i)) && ip6_addr_eq(&ip, netif_ip6_addr(d->nif, i))) { slot = i; break; }
    if (slot < 0) {
        for (i = 1; i < LWIP_IPV6_NUM_ADDRESSES; i++)
            if (ip6_addr_isinvalid(netif_ip6_addr_state(d->nif, i))) { slot = i; break; }
        if (slot < 0) { net_log_event("%s: DHCPv6 - no free address slot", ifname(d)); return; }
        isnew = 1;
        ip_addr_copy_from_ip6(d->nif->ip6_addr[slot], ip);
    }
    netif_ip6_addr_set_valid_life(d->nif, slot, valid);
    netif_ip6_addr_set_pref_life(d->nif, slot, pref);
    if (isnew) netif_ip6_addr_set_state(d->nif, (s8_t)slot, IP6_ADDR_TENTATIVE);   /* DAD lwIP করে */
    else if (pref > 0 && ip6_addr_isdeprecated(netif_ip6_addr_state(d->nif, slot)))
        netif_ip6_addr_set_state(d->nif, (s8_t)slot, IP6_ADDR_PREFERRED);
    memcpy(d->addr, a, 16);
    d->slot = slot;
    d->bound = 1;
    d->pref = pref;
    d->valid = valid;
    /* T1/T2 না দিলে RFC-র পরামর্শ: preferred-এর ০.৫ আর ০.৮ */
    if (t1 == 0) t1 = pref == IP6_ADDR_LIFE_INFINITE ? IP6_ADDR_LIFE_INFINITE : pref / 2;
    if (t2 == 0) t2 = pref == IP6_ADDR_LIFE_INFINITE ? IP6_ADDR_LIFE_INFINITE : pref / 5 * 4;
    if (t1 > t2) t1 = t2;
    if (t1 < 10 && t1 != 0) t1 = 10;
    if (t2 < t1) t2 = t1;
    d->t1 = t1;
    d->t2 = t2;
    d->bound_ms = now_ms();
    d->state = ROZOS_DHCP6_BOUND;
    d->retry_ms = 0;
}

int dhcp6c_is_lease(struct netif *nif, int idx)
{
    struct d6 *d = d6_find(nif, 0);
    return d && d->bound && d->slot == idx && idx >= 0 && idx < LWIP_IPV6_NUM_ADDRESSES &&
           !memcmp(&netif_ip6_addr(nif, idx)->addr[0], d->addr, 16);
}

/* ---------- পাওয়া ---------- */
struct parsed {
    const uint8_t *cid, *sid, *dns, *addr;
    int cid_len, sid_len, dns_len, pref, rapid, status, ia_status, addr_status, has_ia;
    uint32_t t1, t2, apref, avalid, refresh;
};

static int status_of(const uint8_t *v, int len) { return len >= 2 ? get16(v) : S_SUCCESS; }

static void parse_ia(struct d6 *d, const uint8_t *v, int len, struct parsed *P)
{
    int o = 12;
    if (len < 12 || get32(v) != iaid(d)) return;
    P->has_ia = 1;
    P->t1 = get32(v + 4);
    P->t2 = get32(v + 8);
    while (o + 4 <= len) {
        int c = get16(v + o), l = get16(v + o + 2);
        const uint8_t *w = v + o + 4;
        if (o + 4 + l > len) break;
        if (c == O_STATUS) P->ia_status = status_of(w, l);
        else if (c == O_IAADDR && l >= 24 && !P->addr) {
            int q = 24;
            P->addr = w;
            P->apref = get32(w + 16);
            P->avalid = get32(w + 20);
            while (q + 4 <= l) {                          /* IAADDR-এর ভেতরের status */
                int c2 = get16(w + q), l2 = get16(w + q + 2);
                if (q + 4 + l2 > l) break;
                if (c2 == O_STATUS) P->addr_status = status_of(w + q + 4, l2);
                q += 4 + l2;
            }
        }
        o += 4 + l;
    }
}

static void take_dns(struct d6 *d, const struct parsed *P)
{
    ip_addr_t a;
    if (!P->dns || P->dns_len < 16) return;
    IP_SET_TYPE_VAL(a, IPADDR_TYPE_V6);
    memcpy(&ip_2_ip6(&a)->addr[0], P->dns, 16);
    ip6_addr_clear_zone(ip_2_ip6(&a));
    ip6_addr_assign_zone(ip_2_ip6(&a), IP6_UNKNOWN, d->nif);
    dns_setserver(ROZOS_DHCP6_DNS_SLOT, &a);
    d->dns_set = 1;
}

static void bind_reply(struct d6 *d, const struct parsed *P, const char *how)
{
    char a[48];
    ip6_addr_t ip;
    if (!P->addr || P->avalid == 0 || P->apref > P->avalid) return;
    lease_set(d, P->addr, P->apref, P->avalid, P->t1, P->t2);
    if (!d->bound) return;
    take_dns(d, P);
    if (P->sid && P->sid_len <= SID_MAX) { memcpy(d->sid, P->sid, (size_t)P->sid_len); d->sid_len = P->sid_len; }
    memcpy(&ip.addr[0], d->addr, 16);
    ip6_addr_clear_zone(&ip);
    if (ip6addr_ntoa_r(&ip, a, sizeof(a))) {
        char *c;
        for (c = a; *c; c++) if (*c >= 'A' && *c <= 'F') *c = (char)(*c - 'A' + 'a');
        net_log_event("%s: DHCPv6 %s %s", ifname(d), how, a);
    }
}

static void d6_recv(void *arg, struct udp_pcb *upcb, struct pbuf *p, const ip_addr_t *from, u16_t port)
{
    struct netif *nif = ip_current_input_netif();
    struct d6 *d = nif ? d6_find(nif, 0) : NULL;
    struct parsed P;
    uint8_t my[16];
    int len, o = 4, type, mylen;
    (void)arg; (void)upcb; (void)from; (void)port;

    if (!d || d->state == ROZOS_DHCP6_OFF || p->tot_len < 4) { pbuf_free(p); return; }
    len = p->tot_len > BUF_MAX ? BUF_MAX : p->tot_len;
    pbuf_copy_partial(p, rx, (u16_t)len, 0);
    pbuf_free(p);
    type = rx[0];
    if (((uint32_t)rx[1] << 16 | (uint32_t)rx[2] << 8 | rx[3]) != d->xid) return;
    memset(&P, 0, sizeof(P));
    P.pref = 0;
    while (o + 4 <= len) {
        int c = get16(rx + o), l = get16(rx + o + 2);
        const uint8_t *v = rx + o + 4;
        if (o + 4 + l > len) break;
        switch (c) {
        case O_CLIENTID: P.cid = v; P.cid_len = l; break;
        case O_SERVERID: P.sid = v; P.sid_len = l; break;
        case O_IA_NA:    if (!P.has_ia) parse_ia(d, v, l, &P); break;
        case O_PREF:     if (l >= 1) P.pref = v[0]; break;
        case O_STATUS:   P.status = status_of(v, l); break;
        case O_RAPID:    P.rapid = 1; break;
        case O_DNS:      P.dns = v; P.dns_len = l; break;
        case O_INFO_REFRESH: if (l >= 4) P.refresh = get32(v); break;
        default: break;
        }
        o += 4 + l;
    }
    mylen = duid(d, my);
    if (!P.cid || P.cid_len != mylen || memcmp(P.cid, my, (size_t)mylen)) return;   /* অন্য কারও */
    if (!P.sid || P.sid_len <= 0 || P.sid_len > SID_MAX) return;

    if (d->state == ROZOS_DHCP6_INFO && type == M_REPLY) {
        uint32_t r = P.refresh ? P.refresh : 86400;
        if (r < 600) r = 600;
        take_dns(d, &P);
        d->state = ROZOS_DHCP6_INFO_DONE;
        d->info_refresh_ms = now_ms() + (uint64_t)r * 1000;
        net_log_event("%s: DHCPv6 information%s", ifname(d), P.dns ? " - DNS from the server" : "");
        return;
    }
    if (d->state == ROZOS_DHCP6_SOLICIT) {
        int usable = P.addr && P.avalid && P.status == S_SUCCESS && P.ia_status == S_SUCCESS && P.addr_status == S_SUCCESS;
        if (type == M_REPLY && P.rapid && usable) { bind_reply(d, &P, "address"); return; }
        if (type != M_ADVERTISE || !usable) return;       /* NoAddrsAvail ইত্যাদি = এই সার্ভার বাদ */
        if (P.pref > d->adv_pref) {
            d->adv_pref = P.pref;
            memcpy(d->sid, P.sid, (size_t)P.sid_len);
            d->sid_len = P.sid_len;
        }
        /* ২৫৫ = সাথে সাথে Request; প্রথম RT পেরিয়ে গেলে (দ্বিতীয় Solicit-এর পরে) প্রথম Advertise-ই নেওয়া (RFC 8415 §18.2.1) */
        if (P.pref == 255 || d->tries > 1) d->next_ms = now_ms();
        return;
    }
    if (type != M_REPLY) return;
    if (d->state == ROZOS_DHCP6_REQUEST || d->state == ROZOS_DHCP6_RENEW || d->state == ROZOS_DHCP6_REBIND) {
        int was = d->state;
        if (P.status == S_USEMULTICAST) return;                        /* UseMulticast — আমরা multicast-ই পাঠাই, চালিয়ে যাওয়া */
        if (d->state != ROZOS_DHCP6_REBIND && d->sid_len && (P.sid_len != d->sid_len || memcmp(P.sid, d->sid, (size_t)d->sid_len)))
            return;                                       /* অন্য সার্ভারের উত্তর */
        if (P.ia_status == S_NOBINDING || P.ia_status == S_NOADDRS || P.status == S_NOADDRS ||
            !P.addr || P.avalid == 0 || P.addr_status != S_SUCCESS) {
            lease_drop(d, P.ia_status == S_NOBINDING ? "the server forgot it" : "the server has no address");
            dns_clear(d);
            d6_begin(d, ROZOS_DHCP6_SOLICIT, 1, 120, 0, 2000);
            return;
        }
        bind_reply(d, &P, was == ROZOS_DHCP6_REQUEST ? "address" : "lease renewed for");
    }
}

/* ---------- RA, টাইমার ---------- */
static void pcb_open(void)
{
    if (pcb) return;
    pcb = udp_new_ip_type(IPADDR_TYPE_V6);
    if (!pcb) return;
    if (udp_bind(pcb, IP6_ADDR_ANY, D6_CLIENT_PORT) != ERR_OK) { udp_remove(pcb); pcb = NULL; return; }
    udp_recv(pcb, d6_recv, NULL);
}

void dhcp6c_ra(struct netif *nif, int managed, int other)
{
    struct d6 *d;
    if (!managed && !other) return;
    d = d6_find(nif, 1);
    if (!d) return;
    pcb_open();
    if (managed) {
        if (d->state >= ROZOS_DHCP6_SOLICIT) return;      /* আগেই চলছে */
        net_log_event("%s: router asks for DHCPv6 (address)", ifname(d));
        d6_begin(d, ROZOS_DHCP6_SOLICIT, 1, 120, 0, rozos_net_rand() % 1000u);   /* SOL_MAX_DELAY ১ s */
    } else if (d->state == ROZOS_DHCP6_OFF) {
        net_log_event("%s: router asks for DHCPv6 (DNS only)", ifname(d));
        d6_begin(d, ROZOS_DHCP6_INFO, 1, 120, 0, rozos_net_rand() % 1000u);      /* INF_MAX_DELAY ১ s */
    }
}

static void decline(struct d6 *d)
{
    d->xid = rozos_net_rand() & 0xffffffu;
    d->sent_once = 0;
    d6_send(d, M_DECLINE);                                /* একবার — উত্তরের অপেক্ষা নয় */
}

void dhcp6c_tick(void)
{
    int i;
    uint64_t now = now_ms();
    for (i = 0; i < MAX_IF; i++) {
        struct d6 *d = &d6s[i];
        if (!d->nif || d->state == ROZOS_DHCP6_OFF) continue;
        if (!netif_is_link_up(d->nif)) continue;
        if (d->bound) {                                   /* lwIP-এর দিক থেকে ঠিকানার অবস্থা */
            u8_t st = d->slot >= 0 ? netif_ip6_addr_state(d->nif, d->slot) : IP6_ADDR_INVALID;
            if (ip6_addr_isduplicated(st)) {
                net_log_event("%s: DHCPv6 address is used by another computer - declined", ifname(d));
                decline(d);
                lease_drop(d, "duplicate");
                d6_begin(d, ROZOS_DHCP6_SOLICIT, 1, 120, 0, 2000);
                continue;
            }
            if (ip6_addr_isinvalid(st) || memcmp(&netif_ip6_addr(d->nif, d->slot)->addr[0], d->addr, 16)) {
                lease_drop(d, "lease ran out");
                dns_clear(d);
                d6_begin(d, ROZOS_DHCP6_SOLICIT, 1, 120, 0, 0);
                continue;
            }
            if (!d->told && ip6_addr_ispreferred(st)) {
                char a[48];
                ip6_addr_t ip;
                memcpy(&ip.addr[0], d->addr, 16);
                ip6_addr_clear_zone(&ip);
                d->told = 1;
                if (ip6addr_ntoa_r(&ip, a, sizeof(a))) {
                    char *c;
                    for (c = a; *c; c++) if (*c >= 'A' && *c <= 'F') *c = (char)(*c - 'A' + 'a');
                    kprintf("[net] %s: IPv6 %s (DHCPv6)\n", ifname(d), a);
                }
            }
        }
        switch (d->state) {
        case ROZOS_DHCP6_BOUND:
            if (d->t1 != IP6_ADDR_LIFE_INFINITE && now >= d->bound_ms + (uint64_t)d->t1 * 1000)
                d6_begin(d, ROZOS_DHCP6_RENEW, 10, 600, 0, 0);
            break;
        case ROZOS_DHCP6_RENEW:
            if (d->t2 != IP6_ADDR_LIFE_INFINITE && now >= d->bound_ms + (uint64_t)d->t2 * 1000) {
                d6_begin(d, ROZOS_DHCP6_REBIND, 10, 600, 0, 0);
                break;
            }
            if (now >= d->next_ms) d6_transmit(d);
            break;
        case ROZOS_DHCP6_REBIND:                          /* শেষ = ঠিকানার মেয়াদ ফুরোনো (ওপরে) */
            if (now >= d->next_ms) d6_transmit(d);
            break;
        case ROZOS_DHCP6_SOLICIT:
            if (now < d->next_ms) break;
            if (d->sent_once && d->adv_pref >= 0) {       /* প্রথম RT শেষ (বা ২৫৫) — সেরা সার্ভারে Request */
                d6_begin(d, ROZOS_DHCP6_REQUEST, 1, 30, 10, 0);
                d6_transmit(d);
                break;
            }
            d6_transmit(d);
            break;
        case ROZOS_DHCP6_REQUEST:
            if (now < d->next_ms) break;
            if (d->tries >= d->mrc) {                     /* সার্ভার চুপ — আবার খোঁজা */
                d6_begin(d, ROZOS_DHCP6_SOLICIT, 1, 120, 0, 0);
                break;
            }
            d6_transmit(d);
            break;
        case ROZOS_DHCP6_INFO:
            if (now >= d->next_ms) d6_transmit(d);
            break;
        case ROZOS_DHCP6_INFO_DONE:
            if (now >= d->info_refresh_ms) d6_begin(d, ROZOS_DHCP6_INFO, 1, 120, 0, 0);
            break;
        default:
            break;
        }
    }
}

int dhcp6c_state(struct netif *nif)
{
    struct d6 *d = d6_find(nif, 0);
    return d ? d->state : ROZOS_DHCP6_OFF;
}

void dhcp6c_reset(struct netif *nif)
{
    struct d6 *d = d6_find(nif, 0);
    if (!d || d->state == ROZOS_DHCP6_OFF) return;
    lease_drop(d, "network changed");
    dns_clear(d);
    d->state = ROZOS_DHCP6_OFF;                           /* রাউটারের পরের RA আবার শুরু করবে */
}

void dhcp6c_release_all(void)
{
    int i;
    for (i = 0; i < MAX_IF; i++) {
        struct d6 *d = &d6s[i];
        if (!d->nif || !d->bound || !d->sid_len || !netif_is_link_up(d->nif)) continue;
        d->xid = rozos_net_rand() & 0xffffffu;
        d->sent_once = 0;
        d6_send(d, M_RELEASE);
        lease_drop(d, "released");
        dns_clear(d);
        d->state = ROZOS_DHCP6_OFF;
    }
}
