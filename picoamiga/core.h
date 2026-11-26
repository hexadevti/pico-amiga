// core.h -- what a system emulator (a "core") offers the frontend. The frontend owns the screen,
// keyboard, menus and files; a core owns its machine and draws/plays through the HAL.
#pragma once

#include <stdint.h>
#include <stdio.h>

// Generic pad, the union of what the 16-bit systems need. Cores map these onto their own buttons.
enum : uint32_t {
  PAD_BTN_UP = 1u << 0, PAD_BTN_DOWN = 1u << 1, PAD_BTN_LEFT = 1u << 2, PAD_BTN_RIGHT = 1u << 3,
  PAD_BTN_A  = 1u << 4, PAD_BTN_B    = 1u << 5, PAD_BTN_C    = 1u << 6,
  PAD_BTN_X  = 1u << 7, PAD_BTN_Y    = 1u << 8, PAD_BTN_Z    = 1u << 9,
  PAD_BTN_START = 1u << 10, PAD_BTN_MODE = 1u << 11,
};

enum : uint32_t { MOUSE_BTN_LEFT = 1u << 0, MOUSE_BTN_RIGHT = 1u << 1 };

struct EmuCore {
  const char *name;           // "Mega Drive / Genesis"
  const char *shortName;      // "md": ROM folder /roms/<shortName>, state/save file prefixes
  const char *romExts;        // ".md.gen.bin.smd"

  bool (*init)();                              // allocate the machine; false = out of memory
  bool (*loadRom)(const char *path);           // full path; powers the machine on
  void (*reset)();
  // One video frame. draw = false skips rendering (frameskip); audio is always produced and
  // written with hal_audio_write(), which is what paces the frame.
  void (*runFrame)(bool draw);
  void (*setInput)(int port, uint32_t buttons);   // PAD_BTN_* bits held
  // Computer cores only (nullptr otherwise). keyEvent gets PicoCalc key codes (hal.h) and maps
  // them itself; code 0 with down = false releases every key. mouseInput is called once per
  // frame with the pointer movement since the last call and the MOUSE_BTN_* bits held.
  void (*keyEvent)(uint8_t code, bool down);
  void (*mouseInput)(int dx, int dy, uint32_t buttons);
  uint32_t (*frameRate)();                     // 60 / 50
  bool (*saveState)(FILE *f);
  bool (*loadState)(FILE *f);
  void (*shutdown)();                          // free everything init()/loadRom() took
  // Optional: a few words of core-specific timing for the FPS meter, averaged since the last call.
  void (*perfText)(char *buf, int n);
  // Optional, disk-based machines: swap the disk in a drive without resetting; path "" ejects.
  // The game keeps running and sees the change itself; the save-state file still follows the
  // boot disk. diskPath gives what is in a drive ("" = empty), or nullptr past the last drive.
  bool (*insertDisk)(int drive, const char *path);
  const char *(*diskPath)(int drive);
  // Optional: steer the core's own pointer to a place in the frame (VIDEO_W x VIDEO_H pixels),
  // once per frame, before mouseInput; x < 0 = no place (the host's pointer left the picture).
  void (*mouseTarget)(int x, int y);
};

extern const EmuCore *const kCores[];
extern const int kNumCores;
