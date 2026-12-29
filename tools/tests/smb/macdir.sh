#!/usr/bin/env bash
# v1.98: a folder that holds only the Mac's own files (._x, .DS_Store) is empty for
# the Mac and has to go; another file with a dot in front is shown. Called by run.sh.
c() { timeout 60 smbclient //10.77.0.2/amiga -U user%amiga -m SMB2 -c "$1" 2>&1; }
cd "$1"; echo hello > h
c 'cd adf; mkdir Game; mkdir Game\Data; cd Game\Data; put h ._level1; put h .DS_Store; put h .keep' > /dev/null
L=$(c 'cd adf\Game\Data; ls')
echo "$L" | grep -q '\.keep' && ! echo "$L" | grep -q 'DS_Store\|\._level1' || { echo "mac folder: list FAIL"; exit 1; }
c 'cd adf; rmdir Game\Data' | grep -q NOT_EMPTY || { echo "mac folder: with another file FAIL"; exit 1; }
c 'cd adf\Game\Data; del .keep' > /dev/null
c 'cd adf; rmdir Game\Data; rmdir Game' | grep -i 'NT_STATUS' && { echo "mac folder: delete FAIL"; exit 1; }
c 'cd adf; ls' | grep -q 'Game' && { echo "mac folder: still there FAIL"; exit 1; }
echo "mac folder: ok"
