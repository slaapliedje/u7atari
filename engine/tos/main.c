/* The engine on the TT030 and the Falcon030 (TOS): the game's loop (core/play.c) with this
 * machine's screen, timer, keyboard and mouse.
 *
 *   U7TOS.PRG [data folder/]    the folder holding STATIC/, GAMEDAT/ and ENGINE/ (the Jaguar
 *                               card's U7 folder, made by the installer); default the current one
 *
 * The screen: the engine draws 320x200 chunky frames (three, in turn, in fast RAM when there is
 * some); each shown is converted to the 8 interleaved bitplanes the TT's TT low and the Falcon's
 * 8-bit modes show, into the hidden one of two screens in ST RAM, only the 16-pixel groups that
 * differ from what that screen holds (c2p.S, 0.3.0's), and shown from the next blank. TT low is
 * 320x480: each line written twice, the frame centred. The Falcon on VGA: 320x240 lines doubled
 * (VERTFLAG), centred; on RGB or TV 320x200.
 *
 * Time: blanks are the Jaguar's (60 a second), counted from the 200 Hz system timer, whatever the
 * monitor's rate; the clock (eb_clock) is that timer's count with MFP Timer C's count within it.
 *
 * The pad: the keyboard and the mouse make the Jaguar pad's bits (play.h): the cursor keys or the
 * keypad's 8 4 6 2 the ways, Space or Return A, Esc or Undo B, Tab C, Help or O Option, P Pause,
 * the digits the keypad's. The keys come from the IKBD (kbdvec, TOS 2 and later, EmuTOS), held and
 * let go; the mouse's packets from mousevec. Both, with the hand moved by the pad, are gathered in
 * the vertical blank, as the Jaguar's interrupt does. Alt-X leaves.
 *
 * Sound: DMA sound, the sounds and speech mixed in the vertical blank with the songs as the
 * installer recorded them (ENGINE/MUSIC.PCM: a 68030 cannot run the synth); see "sound" below.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mint/osbind.h>
#include <mint/falcon.h>
#include <mint/cookie.h>
#include <mint/sysvars.h>
#include <mint/basepage.h>

#include "engine.h"
#include "gm.h"

static void tell(const char *s);
#include "play.h"
#include "runs.h"
#ifdef ENGINE_TOS_SCRCHK
#include "../../platform/atari/c2p.h"
#endif

#define W E_VIEW_W
#define H E_VIEW_H
#define FRAMES 3
#define JOLT 8                  /* an earthquake's: lines the frame is shown down */
#define STORE (3u * 1024 * 1024)
#define STORE_LEAST (1280u * 1024)      /* (less: too little for the engine) */
#define STORE_SPARE (704u * 1024)       /* (the smallest screens, 320 KB, and SCREEN_SPARE) */
#define SCREEN_SPARE (256L * 1024)      /* left by the screens: the sound's buffers, the files' */

enum { MACHINE_OTHER, MACHINE_TT, MACHINE_FALCON, MACHINE_HADES };
/* The Hades (the MiSTer's Hades060 core): no TT or Falcon video but an ET4000 that NVDI drives in
 * 256 colours, one byte a pixel, the palette through the VGA DAC. The mode is NVDI's (Line-A's
 * size, line length and planes, the screen at Logbase); the frame is shown in its middle, doubled
 * when it has room for 640 by 400. No DMA sound. Found by its "hade" cookie or U7TOS.INF's "video
 * et4000". */
static volatile uint8_t *hades_at;      /* the frame's top left on the screen */
static int32_t hades_pitch;
static int hades_double;
#define VGA_DAC_READ (*(volatile uint8_t *) 0xfff003c7)
#define VGA_DAC_WRITE (*(volatile uint8_t *) 0xfff003c8)
#define VGA_DAC_DATA (*(volatile uint8_t *) 0xfff003c9)
static int machine;
static const char *data_root = "";
enum { MUSIC_ADLIB, MUSIC_MT32, MUSIC_GM };
static int music_by = MUSIC_ADLIB;      /* the music: recorded, or by MIDI (U7TOS.INF) */      /* the folder of STATIC/, GAMEDAT/, ENGINE/ */

/* ---- the log ---- */

static FILE *log_file;
static int restarted;                   /* (this one begun again: the log kept, the tests') */

void eb_log(const char *text)
{
	/* (closed after each: TOS writes a file's length to the folder only as it is closed, and a run
	 * stopped from outside would leave an empty log) */
	static int opened;
	log_file = fopen("U7TOS.LOG", opened || restarted ? "a" : "w");      /* (begun again: kept) */
	if (log_file != NULL) {
		opened = 1;
		fputs(text, log_file);
		fclose(log_file);
		log_file = NULL;
	}
}

#ifdef ENGINE_TOS_TRACE                  /* (a debugging build: each step of the start logged, with the clocks) */
#define TRACE(what) trace(what)
static void trace(const char *what)
{
	char text[96];
	snprintf(text, sizeof text, "step %s: 200Hz %lu frclock %lu\n", what, (unsigned long) *(volatile uint32_t *) 0x4ba,
		(unsigned long) *(volatile uint32_t *) 0x466);
	eb_log(text);
}
#else
#define TRACE(what) ((void) 0)
#endif

/* ---- files ---- */

#define FILES 16
static FILE *files[FILES];
static char file_names[FILES][160];

/* The map's two files (ENGINE/CHUNKS.DAT, 10.8 MB, and STATIC/U7CHUNKS, 1.5 MB) through pages kept
 * in memory. An area's nine chunks are three reads each, all over the first: every seek there has
 * GEMDOS walk the file's clusters from its start, and from a real disk (MiSTer's Falcon) that was
 * a third of the whole time walking, 0.6 s an area. A page is read once, and neighbours along a
 * row share it. The pages are what memory there is to spare (map_cache_init): on a TT with
 * TT-RAM, both files in the end. With no room for any, the files are read as the others are. */
#define MAP_PAGE 8192
#define MAP_FILES 2
#define MAP_PAGES_MOST 1600             /* (both files whole: 1,505) */
#define MAP_PAGES_LEAST 16
#define MAP_SPARE (3968 * 1024L)        /* (left free: the intro's sounds and pictures, 3.4 MB, read
                                         * whole, or the ending's, 3 MB) */
static struct MapFile {
	int16_t f;                      /* the file open, or -1 */
	uint32_t at, size;              /* where the next read is; its length */
	uint16_t page[MAP_PAGES_MOST];  /* the slot + 1 of each page held, or 0 */
} map_files[MAP_FILES] = { { .f = -1 }, { .f = -1 } };
static uint8_t *map_pages;
static struct { uint8_t file, used; uint16_t page; } map_slots[MAP_PAGES_MOST];
static uint16_t map_slots_n, map_hand;
static uint32_t map_reads;              /* (pages read, for the log) */

static void map_cache_init(void)
{
	long most = (long) Mxalloc(-1, 3), n = (most - MAP_SPARE) / MAP_PAGE;

	if (n > MAP_PAGES_MOST)
		n = MAP_PAGES_MOST;
	if (n < MAP_PAGES_LEAST)
		return;
	map_pages = (uint8_t *) Mxalloc(n * MAP_PAGE, 3);
	if ((long) map_pages <= 0)
		map_pages = NULL;
	else
		map_slots_n = (uint16_t) n;
}

static struct MapFile *map_file(int16_t f)
{
	for (int i = 0; i < MAP_FILES; i++)
		if (map_files[i].f == f && map_slots_n != 0)
			return &map_files[i];
	return NULL;
}

/* A page of a map file, read in if need be, one not used lately giving way; NULL: not read. */
static const uint8_t *map_page(struct MapFile *m, uint32_t page)
{
	if (m->page[page] != 0) {
		map_slots[m->page[page] - 1].used = 1;
		return map_pages + (uint32_t) (m->page[page] - 1) * MAP_PAGE;
	}
	while (map_slots[map_hand].used) {
		map_slots[map_hand].used = 0;
		if (++map_hand == map_slots_n)
			map_hand = 0;
	}
	uint16_t slot = map_hand;
	if (++map_hand == map_slots_n)
		map_hand = 0;
	if (map_slots[slot].file != 0)
		map_files[map_slots[slot].file - 1].page[map_slots[slot].page] = 0;
	map_slots[slot].file = 0;

	uint8_t *to = map_pages + (uint32_t) slot * MAP_PAGE;
	uint32_t at = page * MAP_PAGE, n = m->size - at < MAP_PAGE ? m->size - at : MAP_PAGE;
	int16_t h = (int16_t) fileno(files[m->f]);      /* (whole pages, past stdio's buffer) */
	if (Fseek((long) at, h, 0) != (long) at || Fread(h, (long) n, to) != (long) n)
		return NULL;
	map_reads++;
	map_slots[slot].file = (uint8_t) (m - map_files + 1);
	map_slots[slot].page = (uint16_t) page;
	map_slots[slot].used = 1;
	m->page[page] = (uint16_t) (slot + 1);
	return to;
}

static int32_t map_read(struct MapFile *m, uint8_t *to, int32_t count)
{
	int32_t done = 0;

	while (done < count && m->at < m->size) {
		uint32_t in = m->at % MAP_PAGE, n = MAP_PAGE - in;
		const uint8_t *p = map_page(m, m->at / MAP_PAGE);
		if (p == NULL)
			break;
		if (n > (uint32_t) (count - done))
			n = (uint32_t) (count - done);
		if (n > m->size - m->at)
			n = m->size - m->at;
		memcpy(to + done, p + in, n);
		done += (int32_t) n;
		m->at += n;
	}
	return done;
}

static int ends(const char *name, const char *with)
{
	size_t n = strlen(name), w = strlen(with);
	return n >= w && strcmp(name + n - w, with) == 0;
}

/* A file just opened: one of the map's, if it is (and not more pages long than are counted). */
static void map_opened(int16_t f, const char *name)
{
	int k = ends(name, "CHUNKS.DAT") ? 0 : ends(name, "U7CHUNKS") ? 1 : -1;
	if (k < 0 || map_files[k].f >= 0)
		return;
	fseek(files[f], 0, SEEK_END);
	long size = ftell(files[f]);
	fseek(files[f], 0, SEEK_SET);
	if (size <= 0 || size > (long) MAP_PAGES_MOST * MAP_PAGE)
		return;
	map_files[k].f = f;
	map_files[k].at = 0;
	map_files[k].size = (uint32_t) size;
}

static void map_closed(int16_t f)
{
	for (int i = 0; i < MAP_FILES; i++)
		if (map_files[i].f == f) {
			for (int s = 0; s < map_slots_n; s++)
				if (map_slots[s].file == i + 1)
					map_slots[s].file = map_slots[s].used = 0;
			memset(map_files[i].page, 0, sizeof map_files[i].page);
			map_files[i].f = -1;
		}
}

int16_t plat_file_open(const char *name, int16_t mode)
{
	for (int16_t i = 0; i < FILES; i++)
		if (files[i] == NULL) {
			if ((files[i] = fopen(name, mode == PLAT_WRITE ? "wb" : "rb")) == NULL)
				return -1;
			setvbuf(files[i], NULL, _IOFBF, 4096);
			snprintf(file_names[i], sizeof file_names[i], "%s", name);
			if (mode != PLAT_WRITE)
				map_opened(i, name);
			return i;
		}
	return -1;
}

int32_t plat_file_read(int16_t f, void *buffer, int32_t count)
{
	struct MapFile *m = map_file(f);
	if (m != NULL)
		return map_read(m, buffer, count);
	return (int32_t) fread(buffer, 1, (size_t) count, files[f]);
}

int32_t plat_file_write(int16_t f, const void *buffer, int32_t count)
{
	return (int32_t) fwrite(buffer, 1, (size_t) count, files[f]);
}

int32_t plat_file_seek(int16_t f, int32_t offset, int16_t origin)
{
	(void) origin;
	struct MapFile *m = map_file(f);
	if (m != NULL) {
		if (offset < 0 || (uint32_t) offset > m->size)
			return -1;
		m->at = (uint32_t) offset;
		return offset;
	}
	return fseek(files[f], offset, SEEK_SET) == 0 ? offset : -1;
}

int32_t plat_file_length(int16_t f)
{
	long at = ftell(files[f]), n;

	fseek(files[f], 0, SEEK_END);
	n = ftell(files[f]);
	fseek(files[f], at, SEEK_SET);
	return (int32_t) n;
}

void plat_file_close(int16_t f)
{
	if (f >= 0 && f < FILES && files[f] != NULL) {
		map_closed(f);
		fclose(files[f]);
		files[f] = NULL;
	}
}

/* The intro's and the ending's sounds and pictures (ENGINE/INTRO.FLX, ENDSHAPE.FLX, ENDING.FLX)
 * read whole into memory, as the Jaguar keeps them in its GameDrive's; read only while needed
 * (eb_intro_memory, eb_ending_memory let them go). This CPU's order is the card's. */
static struct { char name[160]; uint8_t *data; long size; } kept[3];

const void *plat_file_direct(int16_t f, uint32_t at, uint32_t n)
{
	const char *name = f >= 0 && f < FILES ? file_names[f] : "";
	int pictures = strstr(name, "ENDSHAPE.FLX") != NULL, ending = strstr(name, "ENDING.FLX") != NULL;

	if (!pictures && !ending && strstr(name, "INTRO.FLX") == NULL)
		return NULL;
	int k = ending ? 2 : pictures;
	if (strcmp(kept[k].name, name) != 0 || kept[k].data == NULL) {
		FILE *in = fopen(name, "rb");
		if (in == NULL)
			return NULL;
		fseek(in, 0, SEEK_END);
		kept[k].size = ftell(in);
		fseek(in, 0, SEEK_SET);
		free(kept[k].data);
		kept[k].data = malloc((size_t) kept[k].size + 8);
		if (kept[k].data == NULL || fread(kept[k].data, 1, (size_t) kept[k].size, in) != (size_t) kept[k].size) {
			fclose(in);
			free(kept[k].data);
			kept[k].data = NULL;
			return NULL;
		}
		fclose(in);
		snprintf(kept[k].name, sizeof kept[k].name, "%s", name);
	}
	if ((long) (at + n) > kept[k].size)
		return NULL;
	return kept[k].data + at;
}

static void let_go(int k)
{
	free(kept[k].data);
	kept[k].data = NULL;
	kept[k].name[0] = 0;
}

void eb_intro_memory(int on)
{
	if (!on) {
		let_go(0);
		let_go(1);
	}
}

void eb_ending_memory(int on)
{
	if (!on) {
		let_go(1);
		let_go(2);
	}
}

/* ---- time ---- */

