#!/usr/bin/env bash
# rozOS — পোর্টেবল কম্পাইলার কিট (rozOS SDK, ধাপ ৩৭ঝ)
#
# Windows বা Linux-এ বসে rozOS-এর প্রোগ্রাম বানানোর জন্য একটা ফোল্ডার: GCC 15.3 (C, C++) +
# binutils 2.46 (x86_64-rozos-gcc, -g++, -ld …) আর ভেতরে sysroot — rozlibc, rozOS-এর লাইব্রেরি
# (librozgfx, librozui, librozhttp, librozai, zlib, lua …), SDL3/SDL2 আর TinyGL (OpenGL 1.x)।
# ফোল্ডারটা যেকোনো জায়গায় সরানো যায় (sysroot কিটের ভেতরে, GCC নিজের জায়গা থেকে খোঁজে)।
#
# ব্যবহার (rozOS ফোল্ডার থেকে):
#   আগে:  make CROSS= iso                         (build/root-stage — rozOS-এর /usr/include, /usr/lib)
#         CROSS= ./ports/packages/build-sdl3.sh  আর  CROSS= ./ports/packages/build-tinygl.sh
#         ./toolchain/build-rozos-toolchain.sh cross   (একবার: GCC/binutils-এর প্যাচ করা সোর্স)
#   ./toolchain/build-rozos-sdk.sh linux      Linux/WSL-এর কিট → dist/sdk/rozos-sdk-VER-linux-x86_64.tar.xz (~১ ঘণ্টা)
#   ./toolchain/build-rozos-sdk.sh windows    Windows-এর কিট (.exe) → dist/sdk/rozos-sdk-VER-windows-x86_64.zip
#                                            (আগে linux; লাগে: sudo apt install mingw-w64 zip; ~১ ঘণ্টা)
#   ./toolchain/build-rozos-sdk.sh sysroot    শুধু দুই কিটের sysroot হালনাগাদ (rozOS-এর লাইব্রেরি বদলালে)
#   ./toolchain/build-rozos-sdk.sh repack     GCC আবার না বানিয়ে: sysroot, উদাহরণ, rozos-build, Windows-এর
#                                            অংশ (w64devkit, SDL3) হালনাগাদ করে দুটো কিট আবার প্যাক (ধাপ ৩৭ঞ)
#   ./toolchain/build-rozos-sdk.sh all        linux + windows
#
# ধাপ ৩৭ঞ: Windows-এর কিটে Windows-এর জন্য কম্পাইলারও (w64devkit — MinGW-w64 GCC) আর Windows-এর SDL3;
# rozos-build এক কমান্ডে game.exe (Windows-এ পরীক্ষা) + game (rozOS) বানায়। sysroot-এ rozwin32 (windows.h)।
# আগে লাগে: CROSS= ./ports/packages/build-rozwin32.sh; Windows-এর জন্য: sudo apt install 7zip (বা p7zip-full)
#
# পরিবেশ চলক: SRC_DIR (~/src/rozos-toolchain), WORK (build/sdk), JOBS (nproc),
#             GCC_VERSION (15.3.0), BINUTILS_VERSION (2.46.0)
set -euo pipefail

