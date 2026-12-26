#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — NetSurf ওয়েব ব্রাউজার (https://www.netsurf-browser.org, GPL-2.0) থেকে rozpkg প্যাকেজ
# "netsurf" (ধাপ ৩৩ক)
#
#   CROSS= ./ports/packages/build-netsurf.sh      (রিপোর মূল থেকে; আগে make CROSS=)
#   হোস্টে লাগে: git, pkg-config, gperf, perl, python3, libpng-dev (NetSurf-এর ছবি-রূপান্তর টুল)
#
# কী কী:
#   - NetSurf-এর নিজের লাইব্রেরি (libwapcaplet, libparserutils, libhubbub, libdom, libcss, libnsgif,
#     libnsbmp, libutf8proc, libnsutils, libnspsl, libnslog, libsvgtiny, libnsfb) আর expat —
#     সব GitHub-এর netsurf-browser মিরর থেকে, নির্দিষ্ট commit-এ
#   - framebuffer frontend; libnsfb-এ নতুন "rozos" surface (ports/netsurf/rozos-surface.c) —
#     rozwm-এর জানালা, কিবোর্ড, মাউস, চাকা, মাপ বদলানো
#   - http/https: curl নয় — নিজের fetcher (ports/netsurf/fetch_rozhttp.c) librozhttp দিয়ে
#     (Mbed TLS: TLS 1.3/1.2, gzip)। প্যাকেজের ভেতরের librozhttp-এর কপি Mbed TLS threading চালু
#     করে বানানো (একসাথে কয়েকটা থ্রেডে নামানো) — rozOS-এর মূল librozhttp বদলায় না
#   - JPEG/PNG: libjpeg/libpng নয় — librozgfx-এর stb_image (ports/netsurf/stbimg.c); GIF, BMP,
#     ICO, SVG NetSurf-এর নিজের
#   - JavaScript নেই (Duktape বন্ধ)
# ফল: /usr/bin/netsurf, /usr/share/netsurf (resource), Start মেনু, help netsurf, আইকন।
set -euo pipefail

VERSION=3.12.0
PKGREL=3                 # ধাপ ৩৩ঝ: JavaScript (Duktape) আর বাংলা লেখা (shaping); ধাপ ৩৩গ: User-Agent "NetSurf/..." (Anubis-এর মতো bot-চেক পার হয়), লগ শুধু ERROR
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}
SRC=ports/packages/src/netsurf
WORK=build/packages/netsurf
PORT=ports/netsurf
GH=https://github.com/netsurf-browser

# নির্দিষ্ট commit (একই সোর্স → একই ফল)
REPOS="
buildsystem b38fe7146aa3af08881ba9d6817f19ee7abe4a86
libwapcaplet 74e49210e9c56381c1e60aea309dc80074a54ede
libparserutils c9971265064b194505c6cd398dbdef8788725de7
libhubbub 68989e60c786f1ee490db95c44769c368d135262
libdom e4150b65e4e77d6e028912c5cdae084b3a564c93
libcss 0c4f51901a152ae551987aabdb7881c4f55cdc08
libnsgif b9e3b0aadce374cce45c34feb55ad73a3381ff98
libnsbmp 3406e7e0bfb5a8edc73af1cd4ae39553907514fb
libutf8proc 0d22740b0de2636307cb95c928b244263ed17caa
libnsutils 4f0b88241304d97e10c363b81f3cf959404da82b
libnspsl fb372b56cc83b81143c677fee526c91c399596ae
libnslog 6c3445f5e78cc13f4f524b66a4092936e77ef534
libsvgtiny 848424e7328eb5bf1c96783250d322bc3edf1d57
libnsfb a287525eeafa4b9e721822670e1e03eeeef6b31c
netsurf 10bf37189c3aa00350c0705031822d43f14f5499
nsgenbind bfd1f0ed6c27ffdd813c70ef919eec17d3439a38
"
EXPAT_TAG=R_2_7_3
EXPAT_COMMIT=4575e52f83e0d6d7bd24939eab8952bbc7bc358f
WEBP_TAG=v1.6.0                                   # ধাপ ৩৩ঝ: WebP ছবি (শুধু decoder)
WEBP_COMMIT=4fa21912338357f89e4fd51cf2368325b59e9bd9

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/libm.a build/libc/crt0.o build/zlib/libz.a build/userland/lib/librozgfx.a \
         ports/mbedtls/src/include/mbedtls/ssl.h ports/freetype/src/include/ft2build.h; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc" >&2; exit 1; }
