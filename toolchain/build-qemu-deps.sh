#!/usr/bin/env bash
# rozOS — QEMU-র লাইব্রেরি rozOS-এর জন্য (ধাপ ৪২at; QEMU পোর্টের Q1): glib (pcre2, libffi সহ) আর pixman
#
# ক্রস টুলচেইন (x86_64-rozos-gcc, ./toolchain/build-rozos-toolchain.sh cross) দিয়ে static লাইব্রেরি বানায়, তারপর দুটো
# rozpkg প্যাকেজ — GCC-র মতো সিস্টেমের সাথে আসার জন্য (bundled.txt):
#   glib   — libglib-2.0, libgobject-2.0, libgio-2.0, libgmodule-2.0, libgthread-2.0, libgirepository-2.0 (.a), হেডার,
#            gio/gdbus/gsettings/glib-compile-* প্রোগ্রাম, আর নির্ভরতা libpcre2-8 (pcre2grep, pcre2test), libffi
#   pixman — libpixman-1.a আর হেডার
# rozOS-এর ভেতরে তারপর:  gcc t.c $(help glib-এর লাইন)  — help glib।
#
# ব্যবহার (rozOS ফোল্ডার থেকে, আগে  make CROSS=  — libc আর zlib লাগে):
#   ./toolchain/build-qemu-deps.sh            সব: সোর্স → pcre2 → libffi → pixman → glib → প্যাকেজ
#   ./toolchain/build-qemu-deps.sh sources    শুধু সোর্স আনা (sha256 মেলানো)
#   ./toolchain/build-qemu-deps.sh build      লাইব্রেরি (প্যাকেজ ছাড়া)
#   ./toolchain/build-qemu-deps.sh pkg        শুধু প্যাকেজ (আগের build থেকে)
# প্যাকেজ: dist/packages/glib-VERSION.tar.gz, pixman-VERSION.tar.gz আর index.txt (ports/packages/mkpkg.sh)।
# তারপর আগের মতো সই করে তুলুন (help rozpkg); index.txt-এর দুই লাইন ports/packages/bundled.txt-এ।
#
# লাগে: meson ≥ 1.4 (Ubuntu-র apt-এরটা পুরোনো হলে এই script ~/opt/rozos-meson-এ python venv বানিয়ে pip দিয়ে আনে —
# তার জন্য sudo apt install python3-venv), ninja (sudo apt install ninja-build), pkg-config, curl, patch।
# সোর্স আগে থেকে নামানো থাকলে (ইন্টারনেট ছাড়াই): GLIB_TARBALL=… PIXMAN_TARBALL=… PCRE2_TARBALL=… LIBFFI_TARBALL=…
#
# পরিবেশ চলক: PREFIX (~/opt/rozos-cross), SYSROOT (~/opt/rozos-sysroot), SRC_DIR (~/src/rozos-qemu-deps), JOBS (nproc),
#             GCC_SRC (GCC-র সোর্স — তার config.sub "rozos" চেনে; ডিফল্ট ~/src/rozos-toolchain/gcc-15.3.0), PKG_REV
set -euo pipefail

PCRE2_V=10.48
PCRE2_FILE=pcre2-$PCRE2_V.tar.bz2
PCRE2_SHA=b6c68fdf6f3ac31388b50aa89ff0fc49c00c987c16e7b5146491d12003f2c8ed
PCRE2_URLS=("https://github.com/PCRE2Project/pcre2/releases/download/pcre2-$PCRE2_V/$PCRE2_FILE")
LIBFFI_V=3.5.2
LIBFFI_FILE=libffi-$LIBFFI_V.tar.gz
LIBFFI_SHA=f3a3082a23b37c293a4fcd1053147b371f2ff91fa7ea1b2a52e335676bac82dc
LIBFFI_URLS=("https://github.com/libffi/libffi/releases/download/v$LIBFFI_V/$LIBFFI_FILE")
PIXMAN_V=0.46.4
PIXMAN_FILE=pixman-$PIXMAN_V.tar.gz
PIXMAN_SHA=d09c44ebc3bd5bee7021c79f922fe8fb2fb57f7320f55e97ff9914d2346a591c
PIXMAN_URLS=("https://cairographics.org/releases/$PIXMAN_FILE" "https://www.x.org/releases/individual/lib/$PIXMAN_FILE")
GLIB_V=2.90.3
GLIB_FILE=glib-$GLIB_V.tar.xz
GLIB_SHA=03210c169b2e5f122fd7e12070c7423f4fbf9139cecdeb9c6a11ef4d46773574
GLIB_URLS=("https://download.gnome.org/sources/glib/${GLIB_V%.*}/$GLIB_FILE")

