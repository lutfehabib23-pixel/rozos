/* rozOS — নেটওয়ার্ক: lwIP-এর সাথে যোগ, netd থ্রেড, DHCP (rozos/net.h দেখুন)
 *
 * প্রতিটি NIC একটা lwIP netif। ফ্রেম পাঠানো: lwIP → netif_output → dev->transmit।
 * ফ্রেম পাওয়া: netd → dev->poll → pbuf → netif->input (ethernet_input)।
 * DHCP-তে ঠিকানা পেলে DNS সার্ভার /etc/resolv.conf-এ লেখা হয় (rozlibc-র resolver পড়ে)। */

#include <stdint.h>
#include <stdarg.h>
#include <stddef.h>
#include <rozos/net.h>
#include <rozos/virtio.h>
#include <rozos/sched.h>
#include <rozos/timer.h>
#include <rozos/vfs.h>
#include <rozos/heap.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <arch/x86_64/cpu.h>
#include <rozos/random.h>
#include <rozos/pci.h>
#include <arch/x86_64/idt.h>
#include <arch/x86_64/apic.h>

#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/etharp.h"
#include "lwip/dhcp.h"
#include "lwip/prot/dhcp.h"
#include "lwip/dns.h"
#include "lwip/timeouts.h"
#include "lwip/pbuf.h"
#include "netif/ethernet.h"
#include "lwip/ethip6.h"                 /* ধাপ ৩৭থ: IPv6 */
#include "lwip/nd6.h"
#include "lwip/priv/nd6_priv.h"
#include "rozos_dhcp6.h"                 /* ধাপ ৩৮ভ: DHCPv6 client (dhcp6c.c) */
#include <rozos/firewall.h>              /* ধাপ ৩৯ঠ */

#define NET_MAX_DEVICES 6                  /* ধাপ ৪১ষ: ৪ → ৬ (তারের ১-৩টা + wlan0, bnep0, usb0) */

struct nic {
    struct net_device *dev;
    struct netif netif;
    int dhcp;
    int announced;                         /* ঠিকানা পাওয়ার বার্তা দেখানো হয়েছে */
    uint64_t dhcp_check_ms;                /* ধাপ ২২ঙ */
    /* ধাপ ২০ঙ: ইন্টারাপ্ট সত্যি আসছে কিনা পাহারা (না এলে poll-এ ফেরা) */
    uint64_t chk_ms, chk_frames, chk_irqs, frames;
    uint8_t v6_told[LWIP_IPV6_NUM_ADDRESSES];   /* ধাপ ৩৭থ: কোন IPv6 ঠিকানার বার্তা দেখানো হয়েছে (তখনকার state) */
    ip_addr_t dns[2];                      /* ধাপ ৪১ষ: এই কার্ডের নিজের DNS (DHCP বা হাতে); dns_set = জানা */
    int dns_set;
};

static struct nic nics[NET_MAX_DEVICES];
static int nic_count;
static int lwip_ready;

/* ---------- ধাপ ৩৪ঙ-৫: net_lock ----------
 * আগে lwIP-কে রক্ষা করত BKL (সব syscall + netd)। এখন নিজের kmutex: অপেক্ষমাণ ঘুমায় (BKL-ও ছাড়ে),
 * তাই netd (BKL ধরে) আর BKL-ছাড়া socket syscall-এর মধ্যে আটকে যাওয়া নেই।
 * ক্রম: BKL → vfs_lock → net_lock। net_lock ধরে vfs-এ ঢোকা নিষেধ (resolv.conf লেখা তাই lock-এর বাইরে)। */
static struct kmutex net_lock = KMUTEX_INIT("net");

void net_lock_enter(void) { kmutex_lock(&net_lock); }
int net_lock_try(void) { return kmutex_trylock(&net_lock); }   /* ধাপ ৩৬ট: poll-এর জন্য — অপেক্ষা নয় */
void net_lock_exit(void)  { kmutex_unlock(&net_lock); }

unsigned net_unlock_all(void)
{
    int w = net_lock.waiting > 0;
    unsigned d = kmutex_release_all(&net_lock);
    if (d && w) sched_event_key(EVK_NET);        /* অপেক্ষমাণকে kmutex_release_all নিজেই জাগায়; netd-কেও (৪১খ: আগে সবাইকে) */
    return d;
}

void net_relock(unsigned depth)
{
    kmutex_relock(&net_lock, depth);
}

/* kmon/বুটের তথ্য: ঘুমানো না গেলে (শিডিউলারের আগে, প্যানিক) শুধু চেষ্টা — না পেলে lock ছাড়াই পড়া */
static int info_lock(void)
{
    if (sched_can_sleep()) {
        kmutex_lock(&net_lock);
        return 1;
    }
    return kmutex_trylock(&net_lock);
}
static uint8_t rx_frame[NET_FRAME_MAX + 64];
static uint32_t rand_state = 0x2545F491;

/* ---------- lwIP-এর প্রয়োজনীয় প্ল্যাটফর্ম ফাংশন ---------- */

uint32_t sys_now(void)
{
    return (uint32_t)timer_uptime_ms();
}

uint32_t rozos_net_rand(void)
{
    /* xorshift, বুটের TSC দিয়ে মেশানো */
    rand_state ^= (uint32_t)cpu_rdtsc();
    rand_state ^= rand_state << 13;
    rand_state ^= rand_state >> 17;
    rand_state ^= rand_state << 5;
    return rand_state;
}

/* ---------- ধাপ ২২ঘ: ফ্রেম লগ (kmon `netlog`) ----------
 * শেষ ৩২টা আসা/যাওয়া ফ্রেমের সারাংশ: ধরন, MAC, IP, পোর্ট, DHCP বার্তার ধরন।
 * আসল PC-তে DHCP-র উত্তর আসছে কিনা দেখার জন্য। */
