/* rozOS — libdyntest.so (ধাপ ৩৮ধ): ld-rozos.so-র পরীক্ষার লাইব্রেরি, GCC + GNU ld দিয়ে বানানো।
 * thread-local (__thread, general-dynamic মডেল), constructor/destructor, প্রোগ্রামে COPY হওয়া ডেটা,
 * আর লাইব্রেরির ভেতর থেকে libc-র ফাংশনের pointer (সবখানে এক ঠিকানা হওয়া চাই)। */
#include <stdio.h>
#include <string.h>

__thread int dt_tls = 41;
__thread char dt_name[32] = "main";
int dt_shared = 100;
const char *dt_msg = "hello from libdyntest.so";
static int ctor_ran;

__attribute__((constructor)) static void dt_init(void) { ctor_ran = 1; }
__attribute__((destructor)) static void dt_fini(void) { printf("dyntest: library destructor ran\n"); fflush(stdout); }

int dt_ctor_ran(void) { return ctor_ran; }
int *dt_tls_addr(void) { return &dt_tls; }
int dt_bump(void) { return ++dt_shared; }
void *dt_strlen_ptr(void) { return (void *)strlen; }
void dt_set_name(const char *s) { snprintf(dt_name, sizeof(dt_name), "%s", s); }
const char *dt_get_name(void) { return dt_name; }