GCC_VERSION="${GCC_VERSION:-15.3.0}"
BINUTILS_VERSION="${BINUTILS_VERSION:-2.46.0}"
TARGET=x86_64-rozos
WINHOST=x86_64-w64-mingw32
ROZOS="$(cd "$(dirname "$0")/.." && pwd)"
SRC_DIR="${SRC_DIR:-$HOME/src/rozos-toolchain}"
WORK="${WORK:-$ROZOS/build/sdk}"
JOBS="${JOBS:-$(nproc)}"
VER=$(sed -n 's/^#define ROZOS_VERSION "\([0-9.]*\)-.*/\1/p' "$ROZOS/kernel/main.c")
# Windows-এর অংশ (ধাপ ৩৭ঞ) — নির্দিষ্ট সংস্করণ আর sha256
W64DK_VER=2.7.0
W64DK_URL=https://github.com/skeeto/w64devkit/releases/download/v$W64DK_VER/w64devkit-x64-$W64DK_VER.7z.exe
W64DK_SHA=0ed4248d260d823c2fca5a71d6be8e6332d3c46fe15f92181fc01f3f1297be93
SDLW_VER=3.4.8
SDLW_URL=https://github.com/libsdl-org/SDL/releases/download/release-$SDLW_VER/SDL3-devel-$SDLW_VER-mingw.zip
SDLW_SHA=cae58ec9ed12070a26993d76e5fc30def9398e246fba70163cb5ed32e847b013
LINUX_NAME=rozos-sdk-$VER-linux-x86_64
WIN_NAME=rozos-sdk-$VER-windows-x86_64
LINUX_KIT="$WORK/$LINUX_NAME"
WIN_STAGE="$WORK/win-stage"
WIN_KIT="$WIN_STAGE/$WIN_NAME"
OUT="$ROZOS/dist/sdk"

log() { printf '\n\033[1;36m[rozos-sdk]\033[0m %s\n' "$*" >&2; }
die() { printf '\033[1;31m[rozos-sdk]\033[0m %s\n' "$*" >&2; exit 1; }

# build-rozos-toolchain.sh cross যে সোর্স খুলে প্যাচ করেছে, সেটাই
find_sources() {
    BINUTILS_SRC=""
    for d in "$SRC_DIR"/binutils-*${BINUTILS_VERSION%.0}*; do
        if [ -f "$d/configure" ]; then BINUTILS_SRC=$d; break; fi
    done
    GCC_SRC="$SRC_DIR/gcc-$GCC_VERSION"
    [ -n "$BINUTILS_SRC" ] && [ -f "$GCC_SRC/gcc/config/rozos.h" ] || \
        die "প্যাচ করা সোর্স নেই ($SRC_DIR) — আগে ./toolchain/build-rozos-toolchain.sh cross"
}

# GCC-র কনফিগারেশন — build-rozos-toolchain.sh cross-এর মতোই (একই টার্গেট, একই লাইব্রেরি)
GCC_COMMON=(--target=$TARGET --enable-languages=c,c++ --disable-nls --disable-multilib
    --disable-shared --enable-threads=posix --disable-tls --enable-initfini-array
    --disable-libssp --disable-libquadmath --disable-libgomp --disable-libsanitizer
    --disable-libvtv --disable-libatomic --disable-libitm --enable-clocale=generic
    --disable-bootstrap --disable-lto --disable-plugin --disable-libstdcxx-pch --disable-werror
    --without-isl --disable-libcc1 --disable-fixincludes --without-zstd)
BINUTILS_COMMON=(--target=$TARGET --disable-nls --disable-werror --disable-gdb --disable-gdbserver
    --disable-sim --disable-gprofng --disable-gold --enable-ld=default --disable-plugins
    --without-zstd --without-debuginfod)

