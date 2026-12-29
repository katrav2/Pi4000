#!/bin/sh
# aga-hdmi.audio (AHI driver) m68k cross compilerom u WSL-u.
# Library, ne program: bez startup koda, bez C libraryja; 68020 zbog CAS.
set -e
export PATH=/opt/amiga/bin:$PATH
cd "$(dirname "$0")"
m68k-amigaos-gcc -O2 -m68020 -fomit-frame-pointer -fno-toplevel-reorder -Wall -Wextra -Wno-unused-parameter \
    -nostartfiles -nostdlib -s -o aga-hdmi.audio aga-hdmi.c -lgcc
ls -l aga-hdmi.audio
