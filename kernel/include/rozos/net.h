/* rozOS — নেটওয়ার্ক (ধাপ ৯)
 *
 * স্তর:  NIC ড্রাইভার (e1000, ধাপ ২২ থেকে rtl8168) → struct net_device → lwIP (kernel/net/lwip, IPv4 + ধাপ ৩৭থ থেকে IPv6)
 *        → socket স্তর (kernel/net/socket.c) → BSD socket syscall (Linux নম্বর)
 *
 * "netd" কার্নেল-থ্রেড প্রতি মিলিসেকেন্ডে ড্রাইভার poll করে প্যাকেট lwIP-তে দেয় আর
 * lwIP-এর টাইমার চালায়। ইন্টারাপ্ট ব্যবহার হয় না (PCI INTx রাউটিং-এর জন্য ACPI AML
 * লাগত; MSI পরে)। ঠিকানা DHCP দিয়ে; DNS সার্ভার /etc/resolv.conf-এ লেখা হয়। */
#ifndef ROZOS_NET_H
#define ROZOS_NET_H

#include <stdint.h>
#include <stddef.h>

#define NET_MTU      1500
#define NET_FRAME_MAX 1518

struct net_device {
    char name[8];                         /* "eth0" */
    const char *driver;                   /* "e1000" */
    uint8_t mac[6];
    int link_up;
    /* ফ্রেম পাঠানো (CRC ছাড়া); সফল হলে 0 */
    int (*transmit)(struct net_device *dev, const void *frame, size_t len);
    /* একটা পাওয়া ফ্রেম buf-এ কপি; ফেরত দৈর্ঘ্য, না থাকলে 0 */
    size_t (*poll)(struct net_device *dev, void *buf, size_t max);
    int (*link_status)(struct net_device *dev);
    void *priv;
    uint64_t rx_packets, tx_packets, rx_bytes, tx_bytes, rx_dropped, tx_errors;
    /* ধাপ ২২: kmon `nic`-এর জন্য ড্রাইভারের নিজস্ব বিবরণ (না থাকলে NULL) */
    void (*diag)(struct net_device *dev);
    /* ধাপ ২০ঙ: ইন্টারাপ্ট (MSI) — না থাকলে (NULL) netd আগের মতো ১ ms পরপর দেখে */
    struct pci_device *pci;
    void (*irq_enable)(struct net_device *dev, int on);   /* কার্ডের interrupt mask */
    void (*irq_ack)(struct net_device *dev);              /* ISR-এ: কারণ মোছা (দরকার হলে জমিয়ে রাখা) */
    volatile uint64_t irqs;                               /* কতবার ইন্টারাপ্ট এল */
    int irq_vector;                                       /* 0 = poll-মোড */
};
uint64_t net_irq_total(void);             /* ধাপ ২০ঙ: সব কার্ডের ইন্টারাপ্ট (Settings > Performance) */

int  net_register_device(struct net_device *dev);
int  e1000_init(void);                    /* পাওয়া কার্ডের সংখ্যা */
int  rtl8168_init(void);                  /* ধাপ ২২: Realtek RTL8111/8168 */
int  igb_init(void);                      /* ধাপ ৪২ঠ: Intel I210/I350/82576 (igb), I225/I226 (igc) */
int  wltap_init(void);                    /* ধাপ ৩৬খ: wlan0 (WiFi, rozwifid-এর /dev/wlan0) */
int  bnep_tap_init(void);                 /* ধাপ ৩৭ধ: bnep0 (Bluetooth PAN, rozbtd-এর /dev/bnep0) */
void wltap_mark_evented(void);
/* ধাপ ৪১ষ: usb0 (ফোনের USB tethering, CDC ECM) — xhci.c চালায়; kick = lwIP ফ্রেম পাঠাতে চায় */
int  usbtap_init(void (*kick)(void));
int  usbtap_ready(void);
void usbtap_link(const uint8_t *mac);     /* NULL = বিচ্ছিন্ন */
void usbtap_rx(const uint8_t *frame, uint32_t len);
void usbtap_rx_done(void);
uint32_t usbtap_tx(uint8_t *buf, uint32_t max);
void usb_net_kick(void);                  /* xhci.c */
/* index-তম কার্ড (kmon `nic`); না থাকলে NULL */
struct net_device *net_get_device(int index);
void net_log_dump(int only_dhcp);         /* ধাপ ২২ঘ/ঙ: kmon `netlog [dhcp]` */

