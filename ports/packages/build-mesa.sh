#!/usr/bin/env bash
# rozOS — Mesa (https://mesa3d.org, MIT) থেকে rozpkg প্যাকেজ "mesa" (ধাপ ৪০ক): OpenGL 2+ আর GLSL শেডার,
# পুরোটা CPU-তে আঁকা (gallium softpipe), OSMesa দিয়ে — SDL3/SDL2 প্রোগ্রামে SDL_WINDOW_OPENGL।
#
#   ./ports/packages/build-mesa.sh        (রিপোর মূল থেকে; আগে make CROSS= আর build-sdl3.sh)
#
# লাগে: rozOS-এর ক্রস C++ টুলচেইন (x86_64-rozos-g++ + libstdc++) — ./toolchain/build-rozos-toolchain.sh cross;
#       meson (≥ 1.3), ninja, python3-mako, python3-yaml, bison, flex
#       sudo apt install meson ninja-build python3-mako python3-yaml bison flex
#
# সংস্করণ: Mesa 25.1.7 — OSMesa upstream-এ 25.1-এ সরানো হয়েছে; Debian/Ubuntu-র "Revert Remove osmesa"
# patch (ports/mesa/osmesa-revert.patch, osmesa-glapi.patch — Ubuntu-র mesa-compat 25.1.7 থেকে, যেটা দিয়ে
# Ubuntu নিজে libosmesa6 বানায়) ফিরিয়ে আনে। সোর্সের sha256 Mesa-র প্রকাশিত মানের সাথে মেলানো হয়।
# rozOS-এর বদল: ports/mesa/patch-mesa.py; জোড়া: ports/mesa/rozmesa.c (SDL-এর জন্য, libOSMesa.a-র ভেতরে)।
#
# ফল (dist/packages/mesa-VERSION.tar.gz) — TinyGL (tinygl প্যাকেজ, -lGL) যেমন আছে তেমন থাকে:
#   /usr/lib/libOSMesa.a              Mesa + softpipe + OSMesa + rozmesa (একটা static লাইব্রেরি)
#   /usr/include/mesa/GL/{gl.h,glext.h,osmesa.h}, /usr/include/mesa/KHR/khrplatform.h
#                                     (আলাদা ফোল্ডারে — TinyGL-এর /usr/include/GL/gl.h-এর সাথে সংঘাত নেই)
#   /usr/lib/pkgconfig/osmesa.pc      -I/usr/include/mesa, -lOSMesa -lstdc++ -lm
#   /usr/bin/glshader                 GLSL শেডারের উদাহরণ (SDL3, OpenGL 3.3 core)
#   /usr/src/mesa/glshader.c, /usr/share/help/mesa.txt, /usr/share/doc/mesa/
set -euo pipefail

VERSION=25.1.7
PKGVER=$VERSION-1
SHA256=4afd26a3cc93c3dd27183d4c4845f1ca7d683f6343900b54995809b3271ebed6   # docs.mesa3d.org/relnotes/25.1.7
TARBALL=ports/packages/src/mesa-$VERSION.tar.xz
SRC=ports/packages/src/mesa-$VERSION
WORK=build/packages/mesa
SDLROOT=build/packages/sdl3/root
CROSSDIR=${CROSSDIR:-$HOME/opt/rozos-cross}
export PATH="$CROSSDIR/bin:$PATH"
XCC=${XCC:-x86_64-rozos-gcc}
XCXX=${XCXX:-x86_64-rozos-g++}
XAR=${XAR:-x86_64-rozos-ar}
XSTRIP=${XSTRIP:-x86_64-rozos-strip}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/crt0.o build/userland/lib/librozgfx.a "$SDLROOT/usr/lib/libSDL3.a"; do
    [ -f "$f" ] || { echo "আগে make CROSS= আর ./ports/packages/build-sdl3.sh চালান ($f লাগে)" >&2; exit 1; }
done
for t in "$XCC" "$XCXX" meson ninja bison flex python3 curl; do
    command -v "$t" >/dev/null || { echo "$t নেই — ক্রস টুলচেইন: ./toolchain/build-rozos-toolchain.sh cross;" \
        "sudo apt install meson ninja-build python3-mako python3-yaml bison flex" >&2; exit 1; }
done
python3 -c 'import mako, yaml' 2>/dev/null || { echo "python3-mako / python3-yaml নেই — sudo apt install python3-mako python3-yaml" >&2; exit 1; }

