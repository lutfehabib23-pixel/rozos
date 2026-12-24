/*
  rozOS — SDL3-এর ভিডিও ড্রাইভার "rozos" (ধাপ ৩২ক)
  Copyright (C) 2026 rozOS. zlib লাইসেন্স (SDL-এর মতোই)।

  librozgfx-এর ওপর: ডেস্কটপ (rozwm) চললে একটা জানালা, না চললে পুরো পর্দা (/dev/fb0)।
  - প্রতি প্রোগ্রামে একটাই জানালা (librozgfx-এর সীমা) — দ্বিতীয়টা চাইলে ত্রুটি।
  - framebuffer = gfx_screen()-এর পিক্সেল নিজেই (XRGB8888, কপি নেই); Update = gfx_present_rect।
  - কিবোর্ড: gfx_raw_keys(1) → চাপা/ছাড়া (scancode); GFX_EV_KEY → লেখা (SDL_EVENT_TEXT_INPUT)।
  - মাউস: নড়া/বোতাম/চাকা; relative mode = rozwm-এর dx/dy (কার্সর জানালার ধারে আটকায়)।
  - জানালার [X] → SDL_EVENT_WINDOW_CLOSE_REQUESTED (৩ সেকেন্ডে না থামলে rozwm বন্ধ করে)।
  - প্রোগ্রাম মাপ বদলাতে চাইলে gfx_set_size (rozOS 0.32.3+-এর rozwm; পুরোনোতে মাপ একই থাকে)।
  - OpenGL 1.x (ধাপ ৩৭জ): TinyGL দিয়ে CPU-তে আঁকা (tinygl প্যাকেজ, লিংকে -lGL)। TinyGL-এর
    জোড়া (rozgl_*) এখানে weak — libGL ছাড়া লিংক করা SDL প্রোগ্রাম আগের মতোই চলে, শুধু
    SDL_GL_CreateContext তখন বলে "-lGL দিন"। SwapWindow = TinyGL-এর ছবি জানালায় কপি + present।
  - OpenGL 2+/GLSL শেডার (ধাপ ৪০ক): Mesa (mesa প্যাকেজ, -lOSMesa — softpipe, CPU-তে)। জোড়া rozmesa_*
    (libOSMesa.a-র rozmesa.c) একইভাবে weak; থাকলে Mesa আগে, না থাকলে TinyGL। SDL_GL_CONTEXT_MAJOR/MINOR_VERSION
    আর PROFILE_CORE Mesa-কে যায়।
  এখনো নেই: Vulkan, একাধিক জানালা, জানালা সরানো/পূর্ণপর্দা বদলানো।
*/
#include "SDL_internal.h"

#ifdef SDL_VIDEO_DRIVER_ROZOS

#include "../SDL_sysvideo.h"
#include "../SDL_pixels_c.h"
#include "../../events/SDL_events_c.h"
#include "../../events/SDL_keyboard_c.h"
#include "../../events/SDL_mouse_c.h"
#include "../../events/SDL_windowevents_c.h"

#include <rozgfx.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/fb.h>

#define ROZOSVID_DRIVER_NAME "rozos"

static SDL_Window *roz_window;      /* একমাত্র জানালা */
static void *roz_gl;                /* TinyGL বা Mesa-র context (একটাই) */
static bool roz_gl_mesa;            /* ধাপ ৪০ক: roz_gl Mesa-র (rozmesa_*), নইলে TinyGL-এর */

/* TinyGL-এর জোড়া (libGL.a-র rozgl.c) — weak: libGL লিংক না হলে NULL */
extern void *rozgl_create(int w, int h) __attribute__((weak));
extern int rozgl_resize(void *ctx, int w, int h) __attribute__((weak));
extern void rozgl_copy(void *ctx, unsigned int *dst, int stride, int w, int h) __attribute__((weak));
extern void rozgl_destroy(void *ctx) __attribute__((weak));
extern void *rozgl_proc(const char *name) __attribute__((weak));
/* ধাপ ৪০ক: Mesa-র জোড়া (libOSMesa.a-র rozmesa.c) — weak: -lOSMesa না থাকলে NULL */
extern void *rozmesa_create(int w, int h, int major, int minor, int core) __attribute__((weak));
extern int rozmesa_resize(void *ctx, int w, int h) __attribute__((weak));
extern void rozmesa_copy(void *ctx, unsigned int *dst, int stride, int w, int h) __attribute__((weak));
extern void rozmesa_destroy(void *ctx) __attribute__((weak));
extern void *rozmesa_proc(const char *name) __attribute__((weak));
#define ROZ_GL_MISSING "rozos: OpenGL needs Mesa (rozpkg install mesa, link with -lOSMesa) or TinyGL (rozpkg install tinygl, -lGL)"
static bool roz_raw;                /* কাঁচা কী-ঘটনা পাওয়া যায় */
static int roz_last_buttons;

