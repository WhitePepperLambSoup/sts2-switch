"""Find every place the compiled game can walk into .NET's OpenSSL shim.

On Switch there is no libssl, and the shim answers that with abort(), not an
exception (see patches/STS2Switch/CryptoPatches.cs). This sweeps all direct
branches in libsts2.so, names both ends from the .dbg symbols, and fails if
game code calls System.Security.Cryptography, or starts an HTTP request, from a
function that is not on the reviewed list below.

It sees direct calls only. A call through an interface or delegate does not show
up, so a pass means "no known way in", not a proof.

Run it after every game update, before copying libsts2.so to the SD card.

usage: python tools/check_openssl_callers.py <libsts2.so> <libsts2.so.dbg> <llvm-nm>
needs numpy
"""
import bisect
import re
import struct
import subprocess
import sys

import numpy as np

# Callers that exist in the binary but cannot run on Switch. Keep the reason.
REVIEWED = {
    r"^Sentry_": "every Sentry entry point is suppressed (PlatformPatches.cs)",
    r"^GodotSharp_Godot_StringExtensions__(Md5|Sha1|Sha256)Buffer$": "no caller in the game",
    r"^_0Harmony_Mono_(Cecil|Security)_": "writes assemblies for Harmony patches; only mods do that, and none load",
    r"^sts2_MegaCrit_Sts2_Core_Runs_Metrics_MetricUtilities_": "gated on PrefsSave.UploadData, patched to false",
    r"^sts2_MegaCrit_Sts2_Core_Daily_TimeServer__RequestTime(Internal)?_d__": "only builds the client; the request is replaced (CryptoPatches.cs)",
    r"^sts2_MegaCrit_Sts2_Core_Nodes_Screens_FeedbackScreen_NSendFeedbackScreen__PutWithNewClient_d__": "replaced (CryptoPatches.cs); state machine is dead code",
}
CALLEE = re.compile(
    r"^(System_Security_Cryptography_System_Security_Cryptography_"
    r"(RandomNumberGenerator|SHA\w*|MD5\w*|HMAC\w*|Aes\w*|RSA\w*|ECD\w*|Hash\w*|Incremental\w*|Rfc2898\w*"
    r"|X509Certificates_X509(Certificate2?|Chain|Store))_"
    r"|System_Net_Http_System_Net_Http_HttpClient__"
    r"|System_Net_Security_System_Net_Security_SslStream__(_ctor|Authenticate\w*))")
GAME = re.compile(r"^(sts2|GodotSharp|STS2Switch|Sentry|Steamworks|SmartFormat|_*0Harmony|MonoMod|Mono_)\w*")


def main():
    so, dbg, nm = sys.argv[1:4]
    data = open(so, "rb").read()
    phoff, = struct.unpack_from("<Q", data, 0x20)
    phentsize, phnum = struct.unpack_from("<HH", data, 0x36)

    syms = []
    out = subprocess.run([nm, "--defined-only", dbg], capture_output=True, text=True, errors="replace").stdout
    for line in out.splitlines():
        p = line.split(" ", 2)
        if len(p) == 3 and p[1] in "tTwW" and p[0]:
            syms.append((int(p[0], 16), p[2]))
    if len(syms) < 10000:
        sys.exit(f"only {len(syms)} function symbols in {dbg}; is this the matching .dbg?")
    syms.sort()
    addrs = [a for a, _ in syms]
    targets = {a: n for a, n in syms if CALLEE.match(n)}
    if not targets:
        sys.exit("no OpenSSL-backed methods found by name; symbol naming changed, update CALLEE")
    tarr = np.fromiter(targets, dtype=np.int64)

    found, folded = {}, set()
    for i in range(phnum):
        t, flags, off, va, _, filesz, _, _ = struct.unpack_from("<IIQQQQQQ", data, phoff + i * phentsize)
        if t != 1 or not flags & 1:
            continue
        w = np.frombuffer(data, dtype="<u4", count=filesz // 4, offset=off)
        for op in (0x94000000, 0x14000000):  # bl, and b for tail calls
            idx = np.nonzero((w & 0xFC000000) == op)[0].astype(np.int64)
            imm = (w[idx] & 0x3FFFFFF).astype(np.int64)
            imm[imm >= 0x2000000] -= 0x4000000
            src = va + idx * 4
            dst = src + imm * 4
            hit = np.isin(dst, tarr)
            for s, d in zip(src[hit].tolist(), dst[hit].tolist()):
                end = bisect.bisect_right(addrs, s)
                start, caller = syms[end - 1]
                if not GAME.match(caller):
                    continue
                # ILC merges methods with identical bodies: a trivial getter in
                # the game can be a lone `b` to a byte-identical getter in the
                # framework. That is shared code, not a call. Printed anyway, so
                # a genuine one-instruction forwarder cannot hide here.
                size = (addrs[end] if end < len(addrs) else s + 64) - start
                if op == 0x14000000 and s == start and size <= 16:
                    folded.add((caller, targets[d]))
                else:
                    found.setdefault(caller, set()).add(targets[d])

    bad = 0
    for caller in sorted(found):
        why = next((r for p, r in REVIEWED.items() if re.match(p, caller)), None)
        if why:
            print(f"ok   {caller[:120]}   ({why})")
            continue
        bad += 1
        print(f"BAD  {caller[:150]}")
        for callee in sorted(found[caller]):
            print(f"        -> {callee[:150]}")
    for caller, callee in sorted(folded):
        print(f"same {caller[:90]} == {callee[-70:]}")
    print(f"{len(found)} caller(s), {bad} not reviewed; {len(folded)} merged bodies listed as 'same'")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
