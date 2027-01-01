/* rozOS — poweroff/reboot-এর আগে চলা প্রসেসগুলো নিরাপদে থামানো (ধাপ ৩৪চ)
 *
 * আগে reboot() সরাসরি ডাকা হত — চালু প্রোগ্রাম হুট করে থেমে যেত (খোলা ফাইল লেখা মাঝপথে থাকতে পারত)।
 * এখন: ১) init (pid 1) আর নিজেকে বাদে সবাইকে SIGTERM — প্রোগ্রাম নিজের মতো গুছিয়ে বের হতে পারে;
 * ২) ৩ সেকেন্ড পর্যন্ত অপেক্ষা; ৩) sync; ৪) তখনো যারা আছে তাদের SIGKILL, আবার sync।
 * তারপর কার্নেলের reboot() (সেটাও আগে ডিস্ক sync করে)। নিজে SIGTERM/SIGHUP উপেক্ষা করে —
 * টার্মিনাল থেকে চালালে টার্মিনাল বন্ধ হলেও কাজ শেষ হয়।
 *
 * ধাপ ৪২ab: root না হলে কাজটা rozauthd-কে দেওয়া হয় (বাঁধা তালিকার কাজ, পাসওয়ার্ড লাগে না)। নিজে করলে শুধু নিজের প্রোগ্রাম থামত, ডেস্কটপও;
 * আর ডেস্কটপ শেষ দেখে rozlogin ওই ইউজারের বাকি সব মেরে ফেলে, এই প্রোগ্রামটাও: PC চালু না হয়ে লগইন পর্দা আসত।
 * Start > Restart / Shut down আলাদা: rozwm নিজে এই প্রোগ্রাম হয়ে যায় (ROZ_DESK_DOWN), তাই rozlogin-এর চোখে ডেস্কটপ তখনো চলছে। */
#ifndef ROZOS_STOPALL_H
#define ROZOS_STOPALL_H

#include <rozos.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <rozauth.h>

#define STOPALL_BUF 16384

/* চলা (zombie নয়) প্রসেসগুলোতে sig পাঠানো; ফেরত = কতজন বাকি ছিল */
static int stopall_signal(int sig)
{
    static char buf[STOPALL_BUF];
    long n = rozos_proc_list(buf, sizeof(buf) - 1);
    int me = (int)getpid(), cnt = 0;
    char *line, *nl;
    if (n <= 0) return 0;
    buf[n] = 0;
    for (line = buf; line && *line; line = nl) {
        int pid = 0, ppid = 0;
        char state[16] = "";
        nl = strchr(line, '\n');
        if (nl) *nl++ = 0;
        if (sscanf(line, "%d %d %15s", &pid, &ppid, state) < 3) continue;
        if (pid <= 1 || pid == me || !strcmp(state, "zombie")) continue;
        cnt++;
        if (sig) kill(pid, sig);
    }
    return cnt;
}

static void stopall(int quiet, const char *job)  /* job: rozauthd-এর কাজের নাম */
{
    int i;
    signal(SIGTERM, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    signal(SIGINT, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    if (geteuid() != 0 && !getenv("ROZ_DESK_DOWN")) {
        int r = ra_task_quiet(job, NULL);
        /* শুরু হয়ে থাকলে সার্ভিসও থামে, তাই উত্তর না-ও আসতে পারে: PC বন্ধ হওয়ার অপেক্ষা। চালুই না হলে আগের মতো নিজে */
        if (r >= 0 || r == RA_EPROTO) sleep(15);
    }
    if (!stopall_signal(SIGTERM)) { sync(); return; }
    if (!quiet) { printf("stopping programs...\n"); fflush(stdout); }
    for (i = 0; i < 30 && stopall_signal(0); i++) usleep(100000);
    sync();
    if (stopall_signal(SIGKILL)) usleep(200000);
    sync();
}

#endif
