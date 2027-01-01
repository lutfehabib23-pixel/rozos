/* rozOS — rozbtd: Bluetooth service (ধাপ ৩৫খ)
 *
 * /dev/hci0-এর একমাত্র মালিক। কাজ: অ্যাডাপ্টার চালু করা, খোঁজা (Classic + BLE), pairing (Secure Simple
 * Pairing — Just Works / সংখ্যা মেলানো, পুরোনো যন্ত্রে PIN), link key মনে রাখা (/etc/bluetooth/devices.conf),
 * সংযোগ (ACL + authentication + encryption), জোড়া যন্ত্রের নিজে থেকে ফেরা সংযোগ নেওয়া, L2CAP-এর ভিত
 * (signaling, চ্যানেল খোলা/কনফিগ/বন্ধ, ভাঙা ACL জোড়া) আর SDP ক্লায়েন্ট (যন্ত্রের সেবার তালিকা)।
 * ক্লায়েন্ট (bt, Settings) কথা বলে Unix socket /run/rozbtd-এ — btproto.h দেখো।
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
#include <sys/random.h>
#ifndef HOSTTEST
#include <sys/ioctl.h>                          /* ৩৭ত: AVRCP-র ভলিউম (mixer) */
#include <sys/soundcard.h>
#include <sys/prctl.h>                          /* ধাপ ৪৩খ: শব্দ আগে পালা পায় */
#endif
#ifdef HOSTTEST                                 /* হোস্টে নকল controller দিয়ে পরীক্ষা (rozOS-এ নয়) */
#define BTD_SOCK "/tmp/bt-test/sock"
#define LOGPATH  "/tmp/bt-test/bt.btsnoop"
#define DLOG     "/tmp/bt-test/rozbtd.log"
#define DEVCONF  "/tmp/bt-test/devices.conf"
#endif
#include "btproto.h"
#include "sbcenc.h"                             /* ধাপ ৩৫গ: SBC এনকোডার */
#include <pwd.h>
#include <rozwm_proto.h>                        /* ধাপ ৪২দ: ডেস্কটপে কে আছে */
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