for t in git pkg-config gperf perl python3 bison flex; do   # ধাপ ৩৩ঝ: bison/flex — nsgenbind (JavaScript)
    command -v $t >/dev/null || { echo "$t নেই — sudo apt install $t" >&2; exit 1; }
done
pkg-config --exists libpng || { echo "libpng-dev নেই — sudo apt install libpng-dev" >&2; exit 1; }

# ---------- সোর্স ----------
mkdir -p "$SRC"
fetch() {    # নাম commit url [branch]
    local d="$SRC/$1"
    if [ ! -f "$d/.rozos-commit" ] || [ "$(cat "$d/.rozos-commit")" != "$2" ]; then
        echo "  FETCH   $1"
        rm -rf "${SRC:?}/${1:?}"
        if [ -n "${4:-}" ]; then git -c advice.detachedHead=false clone -q --depth 1 --branch "$4" "$3" "$d"
        else git clone -q "$3" "$d" && git -C "$d" -c advice.detachedHead=false checkout -q "$2"; fi
        [ "$(git -C "$d" rev-parse HEAD)" = "$2" ] || { echo "$1: commit মেলেনি" >&2; exit 1; }
        echo "$2" > "$d/.rozos-commit"
    fi
}
while read -r name commit; do
    [ -n "$name" ] && fetch "$name" "$commit" "$GH/$name.git"
done <<< "$REPOS"
fetch expat "$EXPAT_COMMIT" https://github.com/libexpat/libexpat.git "$EXPAT_TAG"
fetch libwebp "$WEBP_COMMIT" https://github.com/webmproject/libwebp.git "$WEBP_TAG"

TOP=$(pwd)
W="$TOP/$WORK"
ROOT="$W/root"            # লাইব্রেরি আর হেডার (sysroot)
PKG="$W/pkg"              # প্যাকেজের ভেতর
rm -rf "${TOP:?}/${WORK:?}"
mkdir -p "$W/host" "$ROOT/usr/lib/pkgconfig" "$ROOT/usr/include" "$W/obj"

# কাজের কপি (patch সেখানে — src পরিষ্কার থাকে)
for d in libnsfb netsurf; do
    cp -a "$SRC/$d" "$W/$d"
done
python3 "$PORT/patch-netsurf.py" "$W/netsurf" "$W/libnsfb" "$PORT"

# ক্রস-কম্পাইলার মোড়ক: -c/-E/-M হলে rozOS ফ্ল্যাগ, নইলে rozOS-এর মতো static link
GCCINC=$($CC -print-file-name=include)
CFL="-m64 -march=x86-64 -ffreestanding -nostdinc -isystem $GCCINC -I$TOP/libc/include -I$TOP/userland/lib -I$TOP/build/zlib/include \
 -I$TOP/ports/zlib/src -I$ROOT/usr/include $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables \
 -U__linux__ -U__linux -Ulinux -U__gnu_linux__ -D__rozos__ -D_REENTRANT"
cat > "$W/rozcc" <<EOF
#!/bin/sh
for a in "\$@"; do case "\$a" in -c|-E|-S|-M|-MM) exec $CC $CFL "\$@";; esac; done
exec $CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \\
  $TOP/build/libc/crt0.o "\$@" \${ROZCC_LIBS:-} -L$ROOT/usr/lib -L$TOP/build/userland/lib -L$TOP/build/zlib -L$TOP/build/libc -lm -lc -lgcc
