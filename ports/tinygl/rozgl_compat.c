/*
  rozOS — TinyGL-এর অভাব পূরণ (ধাপ ৩৭জ)। zlib লাইসেন্স। ঘোষণা: gl_rozos.h।
  TinyGL-এর src/ ফোল্ডারের ভেতরে কম্পাইল হয় (zgl.h লাগে — টেক্সচারের ভেতরের ছবি)।
  build-tinygl.sh api.c-র glTexImage2D-র নাম বদলে tgl_glTexImage2D_raw করে; আসল নামটা এখানে।
*/
#include "zgl.h"
#include "msghandling.h"
#include <stdlib.h>
#include <string.h>

void tgl_glTexImage2D_raw(GLint target, GLint level, GLint components, GLint width, GLint height,
                          GLint border, GLint format, GLint type, void *pixels);

/* ---------- ম্যাট্রিক্স ---------- */
void glOrtho(GLdouble l, GLdouble r, GLdouble b, GLdouble t, GLdouble n, GLdouble f)
{
    GLfloat m[16];
    if (r == l || t == b || f == n) return;
    memset(m, 0, sizeof m);
    m[0] = (GLfloat)(2.0 / (r - l));
    m[5] = (GLfloat)(2.0 / (t - b));
    m[10] = (GLfloat)(-2.0 / (f - n));
    m[12] = (GLfloat)(-(r + l) / (r - l));
    m[13] = (GLfloat)(-(t + b) / (t - b));
    m[14] = (GLfloat)(-(f + n) / (f - n));
    m[15] = 1.0f;
    glMultMatrixf(m);
}
void glTranslated(GLdouble x, GLdouble y, GLdouble z) { glTranslatef((GLfloat)x, (GLfloat)y, (GLfloat)z); }
void glRotated(GLdouble a, GLdouble x, GLdouble y, GLdouble z) { glRotatef((GLfloat)a, (GLfloat)x, (GLfloat)y, (GLfloat)z); }
void glScaled(GLdouble x, GLdouble y, GLdouble z) { glScalef((GLfloat)x, (GLfloat)y, (GLfloat)z); }
void glLoadMatrixd(const GLdouble *m)
{
    GLfloat f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (GLfloat)m[i];
    glLoadMatrixf(f);
}
void glMultMatrixd(const GLdouble *m)
{
    GLfloat f[16];
    int i;
    for (i = 0; i < 16; i++) f[i] = (GLfloat)m[i];
    glMultMatrixf(f);
}

