#!/usr/bin/env bash
# Pi4000 v1.94: the update from the menu, on the PC: the real bm_update.c with a
# small card image. Everything goes right, then the power goes away before every
# single write to the card (or every EVERY-th), and the card must start each time.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); top=$(cd "$here/../../.." && pwd)
w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
A=$top/machine/arm
# a beta (1.98-FDB, 1.82-beta2) is tested as the release it starts from: the cases need a number
ver=$(tr -d ' \r\n' < "$top/VERSION"); base=${ver%%-*}; upd=$A/bm_update.c
if [ "$base" != "$ver" ]; then
    upd=$w/bm_update.c; sed "s|^#include \"bm_version.h\"|#define BM_VERSION \"$base\"|" "$A/bm_update.c" > "$upd"
fi
gcc -O1 -g -w -fsanitize=address,undefined -DBM_UPDATE_HOST_TEST -DBM_FAT_HOST_TEST -I"$A" -o "$w/upd" "$here/upd_host.c" \
    "$upd" "$A/bm_inflate.c" "$A/bm_fat.c" "$A/bm_fat_boot.c" "$A/bm_crypto.c"
python3 -I "$here/power.py" "$w" "$base" "${EVERY:-7}"
