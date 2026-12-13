/* rozOS — bt: Bluetooth অ্যাডাপ্টার দেখা আর আশেপাশের যন্ত্র খোঁজা (ধাপ ৩৫ক)
 *
 *   bt [info]          অ্যাডাপ্টার: ঠিকানা, Bluetooth ভার্সন, চিপের নির্মাতা, BLE আছে কিনা
 *   bt scan [SEC]      আশেপাশের যন্ত্র (পুরোনো ধরন = inquiry, আর BLE) — নাম, ধরন, সংকেত
 *   bt log             লগ ফাইলের জায়গা
 *
 * কার্নেলের /dev/hci0-এ সরাসরি HCI কমান্ড (H4 ধাঁচ)। সব packet /var/log/bt.btsnoop-এ (btsnoop,
 * H4) — Windows-এর Wireshark-এ খোলা যায়। পরের ধাপে rozbtd (সংযোগ, pairing, স্পিকার ...)। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <time.h>
#include <sys/stat.h>

#define LOGPATH "/var/log/bt.btsnoop"

static int hci = -1;
static FILE *snoop;
static uint8_t pkt[4096];
static int plen;

/* ---------- btsnoop লগ ---------- */
static void put32(FILE *f, uint32_t v) { fputc((int)(v >> 24), f); fputc((int)(v >> 16) & 255, f); fputc((int)(v >> 8) & 255, f); fputc((int)v & 255, f); }

static void snoop_open(void)
{
    mkdir("/var", 0755);
    mkdir("/var/log", 0755);
    snoop = fopen(LOGPATH, "wb");
    if (!snoop) return;
    fwrite("btsnoop\0", 1, 8, snoop);
    put32(snoop, 1);
    put32(snoop, 1002);                              /* H4 (প্রথম বাইট ধরন) */
}

