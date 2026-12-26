#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — SDL3 (https://libsdl.org, zlib লাইসেন্স) + sdl2-compat থেকে rozpkg প্যাকেজ "sdl3" (ধাপ ৩২ক)
#
#   CROSS= ./ports/packages/build-sdl3.sh      (rozOS রিপোর মূল ডিরেক্টরি থেকে; আগে make CROSS=)
#
# SDL-এর CMake চালানো হয় না: ports/sdl3/SDL_build_config.h আর rozOS-এর ভিডিও ড্রাইভার
# (ports/sdl3/SDL_rozosvideo.c) একটা কাজের কপিতে বসিয়ে বাছাই করা সোর্স rozlibc-এর বিরুদ্ধে
# কম্পাইল করে libSDL3.a বানায়। তারপর sdl2-compat (SDL2-এর API, ভেতরে SDL3) — rozOS-এ dlopen
# নেই, তাই SDL3-এর প্রতীকগুলোর নাম বদলে (SDL_* → ROZSDL3_*) একই প্রোগ্রামে লিংক হয়
# (ports/sdl3/sdl3_static_table.c)। ফল: libSDL3.a, libSDL2.a, হেডার, sdl3-config/sdl2-config,
# উদাহরণ আর পরীক্ষার প্রোগ্রাম (sdltest, sdl2test)।
# rozOS-এ:  gcc x.c -lSDL3 -lrozgfx -lm -o x     (SDL2-এর প্রোগ্রাম: -lSDL2 -lSDL3 -lrozgfx -lm)
#           tcc-ও চলে (হেডার C99)।
set -euo pipefail

VERSION=3.4.8
COMMIT=d9d5536704d585616d4db3c8ba3c4ff6fc2757e1          # release-3.4.8
URL=https://github.com/libsdl-org/SDL.git
C2VER=2.32.74
C2COMMIT=e4df8a55f20da762290a78c2bbe8f8d89d01486a        # release-2.32.74
C2URL=https://github.com/libsdl-org/sdl2-compat.git
PKGVER=$VERSION-4            # ধাপ ৪০খ: জয়স্টিক/গেমপ্যাড (/dev/jsN), sdlgamepad; আগে: $VERSION-3
# ধাপ ৩৩ঘ: dsp (OSS) অডিও ড্রাইভার — শব্দ; ধাপ ৩৭জ: OpenGL (TinyGL, -lGL); ধাপ ৪০ক: Mesa (OpenGL 2+, -lOSMesa)
# আগে: PKGVER=$VERSION-2
SRC=ports/packages/src/SDL3-$VERSION
C2SRC=ports/packages/src/sdl2-compat-$C2VER
WORK=build/packages/sdl3
CC=${CC:-${CROSS-x86_64-elf-}gcc}
AR=${AR:-ar}
STRIP=${STRIP:-strip}
OBJCOPY=${OBJCOPY:-objcopy}
NM=${NM:-nm}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/libm.a build/libc/crt0.o build/userland/lib/librozgfx.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc (যেমন: CROSS= $0)" >&2; exit 1; }

fetch() {   # fetch DIR URL TAG COMMIT
    local dir=$1 url=$2 tag=$3 commit=$4
    if [ ! -f "$dir/.rozos-commit" ] || [ "$(cat "$dir/.rozos-commit")" != "$commit" ]; then
        echo "  FETCH   $url ($tag)"
        rm -rf "$dir"
        git -c advice.detachedHead=false clone -q --depth 1 --branch "$tag" "$url" "$dir"
        local got; got=$(git -C "$dir" rev-parse HEAD)
        if [ "$got" != "$commit" ]; then
            echo "commit মেলেনি ($dir): পাওয়া $got, আশা $commit — থামানো হলো" >&2
            rm -rf "$dir"; exit 1
        fi
        echo "$commit" > "$dir/.rozos-commit"
    fi
}
fetch "$SRC" "$URL" "release-$VERSION" "$COMMIT"
fetch "$C2SRC" "$C2URL" "release-$C2VER" "$C2COMMIT"

