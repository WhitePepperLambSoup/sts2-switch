#!/bin/bash
# Compiles every canvas shader of the game with the console's own driver and
# leaves Godot's and Mesa's caches in <sd>/switch/sts2_nx/save.
#
#   python tools/armhost/warm_list.py dist/sts2_nx/sts2.pck tools/armhost/warm.json
#   docker exec sts2-build bash /src/tools/armhost/warm.sh
#
# KEEP=1 adds to the caches that are already there. Takes a while: the compiler
# runs emulated. See docs/V0115_NOTES.md for what to do with the result.
set -u
REPO=${REPO:-/src}
export SD=${SD:-/tmp/armwarm} OUT=${OUT:-/tmp/armwarm.out} GPU=1
SAVE_DIR=$SD/switch/sts2_nx/save
mkdir -p "$SAVE_DIR"
[ -z "${KEEP:-}" ] && rm -rf "${SAVE_DIR:?}"/*
cp "$REPO/tools/armhost/warm.gd" "$REPO/tools/armhost/warm.json" "$SAVE_DIR/"
KEEP=1 bash "$REPO/tools/armhost/run.sh" "${1:-5400}" -- --script /switch/sts2_nx/save/warm.gd
grep -E 'WARM|SCRIPT ERROR|SHADER ERROR' "$SD/switch/sts2_nx/sts2_debug.log" | tail -${TAIL:-5}
du -sh "$SAVE_DIR/shader_cache" "$SAVE_DIR/cache"