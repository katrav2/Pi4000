/* aga-hdmi.audio - AHI driver za AGA-STORM kernel (1.114).
 *
 * Ono što AHI programi sviraju - music playeri, trackeri, zvukovi desktopa -
 * mixa sam AHI, ravno na HDMI: ne kroz Paulina četiri 8-bitna
 * kanala i Amigin vlastiti audio izlaz, nego u ring u fast RAMu
 * koji kernel čita i svira s ostatkom HDMI zvuka
 * (arm/aga_hdmi.c, "AHI"). Modovi u DEVS:AudioModes/AGA-HDMI (mkmode.py):
 * "16 bit stereo++", mixan u 16 bita, i "HiFi 24 bit stereo++", mixan u
 * 32 a sviran u 24 - u 16 na ekranu koji ne prima više - i od 6.2
 * svaki i s low latency, za igre (RGB2RTG driver 6.4): ring tada
 * drži oko jedan buffer i 12 ms umjesto tri i 42, a kernel
 * ga pokreće na 10 ms umjesto 40 - sound efekti čuju se nekih 60 ms ranije.
 * Prilagođava se: vučenje prozora drži 68k do nekih 200 ms, pa kad
 * slave nađe ring prazan drži normalnu marginu 10 sekundi,
 * pa se spusti natrag. Na 44.1, 48, 88.2, 96, 176.4 ili 192 kHz, onima koje
 * ekran prima (kernel čita njegov EDID i kaže koje u svom counteru): HDMI
 * tada radi na frekvenciji programa, pa muzika napravljena na 44.1 kHz svira
 * kako je napravljena. Kernel od prije toga (nema frekvencija u counteru)
 * dobiva 48 kHz u 16 bita.
 *
 * Model je AHI-jev vlastiti za driver bez hardverskog mixanja (njegov SDK
 * Void i Device driveri, ahi_sub.guide): AllocAudio kaže MIXING, TIMING,
 * KNOWSTEREO, KNOWHIFI; Start(PLAY) napravi ring, kaže kernelu gdje
 * je i pokrene slave proces, koji zove player i mixer
 * i kopira svaki buffer u ring. Tempo drži kernel: ring
 * drži najviše nekoliko buffera, a slave čeka (timer.device) dok
 * kernel - 48.000 frameova u sekundi, HDMI-jev vlastiti clock - nije ih
 * pročitao. Kernel koji prestane čitati (HDMI zvuk isključen, link koji je
 * otišao) pušta se nakon 200 ms: slave tada sam drži tempo, pa program
 * koji čeka da mu zvuk zasvira nikad ne visi. Svaki mix ide kroz AHI
 * PreTimer i PostTimer (6.2, AHI-jeva overload zaštita): mix koji AHI
 * preskoči je buffer tišine u ringu, pa se tempo drži.
 *
 * Ring: header - magic "AHI1", frameovi (potencija dvojke), frameovi
 * zapisani i frameovi pročitani od početka, svaki broji dalje preko
 * ringova kraja, rate, flags (bit 0: 32-bitni frameovi, bit 1: low latency) -
 * pa frameovi, lijevo
 * i desno signed 16 bita, ili 32 za HiFi, big-endian kako ih kernel čita.
 * Zapisani count objavljuje se s
 * CAS, koji Emu68 JIT zatvara barijerom, nakon sampleova. Kernel
 * dobiva adresu headera četiri bita odjednom ($58A0 + E4, najviši
 * prvi), pa $5895; $5894 ga završava - riječi s bitovima 1 i 15 čistim, koje
 * stariji kernel uzima kao ništa. Kernel kaže da ih razumije u
 * svom dijagnostičkom counteru 511 (bit 0), da je uzeo ring (bit 1), prima li
 * ekran 24 bita (bit 3) i koje frekvencije (bitovi 4-9).
 *
 * Gornja riječ audio mode IDa, $0A6A, moja je po izboru: AHI IDove
 * dijeli njegov autor, a ovaj nije registriran. Do 1.120
 * bio je $0E68 - onaj koji koristi i rondovalov videocore.audio (Emu68
 * driver stack) također: AHI razlikuje modove samo po IDu, pa je unit na
 * $0E680002 mogao otvoriti bilo koji driver (AmigaAMP je čekao minutama, pa
 * nije svirao ništa).
 *
 * Build: tools/ahi/build.sh. SPDX-License-Identifier: GPL-2.0-only
 */
