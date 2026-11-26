// app.cpp -- the frontend (from emu16): opens straight into the disk browser (Esc there gives
// settings and exit), then runs the game loop with keyboard-to-joystick mapping and frameskip, and
// the in-game menu.
//
// Keys in game:   Ctrl-Tab cycles the input mode, shown under the picture:
//                   Joystick: arrows = joystick, Alt = fire, Ctrl = left mouse button
//                   Mouse:    arrows move the pointer (accelerating), Alt = left, Ctrl = right button
//                   Keyboard: arrows, Alt and Ctrl are Amiga keys too
//                 In every mode all other keys type on the Amiga keyboard.
//                 Ctrl-Esc = menu, Ctrl-S = quick save, Ctrl-L = quick load. Every in-game hotkey
//                 needs Ctrl, so plain keys (Esc, F1-F10, ...) stay free for the Amiga.
// Anywhere:       Ctrl-Shift-Up (arrives as PgUp) = esp32loader, Ctrl-Shift-F3 (arrives as F8) = restart
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <string>
#include "app.h"
#include "ui.h"
#include "browser.h"
#include "settings.h"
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
// game
// ------------------------------------------------------------------------------------------------
static const int kMaxDrives = 4;

static std::string gameFile(const std::string &rom, const char *ext) {
  const size_t s = rom.find_last_of('/');
  std::string base = s == std::string::npos ? rom : rom.substr(s + 1);
  const size_t dot = base.find_last_of('.');
  if (dot != std::string::npos) base.erase(dot);
  return sdPath("picoamiga/states/") + base + ext;
}
static std::string statePath(const std::string &rom) { return gameFile(rom, ".st0"); }

// The disks left in the drives, kept per game (named after the disk picked in the browser) in a
// ".dsk" file of "n path" lines and put back the next time the game starts, so e.g. ProTracker
// comes back with its module disk. The machine boots from the remembered DF0: disk, so a game
// left on disk 2 there starts from disk 2; ejecting DF0: brings back the browser's pick next time.
static void saveDisks(const EmuCore &core, const std::string &rom) {
  if (!core.insertDisk || !core.diskPath) return;
  std::string lines;
  for (int d = 0; d < kMaxDrives; d++) {
    const char *p = core.diskPath(d);
    if (!p) break;
    if (p[0]) lines += std::to_string(d) + " " + p + "\n";
  }
  const std::string path = gameFile(rom, ".dsk");
  if (lines.empty()) { remove(path.c_str()); return; }
  makeDirs(sdPath("picoamiga/states"));
  if (FILE *f = fopen(path.c_str(), "wb")) { fputs(lines.c_str(), f); fclose(f); }
}

static void readDisks(const std::string &rom, std::string disks[kMaxDrives]) {
  FILE *f = fopen(gameFile(rom, ".dsk").c_str(), "rb");
  if (!f) return;
  char line[300];
  while (fgets(line, sizeof(line), f)) {
    line[strcspn(line, "\r\n")] = 0;
    const int d = atoi(line);
    const char *sp = strchr(line, ' ');
    if (d >= 0 && d < kMaxDrives && sp && sp[1]) disks[d] = sp + 1;
  }
  fclose(f);
}

static bool saveState(const EmuCore &core, const std::string &rom) {
  makeDirs(sdPath("picoamiga/states"));
  const std::string p = statePath(rom);
  FILE *f = fopen(p.c_str(), "wb");
  if (!f) return false;
  const bool ok = core.saveState(f);
  fclose(f);
  hal_log("state %s %s", ok ? "saved to" : "FAILED", p.c_str());
  return ok;
}

static bool loadState(const EmuCore &core, const std::string &rom) {
  FILE *f = fopen(statePath(rom).c_str(), "rb");
  if (!f) return false;
  const bool ok = core.loadState(f);
  fclose(f);
  return ok;
}

enum class MenuResult { Resume, Quit };

static std::string gameTitle(const std::string &rom) {
  const size_t s = rom.find_last_of('/');
  std::string base = s == std::string::npos ? rom : rom.substr(s + 1);
  const size_t dot = base.find_last_of('.');
  if (dot != std::string::npos) base.erase(dot);
  return base;
}

