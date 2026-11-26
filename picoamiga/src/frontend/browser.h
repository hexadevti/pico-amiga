// browser.h -- the ROM picker.
#pragma once

#include <string>
#include "../../core.h"

// Lists folders and the core's ROM files, starting where the browser last was (else
// /roms/<shortName>). true + the full path when a ROM was chosen, false on Esc at the top.
struct BrowseOpts {                     // as pico-mac's
  const char *title = nullptr;          // instead of the core's name
  // Called for each file with a matching extension: false hides it; tag (empty by default) is
  // shown at the right of the row instead of the extension.
  bool (*accept)(const std::string &path, std::string &tag) = nullptr;
  const char *exts = nullptr;           // instead of the core's romExts (".adf")
  // Opens here (a full path) instead of the last folder, and leaves the last folder alone.
  const char *startDir = nullptr;
};
bool browseRom(const EmuCore &core, std::string &outPath, const BrowseOpts *opts = nullptr);
