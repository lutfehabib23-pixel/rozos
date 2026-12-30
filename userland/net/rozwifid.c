/* rozOS — rozwifid: WiFi service (ধাপ ৩৬ক–৩৬ঘ)
 *
 * /dev/rtw0-এর (USB RTL8188EU; ৪২ঠ: RTL8188FU-ও) একমাত্র মালিক। ৩৬ক: ডোঙ্গল চালু (eFuse থেকে MAC, firmware, MAC/BB/RF টেবিল,
 * চ্যানেল) আর আশেপাশের WiFi খোঁজা (passive — প্রতি চ্যানেলে beacon শোনা)।
 * ৩৬খ: যুক্ত হওয়া (open authentication → association), তারপর ethernet ↔ 802.11 রূপান্তর; কার্নেলের wlan0
 *      (/dev/wlan0) দিয়ে lwIP-এর সাথে ফ্রেম আদান-প্রদান — DHCP, ping সব কার্নেল আগের মতোই করে।
 * ৩৬গ: WPA2-Personal — PSK (PBKDF2), EAPOL 4-way handshake আর group key, CCMP (AES-CCM) নিজেই (wpa.h)।
 * ৩৬ঘ: সংরক্ষিত নেটওয়ার্ক (/etc/wifi/networks.conf, পাসওয়ার্ড এই মেশিনের চাবিতে গোপন), নিজে থেকে আবার যুক্ত
 *      হওয়া (সংকেত হারালে, ডোঙ্গল আবার লাগালে, বুটে), প্যানেলের জন্য অবস্থা /tmp/.rozwifi।
 * ক্লায়েন্ট (wifi, Settings) কথা বলে Unix socket /run/rozwifid-এ — wifiproto.h দেখো। লগ /var/log/rozwifid.log।
 * ডোঙ্গল না থাকলে ২ সেকেন্ড পরপর খোঁজে। চিপের কাজের বিবরণ rtw88e.h-এ (FreeBSD rtwn থেকে, ISC), RTL8188FU-র অংশ rtw88f.h-এ (OpenBSD urtwn থেকে, ISC)। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <time.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/random.h>
#ifdef HOSTTEST
#define WIFID_SOCK "/tmp/wl-test/sock"
#endif
#include "wifiproto.h"
#include "rtw88e.h"
#include "wpa.h"
#ifdef ROZOS_HAVE_MBEDTLS
#include "sae.h"                                 /* ধাপ ৩৭ন: WPA3 (SAE, KDF-SHA256, CMAC, BIP) — Mbed TLS দিয়ে */
#include "eap.h"                                 /* ধাপ ৩৮র: WPA2-Enterprise (PEAP/MSCHAPv2, TTLS/PAP) — Mbed TLS দিয়ে */
#endif

#ifdef HOSTTEST
#define DLOG "/tmp/wl-test/rozwifid.log"
#define RTW_PATH "/tmp/wl-test/rtw0"
#define WIFI_DIR "/tmp/wl-test/etc"
#define STATEF "/tmp/wl-test/state"
int sim_tap(void);
#else
#define DLOG "/var/log/rozwifid.log"
#define RTW_PATH RTW_DEV
#define WIFI_DIR "/etc/wifi"
#define STATEF WIFI_STATE_FILE
#endif
#define NETCONF WIFI_DIR "/networks.conf"
#define KEYFILE WIFI_DIR "/.key"
#define MAXCLI 8
#define MAXNET 64
#define MAXSAVED 32
/* ধাপ ৩৮র: পাসওয়ার্ডের জায়গা ৬৫ → ৬০০ — WPA2-Enterprise-এ "\001eap\n" দিয়ে শুরু করা লগইন-তথ্য (identity=, password=, …) */
#define CRED_MAX 600

static FILE *dlog;
static struct rtw S;
static long retry_at;
static int fails;
static uint16_t usb_vid, usb_pid;
#define CHIP_NAME (S.chip == RTW_88F ? "RTL8188FU" : "RTL8188EU")   /* ধাপ ৪২ঠ */
static int usb_speed;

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
    if (write(fd, b, (size_t)n) < 0) { }
}

static void rnd(void *p, size_t n)
{
    if (getrandom(p, n, 0) != (ssize_t)n) {                   /* হওয়ার কথা নয় — তবু খালি রাখা নয় */
        size_t i;
        for (i = 0; i < n; i++) ((uint8_t *)p)[i] = (uint8_t)(now_ms() * 2654435761u >> (i % 24));
    }
}

/* ---------- পাওয়া নেটওয়ার্ক ---------- */
struct net {
    int used, chan, rssi, sec, hits;
    uint8_t bssid[6];
    char ssid[33];
    long seen;
    /* ধাপ ৩৬খ/গ: যুক্ত হতে যা লাগে */
    int bintval, grp, pw_ccmp, mfpr;
    uint32_t rates, basic;                                    /* RTWN_RIDX বিট */
    int ht, ht_mcs, ht_sgi, wmm;                              /* ধাপ ৩৭ধ: 802.11n — HT Capabilities (MCS 0–7 বিট), WMM */
    int h2e;                                                  /* ধাপ ৩৮য: RSNXE-তে SAE H2E (বা rates-এ "শুধু H2E" selector) */
    int akm1;                                                 /* ধাপ ৩৮র: AKM 1 (802.1X, SHA-1) — WPA2-Enterprise */
};
static struct net N[MAXNET];
enum { SEC_OPEN, SEC_WEP, SEC_WPA, SEC_WPA2, SEC_WPA23, SEC_WPA3, SEC_ENT };
static const char *const sec_name[] = { "OPEN", "WEP", "WPA", "WPA2", "WPA2/3", "WPA3", "WPA2-ENT" };

/* RSN IE-র AKM: 1 = 802.1X, 2 = PSK, 8 = SAE; সাথে group cipher, pairwise-এ CCMP আছে কিনা, MFP লাগবেই কিনা */
static int rsn_akm(const uint8_t *ie, int l, struct net *o)
{
    int i = 2 + 4, n, psk = 0, sae = 0, ent = 0, k;
    if (o) { o->grp = l >= 6 ? ie[5] : 4; o->pw_ccmp = 0; o->mfpr = 0; o->akm1 = 0; }   /* ৩৮র: akm1 */
    if (l < 8) return SEC_WPA2;
    n = ie[i] | ie[i + 1] << 8;                               /* pairwise */
    for (k = 0; k < n && i + 2 + 4 * k + 4 <= l; k++)
        if (o && ie[i + 2 + 4 * k + 3] == 4) o->pw_ccmp = 1;
    i += 2 + 4 * n;
    if (i + 2 > l) return SEC_WPA2;
    n = ie[i] | ie[i + 1] << 8;
    i += 2;
    for (k = 0; k < n && i + 4 <= l; k++, i += 4) {
        if (ie[i] != 0x00 || ie[i + 1] != 0x0F || ie[i + 2] != 0xAC) continue;
        if (ie[i + 3] == 2 || ie[i + 3] == 6) psk = 1;
        else if (ie[i + 3] == 8) sae = 1;
        else if (ie[i + 3] == 1 || ie[i + 3] == 5) { ent = 1; if (o && ie[i + 3] == 1) o->akm1 = 1; }   /* ৩৮র */
    }
    if (o && i + 2 <= l) o->mfpr = (ie[i] & 0x40) != 0;      /* RSN capabilities: MFPR */
    if (psk && sae) return SEC_WPA23;
    if (sae) return SEC_WPA3;
    if (ent && !psk) return SEC_ENT;
    return SEC_WPA2;
}

/* ---------- ধাপ ৩৬খ: সংযোগের অবস্থা ---------- */
enum { ST_IDLE, ST_AUTH, ST_ASSOC, ST_KEYS, ST_UP };
static const char *const st_name[] = { "idle", "authenticating", "associating", "handshake", "up" };
static struct conn {
    int st, wpa, tries, aid, bintval, chan, rssi, ridx, waiter, user_off, fails, joined;
    int ht, ht_mcs, wmm, qseq;                                /* ধাপ ৩৭ধ: 802.11n চালু, AP-র MCS, QoS data, TID 0-র sequence */
    /* ধাপ ৩৭ন: WPA3 — sae = SAE দিয়ে যুক্ত, mfp = management frame সুরক্ষা (802.11w), sae_st 1 = commit পাঠানো,
     * 2 = confirm পাঠানো; commit (+ anti-clogging token); IGTK (BIP); SA Query */
    int sae, mfp, sae_st, commit_len, token_len, igtk_len, igtk_idx, saq_tries;
    int h2e;                                                  /* ধাপ ৩৮য: SAE hash-to-element (commit-এ status 126, RSNXE) */
    int ent, eap_st, eap_starts;                              /* ধাপ ৩৮র: WPA2-Enterprise; 1 = EAP চলছে, 2 = PMK পাওয়া; EAPOL-Start কবার */
    long eap_start_at;
    uint8_t commit[98 + 64], token[64], igtk[16];
    uint64_t rx_pn_mgmt, ipn;
    uint16_t saq_id;
    long saq_deadline;
    char ssid[33], pass[CRED_MAX], why[100];                  /* ৩৮র: pass ৬৫ → CRED_MAX */
    uint8_t bssid[6];
    uint32_t rates, basic;
    long deadline, next_try, last_bcn, last_rx, last_tx, up_since, state_at;
    /* WPA2 */
    uint8_t pmk[32], ptk[48], gtk[32], anonce[32], snonce[32], replay[8];
    int gtk_len, gtk_idx, have_replay, keys, have_snonce;
    uint64_t tx_pn, rx_pn_u[17], rx_pn_g;
    uint64_t rx_ok, rx_bad, tx_ok, tx_err;
    uint64_t amsdu;                                           /* ধাপ ৩৭প: A-MSDU ফ্রেম */
} C = { .waiter = -1 };
static int tapfd = -1;
static long tap_retry;

static const uint8_t my_rsn[22] = { 48, 20, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 2, 0, 0 };
/* ধাপ ৩৭ন: WPA3 — AKM 8 (SAE), RSN capabilities: MFPC + MFPR (management frame সুরক্ষা লাগবেই) */
static const uint8_t my_rsn_sae[22] = { 48, 20, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 8, 0xC0, 0 };
#define WPA_NAME (C.sae ? "WPA3" : "WPA2")
static const uint8_t my_rsnxe[3] = { 244, 1, 0x20 };          /* ধাপ ৩৮য: RSN Extension — SAE H2E (field length 0, বিট ৫) */
/* ধাপ ৩৮র: WPA2-Enterprise — AKM 1 (802.1X), CCMP, MFP নেই */
static const uint8_t my_rsn_ent[22] = { 48, 20, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 4, 1, 0, 0x00, 0x0f, 0xac, 1, 0, 0 };
#ifdef ROZOS_HAVE_MBEDTLS
static struct eap EAPS;
static struct eap_cfg ECFG;
#endif
#ifdef ROZOS_HAVE_MBEDTLS
static struct sae SAE;
#endif

static void conn_beacon(const uint8_t *f, int rssi);
static void got_beacon(const uint8_t *f, int len, int rssi, int cur_chan)
{
    int i, chan = cur_chan, sec, priv, rsn = -1, wpa = 0;   /* চ্যানেল: DS IE থেকে (পাশের চ্যানেলে শোনা গেলেও ঠিক) */
    char ssid[33] = "";
    struct net *n = NULL, tmp;
    uint32_t rates = 0, basic = 0;
    if (len < 24 + 12) return;
    memset(&tmp, 0, sizeof tmp);
    priv = (f[24 + 10] & 0x10) != 0;
    for (i = 24 + 12; i + 2 <= len;) {
        int id = f[i], l = f[i + 1];
        const uint8_t *v = f + i + 2;
        if (i + 2 + l > len) break;
        if (id == 0 && l <= 32) {
            int k, ok = 1;
            for (k = 0; k < l; k++) if (v[k] == 0) ok = 0;
            if (ok) { memcpy(ssid, v, (size_t)l); ssid[l] = 0; }
        } else if (id == 3 && l == 1) chan = v[0];
        else if (id == 48) rsn = rsn_akm(v, l, &tmp);
        else if (id == 244 && l >= 1 && (v[0] & 0x20)) tmp.h2e = 1;   /* ৩৮য: RSN Extension — SAE hash-to-element */
        else if (id == 221 && l >= 4 && v[0] == 0x00 && v[1] == 0x50 && v[2] == 0xF2 && v[3] == 1) wpa = 1;
        else if (id == 221 && l >= 5 && v[0] == 0x00 && v[1] == 0x50 && v[2] == 0xF2 && v[3] == 2 && v[4] <= 1) tmp.wmm = 1;   /* ৩৭ধ: WMM */
        else if (id == 45 && l >= 26) {                       /* ৩৭ধ: HT Capabilities — MCS set-এর প্রথম বাইট = MCS 0–7 */
            tmp.ht = 1;
            tmp.ht_sgi = (v[0] & 0x20) != 0;
            tmp.ht_mcs = v[3];
        }
        else if (id == 1 || id == 50) {                       /* (extended) supported rates */
            int k;
            for (k = 0; k < l; k++) {
                int r = rtw_rate2ridx(v[k]);
                if (v[k] == 0xFB) tmp.h2e = 1;               /* ৩৮য: BSS membership selector 123 = শুধু H2E */
                if (r < 0) continue;
                rates |= 1u << r;
                if (v[k] & 0x80) basic |= 1u << r;
            }
        }
        i += 2 + l;
    }
    sec = rsn >= 0 ? rsn : wpa ? SEC_WPA : priv ? SEC_WEP : SEC_OPEN;
    for (i = 0; i < MAXNET; i++) if (N[i].used && !memcmp(N[i].bssid, f + 16, 6)) { n = &N[i]; break; }
    if (!n) {
        for (i = 0; i < MAXNET; i++) if (!N[i].used) { n = &N[i]; break; }
        if (!n) return;
        memset(n, 0, sizeof *n);
        n->used = 1;
        memcpy(n->bssid, f + 16, 6);
        n->rssi = -127;
    }
    if (ssid[0] || !n->ssid[0]) snprintf(n->ssid, sizeof n->ssid, "%s", ssid);
    n->chan = chan;
    n->sec = sec;
    n->bintval = f[24 + 8] | f[24 + 9] << 8;
    n->grp = tmp.grp; n->pw_ccmp = tmp.pw_ccmp; n->mfpr = tmp.mfpr; n->akm1 = tmp.akm1;   /* ৩৮র: akm1 */
    if (f[0] == 0x80 || rsn >= 0) n->h2e = tmp.h2e;          /* ৩৮য: beacon বা RSN-সহ probe response */
    if (f[0] == 0x80 || tmp.ht) { n->ht = tmp.ht; n->ht_mcs = tmp.ht_mcs; n->ht_sgi = tmp.ht_sgi; n->wmm = tmp.wmm; }   /* ৩৭ধ */
    if (rates) { n->rates = rates; n->basic = basic; }
    if (rssi > n->rssi || now_ms() - n->seen > 10000) n->rssi = rssi;
    n->hits++;
    n->seen = now_ms();
    conn_beacon(f, rssi);
}