#define HZ_200 ((volatile uint32_t *) 0x4ba)
#define TIMER_C_DATA ((volatile uint8_t *) 0xfffa23)
#define TIMER_C_COUNT 192               /* 2.4576 MHz / 64 / 192 = 200 Hz */
static uint32_t start_200;

uint32_t eb_blanks(void)
{
	return (*HZ_200 - start_200) * 3 / 10;
}

/* The Hades: when its TOS runs no vertical blank (the frame counter standing), the blank's work
 * (the input, the auto walk's presses) done here instead, once for each 60th of a second of the
 * 200 Hz clock gone by; called from the backend's input and idle calls. */
static void pad_vbl(void);
static void hades_poll(void)
{
	static uint32_t first_frclock, done;
	static int state;       /* 0 not yet looked, 1 polling, 2 the blank runs */
	if (machine != MACHINE_HADES || state == 2)
		return;
	if (state == 0) {
		first_frclock = *_frclock;
		done = eb_blanks();
		state = 1;
		return;
	}
	if (*_frclock != first_frclock) {
		state = 2;
		return;
	}
	uint32_t now = eb_blanks();
	if (now - done > 4)
		done = now - 4;
	while (done != now) {
		done++;
		pad_vbl();
	}
}

/* 38400 a second: the 200 Hz count, and Timer C's within it (counting down) */
uint32_t eb_clock(void)
{
	uint32_t t;
	uint8_t c;

	do {
		t = *HZ_200;
		c = *TIMER_C_DATA;
	} while (t != *HZ_200);
	return t * TIMER_C_COUNT + (uint32_t) (TIMER_C_COUNT - c);
}

uint32_t eb_blank_clock(void)
{
	return 200 * TIMER_C_COUNT / 60;
}

/* ---- the screen ---- */

static uint8_t frames[FRAMES][W * H] __attribute__((aligned(4)));
static uint8_t row_table[H * 4];
static struct ESurface surfaces[FRAMES];

/* Each screen is a strip of rows in ST RAM, taller than the view, and the view's frame goes into it
 * at the row the strip's view has reached: when the view moves up or down, the screen's start
 * moves with it, and only the rows newly in view differ from the shadow (the chunky strip the
 * planes hold, row for row) and are converted. The rows shown above and below the view (the TT's
 * 480 lines, a Falcon's VGA 240, and an earthquake's jolt) are kept 0, cleared as they come into
 * that band. At the strip's end the view goes back to its middle, all of it converted again. */
struct screen {
	uint8_t *strip;             /* row 0 of the planes, in ST RAM, 256-byte aligned */
	uint8_t *shadow;            /* the chunky rows they hold, W bytes a row */
	int16_t row;                /* the strip's row the view's top is at */
	int16_t vx, vy, viewed;     /* the ring's place of its last frame's view, when it had one */
	int full;                   /* not yet converted: all of it to be */
};
static struct screen screens[2];
static int hidden;
static int16_t screen_lines, top_line, line_repeat;
/* U7TOS.INF "scanlines on" (the TT): each line written once, a black line under it, so half the
 * screen writes of showing each line twice */
static int scanlines;
static int32_t screen_bytes;     /* a screen's strip */
static int16_t strip_rows, band; /* its rows; rows shown above and below the view */
/* the views of the frames (surfaces) built and not yet shown, from eb_view */
static int16_t frame_vx[FRAMES], frame_vy[FRAMES];
static uint8_t frame_viewed[FRAMES];
static uint8_t view_kept[FRAMES];      /* (below: the frames kept) */
static int view_tracked;
static int16_t ring_w = 1, ring_h = 1;   /* the ring's size (eb_view) */
static void *screen_memory;
static uint32_t shown_at;       /* _frclock when the other screen was handed over */
static uint8_t jolt;

static void *old_logical, *old_physical;
static int16_t old_mode;
static uint16_t old_tt_palette[256];
static uint32_t old_falcon_palette[256];
static int video_on;
static uint8_t old_dac[256 * 3];   /* the Hades's palette before */

/* c2p.S (0.3.0's): the groups of 16 pixels that differ from shadow (all, with full) converted */
void c2p_frame(const uint8_t *in, uint8_t *shadow, uint8_t *out, int32_t rows, int32_t outStride,
	int32_t secondLine, int32_t full, uint8_t *copy, int32_t shadowStride);

/* The desktop's mouse pointer (Line-A $A00A hide, $A009 show): TOS draws it in the vertical blank,
 * and Falcon TOS 4.04, a .PRG started with it showing, draws it into our 8-bit screen through a
 * driver table that doesn't fit that mode and jumps into nothing (a white screen, then a halt) */
static void system_pointer(int show)
{
	if (show)
		__asm__ volatile (
			"	.dc.w	0xa000\n"           /* a0: Line-A's variables */
			"	movea.l	8(%%a0),%%a1\n"     /* INTIN */
			"	move.w	#1,(%%a1)\n"        /* (1: our hide undone, not every hide) */
			"	.dc.w	0xa009\n"
			::: "d0", "d1", "d2", "a0", "a1", "a2", "memory", "cc");
	else
		__asm__ volatile ("	.dc.w	0xa00a\n" ::: "d0", "d1", "d2", "a0", "a1", "a2", "memory", "cc");
}

static int inf_screen(unsigned long *a, int *w, int *h, int *pitch);

static void video_init(void)
{
	int16_t falcon_mode = 0;

	old_logical = Logbase();
	old_physical = Physbase();
	/* (256 colours need a colour monitor: TT high (Getrez 6) or the Falcon's mono monitor
	 * can't show them, and on the TT forcing TT low there resets the machine) */
	if (machine == MACHINE_HADES) {
		static uint8_t hades_shadow[W * H];
		for (int i = 0; i < 256 * 3; i++) {
			if (i % 3 == 0)
				VGA_DAC_READ = (uint8_t) (i / 3);
			old_dac[i] = VGA_DAC_DATA;
		}
		/* (Line-A's variables: planes at 0, bytes a line at 2, width - 1 at -12, height - 1 at -4) */
		const uint8_t *la;
		__asm__ volatile ("	.dc.w	0xa000\n	move.l	%%a0,%0" : "=r" (la) :: "d0", "d1", "d2", "a0", "a1", "a2", "memory", "cc");
		int16_t planes = *(const int16_t *) la, wide = (int16_t) (*(const int16_t *) (la - 12) + 1),
			high = (int16_t) (*(const int16_t *) (la - 4) + 1);
		hades_pitch = *(const int16_t *) (la + 2);
		if (wide == hades_pitch + 1) {         /* (NVDI's: the size, not the last pixel's place) */
			wide--;
			high--;
		}
		volatile uint8_t *screen = (volatile uint8_t *) Logbase();
		char t[160];
		snprintf(t, sizeof t, "Line-A screen: %d by %d, %d planes, %ld bytes a line; Logbase %08lx\n", wide, high,
			planes, (long) hades_pitch, (unsigned long) (uintptr_t) screen);
		eb_log(t);
		/* (NVDI's ET4000 driver, loaded as a VDI device, leaves Line-A with the ROM's 640 by 400 mono
		 * screen: then U7TOS.INF's "screen <hex address> <width> <height> <bytes a line>", or the
		 * ET4000's 1024 by 768 at $FF000000) */
		{
			unsigned long a;
			int w, h, pitch;
			if (inf_screen(&a, &w, &h, &pitch)) {
				screen = (volatile uint8_t *) a;
				wide = (int16_t) w;
				high = (int16_t) h;
				hades_pitch = pitch;
				planes = 8;
			} else if (planes != 8) {
				screen = (volatile uint8_t *) 0xff000000;
				wide = 1024;
				high = 768;
				hades_pitch = 1024;
				planes = 8;
			}
		}
		snprintf(t, sizeof t, "Hades screen: %d by %d, %ld bytes a line, at %08lx\n", wide, high,
			(long) hades_pitch, (unsigned long) (uintptr_t) screen);
		eb_log(t);
		if (planes != 8 || wide < W || high < H || hades_pitch < wide) {
			tell("Ultima VII needs a 256-colour screen of 320 by 200 or more (NVDI's ET4000 driver).\r\n");
			exit(1);
		}
		hades_double = wide >= 2 * W && high >= 2 * H;
		int16_t fw = (int16_t) (hades_double ? 2 * W : W), fh = (int16_t) (hades_double ? 2 * H : H);
		hades_at = screen + (high - fh) / 2 * hades_pitch + (wide - fw) / 2 / 4 * 4;
		system_pointer(0);
		for (int y = 0; y < high; y++)
			memset((void *) (screen + y * hades_pitch), 0, (size_t) wide);
		memset(hades_shadow, 0, sizeof hades_shadow);
		screens[0].shadow = hades_shadow;
		video_on = 1;
		return;
	}
	if (machine == MACHINE_TT ? Getrez() == 6 : VgetMonitor() == 0) {
		tell("Ultima VII needs a colour monitor (256 colours); this one is monochrome.\r\n");
		exit(1);
	}
	system_pointer(0);
	Vsync();
	if (machine == MACHINE_TT) {
		old_mode = EgetShift();
		EgetPalette(0, 256, old_tt_palette);
		screen_lines = 480;
		line_repeat = 2;
	} else {
		old_mode = VsetMode(-1);
		VgetRGB(0, 256, old_falcon_palette);
		if (VgetMonitor() == 2) {
			falcon_mode = BPS8 | COL40 | VGA | VERTFLAG;
			screen_lines = 240;
		} else {
			falcon_mode = BPS8 | COL40 | (old_mode & PAL);
			screen_lines = 200;
		}
		line_repeat = 1;
	}
	top_line = (int16_t) ((screen_lines - H * line_repeat) / 2);
	band = (int16_t) (top_line / line_repeat);
	/* rows to move through each way before going back to the middle: fewer when ST RAM is short
	 * (0: each move up or down converts the view again, as before) */
	static const int16_t margins[] = { 200, 100, 40, 0 };
	for (unsigned m = 0; m < sizeof margins / sizeof margins[0]; m++) {
		strip_rows = (int16_t) (JOLT + band + H + band + 2 * margins[m]);
		screen_bytes = (int32_t) strip_rows * line_repeat * W;
		screen_memory = (void *) Mxalloc(2 * screen_bytes + 256, 0);     /* ST RAM */
		if (screen_memory != NULL && (long) screen_memory > 0) {
			/* (from GEMDOS, not malloc, which keeps what is freed: a 4 MB Falcon, the larger
			 * strips tried, had no room left for the smallest) */
			uint8_t *shadows = (uint8_t *) Mxalloc(2L * strip_rows * W, 3);
			if (shadows != NULL && (long) shadows > 0) {
				if ((long) Mxalloc(-1, 3) >= SCREEN_SPARE || margins[m] == 0) {
					screens[0].shadow = shadows;
					screens[1].shadow = shadows + (int32_t) strip_rows * W;
					break;
				}
				Mfree(shadows);
			}
			Mfree(screen_memory);
		}
		screen_memory = NULL;
	}
	if (screen_memory == NULL) {
		tell("Not enough ST RAM for the screens.\r\n");
		exit(1);
	}
	for (int i = 0; i < 2; i++) {
		struct screen *s = &screens[i];
		s->strip = (uint8_t *) (((uintptr_t) screen_memory + 255) & ~(uintptr_t) 255) + i * screen_bytes;
		memset(s->strip, 0, (size_t) screen_bytes);
		memset(s->shadow, 0, (size_t) strip_rows * W);
		s->row = (int16_t) ((strip_rows - H) / 2);
		s->viewed = 0;
		s->full = 1;
	}
	uint8_t *first = screens[0].strip + (screens[0].row - band) * line_repeat * W;
	if (machine == MACHINE_TT) {
		EsetShift(0x0700);      /* TT low */
		VsetScreen(-1L, first, -1, -1);
	} else      /* (the logical screen ours too: TOS 4.04 clears it at the new mode's size, and the
	             * desktop's, at the top of ST RAM, would run that clear into the ROM: a bus error) */
		VsetScreen(first, first, 3, falcon_mode);
	hidden = 1;
	shown_at = *_frclock;
	video_on = 1;
}

static void video_shutdown(void)
{
	if (!video_on)
		return;
	video_on = 0;
	if (machine == MACHINE_HADES) {
		VGA_DAC_WRITE = 0;
		for (int i = 0; i < 256 * 3; i++)
			VGA_DAC_DATA = old_dac[i];
		system_pointer(1);
		return;
	}
	if (machine == MACHINE_TT) {
		EsetShift(old_mode);
		VsetScreen(old_logical, old_physical, -1, -1);
		EsetPalette(0, 256, old_tt_palette);
	} else {
		VsetScreen(old_logical, old_physical, 3, old_mode);
		VsetRGB(0, 256, old_falcon_palette);
	}
	Vsync();
	system_pointer(1);
}

/* Rows from..to-1 of s's strip set to 0 (planes and shadow) where they were not in the band
 * shown around its view at was (the rows above, JOLT + band, and below, band). */
static void band_clear(struct screen *s, int16_t from, int16_t to, int16_t was)
{
	for (int16_t r = from; r < to; r++) {
		if ((r >= was - JOLT - band && r < was) || (r >= was + H && r < was + H + band))
			continue;
		memset(s->strip + (int32_t) r * line_repeat * W, 0, (size_t) line_repeat * W);
		memset(s->shadow + (int32_t) r * W, 0, W);
	}
}

/* The frame at pixels converted into the hidden screen and shown from the next blank; viewed: it
 * shows the ring's (vx, vy) at its top left (eb_view), the view, which the screen's start follows
 * up and down. */
