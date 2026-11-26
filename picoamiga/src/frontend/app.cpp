// app.cpp -- the frontend (from emu16, with pico-mac's startups): the home menu lists the startups
// (named Amigas: a Kickstart and the disks in DF0:/DF1:), each with its own screen (start it, its
// snapshots, its drives); then the machine loop with keyboard-to-joystick mapping and frameskip,
// and the in-game menu.
//
// Keys in game:   Ctrl-Tab cycles the input mode, shown under the picture:
//                   Joystick: arrows = joystick, Alt = fire, Ctrl = left mouse button
//                   Mouse:    arrows move the pointer (accelerating), Alt = left, Ctrl = right button
//                   Keyboard: arrows, Alt and Ctrl are Amiga keys too
//                 In every mode all other keys type on the Amiga keyboard.
//                 Ctrl-Esc = menu, Ctrl-S / Ctrl-L = save / load the "Quick save" snapshot.
//                 Every in-game hotkey needs Ctrl, so plain keys (Esc, F1-F10, ...) stay free for
//                 the Amiga.
// Anywhere:       Ctrl-Shift-Up (arrives as PgUp) = esp32loader, Ctrl-Shift-F3 (arrives as F8) = restart
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>
#include <sys/stat.h>
#include <dirent.h>
#include <algorithm>
#include <string>
#include <vector>
#include "app.h"
#include "ui.h"
#include "browser.h"
#include "settings.h"
#include "startups.h"
#include "../hal/hal.h"
#include "../../core.h"

extern const EmuCore kAmiga;
const EmuCore *const kCores[] = { &kAmiga };
const int kNumCores = sizeof(kCores) / sizeof(kCores[0]);

static const char *const kFrameskipNames[] = { "Auto", "1 of 2", "1 of 3", "1 of 4" };

// ------------------------------------------------------------------------------------------------
// input modes: what the arrows, Alt and Ctrl do (every other key goes to the Amiga keyboard)
// ------------------------------------------------------------------------------------------------
// Alt is fire: A500 games almost never read it (WinUAE's arrow-key joystick uses Alt too), while
// Space, Enter and the F-keys are common game keys. Ctrl is the left mouse button in joystick
// mode, since intros and title screens wait for it.
enum class InputMode { Joystick, Mouse, Keyboard };
static InputMode s_mode = InputMode::Joystick;   // kept across games for the session

static uint32_t arrowBit(uint8_t code) {
  switch (code) {
    case KEY_UP:        return PAD_BTN_UP;
    case KEY_DOWN:      return PAD_BTN_DOWN;
    case KEY_LEFT:      return PAD_BTN_LEFT;
    case KEY_RIGHT:     return PAD_BTN_RIGHT;
    default:            return 0;
  }
}

// The mode line lives in the black band under the game picture, like the FPS meter above it.
static void showMode() {
  static const char *const kText[] = {
    "JOYSTICK  arrows, Alt fire, Ctrl click",
    "MOUSE  arrows move, Alt left, Ctrl right",
    "KEYBOARD  all keys to the Amiga",
  };
  const int y = SCREEN_Y0 + SCREEN_H + 6;
  ui::fill(0, y, PANEL_W, 26, 0);
  ui::text(PANEL_W / 2, y + 7, kText[(int)s_mode], ui::kAccent, 1, ui::MC);
  ui::text(PANEL_W / 2, y + 19, "Ctrl+Tab: mode   Ctrl+Esc: menu", ui::kDim, 1, ui::MC);
  hal_panel_push(0, y, PANEL_W, 26, ui::canvas() + y * PANEL_W, PANEL_W);
#if defined(EMU_WEB)
  hal_web_status(0, kText[(int)s_mode]);   // the page shows the game, not the panel's band
#endif
}

// ------------------------------------------------------------------------------------------------
// settings rows shared by the home and in-game menus
// ------------------------------------------------------------------------------------------------
// Returns true when the key changed the row's setting.
static bool adjustSetting(int row, uint8_t key) {
  const int d = key == KEY_LEFT ? -1 : 1;
  switch (row) {
    case 0:
      g_settings.volume += d;
      if (g_settings.volume < 0) g_settings.volume = 0;
      if (g_settings.volume > 10) g_settings.volume = 10;
      hal_audio_volume(g_settings.volume);
      return true;
    case 1: g_settings.frameskip = (g_settings.frameskip + d + 4) % 4; return true;
    case 2: g_settings.showFps = !g_settings.showFps; return true;
  }
  return false;
}

// The three settings rows, as shown in both menus.
static void settingItems(ui::Item out[3]) {
  out[0] = { "Volume", nullptr, ui::ICON_VOLUME, nullptr, (int8_t)g_settings.volume, true };
  out[1] = { "Frameskip", kFrameskipNames[g_settings.frameskip], ui::ICON_SKIP, nullptr, -1, true };
  out[2] = { "Show FPS", g_settings.showFps ? "On" : "Off", ui::ICON_CHART, nullptr, -1, true };
}

static void settingsMenu() {
  int sel = 0;
  ui::Screen scr;
  scr.title = "Settings";
  scr.subtitle = "Saved to /picoamiga/picoamiga.cfg";
  scr.hints = "<>|Change;Esc|Back";
  for (;;) {
    ui::Item items[3];
    settingItems(items);
    const uint8_t k = ui::list(scr, items, 3, &sel);
    if (k == KEY_ESC || k == KEY_BACKSPACE) break;
    adjustSetting(sel, k == KEY_ENTER ? KEY_RIGHT : k);
  }
  settingsSave();
}

// ------------------------------------------------------------------------------------------------
// files and drives
// ------------------------------------------------------------------------------------------------
static std::string fileName(const std::string &path) {
  const size_t s = path.find_last_of('/');
  return s == std::string::npos ? path : path.substr(s + 1);
}

static long fileSize(const std::string &p) {
  FILE *f = fopen(p.c_str(), "rb");
  if (!f) return -1;
  fseek(f, 0, SEEK_END);
  const long n = ftell(f);
  fclose(f);
  return n;
}

