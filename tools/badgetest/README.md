# The menu's test on the badge

A test with nobody at the badge, for a build made with `make build TEST=1`
(see `components/dosmenu/testplay.c`). The build plays these scripts by
itself and writes what happened to `/sd/dosbox-test/record.txt`.

## What goes on the card

Everything in `/sd/dosbox-test`, the test build's own folder. No game is in
this repository: Wolfenstein 3D and Commander Keen 4 are the shareware
versions, from their makers' archives.

| On the card | What |
|---|---|
| `part1.txt` to `part4.txt` | The scripts in this folder |
| `W.BAT` | Two lines: `cd wolf3d14` and `WOLF3D.EXE` |
| `wolf3d14/` | Wolfenstein 3D shareware 1.4, unpacked |
| `keen4/` | Commander Keen 4 shareware, unpacked |
| `.app/t386.plg` | `build/tanmatsu-test/plugins/t386.plg` of the same build |
| `.app/bios.bin`, `.app/vgabios.bin` | `assets/t386/` |
| `.app/hda.img.z` | A 32 MB FreeDOS disk image whose `FDAUTO.BAT` starts Wolfenstein 3D from `C:\WOLF3D`, packed: `python3 -c "import sys,zlib; sys.stdout.buffer.write(zlib.compress(open(sys.argv[1],'rb').read(), 9))" hda.img > hda.img.z` |

The names matter: the scripts choose rows of the list by their place. With
these names the list is DOS prompt, freedos, keen4, W.BAT, wolf3d14 (the
list leaves out `.app`, as every name with a dot). Before a run, `freedos/`
must not be there (part 2 unpacks it), nor `stage.txt`.

## The run

Install `build/tanmatsu-test/application.bin` as `test.dosbox` over
BadgeLink, start it, and wait for the launcher: about 16 minutes. Then copy
`record.txt`, `shot-*.raw` and `sound-*.raw` from the card and run

    tools/badgetest/check.py <folder with those files>

which prints every measured number next to its limit, and makes a PNG of
each picture. Exit status 0: all within the limits.

## What the parts do

1. DOSBox Pure, Wolfenstein 3D: 180 seconds in the menu while the music
   plays, then the speed, the sound and the picture before and after.
   Options: volume, keys, DOSBox Pure's own menu. 250 empty game files for
   part 3. Other game.
2. tiny386: the FreeDOS disk unpacks; Wolfenstein 3D; 120 seconds in the
   menu; the timer interrupts and the AdLib writes before and after.
   Options without the DOSBox menu row. Other game.
3. The list: the last game is chosen; a long folder by Down, Left, Right,
   End, Home and a letter, with the time each page takes. Keen 4 from a folder:
   DOSBox Pure's start menu, the app's menu over it, Esc back to the list.
4. The DOS prompt, and Leave to the launcher.

The scripts say `volume=60`, for somebody who listens. Take that word out
for a run at night: the speaker then stays silent.

A gamepad and a mouse cannot be played by a script on the badge:
`make -C hosttest menutest` plays every page with them on a PC, and a
person must try them on the badge once.