TARGET=x86_64-rozos
ROZOS="$(cd "$(dirname "$0")/.." && pwd)"
PREFIX="${PREFIX:-$HOME/opt/rozos-cross}"
SYSROOT="${SYSROOT:-$HOME/opt/rozos-sysroot}"
SRC_DIR="${SRC_DIR:-$HOME/src/rozos-qemu-deps}"
GCC_SRC="${GCC_SRC:-$HOME/src/rozos-toolchain/gcc-15.3.0}"
JOBS="${JOBS:-$(nproc)}"
STAGE="$SRC_DIR/stage"                      # প্রতিটা লাইব্রেরি আলাদা: stage/pcre2, stage/libffi ... (প্যাকেজের জন্য)
export PATH="$PREFIX/bin:$PATH"

log() { printf '\n\033[1;36m[qemu-deps]\033[0m %s\n' "$*" >&2; }
die() { printf '\033[1;31m[qemu-deps]\033[0m %s\n' "$*" >&2; exit 1; }

# meson ≥ 1.4: সিস্টেমেরটা, নইলে ~/opt/rozos-meson (venv)
MESON=""
find_meson() {
    local m v
    for m in meson "$HOME/opt/rozos-meson/bin/meson"; do
        command -v "$m" >/dev/null 2>&1 || continue
        v=$("$m" --version 2>/dev/null || echo 0)
        if [ "$(printf '%s\n1.4.0\n' "$v" | sort -V | head -1)" = "1.4.0" ]; then MESON=$m; return 0; fi
    done
    log "meson ≥ 1.4 নেই — ~/opt/rozos-meson-এ venv বানিয়ে pip দিয়ে আনা হচ্ছে"
    python3 -m venv "$HOME/opt/rozos-meson" || die "python3 venv বানানো গেল না — sudo apt install python3-venv"
    "$HOME/opt/rozos-meson/bin/pip" install -q 'meson>=1.4' || die "pip দিয়ে meson আনা গেল না (ইন্টারনেট?)"
    MESON="$HOME/opt/rozos-meson/bin/meson"
}

check_tools() {
    command -v $TARGET-gcc >/dev/null || die "$TARGET-gcc নেই — আগে ./toolchain/build-rozos-toolchain.sh cross"
    [ -f "$GCC_SRC/config.sub" ] || die "$GCC_SRC/config.sub নেই (GCC-র সোর্স, 'rozos' চেনে) — GCC_SRC=… দিন"
    local t
    for t in ninja pkg-config curl patch make; do
        command -v $t >/dev/null || die "$t নেই — sudo apt install ninja-build pkg-config curl patch make"
    done
    [ -f "$ROZOS/build/libc/libc.a" ] || die "আগে rozOS ফোল্ডারে  make CROSS=  (libc)"
    [ -f "$ROZOS/build/zlib/libz.a" ] || die "আগে rozOS ফোল্ডারে  make CROSS=  (zlib: ./toolchain/get-zlib.sh)"
    find_meson
}

# একটা সোর্স: NAME_TARBALL থাকলে সেটা, নইলে SRC_DIR-এ থাকলে সেটা, নইলে URL; sha256 মেলাতেই হবে
fetch() {
    local file=$1 sha=$2 local_tb=$3; shift 3
    local out="$SRC_DIR/$file" got url
    mkdir -p "$SRC_DIR"
    if [ -n "$local_tb" ]; then cp "$local_tb" "$out.part" && mv "$out.part" "$out"; fi
    if [ ! -s "$out" ]; then
        for url in "$@"; do
            log "ডাউনলোড: $url"
            if curl -fL --retry 3 -o "$out.part" "$url"; then mv "$out.part" "$out"; break; fi
        done
        rm -f "$out.part"
        [ -s "$out" ] || die "$file আনা গেল না — হাতে নামিয়ে X_TARBALL=পথ দিন (উপরে দেখুন)"
    fi
    got=$(sha256sum "$out" | cut -d' ' -f1)
    [ "$got" = "$sha" ] || { rm -f "$out"; die "$file-এর sha256 মেলেনি: পাওয়া $got, আশা $sha — মুছে থামানো হলো"; }
}

# খোলা (আগে খোলা থাকলে সেটাই), ফোল্ডারের পথ stdout-এ
unpack() {
    local tb=$1 dir
    dir=$(tar tf "$SRC_DIR/$tb" | head -1 | cut -d/ -f1)
    [ -d "$SRC_DIR/$dir" ] || { log "খোলা: $tb"; tar xf "$SRC_DIR/$tb" -C "$SRC_DIR"; }
    echo "$SRC_DIR/$dir"
}

