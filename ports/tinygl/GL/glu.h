/*
  rozOS — GLU-র ছোট অংশ, TinyGL-এর জন্য (ধাপ ৩৭জ)। zlib লাইসেন্স। সংজ্ঞা: libGL.a (glu.c)।
  পুরোনো OpenGL কোডে সবচেয়ে বেশি যা লাগে: ক্যামেরা আর প্রজেকশন, mipmap বানানো।
*/
#ifndef ROZOS_GLU_H
#define ROZOS_GLU_H

#include <GL/gl.h>

#ifdef __cplusplus
extern "C" {
#endif

void gluPerspective(GLdouble fovy, GLdouble aspect, GLdouble zNear, GLdouble zFar);
void gluOrtho2D(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top);
void gluLookAt(GLdouble eyeX, GLdouble eyeY, GLdouble eyeZ,
               GLdouble centerX, GLdouble centerY, GLdouble centerZ,
               GLdouble upX, GLdouble upY, GLdouble upZ);
/* TinyGL-এ mipmap নেই: শুধু level 0 বসায়, 0 ফেরায় */
GLint gluBuild2DMipmaps(GLenum target, GLint internalFormat, GLsizei width, GLsizei height,
                        GLenum format, GLenum type, const void *data);
const GLubyte *gluErrorString(GLenum error);

#ifdef __cplusplus
}
#endif

#endif /* ROZOS_GLU_H */
