# Steam v0.115.0 (public-beta) compatibility notes

Base: Hahalegend's v0.111.1 fork (`v1.1.1-v0.111.1`).

**Status:** plays on a Switch Lite (firmware 21.2.0, Atmosphère 1.10.2, emuMMC), checked
on 2026-12-16. From launch to the game's first scene 8.7 s, menus near 60 fps, runs about
30 fps at 720p with the clocks in `configs/config.txt`.

## What was checked against v0.115.0

| Check | Result |
|---|---|
| Godot engine version in `SlayTheSpire2.pck` header | still **4.5.1**, so either a stock 4.5.1 engine (see below) or StS2Launcher APK v0.3.17's still matches |
| `StS2Patcher --strict` weave of every `[Switch*]` patch | **120 applied, 0 skipped, 0 failed** (99 before this branch) |
| Reflection targets that only fail at runtime (`GetField`/`GetMethod` by string) | all present: `NRunMusicController._proxy/_currentTrack`, `NCard._portraitCanvasGroup/_portrait`, `GodotControllerInputStrategy._controllerConfig`, `ModelDb._contentById/GetId(Type)/AllAbstractModelSubtypes`, `AbstractModel.<Id>k__BackingField`, `NTrail2D` fields, `NMapDrawings.DrawingState.drawViewport`, `PacketWriter.WarnOnGrow`, `GodotFileIo.GetFullPath/WriteFile`, `AssetLoadingSession` queues + `FinalizeLoading` |
| Concrete `res://` paths in `PreloadPatches` | all present in the v0.115.0 pck index |
| `[ModuleInitializer]`s in the shipped assemblies | one not yet handled: `Sentry.Godot.Interop.NativeLibResolver.Init` (now stubbed) |
| P/Invoke surface of `sts2.dll` | only `libc` `sigaction`/`sigaltstack` (from `CrashSignalHandlers`), reached solely from `SentryService.Initialize*`, which stays suppressed |
| NativeAOT compile on Windows (SDK 9.0.317, ILCompiler 9.0.19, NDK r27c, repo path containing spaces) | **succeeds** in ~6 min; `check_aot_so.py` → `usable`, exports `godotsharp_game_main_init` |
| `LOAD span` of the v0.115.0 payload | **151.9 MB** (v0.111.1 was ~135 MB). Fits `DOTNET_SO_SLICE` = 160 MB in `source/main.c`, ~8 MB headroom. If a later game update crosses 160 MB, the `.nro` must be rebuilt with a larger slice. |
| `tools/patch_aot_threadpool.py` | all 3 `PortableThreadPool` functions found and patched |

(That first compile check was a throwaway; the shipped build is described next.)

## Building without the StS2Launcher APK

The APK is only distributed on Discord, so this branch can produce every native
library from official sources instead: `scripts/build-native-from-source.ps1`,
then `scripts/build-windows-native.ps1 -NativeDir <that folder>`. The `-ApkPath`
route still works.

| Library | Source | Evidence it is the right one |
|---|---|---|
| `libgodot_android.so` | stock Godot `4.5.1-stable` + one `.NET` loader edit (`tools/apply_engine_patches.py`, below) built locally: `platform=android target=template_release arch=arm64 module_mono_enabled=yes production=yes swappy=no`, NDK r28b (`28.1.13356709`, the version `detect.py` pins) | Steam's `GodotSharp.dll` is `4.5.1+f62fdbde15035c5576dad93e586201f4d41ef0cb`, the exact `4.5.1-stable` tag, i.e. the stock NuGet build, so it binds to a stock engine. Binary reports `4.5.1.stable.mono` and contains the `godot_plugins_initialize` NativeAOT loader. |
| `libGodotFmod.android.template_release.arm64.so`, `libfmod.so`, `libfmodstudio.so` | utopia-rise/fmod-gdextension release `6.1.0-4.5.0` (`addons.zip`, FMOD 2.03.06) | its `libGodotFmod.windows.template_release.x86_64.dll`, `fmod.dll`, `fmodstudio.dll` are **byte-identical** to the Steam install's |
| `libspine_godot.android.template_release.arm64.so` | official spine-godot GDExtension `4.2` for Godot `4.5.1-stable` (skeletons in the pck are 4.2.x) | its Windows DLL is **byte-identical** to the Steam install's |
| `libc++_shared.so` | NDK r28b sysroot, same NDK as the engine | — |
| `GodotSharp.dll` | Steam install | `build-windows-native.ps1 -NativeDir` refuses to build if the engine is not the same `X.Y.Z.stable` |
| `assets/` | empty directory | the APK's `assets/` only holds the Android launcher's own UI plus the FMOD libs listed above; the Switch build passes `--main-pack` |

