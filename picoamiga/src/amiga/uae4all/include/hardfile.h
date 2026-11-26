 /*
  * UAE - The Un*x Amiga Emulator
  *
  * Hardfile (HDF) support: uaehf.device and the filesystem autoconfig card. See hardfile.cpp.
  *
  * pico-amiga: new header for the hardfile code brought back from uae4all2.
  */

#ifndef PICOAMIGA_HARDFILE_H
#define PICOAMIGA_HARDFILE_H

#ifdef USE_AUTOCONFIG
/* Once, after rtarea_init: the boot ROM, uaehf.device and the filesystem traps in the rtarea. */
extern void hardfile_install_all (void);
/* The image the next reset boots with; "" or NULL = none (no autoconfig board, a plain A500). */
extern void hardfile_attach (const char *path);
extern int hardfile_attached (void);
/* From memory_reset, after the Kickstart is mapped. */
extern void hardfile_memory_reset (void);
/* The board's address, for the EXPA save state chunk. */
extern uae_u32 hardfile_board_address (void);
extern void hardfile_restore_board_address (uae_u32 a);
#endif

#endif
