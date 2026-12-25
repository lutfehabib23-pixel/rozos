/* rozOS — SDL3-এর build config (ধাপ ৩২ক)
 *
 * SDL-এর CMake চালানো হয় না; build-sdl3.sh এই ফাইলটা include/build_config/SDL_build_config.h
 * হিসেবে বসায় আর নির্দিষ্ট সোর্সগুলো rozlibc-এর বিরুদ্ধে কম্পাইল করে।
 *
 * যা আছে:   ভিডিও = "rozos" (librozgfx-এর জানালা/পুরো পর্দা, সফটওয়্যার framebuffer),
 *           কিবোর্ড/মাউস (rozwm-এর raw key), pthread থ্রেড, unix সময়/টাইমার,
 *           POSIX ফাইল-কাজ, সফটওয়্যার renderer (SDL_Renderer), YUV।
 * এখনো নেই: অডিও (dummy — HDA ড্রাইভার পরে), OpenGL/Vulkan/GPU, জয়স্টিক, ক্যামেরা,
 *           dlopen (SDL_LoadObject ব্যর্থ হয়), সেন্সর, হ্যাপটিক।
 */
#ifndef SDL_build_config_h_
#define SDL_build_config_h_

#include <SDL3/SDL_platform_defines.h>

/* ---- C লাইব্রেরি (rozlibc) ---- */
#define HAVE_LIBC 1
#define HAVE_FLOAT_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_LIMITS_H 1
#define HAVE_MATH_H 1
#define HAVE_SIGNAL_H 1
#define HAVE_STDARG_H 1
#define HAVE_STDBOOL_H 1
#define HAVE_STDDEF_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDIO_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_STRINGS_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_WCHAR_H 1
#define HAVE_ICONV_H 1

#define HAVE_MALLOC 1
#define HAVE_GETENV 1
#define HAVE_SETENV 1
#define HAVE_UNSETENV 1
#define HAVE_ABS 1
#define HAVE_MEMSET 1
#define HAVE_MEMCPY 1
#define HAVE_MEMMOVE 1
#define HAVE_MEMCMP 1
#define HAVE_STRLEN 1
#define HAVE_STRCHR 1
#define HAVE_STRRCHR 1
#define HAVE_STRSTR 1
#define HAVE_STRTOL 1
#define HAVE_STRTOUL 1
#define HAVE_STRTOLL 1
#define HAVE_STRTOULL 1
#define HAVE_STRTOD 1
#define HAVE_ATOI 1
#define HAVE_ATOF 1
#define HAVE_STRCMP 1
#define HAVE_STRNCMP 1
#define HAVE_VSSCANF 1
#define HAVE_VSNPRINTF 1
#define HAVE_QSORT 1
#define HAVE_BSEARCH 1
#define HAVE_NANOSLEEP 1
#define HAVE_CLOCK_GETTIME 1
#define HAVE_GETPAGESIZE 1
#define HAVE_SYSCONF 1
#define HAVE_GMTIME_R 1
#define HAVE_LOCALTIME_R 1
#define HAVE_POLL 1
#define HAVE_GETHOSTNAME 1
/* math: SDL-এর নিজের libm (src/libm) — rozlibc-এর libm-ও আছে, তবে নিখুঁত মিল দরকার নেই */

/* ---- GCC atomics ---- */
#define HAVE_GCC_ATOMICS 1
#define HAVE_GCC_SYNC_LOCK_TEST_AND_SET 1

/* ---- সাবসিস্টেম ---- */
#define SDL_AUDIO_DRIVER_OSS 1      /* ধাপ ৩৩ঘ: rozOS-এর /dev/dsp (HD Audio, OSS-এর মতো) */
#define SDL_AUDIO_DRIVER_DUMMY 1
#define SDL_AUDIO_DRIVER_DISK 1
#define SDL_JOYSTICK_ROZOS 1     /* ধাপ ৪০খ: /dev/js0..3 (SDL_rozosjoystick.c) */
#define SDL_JOYSTICK_VIRTUAL 1
#define SDL_JOYSTICK_DUMMY 1
#define SDL_HAPTIC_DISABLED 1
#define SDL_HIDAPI_DISABLED 1
#define SDL_SENSOR_DISABLED 1
#define SDL_LOADSO_DUMMY 1
#define SDL_PROCESS_DUMMY 1
#define SDL_CAMERA_DRIVER_DUMMY 1
#define SDL_DIALOG_DUMMY 1
#define SDL_TRAY_DUMMY 1
#define SDL_POWER_DISABLED 1

#define SDL_THREAD_PTHREAD 1
#define SDL_THREAD_PTHREAD_RECURSIVE_MUTEX 1
#define SDL_TIMER_UNIX 1
#define SDL_TIME_UNIX 1
#define SDL_FILESYSTEM_UNIX 1
#define SDL_FSOPS_POSIX 1
#define SDL_STORAGE_GENERIC 1

#define SDL_VIDEO_DRIVER_ROZOS 1
#define SDL_VIDEO_DRIVER_DUMMY 1
#define SDL_VIDEO_DRIVER_OFFSCREEN 1
#define SDL_VIDEO_RENDER_SW 1   /* সফটওয়্যার renderer (ডিফল্টে চালু থাকে) */
#define SDL_VIDEO_OPENGL 1      /* ধাপ ৩৭জ: SDL_GL_* — TinyGL (ড্রাইভার: SDL_rozosvideo.c); GL renderer নয় */


#endif /* SDL_build_config_h_ */