static MenuResult gameMenu(const EmuCore &core, const std::string &rom) {
  hal_audio_silence();
  hal_video_wait();
  ui::setBackdrop(hal_video_front());
  const std::string title = gameTitle(rom);
  ui::Screen scr;
  scr.title = title.c_str();
  scr.subtitle = core.name;
  // Disk-based cores get one line per drive ("DF0:  turrican"), so the items after them are
  // placed at run time.
  int drives = 0;
  if (core.insertDisk && core.diskPath)
    while (drives < kMaxDrives && core.diskPath(drives)) drives++;
  scr.hints = drives ? "Enter|Select;<>|Change;Bs|Eject;Esc|Resume" : "Enter|Select;<>|Change;Esc|Resume";
  const int iDisk = 4, iSet = iDisk + drives, iQuit = iSet + 3, n = iQuit + 1;
  int sel = 0;
  MenuResult result = MenuResult::Resume;
  for (;;) {
    ui::Item items[8 + kMaxDrives];
    char driveLabel[kMaxDrives][8];
    std::string diskName[kMaxDrives];
    items[0] = { "Resume", nullptr, ui::ICON_PLAY };
    items[1] = { "Reset", nullptr, ui::ICON_RESET };
    items[2] = { "Save state", nullptr, ui::ICON_SAVE };
    items[3] = { "Load state", nullptr, ui::ICON_LOAD };
    for (int d = 0; d < drives; d++) {
      const char *p = core.diskPath(d);
      diskName[d] = p && p[0] ? gameTitle(p) : "empty";
      if (diskName[d].size() > 30) diskName[d] = diskName[d].substr(0, 28) + "..";   // fits beside "DF0:"
      snprintf(driveLabel[d], sizeof(driveLabel[d]), "DF%d:", d);
      items[iDisk + d] = { driveLabel[d], diskName[d].c_str(), ui::ICON_FOLDER };
    }
    settingItems(items + iSet);
    items[iQuit] = { "Quit game", nullptr, ui::ICON_QUIT };
    const uint8_t k = ui::list(scr, items, n, &sel);
    if (k == KEY_ESC) break;
    if (sel >= iDisk && sel < iSet && k == KEY_BACKSPACE) {   // eject, and stay in the menu
      core.insertDisk(sel - iDisk, "");
      continue;
    }
    if (sel >= iSet && sel < iSet + 3) {
      if (k == KEY_LEFT || k == KEY_RIGHT || k == KEY_ENTER) adjustSetting(sel - iSet, k == KEY_ENTER ? KEY_RIGHT : k);
      continue;
    }
    if (k != KEY_ENTER) continue;
    if (sel == 0) break;
    if (sel == 1) { core.reset(); break; }
    if (sel == 2) { ui::message("Save state", saveState(core, rom) ? "Saved" : "Save failed", 600); break; }
    if (sel == 3) {
      if (loadState(core, rom)) break;
      ui::message("Load state", "No state for this game", 900);
      continue;
    }
    if (sel >= iDisk && sel < iSet) {
      std::string disk;
      if (!browseRom(core, disk)) continue;          // Esc: back to this menu
      if (core.insertDisk(sel - iDisk, disk.c_str())) continue;   // the line now shows the new disk
      ui::message(items[sel].label, "Not a usable disk", 900);
      continue;
    }
    if (sel == iQuit) { result = MenuResult::Quit; break; }
  }
  settingsSave();
  saveDisks(core, rom);
  ui::clearBackdrop();
  if (result == MenuResult::Resume) hal_panel_fill(0, 0, PANEL_W, PANEL_H, 0);
  return result;
}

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
  hal_log("%s", b);
}

static void runGame(const EmuCore &core, const std::string &rom) {
  ui::message("Loading", gameTitle(rom).c_str());
  std::string disks[kMaxDrives];
  if (core.insertDisk) readDisks(rom, disks);
  // A remembered DF0: disk that has since been deleted falls back to the one picked.
  const bool booted = core.init() && ((!disks[0].empty() && disks[0] != rom && core.loadRom(disks[0].c_str())) ||
                                      core.loadRom(rom.c_str()));
  if (!booted) {
    ui::message("Error", "Cannot load this ROM", 1500);
    core.shutdown();
    return;
  }
  for (int d = 1; d < kMaxDrives; d++)
    if (!disks[d].empty()) core.insertDisk(d, disks[d].c_str());   // a deleted disk is just skipped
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
        if ((ctrl && tolower(ev.code) == 's') || ev.code == 0x13) { saveState(core, rom); continue; }
        if ((ctrl && tolower(ev.code) == 'l') || ev.code == 0x0C) { loadState(core, rom); continue; }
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
      if (gameMenu(core, rom) == MenuResult::Quit) break;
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
    core.setInput(0, s_mode == InputMode::Joystick ? (pad | arrows) : 0);
    if (core.mouseInput) core.mouseInput(dx, dy, mouseButtons);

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
  saveDisks(core, rom);   // a state loaded with Ctrl-L may have changed them
  core.shutdown();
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
    ui::message("No SD card", "Insert a card with /roms/amiga and restart", 0);
    for (;;) ui::waitKey();   // its hotkeys still reach the loader / restart
  }
#if defined(BOARD_DESKTOP)
  if (const char *rom = getenv("AMIGA_ROM")) {                                        // test hook
    runGame(kAmiga, rom);
    exit(0);
  }
#endif
  // There is only one machine, so the app opens straight into the disk browser.
  std::string rom;
  while (browseRom(kAmiga, rom)) {
    settingsSave();
    runGame(kAmiga, rom);
  }

  // Esc in the browser: the rest of the old home menu. Esc here goes back to the browser.
  static int sel = 0;
  ui::Item items[3];
  items[0] = { "Disks", nullptr, ui::ICON_PAD, "ADF images in /roms/amiga" };
  items[1] = { "Settings", nullptr, ui::ICON_GEAR, "Volume, frameskip, FPS meter" };
#if defined(BOARD_DESKTOP)
  items[2] = { "Quit", nullptr, ui::ICON_EXIT, "Close the window" };
#else
  items[2] = { "Exit to loader", nullptr, ui::ICON_EXIT, "Back to the esp32loader menu" };
#endif
  ui::Screen scr;
  scr.title = "pico-amiga";
  scr.subtitle = "AMIGA 500";
  scr.hints = "Up/Dn|Move;Enter|Select;Esc|Disks";
  scr.logo = true;
  if (ui::list(scr, items, 3, &sel) != KEY_ENTER) return;
  if (sel == 1) settingsMenu();
  else if (sel == 2) hal_reboot_to_loader();
}
