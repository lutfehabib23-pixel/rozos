/*
  rozOS — TinyGL-এ যা নেই, সাধারণ OpenGL 1.x প্রোগ্রামে যা প্রায়ই লাগে (ধাপ ৩৭জ)। zlib লাইসেন্স।
  GL/gl.h নিজেই এটা include করে — আলাদা করে লাগবে না। সংজ্ঞা: libGL.a (rozgl_compat.c)।

  বেশিরভাগ double/integer রূপ float রূপে পাঠানো হয়। কিছু আছে শুধু নামে (কিছু করে না), যাতে
  পুরোনো কোড কম্পাইল হয়ে চলে: glDepthFunc (গভীরতা সবসময় GL_LESS-এর মতো), glLineWidth,
  glFog*, glAlphaFunc, glScissor, glColorMask।
*/
#ifndef GL_ROZOS_H
#define GL_ROZOS_H

#define ROZOS_TINYGL 1

#ifndef GL_BGR
#define GL_BGR                0x80E0
#endif
#ifndef GL_BGRA
#define GL_BGRA               0x80E1
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE      0x812F
#endif
#ifndef GL_UNPACK_ROW_LENGTH
#define GL_UNPACK_ROW_LENGTH  0x0CF2
#endif

/* ম্যাট্রিক্স */
void glOrtho(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top, GLdouble zNear, GLdouble zFar);
void glTranslated(GLdouble x, GLdouble y, GLdouble z);
void glRotated(GLdouble angle, GLdouble x, GLdouble y, GLdouble z);
void glScaled(GLdouble x, GLdouble y, GLdouble z);
void glLoadMatrixd(const GLdouble *m);
void glMultMatrixd(const GLdouble *m);

/* বিন্দু, রং, টেক্সচার-স্থানাঙ্ক — gl.h-এর PROTO_GL… তালিকার যেগুলো TinyGL-এ ছিল না
   (glVertex2d/3d/4d, …fv/…dv, glColor3d/4d, glNormal3d, glTexCoord1…/2d/3…/4…) সেগুলোও
   এখন libGL-এ আছে; তাদের ঘোষণা gl.h-এই। নিচে শুধু gl.h-এ যা নেই: */
void glVertex2i(GLint x, GLint y);
void glVertex3i(GLint x, GLint y, GLint z);
void glColor3ub(GLubyte r, GLubyte g, GLubyte b);
void glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a);
void glColor3ubv(const GLubyte *v);
void glColor4ubv(const GLubyte *v);
void glTexCoord2i(GLint s, GLint t);
void glRecti(GLint x1, GLint y1, GLint x2, GLint y2);

/* index দিয়ে array আঁকা (GL_UNSIGNED_BYTE / SHORT / INT) */
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices);

/* টেক্সচার: glTexImage2D এখন GL_RGB, GL_RGBA, GL_BGR, GL_BGRA, GL_LUMINANCE,
   GL_LUMINANCE_ALPHA, GL_ALPHA নেয় (GL_UNSIGNED_BYTE); alpha বাদ যায় (TinyGL-এর টেক্সচার RGB)।
   pixels = NULL হলে কালো টেক্সচার — পরে glTexSubImage2D দিয়ে ভরা যায়। */
void glTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height,
                     GLenum format, GLenum type, const void *pixels);
void glPixelStorei(GLenum pname, GLint param);
void glTexParameterf(GLenum target, GLenum pname, GLfloat param);
void glTexEnvf(GLenum target, GLenum pname, GLfloat param);
void glLightModelf(GLenum pname, GLfloat param);

/* শুধু নামে (কিছু করে না) */
void glDepthFunc(GLenum func);
void glLineWidth(GLfloat width);
void glFogf(GLenum pname, GLfloat param);
void glFogi(GLenum pname, GLint param);
void glFogfv(GLenum pname, const GLfloat *params);
void glFogiv(GLenum pname, const GLint *params);
void glAlphaFunc(GLenum func, GLfloat ref);
void glScissor(GLint x, GLint y, GLsizei width, GLsizei height);
void glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a);

#endif /* GL_ROZOS_H */
