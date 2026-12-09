/* The engine test on the Jaguar (engine/README.md): the world view from the U7 data on the
 * GameDrive's SD card (U7/STATIC, U7/GAMEDAT), drawn double-buffered in an 8-bit bitmap object:
 * terrain and shapes by the GPU (tiles_gpu.s, shapes_gpu.s), while the 68000 goes on.
 *
 * The pad scrolls the view a cell at a time; untouched, it walks a fixed tour so emulator runs
 * measure the same thing. Every 64 frames the frame rate goes to GD_DebugString.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "engine.h"
#include "gd.h"

/* The GameDrive's debug text: only when asked for (-DENGINE_GD_DEBUG; the emulator's runs). On
 * the console, with nothing on the USB side reading it, the second line never returns. */
#ifdef ENGINE_GD_DEBUG
#define DEBUG_TEXT(t) GD_DebugString(t)
#else
#define DEBUG_TEXT(t) ((void) (t))
#endif

extern const uint8_t gpu_tiles[], gpu_tiles_end[], gpu_shapes[], gpu_shapes_end[];
extern const uint8_t gpu_convert[], gpu_convert_end[], gpu_movers[], gpu_movers_end[];
extern const uint8_t gpu_scale[], gpu_scale_end[], gpu_blend[], gpu_blend_end[];
extern const uint8_t dsp_sound[], dsp_sound_end[];
#define G_FLAGS (*(volatile uint32_t *) 0xF02100)
#define G_PC (*(volatile uint32_t *) 0xF02110)
#define G_CTRL (*(volatile uint32_t *) 0xF02114)
#define TILE_PARAMS ((volatile uint32_t *) 0xF03E00)
#define TILE_CODE ((volatile uint32_t *) 0xF03400)
#define SHAPE_PARAMS ((volatile uint32_t *) 0xF03F80)
#define SHAPE_CODE ((volatile uint32_t *) 0xF03000)
#define CONVERT_PARAMS ((volatile uint32_t *) 0xF03F00)
#define CONVERT_CODE ((volatile uint32_t *) 0xF03500)
#define MOVER_PARAMS ((volatile uint32_t *) 0xF03F40)
#define MOVER_CODE ((volatile uint32_t *) 0xF03860)
#define SCALE_PARAMS ((volatile uint32_t *) 0xF03FC0)
#define SCALE_CODE ((volatile uint32_t *) 0xF03CA0)
#define BLEND_PARAMS ((volatile uint32_t *) 0xF03EC0)
#define BLEND_CODE ((volatile uint32_t *) 0xF03200)
#define GPUGO 1

static void gpu_finish(void);

#define REG16(a) (*(volatile uint16_t *) (a))
#define REG32(a) (*(volatile uint32_t *) (a))
#define OLP 0xF00020
#define VMODE 0xF00028
#define BORD1 0xF0002A
#define HDB1 0xF00038
#define HDB2 0xF0003A
#define HDE 0xF0003C
#define VDB 0xF00046
#define VDE 0xF00048
#define VI 0xF0004E
#define VC 0xF00006
#define BG 0xF00058
#define INT1 0xF000E0
#define CLUT 0xF00400
#define CONFIG 0xF14002
#define LEVEL0 0x100
#define JOY_READ (*(volatile uint32_t *) 0xF14000)
#define JOY_WRITE (*(volatile uint16_t *) 0xF14000)

#define W E_VIEW_W
#define H E_VIEW_H
#define PHRASES (W / 8)

extern void jag_vbl(void);
extern uint32_t *volatile jag_vbl_list;
extern uint32_t *volatile jag_vbl_live;
extern volatile uint32_t jag_ticks;
/* startup.S's profiler: the pc and 32 longs of stack at each tick of Tom's timer (set going in
 * jag_main), written to U7/PCPROF.BIN when the buffer is full (tools/jag-profile.py) */
extern uint8_t *volatile jag_prof_next;
extern uint8_t *volatile jag_prof_end;
extern volatile uint32_t jag_prof_mask;
extern volatile uint32_t jag_prof_pit;
extern volatile uint16_t jag_int_enable;
#if defined JAG_PROF_FRAMES && !defined ENGINE_PROFILE
#define ENGINE_PROFILE
#endif
#ifdef ENGINE_PROFILE           /* (-DENGINE_PROFILE: its 116K are wanted for the store else) */
#ifdef JAG_PROF_FRAMES
#define PROFILE_RECORD 260      /* and 32 return addresses up the frame pointers' chain */
#ifndef PROFILE_SAMPLES
#define PROFILE_SAMPLES 450
#endif
#else
#define PROFILE_RECORD 132
#ifndef PROFILE_SAMPLES
#define PROFILE_SAMPLES 900     /* (fewer: -DPROFILE_SAMPLES=n, as the store has grown) */
#endif
#endif
static uint8_t profile[PROFILE_SAMPLES * PROFILE_RECORD] __attribute__((aligned(4)));
static int profile_saved, profile_on;
static uint32_t profile_from;
#endif

/* The tour scrolls a cell every SCROLL_FRAMES frames (1: 60 cells a second, far past walking) */
#ifndef SCROLL_FRAMES
#define SCROLL_FRAMES 1
#endif

static uint32_t gd_bios[1024] __attribute__((aligned(8)));   /* (long aligned, its README says) */
/* The object list: two branches (above and below the picture: stop), up to OBJECTS bitmaps, a
 * stop. The bitmaps are put back at each blank from one of obj_lists (startup.S,
 * jag_vbl_list). */
#define OBJECTS 5
#define STOP_AT (4 + OBJECTS * 4)
static uint32_t object_list[STOP_AT + 2] __attribute__((aligned(16)));
static uint32_t obj_lists[2][1 + OBJECTS * 4];
static uint8_t list_next;
static uint16_t obj_x, obj_y;   /* the picture's top left: x in pixels, y in half-lines */
/* the ring's window to show under the frame (eb_view), or none (ring NULL: it was copied) */
static const struct ESurface *view_ring;
static int16_t view_sx, view_sy;
/* Three frames: one shown, one waiting for the next blank, one being drawn; so the 68000 goes on
 * drawing instead of waiting for a blank (ENGINE_DOUBLE_BUFFER: two, waiting). */
#ifdef ENGINE_DOUBLE_BUFFER
#define FRAMES 2
#else
#define FRAMES 3
#endif
static uint8_t frames[FRAMES][W * H] __attribute__((aligned(16)));
#if defined ENGINE_PROFILE && !defined STORE_LESS   /* (the profile's samples out of the store: so much less spare room) */
#define STORE_LESS (((PROFILE_SAMPLES * PROFILE_RECORD) + 1023) & ~1023)
#elif !defined STORE_LESS
#define STORE_LESS 0
#endif
static uint8_t store[1460 * 1024 - STORE_LESS] __attribute__((aligned(8)));     /* (the statics end below the stack, $1F0000;
                                                                 * 16K of it the sounds' rings now; 24K more of
                                                                 * it since regions merge in the scratch) */
static uint8_t row_table[H * 4];
static struct ESurface surfaces[FRAMES] = {
	{ frames[0], W, W, H, row_table }, { frames[1], W, W, H, row_table },
#if FRAMES == 3
	{ frames[2], W, W, H, row_table },
#endif
};

void eb_log(const char *text)
{
	DEBUG_TEXT(text);
}

/* startup.S's exception handler */
void jag_crash(int32_t long_frame, const uint16_t *frame)
{
	char text[64];
	const uint16_t *f = frame + 1 + (long_frame ? 4 : 0);

	snprintf(text, sizeof text, "crash: vector %u at %04x%04x\n", frame[0], f[1], f[2]);
#ifdef ENGINE_STAGES
	/* the screen: orange a bus error, purple an address error, grey another */
	for (int i = 0; i < 256; i++)
		((volatile uint16_t *) 0xF00400)[i] = frame[0] == 2 ? 0xF810 : frame[0] == 3 ? 0x7FC0 : 0x8410;
#endif
	DEBUG_TEXT(text);
	for (;;)
		;
}


#ifdef ENGINE_FAULTS
/* (-DENGINE_FAULTS) A fault's frame logged: the 68000's bus and address errors push the access
 * address and the PC; the others the status and the PC. And the GPU not done in two seconds
 * logged, with its PC. */
void fault_report(const uint16_t *sp);
__asm__(".globl fault_handler\nfault_handler:\n\tmove.l %sp,-(%sp)\n\tjsr fault_report\n1:\tbra 1b\n");
void fault_handler(void);
void fault_report(const uint16_t *sp)
{
	char text[96];
	snprintf(text, sizeof text, "FAULT words %04x %04x %04x %04x %04x %04x %04x %04x\n", sp[0], sp[1], sp[2],
		sp[3], sp[4], sp[5], sp[6], sp[7]);
	DEBUG_TEXT(text);
	for (;;)
		;
}
static void faults_catch(void)
{
	for (int v = 2; v <= 11; v++)
		((void (**)(void)) 0)[v] = fault_handler;
}
#endif
/* ---- files: the GameDrive's, a handful open ---- */

/* The engine's files (up to FILES) on at most GD_LIVE of the GameDrive's: the console's own
 * hangs with a sixth open (the emulator's takes eight). One not open there is opened again
 * where it was when next read, the least lately used giving way; one being written stays. */
#define FILES 8
#define GD_LIVE 5
static struct {
	char name[48];
	uint16_t gd;
	uint8_t open, live, writing, rom;
	uint8_t part;                   /* (a card file with a part in memory: its region + 1) */
	uint8_t cells;                  /* (U7CHUNKS: its blocks kept in memory as they are read, cells_kept) */
	int32_t size, pos;
	int32_t card;                   /* the card's own place in it, as last sought or read to: a read
	                                 * from the card seeks first only when that is not pos (the music
	                                 * is read on from where the last read ended, 4K at a time: a seek
	                                 * before each was two thirds of what the reading cost) */
	uint32_t used;
} files[FILES];
#ifdef ENGINE_FRAME_LOG         /* (the frame log's: half lines in the world's turn, the whole update, the planning, the card's calls) */
static uint32_t fl_world, fl_update, fl_plan, fl_card;
#endif

/* ---- the shapes in the GameDrive's own memory ----
 *
 * The shape file (7.1 MB) is read from the card once, at the start, into the GameDrive's 16 MB,
 * just past this program (512K in bank 0): its place at in the file is the GameDrive's byte
 * ROM_START + at. The cartridge space ($800000-$DFFFFF) shows banks 0-5 as they are, so the
 * first 5.5 MB are there to be drawn from as they are (plat_file_direct: no copy, never given
 * way); the rest is copied out when read, page 5 shown the bank it is in meanwhile (the GPU
 * and the blitter idle). From the card, the shapes' ring (too small for a view's shapes) read
 * again all the time, and walking stopped for up to two seconds. If the GameDrive does not keep
 * what is written (read back), the card's as before. */
#ifndef ROM_SHOWN                       /* (a measurement: fewer banks drawn from as they are) */
#define ROM_SHOWN 0x5FFF00UL            /* banks 0-5 as they are, short of $DFFF00 (BUTCH's) */
#endif
#define ROM_END 0x1000000UL
/* the files kept there, each from its place (the GameDrive's byte): the shapes just past this
 * program (512K in bank 0), the intro's sounds and pictures in banks 8-11, which pages 1-4 show
 * while the intro plays (eb_intro_memory) */
/* And a part of one: the music's intro and main menu songs (64-67), after the intro's sounds,
 * so that while the intro plays its music is not read from the card. The DSP plays the intro's
 * sounds from the GameDrive's memory as they are, and a card read meanwhile (the music topped up,
 * every frame) clicked in them on the console. A part's place in its file: its first entry's,
 * to its last's end. */
/* And the head of the chunks' file (CHUNKS.DAT, 10.7 MB, too big to keep): its table of where
 * each chunk's record is, in the room after the shapes. Each chunk new to the view was two seeks
 * on the card, the table at the file's start then the record far into it (3.7 ms each on the
 * console: on a road walk the chunks' reads were 4.7% of its time); the table from here, one. */
#define ROM_FILES 7
#define ROM_INTRO 0x800000UL
#define ROM_CHUNKS 0x7D0000UL
#define CHUNKS_HEAD (E_CHUNKS_TABLE + 4UL * (192 * 192 + 1))
#define ROM_ENDING 0xC00000UL           /* the ending's speech, banks 12-14: read when it plays */
#define ROM_SPEECH 0xE10000UL           /* the game's speech (U7SPEECH.SPC, 1.5 MB), banks 14-15 */
#define ROM_LATE 4                      /* (that file: not read at the start) */
/* And the chunk types' cells (U7STATIC/U7CHUNKS, 1.5 MB: a type's 512 bytes each), kept in the
 * ending's room as each is first read from the card, till the ending's speech is read there.
 * A walk to and fro on the road north of Trinsic read 498 of them, a seek each (234 blanks in
 * its 158 s): the view's 36 chunks give way as it goes on, and each come back was read again. */
#define ROM_CELLS ROM_ENDING
#define CELL_TYPES 3072
static uint8_t cells_kept[CELL_TYPES / 8];
#ifdef ENGINE_NO_CELLS
static uint8_t cells_off = 1;   /* (a test's: none kept) */
#else
static uint8_t cells_off;       /* a block read back not as written: none kept from then on */
#endif
/* And the chunks' records (CHUNKS.DAT's, after its table), in the rest of that bank (13), as
 * each is first read: at RECS_TABLE + 4 * the chunk's number, where its copy is in the bank;
 * at the copy, the chunk's number, its size and its place in the file, then the record. A copy
 * is used only when those three are the chunk's, so one written over by a later record (the
 * room taken round and round) or left from before the console was reset is never taken for
 * another's. Read again, a record is one page shown, not a seek and a read on the card. */
#define RECS_BANK 13
#define RECS_TABLE 0x80000UL            /* (in the bank: just past the cells) */
#define RECS_RING (RECS_TABLE + 4UL * 192 * 192)
#define RECS_END 0xFFF00UL              /* (short of $DFFF00, BUTCH's) */
static int32_t rec_idx = -1;            /* the chunk whose table entry was read last, */
static uint32_t rec_from, rec_size;     /* its record's place and size */
static uint32_t rec_next = RECS_RING;
#ifdef ENGINE_NO_RECS
static uint8_t recs_off = 1;
#else
static uint8_t recs_off;
#endif
#define LATE_READ 16384                 /* (read from the card so much at a time) */
static const struct { const char *name; uint32_t start, most; int16_t first, last; }
rom_files[ROM_FILES] = {
	{ "U7/ENGINE/SHAPES.FLX", 0x80000UL, ROM_CHUNKS - 0x80000UL, -1, -1 },
	{ "U7/ENGINE/INTRO.FLX", ROM_INTRO, 0x280000UL, -1, -1 },
	{ "U7/ENGINE/ENDSHAPE.FLX", 0xB00000UL, 0x100000UL, -1, -1 },
	{ "U7/ENGINE/MUSIC.FLX", ROM_INTRO + 0x280000UL, 0x80000UL, 64, 67 },
	{ "U7/ENGINE/ENDING.FLX", ROM_ENDING, ROM_SPEECH - ROM_ENDING, -1, -1 },
	{ "U7/STATIC/U7SPEECH.SPC", ROM_SPEECH, ROM_END - ROM_SPEECH, -1, -1 },
	{ "U7/ENGINE/CHUNKS.DAT", ROM_CHUNKS, CHUNKS_HEAD, 0, -2 },     /* (last -2: its first most bytes) */
};
static int32_t rom_size[ROM_FILES] = { -1, -1, -1, -1, -1, -1, -1 };   /* -1: not there, the card's */
static uint32_t rom_from[ROM_FILES];    /* a part's place in its file */
static uint32_t shown_from;      /* the GameDrive's byte pages 1-4 show from (0: banks 1-4, as is) */
static void blit_wait(void);
static void rom_need(int r, uint32_t end);

/* n bytes at the GameDrive's byte l into to, or from from into the GameDrive (to NULL) */
static void rom_copy(uint32_t l, uint8_t *to, const uint8_t *from, uint32_t n)
{
	if (to != NULL && !shown_from && l + n <= ROM_SHOWN) {
		memcpy(to, (const uint8_t *) 0x800000 + l, n);
		return;
	}
	if (to != NULL && shown_from && l >= shown_from && l + n <= shown_from + 0x400000UL) {
		memcpy(to, (const uint8_t *) 0x900000 + (l - shown_from), n);   /* (pages 1-4) */
		return;
	}
	/* Through page 5, but for a bank's last 256 bytes: there ($DFFF00) the console answers for
	 * BUTCH, and what was written was lost, what was read was not the bank's (found 2026-12-04:
	 * 256 bytes of the intro's speech at each megabyte's end, and of the shapes'). Those through
	 * page 4, shown the bank for the moment (callers have the GPU and the blitter idle). */
	int tail = 0;
	while (n > 0) {
		uint32_t in = l & 0xFFFFF, k = 0x100000 - in < n ? 0x100000 - in : n;
		uint8_t *at;
		if (in < 0xFFF00) {
			if (in + k > 0xFFF00)
				k = 0xFFF00 - in;
			GD_ROMSetPage(5, (uint16_t) (l >> 20));
			at = (uint8_t *) 0xD00000 + in;
		} else {
			GD_ROMSetPage(4, (uint16_t) (l >> 20));
			at = (uint8_t *) 0xC00000 + in;
			tail = 1;
		}
		if (to != NULL) {
			memcpy(to, at, k);
			to += k;
		} else {
			memcpy(at, from, k);
			from += k;
		}
		l += k;
		n -= k;
	}
	GD_ROMSetPage(5, 5);
	if (tail)
		GD_ROMSetPage(4, (uint16_t) (shown_from ? (shown_from >> 20) + 3 : 4));
}

/* Where n bytes at the file's place at are to be read as they are, or NULL (the engine copies
 * them then): the shape file's first 5.5 MB, in the cartridge space; while the intro plays, its
 * sounds and pictures (banks 8-11 shown at $900000-$CFFFFF). */
const void *plat_file_direct(int16_t f, uint32_t at, uint32_t n)
{
	if (f < 0 || f >= FILES || !files[f].rom)
		return NULL;
	rom_need(files[f].rom - 1, at + n);
	if (!files[f].rom)
		return NULL;            /* (the card's after all) */
	uint32_t l = rom_files[files[f].rom - 1].start + at;
	if (shown_from)
		return l >= shown_from && l + n <= shown_from + 0x400000UL
			? (const uint8_t *) 0x900000 + (l - shown_from) : NULL;
	return l + n <= ROM_SHOWN ? (const uint8_t *) 0x800000 + l : NULL;
}

/* The intro's: pages 1-4 its sounds and pictures (banks 8-11), or banks 1-4 again (the shapes). */
void eb_intro_memory(int on)
{
	gpu_finish();
	blit_wait();
	for (uint16_t page = 1; page <= 4; page++)
		GD_ROMSetPage(page, (uint16_t) (on ? 7 + page : page));
	shown_from = on ? ROM_INTRO : 0;
}

/* The ending's speech (ENGINE/ENDING.FLX) into the GameDrive's banks 12-15 the first time (read
 * from the card through room, the spare room's: before the ending takes it), then shown in pages
 * 1-4 while the ending plays, as the intro's are; or banks 1-4 again. */
void eb_ending_memory(int on)
{
	gpu_finish();
	blit_wait();
	if (on && rom_size[ROM_LATE] == -1) {
		memset(cells_kept, 0, sizeof cells_kept);   /* (their room the ending's now) */
		uint32_t room_size;
		uint8_t *room = e_spare_room(&room_size);
		int16_t f = room != NULL && room_size >= 2 * LATE_READ ? plat_file_open(rom_files[ROM_LATE].name, PLAT_FILE_READ) : -1;
		int32_t size = f >= 0 ? plat_file_length(f) : -1;
		int ok = size > 0 && (uint32_t) size <= rom_files[ROM_LATE].most;
		if (ok) {
			GD_ROMWriteEnable(1);
			for (int32_t at = 0; ok && at < size; ) {
				int32_t n = size - at > LATE_READ ? LATE_READ : size - at;
				ok = plat_file_read(f, room, n) == n;
				if (ok)
					rom_copy(rom_files[ROM_LATE].start + (uint32_t) at, NULL, room, (uint32_t) n);
				at += n;
			}
			GD_ROMWriteEnable(0);
			/* kept? its first and last 4K read back against the card's */
			for (int k = 0; k < 2 && ok; k++) {
				int32_t at = k ? (size > 4096 ? size - 4096 : 0) : 0, n = size - at < 4096 ? size - at : 4096;
				ok = plat_file_seek(f, at, PLAT_SEEK_SET) == at && plat_file_read(f, room, n) == n;
				if (ok) {
					rom_copy(rom_files[ROM_LATE].start + (uint32_t) at, room + LATE_READ, NULL, (uint32_t) n);
					ok = memcmp(room, room + LATE_READ, (size_t) n) == 0;
				}
			}
		}
		if (f >= 0)
			plat_file_close(f);
		rom_size[ROM_LATE] = ok ? size : -2;    /* (-2: tried, not there) */
	}
	if (on && rom_size[ROM_LATE] < 0)
		return;                 /* (not there: no speech) */
	for (uint16_t page = 1; page <= 4; page++)
		GD_ROMSetPage(page, (uint16_t) (on ? 11 + page : page));
	shown_from = on ? ROM_ENDING : 0;
}
static uint32_t file_clock;
#ifdef ENGINE_STAGES
/* (for tests on the console: the card's reads, their time (eb_clock's units), bytes, opens) */
static uint32_t io_reads, io_units, io_bytes, io_opens, io_seek, io_file_reads[FILES];
#endif

/* A GameDrive handle free, the least lately used (not being written) closed for it. */
/* The files read into the GameDrive's memory behind the intro and the menu (rom_pump): which
 * are not all there yet (a bit each), how much of each is, the one being read and its handle on
 * the card (one of the GameDrive's five). */
static uint8_t bg_todo, bg_phase;
#ifdef ENGINE_LOAD_PROBE        /* (a test, load_probe: the load's times) */
static uint32_t lp_at[ROM_FILES + 2], lp_again, lp_split[4];
static uint32_t sd_now(void);
#endif
static int8_t bg_r = -1;
static uint16_t bg_gd = 0xffff;
static uint32_t rom_have[ROM_FILES];

static int gd_room(void)
{
	int live = (int16_t) bg_gd >= 0, oldest = -1;
	for (int i = 0; i < FILES; i++)
		if (files[i].open && files[i].live) {
			live++;
			if (!files[i].writing && (oldest < 0 || files[i].used < files[oldest].used))
				oldest = i;
		}
	if (live < GD_LIVE)
		return 1;
	if (oldest < 0)
		return 0;
	GD_FClose(files[oldest].gd);
	files[oldest].live = 0;
	return 1;
}

/* The file open on the GameDrive at its place. */
static int gd_live(int16_t f)
{
	files[f].used = ++file_clock;
	if (files[f].live)
		return 1;
	if (!gd_room())
		return 0;
#ifdef ENGINE_STAGES
	io_opens++;
#endif
	uint16_t gd = GD_FOpen(files[f].name, GD_FOPEN_READ);
	if ((int16_t) gd < 0)
		return 0;
	files[f].gd = gd;
	files[f].live = 1;
	files[f].card = 0;
	return 1;
}

#ifdef ENGINE_STAGES
/* (on the console, without the GameDrive's debug text) how far the start has gone, as the whole
 * screen's colour: red the start, blue and cyan by turns at each file read, white the world
 * loaded, green past the first debug line, yellow the sound going, magenta the world failed */
static void __attribute__((unused)) stage(uint16_t rgb)
{
	for (int i = 0; i < 256; i++)
		((volatile uint16_t *) 0xF00400)[i] = rgb;
}
/* (the start's colours and bars only with ENGINE_LOAD_STAGES: they flash, and the start is
 * known good on the console now) */
#ifdef ENGINE_LOAD_STAGES
static uint8_t staging = 1;
#else
static uint8_t staging = 0;
#endif
/* and while the files are read: the files opened and the reads so far as two rows of 12 bars
 * (white a 1, purple a 0, the highest bit leftmost) on a background red while it waits for the
 * GPU, blue in the GameDrive's read, green between */
static uint16_t stage_opens, stage_reads;
static void stage_bars(int row, uint16_t v)
{
	static uint16_t was[3] = { 0xffff, 0xffff, 0xffff };
	uint16_t changed = (uint16_t) (v ^ was[row]);
	was[row] = v;
	for (int k = 0; k < 12; k++) {
		uint8_t c = v & (0x800 >> k) ? 1 : 2;
		if (!(changed & (0x800 >> k)))
			continue;
		for (int f = 0; f < FRAMES; f++)
			for (int y = 40 + row * 60; y < 76 + row * 60; y++)
				for (int x = 14 + k * 25; x < 30 + k * 25; x++)
					frames[f][y * W + x] = c;
	}
}
/* the third row: the GameDrive call it is in (1 opening, 2 opened, 3 sized; 4 closing, 5
 * closed; 6 seeking, 7 sought; 8 reading, 9 read) */
#define STEP(n) do { if (staging) stage_bars(2, n); } while (0)
static void blit_wait(void);
static void gpu_load(void);
static void gpu_start(uint32_t pc);

static void stage_clut(uint16_t back)
{
	volatile uint16_t *clut = (volatile uint16_t *) 0xF00400;
	clut[0] = back;
	clut[1] = 0xFFFF;
	clut[2] = 0x8410;
}
#ifdef ENGINE_LOAD_STAGES
#define STAGE(c) stage(c)
#else
#define STAGE(c) ((void) 0)
#endif
#else
#define STAGE(c) ((void) 0)
#define STEP(n) ((void) 0)
#endif

/* Which of the GameDrive's memory's files name is, if it is there: its index, or -1. */
static int rom_of(const char *name)
{
	for (int r = 0; r < ROM_FILES; r++)
		if (rom_size[r] >= 0 && rom_files[r].first < 0 && strcmp(name, rom_files[r].name) == 0)
			return r;
	return -1;
}

/* Which part in the GameDrive's memory is of the file name: its index + 1, or 0. */
static uint8_t rom_part_of(const char *name)
{
	for (int r = 0; r < ROM_FILES; r++)
		if (rom_size[r] >= 0 && rom_files[r].first >= 0 && strcmp(name, rom_files[r].name) == 0)
			return (uint8_t) (r + 1);
	return 0;
}

int16_t plat_file_open(const char *name, int16_t mode)
{
	for (int16_t i = 0; i < FILES; i++)
		if (!files[i].open && mode != PLAT_WRITE && rom_of(name) >= 0) {
			/* (the GameDrive's memory's: no handle on the card) */
			int r = rom_of(name);
			strcpy(files[i].name, name);
			files[i].open = 1;
			files[i].rom = (uint8_t) (r + 1);
			files[i].live = files[i].writing = 0;
			files[i].pos = 0;
			files[i].size = rom_size[r];
			return i;
		}
	for (int16_t i = 0; i < FILES; i++)
		if (!files[i].open) {
			if (strlen(name) >= sizeof files[i].name || !gd_room())
				return -1;
			STEP(1);
			uint16_t gd = GD_FOpen(name, mode == PLAT_WRITE ? GD_FOPEN_WRITE | GD_FOPEN_CREATE_ALWAYS
				: GD_FOPEN_READ);
			STEP(2);
			if ((int16_t) gd < 0) {
#ifdef ENGINE_STAGES
				/* (grey 2 s: the GameDrive would not open it) */
				volatile uint16_t *clut = (volatile uint16_t *) 0xF00400;
				uint16_t was = clut[0];
				clut[0] = 0x8410;
				for (uint32_t t = jag_ticks; jag_ticks - t < 120; )
					;
				clut[0] = was;
#endif
				return -1;
			}
			strcpy(files[i].name, name);
			files[i].gd = gd;
			files[i].open = files[i].live = 1;
			files[i].rom = 0;
			files[i].part = mode == PLAT_WRITE ? 0 : rom_part_of(name);
			files[i].cells = mode != PLAT_WRITE && rom_size[0] > 0 && rom_size[ROM_LATE] == -1 && !cells_off
				&& strlen(name) >= 8 && strcmp(name + strlen(name) - 8, "U7CHUNKS") == 0;
			if (mode != PLAT_WRITE && rom_size[0] > 0 && strlen(name) >= 10
				&& strcmp(name + strlen(name) - 10, "CHUNKS.DAT") == 0)
				files[i].cells = 2;     /* (its records: rec_find, rec_keep) */
			files[i].card = 0;
			files[i].writing = mode == PLAT_WRITE;
			files[i].pos = 0;
			files[i].used = ++file_clock;
#ifdef ENGINE_STAGES
			if (staging)
				stage_bars(0, ++stage_opens);
#endif
			files[i].size = (int32_t) GD_FSize(gd);
			STEP(3);
			return i;
		}
	return -1;
}

void plat_file_close(int16_t f)
{
	if (f >= 0 && f < FILES && files[f].open) {
		STEP(4);
		if (files[f].live)
			GD_FClose(files[f].gd);
		STEP(5);
		files[f].open = files[f].live = files[f].rom = 0;
	}
}

/* The GameDrive's own reads and writes (on the console; not the emulator's) fail on a buffer
 * not long aligned: those go through this one. */
static uint8_t bounce[4096] __attribute__((aligned(8)));

/* ---- the rest of the card's data read behind the intro and the menu ----
 *
 * The card gives 300 KB a second whoever reads it (probe-results), so the 9 MB of shapes and
 * speech are 30 seconds whatever is done; but only the intro's own files are wanted before the
 * intro. Those are read at the start, under the bar (rom_load); the shapes and the game's speech
 * a piece at a time (4K, 14 ms: under a blank) where the intro and the menu only wait
 * (rom_idle), into the GameDrive's memory through page 5, the intro's pictures and sounds shown
 * in pages 1-4 meanwhile. What is wanted before it is there is read then and there (rom_need);
 * what is left when the game starts, under the bar again (rom_finish). A file the GameDrive
 * did not keep, or the card would not give, is the card's from then on (rom_drop). */
#ifdef ENGINE_LOAD_TRACE        /* (a test: what is wanted early, to the debug text) */
static void load_trace(char what, int r, uint32_t v)
{
	char t[16];
	t[0] = what;
	t[1] = (char) ('0' + r);
	t[2] = ' ';
	for (int k = 0; k < 8; k++)
		t[3 + k] = "0123456789ABCDEF"[v >> (28 - 4 * k) & 15];
	t[11] = '\n';
	t[12] = 0;
	GD_DebugString(t);
}
#else
#define load_trace(what, r, v) ((void) 0)
#endif

static void rom_drop(int r)
{
	if ((int16_t) bg_gd >= 0)
		GD_FClose(bg_gd);
	bg_gd = 0xffff;
	bg_todo &= (uint8_t) ~(1 << r);
	bg_r = -1;
	rom_size[r] = -1;
	for (int i = 0; i < FILES; i++)
		if (files[i].open && files[i].rom == r + 1) {
			files[i].rom = files[i].live = files[i].part = 0;
		}
	load_trace('D', r, 0);
}