static void show_at(const uint8_t *pixels, int viewed, int16_t vx, int16_t vy)
{
	/* the screen handed over last is showing once a blank has passed: till then the hidden one
	 * may still be on display */
#ifdef ENGINE_TOS_TRACE
	static int shows;
	if (shows < 3) {
		shows++;
		TRACE("show");
	}
#endif
	if (machine == MACHINE_HADES) {
		/* (the longs that differ from the shadow, each 4 pixels written doubled: 8 bytes on 2 lines) */
		uint32_t *sh = (uint32_t *) screens[0].shadow;
		const uint32_t *in = (const uint32_t *) pixels;
		if (!hades_double) {
			for (int16_t y = 0; y < H; y++) {
				volatile uint32_t *out = (volatile uint32_t *) (hades_at + y * hades_pitch);
				for (int16_t x = 0; x < W / 4; x++, in++, sh++)
					if (*in != *sh)
						out[x] = *sh = *in;
			}
			jolt = 0;
			return;
		}
		for (int16_t y = 0; y < H; y++) {
			volatile uint32_t *out = (volatile uint32_t *) (hades_at + 2 * y * hades_pitch);
			for (int16_t x = 0; x < W / 4; x++, in++, sh++)
				if (*in != *sh) {
					uint32_t v = *in;
					*sh = v;
					uint32_t a = (v & 0xff000000u) | (v >> 8 & 0x00ffff00u) | (v >> 16 & 0xffu);
					uint32_t b = (v << 16 & 0xff000000u) | (v << 8 & 0x00ffff00u) | (v & 0xffu);
					out[2 * x] = a;
					out[2 * x + 1] = b;
					out[2 * x + hades_pitch / 4] = a;
					out[2 * x + 1 + hades_pitch / 4] = b;
				}
		}
		jolt = 0;
		return;
	}
	while (*_frclock == shown_at)
		;
	struct screen *s = &screens[hidden];
	if (viewed && s->viewed && !s->full) {
		/* (the ring's places wrap: the move is the nearer way round) */
		int16_t dy = (int16_t) ((vy - s->vy + ring_h + ring_h / 2) % ring_h - ring_h / 2);
		int16_t row = (int16_t) (s->row + dy);
		if (dy != 0) {
			if (row < JOLT + band || row > strip_rows - H - band) {
				row = (int16_t) ((strip_rows - H) / 2);
				memset(s->strip, 0, (size_t) screen_bytes);
				memset(s->shadow, 0, (size_t) strip_rows * W);
				s->full = 1;
			} else {
				band_clear(s, (int16_t) (row - JOLT - band), row, s->row);
				band_clear(s, (int16_t) (row + H), (int16_t) (row + H + band), s->row);
			}
			s->row = row;
		}
	}
	s->viewed = (int16_t) viewed;
	s->vx = vx;
	s->vy = vy;
#if ENGINE_TOS_FRAMES                    /* (a timing run: the conversion's time, logged each 64 frames) */
	static uint32_t c2p_ticks, c2p_frames;
	uint32_t c2p_t0 = *HZ_200;
#endif
	c2p_frame(pixels, s->shadow + (int32_t) s->row * W, s->strip + (int32_t) s->row * line_repeat * W, H,
		line_repeat * W, line_repeat == 2 && !scanlines ? W : 0, s->full, NULL, W);
#if ENGINE_TOS_FRAMES
	c2p_ticks += *HZ_200 - c2p_t0;
	if (++c2p_frames % 64 == 0) {
		char t[80];
		snprintf(t, sizeof t, "c2p %lu ms a frame (64 frames); map pages read %lu\n",
			(unsigned long) (c2p_ticks * 5 / 64), (unsigned long) map_reads);
		eb_log(t);
		c2p_ticks = 0;
	}
#endif
	s->full = 0;
#ifdef ENGINE_TOS_SCRCHK
	/* (a debugging build: the screen's planes read back and compared with the frame, and the bands
	 * around it with 0) */
	static uint32_t shows_checked;
	if (++shows_checked % 8 == 0) {       /* (every 8th: a stale row stays till redrawn) */
		static uint32_t checked, bad_frames;
		long bad = 0, bad_band = 0;
		int16_t first_bad = -1;
		for (int16_t y = -JOLT - band; y < H + band; y++) {
			const uint16_t *line = (const uint16_t *) (s->strip + (int32_t) (s->row + y) * line_repeat * W);
			for (int16_t g = 0; g < W / 16; g++) {
				uint16_t want[8] = { 0 };
				if (y >= 0 && y < H) {
					const uint32_t *q = (const uint32_t *) (pixels + y * W + g * 16);
					c2p16(q[0], q[1], q[2], q[3], want);
				}
				if (memcmp(want, line + g * 8, sizeof want) != 0) {
					if (y < 0 || y >= H)
						bad_band++;
					else {
						bad++;
						if (first_bad < 0)
							first_bad = y;
					}
				}
			}
		}
		checked++;
		if (bad || bad_band) {
			char t[120];
			bad_frames++;
			if (bad_frames <= 20) {
				snprintf(t, sizeof t, "SCRCHK frame %lu: %ld groups differ (first row %d), %ld in the bands\n",
					(unsigned long) checked, bad, first_bad, bad_band);
				eb_log(t);
			}
		}
		if (checked % 32 == 0) {
			char t[80];
			snprintf(t, sizeof t, "SCRCHK %lu frames checked, %lu bad\n", (unsigned long) checked,
				(unsigned long) bad_frames);
			eb_log(t);
		}
	}
#endif
	VsetScreen(-1L, s->strip + (int32_t) (s->row - band - (jolt ? JOLT : 0)) * line_repeat * W, -1, -1);
	jolt = 0;
	shown_at = *_frclock;
	hidden ^= 1;
#ifdef ENGINE_TOS_TRACE
	static int showns;
	if (showns < 3) {
		showns++;
		TRACE("shown");
	}
#endif
}

static void palette_set(int first, int count, const uint8_t *rgb)
{
	if (machine == MACHINE_HADES) {
		VGA_DAC_WRITE = (uint8_t) first;
		for (int i = 0; i < 3 * count; i++)
			VGA_DAC_DATA = rgb[i] & 0x3f;
		return;
	}
	if (machine == MACHINE_TT) {
		uint16_t words[256];
		for (int i = 0; i < count; i++)     /* 0000 RRRR GGGG BBBB from 6-bit */
			words[i] = (uint16_t) ((rgb[3 * i] & 0x3c) << 6 | (rgb[3 * i + 1] & 0x3c) << 2 |
				(rgb[3 * i + 2] & 0x3c) >> 2);
		EsetPalette(first, count, words);
	} else {
		uint32_t longs[256];
		for (int i = 0; i < count; i++) {
			uint32_t r = rgb[3 * i] & 0x3f, g = rgb[3 * i + 1] & 0x3f, b = rgb[3 * i + 2] & 0x3f;
			longs[i] = (r << 2 | r >> 4) << 16 | (g << 2 | g >> 4) << 8 | (b << 2 | b >> 4);
		}
		VsetRGB(first, count, longs);
	}
}

int eb_surfaces(void)
{
	return FRAMES;
}

struct ESurface *eb_surface(int n)
{
	return &surfaces[n];
}

static const uint8_t *last_shown;

void eb_show(struct ESurface *s)
{
	int f = (int) (s - surfaces);
	if (f >= 0 && f < FRAMES) {
		show_at(s->pixels, frame_viewed[f], frame_vx[f], frame_vy[f]);
		if (!frame_viewed[f])
			view_kept[f] = 0;           /* (shown without the view: a menu, the intro) */
		if (view_tracked == f)
			view_tracked = -1;
		frame_viewed[f] = 0;
	} else
		show_at(s->pixels, 0, 0, 0);
	last_shown = s->pixels;
}

#ifdef ENGINE_TOS_SHOT                  /* (-DENGINE_TOS_SHOT=n: every n-th frame saved, SHOTnnnn.PPM) */
static void shot(uint32_t frame)
{
	char name[16];
	snprintf(name, sizeof name, "SHOT%04lu.PPM", (unsigned long) frame % 10000);
	FILE *f = fopen(name, "wb");
	const uint8_t *pal = e_palette();

	if (f == NULL || last_shown == NULL)
		return;
	fprintf(f, "P6\n%d %d\n255\n", W, H);
	for (int i = 0; i < W * H; i++) {
		const uint8_t *c = pal + 3 * last_shown[i];
		fputc(c[0] << 2, f);
		fputc(c[1] << 2, f);
		fputc(c[2] << 2, f);
	}
	fclose(f);
}
#endif

void eb_palette(const uint8_t rgb[768])
{
	palette_set(0, 256, rgb);
}

/* The colours the light changed, all; the cycling ones (224-254) every 15 blanks. */
void eb_palette_cycle(void)
{
	static uint32_t cycled_at, light_seen;

	if (e_palette_changes() != light_seen) {
		light_seen = e_palette_changes();
		palette_set(0, 256, e_palette());
	}
	if (eb_blanks() - cycled_at < 15)
		return;
	cycled_at = eb_blanks();
	palette_set(224, 31, e_palette_cycle() + 224 * 3);
}

void eb_jolt(void)
{
	jolt = 1;
}

/* ---- the intro's frames ---- */

static int intro_f;
static uint32_t intro_shown_at;
static uint32_t pad_take(volatile uint32_t *gathered);
static volatile uint32_t vbl_pressed, vbl_ways, vbl_typed, vbl_held, vbl_keys;

struct ESurface *eb_frame_next(void)
{
	return &surfaces[(intro_f + 1) % FRAMES];
}

static void quit_check(uint32_t frame);

static int intro_key(void)
{
	quit_check(0);
	static const uint32_t bit[6] = { PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, PAD_A, PAD_B };
	static const int key[6] = { E_KEY_UP, E_KEY_DOWN, E_KEY_LEFT, E_KEY_RIGHT, E_KEY_NEXT, E_KEY_BACK };
	uint32_t pressed = pad_take(&vbl_pressed);
#ifdef ENGINE_TOS_PADLOG
	static int logged;
	if (pressed || !logged++) {
		char t[48];
		snprintf(t, sizeof t, "intro pressed %08lx held %08lx\n", (unsigned long) pressed, (unsigned long) vbl_held);
		eb_log(t);
	}
#endif

	for (int b = 0; b < 6; b++)
		if (pressed & bit[b])
			return key[b];
#ifdef ENGINE_DESKTOP
	/* (Esc ends it; any other key, or a click, as A) */
	for (int c; (c = eb_key_take()) != 0;)
		return c == 27 ? E_KEY_BACK : E_KEY_NEXT;
	if (pressed & (MOUSE_LEFT | MOUSE_RIGHT))
		return E_KEY_NEXT;
#endif
	return 0;
}

int eb_frame_show(const uint8_t rgb[768], int ticks)
{
	eb_sound_service();
	while ((int32_t) (eb_blanks() - (intro_shown_at + (uint32_t) (ticks > 0 ? ticks : 0))) < 0)
		;
	intro_f = (intro_f + 1) % FRAMES;
	show_at(surfaces[intro_f].pixels, 0, 0, 0);
	palette_set(0, 256, rgb);
	intro_shown_at = eb_blanks();
	return intro_key();
}

int eb_frame_again(const uint8_t rgb[768], int ticks)
{
	eb_sound_service();
	while ((int32_t) (eb_blanks() - (intro_shown_at + (uint32_t) (ticks > 0 ? ticks : 1))) < 0)
		;
	palette_set(0, 256, rgb);
	intro_shown_at = eb_blanks();
	return intro_key();
}

void eb_idle(int32_t blanks)
{
	quit_check(0);
	hades_poll();
	(void) blanks;
	eb_sound_service();
}

void eb_front_idle(void)
{
	quit_check(0);
	hades_poll();
	eb_sound_service();
}

/* ---- drawing (the core's own, in C) ---- */

/* A frame kept: most frames show the view where it was the last time that frame was drawn (the
 * avatar between steps, standing, talking: on a walk under Hatari 64% on the Falcon, 82% on the
 * TT). Such a frame still holds the ring's view, but where something was drawn over it then:
 * what the drawing here wrote (tracked, a span a row) and what the core wrote itself
 * (e_drawn_rects). Only those are copied from the ring again, not the whole view, while the ring
 * under the view has not changed since (ring_wrote: the ring's writes, the backend's calls' and
 * the core's own, e_ring_changed). A frame drawn in any other way, or shown without the view, is
 * not kept. */
static uint8_t view_kept[FRAMES];
static int16_t kept_x[FRAMES], kept_y[FRAMES];
static int view_tracked = -1;           /* the frame drawn in since its eb_view, till it is shown */
static const uint8_t *ring_px;
static int view_keeping = 1;            /* U7TOS.INF "keep off": the whole view copied each frame */
static int16_t span_lo[FRAMES][H], span_hi[FRAMES][H];  /* each row's pixels written; lo > hi: none */
static uint32_t views_kept, views_copied;

/* Some of [a0, a1] (inclusive, in a ring of size) in [v, v + len) round it. */
static int ring_hits(int a0, int a1, int v, int len, int size)
{
	int d = (a0 - v) % size;
	if (d < 0)
		d += size;
	return d < len || a1 - a0 >= size - d;
}

static void ring_wrote(int x0, int y0, int x1, int y1)
{
	for (int f = 0; f < FRAMES; f++)
		if (view_kept[f] && ring_hits(x0, x1, kept_x[f], W, ring_w) && ring_hits(y0, y1, kept_y[f], H, ring_h))
			view_kept[f] = 0;
}

/* dst written in left, top, right, bottom (inclusive, within it). */
static void wrote(const struct ESurface *dst, int x0, int y0, int x1, int y1)
{
	if (x0 > x1 || y0 > y1)
		return;
	if (dst->pixels == ring_px) {
		ring_wrote(x0, y0, x1, y1);
		return;
	}
	int f = (int) (dst - surfaces);
	if (f < 0 || f >= FRAMES)
		return;
	if (f != view_tracked) {
		view_kept[f] = 0;
		return;
	}
	if (x0 < 0)
		x0 = 0;
	if (x1 > W - 1)
		x1 = W - 1;
	if (y0 < 0)
		y0 = 0;
	if (y1 > H - 1)
		y1 = H - 1;
	for (int y = y0; y <= y1; y++) {
		if (x0 < span_lo[f][y])
			span_lo[f][y] = (int16_t) x0;
		if (x1 > span_hi[f][y])
			span_hi[f][y] = (int16_t) x1;
	}
}

/* (a run of eb_shape's, in the tracked frame) */
static inline void wrote_row(int f, int y, int x0, int x1)
{
	if (x0 < span_lo[f][y])
		span_lo[f][y] = (int16_t) x0;
	if (x1 > span_hi[f][y])
		span_hi[f][y] = (int16_t) x1;
}

/* The ring's view (corner sx, sy) copied into the frame's row y from x0 to x1. */
static void view_row(struct ESurface *dst, const struct ESurface *ring, int sx, int sy, int y, int x0,
	int x1)
{
	const uint8_t *from = ring->pixels + (int32_t) ((sy + y) % ring->h) * ring->pitch;
	uint8_t *to = dst->pixels + (int32_t) y * dst->pitch;
	int rx = (sx + x0) % ring->w, n = x1 - x0 + 1;
	int first = ring->w - rx < n ? ring->w - rx : n;
	memcpy(to + x0, from + rx, (size_t) first);
	if (first < n)
		memcpy(to + x0 + first, from, (size_t) (n - first));
}

void eb_copy(struct ESurface *dst, int16_t dx, int16_t dy, const struct ESurface *src, int16_t sx,
	int16_t sy, int16_t w, int16_t h)
{
	wrote(dst, dx, dy, dx + w - 1, dy + h - 1);
	for (int16_t r = 0; r < h; r++)
		memcpy(dst->pixels + (dy + r) * dst->pitch + dx, src->pixels + (sy + r) * src->pitch + sx,
			(size_t) w);
}

