#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — llama.cpp (https://github.com/ggml-org/llama.cpp, MIT) থেকে rozpkg প্যাকেজ "llama" (ধাপ ৩৭খ):
# librozai-র ইঞ্জিন rozaid — নিজের পিসিতে AI, ইন্টারনেট ছাড়া, শুধু CPU।
#
#   ./ports/packages/build-llama.sh        (রিপোর মূল থেকে; আগে `make CROSS=`)
#
# লাগে: rozOS-এর ক্রস C++ টুলচেইন (x86_64-rozos-g++ + libstdc++) — ./toolchain/build-rozos-toolchain.sh cross
# আর cmake, git। মডেল প্যাকেজে নয় — rozOS-এ `rozai pull gemma3-4b` (Hugging Face থেকে)।
#
# ফল (dist/packages/llama-VERSION.tar.gz):
#   /usr/bin/rozaid                     CPU দেখে নিচের একটা চালায় (ports/llama/rozaid-launch.c — rozlibc-র C)
#   /usr/libexec/rozai/rozaid-avx2      AVX2+FMA+F16C (আসল পিসি)
#   /usr/libexec/rozai/rozaid-sse       SSE2 (QEMU, পুরোনো CPU)
#   /usr/share/doc/llama/{README.txt,LICENSE}
#   /usr/bin/rozsearch                  ধাপ ৩৭ঘ: অর্থ দিয়ে ফাইল খোঁজা (SQLite + sqlite-vec + librozai — C)
# librozai (rozai.h, -lrozai), rozai কমান্ড আর মডেলের তালিকা rozOS-এই আছে (help rozai)।
# ধাপ ৩৭ঘ: rozsearch-এর জন্য SQLite-এর amalgamation লাগে (আগে ./ports/packages/build-sqlite.sh একবার) আর
# sqlite-vec (https://github.com/asg017/sqlite-vec, MIT/Apache-2.0 — নিচের commit-এ আটকানো)।
set -euo pipefail

TAG=b13458
VERSION=0.$TAG               # llama.cpp-র নিজের সংস্করণ নম্বর নেই — build নম্বর
PKGREL=5                     # ধাপ ৩৭ঘ: খোঁজার মডেলের আলাদা জায়গা + rozsearch; ৩৭ঙ: rozsearch ছবি/PDF-এর লেখা পড়ে; ৩৭ঢ: Gemma 4-এর চ্যাট ফরম্যাট; ৩৭ণ: ভাবনা লুকানো
COMMIT=611fd6b581083b87cd1d6eac6c2c5e4d06973513
URL=https://github.com/ggml-org/llama.cpp.git
SRC=ports/packages/src/llama.cpp-$TAG
SQLITE_AMAL=ports/packages/src/sqlite-3.54.1/amalgamation
VEC_VERSION=0.1.9
VEC_COMMIT=e9f598abfa0c06b328d8fe5da9c3760cce74be10
VEC_URL=https://github.com/asg017/sqlite-vec.git
VEC_SRC=ports/packages/src/sqlite-vec-$VEC_VERSION
WORK=build/packages/llama
CROSSDIR=${CROSSDIR:-$HOME/opt/rozos-cross}
export PATH="$CROSSDIR/bin:$PATH"
XCC=${XCC:-x86_64-rozos-gcc}
XCXX=${XCXX:-x86_64-rozos-g++}
XSTRIP=${XSTRIP:-x86_64-rozos-strip}
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/crt0.o build/userland/lib/librozai.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
for t in "$XCC" "$XCXX" "$CC" cmake git; do
    command -v "$t" >/dev/null || { echo "$t নেই — ক্রস টুলচেইন: ./toolchain/build-rozos-toolchain.sh cross; sudo apt install cmake git" >&2; exit 1; }
done

[ -f "$SQLITE_AMAL/sqlite3.c" ] || { echo "SQLite-এর amalgamation নেই — আগে ./ports/packages/build-sqlite.sh চালান" >&2; exit 1; }
if [ ! -f "$VEC_SRC/.rozos-commit" ] || [ "$(cat "$VEC_SRC/.rozos-commit")" != "$VEC_COMMIT" ]; then
    echo "  FETCH   $VEC_URL (v$VEC_VERSION)"
    rm -rf "$VEC_SRC"
    git -c advice.detachedHead=false clone -q --depth 1 --branch "v$VEC_VERSION" "$VEC_URL" "$VEC_SRC"
    GOT=$(git -C "$VEC_SRC" rev-parse HEAD)
    [ "$GOT" = "$VEC_COMMIT" ] || { echo "sqlite-vec commit মেলেনি: পাওয়া $GOT, আশা $VEC_COMMIT" >&2; rm -rf "$VEC_SRC"; exit 1; }
    echo "$VEC_COMMIT" > "$VEC_SRC/.rozos-commit"
