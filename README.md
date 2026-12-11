# pico-amiga

An Amiga 500 emulator for the **ClockworkPi PicoCalc** fitted with a **Waveshare ESP32-P4-WIFI6**
module, plus an SDL2 desktop build of the same code for debugging. It shares its frontend and
hardware layer with [emu16](../emu16), the PicoCalc's 16-bit console emulators. The Amiga is a
separate firmware because the Amiga emulators are GPL-2 and emu16 is AGPL-3 (see
`THIRD_PARTY.md`).

**Status:** early but playable. The core is uae4all-rpi (GPL-2) with UAE's C 68000 core. Kickstart
1.3 boots, and games run at a full 50 fps on the P4, with the picture drawn on the second core.
Startups (as in pico-mac) keep a Kickstart, the disks for DF0: and DF1:, a hard disk image (HD0:)
and their own snapshots of the whole machine; disks can be swapped in game.

## Using it

- Put your own Kickstart 1.3 ROM (256 KB) on the SD card in `/picoamiga/roms/` (any name), then pick it in the startup's Kickstart row.
- Put `.adf` disk images under `/roms/amiga/`, and `.hdf` hard disk images too if you want one.
- Kickstart ROMs and most Amiga games are copyrighted, so none are included.

The app opens on the disk list; Esc there gives Settings and Exit. In game, Ctrl+Tab cycles three
input modes, shown under the picture:

| Mode | Arrows | Alt | Ctrl |
|---|---|---|---|
| Joystick (default) | joystick, port 2 | fire | left mouse button |
| Mouse | move the pointer | left button | right button |
| Keyboard | Amiga cursor keys | Amiga Alt | Amiga Ctrl |

Other keys always go to the Amiga keyboard. Frontend hotkeys all use Ctrl: Ctrl-Esc opens the
in-game menu, Ctrl-S / Ctrl-L save and load the "Quick save" snapshot, Ctrl-F8 reboots, and
Ctrl-Shift-Up returns to esp32loader. Settings are kept in `/picoamiga/picoamiga.cfg`.

### Startups

The home screen lists **startups**: named Amigas, each with its Kickstart, the disks in **DF0:**
and **DF1:**, and its own snapshots (as in pico-mac). Open one to start it, start from one of its
snapshots, choose its disks (Backspace ejects; with DF0: empty the Kickstart shows its insert-disk
screen) or its Kickstart (a 256 KB 1.3 ROM, or a 512 KB dump, from `/picoamiga`), rename or delete
it. "Create new startup" makes another. They live in `/picoamiga/startups/`, their snapshots in
`/picoamiga/snapshots/startN/<name>.asf`.

**HD0:** attaches a hard disk image (`.hdf`): a plain one (UAE's usual 32 sectors, 1 head, 2
reserved blocks) or one with a Rigid Disk Block, whose partitions are mounted with their own names.
With DF0: empty the Amiga boots from it; with a disk in DF0: the floppy boots first and the hard
disk is still mounted. Kickstart 1.3 has only the old filesystem (OFS, DOS\0) in ROM, so FFS
partitions don't mount unless a newer Kickstart is used; filesystems stored in the RDB are not
loaded. The image is opened when the Amiga starts, and written to as the Amiga writes.

The in-game menu has Save snapshot / Load snapshot, a line per drive (Enter picks a new ADF,
Backspace ejects; both drives can be changed before resuming), Reset and Quit to home. A swapped
drive is empty for about a second first, so the game notices. A snapshot remembers both drives'
disks and puts them back. The disks in the drives when you quit are saved into the startup, so
e.g. ProTracker comes back with its module disk.

## Install with PicoMultiLoader

Download `pico-amiga-pml-v<version>.zip` from the [latest release](https://github.com/hexadevti/pico-amiga/releases/latest)
and unzip it onto the root of the SD card. It makes the `/picoamiga/` folder with the firmware
(`picoamiga-p4.bin`), `app.ini` and `icon.bmp`, so
[PicoMultiLoader](https://github.com/hexadevti/PicoMultiLoader) shows it on Home with its icon,
under Emulators. Your Kickstart goes in `/picoamiga/roms/` and the disks in `/roms/amiga/`, as above.

To make the zip from a P4 build (`--build-path build-rel-p4`, see Building), run
`python tools/pml-app/package.py <version>`. It writes `build-pml/picoamiga/` and the zip.

## Building

**PicoCalc P4.** Run the VS Code task **P4: Build** or **P4: Build & Upload** (COM9). It uses the
same Arduino-ESP32 3.x install as emu8 and emu16 (`~/.emu6502-p4`).

**Desktop.** You need MSYS2 MinGW32 with SDL2 and CMake. Run the task **desktop: build**, or:

```sh
cmake -G "Unix Makefiles" -S . -B build -DCMAKE_BUILD_TYPE=Debug && make -C build -j8
```

The repo's `sdcard/` folder plays the SD card. The test hooks `AMIGA_ROM`, `AMIGA_HDF`, `AMIGA_SHOT`,
`AMIGA_KEYS` and `AMIGA_SD` work like emu16's `EMU16_*` hooks.

**Browser.** The same code built with Emscripten runs the Amiga in a web page (`web/`, from
pico-mac's web app). You need emsdk on the PATH, then:

```sh
python web/build.py      # -> web/dist
python web/serve.py      # http://localhost:8767/ (COOP/COEP headers, needed for threads)
```

Open 📁 Files, upload a Kickstart 1.3 (`.rom`, 256 KB: it is saved in `picoamiga/roms` under its own name) and
ADFs (`.adz` is unpacked), then open a startup and choose its Kickstart and disks. Files live in the browser's private storage (OPFS);
"Receive from PC" streams them from a desktop through `web/worker/relay.js` when deployed on
Cloudflare (`web/wrangler.jsonc`). On the page: ⌨ an A500 keyboard (Esc, F1-F10, Del, Help, Ctrl,
Alt, the Amiga keys), 🎮 game keys (stick, Fire = Alt, Click = Ctrl), 🖱 a trackpad with L/R buttons
(a two-finger tap is a right click; on a PC, click the picture to lock the mouse), 🕹 joystick /
mouse / keyboard mode (Ctrl+Tab), ☰ the in-game menu (disk swap, snapshots).

## Layout

```
picoamiga/picoamiga.ino   setup()/loop() -> src/frontend/app.cpp
picoamiga/board.h         pins and screen geometry (P4 and desktop)
picoamiga/core.h          the interface the emulator core implements
picoamiga/src/hal/        hal.h, picocalc/ (ESP32-P4), desktop/ (SDL2)
picoamiga/src/frontend/   startups, menus, disk browser, snapshots, settings, game loop
picoamiga/src/amiga/      the Amiga 500: amiga_core.cpp and uae_port.cpp glue, uae4all/ core
web/                      the browser build: build.py, src/hal_web.cpp, shell/ (the page), worker/
```

## License

GPL-2.0-or-later for this project's own code (see `LICENSE`). Third-party parts are listed in
`THIRD_PARTY.md`.
