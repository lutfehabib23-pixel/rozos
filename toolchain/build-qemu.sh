#!/usr/bin/env bash
# rozOS — QEMU rozOS-এর ভেতরে চলার জন্য (ধাপ ৪২aw; QEMU পোর্টের Q2): qemu-system-x86_64, TCG (সফটওয়্যার CPU), -nographic
#
# ক্রস টুলচেইন আর আগের ধাপের লাইব্রেরি (./toolchain/build-qemu-deps.sh: glib, pixman sysroot-এ) দিয়ে QEMU 11.2.0
# static বানায়, তারপর rozpkg প্যাকেজ "qemu": /usr/bin/qemu-system-x86_64, /usr/bin/qemu-img আর /usr/share/qemu-এ
# x86-এর BIOS (SeaBIOS), VGA আর নেটওয়ার্ক কার্ডের ROM। rozOS-এ:  qemu-system-x86_64 -nographic -cdrom my.iso  (help qemu)
#
# ব্যবহার (rozOS ফোল্ডার থেকে, আগে  make CROSS=  আর  ./toolchain/build-qemu-deps.sh build):
#   ./toolchain/build-qemu.sh          সব: সোর্স → configure → build → প্যাকেজ
#   ./toolchain/build-qemu.sh build    শুধু বানানো
#   ./toolchain/build-qemu.sh pkg      শুধু প্যাকেজ (আগের build থেকে)
# ফল: dist/packages/qemu-11.2.0.tar.gz আর index.txt (সই আপনার চাবিতে); তারপর আগের মতো তুলুন, লাইনটা bundled.txt-এ।
#
# ধাপ ৪২az (Q3): জানালা — QEMU-র SDL2 UI, rozOS-এর sdl3 প্যাকেজের libSDL2.a (sdl2-compat, ভেতরে SDL3) আর librozgfx দিয়ে
# static; ছবির জন্য pixman। sdl3 প্যাকেজ dist/packages-এ থাকতে হয় (index.txt-এর sha256 মিলিয়ে, নইলে
# CROSS= ./ports/packages/build-sdl3.sh) — খোলা হয় $SRC_DIR/sdl-এ, sysroot-এ নয়। SDL_PKG=পথ দিয়ে অন্য ফাইল।
# এখনো নেই: নেটওয়ার্ক (slirp), KVM (rozOS-এ নেই — সব TCG), OpenGL (virgl)। সোর্স আগে নামানো থাকলে:
# QEMU_TARBALL=/path/qemu-11.2.0.tar.xz। লাগে: python3 আর python3-venv (QEMU-র configure নিজের meson বসায়), ninja, pkg-config।
# পরিবেশ চলক: PREFIX, SYSROOT, SRC_DIR (~/src/rozos-qemu), JOBS, PKG_REV — build-qemu-deps.sh-এর মতো।
set -euo pipefail

QEMU_V=11.2.0
QEMU_FILE=qemu-$QEMU_V.tar.xz
QEMU_SHA=baae6eac4a6dbeffaff194e23f0fe7f72514480071bb2d0f0e9b70c3b4aaded5
QEMU_URLS=("https://download.qemu.org/$QEMU_FILE")

TARGET=x86_64-rozos
ROZOS="$(cd "$(dirname "$0")/.." && pwd)"
PREFIX="${PREFIX:-$HOME/opt/rozos-cross}"
SYSROOT="${SYSROOT:-$HOME/opt/rozos-sysroot}"
SRC_DIR="${SRC_DIR:-$HOME/src/rozos-qemu}"
JOBS="${JOBS:-$(nproc)}"
BLD="$SRC_DIR/bld-qemu"
SDL_DIR="$SRC_DIR/sdl"                 # ধাপ ৪২az: SDL2 + librozgfx, শুধু QEMU-র build-এর জন্য
PKG_REV="${PKG_REV--r1}"               # ধাপ ৪২az: জানালাসহ = 11.2.0-r1 (আগে: 11.2.0)
export PATH="$SRC_DIR/bin:$PREFIX/bin:$PATH"

# প্যাকেজে যাওয়া firmware (x86, BIOS বুট) — বাকি স্থাপত্যের (ARM, PPC ...) ফাইল বাদ
FIRMWARE="bios-256k.bin bios.bin kvmvapic.bin linuxboot_dma.bin multiboot_dma.bin pvh.bin
          vgabios.bin vgabios-stdvga.bin vgabios-cirrus.bin vgabios-bochs-display.bin vgabios-virtio.bin vgabios-ramfb.bin
          efi-e1000.rom efi-e1000e.rom efi-virtio.rom efi-rtl8139.rom"

log() { printf '\n\033[1;36m[qemu]\033[0m %s\n' "$*" >&2; }
die() { printf '\033[1;31m[qemu]\033[0m %s\n' "$*" >&2; exit 1; }

