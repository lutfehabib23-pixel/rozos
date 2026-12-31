/* rozOS — PS/2 কিবোর্ড ড্রাইভার (IRQ1, scancode set 1, US QWERTY)
 *
 * IRQ হ্যান্ডলার শুধু scancode অনুবাদ করে একটা রিং বাফারে রাখে — স্ক্রিনে কিছু
 * লেখে না। পড়ার দিক (keyboard_getkey) সাধারণ কোড থেকে ডাকা হয়।
 * এক লেখক (IRQ) ও এক পাঠক — তাই head/tail volatile হলেই যথেষ্ট। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/sched.h>
#include <rozos/keyboard.h>
#include <rozos/ps2.h>
#include <rozos/timer.h>
#include <arch/x86_64/pic.h>
#include <arch/x86_64/io.h>
#include <arch/x86_64/cpu.h>
#include <rozos/kshot.h>
#include <rozos/spinlock.h>

#define KBD_BUFFER_SIZE 256     /* 2-এর ঘাত হতে হবে */
#define KBD_CMD_SET_LEDS 0xED
#define KBD_CMD_ENABLE_SCANNING 0xF4

/* ---------- scancode set 1 → ASCII ---------- */

static const char map_normal[0x59] = {
    0,    27,  '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0,   /* 0x1D LCtrl */
    'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',
    0,   /* 0x2A LShift */
    '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/',
    0,   /* 0x36 RShift */
    '*', /* 0x37 keypad * */
    0,   /* 0x38 LAlt */
    ' ',
    0,   /* 0x3A CapsLock */
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,        /* F1-F10 */
    0,   /* 0x45 NumLock */
    0,   /* 0x46 ScrollLock */
    '7', '8', '9', '-', '4', '5', '6', '+', '1', '2', '3', '0', '.',   /* keypad 0x47-0x53 */
    0, 0, 0,                             /* 0x54-0x56 */
    0, 0                                 /* F11, F12 */
};

static const char map_shift[0x59] = {
    0,    27,  '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
    '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0,
    'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',
    0,
    '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?',
    0,
    '*',
    0,
    ' ',
    0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0,
    0,
    '7', '8', '9', '-', '4', '5', '6', '+', '1', '2', '3', '0', '.',
    0, 0, 0,
    0, 0
};

/* NumLock বন্ধ থাকলে keypad-এর নেভিগেশন কী (0x47-0x53) */
static const int keypad_nav[13] = {
    KEY_HOME, KEY_UP, KEY_PAGE_UP, '-', KEY_LEFT, 0, KEY_RIGHT, '+',
    KEY_END, KEY_DOWN, KEY_PAGE_DOWN, KEY_INSERT, KEY_DELETE
};

/* ---------- অবস্থা ---------- */

static volatile int key_buffer[KBD_BUFFER_SIZE];
static volatile uint32_t buf_head, buf_tail;
static volatile uint8_t mods = KEYMOD_NUM;     /* NumLock ডিফল্ট চালু */
static volatile uint8_t last_scancode;
static int extended;                           /* আগের বাইট 0xE0 ছিল */
static int pause_skip;                         /* Pause কী-র 0xE1 সিকোয়েন্সের বাকি বাইট */
static int lshift, rshift, lctrl, rctrl, lalt, ralt;

/* ধাপ ১৮ক: কাঁচা ঘটনার আলাদা সারি (চাপা + ছাড়া) — /dev/keyev */
#define RAW_BUFFER_SIZE 256     /* 2-এর ঘাত */
#define RAW_IDLE_MS 1000        /* এতক্ষণ কেউ না পড়লে জমা হয় না (পুরোনো ঘটনা গেমে যায় না) */
static volatile int raw_buffer[RAW_BUFFER_SIZE];
static volatile uint32_t raw_head, raw_tail;
static volatile uint64_t raw_last_active;
static int raw_seen_reader;
static uint32_t raw_down[0x140 / 32];   /* কোন কী এখন চাপা (repeat চেনার জন্য) */

