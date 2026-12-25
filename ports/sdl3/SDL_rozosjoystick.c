/*
  rozOS — SDL3-এর জয়স্টিক ড্রাইভার "rozos" (ধাপ ৪০খ)
  Copyright (C) 2026 rozOS. zlib লাইসেন্স (SDL-এর মতোই)।

  কার্নেলের /dev/js0..3 (USB HID গেমপ্যাড, <sys/joystick.h>) থেকে:
  - Detect: প্রতিটা ফাইলের শুরুটুকু (connected, serial) পড়ে — লাগানো/খোলা (serial বদলালে নতুন যন্ত্র)।
    ছোট পড়া তাই "pressed" মোছে না।
  - Update: পুরো অবস্থা পড়ে আগের সাথে তুলনা → SDL_SendJoystickAxis/Button/Hat। "pressed"-এ থাকা কিন্তু এখন
    ছাড়া বোতাম = দুই পড়ার মাঝে চাপা-ছাড়া হয়েছে → চাপা আর ছাড়া দুটোই পাঠানো (দ্রুত চাপ হারায় না)।
  - GUID: USB vendor/product/version (SDL_CreateJoystickGUID) — SDL-এর গেমপ্যাড তালিকায় মিললে সেটা।
  - না মিললে GetGamepadMapping: DirectInput-এর সাধারণ ক্রম (DualShock 4, Logitech D-mode, 8BitDo D-mode …):
    বোতাম ১ = X(বাঁ), ২ = A(নিচে), ৩ = B(ডানে), ৪ = Y(ওপরে), ৫/৬ = LB/RB, ৭/৮ = LT/RT, ৯ = Back, ১০ = Start,
    ১১/১২ = বাঁ/ডান স্টিক চাপ, ১৩ = Guide; বাঁ স্টিক X/Y; ডান স্টিক Z/Rz থাকলে সেটা (ট্রিগার তখন Rx/Ry),
    নইলে Rx/Ry (ট্রিগার Z/Rz); hat = D-pad।
  রাম্বল, LED, সেন্সর এখনো নেই।
*/
#include "SDL_internal.h"

#ifdef SDL_JOYSTICK_ROZOS

#include "../SDL_sysjoystick.h"
#include "../SDL_joystick_c.h"

#include <fcntl.h>
#include <unistd.h>
#include <sys/joystick.h>

struct roz_slot {
    bool present;
    Uint32 serial;
    SDL_JoystickID id;
    struct rozos_js_state st;                /* Detect-এর সময়ের অবস্থা (নাম, GUID-এর জন্য) */
};

struct joystick_hwdata {
    int slot;
    int fd;
    struct rozos_js_state last;
};

static struct roz_slot roz_slots[ROZOS_JS_MAX];
static int roz_nslots;                       /* লাগানো কয়টা */

static int roz_read(int slot, struct rozos_js_state *s, size_t len)
{
    char path[16];
    int fd, r;
    SDL_snprintf(path, sizeof(path), "/dev/js%d", slot);
    fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    r = (int)pread(fd, s, len, 0);
    close(fd);
    return r == (int)len && s->magic == ROZOS_JS_MAGIC ? 0 : -1;
}

/* device_index (০.. লাগানোগুলোর মধ্যে) → slot */
static int roz_slot_of(int device_index)
{
    int i, n = 0;
    for (i = 0; i < ROZOS_JS_MAX; i++)
        if (roz_slots[i].present && n++ == device_index) return i;
    return -1;
}

static void ROZOS_JoystickDetect(void)
{
    static Uint64 last_ms;
    Uint64 now_ms = SDL_GetTicks();
    int i;
    if (last_ms && now_ms - last_ms < 500) return;   /* প্রতি ফ্রেমে নয় — আধা সেকেন্ডে একবার */
    last_ms = now_ms ? now_ms : 1;
    for (i = 0; i < ROZOS_JS_MAX; i++) {
        struct rozos_js_state s;
        struct roz_slot *r = &roz_slots[i];
        bool now;
        SDL_zero(s);
        /* শুধু শুরুর অংশ (connected, serial …, name পর্যন্ত) — pressed মোছে না */
        now = roz_read(i, &s, offsetof(struct rozos_js_state, axes)) == 0 && s.connected;
        if (r->present && (!now || s.serial != r->serial)) {   /* খোলা হয়েছে (বা অন্য যন্ত্র) */
            r->present = false;
            roz_nslots--;
            SDL_PrivateJoystickRemoved(r->id);
        }
        if (now && !r->present) {
            r->present = true;
            r->serial = s.serial;
            r->st = s;
            r->id = SDL_GetNextObjectID();
            roz_nslots++;
            SDL_PrivateJoystickAdded(r->id);
        }
    }
}

static bool ROZOS_JoystickInit(void)
{
    SDL_zeroa(roz_slots);
    roz_nslots = 0;
    ROZOS_JoystickDetect();
    return true;
}

static int ROZOS_JoystickGetCount(void)
{
    return roz_nslots;
}

