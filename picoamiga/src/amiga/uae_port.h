// uae_port.h -- build configuration and platform shims for the vendored uae4all core. Upstream sets
// these with -D flags in its Makefiles; the Arduino build has no per-folder flags, so they live in
// a header that uae4all/sysconfig.h (included first by every core file) pulls in. Also included
// by our glue (uae_port.cpp, amiga_core.cpp). Plain C, since it is read from the core's .cpp
// files and from ours alike.
#ifndef PICOAMIGA_UAE_PORT_H
#define PICOAMIGA_UAE_PORT_H

#include <stddef.h>
#include <stdint.h>

#define PICOAMIGA 1                 // our own patches in the vendored code are under this

// From upstream Makefile.libretro, minus the FAME/Cyclone CPU, libretro and debug options.
#define GCCCONSTFUNC __attribute__((const))
#define USE_UNDERSCORE
#define UNALIGNED_PROFITABLE        // only the 4-aligned prefetch read; safe on RISC-V too
#define OPTIMIZED_FLAGS
#define SHM_SUPPORT_LINKS 0
#define OS_WITHOUT_MEMORY_MANAGEMENT
#define NO_VKBD                     // upstream's on-screen keyboard; our frontend does input
#define USE_ALL_LINES               // draw every line (no status-line cut-off)
#define EMULATED_JOYSTICK
#define NO_THREADS                  // uae_sem_* become no-ops; we run single-threaded
#define NO_MAIN_IN_MAIN_C
#define ROM_PATH_PREFIX ""          // paths we hand the core are already absolute
#define DATA_PREFIX ""
#define SAVE_PREFIX ""
// Autoconfig, the rtarea traps and the boot ROM: HDF hard disks (uae4all/hardfile.cpp). With no
// image attached nothing is mapped at $E80000, so the machine is a plain A500.
#define USE_AUTOCONFIG
// The picture uae4all draws: 320x240 on the PicoCalc (PAL cropped, hires halved, as its panel
// shows), the whole PAL screen at hires width, 640x256, on the web, whose canvas has room for it.
// PICOAMIGA_FIRSTLINE_PAL is the first raster line drawn: 44 is where a standard PAL screen
// (DIWSTRT $2C81) starts. With PICOAMIGA_HIRES the line renderers write two pixels per lores
// position (drawing.cpp, linetoscr*.h): a lores pixel twice, a hires pair as it is.
#ifdef EMU_WEB
#define PICOAMIGA_HIRES 1
#define PICOAMIGA_GFX_W 640
#define PICOAMIGA_GFX_H 256
#define PICOAMIGA_FIRSTLINE_PAL 44
#else
#define PICOAMIGA_GFX_W 320
#define PICOAMIGA_GFX_H 240
#endif

// REGPARAM stays as sysdeps.h defines it (empty): upstream's x86 regparm(3) is meaningless here.

// The few SDL names that survive in the core (frame timing in drawing.cpp, the profiler hooks).
// Mapped to our own symbols so the desktop build never collides with the real SDL2.
typedef uint8_t  Uint8;
typedef uint16_t Uint16;
typedef uint32_t Uint32;
typedef int8_t   Sint8;
typedef int16_t  Sint16;
typedef int32_t  Sint32;
#ifdef __cplusplus
extern "C" {
#endif
uint32_t uae_port_ticks(void);      // milliseconds, hal_millis()
// Zeroed memory for the tables too big for internal RAM. fast=1 tries internal RAM first.
void *uae_port_alloc(size_t n, int fast);
#ifdef __cplusplus
}
#endif
#define SDL_GetTicks uae_port_ticks

// 1 = render the next emulated frame. Read by drawing.cpp's count_frame at each vsync, set by the
// glue from the frontend's frameskip, so skipped frames cost no bitplane decoding.
extern int uae_port_render_next;

// Drawing on the other core. At the vsync that ends a rendered frame, drawing.cpp snapshots what
// the drawing reads and calls uae_port_draw_start, which runs draw() on the HAL worker and copies
// the picture to the HAL's back buffer there. uae_port_draw_finish waits for that job and shows
// the picture; drawing.cpp calls it first thing at every vsync, before any of the drawing's
// inputs can be reused, so the drawing of frame N overlaps the emulation of frame N+1.
char *uae_port_draw_target(void);   // where the next frame is drawn (the HAL's back buffer)
void uae_port_draw_start(void (*draw)(void));
void uae_port_draw_finish(void);

// The pointer for the web's absolute mouse: custom.cpp reports where sprite 0 is shown each frame
// (picture pixels: low-res x, lines from the picture's top), and uae_port_mouse_target steers it.
void uae_port_pointer_seen(int x, int y);
void uae_port_mouse_target(int x, int y);

#endif
