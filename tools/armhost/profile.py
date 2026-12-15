"""Turns a profile written by armhost --profile into a list of functions.

usage: python3 profile.py <profile> <sts2_debug.log> [--from ms] [--to ms] [--thread n] [--top n]
                          [--under substring] [--engine-map file] [--threads]

Symbols: sts2.elf and dist/libsts2.so.dbg next to this repository, and a linker map
for the engine, which is shipped without symbols. Building it again with
linkflags=-Wl,-Map=<file> gives the same library and that map.
"""
import argparse
import bisect
import collections
import os
import re
import struct
import subprocess

ap = argparse.ArgumentParser()
ap.add_argument("profile"); ap.add_argument("log")
ap.add_argument("--from", dest="t0", type=int, default=0); ap.add_argument("--to", dest="t1", type=int, default=1 << 31)
ap.add_argument("--thread", type=int, default=0); ap.add_argument("--top", type=int, default=45)
ap.add_argument("--under", default=""); ap.add_argument("--engine-map", default="/tmp/engine.map"); ap.add_argument("--threads", action="store_true")
A = ap.parse_args()
repo = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
NM = "/opt/devkitpro/devkitA64/bin/aarch64-none-elf-nm"

def nm(path):
    out = []
    for line in subprocess.run([NM, "-C", path], capture_output=True, text=True).stdout.splitlines():
        p = line.split(" ", 2)
        if len(p) == 3 and p[0] and p[1] in "tTwW" and not p[2].startswith("$"):
            out.append((int(p[0], 16), p[2]))
    return out

def linker_map(path):
    out = []
    for line in open(path, encoding="utf-8", errors="replace"):
        p = line.split(None, 4)
        if len(p) == 5 and p[3] == "1" and not p[4].startswith(("$", ".", "/", "bin", "D:")):
            out.append((int(p[0], 16), p[4].strip()))
    names = subprocess.run(["c++filt"], input="\n".join(n for _, n in out), capture_output=True, text=True).stdout.splitlines()
    return [(a, n) for (a, _), n in zip(out, names)]

mods = [(0x7100000000, "nro", nm(os.path.join(repo, "sts2.elf")))]
for line in open(A.log, encoding="utf-8", errors="replace"):
    m = re.search(r"so_load \S*/(\S+) ok \(load_size=\d+ KB, load_virtbase=0x([0-9a-f]+)\)", line) or re.search(r"staged (\S+) at 0x([0-9a-f]+)", line)
    if m:
        n = m[1]
        syms = linker_map(A.engine_map) if n == "libgodot_android.so" and os.path.exists(A.engine_map) else nm(os.path.join(repo, "dist", "libsts2.so.dbg")) if n == "libsts2.so" else []
        mods.append((int(m[2], 16), {"libgodot_android.so": "gd", "libsts2.so": "c#"}.get(n, n.split(".")[0]), syms))
mods = sorted((b, n, sorted(s)) for b, n, s in mods)
bases = [m[0] for m in mods]; addrs = [[a for a, _ in m[2]] for m in mods]
cache = {}
def name(pc):
    if pc not in cache:
        i = bisect.bisect_right(bases, pc) - 1
        if i < 0 or pc - bases[i] > 0x10000000: cache[pc] = "?"
        else:
            j = bisect.bisect_right(addrs[i], pc - bases[i]) - 1
            cache[pc] = f"[{mods[i][1]}] " + (mods[i][2][j][1][:150] if j >= 0 else hex(pc - bases[i]))
    return cache[pc]

data = open(A.profile, "rb").read(); at = 0
own, incl, per = collections.Counter(), collections.Counter(), collections.Counter()
total = 0
while at + 16 <= len(data):
    ms, thr, n, _ = struct.unpack_from("<4I", data, at)
    pcs = struct.unpack_from(f"<{n}Q", data, at + 16) if at + 16 + 8 * n <= len(data) else (); at += 16 + 8 * n
    if not (A.t0 <= ms < A.t1) or not pcs: continue
    names = [name(p) for p in pcs]
    if A.threads: per[thr, names[min(3, n - 1)]] += 1
    if thr != A.thread: continue
    if A.under and not any(A.under in x for x in names): continue
    total += 1; own[names[0]] += 1
    for x in set(names): incl[x] += 1
print(f"{total} samples")
if A.threads:
    for (t, f), c in per.most_common(A.top): print(f"{c:7d} thread {t:3d} {f}")
else:
    for title, c in (("inclusive", incl), ("self", own)):
        print(f"--- {title}")
        for f, k in c.most_common(A.top): print(f"{100 * k / max(total, 1):5.1f}% {f}")