/* ---------- কী-ম্যাপ: rozOS-এর "মূল কোড" → SDL scancode ---------- */
static SDL_Scancode roz_scancode(int k)
{
    if (k >= 'a' && k <= 'z') return (SDL_Scancode)(SDL_SCANCODE_A + (k - 'a'));
    if (k >= 'A' && k <= 'Z') return (SDL_Scancode)(SDL_SCANCODE_A + (k - 'A'));
    if (k >= '1' && k <= '9') return (SDL_Scancode)(SDL_SCANCODE_1 + (k - '1'));
    switch (k) {
    case '0': return SDL_SCANCODE_0;
    case '\n': case '\r': return SDL_SCANCODE_RETURN;
    case 27: return SDL_SCANCODE_ESCAPE;
    case '\b': case 127: return SDL_SCANCODE_BACKSPACE;
    case '\t': return SDL_SCANCODE_TAB;
    case ' ': return SDL_SCANCODE_SPACE;
    case '-': return SDL_SCANCODE_MINUS;
    case '=': return SDL_SCANCODE_EQUALS;
    case '[': return SDL_SCANCODE_LEFTBRACKET;
    case ']': return SDL_SCANCODE_RIGHTBRACKET;
    case '\\': return SDL_SCANCODE_BACKSLASH;
    case ';': return SDL_SCANCODE_SEMICOLON;
    case '\'': return SDL_SCANCODE_APOSTROPHE;
    case '`': return SDL_SCANCODE_GRAVE;
    case ',': return SDL_SCANCODE_COMMA;
    case '.': return SDL_SCANCODE_PERIOD;
    case '/': return SDL_SCANCODE_SLASH;
    case '*': return SDL_SCANCODE_KP_MULTIPLY;
    case '+': return SDL_SCANCODE_KP_PLUS;
    case GFX_KEY_UP: return SDL_SCANCODE_UP;
    case GFX_KEY_DOWN: return SDL_SCANCODE_DOWN;
    case GFX_KEY_LEFT: return SDL_SCANCODE_LEFT;
    case GFX_KEY_RIGHT: return SDL_SCANCODE_RIGHT;
    case GFX_KEY_HOME: return SDL_SCANCODE_HOME;
    case GFX_KEY_END: return SDL_SCANCODE_END;
    case GFX_KEY_PAGE_UP: return SDL_SCANCODE_PAGEUP;
    case GFX_KEY_PAGE_DOWN: return SDL_SCANCODE_PAGEDOWN;
    case GFX_KEY_INSERT: return SDL_SCANCODE_INSERT;
    case GFX_KEY_DELETE: return SDL_SCANCODE_DELETE;
    case GFX_KEY_PRINT: return SDL_SCANCODE_PRINTSCREEN;
    case GFX_KEY_LSHIFT: return SDL_SCANCODE_LSHIFT;
    case GFX_KEY_RSHIFT: return SDL_SCANCODE_RSHIFT;
    case GFX_KEY_LCTRL: return SDL_SCANCODE_LCTRL;
    case GFX_KEY_RCTRL: return SDL_SCANCODE_RCTRL;
    case GFX_KEY_LALT: return SDL_SCANCODE_LALT;
    case GFX_KEY_RALT: return SDL_SCANCODE_RALT;
    case GFX_KEY_CAPSLOCK: return SDL_SCANCODE_CAPSLOCK;
    case GFX_KEY_NUMLOCK: return SDL_SCANCODE_NUMLOCKCLEAR;
    case GFX_KEY_SCROLLLOCK: return SDL_SCANCODE_SCROLLLOCK;
    default: break;
    }
    if (k >= GFX_KEY_F1 && k <= GFX_KEY_F12) return (SDL_Scancode)(SDL_SCANCODE_F1 + (k - GFX_KEY_F1));
    return SDL_SCANCODE_UNKNOWN;
}