int eb_view(struct ESurface *dst, const struct ESurface *ring, int16_t sx, int16_t sy)
{
	int f = (int) (dst - surfaces);
	int16_t r[4];
	ring_px = ring->pixels;
	ring_w = ring->w;
	ring_h = ring->h;
	if (e_ring_changed(r))
		ring_wrote(r[0], r[1], r[2], r[3]);
	if (f < 0 || f >= FRAMES) {
		e_copy_view(dst, ring, sx, sy);
		return 1;
	}
	frame_viewed[f] = 1;
	frame_vx[f] = sx;
	frame_vy[f] = sy;
	if (view_keeping && view_kept[f] && kept_x[f] == sx && kept_y[f] == sy) {
		/* (the frame's own drawing over the view taken off it again) */
		const int16_t (*d)[4];
		int n = e_drawn_rects(dst, &d);
		for (int y = 0; y < H; y++)
			if (span_lo[f][y] <= span_hi[f][y])
				view_row(dst, ring, sx, sy, y, span_lo[f][y], span_hi[f][y]);
		for (int i = 0; i < n; i++) {
			int x0 = d[i][0] < 0 ? 0 : d[i][0], x1 = d[i][2] > W - 1 ? W - 1 : d[i][2];
			int y1 = d[i][3] > H - 1 ? H - 1 : d[i][3];
			if (x0 <= x1)
				for (int y = d[i][1] < 0 ? 0 : d[i][1]; y <= y1; y++)
					view_row(dst, ring, sx, sy, y, x0, x1);
		}
		views_kept++;
#ifdef ENGINE_TOS_SCRCHK
		/* (the check: the frame now as the whole view copied would have it) */
		static uint8_t whole[W * H];
		static uint32_t keep_checked, keep_bad;
		struct ESurface w = *dst;
		w.pixels = whole;
		w.pitch = W;
		e_copy_view(&w, ring, sx, sy);
		int bad = 0;
		for (int y = 0; y < H; y++)
			bad += memcmp(whole + y * W, dst->pixels + y * dst->pitch, W) != 0;
		keep_checked++;
		keep_bad += bad != 0;
		if ((keep_checked & 63) == 0 || (bad && keep_bad < 8)) {
			char text[80];
			snprintf(text, sizeof text, "KEEPCHK %lu kept frames checked, %lu bad (%d rows)\n",
				(unsigned long) keep_checked, (unsigned long) keep_bad, bad);
			eb_log(text);
		}
#endif
	} else {
		e_copy_view(dst, ring, sx, sy);
		views_copied++;
	}
	view_kept[f] = 1;
	kept_x[f] = sx;
	kept_y[f] = sy;
	for (int y = 0; y < H; y++) {
		span_lo[f][y] = W;
		span_hi[f][y] = -1;
	}
	view_tracked = f;
	return 1;
}

int eb_movers(struct ESurface *frame, const struct EMoverDraw *list, int n, int16_t vx,
	int16_t vy, const void *const *shapes)
{
	(void) frame; (void) list; (void) n; (void) vx; (void) vy; (void) shapes;
	return 0;
}

int eb_blend(struct ESurface *frame, const uint32_t *runs, int16_t x, int16_t y, const uint8_t *tables,
	int16_t w, int16_t h)
{
	(void) frame; (void) runs; (void) x; (void) y; (void) tables; (void) w; (void) h;
	return 0;
}

void eb_fill(struct ESurface *dst, int16_t x, int16_t y, int16_t w, int16_t h, uint8_t c)
{
	wrote(dst, x, y, x + w - 1, y + h - 1);
	for (int16_t r = 0; r < h; r++)
		memset(dst->pixels + (y + r) * dst->pitch + x, c, (size_t) w);
}

void eb_clear(struct ESurface *dst, int16_t x, int16_t y, int16_t w, int16_t h)
{
	eb_fill(dst, x, y, w, h, 0);
}

void eb_tiles(struct ESurface *dst, const struct EFlat flats[E_FLAT_TYPES],
	const struct ETileChunk *chunks, int n)
{
	for (int c = 0; c < n; c++) {
		int32_t at = chunks[c].to - dst->pixels;
		int x0 = (int) (at % dst->pitch), y0 = (int) (at / dst->pitch);
		wrote(dst, x0, y0, x0 + (int) chunks[c].across * 8 - 1, y0 + (int) chunks[c].down * 8 - 1);
	}
	for (int c = 0; c < n; c++)
		for (uint32_t row = 0; row < chunks[c].down; row++)
			for (uint32_t col = 0; col < chunks[c].across; col++) {
				const uint8_t *cell = chunks[c].cells + (row * 16 + col) * 2;
				uint16_t tf = (uint16_t) (cell[0] | cell[1] << 8), type = tf & 0x3ff;
				uint16_t fr = (tf >> 10) & 31;
				uint32_t *to = (uint32_t *) (chunks[c].to + row * 8 * dst->pitch + col * 8);
				const uint32_t *from = type < E_FLAT_TYPES && flats[type].pixels != NULL
					&& fr < flats[type].frames ? (const uint32_t *) (flats[type].pixels + fr * 64) : NULL;
				uint32_t step = dst->pitch / 4;
				if (from != NULL)
					for (int r = 0; r < 8; r++, to += step, from += 2) {
						to[0] = from[0];
						to[1] = from[1];
					}
				else
					for (int r = 0; r < 8; r++, to += step)
						to[0] = to[1] = 0;
			}
}

/* The engine's runs (engine.h), each clipped whole to clip (left, top, right, bottom, inclusive).
 * Flipped, a run goes down the screen. */
void eb_shape(struct ESurface *dst, const int16_t clip[4], const uint32_t *runs, int16_t x,
	int16_t y, uint8_t flipped)
{
	uint8_t *px0 = dst->pixels;
	int pitch = dst->pitch;
	int f = (int) (dst - surfaces), tracking = 0;

	if (f >= 0 && f < FRAMES && f == view_tracked)
		tracking = 1;
	else
		wrote(dst, clip[0], clip[1], clip[2], clip[3]);    /* (the ring, or not kept) */
	for (uint32_t h; (h = *runs++) != 0;) {
		int across = E_RUN_ACROSS(h), along = E_RUN_ALONG(h), len = (int) E_RUN_LENGTH(h);
		const uint8_t *src = (const uint8_t *) runs;
		int fill = (h & E_RUN_FILL) != 0;
		runs += fill ? 1 : (len + 3) / 4;
		if (!flipped) {
			int ry = y + across, rx = x + along, skip = 0;
			if (ry < clip[1] || ry > clip[3])
				continue;
			if (rx < clip[0]) {
				skip = clip[0] - rx;
				rx = clip[0];
			}
			int n = len - skip;
			if (rx + n - 1 > clip[2])
				n = clip[2] - rx + 1;
			if (n <= 0)
				continue;
			uint8_t *to = px0 + ry * pitch + rx;
			if (tracking)
				wrote_row(f, ry, rx, rx + n - 1);
			if (fill)
				run_fill(to, src[0], n);
			else
				run_copy(to, src + skip, n);
		} else {
			int rx = x + across, ry = y + along, skip = 0;
			if (rx < clip[0] || rx > clip[2])
				continue;
			if (ry < clip[1]) {
				skip = clip[1] - ry;
				ry = clip[1];
			}
			int n = len - skip;
			if (ry + n - 1 > clip[3])
				n = clip[3] - ry + 1;
			if (n <= 0)
				continue;
			uint8_t *to = px0 + ry * pitch + rx;
			if (tracking)
				for (int k = 0; k < n; k++)
					wrote_row(f, ry + k, rx, rx);
			if (fill)
				for (uint8_t c = src[0]; n > 0; n--, to += pitch)
					*to = c;
			else
				for (src += skip; n > 0; n--, to += pitch)
					*to = *src++;
		}
	}
}

void eb_scaled(struct ESurface *f, const uint8_t *px, int w, int h, int x0, int y0, int scale)
{
	if (scale <= 0)
		return;
	int dw = w * scale / 256, dh = h * scale / 256;
	int dx0 = x0 < 0 ? 0 : x0, dy0 = y0 < 0 ? 0 : y0;
	int dx1 = x0 + dw > f->w ? f->w : x0 + dw, dy1 = y0 + dh > f->h ? f->h : y0 + dh;
	wrote(f, dx0, dy0, dx1 - 1, dy1 - 1);
	uint32_t step = (uint32_t) (256u * 65536u / (uint32_t) scale);
	for (int dy = dy0; dy < dy1; dy++) {
		uint32_t sy = (uint32_t) (dy - y0) * step >> 16;
		if (sy >= (uint32_t) h)
			break;
		const uint8_t *src = px + sy * (uint32_t) w;
		uint8_t *dst = f->pixels + dy * f->pitch;
		uint32_t sx = (uint32_t) (dx0 - x0) * step;
		for (int dx = dx0; dx < dx1; dx++, sx += step)
			if ((sx >> 16) < (uint32_t) w && src[sx >> 16])
				dst[dx] = src[sx >> 16];
	}
}

uint32_t eb_convert(const uint8_t *raw, uint32_t size, uint8_t *out, uint32_t room)
{
	return e_convert_shape(raw, size, out, room);
}

void eb_finish(void)
{
}

int eb_busy(void)
{
	return 0;
}

/* ---- sound ----
 *
 * DMA sound plays a ring in ST RAM, signed 8-bit mono, round and round (TT 12517 Hz, Falcon
 * 12292). The mixer, run in the vertical blank (mix), fills it up to MIX_LEAD samples past where
 * the DMA reads: the four channels of sounds (16-bit at E_SOUND_RATE, each stepped to the
 * output's rate, at its volume, which glides a step a blank as the Jaguar's does) and the music.
 *
 * The music: the songs recorded (ENGINE/MUSIC.PCM, tools/musicpcm.c), read from the file into
 * music_buf by the program (music_fill: no GEMDOS in an interrupt), played by the mixer. Which
 * song, and from where, the engine says with its writes' stream (eb_music_track: from that place
 * in its ring on); the stream is followed at the music's pace (music_follow, the ticks the
 * mixer has played), for its place in the ring (eb_music_read), its end, and those changes.
 * Without MUSIC.PCM the stream is followed all the same, silent. */

#define DMA_CONTROL ((volatile uint8_t *) 0xffff8901)     /* bit 0 play, bit 1 repeat */
#define DMA_START ((volatile uint8_t *) 0xffff8903)       /* high, mid, low on odd bytes */
#define DMA_COUNTER ((volatile uint8_t *) 0xffff8909)
#define DMA_END ((volatile uint8_t *) 0xffff890f)
#define DMA_MODE ((volatile uint8_t *) 0xffff8921)        /* bit 7 mono, bits 1-0 rate */
#define RING 16384                      /* 1.3 s; a power of two */
#define MIX_LEAD 1024                   /* samples mixed ahead of the DMA (82 ms) */
#define CHANNELS 4
#define STOP_FADE 64                    /* samples a stopped sound fades out over */
/* The limiter: the mix (4 times the Jaguar's level, in 8-bit steps) straight up to KNEE, the rest
 * up to LIMIT bent into what is left below 127; past LIMIT, clipped. */
#define LIMIT 512
#define KNEE 80
static int8_t limiter[2 * LIMIT];
static uint32_t mix_clipped;            /* samples past LIMIT (the log's) */

static void make_limiter(void)
{
	for (int x = -LIMIT; x < LIMIT; x++) {
		int a = x < 0 ? -x : x, v = a;
		if (a > KNEE)       /* (KNEE..LIMIT into KNEE..127, a quarter-circle's worth of bend) */
			v = KNEE + (int) ((int32_t) (127 - KNEE) * (a - KNEE) * (2 * (LIMIT - KNEE) - (a - KNEE))
				/ ((int32_t) (LIMIT - KNEE) * (LIMIT - KNEE)));
		limiter[x + LIMIT] = (int8_t) (x < 0 ? -v : v);
	}
}

static int8_t *ring;
static uint32_t out_rate;
static uint32_t mixed;                  /* the ring's offset mixed up to */
static volatile uint32_t mix_clock;     /* samples mixed, ever */
static uint32_t sound_dry;
static int sound_on;

static struct {
	const uint8_t *base;                /* its samples, 16-bit big-endian */
	uint32_t n;                         /* how many */
	uint32_t pos;                       /* where it is, in samples */
	uint16_t frac;                      /* and in 65536ths of one */
	const uint8_t *round;               /* one that goes round: what it goes on with at its end */
	uint32_t round_n;
	int vol, to_vol;                    /* the two sides' volumes summed, 0-510 */
	int fade;                           /* stopped: samples of fade left (its volume to 0) */
} chan[CHANNELS];
static uint32_t chan_step;              /* E_SOUND_RATE in output samples, 16.16 */

static uint16_t lock(void)
{
	uint16_t sr;
	__asm__ volatile ("move.w %%sr,%0; ori.w #0x0700,%%sr" : "=d" (sr) :: "memory");
	return sr;
}

static void unlock(uint16_t sr)
{
	__asm__ volatile ("move.w %0,%%sr" :: "d" (sr) : "memory");
}

/* the music's */
#define MUSIC_BUF 65536                 /* 5 s at 12517; a power of two */
#define MUSIC_CHUNK 8192
static FILE *music_file;
static uint32_t music_rate, music_songs;
static uint8_t *music_table;            /* MUSIC.PCM's entries */
static int8_t *music_buf;
static volatile uint8_t music_on;       /* the mixer plays music_buf */
static uint32_t music_at, music_n;      /* the song's samples in the file, how many */
static uint32_t music_loaded;           /* samples of it read into music_buf, from music_first */
static uint32_t music_first;            /* the sample of the song music_buf starts at */
static volatile uint32_t music_pos;     /* the mixer's place, samples from music_first */
static uint16_t music_frac;             /* and 65536ths of one */
static uint32_t music_step;             /* music_rate in output samples, 16.16 */
static int32_t music_mul;               /* a sample times this >> 8: the output's (scale, gain) */
static int32_t music_scale = 256;
static int music_gain = E_MUSIC_GAIN;
static int32_t music_tabs[2][256];      /* a sample (its byte) times music_mul >> 8 */
static uint8_t music_outs[2][256];      /* and that through the limiter: the output, music alone */
static volatile uint8_t music_which;    /* the pair the mixer reads */
static void make_limiter(void);

