#!/usr/bin/env python3
"""Find imports that reach newlib although the port has a shim for them.

The Android modules open synthetic descriptors (/dev/urandom, pipes, sockets)
and use Android paths and structure layouts, so the functions that touch those
have shims. A libc function usually has more than one door, though: clang turns
read() into __read_chk, and the same file can be read with pread or readv. Every
door has to lead to a shim. Hardware run 5 died because __read_chk did not.

Three lists, from the import tables of the modules and dynlib_functions[]:

  BYPASS   a variant whose plain function is shimmed, but which itself goes to
           newlib, or whose own shim calls the raw function
  CONSTANT an import answered by a stub that returns a constant (review: does a
           caller believe something succeeded that never happened?)
  MISSING  an import that nothing provides

Exit status 1 if there is a BYPASS that is not in REVIEWED.

usage: check_fortify_bypass.py [--nm path/to/llvm-nm] [--all] module.so ...
"""
import argparse
import re
import shutil
import subprocess
import sys
from pathlib import Path

SOURCE = Path(__file__).resolve().parent.parent / "source"

# plain function -> other doors into the same thing
FAMILIES = {
    "read": ["__read_chk", "readv"],
    "pread": ["__pread_chk", "pread64", "__pread64_chk", "preadv", "preadv64"],
    "write": ["__write_chk", "writev"],
    "pwrite": ["__pwrite_chk", "pwrite64", "__pwrite64_chk", "pwritev", "pwritev64"],
    "open": ["__open_2", "open64", "openat", "__openat_2", "openat64", "creat"],
    "fopen": ["fopen64", "freopen", "freopen64"],
    "stat": ["stat64", "lstat", "lstat64", "fstatat", "fstatat64", "statx"],
    "fstat": ["fstat64"],
    "statfs": ["statfs64", "statvfs", "statvfs64"],
    "lseek": ["lseek64"],
    "ftruncate": ["ftruncate64", "truncate", "truncate64"],
    "readlink": ["__readlink_chk", "readlinkat", "__readlinkat_chk"],
    "getcwd": ["__getcwd_chk"],
    "poll": ["__poll_chk", "ppoll", "__ppoll_chk"],
    "recv": ["recvfrom", "__recvfrom_chk", "recvmsg"],
    "send": ["sendto", "__sendto_chk", "sendmsg"],
    "dup": ["dup2", "dup3"],
    "pipe": ["pipe2"],
    "rename": ["renameat", "renameat2"],
    "unlink": ["unlinkat", "remove"],
    "mkdir": ["mkdirat"],
    "access": ["faccessat"],
    "chmod": ["fchmodat"],
    "opendir": ["fdopendir", "scandir", "scandir64"],
    "readdir": ["readdir64", "readdir_r", "readdir64_r"],
    "mmap": ["mmap64"],
    "clock_gettime": ["gettimeofday", "time"],
    "getenv": ["secure_getenv"],
}

# Looked at and fine. Keep the reason.
REVIEWED = {
    "time": "whole seconds only; newlib's time() reads the same clock",
    "gettimeofday": "no clock id to translate, and struct timeval is the same",
    "lstat": "lstat_fake does the path and layout conversion itself; FAT has no links",
}


def table():
    text = (SOURCE / "imports.c").read_text(encoding="utf-8")
    out = {}
    for m in re.finditer(r'\{\s*"([^"]+)"\s*,\s*\(uintptr_t\)\s*&?\s*([A-Za-z_0-9]+)', text):
        out.setdefault(m.group(1), m.group(2))
    return out


def shim_bodies():
    """Text of every function in source/, by name."""
    out = {}
    for path in SOURCE.glob("*.c"):
        text = path.read_text(encoding="utf-8", errors="replace")
        text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
        text = re.sub(r"//[^\n]*", "", text)
        for m in re.finditer(r"^[A-Za-z_][\w \t\*]*?\b(\w+)\s*\([^;{}]*\)\s*\{", text, re.M):
            depth, i = 1, m.end()
            while i < len(text) and depth:
                depth += {"{": 1, "}": -1}.get(text[i], 0)
                i += 1
            out.setdefault(m.group(1), text[m.end():i])
    return out


def imports(nm, modules):
    used, defined = {}, set()
    for mod in modules:
        res = subprocess.run([nm, "-D", str(mod)], capture_output=True, text=True, check=True)
        for line in res.stdout.splitlines():
            f = line.split()
            if len(f) == 2 and f[0] in "Uwv":
                used.setdefault(f[1].split("@")[0], set()).add(Path(mod).name)
            elif len(f) == 3:
                defined.add(f[2].split("@")[0])
    return used, defined


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--nm", default=shutil.which("llvm-nm") or "llvm-nm")
    ap.add_argument("--all", action="store_true", help="also list CONSTANT and MISSING")
    ap.add_argument("modules", nargs="+")
    args = ap.parse_args()

    tab, bodies = table(), shim_bodies()
    used, defined = imports(args.nm, args.modules)
    who = lambda s: ", ".join(sorted(used[s]))

    bad = []
    for plain, doors in FAMILIES.items():
        shim = tab.get(plain)
        if shim is None or shim == plain and plain not in bodies:
            continue                      # no shim, so nothing to bypass
        for door in doors:
            if door not in used:
                continue
            target = tab.get(door)
            if target is None or target == shim and shim != plain:
                continue                  # reported under MISSING; same shim
            if target == door and door not in bodies:
                bad.append((door, f"goes to newlib; {plain} goes to {shim}"))
            elif re.search(rf"(?<![\w.>]){re.escape(plain)}\s*\(", bodies.get(target, "")):
                bad.append((door, f"{target} calls raw {plain}(); {plain} goes to {shim}"))

    open_items = [b for b in bad if b[0] not in REVIEWED]
    print(f"BYPASS {len(open_items)}")
    for door, why in open_items:
        print(f"  {door}: {why}  [{who(door)}]")
    for door, why in bad:
        if door in REVIEWED:
            print(f"  ({door}: reviewed, {REVIEWED[door]})")

    if args.all:
        const = sorted(s for s in used if s in tab and re.fullmatch(
            r"\s*(\(void\)\s*\w+;\s*)*return\s+[-\w()* ]+;\s*\}", bodies.get(tab[s], "")))
        print(f"\nCONSTANT {len(const)}")
        for s in const:
            value = re.search(r"return\s+([^;]+);", bodies[tab[s]]).group(1)
            print(f"  {s} -> {tab[s]} = {value}  [{who(s)}]")
        missing = sorted(s for s in used if s not in tab and s not in defined)
        print(f"\nMISSING {len(missing)}")
        for s in missing:
            print(f"  {s}  [{who(s)}]")

    return 1 if open_items else 0


if __name__ == "__main__":
    sys.exit(main())