Why the stock engine, with one source edit, can replace the launcher's custom one:

- `source/patch.c` (binary patches keyed to an engine build) is empty.
- The wrapper reaches the engine only through the standard
  `Java_org_godotengine_godot_GodotLib_*` entry points.
- `source/main.c` already notes that the launcher's two engine patches
  (Vulkan pipeline-cache persistence, canvas ubershaders) are not used here.

**The one difference that matters is the .NET loader, and it was found on
hardware.** The black screen after boot showed this in `user://logs/godot.log`:

```
FMOD Sound System: Successfully initialized
ERROR: .NET: Assemblies not found
   at: initialize (modules\mono\mono_gd\gd_mono.cpp:647)
```

- **Stock 4.5.1:** on Android it sets the assemblies directory to
  `res://.godot/mono/publish/arm64` (`godotsharp_dirs.cpp`). It aborts .NET
  initialisation unless that directory exists *inside the pack*, and the
  Steam pack has no such directory.
- **The launcher's engine:** it checked a data path instead.
  `source/main.c` creates that path, and its log line reads "Setting
  api_assemblies_dir to data path".
- **The fix:** `tools/apply_engine_patches.py` edits `GDMono::initialize`.
  `build-native-from-source.ps1` applies it, and refuses an engine binary that
  lacks it. On Android, when the directory is missing, the engine calls stock
  `try_load_native_aot_library`, which does `dlopen("lib" + assembly_name + ".so")`.
  It also skips the hostfxr/CoreCLR probes, which cannot succeed here.
- **Why the name matches:** the pack's `dotnet/project/assembly_name` is `sts2`.
  The engine therefore asks for `libsts2.so`, the name `dlopen_fake` serves as
  the dotnet module.
- **Entry point:** `godotsharp_game_main_init` is exported by the AOT payload.
  It is the 4-argument non-tools signature that `source/main.c`'s trampoline
  wraps.

Swappy is deliberately not linked: `source/main.c` documents it deadlocking on
swapchain recreation on Switch (no Choreographer). Without it the engine simply
has no frame-pacing code, which is strictly safer than disabling it by setting.

Offline checks on the self-built set:

- `libgodot_android.so` LOAD span **68.65 MB**, inside the 78 MB engine slot
  (`SO_HEAP_RESERVE` 256 − `CXX_SO_SLICE` 2 − `DOTNET_SO_SLICE` 160 − `GDEXT_SO_SLICE` 16).
  `libc++_shared.so` 1.27 MB (slot 2 MB). FMOD + Spine 6.8 MB (slot 16 MB).
- `tools/import_gap.py`: of the engine's 549 undefined dynamic symbols, the only
  ones not provided by the wrapper are six weak `_ZTH*` thread-local init hooks
  (null when absent, by design). The FMOD/Spine libs show the same profile plus
  `memfd_create`. `libcamera2ndk.so`/`libmediandk.so` imports are already
  stubbed in `source/imports.c`.

The self-built set is what runs on the console; the APK route remains available.

## Changes in this branch

