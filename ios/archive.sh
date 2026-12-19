#!/bin/bash
# Archives the app that prepare.sh got ready, without signing, checks what the engine and
# FMOD will look for in it at run time, and signs it ad hoc. Exporting it with
# xcodebuild -exportArchive then signs it for real.
#
# Usage: archive.sh OUT       makes OUT/STS2.xcarchive and OUT/*.log, OUT/*.txt
#   BUNDLE_ID      default: the one in project.yml
#   BUILD_NUMBER   default: 1
#
# MIT license; see LICENSE.
set -euo pipefail
mkdir -p "$1"
out=$(cd "$1" && pwd)
cd "$(dirname "$0")"

status=0
xcodebuild archive -project STS2.xcodeproj -scheme STS2 -configuration Release \
	-destination 'generic/platform=iOS' -archivePath "$out/STS2.xcarchive" \
	CODE_SIGNING_ALLOWED=NO ${BUNDLE_ID:+"PRODUCT_BUNDLE_IDENTIFIER=$BUNDLE_ID"} \
	"CURRENT_PROJECT_VERSION=${BUILD_NUMBER:-1}" > "$out/archive.log" 2>&1 || status=$?
grep -E "error:|Undefined symbols|ARCHIVE (SUCCEEDED|FAILED)" "$out/archive.log" | head -100 || true
if [ "$status" -ne 0 ]; then
	grep -A30 "Undefined symbols" "$out/archive.log" | head -80 || true
	tail -60 "$out/archive.log"
	exit "$status"
fi

app="$out/STS2.xcarchive/Products/Applications/STS2.app"
exe="$app/STS2"
# What the engine and FMOD look for at run time.
otool -L "$exe" | tee "$out/libraries.txt"
for l in libGodotFmod.ios.template_release.framework AudioToolbox.framework AVFoundation.framework Metal.framework; do
	grep -q "$l" "$out/libraries.txt" || { echo "::error::the app does not load $l"; exit 1; }
done
nm -gU "$exe" > "$out/exported.txt"
grep -q ' _load_all_fmod_plugins$' "$out/exported.txt" || { echo "::error::load_all_fmod_plugins is not visible in the app"; exit 1; }
for f in sts2 libGodotFmod.ios.template_release libspine_godot.ios.template_release; do
	test -f "$app/Frameworks/$f.framework/$f" || { echo "::error::$f.framework is not in the app"; exit 1; }
done
for k in CFBundleIdentifier CFBundleDisplayName CFBundleShortVersionString CFBundleVersion \
		CFBundleIcons:CFBundlePrimaryIcon:CFBundleIconName MinimumOSVersion DTSDKName \
		UIApplicationSceneManifest:UISceneConfigurations:UIWindowSceneSessionRoleApplication:0:UISceneDelegateClassName; do
	echo "$k: $(/usr/libexec/PlistBuddy -c "Print :$k" "$app/Info.plist")"
done
for f in PrivacyInfo.xcprivacy Assets.car override.cfg; do
	test -f "$app/$f" || { echo "::error::$f is not in the app"; exit 1; }
done

# The frameworks first: a bundle whose nested code is unsigned cannot be signed.
for fw in "$app"/Frameworks/*.framework; do codesign --force --sign - --timestamp=none "$fw"; done
codesign --force --sign - --timestamp=none "$app"
codesign --verify --deep --strict "$app"
du -sh "$app" "$app"/Frameworks/*
echo "the app is archived"
