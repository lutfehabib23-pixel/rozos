/* rozOS — librozgfx: JPEG, PNG, GIF, TGA পড়া (ধাপ ১৪), stb_image দিয়ে
 * gfx_load_image() নিজের BMP/PPM পাঠক আগে চেষ্টা করে; না পারলে এখানে আসে।
 * ধাপ ৪২থ: WebP (স্থির: lossy, lossless, alpha; আর চলমান) — libwebp দিয়ে (ROZOS_HAVE_WEBP)। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include "rozgfx.h"

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_NO_SIMD              /* SSE intrinsics লাগে না (TCC-বিল্ড প্রোগ্রামের সাথেও চলুক) */
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_PSD
#define STBI_NO_PIC
#define STBI_NO_PNM               /* PPM নিজের পাঠক পড়ে */
#define STBI_NO_THREAD_LOCALS
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_GIF
#define STBI_ONLY_TGA
#define STBI_ONLY_BMP
#include "stb_image.h"
#ifdef ROZOS_HAVE_WEBP
#include <webp/decode.h>
#include <webp/demux.h>
#endif

static const char *webp_err;                     /* ধাপ ৪২থ: শেষ ভুলটা WebP-র হলে তার লেখা (gfx_image_error) */

/* ধাপ ৪২থ: "RIFF" .... "WEBP" দিয়ে শুরু */
int gfx_is_webp(const unsigned char *data, long size)
{
    return size >= 12 && !memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WEBP", 4);
}

/* RGBA বাইট (পরপর সারি) → surface */
static gfx_surface *from_rgba(const unsigned char *px, int w, int h)
{
    gfx_surface *s = gfx_surface_new(w, h);
    int x, y;
    if (!s) return NULL;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            const unsigned char *p = px + ((size_t)y * w + x) * 4;
            s->px[(size_t)y * s->stride + x] = GFX_RGBA(p[0], p[1], p[2], p[3]);
        }
    return s;
}

#define WEBP_MAX_PIXELS (64L * 1024 * 1024)       /* একটা ছবি ২৫৬ MB-র বেশি নয় (ভাঙা/ফাঁদের ফাইল) */

gfx_surface *gfx_load_image_webp(const unsigned char *data, long size)
{
#ifdef ROZOS_HAVE_WEBP
    WebPBitstreamFeatures ft;
    gfx_surface *s;
    uint8_t *px;
    int w = 0, h = 0;
    webp_err = "not a WebP picture";
    if (!gfx_is_webp(data, size) || size > 0x7FFFFFFF) return NULL;
    if (WebPGetFeatures(data, (size_t)size, &ft) != VP8_STATUS_OK) { webp_err = "broken WebP picture"; return NULL; }
    if (ft.width <= 0 || ft.height <= 0 || (long)ft.width * ft.height > WEBP_MAX_PIXELS) { webp_err = "WebP picture too big"; return NULL; }
    if (ft.has_animation) {                      /* চলমান: প্রথম ফ্রেম (সব ফ্রেম: gfx_load_webp_anim) */
        gfx_surface **fr;
        int *dl, n = gfx_load_webp_anim_mem(data, size, &fr, &dl), i;
        if (n < 1) return NULL;
        s = fr[0];
        for (i = 1; i < n; i++) gfx_surface_free(fr[i]);
        free(fr);
        free(dl);
        webp_err = NULL;
        return s;
    }
    px = WebPDecodeRGBA(data, (size_t)size, &w, &h);
    if (!px) { webp_err = "broken WebP picture"; return NULL; }
    s = from_rgba(px, w, h);
    WebPFree(px);
    webp_err = s ? NULL : "out of memory";
    return s;
#else
    (void)data; (void)size;
    webp_err = "this rozOS was built without libwebp";
    return NULL;
#endif
}

/* চলমান WebP: প্রতিটা ফ্রেম পুরো ছবি হিসেবে (আগেরটার ওপর মেশানো) আর তার দেরি (ms); স্থির WebP = ১ ফ্রেম।
 * ফেরত ফ্রেম-সংখ্যা, ব্যর্থ 0। মুক্তি: gfx_free_gif_anim */
int gfx_load_webp_anim_mem(const unsigned char *data, long size, gfx_surface ***frames_out, int **delays_out)
{
#ifdef ROZOS_HAVE_WEBP
    WebPAnimDecoderOptions o;
    WebPAnimDecoder *d;
    WebPAnimInfo info;
    WebPData wd;
    gfx_surface **fr = NULL;
    int *dl = NULL, n = 0, prev = 0, cap;
    *frames_out = NULL;
    *delays_out = NULL;
    webp_err = "not a WebP picture";
    if (!gfx_is_webp(data, size) || size > 0x7FFFFFFF) return 0;
    if (!WebPAnimDecoderOptionsInit(&o)) return 0;
    o.color_mode = MODE_RGBA;
    o.use_threads = 0;
    wd.bytes = data;
    wd.size = (size_t)size;
    d = WebPAnimDecoderNew(&wd, &o);
    if (!d) { webp_err = "broken WebP picture"; return 0; }
    if (!WebPAnimDecoderGetInfo(d, &info) || !info.canvas_width || !info.canvas_height || !info.frame_count ||
        (long)info.canvas_width * info.canvas_height > WEBP_MAX_PIXELS) {
        webp_err = "broken or too big WebP picture";
        WebPAnimDecoderDelete(d);
        return 0;
    }
    cap = (int)info.frame_count;
    if ((long)info.canvas_width * info.canvas_height * cap > 4 * WEBP_MAX_PIXELS) cap = (int)(4 * WEBP_MAX_PIXELS / ((long)info.canvas_width * info.canvas_height));
    if (cap < 1) cap = 1;
    fr = (gfx_surface **)calloc((size_t)cap, sizeof(*fr));
    dl = (int *)malloc((size_t)cap * sizeof(int));
    if (!fr || !dl) { free(fr); free(dl); WebPAnimDecoderDelete(d); webp_err = "out of memory"; return 0; }
    while (n < cap && WebPAnimDecoderHasMoreFrames(d)) {
        uint8_t *px;
        int ts;
        if (!WebPAnimDecoderGetNext(d, &px, &ts)) break;
        if (!(fr[n] = from_rgba(px, (int)info.canvas_width, (int)info.canvas_height))) break;
        dl[n] = ts - prev > 0 ? ts - prev : 100;       /* ০ দেরি = ১০০ ms (GIF-এর মতো) */
        prev = ts;
        n++;
    }
    WebPAnimDecoderDelete(d);
    if (n < 1) { free(fr); free(dl); webp_err = "broken WebP picture"; return 0; }
    webp_err = NULL;
    *frames_out = fr;
    *delays_out = dl;
    return n;
#else
    (void)data; (void)size;
    *frames_out = NULL;
    *delays_out = NULL;
    webp_err = "this rozOS was built without libwebp";
    return 0;
#endif
}

