/*
  glgears — rozOS-এ SDL + OpenGL (TinyGL)-এর পরীক্ষা (ধাপ ৩৭জ)। zlib লাইসেন্স।
  তিনটা ঘুরন্ত গিয়ার (পুরোনো "gears" ডেমোর ধারণা, কোড নতুন করে লেখা)।

    SDL3:  gcc glgears.c -lSDL3 -lGL -lrozgfx -lm -o glgears
    SDL2:  gcc -DUSE_SDL2 glgears.c -I/usr/include/SDL2 -lSDL2 -lGL -lrozgfx -lm -o glgears2

  চাবি: তীর = ঘোরানো, Space = থামা/চলা, z/Z = কাছে/দূরে, Esc = বন্ধ।
  শিরোনামে FPS দেখায়; "--frames N" দিলে N ফ্রেম এঁকে বন্ধ হয় আর FPS stdout-এ লেখে।
*/
#ifdef USE_SDL2
#include <SDL.h>
#include <SDL_opengl.h>
#define EV_QUIT SDL_QUIT
#define EV_KEYDOWN SDL_KEYDOWN
#define EV_RESIZED(e) ((e).type == SDL_WINDOWEVENT && (e).window.event == SDL_WINDOWEVENT_SIZE_CHANGED)
#define EV_KEY(e) ((e).key.keysym.sym)
#define EV_CLOSE(e) ((e).type == SDL_WINDOWEVENT && (e).window.event == SDL_WINDOWEVENT_CLOSE)
#else
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#define EV_QUIT SDL_EVENT_QUIT
#define EV_KEYDOWN SDL_EVENT_KEY_DOWN
#define EV_RESIZED(e) ((e).type == SDL_EVENT_WINDOW_RESIZED || (e).type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
#define EV_KEY(e) ((e).key.key)
#define EV_CLOSE(e) ((e).type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static GLuint gear1, gear2, gear3;
static GLfloat view_rotx = 20.0f, view_roty = 30.0f, view_rotz = 0.0f, angle = 0.0f, dist = 40.0f;