static int (*intr_hook)(void);
/* ধাপ ৩৪ঙ-১: scancode-এর অবস্থা আর দুই সারি — ইন্টারাপ্ট, USB কিবোর্ড (usbd) আর পাঠক
 * আলাদা কোরে হতে পারে, তাই "ইন্টারাপ্ট বন্ধ" যথেষ্ট নয় */
static spinlock_t kbd_lock = SPINLOCK_INIT;            /* ধাপ ১৪: Ctrl+C → কনসোলের SIGINT (1 = কী ফেলে দাও) */

void keyboard_set_intr_hook(int (*fn)(void))
{
    intr_hook = fn;
}

static void push_key(int key)
{
    uint32_t next = (buf_head + 1) & (KBD_BUFFER_SIZE - 1);
    if (key == 3 && intr_hook && intr_hook()) {
        return;
    }
    if (next == buf_tail) {
        return;                                /* বাফার পূর্ণ — কী হারাবে */
    }
    key_buffer[buf_head] = key;
    buf_head = next;
    sched_event();                             /* ধাপ ২০ঘ */
}

static void push_raw(int code, int released)
{
    uint32_t bit, word, next;
    int ev;
    if (code <= 0 || code >= 0x140) {
        return;
    }
    word = (uint32_t)code / 32;
    bit = 1u << ((uint32_t)code % 32);
    ev = code | ((int)(mods & 7) << 16);
    if (released) {
        raw_down[word] &= ~bit;
        ev |= KEYEV_RELEASE;
    } else {
        if (raw_down[word] & bit) ev |= KEYEV_REPEAT;
        raw_down[word] |= bit;
    }
    if (!raw_seen_reader || timer_uptime_ms() - raw_last_active > RAW_IDLE_MS) {
        raw_tail = raw_head;                   /* কেউ পড়ছে না — সারি খালি রাখা */
        return;
    }
    next = (raw_head + 1) & (RAW_BUFFER_SIZE - 1);
    if (next == raw_tail) {
        return;
    }
    raw_buffer[raw_head] = ev;
    raw_head = next;
    sched_event();                             /* ধাপ ২০ঘ */
}

/* scancode (set 1) → কাঁচা কোড; extended = আগে 0xE0 ছিল */
static int raw_code(uint8_t code, int ext)
{
    if (ext) {
        switch (code) {
        case 0x1D: return KEY_RCTRL;
        case 0x38: return KEY_RALT;
        case 0x1C: return '\n';
        case 0x35: return '/';
        case 0x47: return KEY_HOME;
        case 0x48: return KEY_UP;
        case 0x49: return KEY_PAGE_UP;
        case 0x4B: return KEY_LEFT;
        case 0x4D: return KEY_RIGHT;
        case 0x4F: return KEY_END;
        case 0x50: return KEY_DOWN;
        case 0x51: return KEY_PAGE_DOWN;
        case 0x52: return KEY_INSERT;
        case 0x53: return KEY_DELETE;
        case 0x37: return KEY_PRINT;           /* ধাপ ২৭ক */
        case 0x5B: return KEY_LSUPER;          /* ধাপ ৩৪চ: Windows কী (USB-এর GUI কী-ও E0 5B/5C হয়ে আসে) */
        case 0x5C: return KEY_RSUPER;
        case 0x5D: return KEY_MENU;
        default: return 0;                     /* PrintScreen-এর ভুয়া shift ... */
        }
    }
    switch (code) {
    case 0x2A: return KEY_LSHIFT;
    case 0x36: return KEY_RSHIFT;
    case 0x1D: return KEY_LCTRL;
    case 0x38: return KEY_LALT;
    case 0x3A: return KEY_CAPSLOCK;
    case 0x45: return KEY_NUMLOCK;
    case 0x46: return KEY_SCROLLLOCK;
    case 0x57: return KEY_F11;
    case 0x58: return KEY_F12;
    case 0x54: return KEY_PRINT;               /* ধাপ ২৭ক: Alt+Print Screen (SysRq) */
    default: break;
    }
    if (code >= 0x3B && code <= 0x44) return KEY_F1 + (code - 0x3B);
    if (code >= 0x47 && code <= 0x53 && !(mods & KEYMOD_NUM)) return keypad_nav[code - 0x47];
    if (code < sizeof(map_normal)) return (unsigned char)map_normal[code];
    return 0;
}