check_tools() {
    local t
    command -v $TARGET-gcc >/dev/null || die "$TARGET-gcc নেই — আগে ./toolchain/build-rozos-toolchain.sh cross"
    for t in ninja pkg-config curl patch make python3; do
        command -v $t >/dev/null || die "$t নেই — sudo apt install ninja-build pkg-config curl patch make python3 python3-venv"
    done
    python3 -c 'import venv, ensurepip' 2>/dev/null || die "python3-venv নেই — sudo apt install python3-venv"
    [ -f "$ROZOS/build/libc/libc.a" ] || die "আগে rozOS ফোল্ডারে  make CROSS="
    [ -f "$SYSROOT/usr/lib/libglib-2.0.a" ] || die "glib sysroot-এ নেই — আগে ./toolchain/build-qemu-deps.sh build"
    [ -f "$SYSROOT/usr/lib/libpixman-1.a" ] || die "pixman sysroot-এ নেই — আগে ./toolchain/build-qemu-deps.sh build"
    [ -f "$ROZOS/build/userland/lib/librozgfx.a" ] || die "librozgfx নেই — আগে rozOS ফোল্ডারে  make CROSS="
}

# ধাপ ৪২az: SDL2 (জানালা) — sdl3 প্যাকেজ থেকে lib আর হেডার $SDL_DIR-এ, সাথে librozgfx; sdl2.pc পুরো পথে
sdl_tree() {
    local line want f got ver
    f="${SDL_PKG:-}"
    line=$(grep '^sdl3 ' "$ROZOS/dist/packages/index.txt" 2>/dev/null | head -1 || true)
    if [ -z "$f" ]; then
        [ -n "$line" ] || die "dist/packages/index.txt-এ sdl3 নেই — আগে  CROSS= ./ports/packages/build-sdl3.sh  (বা SDL_PKG=পথ)"
        f="$ROZOS/dist/packages/$(echo "$line" | cut -d' ' -f5)"
    fi
    [ -s "$f" ] || die "$f নেই — আগে  CROSS= ./ports/packages/build-sdl3.sh  (বা SDL_PKG=পথ)"
    if [ -z "${SDL_PKG:-}" ]; then
        want=$(echo "$line" | cut -d' ' -f3)
        got=$(sha256sum "$f" | cut -d' ' -f1)
        [ "$got" = "$want" ] || die "$(basename "$f")-এর sha256 index.txt-এর সাথে মেলেনি"
    fi
    log "SDL: $(basename "$f") থেকে (libSDL2.a, হেডার) → $SDL_DIR"
    rm -rf "$SDL_DIR"
    mkdir -p "$SDL_DIR/pkgconfig"
    tar xzf "$f" -C "$SDL_DIR" ./usr/lib/libSDL2.a ./usr/include/SDL2
    cp "$ROZOS/build/userland/lib/librozgfx.a" "$SDL_DIR/usr/lib/"
    ver=$(tar xzf "$f" -O ./usr/lib/pkgconfig/sdl2.pc | sed -n 's/^Version: *//p')
    # libSDL2.a-র ভেতরেই SDL3 (নাম বদলানো, ROZSDL3_*), তাই -lSDL3 লাগে না; rozOS-এর ভিডিও ড্রাইভার librozgfx-এ
    printf '%s
' "Name: sdl2" "Description: SDL2 API via sdl2-compat (rozOS, static) - for the QEMU build only"         "Version: $ver" "Libs: -L$SDL_DIR/usr/lib -lSDL2 -lrozgfx -lm"         "Cflags: -I$SDL_DIR/usr/include/SDL2 -D_REENTRANT" > "$SDL_DIR/pkgconfig/sdl2.pc"
}

source_tree() {
    local out="$SRC_DIR/$QEMU_FILE" got url
    mkdir -p "$SRC_DIR"
    if [ -n "${QEMU_TARBALL:-}" ]; then cp "$QEMU_TARBALL" "$out.part" && mv "$out.part" "$out"; fi
    if [ ! -s "$out" ]; then
        for url in "${QEMU_URLS[@]}"; do
            log "ডাউনলোড: $url"
            if curl -fL --retry 3 -o "$out.part" "$url"; then mv "$out.part" "$out"; break; fi
        done
        rm -f "$out.part"
        [ -s "$out" ] || die "$QEMU_FILE আনা গেল না — হাতে নামিয়ে QEMU_TARBALL=পথ দিন"
    fi
    got=$(sha256sum "$out" | cut -d' ' -f1)
    [ "$got" = "$QEMU_SHA" ] || { rm -f "$out"; die "$QEMU_FILE-এর sha256 মেলেনি: পাওয়া $got, আশা $QEMU_SHA — মুছে থামানো হলো"; }
    if [ ! -d "$SRC_DIR/qemu-$QEMU_V" ]; then
        log "খোলা: $QEMU_FILE"
        tar xf "$out" -C "$SRC_DIR"
    fi
    if [ ! -f "$SRC_DIR/qemu-$QEMU_V/.rozos-patched" ]; then
        log "QEMU-তে ports/qemu/rozos.patch"
        patch -d "$SRC_DIR/qemu-$QEMU_V" -p1 < "$ROZOS/ports/qemu/rozos.patch"
        touch "$SRC_DIR/qemu-$QEMU_V/.rozos-patched"
    fi
}