int gfx_load_webp_anim(const char *path, gfx_surface ***frames_out, int **delays_out)
{
    FILE *f = fopen(path, "rb");
    long size;
    unsigned char *data;
    int n;
    *frames_out = NULL;
    *delays_out = NULL;
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > 0x7FFFFFFF || !(data = (unsigned char *)malloc((size_t)size))) { fclose(f); return 0; }
    if (fread(data, 1, (size_t)size, f) != (size_t)size) { fclose(f); free(data); return 0; }
    fclose(f);
    n = gfx_load_webp_anim_mem(data, size, frames_out, delays_out);
    free(data);
    return n;
}

gfx_surface *gfx_load_image_stb(const unsigned char *data, long size)
{
    int w, h, n, i;
    unsigned char *px;
    gfx_surface *s;
    if (size <= 0 || size > 0x7FFFFFFF) return NULL;
    if (gfx_is_webp(data, size)) return gfx_load_image_webp(data, size);   /* ধাপ ৪২থ */
    webp_err = NULL;
    px = stbi_load_from_memory(data, (int)size, &w, &h, &n, 4);
    if (!px) return NULL;
    s = gfx_surface_new(w, h);
    if (s) {
        for (i = 0; i < w * h; i++) {
            const unsigned char *p = px + i * 4;
            s->px[i] = GFX_RGBA(p[0], p[1], p[2], p[3]);
        }
    }
    stbi_image_free(px);
    return s;
}

/* অ্যানিমেটেড GIF: সব ফ্রেম (পুরো ছবি, আগের ফ্রেমের ওপর মেশানো অবস্থায়) আর প্রতিটার দেরি (ms)।
 * ফেরত: ফ্রেম-সংখ্যা (≥1), ব্যর্থ হলে 0 (gfx_image_error)। মুক্তি: gfx_free_gif_anim। */
int gfx_load_gif_anim(const char *path, gfx_surface ***frames_out, int **delays_out)
{
    FILE *f;
    long size;
    unsigned char *data, *px;
    int *delays = NULL, w = 0, h = 0, n = 0, comp, i, k;
    gfx_surface **fr;
    *frames_out = NULL;
    *delays_out = NULL;
    f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > 0x7FFFFFFF) { fclose(f); return 0; }
    webp_err = NULL;
    data = (unsigned char *)malloc((size_t)size);
    if (!data) { fclose(f); return 0; }
    if (fread(data, 1, (size_t)size, f) != (size_t)size) { fclose(f); free(data); return 0; }
    fclose(f);
    px = stbi_load_gif_from_memory(data, (int)size, &delays, &w, &h, &n, &comp, 4);
    free(data);
    if (!px || n < 1) { if (px) stbi_image_free(px); if (delays) stbi_image_free(delays); return 0; }
    fr = (gfx_surface **)calloc((size_t)n, sizeof(*fr));
    *delays_out = (int *)malloc((size_t)n * sizeof(int));
    if (!fr || !*delays_out) {
        free(fr); free(*delays_out); *delays_out = NULL;
        stbi_image_free(px); if (delays) stbi_image_free(delays);
        return 0;
    }
    for (k = 0; k < n; k++) {
        const unsigned char *src = px + (size_t)k * w * h * 4;
        fr[k] = gfx_surface_new(w, h);
        if (!fr[k]) { n = k; break; }
        for (i = 0; i < w * h; i++) fr[k]->px[i] = GFX_RGBA(src[i * 4], src[i * 4 + 1], src[i * 4 + 2], src[i * 4 + 3]);
        (*delays_out)[k] = delays && delays[k] > 0 ? delays[k] : 100;   /* ০ দেরি = ১০০ ms (ব্রাউজারের মতো) */
    }
    stbi_image_free(px);
    if (delays) stbi_image_free(delays);
    if (n < 1) { free(fr); free(*delays_out); *delays_out = NULL; return 0; }
    *frames_out = fr;
    return n;
}

void gfx_free_gif_anim(gfx_surface **frames, int *delays, int n)
{
    int i;
    if (frames) {
        for (i = 0; i < n; i++) if (frames[i]) gfx_surface_free(frames[i]);
        free(frames);
    }
    free(delays);
}

const char *gfx_image_error(void)
{
    if (webp_err) return webp_err;               /* ধাপ ৪২থ */
    return stbi_failure_reason();
}
