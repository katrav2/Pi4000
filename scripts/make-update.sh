#!/usr/bin/env bash
# Pi4000: the update package next to the full image.
#
#   scripts/make-update.sh [new image] [image of the release before]
#     -> work/out/Pi4000vX.XX-update.zip
#   scripts/make-update.sh --new-base [image]
#
# Default: the new image is work/out/Pi4000v<VERSION>.img, the one before is
# the newest other Pi4000v*.img(.xz) in work/out.
#
# One package for both ways (a ZIP since v1.94): F11 > System > Pi4000 update
# loads it from the release and installs it (machine/arm/bm_update.c), or it is
# unpacked on a PC and copied over the drives by hand. Attach it to the release
# under exactly this name.
#
# It holds the kernels, the initramfs and the device trees of Pi 500 and 5
# always, and every other file of the boot partition (firmware, device trees,
# overlays, cmdline.txt) that differs from the BASE: the version named in
# scripts/update-base/from.txt. So a card may skip versions, back to that one.
#
# If config.txt or floppy.txt differ from the base, the package is not made:
# those files hold the user's settings (the F11 menu writes the HDMI and TV
# ones), so the release needs the full image - the menu then says so, because
# the release has no such file. Afterwards that version is the new base:
# --new-base. UPDATE_ANYWAY=1 makes the package anyway - then the release text
# must say what to change by hand.
#
# When a version makes the settings in amiga/dat or amiga/config useless:
# SETTINGS_RESET=1 here, and this line in releases/vX.XX.md, in the text that is
# published: <!-- pi4000-update: settings=reset -->
# The menu then warns in red before it starts.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/work/out"
VERSION="$(tr -d ' \r\n' < "$ROOT/VERSION")"
NEWBASE=""; if [[ "${1:-}" == --new-base ]]; then NEWBASE=1; shift; fi
NEW="${1:-$OUT/Pi4000v${VERSION}.img}"
PKG="${NEW%.img}-update.zip"
BASE="$ROOT/scripts/update-base"
die() { echo "make-update: $*" >&2; exit 1; }
[[ -f "$NEW" ]] || die "$NEW missing (scripts/make-image.sh first)"
NEW="$(cd "$(dirname "$NEW")" && pwd)/$(basename "$NEW")"; PKG="${NEW%.img}-update.zip"      # zip runs in another folder
command -v mcopy >/dev/null || die "mcopy missing (mtools)"
command -v zip >/dev/null || die "zip missing (apt install zip)"

W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
boot() {   # image -> directory with its boot partition's files
    local img="$1" dir="$2"
    if [[ "$img" == *.xz ]]; then xz -dc "$img" > "$W/prev.img"; img="$W/prev.img"; fi
    mkdir -p "$dir"
    mcopy -s -n -i "$img@@$((1024 * 1024))" '::*' "$dir/"
}
sums() { (cd "$1" && find . -type f ! -path './pi4000/*' -printf '%P\0' | sort -z | xargs -0 sha256sum); }
boot "$NEW" "$W/new"
if [[ -n "$NEWBASE" ]]; then
    mkdir -p "$BASE"
    sums "$W/new" > "$BASE/files.txt"
    cp "$W/new/config.txt" "$W/new/floppy.txt" "$BASE/"
    v=$(basename "$NEW" | sed 's/Pi4000v\([0-9.]*\)\.img.*/\1/'); echo "$v" > "$BASE/from.txt"
    echo "make-update: v$v is the base now"; exit 0
fi
[[ -f "$BASE/from.txt" ]] || die "scripts/update-base missing (--new-base)"
FROM="$(tr -d ' \r\n' < "$BASE/from.txt")"

PREV="${2:-}"
if [[ -z "$PREV" ]]; then
    PREV=$(ls "$OUT"/Pi4000v*.img "$OUT"/Pi4000v*.img.xz 2>/dev/null | grep -v "Pi4000v${VERSION}\.img" \
           | sed 's/.*Pi4000v\([0-9.]*\)\.img.*/\1 &/' | sort -t. -k1,1n -k2,2n | tail -1 | cut -d' ' -f2- || true)
fi
[[ -n "$PREV" && -f "$PREV" ]] || die "no image of the release before in $OUT (give it as the second argument)"
PREV_V=$(basename "$PREV" | sed 's/Pi4000v\([0-9.]*\)\.img.*/\1/')

boot "$PREV" "$W/old"
rm -f "$W/prev.img"

# The [cm4] part may be new (v1.64): before it a Compute Module 4 had no USB at
# all, and nobody else needs it. The release text says what to add there.
# The Raspberry Pi 5's part (v1.92) neither: no card of an older version starts
# there, a Pi 5 needs the full image once.
# Comments do not count (v1.72).
nocm4() { tr -d '\r' < "$1" | sed '/^# Raspberry Pi 5 (v1.92/,/^\[all\]$/d; /^# Compute Module 4 (v1.64)/,/^otg_mode=1$/d; /^[[:space:]]*#/d' | cat -s; }
if ! cmp -s <(nocm4 "$W/new/config.txt") <(nocm4 "$BASE/config.txt") || ! cmp -s "$W/new/floppy.txt" "$BASE/floppy.txt"; then
    echo "make-update: config.txt or floppy.txt differs from v$FROM, the base:"
    diff -u "$BASE/config.txt" "$W/new/config.txt" | sed 's/^/    /' || true
    if [[ -z "${UPDATE_ANYWAY:-}" ]]; then
        echo "make-update: no update package - this release needs the full image (UPDATE_ANYWAY=1: make it anyway); then --new-base"
        rm -f "$PKG"; exit 0
    fi
    echo "make-update: UPDATE_ANYWAY - the release text must say what to change in config.txt"