fi

if [ ! -f "$SRC/.rozos-commit" ] || [ "$(cat "$SRC/.rozos-commit")" != "$COMMIT" ]; then
    if [ -d "$SRC/.git" ] && [ "$(git -C "$SRC" rev-parse HEAD 2>/dev/null)" = "$COMMIT" ]; then
        echo "$COMMIT" > "$SRC/.rozos-commit"
    else
        echo "  FETCH   $URL ($TAG)"
        rm -rf "$SRC"
        git -c advice.detachedHead=false clone -q --depth 1 --branch "$TAG" "$URL" "$SRC"
        GOT=$(git -C "$SRC" rev-parse HEAD)
        [ "$GOT" = "$COMMIT" ] || { echo "llama.cpp commit মেলেনি: পাওয়া $GOT, আশা $COMMIT" >&2; rm -rf "$SRC"; exit 1; }
        echo "$COMMIT" > "$SRC/.rozos-commit"
    fi
fi

TOP=$(pwd)
mkdir -p "$WORK/lib"
x86_64-rozos-ar rc "$WORK/lib/libdl.a"          # -ldl চাইলে: rozlibc-তে dlopen libc-তেই
cat > "$WORK/rozos.cmake" <<CM
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER $XCC)
set(CMAKE_CXX_COMPILER $XCXX)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_FLAGS "-D__rozos__=1 -Dalloca=__builtin_alloca" CACHE STRING "")
set(CMAKE_CXX_FLAGS "-D__rozos__=1 -Dalloca=__builtin_alloca" CACHE STRING "")
set(CMAKE_EXE_LINKER_FLAGS "-static -pthread -L$TOP/$WORK/lib" CACHE STRING "")
set(THREADS_PREFER_PTHREAD_FLAG ON)
CM

# $1 = নাম (avx2|sse), বাকি = ggml-এর CPU অপশন
build_variant() {
    local v=$1; shift
    echo "  CMAKE   libllama ($v)"
    cmake -S "$SRC" -B "$WORK/$v" -DCMAKE_TOOLCHAIN_FILE="$TOP/$WORK/rozos.cmake" -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_SHARED_LIBS=OFF -DGGML_NATIVE=OFF -DGGML_OPENMP=OFF -DGGML_BACKEND_DL=OFF -DGGML_CPU_ALL_VARIANTS=OFF \
        -DGGML_CCACHE=OFF -DLLAMA_CURL=OFF -DLLAMA_BUILD_TESTS=OFF -DLLAMA_BUILD_EXAMPLES=OFF -DLLAMA_BUILD_TOOLS=OFF \
        -DLLAMA_BUILD_SERVER=OFF -DLLAMA_BUILD_COMMON=OFF "$@" >"$WORK/$v-cmake.log" 2>&1 \
        || { tail -25 "$WORK/$v-cmake.log"; exit 1; }
    echo "  MAKE    libllama ($v, $JOBS jobs)"
    cmake --build "$WORK/$v" --target llama -j "$JOBS" >"$WORK/$v-build.log" 2>&1 \
        || { grep -m5 -B3 -A8 "error" "$WORK/$v-build.log"; exit 1; }
    echo "  CXX     rozaid ($v)"
    "$XCXX" -D__rozos__=1 -Dalloca=__builtin_alloca -O2 -std=c++17 -Wno-deprecated-declarations \
        -I"$SRC/include" -I"$SRC/ggml/include" -c ports/llama/rozaid.cpp -o "$WORK/$v/rozaid.o"
    "$XCXX" -static -pthread -L"$TOP/$WORK/lib" "$WORK/$v/rozaid.o" -o "$WORK/$v/rozaid" \
        "$WORK/$v/src/libllama.a" "$WORK/$v/ggml/src/libggml.a" "$WORK/$v/ggml/src/libggml-cpu.a" \
        "$WORK/$v/ggml/src/libggml-base.a" -lm
}
build_variant avx2 -DGGML_SSE42=ON -DGGML_AVX=ON -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON -DGGML_BMI2=ON
build_variant sse  -DGGML_SSE42=OFF -DGGML_AVX=OFF -DGGML_AVX2=OFF -DGGML_FMA=OFF -DGGML_F16C=OFF -DGGML_BMI2=OFF

