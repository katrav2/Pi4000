#!/usr/bin/env bash
# Pi4000 v1.94: the update from the menu, on the PC: the real bm_update.c with a
# small card image. Everything goes right, then the power goes away before every
# single write to the card (or every EVERY-th), and the card must start each time.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); top=$(cd "$here/../../.." && pwd)
w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
A=$top/machine/arm
gcc -O1 -g -w -fsanitize=address,undefined -DBM_UPDATE_HOST_TEST -DBM_FAT_HOST_TEST -I"$A" -o "$w/upd" "$here/upd_host.c" \
    "$A/bm_update.c" "$A/bm_inflate.c" "$A/bm_fat.c" "$A/bm_fat_boot.c" "$A/bm_crypto.c"
python3 -I "$here/power.py" "$w" "$(tr -d ' \r\n' < "$top/VERSION")" "${EVERY:-7}"