fi

P="$W/pkg/PI4000-BOOT"; mkdir -p "$P"
always="kernel-pi3.img kernel-pi4.img kernel-pi500.img initramfs bcm2712-rpi-500.dtb bcm2712d0-rpi-5-b.dtb"
for f in $always; do [[ -f "$W/new/$f" ]] && cp "$W/new/$f" "$P/"; done
for f in kernel-pi3.img kernel-pi4.img kernel-pi500.img initramfs; do [[ -f "$P/$f" ]] || die "$f not in the image"; done
changed=""
while IFS= read -r -d '' f; do
    r="${f#$W/new/}"
    case "$r" in config.txt|floppy.txt|pi4000/*) continue ;; esac   # settings; first-start files
    case " $always " in *" $r "*) continue ;; esac
    if ! grep -qxF "$(sha256sum "$f" | cut -d' ' -f1)  $r" "$BASE/files.txt"; then
        mkdir -p "$P/$(dirname "$r")"; cp "$f" "$P/$r"; changed="$changed $r"
    fi
done < <(find "$W/new" -type f -print0)
# v1.52: the tools for the Amiga (amiga/hdd/tools on the drive PI4000, e.g.
# CPUSpeed, WaitNet) - the first start copied the old ones, so they come
# along in their own folder PI4000. Only the tools: the other starter files
# hold the user's settings.
# v1.57: ALL of them, every time, not only the new or changed ones. A card
# that skipped a version (v1.53 updated with the v1.55 package) never got
# WaitNet, which came with v1.54 (issue #21). The ones that changed since
# the previous version are still named in UPDATE.txt.
tools=""; newtools=""
T="$W/new/pi4000/daten/amiga/hdd/tools"
if [[ -d "$T" ]]; then
    while IFS= read -r -d '' f; do
        r="${f#$W/new/pi4000/daten/}"
        mkdir -p "$W/pkg/PI4000/$(dirname "$r")"; cp "$f" "$W/pkg/PI4000/$r"; tools="$tools $r"
        if ! cmp -s "$f" "$W/old/pi4000/daten/$r"; then newtools="$newtools $r"; fi
    done < <(find "$T" -type f -print0 | sort -z)
fi
{
cat <<TEXT
Pi4000 v${VERSION} - update package for a card with Pi4000 v${FROM} or later
=====================================================================

From v1.94 on this is easier in the menu: F11 > System > Pi4000 update.
By hand:

Your Amiga files and settings stay as they are.

1. Switch the Pi off and put the SD card into the PC.
2. Open the drive PI4000-BOOT (the small one, about 256 MB -
   not the drive PI4000 with your Amiga files).
3. Copy everything from the folder PI4000-BOOT of this package onto that
   drive and let it replace the files that are there.
TEXT
step=4
if [[ -n "$tools" ]]; then
cat <<TEXT
4. The Amiga tools: copy the folder "amiga" from the folder PI4000 of this
   package onto the drive PI4000 (the big one with your Amiga files) and let
   it replace the files there. Only the tools in amiga/hdd/tools are in it -
   all of them, so a card that skipped a version gets every tool too.
TEXT
if [[ -n "$newtools" ]]; then
echo "   New or changed since v${PREV_V}:"
for t in $newtools; do echo "     $t"; done
else
echo "   None of them changed since v${PREV_V}."
fi
step=5
fi
cat <<TEXT
${step}. Card back into the Pi, power on. The F11 menu shows v${VERSION}.

Coming from a version older than v${FROM}? See the text of the release, or
write the full image Pi4000v${VERSION}.img.xz.
Other new starter files for the drive PI4000 come only with the full image.
TEXT
} | sed 's/$/\r/' > "$W/pkg/UPDATE.txt"

{   # for bm_update.c
    echo "version=$VERSION"; echo "from=$FROM"
    [[ -z "${SETTINGS_RESET:-}" ]] || echo "settings=reset"
} | sed 's/$/\r/' > "$W/pkg/update.ini"

rm -f "$PKG"
(cd "$W/pkg" && zip -q -9 -X -r "$PKG" update.ini UPDATE.txt PI4000-BOOT $([[ -d PI4000 ]] && echo PI4000))
echo "Update package: $PKG ($(du -k "$PKG" | cut -f1) KB) for v$FROM and later -> v$VERSION"
if [[ -n "${SETTINGS_RESET:-}" ]] && ! grep -q '<!-- pi4000-update: settings=reset -->' "$ROOT/releases/v$VERSION.md" 2>/dev/null; then
    echo "make-update: SETTINGS_RESET, but releases/v$VERSION.md does not have the line for the menu's warning" >&2; exit 1
fi
echo "  always:  $always"
echo "  changed:${changed:- none}"
echo "  tools:   $(echo $tools | wc -w) file(s), all of amiga/hdd/tools"
echo "  new:    ${newtools:- none}"
