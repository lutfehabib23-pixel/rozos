/* rozOS — rozbtd: Bluetooth service (ধাপ ৩৫খ)
 *
 * /dev/hci0-এর একমাত্র মালিক। কাজ: অ্যাডাপ্টার চালু করা, খোঁজা (Classic + BLE), pairing (Secure Simple
 * Pairing — Just Works / সংখ্যা মেলানো, পুরোনো যন্ত্রে PIN), link key মনে রাখা (/etc/bluetooth/devices.conf),
 * সংযোগ (ACL + authentication + encryption), জোড়া যন্ত্রের নিজে থেকে ফেরা সংযোগ নেওয়া, L2CAP-এর ভিত
 * (signaling, চ্যানেল খোলা/কনফিগ/বন্ধ, ভাঙা ACL জোড়া) আর SDP ক্লায়েন্ট (যন্ত্রের সেবার তালিকা)।
 * ক্লায়েন্ট (bt, Settings) কথা বলে Unix socket /tmp/.rozbtd-এ — btproto.h দেখো।
 * সব HCI packet /var/log/bt.btsnoop-এ (শেষে যোগ; ৪ MiB হলে .1)। নিজের লগ /var/log/rozbtd.log।
 * ডঙ্গল না থাকলে ২ সেকেন্ড পরপর খোঁজে (পরে লাগালেও চলে)। পরের ধাপে: A2DP (AVDTP + SBC), RFCOMM, HID। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <time.h>
#include <signal.h>
#include <ctype.h>
#include <sys/stat.h>
#ifdef HOSTTEST                                 /* হোস্টে নকল controller দিয়ে পরীক্ষা (rozOS-এ নয়) */
#define BTD_SOCK "/tmp/bt-test/sock"
#define LOGPATH  "/tmp/bt-test/bt.btsnoop"
#define DLOG     "/tmp/bt-test/rozbtd.log"
#define DEVCONF  "/tmp/bt-test/devices.conf"
#endif
#include "btproto.h"
#include "sbcenc.h"                             /* ধাপ ৩৫গ: SBC এনকোডার */

#ifndef LOGPATH
#define LOGPATH  "/var/log/bt.btsnoop"
#define DLOG     "/var/log/rozbtd.log"
#define DEVCONF  "/etc/bluetooth/devices.conf"
#endif
#define MAXDEV   64
#define MAXCONN  8
#define MAXCLI   8
#define MAXCHAN  4

static int hci = -1;
static FILE *snoop, *dlog;
static uint8_t pkt[4096];
static int plen;
static long hci_retry;

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void logf_(const char *fmt, ...)
{
    va_list ap;
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    if (!dlog) return;
    fprintf(dlog, "%02d:%02d:%02d ", tm ? tm->tm_hour : 0, tm ? tm->tm_min : 0, tm ? tm->tm_sec : 0);
    va_start(ap, fmt);
    vfprintf(dlog, fmt, ap);
    va_end(ap);
    fputc('\n', dlog);
    fflush(dlog);
}

/* ---------- btsnoop (শেষে যোগ) ---------- */
static void put32(FILE *f, uint32_t v) { fputc((int)(v >> 24), f); fputc((int)(v >> 16) & 255, f); fputc((int)(v >> 8) & 255, f); fputc((int)v & 255, f); }

static void snoop_open(void)
{
    struct stat st;
    int fresh = 1;
    mkdir("/var", 0755);
    mkdir("/var/log", 0755);
    if (stat(LOGPATH, &st) == 0) {
        if (st.st_size > 4 * 1024 * 1024) rename(LOGPATH, LOGPATH ".1");
        else if (st.st_size >= 16) fresh = 0;
    }
    snoop = fopen(LOGPATH, fresh ? "wb" : "ab");
    if (!snoop || !fresh) return;
    fwrite("btsnoop\0", 1, 8, snoop);
    put32(snoop, 1);
    put32(snoop, 1002);
}

