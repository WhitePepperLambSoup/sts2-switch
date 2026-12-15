"""Lists every canvas shader in the game's pack, for warm.gd.

usage: python warm_list.py <sts2.pck> <out.json>

The pack keeps scenes and resources as text, so the shaders can be read out of it
without starting the engine: .gdshader files, Shader sub-resources inside scenes,
and the files that hold VisualShaders (those the engine has to load, since their
code is generated). Particle shaders are left out: GPU particles are off on this
console and the engine does not compile them (tools/apply_engine_patches.py).
"""
import json
import re
import struct
import sys

src, out = sys.argv[1], sys.argv[2]
f = open(src, "rb")
assert f.read(4) == b"GDPC"
fmt, _, _, _, flags = struct.unpack("<5I", f.read(20))
base, = struct.unpack("<Q", f.read(8))
if fmt >= 3:
    f.seek(struct.unpack("<Q", f.read(8))[0])
else:
    f.read(64)
files = []
for _ in range(struct.unpack("<I", f.read(4))[0]):
    size, = struct.unpack("<I", f.read(4))
    name = f.read(size).rstrip(b"\0").decode()
    off, length = struct.unpack("<QQ", f.read(16))
    f.read(20)
    files.append((name.removeprefix("res://"), off + (base if flags & 2 else 0), length))

paths, code, holders = [], {}, []
for name, off, length in files:
    if not name.endswith((".gdshader", ".tscn", ".tres")):
        continue
    f.seek(off)
    text = f.read(length).decode("utf-8", "replace")
    if name.endswith(".gdshader"):
        if re.search(r"shader_type\s+canvas_item", text):
            paths.append("res://" + name)
        continue
    if re.search(r'^\[(sub_resource|gd_resource) type="VisualShader"', text, re.M):
        holders.append("res://" + name)
    for m in re.finditer(r'^\[(?:sub_resource|gd_resource) type="Shader"[^\n]*\]\n(.*?)^code = "((?:[^"\\]|\\.)*)"', text, re.M | re.S):
        body = re.sub(r"\\(.)", lambda e: {"n": "\n", "t": "\t", "r": "\r"}.get(e[1], e[1]), m[2])
        if re.search(r"shader_type\s+canvas_item", body):
            code.setdefault(body, "res://" + name)

json.dump({"paths": paths, "code": [[where, body] for body, where in code.items()], "holders": holders},
          open(out, "w", encoding="utf-8", newline="\n"), indent=0)
print(f"{len(paths)} shader files, {len(code)} embedded shaders, {len(holders)} files with VisualShaders")