/* A piece more (up to most bytes, the bounce's 4K at most): 1 while there is more to read. */
static int rom_pump(uint32_t most)
{
	if (!bg_todo)
		return 0;
	if (bg_r < 0) {
		bg_r = 0;
		while (!(bg_todo >> bg_r & 1))
			bg_r++;
		bg_phase = 0;
	}
	int r = bg_r;
	uint32_t size = (uint32_t) rom_size[r];
	if ((int16_t) bg_gd < 0) {
		uint32_t at = rom_from[r] + rom_have[r];
		if (!gd_room() || (int16_t) (bg_gd = GD_FOpen(rom_files[r].name, GD_FOPEN_READ)) < 0
			|| (at != 0 && (int16_t) GD_FSeek(bg_gd, GD_FSEEK_SET, (int32_t) at) < 0)) {
			rom_drop(r);
			return bg_todo != 0;
		}
	}
	if (most > sizeof bounce)
		most = sizeof bounce;
	if (rom_have[r] < size) {
		uint32_t n = size - rom_have[r] < most ? size - rom_have[r] : most;
#ifdef ENGINE_LOAD_PROBE
		uint32_t lp0 = sd_now();
#endif
		if ((int16_t) GD_FRead(bg_gd, bounce, n, GD_FREAD_CPU) < 0) {
			rom_drop(r);
			return bg_todo != 0;
		}
		gpu_finish();
		blit_wait();            /* (page 5 shown another bank meanwhile) */
#ifdef ENGINE_LOAD_PROBE
		uint32_t lp1 = sd_now();
		GD_ROMWriteEnable(1);
		uint32_t lp2 = sd_now();
		rom_copy(rom_files[r].start + rom_have[r], NULL, bounce, n);
		uint32_t lp3 = sd_now();
		GD_ROMWriteEnable(0);
		lp_split[0] += lp1 - lp0;
		lp_split[1] += lp2 - lp1;
		lp_split[2] += lp3 - lp2;
		lp_split[3] += sd_now() - lp3;
#else
		GD_ROMWriteEnable(1);
		rom_copy(rom_files[r].start + rom_have[r], NULL, bounce, n);
		GD_ROMWriteEnable(0);
#endif
		rom_have[r] += n;
		if ((rom_have[r] & 0xFFFFF) < n)
			load_trace('P', r, jag_ticks);  /* (each megabyte: the blank it was at) */
		return 1;
	}
	/* all read. Kept? its first 2K, then its last, read back against the card's */
	uint32_t at = bg_phase ? (size > 2048 ? size - 2048 : 0) : 0, n = size - at < 2048 ? size - at : 2048;
	int ok = (int16_t) GD_FSeek(bg_gd, GD_FSEEK_SET, (int32_t) (rom_from[r] + at)) >= 0
		&& (int16_t) GD_FRead(bg_gd, bounce, n, GD_FREAD_CPU) >= 0;
	if (ok) {
		gpu_finish();
		blit_wait();
		rom_copy(rom_files[r].start + at, bounce + 2048, NULL, n);
		ok = memcmp(bounce, bounce + 2048, n) == 0;
	}
#ifdef ENGINE_BG_FAIL           /* (a test: the speech not kept) */
	if (r == 5)
		ok = 0;
#endif
	if (!ok) {
		rom_drop(r);
		return bg_todo != 0;
	}
	if (++bg_phase == 2) {
		GD_FClose(bg_gd);
		bg_gd = 0xffff;
		bg_todo &= (uint8_t) ~(1 << r);
		bg_r = -1;
		load_trace('K', r, jag_ticks);
	}
	return bg_todo != 0;
}

/* The file r's first end bytes there before they are used: read now if not. */
static void rom_need(int r, uint32_t end)
{
	if (!(bg_todo >> r & 1) || rom_have[r] >= end)
		return;
	load_trace('N', r, end);
	while ((bg_todo >> r & 1) && rom_have[r] < end) {
		rom_pump(sizeof bounce);
		eb_sound_service();
	}
}

/* While left blanks are only waited through: a piece for each whole one to spare. */
static void rom_idle(int32_t left)
{
#ifdef ENGINE_BG_SLOW            /* (a test: a piece every so many blanks, as a slow card would) */
	if (jag_ticks % ENGINE_BG_SLOW)
		return;
	left = 2;
#endif
	while (bg_todo && left >= 2) {
		uint32_t from = jag_ticks;
		rom_pump(sizeof bounce);
		eb_sound_service();
		left -= (int32_t) (jag_ticks - from) + 1;
	}
}
#define READ_MOST 16384

#ifdef ENGINE_IO_SUMS           /* (a test: the card's reads by file: calls, bytes, seeks, blanks) */
#define IO_SLOTS 12
static struct { char name[12]; uint32_t reads, bytes, seeks, time; } io_sum[IO_SLOTS];
static int io_slot(int16_t f)
{
	const char *n = strrchr(files[f].name, '/') ? strrchr(files[f].name, '/') + 1 : files[f].name;
	for (int i = 0; i < IO_SLOTS - 1; i++) {
		if (io_sum[i].name[0] == 0)
			strncpy(io_sum[i].name, n, sizeof io_sum[i].name - 1);
		if (strncmp(io_sum[i].name, n, sizeof io_sum[i].name - 1) == 0)
			return i;
	}
	strcpy(io_sum[IO_SLOTS - 1].name, "(others)");
	return IO_SLOTS - 1;
}
#endif
/* ---- the chunks' records kept in bank 13 (RECS_TABLE) ---- */

static uint32_t be32_at(const uint8_t *p)
{
	return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3];
}

/* A read of CHUNKS.DAT, at at: if it was a chunk's table entry (its record's start and end),
 * that chunk is the one whose record comes next; else none is. */
static void rec_table(int16_t f, uint32_t at, const uint8_t *b, int32_t count)
{
	rec_idx = -1;
	if (files[f].cells == 2 && count == 8 && at >= E_CHUNKS_TABLE
		&& at < E_CHUNKS_TABLE + 4UL * 192 * 192 && !((at - E_CHUNKS_TABLE) & 3)) {
		rec_idx = (int32_t) ((at - E_CHUNKS_TABLE) >> 2);
		rec_from = be32_at(b);
		rec_size = be32_at(b + 4) - rec_from;
	}
}

/* Chunk idx's record (n bytes, from the file's from) into buf from the bank: 1 when its copy
 * there is the chunk's. The GPU and the blitter are idle (page 5 is shown another bank). */
#ifdef ENGINE_IO_SUMS
static uint32_t rf_n, rf_time, rk_n, rk_time, rk_most;
#endif
static int rec_find(uint32_t idx, uint32_t from, uint8_t *buf, uint32_t n)
{
#ifdef ENGINE_IO_SUMS
	uint32_t t0 = eb_clock();
#endif
	const uint8_t *bank = (const uint8_t *) 0xD00000;
	gpu_finish();
	blit_wait();
	GD_ROMSetPage(5, RECS_BANK);
	uint32_t in = be32_at(bank + RECS_TABLE + idx * 4);
	int ok = in >= RECS_RING && in + 12 + n <= RECS_END && !(in & 3)
		&& be32_at(bank + in) == (idx << 16 | n) && be32_at(bank + in + 4) == from;
	if (ok)
		memcpy(buf, bank + in + 8, n);
	GD_ROMSetPage(5, 5);
#ifdef ENGINE_IO_SUMS
	rf_n++;
	rf_time += eb_clock() - t0;
#endif
	return ok;
}

/* Chunk idx's record, just read from the card, copied to the bank (the room taken round and
 * round); the first copy not read back as written turns this off. */
static void rec_keep(uint32_t idx, uint32_t from, const uint8_t *buf, uint32_t n)
{
	uint8_t *bank = (uint8_t *) 0xD00000;
	uint8_t head[8], at[4];
	uint32_t in = rec_next;
#ifdef ENGINE_IO_SUMS
	uint32_t t0 = eb_clock();
#endif
	if (in + 8 + n > RECS_END)
		in = RECS_RING;
	if (in + 8 + n > RECS_END || idx > 0xFFFF || n > 0xFFFF)
		return;
	head[0] = (uint8_t) (idx >> 8);
	head[1] = (uint8_t) idx;
	head[2] = (uint8_t) (n >> 8);
	head[3] = (uint8_t) n;
	head[4] = (uint8_t) (from >> 24);
	head[5] = (uint8_t) (from >> 16);
	head[6] = (uint8_t) (from >> 8);
	head[7] = (uint8_t) from;
	at[0] = (uint8_t) (in >> 24);
	at[1] = (uint8_t) (in >> 16);
	at[2] = (uint8_t) (in >> 8);
	at[3] = (uint8_t) in;
	gpu_finish();
	blit_wait();
#ifdef ENGINE_RECS_CHECK        /* (a test: each record read again from the card against its copy) */
	{
		static uint32_t same_n, differ_n;
		GD_ROMSetPage(5, RECS_BANK);
		uint32_t was = be32_at(bank + RECS_TABLE + idx * 4);
		int kept = was >= RECS_RING && was + 12 + n <= RECS_END && !(was & 3)
			&& be32_at(bank + was) == (idx << 16 | n) && be32_at(bank + was + 4) == from;
		int alike = kept && memcmp(bank + was + 8, buf, n) == 0;
		GD_ROMSetPage(5, 5);
		if (kept) {
			if (alike)
				same_n++;
			else
				differ_n++;
			if ((same_n + differ_n) % 64 == 0 || !alike) {
				char t[64];
				snprintf(t, sizeof t, "records check: %lu alike, %lu not\n", (unsigned long) same_n,
					(unsigned long) differ_n);
				eb_log(t);
			}
			return;
		}
	}
#endif
	GD_ROMWriteEnable(1);
	GD_ROMSetPage(5, RECS_BANK);
	memcpy(bank + in, head, 8);
	memcpy(bank + in + 8, buf, n);
	memcpy(bank + RECS_TABLE + idx * 4, at, 4);
	int same = memcmp(bank + in, head, 8) == 0 && memcmp(bank + in + 8, buf, n) == 0
		&& memcmp(bank + RECS_TABLE + idx * 4, at, 4) == 0;
	GD_ROMSetPage(5, 5);
	GD_ROMWriteEnable(0);
	if (!same) {
		recs_off = 1;
		eb_log("records: not kept as written; from the card from now on\n");
		return;
	}
	rec_next = (in + 8 + n + 3) & ~3UL;
#ifdef ENGINE_IO_SUMS
	t0 = eb_clock() - t0;
	rk_n++;
	rk_time += t0;
	if (t0 > rk_most)
		rk_most = t0;
#endif
}

int32_t plat_file_read(int16_t f, void *buffer, int32_t count)
{
#ifdef ENGINE_STAGES
	if (staging) {
		stage_bars(1, ++stage_reads);
		stage_clut(0xF800);
	}
#endif
	gpu_finish();
#ifdef ENGINE_STAGES
	if (staging)
		stage_clut(0x07C0);
	uint32_t io_t0 = eb_clock();
#endif
	STEP(8);
	if (files[f].rom && count > 0)
		rom_need(files[f].rom - 1, (uint32_t) (files[f].pos + (count > files[f].size - files[f].pos
			? files[f].size - files[f].pos : count)));
	if (files[f].rom) {
		blit_wait();            /* (page 5 may be shown another bank meanwhile) */
		if (count > files[f].size - files[f].pos)
			count = files[f].size - files[f].pos;
		rom_copy(rom_files[files[f].rom - 1].start + (uint32_t) files[f].pos, buffer, NULL, (uint32_t) count);
		files[f].pos += count;
#ifdef ENGINE_STAGES
		io_reads++;
		io_bytes += (uint32_t) count;
		io_file_reads[f]++;
		io_units += eb_clock() - io_t0;
#endif
		return count;
	}
	if (files[f].part) {
		int r = files[f].part - 1;
		uint32_t at = (uint32_t) files[f].pos;
		if (count > files[f].size - files[f].pos)
			count = files[f].size - files[f].pos;
		if (at >= rom_from[r] && at + (uint32_t) count <= rom_from[r] + (uint32_t) rom_size[r]) {
			gpu_finish();       /* (page 5 shown another bank meanwhile: the GPU may draw from it) */
			blit_wait();
			rom_copy(rom_files[r].start + (at - rom_from[r]), buffer, NULL, (uint32_t) count);
			files[f].pos += count;  /* (the card's place left behind) */
			rec_table(f, at, buffer, count);
			return count;
		}
	}
	/* (a chunk's record, its table entry read just before: kept, or to be) */
	int32_t rec = -1;
	uint32_t read_at = (uint32_t) files[f].pos;
	if (files[f].cells == 2 && rec_idx >= 0 && !recs_off && rom_size[ROM_LATE] == -1
		&& read_at == rec_from && (uint32_t) count == rec_size && count > 0 && count <= 0x8000
		&& files[f].pos + count <= files[f].size) {
		rec = rec_idx;
		rec_idx = -1;
#ifndef ENGINE_RECS_CHECK
		if (rec_find((uint32_t) rec, rec_from, buffer, (uint32_t) count)) {
			files[f].pos += count;  /* (the card's place left behind) */
			return count;
		}
#endif
	}
	int32_t cell = -1;          /* (a chunk type's cells: kept, or to be) */
	if (files[f].cells == 1 && count == 512 && !(files[f].pos & 511) && files[f].pos + 512 <= files[f].size
		&& files[f].pos >> 9 < CELL_TYPES && rom_size[ROM_LATE] == -1) {
		cell = files[f].pos >> 9;
		if (cells_kept[cell >> 3] & 1 << (cell & 7)) {
			gpu_finish();
			blit_wait();
			rom_copy(ROM_CELLS + (uint32_t) files[f].pos, buffer, NULL, 512);
			files[f].pos += 512;  /* (the card's place left behind) */
			return 512;
		}
	}
	if (!gd_live(f))
		return -1;
#ifdef ENGINE_FRAME_LOG
	uint32_t fl_t0 = eb_clock();
#endif
#ifdef ENGINE_IO_SUMS
	int io_i = io_slot(f);
	uint32_t io_t0 = eb_clock();
	io_sum[io_i].reads++;
	io_sum[io_i].seeks += files[f].card != files[f].pos;
#endif
	if (files[f].card != files[f].pos) {
		files[f].card = -1;
		if ((int16_t) GD_FSeek(files[f].gd, GD_FSEEK_SET, files[f].pos) < 0)
			return -1;
		files[f].card = files[f].pos;
	}
	/* never past the file's end, nor more than READ_MOST at once (the console's GameDrive hangs
	 * on a 32K read past the end; the emulator's does not) */
	if (count > files[f].size - files[f].pos)
		count = files[f].size - files[f].pos;
	for (int32_t done = 0; done < count; ) {
		int32_t n = count - done > READ_MOST ? READ_MOST : count - done;
		uint8_t *to = (uint8_t *) buffer + done;
		if ((uint32_t) to & 3) {
			if (n > (int32_t) sizeof bounce)
				n = (int32_t) sizeof bounce;
			if ((int16_t) GD_FRead(files[f].gd, bounce, (uint32_t) n, GD_FREAD_CPU) < 0) {
				files[f].card = -1;
				return -1;
			}
			memcpy(to, bounce, (size_t) n);
		} else if ((int16_t) GD_FRead(files[f].gd, to, (uint32_t) n, GD_FREAD_CPU) < 0) {
			files[f].card = -1;
			return -1;
		}
		done += n;
	}
	files[f].pos += count;
	files[f].card = files[f].pos;
#ifdef ENGINE_FRAME_LOG
	fl_card += eb_clock() - fl_t0;
#endif
	if (files[f].cells == 2) {
		if (rec >= 0 && !recs_off)
			rec_keep((uint32_t) rec, read_at, buffer, (uint32_t) count);
		rec_table(f, read_at, buffer, count);
	}
	if (cell >= 0 && count == 512 && !cells_off) {
		/* (kept only if read back as written: else none kept from then on, the card's) */
		uint8_t back[64];       /* (on the stack: the statics have 664 bytes left) */
		int same = 1;
		gpu_finish();
		blit_wait();
		GD_ROMWriteEnable(1);
		rom_copy(ROM_CELLS + (uint32_t) cell * 512, NULL, buffer, 512);
		GD_ROMWriteEnable(0);
		for (int k = 0; k < 512 && same; k += 64) {
			rom_copy(ROM_CELLS + (uint32_t) cell * 512 + (uint32_t) k, back, NULL, 64);
			same = memcmp(back, (const uint8_t *) buffer + k, 64) == 0;
		}
		if (same)
			cells_kept[cell >> 3] |= (uint8_t) (1 << (cell & 7));
		else {
			cells_off = 1;
			memset(cells_kept, 0, sizeof cells_kept);
			eb_log("cells: not kept as written; from the card from now on\n");
		}
	}
#ifdef ENGINE_IO_SUMS
	io_sum[io_i].bytes += (uint32_t) count;
	io_sum[io_i].time += eb_clock() - io_t0;
#endif
	STEP(9);
#ifdef ENGINE_STAGES
	if (staging)
		stage_clut(0x003F);
	io_reads++;
	io_bytes += (uint32_t) count;
	io_file_reads[f]++;
	io_units += eb_clock() - io_t0;
#endif
	return count;
}

int32_t plat_file_write(int16_t f, const void *buffer, int32_t count)
{
	gpu_finish();
	if (!gd_live(f))
		return -1;
	files[f].pos = files[f].pos + count < files[f].size ? files[f].pos + count : files[f].size;
	if ((uint32_t) buffer & 3) {
		for (int32_t done = 0; done < count; ) {
			int32_t n = count - done > (int32_t) sizeof bounce ? (int32_t) sizeof bounce : count - done;
			memcpy(bounce, (const uint8_t *) buffer + done, (size_t) n);
			if ((int16_t) GD_FWrite(files[f].gd, bounce, (uint32_t) n) < 0)
				return -1;
			done += n;
		}
	} else if ((int16_t) GD_FWrite(files[f].gd, (void *) buffer, (uint32_t) count) < 0)
		return -1;
	return count;
}

int32_t plat_file_seek(int16_t f, int32_t offset, int16_t origin)
{
	(void) origin;
	if (offset > files[f].size)
		return -1;
	STEP(6);
	files[f].pos = offset;
#ifdef ENGINE_STAGES
	uint32_t io_t0 = eb_clock();
#endif
	/* (one read is sought when next read from the card, if it is not there already; one being
	 * written is sought now) */
	if (files[f].writing && files[f].live
		&& (int16_t) GD_FSeek(files[f].gd, GD_FSEEK_SET, offset) < 0)
		return -1;
#ifdef ENGINE_STAGES
	io_seek += eb_clock() - io_t0;
#endif
	STEP(7);
	return offset;
}

int32_t plat_file_length(int16_t f)
{
	return files[f].size;
}

/* ---- the blitter ---- */

#define BREG(off) (*(volatile uint32_t *) (0xF02200UL + (off)))
#define A1_BASE 0x00
#define A1_FLAGS 0x04
#define A1_CLIP 0x08
#define A1_PIXEL 0x0C
#define A1_STEP 0x10
#define A2_BASE 0x24
#define A2_FLAGS 0x28
#define A2_PIXEL 0x30
#define A2_STEP 0x34
#define B_CMD 0x38
#define B_COUNT 0x3C
#define PIXEL8 0x00000018UL
/* The blitter's width field (bits 9-14): exponent << 2 | mantissa, for (4 + m) / 4 * 2^e; 0 for
 * a width it cannot have. */
static uint32_t width_code(uint16_t w)
{
	for (uint32_t e = 2; e < 16; e++)
		for (uint32_t m = 0; m < 4; m++)
			if (((4 + m) << e) >> 2 == w)
				return (e << 2 | m) << 9;
	return 0;
}
#define XADDPHR 0x00000000UL
#define XADDPIX 0x00010000UL
#define SRCEN 0x00000001UL
#define UPDA1 0x00000200UL
#define UPDA2 0x00000400UL
#define LFU_REPLACE 0x01800000UL
#define PATDSEL 0x00010000UL
#define B_PATD 0x68

#ifdef ENGINE_STAGES
static uint32_t wait_blit, wait_gpu;     /* (for tests: the time waited, eb_clock's units) */
uint32_t eb_clock(void);
#endif
static void blit_wait(void)
{
#ifdef ENGINE_STAGES
	if (!(BREG(B_CMD) & 1)) {
		uint32_t t0 = eb_clock();
		while (!(BREG(B_CMD) & 1))
			;
		wait_blit += eb_clock() - t0;
	}
#else
	while (!(BREG(B_CMD) & 1))
		;
#endif
}

void eb_copy(struct ESurface *dst, int16_t dx, int16_t dy, const struct ESurface *src, int16_t sx,
	int16_t sy, int16_t w, int16_t h)
{
	if (w <= 0 || h <= 0)
		return;
	gpu_finish();
	blit_wait();
	BREG(A1_BASE) = (uint32_t) dst->pixels;
	BREG(A1_FLAGS) = PIXEL8 | width_code(dst->pitch) | XADDPHR;
	BREG(A1_CLIP) = 0;
	BREG(A1_PIXEL) = (uint32_t) dy << 16 | (uint16_t) dx;
	BREG(A1_STEP) = 1UL << 16 | (uint16_t) -w;
	BREG(A2_BASE) = (uint32_t) src->pixels;
	BREG(A2_FLAGS) = PIXEL8 | width_code(src->pitch) | XADDPHR;
	BREG(A2_PIXEL) = (uint32_t) sy << 16 | (uint16_t) sx;
	BREG(A2_STEP) = 1UL << 16 | (uint16_t) -w;
	BREG(B_COUNT) = (uint32_t) h << 16 | (uint16_t) w;
	BREG(B_CMD) = SRCEN | UPDA1 | UPDA2 | LFU_REPLACE;
	/* not waited for: the GPU's shapes wait for the blitter before each run, and eb_finish */
}

/* ---- sounds: four channels mixed by the DSP (sound_dsp.s) at 15980 Hz ---- */

#define D_PC (*(volatile uint32_t *) 0xF1A110)
#define D_CTRL (*(volatile uint32_t *) 0xF1A114)
#define SCLK (*(volatile uint32_t *) 0xF1A150)
#define SMODE (*(volatile uint32_t *) 0xF1A154)
#define SOUND_CHANNELS 4
/* each (sound_dsp.s, SCH), six longs: ours, the start's number, the samples written (each a
 * count below 65536: we write a long as two words), the left volume, the right (0-255); the
 * DSP's, the start's number it saw, the samples read */
#define SOUND_CHANNEL ((volatile uint32_t *) 0xF1CC60)
enum { S_SEQ, S_WR, S_VL, S_VR, S_ACK, S_RD, S_LONGS };
/* each channel's ring in DRAM, which the DSP reads (never the cartridge: on the console it
 * waited on it, and the music fell behind), filled here a frame ahead from the sound */
#define SRING 2048           /* (128 ms: sound_dsp.s's SRING_LOG) */
/* (The DSP reads them a long at a time, and a long's address has no low two bits there: on a
 * 4-byte boundary, where the 68000's compiler gives 2. Left to the link, three builds of four
 * had them 2 bytes on, and every pair of samples was read 2 bytes early: one sample from
 * before the ring each time round it, 128 ms, and the newest one written in the oldest's place
 * when the ring was full: a click eight times a second under any sound.) */
#ifndef ENGINE_RINGS_OFF
static uint32_t sound_rings[SOUND_CHANNELS][SRING / 2] __attribute__((aligned(8)));
#else
/* (a test: 2 bytes on, as the link used to leave them, to hear what that did) */
static struct {
	uint16_t on;
	uint32_t rings[SOUND_CHANNELS][SRING / 2];
} __attribute__((packed, aligned(4))) rings_off;
#define sound_rings rings_off.rings
#endif
static struct {
	const uint8_t *from;        /* the sound's next samples to copy, and how many */
	uint32_t left;
	uint16_t seq, wr;           /* its start's number, the samples written (as the DSP has them) */
	const uint8_t *round;       /* one that goes round (eb_sound_loop): what it goes on with at */
	uint32_t round_n;           /* its end, and how many; else NULL */
	uint8_t vl, vr, to_vl, to_vr;   /* its volumes as the DSP has them, and what they are to be */
} sch[SOUND_CHANNELS];

/* the music's (sound_dsp.s): the OPL2's tables, and its controls (MCTL) */
#define DSP_TABLES ((volatile uint32_t *) 0xF1BC00)
#define MCTL ((volatile uint32_t *) 0xF1CF40)
enum { M_RING, M_MASK, M_WR, M_RD, M_CMD, M_ENDED, M_VOL, M_ORD, M_OWR, M_WAIT, M_FRAC, M_LFOAM,
	M_LFOVIB, M_WSE, M_BLOCKS, M_SHORT, M_CAP, M_CAPEND, M_ISRS, M_PING, M_PONG, M_SEEN, M_QUIET, M_REARMS, M_LAST, M_TURNS, M_RESTARTS, M_LASTM, M_STAGE, M_RET,
	M_BAD, M_BADSP, M_BADRET, M_BADSTAGE, M_SRING, M_LONGS };

static uint32_t music_ring, music_mask;

static void sound_init(void)
{
	const uint32_t *from = (const uint32_t *) dsp_sound;
	volatile uint32_t *to = (volatile uint32_t *) 0xF1B000;

	D_CTRL = 0;
	for (uint32_t i = 0; i < (uint32_t) (dsp_sound_end - dsp_sound + 3) / 4; i++)
		to[i] = from[i];
	for (int i = 0; i < SOUND_CHANNELS * S_LONGS; i++)
		SOUND_CHANNEL[i] = 0;
	memset(sch, 0, sizeof sch);
	/* the tables, one after another as struct EOplTables has them */
	const uint32_t *t = (const uint32_t *) e_opl_tables();
	for (uint32_t i = 0; i < sizeof (struct EOplTables) / 4; i++)
		DSP_TABLES[i] = t[i];
	for (int i = 0; i < M_LONGS; i++)
		MCTL[i] = 0;
	MCTL[M_VOL] = E_MUSIC_GAIN; /* (4x: the OPL2's own level is quiet beside the sounds) */
	MCTL[M_RING] = music_ring;
	MCTL[M_MASK] = music_mask;
	MCTL[M_CMD] = 1;            /* (its first: the synth silenced) */
	MCTL[M_SRING] = (uint32_t) sound_rings;
	/* (the I2S clock, SCLK 25 and SMODE internal: the DSP sets them itself, sound_dsp.s) */
	D_PC = 0xF1B000;
	D_CTRL = 1;
}

void eb_music_ring(uint8_t *ring, uint32_t size)
{
	music_ring = (uint32_t) ring;
	music_mask = size - 1;
	MCTL[M_RING] = music_ring;
	MCTL[M_MASK] = music_mask;
	eb_music_restart();
}

uint32_t eb_music_read(void)
{
	return MCTL[M_RD];
}

void eb_music_written(uint32_t wr)
{
	MCTL[M_WR] = wr;
}

void eb_music_gain(int gain)
{
	MCTL[M_VOL] = (uint32_t) gain;
}

void eb_music_restart(void)
{
	MCTL[M_WR] = 0;
	MCTL[M_CMD] = 1;
	/* (looked at once a blank, a few at most: the DSP's RAM read from outside often, as a
	 * tight loop here did, is what stopped its main loop on the console) */
	for (uint32_t t = jag_ticks; (D_CTRL & 1) && MCTL[M_CMD] != 0 && jag_ticks - t < 4; ) {
		uint32_t b = jag_ticks;
		while (jag_ticks == b)
			;
	}
}

int eb_music_ended(void)
{
	return MCTL[M_ENDED] != 0;
}

/* the samples the DSP has yet to read of channel c's ring */
/* The rings are also topped up in the blank's interrupt (sound_vbl): a ring holds 128 ms, and a
 * frame that took longer than that (an area built, a script run) left it dry, a click each time.
 * Whatever changes a channel here holds sound_lock, and the interrupt leaves them alone then. */
static volatile uint8_t sound_lock;
static uint32_t sound_dry;      /* times a ring was found empty with more of its sound to come */

static uint32_t sound_queued(int c)
{
	volatile uint32_t *ch = &SOUND_CHANNEL[c * S_LONGS];
	if ((uint16_t) ch[S_ACK] != sch[c].seq)
		return sch[c].wr;           /* (its start not yet seen: it reads from 0) */
	return (uint16_t) (sch[c].wr - (uint16_t) ch[S_RD]);
}

/* ---- the game's speech (eb_speech): U7SPEECH.SPC kept in the GameDrive, its 8-bit samples
 * made 16-bit at 15980 Hz as they go into a channel's ring (straight lines between), read in
 * through page 5 a little at a time, only while the GPU and the blitter are idle (both may be
 * reading the cartridge's pages) ---- */
#define SPEECH_BUF 512
static struct {
	int c;                      /* its channel, or -1 */
	uint16_t seq;               /* (that channel's start) */
	uint32_t at, end;           /* the GameDrive's bytes: the next to read in, the end */
	uint32_t pos, step;         /* where in buf (16.16), and a sample's step there */
	uint32_t have;              /* bytes in buf */
	uint8_t buf[SPEECH_BUF];
} sp = { -1, 0, 0, 0, 0, 0, 0, { 0 } };

/* More of it read in while it may be (the GPU and the blitter idle, as at eb_finish), the rest of
 * its buffer to the start. */
static void speech_read(void)
{
	if (sp.c >= 0 && sp.at < sp.end && sp.have - (sp.pos >> 16 < sp.have ? sp.pos >> 16 : sp.have) < SPEECH_BUF / 2
		&& !(G_CTRL & GPUGO) && (BREG(B_CMD) & 1) && !shown_from) {
		/* (what is left of it to the start, the rest read in) */
		uint32_t from = sp.pos >> 16 < sp.have ? sp.pos >> 16 : sp.have;
		memmove(sp.buf, sp.buf + from, sp.have - from);
		sp.have -= from;
		sp.pos -= from << 16;
		uint32_t n = sp.end - sp.at < SPEECH_BUF - sp.have ? sp.end - sp.at : SPEECH_BUF - sp.have;
		rom_copy(sp.at, sp.buf + sp.have, NULL, n);
		sp.have += n;
		sp.at += n;
	}
}

/* n of the speech's samples made (speech_fill): from buf's bytes at pos (16.16), a step on each
 * time, into out; says the place after them. The caller has seen that the buffer holds the byte
 * after each one's. A sample is ((a - 128) << 8) + (((b - a) * f) >> 8), a and b the bytes about
 * its place and f the place's 16 bits of fraction: here a << 16 plus or less the difference's
 * size times f (one mulu.w), the 16 bits from bit 8 of that, bit 15 turned: the same number. In C
 * the product was a call to the library's 32-bit multiply for each sample, and at the console's
 * speed a second of speech took more than a second to make: a spoken line broke up, and the
 * picture all but stood while it played. In RAM (.data), where the 68000 is half as fast again
 * as in the cartridge (JAGUAR-HARDWARE.md). */
uint32_t speech_make(int16_t *out, const uint8_t *buf, uint32_t pos, uint32_t step, uint32_t n);
__asm__ (
	"	.section .data.speech_make,\"aw\",@progbits\n"
	"	.even\n"
	"speech_make:\n"
	"	movem.l	%d2-%d6,-(%sp)\n"
	"	move.l	24(%sp),%a0\n"
	"	move.l	28(%sp),%a1\n"
	"	move.l	32(%sp),%d3\n"
	"	move.l	36(%sp),%d4\n"
	"	move.l	40(%sp),%d5\n"
	"	subq.w	#1,%d5\n"
	"	move.w	#0x8000,%d6\n"
	"1:	move.l	%d3,%d1\n"
	"	swap	%d1\n"                      /* the place's whole part */
	"	moveq	#0,%d0\n"
	"	move.b	0(%a1,%d1.w),%d0\n"         /* a */
	"	moveq	#0,%d2\n"
	"	move.b	1(%a1,%d1.w),%d2\n"         /* b */
	"	sub.w	%d0,%d2\n"                  /* b - a (the branch straight after: swap clears the carry) */
	"	bcs.s	2f\n"
	"	swap	%d0\n"                      /* a << 16 */
	"	mulu.w	%d3,%d2\n"
	"	add.l	%d2,%d0\n"
	"	lsr.l	#8,%d0\n"
	"	eor.w	%d6,%d0\n"
	"	move.w	%d0,(%a0)+\n"
	"	add.l	%d4,%d3\n"
	"	dbra	%d5,1b\n"
	"	bra.s	3f\n"
	"2:	swap	%d0\n"
	"	neg.w	%d2\n"
	"	mulu.w	%d3,%d2\n"
	"	sub.l	%d2,%d0\n"
	"	lsr.l	#8,%d0\n"
	"	eor.w	%d6,%d0\n"
	"	move.w	%d0,(%a0)+\n"
	"	add.l	%d4,%d3\n"
	"	dbra	%d5,1b\n"
	"3:	move.l	%d3,%d0\n"
	"	movem.l	(%sp)+,%d2-%d6\n"
	"	rts\n"
	"	.text\n");
