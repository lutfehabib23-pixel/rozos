/* rozOS — জয়স্টিক/গেমপ্যাড (ধাপ ৪০খ) — নীতি আর /dev/jsN-এর গঠন rozos/joystick.h-এ
 *
 * report descriptor পড়ে (Generic Desktop Joystick/Gamepad হলে) ক্ষেত্রের জায়গা মনে রাখা: অক্ষ (X … Dial),
 * বোতাম (Button page ১-৩২), hat switch। প্রথম যে report ID-তে কোনো অক্ষ বা বোতাম আছে, শুধু সেটা পড়া হয়
 * (DualShock-এর মতো যন্ত্রে বাকি report vendor-এর)। অক্ষ logical min/max থেকে -32768..32767-এ। */
#include <stdint.h>
#include <stddef.h>
#include <rozos/joystick.h>
#include <rozos/devfs.h>
#include <rozos/heap.h>
#include <rozos/timer.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/spinlock.h>

struct joy_field { int16_t off, sz; int32_t lmin, lmax; };

struct joy_dev {
    int used;
    int rid;                                 /* report ID (0 = নেই) */
    struct joy_field axis[ROZOS_JS_AXES];
    struct joy_field hat[ROZOS_JS_HATS];
    int16_t btn_off[32];                     /* -1 = নেই */
    struct rozos_js_state st;
};

static struct joy_dev joys[ROZOS_JS_MAX];
static spinlock_t joy_lock = SPINLOCK_INIT;
static uint32_t joy_serial;
static int joy_fake;                         /* kmon joytest: js0 নকল */

/* report থেকে off বিট থেকে sz বিট (little-endian, HID-এর মতো) */
static int32_t joy_bits(const uint8_t *r, int len, int off, int sz, int sgn)
{
    uint32_t v = 0;
    int i;
    if (sz <= 0 || sz > 32 || off < 0 || (off + sz + 7) / 8 > len) return 0;
    for (i = 0; i < sz; i++)
        if (r[(off + i) >> 3] & (1u << ((off + i) & 7))) v |= 1u << i;
    if (sgn && sz < 32 && (v & (1u << (sz - 1)))) v |= ~0u << sz;
    return (int32_t)v;
}

static int16_t joy_scale(int32_t v, int32_t lmin, int32_t lmax)
{
    int64_t r;
    if (lmax <= lmin) return 0;
    if (v < lmin) v = lmin;
    if (v > lmax) v = lmax;
    r = ((int64_t)(v - lmin) * 65535) / ((int64_t)lmax - lmin) - 32768;
    return (int16_t)r;
}

/* HID hat (lmin..lmax = উত্তর, উত্তর-পূর্ব, … ৮ দিক; বাইরে = মাঝখানে) → SDL-এর বিট */
static uint8_t joy_hat(int32_t v, int32_t lmin, int32_t lmax)
{
    static const uint8_t dir[8] = {
        ROZOS_JS_HAT_UP, ROZOS_JS_HAT_UP | ROZOS_JS_HAT_RIGHT, ROZOS_JS_HAT_RIGHT, ROZOS_JS_HAT_RIGHT | ROZOS_JS_HAT_DOWN,
        ROZOS_JS_HAT_DOWN, ROZOS_JS_HAT_DOWN | ROZOS_JS_HAT_LEFT, ROZOS_JS_HAT_LEFT, ROZOS_JS_HAT_LEFT | ROZOS_JS_HAT_UP };
    if (v < lmin || v > lmax || lmax - lmin != 7) return 0;
    return dir[v - lmin];
}