#ifdef HOSTTEST
#define MEDIA_FILE "/tmp/bt-test/media"         /* ৩৭ত */
#define MIXER_DEV  "/tmp/bt-test/mixer"
#define VOL_SAVED  "/tmp/bt-test/volume-saved"
#define PAN_DEV    "/tmp/bt-test/bnep0"         /* ৩৭ধ: হোস্টে সাধারণ ফাইল (লেখা দেখা যায়) */
#define PAN_TXDEV  "/tmp/bt-test/bnep0-tx"      /* ৩৭ধ: হোস্টে বাইরে যাওয়া ফ্রেম আলাদা FIFO থেকে (আসলে একই /dev/bnep0) */
#endif
#ifndef MEDIA_FILE
#define MEDIA_FILE "/tmp/.rozmedia"             /* ৩৭ত: play/pause/next … — rozmusic, rozplay দেখে */
#define MIXER_DEV  "/dev/mixer"
#define VOL_SAVED  "/etc/rozos-volume"           /* `volume mute`-এর একই ফাইল */
#define PAN_DEV    "/dev/bnep0"                  /* ৩৭ধ: কার্নেলের bnep0 (Bluetooth PAN) */
#endif
#ifndef LOGPATH
#define LOGPATH  "/var/log/bt.btsnoop"
#define DLOG     "/var/log/rozbtd.log"
#define DEVCONF  "/etc/bluetooth/devices.conf"
#endif
#define MAXDEV   64
#define MAXCONN  8
#define MAXCLI   8
#define MAXCHAN  6                               /* ৩৭ত: ৪ → ৬ (স্পিকারে A2DP ২ + AVRCP + SDP) */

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
    chmod(LOGPATH, 0600);                        /* ধাপ ৪২দ: এতে Bluetooth কিবোর্ডে লেখা সব কী থাকে */
    chmod(LOGPATH ".1", 0600);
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
    struct chan *hctl, *hint;                         /* ধাপ ৩৫ঙ: HID control / interrupt */
    struct chan *avc;                                 /* ধাপ ৩৭ত: AVRCP (AVCTP, PSM 0x17) */
    struct chan *hsdp;                                /* ধাপ ৩৭প: কিবোর্ডের HID descriptor আনতে SDP */
    int hint_out;                                     /* আমরা খুলছি — control-এর পরে interrupt */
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
    {   /* ৩৭ধ: BNEP-এর জন্য MTU ১৬৯১ (BNEP-এর নিয়ম — ১৫০০ বাইটের ethernet ফ্রেম + হেডার); বাকিরা আগের মতো ১০২৪ */
        int mtu = ch->psm == 0x000F ? 1691 : 1024;
        d[4] = 0x01; d[5] = 2; d[6] = (uint8_t)(mtu & 255); d[7] = (uint8_t)(mtu >> 8);
    }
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
enum { OP_NONE, OP_SCAN, OP_PAIR, OP_CONNECT, OP_SERV, OP_AUDIO, OP_SEND, OP_PAN };   /* ৩৫গ: OP_AUDIO, ৩৫ঘ: OP_SEND, ৩৭ধ: OP_PAN */
static struct op {
    int kind, cfd, step, made_conn, lerun;
    struct bdev *d;
    long deadline;
    char pin[17];
    char path[300];                                 /* ধাপ ৩৫ঘ: পাঠানোর ফাইল */
    uid_t uid;                                      /* ধাপ ৪২দ: কে পাঠাচ্ছে (তার অনুমতিতেই পড়া) */
    gid_t gid;
    int raw, rate;                                  /* ধাপ ৩৮ফ: raw = Serial Port-এ বাইট (প্রিন্টার), rate বাইট/সেকেন্ড */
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
static int sdp_find_rfcomm(const uint8_t *p, const uint8_t *end);   /* ধাপ ৩৫ঘ */
static int sdp_find_rfcomm_class(const uint8_t *p, const uint8_t *end, uint32_t want);   /* ধাপ ৩৮ফ */
static void send_start_rfcomm(struct conn *c, int chn);
static void pan_start(struct conn *c, struct bdev *d);   /* ধাপ ৩৭ধ */

static int raw_next, raw_rate_next;                 /* ধাপ ৩৮ফ: পরের OP_SEND = raw (link_start O মুছে দেয়) */

static void link_start(int fd, int kind, struct bdev *d, const char *pin)
{
    struct conn *c = conn_by_a(d->a);
    memset(&O, 0, sizeof O);
    O.kind = kind; O.cfd = fd; O.d = d; O.step = 1;
    O.raw = kind == OP_SEND && raw_next; O.rate = raw_rate_next;
    raw_next = raw_rate_next = 0;
    O.deadline = now_ms() + 40000;
    if (pin) snprintf(O.pin, sizeof O.pin, "%s", pin);
    if (kind == OP_PAIR && d->paired) {
        d->haskey = 0;                                         /* আবার pairing: পুরোনো চাবি বাদ */
        say(fd, "MSG Forgetting the old pairing first");
    }
    if (c) {
        if (kind == OP_CONNECT && c->enc) { op_end(1, "already connected to %s", d->name[0] ? d->name : "the device"); return; }
        if (kind == OP_SERV || (kind == OP_SEND && (c->enc || !d->paired))) { sdp_start(c); return; }
        if (kind == OP_AUDIO && c->enc) { a2dp_start(c, d); return; }
        if (kind == OP_PAN && c->enc) { pan_start(c, d); return; }   /* ৩৭ধ */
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

static int op_on(const uint8_t *a) { return (O.kind == OP_PAIR || O.kind == OP_CONNECT || O.kind == OP_SERV || O.kind == OP_AUDIO || O.kind == OP_SEND || O.kind == OP_PAN) && O.d && !memcmp(O.d->a, a, 6); }   /* ৩৭ধ: + OP_PAN */

/* ---------- SDP ক্লায়েন্ট ---------- */
static struct chan *sdp_ch;
static struct conn *sdp_c;
static uint16_t sdp_uuid = 0x0100;                  /* ৩৫ঘ: পাঠানোর সময় 0x1105 (Object Push) */

static void sdp_req(const uint8_t *cont, int cn)
{
    uint8_t b[64];
    int n = 0, pl;
    b[n++] = 0x06; b[n++] = (uint8_t)(O.tid >> 8); b[n++] = (uint8_t)O.tid; O.tid++;
    n += 2;                                                     /* পরে দৈর্ঘ্য */
    b[n++] = 0x35; b[n++] = 0x03; b[n++] = 0x19; b[n++] = (uint8_t)(sdp_uuid >> 8); b[n++] = (uint8_t)sdp_uuid;   /* UUID L2CAP = সব সেবা */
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
    /* ৩৮ফ: raw = সব সেবা (0x0100) চেয়ে তার মধ্যে Serial Port — JieLi-র "JL_SPP" মডিউল (YHK প্রিন্টার)
     * সরাসরি 0x1101 খুঁজলে উত্তরই দেয় না, সব সেবার তালিকা দেয় */
    sdp_uuid = O.kind == OP_SEND ? (O.raw ? 0x0100 : 0x1105) : 0x0100;
    if (!sdp_ch) op_end(0, "no free L2CAP channel");
    else if (O.kind == OP_SEND && O.raw) say(O.cfd, "MSG Looking for the serial port (SPP)...");
    else if (O.kind == OP_SEND) say(O.cfd, "MSG Looking for the file service (Object Push)...");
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
    if (O.kind == OP_SEND) {                                 /* ধাপ ৩৫ঘ */
        int chn = O.raw ? sdp_find_rfcomm_class(p, end, 0x1101) : sdp_find_rfcomm(p, end);   /* ৩৮ফ: Serial Port-এর রেকর্ড */
        struct conn *c = sdp_c;
        if (sdp_ch) { l2_close(sdp_c, sdp_ch); sdp_ch = NULL; }
        if (!chn && O.raw) { op_end(0, "%s has no serial port (SPP)", O.d && O.d->name[0] ? O.d->name : "the device"); return; }
        if (O.raw) logf_("SDP answer (%d bytes): serial port = RFCOMM channel %d", O.sdpn, chn);   /* ৩৮ফ */
        if (!chn) { op_end(0, "%s does not take files (no Object Push)", O.d && O.d->name[0] ? O.d->name : "the device"); return; }
        send_start_rfcomm(c, chn);
        return;
    }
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
    if ((O.kind != OP_SERV && O.kind != OP_SEND) || n < 5) return;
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
    if (A.c && !A.c->avc) A.c->avc = l2_open(A.c, 0x0017);   /* ৩৭ত: স্পিকার নিজে AVRCP না খুললে আমরা (ফোনের মতো) */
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

/* ---------- ধাপ ৩৫ঘ: ফোনের সাথে ফাইল — SDP server, RFCOMM, OBEX Object Push ----------
 * পাঠানো (`bt send PHONE FILE`): SDP-তে ফোনের Object Push (0x1105)-এর RFCOMM channel → L2CAP PSM 3 →
 * RFCOMM (SABM 0, PN credit flow, SABM DLCI, MSC) → OBEX CONNECT → PUT (Name, Length, Body…, End-of-Body) → DISCONNECT।
 * নেওয়া: আমাদের SDP-তে "OBEX Object Push" (RFCOMM channel 12) — জোড়া ফোন পাঠালে ~/Downloads/Bluetooth-এ,
 * প্যানেলে কয়েক মিনিট "BT: নাম" (ক্লিকে Files)। একসাথে একটা RFCOMM session। */
#define OPP_CH    12
#define RECV_DIR  "Downloads/Bluetooth"            /* ধাপ ৪২ত: নিজের home-এ */
#define PANEL_BT  "/tmp/.rozpanel/bluetooth"

/* ---- ধাপ ৪২দ: rozbtd root, কিন্তু ইউজারের ফাইল ধরে সেই ইউজার হয়েই ----
 * নইলে `bt send`-এ অন্যের (বা /etc/shadow-এর মতো) ফাইল পাঠানো যেত, আর Downloads-এ symlink রেখে root দিয়ে লেখানো যেত */
static void as_user(uid_t u, gid_t g)
{
    if (geteuid() != 0 || !u) return;
    if (setegid(g) < 0 || seteuid(u) < 0) { logf_("cannot act as user %u", (unsigned)u); exit(1); }
}
static void as_root(void)
{
    if (geteuid() == 0 || getuid() != 0) return;
    if (seteuid(0) < 0 || setegid(0) < 0) exit(1);
}
static void peer_of(int fd, uid_t *u, gid_t *g)
{
    struct ucred c;
    socklen_t l = sizeof c;
    *u = getuid(); *g = getgid();
#ifndef HOSTTEST
    *u = 65534; *g = 65534;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &c, &l) == 0) { *u = c.uid; *g = c.gid; }
#else
    (void)fd; (void)c; (void)l;
#endif
}
/* এখন ডেস্কটপে কে আছে (rozwm-এর socket-এর মালিক), তার RECV_DIR; কেউ না থাকলে root-এর (/home) */
static void desk_user(uid_t *u, gid_t *g, char *dir, size_t n)
{
    *u = getuid(); *g = getgid();
    snprintf(dir, n, "%s", roz_home(RECV_DIR));
#ifndef HOSTTEST
    {
        struct sockaddr_un a;
        struct passwd *pw;
        uid_t w; gid_t wg;
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) return;
        memset(&a, 0, sizeof a);
        a.sun_family = AF_UNIX;
        strcpy(a.sun_path, ROZWM_SOCKET);
        if (connect(fd, (struct sockaddr *)&a, sizeof a) == 0) {
            peer_of(fd, &w, &wg);
            if (w && (pw = getpwuid(w))) { *u = w; *g = pw->pw_gid; snprintf(dir, n, "%s/%s", pw->pw_dir, RECV_DIR); }
        }
        close(fd);
    }
#endif
}
static void make_dirs(const char *dir)
{
    char p[320];
    size_t i;
    snprintf(p, sizeof p, "%s", dir);
    for (i = 1; p[i]; i++) if (p[i] == '/') { p[i] = 0; mkdir(p, 0755); p[i] = '/'; }
    mkdir(p, 0755);
}

/* ---- SDP server: আমাদের একটা রেকর্ড ---- */
struct sattr { uint16_t id; uint8_t n; uint8_t v[28]; };
static const struct sattr OPP_REC[] = {
    { 0x0000, 5, { 0x0A, 0x00, 0x01, 0x00, 0x00 } },
    { 0x0001, 5, { 0x35, 0x03, 0x19, 0x11, 0x05 } },
    { 0x0004, 19, { 0x35, 0x11, 0x35, 0x03, 0x19, 0x01, 0x00, 0x35, 0x05, 0x19, 0x00, 0x03, 0x08, OPP_CH,
                    0x35, 0x03, 0x19, 0x00, 0x08 } },
    { 0x0005, 5, { 0x35, 0x03, 0x19, 0x10, 0x02 } },
    { 0x0009, 10, { 0x35, 0x08, 0x35, 0x06, 0x19, 0x11, 0x05, 0x09, 0x01, 0x02 } },
    { 0x0100, 18, { 0x25, 0x10, 'O', 'B', 'E', 'X', ' ', 'O', 'b', 'j', 'e', 'c', 't', ' ', 'P', 'u', 's', 'h' } },
    { 0x0303, 4, { 0x35, 0x02, 0x08, 0xFF } },
};
#define OPP_HANDLE 0x00010000u

/* ৩৭ত: AVRCP Target — স্পিকার/হেডফোন (Controller) আমাদের বোতাম পাঠায়। AVCTP 1.3, AVRCP 1.3, ক্যাটাগরি ১ (player) */
static const struct sattr AVR_REC[] = {
    { 0x0000, 5, { 0x0A, 0x00, 0x01, 0x00, 0x01 } },
    { 0x0001, 5, { 0x35, 0x03, 0x19, 0x11, 0x0C } },
    { 0x0004, 18, { 0x35, 0x10, 0x35, 0x06, 0x19, 0x01, 0x00, 0x09, 0x00, 0x17,
                    0x35, 0x06, 0x19, 0x00, 0x17, 0x09, 0x01, 0x03 } },
    { 0x0005, 5, { 0x35, 0x03, 0x19, 0x10, 0x02 } },
    { 0x0009, 10, { 0x35, 0x08, 0x35, 0x06, 0x19, 0x11, 0x0E, 0x09, 0x01, 0x03 } },
    { 0x0100, 14, { 0x25, 0x0C, 'A', 'V', 'R', 'C', 'P', ' ', 'T', 'a', 'r', 'g', 'e', 't' } },
    { 0x0311, 3, { 0x09, 0x00, 0x01 } },
};
/* ৩৮ম: AVRCP Controller — আমরা স্পিকারের ভলিউম বদলাই (absolute volume, AVRCP 1.4+)। AVCTP 1.4, AVRCP 1.6, ক্যাটাগরি ২ */
static const struct sattr AVRCT_REC[] = {
    { 0x0000, 5, { 0x0A, 0x00, 0x01, 0x00, 0x02 } },
    { 0x0001, 8, { 0x35, 0x06, 0x19, 0x11, 0x0E, 0x19, 0x11, 0x0F } },
    { 0x0004, 18, { 0x35, 0x10, 0x35, 0x06, 0x19, 0x01, 0x00, 0x09, 0x00, 0x17,
                    0x35, 0x06, 0x19, 0x00, 0x17, 0x09, 0x01, 0x04 } },
    { 0x0005, 5, { 0x35, 0x03, 0x19, 0x10, 0x02 } },
    { 0x0009, 10, { 0x35, 0x08, 0x35, 0x06, 0x19, 0x11, 0x0E, 0x09, 0x01, 0x06 } },
    { 0x0100, 18, { 0x25, 0x10, 'A', 'V', 'R', 'C', 'P', ' ', 'C', 'o', 'n', 't', 'r', 'o', 'l', 'l', 'e', 'r' } },
    { 0x0311, 3, { 0x09, 0x00, 0x02 } },
};
static const uint32_t OPP_UU[] = { 0x1105, 0x0100, 0x0003, 0x0008, 0x1002 };
static const uint32_t AVR_UU[] = { 0x110C, 0x0100, 0x0017, 0x1002, 0x110E };
static const uint32_t AVRCT_UU[] = { 0x110E, 0x110F, 0x0100, 0x0017, 0x1002 };   /* ৩৮ম */
static const struct srec { uint32_t handle; const struct sattr *a; int n; const uint32_t *uu; int nu; } RECS[] = {
    { OPP_HANDLE, OPP_REC, (int)(sizeof OPP_REC / sizeof OPP_REC[0]), OPP_UU, 5 },
    { 0x00010001u, AVR_REC, (int)(sizeof AVR_REC / sizeof AVR_REC[0]), AVR_UU, 5 },
    { 0x00010002u, AVRCT_REC, (int)(sizeof AVRCT_REC / sizeof AVRCT_REC[0]), AVRCT_UU, 5 },   /* ৩৮ম */
};
#define NRECS ((int)(sizeof RECS / sizeof RECS[0]))

static int uuid16_of(const uint8_t *p, uint32_t l, uint32_t *u)
{
    static const uint8_t base[12] = { 0x00, 0x00, 0x10, 0x00, 0x80, 0x00, 0x00, 0x80, 0x5F, 0x9B, 0x34, 0xFB };
    if (l == 2) { *u = (uint32_t)(p[0] << 8 | p[1]); return 0; }
    if (l == 4) { *u = de_uint(p, 4); return 0; }
    if (l == 16 && !memcmp(p + 4, base, 12)) { *u = de_uint(p, 4); return 0; }
    return -1;
}

/* pattern-এর সব UUID রেকর্ড r-এ আছে কিনা (৩৭ত: রেকর্ড অনুযায়ী) */
static int sdps_match_rec(const uint8_t *p, const uint8_t *end, int r)
{
    int t, hl, any = 0;
    uint32_t l;
    if (de_hdr(p, end, &t, &l, &hl) < 0 || t != 6) return 0;
    p += hl; end = p + l;
    while (p < end) {
        int t2, hl2, k, ok = 0;
        uint32_t l2, u;
        if (de_hdr(p, end, &t2, &l2, &hl2) < 0 || t2 != 3) return 0;
        if (uuid16_of(p + hl2, l2, &u) == 0) for (k = 0; k < RECS[r].nu; k++) if (RECS[r].uu[k] == u) ok = 1;
        if (!ok) return 0;
        any = 1;
        p += hl2 + l2;
    }
    return any;
}

/* মেলা রেকর্ডগুলোর বিট (bit r = RECS[r]) */
static int sdps_match(const uint8_t *p, const uint8_t *end)
{
    int r, m = 0;
    for (r = 0; r < NRECS; r++) if (sdps_match_rec(p, end, r)) m |= 1 << r;
    return m;
}

static int attr_wanted(const uint8_t *p, const uint8_t *end, uint16_t id)
{
    int t, hl;
    uint32_t l;
    if (de_hdr(p, end, &t, &l, &hl) < 0 || t != 6) return 0;
    p += hl; end = p + l;
    while (p < end) {
        int t2, hl2;
        uint32_t l2;
        if (de_hdr(p, end, &t2, &l2, &hl2) < 0 || t2 != 1) return 0;
        if (l2 == 2 && de_uint(p + hl2, 2) == id) return 1;
        if (l2 == 4) { uint32_t r = de_uint(p + hl2, 4); if (id >= (r >> 16) && id <= (r & 0xFFFF)) return 1; }
        p += hl2 + l2;
    }
    return 0;
}

static int attr_list(uint8_t *o, const uint8_t *ids, const uint8_t *idend, int r)   /* ৩৭ত: r = কোন রেকর্ড */
{
    int n = 0, k;
    uint8_t tmp[200];
    const struct sattr *A_ = RECS[r].a;
    for (k = 0; k < RECS[r].n; k++) {
        if (!attr_wanted(ids, idend, A_[k].id)) continue;
        tmp[n++] = 0x09; tmp[n++] = (uint8_t)(A_[k].id >> 8); tmp[n++] = (uint8_t)A_[k].id;
        memcpy(tmp + n, A_[k].v, A_[k].n); n += A_[k].n;
    }
    o[0] = 0x35; o[1] = (uint8_t)n;
    memcpy(o + 2, tmp, (size_t)n);
    return n + 2;
}

static void sdps_reply(struct conn *c, struct chan *ch, int pdu, const uint8_t *tid, const uint8_t *body, int bn,
                       int maxb, const uint8_t *cont, int cn)
{
    uint8_t r[400];
    int off = 0, part, n = 0;
    if (cn == 2) off = cont[0] << 8 | cont[1];
    if (off > bn) off = bn;
    part = bn - off;
    if (maxb > 0 && part > maxb) part = maxb;
    if (part > 300) part = 300;
    r[n++] = (uint8_t)pdu; r[n++] = tid[0]; r[n++] = tid[1]; n += 2;
    r[n++] = (uint8_t)(part >> 8); r[n++] = (uint8_t)part;
    memcpy(r + n, body + off, (size_t)part); n += part;
    if (off + part < bn) { r[n++] = 2; r[n++] = (uint8_t)((off + part) >> 8); r[n++] = (uint8_t)(off + part); }
    else r[n++] = 0;
    r[3] = (uint8_t)((n - 5) >> 8); r[4] = (uint8_t)(n - 5);
    l2_send(c, ch->rcid, r, n);
}

static void sdps_rx(struct conn *c, struct chan *ch, const uint8_t *d, int n)
{
    const uint8_t *p = d + 5, *end = d + n;
    uint8_t body[300], e[8];
    int t, hl, bn = 0, maxb, cn;
    uint32_t l;
    if (n < 5) return;
    if (d[0] == 0x06 || d[0] == 0x02) {                       /* ServiceSearch(Attribute)Request */
        int m;
        if (de_hdr(p, end, &t, &l, &hl) < 0) goto bad;
        m = sdps_match(p, end);
        p += hl + l;
        if (p + 2 > end) goto bad;
        maxb = p[0] << 8 | p[1]; p += 2;
        if (d[0] == 0x02) {                                   /* ৩৭ত: মেলা প্রতিটা রেকর্ডের handle */
            int cnt = 0, rr;
            cn = p < end ? p[0] : 0;
            for (rr = 0; rr < NRECS; rr++) {
                if (!(m & (1 << rr))) continue;
                body[4 + 4 * cnt] = (uint8_t)(RECS[rr].handle >> 24); body[5 + 4 * cnt] = (uint8_t)(RECS[rr].handle >> 16);
                body[6 + 4 * cnt] = (uint8_t)(RECS[rr].handle >> 8); body[7 + 4 * cnt] = (uint8_t)RECS[rr].handle;
                cnt++;
            }
            body[0] = 0; body[1] = (uint8_t)cnt; body[2] = 0; body[3] = (uint8_t)cnt;
            {
                uint8_t r[48];
                int k = 0;
                r[k++] = 0x03; r[k++] = d[1]; r[k++] = d[2]; r[k++] = 0; r[k++] = (uint8_t)(4 + 4 * cnt + 1);
                memcpy(r + k, body, (size_t)(4 + 4 * cnt)); k += 4 + 4 * cnt;
                r[k++] = 0;
                (void)cn; (void)maxb;
                l2_send(c, ch->rcid, r, k);
            }
            return;
        }
        if (de_hdr(p, end, &t, &l, &hl) < 0) goto bad;
        {
            const uint8_t *ids = p, *ide = p + hl + l;
            p = ide;
            cn = p < end ? p[0] : 0;
            {                                                 /* ৩৭ত: মেলা প্রতিটা রেকর্ডের attribute তালিকা */
                int rr, an = 0;
                uint8_t a[290];
                for (rr = 0; rr < NRECS; rr++) {
                    if (!(m & (1 << rr))) continue;
                    if (an + 204 > (int)sizeof a) break;
                    an += attr_list(a + an, ids, ide, rr);
                }
                if (an > 255) an = 255;                       /* (দুটো রেকর্ড মিলিয়ে ~১৮০ বাইট) */
                body[0] = 0x35; body[1] = (uint8_t)an; memcpy(body + 2, a, (size_t)an); bn = an + 2;
            }
            sdps_reply(c, ch, 0x07, d + 1, body, bn, maxb, p + 1, cn > 2 ? 0 : cn);
        }
        return;
    }
    if (d[0] == 0x04 && n >= 11) {                            /* ServiceAttributeRequest */
        uint32_t h = de_uint(p, 4);
        p += 4;
        maxb = p[0] << 8 | p[1]; p += 2;
        {                                                     /* ৩৭ত: handle → রেকর্ড */
            int rr, rec = -1;
            for (rr = 0; rr < NRECS; rr++) if (RECS[rr].handle == h) rec = rr;
            if (rec < 0) { e[0] = 0x01; e[1] = d[1]; e[2] = d[2]; e[3] = 0; e[4] = 2; e[5] = 0; e[6] = 0x02; l2_send(c, ch->rcid, e, 7); return; }
            if (de_hdr(p, end, &t, &l, &hl) < 0) goto bad;
            bn = attr_list(body, p, p + hl + l, rec);
        }
        p += hl + l;
        cn = p < end ? p[0] : 0;
        sdps_reply(c, ch, 0x05, d + 1, body, bn, maxb, p + 1, cn > 2 ? 0 : cn);
        return;
    }
bad:
    e[0] = 0x01; e[1] = d[1]; e[2] = d[2]; e[3] = 0; e[4] = 2; e[5] = 0; e[6] = 0x03;    /* Invalid request syntax */
    l2_send(c, ch->rcid, e, 7);
}

/* ---- RFCOMM ---- */
static uint8_t crctab[256];
static struct rfc {
    int state, initiator, client, dlci, mtu, cfc, txc, rxc, msc_got, msc_sent, ob, rmax, putfinal, inn, outn, notify;
    struct conn *c;
    struct chan *ch;
    struct bdev *d;
    FILE *f;
    long size, done, lastpct, notify_until, msc_wait;
    long pn_at;                                     /* ধাপ ৩৮ফ: PN পাঠানোর সময় (উত্তর না এলে PN ছাড়াই) */
    int dbg;                                        /* ধাপ ৩৮ফ: লগে লেখা ফ্রেম */
    char path[300], name[128], tmp[460], dir[300];   /* dir, uid, gid: ধাপ ৪২দ — কার ফোল্ডারে আসছে */
    uid_t uid;
    gid_t gid;
    uint8_t in[70000];
    uint8_t out[20000];
} R;

static void crc_init(void)
{
    int i, k;
    for (i = 0; i < 256; i++) {
        uint8_t c = (uint8_t)i;
        for (k = 0; k < 8; k++) c = (uint8_t)(c & 1 ? (c >> 1) ^ 0xE0 : c >> 1);
        crctab[i] = c;
    }
}

static uint8_t fcs(const uint8_t *p, int n)
{
    uint8_t c = 0xFF;
    while (n--) c = crctab[c ^ *p++];
    return (uint8_t)(0xFF - c);
}

/* cmd = 1 কমান্ড, 0 উত্তর (C/R বিট initiator অনুযায়ী) */
static void rfc_frame(int dlci, int ctrl, int cmd, const uint8_t *data, int n, int credits)
{
    uint8_t b[1100];
    int k = 0, cr = cmd ? R.initiator : !R.initiator, hl;
    if (!R.c || !R.ch || n > 1050) return;
    b[k++] = (uint8_t)((dlci << 2) | (cr << 1) | 1);
    /* ধাপ ৩৮ফ: SABM/DISC-এ P বিট, UA/DM-এ F বিট (RFCOMM/TS 07.10) — আগে বাদ ছিল; ফোন মেনে নিত, কিন্তু
     * JieLi-র মডিউল (YHK প্রিন্টার) P ছাড়া SABM-এর উত্তরই দেয় না। UIH-এ এই বিট = credit আছে। */
    b[k++] = (uint8_t)(ctrl | (credits || ctrl == 0x2F || ctrl == 0x43 || ctrl == 0x63 || ctrl == 0x0F ? 0x10 : 0));
    if (n < 128) b[k++] = (uint8_t)((n << 1) | 1);
    else { b[k++] = (uint8_t)(n << 1); b[k++] = (uint8_t)(n >> 7); }
    hl = k;
    if (credits) b[k++] = (uint8_t)credits;
    if (n) memcpy(b + k, data, (size_t)n);
    k += n;
    b[k] = fcs(b, ctrl == 0xEF ? 2 : hl);
    k++;
    if (R.client && O.raw && R.dbg < 24) {                    /* ৩৮ফ: প্রিন্টারের সাথে প্রথম কয়েকটা ফ্রেম লগে */
        char hx[60];
        int j, m = k < 16 ? k : 16;
        for (j = 0; j < m; j++) sprintf(hx + j * 3, "%02x ", b[j]);
        R.dbg++;
        logf_("RFCOMM >> %s(%d bytes)", hx, k);
    }
    l2_send(R.c, R.ch->rcid, b, k);
}

static void rfc_mcc(int type, int cmd, const uint8_t *v, int n)
{
    uint8_t b[16];
    b[0] = (uint8_t)((type << 2) | (cmd ? 2 : 0) | 1);
    b[1] = (uint8_t)((n << 1) | 1);
    memcpy(b + 2, v, (size_t)n);
    rfc_frame(0, 0xEF, 1, b, n + 2, 0);
}

static void rfc_msc(int cmd)
{
    uint8_t v[2];
    v[0] = (uint8_t)((R.dlci << 2) | 0x02 | 1);
    v[1] = 0x8D;                                              /* RTC, RTR, DV */
    rfc_mcc(0x38, cmd, v, 2);
    if (cmd) R.msc_sent = 1;
}

static void rfc_flush(void)
{
    while (R.state == 5 && R.outn > 0 && (!R.cfc || R.txc > 0) && aq_room() > 6) {
        int m = R.outn < R.mtu ? R.outn : R.mtu, give = 0;
        if (R.cfc && R.rxc < 4) { give = 10; R.rxc += 10; }
        rfc_frame(R.dlci, 0xEF, 1, R.out, m, give);
        if (R.cfc) R.txc--;
        R.outn -= m;
        memmove(R.out, R.out + m, (size_t)R.outn);
    }
}

static void rfc_write(const uint8_t *p, int n)
{
    if (R.outn + n > (int)sizeof R.out) { logf_("RFCOMM: send buffer full"); return; }
    memcpy(R.out + R.outn, p, (size_t)n);
    R.outn += n;
    rfc_flush();
}

static void panel_note(const char *text)
{
    FILE *f;
    if (mkdir("/tmp/.rozpanel", 0755) == 0) chmod("/tmp/.rozpanel", 01777);   /* ধাপ ৪২দ: ইউজারের প্রোগ্রামও এখানে লেখে */
    f = fopen(PANEL_BT ".tmp", "w");
    if (!f) return;
    fprintf(f, "text=%s\nclick=files %s\n", text, R.dir);
    fclose(f);
    rename(PANEL_BT ".tmp", PANEL_BT);
    R.notify_until = now_ms() + 180000;
}

static void rfc_reset(const char *why)
{
    if (R.f) { fclose(R.f); R.f = NULL; if (!R.client && R.tmp[0]) { as_user(R.uid, R.gid); unlink(R.tmp); as_root(); } }
    if (R.c && R.ch) l2_close(R.c, R.ch);
    if (why && R.state) logf_("RFCOMM closed: %s", why);
    {
        long nu = R.notify_until;
        memset(&R, 0, sizeof R - sizeof R.in - sizeof R.out);
        R.inn = R.outn = 0;
        R.notify_until = nu;
    }
}

static void send_fail(const char *msg)
{
    if (O.kind == OP_SEND) op_end(0, "%s", msg);
    if (R.state >= 2) { rfc_frame(R.dlci, 0x43, 1, NULL, 0, 0); rfc_frame(0, 0x43, 1, NULL, 0, 0); }
    rfc_reset(msg);
}

/* ---- OBEX ---- */
static void ob_put_next(void)
{
    uint8_t p[8200];
    int n = 3, room, chunk;
    int lim = R.rmax < (int)sizeof p ? R.rmax : (int)sizeof p;
    if (R.done == 0 && R.ob == 2) {                           /* প্রথম PUT: নাম আর মাপ */
        const unsigned char *s = (const unsigned char *)R.name;
        int hs = n, k;
        p[n++] = 0x01; n += 2;
        while (*s && n < 600) {                               /* UTF-8 → UTF-16BE */
            uint32_t u = *s++;
            if (u >= 0xF0 && s[0] && s[1] && s[2]) { u = (u & 7) << 18 | (uint32_t)(s[0] & 63) << 12 | (uint32_t)(s[1] & 63) << 6 | (s[2] & 63); s += 3; }
            else if (u >= 0xE0 && s[0] && s[1]) { u = (u & 15) << 12 | (uint32_t)(s[0] & 63) << 6 | (s[1] & 63); s += 2; }
            else if (u >= 0xC0 && s[0]) { u = (u & 31) << 6 | (s[0] & 63); s++; }
            if (u >= 0x10000) {
                u -= 0x10000;
                k = 0xD800 | (int)(u >> 10); p[n++] = (uint8_t)(k >> 8); p[n++] = (uint8_t)k;
                k = 0xDC00 | (int)(u & 0x3FF); p[n++] = (uint8_t)(k >> 8); p[n++] = (uint8_t)k;
            } else { p[n++] = (uint8_t)(u >> 8); p[n++] = (uint8_t)u; }
        }
        p[n++] = 0; p[n++] = 0;
        p[hs + 1] = (uint8_t)((n - hs) >> 8); p[hs + 2] = (uint8_t)(n - hs);
        p[n++] = 0xC3; p[n++] = (uint8_t)(R.size >> 24); p[n++] = (uint8_t)(R.size >> 16); p[n++] = (uint8_t)(R.size >> 8); p[n++] = (uint8_t)R.size;
        R.ob = 3;
    }
    room = lim - n - 3;
    if (room < 0) room = 0;
    chunk = (int)(R.size - R.done < room ? R.size - R.done : room);
    if (chunk > 0 && fread(p + n + 3, 1, (size_t)chunk, R.f) != (size_t)chunk) { send_fail("cannot read the file"); return; }
    R.putfinal = R.done + chunk >= R.size;
    p[n] = R.putfinal ? 0x49 : 0x48;
    p[n + 1] = (uint8_t)((chunk + 3) >> 8); p[n + 2] = (uint8_t)(chunk + 3);
    n += 3 + chunk;
    R.done += chunk;
    p[0] = R.putfinal ? 0x82 : 0x02; p[1] = (uint8_t)(n >> 8); p[2] = (uint8_t)n;
    rfc_write(p, n);
    {
        long pct = R.size ? R.done * 100 / R.size : 100;
        if (pct / 10 != R.lastpct / 10 || !R.done) { say(O.cfd, "MSG %ld%%  (%ld of %ld KiB)", pct, R.done / 1024, R.size / 1024); R.lastpct = pct; }
    }
    O.deadline = now_ms() + 60000;
}

static void ob_client_rx(const uint8_t *p, int n)
{
    int code = p[0];
    (void)n;
    if (R.ob == 1) {
        if (code != 0xA0 || n < 7) { send_fail("the device refused the file connection (OBEX)"); return; }
        R.rmax = p[5] << 8 | p[6];
        if (R.rmax < 255) R.rmax = 255;
        R.ob = 2;
        say(O.cfd, "MSG Sending %s (%ld KiB) - accept it on the phone", R.name, (R.size + 1023) / 1024);
        O.deadline = now_ms() + 90000;                        /* ফোনে "নেবে?" প্রশ্ন */
        ob_put_next();
        return;
    }
    if (R.ob == 3) {
        if (code == 0x90 && !R.putfinal) { ob_put_next(); return; }
        if (code == 0xA0 && R.putfinal) {
            uint8_t d[3] = { 0x81, 0x00, 0x03 };
            R.ob = 4;
            rfc_write(d, 3);
            return;
        }
        if (code == 0xC3 || code == 0xC1) send_fail("the phone said no (declined)");
        else if (code == 0xCD || code == 0xD3) send_fail("the phone has no room or cannot take it now");
        else { char m[60]; snprintf(m, sizeof m, "the phone stopped the transfer (code 0x%02X)", code); send_fail(m); }
        return;
    }
    if (R.ob == 4) {
        char m[200];
        snprintf(m, sizeof m, "sent %s to %s", R.name, R.d && R.d->name[0] ? R.d->name : "the device");
        rfc_frame(R.dlci, 0x43, 1, NULL, 0, 0);
        rfc_frame(0, 0x43, 1, NULL, 0, 0);
        if (O.kind == OP_SEND) op_end(1, "%s", m);
        rfc_reset(NULL);
    }
}

static void ob_reply(int code, const uint8_t *extra, int n)
{
    uint8_t r[16];
    r[0] = (uint8_t)code; r[1] = 0; r[2] = (uint8_t)(3 + n);
    if (n) memcpy(r + 3, extra, (size_t)n);
    rfc_write(r, 3 + n);
}

/* নামটা নিরাপদ: পথ নয়, লুকানো নয় */
static void safe_name(char *s)
{
    char *p;
    for (p = s; *p; p++) if (*p == '/' || *p == '\\' || (unsigned char)*p < 32) *p = '_';
    while (s[0] == '.') memmove(s, s + 1, strlen(s));
    if (!s[0]) strcpy(s, "received-file");
}

static void ob_server_rx(const uint8_t *p, int n)
{
    int code = p[0], i;
    if (code == 0x80) { uint8_t e[4] = { 0x10, 0x00, 0x20, 0x00 }; ob_reply(0xA0, e, 4); return; }   /* CONNECT, ৮ KiB */
    if (code == 0x81) { ob_reply(0xA0, NULL, 0); return; }
    if (code == 0xFF) {
        if (R.f) { fclose(R.f); R.f = NULL; unlink(R.tmp); logf_("the phone stopped sending %s", R.name); }
        ob_reply(0xA0, NULL, 0);
        return;
    }
    if (code != 0x02 && code != 0x82) { ob_reply(0xD1, NULL, 0); return; }
    i = 3;
    while (i < n) {
        int h = p[i], hl;
        if ((h >> 6) == 2) hl = 2;
        else if ((h >> 6) == 3) hl = 5;
        else { if (i + 3 > n) break; hl = p[i + 1] << 8 | p[i + 2]; if (hl < 3) break; }
        if (i + hl > n) break;
        if (h == 0x01 && hl > 3) {                             /* Name (UTF-16BE) → UTF-8 */
            int k, o = 0;
            for (k = i + 3; k + 1 < i + hl && o < (int)sizeof R.name - 4; k += 2) {
                uint32_t u = (uint32_t)(p[k] << 8 | p[k + 1]);
                if (!u) break;
                if (u >= 0xD800 && u < 0xDC00 && k + 3 < i + hl) { u = 0x10000 + ((u - 0xD800) << 10) + (((uint32_t)(p[k + 2] << 8 | p[k + 3])) - 0xDC00); k += 2; }
                if (u < 0x80) R.name[o++] = (char)u;
                else if (u < 0x800) { R.name[o++] = (char)(0xC0 | u >> 6); R.name[o++] = (char)(0x80 | (u & 63)); }
                else if (u < 0x10000) { R.name[o++] = (char)(0xE0 | u >> 12); R.name[o++] = (char)(0x80 | ((u >> 6) & 63)); R.name[o++] = (char)(0x80 | (u & 63)); }
                else { R.name[o++] = (char)(0xF0 | u >> 18); R.name[o++] = (char)(0x80 | ((u >> 12) & 63)); R.name[o++] = (char)(0x80 | ((u >> 6) & 63)); R.name[o++] = (char)(0x80 | (u & 63)); }
            }
            R.name[o] = 0;
            safe_name(R.name);
        } else if (h == 0xC3) R.size = (long)de_uint(p + i + 1, 4);
        else if (h == 0x48 || h == 0x49) {
            if (!R.f) {
                desk_user(&R.uid, &R.gid, R.dir, sizeof R.dir);   /* ধাপ ৪২দ */
                if (!R.name[0]) strcpy(R.name, "received-file");
                snprintf(R.tmp, sizeof R.tmp, "%s/.part-%s", R.dir, R.name);
                as_user(R.uid, R.gid);
                make_dirs(R.dir);
                R.f = fopen(R.tmp, "wb");
                as_root();
                R.done = 0;
                if (!R.f) { ob_reply(0xD0, NULL, 0); logf_("cannot write %s: %s", R.tmp, strerror(errno)); return; }
                logf_("receiving %s (%ld bytes) from %s", R.name, R.size, R.d ? R.d->name : "?");
            }
            if (hl > 3 && fwrite(p + i + 3, 1, (size_t)(hl - 3), R.f) != (size_t)(hl - 3)) {
                fclose(R.f); R.f = NULL; as_user(R.uid, R.gid); unlink(R.tmp); as_root(); ob_reply(0xCD, NULL, 0); return;   /* জায়গা নেই */
            }
            R.done += hl - 3;
        }
        i += hl;
    }
    if (code == 0x02) { ob_reply(0x90, NULL, 0); return; }
    if (R.f) {                                                /* শেষ — আসল নামে */
        char dst[500], base[128], ext[40] = "", *dot;
        int k = 2;
        struct stat st;
        fclose(R.f); R.f = NULL;
        snprintf(base, sizeof base, "%s", R.name);
        dot = strrchr(base, '.');
        if (dot && strlen(dot) < sizeof ext) { strcpy(ext, dot); *dot = 0; }
        as_user(R.uid, R.gid);
        snprintf(dst, sizeof dst, "%s/%s", R.dir, R.name);
        while (stat(dst, &st) == 0 && k < 1000) snprintf(dst, sizeof dst, "%s/%s (%d)%s", R.dir, base, k++, ext);
        rename(R.tmp, dst);
        as_root();
        R.tmp[0] = 0;
        logf_("received %s (%ld bytes)", dst, R.done);
        {
            char t[60];
            snprintf(t, sizeof t, "BT: %.36s", strrchr(dst, '/') + 1);
            panel_note(t);
        }
    }
    ob_reply(0xA0, NULL, 0);
}

static void ob_rx_stream(void)
{
    while (R.inn >= 3) {
        int len = R.in[1] << 8 | R.in[2];
        if (len < 3) { R.inn = 0; return; }
        if (R.inn < len) return;
        if (R.client) ob_client_rx(R.in, len); else ob_server_rx(R.in, len);
        if (R.inn < len) return;                              /* রিসেট হয়ে গেছে */
        R.inn -= len;
        memmove(R.in, R.in + len, (size_t)R.inn);
    }
}

/* ---- ধাপ ৩৮ফ: raw — ফাইলের বাইট সরাসরি Serial Port-এ (Bluetooth প্রিন্টার) ----
 * R.ob = 10 পাঠানো চলছে, 11 সব গেছে (শেষ হওয়ার অপেক্ষা)। হার O.rate বাইট/সেকেন্ড (প্রিন্টারের ছোট বাফার
 * উপচে না পড়ে — RFCOMM credit ছাড়াও); যন্ত্রের পাঠানো উত্তর শুধু লগে। */
static long raw_t0, raw_end_at;

static void raw_finish(void)
{
    char m[200];
    snprintf(m, sizeof m, "sent %ld bytes to %s", R.done, R.d && R.d->name[0] ? R.d->name : "the device");
    rfc_frame(R.dlci, 0x43, 1, NULL, 0, 0);
    rfc_frame(0, 0x43, 1, NULL, 0, 0);
    if (O.kind == OP_SEND) op_end(1, "%s", m);
    rfc_reset(NULL);
}

static void raw_pump(void)
{
    long now = now_ms(), allow;
    uint8_t b[512];
    if (R.ob == 11) {
        if (R.outn == 0 && now >= raw_end_at) raw_finish();
        return;
    }
    allow = (now - raw_t0) * (long)O.rate / 1000 + 512 - R.done;   /* এ পর্যন্ত যত পাঠানো চলে */
    while (allow > 0 && R.done < R.size && R.outn < 2048) {
        int m = (int)(R.size - R.done < (long)sizeof b ? R.size - R.done : (long)sizeof b);
        if (m > allow) m = (int)allow;
        if (fread(b, 1, (size_t)m, R.f) != (size_t)m) { send_fail("cannot read the file"); return; }
        rfc_write(b, m);
        R.done += m;
        allow -= m;
    }
    {
        long pct = R.size ? R.done * 100 / R.size : 100;
        if (pct / 20 != R.lastpct / 20) { say(O.cfd, "MSG %ld%%", pct); R.lastpct = pct; }
    }
    O.deadline = now + 60000;
    if (R.done >= R.size) {
        R.ob = 11;
        raw_end_at = now + 1500;                                /* শেষ বাইটগুলো যন্ত্রে পৌঁছানোর সময় */
    }
}

static void raw_start(void)
{
    R.ob = 10;
    R.lastpct = -1;
    raw_t0 = now_ms();
    if (O.rate <= 0) O.rate = 8000;
    say(O.cfd, "MSG Connected - sending %ld bytes", R.size);
    raw_pump();
}

static void ob_start_client(void)
{
    if (O.raw) { raw_start(); return; }                       /* ৩৮ফ */
    {
    uint8_t p[7] = { 0x80, 0x00, 0x07, 0x10, 0x00, 0x20, 0x00 };
    R.ob = 1;
    rfc_write(p, 7);
    }
}

static void rfc_rx(struct conn *c, struct chan *ch, const uint8_t *d, int n)
{
    int dlci, ctrl, len, hl;
    const uint8_t *p;
    if (n < 4 || c != R.c || ch != R.ch) return;
    if (R.client && O.raw && R.dbg < 24) {                    /* ৩৮ফ */
        char hx[60];
        int j, m = n < 16 ? n : 16;
        for (j = 0; j < m; j++) sprintf(hx + j * 3, "%02x ", d[j]);
        R.dbg++;
        logf_("RFCOMM << %s(%d bytes)", hx, n);
    }
    dlci = d[0] >> 2; ctrl = d[1] & ~0x10;
    if (d[2] & 1) { len = d[2] >> 1; hl = 3; } else { len = (d[2] >> 1) | (d[3] << 7); hl = 4; }
    p = d + hl;
    if (ctrl == 0xEF && (d[1] & 0x10) && dlci) { if (R.cfc) R.txc += p[0]; p++; }
    if (p + len > d + n) return;
    switch (ctrl) {
    case 0x2F:                                                /* SABM */
        if (dlci == 0) { R.state = 2; rfc_frame(0, 0x63, 0, NULL, 0, 0); }
        else if (!R.client && dlci == OPP_CH * 2) {
            R.dlci = dlci; R.state = 5;
            rfc_frame(dlci, 0x63, 0, NULL, 0, 0);
            rfc_msc(1);
            logf_("%s opened Object Push", R.d && R.d->name[0] ? R.d->name : "a device");
        } else rfc_frame(dlci, 0x1F, 0, NULL, 0, 0);          /* DM */
        break;
    case 0x63:                                                /* UA */
        if (dlci == 0 && R.state == 1) {
            uint8_t v[8];
            R.state = 3;
            v[0] = (uint8_t)R.dlci; v[1] = 0xF0; v[2] = 0; v[3] = 0;
            v[4] = (uint8_t)R.mtu; v[5] = (uint8_t)(R.mtu >> 8); v[6] = 0; v[7] = 7;
            R.rxc = 7;
            rfc_mcc(0x20, 1, v, 8);
            if (R.client) { O.step = 7; R.pn_at = now_ms(); logf_("RFCOMM: session up - asking for channel %d (PN)", R.dlci / 2); }
        } else if (dlci == R.dlci && R.state == 4) {
            R.state = 5;
            rfc_msc(1);
            R.msc_wait = now_ms() + 1000;
            if (R.client) { O.step = 9; logf_("RFCOMM: channel %d open", R.dlci / 2); }
        } else if (dlci == 0 && R.state == 6) rfc_reset(NULL);
        break;
    case 0x0F:                                                /* DM */
        if (R.client) logf_("RFCOMM: the device refused DLCI %d (state %d)", dlci, R.state);   /* ৩৮ফ */
        if (R.client) send_fail("the device refused the file channel (RFCOMM)");
        break;
    case 0x43:                                                /* DISC */
        rfc_frame(dlci, 0x63, 0, NULL, 0, 0);
        if (dlci == 0 || dlci == R.dlci) {
            if (R.client && O.kind == OP_SEND && O.raw && R.ob == 11) raw_finish();   /* ৩৮ফ: সব পাঠানো হয়ে গেছে */
            else if (R.client && O.kind == OP_SEND && R.ob != 4) send_fail("the device closed the file channel");
            else if (dlci == 0) rfc_reset(NULL);
        }
        break;
    case 0xEF:                                                /* UIH */
        if (dlci == 0 && len >= 2) {
            int type = p[0] >> 2, cmd = (p[0] >> 1) & 1, ml = p[1] >> 1;
            const uint8_t *v = p + 2;
            if (type == 0x20 && ml >= 8) {                    /* PN */
                if (cmd) {
                    uint8_t r[8];
                    int their = v[4] | v[5] << 8;
                    R.dlci = v[0] & 0x3F;
                    R.cfc = v[1] == 0xF0;
                    R.txc = v[7];
                    R.mtu = their < R.mtu ? their : R.mtu;
                    memcpy(r, v, 8);
                    r[1] = R.cfc ? 0xE0 : 0; r[4] = (uint8_t)R.mtu; r[5] = (uint8_t)(R.mtu >> 8); r[7] = 7;
                    R.rxc = 7;
                    rfc_mcc(0x20, 0, r, 8);
                } else if (R.state == 3) {
                    R.cfc = v[1] == 0xE0;
                    R.txc = v[7];
                    R.mtu = v[4] | v[5] << 8;
                    if (R.mtu < 16) R.mtu = 127;
                    R.state = 4;
                    R.pn_at = 0;
                    if (R.client) { O.step = 8; logf_("RFCOMM: PN answer (credit flow %d, credits %d, frame %d) - opening the channel", R.cfc, R.txc, R.mtu); }
                    rfc_frame(R.dlci, 0x2F, 1, NULL, 0, 0);
                }
            } else if (type == 0x38) {                         /* MSC */
                if (cmd) {
                    rfc_mcc(0x38, 0, v, ml > 2 ? 2 : ml);
                    R.msc_got = 1;
                    if (!R.msc_sent && R.dlci) rfc_msc(1);
                    if (R.client && R.state == 5 && !R.ob) ob_start_client();
                }
            } else if (cmd && type != 0x04) {
                if (type == 0x24 && ml == 1) {                 /* RPN প্রশ্ন: সাধারণ মান */
                    uint8_t r[8] = { v[0], 0x07, 0x03, 0x00, 0x00, 0x11, 0x13, 0x00 };
                    r[0] = v[0];
                    rfc_mcc(0x24, 0, r, 8);
                } else rfc_mcc(type, 0, v, ml > 8 ? 8 : ml);   /* একই মান ফেরত */
            }
        } else if (dlci == R.dlci && R.state == 5) {
            if (len > 0 && R.client && O.raw) {                /* ৩৮ফ: প্রিন্টারের উত্তর — শুধু লগে */
                if (R.cfc) R.rxc--;
                logf_("serial port: %d byte(s) from the device", len);
            } else if (len > 0) {
                if (R.inn + len > (int)sizeof R.in) { send_fail("OBEX packet too big"); return; }
                memcpy(R.in + R.inn, p, (size_t)len);
                R.inn += len;
                if (R.cfc) R.rxc--;
                ob_rx_stream();
            }
            if (R.cfc && R.state == 5 && R.rxc < 4) { R.rxc += 10; rfc_frame(R.dlci, 0xEF, 1, NULL, 0, 10); }
            rfc_flush();
        }
        break;
    default:
        break;
    }
}

/* L2CAP PSM 1 (SDP) আর 3 (RFCOMM) — ফোন খুলছে */
static struct chan *l2_incoming(struct conn *c, int psm, uint16_t rcid)
{
    struct bdev *d = dev_find_addr(c->a);
    int i;
    struct chan *ch;
    if (psm == 3) {
        if (!((d && d->paired) || visible) || R.state) return NULL;
    }
    if ((psm == 0x11 || psm == 0x13) && !(d && d->paired)) return NULL;   /* ৩৫ঙ: শুধু জোড়া HID */
    if (psm == 0x17 && !(d && d->paired)) return NULL;                    /* ৩৭ত: শুধু জোড়া যন্ত্রের AVRCP */
    for (i = 0; i < MAXCHAN; i++) if (!c->ch[i].used) break;
    if (i == MAXCHAN) return NULL;
    ch = &c->ch[i];
    memset(ch, 0, sizeof *ch);
    ch->used = 1; ch->psm = psm; ch->state = 2; ch->rmtu = 672; ch->rcid = rcid;
    ch->lcid = (uint16_t)(0x40 + (c->nlcid++ % 0x100));
    if (psm == 0x17) {                                       /* ৩৭ত: আমাদের খোলাটা তখনো না খুললে সেটা বাদ, এটা নেওয়া */
        if (c->avc && c->avc != ch && c->avc->used) l2_close(c, c->avc);
        c->avc = ch;
    }
    if (psm == 0x11) c->hctl = ch;                           /* ৩৫ঙ */
    if (psm == 0x13) c->hint = ch;
    if (psm == 3) {
        memset(&R, 0, sizeof R - sizeof R.in - sizeof R.out);
        R.inn = R.outn = 0;
        R.c = c; R.ch = ch; R.d = d; R.state = 1; R.initiator = 0; R.client = 0; R.mtu = 1000;
    }
    return ch;
}

/* পাঠানো: SDP-এ পাওয়া channel-এ RFCOMM খোলা */
static void send_start_rfcomm(struct conn *c, int chn)
{
    struct stat st;
    if (R.state) { op_end(0, "another file transfer is running"); return; }
    memset(&R, 0, sizeof R - sizeof R.in - sizeof R.out);
    R.inn = R.outn = 0;
    as_user(O.uid, O.gid);
    R.f = fopen(O.path, "rb");
    as_root();
    if (!R.f || fstat(fileno(R.f), &st) < 0 || !S_ISREG(st.st_mode)) { op_end(0, "cannot open %s", O.path); if (R.f) fclose(R.f); R.f = NULL; return; }
    R.size = (long)st.st_size;
    snprintf(R.name, sizeof R.name, "%s", strrchr(O.path, '/') ? strrchr(O.path, '/') + 1 : O.path);
    R.c = c; R.d = O.d; R.client = 1; R.initiator = 1; R.dlci = chn * 2; R.mtu = 1000; R.state = 1;
    O.step = 5;                                               /* ৩৮ফ: ধাপগুলো আলাদা নম্বরে (কোথায় আটকায়) */
    logf_("RFCOMM: opening the L2CAP channel (PSM 3) for channel %d", chn);
    R.ch = l2_open(c, 0x0003);
    if (!R.ch) { send_fail("no free L2CAP channel"); return; }
}

static void rfc_chan_opened(struct conn *c, struct chan *ch)
{
    if (c != R.c || ch != R.ch || !R.client) return;
    R.mtu = ch->rmtu > 20 && ch->rmtu - 10 < 1000 ? ch->rmtu - 10 : 1000;
    O.step = 6;
    logf_("RFCOMM: L2CAP open (their MTU %d) - starting the session", ch->rmtu);
    rfc_frame(0, 0x2F, 1, NULL, 0, 0);                        /* SABM DLCI 0 */
}

/* ধাপ ৩৮ফ: যে রেকর্ডের ServiceClassIDList-এ want আছে তার RFCOMM channel; না থাকলে প্রথম RFCOMM channel */
static int rec_rfcomm(const uint8_t *q, const uint8_t *qe, uint32_t want, int *has)
{
    int chn = 0;
    *has = 0;
    while (q < qe) {
        int t3, hl3, t4, hl4;
        uint32_t l3, l4, id;
        if (de_hdr(q, qe, &t3, &l3, &hl3) < 0) break;
        id = de_uint(q + hl3, l3);
        q += hl3 + l3;
        if (de_hdr(q, qe, &t4, &l4, &hl4) < 0) break;
        if (id == 0x0001 && t4 == 6) {                        /* ServiceClassIDList */
            const uint8_t *r = q + hl4, *re = r + l4;
            while (r < re) {
                int t5, hl5;
                uint32_t l5, u;
                if (de_hdr(r, re, &t5, &l5, &hl5) < 0) break;
                if (t5 == 3 && uuid16_of(r + hl5, l5, &u) == 0 && u == want) *has = 1;
                r += hl5 + l5;
            }
        } else if (id == 0x0004 && t4 == 6 && !chn) {         /* ProtocolDescriptorList */
            const uint8_t *r = q + hl4, *re = r + l4;
            while (r < re) {
                int t5, hl5, t6, hl6;
                uint32_t l5, l6, u;
                if (de_hdr(r, re, &t5, &l5, &hl5) < 0) break;
                if (de_hdr(r + hl5, r + hl5 + l5, &t6, &l6, &hl6) == 0 && t6 == 3 &&
                    uuid16_of(r + hl5 + hl6, l6, &u) == 0 && u == 0x0003) {
                    const uint8_t *s = r + hl5 + hl6 + l6;
                    int t7, hl7;
                    uint32_t l7;
                    if (de_hdr(s, r + hl5 + l5, &t7, &l7, &hl7) == 0 && t7 == 1) chn = (int)de_uint(s + hl7, l7);
                }
                r += hl5 + l5;
            }
        }
        q += hl4 + l4;
    }
    return chn;
}

static int sdp_find_rfcomm_class(const uint8_t *p, const uint8_t *end, uint32_t want)
{
    int t, hl, first = 0;
    uint32_t l;
    if (de_hdr(p, end, &t, &l, &hl) < 0 || t != 6) return 0;
    p += hl; end = p + l;
    while (p < end) {
        int t2, hl2, has, chn;
        uint32_t l2;
        if (de_hdr(p, end, &t2, &l2, &hl2) < 0) break;
        chn = rec_rfcomm(p + hl2, p + hl2 + l2, want, &has);
        if (chn && has) return chn;
        if (chn && !first) first = chn;
        p += hl2 + l2;
    }
    return want == 0x1101 ? first : 0;                        /* Serial Port: নাম না মিললেও একমাত্র RFCOMM চলে */
}

/* SDP উত্তর থেকে UUID-এর RFCOMM channel */
static int sdp_find_rfcomm(const uint8_t *p, const uint8_t *end)
{
    int t, hl;
    uint32_t l;
    if (de_hdr(p, end, &t, &l, &hl) < 0 || t != 6) return 0;
    p += hl; end = p + l;
    while (p < end) {                                         /* প্রতিটা রেকর্ড */
        int t2, hl2;
        uint32_t l2;
        const uint8_t *q, *qe;
        if (de_hdr(p, end, &t2, &l2, &hl2) < 0) return 0;
        q = p + hl2; qe = q + l2;
        while (q < qe) {
            int t3, hl3, t4, hl4;
            uint32_t l3, l4, id;
            if (de_hdr(q, qe, &t3, &l3, &hl3) < 0) break;
            id = de_uint(q + hl3, l3);
            q += hl3 + l3;
            if (de_hdr(q, qe, &t4, &l4, &hl4) < 0) break;
            if (id == 0x0004 && t4 == 6) {                    /* ProtocolDescriptorList */
                const uint8_t *r = q + hl4, *re = r + l4;
                while (r < re) {
                    int t5, hl5, t6, hl6;
                    uint32_t l5, l6, u;
                    if (de_hdr(r, re, &t5, &l5, &hl5) < 0) break;
                    if (de_hdr(r + hl5, r + hl5 + l5, &t6, &l6, &hl6) == 0 && t6 == 3 &&
                        uuid16_of(r + hl5 + hl6, l6, &u) == 0 && u == 0x0003) {
                        const uint8_t *s = r + hl5 + hl6 + l6;
                        int t7, hl7;
                        uint32_t l7;
                        if (de_hdr(s, r + hl5 + l5, &t7, &l7, &hl7) == 0 && t7 == 1) return (int)de_uint(s + hl7, l7);
                    }
                    r += hl5 + l5;
                }
            }
            q += hl4 + l4;
        }
        p += hl2 + l2;
    }
    return 0;
}
/* ---------- ধাপ ৩৫ঙ: Bluetooth কিবোর্ড/মাউস (HID, classic) ----------
 * L2CAP PSM 0x11 (control) আর 0x13 (interrupt)। জোড়া বাঁধার পরে আমরা দুটো খুলি; পরে যন্ত্র নিজে ফিরে এলে
 * ও-ই খোলে (শুধু জোড়া যন্ত্রের নেওয়া হয়)। control খুললেই SET_PROTOCOL boot (0x70) — তখন report ঠিক
 * USB boot-এর মতো: 0xA1 01 + ৮ বাইট কিবোর্ড, 0xA1 02 + বোতাম, x, y, [চাকা] মাউস → /dev/btinput। */
static int bti_fd = -1, hid_held;
static long hid_tick_at;

static void hid_note(const struct bdev *d) { logf_("HID: %s connected by itself", d->name); }

static int is_hid_dev(const struct bdev *d) { return d && !d->le && ((d->cod >> 8) & 0x1F) == 5; }

static void bti_put(const uint8_t *p, int n)
{
#ifdef HOSTTEST
    char hx[64];
    int i;
    for (i = 0; i < n && i < 20; i++) sprintf(hx + i * 3, "%02x ", p[i]);
    if (p[0] != 'T') logf_("btinput: %s", hx);
    (void)bti_fd;
#else
    if (bti_fd < 0) bti_fd = open("/dev/btinput", O_WRONLY);
    if (bti_fd >= 0 && write(bti_fd, p, (size_t)n) < 0) { close(bti_fd); bti_fd = -1; }
#endif
}

/* ---------- ধাপ ৩৭প: HID report mode (মিডিয়া কী) আর কিবোর্ডের আলো ----------
 * boot mode-এ শুধু সাধারণ কী আর মাউস। যন্ত্রের HID descriptor (SDP: সেবা 0x1124, attribute 0x0206) পড়ে দেখা হয়;
 * তাতে consumer page (0x0C: play/pause, ভলিউম …) থাকলে আর কিবোর্ড/মাউসের অংশ বোঝা গেলে তবেই report mode —
 * তখন report-গুলো descriptor মতো ভেঙে আগের মতোই boot রূপে /dev/btinput-এ, আর মিডিয়া কী AVRCP-র একই পথে।
 * descriptor না পেলে বা না বুঝলে আগের মতো boot mode (কিছু বদলায় না)। আলো: /dev/btinput পড়ে (কার্নেল), বদলালে
 * কিবোর্ডে output report (boot: 0xA2 + বাইট; report mode: descriptor-এর LED report)। */
#define HID_MAXF 40
struct hidfield { uint8_t id, page, var, size, count, sgn; uint16_t off, umin, umax, nus, us[16]; };
struct hidmap {
    int report, has_ids, nf, led_ok;
    struct hidfield f[HID_MAXF];
    struct hidfield led;                              /* page 8 output (LED) */
    uint8_t led_sent, cons_prev[4];
    int sdp_n;
    uint8_t sdp[3000];
};
static struct hidmap HM[MAXCONN];
static void media_cmd(const char *cmd);
static void mixer_step(int delta);

static struct hidmap *hm_of(struct conn *c) { return &HM[c - C]; }

static void hid_parse(struct hidmap *m, const uint8_t *d, int n)
{
    uint16_t off_in[256], off_out[256], us[16];
    uint32_t page = 0, size = 0, count = 0, id = 0, umin = 0, umax = 0, nus = 0;
    int32_t lmin = 0;
    int i = 0;
    memset(off_in, 0, sizeof off_in); memset(off_out, 0, sizeof off_out);
    m->nf = 0; m->has_ids = 0; m->led_ok = 0;
    while (i < n) {
        int b0 = d[i], sz = b0 & 3, type = (b0 >> 2) & 3, tag = b0 >> 4, k;
        uint32_t v = 0;
        if (b0 == 0xFE) { if (i + 1 >= n) break; i += 3 + d[i + 1]; continue; }     /* long item */
        if (sz == 3) sz = 4;
        if (i + 1 + sz > n) break;
        for (k = 0; k < sz; k++) v |= (uint32_t)d[i + 1 + k] << (8 * k);
        i += 1 + sz;
        if (type == 1) {                                         /* global */
            if (tag == 0) page = v;
            else if (tag == 1) lmin = sz == 1 ? (int8_t)v : sz == 2 ? (int16_t)v : (int32_t)v;
            else if (tag == 7) size = v;
            else if (tag == 8) { id = v & 255; m->has_ids = 1; }
            else if (tag == 9) count = v;
        } else if (type == 2) {                                  /* local */
            if (tag == 0 && nus < 16) us[nus++] = (uint16_t)v;
            else if (tag == 1) umin = v;
            else if (tag == 2) umax = v;
        } else if (type == 0 && (tag == 8 || tag == 9)) {       /* input / output */
            uint16_t *off = tag == 8 ? off_in : off_out;
            uint32_t bits = size * count;
            if (!(v & 1) && size && count && size <= 16 && count <= 255) {     /* constant নয় */
                struct hidfield f;
                memset(&f, 0, sizeof f);
                f.id = (uint8_t)id; f.page = (uint8_t)page; f.var = (v & 2) != 0; f.size = (uint8_t)size;
                f.count = (uint8_t)count; f.off = off[id]; f.umin = (uint16_t)umin; f.umax = (uint16_t)umax;
                f.sgn = lmin < 0; f.nus = (uint16_t)nus; memcpy(f.us, us, sizeof us);
                if (tag == 9 && page == 8 && f.var) { m->led = f; m->led_ok = 1; }
                else if (tag == 8 && (page == 7 || page == 0x0C || page == 9 || page == 1) && m->nf < HID_MAXF) m->f[m->nf++] = f;
            }
            off[id] = (uint16_t)(off[id] + bits);
            nus = 0; umin = umax = 0;
        } else if (type == 0) { nus = 0; umin = umax = 0; }      /* collection ইত্যাদি */
    }
}

static uint32_t hid_bits(const uint8_t *p, int n, int off, int size)
{
    uint32_t v = 0;
    int k;
    for (k = 0; k < size; k++) {
        int b = off + k;
        if (b / 8 >= n) break;
        if (p[b / 8] >> (b % 8) & 1) v |= 1u << k;
    }
    return v;
}

static uint16_t hid_usage(const struct hidfield *f, int i)
{
    if (f->nus) return f->us[i < f->nus ? i : f->nus - 1];
    return (uint16_t)(f->umin + i);
}

/* report mode-এর একটা input report → boot রূপ/মিডিয়া */
static void hid_report_in(struct conn *c, const uint8_t *d, int n)
{
    struct hidmap *m = hm_of(c);
    uint8_t kb[8], cons[4], out[9];
    int id = 0, j, i, nk = 0, kbd = 0, mouse = 0, nc = 0, mb = 0, mx = 0, my = 0, mw = 0;
    if (m->has_ids) { if (n < 1) return; id = d[0]; d++; n--; }
    memset(kb, 0, sizeof kb); memset(cons, 0, sizeof cons);
    for (j = 0; j < m->nf; j++) {
        const struct hidfield *f = &m->f[j];
        if (f->id != id) continue;
        for (i = 0; i < f->count; i++) {
            uint32_t v = hid_bits(d, n, f->off + i * f->size, f->size);
            int sv = (f->sgn && f->size < 32 && (v >> (f->size - 1) & 1)) ? (int)(v | (~0u << f->size)) : (int)v;
            uint16_t u = f->var ? hid_usage(f, i) : (uint16_t)(f->umin + v);
            if (f->page == 7) {
                kbd = 1;
                if (f->var) { if (v && u >= 0xE0 && u <= 0xE7) kb[0] |= (uint8_t)(1 << (u - 0xE0)); else if (v && u >= 4 && u < 0xE0 && nk < 6) kb[2 + nk++] = (uint8_t)u; }
                else if (v && u >= 4 && u < 0xE0 && nk < 6) kb[2 + nk++] = (uint8_t)u;
                else if (v && u >= 0xE0 && u <= 0xE7) kb[0] |= (uint8_t)(1 << (u - 0xE0));
            } else if (f->page == 0x0C) {                     /* মিডিয়া: ২৫৫-এর বেশি usage (AC Home …) বাদ */
                if (v && u && u <= 255 && nc < 4) cons[nc++] = (uint8_t)u;
            } else if (f->page == 9 && f->var) { mouse = 1; if (v && u >= 1 && u <= 3) mb |= 1 << (u - 1); }
            else if (f->page == 1 && f->var) {
                if (u == 0x30) { mx = sv; mouse = 1; } else if (u == 0x31) { my = sv; mouse = 1; } else if (u == 0x38) mw = sv;
            }
        }
    }
    if (kbd) { out[0] = 'K'; memcpy(out + 1, kb, 8); bti_put(out, 9); hid_held = nk > 0; }
    if (mouse) {
        out[0] = 'M'; out[1] = (uint8_t)mb; out[2] = (uint8_t)mx; out[3] = (uint8_t)(mx >> 8); out[4] = (uint8_t)my;
        out[5] = (uint8_t)(my >> 8); out[6] = (uint8_t)mw;
        bti_put(out, 7);
    }
    for (j = 0; j < nc; j++) {                                  /* নতুন চাপা মিডিয়া কী */
        int was = 0, u = cons[j];
        for (i = 0; i < 4; i++) if (m->cons_prev[i] == u) was = 1;
        if (was) continue;
        logf_("HID: media key 0x%02x", u);
        if (u == 0xCD || u == 0xB0) media_cmd("play");
        else if (u == 0xB1) media_cmd("pause");
        else if (u == 0xB7) media_cmd("stop");
        else if (u == 0xB5) media_cmd("next");
        else if (u == 0xB6) media_cmd("prev");
        else if (u == 0xE9) mixer_step(5);
        else if (u == 0xEA) mixer_step(-5);
        else if (u == 0xE2) mixer_step(0);
    }
    for (j = 0; j < m->nf; j++)                                 /* এই report-এ consumer থাকলে তবেই আগের অবস্থা বদলায় */
        if (m->f[j].id == id && m->f[j].page == 0x0C) { memcpy(m->cons_prev, cons, 4); break; }
}

/* কিবোর্ডের আলো: কার্নেলের অবস্থা বদলালে পাঠানো */
static uint8_t bti_leds(void)
{
    uint8_t l = 0;
#ifdef HOSTTEST
    FILE *f = fopen("/tmp/bt-test/leds", "r");
    if (f) { int v = 0; if (fscanf(f, "%d", &v) == 1) l = (uint8_t)v; fclose(f); }
#else
    if (bti_fd < 0) bti_fd = open("/dev/btinput", O_RDWR);
    if (bti_fd >= 0 && pread(bti_fd, &l, 1, 0) != 1) l = 0;
#endif
    return l;
}

static void hid_leds(struct conn *c, int force)
{
    struct hidmap *m = hm_of(c);
    uint8_t l = bti_leds(), o[8];
    int n = 0, i;
    if (!c->hint || c->hint->state != 3 || (!force && l == m->led_sent)) return;
    o[n++] = 0xA2;                                              /* DATA | Output */
    if (m->report && m->led_ok) {
        uint8_t rep[4] = { 0, 0, 0, 0 };
        if (m->has_ids) o[n++] = m->led.id;
        for (i = 0; i < m->led.count && i < 8; i++) {
            uint16_t u = m->led.var ? hid_usage(&m->led, i) : 0;
            int on = (u == 1 && (l & 1)) || (u == 2 && (l & 2)) || (u == 3 && (l & 4));
            int b = m->led.off + i * m->led.size;
            if (on && b / 8 < 4) rep[b / 8] |= (uint8_t)(1 << (b % 8));
        }
        memcpy(o + n, rep, (size_t)((m->led.off + m->led.count * m->led.size + 7) / 8 > 4 ? 4 : (m->led.off + m->led.count * m->led.size + 7) / 8));
        n += (m->led.off + m->led.count * m->led.size + 7) / 8 > 4 ? 4 : (m->led.off + m->led.count * m->led.size + 7) / 8;
    } else if (m->report) {
        return;                                                 /* report mode-এ LED report নেই */
    } else {
        o[n++] = l;                                             /* boot: বিট ০ Num, ১ Caps, ২ Scroll */
    }
    l2_send(c, c->hint->rcid, o, n);
    m->led_sent = l;
}

/* descriptor-এর SDP (ServiceSearchAttribute: 0x1124, attribute 0x0206) */
static void hid_sdp_req(struct conn *c, const uint8_t *cont, int cn)
{
    uint8_t b[40];
    int n = 0;
    b[n++] = 0x06; b[n++] = 0; b[n++] = 0x37; n += 2;
    b[n++] = 0x35; b[n++] = 0x03; b[n++] = 0x19; b[n++] = 0x11; b[n++] = 0x24;
    b[n++] = 0x04; b[n++] = 0x00;
    b[n++] = 0x35; b[n++] = 0x03; b[n++] = 0x09; b[n++] = 0x02; b[n++] = 0x06;
    b[n++] = (uint8_t)cn;
    if (cn > 0 && cn <= 16) { memcpy(b + n, cont, (size_t)cn); n += cn; }
    b[3] = (uint8_t)((n - 5) >> 8); b[4] = (uint8_t)(n - 5);
    l2_send(c, c->hsdp->rcid, b, n);
}

static void hid_sdp_rx(struct conn *c, const uint8_t *d, int n)
{
    struct hidmap *m = hm_of(c);
    int bc, cn;
    const uint8_t *p, *end, *desc = NULL;
    uint32_t dl = 0;
    if (n < 7 || d[0] != 0x07) { logf_("HID: no SDP answer for the descriptor - boot mode"); goto done; }
    bc = d[5] << 8 | d[6];
    if (7 + bc + 1 > n) goto done;
    if (m->sdp_n + bc <= (int)sizeof m->sdp) { memcpy(m->sdp + m->sdp_n, d + 7, (size_t)bc); m->sdp_n += bc; }
    cn = d[7 + bc];
    if (cn > 0 && 7 + bc + 1 + cn <= n) { hid_sdp_req(c, d + 8 + bc, cn); return; }
    /* attribute 0x0206 → sequence → sequence (0x22, string) */
    for (p = m->sdp, end = m->sdp + m->sdp_n; p + 3 < end; p++) {
        int t, hl;
        uint32_t l;
        const uint8_t *q;
        if (p[0] != 0x09 || p[1] != 0x02 || p[2] != 0x06) continue;
        q = p + 3;
        while (q < end && !de_hdr(q, end, &t, &l, &hl)) {
            if (t == 6) { q += hl; continue; }                   /* sequence-এর ভেতরে */
            if (t == 4 && l > 8) { desc = q + hl; dl = l; break; }   /* string = descriptor */
            q += hl + l;
        }
        break;
    }
    if (!desc) { logf_("HID: descriptor not found - boot mode"); goto done; }
    hid_parse(m, desc, (int)dl);
    {
        int j, cons = 0, kbm = 0;
        for (j = 0; j < m->nf; j++) { if (m->f[j].page == 0x0C) cons = 1; if (m->f[j].page == 7 || m->f[j].page == 9) kbm = 1; }
        logf_("HID: descriptor %u bytes, %d fields, media keys %s, LED report %s", dl, m->nf, cons ? "yes" : "no", m->led_ok ? "yes" : "no");
        if (cons && kbm && c->hctl) {
            uint8_t sp = 0x71;                                  /* SET_PROTOCOL: report */
            l2_send(c, c->hctl->rcid, &sp, 1);
            m->report = 1;
            logf_("HID: report mode (media keys on)");
        }
    }
done:
    if (c->hsdp) { l2_close(c, c->hsdp); c->hsdp = NULL; }
}

static void hid_start(struct conn *c)
{
    if (c->hctl) return;
    c->hctl = l2_open(c, 0x0011);
    if (!c->hctl) logf_("HID: no free L2CAP channel");
}

static void hid_chan_opened(struct conn *c, struct chan *ch)
{
    if (ch == c->hctl) {
        uint8_t sp = 0x70;                                    /* SET_PROTOCOL: boot */
        l2_send(c, ch->rcid, &sp, 1);
        if (!c->hint && c->hint_out) c->hint = l2_open(c, 0x0013);
    } else if (ch == c->hint) {
        struct bdev *d = dev_find_addr(c->a);
        struct hidmap *m = hm_of(c);
        logf_("HID: %s ready (%s)", d && d->name[0] ? d->name : "device", d ? kind_of(d) : "?");
        if (!c->hint_out && d) hid_note(d);
        memset(m, 0, sizeof *m);                              /* ৩৭প: নতুন সংযোগ — আবার boot থেকে */
        m->led_sent = 0xFF;
        hid_leds(c, 1);                                       /* ৩৭প: আলো এখনকার অবস্থায় */
        if (!c->hsdp) c->hsdp = l2_open(c, 0x0001);           /* ৩৭প: descriptor আনতে */
    } else if (ch == c->hsdp) {
        hid_sdp_req(c, NULL, 0);                              /* ৩৭প */
    }
}

static void hid_ctl_rx(struct conn *c, const uint8_t *d, int n)
{
    if (n < 1) return;
    if (d[0] == 0x15) {                                       /* HID_CONTROL: VIRTUAL_CABLE_UNPLUG */
        struct bdev *b = dev_find_addr(c->a);
        uint8_t q[3];
        if (b) { b->paired = 0; b->haskey = 0; save_devs(); logf_("HID: %s unpaired itself", b->name); }
        q[0] = (uint8_t)c->h; q[1] = (uint8_t)(c->h >> 8); q[2] = 0x13;
        hcmd(0x01, 0x0006, q, 3);
    }
    /* বাকি (HANDSHAKE 0x0X ইত্যাদি) — দরকার নেই */
}

static void hid_int_rx(struct conn *c, const uint8_t *d, int n)
{
    uint8_t m[9];
    if (n < 2 || d[0] != 0xA1) return;                        /* DATA | Input */
    if (hm_of(c)->report) { hid_report_in(c, d + 1, n - 1); hid_leds(c, 0); return; }   /* ৩৭প: report mode */
    if (d[1] == 0x01 && n >= 10) {                            /* কিবোর্ড */
        int i;
        m[0] = 'K';
        memcpy(m + 1, d + 2, 8);
        bti_put(m, 9);
        hid_held = 0;
        for (i = 4; i < 10; i++) if (d[i] >= 4) hid_held = 1;
        hid_leds(c, 0);                                       /* ৩৭প: CapsLock ইত্যাদি বদলালে আলো */
    } else if (d[1] == 0x02 && n >= 5) {                      /* মাউস */
        int dx = (int8_t)d[3], dy = (int8_t)d[4], w = n >= 6 ? (int8_t)d[5] : 0;
        m[0] = 'M'; m[1] = (uint8_t)(d[2] & 7);
        m[2] = (uint8_t)dx; m[3] = (uint8_t)(dx >> 8); m[4] = (uint8_t)dy; m[5] = (uint8_t)(dy >> 8); m[6] = (uint8_t)w;
        bti_put(m, 7);
    }
}

static void hid_lost(struct conn *c)
{
    if (c->hint) { uint8_t r = 'R'; bti_put(&r, 1); hid_held = 0; }
    c->hctl = c->hint = NULL;
    c->hsdp = NULL;                                           /* ৩৭প */
    hm_of(c)->report = 0;
}

/* ---------- ধাপ ৩৭ত: AVRCP — স্পিকার/হেডফোনের বোতাম (আমরা Target, যন্ত্র Controller) ----------
 * AVCTP (L2CAP PSM 0x17): [label<<4 | type<<2 | C/R<<1 | IPID] [PID 0x110E] তারপর AV/C: ctype, subunit, opcode, operands।
 * UNIT/SUBUNIT INFO → STABLE (panel); PASS THROUGH → ACCEPTED, চাপার মুহূর্তে (ছাড়ায় নয়) কাজ; বাকি (AVRCP 1.3-র
 * vendor dependent …) → NOT IMPLEMENTED; অন্য PID → IPID। play/pause/stop/next/prev → MEDIA_FILE-এ "ক্রম কমান্ড"
 * (rozmusic, rozplay দেখে); ভলিউম/mute → mixer (`volume`-এর মতো)। */
static unsigned media_seq;

static void media_cmd(const char *cmd)
{
    FILE *f = fopen(MEDIA_FILE ".tmp", "w");
    if (!f) return;
    fprintf(f, "%u %s\n", ++media_seq, cmd);
    fclose(f);
    rename(MEDIA_FILE ".tmp", MEDIA_FILE);
}

static void mixer_step(int delta)                    /* delta = 0: mute / unmute */
{
#ifdef HOSTTEST
    int v = 0x3232, l, r;
    FILE *f = fopen(MIXER_DEV, "r");
    if (f) { if (fscanf(f, "%d", &v) != 1) v = 0x3232; fclose(f); }
#else
    int m = open(MIXER_DEV, O_RDWR), v = 0, l, r;
    if (m < 0) return;
    if (ioctl(m, SOUND_MIXER_READ_VOLUME, &v) < 0) { close(m); return; }
#endif
    l = v & 0xFF; r = (v >> 8) & 0xFF;
    if (delta == 0) {
        if (l || r) { FILE *s = fopen(VOL_SAVED, "w"); if (s) { fprintf(s, "%d\n", v); fclose(s); } l = r = 0; }
        else {
            FILE *s = fopen(VOL_SAVED, "r");
            int old = 0x6464;
            if (s) { if (fscanf(s, "%d", &old) != 1) old = 0x6464; fclose(s); }
            l = old & 0xFF; r = (old >> 8) & 0xFF;
            if (!l && !r) l = r = 100;
        }
    } else {
        l += delta; r += delta;
        if (l < 0) l = 0;
        if (l > 100) l = 100;
        if (r < 0) r = 0;
        if (r > 100) r = 100;
    }
    v = l | (r << 8);
#ifdef HOSTTEST
    f = fopen(MIXER_DEV, "w");
    if (f) { fprintf(f, "%d\n", v); fclose(f); }
#else
    ioctl(m, SOUND_MIXER_WRITE_VOLUME, &v);
    close(m);
#endif
    logf_("AVRCP: volume %d%%", l);
}

static void avrcp_button(int op)
{
    switch (op) {
    case 0x44: media_cmd("play"); break;
    case 0x46: media_cmd("pause"); break;
    case 0x45: media_cmd("stop"); break;
    case 0x4B: media_cmd("next"); break;
    case 0x4C: media_cmd("prev"); break;
    case 0x41: mixer_step(5); break;
    case 0x42: mixer_step(-5); break;
    case 0x43: mixer_step(0); break;
    default: logf_("AVRCP: button 0x%02x (not used)", op); return;
    }
    logf_("AVRCP: button 0x%02x", op);
}

/* ---------- ধাপ ৩৮ম: AVRCP absolute volume — আমরা Controller, স্পিকার Target ----------
 * AVRCP চ্যানেল খুললে GetCapabilities (events); স্পিকারের EVENT_VOLUME_CHANGED (0x0D) থাকলে:
 *   - kernel-কে "absvol 1" (শব্দ পুরো জোরে যায়, স্পিকারই কমায় — দুবার কমানো নয়)
 *   - rozOS-এর এখনকার ভলিউম স্পিকারে (SetAbsoluteVolume, ০–১২৭) — ফোনের মতো, কম্পিউটারের ভলিউমই আসল
 *   - RegisterNotification(0x0D): স্পিকারের বোতামে বদলালে CHANGED → /dev/mixer (আবার register)
 *   - /dev/mixer প্রতি ২৫০ ms দেখা: `volume`/Settings/প্যানেলে বদলালে স্পিকারে পাঠানো
 * না থাকলে (পুরোনো স্পিকার) আগের মতোই: ভলিউম rozOS-এ, বোতাম PASS THROUGH। */
static struct { struct conn *c; int state, label, nlabel, vol; long caps_until, poll_at; } V;   /* state: 0 নেই, 1 জিজ্ঞাসা, 2 চালু */

static int vol_abs(int p) { return (p * 127 + 50) / 100; }      /* ০–১০০ → ০–১২৭ */
static int vol_pct(int a) { return (a * 100 + 63) / 127; }      /* ০–১২৭ → ০–১০০ (vol_abs-এর উল্টো, একই মান ফেরে) */

static int mixer_get(void)                           /* বাঁ চ্যানেল ০–১০০, -১ = পড়া গেল না */
{
#ifdef HOSTTEST
    int v = 0x3232;
    FILE *f = fopen(MIXER_DEV, "r");
    if (!f) return -1;
    if (fscanf(f, "%d", &v) != 1) v = 0x3232;
    fclose(f);
#else
    int m = open(MIXER_DEV, O_RDWR), v = 0;
    if (m < 0) return -1;
    if (ioctl(m, SOUND_MIXER_READ_VOLUME, &v) < 0) { close(m); return -1; }
    close(m);
#endif
    return v & 0xFF;
}

static void mixer_set(int l)                         /* দুই চ্যানেল একই */
{
    int v;
#ifndef HOSTTEST
    int m;
#endif
    if (l < 0) l = 0;
    if (l > 100) l = 100;
    v = l | (l << 8);
#ifdef HOSTTEST
    {
        FILE *f = fopen(MIXER_DEV, "w");
        if (f) { fprintf(f, "%d\n", v); fclose(f); }
    }
#else
    m = open(MIXER_DEV, O_RDWR);
    if (m < 0) return;
    ioctl(m, SOUND_MIXER_WRITE_VOLUME, &v);
    close(m);
#endif
}

static void avrcp_ct_send(int ctype, int pdu, const uint8_t *prm, int plen, int *label_out)
{
    uint8_t b[32];
    int label = V.label++ & 15;
    if (!V.c || !V.c->avc || plen > 16) return;
    b[0] = (uint8_t)(label << 4);                    /* single packet, command */
    b[1] = 0x11; b[2] = 0x0E;
    b[3] = (uint8_t)ctype;                           /* 0 CONTROL, 1 STATUS, 3 NOTIFY */
    b[4] = 0x48;                                     /* panel */
    b[5] = 0x00;                                     /* VENDOR DEPENDENT */
    b[6] = 0x00; b[7] = 0x19; b[8] = 0x58;           /* Bluetooth SIG */
    b[9] = (uint8_t)pdu; b[10] = 0;
    b[11] = (uint8_t)(plen >> 8); b[12] = (uint8_t)plen;
    if (plen) memcpy(b + 13, prm, (size_t)plen);
    l2_send(V.c, V.c->avc->rcid, b, 13 + plen);
    if (label_out) *label_out = label;
}

static void avrcp_set_volume(int pct)
{
    uint8_t a = (uint8_t)vol_abs(pct);
    avrcp_ct_send(0x00, 0x50, &a, 1, NULL);          /* SetAbsoluteVolume */
}

static void avrcp_watch_volume(void)
{
    uint8_t p[5] = { 0x0D, 0, 0, 0, 0 };             /* EVENT_VOLUME_CHANGED, interval 0 */
    avrcp_ct_send(0x03, 0x31, p, 5, &V.nlabel);       /* RegisterNotification */
}

static void avrcp_ct_off(struct conn *c, const char *why)
{
    if (!V.c || (c && V.c != c)) return;
    if (V.state == 2) { bta_ctl("absvol 0"); logf_("AVRCP: absolute volume off (%s)", why); }
    V.c = NULL;
    V.state = 0;
}

static void avrcp_ct_start(struct conn *c)
{
    uint8_t cap = 0x03;                              /* events */
    if (V.c && V.c != c) avrcp_ct_off(NULL, "another device");
    V.c = c;
    V.state = 1;
    V.caps_until = now_ms() + 4000;
    bta_ctl("absvol 0");                             /* উত্তর না আসা পর্যন্ত আগের মতো */
    avrcp_ct_send(0x01, 0x10, &cap, 1, NULL);        /* GetCapabilities */
}

/* স্পিকারের উত্তর (আমাদের কমান্ডের) */
static void avrcp_ct_resp(const uint8_t *d, int n)
{
    int rtype, pdu, plen;
    const uint8_t *p;
    if (!V.c || n < 13 || d[5] != 0x00 || d[6] != 0x00 || d[7] != 0x19 || d[8] != 0x58) return;
    rtype = d[3]; pdu = d[9];
    plen = d[11] << 8 | d[12];
    p = d + 13;
    if (plen > n - 13) plen = n - 13;
    if (pdu == 0x10 && V.state == 1) {                /* GetCapabilities */
        int i, ok = 0;
        if (rtype == 0x0C && plen >= 2 && p[0] == 0x03)
            for (i = 0; i < p[1] && 2 + i < plen; i++) if (p[2 + i] == 0x0D) ok = 1;
        if (!ok) {
            logf_("AVRCP: the speaker has no absolute volume - the volume stays in rozOS");
            V.state = 0;
            return;
        }
        V.state = 2;
        bta_ctl("absvol 1");
        V.vol = mixer_get();
        if (V.vol < 0) V.vol = 100;
        avrcp_set_volume(V.vol);
        avrcp_watch_volume();
        V.poll_at = now_ms() + 250;
        logf_("AVRCP: absolute volume on - the speaker follows rozOS (%d%%)", V.vol);
        return;
    }
    if (V.state != 2) return;
    if (pdu == 0x31 && plen >= 2 && p[0] == 0x0D) {  /* RegisterNotification: INTERIM বা CHANGED */
        int pct = vol_pct(p[1] & 0x7F);
        if (rtype == 0x0D) {                          /* স্পিকারের বোতাম */
            if (pct != V.vol) { V.vol = pct; mixer_set(pct); logf_("AVRCP: speaker volume %d%%", pct); }
            avrcp_watch_volume();                     /* CHANGED-এর পরে আবার register (নিয়ম) */
        }
        return;
    }
    if (pdu == 0x31 && (rtype == 0x0A || rtype == 0x08)) { logf_("AVRCP: the speaker does not report its volume"); return; }
    if (pdu == 0x50 && rtype == 0x09 && plen >= 1) { /* SetAbsoluteVolume ACCEPTED: আসলে কত হলো */
        int pct = vol_pct(p[0] & 0x7F);
        if (pct != V.vol && (pct - V.vol > 1 || V.vol - pct > 1)) { V.vol = pct; mixer_set(pct); }
    }
}

static void avrcp_tick(long now)
{
    int m;
    if (V.state == 1 && now >= V.caps_until) { logf_("AVRCP: no answer about absolute volume - the volume stays in rozOS"); V.state = 0; V.c = NULL; return; }
    if (V.state != 2 || now < V.poll_at) return;
    V.poll_at = now + 250;
    if (!V.c || !V.c->avc) { avrcp_ct_off(NULL, "closed"); return; }
    m = mixer_get();
    if (m >= 0 && m != V.vol) { V.vol = m; avrcp_set_volume(m); logf_("AVRCP: volume %d%% sent to the speaker", m); }
}

static void avctp_rx(struct conn *c, const uint8_t *d, int n)
{
    uint8_t r[64];
    int label, rn;
    if (n < 3 || !c->avc) return;
    label = d[0] >> 4;
    if ((d[0] & 0x02) && ((d[0] >> 2) & 3) == 0 && c == V.c && d[1] == 0x11 && d[2] == 0x0E) {   /* ৩৮ম: আমাদের কমান্ডের উত্তর */
        avrcp_ct_resp(d, n);
        return;
    }
    if ((d[0] & 0x02) || ((d[0] >> 2) & 3) != 0) return;    /* উত্তর, বা ভাঙা (একাধিক টুকরোর) packet */
    if (d[1] != 0x11 || d[2] != 0x0E) {                     /* অন্য profile — IPID */
        r[0] = (uint8_t)(label << 4 | 0x03); r[1] = d[1]; r[2] = d[2];
        l2_send(c, c->avc->rcid, r, 3);
        return;
    }
    if (n < 6) return;
    rn = n < (int)sizeof r ? n : (int)sizeof r;
    memcpy(r, d, (size_t)rn);
    r[0] = (uint8_t)(label << 4 | 0x02);
    if ((d[5] == 0x30 || d[5] == 0x31) && n >= 11) {         /* UNIT INFO / SUBUNIT INFO */
        r[3] = 0x0C; r[4] = 0xFF; r[6] = 0x07; r[7] = 0x48; r[8] = 0xFF; r[9] = 0xFF; r[10] = 0xFF;
        l2_send(c, c->avc->rcid, r, 11);
    } else if (d[5] == 0x7C && n >= 8) {                     /* PASS THROUGH */
        r[3] = 0x09;                                          /* ACCEPTED */
        l2_send(c, c->avc->rcid, r, rn);
        if (!(d[6] & 0x80)) avrcp_button(d[6] & 0x7F);
    } else {
        r[3] = 0x08;                                          /* NOT IMPLEMENTED */
        l2_send(c, c->avc->rcid, r, rn);
    }
}

/* ---------- ধাপ ৩৭ধ: PAN — ফোনের ইন্টারনেট Bluetooth দিয়ে (BNEP 1.0, PANU → ফোনের NAP) ----------
 * L2CAP PSM 0x0F (MTU ১৬৯১) → BNEP Setup Connection (আমরা PANU 0x1115, ফোন NAP 0x1116) → তারপর ethernet ফ্রেম।
 * কার্নেলের bnep0 (/dev/bnep0, wlan0-র মতো): 'U'+MAC = link up (DHCP নিজে), 'F'+ফ্রেম = ভেতরে, read = বাইরে।
 * ঠিকানা: আমাদের ethernet MAC = অ্যাডাপ্টারের BD_ADDR (বড়-প্রান্ত ক্রমে)। */
enum { P_IDLE, P_OPEN, P_SETUP, P_UP };
static struct { int state, fd, txfd; struct conn *c; struct chan *ch; struct bdev *d; long deadline; uint64_t rx, tx, drop; } P = { .fd = -1, .txfd = -1 };

static void pan_mac(const uint8_t *bd, uint8_t *mac) { int i; for (i = 0; i < 6; i++) mac[i] = bd[5 - i]; }

static void pan_down(const char *why)
{
    if (P.state == P_IDLE) return;
    if (P.fd >= 0) { uint8_t m = 'D'; if (write(P.fd, &m, 1) < 0) {} }
    if (P.state < P_UP && O.kind == OP_PAN) op_end(0, "%s", why);
    logf_("PAN: down (%s) - %llu frames in, %llu out, %llu dropped", why, (unsigned long long)P.rx, (unsigned long long)P.tx,
          (unsigned long long)P.drop);
    P.state = P_IDLE; P.c = NULL; P.ch = NULL; P.d = NULL;
}

static void pan_start(struct conn *c, struct bdev *d)
{
    if (P.state != P_IDLE && P.c == c) { op_end(1, "already using the internet of %s", d->name[0] ? d->name : "the phone"); return; }
    if (P.state != P_IDLE) pan_down("another phone was chosen");
    P.c = c; P.d = d; P.state = P_OPEN; P.rx = P.tx = P.drop = 0;
    P.ch = l2_open(c, 0x000F);
    if (!P.ch) { P.state = P_IDLE; op_end(0, "no free L2CAP channel"); return; }
    P.deadline = now_ms() + 15000;
    if (O.kind == OP_PAN) say(O.cfd, "MSG Asking %s for its internet (PAN)...", d->name[0] ? d->name : "the phone");
}

static void pan_chan_open(struct conn *c, struct chan *ch)
{
    static const uint8_t setup[7] = { 0x01, 0x01, 0x02, 0x11, 0x16, 0x11, 0x15 };   /* control, setup req, UUID16 NAP ← PANU */
    if (c != P.c || ch != P.ch) return;
    if (ch->rmtu && ch->rmtu < 1691) logf_("PAN: the phone's L2CAP MTU is only %d (BNEP needs 1691)", ch->rmtu);
    P.state = P_SETUP;
    l2_send(c, ch->rcid, setup, 7);
}

static void bnep_ctl_reply(struct conn *c, uint8_t type, uint16_t code)
{
    uint8_t r[4] = { 0x01, type, (uint8_t)(code >> 8), (uint8_t)code };
    l2_send(c, P.ch->rcid, r, 4);
}

static void bnep_rx(struct conn *c, const uint8_t *d, int n)
{
    int type, ext, off, k;
    uint8_t f[1 + 14 + 1600], me[6], peer[6];
    if (n < 1 || !P.ch) return;
    type = d[0] & 0x7F; ext = d[0] & 0x80;
    pan_mac(my_addr, me);
    pan_mac(c->a, peer);
    if (type == 0x01) {                                    /* control */
        int ctl = n >= 2 ? d[1] : -1;
        if (ctl == 0x02 && n >= 4) {                       /* setup connection response */
            int code = d[2] << 8 | d[3];
            if (code != 0) { pan_down(code == 4 ? "the phone did not allow the connection (tethering off?)" : "the phone refused BNEP setup"); return; }
            if (P.state == P_UP) return;
            P.fd = P.fd >= 0 ? P.fd : open(PAN_DEV, O_RDWR | O_CREAT, 0600);
            if (P.fd < 0) { pan_down("no " PAN_DEV " (old kernel?)"); return; }
#ifdef PAN_TXDEV
            if (P.txfd < 0) P.txfd = open(PAN_TXDEV, O_RDWR | O_NONBLOCK);
#else
            P.txfd = P.fd;                                 /* rozOS-এ একই /dev/bnep0 — read = বাইরে যাওয়া ফ্রেম */
#endif
            f[0] = 'U'; memcpy(f + 1, me, 6);
            if (write(P.fd, f, 7) != 7) logf_("PAN: link up write failed");
            P.state = P_UP;
            logf_("PAN: connected to %s - bnep0 up, DHCP starts", P.d && P.d->name[0] ? P.d->name : "the phone");
            if (O.kind == OP_PAN) op_end(1, "internet through %s (Bluetooth PAN) - bnep0 is getting an address (ifconfig)",
                                         P.d && P.d->name[0] ? P.d->name : "the phone");
        } else if (ctl == 0x01) bnep_ctl_reply(c, 0x02, 0x0004);   /* কেউ আমাদের NAP ভাবলে: "অনুমতি নেই" */
        else if (ctl == 0x03) bnep_ctl_reply(c, 0x04, 0x0000);     /* filter (net type) — ঠিক আছে */
        else if (ctl == 0x05) bnep_ctl_reply(c, 0x06, 0x0000);     /* filter (multicast) — ঠিক আছে */
        else if (ctl != 0x04 && ctl != 0x06 && ctl != 0x00) {      /* না-বোঝা */
            uint8_t r[3] = { 0x01, 0x00, (uint8_t)ctl };
            l2_send(c, P.ch->rcid, r, 3);
        }
        return;
    }
    if (P.state != P_UP) return;
    /* ethernet: 0 = সাধারণ (dst src proto), 2 = শুধু proto (dst = আমরা, src = ফোন), 3 = src proto, 4 = dst proto */
    if (type == 0x00 && n >= 15) { memcpy(f + 1, d + 1, 12); memcpy(f + 13, d + 13, 2); off = 15; }
    else if (type == 0x02 && n >= 3) { memcpy(f + 1, me, 6); memcpy(f + 7, peer, 6); memcpy(f + 13, d + 1, 2); off = 3; }
    else if (type == 0x03 && n >= 9) { memcpy(f + 1, me, 6); memcpy(f + 7, d + 1, 6); memcpy(f + 13, d + 7, 2); off = 9; }
    else if (type == 0x04 && n >= 9) { memcpy(f + 1, d + 1, 6); memcpy(f + 7, peer, 6); memcpy(f + 13, d + 7, 2); off = 9; }
    else return;
    while (ext && off + 2 <= n) {                          /* extension header — বাদ */
        ext = d[off] & 0x80;
        off += 2 + d[off + 1];
    }
    if (off > n || n - off > 1500) { P.drop++; return; }
    k = n - off;
    f[0] = 'F';
    memcpy(f + 15, d + off, (size_t)k);
    if (P.fd >= 0 && write(P.fd, f, (size_t)(15 + k)) == 15 + k) P.rx++; else P.drop++;
}

/* bnep0 থেকে বাইরে যাওয়া ফ্রেম → ফোনে (ACL সারিতে জায়গা না থাকলে বাদ — TCP আবার পাঠায়) */
static void pan_tx(void)
{
    uint8_t e[1600], b[1700], me[6], peer[6];
    int n, k;
    while (P.state == P_UP && P.txfd >= 0) {
        struct pollfd q;
        q.fd = P.txfd; q.events = POLLIN; q.revents = 0;
        if (poll(&q, 1, 0) <= 0 || !(q.revents & POLLIN)) break;
        n = (int)read(P.txfd, e, sizeof e);
        if (n < 14) break;
        if ((aq_h - aq_t - 1 + 64) % 64 < 3) { P.drop++; continue; }
        pan_mac(my_addr, me);
        pan_mac(P.c->a, peer);
        if (!memcmp(e, peer, 6) && !memcmp(e + 6, me, 6)) {   /* compressed: শুধু proto */
            b[0] = 0x02; memcpy(b + 1, e + 12, (size_t)(n - 12)); k = 1 + n - 12;
        } else {
            b[0] = 0x00; memcpy(b + 1, e, (size_t)n); k = 1 + n;
        }
        l2_send(P.c, P.ch->rcid, b, k);
        P.tx++;
    }
}

static void chan_opened(struct conn *c, struct chan *ch)
{
    if (ch->psm == 0x17 && ch == c->avc) {                    /* ধাপ ৩৭ত */
        struct bdev *d = dev_find_addr(c->a);
        logf_("AVRCP: buttons of %s connected", d && d->name[0] ? d->name : "the device");
        avrcp_ct_start(c);                                    /* ৩৮ম: absolute volume আছে কি */
    }
    if (ch->psm == 3) rfc_chan_opened(c, ch);                /* ধাপ ৩৫ঘ */
    if (ch->psm == 0x11 || ch->psm == 0x13) hid_chan_opened(c, ch);   /* ধাপ ৩৫ঙ */
    if (ch->psm == 1 && ch == c->hsdp) hid_chan_opened(c, ch);         /* ধাপ ৩৭প: descriptor-এর SDP */
    if ((O.kind == OP_SERV || O.kind == OP_SEND) && ch == sdp_ch && c == sdp_c) sdp_req(NULL, 0);
    if (ch->psm == 0x19) a2dp_chan_open(c, ch);              /* ধাপ ৩৫গ */
    if (ch->psm == 0x000F) pan_chan_open(c, ch);             /* ধাপ ৩৭ধ */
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
                struct chan *ch = psm == 0x19 ? a2dp_incoming(c, (uint16_t)(d[2] | (d[3] << 8))) :
                                  psm == 1 || psm == 3 || psm == 0x11 || psm == 0x13 || psm == 0x17 ?   /* ৩৭ত: AVRCP */
                                  l2_incoming(c, psm, (uint16_t)(d[2] | (d[3] << 8))) : NULL;   /* ৩৫ঘ, ৩৫ঙ: HID */
                if (ch) {
                    r[0] = (uint8_t)ch->lcid; r[1] = (uint8_t)(ch->lcid >> 8); r[2] = d[2]; r[3] = d[3];
                    r[4] = 0; r[5] = 0; r[6] = 0; r[7] = 0;
                    sig_send(c, 0x03, id, r, 8);
                    conf_req(c, ch);
                } else {
                    r[0] = 0; r[1] = 0; r[2] = d[2]; r[3] = d[3]; r[4] = psm == 0x19 || psm == 3 ? 0x04 : 0x02; r[5] = 0; r[6] = 0; r[7] = 0;
                    sig_send(c, 0x03, id, r, 8);
                    logf_("refused L2CAP PSM 0x%04x (%s)", psm, psm == 0x19 || psm == 3 || psm == 0x11 || psm == 0x13 || psm == 0x17 ? "busy or not paired" : "not supported yet");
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
                    if (ch == c->avc) { c->avc = NULL; avrcp_ct_off(c, "refused"); }   /* ৩৭ত: যন্ত্র AVRCP নিল না; ৩৮ম */
                    if (ch == c->hsdp) c->hsdp = NULL;            /* ৩৭প: SDP নেই — boot mode-ই থাকে */
                    if (ch == P.ch && c == P.c) { P.ch = NULL; pan_down(res == 3 ? "the phone said no (security) - is it paired and is tethering on?" : "the phone did not open PAN - turn on Bluetooth tethering"); }   /* ৩৭ধ */
                    if ((O.kind == OP_SERV || O.kind == OP_SEND) && ch == sdp_ch) { sdp_ch = NULL; op_end(0, "the device refused the SDP channel (%d)", res); }
                    if (ch == R.ch && c == R.c && R.client) {     /* ৩৮ফ: RFCOMM-এর L2CAP নিল না */
                        char m[80];
                        R.ch = NULL;
                        logf_("RFCOMM: the device refused L2CAP PSM 3 (result %d)", res);
                        snprintf(m, sizeof m, "the device refused the serial connection (L2CAP result %d)", res);
                        send_fail(m);
                    }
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
                    if (ch == c->avc) { c->avc = NULL; avrcp_ct_off(c, "the speaker closed it"); }   /* ৩৭ত; ৩৮ম */
                    if (ch == c->hsdp) c->hsdp = NULL;            /* ৩৭প */
                    if (ch == P.ch && c == P.c) { ch->used = 0; P.ch = NULL; pan_down("the phone closed PAN"); break; }   /* ৩৭ধ */
                    if (c == A.c && ch == A.sig) { ch->used = 0; A.sig = NULL; a2dp_reset("the speaker closed the stream"); break; }
                    if (c == A.c && ch == A.media) { if (A.state == A_STREAM) bta_ctl("off"); A.media = NULL; A.state = A_SETCONF; }
                    if (ch == c->hint || ch == c->hctl) {       /* ৩৫ঙ */
                        if (ch == c->hint) { uint8_t rr = 'R'; bti_put(&rr, 1); hid_held = 0; c->hint = NULL; }
                        else c->hctl = NULL;
                    }
                    if (c == R.c && ch == R.ch) {             /* ৩৫ঘ */
                        ch->used = 0; R.ch = NULL;
                        if (R.client && O.kind == OP_SEND) send_fail("the device closed the file channel");
                        else rfc_reset(NULL);
                        break;
                    }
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
            else if (ch && ch == R.ch) rfc_rx(c, ch, c->rx + 4, len);   /* ধাপ ৩৫ঘ */
            else if (ch && ch == c->hint) hid_int_rx(c, c->rx + 4, len);  /* ধাপ ৩৫ঙ */
            else if (ch && ch == c->hctl) hid_ctl_rx(c, c->rx + 4, len);
            else if (ch && ch == c->hsdp) hid_sdp_rx(c, c->rx + 4, len);   /* ধাপ ৩৭প */
            else if (ch && ch == c->avc) avctp_rx(c, c->rx + 4, len);   /* ধাপ ৩৭ত */
            else if (ch && ch == P.ch && c == P.c) bnep_rx(c, c->rx + 4, len);   /* ধাপ ৩৭ধ */
            else if (ch && ch->psm == 1) sdps_rx(c, ch, c->rx + 4, len);
        }
    }
}

