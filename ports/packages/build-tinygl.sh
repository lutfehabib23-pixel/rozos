#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — TinyGL (C-Chads/tinygl, Fabrice Bellard-এর TinyGL থেকে; zlib-ধরনের লাইসেন্স) থেকে
# rozpkg প্যাকেজ "tinygl" (ধাপ ৩৭জ): SDL প্রোগ্রামের জন্য OpenGL 1.x, পুরোটা CPU-তে আঁকা।
#
#   CROSS= ./ports/packages/build-sdl3.sh      (আগে — glgears-এর জন্য libSDL3.a/libSDL2.a লাগে)
#   CROSS= ./ports/packages/build-tinygl.sh    (rozOS রিপোর মূল ডিরেক্টরি থেকে; আগে make CROSS=)
#
# TinyGL-এর মূল সোর্স বদলানো হয় না — কাজের কপিতে:
#   - GL/gl.h-এ #include "gl_rozos.h" (TinyGL-এ যা নেই: glOrtho, glDrawElements, glTexSubImage2D …)
#   - api.c-র glTexImage2D → tgl_glTexImage2D_raw (আসলটা rozgl_compat.c: RGBA/BGR/… নেয়)
#   - msghandling.c-র tgl_warning → tgl_warning_orig (rozgl.c-রটা একই বার্তা বারবার ছাপে না)
#   - init.c + rozgl.c একই অবজেক্টে (rozgl_init.c) — যেকোনো gl… ডাকলেই জানালার জোড়া লিংক হয়
#   - rozgl_procs.c বিল্ডে তৈরি: সব gl…/glu… নামের তালিকা (SDL_GL_GetProcAddress)
# ফল: libGL.a, GL/gl.h + glu.h + gl_rozos.h + rozgl.h, gl.pc, glgears (SDL3) আর glgears2 (SDL2)।
# rozOS-এ:  gcc game.c -lSDL3 -lGL -lrozgfx -lm -o game
set -euo pipefail

VERSION=1.0
COMMIT=36a7987e7bebfda19615ea33341b1cc0ff9c3b13          # C-Chads/tinygl main, 2023-11-04
URL=https://github.com/C-Chads/tinygl.git
PKGVER=$VERSION-2                # ধাপ ৪০ক: help opengl-এ Mesa-র কথা। আগে: $VERSION-1
SRC=ports/packages/src/tinygl-$VERSION
WORK=build/packages/tinygl
SDLROOT=build/packages/sdl3/root
CC=${CC:-${CROSS-x86_64-elf-}gcc}
AR=${AR:-ar}
STRIP=${STRIP:-strip}
NM=${NM:-nm}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/libm.a build/libc/crt0.o build/userland/lib/librozgfx.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
for f in "$SDLROOT/usr/lib/libSDL3.a" "$SDLROOT/usr/lib/libSDL2.a"; do
    [ -f "$f" ] || { echo "আগে CROSS= ./ports/packages/build-sdl3.sh চালান ($f লাগে)" >&2; exit 1; }
done
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc (যেমন: CROSS= $0)" >&2; exit 1; }

# ---------- সোর্স (নির্দিষ্ট commit) ----------
if [ ! -f "$SRC/.rozos-commit" ] || [ "$(cat "$SRC/.rozos-commit")" != "$COMMIT" ]; then
    echo "  FETCH   $URL ($COMMIT)"
    rm -rf "$SRC"
    git -c advice.detachedHead=false clone -q "$URL" "$SRC"
    git -C "$SRC" -c advice.detachedHead=false checkout -q "$COMMIT"
    got=$(git -C "$SRC" rev-parse HEAD)
    [ "$got" = "$COMMIT" ] || { echo "commit মেলেনি: পাওয়া $got, আশা $COMMIT — থামানো হলো" >&2; rm -rf "$SRC"; exit 1; }
    echo "$COMMIT" > "$SRC/.rozos-commit"
fi

# ---------- কাজের কপি ----------
rm -rf "$WORK" && mkdir -p "$WORK"
W="$WORK/tinygl"
mkdir -p "$W"
cp -r "$SRC/src" "$SRC/include" "$W/"
cp ports/tinygl/gl_rozos.h ports/tinygl/GL/glu.h "$W/include/GL/"
sed -i 's|^void glInit(void \*zbuffer);|#include "gl_rozos.h"\n&|' "$W/include/GL/gl.h"
grep -q '#include "gl_rozos.h"' "$W/include/GL/gl.h" || { echo "gl.h-এ gl_rozos.h বসানো গেল না" >&2; exit 1; }
cp ports/tinygl/rozgl.h ports/tinygl/rozgl_compat.c ports/tinygl/glu.c "$W/src/"
cp ports/tinygl/rozgl.c "$W/src/rozgl_glue.inc"
printf '/* rozOS: init.c + জানালার জোড়া একই অবজেক্টে */\n#include "init.c"\n#include "rozgl_glue.inc"\n' > "$W/src/rozgl_init.c"

BASEFLAGS="-O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables \
 -U__linux__ -U__linux -Ulinux -U__gnu_linux__ -D__rozos__ -D_REENTRANT"
GLFLAGS="-std=gnu99 $BASEFLAGS -I$W/include -I$W/src -DNDEBUG -w"