static const long kAdfSize = 901120;
static const long kKickSize = 262144;    // Kickstart 1.3; a 512 KB doubled dump works too

static bool kickOk(const std::string &rel) {
  const long n = fileSize(sdPath(rel.c_str()));
  return n == kKickSize || n == 2 * kKickSize;
}

// ---- the Kickstart
// Kickstarts live in picoamiga/roms (the web's Files puts every .rom/.bin/.kick there under its own
// name); picoamiga/ (kick13.rom, the old place) and roms/amiga (where a .bin used to go) are
// listed too. The picker is a plain
// list of the usable ones, no folders: a Kickstart is a 256 KB ROM or a 512 KB one (a doubled 1.3
// dump, or 2.x/3.x), and its version is read from the ROM itself, since file names say anything.
struct Kick { std::string rel, label, tag; bool ok; };

// "1.3" etc. from the ROM's exec version word (offset 12), "" if it is not a plain Kickstart.
// Cloanto's encrypted ROMs (AMIROMTYPE1, they need rom.key) are named so the user knows.
static std::string kickVersion(const std::string &path) {
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) return "";
  uint8_t h[16] = {};
  const size_t got = fread(h, 1, sizeof h, f);
  fclose(f);
  if (got < 16) return "";
  if (!memcmp(h, "AMIROMTYPE1", 11)) return "encrypted";
  if (h[0] != 0x11 || (h[1] != 0x11 && h[1] != 0x14) || h[2] != 0x4e || h[3] != 0xf9) return "";
  const int ver = h[12] << 8 | h[13], rev = h[14] << 8 | h[15];
  static const struct { int v; const char *name; } kNames[] = {
    { 30, "1.0" }, { 31, "1.1" }, { 32, "1.1" }, { 33, "1.2" }, { 34, "1.3" }, { 35, "1.3" },
    { 36, "2.0" }, { 37, "2.04" }, { 38, "2.1" }, { 39, "3.0" }, { 40, "3.1" },
  };
  for (const auto &k : kNames) if (k.v == ver) return k.name;
  char b[16];
  snprintf(b, sizeof b, "%d.%d", ver, rev);
  return b;
}

static std::vector<Kick> kickList() {
  std::vector<Kick> v;
  for (const char *folder : { "picoamiga/roms", "picoamiga", "roms/amiga" }) {
    DIR *d = opendir(sdPath(folder).c_str());
    if (!d) continue;
    while (dirent *e = readdir(d)) {
      if (e->d_name[0] == '.') continue;
      const std::string rel = std::string(folder) + "/" + e->d_name, full = sdPath(rel.c_str());
      if (isDir(full)) continue;
      const long n = fileSize(full);
      const bool plain = n == kKickSize || n == 2 * kKickSize;
      const bool enc = n == kKickSize + 11 || n == 2 * kKickSize + 11;     // Cloanto's header
      if (!plain && !enc) continue;
      const std::string ver = kickVersion(full);
      if (ver.empty()) continue;                                           // 256 KB of something else
      std::string label = e->d_name;
      const size_t dot = label.find_last_of('.');
      if (dot != std::string::npos && dot > 0) label.resize(dot);
      v.push_back({ rel, label, ver == "encrypted" ? "Encrypted" : "KS " + ver, plain && ver != "encrypted" });
    }
    closedir(d);
  }
  std::sort(v.begin(), v.end(), [](const Kick &a, const Kick &b) { return strcasecmp(a.label.c_str(), b.label.c_str()) < 0; });
  return v;
}

// The startup's Kickstart, chosen from the list. true = one was chosen.
static bool chooseKick() {
  makeDirs(sdPath("picoamiga/roms"));
  int sel = -1;
  for (;;) {
    const std::vector<Kick> kicks = kickList();
    std::vector<ui::Item> items;
    std::vector<std::string> subs(kicks.size());
#if defined(EMU_WEB)
    items.push_back({ "Files", nullptr, ui::ICON_FOLDER, "Upload a Kickstart (.rom): it goes to picoamiga/roms" });
#endif
    const int first = (int)items.size();
    for (size_t i = 0; i < kicks.size(); i++) {
      const bool cur = kicks[i].rel == g_settings.kickstart;
      subs[i] = cur ? "In use: " + kicks[i].rel : kicks[i].rel;
      items.push_back({ kicks[i].label.c_str(), kicks[i].tag.c_str(), cur ? ui::ICON_PLAY : ui::ICON_CART, subs[i].c_str() });
      if (sel < 0 && cur) sel = (int)items.size() - 1;
    }
    if (kicks.empty()) items.push_back({ "No Kickstart on the card", nullptr, ui::ICON_NONE, "Put a 256 or 512 KB ROM in picoamiga/roms" });
    if (sel < 0 || sel >= (int)items.size()) sel = kicks.empty() ? 0 : first;
    ui::Screen scr;
    scr.title = "Kickstart";
    scr.subtitle = "1.3 is the A500's (256 KB, or a 512 KB dump)";
    scr.hints = "Enter|Select;Esc|Back";
    const uint8_t k = ui::list(scr, items.data(), (int)items.size(), &sel);
    if (k == KEY_ESC || k == KEY_BACKSPACE) return false;
    if (k != KEY_ENTER) continue;
#if defined(EMU_WEB)
    if (sel == 0) { hal_web_files(); continue; }      // back here afterwards, with the new files
#endif
    const int i = sel - first;
    if (i < 0 || i >= (int)kicks.size()) continue;
    if (!kicks[i].ok) {
      ui::message("Encrypted ROM", "Cloanto's ROMs need rom.key: use a plain dump", 2500);
      continue;
    }
    g_settings.kickstart = kicks[i].rel;
    settingsSave();
    return true;
  }
}

