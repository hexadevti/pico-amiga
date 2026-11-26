 /*
  * UAE - The Un*x Amiga Emulator
  *
  * Hardfile emulation: a disk image (HDF) as an AmigaDOS hard disk.
  *
  * Copyright 1995 Bernd Schmidt (hardfile.c)
  * Copyright 1996 Ed Hanway, 1996, 1997 Bernd Schmidt (filesys.c)
  * Copyright 1996,1997 Stefan Reinauer, 1997 Brian King (expansion.c)
  *
  * pico-amiga: assembled from uae4all2's (github.com/lubomyr/uae4all2, commit fa7fbd1)
  * hardfile.cpp, the hardfile half of filesys.cpp and the filesystem card of expansion.cpp, which
  * uae4all-rpi dropped. Changes, all recorded in THIRD_PARTY.md:
  *  - one hardfile unit, set by the glue (hardfile_attach), instead of the mountinfo list. The
  *    directory filesystem (fsdb, the handler threads, native2amiga) is left out: its traps are
  *    stubs the boot ROM never reaches without a directory unit.
  *  - Rigid Disk Block images: the partitions of an RDB ("RDSK") image are mounted with their own
  *    geometry, name and DosType (the boot ROM's per-unit sub-number loop, which upstream had
  *    disabled, -2 ending it). A plain image gets UAE's usual 32 sectors x 1 head, 2 reserved
  *    blocks, and the DosType of its boot block.
  *  - the autoconfig space only answers when a hardfile is attached, so an A500 without one is as
  *    before. The board's address is kept in save states (the EXPA chunk) and remapped on load.
  *  - reads and writes are checked against the image's size and a read-only file, and copy whole
  *    blocks through the memory banks.
  */

#include "sysconfig.h"
#include "include/sysdeps.h"

#include "config.h"
#include "include/uae.h"
#include "include/options.h"
#include "include/memory.h"
#include "include/custom.h"
#include "m68k/m68k_intrf.h"
#include "include/autoconf.h"
#include "include/execlib.h"
#include "include/savestate.h"
#include "include/hardfile.h"

#ifdef USE_AUTOCONFIG

#define BLOCK 512
#define MAX_PARTS 8

/* ---------------------------------------------------------------- the image */

struct partition {
    uae_u32 env[17];       /* DosEnvec: de_TableSize .. de_DosType, as the parmpacket wants it */
    char name[32];         /* device name without the colon */
};

static FILE *hf_fd;
static int hf_readonly;
static uae_u32 hf_size;    /* bytes, whole blocks */
static struct partition parts[MAX_PARTS];
static int nparts;

static uae_u32 be32 (const uae_u8 *p)
{
    return ((uae_u32)p[0] << 24) | ((uae_u32)p[1] << 16) | ((uae_u32)p[2] << 8) | p[3];
}

static int read_block (uae_u32 n, uae_u8 *buf)
{
    if ((n + 1) * (uae_u64)BLOCK > hf_size)
	return 0;
    fseek (hf_fd, (long)n * BLOCK, SEEK_SET);
    return fread (buf, 1, BLOCK, hf_fd) == BLOCK;
}

/* RDB: RDSK in one of the first 16 blocks, then the PART chain from rdb_PartitionList. */
static int scan_rdb (void)
{
    uae_u8 b[BLOCK];
    uae_u32 i, part;
    for (i = 0; i < 16; i++) {
	if (!read_block (i, b))
	    return 0;
	if (!memcmp (b, "RDSK", 4))
	    break;
    }
    if (i == 16)
	return 0;
    part = be32 (b + 28);
    nparts = 0;
    for (i = 0; part != 0xffffffff && i < 64 && nparts < MAX_PARTS; i++) {
	uae_u32 j, flags, len;
	struct partition *p = &parts[nparts];
	if (!read_block (part, b) || memcmp (b, "PART", 4))
	    break;
	flags = be32 (b + 20);
	part = be32 (b + 16);
	if (flags & 2)                   /* PBFF_NOMOUNT */
	    continue;
	for (j = 0; j < 17; j++)
	    p->env[j] = be32 (b + 128 + 4 * j);
	if (p->env[0] < 16)              /* an old DosEnvec without de_DosType */
	    p->env[16] = 0x444f5300;
	if (p->env[0] < 15 || !(flags & 1))
	    p->env[15] = (uae_u32)-128;  /* not bootable: lowest boot priority */
	p->env[0] = 16;
	len = b[36] < 31 ? b[36] : 31;   /* pb_DriveName, a BSTR */
	memcpy (p->name, b + 37, len);
	p->name[len] = 0;
	if (!len)
	    sprintf (p->name, "DH%d", nparts);
	nparts++;
    }
    return 1;
}

