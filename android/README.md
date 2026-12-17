# The same game on an Android phone

An app around the files that go on the Switch's SD card: the same engine, the same
`libsts2.so`, FMOD and Spine. Its reason to exist is multiplayer: a phone, a tablet
and a Switch on one Wi-Fi play together, because they run the same build of the game.

Like the Switch build it contains nothing of the game when it is in this repository.
The `.apk` you build does (`libsts2.so` is the game's code), so it is for your own
devices: **do not upload or share it**. Friends build theirs from their own Steam copy.

## Building

After steps 1 and 2 of [docs/INSTALL_zh-CN.md](../docs/INSTALL_zh-CN.md), which build the
engine and `libsts2.so`, with Android Studio or its command line tools (JDK 17 or later,
any NDK and its CMake; say which NDK in `gradle.properties`):

```powershell
gradle -p android :app:assembleRelease "-PgodotSrc=D:/sts2build/src/godot-4.5.1-stable" "-PfmodAar=<fmod addon>/libs/android/fmod-release.aar"
```

The result is `android/app/build/outputs/apk/release/app-release.apk`. It is signed with
the debug key of the PC it was built on; an `.apk` from another PC does not install over it.

The game data, with textures a phone's GPU reads directly, is one file:

```powershell
python tools\merge_pck.py dist\sts2_nx\sts2.pck dist\sts2_nx\save\sts2_astc.pck sts2.pck
```

Copy it anywhere on the phone; the app asks for it once and copies it to its own folder.
Afterwards the first copy can go. Over USB it can also be put there directly, as
`Android/data/io.github.sts2switch/files/sts2.pck`.

Needs a 64-bit phone with Android 8 and Vulkan 1.0 with ASTC textures, about 3 GB of
free space while importing and 1.5 GB afterwards.

## Saves

They are in `Android/data/io.github.sts2switch/files/save`, with the same names as in
`sts2_nx/save` on the SD card, so `default/1/profile1` can be copied either way. Close the
game first. Removing the app removes them, unless Android is told to keep its data.

## What is in it

| | |
|---|---|
| `StartActivity` | asks for `sts2.pck` the first time |
| `GameActivity` | sets what `source/main.c` sets on the console, starts Godot |
| `src/main/c/env.c` | `setenv()`; Java's own does not reach translated ARM code |
| `App` | puts the saves where a PC can reach them |
| `TouchMouse` | `touch_update()` of `source/nx_input.c`: one finger is the mouse |
| `LocalNetwork` | broadcasts and Wi-Fi without internet, for finding games |
| `assets/override.cfg` | engine settings, like `configs/override.cfg` |
| `shaders.zip` | `dist/sts2_nx/save/shader_cache`, put in by the build: Godot's compiled shaders are the same for both, and compiling them on the phone stops the game |

Godot's own Java half is compiled in from the checkout the engine was built from.

`patches/STS2Switch` is the same for both. What only the console needs asks
`OnAndroid.Yes` first, which is `STS2_ANDROID=1` in the environment.

When something is wrong: `Android/data/io.github.sts2switch/files/godot.log`, or
`adb logcat -s godot sts2 DOTNET`.

## Testing without a phone

An x86_64 emulator image with ARM translation (Android 16, Google APIs) runs it, slowly.
Lines in `files/arguments.txt` are added to the engine's command line, so with
`--script` and the path of `tools/armhost/probe.gd` beside it the game can be asked what
is on the screen, and play by itself. To join a game that `tools/armhost` hosts in a
container with the two ports published, the PC is `10.0.2.2`.
