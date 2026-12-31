# DOSBox for the Tanmatsu

[DOSBox Pure](https://codeberg.org/schelling/dosbox-pure), a DOS PC emulator,
on the [Tanmatsu](https://tanmatsu.cloud) badge of badge.team (ESP32-P4).

Bring your own DOS games. This repository and the app have no games.

## Status

Version 0.4.2. Work in progress, tested on a Tanmatsu. The Konsool is not
supported. `CHANGELOG.md` says what each version changed.

- DOSBox has no x86 recompiler for the ESP32-P4. The emulated PC runs on
  DOSBox's interpreter, with the "simple" CPU core.
- Real-mode games from the late 1980s and early 1990s work best.
- Wolfenstein 3D runs at about 1800 cycles/ms in play.
- The Commander Keen 4 demo runs at 1300 to 2850 cycles/ms.
- DOS runs its full 70 frames a second in these games. The screen can
  show fewer in busy scenes.
- Doom runs on the badge at about 29% of its full speed, with 2 to 3
  pictures a second. Quake shows its first level at about 17% speed, with
  16 MB of memory.
- In a game the power button opens a menu, and the game stands still:
  back to the game, the volume, another game, leave. The badge's keys, a
  USB gamepad or a USB mouse can each do all of it: see "Keys". After 183 s
  in the menu Wolfenstein 3D went on at its 70 frames a second, with the
  same picture and its music. The menu was opened by hand with the power
  button, a mouse and a gamepad, and played by a script with the badge's
  keys.
- A USB mouse works in both engines, tested with Wolfenstein 3D and Doom.
- A USB gamepad (not yet tested on the badge). In DOSBox Pure it is the
  libretro pad: its pad mapper makes it the DOS joystick or keys, with its
  own mapping for the games it knows. L3 (a click of the left stick) opens
  its menu. In tiny386, which has no game port, the pad sends keys: d-pad
  and left stick the arrows, A Ctrl, B Space, X Alt, Y Shift, Start Enter,
  Select Esc, L1 Tab, R1 Y. In both engines Home, or Select with Start,
  opens the app's menu.
- A second engine, tiny386 with tab5-pc's x86-to-RISC-V translator, runs a
  FreeDOS PC. It is experimental: see "The FreeDOS PC" below.

Releases: each `v*` tag on GitHub gets the release build,
`dosbox-tanmatsu.bin`, and `dosbox-tanmatsu-assets.zip`. The badge's app
repository has version 0.4.1
([Nicolai-Electronics/app-repository#450](https://github.com/Nicolai-Electronics/app-repository/pull/450)).

## What the emulated PC has

- 8 MB of RAM. Set 16 MB in the DOSBox Pure menu (Fn + Esc) for games
  that need more, such as Quake.
- SVGA (S3) with 1 MB of video memory: all VGA modes and VESA 640x480 with
  256 colours.
- A Sound Blaster 16 with AdLib (OPL) music.
- No MIDI, no Gravis Ultrasound and no 3dfx Voodoo.
- No save states and no rewind.

The "simple" CPU core can run the wrong code in a few games, for example
code in EMS memory. If a game shows wrong pictures or stops, set the CPU
core to "normal" in the DOSBox Pure menu (Fn + Esc).

## Games on the SD card

Put the games in the folder `/dosbox` on the SD card. The app sees this
folder as `/sd/dosbox`. Use one folder or one file for each game:

```
dosbox/
  keen4/           a game in a folder
  wolf3d14.zip     a game in a zip
  game.iso         a CD image
```

The list shows folders and files that end in `.zip`, `.dosz`, `.exe`,
`.com`, `.bat`, `.iso`, `.cue`, `.img`, `.ima`, `.vhd` or `.m3u`. `.chd`
images do not work. Names that start with a dot do not show. The list shows
at most 256 games. "DOS prompt" starts DOS with an empty C: and DOSBox
Pure's start menu.

What the games write:

- A game in a `.zip`, `.dosz` or disc image: DOSBox Pure writes the changes
  to `/dosbox/.saves/<name>.pure.zip`. It does not change the zip or the
  image.
- A game in a folder, or a single `.exe`, `.com` or `.bat`: the game writes
  into its own folder. Keep a copy of the folder.
- The DOS prompt: `/dosbox/.saves/DOSBox-pure.pure.zip`.

Leave a game through the menu (the power button): "Other game" goes back to
the list of games, "Leave" to the launcher. DOSBox Pure writes the save zip
first. DOSBox Pure keeps its own files in `/dosbox/.system/`.

After a crash, or after a game in DOSBox Pure stood still for 30 seconds, the
badge goes back to the launcher and leaves a report in `/dosbox/crash.txt`.
Send it with a bug report.

Debug builds also write these files in `/dosbox`:

- `log.txt` (and `log-old.txt` from the run before) and `stdout.txt`: the
  logs, for bug reports.
- `profile.bin`: the profile (see below).
- `shot-NN.ppm`: screenshots from an unattended run.
- `autorun-done.txt`: the last unattended run.

## The FreeDOS PC (tiny386, experimental)

The app has a second engine: [tiny386](https://github.com/hchunhui/tiny386)
with the x86-to-RISC-V translator of
[tab5-pc](https://github.com/yejun/tab5-pc). It emulates a whole PC (an
i486 with an FPU, 16 MB, VGA, Sound Blaster 16 and AdLib) with SeaBIOS, and
boots FreeDOS 1.4 from a disk image.

- The app comes with the engine (`t386.plg`), the BIOS images and a packed
  FreeDOS disk. They are in the app's folder, `/apps/com.annejan.dosbox` on
  the SD card.
- The list shows `freedos` with "new PC". The first start unpacks the disk
  (32 MB) to `/dosbox/freedos/hda.img` and writes
  `/dosbox/freedos/tiny386.ini`. Then the list shows `freedos` with "PC".
- FreeDOS loads the mouse driver CTMOUSE for a USB mouse, then starts at
  the `C:\>` prompt. If there is a `C:\RUN.BAT`, it runs at start.
- To put games on C:, copy them into the disk image on a PC. On Linux:
  `mcopy -s -i hda.img@@32256 KEEN4 ::/` (mtools), or mount it with
  `sudo mount -o loop,offset=32256 hda.img /mnt`. Then put `hda.img` back.
- Any folder in `/dosbox` with a `tiny386.ini` is a tiny386 PC. The ini
  names the BIOS images and up to four disk images (`hda` to `hdd`).
- Fn and the power button work as in DOSBox. The menu has no row for
  DOSBox Pure's menu here.

The engine is a plugin: it works only with the app binary of the same
build. The app says so when the plugin is missing or from another build.

### Boot sector demos

A demo that fits in the boot sector of a disk needs no DOS: the PC starts it
from the disk. Give each demo a folder of its own in `/dosbox`, with the disk
image (512 bytes or more) as `disk.img` and a `tiny386.ini`:

```
dosbox/
  nyan/
    disk.img       nyan.img of the demo
    tiny386.ini
```

The `tiny386.ini`, with the folder's name in the `hda` line:

```
[pc]
bios = /sd/apps/com.annejan.dosbox/bios.bin
vga_bios = /sd/apps/com.annejan.dosbox/vgabios.bin
hda = /sd/dosbox/nyan/disk.img
mem_size = 16M
vga_mem_size = 1M
fill_cmos = 1
[cpu]
gen = 4
fpu = 1
```

The list shows the folder with "PC". The power button opens the menu, as in a
game. These demos were tried, with the `.img` files from their repositories:

| Demo | From | On a Tanmatsu |
|---|---|---|
| `nyan_sound` | [nyanmbr](https://github.com/annejan/nyanmbr) | 19 pictures a second: full speed |
| `nyan_nosync` | nyanmbr | 16 pictures a second |
| `nyan`, `nyan_io` | nyanmbr | 15 pictures a second; up to 0.4.1 they stood still on one |
| `culture` | [mbr-demos](https://github.com/annejan/mbr-demos) | 17 pictures a second |
| `lay_of_the_land` | mbr-demos | 8 pictures a second |
| `meltdown` | mbr-demos | 6 to 14 pictures a second |
| `magic_eye` | mbr-demos | 4 to 5 pictures a second |
| `banking_hours` | mbr-demos | 1.4 pictures a second: too slow |

The speeds of `nyan_nosync`, `lay_of_the_land` and `banking_hours` were
measured in version 0.4.1, the others in a test build of 0.4.2.

## Keys

The list of games and the menu work with the badge's keys, with a USB
gamepad and with a USB mouse. Each can do everything alone.

| Action | Badge | Gamepad | Mouse |
|---|---|---|---|
| Another row | Up, Down | D-pad or left stick | Move, or the wheel |
| A page up or down in a long list | Left, Right | Left, right | |
| The first or last row | Home, End (Fn + Left, Fn + Right) | | |
| The next name with this letter | The letter | | |
| Choose | Enter, any space bar | Bottom button | Left button |
| Back | Esc | Right button | Right button |
| The page with the keys | F1 | | |

The list starts at the game you chose last time. Back in the list goes to
the launcher, and so does the power button.

When a game has more than one program, DOSBox Pure shows a list of them.
Esc there goes back to the list of games.

In a game, the power button opens the menu. So does Home on a gamepad (or
Select with Start), and a click of a mouse's wheel. The game stands still
while the menu shows, and goes on where it was.

| Row | What it does |
|---|---|
| Back to the game | The power button does this too, from any page |
| Options | Volume, DOSBox menu, Keys |
| Other game | Saves, and goes back to the list of games |
| Leave | Saves, and goes back to the launcher |

The app starts at the volume that you set in the launcher, for the speaker or
for headphones. When you change the volume in the app, with the volume keys or
in Options, the app keeps yours for the next start, in both engines.

"DOSBox menu" opens DOSBox Pure's own menu: its on-screen keyboard, the
gamepad's buttons, a restart of DOS, the core options. Fn + Esc and L3 open
it from the game too.

In DOS:

| Badge | DOS |
|---|---|
| Letters, digits, punctuation, Enter, Backspace, space bars | The same keys |
| Esc, Tab, F1 to F6, Shift, Ctrl, Alt, arrows | The same keys |
| Fn + F1 to F6 | F7 to F12 |
| Fn + Up, Fn + Down | Page Up, Page Down |
| Fn + Left, Fn + Right | Home, End |
| Fn + Backspace | Delete |
| Fn + Tab | Insert |
| Fn + right Shift | Caps Lock |
| Fn + P | Pause |
| Fn + Esc | DOSBox Pure's menu and on-screen keyboard |
| Volume keys | Volume up or down by 10 (of 100) for each press |
| Power button | The menu |

The logo key works as Fn too.

## Install a release

1. Download `dosbox-tanmatsu.bin` and `dosbox-tanmatsu-assets.zip` from
   the same GitHub release.
2. Clone this repository and get badgelink once: `make badgelink`.
3. Put the app on the SD card:
   `make install-sd BIN=path/to/dosbox-tanmatsu.bin`.
4. Put the files from the assets zip into `/apps/com.annejan.dosbox/` on
   the SD card, next to the app.
5. Start DOSBox from the launcher.

The launcher copies the app from the SD card into AppFS. After you put a new
binary on the card, run
`badgelink/tools/badgelink.sh appfs delete com.annejan.dosbox`. If you do
not, the launcher starts the old copy.

## Build

You need ESP-IDF v6.0.2. `make prepare` installs it in `./esp-idf`.
`make eim-sdk` installs it with the Espressif Installation Manager.

```
git clone --recursive https://github.com/annejan/tanmatsu-dosbox
cd tanmatsu-dosbox
make build              # debug build: build/tanmatsu/application.bin
make build RELEASE=1    # release build: build/tanmatsu-release/application.bin
make badgelink          # get the badgelink tool, once
make install            # into AppFS over badgelink
make install-sd         # or: onto the SD card, /sd/apps/com.annejan.dosbox
make run                # start the app
make install-games GAMES="path/to/keen4 path/to/wolf3d14.zip"
make assets             # the files that come with the app: build/tanmatsu/assets
make install-assets     # put them in the app's folder on the SD card
```

`make assets` downloads FreeDOS 1.4 Lite once (to `build/fd14`, checked
against its SHA-256) and makes the packed disk with
`tools/t386/mkfreedos.py`. That script needs pyfatfs: the Makefile puts it
in a venv in `build/venv`.

`make install-games` copies each folder to `/sd/dosbox/<folder name>/` and
each file to `/sd/dosbox/`. Paths with spaces do not work.

The release build has no log, no unattended runs, no profiler and no
screenshots. A crash in it still goes back to the launcher. Do not use esptool or `idf.py flash` on the badge's serial port.
Apps go on the badge over badgelink.

## Unattended runs (debug builds only)

A debug build can run a game without a human. Put a file
`/dosbox/autorun.txt` on the SD card, for example:

```
wolf3d14.zip
120
opt dosbox_pure_cpu_core=normal
volume 30
3 enter
10 space down
10.5 space up
60 shot
```

- Line 1: the game, as a name in `/dosbox`. A zip name can end in
  `#PROGRAM.EXE` to start that program. `-` starts the DOS prompt.
- Line 2: the seconds after DOS starts. Then the app saves and leaves by
  itself. `0` means never.
- The next lines can come in any order:
  - `<seconds> <key>`: press the key and release it 0.1 s later. The
    seconds count from the first frame.
  - `<seconds> <key> down` or `<seconds> <key> up`: press or release the
    key.
  - `<seconds> shot`: write the next frame to `/dosbox/shot-NN.ppm`.
  - `opt <key>=<value>`: a DOSBox Pure core option for this run, at most 8.
    Use only values that DOSBox Pure's `core_options.h` lists.
  - `volume <0-100>`: the volume. Without this line, the run starts at 15%.
- Key names: `enter`, `space`, `esc`, `up`, `down`, `left`, `right`,
  `ctrl`, `alt`, `shift`, `tab`, `backspace`, `a` to `z`, `0` to `9`, `f1`
  to `f12`. `menu` opens the app's menu, as the power button does.

The app renames the file to `autorun-done.txt` before the game starts. Thus
a crash does not start the same run again. The lines after line 2 can have
at most 2047 bytes.

## A test with nobody at the badge

`make build TEST=1` makes a build that plays a script by itself: it presses
the badge's keys, waits for the menu or the game, and writes down what
happened. It has its own name in AppFS (`test.dosbox`, "DOSBox TEST") and
its own folder on the card, `/sd/dosbox-test`, for the games, the scripts
and the results. So it stands next to the app and uses none of its files.
The speaker is silent while a script plays, unless the script says
`volume=60`.

- The scripts are `part1.txt`, `part2.txt` and so on in that folder. "Other
  game" starts the app again: each start plays the next part.
  `components/dosmenu/testplay.c` says what a script can do.
- `tools/badgetest/` has the scripts of the menu's test and says which
  files they need. `tools/badgetest/check.py` reads the result.
- Without a script the build is the app, with sound: a person can try it.
- A gamepad and a mouse cannot be played this way. `make -C hosttest
  menutest` plays every page of the menu on a PC by the keys, by a gamepad
  and by a mouse. `make -C hosttest volumetest` plays starts of the app with
  the launcher's volume and the player's.

## Profiler (debug builds only)

A debug build samples the emulation thread at each tick. When the app
leaves, it writes `/dosbox/profile.bin`. Copy that file to your computer.
Then run the report with the ELF file of the same build:

```
port-kit/tools/profile_report.py profile.bin build/tanmatsu/application.elf
```

The script needs `riscv32-esp-elf-addr2line` from the ESP-IDF tools in
`~/.espressif/tools`.

## Host test

`hosttest/` builds DOSBox Pure on a Linux PC in five ways:

- `upstream`: the submodule as it is. It runs twice, to show that a run
  gives the same result each time.
- `tlb65536`: the patched tree, as on the badge.
- `tlb256` and `tlb64`: the patched tree with few TLB slots, so that pages
  push each other out.
- `raw8`: as `tlb65536`, with the 8-bit picture path.

Each run writes a hash of each frame and one hash of all sound samples.
Each build must give the same hashes as `upstream`. You need gcc, g++, make
and cmake, and the shareware games: Commander Keen 4, Wolfenstein 3D 1.4,
Doom 1.9 and Quake 1.06. Only the games that you give are run:

```
cd hosttest
make test KEEN4=/path/KEEN4E.EXE WOLF3D=/path/WOLF3D.EXE \
          DOOM=/path/DOOM.EXE QUAKE=/path/QUAKE.EXE
```

The results go to `$TMPDIR/dbp-hosttest` (or `/tmp/dbp-hosttest`). The test
uses the "normal" CPU core at a fixed 10000 cycles, not the badge's
"simple" core.

## How it works

- DOSBox Pure is an unchanged git submodule in
  `components/dosbox/dosbox-pure`. The submodule follows the libretro copy,
  https://github.com/libretro/dosbox-pure.
- At configure time, `components/dosbox/patch/dbp_patch.cmake` copies it
  to the build folder and makes a few edits there. Each edit must find its
  text exactly once, or the build stops.
- The main edit replaces DOSBox's TLB. Upstream keeps five arrays of 1M
  entries: 20 MiB. The patched TLB has 65536 hashed slots of 24 bytes
  (1.5 MiB in PSRAM). The first 16 MB of linear addresses have 4096 direct
  slots (96 KiB). Their read and write pointers are in internal RAM
  (32 KiB).
- Other edits turn off the 3dfx Voodoo and CHD images. The build leaves
  out the MIDI synths (`midi.cpp`, `nukedsc55.cpp`) and `voodoo.cpp`, and
  links small stubs in their place.
- The 8-bit picture path: DOSBox Pure gives the colour numbers of a
  256-colour picture and its palette. The PPA turns them into RGB565
  through a colour table, on core 1. `components/esp_driver_ppa` is
  ESP-IDF v6.0.2's PPA driver with this 8-bit input added (from
  tanmatsu-descent).
- The emulation runs on core 0. Picture conversion and display run on
  core 1.
- Shared badge code (display, sound, menu, SD log, crash report, profiler)
  comes from [tanmatsu-port-kit](https://github.com/annejan/tanmatsu-port-kit),
  a submodule in `port-kit`.

## Credits

- DOSBox: The DOSBox Team, https://www.dosbox.com.
- DOSBox Pure: Bernhard Schelling,
  https://codeberg.org/schelling/dosbox-pure.
- The libretro API and libretro-common: the libretro team,
  https://www.libretro.com.
- The font Saira of the menu: The Saira Project Authors,
  https://github.com/Omnibus-Type/Saira; its pixels: pax-gfx by Julian
  Scheffers.
- The Tanmatsu, its BSP, launcher and badgelink: badge.team.
- The build scaffold: Nicolai Electronics' tanmatsu-template.
- ESP-IDF and the PPA driver: Espressif Systems.
- The Tanmatsu port: Anne Jan Brouwer.

## Licences

| Part | Licence |
|---|---|
| DOSBox Pure, DOSBox (`components/dosbox/dosbox-pure`) | GPL-2.0-or-later |
| Nuked OPL3 (in DOSBox Pure) | LGPL-2.1-or-later |
| MAME SN76496 and SAA1099 (in DOSBox Pure) | BSD-3-Clause |
| libretro-common (in DOSBox Pure) | MIT |
| stb_vorbis (in DOSBox Pure) | MIT or the Unlicense |
| Port code (`components/dosbox/port`, `components/dosbox/patch`, `main/main.c`, `hosttest/harness*`, `tools`) | GPL-3.0-or-later |
| The app's menu and its tests (`components/dosmenu`, `hosttest/menutest.c`, `hosttest/volumetest.c`, `tools/badgetest/check.py`, `tools/check-page-tail.py`) | MIT |
| PPA driver with 8-bit input (`components/esp_driver_ppa`) | Apache-2.0 |
| tiny386 (`components/t386/tiny386`, with the patch in `components/t386/patches`), in `t386.plg` | BSD-3-Clause |
| tab5-pc (`components/t386/tab5-pc`), in `t386.plg` | MIT |
| SeaBIOS and SeaVGABIOS (`assets/t386/bios.bin`, `vgabios.bin`, from tiny386's release) | LGPL-3.0-only |
| FreeDOS 1.4 Lite (the packed disk, `hda.img.z`, made by `make assets`) | GPL-2.0-or-later, and other free licences for some of its programs |
| tanmatsu-port-kit (`port-kit`) | Per component: GPL-3.0-or-later, MIT, BSD-2-Clause |
| The menu's letters: Saira Regular, by way of pax-gfx (`port-kit/components/tpk_menu/src/tpk_menu_font.c`) | OFL-1.1 and MIT |
| Build files and scripts (`Makefile`s, `CMakeLists.txt` files, `linker.lf`, `hosttest/core.mk`, `hosttest/run_tests.sh`), configuration, metadata, icons | CC0-1.0 |

The app binary also contains ESP-IDF, the badge.team BSP and the
components that the ESP-IDF component manager fetches (see
`dependencies.lock`). They have their own licences, mostly Apache-2.0 and
MIT.

The app as a whole is under the GPL, version 3 or later. DOSBox Pure's
licence (GPL version 2 or later) allows this. `LICENSE` sums up the
licences and has the GPL text. `REUSE.toml` and `LICENSES/` have the
details.

The source of SeaBIOS is at https://github.com/coreboot/seabios, with
tiny386's patch and configuration in its `seabios/` folder. The source of
FreeDOS is at https://www.freedos.org/.

No game data is in this repository or in the app. DOS games and their names
are trademarks of their owners. The owners have nothing to do with this
port.