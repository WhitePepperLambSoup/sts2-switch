"""Prepares the Chinese fonts for the console: small fonts, and every glyph computed.

usage: python tools/make_glyphs.py subset <work folder>
       python tools/make_glyphs.py pack   <work folder> <sts2.glyphs>

Why: see the text_server_adv.cpp note in tools/apply_engine_patches.py. The shipped
font files also carry 150 MB of finished glyph textures, all of which the game loads
at startup; with every glyph in a file of its own those can go, and so can the part
of each font the game has no use for.

The whole sequence (docs/V0115_NOTES.md has the exact commands):
  1. glyphs.gd extract    fonts and the characters of the text, with the PC game
  2. make_glyphs.py subset
  3. glyphs.gd build      sts2_fonts.pck, which replaces the three font files
  4. glyphs.gd bake
  5. make_glyphs.py pack  sts2.glyphs

The fonts keep the characters of the text plus GB 2312, so a name typed by a player
still shows; a glyph that is not in sts2.glyphs is computed when it is needed.
"""
import struct
import sys
from compression import zstd
from pathlib import Path

step, work = sys.argv[1], Path(sys.argv[2])

if step == "subset":
    from fontTools import subset

    keep = set(work.joinpath("chars.txt").read_text(encoding="utf-8"))
    for hi in range(0xA1, 0xF8):
        for lo in range(0xA1, 0xFF):
            try:
                keep.add(bytes((hi, lo)).decode("gb2312"))
            except UnicodeDecodeError:
                pass
    keep |= {chr(c) for r in ((0x20, 0x180), (0x2000, 0x2070), (0x20A0, 0x20C0), (0x2190, 0x2200), (0x2460, 0x2500),
                              (0x25A0, 0x2700), (0x3000, 0x3040), (0xFE30, 0xFE50), (0xFF00, 0xFFF0)) for c in range(*r)}
    for src in sorted(work.glob("*.otf")):
        if src.name.endswith(".sub.otf"):
            continue
        opt = subset.Options(layout_features=["*"], name_IDs=["*"], notdef_outline=True, recalc_bounds=False, hinting=True, desubroutinize=False)
        font = subset.load_font(str(src), opt)
        before = font["maxp"].numGlyphs
        s = subset.Subsetter(opt)
        s.populate(unicodes=[ord(c) for c in keep])
        s.subset(font)
        dst = src.with_suffix(".sub.otf")
        subset.save_font(font, str(dst), opt)
        print(f"{src.name}: {before} -> {font['maxp'].numGlyphs} glyphs, {src.stat().st_size >> 10} -> {dst.stat().st_size >> 10} KB")

elif step == "pack":
    M = 0xffffffff
    def murmur(v, seed=0x7F07C65):             # hash_murmur3_one_32 in hashfuncs.h
        v = v * 0xcc9e2d51 & M
        v = (v << 15 | v >> 17) & M
        seed ^= v * 0x1b873593 & M
        seed = (seed << 13 | seed >> 19) & M
        return seed * 5 + 0xe6546b64 & M
    def mix(h):                                # hash_fmix32
        h ^= h >> 16
        h = h * 0x85ebca6b & M
        h ^= h >> 13
        h = h * 0xc2b2ae35 & M
        return h ^ h >> 16

    raw = work.joinpath("glyphs.raw").read_bytes()
    at, glyphs = 0, {}
    while at < len(raw):
        font, glyph, size, rng, *tf, w, h, _, _ = struct.unpack_from("<12I", raw, at)
        how = murmur(rng, murmur(size))
        for x in tf:
            how = murmur(x, how)
        key = font << 32 | (mix(how) & 0xffff) << 16 | glyph
        px = raw[at + 48:at + 48 + w * h * 4]
        assert len(px) == w * h * 4 and key not in glyphs and glyph < 0x10000
        glyphs[key] = (w, h, px)
        at += 48 + w * h * 4
    blobs, entries = [], {}
    offset = 16 + len(glyphs) * 24
    for key, (w, h, px) in glyphs.items():   # in the order of the text
        z = zstd.compress(px, level=19)
        assert zstd.decompress(z) == px
        entries[key] = struct.pack("<QIHH", offset, len(z), w, h)
        blobs.append(z)
        offset += len(z)
    keys = sorted(glyphs)
    with open(sys.argv[3], "wb") as f:
        f.write(b"STS2GLY1" + struct.pack("<Q", len(keys)))
        f.write(b"".join(struct.pack("<Q", k) for k in keys))
        f.write(b"".join(entries[k] for k in keys))
        f.write(b"".join(blobs))
    print(f"{len(keys)} glyphs, {len(raw) >> 20} MB -> {offset >> 20} MB, {sum(map(len, blobs)) // max(len(keys), 1)} bytes each")
else:
    sys.exit(__doc__)