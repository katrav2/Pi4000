#!/bin/sh
# Pi4000 v1.72: the USB driver of the Pi 4 on the PC, with made-up controllers. -v: what each of them hears.
set -e
here=$(cd "$(dirname "$0")" && pwd); A=$here/../../../machine; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
# its clock, doorbells and registers become the test's
python3 - "$A/arm/bm_xhci.c" "$T/bm_xhci_host.c" <<'PY'
import re,sys
s=open(sys.argv[1],encoding='utf-8').read()
s=re.sub(r'static uint64_t now\(void\) \{.*\}','static uint64_t now(void) { return ticks++; }',s,count=1)
s=re.sub(r'static uint64_t hz\(void\) \{.*\}','static uint64_t hz(void) { return 1000000; }',s,count=1)
s=re.sub(r'static inline uint32_t rd\(uintptr_t a\) \{.*\}','static inline uint32_t rd(uintptr_t a) { (void)a; return 0; }',s,count=1)
s=re.sub(r'static inline void wr\(uintptr_t a, uint32_t v\) \{.*\}','static inline void wr(uintptr_t a, uint32_t v) { (void)a; (void)v; }',s,count=1)
s=re.sub(r'static void ring_db\(uint32_t slot, uint32_t target\) \{.*\}','static void ring_db(uint32_t slot, uint32_t target) { ring_bell(slot, target); }',s,count=1)
s=s.replace('__asm__ volatile','ASMSTUB').replace('__asm__','ASMSTUB')
open(sys.argv[2],'w',encoding='utf-8').write(s)
PY
sed 's/__asm__ volatile/ASMSTUB/g' "$A/arm/pi500_xhci.h" > "$T/pi500_xhci.h"
# the Pi 4's driver, then the same with the Pi 500's two controllers (v1.96)
for V in "" "-DAGA_PI5=1 -DPI500_XHCI_BOARD=1 -DDMA_BUS=0"; do
gcc -std=gnu11 -O1 -g -w -fsanitize=address,undefined -fno-sanitize=alignment $V -DBM_USB_PAD -DBM_XHCI_HOST_TEST '-DASMSTUB(...)=((void)0)' -include stdarg.h \
    -I"$T" -I"$A/arm" -I"$here/../stub" -I"$A/Emu68/include" -I"$A/Emu68/src/frf_usb/native" -I"$A/Emu68/src/frf_usb" \
    -o "$T/t" "$here/xhci_test.c" "$A/Emu68/src/frf_usb/tinyusb/frf_r19_hid_descriptor.c" "$A/Emu68/src/frf_usb/native/frf_native_keyboard.c" "$A/arm/bm_msc.c" "$A/arm/bm_gw.c" "$A/arm/bm_db.c" -ffunction-sections -Wl,--gc-sections
"$T/t" "$@"
done