/* No RDB: the whole image is one partition, laid out like UAE's hardfiles. */
static void plain_partition (void)
{
    uae_u8 b[BLOCK];
    struct partition *p = &parts[0];
    uae_u32 cyls = hf_size / (32 * BLOCK);
    memset (p, 0, sizeof *p);
    p->env[0] = 16;
    p->env[1] = BLOCK >> 2;               /* longwords per block */
    p->env[3] = 1;                        /* heads */
    p->env[4] = 1;                        /* sectors per block */
    p->env[5] = 32;                       /* blocks per track */
    p->env[6] = 2;                        /* reserved blocks */
    p->env[9] = 0;                        /* low cylinder */
    p->env[10] = cyls ? cyls - 1 : 0;     /* high cylinder */
    p->env[11] = 50;                      /* buffers */
    p->env[13] = 0x7fffffff;              /* max transfer */
    p->env[14] = ~1u;                     /* address mask */
    p->env[15] = 0;                       /* boot priority, below DF0:'s 5 */
    p->env[16] = 0x444f5300;              /* DOS\0 */
    if (read_block (0, b) && !memcmp (b, "DOS", 3))
	p->env[16] = be32 (b);
    strcpy (p->name, "DH0");
    nparts = 1;
}

void hardfile_attach (const char *path)
{
    long size;
    if (hf_fd)
	fclose (hf_fd);
    hf_fd = NULL;
    nparts = 0;
    hf_size = 0;
    if (!path || !path[0])
	return;
    hf_readonly = 0;
    hf_fd = fopen (path, "r+b");
    if (!hf_fd) {
	hf_fd = fopen (path, "rb");
	hf_readonly = 1;
    }
    if (!hf_fd) {
	write_log ("hardfile: can't open %s\n", path);
	return;
    }
    fseek (hf_fd, 0, SEEK_END);
    size = ftell (hf_fd);
    if (size < 64 * BLOCK) {
	write_log ("hardfile: %s is too small (%ld bytes)\n", path, size);
	fclose (hf_fd);
	hf_fd = NULL;
	return;
    }
    hf_size = (uae_u32)size & ~(BLOCK - 1);
    if (!scan_rdb ())
	plain_partition ();
    write_log ("hardfile: %s, %lu KB, %d partition(s)%s%s\n", path, (unsigned long)(hf_size >> 10),
	       nparts, hf_readonly ? ", read-only" : "", nparts ? "" : " (none mountable)");
}

int hardfile_attached (void)
{
    return hf_fd != NULL && nparts > 0;
}

/* ---------------------------------------------------------------- uaehf.device */

uaecptr ROM_hardfile_resname = 0, ROM_hardfile_resid = 0;
uaecptr ROM_hardfile_init = 0;
uaecptr ROM_filesys_resname = 0, ROM_filesys_resid = 0;
uaecptr ROM_filesys_diagentry = 0;
uaecptr filesys_initcode;

static uae_u32 hardfile_open (void)
{
    uaecptr tmp1 = _68k_areg (1); /* IOReq */

    /* Check unit number: one image, unit 0 */
    if (_68k_dreg (0) == 0 && hf_fd) {
	put_word (_68k_areg (6) + 32, get_word (_68k_areg (6) + 32) + 1);
	put_long (tmp1 + 24, _68k_dreg (0)); /* io_Unit */
	put_byte (tmp1 + 31, 0); /* io_Error */
	put_byte (tmp1 + 8, 7); /* ln_type = NT_REPLYMSG */
	return 0;
    }

    put_long (tmp1 + 20, (uae_u32)-1);
    put_byte (tmp1 + 31, (uae_u8)-1);
    return (uae_u32)-1;
}

