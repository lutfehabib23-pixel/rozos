/* rozOS — glshader: OpenGL 3.3 core আর GLSL শেডারের উদাহরণ (mesa প্যাকেজ, ধাপ ৪০ক)
 *
 *   gcc glshader.c -I/usr/include/mesa -lSDL3 -lOSMesa -lstdc++ -lrozgfx -lm -o glshader
 *   (বা: gcc glshader.c $(pkg-config --cflags osmesa) -lSDL3 $(pkg-config --libs osmesa) -lrozgfx -o glshader)
 *
 * ঘুরন্ত রঙিন ত্রিভুজ (vertex shader-এ ঘোরানো, fragment shader-এ রঙ মেশানো) আর পেছনে শেডারে আঁকা ঢেউ।
 * কী: Space = থামা/চলা, Esc = বের হওয়া। শিরোনামে FPS।
 *   glshader --test N   N ফ্রেম এঁকে মাঝের পিক্সেল আর GL-এর তথ্য ছেপে বের হয় (systest/পরীক্ষার জন্য) */
#define GL_GLEXT_PROTOTYPES 1
#include <SDL3/SDL.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static const char *vs_src =
    "#version 330 core\n"
    "layout(location = 0) in vec2 pos;\n"
    "layout(location = 1) in vec3 col;\n"
    "uniform float angle;\n"
    "uniform float aspect;\n"
    "out vec3 vcol;\n"
    "void main() {\n"
    "    float c = cos(angle), s = sin(angle);\n"
    "    vec2 p = vec2(c * pos.x - s * pos.y, s * pos.x + c * pos.y);\n"
    "    gl_Position = vec4(p.x / aspect, p.y, 0.0, 1.0);\n"
    "    vcol = col;\n"
    "}\n";

static const char *fs_src =
    "#version 330 core\n"
    "in vec3 vcol;\n"
    "out vec4 frag;\n"
    "void main() { frag = vec4(vcol, 1.0); }\n";

/* পেছনের ঢেউ: পুরো পর্দার ত্রিভুজ, রঙ fragment shader-এ হিসাব */
static const char *bg_vs_src =
    "#version 330 core\n"
    "out vec2 uv;\n"
    "void main() {\n"
    "    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n"
    "    uv = p;\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char *bg_fs_src =
    "#version 330 core\n"
    "in vec2 uv;\n"
    "uniform float t;\n"
    "out vec4 frag;\n"
    "void main() {\n"
    "    float v = sin(uv.x * 10.0 + t) + sin(uv.y * 8.0 - t * 1.3) + sin((uv.x + uv.y) * 6.0 + t * 0.7);\n"
    "    frag = vec4(0.10 + 0.05 * v, 0.12 + 0.04 * v, 0.20 + 0.06 * v, 1.0);\n"
    "}\n";

static GLuint compile(GLenum type, const char *src)
{
    GLuint s = glCreateShader(type);
    GLint ok = 0;
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "glshader: shader error:\n%s\n", log);
        exit(1);
    }
    return s;
}

static GLuint program(const char *vs, const char *fs)
{
    GLuint p = glCreateProgram();
    GLint ok = 0;
    glAttachShader(p, compile(GL_VERTEX_SHADER, vs));
    glAttachShader(p, compile(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(p);
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(p, sizeof(log), NULL, log);
        fprintf(stderr, "glshader: link error:\n%s\n", log);
        exit(1);
    }
    return p;
}

int main(int argc, char **argv)
{
    static const float tri[] = {
        /* x      y       r     g     b */
         0.0f,  0.75f,  1.0f, 0.2f, 0.2f,
        -0.65f, -0.4f,  0.2f, 1.0f, 0.3f,
         0.65f, -0.4f,  0.2f, 0.4f, 1.0f,
    };
    SDL_Window *win;
    SDL_GLContext gl;
    GLuint prog, bg, vao, bgvao, vbo;
    GLint u_angle, u_aspect, u_t;
    int w = 640, h = 480, running = 1, paused = 0, frames = 0, test = 0;
    float angle = 0.0f, t = 0.0f;
    Uint64 last = SDL_GetTicks(), fps_at = last;

    if (argc > 2 && !strcmp(argv[1], "--test")) test = atoi(argv[2]);
    if (!SDL_Init(SDL_INIT_VIDEO)) { fprintf(stderr, "glshader: %s\n", SDL_GetError()); return 1; }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    win = SDL_CreateWindow("glshader - OpenGL 3.3 + GLSL (Mesa)", w, h, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (!win) { fprintf(stderr, "glshader: %s\n", SDL_GetError()); return 1; }
    gl = SDL_GL_CreateContext(win);
    if (!gl) { fprintf(stderr, "glshader: %s\n", SDL_GetError()); return 1; }
    printf("GL_VERSION  %s\nGL_RENDERER %s\nGLSL        %s\n", (const char *)glGetString(GL_VERSION),
           (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_SHADING_LANGUAGE_VERSION));

    prog = program(vs_src, fs_src);
    bg = program(bg_vs_src, bg_fs_src);
    u_angle = glGetUniformLocation(prog, "angle");
    u_aspect = glGetUniformLocation(prog, "aspect");
    u_t = glGetUniformLocation(bg, "t");
    glGenVertexArrays(1, &vao);
    glGenVertexArrays(1, &bgvao);
    glGenBuffers(1, &vbo);
    glBindVertexArray(vao);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(tri), tri, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)0);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), (void *)(2 * sizeof(float)));
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);

    while (running) {
        SDL_Event e;
        Uint64 now;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) running = 0;
            else if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE) running = 0;
            else if (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_SPACE) paused = !paused;
        }
        SDL_GetWindowSizeInPixels(win, &w, &h);
        now = SDL_GetTicks();
        if (!paused) { angle += (now - last) * 0.0015f; t += (now - last) * 0.002f; }
        last = now;

        glViewport(0, 0, w, h);
        glClear(GL_COLOR_BUFFER_BIT);
        glUseProgram(bg);
        glUniform1f(u_t, t);
        glBindVertexArray(bgvao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glUseProgram(prog);
        glUniform1f(u_angle, angle);
        glUniform1f(u_aspect, h ? (float)w / (float)h : 1.0f);
        glBindVertexArray(vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        frames++;
        if (test && frames >= test) {
            unsigned char px[4] = { 0, 0, 0, 0 };
            glReadPixels(w / 2, h / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
            printf("frames %d, centre pixel %u %u %u, error 0x%x\n", frames, px[0], px[1], px[2], glGetError());
            running = 0;
        }
        SDL_GL_SwapWindow(win);
        if (now - fps_at >= 1000) {
            char title[96];
            snprintf(title, sizeof(title), "glshader - %d FPS (Mesa softpipe)", frames);
            SDL_SetWindowTitle(win, title);
            frames = test ? frames : 0;
            fps_at = now;
        }
    }
    SDL_GL_DestroyContext(gl);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
