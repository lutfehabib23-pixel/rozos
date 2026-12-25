#!/usr/bin/env python3
# rozOS — ধাপ ১৯ক: C সহায়িকা (docs/cref/*.ref) যাচাই
#
#   ১. ফরম্যাট: প্রতিটা এন্ট্রিতে নাম, হেডার, সারাংশ; উদাহরণ থাকলে @end আছে; নাম দুবার নেই;
#      "@see"-এর প্রতিটা নামের পাতা আছে।
#   ২. সব আছে কিনা: --cover-এর প্রতিটা হেডারের সব ফাংশন (preprocessor দিয়ে বের করা) কোনো
#      এন্ট্রির @entry বা @also-তে আছে।
#   ৩. উদাহরণ: প্রতিটা উদাহরণ rozlibc দিয়ে কম্পাইল; "@check run" হলে চালিয়ে দেখা (rozlibc-এর
#      প্রোগ্রাম হোস্ট Linux-এও চলে — একই syscall), exit 0 আর ৫ সেকেন্ডের মধ্যে শেষ হতে হবে।
#      ধাপ ১৭গ: C++-এর পাতা (@header "c++" বা iostream, vector …) --cxx দিয়ে (x86_64-rozos-g++,
#      toolchain/build-rozos-toolchain.sh cross) — না থাকলে সেগুলো বাদ, সংখ্যা ছাপে।
#
# Makefile থেকে: make cref-check  (ফেল করলে কোনটা কেন, ছাপে)
import argparse, os, re, shlex, subprocess, sys, tempfile


def parse(path):
    ents, e, multi, in_ex = [], None, None, False
    for raw in open(path, encoding="utf-8"):
        line = raw.rstrip("\n").rstrip()
        if in_ex:
            if line == "@end":
                in_ex = False
                continue
            e["example"].append(raw.rstrip("\n"))
            continue
        if line.startswith("@"):
            kw, _, val = line[1:].partition(" ")
            val = val.strip()
            multi = None
            if kw == "entry":
                e = {"name": val, "also": "", "header": "", "syntax": [], "summary": "", "desc": [], "returns": [],
                     "see": "", "example": [], "check": "run", "input": [], "file": os.path.basename(path)}
                ents.append(e)
                continue
            if e is None:
                continue
            if kw in ("also", "header", "summary", "see", "check"):
                e[kw] = val
            elif kw == "syntax":
                e["syntax"].append(val)
            elif kw in ("desc", "returns", "input"):
                if val:
                    e[kw].append(val)
                multi = kw
            elif kw == "example":
                in_ex = True
            else:
                print(f"{path}: unknown field @{kw} in {e['name']}")
            continue
        if multi and e is not None:
            e[multi].append(raw.rstrip("\n"))
    if in_ex:
        print(f"{path}: example of {e['name']} has no @end")
    return ents


# ধাপ ১৭গ: rozcref.c-র cref_is_cpp()-এর একই তালিকা
CPP_HEADERS = {"c++", "iostream", "string", "vector", "map", "unordered_map", "set", "algorithm", "memory",
               "fstream", "sstream", "thread", "mutex", "chrono", "stdexcept", "utility", "functional",
               "array", "list", "deque", "queue", "optional", "numeric"}


def is_cpp(e):
    return e["header"] in CPP_HEADERS


def own_decls(header, incdir):
    """হেডার নিজে যে ফাংশন ঘোষণা করে (যেগুলো সে #include করে সেগুলো বাদ)
    ধাপ ১৯গ: incdir একাধিক ডিরেক্টরি হতে পারে (ফাঁকা দিয়ে আলাদা)"""
    dirs = incdir.split() if isinstance(incdir, str) else list(incdir)
    def decls(h):
        gccinc = subprocess.run(["gcc", "-print-file-name=include"], capture_output=True, text=True).stdout.strip()
        src = subprocess.run(["gcc", "-E", "-P", "-nostdinc"] + ["-I" + d for d in dirs] + ["-isystem", gccinc, "-x", "c", "-"],
                             input=f"#include <{h}>\n", capture_output=True, text=True).stdout
        for _ in range(3):
            src = re.sub(r"\{[^{}]*\}", "", src)
        names = set()
        for stmt in src.split(";"):
            s = " ".join(stmt.split())
            if "typedef" in s:
                continue
            m = re.search(r"([A-Za-z_][A-Za-z_0-9]*)\s*\((?:[^()]|\([^()]*\))*\)\s*(__attribute__.*)?$", s)
            if m:
                names.add(m.group(1))
        return names
    own = decls(header)
    where = [d for d in dirs if os.path.exists(os.path.join(d, header))]
    text = open(os.path.join(where[0], header)).read() if where else ""
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)      # মন্তব্যের ভেতরের #include (উদাহরণ) বাদ
    for inc in re.findall(r'#\s*include\s*<([^>]+)>', text):
        if inc != header and any(os.path.exists(os.path.join(d, inc)) for d in dirs):
            own -= decls(inc)
    return {n for n in own if not n.startswith("_")}


