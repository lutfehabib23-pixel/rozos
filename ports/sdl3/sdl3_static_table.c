/* rozOS — sdl2-compat-কে dlopen ছাড়া SDL3 দেওয়া (ধাপ ৩২ক)
 *
 * sdl2-compat সাধারণত libSDL3.so dlopen করে "SDL_Foo" খুঁজে নেয়। rozOS-এ dlopen নেই, তাই
 * build-sdl3.sh libSDL2.a-র ভেতরের SDL3-এর অবজেক্টগুলোতে সব "SDL_*" প্রতীকের নাম বদলে
 * "ROZSDL3_*" করে (objcopy --redefine-syms) — যাতে SDL2-এর একই নামের ফাংশনের সাথে সংঘর্ষ না হয় —
 * আর এই টেবিল "SDL_Foo" নাম → ROZSDL3_Foo-র ঠিকানা দেয়। তালিকা sdl2-compat-এর নিজের
 * sdl3_syms.h থেকেই (যত ফাংশন সে চায়, ঠিক ততটাই)। */
#include <string.h>

/* প্রতীকগুলোর ধরন এখানে লাগে না — শুধু ঠিকানা */
#define SDL3_SYM(rc,fn,params,args,ret) extern char ROZSDL3_##fn;
#include "sdl3_syms.h"

struct rozsdl3_sym { const char *name; void *addr; };

/* sdl3_syms.h-এর কিছু লাইনের শেষে ';' আছে, তাই অ্যারে নয়: প্রতিটা ঘর আলাদা বস্তু একটা
 * নিজস্ব section-এ, আর ld-এর __start_/__stop_ প্রতীক দিয়ে সবগুলো ঘোরা হয়। */
#define ROZ_CAT2(a, b) a##b
#define ROZ_CAT(a, b) ROZ_CAT2(a, b)
#define SDL3_SYM(rc,fn,params,args,ret) \
    static const struct rozsdl3_sym ROZ_CAT(rozsdl3_ent_, __COUNTER__) \
        __attribute__((section("rozsdl3"), used, aligned(8))) = { "SDL_" #fn, (void *)&ROZSDL3_##fn };
#include "sdl3_syms.h"
static const struct rozsdl3_sym rozsdl3_ent_version __attribute__((section("rozsdl3"), used, aligned(8))) =
    { "SDL_GetVersion", (void *)&ROZSDL3_GetVersion };

extern const struct rozsdl3_sym __start_rozsdl3[], __stop_rozsdl3[];

void *ROZSDL3_LookupSym(const char *name)
{
    const struct rozsdl3_sym *s;
    for (s = __start_rozsdl3; s < __stop_rozsdl3; s++)
        if (s->name && strcmp(s->name, name) == 0) return s->addr;
    return 0;
}