static uae_u32 hardfile_close (void)
{
    put_word (_68k_areg (6) + 32, get_word (_68k_areg (6) + 32) - 1);
    return 0;
}

static uae_u32 hardfile_expunge (void)
{
    return 0; /* Simply ignore this one... */
}

/* io_Data, io_Offset, io_Length: whole blocks inside the image, an even address. 0 = bad. */
static int io_ok (uaecptr req, uae_u32 *data, uae_u32 *offset, uae_u32 *len)
{
    *data = get_long (req + 40);
    *offset = get_long (req + 44);
    *len = get_long (req + 36);
    return hf_fd && !(*data & 1) && !(*offset & (BLOCK - 1)) && !(*len & (BLOCK - 1))
	&& *offset <= hf_size && *len <= hf_size - *offset;
}

static uae_u32 hardfile_beginio (void)
{
    uae_u32 tmp1, cmd, dataptr, offset, len, i;
    uae_u32 retval = _68k_dreg (0);
    uae_u8 buffer[BLOCK];

    tmp1 = _68k_areg (1);
    put_byte (tmp1 + 8, NT_MESSAGE);
    put_byte (tmp1 + 31, 0); /* no error yet */
    cmd = get_word (tmp1 + 28); /* io_Command */
    switch (cmd) {
     case CMD_READ:
	if (!io_ok (tmp1, &dataptr, &offset, &len)) {
	    put_byte (tmp1 + 31, (uae_u8)-3); /* IOERR_NOCMD would hang DOS; report a bad request */
	    put_long (tmp1 + 32, 0);
	    break;
	}
	fseek (hf_fd, (long)offset, SEEK_SET);
	for (put_long (tmp1 + 32, len); len; len -= BLOCK) {
	    if (fread (buffer, 1, BLOCK, hf_fd) != BLOCK)
		memset (buffer, 0, BLOCK);
	    for (i = 0; i < BLOCK; i++)
		put_byte (dataptr++, buffer[i]);
	}
	break;

     case CMD_WRITE:
     case 11: /* Format */
	if (!io_ok (tmp1, &dataptr, &offset, &len)) {
	    put_byte (tmp1 + 31, (uae_u8)-3);
	    put_long (tmp1 + 32, 0);
	    break;
	}
	if (hf_readonly) {
	    put_byte (tmp1 + 31, 28); /* TDERR_WriteProt */
	    put_long (tmp1 + 32, 0);
	    break;
	}
	fseek (hf_fd, (long)offset, SEEK_SET);
	for (put_long (tmp1 + 32, len); len; len -= BLOCK) {
	    for (i = 0; i < BLOCK; i++)
		buffer[i] = get_byte (dataptr++);
	    fwrite (buffer, 1, BLOCK, hf_fd);
	}
	fflush (hf_fd);   /* the PicoCalc is switched off, not shut down */
	break;

     case 18: /* GetDriveType */
	put_long (tmp1 + 32, 1); /* not exactly a 3.5" drive, but... */
	break;

     case 19: /* GetNumTracks */
	put_long (tmp1 + 32, hf_size / (32 * BLOCK));
	break;

     case CMD_UPDATE:
	if (hf_fd)
	    fflush (hf_fd);
	put_long (tmp1 + 32, 0);
	break;

	/* Some commands that just do nothing and return zero */
     case CMD_CLEAR:
     case 9: /* Motor */
     case 10: /* Seek */
     case 12: /* Remove */
     case 13: /* ChangeNum */
     case 14: /* ChangeStatus */
     case 15: /* ProtStatus */
     case 20: /* AddChangeInt */
     case 21: /* RemChangeInt */
	put_long (tmp1 + 32, cmd == 15 ? (uae_u32)hf_readonly : 0); /* io_Actual */
	retval = 0;
	break;

     default:
	/* Command not understood. */
	put_byte (tmp1 + 31, (uae_u8)-3); /* io_Error */
	retval = 0;
	break;
    }
    return retval;
}

