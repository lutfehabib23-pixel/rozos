/* rozOS — ifconfig: নেটওয়ার্ক কার্ডের ঠিকানা ও গণনা দেখা/বদলানো (ধাপ ৯)
 *
 *   ifconfig                                  সব কার্ড
 *   ifconfig eth0 <ip> [netmask <m>] [gw <g>] [dns <d>]   হাতে ঠিকানা
 *   ifconfig eth0 dhcp                        আবার DHCP
 * ধাপ ৩৭থ: IPv6 ঠিকানাও দেখায় (inet6 …) — রাউটার থেকে নিজে আসে (SLAAC), হাতে বসানো নেই। */

#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <arpa/inet.h>
#include <rozos.h>

static const char *ip_str(unsigned a)
{
    static char buf[4][16];
    static int k;
    struct in_addr x;
    x.s_addr = a;
    k = (k + 1) % 4;
    inet_ntop(AF_INET, &x, buf[k], sizeof(buf[k]));
    return buf[k];
}

/* ধাপ ৩৭থ: IPv6 সারি — link-local, রাউটারের দেওয়া ঠিকানা, ডিফল্ট রাউটার, IPv6 DNS */
static void show6(int index)
{
    struct rozos_netinfo6 v;
    char a[INET6_ADDRSTRLEN];
    int i;
    static const char *const st[] = { "", " (checking)", "", " (deprecated)", " (DUPLICATE - someone else has it)" };
    if (rozos_netinfo6(index, &v) != 0) return;
    for (i = 0; i < v.naddr && i < ROZOS_NET6_ADDRS; i++) {
        int ll = v.addr[i].a[0] == 0xfe && (v.addr[i].a[1] & 0xc0) == 0x80;
        inet_ntop(AF_INET6, v.addr[i].a, a, sizeof(a));
        /* ধাপ ৩৮ভ: DHCPv6-এর ঠিকানা /128 (আগে সবসময় "prefixlen 64") */
        printf("    inet6 %s  prefixlen %d  scope %s%s%s", a, v.addr[i].origin == ROZOS_IP6_FROM_DHCP6 ? 128 : 64,
               ll ? "link" : "global", v.addr[i].origin == ROZOS_IP6_FROM_DHCP6 ? "  dhcpv6" : "",
               v.addr[i].state < 5 ? st[v.addr[i].state] : "");
        if (!ll && v.addr[i].valid_s) printf("  valid %us", v.addr[i].valid_s);
        printf("\n");
    }
    if (v.dhcp6) {                               /* ধাপ ৩৮ভ: রাউটার DHCPv6 চাইলে তার অবস্থা */
        static const char *const d6[] = { "off", "asking for DNS", "DNS from the server", "looking for a DHCPv6 server",
                                          "asking for an address", "address from the server", "renewing", "rebinding" };
        printf("    dhcpv6 %s\n", v.dhcp6 < 8 ? d6[v.dhcp6] : "?");
    }
    if (v.has_router || v.has_dns) {
        printf("   ");
        if (v.has_router) printf(" gateway6 %s", inet_ntop(AF_INET6, v.router, a, sizeof(a)));
        if (v.has_dns) printf("  dns6 %s", inet_ntop(AF_INET6, v.dns, a, sizeof(a)));
        printf("\n");
    }
}

static void show(const struct rozos_netinfo *n)
{
    printf("%s: %s  link %s  %s\n", n->name, n->driver, n->link_up ? "up" : "down",
           n->dhcp ? "(DHCP)" : "(static)");
    printf("    ether %02x:%02x:%02x:%02x:%02x:%02x\n", n->mac[0], n->mac[1], n->mac[2], n->mac[3],
           n->mac[4], n->mac[5]);
    if (n->configured) {
        printf("    inet %s  netmask %s  gateway %s  dns %s\n", ip_str(n->ip), ip_str(n->netmask),
               ip_str(n->gateway), ip_str(n->dns));
    } else {
        /* ধাপ ২২ঘ: DHCP কোথায় আছে (lwIP-এর অবস্থা) — বেশিক্ষণ আটকে থাকলে kmon → netlog */
        static const char *const st[] = { "off", "requesting the offered address", "starting", "rebooting",
                                           "rebinding", "renewing", "looking for a DHCP server", "informing",
                                           "checking", "permanent", "bound", "releasing", "waiting to retry" };
        if (n->dhcp)
            printf("    no address yet (DHCP: %s, try %u) - `kmon` then `netlog` shows the frames\n",
                   n->dhcp_state < 13 ? st[n->dhcp_state] : "?", (unsigned)n->dhcp_tries);
        else
            printf("    no address yet\n");
    }
    {                                            /* ধাপ ৩৭থ: কার্ডের নম্বর নাম থেকে (eth0 → 0, wlan0 → শেষে) */
        struct rozos_netinfo x;
        int k;
        for (k = 0; rozos_netinfo(k, &x) == 0; k++) {
            if (!strcmp(x.name, n->name)) { show6(k); break; }
        }
    }
    printf("    RX %lu packets, %lu bytes, %lu dropped\n", n->rx_packets, n->rx_bytes, n->rx_dropped);
    printf("    TX %lu packets, %lu bytes, %lu errors\n", n->tx_packets, n->tx_bytes, n->tx_errors);
}

static int parse(const char *s, unsigned *out)
{
    struct in_addr a;
    if (!inet_aton(s, &a)) {
        fprintf(stderr, "ifconfig: bad address '%s'\n", s);
        return -1;
    }
    *out = a.s_addr;
    return 0;
}

int main(int argc, char **argv)
{
    struct rozos_netinfo n;
    int i;

    if (argc <= 2) {
        int shown = 0;
        for (i = 0; rozos_netinfo(i, &n) == 0; i++) {
            if (argc == 2 && strcmp(argv[1], n.name)) continue;
            if (shown++) printf("\n");
            show(&n);
        }
        if (!shown) {
            fprintf(stderr, "ifconfig: no network card%s\n", argc == 2 ? " with that name" : "");
            return 1;
        }
        return 0;
    }
    if (strcmp(argv[1], "eth0")) {
        fprintf(stderr, "ifconfig: only eth0 can be configured\n");
        return 1;
    }
    if (!strcmp(argv[2], "dhcp")) {
        if (rozos_netconfig(0, 0, 0, 0) < 0) { perror("ifconfig"); return 1; }
        printf("eth0: DHCP restarted - check again with `ifconfig` in a moment\n");
        return 0;
    }
    {
        unsigned ip, mask = 0, gw = 0, dns = 0;
        if (parse(argv[2], &ip) < 0) return 1;
        mask = htonl(0xFFFFFF00);
        for (i = 3; i + 1 < argc; i += 2) {
            unsigned *dst = !strcmp(argv[i], "netmask") ? &mask : !strcmp(argv[i], "gw") ? &gw :
                            !strcmp(argv[i], "dns") ? &dns : NULL;
            if (!dst) { fprintf(stderr, "ifconfig: unknown option '%s'\n", argv[i]); return 1; }
            if (parse(argv[i + 1], dst) < 0) return 1;
        }
        if (rozos_netconfig(ip, mask, gw, dns) < 0) { perror("ifconfig"); return 1; }
    }
    return 0;
}