_Static_assert(SPEECH_BUF <= 32768, "speech_make's place in the buffer is a word");

static void speech_fill(int c)
{
	uint32_t room = (SRING - sound_queued(c)) & ~15u;
	if (room == 0)
		return;
	speech_read();
	uint8_t *ring = (uint8_t *) sound_rings[c];
	int16_t block[16];
	uint32_t done = 0;
	int ended = 0;
	while (done + 16 <= room) {
		uint8_t *to = ring + 2 * ((sch[c].wr + done) & (SRING - 1));
		/* a whole block the buffer holds: straight into the ring (a block does not run over
		 * its end), and each 256 samples (16 ms) said to the DSP as they are made, not all at
		 * the end: a ring near empty plays on while the rest of it is filled */
		if (sp.have >= 2 && sp.pos + 15 * sp.step < (sp.have - 1) << 16) {
			sp.pos = speech_make((int16_t *) to, sp.buf, sp.pos, sp.step, 16);
			done += 16;
			if ((done & 255) == 0)
				SOUND_CHANNEL[c * S_LONGS + S_WR] = (uint16_t) (sch[c].wr + done);
			continue;
		}
		uint32_t mark = sp.pos;
		int k = 0;
		for (; k < 16; k++) {
			uint32_t i = sp.pos >> 16;
			if (i + 1 >= sp.have) {
				ended = sp.at >= sp.end;    /* (else more to read in: not yet) */
				break;
			}
			int a = sp.buf[i] - 128, b = sp.buf[i + 1] - 128, f = (int) (sp.pos & 0xffff);
			block[k] = (int16_t) ((a << 8) + (((b - a) * f) >> 8));
			sp.pos += sp.step;
		}
		if (k < 16 && !ended) {
			sp.pos = mark;      /* (the block not whole: again when there is more) */
			/* more of it read in now, if it may be, and on: a top-up was no more than the
			 * buffer's 512 bytes, 53 ms of the ring's 128 */
			uint32_t at = sp.at;
			speech_read();
			if (sp.at != at)
				continue;
			break;
		}
		for (; k < 16; k++)
			block[k] = 0;
		memcpy(to, block, sizeof block);
		done += 16;
		if (ended)
			break;
	}
	if (done != 0) {
		sch[c].wr = (uint16_t) (sch[c].wr + done);
		SOUND_CHANNEL[c * S_LONGS + S_WR] = sch[c].wr;
	}
	if (ended) {
		sch[c].left = 0;
		sp.c = -1;
		return;
	}
	/* (left: about how much is to come, for eb_sound's choosing) */
	sch[c].left = 1 + (uint32_t) (((uint64_t) (sp.end - sp.at + sp.have) << 16) / (sp.step ? sp.step : 1));
}

/* channel c's ring filled from its sound as far as there is room, in blocks of 16 (the last
 * one's rest silent) */
static void sound_fill(int c)
{
	if (c == sp.c && sch[c].seq == sp.seq) {
		speech_fill(c);
		return;
	}
	uint32_t room = SRING - sound_queued(c);
	/* (one that goes round has always more: all the room there is) */
	uint32_t n = sch[c].round != NULL ? room & ~15u : (sch[c].left + 15) & ~15u;
	if (n > room)
		n = room & ~15u;
	if (n == 0)
		return;
	if (room == SRING && sch[c].wr != 0)
		sound_dry++;
	uint8_t *ring = (uint8_t *) sound_rings[c];
	uint32_t at = sch[c].wr & (SRING - 1);
	/* (copied whole, as memcpy does it: a sample at a time, the intro's from the cartridge
	 * cost the intro a second by its end) */
	for (uint32_t done = 0; done < n;) {
		uint32_t to_end = SRING - ((at + done) & (SRING - 1)), part = n - done;
		if (part > to_end)
			part = to_end;
		uint8_t *dst = ring + 2 * ((at + done) & (SRING - 1));
		uint32_t have = sch[c].left < part ? sch[c].left : part;
		memcpy(dst, sch[c].from, 2 * have);
		sch[c].from += 2 * have;
		sch[c].left -= have;
		if (sch[c].left == 0 && sch[c].round != NULL) {
			sch[c].from = sch[c].round;     /* round: on from there, with no gap */
			sch[c].left = sch[c].round_n;
			part = have;
		} else
			memset(dst + 2 * have, 0, 2 * (part - have));
		done += part;
	}
	sch[c].wr = (uint16_t) (sch[c].wr + n);
	SOUND_CHANNEL[c * S_LONGS + S_WR] = sch[c].wr;
}

void eb_sound_service(void)
{
	sound_lock++;
	for (int c = 0; c < SOUND_CHANNELS; c++)
		if (sch[c].left != 0)
			sound_fill(c);
	sound_lock--;
}

/* In the blank's interrupt: the same, but for the speech (its samples are made from the
 * GameDrive's memory, which is not to be read from here), nor a sound that lies in that memory
 * while the card's data is still being written to it behind the intro. */
static void sound_vbl(void)
{
#ifndef ENGINE_NO_SOUND_VBL
	if (sound_lock)
		return;
	for (int c = 0; c < SOUND_CHANNELS; c++) {
		/* a volume changed (eb_sound_volume) one step a blank: a step of a few at once is
		 * heard in a steady sound */
		if (sch[c].vl != sch[c].to_vl) {
			sch[c].vl = (uint8_t) (sch[c].vl + (sch[c].vl < sch[c].to_vl ? 1 : -1));
			SOUND_CHANNEL[c * S_LONGS + S_VL] = sch[c].vl;
		}
		if (sch[c].vr != sch[c].to_vr) {
			sch[c].vr = (uint8_t) (sch[c].vr + (sch[c].vr < sch[c].to_vr ? 1 : -1));
			SOUND_CHANNEL[c * S_LONGS + S_VR] = sch[c].vr;
		}
		if (sch[c].left != 0 && !(c == sp.c && sch[c].seq == sp.seq)
			&& !(bg_todo && (uint32_t) sch[c].from >= 0x800000))
			sound_fill(c);
	}
#endif
}

int eb_sound(const uint8_t *samples, uint32_t n, int volume, int pan)
{
	int c = 0;

	sound_lock++;
	uint32_t least = 0xffffffff;

	/* a free channel, else the one nearest its end (one that goes round has none: the last) */
	for (int k = 0; k < SOUND_CHANNELS; k++) {
		uint32_t left = sch[k].round != NULL ? 0x7fffffff : sch[k].left + sound_queued(k);
		if (left < least) {
			least = left;
			c = k;
		}
	}
	if (c == sp.c)
		sp.c = -1;              /* (the speech's channel taken) */
	volatile uint32_t *ch = &SOUND_CHANNEL[c * S_LONGS];
	/* nothing written, the volumes, then the start's number: the DSP reads from the ring's
	 * start what is written from now */
	sch[c].wr = 0;
	ch[S_WR] = 0;
	sch[c].vl = sch[c].to_vl = (uint8_t) (E_SIDE(volume, 127 - pan));
	sch[c].vr = sch[c].to_vr = (uint8_t) (E_SIDE(volume, pan));
	ch[S_VL] = sch[c].vl;
	ch[S_VR] = sch[c].vr;
	sch[c].seq++;
	ch[S_SEQ] = sch[c].seq;
	sch[c].from = samples;
	sch[c].left = n;
	sch[c].round = NULL;
	sound_fill(c);
	sound_lock--;
	return c;
}

void eb_sound_loop(int c, const uint8_t *from, uint32_t n)
{
	if (c < 0 || c >= SOUND_CHANNELS || n == 0)
		return;
	sound_lock++;
	if (sch[c].left != 0 && !(c == sp.c && sch[c].seq == sp.seq)) {
		sch[c].round = from;
		sch[c].round_n = n;
	}
	sound_lock--;
}

void eb_sound_volume(int c, int volume, int pan)
{
	if (c < 0 || c >= SOUND_CHANNELS)
		return;
	/* (two bytes, each written whole: the blank's interrupt steps towards them) */
	sch[c].to_vl = (uint8_t) (E_SIDE(volume, 127 - pan));
	sch[c].to_vr = (uint8_t) (E_SIDE(volume, pan));
}

const uint8_t *eb_sound_from(int c)
{
	return c >= 0 && c < SOUND_CHANNELS && sch[c].left != 0 ? sch[c].from : NULL;
}

/* A stopped sound's last samples: what the ring holds past the blocks the DSP may be at
 * (STOP_AHEAD: it mixes 16 at a time, up to 128 ahead of what is heard), STOP_FADE of them
 * faded to nothing (8 ms) and the rest silent. Cut off at once, a sound stopped mid-wave was a
 * click: the hum of a moongate walked away from, a sound the intro hushes. */
#define STOP_AHEAD 64
#define STOP_FADE 128

void eb_sound_stop(int c)
{
	if (c < 0 || c >= SOUND_CHANNELS)
		return;
	sound_lock++;
	if (c == sp.c)
		sp.c = -1;
	sch[c].left = 0;
	sch[c].round = NULL;
	volatile uint32_t *ch = &SOUND_CHANNEL[c * S_LONGS];
	uint16_t rd = (uint16_t) ch[S_RD];
	uint32_t queued = (uint16_t) (sch[c].wr - rd);
	if ((uint16_t) ch[S_ACK] == sch[c].seq && queued >= STOP_AHEAD + STOP_FADE) {
		int16_t *ring = (int16_t *) sound_rings[c];
		uint32_t at = (uint32_t) rd + STOP_AHEAD;
		for (int16_t i = 0; i < STOP_FADE; i++) {
			int16_t *p = &ring[(at + (uint16_t) i) & (SRING - 1)], gain = (int16_t) (STOP_FADE - 1 - i);
			int32_t v = *p;
			/* (one muls.w: in C, a call to libgcc's 32-bit multiply for each of them, 4 ms in
			 * all, as long as the DSP takes to come to them) */
			__asm__ ("muls.w %1,%0" : "+d" (v) : "d" (gain));
			*p = (int16_t) (v >> 7);
		}
		/* (the rest, as far as was written: in two pieces where the ring wraps) */
		uint32_t from = (at + STOP_FADE) & (SRING - 1), n = queued - STOP_AHEAD - STOP_FADE;
		uint32_t first = n < SRING - from ? n : SRING - from;
		memset(&ring[from], 0, 2 * first);
		memset(ring, 0, 2 * (n - first));
	} else {
		/* a new start with nothing to play */
		sch[c].wr = 0;
		ch[S_WR] = 0;
		sch[c].seq++;
		ch[S_SEQ] = sch[c].seq;
	}
	sound_lock--;
}

int eb_sound_using(const uint8_t *from, uint32_t n, int stop)
{
	int using = 0;

	sound_lock++;
	for (int c = 0; c < SOUND_CHANNELS; c++)
		if (sch[c].left != 0 && sch[c].from != NULL && sch[c].from >= from && sch[c].from < from + n) {
			using++;
			if (stop)
				eb_sound_stop(c);
		}
	sound_lock--;
	return using;
}

int eb_speech(int16_t f, uint32_t at, uint32_t n, uint32_t rate, int volume)
{
	if (f >= 0 && f < FILES && files[f].rom)
		rom_need(files[f].rom - 1, at + n);
	if (f < 0 || f >= FILES || !files[f].rom || rate == 0 || n < 2)
		return -1;              /* (only from the GameDrive's memory: the card's reads would click) */
	sound_lock++;
	int c = eb_sound(NULL, 0, volume, 64);
	sp.c = c;
	sp.seq = sch[c].seq;
	sp.at = rom_files[files[f].rom - 1].start + at;
	sp.end = sp.at + n;
	sp.pos = 0;
	sp.step = (uint32_t) (((uint64_t) rate << 16) / 15980);
	sp.have = 0;
	sch[c].left = 1;
	speech_fill(c);
	sound_lock--;
	return c;
}

/* ---- the GPU: shapes_gpu.s and tiles_gpu.s, each run while the 68000 goes on ----
 *
 * Shapes are put in a list. The GPU is started on the list whenever it is idle, and the next is
 * filled meanwhile; anything that touches what it draws or reads waits for it all (gpu_finish). */

#define LIST_ENTRIES 128
struct GpuShape {
	const uint32_t *runs;
	uint8_t *pixels;
	int32_t along, across, along_min, across_min, along_max, across_max, along_step, across_step;
};
/* the GPU loads longs: aligned past the 2 bytes the 68000's compiler gives */
static struct GpuShape lists[2][LIST_ENTRIES] __attribute__((aligned(8)));
static int filling, queued, gpu_busy;
/* rows of this many pixels or more go to the blitter */
static uint32_t blit_shortest = 16;

static int gpu_loaded;

static void gpu_load(void)
{
	if (gpu_loaded)
		return;
	G_CTRL = 0;
	G_FLAGS = 0;                    /* no interrupts, register bank 0 */
	for (uint32_t i = 0; i < (uint32_t) (gpu_shapes_end - gpu_shapes + 3) / 4; i++)
		SHAPE_CODE[i] = ((const uint32_t *) gpu_shapes)[i];
	for (uint32_t i = 0; i < (uint32_t) (gpu_tiles_end - gpu_tiles + 3) / 4; i++)
		TILE_CODE[i] = ((const uint32_t *) gpu_tiles)[i];
	for (uint32_t i = 0; i < (uint32_t) (gpu_convert_end - gpu_convert + 3) / 4; i++)
		CONVERT_CODE[i] = ((const uint32_t *) gpu_convert)[i];
	for (uint32_t i = 0; i < (uint32_t) (gpu_movers_end - gpu_movers + 3) / 4; i++)
		MOVER_CODE[i] = ((const uint32_t *) gpu_movers)[i];
	for (uint32_t i = 0; i < (uint32_t) (gpu_scale_end - gpu_scale + 3) / 4; i++)
		SCALE_CODE[i] = ((const uint32_t *) gpu_scale)[i];
	for (uint32_t i = 0; i < (uint32_t) (gpu_blend_end - gpu_blend + 3) / 4; i++)
		BLEND_CODE[i] = ((const uint32_t *) gpu_blend)[i];
	gpu_loaded = 1;
}

static void gpu_wait(void)
{
	if (gpu_busy) {
#ifdef ENGINE_FAULTS
		uint32_t t0 = jag_ticks;
		while (G_CTRL & GPUGO)
			if (jag_ticks - t0 > 120) {
				char text[64];
				snprintf(text, sizeof text, "FAULT gpu stuck at pc %08lx\n", (unsigned long) REG32(0xF02110));
				DEBUG_TEXT(text);
				for (;;)
					;
			}
#elif defined ENGINE_STAGES
		if (G_CTRL & GPUGO) {
			uint32_t t0 = eb_clock();
			while (G_CTRL & GPUGO)
				;
			wait_gpu += eb_clock() - t0;
		}
#else
		while (G_CTRL & GPUGO)
			;
#endif
		gpu_busy = 0;
	}
}

static void gpu_start(uint32_t pc)
{
	G_PC = pc;
	G_CTRL = GPUGO;
	gpu_busy = 1;
}

/* The list filled so far handed to the GPU, once it is done with what it has. */
static void gpu_flush(void)
{
	if (queued == 0)
		return;
	gpu_wait();
	SHAPE_PARAMS[0] = (uint32_t) lists[filling];
	SHAPE_PARAMS[1] = (uint32_t) queued;
	SHAPE_PARAMS[2] = blit_shortest;
	gpu_start(0xF03000);
	filling ^= 1;
	queued = 0;
}

static void gpu_finish(void)
{
	gpu_flush();
	gpu_wait();
}


void eb_shape(struct ESurface *dst, const int16_t clip[4], const uint32_t *runs, int16_t x,
	int16_t y, uint8_t flipped)
{
	struct GpuShape *g;

#ifdef ENGINE_NO_FRAME_SHAPES
	if (dst->pitch == W)
		return;
#endif
	gpu_load();
	if (queued == LIST_ENTRIES)
		gpu_flush();
	g = &lists[filling][queued++];
	g->runs = runs;
	g->pixels = dst->pixels;
	if (!flipped) {
		g->along = x;
		g->across = y;
		g->along_min = clip[0];
		g->across_min = clip[1];
		g->along_max = clip[2];
		g->across_max = clip[3];
		g->along_step = 1;
		g->across_step = dst->pitch;
	} else {
		g->along = y;
		g->across = x;
		g->along_min = clip[1];
		g->across_min = clip[0];
		g->along_max = clip[3];
		g->across_max = clip[2];
		g->along_step = dst->pitch;
		g->across_step = 1;
	}
	if (!gpu_busy || !(G_CTRL & GPUGO))
		gpu_flush();
#ifdef ENGINE_SHAPES_WAIT
	gpu_finish();
#endif
}

/* Terrain (tiles_gpu.s): after the shapes asked for before it. */
static const uint8_t black_tile[64] __attribute__((aligned(8)));

void eb_tiles(struct ESurface *dst, const struct EFlat flats[E_FLAT_TYPES],
	const struct ETileChunk *chunks, int n)
{
	if (n <= 0)
		return;
	gpu_load();
	gpu_finish();
	TILE_PARAMS[0] = (uint32_t) flats;
	TILE_PARAMS[1] = dst->pitch;
	TILE_PARAMS[2] = (uint32_t) n;
	TILE_PARAMS[3] = (uint32_t) black_tile;
	for (int c = 0; c < n; c++) {
		TILE_PARAMS[4 + c * 4] = (uint32_t) chunks[c].cells;
		TILE_PARAMS[5 + c * 4] = (uint32_t) chunks[c].to;
		TILE_PARAMS[6 + c * 4] = chunks[c].across;
		TILE_PARAMS[7 + c * 4] = chunks[c].down;
	}
	gpu_start(0xF03400);
}

#ifdef ENGINE_BLEND_CHECK
static uint8_t *blend_spare;    /* (the check's: the frame neither shown nor drawn) */
#endif

/* Translucent sprites and statics (blend_gpu.s): after all asked for before; the 68000 goes on. */
int eb_blend(struct ESurface *frame, const uint32_t *runs, int16_t x, int16_t y, const uint8_t *tables,
	int16_t w, int16_t h)
{
#ifdef ENGINE_C_BLEND
	(void) frame; (void) runs; (void) x; (void) y; (void) tables; (void) w; (void) h;
	return 0;
#else
	gpu_load();
	gpu_finish();
	blit_wait();
#ifdef ENGINE_BLEND_CHECK
	/* (a test: the frame as it is copied into the buffer drawn next, which is not shown, and
	 * blended there by the 68000, a pixel at a time; compared below. A surface that is no
	 * frame, a part of the ring a translucent static is drawn in: its w by h pixels copied
	 * into the frame neither shown nor drawn, blend_spare, and blended there.) */
	uint8_t *ref = NULL;
	int whole = 0;
	for (int i = 0; i < FRAMES; i++)
		if (surfaces[i].pixels == frame->pixels) {
			ref = surfaces[(i + 1) % FRAMES].pixels;
			whole = 1;
		}
	if (ref == NULL && blend_spare != NULL && w <= W && h <= H)
		ref = blend_spare;
	if (ref != NULL) {
		if (whole)
			memcpy(ref, frame->pixels, (size_t) W * H);
		else
			for (int row = 0; row < h; row++)
				memcpy(ref + row * W, frame->pixels + (int32_t) row * frame->pitch, (size_t) w);
		const uint32_t *r = runs;
		for (uint32_t hd; (hd = *r++) != 0;) {
			int len = (int) E_RUN_LENGTH(hd), py = y + E_RUN_ACROSS(hd), fx = x + E_RUN_ALONG(hd);
			const uint8_t *px = (const uint8_t *) r;
			r += (hd & E_RUN_FILL) ? 1 : (len + 3) / 4;
			for (int i = 0; i < len; i++) {
				uint8_t c = px[(hd & E_RUN_FILL) ? 0 : i];
				if (py < 0 || py >= h || fx + i < 0 || fx + i >= w)
					continue;
				uint8_t *to = ref + py * W + fx + i;
				if (c >= 238 && c <= 254) {
					c = tables[(254 - c) * 256 + (*to == 255 ? 0 : *to)];
					if (c == 0)
						c = 255;
				}
				*to = c;
			}
		}
	}
#endif
	BLEND_PARAMS[0] = (uint32_t) runs;
	BLEND_PARAMS[1] = (uint32_t) frame->pixels;
	BLEND_PARAMS[2] = frame->pitch;
	BLEND_PARAMS[3] = (uint32_t) (int32_t) x;
	BLEND_PARAMS[4] = (uint32_t) (int32_t) y;
	BLEND_PARAMS[5] = (uint32_t) tables;
	BLEND_PARAMS[6] = (uint32_t) w;
	BLEND_PARAMS[7] = (uint32_t) h;
	gpu_start(0xF03200);
#ifdef ENGINE_BLEND_CHECK
	if (ref != NULL) {
		static uint32_t checks, bad;
		uint32_t n = 0, first = 0;
		char text[96];
		gpu_wait();
		if (whole) {
			for (uint32_t i = 0; i < (uint32_t) W * H; i++)
				if (ref[i] != frame->pixels[i] && n++ == 0)
					first = i;
		} else {
			static uint32_t parts;
			for (int row = 0; row < h; row++)
				for (int col = 0; col < w; col++)
					if (ref[row * W + col] != frame->pixels[(int32_t) row * frame->pitch + col] && n++ == 0)
						first = (uint32_t) (row * W + col);
			if ((++parts & 255) == 1) {
				snprintf(text, sizeof text, "blend check: %lu parts of the ring so far (%d by %d)\n", (unsigned long) parts, w, h);
				DEBUG_TEXT(text);
			}
		}
		checks++;
		bad += n != 0;
		if (n != 0 || (checks & 63) == 1) {
			snprintf(text, sizeof text, "blend check %lu: %lu differ (first %lu,%lu: %u for %u); %lu bad\n",
				(unsigned long) checks, (unsigned long) n, (unsigned long) (first % W),
				(unsigned long) (first / W), frame->pixels[first], ref[first], (unsigned long) bad);
			DEBUG_TEXT(text);
		}
	}
#endif
	return 1;
#endif
}

int eb_busy(void)
{
	if (queued != 0 && !(G_CTRL & GPUGO))
		gpu_flush();            /* (the GPU idle with shapes waiting: given them) */
	return (gpu_busy && (G_CTRL & GPUGO)) || !(BREG(B_CMD) & 1);
}

void eb_finish(void)
{
	gpu_finish();
	blit_wait();
	if (sp.c >= 0) {
		speech_read();          /* (a time it may: the speech read on, its ring topped up) */
		sound_fill(sp.c);
	}
}

/* The movers by the GPU (movers_gpu.s): their pictures, their order, and the list for them and
 * their fronts, then drawn (shapes_gpu.s); the 68000 goes on. ENGINE_C_MOVERS: the core does it. */
#ifndef ENGINE_C_MOVERS
#define MOVER_LIST 256
static struct GpuShape mover_list[MOVER_LIST] __attribute__((aligned(8)));
static uint32_t mover_seen[E_MOVERS * 16] __attribute__((aligned(8)));
#endif

int eb_movers(struct ESurface *frame, const struct EMoverDraw *list, int n, int16_t vx,
	int16_t vy, const void *const *shapes)
{
#ifdef ENGINE_C_MOVERS
	(void) frame; (void) list; (void) n; (void) vx; (void) vy; (void) shapes;
	return 0;
#else
	gpu_load();
	gpu_finish();
	MOVER_PARAMS[0] = (uint32_t) list;
	MOVER_PARAMS[1] = (uint32_t) n;
	MOVER_PARAMS[2] = (uint32_t) shapes;
	MOVER_PARAMS[3] = (uint32_t) (int32_t) vx;
	MOVER_PARAMS[4] = (uint32_t) (int32_t) vy;
	MOVER_PARAMS[5] = (uint32_t) frame->pixels;
	MOVER_PARAMS[6] = frame->pitch;
	MOVER_PARAMS[7] = (uint32_t) mover_list;
	MOVER_PARAMS[8] = MOVER_LIST;
	MOVER_PARAMS[9] = (uint32_t) mover_seen;
	MOVER_PARAMS[10] = blit_shortest;
	gpu_start((uint32_t) MOVER_CODE);
	return 1;
#endif
}

/* A shape converted by the GPU (convert_gpu.s), waited for: what is drawn next may use it. Built
 * with ENGINE_CHECK_CONVERT, the core's C does each again and a difference is logged. */
uint32_t eb_convert(const uint8_t *raw, uint32_t size, uint8_t *out, uint32_t room)
{
	static uint32_t dummy[2] __attribute__((aligned(8)));
	uint32_t made;

	gpu_load();
	gpu_finish();
	CONVERT_PARAMS[0] = (uint32_t) raw;
	CONVERT_PARAMS[1] = (uint32_t) (out != NULL ? out : (uint8_t *) dummy);
	CONVERT_PARAMS[2] = out != NULL ? 0xFFFFFFFFUL : 0;
	CONVERT_PARAMS[3] = 0;
	/* (measuring, the offsets are masked to 0: never past it) */
	CONVERT_PARAMS[4] = out != NULL && room > E_CONVERT_SLACK ? room - E_CONVERT_SLACK : 0;
	gpu_start(0xF03500);
	gpu_wait();
	made = CONVERT_PARAMS[3];
#ifdef ENGINE_CHECK_CONVERT
	static int checked, differ;
	if (out != NULL && checked < 24) {
		uint32_t gpu_sum = 0, c_sum = 0, again;
		char text[96];
		for (uint32_t i = 0; out != NULL && i < made; i++)
			gpu_sum = gpu_sum * 31 + out[i];
		again = e_convert_shape(raw, size, out, room);
		for (uint32_t i = 0; out != NULL && i < again; i++)
			c_sum = c_sum * 31 + out[i];
		if (again != made || gpu_sum != c_sum) {
			snprintf(text, sizeof text, "convert differs: size %lu gpu %lu c %lu\n",
				(unsigned long) size, (unsigned long) made, (unsigned long) again);
			DEBUG_TEXT(text);
			differ++;
		}
		if (++checked == 24) {
			snprintf(text, sizeof text, "convert check: %d of 24 differ\n", differ);
			DEBUG_TEXT(text);
		}
	}
#else
	(void) size;
#endif
	return made;
}

/* The clock: half-lines, from the blanks counted and the vertical count since the last one (the
 * blank's interrupt comes at VC = vc_irq; a field is vc_period half-lines, measured). Kept from
 * going back where the count has passed vc_irq but the interrupt has not yet been taken. */
static uint16_t vc_period = 525, vc_irq;

uint32_t eb_clock(void)
{
	static uint32_t last;
	uint32_t t, now;
	int phase;

	do {
		t = jag_ticks;
		phase = (int) (REG16(VC) & 0x7FF) - vc_irq;
	} while (t != jag_ticks);
	if (phase < 0)
		phase += vc_period;
	/* t * vc_period in two mulu.w (in C, a call to libgcc's 32-bit multiply) */
	uint32_t lo = (uint16_t) t, hi = (uint16_t) (t >> 16);
	__asm__ ("mulu.w %1,%0" : "+d" (lo) : "d" (vc_period));
	__asm__ ("mulu.w %1,%0" : "+d" (hi) : "d" (vc_period));
	now = lo + (hi << 16) + (uint32_t) phase;
	if (now < last)
		now = last;
	last = now;
	return now;
}

/* Clock units in tenths of a blank, for the log. */
static unsigned long tenths(uint32_t units)
{
	return (unsigned long) ((uint64_t) units * 10 / vc_period);
}

/* ---- video: the bitmap object, shown from one frame while the other is drawn ---- */

static void branch(uint32_t *object, uint32_t link, uint16_t ypos, uint32_t condition)
{
	object[0] = link >> 11;
	object[1] = link << 21 | condition << 14 | (uint32_t) ypos << 3 | 3;
}

/* Bitmap object k of n (8-bit pixels, pitch phrases a row; trans: colour 0 clear), at its place
 * in object_list (linked to the next, the last to the stop), made into o. */
static void bitmap(uint32_t *o, int k, int n, const uint8_t *data, uint16_t x, uint16_t y,
	uint16_t w, uint16_t h, uint16_t pitch, int trans)
{
	uint32_t link = (uint32_t) &object_list[k + 1 < n ? 4 + (k + 1) * 4 : STOP_AT];
	uint32_t iwidth = (uint32_t) w / 8, dwidth = (uint32_t) pitch / 8;

	o[0] = (uint32_t) data << 8 | link >> 11;
	o[1] = link << 21 | (uint32_t) h << 14 | (uint32_t) y << 3;
	o[2] = iwidth >> 4 | (trans ? 1UL << 15 : 0);
	o[3] = iwidth << 28 | dwidth << 18 | 1UL << 15 | 3UL << 12 | x;
}

/* The objects for a frame: the ring's window in up to four pieces where it wraps, then pixels
 * over it, 0 clear; or pixels alone (the window copied in). Into one of obj_lists. */
static uint8_t jolt;            /* an earthquake's: the next frame shown 8 lines (16 half-lines) down */
static uint32_t *make_list(const uint8_t *pixels)
{
	uint32_t *l = obj_lists[list_next];
	uint16_t y0 = (uint16_t) (obj_y + (jolt ? 16 : 0));

	jolt = 0;
	struct { const uint8_t *data; uint16_t x, y, w, h, pitch; } piece[OBJECTS];
	int n = 0;

	if (view_ring != NULL) {
		const struct ESurface *r = view_ring;
		uint16_t w1 = (uint16_t) (r->w - view_sx < W ? r->w - view_sx : W);
		uint16_t h1 = (uint16_t) (r->h - view_sy < H ? r->h - view_sy : H);
		for (int py = 0; py < 2; py++)
			for (int px = 0; px < 2; px++) {
				uint16_t w = px ? (uint16_t) (W - w1) : w1, h = py ? (uint16_t) (H - h1) : h1;
				if (w == 0 || h == 0)
					continue;
				piece[n].data = r->pixels + (py ? 0 : view_sy) * r->pitch + (px ? 0 : view_sx);
				piece[n].x = (uint16_t) (obj_x + (px ? w1 : 0));
				piece[n].y = (uint16_t) (y0 + (py ? h1 * 2 : 0));
				piece[n].w = w;
				piece[n].h = h;
				piece[n].pitch = r->pitch;
				n++;
			}
	}
	piece[n].data = pixels;
	piece[n].x = obj_x;
	piece[n].y = y0;
	piece[n].w = W;
	piece[n].h = H;
	piece[n].pitch = W;
	n++;
	l[0] = (uint32_t) n * 4;
	for (int k = 0; k < n; k++)
		bitmap(&l[1 + k * 4], k, n, piece[k].data, piece[k].x, piece[k].y, piece[k].w,
			piece[k].h, piece[k].pitch, view_ring != NULL && k == n - 1);
	list_next ^= 1;
	return l;
}

/* From the next vertical blank on, the frame's objects are shown. With three frames, the ones
 * given last time have to have been put up first (a blank since): then the frame given before
 * them is no longer shown, and is the next to be drawn. With two, waits for the blank. */
static uint32_t shown_tick;

#ifdef ENGINE_STAGES
/* (for tests: a frame's parts' times, eb_clock's units, and the longest frame's) */
static uint32_t part[4], part_keep[4], part_at, part_from, part_long;
static void part_mark(int k)
{
	uint32_t now = eb_clock();
	part[k] = now - part_at;
	part_at = now;
}
#endif
#ifdef ENGINE_STAGES
/* The DSP's state as colour 0 (the cells' colour), looked at each 32 calls. */
static void stage_status(void)
	{
		/* the main loop's turns, as the bars' top row (white the 1s), drawn into every frame */
		static uint16_t turns;
		/* the background: the DSP's state (red its loop not going, magenta its samples not
		 * taken by the I2S interrupt, green both going) */
		static uint32_t blocks, isrs, pinged;
		if ((++turns & 31) == 0) {
			uint32_t b = MCTL[M_BLOCKS], i = MCTL[M_ISRS], pong = MCTL[M_PONG];
			uint16_t c = b != blocks ? (i != isrs ? 0x003F : 0xFFC0) : (i != isrs ? 0xF810 : 0xF800);
			/* the ping: written now, read back (blue if not there), and the last one answered
			 * by the DSP (white if not) */
			if (pinged && pong != pinged)
				c = 0xFFFF;
			pinged = 0x5A000000 | turns;
			MCTL[M_PING] = pinged;
			if (MCTL[M_PING] != pinged)
				c = 0x07C0;
			((volatile uint16_t *) 0xF00400)[0] = c;
			blocks = b;
			isrs = i;
		}
	}

