#!/usr/bin/env bash
# Pi4000 v1.94: the update and the way back in the real kernel under QEMU, with
# a real package: qemu.sh PACKAGE.zip VERSION [folder for the log]. The boot
# partition is compared with the package afterwards. About 5 minutes.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); ROOT=$(cd "$here/../../.." && pwd); O=${3:-/tmp/pi4000-qtest}; mkdir -p "$O"
B=$ROOT/work/build; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
PI=500 bash "$ROOT/scripts/build-kernel.sh" > "$T/log" 2>&1 || { tail -20 "$T/log"; exit 1; }
EXFAT_MB=512 bash "$ROOT/scripts/build-pi500-amiga.sh" > "$T/log" 2>&1 || { tail -20 "$T/log"; exit 1; }
PI=500-qemu bash "$ROOT/scripts/build-kernel.sh" > "$T/log" 2>&1 || { tail -20 "$T/log"; exit 1; }
mv "$ROOT/work/out/Pi500-amiga-test.img" "$T/card.img"; truncate -s 1G "$T/card.img"; P="$T/card.img@@1M"
python3 - "$1" "$2" > "$T/list.json" <<'PY'
import hashlib, json, sys
d = open(sys.argv[1], 'rb').read()
print(json.dumps([{'tag_name': 'v' + sys.argv[2], 'draft': False, 'prerelease': False, 'body': "## What's new\n\n**Test**\n- a point\n",
  'assets': [{'name': 'Pi4000v%s-update.zip' % sys.argv[2], 'size': len(d), 'digest': 'sha256:' + hashlib.sha256(d).hexdigest(), 'browser_download_url': 'https://github.com/x'}]}]))
PY
mmd -i "$P" ::qtest; mcopy -i "$P" "$T/list.json" ::qtest/; mcopy -i "$P" "$1" ::qtest/update.zip
mcopy -i "$P" ::kernel-pi500.img "$T/before.img"
cp "$ROOT/work/firmware/bcm2711-rpi-4-b.dtb" "$T/board.dtb"; N=/chosen/framebuffer@3a000000
fdtput -c "$T/board.dtb" $N; fdtput -t s "$T/board.dtb" $N format r5g6b5; fdtput -t x "$T/board.dtb" $N reg 0 3a000000 3f4800
fdtput -t x "$T/board.dtb" $N width 780; fdtput -t x "$T/board.dtb" $N height 438; fdtput -t x "$T/board.dtb" $N stride f00
sed "s/time.sleep(60)\$/time.sleep(${WAIT:-240})/" "$ROOT/tools/pi500_qemu.py" > "$ROOT/tools/pi500_qemu_t.py"
python3 "$ROOT/tools/pi500_qemu_t.py" "$B/Emu68-pi500-qemu.img" "$B/cmake-build-pi500-qemu/Emu68.elf" "$B/initramfs" "$T/board.dtb" "$T/card.img" "$O" || true
rm -f "$ROOT/tools/pi500_qemu_t.py"
mkdir "$T/b"; mcopy -s -n -i "$P" '::*' "$T/b/"
cat "$T"/b/qtest/*.txt || true
grep -q "QTEST PASSED" "$T"/b/qtest/*.txt || { echo "FAIL"; exit 1; }
unzip -q "$1" -d "$T/pkg"
cmp "$T/before.img" "$T/b/kernel-pi500.img" && echo "ok     the kernel from before is back"
n=0; while IFS= read -r -d '' f; do
    r=${f#"$T/pkg/PI4000-BOOT/"}; [[ -f "$T/b/previous/$r" ]] || continue; cmp "$f" "$T/b/previous/$r"; n=$((n + 1))
done < <(find "$T/pkg/PI4000-BOOT" -type f -print0)
echo "ok     $n files of the package lie in previous, unchanged"; [[ $n -gt 0 ]]
dd if="$T/card.img" of="$T/p1" bs=1M skip=1 count=256 status=none; fsck.fat -n "$T/p1" | tail -2
echo "PASS update in QEMU"
