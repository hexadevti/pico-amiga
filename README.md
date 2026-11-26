# pico-amiga

An Amiga 500 emulator for the **ClockworkPi PicoCalc** fitted with a **Waveshare ESP32-P4-WIFI6**
module, plus an SDL2 desktop build of the same code for debugging. It shares its frontend and
hardware layer with [emu16](../emu16), the PicoCalc's 16-bit console emulators. The Amiga is a
separate firmware because the Amiga emulators are GPL-2 and emu16 is AGPL-3 (see
`THIRD_PARTY.md`).

**Status:** early but playable. The core is uae4all-rpi (GPL-2) with UAE's C 68000 core. Kickstart
1.3 boots, and games run at a full 50 fps on the P4, with the picture drawn on the second core.
Disks can be swapped in game, and save states cover the whole machine.

## Using it

- Put your own Kickstart 1.3 ROM (256 KB) on the SD card at `/picoamiga/kick13.rom`.
- Put `.adf` disk images under `/roms/amiga/`.
- Kickstart ROMs and most Amiga games are copyrighted, so none are included.

The app opens on the disk list; Esc there gives Settings and Exit. In game, Ctrl+Tab cycles three
input modes, shown under the picture:

| Mode | Arrows | Alt | Ctrl |
|---|---|---|---|
| Joystick (default) | joystick, port 2 | fire | left mouse button |
| Mouse | move the pointer | left button | right button |
| Keyboard | Amiga cursor keys | Amiga Alt | Amiga Ctrl |

Other keys always go to the Amiga keyboard. Frontend hotkeys all use Ctrl: Ctrl-Esc opens the
in-game menu, Ctrl-S / Ctrl-L save and load a state, Ctrl-F8 reboots, and Ctrl-Shift-Up returns
to esp32loader. Settings are kept in `/picoamiga/picoamiga.cfg` and save
states in `/picoamiga/states/`.

The in-game menu has a line per drive, **DF0:** (internal) and **DF1:** (external), showing the
disk in it. Enter picks a new ADF for that drive, Backspace ejects it; both drives can be changed
before resuming. A swapped drive is empty for about a second first, so the game notices. A save
state remembers both drives' disks and puts them back on load; the state file is named after the
disk the game was started from. The disks left in DF0: and DF1: are also remembered per game
(`/picoamiga/states/<game>.dsk`) and go back in the next time that game starts, e.g. ProTracker with
its module disk. The Amiga boots from the remembered DF0: disk; eject DF0: to boot the one picked
in the browser next time.

## Building

**PicoCalc P4.** Run the VS Code task **P4: Build** or **P4: Build & Upload** (COM9). It uses the
same Arduino-ESP32 3.x install as emu8 and emu16 (`~/.emu6502-p4`).

**Desktop.** You need MSYS2 MinGW32 with SDL2 and CMake. Run the task **desktop: build**, or:

```sh
cmake -G "Unix Makefiles" -S . -B build -DCMAKE_BUILD_TYPE=Debug && make -C build -j8
```

The repo's `sdcard/` folder plays the SD card. The test hooks `AMIGA_ROM`, `AMIGA_SHOT`,
`AMIGA_KEYS` and `AMIGA_SD` work like emu16's `EMU16_*` hooks.

## Layout

```
picoamiga/picoamiga.ino   setup()/loop() -> src/frontend/app.cpp
picoamiga/board.h         pins and screen geometry (P4 and desktop)
picoamiga/core.h          the interface the emulator core implements
picoamiga/src/hal/        hal.h, picocalc/ (ESP32-P4), desktop/ (SDL2)
picoamiga/src/frontend/   menus, disk browser, settings, game loop
picoamiga/src/amiga/      the Amiga 500: amiga_core.cpp and uae_port.cpp glue, uae4all/ core
```

## License

GPL-2.0-or-later for this project's own code (see `LICENSE`). Third-party parts are listed in
`THIRD_PARTY.md`.
