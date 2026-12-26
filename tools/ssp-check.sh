#!/usr/bin/env bash
# rozOS — ধাপ ৪০ন: একটা প্রোগ্রাম, লাইব্রেরি বা প্যাকেজে stack protector কতটা আছে (PC-তে, WSL)
#
#   tools/ssp-check.sh FILE...      FILE = প্রোগ্রাম, .so, .a, .o, বা প্যাকেজের .tar / .tar.gz
#
# কীভাবে গোনে:
#   .a / .o   প্রতিটা object __stack_chk_fail চায় কিনা (nm) — "N of M objects"
#   প্রোগ্রাম / .so (stripped হলেও)  global guard-এ gcc প্রতিটা পাহারা দেওয়া ফাংশনের শেষে
#             `sub GUARD(%rip),%reg` তারপর `jne` বসায়; সবচেয়ে বেশিবার আসা ঠিকানাটাই guard, আর কয়বার = কয়টা ফাংশন।
#             rozlibc নিজেই পাহারা দেওয়া (ধাপ ৩৯ট), তাই পুরোনো প্যাকেজেও কিছু গোনা আসে — একই প্যাকেজের আগের আর নতুন
#             সংস্করণ মিলিয়ে দেখুন: নতুনটায় অনেক বেশি হওয়ার কথা।
# কিছু বদলায় না, শুধু পড়ে।

set -u
NM=${NM:-nm}
OBJDUMP=${OBJDUMP:-objdump}
command -v "$NM" >/dev/null && command -v "$OBJDUMP" >/dev/null || { echo "nm/objdump নেই — sudo apt install binutils" >&2; exit 2; }

guarded_functions() {            # ELF প্রোগ্রাম বা .so → পাহারা দেওয়া ফাংশনের সংখ্যা
    "$OBJDUMP" -d --no-show-raw-insn "$1" 2>/dev/null | awk '
        /\tsub +0x[0-9a-f]+\(%rip\),%[a-z0-9]+ +# [0-9a-f]+/ {
            for (i = 1; i <= NF; i++) if ($i == "#") { a = $(i + 1); break }
            pend = a; next
        }
        pend != "" { if ($0 ~ /\tjne /) n[pend]++; pend = "" }
        END { best = 0; for (k in n) if (n[k] > best) best = n[k]; print best }'
}

check_one() {                    # $1 = ফাইল, $2 = দেখানোর নাম
    local f=$1 name=$2 kind
    kind=$(file -b "$f" 2>/dev/null)
    case "$kind" in
    *"current ar archive"*)
        local tot=0 got=0 o tmp
        tmp=$(mktemp -d)
        ( cd "$tmp" && ar x "$f" 2>/dev/null )
        for o in "$tmp"/*.o; do
            [ -f "$o" ] || continue
            "$NM" "$o" 2>/dev/null | grep -q ' T \| t ' || continue     # কোড নেই এমন object বাদ
            tot=$((tot + 1))
            "$NM" -u "$o" 2>/dev/null | grep -q '__stack_chk_fail$' && got=$((got + 1))
        done
        rm -rf "$tmp"
        printf '  %-48s library: %d of %d objects guarded\n' "$name" "$got" "$tot"
        ;;
    *"relocatable"*)
        if "$NM" -u "$f" 2>/dev/null | grep -q '__stack_chk_fail$'; then r=guarded; else r="not guarded"; fi
        printf '  %-48s object: %s\n' "$name" "$r"
        ;;
    *ELF*executable*|*ELF*"shared object"*)
        printf '  %-48s %d functions guarded\n' "$name" "$(guarded_functions "$f")"
        ;;
    esac
}

[ $# -gt 0 ] || { sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
for arg in "$@"; do
    case "$arg" in
    *.tar|*.tar.gz|*.tgz)
        echo "$arg:"
        tmp=$(mktemp -d)
        tar xf "$arg" -C "$tmp" 2>/dev/null || { echo "  (could not open)"; rm -rf "$tmp"; continue; }
        while IFS= read -r f; do
            case "$(file -b "$f" 2>/dev/null)" in
            *ELF*|*"ar archive"*) check_one "$f" "${f#"$tmp"/}" ;;
            esac
        done < <(find "$tmp" -type f | sort)
        rm -rf "$tmp"
        ;;
    *)
        [ -f "$arg" ] || { echo "$arg: not found" >&2; continue; }
        echo "$arg:"
        check_one "$arg" "$(basename "$arg")"
        ;;
    esac
done
