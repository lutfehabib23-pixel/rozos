/* rozOS — Mesa (OSMesa, softpipe) আর SDL/librozgfx-এর জোড়া (ধাপ ৪০ক) — libOSMesa.a-র ভেতরে
 *
 * SDL3-এর rozOS ড্রাইভার (SDL_rozosvideo.c) এগুলো weak হিসেবে খোঁজে: থাকলে OpenGL 2+/শেডার Mesa দিয়ে,
 * না থাকলে আগের মতো TinyGL (-lGL)। প্রতিটা gl… ফাংশন (glapi-র core.c) rozmesa_keep দিয়ে এই ফাইল
 * টেনে আনে — তাই প্রোগ্রাম শুধু gl… ডাকলেও (-lOSMesa) জোড়াটা লিংক হয়।
 *
 *   rozmesa_create(w, h, major, minor, core)  context + নিজের BGRA বাফার (ওপর থেকে নিচে), 24-বিট depth, 8-বিট stencil
 *   rozmesa_resize(ctx, w, h)                 নতুন মাপের বাফার
 *   rozmesa_copy(ctx, dst, stride, w, h)      glFinish, তারপর ছবি জানালার পিক্সেলে (XRGB8888; stride পিক্সেলে,
 *                                             gfx_surface-এর মতো — rozgl_copy-র মতোই)
 *   rozmesa_destroy(ctx)
 *   rozmesa_proc(name)                        SDL_GL_GetProcAddress → OSMesaGetProcAddress */
#include <stdlib.h>
#include <string.h>
#include <GL/osmesa.h>

struct rozmesa {
    OSMesaContext ctx;
    unsigned char *buf;
    int w, h;
};

typedef void (*rozmesa_glfinish_fn)(void);

static int bind_buffer(struct rozmesa *m)
{
    if (!OSMesaMakeCurrent(m->ctx, m->buf, GL_UNSIGNED_BYTE, m->w, m->h)) return -1;
    OSMesaPixelStore(OSMESA_Y_UP, 0);            /* সারি ০ = ওপরে — জানালার মতো */
    return 0;
}

void *rozmesa_create(int w, int h, int major, int minor, int core)
{
    struct rozmesa *m;
    int attr[16], n = 0;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    m = calloc(1, sizeof(*m));
    if (!m) return NULL;
    attr[n++] = OSMESA_FORMAT;        attr[n++] = OSMESA_BGRA;   /* বাইটে B G R A = XRGB8888 (little-endian) */
    attr[n++] = OSMESA_DEPTH_BITS;    attr[n++] = 24;
    attr[n++] = OSMESA_STENCIL_BITS;  attr[n++] = 8;
    attr[n++] = OSMESA_ACCUM_BITS;    attr[n++] = 0;
    if (core) { attr[n++] = OSMESA_PROFILE; attr[n++] = OSMESA_CORE_PROFILE; }
    if (major > 0) {
        attr[n++] = OSMESA_CONTEXT_MAJOR_VERSION; attr[n++] = major;
        attr[n++] = OSMESA_CONTEXT_MINOR_VERSION; attr[n++] = minor;
    }
    attr[n] = 0;
    m->ctx = OSMesaCreateContextAttribs(attr, NULL);
    m->w = w;
    m->h = h;
    m->buf = malloc((size_t)w * (size_t)h * 4);
    if (!m->ctx || !m->buf || bind_buffer(m) < 0) {
        if (m->ctx) OSMesaDestroyContext(m->ctx);
        free(m->buf);
        free(m);
        return NULL;
    }
    return m;
}

int rozmesa_resize(void *p, int w, int h)
{
    struct rozmesa *m = p;
    unsigned char *nb;
    if (!m) return -1;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w == m->w && h == m->h) return 0;
    nb = malloc((size_t)w * (size_t)h * 4);
    if (!nb) return -1;
    free(m->buf);
    m->buf = nb;
    m->w = w;
    m->h = h;
    return bind_buffer(m);
}

void rozmesa_copy(void *p, unsigned int *dst, int stride, int w, int h)
{
    struct rozmesa *m = p;
    static rozmesa_glfinish_fn fin;
    int y, cw, ch;
    if (!m || !dst) return;
    if (!fin) fin = (rozmesa_glfinish_fn)OSMesaGetProcAddress("glFinish");
    if (fin) fin();                              /* softpipe-এর আঁকা শেষ হোক */
    cw = w < m->w ? w : m->w;
    ch = h < m->h ? h : m->h;
    for (y = 0; y < ch; y++)
        memcpy(dst + (size_t)y * (size_t)stride, m->buf + (size_t)y * (size_t)m->w * 4, (size_t)cw * 4);
}

void rozmesa_destroy(void *p)
{
    struct rozmesa *m = p;
    if (!m) return;
    OSMesaDestroyContext(m->ctx);
    free(m->buf);
    free(m);
}

void *rozmesa_proc(const char *name)
{
    return (void *)OSMesaGetProcAddress(name);
}