1. **`PlatformPatches`**: `[SwitchReplace]` on `Sentry.Godot.Interop.NativeLibResolver.Init`
   (`Optional`). It is a module initializer, so it runs during NativeAOT startup
   before any Godot hook; Sentry is fully disabled on Switch, so it is dead weight.
2. **`ModelDbPatches`**: `ModelDb.Init` became `Init(Type[]? injectedModelTypes = null)`.
   The two-phase replacement now binds that argument and defers to the original
   when it is non-null (an explicit subset, e.g. tests or mod injection). The only
   shipping caller, `OneTimeInitialization`, passes null, so default behaviour is
   unchanged. `AbstractModel..ctor` still uses the `GetByIdOrNull` duplicate check
   that the v0.111.1 fix targets.
3. **`PreloadPatches`**: v0.115.0 adds a sixth playable character, **Fool**
   (`ModelDb.AllCharacters`). Added `fool_energy_icon.png`,
   `fool_transition_mat.tres`, plus `watcher_`/`colorless_energy_icon.png`, to the
   warm-asset list. All entries are behind `ResourceLoader.Exists`, so absent
   ones are skipped. `card_trail_fool.tscn` is already covered by the generic
   `card_trail_<slug>` filter.

4. **`source/aaudio_shim.c`**: `puller_thread` calls
   `tls_setup_guard()` first, and its stack grows from 64 KB to 256 KB.
   Its priority is now `0x2B`, one above the game thread (`0x2C`): FMOD 2.03
   mixes inside this callback, and at `0x2D` on the same core a long engine
   step starved the mixer.
   - **Symptom on hardware:** with the self-built native libs, the game
     closed about 1 to 10 s after `GodotLib.setup`, showing "The software
     was closed because an error occurred".
     - The Atmosphère report is a `User Break` at `sts2 + 0xbc2fc4`.
     - Atmosphère reports `User Break` because the wrapper's
       exception handler ends in `svcBreak`. In the release build
       `debugPrintf` is a no-op, so the `[xd]` dump is lost.
   - **The faulting thread is the AAudio puller:**
     - Its frame-pointer chain is the callback frame, then
       `puller_thread + 0x3c` (`0xb23cc`, right after `blr x4`), then libnx's
       thread entry.
     - The puller is created with a raw `threadCreate`, so `tpidr_el0` is 0.
     - `libfmod.so` and `libfmodstudio.so` read the stack-protector canary at
       `tpidr_el0 + 0x28` in 613 and 723 places respectively.
     - So the first data callback faults reading address `0x28`.
     - Every other thread that runs Android code already sets the guard
       (`audio.c`, `imports.c`, `jni_fake.c`, `main.c`).
   - **Why it showed up now:** FMOD 2.03 defaults to AAudio callback output.
   - **Stack size:** FMOD's own mixer thread default is 80 KB
     (`FMOD_THREAD_STACK_SIZE_MIXER`), and the callback runs the mixer, so 64 KB
     was too small.
   - **For the prebuilt v1.1.1 `sts2.nro`:** run `scripts/patch-nro-aaudio-tls.py`.
     It changes 21 bytes:
     - It redirects the `threadCreate` entry to a 4-instruction stub in the
       text segment's zero tail (`0xc0aec0`). The stub saves `x0`/`lr`, does
       `bl tls_setup_guard` and `b puller_thread`.
     - It changes `mov x4, #0x10000` to `#0x40000`.
     - Every original byte is verified before writing.
     - SHA256 before: `12430d467e4fee315066555c63ddb068eda95b68f5dc954fc0ed88d37d4f83de`.
       After: `37e2867c5ff34d592422fc2a9f11aa598b032173b73730519af10b7e64a5ef38`.
     - This patch is only for the prebuilt release. A self-built `sts2.nro`
       (item 6) already has the fix from source.