EOF
chmod +x "$W/rozcc"
export PKG_CONFIG_LIBDIR="$ROOT/usr/lib/pkgconfig" PKG_CONFIG_SYSROOT_DIR="$ROOT" PKG_CONFIG_PATH=
NSARGS="PREFIX=/usr DESTDIR=$ROOT HOST=x86_64-rozos CC=$W/rozcc AR=ar NSSHARED=$W/host/share/netsurf-buildsystem COMPONENT_TYPE=lib-static"

make -C "$SRC/buildsystem" install PREFIX="$W/host" > "$W/buildsystem.log" 2>&1

# ধাপ ৩৩ঝ: nsgenbind (হোস্টের টুল) — WebIDL থেকে JavaScript (Duktape)-এর DOM bindings বানায়
echo "  HOSTCC  nsgenbind"
rm -rf "$W/nsgenbind" && cp -a "$SRC/nsgenbind" "$W/nsgenbind"
make -C "$W/nsgenbind" install PREFIX="$W/host" NSSHARED="$W/host/share/netsurf-buildsystem" > "$W/nsgenbind.log" 2>&1 \
    || { tail -20 "$W/nsgenbind.log"; exit 1; }
export PATH="$W/host/bin:$PATH"

# ---------- ধাপ ৩৩ঝ: libwebp (decoder) — আজকের অনেক সাইটের ছবি WebP ----------
echo "  CC      libwebp (decoder)"
mkdir -p "$W/webp" "$ROOT/usr/include/webp"
for f in "$SRC"/libwebp/src/dec/*.c "$SRC"/libwebp/src/dsp/*.c "$SRC"/libwebp/src/utils/*.c; do
    case "$f" in *_enc*.c|*/dsp/cost*.c|*/dsp/ssim*.c|*/utils/huffman_encode*.c|*/utils/bit_writer*.c|*/utils/quant_levels_utils.c) continue;; esac
    o="$W/webp/$(basename "$(dirname "$f")")_$(basename "$f" .c).o"
    "$W/rozcc" -O2 -w -I"$SRC/libwebp" -I"$SRC/libwebp/src" -DWEBP_USE_THREAD=0 -c "$f" -o "$o" &
    [ "$(jobs -r | wc -l)" -ge "$JOBS" ] && wait -n
done
wait
ar rcs "$ROOT/usr/lib/libwebp.a" "$W"/webp/*.o
cp "$SRC"/libwebp/src/webp/decode.h "$SRC"/libwebp/src/webp/types.h "$SRC"/libwebp/src/webp/mux_types.h "$ROOT/usr/include/webp/"
printf 'prefix=/usr\nincludedir=${prefix}/include\nlibdir=${prefix}/lib\nName: libwebp\nVersion: 1.6.0\nDescription: WebP decoder\nLibs: -L${libdir} -lwebp\nCflags: -I${includedir}\n' \
    > "$ROOT/usr/lib/pkgconfig/libwebp.pc"

# ---------- expat (libdom-এর XML, SVG-র জন্য) ----------
echo "  CC      expat"
mkdir -p "$W/expat"
cat > "$W/expat/expat_config.h" <<'EOF'
/* rozOS-এর জন্য হাতে লেখা expat_config.h */
#define BYTEORDER 1234
#define HAVE_GETRANDOM 1
#define HAVE_SYS_RANDOM_H 1
#define HAVE_MEMMOVE 1
#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_UNISTD_H 1
#define HAVE_FCNTL_H 1
#define XML_CONTEXT_BYTES 1024
#define XML_DTD 1
#define XML_GE 1
#define XML_NS 1
#define XML_DEV_URANDOM 1
#define PACKAGE_NAME "expat"
EOF
E="$SRC/expat/expat/lib"
for f in xmlparse xmlrole xmltok; do
    "$W/rozcc" -O2 -DHAVE_EXPAT_CONFIG_H -I"$W/expat" -I"$E" -c "$E/$f.c" -o "$W/expat/$f.o"