// The drives' contents as they are now go into the startup (the next start puts them back), so a
// game left with its disk 2 in DF0: starts from disk 2 next time, and ProTracker keeps its module
// disk in DF1:.
static void syncDrives(const EmuCore &core) {
  if (!core.diskPath) return;
  const char *d0 = core.diskPath(0), *d1 = core.diskPath(1);
  g_settings.df0 = d0 ? d0 : "";
  g_settings.df1 = d1 ? d1 : "";
  settingsSave();
}

// One drive's choices (as pico-mac's Drives): 0 = back, 1 = `out` holds the disk chosen, 2 = eject.
static int chooseDisk(const EmuCore &core, const char *name, const std::string &now, std::string &out) {
  ui::Item items[2];
  int n = 0;
  items[n++] = { "Choose a disk image", nullptr, ui::ICON_FOLDER, "An .adf from the card" };
  if (!now.empty()) items[n++] = { "Eject", nullptr, ui::ICON_EXIT, "Leaves the drive empty" };
  const std::string sub = "Now: " + (now.empty() ? std::string("Empty") : fileName(now));
  ui::Screen scr;
  scr.title = name;
  scr.subtitle = sub.c_str();
  scr.hints = "Enter|Select;Esc|Back";
  int sel = 0;
  for (;;) {
    const uint8_t k = ui::list(scr, items, n, &sel);
    if (k == KEY_ESC || k == KEY_BACKSPACE) return 0;
    if (k != KEY_ENTER) continue;
    if (sel == 1) { out.clear(); return 2; }
    BrowseOpts o;
    const std::string title = std::string("Disk for ") + name;
    o.title = title.c_str();
    if (browseRom(core, out, &o)) return 1;
  }
}

// ------------------------------------------------------------------------------------------------
// snapshots: the whole machine saved (uae4all's ASF state), each startup in its own folder, as
// "<name>.asf". The state keeps the paths of the disks that were in, and loading puts them back.
// ------------------------------------------------------------------------------------------------
struct Snapshot { std::string path, name; long long time; };

static const char *const kQuickName = "Quick save";   // Ctrl-S / Ctrl-L

static std::vector<Snapshot> snapList() {
  std::vector<Snapshot> v;
  const std::string dir = startup_snapdir();
  if (DIR *d = opendir(dir.c_str())) {
    while (dirent *e = readdir(d)) {
      const std::string f = e->d_name;
      if (f.size() < 5 || strcasecmp(f.c_str() + f.size() - 4, ".asf")) continue;
      struct stat st;
      const std::string p = dir + "/" + f;
      if (stat(p.c_str(), &st) != 0) continue;
      v.push_back({ p, f.substr(0, f.size() - 4), (long long)st.st_mtime });
    }
    closedir(d);
  }
  std::sort(v.begin(), v.end(), [](const Snapshot &a, const Snapshot &b) {   // newest first
    return a.time != b.time ? a.time > b.time : strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
  });
  return v;
}

// A snapshot's file for a typed name: the characters a FAT card refuses become '_'.
static std::string snapPath(const char *name) {
  std::string f;
  for (const char *c = name; *c; c++) f += strchr("/\\:*?\"<>|", *c) ? '_' : *c;
  return startup_snapdir() + "/" + f + ".asf";
}

static bool snapSave(const EmuCore &core, const std::string &path) {
  makeDirs(startup_snapdir());
  // written beside it first, so a failed save leaves the old snapshot of that name alone
  const std::string tmp = path + ".tmp";
  FILE *f = fopen(tmp.c_str(), "wb");
  if (!f) return false;
  bool ok = core.saveState(f);
  ok = fclose(f) == 0 && ok;
  if (ok) { remove(path.c_str()); ok = rename(tmp.c_str(), path.c_str()) == 0; }
  if (!ok) remove(tmp.c_str());
  hal_log("snapshot %s %s", ok ? "saved to" : "FAILED", path.c_str());
  return ok;
}

static bool snapLoad(const EmuCore &core, const std::string &path) {
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) return false;
  const bool ok = core.loadState(f);
  fclose(f);
  return ok;
}

static uint8_t snapListScreen(const std::vector<Snapshot> &snaps, bool newRow, const char *title, const char *sub,
                              int *sel) {
  std::vector<ui::Item> items;
  if (newRow) items.push_back({ "New snapshot", nullptr, ui::ICON_SAVE, "Type a name for it" });
  for (const Snapshot &s : snaps) items.push_back({ s.name.c_str(), nullptr, ui::ICON_LOAD });
  ui::Screen scr;
  scr.title = title;
  scr.subtitle = sub;
  scr.hints = "Enter|Select;Esc|Back";
  return ui::list(scr, items.data(), (int)items.size(), sel);
}

// The save screen: "New snapshot" or one to overwrite, then the name. false = cancelled.
static bool snapPickSave(std::string &path) {
  const std::vector<Snapshot> snaps = snapList();
  char buf[40] = "";                  // no default name: "Snapshot 3" says nothing a week later
  bool replace = false;
  if (!snaps.empty()) {
    int sel = 0;
    if (snapListScreen(snaps, true, "Save snapshot", "A new one, or one to overwrite", &sel) != KEY_ENTER) return false;
    if (sel > 0) { snprintf(buf, sizeof buf, "%s", snaps[sel - 1].name.c_str()); replace = true; }
  }
  if (!ui::editText("Save snapshot", replace ? "Overwrite it as" : "Type a name, e.g. Level 3", buf, sizeof buf))
    return false;
  path = snapPath(buf);
  return true;
}