sources() {
    fetch "$PCRE2_FILE" "$PCRE2_SHA" "${PCRE2_TARBALL:-}" "${PCRE2_URLS[@]}"
    fetch "$LIBFFI_FILE" "$LIBFFI_SHA" "${LIBFFI_TARBALL:-}" "${LIBFFI_URLS[@]}"
    fetch "$PIXMAN_FILE" "$PIXMAN_SHA" "${PIXMAN_TARBALL:-}" "${PIXMAN_URLS[@]}"
    fetch "$GLIB_FILE" "$GLIB_SHA" "${GLIB_TARBALL:-}" "${GLIB_URLS[@]}"
}

# sysroot: rozlibc (build-rozos-toolchain.sh sysroot) + rozOS-এর zlib (gio চায়) + meson-এর cross file
prepare() {
    "$ROZOS/toolchain/build-rozos-toolchain.sh" sysroot
    mkdir -p "$SYSROOT/usr/lib/pkgconfig" "$SYSROOT/usr/include"
    cp "$ROZOS/build/zlib/libz.a" "$SYSROOT/usr/lib/"
    cp "$ROZOS/ports/zlib/src/zlib.h" "$ROZOS/ports/zlib/src/zconf.h" "$SYSROOT/usr/include/"
    local zv
    zv=$(sed -n 's/^#define ZLIB_VERSION "\(.*\)"/\1/p' "$ROZOS/ports/zlib/src/zlib.h")
    printf 'prefix=/usr\nlibdir=${prefix}/lib\nincludedir=${prefix}/include\n\nName: zlib\nDescription: zlib compression library\nVersion: %s\nLibs: -L${libdir} -lz\nCflags: -I${includedir}\n' \
        "$zv" > "$SYSROOT/usr/lib/pkgconfig/zlib.pc"
    cat > "$SRC_DIR/rozos-cross.ini" <<EOF
# rozOS — meson-এর cross file (toolchain/build-qemu-deps.sh লেখে)
[binaries]
c = '$TARGET-gcc'
cpp = '$TARGET-g++'
ar = '$TARGET-ar'
strip = '$TARGET-strip'
ranlib = '$TARGET-ranlib'
pkg-config = 'pkg-config'

[properties]
sys_root = '$SYSROOT'
pkg_config_libdir = ['$SYSROOT/usr/lib/pkgconfig']
needs_exe_wrapper = true

[host_machine]
system = 'rozos'
cpu_family = 'x86_64'
cpu = 'x86_64'
endian = 'little'
EOF
}

# autotools-এর লাইব্রেরি: বানিয়ে stage/NAME আর sysroot-এ বসানো (পরের লাইব্রেরি sysroot থেকে পায়)
autotools_lib() {
    local name=$1 src=$2; shift 2
    log "$name (rozOS-এর জন্য)"
    cp "$GCC_SRC/config.sub" "$src/config.sub"        # পুরোনো config.sub "rozos" চেনে না
    rm -rf "$SRC_DIR/bld-$name" "$STAGE/$name"
    mkdir -p "$SRC_DIR/bld-$name"
    ( cd "$SRC_DIR/bld-$name" &&
      "$src/configure" --host=$TARGET --build="$("$GCC_SRC/config.guess")" --prefix=/usr \
          --disable-shared --enable-static "$@" &&
      make -j"$JOBS" && make install DESTDIR="$STAGE/$name" && make install DESTDIR="$SYSROOT" )
}

meson_lib() {
    local name=$1 src=$2; shift 2
    log "$name (rozOS-এর জন্য, meson)"
    rm -rf "$SRC_DIR/bld-$name" "$STAGE/$name"
    "$MESON" setup "$SRC_DIR/bld-$name" "$src" --cross-file "$SRC_DIR/rozos-cross.ini" --prefix=/usr \
        --default-library=static --buildtype=release --wrap-mode=nofallback "$@"
    ninja -C "$SRC_DIR/bld-$name" -j"$JOBS"
    DESTDIR="$STAGE/$name" "$MESON" install -C "$SRC_DIR/bld-$name" --no-rebuild --quiet
    DESTDIR="$SYSROOT" "$MESON" install -C "$SRC_DIR/bld-$name" --no-rebuild --quiet
}

build() {
    check_tools
    sources
    prepare
    local pcre2 libffi pixman glib
    pcre2=$(unpack "$PCRE2_FILE"); libffi=$(unpack "$LIBFFI_FILE")
    pixman=$(unpack "$PIXMAN_FILE"); glib=$(unpack "$GLIB_FILE")
    # pcre2: শুধু ৮-বিট (glib-এর GRegex); JIT নয় (লেখা-চলা মেমোরি লাগে)
    autotools_lib pcre2 "$pcre2" --enable-pcre2-8 --disable-pcre2-16 --disable-pcre2-32 --disable-jit \
        --disable-pcre2grep-libz --disable-pcre2grep-libbz2 --disable-pcre2test-libreadline
    autotools_lib libffi "$libffi" --disable-docs --disable-exec-static-tramp
    meson_lib pixman "$pixman" -Dtests=disabled -Ddemos=disabled -Dgtk=disabled -Dlibpng=disabled -Dopenmp=disabled
    # glib: rozOS-এর ছোট প্যাচ একবার (চিহ্ন ফাইল)
    if [ ! -f "$glib/.rozos-patched" ]; then
        log "glib-এ ports/glib/rozos.patch"
        patch -d "$glib" -p1 < "$ROZOS/ports/glib/rozos.patch"
        touch "$glib/.rozos-patched"
    fi
    meson_lib glib "$glib" -Dtests=false -Dintrospection=disabled -Dnls=disabled -Dselinux=disabled -Dxattr=false \
        -Dlibmount=disabled -Dman-pages=disabled -Dsysprof=disabled -Ddocumentation=false -Dlibelf=disabled \
        -Dglib_debug=disabled
}