#include <exec/types.h>
#include <exec/resident.h>
#include <exec/libraries.h>
#include <exec/memory.h>
#include <exec/execbase.h>
#include <exec/tasks.h>
#include <dos/dos.h>
#include <dos/dostags.h>
#include <devices/timer.h>
#include <devices/ahi.h>
#include <libraries/ahi_sub.h>
#include <utility/hooks.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/utility.h>
#include <proto/timer.h>

/* Verzija 6: AHI ne otvara driver ispod 2, a od 6 driverov Disable
   i Enable ne moraju čuvati svaki registar - C kod ne čuva. ahi.device 6
   je AHI kakav svi imaju (CaffeineOS 6.7). */
#define LIBVER    6
#define LIBREV    3
#define LIBNAME   "aga-hdmi.audio"
#define IDSTRING  "aga-hdmi.audio 6.3 (14.11.2026)\r\n"

/* Pokrenut kao program ne radi ništa: prvi bajtovi libraryja ne smiju
   biti vrijedni pokretanja. Prvi u fileu (buildano s -fno-toplevel-reorder). */
LONG LibStart(void) { return -1; }

/* Što je slave koji svira izmjerio, zadnju cijelu sekundu (6.2, RGB2RTG
   driver 6.2-6.4): library base to nosi za onoga koji pogleda - nađi
   library po imenu i čitaj ovo. */
struct HdmiStats {
    ULONG magic;                          /* 'STA1' kad je izmjerena jedna sekunda */
    ULONG seconds;                        /* izmjerene sekunde, broje dalje */
    ULONG busy_pm;                        /* promila toga u AHI playeru i mixeru, i mojoj kopiji */
    ULONG mixes;                          /* bufferi mixani u njoj */
    ULONG frames;                         /* frameovi mixani u njoj */
    ULONG buffsamples;                    /* AHI buffer, frameovi */
    ULONG rate;                           /* frekvencija mixanja */
    ULONG flags;                          /* bit 0 svira, bit 1 HiFi (32-bit mix), bit 2 na vlastitom
                                             tempu (kernel pustio), bit 3 low latency, bit 4 na sigurnoj margini */
    LONG  pri;                            /* prioritet slavea */
    ULONG skips;                          /* mixevi koje je AHI preskočio (PreTimer: CPU preopterećen), od početka sviranja */
    ULONG safes;                          /* low latency: koliko puta je našao ring prazan i držao sigurnu marginu */
};

struct HdmiBase {
    struct Library lib;
    BPTR seglist;
    struct HdmiStats st;
};

struct ExecBase *SysBase;
struct DosLibrary *DOSBase;
struct Library *UtilityBase;
struct Device *TimerBase;                 /* slaveov timer.device, za ReadEClock */
static struct HdmiBase *hbase;            /* dom statistike */

static const char libname[] = LIBNAME;
static const char idstring[] = IDSTRING;

/* ---- kernel ----------------------------------------------------------------- */
#define AGA_CTRL   (*(volatile UWORD *)0xDFF1F2)
#define DIAG_SEL   (*(volatile UWORD *)0xDFF1E8)
#define DIAG_DAT   (*(volatile UWORD *)0xDFF1EA)
#define D_BUILD    147                    /* Pi za koji je kernel buildan: 3 ili 4 */
#define D_AHI      511                    /* bit 0 shvaćeno, bit 1 ring uključen, bit 2 HDMI zvuk radi,
                                             bit 3 24 bita, bitovi 4-9 ekranove frekvencije, bit 15 zna
                                             AHI_LOWLAT (1.116; stariji kernel odbija ring s
                                             flagom koji ne zna, pa se flag postavlja samo tada) */
#define AHI_MAGIC  0x41484931UL           /* "AHI1" */
#define AHI_S32    1                      /* flags: 32-bitni frameovi */
#define AHI_LOWLAT 2                      /* ... low latency: kernel ga pokreće na 10 ms, ne 40 (1.116) */
#define RING_48K   8192                   /* frameovi na 48 kHz: 170 ms, od čega se koristi samo nekoliko buffera */

/* frekvencije, u redu kernelovih bitova */
static const ULONG rates[6] = { 44100, 48000, 88200, 96000, 176400, 192000 };

struct ahi_hdr {
    ULONG magic, frames;
    volatile ULONG wr, rd;
    ULONG rate, flags, res[2];
    WORD pcm[];                           /* frames x (lijevo, desno): 16 bita, ili 32 s AHI_S32 */
};