5. **Every exit path tells the system before ending the process** (`util.c`
   `sts2_terminate` for a normal quit, `sts2_die` for a failure; used by
   `main()`, the `exit`/`abort`/`_exit` hooks, `fatal_error`, and the libnx
   `userAppExit` backstop).
   - **Symptom on hardware:** after the .NET loader fix the game closed
     within a second of `[INFO] Current save versions`, with "an error
     occurred". The report (`01735692179`) is an Instruction Abort in process
     `hbloader`, on the `ret` after `svcSleepThread` (`sts2 + 0xbc2f10`), and
     the NRO is missing from the module list.
   - **Cause:** the game had already quit. `__libnx_exit` and newlib's
     `exit` hand control back to hbloader, which unmaps the NRO while FMOD,
     .NET and engine worker threads are still alive. The first one to wake
     runs into unmapped code. Any quit, clean or not, looked like a crash and
     hid its own reason.
   - **Now:** the process ends with `ISelfController::Exit` (command 0), and
     `svcExitProcess` only as a fallback. `svcExitProcess` alone was tried first
     and is not enough: without Exit the console still shows "an error
     occurred", with no Atmosphère report. libnx sends Exit itself only for NSO
     builds.
   - **On a failure** the system error dialog shows the reason, so it can be
     read without taking the SD card out. `abort()` also logs the managed call
     chain, found by scanning the stack for return addresses. Resolve one with
     `llvm-addr2line -f -e dist/libsts2.so.dbg 0x<offset>`.
   - The reason is written to `sts2_debug.log` and `boot_stats.txt`
     first. The quit requests (`forceQuit`, `restart`, `NGame.Quit`) and the
     end of the step loop also add a line to `boot_stats.txt`.
   - The `RaiseFailFastException` hook gained the v0.115 libsts2.so address
     (it changes with every build, see `so_addrs.sh` below). It now checks four instructions
     (`stp`/`mov`/`bl`/`bl`) instead of one: `stp x29, x30, [sp, #-16]!`
     alone opens a large share of all functions.

6. **Building `sts2.nro` yourself** (Docker, same steps as
   `.github/workflows/build-switch-nso.yml`):
   - Image `devkitpro/devkita64:latest`, plus the portlibs that workflow
     installs, plus the Mesa SDK zip from its release URL extracted to `/`.
   - `make -j16` builds the release. `make -j16 DEFINES=-DDEBUG_LOG=1` builds
     the logging build (`config.h` now accepts `DEBUG_LOG` from the command
     line).
   - Apart from these changes, the strings of a self-built NRO match the
     v1.1.1 release one-for-one (checked 2026-12-15), so the release was
     built from this tree.

7. **No OpenSSL: `patches/STS2Switch/CryptoPatches.cs`.** .NET's crypto on
   linux-bionic loads `libssl.so` and calls `abort()` when a symbol is missing.
   - **Symptom on hardware (2026-12-15):** "an error occurred" about 12 s after
     launch, no Atmosphère report. `sts2_debug.log` ends with
     `Cannot get required symbol a2d_ASN1_OBJECT from libssl` and `abort()`.
   - **Cause:** v0.115.0 seeds `Rng.Chaotic` with
     `RandomNumberGenerator.GetBytes`, in a static initialiser the game runs
     during startup.
   - **Patched:** that seed (now from `Guid.NewGuid`, which reads
     `/dev/urandom`), the SHA-1 and SHA-256 users, the daily run's time server
     request (falls back to the console clock), and the feedback upload.
   - **Check after every game update:** `tools/check_openssl_callers.py` lists
     game code that can reach crypto or HTTPS and fails on anything new.
   - **This alone was not enough:** `Guid.NewGuid` failed too, see item 8.

