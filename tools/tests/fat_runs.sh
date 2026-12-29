#!/usr/bin/env bash
# tools/tests/fat_runs.c on FAT32 cards with small and larger clusters; fsck afterwards
set -euo pipefail
cd "$(dirname "$0")/../.."; w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
gcc -O1 -g -w -fsanitize=address,undefined -DBM_FAT_HOST_TEST -Imachine/arm -o "$w/t" tools/tests/fat_runs.c machine/arm/bm_fat.c
for spc in 1 4 8; do for seed in $(seq ${SEEDS:-4}); do
    rm -f "$w/i"; truncate -s 101M "$w/i"
    printf '\x00\x00\x00\x00\x0c\x00\x00\x00\x00\x08\x00\x00\x00\x20\x03\x00' | dd of="$w/i" bs=1 seek=446 conv=notrunc status=none
    printf '\x55\xaa' | dd of="$w/i" bs=1 seek=510 conv=notrunc status=none
    mkfs.fat -F 32 -s $spc --offset 2048 "$w/i" 102400 > /dev/null 2>&1
    "$w/t" "$w/i" $seed
    dd if="$w/i" of="$w/p" bs=1M skip=1 count=100 status=none
    # allowed: the count of free clusters is not known. Anything else is a fault
    if { fsck.fat -n "$w/p" 2> /dev/null || true; } | grep -E "[Rr]eclaim|differ|share|chain|Unused|[Oo]rphan|truncat|Wrong"; then exit 1; fi
done; done
echo PASS