# ---------- কাজের কপি (মূল সোর্স অপরিবর্তিত থাকে) ----------
rm -rf "$WORK" && mkdir -p "$WORK"
W="$WORK/SDL3"
mkdir -p "$W"
cp -r "$SRC/include" "$SRC/src" "$W/"
cp ports/sdl3/SDL_build_config.h "$W/include/build_config/SDL_build_config.h"
mkdir -p "$W/src/video/rozos"
cp ports/sdl3/SDL_rozosvideo.c "$W/src/video/rozos/"
# ধাপ ৪০খ: জয়স্টিক ড্রাইভার "rozos" (/dev/js0..3) — তালিকায় virtual/dummy-র আগে
mkdir -p "$W/src/joystick/rozos"
cp ports/sdl3/SDL_rozosjoystick.c "$W/src/joystick/rozos/"
sed -i 's|^extern SDL_JoystickDriver SDL_DUMMY_JoystickDriver;|extern SDL_JoystickDriver SDL_ROZOS_JoystickDriver;\n&|' "$W/src/joystick/SDL_sysjoystick.h"
sed -i '/^static SDL_JoystickDriver \*SDL_joystick_drivers\[\] = {$/,/^};$/ s|^#ifdef SDL_JOYSTICK_VIRTUAL$|#ifdef SDL_JOYSTICK_ROZOS\n    \&SDL_ROZOS_JoystickDriver,\n#endif\n&|' "$W/src/joystick/SDL_joystick.c"
[ "$(grep -c '&SDL_ROZOS_JoystickDriver' "$W/src/joystick/SDL_joystick.c")" = 1 ] || { echo "SDL_joystick.c-তে জয়স্টিক ড্রাইভার বসানো গেল না" >&2; exit 1; }
# ভিডিও ড্রাইভারের তালিকায় "rozos" (offscreen/dummy-র আগে)
sed -i 's|^extern VideoBootStrap DUMMY_bootstrap;|extern VideoBootStrap ROZOS_bootstrap;\n&|' "$W/src/video/SDL_sysvideo.h"
sed -i 's|^#ifdef SDL_VIDEO_DRIVER_OFFSCREEN$|#ifdef SDL_VIDEO_DRIVER_ROZOS\n    \&ROZOS_bootstrap,\n#endif\n&|' "$W/src/video/SDL_video.c"
# "dummy" অডিও নিজে থেকেই বাছাই হোক (চুপ, আসল গতিতে চলে) — ধাপ ৩৩ঘ থেকে "dsp" (/dev/dsp, OSS)
# তালিকায় আগে, কার্ড থাকলে সেটাই নেয়; কার্ড না থাকলে (QEMU-তে HDA ছাড়া) আগের মতো dummy
sed -i 's|"dummy", "SDL dummy audio driver", DUMMYAUDIO_Init, true|"dummy", "SDL dummy audio driver", DUMMYAUDIO_Init, false|' "$W/src/audio/dummy/SDL_dummyaudio.c"
grep -q 'DUMMYAUDIO_Init, false' "$W/src/audio/dummy/SDL_dummyaudio.c" || { echo "SDL_dummyaudio.c বদলানো গেল না" >&2; exit 1; }
# dynamic API বন্ধ (rozOS-এ dlopen নেই, সব স্ট্যাটিক)
sed -i 's|^// everyone else. This is where we turn on the API|#define SDL_DYNAMIC_API 0 /* rozOS */\n&|' "$W/src/dynapi/SDL_dynapi.h"
grep -q "SDL_DYNAMIC_API 0 /\* rozOS" "$W/src/dynapi/SDL_dynapi.h" || { echo "SDL_dynapi.h বদলানো গেল না" >&2; exit 1; }
grep -q ROZOS_bootstrap "$W/src/video/SDL_video.c" || { echo "SDL_video.c-তে ড্রাইভার বসানো গেল না" >&2; exit 1; }

# rozOS-এর ইউজার-প্রোগ্রামের মতো ফ্ল্যাগ; হোস্ট gcc-র __linux__ মুছে দেওয়া (rozOS Linux নয়)
BASEFLAGS="-O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables \
 -U__linux__ -U__linux -Ulinux -U__gnu_linux__ -D__rozos__ -D_REENTRANT"
SDLFLAGS="-std=gnu11 $BASEFLAGS -I$W/include -I$W/include/build_config -I$W/src -Iuserland/lib \
 -DUSING_GENERATED_CONFIG_H -w"

