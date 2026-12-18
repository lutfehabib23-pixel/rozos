/*
  rozOS — TinyGL ↔ জানালা (ধাপ ৩৭জ)। zlib লাইসেন্স। API: rozgl.h।

  build-tinygl.sh এটা TinyGL-এর init.c-র সাথে একই অবজেক্টে কম্পাইল করে (rozgl_init.c:
  #include "init.c" + #include "rozgl.c")। প্রতিটা gl… ফাংশন init.c-র gl_ctx ছোঁয়, তাই কোনো
  প্রোগ্রাম একটাও gl… ডাকলে এই অংশও লিংক হয় — SDL-এর ড্রাইভার তখন context বানাতে পারে
  (ড্রাইভারে এগুলো weak; libGL ছাড়া SDL প্রোগ্রাম আগের মতোই চলে)।
*/
#include "rozgl.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct rozgl_proc_entry { const char *name; void *fn; };
extern const struct rozgl_proc_entry rozgl_procs[];   /* rozgl_procs.c (বিল্ডে তৈরি) */

static ZBuffer *rozgl_zb;
static int rozgl_live;

static int rozgl_up4(int v) { return (v + 3) & ~3; }

static void rozgl_clear_pbuf(void)
{
    if (rozgl_zb && rozgl_zb->pbuf)
        memset(rozgl_zb->pbuf, 0, (size_t)rozgl_zb->ysize * (size_t)rozgl_zb->linesize);
}

/* glViewport ছবির মেমরির চেয়ে বড় হলে মেমরি বাড়ানো (বাইরে লেখা কখনো নয়) */
static GLint rozgl_viewport_cb(GLint *xs, GLint *ys)
{
    int w, h;
    if (!rozgl_live || !rozgl_zb) return 0;
    if (*xs <= rozgl_zb->xsize && *ys <= rozgl_zb->ysize) return 0;
    w = *xs > rozgl_zb->xsize ? *xs : rozgl_zb->xsize;
    h = *ys > rozgl_zb->ysize ? *ys : rozgl_zb->ysize;
    ZB_resize(rozgl_zb, NULL, rozgl_up4(w), h);
    rozgl_clear_pbuf();
    return 0;
}

void *rozgl_create(int w, int h)
{
    if (rozgl_live) return NULL;              /* TinyGL: একবারে একটাই context */
    if (w < 4) w = 4;
    if (h < 1) h = 1;
    rozgl_zb = ZB_open(rozgl_up4(w), h, ZB_MODE_RGBA, NULL);
    if (!rozgl_zb) return NULL;
    rozgl_clear_pbuf();
    glInit(rozgl_zb);
    gl_ctx.gl_resize_viewport = rozgl_viewport_cb;
    rozgl_live = 1;
    glViewport(0, 0, w, h);                   /* OpenGL-এর মতো: শুরুতে viewport = জানালা */
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    return rozgl_zb;
}

int rozgl_resize(void *ctx, int w, int h)
{
    if (!rozgl_live || ctx != (void *)rozgl_zb) return -1;
    if (w < 4) w = 4;
    if (h < 1) h = 1;
    if (rozgl_zb->xsize == rozgl_up4(w) && rozgl_zb->ysize == h) return 0;
    ZB_resize(rozgl_zb, NULL, rozgl_up4(w), h);
    rozgl_clear_pbuf();
    return 0;
}

void rozgl_copy(void *ctx, unsigned int *dst, int stride, int w, int h)
{
    int y, cw, ch;
    if (!rozgl_live || ctx != (void *)rozgl_zb || !dst || w <= 0 || h <= 0) return;
    cw = w < rozgl_zb->xsize ? w : rozgl_zb->xsize;
    ch = h < rozgl_zb->ysize ? h : rozgl_zb->ysize;
    for (y = 0; y < ch; y++) {
        const PIXEL *s = (const PIXEL *)((const char *)rozgl_zb->pbuf + (size_t)y * (size_t)rozgl_zb->linesize);
        unsigned int *d = dst + (size_t)y * (size_t)stride;
#if TGL_FEATURE_RENDER_BITS == 32
        memcpy(d, s, (size_t)cw * 4);
#else
        int x;
        for (x = 0; x < cw; x++) {
            unsigned p = s[x];
            d[x] = ((p & 0xF800) << 8) | ((p & 0x07E0) << 5) | ((p & 0x001F) << 3);
        }
#endif
        if (cw < w) memset(d + cw, 0, (size_t)(w - cw) * 4);
    }
    for (; y < h; y++) memset(dst + (size_t)y * (size_t)stride, 0, (size_t)w * 4);
}

void rozgl_destroy(void *ctx)
{
    if (!rozgl_live || ctx != (void *)rozgl_zb) return;
    glClose();
    ZB_close(rozgl_zb);
    rozgl_zb = NULL;
    rozgl_live = 0;
}

void *rozgl_proc(const char *name)
{
    int i;
    if (!name) return NULL;
    for (i = 0; rozgl_procs[i].name; i++)
        if (strcmp(rozgl_procs[i].name, name) == 0) return rozgl_procs[i].fn;
    return NULL;
}

/* TinyGL-এর সতর্কবার্তা: একই বার্তা প্রতি ফ্রেমে না ছেপে প্রতিটা বড়জোর ৩ বার;
   ROZGL_QUIET=1 হলে একদম চুপ। (build-tinygl.sh মূলটার নাম বদলে tgl_warning_orig করে) */
void tgl_warning(const char *format, ...)
{
    static const char *seen[32];
    static int count[32], hidden_said;
    static int quiet = -1;
    va_list ap;
    int i;

    if (quiet < 0) quiet = getenv("ROZGL_QUIET") != NULL;
    if (quiet) return;
    for (i = 0; i < 32 && seen[i] && seen[i] != format; i++) {}
    if (i < 32) {
        if (!seen[i]) seen[i] = format;
        if (++count[i] > 3) {
            if (!hidden_said) { hidden_said = 1; fprintf(stderr, "TinyGL: further repeated warnings hidden (ROZGL_QUIET=1 hides all)\n"); }
            return;
        }
    }
    fprintf(stderr, "TinyGL: ");
    va_start(ap, format);
    vfprintf(stderr, format, ap);
    va_end(ap);
}
