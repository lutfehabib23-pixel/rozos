/*
 * rozOS — hangwatch (ধাপ ২৭ক-৪)
 *
 * আসল পিসিতে "সব থেমে যায়" (মাউস, কিবোর্ড, ঘড়ি) — তখন লগও লেখা হয় না, তাই কোথায় আটকাল
 * জানার উপায় ছিল না। টাইমার ইন্টারাপ্ট তখনো আসে, তাই এখান থেকে দেখা হয়:
 *   - ৩ সেকেন্ড ধরে কোনো task switch নেই → কার্নেল কোনো লুপে আটকে (non-preemptive):
 *     থ্রেডের নাম আর বাধা পাওয়া rip (WSL-এ addr2line দিয়ে ফাংশন বের করা যায়)
 *     অথবা সবাই অপেক্ষায় (idle) → সম্ভবত deadlock: vfs/block lock কার হাতে
 *   - কোনো USB কমান্ড ৫ সেকেন্ডের বেশি চলছে → কোন ডিস্ক, কোন সেক্টর, কততম চেষ্টা
 * পর্দার একদম ওপরে লাল লাইনে (ডেস্কটপ চললেও) প্রতি সেকেন্ডে। আবার চললে "hangwatch"
 * kthread ঘটনাটা kprintf করে (dmesg / kernel.log-এ থাকে)। cmdline `nohangwatch` = বন্ধ।
 */
#include <stdint.h>
#include <stddef.h>
#include <rozos/sched.h>
#include <rozos/timer.h>
#include <rozos/console.h>
#include <rozos/printf.h>
#include <rozos/bootinfo.h>
#include <rozos/string.h>
#include <rozos/usb.h>

extern volatile uint64_t timer_irq_rip, timer_irq_cs;
struct thread *vfs_lock_owner(void);
struct thread *block_lock_owner(void);

static uint64_t last_switches, last_change_ms, last_check_ms;
static int shown;                                /* পর্দায় লেখা আছে (আবার চললে kprintf) */
static char line1[160], line2[160], line3[160];
static char saved1[160], saved2[160], saved3[160];
static volatile int have_event;
static volatile int armed;                       /* ধাপ ২৮গ-২: init চালু হওয়ার পরে তবেই পাহারা */
static uint64_t event_secs;
/* ধাপ ৩৮ঠ: USB-র লম্বা ব্যস্ততা (controller ধরা, কিবোর্ড/মাউস সেবা না পাওয়া) — শেষ হলে লগে লেখা।
 * না সারলে লেখাটা RAM-এ (usb_saved) আর পর্দার ওপরে থাকে — ছবি তুলুন */
static uint64_t usb_since;
static char usb_saved[160];
static volatile int have_usb_event;
static uint64_t usb_event_secs;

static const char *tname(struct thread *t)
{
    return t ? t->name : "-";
}

static void hook(uint64_t ticks)
{
    uint64_t now = timer_uptime_ms(), sw = sched_switch_count();
    int stuck, usb;
    (void)ticks;
    if (!armed) {                                /* বুটে (persistence-এর ফাইল হালনাগাদ ইত্যাদি) কার্নেল
                                                  * ইচ্ছে করেই অনেকক্ষণ একটানা কাজ করে — সেটা "আটকে যাওয়া" নয় */
        last_change_ms = now;
        last_switches = sw;
        return;
    }
    if (sw != last_switches || !last_change_ms) {
        last_switches = sw;
        last_change_ms = now;
        if (shown) {                             /* আবার চলছে — kthread পরে লিখবে */
            shown = 0;
            have_event = 1;
        }
    }
    if (now - last_check_ms < 1000) return;
    last_check_ms = now;
    stuck = now - last_change_ms >= 3000;
    line2[0] = 0;
    usb = usb_watch_text(line2, sizeof(line2));
    if (usb) {                                   /* ৩৮ঠ */
        if (!usb_since) usb_since = now;
        memcpy(usb_saved, line2, sizeof(usb_saved));
    } else if (usb_since) {
        usb_event_secs = (now - usb_since) / 1000 + 3;   /* +৩: দেখানোর আগের ৩-৫ s */
        usb_since = 0;
        have_usb_event = 1;
    }
    if (!stuck && !usb) return;
    if (stuck) {
        struct thread *t = sched_current();
        uint64_t secs = (now - last_change_ms) / 1000;
        if (t && !(timer_irq_cs & 3) && t->state == THREAD_RUNNING && strcmp(t->name, "idle") != 0) {
            ksnprintf(line1, sizeof(line1), "rozOS hangwatch: kernel stuck %u s in thread '%s' at rip 0x%llx",
                      (unsigned)secs, tname(t), (unsigned long long)kernel_link_addr(timer_irq_rip));
        } else {
            ksnprintf(line1, sizeof(line1), "rozOS hangwatch: nothing ran for %u s (all waiting) - now '%s' rip 0x%llx",
                      (unsigned)secs, tname(t), (unsigned long long)kernel_link_addr(timer_irq_rip));
        }
        event_secs = secs;
    } else {
        ksnprintf(line1, sizeof(line1), "rozOS hangwatch: USB is slow or busy - if this stays, photo these lines");   /* ৩৮ঠ */
    }
    ksnprintf(line3, sizeof(line3), "locks: vfs=%s block=%s bkl=%s   (photo this line for Claude)",
              tname(vfs_lock_owner()), tname(block_lock_owner()), tname(sched_bkl_owner()));   /* ৩৪ঙ-২ */
    fb_debug_line(0, line1);
    if (line2[0]) fb_debug_line(1, line2);
    fb_debug_line(line2[0] ? 2 : 1, line3);
    memcpy(saved1, line1, sizeof(saved1));
    memcpy(saved2, line2, sizeof(saved2));
    memcpy(saved3, line3, sizeof(saved3));
    if (stuck) shown = 1;                     /* শুধু ধীর USB হলে নয় — তা usb স্তর নিজেই লগে লেখে */
}

static int hangwatch_main(void *arg)
{
    (void)arg;
    for (;;) {
        sched_sleep_ms(1000);
        if (have_event) {
            have_event = 0;
            kprintf("[hangwatch] the system was stopped (about %u s):\n  %s\n", (unsigned)event_secs, saved1);
            if (saved2[0]) kprintf("  %s\n", saved2);
            kprintf("  %s\n", saved3);
            event_secs = 0;
        }
        if (have_usb_event) {                    /* ধাপ ৩৮ঠ */
            have_usb_event = 0;
            kprintf("[hangwatch] USB was slow or busy (about %u s): %s\n", (unsigned)usb_event_secs, usb_saved);
        }
    }
    return 0;
}

/* ধাপ ২৮গ-২: /bin/init চালু হওয়ার পরে main.c ডাকে */
void hangwatch_arm(void)
{
    armed = 1;
}

void hangwatch_start(void)
{
    timer_add_tick_hook(hook);
    sched_create_kthread("hangwatch", hangwatch_main, NULL);
}
