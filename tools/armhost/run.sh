#!/bin/bash
# Runs the real sts2.elf, libgodot_android.so and libsts2.so on this PC, without a
# GPU. See armhost.c for what that covers and what it does not.
#
#   docker exec sts2-build bash "/src/tools/armhost/run.sh" [seconds] [armhost options --] [engine arguments]
#
# Needs the devkitA64 container and ARM64 emulation (Docker Desktop has it).
# Everything the game writes goes to /tmp/armsd, never to dist/ or the SD card.
#
#   KEEP=1     keep the save folder of the previous run
#   SAVE=dir   start from a copy of this save folder (default: none)
#   ELF=file   another sts2.elf
#   SO=file    another libsts2.so
#   CONFIG=..  extra config.txt lines
#   GPU=1      with the real Vulkan driver on a stand-in GPU (see armhost.c), not --headless
#   AUTOSLAY=1 the game plays a whole run by itself once the main menu is up
set -u
SECS=${1:-300}; shift
OPTS=(); while [ $# -gt 0 ] && [ "$1" != "--" ]; do OPTS+=("$1"); shift; done
[ $# -gt 0 ] && shift

REPO=${REPO:-/src}; DIST=$REPO/dist/sts2_nx; ELF=${ELF:-$REPO/sts2.elf}
GCC=/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc
SD=${SD:-/tmp/armsd}; APP=$SD/switch/sts2_nx

$GCC -O2 -g -Wall -Wno-unused-function -ffreestanding -fno-stack-protector -fno-builtin -fno-tree-loop-distribute-patterns \
  -I/opt/devkitpro/libnx/include -fno-pic -no-pie -nostdlib -nostartfiles -static -Wl,-Ttext=0x10000000 -Wl,-e,_start -Wl,--build-id=none \
  "$REPO/tools/armhost/armhost.c" -o /tmp/armhost || exit 1
chmod +x /tmp/armhost

mkdir -p "$APP"
if [ -z "${KEEP:-}" ]; then
  rm -rf "$APP/save"; mkdir -p "$APP/save"
  [ -n "${SAVE:-}" ] && cp -r "$SAVE/." "$APP/save/"
fi
# Big read-only files are linked, small ones copied so the game may rewrite them.
for f in "$DIST"/*; do
  b=$(basename "$f")
  case "$b" in
    save) ;;
    *.so|*.pck|*.glyphs|assets) ln -sfn "$f" "$APP/$b" ;;
    *.nro) ;;
    *) cp "$f" "$APP/$b" ;;
  esac
done
# No screen, so no texture conversion before the engine starts.
printf '\nastc_bake 0\n%b' "${CONFIG:-}" >> "$APP/config.txt"
[ -n "${SO:-}" ] && ln -sfn "$SO" "$APP/libsts2.so"

# NGame.GameStartup waits for the main menu and then continues in state 4. State
# 3 is the same wait on the path that a development build takes for --autoslay: a
# release build cannot enter it, but still contains it. To find the instruction
# in another build: the "mov w14, #4" after the last call of NGame.LaunchMainMenu
# in NGame__GameStartup_d__121__MoveNext; so_addrs.sh prints it.
[ -n "${AUTOSLAY:-}" ] && OPTS+=(--poke "${AUTOSLAY_POKE:-0x4f3f098=0x5280008e:0x5280006e}")

HEADLESS=--headless
[ -n "${GPU:-}" ] && { OPTS+=(--gpu); HEADLESS=; }

ulimit -c 0
timeout -s USR2 -k 20 "$SECS" /tmp/armhost --root "$SD" "${OPTS[@]}" "$ELF" $HEADLESS "$@" > ${OUT:-/tmp/armhost.out} 2>&1
echo "armhost exit $? (124/137 = stopped at the time limit)"
