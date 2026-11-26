// uae_port.cpp -- the platform layer uae4all expects (video, sound, joystick, "GUI" hooks), written
// against pico-amiga's HAL instead of SDL. It replaces upstream uae4all-rpi's retrogfx.cpp,
// sound_retro.cpp and gui.cpp (libretro glue by Chips, GPL-2), which this file is based on.
//
// Copyright (C) 2026 hexadevti. GPL-2.0-or-later, see LICENSE.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "uae4all/sysconfig.h"
#include "uae4all/include/sysdeps.h"
#include "uae4all/config.h"
#include "uae4all/include/uae.h"
#include "uae4all/include/options.h"
#include "uae4all/include/memory.h"
#include "uae4all/include/custom.h"
#include "uae4all/include/xwin.h"
#include "uae4all/include/drawing.h"
#include "uae4all/include/audio.h"
#include "uae4all/include/gensound.h"
#include "uae4all/include/sound.h"
#include "uae4all/include/gui.h"
#include "uae4all/include/joystick.h"
#include "uae4all/include/keyboard.h"
#include "uae4all/include/keybuf.h"
#include "uae4all/m68k/m68k_intrf.h"
#include "uae_port_api.h"
#include "../hal/hal.h"
#include "../../core.h"

// ---------------------------------------------------------------------------------------------
// Settings the upstream menu used to own. Fixed for now; the frontend's settings can drive them.
int mainMenu_vpos = 1;       // vertical crop in units of 8 lines (custom.cpp)
int mainMenu_sound = 1;
int mainMenu_frameskip = 0;  // 0 = draw every frame; the frontend does its own frame skipping
int mainMenu_throttle = 0;   // m68k_speed 0: exact. 2..6 are speed hacks that skip scanlines.
int mainMenu_autosave = 0;   // never write .ads disk-change files next to the ADF

char uae4all_image_file[128];
char uae4all_image_file2[128];

extern "C" uint32_t uae_port_ticks(void) { return hal_millis(); }

// ---------------------------------------------------------------------------------------------
// Big tables. Upstream has them as static arrays (about 9 MB), but the P4 links .bss into ~500 KB
// of internal SRAM, so under PICOAMIGA they are pointers filled here, before real_main. This
// runs after the HAL is up, so the drivers already have their internal RAM.
extern "C" void *uae_port_alloc(size_t n, int fast) {
  void *p = fast ? hal_alloc_fast(n) : hal_alloc_big(n);
  if (!p) { hal_log("uae: out of memory allocating %u bytes", (unsigned)n); abort(); }
  return p;
}

void disk_alloc_tables(void);

void uae_port_alloc_tables(void) {
  if (cpufunctbl_p) return;
  // The opcode dispatch table is read on every instruction: internal RAM if it fits.
  cpufunctbl_p = (cpuop_func *(*)[65536])uae_port_alloc(sizeof *cpufunctbl_p, 1);
  mem_banks_p = (addrbank *(*)[65536])uae_port_alloc(sizeof *mem_banks_p, 0);
  baseaddr = (uae_u8 **)uae_port_alloc(65536 * sizeof(uae_u8 *), 0);
  spixels_p = (uae_u16 (*)[MAX_SPR_PIXELS * 2])uae_port_alloc(sizeof *spixels_p, 0);
  spixstate_p = (union sps_union *)uae_port_alloc(sizeof *spixstate_p, 0);
  color_tables_p = (struct color_entry (*)[2][(MAXVPOS + 1) * 2])uae_port_alloc(sizeof *color_tables_p, 0);
  line_data_p = (uae_u8 (*)[(MAXVPOS + 1) * 2][MAX_PLANES * MAX_WORDS_PER_LINE * 2])
      uae_port_alloc(sizeof *line_data_p, 0);
  disk_alloc_tables();
}

// ---------------------------------------------------------------------------------------------
// Video. The core draws a PICOAMIGA_GFX_W x _H (320x240, or 640x256 on the web) RGB565 picture into gfx_mem, which is pointed at the HAL's
// back buffer for each drawn frame (the buffer allocated here is only used until the first one).
int need_frameskip = 0;
Uint32 uae4all_numframes = 0;
int prefs_gfx_framerate, changed_gfx_framerate;
char *gfx_mem = NULL;
unsigned gfx_rowbytes = 0;
// drawing.cpp's adaptive frameskip reads this table; with prefs_gfx_framerate >= 0 it never
// indexes it, but the symbol has to exist.
static int s_tabla_ajuste[64];
int *tabla_ajuste = s_tabla_ajuste;

