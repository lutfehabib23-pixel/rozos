/* rozOS — USB (ধাপ ১৫খ): xHCI (USB 3/2/1.1) কন্ট্রোলার, পেন ড্রাইভ, কিবোর্ড, মাউস
 *
 * xHCI কন্ট্রোলার (PCI 0C:03:30) চালু করে root port-এ লাগানো ডিভাইস চেনে:
 *   - mass storage (পেন ড্রাইভ, কার্ড রিডার): Bulk-Only + SCSI → ব্লক ডিভাইস sdb, sdc ...
 *     আর তার partition; প্রথম ext2/FAT নিজে থেকেই /mnt/usb-তে mount (দ্বিতীয়টা /mnt/usb2 ...)
 *   - HID boot keyboard / mouse → PS/2-এর মতোই কনসোল, ডেস্কটপ, /dev/kbd, /dev/mouse
 * একটা কার্নেল থ্রেড ("usbd") ২০ ms পরপর ঘটনা দেখে: কিবোর্ড/মাউসের রিপোর্ট, আর লাগানো/
 * খোলা (hot-plug)। USB 2 hub-ও চলে, hub-এর পেছনে hub-ও (ধাপ ৩৪ক); USB 3 hub-এর
 * SuperSpeed দিকটা এখনো নয়।
 * পেন ড্রাইভ খোলার আগে: umount /mnt/usb। */
#ifndef ROZOS_USB_H
#define ROZOS_USB_H

#include <stdint.h>
#include <stddef.h>

int usb_init(void);
uint64_t usb_irq_total(void);                    /* ধাপ ২০ঙ-২: xHCI ইন্টারাপ্ট (Settings > Performance) */                              /* পাওয়া কন্ট্রোলারের সংখ্যা */
/* lsusb-এর জন্য: "port speed vid:pid class নাম\n" সারি; ফেরত লেখা বাইট */
int64_t usb_list(char *buf, size_t len);
void usb_storage_ready(void);
void usb_ports_dump(void);                       /* ধাপ ৩৮ঢ: kmon usbports — প্রতিটা root port (hwinfo) */
void usb_stat_dump(int reset);                   /* ধাপ ২৪ঘ: kmon usbstat [reset] */                     /* main.c: "/" mount হয়েছে — এখন auto-mount */
int  usb_watch_text(char *out, size_t size);    /* ধাপ ২৭ক-৪: ৫ s-এর বেশি আটকে থাকা USB কমান্ড (hangwatch) */
struct block_device;
int  usb_optical_eject(struct block_device *dev);   /* ধাপ ৪১ল: CD/DVD-র দরজা খোলা (আগে umount) */
/* ধাপ ৩৩ড: USB অডিও (UAC1) — মাইক থাকলে /dev/dsp-এর read সেখান থেকে (hda.c) */
int      uaudio_mic_present(void);
int64_t  uaudio_read(void *buf, size_t len, int rate, int channels, int gain);
uint64_t uaudio_avail_bytes(int rate, int channels);
void     uaudio_flush(void);
/* ধাপ ৩৬ষ: কয়েকজন একসাথে পড়লে প্রত্যেকের নিজের অবস্থান (rp: ফ্রেম << 16) — hda.c-র পাঠক-টেবিল */
int64_t  uaudio_read_at(uint64_t *rp, void *buf, size_t len, int rate, int channels, int gain);
uint64_t uaudio_avail_at(const uint64_t *rp, int rate, int channels);
uint64_t uaudio_pos_now(void);
void     uaudio_set_mic_level(int level);        /* ধাপ ৩৬থ: Mic স্লাইডার → USB মাইকের নিজের volume */
int      uaudio_tone(int ms);                    /* kmon uaudio tone: USB স্পিকারে ৪৪০ Hz */
/* ধাপ ৩৪ঘ: USB স্পিকার/হেডসেট থাকলে (route usb) /dev/dsp-এর write সেখানে */
int      uaudio_out_active(void);
int      uaudio_route(int usb);                  /* 1 USB, 0 HDA, −1 = শুধু জানা */
int64_t  uaudio_write(const void *buf, size_t len, int rate, int channels, int vol_l, int vol_r);
uint64_t uaudio_out_space(int rate, int channels);
uint64_t uaudio_out_delay(int rate, int channels);
uint64_t uaudio_out_played(int rate, int channels);
void     uaudio_out_flush(void);
void     uaudio_out_drain(void);
uint32_t uaudio_out_queued_ms(void);                  /* ধাপ ৪৩খ: যন্ত্রে জমা শব্দ */
void     uaudio_out_deep(int on);                 /* ধাপ ৪৩খ: শুধু গান বাজছে — যন্ত্রে বেশি আগে থেকে */
void     uaudio_out_latency(uint32_t bytes, int rate, int channels);

/* ধাপ ৪২ছ: /dev/video0 (USB ক্যামেরা, V4L2-এর অংশ) — in/out = copy_from_user/copy_to_user */
int      usb_video_ioctl(uint64_t req, uint64_t arg, int nonblock, int (*in)(void *, const void *, size_t),
                         int (*out)(void *, const void *, size_t));

#endif
