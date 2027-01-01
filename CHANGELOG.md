# Changelog

## 0.4.3 (revision 8), 2027-01-01

- With a Google Stadia controller each trigger pressed L2 and R2 at once in
  DOSBox Pure, so a game got the keys of both. Now each presses its own. In
  tiny386 the triggers do nothing, as before. Other controllers work as before.
- Built with tanmatsu-port-kit 0.4.3, which has the repair. Still ESP-IDF
  v6.0.2. In the game itself nothing changed: its files, settings and saved
  games stay as they are.

## 0.4.2 (revision 7), 2026-12-31

Boot sector demos in the PC engine, and the launcher's volume.

- **Programs that read the VGA's ports 16 bits at a time no longer hang in the
  PC engine (tiny386).** The boot sector demos `nyan` and `nyan_io` stood still
  on one picture: they wait for the screen that way, and got the same answer
  for ever. A 16-bit access to a device of 8 bits is now two of 8 bits, and one
  of 32 bits is two of 16, as on the bus of a PC. This counts for reading and
  writing, and for every such device: the timer, the interrupt controller, the
  keyboard, the clock, DMA and the Sound Blaster too.
- **The app starts at the volume that you set in the launcher**, for the
  speaker or for headphones, in both engines. A volume that you set in the app
  wins and is kept, also one from 0.4.0 or 0.4.1. Without one those versions
  always started at the loudest.
- When a game in DOSBox Pure stands still for 30 seconds, the badge goes back
  to the launcher. Releases before this one stayed as they were. The PC engine
  has no such check.
- After a crash or a standstill there is a report in `/dosbox/crash.txt` on the
  SD card.
- The README says how to start a boot sector demo.
- tanmatsu-port-kit 0.4.0.

Unchanged: the games, the saves, the FreeDOS PC's disk, the menu's rows and
keys. `t386.plg` belongs with the binary of the same build, as before.

## 0.4.1 (revision 6), 2026-12-30

The port kit at version 0.3.1.

- **A short press of a gamepad's button and a click of the mouse are no
  longer lost in the list of games and in the menu.** A press that began and
  ended while the app read the folder of games or drew a page was gone
  before, and one that was still held then did nothing.
- A gamepad that numbers its twelve buttons in Sony's order, such as a
  Logitech F310 in its D mode, has the right names for its buttons now, in
  the menu and in a game. Every other gamepad is read as before.
- When the app starts with the volume at 0, the speaker's amplifier stays
  off until the volume goes up: no noise of its own in a silent run.
- The licence file that goes with the app names the motion sensor's driver
  bmi270 (Nicolai Electronics and Bosch Sensortec, BSD-3-Clause), which the
  BSP puts into every app.

Unchanged: the games, the saves, the FreeDOS PC, the menu's rows and keys.
`t386.plg` belongs with the binary of the same build, as before.

## 0.4.0 (revision 5), 2026-12-29

A list of games and a menu in a game: the menu of the Mega Drive, Amiga and
Super Nintendo apps, from the port kit.

- **The power button opens a menu in a game.** It went straight back to the
  list of games before. The rows: Back to the game, Options, Other game
  (saves, back to the list), Leave (saves, back to the launcher). The power
  button closes the menu again from every page.
- **Options:** Volume, kept for the next start; DOSBox menu, which opens
  DOSBox Pure's own menu (the tiny386 PC has no such row); Keys, a page that
  says what the badge's keys and a gamepad do.
- **Keys, gamepad or mouse, each alone.** A USB gamepad opens the menu with
  Home, or Select with Start; a USB mouse with a click of its wheel. No key
  of the keyboard is taken from DOS.
- **The game stands still** while the menu shows, and goes on where it was:
  the picture, the music and the game's timers. Measured on a Tanmatsu with
  Wolfenstein 3D: after 183 s in the menu DOSBox Pure ran its 70 frames a
  second again at once; after 122 s the tiny386 PC took its 700 timer
  interrupts a second again at once.
- **The list of games** is the menu's list: Left and Right turn a page, Home
  and End go to the first and last game, a letter goes to the next name that
  begins with it. It still starts at the game of last time and holds 256
  games.
- The app is one page of AppFS smaller (41, was 42): the menu's pages took
  the place of pax-gfx.

Changed habits:

- The power button no longer leaves a game by itself: choose Other game or
  Leave in the menu.
- A gamepad's Home button opens the app's menu, not DOSBox Pure's. A click
  of the left stick (L3) and Fn + Esc still open DOSBox Pure's menu.
- A click of the mouse's wheel opens the menu. It no longer reaches DOS as
  the middle button.

Unchanged: the games in `/dosbox`, the saves in `/dosbox/.saves`, the FreeDOS
PC in `/dosbox/freedos`, DOSBox Pure's options, the last game.

Under the hood: `espressif/usb` 1.7.0 (was 1.6.1). A test build that plays
scripts from the card (`make build TEST=1`, `tools/badgetest`) and a PC test
of every menu page by keys, gamepad and mouse (`make -C hosttest menutest`).

## 0.3.0 (revision 4), 2026-12-15

- A USB gamepad in both engines.
- About 3.6 MB more PSRAM for DOSBox Pure: Quake starts with 16 MB.
- Faster: the VGA status read without double arithmetic, and a second direct
  TLB window where a DPMI host puts its memory.

## 0.2.0 (revision 3), 2026-12-13

- A USB mouse in both engines, and USB keyboards.
- The power button in a game goes back to the list of games. So does Esc in
  DOSBox Pure's start menu.
- The FreeDOS disk has the mouse driver CTMOUSE and loads it at start.
- No crash when DOSBox runs out of PSRAM.

## 0.1.0 (revision 2), 2026-12-12

- DOSBox Pure, and a FreeDOS PC on tiny386 with tab5-pc's translator
  (experimental).