// Set by the vsync hook so the patched m68k_go returns once per emulated frame.
int uae4all_frame_end = 0;
int uae_port_render_next = 1;

// Drawing on the HAL worker (see uae_port.h). The job draws straight into the HAL's back buffer
// (drawing.cpp points gfx_mem there, uae_port_draw_target); only this core submits, so the
// frontend never races the worker for the display. A job started at frame N's vsync is shown at
// frame N+1's.
static void (*s_drawFn)(void);
static bool s_drawPending;
// For the FPS meter: time the worker spends drawing, and time this core then waits for it.
static uint32_t s_drawUs, s_drawN, s_waitUs, s_vsyncN;

static void drawJob(void *) {
  const uint32_t t0 = hal_micros();
  s_drawFn();
  s_drawUs += hal_micros() - t0;
  s_drawN++;
}

// The HAL frame has the same layout as gfx_mem (VIDEO_W x VIDEO_H RGB565) and is free from
// the last submit until the next, which is exactly the time the job runs.
char *uae_port_draw_target(void) { return (char *)hal_video_back(); }

void uae_port_draw_start(void (*draw)(void)) {
  s_drawFn = draw;
  s_drawPending = true;
  hal_worker_run(drawJob, nullptr);
}

void uae_port_draw_finish(void) {
  const uint32_t t0 = hal_micros();
  hal_worker_wait();
  s_waitUs += hal_micros() - t0;
  s_vsyncN++;
  if (s_drawPending) {
    s_drawPending = false;
    hal_video_submit(0, SCREEN_H);
  }
}

// "dD wW": ms the worker takes per drawn frame, ms this core waits for it per frame.
void uae_port_perf_text(char *buf, int n) {
  const uint32_t d = s_drawN ? s_drawUs / s_drawN : 0, w = s_vsyncN ? s_waitUs / s_vsyncN : 0;
  snprintf(buf, n, "d%u.%u w%u.%u", (unsigned)(d / 1000), (unsigned)(d / 100 % 10),
           (unsigned)(w / 1000), (unsigned)(w / 100 % 10));
  s_drawUs = s_drawN = s_waitUs = s_vsyncN = 0;
}

void flush_screen(void) {}
int lockscr(void) { return 1; }
void unlockscr(void) {}
int needmousehack(void) { return 0; }

// Called from vsync_handler once per frame, drawn or skipped, before the joystick is read.
void handle_events(void) {
  uae4all_frame_end = 1;
  set_special(SPCFLAG_BRK);
}

int graphics_setup(void) {
  static_assert(PICOAMIGA_GFX_W == VIDEO_W && PICOAMIGA_GFX_H == VIDEO_H, "the core draws into the HAL frame");
  if (!gfx_mem) gfx_mem = (char *)hal_alloc_big(PICOAMIGA_GFX_W * PICOAMIGA_GFX_H * 2);
  if (!gfx_mem) return 0;
  gfx_rowbytes = PICOAMIGA_GFX_W * 2;
  // RGB565, same layout as the HAL frame buffer. The core writes two pixels at a time, so each
  // colour is duplicated into both halves of a 32-bit word.
  alloc_colors64k(5, 6, 5, 11, 5, 0);
  for (int i = 0; i < 4096; i++) xcolors[i] = xcolors[i] * 0x00010001;
  return 1;
}

void graphics_leave(void) {}

int check_prefs_changed_gfx(void) {
  static int last_vpos = 0;
  const int ret = (last_vpos != mainMenu_vpos);
  last_vpos = mainMenu_vpos;
  return ret;
}

// ---------------------------------------------------------------------------------------------
// Sound. audio.cpp writes mono s16 samples at sound_rate into sndbuffer and calls
// finish_sound_buffer when SNDBUFFER_LEN bytes are full; the rest goes out at frame end.
int produce_sound = 0;
int changed_produce_sound = 0;
unsigned int sound_rate = UAE_PORT_SOUND_RATE;
unsigned int wrcnt = 0, cnt = 0;   // drawing.cpp's frameskip statistics; unused here