/* The DSP's state in the corner and as rows of 12 cells, into a frame. */
static void stage_cells(uint8_t *pixels)
{
	/* the DSP's state (colour 0, set above) as a square in the corner */
	for (int sy = H - 40; sy < H - 16; sy++)
		for (int sx = W - 64; sx < W - 36; sx++)
			pixels[sy * W + sx] = 0;
	{
		/* rows of 12 cells, the highest bit leftmost (the square's colour a 1, black a 0), over
		 * the last second: the frames, the longest frame (tenths of a blank), and in it: the
		 * card's reads, their bytes /256, the seeks' time and the reads' (tenths of a blank) */
		static uint32_t at, frames_n;
		static uint32_t rows[6];
		frames_n++;
		if (jag_ticks - at >= 60) {
			rows[0] = frames_n;
			rows[1] = (uint32_t) tenths(part_long);
			rows[2] = part_keep[0];
			rows[3] = part_keep[1] >> 8;
			rows[4] = (uint32_t) tenths(part_keep[2]);
			rows[5] = (uint32_t) tenths(part_keep[3]);
#ifdef ENGINE_STAGES_FILES
			/* (for the emulator: the shapes loaded, then files 0-3's reads, over the second) */
			{
				static uint32_t was_loads;
				extern uint32_t e_used_shapes, e_used_bytes;
				void e_used_reset(void);
				rows[1] = e_stats.shape_loads - was_loads;
				was_loads = e_stats.shape_loads;
				rows[2] = e_used_shapes;
				rows[3] = e_used_bytes >> 10;
				rows[4] = e_stats.shape_bytes >> 10;
				rows[5] = 0;
				e_used_reset();
			}
#endif
			frames_n = 0;
			part_long = 0;
			at = jag_ticks;
		}
		for (int r = 0; r < 6; r++)
			if (rows[r] > 0xFFF)
				rows[r] = 0xFFF;  /* (all lit: more) */
		for (int r = 0; r < 6; r++)
			for (int k = 0; k < 12; k++)
				for (int sy = H - 124 + r * 18; sy < H - 112 + r * 18; sy++)
					for (int sx = 24 + k * 18; sx < 38 + k * 18; sx++)
						pixels[sy * W + sx] = rows[r] & (0x800 >> k) ? 0 : 255;
	}
}
#endif

static void show(const uint8_t *pixels)
{
	uint32_t *l = make_list(pixels);
#if FRAMES == 3
	while (jag_ticks == shown_tick)
		;
	jag_vbl_list = l;
	shown_tick = jag_ticks;
#else
	uint32_t ticks = jag_ticks;

	jag_vbl_list = l;
	while (jag_ticks == ticks)
		;
#endif
}

/* The ring's window copied into the frame by the blitter; or, built with ENGINE_LAYERS, shown by
 * the object processor itself, the frame a layer over it. Not copying saves 0.2 blanks a frame,
 * but on the timing core the 68000 then runs the movers some 20% slower (the object processor
 * reading the ring's pieces and the layer, line by line), and the layered frames come out
 * slower where movers are in view. */
int eb_view(struct ESurface *frame, const struct ESurface *ring, int16_t sx, int16_t sy)
{
#ifdef ENGINE_LAYERS
	(void) frame;
	view_ring = ring;
	view_sx = sx;
	view_sy = sy;
	return 0;
#else
	view_ring = NULL;
	e_copy_view(frame, ring, sx, sy);
	return 1;
#endif
}

void eb_clear(struct ESurface *dst, int16_t x, int16_t y, int16_t w, int16_t h)
{
	if (w <= 0 || h <= 0)
		return;
	gpu_finish();
	blit_wait();
	BREG(A1_BASE) = (uint32_t) dst->pixels;
	BREG(A1_FLAGS) = PIXEL8 | width_code(dst->pitch) | XADDPHR;
	BREG(A1_CLIP) = 0;
	BREG(A1_PIXEL) = (uint32_t) y << 16 | (uint16_t) x;
	BREG(A1_STEP) = 1UL << 16 | (uint16_t) -w;
	BREG(B_PATD) = 0;
	BREG(B_PATD + 4) = 0;
	BREG(B_COUNT) = (uint32_t) h << 16 | (uint16_t) w;
	BREG(B_CMD) = PATDSEL | UPDA1;
	/* not waited for, as eb_copy */
}

void eb_fill(struct ESurface *dst, int16_t x, int16_t y, int16_t w, int16_t h, uint8_t c)
{
	uint32_t pattern = c * 0x01010101UL;

	if (w <= 0 || h <= 0)
		return;
	gpu_finish();
	blit_wait();
	/* a pixel at a time: x need not be a phrase's */
	BREG(A1_BASE) = (uint32_t) dst->pixels;
	BREG(A1_FLAGS) = PIXEL8 | width_code(dst->pitch) | XADDPIX;
	BREG(A1_CLIP) = 0;
	BREG(A1_PIXEL) = (uint32_t) y << 16 | (uint16_t) x;
	BREG(A1_STEP) = 1UL << 16 | (uint16_t) -w;
	BREG(B_PATD) = pattern;
	BREG(B_PATD + 4) = pattern;
	BREG(B_COUNT) = (uint32_t) h << 16 | (uint16_t) w;
	BREG(B_CMD) = PATDSEL | UPDA1;
}

static void video_init(void)
{
	int ntsc = (REG16(CONFIG) & 0x10) != 0;
	uint16_t width = ntsc ? 1409 : 1381, hmid = ntsc ? 823 : 843;
	uint16_t height = ntsc ? 241 : 287, vmid = ntsc ? 266 : 322;
	uint16_t hde = (uint16_t) ((width / 2 - 1) | 0x400), hdb = (uint16_t) (hmid - width / 2 + 4);
	uint16_t vdb = (uint16_t) (vmid - height), vde = (uint16_t) (vmid + height);
	uint32_t stop = (uint32_t) &object_list[STOP_AT];

	obj_y = (uint16_t) ((height - H + vdb) & ~1);
	obj_x = (uint16_t) ((width / 4 - W) / 2);
	REG16(HDB1) = hdb;
	REG16(HDB2) = hdb;
	REG16(HDE) = hde;
	REG16(VDB) = vdb;
	REG16(VDE) = 0xFFFF;
	REG32(BORD1) = 0;
	REG16(BG) = 0;
	branch(&object_list[0], stop, vde, 2);
	branch(&object_list[2], stop, vdb, 1);
	object_list[STOP_AT] = 0;
	object_list[STOP_AT + 1] = 4 | 8;
	/* to start, frame 0 alone */
	uint32_t *l = make_list(frames[0]);
	memcpy(&object_list[4], &l[1], l[0] * 4);
	jag_vbl_live = &object_list[4];
	jag_vbl_list = l;
	volatile uint32_t *level0 = (volatile uint32_t *) LEVEL0;
	__asm__ ("" : "+a" (level0));
	*level0 = (uint32_t) jag_vbl;
	REG16(VI) = vde | 1;
	vc_irq = vde | 1;
	REG16(INT1) = 1;
	REG16(VMODE) = 0;
	REG32(OLP) = (uint32_t) object_list << 16 | (uint32_t) object_list >> 16;
	REG16(VMODE) = 0x6C7;                        /* RGB16 CLUT, 320 wide, on */
	__asm__ volatile ("andi.w #0xF8FF, %%sr" ::: "cc");
	/* a field's length in half-lines: the highest count seen between two blanks */
	uint32_t t = jag_ticks;
	uint16_t top = 0;
	while (jag_ticks == t)
		;
	t = jag_ticks;
	while (jag_ticks == t) {
		uint16_t vc = REG16(VC) & 0x7FF;
		if (vc > top)
			top = vc;
	}
	vc_period = (uint16_t) (top + 1);
}

/* The palette's cycling colours (224-254) turned on, a quarter second gone, while the world runs
 * (the original's: as game time goes); only those set. */
static void cycle_palette(void)
{
	static uint32_t cycled_at;
	volatile uint16_t *clut = (volatile uint16_t *) CLUT;

	static uint32_t light_seen;
	if (e_palette_changes() != light_seen) {
		/* (the light changed it: day, dusk, night, a light: all its colours) */
		light_seen = e_palette_changes();
		const uint8_t *all = e_palette();
		for (int i = 0; i < 256; i++, all += 3)
			clut[i] = (uint16_t) ((all[0] & 0x3e) << 10 | (all[2] & 0x3e) << 5 | (all[1] & 0x3f));
	}
	if (jag_ticks - cycled_at < 15)
		return;
	cycled_at = jag_ticks;
	const uint8_t *rgb = e_palette_cycle() + 224 * 3;
	for (int i = 224; i <= 254; i++, rgb += 3)
		clut[i] = (uint16_t) ((rgb[0] & 0x3e) << 10 | (rgb[2] & 0x3e) << 5 | (rgb[1] & 0x3f));
}

static void set_palette(const uint8_t *rgb)
{
	volatile uint16_t *clut = (volatile uint16_t *) CLUT;

	for (int i = 0; i < 256; i++, rgb += 3)
		clut[i] = (uint16_t) ((rgb[0] & 0x3e) << 10 | (rgb[2] & 0x3e) << 5 | (rgb[1] & 0x3f));
#ifdef ENGINE_SOUND_PROBE
	clut[254] = 0xFFFF;             /* (the probe's bars: white on dark red) */
	clut[253] = 0x8000;
#endif
}

#ifdef ENGINE_SOUND_PROBE
/* (a console test) the DSP's sound, as bars at the top of each intro and menu frame, a second's
 * worth each: the music's samples the interrupt found not made (1 a pixel), the synth's blocks
 * made (16 samples each: full width 16000 samples), the interrupts taken (full width 16000) */
static uint32_t probe_bad;
static uint8_t probe_checked;
static void probe_bars(uint8_t *pixels)
{
	static uint32_t at, shorts, blocks, isrs, d_short, d_block, d_isr;
	if (jag_ticks - at >= 60) {
		uint32_t s = MCTL[M_SHORT], b = MCTL[M_BLOCKS], i = MCTL[M_ISRS];
		if (at != 0) {
			d_short = s - shorts;
			d_block = b - blocks;
			d_isr = i - isrs;
		}
		shorts = s;
		blocks = b;
		isrs = i;
		at = jag_ticks;
	}
	uint32_t len[3] = { d_short, d_block * 16 * (W - 20) / 16000, d_isr * (W - 20) / 16000 };
	for (int r = 0; r < 3; r++) {
		uint32_t n = len[r] < (uint32_t) (W - 20) ? len[r] : (uint32_t) (W - 20);
		for (int y = 24 + r * 8; y < 29 + r * 8; y++) {
			memset(pixels + y * W + 10, 253, W - 20);
			memset(pixels + y * W + 10, 254, n);
		}
	}
	/* the fourth: the music's part checked whole (a stub), and 8 pixels for each 4K piece of it
	 * not as the card's; none when it was not checked */
	if (probe_checked) {
		uint32_t n = 4 + probe_bad * 8 < (uint32_t) (W - 20) ? 4 + probe_bad * 8 : (uint32_t) (W - 20);
		for (int y = 48; y < 53; y++) {
			memset(pixels + y * W + 10, 253, W - 20);
			memset(pixels + y * W + 10, 254, n);
		}
	}
}
#define PROBE_BARS(p) probe_bars(p)
#else
#define PROBE_BARS(p) ((void) 0)
#endif

/* ---- the pad: directions only (jagwrestle's layout: U D L R at bits 20-23) ---- */

/* The pad's directions (bits 20-23: up, down, left, right) and A (bit 29), as the port's
 * platform/jaguar/input.c has them. */
#define PAD_A (1UL << 29)
#define PAD_B (1UL << 25)
#define PAD_C (1UL << 26)
#define PAD_OPTION (1UL << 27)
#define PAD_PAUSE (1UL << 28)
/* the mouse's buttons (port 2: an ST or Amiga mouse on its adapter, JOYBUTS bits 3 and 2, in
 * every row: the adapter heeds none) */
#define MOUSE_LEFT (1UL << 30)
#define MOUSE_RIGHT (1UL << 31)
static uint32_t pad_read(void)
{
	JOY_WRITE = 0x81FE;
	uint32_t v = JOY_READ;
	JOY_WRITE = 0x81FD;         /* the row with B (and keys 1 4 7 *) */
	uint32_t w = JOY_READ;
	JOY_WRITE = 0x81FB;         /* C (0 8 5 2) */
	uint32_t c = JOY_READ;
	JOY_WRITE = 0x81F7;         /* Option (# 9 6 3) */
	uint32_t o = JOY_READ;
	JOY_WRITE = 0x81FE;
	return (~(v >> 4) & 0x00F00000UL) | (v & 2 ? 0 : PAD_A) | (w & 2 ? 0 : PAD_B) | (v & 1 ? 0 : PAD_PAUSE)
		| (c & 2 ? 0 : PAD_C) | (o & 2 ? 0 : PAD_OPTION) | (v & 8 ? 0 : MOUSE_LEFT) | (v & 4 ? 0 : MOUSE_RIGHT);
}

/* The keypad, port 1's other three rows (bits 24-27 of each: * 7 4 1, 0 8 5 2, # 9 6 3): bit d
 * for digit d, KEY_STAR, KEY_HASH. */
#define KEY_STAR (1u << 10)
#define KEY_HASH (1u << 11)
static uint32_t keypad_read(void)
{
	static const uint16_t rows[3] = { 0x81FD, 0x81FB, 0x81F7 };
	static const uint16_t keys[3][4] = {
		{ KEY_STAR, 1u << 7, 1u << 4, 1u << 1 },
		{ 1u << 0, 1u << 8, 1u << 5, 1u << 2 },
		{ KEY_HASH, 1u << 9, 1u << 6, 1u << 3 },
	};
	uint32_t got = 0;

	for (int r = 0; r < 3; r++) {
		JOY_WRITE = rows[r];
		uint32_t v = JOY_READ;
		for (int b = 0; b < 4; b++)
			if (!(v & 1UL << (24 + b)))
				got |= keys[r][b];
	}
	JOY_WRITE = 0x81FE;
	return got;
}

/* The pad read each blank (the VBL hook), its presses gathered: a press shorter than a slow
 * frame is not lost, and the rows are only ever selected here (no read cut in two). */
extern void (*jag_vbl_hook)(void);
static volatile uint32_t vbl_held, vbl_pressed, vbl_keys, vbl_typed;
static volatile uint32_t vbl_ways;      /* the pad's ways pressed since the walk's tick took them */

/* The cell of the screen the one the view follows is in: its middle, but within half a view of
 * the map's edge, where the view stops (e_set_view) and it stands off the middle. Where the
 * hand and the pointer take the avatar's feet to be. */
static int16_t mid_x = E_VIEW_CELLS_X / 2, mid_y = E_VIEW_CELLS_Y / 2;

/* The hand moved by the pad each blank (in its interrupt: as fast whatever a frame takes; a tap
 * a pixel): quarter pixels a blank 4 (its first fifth of a second), then 6, 10, at most 16 (from a
 * second); near the avatar (40 pixels of its feet) never over 4, and 2 for its first 0.3 s, so
 * small things among many are picked; a press's first blank a whole pixel. Not on the how-many
 * slider (its keys the pad's then). */
static int16_t ax, ay;           /* the avatar's cell, its level, its facing */
static uint8_t az, walk_dir;

static void hand_vbl(uint32_t h)
{
	static int held, fx, fy;
	int dx = (h & (1UL << 23) ? 1 : 0) - (h & (1UL << 22) ? 1 : 0);
	int dy = (h & (1UL << 21) ? 1 : 0) - (h & (1UL << 20) ? 1 : 0);

	if (!e_hand_active() || e_hand_sliding() || (dx == 0 && dy == 0)) {
		held = fx = fy = 0;
		return;
	}
	int16_t px, py;
	e_hand_where(&px, &py);
	int feet_x = mid_x * 8 + 3 - az * 4, feet_y = mid_y * 8 + 3 - az * 4;
	int near = px - feet_x < 40 && feet_x - px < 40 && py - feet_y < 40 && feet_y - py < 40;
	int q = held < 12 ? 4 : held < 30 ? 6 : held < 60 ? 10 : 16;
	if (near)
		q = held < 18 ? 2 : 4;
	if (held == 0)
		q = 4;              /* (the first blank: a pixel) */
	held++;
	fx += dx * q;
	fy += dy * q;
	int mx = fx / 4, my = fy / 4;
	fx -= mx * 4;
	fy -= my * 4;
	if (mx || my)
		e_hand_move(mx, my);
}

/* The mouse (port 2, on the adapter sold for the ST's and the Amiga's): its counts across and
 * down, kept by the DSP's interrupt (sound_dsp.s, MOUSE: 4000 looks a second, its lines
 * wanting over 1000), taken each blank; the hand moved by them a pixel a count, or, the hand shut, asked
 * open (mouse_moved, for the frame's code). No mouse, nothing moves: the lines stay put. */
#define MOUSE_COUNTS ((volatile int32_t *) 0xF1CF00)
#define MOUSE_SX 1              /* (each axis's way, as the console shows it) */
#define MOUSE_SY (-1)
static volatile uint8_t mouse_moved;

static void mouse_vbl(void)
{
	static int32_t last_x, last_y;
	static uint8_t seen;
	int32_t x = MOUSE_COUNTS[0], y = MOUSE_COUNTS[1];
	int dx = (int) (x - last_x) * MOUSE_SX, dy = (int) (y - last_y) * MOUSE_SY;

	last_x = x;
	last_y = y;
	if (!seen) {                /* (the first: where the counts started) */
		seen = 1;
		return;
	}
	if (dx == 0 && dy == 0)
		return;
	if (e_hand_active() && !e_hand_sliding())
		e_hand_move(dx, dy);
	else
		mouse_moved = 1;
}

static void pad_vbl(void)
{
	uint32_t h = pad_read(), k = keypad_read();

	hand_vbl(h);
	mouse_vbl();
	sound_vbl();

	vbl_pressed |= h & ~vbl_held;
	vbl_ways |= h & ~vbl_held & 0xF00000UL;
	vbl_held = h;
	vbl_typed |= k & ~vbl_keys;
	vbl_keys = k;
}

static uint32_t pad(void)
{
	return vbl_held;
}

/* The presses gathered since last taken (cleared in one instruction: a blank may come between). */
static uint32_t pad_take(volatile uint32_t *gathered)
{
	uint32_t got = *gathered;
	__asm__ volatile ("and.l %1,%0" : "+m" (*gathered) : "d" (~got));
	return got;
}


#ifdef ENGINE_BENCH_SHAPES
/* Timings logged at the start: the walker's shape (721) converted, and a frame of it drawn 200
 * times, waiting each time, with the blitter given rows from various lengths. */
static uint8_t bench_raw[65536] __attribute__((aligned(8)));

static void bench_shapes(void)
{
	static const int16_t clip[4] = { 0, 0, W - 1, H - 1 };
	static const uint32_t shortest[] = { 8, 16, 24, 32, 1000 };
	uint8_t entry[8];
	char text[160];
	int16_t f = plat_file_open("U7/STATIC/SHAPES.VGA", PLAT_FILE_READ);
	uint32_t at, size, t0, t[2], made = 0, tm, tw;
	const uint32_t *runs = e_frame_runs(721, 0);
	uint8_t *out;

	plat_file_seek(f, 0x80 + 721 * 8, PLAT_SEEK_SET);
	plat_file_read(f, entry, 8);
	at = entry[0] | entry[1] << 8 | (uint32_t) entry[2] << 16 | (uint32_t) entry[3] << 24;
	size = entry[4] | entry[5] << 8 | (uint32_t) entry[6] << 16;
	if (runs == NULL || size > sizeof bench_raw / 2) {
		plat_file_close(f);
		return;
	}
	plat_file_seek(f, (int32_t) at, PLAT_SEEK_SET);
	plat_file_read(f, bench_raw, (int32_t) size);
	plat_file_close(f);
	out = bench_raw + ((size + 15) & ~15u);
	t0 = jag_ticks;
	for (int i = 0; i < 4; i++)
		made = eb_convert(bench_raw, size, NULL, 0);
	tm = jag_ticks - t0;
	t0 = jag_ticks;
	for (int i = 0; i < 4; i++)
		eb_convert(bench_raw, size, out, (uint32_t) (bench_raw + sizeof bench_raw - out));
	tw = jag_ticks - t0;
	snprintf(text, sizeof text, "bench: shape 721, %lu bytes to %lu; blanks for 4: measured %lu, "
		"written %lu\n", (unsigned long) size, (unsigned long) made, (unsigned long) tm,
		(unsigned long) tw);
	DEBUG_TEXT(text);
	for (int k = 0; k < 5; k++) {
		blit_shortest = shortest[k];
		for (int flip = 0; flip < 2; flip++) {
			t0 = jag_ticks;
			for (int i = 0; i < 200; i++) {
				eb_shape(&surfaces[0], clip, runs, (int16_t) (60 + i % 200), 100,
					(uint8_t) flip);
				gpu_finish();
			}
			t[flip] = jag_ticks - t0;
		}
		snprintf(text, sizeof text, "bench: 200 walkers, blitted from %lu: %lu blanks, flipped "
			"%lu\n", (unsigned long) shortest[k], (unsigned long) t[0], (unsigned long) t[1]);
		DEBUG_TEXT(text);
	}
	blit_shortest = 16;
}
#endif

/* ---- the test ---- */

#ifdef ENGINE_TOUR
static uint32_t rng = 12345;
static int rnd(int n)
{
	rng = rng * 1103515245u + 12345u;
	return (int) ((rng >> 16) % (uint32_t) n);
}
#endif

/* ---- the walk: the avatar and the NPCs of a new game (ENGINE/NPC.DAT), the pad walking it ---- */

#ifndef ENGINE_TOUR
#define WALK_BLANKS 8           /* a cell every 8 blanks: 7.5 a second */
#ifndef ENGINE_PLAN_TENTHS
#define ENGINE_PLAN_TENTHS 0    /* tenths of a blank from a frame's start that its planning may go on to (0: a step a
                                 * frame: 40 and 50 gained nothing over the test's walk, README) */
#endif
static uint32_t frame_began;    /* the clock when the last frame was shown */
static struct ENpc npcs[400];
static int nnpcs, me = -1;
#ifndef START_MINUTES
#define START_MINUTES (6 * 60)  /* the world's time to start at */
#endif
static uint16_t walk_steps;
static uint32_t walk_tick;
/* untouched, it walks this (for runs without a pad): into the stables at Trinsic and out */
static const struct { int8_t dx, dy, n; } demo[] = {
#ifdef ENGINE_DEMO_SQUARE       /* (a test's walk: that many cells west, south, east, north) */
	{ -1, 0, ENGINE_DEMO_SQUARE }, { 0, 1, ENGINE_DEMO_SQUARE }, { 1, 0, ENGINE_DEMO_SQUARE },
	{ 0, -1, ENGINE_DEMO_SQUARE },
#else
	{ 0, -1, 6 }, { -1, 0, 9 }, { 0, -1, 9 }, { 1, 0, 5 }, { -1, 0, 5 }, { 0, 1, 9 }, { 1, 0, 9 },
	{ 0, 1, 6 },
#endif
};
static uint8_t demo_leg, demo_left, touched, a_held;

/* The world's clock: blanks; under ENGINE_FRAME_STEPS (n: a walk's cell every n frames;
 * ENGINE_FRAME_SUMS has it 2), 4 a frame, so the frames hang on the frame count alone: the same
 * walk whatever each frame costs, to time one build against another. */
#if defined ENGINE_FRAME_SUMS && !defined ENGINE_FRAME_STEPS
#define ENGINE_FRAME_STEPS 2
#endif
#ifdef ENGINE_FRAME_STEPS
static uint32_t sum_frames;
#define world_clock() (sum_frames * 4)
#else
#define world_clock() jag_ticks
#endif

/* The frames kept to the avatar's steps. A step is due every WALK_BLANKS blanks and a frame costs
 * from 3 to 9: each shown as it was ready, the steps came 5 to 9 blanks apart (the walk fast, then
 * a pause), and a frame begun just before a step was due held that step back by its own length.
 * So, while the avatar walks: (1) no frame is begun that would not be done by the next step's
 * tick; (2) a frame with a step in it is shown pace_late blanks after its tick, not sooner: what
 * the second longest of the last eight such frames took (one long frame, an area built at once,
 * is late whatever is done), 3 at the least, WALK_BLANKS at the most; raised at once, lowered a
 * blank every eight steps. The steps are then shown WALK_BLANKS apart exactly wherever a frame
 * costs no more than that, and the waiting is the plans' (e_plan_idle). ENGINE_NO_PACE: not (to
 * compare); nor under ENGINE_FRAME_STEPS, whose frames hang on their count. */
#if defined ENGINE_FRAME_STEPS && !defined ENGINE_NO_PACE
#define ENGINE_NO_PACE
#endif
#if defined ENGINE_WALK_TWO || defined ENGINE_FRAME_STEPS  /* (ENGINE_WALK_TWO: the steps a long frame missed all made up in the next, as it was: to compare) */
#define WALK_ONE 0
#else
#define WALK_ONE 1
#endif
#ifndef ENGINE_NO_PACE
static uint8_t pace_stepped;        /* the last tick was a step of the avatar's */
static uint8_t pace_late = 5;       /* blanks from a step's tick to its frame shown */
static uint8_t pace_plain = 3;      /* blanks a frame with no step in it takes */
static uint8_t pace_costs[8], pace_at, pace_plains;
static uint32_t pace_waited, pace_over;     /* (the frame log's: blanks waited, blanks late) */

/* Till the blank counter is at `to`, the plans made meanwhile but in the last blank of it. */
static void pace_wait(uint32_t to)
{
	int32_t blanks = (int32_t) (to - jag_ticks);

	if (blanks <= 0)
		return;
	pace_waited += (uint32_t) blanks;
	if (blanks > 1)
		e_plan_idle(eb_clock() + (uint32_t) (blanks - 1) * vc_period);
	while ((int32_t) (to - jag_ticks) > 0)
		eb_sound_service();
}
#endif

#ifdef ENGINE_LOAD_STAGES
#define MARK(rgb) (((volatile uint16_t *) 0xF00400)[0] = (rgb))
#else
#define MARK(rgb) ((void) 0)
#endif
/* A bitmap scaled into a frame by the GPU (scale_gpu.s), clipped and its rows' and columns' first
 * places in it (16.16) worked out here. */
void eb_scaled(struct ESurface *f, const uint8_t *px, int w, int h, int x0, int y0, int scale)
{
	if (scale <= 0 || w <= 0 || h <= 0)
		return;
	int dw = w * scale / 256, dh = h * scale / 256;
	int dx0 = x0 < 0 ? 0 : x0, dy0 = y0 < 0 ? 0 : y0;
	int dx1 = x0 + dw > f->w ? f->w : x0 + dw, dy1 = y0 + dh > f->h ? f->h : y0 + dh;
	uint32_t step = (uint32_t) (256u * 65536u / (uint32_t) scale);
	uint32_t sy0 = (uint32_t) (dy0 - y0) * step, sx0 = (uint32_t) (dx0 - x0) * step;
	/* (none past the bitmap's last row or column) */
	while (dy1 > dy0 && sy0 + (uint32_t) (dy1 - 1 - dy0) * step >= (uint32_t) h << 16)
		dy1--;
	while (dx1 > dx0 && sx0 + (uint32_t) (dx1 - 1 - dx0) * step >= (uint32_t) w << 16)
		dx1--;
	if (dx0 >= dx1 || dy0 >= dy1)
		return;
	gpu_load();
	gpu_finish();
	blit_wait();
	SCALE_PARAMS[0] = (uint32_t) px;
	SCALE_PARAMS[1] = (uint32_t) w;
	SCALE_PARAMS[2] = (uint32_t) (f->pixels + dy0 * f->pitch + dx0);
	SCALE_PARAMS[3] = f->pitch;
	SCALE_PARAMS[4] = (uint32_t) (dy1 - dy0);
	SCALE_PARAMS[5] = (uint32_t) (dx1 - dx0);
	SCALE_PARAMS[6] = step;
	SCALE_PARAMS[7] = sy0;
	SCALE_PARAMS[8] = sx0;
	gpu_start(0xF03CA0);
}

/* ---- the intro's frames (core/intro.c): drawn into the frames in turn, each shown with its
 * palette, the blanks its clock ---- */
static int intro_f;
static uint32_t intro_shown_at;

struct ESurface *eb_frame_next(void)
{
	return &surfaces[(intro_f + 1) % FRAMES];
}

int eb_frame_show(const uint8_t rgb[768], int ticks)
{
	static const uint32_t bit[6] = { 1UL << 20, 1UL << 21, 1UL << 22, 1UL << 23, PAD_A, PAD_B };
	static const int key[6] = { E_KEY_UP, E_KEY_DOWN, E_KEY_LEFT, E_KEY_RIGHT, E_KEY_NEXT, E_KEY_BACK };
	/* ticks blanks after the last shown (at least the next blank); the card's data read on in
	 * the blanks to spare */
	rom_idle((int32_t) (intro_shown_at + (uint32_t) (ticks > 0 ? ticks : 0) - jag_ticks));
	while ((int32_t) (jag_ticks - (intro_shown_at + (uint32_t) (ticks > 0 ? ticks : 0))) < 0)
		;
	eb_sound_service();
#ifdef ENGINE_GD_DEBUG          /* (a ring run dry in the front end: said when it happens) */
	{
		static uint32_t said;
		if (sound_dry != said) {
			char t[48];
			snprintf(t, sizeof t, "front: dry %lu at blank %lu\n", (unsigned long) sound_dry, (unsigned long) jag_ticks);
			said = sound_dry;
			GD_DebugString(t);
		}
	}
#endif
	intro_f = (intro_f + 1) % FRAMES;
	PROBE_BARS(surfaces[intro_f].pixels);
	show(surfaces[intro_f].pixels);
	set_palette(rgb);
	intro_shown_at = jag_ticks;
	uint32_t pressed = pad_take(&vbl_pressed);
	for (int b = 0; b < 6; b++)
		if (pressed & bit[b])
			return key[b];
	return 0;
}

int eb_frame_again(const uint8_t rgb[768], int ticks)
{
	static const uint32_t bit[6] = { 1UL << 20, 1UL << 21, 1UL << 22, 1UL << 23, PAD_A, PAD_B };
	static const int key[6] = { E_KEY_UP, E_KEY_DOWN, E_KEY_LEFT, E_KEY_RIGHT, E_KEY_NEXT, E_KEY_BACK };
	rom_idle((int32_t) (intro_shown_at + (uint32_t) (ticks > 0 ? ticks : 1) - jag_ticks));
	while ((int32_t) (jag_ticks - (intro_shown_at + (uint32_t) (ticks > 0 ? ticks : 1))) < 0)
		;
	set_palette(rgb);
	intro_shown_at = jag_ticks;
	uint32_t pressed = pad_take(&vbl_pressed);
	for (int b = 0; b < 6; b++)
		if (pressed & bit[b])
			return key[b];
	return 0;
}

uint32_t eb_blanks(void)
{
	return jag_ticks;
}

/* A still picture's wait: a piece of the card's data read meanwhile (14 ms: the frame shown
 * again a blank later, 30 times a second for 60), with three blanks or more to go. */
