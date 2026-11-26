# Third-party code in pico-amiga

pico-amiga is distributed under the GNU General Public License, version 2 or (at your option) any
later version (see `LICENSE`). The emulator core, once added, may be GPL-2 only; the firmware as a
whole is then GPL-2.

| Component | Path | Origin | License / terms |
|---|---|---|---|
| UI bitmap fonts | `picoamiga/src/frontend/fonts/uifont.h` | X11 misc-fixed 6x10 / 7x13 (via FabGL, via emu8) | Public domain |
| Frontend, HAL, P4 display/keyboard/audio bring-up | `picoamiga/src/frontend/`, `picoamiga/src/hal/` | emu16 / emu8 | Same author as pico-amiga |
| Amiga 500 emulator core (UAE4ALL), with UAE's own C 68000 core | `picoamiga/src/amiga/uae4all/` | [Chips-fr/uae4all-rpi](https://github.com/Chips-fr/uae4all-rpi) @ `ae7eb74cfbe726a45f5b791484948676dcba1aef` (2022-07-10); UAE by Bernd Schmidt, Toni Wilen et al.; UAE4ALL by Chui; RPi/libretro port by Chips | GPL-2 (`uae4all/COPYING`, statement in `uae4all/docs/README.UAE`) |
| Hard disk (HDF) support: uaehf.device, the filesystem boot ROM and autoconfig card | `picoamiga/src/amiga/uae4all/hardfile.cpp`, `include/filesys_bootrom.h` | [lubomyr/uae4all2](https://github.com/lubomyr/uae4all2) @ `fa7fbd1e0dcb73fb09c9c93bedaa6fe5a4ae2e9b` (2016-04-19): `hardfile.cpp`, `filesys.cpp`, `expansion.cpp`, `filesys_bootrom.cpp`; UAE by Bernd Schmidt, Ed Hanway, Stefan Reinauer, Brian King | GPL-2 (uae4all2 `copying`) |

## Core selection (2026-10-17)

Every source file of each candidate was checked for its licence header.

- **uae4all-rpi: chosen.** It is a lean A500/OCS/Kickstart 1.3 UAE fork, built for low-end CPUs
  (full speed on a Raspberry Pi Zero and on the GP2X/Dingoo class of hardware). All its UAE files are
  GPL-2. A few files have no header (`savedisk.*`, `save_icon.h`, generated tables), and they are
  covered by the project-wide GPL statement in `docs/README.UAE`.
- **FAME / FAME/C 68000, which uae4all uses by default: excluded.**
  - `fame.h` gives no licence and points to `FAME.HTML`, which is not in the repo.
  - Archived descriptions of FAME's terms allow only *unmodified* redistribution with its docs.
  - The C version is "based on FAMEC by Stephane Dallongueville", whose terms are unknown.
  - Its GPL compatibility can't be shown.
- **Cyclone 68000: excluded.** Its header says "free for non-commercial use", and it is ARM
  assembly anyway.
- **The 68000 core used instead is UAE's own** gencpu-generated C core (`m68k/uae/`), which is GPL.
  uae4all keeps it as its non-FAME build option. A test compile on 2026-10-17 showed that the CPU
  files still build; the only errors came from the libretro port's Windows-incompatible
  `SDL_thread.h` shim, which is not vendored.
  - If it turns out to be too slow, the fallback is **Musashi** (MIT, `kstenerud/Musashi`). It
    would sit behind uae4all's `m68k/m68k_intrf.h` CPU abstraction. Only its 68000 files would be
    taken, not `softfloat/`.
- **Rejected for speed, not licence:**
  - **PUAE** (libretro-uae): GPL-2, but a cycle-exact WinUAE derivative of 312 C files.
  - **E-UAE**: the same lineage.
  - **Moira** (MIT): cycle-exact, needs C++20, and was built for vAmiga's accuracy goals.
  - A 360 MHz RISC-V with no JIT can't afford a cycle-exact core.

## Changes to uae4all-rpi

The vendored copy is upstream `src/`. These files were left out:

- `lib7z/`: LZMA archive support, not needed.
- `menu/` and `vkbd/`: upstream's own UI; pico-amiga has its own frontend.
- `m68k/fame/` and `m68k/cyclone/`: licence, see above.
- `dingoo.cpp`, `raspbgfx.cpp`, `sdlgfx.cpp`, `od-joy.cpp`, `sound.cpp`: platform glue.
- `sound_sdl_new.cpp`: platform glue, and its licence is not stated ("(c) notaz").
- `m68k/uae/cpuemu1.cpp` to `cpuemu8.cpp`: dead stubs that include a missing `cpuemu.c`. No upstream
  Makefile uses them.

Also added:

- `COPYING`: the GPL-2 text.
- `docs/`: upstream's `docs/README` (renamed `README.UAE`), `docs/CREDITS`, `readme.txt` and
  `README.md`.

Files are otherwise unmodified as of import. List every later change below, with its date.

### 2026-10-17: port to pico-amiga (step 2, desktop boot)

- **Removed** upstream's libretro glue: `gui.cpp`, `retrogfx.cpp`, `sound_retro.cpp`, and
  `m68k/m68k_cmn_intrf.cpp` (the FAME/Cyclone run loop). `picoamiga/src/amiga/uae_port.cpp`
  replaces the first three, partly based on them.
- **Include paths:** every `#include "x.h"` in 34 files was rewritten to a path relative to the
  including file (e.g. `"include/sysdeps.h"`, `"../../sysconfig.h"`). Arduino gives no `-I` for
  sketch subfolders. Includes under dead `#ifdef`s (SDL.h, fame.h, kos.h, ...) were left alone.
- `sysconfig.h`: includes `../uae_port.h` (pico-amiga's build configuration) first.
- `include/debug_uae4all.h`: includes `../../uae_port.h` instead of `<SDL.h>`.
- `memory.cpp`, `savestate.cpp`, `zfile.cpp`: include `../uae_zlib.h` instead of `<zlib.h>`.
  That header stores data uncompressed, so there is no zlib dependency.
- `main.cpp`: `real_main` doesn't call `graphics_init`/`start_program`/`leave_program` under
  `PICOAMIGA`. The glue runs frames itself.
- `m68k/uae/newcpu.cpp`, all under `PICOAMIGA`:
  - `m68k_go` returns after one video frame (`uae4all_frame_end`, set from the vsync hook);
  - `cycles_factor` is 8.8 fixed point instead of `double`, because the P4 has no FPU for doubles;
  - two per-frame debug `printf`s are silenced.
- `custom.cpp`: the virtual-keyboard `SDLKey` externs and their save-state fields are replaced
  by zero placeholders under `PICOAMIGA`, so the state layout stays the same.
- `savestate.cpp`: the SDL event flush in `clear_events` is skipped under `PICOAMIGA`.
- `disk.cpp`, `include/options.h`: `romfile` grew from 64 to 256 chars to fit desktop paths.
- **Big tables moved out of `.bss`** (about 9 MB in total; the P4 links `.bss` into internal SRAM):
  `spixels`, `spixstate`, `line_data` (`drawing.*`), `color_tables` (`custom.cpp`), `mem_banks`,
  `baseaddr` (`memory.*`), `cpufunctbl` (`newcpu.*`) and `floppy` (`disk.cpp`).
  - Under `PICOAMIGA` each one is a pointer to the whole array, plus `#define name (*name_p)`, so
    no use site changes. `baseaddr` is also a struct member name, so it is a plain `uae_u8 **`.
  - pico-amiga's `uae_port_alloc_tables()` allocates them before `real_main`.
  - `disk.cpp` gains `disk_alloc_tables()`, because its `drive` type is private to that file.

### 2026-10-18: frameskip driven by the frontend

- `drawing.cpp`, `count_frame`: under `PICOAMIGA`, whether the next frame is rendered comes from
  pico-amiga's `uae_port_render_next` instead of upstream's own frameskip logic.

### 2026-10-18: frames drawn on the other core

All under `PICOAMIGA`. A finished frame is drawn on a second core (a HAL worker) while the
emulation runs the next one.
- `drawing.cpp`:
  - The drawing code reads `drawn_*` copies instead of the live state, through a `DRAWN()` macro
    in `do_color_changes`, `adjust_drawing_colors` and `pfield_draw_line`. `DATA_POINTER` is
    patched the same way.
    - The `curr_*` change-set pointers are kept as they were at vsync. Upstream already
      double-buffers them.
    - `line_data` gets a second buffer, and the two swap at every drawn frame.
    - `line_decisions` is copied.
    - `gfx_mem` is pointed at the display's back buffer (`uae_port_draw_target()`), and the row
      map is rebuilt when it changes. Drawing goes straight to the screen, with no 150 KB copy.
  - `vsync_handle_redraw`:
    - First calls `uae_port_draw_finish()`, which waits for the last frame's drawing and shows it.
    - Calls the new `start_drawing_frame()` in place of `finish_drawing_frame()`. It takes the
      snapshot and hands `draw_frame_job` (which resets the colour cache, then calls
      `finish_drawing_frame`) to `uae_port_draw_start()`.
- `custom.cpp`, `finish_decisions`: always stores the line's decision. Upstream stored it only
  when the line "changed". That test compares bitplane data with `line_data`, which now holds the
  frame before last.

### 2026-10-18: save states through an open file

All under `PICOAMIGA`. pico-amiga's frontend opens and closes the state file itself.
- `savestate.cpp`: `save_state` and `restore_state` take a NULL filename to mean "use the open
  `savestate_file`", and then never close it; `savestate_restore_finish` doesn't close it when
  `savestate_filename` is NULL.
- `m68k/uae/newcpu.cpp` (+ `newcpu.h`): new `m68k_restore_reset()`, the reset half of
  `m68k_go`'s restore path, so the glue can finish a restore while the file is still open
  (`memory_reset` reads chip RAM from it).

### 2026-11-26: the whole PAL screen on the web

- `drawing.cpp` (`GFXVIDINFO_HEIGHT`, `MAXBLOCKLINES`) and `include/options.h`
  (`PREFS_GFX_HEIGHT`): the picture's height is `PICOAMIGA_GFX_H` from `uae_port.h`, 240 as
  upstream on the PicoCalc, 256 on the web.
- `custom.cpp`, `init_hz`: with `PICOAMIGA_FIRSTLINE_PAL` defined (the web: 44), PAL drawing
  starts at that raster line, where a standard screen (DIWSTRT $2C81) begins, instead of
  `MINFIRSTLINE_PAL + 8 * mainMenu_vpos`.
- `drawing.cpp`, `linetoscr.h`, `linetoscr2.h`: with `PICOAMIGA_HIRES` (the web) a line is drawn
  640 wide: two output pixels per lores position (a lores pixel twice, a hires pair as it is) in
  the line renderers, `pfield_do_fill_line`, `fill_line` and `LINETOSCR_X_ADJUST_BYTES`.
- `drawing.cpp`, `finish_drawing_frame`: the LED / drive-track status lines are never drawn
  (`PICOAMIGA`; user, 2026-11-26).
- `drawing.cpp`: `VISIBLE_LEFT_BORDER`/`VISIBLE_RIGHT_BORDER` are 73/393 (upstream 72/392), and
  `LINETOSCR_X_ADJUST_BYTES` follows the left border. A standard screen (DIWSTRT HSTART $81)
  starts at window x 73, so upstream drew a column of colour 0 at its left (ProTracker's dark
  edge) and cut its last column off. All builds.
- `include/custom.h`: `MAX_WORDS_PER_LINE` is 64 (uae4all had 40; UAE 100). At 40 a plane's line
  holds 20 longs, but a standard hires screen (DDFSTRT $3C) fetches 21, so the last one overwrote
  the first long of the next plane: a 16 lores pixel strip at the left of ProTracker 3.15 drawn
  in the wrong colour. All builds; costs ~180 KB more PSRAM per line_data buffer.
- `custom.cpp`, the sprite DMA: on sprite 0's first line, its position in picture pixels goes to
  `uae_port_pointer_seen`, for the web's absolute mouse (`uae_port_mouse_target`).

### 2026-11-26: hard disk images (HDF)

uae4all-rpi has UAE's trap and rtarea machinery (`autoconf.cpp`, under `USE_AUTOCONFIG`) but not
the hardfile code. That comes back from uae4all2, cut down and changed:

- New `hardfile.cpp`: uae4all2's uaehf.device traps (`hardfile.cpp`), the hardfile half of its
  `filesys.cpp` (the diag entry, `dev_storeinfo`, `dev_remember`, `dev_bootfilesys`, the boot
  ROM install) and the filesystem card of its `expansion.cpp` (expamem at $E80000, one card).
  Changed: one image set by the glue (`hardfile_attach`) instead of the mountinfo list; the
  directory filesystem (fsdb, handler threads, native2amiga) is left out and its traps
  ($FF30/$FF38/$FF40) are stubs, `exter_int_helper` returns 0; Rigid Disk Block images mount
  their partitions (geometry, name, DosType) through the boot ROM's per-unit sub-number loop
  (-2 ends it); a plain image gets 32 sectors x 1 head, 2 reserved, the boot block's DosType;
  reads and writes are checked against the image size, writes to a read-only file fail with
  TDERR_WriteProt and are flushed at once; the autoconfig space is mapped only with an image
  attached (and Kickstart 1.3 or newer); the board address is kept in save states.
- New `include/filesys_bootrom.h`: uae4all2's `filesys_bootrom.cpp` verbatim (the assembled
  `filesys.asm`), renamed so it is only `#include`d.
- New `include/hardfile.h`.
- `uae_port.h`: `USE_AUTOCONFIG` is defined.
- `autoconf.cpp`: `trace_traps` is 0 under `PICOAMIGA` (a log line per disk I/O otherwise).
- `main.cpp`, `real_main`: `hardfile_install_all()` after `rtarea_init()`.
- `memory.cpp`, `memory_reset`: `rtarea_cleanup()` is skipped under `USE_AUTOCONFIG` (it wiped the
  traps and the boot ROM at every reset), and `hardfile_memory_reset()` runs after the Kickstart
  is mapped. `save_expansion` / `restore_expansion`: the second long is the board's address;
  `save_expansion`'s `dst` is no longer static (it walked past its buffer on every save after
  the first).

Configuration: 1 MB chip RAM (upstream default) and no slow RAM. uae4all never allocates
`bogomem`.