8. **Fortified libc variants must reach the same shim** (`libc_shim.c`,
   `imports.c`).
   - **Symptom on hardware (2026-12-15):** "an error occurred" during startup.
     The crash itself is a null reference in `NScreenShake._Process`
     (`libsts2.so + 0x51059b0`); the log shows a `CryptographicException` before
     it.
   - **Cause:** clang turns `read()` into `__read_chk` when it can see the
     buffer size. `read` had a shim that knows the synthetic `/dev/urandom`
     descriptor, `__read_chk` went straight to newlib. So `Guid.NewGuid` threw,
     `Rng`'s static constructor failed, and startup stopped half way.
   - **Check:** `tools/check_fortify_bypass.py --nm <llvm-nm> dist/sts2_nx/*.so`
     fails if any variant (`__*_chk`, `*64`, `*at`, `*v`) skips its shim.
   - **Fixed in the same sweep:**
     - `errno` values above 34 are translated from newlib to bionic numbers.
     - `stat` reports a distinct inode per path. It was 0 for every file, so
       `File.Move` took two different files for one.
     - Unsupported `ioctl` requests fail. They returned success, which made
       `File.Copy` write an empty file without an error.
     - `rename` keeps the destination when the source does not exist.
     - `pread`/`pwrite` are locked per descriptor, `pipe2` works.

9. **A null reference in C# is an exception, not a crash** (`nullref.c`,
   `nullref_entry.s`). .NET has no explicit null checks: it relies on a SIGSEGV
   handler that turns the fault into a `NullReferenceException`. Nothing
   delivered that signal here, so every `try`/`catch` around a null reference was
   dead code. Faults below 0x1000 inside `libsts2.so` now go to the handler the
   runtime registered; all others still end in the crash handler. Switch it off
   with `managed_nullref 0` in `config.txt`.

10. **Quitting could hang** (`aaudio_shim.c`, `audio_sink.c`, `main.c`). FMOD
    pauses the stream and then closes it. Close joined a thread that was waiting
    for room in a ring that a paused stream never drains. Close now wakes that
    thread, and `main()` waits 4 s at most for the game thread.

11. **The game starts in the console's language** (`jni_fake.c`). The locale was
    the constant `en_US`. A language chosen in the game's settings still wins.

12. **Stalls on card plays, on entering rooms and at startup.** The console ran
    the game, but the first use of almost anything stopped it. What it was, found
    with `tools/armhost/profile.py`, and what was done:

    | Cause | Done in |
    |---|---|
    | A compute shader and pipeline compiled for every GPU particle material, although particles are off here: 2.7 s each | `particles_storage.cpp` edit |
    | Chinese characters turned into distance fields one by one when first shown; 150 MB of finished glyph pictures read at startup | `sts2.glyphs` + `sts2_fonts.pck`, see below |
    | A C# stack trace for every engine message; the first one sorts a table of all methods | `error_macros.cpp` edit (`engine_verbose 1` brings them back) |
    | Map generation repeats the same path search over and over, about 1 s per act | `MapPerfPatches.cs`, identical maps (`tools/tests/map_pruning`) |
    | One asset per frame while loading a run | `PreloadPatches.cs`, 16 requests at a time |
    | Reflection over 1868 model types, and menu screens nobody opened | `BootPerfPatches.cs` |
    | Godot's own pipeline cache, 11 MB read and rewritten next to the driver's | `override.cfg` |
    | A lookup in the empty `assets` folder before every file | `godot_shim.c` |

    `boot_stats.txt` lists every frame over 100 ms with what it spent the time on,
    and the frame times of each half minute. That file is the first thing to look
    at when something still stutters.

13. **Touch** (`source/nx_input.c`, `patches/STS2Switch/TouchPatches.cs`). One
    finger is the left mouse button, with the hover first that the game insists
    on; a second finger is the right button. The C# side adds what a finger needs:
    holding a card still only shows it, lists scroll when dragged on a card or
    button, and a drag is not a click. `touch 0` in `config.txt` switches it off.

14. **Software keyboard** (`source/swkbd_shim.c`). Opening the card library gives its
    search box the focus for part of a frame, so a request now counts only once two
    frames have ended with it; a tap asks a second time when the finger goes up, so
    requests are ignored for 30 frames after a result.