ROOT="$WORK/root"
rm -rf "$ROOT"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/libexec/rozai" "$ROOT/usr/share/doc/llama"
for v in avx2 sse; do
    cp "$WORK/$v/rozaid" "$ROOT/usr/libexec/rozai/rozaid-$v"
    "$XSTRIP" "$ROOT/usr/libexec/rozai/rozaid-$v"
done

echo "  CC      rozaid-launch.c"
CFLAGS="-std=gnu99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables"
$CC $CFLAGS -c ports/llama/rozaid-launch.c -o "$WORK/rozaid-launch.o"
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION-$PKGREL")   # ধাপ ৩৭ক: `rozaid --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/rozaid-launch.o" build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozaid"
"$STRIP" "$ROOT/usr/bin/rozaid"

# ধাপ ৩৭ঘ: rozsearch — SQLite (build-sqlite.sh-এর একই বাছাই) + sqlite-vec (একই প্রোগ্রামে, extension লোড নয়)
echo "  GEN     sqlite-vec.h"
sed -e "s/\${VERSION}/$VEC_VERSION/" -e 's/\${DATE}//' -e 's/\${SOURCE}//' \
    -e "s/\${VERSION_MAJOR}/${VEC_VERSION%%.*}/" -e "s/\${VERSION_MINOR}/$(echo $VEC_VERSION | cut -d. -f2)/" \
    -e "s/\${VERSION_PATCH}/${VEC_VERSION##*.}/" "$VEC_SRC/sqlite-vec.h.tmpl" > "$WORK/sqlite-vec.h"
SQLFLAGS="-DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_OMIT_WAL -DSQLITE_DEFAULT_MMAP_SIZE=0 \
 -DSQLITE_MAX_MMAP_SIZE=0 -DSQLITE_OMIT_RANDOMNESS=0 -DHAVE_USLEEP=1 -DSQLITE_DQS=0 \
 -DSQLITE_ENABLE_FTS5 -DSQLITE_ENABLE_MATH_FUNCTIONS -DSQLITE_DEFAULT_FOREIGN_KEYS=1"
echo "  CC      sqlite3.c (বড় ফাইল — একটু সময় লাগে)"
$CC $CFLAGS -w $SQLFLAGS -c "$SQLITE_AMAL/sqlite3.c" -o "$WORK/sqlite3.o"
echo "  CC      sqlite-vec.c"
# __COSMOPOLITAN__: শুধু u_int8_t typedef-গুলো বাদ দিতে (rozlibc-তে নেই; stdint-এরগুলোই চলে)
$CC $CFLAGS -w -D__COSMOPOLITAN__ -DSQLITE_CORE -DSQLITE_VEC_STATIC -I"$SQLITE_AMAL" -I"$WORK" \
    -c "$VEC_SRC/sqlite-vec.c" -o "$WORK/sqlite-vec.o"
echo "  CC      rozsearch.c"
$CC $CFLAGS -Wall -I"$SQLITE_AMAL" -Iuserland/lib -c ports/llama/rozsearch.c -o "$WORK/rozsearch.o"
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/rozsearch.o" "$WORK/sqlite-vec.o" "$WORK/sqlite3.o" \
    build/userland/lib/librozai.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozsearch"
"$STRIP" "$ROOT/usr/bin/rozsearch"
cp "$VEC_SRC/LICENSE-MIT" "$ROOT/usr/share/doc/llama/LICENSE-sqlite-vec"

cp "$SRC/LICENSE" "$ROOT/usr/share/doc/llama/LICENSE"
cat > "$ROOT/usr/share/doc/llama/README.txt" <<TXT
llama.cpp $TAG (MIT, https://github.com/ggml-org/llama.cpp) for rozOS - the engine behind librozai.

  rozai pull gemma3-4b      download a model (once; rozai models = the list)
  rozai "Hello!"            ask; rozai alone = chat in the terminal
  help rozai                everything: models, the C library (rozai.h, -lrozai), settings

  rozai pull embeddinggemma then: rozsearch "cat pictures"   search your files by meaning (help rozsearch)

rozaid starts by itself on the first question and stops after 10 idle minutes (frees the RAM).
The CPU version (AVX2 or SSE) is chosen by /usr/bin/rozaid. Log: /tmp/rozaid.log
TXT

MKPKG_GZ=1 ports/packages/mkpkg.sh llama "$VERSION-$PKGREL" "$ROOT" \
    "llama.cpp $TAG - the local AI engine for librozai and rozai (Gemma and other GGUF models, CPU only) + rozsearch"
