#!/bin/sh
# Pi4000: the DrawBridge driver (machine/arm/bm_db.c) on the PC, with a real DrawBridge on a serial port.
#   tools/tests/drawbridge/run.sh read [file.adf [first [last]]]   read tracks, write an ADF of the good sectors
#   tools/tests/drawbridge/run.sh watch [seconds]                  say when a disk goes in or out
# DEV=/dev/ttyUSB1 for another port; the user must be in the group dialout.
set -e
here=$(cd "$(dirname "$0")" && pwd); A=$here/../../../machine; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
gcc -std=gnu11 -O2 -Wall -I"$A/arm" -o "$T/host" "$here/host.c"
"$T/host" "$@"
