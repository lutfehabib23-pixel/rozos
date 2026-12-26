# rozOS — ধাপ ৪০ন: প্যাকেজের stack protector-এর flag, এক জায়গা থেকে (build-*.sh আর appver.sh এটা source করে)
#
# মান আসে config.mk-এর USER_SSP_FLAGS থেকে — /bin-এর প্রোগ্রাম আর প্যাকেজ একই flag পায় (ধাপ ৩৯ট থেকে
# -fstack-protector-strong -mstack-protector-guard=global: rozOS-এ guard libc-র __stack_chk_guard, %fs:0x28 নয়)।
# কোনো প্যাকেজ এতে না বানালে আগের মতো বানাতে:  ROZ_SSP=-fno-stack-protector ./ports/packages/build-X.sh
# যাচাই: tools/ssp-check.sh FILE  (প্রোগ্রাম, .a, .so বা প্যাকেজের .tar.gz)

if [ -z "${ROZ_SSP:-}" ]; then
    _ssp_top="$(cd "$(dirname "$0")/../.." 2>/dev/null && pwd)"
    ROZ_SSP="$(sed -n 's/^USER_SSP_FLAGS[[:space:]]*:\{0,1\}=[[:space:]]*//p' "$_ssp_top/config.mk" 2>/dev/null | head -n 1)"
    [ -n "$ROZ_SSP" ] || ROZ_SSP="-fstack-protector-strong -mstack-protector-guard=global"
    unset _ssp_top
fi
export ROZ_SSP