// The list screen: Enter offers starting from one (out = its file) or deleting it.
static bool snapPick(const char *title, const char *start, std::string &out) {
  int sel = 0;
  for (;;) {
    const std::vector<Snapshot> snaps = snapList();
    if (snaps.empty()) {
      ui::message(title, "None yet: save one from the menu (Ctrl+Esc)", 2200);
      return false;
    }
    if (sel >= (int)snaps.size()) sel = (int)snaps.size() - 1;
    if (snapListScreen(snaps, false, title, "Back to where a snapshot stopped", &sel) != KEY_ENTER) return false;
    const Snapshot &s = snaps[sel];
    ui::Item acts[3] = {
      { start, nullptr, ui::ICON_PLAY, "The disks it had come back too" },
      { "Delete", nullptr, ui::ICON_EXIT },
      { "Back", nullptr, ui::ICON_UP },
    };
    ui::Screen as;
    as.title = s.name.c_str();
    as.subtitle = title;
    as.hints = "Enter|Select;Esc|Back";
    int a = 0;
    if (ui::list(as, acts, 3, &a) != KEY_ENTER || a == 2) continue;
    if (a == 1) {
      if (remove(s.path.c_str()) != 0) ui::message("Error", "Cannot delete the snapshot", 1500);
      continue;
    }
    out = s.path;
    return true;
  }
}

// ------------------------------------------------------------------------------------------------
// the in-game menu
// ------------------------------------------------------------------------------------------------
enum class MenuResult { Resume, Quit };

static MenuResult gameMenu(const EmuCore &core) {
  hal_audio_silence();
  hal_video_wait();
  ui::setBackdrop(hal_video_front());
  const std::string title = *startup_name() ? std::string(startup_name()) : std::string("Amiga 500");
  ui::Screen scr;
  scr.title = title.c_str();
  scr.subtitle = core.name;
  scr.hints = "Enter|Select;<>|Change;Bs|Eject;Esc|Resume";
  enum Kind : uint8_t { K_RESUME, K_SAVE, K_LOAD, K_DRIVE, K_RESET, K_SETTING, K_QUIT };
  int sel = 0;
  MenuResult result = MenuResult::Resume;
  for (;;) {
    ui::Item items[12];
    Kind kind[12];
    int arg[12];
    char driveLabel[2][8];
    std::string diskName[2];
    int n = 0;
    items[n] = { "Resume", nullptr, ui::ICON_PLAY }; kind[n++] = K_RESUME;
    items[n] = { "Save snapshot", nullptr, ui::ICON_SAVE, "The whole machine, to go on later" }; kind[n++] = K_SAVE;
    items[n] = { "Load snapshot", nullptr, ui::ICON_LOAD }; kind[n++] = K_LOAD;
    for (int d = 0; d < 2 && core.diskPath && core.diskPath(d); d++) {
      const char *p = core.diskPath(d);
      diskName[d] = p[0] ? fileName(p) : "Empty";
      if (diskName[d].size() > 30) diskName[d] = diskName[d].substr(0, 28) + "..";   // fits beside "DF0:"
      snprintf(driveLabel[d], sizeof(driveLabel[d]), "DF%d:", d);
      items[n] = { driveLabel[d], diskName[d].c_str(), ui::ICON_FOLDER }; kind[n] = K_DRIVE; arg[n++] = d;
    }
    items[n] = { "Reset (power cycle)", nullptr, ui::ICON_RESET }; kind[n++] = K_RESET;
    settingItems(items + n);
    for (int i = 0; i < 3; i++) { kind[n + i] = K_SETTING; arg[n + i] = i; }
    n += 3;
    items[n] = { "Quit to home", nullptr, ui::ICON_QUIT }; kind[n++] = K_QUIT;

    const uint8_t k = ui::list(scr, items, n, &sel);
    if (k == KEY_ESC) break;
    if (kind[sel] == K_DRIVE && k == KEY_BACKSPACE) {   // eject, and stay in the menu
      core.insertDisk(arg[sel], "");
      continue;
    }
    if (kind[sel] == K_SETTING) {
      if (k == KEY_LEFT || k == KEY_RIGHT || k == KEY_ENTER) adjustSetting(arg[sel], k == KEY_ENTER ? KEY_RIGHT : k);
      continue;
    }
    if (k != KEY_ENTER) continue;
    if (kind[sel] == K_RESUME) break;
    if (kind[sel] == K_RESET) { core.reset(); break; }
    if (kind[sel] == K_QUIT) { result = MenuResult::Quit; break; }
    if (kind[sel] == K_SAVE) {
      std::string path;
      if (!snapPickSave(path)) continue;
      ui::message("Save snapshot", snapSave(core, path) ? "Saved" : "Save failed", 700);
      break;
    }
    if (kind[sel] == K_LOAD) {
      std::string path;
      if (!snapPick("Load snapshot", "Load it", path)) continue;
      if (snapLoad(core, path)) break;
      ui::message("Load snapshot", "Cannot load it", 1200);
      continue;
    }
    if (kind[sel] == K_DRIVE) {
      const int d = arg[sel];
      std::string disk;
      const int r = chooseDisk(core, driveLabel[d], core.diskPath(d), disk);
      if (r == 2) core.insertDisk(d, "");
      else if (r == 1 && !core.insertDisk(d, disk.c_str())) ui::message(driveLabel[d], "Not a usable disk", 900);
      continue;                       // the line now shows the new disk
    }
  }
  syncDrives(core);                   // also saves the settings
  ui::clearBackdrop();
  if (result == MenuResult::Resume) hal_panel_fill(0, 0, PANEL_W, PANEL_H, 0);
  return result;
}

// Ctrl-S / Ctrl-L: the startup's "Quick save" snapshot, no questions asked.
static void quickSave(const EmuCore &core) { snapSave(core, snapPath(kQuickName)); }
static void quickLoad(const EmuCore &core) { snapLoad(core, snapPath(kQuickName)); }

// The FPS meter lives in the black band above the game picture, so it never covers the game.
static void showFps(const EmuCore &core, uint32_t fps, uint32_t drawn, int skip, unsigned load) {
  char b[96], extra[40] = "";
  if (core.perfText) core.perfText(extra, sizeof(extra));
  // "und": times the sound ran dry since the last update; any is audible as noise or clicks. The
  // line has to fit 53 characters of the 6 px font.
  static uint32_t lastUnder = 0;
  const uint32_t under = hal_audio_underruns() - lastUnder;
  lastUnder += under;
  snprintf(b, sizeof(b), "%u fps %u drawn skip %d cpu %u%% und %u%s%s", (unsigned)fps, (unsigned)drawn,
           skip, load, (unsigned)under, extra[0] ? " " : "", extra);
  const int y = SCREEN_Y0 - 18;
  ui::fill(0, y, PANEL_W, 14, 0);
  ui::text(PANEL_W / 2, y + 7, b, load > 100 ? ui::kWarn : ui::kGood, 1, ui::MC);
  hal_panel_push(0, y, PANEL_W, 14, ui::canvas() + y * PANEL_W, PANEL_W);
#if defined(EMU_WEB)
  hal_web_status(1, b);
#endif
  hal_log("%s", b);
}