static void music_set_mul(void)
{
	static int limiter_made;
	if (!limiter_made) {
		make_limiter();
		limiter_made = 1;
	}
	music_mul = (int32_t) ((int64_t) music_scale * music_gain >> 10);
	int w = !music_which;                   /* (the pair the mixer isn't reading) */
	for (int b = 0; b < 256; b++) {
		int32_t x = ((int8_t) b * music_mul >> 8) >> 6;
		music_tabs[w][b] = (int8_t) b * music_mul >> 8;
		if (x < -LIMIT || x >= LIMIT)
			x = x < 0 ? -LIMIT : LIMIT - 1;
		music_outs[w][b] = (uint8_t) limiter[x + LIMIT];
	}
	music_which = (uint8_t) w;
}

/* The mix's last pass: each sample's sum (the sounds', from sums, or none) and the music's, through
 * the limiter, four to a long written to the ring. The music's place is a 16.16 count that wraps
 * with music_buf (65536 samples); m of the n samples have music (past those, it isn't read yet: a
 * gap). Music alone, each output byte is its sample's in a table. */
static inline __attribute__((always_inline)) void mix_out(const int32_t *sums, uint32_t n,
	int music)
{
	const int8_t *lim = limiter + LIMIT, *mb = music_buf;
	const int32_t *mt = music_tabs[music_which];
	const uint8_t *mo = music_outs[music_which];
	uint32_t *out = (uint32_t *) (void *) (ring + mixed);
	uint32_t *end = (uint32_t *) (void *) (ring + RING);
	uint32_t step = music_step, m = 0, acc = 0;
	if (music) {
		uint32_t pos = music_pos, avail = music_loaded > pos ? music_loaded - pos : 0;
		if (avail >= n * ((step >> 16) + 1) + 1)
			m = n;
		else
			while (m < n && (music_frac + m * step) >> 16 < avail)
				m++;
		acc = (pos & (MUSIC_BUF - 1)) << 16 | music_frac;
	}
	if (sums == NULL && m == n) {
		for (uint32_t k = 0; k < n; k += 4) {
			uint32_t w = mo[(uint8_t) mb[acc >> 16]];
			acc += step;
			w = w << 8 | mo[(uint8_t) mb[acc >> 16]];
			acc += step;
			w = w << 8 | mo[(uint8_t) mb[acc >> 16]];
			acc += step;
			w = w << 8 | mo[(uint8_t) mb[acc >> 16]];
			acc += step;
			*out++ = w;
			if (out == end)
				out = (uint32_t *) (void *) ring;
		}
	} else {
		for (uint32_t k = 0; k < n; k += 4) {
			uint32_t w = 0;
			for (uint32_t j = k; j < k + 4; j++) {
				int32_t x = sums != NULL ? sums[j] : 0;
				if (j < m) {
					x += mt[(uint8_t) mb[acc >> 16]];
					acc += step;
				}
				x >>= 6;
				if ((uint32_t) (x + LIMIT) >= 2 * LIMIT) {
					mix_clipped++;
					x = x < 0 ? -LIMIT : LIMIT - 1;
				}
				w = w << 8 | (uint8_t) lim[x];
			}
			*out++ = w;
			if (out == end)
				out = (uint32_t *) (void *) ring;
		}
	}
	if (music) {
		uint32_t t = music_frac + m * step;
		music_pos += t >> 16;
		music_frac = (uint16_t) t;
	}
}

static void mix(void)
{
	uint32_t a, b;
	do {
		a = (uint32_t) DMA_COUNTER[0] << 16 | (uint32_t) DMA_COUNTER[2] << 8 | DMA_COUNTER[4];
		b = (uint32_t) DMA_COUNTER[0] << 16 | (uint32_t) DMA_COUNTER[2] << 8 | DMA_COUNTER[4];
	} while (a != b);
	uint32_t reading = (a - (uint32_t) (uintptr_t) ring) & (RING - 1);
	uint32_t ahead = (mixed - reading) & (RING - 1);
	if (ahead > MIX_LEAD + MIX_LEAD / 2 && ahead < RING - MIX_LEAD) {
		/* (not caught up with: over MIX_LEAD ahead already, nothing to do) */
		return;
	}
	if (ahead >= RING - MIX_LEAD) {     /* (the DMA went past what was mixed: dry) */
		sound_dry++;
		mixed = reading & ~3u;
		ahead = reading & 3;
	}
	/* (in fours: the ring written a long at a time, mixed kept a multiple of 4) */
	uint32_t n = (MIX_LEAD - (ahead < MIX_LEAD ? ahead : MIX_LEAD)) & ~3u;
	if (n == 0)
		return;
	static int32_t sums[MIX_LEAD];
	int any = 0;
	for (int c = 0; c < CHANNELS; c++)
		any |= chan[c].n != 0;
	if (any)
		memset(sums, 0, n * sizeof sums[0]);
	for (int c = 0; c < CHANNELS; c++) {   /* (the volumes ramped whether it plays or not) */
		chan[c].vol += chan[c].vol < chan[c].to_vol ? (chan[c].to_vol - chan[c].vol > 4 ? 4 : chan[c].to_vol - chan[c].vol)
			: chan[c].vol > chan[c].to_vol ? -(chan[c].vol - chan[c].to_vol > 4 ? 4 : chan[c].vol - chan[c].to_vol) : 0;
		for (uint32_t k = 0; k < n && chan[c].n != 0; k++) {
			uint32_t i = chan[c].pos;
			if (i >= chan[c].n) {
				if (chan[c].round != NULL && chan[c].fade == 0) {
					chan[c].base = chan[c].round;
					chan[c].pos -= chan[c].n;
					chan[c].n = chan[c].round_n;
					i = chan[c].pos;
				} else {
					chan[c].n = 0;
					break;
				}
			}
			const uint8_t *p = chan[c].base + 2 * i;
			int32_t v = (int16_t) (p[0] << 8 | p[1]);
			int vol = chan[c].vol;
			if (chan[c].fade) {
				vol = vol * chan[c].fade / STOP_FADE;
				if (--chan[c].fade == 0) {
					chan[c].n = 0;
					break;
				}
			}
			sums[k] += v * vol >> 9;
			uint32_t f = chan[c].frac + (chan_step & 0xffff);
			chan[c].pos += (chan_step >> 16) + (f >> 16);
			chan[c].frac = (uint16_t) f;
		}
	}
	/* (the mix at the Jaguar's levels, made 4 times louder: 8 bits, where the Jaguar has 16, keep a
	 * quiet song in a few steps otherwise; the loudest bent down by the limiter's table) */
	if (any)
		music_on ? mix_out(sums, n, 1) : mix_out(sums, n, 0);
	else
		music_on ? mix_out(NULL, n, 1) : mix_out(NULL, n, 0);
	mixed = (mixed + n) & (RING - 1);
	mix_clock += n;
}

static int16_t old_adder, old_adc;
static int snd_locked;

static void sound_init(void)
{
	if (machine == MACHINE_HADES) {
		eb_log("no DMA sound on this machine: silent\n");
		return;
	}
	ring = (int8_t *) Mxalloc(RING, 0);         /* ST RAM, where the DMA reads */
	if (ring == NULL || (long) ring < 0) {
		ring = NULL;
		eb_log("no ST RAM for the sound\n");
		return;
	}
	memset(ring, 0, RING);
	make_limiter();
	uint32_t start = (uint32_t) (uintptr_t) ring, end = start + RING;
	if (machine == MACHINE_FALCON) {
		snd_locked = Locksnd() == 1;
		old_adder = (int16_t) Soundcmd(ADDERIN, -1);
		old_adc = (int16_t) Soundcmd(ADCINPUT, -1);
		Buffoper(0);
		Setmode(MONO8);
		Devconnect(DMAPLAY, DAC, CLK25M, CLK12K, NO_SHAKE);
		Soundcmd(ADDERIN, MATIN);
		Setbuffer(SR_PLAY, (void *) (uintptr_t) start, (void *) (uintptr_t) end);
		Buffoper(SB_PLA_ENA | SB_PLA_RPT);
		out_rate = 12292;
	} else {
		DMA_CONTROL[0] = 0;
		DMA_START[0] = (uint8_t) (start >> 16);     /* high byte first: it clears the others */
		DMA_START[2] = (uint8_t) (start >> 8);
		DMA_START[4] = (uint8_t) start;
		DMA_END[0] = (uint8_t) (end >> 16);
		DMA_END[2] = (uint8_t) (end >> 8);
		DMA_END[4] = (uint8_t) end;
		DMA_MODE[0] = 0x81;                         /* mono, 12517 Hz */
		DMA_CONTROL[0] = 3;                         /* play, repeat */
		out_rate = 12517;
	}
	chan_step = (uint32_t) (((uint64_t) E_SOUND_RATE << 16) / out_rate);
	/* the songs recorded */
	uint8_t head[16];
	char name[200];
	snprintf(name, sizeof name, "%sENGINE/MUSIC.PCM", data_root);
	music_buf = music_by == MUSIC_ADLIB ? malloc(MUSIC_BUF) : NULL;
	if (music_buf != NULL && (music_file = fopen(name, "rb")) != NULL
		&& fread(head, 1, 16, music_file) == 16 && memcmp(head, "U7PCM1", 6) == 0) {
		music_rate = (uint32_t) head[8] << 24 | head[9] << 16 | head[10] << 8 | head[11];
		music_songs = (uint32_t) head[12] << 24 | head[13] << 16 | head[14] << 8 | head[15];
		music_table = malloc(16 * music_songs);
		if (music_table == NULL || fread(music_table, 16, music_songs, music_file) != music_songs) {
			fclose(music_file);
			music_file = NULL;
		}
		music_step = (uint32_t) (((uint64_t) music_rate << 16) / out_rate);
	} else if (music_file != NULL) {
		fclose(music_file);
		music_file = NULL;
	}
	if (music_file == NULL && music_by == MUSIC_ADLIB)
		eb_log("no ENGINE/MUSIC.PCM: no music\n");
	mixed = 0;
	sound_on = 1;
}

static void sound_shutdown(void)
{
	if (!sound_on)
		return;
	sound_on = 0;
	if (machine == MACHINE_FALCON) {
		Buffoper(0);
		Soundcmd(ADCINPUT, old_adc);
		Soundcmd(ADDERIN, old_adder);
		if (snd_locked)
			Unlocksnd();
	} else
		DMA_CONTROL[0] = 0;
}

int eb_sound(const uint8_t *samples, uint32_t n, int volume, int pan)
{
	int c = 0;

	if (!sound_on)
		return -1;
	/* (the one with least left; one that goes round, the last taken) */
	for (int k = 1; k < CHANNELS; k++) {
		uint32_t lk = chan[k].round != NULL ? 0xffffffffu : chan[k].n - chan[k].pos;
		uint32_t lc = chan[c].round != NULL ? 0xffffffffu : chan[c].n - chan[c].pos;
		if (chan[k].n == 0)
			lk = 0;
		if (chan[c].n == 0)
			lc = 0;
		if (lk < lc)
			c = k;
	}
	int v = E_SIDE(volume, 127 - pan) + E_SIDE(volume, pan);
	uint16_t sr = lock();
	chan[c].base = samples;
	chan[c].n = n;
	chan[c].pos = 0;
	chan[c].frac = 0;
	chan[c].round = NULL;
	chan[c].fade = 0;
	chan[c].vol = chan[c].to_vol = v;
	unlock(sr);
	return c;
}

void eb_sound_loop(int c, const uint8_t *from, uint32_t n)
{
	if (c >= 0 && c < CHANNELS && chan[c].n != 0 && n != 0) {
		uint16_t sr = lock();
		chan[c].round = from;
		chan[c].round_n = n;
		unlock(sr);
	}
}

void eb_sound_volume(int c, int volume, int pan)
{
	if (c >= 0 && c < CHANNELS)
		chan[c].to_vol = E_SIDE(volume, 127 - pan) + E_SIDE(volume, pan);
}

const uint8_t *eb_sound_from(int c)
{
	if (c < 0 || c >= CHANNELS || chan[c].n == 0 || chan[c].fade)
		return NULL;
	return chan[c].base + 2 * chan[c].pos;
}

void eb_sound_stop(int c)
{
	if (c >= 0 && c < CHANNELS && chan[c].n != 0 && !chan[c].fade) {
		uint16_t sr = lock();
		chan[c].fade = STOP_FADE;
		chan[c].round = NULL;
		unlock(sr);
	}
}

int eb_sound_using(const uint8_t *from, uint32_t n, int stop)
{
	int using = 0;

	for (int c = 0; c < CHANNELS; c++) {
		const uint8_t *at = eb_sound_from(c);
		if (at != NULL && at >= from && at < from + n) {
			using++;
			if (stop)
				eb_sound_stop(c);
		}
	}
	return using;
}

static void music_follow(void);
static void music_fill(void);

void eb_sound_service(void)
{
	music_follow();
	music_fill();
}

/* Speech: read whole, made 16-bit at the sounds' rate by straight lines. */
int eb_speech(int16_t f, uint32_t at, uint32_t n, uint32_t rate, int volume)
{
	static uint8_t *raw, *made;
	static uint32_t made_bytes;
	uint32_t out = (uint32_t) ((uint64_t) n * E_SOUND_RATE / rate);

	if (!sound_on)
		return -1;
	if (made != NULL) {
		/* (a speech still playing is cut off by the next: its samples go) */
		uint16_t sr = lock();
		for (int c = 0; c < CHANNELS; c++)
			if (chan[c].base >= made && chan[c].base < made + made_bytes)
				chan[c].n = 0;
		unlock(sr);
	}
	free(raw);
	free(made);
	made_bytes = 2 * out + 2;
	raw = malloc(n);
	made = malloc(made_bytes);
	if (raw == NULL || made == NULL || plat_file_seek(f, (int32_t) at, PLAT_SEEK_SET) != (int32_t) at
		|| plat_file_read(f, raw, (int32_t) n) != (int32_t) n)
		return -1;
	uint32_t step = (uint32_t) (((uint64_t) rate << 16) / E_SOUND_RATE), i = 0, fr = 0;
	for (uint32_t k = 0; k < out; k++, fr += step, i += fr >> 16, fr &= 0xffff) {
		int a = raw[i] - 128, b = (i + 1 < n ? raw[i + 1] : 128) - 128;
		int v = (a << 8) + (((b - a) * (int) fr) >> 8);
		made[2 * k] = (uint8_t) (v >> 8);
		made[2 * k + 1] = (uint8_t) v;
	}
	return eb_sound(made, out, volume, 64);
}

uint32_t eb_sound_dry(void)
{
#ifdef ENGINE_TOS_SOUND_LOG
	static uint32_t said;
	if (mix_clipped - said > 1000) {
		char text[48];
		snprintf(text, sizeof text, "clipped %lu samples\n", (unsigned long) mix_clipped);
		eb_log(text);
		said = mix_clipped;
	}
#endif
	return sound_dry;
}