/* ধাপ ৩৭প: আলোর অবস্থা HID-এর ক্রমে (বিট ০ NumLock, ১ CapsLock, ২ ScrollLock) — Bluetooth কিবোর্ডে পাঠাতে (/dev/btinput) */
uint8_t keyboard_led_bits(void)
{
    uint8_t m = mods, l = 0;
    if (m & KEYMOD_NUM)    l |= 0x01;
    if (m & KEYMOD_CAPS)   l |= 0x02;
    if (m & KEYMOD_SCROLL) l |= 0x04;
    return l;
}

static void update_leds(void)
{
    uint8_t leds = 0;
    if (mods & KEYMOD_SCROLL) leds |= 0x01;
    if (mods & KEYMOD_NUM)    leds |= 0x02;
    if (mods & KEYMOD_CAPS)   leds |= 0x04;
    /* ACK (0xFA) পরে IRQ হয়ে আসবে, হ্যান্ডলার সেটা উপেক্ষা করে */
    ps2_write_data(KBD_CMD_SET_LEDS);
    ps2_write_data(leds);
}

/* init-এর সময় (ইন্টারাপ্ট বন্ধ): ACK নিজেই পড়ে নেয়, যাতে পরে মাউস ইনিশিয়ালাইজ
 * করার সময় কিবোর্ডের পুরনো ACK ভুল করে মাউসের উত্তর হিসেবে পড়া না হয় */
static void update_leds_sync(void)
{
    uint8_t leds = 0, ack;
    if (mods & KEYMOD_SCROLL) leds |= 0x01;
    if (mods & KEYMOD_NUM)    leds |= 0x02;
    if (mods & KEYMOD_CAPS)   leds |= 0x04;
    ps2_write_data(KBD_CMD_SET_LEDS);
    ps2_read_data(&ack);
    ps2_write_data(leds);
    ps2_read_data(&ack);
}

static void refresh_modifiers(void)
{
    uint8_t m = mods & (KEYMOD_CAPS | KEYMOD_NUM | KEYMOD_SCROLL);
    if (lshift || rshift) m |= KEYMOD_SHIFT;
    if (lctrl || rctrl)   m |= KEYMOD_CTRL;
    if (lalt || ralt)     m |= KEYMOD_ALT;
    mods = m;
}

static void handle_extended(uint8_t code, int released)
{
    int key = 0;

    switch (code) {
    case 0x1D: rctrl = !released; refresh_modifiers(); return;
    case 0x38: ralt  = !released; refresh_modifiers(); return;
    case 0x2A: case 0x36: return;              /* PrintScreen-এর ভুয়া shift */
    default: break;
    }
    if (released) {
        return;
    }
    switch (code) {
    case 0x1C: key = '\n'; break;              /* keypad Enter */
    case 0x35: key = '/'; break;               /* keypad / */
    case 0x47: key = KEY_HOME; break;
    case 0x48: key = KEY_UP; break;
    case 0x49: key = KEY_PAGE_UP; break;
    case 0x4B: key = KEY_LEFT; break;
    case 0x4D: key = KEY_RIGHT; break;
    case 0x4F: key = KEY_END; break;
    case 0x50: key = KEY_DOWN; break;
    case 0x51: key = KEY_PAGE_DOWN; break;
    case 0x52: key = KEY_INSERT; break;
    case 0x53: key = KEY_DELETE; break;
    case 0x37: key = KEY_PRINT; kshot_key(); break;   /* ধাপ ২৭ক: Print Screen */
    default: break;
    }
    if (key) {
        push_key(key);
    }
}

