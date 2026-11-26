// amiga_core.cpp -- the Amiga 500 core: wraps the vendored uae4all (uae4all/) behind EmuCore.
// The platform side of uae4all (video, sound, joystick) lives in uae_port.cpp.
#include <stdio.h>
#include <string.h>
#include "../../core.h"
#include "../hal/hal.h"
#include "../frontend/settings.h"
#include "uae_port.h"
#include "uae_port_api.h"

#define AMIGA_FPS  50          // PAL
#define ADF_SIZE   901120      // 80 tracks x 2 sides x 11 sectors x 512
#define KICK_SIZE  262144      // Kickstart 1.3; 512 KB double dumps are fine too

// uae4all keeps its state in globals and real_main allocates memory, so it is started once per
// run of the firmware. Loading another disk later swaps DF0: and hard-resets the machine.
static bool s_started;

static long fileSize(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) return -1;
  fseek(f, 0, SEEK_END);
  const long n = ftell(f);
  fclose(f);
  return n;
}

static bool amiga_init() { return true; }

// path is the disk for DF0:, "" = none (the Kickstart then shows its insert-disk screen). The
// Kickstart is the active startup's (g_settings.kickstart). uae4all loads it once, in real_main:
// another one needs a fresh start of the firmware (the frontend restarts for that).
static bool amiga_loadRom(const char *path) {
  if (strlen(path) >= sizeof(uae4all_image_file)) { hal_log("amiga: path too long: %s", path); return false; }
  if (path[0]) {
    const long ds = fileSize(path);
    if (ds != ADF_SIZE) { hal_log("amiga: %s is not an 880 KB ADF (size %ld)", path, ds); return false; }
  }

  if (!s_started) {
    const std::string kick = sdPath(g_settings.kickstart.c_str());
    const long ks = fileSize(kick.c_str());
    if (ks != KICK_SIZE && ks != 2 * KICK_SIZE) { hal_log("amiga: no 256/512 KB Kickstart at %s (size %ld)", kick.c_str(), ks); return false; }
    // parse_cmdline stops one short of argc, so the list ends with a dummy argument. Without
    // -df0 uae4all keeps its "df0.adf" placeholder, which is no file: an empty drive.
    char *argv[] = {(char *)"uae4all", (char *)"-kick", (char *)kick.c_str(),
                    (char *)"-df0", (char *)path, (char *)""};
    if (!path[0]) argv[3] = argv[4] = (char *)"";
    hal_audio_start(UAE_PORT_SOUND_RATE);
    uae_port_alloc_tables();
    real_main(path[0] ? 6 : 4, argv);
    s_started = true;
  } else {
    strcpy(uae4all_image_file, path);
    strcpy(changed_df[0], path);
    real_changed_df[0] = 1;
    hal_audio_start(UAE_PORT_SOUND_RATE);
  }
  // The hard disk (the startup's HD0:) is opened here and read at the reset: with one attached, the
  // autoconfig card appears and the Kickstart boots from it when DF0: is empty.
  hardfile_attach(g_settings.hdf.c_str());
  quit_program = 2;   // m68k_go resets the machine before running the first frame
  hal_log("amiga: disk %s, hd %s", path[0] ? path : "(none)", g_settings.hdf.empty() ? "(none)" : g_settings.hdf.c_str());
  return true;
}

static void amiga_reset() { quit_program = 2; }
static uint32_t amiga_frameRate() { return AMIGA_FPS; }
static void amiga_setInput(int port, uint32_t bits) { if (port == 0) uae_port_set_pad(bits); }
static void amiga_keyEvent(uint8_t code, bool down) { if (s_started) uae_port_key(code, down); }
static void amiga_mouseInput(int dx, int dy, uint32_t buttons) { uae_port_mouse(dx, dy, buttons); }
// The frame is drawn at PICOAMIGA_GFX_W across, two pixels per low-res one with PICOAMIGA_HIRES.
static void amiga_mouseTarget(int x, int y) {
#ifdef PICOAMIGA_HIRES
  if (x >= 0) x >>= 1;
#endif
  uae_port_mouse_target(x, y);
}