static uae_u16 sndbuffer[SNDBUFFER_LEN + 32];
uae_u16 *sndbufpt = sndbuffer;
uae_u16 *render_sndbuff = sndbuffer;

// Sample period in event cycles, per CPU speed setting (copied from upstream sound_retro.cpp).
void sound_default_evtime(void) {
  const int pal = beamcon0 & 0x20;
  switch (m68k_speed) {
    case 6:
      scaled_sample_evtime = (unsigned)(MAXHPOS_PAL * MAXVPOS_PAL * VBLANK_HZ_PAL * CYCLE_UNIT / 1.86) / sound_rate;
      break;
    case 5:
    case 4:
      if (pal) scaled_sample_evtime = (MAXHPOS_PAL * 244 * VBLANK_HZ_PAL * CYCLE_UNIT) / sound_rate;
      else     scaled_sample_evtime = (MAXHPOS_NTSC * 255 * VBLANK_HZ_NTSC * CYCLE_UNIT) / sound_rate;
      break;
    case 3:
    case 2:
      if (pal) scaled_sample_evtime = (MAXHPOS_PAL * 270 * VBLANK_HZ_PAL * CYCLE_UNIT) / sound_rate;
      else     scaled_sample_evtime = (MAXHPOS_NTSC * 255 * VBLANK_HZ_NTSC * CYCLE_UNIT) / sound_rate;
      break;
    case 1:
    default:
      if (pal) scaled_sample_evtime = (MAXHPOS_PAL * 313 * VBLANK_HZ_PAL * CYCLE_UNIT) / sound_rate;
      else     scaled_sample_evtime = (MAXHPOS_NTSC * MAXVPOS_NTSC * VBLANK_HZ_NTSC * CYCLE_UNIT) / sound_rate + 1;
      break;
  }
  schedule_audio();
}

// The A500's analog output stage, which real games are mixed for and which hides the images of
// Paula's sample-and-hold output: a fixed one-pole RC low-pass (~4.4 kHz), then the "LED" filter,
// a two-pole Butterworth (~3.3 kHz) switched in while the power LED is lit (CIA-A PRA bit 1;
// Kickstart turns it on, some games turn it off for brighter sound). Both run all the time so
// switching the LED filter doesn't start from a stale state.
struct OutputFilter {
  float rcA, rc = 0;                         // one-pole: rc += rcA * (x - rc)
  float b0, b1, b2, a1, a2;                  // biquad, RBJ cookbook low-pass, Q = 1/sqrt(2)
  float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  OutputFilter() {
    const float fs = UAE_PORT_SOUND_RATE, pi = 3.14159265f;
    rcA = 1.0f - expf(-2.0f * pi * 4420.0f / fs);
    const float w = 2.0f * pi * 3275.0f / fs, al = sinf(w) / (2.0f * 0.70710678f), c = cosf(w);
    const float a0 = 1.0f + al;
    b0 = (1.0f - c) / 2.0f / a0; b1 = (1.0f - c) / a0; b2 = b0;
    a1 = -2.0f * c / a0;         a2 = (1.0f - al) / a0;
  }
  int16_t run(int16_t in, bool led) {
    rc += rcA * ((float)in - rc);
    const float y = b0 * rc + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1; x1 = rc; y2 = y1; y1 = y;
    const float o = led ? y : rc;
    return (int16_t)(o > 32767.0f ? 32767 : o < -32768.0f ? -32768 : (int)o);
  }
};
static OutputFilter s_filter;

static void writeSamples(void) {
  const int n = (int)(sndbufpt - render_sndbuff);
  int16_t *p = (int16_t *)render_sndbuff;
  const bool led = gui_data.powerled != 0;
  for (int i = 0; i < n; i++) p[i] = s_filter.run(p[i], led);
  if (n > 0) hal_audio_write(p, n);
  sndbufpt = render_sndbuff = sndbuffer;
}

void finish_sound_buffer(void) { writeSamples(); }
void uae_port_flush_audio(void) { writeSamples(); }