static ULONG diag(UWORD n)
{
    UWORD sel = n >= 256 ? (UWORD)(0x1700 + (n - 256)) : n;
    Disable();
    DIAG_SEL = sel;
    ULONG hi = DIAG_DAT;
    ULONG lo = DIAG_DAT;
    Enable();
    return hi << 16 | lo;
}

/* moj kernel, i onaj koji prima AHI ring */
static int kernel_ahi(void)
{
    ULONG b = diag(D_BUILD);
    return (b == 3 || b == 4) && (diag(D_AHI) & 1);
}

/* frekvencije koje ovaj kernel i ekran primaju, bit i za rates[i]: kernel
   koji ne imenuje nijednu svira 48 kHz u 16 bita, kao prvi */
static ULONG kernel_rates(void)
{
    ULONG m = (diag(D_AHI) >> 4) & 0x3F;
    return m ? m : 2;
}
static int kernel_new(void) { return ((diag(D_AHI) >> 4) & 0x3F) != 0; }   /* frekvencije, 32-bitni frameovi */
static int kernel_24(void)  { return (diag(D_AHI) & 9) == 9; }

/* n-ta ponuđena frekvencija, i najbliža ponuđena f */
static ULONG nth_rate(ULONG m, LONG n)
{
    for (int i = 0; i < 6; i++)
        if ((m >> i) & 1) { if (n-- == 0) return rates[i]; }
    return 48000;
}
static LONG count_rates(ULONG m)
{
    LONG c = 0;
    for (int i = 0; i < 6; i++) c += (m >> i) & 1;
    return c;
}
static LONG nearest_index(ULONG m, ULONG f)
{
    LONG best = 0, n = 0;
    ULONG best_d = 0xFFFFFFFFUL;
    for (int i = 0; i < 6; i++)
        if ((m >> i) & 1) {
            ULONG d = rates[i] > f ? rates[i] - f : f - rates[i];
            if (d < best_d) { best_d = d; best = n; }
            n++;
        }
    return best;
}

static void kernel_ring(struct ahi_hdr *h)
{
    ULONG a = (ULONG)h;
    Disable();
    for (int i = 7; i >= 0; i--) {
        UWORD n = (UWORD)((a >> (4 * i)) & 15);
        AGA_CTRL = (UWORD)(0x58A0 | (n & 1) | ((n & 0xE) << 1));
    }
    AGA_CTRL = h ? 0x5895 : 0x5894;
    Enable();
}

/* zapisani frameovi, objavljeni nakon sampleova: CAS, koji JIT
   zatvara barijerom (obični store nije uređen za drugi core) */
static void publish(volatile ULONG *p, ULONG v)
{
    ULONG old = *p;
    __asm__ volatile("cas.l %0,%2,%1" : "+d"(old), "+m"(*p) : "d"(v) : "cc", "memory");
}

/* ---- jedan AudioCtrl ---------------------------------------------------------- */
struct drvdata {
    struct Task *master;
    struct Process *slave;
    BYTE mastersig, slavesig;
    struct ahi_hdr *ring;
    ULONG ring_bytes;
    ULONG rate;                           /* na čemu je AllocAudio ostao */
    APTR mixbuf;
    int lowlat;                           /* jedan od low latency modova, $0A6A0003/4 */
    struct drvdata *older;                /* onaj koji je počeo svirati prije ovoga */
};
#define DD(ac) ((struct drvdata *)(ac)->ahiac_DriverData)

/* Više AudioCtrla odjednom (6.3): s Prefs/AHI Music unitom i unitima 0
   do 3 na ovom driveru, svaki program koji svira ima svoj ring, a kernel
   uzima jedan. Najnoviji pokrenuti ga posjeduje; kad vlasnik stane, kernel
   dobiva ring najnovijeg koji još svira, ne ništa - do 6.2 svaki stop
   oduzeo je kernelov ring, i onaj koji je još svirao nastavio je u tišini.
   Ostali u međuvremenu drže tempo sami, kao s kernelom koji je prestao
   čitati. Pod Forbid: svaki radi u svom tasku. */
static struct drvdata *newest;            /* sviraju, najnoviji prvi (->older) */
static struct drvdata *owner;             /* onaj čiji ring kernel ima */

/* Feed koji je u tijeku završi prije nego memorija ringa ode: 40 ms, iz
   bilo kojeg taska (6.3: Delay() je ispravan samo u procesu, a AHI može
   zaustaviti driver iz običnog taska) */