/* ---------- ধাপ ৩৬ঘ: সংরক্ষিত নেটওয়ার্ক (পাসওয়ার্ড এই মেশিনের চাবিতে AES-CCM দিয়ে গোপন) ---------- */
/* ধাপ ৩৮র: pass ৬৫ → CRED_MAX (ওপরে) */
struct saved { char ssid[33], pass[CRED_MAX]; };
static struct saved SV[MAXSAVED];
static int nsv;

static int sv_key(uint8_t k[16])
{
    int fd = open(KEYFILE, O_RDONLY);
    if (fd >= 0) {
        int r = (int)read(fd, k, 16);
        close(fd);
        if (r == 16) return 0;
    }
    mkdir(WIFI_DIR, 0700);
    rnd(k, 16);
    fd = open(KEYFILE, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    if (write(fd, k, 16) != 16) { close(fd); return -1; }
    close(fd);
    return 0;
}

static void hexs(const uint8_t *p, int n, char *o)
{
    static const char h[] = "0123456789abcdef";
    int i;
    for (i = 0; i < n; i++) { o[2 * i] = h[p[i] >> 4]; o[2 * i + 1] = h[p[i] & 15]; }
    o[2 * n] = 0;
}

static int unhex(const char *s, uint8_t *o, int max)
{
    int n = 0;
    while (s[0] && s[1] && n < max) {
        unsigned v;
        if (sscanf(s, "%2x", &v) != 1) return -1;
        o[n++] = (uint8_t)v;
        s += 2;
    }
    return *s ? -1 : n;
}

static void sv_save(void)
{
    uint8_t k[16];
    FILE *f;
    int i;
    if (sv_key(k) < 0) { logf_("cannot make %s - saved networks not written", KEYFILE); return; }
    mkdir(WIFI_DIR, 0700);
    f = fopen(NETCONF ".new", "w");
    if (!f) { logf_("cannot write %s", NETCONF); return; }
    fprintf(f, "# rozwifid: saved WiFi networks (name in hex, password encrypted with %s - this machine only)\n", KEYFILE);
    for (i = 0; i < nsv; i++) {
        uint8_t blob[13 + CRED_MAX + 8], aad[7] = { 'r', 'o', 'z', 'w', 'i', 'f', 'i' };   /* ৩৮র: ৬৪ → CRED_MAX */
        char hs[70], hb[2 * sizeof blob + 1];
        int pl = (int)strlen(SV[i].pass);
        rnd(blob, 13);
        memcpy(blob + 13, SV[i].pass, (size_t)pl);
        aes_ccm(k, blob, aad, 7, blob + 13, (size_t)pl, blob + 13 + pl, 1);
        hexs((const uint8_t *)SV[i].ssid, (int)strlen(SV[i].ssid), hs);
        hexs(blob, 13 + pl + 8, hb);
        fprintf(f, "%s %s\n", hs, hb);
    }
    fclose(f);
    chmod(NETCONF ".new", 0600);
    rename(NETCONF ".new", NETCONF);
}

static void sv_load(void)
{
    uint8_t k[16];
    static char line[2 * (13 + CRED_MAX + 8) + 120];          /* ৩৮র: ৪০০ → বড় (Enterprise-এর লগইন-তথ্য) */
    FILE *f = fopen(NETCONF, "r");
    nsv = 0;
    if (!f) return;
    if (sv_key(k) < 0) { fclose(f); return; }
    while (nsv < MAXSAVED && fgets(line, sizeof line, f)) {
        static char hs[100], hb[2 * (13 + CRED_MAX + 8) + 4];   /* ৩৮র: ৩০০ → বড় */
        uint8_t s[33], blob[13 + CRED_MAX + 8], aad[7] = { 'r', 'o', 'z', 'w', 'i', 'f', 'i' };
        int sl, bl;
        if (line[0] == '#' || sscanf(line, "%99s %1250s", hs, hb) != 2) continue;
        sl = unhex(hs, s, 32);
        bl = unhex(hb, blob, (int)sizeof blob);
        if (sl <= 0 || bl < 21) continue;
        if (aes_ccm(k, blob, aad, 7, blob + 13, (size_t)(bl - 21), blob + bl - 8, 0) < 0) {
            logf_("saved network %d: password does not open (other machine's key?) - skipped", nsv + 1);
            continue;
        }
        memcpy(SV[nsv].ssid, s, (size_t)sl); SV[nsv].ssid[sl] = 0;
        memcpy(SV[nsv].pass, blob + 13, (size_t)(bl - 21)); SV[nsv].pass[bl - 21] = 0;
        nsv++;
    }
    fclose(f);
}

static int sv_find(const char *ssid)
{
    int i;
    for (i = 0; i < nsv; i++) if (!strcmp(SV[i].ssid, ssid)) return i;
    return -1;
}

static void sv_put(const char *ssid, const char *pass)    /* সামনে রাখা (শেষে যুক্ত হওয়াটা আগে) */
{
    int i = sv_find(ssid);
    if (i < 0) i = nsv < MAXSAVED ? nsv++ : MAXSAVED - 1;
    for (; i > 0; i--) SV[i] = SV[i - 1];
    snprintf(SV[0].ssid, sizeof SV[0].ssid, "%s", ssid);
    snprintf(SV[0].pass, sizeof SV[0].pass, "%s", pass);
    sv_save();
}

static int sv_del(const char *ssid)
{
    int i = sv_find(ssid);
    if (i < 0) return -1;
    for (; i < nsv - 1; i++) SV[i] = SV[i + 1];
    nsv--;
    memset(&SV[nsv], 0, sizeof SV[nsv]);
    sv_save();
    return 0;
}

/* ---------- প্যানেলের জন্য অবস্থা (rozwm, Settings পড়ে) ---------- */
static void state_write(void)
{
    FILE *f = fopen(STATEF ".new", "w");
    const char *st = S.fd < 0 || !S.ready ? "noadapter" : C.st == ST_UP ? "up" : C.st != ST_IDLE ? "connecting" : "off";
    if (!f) return;
    fprintf(f, "%s %d %s\n", st, C.st == ST_UP ? C.rssi : 0, C.st != ST_IDLE ? C.ssid : "-");
    fclose(f);
    rename(STATEF ".new", STATEF);
    C.state_at = now_ms();
}

/* ---------- কার্নেলের wlan0 (/dev/wlan0) ---------- */
static void tap_open(void)
{
    if (tapfd >= 0 || now_ms() < tap_retry) return;
#ifdef HOSTTEST
    tapfd = sim_tap();
#else
    tapfd = open("/dev/wlan0", O_RDWR);
#endif
    if (tapfd < 0) { if (!tap_retry) logf_("/dev/wlan0 missing (old kernel?) - no IP over WiFi"); tap_retry = now_ms() + 10000; }
}

static void tap_msg(const uint8_t *p, int n)
{
    if (tapfd >= 0 && write(tapfd, p, (size_t)n) < 0) logf_("wlan0 write: %s", strerror(errno));
}

/* ---------- পাঠানো ---------- */
static void hdr80211(uint8_t *f, uint8_t fc0, uint8_t fc1, const uint8_t *a1, const uint8_t *a2, const uint8_t *a3)
{
    f[0] = fc0; f[1] = fc1; f[2] = 0; f[3] = 0;
    memcpy(f + 4, a1, 6); memcpy(f + 10, a2, 6); memcpy(f + 16, a3, 6);
    f[22] = 0; f[23] = 0;                                     /* sequence: হার্ডওয়্যার */
}

static void tx_mgmt(uint8_t *f, int len)
{
    if (rtw_tx(&S, f, len, 1, 0, 63) < 0) { C.tx_err++; logf_("TX failed (mgmt 0x%02x)", f[0]); }
}

static void send_auth(void)
{
    uint8_t f[30 + 98 + 64 + 8];                              /* ৩৮য: +৮ — H2E-তে token-এর container element */
    hdr80211(f, 0xB0, 0, C.bssid, S.mac, C.bssid);
    f[24] = 0; f[25] = 0; f[26] = 1; f[27] = 0; f[28] = 0; f[29] = 0;   /* open, seq 1, status 0 */
    if (C.sae && C.commit_len) {                              /* ধাপ ৩৭ন: SAE commit (algorithm 3, seq 1) */
        int n = 30;
        f[24] = 3;
        if (C.h2e) f[28] = 126;                               /* ৩৮য: status 126 = SAE_HASH_TO_ELEMENT */
        f[n++] = C.commit[0]; f[n++] = C.commit[1];           /* group 19 */
        if (C.token_len && !C.h2e) { memcpy(f + n, C.token, (size_t)C.token_len); n += C.token_len; }   /* anti-clogging token */
        memcpy(f + n, C.commit + 2, 96); n += 96;             /* scalar, element */
        if (C.token_len && C.h2e) {                           /* ৩৮য: H2E-তে token শেষে, Anti-Clogging Token Container (ext 93) */
            f[n++] = 255; f[n++] = (uint8_t)(1 + C.token_len); f[n++] = 93;
            memcpy(f + n, C.token, (size_t)C.token_len); n += C.token_len;
        }
        tx_mgmt(f, n);
        return;
    }
    tx_mgmt(f, 30);
}

static void send_assoc(void)
{
    static const uint8_t rates[] = { 1, 8, 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24, 50, 4, 0x30, 0x48, 0x60, 0x6c };
    uint8_t f[200];
    int n = 24, l = (int)strlen(C.ssid);
    hdr80211(f, 0x00, 0, C.bssid, S.mac, C.bssid);
    f[n++] = 0x21; f[n++] = 0x04;                             /* ESS, short preamble, short slot */
    f[n++] = 10; f[n++] = 0;                                  /* listen interval */
    f[n++] = 0; f[n++] = (uint8_t)l; memcpy(f + n, C.ssid, (size_t)l); n += l;
    memcpy(f + n, rates, sizeof rates); n += (int)sizeof rates;
    if (C.wpa) { memcpy(f + n, C.ent ? my_rsn_ent : C.sae ? my_rsn_sae : my_rsn, sizeof my_rsn); n += (int)sizeof my_rsn; }   /* ৩৭ন: WPA3-এ AKM 8; ৩৮র: Enterprise-এ AKM 1 */
    if (C.sae && C.h2e) { memcpy(f + n, my_rsnxe, sizeof my_rsnxe); n += (int)sizeof my_rsnxe; }   /* ৩৮য */
    if (C.ht) {                                               /* ধাপ ৩৭ধ: 802.11n — AP HT আর WMM দুটোই দিলে */
        static const uint8_t htcap[28] = {
            45, 26,
            0x2C, 0x00,                                       /* 20 MHz, SM power save নেই, short GI (20 MHz) */
            0x1B,                                             /* A-MPDU: সর্বোচ্চ 64 KiB, ফাঁক 8 µs */
            0xFF, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01, 0, 0, 0,   /* MCS 0–7 (১ antenna), TX MCS set */
            0, 0, 0, 0, 0, 0, 0 };                            /* ext cap, TxBF, ASEL */
        static const uint8_t wmm_ie[9] = { 221, 7, 0x00, 0x50, 0xF2, 2, 0, 1, 0 };   /* WMM info, U-APSD নেই */
        memcpy(f + n, htcap, sizeof htcap); n += (int)sizeof htcap;
        memcpy(f + n, wmm_ie, sizeof wmm_ie); n += (int)sizeof wmm_ie;
    }
    tx_mgmt(f, n);
}

/* ধাপ ৩৭ন: MFP — চাবি থাকলে management ফ্রেম CCMP দিয়ে (802.11w: nonce-এর flag-এ management বিট 0x10) */
static void tx_mgmt_prot(uint8_t *f, int len)
{
    uint8_t o[24 + 8 + 400 + 8], aad[32], nonce[13], pn6[6];
    uint64_t pn;
    size_t al;
    int bl = len - 24;
    if (!(C.mfp && C.keys) || bl < 0 || bl > 400) { tx_mgmt(f, len); return; }
    pn = ++C.tx_pn;
    memcpy(o, f, 24);
    o[1] |= 0x40;
    o[24] = (uint8_t)pn; o[25] = (uint8_t)(pn >> 8); o[26] = 0; o[27] = 0x20;
    o[28] = (uint8_t)(pn >> 16); o[29] = (uint8_t)(pn >> 24); o[30] = (uint8_t)(pn >> 32); o[31] = (uint8_t)(pn >> 40);
    memcpy(o + 32, f + 24, (size_t)bl);
    memcpy(pn6, o + 24, 2); memcpy(pn6 + 2, o + 28, 4);
    al = ccmp_aad_nonce(o, 24, pn6, aad, nonce);
    nonce[0] |= 0x10;
    aes_ccm(C.ptk + 32, nonce, aad, al, o + 32, (size_t)bl, o + 32 + bl, 1);
    tx_mgmt(o, 24 + 8 + bl + 8);
}

/* ধাপ ৩৭ন: সুরক্ষিত management ফ্রেম খোলা (জায়গাতেই; CCMP হেডার সরিয়ে) — 0 = ঠিক */
static int rx_mgmt_unprotect(uint8_t *f, int *len)
{
    uint8_t aad[32], nonce[13], pn6[6];
    uint64_t pn;
    size_t al;
    int n = *len - 24 - 16;
    if (!(C.mfp && C.keys) || n < 0 || !(f[27] & 0x20)) return -1;
    pn6[0] = f[24]; pn6[1] = f[25]; memcpy(pn6 + 2, f + 28, 4);
    pn = (uint64_t)pn6[0] | (uint64_t)pn6[1] << 8 | (uint64_t)pn6[2] << 16 | (uint64_t)pn6[3] << 24 |
         (uint64_t)pn6[4] << 32 | (uint64_t)pn6[5] << 40;
    if (pn <= C.rx_pn_mgmt) return -1;                        /* পুরোনো (replay) */
    al = ccmp_aad_nonce(f, 24, pn6, aad, nonce);
    nonce[0] |= 0x10;
    if (aes_ccm(C.ptk + 32, nonce, aad, al, f + 32, (size_t)n, f + 32 + n, 0) < 0) return -1;
    C.rx_pn_mgmt = pn;
    memmove(f + 24, f + 32, (size_t)n);
    *len = 24 + n;
    f[1] &= (uint8_t)~0x40;
    return 0;
}

/* ধাপ ৩৭ন: SA Query (action category 8) — AP আমাদের এখনো চেনে কিনা (সুরক্ষা ছাড়া deauth এলে) */
static void send_sa_query(int action, uint16_t id)
{
    uint8_t f[28];
    hdr80211(f, 0xD0, 0, C.bssid, S.mac, C.bssid);
    f[24] = 8; f[25] = (uint8_t)action; f[26] = (uint8_t)id; f[27] = (uint8_t)(id >> 8);
    tx_mgmt_prot(f, 28);
}

#ifdef ROZOS_HAVE_MBEDTLS
static void send_sae_confirm(void)                        /* ধাপ ৩৭ন: SAE confirm (algorithm 3, seq 2) */
{
    uint8_t f[30 + 34];
    hdr80211(f, 0xB0, 0, C.bssid, S.mac, C.bssid);
    f[24] = 3; f[25] = 0; f[26] = 2; f[27] = 0; f[28] = 0; f[29] = 0;
    sae_confirm(&SAE, f + 30);
    tx_mgmt(f, 30 + 34);
}
#endif

static void send_deauth(int reason)
{
    uint8_t f[26];
    hdr80211(f, 0xC0, 0, C.bssid, S.mac, C.bssid);
    f[24] = (uint8_t)reason; f[25] = 0;
    tx_mgmt_prot(f, 26);                                      /* ৩৭ন: WPA3-তে সুরক্ষিত (আগে tx_mgmt) */
}

/* RSSI → হার (88E-তে firmware rate control নেই; হার্ডওয়্যার ব্যর্থ হলে নিচের হারে নামে — DATARATE_FB_LMT) */
static int pick_ridx(void)
{
    int want = C.rssi >= -60 ? 11 : C.rssi >= -66 ? 9 : C.rssi >= -72 ? 8 : C.rssi >= -78 ? 6 : C.rssi >= -84 ? 4 : 0;
    if (C.ht && C.ht_mcs && C.rssi >= -84) {              /* ধাপ ৩৭ধ: 802.11n — সংকেত দেখে MCS (AP যেগুলো নেয়) */
        int m = C.rssi >= -58 ? 7 : C.rssi >= -61 ? 6 : C.rssi >= -64 ? 5 : C.rssi >= -68 ? 4 :
                C.rssi >= -72 ? 3 : C.rssi >= -76 ? 2 : C.rssi >= -80 ? 1 : 0;
        while (m > 0 && !(C.ht_mcs & (1 << m))) m--;
        if (C.ht_mcs & (1 << m)) return RTWN_RIDX_HT_MCS(m);
    }
    while (want > 0 && C.rates && !(C.rates & (1u << want))) want--;
    return want;
}

/* data ফ্রেম পাঠানো — type = ethertype, payload; protect = CCMP দিয়ে (চাবি থাকলে) */
static int tx_data(const uint8_t *da, const uint8_t *sa, uint16_t type, const uint8_t *pl, int plen, int protect, int low_rate)
{
    uint8_t f[2400];
    int n = 24, body, seq = -1;
    if (plen < 0 || plen > 2304 - 8 - 16) return -1;
    hdr80211(f, 0x08, (uint8_t)(0x01 | (protect ? 0x40 : 0)), C.bssid, sa, da);
    if (C.wmm) {                                              /* ধাপ ৩৭ধ: QoS data (802.11n-এ দরকার), TID 0, sequence আমাদের */
        f[0] = 0x88;
        seq = C.qseq;
        C.qseq = (C.qseq + 1) & 0x0fff;
        f[22] = (uint8_t)(seq << 4); f[23] = (uint8_t)(seq >> 4);
        f[n++] = 0; f[n++] = 0;
    }
    if (protect) {
        uint64_t pn = ++C.tx_pn;
        f[n++] = (uint8_t)pn; f[n++] = (uint8_t)(pn >> 8); f[n++] = 0; f[n++] = 0x20;   /* keyid 0, ExtIV */
        f[n++] = (uint8_t)(pn >> 16); f[n++] = (uint8_t)(pn >> 24); f[n++] = (uint8_t)(pn >> 32); f[n++] = (uint8_t)(pn >> 40);
    }
    body = n;
    f[n++] = 0xAA; f[n++] = 0xAA; f[n++] = 0x03; f[n++] = 0; f[n++] = 0; f[n++] = 0;
    f[n++] = (uint8_t)(type >> 8); f[n++] = (uint8_t)type;
    memcpy(f + n, pl, (size_t)plen); n += plen;
    if (protect) {
        uint8_t aad[32], nonce[13], pn6[6];
        size_t al;
        memcpy(pn6, f + body - 8, 2); memcpy(pn6 + 2, f + body - 4, 4);   /* ৩৭ধ: QoS-এ হেডার ২৬ (আগে f + 24, f + 28) */
        al = ccmp_aad_nonce(f, (size_t)(body - 8), pn6, aad, nonce);
        aes_ccm(C.ptk + 32, nonce, aad, al, f + body, (size_t)(n - body), f + n, 1);
        n += 8;
    }
    C.last_tx = now_ms();
    if (rtw_tx2(&S, f, n, 0, low_rate ? 0 : C.ridx, 0, seq, seq >= 0) < 0) { C.tx_err++; return -1; }   /* ৩৭ধ: আগে rtw_tx */
    C.tx_ok++;
    return 0;
}

static void send_null(void)                               /* AP যেন আমাদের ভুলে না যায় */
{
    uint8_t f[24];
    hdr80211(f, 0x48, 0x01, C.bssid, S.mac, C.bssid);
    C.last_tx = now_ms();
    rtw_tx(&S, f, 24, 0, 0, 0);
}

/* ---------- সংযোগের ধাপ ---------- */
static void reply_waiter(const char *fmt, const char *arg)
{
    if (C.waiter < 0) return;
    say(C.waiter, fmt, arg);
    C.waiter = -1;
}

static void ba_reset_all(void);                               /* ধাপ ৩৭প: A-MPDU-র সাজানোর বাফার */

static void link_down(const char *why, int retry)
{
    static const uint8_t d = 'D';
    int was = C.st;
    if (was == ST_IDLE) return;
    if (C.st == ST_UP) tap_msg(&d, 1);
    if (S.fd >= 0 && S.ready && C.joined) rtw_leave(&S);
    C.joined = 0;
    C.st = ST_IDLE;
    C.keys = 0;
    C.have_snonce = 0;
    C.have_replay = 0;
    memset(C.ptk, 0, sizeof C.ptk);
    memset(C.gtk, 0, sizeof C.gtk);
    memset(C.igtk, 0, sizeof C.igtk);                         /* ৩৭ন */
    C.igtk_len = 0; C.saq_deadline = 0; C.rx_pn_mgmt = 0;
    ba_reset_all();                                           /* ৩৭প */
#ifdef ROZOS_HAVE_MBEDTLS
    if (C.eap_st) eap_free(&EAPS);                            /* ৩৮র: TLS-এর স্মৃতি, চাবি মোছা */
#endif
    C.eap_st = 0; C.eap_start_at = 0;
    snprintf(C.why, sizeof C.why, "%s", why);
    logf_("%s: %s (was %s)", C.ssid, why, st_name[was]);
    if (was != ST_UP) reply_waiter("ERR %s", why);
    if (retry && !C.user_off) {
        C.fails++;
        C.next_try = now_ms() + (C.fails < 3 ? 3000 : C.fails < 6 ? 15000 : 60000);
    } else if (!C.user_off) C.next_try = now_ms() + 60000;     /* যেমন ভুল পাসওয়ার্ড: তাড়াতাড়ি আবার নয় */
    state_write();
}

static void link_up(void)
{
    uint8_t m[7];
    C.st = ST_UP;
    C.up_since = C.last_rx = C.last_bcn = C.last_tx = now_ms();
    C.fails = 0;
    C.ridx = pick_ridx();
    m[0] = 'U';
    memcpy(m + 1, S.mac, 6);
    tap_open();
    tap_msg(m, 7);
    logf_("connected to \"%s\" (%02x:%02x:%02x:%02x:%02x:%02x, channel %d, %s, %d dBm, %d Mb/s) - wlan0 up, DHCP starts",
          C.ssid, C.bssid[0], C.bssid[1], C.bssid[2], C.bssid[3], C.bssid[4], C.bssid[5], C.chan, C.wpa ? WPA_NAME : "open",
          C.rssi, rtw_ridx_mbps(C.ridx));                   /* ৩৭ধ: আগে rtw_ridx_rate[C.ridx] / 2 */
    if (C.ht) logf_("802.11n (HT, 20 MHz) - MCS rates up to 65 Mb/s");
    sv_put(C.ssid, C.wpa ? C.pass : "");
    reply_waiter("OK connected to %s - getting an address (DHCP)", C.ssid);
    state_write();
}

static struct net *find_net(const char *ssid)
{
    struct net *b = NULL;
    int i;
    for (i = 0; i < MAXNET; i++)
        if (N[i].used && !strcmp(N[i].ssid, ssid) && now_ms() - N[i].seen < 90000 && (!b || N[i].rssi > b->rssi)) b = &N[i];
    return b;
}

static void do_scan(int fd, int dwell);
static void probe_ssid(const char *ssid);

/* যুক্ত হওয়া শুরু: ঠিক থাকলে 0, না হলে -1 (why-তে কারণ) */
static int conn_start(const char *ssid, const char *pass, int fd)
{
    struct net *n = find_net(ssid);
    if (C.st != ST_IDLE) link_down("switching network", 0);
    snprintf(C.ssid, sizeof C.ssid, "%s", ssid);
    snprintf(C.pass, sizeof C.pass, "%s", pass ? pass : "");
    if (!n) {
        if (fd >= 0) say(fd, "MSG Looking for \"%s\"...", ssid);
        do_scan(-1, 160);
        n = find_net(ssid);
    }
    if (!n && S.fd >= 0) {                                    /* ৩৭ত: লুকানো নেটওয়ার্ক — নাম দিয়ে জিজ্ঞেস */
        if (fd >= 0) say(fd, "MSG Not heard - asking for \"%s\" by name (a hidden network?)...", ssid);
        probe_ssid(ssid);
        n = find_net(ssid);
    }
    if (!n) { snprintf(C.why, sizeof C.why, "network \"%s\" not found (is it 2.4 GHz and in range?)", ssid); return -1; }
    /* ধাপ ৩৭ন: WPA3 (SAE) এখন চলে — আগে এখানে SEC_WPA3-ও ফেরানো হত */
    /* ধাপ ৩৮র: WPA2-Enterprise (SEC_ENT) এখন চলে — আগে এখানে SEC_ENT-ও ফেরানো হত */
    if (n->sec == SEC_WEP || n->sec == SEC_WPA) {
        snprintf(C.why, sizeof C.why, "\"%s\" uses %s - only OPEN, WPA2-Personal, WPA2-Enterprise and WPA3-Personal work for now", ssid, sec_name[n->sec]);
        return -1;
    }
    C.wpa = n->sec != SEC_OPEN;
    if (C.wpa) {
        size_t pl = strlen(C.pass);
        if (!n->pw_ccmp || n->grp != 4) {
            snprintf(C.why, sizeof C.why, "\"%s\" uses TKIP - set the router to WPA2 with AES (CCMP)", ssid);
            return -1;
        }
        C.sae = n->sec == SEC_WPA3;                           /* ধাপ ৩৭ন: শুধু-WPA3 রাউটার — SAE; WPA2/3 মিশ্রে আগের মতো WPA2 */
        C.mfp = C.sae;
        C.commit_len = C.token_len = C.sae_st = C.igtk_len = 0;
        C.ent = n->sec == SEC_ENT;                            /* ৩৮র */
        C.eap_st = 0; C.eap_starts = 0; C.eap_start_at = 0;
        if (C.ent) {                                          /* ৩৮র: WPA2-Enterprise — লগইন-তথ্য "\001eap\nidentity=…\npassword=…" */
#ifdef ROZOS_HAVE_MBEDTLS
            char tmp[CRED_MAX], *ln, *save = NULL;
            if (!n->akm1) { snprintf(C.why, sizeof C.why, "\"%s\" uses 802.1X with SHA-256 (WPA3-Enterprise) - not supported yet", ssid); return -1; }
            if (n->mfpr) { snprintf(C.why, sizeof C.why, "\"%s\" requires protected management frames with WPA2-Enterprise - not supported yet", ssid); return -1; }
            if (strncmp(C.pass, "\001eap\n", 5)) {
                snprintf(C.why, sizeof C.why, "\"%s\" is WPA2-Enterprise - give a username: wifi connect \"%s\" --user NAME PASSWORD", ssid, ssid);
                return -1;
            }
            memset(&ECFG, 0, sizeof ECFG);
            snprintf(tmp, sizeof tmp, "%s", C.pass + 5);
            for (ln = strtok_r(tmp, "\n", &save); ln; ln = strtok_r(NULL, "\n", &save)) {
                char *v = strchr(ln, '=');
                if (!v) continue;
                *v++ = 0;
                if (!strcmp(ln, "identity")) snprintf(ECFG.identity, sizeof ECFG.identity, "%s", v);
                else if (!strcmp(ln, "password")) snprintf(ECFG.password, sizeof ECFG.password, "%s", v);
                else if (!strcmp(ln, "anon")) snprintf(ECFG.anon, sizeof ECFG.anon, "%s", v);
                else if (!strcmp(ln, "ca")) snprintf(ECFG.ca, sizeof ECFG.ca, "%s", v);
                else if (!strcmp(ln, "domain")) snprintf(ECFG.domain, sizeof ECFG.domain, "%s", v);
                else if (!strcmp(ln, "method")) ECFG.method = !strcmp(v, "peap") ? 25 : !strcmp(v, "ttls") ? 21 : 0;
            }
            memset(tmp, 0, sizeof tmp);
            if (!ECFG.identity[0]) { snprintf(C.why, sizeof C.why, "WPA2-Enterprise needs a username (--user)"); return -1; }
#else
            snprintf(C.why, sizeof C.why, "\"%s\" is WPA2-Enterprise - this rozwifid was built without Mbed TLS", ssid);
            return -1;
#endif
        }
        C.h2e = C.sae && n->h2e;                              /* ৩৮য: রাউটার H2E বললে hash-to-element, নইলে hunting-and-pecking */
        if (C.ent) { /* ৩৮র: পাসওয়ার্ড/PMK EAP-এর পরে (eapol_rx) */ }
        else if (C.sae) {
#ifdef ROZOS_HAVE_MBEDTLS
            if (pl < 1 || pl > 63) { snprintf(C.why, sizeof C.why, "a WPA3 password is 1 to 63 characters"); return -1; }
            sae_free(&SAE);
            if (sae_init(&SAE) != 0 ||
                (C.h2e ? sae_pwe_h2e(&SAE, S.mac, n->bssid, (const uint8_t *)ssid, strlen(ssid), C.pass, pl, NULL, 0)
                       : sae_pwe(&SAE, S.mac, n->bssid, C.pass, pl)) != 0 ||
                sae_commit(&SAE, NULL, NULL, C.commit) != 0) {
                snprintf(C.why, sizeof C.why, "WPA3 (SAE) setup failed");
                return -1;
            }
            C.commit_len = 98;
            C.sae_st = 1;
#else
            snprintf(C.why, sizeof C.why, "\"%s\" is WPA3-only - this rozwifid was built without Mbed TLS", ssid);
            return -1;
#endif
        } else {
        /* আগের মতো (WPA2) — শুধু PMF বাধ্যতামূলক WPA2 রাউটার এখনো নয় */
        if (n->mfpr) { snprintf(C.why, sizeof C.why, "\"%s\" requires protected management frames with WPA2 - not supported yet", ssid); return -1; }
        if (pl == 64 && unhex(C.pass, C.pmk, 32) == 32) { }
        else if (pl < 8 || pl > 63) { snprintf(C.why, sizeof C.why, "a WPA2 password is 8 to 63 characters"); return -1; }
        else wpa_pmk(C.pass, (const uint8_t *)ssid, strlen(ssid), C.pmk);
        }
    } else {
        C.sae = C.mfp = 0;                                    /* ৩৭ন */
        C.h2e = 0;                                            /* ৩৮য */
        C.ent = 0; C.eap_st = 0;                              /* ৩৮র */
    }
    memcpy(C.bssid, n->bssid, 6);
    C.chan = n->chan;
    C.rssi = n->rssi;
    C.rates = n->rates;
    C.basic = n->basic;
    C.bintval = n->bintval;
    C.wmm = n->wmm && n->ht;                                  /* ধাপ ৩৭ধ: 802.11n শুধু HT + WMM দুটো থাকলে */
    C.ht = C.wmm;
    C.ht_mcs = n->ht_mcs;
    C.qseq = 0;
    C.tries = 0;
    C.user_off = 0;
    C.keys = 0;
    C.tx_pn = 0;
    memset(C.rx_pn_u, 0, sizeof C.rx_pn_u);
    C.rx_pn_g = 0;
    rtw_set_chan(&S, C.chan);
    rtw_set_bssid(&S, C.bssid);
    rtwn_write_2(&S, R92C_RXFLTMAP2, 0xffff);               /* এই BSSID-এর data এখনই (AP association-এর পরপরই EAPOL ১/৪ পাঠায়) */
    C.st = ST_AUTH;
    C.deadline = now_ms() + 400;
    logf_("connecting to \"%s\" (%02x:%02x:%02x:%02x:%02x:%02x, channel %d, %s, %d dBm)", ssid, C.bssid[0], C.bssid[1],
          C.bssid[2], C.bssid[3], C.bssid[4], C.bssid[5], C.chan, sec_name[n->sec], C.rssi);
    send_auth();
    state_write();
    return 0;
}

static void eapol_eap_send(int type, const uint8_t *eap, int n);   /* ৩৮র */

/* সময় পেরোলে আবার পাঠানো / ছেড়ে দেওয়া */
static void conn_tick(void)
{
    long t = now_ms();
    if (C.st == ST_AUTH || C.st == ST_ASSOC) {
        if (t < C.deadline) return;
        if (++C.tries >= 4) {
            if (C.st == ST_AUTH && C.sae && C.sae_st == 2) { link_down("WPA3: the router did not confirm - wrong password?", 0); return; }   /* ৩৭ন */
            link_down(C.st == ST_AUTH ? "the access point did not answer (authentication)" :
                                        "the access point did not answer (association)", 1); return; }
        C.deadline = t + 400;
#ifdef ROZOS_HAVE_MBEDTLS
        if (C.st == ST_AUTH && C.sae && C.sae_st == 2) send_sae_confirm(); else   /* ৩৭ন */
#endif
        if (C.st == ST_AUTH) send_auth(); else send_assoc();
    } else if (C.st == ST_KEYS) {
        if (C.ent && C.eap_st == 1) {                         /* ৩৮র: 802.1X লগইন চলছে */
            if (C.eap_start_at && t >= C.eap_start_at) {      /* AP চায়নি — EAPOL-Start (৩ বার পর্যন্ত) */
                if (C.eap_starts++ < 3) { logf_("802.1X: asking the access point to start the login (EAPOL-Start)"); eapol_eap_send(1, NULL, 0); C.eap_start_at = t + 3000; }
                else C.eap_start_at = 0;
            }
#ifdef ROZOS_HAVE_MBEDTLS
            if (t >= C.deadline) link_down(EAPS.tls_on ? "WPA2-Enterprise login timed out (the login server did not answer)" :
                                                         "the access point did not start the 802.1X login", 1);
#endif
            return;
        }
        if (t >= C.deadline) link_down(C.have_snonce ? (C.sae ? "WPA3 handshake failed" : "WPA2 handshake failed - wrong password?") :
                                       (C.sae ? "the access point did not start the WPA3 handshake" : "the access point did not start the WPA2 handshake"), 1);   /* ৩৭ন */
    } else if (C.st == ST_UP) {
        long last = C.last_bcn > C.last_rx ? C.last_bcn : C.last_rx;
        if (t - last > 12000) { link_down("signal lost (no beacons for 12 s)", 1); return; }
        if (t - C.last_tx > 25000) send_null();
        if (C.saq_deadline && t >= C.saq_deadline) {          /* ৩৭ন: SA Query-র উত্তর নেই — AP আমাদের ভুলে গেছে */
            if (++C.saq_tries >= 3) { link_down("the access point forgot us (no SA Query answer)", 1); return; }
            send_sa_query(0, C.saq_id);
            C.saq_deadline = t + 1000;
        }
        if (t - C.state_at > 5000) state_write();
    }
}

static void conn_joined(int aid)
{
    C.aid = aid;
    rtw_join(&S, C.bssid, aid, C.bintval, C.basic);
    C.joined = 1;
    if (!C.wpa) { link_up(); return; }
    C.st = ST_KEYS;
    C.deadline = now_ms() + 5000;
#ifdef ROZOS_HAVE_MBEDTLS
    if (C.ent) {                                              /* ৩৮র: আগে 802.1X লগইন (EAP), তারপর WPA2-র চাবি */
        eap_setup(&EAPS, &ECFG, logf_);
        C.eap_st = 1;
        C.eap_start_at = now_ms() + 1500;                     /* AP নিজে না চাইলে EAPOL-Start */
        C.deadline = now_ms() + 30000;
        logf_("associated (AID %d) - logging in (802.1X, user \"%s\")", aid, ECFG.identity);
        state_write();
        return;
    }
#endif
    logf_("associated (AID %d) - waiting for the WPA2 handshake", aid);
    state_write();
}

static void conn_beacon(const uint8_t *f, int rssi)
{
    if (C.st == ST_IDLE || memcmp(f + 16, C.bssid, 6)) return;
    C.last_bcn = now_ms();
    C.rssi = (C.rssi * 7 + rssi) / 8;
    if (C.st == ST_UP) C.ridx = pick_ridx();
}

/* ---------- ধাপ ৩৬গ: EAPOL-Key (802.11-2016 12.7.2, 4-way handshake 12.7.6, group key 12.7.7) ---------- */
#define KI_VER     0x0007
#define KI_PAIR    0x0008
#define KI_INSTALL 0x0040
#define KI_ACK     0x0080
#define KI_MIC     0x0100
#define KI_SECURE  0x0200
#define KI_ENC     0x1000

static void eapol_send(uint16_t ki, const uint8_t *nonce, const uint8_t *kd, int kdlen, int protect)
{
    uint8_t o[99 + 64], mic[20];
    int body = 95 + kdlen;
    memset(o, 0, sizeof o);
    o[0] = 1; o[1] = 3; o[2] = (uint8_t)(body >> 8); o[3] = (uint8_t)body;
    o[4] = 2;                                                 /* RSN descriptor */
    o[5] = (uint8_t)(ki >> 8); o[6] = (uint8_t)ki;
    memcpy(o + 9, C.replay, 8);
    if (nonce) memcpy(o + 17, nonce, 32);
    o[97] = (uint8_t)(kdlen >> 8); o[98] = (uint8_t)kdlen;
    if (kdlen) memcpy(o + 99, kd, (size_t)kdlen);
#ifdef ROZOS_HAVE_MBEDTLS
    if (C.sae) {                                              /* ধাপ ৩৭ন: AKM 8 — version 0, MIC = AES-128-CMAC(KCK) */
        ki &= (uint16_t)~KI_VER;
        o[5] = (uint8_t)(ki >> 8); o[6] = (uint8_t)ki;
        aes_cmac(C.ptk, o, (size_t)(4 + body), mic);
    } else
#endif
    hmac_sha1(C.ptk, 16, o, (size_t)(4 + body), mic);
    memcpy(o + 81, mic, 16);
    tx_data(C.bssid, S.mac, 0x888E, o, 4 + body, protect, 1);
}

static void gtk_from_kd(const uint8_t *kd, int l, const uint8_t *rsc)
{
    int i;
    for (i = 0; i + 2 <= l;) {
        int id = kd[i], len = kd[i + 1];
        if (id == 0xdd && len == 0 && i + 2 == l) break;      /* padding */
        if (i + 2 + len > l) break;
        if (id == 0xdd && len >= 6 + 16 && kd[i + 2] == 0x00 && kd[i + 3] == 0x0f && kd[i + 4] == 0xac && kd[i + 5] == 1) {
            C.gtk_idx = kd[i + 6] & 3;
            C.gtk_len = len - 6 > 32 ? 32 : len - 6;
            memcpy(C.gtk, kd + i + 8, (size_t)C.gtk_len);
            C.rx_pn_g = (uint64_t)rsc[0] | (uint64_t)rsc[1] << 8 | (uint64_t)rsc[2] << 16 | (uint64_t)rsc[3] << 24 |
                        (uint64_t)rsc[4] << 32 | (uint64_t)rsc[5] << 40;
            if (C.rx_pn_g) C.rx_pn_g--;                       /* RSC = পরের প্রত্যাশিত, তাই সমানটাও নেওয়া যায় */
        }
        /* ধাপ ৩৭ন: IGTK KDE (00-0F-AC:9) — key id (2), IPN (6), IGTK (16): BIP দিয়ে broadcast deauth যাচাই */
        if (id == 0xdd && len >= 4 + 2 + 6 + 16 && kd[i + 2] == 0x00 && kd[i + 3] == 0x0f && kd[i + 4] == 0xac && kd[i + 5] == 9) {
            int k;
            C.igtk_idx = kd[i + 6] | kd[i + 7] << 8;
            C.ipn = 0;
            for (k = 5; k >= 0; k--) C.ipn = C.ipn << 8 | kd[i + 8 + k];
            memcpy(C.igtk, kd + i + 14, 16);
            C.igtk_len = 16;
        }
        i += 2 + len;
    }
}

/* ধাপ ৩৮র: EAPOL-এ EAP প্যাকেট (type 0) বা EAPOL-Start (type 1, eap = NULL) */
static void eapol_eap_send(int type, const uint8_t *eap, int n)
{
    uint8_t o[4 + 1100];
    if (n > 1100) return;
    o[0] = 1; o[1] = (uint8_t)type;                           /* 802.1X-2001 */
    o[2] = (uint8_t)(n >> 8); o[3] = (uint8_t)n;
    if (n) memcpy(o + 4, eap, (size_t)n);
    tx_data(C.bssid, S.mac, 0x888E, o, 4 + n, 0, 1);
}

static void eapol_rx(uint8_t *p, int len)
{
    uint16_t ki;
    int body, kdlen;
    uint8_t mic[16], h[20], kd[256];
#ifdef ROZOS_HAVE_MBEDTLS
    if (C.ent && C.st == ST_KEYS && len >= 4 && p[1] == 0) {  /* ৩৮র: 802.1X লগইন (EAP) */
        static uint8_t out[1100];
        int bl = p[2] << 8 | p[3], ol = 0, r;
        if (C.eap_st != 1 || 4 + bl > len) return;
        r = eap_rx(&EAPS, p + 4, bl, out, &ol);
        if (ol > 0) eapol_eap_send(0, out, ol);
        C.eap_start_at = 0;
        C.deadline = now_ms() + 15000;
        if (r < 0) {
            char w[160];
            snprintf(w, sizeof w, "WPA2-Enterprise login failed: %s", EAPS.why[0] ? EAPS.why : "the server said no");
            link_down(w, 0);
            return;
        }
        if (r == 1) {
            memcpy(C.pmk, EAPS.msk, 32);                      /* PMK = MSK-এর প্রথম ৩২ বাইট (802.11 §12.7.1.3) */
            C.eap_st = 2;
            eap_free(&EAPS);
            C.deadline = now_ms() + 5000;
            logf_("802.1X login accepted - waiting for the WPA2 handshake");
        }
        return;
    }
    if (C.ent && C.eap_st != 2 && len >= 2 && p[1] == 3) return;   /* ৩৮র: লগইনের আগে চাবি নয় */
#endif
    if (!C.wpa || C.st < ST_KEYS || len < 99 || p[1] != 3) return;
    body = p[2] << 8 | p[3];
    if (4 + body > len || body < 95 || p[4] != 2) return;
    len = 4 + body;
    ki = (uint16_t)(p[5] << 8 | p[6]);
    kdlen = p[97] << 8 | p[98];
    if (99 + kdlen > len) return;
    if ((ki & KI_VER) != (C.sae ? 0 : 2)) {                  /* ৩৭ন: WPA3 (AKM 8)-এ version 0 */
        link_down(C.sae ? "the router sent WPA3 keys in an unexpected format" : "the router wants WPA (TKIP) keys - set it to WPA2 with AES", 1);
        return;
    }
    if (C.have_replay && memcmp(p + 9, C.replay, 8) <= 0) { logf_("EAPOL: old replay counter - ignored"); return; }
    if (ki & KI_MIC) {                                        /* মেলানো (MIC ঘর শূন্য করে) */
        if (!C.have_snonce) return;
        memcpy(mic, p + 81, 16);
        memset(p + 81, 0, 16);
#ifdef ROZOS_HAVE_MBEDTLS
        if (C.sae) aes_cmac(C.ptk, p, (size_t)len, h);       /* ৩৭ন */
        else
#endif
        hmac_sha1(C.ptk, 16, p, (size_t)len, h);
        if (memcmp(h, mic, 16)) {
            logf_("EAPOL: MIC does not match - the password is probably wrong");
            if (!(ki & KI_PAIR) || C.st != ST_UP) link_down("wrong WiFi password (the handshake did not match)", 0);
            return;
        }
    }
    if (kdlen && (ki & KI_ENC)) {
        if (kdlen > (int)sizeof kd || kdlen < 24 || kdlen % 8 || aes_unwrap(C.ptk + 16, p + 99, (size_t)kdlen, kd) < 0) {
            logf_("EAPOL: key data does not decrypt");
            return;
        }
        kdlen -= 8;
    } else if (kdlen) {
        if (kdlen > (int)sizeof kd) return;
        memcpy(kd, p + 99, (size_t)kdlen);
    }
    if (ki & KI_PAIR) {
        if ((ki & KI_ACK) && !(ki & KI_MIC)) {                /* বার্তা ১ */
            if (!C.have_snonce || memcmp(C.anonce, p + 17, 32)) {
                memcpy(C.anonce, p + 17, 32);
                rnd(C.snonce, 32);
                C.have_snonce = 1;
#ifdef ROZOS_HAVE_MBEDTLS
                if (C.sae) sae_ptk(C.pmk, C.bssid, S.mac, C.anonce, C.snonce, C.ptk);   /* ৩৭ন: KDF-SHA256 */
                else
#endif
                wpa_ptk(C.pmk, C.bssid, S.mac, C.anonce, C.snonce, C.ptk);
            }
            memcpy(C.replay, p + 9, 8);
            C.have_replay = 1;
            logf_("%s: message 1/4 - sending 2/4", WPA_NAME);
            if (C.sae && C.h2e) {                             /* ৩৮য: assoc-এর মতো RSN IE + RSNXE (802.11-2020 §12.7.6.3) */
                uint8_t kd[sizeof my_rsn_sae + sizeof my_rsnxe];
                memcpy(kd, my_rsn_sae, sizeof my_rsn_sae);
                memcpy(kd + sizeof my_rsn_sae, my_rsnxe, sizeof my_rsnxe);
                eapol_send(KI_MIC | KI_PAIR | 2, C.snonce, kd, (int)sizeof kd, 0);
            } else
            eapol_send(KI_MIC | KI_PAIR | 2, C.snonce, C.ent ? my_rsn_ent : C.sae ? my_rsn_sae : my_rsn, (int)sizeof my_rsn, 0);   /* ৩৭ন; ৩৮র: Enterprise-এ AKM 1 (assoc-এর একই) */
            C.deadline = now_ms() + 5000;
            return;
        }
        if ((ki & (KI_ACK | KI_MIC | KI_INSTALL)) == (KI_ACK | KI_MIC | KI_INSTALL)) {   /* বার্তা ৩ */
            if (memcmp(C.anonce, p + 17, 32)) { logf_("%s: message 3/4 with another ANonce - ignored", WPA_NAME); return; }
            memcpy(C.replay, p + 9, 8);
            C.have_replay = 1;
            gtk_from_kd(kd, kdlen, p + 65);
            eapol_send(KI_MIC | KI_SECURE | KI_PAIR | 2, NULL, NULL, 0, 0);
            if (!C.keys) {
                C.keys = 1;
                C.tx_pn = 0;
                memset(C.rx_pn_u, 0, sizeof C.rx_pn_u);
                logf_("%s: message 3/4 - keys installed (group key %d, %d bytes%s)", WPA_NAME, C.gtk_idx, C.gtk_len,
                      C.igtk_len ? ", management key too" : "");
                if (!C.gtk_len) logf_("%s: no group key in message 3 - broadcasts will be dropped", WPA_NAME);
                link_up();
            }
            return;
        }
        return;
    }
    if ((ki & (KI_ACK | KI_MIC)) == (KI_ACK | KI_MIC) && C.keys) {   /* group key (নতুন চাবি) */
        memcpy(C.replay, p + 9, 8);
        gtk_from_kd(kd, kdlen, p + 65);
        logf_("%s: new group key %d", WPA_NAME, C.gtk_idx);
        eapol_send(KI_MIC | KI_SECURE | 2, NULL, NULL, 0, 1);
    }
}

/* ---------- পাওয়া ফ্রেম ---------- */
/* একটা MSDU (LLC/SNAP সহ) — EAPOL হলে হ্যান্ডশেকে, নইলে wlan0-তে। da/sa = গন্তব্য/উৎস (A-MSDU-তে উপ-ফ্রেমের)
 * ধাপ ৩৭প: rx_data-র শেষ অংশ আলাদা করা (A-MSDU-র প্রতিটা উপ-ফ্রেমের জন্য একই পথ) */
static void rx_msdu(const uint8_t *da, const uint8_t *sa, const uint8_t *pl, int n, int prot)
{
    if (n < 8 || pl[0] != 0xAA || pl[1] != 0xAA || pl[2] != 0x03) return;   /* LLC/SNAP */
    if ((pl[6] << 8 | pl[7]) == 0x888E) { eapol_rx((uint8_t *)pl + 8, n - 8); return; }
    if (C.wpa && !prot) { C.rx_bad++; return; }                /* WPA2-তে খোলা ফ্রেম নেওয়া নয় */
    if (C.st != ST_UP || !memcmp(sa, S.mac, 6)) return;        /* নিজের broadcast ফিরে এলে বাদ */
    {
        uint8_t e[1 + 14 + 2304];
        int el = n - 6;                                       /* SNAP ৬ বাইট বাদ, type থাকে */
        if (el < 2 || 13 + el > (int)sizeof e - 1) return;
        e[0] = 'F';
        memcpy(e + 1, da, 6);                                 /* DA = A1 */
        memcpy(e + 7, sa, 6);                                 /* SA = A3 */
        memcpy(e + 13, pl + 6, (size_t)el);
        tap_msg(e, 13 + el);
        C.rx_ok++;
    }
}

static void rx_data(uint8_t *f, int len)
{
    int hlen = 24, qos = (f[0] & 0x80) != 0, tid = 16, prot = (f[1] & 0x40) != 0, n;
    uint8_t *pl;
    if ((f[1] & 3) != 2 || memcmp(f + 10, C.bssid, 6)) return;   /* AP থেকে (FromDS) */
    if (f[0] & 0x40) { C.last_rx = now_ms(); return; }         /* null data */
    if (qos) { hlen += 2; tid = f[24] & 0x0f; if (f[1] & 0x80) hlen += 4; }
    if (len < hlen + 8) return;
    C.last_rx = now_ms();
    if (prot) {
        const uint8_t *h = f + hlen;
        uint8_t pn6[6], aad[32], nonce[13];
        uint64_t pn, *last;
        size_t al;
        int group = f[4] & 1;
        if (!C.keys || !(h[3] & 0x20) || len < hlen + 8 + 8 + 8) { C.rx_bad++; return; }
        if (group && (!C.gtk_len || (h[3] >> 6) != C.gtk_idx)) { C.rx_bad++; return; }
        pn6[0] = h[0]; pn6[1] = h[1]; memcpy(pn6 + 2, h + 4, 4);
        pn = (uint64_t)pn6[0] | (uint64_t)pn6[1] << 8 | (uint64_t)pn6[2] << 16 | (uint64_t)pn6[3] << 24 |
             (uint64_t)pn6[4] << 32 | (uint64_t)pn6[5] << 40;
        last = group ? &C.rx_pn_g : &C.rx_pn_u[tid];
        if (pn <= *last) { C.rx_bad++; return; }               /* পুরোনো (replay) */
        al = ccmp_aad_nonce(f, (size_t)hlen, pn6, aad, nonce);
        n = len - hlen - 16;
        if (aes_ccm(group ? C.gtk : C.ptk + 32, nonce, aad, al, f + hlen + 8, (size_t)n, f + hlen + 8 + n, 0) < 0) {
            C.rx_bad++;
            return;
        }
        *last = pn;
        pl = f + hlen + 8;
    } else {
        pl = f + hlen;
        n = len - hlen;
    }
    /* ধাপ ৩৭প: A-MSDU (QoS control-এর বিট ৭) — কয়েকটা প্যাকেট এক ফ্রেমে: প্রতিটা DA(6) SA(6) দৈর্ঘ্য(2) +
     * LLC/SNAP-সহ প্যাকেট, শেষেরটা বাদে ৪-বাইটে প্যাড। আগে এমন ফ্রেম LLC না মেলায় বাদ পড়ত */
    if (qos && (f[24] & 0x80)) {
        int off = 0;
        if (C.wpa && !prot) { C.rx_bad++; return; }
        while (off + 14 <= n) {
            int sl = pl[off + 12] << 8 | pl[off + 13];
            if (off + 14 + sl > n) { C.rx_bad++; break; }
            rx_msdu(pl + off, pl + off + 6, pl + off + 14, sl, prot);
            if (C.st == ST_IDLE) return;                      /* EAPOL-এ সংযোগ ভেঙে গেলে */
            off += (14 + sl + 3) & ~3;
        }
        C.amsdu++;
        return;
    }
    rx_msdu(f + 4, f + 16, pl, n, prot);                      /* DA = A1, SA = A3 */
}

/* ---------- ধাপ ৩৭প: A-MPDU (Block Ack) গ্রহণ ----------
 * AP একসাথে অনেকগুলো ফ্রেম (A-MPDU) পাঠায়; Block Ack-এর উত্তর চিপ নিজেই দেয় (Realtek MAC), কিন্তু হারানো ফ্রেম
 * আবার পাঠালে ক্রম বদলে আসে — তাই প্রতি TID-এ সাজানোর বাফার (mac80211-এর মতো): sequence number দেখে জমিয়ে ক্রমে
 * দেওয়া (ডিক্রিপ্ট আর PN-এর replay যাচাই ক্রমে হয় — rx_data)। ফাঁক ১০০ ms-এ না ভরলে বাদ দিয়ে এগোনো।
 * AP-র BAR (Block Ack Request) জানালা সরায়, DELBA বন্ধ করে। /etc/wifi/no-ampdu থাকলে আগের মতো "না" (status 37). */
#define BA_RING 64                                            /* ৪০৯৬-কে ভাগ করে — sn & 63 = ঘর */
#define BA_HOLD_MS 100
#define SN_LESS(a, b) ((((a) - (b)) & 0xfff) > 2048)
struct ba_tid {
    int on;
    uint16_t head, size;                                      /* পরের প্রত্যাশিত sn, জানালা (≤ ৬৪) */
    int stored;
    uint8_t *fr[BA_RING];
    uint16_t fl[BA_RING];
    long ft[BA_RING];
};
static struct ba_tid BA[8];
static uint64_t ba_sessions, ba_reordered, ba_dups, ba_holes;

static void ba_give(struct ba_tid *b, int i)                  /* ঘরের ফ্রেম ক্রমে দেওয়া (মালিকানা নিয়ে) */
{
    uint8_t *p = b->fr[i];
    b->fr[i] = NULL;
    b->stored--;
    if (p) { rx_data(p, b->fl[i]); free(p); }
}

static void ba_move_to(struct ba_tid *b, uint16_t nh)         /* head → nh; মাঝের জমাগুলো ক্রমে, ফাঁক বাদ */
{
    while (b->on && SN_LESS(b->head, nh)) {
        int i = b->head & (BA_RING - 1);
        b->head = (b->head + 1) & 0xfff;
        if (b->fr[i]) ba_give(b, i);
        else if (b->stored > 0) ba_holes++;                   /* পরে জমা আছে অথচ এটা আসেনি = হারানো */
    }
}

static void ba_release(struct ba_tid *b)                      /* head থেকে টানা যতগুলো জমা আছে */
{
    while (b->on && b->fr[b->head & (BA_RING - 1)]) {
        int i = b->head & (BA_RING - 1);
        b->head = (b->head + 1) & 0xfff;
        ba_give(b, i);
    }
}

static void ba_stop(int tid, int flush)
{
    struct ba_tid *b = &BA[tid];
    int i;
    if (!b->on) return;
    if (flush) { ba_move_to(b, (b->head + b->size) & 0xfff); }  /* বাকি জমাগুলো ক্রমে */
    for (i = 0; i < BA_RING; i++) { free(b->fr[i]); b->fr[i] = NULL; }
    b->stored = 0;
    b->on = 0;
}

static void ba_reset_all(void)
{
    int t;
    for (t = 0; t < 8; t++) ba_stop(t, 0);
}

static void ba_start(int tid, uint16_t ssn, int size)
{
    struct ba_tid *b = &BA[tid];
    ba_stop(tid, 1);
    b->head = ssn & 0xfff;
    b->size = (uint16_t)size;
    b->on = 1;
    ba_sessions++;
}

/* QoS data (TID-এ সেশন চালু): সাজানো */
static void ba_rx(uint8_t *f, int len, int tid)
{
    struct ba_tid *b = &BA[tid];
    uint16_t sn = (uint16_t)((f[22] | f[23] << 8) >> 4);
    int i;
    uint8_t *p;
    if (SN_LESS(sn, b->head)) { ba_dups++; return; }          /* পুরোনো / আবার পাঠানো, আগেই দেওয়া হয়েছে */
    if (!SN_LESS(sn, (b->head + b->size) & 0xfff)) {          /* জানালার বাইরে — জানালা সরানো */
        ba_move_to(b, (uint16_t)((sn - b->size + 1) & 0xfff));
        if (!b->on) return;
    }
    i = sn & (BA_RING - 1);
    if (b->fr[i]) { ba_dups++; return; }
    if (sn == b->head) {                                      /* ঠিক ক্রমে — সরাসরি */
        b->head = (b->head + 1) & 0xfff;
        rx_data(f, len);
        ba_release(b);
        return;
    }
    p = malloc((size_t)len);
    if (!p) { rx_data(f, len); return; }
    memcpy(p, f, (size_t)len);
    b->fr[i] = p;
    b->fl[i] = (uint16_t)len;
    b->ft[i] = now_ms();
    b->stored++;
    ba_reordered++;
}

/* BAR: AP জানাল এর আগের sn আর আসবে না */
static void ba_bar(const uint8_t *f, int len)
{
    int tid;
    if (len < 20 || memcmp(f + 10, C.bssid, 6) || memcmp(f + 4, S.mac, 6)) return;
    tid = f[17] >> 4;
    if (tid >= 8 || !BA[tid].on) return;
    ba_move_to(&BA[tid], (uint16_t)((f[18] | f[19] << 8) >> 4));
    ba_release(&BA[tid]);
}

/* ১০০ ms ধরে ফাঁক না ভরলে বাদ দিয়ে এগোনো (main loop থেকে) */
static void ba_tick(void)
{
    int t;
    long now = now_ms();
    for (t = 0; t < 8; t++) {
        struct ba_tid *b = &BA[t];
        while (b->on && b->stored > 0) {
            int k, i = -1;
            for (k = 0; k < b->size; k++) if (b->fr[(b->head + k) & (BA_RING - 1)]) { i = (b->head + k) & (BA_RING - 1); break; }
            if (i < 0) { b->stored = 0; break; }              /* হওয়ার কথা নয় */
            if (now - b->ft[i] < BA_HOLD_MS) break;
            ba_move_to(b, (uint16_t)((b->head + k) & 0xfff));
            ba_release(b);
        }
    }
}

static void rx_frame(uint8_t *f, int len, int rssi)
{
    int type = f[0] & 0x0c, sub = f[0] & 0xf0;
    if (f[0] == 0x84 && C.st == ST_UP) { ba_bar(f, len); return; }   /* ৩৭প: BAR (২০ বাইট) */
    if (len < 24) return;
    if (type == 0 && (sub == 0x80 || sub == 0x50)) { got_beacon(f, len, rssi, S.chan); return; }
    if (C.st == ST_IDLE || len < 24) return;
    if (type == 0x08) {
        int tid = f[24] & 0x0f;                               /* ৩৭প: Block Ack সেশনের TID হলে সাজিয়ে */
        if ((f[0] & 0xC0) == 0x80 && len >= 26 && !(f[4] & 1) && tid < 8 && BA[tid].on && (f[1] & 3) == 2 &&
            !memcmp(f + 10, C.bssid, 6)) { ba_rx(f, len, tid); return; }
        rx_data(f, len);
        return;
    }
#ifdef ROZOS_HAVE_MBEDTLS
    /* ধাপ ৩৭ন: WPA3 — সবার জন্য (broadcast) deauth/disassoc শুধু BIP-এর MIC ঠিক থাকলে */
    if (type == 0 && (sub == 0xC0 || sub == 0xA0) && (f[4] & 1) && !memcmp(f + 10, C.bssid, 6) && C.mfp && C.igtk_len &&
        C.st == ST_UP) {
        uint64_t ipn;
        if (bip_check(C.igtk, f, len, &ipn) == 0 && ipn > C.ipn) {
            char w[80];
            C.ipn = ipn;
            snprintf(w, sizeof w, "the access point disconnected everyone (%s, reason %d)", sub == 0xC0 ? "deauth" : "disassoc",
                     f[24] | f[25] << 8);
            link_down(w, 1);
        }
        return;
    }
#endif
    if (type != 0 || memcmp(f + 4, S.mac, 6) || memcmp(f + 10, C.bssid, 6)) return;
    if (f[1] & 0x40) {                                        /* ৩৭ন: সুরক্ষিত management ফ্রেম (WPA3) */
        if (rx_mgmt_unprotect(f, &len) != 0) return;
        sub = f[0] & 0xf0;
    } else if (C.mfp && C.keys && (sub == 0xC0 || sub == 0xA0 ||
               (sub == 0xD0 && len > 24 && f[24] != 4 && f[24] != 7 && f[24] != 127))) {
        /* সুরক্ষা ছাড়া robust ফ্রেম — কেউ নকল করতে পারে; deauth হলে SA Query দিয়ে AP-কে জিজ্ঞেস */
        if ((sub == 0xC0 || sub == 0xA0) && !C.saq_deadline) {
            rnd(&C.saq_id, 2);
            C.saq_tries = 0;
            C.saq_deadline = now_ms() + 1000;
            send_sa_query(0, C.saq_id);
            logf_("unprotected %s (reason %d) - asking the access point (SA Query)", sub == 0xC0 ? "deauth" : "disassoc",
                  f[24] | f[25] << 8);
        }
        return;
    }
    if (sub == 0xD0 && len >= 28 && f[24] == 8) {             /* ৩৭ন: SA Query */
        uint16_t id = (uint16_t)(f[26] | f[27] << 8);
        if (f[25] == 0) send_sa_query(1, id);                /* AP জিজ্ঞেস করছে — আছি */
        else if (f[25] == 1 && C.saq_deadline && id == C.saq_id) { C.saq_deadline = 0; logf_("SA Query answered - still connected"); }
        return;
    }
#ifdef ROZOS_HAVE_MBEDTLS
    if (sub == 0xB0 && C.st == ST_AUTH && len >= 30 && C.sae && (f[24] | f[25] << 8) == 3) {   /* ৩৭ন: SAE */
        int seq = f[26] | f[27] << 8, status = f[28] | f[29] << 8, bl = len - 30;
        const uint8_t *b = f + 30;
        if (seq == 1) {
            if (status == 76 && bl > 2) {                     /* anti-clogging token চাইছে */
                if (C.h2e && bl >= 5 && b[2] == 255 && b[4] == 93 && b[3] >= 1 && 4 + b[3] <= bl) {   /* ৩৮য: H2E — container element-এ */
                    C.token_len = b[3] - 1 > (int)sizeof C.token ? (int)sizeof C.token : b[3] - 1;
                    memcpy(C.token, b + 5, (size_t)C.token_len);
                } else {
                C.token_len = bl - 2 > (int)sizeof C.token ? (int)sizeof C.token : bl - 2;
                memcpy(C.token, b + 2, (size_t)C.token_len);
                }
                logf_("WPA3: the router asked for an anti-clogging token - commit again");
                C.tries = 0; C.deadline = now_ms() + 400;
                send_auth();
                return;
            }
            if (status == 126 && !C.h2e) {                    /* ৩৮য: রাউটার H2E চায় (beacon-এ বলেনি) — H2E দিয়ে আবার commit */
                sae_free(&SAE);
                if (sae_init(&SAE) != 0 || sae_pwe_h2e(&SAE, S.mac, C.bssid, (const uint8_t *)C.ssid, strlen(C.ssid), C.pass, strlen(C.pass), NULL, 0) != 0 ||
                    sae_commit(&SAE, NULL, NULL, C.commit) != 0) { link_down("WPA3 (SAE H2E) setup failed", 1); return; }
                C.h2e = 1;
                C.token_len = 0;
                logf_("WPA3: the router wants SAE hash-to-element - commit again with H2E");
                C.tries = 0; C.deadline = now_ms() + 400;
                send_auth();
                return;
            }
            if (status == 126 && C.h2e) status = 0;          /* ৩৮য: H2E-তে রাউটারের commit-এর status 126 = ঠিক আছে */
            if (status) {
                char w[100];
                snprintf(w, sizeof w, status == 77 ? "WPA3: the router wants another SAE group (only group 19 here)" :
                         status == 126 ? "WPA3: the router needs SAE hash-to-element (H2E) - not supported yet" :
                         "WPA3: the router refused our SAE commit (status %d)", status);
                link_down(w, 1);
                return;
            }
            if (C.sae_st == 2) { send_sae_confirm(); return; }    /* AP আবার commit পাঠাল — confirm আবার */
            if (sae_process_commit(&SAE, b, (size_t)bl) != 0) { link_down("WPA3: the router's SAE commit is not valid", 1); return; }
            C.sae_st = 2;
            C.tries = 0; C.deadline = now_ms() + 400;
            send_sae_confirm();
            return;
        }
        if (seq == 2 && C.sae_st == 2) {
            if (status) { char w[80]; snprintf(w, sizeof w, "WPA3: the router refused our SAE confirm (status %d)", status); link_down(w, 0); return; }
            if (sae_check_confirm(&SAE, b, (size_t)bl) != 0) { link_down("WPA3: the router's confirm did not match - wrong password?", 0); return; }
            memcpy(C.pmk, SAE.pmk, 32);
            C.sae_st = 3;
            logf_("WPA3: SAE%s done (PMKID %02x%02x%02x%02x...) - associating", C.h2e ? " (H2E)" : "", SAE.pmkid[0], SAE.pmkid[1], SAE.pmkid[2], SAE.pmkid[3]);   /* ৩৮য: H2E লেখা */
            C.st = ST_ASSOC;
            C.tries = 0;
            C.deadline = now_ms() + 400;
            send_assoc();
        }
        return;
    }
#endif
    if (sub == 0xB0 && C.st == ST_AUTH && len >= 30) {        /* authentication */
        int seq = f[26] | f[27] << 8, status = f[28] | f[29] << 8;
        if (seq != 2) return;
        if (status) { char w[64]; snprintf(w, sizeof w, "the access point refused us (authentication status %d)", status); link_down(w, 1); return; }
        C.st = ST_ASSOC;
        C.tries = 0;
        C.deadline = now_ms() + 400;
        send_assoc();
        return;
    }
    if ((sub == 0x10 || sub == 0x30) && C.st == ST_ASSOC && len >= 30) {   /* (re)association response */
        int status = f[26] | f[27] << 8;
        if (status) {
            char w[80];
            snprintf(w, sizeof w, "the access point refused us (association status %d%s)", status,
                     status == 17 ? ": too many devices" : status == 18 ? ": rates" :
                     status == 30 ? ": it still has our old connection - trying again" : "");   /* ৩৭ন: 30 (MFP) */
            link_down(w, 1);
            return;
        }
        conn_joined((f[28] | f[29] << 8) & 0x3fff);
        return;
    }
    /* ধাপ ৩৭ধ: Block Ack (A-MPDU) চাওয়া — "না" (status 37): ফ্রেম ক্রম বদলে এলে সাজানোর বাফার এখনো নেই;
     * উত্তর না দিলে AP বারবার চায়। AP তখন একটা একটা ফ্রেম পাঠায় (HT হারেই)।
     * ধাপ ৩৭প: এখন সাজানোর বাফার আছে — "হ্যাঁ" (status 0), জানালা ≤ ৬৪, immediate policy। /etc/wifi/no-ampdu থাকলে
     * বা delayed policy / TID ≥ 8 চাইলে আগের মতো "না" */
    if (sub == 0xD0 && C.st >= ST_KEYS && len >= 24 + 9 && f[24] == 3 && f[25] == 0) {
        uint8_t r[24 + 9];
        int tid = (f[27] >> 2) & 15, bufsz = ((f[27] >> 6) | (f[28] << 2)) & 0x3ff, size, ok;
        uint16_t ssn = (uint16_t)((f[31] | f[32] << 8) >> 4), param;
        ok = C.ht && tid < 8 && (f[27] & 2) && access(WIFI_DIR "/no-ampdu", F_OK) != 0;
        size = bufsz == 0 || bufsz > BA_RING ? BA_RING : bufsz;
        hdr80211(r, 0xD0, 0, C.bssid, S.mac, C.bssid);
        r[24] = 3; r[25] = 1; r[26] = f[26];                  /* ADDBA response, একই dialog token */
        if (ok) {
            r[27] = 0; r[28] = 0;                             /* status: সফল */
            param = (uint16_t)((f[27] | f[28] << 8) & 0x3f);  /* A-MSDU বিট, policy, TID — যেমন চেয়েছিল */
            param |= (uint16_t)(size << 6);
            r[29] = (uint8_t)param; r[30] = (uint8_t)(param >> 8);
            r[31] = f[29]; r[32] = f[30];                     /* timeout */
            ba_start(tid, ssn, size);
        } else {
            r[27] = 37; r[28] = 0;                            /* status: request declined */
            memcpy(r + 29, f + 27, 4);                        /* BA parameter set, timeout — যেমন চেয়েছিল */
        }
        tx_mgmt_prot(r, 24 + 9);                              /* ৩৭ন: WPA3-তে সুরক্ষিত */
        if (ok) logf_("block ack (A-MPDU) for TID %d accepted - window %d, start %d", tid, size, ssn);
        else logf_("block ack (A-MPDU) for TID %d declined", tid);
        return;
    }
    /* ধাপ ৩৭প: DELBA — AP (originator) সেশন শেষ করল: জমাগুলো ক্রমে দিয়ে বন্ধ */
    if (sub == 0xD0 && C.st >= ST_KEYS && len >= 24 + 6 && f[24] == 3 && f[25] == 2) {
        int tid = f[27] >> 4;
        if ((f[27] & 0x08) && tid < 8 && BA[tid].on) {
            ba_stop(tid, 1);
            logf_("block ack (A-MPDU) for TID %d ended by the access point (reason %d)", tid, f[28] | f[29] << 8);
        }
        return;
    }
    if ((sub == 0xC0 || sub == 0xA0) && len >= 26) {          /* deauth / disassoc */
        char w[80];
        snprintf(w, sizeof w, "the access point disconnected us (%s, reason %d)", sub == 0xC0 ? "deauth" : "disassoc",
                 f[24] | f[25] << 8);
        if (C.st == ST_KEYS) snprintf(w, sizeof w, "%s handshake failed - wrong password? (%s reason %d)", WPA_NAME,
                                      sub == 0xC0 ? "deauth" : "disassoc", f[24] | f[25] << 8);
        link_down(w, 1);
    }
}

/* RX টুকরো পড়া আর ফ্রেম ভাগ করা (rx_chunk একবার; rx_for = ms পর্যন্ত, scan-এ) */
static int rx_frames;
static int rx_chunk(void)                                 /* -1 = ডোঙ্গল খুলে নেওয়া হয়েছে */
{
    static uint8_t buf[32768];
    int n = (int)pread(S.fd, buf, sizeof buf, RTW_RXOFF), off;
    if (n <= 0) return n < 0 && errno == ENODEV ? -1 : 0;
    for (off = 0; off >= 0 && off < n;) {
        struct rtw_rx rx;
        off = rtw_rx_next(&S, buf, n, off, &rx);
        if (off < 0) break;
        rx_frames++;
        if (rx.crcerr || rx.len < 24) continue;               /* ৩৭প: ২০ বাইটের BAR-ও (আগে < 28 বাদ) */
        rx_frame((uint8_t *)rx.frame, rx.len - 4, rx.rssi);    /* FCS বাদ */
    }
    return 0;
}

static void rx_for(int ms)
{
    long end = now_ms() + ms;
    while (S.fd >= 0) {
        struct pollfd pf;
        int left = (int)(end - now_ms());
        if (left <= 0) break;
        pf.fd = S.fd; pf.events = POLLIN; pf.revents = 0;
        if (poll(&pf, 1, left) <= 0) continue;
        if (rx_chunk() < 0) return;
    }
}

/* ---------- ডোঙ্গল ---------- */
static void dev_close(const char *why)
{
    if (C.st != ST_IDLE) { C.joined = 0; link_down("the WiFi dongle was unplugged", 1); }
    if (S.fd >= 0) close(S.fd);
    S.fd = -1;
    S.ready = 0;
    if (why) logf_("adapter closed: %s", why);
    retry_at = now_ms() + 2000;
    state_write();
}

static void dev_try(void)
{
    uint16_t inf[4];
    long t0 = now_ms();
    int fd = open(RTW_PATH, O_RDWR);
    if (fd < 0) { retry_at = now_ms() + 2000; return; }
    memset(&S, 0, sizeof S);
    S.fd = fd;
    S.log = logf_;
    if (pread(fd, inf, sizeof inf, 0x20000) == (ssize_t)sizeof inf) { usb_vid = inf[0]; usb_pid = inf[1]; S.ntx = inf[2]; usb_speed = inf[3]; }
    if (S.ntx < 1) S.ntx = 1;
    S.maxpkt = usb_speed == 3 ? 512 : 64;
    S.chip = usb_vid == 0x0bda && usb_pid == 0xf179 ? RTW_88F : RTW_88E;   /* ধাপ ৪২ঠ */
    logf_("dongle %04x:%04x (%s) found, %d bulk out", usb_vid, usb_pid, CHIP_NAME, S.ntx);
    if (rtw_read_rom(&S) < 0) logf_("eFuse read had errors (MAC may be wrong)");
    logf_("eFuse: MAC %02x:%02x:%02x:%02x:%02x:%02x \"%s\", crystal %d, board %d, regulatory %d, thermal %d",
          S.mac[0], S.mac[1], S.mac[2], S.mac[3], S.mac[4], S.mac[5], S.name, S.crystalcap, S.board_type,
          S.regulatory, S.thermal);
    if (rtw_init(&S) < 0) {
        fails++;
        logf_("init failed (%d register errors) - try %d", S.err, fails);
        close(fd);
        S.fd = -1;
        retry_at = now_ms() + (fails < 3 ? 3000 : 30000);
        return;
    }
    fails = 0;
    logf_("adapter ready in %ld ms (%d register errors)", now_ms() - t0, S.err);
    C.next_try = now_ms() + 500;                              /* সংরক্ষিত নেটওয়ার্কে যুক্ত হওয়া */
    C.fails = 0;
    state_write();
}

/* ---------- নিজে থেকে যুক্ত হওয়া (৩৬ঘ) ---------- */
static void auto_connect(void)
{
    int i, best = -1, brssi = -200;
    if (S.fd < 0 || !S.ready || C.st != ST_IDLE || C.user_off || !nsv || now_ms() < C.next_try) return;
    do_scan(-1, 130);
    if (S.fd < 0) return;
    for (i = 0; i < nsv; i++) {
        struct net *n = find_net(SV[i].ssid);
        if (n && n->rssi > brssi) { best = i; brssi = n->rssi; }
    }
    if (best < 0) {                                           /* ৩৭ত: লুকানো নেটওয়ার্ক শোনা গেলে সংরক্ষিতগুলো নাম দিয়ে */
        int hidden = 0;
        for (i = 0; i < MAXNET; i++) if (N[i].used && !N[i].ssid[0] && now_ms() - N[i].seen < 90000) hidden = 1;
        for (i = 0; hidden && i < nsv && S.fd >= 0; i++) {
            struct net *n;
            probe_ssid(SV[i].ssid);
            n = find_net(SV[i].ssid);
            if (n && n->rssi > brssi) { best = i; brssi = n->rssi; }
        }
        if (S.fd < 0) return;
    }
    if (best < 0) {
        C.next_try = now_ms() + (C.fails < 3 ? 20000 : 60000);
        C.fails++;
        return;
    }
    logf_("auto-connect: \"%s\" is here (%d dBm)", SV[best].ssid, brssi);
    if (conn_start(SV[best].ssid, SV[best].pass, -1) < 0) {
        logf_("auto-connect: %s", C.why);
        C.fails++;
        C.next_try = now_ms() + 60000;
    }
}

/* ---------- ক্লায়েন্ট ---------- */
static struct cli { int fd; char buf[2048]; int n; } cl[MAXCLI];   /* ৩৮র: ৫১২ → ২০৪৮ (Enterprise-এর লগইন-তথ্য hex-এ) */

static void net_lines(int fd)
{
    int i, j, idx[MAXNET], k = 0;
    for (i = 0; i < MAXNET; i++) if (N[i].used) idx[k++] = i;
    for (i = 1; i < k; i++)                                   /* সংকেত অনুযায়ী সাজানো */
        for (j = i; j > 0 && N[idx[j]].rssi > N[idx[j - 1]].rssi; j--) { int t = idx[j]; idx[j] = idx[j - 1]; idx[j - 1] = t; }
    for (i = 0; i < k; i++) {
        struct net *n = &N[idx[i]];
        say(fd, "NET %02X:%02X:%02X:%02X:%02X:%02X %d %d %s %s", n->bssid[0], n->bssid[1], n->bssid[2], n->bssid[3],
            n->bssid[4], n->bssid[5], n->chan, n->rssi, sec_name[n->sec], n->ssid[0] ? n->ssid : "(hidden)");
    }
}

static void do_scan(int fd, int dwell)
{
    static const int chans[] = { 1, 6, 11, 2, 7, 3, 8, 4, 9, 5, 10, 12, 13 };
    unsigned c;
    long t0 = now_ms();
    int cnt = 0, i;
    for (i = 0; i < MAXNET; i++) if (N[i].used && now_ms() - N[i].seen > 60000) N[i].used = 0;
    if (fd >= 0) say(fd, "MSG Listening on 13 channels (about %d seconds)...", (int)(13 * dwell / 1000) + 1);
    rx_frames = 0;
    rtw_scan_mode(&S, 1);
    for (c = 0; c < sizeof chans / sizeof chans[0] && S.fd >= 0; c++) {
        rtw_set_chan(&S, chans[c]);
        rx_for(dwell);
    }
    if (S.fd >= 0) {
        rtw_scan_mode(&S, 0);
        if (C.st != ST_IDLE) { rtw_set_chan(&S, C.chan); C.last_bcn = now_ms(); }   /* যুক্ত থাকলে নিজের চ্যানেলে ফেরা */
    }
    for (i = 0; i < MAXNET; i++) if (N[i].used && N[i].seen >= t0) cnt++;
    logf_("scan: %d frames, %d networks, %ld ms, %d register errors", rx_frames, cnt, now_ms() - t0, S.err);
    if (fd < 0) return;
    if (S.fd < 0) { say(fd, "ERR the WiFi dongle was unplugged"); return; }
    net_lines(fd);
    if (!cnt) say(fd, "OK No WiFi network heard (%d frames). Is the router on 2.4 GHz? (this dongle has no 5 GHz)", rx_frames);
    else say(fd, "OK %d network(s)", cnt);
}

/* ৩৭ত: লুকানো নেটওয়ার্ক (beacon-এ নাম ফাঁকা) — প্রতিটা চ্যানেলে এই নামে probe request; রাউটার নামসহ probe response
 * দেয়, got_beacon (sub 0x50) তালিকায় নামটা বসায়, তারপর যুক্ত হওয়া আগের মতো। যুক্ত থাকলে নিজের চ্যানেলে ফেরে। */
static void probe_ssid(const char *ssid)
{
    static const uint8_t bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
    static const uint8_t rates[] = { 1, 8, 0x82, 0x84, 0x8b, 0x96, 0x0c, 0x12, 0x18, 0x24, 50, 4, 0x30, 0x48, 0x60, 0x6c };
    static const int chans[] = { 1, 6, 11, 2, 7, 3, 8, 4, 9, 5, 10, 12, 13 };
    uint8_t f[100];
    int n = 24, l = (int)strlen(ssid);
    unsigned c;
    long t0 = now_ms();
    if (l <= 0 || l > 32 || S.fd < 0) return;
    hdr80211(f, 0x40, 0, bcast, S.mac, bcast);
    f[n++] = 0; f[n++] = (uint8_t)l; memcpy(f + n, ssid, (size_t)l); n += l;
    memcpy(f + n, rates, sizeof rates); n += (int)sizeof rates;
    rtw_scan_mode(&S, 1);
    for (c = 0; c < sizeof chans / sizeof chans[0] && S.fd >= 0; c++) {
        rtw_set_chan(&S, chans[c]);
        tx_mgmt(f, n);
        rx_for(40);
        if (S.fd < 0) break;
        tx_mgmt(f, n);                                        /* দ্বিতীয়বার (প্রথমটা হারালে) */
        rx_for(60);
    }
    if (S.fd >= 0) {
        rtw_scan_mode(&S, 0);
        if (C.st != ST_IDLE) { rtw_set_chan(&S, C.chan); C.last_bcn = now_ms(); }
    }
    logf_("probe for \"%s\": %s, %ld ms", ssid, find_net(ssid) ? "answered" : "no answer", now_ms() - t0);
}

static void conn_line(int fd)
{
    say(fd, "CONN %s|%s|%02X:%02X:%02X:%02X:%02X:%02X|%d|%d|%s|%d|%s", st_name[C.st], C.st != ST_IDLE ? C.ssid : "-",
        C.bssid[0], C.bssid[1], C.bssid[2], C.bssid[3], C.bssid[4], C.bssid[5], C.chan, C.rssi,
        C.st == ST_IDLE ? "-" : C.wpa ? WPA_NAME : "OPEN", C.st == ST_UP ? rtw_ridx_mbps(C.ridx) : 0, C.why[0] ? C.why : "-");
}

static void cli_cmd(int fd, char *line)
{
    char *a = line, *b;
    while (*a == ' ') a++;
    b = a;
    while (*b && *b != ' ') b++;
    if (*b) *b++ = 0;
    while (*b == ' ') b++;
    if (!*a) { say(fd, "ERR empty command"); return; }
    if (!strcmp(a, "ping")) { say(fd, "OK rozwifid"); return; }
    if (!strcmp(a, "stop")) {
#ifndef HOSTTEST
        struct ucred u;
        socklen_t ul = sizeof u;
        if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &u, &ul) < 0 || u.uid) { say(fd, "ERR only an administrator can stop the WiFi service"); return; }   /* ধাপ ৪২দ */
#endif
        say(fd, "OK stopping");
        logf_("stop asked");
        if (C.st != ST_IDLE) { if (C.joined) send_deauth(3); C.user_off = 1; link_down("the WiFi service stopped", 0); }
        unlink(STATEF);
        exit(0);
    }
    if (!strcmp(a, "saved")) {                                /* ৩৬ঘ: সংরক্ষিত নেটওয়ার্ক (ডোঙ্গল ছাড়াও) */
        int i;
        for (i = 0; i < nsv; i++) say(fd, "SAVED %s %s", !strncmp(SV[i].pass, "\001eap\n", 5) ? "WPA2-ENT" : SV[i].pass[0] ? "WPA2" : "OPEN", SV[i].ssid);   /* ৩৮র */
        say(fd, "OK %d saved network(s)", nsv);
        return;
    }
    if (!strcmp(a, "forget")) {
        uint8_t s[33];
        int sl = unhex(b, s, 32);
        if (sl <= 0) { say(fd, "ERR forget needs a network name"); return; }
        s[sl] = 0;
        if (C.st != ST_IDLE && !strcmp(C.ssid, (char *)s)) {
            if (C.joined) send_deauth(3);
            C.user_off = 1;
            link_down("forgotten", 0);
        }
        if (sv_del((char *)s) < 0) say(fd, "ERR \"%s\" is not saved", s);
        else { logf_("forgot \"%s\"", s); say(fd, "OK forgot %s", s); }
        return;
    }
    if (S.fd < 0 || !S.ready) {
        if (!strcmp(a, "status")) { say(fd, "NOADAPTER"); say(fd, "OK"); return; }
        say(fd, S.fd < 0 && fails ? "ERR the WiFi dongle did not start - see /var/log/rozwifid.log" :
                "ERR no WiFi dongle - plug in the USB WiFi (lsusb shows it as \"wifi\")");
        return;
    }
    if (!strcmp(a, "status")) {
        say(fd, "ADAPTER %02X:%02X:%02X:%02X:%02X:%02X|%s %04x:%04x|%d.%d", S.mac[0], S.mac[1], S.mac[2], S.mac[3],
            S.mac[4], S.mac[5], CHIP_NAME, usb_vid, usb_pid, S.fwver, S.fwsub);
        conn_line(fd);
        if (C.st == ST_UP) say(fd, "OK connected to %s", C.ssid);
        else if (C.st != ST_IDLE) say(fd, "OK connecting to %s (%s)", C.ssid, st_name[C.st]);
        else say(fd, "OK not connected%s%s", C.why[0] ? " - last: " : "", C.why);
        return;
    }
    if (!strcmp(a, "info")) {
        say(fd, "MSG Chip:          Realtek %s (USB %04x:%04x, %s)", CHIP_NAME, usb_vid, usb_pid,
            usb_speed == 3 ? "480 Mb/s" : usb_speed == 1 ? "12 Mb/s" : "USB");
        say(fd, "MSG MAC address:   %02X:%02X:%02X:%02X:%02X:%02X", S.mac[0], S.mac[1], S.mac[2], S.mac[3], S.mac[4], S.mac[5]);
        say(fd, "MSG Name in ROM:   %s", S.name[0] ? S.name : "-");
        say(fd, "MSG Firmware:      %d.%d (%s)", S.fwver, S.fwsub, S.chip == RTW_88F ? RTW_FW_88F : RTW_FW);
        say(fd, "MSG Band:          2.4 GHz, 802.11b/g/n, 1 antenna (up to 150 Mb/s)");
        say(fd, "MSG Channel now:   %d", S.chan);
        say(fd, "MSG Bulk out:      %d  (queues: high %d, normal %d, low %d pages)", S.ntx, S.nhq, S.nnq, S.nlq);
        say(fd, "MSG Calibration:   crystal %d, thermal %d, board %d, regulatory %d", S.crystalcap, S.thermal, S.board_type, S.regulatory);
        say(fd, "MSG TX power (CCK, per group): %d %d %d %d %d %d", S.cck_tx_pwr[0], S.cck_tx_pwr[1], S.cck_tx_pwr[2],
            S.cck_tx_pwr[3], S.cck_tx_pwr[4], S.cck_tx_pwr[5]);
        say(fd, "MSG Register errors: %d", S.err);
        if (C.st == ST_UP)
            say(fd, "MSG Connection:    \"%s\" %s, channel %d, %d dBm, sending at %d Mb/s, up %ld s", C.ssid,
                C.wpa ? (C.sae ? (C.h2e ? "WPA3 (SAE H2E, protected management)" : "WPA3 (SAE, protected management)") : C.ent ? "WPA2-Enterprise (802.1X, CCMP)" : "WPA2 (CCMP)") : "open",   /* ৩৮য; ৩৮র */ C.chan, C.rssi, rtw_ridx_mbps(C.ridx), (now_ms() - C.up_since) / 1000);
        else say(fd, "MSG Connection:    %s%s%s", st_name[C.st], C.why[0] ? " - last: " : "", C.why);
        say(fd, "MSG Frames:        in %llu (dropped %llu), out %llu (failed %llu)", (unsigned long long)C.rx_ok,
            (unsigned long long)C.rx_bad, (unsigned long long)C.tx_ok, (unsigned long long)C.tx_err);
        {                                                     /* ধাপ ৩৭প: A-MPDU / A-MSDU */
            int t, on = 0;
            for (t = 0; t < 8; t++) on += BA[t].on;
            say(fd, "MSG A-MPDU:        %d session(s) open, %llu started; reordered %llu, duplicates %llu, gaps %llu; A-MSDU %llu",
                on, (unsigned long long)ba_sessions, (unsigned long long)ba_reordered, (unsigned long long)ba_dups,
                (unsigned long long)ba_holes, (unsigned long long)C.amsdu);
        }
        say(fd, "MSG Saved networks: %d (%s)", nsv, NETCONF);
        say(fd, "MSG Log:           %s", DLOG);
        say(fd, "OK");
        return;
    }
    if (!strcmp(a, "scan")) {
        int d = *b ? atoi(b) : 220;
        if (C.st != ST_IDLE && C.st != ST_UP) { say(fd, "ERR busy connecting - try again in a few seconds"); return; }
        if (d < 110) d = 110;
        if (d > 1000) d = 1000;
        do_scan(fd, d);
        return;
    }
    if (!strcmp(a, "list")) { net_lines(fd); say(fd, "OK"); return; }
    if (!strcmp(a, "reg")) {                                  /* ডিবাগ: reg ADDR (hex) */
        unsigned addr = (unsigned)strtoul(b, NULL, 16);
        say(fd, "OK 0x%04x = 0x%08x", addr, rtwn_read_4(&S, addr));
        return;
    }
    if (!strcmp(a, "connect")) {                              /* connect SSIDHEX [PASSHEX] */
        char *p2 = strchr(b, ' ');
        static uint8_t s[33], pw[CRED_MAX];                   /* ৩৮র: ৬৫ → CRED_MAX (Enterprise-এর লগইন-তথ্য) */
        int sl, pl = 0, k;
        if (p2) *p2++ = 0;
        sl = unhex(b, s, 32);
        if (sl <= 0) { say(fd, "ERR connect needs a network name"); return; }
        s[sl] = 0;
        if (p2 && *p2) { pl = unhex(p2, pw, CRED_MAX - 1); if (pl < 0) { say(fd, "ERR bad password"); return; } }
        pw[pl] = 0;
        if (!pl && (k = sv_find((char *)s)) >= 0) { pl = (int)strlen(SV[k].pass); memcpy(pw, SV[k].pass, (size_t)pl + 1); }
        if (C.waiter >= 0 && C.waiter != fd) say(C.waiter, "ERR another connect started");
        C.waiter = -1;
        if (conn_start((char *)s, (char *)pw, fd) < 0) { logf_("connect \"%s\": %s", s, C.why); say(fd, "ERR %s", C.why); return; }
        C.waiter = fd;
        say(fd, "MSG Connecting to %s...", s);
        return;
    }
    if (!strcmp(a, "disconnect")) {
        if (C.st == ST_IDLE) { C.user_off = 1; say(fd, "OK not connected (auto-connect paused until `wifi connect`)"); return; }
        if (C.joined) send_deauth(3);
        C.user_off = 1;
        link_down("disconnected by the user", 0);
        say(fd, "OK disconnected (auto-connect paused until `wifi connect`)");
        return;
    }
    say(fd, "ERR unknown command \"%s\"", a);
}

