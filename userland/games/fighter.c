/* fighter — rozOS-এর ছোট লড়াইয়ের গেম (ধাপ ৩৬জ; librozgame-এর game_sprite_* — rozsprite-এর .sprite)
 *
 *   fighter                     নমুনা চরিত্র (/usr/share/games/fighter-hero.sprite আর fighter-rival.sprite)
 *   fighter my.sprite           নিজের চরিত্র (rozsprite দিয়ে ভিডিও থেকে বানানো) — প্রতিপক্ষ নমুনা
 *   fighter my.sprite his.sprite
 *
 * ←/→ হাঁটা, ↑ লাফ, ↓ বসা, J ঘুষি, K লাথি; F1 = বাক্স দেখানো (hit লাল, hurt সবুজ); R = আবার; Esc = বের হওয়া।
 * অ্যাকশনের নাম: idle walk punch kick jump crouch hurt — কোনোটা না থাকলে গেম সেটা বাদ দিয়ে চলে।
 * আঘাত: আক্রমণকারীর "hit" বাক্স অন্যজনের "hurt" বাক্স ছুঁলে, ঘটনা "hit"-এর ফ্রেমে (না থাকলে hit বাক্সের প্রথম ফ্রেমে)।
 * বানানো (rozOS-এ): tcc fighter.c -lrozgame -lrozgfx -lm -o fighter */
#include <stdio.h>
#include <string.h>
#include <rozgame.h>

#define GROUND 430
#define GRAVITY 1500.0f

typedef struct fighter {
    game_sprite_def *def;
    game_sprite spr;
    float x, y, vy;
    int face;                 /* +1 ডানে, -1 বাঁয়ে */
    int hp;
    int busy;                 /* আক্রমণ/আঘাত চলছে — শেষ না হলে অন্য কিছু নয় */
    int hit_done;             /* এই আক্রমণে একবারই লাগে */
    float ai_t;               /* প্রতিপক্ষের সিদ্ধান্তের সময় */
    int is_ai;
} fighter;

static fighter P[2];
static int show_boxes, winner = -1;
static float round_t, flash_t;
static const char *spr_path[2];

static int has(const fighter *f, const char *a) { return game_sprite_find(f->def, a) >= 0; }

static void play(fighter *f, const char *a)
{
    if (has(f, a)) game_sprite_play(&f->spr, a);
}

/* আক্রমণ/আঘাত শুরু: আবার গোড়া থেকে */
static void start_once(fighter *f, const char *a)
{
    if (!has(f, a)) return;
    game_sprite_play(&f->spr, a);
    game_sprite_restart(&f->spr);
    f->busy = 1;
    f->hit_done = 0;
}

static void reset_round(void)
{
    int i;
    for (i = 0; i < 2; i++) {
        P[i].x = i ? 440 : 200;
        P[i].y = GROUND;
        P[i].vy = 0;
        P[i].hp = 100;
        P[i].busy = 0;
        P[i].face = i ? -1 : 1;
        P[i].is_ai = i == 1;
        game_sprite_init(&P[i].spr, P[i].def);
    }
    winner = -1;
    round_t = 0;
}

static int load_all(void)
{
    int i;
    for (i = 0; i < 2; i++) {
        P[i].def = game_sprite_load(spr_path[i]);
        if (!P[i].def) {
            fprintf(stderr, "fighter: cannot load %s\n", spr_path[i]);
            return -1;
        }
    }
    reset_round();
    return 0;
}