static void wait_feed(void)
{
    struct MsgPort *p = CreateMsgPort();
    struct timerequest *tr = p ? (struct timerequest *)CreateIORequest(p, sizeof(struct timerequest)) : NULL;
    if (tr && !OpenDevice((STRPTR)TIMERNAME, UNIT_VBLANK, (struct IORequest *)tr, 0)) {
        tr->tr_node.io_Command = TR_ADDREQUEST;
        tr->tr_time.tv_secs = 0;
        tr->tr_time.tv_micro = 40000;
        DoIO((struct IORequest *)tr);
        CloseDevice((struct IORequest *)tr);
    } else {
        /* nema memorije za timer request: svako čitanje je put do kernela,
           nekoliko mikrosekundi - mnogo ih je dovoljno */
        for (ULONG i = 0; i < 20000; i++) (void)diag(D_BUILD);
    }
    if (tr) DeleteIORequest((struct IORequest *)tr);
    if (p) DeleteMsgPort(p);
}

/* mikrosekunde za broj frameova na frekvenciji: svaka frekvencija je
   cijeli broj 100 Hz, a n najviše ringova vrijednost - bez 64-bitnih suma */
static ULONG frames_us(ULONG n, ULONG rate) { return n * 10000UL / (rate / 100); }

static void slave_main(void)
{
    struct Task *me = FindTask(NULL);
    struct AHIAudioCtrlDrv *ac = (struct AHIAudioCtrlDrv *)me->tc_UserData;
    struct drvdata *d = DD(ac);
    struct ahi_hdr *h = d->ring;
    struct MsgPort *port = CreateMsgPort();
    struct timerequest *tr = port ? (struct timerequest *)CreateIORequest(port, sizeof(struct timerequest)) : NULL;
    int timer = tr && !OpenDevice((STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest *)tr, 0);

    d->slavesig = timer ? AllocSignal(-1) : -1;
    if (d->slavesig != -1) {
        Signal(d->master, 1UL << d->mastersig);              /* živ */
        /* mjerenje: E-clock tickovi potrošeni na mixanje, od onih koji su prošli */
        struct EClockVal e0, e1, s0, now;
        TimerBase = tr->tr_node.io_Device;
        const ULONG efreq = ReadEClock(&s0);
        ULONG busy = 0, mixes = 0, mixed = 0;
        hbase->st.flags = 1 | (ac->ahiac_BuffType == AHIST_S32S ? 2 : 0) | (d->lowlat ? 8 : 0);
        hbase->st.skips = hbase->st.safes = 0;
        hbase->st.pri = me->tc_Node.ln_Pri;
        ULONG wr = 0, lastrd = 0, still_us = 0;
        const ULONG mask = h->frames - 1, rate = h->rate;
        /* što smije čekati u ringu povrh buffera: 42 ms, preko
           kernelova start buffera od 40 ms (21 do 6.1); low latency 12 ms,
           preko njegovog od 10 ms, s jednim bufferom umjesto tri */
        const ULONG spare = 2048 * (rate / 100) / 480;
        const ULONG spare_ll = 576 * (rate / 100) / 480;
        int safe = 0;                                        /* low latency na sigurnoj margini, nakon zastoja */
        ULONG safe_t0 = 0;
        int hifi = ac->ahiac_BuffType == AHIST_S32S;
        int s32 = (h->flags & AHI_S32) != 0;                 /* kernel prima 32 bita */
        while (!(SetSignal(0, 0) & (SIGBREAKF_CTRL_C | (1UL << d->slavesig)))) {
            ULONG n = ac->ahiac_BuffSamples;
            ULONG rd = h->rd;
            ULONG fill = wr - rd;
            if (d->lowlat) {
                /* Adaptivno (RGB2RTG driver 6.4): kernel je odsvirao sve što
                   sam imao - 68k je bio zadržan preko kratke margine,
                   vučenje prozora ili čitanje diska, do ~200 ms - pa
                   normalna margina 10 s od zadnjeg takvog zastoja, jedan
                   kratki gap umjesto razmazanog dijela, pa natrag dolje */
                ReadEClock(&now);
                if (wr && !fill) {
                    if (!safe) hbase->st.safes++;
                    safe = 1;
                    safe_t0 = now.ev_lo;
                    hbase->st.flags |= 16;
                } else if (safe && now.ev_lo - safe_t0 >= 10 * efreq) {
                    safe = 0;
                    hbase->st.flags &= ~16UL;
                }
            }
            int ll = d->lowlat && !safe;
            ULONG most = (ll ? 1 : 3) * n + (ll ? spare_ll : spare);   /* što smije čekati u ringu */
            if (most > h->frames - n) most = h->frames - n;
            if (rd != lastrd) { lastrd = rd; still_us = 0; }
            int alone = still_us >= 200000;                  /* kernel je prestao čitati */
            if (!alone && fill + n > most) {
                ULONG us = frames_us(fill + n - most, rate);
                if (us < 2000) us = 2000;
                if (us > 20000) us = 20000;
                tr->tr_node.io_Command = TR_ADDREQUEST;
                tr->tr_time.tv_secs = 0;
                tr->tr_time.tv_micro = us;
                DoIO((struct IORequest *)tr);
                still_us += us;
                continue;
            }
            ReadEClock(&e0);
            CallHookPkt(ac->ahiac_PlayerFunc, ac, NULL);
            /* AHI-jeva overload zaštita (ahi_sub.guide, AHIsub_Start 2 i
               5; Prefs/AHI Max CPU): PreTimer TRUE - CPU ima previše
               posla - preskače mix, i ring dobiva buffer tišine,
               pa kernelov clock i moj tempo idu kao prije */
            int skip = ac->ahiac_PreTimerFunc && CallHookPkt(ac->ahiac_PreTimerFunc, ac, NULL);
            if (!skip)
                CallHookPkt(ac->ahiac_MixerFunc, ac, d->mixbuf);
            n = ac->ahiac_BuffSamples;                       /* player ga je možda promijenio */
            if (skip) {
                hbase->st.skips++;
                ULONG *o = (ULONG *)h->pcm;
                for (ULONG i = 0; i < n; i++, wr++) {
                    if (s32) { o[2 * (wr & mask)] = 0; o[2 * (wr & mask) + 1] = 0; }
                    else o[wr & mask] = 0;
                }
            } else if (s32) {                                /* HiFi kernelu koji prima 32 bita */
                const ULONG *s = (const ULONG *)d->mixbuf;
                ULONG *o = (ULONG *)h->pcm;
                for (ULONG i = 0; i < n; i++, wr++) {
                    ULONG k = 2 * (wr & mask);
                    o[k] = s[2 * i];
                    o[k + 1] = s[2 * i + 1];
                }
            } else if (hifi) {
                const LONG *s = (const LONG *)d->mixbuf;
                for (ULONG i = 0; i < n; i++, wr++) {
                    WORD *o = &h->pcm[2 * (wr & mask)];
                    o[0] = (WORD)(s[2 * i] >> 16);
                    o[1] = (WORD)(s[2 * i + 1] >> 16);
                }
            } else {
                const ULONG *s = (const ULONG *)d->mixbuf;    /* lijevo i desno: jedan longword po frameu */
                for (ULONG i = 0; i < n; i++, wr++) ((ULONG *)h->pcm)[wr & mask] = s[i];
            }
            publish(&h->wr, wr);
            if (ac->ahiac_PostTimerFunc)
                CallHookPkt(ac->ahiac_PostTimerFunc, ac, NULL);
            ReadEClock(&e1);
            busy += e1.ev_lo - e0.ev_lo;
            mixes++;
            mixed += n;
            ULONG gone = e1.ev_lo - s0.ev_lo;
            if (gone >= efreq) {                             /* sekunda: busy * 1000 ostaje u 32 bita */
                hbase->st.busy_pm = busy * 1000 / gone;
                hbase->st.mixes = mixes;
                hbase->st.frames = mixed;
                hbase->st.buffsamples = n;
                hbase->st.rate = rate;
                hbase->st.flags = (hbase->st.flags & 27) | (alone ? 4 : 0);
                hbase->st.seconds++;
                hbase->st.magic = 0x53544131;                /* 'STA1' */
                s0 = e1;
                busy = mixes = mixed = 0;
            }
            if (alone) {                                     /* moj vlastiti tempo: vrijeme jednog buffera */
                tr->tr_node.io_Command = TR_ADDREQUEST;
                tr->tr_time.tv_secs = 0;
                tr->tr_time.tv_micro = frames_us(n, rate);
                DoIO((struct IORequest *)tr);
                if (h->rd != lastrd) still_us = 0;           /* opet čita */
            }
        }
        hbase->st.flags &= ~1UL;                             /* ne svira */
        FreeSignal(d->slavesig);
        d->slavesig = -1;
    }
    if (timer) CloseDevice((struct IORequest *)tr);
    if (tr) DeleteIORequest((struct IORequest *)tr);
    if (port) DeleteMsgPort(port);
    Forbid();
    d->slave = NULL;
    Signal(d->master, 1UL << d->mastersig);                  /* otišao (s Permit kad završi) */
}

