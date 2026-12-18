/*
  rozOS — TinyGL-এর সাথে জোড়া (ধাপ ৩৭জ)। zlib লাইসেন্স।

  TinyGL ছবি আঁকে নিজের মেমরিতে (ZBuffer)। এই ছোট API সেটা জানালায় নিয়ে যায়:
    - SDL3/SDL2-এর rozOS ভিডিও ড্রাইভার এগুলো ডাকে (SDL_GL_CreateContext, SDL_GL_SwapWindow)
    - SDL ছাড়া, সরাসরি librozgfx দিয়েও চলে:
          gfx_init_window("x", 640, 480);
          void *gl = rozgl_create(gfx_width(), gfx_height());
          ... glClear / glBegin ...
          gfx_surface *s = gfx_screen();
          rozgl_copy(gl, s->px, s->stride, gfx_width(), gfx_height());
          gfx_present();
  একবারে একটাই context (TinyGL-এর সীমা)।
*/
#ifndef ROZGL_H
#define ROZGL_H

#ifdef __cplusplus
extern "C" {
#endif

/* নতুন context (w×h পিক্সেল); ভুল হলে NULL। দ্বিতীয়টা চাইলেও NULL। */
void *rozgl_create(int w, int h);
/* জানালার মাপ বদলালে — ছবির মেমরি নতুন মাপে (আঁকা ছবি মুছে যায়)। 0 = ঠিক আছে */
int rozgl_resize(void *ctx, int w, int h);
/* আঁকা ছবি dst-এ (XRGB8888, stride = এক লাইনে কত পিক্সেল), w×h অংশ */
void rozgl_copy(void *ctx, unsigned int *dst, int stride, int w, int h);
/* context বন্ধ */
void rozgl_destroy(void *ctx);
/* নাম দিয়ে gl…/glu… ফাংশনের ঠিকানা (SDL_GL_GetProcAddress); না থাকলে NULL */
void *rozgl_proc(const char *name);

#ifdef __cplusplus
}
#endif

#endif /* ROZGL_H */
