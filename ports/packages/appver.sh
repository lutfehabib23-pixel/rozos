#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — প্যাকেজের প্রোগ্রামে `NAME --version` (ধাপ ৩৭ক)
#
#   APPVER_O=$(CC="$CC" ports/packages/appver.sh DIR VERSION)    → DIR/appver.o-র পথ লেখে
#
# ছোট একটা object বানায় যাতে rozos_app_version = VERSION; প্রোগ্রাম লিংকের সময় crt0.o-র পরে জুড়লে libc
# (__libc_start) নিজেই `NAME --version`-এ "NAME VERSION" লিখে শেষ করে। প্রোগ্রামের কোড বদলাতে হয় না।
set -euo pipefail
DIR=$1
VER=$2
CC=${CC:-${CROSS-x86_64-elf-}gcc}
mkdir -p "$DIR"
printf 'const char rozos_app_version[] = "%s";\n' "$VER" > "$DIR/appver.c"
$CC -O2 -m64 -ffreestanding $ROZ_SSP -fno-pie -fno-pic -c "$DIR/appver.c" -o "$DIR/appver.o"
echo "$DIR/appver.o"
