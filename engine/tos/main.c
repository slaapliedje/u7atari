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
 * No sound yet: sounds and music are taken and dropped (a song is over at once).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mint/osbind.h>
#include <mint/falcon.h>
#include <mint/cookie.h>
#include <mint/sysvars.h>

#include "engine.h"
#include "play.h"

#define W E_VIEW_W
#define H E_VIEW_H
#define FRAMES 3
#define JOLT 8                  /* an earthquake's: lines the frame is shown down */
#define STORE (3u * 1024 * 1024)

enum { MACHINE_OTHER, MACHINE_TT, MACHINE_FALCON };
static int machine;

/* ---- the log ---- */

static FILE *log_file;

void eb_log(const char *text)
{
	if (log_file == NULL)
		log_file = fopen("U7TOS.LOG", "w");
	if (log_file != NULL) {
		fputs(text, log_file);
		fflush(log_file);
	}
}

/* ---- files ---- */

#define FILES 16
static FILE *files[FILES];
static char file_names[FILES][160];

int16_t plat_file_open(const char *name, int16_t mode)
{
	for (int16_t i = 0; i < FILES; i++)
		if (files[i] == NULL) {
			if ((files[i] = fopen(name, mode == PLAT_WRITE ? "wb" : "rb")) == NULL)
				return -1;
			setvbuf(files[i], NULL, _IOFBF, 4096);
			snprintf(file_names[i], sizeof file_names[i], "%s", name);
			return i;
		}
	return -1;
}

int32_t plat_file_read(int16_t f, void *buffer, int32_t count)
{
	return (int32_t) fread(buffer, 1, (size_t) count, files[f]);
}

int32_t plat_file_write(int16_t f, const void *buffer, int32_t count)
{
	return (int32_t) fwrite(buffer, 1, (size_t) count, files[f]);
}