/* একটা গিয়ার: ভেতরের ব্যাসার্ধ, বাইরের, পুরুত্ব, দাঁতের সংখ্যা, দাঁতের গভীরতা */
static void gear(GLfloat inner, GLfloat outer, GLfloat width, int teeth, GLfloat depth)
{
    int i;
    GLfloat r0 = inner, r1 = outer - depth / 2.0f, r2 = outer + depth / 2.0f;
    GLfloat da = 2.0f * (GLfloat)M_PI / teeth / 4.0f;
    GLfloat a, u, v, len;

    glShadeModel(GL_FLAT);
    glNormal3f(0.0f, 0.0f, 1.0f);

    /* সামনের মুখ */
    glBegin(GL_QUAD_STRIP);
    for (i = 0; i <= teeth; i++) {
        a = i * 2.0f * (GLfloat)M_PI / teeth;
        glVertex3f(r0 * cosf(a), r0 * sinf(a), width * 0.5f);
        glVertex3f(r1 * cosf(a), r1 * sinf(a), width * 0.5f);
        if (i < teeth) {
            glVertex3f(r0 * cosf(a), r0 * sinf(a), width * 0.5f);
            glVertex3f(r1 * cosf(a + 3 * da), r1 * sinf(a + 3 * da), width * 0.5f);
        }
    }
    glEnd();

    /* সামনের দাঁত */
    glBegin(GL_QUADS);
    for (i = 0; i < teeth; i++) {
        a = i * 2.0f * (GLfloat)M_PI / teeth;
        glVertex3f(r1 * cosf(a), r1 * sinf(a), width * 0.5f);
        glVertex3f(r2 * cosf(a + da), r2 * sinf(a + da), width * 0.5f);
        glVertex3f(r2 * cosf(a + 2 * da), r2 * sinf(a + 2 * da), width * 0.5f);
        glVertex3f(r1 * cosf(a + 3 * da), r1 * sinf(a + 3 * da), width * 0.5f);
    }
    glEnd();

    glNormal3f(0.0f, 0.0f, -1.0f);

    /* পেছনের মুখ */
    glBegin(GL_QUAD_STRIP);
    for (i = 0; i <= teeth; i++) {
        a = i * 2.0f * (GLfloat)M_PI / teeth;
        glVertex3f(r1 * cosf(a), r1 * sinf(a), -width * 0.5f);
        glVertex3f(r0 * cosf(a), r0 * sinf(a), -width * 0.5f);
        if (i < teeth) {
            glVertex3f(r1 * cosf(a + 3 * da), r1 * sinf(a + 3 * da), -width * 0.5f);
            glVertex3f(r0 * cosf(a), r0 * sinf(a), -width * 0.5f);
        }
    }
    glEnd();

    /* পেছনের দাঁত */
    glBegin(GL_QUADS);
    for (i = 0; i < teeth; i++) {
        a = i * 2.0f * (GLfloat)M_PI / teeth;
        glVertex3f(r1 * cosf(a + 3 * da), r1 * sinf(a + 3 * da), -width * 0.5f);
        glVertex3f(r2 * cosf(a + 2 * da), r2 * sinf(a + 2 * da), -width * 0.5f);
        glVertex3f(r2 * cosf(a + da), r2 * sinf(a + da), -width * 0.5f);
        glVertex3f(r1 * cosf(a), r1 * sinf(a), -width * 0.5f);
    }
    glEnd();

    /* দাঁতের বাইরের দেয়াল */
    glBegin(GL_QUAD_STRIP);
    for (i = 0; i < teeth; i++) {
        a = i * 2.0f * (GLfloat)M_PI / teeth;
        glVertex3f(r1 * cosf(a), r1 * sinf(a), width * 0.5f);
        glVertex3f(r1 * cosf(a), r1 * sinf(a), -width * 0.5f);
        u = r2 * cosf(a + da) - r1 * cosf(a);
        v = r2 * sinf(a + da) - r1 * sinf(a);
        len = sqrtf(u * u + v * v);
        u /= len; v /= len;
        glNormal3f(v, -u, 0.0f);
        glVertex3f(r2 * cosf(a + da), r2 * sinf(a + da), width * 0.5f);
        glVertex3f(r2 * cosf(a + da), r2 * sinf(a + da), -width * 0.5f);
        glNormal3f(cosf(a), sinf(a), 0.0f);
        glVertex3f(r2 * cosf(a + 2 * da), r2 * sinf(a + 2 * da), width * 0.5f);
        glVertex3f(r2 * cosf(a + 2 * da), r2 * sinf(a + 2 * da), -width * 0.5f);
        u = r1 * cosf(a + 3 * da) - r2 * cosf(a + 2 * da);
        v = r1 * sinf(a + 3 * da) - r2 * sinf(a + 2 * da);
        glNormal3f(v, -u, 0.0f);
        glVertex3f(r1 * cosf(a + 3 * da), r1 * sinf(a + 3 * da), width * 0.5f);
        glVertex3f(r1 * cosf(a + 3 * da), r1 * sinf(a + 3 * da), -width * 0.5f);
        glNormal3f(cosf(a), sinf(a), 0.0f);
    }
    glVertex3f(r1, 0.0f, width * 0.5f);
    glVertex3f(r1, 0.0f, -width * 0.5f);
    glEnd();

    glShadeModel(GL_SMOOTH);

    /* ভেতরের গোল দেয়াল */
    glBegin(GL_QUAD_STRIP);
    for (i = 0; i <= teeth; i++) {
        a = i * 2.0f * (GLfloat)M_PI / teeth;
        glNormal3f(-cosf(a), -sinf(a), 0.0f);
        glVertex3f(r0 * cosf(a), r0 * sinf(a), -width * 0.5f);
        glVertex3f(r0 * cosf(a), r0 * sinf(a), width * 0.5f);
    }
    glEnd();
}

static void reshape(int w, int h)
{
    GLfloat r = (GLfloat)h / (GLfloat)(w > 0 ? w : 1);
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1.0, 1.0, -r, r, 5.0, 60.0);
    glMatrixMode(GL_MODELVIEW);
}

static void init_scene(void)
{
    static GLfloat pos[4] = { 5.0f, 5.0f, 10.0f, 0.0f };
    static GLfloat red[4] = { 0.8f, 0.1f, 0.0f, 1.0f };
    static GLfloat green[4] = { 0.0f, 0.8f, 0.2f, 1.0f };
    static GLfloat blue[4] = { 0.2f, 0.2f, 1.0f, 1.0f };

    glLightfv(GL_LIGHT0, GL_POSITION, pos);
    glEnable(GL_CULL_FACE);
    glEnable(GL_LIGHTING);
    glEnable(GL_LIGHT0);
    glEnable(GL_DEPTH_TEST);

    gear1 = glGenLists(1);
    glNewList(gear1, GL_COMPILE);
    glMaterialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, red);
    gear(1.0f, 4.0f, 1.0f, 20, 0.7f);
    glEndList();

    gear2 = glGenLists(1);
    glNewList(gear2, GL_COMPILE);
    glMaterialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, green);
    gear(0.5f, 2.0f, 2.0f, 10, 0.7f);
    glEndList();

    gear3 = glGenLists(1);
    glNewList(gear3, GL_COMPILE);
    glMaterialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, blue);
    gear(1.3f, 2.0f, 0.5f, 10, 0.7f);
    glEndList();

    glEnable(GL_NORMALIZE);
    glClearColor(0.08f, 0.09f, 0.12f, 1.0f);
}