static uae_u32 hardfile_abortio (void)
{
    return (uae_u32)-3;
}

static void hardfile_install (void)
{
    uae_u32 functable, datatable;
    uae_u32 initcode, openfunc, closefunc, expungefunc;
    uae_u32 beginiofunc, abortiofunc;

    ROM_hardfile_resname = ds ((char *)"uaehf.device");
    ROM_hardfile_resid = ds ((char *)"UAE hardfile.device 0.2");

    /* initcode */
    initcode = filesys_initcode;

    /* Open */
    openfunc = here ();
    calltrap (deftrap (hardfile_open)); dw (RTS);

    /* Close */
    closefunc = here ();
    calltrap (deftrap (hardfile_close)); dw (RTS);

    /* Expunge */
    expungefunc = here ();
    calltrap (deftrap (hardfile_expunge)); dw (RTS);

    /* BeginIO */
    beginiofunc = here ();
    calltrap (deftrap (hardfile_beginio));
    dw (0x48E7); dw (0x8002); /* movem.l d0/a6,-(a7) */
    dw (0x0829); dw (0); dw (30); /* btst #0,30(a1) */
    dw (0x6608); /* bne.b +8 */
    dw (0x2C78); dw (0x0004); /* move.l 4,a6 */
    dw (0x4EAE); dw (-378); /* jsr ReplyMsg(a6) */
    dw (0x4CDF); dw (0x4001); /* movem.l (a7)+,d0/a6 */
    dw (RTS);

    /* AbortIO */
    abortiofunc = here ();
    calltrap (deftrap (hardfile_abortio)); dw (RTS);

    /* FuncTable */
    functable = here ();
    dl (openfunc); /* Open */
    dl (closefunc); /* Close */
    dl (expungefunc); /* Expunge */
    dl (EXPANSION_nullfunc); /* Null */
    dl (beginiofunc); /* BeginIO */
    dl (abortiofunc); /* AbortIO */
    dl (0xFFFFFFFFul); /* end of table */

    /* DataTable */
    datatable = here ();
    dw (0xE000); /* INITBYTE */
    dw (0x0008); /* LN_TYPE */
    dw (0x0300); /* NT_DEVICE */
    dw (0xC000); /* INITLONG */
    dw (0x000A); /* LN_NAME */
    dl (ROM_hardfile_resname);
    dw (0xE000); /* INITBYTE */
    dw (0x000E); /* LIB_FLAGS */
    dw (0x0600); /* LIBF_SUMUSED | LIBF_CHANGED */
    dw (0xD000); /* INITWORD */
    dw (0x0014); /* LIB_VERSION */
    dw (0x0004); /* 0.4 */
    dw (0xD000);
    dw (0x0016); /* LIB_REVISION */
    dw (0x0000);
    dw (0xC000);
    dw (0x0018); /* LIB_IDSTRING */
    dl (ROM_hardfile_resid);
    dw (0x0000); /* end of table */

    ROM_hardfile_init = here ();
    dl (0x00000100); /* ??? */
    dl (functable);
    dl (datatable);
    dl (initcode);
}

/* ---------------------------------------------------------------- the filesystem card's ROM */

static uae_u32 filesys_start; /* Determined by the OS */
uae_u8 *filesysory;
static uaecptr filesys_configdev;
static uaecptr devname_amiga[MAX_PARTS];   /* rtarea slots the partitions' names are written to */

static uae_u32 REGPARAM2 filesys_lget (uaecptr addr)
{
    addr -= filesys_start & 65535;
    addr &= 65535;
    return do_get_mem_long ((uae_u32 *)(filesysory + addr));
}

static uae_u32 REGPARAM2 filesys_wget (uaecptr addr)
{
    addr -= filesys_start & 65535;
    addr &= 65535;
    return do_get_mem_word ((uae_u16 *)(filesysory + addr));
}

static uae_u32 REGPARAM2 filesys_bget (uaecptr addr)
{
    addr -= filesys_start & 65535;
    addr &= 65535;
    return filesysory[addr];
}