/* report descriptor বোঝা। গেমপ্যাড/জয়স্টিক না হলে -1 */
static int joy_parse(struct joy_dev *j, const uint8_t *r, int n, int *bytes)
{
    uint32_t page = 0, rsize = 0, rcount = 0, rid = 0, umin = 0, umax = 0, usages[32];
    int32_t lmin = 0, lmax = 0;
    int i = 0, nus = 0, k, have_min = 0, have_max = 0, depth = 0, kind = 0, chosen = -1;
    static int16_t off[256];
    memset(off, 0, sizeof(off));
    for (k = 0; k < 32; k++) j->btn_off[k] = -1;
    while (i < n) {
        uint8_t b = r[i];
        int sz = b & 3, type = (b >> 2) & 3, tag = b >> 4;
        uint32_t v = 0;
        int32_t sv;
        if (b == 0xFE) { if (i + 1 >= n) break; i += 3 + r[i + 1]; continue; }   /* long item */
        if (sz == 3) sz = 4;
        if (i + 1 + sz > n) break;
        for (k = 0; k < sz; k++) v |= (uint32_t)r[i + 1 + k] << (8 * k);
        sv = sz == 1 ? (int8_t)v : sz == 2 ? (int16_t)v : (int32_t)v;
        i += 1 + sz;
        if (type == 1) {                                  /* global */
            if (tag == 0) page = v;
            else if (tag == 1) lmin = sv;
            else if (tag == 2) lmax = (lmin >= 0 && sz < 4) ? (int32_t)v : sv;   /* 0..255 লেখা 0xFF হলে */
            else if (tag == 7) rsize = v;
            else if (tag == 8) rid = v & 255;
            else if (tag == 9) rcount = v;
        } else if (type == 2) {                           /* local */
            uint32_t u = sz == 4 ? v : (page << 16) | v;
            if (tag == 0 && nus < 32) usages[nus++] = u;
            else if (tag == 1) { umin = u; have_min = 1; }
            else if (tag == 2) { umax = u; have_max = 1; }
        } else if (type == 0) {                           /* main */
            if (tag == 10) {                              /* Collection */
                if (depth == 0 && !kind && nus && (usages[0] == 0x10004 || usages[0] == 0x10005))
                    kind = usages[0] == 0x10005 ? 2 : 1;
                depth++;
            } else if (tag == 12) {                       /* End Collection */
                if (depth > 0) depth--;
            } else if (tag == 8 && rsize <= 32 && rcount <= 128) {   /* Input */
                if (kind && !(v & 1) && (v & 2)) {        /* ডেটা, variable */
                    for (k = 0; k < (int)rcount; k++) {
                        uint32_t u = nus ? usages[k < nus ? k : nus - 1] : (have_min ? umin + (uint32_t)k : 0);
                        int o = off[rid] + k * (int)rsize, a;
                        if (have_max && !nus && u > umax) u = 0;
                        if (chosen >= 0 && (int)rid != chosen) continue;
                        if (u >= 0x10030 && u <= 0x10037 && rsize >= 2) {
                            if (j->st.naxes >= ROZOS_JS_AXES) continue;
                            for (a = 0; a < j->st.naxes; a++) if (j->st.axis_usage[a] == (u & 0xFF)) break;
                            if (a < j->st.naxes) continue;   /* একই অক্ষ দুবার নয় */
                            a = j->st.naxes++;
                            j->st.axis_usage[a] = (uint8_t)(u & 0xFF);
                            j->axis[a].off = (int16_t)o; j->axis[a].sz = (int16_t)rsize;
                            j->axis[a].lmin = lmin; j->axis[a].lmax = lmax;
                            chosen = (int)rid;
                        } else if (u == 0x10039 && j->st.nhats < ROZOS_JS_HATS) {
                            a = j->st.nhats++;
                            j->hat[a].off = (int16_t)o; j->hat[a].sz = (int16_t)rsize;
                            j->hat[a].lmin = lmin; j->hat[a].lmax = lmax;
                            chosen = (int)rid;
                        } else if ((u >> 16) == 9 && (u & 0xFFFF) >= 1 && (u & 0xFFFF) <= 32 && rsize == 1) {
                            int bn = (int)(u & 0xFFFF) - 1;
                            if (j->btn_off[bn] < 0) j->btn_off[bn] = (int16_t)o;
                            if (bn + 1 > j->st.nbuttons) j->st.nbuttons = (uint16_t)(bn + 1);
                            chosen = (int)rid;
                        }
                    }
                }
                off[rid] = (int16_t)(off[rid] + (int)(rsize * rcount));
            }
            nus = 0;
            have_min = have_max = 0;
        }
    }
    if (!kind || chosen < 0 || (!j->st.naxes && !j->st.nbuttons)) return -1;
    j->rid = chosen;
    j->st.gamepad = kind == 2;
    *bytes = (off[chosen] + 7) / 8 + (chosen ? 1 : 0);
    return 0;
}

int joy_hid_attach(const uint8_t *rdesc, int rlen, const char *name, uint16_t vid, uint16_t pid, uint16_t ver,
                   int *report_bytes)
{
    struct joy_dev *tmp;
    int s, bytes = 0;
    if (!rdesc || rlen <= 0) return -1;
    tmp = (struct joy_dev *)kzalloc(sizeof(*tmp));
    if (!tmp) return -1;
    if (joy_parse(tmp, rdesc, rlen, &bytes) < 0) { kfree(tmp); return -1; }
    spin_lock(&joy_lock);
    for (s = 0; s < ROZOS_JS_MAX && joys[s].used; s++) {}
    if (s == ROZOS_JS_MAX) { spin_unlock(&joy_lock); kfree(tmp); return -1; }
    tmp->used = 1;
    tmp->st.magic = ROZOS_JS_MAGIC;
    tmp->st.connected = 1;
    tmp->st.serial = ++joy_serial;
    tmp->st.vendor = vid; tmp->st.product = pid; tmp->st.version = ver;
    strncpy(tmp->st.name, name && name[0] ? name : "USB gamepad", sizeof(tmp->st.name) - 1);
    joys[s] = *tmp;
    spin_unlock(&joy_lock);
    kfree(tmp);
    if (report_bytes) *report_bytes = bytes;
    return s;
}