/* বুটে: ড্রাইভার, lwIP, DHCP, netd থ্রেড। ফেরত NIC-এর সংখ্যা */
int  net_init(void);
/* ধাপ ৩৪ঙ-৫: lwIP-এর lock (kmutex — অপেক্ষমাণ ঘুমায়)। netd-র লুপ, socket.c-র সব মুখ ও
 * net_get_info/net_configure এটা ধরে; তাই socket syscall BKL ছাড়া চলে। ক্রম: BKL → vfs_lock → net_lock */
void     net_lock_enter(void);
int      net_lock_try(void);          /* ধাপ ৩৬ট: পেলে 1 (তখন net_lock_exit), না পেলে 0 */
struct vnode;
void     sock_vn_set_nonblock(struct vnode *vn, int on);   /* ধাপ ৩৬ঢ: F_SETFL-এর O_NONBLOCK */
int      sock_vn_is_inet(struct vnode *vn);   /* ধাপ ৩৬ঢ: inet socket নিজেই s->nonblock দেখে */
void     net_lock_exit(void);
unsigned net_unlock_all(void);            /* ঘুমের আগে পুরো ছাড়া (গভীরতা ফেরত) */
void     net_relock(unsigned depth);

/* ifconfig/kmon-এর জন্য (ঠিকানাগুলো network byte order) */
struct rozos_netinfo {
    char     name[8];
    char     driver[16];
    uint8_t  mac[6];
    uint8_t  link_up;
    uint8_t  configured;                  /* ঠিকানা আছে */
    uint8_t  dhcp;                        /* 1 = DHCP, 0 = হাতে বসানো */
    uint8_t  dhcp_state;                  /* ধাপ ২২ঘ: lwIP-এর DHCP অবস্থা (10 = ঠিকানা পেয়েছে) */
    uint8_t  dhcp_tries;
    uint8_t  reserved[1];
    uint32_t ip, netmask, gateway, dns;
    uint64_t rx_packets, tx_packets, rx_bytes, tx_bytes, rx_dropped, tx_errors;
};

int net_get_info(int index, struct rozos_netinfo *out);   /* 0 = পাওয়া গেছে, -ENODEV = নেই */

/* ধাপ ৩৭থ: IPv6 তথ্য — rozos_netinfo syscall-এর তৃতীয় মান 6 হলে এটা (পুরোনো প্রোগ্রাম 0 দেয়, আগের মতোই পায়) */
#define ROZOS_NET6_ADDRS      4
#define ROZOS_IP6_TENTATIVE   1                /* DAD চলছে */
#define ROZOS_IP6_PREFERRED   2                /* ব্যবহারযোগ্য */
#define ROZOS_IP6_DEPRECATED  3                /* মেয়াদ ফুরোচ্ছে (পুরোনো সংযোগ চলে) */
#define ROZOS_IP6_DUPLICATED  4                /* অন্য কারও একই ঠিকানা */
#define ROZOS_IP6_FROM_DHCP6  1                /* ধাপ ৩৮ভ: addr[].origin — DHCPv6 সার্ভারের দেওয়া (/128) */
/* ধাপ ৩৮ভ: dhcp6 = ROZOS_DHCP6_* (0 বন্ধ, 1 DNS চাওয়া, 2 DNS পাওয়া, 3 সার্ভার খোঁজা, 4 ঠিকানা চাওয়া, 5 পাওয়া,
 * 6 নবায়ন, 7 যেকোনো সার্ভারে নবায়ন) — reserved ঘর থেকে, মাপ একই (পুরোনো প্রোগ্রাম চলে)।
 * আগে: uint8_t reserved[5]; আর addr[]-এ uint8_t reserved[3]; */
