#!/bin/sh
# rozOS — publish-update.sh: নতুন rozos.iso GitHub-এ তোলা, যাতে rozOS পিসিগুলো নিজে থেকে আপডেট পায় (ধাপ ৩৮চ)
#
#   make CROSS= iso && sh tools/publish-update.sh ["notes about this update"]
#
# যা করে: build/rozos.elf থেকে বিল্ড নম্বর (ROZOS-BUILD ট্যাগ), kernel/main.c থেকে সংস্করণ, rozos.iso-র sha256 আর মাপ
# দিয়ে latest.txt বানায়; তারপর `gh` দিয়ে রিলিজ "os-update"-এ rozos.iso আর latest.txt তোলে (আগেরটা বদলে)।
# rozOS-এর rozupdate latest.txt পড়ে — বিল্ড নম্বর নিজেরটার চেয়ে বড় হলে নামায়, sha256 মিলিয়ে জিজ্ঞেস করে।
# আগে একবার: sudo apt install gh && gh auth login     (help rozupdate)
# অন্য রিপো/ট্যাগ: ROZOS_UPDATE_REPO=owner/repo ROZOS_UPDATE_TAG=tag sh tools/publish-update.sh
# ধাপ ৩৯খ: latest.txt-এ Ed25519 স্বাক্ষর (tools/rozos-sign.sh → latest.txt.sig) — rozupdate স্বাক্ষর ছাড়া মানে না।
# গোপন চাবি ~/.rozos-keys/rozos-sign.key (make CROSS= keygen)।
set -e
REPO="${ROZOS_UPDATE_REPO:-lutfehabib23-pixel/rozos-packages}"
TAG="${ROZOS_UPDATE_TAG:-os-update}"
ISO="${ROZOS_UPDATE_ISO:-rozos.iso}"
ELF="build/rozos.elf"
NOTES="${1:-}"

cd "$(dirname "$0")/.."
[ -f "$ISO" ] || { echo "publish-update: $ISO not found - first: make CROSS= iso" >&2; exit 1; }
[ -f "$ELF" ] || { echo "publish-update: $ELF not found - first: make CROSS=" >&2; exit 1; }
if [ "$ELF" -nt "$ISO" ]; then
    echo "publish-update: the kernel is newer than $ISO - run: make CROSS= iso" >&2; exit 1
fi
command -v gh >/dev/null 2>&1 || { echo "publish-update: needs gh (sudo apt install gh && gh auth login)" >&2; exit 1; }
# ধাপ ৩৯খ: যে চাবিতে স্বাক্ষর হবে, সেটা এই ISO-তে বসানো আছে কিনা (না থাকলে নতুন rozOS নিজের আপডেটই মানবে না)
if [ ! -f build/gen/rozos_keys.h ] || [ keys/rozos-sign.pub -nt build/gen/rozos_keys.h ]; then
    echo "publish-update: the signing key is not built in yet - run: make CROSS= && make CROSS= iso" >&2; exit 1
fi

VER=$(sed -n 's/^#define ROZOS_VERSION "\(.*\)"/\1/p' kernel/main.c | head -n 1)
TAGLINE=$(strings -a "$ELF" | grep -m 1 '^ROZOS-BUILD:' || true)
BUILD=$(echo "$TAGLINE" | cut -d: -f2)
case "$BUILD" in ''|*[!0-9]*) echo "publish-update: no build number in $ELF" >&2; exit 1 ;; esac
SHA=$(sha256sum "$ISO" | cut -d' ' -f1)
SIZE=$(stat -c %s "$ISO")
URL="https://github.com/$REPO/releases/download/$TAG/rozos.iso"
DIR=$(mktemp -d)
trap 'rm -rf "$DIR"' EXIT
cp "$ISO" "$DIR/rozos.iso"
{
    echo "# rozOS update information (tools/publish-update.sh) - read by rozupdate"
    echo "version=$VER"
    echo "build=$BUILD"
    echo "sha256=$SHA"
    echo "size=$SIZE"
    echo "url=$URL"
    echo "date=$(date -u '+%Y-%m-%d %H:%M UTC')"
    [ -n "$NOTES" ] && echo "notes=$NOTES"
} > "$DIR/latest.txt"
echo "rozOS $VER  build #$BUILD  $((SIZE / 1048576)) MiB  sha256 $SHA"
sh tools/rozos-sign.sh "$DIR/latest.txt"   # ধাপ ৩৯খ: চাবি না থাকলে/না মিললে এখানেই থামে (set -e)

if ! gh release view "$TAG" -R "$REPO" >/dev/null 2>&1; then
    # ধাপ ৩৮জ: --latest=false — নইলে GitHub এটাকে "Latest" করে, আর rozpkg-এর
    # .../releases/latest/download/index.txt 404 দেয় (index আছে "packages" রিলিজে)
    gh release create "$TAG" -R "$REPO" --title "rozOS update" --latest=false \
        --notes "Newest rozOS ISO for automatic updates (rozupdate). latest.txt describes it." >/dev/null
fi
# আগে ISO, তারপর latest.txt — যাতে পিসি কখনো নতুন latest.txt দেখে পুরনো ISO না নামায়
gh release upload "$TAG" "$DIR/rozos.iso" -R "$REPO" --clobber
gh release upload "$TAG" "$DIR/latest.txt.sig" "$DIR/latest.txt" -R "$REPO" --clobber   # ধাপ ৩৯খ: .sig-সহ
# ধাপ ৩৮জ: সাবধানতা — প্যাকেজের রিলিজই "Latest" থাকে (rozpkg-এর পুরনো সেটিং latest/download পড়ে)
gh release edit packages -R "$REPO" --latest >/dev/null 2>&1 || true
echo "published: https://github.com/$REPO/releases/tag/$TAG"
echo "rozOS PCs find it within 6 hours (or now: Start > System > Check for rozOS updates)."