// The Kickstart the machine was started with in this run: uae4all reads it only once, so another
// one needs a restart of the whole firmware (the page reloads on the web).
static std::string s_bootKick;

// Starts the active startup's machine (g_settings: Kickstart, DF0:, DF1:), or a snapshot of it,
// and runs it until "Quit to home". false = it could not start (it has said why).
static bool runMachine(const EmuCore &core, const std::string &snapshot = std::string()) {
  if (!kickOk(g_settings.kickstart)) {
    // the startup's Kickstart is gone (or was never there): the only usable one on the card is
    // taken as it is, otherwise the picker opens
    std::vector<Kick> kicks = kickList();
    kicks.erase(std::remove_if(kicks.begin(), kicks.end(), [](const Kick &k) { return !k.ok; }), kicks.end());
    if (kicks.size() == 1) { g_settings.kickstart = kicks[0].rel; settingsSave(); }
    else if (!chooseKick() || !kickOk(g_settings.kickstart)) return false;
  }
  if (!s_bootKick.empty() && s_bootKick != g_settings.kickstart) {
    ui::message("New Kickstart", "Restarting to load it: start again", 2200);
    settingsSave();
    hal_reboot();
  }
  std::string df0 = g_settings.df0;
  if (!df0.empty() && fileSize(df0) != kAdfSize) {
    ui::message("DF0:", ("Not found: " + fileName(df0)).c_str(), 2000);
    return false;
  }
  if (!g_settings.hdf.empty() && fileSize(g_settings.hdf) < 32768) {
    ui::message("HD0:", ("Not found: " + fileName(g_settings.hdf)).c_str(), 2000);
    return false;
  }
  ui::message("Loading", *startup_name() ? startup_name() : "Amiga 500");
  if (!core.init() || !core.loadRom(df0.c_str())) {
    ui::message("Error", "Cannot start the Amiga", 1500);
    core.shutdown();
    return false;
  }
  s_bootKick = g_settings.kickstart;
  // DF1: as the startup has it (a disk left there by the last run of another startup goes)
  if (core.insertDisk && core.diskPath) {
    const char *now = core.diskPath(1);
    if (!g_settings.df1.empty()) core.insertDisk(1, g_settings.df1.c_str());   // a deleted disk is just skipped
    else if (now && now[0]) core.insertDisk(1, "");
  }
  if (!snapshot.empty()) {
    core.runFrame(false);             // the reset loadRom asked for happens here, not after the load
    if (!snapLoad(core, snapshot)) ui::message("Snapshot", "Cannot load it: the Amiga starts fresh", 1500);
  }
  hal_audio_volume(g_settings.volume);
  hal_panel_fill(0, 0, PANEL_W, PANEL_H, 0);

  uint32_t pad = 0, arrows = 0, mouseButtons = 0;
  bool ctrl = false;
  int mouseHeld = 0;   // frames the mouse has been moving, for acceleration
  showMode();
  // Drops everything the current mode holds (pad, buttons, Amiga keys), on a mode change, when
  // the menu opens and when the keyboard lost an event.
  auto releaseAll = [&]() {
    pad = arrows = mouseButtons = 0;
    mouseHeld = 0;
    if (core.keyEvent) core.keyEvent(0, false);
  };
  int phase = 0, autoSkip = 0, evalCount = 0;
  uint64_t drawnSum = 0, skippedSum = 0;
  uint32_t drawnN = 0, skippedN = 0;
  // auto skip backoff, in evaluations (seconds): when a step down to level k had to be undone
  // within 3 s, level k+1 is held for holdLen[k+1] seconds, doubling on each repeat.
  int evalSec = 0, downAt = -100, downTo = -1;
  int holdUntil[4] = {}, holdLen[4] = {};
  uint32_t fpsT0 = hal_millis(), fpsFrames = 0, fpsDrawn = 0;
  uint64_t fpsWork = 0;

  for (;;) {
    // input
    KeyEvent ev;
    bool menu = false;
    while (hal_key_poll(&ev)) {
      const bool down = ev.state != KEYSTATE_RELEASED;
      if (ev.code == KEY_RELEASE_ALL) { releaseAll(); ctrl = false; continue; }   // the keyboard lost an event
      if (ev.code == KEY_CTRL) ctrl = down;   // and falls through: Ctrl is also a button or a key
      if (ev.state == KEYSTATE_PRESSED && ctrl) {
        if (ev.code == KEY_ESC) { menu = true; continue; }
        if (ev.code == KEY_TAB) {
          releaseAll();
          s_mode = (InputMode)(((int)s_mode + 1) % 3);
          showMode();
          continue;
        }
        if (ev.code == KEY_PGUP) hal_reboot_to_loader();
        if (ev.code == KEY_F8) hal_reboot();
        if ((ctrl && tolower(ev.code) == 's') || ev.code == 0x13) { quickSave(core); continue; }
        if ((ctrl && tolower(ev.code) == 'l') || ev.code == 0x0C) { quickLoad(core); continue; }
      }
      if (ev.state == KEYSTATE_HELD) continue;   // the Amiga repeats keys itself
      const uint32_t arrow = arrowBit(ev.code);
      const bool isAlt = ev.code == KEY_ALT, isCtrl = ev.code == KEY_CTRL;
      if (s_mode == InputMode::Keyboard || !(arrow || isAlt || isCtrl)) {
        if (core.keyEvent) core.keyEvent(ev.code, down);
        continue;
      }
      if (arrow) { if (down) arrows |= arrow; else arrows &= ~arrow; }
      uint32_t btn = 0;
      if (s_mode == InputMode::Joystick) btn = isAlt ? 0 : isCtrl ? MOUSE_BTN_LEFT : 0;
      else btn = isAlt ? MOUSE_BTN_LEFT : isCtrl ? MOUSE_BTN_RIGHT : 0;
      if (btn) { if (down) mouseButtons |= btn; else mouseButtons &= ~btn; }
      if (s_mode == InputMode::Joystick && isAlt) { if (down) pad |= PAD_BTN_A; else pad &= ~PAD_BTN_A; }
    }
    if (menu) {
      releaseAll();
      ctrl = false;
      core.setInput(0, 0);
      if (core.mouseInput) core.mouseInput(0, 0, 0);
      if (gameMenu(core) == MenuResult::Quit) break;
      showMode();
      phase = autoSkip = evalCount = 0;
      drawnSum = skippedSum = 0; drawnN = skippedN = 0;
      continue;
    }
    // Joystick mode: the arrows are the stick. Mouse mode: they move the pointer, starting at
    // 1 pixel a frame for precise aiming and speeding up to 6 while held (about a second across).
    int dx = 0, dy = 0;
    if (s_mode == InputMode::Mouse && arrows) {
      const int step = 1 + (mouseHeld < 50 ? mouseHeld / 10 : 5);
      mouseHeld++;
      if (arrows & PAD_BTN_LEFT) dx -= step;
      if (arrows & PAD_BTN_RIGHT) dx += step;
      if (arrows & PAD_BTN_UP) dy -= step;
      if (arrows & PAD_BTN_DOWN) dy += step;
    } else {
      mouseHeld = 0;
    }
    uint32_t buttons = mouseButtons;
#if defined(EMU_WEB)
    // The page's mouse (touchpad, the pointer over the picture, the L/R buttons) works in every
    // input mode, as a real Amiga's mouse in port 1 does next to the joystick in port 2.
    hal_web_ui_pc();
    int wdx = 0, wdy = 0, wb = 0, wx = -1, wy = -1;
    if (hal_web_mouse(&wdx, &wdy, &wb)) { dx += wdx; dy += wdy; buttons |= (uint32_t)wb; }
    if (core.mouseTarget) {
      if (!hal_web_mouse_at(&wx, &wy)) wx = wy = -1;
      core.mouseTarget(wx, wy);
    }
#endif
    core.setInput(0, s_mode == InputMode::Joystick ? (pad | arrows) : 0);
    if (core.mouseInput) core.mouseInput(dx, dy, buttons);

    // frameskip: draw 1 frame in skip+1
    const int skip = g_settings.frameskip ? g_settings.frameskip : autoSkip;
    const bool draw = phase == 0;
    if (++phase > skip) phase = 0;

    const uint32_t t0 = hal_micros(), w0 = hal_audio_wait_us();
    core.runFrame(draw);
    const uint32_t work = (hal_micros() - t0) - (hal_audio_wait_us() - w0);

    // auto: every second, time drawn and skipped frames separately and predict the load of each
    // skip level, so it can step back down as soon as a lower one fits. A plain average with
    // hysteresis can't: on the Amiga a skipped frame still costs ~half a drawn one (the CPU and
    // chipset run anyway), so the load never fell under the old 60% threshold and a disk-loading
    // burst left it stuck at a high skip.
    if (draw) { drawnSum += work; drawnN++; } else { skippedSum += work; skippedN++; }
    if (++evalCount >= (int)core.frameRate()) {
      const uint32_t period = 1000000 / core.frameRate();
      const uint32_t d = drawnN ? (uint32_t)(drawnSum / drawnN) : 0;
      const uint32_t u = skippedN ? (uint32_t)(skippedSum / skippedN) : d;
      // Hysteresis: step up only when the current level is predicted over 97%, step down when
      // the level below is predicted under 92%. With a single threshold the PicoCalc flapped
      // between skip 0 and 1, since an Amiga frame drawn there costs ~89% of its 20 ms.
      auto load = [&](int k) { return (d + k * u) / (k + 1); };
      //
      // The prediction misses costs that only show at the lower level. With drawing on core 0, a
      // frame skipped at skip 1 absorbs the wait for the drawn one, so load(0) looks cheap; but at
      // skip 0, core 0 (drawing plus the panel push) falls behind on hires screens. Auto then cycled
      // 0 -> 1 -> 0 every couple of seconds, and the music audibly sped up and slowed down
      // (ProTracker 3.15). So a step down that had to be undone right away is held off, longer
      // each time it fails.
      evalSec++;
      if (autoSkip < 3 && load(autoSkip) > period * 97 / 100) {   // one step per second,
        if (autoSkip == downTo && evalSec - downAt <= 3) {        // bursts can't jump to 3
          int &len = holdLen[autoSkip + 1];
          len = len ? (len < 64 ? len * 2 : 64) : 8;
          holdUntil[autoSkip + 1] = evalSec + len;
        }
        autoSkip++;
      } else if (autoSkip > 0 && evalSec >= holdUntil[autoSkip] && load(autoSkip - 1) < period * 92 / 100) {
        autoSkip--;
        downTo = autoSkip; downAt = evalSec;
      }
      evalCount = 0;
      drawnSum = skippedSum = 0; drawnN = skippedN = 0;
    }

    fpsFrames++;
    fpsWork += work;
    if (draw) fpsDrawn++;
    if (g_settings.showFps && hal_millis() - fpsT0 >= 1000) {
      const uint32_t ms = hal_millis() - fpsT0;
      // load: emulation time (without waiting for audio) against the real-time budget
      const unsigned load = (unsigned)(fpsWork * core.frameRate() / 10000 / fpsFrames);
      showFps(core, fpsFrames * 1000 / ms, fpsDrawn * 1000 / ms, skip, load);
      fpsT0 = hal_millis(); fpsFrames = fpsDrawn = 0; fpsWork = 0;
    }
  }
  hal_audio_silence();
  syncDrives(core);   // a snapshot loaded with Ctrl-L may have changed them
  core.shutdown();
  return true;
}