struct rozos_netinfo6 {
    uint8_t  naddr;
    uint8_t  has_router, has_dns;
    uint8_t  dhcp6;
    uint8_t  reserved[4];
    struct {
        uint8_t  a[16];                       /* network order */
        uint8_t  state;                       /* ROZOS_IP6_* */
        uint8_t  origin;                      /* 0 = link-local/SLAAC, ROZOS_IP6_FROM_DHCP6 */
        uint8_t  reserved[2];
        uint32_t valid_s;                     /* বাকি মেয়াদ (সেকেন্ড, 0 = চিরকাল — link-local) */
    } addr[ROZOS_NET6_ADDRS];
    uint8_t  router[16];                      /* ডিফল্ট রাউটার (সাধারণত fe80::…) */
    uint8_t  dns[16];                         /* রাউটারের দেওয়া IPv6 DNS */
};
int net_get_info6(int index, struct rozos_netinfo6 *out);
void net_release_leases(void);                /* ধাপ ৩৮ভ: বন্ধের আগে DHCPv6 Release */
/* হাতে ঠিকানা বসানো (ip = 0 হলে আবার DHCP) */
int net_configure(uint32_t ip, uint32_t netmask, uint32_t gateway, uint32_t dns);

/* socket স্তর (socket.c) — syscall/sys_net.c ব্যবহার করে
 * ধাপ ৩৭থ: ঠিকানা এখন struct sock_addr (IPv4 বা IPv6) — আগে uint32_t ip + uint16_t port।
 * socket.c ফেরত ঠিকানা দেয় socket-এর নিজের family-তে (AF_INET6 socket-এ IPv4 = ::ffff:a.b.c.d)। */
struct sock_addr {
    uint16_t family;                      /* AF_INET বা AF_INET6 */
    uint16_t port;                        /* host order */
    uint32_t scope;                       /* IPv6: sin6_scope_id (interface নম্বর, 1 থেকে; 0 = নেই) */
    uint8_t  a[16];                       /* network order; AF_INET-এ প্রথম ৪ বাইট */
};
struct vnode;
struct sock;
int  sock_create(int domain, int type, int protocol, struct vnode **out);
struct sock *sock_from_vnode(struct vnode *vn);
int  sock_connect(struct sock *s, const struct sock_addr *a);
int  sock_bind(struct sock *s, const struct sock_addr *a);
int  sock_listen(struct sock *s, int backlog);
int  sock_accept(struct sock *s, struct vnode **out, struct sock_addr *a);
int64_t sock_send(struct sock *s, const void *buf, size_t len, int flags,
                  const struct sock_addr *to);                 /* to = NULL: connect-এর ঠিকানায় */
int64_t sock_recv(struct sock *s, void *buf, size_t len, int flags,
                  struct sock_addr *from);                     /* from = NULL চলে */
int  sock_shutdown(struct sock *s, int how);
int  sock_name(struct sock *s, int peer, struct sock_addr *a);
int  sock_setopt(struct sock *s, int level, int name, const void *val, size_t len);
int  sock_getopt(struct sock *s, int level, int name, void *val, size_t *len);

/* Linux-এর মান */
#define AF_INET        2
#define AF_INET6       10                 /* ধাপ ৩৭থ */
#define SOCK_STREAM    1
#define SOCK_DGRAM     2
#define SOCK_RAW       3
#define SOCK_NONBLOCK  0x800
#define SOCK_CLOEXEC   0x80000
#define IPPROTO_ICMP   1
#define IPPROTO_TCP    6
#define IPPROTO_UDP    17
#define IPPROTO_IPV6   41                 /* ধাপ ৩৭থ: setsockopt-এর level */
#define IPPROTO_ICMPV6 58                 /* ধাপ ৩৭থ: ping (SOCK_RAW) */
#define IPV6_V6ONLY    26
#define SOL_SOCKET     1
#define SO_REUSEADDR   2
#define SO_ERROR       4
#define SO_BROADCAST   6
#define SO_KEEPALIVE   9
#define SO_RCVTIMEO    20
#define SO_SNDTIMEO    21
#define MSG_PEEK       0x2
#define MSG_DONTWAIT   0x40
#define MSG_CTRUNC     0x8                /* ধাপ ৪০ছ: recvmsg — সব fd-র জায়গা হয়নি */
#define MSG_CMSG_CLOEXEC 0x40000000       /* ধাপ ৪০ছ: recvmsg — পাওয়া fd-তে FD_CLOEXEC */

#endif
