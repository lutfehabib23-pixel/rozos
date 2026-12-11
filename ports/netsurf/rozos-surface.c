/*
 * rozOS — libnsfb-এর "rozos" surface (ধাপ ৩৩ক): NetSurf-এর framebuffer frontend rozwm-এর
 * জানালায় আঁকে। librozgfx-এর back buffer (0xAARRGGBB = XRGB8888) সরাসরি nsfb-এর পিক্সেল;
 * update → gfx_present_rect। ঘটনা: gfx_poll_event → nsfb ঘটনা (এক ঘটনা থেকে কয়েকটা হতে পারে
 * — ছোট সারিতে রাখা)। ছাপা যায় এমন অক্ষর (ASCII আর UTF-8) keycode-এ 0x40000000 | ucs4 হয়ে
 * যায় — fbtk_keycode_to_ucs4 (patch) সেটা সরাসরি নেয়, তাই Shift/কিবোর্ড-বিন্যাস মেলাতে হয় না।
 * মাউস-তীর rozwm নিজে আঁকে, তাই এখানে কোনো cursor আঁকা নয়।
 */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "libnsfb.h"
#include "libnsfb_plot.h"
#include "libnsfb_event.h"
#include "nsfb.h"
#include "surface.h"
#include "plot.h"

#include <rozgfx.h>

#define ROZ_UCS4 0x40000000

static nsfb_event_t q[16];
static int qh, qn;
static unsigned utf_cp;
static int utf_left;

static void push(enum nsfb_event_type_e t, int code)
{
    if (qn >= 16) return;
    q[(qh + qn) % 16].type = t;
    q[(qh + qn) % 16].value.keycode = code;
    qn++;
}

static void push_key(int code) { push(NSFB_EVENT_KEY_DOWN, code); push(NSFB_EVENT_KEY_UP, code); }

static void attach(nsfb_t *nsfb)
{
    gfx_surface *s = gfx_screen();
    nsfb->width = s->w;
    nsfb->height = s->h;
    nsfb->ptr = (uint8_t *)s->px;
    nsfb->linelen = s->stride * 4;
}

static int roz_defaults(nsfb_t *nsfb)
{
    nsfb->width = 1024;
    nsfb->height = 720;
    nsfb->format = NSFB_FMT_XRGB8888;
    select_plotters(nsfb);
    return 0;
}

static int roz_initialise(nsfb_t *nsfb)
{
    if (nsfb->bpp != 32) return -1;
    if (gfx_init_window("NetSurf", nsfb->width, nsfb->height) != 0) return -1;
    nsfb->format = NSFB_FMT_XRGB8888;
    select_plotters(nsfb);
    attach(nsfb);
    return 0;
}

static int roz_finalise(nsfb_t *nsfb)
{
    (void)nsfb;
    gfx_quit();
    return 0;
}

static int roz_set_geometry(nsfb_t *nsfb, int width, int height, enum nsfb_format_e format)
{
    (void)format;
    nsfb->format = NSFB_FMT_XRGB8888;
    select_plotters(nsfb);
    if (nsfb->ptr == NULL) {                        /* এখনো জানালা নেই — শুধু মাপ মনে রাখা */
        if (width > 0) nsfb->width = width;
        if (height > 0) nsfb->height = height;
        return 0;
    }
    attach(nsfb);                                   /* জানালার নতুন মাপ (RESIZE-এর পরে) */
    return 0;
}

