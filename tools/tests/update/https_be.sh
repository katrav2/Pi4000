#!/usr/bin/env bash
# Pi4000: the kernel's own TLS objects against a server, in big-endian.
#   https_be.sh HOST:PORT ROOTS.bin URL [PROXY]    (after PI=4 scripts/build-kernel.sh; needs qemu-aarch64_be)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); top=$(cd "$here/../../.." && pwd); w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
o=$(find "$top/work/build/cmake-build-pi4" -path '*ext/mbedtls/library/aes.c*' -name '*.obj' | head -1); o=$(dirname "$o")
fl=$(grep -h "^C_FLAGS" "$top/work/build/cmake-build-pi4/CMakeFiles/Emu68.elf.dir/flags.make" | cut -d= -f2-)
M=$top/machine/arm/ext/mbedtls
echo ".section .rodata; .global bm_roots; .balign 8; bm_roots: .incbin \"$2\"" > "$w/r.s"
aarch64-linux-gnu-gcc $fl -w -DBM_HTTPS_HOST_TEST ${4:+-DPROXY} -DMBEDTLS_CONFIG_FILE='<pi4000_mbedtls_config.h>' -I"$top/machine/arm" -I"$M" -I"$M/include" \
    -nostdlib -static -mbig-endian -Wl,-EB -Wl,--gc-sections -o "$w/t" "$here/https_be.c" "$top/machine/arm/bm_https.c" "$w/r.s" "$o"/*.obj
qemu-aarch64_be "$w/t" "$1" "$3" "$(date +%s)"
