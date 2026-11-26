# pico-amiga: notes for Claude

An Amiga 500 emulator for the **ClockworkPi PicoCalc** fitted with a **Waveshare ESP32-P4-WIFI6**
module, plus an SDL2 desktop build of the same code for debugging. The user (GitHub: hexadevti)
also owns **emu16** (`C:\Users\lucia\repos\emu16`: Mega Drive + PC Engine on the same hardware)
and **emu8** (8-bit systems). pico-amiga was split off from emu16 on 2026-10-17.

## Why this is a separate repo

emu16 is AGPL-3, because its Mega Drive core (Gwenesis) is AGPL-3. The UAE-family Amiga
emulators are GPL-2, and **GPL-2-only code cannot be shipped in one binary with (A)GPL-3 code**.
So the Amiga is its own firmware, started from the esp32loader menu like emu16.

- This project's own files (frontend, HAL, glue) are **GPL-2.0-or-later**. The user wrote them
  for emu16 and can relicense them here.
- `LICENSE` holds the GPL-2 text.
- Never copy anything from emu16's `src/md/`, `src/sound/` or `src/cpu/` into this repo. Those
  files are Gwenesis-derived (AGPL) or non-commercial. Only emu16's own frontend/HAL code is OK.
- Record every change to third-party code in `THIRD_PARTY.md`, as GPL-2 section 2a asks.

## State right now

- First commit `de37035` (2026-10-18): everything up to the underrun meter.
- **Core: uae4all-rpi** (GPL-2), vendored in `picoamiga/src/amiga/uae4all/` with UAE's C 68000
  core. Step 1 is done; THIRD_PARTY.md lists every patch.
