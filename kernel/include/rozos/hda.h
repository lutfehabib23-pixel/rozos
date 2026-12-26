/* rozOS — Intel High Definition Audio (HDA) ড্রাইভার (ধাপ ৩৩খ)
 *
 * PCI class 04/03 (Intel, AMD, NVIDIA HDMI, QEMU intel-hda/ich9-intel-hda)। controller reset,
 * CORB/RIRB দিয়ে codec verb, AFG-র widget গাছ থেকে analog আউটপুট পিন (line out, speaker,
 * headphone) → DAC পথ বের করা, amp খোলা, EAPD; একটা output stream DMA-তে ঘুরন্ত buffer
 * (BDL)। ইন্টারাপ্ট নেই: লেখক LPIB দেখে জায়গা পায়, টাইমারের টিক বাজানো অংশ চুপ (০) করে দেয়।
 *
 * /dev/dsp: OSS-এর মতো — write() করলে বাজে (16-bit LE, mono/stereo, 8000–96000 Hz),
 * ioctl SNDCTL_DSP_* (speed, channels, setfmt, getospace, getodelay, sync, reset ...)।
 * /dev/mixer: SOUND_MIXER_READ/WRITE_VOLUME, _PCM (0–100, বাম | ডান << 8) — সফটওয়্যার ভলিউম।
 * ধাপ ৩৩ছ: রেকর্ড — read() মাইক/line in থেকে (একই rate/channels), MIC/RECLEV = মাইকের জোর।
 * ধাপ ৩৯ঘ: একসাথে একাধিক প্রোগ্রাম বাজাতে পারে — প্রতিটার নিজের stream (rate/channels), kernel মেশায়। */
#ifndef ROZOS_HDA_H
#define ROZOS_HDA_H

#include <stdint.h>
#include <stddef.h>

struct hda_info {
    int      present;          /* 1 = বাজানো যায় */
    uint16_t vendor, device;   /* PCI */
    uint32_t codec_id;         /* যেমন 0x10EC0887 = Realtek ALC887 */
    int      codec_addr;
    int      pins;             /* কয়টা আউটপুট পিন চালু */
    int      dac;              /* প্রথম DAC-এর node */
    int      controllers;      /* কয়টা HDA controller পাওয়া গেল */
    char     desc[96];         /* "line out + headphone" ইত্যাদি */
    int      in_present;       /* ধাপ ৩৩ছ: রেকর্ড করা যায় (/dev/dsp read) */
    char     in_desc[48];      /* "microphone jack", "line in" ... */
};

int  hda_init(void);                         /* বুটে; ফেরত: বাজানো যায় এমন controller (0/1) */
void hda_get_info(struct hda_info *out);
void hda_dsp_for_usb_mic(void);                  /* ধাপ ৩৩ড: HDA ছাড়া USB মাইকের জন্য /dev/dsp */
int  hda_ioctl_quick(uint64_t req);           /* ধাপ ৪১খ: BKL ছাড়া চলে (শুধু পড়া)? */
int  hda_ioctl(int mixer, uint64_t req, uint64_t arg,
               int (*cfu)(void *dst, const void *src, size_t n),
               int (*ctu)(void *dst, const void *src, size_t n));
void hda_proc_exit(int pid);                     /* ধাপ ৩৯ঘ: প্রোগ্রাম শেষ — তার শব্দ-stream (জমা থাকলে বাজা শেষে) */
void hda_dump(void);                             /* ধাপ ৩৯ঘ: kmon `sound` */

#endif