/* ---------- বিন্দু, রং (gl.h-এর PROTO_GL… তালিকার বাকিগুলো সহ) ---------- */
void glVertex2i(GLint x, GLint y) { glVertex3f((GLfloat)x, (GLfloat)y, 0.0f); }
void glVertex3i(GLint x, GLint y, GLint z) { glVertex3f((GLfloat)x, (GLfloat)y, (GLfloat)z); }
void glVertex2d(GLdouble x, GLdouble y) { glVertex3f((GLfloat)x, (GLfloat)y, 0.0f); }
void glVertex3d(GLdouble x, GLdouble y, GLdouble z) { glVertex3f((GLfloat)x, (GLfloat)y, (GLfloat)z); }
void glVertex4d(GLdouble x, GLdouble y, GLdouble z, GLdouble w) { glVertex4f((GLfloat)x, (GLfloat)y, (GLfloat)z, (GLfloat)w); }
void glVertex2fv(GLfloat *v) { glVertex3f(v[0], v[1], 0.0f); }
void glVertex4fv(GLfloat *v) { glVertex4f(v[0], v[1], v[2], v[3]); }
void glVertex2dv(GLdouble *v) { glVertex3f((GLfloat)v[0], (GLfloat)v[1], 0.0f); }
void glVertex3dv(GLdouble *v) { glVertex3f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2]); }
void glVertex4dv(GLdouble *v) { glVertex4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]); }
void glColor3ub(GLubyte r, GLubyte g, GLubyte b) { glColor3f(r / 255.0f, g / 255.0f, b / 255.0f); }
void glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a) { glColor4f(r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f); }
void glColor3ubv(const GLubyte *v) { glColor3ub(v[0], v[1], v[2]); }
void glColor4ubv(const GLubyte *v) { glColor4ub(v[0], v[1], v[2], v[3]); }
void glColor3d(GLdouble r, GLdouble g, GLdouble b) { glColor3f((GLfloat)r, (GLfloat)g, (GLfloat)b); }
void glColor4d(GLdouble r, GLdouble g, GLdouble b, GLdouble a) { glColor4f((GLfloat)r, (GLfloat)g, (GLfloat)b, (GLfloat)a); }
void glColor3dv(GLdouble *v) { glColor3f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2]); }
void glColor4dv(GLdouble *v) { glColor4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]); }
void glNormal3d(GLdouble x, GLdouble y, GLdouble z) { glNormal3f((GLfloat)x, (GLfloat)y, (GLfloat)z); }
void glNormal3dv(GLdouble *v) { glNormal3f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2]); }
void glTexCoord1f(GLfloat s) { glTexCoord2f(s, 0.0f); }
void glTexCoord1d(GLdouble s) { glTexCoord2f((GLfloat)s, 0.0f); }
void glTexCoord1fv(GLfloat *v) { glTexCoord2f(v[0], 0.0f); }
void glTexCoord1dv(GLdouble *v) { glTexCoord2f((GLfloat)v[0], 0.0f); }
void glTexCoord2d(GLdouble s, GLdouble t) { glTexCoord2f((GLfloat)s, (GLfloat)t); }
void glTexCoord2dv(GLdouble *v) { glTexCoord2f((GLfloat)v[0], (GLfloat)v[1]); }
void glTexCoord2i(GLint s, GLint t) { glTexCoord2f((GLfloat)s, (GLfloat)t); }
void glTexCoord3f(GLfloat s, GLfloat t, GLfloat r) { glTexCoord4f(s, t, r, 1.0f); }
void glTexCoord3d(GLdouble s, GLdouble t, GLdouble r) { glTexCoord4f((GLfloat)s, (GLfloat)t, (GLfloat)r, 1.0f); }
void glTexCoord3fv(GLfloat *v) { glTexCoord4f(v[0], v[1], v[2], 1.0f); }
void glTexCoord3dv(GLdouble *v) { glTexCoord4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], 1.0f); }
void glTexCoord4d(GLdouble s, GLdouble t, GLdouble r, GLdouble q) { glTexCoord4f((GLfloat)s, (GLfloat)t, (GLfloat)r, (GLfloat)q); }
void glTexCoord4fv(GLfloat *v) { glTexCoord4f(v[0], v[1], v[2], v[3]); }
void glTexCoord4dv(GLdouble *v) { glTexCoord4f((GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]); }
void glRecti(GLint x1, GLint y1, GLint x2, GLint y2) { glRectf((GLfloat)x1, (GLfloat)y1, (GLfloat)x2, (GLfloat)y2); }

/* ---------- glDrawElements ---------- */
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices)
{
    GLsizei i;
    if (count <= 0 || !indices) return;
    glBegin(mode);
    for (i = 0; i < count; i++) {
        GLint k;
        if (type == GL_UNSIGNED_BYTE) k = ((const GLubyte *)indices)[i];
        else if (type == GL_UNSIGNED_SHORT) k = ((const GLushort *)indices)[i];
        else k = (GLint)((const GLuint *)indices)[i];
        glArrayElement(k);
    }
    glEnd();
}

/* ---------- টেক্সচার ---------- */
static GLint rozgl_unpack_align = 4;
static GLint rozgl_unpack_rowlen = 0;