/* ---- the music ---- */

static struct EOplStream music_stream;
static uint32_t music_ticks;            /* the stream's ticks followed since its start */
static uint32_t music_clock0;           /* mix_clock at its start */
#define MARKS 8
static struct { uint32_t ring_at; int track; uint32_t pos; } marks[MARKS];
static int mark_n;

static uint32_t be32(const uint8_t *p)
{
	return (uint32_t) p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static void midi_request(int track, int from_loop);
static int midi_on;

/* The mixer on song track, from the place pos of its stream (its start or its loop). */
static void music_song(int track, uint32_t pos)
{
	music_on = 0;
	if (midi_on) {
		midi_request(track, pos != 8);
		return;
	}
	if (music_file == NULL || track < 0 || (uint32_t) track >= music_songs)
		return;
	const uint8_t *e = music_table + 16 * track;
	uint32_t loop_tick = be32(e + 8);
	music_at = be32(e);
	music_n = be32(e + 4);
	music_scale = (int32_t) be32(e + 12);
	music_set_mul();
	music_first = pos == 8 || loop_tick == 0xffffffffu ? 0 : loop_tick * music_rate / 60;
	music_loaded = 0;
	music_pos = 0;
	music_frac = 0;
	music_fill();
	music_on = music_n != 0;
#ifdef ENGINE_TOS_SOUND_LOG
	char text[96];
	snprintf(text, sizeof text, "song %d from %lu: sample %lu of %lu, mul %ld, blank %lu\n", track,
		(unsigned long) pos, (unsigned long) music_first, (unsigned long) music_n, (long) music_mul,
		(unsigned long) eb_blanks());
	eb_log(text);
#endif
}

/* music_buf topped up from the file, MUSIC_CHUNK at a time (silence past the song's end). */
static void music_fill(void)
{
	if (music_file == NULL || music_n == 0)
		return;
	while (music_loaded - music_pos <= MUSIC_BUF - MUSIC_CHUNK) {
		uint32_t at = music_first + music_loaded, n = MUSIC_CHUNK;
		int8_t *to = music_buf + (music_loaded & (MUSIC_BUF - 1));
		uint32_t real = at < music_n ? (music_n - at < n ? music_n - at : n) : 0;
		if (real != 0 && (fseek(music_file, (long) (music_at + at), SEEK_SET) != 0
			|| fread(to, 1, real, music_file) != real))
			real = 0;
		memset(to + real, 0, n - real);
		music_loaded += n;      /* (one write: the mixer reads up to it) */
	}
}

/* The stream followed to the ticks the mixer has played, the song changed where it says. */
static void music_follow(void)
{
	struct EOplStream *s = &music_stream;
	uint32_t due = (uint32_t) ((uint64_t) (mix_clock - music_clock0) * 60 / (out_rate ? out_rate : 1));

	if (s->ring == NULL)
		return;
	for (;;) {
		if (mark_n > 0 && marks[0].ring_at == s->rd) {
			music_song(marks[0].track, marks[0].pos);
			memmove(marks, marks + 1, (size_t) --mark_n * sizeof marks[0]);
			continue;
		}
		if (music_ticks >= due || s->ended)
			break;
		if (s->wait > 0) {
			s->wait--;
			music_ticks++;
			continue;
		}
		if (((s->wr - s->rd) & s->mask) < 2) {
			music_ticks = due;  /* (nothing there: the time goes by) */
			break;
		}
		uint8_t b = s->ring[s->rd];
		if (b == 0xff) {
			s->rd = (s->rd + 1) & s->mask;
			music_ticks++;
		} else if (b == 0xfd) {
			s->rd = (s->rd + 1) & s->mask;
			s->ended = 1;
		} else {
			uint8_t v = s->ring[(s->rd + 1) & s->mask];
			s->rd = (s->rd + 2) & s->mask;
			if (b == 0xfe) {
				s->wait = v - 1u;
				music_ticks++;
			}
		}
	}
}

void eb_music_ring(uint8_t *ring_bytes, uint32_t size)
{
	music_stream.ring = ring_bytes;
	music_stream.mask = size - 1;
	eb_music_restart();
}

uint32_t eb_music_read(void)
{
	music_follow();
	return music_stream.rd;
}

void eb_music_written(uint32_t wr)
{
	music_stream.wr = wr;
}

void eb_music_restart(void)
{
	music_on = 0;
	if (midi_on)
		midi_request(-1, 0);
	music_stream.rd = music_stream.wr = music_stream.wait = music_stream.frac = 0;
	music_stream.ended = 0;
	music_ticks = 0;
	music_clock0 = mix_clock;
	mark_n = 0;
}

void eb_music_track(int track, uint32_t pos, uint32_t ring_at)
{
	if (mark_n < MARKS) {
		marks[mark_n].ring_at = ring_at;
		marks[mark_n].track = track;
		marks[mark_n].pos = pos;
		mark_n++;
	}
	music_follow();
}

void eb_music_gain(int gain)
{
	music_gain = gain;
	music_set_mul();
}

int eb_music_ended(void)
{
	music_follow();
	return music_stream.ended;
}

/* ---- music by MIDI (U7TOS.INF's "music mt32" or "music gm") ----
 *
 * The songs as the original's MT-32 driver played them (ENGINE/MIDI.FLX, u7jaginstall --tos:
 * tools/musdro.cpp --mt32), sent to the MIDI port: as they are to an MT-32 (or CM-32L), or
 * through gm.c (0.3.0's) to a General MIDI synth. The engine says which song as it does for the
 * recorded songs (eb_music_track: music_song); the songs keep their own time, at the 60 Hz the
 * driver ran at, and loop at their own loops (the MT-32's arrangements are not the AdLib's).
 *
 * The bytes go into a queue that the MIDI ACIA's transmit interrupt empties (in the MIDI system
 * vector TOS's ACIA interrupt calls), fed by the vertical blank: first a bank's setup (the
 * driver's reset, its timbres, the patches) when the song wants the other bank, then the song.
 * After each memory write to an MT-32 the queue holds 40 ms, for an MT-32's first ROMs. */


#define MIDI_ACIA_STATUS ((volatile uint8_t *) 0xfffffc04)
#define MIDI_ACIA_DATA ((volatile uint8_t *) 0xfffffc06)
#define ACIA_TDRE 0x02
#define ACIA_TRANSMIT_IDLE 0x95
#define ACIA_TRANSMIT_INTERRUPT 0xb5
#define MIDI_QUEUE 16384                /* a power of two */
#define MIDI_ROOM 256                   /* fed only with this much free (gm.c's most for a byte) */
#define MIDI_HOLD 8                     /* 200 Hz ticks after an MT-32 memory write (40 ms) */

static uint8_t midi_queue[MIDI_QUEUE];
static volatile uint16_t midi_in, midi_out;
static volatile uint8_t midi_sending;
static volatile uint32_t midi_hold_until;
static long (*midi_old_vector)(void);

static uint8_t *midi_flx;               /* MIDI.FLX, whole */
static const uint8_t *midi_setup_at, *midi_setup_end;   /* a bank's setup going out */
static int midi_bank = -1;              /* the bank the synth has */
static const uint8_t *midi_song, *midi_at, *midi_loop;  /* the song, where it is, its loop */
static uint32_t midi_ticks, midi_t0;    /* its ticks played; the 200 Hz clock at its start */
static int midi_wait;                   /* ticks left of a wait */
static int midi_starting;               /* setup or silencing out first, then its clock */
static int midi_mid;                    /* fed into the queue partway through a message (or tick) */
static volatile int midi_req_track = -1, midi_req_loop;
static volatile uint16_t midi_req_seq;
static uint16_t midi_req_done;

/* (from the ACIA interrupt, IPL 6) */
static volatile uint32_t midi_calls, midi_sent;
void tos_midi_service(void)
{
	midi_calls++;
	if (!midi_sending || !(*MIDI_ACIA_STATUS & ACIA_TDRE))
		return;
	uint16_t o = midi_out;
	if (o == midi_in || (int32_t) (midi_hold_until - *HZ_200) > 0) {
		*MIDI_ACIA_STATUS = ACIA_TRANSMIT_IDLE;
		midi_sending = 0;
		return;
	}
	uint8_t b = midi_queue[o];
	*MIDI_ACIA_DATA = b;
	midi_sent++;
	midi_out = (uint16_t) ((o + 1) & (MIDI_QUEUE - 1));
	if (b == 0xf7 && music_by == MUSIC_MT32) {
		midi_hold_until = *HZ_200 + MIDI_HOLD;
		*MIDI_ACIA_STATUS = ACIA_TRANSMIT_IDLE;
		midi_sending = 0;
	}
}

__asm__(
	"	.text\n"
	"	.globl	_tos_midi_vector\n"
	"_tos_midi_vector:\n"
	"	movem.l	%d0-%d2/%a0-%a2,-(%sp)\n"
	"	jsr	_tos_midi_service\n"
	"	movem.l	(%sp)+,%d0-%d2/%a0-%a2\n"
	"	move.l	_midi_old_vector,-(%sp)\n"
	"	rts\n");
long tos_midi_vector(void);

static uint16_t midi_free(void)
{
	return (uint16_t) ((midi_out - midi_in - 1) & (MIDI_QUEUE - 1));
}

/* (the caller sees to the room) */
static void midi_put(const uint8_t *bytes, int16_t n)
{
	uint16_t in = midi_in;
	for (int16_t i = 0; i < n; i++) {
		midi_queue[in] = bytes[i];
		in = (uint16_t) ((in + 1) & (MIDI_QUEUE - 1));
	}
	midi_in = in;
}

/* the transmit interrupt on, when it is off, there is something to send and no hold */
static void midi_kick(void)
{
	if (!midi_sending && midi_in != midi_out && (int32_t) (midi_hold_until - *HZ_200) <= 0) {
		midi_sending = 1;
		*MIDI_ACIA_STATUS = ACIA_TRANSMIT_INTERRUPT;
	}
}

/* a byte of the game's MIDI out: as it is, or through gm.c */
static void midi_byte(uint8_t b)
{
	if (music_by == MUSIC_GM)
		gm_feed(&b, 1, midi_put);
	else
		midi_put(&b, 1);
}

/* every channel silent (sustain off, all notes off; through gm.c for its notes still on) */
static void midi_all_off(void)
{
	for (uint8_t c = 0; c < 16; c++) {
		uint8_t m[6] = { (uint8_t) (0xb0 | c), 0x40, 0, (uint8_t) (0xb0 | c), 0x7b, 0 };
		if (music_by == MUSIC_GM)
			gm_feed(m, 6, midi_put);
		else
			midi_put(m, 6);
	}
}

static const uint8_t *midi_entry(int e, uint32_t *size)
{
	uint8_t *f = midi_flx;
	uint32_t n = (uint32_t) f[0x54] | f[0x55] << 8 | f[0x56] << 16 | (uint32_t) f[0x57] << 24;
	if (e < 0 || (uint32_t) e >= n)
		return NULL;
	const uint8_t *t = f + 0x80 + 8 * e;
	uint32_t at = (uint32_t) t[0] | t[1] << 8 | t[2] << 16 | (uint32_t) t[3] << 24;
	*size = (uint32_t) t[4] | t[5] << 8 | t[6] << 16 | (uint32_t) t[7] << 24;
	return at != 0 && *size > 8 ? f + at : NULL;
}

/* Each vertical blank: a song asked for begun, the setup or the song fed into the queue. */
static void midi_vbl(void)
{
	if (!midi_on)
		return;
	/* (a song asked for once a setup has gone into the queue: never in the middle of a message) */
	if (midi_req_seq != midi_req_done && midi_setup_at == NULL && !midi_mid && midi_free() > 16 * 12 + MIDI_ROOM) {
		midi_req_done = midi_req_seq;
		midi_all_off();
		midi_song = midi_at = midi_loop = NULL;
		uint32_t size;
		const uint8_t *e = midi_req_track >= 0 ? midi_entry(midi_req_track, &size) : NULL;
		if (e != NULL) {
			uint32_t loop = be32(e), bank = be32(e + 4);
			midi_song = e + 8;
			midi_loop = loop != 0xffffffffu ? midi_song + loop : NULL;
			midi_at = midi_req_loop && midi_loop != NULL ? midi_loop : midi_song;
			midi_ticks = 0;
			midi_wait = 0;
			midi_starting = 1;
			if ((int) bank != midi_bank) {      /* (a setup still going is the other bank's: replaced) */
				const uint8_t *s = midi_entry(126 + (int) bank, &size);
				if (s != NULL) {
					midi_setup_at = s + 8;
					midi_setup_end = s + size;
				}
				midi_bank = (int) bank;
			}
		}
	}
	/* (the setup's messages each whole into the queue: room looked at between them) */
	while (midi_setup_at != NULL && (midi_mid || midi_free() > MIDI_ROOM + 300)) {
		uint8_t b = *midi_setup_at++;
		if (b == 0xfd || midi_setup_at >= midi_setup_end) {
			midi_setup_at = NULL;
			midi_mid = 0;
			break;
		}
		midi_byte(b);
		midi_mid = b != 0xf7;
	}
	if (midi_song != NULL && midi_setup_at == NULL) {
		if (midi_starting) {
			if (midi_in != midi_out) {  /* (its clock from when the setup has gone out) */
				midi_kick();
				return;
			}
			midi_starting = 0;
			midi_t0 = *HZ_200;
		}
		uint32_t due = (*HZ_200 - midi_t0) * 3 / 10;
		/* (a tick's bytes each whole into the queue: room looked at between ticks) */
		while (midi_at != NULL && (midi_mid || (midi_ticks < due && midi_free() > MIDI_ROOM + 300))) {
			if (midi_wait > 0) {
				midi_wait--;
				midi_ticks++;
				continue;
			}
			uint8_t b = *midi_at++;
			midi_mid = 0;
			if (b == 0xff)
				midi_ticks++;
			else if (b == 0xfe) {
				midi_wait = *midi_at++ - 1;
				midi_ticks++;
			} else if (b == 0xfd)
				midi_at = midi_loop;    /* (round again, or the end) */
			else {
				midi_byte(b);
				midi_mid = 1;
			}
		}
	}
	midi_kick();
}

/* asked for by the program (music_song, eb_music_restart): the blank does it */
static void midi_request(int track, int from_loop)
{
	midi_req_track = track;
	midi_req_loop = from_loop;
	midi_req_seq++;
}

/* U7TOS.INF (the current folder): "music mt32", "music gm" or "music adlib" (the recorded songs,
 * the default). */
/* The controls (U7TOS.INF "controls"): a Falcon's by whichever was used last, a Jaguar pad in its
 * enhanced port A (the Jaguar's) or the mouse (the original's); or the one named alone. */
enum { CONTROLS_AUTO, CONTROLS_MOUSE, CONTROLS_PAD };
static int controls;

/* The next word of f, as fscanf's "%s" (not fscanf: MiNTLib's 68020-60 build saves an FPU
 * register on entering it, a Line-F trap, and bombs, on a Falcon without one): 1, or 0 at the end */
static int read_word(FILE *f, char *word, int size)
{
	int c, n = 0;
	while ((c = fgetc(f)) != EOF && (c == ' ' || c == '\t' || c == '\r' || c == '\n'))
		;
	while (c != EOF && c != ' ' && c != '\t' && c != '\r' && c != '\n') {
		if (n < size - 1)
			word[n++] = (char) c;
		c = fgetc(f);
	}
	word[n] = 0;
	if (c == '\n')
		ungetc(c, f);   /* (a comment's skip stops at the line's end) */
	return n > 0;
}

/* 1 when U7TOS.INF has the word key followed by value */
static int inf_says(const char *key, const char *value)
{
	FILE *f = fopen("U7TOS.INF", "r");
	char word[32], what[32];
	int found = 0;
	if (f == NULL)
		return 0;
	while (!found && read_word(f, word, sizeof word))
		if (strcmp(word, key) == 0 && read_word(f, what, sizeof what))
			found = strcmp(what, value) == 0;
	fclose(f);
	return found;
}

/* 1 with U7TOS.INF's "screen <hex address> <width> <height> <bytes a line>" */
static int inf_screen(unsigned long *a, int *w, int *h, int *pitch)
{
	FILE *f = fopen("U7TOS.INF", "r");
	char word[32], v[4][16];
	int found = 0;
	if (f == NULL)
		return 0;
	while (!found && read_word(f, word, sizeof word))
		if (strcmp(word, "screen") == 0 && read_word(f, v[0], 16) && read_word(f, v[1], 16)
			&& read_word(f, v[2], 16) && read_word(f, v[3], 16)) {
			*a = strtoul(v[0], NULL, 16);
			*w = atoi(v[1]);
			*h = atoi(v[2]);
			*pitch = atoi(v[3]);
			found = 1;
		}
	fclose(f);
	return found;
}

static void midi_choose(void)
{
	FILE *f = fopen("U7TOS.INF", "r");
	char word[32], what[32];
	if (f != NULL) {
		while (read_word(f, word, sizeof word))
			if (word[0] == '#') {
				int c;          /* (a comment: to the line's end) */
				while ((c = fgetc(f)) != EOF && c != '\n')
					;
			} else if (strcmp(word, "music") == 0 && read_word(f, what, sizeof what))
				music_by = strcmp(what, "mt32") == 0 ? MUSIC_MT32 : strcmp(what, "gm") == 0 ? MUSIC_GM : MUSIC_ADLIB;
			else if (strcmp(word, "controls") == 0 && read_word(f, what, sizeof what))
				controls = strcmp(what, "pad") == 0 ? CONTROLS_PAD : strcmp(what, "mouse") == 0 ? CONTROLS_MOUSE
					: CONTROLS_AUTO;
			else if (strcmp(word, "scanlines") == 0 && read_word(f, what, sizeof what))
				scanlines = strcmp(what, "on") == 0;
			else if (strcmp(word, "keep") == 0 && read_word(f, what, sizeof what))
				view_keeping = strcmp(what, "off") != 0;
		fclose(f);
	}
	if (machine != MACHINE_FALCON)
		controls = CONTROLS_MOUSE;      /* (the TT: no port for a pad) */
	e_play_desktop = controls != CONTROLS_PAD;
}

static void midi_init(void)
{
	char name[200];
	FILE *f;
	long n;

	if (music_by == MUSIC_ADLIB)
		return;
	snprintf(name, sizeof name, "%sENGINE/MIDI.FLX", data_root);
	if ((f = fopen(name, "rb")) == NULL || fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) < 0x80
		|| fseek(f, 0, SEEK_SET) != 0 || (midi_flx = malloc((size_t) n)) == NULL
		|| fread(midi_flx, 1, (size_t) n, f) != (size_t) n) {
		eb_log("no ENGINE/MIDI.FLX: the recorded songs instead\n");
		if (f != NULL)
			fclose(f);
		free(midi_flx);
		midi_flx = NULL;
		music_by = MUSIC_ADLIB;
		return;
	}
	fclose(f);
	_KBDVECS *v = (_KBDVECS *) Kbdvbase();
	midi_old_vector = v->midisys;
	v->midisys = tos_midi_vector;   /* (one long write: the old or the new) */
	if (music_by == MUSIC_GM)
		gm_reset(midi_put);
	midi_all_off();
	midi_on = 1;
#ifndef ENGINE_NO_FRONT
	{       /* The intro's timbres sent before it begins, as the original sends them: an MT-32
	         * takes some 6 s over them, which its first song would otherwise begin late by. */
		uint32_t size, until = *HZ_200 + 20 * 200;
		const uint8_t *s = midi_entry(127, &size);
		if (s != NULL) {
			midi_setup_at = s + 8;
			midi_setup_end = s + size;
			midi_bank = 1;
		}
		while ((midi_setup_at != NULL || midi_in != midi_out) && (int32_t) (until - *HZ_200) > 0)
			midi_vbl();
	}
#endif
	midi_kick();
	eb_log(music_by == MUSIC_GM ? "music by MIDI: General MIDI\n" : "music by MIDI: MT-32\n");
}