int setup_sound(void) { return 1; }
void close_sound(void) {}
int init_sound(void) {
  sndbufpt = render_sndbuff = sndbuffer;
  scaled_sample_evtime_ok = 1;
  sound_available = 1;
  sound_default_evtime();
  return 1;
}
void pause_sound(void) {}
void resume_sound(void) {}
void uae4all_init_sound(void) {}
void uae4all_pause_music(void) {}
void uae4all_resume_music(void) {}
void uae4all_play_click(void) {}

// ---------------------------------------------------------------------------------------------
// Joystick and mouse. Port 2 (nr 0) is the game joystick and takes the pad; port 1 (nr 1) is the
// mouse port, whose fire button is the left mouse button. The right button is a POTGO line the
// core reads from buttonstate[2]. Movement goes through lastmx/lastmy: in UAE's normal_mouse
// state the core turns their change since the last JOY0DAT read into mouse counter steps.
static uint32_t s_pad, s_mouseButtons;

void uae_port_set_pad(uint32_t bits) { s_pad = bits; }

void uae_port_mouse(int dx, int dy, uint32_t buttons) {
  lastmx += dx;
  lastmy += dy;
  s_mouseButtons = buttons;
  buttonstate[2] = (buttons & MOUSE_BTN_RIGHT) ? 1 : 0;
}

// The web's absolute mouse: the Amiga's arrow follows the page's pointer, with nothing captured.
// The Amiga has no pointer position to set, only mouse counters, and how far a count moves the
// arrow is up to the program (Intuition's speed and acceleration, ProTracker's own pointer). So
// this is a loop: each frame, the gap between the target and where sprite 0 was last shown, less
// what the counts still on their way will move, becomes counts, at the measured pixels per count.
// Programs whose pointer isn't sprite 0 (or that show none) get the target's moves as plain
// relative moves, 1 count per pixel.
static int s_frame, s_ptrFrame = -100, s_ptrX, s_ptrY;
// Counts added before frame N are read at its vblank and show in the arrow drawn in frame N + 1
// (measured: ProTracker, Workbench). The response isn't linear (acceleration: in ProTracker 5
// counts moved 3 pixels, 20 moved 5, 80 moved 55), so the ratio follows the highest recent one
// (an overestimate only slows the approach, an underestimate overshoots and swings), and a frame
// sends at most kMaxCounts.
static const int kLag = 1, kMaxCounts = 40;
static int s_sent[2][kLag + 1];               // counts sent, the last kLag + 1 frames, per axis
static float s_ratio[2] = {1.f, 1.f};         // arrow pixels per count, measured
static int s_lastPtr[2], s_lastPtrFrame = -100, s_lastT[2] = {-1, -1};

void uae_port_pointer_seen(int x, int y) {
  if (s_ptrFrame == s_frame) return;          // once a frame
  s_ptrX = x; s_ptrY = y; s_ptrFrame = s_frame;
}

void uae_port_mouse_target(int tx, int ty) {
  const int f = ++s_frame;                    // the frame about to run (pointer_seen's id for it)
  const int n = kLag + 1, slot = f % n;
  const bool shown = f - s_ptrFrame <= 3;     // sprite 0 drawn in the last frames
  const int ptr[2] = {s_ptrX, s_ptrY}, t[2] = {tx, ty};
  int c[2] = {0, 0};
  for (int a = 0; a < 2; a++) {
    // learn the ratio from the arrow's move in the last frame and the counts that caused it
    if (shown && s_ptrFrame == f - 1 && s_lastPtrFrame == f - 2) {
      const int sent = s_sent[a][(f - 1 - kLag) % n];   // f > kLag here (s_lastPtrFrame >= 0)
      const int moved = ptr[a] - s_lastPtr[a];
      if ((sent >= 4 && moved > 0) || (sent <= -4 && moved < 0)) {
        float r = (float)moved / (float)sent;
        if (r < 0.25f) r = 0.25f;
        if (r > 4.f) r = 4.f;
        s_ratio[a] += (r - s_ratio[a]) * (r > s_ratio[a] ? 0.5f : 0.05f);
      }
    }
    if (tx < 0) continue;                     // the page's pointer is off the picture
    if (shown && t[a] == ptr[a]) {
      c[a] = 0;                               // there: nothing (else it dithers +-1 count)
    } else if (shown) {
      int inflight = 0;
      for (int k = 1; k <= kLag; k++) inflight += s_sent[a][(f - k + n) % n];
      const float gap = (float)(t[a] - ptr[a]) - s_ratio[a] * (float)inflight;
      c[a] = (int)(gap / s_ratio[a] + (gap < 0 ? -0.5f : 0.5f));
    } else if (s_lastT[0] >= 0) {
      c[a] = t[a] - s_lastT[a];
    }
    if (c[a] > kMaxCounts) c[a] = kMaxCounts;
    if (c[a] < -kMaxCounts) c[a] = -kMaxCounts;
  }
  if (s_ptrFrame == f - 1) { s_lastPtr[0] = s_ptrX; s_lastPtr[1] = s_ptrY; s_lastPtrFrame = s_ptrFrame; }
  for (int a = 0; a < 2; a++) s_sent[a][slot] = c[a];
  s_lastT[0] = tx; s_lastT[1] = ty;
  lastmx += c[0];
  lastmy += c[1];
}