def comment_spans(t):
    """C কোডে মন্তব্যের জায়গা (স্ট্রিং আর char লিটারালের ভেতরেরগুলো বাদ): [(শুরু, শেষ, ভেতরের লেখা)]"""
    out, i, n = [], 0, len(t)
    while i < n:
        c = t[i]
        if c in "\"'":
            q = c; i += 1
            while i < n and t[i] != q:
                if t[i] == "\\": i += 1
                elif t[i] == "\n": break
                i += 1
            i += 1
        elif t.startswith("/*", i):
            j = t.find("*/", i + 2); j = n if j < 0 else j + 2
            out.append((i, j, t[i + 2:j - 2])); i = j
        elif t.startswith("//", i):
            j = t.find("\n", i); j = n if j < 0 else j
            out.append((i, j, t[i + 2:j])); i = j
        else:
            i += 1
    return out


def strip_comments(code):
    """উদাহরণের কোড, মন্তব্য আর ফাঁকা জায়গা বাদে — বাংলা কপিতে শুধু মন্তব্য বদলানোর কথা"""
    t = "\n".join(code)
    for a, b, _ in reversed(comment_spans(t)):
        t = t[:a] + " " + t[b:]
    return " ".join(t.split())


def check_bn(d, ents):
    """ধাপ ৪০ঞ: docs/cref/bn — প্রতিটা @entry ইংরেজিতে আছে, শুধু summary/desc/returns/example, আর উদাহরণের
    কোড (মন্তব্য বাদে) ইংরেজির হুবহু এক (ইংরেজি বদলালে বাংলা পুরোনো হয়ে গেছে কিনা ধরা পড়ে)"""
    bd = os.path.join(d, "bn")
    if not os.path.isdir(bd):
        return 0
    byname = {e["name"]: e for e in ents}
    errors = n = 0
    for f in sorted(os.listdir(bd)):
        if not f.endswith(".ref"):
            continue
        for b in parse(os.path.join(bd, f)):
            n += 1
            e = byname.get(b["name"])
            if e is None:
                print(f"bn/{f}: {b['name']}: no English page with this name")
                errors += 1
                continue
            for field in ("also", "header", "see", "syntax", "input"):
                if b[field]:
                    print(f"bn/{f}: {b['name']}: @{field} belongs only in the English file")
                    errors += 1
            if not b["summary"]:
                print(f"bn/{f}: {b['name']}: no @summary")
                errors += 1
            if b["example"] and strip_comments(b["example"]) != strip_comments(e["example"]):
                print(f"bn/{f}: {b['name']}: the example code differs from English (only comments may change)")
                errors += 1
            if bool(b["desc"]) != bool(e["desc"]) or bool(b["returns"]) != bool(e["returns"]):
                print(f"bn/{f}: {b['name']}: @desc/@returns missing on one side")
                errors += 1
    print(f"cref-check: {n} Bangla pages checked")
    return errors


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", default="docs/cref")
    ap.add_argument("--include", default="libc/include")
    ap.add_argument("--cover", default="")
    ap.add_argument("--cc", default="")
    ap.add_argument("--cflags", default="")
    ap.add_argument("--ldflags", default="")
    ap.add_argument("--libs", default="")
    ap.add_argument("--tcc", default="", help="tcc command too (examples must build with tcc in rozOS)")
    ap.add_argument("--only", default="", help="check only these entry names (comma list)")
    ap.add_argument("--cxx", default="", help="C++ compiler for C++ pages (x86_64-rozos-g++); none = skip them")
    # ধাপ ১৯ছ: প্যাকেজের হেডার (যেমন sqlite3.h) বানানো না থাকলে সেই পাতার উদাহরণ বাদ
    ap.add_argument("--skip-header", default="", help="do not build examples of entries with these @header names")
    # ধাপ ১৯গ: "rozgfx.h=a.a,b.a lua.h=liblua.a" — উদাহরণে সেই হেডার থাকলে এই লাইব্রেরিগুলো যোগ
    ap.add_argument("--autolib", default="", help="header=lib,lib ... libraries added for examples that include header")
    a = ap.parse_args()

    ents = []
    for f in sorted(os.listdir(a.dir)):
        if f.endswith(".ref"):
            ents += parse(os.path.join(a.dir, f))
    errors = 0
    names = {}
    for e in ents:
        for field in ("header", "summary"):
            if not e[field]:
                print(f"{e['file']}: {e['name']}: no @{field}")
                errors += 1
        for n in [e["name"]] + e["also"].split():
            if n in names and names[n] is not e:
                print(f"{e['file']}: '{n}' is in two entries ({names[n]['name']} and {e['name']})")
                errors += 1
            names[n] = e
    errors += check_bn(a.dir, ents)               # ধাপ ৪০ঞ
    for e in ents:
        for s in e["see"].split():
            if s not in names:
                print(f"{e['file']}: {e['name']}: @see {s} has no page")
                errors += 1
    print(f"cref-check: {len(ents)} entries, {len(names)} names")

    # সব আছে কিনা
    for h in [x for x in a.cover.split() if x]:
        want = own_decls(h, a.include)
        missing = sorted(n for n in want if n not in names)
        print(f"cref-check: {h}: {len(want) - len(missing)}/{len(want)} functions documented")
        if missing:
            print("   missing: " + " ".join(missing))
            errors += len(missing)

    # উদাহরণ
    if a.cc:
        only = set(x for x in a.only.split(",") if x)
        tmp = tempfile.mkdtemp(prefix="cref-")
        built = ran = skipped = cpp_skipped = cpp_built = 0
        for i, e in enumerate(ents):
            if only and e["name"] not in only:
                continue
            if not e["example"] or e["check"] == "none":
                continue
            if e["header"] in a.skip_header.split():
                skipped += 1
                continue
            exe = os.path.join(tmp, f"ex{i}")
            if is_cpp(e):                       # ধাপ ১৭গ: C++ — g++ (rozOS-এর টুলচেইন) দিয়ে
                if not a.cxx:
                    cpp_skipped += 1
                    continue
                src = os.path.join(tmp, f"ex{i}.cpp")
                open(src, "w").write("\n".join(e["example"]) + "\n")
                r = subprocess.run(shlex.split(a.cxx) + ["-O1", "-o", exe, src, "-pthread"], capture_output=True, text=True)
                if r.returncode != 0:
                    print(f"{e['file']}: {e['name']}: C++ example does not compile:\n{r.stderr[:1500]}")
                    errors += 1
                    continue
                built += 1
                cpp_built += 1
            else:
                src = os.path.join(tmp, f"ex{i}.c")
                open(src, "w").write("\n".join(e["example"]) + "\n")
            if is_cpp(e):                       # C++: চালানো এখানেই (C-র পথ নিচে)
                if e["check"] != "run":
                    continue
                wd = os.path.join(tmp, f"wd{i}")
                os.makedirs(wd, exist_ok=True)
                try:
                    r = subprocess.run([exe], input="\n".join(e["input"]) + ("\n" if e["input"] else ""), cwd=wd,
                                       capture_output=True, text=True, timeout=5,
                                       env={"PATH": "/bin:/usr/bin", "HOME": wd, "TZ": "UTC"})
                except subprocess.TimeoutExpired:
                    print(f"{e['file']}: {e['name']}: C++ example did not finish in 5 s")
                    errors += 1
                    continue
                ran += 1
                if r.returncode != 0:
                    print(f"{e['file']}: {e['name']}: C++ example exited with {r.returncode}\n{(r.stdout + r.stderr)[-800:]}")
                    errors += 1
                continue
            extra = []
            for item in a.autolib.split():
                h, _, libs = item.partition("=")
                if re.search(r'#\s*include\s*<' + re.escape(h) + '>', "\n".join(e["example"])):
                    extra += [l for l in libs.split(",") if l and l not in extra]
            incs = ["-I" + d for d in a.include.split()]
            cmd = shlex.split(a.cc) + shlex.split(a.cflags) + incs + ["-o", exe] + shlex.split(a.ldflags) + [src] + \
                extra + shlex.split(a.libs)
            r = subprocess.run(cmd, capture_output=True, text=True)
            if r.returncode != 0:
                print(f"{e['file']}: {e['name']}: example does not compile:\n{r.stderr[:1500]}")
                errors += 1
                continue
            if a.tcc:
                r = subprocess.run(shlex.split(a.tcc) + incs + ["-c", src, "-o", exe + ".tcc.o"], capture_output=True, text=True)
                if r.returncode != 0:
                    print(f"{e['file']}: {e['name']}: example does not compile with tcc:\n{r.stderr[:1500]}")
                    errors += 1
                    continue
            built += 1
            if e["check"] != "run":
                continue
            wd = os.path.join(tmp, f"wd{i}")
            os.makedirs(wd, exist_ok=True)
            try:
                r = subprocess.run([exe], input="\n".join(e["input"]) + ("\n" if e["input"] else ""), cwd=wd,
                                   capture_output=True, text=True, timeout=5, env={"PATH": "/bin:/usr/bin", "HOME": wd,
                                                                                    "TZ": "UTC"})
            except subprocess.TimeoutExpired:
                print(f"{e['file']}: {e['name']}: example did not finish in 5 s")
                errors += 1
                continue
            ran += 1
            if r.returncode != 0:
                print(f"{e['file']}: {e['name']}: example exited with {r.returncode}\n{(r.stdout + r.stderr)[-800:]}")
                errors += 1
        print(f"cref-check: {built} examples compiled, {ran} run" + (f", {skipped} skipped ({a.skip_header})" if skipped else ""))
        if cpp_built or cpp_skipped:
            print(f"cref-check: C++ pages: {cpp_built} examples built with {a.cxx or '-'}" +
                  (f", {cpp_skipped} skipped (no --cxx: toolchain/build-rozos-toolchain.sh cross)" if cpp_skipped else ""))
    if errors:
        print(f"cref-check: {errors} problem(s)")
        sys.exit(1)
    print("cref-check: all good")


if __name__ == "__main__":
    main()
