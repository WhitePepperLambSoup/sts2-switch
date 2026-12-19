#!/bin/bash
# Gets the Xcode project of the iOS app ready on a Mac, in ios/build, then makes it with
# XcodeGen from ios/project.yml. Needs:
#
#   ENGINE     libgodot.ios.template_release.arm64.a (stock Godot 4.5.1 with
#              tools/apply_engine_patches.py; .github/workflows/ios-engine.yml)
#   GAME       the game code compiled by NativeAOT for ios-arm64 (a .dylib). It is made
#              from the game's own files, so it is never in this repository.
#   ADDONS     where the official releases are unpacked: fmod/libs/iOS/... from
#              fmod-gdextension 6.1.0-4.5.0, bin/ios/... from spine-godot 4.2 for 4.5.1
#   ICON       a picture for the icon (default: icon.jpg of the repository)
#
# The game data (sts2.pck) is not in the app: the app asks for it when it first starts.
#
# MIT license; see LICENSE.
set -euo pipefail
cd "$(dirname "$0")"
ICON="${ICON:-../icon.jpg}"
for v in ENGINE GAME ADDONS; do [ -n "${!v:-}" ] || { echo "$v is not set"; exit 1; }; done

rm -rf build
mkdir -p build/engine build/Frameworks
cp "$ENGINE" build/engine/libgodot.ios.template_release.arm64.a

# A dynamic library becomes a framework: its own folder, an Info.plist, and an install
# name that says where it is.
plist() { # framework binary-name bundle-id
	local fw=$1 bin=$2 id=$3 minos
	# awk reads to the end: leaving early could kill otool with SIGPIPE, and pipefail stops the script.
	minos=$(otool -l "$fw/$bin" | awk '/LC_BUILD_VERSION/ { f = 1 } f && $1 == "minos" && !m { m = $2 } END { print m }')
	cat > "$fw/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleDevelopmentRegion</key><string>en</string>
	<key>CFBundleExecutable</key><string>$bin</string>
	<key>CFBundleIdentifier</key><string>$id</string>
	<key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
	<key>CFBundleName</key><string>$bin</string>
	<key>CFBundlePackageType</key><string>FMWK</string>
	<key>CFBundleShortVersionString</key><string>1.0</string>
	<key>CFBundleVersion</key><string>1</string>
	<key>CFBundleSupportedPlatforms</key><array><string>iPhoneOS</string></array>
	<key>MinimumOSVersion</key><string>${minos:-12.0}</string>
</dict>
</plist>
PLIST
	plutil -lint "$fw/Info.plist"
}
wrap() { # name dylib bundle-id
	local fw="build/Frameworks/$1.framework"
	mkdir -p "$fw"
	cp "$2" "$fw/$1"
	install_name_tool -id "@rpath/$1.framework/$1" "$fw/$1"
	plist "$fw" "$1" "$3"
}

# The game code: the engine looks for <exe>/Frameworks/sts2.framework/sts2 (gd_mono.cpp,
# try_load_native_aot_library, then os_apple_embedded.mm, open_dynamic_library).
wrap sts2 "$GAME" io.github.sts2switch.game
# FMOD: the pack says ".xcframework", so the engine looks for fmod_library_init in the app
# itself (RTLD_SELF); the app links the framework, and it is found there. It also finds
# the system's audio functions and load_all_fmod_plugins (Shell.mm) through the app.
wrap libGodotFmod.ios.template_release \
	"$ADDONS/fmod/libs/iOS/libGodotFmod.ios.template_release.xcframework/ios-arm64/libGodotFmod.ios.template_release.universal.dylib" \
	io.github.sts2switch.fmod
# Spine: "ios/libspine_godot.ios.template_release.framework", found in <exe>/Frameworks.
SPINE=build/Frameworks/libspine_godot.ios.template_release.framework
cp -R "$ADDONS/bin/ios/libspine_godot.ios.template_release.framework" "$SPINE"
plist "$SPINE" libspine_godot.ios.template_release com.esotericsoftware.spine.spine-godot

for fw in build/Frameworks/*.framework; do
	b="$fw/$(basename "$fw" .framework)"
	xcrun bitcode_strip -r "$b" -o "$b.tmp" && mv "$b.tmp" "$b"     # the store refuses bitcode; usually there is none
	echo "$b: $(otool -D "$b" | tail -1)"
	lipo -info "$b"
done
# Through files: grep -q stops reading early, and with pipefail that can fail the check falsely.
nm -gU build/Frameworks/sts2.framework/sts2 > build/sts2.exports
nm -gU build/Frameworks/libGodotFmod.ios.template_release.framework/libGodotFmod.ios.template_release > build/fmod.exports
grep -q ' _godotsharp_game_main_init$' build/sts2.exports || { echo "the game code does not export godotsharp_game_main_init"; exit 1; }
grep -q ' _fmod_library_init$' build/fmod.exports || { echo "no fmod_library_init in FMOD"; exit 1; }

# One picture of 1024 points, through JPEG: the store refuses an icon that can be see-through.
A=build/Assets.xcassets; S=$A/AppIcon.appiconset
mkdir -p "$S"
echo '{"info":{"author":"xcode","version":1}}' > "$A/Contents.json"
echo '{"images":[{"filename":"icon.png","idiom":"universal","platform":"ios","size":"1024x1024"}],"info":{"author":"xcode","version":1}}' > "$S/Contents.json"
sips -s format jpeg -z 1024 1024 "$ICON" --out build/icon.jpg > /dev/null
sips -s format png build/icon.jpg --out "$S/icon.png" > /dev/null
sips -g pixelWidth -g hasAlpha "$S/icon.png" | tail -2

xcodegen generate --spec project.yml