static void draw(void)
{
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glPushMatrix();
    glLoadIdentity();
    glTranslatef(0.0f, 0.0f, -dist);
    glRotatef(view_rotx, 1.0f, 0.0f, 0.0f);
    glRotatef(view_roty, 0.0f, 1.0f, 0.0f);
    glRotatef(view_rotz, 0.0f, 0.0f, 1.0f);

    glPushMatrix();
    glTranslatef(-3.0f, -2.0f, 0.0f);
    glRotatef(angle, 0.0f, 0.0f, 1.0f);
    glCallList(gear1);
    glPopMatrix();

    glPushMatrix();
    glTranslatef(3.1f, -2.0f, 0.0f);
    glRotatef(-2.0f * angle - 9.0f, 0.0f, 0.0f, 1.0f);
    glCallList(gear2);
    glPopMatrix();

    glPushMatrix();
    glTranslatef(-3.1f, 4.2f, 0.0f);
    glRotatef(-2.0f * angle - 25.0f, 0.0f, 0.0f, 1.0f);
    glCallList(gear3);
    glPopMatrix();

    glPopMatrix();
}

int main(int argc, char **argv)
{
    SDL_Window *win;
    SDL_GLContext ctx;
    int running = 1, paused = 0, w = 640, h = 480, i, max_frames = 0, frames = 0, total = 0;
    Uint64 t0, tlast, tstart;
    char title[96];

    for (i = 1; i < argc; i++)
        if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) max_frames = atoi(argv[++i]);

#ifdef USE_SDL2
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
#else
    if (!SDL_Init(SDL_INIT_VIDEO)) {
#endif
        fprintf(stderr, "glgears: SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
#ifdef USE_SDL2
    win = SDL_CreateWindow("glgears (SDL2 + OpenGL)", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h,
                           SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
#else
    win = SDL_CreateWindow("glgears (SDL3 + OpenGL)", w, h, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
#endif
    if (!win) {
        fprintf(stderr, "glgears: SDL_CreateWindow: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    ctx = SDL_GL_CreateContext(win);
    if (!ctx) {
        fprintf(stderr, "glgears: SDL_GL_CreateContext: %s\n", SDL_GetError());
        SDL_DestroyWindow(win);
        SDL_Quit();
        return 1;
    }
    printf("GL_RENDERER = %s\nGL_VERSION  = %s\nGL_VENDOR   = %s\n",
           (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION),
           (const char *)glGetString(GL_VENDOR));
    fflush(stdout);

#ifdef USE_SDL2
    SDL_GL_GetDrawableSize(win, &w, &h);
#else
    SDL_GetWindowSizeInPixels(win, &w, &h);
#endif
    init_scene();
    reshape(w, h);

    t0 = tstart = SDL_GetTicks();
    tlast = t0;
    while (running) {
        SDL_Event e;
        Uint64 now;
        while (SDL_PollEvent(&e)) {
            if (e.type == EV_QUIT || EV_CLOSE(e)) running = 0;
            else if (EV_RESIZED(e)) {
#ifdef USE_SDL2
                SDL_GL_GetDrawableSize(win, &w, &h);
#else
                SDL_GetWindowSizeInPixels(win, &w, &h);
#endif
                reshape(w, h);
            } else if (e.type == EV_KEYDOWN) {
                switch (EV_KEY(e)) {
                case SDLK_ESCAPE: running = 0; break;
                case SDLK_UP: view_rotx += 5.0f; break;
                case SDLK_DOWN: view_rotx -= 5.0f; break;
                case SDLK_LEFT: view_roty += 5.0f; break;
                case SDLK_RIGHT: view_roty -= 5.0f; break;
                case SDLK_SPACE: paused = !paused; break;
#ifdef USE_SDL2
                case SDLK_z: dist += (e.key.keysym.mod & KMOD_SHIFT) ? 2.0f : -2.0f; break;
#else
                case SDLK_Z: dist += (e.key.mod & SDL_KMOD_SHIFT) ? 2.0f : -2.0f; break;
#endif
                default: break;
                }
                if (dist < 15.0f) dist = 15.0f;
                if (dist > 58.0f) dist = 58.0f;
            }
        }
        now = SDL_GetTicks();
        if (!paused) angle += (GLfloat)(now - tlast) * 0.07f;   /* সেকেন্ডে ৭০ ডিগ্রি, FPS যাই হোক */
        tlast = now;
        draw();
        SDL_GL_SwapWindow(win);
        frames++;
        total++;
        if (now - t0 >= 2000) {
            snprintf(title, sizeof title, "glgears - %.1f FPS (TinyGL)", frames * 1000.0 / (double)(now - t0));
            SDL_SetWindowTitle(win, title);
            t0 = now;
            frames = 0;
        }
        if (max_frames && total >= max_frames) {
            Uint64 ms = SDL_GetTicks() - tstart;
            printf("%d frames in %.2f s = %.1f FPS\n", total, ms / 1000.0, ms ? total * 1000.0 / (double)ms : 0.0);
            running = 0;
        }
    }
#ifdef USE_SDL2
    SDL_GL_DeleteContext(ctx);
#else
    SDL_GL_DestroyContext(ctx);
#endif
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