done
ar rcs "$ROOT/usr/lib/libexpat.a" "$W"/expat/*.o
cp "$E/expat.h" "$E/expat_external.h" "$ROOT/usr/include/"
printf 'prefix=/usr\nlibdir=${prefix}/lib\nincludedir=${prefix}/include\nName: expat\nVersion: 2.7.3\nDescription: expat\nLibs: -L${libdir} -lexpat\nCflags: -I${includedir}\n' \
    > "$ROOT/usr/lib/pkgconfig/expat.pc"

# ---------- NetSurf-এর লাইব্রেরি ----------
for l in libwapcaplet libparserutils libhubbub libdom libcss libnsgif libnsbmp libutf8proc libnsutils libnspsl \
         libnslog libsvgtiny libnsfb; do
    echo "  MAKE    $l"
    d="$SRC/$l"; [ "$l" = libnsfb ] && d="$W/libnsfb"
    make -C "$d" install $NSARGS WITH_EXPAT_BINDING=yes BUILDDIR="$W/obj/$l" -j"$JOBS" > "$W/$l.log" 2>&1 \
        || { grep -E "error|Error" "$W/$l.log" | head -20; exit 1; }
done
cp "$ROOT/usr/include/libutf8proc/utf8proc.h" "$ROOT/usr/include/"     # NetSurf <utf8proc.h> চায়
ar rcs "$ROOT/usr/lib/libiconv.a"          # iconv rozlibc-এর ভেতরেই — NetSurf -liconv চায়, খালি লাইব্রেরি

# ---------- প্যাকেজের নিজের librozhttp (Mbed TLS threading সহ) ----------
echo "  CC      librozhttp (Mbed TLS threading)"
mkdir -p "$W/tls/cfg" "$W/tls/obj"
sed 's|#undef MBEDTLS_THREADING_C|#define MBEDTLS_THREADING_C\n#define MBEDTLS_THREADING_PTHREAD   /* NetSurf: কয়েক থ্রেডে একসাথে */|' \
    ports/mbedtls/rozos-mbedtls-user.h > "$W/tls/cfg/rozos-mbedtls-user.h"
grep -q "define MBEDTLS_THREADING_PTHREAD" "$W/tls/cfg/rozos-mbedtls-user.h" || { echo "mbedtls threading বসানো গেল না" >&2; exit 1; }
MB=$TOP/ports/mbedtls/src
MBFL=(-O2 -w -I"$W/tls/cfg" -I"$MB/include" -I"$MB/library" '-DMBEDTLS_USER_CONFIG_FILE="rozos-mbedtls-user.h"')
for f in "$MB"/library/*.c ports/mbedtls/rozos-entropy.c; do
    "$W/rozcc" "${MBFL[@]}" -c "$f" -o "$W/tls/obj/$(basename "$f" .c).o" &
    while [ "$(jobs -r | wc -l)" -ge "$JOBS" ]; do wait -n; done
done
wait
# rozhttp.c-র কপি: ব্রাউজারের User-Agent, আর TLS-এর প্রথম প্রস্তুতি mutex-এ (কয়েক থ্রেড একসাথে ডাকলে)
# ধাপ ৩৩গ: "Mozilla" ছাড়া — অনেক সাইটের bot-চেক (Anubis ইত্যাদি) "Mozilla" দেখলেই JavaScript-ধাঁধা দেয়
sed -e 's|User-Agent: rozOS-rozhttp/1.0|User-Agent: NetSurf/3.12 (rozOS; x86_64)|' \
    -e 's|^static int tls_global_init(void)$|static int tls_global_init(void);\nstatic int tls_global_init_unlocked(void)|' \
    userland/lib/rozhttp.c > "$W/tls/rozhttp.c"
cat >> "$W/tls/rozhttp.c" <<'EOF'

/* rozOS NetSurf প্যাকেজ: TLS প্রস্তুতি একবারে একটা থ্রেড */
#include <pthread.h>
static pthread_mutex_t rozns_tls_mu = PTHREAD_MUTEX_INITIALIZER;
static int tls_global_init(void)
{
    int r;
    pthread_mutex_lock(&rozns_tls_mu);
    r = tls_global_init_unlocked();
    pthread_mutex_unlock(&rozns_tls_mu);
    return r;
}
EOF
grep -q "tls_global_init_unlocked(void)$" "$W/tls/rozhttp.c" && grep -q "User-Agent: NetSurf/3.12" "$W/tls/rozhttp.c" \
    || { echo "rozhttp.c-র কপি বদলানো গেল না" >&2; exit 1; }
