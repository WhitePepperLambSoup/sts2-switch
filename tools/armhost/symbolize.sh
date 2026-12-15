#!/bin/bash
# addr2line for "sts2.elf+0x..." positions in /tmp/armhost.out
E=${ELF:-/src/sts2.elf}
sed -E 's/\r//' "${1:-/tmp/armhost.out}" | while IFS= read -r l; do
  o=$(echo "$l" | grep -oE 'sts2\.elf\+0x[0-9a-f]+' | sed 's/.*+//')
  if [ -n "$o" ]; then echo "$l  $(/opt/devkitpro/devkitA64/bin/aarch64-none-elf-addr2line -f -s -e "$E" "$o" | tr '\n' ' ')"; else echo "$l"; fi
done