static void slave_entry(void)
{
    slave_main();
}

/* ---- AHIsub_* (bias 30, nakon Open, Close, Expunge i Null) -------------------- */
static ULONG AllocAudio(struct TagItem *tags __asm("a1"), struct AHIAudioCtrlDrv *ac __asm("a2"))
{
    struct drvdata *d = AllocVec(sizeof *d, MEMF_PUBLIC | MEMF_CLEAR);
    ac->ahiac_DriverData = d;
    if (!d) return AHISF_ERROR;
    d->slavesig = -1;
    d->mastersig = AllocSignal(-1);
    d->master = FindTask(NULL);
    if (d->mastersig == -1) return AHISF_ERROR;
    if (!kernel_ahi()) return AHISF_ERROR;                   /* nije AGA-STORM kernel, ili je stariji */
    /* modovi vlastiti tagovi (njegov AUDM u DEVS:AudioModes): $0A6A0003 i
       $0A6A0004 su low latency (mkmode.py) */
    ULONG id = tags ? GetTagData(AHIDB_AudioID, 0, tags) : 0;
    d->lowlat = (id >> 16) == 0x0A6A && ((id & 0xffff) == 3 || (id & 0xffff) == 4);
    /* frekvencija koju je program tražio, ili najbliža koju ekran prima:
       HDMI radi na njoj, pa se ništa ne resampla usput */
    ULONG m = kernel_rates();
    d->rate = nth_rate(m, nearest_index(m, ac->ahiac_MixFreq));
    ac->ahiac_MixFreq = d->rate;
    return AHISF_MIXING | AHISF_TIMING | AHISF_KNOWSTEREO | AHISF_KNOWHIFI;
}