static void key_char(int c)
{
    if (c >= 0x80 && c < 0x100) {                   /* UTF-8 বাইট জোড়া লাগানো */
        if ((c & 0xC0) == 0x80) {
            if (utf_left > 0) {
                utf_cp = (utf_cp << 6) | (unsigned)(c & 0x3F);
                if (--utf_left == 0) push_key(ROZ_UCS4 | (int)utf_cp);
            }
            return;
        }
        if ((c & 0xE0) == 0xC0) { utf_cp = (unsigned)(c & 0x1F); utf_left = 1; }
        else if ((c & 0xF0) == 0xE0) { utf_cp = (unsigned)(c & 0x0F); utf_left = 2; }
        else if ((c & 0xF8) == 0xF0) { utf_cp = (unsigned)(c & 0x07); utf_left = 3; }
        return;
    }
    utf_left = 0;
    switch (c) {
    case '\b': push_key(NSFB_KEY_BACKSPACE); return;
    case '\t': push_key(NSFB_KEY_TAB); return;
    case '\n': case '\r': push_key(NSFB_KEY_RETURN); return;
    case 27: push_key(NSFB_KEY_ESCAPE); return;
    case 127: push_key(NSFB_KEY_DELETE); return;
    }
    if (c >= 1 && c <= 26) {                         /* Ctrl+অক্ষর */
        push(NSFB_EVENT_KEY_DOWN, NSFB_KEY_LCTRL);
        push_key(NSFB_KEY_a + c - 1);
        push(NSFB_EVENT_KEY_UP, NSFB_KEY_LCTRL);
        return;
    }
    if (c >= 32 && c < 127) { push_key(ROZ_UCS4 | c); return; }
    if (c >= GFX_KEY_F1 && c <= GFX_KEY_F12) { push_key(NSFB_KEY_F1 + (c - GFX_KEY_F1)); return; }
    switch (c) {
    case GFX_KEY_UP: push_key(NSFB_KEY_UP); break;
    case GFX_KEY_DOWN: push_key(NSFB_KEY_DOWN); break;
    case GFX_KEY_LEFT: push_key(NSFB_KEY_LEFT); break;
    case GFX_KEY_RIGHT: push_key(NSFB_KEY_RIGHT); break;
    case GFX_KEY_HOME: push_key(NSFB_KEY_HOME); break;
    case GFX_KEY_END: push_key(NSFB_KEY_END); break;
    case GFX_KEY_PAGE_UP: push_key(NSFB_KEY_PAGEUP); break;
    case GFX_KEY_PAGE_DOWN: push_key(NSFB_KEY_PAGEDOWN); break;
    case GFX_KEY_INSERT: push_key(NSFB_KEY_INSERT); break;
    case GFX_KEY_DELETE: push_key(NSFB_KEY_DELETE); break;
    default: break;
    }
}

static int button_code(int b)
{
    return b == GFX_BUTTON_RIGHT ? NSFB_KEY_MOUSE_3 : b == GFX_BUTTON_MIDDLE ? NSFB_KEY_MOUSE_2 : NSFB_KEY_MOUSE_1;
}