# ---------- SDL3-এর সোর্স তালিকা ----------
S=$W/src
LIST=()
add() { local f; for f in "$@"; do [ -f "$f" ] && LIST+=("$f"); done; }
add $S/*.c $S/atomic/*.c $S/cpuinfo/*.c $S/events/*.c $S/io/*.c $S/io/generic/*.c $S/libm/*.c \
    $S/stdlib/*.c $S/thread/*.c $S/thread/pthread/*.c $S/time/*.c $S/time/unix/*.c \
    $S/timer/*.c $S/timer/unix/*.c $S/locale/*.c $S/locale/dummy/*.c $S/misc/SDL_url.c $S/misc/dummy/*.c \
    $S/power/*.c $S/process/*.c $S/process/dummy/*.c $S/sensor/*.c $S/sensor/dummy/*.c \
    $S/haptic/*.c $S/haptic/dummy/*.c $S/hidapi/SDL_hidapi.c $S/joystick/*.c $S/joystick/dummy/*.c \
    $S/joystick/virtual/*.c $S/joystick/rozos/*.c $S/loadso/dummy/*.c $S/filesystem/*.c $S/filesystem/unix/*.c \
    $S/filesystem/posix/*.c $S/storage/*.c $S/storage/generic/*.c $S/dialog/SDL_dialog.c \
    $S/dialog/SDL_dialog_utils.c $S/dialog/dummy/*.c $S/tray/*.c $S/tray/dummy/*.c \
    $S/camera/*.c $S/camera/dummy/*.c $S/audio/*.c $S/audio/dummy/*.c $S/audio/disk/*.c $S/audio/dsp/*.c \
    $S/core/SDL_core_unsupported.c $S/core/unix/SDL_gtk.c $S/core/unix/SDL_appid.c $S/core/unix/SDL_poll.c $S/gpu/SDL_gpu.c $S/main/*.c $S/main/generic/*.c \
    $S/render/*.c $S/render/software/*.c $S/video/*.c $S/video/dummy/*.c $S/video/offscreen/*.c \
    $S/video/yuv2rgb/*.c $S/video/rozos/*.c

mkdir -p "$WORK/obj3"
echo "  CC      SDL3 (${#LIST[@]} files, $JOBS jobs)"
printf '%s\n' "${LIST[@]}" | xargs -P "$JOBS" -I{} sh -c \
    'o="'"$WORK"'/obj3/$(echo "{}" | sed "s|.*/src/||; s|/|_|g; s|\.c$|.o|")"; '"$CC"' '"$SDLFLAGS"' -c "{}" -o "$o" || { echo "FAILED {}" >&2; exit 255; }'