// ------------------------------------------------------------------------------------------------
// startups (as pico-mac's): the home menu lists them; each has its own screen
// ------------------------------------------------------------------------------------------------
// The hard disk: an .hdf image (a plain one, or one with a Rigid Disk Block), at least 32 KB.
// Kickstart 1.3 boots and mounts it only if its partitions are OFS (it has no FFS in ROM).
static bool acceptHdf(const std::string &path, std::string &tag) {
  const long n = fileSize(path);
  if (n < 32768) return false;
  char buf[16];
  snprintf(buf, sizeof buf, "%ldM", (n + (1 << 19)) >> 20);
  tag = buf;
  return true;
}

static void chooseHdf() {
  ui::Item items[2];
  int n = 0;
  items[n++] = { "Choose an image", nullptr, ui::ICON_FOLDER, "An .hdf from the card" };
  if (!g_settings.hdf.empty()) items[n++] = { "Remove", nullptr, ui::ICON_EXIT, "No hard disk" };
  const std::string sub = "Now: " + (g_settings.hdf.empty() ? std::string("None") : fileName(g_settings.hdf));
  ui::Screen scr;
  scr.title = "HD0:";
  scr.subtitle = sub.c_str();
  scr.hints = "Enter|Select;Esc|Back";
  int sel = 0;
  for (;;) {
    const uint8_t k = ui::list(scr, items, n, &sel);
    if (k == KEY_ESC || k == KEY_BACKSPACE) return;
    if (k != KEY_ENTER) continue;
    if (sel == 1) { g_settings.hdf.clear(); settingsSave(); return; }
    BrowseOpts o;
    o.title = "Hard disk image";
    o.accept = acceptHdf;
    o.exts = ".hdf";
    std::string path;
    if (browseRom(kAmiga, path, &o)) { g_settings.hdf = path; settingsSave(); return; }
  }
}