15. **Multiplayer on the local network** (`LanPatches.cs`, `source/net_shim.c`). The
    game has it: without Steam, hosting opens an ENet server on UDP 33771. The joining
    side was never finished, and the wrapper refused every socket.
    - `net_shim.c` gives the engine IPv4 UDP over the console's sockets and translates
      between bionic's and BSD's numbers. The service starts with the first socket, so a
      game played alone does not pay for it.
    - `LanPatches.cs` finds games (UDP 33772: a broadcast, and the same question to every
      address of the /24, because many routers drop broadcasts), gives every device a
      player number that it keeps in `save/lan.cfg`, and brings the names along.
    - Both sides must be the same game: the version and the hash over all model ids are
      compared, and the room list says so before the join would fail. The version comes
      from `release_info.json` of the Steam folder, compiled into `libsts2.so`.
    - The rest is the game's own code. A run in progress cannot be joined; after a lost
      connection the host saves, quits and loads, and everybody joins again.

16. **Android** (`android/`, `AndroidPatches.cs`, `OnAndroid.cs`). One `libsts2.so` for
    both; what is only there for the console asks `OnAndroid.Yes`. The model hash is the
    same on both, which is what lets them play together.

17. **The first start on a phone or console that speaks Chinese** (`LanguagePatches.cs`).
    The game made a .NET culture out of the system's locale. Android says
    `zh_CN_#Hans`, which is none, and without ICU there are no others either. The
    locale's own letters are enough.

18. **The early access notice came back at every start**, because the game saves that it
    was seen only together with the next setting that changes (`SavePatches.cs`).

### The glyph files

`sts2.glyphs` holds every character of the Chinese and English text, computed
beforehand; `sts2_fonts.pck` holds the fonts without their unused part. They belong
together, and are only needed again when the game's text or fonts change:

```powershell
$w = "<repo>\work\glyphs"; $g = "<copy of the PC game>\SlayTheSpire2.exe"   # see "Testing the managed code"
& $g --headless --audio-driver Dummy --script "<repo>/tools/glyphs.gd" -- extract $w
python tools\make_glyphs.py subset $w
& $g --headless --audio-driver Dummy --script "<repo>/tools/glyphs.gd" -- build $w
& $g --headless --audio-driver Dummy --script "<repo>/tools/glyphs.gd" -- bake $w
python tools\make_glyphs.py pack $w dist\sts2_nx\sts2.glyphs
Copy-Item $w\sts2_fonts.pck dist\sts2_nx\
```

A character that is missing is computed when it is shown, as before. Without either
file the game uses its own fonts.

### Shader caches

The driver's cache (`save/cache/mesa`) and Godot's (`save/shader_cache`) come out
byte-identical on the PC, so they can be made there and shipped:
`GPU=1 AUTOSLAY=1` runs fill them, `tools/armhost/merge_caches.py` joins several.
Godot's are the same on a phone, so the `.apk` brings them along. The command `shaders`
of `probe.gd` makes the rest of them by loading every scene of the game once.
They are valid for one build of `sts2.nro`: a new Mesa build has another folder name
under `mesa_shader_cache_sf`.

## Running the real Switch binaries on a PC: `tools/armhost`

`armhost` is a small Linux/arm64 program that plays the part of the Horizon
kernel. It loads the real `sts2.elf`, which loads the real `libgodot_android.so`
and `libsts2.so`, and runs them without a screen under qemu in the Docker
container. **Run it before every hardware test.**

```powershell
docker exec sts2-build bash /src/tools/armhost/run.sh 600
```

- **It is trustworthy for this layer:** with the binaries of item 8 it fails with
  the same exception and crashes at the same address as the console.
- **`AUTOSLAY=1`** lets the game play a run by itself (its own test player):
  `AUTOSLAY=1 SAVE=/src/dist/unlocked_save run.sh 14000 --slow 12 -- --seed X`.
  `--slow` stretches time, because that player gives up after 10 s where the
  emulator needs longer.