mkdir -p "$WORK/obj"
echo "  CC      TinyGL"
for f in "$W"/src/*.c; do
    b=$(basename "$f" .c)
    [ "$b" = init ] && continue          # rozgl_init.c-র ভেতরে
    ex=""
    [ "$b" = api ] && ex="-DglTexImage2D=tgl_glTexImage2D_raw"
    [ "$b" = msghandling ] && ex="-Dtgl_warning=tgl_warning_orig"
    echo "$CC $GLFLAGS $ex -c $f -o $WORK/obj/$b.o"
done | xargs -P "$JOBS" -I{} sh -c '{} || { echo "FAILED: {}" >&2; exit 255; }'

# SDL_GL_GetProcAddress-এর তালিকা
$NM -g --defined-only "$WORK"/obj/*.o | awk '$2=="T"{print $3}' | grep -E '^glu?[A-Z]' \
    | grep -vx 'glInit\|glClose\|glInitTextures\|glDebug' | sort -u > "$WORK/procs.txt"
{
    echo '/* বিল্ডে তৈরি (build-tinygl.sh) — SDL_GL_GetProcAddress-এর তালিকা */'
    echo 'struct rozgl_proc_entry { const char *name; void *fn; };'
    sed 's/.*/extern void &(void);/' "$WORK/procs.txt"
    echo 'const struct rozgl_proc_entry rozgl_procs[] = {'
    sed 's/.*/    { "&", (void *)& },/' "$WORK/procs.txt"
    echo '    { 0, 0 }'
    echo '};'
} > "$W/src/rozgl_procs.c"
$CC $GLFLAGS -c "$W/src/rozgl_procs.c" -o "$WORK/obj/rozgl_procs.o"
for s in glOrtho glDrawElements glTexSubImage2D gluPerspective glBegin; do
    grep -qx "$s" "$WORK/procs.txt" || { echo "$s তালিকায় নেই — থামানো হলো" >&2; exit 1; }
done

ROOT="$WORK/root"
mkdir -p "$ROOT/usr/lib/pkgconfig" "$ROOT/usr/include/GL" "$ROOT/usr/bin" "$ROOT/usr/src/tinygl" \
         "$ROOT/usr/share/doc/tinygl" "$ROOT/usr/share/help"
$AR rcs "$ROOT/usr/lib/libGL.a" "$WORK"/obj/*.o
"$STRIP" --strip-debug "$ROOT/usr/lib/libGL.a"
echo "  AR      libGL.a ($(wc -l < "$WORK/procs.txt") GL/GLU functions)"
cp "$W/include/GL/gl.h" "$W/include/GL/glu.h" "$W/include/GL/gl_rozos.h" ports/tinygl/rozgl.h "$ROOT/usr/include/GL/"

# ---------- glgears (SDL3) আর glgears2 (SDL2) ----------
LINK() {   # LINK OUT OBJ... — rozOS-এর স্ট্যাটিক প্রোগ্রাম
    local out=$1; shift
    $CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
        build/libc/crt0.o "$@" build/userland/lib/librozgfx.a build/libc/libm.a build/libc/libc.a -lgcc -o "$out"
    "$STRIP" "$out"
}
echo "  CC      glgears glgears2"
$CC -std=gnu11 $BASEFLAGS -I$SDLROOT/usr/include -w -c ports/tinygl/glgears.c -o "$WORK/glgears.o"
LINK "$ROOT/usr/bin/glgears" "$WORK/glgears.o" "$SDLROOT/usr/lib/libSDL3.a" "$ROOT/usr/lib/libGL.a"
$CC -std=gnu11 $BASEFLAGS -DUSE_SDL2 -I$SDLROOT/usr/include/SDL2 -w -c ports/tinygl/glgears.c -o "$WORK/glgears2.o"
LINK "$ROOT/usr/bin/glgears2" "$WORK/glgears2.o" "$SDLROOT/usr/lib/libSDL2.a" "$ROOT/usr/lib/libGL.a"

# ---------- উদাহরণ, help, pkg-config, লাইসেন্স ----------
cp ports/tinygl/glgears.c "$ROOT/usr/src/tinygl/"
cp ports/tinygl/opengl-help.txt "$ROOT/usr/share/help/opengl.txt"
cp "$SRC/LICENSE" "$ROOT/usr/share/doc/tinygl/LICENSE-TinyGL.txt"
cat > "$ROOT/usr/lib/pkgconfig/gl.pc" <<PC
prefix=/usr
libdir=\${prefix}/lib
includedir=\${prefix}/include
Name: gl
Description: OpenGL 1.x for rozOS (TinyGL, software, static)
Version: $VERSION
Libs: -Wl,-u,rozgl_proc -L\${libdir} -lGL -lm
Cflags: -I\${includedir}
PC
cat > "$ROOT/usr/src/tinygl/README" <<TXT
TinyGL $VERSION (C-Chads/tinygl $COMMIT, from Fabrice Bellard's TinyGL) for rozOS
OpenGL 1.x drawn on the CPU - for SDL3/SDL2 programs (SDL_WINDOW_OPENGL) or librozgfx (GL/rozgl.h).
  gcc glgears.c -lSDL3 -lGL -lrozgfx -lm -o glgears
  gcc -DUSE_SDL2 glgears.c -I/usr/include/SDL2 -lSDL2 -lGL -lrozgfx -lm -o glgears2
Altered for rozOS (marked as such): GL/gl.h includes gl_rozos.h; glTexImage2D wrapped; extra functions
in libGL (rozgl_compat.c, glu.c, rozgl.c). Licence: /usr/share/doc/tinygl/LICENSE-TinyGL.txt
Help: help opengl
TXT
MKPKG_GZ=1 ports/packages/mkpkg.sh tinygl "$PKGVER" "$ROOT" \
    "OpenGL 1.x for SDL programs (TinyGL, drawn on the CPU) - libGL, GL/gl.h, GL/glu.h, glgears demo"