static void FreeAudio(struct AHIAudioCtrlDrv *ac __asm("a2"))
{
    struct drvdata *d = DD(ac);
    if (!d) return;
    if (d->mastersig != -1) FreeSignal(d->mastersig);
    FreeVec(d);
    ac->ahiac_DriverData = NULL;
}

static void DisableF(struct AHIAudioCtrlDrv *ac __asm("a2")) { (void)ac; Forbid(); }
static void EnableF(struct AHIAudioCtrlDrv *ac __asm("a2")) { (void)ac; Permit(); }

static ULONG StopF(ULONG flags __asm("d0"), struct AHIAudioCtrlDrv *ac __asm("a2"));

static ULONG StartF(ULONG flags __asm("d0"), struct AHIAudioCtrlDrv *ac __asm("a2"))
{
    struct drvdata *d = DD(ac);
    StopF(flags, ac);
    if (flags & AHISF_RECORD) return AHIE_UNKNOWN;
    if (!(flags & AHISF_PLAY)) return AHIE_OK;
    if (ac->ahiac_BuffType != AHIST_S16S && ac->ahiac_BuffType != AHIST_S32S) return AHIE_BADSAMPLETYPE;
    /* HiFi 32 bita kako jesu kernelu koji ih prima (svira gornja
       24), inače 16; ring isto vrijeme na svakoj frekvenciji */
    int s32 = ac->ahiac_BuffType == AHIST_S32S && kernel_new();
    ULONG frames = RING_48K;
    while (frames < 32768 && frames * 48000UL < RING_48K * d->rate) frames *= 2;
    d->ring_bytes = sizeof(struct ahi_hdr) + frames * (s32 ? 8 : 4);
    d->mixbuf = AllocVec(ac->ahiac_BuffSize, MEMF_PUBLIC);
    d->ring = AllocMem(d->ring_bytes, MEMF_FAST | MEMF_PUBLIC | MEMF_CLEAR);   /* longword-aligned */
    if (!d->mixbuf || !d->ring) { StopF(AHISF_PLAY, ac); return AHIE_NOMEM; }
    d->ring->magic = AHI_MAGIC;
    d->ring->frames = frames;
    d->ring->rate = d->rate;
    d->ring->flags = (s32 ? AHI_S32 : 0) | (d->lowlat && (diag(D_AHI) & 0x8000) ? AHI_LOWLAT : 0);
    Forbid();
    /* prvo ništa, da "ring on" poslije kaže da je kernel uzeo moj, ne
       da je tuđi još uključen */
    kernel_ring(NULL);
    kernel_ring(d->ring);
    if (!(diag(D_AHI) & 2)) {                                /* kernel ga je odbio */
        if (owner) kernel_ring(owner->ring);                 /* onaj koji je svirao prije zadržava ga */
        Permit();
        StopF(AHISF_PLAY, ac);
        return AHIE_UNKNOWN;
    }
    d->older = newest;
    newest = d;
    owner = d;
    Permit();

    struct TagItem tags[] = {
        { NP_Entry, (ULONG)slave_entry },
        { NP_Name, (ULONG)"aga-hdmi.audio slave" },
        /* 30 (RGB2RTG driver 6.3): iznad input.device (20), gdje
           Intuition pomiče prozore, i unit taska SD kartice (10,
           brcm-sdhc.device), koji se vrti dok čita. Na 10 je slave
           čekao iza njih, do time slicea (80 ms) na istoj
           prioritetu, i kernel je našao ring prazan: player koji počinje
           file s kartice ostavljao je rupe, vučeni prozor je krčao. Mixa
           samo ono što je na redu (2%), pa spava. */
        { NP_Priority, 30 },
        { TAG_DONE, 0 }
    };
    Forbid();
    d->slave = CreateNewProc(tags);
    if (d->slave) d->slave->pr_Task.tc_UserData = ac;
    Permit();
    if (!d->slave) { StopF(AHISF_PLAY, ac); return AHIE_NOMEM; }
    Wait(1UL << d->mastersig);                               /* živ, ili već otišao */
    if (!d->slave) { StopF(AHISF_PLAY, ac); return AHIE_UNKNOWN; }
    return AHIE_OK;
}

