/* rozOS — কার্নেলের screenshot (ধাপ ২৭ক; lib/kshot.c) */
#ifndef ROZOS_KSHOT_H
#define ROZOS_KSHOT_H

#include <stddef.h>

#define KSHOT_DIR "/home/Pictures/Screenshots"

/* ফ্রেমবাফার → PNG। saved = লেখা ফাইলের পথ, usb = দ্বিতীয় পেনড্রাইভের কপি ("" = নেই)।
 * 0 = ঠিক, নইলে -errno */
int kshot_save(char *saved, size_t saved_size, char *usb, size_t usb_size);
/* দ্বিতীয় পেনড্রাইভের mount (/mnt/usb*, FAT/exFAT, বুটের ডিস্কের নয়); না থাকলে NULL */
const char *kshot_usb_dir(void);
void kshot_start(void);            /* টেক্সট কনসোলের Print Screen-এর থ্রেড */
void kshot_key(void);              /* কিবোর্ড: Print Screen চাপা হয়েছে */

#endif