# QEMU-র configure "CROSS-pkg-config" খোঁজে — sysroot-এর .pc ফাইল, static লিংকের জন্য --static
# ধাপ ৪২az: sdl2 চাইলে $SDL_DIR-এর sdl2.pc (পুরো পথ, তাই sysroot যোগ হয় না)
pkgconfig_wrapper() {
    mkdir -p "$SRC_DIR/bin"
    cat > "$SRC_DIR/bin/$TARGET-pkg-config" <<EOF
#!/bin/sh
# rozOS — toolchain/build-qemu.sh লেখে: sysroot-এর লাইব্রেরি (glib, pixman ...); sdl2: $SDL_DIR (ধাপ ৪২az)
for a in "\$@"; do
    case "\$a" in sdl2|sdl2[!_a-zA-Z]*) exec env PKG_CONFIG_LIBDIR='$SDL_DIR/pkgconfig' pkg-config --static "\$@" ;; esac
done
PKG_CONFIG_SYSROOT_DIR='$SYSROOT' PKG_CONFIG_LIBDIR='$SYSROOT/usr/lib/pkgconfig' exec pkg-config --static "\$@"
EOF
    chmod +x "$SRC_DIR/bin/$TARGET-pkg-config"
}

build() {
    check_tools
    source_tree
    "$ROZOS/toolchain/build-rozos-toolchain.sh" sysroot      # এখনকার rozlibc (ধাপ ৪২aw: daemon, ptsname ...)
    sdl_tree
    pkgconfig_wrapper
    log "QEMU $QEMU_V configure (x86_64-softmmu, TCG, SDL, static)"
    rm -rf "$BLD"
    mkdir -p "$BLD"
    # --without-default-features: শুধু যা বলা হলো (hmp = মানুষের monitor: Ctrl+A C, -monitor stdio); --disable-download:
    # সব subproject tarball-এর ভেতরেই
    # coroutine: sigaltstack (rozOS-এ ucontext নেই); fdt x86-এ লাগে না; PIE নয় (rozOS-এর static প্রোগ্রামের মতো)
    # ধাপ ৪২az: sdl = জানালা, pixman = ছবি (আগে বন্ধ ছিল); OpenGL আর SDL_image নয়
    ( cd "$BLD" && "$SRC_DIR/qemu-$QEMU_V/configure" --cross-prefix=$TARGET- --prefix=/usr \
        --target-list=x86_64-softmmu --without-default-features --enable-tcg --enable-tools --enable-hmp \
        --disable-docs --disable-werror --static --disable-pie --disable-rust --disable-download \
        --with-coroutine=sigaltstack --disable-fdt \
        --enable-sdl --enable-pixman --disable-opengl --disable-sdl-image )
    log "QEMU build (অনেকক্ষণ লাগে)"
    ninja -C "$BLD" -j"$JOBS"
}

pkg() {
    local p="$SRC_DIR/pkg-qemu" src="$SRC_DIR/qemu-$QEMU_V" f
    [ -f "$BLD/qemu-system-x86_64" ] || die "আগে: $0 build"
    log "প্যাকেজ qemu $QEMU_V"
    rm -rf "$p"
    mkdir -p "$p/usr/bin" "$p/usr/share/qemu" "$p/usr/share/doc/qemu"
    $TARGET-strip -o "$p/usr/bin/qemu-system-x86_64" "$BLD/qemu-system-x86_64"
    [ -f "$BLD/qemu-img" ] && $TARGET-strip -o "$p/usr/bin/qemu-img" "$BLD/qemu-img"
    for f in $FIRMWARE; do
        [ -f "$src/pc-bios/$f" ] || die "firmware নেই: pc-bios/$f"
        cp "$src/pc-bios/$f" "$p/usr/share/qemu/"
    done
    cp "$src/COPYING" "$p/usr/share/doc/qemu/COPYING.txt"
    cp "$src/LICENSE" "$p/usr/share/doc/qemu/LICENSE.txt"
    cp "$ROZOS/ports/qemu/README.txt" "$p/usr/share/doc/qemu/README.txt"
    cd "$ROZOS"
    MKPKG_GZ=1 ports/packages/mkpkg.sh qemu "$QEMU_V${PKG_REV:-}" "$p" \
        "QEMU $QEMU_V - PC emulator (qemu-system-x86_64, TCG, window; help qemu)"
    log "তৈরি: dist/packages/qemu-$QEMU_V${PKG_REV:-}.tar.gz — index.txt-এর লাইন bundled.txt-এ"
}

case "${1:-all}" in
    build) build ;;
    pkg)   pkg ;;
    all)   build; pkg ;;
    *) echo "usage: $0 [all|build|pkg]" >&2; exit 2 ;;
esac