# ---------- sysroot: rozOS-এর /usr/include আর /usr/lib + SDL + TinyGL ----------
fill_sysroot() {   # fill_sysroot DIR
    local s=$1 rs="$ROZOS/build/root-stage" p
    [ -f "$rs/usr/lib/libc.a" ] || die "build/root-stage নেই — আগে  make CROSS= iso"
    [ "$ROZOS/build/libc/libc.a" -nt "$rs/usr/lib/libc.a" ] && die "build/root-stage পুরোনো — আগে  make CROSS= iso"
    for p in sdl3 tinygl rozwin32; do
        [ -d "$ROZOS/build/packages/$p/root/usr/lib" ] || \
            die "$p প্যাকেজ বিল্ড নেই — আগে  CROSS= ./ports/packages/build-$p.sh"
    done
    log "sysroot: $s"
    rm -rf "$s"; mkdir -p "$s/usr/include" "$s/usr/lib"
    cp -r "$rs/usr/include/." "$s/usr/include/"
    # ধাপ ৩৮ধ: .so (dynamic লিংকের জন্য) আর rozos-dynamic.specs-ও
    (cd "$rs/usr/lib" && find . -maxdepth 1 -type f \( -name '*.a' -o -name '*.o' -o -name '*.so' -o -name '*.specs' \) \
        -exec cp {} "$s/usr/lib/" \;)
    for p in sdl3 tinygl rozwin32; do
        cp -r "$ROZOS/build/packages/$p/root/usr/include/." "$s/usr/include/"
        cp -r "$ROZOS/build/packages/$p/root/usr/lib/." "$s/usr/lib/"
    done
    # pkg-config ফাইলের prefix=/usr — x86_64-rozos-pkg-config sysroot জুড়ে দেয়
}

# ---------- কিটের বাকি ফাইল: উদাহরণ, CMake, README ----------
kit_extras() {   # kit_extras DIR linux|windows
    local k=$1 host=$2
    mkdir -p "$k/examples" "$k/cmake"
    cp "$ROZOS/sdk/examples/"* "$k/examples/"
    cp "$ROZOS/ports/tinygl/glgears.c" "$k/examples/"
    cp "$ROZOS/ports/rozwin32/w32test.c" "$ROZOS/ports/rozwin32/wintool.c" "$ROZOS/ports/rozwin32/wingame.c" "$k/examples/"
    cp "$ROZOS/sdk/rozos-toolchain.cmake" "$k/cmake/"
    cp "$ROZOS/sdk/README.txt" "$k/README.txt"
    sed -i "s/@VER@/$VER/g; s/@GCC@/$GCC_VERSION/g" "$k/README.txt"
    mkdir -p "$k/licenses"
    cp "$GCC_SRC/COPYING3" "$GCC_SRC/COPYING.RUNTIME" "$k/licenses/"
    cp "$ROZOS/build/packages/sdl3/root/usr/share/doc/sdl3/"* "$k/licenses/"
    cp "$ROZOS/build/packages/tinygl/root/usr/share/doc/tinygl/"* "$k/licenses/"
    # rozos-build (ধাপ ৩৭ঞ): TinyGL-এর নামের তালিকা ভেতরে
    local gln="$WORK/rozos_gl_names.h"
    { echo "static const char *const rozos_gl_names[] = {"
      sed 's/.*/    "&",/' "$ROZOS/build/packages/tinygl/procs.txt"
      echo "    0"; echo "};"; } > "$gln"
    if [ "$host" = linux ]; then
        cp "$ROZOS/sdk/x86_64-rozos-pkg-config" "$k/bin/"
        chmod +x "$k/bin/x86_64-rozos-pkg-config"
        cp "$ROZOS/sdk/rozos-env.sh" "$k/"
        gcc -O2 -Wall -I"$WORK" "$ROZOS/sdk/rozos-build.c" -o "$k/bin/rozos-build"
        gcc -O2 -Wall "$ROZOS/sdk/rozos-new.c" -o "$k/bin/rozos-new"   # VS Code-এর প্রোজেক্ট (ধাপ ৩৭ঞ)
        strip "$k/bin/rozos-build" "$k/bin/rozos-new"
        mkdir -p "$k/examples/.vscode"
        cp "$ROZOS/sdk/vscode-examples/linux/"*.json "$ROZOS/sdk/vscode-examples/extensions.json" "$k/examples/.vscode/"
    else
        command -v $WINHOST-gcc >/dev/null || die "$WINHOST-gcc নেই — sudo apt install mingw-w64"
        $WINHOST-gcc -O2 -Wall -static -I"$WORK" "$ROZOS/sdk/rozos-build.c" -o "$k/bin/rozos-build.exe"
        $WINHOST-gcc -O2 -Wall -static "$ROZOS/sdk/rozos-new.c" -o "$k/bin/rozos-new.exe"
        $WINHOST-strip "$k/bin/rozos-build.exe" "$k/bin/rozos-new.exe"
        mkdir -p "$k/examples/.vscode"
        cp "$ROZOS/sdk/vscode-examples/windows/"*.json "$ROZOS/sdk/vscode-examples/extensions.json" "$k/examples/.vscode/"
        win_parts "$k"
        cp "$ROZOS/sdk/rozos-env.bat" "$k/"
        # Windows-এর Notepad-এর জন্য CRLF
        sed -i 's/$/\r/' "$k/README.txt" "$k/rozos-env.bat"
    fi
}

