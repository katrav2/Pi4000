AHI - SOUND OF AHI PROGRAMS STRAIGHT ON HDMI
============================================

Programs that play through AHI (music players, trackers, the Workbench's
sounds) can go to HDMI in 16 or 24 bits, not through Paula's four 8-bit
channels. It needs AHI 6 on the Amiga and a Pi4000 that has this folder.

With AHI 4 the modes are listed, but programs say "can't open ahi.device".
"Version DEVS:ahi.device FULL" tells the version. AHI 6.0 is on Aminet:
driver/audio/m68k-amigaos-ahiusr.lha

INSTALL
-------
1. Make the folder "tools" a drive: F11 -> Drives -> a free DH -> [tools],
   then Save.
2. In a Shell, with tools: as the drive's name:
     CD tools:ahi
     Execute Install
3. Restart the Amiga.
4. Prefs/AHI: for "Unit 0" and "Music unit" choose
     AGA-STORM HDMI:HiFi 24 bit stereo++
   at 48000 Hz, then Save. For games there is the same with "low latency".

It is heard on HDMI only. To go back, choose a Paula mode in Prefs/AHI.

The driver is aga-hdmi.audio 6.3 by Astair86 from AGA-Storm 1.129,
GPL-2.0-only, unchanged. Source: tools/ahi in the Pi4000 source.