void eb_idle(int32_t blanks)
{
	if (bg_todo && blanks >= 3) {
		rom_pump(sizeof bounce);
		eb_sound_service();
	}
}

/* The new character the front made (its name and sex), when it made one. */
static char chosen_name[15];
static int chosen, chosen_male = 1;
static int journey;             /* Journey Onward: the game going on loaded once the world is set */

/* The front (core/front.c): the original's main menu and new-character screen, a tick at a time
 * (each blank's, however long a frame takes), the pad's presses its keys, its palette set each
 * frame for its fades. Until the intro and the credits are made, those bring the menu back. */
#ifdef ENGINE_FRONT_SONG         /* (a console test: another song under the menu) */
#define FRONT_SONG ENGINE_FRONT_SONG
#else
#define FRONT_SONG (64 + 3)     /* INTROADM.DAT's song 3, the menu's */
#endif

/* The menu opened: Journey Onward when a game is saved, Endgame once the ending is seen, Quotes
 * once the credits are seen to their end (the original's ENDGAME.FLG, QUOTES.FLG). */
static int front_open(void)
{
	return e_front_open(e_save_last() > 0, e_ending_state(NULL) == E_ENDING_SEEN, e_save_flag_get("QUOTES.DAT"));
}

static void front_run(void)
{
	static const uint32_t bit[6] = { 1UL << 20, 1UL << 21, 1UL << 22, 1UL << 23, PAD_A, PAD_B };
	static const int key[6] = { E_KEY_UP, E_KEY_DOWN, E_KEY_LEFT, E_KEY_RIGHT, E_KEY_NEXT, E_KEY_BACK };
	static uint8_t pal[768];
	uint32_t ticked = jag_ticks;
	int f = 0;

	/* a game ended: the ending first (the original's ENDGAME.EXE, run as the game exited), then
	 * the menu; else the original's start: its intro first (B ends it), then the menu */
	int days, ending = e_ending_state(&days);
#ifdef ENGINE_SCREEN_TEST
	/* (a test: the credits 1, the quotes 2, "The End" 3 first) */
	if (ENGINE_SCREEN_TEST == 1)
		e_credits_run();
	else if (ENGINE_SCREEN_TEST == 2)
		e_quotes_run();
	else
		e_the_end_run();
#endif
	if (ending == E_ENDING_WON) {
		e_ending_set(E_ENDING_SEEN, days);  /* (seen, before: a fault in it not met each start) */
		e_ending_run(days);
		e_credits_run();                    /* (the original's ending exits to the credits) */
	} else if (ending == E_ENDING_LOST) {
		e_ending_set(E_ENDING_NONE, 0);
		e_the_end_run();
	} else {
#ifndef ENGINE_NO_INTRO
		e_intro_run();
#endif
	}
	if (!front_open())
		return;
	eb_music_gain(E_MUSIC_GAIN_INTRO);
	e_music_song(FRONT_SONG);
	pad_take(&vbl_pressed);
	ticked = jag_ticks;     /* (the last tick run: from now, not the intro's blanks, run
	                         * through as the menu's ticks at once, its idle time over and
	                         * the intro again) */
	for (;;) {
		/* the menu's song, again whenever it ends (as the original's menu) */
		e_music_service();
		if (e_music_song_over())
			e_music_song(FRONT_SONG);
		uint32_t pressed = pad_take(&vbl_pressed);
		int k = 0, r = E_FRONT_RUNNING;
		for (int b = 0; b < 6 && k == 0; b++)
			if (pressed & bit[b])
				k = key[b];
		/* the ticks due since the last run (one at least): the first takes the key. Counted
		 * up to the blanks, not till equal to them: a frame quicker than a blank had them
		 * never equal, and the menu ran ticks on and on (its idle time over at once, and
		 * the intro again, on the console). */
		do {
			r = e_front_tick(k);
			k = 0;
			ticked++;
		} while (r == E_FRONT_RUNNING && (int32_t) (jag_ticks - ticked) > 0);
		if (r == E_FRONT_NEW) {
			e_front_result(chosen_name, &chosen_male);
			chosen = 1;
			break;
		}
		if (r == E_FRONT_JOURNEY) {
			journey = 1;
			break;
		}
		if (r != E_FRONT_RUNNING) {
			e_music_song(E_MUSIC_NONE);
			if (r == E_FRONT_INTRO)
				e_intro_run();
			else if (r == E_FRONT_CREDITS)
				e_credits_run();
			else if (r == E_FRONT_QUOTES)
				e_quotes_run();
			else if (r == E_FRONT_ENDGAME) {
				/* the ending again (the original's menu runs ENDGAME.EXE, then the credits) */
				int d;
				e_ending_state(&d);
				e_ending_run(d);
				e_credits_run();
			}
			if (!front_open())
				break;
			eb_music_gain(E_MUSIC_GAIN_INTRO);
			e_music_song(FRONT_SONG);
			pad_take(&vbl_pressed);
			ticked = jag_ticks;
			continue;
		}
		struct ESurface *drawing = &surfaces[f = (f + 1) % FRAMES];
		e_front_draw(drawing);
		eb_finish();
		e_front_palette(pal);
		set_palette(pal);
		PROBE_BARS(drawing->pixels);
		show(drawing->pixels);
		/* the card's data read on behind the menu: two pieces a frame (30 ms; the menu's ticks
		 * keep to the blanks whatever a frame takes) */
		if (bg_todo) {
			rom_pump(sizeof bounce);
			rom_pump(sizeof bounce);
		}
		while ((int32_t) (jag_ticks - ticked) < 0)
			;       /* (not ahead of the blanks) */
	}
	e_music_song(E_MUSIC_NONE);
	e_music_play(E_MUSIC_NONE);     /* (the game's music now: its background song first) */
	eb_music_gain(E_MUSIC_GAIN);
	/* black till the world's palette, and nothing shown that the world's palette would colour */
	memset(pal, 0, sizeof pal);
	set_palette(pal);
	struct ESurface *blank = &surfaces[f = (f + 1) % FRAMES];
	eb_clear(blank, 0, 0, W, H);
	eb_finish();
	show(blank->pixels);
	uint32_t t = jag_ticks;
	while (jag_ticks - t < 2)
		;
}

static int walk_init(void)
{
	nnpcs = e_npcs(npcs, 400);
	MARK(0xF800);               /* red: the NPCs read */
	for (int i = 0; i < nnpcs; i++)
		if (npcs[i].number == 0)
			me = i;
	if (me < 0)
		return 0;
#ifdef ENGINE_FEMALE
	chosen = 1;                 /* (a test: the avatar a woman) */
	chosen_male = 0;
#endif
	if (chosen && !e_imported()) {
		/* the new character's (the front's): the name, and a woman her shape (989) and the
		 * flag off, as the original's game makes them from its GAMEARGS.DAT */
		if (chosen_name[0])
			memcpy(npcs[me].name, chosen_name, sizeof chosen_name);
		npcs[me].male = (uint8_t) (chosen_male != 0);
		if (!chosen_male)
			npcs[me].tf = (uint16_t) ((npcs[me].tf & ~0x3ffu) | 989);
	}
	ax = npcs[me].x;
	ay = npcs[me].y;
	az = npcs[me].z;
#ifdef ENGINE_START_AT          /* (a test: the Avatar put there, "x, y") */
	{
		static const int16_t at[2] = { ENGINE_START_AT };
		npcs[me].x = ax = at[0];
		npcs[me].y = ay = at[1];
	}
#endif
	for (int m = 0; m < E_MOVERS; m++)
		e_mover_add(0, 0, 0, 0);
	e_mover_set(0, npcs[me].tf, ax, ay, az);
	e_world_init(npcs, nnpcs, e_import_minutes(START_MINUTES), world_clock());
	e_uc_import();              /* (a played game imported: its flags, party, timers) */
	MARK(0x7FC0);               /* purple: the world set going */
	e_world_step(world_clock(), ax, ay);
	e_follow(0);
#ifdef ENGINE_START_AT
	e_uc_set_dont_move(0);      /* (a test away from the opening: nothing would let it go) */
#endif
#ifdef ENGINE_SAIL_TEST
	{
		/* (a test: the barge under the avatar sailed from the start; the pad steers it) */
		int b = e_barge_under(ax, ay);
		e_uc_set_sailing(b >= 0 ? e_barge_ref(b) : 0);
		touched = 1;            /* (no tour: the avatar stays aboard) */
	}
#endif
#ifdef ENGINE_SET_FLAG
	e_uc_set_flag(ENGINE_SET_FLAG, 1);  /* (a test) */
#endif
#ifdef ENGINE_WIELD_TEST
	{
		/* (a test: the avatar armed with "weapon, ammunition[, monster]" (20 of the ammunition, 20
		 * charges), two of the monster (skeletons) south, combat on) */
		static const int wield[3] = { ENGINE_WIELD_TEST };
		int h = e_held_in_slot(0, 1), w, a, mt = wield[2] ? wield[2] : 528;
		if (h >= 0)
			e_held_remove(h);
		if ((w = e_held_add((uint16_t) wield[0], 20, E_HELD_LOOSE)) >= 0)
			e_held_wear(w, 0, 99);
		if (wield[1] > 0 && (a = e_held_add((uint16_t) wield[1], 20, E_HELD_LOOSE)) >= 0)
			e_held_wear(a, 0, 99);
		e_world_spawn(mt, (int16_t) (ax - 2), (int16_t) (ay + 11), az);
		e_world_spawn(mt, (int16_t) (ax + 1), (int16_t) (ay + 11), az);
		e_combat_mode(1);
		touched = 1;
	}
#endif
#ifdef ENGINE_BOOK_TEST
	{
		/* (a test: a spellbook of every spell and 10 of each reagent given the avatar, the
		 * backpack and the book opened) */
		int b = e_held_add(761, 0, E_HELD_LOOSE), q = e_book_read(NULL, 0);
		for (int sp = 0; sp < 72; sp++)
			e_book_add(q, sp);
		e_held_set_byte(b, q);
		e_held_place(b, E_HELD_ON(0), 99);
		for (int r = 0; r < 8; r++) {
			int k = e_held_add((uint16_t) (842 | r << 10), 0, E_HELD_LOOSE);
			e_held_set_quantity(k, 10);
			e_held_place(k, E_HELD_ON(0), 99);
		}
		e_inv_open_avatar();
		e_spell_open(b);
		touched = 1;
	}
#endif
#ifdef ENGINE_HURT_TEST
	e_flash_damage();           /* (a test: the avatar's damage flash at the start) */
#endif
#ifdef ENGINE_PUT_TEST
	/* (a test: an item of type ENGINE_PUT_TEST beside the avatar, quality 10, for the hand) */
	e_set_view((int16_t) (ax - E_VIEW_CELLS_X / 2), (int16_t) (ay - E_VIEW_CELLS_Y / 2));
	e_draw(&surfaces[0]);
	e_thing_put(ENGINE_PUT_TEST, (int16_t) (ax + 1), ay, az, 10, NULL);
	touched = 1;                /* (no tour) */
#endif
#ifdef ENGINE_FRAME_STEPS
	walk_tick = 0;
#else
	walk_tick = jag_ticks;
#endif
	demo_left = (uint8_t) demo[0].n;
#if !defined(ENGINE_NO_FRONT) || defined(ENGINE_NO_TOUR)
	touched = 1;                /* (a game from the menu: no tour, the avatar the player's;
	                             * ENGINE_NO_TOUR: a test without the menu the same) */
#endif
#ifdef ENGINE_JOURNEY
	journey = 1;                /* (a test without the menu: the game going on, LAST.DAT's slot) */
#endif
	if (journey) {
		/* the game going on (Journey Onward), as the Pause menu loads one */
		int slot = e_save_last();
		if (slot > 0 && e_load_game(slot, world_clock())) {
			e_world_avatar_where(&ax, &ay, &az);
			nnpcs = (int) e_save_count("NPCS");
			e_mover_set(0, e_walk_frame(npcs[me].tf & 0x3ff, walk_dir, 0), ax, ay, az);
			e_world_step(world_clock(), ax, ay);
			e_follow(0);
		}
	}
	return 1;
}

#ifdef ENGINE_ROUTE_BENCH
static void route_bench(void)
{
	/* routes from the avatar to every 6th cell it could stand on near the view, twice (the
	 * first reads the chunks in): blanks for all, the most one took, how many found */
	static struct EWay way[E_ROUTE_WAYS];
	static char text[160];
	int16_t x0, y0, x1, y1;
	uint16_t tf = e_walk_frame(npcs[me].tf & 0x3ff, 2, 0);
	e_set_view((int16_t) (ax - E_VIEW_CELLS_X / 2), (int16_t) (ay - E_VIEW_CELLS_Y / 2));
	e_near_window(&x0, &y0, &x1, &y1);
	for (int pass = 0; pass < 2; pass++) {
		uint32_t all = 0, most = 0, found = 0, tried = 0, steps = e_stats.route_steps;
		for (int ty = y0; ty <= y1; ty += 6)
			for (int tx = x0; tx <= x1; tx += 6) {
				if (!e_can_stand(tf, (int16_t) tx, (int16_t) ty, 0))
					continue;
				uint32_t t0 = eb_clock();
				found += e_route_plan(tf, ax, ay, az, (int16_t) tx, (int16_t) ty, 0, 150, way) > 0;
				uint32_t t = eb_clock() - t0;
				all += t;
				most = t > most ? t : most;
				tried++;
			}
		snprintf(text, sizeof text, "route bench %d: %lu tried %lu found, steps %lu, blanks "
			"%lu.%lu, worst %lu.%lu\n", pass, (unsigned long) tried, (unsigned long) found,
			(unsigned long) (e_stats.route_steps - steps), tenths(all) / 10, tenths(all) % 10,
			tenths(most) / 10, tenths(most) % 10);
		DEBUG_TEXT(text);
	}
}
#endif

/* A cell for each WALK_BLANKS blanks gone: the pad's way, or the demo's; veering round what is in
 * the way, up and down stairs, a shut door in the way opened. A: the door ahead opened or shut.
 * The NPCs near it picked again when it has gone 8 cells; the ceiling over it. */
static uint32_t world_time;      /* blanks the world's step took (the stats' 64 frames) */
static int swing_ticks;         /* the avatar's swing shown, walk ticks left */

/* A as the hand wants it, a frame at a time (pressed, held: the pad's): a press let go within
 * half a second is a tap (1, as it is let go); held longer, the hand opens at the avatar's feet
 * and the press is spent. */
static int a_tapped_pad(uint32_t pressed, uint32_t held)
{
	static uint8_t down;
	static uint32_t since;

	if (pressed & PAD_A) {
		down = 1;
		since = jag_ticks;
		return 0;
	}
	if (!down)
		return 0;
	if (held & PAD_A) {
		if (jag_ticks - since >= 30) {
			down = 0;
			e_hand_open(mid_x * 8 + 7 - az * 4, mid_y * 8 + 7 - az * 4);
		}
		return 0;
	}
	down = 0;
	return 1;
}
#define a_tapped() a_tapped_pad(pressed, held)

/* RestartGame: everything begun again from the program's start (as the console started it:
 * loading, the intro, the menu). The GameDrive's files shut first: it keeps them open across
 * this, and the program begun again opens its own (five at most). */
extern void _start(void);
static void restart_game(void)
{
	for (int f = 0; f < FILES; f++)
		if (files[f].live) {
			GD_FClose(files[f].gd);
			files[f].live = 0;
		}
	__asm__ volatile ("move.w #0x2700, %%sr" ::: "cc");
	_start();
}

/* The hand's right button (B, the original's): held, the avatar walks toward the hand (its 8
 * ways, as the original's arrow pointers turn); double-clicked, it walks to the spot by a route
 * (the original's StartAutoroute), till there, or the pad or the button moves it. */
static int8_t hand_walk_dx, hand_walk_dy;
/* How far off the hand is (the original's arrow's length, GetArrowLength: 1 within the box of
 * half the view's size about the avatar, 3 within 10 pixels of the view's edge, but 2 in a
 * fight, else 2): steps a tick, as the original's (that many steps to a drawing), a half, one,
 * one and a half */
static uint8_t hand_walk_len, hand_walk_credit, hand_walk_on;
#define DOUBLE_TICKS 20         /* a double click's two presses within (a third of a second) */
static uint8_t walk_route_on;
static int16_t walk_route_x, walk_route_y;
static uint8_t walk_route_z;
static struct EWay walk_way[E_ROUTE_WAYS];
static int walk_ways, walk_next, walk_fails;

static void walk_route_to(uint16_t tf, int16_t x, int16_t y, uint8_t z)
{
	walk_route_x = x;
	walk_route_y = y;
	walk_route_z = z;
	e_mover_self(0);            /* (the avatar and the party following out of its way, as for its step) */
	walk_ways = e_route_plan(tf, ax, ay, az, x, y, z, 400, walk_way);
	e_mover_self(-1);
	walk_next = walk_fails = 0;
	walk_route_on = walk_ways > 0;
}

