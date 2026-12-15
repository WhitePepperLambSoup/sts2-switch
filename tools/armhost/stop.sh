#!/bin/bash
pkill -f run.sh; pkill -9 -f '^/usr/bin/qemu-aarch64 /tmp/armhost'; sleep 1; true