void read_joystick(int nr, unsigned int *dir, int *button) {
  if (nr != 0) { *dir = 0; *button = (s_mouseButtons & MOUSE_BTN_LEFT) ? 1 : 0; return; }
  const int left = (s_pad & PAD_BTN_LEFT) != 0, right = (s_pad & PAD_BTN_RIGHT) != 0;
  int top = (s_pad & PAD_BTN_UP) != 0, bot = (s_pad & PAD_BTN_DOWN) != 0;
  // JOYxDAT encodes each axis as a pair of bits XORed with the next one (Hardware Ref., ch. 8).
  if (left) top = !top;
  if (right) bot = !bot;
  *dir = bot | (right << 1) | (top << 8) | (left << 9);
  *button = (s_pad & PAD_BTN_A) ? 1 : 0;
}
void init_joystick(void) {}
void close_joystick(void) {}

// ---------------------------------------------------------------------------------------------
// Keyboard. The PicoCalc sends characters, not key positions: Shift+1 arrives as '!' (with the
// Shift press before it), Ctrl+S as 0x13. Each character maps to the US Amiga key that types it.
// A character that needs Shift there gets a Shift press of its own when the real Shift isn't held.
// Keys are tracked by Amiga code, so a release still matches when Shift went up first ('!' down,
// '1' up).
struct AmigaKey { uint8_t code, shift; };

static AmigaKey mapKey(uint8_t c) {
  static const uint8_t kLetters[26] = {
    AK_A, AK_B, AK_C, AK_D, AK_E, AK_F, AK_G, AK_H, AK_I, AK_J, AK_K, AK_L, AK_M,
    AK_N, AK_O, AK_P, AK_Q, AK_R, AK_S, AK_T, AK_U, AK_V, AK_W, AK_X, AK_Y, AK_Z };
  static const uint8_t kDigits[10] = { AK_0, AK_1, AK_2, AK_3, AK_4, AK_5, AK_6, AK_7, AK_8, AK_9 };
  static const char kShiftedDigits[] = ")!@#$%^&*(";   // Shift+0..9 on a US keyboard
  static const struct { char plain, shifted; uint8_t code; } kPunct[] = {
    { '`', '~', AK_BACKQUOTE }, { '-', '_', AK_MINUS }, { '=', '+', AK_EQUAL },
    { '[', '{', AK_LBRACKET }, { ']', '}', AK_RBRACKET }, { '\\', '|', AK_BACKSLASH },
    { ';', ':', AK_SEMICOLON }, { '\'', '"', AK_QUOTE }, { ',', '<', AK_COMMA },
    { '.', '>', AK_PERIOD }, { '/', '?', AK_SLASH },
  };
  if (c >= 'a' && c <= 'z') return { kLetters[c - 'a'], 0 };
  if (c >= 'A' && c <= 'Z') return { kLetters[c - 'A'], 1 };
  if (c >= 0x01 && c <= 0x1A && c != KEY_BACKSPACE && c != KEY_TAB && c != KEY_ENTER)
    return { kLetters[c - 1], 0 };   // Ctrl+letter control codes
  if (c >= '0' && c <= '9') return { kDigits[c - '0'], 0 };
  for (int i = 0; i < 10; i++) if (c == (uint8_t)kShiftedDigits[i]) return { kDigits[i], 1 };
  for (const auto &p : kPunct) {
    if (c == (uint8_t)p.plain) return { p.code, 0 };
    if (c == (uint8_t)p.shifted) return { p.code, 1 };
  }
  switch (c) {
    case KEY_SPACE:     return { AK_SPC, 0 };
    case KEY_ENTER:     return { AK_RET, 0 };
    case KEY_BACKSPACE: return { AK_BS, 0 };
    case KEY_TAB:       return { AK_TAB, 0 };
    case KEY_ESC:       return { AK_ESC, 0 };
    case KEY_DEL:       return { AK_DEL, 0 };
    case KEY_INSERT:    return { AK_HELP, 0 };   // the Amiga's Help key has no PicoCalc twin
    case KEY_CAPS:      return { AK_CAPSLOCK, 0 };
    case KEY_SHIFT_L:   return { AK_LSH, 0 };
    case KEY_SHIFT_R:   return { AK_RSH, 0 };
    case KEY_CTRL:      return { AK_CTRL, 0 };
    case KEY_ALT:       return { AK_LALT, 0 };
    case KEY_LAMIGA:    return { AK_LAMI, 0 };
    case KEY_RAMIGA:    return { AK_RAMI, 0 };
    case KEY_UP:        return { AK_UP, 0 };
    case KEY_DOWN:      return { AK_DN, 0 };
    case KEY_LEFT:      return { AK_LF, 0 };
    case KEY_RIGHT:     return { AK_RT, 0 };
    default: break;
  }
  if (c >= KEY_F1 && c <= KEY_F5) return { (uint8_t)(AK_F1 + (c - KEY_F1)), 0 };
  if (c >= KEY_F6 && c <= KEY_F9) return { (uint8_t)(AK_F6 + (c - KEY_F6)), 0 };
  if (c == KEY_F10) return { AK_F10, 0 };
  return { 0xFF, 0 };   // no Amiga key
}