// Whether a frame is rendered is decided at the vsync before it, so the frontend's choice for this
// call applies to the next emulated frame. The pattern is periodic, so the lag doesn't change how
// many frames get drawn. The picture itself is drawn on the other core and submitted by the
// vsync code in uae_port.cpp, one frame later.
static void amiga_runFrame(bool draw) {
  // A reset or disk change rebuilds the chipset state inside m68k_go: let a frame still being
  // drawn finish first.
  if (quit_program) uae_port_draw_finish();
  uae_port_render_next = draw;
  m68k_go(1);
  uae_port_flush_audio();
}

// uae4all ejects DF0: at its next disk check, leaves it empty for about a second (so a game that
// polls the drive sees the change), then inserts the new image.
// DF1: is the A500's external drive; uae4all always has it connected (empty unless a disk goes
// in), as most games that use two drives expect. Ejecting is the same path with an empty name.
static bool amiga_insertDisk(int drive, const char *path) {
  if (!s_started || drive < 0 || drive > 1) return false;
  if (strlen(path) >= sizeof(changed_df[0])) { hal_log("amiga: path too long: %s", path); return false; }
  if (path[0]) {
    const long ds = fileSize(path);
    if (ds != ADF_SIZE) { hal_log("amiga: %s is not an 880 KB ADF (size %ld)", path, ds); return false; }
  }
  strcpy(drive ? uae4all_image_file2 : uae4all_image_file, path);
  strcpy(changed_df[drive], path);
  real_changed_df[drive] = 1;
  hal_log("amiga: DF%d: <- %s", drive, path[0] ? path : "(ejected)");
  return true;
}

// changed_df follows every insert and eject at once (prefs_df lags by the ~1 s swap delay). At
// power-on it holds uae4all's "df1.adf" placeholder, which is no file, so that reads as empty.
static const char *amiga_diskPath(int drive) {
  if (drive < 0 || drive > 1) return nullptr;
  const char *p = changed_df[drive];
  return s_started && fileSize(p) == ADF_SIZE ? p : "";
}

// Save states use uae4all's own format (UAE's "ASF" chunk file): CPU, chipset, CIAs, Paula,
// floppy drives (with the paths of the inserted ADFs), and chip RAM. The Kickstart is not stored.
// The frontend calls these between frames, where m68k_go has just returned after a vsync, the
// same point upstream saves at.
static bool amiga_saveState(FILE *f) {
  if (!s_started) return false;
  custom_prepare_savestate();
  savestate_state = UAE_STATE_SAVE;
  savestate_file = f;
  save_state(nullptr, (char *)"pico-amiga");
  savestate_file = nullptr;
  savestate_state = 0;
  return !ferror(f);
}

// Loading rebuilds the machine at once, like a reset that takes its values from the file. A file
// that doesn't start with the ASF chunk is rejected before anything is touched; one that breaks
// further in leaves a half-restored machine, so that one is hard-reset instead.
static bool amiga_loadState(FILE *f) {
  char magic[4];
  if (!s_started || fread(magic, 1, 4, f) != 4 || memcmp(magic, "ASF ", 4)) return false;
  rewind(f);
  uae_port_draw_finish();               // the reset below rebuilds what the drawing reads
  char *const name = savestate_filename;
  savestate_filename = nullptr;         // restore_state reads savestate_file and won't close it
  savestate_file = f;
  restore_state(nullptr);
  const bool ok = savestate_state == UAE_STATE_RESTORE;
  if (ok) m68k_restore_reset();         // also closes the restore (savestate_state = 0)
  else quit_program = 2;
  savestate_file = nullptr;
  savestate_filename = name;
  hal_log("amiga: state %s", ok ? "restored" : "load FAILED, machine reset");
  return ok;
}
static void amiga_shutdown() { uae_port_draw_finish(); }   // the worker writes the back buffer

extern const EmuCore kAmiga;
const EmuCore kAmiga = {
  "Amiga 500", "amiga", ".adf",
  amiga_init, amiga_loadRom, amiga_reset, amiga_runFrame, amiga_setInput,
  amiga_keyEvent, amiga_mouseInput, amiga_frameRate,
  amiga_saveState, amiga_loadState, amiga_shutdown, uae_port_perf_text, amiga_insertDisk, amiga_diskPath,
  amiga_mouseTarget,
};