#define FLOG_N 32
struct flog {
    uint32_t ms;
    uint16_t len, type;                    /* type = ethertype */
    uint8_t dir;                           /* 'R' / 'T' */
    uint8_t proto, dhcp;                   /* IP প্রোটোকল; DHCP বার্তা (option 53) */
    uint8_t dst[6], src[6];
    uint8_t ip_src[4], ip_dst[4];
    uint16_t sport, dport;
};
static struct flog flog[FLOG_N];
static unsigned flog_pos, flog_total;
/* ধাপ ২২ঙ: DHCP-র ফ্রেম আলাদা (ব্যস্ত নেটওয়ার্কে অন্য ফ্রেমের ভিড়ে হারিয়ে যায়) আর
 * DHCP-র ঘটনার ইতিহাস (কখন চালু/বন্ধ, লিংক ওঠা-নামা, ঠিকানা পাওয়া) */
#define DLOG_N 16
#define EVT_N  16
static struct flog dlog[DLOG_N];
static unsigned dlog_pos, dlog_total;
static struct { uint32_t ms; char text[56]; } evt[EVT_N];
static unsigned evt_total;

static void net_event(const char *fmt, ...)
{
    va_list ap;
    unsigned i = evt_total++ % EVT_N;
    evt[i].ms = (uint32_t)timer_uptime_ms();
    va_start(ap, fmt);
    kvsnprintf(evt[i].text, sizeof(evt[i].text), fmt, ap);
    va_end(ap);
}
extern unsigned long rozos_dhcp_stat[8];  /* lwip/core/ipv4/dhcp.c */

/* ধাপ ৩৮ভ: dhcp6c.c-ও ঘটনা লেখে (net_event static) */
void net_log_event(const char *fmt, ...)
{
    va_list ap;
    unsigned i = evt_total++ % EVT_N;
    evt[i].ms = (uint32_t)timer_uptime_ms();
    va_start(ap, fmt);
    kvsnprintf(evt[i].text, sizeof(evt[i].text), fmt, ap);
    va_end(ap);
}

static void flog_add(char dir, const uint8_t *f, size_t len)
{
    struct flog *e = &flog[flog_pos++ % FLOG_N];
    memset(e, 0, sizeof(*e));
    flog_total++;
    e->ms = (uint32_t)timer_uptime_ms();
    e->dir = (uint8_t)dir;
    e->len = (uint16_t)len;
    if (len < 14) return;
    memcpy(e->dst, f, 6);
    memcpy(e->src, f + 6, 6);
    e->type = (uint16_t)(f[12] << 8 | f[13]);
    if (e->type == 0x0806 && len >= 42) {                 /* ARP: প্রেরক আর খোঁজা IP */
        memcpy(e->ip_src, f + 28, 4);
        memcpy(e->ip_dst, f + 38, 4);
        e->proto = (uint8_t)f[21];                        /* 1 = request, 2 = reply */
    } else if (e->type == 0x0800 && len >= 34) {
        const uint8_t *ip = f + 14;
        size_t hl = (size_t)(ip[0] & 15) * 4;
        e->proto = ip[9];
        memcpy(e->ip_src, ip + 12, 4);
        memcpy(e->ip_dst, ip + 16, 4);
        if ((e->proto == 17 || e->proto == 6) && len >= 14 + hl + 4) {
            const uint8_t *u = ip + hl;
            e->sport = (uint16_t)(u[0] << 8 | u[1]);
            e->dport = (uint16_t)(u[2] << 8 | u[3]);
            /* DHCP: UDP 67/68, options 236+4 বাইট পরে (magic cookie) */
            if (e->proto == 17 && (e->sport == 67 || e->sport == 68)) {
                size_t o = 14 + hl + 8 + 240;
                while (o + 2 < len && f[o] != 255) {
                    if (f[o] == 0) { o++; continue; }
                    if (f[o] == 53) { e->dhcp = f[o + 2]; break; }
                    o += 2u + f[o + 1];
                }
                dlog[dlog_pos++ % DLOG_N] = *e;          /* ধাপ ২২ঙ */
                dlog_total++;
            }
        }
    }
}

