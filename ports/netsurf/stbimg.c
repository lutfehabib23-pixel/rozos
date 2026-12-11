/*
 * rozOS — NetSurf-এর JPEG আর PNG ছবি, librozgfx-এর stb_image দিয়ে (ধাপ ৩৩ক;
 * libjpeg/libpng-এর বদলে)। পুরো ছবি একবারে খোলে; image_cache দরকার হলে আবার খোলে।
 */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include <rozgfx.h>

#include "utils/utils.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "netsurf/bitmap.h"
#include "content/llcache.h"
#include "content/content.h"
#include "content/content_protected.h"
#include "content/content_factory.h"
#include "desktop/gui_internal.h"
#include "desktop/bitmap.h"

#include "image/image_cache.h"
#include "image/stbimg.h"

static nserror stbimg_create(const content_handler *handler, lwc_string *imime_type,
                             const struct http_parameter *params, llcache_handle *llcache,
                             const char *fallback_charset, bool quirks, struct content **c)
{
    struct content *img = calloc(1, sizeof(struct content));
    nserror error;
    if (img == NULL) return NSERROR_NOMEM;
    error = content__init(img, handler, imime_type, params, llcache, fallback_charset, quirks);
    if (error != NSERROR_OK) { free(img); return error; }
    *c = img;
    return NSERROR_OK;
}

/* gfx_surface (0xAARRGGBB = বাইটে B,G,R,A) → NetSurf bitmap */
static struct bitmap *to_bitmap(gfx_surface *s)
{
    struct bitmap *bitmap;
    uint8_t *pixels;
    size_t rowstride;
    bool opaque = true;
    int y, x;
    for (y = 0; y < s->h && opaque; y++)
        for (x = 0; x < s->w; x++)
            if (GFX_A(s->px[(size_t)y * s->stride + x]) != 255) { opaque = false; break; }
    bitmap = guit->bitmap->create(s->w, s->h, opaque ? BITMAP_OPAQUE : BITMAP_NONE);
    if (bitmap == NULL) return NULL;
    pixels = guit->bitmap->get_buffer(bitmap);
    if (pixels == NULL) { guit->bitmap->destroy(bitmap); return NULL; }
    rowstride = guit->bitmap->get_rowstride(bitmap);
    for (y = 0; y < s->h; y++)
        memcpy(pixels + rowstride * (size_t)y, s->px + (size_t)y * s->stride, (size_t)s->w * 4);
    bitmap_format_to_client(bitmap, &(bitmap_fmt_t) { .layout = BITMAP_LAYOUT_B8G8R8A8, .pma = false });
    guit->bitmap->set_opaque(bitmap, opaque);
    guit->bitmap->modified(bitmap);
    return bitmap;
}

static struct bitmap *stbimg_cache_convert(struct content *c)
{
    const uint8_t *data;
    size_t size;
    gfx_surface *s;
    struct bitmap *b;
    data = content__get_source_data(c, &size);
    if (data == NULL || size < 8) return NULL;
    s = gfx_load_image_stb(data, (long)size);
    if (s == NULL) return NULL;
    b = to_bitmap(s);
    gfx_surface_free(s);
    return b;
}

static bool stbimg_convert(struct content *c)
{
    const uint8_t *data;
    size_t size;
    gfx_surface *s;
    struct bitmap *b;
    union content_msg_data msg_data;
    char *title;

    data = content__get_source_data(c, &size);
    s = (data && size >= 8) ? gfx_load_image_stb(data, (long)size) : NULL;
    if (s == NULL) {
        msg_data.errordata.errorcode = NSERROR_UNKNOWN;
        msg_data.errordata.errormsg = "picture could not be decoded";
        content_broadcast(c, CONTENT_MSG_ERROR, &msg_data);
        return false;
    }
    c->width = s->w;
    c->height = s->h;
    c->size = (size_t)c->width * c->height * 4;
    b = to_bitmap(s);
    gfx_surface_free(s);
    image_cache_add(c, b, stbimg_cache_convert);

    title = messages_get_buff("PNGTitle", nsurl_access_leaf(llcache_handle_get_url(c->llcache)),
                              c->width, c->height);
    if (title != NULL) { content__set_title(c, title); free(title); }
    content_set_ready(c);
    content_set_done(c);
    content_set_status(c, "");
    return true;
}

static nserror stbimg_clone(const struct content *old, struct content **newc)
{
    struct content *n = calloc(1, sizeof(struct content));
    nserror error;
    if (n == NULL) return NSERROR_NOMEM;
    error = content__clone(old, n);
    if (error != NSERROR_OK) { content_destroy(n); return error; }
    if ((old->status == CONTENT_STATUS_READY) || (old->status == CONTENT_STATUS_DONE)) {
        if (stbimg_convert(n) == false) { content_destroy(n); return NSERROR_CLONE_FAILED; }
    }
    *newc = n;
    return NSERROR_OK;
}

static const content_handler stbimg_content_handler = {
    .create = stbimg_create,
    .data_complete = stbimg_convert,
    .destroy = image_cache_destroy,
    .redraw = image_cache_redraw,
    .clone = stbimg_clone,
    .get_internal = image_cache_get_internal,
    .type = image_cache_content_type,
    .is_opaque = image_cache_is_opaque,
    .no_share = false,
};

static const char *stbimg_types[] = {
    "image/jpeg", "image/jpg", "image/pjpeg",
    "image/png", "image/x-png"
};

CONTENT_FACTORY_REGISTER_TYPES(stbimg, stbimg_types, stbimg_content_handler);