# stage/X থেকে প্যাকেজের ফাইল (শুধু যা rozOS-এ কাজের: .la, man, python-এর script বাদ — rozOS-এ python নেই)
copy_tree() {
    local from=$1 to=$2
    [ -d "$from" ] || return 0
    mkdir -p "$to"
    cp -a "$from/." "$to/"
}

pkg() {
    local g="$SRC_DIR/pkg-glib" p="$SRC_DIR/pkg-pixman" b f
    [ -f "$STAGE/glib/usr/lib/libglib-2.0.a" ] && [ -f "$STAGE/pixman/usr/lib/libpixman-1.a" ] || die "আগে: $0 build"
    command -v $TARGET-strip >/dev/null || die "$TARGET-strip নেই"
    log "প্যাকেজ glib ($GLIB_V, pcre2 $PCRE2_V আর libffi $LIBFFI_V সহ)"
    rm -rf "$g" "$p"
    for b in pcre2 libffi glib; do
        copy_tree "$STAGE/$b/usr/include" "$g/usr/include"
        copy_tree "$STAGE/$b/usr/lib" "$g/usr/lib"
        copy_tree "$STAGE/$b/usr/share/glib-2.0/schemas" "$g/usr/share/glib-2.0/schemas"
    done
    find "$g/usr/lib" -name '*.la' -delete
    mkdir -p "$g/usr/bin"
    for f in gio gdbus gsettings gresource gapplication gio-querymodules glib-compile-resources glib-compile-schemas \
             pcre2grep pcre2test; do
        for b in glib pcre2; do
            [ -f "$STAGE/$b/usr/bin/$f" ] && $TARGET-strip -o "$g/usr/bin/$f" "$STAGE/$b/usr/bin/$f"
        done
    done
    for f in "$g"/usr/lib/*.a; do $TARGET-strip -g "$f"; done
    mkdir -p "$g/usr/share/doc/glib"
    cp "$ROZOS/ports/glib/README.txt" "$g/usr/share/doc/glib/README.txt"
    cp "$SRC_DIR/glib-$GLIB_V/COPYING" "$g/usr/share/doc/glib/COPYING-glib.txt"
    cp "$SRC_DIR/pcre2-$PCRE2_V/LICENCE.md" "$g/usr/share/doc/glib/LICENCE-pcre2.md"
    cp "$SRC_DIR/libffi-$LIBFFI_V/LICENSE" "$g/usr/share/doc/glib/LICENSE-libffi.txt"
    log "প্যাকেজ pixman ($PIXMAN_V)"
    copy_tree "$STAGE/pixman/usr/include" "$p/usr/include"
    copy_tree "$STAGE/pixman/usr/lib" "$p/usr/lib"
    $TARGET-strip -g "$p/usr/lib/libpixman-1.a"
    mkdir -p "$p/usr/share/doc/pixman"
    cp "$SRC_DIR/pixman-$PIXMAN_V/COPYING" "$p/usr/share/doc/pixman/COPYING.txt"
    cd "$ROZOS"
    MKPKG_GZ=1 ports/packages/mkpkg.sh glib "$GLIB_V${PKG_REV:-}" "$g" \
        "GLib $GLIB_V - C utility, object and I/O libraries (with pcre2, libffi; help glib)"
    MKPKG_GZ=1 ports/packages/mkpkg.sh pixman "$PIXMAN_V${PKG_REV:-}" "$p" \
        "pixman $PIXMAN_V - pixel compositing library (help glib)"
    log "তৈরি: dist/packages/glib-$GLIB_V${PKG_REV:-}.tar.gz, pixman-$PIXMAN_V${PKG_REV:-}.tar.gz — index.txt-এর দুই লাইন bundled.txt-এ"
}

case "${1:-all}" in
    sources) sources ;;
    build)   build ;;
    pkg)     pkg ;;
    all)     build; pkg ;;
    *) echo "usage: $0 [all|sources|build|pkg]" >&2; exit 2 ;;
esac