# ---------- সোর্স (sha256 মিলিয়ে) ----------
if [ ! -f "$SRC/.rozos-ok" ]; then
    mkdir -p ports/packages/src
    if [ ! -f "$TARBALL" ] || [ "$(sha256sum "$TARBALL" | cut -d' ' -f1)" != "$SHA256" ]; then
        rm -f "$TARBALL"
        # ধাপ ৪০ধ: Ubuntu-তে mesa-compat থাকে universe-এ (main-এ 404) — দুটোই চেষ্টা, sha256 যাচাই আগের মতো
        for url in "https://archive.mesa3d.org/mesa-$VERSION.tar.xz" \
                   "http://archive.ubuntu.com/ubuntu/pool/universe/m/mesa-compat/mesa-compat_$VERSION.orig.tar.xz" \
                   "http://archive.ubuntu.com/ubuntu/pool/main/m/mesa-compat/mesa-compat_$VERSION.orig.tar.xz"; do
            echo "  FETCH   $url"
            curl -fL --retry 3 -o "$TARBALL.part" "$url" && mv "$TARBALL.part" "$TARBALL" && break
        done
        rm -f "$TARBALL.part"
        [ -f "$TARBALL" ] || { echo "Mesa-র সোর্স পাওয়া গেল না" >&2; exit 1; }
    fi
    GOT=$(sha256sum "$TARBALL" | cut -d' ' -f1)
    [ "$GOT" = "$SHA256" ] || { echo "sha256 মেলেনি: পাওয়া $GOT, আশা $SHA256" >&2; rm -f "$TARBALL"; exit 1; }
    rm -rf "$SRC"
    tar xf "$TARBALL" -C ports/packages/src
    patch -d "$SRC" -p1 -s < ports/mesa/osmesa-revert.patch
    patch -d "$SRC" -p1 -s < ports/mesa/osmesa-glapi.patch
    touch "$SRC/.rozos-ok"
fi
python3 ports/mesa/patch-mesa.py "$SRC"

TOP=$(pwd)
mkdir -p "$WORK"
B="$WORK/build"

# ---------- meson (cross: x86_64-rozos) ----------
cat > "$WORK/rozos-cross.ini" <<INI
[binaries]
c = '$XCC'
cpp = '$XCXX'
ar = '$XAR'
strip = '$XSTRIP'
pkg-config = 'false'

[host_machine]
system = 'rozos'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'

[built-in options]
c_args = ['-D__rozos__=1', '-Dalloca=__builtin_alloca', '-include', '$TOP/ports/mesa/rozos-compat.h']
cpp_args = ['-D__rozos__=1', '-Dalloca=__builtin_alloca', '-include', '$TOP/ports/mesa/rozos-compat.h']
c_link_args = ['-static', '-pthread']
cpp_link_args = ['-static', '-pthread']
INI
if [ ! -f "$B/build.ninja" ]; then
    echo "  MESON   mesa $VERSION (softpipe, OSMesa)"
    meson setup "$B" "$SRC" --cross-file "$WORK/rozos-cross.ini" --buildtype=release -Db_ndebug=true \
        -Ddefault_library=static -Dplatforms= -Dgallium-drivers=softpipe -Dvulkan-drivers= \
        -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dgles1=disabled -Dgles2=disabled -Dopengl=true \
        -Dosmesa=true -Dllvm=disabled -Dshared-llvm=disabled -Dvalgrind=disabled -Dlibunwind=disabled \
        -Dlmsensors=disabled -Dzstd=disabled -Dexpat=disabled -Dxmlconfig=disabled -Dshader-cache=disabled \
        -Dbuild-tests=false -Dtools= -Dvideo-codecs= -Dgallium-va=disabled -Dgallium-vdpau=disabled \
        -Dgallium-rusticl=false \
        -Dmicrosoft-clc=disabled -Dspirv-to-dxil=false -Dperfetto=false -Dteflon=false -Dglvnd=disabled \
        -Dlegacy-x11=none -Dsse2=true -Dzlib=disabled --wrap-mode=nodownload \
        >"$WORK/meson.log" 2>&1 || { tail -30 "$WORK/meson.log"; exit 1; }
fi

# libOSMesa.a: meson-এর libOSMesa.so-র লিংক লাইনে যা আছে (সব .a আর .o) — সেগুলো বানিয়ে এক .a-তে জোড়া
SO=$(ninja -C "$B" -t targets all | sed -n 's|^\(src/gallium/targets/osmesa/libOSMesa\.so[.0-9]*\): .*|\1|p' | sort | tail -1)
[ -n "$SO" ] || { echo "meson-এ libOSMesa.so-র target নেই" >&2; exit 1; }
LINKCMD=$(ninja -C "$B" -t commands "$SO" | tail -1)
INPUTS=$(printf '%s\n' $LINKCMD | grep -E '\.(a|o)$' | grep -v '^/' | awk '!seen[$0]++')
echo "  NINJA   mesa ($(printf '%s\n' $INPUTS | wc -l) libraries/objects, $JOBS jobs)"
ninja -C "$B" -j "$JOBS" $INPUTS >"$WORK/ninja.log" 2>&1 || { grep -m3 -B3 -A12 "error\|FAILED" "$WORK/ninja.log"; exit 1; }

