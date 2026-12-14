/* New fighter game for rozOS (librozgame + rozsprite) - help rozgame, help rozsprite
 * Ctrl+S: save (asks for a name)   Ctrl+R / F5: compile and run   Esc in the game: quit
 *
 * The character is a .sprite file. This one is the sample from the Fighter game;
 * make your own from videos with rozsprite and put its path in HERO below.
 * Action names used here: idle walk punch kick jump crouch hurt (missing ones are skipped).
 * Left/Right walk, Up jump, Down crouch, J punch, K kick, F1 shows the hit (red) and hurt (green) boxes. */
#include <stdio.h>
#include <rozgame.h>

#define HERO   "/usr/share/games/fighter-hero.sprite"
#define DUMMY  "/usr/share/games/fighter-rival.sprite"
#define GROUND 430

static game_sprite_def *hero_def, *dummy_def;
static game_sprite hero, dummy;
static float hx = 200, hy = GROUND, vy;     /* the player's feet */
static float dx = 420;                      /* the training dummy's feet */
static int busy, hit_done, hits, show_boxes;

static int init(void *ud)
{
    (void)ud;
    hero_def = game_sprite_load(HERO);
    dummy_def = game_sprite_load(DUMMY);
    if (!hero_def || !dummy_def) return -1;
    game_sprite_init(&hero, hero_def);
    game_sprite_init(&dummy, dummy_def);
    dummy.flip = GAME_FLIP_X;               /* the dummy faces left */
    return 0;
}

static void attack(const char *action)
{
    if (game_sprite_play(&hero, action) == 0) {
        game_sprite_restart(&hero);
        busy = 1;
        hit_done = 0;
    }
}

static void update(void *ud, float dt)
{
    game_rect hit[4], hurt[4];
    int nh, nr, i, k;
    (void)ud;
    if (game_key_pressed(GFX_KEY_ESC)) game_quit();
    if (game_key_pressed(GFX_KEY_F1)) show_boxes = !show_boxes;

    if (busy) {                                       /* wait for the punch/kick to end */
        if (game_sprite_done(&hero)) busy = 0;
    } else if (game_key_pressed('j')) attack("punch");
    else if (game_key_pressed('k')) attack("kick");
    else if (game_key_pressed(GFX_KEY_UP) && hy >= GROUND) { vy = -620; game_sprite_play(&hero, "jump"); game_sprite_restart(&hero); }
    else if (game_key_down(GFX_KEY_DOWN)) game_sprite_play(&hero, "crouch");
    else if (hy >= GROUND) {
        int moving = 0;
        if (game_key_down(GFX_KEY_LEFT))  { hx -= 180 * dt; moving = 1; }
        if (game_key_down(GFX_KEY_RIGHT)) { hx += 180 * dt; moving = 1; }
        game_sprite_play(&hero, moving ? "walk" : "idle");
    }
    vy += 1500 * dt;                                  /* jumping is done in code */
    hy += vy * dt;
    if (hy >= GROUND) { hy = GROUND; vy = 0; }
    hx = game_clamp(hx, 40, game_width() - 40);
    hero.flip = dx < hx ? GAME_FLIP_X : 0;            /* look at the dummy */
    dummy.flip = hx < dx ? GAME_FLIP_X : 0;

    game_sprite_update(&hero, dt);
    game_sprite_update(&dummy, dt);
    if (game_sprite_done(&dummy)) game_sprite_play(&dummy, "idle");

    /* a hit: the hero's "hit" box touches the dummy's "hurt" box, on the frame of the "hit" event */
    if (!hit_done && game_sprite_event(&hero, "hit")) {
        nh = game_sprite_boxes(&hero, GAME_BOX_HIT, (int)hx, (int)hy, hit, 4);
        nr = game_sprite_boxes(&dummy, GAME_BOX_HURT, (int)dx, GROUND, hurt, 4);
        for (i = 0; i < nh; i++)
            for (k = 0; k < nr; k++)
                if (!hit_done && game_rect_overlap(hit[i], hurt[k])) {
                    hit_done = 1;
                    hits++;
                    game_sprite_play(&dummy, "hurt");
                    game_sprite_restart(&dummy);
                }
    }
}

static void boxes(const game_sprite *s, int x, int y)
{
    game_rect r[4];
    int n, i;
    n = game_sprite_boxes(s, GAME_BOX_HURT, x, y, r, 4);
    for (i = 0; i < n; i++) game_draw_rect((int)r[i].x, (int)r[i].y, (int)r[i].w, (int)r[i].h, GFX_GREEN);
    n = game_sprite_boxes(s, GAME_BOX_HIT, x, y, r, 4);
    for (i = 0; i < n; i++) game_draw_rect((int)r[i].x, (int)r[i].y, (int)r[i].w, (int)r[i].h, GFX_RED);
}

static void draw(void *ud, gfx_surface *screen)
{
    (void)ud; (void)screen;
    game_gradient(0, 0, game_width(), GROUND, GFX_RGB(120, 170, 230), GFX_RGB(230, 210, 170));
    game_fill_rect(0, GROUND, game_width(), game_height() - GROUND, GFX_RGB(90, 70, 50));
    game_sprite_draw(&dummy, (int)dx, GROUND);       /* x, y = where the feet are */
    game_sprite_draw(&hero, (int)hx, (int)hy);
    if (show_boxes) { boxes(&hero, (int)hx, (int)hy); boxes(&dummy, (int)dx, GROUND); }
    game_printf(10, 10, GFX_WHITE, "Hits %d   (%s)", hits, game_sprite_action_name(&hero));
    game_printf(10, game_height() - 20, GFX_WHITE, "arrows, J punch, K kick, F1 boxes, Esc quit");
}

static void quit(void *ud)
{
    (void)ud;
    game_sprite_free(hero_def);
    game_sprite_free(dummy_def);
}

int main(void)
{
    game_config c = game_default_config("My fighter");
    game_app a = { init, update, draw, quit, NULL };   /* init update draw quit userdata */
    return game_run(&c, &a);
}
