/*
  wingame — SDL3 + OpenGL + কিছু win32: একই কোড Windows আর rozOS-এ চলে (ধাপ ৩৭ঞ)। zlib লাইসেন্স।
  পড়ন্ত বাক্সে ক্লিক করো; একটা মাটিতে পড়লে খেলা শেষ। সেরা স্কোর highscore.dat-এ (CreateFile)।

    rozOS:    gcc wingame.c -lSDL3 -lGL -lrozwin32 -lrozgfx -lm -o wingame
    Windows:  gcc wingame.c -lSDL3 -lopengl32 -o wingame.exe    (SDL3.dll পাশে লাগে)
    দুটো একসাথে (SDK): rozos-build wingame.c
  OpenGL শুধু 1.x (rozOS-এ TinyGL): glBegin/glEnd, glOrtho, রং — শেডার নয়।
*/
#include <windows.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480
#define MAXBOX 16

struct box { float x, y, size, speed, r, g, b; int alive; };
static struct box boxes[MAXBOX];

static DWORD load_best(void)
{
    DWORD best = 0, got = 0;
    HANDLE f = CreateFileA("highscore.dat", GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    if (!ReadFile(f, &best, sizeof best, &got, NULL) || got != sizeof best) best = 0;
    CloseHandle(f);
    return best;
}

static void save_best(DWORD best)
{
    DWORD put;
    HANDLE f = CreateFileA("highscore.dat", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    WriteFile(f, &best, sizeof best, &put, NULL);
    CloseHandle(f);
}

static void spawn(struct box *b, DWORD score)
{
    b->size = 30.0f + (float)(rand() % 30);
    b->x = (float)(rand() % (int)(W - b->size));
    b->y = -b->size;
    b->speed = 60.0f + (float)(rand() % 60) + (float)score * 4.0f;
    b->r = 0.3f + (rand() % 70) / 100.0f;
    b->g = 0.3f + (rand() % 70) / 100.0f;
    b->b = 0.3f + (rand() % 70) / 100.0f;
    b->alive = 1;
}

static void rect(float x, float y, float w, float h)
{
    glBegin(GL_QUADS);
    glVertex2f(x, y);
    glVertex2f(x + w, y);
    glVertex2f(x + w, y + h);
    glVertex2f(x, y + h);
    glEnd();
}

int main(int argc, char **argv)
{
    SDL_Window *win;
    SDL_GLContext gl;
    DWORD score = 0, best = load_best();
    ULONGLONG last;
    int running = 1, over = 0, nbox = 3, i, frames = 0, max_frames = 0;
    char title[128];

    if (argc > 2 && !strcmp(argv[1], "--frames")) max_frames = atoi(argv[2]);
    srand(GetTickCount());
    if (!SDL_Init(SDL_INIT_VIDEO)) { MessageBoxA(NULL, SDL_GetError(), "wingame", MB_OK | MB_ICONERROR); return 1; }
    win = SDL_CreateWindow("wingame", W, H, SDL_WINDOW_OPENGL);
    gl = win ? SDL_GL_CreateContext(win) : NULL;
    if (!gl) { MessageBoxA(NULL, SDL_GetError(), "wingame", MB_OK | MB_ICONERROR); SDL_Quit(); return 1; }

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, W, H, 0, -1, 1);            /* ওপর-বাঁ কোণ (0,0), পিক্সেলে */
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);
    for (i = 0; i < nbox; i++) spawn(&boxes[i], 0);
    last = GetTickCount64();

    while (running) {
        SDL_Event e;
        ULONGLONG now = GetTickCount64();
        float dt = (float)(now - last) / 1000.0f;
        last = now;
        if (dt > 0.1f) dt = 0.1f;

        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT || (e.type == SDL_EVENT_KEY_DOWN && e.key.key == SDLK_ESCAPE)) running = 0;
            if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && !over) {
                for (i = 0; i < nbox; i++) {
                    struct box *b = &boxes[i];
                    if (e.button.x >= b->x && e.button.x <= b->x + b->size && e.button.y >= b->y && e.button.y <= b->y + b->size) {
                        score++;
                        spawn(b, score);
                        if (score % 5 == 0 && nbox < MAXBOX) spawn(&boxes[nbox++], score);
                        break;
                    }
                }
            }
        }
        if (!over) {
            for (i = 0; i < nbox; i++) {
                boxes[i].y += boxes[i].speed * dt;
                if (boxes[i].y > H) over = 1;
            }
            if (over && score > best) { best = score; save_best(best); }
        }

        glClearColor(0.07f, 0.08f, 0.12f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        for (i = 0; i < nbox; i++) {
            glColor3f(boxes[i].r, boxes[i].g, boxes[i].b);
            rect(boxes[i].x, boxes[i].y, boxes[i].size, boxes[i].size);
        }
        glColor3f(0.9f, 0.3f, 0.2f);
        rect(0, H - 6, W, 6);                  /* মাটি */
        SDL_GL_SwapWindow(win);

        snprintf(title, sizeof title, over ? "wingame - GAME OVER: %u (best %u) - Esc" : "wingame - score %u (best %u)",
                 (unsigned)score, (unsigned)best);
        SDL_SetWindowTitle(win, title);
        if (over) { Sleep(30); }
        if (max_frames && ++frames >= max_frames) running = 0;
    }
    SDL_GL_DestroyContext(gl);
    SDL_DestroyWindow(win);
    SDL_Quit();
    printf("score %u, best %u\n", (unsigned)score, (unsigned)best);
    return 0;
}
