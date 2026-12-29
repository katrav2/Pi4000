# Beta: real floppy disks with a Greaseweazle or a DrawBridge

**Test version, not a release.** Pi4000 reads real Amiga floppy disks from a
PC floppy drive on a [Greaseweazle](https://github.com/keirf/greaseweazle/wiki)
or a [DrawBridge](https://amiga.robsmithdev.co.uk) (the "Arduino Amiga Floppy
Disk Reader/Writer" by Rob Smith) (issue #54). **Read only:** nothing is ever
written to your disks.

So far the Greaseweazle has been tested with a simulated drive, and with a
Greaseweazle F1 (firmware 1.6) and a real drive on a Pi 4. The DrawBridge has
been tested with a DrawBridge Plus (firmware 1.9) on a PC and on a Pi 4.

**v1.82-beta2** replaces v1.79-beta1. The drive code is the same, but everything
from v1.79 to v1.81 is in it now. If you already have the first one, the update
package is enough.

## What you need

- A Raspberry Pi **4** or **400** (Pi 500: should work too). Not the Pi 3 or Zero 2 W.
- One of these adapters on USB:
  - A **Greaseweazle** (V4, V4.1, F7, F1 Plus or F1) with the **latest
    firmware**. On the PC: `gw info` shows it, `gw update` updates it.
  - A **DrawBridge**: an Arduino Nano or Pro Mini with an **FTDI** USB chip
    (FT232R or FT231X), with DrawBridge firmware **1.8 or newer**. Boards with
    a CH340 chip, and the Arduino Uno, do not work yet.
- A 3.5" **PC** floppy drive with its cable, and power for the drive. An Amiga
  drive does not work yet: it has no "disk change" signal on pin 34.
- An 880 KB Amiga disk. HD disks (1.76 MB) are not supported yet.

## Set it up

1. Use a **spare SD card**: write `Pi4000v1.82-beta2.img.xz` to it with the
   Raspberry Pi Imager. Or, on a card with v1.70 or newer, unpack
   `Pi4000v1.82-beta2-update.7z` and follow its `UPDATE.txt`. The DrawBridge
   and the Greaseweazle F1 need a build of this fork: these two images do not
   have them.
2. Start once and copy your Kickstart 3.1 to `amiga/rom` as usual.
3. Make an empty file `log.txt` in `amiga/sys` - the log shows what happens
   (lines with `[GW]` for the Greaseweazle, `[DB]` for the DrawBridge).
4. Plug the adapter into the Pi. Only one at a time.
5. **F11 → Drives → Real floppy → DF0**, then **Save**. The Pi restarts.
6. Open the same menu again. Next to DF0 it says what Pi4000 sees:

| Shown | Meaning |
|---|---|
| `not found` | No adapter on USB |
| `starting` | The adapter was found and is being asked who it is. A DrawBridge restarts when it is plugged in: this takes a few seconds |
| `old firmware` | Greaseweazle: update it with `gw update`. DrawBridge: firmware older than 1.8 |
| `no drive` | The adapter answers, but no drive: cable or power |
| `no disk` | All is well, the drive is empty |
| `disk in` | A disk was noticed |

## Greaseweazle F1

The plain F1 (not the F1 Plus) cannot read pin 34 ("disk change") of the
drive. Pi4000 notices that by itself (`log.txt`: "no disk change line") and
then finds a disk by its index pulse: the motor turns for a moment every 2
seconds while the drive is empty, and every 3 seconds while a disk is in and
the Amiga reads nothing. Each of these looks reads a whole turn of the track
under the head and compares its AmigaDOS sectors with the ones read last: a
disk swapped faster than that is noticed too (`log.txt`: "another disk"), as
long as that track is an AmigaDOS one. With other tracks, leave the drive empty
for a few seconds between two disks.

## DrawBridge

A DrawBridge looks for the disk itself. The standard build turns the motor for
it, about every 3 seconds; the modified build that reads pin 34 does not need
the motor and is asked every 0.7 seconds. Without pin 34, a disk swapped faster
than that is not noticed.

The DrawBridge sorts the pulses into bits itself, without the timing
correction Pi4000 does for the Greaseweazle: worn disks may read better with a
Greaseweazle.

## Copy protection

Pi4000 passes on the bits of a track, at an even speed: that is enough for
AmigaDOS disks and most games with their own disk format. Two kinds of
protection do not work, from the real disk or from an ADF:

- **Rob Northen Copylock** (Cannon Fodder, many games by Sensible Software and
  others): the code decrypts itself one instruction at a time from the 68000's
  trace exception. Emu68's JIT translates whole blocks ahead and meets the
  still encrypted words: `log.txt` shows `[JIT] opcode ... not implemented`
  with `SR = T2...`, and the game stands still.
- **Protection by timing:** tracks written with longer or shorter bit cells,
  measured by the game. The cell lengths are not passed on to the Amiga.

For such games use their WHDLoad version. Tested: Cannon Fodder (original,
three disks) reads fine on a DrawBridge, the disk change works, then the game
stops in Copylock.

## What to test

1. Workbench or a game starts from the real disk in DF0.
2. Take the disk out and put another one in: the Amiga notices within about two seconds (F1: about three).
3. Copy some files from a disk, or show its pictures.
4. A few original games, also with copy protection. Some will not work (see Copy protection above) - tell us which.
5. Keyboard, mouse and sound while the drive reads.

A track takes about as long as on a real Amiga when it is read the first time;
after that it comes from memory until the disk is changed.

**Please report in issue #54:** your Pi, the adapter (model and firmware), the
drive, what worked, what did not, and the `log.txt`.

**Back to the normal version:** write the current release again, or switch
Real floppy to Off.
