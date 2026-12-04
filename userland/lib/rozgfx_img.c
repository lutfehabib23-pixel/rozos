/* rozOS — librozgfx: JPEG, PNG, GIF, TGA পড়া (ধাপ ১৪), stb_image দিয়ে
 * gfx_load_image() নিজের BMP/PPM পাঠক আগে চেষ্টা করে; না পারলে এখানে আসে। */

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

gfx_surface *gfx_load_image_stb(const unsigned char *data, long size)
{
    int w, h, n, i;
    unsigned char *px;
    gfx_surface *s;
    if (size <= 0 || size > 0x7FFFFFFF) return NULL;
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
    return stbi_failure_reason();
}
