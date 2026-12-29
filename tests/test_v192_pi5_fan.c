/* Pi4000 v1.92: the fan of the Raspberry Pi 5, the real machine/arm/pi500_fan.h:
 * on at 60 degrees, off below 50, on when the chip gives no temperature. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#define PI500_XHCI_BOARD 1
#include "../machine/arm/pi500_fan.h"
static uint32_t raw(int c) { return 1u << 10 | 1u << 16 | (uint32_t)((450000 - c * 1000) / 550); }
int main(void)
{
    fan_service();
    for (int c = 0; c < 110; c++) { int t = fan_temp(raw(c)); assert(t >= c * 1000 && t < c * 1000 + 550); }
    assert(fan_temp(0x2c0) == -1 && fan_want(0, -1) == 1);
    int on = 0;
    for (int c = 30; c < 90; c++) { on = fan_want(on, c * 1000); assert(on == (c >= 60)); }
    for (int c = 90; c > 30; c--) { on = fan_want(on, c * 1000); assert(on == (c >= 50)); }
    puts("ok"); return 0;
}