void glPixelStorei(GLenum pname, GLint param)
{
    if (pname == GL_UNPACK_ALIGNMENT && (param == 1 || param == 2 || param == 4 || param == 8))
        rozgl_unpack_align = param;
    else if (pname == GL_UNPACK_ROW_LENGTH && param >= 0)
        rozgl_unpack_rowlen = param;
}

/* format → এক পিক্সেলে কত বাইট; অচেনা হলে 0 */
static int rozgl_fmt_bytes(GLint format)
{
    switch (format) {
    case GL_RGB: case GL_BGR: return 3;
    case GL_RGBA: case GL_BGRA: return 4;
    case GL_LUMINANCE: case GL_ALPHA: return 1;
    case GL_LUMINANCE_ALPHA: return 2;
    default: return 0;
    }
}

/* এক পিক্সেল → r,g,b */
static void rozgl_px(GLint format, const GLubyte *p, GLubyte *rgb)
{
    switch (format) {
    case GL_RGB: case GL_RGBA: rgb[0] = p[0]; rgb[1] = p[1]; rgb[2] = p[2]; break;
    case GL_BGR: case GL_BGRA: rgb[0] = p[2]; rgb[1] = p[1]; rgb[2] = p[0]; break;
    case GL_ALPHA: rgb[0] = rgb[1] = rgb[2] = 255; break;
    default: rgb[0] = rgb[1] = rgb[2] = p[0]; break;   /* LUMINANCE(_ALPHA) */
    }
}

/* উৎস ছবির এক লাইনে কত বাইট (GL_UNPACK_ALIGNMENT / ROW_LENGTH মেনে) */
static size_t rozgl_pitch(int width, int bpp)
{
    size_t w = (size_t)(rozgl_unpack_rowlen > 0 ? rozgl_unpack_rowlen : width) * (size_t)bpp;
    size_t a = (size_t)rozgl_unpack_align;
    return (w + a - 1) / a * a;
}

/* প্রতিটা টেক্সচারের আসল মাপ (TinyGL ভেতরে 256×256-এ বদলায়) — glTexSubImage2D-র জন্য */
#define ROZGL_TSIZES 1024
static struct { GLint handle, w, h; } rozgl_tsize[ROZGL_TSIZES];

void glTexImage2D(GLint target, GLint level, GLint components, GLint width, GLint height,
                  GLint border, GLint format, GLint type, void *pixels)
{
    GLContext *c = gl_get_context();
    GLubyte *rgb;
    int bpp, x, y;
    (void)components; (void)border;

    if (level != 0) return;                 /* mipmap নেই — শুধু level 0 */
    if (target != GL_TEXTURE_2D || width <= 0 || height <= 0 || !c->current_texture) return;
    rgb = (GLubyte *)malloc((size_t)width * (size_t)height * 3);
    if (!rgb) return;
    bpp = rozgl_fmt_bytes(format);
    if (!pixels || !bpp || type != GL_UNSIGNED_BYTE) {
        memset(rgb, 0, (size_t)width * (size_t)height * 3);
        if (pixels && (!bpp || type != GL_UNSIGNED_BYTE))
            tgl_warning("glTexImage2D: format 0x%X / type 0x%X not supported (texture is black)\n", format, type);
    } else {
        size_t pitch = rozgl_pitch(width, bpp);
        for (y = 0; y < height; y++) {
            const GLubyte *s = (const GLubyte *)pixels + (size_t)y * pitch;
            GLubyte *d = rgb + (size_t)y * (size_t)width * 3;
            for (x = 0; x < width; x++, s += bpp, d += 3) rozgl_px(format, s, d);
        }
    }
    tgl_glTexImage2D_raw(GL_TEXTURE_2D, 0, 3, width, height, 0, GL_RGB, GL_UNSIGNED_BYTE, rgb);
    free(rgb);
    {
        int k = (int)((GLuint)c->current_texture->handle % ROZGL_TSIZES);
        rozgl_tsize[k].handle = c->current_texture->handle;
        rozgl_tsize[k].w = width;
        rozgl_tsize[k].h = height;
    }
}

