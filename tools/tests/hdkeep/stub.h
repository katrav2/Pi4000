#define MEMF_PUBLIC 1
#define MEMF_CLEAR 0x10000
#define AllocMem(n, f) calloc(1, n)
#define FreeMem(p, n) free(p)
#define ERR_NOMEM 103
#define ERR_NOT_FOUND 205
#define ERR_WRONG_TYPE 212
#define BADDR(b) ((void *)((ULONG)(b) << 2))
#define MKBADDR(p) ((BPTR)((ULONG)(p) >> 2))
struct FileLock { BPTR fl_Link; LONG fl_Key, fl_Access; APTR fl_Task; BPTR fl_Volume; };
struct FS { APTR port, vol, newvol; ULONG rootkey; struct FileLock *locks; struct FH *files; struct bmhd_fsinfo fi; };
static LONG fs_call_once(struct FS *fs, ULONG cmd, ULONG lba, ULONG count, ULONG arg,
                         const char *name, const void *in, ULONG inlen, void *out, ULONG outmax);
