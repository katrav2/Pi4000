/* v1.95 (issue #62): the message on the screen when the SD card or core 2 is stuck */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../machine/arm/bm_trouble.h"
int main(void)
{
    struct bm_trouble t = { 0 }; char s[64]; const uint64_t hz = 1000; uint64_t n = 5; uint32_t beat = 0;
#define LOOK(ev, rc, gone) trouble_look(&t, n, hz, 1, ev, rc, gone, 4294967295u, 1, 0, beat, 9, s)
    for (int i = 0; i < 200; i++) { n += 250; assert(!LOOK(0, 0, 0)); }             /* core 2 not started yet */
    for (int i = 0; i < 200; i++) { n += 250; beat++; assert(!LOOK(0, 0, 0)); }     /* all is well */
    beat++; n += 250; assert(LOOK(1, -6, 0) && !strcmp(s, "SD card restarted w-6 4294967295")); assert(!LOOK(1, -6, 0));   /* told once */
    for (int i = 0; i < 9; i++) { beat++; n += 250; assert(LOOK(2, -109, 1)); } assert(!strcmp(s, "SD card: no answer w-109 4294967295") && strlen(s) <= 38);
    beat++; assert(!LOOK(2, -109, 0));                                              /* it is back */
    n += 7900; assert(!LOOK(2, 0, 0)); n += 200; assert(LOOK(2, 0, 0) && !strcmp(s, "Core 2 hangs, step 9 w4294967295"));
    beat++; assert(!LOOK(2, 0, 0));                                                 /* it goes on */
    assert(trouble_look(&t, n + 9000, hz, 0, 2, 0, 0, 4294967295u, 0, 0, beat, 10, s) && strlen(s) <= 38);
    assert(trouble_look(&t, n, hz, 0, 3, -109, 1, 4294967295u, 0, 0, beat, 10, s) && strlen(s) <= 38);
    /* v1.97: a card at work is not trouble, and it says so */
    assert(!trouble_look(&t, n, hz, 1, 3, -109, 0, 5, 1, 2, ++beat, 2, s));
    assert(trouble_look(&t, n, hz, 1, 3, -109, 0, 5, 1, 12, ++beat, 2, s) && !strcmp(s, "SD card is busy, please wait 12 s"));
    assert(trouble_look(&t, n, hz, 0, 3, -109, 0, 5, 1, 60, ++beat, 2, s) && strlen(s) <= 38);
    puts("trouble: ok"); return 0;
}