"$W/rozcc" -std=gnu99 -O2 -DROZOS_HAVE_MBEDTLS -DROZOS_HAVE_ZLIB -I"$W/tls/cfg" -I"$MB/include" \
    '-DMBEDTLS_USER_CONFIG_FILE="rozos-mbedtls-user.h"' -I"$TOP/build/zlib/include" -I"$TOP/ports/zlib/src" \
    -I"$TOP/userland/lib" -c "$W/tls/rozhttp.c" -o "$W/tls/obj/rozhttp.o"
ar rcs "$ROOT/usr/lib/librozhttp-ns.a" "$W"/tls/obj/*.o

# ---------- FreeType-এর cache অংশ (librozgfx-এ নেই) ----------
echo "  CC      freetype cache"
"$W/rozcc" -O2 -w -DFT2_BUILD_LIBRARY -Iports/freetype/rozos -Iports/freetype/src/include \
    -c ports/freetype/src/src/cache/ftcache.c -o "$W/ftcache.o"
ar rcs "$ROOT/usr/lib/libftcache.a" "$W/ftcache.o"
mkdir -p "$ROOT/usr/include/freetype2"
cp -r ports/freetype/src/include/. "$ROOT/usr/include/freetype2/"
printf 'prefix=/usr\nincludedir=${prefix}/include\nName: freetype2\nVersion: 26.1.20\nDescription: FreeType (librozgfx)\nLibs: -lftcache\nCflags: -I${includedir}/freetype2\n' \
    > "$ROOT/usr/lib/pkgconfig/freetype2.pc"

# ---------- NetSurf ----------
cat > "$W/netsurf/Makefile.config" <<'EOF'
# rozOS (ধাপ ৩৩ক)
override NETSURF_USE_CURL := NO
override NETSURF_USE_OPENSSL := NO
override NETSURF_USE_JPEG := NO
override NETSURF_USE_JPEGXL := NO
override NETSURF_USE_PNG := NO
override NETSURF_USE_WEBP := YES
override NETSURF_USE_DUKTAPE := YES
# ধাপ ৩৩ঝ: JavaScript (Duktape 2, ES5.1 + কিছু ES2015) — NetSurf-এর নিজের DOM bindings
override NETSURF_USE_HARU_PDF := NO
override NETSURF_USE_ROSPRITE := NO
override NETSURF_USE_RSVG := NO
override NETSURF_USE_NSSVG := YES
override NETSURF_USE_BMP := YES
override NETSURF_USE_GIF := YES
override NETSURF_USE_NSPSL := YES
override NETSURF_USE_NSLOG := YES
override NETSURF_USE_UTF8PROC := YES
override NETSURF_USE_LIBICONV_PLUG := NO
override NETSURF_USE_VIDEO := NO
override NETSURF_FB_FRONTEND := rozos
override NETSURF_FB_FONTLIB := freetype
override NETSURF_FB_FONTPATH := /usr/share/fonts
override NETSURF_FB_FONT_SANS_SERIF := NotoSans.ttf
override NETSURF_FB_FONT_SANS_SERIF_BOLD := Inter-Bold.ttf
override NETSURF_FB_FONT_SANS_SERIF_ITALIC := Inter-Italic.ttf
override NETSURF_FB_FONT_SANS_SERIF_ITALIC_BOLD := Inter-Bold.ttf
override NETSURF_FB_FONT_SERIF := NotoSerif.ttf
override NETSURF_FB_FONT_SERIF_BOLD := SourceSerif4.ttf
override NETSURF_FB_FONT_MONOSPACE := DejaVuSansMono.ttf
override NETSURF_FB_FONT_MONOSPACE_BOLD := JetBrainsMono-Bold.ttf
override NETSURF_FB_FONT_CURSIVE := NotoSans.ttf
override NETSURF_FB_FONT_FANTASY := NotoSans.ttf
override NETSURF_FB_RESPATH := /usr/share/netsurf
override NETSURF_FRAMEBUFFER_RESOURCES := /usr/share/netsurf
override NETSURF_HOMEPAGE := about:welcome
# ধাপ ৩৩গ: বন্ধ করার সময় "leaked strings" WARN ইত্যাদি কনসোলে না আসে — শুধু ভুল (-v দিলে সব)
override NETSURF_BUILTIN_LOG_FILTER := "level:ERROR"
# rozlibc-এ strndup, strcasestr, strchrnul, strptime সব আছে (নতুন glibc-এর মতো)
CFLAGS += -DNS_NEW_GLIBC
EOF
echo "  MAKE    NetSurf ($JOBS jobs — কয়েক মিনিট)"
( cd "$W/netsurf" && ROZCC_LIBS="-Wl,--start-group -lrozhttp-ns -lftcache -lrozgfx -lz -lc -lm -Wl,--end-group" make TARGET=framebuffer HOST=x86_64-rozos CC="$W/rozcc" BUILD_CC=gcc HOST_CC=gcc \
    NSSHARED="$W/host/share/netsurf-buildsystem" PREFIX=/usr WARNFLAGS=-w -j"$JOBS" \
    > "$W/netsurf.log" 2>&1 ) || { grep -E "error|Error|undefined" "$W/netsurf.log" | head -40; exit 1; }
ls -la "$W/netsurf/nsfb"

# ---------- প্যাকেজ "netsurf" ----------
rm -rf "${W:?}/pkg"
mkdir -p "$PKG/usr/bin" "$PKG/usr/share/netsurf" "$PKG/usr/share/apps" "$PKG/usr/share/help" "$PKG/usr/share/icons" \
         "$PKG/usr/share/doc/netsurf"
cp "$W/netsurf/nsfb" "$PKG/usr/bin/netsurf"
"$STRIP" "$PKG/usr/bin/netsurf"
R="$W/netsurf/frontends/framebuffer/res"
for f in adblock.css credits.html default.css internal.css licence.html netsurf.png quirks.css welcome.html; do
    cp "$R/$f" "$PKG/usr/share/netsurf/"
done
cp "$R/en/Messages" "$PKG/usr/share/netsurf/Messages"
cat > "$PKG/usr/share/netsurf/Choices" <<'EOF'
homepage_url:about:welcome
window_width:1100
window_height:740
search_url_bar:1
EOF
cp "$PORT/netsurf.app" "$PKG/usr/share/apps/netsurf.app"
cp "$PORT/netsurf-help.txt" "$PKG/usr/share/help/netsurf.txt"
cp "$PORT/netsurf.png" "$PKG/usr/share/icons/netsurf.png"
cp "$W/netsurf/COPYING" "$PKG/usr/share/doc/netsurf/COPYING"
cp "$SRC/libwebp/COPYING" "$PKG/usr/share/doc/netsurf/COPYING.libwebp"      # ধাপ ৩৩ঝ
cat > "$PKG/usr/share/doc/netsurf/README.rozos" <<TXT
NetSurf $VERSION for rozOS (GPL-2.0, https://www.netsurf-browser.org) — source: $GH/netsurf
(commit $(echo "$REPOS" | awk '$1=="netsurf"{print $2}')), framebuffer frontend with a rozOS window
surface, https through librozhttp (Mbed TLS), JPEG/PNG through stb_image, WebP through libwebp $WEBP_TAG
(BSD-3-Clause, $WEBP_COMMIT), JavaScript with NetSurf's Duktape (MIT), Bengali text through librozgfx.
Build: ports/packages/build-netsurf.sh in the rozOS sources. Help: help netsurf
TXT
MKPKG_GZ=1 ports/packages/mkpkg.sh netsurf "$VERSION-$PKGREL" "$PKG" \
    "NetSurf $VERSION - web browser: HTML, CSS, pictures (SVG, WebP), HTTPS (TLS 1.3), forms, simple JavaScript, Bengali text"
