/* rozOS — bt: Bluetooth (ধাপ ৩৫ক, ৩৫খ)
 *
 *   bt [info]               অ্যাডাপ্টার: ঠিকানা, Bluetooth ভার্সন, চিপের নির্মাতা, BLE আছে কিনা
 *   bt scan [SEC]           আশেপাশের যন্ত্র (Classic, তারপর BLE) — নাম, ধরন, সংকেত
 *   bt devices              জোড়া আর পাওয়া যন্ত্র
 *   bt pair NAME [PIN]      জোড়া বাঁধা (NAME = ঠিকানা বা নামের অংশ, যেমন "jbl")
 *   bt connect NAME / bt disconnect NAME / bt remove NAME
 *   bt services NAME        যন্ত্র কী কী পারে (SDP)
 *   bt audio NAME / off     ধাপ ৩৫গ: সব শব্দ Bluetooth স্পিকারে (A2DP, SBC) / আবার এই কম্পিউটারে
 *   bt send NAME FILE       ধাপ ৩৫ঘ: ফোনে ফাইল (OBEX Object Push); আসা ফাইল ~/Downloads/Bluetooth-এ
 *   bt pair KEYBOARD/MOUSE  ধাপ ৩৫ঙ: জোড়া বাঁধলেই কাজ করে (HID boot, /dev/btinput)
 *   bt pan PHONE / off      ধাপ ৩৭ধ: ফোনের ইন্টারনেট Bluetooth দিয়ে (PAN, BNEP → bnep0); bt pan = অবস্থা
 *   bt raw NAME RATE FILE   ধাপ ৩৮ফ: ফাইলের বাইট সরাসরি যন্ত্রের Serial Port-এ (SPP) — RATE বাইট/সেকেন্ড (প্রিন্টার, print)
 *   bt visible on|off       ৩ মিনিট অন্যরা rozOS-কে খুঁজে পাবে (ফোন থেকে জোড়া বাঁধতে)
 *   bt status / bt log / bt stop
 * ৩৫ক-তে bt নিজে /dev/hci0 খুলত; ৩৫খ থেকে সব কাজ rozbtd করে (দরকার হলে bt নিজেই চালু করে)। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <poll.h>
#include "btproto.h"

#define LOGPATH "/var/log/bt.btsnoop"

static int g_table, g_rows;

static void row(char *l)
{
    char a[32], type[16], rssi[8], kind[32], state[16];
    int off = 0;
    if (sscanf(l, "%31s %15s %7s %31s %15s %n", a, type, rssi, kind, state, &off) < 5) return;
    if (!g_table) {
        printf("\n%-17s  %-7s %5s  %-15s %-10s %s\n", "ADDRESS", "TYPE", "RSSI", "KIND", "STATE", "NAME");
        g_table = 1;
    }
    printf("%-17s  %-7s %5s  %-15s %-10s %s\n", a, type, rssi, kind, state, l + off);
    g_rows++;
}

int main(int argc, char **argv)
{
    char cmd[800], buf[8192];
    int fd, n = 0, i, tries, done = 0, rc = 1;
    const char *c = argc > 1 ? argv[1] : "info";
    if (!strcmp(c, "help") || !strcmp(c, "-h") || !strcmp(c, "--help")) {
        printf("usage: bt [info]             the Bluetooth adapter\n"
               "       bt scan [SEC]         look for devices nearby (default 10 seconds)\n"
               "       bt devices            paired and found devices\n"
               "       bt pair NAME [PIN]    pair (NAME = address or part of the name, e.g. jbl);\n"
               "                             keyboards: type the number shown on that keyboard\n"
               "       bt connect NAME       connect a paired device\n"
               "       bt disconnect NAME    end the connection\n"
               "       bt remove NAME        forget a paired device\n"
               "       bt services NAME      what the device can do (SDP)\n"
               "       bt audio NAME         play all sound on a Bluetooth speaker/headphones (A2DP)\n"
               "       bt audio off          sound back to this computer\n"
               "       bt send NAME FILE     send a file to a phone/computer (OBEX Object Push)\n"
               "                             files you get land in ~/Downloads/Bluetooth\n"
               "       bt pan PHONE          use the phone's internet over Bluetooth (PAN, bnep0)\n"
               "                             (turn on Bluetooth tethering on the phone first)\n"
               "       bt pan / bt pan off   PAN status / stop\n"
               "       bt raw NAME RATE FILE send a file's bytes to a device's serial port (SPP),\n"
               "                             RATE bytes per second (printers - see `help print`)\n"
               "       bt visible on|off     let phones find this computer (3 minutes)\n"
               "       bt status             adapter and connections\n"
               "       bt log                where the log is (btsnoop - open it with Wireshark)\n"
               "       bt stop               stop the Bluetooth service (rozbtd)\n"
               "See `help bluetooth`.\n");
        return 0;
    }
    if (!strcmp(c, "log")) { printf("%s\n/var/log/rozbtd.log\n", LOGPATH); return 0; }
    fd = btd_connect();
    if (fd < 0 && !strcmp(c, "stop")) { printf("rozbtd is not running\n"); return 0; }
    if (fd < 0) {
        btd_spawn();
        for (tries = 0; tries < 40 && fd < 0; tries++) { poll(NULL, 0, 100); fd = btd_connect(); }
        if (fd < 0) { fprintf(stderr, geteuid() ? "bt: the Bluetooth service is not running (off in Settings > Startup apps?)\n" : "bt: cannot start the Bluetooth service (/bin/rozbtd)\n"); return 1; }
        poll(NULL, 0, 300);                                    /* অ্যাডাপ্টার চালু হওয়ার সময় */
    }
    snprintf(cmd, sizeof cmd, "%s", c);
    if (!strcmp(c, "send") && argc > 3 && argv[3][0] != '/') {     /* ৩৫ঘ: rozbtd-এর জন্য পুরো পথ */
        static char full[600], cwd[400];
        if (getcwd(cwd, sizeof cwd)) { snprintf(full, sizeof full, "%s/%s", cwd, argv[3]); argv[3] = full; }
    }
    if (!strcmp(c, "raw") && argc > 4 && argv[4][0] != '/') {      /* ৩৮ফ */
        static char full[600], cwd[400];
        if (getcwd(cwd, sizeof cwd)) { snprintf(full, sizeof full, "%s/%s", cwd, argv[4]); argv[4] = full; }
    }
    for (i = 2; i < argc; i++) {
        if (strlen(cmd) + strlen(argv[i]) + 2 >= sizeof cmd) break;
        strcat(cmd, " "); strcat(cmd, argv[i]);
    }
    strcat(cmd, "\n");
    if (write(fd, cmd, strlen(cmd)) < 0) { perror("bt"); return 1; }
    while (!done) {
        int r = (int)read(fd, buf + n, sizeof buf - 1 - (size_t)n);
        char *p, *nl;
        if (r <= 0) { fprintf(stderr, "bt: the Bluetooth service stopped\n"); break; }
        n += r; buf[n] = 0;
        p = buf;
        while (!done && (nl = strchr(p, '\n'))) {
            *nl = 0;
            if (!strncmp(p, "MSG ", 4)) { printf("%s\n", p + 4); fflush(stdout); }
            else if (!strncmp(p, "DEV ", 4)) row(p + 4);
            else if (!strncmp(p, "ADAPTER ", 8)) {
                char *f[4], *q = p + 8;
                int k;
                for (k = 0; k < 4; k++) { f[k] = q; q = strchr(q, '|'); if (q) *q++ = 0; else { for (k++; k < 4; k++) f[k] = ""; break; } }
                printf("Adapter: %s \"%s\", Bluetooth %s, %s\n", f[0], f[1], f[2], f[3]);
            } else if (!strcmp(p, "NOADAPTER")) printf("No Bluetooth adapter - plug in the USB dongle\n");
            else if (!strncmp(p, "VISIBLE ", 8)) { if (atoi(p + 8)) printf("Visible to other devices: yes\n"); }
            else if (!strncmp(p, "OK", 2)) { if (g_table) printf("\n"); if (p[2]) printf("%s\n", p + 3); done = 1; rc = 0; }
            else if (!strncmp(p, "ERR", 3)) { if (g_table) printf("\n"); fprintf(stderr, "bt: %s\n", p + 4); done = 1; }
            p = nl + 1;
        }
        n = (int)strlen(p);
        memmove(buf, p, (size_t)n + 1);
    }
    close(fd);
    return rc;
}
