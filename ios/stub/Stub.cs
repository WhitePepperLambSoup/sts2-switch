// A stand-in for the game code, for checking the iOS app's build where the game's files
// are not (the workflow ios-engine): NativeAOT for ios-arm64, the frameworks, the link
// and the archive. The app it makes does not run a game: the engine finds this entry
// point, is told that it failed, and stops.
//
// MIT license; see LICENSE.
using System.Runtime.InteropServices;

public static class Stub
{
    [UnmanagedCallersOnly(EntryPoint = "godotsharp_game_main_init")]
    private static int Init(nint getProcAddress, nint library, nint initializationData, int version) => 0;
}