static Uint8 roz_button(int b)
{
    if (b & GFX_BUTTON_LEFT) return SDL_BUTTON_LEFT;
    if (b & GFX_BUTTON_RIGHT) return SDL_BUTTON_RIGHT;
    if (b & GFX_BUTTON_MIDDLE) return SDL_BUTTON_MIDDLE;
    return 0;
}

/* একটা unicode code point → UTF-8 লেখা ঘটনা */
static void roz_text(int cp)
{
    char s[5];
    if (cp < 0x80) { s[0] = (char)cp; s[1] = 0; }
    else if (cp < 0x800) { s[0] = (char)(0xC0 | (cp >> 6)); s[1] = (char)(0x80 | (cp & 0x3F)); s[2] = 0; }
    else if (cp < 0x10000) { s[0] = (char)(0xE0 | (cp >> 12)); s[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
                             s[2] = (char)(0x80 | (cp & 0x3F)); s[3] = 0; }
    else return;
    SDL_SendKeyboardText(s);
}

static void roz_handle(const gfx_event *e)
{
    SDL_Window *w = roz_window;
    Uint64 ts = 0;   /* 0 = এখনকার সময় (SDL নিজে বসায়) */

    switch (e->type) {
    case GFX_EV_KEY_DOWN:
    case GFX_EV_KEY_UP: {
        SDL_Scancode sc = roz_scancode(e->key);
        if (sc != SDL_SCANCODE_UNKNOWN)
            SDL_SendKeyboardKey(ts, SDL_DEFAULT_KEYBOARD_ID, e->key, sc, e->type == GFX_EV_KEY_DOWN);
        break;
    }
    case GFX_EV_KEY:
        /* লেখা: ছাপার অক্ষর, Ctrl/Alt ছাড়া। কাঁচা কী না থাকলে (serial ইত্যাদি) চাপা+ছাড়া বানানো */
        if (e->key >= 32 && e->key != 127 && e->key < 0x100 && !(e->mods & (GFX_MOD_CTRL | GFX_MOD_ALT)) &&
            !(e->key >= GFX_KEY_UP && e->key < GFX_KEY_COUNT))
            roz_text(e->key);
        if (!roz_raw) {
            SDL_Scancode sc = roz_scancode(e->key);
            if (sc != SDL_SCANCODE_UNKNOWN) {
                SDL_SendKeyboardKey(ts, SDL_DEFAULT_KEYBOARD_ID, e->key, sc, true);
                SDL_SendKeyboardKey(ts, SDL_DEFAULT_KEYBOARD_ID, e->key, sc, false);
            }
        }
        break;
    case GFX_EV_MOUSE_MOVE:
        if (!w) break;
        if (SDL_GetMouse()->relative_mode) {
            if (e->dx || e->dy)
                SDL_SendMouseMotion(ts, w, SDL_DEFAULT_MOUSE_ID, true, (float)e->dx, (float)e->dy);
        } else {
            SDL_SendMouseMotion(ts, w, SDL_DEFAULT_MOUSE_ID, false, (float)e->x, (float)e->y);
        }
        break;
    case GFX_EV_MOUSE_DOWN:
    case GFX_EV_MOUSE_UP: {
        Uint8 b = roz_button(e->button);
        if (!w) break;
        if (!SDL_GetMouse()->relative_mode)
            SDL_SendMouseMotion(ts, w, SDL_DEFAULT_MOUSE_ID, false, (float)e->x, (float)e->y);
        if (b) SDL_SendMouseButton(ts, w, SDL_DEFAULT_MOUSE_ID, b, e->type == GFX_EV_MOUSE_DOWN);
        roz_last_buttons = e->buttons;
        break;
    }
    case GFX_EV_MOUSE_WHEEL:
        if (w) SDL_SendMouseWheel(ts, w, SDL_DEFAULT_MOUSE_ID, 0.0f, (float)-e->wheel, SDL_MOUSEWHEEL_NORMAL);
        break;
    case GFX_EV_CLOSE:
        if (w) SDL_SendWindowEvent(w, SDL_EVENT_WINDOW_CLOSE_REQUESTED, 0, 0);
        else SDL_SendQuit();
        break;
    case GFX_EV_RESIZE:
        if (roz_gl && roz_gl_mesa && rozmesa_resize) rozmesa_resize(roz_gl, e->x, e->y);   /* ধাপ ৪০ক */
        else if (roz_gl && rozgl_resize) rozgl_resize(roz_gl, e->x, e->y);   /* OpenGL-এর ছবিও নতুন মাপে */
        if (w) SDL_SendWindowEvent(w, SDL_EVENT_WINDOW_RESIZED, e->x, e->y);
        break;
    case GFX_EV_FOCUS:
        if (!w) break;
        if (e->key) {
            SDL_SendWindowEvent(w, SDL_EVENT_WINDOW_FOCUS_GAINED, 0, 0);
            SDL_SetKeyboardFocus(w);
            SDL_SetMouseFocus(w);
        } else {
            SDL_SendWindowEvent(w, SDL_EVENT_WINDOW_FOCUS_LOST, 0, 0);
            SDL_SetKeyboardFocus(NULL);
            SDL_ResetKeyboard();
        }
        break;
    default:
        break;
    }
}

static void ROZOS_PumpEvents(SDL_VideoDevice *_this)
{
    gfx_event e;
    int n = 0;
    if (!roz_window) return;
    while (n++ < 256 && gfx_poll_event(&e, 0) > 0)
        roz_handle(&e);
}

/* ---------- framebuffer ---------- */
static bool ROZOS_CreateWindowFramebuffer(SDL_VideoDevice *_this, SDL_Window *window, SDL_PixelFormat *format,
                                          void **pixels, int *pitch)
{
    gfx_surface *s = gfx_screen();
    if (!s) return SDL_SetError("rozos: no window");
    *format = SDL_PIXELFORMAT_XRGB8888;
    *pixels = s->px;
    *pitch = s->stride * 4;
    return true;
}

static bool ROZOS_UpdateWindowFramebuffer(SDL_VideoDevice *_this, SDL_Window *window, const SDL_Rect *rects, int numrects)
{
    int i, area = 0, W = gfx_width(), H = gfx_height();
    for (i = 0; i < numrects; i++) area += rects[i].w * rects[i].h;
    if (numrects <= 0 || numrects > 16 || area > W * H / 2) {
        gfx_present();
        return true;
    }
    for (i = 0; i < numrects; i++)
        gfx_present_rect(rects[i].x, rects[i].y, rects[i].w, rects[i].h);
    return true;
}

static void ROZOS_DestroyWindowFramebuffer(SDL_VideoDevice *_this, SDL_Window *window)
{
    /* পিক্সেল librozgfx-এর — এখানে ছাড়ার কিছু নেই */
}

/* ---------- জানালা ---------- */
static bool ROZOS_CreateWindow(SDL_VideoDevice *_this, SDL_Window *window, SDL_PropertiesID props)
{
    int w, h;
    if (roz_window) return SDL_SetError("rozos: only one window per program");
    if (window->flags & (SDL_WINDOW_VULKAN | SDL_WINDOW_METAL))
        return SDL_SetError("rozos: no Vulkan/Metal (OpenGL 1.x via TinyGL, or the software renderer)");
    if (gfx_init_window(window->title ? window->title : "SDL", window->floating.w, window->floating.h) < 0)
        return SDL_SetError("rozos: can't open a window (gfx_init_window failed)");
    roz_window = window;
    roz_raw = gfx_raw_keys(1) ? true : false;
    w = gfx_width(); h = gfx_height();
    window->x = window->y = 0;
    window->w = w;
    window->h = h;
    if (window->floating.w != w || window->floating.h != h)
        SDL_SendWindowEvent(window, SDL_EVENT_WINDOW_RESIZED, w, h);
    SDL_SetMouseFocus(window);
    SDL_SetKeyboardFocus(window);
    return true;
}

static void ROZOS_SetWindowTitle(SDL_VideoDevice *_this, SDL_Window *window)
{
    if (window == roz_window) gfx_set_title(window->title ? window->title : "");
}

static void ROZOS_SetWindowSize(SDL_VideoDevice *_this, SDL_Window *window)
{
    /* rozOS 0.32.3+: rozwm-কে বলা (WM_SETSIZE) — উত্তর GFX_EV_RESIZE (আসল মাপ) PumpEvents-এ আসে।
     * পুরো-পর্দায় বা পুরোনো rozwm-এ: যা আছে তাই জানানো */
    if (window != roz_window || gfx_set_size(window->pending.w, window->pending.h) < 0)
        SDL_SendWindowEvent(window, SDL_EVENT_WINDOW_RESIZED, gfx_width(), gfx_height());
}

static bool ROZOS_SetWindowPosition(SDL_VideoDevice *_this, SDL_Window *window)
{
    SDL_SendWindowEvent(window, SDL_EVENT_WINDOW_MOVED, 0, 0);
    return true;
}

static void ROZOS_DestroyWindow(SDL_VideoDevice *_this, SDL_Window *window)
{
    if (window != roz_window) return;
    if (roz_gl && roz_gl_mesa && rozmesa_destroy) { rozmesa_destroy(roz_gl); roz_gl = NULL; }   /* ধাপ ৪০ক */
    if (roz_gl && rozgl_destroy) { rozgl_destroy(roz_gl); roz_gl = NULL; }
    gfx_quit();
    roz_window = NULL;
}

/* ---------- OpenGL (TinyGL) — ধাপ ৩৭জ ---------- */
static bool ROZOS_GL_LoadLibrary(SDL_VideoDevice *_this, const char *path)
{
    (void)path;   /* rozOS-এ dlopen নেই — TinyGL (libGL.a) বা Mesa (libOSMesa.a) প্রোগ্রামের ভেতরেই */
    if (rozmesa_create && rozmesa_proc) return true;   /* ধাপ ৪০ক */
    if (!rozgl_create || !rozgl_proc)
        return SDL_SetError(ROZ_GL_MISSING);
    return true;
}

static SDL_FunctionPointer ROZOS_GL_GetProcAddress(SDL_VideoDevice *_this, const char *proc)
{
    if (rozmesa_proc) return (SDL_FunctionPointer)rozmesa_proc(proc);   /* ধাপ ৪০ক */
    return rozgl_proc ? (SDL_FunctionPointer)rozgl_proc(proc) : NULL;
}

static void ROZOS_GL_UnloadLibrary(SDL_VideoDevice *_this)
{
}

static SDL_GLContext ROZOS_GL_CreateContext(SDL_VideoDevice *_this, SDL_Window *window)
{
    if (!rozgl_create && !rozmesa_create) {
        SDL_SetError(ROZ_GL_MISSING);
        return NULL;
    }
    if (window != roz_window) {
        SDL_SetError("rozos: no window for OpenGL");
        return NULL;
    }
    if (roz_gl) {
        SDL_SetError("rozos: only one OpenGL context per program");
        return NULL;
    }
    if (rozmesa_create) {                        /* ধাপ ৪০ক: Mesa — চাওয়া সংস্করণ আর core profile */
        roz_gl = rozmesa_create(gfx_width(), gfx_height(), _this->gl_config.major_version, _this->gl_config.minor_version,
                                (_this->gl_config.profile_mask & SDL_GL_CONTEXT_PROFILE_CORE) != 0);
        if (!roz_gl) {
            SDL_SetError("rozos: Mesa could not make an OpenGL %d.%d context", _this->gl_config.major_version,
                         _this->gl_config.minor_version);
            return NULL;
        }
        roz_gl_mesa = true;
        return (SDL_GLContext)roz_gl;
    }
    roz_gl_mesa = false;
    roz_gl = rozgl_create(gfx_width(), gfx_height());
    if (!roz_gl) {
        SDL_SetError("rozos: TinyGL could not start (out of memory?)");
        return NULL;
    }
    return (SDL_GLContext)roz_gl;
}

static bool ROZOS_GL_MakeCurrent(SDL_VideoDevice *_this, SDL_Window *window, SDL_GLContext context)
{
    if (context && (void *)context != roz_gl) return SDL_SetError("rozos: unknown OpenGL context");
    return true;   /* একটাই context — সবসময় চালু */
}

static bool ROZOS_GL_SetSwapInterval(SDL_VideoDevice *_this, int interval)
{
    return true;   /* vsync নেই — প্রতিটা Swap সাথে সাথে দেখায় */
}

static bool ROZOS_GL_GetSwapInterval(SDL_VideoDevice *_this, int *interval)
{
    *interval = 0;
    return true;
}

static bool ROZOS_GL_SwapWindow(SDL_VideoDevice *_this, SDL_Window *window)
{
    gfx_surface *s;
    int W, H;
    if (!roz_gl || window != roz_window) return SDL_SetError("rozos: no OpenGL context");
    s = gfx_screen();
    if (!s) return SDL_SetError("rozos: no window");
    W = gfx_width();
    H = gfx_height();
    if (roz_gl_mesa) rozmesa_copy(roz_gl, (unsigned int *)s->px, s->stride, W, H);   /* ধাপ ৪০ক */
    else rozgl_copy(roz_gl, (unsigned int *)s->px, s->stride, W, H);
    gfx_present();
    return true;
}

static bool ROZOS_GL_DestroyContext(SDL_VideoDevice *_this, SDL_GLContext context)
{
    if (context && (void *)context == roz_gl) {
        if (roz_gl_mesa) { if (rozmesa_destroy) rozmesa_destroy(roz_gl); }   /* ধাপ ৪০ক */
        else if (rozgl_destroy) rozgl_destroy(roz_gl);
        roz_gl = NULL;
    }
    return true;
}

static bool ROZOS_SetRelativeMouseMode(bool enabled)
{
    return true;   /* rozwm dx/dy দেয়; কার্সর লুকানো/আটকানো এখনো নয় */
}

/* ---------- ডিসপ্লে ---------- */
static bool ROZOS_VideoInit(SDL_VideoDevice *_this)
{
    SDL_DisplayMode mode;
    struct rozos_fb_info fi;
    int fd = open("/dev/fb0", O_RDONLY);

    SDL_zero(mode);
    mode.format = SDL_PIXELFORMAT_XRGB8888;
    mode.w = 1024;
    mode.h = 768;
    if (fd >= 0) {
        SDL_zero(fi);
        if (ioctl(fd, FBIO_ROZ_GETINFO, &fi) == 0 && fi.width && fi.height) {
            mode.w = (int)fi.width;
            mode.h = (int)fi.height;
        }
        close(fd);
    }
    if (SDL_AddBasicVideoDisplay(&mode) == 0) return false;
    SDL_AddKeyboard(SDL_DEFAULT_KEYBOARD_ID, "rozOS keyboard");
    SDL_AddMouse(SDL_DEFAULT_MOUSE_ID, "rozOS mouse");
    SDL_GetMouse()->SetRelativeMouseMode = ROZOS_SetRelativeMouseMode;
    return true;
}

static void ROZOS_VideoQuit(SDL_VideoDevice *_this)
{
    if (roz_window) { gfx_quit(); roz_window = NULL; }
}

static void ROZOS_DeleteDevice(SDL_VideoDevice *device)
{
    SDL_free(device);
}

static SDL_VideoDevice *ROZOS_CreateDevice(void)
{
    SDL_VideoDevice *device = (SDL_VideoDevice *)SDL_calloc(1, sizeof(SDL_VideoDevice));
    if (!device) return NULL;
    device->VideoInit = ROZOS_VideoInit;
    device->VideoQuit = ROZOS_VideoQuit;
    device->PumpEvents = ROZOS_PumpEvents;
    device->CreateSDLWindow = ROZOS_CreateWindow;
    device->SetWindowTitle = ROZOS_SetWindowTitle;
    device->SetWindowSize = ROZOS_SetWindowSize;
    device->SetWindowPosition = ROZOS_SetWindowPosition;
    device->DestroyWindow = ROZOS_DestroyWindow;
    device->CreateWindowFramebuffer = ROZOS_CreateWindowFramebuffer;
    device->UpdateWindowFramebuffer = ROZOS_UpdateWindowFramebuffer;
    device->DestroyWindowFramebuffer = ROZOS_DestroyWindowFramebuffer;
    device->GL_LoadLibrary = ROZOS_GL_LoadLibrary;
    device->GL_GetProcAddress = ROZOS_GL_GetProcAddress;
    device->GL_UnloadLibrary = ROZOS_GL_UnloadLibrary;
    device->GL_CreateContext = ROZOS_GL_CreateContext;
    device->GL_MakeCurrent = ROZOS_GL_MakeCurrent;
    device->GL_SetSwapInterval = ROZOS_GL_SetSwapInterval;
    device->GL_GetSwapInterval = ROZOS_GL_GetSwapInterval;
    device->GL_SwapWindow = ROZOS_GL_SwapWindow;
    device->GL_DestroyContext = ROZOS_GL_DestroyContext;
    device->free = ROZOS_DeleteDevice;
    return device;
}

VideoBootStrap ROZOS_bootstrap = {
    ROZOSVID_DRIVER_NAME, "rozOS video (librozgfx window / framebuffer)",
    ROZOS_CreateDevice,
    NULL,   /* ShowMessageBox নেই — SDL stderr-এ লেখে */
    false
};

#endif /* SDL_VIDEO_DRIVER_ROZOS */
