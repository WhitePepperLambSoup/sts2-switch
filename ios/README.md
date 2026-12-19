# The same game on an iPad or iPhone

An app around the same engine edits, the same game code with the same patches, FMOD and
Spine as the Switch and Android builds, so it plays with them on one Wi-Fi.

Like the other builds it contains nothing of the game when it is in this repository. The
app you build does (the game's code is compiled into it), so it is for your own devices:
build it into **your own private repository** and install it through TestFlight's
internal testing, which only reaches your own Apple account's testers. Never put the
compiled game code, the app or `sts2.pck` anywhere public.

No Mac is needed: GitHub's macOS runners do the Apple part.

## How it is built

1. **The engine**, here, by [`.github/workflows/ios-engine.yml`](../.github/workflows/ios-engine.yml):
   [`build-engine.sh`](build-engine.sh) builds stock Godot 4.5.1 with
   [`tools/apply_engine_patches.py`](../tools/apply_engine_patches.py) for iOS (template_release,
   arm64, C#, Metal) and publishes the library as a release named by
   [`engine-tag.sh`](engine-tag.sh). Nothing of the game is in it. The same workflow then
   builds the whole app with [`stub/`](stub) in place of the game code and throws it away,
   so that a mistake in this folder shows up here, on GitHub's free runners for public
   repositories.
2. **The app**, in your private repository, which holds `refs/`: the 14 assemblies that
   `scripts/build-windows-native.ps1` leaves in `work/aot-build/refs` (the game's code with the
   patches woven in), and a workflow that checks out this repository and runs, on a Mac:

   | | |
   |---|---|
   | [`fetch.sh`](fetch.sh) | the engine release and the official FMOD and Spine releases, checked by SHA-256 |
   | [`publish-aot.sh`](publish-aot.sh) | NativeAOT for `ios-arm64` of `aot/sts2.aot.csproj` with `-p:AotReferenceDir=refs`, as for the console; on `macos-15`, because .NET 9 needs the classic linker of Xcode 16, which Xcode 27 no longer has ([dotnet/runtime#119380](https://github.com/dotnet/runtime/issues/119380)) |
   | [`prepare.sh`](prepare.sh) | the frameworks, the icon and the Xcode project ([`project.yml`](project.yml), XcodeGen) |
   | [`archive.sh`](archive.sh) | the archive, without signing, and checks of what the engine and FMOD look for in it |

   and uploads it to App Store Connect with an App Store Connect API key, signed by the
   distribution certificate Apple keeps for your team: `xcodebuild -exportArchive` with
   `method app-store-connect`, `destination upload`, `testFlightInternalTestingOnly` and
   `-allowProvisioningUpdates`.

That workflow is not in this repository, because it only makes sense next to the game's
files. macOS runners of a private repository cost ten times the minutes of Linux ones.

## The game data

The app asks for `sts2.pck` the first time it starts: the same file as for the Android app
(`tools/merge_pck.py`, with the ASTC textures, which Apple's GPUs read directly). Pick it
in the app, or copy it into the app's folder with the Files app ("On My iPad") or with a
cable from a computer; the app starts by itself once it is whole. About 1.5 GB.

Everything else of the player's is in the same folder (`Documents` of the app): the saves
(`default/1/...`, the same names as on the SD card and on Android), `godot.log`, and
`arguments.txt` for tests, one argument a line. Removing the app removes them.

## What is in it

| | |
|---|---|
| `Shell.mm` | the page that asks for `sts2.pck`; the command line and the environment the game code reads (`STS2_IOS=1`, as `GameActivity.java` does on Android); `load_all_fmod_plugins`, which FMOD's library wants from the app |
| `Info.plist` | landscape, full screen, file sharing, local network (for multiplayer), and the scene the engine edits add |
| `override.cfg` | engine settings, like `android/.../override.cfg`, copied beside the game data at every start |
| `project.yml`, `prepare.sh` | the Xcode project, and the parts that are not in the repository |
| `build-engine.sh`, `engine-tag.sh` | the engine library and the name of its release |
| `stub/` | a library with the game code's entry point and nothing else, for the check |

The engine edits for iOS (`main_utilities.mm`, `app_delegate_service.mm`) let the app add
its arguments, wait for the game data before the engine starts, and give Godot 4.5 the
scene lifecycle that apps built with the iOS 27 SDK must have.

How the engine finds the rest: the game code is `Frameworks/sts2.framework/sts2`, where
`try_load_native_aot_library` ends up looking for `sts2.dylib`. FMOD's `.gdextension` names
an `.xcframework`, so the engine looks for its entry point in the app itself: the app links
`libGodotFmod.ios.template_release.framework`, and FMOD finds the system's audio functions
through the app in turn. Spine's `.framework` is found in `Frameworks`. Sentry has no iOS
library and fails harmlessly, as on Android.

In `patches/STS2Switch`, `OnAndroid.Yes` is also true on iOS, and
[`IosTouch.cs`](../patches/STS2Switch/IosTouch.cs) makes the touches the mouse, with the rules of
`TouchMouse.java`. `STS2_TOUCH_MOUSE=1` turns it on elsewhere for tests:
`tools/armhost/probe.gd` has `tap`, `hold`, `tap2` and `watch` for that.

Needs iOS 16 or later. Built for iPad and iPhone; tested on neither yet.