void glTexSubImage2D(GLenum target, GLint level, GLint xo, GLint yo, GLsizei w, GLsizei h,
                     GLenum format, GLenum type, const void *pixels)
{
    GLContext *c = gl_get_context();
    GLImage *im;
    int k, tw, th, bpp, u0, u1, v0, v1, u, v;
    size_t pitch;
    const int dim = TGL_FEATURE_TEXTURE_DIM;

    if (target != GL_TEXTURE_2D || level != 0 || !pixels || w <= 0 || h <= 0 || !c->current_texture) return;
    bpp = rozgl_fmt_bytes(format);
    if (!bpp || type != GL_UNSIGNED_BYTE) return;
    k = (int)((GLuint)c->current_texture->handle % ROZGL_TSIZES);
    if (rozgl_tsize[k].handle != c->current_texture->handle) return;   /* আগে glTexImage2D হয়নি */
    tw = rozgl_tsize[k].w;
    th = rozgl_tsize[k].h;
    if (xo < 0 || yo < 0 || xo + w > tw || yo + h > th) return;
    im = &c->current_texture->images[0];
    pitch = rozgl_pitch(w, bpp);
    /* 256×256-এর কোন ঘরগুলো এই অংশ থেকে আসে (TinyGL-এর nearest বদলের মতো) */
    u0 = (int)(((long)xo * dim + tw - 1) / tw);
    u1 = (int)(((long)(xo + w) * dim + tw - 1) / tw);
    v0 = (int)(((long)yo * dim + th - 1) / th);
    v1 = (int)(((long)(yo + h) * dim + th - 1) / th);
    if (u1 > dim) u1 = dim;
    if (v1 > dim) v1 = dim;
    for (v = v0; v < v1; v++) {
        int sy = (int)((long)v * th / dim) - yo;
        const GLubyte *row;
        if (sy < 0) sy = 0;
        if (sy >= h) sy = h - 1;
        row = (const GLubyte *)pixels + (size_t)sy * pitch;
        for (u = u0; u < u1; u++) {
            int sx = (int)((long)u * tw / dim) - xo;
            GLubyte rgb[3];
            if (sx < 0) sx = 0;
            if (sx >= w) sx = w - 1;
            rozgl_px(format, row + (size_t)sx * bpp, rgb);
#if TGL_FEATURE_RENDER_BITS == 32
            im->pixmap[v * dim + u] = ((GLuint)rgb[0] << 16) | ((GLuint)rgb[1] << 8) | rgb[2];
#else
            im->pixmap[v * dim + u] = (PIXEL)(((rgb[0] & 0xF8) << 8) | ((rgb[1] & 0xFC) << 3) | (rgb[2] >> 3));
#endif
        }
    }
}

void glTexParameterf(GLenum target, GLenum pname, GLfloat param) { glTexParameteri(target, pname, (GLint)param); }
void glTexEnvf(GLenum target, GLenum pname, GLfloat param) { glTexEnvi(target, pname, (GLint)param); }
void glLightModelf(GLenum pname, GLfloat param) { glLightModeli(pname, (GLint)param); }

/* ---------- শুধু নামে ---------- */
void glDepthFunc(GLenum func) { (void)func; }
void glLineWidth(GLfloat width) { (void)width; }
void glFogf(GLenum pname, GLfloat param) { (void)pname; (void)param; }
void glFogi(GLenum pname, GLint param) { (void)pname; (void)param; }
void glFogfv(GLenum pname, const GLfloat *params) { (void)pname; (void)params; }
void glFogiv(GLenum pname, const GLint *params) { (void)pname; (void)params; }
void glAlphaFunc(GLenum func, GLfloat ref) { (void)func; (void)ref; }
void glScissor(GLint x, GLint y, GLsizei width, GLsizei height) { (void)x; (void)y; (void)width; (void)height; }
void glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a) { (void)r; (void)g; (void)b; (void)a; }
