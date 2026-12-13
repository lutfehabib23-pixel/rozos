/* rozOS — wifi: WiFi (ধাপ ৩৬ক, ৩৬খ–ঘ)
 *
 *   wifi [info]       ডোঙ্গল: চিপ, MAC, firmware, চ্যানেল, সংযোগ
 *   wifi scan         আশেপাশের WiFi (নাম, সংকেত, চ্যানেল, নিরাপত্তা)
 *   wifi connect NAME [PASSWORD]   যুক্ত হওয়া (open বা WPA2; সংরক্ষিত হলে পাসওয়ার্ড লাগে না)
 *   wifi disconnect / wifi forget NAME / wifi saved
 *   wifi status / wifi log / wifi stop
 * সব কাজ rozwifid করে (দরকার হলে wifi নিজেই চালু করে)। নাম/পাসওয়ার্ডে ফাঁকা থাকলে উদ্ধৃতিতে: "My Home"। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <poll.h>
#include "wifiproto.h"

static int g_table, g_rows;

static void bars(int rssi, char *o)
{
    int b = rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -75 ? 2 : rssi >= -85 ? 1 : 0, i;
    for (i = 0; i < 4; i++) o[i] = i < b ? '#' : '.';
    o[4] = 0;
}

static void row(char *l)
{
    char bssid[32], sec[16], bb[8];
    int ch, rssi, off = 0;
    if (sscanf(l, "%31s %d %d %15s %n", bssid, &ch, &rssi, sec, &off) < 4) return;
    if (!g_table) {
        printf("\n%-32s %-10s %3s  %-9s %s\n", "NAME (SSID)", "SIGNAL", "CH", "SECURITY", "BSSID");
        g_table = 1;
    }
    bars(rssi, bb);
    printf("%-32.32s %s %4d %3d  %-9s %s\n", l + off, bb, rssi, ch, sec, bssid);
    g_rows++;
}

int main(int argc, char **argv)
{
    char cmd[400], buf[8192];
    int fd, n = 0, i, tries, done = 0, rc = 1;
    const char *c = argc > 1 ? argv[1] : "info";
    if (!strcmp(c, "help") || !strcmp(c, "-h") || !strcmp(c, "--help")) {
        printf("usage: wifi [info]    the WiFi dongle (chip, MAC, firmware)\n"
               "       wifi scan      look for WiFi networks nearby (about 3 seconds)\n"
               "       wifi connect NAME [PASSWORD]\n"
               "                      join a network (open or WPA2); a saved one needs no password\n"
               "       wifi disconnect  leave the network (auto-connect pauses until the next connect)\n"
               "       wifi forget NAME forget a saved network and its password\n"
               "       wifi saved     the saved networks\n"
               "       wifi status    adapter and connection\n"
               "       wifi log       where the log is\n"
               "       wifi stop      stop the WiFi service (rozwifid)\n"
               "Names or passwords with spaces go in quotes: wifi connect \"My Home\" \"my password\"\n"
               "See `help wifi`.\n");
        return 0;
    }
    if (!strcmp(c, "log")) { printf("/var/log/rozwifid.log\n"); return 0; }
    fd = wifid_connect();
    if (fd < 0 && !strcmp(c, "stop")) { printf("rozwifid is not running\n"); return 0; }
    if (fd < 0) {
        wifid_spawn();
        for (tries = 0; tries < 50 && fd < 0; tries++) { poll(NULL, 0, 100); fd = wifid_connect(); }
        if (fd < 0) { fprintf(stderr, "wifi: cannot start the WiFi service (/bin/rozwifid)\n"); return 1; }
    }
    if (!strcmp(c, "connect") || !strcmp(c, "forget")) {           /* ৩৬খ–ঘ: নাম আর পাসওয়ার্ড hex-এ */
        char hs[70], hp[140];
        if (argc < 3 || !argv[2][0]) { fprintf(stderr, "wifi: %s needs a network name (see `wifi scan`)\n", c); close(fd); return 1; }
        if (strlen(argv[2]) > 32) { fprintf(stderr, "wifi: a network name is at most 32 bytes\n"); close(fd); return 1; }
        if (argc > 3 && strlen(argv[3]) > 64) { fprintf(stderr, "wifi: the password is too long (8 to 63 characters)\n"); close(fd); return 1; }
        wifid_hex(argv[2], hs);
        hp[0] = 0;
        if (!strcmp(c, "connect") && argc > 3) wifid_hex(argv[3], hp);
        snprintf(cmd, sizeof cmd, "%s %s%s%s", c, hs, hp[0] ? " " : "", hp);
    } else {
        snprintf(cmd, sizeof cmd, "%s", c);
        for (i = 2; i < argc; i++) {
            if (strlen(cmd) + strlen(argv[i]) + 2 >= sizeof cmd) break;
            strcat(cmd, " "); strcat(cmd, argv[i]);
        }
    }
    strcat(cmd, "\n");
    if (write(fd, cmd, strlen(cmd)) < 0) { perror("wifi"); return 1; }
    while (!done) {
        int r = (int)read(fd, buf + n, sizeof buf - 1 - (size_t)n);
        char *p, *nl;
        if (r <= 0) { fprintf(stderr, "wifi: the WiFi service stopped\n"); break; }
        n += r; buf[n] = 0;
        p = buf;
        while (!done && (nl = strchr(p, '\n'))) {
            *nl = 0;
            if (!strncmp(p, "MSG ", 4)) { printf("%s\n", p + 4); fflush(stdout); }
            else if (!strncmp(p, "NET ", 4)) row(p + 4);
            else if (!strncmp(p, "ADAPTER ", 8)) {
                char *f[3], *q = p + 8;
                int k;
                for (k = 0; k < 3; k++) { f[k] = q; q = q ? strchr(q, '|') : NULL; if (q) *q++ = 0; }
                printf("Adapter: %s, %s, firmware %s\n", f[0], f[1] ? f[1] : "?", f[2] ? f[2] : "?");
            } else if (!strncmp(p, "CONN ", 5)) {                 /* ৩৬খ */
                char *f[8], *q = p + 5;
                int k;
                for (k = 0; k < 8; k++) { f[k] = q; q = q ? strchr(q, '|') : NULL; if (q) *q++ = 0; }
                if (f[7] && !strcmp(f[0], "up"))
                    printf("Connected: %s (%s), channel %s, %s dBm, %s Mb/s, access point %s\n", f[1], f[5], f[3], f[4], f[6], f[2]);
                else if (f[7] && strcmp(f[0], "idle")) printf("Connecting to %s: %s\n", f[1], f[0]);
                else printf("Not connected\n");
            } else if (!strncmp(p, "SAVED ", 6)) printf("  %-5s %s\n", strncmp(p + 6, "WPA2", 4) ? "open" : "WPA2", p + 11);
            else if (!strcmp(p, "NOADAPTER")) printf("No WiFi dongle\n");
            else if (!strncmp(p, "OK", 2)) { if (g_table) printf("\n"); if (p[2]) printf("%s\n", p + 3); done = 1; rc = 0; }
            else if (!strncmp(p, "ERR", 3)) { if (g_table) printf("\n"); fprintf(stderr, "wifi: %s\n", p + 4); done = 1; }
            p = nl + 1;
        }
        n = (int)strlen(p);
        memmove(buf, p, (size_t)n + 1);
    }
    close(fd);
    return rc;
}
