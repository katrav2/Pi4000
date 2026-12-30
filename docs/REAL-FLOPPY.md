# Real floppy disks (beta)

Pi4000 reads real Amiga floppy disks from a PC floppy drive on a USB adapter:
a [Greaseweazle](https://github.com/keirf/greaseweazle/wiki) or a
[DrawBridge](https://amiga.robsmithdev.co.uk) by Rob Smith. **Read only:**
nothing is ever written to your disks, and the Amiga sees them as write
protected.

DrawBridge, the Greaseweazle F1 and the Pi 3 / Zero 2 W were added by katrav2.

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
    Arduino Uno do not work yet.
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
disk. Leave the drive empty for a few seconds between two disks.

## What does not work

- **Rob Northen Copylock** (Cannon Fodder and others) and protections that
  measure bit timing, from the real disk or from an ADF. Use the WHDLoad
  version of such a game.
- Writing.

If something goes wrong, switch on **F11 → System → Log**, try again and send
`amiga/sys/log.txt` with your adapter, its firmware and the drive (issue #54).
