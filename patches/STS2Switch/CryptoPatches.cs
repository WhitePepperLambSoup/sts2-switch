// CryptoPatches.cs -- keep the game away from .NET's OpenSSL shim.
//
// On linux-bionic, everything in System.Security.Cryptography (and TLS, so any
// https:// request) goes through libSystem.Security.Cryptography.Native.OpenSsl.
// Its first use loads libssl.so and resolves several hundred symbols, and a
// missing one is not an exception:
//
//     [dl] dlopen("libssl.so")
//     [fd1] Cannot get required symbol a2d_ASN1_OBJECT from libssl
//     [nativeaot] abort() called!
//
// That is hardware run 4 of the v0.115.0 port (2026-12-15). The process is
// gone, nothing managed can catch it, and there is no OpenSSL on Switch. So the
// only fix is for the game never to get there.
//
// v0.115.0 made this a startup crash: Rng.CreateChaoticSeed, which initialises
// the static Rng.Chaotic, now calls RandomNumberGenerator.GetBytes.
//
// The list below is every direct caller in the compiled libsts2.so outside the
// framework, from a sweep of all branch instructions rather than a source
// search. What is left unpatched, and why it is not reached:
//   - Sentry.*                       all entry points suppressed (PlatformPatches)
//   - GodotSharp StringExtensions    Md5/Sha1/Sha256 helpers; the game calls none
//   - MetricUtilities.PutRequest     gated on PrefsSave.UploadData, patched false
// Re-run the sweep after a game update: tools/check_openssl_callers.py.
//
// None of these is Optional. A target that moved must fail the weave, because
// the alternative is the same silent abort on hardware.
//
// MIT license; see LICENSE.

using System;
using System.Net.Http;
using System.Text;
using System.Threading.Tasks;
using STS2Switch;

namespace STS2Switch.Patches;

[SwitchPatches(Note = "OpenSSL-backed crypto and HTTPS, which abort() the process on Switch")]
public static class CryptoPatches
{
    // 64 random bits without System.Security.Cryptography.
    //
    // Guid.NewGuid() fills its 16 bytes from System.Native's secure RNG, which
    // reads /dev/urandom; the wrapper serves that from Horizon's csrng (the log
    // shows "[rng] read(URANDOM_FD, 128) -> 128" on hardware). A v4 GUID fixes 6
    // bits: the top nibble of byte 7 and the top two bits of byte 8. Taking the
    // low half of one and the high half of another and XORing them leaves no
    // fixed bit, because the two fixed positions do not overlap.
    [SwitchReplace("MegaCrit.Sts2.Core.Random.Rng", "CreateChaoticSeed")]
    public static ulong CreateChaoticSeed()
    {
        byte[] a = Guid.NewGuid().ToByteArray();
        byte[] b = Guid.NewGuid().ToByteArray();
        return BitConverter.ToUInt64(a, 0) ^ BitConverter.ToUInt64(b, 8);
    }

    // SHA-1 of sts2.dll, for bug reports. There is no sts2.dll at run time here
    // (it is compiled into libsts2.so) and the game's own fallback value is 0.
    [SwitchReplace("MegaCrit.Sts2.Core.Debug.AssemblyHasher", "GetMainAssemblyHash")]
    public static int GetMainAssemblyHash() => 0;

    // Folder name for a mod's private storage: up to 32 sanitised characters,
    // then a hash suffix so that two ids which sanitise alike stay apart. Only
    // ever compared with itself on this device, so FNV-1a does the same job.
    [SwitchReplace("MegaCrit.Sts2.Core.Modding.ModStorageRules", "FolderNameFor")]
    public static string FolderNameFor(string modId)
    {
        var name = new StringBuilder();
        foreach (char c in modId.ToLowerInvariant())
        {
            if (name.Length == 32) break;
            bool keep = c is '-' or '_' or (>= '0' and <= '9') or (>= 'a' and <= 'z');
            name.Append(keep ? c : '_');
        }

        ulong hash = 14695981039346656037UL;
        foreach (byte x in Encoding.UTF8.GetBytes(modId))
            hash = unchecked((hash ^ x) * 1099511628211UL);

        return $"{name}-{hash:x16}";
    }

    // Not crypto, but the same feedback screen: asks Harmony for its patch list,
    // and Harmony's first use sets up run-time code generation, which NativeAOT
    // does not have. Nothing can be Harmony-patched here, so the answer is no.
    [SwitchReplace("MegaCrit.Sts2.Core.Modding.ModManager", "HasHarmonyPatches")]
    public static bool HasHarmonyPatches() => false;

    // https://time.megacrit.com, asked for by the daily run screen. null is the
    // game's own "no answer" value: DailyRunUtility.GetTimeServerTime then logs
    // it and uses the console's clock, so the daily run still opens.
    [SwitchReplace("MegaCrit.Sts2.Core.Daily.TimeServer", "RequestTimeInternal")]
    public static Task<long?> RequestTimeInternal(HttpClient client, string url)
        => Task.FromResult<long?>(null);

    // The feedback form's upload. A faulted task with the exception type the
    // sender already expects makes the screen report "could not send".
    [SwitchReplace("MegaCrit.Sts2.Core.Nodes.Screens.FeedbackScreen.NSendFeedbackScreen", "PutWithNewClient")]
    public static Task<HttpResponseMessage> PutWithNewClient(HttpContent content)
        => Task.FromException<HttpResponseMessage>(
            new HttpRequestException("Sending feedback needs HTTPS, which is not available on Switch"));
}
