/* rozOS — kpanic: বার্তা দেখিয়ে CPU চিরতরে থামায় */

#include <stdarg.h>
#include <rozos/panic.h>
#include <rozos/printf.h>
#include <rozos/console.h>
#include <arch/x86_64/cpu.h>
#include <rozos/smp.h>
#include <rozos/crashlog.h>
#include <rozos/klog.h>
#include <rozos/bootinfo.h>
#include <rozos/display.h>

void kpanic(const char *fmt, ...)
{
    va_list ap;

    cpu_cli();
    smp_stop_others();                   /* ধাপ ২০ক: অন্য কোরগুলোও থামানো */
    display_panic();                     /* ধাপ ৪২aw */
    klog_mute(NULL);                     /* ধাপ ৩৭প: kmon থেকে হলেও প্যানিকের বার্তা লগে (ক্র্যাশ-লগে যায়) */
    if (tty_quiet()) {                   /* ধাপ ২৪ক: শান্ত বুটেও প্যানিক পুরো দেখানো */
        tty_set_quiet(0);
        tty_screen_puts("\n");
    }
    if (fb_graphics_mode()) {            /* ধাপ ১৩: গ্রাফিক্স প্রোগ্রাম চললেও বার্তা পর্দায় */
        fb_set_graphics(0);
        tty_refresh();
    }
    tty_set_color(TTY_COLOR_WHITE, TTY_COLOR_RED);
    kprintf("\n*** KERNEL PANIC ***\n");
    va_start(ap, fmt);
    kvprintf(fmt, ap);
    va_end(ap);
    /* স্ক্রিনের VGA ফন্টে শুধু ASCII আছে, তাই কার্নেলের বার্তা ইংরেজিতে */
    kprintf("\n");
    if (kernel_slide())                  /* ধাপ ৪২ar: KASLR — ওপরের ঠিকানা থেকে ফাংশন বের করতে (addr2line -e rozos.elf) */
        kprintf("KASLR: the kernel was moved by 0x%llx - subtract it from kernel addresses above\n",
                (unsigned long long)kernel_slide());
    crashlog_panic_save();               /* ধাপ ৩৭প: লগের শেষ অংশ সরাসরি ডিস্কে (পারলে) */
    /* ধাপ ৩৯ছ: আপডেটের পরে এমন হলে বুট মেনু থেকে আগের সংস্করণ (init চলেনি — নিজে ফেরা যায় না) */
    kprintf("\nIf this started after a rozOS update: restart and choose \"rozOS previous version\" in the boot menu.\n");
    kprintf("If it happens at every start: try the \"(safe: fixed kernel address ...)\" entry there.\n");   /* ধাপ ৪২ar */
    kprintf("System halted.\n");
    display_sync();                      /* ধাপ ৪২aw: পেছনের থ্রেড আর চলবে না, তাই শেষ লেখাগুলো এখানেই পর্দায় */
    cpu_halt_forever();
}