# ---------- Windows-এর জন্য কম্পাইলার আর SDL3 (ধাপ ৩৭ঞ) ----------
dl_check() {   # dl_check FILE URL SHA — একবার নামিয়ে WORK/dl-এ রাখে, sha256 মেলায়
    local f="$WORK/dl/$1"
    mkdir -p "$WORK/dl"
    if [ ! -s "$f" ]; then
        log "ডাউনলোড: $2"
        curl -fL --retry 3 -o "$f.part" "$2" || die "$1 নামানো গেল না"
        mv "$f.part" "$f"
    fi
    echo "$3  $f" | sha256sum -c --quiet - || die "$1: sha256 মেলেনি — থামানো হলো"
}

win_parts() {   # win_parts KIT — KIT/windows/w64devkit আর KIT/windows/SDL3
    local k=$1 t="$WORK/win-parts" z d G s
    z=$(command -v 7z || command -v 7zz || command -v 7za || true)
    [ -n "$z" ] || die "7z নেই — sudo apt install 7zip (বা p7zip-full)"
    dl_check "w64devkit-x64-$W64DK_VER.7z.exe" "$W64DK_URL" "$W64DK_SHA"
    dl_check "SDL3-devel-$SDLW_VER-mingw.zip" "$SDLW_URL" "$SDLW_SHA"
    rm -rf "$t" "$k/windows"; mkdir -p "$t" "$k/windows"
    log "w64devkit $W64DK_VER (Windows-এর জন্য GCC) — Fortran, Vim, ctest/cpack/ccmake আর onecore/nanosrv লাইব্রেরি বাদ (আকার কমাতে)"
    (cd "$t" && "$z" x -y "$WORK/dl/w64devkit-x64-$W64DK_VER.7z.exe" >/dev/null)
    d="$t/w64devkit"
    G=$(ls -d "$d"/lib/gcc/x86_64-w64-mingw32/* | head -1)
    rm -rf "$d/share/vim" "$d/bin/vim.bat" "$d/bin/gvim.bat" "$d/bin/vimtutor.bat" \
           "$d/bin/gfortran.exe" "$d/bin/x86_64-w64-mingw32-gfortran.exe" "$G/finclude" "$G"/libgfortran.* \
           "$d"/libexec/gcc/x86_64-w64-mingw32/*/f951.exe \
           "$d/bin/ctest.exe" "$d/bin/cpack.exe" "$d/bin/ccmake.exe" \
           "$d"/lib/libonecore*.a "$d"/lib/libnanosrv.a "$d"/lib/libwindowscoreheadless*.a
    mv "$d" "$k/windows/w64devkit"
    log "SDL $SDLW_VER (Windows, MinGW)"
    (cd "$t" && unzip -q "$WORK/dl/SDL3-devel-$SDLW_VER-mingw.zip")
    s="$t/SDL3-$SDLW_VER/x86_64-w64-mingw32"
    mkdir -p "$k/windows/SDL3/lib" "$k/windows/SDL3/bin"
    cp -r "$s/include" "$k/windows/SDL3/"
    cp "$s/lib/libSDL3.dll.a" "$k/windows/SDL3/lib/"
    cp "$s/bin/SDL3.dll" "$k/windows/SDL3/bin/"
    cp "$t/SDL3-$SDLW_VER/LICENSE.txt" "$k/windows/SDL3/LICENSE.txt"
    cp "$ROZOS/sdk/SOURCES.txt" "$k/licenses/SOURCES.txt"
    sed -i "s/@W64DK@/$W64DK_VER/g; s/@SDL@/$SDLW_VER/g; s/@GCC@/$GCC_VERSION/g; s/\$/\r/" "$k/licenses/SOURCES.txt"
    rm -rf "$t"
}

# ---------- Linux/WSL কিট ----------
linux() {
    find_sources
    local P="$LINUX_KIT"
    rm -rf "$P"; mkdir -p "$P"
    fill_sysroot "$P/sysroot"
    export PATH="$P/bin:$PATH"

    log "binutils ($TARGET, Linux-এ চলে)"
    rm -rf "$WORK/bld-binutils-linux"; mkdir -p "$WORK/bld-binutils-linux"; cd "$WORK/bld-binutils-linux"
    "$BINUTILS_SRC/configure" "${BINUTILS_COMMON[@]}" --prefix="$P" --with-sysroot="$P/sysroot"
    make -j"$JOBS" && make install

    log "GCC $GCC_VERSION ($TARGET, Linux-এ চলে) + libgcc + libstdc++"
    rm -rf "$WORK/bld-gcc-linux"; mkdir -p "$WORK/bld-gcc-linux"; cd "$WORK/bld-gcc-linux"
    "$GCC_SRC/configure" "${GCC_COMMON[@]}" --prefix="$P" --with-sysroot="$P/sysroot"
    make -j"$JOBS" all-gcc && make install-gcc
    make -j"$JOBS" all-target-libgcc && make install-target-libgcc
    make -j"$JOBS" all-target-libstdc++-v3 && make install-target-libstdc++-v3
    cd "$ROZOS"; rm -rf "$WORK/bld-binutils-linux" "$WORK/bld-gcc-linux"

    log "কিট গোছানো"
    rm -rf "$P/share" "$P/include" "$P/lib/gcc/$TARGET/$GCC_VERSION/plugin" "$P/lib"/*.la 2>/dev/null || true
    find "$P/bin" "$P/libexec" "$P/$TARGET/bin" -type f -perm -u+x -exec sh -c 'file -b "$1" | grep -q ELF && strip "$1"' _ {} \;
    "$P/bin/$TARGET-strip" -g "$P/lib/gcc/$TARGET/$GCC_VERSION/libgcc.a" "$P/$TARGET/lib/"libstdc++*.a 2>/dev/null || true
    kit_extras "$P" linux
    check_kit "$P/bin/$TARGET-gcc" "$P/bin/$TARGET-g++" "$P"
    pack_linux
}

pack_linux() {
    mkdir -p "$OUT"
    log "প্যাক: $OUT/$LINUX_NAME.tar.xz"
    tar -C "$WORK" --owner=0 --group=0 --numeric-owner -cJf "$OUT/$LINUX_NAME.tar.xz" "$LINUX_NAME"
    (cd "$OUT" && sha256sum "$LINUX_NAME.tar.xz" > "$LINUX_NAME.tar.xz.sha256" && cat "$LINUX_NAME.tar.xz.sha256")
}

pack_windows() {
    mkdir -p "$OUT"
    log "প্যাক: $OUT/$WIN_NAME.zip"
    rm -f "$OUT/$WIN_NAME.zip"
    (cd "$WIN_STAGE" && zip -qr -9 "$OUT/$WIN_NAME.zip" "$WIN_NAME")
    (cd "$OUT" && sha256sum "$WIN_NAME.zip" > "$WIN_NAME.zip.sha256" && cat "$WIN_NAME.zip.sha256")
}

# ধাপ ৩৭ঞ: GCC আবার না বানিয়ে দুটো কিট হালনাগাদ
repack() {
    local old
    find_sources
    # আগের সংস্করণের কিট থাকলে নতুন নামে (GCC নিজের জায়গা থেকে পথ খোঁজে, তাই সরানো নিরাপদ)
    if [ ! -d "$LINUX_KIT" ]; then
        old=$(ls -d "$WORK"/rozos-sdk-*-linux-x86_64 2>/dev/null | head -1 || true)
        [ -n "$old" ] && { log "নতুন নাম: $(basename "$old") → $LINUX_NAME"; mv "$old" "$LINUX_KIT"; }
    fi
    if [ ! -d "$WIN_KIT" ]; then
        old=$(ls -d "$WIN_STAGE"/rozos-sdk-*-windows-x86_64 2>/dev/null | head -1 || true)
        [ -n "$old" ] && { log "নতুন নাম: $(basename "$old") → $WIN_NAME"; mv "$old" "$WIN_KIT"; }
    fi
    [ -x "$LINUX_KIT/bin/$TARGET-gcc" ] || die "Linux-এর কিট নেই — আগে  $0 linux"
    [ -f "$WIN_KIT/bin/$TARGET-gcc.exe" ] || die "Windows-এর কিট নেই — আগে  $0 windows"
    fill_sysroot "$LINUX_KIT/sysroot"
    rm -rf "$LINUX_KIT/examples"
    kit_extras "$LINUX_KIT" linux
    check_kit "$LINUX_KIT/bin/$TARGET-gcc" "$LINUX_KIT/bin/$TARGET-g++" "$LINUX_KIT"
    pack_linux
    fill_sysroot "$WIN_KIT/sysroot"
    rm -rf "$WIN_KIT/examples"
    kit_extras "$WIN_KIT" windows
    pack_windows
}

# কিট দিয়ে উদাহরণগুলো বানিয়ে দেখা (ELF, rozOS-এর ঠিকানা 0x400000)
check_kit() {   # check_kit GCC G++ KIT
    local gcc=$1 gxx=$2 k=$3 t="$WORK/check"
    log "পরীক্ষা: উদাহরণ বানানো"
    rm -rf "$t"; mkdir -p "$t"
    "$gcc" -O2 "$k/examples/hello.c" -o "$t/hello"
    "$gxx" -O2 "$k/examples/hello.cpp" -o "$t/hello_cpp"
    "$gcc" -O2 "$k/examples/window.c" -lrozgfx -lm -o "$t/window"
    "$gcc" -O2 "$k/examples/glgears.c" -lSDL3 -lGL -lrozgfx -lm -o "$t/glgears"
    "$gcc" -O2 "$k/examples/w32test.c" -lrozwin32 -o "$t/w32test"
    (cd "$t" && "$k/bin/rozos-build" --rozos-only "$k/examples/wingame.c" -O2 >/dev/null) || die "rozos-build wingame.c"
    for b in hello hello_cpp window glgears w32test wingame; do
        readelf -h "$t/$b" | grep -q 'EXEC (Executable' || die "$b: ELF নয়"
        readelf -l "$t/$b" | grep -q '0x0000000000400000' || die "$b: 0x400000-এ নয়"
    done
    log "উদাহরণ ঠিক আছে ($t)"
}

# ---------- Windows কিট (Canadian cross: Linux-এ বানানো, Windows-এ চলে, rozOS-এর প্রোগ্রাম বানায়) ----------
winlibs() {   # GMP, MPFR, MPC — Windows-এর জন্য, static
    local H="$WORK/win-hostlibs" D="$WORK/win-libsrc" P=http://archive.ubuntu.com/ubuntu/pool/main
    [ -f "$H/lib/libmpc.a" ] && { WINLIBS=$H; return 0; }
    mkdir -p "$D"; cd "$D"
    getsrc() {   # getsrc FILE URL... — SRC_DIR-এ আগে নামানো থাকলে (build-rozos-toolchain.sh native-gcc) সেটাই
        local f=$1 u; shift
        [ -s "$f" ] && return 0
        for u in "$@"; do
            if [ -s "$SRC_DIR/$(basename "$u")" ]; then cp "$SRC_DIR/$(basename "$u")" "$f"; return 0; fi
        done
        for u in "$@"; do
            if curl -fL --retry 3 -o "$f.part" "$u"; then mv "$f.part" "$f"; return 0; fi
        done
        die "$f পাওয়া গেল না"
    }
    getsrc gmp-6.3.0.tar.xz https://ftp.gnu.org/gnu/gmp/gmp-6.3.0.tar.xz "$P/g/gmp/gmp_6.3.0+dfsg.orig.tar.xz"
    getsrc mpfr-4.2.2.tar.xz https://ftp.gnu.org/gnu/mpfr/mpfr-4.2.2.tar.xz "$P/m/mpfr4/mpfr4_4.2.2.orig.tar.xz"
    getsrc mpc-1.3.1.tar.gz https://ftp.gnu.org/gnu/mpc/mpc-1.3.1.tar.gz "$P/m/mpclib3/mpclib3_1.3.1.orig.tar.gz"
    topdir() { { tar tf "$1" || true; } | head -1 | cut -d/ -f1; }   # pipefail: tar-এর SIGPIPE উপেক্ষা
    local gmp mpfr mpc
    gmp="$D/$(topdir gmp-6.3.0.tar.xz)"; [ -d "$gmp" ] || tar xf gmp-6.3.0.tar.xz
    mpfr="$D/$(topdir mpfr-4.2.2.tar.xz)"; [ -d "$mpfr" ] || tar xf mpfr-4.2.2.tar.xz
    mpc="$D/$(topdir mpc-1.3.1.tar.gz)"; [ -d "$mpc" ] || tar xf mpc-1.3.1.tar.gz
    [ -f "$gmp/doc/Makefile.in" ] || { mkdir -p "$gmp/doc"
        printf 'all install install-data install-exec check clean distclean uninstall:\n\t@:\n' > "$gmp/doc/Makefile.in"; }
    local env=(CC=$WINHOST-gcc CFLAGS="-O2 -std=gnu17" AR=$WINHOST-ar RANLIB=$WINHOST-ranlib NM=$WINHOST-nm)
    local cf=(--host=$WINHOST --build="$("$GCC_SRC/config.guess")" --prefix="$H" --disable-shared --enable-static)
    for lib in gmp mpfr mpc; do
        log "Windows-এর জন্য $lib"
        rm -rf "$WORK/bld-win-$lib"; mkdir -p "$WORK/bld-win-$lib"; cd "$WORK/bld-win-$lib"
        case $lib in
            gmp)  env "${env[@]}" "$gmp/configure" "${cf[@]}" ;;
            mpfr) env "${env[@]}" "$mpfr/configure" "${cf[@]}" --with-gmp="$H" ;;
            mpc)  env "${env[@]}" "$mpc/configure" "${cf[@]}" --with-gmp="$H" --with-mpfr="$H" ;;
        esac
        make -j"$JOBS" && make install
        cd "$WORK"; rm -rf "$WORK/bld-win-$lib"
    done
    WINLIBS=$H
}

windows() {
    find_sources
    command -v $WINHOST-gcc >/dev/null || die "$WINHOST-gcc নেই — sudo apt install mingw-w64"
    command -v zip >/dev/null || die "zip নেই — sudo apt install zip"
    [ -x "$LINUX_KIT/bin/$TARGET-gcc" ] || die "আগে  $0 linux  (Windows-এর কিট তার লাইব্রেরি নেয়)"
    export PATH="$LINUX_KIT/bin:$PATH"     # Canadian cross: টার্গেটের টুল লাগে
    winlibs
    local D="$WIN_STAGE" PFX=/$WIN_NAME
    rm -rf "$WIN_STAGE"; mkdir -p "$WIN_STAGE"
    # .exe-গুলো একা চলে (libgcc/libstdc++/winpthread DLL ছাড়া)
    local wenv=(LDFLAGS="-static -static-libgcc -static-libstdc++")

    log "binutils ($TARGET, Windows-এ চলে)"
    rm -rf "$WORK/bld-binutils-win"; mkdir -p "$WORK/bld-binutils-win"; cd "$WORK/bld-binutils-win"
    env "${wenv[@]}" "$BINUTILS_SRC/configure" "${BINUTILS_COMMON[@]}" --host=$WINHOST \
        --build="$("$GCC_SRC/config.guess")" --prefix="$PFX" --with-sysroot="$PFX/sysroot" \
        --disable-shared --enable-static --disable-libctf
    make -j"$JOBS" && make install DESTDIR="$D"

    log "GCC $GCC_VERSION ($TARGET, Windows-এ চলে)"
    rm -rf "$WORK/bld-gcc-win"; mkdir -p "$WORK/bld-gcc-win"; cd "$WORK/bld-gcc-win"
    env "${wenv[@]}" "$GCC_SRC/configure" "${GCC_COMMON[@]}" --host=$WINHOST \
        --build="$("$GCC_SRC/config.guess")" --prefix="$PFX" --with-sysroot="$PFX/sysroot" \
        --with-gmp="$WINLIBS" --with-mpfr="$WINLIBS" --with-mpc="$WINLIBS"
    make -j"$JOBS" all-gcc && make install-gcc DESTDIR="$D"
    cd "$ROZOS"; rm -rf "$WORK/bld-binutils-win" "$WORK/bld-gcc-win"

    log "কিট গোছানো (টার্গেট লাইব্রেরি আর sysroot Linux-এর কিট থেকে — একই টার্গেট, একই কনফিগারেশন)"
    local K="$WIN_KIT" L="$LINUX_KIT" G="lib/gcc/$TARGET/$GCC_VERSION"
    cp "$L/$G"/{crtbegin.o,crtend.o,libgcc.a,libgcov.a} "$K/$G/"
    # libgcc-র সাথে আসা হেডার (unwind.h, gcov.h …) — install-gcc দেয় না
    (cd "$L/$G/include" && find . -type f) | while read -r h; do
        [ -e "$K/$G/include/$h" ] || { mkdir -p "$(dirname "$K/$G/include/$h")"; cp "$L/$G/include/$h" "$K/$G/include/$h"; }
    done
    mkdir -p "$K/$TARGET/include" "$K/$TARGET/lib"
    cp -r "$L/$TARGET/include/c++" "$K/$TARGET/include/"
    cp "$L/$TARGET/lib/"libstdc++*.a "$L/$TARGET/lib/"libsupc++.a "$K/$TARGET/lib/"
    cp -r "$L/sysroot" "$K/sysroot"
    rm -rf "$K/share" "$K/include" "$K/$G/plugin" "$K/lib"/*.la 2>/dev/null || true
    find "$K" -name '*.exe' -exec $WINHOST-strip {} \;
    kit_extras "$K" windows
    pack_windows
}

sysroot_only() {
    find_sources
    [ -d "$LINUX_KIT" ] && fill_sysroot "$LINUX_KIT/sysroot"
    [ -d "$WIN_KIT" ] && fill_sysroot "$WIN_KIT/sysroot"
    log "sysroot হালনাগাদ — আবার প্যাক করতে: $0 linux / windows"
}

case "${1:-}" in
    linux)   linux ;;
    windows) windows ;;
    sysroot) sysroot_only ;;
    repack)  repack ;;
    all)     linux; windows ;;
    *) echo "usage: $0 linux|windows|sysroot|repack|all   (sdk/README.txt)" >&2; exit 2 ;;
esac