static void REGPARAM2 filesys_lput (uaecptr addr, uae_u32 l) { }
static void REGPARAM2 filesys_wput (uaecptr addr, uae_u32 w) { }
static void REGPARAM2 filesys_bput (uaecptr addr, uae_u32 b) { }

static uae_u8 * REGPARAM2 filesys_xlate (uaecptr addr)
{
    addr -= filesys_start & 65535;
    addr &= 65535;
    return filesysory + addr;
}

static int REGPARAM2 filesys_check (uaecptr addr, uae_u32 size)
{
    return 1;
}

addrbank filesys_bank = {
    filesys_lget, filesys_wget, filesys_bget,
    filesys_lput, filesys_wput, filesys_bput,
    filesys_xlate, filesys_check, NULL
};

/* The Kickstart's diag entry: build the Resident that starts uaehf.device, and point the boot
 * ROM at the expansion/dos library names and the number of units. */
static uae_u32 filesys_diagentry (void)
{
    uaecptr resaddr = _68k_areg (2) + 0x10;
    uaecptr start = resaddr;
    uaecptr residents, tmp;

    filesys_configdev = _68k_areg (3);

    do_put_mem_long ((uae_u32 *)(filesysory + 0x2100), EXPANSION_explibname);
    do_put_mem_long ((uae_u32 *)(filesysory + 0x2104), filesys_configdev);
    do_put_mem_long ((uae_u32 *)(filesysory + 0x2108), EXPANSION_doslibname);
    do_put_mem_long ((uae_u32 *)(filesysory + 0x210c), 1); /* units */

    /* Build a struct Resident. This will set up and initialize the uaehf.device */
    put_word (resaddr + 0x0, 0x4AFC);
    put_long (resaddr + 0x2, resaddr);
    put_long (resaddr + 0x6, resaddr + 0x1A); /* Continue scan here */
    put_word (resaddr + 0xA, 0x8101); /* RTF_AUTOINIT|RTF_COLDSTART; Version 1 */
    put_word (resaddr + 0xC, 0x0305); /* NT_DEVICE; pri 05 */
    put_long (resaddr + 0xE, ROM_hardfile_resname);
    put_long (resaddr + 0x12, ROM_hardfile_resid);
    put_long (resaddr + 0x16, ROM_hardfile_init); /* calls filesys_init */
    resaddr += 0x1A;
    tmp = resaddr;

    /* scan for Residents and return pointer to array of them */
    residents = resaddr;
    while (tmp < residents && tmp > start) {
	if (get_word (tmp) == 0x4AFC &&
	    get_long (tmp + 0x2) == tmp) {
	    put_word (resaddr, 0x227C);         /* movea.l #tmp,a1 */
	    put_long (resaddr + 2, tmp);
	    put_word (resaddr + 6, 0x7200);     /* moveq.l #0,d1 */
	    put_long (resaddr + 8, 0x4EAEFF9A); /* jsr -$66(a6) ; InitResident */
	    resaddr += 12;
	    tmp = get_long (tmp + 0x6);
	} else {
	    tmp++;
	}
    }
    /* call setup_exter */
    put_word (resaddr +  0, 0x2079);
    put_long (resaddr +  2, RTAREA_BASE + 28 + 4); /* move.l RTAREA_BASE+32,a0 */
    put_word (resaddr +  6, 0xd1fc);
    put_long (resaddr +  8, RTAREA_BASE + 8 + 4); /* add.l #RTAREA_BASE+12,a0 */
    put_word (resaddr + 12, 0x4e90); /* jsr (a0) */

    put_word (resaddr + 14, 0x7001); /* moveq.l #1,d0 */
    put_word (resaddr + 16, RTS);

    _68k_areg (0) = residents;
    return 1;
}

/* don't forget filesys.asm! */
#define PP_FSRES 408

/* A FileSystem.resource entry for the partition's DosType, if the Kickstart has one, gives its
 * seglist. None (Kickstart 1.3 has no FFS in ROM) leaves the ROM's default filesystem. */
