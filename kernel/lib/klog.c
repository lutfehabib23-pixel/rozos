/* rozOS — কার্নেলের লগ (ধাপ ২৭ক-২)
 *
 * kprintf-এর সব লেখা (বুট থেকে) একটা ২৫৬ KiB ঘোরানো বাফারে জমে:
 *   /dev/kmsg   — পুরো জমা লেখা (`dmesg` এটা পড়ে)
 *   /var/log/kernel.log — "klogd" থ্রেড ২ সেকেন্ড পরপর নতুন অংশ যোগ করে; restart/poweroff-এর
 *                 ঠিক আগে klog_flush() (sys_reboot, kmon reboot/halt) — তাই বন্ধের মুহূর্তের
 *                 লেখাও থাকে। আগের বুটগুলো kernel.log.1 … kernel.log.4 (শেষ ৫টা বুট)।
 * kmon-এর নিজের লেখা (প্রম্পট, ls ...) লগে যায় না (klog_mute_thread)।
 * kprintf_capture: একটা থ্রেডের kprintf বাফারে নেওয়া — rozos_kcmd (rozlog) এটা দিয়ে
 * kmon-এর usbstat/nic ইত্যাদির লেখা পায়। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/klog.h>
#include <rozos/console.h>
#include <rozos/devfs.h>
#include <rozos/vfs.h>
#include <rozos/sched.h>
#include <rozos/string.h>
#include <rozos/timer.h>
#include <rozos/printf.h>
#include <arch/x86_64/cpu.h>
#include <rozos/spinlock.h>
#include <rozos/crashlog.h>

#define KLOG_SIZE (256 * 1024)              /* ২-এর ঘাত নয় — % দিয়ে */
#define KLOG_FILE "/var/log/kernel.log"
#define KLOG_KEEP 5                         /* kernel.log + .1 … .4 */

static char ring[KLOG_SIZE];
static volatile uint64_t total;             /* শুরু থেকে মোট কত বাইট */
static struct thread *mute_thread;

/* ---------- কে লিখছে ---------- */

static struct thread *cap_thread;
static char *cap_buf;
static size_t cap_len, cap_size;

void kprintf_capture_begin(char *buf, size_t size)
{
    cap_buf = buf;
    cap_size = size;
    cap_len = 0;
    cap_thread = sched_current();
}

size_t kprintf_capture_end(void)
{
    cap_thread = NULL;
    return cap_len;
}

/* ধাপ ৩৪ঙ-১: kprintf যেকোনো জায়গা থেকে (ইন্টারাপ্টও) — অন্য কোরও লিখতে পারে, তাই নিজের lock */
static spinlock_t klog_lock = SPINLOCK_INIT;

void klog_write(const char *s, size_t n)
{
    uint64_t f;
    if (mute_thread && sched_current() == mute_thread) return;
    f = spin_lock_irqsave(&klog_lock);
    while (n--) {
        ring[total % KLOG_SIZE] = *s++;
        total++;
    }
    spin_unlock_irqrestore(&klog_lock, f);
}

/* kprintf-এর সব লেখা এখান দিয়ে: capture চললে বাফারে, নইলে লগ + পর্দা/serial */
void kout_write(const char *s, size_t n)
{
    if (cap_thread && sched_current() == cap_thread) {
        while (n-- && cap_len < cap_size) cap_buf[cap_len++] = *s++;
        return;
    }
    klog_write(s, n);
    tty_write(s, n);
}

void klog_mute(struct thread *t) { mute_thread = t; }

uint64_t klog_total(void) { return total; }

/* from (মোট-অবস্থান) থেকে পড়া; পুরোনো অংশ মুছে গেলে যতটা আছে তার শুরু থেকে */
size_t klog_read(uint64_t from, char *out, size_t len, uint64_t *next)
{
    uint64_t start = total > KLOG_SIZE ? total - KLOG_SIZE : 0, end = total, p;
    size_t n = 0;
    if (from < start) from = start;
    for (p = from; p < end && n < len; p++) out[n++] = ring[p % KLOG_SIZE];
    if (next) *next = p;
    return n;
}

/* ---------- /dev/kmsg ---------- */

static int64_t kmsg_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    uint64_t start = total > KLOG_SIZE ? total - KLOG_SIZE : 0;
    (void)ctx;
    return (int64_t)klog_read(start + off, (char *)buf, len, NULL);
}

void klog_dev_init(void)
{
    devfs_register("kmsg", kmsg_read, NULL, NULL);
}

/* ---------- /var/log/kernel.log ---------- */

static struct kmutex file_lock = KMUTEX_INIT("klog");
static uint64_t file_pos;                   /* এ পর্যন্ত ফাইলে লেখা হয়েছে */
static int file_ready;

static void append_new(void)
{
    static char buf[4096];
    int fd;
    if (!file_ready || file_pos >= total) return;
    fd = vfs_open(KLOG_FILE, O_WRONLY | O_APPEND);
    if (fd < 0) return;
    while (file_pos < total) {
        uint64_t next;
        size_t n = klog_read(file_pos, buf, sizeof(buf), &next);
        if (!n || vfs_write(fd, buf, n) != (int64_t)n) break;
        file_pos = next;
    }
    vfs_close(fd);
}

void klog_flush(void)
{
    kmutex_lock(&file_lock);
    append_new();
    kmutex_unlock(&file_lock);
}

static int klogd(void *arg)
{
    int i, fd;
    char a[48], b[48];
    (void)arg;
    vfs_mkdir_p("/var/log");
    /* আগের বুটগুলো এক ঘর পেছনে: .3 → .4, … , kernel.log → .1 */
    ksnprintf(a, sizeof(a), "%s.%d", KLOG_FILE, KLOG_KEEP - 1);
    vfs_unlink(a);
    for (i = KLOG_KEEP - 2; i >= 1; i--) {
        ksnprintf(a, sizeof(a), "%s.%d", KLOG_FILE, i);
        ksnprintf(b, sizeof(b), "%s.%d", KLOG_FILE, i + 1);
        vfs_rename(a, b);
    }
    ksnprintf(b, sizeof(b), "%s.1", KLOG_FILE);
    vfs_rename(KLOG_FILE, b);
    fd = vfs_open(KLOG_FILE, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) {
        kprintf("[WARN] klogd: cannot write %s (%d)\n", KLOG_FILE, fd);
        return 0;
    }
    vfs_close(fd);
    kmutex_lock(&file_lock);
    file_pos = total > KLOG_SIZE ? total - KLOG_SIZE : 0;
    file_ready = 1;
    kmutex_unlock(&file_lock);
    crashlog_boot();                             /* ধাপ ৩৭প: আগের প্যানিক → crash.log; এবারের জন্য প্রস্তুত */
    for (;;) {
        klog_flush();
        timer_sleep_ms(2000);
    }
    return 0;
}

void klog_start(void)
{
    sched_create_kthread("klogd", klogd, NULL);
}
