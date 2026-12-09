/* rozOS — SDL3 পরীক্ষা/উদাহরণ (ধাপ ৩২ক)
 *   sdltest            জানালা, চলন্ত রঙিন বাক্স, মাউস-বিন্দু, কী-র নাম, FPS
 *   sdltest -n FRAMES  এত ফ্রেম পরে নিজে বন্ধ (পরীক্ষার জন্য); ফল stdout-এ
 * বানানো (rozOS-এ):  gcc sdltest.c -lSDL3 -lrozgfx -lm -o sdltest   (বা tcc)
 * Esc বা জানালার [X] = বন্ধ। */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    SDL_Window *win;
    SDL_Renderer *ren;
    SDL_Texture *tex;
    int frames = 0, limit = 0, running = 1, w = 640, h = 400;
    float mx = -100, my = -100;
    char last[64] = "(press a key)", typed[64] = "";
    Uint64 t0, tfps;
    int fps = 0, fcount = 0;

    if (argc > 2 && !strcmp(argv[1], "-n")) limit = atoi(argv[2]);
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    printf("SDL %d.%d.%d, video driver: %s\n", SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION,
           SDL_GetCurrentVideoDriver());
    if (!SDL_CreateWindowAndRenderer("SDL3 on rozOS", w, h, SDL_WINDOW_RESIZABLE, &win, &ren)) {
        fprintf(stderr, "SDL_CreateWindowAndRenderer: %s\n", SDL_GetError());
        return 1;
    }
    printf("renderer: %s\n", SDL_GetRendererName(ren));
    /* streaming texture — ভিডিও প্লেয়ারের মতো প্রতি ফ্রেমে পিক্সেল লেখা */
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, 128, 96);
    SDL_StartTextInput(win);
    t0 = tfps = SDL_GetTicks();
    while (running) {
        SDL_Event e;
        Uint64 now;
        float t;
        int i;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) running = 0;
            else if (e.type == SDL_EVENT_KEY_DOWN) {
                snprintf(last, sizeof(last), "key: %s%s", SDL_GetScancodeName(e.key.scancode), e.key.repeat ? " (repeat)" : "");
                printf("%s\n", last);
                if (e.key.key == SDLK_ESCAPE) running = 0;
            } else if (e.type == SDL_EVENT_TEXT_INPUT) {
                size_t n = strlen(typed);
                if (n + strlen(e.text.text) < sizeof(typed) - 1) strcat(typed, e.text.text);
                else snprintf(typed, sizeof(typed), "%s", e.text.text);
            } else if (e.type == SDL_EVENT_MOUSE_MOTION) { mx = e.motion.x; my = e.motion.y; }
            else if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN) printf("mouse button %d at %.0f,%.0f\n", e.button.button, e.button.x, e.button.y);
            else if (e.type == SDL_EVENT_WINDOW_RESIZED) { w = e.window.data1; h = e.window.data2; printf("resized %dx%d\n", w, h); }
        }
        now = SDL_GetTicks();
        t = (float)(now - t0) / 1000.0f;
        if (tex) {
            void *px; int pitch;
            if (SDL_LockTexture(tex, NULL, &px, &pitch)) {
                int x, y;
                for (y = 0; y < 96; y++) {
                    Uint32 *row = (Uint32 *)((Uint8 *)px + y * pitch);
                    for (x = 0; x < 128; x++)
                        row[x] = ((Uint32)((x * 2 + frames) & 255) << 16) | ((Uint32)((y * 2) & 255) << 8) | (Uint32)((x ^ y) & 255);
                }
                SDL_UnlockTexture(tex);
            }
        }
        SDL_SetRenderDrawColor(ren, 20, 30, 60, 255);
        SDL_RenderClear(ren);
        if (tex) { SDL_FRect d = { 20, 20, 256, 192 }; SDL_RenderTexture(ren, tex, NULL, &d); }
        for (i = 0; i < 6; i++) {
            SDL_FRect r;
            r.w = 40; r.h = 40;
            r.x = (float)(w / 2) + SDL_cosf(t * (1.0f + i * 0.3f)) * (float)(w / 3) - 20;
            r.y = (float)(h / 2) + SDL_sinf(t * (1.3f + i * 0.2f)) * (float)(h / 3) - 20;
            SDL_SetRenderDrawColor(ren, (Uint8)(60 + i * 30), (Uint8)(200 - i * 25), (Uint8)(80 + i * 20), 255);
            SDL_RenderFillRect(ren, &r);
        }
        { SDL_FRect m = { mx - 4, my - 4, 8, 8 }; SDL_SetRenderDrawColor(ren, 255, 255, 0, 255); SDL_RenderFillRect(ren, &m); }
        SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
        SDL_RenderDebugText(ren, 300, 24, "SDL3 on rozOS");
        SDL_RenderDebugTextFormat(ren, 300, 40, "%d fps  %dx%d", fps, w, h);
        SDL_RenderDebugText(ren, 300, 56, last);
        SDL_RenderDebugTextFormat(ren, 300, 72, "typed: %s", typed);
        SDL_RenderPresent(ren);
        frames++; fcount++;
        if (now - tfps >= 1000) { fps = fcount; fcount = 0; tfps = now; }
        if (limit && frames >= limit) running = 0;
        SDL_Delay(1);
    }
    printf("frames %d, %.1f s, last fps %d\n", frames, (double)(SDL_GetTicks() - t0) / 1000.0, fps);
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