- **`GPU=1`** runs the real NVK driver on a stand-in GPU: every shader is compiled
  and every command buffer is built, only nothing is drawn.
- **`--profile FILE`** samples all threads; `profile.py` turns that into a list of
  functions, for one stall if wanted. Its times are real milliseconds, the log's are
  divided by `--slow`.
- **`--touch` / `--touch-file`** move a finger on the touchscreen. With `probe.gd` in
  the save folder (`-- --script user://probe.gd`) the game answers questions about
  what is on the screen, so a menu or a fight can be played by hand.
- **`so_addrs.sh`** prints the two addresses that change with every `libsts2.so`
  (`kRaiseFailFastVaddrs` in `source/main.c`, `AUTOSLAY_POKE` in `run.sh`).
- **`--net 172.17.0.3/16 --player Anna`** puts the game on the container's network. Two
  containers play against each other, or one with `-p 33771-33772:33771-33772/udp` against
  the Android emulator on the same PC, where it is `10.0.2.2`. `probe.gd` can `click` by
  name and has a `bot` for runs with several players, which `AUTOSLAY` does not know.
  Afterwards the run histories in the two save folders must tell the same story.
- **"Initializing already initialized RID"** while loading without `GPU=1` comes from
  Godot's renderer for `--headless`, which does not expect several threads. Nothing is
  lost by it, and it does not happen with a real driver.
- **It reports** CPU exceptions, and files opened for writing while already open,
  which the console refuses.
- **It cannot cover** what the GPU draws and how fast, real sound, memory limits of
  the console, or the speed of the SD card.

## Testing the managed code on a PC first

`work/aot-build/patched` holds the game's assemblies with the Switch patches
woven in. They also run in a copy of the PC game, which catches errors in the
patches, save migration and model loading without a console:

1. Copy the game folder somewhere else, without `mods` and the Sentry DLL.
2. Overwrite its `data_sts2_windows_x86_64/*.dll` with the patched ones, and add
   `STS2Switch` and `STS2Switch.Attributes` to `sts2.deps.json`.
3. Set `APPDATA` to an empty folder for that process, so real saves are not
   touched, and run `SlayTheSpire2.exe --headless --audio-driver Dummy`.

On 2026-12-15 this reached the main menu in 8.7 s with the SD card's unlocked
save (migrated v24 to v27) and all 1868 models. It says nothing about NativeAOT
or the wrapper: a PC has its own crypto library, so it would not have caught
item 7 or 8. `tools/armhost` (above) covers those.

## Known limits

- `AudioPerfPatches` SFX remaps: FMOD's strings bank is compressed, so the
  remap targets could not be checked offline. Worst case: a few monster SFX are
  silent. No crash path.
- Entering a room can still stop the game for 0.1 to 0.6 s, at worst 1.3 s.
- Some enemy attack effects are missing: they need GPU particles or full-screen
  copies, which hang this driver (`skip_compute`, `ScreenVfxPatches`).
- First boot may still log "model(s) missing this session" while
  `modeldb_order.txt` learns the new Fool content; restart once as the log says.

## Rebuilding after every Steam update

The beta branch updates often. `libsts2.so` is compiled from `sts2.dll`, so the
`.pck` on the SD card and `libsts2.so` must come from the **same** Steam build.
After any update: rerun `scripts\build-windows-native.ps1` (or the Docker path),
re-copy `SlayTheSpire2.pck` as `sts2.pck`, and re-bake `sts2_astc.pck`.

The native libraries only need rebuilding when the game moves to another Godot
release (check `GodotSharp.dll`'s product version) or another FMOD/Spine build.
Then rerun `scripts\build-native-from-source.ps1 -GodotVersion X.Y.Z` with the
matching `-FmodRelease` / `-SpineVersion`; its byte-identity checks fail loudly
if a release does not match the game.
