# Beta: real floppy disks with a Greaseweazle

**Test version, not a release.** Pi4000 reads real Amiga floppy disks from a
PC floppy drive on a [Greaseweazle](https://github.com/keirf/greaseweazle/wiki)
(issue #54). **Read only:** nothing is ever written to your disks.

So far this has been tested with a simulated drive, and with a Greaseweazle F1
(firmware 1.6) and a real drive on a Pi 4.

**v1.82-beta2** replaces v1.79-beta1. The drive code is the same, but everything
from v1.79 to v1.81 is in it now. If you already have the first one, the update
package is enough.

## What you need

- A Raspberry Pi **4** or **400** (Pi 500: should work too). Not the Pi 3 or Zero 2 W.
- A Greaseweazle (V4, V4.1, F7, F1 Plus or F1) with the **latest firmware**.
  On the PC: `gw info` shows it, `gw update` updates it.
- A 3.5" **PC** floppy drive with its cable, and power for the drive. An Amiga
  drive does not work yet: it has no "disk change" signal on pin 34.
- An 880 KB Amiga disk. HD disks (1.76 MB) are not supported yet.

## Set it up

1. Use a **spare SD card**: write `Pi4000v1.82-beta2.img.xz` to it with the
   Raspberry Pi Imager. Or, on a card with v1.70 or newer, unpack
   `Pi4000v1.82-beta2-update.7z` and follow its `UPDATE.txt`.
2. Start once and copy your Kickstart 3.1 to `amiga/rom` as usual.
3. Make an empty file `log.txt` in `amiga/sys` - the log shows what happens.
4. Plug the Greaseweazle into the Pi.
5. **F11 → Drives → Real floppy → DF0**, then **Save**. The Pi restarts.
6. Open the same menu again. Next to DF0 it says what Pi4000 sees:

| Shown | Meaning |
|---|---|
| `not found` | No Greaseweazle on USB |
| `old firmware` | Update it with `gw update` |
| `no drive` | The Greaseweazle answers, but no drive: cable or power |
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

## What to test

1. Workbench or a game starts from the real disk in DF0.
2. Take the disk out and put another one in: the Amiga notices within about two seconds (F1: about three).
3. Copy some files from a disk, or show its pictures.
4. A few original games, also with copy protection. Some will not work yet - tell us which.
5. Keyboard, mouse and sound while the drive reads.

A track takes about as long as on a real Amiga when it is read the first time;
after that it comes from memory until the disk is changed.

**Please report in issue #54:** your Pi, the Greaseweazle model and firmware,
the drive, what worked, what did not, and the `log.txt`.

**Back to the normal version:** write the current release again, or switch
Real floppy to Off.