// A yes/no box: true = the first answer.
static bool confirm(const char *title, const char *yes, const char *no) {
  ui::Item items[2] = { { yes, nullptr, ui::ICON_EXIT }, { no, nullptr, ui::ICON_UP } };
  ui::Screen scr;
  scr.title = title;
  scr.hints = "Enter|Select;Esc|Back";
  int sel = 1;
  return ui::list(scr, items, 2, &sel) == KEY_ENTER && sel == 0;
}

// A drive of the startup: choose a disk or eject it.
static void chooseDrive(int drive) {
  std::string &path = drive ? g_settings.df1 : g_settings.df0;
  std::string out;
  const int r = chooseDisk(kAmiga, drive ? "DF1:" : "DF0:", path, out);
  if (r == 0) return;
  path = r == 1 ? out : std::string();
  settingsSave();
}

// A startup's screen: Start, its snapshots, the Kickstart and the drives, then Rename and Delete.
// Every change is saved into the startup at once (settingsSave). true = the Amiga ran (the home
// list comes back after it).
static bool startupScreen(const std::string &path, bool canDelete) {
  if (!startup_open(path)) { ui::message("Error", "Cannot read the startup", 1500); return false; }
  ui::Screen scr;
  scr.hints = "Enter|Select;Bs|Eject;Esc|Back";
  int sel = 0;
  enum { S_START, S_SNAP, S_DF0, S_DF1, S_HDF, S_KICK, S_RENAME, S_DELETE };
  bool ran = false;
  while (!ran) {
    ui::Item items[9];
    int kind[9];
    int n = 0;
    const std::string df0 = g_settings.df0.empty() ? "Empty" : fileName(g_settings.df0);
    const std::string df1 = g_settings.df1.empty() ? "Empty" : fileName(g_settings.df1);
    const std::string hdf = g_settings.hdf.empty() ? "None" : fileName(g_settings.hdf);
    std::string kick = "Missing";
    if (kickOk(g_settings.kickstart)) {
      kick = fileName(g_settings.kickstart);
      const size_t dot = kick.find_last_of('.');
      if (dot != std::string::npos && dot > 0) kick.resize(dot);
    }
    char snaps[8];
    snprintf(snaps, sizeof snaps, "%u", (unsigned)snapList().size());
    scr.title = startup_name();
    scr.subtitle = kAmiga.name;
    items[n] = { "Start the Amiga", nullptr, ui::ICON_PLAY }; kind[n++] = S_START;
    items[n] = { "Snapshots", snaps, ui::ICON_LOAD, "Start from one, or delete one" }; kind[n++] = S_SNAP;
    items[n] = { "DF0:", df0.c_str(), ui::ICON_SAVE, "The Amiga boots from it" }; kind[n++] = S_DF0;
    items[n] = { "DF1:", df1.c_str(), ui::ICON_LOAD, "The external drive" }; kind[n++] = S_DF1;
    items[n] = { "HD0:", hdf.c_str(), ui::ICON_SAVE, "Hard disk image (.hdf), read at start" }; kind[n++] = S_HDF;
    items[n] = { "Kickstart", kick.c_str(), ui::ICON_CART, "The ROM it boots (picoamiga/roms)" }; kind[n++] = S_KICK;
    items[n] = { "Rename", nullptr, ui::ICON_GEAR }; kind[n++] = S_RENAME;
    if (canDelete) { items[n] = { "Delete", nullptr, ui::ICON_EXIT, "Only this startup: the disks stay" }; kind[n++] = S_DELETE; }

    const uint8_t k = ui::list(scr, items, n, &sel);
    if (k == KEY_ESC) break;
    if (k == KEY_BACKSPACE) {
      if (kind[sel] == S_DF0 || kind[sel] == S_DF1 || kind[sel] == S_HDF) {   // eject
        (kind[sel] == S_DF0 ? g_settings.df0 : kind[sel] == S_DF1 ? g_settings.df1 : g_settings.hdf).clear();
        settingsSave();
        continue;
      }
      break;
    }
    if (k != KEY_ENTER) continue;
    switch (kind[sel]) {
      case S_START:
        settingsSave();
        ran = runMachine(kAmiga);
        break;
      case S_SNAP: {
        std::string snap;
        if (snapPick("Snapshots", "Start from it", snap)) ran = runMachine(kAmiga, snap);
        break;
      }
      case S_DF0: chooseDrive(0); break;
      case S_DF1: chooseDrive(1); break;
      case S_HDF: chooseHdf(); break;
      case S_KICK: chooseKick(); break;
      case S_RENAME: {
        char buf[29];
        snprintf(buf, sizeof buf, "%s", startup_name());
        if (ui::editText("Rename", "Its name on the home menu", buf, sizeof buf) && buf[0] && !startup_rename(buf))
          ui::message("Error", "Cannot write the startup", 1500);
        break;
      }
      case S_DELETE:
        if (confirm("Delete this startup?", "Delete", "Keep it")) {
          if (!startup_delete()) ui::message("Error", "Cannot delete the startup", 1500);
          return false;
        }
        break;
    }
  }
  startup_close();
  return ran;
}

