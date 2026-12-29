/* The parts of bmhd.c that keep the list of keys, against a made-up kernel. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
typedef uint32_t ULONG; typedef int32_t LONG; typedef uint8_t UBYTE; typedef void *APTR; typedef LONG BPTR;
#include "bm_hd.h"
#include "part.h"
static uint8_t held[9000]; static int parts, full, asked, done;
static LONG fs_call_once(struct FS *fs, ULONG cmd, ULONG lba, ULONG count, ULONG arg,
                         const char *name, const void *in, ULONG inlen, void *out, ULONG outmax)
{
    if (cmd == BMHD_FS_KEEP) {
        if (lba == 1) { memset(held, 0, sizeof held); parts = 0; done = 0; }
        parts++;
        if (inlen != count * 4 || count > 64) { puts("bad part"); exit(1); }
        for (ULONG i = 0; i < count; i++) held[((const ULONG *)in)[i]]++;
        if (arg) { done++; full = 0; }
        return arg ? 5 : 0;
    }
    asked++;
    if (full) return -103;
    if (cmd == BMHD_FS_EXAMINE) ((struct bmhd_fsinfo *)out)->type = 2;
    return 7;
}
int main(void)
{
    static struct FS fs; static BPTR l[300]; static struct FH *h[300];
    int bad = 0; LONG e;
    fs.rootkey = 1;
    for (int n = 0; n <= 300; n++) {            /* n locks and n files: every size of the last part */
        full = 1; asked = 0;
        LONG r = fs_call(&fs, BMHD_FS_LOOKUP, 1, 0, 0, "x", 0, 0);
        int want = 1 + 2 * n, got = 0;
        for (int i = 0; i < 9000; i++) got += held[i];
        int ok = r == 7 && asked == 2 && done == 1 && got == want && held[1] == 1 && parts == (want + 63) / 64;
        for (int i = 0; i < n; i++) ok &= held[1000 + i] == 1 && held[2000 + i] == 1;
        if (!ok) { printf("n=%d: r %d asked %d parts %d keys %d of %d\n", n, (int)r, asked, parts, got, want); bad++; }
        if (n < 300) { l[n] = new_lock(&fs, 1000 + n); h[n] = open_fh(&fs, 2000 + n, &e); }
    }
    for (int i = 0; i < 300; i += 2) free_lock(&fs, BADDR(l[i]));
    full = 1; fs_call(&fs, BMHD_FS_LOOKUP, 1, 0, 0, "x", 0, 0);
    for (int i = 0; i < 300; i++) if (held[1000 + i] != (i & 1)) bad++;
    printf("68k side: %s\n", bad ? "FAILED" : "ok");
    return bad != 0;
}
