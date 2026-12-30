/* rozOS — rozbtd-এর সাথে কথা বলা (ধাপ ৩৫খ): bt, settings আর systest ব্যবহার করে
 *
 * Unix socket "/run/rozbtd"। ক্লায়েন্ট এক লাইনে কমান্ড পাঠায় ("scan 10\n"), rozbtd লাইন ফেরত দেয়:
 *   MSG লেখা                    মানুষের জন্য বার্তা
 *   DEV ঠিকানা ধরন rssi kind অবস্থা নাম   যন্ত্র (অবস্থা: connected / paired / found)
 *   ADAPTER ঠিকানা|নাম|ভার্সন|নির্মাতা   NOADAPTER   VISIBLE 0|1
 *   OK [লেখা]  বা  ERR লেখা       শেষ লাইন */
#ifndef ROZOS_BTPROTO_H
#define ROZOS_BTPROTO_H

#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>

/* ধাপ ৪২দ: /run/-এর নাম শুধু root নিতে পারে, তাই কেউ নকল সার্ভিস খুলে পাসওয়ার্ড বা ফাইল নিতে পারে না */
#ifndef BTD_SOCK
#define BTD_SOCK "/run/rozbtd"
#endif

static inline int btd_connect(void)
{
    struct sockaddr_un a;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    memset(&a, 0, sizeof a);
    a.sun_family = AF_UNIX;
    strcpy(a.sun_path, BTD_SOCK);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0) { close(fd); return -1; }
    return fd;
}

/* rozbtd চালু করা (নিজের session-এ, টার্মিনাল ছাড়া) — অপেক্ষা করে না */
static inline void btd_spawn(void)
{
    pid_t p;
    if (geteuid() != 0) return;                 /* ধাপ ৪২দ: সার্ভিস root-এর; init চালায় */
    p = fork();
    if (p == 0) {
        int n = open("/dev/null", O_RDWR);
        setsid();
        if (n >= 0) { dup2(n, 0); dup2(n, 1); dup2(n, 2); if (n > 2) close(n); }
        execl("/bin/rozbtd", "rozbtd", (char *)0);
        _exit(127);
    }
}

#endif