/* এক যোদ্ধার নিয়ন্ত্রণ: মানুষ (কীবোর্ড) বা কম্পিউটার */
static void control(fighter *f, fighter *o, float dt)
{
    int left, right, up, down, punch, kick;
    float speed = 180;
    int on_ground = f->y >= GROUND;
    if (f->is_ai) {
        float dx = o->x - f->x, adx = dx < 0 ? -dx : dx;
        left = right = up = down = punch = kick = 0;
        f->ai_t -= dt;
        if (adx > 60) { if (dx < 0) left = 1; else right = 1; }      /* ঘুষির নাগালে আসা */
        else if (adx < 30) { if (dx < 0) right = 1; else left = 1; }
        if (f->ai_t <= 0 && adx < 80) {
            int r = game_rand_int(0, 9);
            if (r < 4) punch = 1; else if (r < 7) kick = 1; else if (r == 7) up = 1;
            f->ai_t = game_rand_float(0.4f, 1.1f);
        }
        speed = 140;
    } else {
        left = game_key_down(GFX_KEY_LEFT);
        right = game_key_down(GFX_KEY_RIGHT);
        up = game_key_pressed(GFX_KEY_UP);
        down = game_key_down(GFX_KEY_DOWN);
        punch = game_key_pressed('j') || game_key_pressed('J');
        kick = game_key_pressed('k') || game_key_pressed('K');
    }
    if (winner >= 0) left = right = up = down = punch = kick = 0;

    if (f->busy) {                                   /* আক্রমণ বা আঘাত শেষ হওয়া পর্যন্ত */
        if (game_sprite_done(&f->spr)) f->busy = 0;
    } else if (punch && on_ground) start_once(f, "punch");
    else if (kick && on_ground) start_once(f, "kick");
    else if (up && on_ground) { f->vy = -620; start_once(f, "jump"); f->busy = 0; }
    else if (down && on_ground) play(f, "crouch");
    else if (on_ground) {
        if (left) f->x -= speed * dt;
        if (right) f->x += speed * dt;
        play(f, (left || right) ? "walk" : "idle");
    } else {                                         /* বাতাসে একটু সরা */
        if (left) f->x -= speed * 0.7f * dt;
        if (right) f->x += speed * 0.7f * dt;
    }
    if (!f->busy) f->face = o->x >= f->x ? 1 : -1;  /* সবসময় প্রতিপক্ষের দিকে মুখ */
    f->spr.flip = f->face < 0 ? GAME_FLIP_X : 0;

    f->vy += GRAVITY * dt;                           /* লাফ: ওপরে-নিচে কোডে */
    f->y += f->vy * dt;
    if (f->y >= GROUND) { f->y = GROUND; f->vy = 0; }
    f->x = game_clamp(f->x, 40, game_width() - 40);
    game_sprite_update(&f->spr, dt);
}

/* a-এর hit বাক্স b-এর hurt বাক্স ছুঁলে */
static void check_hit(fighter *a, fighter *b)
{
    game_rect hit[8], hurt[8];
    int nh, nr, i, k, ev;
    if (a->hit_done || winner >= 0) return;
    ev = game_sprite_event(&a->spr, "hit");
    nh = game_sprite_boxes(&a->spr, GAME_BOX_HIT, (int)a->x, (int)a->y, hit, 8);
    if (!nh || (!ev && a->def->nevents)) return;     /* ঘটনা থাকলে শুধু সেই ফ্রেমে */
    nr = game_sprite_boxes(&b->spr, GAME_BOX_HURT, (int)b->x, (int)b->y, hurt, 8);
    for (i = 0; i < nh; i++)
        for (k = 0; k < nr; k++)
            if (game_rect_overlap(hit[i], hurt[k])) {
                int dmg = !strcmp(game_sprite_action_name(&a->spr), "kick") ? 14 : 9;
                a->hit_done = 1;
                b->hp -= dmg;
                b->x += a->face * 18;
                flash_t = 0.12f;
                game_camera_shake(NULL, 4, 0.15f);
                if (b->hp <= 0) { b->hp = 0; winner = a == &P[0] ? 0 : 1; }
                else start_once(b, "hurt");
                return;
            }
}

static void update(void *ud, float dt)
{
    (void)ud;
    if (game_key_pressed(GFX_KEY_ESC)) game_quit();
    if (game_key_pressed(GFX_KEY_F1)) show_boxes = !show_boxes;
    if (game_key_pressed('r') || game_key_pressed('R')) reset_round();
    round_t += dt;
    if (flash_t > 0) flash_t -= dt;
    control(&P[0], &P[1], dt);
    control(&P[1], &P[0], dt);
    check_hit(&P[0], &P[1]);
    check_hit(&P[1], &P[0]);
}