static void translate(nsfb_t *nsfb, const gfx_event *ev)
{
    switch (ev->type) {
    case GFX_EV_KEY:
        if ((ev->mods & GFX_MOD_ALT) && (ev->key == GFX_KEY_LEFT || ev->key == GFX_KEY_RIGHT)) {
            push_key(ev->key == GFX_KEY_LEFT ? NSFB_KEY_F13 : NSFB_KEY_F14);   /* পেছনে / সামনে (gui.c patch) */
            break;
        }
        if ((ev->mods & GFX_MOD_CTRL) && ev->key >= 32 && ev->key < 127) {   /* Ctrl+- Ctrl+= Ctrl+0 ... */
            int k = ev->key >= 'A' && ev->key <= 'Z' ? ev->key + 32 : ev->key == '+' ? '=' : ev->key;
            push(NSFB_EVENT_KEY_DOWN, NSFB_KEY_LCTRL);
            push_key(k);
            push(NSFB_EVENT_KEY_UP, NSFB_KEY_LCTRL);
            break;
        }
        key_char(ev->key);
        break;
    case GFX_EV_MOUSE_MOVE:
        if (qn < 16) {
            nsfb_event_t *e = &q[(qh + qn++) % 16];
            e->type = NSFB_EVENT_MOVE_ABSOLUTE;
            e->value.vector.x = ev->x;
            e->value.vector.y = ev->y;
            e->value.vector.z = 0;
        }
        break;
    case GFX_EV_MOUSE_DOWN:
    case GFX_EV_MOUSE_UP:
        if (qn < 16) {                               /* আগে সঠিক জায়গায় তীর */
            nsfb_event_t *e = &q[(qh + qn++) % 16];
            e->type = NSFB_EVENT_MOVE_ABSOLUTE;
            e->value.vector.x = ev->x;
            e->value.vector.y = ev->y;
            e->value.vector.z = 0;
        }
        push(ev->type == GFX_EV_MOUSE_DOWN ? NSFB_EVENT_KEY_DOWN : NSFB_EVENT_KEY_UP, button_code(ev->button));
        break;
    case GFX_EV_MOUSE_WHEEL: {
        int code = ev->wheel < 0 ? NSFB_KEY_MOUSE_4 : NSFB_KEY_MOUSE_5;
        int n = ev->wheel < 0 ? -ev->wheel : ev->wheel, i;
        for (i = 0; i < n && i < 4; i++) push_key(code);
        break;
    }
    case GFX_EV_RESIZE:
        if (qn < 16) {
            nsfb_event_t *e = &q[(qh + qn++) % 16];
            attach(nsfb);
            e->type = NSFB_EVENT_RESIZE;
            e->value.resize.w = ev->x;
            e->value.resize.h = ev->y;
        }
        break;
    case GFX_EV_CLOSE:
        if (qn < 16) {
            nsfb_event_t *e = &q[(qh + qn++) % 16];
            e->type = NSFB_EVENT_CONTROL;
            e->value.controlcode = NSFB_CONTROL_QUIT;
        }
        break;
    default:
        break;
    }
}

static bool roz_input(nsfb_t *nsfb, nsfb_event_t *event, int timeout)
{
    gfx_event ev;
    long end = timeout > 0 ? gfx_ticks_ms() + timeout : 0;
    while (qn == 0) {
        int wait = timeout < 0 ? -1 : timeout == 0 ? 0 : (int)(end - gfx_ticks_ms());
        if (timeout > 0 && wait < 0) wait = 0;
        if (!gfx_poll_event(&ev, wait)) {
            event->type = NSFB_EVENT_CONTROL;
            event->value.controlcode = NSFB_CONTROL_TIMEOUT;
            return timeout != 0;
        }
        translate(nsfb, &ev);
        if (qn == 0 && timeout > 0 && gfx_ticks_ms() >= end) {
            event->type = NSFB_EVENT_CONTROL;
            event->value.controlcode = NSFB_CONTROL_TIMEOUT;
            return true;
        }
        if (qn == 0 && timeout == 0) return false;
    }
    *event = q[qh];
    qh = (qh + 1) % 16;
    qn--;
    return true;
}

static int roz_claim(nsfb_t *nsfb, nsfb_bbox_t *box)
{
    (void)nsfb; (void)box;
    return 0;
}

static int roz_cursor(nsfb_t *nsfb, struct nsfb_cursor_s *cursor)
{
    (void)nsfb; (void)cursor;
    return true;                                     /* তীর rozwm আঁকে */
}

static int roz_update(nsfb_t *nsfb, nsfb_bbox_t *box)
{
    int x0 = box->x0 < 0 ? 0 : box->x0, y0 = box->y0 < 0 ? 0 : box->y0;
    int x1 = box->x1 > nsfb->width ? nsfb->width : box->x1;
    int y1 = box->y1 > nsfb->height ? nsfb->height : box->y1;
    if (x1 > x0 && y1 > y0) gfx_present_rect(x0, y0, x1 - x0, y1 - y0);
    return 0;
}

const nsfb_surface_rtns_t rozos_rtns = {
    .defaults = roz_defaults,
    .initialise = roz_initialise,
    .finalise = roz_finalise,
    .input = roz_input,
    .claim = roz_claim,
    .update = roz_update,
    .cursor = roz_cursor,
    .geometry = roz_set_geometry,
};

NSFB_SURFACE_DEF(rozos, NSFB_SURFACE_LINUX, &rozos_rtns)