static ULONG UpdateF(ULONG flags __asm("d0"), struct AHIAudioCtrlDrv *ac __asm("a2"))
{
    (void)flags; (void)ac;                                   /* slave čita BuffSamples svaki put */
    return 0;
}

static ULONG StopF(ULONG flags __asm("d0"), struct AHIAudioCtrlDrv *ac __asm("a2"))
{
    struct drvdata *d = DD(ac);
    if (!d || !(flags & AHISF_PLAY)) return 0;
    if (d->slave) {
        if (d->slavesig != -1) Signal((struct Task *)d->slave, 1UL << d->slavesig);
        Wait(1UL << d->mastersig);                           /* otišao */
    }
    if (d->ring) {
        Forbid();
        for (struct drvdata **pp = &newest; *pp; pp = &(*pp)->older)
            if (*pp == d) { *pp = d->older; break; }
        d->older = NULL;
        if (owner == d) {                                    /* kernel: najnoviji koji još svira, ili ništa */
            owner = newest;
            kernel_ring(owner ? owner->ring : NULL);
        }
        Permit();
        /* kernelov feed može biti u sredini ringa, i piše svoj read
           count na njegovu kraju: feed je dobro ispod milisekunde,
           40 ms je dovoljno prije nego memorija ode */
        wait_feed();
        FreeMem(d->ring, d->ring_bytes);
        d->ring = NULL;
    }
    if (d->mixbuf) { FreeVec(d->mixbuf); d->mixbuf = NULL; }
    return 0;
}

static ULONG Unknown(void) { return AHIS_UNKNOWN; }          /* SetVol, SetFreq, SetSound, SetEffect, LoadSound, UnloadSound: AHI to radi */

static LONG GetAttr(ULONG attr __asm("d0"), LONG arg __asm("d1"), LONG def __asm("d2"),
                    struct TagItem *tags __asm("a1"), struct AHIAudioCtrlDrv *ac __asm("a2"))
{
    /* mod za koji se pita: njegovi database tagovi, ili AudioCtrl flags */
    int hifi = tags ? GetTagData(AHIDB_HiFi, FALSE, tags) != 0 : ac ? (ac->ahiac_Flags & AHIACF_HIFI) != 0 : 0;
    ULONG m = kernel_rates();
    switch (attr) {
    case AHIDB_Bits:        return hifi && kernel_24() ? 24 : 16;
    case AHIDB_Frequencies: return count_rates(m);
    case AHIDB_Frequency:   return (LONG)nth_rate(m, arg);
    case AHIDB_Index:       return nearest_index(m, (ULONG)arg);
    case AHIDB_Author:      return (LONG)"Astair86";
    case AHIDB_Copyright:   return (LONG)"GPL-2.0, part of AGA-STORM";
    case AHIDB_Version:     return (LONG)idstring;
    case AHIDB_Annotation:  return (LONG)"Sound to HDMI through the AGA-STORM kernel";
    case AHIDB_Record:      return FALSE;
    case AHIDB_FullDuplex:  return FALSE;
    case AHIDB_Realtime:    return TRUE;
    case AHIDB_Outputs:     return 1;
    case AHIDB_Output:      return (LONG)"HDMI";
    default:                return def;
    }
}