static bool ROZOS_JoystickIsDevicePresent(Uint16 vendor_id, Uint16 product_id, Uint16 version, const char *name)
{
    return false;
}

static const char *ROZOS_JoystickGetDeviceName(int device_index)
{
    int s = roz_slot_of(device_index);
    return s < 0 ? NULL : roz_slots[s].st.name;
}

static const char *ROZOS_JoystickGetDevicePath(int device_index)
{
    static const char *const paths[ROZOS_JS_MAX] = { "/dev/js0", "/dev/js1", "/dev/js2", "/dev/js3" };
    int s = roz_slot_of(device_index);
    return s < 0 ? NULL : paths[s];
}

static int ROZOS_JoystickGetDeviceSteamVirtualGamepadSlot(int device_index)
{
    return -1;
}

static int ROZOS_JoystickGetDevicePlayerIndex(int device_index)
{
    return roz_slot_of(device_index);
}

static void ROZOS_JoystickSetDevicePlayerIndex(int device_index, int player_index)
{
}

static SDL_GUID ROZOS_JoystickGetDeviceGUID(int device_index)
{
    int s = roz_slot_of(device_index);
    SDL_GUID g;
    if (s < 0) { SDL_zero(g); return g; }
    return SDL_CreateJoystickGUID(SDL_HARDWARE_BUS_USB, roz_slots[s].st.vendor, roz_slots[s].st.product,
                                  roz_slots[s].st.version, NULL, roz_slots[s].st.name, 0, 0);
}

static SDL_JoystickID ROZOS_JoystickGetDeviceInstanceID(int device_index)
{
    int s = roz_slot_of(device_index);
    return s < 0 ? 0 : roz_slots[s].id;
}

static bool ROZOS_JoystickOpen(SDL_Joystick *joystick, int device_index)
{
    int s = roz_slot_of(device_index);
    struct joystick_hwdata *h;
    char path[16];
    if (s < 0) return SDL_SetError("rozos: no such joystick");
    h = (struct joystick_hwdata *)SDL_calloc(1, sizeof(*h));
    if (!h) return false;
    SDL_snprintf(path, sizeof(path), "/dev/js%d", s);
    h->fd = open(path, O_RDONLY);
    if (h->fd < 0) { SDL_free(h); return SDL_SetError("rozos: cannot open %s", path); }
    h->slot = s;
    h->last = roz_slots[s].st;
    SDL_zeroa(h->last.axes);
    SDL_zeroa(h->last.hats);
    h->last.buttons = 0;
    joystick->hwdata = h;
    joystick->naxes = roz_slots[s].st.naxes;
    joystick->nbuttons = roz_slots[s].st.nbuttons;
    joystick->nhats = roz_slots[s].st.nhats;
    return true;
}

static bool ROZOS_JoystickRumble(SDL_Joystick *joystick, Uint16 low_frequency_rumble, Uint16 high_frequency_rumble)
{
    return SDL_Unsupported();
}

static bool ROZOS_JoystickRumbleTriggers(SDL_Joystick *joystick, Uint16 left_rumble, Uint16 right_rumble)
{
    return SDL_Unsupported();
}

static bool ROZOS_JoystickSetLED(SDL_Joystick *joystick, Uint8 red, Uint8 green, Uint8 blue)
{
    return SDL_Unsupported();
}

static bool ROZOS_JoystickSendEffect(SDL_Joystick *joystick, const void *data, int size)
{
    return SDL_Unsupported();
}

static bool ROZOS_JoystickSetSensorsEnabled(SDL_Joystick *joystick, bool enabled)
{
    return SDL_Unsupported();
}

static void ROZOS_JoystickUpdate(SDL_Joystick *joystick)
{
    struct joystick_hwdata *h = joystick->hwdata;
    struct rozos_js_state s;
    Uint64 ts;
    int k;
    if (!h || h->fd < 0) return;
    if (pread(h->fd, &s, sizeof(s), 0) != (ssize_t)sizeof(s) || s.magic != ROZOS_JS_MAGIC || !s.connected ||
        s.serial != roz_slots[h->slot].serial) return;   /* খোলা — Detect সরাবে */
    ts = SDL_GetTicksNS();
    for (k = 0; k < s.naxes && k < joystick->naxes; k++)
        if (s.axes[k] != h->last.axes[k]) SDL_SendJoystickAxis(ts, joystick, (Uint8)k, s.axes[k]);
    for (k = 0; k < s.nhats && k < joystick->nhats; k++)
        if (s.hats[k] != h->last.hats[k]) SDL_SendJoystickHat(ts, joystick, (Uint8)k, s.hats[k]);
    for (k = 0; k < s.nbuttons && k < joystick->nbuttons; k++) {
        Uint32 m = 1u << k;
        bool was = (h->last.buttons & m) != 0, is = (s.buttons & m) != 0;
        if (!was && !is && (s.pressed & m)) {            /* দুই পড়ার মাঝে চাপা-ছাড়া */
            SDL_SendJoystickButton(ts, joystick, (Uint8)k, true);
            SDL_SendJoystickButton(ts, joystick, (Uint8)k, false);
        } else if (was != is) {
            SDL_SendJoystickButton(ts, joystick, (Uint8)k, is);
        }
    }
    h->last = s;
}

