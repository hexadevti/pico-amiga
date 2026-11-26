// settings.h -- user settings, kept as "key=value" lines in <sd>/picoamiga/picoamiga.cfg.
#pragma once

#include <stdint.h>
#include <string>

struct Settings {
  int volume = 7;            // 0..10
  int frameskip = 0;         // 0 = auto, N = draw 1 frame in N+1
  bool showFps = false;
  std::string lastDir;       // where the ROM browser was last
  // The machine the active startup holds (startups.h); kept here too so a card without startups
  // still has one to migrate. kickstart is relative to the card's root, the disks are full paths
  // ("" = empty drive).
  std::string startup;       // the active startup's file ("start1.cfg"), "" = none
  std::string kickstart = "picoamiga/kick13.rom";
  std::string df0, df1;
  std::string hdf;           // the hard disk image (full path), "" = none
};

extern Settings g_settings;

void settingsLoad();
// Also writes the active startup's file (startup_save_active), so every change to its machine
// sticks to it.
void settingsSave();

// <sd root>/<rel>, and a mkdir -p for it (the path's own last component included).
std::string sdPath(const char *rel);
bool makeDirs(const std::string &path);
bool isDir(const std::string &path);
