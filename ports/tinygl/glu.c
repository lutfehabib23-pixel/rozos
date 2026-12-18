/*
  rozOS — GLU-র ছোট অংশ (ধাপ ৩৭জ)। zlib লাইসেন্স। ঘোষণা: GL/glu.h।
*/
#include <GL/gl.h>
#include <GL/glu.h>
#include <math.h>

void gluPerspective(GLdouble fovy, GLdouble aspect, GLdouble zNear, GLdouble zFar)
{
    GLdouble ymax = zNear * tan(fovy * 3.14159265358979323846 / 360.0);
    GLdouble xmax = ymax * aspect;
    glFrustum(-xmax, xmax, -ymax, ymax, zNear, zFar);
}

void gluOrtho2D(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top)
{
    glOrtho(left, right, bottom, top, -1.0, 1.0);
}

static void glu_norm(GLdouble *v)
{
    GLdouble l = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 0.0) { v[0] /= l; v[1] /= l; v[2] /= l; }
}

static void glu_cross(const GLdouble *a, const GLdouble *b, GLdouble *r)
{
    r[0] = a[1] * b[2] - a[2] * b[1];
    r[1] = a[2] * b[0] - a[0] * b[2];
    r[2] = a[0] * b[1] - a[1] * b[0];
}

void gluLookAt(GLdouble ex, GLdouble ey, GLdouble ez, GLdouble cx, GLdouble cy, GLdouble cz,
               GLdouble ux, GLdouble uy, GLdouble uz)
{
    GLdouble f[3], up[3], s[3], u[3];
    GLfloat m[16];
    f[0] = cx - ex; f[1] = cy - ey; f[2] = cz - ez;
    up[0] = ux; up[1] = uy; up[2] = uz;
    glu_norm(f);
    glu_cross(f, up, s);
    glu_norm(s);
    glu_cross(s, f, u);
    m[0] = (GLfloat)s[0]; m[4] = (GLfloat)s[1]; m[8] = (GLfloat)s[2];   m[12] = 0;
    m[1] = (GLfloat)u[0]; m[5] = (GLfloat)u[1]; m[9] = (GLfloat)u[2];   m[13] = 0;
    m[2] = (GLfloat)-f[0]; m[6] = (GLfloat)-f[1]; m[10] = (GLfloat)-f[2]; m[14] = 0;
    m[3] = 0; m[7] = 0; m[11] = 0; m[15] = 1;
    glMultMatrixf(m);
    glTranslatef((GLfloat)-ex, (GLfloat)-ey, (GLfloat)-ez);
}

GLint gluBuild2DMipmaps(GLenum target, GLint internalFormat, GLsizei width, GLsizei height,
                        GLenum format, GLenum type, const void *data)
{
    glTexImage2D(target, 0, internalFormat, width, height, 0, format, type, (void *)data);
    return 0;
}

const GLubyte *gluErrorString(GLenum error)
{
    switch (error) {
    case GL_NO_ERROR: return (const GLubyte *)"no error";
    case GL_INVALID_ENUM: return (const GLubyte *)"invalid enumerant";
    case GL_INVALID_VALUE: return (const GLubyte *)"invalid value";
    case GL_INVALID_OPERATION: return (const GLubyte *)"invalid operation";
    case GL_STACK_OVERFLOW: return (const GLubyte *)"stack overflow";
    case GL_STACK_UNDERFLOW: return (const GLubyte *)"stack underflow";
    case GL_OUT_OF_MEMORY: return (const GLubyte *)"out of memory";
    default: return (const GLubyte *)"unknown error";
    }
}