static void snoop_rec(const uint8_t *p, int n, int recv)
{
    struct timespec ts;
    uint64_t us;
    uint32_t fl;
    if (!snoop || n <= 0) return;
    clock_gettime(CLOCK_REALTIME, &ts);
    us = (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000 + 0x00dcddb30f2f8000ULL;
    fl = (recv ? 1u : 0u) | ((p[0] == 0x01 || p[0] == 0x04) ? 2u : 0u);
    put32(snoop, (uint32_t)n);
    put32(snoop, (uint32_t)n);
    put32(snoop, fl);
    put32(snoop, 0);
    put32(snoop, (uint32_t)(us >> 32));
    put32(snoop, (uint32_t)us);
    fwrite(p, 1, (size_t)n, snoop);
    fflush(snoop);
}

/* ---------- HCI ---------- */
static int send_cmd(int ogf, int ocf, const void *par, int n)
{
    uint8_t b[260];
    uint16_t op = (uint16_t)((ogf << 10) | ocf);
    b[0] = 0x01; b[1] = (uint8_t)op; b[2] = (uint8_t)(op >> 8); b[3] = (uint8_t)n;
    if (n) memcpy(b + 4, par, (size_t)n);
    snoop_rec(b, n + 4, 0);
    return write(hci, b, (size_t)(n + 4)) == n + 4 ? 0 : -1;
}

/* একটা packet পড়া (ms অপেক্ষা) — 1 = পাওয়া, 0 = সময় শেষ, -1 = ভুল */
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

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void (*g_other)(const uint8_t *ev, int n);  /* scan চলার সময় অন্য ঘটনা */

/* কমান্ড পাঠিয়ে উত্তর: Command Complete-এর ফেরত মান (out-এ, প্রথম বাইট status) বা Command Status;
 * ফেরত = status (০ = ঠিক), -1 = সময় শেষ */
static int cmd(int ogf, int ocf, const void *par, int n, uint8_t *out, int outsz, int *outn)
{
    uint16_t op = (uint16_t)((ogf << 10) | ocf);
    long end;
    if (send_cmd(ogf, ocf, par, n) < 0) return -2;
    end = now_ms() + 3000;
    while (now_ms() < end) {
        int r = read_pkt((int)(end - now_ms()));
        if (r < 0) return -2;
        if (r == 0) break;
        if (pkt[0] != 0x04) continue;
        if (pkt[1] == 0x0E && plen >= 6 && (pkt[4] | (pkt[5] << 8)) == op) {          /* Command Complete */
            int m = plen - 6;
            if (out) { if (m > outsz) m = outsz; memcpy(out, pkt + 6, (size_t)m); }
            if (outn) *outn = m;
            return plen > 6 ? pkt[6] : 0;
        }
        if (pkt[1] == 0x0F && plen >= 7 && (pkt[5] | (pkt[6] << 8)) == op) return pkt[3];   /* Command Status */
        if (g_other) g_other(pkt + 1, plen - 1);
    }
    return -1;
}

static void open_hci(void)
{
    hci = open("/dev/hci0", O_RDWR);
    if (hci < 0) {
        fprintf(stderr, "bt: no Bluetooth adapter (/dev/hci0: %s)\n"
                        "    Plug in the USB Bluetooth dongle; `lsusb` should show it as \"bluetooth\".\n", strerror(errno));
        exit(1);
    }
    snoop_open();
}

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

static void addr_str(const uint8_t *a, char *out)
{
    sprintf(out, "%02X:%02X:%02X:%02X:%02X:%02X", a[5], a[4], a[3], a[2], a[1], a[0]);
}

static uint8_t g_feat[8], g_cmds[64];
static int g_le;

static int do_init(int verbose)
{
    uint8_t o[256];
    int n = 0, st, hv, lv, man, hrev, lsub;
    char a[24];
    st = cmd(0x03, 0x0003, NULL, 0, o, sizeof o, &n);                  /* Reset */
    if (st != 0) {
        fprintf(stderr, "bt: the adapter did not answer Reset (%d) - try unplugging it and plugging it in again\n", st);
        return -1;
    }
    if (cmd(0x04, 0x0001, NULL, 0, o, sizeof o, &n) != 0 || n < 9) { fprintf(stderr, "bt: Read Local Version failed\n"); return -1; }
    hv = o[1]; hrev = o[2] | (o[3] << 8); lv = o[4]; man = o[5] | (o[6] << 8); lsub = o[7] | (o[8] << 8);
    if (cmd(0x04, 0x0002, NULL, 0, o, sizeof o, &n) == 0 && n >= 65) memcpy(g_cmds, o + 1, 64);
    if (cmd(0x04, 0x0003, NULL, 0, o, sizeof o, &n) == 0 && n >= 9) memcpy(g_feat, o + 1, 8);
    g_le = (g_feat[4] >> 6) & 1;
    if (!verbose) return 0;
    if (cmd(0x04, 0x0009, NULL, 0, o, sizeof o, &n) == 0 && n >= 7) { addr_str(o + 1, a); printf("Address:       %s\n", a); }
    if (cmd(0x03, 0x0014, NULL, 0, o, sizeof o, &n) == 0 && n >= 2) { o[n < 249 ? n : 248] = 0; printf("Name:          %s\n", (char *)o + 1); }
    printf("Bluetooth:     %s (HCI %d, revision %d; LMP %d, subversion %d)\n", ver_name(hv), hv, hrev, lv, lsub);
    printf("Chip maker:    %s (%d)\n", maker(man), man);
    if (man == 10 && (hrev != lsub || hv > 6))
        printf("               looks like a CSR clone - fine for Bluetooth, some extras may be missing\n");
    printf("Classic (BR/EDR): %s     Low Energy (BLE): %s\n", (g_feat[4] >> 5) & 1 ? "no" : "yes", g_le ? "yes" : "no");
    printf("Simple pairing:   %s     Extended inquiry: %s\n", (g_feat[6] >> 3) & 1 ? "yes" : "no", g_feat[6] & 1 ? "yes" : "no");
    if (cmd(0x04, 0x0005, NULL, 0, o, sizeof o, &n) == 0 && n >= 8)
        printf("Buffers:       ACL %d bytes x %d, SCO %d bytes x %d\n", o[1] | (o[2] << 8), o[4] | (o[5] << 8), o[3], o[6] | (o[7] << 8));
    if (g_le && cmd(0x08, 0x0002, NULL, 0, o, sizeof o, &n) == 0 && n >= 4)
        printf("LE buffers:    %d bytes x %d\n", o[1] | (o[2] << 8), o[3]);
    printf("Log:           %s (open it with Wireshark)\n", LOGPATH);
    return 0;
}

/* ---------- খোঁজা ---------- */
struct dev {
    uint8_t a[6], le, atype, psrm;
    uint16_t clk;
    uint32_t cod;
    int rssi, app;
    char name[64];
};
static struct dev D[64];
static int nd;

static struct dev *dev_get(const uint8_t *a, int le)
{
    int i;
    for (i = 0; i < nd; i++) if (!memcmp(D[i].a, a, 6) && D[i].le == le) return &D[i];
    if (nd >= 64) return NULL;
    memset(&D[nd], 0, sizeof D[nd]);
    memcpy(D[nd].a, a, 6);
    D[nd].le = (uint8_t)le;
    D[nd].rssi = 127;
    return &D[nd++];
}

/* EIR / BLE advertising-এর AD: নাম (০৮/০৯), appearance (১৯) */
static void parse_ad(struct dev *d, const uint8_t *p, int n)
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

static void scan_ev(const uint8_t *e, int n)
{
    int code = e[0], i, num;
    const uint8_t *p = e + 2;
    if (code == 0x02 && n >= 3) {                                  /* Inquiry Result */
        num = p[0];
        for (i = 0; i < num; i++) {
            struct dev *d = dev_get(p + 1 + i * 6, 0);
            if (!d) continue;
            d->psrm = p[1 + num * 6 + i];
            d->cod = p[1 + num * 9 + i * 3] | (p[2 + num * 9 + i * 3] << 8) | ((uint32_t)p[3 + num * 9 + i * 3] << 16);
            d->clk = (uint16_t)(p[1 + num * 12 + i * 2] | (p[2 + num * 12 + i * 2] << 8));
        }
    } else if (code == 0x22 && n >= 3) {                           /* Inquiry Result with RSSI */
        num = p[0];
        for (i = 0; i < num; i++) {
            const uint8_t *r = p + 1 + i * 14;
            struct dev *d = dev_get(r, 0);
            if (!d) continue;
            d->psrm = r[6];
            d->cod = r[8] | (r[9] << 8) | ((uint32_t)r[10] << 16);
            d->clk = (uint16_t)(r[11] | (r[12] << 8));
            d->rssi = (int8_t)r[13];
        }
    } else if (code == 0x2F && n >= 17) {                          /* Extended Inquiry Result */
        const uint8_t *r = p + 1;
        struct dev *d = dev_get(r, 0);
        if (d) {
            d->psrm = r[6];
            d->cod = r[8] | (r[9] << 8) | ((uint32_t)r[10] << 16);
            d->clk = (uint16_t)(r[11] | (r[12] << 8));
            d->rssi = (int8_t)r[13];
            parse_ad(d, r + 14, n - 2 - 15);
        }
    } else if (code == 0x3E && n >= 4 && p[0] == 0x02) {           /* LE Advertising Report */
        const uint8_t *r = p + 2;
        num = p[1];
        for (i = 0; i < num && r + 10 <= e + n; i++) {
            int dl = r[8];
            struct dev *d = dev_get(r + 2, 1);
            if (d) {
                d->atype = r[1];
                parse_ad(d, r + 9, dl);
                d->rssi = (int8_t)r[9 + dl];
            }
            r += 10 + dl;
        }
    } else if (code == 0x07 && n >= 9) {                           /* Remote Name Request Complete */
        struct dev *d = dev_get(p + 1, 0);
        if (d && p[0] == 0) {
            int m = n - 9 < 63 ? n - 9 : 63;
            memcpy(d->name, p + 7, (size_t)m);
            d->name[m] = 0;
        }
    }
}

static const char *kind_of(const struct dev *d)
{
    int maj = (int)(d->cod >> 8) & 0x1F, min = (int)(d->cod >> 2) & 0x3F;
    if (d->le && d->app) {
        int c = d->app >> 6;
        if (c == 1) return "phone";
        if (c == 2) return "computer";
        if (c == 3) return "watch";
        if (c == 15) return (d->app & 63) == 1 ? "keyboard" : (d->app & 63) == 2 ? "mouse" : (d->app & 63) == 4 ? "gamepad" : "input";
        if (c == 0x25 || c == 0x21 || c == 0x22) return "audio";
        return "BLE device";
    }
    if (d->le) return "BLE device";
    switch (maj) {
    case 1: return "computer";
    case 2: return "phone";
    case 3: return "network";
    case 4: return min == 1 ? "headset" : min == 2 ? "hands-free" : min == 5 ? "speaker" : min == 6 ? "headphones" :
                   min == 7 ? "portable audio" : min == 8 ? "car audio" : "audio";
    case 5: { int k = (min >> 4) & 3; return k == 1 ? "keyboard" : k == 2 ? "mouse" : k == 3 ? "keyboard+mouse" : "input"; }
    case 6: return "printer/camera";
    case 7: return "wearable";
    case 8: return "toy";
    case 9: return "health";
    default: return "device";
    }
}

static int do_scan(int sec)
{
    uint8_t o[64], par[16];
    int i, n, len;
    long end;
    static const uint8_t mask[8] = { 0xFF, 0xFF, 0xFB, 0xFF, 0x07, 0xF8, 0xBF, 0x7D };   /* EIR আর LE সহ */
    cmd(0x03, 0x0001, mask, 8, o, sizeof o, &n);                     /* Set Event Mask */
    par[0] = 2;
    if (cmd(0x03, 0x0045, par, 1, o, sizeof o, &n) != 0) { par[0] = 1; cmd(0x03, 0x0045, par, 1, o, sizeof o, &n); }
    g_other = scan_ev;
    if (g_le) {
        static const uint8_t lemask[8] = { 0x1F, 0, 0, 0, 0, 0, 0, 0 };
        uint8_t sp[7] = { 0x01, 0x10, 0x00, 0x10, 0x00, 0x00, 0x00 };   /* active, 10 ms / 10 ms */
        cmd(0x08, 0x0001, lemask, 8, o, sizeof o, &n);
        if (cmd(0x08, 0x000B, sp, 7, o, sizeof o, &n) == 0) {
            par[0] = 1; par[1] = 1;
            if (cmd(0x08, 0x000C, par, 2, o, sizeof o, &n) != 0) printf("(BLE scan did not start - only classic devices)\n");
        }
    }
    len = sec * 100 / 128;
    if (len < 1) len = 1;
    if (len > 0x30) len = 0x30;
    par[0] = 0x33; par[1] = 0x8B; par[2] = 0x9E; par[3] = (uint8_t)len; par[4] = 0;
    printf("Searching for %d seconds (make the other device visible / in pairing mode)...\n", sec);
    fflush(stdout);
    if (cmd(0x01, 0x0001, par, 5, o, sizeof o, &n) != 0) printf("(classic search did not start)\n");
    end = now_ms() + (long)len * 1280 + 1500;
    while (now_ms() < end) {
        int r = read_pkt((int)(end - now_ms()));
        if (r <= 0) break;
        if (pkt[0] != 0x04) continue;
        if (pkt[1] == 0x01) break;                                   /* Inquiry Complete */
        scan_ev(pkt + 1, plen - 1);
    }
    if (g_le) { par[0] = 0; par[1] = 0; cmd(0x08, 0x000C, par, 2, o, sizeof o, &n); }
    /* নাম জানা না থাকলে জিজ্ঞেস (পুরোনো ধরন) */
    for (i = 0; i < nd; i++) {
        struct dev *d = &D[i];
        uint8_t q[10];
        long e2;
        if (d->le || d->name[0]) continue;
        memcpy(q, d->a, 6);
        q[6] = d->psrm; q[7] = 0; q[8] = (uint8_t)d->clk; q[9] = (uint8_t)((d->clk >> 8) | 0x80);
        if (cmd(0x01, 0x0019, q, 10, o, sizeof o, &n) != 0) continue;
        e2 = now_ms() + 6000;
        while (now_ms() < e2 && !d->name[0]) {
            int r = read_pkt((int)(e2 - now_ms()));
            if (r <= 0) break;
            if (pkt[0] == 0x04) {
                scan_ev(pkt + 1, plen - 1);
                if (pkt[1] == 0x07) break;
            }
        }
    }
    g_other = NULL;
    if (!nd) { printf("Nothing found. Is the other device visible (pairing mode) and near?\n"); return 0; }
    printf("\n%-17s  %-7s %5s  %-15s %s\n", "ADDRESS", "TYPE", "RSSI", "KIND", "NAME");
    for (i = 0; i < nd; i++) {
        char a[24], rs[8];
        addr_str(D[i].a, a);
        if (D[i].rssi == 127) strcpy(rs, "-"); else sprintf(rs, "%d", D[i].rssi);
        printf("%-17s  %-7s %5s  %-15s %s\n", a, D[i].le ? "BLE" : "classic", rs, kind_of(&D[i]), D[i].name[0] ? D[i].name : "(no name)");
    }
    printf("\n%d device(s). Log: %s\n", nd, LOGPATH);
    return 0;
}

int main(int argc, char **argv)
{
    const char *c = argc > 1 ? argv[1] : "info";
    if (!strcmp(c, "help") || !strcmp(c, "-h") || !strcmp(c, "--help")) {
        printf("usage: bt [info]       the Bluetooth adapter\n"
               "       bt scan [SEC]   look for devices nearby (default 10 seconds)\n"
               "       bt log          where the log is (btsnoop - open it with Wireshark)\n"
               "See `help bluetooth`.\n");
        return 0;
    }
    if (!strcmp(c, "log")) { printf("%s\n", LOGPATH); return 0; }
    open_hci();
    if (!strcmp(c, "info")) return do_init(1) < 0 ? 1 : 0;
    if (!strcmp(c, "scan")) {
        int sec = argc > 2 ? atoi(argv[2]) : 10;
        if (sec < 2) sec = 2;
        if (sec > 60) sec = 60;
        if (do_init(0) < 0) return 1;
        return do_scan(sec);
    }
    fprintf(stderr, "bt: unknown command '%s' (try `bt help`)\n", c);
    return 2;
}
