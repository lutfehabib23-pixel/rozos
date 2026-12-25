/* rozOS — জয়স্টিক/গেমপ্যাড (ধাপ ৪০খ): USB HID গেমপ্যাড → /dev/js0 … /dev/js3
 *
 * USB-র HID interface (class 3, subclass 0) যার report descriptor-এর শুরুতে Generic Desktop Joystick (0x04)
 * বা Gamepad (0x05) — xhci.c সেটাকে kind 8 ধরে, report descriptor এখানে দেয় (joy_hid_attach), প্রতিটা
 * interrupt report joy_hid_report-এ। ক্ষেত্রগুলো descriptor থেকে: অক্ষ X Y Z Rx Ry Rz Slider Dial (৮টা পর্যন্ত),
 * বোতাম ১-৩২, hat switch (২টা পর্যন্ত)। Xbox (XInput, vendor class) এখনো নয়।
 *
 * /dev/jsN পড়া (offset 0): struct rozos_js_state (libc-র <sys/joystick.h>-এ একই গঠন)। পুরো struct পড়লে
 * "pressed" (শেষ পড়ার পরে একবার হলেও চাপা বোতাম) মুছে যায়; ছোট পড়া (যেমন শুধু connected/serial) মোছে না।
 * kmon: `joy` (অবস্থা), `joytest N` (js0-এ নকল গেমপ্যাড — SDL-এর পথ পরীক্ষা; `joytest off`)। */
#ifndef ROZOS_JOYSTICK_H
#define ROZOS_JOYSTICK_H

#include <stdint.h>

#define ROZOS_JS_MAX     4
#define ROZOS_JS_AXES    8
#define ROZOS_JS_HATS    2
#define ROZOS_JS_MAGIC   0x31534A52u         /* "RJS1" */

/* SDL-এর মতো hat বিট */
#define ROZOS_JS_HAT_UP     1
#define ROZOS_JS_HAT_RIGHT  2
#define ROZOS_JS_HAT_DOWN   4
#define ROZOS_JS_HAT_LEFT   8

struct rozos_js_state {
    uint32_t magic;
    uint32_t connected;                      /* 1 = লাগানো */
    uint32_t serial;                         /* প্রতিবার নতুন যন্ত্র লাগালে বাড়ে */
    uint16_t vendor, product, version;
    uint16_t naxes, nbuttons, nhats;
    uint16_t gamepad;                        /* 1 = descriptor বলে Gamepad, 0 = Joystick */
    uint8_t axis_usage[ROZOS_JS_AXES];       /* HID usage-এর নিচের বাইট: 0x30 X … 0x37 Dial */
    char name[64];
    int16_t axes[ROZOS_JS_AXES];             /* -32768 … 32767 */
    uint8_t hats[ROZOS_JS_HATS];             /* ROZOS_JS_HAT_* */
    uint16_t pad0;
    uint32_t buttons;                        /* এখন চাপা (বিট ০ = বোতাম ১) */
    uint32_t pressed;                        /* শেষ পুরো পড়ার পরে চাপা হয়েছিল */
    uint64_t reports;                        /* কয়টা report এসেছে */
};

/* xhci.c থেকে */
void joy_init(void);
int  joy_hid_attach(const uint8_t *rdesc, int rlen, const char *name, uint16_t vid, uint16_t pid, uint16_t ver,
                    int *report_bytes);      /* গেমপ্যাড হলে slot (০..৩), নইলে -1 */
void joy_hid_report(int slot, const uint8_t *rep, int len);
void joy_detach(int slot);
/* kmon */
void joy_dump(void);
int  joy_test(int on);                       /* 1 = js0-এ নকল গেমপ্যাড (ঘুরন্ত অক্ষ, বোতাম ১ চাপা-ছাড়া), 0 = সরানো */

#endif