static void tap_rx(void)
{
    uint8_t e[1600];
    int n = (int)read(tapfd, e, sizeof e);
    if (n < 0 && errno != EINTR && errno != EAGAIN) { logf_("wlan0 read: %s", strerror(errno)); close(tapfd); tapfd = -1; tap_retry = now_ms() + 5000; return; }
    if (n < 14 || C.st != ST_UP) return;
    tx_data(e, e + 6, (uint16_t)(e[12] << 8 | e[13]), e + 14, n - 14, C.wpa, 0);
}

int main(void)
{
    struct sockaddr_un sa;
    int i, lfd, fd = wifid_connect();
#ifndef HOSTTEST
    if (geteuid() != 0) { if (fd >= 0) close(fd); fprintf(stderr, "rozwifid: only root starts this (init does it)\n"); return 1; }   /* ধাপ ৪২দ */
#endif
    if (fd >= 0) { close(fd); fprintf(stderr, "rozwifid: already running\n"); return 0; }
    signal(SIGPIPE, SIG_IGN);
    mkdir("/var", 0755); mkdir("/var/log", 0755);
    dlog = fopen(DLOG, "a");
    lfd = socket(AF_UNIX, SOCK_STREAM, 0);
    memset(&sa, 0, sizeof sa);
    sa.sun_family = AF_UNIX;
    strcpy(sa.sun_path, WIFID_SOCK);
    unlink(WIFID_SOCK);
    if (lfd < 0 || bind(lfd, (struct sockaddr *)&sa, sizeof sa) < 0 || listen(lfd, 8) < 0) {
        fprintf(stderr, "rozwifid: cannot listen on %s: %s\n", WIFID_SOCK, strerror(errno));
        return 1;
    }
    for (i = 0; i < MAXCLI; i++) cl[i].fd = -1;
    S.fd = -1;
    logf_("rozwifid started");
    sv_load();
    if (nsv) logf_("%d saved network(s)", nsv);
    tap_open();
    dev_try();
    state_write();
    for (;;) {
        struct pollfd pf[MAXCLI + 3];
        int np = 0, r, rtw_i = -1, tap_i = -1;
        pf[np].fd = lfd; pf[np].events = POLLIN; pf[np].revents = 0; np++;
        for (i = 0; i < MAXCLI; i++) if (cl[i].fd >= 0) { pf[np].fd = cl[i].fd; pf[np].events = POLLIN; pf[np].revents = 0; np++; }
        if (S.fd >= 0 && S.ready) { rtw_i = np; pf[np].fd = S.fd; pf[np].events = POLLIN; pf[np].revents = 0; np++; }
        if (tapfd >= 0 && C.st == ST_UP) { tap_i = np; pf[np].fd = tapfd; pf[np].events = POLLIN; pf[np].revents = 0; np++; }
        r = poll(pf, (unsigned)np, C.st != ST_IDLE ? 100 : 1000);
        if (r > 0) {
            int k;
            if (pf[0].revents & POLLIN) {
                int c = accept(lfd, NULL, NULL);
                if (c >= 0) {
                    for (i = 0; i < MAXCLI; i++) if (cl[i].fd < 0) { cl[i].fd = c; cl[i].n = 0; break; }
                    if (i == MAXCLI) { say(c, "ERR too many clients"); close(c); }
                }
            }
            if (rtw_i >= 0 && (pf[rtw_i].revents & POLLIN)) rx_chunk();
            if (tap_i >= 0 && (pf[tap_i].revents & POLLIN)) {
                int budget = 32;                              /* একবারে কয়েকটা, যাতে RX-ও সময় পায় */
                while (budget-- > 0 && tapfd >= 0) {
                    struct pollfd q;
                    tap_rx();
                    if (tapfd < 0) break;
                    q.fd = tapfd; q.events = POLLIN; q.revents = 0;
                    if (poll(&q, 1, 0) <= 0 || !(q.revents & POLLIN)) break;
                }
            }
            for (k = 1; k < np; k++) {
                int ci, rr;
                char *nl;
                if (k == rtw_i || k == tap_i) continue;
                if (!(pf[k].revents & (POLLIN | POLLHUP | POLLERR))) continue;
                for (ci = 0; ci < MAXCLI && cl[ci].fd != pf[k].fd; ci++) {}
                if (ci == MAXCLI) continue;
                rr = (int)read(cl[ci].fd, cl[ci].buf + cl[ci].n, sizeof cl[ci].buf - 1 - (size_t)cl[ci].n);
                if (rr <= 0) {
                    if (C.waiter == cl[ci].fd) C.waiter = -1;
                    close(cl[ci].fd);
                    cl[ci].fd = -1;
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
        tap_open();
        if (S.fd < 0 && now_ms() >= retry_at) dev_try();
        else if (S.fd >= 0) {                                   /* খুলে নেওয়া হয়েছে কিনা */
            uint16_t inf[4];
            if (pread(S.fd, inf, sizeof inf, 0x20000) < 0 && errno == ENODEV) dev_close("dongle unplugged");
        }
        if (S.fd >= 0 && S.ready) {
            conn_tick();
            auto_connect();
        }
        ba_tick();                                            /* ৩৭প */
    }
}
