#!/bin/bash
# Compiles a C# project with NativeAOT into a dynamic library for ios-arm64 on a Mac, and
# prints its path as the last line. For the app that is aot/sts2.aot.csproj with the game's
# assemblies (AotReferenceDir); ios/stub is a stand-in that checks the tools.
#
# Usage: publish-aot.sh PROJECT LOG [more dotnet publish arguments]
#
# MIT license; see LICENSE.
set -euo pipefail
proj=$1
log=$2
shift 2

# .NET 9's NativeAOT needs Apple's classic linker for anything the size of the game: the
# new one stops on its object file ("too many large addends", dotnet/runtime#119380, fixed
# from .NET 10 on). .NET 9 asks for it with -ld_classic. Xcode 27 no longer has it and only
# warns that the option is ignored, so this runs on a runner with an older Xcode (macos-15)
# and picks one whose ld still takes the option.
classic() { # DEVELOPER_DIR: does its ld have ld_classic?
	local out
	out=$(DEVELOPER_DIR="$1" xcrun ld -ld_classic -v 2>&1) || return 1
	case "$out" in *"no longer supported"* | *"ignored"*) return 1 ;; esac
}
dev="${DEVELOPER_DIR:-$(xcode-select -p)}"
if ! classic "$dev"; then
	dev=""
	for x in $(ls -d /Applications/Xcode*.app | sort -r); do
		if classic "$x/Contents/Developer"; then dev="$x/Contents/Developer"; break; fi
	done
	[ -n "$dev" ] || { echo "::error::no Xcode here has ld_classic, which .NET 9's NativeAOT needs (run this on macos-15)" >&2; exit 1; }
fi
export DEVELOPER_DIR="$dev"
echo "the linker: ld_classic of $dev ($(xcodebuild -version | head -1))" >&2

status=0
dotnet publish "$proj" -c Release -r ios-arm64 --self-contained --nologo \
	-p:AppleMinOSVersion=16.0 -p:CompressSymbols=false "$@" > "$log" 2>&1 || status=$?
grep -E "error|warning NETSDK|Generating native code" "$log" | grep -v "Trim analysis" | head -60 >&2 || true
if [ "$status" -ne 0 ]; then
	tail -80 "$log" >&2
	exit "$status"
fi

lib=$(find "$(dirname "$proj")/bin/Release" -path '*ios-arm64/publish/*.dylib' | head -1)
[ -n "$lib" ] || { echo "::error::NativeAOT made no .dylib" >&2; exit 1; }
ls -l "$lib" >&2
otool -L "$lib" >&2
echo "$(cd "$(dirname "$lib")" && pwd)/$(basename "$lib")"