static void snoop_rec(const uint8_t *p, int n, int recv)
{
    struct timespec ts;
    uint64_t us;
    if (!snoop || n <= 0) return;
    clock_gettime(CLOCK_REALTIME, &ts);
    us = (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000 + 0x00dcddb30f2f8000ULL;
    put32(snoop, (uint32_t)n);
    put32(snoop, (uint32_t)n);
    put32(snoop, (recv ? 1u : 0u) | ((p[0] == 0x01 || p[0] == 0x04) ? 2u : 0u));
    put32(snoop, 0);
    put32(snoop, (uint32_t)(us >> 32));
    put32(snoop, (uint32_t)us);
    fwrite(p, 1, (size_t)n, snoop);
    fflush(snoop);
}

/* ---------- ক্লায়েন্ট ---------- */
static int lfd = -1;
static struct cli { int fd; char buf[512]; int n; } cl[MAXCLI];

static void say(int fd, const char *fmt, ...)
{
    char b[600];
    va_list ap;
    int n;
    if (fd < 0) return;
    va_start(ap, fmt);
    n = vsnprintf(b, sizeof b - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof b - 2) n = (int)sizeof b - 2;
    b[n++] = '\n';
    if (write(fd, b, (size_t)n) < 0) { /* ক্লায়েন্ট চলে গেছে — poll-এ ধরা পড়বে */ }
}

/* ---------- যন্ত্রের তালিকা ---------- */
struct bdev {
    int used, paired, found, le, atype, app, rssi, haskey, ktype, asked;
    uint8_t a[6], key[16], psrm;
    uint16_t clk;
    uint32_t cod;
    char name[64];
};
static struct bdev D[MAXDEV];

static void addr_str(const uint8_t *a, char *out)
{
    sprintf(out, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
}

static int addr_parse(const char *s, uint8_t *a)
{
    unsigned v[6];
    int i;
    if (sscanf(s, "%x:%x:%x:%x:%x:%x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) return -1;
    for (i = 0; i < 6; i++) { if (v[i] > 255) return -1; a[5 - i] = (uint8_t)v[i]; }
    return 0;
}

static struct bdev *dev_get(const uint8_t *a, int le)
{
    int i, fr = -1;
    for (i = 0; i < MAXDEV; i++) if (D[i].used && !memcmp(D[i].a, a, 6) && D[i].le == le) return &D[i];
    for (i = 0; i < MAXDEV; i++) if (!D[i].used) { fr = i; break; }
    if (fr < 0) for (i = 0; i < MAXDEV; i++) if (!D[i].paired && !D[i].found) { fr = i; break; }
    if (fr < 0) return NULL;
    memset(&D[fr], 0, sizeof D[fr]);
    D[fr].used = 1;
    memcpy(D[fr].a, a, 6);
    D[fr].le = le;
    D[fr].rssi = 127;
    D[fr].psrm = 1;
    return &D[fr];
}

static struct bdev *dev_find_addr(const uint8_t *a)
{
    int i;
    for (i = 0; i < MAXDEV; i++) if (D[i].used && !D[i].le && !memcmp(D[i].a, a, 6)) return &D[i];
    for (i = 0; i < MAXDEV; i++) if (D[i].used && !memcmp(D[i].a, a, 6)) return &D[i];
    return NULL;
}

/* ঠিকানা বা নামের অংশ দিয়ে খোঁজা (জোড়া যন্ত্র আগে) */
static struct bdev *dev_lookup(const char *s, int *ambig)
{
    uint8_t a[6];
    struct bdev *hit = NULL;
    int i, pass, n = 0;
    *ambig = 0;
    if (addr_parse(s, a) == 0) {
        struct bdev *d = dev_find_addr(a);
        return d ? d : dev_get(a, 0);
    }
    for (pass = 0; pass < 2 && !hit; pass++) {
        n = 0;
        for (i = 0; i < MAXDEV; i++) {
            const char *nm = D[i].name, *p;
            size_t k = strlen(s);
            if (!D[i].used || !nm[0] || (pass == 0 && !D[i].paired)) continue;
            for (p = nm; *p; p++) if (!strncasecmp(p, s, k)) break;
            if (*p) { if (!hit) hit = &D[i]; n++; }
        }
    }
    if (n > 1) *ambig = 1;
    return hit;
}

static void save_devs(void)
{
    FILE *f;
    int i, j;
    mkdir("/etc/bluetooth", 0700);
    f = fopen(DEVCONF ".tmp", "w");
    if (!f) { logf_("cannot write %s: %s", DEVCONF, strerror(errno)); return; }
    fprintf(f, "# rozbtd: paired Bluetooth devices (address key type class name) - do not share this file\n");
    for (i = 0; i < MAXDEV; i++) {
        char a[24];
        if (!D[i].used || !D[i].paired) continue;
        addr_str(D[i].a, a);
        fprintf(f, "%s ", a);
        for (j = 0; j < 16; j++) fprintf(f, "%02x", D[i].key[j]);
        fprintf(f, " %d %06x %s\n", D[i].ktype, (unsigned)D[i].cod, D[i].name);
    }
    fclose(f);
    rename(DEVCONF ".tmp", DEVCONF);
}

static void load_devs(void)
{
    FILE *f = fopen(DEVCONF, "r");
    char line[256];
    while (f && fgets(line, sizeof line, f)) {
        char as[32], ks[40], nm[128] = "";
        int kt;
        unsigned cod, j;
        uint8_t a[6];
        struct bdev *d;
        if (line[0] == '#') continue;
        if (sscanf(line, "%31s %39s %d %x %127[^\n]", as, ks, &kt, &cod, nm) < 4 || addr_parse(as, a) < 0 || strlen(ks) != 32) continue;
        d = dev_get(a, 0);
        if (!d) break;
        for (j = 0; j < 16; j++) { unsigned v; sscanf(ks + j * 2, "%2x", &v); d->key[j] = (uint8_t)v; }
        d->ktype = kt; d->cod = cod; d->paired = 1; d->haskey = 1;
        snprintf(d->name, sizeof d->name, "%s", nm);
    }
    if (f) fclose(f);
}

static const char *kind_of(const struct bdev *d)
{
    int maj = (int)(d->cod >> 8) & 0x1F, min = (int)(d->cod >> 2) & 0x3F;
    if (d->le && d->app) {
        int c = d->app >> 6;
        if (c == 1) return "phone";
        if (c == 2) return "computer";
        if (c == 3) return "watch";
        if (c == 15) return (d->app & 63) == 1 ? "keyboard" : (d->app & 63) == 2 ? "mouse" : (d->app & 63) == 4 ? "gamepad" : "input";
        if (c == 0x25 || c == 0x21 || c == 0x22) return "audio";
        return "BLE-device";
    }
    if (d->le) return "BLE-device";
    switch (maj) {
    case 1: return "computer";
    case 2: return "phone";
    case 3: return "network";
    case 4: return min == 1 ? "headset" : min == 2 ? "hands-free" : min == 5 ? "speaker" : min == 6 ? "headphones" :
                   min == 7 ? "portable-audio" : min == 8 ? "car-audio" : "audio";
    case 5: { int k = (min >> 4) & 3; return k == 1 ? "keyboard" : k == 2 ? "mouse" : k == 3 ? "keyboard+mouse" : "input"; }
    case 6: return "printer/camera";
    case 7: return "wearable";
    case 8: return "toy";
    case 9: return "health";
    default: return "device";
    }
}

/* ---------- HCI পাঠানো: কমান্ডের সারি (Num_HCI_Command_Packets মেনে) ---------- */
static struct { uint8_t b[264]; int n; } cq[48];
static int cq_h, cq_t, cmd_credit = 1;
static long cmd_sent_at;

static void hci_raw(const uint8_t *b, int n)
{
    if (hci < 0) return;
    snoop_rec(b, n, 0);
    if (write(hci, b, (size_t)n) != n) logf_("write to /dev/hci0 failed: %s", strerror(errno));
}

static void cmd_pump(void)
{
    while (cmd_credit > 0 && cq_h != cq_t) {
        hci_raw(cq[cq_h].b, cq[cq_h].n);
        cq_h = (cq_h + 1) % 48;
        cmd_credit--;
        cmd_sent_at = now_ms();
    }
}

static void hcmd(int ogf, int ocf, const void *par, int n)
{
    uint16_t op = (uint16_t)((ogf << 10) | ocf);
    int nt = (cq_t + 1) % 48;
    if (nt == cq_h) { logf_("command queue full, dropped %04x", op); return; }
    cq[cq_t].b[0] = 0x01; cq[cq_t].b[1] = (uint8_t)op; cq[cq_t].b[2] = (uint8_t)(op >> 8); cq[cq_t].b[3] = (uint8_t)n;
    if (n) memcpy(cq[cq_t].b + 4, par, (size_t)n);
    cq[cq_t].n = n + 4;
    cq_t = nt;
    cmd_pump();
}

static void hcmd_addr(int ocf, const uint8_t *a) { hcmd(0x01, ocf, a, 6); }

static int read_pkt(int ms)
{
    struct pollfd pf;
    int r;
    pf.fd = hci; pf.events = POLLIN; pf.revents = 0;
    r = poll(&pf, 1, ms);
    if (r <= 0) return r;
    plen = (int)read(hci, pkt, sizeof pkt);
    if (plen <= 0) return -1;
    snoop_rec(pkt, plen, 1);
    return 1;
}

/* শুরুর সময়ের কমান্ড: উত্তরের অপেক্ষা (তখন আর কিছু চলে না) */
static int sync_cmd(int ogf, int ocf, const void *par, int n, uint8_t *out, int outsz, int *outn)
{
    uint16_t op = (uint16_t)((ogf << 10) | ocf);
    uint8_t b[264];
    long end;
    b[0] = 0x01; b[1] = (uint8_t)op; b[2] = (uint8_t)(op >> 8); b[3] = (uint8_t)n;
    if (n) memcpy(b + 4, par, (size_t)n);
    hci_raw(b, n + 4);
    end = now_ms() + 3000;
    while (now_ms() < end) {
        int r = read_pkt((int)(end - now_ms()));
        if (r <= 0) return -2;
        if (pkt[0] != 0x04) continue;
        if (pkt[1] == 0x0E && plen >= 6 && (pkt[4] | (pkt[5] << 8)) == op) {
            int m = plen - 6;
            if (out) { if (m > outsz) m = outsz; memcpy(out, pkt + 6, (size_t)m); }
            if (outn) *outn = m;
            return plen > 6 ? pkt[6] : 0;
        }
        if (pkt[1] == 0x0F && plen >= 7 && (pkt[5] | (pkt[6] << 8)) == op) return pkt[3];
    }
    return -1;
}

/* ---------- অ্যাডাপ্টার ---------- */
static uint8_t my_addr[6], feat[8];
static int le_ok, acl_mtu = 310, acl_total = 8, acl_free = 8, hci_ver, manuf, visible;
static long visible_until;
static char my_name[64] = "rozOS", info_txt[1400], ver_txt[24];

static const char *ver_name(int v)
{
    static const char *const V[] = { "1.0b", "1.1", "1.2", "2.0", "2.1", "3.0", "4.0", "4.1", "4.2", "5.0", "5.1", "5.2", "5.3", "5.4", "6.0" };
    return v >= 0 && v < (int)(sizeof V / sizeof V[0]) ? V[v] : "?";
}

static const char *maker(int m)
{
    switch (m) {
    case 2: return "Intel"; case 10: return "Qualcomm (CSR)"; case 13: return "Texas Instruments";
    case 15: return "Broadcom"; case 29: return "Qualcomm"; case 70: return "MediaTek"; case 93: return "Realtek";
    case 305: return "Cypress"; case 1521: return "Barrot"; case 0xFFFF: return "(none given)";
    default: return "other";
    }
}

static void set_visible(int on)
{
    uint8_t v = on ? 0x03 : 0x02;                   /* ২ = শুধু সংযোগ নেওয়া, ৩ = খুঁজে পাওয়াও যায় */
    visible = on;
    visible_until = on ? now_ms() + 180000 : 0;
    hcmd(0x03, 0x001A, &v, 1);
}

static int adapter_init(void)
{
    uint8_t o[256], p[248];
    int n = 0, hrev, lv, lsub, i;
    char a[24], *t = info_txt;
    static const uint8_t mask[8] = { 0xFF, 0xFF, 0xFB, 0xFF, 0x07, 0xF8, 0xBF, 0x7D };
    if (sync_cmd(0x03, 0x0003, NULL, 0, o, sizeof o, &n) != 0) return -1;
    if (sync_cmd(0x04, 0x0001, NULL, 0, o, sizeof o, &n) != 0 || n < 9) return -1;
    hci_ver = o[1]; hrev = o[2] | (o[3] << 8); lv = o[4]; manuf = o[5] | (o[6] << 8); lsub = o[7] | (o[8] << 8);
    snprintf(ver_txt, sizeof ver_txt, "%s", ver_name(hci_ver));
    if (sync_cmd(0x04, 0x0003, NULL, 0, o, sizeof o, &n) == 0 && n >= 9) memcpy(feat, o + 1, 8);
    le_ok = (feat[4] >> 6) & 1;
    if (sync_cmd(0x04, 0x0009, NULL, 0, o, sizeof o, &n) == 0 && n >= 7) memcpy(my_addr, o + 1, 6);
    if (sync_cmd(0x04, 0x0005, NULL, 0, o, sizeof o, &n) == 0 && n >= 8) {
        acl_mtu = o[1] | (o[2] << 8);
        acl_total = o[4] | (o[5] << 8);
        if (acl_mtu < 27) acl_mtu = 27;
        if (acl_total < 1) acl_total = 1;
    }
    acl_free = acl_total;
    addr_str(my_addr, a);
    t += sprintf(t, "Address:       %s\nName:          %s\n", a, my_name);
    t += sprintf(t, "Bluetooth:     %s (HCI %d, revision %d; LMP %d, subversion %d)\n", ver_name(hci_ver), hci_ver, hrev, lv, lsub);
    t += sprintf(t, "Chip maker:    %s (%d)\n", maker(manuf), manuf);
    if (manuf == 10 && (hrev != lsub || hci_ver > 6))
        t += sprintf(t, "               looks like a CSR clone - fine for Bluetooth, some extras may be missing\n");
    t += sprintf(t, "Classic (BR/EDR): %s     Low Energy (BLE): %s\n", (feat[4] >> 5) & 1 ? "no" : "yes", le_ok ? "yes" : "no");
    t += sprintf(t, "Simple pairing:   %s     Extended inquiry: %s\n", (feat[6] >> 3) & 1 ? "yes" : "no", feat[6] & 1 ? "yes" : "no");
    t += sprintf(t, "Buffers:       ACL %d bytes x %d\n", acl_mtu, acl_total);
    if (le_ok && sync_cmd(0x08, 0x0002, NULL, 0, o, sizeof o, &n) == 0 && n >= 4)
        t += sprintf(t, "LE buffers:    %d bytes x %d\n", o[1] | (o[2] << 8), o[3]);
    sprintf(t, "Log:           %s (open it with Wireshark)", LOGPATH);
    /* চালু করা */
    sync_cmd(0x03, 0x0001, mask, 8, NULL, 0, NULL);                       /* Event Mask */
    p[0] = 1; sync_cmd(0x03, 0x0056, p, 1, NULL, 0, NULL);                /* Simple Pairing Mode */
    p[0] = 2; if (sync_cmd(0x03, 0x0045, p, 1, NULL, 0, NULL) != 0) { p[0] = 1; sync_cmd(0x03, 0x0045, p, 1, NULL, 0, NULL); }
    p[0] = 0x04; p[1] = 0x01; p[2] = 0x00; sync_cmd(0x03, 0x0024, p, 3, NULL, 0, NULL);   /* Class: computer, desktop */
    memset(p, 0, sizeof p); snprintf((char *)p, 248, "%s", my_name);
    sync_cmd(0x03, 0x0013, p, 248, NULL, 0, NULL);                        /* Local Name */
    p[0] = 0x00; p[1] = 0x20; sync_cmd(0x03, 0x0018, p, 2, NULL, 0, NULL); /* Page Timeout ≈ ৫ s */
    p[0] = 0x05; p[1] = 0x00; sync_cmd(0x02, 0x000F, p, 2, NULL, 0, NULL); /* Link Policy: role switch + sniff */
    if (le_ok) { static const uint8_t lm[8] = { 0x1F, 0, 0, 0, 0, 0, 0, 0 }; sync_cmd(0x08, 0x0001, lm, 8, NULL, 0, NULL); }
    p[0] = 0x02; sync_cmd(0x03, 0x001A, p, 1, NULL, 0, NULL);             /* Scan Enable: জোড়া যন্ত্র ফিরতে পারে */
    visible = 0;
    cmd_credit = 1; cq_h = cq_t = 0;
    for (i = 0; i < MAXDEV; i++) D[i].found = 0;
    logf_("adapter %s ready: Bluetooth %s, maker %d, ACL %dx%d, LE %d", a, ver_txt, manuf, acl_mtu, acl_total, le_ok);
    return 0;
}

/* ---------- সংযোগ আর L2CAP ---------- */
struct chan { int used, psm, state, cin, cout; uint16_t lcid, rcid, rmtu; };
struct conn {
    int used, enc, auth;
    uint16_t h;
    uint8_t a[6];
    uint8_t rx[4200];
    int rxn, rxneed;
    uint8_t sid;
    uint16_t nlcid;
    struct chan ch[MAXCHAN];
};
static struct conn C[MAXCONN];

static struct conn *conn_by_h(uint16_t h)
{
    int i;
    for (i = 0; i < MAXCONN; i++) if (C[i].used && C[i].h == h) return &C[i];
    return NULL;
}

static struct conn *conn_by_a(const uint8_t *a)
{
    int i;
    for (i = 0; i < MAXCONN; i++) if (C[i].used && !memcmp(C[i].a, a, 6)) return &C[i];
    return NULL;
}

/* ACL পাঠানো (অ্যাডাপ্টারের ACL মাপে ভাগ করে, credit না থাকলে সারিতে) */
static struct { uint8_t b[1100]; int n; } aq[64];
static int aq_h, aq_t;

static void acl_pump(void)
{
    while (acl_free > 0 && aq_h != aq_t) {
        hci_raw(aq[aq_h].b, aq[aq_h].n);
        aq_h = (aq_h + 1) % 64;
        acl_free--;
    }
}

static void l2_send(struct conn *c, uint16_t cid, const uint8_t *d, int n)
{
    uint8_t buf[2100];
    int total = n + 4, off = 0, first = 1, mtu = acl_mtu > 1000 ? 1000 : acl_mtu;
    if (total > (int)sizeof buf) return;
    buf[0] = (uint8_t)n; buf[1] = (uint8_t)(n >> 8); buf[2] = (uint8_t)cid; buf[3] = (uint8_t)(cid >> 8);
    memcpy(buf + 4, d, (size_t)n);
    while (off < total) {
        int m = total - off < mtu ? total - off : mtu, nt = (aq_t + 1) % 64;
        uint8_t *b = aq[aq_t].b;
        if (nt == aq_h) { logf_("ACL queue full"); return; }
        b[0] = 0x02; b[1] = (uint8_t)c->h; b[2] = (uint8_t)(((c->h >> 8) & 0x0F) | (first ? 0x20 : 0x10));
        b[3] = (uint8_t)m; b[4] = (uint8_t)(m >> 8);
        memcpy(b + 5, buf + off, (size_t)m);
        aq[aq_t].n = m + 5;
        aq_t = nt;
        off += m; first = 0;
    }
    acl_pump();
}

static void sig_send(struct conn *c, int code, int id, const uint8_t *d, int n)
{
    uint8_t b[64];
    b[0] = (uint8_t)code; b[1] = (uint8_t)id; b[2] = (uint8_t)n; b[3] = 0;
    if (n) memcpy(b + 4, d, (size_t)n);
    l2_send(c, 0x0001, b, n + 4);
}

static uint8_t next_sid(struct conn *c) { if (++c->sid == 0) c->sid = 1; return c->sid; }

static struct chan *chan_by_l(struct conn *c, uint16_t l)
{
    int i;
    for (i = 0; i < MAXCHAN; i++) if (c->ch[i].used && c->ch[i].lcid == l) return &c->ch[i];
    return NULL;
}

static void conf_req(struct conn *c, struct chan *ch)
{
    uint8_t d[8];
    d[0] = (uint8_t)ch->rcid; d[1] = (uint8_t)(ch->rcid >> 8); d[2] = 0; d[3] = 0;
    d[4] = 0x01; d[5] = 2; d[6] = (uint8_t)(1024 & 255); d[7] = (uint8_t)(1024 >> 8);     /* MTU 1024 */
    sig_send(c, 0x04, next_sid(c), d, 8);
}

static struct chan *l2_open(struct conn *c, int psm)
{
    int i;
    uint8_t d[4];
    for (i = 0; i < MAXCHAN; i++) if (!c->ch[i].used) break;
    if (i == MAXCHAN) return NULL;
    memset(&c->ch[i], 0, sizeof c->ch[i]);
    c->ch[i].used = 1; c->ch[i].psm = psm; c->ch[i].state = 1; c->ch[i].rmtu = 672;
    c->ch[i].lcid = (uint16_t)(0x40 + (c->nlcid++ % 0x100));
    d[0] = (uint8_t)psm; d[1] = (uint8_t)(psm >> 8); d[2] = (uint8_t)c->ch[i].lcid; d[3] = (uint8_t)(c->ch[i].lcid >> 8);
    sig_send(c, 0x02, next_sid(c), d, 4);
    return &c->ch[i];
}

static void l2_close(struct conn *c, struct chan *ch)
{
    uint8_t d[4];
    if (ch->state >= 2) {
        d[0] = (uint8_t)ch->rcid; d[1] = (uint8_t)(ch->rcid >> 8); d[2] = (uint8_t)ch->lcid; d[3] = (uint8_t)(ch->lcid >> 8);
        sig_send(c, 0x06, next_sid(c), d, 4);
    }
    ch->used = 0;
}

/* ---------- চলমান কাজ (একসাথে একটা) ---------- */
enum { OP_NONE, OP_SCAN, OP_PAIR, OP_CONNECT, OP_SERV, OP_AUDIO };   /* ৩৫গ: OP_AUDIO */
static struct op {
    int kind, cfd, step, made_conn, lerun;
    struct bdev *d;
    long deadline;
    char pin[17];
    uint16_t tid;
    uint8_t sdp[16384];
    int sdpn;
} O;

static const char *hci_err(int s)
{
    static char b[40];
    switch (s) {
    case 0x04: return "the device did not answer (off, too far, or not in pairing mode)";
    case 0x05: return "authentication failed";
    case 0x06: return "the device has no key for this computer";
    case 0x08: return "the connection timed out";
    case 0x0B: return "already connected";
    case 0x0C: return "the adapter refused (busy)";
    case 0x0D: case 0x0E: case 0x0F: return "the device refused";
    case 0x13: return "the device ended the connection";
    case 0x16: return "this computer ended the connection";
    case 0x18: return "pairing is not allowed by the device";
    case 0x22: return "the device stopped answering";
    case 0x29: return "pairing with unit key is not supported";
    default: snprintf(b, sizeof b, "error 0x%02x", s); return b;
    }
}

static void op_end(int ok, const char *fmt, ...)
{
    char b[300];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    say(O.cfd, "%s %s", ok ? "OK" : "ERR", b);
    logf_("%s: %s", ok ? "done" : "failed", b);
    O.kind = OP_NONE; O.cfd = -1; O.d = NULL;
}

static int a2dp_streaming_on(const struct conn *c);     /* ধাপ ৩৫গ (নিচে) */

static void dev_line(int fd, const struct bdev *d)
{
    char a[24], rs[8];
    struct conn *c = conn_by_a(d->a);
    addr_str(d->a, a);
    if (d->rssi == 127) strcpy(rs, "-"); else sprintf(rs, "%d", d->rssi);
    say(fd, "DEV %s %s %s %s %s %s", a, d->le ? "BLE" : "classic", rs, kind_of(d),
        c && !d->le && a2dp_streaming_on(c) ? "audio" : c && !d->le ? "connected" : d->paired ? "paired" : "found", d->name[0] ? d->name : "(no name)");
}

/* ---------- খোঁজা ---------- */
static void parse_ad(struct bdev *d, const uint8_t *p, int n)
{
    int i = 0;
    while (i + 1 < n) {
        int l = p[i], t;
        if (!l || i + 1 + l > n) break;
        t = p[i + 1];
        if ((t == 0x09 || (t == 0x08 && !d->name[0])) && l > 1) {
            int m = l - 1 < 63 ? l - 1 : 63;
            memcpy(d->name, p + i + 2, (size_t)m);
            d->name[m] = 0;
        } else if (t == 0x19 && l >= 3) d->app = p[i + 2] | (p[i + 3] << 8);
        i += l + 1;
    }
}

static void found_classic(const uint8_t *r, int has_rssi, int rssi, uint32_t cod, uint8_t psrm, uint16_t clk)
{
    struct bdev *d = dev_get(r, 0);
    if (!d) return;
    d->found = 1; d->cod = cod; d->psrm = psrm; d->clk = clk;
    if (has_rssi) d->rssi = rssi;
}

static void scan_event(const uint8_t *e, int n)
{
    int code = e[0], i, num;
    const uint8_t *p = e + 2;
    if (code == 0x02 && n >= 3) {
        num = p[0];
        for (i = 0; i < num && 1 + num * 14 <= n - 2; i++)
            found_classic(p + 1 + i * 6, 0, 0,
                          p[1 + num * 9 + i * 3] | (p[2 + num * 9 + i * 3] << 8) | ((uint32_t)p[3 + num * 9 + i * 3] << 16),
                          p[1 + num * 6 + i], (uint16_t)(p[1 + num * 12 + i * 2] | (p[2 + num * 12 + i * 2] << 8)));
    } else if (code == 0x22 && n >= 3) {
        num = p[0];
        for (i = 0; i < num && 1 + (i + 1) * 14 <= n - 2; i++) {
            const uint8_t *r = p + 1 + i * 14;
            found_classic(r, 1, (int8_t)r[13], r[8] | (r[9] << 8) | ((uint32_t)r[10] << 16), r[6], (uint16_t)(r[11] | (r[12] << 8)));
        }
    } else if (code == 0x2F && n >= 17) {
        const uint8_t *r = p + 1;
        struct bdev *d;
        found_classic(r, 1, (int8_t)r[13], r[8] | (r[9] << 8) | ((uint32_t)r[10] << 16), r[6], (uint16_t)(r[11] | (r[12] << 8)));
        d = dev_find_addr(r);
        if (d) parse_ad(d, r + 14, n - 2 - 15);
    } else if (code == 0x3E && n >= 4 && p[0] == 0x02) {
        const uint8_t *r = p + 2;
        num = p[1];
        for (i = 0; i < num && r + 10 <= e + n; i++) {
            int dl = r[8];
            struct bdev *d;
            if (r + 10 + dl > e + n) break;
            d = dev_get(r + 2, 1);
            if (d) {
                d->found = 1; d->atype = r[1];
                parse_ad(d, r + 9, dl);
                d->rssi = (int8_t)r[9 + dl];
            }
            r += 10 + dl;
        }
    }
}

static void scan_le(int on)
{
    uint8_t p[7] = { 0x01, 0x10, 0x00, 0x10, 0x00, 0x00, 0x00 };
    if (on) hcmd(0x08, 0x000B, p, 7);
    p[0] = (uint8_t)on; p[1] = 1;
    hcmd(0x08, 0x000C, p, 2);
    O.lerun = on;
}

/* নাম না জানা পরের Classic যন্ত্রের নাম চাওয়া; কেউ না থাকলে শেষ */
static void scan_names(void)
{
    int i;
    for (i = 0; i < MAXDEV; i++) {
        struct bdev *d = &D[i];
        uint8_t q[10];
        if (!d->used || !d->found || d->le || d->name[0] || d->asked) continue;
        d->asked = 1;                                          /* একবারই চাওয়া */
        memcpy(q, d->a, 6);
        q[6] = d->psrm; q[7] = 0; q[8] = (uint8_t)d->clk; q[9] = (uint8_t)((d->clk >> 8) | 0x80);
        hcmd(0x01, 0x0019, q, 10);
        O.d = d;
        O.deadline = now_ms() + 6000;
        return;
    }
    {
        int nf = 0;
        for (i = 0; i < MAXDEV; i++) if (D[i].used && D[i].found) { dev_line(O.cfd, &D[i]); nf++; }
        O.d = NULL;
        if (!nf) op_end(1, "Nothing found. Is the other device visible (pairing mode) and near?");
        else op_end(1, "%d device(s)", nf);
    }
}

static void scan_start(int fd, int sec)
{
    uint8_t q[5];
    int i, len = sec * 100 / 128;
    if (len < 1) len = 1;
    if (len > 0x30) len = 0x30;
    for (i = 0; i < MAXDEV; i++) if (D[i].used) { D[i].found = 0; D[i].asked = 0; if (!D[i].paired && !conn_by_a(D[i].a)) D[i].used = 0; }
    memset(&O, 0, sizeof O);
    O.kind = OP_SCAN; O.cfd = fd; O.step = 1;
    O.deadline = now_ms() + (long)len * 1280 + 3000;
    q[0] = 0x33; q[1] = 0x8B; q[2] = 0x9E; q[3] = (uint8_t)len; q[4] = 0;
    hcmd(0x01, 0x0001, q, 5);
    say(fd, "MSG Searching for %d seconds (make the other device visible / in pairing mode)...", sec);
}

/* Inquiry শেষ বা সময় শেষ → BLE ৪ সেকেন্ড → নাম */
static void scan_next(void)
{
    if (O.step == 1) {
        if (le_ok) { O.step = 2; scan_le(1); O.deadline = now_ms() + 4000; return; }
        O.step = 3; scan_names();
    } else if (O.step == 2) {
        if (O.lerun) scan_le(0);
        O.step = 3; scan_names();
    } else if (O.step == 3) {
        scan_names();
    }
}

/* ---------- pairing / সংযোগ ---------- */
static void op_auth(struct conn *c)
{
    uint8_t h[2];
    h[0] = (uint8_t)c->h; h[1] = (uint8_t)(c->h >> 8);
    O.step = 2;
    hcmd(0x01, 0x0011, h, 2);
}

static void sdp_start(struct conn *c);
static void a2dp_start(struct conn *c, struct bdev *d);   /* ধাপ ৩৫গ */

static void link_start(int fd, int kind, struct bdev *d, const char *pin)
{
    struct conn *c = conn_by_a(d->a);
    memset(&O, 0, sizeof O);
    O.kind = kind; O.cfd = fd; O.d = d; O.step = 1;
    O.deadline = now_ms() + 40000;
    if (pin) snprintf(O.pin, sizeof O.pin, "%s", pin);
    if (kind == OP_PAIR && d->paired) {
        d->haskey = 0;                                         /* আবার pairing: পুরোনো চাবি বাদ */
        say(fd, "MSG Forgetting the old pairing first");
    }
    if (c) {
        if (kind == OP_CONNECT && c->enc) { op_end(1, "already connected to %s", d->name[0] ? d->name : "the device"); return; }
        if (kind == OP_SERV) { sdp_start(c); return; }
        if (kind == OP_AUDIO && c->enc) { a2dp_start(c, d); return; }
        op_auth(c);
        return;
    }
    {
        uint8_t q[13];
        memcpy(q, d->a, 6);
        q[6] = 0x18; q[7] = 0xCC;                              /* DM1 DH1 DM3 DH3 DM5 DH5 */
        q[8] = d->psrm; q[9] = 0;
        q[10] = (uint8_t)d->clk; q[11] = (uint8_t)(d->clk ? ((d->clk >> 8) | 0x80) : 0);
        q[12] = 1;                                             /* role switch চলবে */
        hcmd(0x01, 0x0005, q, 13);
        O.made_conn = 1;
        say(fd, "MSG Connecting to %s ...", d->name[0] ? d->name : "the device");
    }
}

static int op_on(const uint8_t *a) { return (O.kind == OP_PAIR || O.kind == OP_CONNECT || O.kind == OP_SERV || O.kind == OP_AUDIO) && O.d && !memcmp(O.d->a, a, 6); }

/* ---------- SDP ক্লায়েন্ট ---------- */
static struct chan *sdp_ch;
static struct conn *sdp_c;

static void sdp_req(const uint8_t *cont, int cn)
{
    uint8_t b[64];
    int n = 0, pl;
    b[n++] = 0x06; b[n++] = (uint8_t)(O.tid >> 8); b[n++] = (uint8_t)O.tid; O.tid++;
    n += 2;                                                     /* পরে দৈর্ঘ্য */
    b[n++] = 0x35; b[n++] = 0x03; b[n++] = 0x19; b[n++] = 0x01; b[n++] = 0x00;   /* UUID L2CAP — সব সেবা */
    b[n++] = 0x04; b[n++] = 0x00;                                                /* সর্বোচ্চ ১০২৪ বাইট */
    b[n++] = 0x35; b[n++] = 0x05; b[n++] = 0x0A; b[n++] = 0; b[n++] = 0; b[n++] = 0xFF; b[n++] = 0xFF;
    b[n++] = (uint8_t)cn;
    if (cn) { memcpy(b + n, cont, (size_t)cn); n += cn; }
    pl = n - 5;
    b[3] = (uint8_t)(pl >> 8); b[4] = (uint8_t)pl;
    l2_send(sdp_c, sdp_ch->rcid, b, n);
}

static void sdp_start(struct conn *c)
{
    sdp_c = c;
    sdp_ch = l2_open(c, 0x0001);
    O.sdpn = 0; O.step = 4;
    if (!sdp_ch) op_end(0, "no free L2CAP channel");
    else say(O.cfd, "MSG Asking the device what it can do (SDP)...");
}

static int de_hdr(const uint8_t *p, const uint8_t *end, int *type, uint32_t *len, int *hl)
{
    int t, s;
    if (p >= end) return -1;
    t = p[0] >> 3; s = p[0] & 7;
    *type = t;
    if (t == 0) { *len = 0; *hl = 1; return 0; }
    if (s < 5) { static const int L[5] = { 1, 2, 4, 8, 16 }; *len = (uint32_t)L[s]; *hl = 1; }
    else if (s == 5) { if (p + 2 > end) return -1; *len = p[1]; *hl = 2; }
    else if (s == 6) { if (p + 3 > end) return -1; *len = (uint32_t)(p[1] << 8 | p[2]); *hl = 3; }
    else { if (p + 5 > end) return -1; *len = (uint32_t)p[1] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 8 | p[4]; *hl = 5; }
    if (p + *hl + *len > end) return -1;
    return 0;
}

static uint32_t de_uint(const uint8_t *p, uint32_t n)
{
    uint32_t v = 0, i;
    for (i = 0; i < n && i < 4; i++) v = v << 8 | p[i];
    return v;
}

static const char *uuid_name(uint32_t u)
{
    switch (u) {
    case 0x1101: return "Serial port"; case 0x1103: return "Dial-up networking";
    case 0x1105: return "File send (OBEX Object Push)"; case 0x1106: return "File transfer (OBEX FTP)";
    case 0x1108: return "Headset"; case 0x110A: return "Audio source (A2DP)"; case 0x110B: return "Audio sink (A2DP)";
    case 0x110C: return "Remote control target (AVRCP)"; case 0x110E: return "Remote control (AVRCP)";
    case 0x110F: return "Remote control controller"; case 0x1112: return "Headset gateway";
    case 0x1115: return "Network user (PANU)"; case 0x1116: return "Network access point (NAP)";
    case 0x1117: return "Group network (GN)"; case 0x111E: return "Hands-free"; case 0x111F: return "Hands-free gateway";
    case 0x1124: return "Keyboard/mouse (HID)"; case 0x112F: return "Phonebook (PBAP)"; case 0x1132: return "Messages (MAP)";
    case 0x1200: return "Device ID"; case 0x1800: return "Generic access"; case 0x1801: return "Generic attribute";
    default: return NULL;
    }
}

/* একটা রেকর্ড: (attr id, মান) জোড়া */
static void sdp_record(const uint8_t *p, const uint8_t *end)
{
    char line[400] = "", nm[80] = "", prof[80] = "";
    while (p < end) {
        int t, hl, t2, hl2;
        uint32_t l, l2, id;
        if (de_hdr(p, end, &t, &l, &hl) < 0 || t != 1) return;
        id = de_uint(p + hl, l);
        p += hl + l;
        if (de_hdr(p, end, &t2, &l2, &hl2) < 0) return;
        if (id == 0x0001 && t2 == 6) {                         /* ServiceClassIDList */
            const uint8_t *q = p + hl2, *qe = q + l2;
            while (q < qe) {
                int t3, hl3;
                uint32_t l3, u;
                const char *s;
                char tmp[60];
                if (de_hdr(q, qe, &t3, &l3, &hl3) < 0) break;
                if (t3 == 3) {
                    u = l3 == 16 ? de_uint(q + hl3, 4) : de_uint(q + hl3, l3);
                    s = uuid_name(u);
                    if (s) snprintf(tmp, sizeof tmp, "%s%s", line[0] ? ", " : "", s);
                    else snprintf(tmp, sizeof tmp, "%s%04X", line[0] ? ", " : "", (unsigned)u);
                    if (strlen(line) + strlen(tmp) < sizeof line - 1) strcat(line, tmp);
                }
                q += hl3 + l3;
            }
        } else if (id == 0x0100 && t2 == 4) {                  /* ServiceName */
            uint32_t m = l2 < sizeof nm - 1 ? l2 : (uint32_t)sizeof nm - 1;
            memcpy(nm, p + hl2, m); nm[m] = 0;
            while (m && (nm[m - 1] == 0 || nm[m - 1] == ' ')) nm[--m] = 0;
        } else if (id == 0x0009 && t2 == 6) {                  /* Profile descriptor: (UUID, version) */
            const uint8_t *q = p + hl2, *qe = q + l2;
            int t3, hl3, t4, hl4;
            uint32_t l3, l4;
            if (de_hdr(q, qe, &t3, &l3, &hl3) == 0 && t3 == 6) {
                const uint8_t *r = q + hl3, *re = r + l3;
                if (de_hdr(r, re, &t4, &l4, &hl4) == 0 && t4 == 3) {
                    uint32_t u = de_uint(r + hl4, l4 > 4 ? 4 : l4);
                    r += hl4 + l4;
                    if (de_hdr(r, re, &t4, &l4, &hl4) == 0 && t4 == 1) {
                        uint32_t v = de_uint(r + hl4, l4);
                        snprintf(prof, sizeof prof, "%04X v%u.%u", (unsigned)u, (unsigned)(v >> 8), (unsigned)(v & 255));
                    }
                }
            }
        }
        p += hl2 + l2;
    }
    if (line[0] || nm[0]) {
        char q[90];
        snprintf(q, sizeof q, "\"%s\"", nm);
        say(O.cfd, "MSG   %-36s %-24s %s%s", line[0] ? line : "(unknown)", nm[0] ? q : "", prof[0] ? "profile " : "", prof);
    }
}

static void sdp_done(void)
{
    const uint8_t *p = O.sdp, *end = O.sdp + O.sdpn;
    int t, hl, nrec = 0;
    uint32_t l;
    say(O.cfd, "MSG Services of %s:", O.d && O.d->name[0] ? O.d->name : "the device");
    if (de_hdr(p, end, &t, &l, &hl) == 0 && t == 6) {
        const uint8_t *q = p + hl, *qe = q + l;
        while (q < qe) {
            int t2, hl2;
            uint32_t l2;
            if (de_hdr(q, qe, &t2, &l2, &hl2) < 0) break;
            if (t2 == 6) { sdp_record(q + hl2, q + hl2 + l2); nrec++; }
            q += hl2 + l2;
        }
    }
    if (sdp_ch) { l2_close(sdp_c, sdp_ch); sdp_ch = NULL; }
    op_end(1, "%d service(s)", nrec);
}

static void sdp_rx(const uint8_t *d, int n)
{
    if (O.kind != OP_SERV || n < 5) return;
    if (d[0] == 0x07 && n >= 7) {
        int cnt = d[5] << 8 | d[6], cn;
        if (7 + cnt + 1 > n) { op_end(0, "bad SDP answer"); return; }
        if (O.sdpn + cnt <= (int)sizeof O.sdp) { memcpy(O.sdp + O.sdpn, d + 7, (size_t)cnt); O.sdpn += cnt; }
        cn = d[7 + cnt];
        if (cn > 0 && cn <= 16 && 8 + cnt + cn <= n) sdp_req(d + 8 + cnt, cn);
        else sdp_done();
    } else if (d[0] == 0x01) {
        op_end(0, "the device answered SDP with an error (%d)", n >= 7 ? (d[5] << 8 | d[6]) : 0);
    }
}

/* ---------- A2DP (ধাপ ৩৫গ): AVDTP + SBC — rozOS = source, স্পিকার = sink ----------
 * আমরা শুরু করলে: L2CAP PSM 0x19 (signaling) → Discover → Get Capabilities (SBC sink খোঁজা) → Set Configuration
 * → Open → দ্বিতীয় L2CAP PSM 0x19 (media) → Start → প্রতি ~১০ ms /dev/btaudio থেকে শব্দ নিয়ে SBC → RTP packet।
 * স্পিকার শুরু করলে (নিজে ফিরে এসে): ওর Discover/Get Capabilities/Set Configuration/Open/Start-এর উত্তর দিই।
 * শব্দ: kernel-এর /dev/btaudio-তে "on RATE DELAYMS" লিখলে /dev/dsp-এর সব বাজানো এখানে আসে। */
enum { A_IDLE, A_SIGOPEN, A_DISC, A_CAPS, A_SETCONF, A_OPEN, A_MEDIA, A_START, A_STREAM };
static struct a2dp {
    int state, wait, nsep, sepi, rate, rate_idx, nch, minbp, maxbp, alloc_snr, btfd, pcmn, remote_init, delay_ms;
    struct conn *c;
    struct chan *sig, *media;
    struct bdev *d;
    uint8_t rseid, label, seps[16], cfg[4];
    long t0, start_at;
    uint64_t sent;
    uint16_t seq;
    uint32_t ts;
    struct sbc_enc enc;
    int16_t pcm[128 * 15 * 2];
#ifdef HOSTTEST
    double ph;
#endif
} A;

static void bta_ctl(const char *s)
{
#ifdef HOSTTEST
    logf_("btaudio: %s", s);
#else
    if (A.btfd < 0) A.btfd = open("/dev/btaudio", O_RDWR);
    if (A.btfd >= 0 && write(A.btfd, s, strlen(s)) < 0) logf_("/dev/btaudio: %s", strerror(errno));
#endif
}

/* /dev/btaudio থেকে stereo ফ্রেম (খালি হলে 0) */
static int bta_get(int16_t *out, int frames)
{
#ifdef HOSTTEST
    int i;
    for (i = 0; i < frames; i++) {
        int16_t v = (int16_t)(8000 * sin(A.ph));
        A.ph += 2 * 3.14159265358979 * 440.0 / A.rate;
        out[i * 2] = v; out[i * 2 + 1] = v;
    }
    return frames;
#else
    int r;
    if (A.btfd < 0) return 0;
    r = (int)read(A.btfd, out, (size_t)frames * 4);
    return r > 0 ? r / 4 : 0;
#endif
}

static void a2dp_send(int sig, const uint8_t *p, int n)
{
    uint8_t b[64];
    if (!A.c || !A.sig || n > 60) return;
    b[0] = (uint8_t)(A.label << 4);
    b[1] = (uint8_t)sig;
    if (n) memcpy(b + 2, p, (size_t)n);
    A.label = (uint8_t)((A.label + 1) & 15);
    A.wait = sig;
    l2_send(A.c, A.sig->rcid, b, n + 2);
}

static void a2dp_reply(int label, int sig, int type, const uint8_t *p, int n)
{
    uint8_t b[64];
    if (!A.c || !A.sig || n > 60) return;
    b[0] = (uint8_t)((label << 4) | type);
    b[1] = (uint8_t)sig;
    if (n) memcpy(b + 2, p, (size_t)n);
    l2_send(A.c, A.sig->rcid, b, n + 2);
}

static const char *a2dp_name(void) { return A.d && A.d->name[0] ? A.d->name : "the speaker"; }

static void a2dp_reset(const char *why)
{
    if (A.state == A_STREAM) bta_ctl("off");
    if (A.c && A.media) l2_close(A.c, A.media);
    if (A.c && A.sig) l2_close(A.c, A.sig);
    if (why && A.state != A_IDLE) logf_("A2DP stopped: %s", why);
    {
        int fd = A.btfd;
        memset(&A, 0, sizeof A);
        A.btfd = fd;
    }
}

static void a2dp_fail(const char *fmt, const char *arg)
{
    char b[200];
    snprintf(b, sizeof b, fmt, arg);
    if (O.kind == OP_AUDIO) op_end(0, "%s", b);
    a2dp_reset(b);
}

static int is_audio_dev(const struct bdev *d) { return d && !d->le && ((d->cod >> 8) & 0x1F) == 4; }

static void a2dp_start(struct conn *c, struct bdev *d)
{
    if (A.state != A_IDLE) {
        if (A.c == c) { if (O.kind == OP_AUDIO && A.state == A_STREAM) op_end(1, "sound already plays on %s", a2dp_name()); return; }
        a2dp_reset("another speaker was chosen");
    }
    A.c = c; A.d = d; A.state = A_SIGOPEN;
    A.sig = l2_open(c, 0x0019);
    if (!A.sig) { a2dp_fail("no free L2CAP channel%s", ""); return; }
    if (O.kind == OP_AUDIO) say(O.cfd, "MSG Setting up the sound stream (A2DP)...");
}

/* SBC sink-এর capability থেকে আমাদের পছন্দ */
static int a2dp_choose(const uint8_t *cap)
{
    uint8_t f = cap[0], b = cap[1];
    if (f & 0x20) { A.rate = 44100; A.rate_idx = 2; A.cfg[0] = 0x20; }
    else if (f & 0x10) { A.rate = 48000; A.rate_idx = 3; A.cfg[0] = 0x10; }
    else return -1;
    if (f & 0x02) { A.nch = 2; A.cfg[0] |= 0x02; }
    else if (f & 0x08) { A.nch = 1; A.cfg[0] |= 0x08; }
    else return -1;
    if (!(b & 0x10) || !(b & 0x04)) return -1;           /* ১৬ block, ৮ subband */
    A.alloc_snr = !(b & 0x01);
    A.cfg[1] = (uint8_t)(0x10 | 0x04 | (A.alloc_snr ? 0x02 : 0x01));
    A.minbp = cap[2] < 2 ? 2 : cap[2];
    A.maxbp = cap[3] < (A.nch == 2 ? 53 : 31) ? cap[3] : (A.nch == 2 ? 53 : 31);
    if (A.maxbp < A.minbp) A.maxbp = A.minbp;
    A.cfg[2] = (uint8_t)A.minbp; A.cfg[3] = (uint8_t)A.maxbp;
    return 0;
}

static void a2dp_get_caps_next(void)
{
    while (A.sepi < A.nsep) {
        uint8_t s0 = A.seps[A.sepi * 2], s1 = A.seps[A.sepi * 2 + 1], q;
        A.sepi++;
        if ((s0 & 0x02) || (s1 >> 4) != 0 || !(s1 & 0x08)) continue;   /* ব্যস্ত / অডিও নয় / sink নয় */
        A.rseid = (uint8_t)(s0 >> 2);
        q = (uint8_t)(A.rseid << 2);
        A.state = A_CAPS;
        a2dp_send(0x02, &q, 1);
        return;
    }
    a2dp_fail("%s has no free SBC audio sink", a2dp_name());
}

static void a2dp_stream_begin(void)
{
    char b[48];
    sbc_enc_init(&A.enc, A.rate_idx, A.nch, A.maxbp, A.alloc_snr);
    A.state = A_STREAM;
    A.sent = 0; A.pcmn = 0; A.seq = 1; A.ts = 0;
    A.t0 = now_ms();
    snprintf(b, sizeof b, "on %d %d", A.rate, A.delay_ms ? A.delay_ms : 150);
    bta_ctl(b);
    logf_("A2DP streaming to %s: SBC %d Hz %s, bitpool %d, %d-byte frames, media MTU %d", a2dp_name(), A.rate,
          A.nch == 2 ? "stereo" : "mono", A.maxbp, sbc_frame_bytes(&A.enc), A.media ? A.media->rmtu : 0);
    if (O.kind == OP_AUDIO) op_end(1, "sound now plays on %s (all programs; bt audio off = back to this computer)", a2dp_name());
}

static int caps_codec(const uint8_t *p, int n, const uint8_t **sbc)
{
    int i = 0;
    *sbc = NULL;
    while (i + 2 <= n) {
        int cat = p[i], l = p[i + 1];
        if (i + 2 + l > n) break;
        if (cat == 0x07 && l >= 6 && (p[i + 2] >> 4) == 0 && p[i + 3] == 0x00) *sbc = p + i + 4;
        if (cat == 0x08) A.delay_ms = A.delay_ms ? A.delay_ms : 150;
        i += 2 + l;
    }
    return *sbc ? 0 : -1;
}

static void avdtp_rx(struct conn *c, const uint8_t *d, int n)
{
    int label, mtype, sig;
    uint8_t r[16];
    if (n < 2 || c != A.c) return;
    label = d[0] >> 4; mtype = d[0] & 3; sig = d[1] & 0x3F;
    if (((d[0] >> 2) & 3) != 0) return;                       /* ভাঙা (fragmented) signal — দরকার হয় না */
    if (mtype == 0) {                                         /* স্পিকারের কমান্ড */
        switch (sig) {
        case 0x01:                                            /* Discover: আমাদের একটা SBC source */
            r[0] = (uint8_t)((1 << 2) | (A.state >= A_OPEN && A.state != A_IDLE ? 0x02 : 0)); r[1] = 0x00;
            a2dp_reply(label, sig, 2, r, 2);
            break;
        case 0x02: case 0x0C:                                 /* Get (All) Capabilities */
            r[0] = 0x01; r[1] = 0; r[2] = 0x07; r[3] = 6; r[4] = 0x00; r[5] = 0x00; r[6] = 0x3A; r[7] = 0x17; r[8] = 2; r[9] = 53;
            a2dp_reply(label, sig, 2, r, 10);
            break;
        case 0x03:                                            /* Set Configuration (স্পিকার শুরু করছে) */
            if (n >= 4) {
                const uint8_t *sbc;
                if (A.state > A_SETCONF && A.state != A_IDLE) { r[0] = 0x00; r[1] = 0x13; a2dp_reply(label, sig, 3, r, 2); break; }
                if (caps_codec(d + 4, n - 4, &sbc) == 0) {
                    uint8_t cap[4];
                    cap[0] = sbc[0]; cap[1] = sbc[1]; cap[2] = sbc[2]; cap[3] = sbc[3];
                    if (a2dp_choose(cap) == 0) {
                        A.rseid = (uint8_t)(d[3] >> 2); A.remote_init = 1; A.state = A_OPEN;
                        A.maxbp = sbc[3] < A.maxbp ? sbc[3] : A.maxbp;
                        a2dp_reply(label, sig, 2, NULL, 0);
                        logf_("speaker configured the stream (SBC %d Hz)", A.rate);
                        break;
                    }
                }
                r[0] = 0x07; r[1] = 0x29;                     /* codec চলবে না */
                a2dp_reply(label, sig, 3, r, 2);
            }
            break;
        case 0x04:                                            /* Get Configuration */
            r[0] = 0x01; r[1] = 0; r[2] = 0x07; r[3] = 6; r[4] = 0; r[5] = 0; memcpy(r + 6, A.cfg, 4);
            a2dp_reply(label, sig, 2, r, 10);
            break;
        case 0x06:                                            /* Open → ও media চ্যানেল খুলবে */
            A.state = A_MEDIA;
            a2dp_reply(label, sig, 2, NULL, 0);
            break;
        case 0x07:                                            /* Start */
            a2dp_reply(label, sig, 2, NULL, 0);
            if (A.media && A.media->state == 3) a2dp_stream_begin();
            else A.state = A_START;
            break;
        case 0x09:                                            /* Suspend */
            a2dp_reply(label, sig, 2, NULL, 0);
            if (A.state == A_STREAM) { bta_ctl("off"); A.state = A_START; logf_("speaker paused the stream"); }
            break;
        case 0x08: case 0x0A:                                 /* Close / Abort */
            a2dp_reply(label, sig, 2, NULL, 0);
            if (A.state == A_STREAM) bta_ctl("off");
            A.state = A_SETCONF;
            break;
        case 0x0D:                                            /* Delay Report (১/১০ ms) */
            if (n >= 5) A.delay_ms = ((d[3] << 8) | d[4]) / 10;
            a2dp_reply(label, sig, 2, NULL, 0);
            break;
        default:
            r[0] = 0;
            a2dp_reply(label, sig, 1, NULL, 0);                /* general reject */
            break;
        }
        return;
    }
    if (sig != A.wait) return;
    if (mtype != 2) {                                         /* reject */
        char e[40];
        snprintf(e, sizeof e, "step %d, error 0x%02x", sig, n > 2 ? d[n - 1] : 0);
        if (sig == 0x02) { a2dp_get_caps_next(); return; }
        a2dp_fail("the speaker refused the sound stream (%s)", e);
        return;
    }
    switch (sig) {
    case 0x01:                                                /* Discover-এর উত্তর */
        A.nsep = (n - 2) / 2 > 8 ? 8 : (n - 2) / 2;
        memcpy(A.seps, d + 2, (size_t)A.nsep * 2);
        A.sepi = 0;
        a2dp_get_caps_next();
        break;
    case 0x02: {                                              /* Capabilities */
        const uint8_t *sbc;
        uint8_t q[12];
        if (caps_codec(d + 2, n - 2, &sbc) < 0 || a2dp_choose(sbc) < 0) { a2dp_get_caps_next(); break; }
        q[0] = (uint8_t)(A.rseid << 2); q[1] = 1 << 2;
        q[2] = 0x01; q[3] = 0;                                /* Media Transport */
        q[4] = 0x07; q[5] = 6; q[6] = 0x00; q[7] = 0x00; memcpy(q + 8, A.cfg, 4);
        A.state = A_SETCONF;
        a2dp_send(0x03, q, 12);
        break;
    }
    case 0x03:
        r[0] = (uint8_t)(A.rseid << 2);
        A.state = A_OPEN;
        a2dp_send(0x06, r, 1);
        break;
    case 0x06:
        A.state = A_MEDIA;
        A.media = l2_open(c, 0x0019);
        if (!A.media) a2dp_fail("no free L2CAP channel%s", "");
        break;
    case 0x07:
        a2dp_stream_begin();
        break;
    default:
        break;
    }
}

/* L2CAP চ্যানেল খোলা হলো (আমাদের বা স্পিকারের) */
static void a2dp_chan_open(struct conn *c, struct chan *ch)
{
    uint8_t q;
    if (c != A.c) return;
    if (ch == A.sig && A.state == A_SIGOPEN && !A.remote_init) { A.state = A_DISC; a2dp_send(0x01, NULL, 0); return; }
    if (ch == A.media) {
        if (A.remote_init) { if (A.state == A_START) a2dp_stream_begin(); return; }
        A.state = A_START;
        q = (uint8_t)(A.rseid << 2);
        a2dp_send(0x07, &q, 1);
    }
}

/* স্পিকার L2CAP PSM 0x19 খুলতে চাইছে: প্রথমটা signaling, Open-এর পরেরটা media */
static struct chan *a2dp_incoming(struct conn *c, uint16_t rcid)
{
    struct bdev *d = dev_find_addr(c->a);
    struct chan *ch;
    int i;
    if (!d || !d->paired) return NULL;
    if (A.state != A_IDLE && A.c != c) return NULL;
    if (A.state != A_IDLE && A.sig && A.state != A_MEDIA) return NULL;   /* দুজনে একসাথে শুরু — আমাদেরটা চলবে */
    for (i = 0; i < MAXCHAN; i++) if (!c->ch[i].used) break;
    if (i == MAXCHAN) return NULL;
    ch = &c->ch[i];
    memset(ch, 0, sizeof *ch);
    ch->used = 1; ch->psm = 0x19; ch->state = 2; ch->rmtu = 672; ch->rcid = rcid;
    ch->lcid = (uint16_t)(0x40 + (c->nlcid++ % 0x100));
    if (A.state == A_IDLE) { A.c = c; A.d = d; A.sig = ch; A.state = A_SETCONF; A.remote_init = 1; logf_("%s opened a sound stream", d->name); }
    else A.media = ch;
    return ch;
}

static int a2dp_streaming_on(const struct conn *c) { return A.state == A_STREAM && A.c == c; }

static int aq_room(void) { return 63 - ((aq_t - aq_h + 64) % 64); }

/* প্রতি লুপে: সময় মতো শব্দ পাঠানো */
static void a2dp_pump(void)
{
    long now = now_ms();
    int flen, k, mtu;
    uint64_t due;
    if (A.state != A_STREAM || !A.media || !A.c) return;
    flen = sbc_frame_bytes(&A.enc);
    mtu = A.media->rmtu > 1000 ? 1000 : A.media->rmtu;
    k = (mtu - 13) / flen;
    if (k > 15) k = 15;
    if (k < 1) k = 1;
    due = (uint64_t)(now - A.t0) * (uint64_t)A.rate / 1000 + (uint64_t)A.rate * 40 / 1000;
    if (due > A.sent + (uint64_t)A.rate / 2) { A.t0 = now - (long)(A.sent * 1000 / (uint64_t)A.rate); due = A.sent; }  /* অনেক পিছিয়ে — ধরার চেষ্টা নয় */
    while (A.sent + 128 <= due) {
        uint8_t pk[1100];
        int got, nfr, i, pl, need = 128 * k;
        if (A.pcmn < need) A.pcmn += bta_get(A.pcm + A.pcmn * 2, need - A.pcmn);
        nfr = A.pcmn / 128;
        if (nfr > k) nfr = k;
        if (nfr == 0) {                                       /* কেউ বাজাচ্ছে না — ঘড়ি এগিয়ে রাখা */
            A.t0 = now - (long)(A.sent * 1000 / (uint64_t)A.rate);
            break;
        }
        pl = 13 + nfr * flen;
        if (aq_room() < (pl + 4) / acl_mtu + 2) break;        /* ডঙ্গল নিতে পারছে না — পরে */
        pk[0] = 0x80; pk[1] = 0x60;
        pk[2] = (uint8_t)(A.seq >> 8); pk[3] = (uint8_t)A.seq;
        pk[4] = (uint8_t)(A.ts >> 24); pk[5] = (uint8_t)(A.ts >> 16); pk[6] = (uint8_t)(A.ts >> 8); pk[7] = (uint8_t)A.ts;
        pk[8] = 0; pk[9] = 0; pk[10] = 0; pk[11] = 1;
        pk[12] = (uint8_t)nfr;
        got = 13;
        for (i = 0; i < nfr; i++) {
            int16_t mono[128];
            const int16_t *src = A.pcm + i * 128 * 2;
            if (A.nch == 1) {
                int j;
                for (j = 0; j < 128; j++) mono[j] = (int16_t)((src[j * 2] + src[j * 2 + 1]) / 2);
                src = mono;
            }
            got += sbc_encode_frame(&A.enc, src, pk + got);
        }
        l2_send(A.c, A.media->rcid, pk, got);
        A.seq++;
        A.ts += (uint32_t)(nfr * 128);
        A.sent += (uint64_t)nfr * 128;
        A.pcmn -= nfr * 128;
        if (A.pcmn > 0) memmove(A.pcm, A.pcm + nfr * 128 * 2, (size_t)A.pcmn * 4);
        (void)got;
    }
}

static void chan_opened(struct conn *c, struct chan *ch)
{
    if (O.kind == OP_SERV && ch == sdp_ch && c == sdp_c) sdp_req(NULL, 0);
    if (ch->psm == 0x19) a2dp_chan_open(c, ch);              /* ধাপ ৩৫গ */
}

/* ---------- L2CAP signaling ---------- */
static void l2_sig(struct conn *c, const uint8_t *p, int n)
{
    while (n >= 4) {
        int code = p[0], id = p[1], len = p[2] | (p[3] << 8);
        const uint8_t *d = p + 4;
        uint8_t r[16];
        if (len + 4 > n) break;
        switch (code) {
        case 0x02:                                             /* Connection Request: শুধু AVDTP (৩৫গ), বাকি এখনো না */
            if (len >= 4) {
                int psm = d[0] | (d[1] << 8);
                struct chan *ch = psm == 0x19 ? a2dp_incoming(c, (uint16_t)(d[2] | (d[3] << 8))) : NULL;
                if (ch) {
                    r[0] = (uint8_t)ch->lcid; r[1] = (uint8_t)(ch->lcid >> 8); r[2] = d[2]; r[3] = d[3];
                    r[4] = 0; r[5] = 0; r[6] = 0; r[7] = 0;
                    sig_send(c, 0x03, id, r, 8);
                    conf_req(c, ch);
                } else {
                    r[0] = 0; r[1] = 0; r[2] = d[2]; r[3] = d[3]; r[4] = psm == 0x19 ? 0x04 : 0x02; r[5] = 0; r[6] = 0; r[7] = 0;
                    sig_send(c, 0x03, id, r, 8);
                    logf_("refused L2CAP PSM 0x%04x (%s)", psm, psm == 0x19 ? "busy or not paired" : "not supported yet");
                }
            }
            break;
        case 0x03:                                             /* Connection Response */
            if (len >= 8) {
                struct chan *ch = chan_by_l(c, (uint16_t)(d[2] | (d[3] << 8)));
                int res = d[4] | (d[5] << 8);
                if (!ch) break;
                if (res == 0) { ch->rcid = (uint16_t)(d[0] | (d[1] << 8)); ch->state = 2; conf_req(c, ch); }
                else if (res != 1) {
                    ch->used = 0;
                    if (O.kind == OP_SERV && ch == sdp_ch) { sdp_ch = NULL; op_end(0, "the device refused the SDP channel (%d)", res); }
                }
            }
            break;
        case 0x04:                                             /* Configuration Request */
            if (len >= 4) {
                struct chan *ch = chan_by_l(c, (uint16_t)(d[0] | (d[1] << 8)));
                int i = 4;
                if (!ch) { r[0] = 0; r[1] = 0; r[2] = d[0]; r[3] = d[1]; sig_send(c, 0x01, id, r, 2); break; }
                while (i + 2 <= len) {
                    int t = d[i] & 0x7F, l = d[i + 1];
                    if (t == 1 && l == 2) ch->rmtu = (uint16_t)(d[i + 2] | (d[i + 3] << 8));
                    i += 2 + l;
                }
                r[0] = (uint8_t)ch->rcid; r[1] = (uint8_t)(ch->rcid >> 8); r[2] = 0; r[3] = 0; r[4] = 0; r[5] = 0;
                sig_send(c, 0x05, id, r, 6);
                ch->cin = 1;
                if (ch->cin && ch->cout && ch->state != 3) { ch->state = 3; chan_opened(c, ch); }
            }
            break;
        case 0x05:                                             /* Configuration Response */
            if (len >= 6) {
                struct chan *ch = chan_by_l(c, (uint16_t)(d[0] | (d[1] << 8)));
                if (!ch) break;
                if ((d[4] | (d[5] << 8)) == 0) ch->cout = 1;
                else conf_req(c, ch);
                if (ch->cin && ch->cout && ch->state != 3) { ch->state = 3; chan_opened(c, ch); }
            }
            break;
        case 0x06:                                             /* Disconnection Request */
            if (len >= 4) {
                struct chan *ch = chan_by_l(c, (uint16_t)(d[0] | (d[1] << 8)));
                memcpy(r, d, 4);
                sig_send(c, 0x07, id, r, 4);
                if (ch) {
                    if (ch == sdp_ch) sdp_ch = NULL;
                    if (c == A.c && ch == A.sig) { ch->used = 0; A.sig = NULL; a2dp_reset("the speaker closed the stream"); break; }
                    if (c == A.c && ch == A.media) { if (A.state == A_STREAM) bta_ctl("off"); A.media = NULL; A.state = A_SETCONF; }
                    ch->used = 0;
                }
            }
            break;
        case 0x08:                                             /* Echo */
            sig_send(c, 0x09, id, d, len > 44 ? 44 : len);
            break;
        case 0x0A:                                             /* Information Request */
            if (len >= 2) {
                int type = d[0] | (d[1] << 8);
                r[0] = d[0]; r[1] = d[1];
                if (type == 2) { r[2] = 0; r[3] = 0; r[4] = 0x80; r[5] = 0; r[6] = 0; r[7] = 0; sig_send(c, 0x0B, id, r, 8); }
                else if (type == 3) { memset(r + 2, 0, 10); r[4] = 0x02; sig_send(c, 0x0B, id, r, 12); }
                else { r[2] = 1; r[3] = 0; sig_send(c, 0x0B, id, r, 4); }
            }
            break;
        default:
            break;
        }
        p += 4 + len; n -= 4 + len;
    }
}

static void acl_in(void)
{
    uint16_t h = (uint16_t)((pkt[1] | (pkt[2] << 8)) & 0x0FFF);
    int pb = (pkt[2] >> 4) & 3, n = pkt[3] | (pkt[4] << 8);
    struct conn *c = conn_by_h(h);
    const uint8_t *d = pkt + 5;
    if (!c || n + 5 > plen) return;
    if (pb == 0x2 || pb == 0x0) {
        if (n < 2) return;
        c->rxneed = (d[0] | (d[1] << 8)) + 4;
        c->rxn = 0;
    } else if (!c->rxneed) return;
    if (c->rxn + n > (int)sizeof c->rx || c->rxneed > (int)sizeof c->rx) { c->rxneed = 0; return; }
    memcpy(c->rx + c->rxn, d, (size_t)n);
    c->rxn += n;
    if (c->rxn >= c->rxneed) {
        int len = c->rx[0] | (c->rx[1] << 8), cid = c->rx[2] | (c->rx[3] << 8);
        c->rxneed = 0;
        if (cid == 0x0001) l2_sig(c, c->rx + 4, len);
        else {
            struct chan *ch = chan_by_l(c, (uint16_t)cid);
            if (ch && ch == sdp_ch) sdp_rx(c->rx + 4, len);
            else if (ch && ch == A.sig) avdtp_rx(c, c->rx + 4, len);     /* ধাপ ৩৫গ */
        }
    }
}

/* ---------- HCI ঘটনা ---------- */
static void conn_free(struct conn *c)
{
    if (c == sdp_c) { sdp_c = NULL; sdp_ch = NULL; }
    if (c == A.c) { A.sig = NULL; A.media = NULL; a2dp_reset("disconnected"); }   /* ধাপ ৩৫গ */
    c->used = 0;
}

static void event_in(void)
{
    const uint8_t *e = pkt + 1, *p = pkt + 3;
    int code = e[0], n = plen - 1;
    if (code == 0x0E && n >= 3) { cmd_credit = p[0]; cmd_pump(); }
    else if (code == 0x0F && n >= 4) {
        uint16_t op = (uint16_t)(p[2] | (p[3] << 8));
        cmd_credit = p[1];
        if (p[0]) {
            logf_("command %04x status %02x", op, p[0]);
            if (op == 0x0405 && O.made_conn && O.step == 1) op_end(0, "cannot connect: %s", hci_err(p[0]));
            else if (op == 0x0401 && O.kind == OP_SCAN) scan_next();
            else if (op == 0x0419 && O.kind == OP_SCAN) scan_next();
        }
        cmd_pump();
    }
    switch (code) {
    case 0x01:                                                 /* Inquiry Complete */
        if (O.kind == OP_SCAN && O.step == 1) scan_next();
        break;
    case 0x02: case 0x22: case 0x2F: case 0x3E:
        scan_event(e, n);
        break;
    case 0x07:                                                 /* Remote Name */
        if (n >= 9) {
            struct bdev *d = dev_find_addr(p + 1);
            if (d && p[0] == 0) {
                int m = n - 9 < 63 ? n - 9 : 63;
                memcpy(d->name, p + 7, (size_t)m); d->name[m] = 0;
                if (d->paired) save_devs();
            }
            if (O.kind == OP_SCAN && O.step == 3 && O.d == d) scan_next();
        }
        break;
    case 0x03:                                                 /* Connection Complete */
        if (n >= 13 && p[9] == 1) {                            /* শুধু ACL */
            uint16_t h = (uint16_t)((p[1] | (p[2] << 8)) & 0x0FFF);
            struct bdev *d = dev_find_addr(p + 3);
            if (p[0] == 0) {
                int i;
                for (i = 0; i < MAXCONN; i++) if (!C[i].used) break;
                if (i < MAXCONN) {
                    memset(&C[i], 0, sizeof C[i]);
                    C[i].used = 1; C[i].h = h; memcpy(C[i].a, p + 3, 6); C[i].enc = p[10];
                }
                if (!d) d = dev_get(p + 3, 0);
                if (d && !d->name[0]) {                        /* নাম জানা নেই — চেয়ে নেওয়া */
                    uint8_t q[10];
                    memcpy(q, d->a, 6); q[6] = d->psrm; q[7] = 0; q[8] = 0; q[9] = 0;
                    hcmd(0x01, 0x0019, q, 10);
                }
                logf_("connected handle %d", h);
                if (op_on(p + 3) && i < MAXCONN) {
                    if (O.kind == OP_SERV && !(O.d->paired && O.d->haskey)) sdp_start(&C[i]);
                    else op_auth(&C[i]);
                }
            } else if (op_on(p + 3)) op_end(0, "cannot connect: %s", hci_err(p[0]));
        }
        break;
    case 0x04:                                                 /* Connection Request */
        if (n >= 12) {
            struct bdev *d = dev_find_addr(p);
            uint8_t r[7];
            memcpy(r, p, 6);
            if ((d && d->paired) || visible) {
                if (!d) { d = dev_get(p, 0); if (d) d->cod = p[6] | (p[7] << 8) | ((uint32_t)p[8] << 16); }
                r[6] = 0x01;                                   /* ভূমিকা যেমন আছে */
                hcmd(0x01, 0x0009, r, 7);
                logf_("accepted a connection from %s", d && d->name[0] ? d->name : "a device");
            } else {
                r[6] = 0x0F;
                hcmd(0x01, 0x000A, r, 7);
            }
        }
        break;
    case 0x05:                                                 /* Disconnection Complete */
        if (n >= 6) {
            struct conn *c = conn_by_h((uint16_t)((p[1] | (p[2] << 8)) & 0x0FFF));
            if (c) {
                if (op_on(c->a)) op_end(0, "disconnected: %s", hci_err(p[3]));
                logf_("disconnected handle %d (%s)", c->h, hci_err(p[3]));
                conn_free(c);
            }
        }
        break;
    case 0x06:                                                 /* Authentication Complete */
        if (n >= 5) {
            struct conn *c = conn_by_h((uint16_t)((p[1] | (p[2] << 8)) & 0x0FFF));
            if (!c || !op_on(c->a)) break;
            if (p[0] == 0) {
                uint8_t q[3];
                c->auth = 1;
                q[0] = (uint8_t)c->h; q[1] = (uint8_t)(c->h >> 8); q[2] = 1;
                O.step = 3;
                hcmd(0x01, 0x0013, q, 3);
            } else {
                if (p[0] == 0x06 && O.d && O.d->paired) {
                    O.d->paired = 0; O.d->haskey = 0; save_devs();
                    op_end(0, "the device forgot this computer - pair again: bt pair %s", O.d->name[0] ? O.d->name : "ADDRESS");
                } else op_end(0, "pairing failed: %s", hci_err(p[0]));
            }
        }
        break;
    case 0x08:                                                 /* Encryption Change */
        if (n >= 6) {
            struct conn *c = conn_by_h((uint16_t)((p[1] | (p[2] << 8)) & 0x0FFF));
            if (!c) break;
            c->enc = p[0] == 0 && p[3];
            if (!op_on(c->a)) {
                struct bdev *d = dev_find_addr(c->a);              /* ৩৫গ: জোড়া স্পিকার নিজে এল — একটু পরে শব্দের পথ */
                if (c->enc && is_audio_dev(d) && d->paired && A.state == A_IDLE) A.start_at = now_ms() + 1500, A.d = d;
                break;
            }
            if (!c->enc) { op_end(0, "encryption failed: %s", hci_err(p[0])); break; }
            if (O.kind == OP_SERV) sdp_start(c);
            else if (O.kind == OP_AUDIO) a2dp_start(c, O.d);
            else {
                struct bdev *d = O.d;
                op_end(1, "%s %s", O.kind == OP_PAIR ? "paired and connected:" : "connected:", d->name[0] ? d->name : "the device");
                if (is_audio_dev(d)) a2dp_start(c, d);              /* ৩৫গ: স্পিকার হলে সাথে সাথে শব্দের পথ */
            }
        }
        break;
    case 0x13:                                                 /* Number Of Completed Packets */
        if (n >= 3) {
            int k, num = p[0];
            for (k = 0; k < num && 1 + k * 4 + 4 <= n - 2; k++) acl_free += p[3 + k * 4] | (p[4 + k * 4] << 8);
            if (acl_free > acl_total) acl_free = acl_total;
            acl_pump();
        }
        break;
    case 0x16:                                                 /* PIN Code Request (পুরোনো যন্ত্র) */
        if (n >= 8) {
            uint8_t r[23];
            const char *pin = op_on(p) && O.pin[0] ? O.pin : "0000";
            memset(r, 0, sizeof r);
            memcpy(r, p, 6);
            r[6] = (uint8_t)strlen(pin);
            memcpy(r + 7, pin, strlen(pin));
            if (op_on(p) || visible) {
                hcmd(0x01, 0x000D, r, 23);
                say(O.cfd, "MSG The device asked for a PIN - using %s (give another with: bt pair NAME PIN)", pin);
            } else hcmd_addr(0x000E, p);
        }
        break;
    case 0x17:                                                 /* Link Key Request */
        if (n >= 8) {
            struct bdev *d = dev_find_addr(p);
            if (d && d->paired && d->haskey && !(O.kind == OP_PAIR && O.d == d)) {
                uint8_t r[22];
                memcpy(r, p, 6); memcpy(r + 6, d->key, 16);
                hcmd(0x01, 0x000B, r, 22);
            } else hcmd_addr(0x000C, p);
        }
        break;
    case 0x18:                                                 /* Link Key Notification */
        if (n >= 25) {
            struct bdev *d = dev_find_addr(p);
            if (!d) d = dev_get(p, 0);
            if (d) {
                memcpy(d->key, p + 6, 16); d->ktype = p[22]; d->paired = 1; d->haskey = 1;
                save_devs();
                say(O.cfd, "MSG Paired - the key is saved, it will connect by itself next time");
                logf_("paired %s (key type %d)", d->name, d->ktype);
            }
        }
        break;
    case 0x31:                                                 /* IO Capability Request */
        if (n >= 8) {
            if (op_on(p) || visible) {
                uint8_t r[9];
                memcpy(r, p, 6);
                r[6] = 0x01;                                   /* DisplayYesNo */
                r[7] = 0x00;
                r[8] = 0x04;                                   /* general bonding, MITM না চাইলেও চলে */
                hcmd(0x01, 0x002B, r, 9);
            } else {
                uint8_t r[7];
                memcpy(r, p, 6); r[6] = 0x18;
                hcmd(0x01, 0x0034, r, 7);
            }
        }
        break;
    case 0x33:                                                 /* User Confirmation Request */
        if (n >= 12) {
            uint32_t v = p[6] | (p[7] << 8) | ((uint32_t)p[8] << 16) | ((uint32_t)p[9] << 24);
            if (op_on(p) || visible) {
                hcmd_addr(0x002C, p);
                say(O.cfd, "MSG If the other device shows the code %06u, accept it there", (unsigned)v);
                logf_("confirm code %06u", (unsigned)v);
            } else hcmd_addr(0x002D, p);
        }
        break;
    case 0x34:                                                 /* Passkey Request — DisplayYesNo-তে আসার কথা নয় */
        if (n >= 8) hcmd_addr(0x002F, p);
        break;
    case 0x3B:                                                 /* Passkey Notification (কিবোর্ড) */
        if (n >= 12) {
            uint32_t v = p[6] | (p[7] << 8) | ((uint32_t)p[8] << 16) | ((uint32_t)p[9] << 24);
            say(O.cfd, "MSG Type %06u on the device's keyboard, then press Enter there", (unsigned)v);
        }
        break;
    case 0x36:                                                 /* Simple Pairing Complete */
        if (n >= 9 && p[0] && op_on(p + 1)) say(O.cfd, "MSG Simple pairing: %s", hci_err(p[0]));
        break;
    default:
        break;
    }
}

/* ---------- কমান্ড (ক্লায়েন্ট থেকে) ---------- */
static void cli_cmd(int fd, char *line)
{
    char *argv[4];
    int argc = 0, ambig = 0, i;
    char *s = line;
    while (*s && argc < 4) {
        while (*s == ' ') s++;
        if (!*s) break;
        argv[argc++] = s;
        while (*s && *s != ' ') s++;
        if (*s) *s++ = 0;
    }
    if (!argc) { say(fd, "ERR empty command"); return; }
    if (!strcmp(argv[0], "ping")) { say(fd, "OK rozbtd"); return; }
    if (!strcmp(argv[0], "stop")) {
        for (i = 0; i < MAXCONN; i++) if (C[i].used) { uint8_t q[3] = { (uint8_t)C[i].h, (uint8_t)(C[i].h >> 8), 0x13 }; hcmd(0x01, 0x0006, q, 3); }
        say(fd, "OK stopping");
        logf_("stop asked");
        usleep(300000);
        exit(0);
    }
    if (hci < 0) {
        if (!strcmp(argv[0], "status")) { say(fd, "NOADAPTER"); say(fd, "OK"); return; }
        say(fd, "ERR no Bluetooth adapter - plug in the USB dongle (lsusb shows it as \"bluetooth\")");
        return;
    }
    if (!strcmp(argv[0], "status")) {
        char a[24];
        int nc = 0;
        addr_str(my_addr, a);
        say(fd, "ADAPTER %s|%s|%s|%s", a, my_name, ver_txt, maker(manuf));
        say(fd, "VISIBLE %d", visible);
        for (i = 0; i < MAXCONN; i++) if (C[i].used) {
            struct bdev *d = dev_find_addr(C[i].a);
            if (d) { dev_line(fd, d); nc++; }
        }
        if (A.state == A_STREAM) say(fd, "MSG Sound plays on %s (SBC %d Hz, bitpool %d)", a2dp_name(), A.rate, A.maxbp);
        say(fd, "OK %d connection(s)", nc);
        return;
    }
    if (!strcmp(argv[0], "info")) {
        char *p = info_txt, *q;
        while (*p) {
            q = strchr(p, '\n');
            if (q) *q = 0;
            say(fd, "MSG %s", p);
            if (!q) break;
            *q = '\n'; p = q + 1;
        }
        say(fd, "OK");
        return;
    }
    if (!strcmp(argv[0], "devices")) {
        int nd = 0;
        for (i = 0; i < MAXDEV; i++) if (D[i].used && (D[i].paired || D[i].found || conn_by_a(D[i].a))) { dev_line(fd, &D[i]); nd++; }
        say(fd, "VISIBLE %d", visible);
        say(fd, "OK %d device(s)", nd);
        return;
    }
    if (!strcmp(argv[0], "audio") && argc > 1 && !strcmp(argv[1], "off")) {     /* ধাপ ৩৫গ */
        if (A.state == A_IDLE) { say(fd, "OK sound already plays on this computer"); return; }
        if (A.state == A_STREAM && A.sig) { uint8_t q = (uint8_t)(A.rseid << 2); a2dp_send(0x09, &q, 1); }
        a2dp_reset("asked (bt audio off)");
        say(fd, "OK sound plays on this computer again");
        return;
    }
    if (!strcmp(argv[0], "visible")) {
        int on = argc > 1 && (!strcmp(argv[1], "on") || !strcmp(argv[1], "1"));
        set_visible(on);
        say(fd, "OK %s", on ? "visible to other devices for 3 minutes (as \"rozOS\")" : "not visible");
        return;
    }
    if (O.kind != OP_NONE) { say(fd, "ERR busy - another Bluetooth job is running, try again in a moment"); return; }
    if (!strcmp(argv[0], "scan")) {
        int sec = argc > 1 ? atoi(argv[1]) : 10;
        if (sec < 2) sec = 2;
        if (sec > 60) sec = 60;
        scan_start(fd, sec);
        return;
    }
    if (!strcmp(argv[0], "pair") || !strcmp(argv[0], "connect") || !strcmp(argv[0], "services") || !strcmp(argv[0], "audio") ||
        !strcmp(argv[0], "disconnect") || !strcmp(argv[0], "remove")) {
        struct bdev *d;
        if (argc < 2) { say(fd, "ERR which device? give its address or a part of its name (bt devices)"); return; }
        d = dev_lookup(argv[1], &ambig);
        if (!d) { say(fd, "ERR no device \"%s\" - run bt scan first, or give the address", argv[1]); return; }
        if (ambig) say(fd, "MSG More than one device matches \"%s\" - using %s", argv[1], d->name);
        if (d->le && strcmp(argv[0], "remove")) { say(fd, "ERR %s is a BLE device - BLE connections come in a later step", d->name); return; }
        if (!strcmp(argv[0], "disconnect")) {
            struct conn *c = conn_by_a(d->a);
            uint8_t q[3];
            if (!c) { say(fd, "OK not connected"); return; }
            q[0] = (uint8_t)c->h; q[1] = (uint8_t)(c->h >> 8); q[2] = 0x13;
            hcmd(0x01, 0x0006, q, 3);
            say(fd, "OK disconnecting %s", d->name);
            return;
        }
        if (!strcmp(argv[0], "remove")) {
            struct conn *c = conn_by_a(d->a);
            if (c) { uint8_t q[3] = { (uint8_t)c->h, (uint8_t)(c->h >> 8), 0x13 }; hcmd(0x01, 0x0006, q, 3); }
            d->paired = 0; d->haskey = 0;
            save_devs();
            say(fd, "OK forgot %s", d->name[0] ? d->name : argv[1]);
            return;
        }
        if ((!strcmp(argv[0], "connect") || !strcmp(argv[0], "audio")) && !d->paired) { say(fd, "ERR %s is not paired - run: bt pair %s", d->name[0] ? d->name : argv[1], argv[1]); return; }
        link_start(fd, !strcmp(argv[0], "pair") ? OP_PAIR : !strcmp(argv[0], "connect") ? OP_CONNECT :
                   !strcmp(argv[0], "audio") ? OP_AUDIO : OP_SERV, d,
                   argc > 2 ? argv[2] : NULL);
        return;
    }
    say(fd, "ERR unknown command \"%s\"", argv[0]);
}

/* ---------- main ---------- */
static void hci_lost(void)
{
    int i;
    if (hci >= 0) close(hci);
    hci = -1;
    for (i = 0; i < MAXCONN; i++) C[i].used = 0;
    sdp_c = NULL; sdp_ch = NULL;
    if (A.state != A_IDLE) { A.sig = A.media = NULL; A.c = NULL; a2dp_reset("adapter unplugged"); }   /* ৩৫গ */
    cq_h = cq_t = 0; aq_h = aq_t = 0; cmd_credit = 1;
    if (O.kind != OP_NONE) op_end(0, "the Bluetooth adapter was unplugged");
    logf_("adapter gone");
    hci_retry = now_ms() + 2000;
}

static void hci_try(void)
{
#ifdef HOSTTEST
    {
        struct sockaddr_un sa;
        hci = socket(AF_UNIX, SOCK_SEQPACKET, 0);
        memset(&sa, 0, sizeof sa); sa.sun_family = AF_UNIX; strcpy(sa.sun_path, "/tmp/bt-test/hci");
        if (connect(hci, (struct sockaddr *)&sa, sizeof sa) < 0) { close(hci); hci = -1; }
    }
#else
    hci = open("/dev/hci0", O_RDWR);
#endif
    if (hci < 0) { hci_retry = now_ms() + 2000; return; }
    if (!snoop) snoop_open();
    if (adapter_init() < 0) {
        logf_("adapter did not answer the start commands");
        close(hci); hci = -1;
        hci_retry = now_ms() + 5000;
    }
}

int main(void)
{
    struct sockaddr_un a;
    int i, fd = btd_connect();
    if (fd >= 0) { close(fd); fprintf(stderr, "rozbtd: already running\n"); return 0; }
    signal(SIGPIPE, SIG_IGN);
    mkdir("/var", 0755); mkdir("/var/log", 0755);
    dlog = fopen(DLOG, "a");
    lfd = socket(AF_UNIX, SOCK_STREAM, 0);
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    strcpy(a.sun_path, BTD_SOCK);
    unlink(BTD_SOCK);
    if (lfd < 0 || bind(lfd, (struct sockaddr *)&a, sizeof a) < 0 || listen(lfd, 8) < 0) {
        fprintf(stderr, "rozbtd: cannot listen on %s: %s\n", BTD_SOCK, strerror(errno));
        return 1;
    }
    for (i = 0; i < MAXCLI; i++) cl[i].fd = -1;
    O.cfd = -1;
    A.btfd = -1;
    load_devs();
    logf_("rozbtd started");
    hci_try();
    for (;;) {
        struct pollfd pf[MAXCLI + 2];
        int np = 0, to = 1000, r;
        long now = now_ms();
        pf[np].fd = lfd; pf[np].events = POLLIN; pf[np].revents = 0; np++;
        if (hci >= 0) { pf[np].fd = hci; pf[np].events = POLLIN; pf[np].revents = 0; np++; }
        for (i = 0; i < MAXCLI; i++) if (cl[i].fd >= 0) { pf[np].fd = cl[i].fd; pf[np].events = POLLIN; pf[np].revents = 0; np++; }
        if (O.kind != OP_NONE && O.deadline - now < to) to = (int)(O.deadline - now);
        if (A.state == A_STREAM && to > 8) to = 8;                  /* ধাপ ৩৫গ: শব্দ সময় মতো */
        if (A.start_at && to > 200) to = 200;
        if (to < 0) to = 0;
        r = poll(pf, (unsigned)np, to);
        now = now_ms();
        if (r > 0) {
            int k = 0;
            if (pf[k].revents & POLLIN) {
                int c = accept(lfd, NULL, NULL);
                if (c >= 0) {
                    for (i = 0; i < MAXCLI; i++) if (cl[i].fd < 0) { cl[i].fd = c; cl[i].n = 0; break; }
                    if (i == MAXCLI) { say(c, "ERR too many clients"); close(c); }
                }
            }
            k++;
            if (hci >= 0) {
                if (pf[k].revents & (POLLIN | POLLERR | POLLHUP)) {
                    int n2;
                    for (n2 = 0; n2 < 32 && hci >= 0; n2++) {
                        struct pollfd q;
                        int rr;
                        q.fd = hci; q.events = POLLIN; q.revents = 0;
                        if (n2 && poll(&q, 1, 0) <= 0) break;
                        rr = (int)read(hci, pkt, sizeof pkt);
                        if (rr <= 0) { if (rr < 0 && errno == EINTR) break; hci_lost(); break; }
                        plen = rr;
                        snoop_rec(pkt, plen, 1);
                        if (pkt[0] == 0x04 && plen >= 3) event_in();
                        else if (pkt[0] == 0x02 && plen >= 5) acl_in();
                    }
                }
                k++;
            }
            for (; k < np; k++) {
                int ci;
                if (!(pf[k].revents & (POLLIN | POLLHUP | POLLERR))) continue;
                for (ci = 0; ci < MAXCLI && cl[ci].fd != pf[k].fd; ci++) {}
                if (ci == MAXCLI) continue;
                {
                    int rr = (int)read(cl[ci].fd, cl[ci].buf + cl[ci].n, sizeof cl[ci].buf - 1 - (size_t)cl[ci].n);
                    char *nl;
                    if (rr <= 0) {
                        if (O.cfd == cl[ci].fd) O.cfd = -1;            /* কাজ চলতে থাকে, শুধু উত্তর যায় না */
                        close(cl[ci].fd); cl[ci].fd = -1;
                        continue;
                    }
                    cl[ci].n += rr;
                    cl[ci].buf[cl[ci].n] = 0;
                    while ((nl = strchr(cl[ci].buf, '\n'))) {
                        *nl = 0;
                        if (nl > cl[ci].buf && nl[-1] == '\r') nl[-1] = 0;
                        cli_cmd(cl[ci].fd, cl[ci].buf);
                        memmove(cl[ci].buf, nl + 1, strlen(nl + 1) + 1);
                        cl[ci].n = (int)strlen(cl[ci].buf);
                    }
                    if (cl[ci].n >= (int)sizeof cl[ci].buf - 1) cl[ci].n = 0;
                }
            }
        }
        if (hci < 0 && now >= hci_retry) hci_try();
        if (A.start_at && now >= A.start_at) {                      /* ধাপ ৩৫গ: ফিরে আসা স্পিকার — ও শুরু না করলে আমরা */
            A.start_at = 0;
            if (A.state == A_IDLE && A.d) { struct conn *c = conn_by_a(A.d->a); if (c && c->enc) a2dp_start(c, A.d); }
        }
        a2dp_pump();
        if (hci >= 0 && cmd_credit == 0 && now - cmd_sent_at > 3000) { cmd_credit = 1; cmd_pump(); }   /* উত্তর হারালে */
        if (visible && visible_until && now >= visible_until && hci >= 0) set_visible(0);
        if (O.kind != OP_NONE && now >= O.deadline) {
            if (O.kind == OP_SCAN) scan_next();
            else {
                if (sdp_ch && sdp_c) { l2_close(sdp_c, sdp_ch); sdp_ch = NULL; }
                op_end(0, "no answer in time (step %d)", O.step);
            }
        }
    }
}