/* ---------- HCI ঘটনা ---------- */
static void conn_free(struct conn *c)
{
    if (c == sdp_c) { sdp_c = NULL; sdp_ch = NULL; }
    if (c == A.c) { A.sig = NULL; A.media = NULL; a2dp_reset("disconnected"); }   /* ধাপ ৩৫গ */
    if (c == R.c) { R.ch = NULL; if (R.client && O.kind == OP_SEND) send_fail("disconnected"); else rfc_reset("disconnected"); }   /* ৩৫ঘ */
    hid_lost(c);                                                                  /* ৩৫ঙ */
    c->avc = NULL;                                                                /* ৩৭ত */
    avrcp_ct_off(c, "disconnected");                                              /* ৩৮ম */
    if (c == P.c) { P.ch = NULL; pan_down("disconnected"); }                     /* ৩৭ধ */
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
                    if ((O.kind == OP_SERV || O.kind == OP_SEND) && !(O.d->paired && O.d->haskey)) sdp_start(&C[i]);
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
            {                                                  /* ৩৫ঘ: নাম এখনো না জানলে আবার চাওয়া (ফোন নিজে জুড়লে) */
                struct bdev *nd = dev_find_addr(c->a);
                if (nd && !nd->name[0]) { uint8_t q[10]; memcpy(q, nd->a, 6); q[6] = nd->psrm; q[7] = 0; q[8] = 0; q[9] = 0; hcmd(0x01, 0x0019, q, 10); }
            }
            if (!op_on(c->a)) {
                struct bdev *d = dev_find_addr(c->a);              /* ৩৫গ: জোড়া স্পিকার নিজে এল — একটু পরে শব্দের পথ */
                if (c->enc && is_audio_dev(d) && d->paired && A.state == A_IDLE) A.start_at = now_ms() + 1500, A.d = d;
                break;
            }
            if (!c->enc) { op_end(0, "encryption failed: %s", hci_err(p[0])); break; }
            if (O.kind == OP_SERV || O.kind == OP_SEND) sdp_start(c);
            else if (O.kind == OP_AUDIO) a2dp_start(c, O.d);
            else if (O.kind == OP_PAN) pan_start(c, O.d);      /* ৩৭ধ */
            else {
                struct bdev *d = O.d;
                op_end(1, "%s %s", O.kind == OP_PAIR ? "paired and connected:" : "connected:", d->name[0] ? d->name : "the device");
                if (is_audio_dev(d)) a2dp_start(c, d);              /* ৩৫গ: স্পিকার হলে সাথে সাথে শব্দের পথ */
                if (is_hid_dev(d)) { c->hint_out = 1; hid_start(c); }   /* ৩৫ঙ: কিবোর্ড/মাউস */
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
            struct bdev *kd = dev_find_addr(p);
            static char rp[8];
            if (!(op_on(p) && O.pin[0]) && kd && is_hid_dev(kd) && ((kd->cod >> 6) & 1)) {   /* ৩৫ঙ: কিবোর্ড — নতুন PIN টাইপ করতে হয় */
                unsigned v = 0;
                if (getrandom(&v, sizeof v, 0) != (ssize_t)sizeof v) v = (unsigned)now_ms() * 2654435761u;
                snprintf(rp, sizeof rp, "%04u", v % 10000);
                pin = rp;
                if (O.kind != OP_NONE) O.deadline = now_ms() + 90000;
            }
            memset(r, 0, sizeof r);
            memcpy(r, p, 6);
            r[6] = (uint8_t)strlen(pin);
            memcpy(r + 7, pin, strlen(pin));
            if (op_on(p) || visible) {
                hcmd(0x01, 0x000D, r, 23);
                if (pin == rp) say(O.cfd, "MSG Type %s on the Bluetooth keyboard, then press Enter on it", pin);
                else say(O.cfd, "MSG The device asked for a PIN - using %s (give another with: bt pair NAME PIN)", pin);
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
            if (O.kind != OP_NONE) O.deadline = now_ms() + 90000;   /* ৩৫ঙ: টাইপ করার সময় */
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
    char *argv[4], orig[512];
    int argc = 0, ambig = 0, i;
    char *s = line;
    snprintf(orig, sizeof orig, "%s", line);                  /* ৩৫ঘ: send-এর পথে স্পেস থাকতে পারে */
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
        uid_t pu;
        gid_t pg;
        peer_of(fd, &pu, &pg);
        if (pu != getuid()) { say(fd, "ERR only an administrator can stop the Bluetooth service"); return; }   /* ধাপ ৪২দ */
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
        if (V.state == 2) say(fd, "MSG Volume: the speaker follows rozOS (absolute volume, now %d%%)", V.vol);   /* ৩৮ম */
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
    if (!strcmp(argv[0], "pan") && (argc < 2 || !strcmp(argv[1], "off"))) {   /* ধাপ ৩৭ধ: অবস্থা / বন্ধ */
        if (argc < 2) {
            if (P.state == P_UP) say(fd, "OK internet through %s (Bluetooth PAN, bnep0): %llu frames in, %llu out, %llu dropped",
                                     P.d && P.d->name[0] ? P.d->name : "the phone", (unsigned long long)P.rx,
                                     (unsigned long long)P.tx, (unsigned long long)P.drop);
            else say(fd, "OK %s", P.state == P_IDLE ? "no Bluetooth PAN - bt pan PHONE (turn on Bluetooth tethering on the phone first)" :
                     "connecting to the phone's PAN...");
            return;
        }
        if (P.state == P_IDLE) { say(fd, "OK Bluetooth PAN is not on"); return; }
        if (P.c && P.ch) l2_close(P.c, P.ch);
        pan_down("asked (bt pan off)");
        say(fd, "OK Bluetooth PAN off");
        return;
    }
    if (!strcmp(argv[0], "visible")) {
        int on = argc > 1 && (!strcmp(argv[1], "on") || !strcmp(argv[1], "1"));
        set_visible(on);
        say(fd, "OK %s", on ? "visible to other devices for 3 minutes (as \"rozOS\")" : "not visible");
        return;
    }
    if (O.kind != OP_NONE) { say(fd, "ERR busy - another Bluetooth job is running, try again in a moment"); return; }
    if (!strcmp(argv[0], "send")) {                          /* ৩৫ঘ: send NAME PATH (PATH-এ স্পেস থাকতে পারে) */
        struct bdev *d;
        char *path = orig + 4;
        struct stat st;
        uid_t pu;
        gid_t pg;
        int k;
        if (argc < 3) { say(fd, "ERR usage: send NAME FILE"); return; }
        while (*path == ' ') path++;
        while (*path && *path != ' ') path++;                  /* NAME বাদ */
        while (*path == ' ') path++;
        peer_of(fd, &pu, &pg);                                 /* ধাপ ৪২দ */
        as_user(pu, pg);
        k = stat(path, &st) < 0 || !S_ISREG(st.st_mode) || (k = open(path, O_RDONLY)) < 0 || close(k) < 0;
        as_root();
        if (k) { say(fd, "ERR no such file: %s", path); return; }
        d = dev_lookup(argv[1], &ambig);
        if (!d) { say(fd, "ERR no device \"%s\" - run bt scan first, or give the address", argv[1]); return; }
        if (d->le) { say(fd, "ERR %s is a BLE device - it cannot take files", d->name); return; }
        if (R.state) { say(fd, "ERR another file transfer is running"); return; }
        link_start(fd, OP_SEND, d, NULL);
        if (O.kind == OP_SEND) { snprintf(O.path, sizeof O.path, "%s", path); O.uid = pu; O.gid = pg; O.deadline = now_ms() + 60000; }
        return;
    }
    if (!strcmp(argv[0], "raw")) {                           /* ৩৮ফ: raw NAME RATE FILE — Serial Port-এ বাইট (প্রিন্টার) */
        struct bdev *d;
        char *path = orig + 3;
        struct stat st;
        uid_t pu;
        gid_t pg;
        int rate, k;
        if (argc < 4) { say(fd, "ERR usage: raw NAME BYTES_PER_SECOND FILE"); return; }
        for (k = 0; k < 2; k++) {                              /* NAME আর RATE বাদ */
            while (*path == ' ') path++;
            while (*path && *path != ' ') path++;
        }
        while (*path == ' ') path++;
        rate = atoi(argv[2]);
        if (rate < 500) rate = 500;
        if (rate > 200000) rate = 200000;
        peer_of(fd, &pu, &pg);                                 /* ধাপ ৪২দ */
        as_user(pu, pg);
        k = stat(path, &st) < 0 || !S_ISREG(st.st_mode) || (k = open(path, O_RDONLY)) < 0 || close(k) < 0;
        as_root();
        if (k) { say(fd, "ERR no such file: %s", path); return; }
        d = dev_lookup(argv[1], &ambig);
        if (!d) { say(fd, "ERR no device \"%s\" - run bt scan first, or give the address", argv[1]); return; }
        if (d->le) { say(fd, "ERR %s is a BLE device - it has no serial port", d->name); return; }
        if (R.state) { say(fd, "ERR another file transfer is running"); return; }
        raw_next = 1; raw_rate_next = rate;
        link_start(fd, OP_SEND, d, NULL);
        if (O.kind == OP_SEND) { snprintf(O.path, sizeof O.path, "%s", path); O.uid = pu; O.gid = pg; O.deadline = now_ms() + 60000; }
        return;
    }
    if (!strcmp(argv[0], "scan")) {
        int sec = argc > 1 ? atoi(argv[1]) : 10;
        if (sec < 2) sec = 2;
        if (sec > 60) sec = 60;
        scan_start(fd, sec);
        return;
    }
    if (!strcmp(argv[0], "pair") || !strcmp(argv[0], "connect") || !strcmp(argv[0], "services") || !strcmp(argv[0], "audio") ||
        !strcmp(argv[0], "disconnect") || !strcmp(argv[0], "remove") || !strcmp(argv[0], "pan")) {   /* ৩৭ধ: + pan */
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
        if ((!strcmp(argv[0], "connect") || !strcmp(argv[0], "audio") || !strcmp(argv[0], "pan")) && !d->paired) { say(fd, "ERR %s is not paired - run: bt pair %s", d->name[0] ? d->name : argv[1], argv[1]); return; }
        link_start(fd, !strcmp(argv[0], "pair") ? OP_PAIR : !strcmp(argv[0], "connect") ? OP_CONNECT :
                   !strcmp(argv[0], "audio") ? OP_AUDIO : !strcmp(argv[0], "pan") ? OP_PAN : OP_SERV, d,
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
    if (R.state) { R.ch = NULL; R.c = NULL; rfc_reset("adapter unplugged"); }                       /* ৩৫ঘ */
    if (P.state != P_IDLE) { P.ch = NULL; P.c = NULL; pan_down("adapter unplugged"); }               /* ৩৭ধ */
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
#ifndef HOSTTEST
    if (geteuid() != 0) { if (fd >= 0) close(fd); fprintf(stderr, "rozbtd: only root starts this (init does it)\n"); return 1; }   /* ধাপ ৪২দ */
#endif
    if (fd >= 0) { close(fd); fprintf(stderr, "rozbtd: already running\n"); return 0; }
    signal(SIGPIPE, SIG_IGN);
#ifndef HOSTTEST
    (void)prctl(0x524F5A01, -5L, 0L, 0L, 0L);    /* ধাপ ৪৩খ: PR_ROZ_THREAD_NICE — Bluetooth-এর শব্দ এখান দিয়ে যায়; বড় প্রোগ্রাম খোলার সময়ও আগে পালা */
#endif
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
    crc_init();                                               /* ৩৫ঘ: RFCOMM FCS */
    load_devs();
    logf_("rozbtd started");
    hci_try();
    for (;;) {
        struct pollfd pf[MAXCLI + 3];                              /* ৩৭ধ: + bnep0 (আগে MAXCLI + 2) */
        int np = 0, to = 1000, r, pk = -1;
        long now = now_ms();
        pf[np].fd = lfd; pf[np].events = POLLIN; pf[np].revents = 0; np++;
        if (hci >= 0) { pf[np].fd = hci; pf[np].events = POLLIN; pf[np].revents = 0; np++; }
        for (i = 0; i < MAXCLI; i++) if (cl[i].fd >= 0) { pf[np].fd = cl[i].fd; pf[np].events = POLLIN; pf[np].revents = 0; np++; }
        if (P.state == P_UP && P.txfd >= 0) { pk = np; pf[np].fd = P.txfd; pf[np].events = POLLIN; pf[np].revents = 0; np++; }   /* ৩৭ধ */
        if ((P.state == P_OPEN || P.state == P_SETUP) && now > P.deadline) {   /* ৩৭ধ: ফোন উত্তর দিল না */
            if (P.c && P.ch) l2_close(P.c, P.ch);
            pan_down("the phone did not answer (is Bluetooth tethering on?)");
        }
        if (O.kind != OP_NONE && O.deadline - now < to) to = (int)(O.deadline - now);
        if (A.state == A_STREAM && to > 8) to = 8;                  /* ধাপ ৩৫গ: শব্দ সময় মতো */
        if (hid_held && to > 30) to = 30;                           /* ৩৫ঙ: কী ধরে রাখা */
        if (A.start_at && to > 200) to = 200;
        if (R.state == 5 && R.client && O.raw && R.ob >= 10 && to > 20) to = 20;   /* ৩৮ফ: প্রিন্টারে পাঠানো */
        {   /* ধাপ ৩৭প: কিবোর্ডের আলো (CapsLock …) — অন্য কিবোর্ড বা কী-ছাড়া বদলালেও ~৩০০ ms-এ */
            static long led_at;
            int any = 0;
            for (i = 0; i < MAXCONN; i++) if (C[i].used && C[i].hint) any = 1;
            if (any && to > 300) to = 300;
            if (any && now - led_at >= 300) {
                led_at = now;
                for (i = 0; i < MAXCONN; i++) if (C[i].used && C[i].hint) hid_leds(&C[i], 0);
            }
        }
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
                if (k == pk) { if (pf[k].revents & POLLIN) pan_tx(); continue; }   /* ৩৭ধ: bnep0 → ফোন */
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
        avrcp_tick(now);                                           /* ৩৮ম */
        if (hid_held && now >= hid_tick_at) { uint8_t t = 'T'; bti_put(&t, 1); hid_tick_at = now + 30; }   /* ৩৫ঙ */
        if (R.state == 5) {                                    /* ৩৫ঘ */
            rfc_flush();
            if (R.client && !R.ob && R.msc_wait && now >= R.msc_wait) ob_start_client();
            if (R.client && O.raw && R.ob >= 10) raw_pump();   /* ৩৮ফ */
        }
        if (R.state == 3 && R.client && R.pn_at && now - R.pn_at > 2500) {   /* ৩৮ফ: PN-এর উত্তর নেই — PN ছাড়াই */
            logf_("RFCOMM: no PN answer - opening channel %d without credit flow", R.dlci / 2);
            R.pn_at = 0; R.cfc = 0; R.state = 4; O.step = 8; R.mtu = 127;   /* PN ছাড়া: ডিফল্ট ফ্রেম ১২৭ */
            rfc_frame(R.dlci, 0x2F, 1, NULL, 0, 0);
        }
        if (R.notify_until && now >= R.notify_until) { unlink(PANEL_BT); R.notify_until = 0; }
        if (hci >= 0 && cmd_credit == 0 && now - cmd_sent_at > 3000) { cmd_credit = 1; cmd_pump(); }   /* উত্তর হারালে */
        if (visible && visible_until && now >= visible_until && hci >= 0) set_visible(0);
        if (O.kind != OP_NONE && now >= O.deadline) {
            if (O.kind == OP_SCAN) scan_next();
            else {
                if (sdp_ch && sdp_c) { l2_close(sdp_c, sdp_ch); sdp_ch = NULL; }
                if (O.kind == OP_SEND && R.client && R.state) {   /* ৩৮ফ: অর্ধেক খোলা RFCOMM-ও বন্ধ (নইলে "another file transfer is running") */
                    char m[60];
                    snprintf(m, sizeof m, "no answer in time (step %d)", O.step);
                    send_fail(m);
                } else
                op_end(0, "no answer in time (step %d)", O.step);
            }
        }
    }
}
