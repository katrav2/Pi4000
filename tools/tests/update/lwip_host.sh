#!/usr/bin/env bash
# lwip_host.sh ROOTS.bin URL [cut after so many bytes]: see lwip_host.c
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); A=$(cd "$here/../../../machine/arm" && pwd); w=$(mktemp -d); trap 'rm -rf "$w"' EXIT
mkdir -p "$w/arch"; cp "$A/ext/lwip/port/lwipopts.h" "$w/base.h"; sed 's/BYTE_ORDER BIG_ENDIAN/BYTE_ORDER LITTLE_ENDIAN/' "$A/ext/lwip/port/arch/cc.h" > "$w/arch/cc.h"; cp "$A"/ext/lwip/port/arch/* "$w/arch/" -n 2>/dev/null || true
cat > "$w/lwipopts.h" <<H
#include "base.h"
#undef LWIP_SINGLE_NETIF
#define LWIP_SINGLE_NETIF 0
#define LWIP_HAVE_LOOPIF 1
#define LWIP_NETIF_LOOPBACK 1
#define LWIP_LOOPBACK_MAX_PBUFS 0
H
echo ".section .rodata; .global bm_roots; bm_roots: .incbin \"$1\"; .section .note.GNU-stack" > "$w/r.s"
M=$A/ext/mbedtls; F="-O1 -g -w -I$w -I$A -I$A/ext/lwip/src/include -I$M -I$M/include -DMBEDTLS_CONFIG_FILE=<pi4000_mbedtls_config.h> -fsanitize=address,undefined"
sed 's/dns_gethostbyname(host/test_dns(host/; s/^#ifndef BM_HTTPS_HOST_TEST$/#if 1/; s/^#ifdef BM_HTTPS_HOST_TEST$/#if 1/' "$A/bm_https.c" > "$w/h.c"; sed -i '1i #include "lwip/dns.h"\nerr_t test_dns(const char *, ip_addr_t *, dns_found_callback, void *);' "$w/h.c"
gcc $F -o "$w/t" "$here/lwip_host.c" "$w/h.c" "$w/r.s" "$M"/library/*.c "$A"/ext/lwip/src/core/*.c "$A"/ext/lwip/src/core/ipv4/*.c "$A"/ext/lwip/src/netif/ethernet.c
"$w/t" "$2" ${3:-}