static uae_u32 filesys_dev_bootfilesys (void)
{
    uaecptr devicenode = _68k_areg (3);
    uaecptr parmpacket = _68k_areg (1);
    uaecptr fsres = get_long (parmpacket + PP_FSRES);
    uaecptr fsnode;
    uae_u32 dostype;
    int n;

    if (!fsres)
	return 0;
    dostype = get_long (parmpacket + 80);
    fsnode = get_long (fsres + 18);
    for (n = 0; get_long (fsnode) && n < 64; n++) {
	if (get_long (fsnode + 14) == dostype) {
	    if (get_long (fsnode + 22) & (1 << 7)) {
		put_long (devicenode + 32, get_long (fsnode + 54)); /* dn_SegList */
		put_long (devicenode + 36, -1); /* dn_GlobalVec */
	    }
	    return 1;
	}
	fsnode = get_long (fsnode);
    }
    return 0;
}

static uae_u32 filesys_init_storeinfo (void)
{
    return (uae_u32)-1;
}

static uae_u32 filesys_dev_remember (void)
{
    return _68k_areg (3);   /* the device node; only the directory filesystem needed more */
}

/* Fill in per-unit fields of a parampacket. d6 = unit | partition << 16; -2 ends the unit's
 * partitions, so the boot ROM moves on to the next unit. */
static uae_u32 filesys_dev_storeinfo (void)
{
    int unit_no = _68k_dreg (6) & 0xffff;
    int sub_no = (uae_u32)_68k_dreg (6) >> 16;
    uaecptr parmpacket = _68k_areg (0);
    struct partition *p;
    int i;

    if (unit_no != 0 || sub_no >= nparts || !hf_fd)
	return (uae_u32)-2;
    p = &parts[sub_no];
    for (i = 0; p->name[i]; i++)
	rtarea[(devname_amiga[sub_no] - RTAREA_BASE) + i] = p->name[i];
    rtarea[(devname_amiga[sub_no] - RTAREA_BASE) + i] = 0;
    if ((p->env[16] & 0xffffff00) == 0x444f5300 && p->env[16] != 0x444f5300
	&& get_word (0xF8000C) < 36)
	write_log ("hardfile: %s: is DOS\\%d, Kickstart 1.3 only has OFS (DOS\\0) in ROM\n",
		   p->name, p->env[16] & 0xff);

    put_long (parmpacket, devname_amiga[sub_no]);
    put_long (parmpacket + 4, ROM_hardfile_resname);
    put_long (parmpacket + 8, unit_no);
    put_long (parmpacket + 12, 0); /* Device flags */
    for (i = 0; i < 17; i++)
	put_long (parmpacket + 16 + 4 * i, p->env[i]);
    put_long (parmpacket + 84, 0); /* pad */
    return 1; /* FILESYS_HARDFILE */
}

/* Only the directory filesystem uses these (and the mouse hack, 0xFF38): never reached here. */
static uae_u32 filesys_unused (void)
{
    return 0;
}

/* The boot ROM's EXTER interrupt server asks whether an interrupt is ours: never, no handler
 * threads post messages here. */
static uae_u32 exter_int_helper (void)
{
    return 0;
}