// The home menu (as pico-mac's): the startups, Create new startup, Settings.
static void home() {
  static int sel = -1;
  for (;;) {
    const std::vector<Startup> st = startups_list();
    const int ns = (int)st.size();
#if defined(EMU_WEB)
    const int top = 1;                    // the browser's Files row first: the Kickstart and disks come in there
#else
    const int top = 0;
#endif
    const int rowNew = top + ns, rowSettings = rowNew + 1;
#if defined(BOARD_PICOCALC_P4)
    const int rowLoader = rowNew + 2, rows = rowNew + 3;
#elif defined(BOARD_DESKTOP)
    const int rowLoader = rowNew + 2, rows = rowNew + 3;      // Quit
#else
    const int rowLoader = -1, rows = rowNew + 2;
#endif
    if (sel < 0) {                        // the startup last chosen
      sel = top;
      for (int i = 0; i < ns; i++)
        if (st[i].file == g_settings.startup) sel = top + i;
    }
    if (sel >= rows) sel = rows - 1;
    std::vector<std::string> lines(ns);
    std::vector<ui::Item> items(rows);
    for (int i = 0; i < ns; i++) {
      lines[i] = startup_summary(st[i].path);
      items[top + i] = { st[i].name.c_str(), nullptr, ui::ICON_PLAY, lines[i].c_str() };
    }
#if defined(EMU_WEB)
    items[0] = { "Files", nullptr, ui::ICON_FOLDER, "Upload Kickstart and disks, download snapshots" };
#endif
    items[rowNew] = { "Create new startup", nullptr, ui::ICON_FOLDER, "A named Amiga: Kickstart, DF0:, DF1:, HD0:" };
    items[rowSettings] = { "Settings", nullptr, ui::ICON_GEAR, "Volume, frameskip, FPS meter" };
#if defined(BOARD_PICOCALC_P4)
    items[rowLoader] = { "Back to the loader", nullptr, ui::ICON_EXIT, "The esp32loader menu" };
#elif defined(BOARD_DESKTOP)
    items[rowLoader] = { "Quit", nullptr, ui::ICON_EXIT, "Close the window" };
#endif
    ui::Screen scr;
    scr.title = "pico-amiga";
    scr.subtitle = "Startups";
    scr.logo = true;
    scr.hints = "Enter|Select;Ctrl+Esc|Menu in the Amiga";
    const uint8_t k = ui::list(scr, items.data(), rows, &sel);
    if (k != KEY_ENTER) continue;
#if defined(EMU_WEB)
    if (sel == 0) { hal_web_files(); continue; }
#endif
    if (sel >= top && sel < top + ns) {
      g_settings.startup = st[sel - top].file;
      settingsSave();
      startupScreen(st[sel - top].path, ns > 1);
      sel = -1;                           // renamed (re-sorted) or deleted: find it again
      continue;
    }
    if (sel == rowNew) {
      char buf[29] = "New startup";
      if (!ui::editText("Create new startup", "Its name on the home menu", buf, sizeof buf) || !buf[0]) continue;
      const std::string path = startup_create(buf);
      if (path.empty()) { ui::message("Error", "Cannot write the startup (card full?)", 2000); continue; }
      g_settings.startup = path.substr(path.find_last_of('/') + 1);
      settingsSave();
      sel = -1;
      startupScreen(path, true);
      continue;
    }
    if (sel == rowSettings) { settingsMenu(); continue; }
#if defined(BOARD_DESKTOP)
    if (sel == rowLoader) exit(0);
#else
    if (sel == rowLoader) hal_reboot_to_loader();
#endif
  }
}

// ------------------------------------------------------------------------------------------------
void app_setup() {
  hal_init();
  if (!ui::begin()) { hal_log("out of memory for the UI canvas"); for (;;) hal_delay(1000); }
  hal_panel_fill(0, 0, PANEL_W, PANEL_H, 0);
  if (hal_sd_mounted()) settingsLoad();
  hal_audio_volume(g_settings.volume);
}

void app_loop() {
  if (!hal_sd_mounted()) {
    ui::drawBackground();
    ui::message("No SD card", "Insert a card with /picoamiga and restart", 0);
    for (;;) ui::waitKey();   // its hotkeys still reach the loader / restart
  }
#if defined(BOARD_DESKTOP)
  if (const char *rom = getenv("AMIGA_ROM")) {                                        // test hook: boot this
    g_settings.df0 = rom;                                                             // disk (no startup)
    g_settings.df1 = getenv("AMIGA_DF1") ? getenv("AMIGA_DF1") : "";
    g_settings.hdf = getenv("AMIGA_HDF") ? getenv("AMIGA_HDF") : "";
    runMachine(kAmiga);
    exit(0);
  }
#endif
  home();
}
