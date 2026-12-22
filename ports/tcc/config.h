/* rozOS — TCC-র কনফিগারেশন (TCC-র configure স্ক্রিপ্টের বদলে; Makefile এটা ব্যবহার করে)
 *
 * TCC চলবে rozOS-এর ভেতরে, বানাবে rozOS-এর প্রোগ্রাম: স্ট্যাটিক x86-64 ELF,
 * rozlibc দিয়ে (/usr/include, /usr/lib/libc.a, /usr/lib/crt1.o)।
 * ধাপ ৩৮ধ: `tcc -dynamic` = shared library (.so) দিয়ে লিংক (/lib/ld-rozos.so চালায়),
 * `tcc -shared` = নিজের .so বানানো (libc.so-র সাথে); না দিলে আগের মতো static। */
#define TCC_VERSION "0.9.28rc"
#define CONFIG_TCCDIR "/usr/lib/tcc"                          /* {B}: libtcc1.a, include/ */
#define CONFIG_TCC_SYSINCLUDEPATHS "{B}/include:/usr/include"
#define CONFIG_TCC_LIBPATHS "/usr/lib:{B}"
#define CONFIG_TCC_CRTPREFIX "/usr/lib"
#define CONFIG_TCC_ELFINTERP "/lib/ld-rozos.so"               /* ধাপ ৩৮ধ: নিজের dynamic linker */
#define CONFIG_TCC_STATIC 1                                   /* dlopen নয় */
#define CONFIG_TCC_ROZOS 1                                    /* rozos.patch: ডিফল্ট -static; ৩৮ধ: -dynamic, -shared */
#define CONFIG_TCC_BACKTRACE 0                                /* signal/ucontext এখনো নেই */
#define CONFIG_TCC_BCHECK 0
#define CONFIG_DWARF_VERSION 5                                /* ধাপ ৩৮থ: -g = DWARF 5 (rozdbg পড়ে; আগে stabs) */
#define CONFIG_TCC_PREDEFS 0                                  /* tccdefs.h চলার সময় include থেকে পড়ে */
#define CONFIG_TCC_SEMLOCK 0                                  /* থ্রেড নেই */
#define TCC_TARGET_X86_64 1
#define ONE_SOURCE 1
