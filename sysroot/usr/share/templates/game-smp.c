/* Multi-core game for rozOS (librozgame) - help smp, cref game_parallel_for
 * Ctrl+S: save   Ctrl+R / F5: compile and run   F2: 1 core <-> all cores   Esc: quit
 *
 * Two kinds of work are shared out to all CPU cores with game_parallel_for():
 *   1. every pixel of the moving background  - each core paints its own rows
 *   2. 40000 particles                       - each core moves its own particles
 * Rule: a part only writes ITS OWN rows / particles, so no locks are needed.
 * Drawing with game_* functions (text, rects) stays in draw() - one thread. */
#include <stdio.h>
#include <math.h>
#include <rozgame.h>

#define NPART 40000

typedef struct { float x, y, vx, vy; uint32_t color; } particle;

static particle part[NPART];
static float t;                           /* time, for the background */
static float mx = 320, my = 240;          /* the attractor (moves with the arrows) */
static double ms_bg, ms_move;             /* how long the two jobs took */

/* job 1: background, rows [first, last) - worker is the part number (0 = this thread) */
static void paint_rows(int first, int last, int worker, void *data)
{
    gfx_surface *s = data;
    int x, y;
    (void)worker;
    for (y = first; y < last; y++) {
        uint32_t *row = s->px + y * s->stride;
        for (x = 0; x < s->w; x++) {
            float v = sinf(x * 0.02f + t) + sinf(y * 0.03f - t * 1.3f) + sinf((x + y) * 0.015f + t * 0.7f);
            int c = (int)((v + 3.0f) * 20.0f);           /* 0..120 */
            row[x] = GFX_RGB(c / 4, c / 3, 40 + c);
        }
    }
}

/* job 2: move particles [first, last) towards the attractor */
static void move_particles(int first, int last, int worker, void *data)
{
    float dt = *(float *)data;
    int i;
    (void)worker;
    for (i = first; i < last; i++) {
        particle *p = &part[i];
        float dx = mx - p->x, dy = my - p->y;
        float d2 = dx * dx + dy * dy + 400.0f;
        float f = 9000.0f / (d2 * sqrtf(d2));
        p->vx += dx * f * 60.0f * dt;
        p->vy += dy * f * 60.0f * dt;
        p->vx *= 0.999f;
        p->vy *= 0.999f;
        p->x += p->vx * dt * 60.0f;
        p->y += p->vy * dt * 60.0f;
    }
}

static void update(void *ud, float dt)
{
    double t0;
    (void)ud;
    t += dt;
    if (game_key_down(GFX_KEY_LEFT))  mx -= 200 * dt;
    if (game_key_down(GFX_KEY_RIGHT)) mx += 200 * dt;
    if (game_key_down(GFX_KEY_UP))    my -= 200 * dt;
    if (game_key_down(GFX_KEY_DOWN))  my += 200 * dt;
    if (game_key_pressed(GFX_KEY_F2)) game_set_threads(game_threads() > 1 ? 1 : 0);
    if (game_key_pressed(GFX_KEY_ESC)) game_quit();

    t0 = game_time();
    game_parallel_for(NPART, move_particles, &dt);       /* all cores move particles */
    ms_move = (game_time() - t0) * 1000.0;
}

static void draw(void *ud, gfx_surface *screen)
{
    double t0 = game_time();
    int i;
    (void)ud;
    game_parallel_for(screen->h, paint_rows, screen);    /* all cores paint the background */
    ms_bg = (game_time() - t0) * 1000.0;

    for (i = 0; i < NPART; i++) {                        /* plotting is cheap: one thread */
        int x = (int)part[i].x, y = (int)part[i].y;
        if (x >= 0 && y >= 0 && x < screen->w && y < screen->h) screen->px[y * screen->stride + x] = part[i].color;
    }
    game_fill_circle((int)mx, (int)my, 6, GFX_WHITE);
    game_fill_rect(0, 0, 300, 70, GFX_RGBA(0, 0, 0, 160));
    game_printf(8, 6, GFX_WHITE, "CPU cores: %d   threads used: %d", game_cores(), game_threads());
    game_printf(8, 24, GFX_YELLOW, "background %.1f ms   particles %.1f ms", ms_bg, ms_move);
    game_printf(8, 42, GFX_GRAY, "F2: 1 core / all cores   arrows: move");
}

int main(void)
{
    game_config c = game_default_config("Multi-core game");
    game_app a = { NULL, update, draw, NULL, NULL };
    int i;
    c.show_fps = 1;
    for (i = 0; i < NPART; i++) {
        float ang = game_rand_float(0, 6.2832f), r = game_rand_float(40, 230);
        part[i].x = 320 + cosf(ang) * r;
        part[i].y = 240 + sinf(ang) * r;
        part[i].vx = -sinf(ang) * 1.6f;
        part[i].vy = cosf(ang) * 1.6f;
        part[i].color = game_hsv(r * 1.5f, 0.7f, 1.0f);
    }
    return game_run(&c, &a);
}
