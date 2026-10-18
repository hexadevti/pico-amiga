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

static bool amiga_loadRom(const char *path) {
  if (strlen(path) >= sizeof(uae4all_image_file)) { hal_log("amiga: path too long: %s", path); return false; }
  const long ds = fileSize(path);
  if (ds != ADF_SIZE) { hal_log("amiga: %s is not an 880 KB ADF (size %ld)", path, ds); return false; }

  if (!s_started) {
    const std::string kick = sdPath("picoamiga/kick13.rom");
    const long ks = fileSize(kick.c_str());
    if (ks != KICK_SIZE && ks != 2 * KICK_SIZE) { hal_log("amiga: no 256/512 KB Kickstart at %s (size %ld)", kick.c_str(), ks); return false; }
    // parse_cmdline stops one short of argc, so the list ends with a dummy argument.
    char *argv[] = {(char *)"uae4all", (char *)"-kick", (char *)kick.c_str(),
                    (char *)"-df0", (char *)path, (char *)""};
    hal_audio_start(UAE_PORT_SOUND_RATE);
    uae_port_alloc_tables();
    real_main(6, argv);
    s_started = true;
  } else {
    strcpy(uae4all_image_file, path);
    strcpy(changed_df[0], path);
    real_changed_df[0] = 1;
    hal_audio_start(UAE_PORT_SOUND_RATE);
  }
  quit_program = 2;   // m68k_go resets the machine before running the first frame
  hal_log("amiga: disk %s", path);
  return true;
}

static void amiga_reset() { quit_program = 2; }
static uint32_t amiga_frameRate() { return AMIGA_FPS; }
static void amiga_setInput(int port, uint32_t bits) { if (port == 0) uae_port_set_pad(bits); }
static void amiga_keyEvent(uint8_t code, bool down) { if (s_started) uae_port_key(code, down); }
static void amiga_mouseInput(int dx, int dy, uint32_t buttons) { uae_port_mouse(dx, dy, buttons); }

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

static bool amiga_saveState(FILE *) { return false; }   // step 4
static bool amiga_loadState(FILE *) { return false; }
static void amiga_shutdown() { uae_port_draw_finish(); }   // the worker writes the back buffer

extern const EmuCore kAmiga;
const EmuCore kAmiga = {
  "Amiga 500", "amiga", ".adf",
  amiga_init, amiga_loadRom, amiga_reset, amiga_runFrame, amiga_setInput,
  amiga_keyEvent, amiga_mouseInput, amiga_frameRate,
  amiga_saveState, amiga_loadState, amiga_shutdown, uae_port_perf_text,
};