/* what is queued sent (a second at most, and as long as the bytes take), the vector put back */
static void midi_shutdown(void)
{
	if (!midi_on)
		return;
	midi_on = 0;
	midi_setup_at = NULL;
	midi_song = NULL;
	midi_all_off();
	midi_hold_until = 0;
	midi_kick();
	uint32_t until = *HZ_200 + 200 + ((midi_in - midi_out) & (MIDI_QUEUE - 1)) / 15;
	while (midi_out != midi_in && (int32_t) (until - *HZ_200) > 0)
		midi_kick();
	*MIDI_ACIA_STATUS = ACIA_TRANSMIT_IDLE;
	midi_sending = 0;
	((_KBDVECS *) Kbdvbase())->midisys = midi_old_vector;
	char text[96];
	snprintf(text, sizeof text, "MIDI: vector called %lu times, %lu bytes sent, %u queued\n", (unsigned long) midi_calls,
		(unsigned long) midi_sent, (unsigned) ((midi_in - midi_out) & (MIDI_QUEUE - 1)));
	eb_log(text);
}

#ifdef ENGINE_TOS_OPL_BENCH             /* (-DENGINE_TOS_OPL_BENCH=song: the synth timed on it, logged) */
static void opl_bench(void)
{
	static int16_t block[E_OPL_BLOCK];
	char text[120];

	e_music_song(ENGINE_TOS_OPL_BENCH);
	for (int second = 0; second < 8; second++) {
		uint32_t t = 0, n = E_OPL_RATE / E_OPL_BLOCK;
		for (uint32_t k = 0; k < n; k++) {
			e_music_service();
			uint32_t t0 = eb_clock();
			e_opl_block(&music_stream, block);
			t += eb_clock() - t0;
		}
		snprintf(text, sizeof text, "opl: second %d of song %d took %lu ms of synth\n", second,
			ENGINE_TOS_OPL_BENCH, (unsigned long) t * 1000 / (200 * TIMER_C_COUNT));
		eb_log(text);
	}
}
#endif

/* ---- the keyboard and the mouse: the pad ---- */

static volatile uint32_t key_bits;      /* the pad's bits the keys held make */
static volatile uint32_t key_digits;    /* the keypad's the keys held make */
static volatile uint32_t key_struck, digits_struck;      /* pressed since the last blank */
static volatile uint8_t mouse_buttons;
static volatile int16_t mouse_dx, mouse_dy;
static volatile uint8_t alt_held, quit_asked;

/* What an Atari scan code is to the pad: its bits (0: none). */
static uint32_t key_pad(uint8_t scan)
{
#ifdef ENGINE_DESKTOP
	/* (the mouse and keyboard's: the cursor keys and keypad walk; the rest typed, eb_key_take) */
	if (e_play_desktop && scan != 0x48 && scan != 0x68 && scan != 0x50 && scan != 0x6e && scan != 0x4b
		&& scan != 0x6a && scan != 0x4d && scan != 0x6c)
		return 0;
#endif
	switch (scan) {
	case 0x48: case 0x68: return PAD_UP;        /* cursor up, keypad 8 */
	case 0x50: case 0x6e: return PAD_DOWN;      /* down, keypad 2 */
	case 0x4b: case 0x6a: return PAD_LEFT;      /* left, keypad 4 */
	case 0x4d: case 0x6c: return PAD_RIGHT;     /* right, keypad 6 */
	case 0x39: case 0x1c: case 0x72: return PAD_A;  /* Space, Return, keypad Enter */
	case 0x01: case 0x61: return PAD_B;         /* Esc, Undo */
	case 0x0f: return PAD_C;                    /* Tab */
	case 0x62: case 0x18: return PAD_OPTION;    /* Help, O */
	case 0x19: return PAD_PAUSE;                /* P */
	}
	return 0;
}

static uint32_t key_digit(uint8_t scan)
{
	if (scan >= 0x02 && scan <= 0x0a)           /* 1-9 */
		return 1u << (scan - 0x01);
	if (scan == 0x0b)                           /* 0 */
		return 1u;
	return 0;
}

#ifdef ENGINE_DESKTOP
/* The keys typed (a character each, eb_key_take), read through TOS's own key tables (Keytbl:
 * the language's layout), Shift's when it is held. */
static const uint8_t *key_plain, *key_shifted;
static volatile uint8_t shift_held, typed_ring[32], typed_in, typed_out;

static void key_typed(uint8_t scan)
{
	int c = 0;

	switch (scan) {
	case 0x01: case 0x61: c = 27; break;        /* Esc, Undo */
	case 0x1c: case 0x72: c = 13; break;        /* Return, keypad Enter */
	case 0x0e: case 0x53: c = 8; break;         /* Backspace, Delete */
	default:
		if (key_plain != NULL && scan < 0x80)
			c = (shift_held ? key_shifted : key_plain)[scan];
		if (c < ' ' || c > '~')
			c = 0;
	}
	if (c != 0 && (uint8_t) (typed_in - typed_out) < sizeof typed_ring) {
		typed_ring[typed_in % sizeof typed_ring] = (uint8_t) c;
		typed_in++;
	}
}

int eb_key_take(void)
{
	if (typed_out == typed_in)
		return 0;
	int c = typed_ring[typed_out % sizeof typed_ring];
	typed_out++;
	return c;
}
#endif

/* From the IKBD interrupt: a key's make or break code. */
void tos_key(uint8_t code)
{
	uint8_t scan = code & 0x7f;
	int up = (code & 0x80) != 0;
	uint32_t b = key_pad(scan), d = key_digit(scan);
#ifdef ENGINE_DESKTOP
	if (scan == 0x2a || scan == 0x36)
		shift_held = (uint8_t) (up ? shift_held & ~(scan == 0x2a ? 1 : 2) : shift_held | (scan == 0x2a ? 1 : 2));
	else if (e_play_desktop && !up && !b && !(scan == 0x2d && alt_held) && scan != 0x38)
		key_typed(scan);
#endif

	if (scan == 0x38)
		alt_held = (uint8_t) !up;
	if (scan == 0x2d && !up && alt_held)        /* Alt-X */
		quit_asked = 1;
	if (b)
		key_bits = up ? key_bits & ~b : key_bits | b;
	if (d)
		key_digits = up ? key_digits & ~d : key_digits | d;
	if (!up) {
		key_struck |= b;        /* (a tap let go before the blank: still a press) */
		digits_struck |= d;
	}
}

/* From the IKBD interrupt: a relative mouse packet (header $F8-$FB, dx, dy). */
void tos_mouse(const uint8_t *packet)
{
	mouse_buttons = packet[0] & 3;
	mouse_dx = (int16_t) (mouse_dx + (int8_t) packet[1]);
	mouse_dy = (int16_t) (mouse_dy + (int8_t) packet[2]);
}

/* kbdvec gets the code in d0; mousevec the packet in a0. Both keep every register. */
__asm__(
	"	.text\n"
	"	.globl	_tos_key_vector\n"
	"_tos_key_vector:\n"
	"	movem.l	%d0-%d1/%a0-%a1,-(%sp)\n"
	"	and.l	#0xff,%d0\n"
	"	move.l	%d0,-(%sp)\n"
	"	jsr	_tos_key\n"
	"	addq.l	#4,%sp\n"
	"	movem.l	(%sp)+,%d0-%d1/%a0-%a1\n"
	"	rts\n"
	"	.globl	_tos_mouse_vector\n"
	"_tos_mouse_vector:\n"
	"	movem.l	%d0-%d1/%a0-%a1,-(%sp)\n"
	"	move.l	%a0,-(%sp)\n"
	"	jsr	_tos_mouse\n"
	"	addq.l	#4,%sp\n"
	"	movem.l	(%sp)+,%d0-%d1/%a0-%a1\n"
	"	rts\n");
void tos_key_vector(void);
void tos_mouse_vector(void);

#ifdef ENGINE_DESKTOP
/* A Jaguar pad in the Falcon's enhanced joystick port A (U7TOS.INF "controls pad"): its matrix
 * as the Jaguar's own port's (a row selected low in $FF9202's bits 0-3; its four keys low in
 * $FF9202's bits 8-11, its button low in $FF9200's bit 1, Pause bit 0 of the first row): the
 * pad's bits, and the keypad's (*keys). */
static uint32_t falcon_pad(uint32_t *keys)
{
	static const uint16_t rows[4] = { 0xFFFE, 0xFFFD, 0xFFFB, 0xFFF7 };
	static const uint32_t keypad[3][4] = {
		{ KEY_STAR, 1u << 7, 1u << 4, 1u << 1 },
		{ 1u << 0, 1u << 8, 1u << 5, 1u << 2 },
		{ KEY_HASH, 1u << 9, 1u << 6, 1u << 3 },
	};
	volatile uint16_t *sel = (volatile uint16_t *) 0xFF9202, *fire = (volatile uint16_t *) 0xFF9200;
	uint16_t d[4], b[4];
	uint32_t h, k = 0;

	for (int r = 0; r < 4; r++) {
		*sel = rows[r];
		d[r] = *sel;
		b[r] = *fire;
	}
	*sel = 0xFFFF;
	h = ((uint32_t) (~d[0] >> 8) & 0xF) << 20;
	h |= (b[0] & 2 ? 0 : PAD_A) | (b[0] & 1 ? 0 : PAD_PAUSE) | (b[1] & 2 ? 0 : PAD_B)
		| (b[2] & 2 ? 0 : PAD_C) | (b[3] & 2 ? 0 : PAD_OPTION);
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 4; c++)
			if (!(d[r + 1] & 1u << (8 + c)))
				k |= keypad[r][c];
	*keys = k;
	return h;
}
#endif