static void ROZOS_JoystickClose(SDL_Joystick *joystick)
{
    struct joystick_hwdata *h = joystick->hwdata;
    if (h) {
        if (h->fd >= 0) close(h->fd);
        SDL_free(h);
        joystick->hwdata = NULL;
    }
}

static void ROZOS_JoystickQuit(void)
{
    SDL_zeroa(roz_slots);
    roz_nslots = 0;
}

static int roz_axis_index(const struct rozos_js_state *s, Uint8 usage)
{
    int k;
    for (k = 0; k < s->naxes; k++)
        if (s->axis_usage[k] == usage) return k;
    return -1;
}

static void roz_map_button(SDL_InputMapping *m, const struct rozos_js_state *s, int b)
{
    if (b < s->nbuttons) { m->kind = EMappingKind_Button; m->target = (Uint8)b; }
}

static void roz_map_axis(SDL_InputMapping *m, int a)
{
    if (a >= 0) { m->kind = EMappingKind_Axis; m->target = (Uint8)a; }
}

static bool ROZOS_JoystickGetGamepadMapping(int device_index, SDL_GamepadMapping *out)
{
    int s = roz_slot_of(device_index), lt, rt;
    const struct rozos_js_state *st;
    if (s < 0) return false;
    st = &roz_slots[s].st;
    if (!st->gamepad && st->nbuttons < 4) return false;    /* উড়োজাহাজের স্টিকের মতো — শুধু জয়স্টিক */
    roz_map_button(&out->x, st, 0);
    roz_map_button(&out->a, st, 1);
    roz_map_button(&out->b, st, 2);
    roz_map_button(&out->y, st, 3);
    roz_map_button(&out->leftshoulder, st, 4);
    roz_map_button(&out->rightshoulder, st, 5);
    roz_map_button(&out->back, st, 8);
    roz_map_button(&out->start, st, 9);
    roz_map_button(&out->leftstick, st, 10);
    roz_map_button(&out->rightstick, st, 11);
    roz_map_button(&out->guide, st, 12);
    roz_map_axis(&out->leftx, roz_axis_index(st, 0x30));
    roz_map_axis(&out->lefty, roz_axis_index(st, 0x31));
    if (roz_axis_index(st, 0x32) >= 0 && roz_axis_index(st, 0x35) >= 0) {
        roz_map_axis(&out->rightx, roz_axis_index(st, 0x32));
        roz_map_axis(&out->righty, roz_axis_index(st, 0x35));
        lt = roz_axis_index(st, 0x33);
        rt = roz_axis_index(st, 0x34);
    } else {
        roz_map_axis(&out->rightx, roz_axis_index(st, 0x33));
        roz_map_axis(&out->righty, roz_axis_index(st, 0x34));
        lt = roz_axis_index(st, 0x32);
        rt = roz_axis_index(st, 0x35);
    }
    if (lt >= 0 && rt >= 0) {
        roz_map_axis(&out->lefttrigger, lt);
        roz_map_axis(&out->righttrigger, rt);
    } else {
        roz_map_button(&out->lefttrigger, st, 6);
        roz_map_button(&out->righttrigger, st, 7);
    }
    if (st->nhats) {
        out->dpup.kind = out->dpdown.kind = out->dpleft.kind = out->dpright.kind = EMappingKind_Hat;
        out->dpup.target = 0x01;                     /* hat ০-এর বিট: ১ ওপরে, ২ ডানে, ৪ নিচে, ৮ বাঁয়ে */
        out->dpright.target = 0x02;
        out->dpdown.target = 0x04;
        out->dpleft.target = 0x08;
    }
    return true;
}

SDL_JoystickDriver SDL_ROZOS_JoystickDriver = {
    ROZOS_JoystickInit,
    ROZOS_JoystickGetCount,
    ROZOS_JoystickDetect,
    ROZOS_JoystickIsDevicePresent,
    ROZOS_JoystickGetDeviceName,
    ROZOS_JoystickGetDevicePath,
    ROZOS_JoystickGetDeviceSteamVirtualGamepadSlot,
    ROZOS_JoystickGetDevicePlayerIndex,
    ROZOS_JoystickSetDevicePlayerIndex,
    ROZOS_JoystickGetDeviceGUID,
    ROZOS_JoystickGetDeviceInstanceID,
    ROZOS_JoystickOpen,
    ROZOS_JoystickRumble,
    ROZOS_JoystickRumbleTriggers,
    ROZOS_JoystickSetLED,
    ROZOS_JoystickSendEffect,
    ROZOS_JoystickSetSensorsEnabled,
    ROZOS_JoystickUpdate,
    ROZOS_JoystickClose,
    ROZOS_JoystickQuit,
    ROZOS_JoystickGetGamepadMapping
};

#endif /* SDL_JOYSTICK_ROZOS */
