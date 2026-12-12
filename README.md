# DOSBox for the Tanmatsu

[DOSBox Pure](https://codeberg.org/schelling/dosbox-pure), a DOS PC emulator,
on the [Tanmatsu](https://tanmatsu.cloud) badge of badge.team (ESP32-P4).

Bring your own DOS games. This repository and the app have no games.

## Status

Version 0.1.0. Work in progress, tested on a Tanmatsu. The Konsool is not
supported.

- DOSBox has no x86 recompiler for the ESP32-P4. The emulated PC runs on
  DOSBox's interpreter, with the "simple" CPU core.
- Real-mode games from the late 1980s and early 1990s work best.
- Wolfenstein 3D runs at about 1800 cycles/ms in play.
- The Commander Keen 4 demo runs at 1300 to 2850 cycles/ms.
- DOS runs its full 70 frames a second in these games. The screen can
  show fewer in busy scenes.
- Doom and Quake run only in the host test on a PC. They are not tested on
  the badge.
- There is no mouse and no joystick yet.

Releases: each `v*` tag on GitHub gets the release build,
`dosbox-tanmatsu.bin`.

## What the emulated PC has

- 8 MB of RAM.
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
at most 256 games. "DOS prompt (no game)" starts DOS with an empty C: and DOSBox Pure's start
menu.

What the games write:

- A game in a `.zip`, `.dosz` or disc image: DOSBox Pure writes the changes
  to `/dosbox/.saves/<name>.pure.zip`. It does not change the zip or the
  image.
- A game in a folder, or a single `.exe`, `.com` or `.bat`: the game writes
  into its own folder. Keep a copy of the folder.
- The DOS prompt: `/dosbox/.saves/DOSBox-pure.pure.zip`.

Leave with the power button: then DOSBox Pure writes the save zip. DOSBox
Pure keeps its own files in `/dosbox/.system/`.

Debug builds also write these files in `/dosbox`:

- `log.txt` (and `log-old.txt` from the run before) and `stdout.txt`: the
  logs, for bug reports.
- `profile.bin`: the profile (see below).
- `shot-NN.ppm`: screenshots from an unattended run.
- `autorun-done.txt`: the last unattended run.

## Keys

In the game list:

| Key | Action |
|---|---|
| Up, Down | Select a game |
| Left, Right | One page up or down |
| Enter, any space bar | Start the game |
| Esc, power button | Back to the launcher |

The list starts at the game you chose last time.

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
| Power button | Save, and back to the launcher |

The logo key works as Fn too.

## Install a release

1. Download `dosbox-tanmatsu.bin` from the GitHub releases.
2. Clone this repository and get badgelink once: `make badgelink`.
3. Put the app on the SD card:
   `make install-sd BIN=path/to/dosbox-tanmatsu.bin`.
4. Start DOSBox from the launcher.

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
```

`make install-games` copies each folder to `/sd/dosbox/<folder name>/` and
each file to `/sd/dosbox/`. Paths with spaces do not work.

The release build has no log, no stall detector, no unattended runs, no
profiler and no screenshots. A crash in it still goes back to the
launcher. Do not use esptool or `idf.py flash` on the badge's serial port.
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
  to `f12`.

The app renames the file to `autorun-done.txt` before the game starts. Thus
a crash does not start the same run again. The lines after line 2 can have
at most 2047 bytes.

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
- Shared badge code (display, sound, SD log, crash report, profiler) comes
  from [tanmatsu-port-kit](https://github.com/annejan/tanmatsu-port-kit),
  a submodule in `port-kit`.

## Credits

- DOSBox: The DOSBox Team, https://www.dosbox.com.
- DOSBox Pure: Bernhard Schelling,
  https://codeberg.org/schelling/dosbox-pure.
- The libretro API and libretro-common: the libretro team,
  https://www.libretro.com.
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
| PPA driver with 8-bit input (`components/esp_driver_ppa`) | Apache-2.0 |
| tanmatsu-port-kit (`port-kit`) | Per component: GPL-3.0-or-later, MIT, BSD-2-Clause |
| Build files and scripts (`Makefile`s, `CMakeLists.txt` files, `linker.lf`, `hosttest/core.mk`, `hosttest/run_tests.sh`), configuration, metadata, icons | CC0-1.0 |

The app binary also contains ESP-IDF, the badge.team BSP and the
components that the ESP-IDF component manager fetches (see
`dependencies.lock`). They have their own licences, mostly Apache-2.0 and
MIT.

The app as a whole is under the GPL, version 3 or later. DOSBox Pure's
licence (GPL version 2 or later) allows this. `LICENSE` sums up the
licences and has the GPL text. `REUSE.toml` and `LICENSES/` have the
details.

No game data is in this repository or in the app. DOS games and their names
are trademarks of their owners. The owners have nothing to do with this
port.