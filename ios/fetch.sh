#!/bin/bash
# Downloads what the iOS app is made of besides the game code, into DIR, each checked by
# SHA-256: the engine library from this repository's release (made by the workflow
# ios-engine) and the official FMOD and Spine releases.
#
#   DIR/libgodot.ios.template_release.arm64.a     ENGINE for prepare.sh
#   DIR/addons/                                   ADDONS for prepare.sh
#
# Usage: fetch.sh DIR       (REPO: where the engine release is; default this repository)
#
# MIT license; see LICENSE.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
REPO="${REPO:-WhitePepperLambSoup/sts2-switch}"
mkdir -p "$1"
cd "$1"

tag=$(bash "$here/engine-tag.sh")
base="https://github.com/$REPO/releases/download/$tag"
curl -fsSL -o engine.a.gz "$base/libgodot.ios.template_release.arm64.a.gz" || {
	echo "::error::no engine release $tag yet: the workflow ios-engine of $REPO makes it (about an hour)"; exit 1; }
curl -fsSL -o engine.sha256 "$base/SHA256.txt"
echo "$(awk '{ print $1 }' engine.sha256)  engine.a.gz" | shasum -a 256 -c
gunzip -c engine.a.gz > libgodot.ios.template_release.arm64.a
rm engine.a.gz engine.sha256
echo "engine: $tag"

curl -fsSL -o fmod.zip https://github.com/utopia-rise/fmod-gdextension/releases/download/6.1.0-4.5.0/addons.zip
curl -fsSL -o spine.zip https://spine-godot.s3.eu-central-1.amazonaws.com/4.2/4.5.1-stable/spine-godot-extension-4.2-4.5.1-stable.zip
shasum -a 256 -c <<'SUMS'
8796f6cd1cb38bf7ff4da2648f8af2695244ffdb80a7ac4ab8a171ca44895713  fmod.zip
47c823a47373374530443c71e6d827df1dd6d441390d95c7cea31c54bc64ee57  spine.zip
SUMS
rm -rf addons
mkdir addons
unzip -q fmod.zip 'fmod/libs/iOS/libGodotFmod.ios.template_release.xcframework/*' -d addons
unzip -q spine.zip 'bin/ios/libspine_godot.ios.template_release.framework/*' -d addons
rm fmod.zip spine.zip
