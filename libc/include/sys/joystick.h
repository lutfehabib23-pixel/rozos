/* rozlibc — /dev/js0 … /dev/js3: গেমপ্যাড/জয়স্টিক (ধাপ ৪০খ)
 *
 *   int fd = open("/dev/js0", O_RDONLY);
 *   struct rozos_js_state s;
 *   pread(fd, &s, sizeof(s), 0);              // s.connected, s.axes[], s.buttons, s.hats[] …
 *
 * প্রতিবার offset 0 থেকে পুরো struct পড়ুন (pread বা lseek(fd, 0, SEEK_SET) + read)। পুরো struct পড়লে
 * "pressed" মুছে যায় — শেষ পড়ার পরে খুব দ্রুত চাপা-ছাড়া বোতামও তাতে থাকে। সাধারণত SDL-এর মাধ্যমে
 * (SDL_OpenGamepad / SDL_OpenJoystick) — help joystick। kernel/include/rozos/joystick.h-এর সাথে মিলতে হবে। */
#ifndef _SYS_JOYSTICK_H
#define _SYS_JOYSTICK_H
#ifdef __cplusplus
extern "C" {
#endif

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

#ifdef __cplusplus
}
#endif
#endif
