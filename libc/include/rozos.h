/* rozlibc — rozOS-এর নিজস্ব সুবিধা (POSIX নয়) */
#ifndef _ROZOS_H
#define _ROZOS_H
#ifdef __cplusplus
extern "C" {
#endif

/* সরাসরি syscall: ফলাফল কাঁচা (ত্রুটি হলে -ERRNO, errno বসায় না) */
long __syscall6(long n, long a, long b, long c, long d, long e, long f);
long __syscall_int80(long n, long a, long b, long c);   /* int 0x80 পথ (পরীক্ষার জন্য) */
#define __syscall3(n, a, b, c) __syscall6((n), (long)(a), (long)(b), (long)(c), 0, 0, 0)

/* Linux-এর মতো: -ERRNO হলে errno বসিয়ে -1, নইলে মান */
long __syscall_ret(long r);

#define ROZOS_SYS_KMON 500
#define ROZOS_SYS_NETINFO 501
#define ROZOS_SYS_NETCONFIG 502

int  rozos_kmon(void);                 /* কার্নেল মনিটর; "exit" দিলে ফেরে */
/* ধাপ ৩৮প: টার্মিনাল এখন লাইন ধরে পড়ে আর টাইপ করা লেখা দেখায় (ICANON, ECHO) — নিজে কী ধরে ধরে পড়া
 * প্রোগ্রাম (shell, এডিটর, মেনু) on = 1 দিয়ে সেগুলো বন্ধ করে (আগের অবস্থা মনে থাকে), 0 দিয়ে ফেরায়।
 * জোড়ায় জোড়ায় ডাকা যায় (ভেতরে গোনা হয়)। fd টার্মিনাল না হলে কিছু করে না (-1)। */
int  rozos_tty_raw(int fd, int on);

/* ধাপ ৯: নেটওয়ার্ক interface (ঠিকানা network byte order-এ) */
struct rozos_netinfo {
    char     name[8];
    char     driver[16];
    unsigned char mac[6];
    unsigned char link_up;
    unsigned char configured;
    unsigned char dhcp;
    unsigned char dhcp_state;           /* ধাপ ২২ঘ: 6 খুঁজছে, 1 অনুরোধ, 10 ঠিকানা পেয়েছে, 12 অপেক্ষা */
    unsigned char dhcp_tries;
    unsigned char reserved[1];
    unsigned int ip, netmask, gateway, dns;
    unsigned long rx_packets, tx_packets, rx_bytes, tx_bytes, rx_dropped, tx_errors;
};
int  rozos_netinfo(int index, struct rozos_netinfo *out);      /* -1 + errno ENODEV = নেই */
int  rozos_netconfig(unsigned ip, unsigned mask, unsigned gw, unsigned dns); /* ip 0 = DHCP */
/* ধাপ ৩৭থ: IPv6 তথ্য — ঠিকানা (link-local, রাউটার থেকে), ডিফল্ট রাউটার, IPv6 DNS */
#define ROZOS_NET6_ADDRS      4
#define ROZOS_IP6_TENTATIVE   1                /* পরখ চলছে (DAD) */
#define ROZOS_IP6_PREFERRED   2                /* ব্যবহারযোগ্য */
#define ROZOS_IP6_DEPRECATED  3                /* মেয়াদ ফুরোচ্ছে */
#define ROZOS_IP6_DUPLICATED  4                /* অন্য কারও একই ঠিকানা */
#define ROZOS_IP6_FROM_DHCP6  1                /* ধাপ ৩৮ভ: addr[].origin — DHCPv6 সার্ভারের দেওয়া */
/* ধাপ ৩৮ভ: dhcp6 — 0 বন্ধ (রাউটার চায়নি), 1 DNS চাওয়া, 2 DNS পাওয়া, 3 সার্ভার খোঁজা, 4 ঠিকানা চাওয়া,
 * 5 পাওয়া, 6 নবায়ন, 7 যেকোনো সার্ভারে নবায়ন। আগে: reserved[5] আর addr[]-এ reserved[3] (মাপ একই) */
struct rozos_netinfo6 {
    unsigned char naddr, has_router, has_dns, dhcp6, reserved[4];
    struct {
        unsigned char a[16];
        unsigned char state;                /* ROZOS_IP6_* */
        unsigned char origin;               /* 0 = link-local/রাউটার (SLAAC), ROZOS_IP6_FROM_DHCP6 */
        unsigned char reserved[2];
        unsigned int  valid_s;              /* বাকি মেয়াদ, সেকেন্ড (0 = চিরকাল) */
    } addr[ROZOS_NET6_ADDRS];
    unsigned char router[16];
    unsigned char dns[16];
};
int  rozos_netinfo6(int index, struct rozos_netinfo6 *out);    /* -1 + errno ENODEV = নেই */
long rozos_now_ms(void);               /* CLOCK_MONOTONIC, মিলিসেকেন্ড */

/* ধাপ ১৫ক: কার্নেল মডিউল (insmod/rmmod/lsmod) */
int  rozos_init_module(const void *image, unsigned long len, const char *name);
int  rozos_delete_module(const char *name);
long rozos_module_list(char *buf, unsigned long len, int kernel_symbols);   /* লেখা বাইট */
long rozos_usb_list(char *buf, unsigned long len);   /* ধাপ ১৫খ: lsusb */
long rozos_mounts(char *buf, unsigned long len);   /* "ডিভাইস পথ ফাইলসিস্টেম\n" সারি */
/* ধাপ ২৪গ: ডিস্কে লেখা চালু (on=1)/বন্ধ; mount করা partition আবার mount হয়। -1 + errno (EBUSY = খোলা ফাইল) */
int  rozos_diskwrite(const char *dev, int on);
/* ধাপ ২৭ক-২: kmon-এর পড়ার-কমান্ড (usbstat, nic, ps, bootlog ...) চালিয়ে তার লেখা buf-এ; লেখা বাইট বা -1 */
long rozos_kcmd(const char *cmd, char *buf, unsigned long len);
/* ধাপ ১৯চ: চলমান প্রসেস — প্রতি সারি "pid ppid state cpu_ms threads mem_kib name\n" (লেখা বাইট) */
long rozos_proc_list(char *buf, unsigned long len);
/* ধাপ ৪২ধ (শুধু root): pid কোন ফাইল চালাচ্ছে (execve-এর পথ); ফেরত তার মা-র pid বা -1 */
int  rozos_proc_exe(int pid, char *buf, unsigned long len);

/* ধাপ ২০গ: সিস্টেমের সংখ্যা এক ডাকে (Settings > Performance, syscall 512)।
 * সময়/বাইটগুলো বুট থেকে মোট — দুবার পড়ে পার্থক্য নিলে প্রতি সেকেন্ডের হার।
 * cpu_busy_ms[i] / (busy + idle) = কোর i কতটা ব্যস্ত। */
#define ROZOS_SYSSTAT_CPUS 64
struct rozos_sysstat {
    unsigned int size;           /* কার্নেল যত বাইট ভরেছে */
    unsigned int ncpu, online;   /* কোর: মোট, চালু */
    unsigned int smp_mode;       /* 0 এক কোর, 1 সব কোরে প্রোগ্রাম, 2 smpidle, 3 nosmp */
    unsigned long long uptime_ms;
    unsigned long long mem_total, mem_free, mem_heap, mem_cache, mem_dirty;   /* বাইট */
    unsigned int nproc, nthread, nuser_thread, pad;
    unsigned long long switches, syscalls, interrupts;
    unsigned long long disk_read, disk_write, net_rx, net_tx;                 /* বাইট */
    unsigned long long cpu_busy_ms[ROZOS_SYSSTAT_CPUS], cpu_idle_ms[ROZOS_SYSSTAT_CPUS];
    unsigned long long cpu_wait_ms[ROZOS_SYSSTAT_CPUS];   /* busy-র যে অংশ ঘুরে-ঘুরে অপেক্ষা (polling) */
    unsigned long long wakeups;  /* ধাপ ২০ঘ: অপেক্ষমাণ থ্রেডকে ঘটনায় জাগানো (বুট থেকে) */
    unsigned long long ap_syscalls;   /* ধাপ ২০চ: CPU 0-তে না গিয়ে নিজের কোরেই সারা syscall */
};
/* ফেরত: ভরা বাইট, বা -1 + errno (পুরোনো কার্নেলে ENOSYS) */
long rozos_sysstat(struct rozos_sysstat *st);

/* ধাপ ৩০ক: ডিস্ক (rozinstall, syscall 513)।
 *   ROZOS_DISK_LIST   : buf-এ সব ডিস্ক আর partition (dev = NULL); ফেরত কয়টা
 *   ROZOS_DISK_RESCAN : dev (পুরো ডিস্ক)-এর partition table আবার পড়া (নতুন GPT লেখার পরে);
 *                       কিছু mount থাকলে EBUSY
 *   ROZOS_DISK_MKEXT2 : dev (partition)-এ নতুন ফাঁকা ext2, buf = লেবেল (char *, ≤১৬)
 *                       len = ROZOS_MKEXT2_JOURNAL: সাথে journal (ধাপ ৪১ধ)
 *   ROZOS_DISK_JOURNAL (ধাপ ৪১ধ): dev (mount করা ext2)-এর ext3 journal: ফেরত ROZOS_JOURNAL_* | মাপ (MiB) << 8, 0 = নেই;
 *   ROZOS_DISK_JOURNAL_ADD / _REMOVE: যোগ (সাথে সাথে চালু) / সরানো, ডিস্ক চলতি অবস্থাতেই
 * ভুলে -1 + errno */
#define ROZOS_DISK_LIST   1
#define ROZOS_DISK_RESCAN 2
#define ROZOS_DISK_MKEXT2 3
#define ROZOS_DISK_JOURNAL        4
#define ROZOS_DISK_JOURNAL_ADD    5
#define ROZOS_DISK_JOURNAL_REMOVE 6
#define ROZOS_DISK_GROW           7          /* ধাপ ৪১ফ: dev (mount করা ext2) partition-এর শেষ পর্যন্ত বড় */
#define ROZOS_DISK_EJECT          8          /* ধাপ ৪১ল: dev (cda) — CD/DVD umount করে দরজা খোলা; EBUSY = ফাইল খোলা */
#define ROZOS_MKEXT2_JOURNAL      1UL
#define ROZOS_JOURNAL_ON_DISK     1          /* আছে */
#define ROZOS_JOURNAL_ACTIVE      2          /* লেখা হচ্ছে */
#define ROZOS_JOURNAL_STOPPED     4          /* ভুলের পরে বন্ধ, ডিস্ক শুধু-পড়া */
struct rozos_diskinfo {
    unsigned long long sector_count, start_lba;   /* start_lba: partition হলে ডিস্কে কোথায় */
    unsigned int sector_size, part_number;        /* part_number 0 = পুরো ডিস্ক */
    int removable, read_only, offline, partitions;
    int is_boot;                                  /* এই ডিস্ক থেকে বুট হয়েছে (GPT GUID মিলেছে) */
    int rotation;                                 /* ধাপ ৩৮ঢ (আগে reserved): 0 অজানা, 1 SSD, >1 rpm */
    unsigned char disk_guid[16], part_guid[16];   /* GPT-র বাইট-ক্রমে; শূন্য = নেই */
    char name[16], parent[16], table[8], part_type[24], part_label[40], model[48];
};
long rozos_diskctl(int op, const char *dev, void *buf, unsigned long len);

#ifdef __cplusplus
}
#endif
#endif
