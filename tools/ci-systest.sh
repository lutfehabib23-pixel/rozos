#!/usr/bin/env bash
# rozOS — CI-র systest (ধাপ ৪১য): rozos-disk.img QEMU-তে বুট করে tools/qemu-test.py, ৪ কোর; /dev/kvm থাকলে KVM-এ।
#
#   bash tools/ci-systest.sh          (.github/workflows/ci.yml থেকে; নিজের পিসিতেও চলে)
#
# KNOWN = কারণ অজানা একটা পরীক্ষা, পুরো সিস্টেমের খালি RAM মাপে বলে মাঝে মাঝে এমনিই ফেল করে। শুধু ওটাই ফেল করলে
# আরেকবার চালানো হয়, আর সেটা GitHub-এ সতর্কতা হয়ে দেখা যায়। আর কিছু ফেল করলে, বা বুট না হলে, সাথে সাথে ব্যর্থ।
set -uo pipefail
cd "$(dirname "$0")/.."
KNOWN='munmap: 50000 maps of 2 MiB'
QT=${QT:-python3 tools/qemu-test.py}
args=(--smp 4 --timeout 1200)
[ -w /dev/kvm ] && args+=(--kvm)

mkdir -p build
$QT "${args[@]}" | tee build/ci-systest.txt
rc=${PIPESTATUS[0]}
[ "$rc" = 1 ] || exit "$rc"
fails=$(grep -a '\[FAIL\]' build/ci-systest.txt || true)
if [ -z "$fails" ] || grep -avqF "$KNOWN" <<<"$fails"; then exit 1; fi

cp tools/qemu-test.log build/qemu-test-1.log 2>/dev/null
echo "::warning title=systest::only the known unstable check failed ($KNOWN), running systest again"
$QT "${args[@]}"
