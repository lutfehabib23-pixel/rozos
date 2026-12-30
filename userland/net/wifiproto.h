/* rozOS — rozwifid-এর সাথে কথা বলা (ধাপ ৩৬ক, ৩৬খ–ঘ): wifi, Settings আর rozwm
 *
 * Unix socket "/run/rozwifid"। ক্লায়েন্ট এক লাইনে কমান্ড পাঠায় ("scan\n"), rozwifid লাইন ফেরত দেয়:
 *   MSG লেখা                                  মানুষের জন্য বার্তা
 *   NET bssid চ্যানেল rssi নিরাপত্তা নাম      পাওয়া নেটওয়ার্ক (নিরাপত্তা: OPEN WEP WPA WPA2 WPA2/3 WPA3 WPA2-ENT)
 *   ADAPTER mac|চিপ|firmware  /  NOADAPTER
 *   CONN অবস্থা|ssid|bssid|চ্যানেল|rssi|নিরাপত্তা|Mb/s|শেষ কারণ   (৩৬খ, status-এ; অবস্থা: idle authenticating
 *                                              associating handshake up)
 *   SAVED নিরাপত্তা ssid                       (৩৬ঘ, saved-এ)
 *   OK [লেখা]  বা  ERR লেখা                    শেষ লাইন
 * ৩৬খ–ঘ-এর কমান্ড: connect SSIDHEX [PASSHEX], disconnect, forget SSIDHEX, saved — নাম আর পাসওয়ার্ড hex-এ
 * (ফাঁকা জায়গা থাকতে পারে বলে; wifid_hex দেখো)। connect-এর উত্তর আসে যুক্ত হলে বা ব্যর্থ হলে (কয়েক সেকেন্ড)।
 * প্যানেলের জন্য অবস্থা: WIFI_STATE_FILE-এ এক লাইন "up|connecting|off|noadapter RSSI SSID"। */
#ifndef ROZOS_WIFIPROTO_H
#define ROZOS_WIFIPROTO_H

#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>

/* ধাপ ৪২দ: /run/-এর নাম শুধু root নিতে পারে, তাই কেউ নকল সার্ভিস খুলে WiFi পাসওয়ার্ড নিতে পারে না */
#ifndef WIFID_SOCK
#define WIFID_SOCK "/run/rozwifid"
#endif

#define WIFI_STATE_FILE "/tmp/.rozwifi"

/* লেখা → hex (o-তে 2×n+1 জায়গা লাগবে) */
static inline void wifid_hex(const char *s, char *o)
{
    static const char h[] = "0123456789abcdef";
    for (; *s; s++) { *o++ = h[(unsigned char)*s >> 4]; *o++ = h[(unsigned char)*s & 15]; }
    *o = 0;
}

static inline int wifid_connect(void)
{
    struct sockaddr_un a;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    strcpy(a.sun_path, WIFID_SOCK);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0) { close(fd); return -1; }
    return fd;
}

/* rozwifid চালু করা (নিজের session-এ, টার্মিনাল ছাড়া) — অপেক্ষা করে না */
static inline void wifid_spawn(void)
{
    pid_t p;
    if (geteuid() != 0) return;                 /* ধাপ ৪২দ: সার্ভিস root-এর; init চালায় */
    p = fork();
    if (p == 0) {
        int n = open("/dev/null", O_RDWR);
        setsid();
        if (n >= 0) { dup2(n, 0); dup2(n, 1); dup2(n, 2); if (n > 2) close(n); }
        execl("/bin/rozwifid", "rozwifid", (char *)0);
        _exit(127);
    }
}

#endif
