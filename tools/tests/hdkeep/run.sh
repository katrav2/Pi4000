#!/usr/bin/env bash
# v1.98 (issue #65): folder drives with more files than the kernel has keys for.
#  1. the kernel's side (bm_hd.c): 3,400 games in 27 folders, 13,600 entries, browsed whole
#  2. the Amiga's side (bmhd.c), as 68k code: which keys it says it still holds
# Needs: parted, exfatprogs, gcc; for 2 also m68k-linux-gnu-gcc and qemu-m68k.
set -euo pipefail
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
python3 - "$T" <<'P'
import sys
o = [f"D\t0\t{chr(65+i)}" for i in range(26)]
for i in range(3400):
    d = f"{chr(65+i%26)}/Game{i:04d}"
    o += [f"D\t0\t{d}", f"D\t0\t{d}/data", f"F\t20\t{d}/Game{i:04d}.slave", f"F\t10\t{d}/data/disk.1"]
open(sys.argv[1] + "/man.txt", "w").write("\n".join(o) + "\n")
P
printf 'filesystem2=rw,DH0:Games:amiga/hdd/Games,0\nfilesystem2=rw,DH1:RTG:amiga/hdd/RTG,-1\n' > "$T/u.uae"
mkdir "$T/w"
HD_MB=2000 HD_WRITE=1 HDT=$T/w bash run_hd_test.sh "$T/man.txt" "$T/u.uae" > "$T/out"
grep -v '^\[BM-HD\]' "$T/out" | tail -12
! grep -q -e '-> -103$' -e 'keep failed' -e '^parent of' -e '^lookup' "$T/out"
grep -q '6826 dirs, 6800 files, 102000 bytes' "$T/out"
grep -q ': clean' "$T/out"
if command -v m68k-linux-gnu-gcc > /dev/null && command -v qemu-m68k > /dev/null; then
    B=../bmhd/bmhd.c
    { sed -n '/^struct FH {/p' $B
      echo '#include "stub.h"'
      for f in fs_keep fs_call_in fs_call new_lock free_lock lock_key open_fh; do sed -n "/^static .*\b$f(struct FS/,/^}/p" $B; done
    } > "$T/part.h"
    m68k-linux-gnu-gcc -m68020 -Os -w -static -I hdkeep -I "$T" -I ../../machine/arm -o "$T/k" hdkeep/keep68k.c
    qemu-m68k "$T/k"
fi
echo PASS