static LONG HardwareControl(ULONG attr __asm("d0"), LONG arg __asm("d1"), struct AHIAudioCtrlDrv *ac __asm("a2"))
{
    (void)attr; (void)arg; (void)ac;
    return FALSE;
}

/* ---- library ------------------------------------------------------------------ */
static BPTR LibExpunge(struct HdmiBase *base __asm("a6"))
{
    if (base->lib.lib_OpenCnt) {
        base->lib.lib_Flags |= LIBF_DELEXP;
        return 0;
    }
    BPTR seg = base->seglist;
    Remove(&base->lib.lib_Node);
    if (UtilityBase) CloseLibrary(UtilityBase);
    if (DOSBase) CloseLibrary((struct Library *)DOSBase);
    FreeMem((UBYTE *)base - base->lib.lib_NegSize, base->lib.lib_NegSize + base->lib.lib_PosSize);
    return seg;
}

static struct HdmiBase *LibOpen(struct HdmiBase *base __asm("a6"))
{
    base->lib.lib_OpenCnt++;
    base->lib.lib_Flags &= ~LIBF_DELEXP;
    return base;
}

static BPTR LibClose(struct HdmiBase *base __asm("a6"))
{
    if (--base->lib.lib_OpenCnt == 0 && (base->lib.lib_Flags & LIBF_DELEXP)) return LibExpunge(base);
    return 0;
}

static ULONG LibNull(void) { return 0; }

static struct HdmiBase *LibInit(struct HdmiBase *base __asm("d0"), BPTR seglist __asm("a0"),
                                struct ExecBase *sys __asm("a6"))
{
    SysBase = sys;
    base->lib.lib_Node.ln_Type = NT_LIBRARY;
    base->lib.lib_Node.ln_Name = (char *)libname;
    base->lib.lib_Flags = LIBF_SUMUSED | LIBF_CHANGED;
    base->lib.lib_Version = LIBVER;
    base->lib.lib_Revision = LIBREV;
    base->lib.lib_IdString = (APTR)idstring;
    base->seglist = seglist;
    hbase = base;
    DOSBase = (struct DosLibrary *)OpenLibrary((STRPTR)"dos.library", 37);
    UtilityBase = OpenLibrary((STRPTR)"utility.library", 37);
    if (!DOSBase || !UtilityBase) {
        if (UtilityBase) CloseLibrary(UtilityBase);
        if (DOSBase) CloseLibrary((struct Library *)DOSBase);
        FreeMem((UBYTE *)base - base->lib.lib_NegSize, base->lib.lib_NegSize + base->lib.lib_PosSize);
        return NULL;
    }
    return base;
}

static const APTR functable[] = {
    (APTR)LibOpen, (APTR)LibClose, (APTR)LibExpunge, (APTR)LibNull,
    (APTR)AllocAudio, (APTR)FreeAudio, (APTR)DisableF, (APTR)EnableF,
    (APTR)StartF, (APTR)UpdateF, (APTR)StopF,
    (APTR)Unknown, (APTR)Unknown, (APTR)Unknown, (APTR)Unknown, (APTR)Unknown, (APTR)Unknown,
    (APTR)GetAttr, (APTR)HardwareControl,
    (APTR)-1
};

static const struct {
    ULONG size;
    const APTR *funcs;
    APTR data;
    APTR init;
} inittab = { sizeof(struct HdmiBase), functable, NULL, (APTR)LibInit };

/* Na longwordu: sistemski loader (ramlib) traži romtag samo tamo.
   RGB2RTG 6.2 prvo je buildan s njim dva bajta pomaknut, OpenLibrary je pao
   i AHI je izbacio driverove modove iz svoje baze; 6.1 je sjedio na njemu
   slučajno. */
static const struct Resident romtag __attribute__((aligned(4))) = {
    RTC_MATCHWORD, (struct Resident *)&romtag, (APTR)(&romtag + 1), RTF_AUTOINIT,
    LIBVER, NT_LIBRARY, 0, (char *)libname, (char *)idstring, (APTR)&inittab
};
