/* rozOS — crefview: C সহায়িকার উইন্ডো, Turbo C-র help-এর মতো (ধাপ ১৯ক)
 *
 *   crefview            সূচি (ভাষার বিষয়, তারপর হেডার অনুযায়ী সব ফাংশন)
 *   crefview strcpy     সোজা সেই পাতা (Code আর edit-এর Ctrl+F1 এভাবেই খোলে)
 *
 * বাঁয়ে তালিকা আর খোঁজার ঘর, ডানে পাতা। "See also"-এর নামে ক্লিক করলে সেই পাতা, Back ফেরায়।
 * Copy = উদাহরণ ক্লিপবোর্ডে (Code/edit/rozterm-এ পেস্ট), Try it = উদাহরণ Code-এ খোলে (F5 চালায়)।
 * ধাপ ১৯গ: Lua game-এর পাতায় Try it সরাসরি luagame দিয়ে চালায়।
 * ধাপ ৩৮ঙ: পুরো UI এখন crefpane.h-তে (Code-এর ডানের প্যানেলও একই কোড); বোতামগুলো আইকন। */
#include "crefpane.h"

static ui_ctx U;

static void frame(void)
{
    const struct ui_theme *T = ui_theme_get();
    gfx_clear(U.s, T->window_bg);
    cp_frame(0, 0, U.w, U.h);                    /* ধাপ ৩৮ঙ: আগে এখানে সরাসরি (এখন crefpane.h) */
    cp_draw_tip();
    if (U.key == GFX_KEY_ESC) ui_quit(&U);
}

int main(int argc, char **argv)
{
    if (cref_load(NULL) < 0) {
        fprintf(stderr, "crefview: no reference files in %s\n", CREF_DIR);
        return 1;
    }
    if (gfx_init_window("C reference", 980, 660) < 0) {
        perror("crefview: no screen");
        return 1;
    }
    ui_init(&U);
    cp_init(&U, gfx_font_mono());                /* ধাপ ২৩ক: cp_mono */
    if (argc > 1) cp_open_arg(argv[1]);
    cp_start();
    while (ui_run(&U)) {
        frame();
        if (cp_cur) {
            static const cref_entry *shown;
            if (shown != cp_cur) {
                char t[96];
                snprintf(t, sizeof(t), "%s - C reference", cp_cur->name);
                gfx_set_title(t);
                shown = cp_cur;
            }
        }
    }
    cp_free_items();
    cp_clear_lines();
    gfx_quit();
    return 0;
}
