/* rozOS — sdlgamepad: SDL-এর গেমপ্যাড পরীক্ষা (sdl3 প্যাকেজ, ধাপ ৪০খ) — জানালা ছাড়া, টার্মিনালে
 *
 *   sdlgamepad          লাগানো গেমপ্যাড আর তার ঘটনা (বোতাম, স্টিক, ট্রিগার) ছাপে; Ctrl+C = থামা
 *   sdlgamepad -t SEC   SEC সেকেন্ড পরে নিজে থেমে যায় (পরীক্ষার জন্য)
 *
 *   gcc sdlgamepad.c -lSDL3 -lrozgfx -lm -o sdlgamepad */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    Uint64 stop = 0;
    int i, n = 0;
    SDL_JoystickID *ids;
    if (argc > 2 && !strcmp(argv[1], "-t")) stop = SDL_GetTicks() + (Uint64)atoi(argv[2]) * 1000;
    if (!SDL_Init(SDL_INIT_GAMEPAD)) { fprintf(stderr, "sdlgamepad: %s\n", SDL_GetError()); return 1; }
    ids = SDL_GetJoysticks(&n);
    printf("%d joystick(s)\n", n);
    for (i = 0; i < n; i++) {
        printf("  %s%s\n", SDL_GetJoystickNameForID(ids[i]), SDL_IsGamepad(ids[i]) ? "  (gamepad)" : "  (joystick)");
        if (SDL_IsGamepad(ids[i])) SDL_OpenGamepad(ids[i]);
        else SDL_OpenJoystick(ids[i]);
    }
    SDL_free(ids);
    fflush(stdout);
    for (;;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            switch (e.type) {
            case SDL_EVENT_GAMEPAD_ADDED:
                SDL_OpenGamepad(e.gdevice.which);
                printf("added: %s\n", SDL_GetGamepadNameForID(e.gdevice.which));
                break;
            case SDL_EVENT_GAMEPAD_REMOVED:
                printf("removed\n");
                break;
            case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            case SDL_EVENT_GAMEPAD_BUTTON_UP:
                printf("button %s %s\n", SDL_GetGamepadStringForButton((SDL_GamepadButton)e.gbutton.button),
                       e.gbutton.down ? "down" : "up");
                break;
            case SDL_EVENT_GAMEPAD_AXIS_MOTION:
                if (e.gaxis.value > 8000 || e.gaxis.value < -8000 || e.gaxis.value == 0)
                    printf("axis %s %d\n", SDL_GetGamepadStringForAxis((SDL_GamepadAxis)e.gaxis.axis), e.gaxis.value);
                break;
            case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
            case SDL_EVENT_JOYSTICK_BUTTON_UP:
                if (!SDL_IsGamepad(e.jbutton.which))
                    printf("joystick button %d %s\n", e.jbutton.button + 1, e.jbutton.down ? "down" : "up");
                break;
            case SDL_EVENT_QUIT:
                SDL_Quit();
                return 0;
            }
            fflush(stdout);
        }
        if (stop && SDL_GetTicks() >= stop) break;
        SDL_Delay(10);
    }
    SDL_Quit();
    return 0;
}