static void handle_scancode(uint8_t sc)
{
    int released, key;
    uint8_t code;
    char c;

    last_scancode = sc;

    if (sc == PS2_DEV_ACK || sc == PS2_DEV_RESEND || sc == 0x00 || sc == 0xFF) {
        return;                                /* ACK/ত্রুটি — কী নয় */
    }
    if (pause_skip) {
        pause_skip--;
        return;
    }
    if (sc == 0xE1) {
        pause_skip = 5;                        /* Pause: E1 1D 45 E1 9D C5 */
        return;
    }
    if (sc == 0xE0) {
        extended = 1;
        return;
    }

    released = (sc & 0x80) != 0;
    code = sc & 0x7F;

    push_raw(raw_code(code, extended), released);   /* ধাপ ১৮ক */

    if (extended) {
        extended = 0;
        handle_extended(code, released);
        return;
    }

    /* modifier */
    switch (code) {
    case 0x2A: lshift = !released; refresh_modifiers(); return;
    case 0x36: rshift = !released; refresh_modifiers(); return;
    case 0x1D: lctrl  = !released; refresh_modifiers(); return;
    case 0x38: lalt   = !released; refresh_modifiers(); return;
    default: break;
    }
    if (released) {
        return;
    }

    /* lock কী */
    if (code == 0x3A) { mods ^= KEYMOD_CAPS;   update_leds(); return; }
    if (code == 0x45) { mods ^= KEYMOD_NUM;    update_leds(); return; }
    if (code == 0x46) { mods ^= KEYMOD_SCROLL; update_leds(); return; }

    /* ফাংশন কী */
    if (code >= 0x3B && code <= 0x44) { push_key(KEY_F1 + (code - 0x3B)); return; }
    if (code == 0x57) { push_key(KEY_F11); return; }
    if (code == 0x58) { push_key(KEY_F12); return; }
    if (code == 0x54) { kshot_key(); push_key(KEY_PRINT); return; }   /* ধাপ ২৭ক: Alt+Print Screen */

    /* keypad, NumLock বন্ধ */
    if (code >= 0x47 && code <= 0x53 && !(mods & KEYMOD_NUM)) {
        key = keypad_nav[code - 0x47];
        if (key) {
            push_key(key);
        }
        return;
    }

    if (code >= sizeof(map_normal)) {
        return;
    }
    c = (mods & KEYMOD_SHIFT) ? map_shift[code] : map_normal[code];
    if (!c) {
        return;
    }
    /* CapsLock শুধু অক্ষরে প্রভাব ফেলে, আর Shift-এর সাথে উল্টে যায় */
    if ((mods & KEYMOD_CAPS) && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
        c ^= 0x20;
    }
    /* Ctrl + অক্ষর → কন্ট্রোল কোড 1-26 */
    if (mods & KEYMOD_CTRL) {
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 1);
        else if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 1);
    }
    push_key((unsigned char)c);
}

/* ধাপ ১৫খ: USB কিবোর্ড — HID কোড থেকে বানানো PS/2 (set 1) scancode একই পথে
 * (modifier, CapsLock, Ctrl+C সব একরকম) */
void keyboard_inject_scancode(uint8_t sc)
{
    uint64_t f = spin_lock_irqsave(&kbd_lock);
    handle_scancode(sc);
    spin_unlock_irqrestore(&kbd_lock, f);
}

static void keyboard_irq(uint8_t irq, struct interrupt_frame *frame)
{
    (void)irq;
    (void)frame;
    {
        uint8_t sc = inb(PS2_DATA_PORT);
        spin_lock(&kbd_lock);                    /* ৩৪ঙ-১ (ইন্টারাপ্টে IF আগেই ০) */
        handle_scancode(sc);
        spin_unlock(&kbd_lock);
    }
}