static bool s_akDown[128];       // Amiga keys we have pressed
static bool s_akAddedShift[128]; // ... and whether we pressed Shift for it
static bool s_shiftHeld;         // the real Shift key

static void sendKey(uint8_t ak, bool down) { record_key((ak << 1) | (down ? 0 : 1)); }

void uae_port_key(uint8_t code, bool down) {
  if (code == 0 && !down) {   // release everything
    for (int k = 0; k < 128; k++)
      if (s_akDown[k]) sendKey(k, false);
    memset(s_akDown, 0, sizeof s_akDown);
    memset(s_akAddedShift, 0, sizeof s_akAddedShift);
    s_shiftHeld = false;
    return;
  }
  const AmigaKey k = mapKey(code);
  if (k.code >= 128) return;
  if (k.code == AK_LSH || k.code == AK_RSH) s_shiftHeld = down;
  if (down) {
    if (s_akDown[k.code]) return;
    const bool addShift = k.shift && !s_shiftHeld;
    if (addShift) sendKey(AK_LSH, true);
    sendKey(k.code, true);
    s_akDown[k.code] = true;
    s_akAddedShift[k.code] = addShift;
  } else {
    if (!s_akDown[k.code]) return;
    sendKey(k.code, false);
    if (s_akAddedShift[k.code]) sendKey(AK_LSH, false);
    s_akDown[k.code] = s_akAddedShift[k.code] = false;
  }
}

// ---------------------------------------------------------------------------------------------
// GUI hooks called by real_main.
int gui_init(void) {
  // What upstream's getChanges did after its menu closed.
  m68k_speed = mainMenu_throttle;
  if (mainMenu_sound) { changed_produce_sound = 2; sound_default_evtime(); }
  else changed_produce_sound = 0;
  changed_gfx_framerate = mainMenu_frameskip;
  init_hz();
  check_all_prefs();
  reset_frameskip();
  return 0;
}

// Runs after the CPU is set up: tell the disk code which images to insert.
int gui_update(void) {
  strcpy(changed_df[0], uae4all_image_file);
  strcpy(changed_df[1], uae4all_image_file2);
  real_changed_df[0] = real_changed_df[1] = 1;
  return 0;
}

void gui_purge_events(void) {}
void gui_handle_events(void) {}
void gui_set_message(char *msg, int) { hal_log("uae: %s", msg); }
void gui_show_window_bar(int, int, int) {}