echo "  CC      rozmesa.c"
$XCC -D__rozos__=1 -O2 -I"$SRC/include" -c ports/mesa/rozmesa.c -o "$WORK/rozmesa.o"

ROOT="$WORK/root"
rm -rf "$ROOT" "$WORK/ar"
mkdir -p "$ROOT/usr/lib/pkgconfig" "$ROOT/usr/include/mesa/GL" "$ROOT/usr/include/mesa/KHR" "$ROOT/usr/bin" \
         "$ROOT/usr/src/mesa" "$ROOT/usr/share/doc/mesa" "$ROOT/usr/share/help" "$WORK/ar"
n=0
OBJS=()
for f in $INPUTS; do
    n=$((n + 1))
    case "$f" in
    *.o) cp "$B/$f" "$WORK/ar/$n-$(basename "$f")"; OBJS+=("$WORK/ar/$n-$(basename "$f")") ;;
    *.a) d="$WORK/ar/$n"; mkdir -p "$d"
         # meson-এর thin archive: `ar t` সদস্যের পথ দেয় (এখান থেকে) — কপি, ক্রমিক নামে (একই নাম আলাদা থাকে)
         k=0
         while IFS= read -r m; do
             [ -f "$m" ] || m="$B/$m"
             k=$((k + 1)); cp "$m" "$d/$k-$(basename "$m")"; OBJS+=("$d/$k-$(basename "$m")")
         done < <("$XAR" t "$B/$f") ;;
    esac
done
OBJS+=("$WORK/rozmesa.o")
"$XAR" rcs "$ROOT/usr/lib/libOSMesa.a" "${OBJS[@]}"
"$XSTRIP" --strip-debug "$ROOT/usr/lib/libOSMesa.a"
echo "  AR      libOSMesa.a ($(du -m "$ROOT/usr/lib/libOSMesa.a" | cut -f1) MiB, ${#OBJS[@]} objects)"

cp "$SRC/include/GL/gl.h" "$SRC/include/GL/glext.h" "$SRC/include/GL/osmesa.h" "$ROOT/usr/include/mesa/GL/"
cp "$SRC/include/KHR/khrplatform.h" "$ROOT/usr/include/mesa/KHR/"

# ---------- glshader (SDL3, GL 3.3 core, GLSL) ----------
echo "  CC      glshader"
$XCC -D__rozos__=1 -O2 -std=gnu11 -I"$ROOT/usr/include/mesa" -I"$SDLROOT/usr/include" -c ports/mesa/glshader.c -o "$WORK/glshader.o"
$XCXX -static -pthread "$WORK/glshader.o" -o "$ROOT/usr/bin/glshader" "$SDLROOT/usr/lib/libSDL3.a" \
    "$ROOT/usr/lib/libOSMesa.a" build/userland/lib/librozgfx.a -lm
"$XSTRIP" "$ROOT/usr/bin/glshader"

cp ports/mesa/glshader.c "$ROOT/usr/src/mesa/"
cp ports/mesa/mesa-help.txt "$ROOT/usr/share/help/mesa.txt"
cp "$SRC/docs/license.rst" "$ROOT/usr/share/doc/mesa/license.rst"
cat > "$ROOT/usr/lib/pkgconfig/osmesa.pc" <<PC
prefix=/usr
libdir=\${prefix}/lib
includedir=\${prefix}/include/mesa
Name: osmesa
Description: Mesa $VERSION for rozOS - OpenGL 2+/GLSL drawn on the CPU (softpipe), static
Version: $VERSION
Libs: -L\${libdir} -lOSMesa -lstdc++ -lm
Cflags: -I\${includedir}
PC
cat > "$ROOT/usr/share/doc/mesa/README.txt" <<TXT
Mesa $VERSION (https://mesa3d.org, MIT licence - see license.rst) for rozOS.
Built with the gallium softpipe driver (no LLVM) and OSMesa. OSMesa was removed upstream in 25.1;
it is put back by Debian/Ubuntu's "Revert Remove osmesa" patch (the one Ubuntu ships libosmesa6 with).
rozOS changes: ports/mesa/patch-mesa.py and rozmesa.c (the SDL link) in the rozOS repository.
Help: help mesa
TXT
MKPKG_GZ=1 ports/packages/mkpkg.sh mesa "$PKGVER" "$ROOT" \
    "OpenGL 2+ with GLSL shaders for SDL programs (Mesa $VERSION, softpipe, drawn on the CPU) - libOSMesa, glshader demo"
