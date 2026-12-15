#!/usr/bin/env python3
"""rozOS — whisper.cpp 1.9.6-এ rozOS-এর জন্য ছোট বদল (আবার চালালেও ক্ষতি নেই)।"""
import sys, os
src = sys.argv[1]
def patch(rel, old, new):
    p = os.path.join(src, rel); s = open(p).read()
    if new in s: return
    if old not in s: sys.exit(f"patch-whisper: {rel}: খুঁজে পাইনি: {old[:60]!r}")
    open(p, 'w').write(s.replace(old, new, 1)); print(f"  PATCH   {rel}")

# 1.9.6: rozOS-এর জন্য উৎসে কোনো বদল লাগে না (alloca আর -ldl build-whisper.sh-এর
# toolchain ফাইলে মেটানো)। পরের সংস্করণে দরকার হলে এখানে patch(...) যোগ হবে।