void joy_hid_report(int slot, const uint8_t *rep, int len)
{
    struct joy_dev *j;
    int k;
    uint32_t btn = 0;
    if (slot < 0 || slot >= ROZOS_JS_MAX) return;
    j = &joys[slot];
    if (!j->used) return;
    if (j->rid) {
        if (len < 1 || rep[0] != j->rid) return;          /* অন্য report */
        rep++;
        len--;
    }
    spin_lock(&joy_lock);
    for (k = 0; k < j->st.naxes; k++) {
        const struct joy_field *f = &j->axis[k];
        j->st.axes[k] = joy_scale(joy_bits(rep, len, f->off, f->sz, f->lmin < 0), f->lmin, f->lmax);
    }
    for (k = 0; k < j->st.nhats; k++) {
        const struct joy_field *f = &j->hat[k];
        j->st.hats[k] = joy_hat(joy_bits(rep, len, f->off, f->sz, f->lmin < 0), f->lmin, f->lmax);
    }
    for (k = 0; k < 32; k++)
        if (j->btn_off[k] >= 0 && joy_bits(rep, len, j->btn_off[k], 1, 0)) btn |= 1u << k;
    j->st.buttons = btn;
    j->st.pressed |= btn;
    j->st.reports++;
    spin_unlock(&joy_lock);
}

void joy_detach(int slot)
{
    if (slot < 0 || slot >= ROZOS_JS_MAX) return;
    spin_lock(&joy_lock);
    joys[slot].used = 0;
    memset(&joys[slot].st, 0, sizeof(joys[slot].st));
    joys[slot].st.magic = ROZOS_JS_MAGIC;
    spin_unlock(&joy_lock);
}

/* kmon joytest: js0-এ নকল গেমপ্যাড — অক্ষ সময়ের সাথে ঘোরে, বোতাম ১ আধা সেকেন্ড পরপর চাপা/ছাড়া */
static void joy_fake_state(struct rozos_js_state *s)
{
    uint64_t t = timer_uptime_ms();
    int ph = (int)(t % 2000);
    memset(s, 0, sizeof(*s));
    s->magic = ROZOS_JS_MAGIC;
    s->connected = 1;
    s->serial = 0x80000000u;
    s->vendor = 0x1234; s->product = 0x0001; s->version = 1;
    s->naxes = 4; s->nbuttons = 12; s->nhats = 1; s->gamepad = 1;
    s->axis_usage[0] = 0x30; s->axis_usage[1] = 0x31; s->axis_usage[2] = 0x32; s->axis_usage[3] = 0x35;
    strncpy(s->name, "rozOS test gamepad (kmon joytest)", sizeof(s->name) - 1);
    s->axes[0] = (int16_t)(ph < 1000 ? ph * 65 - 32768 : (2000 - ph) * 65 - 32768);
    s->axes[1] = (int16_t)-s->axes[0];
    s->hats[0] = (t / 1000) % 2 ? ROZOS_JS_HAT_UP : 0;
    s->buttons = (t / 500) % 2 ? 1u : 0u;
    s->pressed = s->buttons;
    s->reports = t / 10;
}

static int64_t joy_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    int slot = (int)(uintptr_t)ctx;
    struct rozos_js_state s;
    if (off >= sizeof(s)) return 0;
    if (len > sizeof(s) - off) len = sizeof(s) - (size_t)off;
    if (slot == 0 && joy_fake) {
        joy_fake_state(&s);
    } else {
        spin_lock(&joy_lock);
        s = joys[slot].st;
        s.magic = ROZOS_JS_MAGIC;
        if (off == 0 && len == sizeof(s)) joys[slot].st.pressed = 0;   /* পুরো পড়া: latch মোছা */
        spin_unlock(&joy_lock);
    }
    memcpy(buf, (const uint8_t *)&s + off, len);
    return (int64_t)len;
}

void joy_init(void)
{
    static const char *const names[ROZOS_JS_MAX] = { "js0", "js1", "js2", "js3" };
    int i;
    for (i = 0; i < ROZOS_JS_MAX; i++) {
        joys[i].st.magic = ROZOS_JS_MAGIC;
        devfs_register(names[i], joy_read, NULL, (void *)(uintptr_t)i);
    }
}

int joy_test(int on)
{
    joy_fake = on ? 1 : 0;
    return 0;
}

void joy_dump(void)
{
    int i, k, any = 0;
    for (i = 0; i < ROZOS_JS_MAX; i++) {
        struct rozos_js_state s;
        spin_lock(&joy_lock);
        s = joys[i].st;
        spin_unlock(&joy_lock);
        if (i == 0 && joy_fake) joy_fake_state(&s);
        if (!s.connected) continue;
        any = 1;
        kprintf("js%d: \"%s\" %04x:%04x %s, %u axes, %u buttons, %u hats, %llu reports\n", i, s.name, s.vendor,
                s.product, s.gamepad ? "gamepad" : "joystick", s.naxes, s.nbuttons, s.nhats,
                (unsigned long long)s.reports);
        kprintf("     axes");
        for (k = 0; k < s.naxes; k++) kprintf(" %02x:%d", s.axis_usage[k], s.axes[k]);
        kprintf("  buttons %08x  hats %u %u\n", s.buttons, s.hats[0], s.hats[1]);
    }
    if (!any) kprintf("no gamepad (USB HID joystick/gamepad; Xbox controllers not yet) - `joytest on` makes a test one\n");
}
