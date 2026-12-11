#!/usr/bin/env python3
# rozOS — NetSurf আর libnsfb-এর কাজের কপিতে rozOS-এর অংশ বসানো (ধাপ ৩৩ক)।
# build-netsurf.sh প্রতিবার নতুন কপিতে চালায়: python3 patch-netsurf.py <netsurf> <libnsfb> <ports/netsurf>
import shutil, sys, os

ns, nsfb, here = sys.argv[1:4]

def edit(path, old, new):
    p = os.path.join(ns if not path.startswith('@') else nsfb, path.lstrip('@'))
    s = open(p).read()
    if new in s:
        return
    if old not in s:
        sys.exit('patch-netsurf: %s: খুঁজে পাইনি: %r' % (p, old[:60]))
    open(p, 'w').write(s.replace(old, new, 1))

# libnsfb: rozos surface
shutil.copy(os.path.join(here, 'rozos-surface.c'), os.path.join(nsfb, 'src/surface/rozos.c'))
edit('@src/surface/Makefile', 'SURFACE_HANDLER_yes := surface.c ram.c\n',
     'SURFACE_HANDLER_yes := surface.c ram.c rozos.c\n')

# fetcher: librozhttp (curl-এর বদলে)
shutil.copy(os.path.join(here, 'fetch_rozhttp.c'), os.path.join(ns, 'content/fetchers/rozhttp.c'))
shutil.copy(os.path.join(here, 'fetch_rozhttp.h'), os.path.join(ns, 'content/fetchers/rozhttp.h'))
edit('content/fetchers/Makefile', 'S_FETCHERS_YES := data.c resource.c\n',
     'S_FETCHERS_YES := data.c resource.c rozhttp.c\n')
edit('content/fetch.c', '#include "content/fetchers/data.h"\n',
     '#include "content/fetchers/data.h"\n#include "content/fetchers/rozhttp.h"\n')
edit('content/fetch.c', '\tret = fetch_data_register();\n',
     '\tret = fetch_rozhttp_register();\n\tif (ret != NSERROR_OK) {\n\t\treturn ret;\n\t}\n\n\tret = fetch_data_register();\n')

# ছবি: JPEG/PNG stb_image দিয়ে
shutil.copy(os.path.join(here, 'stbimg.c'), os.path.join(ns, 'content/handlers/image/stbimg.c'))
shutil.copy(os.path.join(here, 'stbimg.h'), os.path.join(ns, 'content/handlers/image/stbimg.h'))
edit('content/handlers/image/Makefile', 'S_IMAGE_YES := image.c image_cache.c\n',
     'S_IMAGE_YES := image.c image_cache.c stbimg.c\n')
edit('content/handlers/image/image.c', '#include "image/jpeg.h"\n',
     '#include "image/jpeg.h"\n#include "image/stbimg.h"\n')
edit('content/handlers/image/image.c', '#ifdef WITH_JPEG\n\terror = nsjpeg_init();',
     'error = stbimg_init();\n\tif (error != NSERROR_OK)\n\t\treturn error;\n\n#ifdef WITH_JPEG\n\terror = nsjpeg_init();')

# কী: rozos surface ছাপা অক্ষর 0x40000000 | ucs4 হিসেবে পাঠায়
edit('frontends/framebuffer/fbtk/event.c',
     'fbtk_keycode_to_ucs4(int code, fbtk_modifier_type mods)\n{\n\tint ucs4 = -1;\n',
     'fbtk_keycode_to_ucs4(int code, fbtk_modifier_type mods)\n{\n\tint ucs4 = -1;\n\n'
     '\tif (code & 0x40000000)\t/* rozOS: অক্ষর সরাসরি */\n\t\treturn code & 0x1FFFFF;\n')
edit('frontends/framebuffer/gui.c', '#include <stdlib.h>\n#include <nsutils/time.h>\n',
     '#include <stdlib.h>\n#include <stdio.h>\n#include <unistd.h>\n#include <nsutils/time.h>\n')
# rozOS-এ সাধারণ ফাইলের mmap নেই — file: fetcher read() দিয়ে পড়ুক
edit('utils/config.h', '#define HAVE_MMAP\n#if (defined(_WIN32) || ',
     '#define HAVE_MMAP\n#if (defined(__rozos__) || defined(_WIN32) || ')
# কী: F5 = আবার লোড, Alt+← / Alt+→ (surface পাঠায় F13/F14) = পেছনে / সামনে
edit('frontends/framebuffer/gui.c', '\t\tcase NSFB_KEY_PAGEUP:\n\t\t\tif (browser_window_key_press(gw->bw,\n\t\t\t\t\tNS_KEY_PAGE_UP) == false)',
     '\t\tcase NSFB_KEY_F5:\t/* rozOS */\n\t\t\tbrowser_window_reload(gw->bw, true);\n\t\t\tbreak;\n\n'
     '\t\tcase NSFB_KEY_F13:\t/* rozOS: Alt+Left */\n\t\t\tif (browser_window_back_available(gw->bw))\n'
     '\t\t\t\tbrowser_window_history_back(gw->bw, false);\n\t\t\tbreak;\n\n'
     '\t\tcase NSFB_KEY_F14:\t/* rozOS: Alt+Right */\n\t\t\tif (browser_window_forward_available(gw->bw))\n'
     '\t\t\t\tbrowser_window_history_forward(gw->bw, false);\n\t\t\tbreak;\n\n'
     '\t\tcase NSFB_KEY_PAGEUP:\n\t\t\tif (browser_window_key_press(gw->bw,\n\t\t\t\t\tNS_KEY_PAGE_UP) == false)')
