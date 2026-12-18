/* rozOS SDK — a desktop window with librozgfx (rozOS's own graphics library).
 *   x86_64-rozos-gcc window.c -lrozgfx -lm -o window
 * Click to draw circles, Esc or the [X] button closes it.  (help graphics on rozOS) */
#include <rozgfx.h>

int main(void)
{
    gfx_event e;
    gfx_surface *s;
    int running = 1;

    if (gfx_init_window("SDK window", 480, 320) < 0) return 1;
    s = gfx_screen();
    gfx_gradient_v(s, 0, 0, gfx_width(), gfx_height(), 0x203050, 0x101820);
    gfx_text(s, NULL, 20, 20, "Built with the rozOS SDK - click to draw", GFX_WHITE);
    gfx_present();
    while (running) {
        if (gfx_wait_event(&e, 1000) <= 0) continue;
        if (e.type == GFX_EV_CLOSE || (e.type == GFX_EV_KEY && e.key == 27)) running = 0;
        else if (e.type == GFX_EV_MOUSE_DOWN) {
            gfx_fill_circle(s, e.x, e.y, 14, 0xF0A020);
            gfx_present();
        }
    }
    gfx_quit();
    return 0;
}