static void walk_route_step(uint16_t tf, int *dx, int *dy)
{
	static const int8_t way_x[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
	static const int8_t way_y[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };
	int door;

	if (ax == walk_route_x && ay == walk_route_y) {
		walk_route_on = 0;
		return;
	}
	if (walk_fails > 3) {
		walk_route_to(tf, walk_route_x, walk_route_y, walk_route_z);
		if (!walk_route_on)
			return;
	}
	if (walk_next < walk_ways - 1 && ax == walk_way[walk_next].x && ay == walk_way[walk_next].y)
		walk_next++;
	int16_t x = ax, y = ay;
	uint8_t z = az;
	const struct EWay *w = &walk_way[walk_next];
	e_mover_self(0);
	int d = e_route_step(tf, &x, &y, &z, w->x, w->y, w->z, E_ROUTE_STOP, &door);
	e_mover_self(-1);
	if (d >= 0 && door) {
		int k = e_door_at(tf, (int16_t) (x + way_x[d]), (int16_t) (y + way_y[d]), z);
		if (k >= 0 && e_door_shut(k) && e_door_toggle(k))
			return;         /* (a door in the way opened: on next step) */
		x = ax, y = ay, z = az;
		e_mover_self(0);
		d = e_route_step(tf, &x, &y, &z, w->x, w->y, w->z, E_ROUTE_AVOID, &door);
		e_mover_self(-1);
	}
	if (d < 0) {
		walk_fails++;
		return;
	}
	*dx = way_x[d];
	*dy = way_y[d];
}

static void walk_update(void)
{
	uint16_t type = npcs[me].tf & 0x3ff;
	int moved = 0, walking = 0;
	static int posed;           /* the usecode has the avatar sitting or in bed */

	if (e_uc_restart())
		restart_game();

	/* the avatar as the usecode has put it (sat down, into bed, stood up) */
	{
		uint16_t tf;
		if (e_world_avatar_pose(&ax, &ay, &az, &tf)) {
			int f = tf >> 10 & 15;
			posed = f == 10 || f == 13;
			e_mover_set(0, e_uc_dont_move() ? 0 : tf, ax, ay, az);
		}
	}
	/* held (a new game's start, till the opening's moongate): not drawn */
	{
		static uint8_t hidden;
		if (e_uc_dont_move()) {
			e_mover_set(0, 0, ax, ay, az);
			hidden = 1;
		} else if (hidden) {
			e_mover_set(0, e_walk_frame(type, walk_dir, 0), ax, ay, az);
			hidden = 0;
		}
	}

	/* presses, every frame (a short one may fall between the walk's ticks) */
	{
		uint32_t held = pad(), pressed = pad_take(&vbl_pressed);
		/* the mouse: moved or a button pressed, the hand opened at the avatar's feet (as A held
		 * opens it; the press spent); the hand open, its left button as C and its right as B */
		if (!e_talk_active()) {
			if (!e_hand_active() && (mouse_moved || (pressed & (MOUSE_LEFT | MOUSE_RIGHT)))) {
				e_hand_open(mid_x * 8 + 7 - az * 4, mid_y * 8 + 7 - az * 4);
				pressed &= ~(MOUSE_LEFT | MOUSE_RIGHT);
				held &= ~(MOUSE_LEFT | MOUSE_RIGHT);
				touched = 1;
			}
			if (e_hand_active()) {
				held |= (held & MOUSE_LEFT ? PAD_C : 0) | (held & MOUSE_RIGHT ? PAD_B : 0);
				pressed |= (pressed & MOUSE_LEFT ? PAD_C : 0) | (pressed & MOUSE_RIGHT ? PAD_B : 0);
			}
		}
		mouse_moved = 0;
#ifdef ENGINE_TALK_TEST
		/* NPC ENGINE_TALK_TEST's conversation (-DENGINE_TALK_TEST alone: Iolo's), two seconds in */
		static int frames_in;
		if (++frames_in == 40)
			e_talk_start(ENGINE_TALK_TEST);
#endif
#ifdef ENGINE_COMBAT_TEST
		/* Iolo, Shamino and Dupre join; ENGINE_COMBAT_TEST skeletons 6 cells south; combat on */
		static int fight_in;
		if (++fight_in == 40) {
			int joined = e_uc_join(1) + e_uc_join(3) + e_uc_join(4), made = 0;
			for (int k = 0; k < ENGINE_COMBAT_TEST; k++)
				made += e_world_spawn(528, (int16_t) (ax - ENGINE_COMBAT_TEST + 2 * k), (int16_t) (ay + 6), az) >= 0;
			e_combat_mode(1);
			touched = 1;
			char text[64];
			snprintf(text, sizeof text, "combat test: %d joined, %d skeletons\n", joined, made);
			DEBUG_TEXT(text);
		}
#endif
#ifdef ENGINE_USE_TEST
		/* the nearest item of shape ENGINE_USE_TEST used, two seconds in (to see a book, a
		 * scroll or a sign shown) */
		static int use_in;
		e_uc_trace = 1;
		if (++use_in == 40) {
			static struct EThing found[16];
			int n = e_things(ENGINE_USE_TEST, (int16_t) (ax - 20), (int16_t) (ay - 40), (int16_t) (ax + 20),
				(int16_t) (ay + 48), found, 16), best = -1, bd = 0;
			for (int k = 0; k < n; k++) {
				int d = (found[k].x > ax ? found[k].x - ax : ax - found[k].x)
					+ (found[k].y > ay ? found[k].y - ay : ay - found[k].y);
				if (best < 0 || d < bd)
					best = k, bd = d;
			}
			if (best < 0 && e_thing_add(ENGINE_USE_TEST, (int16_t) (ax + 1), ay, az, &found[0]))
				best = 0;       /* (none about: one put beside the avatar) */
			int used = best >= 0 && e_talk_use(&found[best]);
			char text[64];
			snprintf(text, sizeof text, "use test: %d found, used %d\n", n, used);
			DEBUG_TEXT(text);
		}
#endif
		int16_t aim_x, aim_y;
		static int aiming;      /* frames the cross-hairs have been out, the pad held */
		if (e_view_active()) {
			/* the view elsewhere or the map: A or B shuts it; the eye moved by the pad held, 4
			 * cells a turn (4 blanks), the turns counted whether it moves or not */
			static uint32_t eye_tick;
			if (e_view_active() == E_FAR_EYE) {
				int dx = (held & (1UL << 23) ? 1 : 0) - (held & (1UL << 22) ? 1 : 0);
				int dy = (held & (1UL << 21) ? 1 : 0) - (held & (1UL << 20) ? 1 : 0);
				if (jag_ticks - eye_tick > 16)
					eye_tick = jag_ticks - 4;
				while (e_view_active() && jag_ticks - eye_tick >= 4) {
					eye_tick += 4;
					e_view_turn(dx, dy);
				}
			} else
				eye_tick = jag_ticks;
			if (pressed & (PAD_A | PAD_B))
				e_view_close();
			touched = 1;
			a_held = 1;
		} else if (e_menu_active()) {
			/* the save menu: the pad picks, A does it, B (or Pause) goes on; a game loaded, the
			 * avatar where it was saved */
			static const uint32_t bit[6] = { 1UL << 20, 1UL << 21, 1UL << 22, 1UL << 23, PAD_A, PAD_B };
			static const int key[6] = { E_KEY_UP, E_KEY_DOWN, E_KEY_LEFT, E_KEY_RIGHT, E_KEY_NEXT, E_KEY_BACK };
			for (int k = 0; k < 6; k++)
				if ((pressed & bit[k]) && e_menu_key(key[k], world_clock())) {
					e_world_avatar_where(&ax, &ay, &az);
					nnpcs = (int) e_save_count("NPCS");
					posed = 0;
					swing_ticks = 0;
					e_mover_set(0, e_walk_frame(type, walk_dir, 0), ax, ay, az);
				}
			if (pressed & PAD_PAUSE)
				e_menu_key(E_KEY_BACK, 0);
			touched = 1;
			a_held = 1;
		} else if (e_uc_faded() && !e_talk_active()) {
			/* asleep: the pad does nothing */
		} else if (e_talk_targeting(&aim_x, &aim_y)) {
			/* something to point at: the cross-hairs, first a cell ahead of the avatar, moved
			 * by the pad (faster as it is held); A points, B lets go */
			static const int8_t face_x[4] = { 0, 1, 0, -1 }, face_y[4] = { -1, 0, 1, 0 };
			int fx = mid_x * 8 + 3 - az * 4, fy = mid_y * 8 + 3 - az * 4;
			int dx = (held & (1UL << 23) ? 1 : 0) - (held & (1UL << 22) ? 1 : 0);
			int dy = (held & (1UL << 21) ? 1 : 0) - (held & (1UL << 20) ? 1 : 0);
			if (aiming == 0) {
				e_talk_aim(fx + face_x[walk_dir] * 16, fy + face_y[walk_dir] * 16);
				aiming = 1;
			} else if (dx != 0 || dy != 0) {
				int speed = aiming < 8 ? 1 : aiming < 24 ? 2 : 4;
				aiming++;
				e_talk_aim(aim_x + dx * speed, aim_y + dy * speed);
			} else
				aiming = 1;
			if (pressed & PAD_A)
				e_talk_key(E_KEY_NEXT);
			else if (pressed & PAD_B)
				e_talk_key(E_KEY_BACK);
			if (!e_talk_targeting(&aim_x, &aim_y))
				aiming = 0;
			touched = 1;
			a_held = 1;
		} else if (!e_talk_active() && e_hand_active()) {
			/* the hand (A held): the original's mouse; the pad moves it, slowly at first,
			 * faster the longer it is held (by the blanks gone, not the frames); the world goes
			 * on (gumps open: it waits, as with them) */
			static uint32_t hand_tick, hand_held;
			uint32_t gone = jag_ticks - hand_tick;
			int dx = (held & (1UL << 23) ? 1 : 0) - (held & (1UL << 22) ? 1 : 0);
			int dy = (held & (1UL << 21) ? 1 : 0) - (held & (1UL << 20) ? 1 : 0);
			hand_tick = jag_ticks;
			if (gone > 6)
				gone = 6;
			e_hand_age((int) gone);
			if (e_hand_sliding()) {
				/* how many of a pile: left and right a step, up and down ten (again every
				 * sixth of a second held), the keypad's digits typed, * cleared */
				static uint32_t slid;
				uint32_t typed = pad_take(&vbl_typed);
				/* (a press, though let go before this frame, counts: pressed latches it) */
				int key = pressed & (1UL << 23) ? E_KEY_RIGHT : pressed & (1UL << 22) ? E_KEY_LEFT
					: pressed & (1UL << 20) ? E_KEY_UP : pressed & (1UL << 21) ? E_KEY_DOWN
					: dx > 0 ? E_KEY_RIGHT : dx < 0 ? E_KEY_LEFT : dy < 0 ? E_KEY_UP : dy > 0 ? E_KEY_DOWN : 0;
				if (key && ((pressed & 0xF00000UL) || jag_ticks - slid >= 10)) {
					e_hand_key(key);
					slid = jag_ticks;
				}
				for (int d = 0; d < 10; d++)
					if (typed & 1u << d)
						e_hand_key(E_KEY_DIGIT + d);
				if (typed & KEY_STAR)
					e_hand_key(E_KEY_CLEAR);
				dx = dy = 0;
			}
			/* (the hand moved by the pad in the blank's interrupt: hand_vbl) */
			(void) hand_held;
			/* its buttons as the original's mouse's (a double click: two presses within
			 * DOUBLE_TICKS, the original's 12 given more room for a pad's thumb): C the left (a
			 * click looks, once those are past; a double click uses; held
			 * and moved, a drag from where it was pressed, put down as it is let go; on the how
			 * many slider, its OK), B the right (held: walk toward the hand; a double click: walk
			 * there), A tapped puts the hand away (on the slider: none), Option the paperdolls */
			static uint32_t c_first, b_first;
			static uint8_t c_down, c_drag, c_click, c_skip, b_click, b_quiet;
			static int16_t c_x, c_y;
			int16_t hx, hy;
			e_hand_where(&hx, &hy);
			if (pressed & PAD_A) {
				if (e_hand_sliding())
					e_hand_key(E_KEY_BACK);
				else {
					e_hand_close();
					c_click = b_click = 0;
				}
			}
			if (pressed & PAD_C) {
				if (e_hand_sliding()) {
					e_hand_key(E_KEY_NEXT);
					c_skip = 1;
				} else if (c_click && jag_ticks - c_first <= DOUBLE_TICKS) {
					c_click = 0;
					c_skip = 1;
					e_hand_use();
				} else {
					c_first = jag_ticks;
					c_x = hx;
					c_y = hy;
					c_skip = 0;
				}
				c_down = 1;
				c_drag = 0;
			}
			if (c_down && (held & PAD_C)) {
				if (!c_skip && !c_drag && (hx != c_x || hy != c_y)) {
					c_drag = 1;
					c_click = 0;
					e_hand_grab(c_x, c_y);
				}
			} else if (c_down) {
				c_down = 0;
				if (c_drag)
					e_hand_drop();
				else if (!c_skip)
					c_click = 1;
				c_drag = 0;
			}
			if (c_click && !c_down && jag_ticks - c_first > DOUBLE_TICKS) {
				c_click = 0;
				e_hand_look();
			}
			if (pressed & PAD_B) {
				if (b_click && jag_ticks - b_first <= DOUBLE_TICKS) {
					int16_t x, y;
					uint8_t z;
					b_click = 0;
					b_quiet = 1;    /* (that press held: not walking toward the hand, the route on) */
					if (e_hand_spot(&x, &y, &z))
						walk_route_to(e_walk_frame(npcs[me].tf & 0x3ff, walk_dir, 0), x, y, z);
				} else {
					b_click = 1;
					b_first = jag_ticks;
				}
			}
			if (b_click && jag_ticks - b_first > DOUBLE_TICKS)
				b_click = 0;
			hand_walk_dx = hand_walk_dy = 0;
			if (!(held & PAD_B))
				b_quiet = 0;
			if ((held & PAD_B) && !b_quiet && e_hand_active() && !e_hand_sliding() && !e_inv_active()) {
				/* toward the hand from the avatar's feet: its 8 ways (a way within 22.5 degrees of
				 * an axis taken alone: 5 to 12 across), nothing when it is on the avatar */
				int fx = mid_x * 8 + 3 - az * 4, fy = mid_y * 8 + 3 - az * 4;
				int wx = hx - fx, wy = hy - fy, mx = wx < 0 ? -wx : wx, my = wy < 0 ? -wy : wy;
				if (mx > 4 || my > 4) {
					hand_walk_dx = (int8_t) (mx * 5 > my * 2 ? (wx > 0 ? 1 : -1) : 0);
					hand_walk_dy = (int8_t) (my * 5 > mx * 2 ? (wy > 0 ? 1 : -1) : 0);
					if (hx < 10 || hy < 10 || hx >= E_VIEW_W - 10 || hy >= E_VIEW_H - 10)
						hand_walk_len = e_combat_mode(-1) ? 2 : 3;
					else if (wx >= -69 && wx <= 81 && wy >= -39 && wy <= 51)
						hand_walk_len = 1;
					else
						hand_walk_len = 2;
				}
			}
			if (pressed & PAD_OPTION)
				e_inv_avatar_key();
			touched = 1;
			a_held = 1;
		} else if (!e_talk_active() && e_inv_active()) {
			/* containers open: the pad steps through the top one's items; A uses one (as it is
			 * let go: held, the hand), C moves it across, B shuts it, Option all; the world
			 * waits */
			static const uint32_t bit[6] = { 1UL << 20, 1UL << 21, 1UL << 22, 1UL << 23, PAD_B, PAD_C };
			static const int key[6] = { E_KEY_UP, E_KEY_DOWN, E_KEY_LEFT, E_KEY_RIGHT,
				E_KEY_BACK, E_KEY_TAKE };
			/* (the spellbook opened from them: its keys, the pad across its pages and spells, A
			 * casts, B shuts it) */
			void (*to)(int) = e_spell_active() ? e_spell_key : e_inv_key;
			for (int k = 0; k < 6; k++)
				if (pressed & bit[k])
					to(key[k]);
			if (a_tapped())
				to(E_KEY_NEXT);
			if ((pressed & PAD_OPTION) && !e_spell_active())
				e_inv_avatar_key();
			touched = 1;
			a_held = 1;
		} else if (e_talk_active()) {
			/* talking: A on (or the answer picked), the pad moves the pointer; the world waits */
			if (pressed & PAD_A)
				e_talk_key(E_KEY_NEXT);
			if (pressed & (1UL << 20))
				e_talk_key(E_KEY_UP);
			if (pressed & (1UL << 21))
				e_talk_key(E_KEY_DOWN);
			if (pressed & (1UL << 22))
				e_talk_key(E_KEY_LEFT);
			if (pressed & (1UL << 23))
				e_talk_key(E_KEY_RIGHT);
			/* the keypad: digits type a number asked for, * clears it, # takes it (as A) */
			uint32_t typed = pad_take(&vbl_typed);
			for (int d = 0; d < 10; d++)
				if (typed & 1u << d)
					e_talk_key(E_KEY_DIGIT + d);
			if (typed & KEY_STAR)
				e_talk_key(E_KEY_CLEAR);
			if (typed & KEY_HASH)
				e_talk_key(E_KEY_NEXT);
			if (pressed || typed)
				touched = 1;
			if (e_talk_active() || pressed & PAD_A)
				a_held = 1;     /* (the A that ended it is not a door's) */
		} else if (a_tapped()) {
			/* A (let go soon: held, the hand): the door ahead opened or shut (the engine's, as
			 * the original's doors do it); else the item ahead used, as the original's
			 * double-click */
			static const int8_t face_x[4] = { 0, 1, 0, -1 }, face_y[4] = { -1, 0, 1, 0 };
			struct EThing t;
			int door = e_door_ahead(e_walk_frame(type, walk_dir, 0), ax, ay, az,
				face_x[walk_dir], face_y[walk_dir]);
			touched = 1;
			if (door >= 0) {
				/* (locked: its usecode says so) */
				if (!e_door_toggle(door) && e_ref_thing(door + 1, &t) && e_usable(t.tf))
					e_talk_use(&t);
			} else if (e_thing_ahead(ax, ay, az, face_x[walk_dir], face_y[walk_dir], e_inv_actionable, &t)
				&& !e_inv_open_thing(&t))
				e_talk_use(&t);
		} else if (pressed & PAD_PAUSE) {
			/* Pause: the save menu (the avatar where it is, to be saved) */
			touched = 1;
			if (!posed)
				e_world_avatar_place(ax, ay, az, walk_dir);
			e_menu_open();
		} else if (pressed & PAD_C) {
			/* C: combat mode on or off (the original's C key) */
			touched = 1;
			e_combat_mode(!e_combat_mode(-1));
		} else if (pressed & PAD_OPTION) {
			/* Option: the avatar's paperdoll (again: the next party member's) */
			touched = 1;
			e_inv_avatar_key();
		} else if (pressed & PAD_B) {
			/* B: the NPC ahead (or the nearest within 2 cells) spoken to */
			static const int8_t face_x[4] = { 0, 1, 0, -1 }, face_y[4] = { -1, 0, 1, 0 };
			int number = e_world_npc_near(ax, ay, face_x[walk_dir], face_y[walk_dir]);
			touched = 1;
			if (number > 0)
				e_talk_start(number);
		}
	}

	int stepped = 0;            /* the avatar has made a step in this frame's ticks */
#ifdef ENGINE_FRAME_STEPS
	/* by frames, not time, so the frames hang on the frame count alone */
	uint32_t now = (sum_frames++ / ENGINE_FRAME_STEPS) * WALK_BLANKS;
	while (now - walk_tick >= WALK_BLANKS) {
#else
	/* a long frame (the card slow, a file opened again) not made up all at once: the avatar
	 * would jump */
	if (jag_ticks - walk_tick > 3 * WALK_BLANKS)
		walk_tick = jag_ticks - WALK_BLANKS;
	while (jag_ticks - walk_tick >= WALK_BLANKS) {
#endif
		uint32_t held = pad();
		int dx = 0, dy = 0, from_pad = 0, extra = 0;
		static uint8_t stood = 1;   /* (the last tick it did not walk) */
		walk_tick += WALK_BLANKS;
		if (held)
			touched = 1;
		if (e_talk_active() || e_inv_active() || e_menu_active() || e_view_active()) {
			a_held = (held & PAD_A) != 0;
			(void) pad_take(&vbl_ways); /* (the ways there are theirs) */
			continue;       /* (the hand alone: the world goes on, as under the original's mouse) */
		}
		/* the items' scripts a tick on; a function they (or the schedules) ask for run; faded
		 * out (asleep), nothing else */
#ifdef ENGINE_SPRITE_TEST
		{
			/* (a test: sprite ENGINE_SPRITE_TEST played by the avatar every two seconds) */
			static int sprite_ticks;
			if (++sprite_ticks % 15 == 0)
				e_sprite_play(ENGINE_SPRITE_TEST, (int16_t) (ax + 2), ay, 0, 0, 0, -1);
		}
#endif
#ifdef ENGINE_DIE_AT
		{
			/* (a test: the avatar killed t ticks in, as combat kills it) */
			static int die_ticks;
			if (++die_ticks == ENGINE_DIE_AT)
				e_world_kill_avatar();
		}
#endif
#ifdef ENGINE_INVISIBLE_TEST
		{
			static int ticks;
			if (++ticks == 60)
				npcs[me].flags |= 1;    /* (a test: the avatar invisible, 60 ticks in) */
		}
#endif
#ifdef ENGINE_SPEECH_TEST
		{
			static int ticks;
			if (++ticks == 60)  /* (a test: track ENGINE_SPEECH_TEST said, 60 ticks in; the avatar says if it played) */
				e_bark(0, e_speech_play(ENGINE_SPEECH_TEST) ? "speech" : "no speech", 600);
			static uint32_t start;
			if (ticks == 61)
				start = sp.at;
			if (ticks == 61 + 30) {
				static char t[48];  /* (half a second on: how far it has read in, its channel) */
				snprintf(t, sizeof t, "read %lu c %d", (unsigned long) (sp.at - start), sp.c);
				e_bark(0, t, 600);
			}
		}
#endif
#ifdef ENGINE_TINT_TEST
		{
			static int ticks;
			if (++ticks == 60)
				npcs[me].status |= ENGINE_TINT_TEST;    /* (a test: the avatar's status so, its tint, 60 ticks in) */
		}
#endif
#ifdef ENGINE_CRIME_TEST
		{
			/* (a test: an attack seen to, as CallGuards, 60 ticks in) */
			extern void kind_report_crime(int ref, int16_t ox, int16_t oy, uint8_t oz, int owned, int hostile, int usable);
			static int ticks;
			if (++ticks == 60)
				kind_report_crime(0, 0, 0, 0, 0, 1, 0);
		}
#endif
#ifdef ENGINE_WEATHER_TEST
		{
			/* (a test: the weather of that type, 60 ticks in, the view by then shown) */
			static int ticks;
			if (++ticks == 60)
				e_weather_set(ENGINE_WEATHER_TEST);
		}
#endif
#ifdef ENGINE_UC_AT
		{
			/* (a test: function f asked for, event e, for the avatar, t ticks in: "t, f, e") */
			static const int at[3] = { ENGINE_UC_AT };
			static int ticks;
			if (++ticks == at[0]) {
				e_uc_request_function(at[1], -356, at[2]);
#ifdef ENGINE_GD_DEBUG
				e_uc_trace = 1;
#endif
			}
		}
#endif
		e_uc_scripts_step();
		{
			/* moved by a script (the opening's steps out of the moongate): there now */
			uint16_t tf;
			if (e_world_avatar_pose(&ax, &ay, &az, &tf)) {
				e_mover_set(0, e_uc_dont_move() ? 0 : tf, ax, ay, az);
				e_follow(0);
			}
		}
		if (e_uc_quake_step())
			jolt = 1;
		{
			int f, it, ev;
			if (e_uc_request(&f, &it, &ev)) {
				uint16_t tf;
				e_talk_start_ref(f, it, ev);
				if (e_world_avatar_pose(&ax, &ay, &az, &tf)) {
					e_mover_set(0, e_uc_dont_move() ? 0 : tf, ax, ay, az);     /* (moved by it: MoveObject) */
					e_follow(0);
				}
				continue;
			}
		}
		if (e_uc_faded())
			continue;
		a_held = (held & PAD_A) != 0;
		if (e_uc_dont_move() || e_world_avatar_down())
			continue;           /* (held, or knocked out: the pad not taken) */
		/* a frame longer than a tick: the tick's scripts above made up, the avatar's second
		 * step not: a cell a frame at the most, the walk slower where the frames are long (as
		 * the original's on a slow machine), not two cells at once and then a pause */
		if (WALK_ONE && stepped)
			continue;
		if (e_hand_active()) {
			/* the hand's: the pad moves it; its right button (B) held walks toward it */
			dx = hand_walk_dx;
			dy = hand_walk_dy;
			if (dx == 0 && dy == 0)
				hand_walk_on = 0;
			else {
				/* (a half: every other tick, from the first; one and a half: a second step every
				 * other tick) */
				if (!hand_walk_on) {
					hand_walk_on = 1;
					hand_walk_credit = hand_walk_len == 1;
				}
				hand_walk_credit = (uint8_t) (hand_walk_credit + hand_walk_len);
				if (hand_walk_credit < 2)
					continue;   /* (walking on, not a step this tick: nor standing, nor fighting) */
				else {
					hand_walk_credit -= 2;
					extra = hand_walk_credit >= 2;
					if (extra)
						hand_walk_credit -= 2;
				}
			}
		} else if (touched) {
			/* the ways held; else one tapped since the last tick and let go before it (a tick
			 * every 8 blanks: a quick tap to turn to a door fell between two and was lost) */
			uint32_t ways = pad_take(&vbl_ways);
			if (!(held & 0xF00000UL))
				held |= ways & 0xF00000UL;
			dx = (held & (1UL << 23) ? 1 : 0) - (held & (1UL << 22) ? 1 : 0);
			dy = (held & (1UL << 21) ? 1 : 0) - (held & (1UL << 20) ? 1 : 0);
			from_pad = dx != 0 || dy != 0;
		}
		if (touched && (dx != 0 || dy != 0))
			walk_route_on = 0;  /* (the pad or the button: the walk there given up) */
		else if (touched && walk_route_on)
			walk_route_step(e_walk_frame(type, walk_dir, 0), &dx, &dy);
#if defined ENGINE_DEMO_SQUARE || defined ENGINE_DEMO_LINE
		if (0) {                    /* (the test's walk whatever the pad has done: A, to end a talk) */
#else
		if (touched) {
#endif
#ifdef ENGINE_DEMO_FROM         /* (the test's walk from that many blanks in: an opening talked through first) */
		} else if (jag_ticks < ENGINE_DEMO_FROM) {
#endif
#ifdef ENGINE_DEMO_LINE
		} else {
			/* (the test's line: west to that many cells from where it began and back east, by
			 * where the avatar is, and back to the line's row where a step slipped off it: the
			 * same ground whatever the frames' lengths, to compare builds) */
			/* (-DENGINE_DEMO_PLACE=x,y: put there first, the party left to follow; -DENGINE_DEMO_NORTH:
			 * the line north and back south instead) */
			static int16_t line_x, line_y, line_was, line_ticks;
			static int8_t line_way;
#ifdef ENGINE_DEMO_NORTH
#define LINE_ALONG ay
#define LINE_ACROSS ax
#else
#define LINE_ALONG ax
#define LINE_ACROSS ay
#endif
			if (line_way == 0) {
#ifdef ENGINE_DEMO_PLACE
				static const int16_t place[2] = { ENGINE_DEMO_PLACE };
				ax = place[0];
				ay = place[1];
				az = 0;
				e_world_avatar_place(ax, ay, az, walk_dir);
				e_mover_set(0, e_walk_frame(type, walk_dir, 0), ax, ay, az);
				e_follow(0);
#endif
				line_way = -1;
				line_x = (int16_t) (LINE_ALONG & ~7);   /* (builds begin it a cell or two apart: the same ends) */
				line_y = LINE_ACROSS;
			}
			/* (turned at each end; and where it has not got on for 16 ticks: something in the way) */
			if (LINE_ALONG != line_was) {
				line_was = LINE_ALONG;
				line_ticks = 0;
			}
			if ((line_way < 0 && LINE_ALONG <= line_x - ENGINE_DEMO_LINE) || (line_way > 0 && LINE_ALONG >= line_x)
				|| ++line_ticks > 16) {
				line_way = (int8_t) -line_way;
				line_ticks = 0;
			}
#ifdef ENGINE_DEMO_NORTH
			dy = line_way;
			dx = ax < line_y ? 1 : ax > line_y ? -1 : 0;
#else
			dx = line_way;
			dy = ay < line_y ? 1 : ay > line_y ? -1 : 0;
#endif
		}
#else
		} else {
			dx = demo[demo_leg].dx;
			dy = demo[demo_leg].dy;
			if (--demo_left == 0) {
				demo_leg = (uint8_t) ((demo_leg + 1) % (sizeof demo / sizeof demo[0]));
				demo_left = (uint8_t) demo[demo_leg].n;
			}
		}
#endif
		if (dx == 0 && dy == 0 && !posed && e_combat_mode(-1)) {
			/* in combat, the pad leaving it be: the avatar fights on its own */
			int fx, fy;
			uint16_t tf;
			int r = e_world_avatar_fight(&fx, &fy, &tf);
			if (r == 1) {
				dx = fx;
				dy = fy;
			} else if (r == 2) {
				e_mover_set(0, e_uc_dont_move() ? 0 : tf, ax, ay, az);
				swing_ticks = 2;
			}
		}
		if (swing_ticks > 0 && --swing_ticks == 0)
			e_mover_set(0, e_walk_frame(type, walk_dir, 0), ax, ay, az);
		if (dx == 0 && dy == 0) {
			/* the party settles about it */
			stood = 1;
			e_world_avatar_place(ax, ay, az, walk_dir);
			e_world_party_step(0);
			continue;
		}
		if (e_uc_vehicle()) {
			/* sailing: the barge steered (4 cells a step), the avatar where it carried it (seated
			 * still) */
			uint16_t tf;
			e_world_steer(e_way_of(dx, dy));
			if (e_world_avatar_pose(&ax, &ay, &az, &tf)) {
				e_mover_set(0, e_uc_dont_move() ? 0 : tf, ax, ay, az);
				moved = 1;
				stepped = 1;
			}
			continue;
		}
		if (posed) {
			/* up out of the chair or the bed first */
			e_world_avatar_stand();
			posed = 0;
			continue;
		}
		{
			/* standing, the pad another way: this tick it turns only (a tap turns it to look;
			 * held on, it walks from the next) */
			uint8_t dir = (uint8_t) (dy < 0 ? 0 : dx > 0 ? 1 : dy > 0 ? 2 : 3);
			if (stood && from_pad && dir != walk_dir && !e_uc_vehicle()) {
				walk_dir = dir;
				stood = 0;
				e_mover_set(0, e_walk_frame(type, walk_dir, 0), ax, ay, az);
				e_world_avatar_place(ax, ay, az, walk_dir);
				continue;
			}
			stood = 0;
		}
		walking = 1;
		walk_dir = (uint8_t) (dy < 0 ? 0 : dx > 0 ? 1 : dy > 0 ? 2 : 3);
		e_mover_self(0);            /* the avatar out of its own way */
		int step = e_walk(e_walk_frame(type, walk_dir, 0), &ax, &ay, &az, dx, dy, 1);
		e_mover_self(-1);
		e_world_avatar_place(ax, ay, az, walk_dir);
		e_world_party_step(step == E_STEP_MADE);
		if (step != E_STEP_MADE)
			continue;
		walk_steps++;
		moved = 1;
		stepped = 1;
		if (extra) {
			e_mover_self(0);
			step = e_walk(e_walk_frame(type, walk_dir, 0), &ax, &ay, &az, dx, dy, 1);
			e_mover_self(-1);
			e_world_avatar_place(ax, ay, az, walk_dir);
			e_world_party_step(step == E_STEP_MADE);
			if (step == E_STEP_MADE)
				walk_steps++;
		}
	}
	if (walking || moved)
		e_mover_set(0, e_walk_frame(type, walk_dir, walk_steps), ax, ay, az);
	if (!e_talk_active() && !e_inv_active() && !e_menu_active() && !e_uc_faded()
		&& !e_view_active())
		cycle_palette();
	if (!e_talk_active() && !e_inv_active() && !e_menu_active() && !e_view_active())
	{
		if (!posed)
			e_world_avatar_place(ax, ay, az, walk_dir);
		uint32_t t0 = eb_clock();
		e_world_step(world_clock(), ax, ay);
		world_time += eb_clock() - t0;
#ifdef E_WORLD_PARTS
		if (eb_clock() - t0 > 6u * vc_period) {
			extern uint32_t e_world_parts[8];
			char t[160];
			snprintf(t, sizeof t, "world %lu at %lu: pick %lu things %lu eggs %lu (hatching %lu, kinds %lx) sprites %lu status %lu npcs %lu\n",
				tenths(eb_clock() - t0), (unsigned long) jag_ticks, tenths(e_world_parts[0]), tenths(e_world_parts[1]),
				tenths(e_world_parts[2]), tenths(e_world_parts[6]), (unsigned long) e_world_parts[7], tenths(e_world_parts[3]), tenths(e_world_parts[4]), tenths(e_world_parts[5]));
			DEBUG_TEXT(t);
		}
#endif
#ifdef ENGINE_FRAME_LOG
		fl_world += eb_clock() - t0;
#endif
	}
#ifdef ENGINE_BARK_TEST
	/* a line over mover 1 every two seconds, to see barks drawn */
	{
		static uint32_t said;
		if (world_clock() / 120 != said) {
			said = world_clock() / 120;
			e_bark(1, e_text(1, 128), 90);
		}
	}
#endif
	if (moved)
		e_follow(0);
}
#endif

/* The files read into the GameDrive's memory (the store, not yet the engine's, the room they come
 * through), a bar along the screen as they go; then a little of each read back to see it kept. */
/* ---- the loading screen: the intro's title card (STATIC/ENDSHAPE.FLX's forest, 18, and its
 * title, 13, at 160, 50; INTROPAL.DAT's palette 4), faded in, the bar on the grass below as the
 * card's data is copied, then faded out for the intro's own fade in. Read with the GameDrive's
 * own calls (before the engine is begun: its files not yet), drawn as the files have them. Not
 * the original's (it had no such wait): its own look kept. ---- */

static uint8_t *boot_room = store + 65536;      /* (past what rom_load reads into: its 16K and the
                                                 * check's; the spare room, once the engine has the store) */
#define BOOT_ROOM boot_room
#define BOOT_ROOM_SIZE 71168
#define boot_rgb (BOOT_ROOM + 69632)    /* (the palette and its fade, there too: not the statics) */
#define boot_shown (BOOT_ROOM + 70400)
static uint8_t boot_card, boot_light, boot_dark;
static uint32_t boot_from;

/* Entry n of a flex on the card into to (most bytes): its size, or 0. */
static uint32_t boot_flex(const char *name, int n, uint8_t *to, uint32_t most)
{
	uint16_t f = GD_FOpen(name, GD_FOPEN_READ);
	uint32_t size = 0;

	if ((int16_t) f < 0)
		return 0;
	uint32_t whole = GD_FSize(f);
	if ((uint32_t) (0x80 + 8 * n + 8) <= whole && (int16_t) GD_FSeek(f, GD_FSEEK_SET, 0x80 + 8 * n) >= 0
		&& (int16_t) GD_FRead(f, to, 8, GD_FREAD_CPU) >= 0) {
		uint32_t at = to[0] | to[1] << 8 | (uint32_t) to[2] << 16 | (uint32_t) to[3] << 24;
		size = to[4] | to[5] << 8 | (uint32_t) to[6] << 16 | (uint32_t) to[7] << 24;
		if (size == 0 || size > most || at + size > whole || (int16_t) GD_FSeek(f, GD_FSEEK_SET, (int32_t) at) < 0
			|| (int16_t) GD_FRead(f, to, size, GD_FREAD_CPU) < 0)
			size = 0;
	}
	GD_FClose(f);
	return size;
}

static void boot_palette(int level)
{
	for (int i = 0; i < 768; i++)
		boot_shown[i] = (uint8_t) (boot_rgb[i] * level / 60);
	set_palette(boot_shown);
}

/* The card drawn into the first frame: 1, or 0 when its data is not on the card (the plain
 * bar then). */
static int boot_open(void)
{
	uint8_t *forest = BOOT_ROOM, *title = BOOT_ROOM + 49152, *pal = BOOT_ROOM + 65536;
	uint32_t nf = boot_flex("U7/STATIC/ENDSHAPE.FLX", 18, forest, 49152);
	uint32_t nt = nf ? boot_flex("U7/STATIC/ENDSHAPE.FLX", 13, title, 16384) : 0;
	uint32_t np = nt ? boot_flex("U7/STATIC/INTROPAL.DAT", 4, pal, 2048) : 0;

	if (np < 1536)
		return 0;
	int best_light = -1, best_dark = 1 << 30;
	for (int i = 0; i < 256; i++) {
		int sum = 0;
		for (int c = 0; c < 3; c++) {
			boot_rgb[i * 3 + c] = pal[(i * 3 + c) * 2] & 63;   /* (little-endian words) */
			sum += boot_rgb[i * 3 + c];
		}
		if (i != 0 && sum > best_light)
			best_light = sum, boot_light = (uint8_t) i;
		if (i != 0 && sum < best_dark)
			best_dark = sum, boot_dark = (uint8_t) i;
	}
	memset(surfaces[0].pixels, 0, W * H);
	e_raw_shape_draw(&surfaces[0], forest, 0, 0, 0);
	e_raw_shape_draw(&surfaces[0], title, 0, 160, 50);
	boot_card = 1;
	boot_from = jag_ticks;
	boot_palette(0);
	return 1;
}

/* The bar (its frame dark, its fill light), the card faded in over its first second: drawn
 * again only as its fill grows, the palette only as the fade steps (a read each 16K: the 68000's
 * 768 divisions a time slowed the copy by half). */
static void boot_bar(uint32_t done, uint32_t total)
{
	static int drawn = -1, level = -1;
	uint8_t *pixels = surfaces[0].pixels;
	int x0 = 60, x1 = W - 61, y0 = H - 22, y1 = H - 16;
	int filled = total ? (int) ((uint64_t) done * (x1 - x0 - 3) / total) : 0;

	if (done == 0)
		drawn = level = -1;
	if (filled != drawn) {
		if (drawn < 0) {
			for (int x = x0; x <= x1; x++)
				pixels[y0 * W + x] = pixels[y1 * W + x] = boot_dark;
			for (int y = y0; y <= y1; y++)
				pixels[y * W + x0] = pixels[y * W + x1] = boot_dark;
			for (int y = y0 + 1; y < y1; y++)
				memset(pixels + y * W + x0 + 1, boot_dark, (size_t) (x1 - x0 - 1));
			drawn = 0;
		}
		for (int y = y0 + 1; y < y1; y++)
			memset(pixels + y * W + x0 + 2 + drawn, boot_light, (size_t) (filled - drawn));
		drawn = filled;
	}
	uint32_t gone = jag_ticks - boot_from;
	int l = gone >= 60 ? 60 : (int) gone;
	if (l != level) {
		level = l;
		boot_palette(l);
	}
}

/* Faded out (half a second), the frame cleared. */
static void boot_close(void)
{
	if (boot_card) {
		uint32_t from = jag_ticks;
		while (jag_ticks - from < 30)
			boot_palette(60 - (int) (jag_ticks - from) * 2);
		boot_palette(0);
		boot_card = 0;
	}
}

/* The shapes (0) and the game's speech (5) behind the intro and the menu, when there is a front
 * to read them behind. */
#if defined(ENGINE_NO_FRONT) || defined(ENGINE_NO_BACKGROUND)
#define ROM_BEHIND 0
#else
#define ROM_BEHIND (1 << 0 | 1 << 5)
#endif

static void rom_load(void)
{
	uint16_t gd[ROM_FILES];
	uint32_t size[ROM_FILES], total = 0, done = 0;
	uint8_t later = ROM_BEHIND;

	for (int r = 0; r < ROM_FILES; r++) {
		size[r] = 0;
		gd[r] = 0xffff;
		if (r == ROM_LATE)
			continue;           /* (read when the ending plays) */
#ifdef ENGINE_NO_MUSIC_PART     /* (a test: the music from the card all the time) */
		if (rom_files[r].first >= 0) {
			gd[r] = 0xffff;
			continue;
		}
#endif
		gd[r] = GD_FOpen(rom_files[r].name, GD_FOPEN_READ);
		if ((int16_t) gd[r] < 0)
			continue;
		size[r] = GD_FSize(gd[r]);
		rom_from[r] = 0;
		if (rom_files[r].last == -2)
			size[r] = size[r] >= rom_files[r].most ? rom_files[r].most : 0;
		else if (rom_files[r].first >= 0) {
			/* a part: its entries' place, from the file's table (little-endian place, size) */
			uint32_t k = (uint32_t) (rom_files[r].last - rom_files[r].first + 1);
			uint32_t first = 0, end = 0;
			if ((int16_t) GD_FSeek(gd[r], GD_FSEEK_SET, (int32_t) (0x80 + 8 * rom_files[r].first)) >= 0
				&& 0x80 + 8 * (rom_files[r].first + k) <= size[r]
				&& (int16_t) GD_FRead(gd[r], store, 8 * k, GD_FREAD_CPU) >= 0) {
				const uint8_t *t = store;
				first = t[0] | t[1] << 8 | (uint32_t) t[2] << 16 | (uint32_t) t[3] << 24;
				t += 8 * (k - 1);
				end = (t[0] | t[1] << 8 | (uint32_t) t[2] << 16 | (uint32_t) t[3] << 24)
					+ (t[4] | t[5] << 8 | (uint32_t) t[6] << 16 | (uint32_t) t[7] << 24);
			}
			rom_from[r] = first;
			size[r] = first != 0 && end > first && end <= size[r] ? end - first : 0;
		}
		if (size[r] == 0 || size[r] > rom_files[r].most) {
			GD_FClose(gd[r]);
			gd[r] = 0xffff;
			size[r] = 0;
			continue;
		}
		GD_FClose(gd[r]);       /* (opened one at a time below: the GameDrive takes five) */
		if (!(later >> r & 1))
			total += size[r];
	}
	if (total == 0)
		return;
#ifdef ENGINE_LOAD_PROBE
	lp_at[ROM_FILES] = jag_ticks;
#endif
	uint8_t *pixels = surfaces[0].pixels;
	if (boot_open()) {
		boot_bar(0, total);
		show(pixels);
	} else {
		volatile uint16_t *clut = (volatile uint16_t *) 0xF00400;
		clut[0] = 0x0000;
		clut[1] = 0x8420;           /* (grey, 5R 5B 6G: the palette is not read yet) */
		memset(pixels, 0, W * H);
		for (int x = 40; x < W - 40; x++)
			pixels[(H / 2 - 6) * W + x] = pixels[(H / 2 + 6) * W + x] = 1;
		for (int y = H / 2 - 6; y <= H / 2 + 6; y++)
			pixels[y * W + 40] = pixels[y * W + W - 41] = 1;
		show(pixels);
	}
again:
	for (int r = 0; r < ROM_FILES; r++) {
		if (size[r] == 0 || (later >> r & 1))
			continue;
		uint16_t g = GD_FOpen(rom_files[r].name, GD_FOPEN_READ);
		uint32_t whole = size[r];
		size[r] = 0;            /* (tried) */
		if ((int16_t) g < 0)
			continue;
		int ok = rom_from[r] == 0 || (int16_t) GD_FSeek(g, GD_FSEEK_SET, (int32_t) rom_from[r]) >= 0;
		GD_ROMWriteEnable(1);
		for (uint32_t at = 0; ok && at < whole; ) {
			uint32_t n = whole - at > READ_MOST ? READ_MOST : whole - at;
			if ((int16_t) GD_FRead(g, store, n, GD_FREAD_CPU) < 0) {
				ok = 0;
				break;
			}
			rom_copy(rom_files[r].start + at, NULL, store, n);
			at += n;
			done += n;
			/* the bar */
			if (boot_card)
				boot_bar(done, total);
			else {
				int filled = (int) ((uint64_t) done * (W - 84) / total);
				for (int y = H / 2 - 4; y <= H / 2 + 4; y++)
					memset(pixels + y * W + 42, 1, (size_t) filled);
			}
			if ((done & 0x3FFFF) < READ_MOST)
				show(pixels);
		}
		GD_ROMWriteEnable(0);
		for (uint16_t page = 1; page <= 5; page++)
			GD_ROMSetPage(page, page);      /* (banks 0-5 as they are) */
		/* kept? a stretch at the start and at the end read back against the card's */
		for (int k = 0; k < 2 && ok; k++) {
			uint32_t at = k ? (whole > 4096 ? whole - 4096 : 0) : 0;
			uint32_t n = whole - at < 4096 ? whole - at : 4096;
			if ((int16_t) GD_FSeek(g, GD_FSEEK_SET, (int32_t) (rom_from[r] + at)) < 0
				|| (int16_t) GD_FRead(g, store, n, GD_FREAD_CPU) < 0) {
				ok = 0;
				break;
			}
			rom_copy(rom_files[r].start + at, store + 8192, NULL, n);
			if (memcmp(store, store + 8192, n) != 0)
				ok = 0;
		}
#ifdef ENGINE_SOUND_PROBE
		/* (the probe's: a part read back whole, its 4K pieces not as the card's counted) */
		if (ok && rom_files[r].first >= 0) {
			probe_checked = 1;
			for (uint32_t at = 0; at < whole; at += 4096) {
				uint32_t n = whole - at < 4096 ? whole - at : 4096;
				if ((int16_t) GD_FSeek(g, GD_FSEEK_SET, (int32_t) (rom_from[r] + at)) < 0
					|| (int16_t) GD_FRead(g, store, n, GD_FREAD_CPU) < 0) {
					probe_bad++;
					continue;
				}
				rom_copy(rom_files[r].start + at, store + 8192, NULL, n);
				if (memcmp(store, store + 8192, n) != 0)
					probe_bad++;
			}
		}
#endif
		GD_FClose(g);
		if (ok)
			rom_size[r] = (int32_t) whole;
#ifdef ENGINE_LOAD_PROBE
		lp_at[r] = jag_ticks;
#endif
	}
#ifdef ENGINE_LOAD_PROBE
	lp_at[ROM_FILES + 1] = jag_ticks;
#endif
	if (later) {
		if (rom_size[1] >= 0) {
			/* the intro's are kept: the others behind it, there from now as far as they are read */
			for (int r = 0; r < ROM_FILES; r++)
				if ((later >> r & 1) && size[r] != 0) {
					rom_size[r] = (int32_t) size[r];
					rom_have[r] = 0;
					bg_todo |= (uint8_t) (1 << r);
				}
		} else {
			/* no intro in memory (not there, or not kept): all of it now, as before */
			later = 0;
#ifdef ENGINE_LOAD_PROBE
			lp_again = 1;
#endif
			for (int r = 0; r < ROM_FILES; r++)
				total += size[r];
			goto again;
		}
	}
	boot_close();
	memset(pixels, 0, W * H);
	show(pixels);
}

/* What the intro and the menu left unread, before the game: under the bar again (the title card
 * drawn in the spare room, when it is to be had). */
static void rom_finish(void)
{
	uint32_t total = 0, done = 0, room_size = 0;

	for (int r = 0; r < ROM_FILES; r++)
		if (bg_todo >> r & 1)
			total += (uint32_t) rom_size[r] - rom_have[r];
	if (total == 0) {
		while (rom_pump(sizeof bounce))
			;                   /* (the last one's check) */
		return;
	}
	uint8_t *room = e_spare_room(&room_size), *pixels = surfaces[0].pixels;
	if (room != NULL && room_size >= BOOT_ROOM_SIZE && gd_room()) {
		boot_room = room;
		if (boot_open()) {
			boot_bar(0, total);
			show(pixels);
		}
	}
	while (bg_todo) {
		int r = bg_r;
		uint32_t had = r >= 0 ? rom_have[r] : 0;
		rom_pump(sizeof bounce);
		eb_sound_service();
		if (r >= 0 && rom_have[r] > had && boot_card) {
			done += rom_have[r] - had;
			boot_bar(done, total);
			if ((done & 0x3FFFF) < sizeof bounce)
				show(pixels);
		}
	}
	if (boot_card) {
		boot_close();
		memset(pixels, 0, W * H);
		show(pixels);
	}
}

#if defined(ENGINE_SD_PROBE) || defined(ENGINE_BUS_PROBE) || defined(ENGINE_LOAD_PROBE)
/* The card's speed, for the emulator's model of it (-DENGINE_SD_PROBE; before anything else is
 * read, and no file left open after). Times in half lines (VC's count, 524 a frame: 31.8 us),
 * shown as rows of block digits, six a page, the pages turning every four seconds for ever; a
 * page's number is the count of blocks at the top left.
 *   page 1: 123456 (a check of the reading); half lines a frame as counted; GD_FOpen + GD_FClose,
 *           8 of them; the first 512 bytes after an open; 256 KB read 512 bytes a call; the same
 *           4096 a call
 *   page 2: 256 KB 32768 a call; the same from 4 MB into the file; 64 seeks alone; 64 seeks each
 *           with a 512-byte read; 256 KB in one call; the file's size in KB */
static uint32_t sd_vi;          /* VC's count at the blank's interrupt */

static uint32_t sd_now(void)
{
	uint32_t t, v;

	do {
		t = jag_ticks;
		v = *(volatile uint16_t *) VC & 0x7ff;
	} while (t != jag_ticks);
	return t * 524 + (v + 524 - sd_vi) % 524;
}

static void sd_digit(uint8_t *px, int x, int y, int d)
{
	static const uint16_t rows[10] = { 075557, 022222, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717 };

	for (int r = 0; r < 5; r++)
		for (int c = 0; c < 3; c++)
			if (rows[d] >> (12 - 3 * r) >> (2 - c) & 1)
				for (int yy = 0; yy < 5; yy++)
					memset(px + (y + r * 5 + yy) * W + x + c * 5, 1, 5);
}

#ifdef ENGINE_LOAD_PROBE
/* The load behind the intro, timed on the console (-DENGINE_LOAD_PROBE; after the bar, in place
 * of the game). Rows as the card's probe shows them, two pages.
 *   page 1: 123456; blanks from the bar's start to INTRO.FLX read and checked; to ENDSHAPE.FLX;
 *           to the music's part; to the last; 1000 + 100 when all was read under the bar after
 *           all (the intro's not kept) + 1 INTRO kept + 2 ENDSHAPE + 4 the music
 *   page 2: 64 pieces of 4K read behind, in half lines: the card's reads; the GameDrive's memory
 *           made writable; the copies; made read-only again; then 10000 + 1000 when the
 *           intro's pages showed the card's INTRO.FLX + 100 when they still did after the memory
 *           was made writable and back + 10 when the intro's data in memory summed the same
 *           after 64 pieces more were written + 1 after 64 more written with the intro's pages
 *           shown (11111: all well); 1000 + 100 when the last 256 bytes of the intro's first
 *           bank (written at $DFFF00, BUTCH's place) are the card's + the pieces of the first
 *           64 that read back other than the card's (1100: all well) */
static void load_probe(void)
{
	static uint8_t pal[768];
	uint32_t v[12], t;
	uint8_t a[64], b[64];

	memset(v, 0, sizeof v);
	for (t = jag_ticks; t == jag_ticks; )
		;
	sd_vi = *(volatile uint16_t *) VC & 0x7ff;
	v[0] = 123456;
	v[1] = lp_at[1] - lp_at[ROM_FILES];
	v[2] = lp_at[2] - lp_at[ROM_FILES];
	v[3] = lp_at[3] - lp_at[ROM_FILES];
	v[4] = lp_at[ROM_FILES + 1] - lp_at[ROM_FILES];
	v[5] = 1000 + 100 * lp_again + (rom_size[1] >= 0) + 2 * (rom_size[2] >= 0) + 4 * (rom_size[3] >= 0);
	for (int k = 0; k < 64 && bg_todo; k++)
		rom_pump(sizeof bounce);
	for (int k = 0; k < 4; k++)
		v[6 + k] = lp_split[k];
	v[10] = 10000;
	if (rom_size[1] >= 64) {
		uint16_t f = GD_FOpen(rom_files[1].name, GD_FOPEN_READ);
		uint32_t sum[3];
		memset(bounce, 0, 64);
		if (!(f & 0x8000)) {
			GD_FRead(f, bounce, 64, GD_FREAD_CPU);
			GD_FClose(f);
		}
		eb_intro_memory(1);
		memcpy(a, (const uint8_t *) 0x900000, 64);
		v[10] += 1000 * (memcmp(a, bounce, 64) == 0);
		GD_ROMWriteEnable(1);
		GD_ROMWriteEnable(0);
		memcpy(b, (const uint8_t *) 0x900000, 64);
		v[10] += 100 * (memcmp(a, b, 64) == 0);
		eb_intro_memory(0);
		/* the intro's data summed (through its pages: page 5's last 256 bytes are BUTCH's):
		 * as read; after 64 pieces more written with the pages as they are; after 64 more
		 * with the intro's shown, as behind the intro */
		for (int k = 0; k < 3; k++) {
			if (k == 2)
				eb_intro_memory(1);
			for (int i = 0; k && i < 64 && bg_todo; i++)
				rom_pump(sizeof bounce);
			eb_intro_memory(1);
			const uint32_t *w = (const uint32_t *) 0x900000;
			sum[k] = 0;
			for (uint32_t i = 0; i < (uint32_t) rom_size[1] / 4; i++)
				sum[k] = (sum[k] << 1 | sum[k] >> 31) + w[i];
			eb_intro_memory(0);
			load_trace('S', k, sum[k]);
		}
		v[10] += 10 * (sum[1] == sum[0]) + (sum[2] == sum[0]);
		/* a bank's last 256 bytes, written through page 5 at $DFFF00: kept? */
		v[11] = 1000;
		f = GD_FOpen(rom_files[1].name, GD_FOPEN_READ);
		if (!(f & 0x8000) && rom_size[1] >= 0x100000 && (int16_t) GD_FSeek(f, GD_FSEEK_SET, 0xFFF00) >= 0
			&& (int16_t) GD_FRead(f, bounce, 256, GD_FREAD_CPU) >= 0) {
			eb_intro_memory(1);
			v[11] += 100 * (memcmp(bounce, (const uint8_t *) 0x9FFF00, 256) == 0);
			eb_intro_memory(0);
		}
		if (!(f & 0x8000))
			GD_FClose(f);
	}
	if (v[11] == 0)
		v[11] = 1000;
	{
		uint16_t f = GD_FOpen(rom_files[0].name, GD_FOPEN_READ);
		for (uint32_t at = 0; at < 64 * 4096 && at < rom_have[0]; at += 4096) {
			if ((f & 0x8000) || (int16_t) GD_FRead(f, bounce, 2048, GD_FREAD_CPU) < 0
				|| (int16_t) GD_FSeek(f, GD_FSEEK_SET, (int32_t) (at + 4096)) < 0) {
				v[11]++;
				continue;
			}
			rom_copy(rom_files[0].start + at, bounce + 2048, NULL, 2048);
			v[11] += memcmp(bounce, bounce + 2048, 2048) != 0;
		}
		if (!(f & 0x8000))
			GD_FClose(f);
	}
	if ((int16_t) bg_gd >= 0)
		GD_FClose(bg_gd);       /* (no file left open: the next upload) */
	bg_gd = 0xffff;
	pal[3] = pal[4] = pal[5] = 63;
	set_palette(pal);
	for (uint32_t page = 0; ; page++) {
		uint8_t *px = surfaces[0].pixels;
		memset(px, 0, (size_t) W * H);
		for (uint32_t k = 0; k <= page % 2; k++)
			for (int yy = 0; yy < 6; yy++)
				memset(px + (2 + yy) * W + 8 + k * 12, 1, 8);
		for (int r = 0; r < 6; r++) {
			uint32_t n = v[page % 2 * 6 + r];
			for (int d = 5; d >= 0; d--, n /= 10)
				sd_digit(px, 40 + d * 22, 14 + r * 30, (int) (n % 10));
		}
		show(px);
		for (uint32_t k = jag_ticks; jag_ticks - k < 240; )
			;
	}
}
#endif

#ifdef ENGINE_SD_PROBE
static void sd_probe(void)
{
	static uint8_t pal[768];
	static const char name[] = "U7/ENGINE/SHAPES.FLX";
	uint32_t v[12], t;
	uint8_t *buf = store;
	uint16_t f;

	pal[3] = pal[4] = pal[5] = 63;
	memset(surfaces[0].pixels, 0, (size_t) W * H);
	show(surfaces[0].pixels);
	set_palette(pal);
	for (t = jag_ticks; t == jag_ticks; )
		;
	sd_vi = *(volatile uint16_t *) VC & 0x7ff;
	memset(v, 0, sizeof v);
	v[0] = 123456;
	t = sd_now();
	for (uint32_t k = jag_ticks; jag_ticks - k < 60; )
		;
	v[1] = (sd_now() - t) / 60;
	t = sd_now();
	for (int k = 0; k < 8; k++) {
		f = GD_FOpen(name, GD_FOPEN_READ);
		GD_FClose(f);
	}
	v[2] = sd_now() - t;
	f = GD_FOpen(name, GD_FOPEN_READ);
	if (!(f & 0x8000)) {
		uint32_t size = GD_FSize(f), seed = 12345;
		t = sd_now();
		GD_FRead(f, buf, 512, GD_FREAD_CPU);
		v[3] = sd_now() - t;
		GD_FSeek(f, GD_FSEEK_SET, 0);
		t = sd_now();
		for (int k = 0; k < 512; k++)
			GD_FRead(f, buf, 512, GD_FREAD_CPU);
		v[4] = sd_now() - t;
		GD_FSeek(f, GD_FSEEK_SET, 0x100000);
		t = sd_now();
		for (int k = 0; k < 64; k++)
			GD_FRead(f, buf, 4096, GD_FREAD_CPU);
		v[5] = sd_now() - t;
		GD_FSeek(f, GD_FSEEK_SET, 0x200000);
		t = sd_now();
		for (int k = 0; k < 8; k++)
			GD_FRead(f, buf, 32768, GD_FREAD_CPU);
		v[6] = sd_now() - t;
		GD_FSeek(f, GD_FSEEK_SET, 0x400000);
		t = sd_now();
		for (int k = 0; k < 8; k++)
			GD_FRead(f, buf, 32768, GD_FREAD_CPU);
		v[7] = sd_now() - t;
		t = sd_now();
		for (int k = 0; k < 64; k++) {
			seed = seed * 1103515245u + 12345u;
			GD_FSeek(f, GD_FSEEK_SET, (int32_t) ((seed >> 8) % (size - 4096) & ~511u));
		}
		v[8] = sd_now() - t;
		t = sd_now();
		for (int k = 0; k < 64; k++) {
			seed = seed * 1103515245u + 12345u;
			GD_FSeek(f, GD_FSEEK_SET, (int32_t) ((seed >> 8) % (size - 4096) & ~511u));
			GD_FRead(f, buf, 512, GD_FREAD_CPU);
		}
		v[9] = sd_now() - t;
		v[11] = size >> 10;
		/* (shown so far, in case the last hangs) */
		GD_FSeek(f, GD_FSEEK_SET, 0x300000);
		t = sd_now();
		GD_FRead(f, buf, 262144, GD_FREAD_CPU);
		v[10] = sd_now() - t;
		GD_FClose(f);
	}
#if ENGINE_SD_PROBE == 2
	/* The second round: the GameDrive's GPU reads (its README: a handler of 224 bytes put in the
	 * GPU's RAM, the GPU running with the DSP's interrupt on, Jerry's external interrupt on; 32
	 * bytes an interrupt). The marks at the top left of a black screen say how far it came, should
	 * a call not come back: 1 before the handler is put in, 2 the GPU started, 3 to 5 before each
	 * read. Page 1: 123456; half lines a frame; 256 KB read by the CPU 32768 a call (as round 1);
	 * by the GPU 4096 a call; 32768 a call; in one call. Page 2: 1001 when the GPU's 256 KB is
	 * the CPU's (1000: not); 1 MB by the GPU in one call; the rest 0. */
	{
		extern void GD_InitGPURead(void *buffer, uint16_t flags) __asm__("_GD_InitGPURead");
		volatile uint32_t *gram = (volatile uint32_t *) 0xF03100;
		uint8_t *px = surfaces[0].pixels;
		uint32_t sum_cpu = 0, sum_gpu = 0;
#define SD_MARK(n) do { memset(px, 0, (size_t) W * H); for (int kk = 0; kk < (n); kk++) for (int yy = 0; yy < 6; yy++) memset(px + (2 + yy) * W + 8 + kk * 12, 1, 8); show(px); } while (0)
		memset(v, 0, sizeof v);
		v[0] = 123456;
		v[1] = 524;
		f = GD_FOpen(name, GD_FOPEN_READ);
		GD_FSeek(f, GD_FSEEK_SET, 0x200000);
		t = sd_now();
		for (int k = 0; k < 8; k++)
			GD_FRead(f, buf + k * 32768, 32768, GD_FREAD_CPU);
		v[2] = sd_now() - t;
		for (uint32_t k = 0; k < 262144; k += 4)
			sum_cpu += *(uint32_t *) (buf + k);
		SD_MARK(1);
		G_CTRL = 0;
		GD_InitGPURead((void *) 0xF03200, 1);   /* (GD_GPU_READ_FAST) */
		/* the GPU idle with its stack set: movei #$F03F00,r31 / jr self / nop */
		gram[0] = 0x981F3F00UL;
		gram[1] = 0x00F0D7E0UL;
		gram[2] = 0xE400E400UL;
		*(volatile uint16_t *) 0xF10020 = 0x0001;   /* (J_INT: the external interrupt on) */
		G_FLAGS = 0x00000020UL;                     /* (G_DSPENA) */
		G_PC = 0xF03100;
		G_CTRL = 1;
		SD_MARK(2);
		GD_FSeek(f, GD_FSEEK_SET, 0x200000);
		SD_MARK(3);
		t = sd_now();
		for (int k = 0; k < 64; k++)
			GD_FRead(f, buf + 262144 + k * 4096, 4096, 1);
		v[3] = sd_now() - t;
		for (uint32_t k = 0; k < 262144; k += 4)
			sum_gpu += *(uint32_t *) (buf + 262144 + k);
		GD_FSeek(f, GD_FSEEK_SET, 0x200000);
		SD_MARK(4);
		t = sd_now();
		for (int k = 0; k < 8; k++)
			GD_FRead(f, buf + 262144 + k * 32768, 32768, 1);
		v[4] = sd_now() - t;
		GD_FSeek(f, GD_FSEEK_SET, 0x200000);
		SD_MARK(5);
		t = sd_now();
		GD_FRead(f, buf + 262144, 262144, 1);
		v[5] = sd_now() - t;
		v[6] = 1000 + (sum_gpu == sum_cpu);
		GD_FSeek(f, GD_FSEEK_SET, 0x100000);
		t = sd_now();
		GD_FRead(f, buf, 1048576, 1);
		v[7] = sd_now() - t;
		GD_FClose(f);
		G_CTRL = 0;
	}
#endif
	for (uint32_t page = 0; ; page++) {
		uint8_t *px = surfaces[0].pixels;
		memset(px, 0, (size_t) W * H);
		for (uint32_t k = 0; k <= page % 2; k++)
			for (int yy = 0; yy < 6; yy++)
				memset(px + (2 + yy) * W + 8 + k * 12, 1, 8);
		for (int r = 0; r < 6; r++) {
			uint32_t n = v[page % 2 * 6 + r];
			for (int d = 5; d >= 0; d--, n /= 10)
				sd_digit(px, 40 + d * 22, 14 + r * 30, (int) (n % 10));
		}
		show(px);
		for (uint32_t k = jag_ticks; jag_ticks - k < 240; )
			;
	}
}
#endif

#ifdef ENGINE_BUS_PROBE
/* The bus's timing, for the emulators' models of it (-DENGINE_BUS_PROBE; before anything is
 * read from the card). Times in half lines (31.8 us) unless said; shown as the card's probe
 * shows its, six a page, six pages, a page's number the blocks at the top left.
 *  1: 123456; half lines a frame; then the 68000 running 200000 turns of a loop in ROM, the
 *     screen blank: registers only; reading a long of RAM a turn; writing one; reading ROM
 *  2: the same four with the loop in RAM; then registers only with one 320x200 8-bit bitmap
 *     shown, the loop in ROM, and in RAM
 *  3: the blitter, the screen blank, 320x100 of 8-bit pixels: a fill a phrase at a time; a
 *     copy; a copy that reads its destination too; a fill a pixel at a time; then 256 fills of
 *     8x8, and 256 copies of 8x8
 *  4: 16-bit pixels, 320x100: a fill, a copy; 8-bit with the bitmap shown: the fill, the copy;
 *     64x64 of 8-bit, blank: a fill, a copy
 *  5: the registers loop in ROM (blank) while the GPU spins in its own RAM; while it reads a
 *     long of main RAM a turn; its turns then, in hundreds; the same three for the DSP
 *  6: the loop while both read main RAM; the GPU's turns, the DSP's (hundreds); the GPU's
 *     turns with no main RAM read, over the loop alone; the DSP's; 654321 */
static const uint16_t loop_reg[] = { 0x202F, 0x0004, 0x5380, 0x66FC, 0x4E75 };
static const uint16_t loop_read[] = { 0x202F, 0x0004, 0x206F, 0x0008, 0x2210, 0x5380, 0x66FA, 0x4E75 };
static const uint16_t loop_write[] = { 0x202F, 0x0004, 0x206F, 0x0008, 0x2081, 0x5380, 0x66FA, 0x4E75 };
static const uint32_t rom_long[2] = { 0x12345678, 0x9ABCDEF0 };
typedef void (*BusLoop)(uint32_t n, const void *at);

static uint32_t bus_time(const uint16_t *code, uint32_t n, const void *at)
{
	uint32_t t = sd_now();

	((BusLoop) (uint32_t) code)(n, at);
	return sd_now() - t;
}

#define PIXEL16 0x00000020UL
#define DSTEN 0x00000008UL

/* A blit of w by h at pixels of size flag (PIXEL8, PIXEL16), stepping xadd, with command cmd:
 * the time till the blitter is idle again. */
static uint32_t bus_blit(uint32_t size, uint32_t xadd, uint32_t cmd, uint16_t w, uint16_t h, int times)
{
	uint8_t *dst = store + 65536, *src = store + 262144;
	uint32_t t = sd_now();

	for (int k = 0; k < times; k++) {
		BREG(A1_BASE) = (uint32_t) dst;
		BREG(A1_FLAGS) = size | width_code(320) | xadd;
		BREG(A1_CLIP) = 0;
		BREG(A1_PIXEL) = 0;
		BREG(A1_STEP) = 1UL << 16 | (uint16_t) -w;
		BREG(A2_BASE) = (uint32_t) src;
		BREG(A2_FLAGS) = size | width_code(320) | xadd;
		BREG(A2_PIXEL) = 0;
		BREG(A2_STEP) = 1UL << 16 | (uint16_t) -w;
		BREG(B_PATD) = 0x01010101UL;
		BREG(B_PATD + 4) = 0x01010101UL;
		BREG(B_COUNT) = (uint32_t) h << 16 | w;
		BREG(B_CMD) = cmd;
		while (!(BREG(B_CMD) & 1))
			;
	}
	return sd_now() - t;
}

/* A program for the GPU (at $F03000) or the DSP ($F1B000): its turns counted in r3, kept at the
 * end of its RAM ($..3F00, $..BF00); with a long of main RAM read each turn (dram), or a nop in
 * its place; or (spin) a jump to itself. Started. */
static void bus_risc(int dsp, int spin, int dram)
{
	volatile uint32_t *ram = (volatile uint32_t *) (dsp ? 0xF1B000 : 0xF03000);
	uint32_t count = dsp ? 0xF1BF00 : 0xF03F00, at = (uint32_t) (store + 131072);
	uint16_t p[16];
	int n = 0;

	if (spin) {
		p[n++] = 0xD7E0;        /* jr T,self */
		p[n++] = 0xE400;        /* nop */
	} else {
		p[n++] = 0x9801, p[n++] = (uint16_t) at, p[n++] = (uint16_t) (at >> 16);         /* movei #at,r1 */
		p[n++] = 0x9803, p[n++] = 0, p[n++] = 0;                                         /* movei #0,r3 */
		p[n++] = 0x9804, p[n++] = (uint16_t) count, p[n++] = (uint16_t) (count >> 16);   /* movei #count,r4 */
		p[n++] = dram ? 0xA422 : 0xE400;    /* loop: load (r1),r2 (or nop) */
		p[n++] = 0x0823;                    /* addq #1,r3 */
		p[n++] = 0xD7A0;                    /* jr T,loop */
		p[n++] = 0xBC83;                    /* store r3,(r4) */
		p[n++] = 0xE400;
	}
	while (n & 1)
		p[n++] = 0xE400;
	*(volatile uint32_t *) count = 0;
	for (int k = 0; k < n; k += 2)
		ram[k / 2] = (uint32_t) p[k] << 16 | p[k + 1];
	if (dsp) {
		D_PC = 0xF1B000;
		D_CTRL = 1;
	} else {
		G_PC = 0xF03000;
		G_CTRL = 1;
	}
}

static uint32_t bus_risc_stop(int dsp)
{
	if (dsp)
		D_CTRL = 0;
	else
		G_CTRL = 0;
	return *(volatile uint32_t *) (dsp ? 0xF1BF00 : 0xF03F00) / 100;
}

static void bus_blank(void)
{
	/* (the objects' first made a stop: nothing drawn, the object processor off the bus) */
	static uint32_t blank[3] __attribute__((aligned(16))) = { 2, 0, 4 };

	jag_vbl_list = blank;
	for (uint32_t k = jag_ticks; jag_ticks - k < 3; )
		;
}

#if ENGINE_BUS_PROBE == 2
/* (the second round's, run from RAM with interrupts off: the ROM's speed set (MEMCON1), count
 * longs of ROM from "at" summed, the speed put back; the sum) */
static const uint16_t rom_sum[] = { 0x40E7, 0x007C, 0x0700, 0x322F, 0x0008, 0x3279, 0x00F0, 0x0000,
	0x33C1, 0x00F0, 0x0000, 0x206F, 0x000A, 0x202F, 0x000E, 0x7200, 0xD298, 0x5380, 0x66FA,
	0x33C9, 0x00F0, 0x0000, 0x2001, 0x46DF, 0x4E75 };
typedef uint32_t (*RomSum)(uint32_t memcon, const void *at, uint32_t count);
#endif

static void bus_probe(void)
{
	static uint8_t pal[768];
	static uint32_t v[36];
	uint16_t *ram_code = (uint16_t *) store;
	const uint32_t n = 200000;
	uint32_t t;

	pal[3] = pal[4] = pal[5] = 63;
	memset(surfaces[0].pixels, 0, (size_t) W * H);
	show(surfaces[0].pixels);
	set_palette(pal);
	for (t = jag_ticks; t == jag_ticks; )
		;
	sd_vi = *(volatile uint16_t *) VC & 0x7ff;
	v[0] = 123456;
	t = sd_now();
	for (uint32_t k = jag_ticks; jag_ticks - k < 60; )
		;
	v[1] = (sd_now() - t) / 60;
	memcpy(ram_code, loop_reg, sizeof loop_reg);
	memcpy(ram_code + 16, loop_read, sizeof loop_read);
	memcpy(ram_code + 32, loop_write, sizeof loop_write);
	bus_blank();
#if ENGINE_BUS_PROBE == 2
	/* The second round. Page 1: 123456; half lines a frame; MEMCON1 as it is; then, for the ROM's
	 * speed set to 0, 1 and 2 (10, 8 and 6 clocks an access): the time to sum 4096 longs of ROM,
	 * in half lines, times 10, plus 1 when the sum is the one at the speed it was (the ROM read
	 * right). Page 2: the same for speed 3 (5 clocks); then blits repeated for a finer time, the
	 * screen blank, 8-bit: 32 fills of 320x100; 16 copies; 16 copies reading the destination;
	 * 8 fills a pixel at a time; 256 fills of 1x1 (what a blit costs with nothing to do).
	 * Page 3: 16-bit: 32 fills of 320x100, 8 copies; 8-bit: 64 fills of 64x64, 64 copies;
	 * 256 fills of 320x1, 256 copies of 320x1. Page 4: 64 fills of 8x100, 64 copies of 8x100;
	 * 16 copies of 320x100 with the bitmap shown; 32 fills with it; 0; 654321. */
	{
		uint16_t memcon = *(volatile uint16_t *) 0xF00000;
		RomSum sum = (RomSum) (uint32_t) (ram_code + 64);
		const void *rom = (const void *) 0x802000;
		uint32_t right;
		memcpy(ram_code + 64, rom_sum, sizeof rom_sum);
		v[2] = memcon;
		right = sum(memcon, rom, 4096);
		for (uint32_t speed = 0; speed < 4; speed++) {
			uint32_t v0, v1, got;
			for (t = jag_ticks; t == jag_ticks; )
				;
			v0 = *(volatile uint16_t *) VC & 0x7ff;
			got = sum((uint32_t) ((memcon & ~0x18u) | speed << 3), rom, 4096);
			v1 = *(volatile uint16_t *) VC & 0x7ff;
			v[3 + speed] = ((v1 + 524 - v0) % 524) * 10 + (got == right);
		}
		v[7] = bus_blit(PIXEL8, XADDPHR, PATDSEL | UPDA1, 320, 100, 32);
		v[8] = bus_blit(PIXEL8, XADDPHR, SRCEN | UPDA1 | UPDA2 | LFU_REPLACE, 320, 100, 16);
		v[9] = bus_blit(PIXEL8, XADDPHR, SRCEN | DSTEN | UPDA1 | UPDA2 | LFU_REPLACE, 320, 100, 16);
		v[10] = bus_blit(PIXEL8, XADDPIX, PATDSEL | UPDA1, 320, 100, 8);
		v[11] = bus_blit(PIXEL8, XADDPHR, PATDSEL | UPDA1, 1, 1, 256);
		v[12] = bus_blit(PIXEL16, XADDPHR, PATDSEL | UPDA1, 320, 100, 32);
		v[13] = bus_blit(PIXEL16, XADDPHR, SRCEN | UPDA1 | UPDA2 | LFU_REPLACE, 320, 100, 8);
		v[14] = bus_blit(PIXEL8, XADDPHR, PATDSEL | UPDA1, 64, 64, 64);
		v[15] = bus_blit(PIXEL8, XADDPHR, SRCEN | UPDA1 | UPDA2 | LFU_REPLACE, 64, 64, 64);
		v[16] = bus_blit(PIXEL8, XADDPHR, PATDSEL | UPDA1, 320, 1, 256);
		v[17] = bus_blit(PIXEL8, XADDPHR, SRCEN | UPDA1 | UPDA2 | LFU_REPLACE, 320, 1, 256);
		v[18] = bus_blit(PIXEL8, XADDPHR, PATDSEL | UPDA1, 8, 100, 64);
		v[19] = bus_blit(PIXEL8, XADDPHR, SRCEN | UPDA1 | UPDA2 | LFU_REPLACE, 8, 100, 64);
		show(surfaces[0].pixels);
		for (uint32_t k = jag_ticks; jag_ticks - k < 3; )
			;
		v[20] = bus_blit(PIXEL8, XADDPHR, SRCEN | UPDA1 | UPDA2 | LFU_REPLACE, 320, 100, 16);
		v[21] = bus_blit(PIXEL8, XADDPHR, PATDSEL | UPDA1, 320, 100, 32);
		v[23] = 654321;
		goto pages;
	}
#endif
#if ENGINE_BUS_PROBE == 3
	goto risc;                  /* (the third: only page 5 and 6's, for fitting an emulator quickly) */
#endif
	v[2] = bus_time(loop_reg, n, NULL);
	v[3] = bus_time(loop_read, n, store + 4096);
	v[4] = bus_time(loop_write, n, store + 4096);
	v[5] = bus_time(loop_read, n, rom_long);
	v[6] = bus_time(ram_code, n, NULL);
	v[7] = bus_time(ram_code + 16, n, store + 4096);
	v[8] = bus_time(ram_code + 32, n, store + 4096);
	v[9] = bus_time(ram_code + 16, n, rom_long);
	show(surfaces[0].pixels);
	for (uint32_t k = jag_ticks; jag_ticks - k < 3; )
		;
	v[10] = bus_time(loop_reg, n, NULL);
	v[11] = bus_time(ram_code, n, NULL);
	bus_blank();
	v[12] = bus_blit(PIXEL8, XADDPHR, PATDSEL | UPDA1, 320, 100, 1);
	v[13] = bus_blit(PIXEL8, XADDPHR, SRCEN | UPDA1 | UPDA2 | LFU_REPLACE, 320, 100, 1);
	v[14] = bus_blit(PIXEL8, XADDPHR, SRCEN | DSTEN | UPDA1 | UPDA2 | LFU_REPLACE, 320, 100, 1);
	v[15] = bus_blit(PIXEL8, XADDPIX, PATDSEL | UPDA1, 320, 100, 1);
	v[16] = bus_blit(PIXEL8, XADDPHR, PATDSEL | UPDA1, 8, 8, 256);
	v[17] = bus_blit(PIXEL8, XADDPHR, SRCEN | UPDA1 | UPDA2 | LFU_REPLACE, 8, 8, 256);
	v[18] = bus_blit(PIXEL16, XADDPHR, PATDSEL | UPDA1, 320, 100, 1);
	v[19] = bus_blit(PIXEL16, XADDPHR, SRCEN | UPDA1 | UPDA2 | LFU_REPLACE, 320, 100, 1);
	show(surfaces[0].pixels);
	for (uint32_t k = jag_ticks; jag_ticks - k < 3; )
		;
	v[20] = bus_blit(PIXEL8, XADDPHR, PATDSEL | UPDA1, 320, 100, 1);
	v[21] = bus_blit(PIXEL8, XADDPHR, SRCEN | UPDA1 | UPDA2 | LFU_REPLACE, 320, 100, 1);
	bus_blank();
	v[22] = bus_blit(PIXEL8, XADDPHR, PATDSEL | UPDA1, 64, 64, 1);
	v[23] = bus_blit(PIXEL8, XADDPHR, SRCEN | UPDA1 | UPDA2 | LFU_REPLACE, 64, 64, 1);
#if ENGINE_BUS_PROBE == 3
risc:
#endif
	for (int dsp = 0; dsp < 2; dsp++) {
		bus_risc(dsp, 1, 0);
		v[24 + dsp * 3] = bus_time(loop_reg, n, NULL);
		bus_risc_stop(dsp);
		bus_risc(dsp, 0, 1);
		v[25 + dsp * 3] = bus_time(loop_reg, n, NULL);
		v[26 + dsp * 3] = bus_risc_stop(dsp);
	}
	bus_risc(0, 0, 1);
	bus_risc(1, 0, 1);
	v[30] = bus_time(loop_reg, n, NULL);
	v[31] = bus_risc_stop(0);
	v[32] = bus_risc_stop(1);
	for (int dsp = 0; dsp < 2; dsp++) {
		bus_risc(dsp, 0, 0);
		bus_time(loop_reg, n, NULL);
		v[33 + dsp] = bus_risc_stop(dsp);
	}
	v[35] = 654321;
#if ENGINE_BUS_PROBE == 2
pages:
#endif
	for (uint32_t page = 0; ; page++) {
		uint8_t *px = surfaces[0].pixels;
		memset(px, 0, (size_t) W * H);
		for (uint32_t k = 0; k <= page % 6; k++)
			for (int yy = 0; yy < 6; yy++)
				memset(px + (2 + yy) * W + 8 + k * 12, 1, 8);
		for (int r = 0; r < 6; r++) {
			uint32_t x = v[page % 6 * 6 + r];
			for (int d = 5; d >= 0; d--, x /= 10)
				sd_digit(px, 40 + d * 22, 14 + r * 30, (int) (x % 10));
		}
		show(px);
		for (uint32_t k = jag_ticks; jag_ticks - k < 240; )
			;
	}
}
#endif
#endif


#ifdef ENGINE_ARITH_CHECK
/* (a test: the 68000 forms of rnd's and the palette step's arithmetic against the C ones) */
static void arith_check(void)
{
	extern void e_world_seed(uint32_t seed);
	extern int rnd(int n);
	uint32_t c = 0x5eed, bad = 0, n = 0;
	char t[80];
	e_world_seed(c);
	for (uint32_t i = 0; i < 200000; i++, n++) {
		int m = (int) (i % 4000) + 1;
		c = c * 1103515245u + 12345u;
		if (rnd(m) != (int) ((c >> 16) % (uint32_t) m))
			bad++;
	}
	uint32_t pbad = 0;
	for (int d = -255; d <= 255; d++)
		for (int steps = 1; steps <= 60; steps++)
			for (int k = 0; k <= steps; k++) {
				int32_t v = (int16_t) d;
				__asm__ ("muls.w %1,%0" : "+d" (v) : "d" ((int16_t) k));
				__asm__ ("divs.w %1,%0" : "+d" (v) : "d" ((int16_t) steps));
				if ((int16_t) v != d * k / steps)
					pbad++;
			}
	snprintf(t, sizeof t, "arith check: rnd %lu of %lu differ; palette %lu differ\n", (unsigned long) bad,
		(unsigned long) n, (unsigned long) pbad);
	DEBUG_TEXT(t);
	e_world_seed(0x5eed);
}
#endif

void jag_main(void)
{
#ifdef ENGINE_TOUR
	/* a tour of Britain: east along a street, then south, then back */
	static const struct { int8_t dx, dy; int16_t n; } tour[] = {
		{ 1, 0, 64 }, { 0, 1, 48 }, { -1, 0, 64 }, { 0, -1, 48 },
	};
#endif
	char text[320];
	int16_t x = 880, y = 1330;
	struct { int16_t x, y; int dir; } walker[E_MOVERS];
	int nm = 12, leg = 0, step = 0, r;
	uint32_t frame = 0, mark_ticks, mark_frame = 0, last_shown, worst = 0;

	GD_Install(gd_bios);
	e_surface_rows(&surfaces[0]);
	shown_tick = jag_ticks - 1;
	video_init();
	STAGE(0xF800);
#ifdef ENGINE_FAULTS
	faults_catch();
#endif
	jag_vbl_hook = pad_vbl;     /* (the pad read each blank from now on) */
#ifdef ENGINE_SD_PROBE
	sd_probe();
#endif
#ifdef ENGINE_BUS_PROBE
	bus_probe();
#endif
	rom_load();
#ifdef ENGINE_LOAD_PROBE
	load_probe();
#endif
#ifdef ENGINE_ROM_SPEED
	/* The cartridge read faster (MEMCON1's ROM speed: 0, the BIOS's, 10 clocks an access; 1: 8;
	 * 2: 6; 3: 5). The engine runs from the cartridge and draws its shapes from the GameDrive's
	 * memory there, so each step is 2 clocks off every such access. On the console tried
	 * (probe-results): 1 and 2 read right, 3 did not. Set only once the card's data is in the
	 * GameDrive's memory: set before, at 1, the console stopped a fifth of the way through that
	 * (the writes there, it seems, want the BIOS's speed). A test build's until it has been played. */
	*(volatile uint16_t *) 0xF00000 = (uint16_t) ((*(volatile uint16_t *) 0xF00000 & ~0x18u) | (ENGINE_ROM_SPEED & 3) << 3);
#endif
#ifdef ENGINE_ARITH_CHECK
	arith_check();
#endif
	if ((r = e_init("U7/", store, sizeof store)) != 0) {
		snprintf(text, sizeof text, "e_init failed: %d\n", r);
		STAGE(0xFFC0);
		DEBUG_TEXT(text);
		for (;;)
			;
	}
#ifdef ENGINE_STAGES
	staging = 0;
#ifdef ENGINE_LOAD_STAGES
	stage(0xFFFF);
#endif
#endif
	snprintf(text, sizeof text, "shape pool %luK of %luK\n", (unsigned long) e_pool_size() / 1024,
		(unsigned long) sizeof store / 1024);
	DEBUG_TEXT(text);
#ifdef ENGINE_STAGES
	stage(0x07FF);              /* cyan: loaded (a second) */
	for (uint32_t t = jag_ticks; jag_ticks - t < 60; )
		;
#endif
	set_palette(e_palette());
	sound_init();
	if (jag_vbl_hook == NULL)
		jag_vbl_hook = sound_vbl;   /* (the rings topped up each blank, the intro's too) */
#ifdef ENGINE_STAGES
	stage(0xF83F);
	for (uint32_t t = jag_ticks; jag_ticks - t < 60; )
		;
	set_palette(e_palette());
#endif
#ifdef ENGINE_MUSIC_TEST
	/* song n alone, nothing else going on (its audio against the host's --music); its samples
	 * captured into the frames (not shown) for a RAM dump to hold against the host's */
#ifndef ENGINE_STAGES
	MCTL[M_CAPEND] = (uint32_t) frames + sizeof frames;
	MCTL[M_CAP] = (uint32_t) frames;
#else
	/* (on the console: no capture, the DSP's state shown instead, the song alone) */
	memset(frames[0], 128, sizeof frames[0]);
#endif
	e_music_play(ENGINE_MUSIC_TEST);
	for (;;) {
		uint32_t t0 = jag_ticks;
		e_music_service();
#ifdef ENGINE_STAGES
		stage_status();
		stage_cells(frames[0]);
		show(frames[0]);
#endif
		while (jag_ticks == t0)
			;
	}
#endif
#ifdef ENGINE_BENCH_SHAPES
	bench_shapes();
#endif
#ifdef ENGINE_BENCH_CPU
	{
		/* the 68000's speed: 55,556 turns of subq.l and bne (8 + 10 cycles: 1,000,000), then
		 * 100,000 word reads of main RAM, each with a subq.l and a bne (26 cycles a turn if the
		 * bus is free: 2,600,000) */
		uint32_t t0 = eb_clock();
		__asm__ volatile ("move.l #55556,%%d0\n1: subq.l #1,%%d0\n bne 1b" ::: "d0", "cc");
		uint32_t t1 = eb_clock();
		__asm__ volatile ("move.l %0,%%a0\n move.l #100000,%%d0\n1: move.w (%%a0)+,%%d1\n"
			" subq.l #1,%%d0\n bne 1b" :: "g" (store) : "d0", "d1", "a0", "cc", "memory");
		uint32_t t2 = eb_clock();
		snprintf(text, sizeof text, "cpu: 1M cycles of loop in %lu half-lines, 2.6M of reads in %lu "
			"(a field %u)\n", (unsigned long) (t1 - t0), (unsigned long) (t2 - t1), vc_period);
		DEBUG_TEXT(text);
	}
#endif
#ifdef ENGINE_TOUR
	for (int m = 0; m < nm; m++) {
		walker[m].x = (int16_t) (x + 4 + rnd(32));
		walker[m].y = (int16_t) (y + 4 + rnd(20));
		walker[m].dir = rnd(4);
		e_mover_add(721, walker[m].x, walker[m].y, 0);
	}
#else
	(void) walker;
	(void) nm;
	(void) leg;
	(void) step;
#ifdef ENGINE_STAGES
	((volatile uint16_t *) 0xF00400)[0] = 0x07C0;     /* blue: in walk_init */
#endif
#ifndef ENGINE_NO_FRONT
	front_run();
	rom_finish();
	set_palette(e_palette());
#endif
	if (!walk_init()) {
		DEBUG_TEXT("no NPC.DAT: no avatar\n");
		for (;;)
			;
	}
#endif
	/* the profile's samples by Tom's timer, at 37 Hz (26.59 MHz / 1000 / 719), apart from the
	 * frames, which keep to the blanks */
#ifdef ENGINE_STAGES
	((volatile uint16_t *) 0xF00400)[0] = 0xFFC0;     /* magenta: past it */
#endif
#ifdef ENGINE_PROFILE
	/* Tom's timer for the profile's samples (37 Hz, apart from the frames): only in a profile
	 * build, not yet tried on a console */
	REG16(0xF00050) = 999;
#ifdef ENGINE_PROFILE_DIV        /* (-DENGINE_PROFILE_DIV=n: 26590/(n+1) samples a second, for a ring
                                  * the emulator's front end empties each frame) */
	REG16(0xF00052) = ENGINE_PROFILE_DIV;
#else
	REG16(0xF00052) = 718;
#endif
	jag_int_enable = 1 | 8;
	jag_prof_pit = 1;
#ifndef ENGINE_PROFILE_AFTER     /* (-DENGINE_PROFILE_AFTER=n: from the game's blank n on, not its start) */
	jag_prof_end = profile + sizeof profile;
	jag_prof_next = profile;
	profile_on = 1;
#endif
#endif
#ifdef ENGINE_ROUTE_BENCH
	route_bench();
#endif
#ifdef ENGINE_STAGES
	((volatile uint16_t *) 0xF00400)[0] = 0xFFFF;     /* white: the loop next */
#endif
#ifdef ENGINE_PROFILE
	profile_from = jag_ticks;
#endif
	DEBUG_TEXT("engine test: running\n");
	mark_ticks = last_shown = jag_ticks;
	for (;;) {
#ifdef ENGINE_STAGES
		/* (the frame before's parts timed: the music, the walk and the world, the drawing, the
		 * rest (shown, the talk); the longest frame's kept for the cells) */
		{
			uint32_t now = eb_clock();
			static uint32_t was_reads, was_bytes, was_seek, was_io;
			part[3] = now - part_at;
			if (part_from && now - part_from > part_long) {
				part_long = now - part_from;
				part_keep[0] = io_reads - was_reads;
				part_keep[1] = io_bytes - was_bytes;
				part_keep[2] = io_seek - was_seek;
				part_keep[3] = io_units - was_io;
			}
			was_reads = io_reads;
			was_bytes = io_bytes;
			was_seek = io_seek;
			was_io = io_units;
			part_from = part_at = now;
		}
#endif
		e_music_service();
#ifdef ENGINE_STAGES
		stage_status();
		part_mark(0);
#endif
#ifndef ENGINE_TOUR
#ifndef ENGINE_NO_PACE
		int pace_plainly = !e_talk_active() && !e_inv_active() && !e_menu_active() && !e_view_active()
			&& !e_uc_faded();
		if (pace_plainly && pace_stepped) {
			/* (1): the next step's tick waited for, if a frame would not be done by it */
			int32_t to_due = (int32_t) (walk_tick + WALK_BLANKS - jag_ticks);
			if (to_due > 0 && to_due < pace_plain)
				pace_wait(walk_tick + WALK_BLANKS);
		}
		uint32_t pace_began = jag_ticks, pace_tick_was = walk_tick;
		uint16_t pace_steps_was = walk_steps;
#endif
#ifdef ENGINE_FRAME_LOG
		{
			uint32_t t0 = eb_clock();
			walk_update();
			fl_update += eb_clock() - t0;
		}
#else
		walk_update();
#endif
#ifndef ENGINE_NO_PACE
		int pace_step = walk_steps != pace_steps_was;
		if (walk_tick != pace_tick_was)
			pace_stepped = (uint8_t) pace_step;
#endif
#ifdef ENGINE_STAGES
		part_mark(1);
#endif
		x = (int16_t) (ax - E_VIEW_CELLS_X / 2);
		y = (int16_t) (ay - E_VIEW_CELLS_Y / 2);
		{
			int16_t cx, cy;     /* (centred elsewhere by the usecode: the ferry summoned) */
			if (e_uc_camera(&cx, &cy)) {
				x = (int16_t) (cx - E_VIEW_CELLS_X / 2);
				y = (int16_t) (cy - E_VIEW_CELLS_Y / 2);
			}
		}
#else
		uint32_t held = pad();

		if (held) {
			x = (int16_t) (x + (held & (1UL << 23) ? 1 : 0) - (held & (1UL << 22) ? 1 : 0));
			y = (int16_t) (y + (held & (1UL << 21) ? 1 : 0) - (held & (1UL << 20) ? 1 : 0));
		} else if (frame % SCROLL_FRAMES == 0) {
			x = (int16_t) (x + tour[leg].dx);
			y = (int16_t) (y + tour[leg].dy);
			if (++step >= tour[leg].n) {
				step = 0;
				leg = (leg + 1) % 4;
			}
		}
		for (int m = 0; m < nm; m++) {
			static const int8_t ddx[4] = { 0, 1, 0, -1 }, ddy[4] = { -1, 0, 1, 0 };
			/* a step every SCROLL_FRAMES frames, carried along with the view */
			if (frame % SCROLL_FRAMES == 0) {
				if (rnd(8) == 0)
					walker[m].dir = rnd(4);
				walker[m].x = (int16_t) (walker[m].x + ddx[walker[m].dir] + tour[leg].dx);
				walker[m].y = (int16_t) (walker[m].y + ddy[walker[m].dir] + tour[leg].dy);
			}
			e_mover_set(m, e_walk_frame(721, walker[m].dir, (int) frame), walker[m].x,
				walker[m].y, 0);
		}
#endif
#ifdef ENGINE_PROFILE
#ifdef ENGINE_PROFILE_AFTER
		if (!profile_on && jag_ticks - profile_from >= ENGINE_PROFILE_AFTER) {
			jag_prof_end = profile + sizeof profile;
			jag_prof_next = profile;
			profile_on = 1;
			DEBUG_TEXT("profile begun\n");
		}
#endif
		if (profile_on && !profile_saved && jag_prof_next >= jag_prof_end) {
			uint16_t f = GD_FOpen("U7/PCPROF.BIN", GD_FOPEN_WRITE | GD_FOPEN_CREATE_ALWAYS);
			profile_saved = 1;
			if ((int16_t) f >= 0) {
				GD_FWrite(f, profile, sizeof profile);
				GD_FClose(f);
				DEBUG_TEXT("profile saved\n");
			}
		}
#endif
		/* talking, the world waits: once each frame holds what it shows, nothing is drawn
		 * till it changes (the letters, a shape each, would halve the frame rate) */
		static uint32_t talk_seen, talk_drawn;
		if (e_talk_active() || e_inv_active() || e_menu_active()) {
			if (e_talk_changes() + e_inv_changes() + e_menu_changes() != talk_seen) {
				talk_seen = e_talk_changes() + e_inv_changes() + e_menu_changes();
				talk_drawn = 0;
			} else if (talk_drawn >= FRAMES) {
				uint32_t t = jag_ticks;
				while (jag_ticks == t)
					;
				continue;
			}
			talk_drawn++;
		}
		struct ESurface *drawing = &surfaces[(frame + 1) % FRAMES];
#ifdef ENGINE_BLEND_CHECK
		blend_spare = surfaces[(frame + 2) % FRAMES].pixels;
#endif
		e_set_view(x, y);
		{
			int16_t vx, vy;
			e_view_corner(&vx, &vy);
			mid_x = (int16_t) (E_VIEW_CELLS_X / 2 + x - vx);
			mid_y = (int16_t) (E_VIEW_CELLS_Y / 2 + y - vy);
		}
#if !defined ENGINE_FRAME_SUMS && ENGINE_PLAN_TENTHS > 0
		/* the building ahead: on till that long since the last frame was shown. A walk's cell is
		 * 8 blanks; what follows the building (the view copied, the movers, the GPU waited for)
		 * is two or so, and a step begun just before the time another two */
#ifdef ENGINE_FRAME_LOG
		{
			uint32_t t0 = eb_clock();
			e_plan_until(frame_began + (uint32_t) vc_period * ENGINE_PLAN_TENTHS / 10);
			fl_plan += eb_clock() - t0;
		}
#else
		e_plan_until(frame_began + (uint32_t) vc_period * ENGINE_PLAN_TENTHS / 10);
#endif
#endif
		/* (the speech's ring topped up between the world's turn and the drawing too: a long
		 * one of either is most of the ring's 128 ms) */
		eb_sound_service();
		if (e_uc_faded())
			eb_clear(drawing, 0, 0, W, H);  /* (faded out: asleep) */
		else
			e_draw(drawing);
#ifdef ENGINE_STAGES
		eb_finish();
		part_mark(2);
		stage_cells(drawing->pixels);
#endif
		if (e_talk_active()) {
			e_talk_draw(drawing);
			eb_finish();
		} else if (e_inv_active() || e_hand_active()) {
			e_inv_draw(drawing);
			e_spell_draw(drawing);
			e_hand_draw(drawing);
			eb_finish();
		}
		if (e_view_active()) {
			e_view_draw(drawing);
			eb_finish();
		}
		if (e_menu_active()) {
			e_menu_draw(drawing);
			eb_finish();
		}
#ifdef ENGINE_FRAME_SUMS
		/* each frame's pixels summed, to compare builds (the frames hang on the frame count
		 * alone, not on time) */
		if (frame < 400) {
			const uint32_t *p = (const uint32_t *) drawing->pixels;
			uint32_t sum = 0;
			for (int i = 0; i < W * H / 4; i++)
				sum = (sum << 1 | sum >> 31) ^ p[i];
			snprintf(text, sizeof text, "sum %lu %08lx\n", (unsigned long) frame,
				(unsigned long) sum);
			DEBUG_TEXT(text);
		}
#endif
#if !defined ENGINE_NO_PACE && !defined ENGINE_TOUR
		if (pace_plainly && pace_step) {
			/* (2): a step's frame shown pace_late blanks after its tick */
			uint32_t need = jag_ticks - walk_tick;
			uint8_t most = 0, next = 0;
			pace_costs[pace_at++ & 7] = (uint8_t) (need > 255 ? 255 : need);
			for (int k = 0; k < 8; k++) {
				uint8_t c = pace_costs[k];
				if (c > most) {
					next = most;
					most = c;
				} else if (c > next)
					next = c;
			}
			if (next < 3)
				next = 3;
			if (next > WALK_BLANKS)
				next = WALK_BLANKS;
			if (next > pace_late)
				pace_late = next;
			else if (next < pace_late && (pace_at & 7) == 0)
				pace_late--;
			if (need > pace_late)
				pace_over += need - pace_late;
			/* (a frame with no step in it costs no more than one with) */
			if (need < pace_plain)
				pace_plain = (uint8_t) (need < 1 ? 1 : need);
			pace_wait(walk_tick + pace_late);
		} else if (pace_plainly) {
			uint32_t cost = jag_ticks - pace_began;
			if (cost < 1)
				cost = 1;
			if (cost > WALK_BLANKS)
				cost = WALK_BLANKS;
			if (cost >= pace_plain) {
				pace_plain = (uint8_t) cost;
				pace_plains = 0;
			} else if (++pace_plains >= 8) {
				pace_plain--;
				pace_plains = 0;
			}
		}
#endif
		show(drawing->pixels);
		frame_began = eb_clock();
		frame++;
#ifdef ENGINE_DOOR_TEST         /* (a test: from,every, in blanks: the door nearest the avatar in view opened and shut) */
		{
			static const uint32_t span[2] = { ENGINE_DOOR_TEST };
			static int test_door = -2;
			static uint32_t door_due;
			if (jag_ticks >= span[0] && test_door == -2) {
				int16_t px = ax, py = ay;
				uint8_t pz = az;
				uint16_t ptf = 721;     /* (the avatar's shape: its footprint is what matters) */
				int best = 1000;
				test_door = -1;
				for (int dy = -9; dy <= 9; dy++)
					for (int dx = -14; dx <= 14; dx++) {
						int d = e_door_at(ptf, (int16_t) (px + dx), (int16_t) (py + dy), pz);
						int far = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
						if (d >= 0 && far < best) {
							best = far;
							test_door = d;
						}
					}
				snprintf(text, sizeof text, "door test: door %d, %d cells off\n", test_door, best);
				DEBUG_TEXT(text);
				door_due = jag_ticks + span[1];
			}
			if (test_door >= 0 && jag_ticks >= door_due) {
				int did = e_door_toggle(test_door);
				/* (and so far: its parts drawn again as noted; areas drawn again whole, by why) */
				snprintf(text, sizeof text, "door toggled (%d) before f %lu; parts %lu, whole %lu %lu %lu %lu %lu %lu, "
					"lists %lu\n", did, (unsigned long) frame, (unsigned long) e_stats.door_parts,
					(unsigned long) e_stats.door_falls[0], (unsigned long) e_stats.door_falls[1],
					(unsigned long) e_stats.door_falls[2], (unsigned long) e_stats.door_falls[3],
					(unsigned long) e_stats.door_falls[4], (unsigned long) e_stats.door_falls[5],
					(unsigned long) e_stats.door_lists);
				DEBUG_TEXT(text);
				door_due = jag_ticks + span[1];
			}
		}
#endif
#ifdef ENGINE_WALK_SUMS         /* (from,to, in blanks: the counts at each, one line: a walk measured with no log in it) */
		{
			static const uint32_t at[2] = { ENGINE_WALK_SUMS };
			static uint8_t said;
			if (said < 2 && jag_ticks >= at[said]) {
				said++;
				snprintf(text, sizeof text, "sums at %lu: frames %lu steps %u missing %lu planned %lu areas %lu "
					"ceilings %lu idle %lu again %lu turned %lu busy %lu copied %lu at %d,%d\n", (unsigned long) jag_ticks,
					(unsigned long) frame, walk_steps, (unsigned long) e_stats.missing,
					(unsigned long) e_stats.planned, (unsigned long) e_stats.rebuilds,
					(unsigned long) e_stats.ceilings, tenths(e_stats.idle_time),
					(unsigned long) e_stats.plan_again, (unsigned long) e_stats.doors_turned,
					(unsigned long) e_stats.busy_plans, (unsigned long) e_stats.cells_copied, ax, ay);
				DEBUG_TEXT(text);
#ifdef ENGINE_IO_SUMS
				for (int i = 0; i < IO_SLOTS; i++) {
					if (io_sum[i].name[0] == 0)
						continue;
					snprintf(text, sizeof text, "io %s: reads %lu bytes %lu seeks %lu blanks %lu\n", io_sum[i].name,
						(unsigned long) io_sum[i].reads, (unsigned long) io_sum[i].bytes,
						(unsigned long) io_sum[i].seeks, tenths(io_sum[i].time));
					DEBUG_TEXT(text);
				}
				snprintf(text, sizeof text, "records: found %lu in %lu, kept %lu in %lu (most %lu)\n",
					(unsigned long) rf_n, tenths(rf_time), (unsigned long) rk_n, tenths(rk_time), tenths(rk_most));
				DEBUG_TEXT(text);
				if (said == 1)          /* (the second: the reads between the two only) */
					memset(io_sum, 0, sizeof io_sum), rf_n = rf_time = rk_n = rk_time = rk_most = 0;
#endif
			}
		}
#endif
#ifdef ENGINE_FRAME_LOG         /* (from,to, in blanks since the start: each frame then: its blanks and what it built) */
#if !defined ENGINE_NO_PACE && !defined ENGINE_TOUR
#define FL_OVER pace_over
#define FL_WAITED pace_waited
#else
#define FL_OVER 0
#define FL_WAITED 0
#endif
		{
			static const uint32_t span[2] = { ENGINE_FRAME_LOG };
			static uint32_t was[10];
			uint32_t is[10] = { e_stats.rebuilds, e_stats.build_time, e_stats.planned, e_stats.order_time,
				e_stats.object_time, e_stats.copy_time, e_stats.sound_reads, e_stats.sound_read,
				e_stats.sound_left_out + e_stats.sound_cut, walk_steps };
			if (jag_ticks >= span[0] && jag_ticks < span[1]) {
				snprintf(text, sizeof text, "f %lu: %lu blanks; areas %lu (planned %lu) stage %lu; tenths: build %lu "
					"(order %lu) copy %lu movers %lu why %lx at %lu; sounds read %lu (%lu bytes) out %lu; update %lu (world %lu) plan %lu card %lu steps %lu late %lu waited %lu\n", (unsigned long) frame, (unsigned long) (jag_ticks - last_shown),
					(unsigned long) (is[0] - was[0]), (unsigned long) (is[2] - was[2]),
					(unsigned long) e_stats.plan_stage, (unsigned long) tenths(is[1] - was[1]),
					(unsigned long) tenths(is[3] - was[3]), (unsigned long) tenths(is[5] - was[5]),
					(unsigned long) tenths(is[4] - was[4]), (unsigned long) e_stats.why, (unsigned long) jag_ticks,
					(unsigned long) (is[6] - was[6]), (unsigned long) (is[7] - was[7]), (unsigned long) (is[8] - was[8]),
					tenths(fl_update), tenths(fl_world), tenths(fl_plan), tenths(fl_card),
					(unsigned long) (is[9] - was[9]), (unsigned long) FL_OVER, (unsigned long) FL_WAITED);
				DEBUG_TEXT(text);
				{
					/* (what makes areas draw again, when any did; where the avatar is) */
					static uint32_t was2[5];
					uint32_t falls = 0;
					for (int k = 0; k < 6; k++)
						falls += e_stats.door_falls[k];
					uint32_t is2[5] = { e_stats.anim_lost, falls, e_stats.doors_turned, e_stats.ceilings,
						e_stats.plan_again };
					static uint32_t stale_was;
					if (memcmp(is2, was2, 4 * sizeof is2[0]) != 0 || (frame & 15) == 0
						|| e_stats.stale_shown != stale_was) {
						stale_was = e_stats.stale_shown;
						snprintf(text, sizeof text, "g %lu: at %d,%d lost %lu falls %lu turned %lu ceilings %lu again %lu stale %lu\n",
							(unsigned long) frame, ax, ay, (unsigned long) is2[0], (unsigned long) is2[1],
							(unsigned long) is2[2], (unsigned long) is2[3], (unsigned long) is2[4],
							(unsigned long) e_stats.stale_shown);
						DEBUG_TEXT(text);
						memcpy(was2, is2, sizeof is2);
					}
				}
			}
			fl_update = fl_world = fl_plan = fl_card = 0;
#if !defined ENGINE_NO_PACE && !defined ENGINE_TOUR
			pace_over = pace_waited = 0;
#endif
			e_stats.why = 0;
			e_stats.plan_stage = 0;
			memcpy(was, is, sizeof was);
		}
#endif
#ifdef ENGINE_LONG_FRAMES       /* (each frame of that many blanks or more: what it built) */
		{
			static uint32_t was[5];
			uint32_t is[5] = { e_stats.rebuilds, e_stats.build_time, e_stats.chunk_time, e_stats.order_time,
				e_stats.object_time };
			if (jag_ticks - last_shown >= ENGINE_LONG_FRAMES && frame > 1) {
				snprintf(text, sizeof text, "long %lu: %lu blanks, areas %lu, clock: build %lu (chunks %lu order %lu) movers %lu\n",
					(unsigned long) frame, (unsigned long) (jag_ticks - last_shown), (unsigned long) (is[0] - was[0]),
					(unsigned long) (is[1] - was[1]), (unsigned long) (is[2] - was[2]), (unsigned long) (is[3] - was[3]),
					(unsigned long) (is[4] - was[4]));
				DEBUG_TEXT(text);
			}
			memcpy(was, is, sizeof was);
		}
#endif
		if (jag_ticks - last_shown > worst && frame > 1)
			worst = jag_ticks - last_shown;
		last_shown = jag_ticks;
		if ((frame & 63) == 0) {
			uint32_t now = jag_ticks, fps10 = (frame - mark_frame) * 600 / (now - mark_ticks);
			/* the timings in blanks, to a tenth */
#define T(v) tenths(v) / 10, tenths(v) % 10
			snprintf(text, sizeof text, "fps %lu.%lu (frame %lu) areas %lu shapes %luK; blanks: "
				"build %lu.%lu (chunks %lu.%lu: regions %lu.%lu cells %lu.%lu; order %lu.%lu) "
				"copy %lu.%lu movers %lu.%lu (fronts %lu.%lu) finish %lu.%lu shapes read "
				"%lu.%lu; worst %lu; misses %lu finds %lu cands %lu cmp %lu dry %lu\n",
				(unsigned long) fps10 / 10, (unsigned long) fps10 % 10, (unsigned long) frame,
				(unsigned long) e_stats.rebuilds, (unsigned long) e_stats.shape_bytes / 1024,
				T(e_stats.build_time), T(e_stats.chunk_time), T(e_stats.region_time),
				T(e_stats.cells_time), T(e_stats.order_time), T(e_stats.copy_time),
				T(e_stats.object_time), T(e_stats.front_time), T(e_stats.finish_time),
				T(e_stats.load_time), (unsigned long) worst, (unsigned long) e_stats.front_misses,
				(unsigned long) e_stats.near_finds, (unsigned long) e_stats.front_cands,
				(unsigned long) e_stats.front_compares, (unsigned long) sound_dry);
			e_stats.near_finds = e_stats.front_cands = e_stats.front_compares = 0;
#undef T
			text[255] = 0;          /* GD_DebugString's most */
			e_stats.pair_tests = 0;
			e_stats.region_time = e_stats.cells_time = 0;
			worst = 0;
			e_stats.load_time = e_stats.chunk_time = e_stats.order_time = 0;
			e_stats.front_time = e_stats.front_misses = 0;
			e_stats.build_time = e_stats.copy_time = e_stats.object_time = e_stats.finish_time = 0;
			DEBUG_TEXT(text);
			snprintf(text, sizeof text, "plans %lu made, %lu drawn; %lu steps, %lu begun again\n",
				(unsigned long) e_stats.plans, (unsigned long) e_stats.planned,
				(unsigned long) e_stats.plan_steps, (unsigned long) e_stats.plan_again);
			DEBUG_TEXT(text);
			snprintf(text, sizeof text, "world %lu.%lu blanks over 64 frames\n", tenths(world_time) / 10,
				tenths(world_time) % 10);
			DEBUG_TEXT(text);
			world_time = 0;
			if (e_stats.routes_planned != 0) {
				/* routes planned (found), steps tried, blanks spent in all and the most one took */
				snprintf(text, sizeof text, "routes %lu steps %lu blanks %lu.%lu worst %lu.%lu\n",
					(unsigned long) e_stats.routes_planned, (unsigned long) e_stats.route_steps,
					tenths(e_stats.route_time) / 10, tenths(e_stats.route_time) % 10,
					tenths(e_stats.route_worst) / 10, tenths(e_stats.route_worst) % 10);
				DEBUG_TEXT(text);
			}
			mark_ticks = now;
			mark_frame = frame;
		}
	}
}