static void ip_str(char *b, const uint8_t *ip)
{
    ksnprintf(b, 16, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
}

static void flog_print(const struct flog *e)
{
    static const char *const dname[] = { "?", "DISCOVER", "OFFER", "REQUEST", "DECLINE", "ACK", "NAK",
                                         "RELEASE", "INFORM" };
    {
        char a[16], b[16];
        ip_str(a, e->ip_src);
        ip_str(b, e->ip_dst);
        kprintf("  %6u.%03u %c %4u  %02x:%02x:%02x>%02x:%02x:%02x ", e->ms / 1000, e->ms % 1000, e->dir, e->len,
                e->src[3], e->src[4], e->src[5], e->dst[3], e->dst[4], e->dst[5]);
        if (e->type == 0x0806) {
            kprintf("ARP %s %s -> %s\n", e->proto == 1 ? "who-has" : "reply", a, b);
        } else if (e->type == 0x0800) {
            kprintf("IP %s -> %s ", a, b);
            if (e->proto == 17) kprintf("UDP %u->%u", e->sport, e->dport);
            else if (e->proto == 6) kprintf("TCP %u->%u", e->sport, e->dport);
            else if (e->proto == 1) kprintf("ICMP");
            else kprintf("proto %u", e->proto);
            if (e->dhcp) kprintf("  DHCP %s", e->dhcp <= 8 ? dname[e->dhcp] : "?");
            kprintf("\n");
        } else {
            kprintf("type %04x\n", e->type);
        }
    }
}

/* only_dhcp = 1: শুধু ঘটনা, DHCP ফ্রেম আর গণনা (kmon `netlog dhcp`) */
void net_log_dump(int only_dhcp)
{
    unsigned i, n;
    int k;
    int locked = info_lock();                    /* ধাপ ৩৪ঙ-৫ */
    n = evt_total < EVT_N ? evt_total : EVT_N;
    kprintf("  events (since boot, oldest first):\n");
    for (i = evt_total - n; i < evt_total; i++)
        kprintf("  %6u.%03u  %s\n", evt[i % EVT_N].ms / 1000, evt[i % EVT_N].ms % 1000, evt[i % EVT_N].text);
    n = dlog_total < DLOG_N ? dlog_total : DLOG_N;
    kprintf("  DHCP frames: %u (last %u below)\n", dlog_total, n);
    for (i = dlog_total - n; i < dlog_total; i++) flog_print(&dlog[i % DLOG_N]);
    if (!only_dhcp) {
        n = flog_total < FLOG_N ? flog_total : FLOG_N;
        kprintf("  all frames: %u (last %u below, oldest first)\n", flog_total, n);
        for (i = flog_total - n; i < flog_total; i++) flog_print(&flog[i % FLOG_N]);
    }
    kprintf("  DHCP replies: got %lu, short %lu, other MAC %lu, old xid %lu, bad options %lu,\n"
            "                offer taken %lu, ack->address %lu, nak/unexpected %lu\n",
            rozos_dhcp_stat[0], rozos_dhcp_stat[1], rozos_dhcp_stat[2], rozos_dhcp_stat[3],
            rozos_dhcp_stat[4], rozos_dhcp_stat[5], rozos_dhcp_stat[6], rozos_dhcp_stat[7]);
    for (k = 0; k < nic_count; k++) {
        struct dhcp *d = netif_dhcp_data(&nics[k].netif);
        kprintf("  %s: DHCP state %d, tries %d%s\n", nics[k].dev->name, d ? d->state : -1, d ? d->tries : 0,
                d ? " (6 selecting, 1 requesting, 10 bound, 12 backing off)" : " (DHCP off)");
    }
    if (locked) kmutex_unlock(&net_lock);
}

/* ---------- netif ---------- */

static err_t netif_output(struct netif *netif, struct pbuf *p)
{
    struct nic *n = (struct nic *)netif->state;
    static uint8_t frame[NET_FRAME_MAX];
    uint16_t len;

    if (p->tot_len > sizeof(frame)) {
        return ERR_BUF;
    }
    len = pbuf_copy_partial(p, frame, p->tot_len, 0);
    flog_add('T', frame, len);                   /* ধাপ ২২ঘ */
    if (n->dev->transmit(n->dev, frame, len) < 0) {
        return ERR_IF;
    }
    return ERR_OK;
}

static err_t nic_netif_init(struct netif *netif)
{
    struct nic *n = (struct nic *)netif->state;
    netif->name[0] = 'e';
    netif->name[1] = 'n';
    netif->output = etharp_output;
    netif->linkoutput = netif_output;
    netif->mtu = NET_MTU;
    netif->hwaddr_len = 6;
    memcpy(netif->hwaddr, n->dev->mac, 6);
    netif->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
    netif->output_ip6 = ethip6_output;           /* ধাপ ৩৭থ: IPv6 — ND দিয়ে MAC খুঁজে পাঠানো */
    netif->flags |= NETIF_FLAG_MLD6;             /* multicast group-এ যোগ দেওয়ার MLD বার্তা */
    return ERR_OK;
}

int net_register_device(struct net_device *dev)
{
    if (nic_count >= NET_MAX_DEVICES) {
        return -ENOSPC;
    }
    memset(dev->name, 0, sizeof(dev->name));
    dev->name[0] = 'e';
    dev->name[1] = 't';
    dev->name[2] = 'h';
    dev->name[3] = (char)('0' + nic_count);
    nics[nic_count++].dev = dev;
    return 0;
}

/* ---------- DNS → /etc/resolv.conf ---------- */

/* ধাপ ৩৪ঙ-৫: দুই ভাগে — লেখা তৈরি net_lock-এর ভেতরে (lwIP পড়া), ফাইলে লেখা lock-এর বাইরে
 * (vfs_lock → net_lock ক্রম ভাঙা যাবে না)। শুধু netd ডাকে, তাই বাফারের আলাদা lock লাগে না। */
/* ধাপ ৩৭থ: সব DNS ঘর — আগে IPv4-এর (০, ১: DHCP বা হাতে), তারপর রাউটারের RA-র IPv6 (২)। বাফার ৬৪ → ২৫৬।
 * আগে শুধু ঘর ০ লেখা হত: resolv_len = ksnprintf(resolv_buf, ..., "nameserver %s\n", ipaddr_ntoa(dns_getserver(0))) */
static char resolv_buf[256];
static int resolv_len;
static ip_addr_t resolv_last[DNS_MAX_SERVERS];   /* শেষ যা লেখা হয়েছে (বদলালে আবার লেখা) */

static void write_resolv_conf(void)
{
    int i, n = 0, any = 0;
    char line[64];

    for (i = 0; i < DNS_MAX_SERVERS; i++) {
        const ip_addr_t *d = dns_getserver((u8_t)i);
        if (d) resolv_last[i] = *d;
        if (!d || ip_addr_isany(d)) continue;
        if (!ipaddr_ntoa_r(d, line, sizeof(line))) continue;
        {                                        /* IPv6: lwIP-এর বড় হাতের hex → ছোট হাতের */
            char *c;
            for (c = line; *c; c++) if (*c >= 'A' && *c <= 'F') *c = (char)(*c - 'A' + 'a');
        }
        n += ksnprintf(resolv_buf + n, sizeof(resolv_buf) - (size_t)n, "nameserver %s\n", line);
        if (n >= (int)sizeof(resolv_buf)) n = (int)sizeof(resolv_buf) - 1;
        any = 1;
    }
    if (!any) {
        return;
    }
    resolv_len = n;
}

/* ধাপ ৩৭থ: DNS ঘর বদলেছে কি (RA-র RDNSS আসে ঠিকানা পাওয়ার পরে, আলাদা সময়ে) */
static int dns_changed(void)
{
    int i;
    for (i = 0; i < DNS_MAX_SERVERS; i++) {
        const ip_addr_t *d = dns_getserver((u8_t)i);
        if (d && !ip_addr_eq(d, &resolv_last[i])) return 1;
    }
    return 0;
}

static void flush_resolv_conf(void)
{
    int fd, n = resolv_len;
    if (n <= 0) return;
    resolv_len = 0;
    fd = vfs_open("/etc/resolv.conf", O_WRONLY | O_CREAT | O_TRUNC);
    if (fd >= 0) {
        vfs_write(fd, resolv_buf, (size_t)n);
        vfs_close(fd);
    }
}

static void announce(struct nic *n)
{
    char ip[16], gw[16];
    struct netif *nf = &n->netif;
    strncpy(ip, ipaddr_ntoa(&nf->ip_addr), sizeof(ip) - 1);
    ip[15] = '\0';
    strncpy(gw, ipaddr_ntoa(&nf->gw), sizeof(gw) - 1);
    gw[15] = '\0';
    {
        uint32_t m = lwip_ntohl(ip_2_ip4(&nf->netmask)->addr);
        unsigned bits = 0;
        while (m & 0x80000000u) {
            bits++;
            m <<= 1;
        }
        kprintf("[net] %s: %s/%u via %s (%s)\n", n->dev->name, ip, bits, gw,
                n->dhcp ? "DHCP" : "static");
        net_event("%s: address %s (%s)", n->dev->name, ip, n->dhcp ? "DHCP" : "by hand");
    }
    write_resolv_conf();
}

/* ---------- ধাপ ২০ঙ: NIC ইন্টারাপ্ট (MSI) ----------
 * আগে netd প্রতি ১ ms জেগে কার্ড দেখত (অলস অবস্থায়ও সেকেন্ডে ~২০০০ থ্রেড-বদল)। এখন কার্ড ফ্রেম পেলে
 * MSI → net_isr → sched_event() → netd জাগে। netd ঘুমায় sched_wait_event দিয়ে (সংকেত হারায় না),
 * lwIP-এর পরের টাইমার পর্যন্ত (সর্বোচ্চ NET_IDLE_MS)। cmdline `netpoll` = আগের ১ ms poll।
 * ইন্টারাপ্ট না এলে (ফ্রেম আসছে অথচ গণনা বাড়ছে না) সেই কার্ড নিজেই poll-এ ফেরে। */
#define NET_MSI_VECTOR 0x40                /* 0x40 + কার্ডের নম্বর */
#define NET_IDLE_MS    50

int kernel_cmdline_has(const char *word);   /* main.c */

static void net_isr(struct interrupt_frame *f)
{
    int i = (int)f->vector - NET_MSI_VECTOR;
    if (i >= 0 && i < nic_count && nics[i].dev->irq_vector) {
        struct net_device *d = nics[i].dev;
        d->irqs++;
        if (d->irq_ack) d->irq_ack(d);
    }
    lapic_eoi();
    sched_event_key(EVK_NET);                    /* ধাপ ৪১খ: শুধু netd — socket-এর অপেক্ষমাণকে সে জাগায় */
}

uint64_t net_irq_total(void)
{
    uint64_t s = 0;
    int i;
    for (i = 0; i < nic_count; i++) if (nics[i].dev->pci) s += nics[i].dev->irqs;   /* ৩৬খ: wlan0-র নকল গণনা বাদ */
    return s;
}

static void net_setup_irqs(void)
{
    int i;
    if (kernel_cmdline_has("netpoll")) {
        net_event("interrupts off (netpoll): cards are polled every 1 ms");
        return;
    }
    for (i = 0; i < nic_count && i < 8; i++) {
        struct net_device *d = nics[i].dev;
        uint8_t vec = (uint8_t)(NET_MSI_VECTOR + i);
        if (!d->pci || !d->irq_enable || !d->irq_ack) continue;
        idt_register_handler(vec, net_isr);
        d->irq_vector = vec;                       /* ISR-এর আগে, যাতে প্রথম ইন্টারাপ্টও গোনা হয় */
        {
            int kind = pci_enable_msi_any(d->pci, vec, lapic_id());   /* ধাপ ২০ঙ-২: MSI-X-ও */
            if (kind < 0) {
                d->irq_vector = 0;
                net_event("%s: no MSI - polled every 1 ms", d->name);
                continue;
            }
            d->irq_enable(d, 1);
            nics[i].chk_ms = timer_uptime_ms();
            net_event("%s: interrupts on (%s vector 0x%x)", d->name, kind == 2 ? "MSI-X" : "MSI", vec);
        }
    }
}

/* ইন্টারাপ্ট-মোডে ৩ সেকেন্ডে ≥২০টা ফ্রেম এল অথচ একটাও ইন্টারাপ্ট নয় → poll-এ ফেরা */
static void net_check_irqs(struct nic *n)
{
    struct net_device *d = n->dev;
    uint64_t now = timer_uptime_ms();
    if (!d->irq_vector || !d->pci || now - n->chk_ms < 3000) return;   /* ৩৬খ: wlan0 (PCI নয়) — পাহারা লাগে না */
    if (n->frames - n->chk_frames >= 20 && d->irqs == n->chk_irqs) {
        sched_bkl_enter();                       /* ৩৪ঙ-৫: netd BKL ছাড়া চলে — PCI config-এর পথ BKL-এ */
        d->irq_enable(d, 0);
        pci_disable_msi(d->pci);
        d->irq_vector = 0;
        sched_bkl_exit();
        kprintf("[WARN] net: %s sends no interrupts - polling it every 1 ms\n", d->name);
        net_event("%s: no interrupts seen - back to polling", d->name);
    }
    n->chk_ms = now;
    n->chk_frames = n->frames;
    n->chk_irqs = d->irqs;
}

/* ---------- netd ---------- */

/* ধাপ ৩৬ঘ: LAN আর WiFi দুটো থাকলে কোনটা দিয়ে বাইরে যাবে (default route) — লিংক আর ঠিকানা আছে এমন
 * তারের কার্ড আগে, না থাকলে WiFi; কোনোটাই তৈরি না হলে যেমন ছিল তেমন। (একই subnet-এর ঠিকানা lwIP নিজেই
 * সেই কার্ড দিয়ে পাঠায়।) */
/* ধাপ ৩৭ধ: Bluetooth PAN (bnep0)-ও WiFi-র মতো ধরা — তারের কার্ড থাকলে সেটাই আগে (ডিফল্ট রাস্তা) */
static int nic_is_wifi(struct nic *n)
{
    return n->dev->driver && (!strcmp(n->dev->driver, "wifi") || !strcmp(n->dev->driver, "bt-pan"));
}

/* ধাপ ৪১ষ: তারের LAN (০) আগে, তারপর USB-তে ফোন (১), তারপর WiFi আর Bluetooth (২) */
static int nic_rank(struct nic *n)
{
    if (nic_is_wifi(n)) return 2;
    return n->dev->driver && !strcmp(n->dev->driver, "usb-net") ? 1 : 0;
}

/* ধাপ ৪১ষ: lwIP-এর DNS-এর ঘর সব কার্ডের একটাই — শেষে যে DHCP উত্তর দেয় তারটা থাকে। LAN-এর সাথে ফোন লাগালে
 * DNS ফোনের হয়ে যেত, আর ফোন খুললে LAN থাকতেও নাম খোঁজা বন্ধ। তাই কোন কার্ডের উত্তরে কী এল মনে রাখা (netd,
 * ফ্রেম দেওয়ার আগে-পরে মিলিয়ে), আর যে কার্ড দিয়ে বাইরে যাওয়া তার DNS বসানো। শুধু IPv4-এর দুই ঘর। */
static void nic_note_dns(struct nic *n, const ip_addr_t *b0, const ip_addr_t *b1)
{
    const ip_addr_t *a0 = dns_getserver(0), *a1 = dns_getserver(1);
    if (ip_addr_eq(a0, b0) && ip_addr_eq(a1, b1)) return;
    n->dns[0] = *a0;
    if (ip_addr_eq(a1, b1)) ip_addr_set_any(0, &n->dns[1]);   /* এই উত্তরে একটাই ছিল — অন্যেরটা নিজের নয় */
    else n->dns[1] = *a1;
    n->dns_set = 1;
}

static void nic_use_dns(struct nic *n)
{
    int k;
    if (!n->dns_set) return;
    for (k = 0; k < 2; k++)
        if (!ip_addr_eq(dns_getserver((u8_t)k), &n->dns[k])) dns_setserver((u8_t)k, &n->dns[k]);
}

static void pick_default_route(void)
{
    int i, best = -1;
    for (i = 0; i < nic_count; i++) {
        struct nic *n = &nics[i];
        if (!n->dev->link_up || ip4_addr_isany_val(*netif_ip4_addr(&n->netif))) continue;
        if (best < 0 || nic_rank(n) < nic_rank(&nics[best])) best = i;   /* ৪১ষ: আগে শুধু WiFi কি না */
    }
    if (best >= 0 && netif_default != &nics[best].netif) {
        netif_set_default(&nics[best].netif);
        net_event("default route now %s (%s)", nics[best].dev->name, nic_is_wifi(&nics[best]) ? "WiFi" :
                  nic_rank(&nics[best]) == 1 ? "USB, the phone" : "wired LAN first");
    }
    if (best >= 0) nic_use_dns(&nics[best]);     /* ধাপ ৪১ষ */
}

/* ---------- ধাপ ৩৭থ: IPv6 ----------
 * প্রতিটা কার্ডে link-local (fe80::, MAC থেকে) আর রাউটারের RA এলে SLAAC ঠিকানা (prefix + MAC থেকে)।
 * DAD (একই ঠিকানা আর কারও আছে কি) lwIP নিজে করে; ঠিকানা "preferred" হলে একবার বার্তা। */
static void net6_new_mac(struct nic *n)
{
    int i;
    for (i = 0; i < LWIP_IPV6_NUM_ADDRESSES; i++) {
        netif_ip6_addr_set_state(&n->netif, (s8_t)i, IP6_ADDR_INVALID);
        n->v6_told[i] = 0;
    }
    dhcp6c_reset(&n->netif);                     /* ধাপ ৩৮ভ: পুরোনো DHCPv6 lease বাদ */
    netif_create_ip6_linklocal_address(&n->netif, 1);
}

static void announce6(struct nic *n)
{
    int i;
    for (i = 0; i < LWIP_IPV6_NUM_ADDRESSES; i++) {
        u8_t st = netif_ip6_addr_state(&n->netif, i);
        int ok = ip6_addr_ispreferred(st);
        char a[48];
        if (ok == (n->v6_told[i] != 0)) continue;
        n->v6_told[i] = (uint8_t)ok;
        if (!ok) continue;
        if (!ip6addr_ntoa_r(netif_ip6_addr(&n->netif, i), a, sizeof(a))) continue;
        {                                        /* lwIP বড় হাতের hex লেখে — প্রচলিত রূপ ছোট হাতের (RFC 5952) */
            char *c;
            for (c = a; *c; c++) if (*c >= 'A' && *c <= 'F') *c = (char)(*c - 'A' + 'a');
        }
        if (ip6_addr_islinklocal(netif_ip6_addr(&n->netif, i))) {
            net_event("%s: IPv6 link-local %s", n->dev->name, a);
        } else if (dhcp6c_is_lease(&n->netif, i)) {
            /* ধাপ ৩৮ভ: DHCPv6-এর ঠিকানা — বার্তা dhcp6c.c দেয় */
        } else {
            kprintf("[net] %s: IPv6 %s (SLAAC)\n", n->dev->name, a);
            net_event("%s: IPv6 address %s (from the router)", n->dev->name, a);
        }
    }
}

static int netd(void *arg)
{
    int i;
    (void)arg;
    /* ধাপ ৩৪ঙ-৫: কার্নেল থ্রেড BKL নিয়ে শুরু হয় — netd তা ছেড়ে দেয়। lwIP এখন net_lock-এ; BKL ধরে থাকলে
     * ঘটনা ঘন ঘন এলে (sched_wait_event সাথে সাথে ফেরে) netd ঘুমাত না, BKL-ও ছাড়ত না — বাকি সব কোর
     * BKL-এর অপেক্ষায় আটকে থাকত (QEMU-তে ৮ কোরে দেখা গেছে) */
    sched_bkl_exit();
    for (;;) {
        int all_irq;
        u32_t sleep_ms = 1;
        struct ev_set keys = EV_SET_INIT;
        uint64_t seen;   /* ধাপ ৪১খ: কার্ড দেখার আগে */
        ev_set_add(&keys, EVK_NET);
        ev_set_add(&keys, EVK_ANY);
        seen = sched_event_seen(&keys);
        net_lock_enter();                        /* ধাপ ৩৪ঙ-৫: lwIP ছোঁয়ার পুরো অংশ */
        for (i = 0; i < nic_count; i++) {
            struct nic *n = &nics[i];
            size_t len;
            int link = n->dev->link_status ? n->dev->link_status(n->dev) : 1;

            if (memcmp(n->netif.hwaddr, n->dev->mac, 6)) {    /* ধাপ ৩৬খ: wlan0-র MAC আসে যুক্ত হওয়ার সময় */
                memcpy(n->netif.hwaddr, n->dev->mac, 6);
                net6_new_mac(n);                 /* ধাপ ৩৭থ: IPv6 ঠিকানা MAC থেকে — নতুন করে */
                net_event("%s: MAC %02x:%02x:%02x:%02x:%02x:%02x", n->dev->name, n->dev->mac[0], n->dev->mac[1],
                          n->dev->mac[2], n->dev->mac[3], n->dev->mac[4], n->dev->mac[5]);
            }
            if (link != n->dev->link_up) {
                n->dev->link_up = link;
                net_event("%s: link %s", n->dev->name, link ? "up" : "down");   /* ধাপ ২২ঙ */
                if (!link && nic_rank(n)) n->announced = 0;   /* ৩৬খ: অন্য নেটওয়ার্কে নতুন ঠিকানা জানানো */
                if (link) netif_set_link_up(&n->netif);
                else netif_set_link_down(&n->netif);
                if (!link) dhcp6c_reset(&n->netif);  /* ধাপ ৩৮ভ: অন্য নেটওয়ার্কে পুরোনো lease চলে না — পরের RA আবার */
            }
            /* ধাপ ২২ঙ: DHCP চাওয়া হয়েছে অথচ বন্ধ (হাতে ঠিকানা নয়) — প্রতি ৫ সেকেন্ডে দেখে আবার চালু */
            if (n->dhcp && link && timer_uptime_ms() - n->dhcp_check_ms >= 5000) {
                struct dhcp *dd = netif_dhcp_data(&n->netif);
                n->dhcp_check_ms = timer_uptime_ms();
                if (!dd || dd->state == DHCP_STATE_OFF) {
                    net_event("%s: DHCP was off - started again", n->dev->name);
                    dhcp_start(&n->netif);
                }
            }
            /* এক ঘুরে সর্বোচ্চ 64টা ফ্রেম, যাতে টাইমারও সময় পায় */
            {
                int budget = 64;
                while (budget-- > 0 && (len = n->dev->poll(n->dev, rx_frame, sizeof(rx_frame))) > 0) {
                    struct pbuf *p = pbuf_alloc(PBUF_RAW, (u16_t)len, PBUF_POOL);
                    flog_add('R', rx_frame, len);    /* ধাপ ২২ঘ */
                    random_add_entropy(cpu_rdtsc() ^ ((uint64_t)len << 48));
                    if (!p) {
                        n->dev->rx_dropped++;
                        continue;
                    }
                    /* ধাপ ৩৭থ: নিজের পাঠানো IPv6 ফ্রেম ফিরে এলে (কিছু hub/switch, QEMU-র multicast নেটওয়ার্ক) বাদ —
                     * নইলে DAD নিজের প্রশ্ন শুনে ভাবে ঠিকানাটা অন্য কারও ("duplicate")। IPv4 আগের মতোই। */
                    if (len >= 14 && rx_frame[12] == 0x86 && rx_frame[13] == 0xDD &&
                        !memcmp(rx_frame + 6, n->netif.hwaddr, 6)) {
                        pbuf_free(p);
                        continue;
                    }
                    pbuf_take(p, rx_frame, (u16_t)len);
                    n->frames++;                 /* ধাপ ২০ঙ */
                    {
                        ip_addr_t b0 = *dns_getserver(0), b1 = *dns_getserver(1);   /* ৪১ষ */
                        if (n->netif.input(p, &n->netif) != ERR_OK) {
                            pbuf_free(p);
                        }
                        nic_note_dns(n, &b0, &b1);
                    }
                }
            }
            if (!n->announced && !ip4_addr_isany_val(*netif_ip4_addr(&n->netif)) &&
                (nic_rank(n) != 1 || n->dev->link_up)) {     /* ৪১ষ: খোলা ফোনের পুরোনো ঠিকানা আবার জানানো নয় */
                n->announced = 1;
                announce(n);
            }
            announce6(n);                        /* ধাপ ৩৭থ */
        }
        dhcp6c_tick();                           /* ধাপ ৩৮ভ: DHCPv6 পাঠানো/মেয়াদ */
        if (dns_changed()) write_resolv_conf(); /* ধাপ ৩৭থ: RA-র DNS বা DHCP-র নতুন DNS */
        pick_default_route();                    /* ধাপ ৩৬ঘ */
        netif_poll_all();                        /* loopback-এর জমা প্যাকেট */
        sys_check_timeouts();
        /* ধাপ ২০ঙ: সব কার্ড ইন্টারাপ্ট-মোডে থাকলে ঘটনা পর্যন্ত ঘুম (ফ্রেম, কারও syscall — যেমন send —
         * বা lwIP-এর পরের টাইমার); না হলে আগের মতো ১ ms */
        sleep_ms = sys_timeouts_sleeptime();
        net_lock_exit();                         /* ৩৪ঙ-৫: ঘুমের আগে ছাড়া */
        flush_resolv_conf();
        all_irq = nic_count > 0;
        for (i = 0; i < nic_count; i++) {
            net_check_irqs(&nics[i]);            /* ৩৪ঙ-৫: lock-এর বাইরে (দরকারে BKL নেয়) */
            if (!nics[i].dev->irq_vector) all_irq = 0;
        }
        if (all_irq) {
            if (sleep_ms > NET_IDLE_MS) sleep_ms = NET_IDLE_MS;
            if (sleep_ms < 1) sleep_ms = 1;
        }
        if (all_irq) {
            sched_wait_event_key(&keys, seen, sleep_ms);
        } else {
            sched_sleep_ms(1);
        }
    }
    return 0;
}

int net_init(void)
{
    int i, cards;

    fw_init();                               /* ধাপ ৩৯ঠ: ফায়ারওয়াল — কার্ড আসার আগেই নিয়ম তৈরি */
    cards = e1000_init();
    cards += rtl8168_init();                 /* ধাপ ২২ */
    cards += virtio_net_init();              /* ধাপ ৪২ট */
    cards += igb_init();                     /* ধাপ ৪২ঠ: শেষে — আগের কার্ডগুলোর eth নম্বর বদলায় না */
    wltap_init();                            /* ধাপ ৩৬খ: wlan0 সবসময় (ডোঙ্গল পরে লাগালেও) — তারের কার্ডের পরে */
    bnep_tap_init();                         /* ধাপ ৩৭ধ: bnep0 (Bluetooth PAN — ফোনের ইন্টারনেট) */
    usbtap_init(usb_net_kick);               /* ধাপ ৪১ষ: usb0 (USB তারে ফোনের ইন্টারনেট) */
    if (nic_count == 0) {
        return 0;
    }
    lwip_init();
    lwip_ready = 1;
    for (i = 0; i < nic_count; i++) {
        struct nic *n = &nics[i];
        netif_add(&n->netif, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4, n, nic_netif_init,
                  ethernet_input);
        netif_set_hostname(&n->netif, "rozos");
        netif_create_ip6_linklocal_address(&n->netif, 1);   /* ধাপ ৩৭থ: fe80:: (MAC থেকে) */
        netif_set_ip6_autoconfig_enabled(&n->netif, 1);       /* রাউটারের RA থেকে ঠিকানা (SLAAC) */
        if (i == 0) {
            netif_set_default(&n->netif);
        }
        netif_set_up(&n->netif);
        if (n->dev->link_up) {
            netif_set_link_up(&n->netif);
        }
        n->dhcp = 1;
        net_event("%s: DHCP start at boot (link %s)", n->dev->name, n->dev->link_up ? "up" : "down");
        if (dhcp_start(&n->netif) != ERR_OK) net_event("%s: dhcp_start failed", n->dev->name);
    }
    net_setup_irqs();                            /* ধাপ ২০ঙ */
    if (!kernel_cmdline_has("netpoll")) wltap_mark_evented();   /* ৩৬খ: wlan0 ঘটনা দিয়ে netd জাগায় */
    if (!sched_create_kthread("netd", netd, NULL)) {
        kprintf("[WARN] net: could not start netd\n");
    }
    (void)cards;
    return nic_count;
}

/* ---------- তথ্য ও হাতে কনফিগার ---------- */

struct net_device *net_get_device(int index)
{
    return (index >= 0 && index < nic_count) ? nics[index].dev : NULL;
}

int net_get_info(int index, struct rozos_netinfo *out)
{
    struct nic *n;
    const ip_addr_t *d;
    int locked;

    if (index < 0 || index >= nic_count) {
        return -ENODEV;
    }
    n = &nics[index];
    locked = info_lock();                        /* ধাপ ৩৪ঙ-৫ */
    memset(out, 0, sizeof(*out));
    strncpy(out->name, n->dev->name, sizeof(out->name) - 1);
    strncpy(out->driver, n->dev->driver ? n->dev->driver : "?", sizeof(out->driver) - 1);
    memcpy(out->mac, n->dev->mac, 6);
    out->link_up = (uint8_t)n->dev->link_up;
    out->dhcp = (uint8_t)n->dhcp;
    {                                            /* ধাপ ২২ঘ */
        struct dhcp *dd = netif_dhcp_data(&n->netif);
        out->dhcp_state = dd ? dd->state : 0;
        out->dhcp_tries = dd ? dd->tries : 0;
    }
    out->ip = ip_2_ip4(&n->netif.ip_addr)->addr;
    out->netmask = ip_2_ip4(&n->netif.netmask)->addr;
    out->gateway = ip_2_ip4(&n->netif.gw)->addr;
    out->configured = out->ip != 0;
    d = dns_getserver(0);
    if (n->dns_set) d = &n->dns[0];                        /* ধাপ ৪১ষ: এই কার্ডের নিজের DNS */
    out->dns = d && IP_IS_V4(d) ? ip_2_ip4(d)->addr : 0;   /* ধাপ ৩৭থ: ঘরটা IPv4 হলেই (আগে সোজা ip_2_ip4) */
    out->rx_packets = n->dev->rx_packets;
    out->tx_packets = n->dev->tx_packets;
    out->rx_bytes = n->dev->rx_bytes;
    out->tx_bytes = n->dev->tx_bytes;
    out->rx_dropped = n->dev->rx_dropped;
    out->tx_errors = n->dev->tx_errors;
    if (locked) kmutex_unlock(&net_lock);
    return 0;
}

/* ধাপ ৩৭থ: IPv6 তথ্য (ifconfig, Settings) — ঠিকানা, ডিফল্ট রাউটার, IPv6 DNS */
int net_get_info6(int index, struct rozos_netinfo6 *out)
{
    struct nic *n;
    int locked, i, k = 0;
    const ip_addr_t *d;

    if (index < 0 || index >= nic_count) {
        return -ENODEV;
    }
    n = &nics[index];
    locked = info_lock();
    memset(out, 0, sizeof(*out));
    for (i = 0; i < LWIP_IPV6_NUM_ADDRESSES && k < ROZOS_NET6_ADDRS; i++) {
        u8_t st = netif_ip6_addr_state(&n->netif, i);
        if (ip6_addr_isinvalid(st)) continue;
        memcpy(out->addr[k].a, &netif_ip6_addr(&n->netif, i)->addr[0], 16);
        out->addr[k].origin = dhcp6c_is_lease(&n->netif, i) ? ROZOS_IP6_FROM_DHCP6 : 0;   /* ধাপ ৩৮ভ */
        out->addr[k].state = ip6_addr_ispreferred(st) ? ROZOS_IP6_PREFERRED :
                             ip6_addr_istentative(st) ? ROZOS_IP6_TENTATIVE :
                             ip6_addr_isduplicated(st) ? ROZOS_IP6_DUPLICATED : ROZOS_IP6_DEPRECATED;
#if LWIP_IPV6_ADDRESS_LIFETIMES
        out->addr[k].valid_s = netif_ip6_addr_valid_life(&n->netif, i);
#endif
        k++;
    }
    out->naddr = (uint8_t)k;
    out->dhcp6 = (uint8_t)dhcp6c_state(&n->netif);   /* ধাপ ৩৮ভ */
    for (i = 0; i < LWIP_ND6_NUM_ROUTERS; i++) {
        struct nd6_router_list_entry *r = &default_router_list[i];
        if (r->neighbor_entry && r->neighbor_entry->netif == &n->netif && r->invalidation_timer > 0) {
            memcpy(out->router, &r->neighbor_entry->next_hop_address.addr[0], 16);
            out->has_router = 1;
            break;
        }
    }
    for (i = 0; i < DNS_MAX_SERVERS; i++) {
        d = dns_getserver((u8_t)i);
        if (d && IP_IS_V6(d) && !ip_addr_isany(d)) {
            memcpy(out->dns, &ip_2_ip6(d)->addr[0], 16);
            out->has_dns = 1;
            break;
        }
    }
    if (locked) kmutex_unlock(&net_lock);
    return 0;
}

static int net_configure_l(uint32_t ip, uint32_t netmask, uint32_t gateway, uint32_t dns)
{
    struct nic *n;
    ip4_addr_t a, m, g;

    if (nic_count == 0) {
        return -ENODEV;
    }
    n = &nics[0];
    if (ip == 0) {
        n->dhcp = 1;
        n->announced = 0;
        netif_set_addr(&n->netif, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4);
        net_event("%s: DHCP restarted (ifconfig dhcp)", n->dev->name);
        dhcp_start(&n->netif);
        return 0;
    }
    dhcp_release_and_stop(&n->netif);
    n->dhcp = 0;
    net_event("%s: address set by hand - DHCP off", n->dev->name);
    a.addr = ip;
    m.addr = netmask;
    g.addr = gateway;
    netif_set_addr(&n->netif, &a, &m, &g);
    if (dns) {
        ip_addr_t d;
        ip_addr_set_ip4_u32_val(d, dns);         /* ধাপ ৩৭থ: dual-stack-এ _val রূপ (আগে ip_addr_set_ip4_u32(&d, dns)) */
        dns_setserver(0, &d);
        n->dns[0] = d;                           /* ধাপ ৪১ষ */
        ip_addr_set_any(0, &n->dns[1]);
        n->dns_set = 1;
    }
    n->announced = 0;                            /* netd বার্তা দেখাবে ও resolv.conf লিখবে */
    return 0;
}

int net_configure(uint32_t ip, uint32_t netmask, uint32_t gateway, uint32_t dns)
{
    int r;
    net_lock_enter();                            /* ধাপ ৩৪ঙ-৫ */
    r = net_configure_l(ip, netmask, gateway, dns);
    net_lock_exit();
    return r;
}

/* ধাপ ৩৮ভ: বন্ধ/রিস্টার্টের আগে (sys_reboot) — DHCPv6 ঠিকানা সার্ভারকে ফেরত */
void net_release_leases(void)
{
    if (!lwip_ready) return;
    net_lock_enter();
    dhcp6c_release_all();
    net_lock_exit();
}

int net_ready(void)
{
    return lwip_ready;
}