/* Each vertical blank (TOS's queue, which keeps every register): the pad gathered, the hand
 * moved, as the Jaguar's interrupt does. */
static void pad_vbl(void)
{
	if (sound_on)
		mix();
	midi_vbl();
	uint32_t h = key_bits | (mouse_buttons & 2 ? MOUSE_LEFT : 0) | (mouse_buttons & 1 ? MOUSE_RIGHT : 0);
	uint32_t k = key_digits;
	int16_t dx = mouse_dx, dy = mouse_dy;
#ifdef ENGINE_DESKTOP
	/* the pad and the mouse each read; the one used last plays (a press of the pad's, or the
	 * mouse moved or clicked), as the Jaguar's hand comes out when its mouse moves */
	if (controls != CONTROLS_MOUSE) {
		uint32_t pk, ph = falcon_pad(&pk);
		if (controls == CONTROLS_AUTO) {
			if (ph || pk)
				e_play_desktop = 0;
			else if (dx != 0 || dy != 0 || mouse_buttons)
				e_play_desktop = 1;
		}
		if (!e_play_desktop) {
			h |= ph;
			k |= pk;
		}
	}
#endif

	mouse_dx = (int16_t) (mouse_dx - dx);
	mouse_dy = (int16_t) (mouse_dy - dy);
	e_play_hand_pad(h);
	if (dx != 0 || dy != 0)
		e_play_mouse(dx, dy);
#ifdef ENGINE_TOS_AUTO_A                /* (a timing run's: A pressed every 16 blanks through a talk;
                                         * out of one, a square walked, ENGINE_TOS_AUTO_A blanks a side) */
	static uint32_t auto_t;
	if (e_talk_active()) {
		if ((++auto_t & 15) == 0)
			vbl_pressed |= PAD_A;
	} else {
		static const uint32_t way[4] = { PAD_RIGHT, PAD_DOWN, PAD_LEFT, PAD_UP };
		h |= way[auto_t++ / ENGINE_TOS_AUTO_A % 4];
	}
#endif
	/* (the keys struck since: taken off at once, the keyboard's interrupt above this one's) */
	uint32_t struck, dstruck;
	uint16_t sr;
	__asm__ volatile ("move.w %%sr,%0\n\tor.w #0x0700,%%sr" : "=d" (sr) :: "cc", "memory");
	struck = key_struck;
	dstruck = digits_struck;
	key_struck = digits_struck = 0;
	__asm__ volatile ("move.w %0,%%sr" :: "d" (sr) : "cc", "memory");
	vbl_pressed |= (h & ~vbl_held) | struck;
	vbl_ways |= ((h & ~vbl_held) | struck) & PAD_WAYS;
	vbl_held = h;
	vbl_typed |= (k & ~vbl_keys) | dstruck;
	vbl_keys = k;
}

static uint32_t pad_take(volatile uint32_t *gathered)
{
	uint32_t got = *gathered;
	__asm__ volatile ("and.l %1,%0" : "+m" (*gathered) : "d" (~got));
	return got;
}

uint32_t eb_pad_held(void)
{
	hades_poll();
	return vbl_held;
}

uint32_t eb_pad_take(int which)
{
	hades_poll();
	return pad_take(which == E_PAD_TYPED ? &vbl_typed : which == E_PAD_WAYS ? &vbl_ways : &vbl_pressed);
}

static _KBDVECS *vectors;
static void (*old_mousevec)(void *);
static void (*old_kbdvec)(void);
static int vbl_slot = -1;
static int input_on;

static void input_init(void)
{
#ifdef ENGINE_DESKTOP
	_KEYTAB *tables = Keytbl((void *) -1, (void *) -1, (void *) -1);
	key_plain = (const uint8_t *) tables->unshift;
	key_shifted = (const uint8_t *) tables->shift;
#endif
	vectors = Kbdvbase();
	old_mousevec = vectors->mousevec;
	old_kbdvec = ((void (**)(void)) vectors)[-1];
	((void (**)(void)) vectors)[-1] = tos_key_vector;
	vectors->mousevec = (void (*)(void *)) tos_mouse_vector;
	/* a free slot in the VBL queue */
	void (**queue)(void) = *(void (***)(void)) 0x456;
	int16_t n = *(volatile int16_t *) 0x454;
	for (int i = 1; i < n; i++)
		if (queue[i] == NULL) {
			queue[i] = pad_vbl;
			vbl_slot = i;
			break;
		}
	input_on = 1;
}

static void input_shutdown(void)
{
	if (!input_on)
		return;
	input_on = 0;
	if (vbl_slot >= 0)
		(*(void (***)(void)) 0x456)[vbl_slot] = NULL;
	((void (**)(void)) vectors)[-1] = old_kbdvec;
	vectors->mousevec = old_mousevec;
	while (Bconstat(2))
		Bconin(2);
}

/* ---- leaving ---- */

static void leave(void)
{
	input_shutdown();
	midi_shutdown();
	sound_shutdown();
	video_shutdown();
	if (log_file != NULL)
		fclose(log_file);
}

/* RestartGame: everything begun again from the start (the intro, the menu). The game is a child
 * of this same program (main, the launcher); ended with RESTART, all its memory back to TOS, the
 * launcher starts it again. */
#define RESTART 77

void eb_restart(void)
{
	eb_log("begun again\n");
	leave();
	exit(RESTART);
}

#ifndef ENGINE_TOS_FRAMES               /* (-DENGINE_TOS_FRAMES=n: a timing run's end, after n frames) */
#define ENGINE_TOS_FRAMES 0
#endif
/* Alt-X (or a timing run's end): to the desktop. In the game each frame; in the menu and the intro
 * from their idle calls. */
static void quit_check(uint32_t frame)
{
	if (!quit_asked)
		return;
	char text[64];
	snprintf(text, sizeof text, "left at frame %lu, blank %lu\n", (unsigned long) frame,
		(unsigned long) eb_blanks());
	eb_log(text);
	leave();
	exit(0);
}

void eb_frame_done(uint32_t frame)
{
	hades_poll();
#ifdef ENGINE_TOS_TRACE
	if (frame < 3)
		TRACE("frame done");
#endif
	eb_sound_service();
#ifdef ENGINE_TOS_SHOT
	if (frame % ENGINE_TOS_SHOT == 0)
		shot(frame);
#endif
#if ENGINE_TOS_FRAMES
	if (frame >= ENGINE_TOS_FRAMES)
		quit_asked = 1;
#endif
#ifdef ENGINE_TOS_SAVE_AT                /* (a test: saved in slot 1 at that frame, the place logged) */
	if (frame == ENGINE_TOS_SAVE_AT) {
		int16_t x, y;
		uint8_t z;
		char text[80];
		int ok = e_save_game(1);
		e_world_avatar_where(&x, &y, &z);
		snprintf(text, sizeof text, "saved %d at frame %lu: avatar %d,%d,%d\n", ok, (unsigned long) frame, x, y, z);
		eb_log(text);
	}
#endif
#ifdef ENGINE_TOS_SAY_AT                 /* (a test: the avatar's place logged at that frame) */
	if (frame == ENGINE_TOS_SAY_AT) {
		int16_t x, y;
		uint8_t z;
		char text[80];
		e_world_avatar_where(&x, &y, &z);
		snprintf(text, sizeof text, "frame %lu: avatar %d,%d,%d, last slot %d\n", (unsigned long) frame, x, y, z,
			e_save_last());
		eb_log(text);
	}
#endif
#ifdef ENGINE_TOS_RESTART_AT             /* (a test: begun again at that frame, once) */
	if (frame == ENGINE_TOS_RESTART_AT && !restarted)
		eb_restart();
#endif
	quit_check(frame);
}

/* ---- the start ---- */

/* MiNTLib's start-up check that stops a program built for its 68020-60 libraries on a machine
 * without a 68881/68882, replaced: built -msoft-float, the engine has no floating point. */
void _checkcpu(void)
{
}

/* The launcher: this program run as the user ran it starts itself again as the game ("-c", or
 * "-r" when begun again), and again each time the game ends with RESTART. Its own name: argv[0]
 * when the shell gave one, else U7TOS.PRG in the current folder. */
static int game(int argc, char **argv);

static int launcher(int argc, char **argv)
{
#ifndef ENGINE_TOS_NAME                 /* (this program's name when the desktop gives none) */
#if ENGINE_TOS_FRAMES
#define ENGINE_TOS_NAME "U7WALK.PRG"
#else
#define ENGINE_TOS_NAME "U7TOS.PRG"
#endif
#endif
	const char *self = argc > 0 && argv[0] != NULL && argv[0][0] != 0 ? argv[0] : ENGINE_TOS_NAME;
	char cmd[128];
	int again = 0;

	if (Fsfirst(self, 0x27) != 0)
		self = ENGINE_TOS_NAME;
	/* room for a second copy of this program and the game's least (a 4 MB Falcon has not): else
	 * the game in this copy, begun again by starting the program again */
	long most = (long) Mxalloc(-1, 3), copy = _base->p_tlen + _base->p_dlen + _base->p_blen + 64 * 1024;
	if (most < copy + (long) (STORE_LEAST + STORE_SPARE) + 256 * 1024) {
		char c[] = "-c", *av[3] = { argv[0], c, argc > 1 ? argv[1] : NULL };
		return game(argc > 1 ? 3 : 2, av);
	}
	for (;;) {
		int n = snprintf(cmd + 1, sizeof cmd - 1, "%s%s%s", again ? "-r" : "-c", argc > 1 ? " " : "",
			argc > 1 ? argv[1] : "");
		cmd[0] = (char) (n > 124 ? 124 : n);
		long r = Pexec(0, self, cmd, NULL);
		if (r == RESTART) {
			again = 1;
			continue;
		}
		if (r < 0 && !again) {
			/* no room for a second copy (a 4 MB Falcon): the game in this one, begun again by
			 * starting the program again */
			char c[] = "-c", *av[3] = { argv[0], c, argc > 1 ? argv[1] : NULL };
			return game(argc > 1 ? 3 : 2, av);
		}
		if (r < 0) {
			Cconws("Could not start ");
			Cconws(self);
			Cconws(" again.\r\n");
			return 1;
		}
		return (int) r;
	}
}

/* A message the player must see before the desktop comes back. */
static void tell(const char *s)
{
	Cconws(s);
	Cconws("Press a key.\r\n");
	Cnecin();
}

int main(int argc, char **argv)
{
	if (argc < 2 || (strcmp(argv[1], "-c") != 0 && strcmp(argv[1], "-r") != 0))
		return launcher(argc, argv);
	return game(argc, argv);
}

static int game(int argc, char **argv)
{
	long mch = 0;
	char text[160];

	restarted = argv[1][1] == 'r';
	argc--;
	argv++;
	if (argc > 1)
		data_root = argv[1];

	if (Getcookie(C__MCH, &mch) == C_FOUND)
		machine = (mch >> 16) == 2 ? MACHINE_TT : (mch >> 16) == 3 ? MACHINE_FALCON : MACHINE_OTHER;
	{
		long hade;
		if (Getcookie(0x68616465L, &hade) == C_FOUND || inf_says("video", "et4000"))
			machine = MACHINE_HADES;
	}
	if (machine == MACHINE_OTHER) {
		Cconws("Ultima VII needs a TT030 or a Falcon030.\r\n");
		return 1;
	}
	for (int i = 0; i < FRAMES; i++) {
		surfaces[i].pixels = frames[i];
		surfaces[i].pitch = surfaces[i].w = W;
		surfaces[i].h = H;
		surfaces[i].rows = row_table;
	}
	e_surface_rows(&surfaces[0]);
	/* the engine's store: 3 MB, or what there is short of that, kept STORE_SPARE for the rest (the
	 * screens, the sound's buffers, the files'); the Jaguar's is 1.4 MB, the shapes' pool smaller with it */
	uint32_t store_size = STORE;
	long most = (long) Mxalloc(-1, 3);
	if (most > 0 && (uint32_t) most < STORE + STORE_SPARE)
		store_size = (uint32_t) most > STORE_LEAST + STORE_SPARE ? ((uint32_t) most - STORE_SPARE) & ~7u : 0;
	uint8_t *store = store_size != 0 ? (uint8_t *) Mxalloc(store_size, 3) : NULL;
	if (store == NULL || (long) store < 0) {
		tell("Not enough memory: Ultima VII needs about 4 MB free.\r\n");
		return 1;
	}
	int r = e_init(data_root, store, store_size);
	if (r != 0) {
		snprintf(text, sizeof text, "The game's data wasn't found (%d).\r\n", r);
		tell(text);
		return 1;
	}
	snprintf(text, sizeof text, "machine %s, shape pool %luK, free after: ST %ldK, TT %ldK%s\n",
		machine == MACHINE_TT ? "TT" : machine == MACHINE_FALCON ? "Falcon" : "Hades", (unsigned long) e_pool_size() / 1024,
		(long) Mxalloc(-1, 0) / 1024, (long) Mxalloc(-1, 1) / 1024, restarted ? " (begun again)" : "");
	eb_log(text);

	Super(0L);
	start_200 = *HZ_200;
#ifdef ENGINE_TOS_OPL_BENCH
	opl_bench();
	return 0;
#endif
	TRACE("midi choose");
	midi_choose();          /* (U7TOS.INF, before the screen: its scanlines) */
	e_note_drawn(view_keeping);
	TRACE("video");
	video_init();
	TRACE("palette");
	palette_set(0, 256, e_palette());
	TRACE("sound");
	sound_init();
	TRACE("midi");
	midi_init();
	map_cache_init();       /* (last: what the screens and the sound left) */
	snprintf(text, sizeof text, "map pages %luK, free: ST %ldK, TT %ldK\n", (unsigned long) map_slots_n * MAP_PAGE / 1024,
		(long) Mxalloc(-1, 0) / 1024, (long) Mxalloc(-1, 1) / 1024);
	eb_log(text);
	TRACE("input");
	input_init();
	TRACE("front");
#ifndef ENGINE_NO_FRONT
	e_play_front();
	palette_set(0, 256, e_palette());
#endif
	if (!e_play_init()) {
		leave();
		Cconws("No NPC.DAT: no avatar.\r\n");
		return 1;
	}
	e_play_run();
}
