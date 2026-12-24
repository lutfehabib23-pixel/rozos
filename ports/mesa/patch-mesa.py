#!/usr/bin/env python3
# rozOS — Mesa-র কাজের কপিতে rozOS-এর বদল (ধাপ ৪০ক; build-mesa.sh ডাকে, osmesa-*.patch বসানোর পরে)
#
#   python3 ports/mesa/patch-mesa.py MESA_SRC
#
# (libOSMesa.a: build-mesa.sh নিজে বানায় — meson-এর libOSMesa.so-র লিংক লাইনের সব .a/.o জুড়ে; .so বানানো হয় না)
# ১. util/detect_os.h: rozOS = POSIX, আর Managarm-এর পথ (আরেকটা ছোট POSIX OS — clock_nanosleep, sysconf;
#    Mesa-তে MANAGARM মাত্র কয়েক জায়গায়, কোনোটাই Managarm-এর নিজের হেডার চায় না)
# ২. glapi-র public gl… ফাংশনের ফাইলে (libgl_public.c) rozmesa_keep — যেকোনো gl… ডাকলেই rozmesa.c-র
#    জোড়া (SDL-এর জন্য) লিংক হয়, যেমন TinyGL-এ rozgl_init.c।
# প্রতিটা বদল একবারই (আবার চালালে কিছু করে না); না মিললে থামে।
import sys

src = sys.argv[1]
MARK = '/* rozOS (ধাপ ৪০ক) */'


def edit(path, fn):
    p = f'{src}/{path}'
    s = open(p, encoding='utf-8').read()
    n = fn(s)
    if n is None:
        print(f'patch-mesa: {path}: মেলেনি — Mesa-র সংস্করণ বদলেছে?', file=sys.stderr)
        sys.exit(1)
    if n != s:
        open(p, 'w', encoding='utf-8').write(n)
        print(f'  PATCH   {path}')


def glapi_keep(s):
    if 'rozmesa_keep' in s:
        return s
    return s + f'''
{MARK}
#ifdef __rozos__
/* যেকোনো gl… লিংক হলে SDL-এর জোড়াও (ports/mesa/rozmesa.c) — SDL সেটা weak খোঁজে */
extern void *rozmesa_create(int w, int h, int major, int minor, int core);
void *const rozmesa_keep = (void *)rozmesa_create;
#endif
'''


def detect_os(s):
    if '__rozos__' in s:
        return s
    anchor = '#if defined(__Fuchsia__)'
    if anchor not in s:
        return None
    return s.replace(anchor, f'''{MARK}
#if defined(__rozos__)
#define DETECT_OS_MANAGARM 1
#define DETECT_OS_POSIX 1
#endif

''' + anchor, 1)


edit('src/util/detect_os.h', detect_os)
edit('src/mapi/glapi/libgl_public.c', glapi_keep)
