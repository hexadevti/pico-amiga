// uae_port_api.h -- what amiga_core.cpp needs from the uae4all port glue (uae_port.cpp) and core.
#pragma once
#include <stdint.h>
#include <stdio.h>

// Paula is point-sampled at this rate. 44.1 kHz (the HAL's output rate) rather than 22050: at
// 22050 the images of Paula's sample-and-hold output folded down into 6-10 kHz as audible noise.
#define UAE_PORT_SOUND_RATE 44100

void uae_port_set_pad(uint32_t bits);
void uae_port_key(uint8_t code, bool down);
void uae_port_mouse(int dx, int dy, uint32_t buttons);   // PAD_BTN_* bits for the joystick in port 2
void uae_port_flush_audio(void);        // write the samples rendered so far this frame
void uae_port_alloc_tables(void);       // allocate the core's big tables; before real_main
void uae_port_perf_text(char *buf, int n);   // the FPS meter's "draw/wait" figures
void uae_port_draw_finish(void);        // wait for the frame being drawn on the other core, show it

// uae4all entry points (declared here so the glue doesn't pull in the core's headers).
void real_main(int argc, char **argv);
void m68k_go(int may_quit);
void uae_reset(void);
extern int quit_program;
extern char *gfx_mem;
extern char changed_df[][128];
extern int real_changed_df[];
extern char uae4all_image_file[128];
extern char uae4all_image_file2[128];
void hardfile_attach(const char *path);   // hardfile.cpp: the HDF the next reset boots with, "" = none
// Save states (savestate.cpp; a NULL filename means "use savestate_file", a pico-amiga patch).
void save_state(char *filename, char *description);
void restore_state(char *filename);
void custom_prepare_savestate(void);
void m68k_restore_reset(void);
extern int savestate_state;
extern char *savestate_filename;
extern FILE *savestate_file;
#define UAE_STATE_SAVE    1
#define UAE_STATE_RESTORE 2
