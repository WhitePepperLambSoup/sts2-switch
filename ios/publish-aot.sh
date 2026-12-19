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

# .NET 9 links with -ld_classic when Xcode is 15 or later; newer Xcodes may not have it.
extra=""
if xcrun ld -ld_classic -v > /dev/null 2>&1; then
	echo "the linker: ld_classic" >&2
else
	echo "the linker: the new one (no ld_classic in this Xcode)" >&2
	extra="-p:UseLdClassicXCodeLinker=false"
fi

status=0
# shellcheck disable=SC2086 # $extra is one word or none
dotnet publish "$proj" -c Release -r ios-arm64 --self-contained --nologo \
	-p:AppleMinOSVersion=16.0 -p:CompressSymbols=false $extra "$@" > "$log" 2>&1 || status=$?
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