static void filesys_install (void)
{
    uaecptr loop;
    int i;

    ROM_filesys_resname = ds ((char *)"UAEunixfs.resource");
    ROM_filesys_resid = ds ((char *)"UAE unixfs 0.4");
    for (i = 0; i < MAX_PARTS; i++)
	devname_amiga[i] = ds ((char *)"...............................");   /* 31 + NUL */

    ROM_filesys_diagentry = here ();
    calltrap (deftrap2 (filesys_diagentry, 0, ""));
    dw (0x4ED0); /* JMP (a0) - jump to code that inits Residents */

    loop = here ();

    org (RTAREA_BASE + 0xFF18);
    calltrap (deftrap2 (filesys_dev_bootfilesys, 0, ""));
    dw (RTS);

    /* Special trap for the assembly make_dev routine */
    org (RTAREA_BASE + 0xFF20);
    calltrap (deftrap2 (filesys_dev_remember, 0, ""));
    dw (RTS);

    org (RTAREA_BASE + 0xFF28);
    calltrap (deftrap2 (filesys_dev_storeinfo, 0, ""));
    dw (RTS);

    org (RTAREA_BASE + 0xFF30);
    calltrap (deftrap2 (filesys_unused, 0, ""));
    dw (RTS);

    org (RTAREA_BASE + 0xFF38);
    calltrap (deftrap2 (filesys_unused, 0, ""));
    dw (RTS);

    org (RTAREA_BASE + 0xFF40);
    calltrap (deftrap2 (filesys_unused, 0, ""));
    dw (RTS);

    org (RTAREA_BASE + 0xFF48);
    calltrap (deftrap2 (filesys_init_storeinfo, 0, ""));
    dw (RTS);

    org (RTAREA_BASE + 0xFF50);
    calltrap (deftrap2 (exter_int_helper, 0, ""));
    dw (RTS);

    org (loop);
}

static void filesys_install_code (void)
{
    align (4);

    /* The last offset comes from the code itself, look for it near the top. */
    EXPANSION_bootcode = here () + 8 + 0x1c + 4;
    /* Ouch. Make sure this is _always_ a multiple of two bytes. */
    filesys_initcode = here () + 8 + 0x30 + 4;

#include "include/filesys_bootrom.h"
}

/* ---------------------------------------------------------------- autoconfig at 0xE80000 */

#define zorroII     0xc0
#define rom_card    0x10
#define Z2_MEM_64KB 0x01
#define no_shutup   0x40
#define hackers_id  2011

static uae_u8 *expamem;           /* 64 KB, in PSRAM on the P4 (hardfile_install_all) */
static int expamem_card;          /* 0 = the filesystem card is offered, 1 = configured */
static uae_u8 expamem_lo;
static uae_u16 expamem_hi;

static void expamem_write (uaecptr addr, uae_u32 value)
{
    addr &= 0xffff;
    if (addr == 00 || addr == 02 || addr == 0x40 || addr == 0x42) {
	expamem[addr] = value & 0xf0;
	expamem[addr + 2] = (value & 0x0f) << 4;
    } else {
	expamem[addr] = ~(value & 0xf0);
	expamem[addr + 2] = ~(value & 0x0f) << 4;
    }
}

static void expamem_init_clear (void)
{
    memset (expamem, 0xff, 65536);
}

static void expamem_init_filesys (void)
{
    /* struct DiagArea - the size has to be large enough to store several device ROMTags */
    static const uae_u8 diagarea[] = { 0x90, 0x00, /* da_Config, da_Flags */
				       0x02, 0x00, /* da_Size */
				       0x01, 0x00, /* da_DiagPoint */
				       0x01, 0x06  /* da_BootPoint */
    };

    expamem_init_clear ();
    expamem_write (0x00, Z2_MEM_64KB | rom_card | zorroII);

    expamem_write (0x08, no_shutup);

    expamem_write (0x04, 2);
    expamem_write (0x10, hackers_id >> 8);
    expamem_write (0x14, hackers_id & 0xff);

    expamem_write (0x18, 0x00); /* ser.no. Byte 0 */
    expamem_write (0x1c, 0x00); /* ser.no. Byte 1 */
    expamem_write (0x20, 0x00); /* ser.no. Byte 2 */
    expamem_write (0x24, 0x01); /* ser.no. Byte 3 */

    /* er_InitDiagVec */
    expamem_write (0x28, 0x10); /* Rom-Offset hi */
    expamem_write (0x2c, 0x00); /* ROM-Offset lo */

    expamem_write (0x40, 0x00); /* Ctrl/Statusreg.*/

    /* Build a DiagArea */
    memcpy (expamem + 0x1000, diagarea, sizeof diagarea);

    /* Call DiagEntry */
    do_put_mem_word ((uae_u16 *)(expamem + 0x1100), 0x4EF9); /* JMP */
    do_put_mem_long ((uae_u32 *)(expamem + 0x1102), ROM_filesys_diagentry);

    /* What comes next is a plain bootblock */
    do_put_mem_word ((uae_u16 *)(expamem + 0x1106), 0x4EF9); /* JMP */
    do_put_mem_long ((uae_u32 *)(expamem + 0x1108), EXPANSION_bootcode);

    memcpy (filesysory, expamem, 0x3000);
}

