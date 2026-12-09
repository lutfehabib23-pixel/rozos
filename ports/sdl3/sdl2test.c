/* rozOS — SDL2-এর API (sdl2-compat) পরীক্ষা/উদাহরণ (ধাপ ৩২ক)
 *   sdl2test [-n FRAMES]
 * বানানো (rozOS-এ):  gcc sdl2test.c -I/usr/include/SDL2 -lSDL2 -lrozgfx -lm -o sdl2test
 * পুরোনো SDL2-এর গেম/অ্যাপ এভাবেই rozOS-এ চলে (ভেতরে SDL3)। Esc = বন্ধ। */
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_version v;
    int frames = 0, limit = 0, running = 1;
    Uint32 t0;

    if (argc > 2 && !strcmp(argv[1], "-n")) limit = atoi(argv[2]);
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GetVersion(&v);
    printf("SDL2 API %d.%d.%d (sdl2-compat on SDL3), driver: %s\n", v.major, v.minor, v.patch, SDL_GetCurrentVideoDriver());
    win = SDL_CreateWindow("SDL2 on rozOS", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 480, 320, 0);
    if (!win) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 1; }
    ren = SDL_CreateRenderer(win, -1, 0);
    if (!ren) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); return 1; }
    t0 = SDL_GetTicks();
    while (running) {
        SDL_Event e;
        SDL_Rect r;
        Uint32 t = SDL_GetTicks() - t0;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = 0;
            if (e.type == SDL_KEYDOWN) {
                printf("key: %s\n", SDL_GetKeyName(e.key.keysym.sym));
                if (e.key.keysym.sym == SDLK_ESCAPE) running = 0;
            }
        }
        SDL_SetRenderDrawColor(ren, 40, 20, 50, 255);
        SDL_RenderClear(ren);
        r.w = 60; r.h = 60;
        r.x = (int)(t / 5 % 420); r.y = 130;
        SDL_SetRenderDrawColor(ren, 250, 200, 40, 255);
        SDL_RenderFillRect(ren, &r);
        SDL_RenderPresent(ren);
        SDL_Delay(10);
        if (limit && ++frames >= limit) running = 0;
    }
    printf("frames %d\n", frames);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