ROOT="$WORK/root"
mkdir -p "$ROOT/usr/lib" "$ROOT/usr/include" "$ROOT/usr/bin" "$ROOT/usr/share/doc/sdl3" "$ROOT/usr/src/sdl3"
$AR rcs "$ROOT/usr/lib/libSDL3.a" "$WORK"/obj3/*.o
echo "  AR      libSDL3.a"
cp -r "$SRC/include/SDL3" "$ROOT/usr/include/"
"$STRIP" --strip-debug "$ROOT/usr/lib/libSDL3.a"

APPFLAGS="-std=gnu11 $BASEFLAGS -I$ROOT/usr/include -w"
LINK() {   # LINK OUT OBJ... — rozOS-এর স্ট্যাটিক প্রোগ্রাম
    local out=$1; shift
    $CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
        build/libc/crt0.o "$@" build/userland/lib/librozgfx.a build/libc/libm.a build/libc/libc.a -lgcc -o "$out"
    "$STRIP" "$out"
}
echo "  CC      sdltest"
$CC $APPFLAGS -c ports/sdl3/sdltest.c -o "$WORK/sdltest.o"
LINK "$ROOT/usr/bin/sdltest" "$WORK/sdltest.o" "$ROOT/usr/lib/libSDL3.a"
echo "  CC      sdlgamepad"                      # ধাপ ৪০খ: গেমপ্যাডের ঘটনা টার্মিনালে
$CC $APPFLAGS -c ports/sdl3/sdlgamepad.c -o "$WORK/sdlgamepad.o"
LINK "$ROOT/usr/bin/sdlgamepad" "$WORK/sdlgamepad.o" "$ROOT/usr/lib/libSDL3.a"

# ---------- sdl2-compat (SDL2-এর API) — স্ট্যাটিক, dlopen ছাড়া ----------
C2="$WORK/sdl2-compat"
mkdir -p "$C2"
cp -r "$C2SRC/include" "$C2SRC/src" "$C2/"
# লোডার: rozOS-এ SDL3 একই প্রোগ্রামের ভেতরে (ROZSDL3_LookupSym টেবিল থেকে)
perl -0pi -e 's|#elif defined\(SDL_PLATFORM_UNIX\)\n    #include <dlfcn.h>|#elif defined(__rozos__)\n    static void *Loaded_SDL3 = NULL;\n    extern void *ROZSDL3_LookupSym(const char *name);\n    #define LoadSDL3Library() ((Loaded_SDL3 = (void *)1) != NULL)\n    #define LookupSDL3Sym(sym) ROZSDL3_LookupSym(sym)\n    #define CloseSDL3Library() { Loaded_SDL3 = NULL; }\n$&|' "$C2/src/sdl2_compat.c"
grep -q "ROZSDL3_LookupSym" "$C2/src/sdl2_compat.c" || { echo "sdl2_compat.c-তে লোডার বসানো গেল না" >&2; exit 1; }
C2FLAGS="-std=gnu11 $BASEFLAGS -I$C2/include -I$C2/include/SDL2 -I$C2/src -I$W/include -w \
 -DSDL2COMPAT_REVISION=\"rozOS-$C2VER\""
mkdir -p "$WORK/obj2"
echo "  CC      sdl2-compat"
$CC $C2FLAGS -c "$C2/src/sdl2_compat.c" -o "$WORK/obj2/sdl2_compat.o"
$CC $C2FLAGS -c "$C2/src/dynapi/SDL_dynapi.c" -o "$WORK/obj2/sdl2_dynapi.o"
$CC $C2FLAGS -c ports/sdl3/sdl3_static_table.c -o "$WORK/obj2/sdl3_static_table.o"
# SDL3-এর অবজেক্টে SDL_* → ROZSDL3_* (সংজ্ঞা আর ব্যবহার দুটোই)
mkdir -p "$WORK/obj3r"
$NM -g --defined-only "$WORK"/obj3/*.o 2>/dev/null | awk '$2 ~ /^[TDBRCWV]$/ && $3 ~ /^SDL_/ {print $3}' | sort -u \
    | awk '{ sub(/^SDL_/, "", $1); print "SDL_" $1 " ROZSDL3_" $1 }' > "$WORK/sdl3-rename.txt"
for o in "$WORK"/obj3/*.o; do
    $OBJCOPY --redefine-syms="$WORK/sdl3-rename.txt" "$o" "$WORK/obj3r/$(basename "$o")"
done
$AR rcs "$ROOT/usr/lib/libSDL2.a" "$WORK"/obj2/*.o "$WORK"/obj3r/*.o
"$STRIP" --strip-debug "$ROOT/usr/lib/libSDL2.a"
echo "  AR      libSDL2.a ($(wc -l < "$WORK/sdl3-rename.txt") SDL3 symbols renamed)"
mkdir -p "$ROOT/usr/include/SDL2"
cp "$C2SRC"/include/SDL2/*.h "$ROOT/usr/include/SDL2/"
cp ports/sdl3/SDL_config_unix.h "$ROOT/usr/include/SDL2/"

echo "  CC      sdl2test"
$CC -std=gnu11 $BASEFLAGS -I$ROOT/usr/include/SDL2 -w -c ports/sdl3/sdl2test.c -o "$WORK/sdl2test.o"
LINK "$ROOT/usr/bin/sdl2test" "$WORK/sdl2test.o" "$ROOT/usr/lib/libSDL2.a"

# ---------- উদাহরণ, help, pkg-config, README ----------
cp ports/sdl3/sdltest.c ports/sdl3/sdl2test.c ports/sdl3/sdlgamepad.c "$ROOT/usr/src/sdl3/"
mkdir -p "$ROOT/usr/share/help" "$ROOT/usr/lib/pkgconfig"
cp ports/sdl3/sdl-help.txt "$ROOT/usr/share/help/sdl.txt"
cp "$SRC/LICENSE.txt" "$ROOT/usr/share/doc/sdl3/LICENSE-SDL3.txt"
cp "$C2SRC/LICENSE.txt" "$ROOT/usr/share/doc/sdl3/LICENSE-sdl2-compat.txt" 2>/dev/null || true
cat > "$ROOT/usr/lib/pkgconfig/sdl3.pc" <<PC
prefix=/usr
libdir=\${prefix}/lib
includedir=\${prefix}/include
Name: sdl3
Description: Simple DirectMedia Layer 3 (rozOS, static)
Version: $VERSION
Libs: -L\${libdir} -lSDL3 -lrozgfx -lm
Cflags: -I\${includedir}
PC
cat > "$ROOT/usr/lib/pkgconfig/sdl2.pc" <<PC
prefix=/usr
libdir=\${prefix}/lib
includedir=\${prefix}/include
Name: sdl2
Description: SDL2 API via sdl2-compat (rozOS, static)
Version: $C2VER
Libs: -L\${libdir} -lSDL2 -lrozgfx -lm
Cflags: -I\${includedir}/SDL2 -D_REENTRANT
PC
cat > "$ROOT/usr/src/sdl3/README" <<TXT
SDL $VERSION + sdl2-compat $C2VER for rozOS (zlib licence, https://libsdl.org)
  sdltest / sdl2test          the two test programs (Esc = quit)
  sdlgamepad                  gamepad events in the terminal (Ctrl+C = quit)
  gcc x.c -lSDL3 -lrozgfx -lm -o x
  gcc old.c -I/usr/include/SDL2 -lSDL2 -lrozgfx -lm -o old
rozOS video driver "rozos" (librozgfx window), software renderer, sound through /dev/dsp (SDL "dsp" driver).
OpenGL 1.x through TinyGL: rozpkg install tinygl, then add -lGL (help opengl).
Help: help sdl
TXT
MKPKG_GZ=1 ports/packages/mkpkg.sh sdl3 "$PKGVER" "$ROOT" \
    "SDL $VERSION + SDL2 API (sdl2-compat $C2VER) - window, keyboard, mouse, renderer, sound (/dev/dsp), OpenGL 1.x with the tinygl package and OpenGL 2+/GLSL with the mesa package, for games and media apps (static libs)"
