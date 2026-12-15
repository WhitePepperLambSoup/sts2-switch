#!/bin/bash
# The addresses in a freshly built libsts2.so that other files have written down:
# RaiseFailFastException (kRaiseFailFastVaddrs in source/main.c) and the
# instruction AUTOSLAY changes (run.sh). Needs dist/libsts2.so.dbg of that build.
REPO=${REPO:-/src}; D=$REPO/dist/libsts2.so.dbg; B=/opt/devkitpro/devkitA64/bin/aarch64-none-elf
$B-nm -S "$D" | grep -E ' [tT] (RaiseFailFastException|sts2_MegaCrit_Sts2_Core_Nodes_NGame__(LaunchMainMenu|GameStartup_d__[0-9]+__MoveNext))$' > /tmp/addrs
grep RaiseFailFast /tmp/addrs
read -r A S _ < <(grep GameStartup_d /tmp/addrs)
T=$(awk '/LaunchMainMenu/ {print $1}' /tmp/addrs | sed 's/^0*//')
$B-objdump -d --start-address=0x$A --stop-address=$((0x$A + 0x$S)) "$REPO/dist/sts2_nx/libsts2.so" > /tmp/startup.s
L=$(grep -nE "bl\s+$T" /tmp/startup.s | tail -1 | cut -d: -f1)
echo "AUTOSLAY: the first of these, after the last call of LaunchMainMenu"
tail -n +"${L:?no call found}" /tmp/startup.s | grep -m3 -E 'mov\s+w[0-9]+, #0x4\s'