# কমান্ড লাইনে ফাইলের পথ (Files থেকে .html) → file:// URL
edit('frontends/framebuffer/gui.c', '\tif (optind < argc) {\n\t\tfeurl = argv[optind];\n\t}\n',
     '\tif (optind < argc) {\n\t\tfeurl = argv[optind];\n'
     '\t\tif (strstr(feurl, "://") == NULL && strncmp(feurl, "about:", 6) != 0 &&\n'
     '\t\t    access(feurl, R_OK) == 0) {\t/* rozOS: ফাইল → file:// */\n'
     '\t\t\tstatic char rozfu[4096 + 8];\n'
     '\t\t\tchar rp[4096];\n'
     '\t\t\tif (realpath(feurl, rp) != NULL) {\n'
     '\t\t\t\tsnprintf(rozfu, sizeof(rozfu), "file://%s", rp);\n'
     '\t\t\t\tfeurl = rozfu;\n'
     '\t\t\t}\n'
     '\t\t}\n'
     '\t}\n')
# ধাপ ৩৩ঝ: বাংলা লেখা — বাংলা অক্ষরের লেখা librozgfx-এ (shaping + যুক্তাক্ষর + Noto Sans Bengali)
shutil.copy(os.path.join(here, 'rozbn_font.c'), os.path.join(ns, 'frontends/framebuffer/rozbn_font.c'))
shutil.copy(os.path.join(here, 'rozbn_font.h'), os.path.join(ns, 'frontends/framebuffer/rozbn_font.h'))
edit('frontends/framebuffer/Makefile', 'S_FRONTEND += font_$(NETSURF_FB_FONTLIB).c\n',
     'S_FRONTEND += font_$(NETSURF_FB_FONTLIB).c rozbn_font.c\n')
edit('frontends/framebuffer/font_freetype.c', '#include "framebuffer/findfile.h"\n',
     '#include "framebuffer/findfile.h"\n#include "framebuffer/rozbn_font.h"\n')
edit('frontends/framebuffer/font_freetype.c',
     '        FT_Glyph glyph;\n\n        *width = 0;\n',
     '        FT_Glyph glyph;\n\n        if (rozbn_complex(string, length))\t/* rozOS: বাংলা */\n'
     '                return rozbn_width(fstyle, string, length, width);\n        *width = 0;\n')
edit('frontends/framebuffer/font_freetype.c',
     '        int prev_x = 0;\n\n        *actual_x = 0;\n',
     '        int prev_x = 0;\n\n        if (rozbn_complex(string, length))\t/* rozOS: বাংলা */\n'
     '                return rozbn_position(fstyle, string, length, x, char_offset, actual_x);\n        *actual_x = 0;\n')
edit('frontends/framebuffer/font_freetype.c',
     '        FT_Glyph glyph;\n\n        *actual_x = 0;\n        while (nxtchr < length) {\n                ucs4 = utf8_to_ucs4(string + nxtchr, length - nxtchr);\n\n                glyph = fb_getglyph(fstyle, ucs4);\n                if (glyph == NULL)\n                        continue;\n\n                if (ucs4 == 0x20) {',
     '        FT_Glyph glyph;\n\n        if (rozbn_complex(string, length))\t/* rozOS: বাংলা */\n'
     '                return rozbn_split(fstyle, string, length, x, char_offset, actual_x);\n'
     '        *actual_x = 0;\n        while (nxtchr < length) {\n                ucs4 = utf8_to_ucs4(string + nxtchr, length - nxtchr);\n\n                glyph = fb_getglyph(fstyle, ucs4);\n                if (glyph == NULL)\n                        continue;\n\n                if (ucs4 == 0x20) {')
edit('frontends/framebuffer/framebuffer.c',
     '\tFT_BitmapGlyph bglyph;\n\tnsfb_bbox_t loc;\n\n\twhile (nxtchr < length) {',
     '\tFT_BitmapGlyph bglyph;\n\tnsfb_bbox_t loc;\n\n'
     '\tif (rozbn_complex(text, length))\t/* rozOS: বাংলা — shaping সহ */\n'
     '\t\treturn rozbn_plot(nsfb, fstyle, x, y, text, length);\n\n\twhile (nxtchr < length) {')
edit('frontends/framebuffer/framebuffer.c', '#include "framebuffer/font.h"\n',
     '#include "framebuffer/font.h"\n#include "framebuffer/rozbn_font.h"\n')
# ধাপ ৩৩ঝ: JavaScript ডিফল্টে চালু (বন্ধ: ~/.netsurf/Choices-এ enable_javascript:0)
edit('desktop/options.h', 'NSOPTION_BOOL(enable_javascript, false)', 'NSOPTION_BOOL(enable_javascript, true)')
print('patch-netsurf: ঠিক আছে')
