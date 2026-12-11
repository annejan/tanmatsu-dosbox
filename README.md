# DOSBox for the Tanmatsu

[DOSBox Pure](https://codeberg.org/schelling/dosbox-pure), a DOS PC emulator,
on the [Tanmatsu](https://tanmatsu.cloud) badge (ESP32-P4).

Bring your own DOS games. Put each game in its own folder or `.zip` in
`/dosbox` on the SD card, start DOSBox from the launcher and pick the game
from the list. "DOS prompt (no game)" starts DOS with nothing on C:.

## Status

Work in progress. The ESP32-P4 has no x86 recompiler in DOSBox, so the
emulated PC runs on DOSBox's interpreter: expect real-mode games from the
late 1980s and early 1990s, not Doom.

## Keys

| Badge | DOS |
|---|---|
| Letters, digits, Esc, F1-F6, Tab, Shift, Ctrl, Alt, arrows | the same keys |
| Fn + F1 ... F6 | F7 ... F12 |
| Fn + arrows | Page Up, Page Down, Home, End |
| Fn + Backspace / Fn + Tab | Delete / Insert |
| Fn + right Shift | Caps Lock |
| Fn + P | Pause |
| Fn + Esc | DOSBox Pure's menu and on-screen keyboard |
| Volume keys | volume |
| Power button | save and leave to the launcher |

The logo key works as Fn too.

## Files on the SD card

- `/dosbox/<game>/` or `/dosbox/<game>.zip`: the games.
- `/dosbox/.saves/`: what the games write, as `<game>.pure.zip`. The game's
  own folder or zip is never changed.
- `/dosbox/log.txt`, `/dosbox/stdout.txt`: logs, for bug reports.

## Build

```
git clone --recursive https://github.com/annejan/tanmatsu-dosbox
make build                      # or: make build RELEASE=1
make badgelink                  # once
make install DEVICE=tanmatsu    # into AppFS over badgelink
make run DEVICE=tanmatsu
make install-games GAMES="path/to/keen4 path/to/wolf3d14.zip"
```

DOSBox Pure is an unchanged submodule. At configure time
`components/dosbox/patch/dbp_patch.cmake` copies it into the build folder
and makes a few checked edits there. The main one replaces DOSBox's TLB,
which takes 21.5 MB, with a 1.5 MB hashed one. `hosttest/run_tests.sh` runs
four games on a PC with both the changed and the unchanged core, and checks
that every frame and every sound sample is the same.

## Licences

| Part | Licence |
|---|---|
| DOSBox Pure, DOSBox (`components/dosbox/dosbox-pure`) | GPL-2.0-or-later |
| Port code (`components/dosbox/port`, `components/dosbox/patch`, `main`, `hosttest`) | GPL-3.0-or-later |
| tanmatsu-port-kit (`port-kit`) | per component: MIT, BSD-2-Clause, GPL-3.0-or-later, Unlicense OR CC0-1.0 |
| Build files, metadata, icons | CC0-1.0 |

The app as a whole is GPL-3.0-or-later. `REUSE.toml` and `LICENSES/` have the
details.

No game data is in this repository or in the app. DOS games and their names
are trademarks of their owners.
