#!/bin/bash
# Prints every thread's position in a running armhost. Output lands in /tmp/armhost.out.
pkill -USR2 -f '^/usr/bin/qemu-aarch64 /tmp/armhost'; sleep 3; tail -${1:-80} /tmp/armhost.out
