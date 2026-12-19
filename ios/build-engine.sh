#!/bin/bash
# Builds the engine library of the iOS app on a Mac: stock Godot 4.5.1 with the edits of
# tools/apply_engine_patches.py, template_release, arm64, with C#, Metal. Nothing of the
# game is in it. The result is build/libgodot.ios.template_release.arm64.a.
#
# .github/workflows/ios-engine.yml runs this and publishes the library as a release
# named by ios/engine-tag.sh, where the app's build finds it.
#
# MIT license; see LICENSE.
set -euo pipefail
cd "$(dirname "$0")/.."
GODOT_TAG=4.5.1-stable
GODOT_COMMIT=f62fdbde15035c5576dad93e586201f4d41ef0cb   # the build of the game's GodotSharp.dll
SRC=build/godot
SCONS="${SCONS:-scons}"

rm -rf "$SRC"
mkdir -p build
git clone --quiet --depth 1 --branch "$GODOT_TAG" https://github.com/godotengine/godot.git "$SRC"
[ "$(git -C "$SRC" rev-parse HEAD)" = "$GODOT_COMMIT" ] || { echo "$GODOT_TAG is not $GODOT_COMMIT"; exit 1; }
python3 tools/apply_engine_patches.py "$SRC"

# lto=none: the app is linked by another Xcode run, which must be able to read the objects.
(cd "$SRC" && "$SCONS" platform=ios target=template_release arch=arm64 module_mono_enabled=yes \
	production=yes lto=none debug_symbols=no vulkan=no -j"$(sysctl -n hw.ncpu)")

lib=$(ls "$SRC"/bin/libgodot.ios.template_release.arm64*.a | head -1)
cp "$lib" build/libgodot.ios.template_release.arm64.a
ls -l build/libgodot.ios.template_release.arm64.a
# What the app needs from it, and what it needs from the app (ios/Shell.mm).
nm -gU build/libgodot.ios.template_release.arm64.a > build/engine-defined.txt 2>/dev/null || true
nm -u build/libgodot.ios.template_release.arm64.a > build/engine-undefined.txt 2>/dev/null || true
for s in _main '_OBJC_CLASS_$_GDTSts2Scene' '_OBJC_CLASS_$_GDTAppDelegateService'; do
	awk -v s="$s" '$NF == s { f = 1 } END { exit !f }' build/engine-defined.txt || { echo "missing in the library: $s"; exit 1; }
done
for s in _sts2_ios_hold _sts2_ios_arguments; do
	grep -qxF "$s" build/engine-undefined.txt || { echo "the library does not ask the app for $s: are the engine edits in?"; exit 1; }
done
echo "the engine library is complete"