- **Step 2 is done on the desktop** (2026-10-17):
  - Kickstart 1.3 boots to the hand screen.
  - Turrican, Lemmings, Giana Sisters and Speedball 2 boot (they're cracked dumps with intros).
  - All of them run at real time, paced by audio.
- **Step 3, first P4 measurement** (2026-10-18, before the frameskip fix): 49 fps emulated,
  11 drawn, auto skip stuck at 3, cpu 79%. The emulation keeps real time. The frontend's skip
  only skipped the screen copy, while uae4all still rendered every frame; `uae_port_render_next`
  now makes skipped frames skip rendering too.
  - Second measurement (2026-10-18): 50 fps, 25 drawn, skip 1, cpu 64%, both on Auto and on
    "1 of 2". Estimate: a drawn frame costs ~16-17 ms, a skipped one ~9 ms, out of 20 ms.
  - Auto frameskip (`app.cpp`) now times drawn and skipped frames separately and takes the
    lowest skip predicted to stay under 88%, one step per second. The old rule (only step down
    under 60% average) stuck at skip 1.
  - Third measurement: 50 fps, 40 drawn, skip 0, cpu 80%. It flapped between skip 0 and 1,
    because a drawn frame costs ~89% (17.7 ms). Now it steps up over 97% and down under 92%.
    Confirmed on the device: 50 fps, 50 drawn, skip 0, sound clean. **Step 3 passed.**
    Headroom is thin (~2 ms a frame); rendering on core 0 is the fix if heavier games stutter.
  - ProTracker 3.15 (hires) on the device: the tempo oscillated (2026-10-18). Suspected cause:
    auto skip flapping 0 <-> 1. At skip 1 the skipped frame absorbs the wait for core 0, so
    load(0) looks cheap. A step down undone within 3 s now holds that level for 8 s, doubling up
    to 64 s. Not yet confirmed on the device; fixed "1 of 2" is the control test.
- **Audio** (2026-10-18): Paula is sampled at 44.1 kHz and run through the A500 output filters
  in `uae_port.cpp` (one-pole RC at ~4.4 kHz, plus the 2-pole LED filter at ~3.3 kHz while the
  power LED is lit). At 22050 Hz with no filter, the QA Audit sound test was noisy: images at
  6-10 kHz only ~25 dB down. Now they're ~40 dB down. Volume still uses upstream's rough
  shift table (EXACT_AUDIO is off); fades are steppy but not noisy.
  - On the PicoCalc the same test still sounded noisy, but the cause was **audio underrun**: it
    ran at only 36 fps (cpu 95%). The test screen is hires, so a frame costs ~2x a Turrican
    frame, ~60% of it drawing. Even a skipped frame cost about a full Turrican frame, so
    frameskip alone couldn't fix it. **Any noise that appears only on the device: check the fps
    first.**
- **Drawing on core 0** (2026-10-18):
  - At the vsync ending a drawn frame, `drawing.cpp` snapshots what the drawing reads and starts
    `finish_drawing_frame` on the HAL worker (`hal_worker_run`, priority 3 on core 0).
  - The next vsync waits for it (`uae_port_draw_finish`) and submits the picture, one frame
    late.
  - The snapshot: `line_data` swaps between two buffers, `line_decisions` is copied, and the
    `curr_*` change sets are double-buffered upstream. Details are in THIRD_PARTY.md.
  - Core 1 now pays only for the CPU and chipset, plus any wait for the drawing. The cpu meter
    counts that wait.
  - `hal_worker_*` is new in `hal.h` and both HALs; emu16 doesn't have it.
  - First device run (QA sound test): 49 fps, image OK, sound better but still noisy.
  - Follow-ups:
    - The P4 audio queue grew from 8x128 (23 ms) to 16x128 (46 ms). At 23 ms it was barely one
      frame of samples (882), so any late frame underran.
    - The FPS meter now ends with `dD wW`: the worker's ms per drawn frame, and core 1's ms
      per frame waiting for it. This comes from the new optional `EmuCore::perfText`.
    - The worker draws straight into the HAL back buffer (`gfx_mem` is repointed at each drawn
      frame), instead of copying 150 KB to it afterwards.
    - The meter shows `und N`: how many times the sound ran dry in the last second.
      `hal_audio_underruns()` is new in `hal.h`; the P4 counts I2S `on_send_q_ovf` events (one
      per starved 2.9 ms DMA buffer).
  - Device result after both: the QA sound test sounds "good enough" (user, 2026-10-18).
  - Next if still slow: speed up the hires path; hot data in internal RAM.
- **Disk swap and save states** (2026-10-18):
  - `EmuCore::insertDisk(drive, path)` ("" ejects) and `diskPath(drive)` are new and optional.
    The in-game menu shows a "DFn:  <disk>" line per drive: Enter opens the disk browser,
    Backspace ejects, and the menu stays open so both drives can be changed.
    The Amiga sets `changed_df[n]`/`real_changed_df[n]`, and uae4all's `DISK_check_change` ejects,
    waits ~1 s and inserts. DF1: is always connected (uae4all's `NUM_DRIVES` is 2), empty by
    default. Swap confirmed on the device (DF0:); DF1:/eject desktop-tested only.
  - The per-game `.dsk`/`.st0` files are gone: the startups below replaced them (2026-11-26).
  - Save/load use uae4all's ASF format through the frontend's open `FILE*` (patches in
    THIRD_PARTY.md). ~1 MB per state (chip RAM is stored uncompressed). The DSK chunk keeps the
    inserted ADF's path, so loading puts that disk back. Tested: Turrican, Lemmings intro.
- **Startups** (2026-11-26, pico-mac's design; the user asked for "the same options as pico-mac"):
  - `src/frontend/startups.cpp`: named Amigas in `/picoamiga/startups/startN.cfg` (name,
    kickstart (relative to the card), df0, df1 (full paths, "" = empty), snapdir). The active
    one mirrors `g_settings.kickstart/df0/df1`, and every `settingsSave()` writes it back. A card
    with none gets "Amiga 500" (no disks).
  - Home menu (`app.cpp home()`): Files (web), the startups, Create new startup, Settings, Back
    to the loader (P4) / Quit (desktop). Startup screen: Start the Amiga, Snapshots, DF0:, DF1:
    (Enter: choose / eject, Bs ejects), Kickstart (browses `/picoamiga`, 256/512 KB only), Rename,
    Delete (when there are 2+).
  - In-game menu: Resume, Save snapshot, Load snapshot, DF0:, DF1:, Reset, the settings, Quit to
    home. The drives at menu close and at quit are written back to the startup (a disk 2 left in
    DF0: boots next time, as the user wanted on 2026-10-18).
  - Snapshots: `<snapdir>/<name>.asf` (plain ASF), newest first by mtime. Ctrl-S/Ctrl-L use the
    one named "Quick save". Starting from one: `loadRom` + one `runFrame(false)` (the pending
    reset) + `loadState`.
  - DF0: may be empty: `amiga_loadRom("")` leaves `-df0` out, so the Kickstart shows the hand.
  - uae4all loads the Kickstart once (`real_main`); starting a startup with another one calls
    `hal_reboot()` (web: page reload) and the user starts it again.
  - `ui::editText` and `BrowseOpts` (title, accept, exts, startDir) ported from pico-mac.
  - Desktop-tested with key scripts (home, DF0: pick, boot, save snapshot, start from it). Not
    yet tried on the device or in a real browser by the user.
- **Web build** (2026-11-26, ported from pico-mac's `web/`):
  - `web/build.py` (emsdk) builds the sketch + `web/src/hal_web.cpp` into `web/dist`
    (`createPicoAmiga`, PROXY_TO_PTHREAD, WASMFS with OPFS at `/sdcard`); uae4all's files compile
    with `-std=c++14 -Wno-register -w`. `python web/serve.py` serves it on port **8767** (pico-mac
    uses 8766; OPFS is per origin).
  - `hal_worker_run` runs inline on the web (no second core). `hal_video_submit` also hands the
    frame to the page (`hal_web_pc_frame`), which shows it in a box of its shape.
  - The web shows the whole PAL screen at hires width, 640x256 (user, 2026-11-26: "native
    resolution", then "hires in 640 too"): uae4all draws `PICOAMIGA_GFX_W/H` from raster line 44
    (`uae_port.h`); with `PICOAMIGA_HIRES` its line renderers write two pixels per lores position
    (lores doubled, hires as it is). The HAL frame is `VIDEO_W` x `VIDEO_H` (`board.h`); the
    panel / menu backdrop get its middle 240 lines halved to 320 (`halveFrame`, `hal_web.cpp`).
    The page shows 640 wide pictures at the 320x256 shape. Checked on the desktop with a
    temporary dump (Workbench at line 44, the QA disk's 80-column shell, ProTracker).
  - uae4all's LED / drive-track markers are not drawn, on any build (user, 2026-11-26).
  - Touches are relative (`hal_web_mouse`, bit0 left, bit1 right), added to the core's mouse in
    every input mode (`app.cpp`, under `EMU_WEB`).
  - A real mouse isn't captured (no pointer lock, user 2026-11-26): the page sends where it is
    over the picture (`web_mouse_at` -> `hal_web_mouse_at` -> `EmuCore::mouseTarget`), and the
    host cursor is hidden there. `uae_port_mouse_target` steers sprite 0 (where custom.cpp saw it
    drawn) to that point: counts = (gap - ratio * counts in flight) / ratio, lag 1 frame, at most
    40 a frame, the ratio (pixels per count) learnt and biased high, since acceleration makes it
    nonlinear (ProTracker: 5 counts -> 3 px, 20 -> 5, 80 -> 55). No sprite 0 shown: the
    position's moves go as plain relative counts. Desktop-tested in ProTracker with a scripted
    target (jumps settle in 3-4 frames); not yet tried by the user in a browser.
  - `VISIBLE_LEFT_BORDER` is 73 (was 72): ProTracker's left edge was a dark column (2026-11-26).
  - `MAX_WORDS_PER_LINE` is 64 (was 40): a hires line's 21st long per plane overwrote the next
    plane's first one, a wrong-coloured 16 px strip at the left of ProTracker 3.15 (2026-11-26).
  - New key codes `KEY_LAMIGA`/`KEY_RAMIGA` (0xA6/0xA7, `hal.h`) -> AK_LAMI/AK_RAMI; SDL maps
    the GUI keys to them. The page's ⌨ is an A500 layout; 🎮 has Fire (Alt) and Click (Ctrl);
    🕹 sends Ctrl+Tab.
  - The page saves a 256/512 KB `.rom`/`.bin` in `picoamiga/roms` under its own name and gunzips
    `.adz` to `.adf`. The Kickstart screen (`chooseKick`, `app.cpp`) lists `picoamiga/roms`,
    `picoamiga` and `roms/amiga` with the exec version read from the header; confirmed on the
    user's iPhone (2026-11-26).
  - The disk browser and home menu show a "Files" entry on the web (`hal_web_files`).
  - Deployed with `npx wrangler deploy` (in `web/`) to https://pico-amiga.lucianobf.workers.dev
    (`web/worker/relay.js` serves `dist` and the receive-from-PC relay).
  - Not yet tested in a real browser by the user.
- **Hard disks (HDF)** (2026-11-26, user: "allow use hdf files to attach HD"):
  - `uae4all/hardfile.cpp`: uaehf.device, the filesystem boot ROM (`include/filesys_bootrom.h`)
    and the autoconfig card, cut down from uae4all2 (GPL-2; THIRD_PARTY.md). `USE_AUTOCONFIG` is
    now on (`uae_port.h`); with no image attached nothing is mapped at $E80000.
  - Plain images (32 secs, 1 head, 2 reserved) and RDB images (each PART mounted with its
    geometry, name, DosType). KS 1.3 has only OFS in ROM: FFS partitions don't mount there; RDB
    LSEG filesystems are not loaded.
  - `g_settings.hdf` (full path), `hdf=` in the startup, "HD0:" on the startup screen (Enter:
    choose / remove, Bs removes). `amiga_loadRom` calls `hardfile_attach` before the reset, so a
    change counts at the next start. `AMIGA_HDF=<hdf>` is the desktop test hook. The web's
    Files page takes `.hdf` into `roms/amiga`.
  - The board address is in the EXPA save state chunk; restored states find the disk.
  - Desktop-tested (2026-11-26) with generated 1 MB OFS images, plain and RDB: boot from HD0:
    with DF0: empty, s/startup-sequence read, a 68000 test program writing a file, a snapshot
    loaded and the disk still working, Giana still booting from DF0: with an HDF attached. Not
    yet tried on the device or with a real Workbench HDF.
- **The glue:**
  - `amiga_core.cpp` (EmuCore) calls `real_main` once, then `m68k_go(1)` once per frame.
  - `uae_port.cpp` replaces upstream's libretro video/sound/gui files.
  - `uae_port.h` holds the build configuration and is included by `sysconfig.h`.
- **Input:** three modes, cycled with Ctrl+Tab and shown under the picture.
  - Joystick (default): the arrows drive the joystick in port 2, Alt is fire, Ctrl is the left
    mouse button.
  - Mouse: the arrows move the pointer (speeding up while held), Alt is left, Ctrl is right.
  - Keyboard: every key goes to the Amiga (`uae_port_key` maps PicoCalc characters to raw
    keycodes and adds a synthetic Shift for shifted characters).
  - In every mode, keys other than the arrows, Alt and Ctrl go to the Amiga keyboard.
  - Every frontend hotkey needs Ctrl (Ctrl-Esc menu, Ctrl+Tab mode, Ctrl-S/L quick snapshot, Ctrl+PgUp
    loader, Ctrl+F8 reboot). Verified on the desktop: typing (Lemmings trainer), pointer
    (ProTracker 2.3).
- **ROMs:** a 256 KB Kickstart is required (chosen per startup from `/picoamiga/roms`; the old default
  `/picoamiga/kick13.rom` still works, chosen per
  startup); a 512 KB doubled dump also works.
- Test ADFs come from `~/Downloads/a500a-games-all/` and are copied into `sdcard/roms/amiga/`.
- The frontend and HAL are copied from emu16 at commit `6c5c5bc`, renamed to picoamiga:
  - in-game menu, settings, FPS meter, disk browser; the home menu is now pico-mac's startups;
  - the lost-key recovery (`KEY_RELEASE_ALL`).
- Fixes to shared files (`src/hal/*`, `src/frontend/*`) should be ported both ways by hand
  between emu16 and here.

## Next steps (agreed plan)

1. **DONE 2026-10-17: uae4all-rpi with UAE's own C 68000 core**, vendored pristine in
   `picoamiga/src/amiga/uae4all/`. Why, and why FAME, Cyclone, PUAE and Moira were rejected:
   `THIRD_PARTY.md`. Step 2 wired it in. The original brief follows. The licence header of every source file in the candidates was read. The
   repo is GPL-2, so GPL-2-only is fine, but **no GPL-3-only or non-commercial code**.
   - Candidates, fastest first:
     - **uae4all2 / UAE4ALL**, the handheld UAE fork. It used a hand-written asm 68000 on ARM,
       so it needs its C CPU core (e.g. a FAME/C or a gencpu-generated core).
     - **PUAE** (libretro-uae): more accurate, but heavy.
     - **E-UAE**.
     - **Omega / minimig-style** cores if any are in C.
   - Also note: **Moira** (MIT, vAmiga's 68000 core) and **Musashi** (upstream, MIT) are
     possible CPU cores.
   - Vendor the chosen core under `picoamiga/src/amiga/<name>/`, with its licence file, and add a
     row to `THIRD_PARTY.md`.
2. **Desktop first:**
   - boot Kickstart 1.3 to the insert-disk ("hand") screen;
   - then boot ADF games;
   - debug with `AMIGA_ROM`, `AMIGA_SHOT` and `AMIGA_KEYS`.
3. **Measure on the P4 early, before any frontend polish.**
   - Target: 50 fps PAL with a typical game.
   - If it's too slow:
     - move bitplane rendering to core 0, where only the video push task runs today;
     - use a line-based (not cycle-exact) chipset;
     - put hot data in internal RAM with `hal_alloc_fast`;
     - use frameskip.
   - If it's still far off, stop and report back to the user.
4. **Frontend for a computer.** Extend `core.h` with:
   - **key events** passed to the core, e.g. `void (*keyEvent)(uint8_t code, bool down)`, mapping
     PicoCalc codes to Amiga raw keycodes;
   - **mouse**: a toggle (planned: Ctrl+Tab cycling Joystick / Mouse / Keyboard) that turns the
     arrows into mouse movement, with Alt = left and Ctrl = right button. The PicoCalc has no mouse;
   - **joystick** in port 2: the pad bitmask as now;
   - **disk swap**: an in-game menu item to change DF0: (done);
   - **save states** for the full machine (done).
5. Update README.md (status, keys) as features land.

**Scope:** A500, OCS, Kickstart 1.3, 512 KB chip + 512 KB slow RAM, PAL, ADF, DF0: (DF1:
optional). HDF hard disks (OFS on KS 1.3). Out of
scope: AGA/A1200, WHDLoad, IPF.

## Amiga facts to design around

- **CPU:** 68000 at 7.09 MHz (PAL). **Chip RAM** is shared by the CPU, Copper, Blitter and
  display DMA, and many games depend on that timing.
- **Video:**
  - Low-res is 320 wide, high-res 640.
  - PAL is 256 lines, or 512 interlaced; the overscan area is bigger.
  - Up to 6 bitplanes; EHB and HAM6 modes.
  - The screen is **320x240** (`SCREEN_W/H` in `board.h`). The plan:
    - crop PAL 256 lines to 240, with an adjustable vertical offset;
    - halve hires horizontally (average or drop pixels);
    - show one field of interlace.
- **Audio:** Paula, 4 channels of 8-bit DMA. The HAL takes mono s16 at any rate and resamples to
  44.1 kHz; `hal_audio_write` blocks and so paces the emulation.
- **Kickstart:**
  - Users supply their own ROM; it's copyrighted (Cloanto). The path is `/picoamiga/kick13.rom`,
    256 KB.
  - Never commit Kickstart ROMs or ADFs. `sdcard/` is gitignored.
  - The free AROS ROM is a possible fallback, with lower compatibility.
- **ADF:** 901120 bytes. Multi-disk games need swapping.

## Hardware and HAL facts (learned in emu16)

### HAL API
`picoamiga/src/hal/hal.h`:
- **Memory:** `hal_alloc_big` (PSRAM, zeroed), `hal_alloc_fast` (internal RAM if it fits).
- **Video:** `hal_video_back`/`hal_video_submit`, a double-buffered 320x240 RGB565 frame. A
  video task on core 0 pushes it to the SPI panel, about 14 ms per frame at 80 MHz.
- **Audio:** `hal_audio_start(rate)`/`hal_audio_write`.
- **Input:** `hal_key_poll` returns PicoCalc key codes.
  - States: PRESSED=1, HELD=2, RELEASED=3.
  - `KEY_RELEASE_ALL` (0x00, RELEASED) means an event may have been lost, so treat all keys as up.

### Core interface
`picoamiga/core.h`, `EmuCore`:
- Fields: name, shortName (the `/roms/<shortName>` folder), romExts.
- Functions: init, loadRom, reset, runFrame(draw), setInput, frameRate, saveState, loadState,
  shutdown.
- Registered in `kCores[]` in `src/frontend/app.cpp`.

### P4 specifics
- **CPU:** dual-core RISC-V at 360 MHz, no JIT, 32 MB PSRAM.
- **Cores:** the emulator runs in the Arduino loop task on core 1, with a 32 KB stack
  (`picoamiga.ino`). Keyboard polling and the video push run on core 0.
- **Keyboard:** an STM32 at I2C 0x1F, 10 kHz.
  - Selecting FIFO register 0x09 dequeues an event, so a failed read loses it. That's why
    `KEY_RELEASE_ALL` exists.
  - It's polled every 10 ms from a task.
- **Audio:** I2S PDM with `auto_clear`. If the emulation hangs you get silence; if music keeps
  playing, frames are still running.
- **`char` is unsigned** on the P4. The desktop build passes `-funsigned-char` to match.
  `-DEMU_M32=ON` builds 32-bit like the P4's ILP32.
- **Upload port:** COM9.

## Builds

**P4.** VS Code task **P4: Build** / **P4: Build & Upload**, or from bash:

```sh
export ARDUINO_DIRECTORIES_DATA=~/.emu6502-p4/data ARDUINO_DIRECTORIES_USER=~/.emu6502-p4/user
arduino-cli compile --fqbn esp32:esp32:esp32p4:PSRAM=enabled,FlashSize=16M,ChipVariant=postv3,PartitionScheme=huge_app,DebugLevel=error \
  --build-property compiler.optimization_flags=-O2 \
  --build-property compiler.cpp.extra_flags=-DBOARD_PICOCALC_P4 \
  --build-path ~/.picoamiga-p4-build picoamiga
arduino-cli upload -p COM9 --fqbn <same fqbn> --input-dir ~/.picoamiga-p4-build picoamiga
```

**Desktop.** MSYS2 MinGW32. Run it from the repo dir; a login shell starts in `$HOME`, so `cd`
inside the `-lc`:

```sh
MSYSTEM=MINGW32 /c/msys64/usr/bin/bash.exe -lc "cd /c/Users/lucia/repos/pico-amiga && cmake -G 'Unix Makefiles' -S . -B build -DCMAKE_BUILD_TYPE=Debug && make -C build -j8"
```

**Test hooks** (desktop):
- `AMIGA_ROM=<adf>` boots straight into a disk, with no startup (`AMIGA_DF1=<adf>` adds one in
  DF1:). Snapshots then go to `/picoamiga/snapshots/default`. Use **forward slashes**.
- `AMIGA_SHOT=N` saves `sdcard/shot.bmp` after N game frames and quits. It only counts game frames,
  so it never fires in menus.
- `AMIGA_KEYS=` plays a comma-separated key script: `up`, `enter`, `esc`, `f5`, `pgup`, `ctrl`,
  `alt`, `tab`, `shift`, single chars, chords like `ctrl+esc`, `key*NNN` to hold a key NNN ms
  (e.g. `right*1500`), `wNNN` to wait NNN ms, `shot` to save `shotN.bmp`, and `quit`. A key tap
  is held 80 ms.
- `AMIGA_SD=<dir>` uses another SD folder.
- `AMIGA_HDF=<hdf>` attaches a hard disk image (with `AMIGA_ROM`; `AMIGA_ROM=` boots it with DF0:
  empty).
- `AMIGA_WAV=<file>` dumps the core's audio as raw mono s16 at 44.1 kHz, for offline analysis.

`sdcard/roms/amiga/blank.adf` (all zeros) exists locally for smoke tests.

## Conventions

- Match the existing code style: a `// file.cpp -- what it is` header and dense comments that
  explain *why*. C++17 for glue, C for vendored cores.
- Commit only when the user asks. Commit messages end with the Co-Authored-By line from the
  session's instructions.
- The user tests on the real PicoCalc. Desktop runs can't reproduce P4-only issues (timing, I2C,
  memory), so ask for on-device results when it matters.