int keyboard_init(void)
{
    uint8_t ack = 0;

    if (!ps2_present()) {
        return 0;
    }
    buf_head = buf_tail = 0;

    /* scanning চালু (কিছু ফার্মওয়্যার বন্ধ রেখে দেয়) */
    ps2_write_data(KBD_CMD_ENABLE_SCANNING);
    ps2_read_data(&ack);

    update_leds_sync();
    ps2_flush();

    irq_register(IRQ_KEYBOARD, keyboard_irq);
    ps2_write_config(ps2_read_config() | 0x01);   /* কন্ট্রোলারে IRQ1 চালু */
    return 1;
}

int keyboard_try_getkey(int *key)
{
    uint64_t f = spin_lock_irqsave(&kbd_lock);   /* ৩৪ঙ-১ */
    if (buf_tail == buf_head) {
        spin_unlock_irqrestore(&kbd_lock, f);
        return 0;
    }
    *key = key_buffer[buf_tail];
    buf_tail = (buf_tail + 1) & (KBD_BUFFER_SIZE - 1);
    spin_unlock_irqrestore(&kbd_lock, f);
    return 1;
}

/* ধাপ ১৩: poll()-এর জন্য — বাফারে কী আছে কিনা (না সরিয়ে) */
int keyboard_has_key(void)
{
    return buf_tail != buf_head;
}

/* ধাপ ১৮ক: কাঁচা ঘটনা — পড়া বা poll করাই "কেউ শুনছে" চিহ্ন */
int keyboard_try_getraw(int *ev)
{
    uint64_t now = timer_uptime_ms(), f;
    f = spin_lock_irqsave(&kbd_lock);            /* ৩৪ঙ-১ */
    raw_seen_reader = 1;
    raw_last_active = now;
    if (raw_tail == raw_head) {
        spin_unlock_irqrestore(&kbd_lock, f);
        return 0;
    }
    *ev = raw_buffer[raw_tail];
    raw_tail = (raw_tail + 1) & (RAW_BUFFER_SIZE - 1);
    spin_unlock_irqrestore(&kbd_lock, f);
    return 1;
}

/* ধাপ ৪২ধ: অনুমতির জানালা শুরু (on) / শেষ। দুই সারি খালি; শেষে, শুরুতে চাপা ছিল আর মাঝে ছাড়া হয়েছে এমন কী-র
 * "ছাড়া" ঘটনা দেওয়া হয়, নইলে গেম বা ডেস্কটপ ভাবত কী-টা এখনো চাপা */
void keyboard_secure(int on)
{
    static uint32_t was_down[0x140 / 32];
    uint64_t f = spin_lock_irqsave(&kbd_lock);
    int i;
    buf_tail = buf_head;
    raw_tail = raw_head;
    if (on) {
        for (i = 0; i < 0x140 / 32; i++) was_down[i] = raw_down[i];
    } else {
        raw_last_active = timer_uptime_ms();
        for (i = 1; i < 0x140; i++)
            if ((was_down[i / 32] & ~raw_down[i / 32]) & (1u << (i % 32))) push_raw(i, 1);
    }
    spin_unlock_irqrestore(&kbd_lock, f);
}

int keyboard_has_raw(void)
{
    raw_seen_reader = 1;
    raw_last_active = timer_uptime_ms();
    return raw_tail != raw_head;
}

int keyboard_getkey(void)
{
    int key;
    for (;;) {
        cpu_cli();
        if (keyboard_try_getkey(&key)) {
            cpu_sti();
            return key;
        }
        sched_relax();
    }
}

uint8_t keyboard_modifiers(void)
{
    return mods;
}

uint8_t keyboard_last_scancode(void)
{
    return last_scancode;
}

const char *keyboard_key_name(int key)
{
    static const char *const names[] = {
        "Up", "Down", "Left", "Right", "Home", "End", "PageUp", "PageDown",
        "Insert", "Delete", "F1", "F2", "F3", "F4", "F5", "F6",
        "F7", "F8", "F9", "F10", "F11", "F12"
    };
    if (key >= KEY_UP && key <= KEY_F12) {
        return names[key - KEY_UP];
    }
    return "?";
}