static void expamem_map_filesys (void)
{
    uaecptr a;

    map_banks (&filesys_bank, filesys_start >> 16, 1, 0);
    write_log ("hardfile: filesystem card at $%lx\n", (unsigned long)filesys_start);
    /* 68k code needs to know this. */
    a = here ();
    org (RTAREA_BASE + 0xFFFC);
    dl (filesys_start + 0x2000);
    org (a);
}

static uae_u32 REGPARAM2 expamem_lget (uaecptr addr) { return 0xffffffff; }
static uae_u32 REGPARAM2 expamem_wget (uaecptr addr) { return 0xffff; }
static uae_u32 REGPARAM2 expamem_bget (uaecptr addr)
{
    return expamem[addr & 0xffff];
}
static void REGPARAM2 expamem_lput (uaecptr addr, uae_u32 value) { }
static void REGPARAM2 expamem_wput (uaecptr addr, uae_u32 value) { }

static void expamem_next (void)
{
    expamem_card = 1;
    expamem_init_clear ();      /* no more cards */
}

static void REGPARAM2 expamem_bput (uaecptr addr, uae_u32 value)
{
    if (expamem_card)
	return;
    switch (addr & 0xff) {
     case 0x30:
     case 0x32:
	expamem_hi = 0;
	expamem_lo = 0;
	expamem_write (0x48, 0x00);
	break;
     case 0x48:
	expamem_hi = value & 0xff;
	filesys_start = (expamem_hi | (expamem_lo >> 4)) << 16;
	expamem_map_filesys ();
	expamem_next ();
	break;
     case 0x4a:
	expamem_lo = value;
	break;
     case 0x4c:                 /* shut up: Kickstart before 1.3, or no room */
	write_log ("hardfile: filesystem card not configured\n");
	expamem_next ();
	break;
    }
}

static uae_u8 * REGPARAM2 expamem_xlate (uaecptr addr)
{
    return expamem + (addr & 0xffff);
}

static int REGPARAM2 expamem_check (uaecptr addr, uae_u32 size)
{
    return 0;
}

addrbank expamem_bank = {
    expamem_lget, expamem_wget, expamem_bget,
    expamem_lput, expamem_wput, expamem_bput,
    expamem_xlate, expamem_check, NULL
};

/* ---------------------------------------------------------------- glue */

static uae_u32 restored_start;

void hardfile_install_all (void)
{
    filesysory = (uae_u8 *)uae_port_alloc (0x10000, 0);
    expamem = (uae_u8 *)uae_port_alloc (65536, 0);
    filesys_bank.baseaddr = NULL;     /* reads go through filesys_[lwb]get */
    filesys_install_code ();
    hardfile_install ();
    filesys_install ();
}

/* At every reset (memory_reset). With no hardfile the autoconfig space stays unmapped, as on a
 * plain A500. While a save state is being restored, the card goes back where it was. */
void hardfile_memory_reset (void)
{
    filesys_start = 0;
    if (!filesysory || !expamem || !hardfile_attached ())
	return;
    /* Kickstart 1.2 and older can't boot from an autoconfig device. */
    if (get_word (0xF8000C) == 0xFFFF || get_word (0xF8000C) < 34)
	return;
    map_banks (&expamem_bank, 0xE8, 1, 0);
    expamem_card = 0;
    if (savestate_state == STATE_RESTORE && restored_start) {
	expamem_init_filesys ();
	filesys_start = restored_start;
	expamem_map_filesys ();
	expamem_next ();
    } else
	expamem_init_filesys ();
    restored_start = 0;
}

uae_u32 hardfile_board_address (void)
{
    return filesys_start;
}

void hardfile_restore_board_address (uae_u32 a)
{
    restored_start = a;
}

#endif /* USE_AUTOCONFIG */
