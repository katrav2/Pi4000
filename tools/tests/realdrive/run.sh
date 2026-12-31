#!/bin/sh
# Pi4000: the real floppy drive's drivers (bm_gw.c, bm_db.c) on the PC, with a real adapter on a serial port.
#   tools/tests/realdrive/run.sh read  [file.adf [first [last]]]   read tracks, write an ADF of the good sectors
#   tools/tests/realdrive/run.sh dump  [file.raw [first [last]]]   read tracks, write each turn's bits
#   tools/tests/realdrive/run.sh watch [seconds]                   say when a disk goes in or out
#   WRITE=1 tools/tests/realdrive/run.sh write file.adf [first [last]]   DrawBridge: write the ADF's tracks, read
#                                                   each back and compare - THE DISK IN THE DRIVE IS OVERWRITTEN
#   tools/tests/realdrive/compare.py a.raw b.raw                   two dumps of the same disk side by side
# DEV=/dev/ttyACM0 for a Greaseweazle, DEV=/dev/ttyUSB0 (the default) for a DrawBridge;
# the user must be in the group dialout.
set -e
here=$(cd "$(dirname "$0")" && pwd); A=$here/../../../machine; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
gcc -std=gnu11 -O2 -Wall -I"$A/arm" -o "$T/host" "$here/host.c"
"$T/host" "$@"
