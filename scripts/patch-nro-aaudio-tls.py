"""Binary-patch the prebuilt sts2.nro (v1.1.1 release) with the aaudio_shim.c fix.

usage: python scripts/patch-nro-aaudio-tls.py <sts2.nro> [--check]

The fix in source/aaudio_shim.c (tls_setup_guard() at the top of
puller_thread, 256 KB puller stack) needs devkitPro + the NVK Mesa build to
compile. This applies the same change to the released binary instead:

  * the threadCreate() entry for the AAudio puller is redirected to a 4-word
    stub placed in the zero padding at the end of the text segment:
        stp x0, x30, [sp, #-16]!
        bl  tls_setup_guard
        ldp x0, x30, [sp], #16
        b   puller_thread
  * the puller's stack size immediate goes from 0x10000 to 0x40000.

Every site is checked against the expected original bytes first; anything
unexpected aborts without writing. Running it on an already-patched file
reports that and changes nothing.
"""
import hashlib
import struct
import sys

PULLER = 0xB2390          # puller_thread
TLS_GUARD = 0xDD870       # tls_setup_guard
ADRP_SITE = 0xB2320       # adrp x1, puller_thread@page
ADD_SITE = 0xB2324        # add  x1, x1, puller_thread@pageoff
STACK_SITE = 0xB2334      # mov  x4, #stack_size
STUB = 0xC0AEC0           # zero padding, end of text segment (code ends 0xc0ae7c)
TEXT_END = 0xC0B000


def adrp(rd, pc, target):
    imm = ((target & ~0xFFF) - (pc & ~0xFFF)) >> 12
    return 0x90000000 | ((imm & 3) << 29) | (((imm >> 2) & 0x7FFFF) << 5) | rd


def add_imm(rd, rn, imm12):
    return 0x91000000 | (imm12 << 10) | (rn << 5) | rd


def branch(pc, target, link):
    off = (target - pc) >> 2
    return (0x94000000 if link else 0x14000000) | (off & 0x3FFFFFF)


ORIGINAL = {
    ADRP_SITE: adrp(1, ADRP_SITE, PULLER),
    ADD_SITE: add_imm(1, 1, PULLER & 0xFFF),
    STACK_SITE: 0xD2A00024,                     # mov x4, #0x10000
    PULLER: 0xA9BD7BFD,                         # stp x29, x30, [sp, #-0x30]!
    TLS_GUARD: 0xD299BDE1,                      # mov x1, #0xcdef
    TLS_GUARD + 0x1C: 0xD51BD040,               # msr tpidr_el0, x0
    TLS_GUARD + 0x20: 0xD65F03C0,               # ret
}
PATCHED = {
    ADRP_SITE: adrp(1, ADRP_SITE, STUB),
    ADD_SITE: add_imm(1, 1, STUB & 0xFFF),
    STACK_SITE: 0xD2A00084,                     # mov x4, #0x40000
    STUB + 0x0: 0xA9BF7BE0,                     # stp x0, x30, [sp, #-16]!
    STUB + 0x4: branch(STUB + 0x4, TLS_GUARD, True),
    STUB + 0x8: 0xA8C17BE0,                     # ldp x0, x30, [sp], #16
    STUB + 0xC: branch(STUB + 0xC, PULLER, False),
}


def word(buf, off):
    return struct.unpack_from("<I", buf, off)[0]


def main():
    path = sys.argv[1]
    check_only = "--check" in sys.argv[2:]
    buf = bytearray(open(path, "rb").read())
    if buf[0x10:0x14] != b"NRO0" or struct.unpack_from("<II", buf, 0x20) != (0, TEXT_END):
        sys.exit("not the expected sts2.nro layout (text segment 0..0xc0b000); nothing written")

    if all(word(buf, o) == w for o, w in PATCHED.items()):
        print("already patched; nothing to do")
        return
    bad = [o for o, w in ORIGINAL.items() if word(buf, o) != w]
    bad += [o for o in range(STUB, STUB + 16, 4) if word(buf, o) != 0]
    bad += [o for o in range(STUB - 0x40, STUB, 4) if word(buf, o) != 0]
    if bad:
        sys.exit("unexpected bytes at " + ", ".join(f"0x{o:x}" for o in bad)
                 + " -- not the v1.1.1 release build; nothing written")
    if check_only:
        print("unpatched v1.1.1 build; patch applies cleanly")
        return

    for off, w in PATCHED.items():
        struct.pack_into("<I", buf, off, w)
    open(path, "wb").write(buf)
    print(f"patched {path}\nsha256 {hashlib.sha256(buf).hexdigest()}")


if __name__ == "__main__":
    main()