static void draw_bar(int x, int y, int w, int hp, uint32_t col, int right)
{
    int fill = w * hp / 100;
    game_fill_rect(x - 2, y - 2, w + 4, 18, GFX_RGB(20, 20, 20));
    game_fill_rect(right ? x + w - fill : x, y, fill, 14, col);
}

static void draw_boxes(const fighter *f)
{
    game_rect r[8];
    int n, i;
    n = game_sprite_boxes(&f->spr, GAME_BOX_HURT, (int)f->x, (int)f->y, r, 8);
    for (i = 0; i < n; i++) game_draw_rect((int)r[i].x, (int)r[i].y, (int)r[i].w, (int)r[i].h, GFX_GREEN);
    n = game_sprite_boxes(&f->spr, GAME_BOX_HIT, (int)f->x, (int)f->y, r, 8);
    for (i = 0; i < n; i++) game_draw_rect((int)r[i].x, (int)r[i].y, (int)r[i].w, (int)r[i].h, GFX_RED);
    game_fill_rect((int)f->x - 2, (int)f->y - 2, 5, 5, GFX_YELLOW);       /* নোঙর */
}

static void draw(void *ud, gfx_surface *screen)
{
    int i, W = game_width();
    (void)ud; (void)screen;
    game_gradient(0, 0, W, GROUND, GFX_RGB(255, 170, 90), GFX_RGB(90, 60, 140));
    game_fill_rect(0, GROUND, W, game_height() - GROUND, GFX_RGB(70, 50, 40));
    game_fill_rect(0, GROUND, W, 4, GFX_RGB(120, 90, 60));
    for (i = 0; i < 2; i++) {                        /* ছায়া */
        int s = 30 - (int)((GROUND - P[i].y) / 8);
        if (s < 10) s = 10;
        game_fill_rect((int)P[i].x - s, GROUND - 3, 2 * s, 6, GFX_RGBA(0, 0, 0, 90));
    }
    for (i = 0; i < 2; i++) game_sprite_draw(&P[i].spr, (int)P[i].x, (int)P[i].y);
    if (show_boxes) { draw_boxes(&P[0]); draw_boxes(&P[1]); }
    if (flash_t > 0) game_fill_rect(0, 0, W, game_height(), GFX_RGBA(255, 255, 255, 60));
    draw_bar(20, 20, 260, P[0].hp, GFX_RGB(60, 160, 255), 0);
    draw_bar(W - 280, 20, 260, P[1].hp, GFX_RGB(240, 70, 70), 1);
    game_printf(20, 42, GFX_WHITE, "YOU");
    game_printf(W - 60, 42, GFX_WHITE, "CPU");
    if (round_t < 2 && winner < 0) game_text_center(120, "FIGHT!", GFX_WHITE);
    if (winner >= 0) {
        game_text_center(140, winner == 0 ? "YOU WIN!" : "YOU LOSE", GFX_YELLOW);
        game_text_center(175, "R = again, Esc = quit", GFX_WHITE);
    }
    game_printf(10, game_height() - 20, GFX_RGB(230, 230, 230),
                "arrows move/jump/crouch, J punch, K kick, F1 boxes");
}

static void quit(void *ud)
{
    (void)ud;
    game_sprite_free(P[0].def);
    game_sprite_free(P[1].def);
}

static int init(void *ud)
{
    (void)ud;
    return load_all();
}

int main(int argc, char **argv)
{
    static char hero[512], rival[512];
    game_config c = game_default_config("Fighter");
    game_app a;
    snprintf(hero, sizeof(hero), "%s", argc > 1 ? argv[1] : game_data_path("fighter-hero.sprite"));
    snprintf(rival, sizeof(rival), "%s", argc > 2 ? argv[2] : game_data_path("fighter-rival.sprite"));
    if (argc > 1 && !strcmp(argv[1], "-h")) {
        fprintf(stderr, "usage: fighter [my.sprite [his.sprite]]   (rozsprite makes .sprite files from videos)\n");
        return 2;
    }
    spr_path[0] = hero;
    spr_path[1] = rival;
    memset(&a, 0, sizeof(a));
    a.init = init;
    a.update = update;
    a.draw = draw;
    a.quit = quit;
    return game_run(&c, &a);
}
