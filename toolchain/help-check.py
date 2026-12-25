#!/usr/bin/env python3
"""rozOS — help-check: বাংলা help পাতা (docs/help/bn) ইংরেজির সাথে মেলে কিনা (ধাপ ৪০ড)

  python3 toolchain/help-check.py [--dir docs/help]            যাচাই (make help-check)
  python3 toolchain/help-check.py --stamp docs/help/bn/X.txt    ইংরেজি পাতার এখনকার sha
                                                               শেষ লাইনে "#en-sha ..." বসানো

প্রতিটা বাংলা পাতার জন্য:
  - একই নামের ইংরেজি পাতা থাকতে হবে, প্রথম লাইন "# শিরোনাম"
  - [[লিংক]]-এর লক্ষ্যগুলো একই (একই সংখ্যায়) — লেখা বদলানো যায়, লক্ষ্য নয়
  - `code` অংশগুলো হুবহু এক, একই ক্রমে (কমান্ড, পথ, কী অনুবাদ হয় না)
  - "== ... ==" অংশের সংখ্যা একই
  - শেষ লাইন "#en-sha <sha256>" = ইংরেজি পাতার এখনকার sha256; না মিললে ইংরেজি পরে
    বদলেছে — বাংলাও হালনাগাদ করে --stamp দিন
"""
import argparse, collections, hashlib, os, re, sys

LINK = re.compile(r"\[\[([^\]|]+)(?:\|[^\]]*)?\]\]")


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def code_spans(text):
    """rozhelp-এর নিয়মে: ` থেকে পরের ` পর্যন্ত; [[...]]-এর ভেতরে নয়, লাইন পার হয় না"""
    out = []
    for line in text.split("\n"):
        line = LINK.sub("", line)
        i = 0
        while True:
            a = line.find("`", i)
            if a < 0:
                break
            b = line.find("`", a + 1)
            if b < 0:
                break
            out.append(line[a + 1:b])
            i = b + 1
    return out


def parts(text):
    lines = [l for l in text.split("\n") if not l.startswith("#en-sha ")]
    body = "\n".join(lines)
    return {
        "title": lines[0][2:] if lines and lines[0].startswith("# ") else None,
        "links": collections.Counter(m.group(1) for m in LINK.finditer(body)),
        "code": code_spans(body),
        "heads": sum(1 for l in lines if l.startswith("== ")),
    }


def stamp(bn_path):
    d = os.path.dirname(os.path.dirname(os.path.abspath(bn_path)))
    en = os.path.join(d, os.path.basename(bn_path))
    with open(bn_path, encoding="utf-8") as f:
        lines = [l for l in f.read().rstrip("\n").split("\n") if not l.startswith("#en-sha ")]
    lines.append("#en-sha " + sha(en))
    with open(bn_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print("stamped", bn_path)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", default="docs/help")
    ap.add_argument("--stamp", nargs="*")
    a = ap.parse_args()
    if a.stamp:
        for p in a.stamp:
            stamp(p)
        return 0
    bn_dir = os.path.join(a.dir, "bn")
    en_pages = sorted(f for f in os.listdir(a.dir) if f.endswith(".txt"))
    bn_pages = sorted(f for f in os.listdir(bn_dir) if f.endswith(".txt")) if os.path.isdir(bn_dir) else []
    problems = 0

    def bad(page, msg):
        nonlocal problems
        problems += 1
        print(f"help-check: bn/{page}: {msg}")

    for page in bn_pages:
        en_path, bn_path = os.path.join(a.dir, page), os.path.join(bn_dir, page)
        if not os.path.exists(en_path):
            bad(page, "no English page with this name")
            continue
        with open(en_path, encoding="utf-8") as f:
            en_text = f.read()
        with open(bn_path, encoding="utf-8") as f:
            bn_text = f.read()
        e, b = parts(en_text), parts(bn_text)
        if not b["title"]:
            bad(page, 'the first line must be "# title"')
        if e["links"] != b["links"]:
            miss = e["links"] - b["links"]
            extra = b["links"] - e["links"]
            bad(page, "links differ: missing %s, extra %s" % (dict(miss), dict(extra)))
        if e["code"] != b["code"]:
            for i, (x, y) in enumerate(zip(e["code"], b["code"])):
                if x != y:
                    bad(page, f"`code` #{i + 1} differs: English `{x}`, Bangla `{y}`")
                    break
            else:
                bad(page, f"`code` count differs: English {len(e['code'])}, Bangla {len(b['code'])}")
        if e["heads"] != b["heads"]:
            bad(page, f"== headings == differ: English {e['heads']}, Bangla {b['heads']}")
        m = re.search(r"^#en-sha ([0-9a-f]{64})$", bn_text, re.M)
        if not m:
            bad(page, "no #en-sha line (python3 toolchain/help-check.py --stamp docs/help/bn/" + page + ")")
        elif m.group(1) != sha(en_path):
            bad(page, "the English page changed after this translation - update the Bangla, then --stamp")
    print(f"help-check: {len(bn_pages)} of {len(en_pages)} help pages in Bangla")
    if problems:
        print(f"help-check: {problems} problem(s)")
        return 1
    print("help-check: all good")
    return 0


if __name__ == "__main__":
    sys.exit(main())
