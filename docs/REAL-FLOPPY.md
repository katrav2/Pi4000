# Real floppy disks (beta)

Pi4000 reads real Amiga floppy disks from a PC floppy drive on a USB adapter:
a [Greaseweazle](https://github.com/keirf/greaseweazle/wiki) or a
[DrawBridge](https://amiga.robsmithdev.co.uk) by Rob Smith. Out of the box it
is **read only**: nothing is ever written to your disks, and the Amiga sees
them as write protected. The Amiga can also **write** to them, once you
switch it on ([Writing](#writing)).

DrawBridge, the Greaseweazle F1, the Pi 3 / Zero 2 W and writing were added by katrav2.

## What you need

- A Raspberry Pi **4, 400, 500**, **3** or **Zero 2 W**. The Zero 2 W has
  only one USB port: put a USB hub on it for the adapter, the keyboard and the
  rest. Tested on a Zero 2 W with a USB 2.0 hub, a DrawBridge Plus and a
  Greaseweazle F1.
- One of these adapters on USB, only one at a time:
  - a **Greaseweazle** (V4, V4.1, F7, F1 Plus or F1) with the latest firmware
    (`gw update` on the PC);
  - a **DrawBridge**: Arduino Nano or Pro Mini with an **FTDI** USB chip and
    DrawBridge firmware **1.8 or newer**. Boards with a CH340 chip and the
    Arduino Uno do not work yet. For writing, its CTS line must be wired, as
    the DrawBridge guide says (Rob Smith's tools test it).
- A 3.5" **PC** floppy drive with its cable and power. An Amiga drive does not
  work yet.
- 880 KB Amiga disks. HD disks (1.76 MB) are not supported yet.

## Set it up

1. Plug the adapter into the Pi.
2. **F11 → Drives → Real floppy → DF0** (or DF1), then **Save**. The Pi restarts.
3. The same row shows what Pi4000 sees:

| Shown | Meaning |
|---|---|
| `not found` | No adapter on USB |
| `starting` | The adapter was found; a DrawBridge takes a few seconds |
| `old firmware` | Update the adapter's firmware |
| `no drive` | The adapter answers, but no drive does: cable or power |
| `no disk` | All is well, the drive is empty |
| `disk in` | A disk was noticed |

A track takes about as long as on a real Amiga the first time. After that it
comes from memory until the disk is changed.

A Greaseweazle F1 and a standard DrawBridge cannot see the drive's "disk
change" signal: the motor turns for a moment every few seconds to look for a
disk. Leave the drive empty for a few seconds between two disks. With
these, the tracks kept in memory are also read again from the disk each time
the Amiga starts the motor after a pause of a second or more: a program that
reads right after a swap (DiskCopy: "insert the disk, then click") gets the
new disk's tracks, even before the swap has been noticed. The disk's
write-protect tab is read again at that moment too.

## Writing

1. **F11 → Drives → Write real disks → On**, then **Save**. It counts from the
   next start, like the Real floppy row (the adapter's port is set for it
   then).
2. The row says `On`, or `On (protected)` while the disk in the drive has its
   write-protect tab open. The tab always counts: a protected disk stays
   protected for the Amiga, and the adapter's firmware refuses to write to
   it too.
3. Write as on a real Amiga: Format, copy files, DiskCopy, a copier such as
   X-Copy. The words the Amiga writes go to the disk as they are, in any
   format, track by track.

As on a real Amiga, the Amiga waits until each track is really on the disk
(about half a second with the time to send it); a format takes about a
minute and a half. Afterwards the track is read again from the disk.

- **Use disks in good shape.** A worn disk takes what is written, but gives
  it back with read errors, and a copier that checks each track then writes
  it again. In the tests, old disks that were already hard to read did that.
- **Do not take the disk out while the drive works.** A track that is not
  written yet is lost, as on a real Amiga.
- **Keep a copy** of disks that matter (an ADF) before writing to them.
- **Without writing switched on** nothing changes: the disks stay read only.

Both adapters write: a DrawBridge with its firmware 1.8 or newer (its CTS
line holds the bytes back while it writes), a Greaseweazle with any of its
models, the F1 too. A Greaseweazle needs some 400 KB/s while a track is
written; if it does not get them, the log says `underflow` for that track.

Tested on a Pi Zero 2 W (behind a USB 2.0 hub) and a Pi 400 with a DrawBridge
Plus (firmware 1.9) and a Greaseweazle F1 (firmware 1.6), a PC drive, the
copies read back on a PC and compared with the original byte by byte:
- formatting, copying files, taking the disk out and putting it back;
- DiskCopy: the copy is the original to the byte, except the root block, in
  which DiskCopy itself puts the date of the copy;
- X-Copy (with the DrawBridge): the copy is the original to the byte.

The log counts what went through: `[FDB] ... writes N (M failed)` on a Pi 3 or
Zero 2 W, `[GW] state ...: ... writes N (M failed)` on a Pi 4, 400 or 500. A
track that could not be written is named there.

## What does not work

- **Rob Northen Copylock** (Cannon Fodder and others) and protections that
  measure bit timing, from the real disk or from an ADF. Use the WHDLoad
  version of such a game.
- Writes that must begin at the index (some copy protections): the track is
  written where the head is, as AmigaDOS does.

If something goes wrong, switch on **F11 → System → Log**, try again and send
`amiga/sys/log.txt` with your adapter, its firmware and the drive (issue #54).
