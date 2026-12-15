"""Merges shader caches: python merge_caches.py <out save folder> <save folder> ...

Godot's save/shader_cache (one file per shader variant set) and Mesa's
save/cache/mesa (foz_cache.foz and its index). Entries are identified by their
hashes, and an entry made in tools/armhost is the same bytes as one made on the
console, so a union is all there is to do. Entries that differ are reported.
"""
import os
import shutil
import struct
import sys
from pathlib import Path


def databases(save):
    return {p.parent.relative_to(save): p for p in Path(save, "cache").rglob("foz_cache.foz")}


def read(path):
    data, index = path.read_bytes(), path.with_name("foz_cache_idx.foz").read_bytes()
    out, at = {}, 16
    while at + 64 <= len(index):
        key, head, pos = index[at:at + 40], index[at + 40:at + 56], struct.unpack_from("<Q", index, at + 56)[0]
        size = struct.unpack_from("<I", data, pos)[0]
        assert data[pos - 40:pos] == key, "index does not fit the data"
        if pos + 16 + size <= len(data):
            out[key] = (head, data[pos - 40:pos + 16 + size])
        at += 64
    return data[:16], index[:16], out


out, sources = Path(sys.argv[1]), [Path(a) for a in sys.argv[2:]]
shaders, dbs = {}, {}
for s in sources:
    new = differ = 0
    for p in Path(s, "shader_cache").rglob("*"):
        if not p.is_file():
            continue
        rel, body = p.relative_to(s), p.read_bytes()
        if rel not in shaders:
            shaders[rel] = body
            new += 1
        elif shaders[rel] != body:
            differ += 1
            if len(body) > len(shaders[rel]):   # more variants of the same shader
                shaders[rel] = body
    print(f"{s}: {new} new shader files, {differ} differ")
    for rel, p in databases(s).items():
        h1, h2, entries = read(p)
        db = dbs.setdefault(rel, (h1, h2, {}))
        before = len(db[2])
        bad = sum(1 for k, v in entries.items() if k in db[2] and db[2][k] != v)
        for k, v in entries.items():
            db[2].setdefault(k, v)
        print(f"   {'/'.join(rel.parts[-2:])}: {len(entries)} entries, {len(db[2]) - before} new, {bad} differ")

for rel, body in shaders.items():
    (out / rel).parent.mkdir(parents=True, exist_ok=True)
    (out / rel).write_bytes(body)
for rel, (h1, h2, entries) in dbs.items():
    data, index = bytearray(h1), bytearray(h2)
    for key, (head, record) in entries.items():
        index += key + head + struct.pack("<Q", len(data) + 40)
        data += record
    (out / rel).mkdir(parents=True, exist_ok=True)
    (out / rel / "foz_cache.foz").write_bytes(data)
    (out / rel / "foz_cache_idx.foz").write_bytes(index)
    print(f"{rel}: {len(entries)} entries, {len(data) >> 10} KB")
print(f"{len(shaders)} shader files, {sum(map(len, shaders.values())) >> 10} KB")