int32_t plat_file_seek(int16_t f, int32_t offset, int16_t origin)
{
	(void) origin;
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

struct screen {
	uint8_t *base;              /* the first line shown, in ST RAM, 256-byte aligned */
	uint8_t *shadow;            /* the chunky frame its planes hold */
	int full;                   /* not yet converted: all of it to be */
};
static struct screen screens[2];
static int hidden;
static int16_t screen_lines, top_line, line_repeat;
static int32_t screen_bytes;     /* a screen, with JOLT game lines above it */
static void *screen_memory;
static uint32_t shown_at;       /* _frclock when the other screen was handed over */
static uint8_t jolt;

static void *old_logical, *old_physical;
static int16_t old_mode;
static uint16_t old_tt_palette[256];
static uint32_t old_falcon_palette[256];
static int video_on;

/* c2p.S (0.3.0's): the groups of 16 pixels that differ from shadow (all, with full) converted */
void c2p_frame(const uint8_t *in, uint8_t *shadow, uint8_t *out, int32_t rows, int32_t outStride,
	int32_t secondLine, int32_t full, uint8_t *copy, int32_t shadowStride);

static void video_init(void)
{
	int16_t falcon_mode = 0;

	old_logical = Logbase();
	old_physical = Physbase();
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
	screen_bytes = (int32_t) (screen_lines + JOLT * line_repeat) * W;
	screen_memory = (void *) Mxalloc(2 * screen_bytes + 256, 0);     /* ST RAM */
	if (screen_memory == NULL || (long) screen_memory < 0) {
		Cconws("Not enough ST RAM for the screens.\r\n");
		exit(1);
	}
	for (int i = 0; i < 2; i++) {
		uint8_t *area = (uint8_t *) (((uintptr_t) screen_memory + 255) & ~(uintptr_t) 255) + i * screen_bytes;
		memset(area, 0, (size_t) screen_bytes);
		screens[i].base = area + JOLT * line_repeat * W;
		screens[i].shadow = malloc(W * H);
		screens[i].full = 1;
	}
	if (machine == MACHINE_TT) {
		EsetShift(0x0700);      /* TT low */
		VsetScreen(-1L, screens[0].base, -1, -1);
	} else
		VsetScreen(-1L, screens[0].base, 3, falcon_mode);
	hidden = 1;
	shown_at = *_frclock;
	video_on = 1;
}

static void video_shutdown(void)
{
	if (!video_on)
		return;
	video_on = 0;
	if (machine == MACHINE_TT) {
		EsetShift(old_mode);
		VsetScreen(old_logical, old_physical, -1, -1);
		EsetPalette(0, 256, old_tt_palette);
	} else {
		VsetScreen(old_logical, old_physical, 3, old_mode);
		VsetRGB(0, 256, old_falcon_palette);
	}
	Vsync();
}

/* The frame at pixels converted into the hidden screen and shown from the next blank. */
static void show(const uint8_t *pixels)
{
	/* the screen handed over last is showing once a blank has passed: till then the hidden one
	 * may still be on display */
	while (*_frclock == shown_at)
		;
	struct screen *s = &screens[hidden];
	c2p_frame(pixels, s->shadow, s->base + top_line * W, H, line_repeat * W,
		line_repeat == 2 ? W : 0, s->full, NULL, W);
	s->full = 0;
	VsetScreen(-1L, s->base - (jolt ? JOLT * line_repeat * W : 0), -1, -1);
	jolt = 0;
	shown_at = *_frclock;
	hidden ^= 1;
}

static void palette_set(int first, int count, const uint8_t *rgb)
{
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
	show(s->pixels);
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

static int intro_key(void)
{
	static const uint32_t bit[6] = { PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, PAD_A, PAD_B };
	static const int key[6] = { E_KEY_UP, E_KEY_DOWN, E_KEY_LEFT, E_KEY_RIGHT, E_KEY_NEXT, E_KEY_BACK };
	uint32_t pressed = pad_take(&vbl_pressed);

	for (int b = 0; b < 6; b++)
		if (pressed & bit[b])
			return key[b];
	return 0;
}

int eb_frame_show(const uint8_t rgb[768], int ticks)
{
	while ((int32_t) (eb_blanks() - (intro_shown_at + (uint32_t) (ticks > 0 ? ticks : 0))) < 0)
		;
	intro_f = (intro_f + 1) % FRAMES;
	show(surfaces[intro_f].pixels);
	palette_set(0, 256, rgb);
	intro_shown_at = eb_blanks();
	return intro_key();
}

int eb_frame_again(const uint8_t rgb[768], int ticks)
{
	while ((int32_t) (eb_blanks() - (intro_shown_at + (uint32_t) (ticks > 0 ? ticks : 1))) < 0)
		;
	palette_set(0, 256, rgb);
	intro_shown_at = eb_blanks();
	return intro_key();
}

void eb_idle(int32_t blanks)
{
	(void) blanks;
}

void eb_front_idle(void)
{
}

/* ---- drawing (the core's own, in C) ---- */

void eb_copy(struct ESurface *dst, int16_t dx, int16_t dy, const struct ESurface *src, int16_t sx,
	int16_t sy, int16_t w, int16_t h)
{
	for (int16_t r = 0; r < h; r++)
		memcpy(dst->pixels + (dy + r) * dst->pitch + dx, src->pixels + (sy + r) * src->pitch + sx,
			(size_t) w);
}

int eb_view(struct ESurface *dst, const struct ESurface *ring, int16_t sx, int16_t sy)
{
	e_copy_view(dst, ring, sx, sy);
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
			if (fill)
				memset(to, src[0], (size_t) n);
			else
				memcpy(to, src + skip, (size_t) n);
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

/* ---- sound: none yet ---- */

int eb_sound(const uint8_t *samples, uint32_t n, int volume, int pan)
{
	(void) samples; (void) n; (void) volume; (void) pan;
	return -1;
}

void eb_sound_loop(int c, const uint8_t *from, uint32_t n)
{
	(void) c; (void) from; (void) n;
}

void eb_sound_volume(int c, int volume, int pan)
{
	(void) c; (void) volume; (void) pan;
}

const uint8_t *eb_sound_from(int c)
{
	(void) c;
	return NULL;
}

void eb_sound_stop(int c)
{
	(void) c;
}

int eb_sound_using(const uint8_t *from, uint32_t n, int stop)
{
	(void) from; (void) n; (void) stop;
	return 0;
}

void eb_sound_service(void)
{
}

int eb_speech(int16_t f, uint32_t at, uint32_t n, uint32_t rate, int volume)
{
	(void) f; (void) at; (void) n; (void) rate; (void) volume;
	return -1;
}

uint32_t eb_sound_dry(void)
{
	return 0;
}

/* the music's ring read as soon as written: every song over at once */
static uint32_t music_wr;

void eb_music_ring(uint8_t *ring, uint32_t size)
{
	(void) ring; (void) size;
}

uint32_t eb_music_read(void)
{
	return music_wr;
}

void eb_music_written(uint32_t wr)
{
	music_wr = wr;
}

void eb_music_restart(void)
{
	music_wr = 0;
}

void eb_music_gain(int gain)
{
	(void) gain;
}

int eb_music_ended(void)
{
	return 1;
}

/* ---- the keyboard and the mouse: the pad ---- */

static volatile uint32_t key_bits;      /* the pad's bits the keys held make */
static volatile uint32_t key_digits;    /* the keypad's the keys held make */
static volatile uint8_t mouse_buttons;
static volatile int16_t mouse_dx, mouse_dy;
static volatile uint8_t alt_held, quit_asked;

/* What an Atari scan code is to the pad: its bits (0: none). */
static uint32_t key_pad(uint8_t scan)
{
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

/* From the IKBD interrupt: a key's make or break code. */
void tos_key(uint8_t code)
{
	uint8_t scan = code & 0x7f;
	int up = (code & 0x80) != 0;
	uint32_t b = key_pad(scan), d = key_digit(scan);

	if (scan == 0x38)
		alt_held = (uint8_t) !up;
	if (scan == 0x2d && !up && alt_held)        /* Alt-X */
		quit_asked = 1;
	if (b)
		key_bits = up ? key_bits & ~b : key_bits | b;
	if (d)
		key_digits = up ? key_digits & ~d : key_digits | d;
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

/* Each vertical blank (TOS's queue, which keeps every register): the pad gathered, the hand
 * moved, as the Jaguar's interrupt does. */
static void pad_vbl(void)
{
	uint32_t h = key_bits | (mouse_buttons & 2 ? MOUSE_LEFT : 0) | (mouse_buttons & 1 ? MOUSE_RIGHT : 0);
	uint32_t k = key_digits;
	int16_t dx = mouse_dx, dy = mouse_dy;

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
	vbl_pressed |= h & ~vbl_held;
	vbl_ways |= h & ~vbl_held & PAD_WAYS;
	vbl_held = h;
	vbl_typed |= k & ~vbl_keys;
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
	return vbl_held;
}

uint32_t eb_pad_take(int which)
{
	return pad_take(which == E_PAD_TYPED ? &vbl_typed : which == E_PAD_WAYS ? &vbl_ways : &vbl_pressed);
}

static _KBDVECS *vectors;
static void (*old_mousevec)(void *);
static void (*old_kbdvec)(void);
static int vbl_slot = -1;
static int input_on;

static void input_init(void)
{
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
	video_shutdown();
	if (log_file != NULL)
		fclose(log_file);
}

void eb_restart(void)
{
	leave();
	exit(0);
}

#ifndef ENGINE_TOS_FRAMES               /* (-DENGINE_TOS_FRAMES=n: a timing run's end, after n frames) */
#define ENGINE_TOS_FRAMES 0
#endif
void eb_frame_done(uint32_t frame)
{
#ifdef ENGINE_TOS_SHOT
	if (frame % ENGINE_TOS_SHOT == 0)
		shot(frame);
#endif
#if ENGINE_TOS_FRAMES
	if (frame >= ENGINE_TOS_FRAMES)
		quit_asked = 1;
#endif
	if (quit_asked) {
		char text[64];
		snprintf(text, sizeof text, "left at frame %lu, blank %lu\n", (unsigned long) frame,
			(unsigned long) eb_blanks());
		eb_log(text);
		leave();
		exit(0);
	}
}

/* ---- the start ---- */

/* MiNTLib's start-up check that stops a program built for its 68020-60 libraries on a machine
 * without a 68881/68882, replaced: built -msoft-float, the engine has no floating point. */
void _checkcpu(void)
{
}

int main(int argc, char **argv)
{
	long mch = 0;
	char text[96];
	const char *root = argc > 1 ? argv[1] : "";

	if (Getcookie(C__MCH, &mch) == C_FOUND)
		machine = (mch >> 16) == 2 ? MACHINE_TT : (mch >> 16) == 3 ? MACHINE_FALCON : MACHINE_OTHER;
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
	uint8_t *store = (uint8_t *) Mxalloc(STORE, 3);
	if (store == NULL || (long) store < 0) {
		Cconws("Not enough memory.\r\n");
		return 1;
	}
	int r = e_init(root, store, STORE);
	if (r != 0) {
		snprintf(text, sizeof text, "The game's data wasn't found (%d).\r\n", r);
		Cconws(text);
		return 1;
	}
	snprintf(text, sizeof text, "machine %s, shape pool %luK\n", machine == MACHINE_TT ? "TT" : "Falcon",
		(unsigned long) e_pool_size() / 1024);
	eb_log(text);

	Super(0L);
	start_200 = *HZ_200;
	video_init();
	palette_set(0, 256, e_palette());
	input_init();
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
