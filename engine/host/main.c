/* The engine test on a PC: draws views of the world to pictures (PPM), for checking the core.
 *
 *   u7engine <folder with STATIC and GAMEDAT>/ <cell x> <cell y> [options]
 *     --walk dx dy n   move the view dx, dy cells a frame for n frames (default: one frame)
 *     --movers n       n NPCs wandering about the view
 *     --out prefix     pictures prefix.NNNN.ppm (default view); --every k: every k-th frame
 *     --layers         the movers on a layer of their own over the ring, as the Jaguar shows
 *                      them (the picture put together from both for saving)
 *     --avatar         the NPCs of NPC.DAT (the nearest 31 to the avatar) and the avatar, who
 *                      walks (--walk moves it, not the view; x y are ignored), the view on it,
 *                      roofs over it lifted, walls in its way, up and down stairs, shut doors
 *                      it walks into opened
 *     --path "dx,dy,n;..." with --avatar: legs of a walk, n cells each
 *     --from x,y[,z]   with --avatar: start the avatar there
 *     --time m         with --avatar: the time to start at, minutes from midnight (default 360)
 *     --play file      with --avatar: a play-through's steps run (engine/play; below, "play")
 *     --route x,y[,z]  with --avatar: the avatar walks to x, y, z on a route, as an NPC walks one
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "engine.h"

/* ---- files ---- */

static FILE *files[16];
static char file_names[16][240];

int16_t plat_file_open(const char *name, int16_t mode)
{
	for (int16_t i = 0; i < 16; i++)
		if (files[i] == NULL) {
			if ((files[i] = fopen(name, mode == PLAT_WRITE ? "wb" : "rb")) == NULL)
				return -1;
			snprintf(file_names[i], sizeof file_names[i], "%s", name);
			if (getenv("U7_TRACE_FILES")) {
				static int opens;
				fprintf(stderr, "open %d: %s (%d)\n", ++opens, name, i);
			}
			return i;
		}
	return -1;
}

int32_t plat_file_write(int16_t f, const void *buffer, int32_t count)
{
	return (int32_t) fwrite(buffer, 1, (size_t) count, files[f]);
}

void plat_file_close(int16_t f)
{
	if (f >= 0 && f < 16 && files[f] != NULL) {
		fclose(files[f]);
		files[f] = NULL;
	}
}

int32_t plat_file_read(int16_t f, void *buffer, int32_t count)
{
	if (getenv("U7_TRACE_FILES")) {
		static int reads;
		fprintf(stderr, "read %d: file %d, %ld bytes at %ld, into %p\n", ++reads, f, (long) count,
			ftell(files[f]), buffer);
	}
	return (int32_t) fread(buffer, 1, (size_t) count, files[f]);
}

int32_t plat_file_seek(int16_t f, int32_t offset, int16_t origin)
{
	(void) origin;
	return fseek(files[f], offset, SEEK_SET) == 0 ? offset : -1;
}

/* Where n bytes of a file are to be read as they are: the intro's sounds and pictures (ENGINE/
 * INTRO.FLX, ENGINE/ENDSHAPE.FLX) read whole into memory, as the Jaguar keeps them in its
 * GameDrive's; the pictures' heads and parts turned to this CPU's order. Others: NULL. */
const void *plat_file_direct(int16_t f, uint32_t at, uint32_t n)
{
	static struct { char name[240]; uint8_t *data; long size; } kept[3];
	const char *name = f >= 0 && f < 16 ? file_names[f] : "";
	int pictures = strstr(name, "ENDSHAPE.FLX") != NULL, ending = strstr(name, "ENDING.FLX") != NULL;
	if (!pictures && !ending && strstr(name, "INTRO.FLX") == NULL)
		return NULL;
	int k = ending ? 2 : pictures;
	if (strcmp(kept[k].name, name) != 0) {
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
			return NULL;
		}
		fclose(in);
		snprintf(kept[k].name, sizeof kept[k].name, "%s", name);
		if (pictures && e_little_endian()) {
			uint8_t *d = kept[k].data;
			uint32_t count = (uint32_t) d[0x54] | (uint32_t) d[0x55] << 8;
			for (uint32_t e = 0; e < count; e++) {
				uint8_t *t = d + 0x80 + 8 * e;
				uint32_t eat = t[0] | t[1] << 8 | t[2] << 16 | (uint32_t) t[3] << 24, esize = t[4] | t[5] << 8 | t[6] << 16;
				if (esize < E_PICTURE_HEAD)
					continue;
				uint8_t *h = d + eat;
				for (int i = 0; i < 8; i += 2) {    /* parts, w, h, 0 */
					uint8_t c = h[i]; h[i] = h[i + 1]; h[i + 1] = c;
				}
				for (int i = 8; i < 16; i += 4) {   /* at[2] */
					uint8_t c = h[i]; h[i] = h[i + 3]; h[i + 3] = c;
					c = h[i + 1]; h[i + 1] = h[i + 2]; h[i + 2] = c;
				}
				for (int i = 16; i < 32; i += 2) {  /* dx[2], dy[2], left, above, 0, 0 */
					uint8_t c = h[i]; h[i] = h[i + 1]; h[i + 1] = c;
				}
				uint16_t parts = *(uint16_t *) h;
				for (int p = 0; p < parts && p < E_PICTURE_PARTS; p++) {
					uint8_t *part = h + E_PICTURE_HEAD + ((uint32_t *) (h + 8))[p];
					uint32_t psize = (uint32_t) part[0] << 24 | part[1] << 16 | part[2] << 8 | part[3];
					e_swap_shape(part, psize, 1);
				}
			}
		}
	}
	if ((long) (at + n) > kept[k].size)
		return NULL;
	return kept[k].data + at;
}

void eb_intro_memory(int on)
{
	(void) on;
}

void eb_ending_memory(int on)
{
	(void) on;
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

int32_t plat_file_length(int16_t f)
{
	long at = ftell(files[f]), n;

	fseek(files[f], 0, SEEK_END);
	n = ftell(files[f]);
	fseek(files[f], at, SEEK_SET);
	return (int32_t) n;
}

/* ---- drawing ---- */

static uint8_t screen[E_VIEW_H][E_VIEW_W];
static uint8_t screen_rows[E_VIEW_H * 4];
static struct ESurface frame = { &screen[0][0], E_VIEW_W, E_VIEW_W, E_VIEW_H, screen_rows };

void eb_copy(struct ESurface *dst, int16_t dx, int16_t dy, const struct ESurface *src, int16_t sx,
	int16_t sy, int16_t w, int16_t h)
{
	for (int16_t r = 0; r < h; r++)
		memcpy(dst->pixels + (dy + r) * dst->pitch + dx, src->pixels + (sy + r) * src->pitch + sx,
			(size_t) w);
}

/* --layers: the ring is not copied; the picture is the ring's window with the layer over it */
static int layers;
static const struct ESurface *shown_ring;
static int16_t shown_x, shown_y;

int eb_view(struct ESurface *dst, const struct ESurface *ring, int16_t sx, int16_t sy)
{
	if (!layers) {
		e_copy_view(dst, ring, sx, sy);
		return 1;
	}
	shown_ring = ring;
	shown_x = sx;
	shown_y = sy;
	return 0;
}

int eb_movers(struct ESurface *frame, const struct EMoverDraw *list, int n, int16_t vx,
	int16_t vy, const void *const *shapes)
{
	(void) frame; (void) list; (void) n; (void) vx; (void) vy; (void) shapes;
	return 0;
}

/* (translucent sprites: the core blends them) */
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
	for (int16_t r = 0; r < h; r++)
		memset(dst->pixels + (y + r) * dst->pitch + x, 0, (size_t) w);
}

void eb_tiles(struct ESurface *dst, const struct EFlat flats[E_FLAT_TYPES],
	const struct ETileChunk *chunks, int n)
{
	(void) dst;
	for (int c = 0; c < n; c++)
		for (uint32_t row = 0; row < chunks[c].down; row++)
			for (uint32_t col = 0; col < chunks[c].across; col++) {
				const uint8_t *cell = chunks[c].cells + (row * 16 + col) * 2;
				uint16_t tf = (uint16_t) (cell[0] | cell[1] << 8), type = tf & 0x3ff;
				uint16_t frame = (tf >> 10) & 31;
				uint8_t *to = chunks[c].to + row * 8 * dst->pitch + col * 8;
				const uint8_t *from = type < E_FLAT_TYPES && flats[type].pixels != NULL
					&& frame < flats[type].frames ? flats[type].pixels + frame * 64 : NULL;
				for (int r = 0; r < 8; r++, to += dst->pitch)
					if (from != NULL)
						memcpy(to, from + r * 8, 8);
					else
						memset(to, 0, 8);
			}
}

static struct ESurface *target;
static const int16_t *bounds;

static inline void put(int x, int y, uint8_t c)
{
	if (x >= bounds[0] && x <= bounds[2] && y >= bounds[1] && y <= bounds[3])
		target->pixels[y * target->pitch + x] = c;
}

/* The engine's runs (engine.h): each a header long, then a fill's pixel or the raw pixels.
 * Flipped, a run goes down the screen: along is y. */
void eb_shape(struct ESurface *dst, const int16_t clip[4], const uint32_t *runs, int16_t x,
	int16_t y, uint8_t flipped)
{
	target = dst;
	bounds = clip;
	for (uint32_t h; (h = *runs++) != 0;) {
		int across = E_RUN_ACROSS(h), along = E_RUN_ALONG(h), len = (int) E_RUN_LENGTH(h);
		const uint8_t *px = (const uint8_t *) runs;
		int ax = flipped ? x + across : x + along, ay = flipped ? y + along : y + across;
		int sx = flipped ? 0 : 1, sy = flipped ? 1 : 0;
		for (int i = 0; i < len; i++)
			put(ax + i * sx, ay + i * sy, h & E_RUN_FILL ? px[0] : px[i]);
		runs += h & E_RUN_FILL ? 1 : (len + 3) / 4;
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

/* Sounds: mixed as the Jaguar's DSP does (four channels, each sample times its side's volume,
 * the sum saturated), into a WAV (--wav), and listed. */
#define SOUND_CHANNELS 4
static struct {
	const uint8_t *at;
	uint32_t left;
	int vl, vr, to_vl, to_vr;
	const uint8_t *round;       /* one that goes round: what it goes on with at its end */
	uint32_t round_n;
	int stopped;                /* stopped: what is left to play is its fading tail */
} channel[SOUND_CHANNELS];
#define STOP_FADE 128
static uint8_t tails[SOUND_CHANNELS][2 * STOP_FADE];

/* A stopped channel's next samples copied and faded to nothing, and played from the copy (the
 * Jaguar fades them in its ring: neither reads the sound itself after the stop). */
static void sound_tail(int c)
{
	int n = 0;
	for (; n < STOP_FADE && channel[c].left != 0; n++) {
		int v = (int16_t) (channel[c].at[0] << 8 | channel[c].at[1]);
		v = v * (STOP_FADE - 1 - n) >> 7;
		tails[c][2 * n] = (uint8_t) (v >> 8);
		tails[c][2 * n + 1] = (uint8_t) v;
		channel[c].at += 2;
		if (--channel[c].left == 0 && channel[c].round != NULL) {
			channel[c].at = channel[c].round;
			channel[c].left = channel[c].round_n;
		}
	}
	channel[c].at = tails[c];
	channel[c].left = (uint32_t) n;
	channel[c].round = NULL;
	channel[c].stopped = 1;
}
static FILE *wav;
static uint32_t wav_frames;
static int sound_frame;

int eb_sound(const uint8_t *samples, uint32_t n, int volume, int pan)
{
	int c = 0;

	/* (one that goes round is the last taken) */
	for (int k = 1; k < SOUND_CHANNELS; k++)
		if ((channel[k].round != NULL ? 0x7fffffff : channel[k].left)
			< (channel[c].round != NULL ? 0x7fffffff : channel[c].left))
			c = k;
	channel[c].at = samples;
	channel[c].left = n;
	channel[c].round = NULL;
	channel[c].stopped = 0;
	/* volume 0-127 to each side by the pan: 255 the whole */
	channel[c].vl = channel[c].to_vl = E_SIDE(volume, 127 - pan);
	channel[c].vr = channel[c].to_vr = E_SIDE(volume, pan);
	printf("frame %d: sound of %u samples, volume %d, pan %d\n", sound_frame, n, volume, pan);
	return c;
}

void eb_sound_loop(int c, const uint8_t *from, uint32_t n)
{
	if (c >= 0 && c < SOUND_CHANNELS && channel[c].left != 0 && n != 0) {
		channel[c].round = from;
		channel[c].round_n = n;
	}
}

void eb_sound_volume(int c, int volume, int pan)
{
	if (c >= 0 && c < SOUND_CHANNELS) {
		channel[c].to_vl = E_SIDE(volume, 127 - pan);
		channel[c].to_vr = E_SIDE(volume, pan);
	}
}

const uint8_t *eb_sound_from(int c)
{
	return c >= 0 && c < SOUND_CHANNELS && channel[c].left != 0 && !channel[c].stopped ? channel[c].at : NULL;
}

void eb_sound_stop(int c)
{
	if (c >= 0 && c < SOUND_CHANNELS && channel[c].left != 0 && !channel[c].stopped)
		sound_tail(c);
}

int eb_sound_using(const uint8_t *from, uint32_t n, int stop)
{
	int using = 0;

	for (int c = 0; c < SOUND_CHANNELS; c++)
		if (channel[c].left != 0 && !channel[c].stopped && channel[c].at >= from && channel[c].at < from + n) {
			using++;
			if (stop)
				sound_tail(c);
		}
	return using;
}

void eb_sound_service(void)
{
	/* (the sounds mixed straight from where they are) */
}

int eb_speech(int16_t f, uint32_t at, uint32_t n, uint32_t rate, int volume)
{
	/* (read whole, made 16-bit at the sounds' rate, straight lines between) */
	static uint8_t *raw, *made;
	static uint32_t made_bytes;
	uint32_t out = (uint32_t) ((uint64_t) n * E_SOUND_RATE / rate);
	/* (a speech still playing is cut off by the next: its samples go) */
	for (int c = 0; c < SOUND_CHANNELS; c++)
		if (made != NULL && channel[c].at >= made && channel[c].at < made + made_bytes)
			channel[c].left = 0;
	made_bytes = 2 * out + 2;
	free(raw);
	free(made);
	raw = malloc(n);
	made = malloc(2 * out + 2);
	if (raw == NULL || made == NULL || plat_file_seek(f, (int32_t) at, PLAT_SEEK_SET) != (int32_t) at
		|| plat_file_read(f, raw, (int32_t) n) != (int32_t) n)
		return -1;
	for (uint32_t k = 0; k < out; k++) {
		uint64_t p = (uint64_t) k * rate * 65536 / E_SOUND_RATE;
		uint32_t i = (uint32_t) (p >> 16), fr = (uint32_t) (p & 0xffff);
		int a = raw[i] - 128, b = (i + 1 < n ? raw[i + 1] : 128) - 128;
		int v = (a << 8) + (((b - a) * (int) fr) >> 8);
		made[2 * k] = (uint8_t) (v >> 8);
		made[2 * k + 1] = (uint8_t) v;
	}
	printf("speech of %u samples at %u Hz\n", n, rate);
	return eb_sound(made, out, volume, 64);
}

/* The music: the ring played by the engine's OPL2 a block at a time, as the Jaguar's DSP. */
static struct EOplStream music_stream;
static int16_t music_block[E_OPL_BLOCK];
static int music_left;

void eb_music_ring(uint8_t *ring, uint32_t size)
{
	music_stream.ring = ring;
	music_stream.mask = size - 1;
	eb_music_restart();
}

uint32_t eb_music_read(void)
{
	return music_stream.rd;
}

void eb_music_written(uint32_t wr)
{
	music_stream.wr = wr;
}

void eb_music_restart(void)
{
	e_opl_reset();
	music_stream.rd = music_stream.wr = music_stream.wait = music_stream.frac = 0;
	music_stream.ended = 0;
	music_left = 0;
}

/* (the songs played from their writes: nothing to do) */
void eb_music_track(int track, uint32_t pos, uint32_t ring_at)
{
	(void) track; (void) pos; (void) ring_at;
}

static int music_gain = E_MUSIC_GAIN;

void eb_music_gain(int gain)
{
	music_gain = gain;
}

int eb_music_ended(void)
{
	return music_stream.ended;
}

static int music_sample(void)
{
	if (music_stream.ring == NULL)
		return 0;
	if (music_left == 0) {
		e_opl_block(&music_stream, music_block);
		music_left = E_OPL_BLOCK;
	}
	return music_block[E_OPL_BLOCK - music_left--];
}

static void wav_put(uint32_t v, int bytes)
{
	for (int k = 0; k < bytes; k++)
		fputc((int) (v >> (8 * k)) & 255, wav);
}

static void wav_header(void)
{
	fseek(wav, 0, SEEK_SET);
	fwrite("RIFF", 1, 4, wav);
	wav_put(36 + wav_frames * 4, 4);
	fwrite("WAVEfmt ", 1, 8, wav);
	wav_put(16, 4);
	wav_put(1, 2);
	wav_put(2, 2);
	wav_put(E_SOUND_RATE, 4);
	wav_put(E_SOUND_RATE * 4, 4);
	wav_put(4, 2);
	wav_put(16, 2);
	fwrite("data", 1, 4, wav);
	wav_put(wav_frames * 4, 4);
}

/* The sound of blanks more blanks (at 60 a second). */
static void mix(int blanks)
{
	static uint32_t owed;

	owed += (uint32_t) blanks * E_SOUND_RATE;
	/* (a volume changed a step a blank, as the Jaguar's interrupt does it) */
	for (int c = 0; c < SOUND_CHANNELS; c++)
		for (int b = 0; b < blanks; b++) {
			channel[c].vl += (channel[c].vl < channel[c].to_vl) - (channel[c].vl > channel[c].to_vl);
			channel[c].vr += (channel[c].vr < channel[c].to_vr) - (channel[c].vr > channel[c].to_vr);
		}
	for (; owed >= 60; owed -= 60) {
		int32_t l = 0, r = 0, m = wav != NULL ? music_sample() * music_gain / E_MUSIC_GAIN : 0;
		for (int c = 0; c < SOUND_CHANNELS; c++) {
			if (channel[c].left == 0)
				continue;
			int v = (int16_t) (channel[c].at[0] << 8 | channel[c].at[1]);
			channel[c].at += 2;
			channel[c].left--;
			if (channel[c].left == 0 && channel[c].round != NULL) {
				channel[c].at = channel[c].round;
				channel[c].left = channel[c].round_n;
			}
			l += v * channel[c].vl >> 8;
			r += v * channel[c].vr >> 8;
		}
		l += m;
		r += m;
		l = l > 32767 ? 32767 : l < -32768 ? -32768 : l;
		r = r > 32767 ? 32767 : r < -32768 ? -32768 : r;
		if (wav != NULL) {
			wav_put((uint32_t) l & 0xffff, 2);
			wav_put((uint32_t) r & 0xffff, 2);
			wav_frames++;
		}
	}
}

uint32_t eb_clock(void)
{
	return (uint32_t) clock();
}

void eb_log(const char *text)
{
	fputs(text, stderr);
}

static const uint8_t *save_palette;    /* (the front's, when it is shown) */
static const uint8_t *save_palette_get(void) { return save_palette; }
static void save_palette_set(const uint8_t *p) { save_palette = p; }

static void save(const char *name)
{
	const uint8_t *pal = save_palette != NULL ? save_palette : e_palette();
	FILE *f = fopen(name, "wb");

	if (f == NULL)
		return;
	fprintf(f, "P6\n%d %d\n255\n", E_VIEW_W, E_VIEW_H);
	for (int y = 0; y < E_VIEW_H; y++)
		for (int x = 0; x < E_VIEW_W; x++) {
			uint8_t i = frame.pixels[y * frame.pitch + x];
			if (layers && i == 0)
				i = shown_ring->pixels[(shown_y + y) % shown_ring->h * shown_ring->pitch
					+ (shown_x + x) % shown_ring->w];
			const uint8_t *c = pal + i * 3;
			uint8_t rgb[3] = { (uint8_t) (c[0] << 2 | c[0] >> 4), (uint8_t) (c[1] << 2 | c[1] >> 4),
				(uint8_t) (c[2] << 2 | c[2] >> 4) };
			fwrite(rgb, 1, 3, f);
		}
	fclose(f);
}

/* --avatar: the avatar walks dx, dy a frame (a cell every other frame), the 31 NPCs nearest it
 * with it, picked again when it has gone 8 cells; the view on it; the ceiling over it */
static struct ENpc npcs[400];
/* What was said or read since the last step that did something (the "heard" check). */
static char heard[8192];
static int play_slain_held;    /* what the last slain carried (things, deep) */
static int nheard;
static const char *heard_line(const char *s)
{
	int n = (int) strlen(s);

	if (nheard + n + 2 < (int) sizeof heard) {
		memcpy(heard + nheard, s, (size_t) n);
		nheard += n;
		heard[nheard++] = ' ';
		heard[nheard] = 0;
	}
	return s;
}
static int nnpcs;
static int start_minutes = 6 * 60, time_given;

static void save(const char *name);
static void mix(int blanks);

/* ---- the intro's frames (--intro): the blanks counted, the sound mixed for them, pictures
 * saved at --intro-every blanks ---- */
static uint32_t intro_blanks, intro_every, intro_next;
static const char *intro_out;

struct ESurface *eb_frame_next(void)
{
	return &frame;
}

static int screen_run;            /* --credits, --quotes, --the-end k: 1, 2, 3 */
static int ending_run, ending_days = -1;   /* --ending k[,days]: the ending run, as --intro */

int eb_frame_show(const uint8_t rgb[768], int ticks)
{
	int n = ticks > 0 ? ticks : 1;
	mix(n);
	intro_blanks += (uint32_t) n;
	if (getenv("U7_TRACE_INTRO") && intro_blanks % 300 < (uint32_t) n)
		fprintf(stderr, "blank %u: song over %d ended %d\n", intro_blanks, e_music_song_over(), music_stream.ended);
	if (intro_every != 0 && intro_blanks >= intro_next) {
		char name[300];
		snprintf(name, sizeof name, "%s.%05u.ppm", intro_out != NULL ? intro_out : "intro", intro_blanks);
		static uint8_t pal[768];
		memcpy(pal, rgb, sizeof pal);
		const uint8_t *was = save_palette_get();
		save_palette_set(pal);
		save(name);
		save_palette_set(was);
		while (intro_next <= intro_blanks)
			intro_next += intro_every;
	}
	/* (the ending's last page waits for a key: one pressed when it has had its time) */
	return (ending_run || screen_run) && intro_blanks >= 30000 ? E_KEY_NEXT : 0;
}

int eb_frame_again(const uint8_t rgb[768], int ticks)
{
	return eb_frame_show(rgb, ticks);       /* (one frame here: the same) */
}

static uint32_t world_blanks;    /* (the walk's: four blanks a frame) */

uint32_t eb_blanks(void)
{
	return intro_blanks + world_blanks;
}

void eb_idle(int32_t blanks)
{
	(void) blanks;              /* (nothing to do meanwhile here) */
}

static const char *path;
/* --front keys: the main menu run a tick a key (. none, u d l r up down left right, a the pad's
 * A, b its B), then drawn into --out (or front.ppm) and what was chosen printed */
static const char *front_keys;
/* --intro k: the intro run, a picture saved every k blanks (0 none) into --out's prefix, the sound
 * into --wav */
static int intro_run;
static int from_x = -1, from_y = -1, from_z = -1;
static int route_x = -1, route_y = -1, route_z;

/* --route: the avatar's step on its route to route_x, route_y (planned the first time), as an
 * NPC's (world.c): 1 and the step's dx, dy; 0 when it stays; -1 when there or given up. */
static int route_n = -1;        /* (the route planned: its ways; -1 none yet) */
static int route_step(uint16_t tf, int16_t *ax, int16_t *ay, uint8_t *az, int *dx, int *dy, int f)
{
	static const int8_t way_x[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
	static const int8_t way_y[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };
	static struct EWay way[E_ROUTE_WAYS];
	static int next, failures;
	int door;

	*dx = *dy = 0;
	if (route_n < 0 || failures > 3) {
		route_n = e_route_plan(tf, *ax, *ay, *az, (int16_t) route_x, (int16_t) route_y, (uint8_t) route_z, 400, way);
		next = failures = 0;
		printf("frame %d: route from %d,%d,%d:", f, *ax, *ay, *az);
		for (int k = 0; k < route_n; k++)
			printf(" %d,%d,%d", way[k].x, way[k].y, way[k].z);
		printf("%s\n", route_n ? "" : " none");
		if (route_n == 0)
			return -1;
	}
	if (*ax == route_x && *ay == route_y && *az == route_z)
		return -1;
	if (next < route_n - 1 && *ax == way[next].x && *ay == way[next].y && *az == way[next].z)
		next++;
	int16_t x = *ax, y = *ay;
	uint8_t z = *az;
	int d = e_route_step(tf, &x, &y, &z, way[next].x, way[next].y, way[next].z, E_ROUTE_STOP, &door);
	if (d >= 0 && door) {
		int k = e_door_at(tf, (int16_t) (x + way_x[d]), (int16_t) (y + way_y[d]), z);
		if (k >= 0 && e_door_shut(k) && e_door_toggle(k)) {
			printf("frame %d: a door opened at %d,%d\n", f, x + way_x[d], y + way_y[d]);
			return 0;
		}
		d = e_route_step(tf, &x, &y, &z, way[next].x, way[next].y, way[next].z, E_ROUTE_AVOID, &door);
	}
	if (d < 0) {
		failures++;
		return 0;
	}
	*dx = way_x[d];
	*dy = way_y[d];
	*ax = x;
	*ay = y;
	*az = z;
	return 1;
}

static int list_npcs;           /* --npcs: those in view listed with each picture */
static int appear_frame;        /* --appear f: the avatar far off till frame f */
static int use_dx, use_dy, use_ahead;     /* --use-ahead dx,dy: the item ahead used (as A does) */
static int aim_dx, aim_dy, aim_given;  /* --aim dx,dy: pointed at, pixels from the avatar's feet */
static int put_type = -1;
static int party_numbers[8], nparty_numbers;
static int spawn_type = -1, spawn_n;    /* --spawn type,n: monsters put 6 cells south, fighting */
static int combat_on;
static int save_slot, load_slot;
static int show_equipment;
static int jolt;                /* an earthquake's: the next picture jolted */
static const char *hand_keys;   /* --hand "keys": the hand tried (m dx,dy, a, b, o, k; the pad's C:
                                 * l click (look), u double click (use), g drag begun, p let go) */
static const char *book_keys;   /* --book "keys": a spellbook of every spell (and 10 of each reagent)
                                 * given the avatar and opened at frame 6, the keys (l r u d a b) pressed */
static int die_at = -1;         /* --die f: the avatar killed at frame f of a walk */
static int weather_type = -1, weather_at = 4;  /* --weather type[,f]: SetWeather(type) at frame f of a walk; 255: an egg's end */
static int hurt_at = -1;        /* --hurt f: the avatar's damage flash at frame f */
static int calm_at = -1;        /* --calm f: the weather dying down (an egg's end) at frame f */
static int steal_dx = 0, steal_dy = 8;
static int use_type_at[4] = { -1, -1, -1, -1 }, use_type[4], nuse_types;   /* --use-type f,type (up to 4): the nearest of it double-clicked at frame f */
static int give_type = -1, give_quality;   /* --give type,quality: put in the avatar's pack at the start */
static int bstep_at[8], bstep_way[8], nbsteps;   /* --barge-step f,way (up to 8): the barge under the avatar stepped as a script steps it (9 up, 8 down) */
static int sail_at = -1;        /* --sail f: at frame f the barge under the avatar sailed (the walk steers it) */
static int charm_at = -1;       /* --charm f: the first spawned monster charmed (to the good side) at frame f */
void kind_charm(int k, int side);
void kind_kill(int i);
int kind_dead_party(struct EThing *out, int most);
extern struct ENpc *npc;
int avatar_index(void);
int kind_resurrect(const struct EThing *body);
static int crime_at = -1;       /* --crime f: an attack seen to at frame f (as ReportCrime with none seen to) */
void kind_report_crime(int ref, int16_t ox, int16_t oy, uint8_t oz, int owned, int hostile, int usable);
static int guards_at = -1;      /* --guards f: the guards called at frame f (to arrest the avatar) */
void kind_call_guards(int quiet);
static int steal_at = -1;       /* --steal f: at frame f the nearest item not free to take within reach taken with the hand and put down a cell east */
static int knock_at = -1;
static int wield_type = -1, wield_ammo = -1;    /* --wield type[,ammo]: the avatar armed (its quality 20: a wand's charges, a pile's count; and 20 of the ammunition) */
static int sprite_n = -1, sprite_dx, sprite_dy;     /* --sprite n[,dx,dy]: played once at the avatar's cell (and dx, dy), frame 20 */       /* --knock f: the avatar knocked out (at -2) at frame f */
static int set_flags[8], nset_flags;    /* --flag n: usecode flag n set at the start */
static int invisible;           /* --invisible: the avatar invisible from the start */
static int opening;             /* --opening: a new game's start, the avatar held till its moongate */
static int show_eggs;           /* --eggs: the eggs read in, and the monster eggs set or hatched */
static const char *avatar_name;  /* --name: the avatar's (as the front's new character) */
static int female;              /* --female: the avatar a woman (as the original's character made) */      /* --equipment: what the avatar and NPCs 1-4 wear */
static int save_at = -1, load_at = -1;  /* --save-at f, --load-at f: slot 9 saved, loaded, mid-walk */        /* --save n: saved at the end; --load n: loaded at the start */           /* --combat: the party in combat mode */   /* --party a,b,..: NPCs joining at the start */
static int uc_at_frame = -1, uc_at_function, uc_at_event, uc_at_item = -356;   /* --uc-at f,fn,ev[,item]: asked for at frame f (for the avatar, else that item) */
static int uc_function = -1, uc_event = 1;     /* --uc-event n: the event it is run with */
static int after_ticks;         /* --ticks n: the scripts run n ticks after (the functions they ask for) */    /* --uc-function n: run on the item ahead instead of its own */
static const char *inv_keys;    /* --inv k..: keys pressed in the container opened (l r u d a b c) */
static int inv_avatar;          /* --inv-avatar: the avatar's backpack opened */
static int find_types[4];       /* --find a,b,..: those shapes about the avatar listed */        /* --put type: an item of it put beside the avatar (to use) */
static int use_near;             /* --use-near: each usable item about the avatar used */
static int use_all;              /* --use-all: each shape's usecode run on an item of it */
/* --play file: a play-through's steps, one a line, each run when the one before is over (a
 * conversation ended, a wait run out): say text | goto x y z | wait frames | talk npc [answers] |
 * answers a,b,.. | use type [answers] | uc function item event | flag n v | expect n v text |
 * give type quality [count] | count type least text | join npc | hour h | save slot | load slot |
 * shot name | end. Answers are picked as they are offered (one not offered is reported and
 * left out); with none left, "bye", else the first. */
static FILE *play;
/* Where a play's taken items go: the avatar's backpack (as a player drops them on it), else
 * the avatar. */
static int play_pack(void)
{
	int i = e_held_find(E_HELD_ON(0), 801, -1, -1, -1);

	return i >= 0 ? i : E_HELD_ON(0);
}

static int play_wait, play_over, play_failed, play_passed;
static char play_answers[600], play_shot[64];
static const char *play_next;
static char play_again[700];
static int trek_on, trek_x, trek_y, trek_z, trek_legs, trek_most;
static uint8_t trek_seen[4096];
static int trek_held, trek_held_x, trek_held_y;
static int trek_waited, trek_from_x, trek_from_y, trek_to_x, trek_to_y;
static char trek_text[120];
static int play_sail_way, play_sail_left;
static int play_went = -1;
static char number_text[24][64];
static int number_value[24], nnumber_rules;
static int play_walk_left;
static int play_found;         /* how many the last "find" counted */
static int play_fly_x = -1, play_fly_y;
static int play_target_type = -1, play_target_npc = -1;
static char picked[200][40], given[24][40];
static int npicked, ngiven, used[24], play_talking;
static int talk_npc = -1;       /* --talk n: NPC n's conversation, printed (or with --out shown) */
static int out_pictures;        /* --out given */
static const char *talk_answers; /* --answers a,b,...: the answers picked */

static void walk_avatar(int dx, int dy, int n, const char *out, int every)
{
	int me = -1, leg_dx = dx, leg_dy = dy, leg_n = path ? 0 : n / 2;
	const char *next = path;

	nnpcs = e_npcs(npcs, 400);
	for (int i = 0; i < nnpcs; i++)
		if (npcs[i].number == 0)
			me = i;
	if (me < 0) {
		fprintf(stderr, "no avatar in NPC.DAT\n");
		return;
	}
	if (from_x >= 0) {
		npcs[me].x = (int16_t) from_x;
		npcs[me].y = (int16_t) from_y;
		if (from_z >= 0)
			npcs[me].z = (uint8_t) from_z;
	}
	if (invisible)
		npcs[me].flags |= 1;    /* (--invisible: the avatar so from the start) */
	if (avatar_name != NULL) {
		/* as the front's new character: the name */
		memset(npcs[me].name, 0, sizeof npcs[me].name);
		strncpy(npcs[me].name, avatar_name, sizeof npcs[me].name - 1);
	}
	if (female) {
		/* as the original's character made a woman: her shape (989), the flag off */
		npcs[me].male = 0;
		npcs[me].tf = (uint16_t) ((npcs[me].tf & ~0x3ffu) | 989);
	}
	int16_t ax = npcs[me].x, ay = npcs[me].y;
	uint8_t az = npcs[me].z;
	int16_t appear_x = ax, appear_y = ay;
	if (appear_frame > 0) {
		/* far off (as if elsewhere in the world) till then */
		ax = (int16_t) (ax > 1536 ? ax - 400 : ax + 400);
	}
	uint16_t type = npcs[me].tf & 0x3ff;
	int dir = dy < 0 ? 0 : dx > 0 ? 1 : dy > 0 ? 2 : 3;
	for (int m = 0; m < E_MOVERS; m++)
		e_mover_add(0, 0, 0, 0);
	e_mover_set(0, npcs[me].tf, ax, ay, az);
	e_world_init(npcs, nnpcs, time_given ? start_minutes : e_import_minutes(start_minutes), 0);
	if (!opening)
		e_uc_set_dont_move(0);  /* (the avatar held only for the opening: --opening) */
	e_uc_import();              /* (a played game imported: its flags, party, timers, hold) */
	for (int k = 0; k < nset_flags; k++)
		e_uc_set_flag(set_flags[k], 1);
	if (wield_type >= 0) {
		/* (a test: what the avatar holds in its hand given up, the weapon worn there, the
		 * ammunition in its slot) */
		int h = e_held_in_slot(0, 1), w, a;
		if (h >= 0)
			e_held_remove(h);
		w = e_held_add((uint16_t) wield_type, 20, E_HELD_LOOSE);  /* (20 charges; of those counted, 20) */
		printf("wield %d: %d\n", wield_type, w >= 0 ? e_held_wear(w, 0, 99) : -1);
		if (wield_ammo >= 0 && (a = e_held_add((uint16_t) wield_ammo, 20, E_HELD_LOOSE)) >= 0)
			printf("ammunition %d: %d\n", wield_ammo, e_held_wear(a, 0, 99));
	}
	e_world_step(0, ax, ay);
	for (int n = 0; show_equipment && n <= 4; n++) {
		printf("NPC %d wears:", n);
		for (int sl = 0; sl <= 11; sl++) {
			int k = e_held_in_slot(n, sl);
			if (k >= 0)
				printf(" [%d] %d", sl, e_held_tf(k) & 0x3ff);
		}
		printf("  (weight %d)\n", e_held_weight(E_HELD_ON(n)));
	}
	if (load_slot > 0) {
		int ok = e_load_game(load_slot, 0);
		nnpcs = (int) e_save_count("NPCS");
		e_world_avatar_where(&ax, &ay, &az);
		e_mover_set(0, npcs[me].tf, ax, ay, az);
		printf("load %d: %d, avatar %d,%d,%d, %02d:%02d, held %d\n", load_slot, ok, ax, ay, az,
			e_world_minutes() / 60 % 24, e_world_minutes() % 60, e_held_used());
		if (save_slot > 0 && n <= 1) {
			/* (load then save, nothing between: the files the same) */
			printf("save %d: %d\n", save_slot, e_save_game(save_slot));
			return;
		}
	}
	for (int k = 0; k < nparty_numbers; k++)
		printf("party: NPC %d joins: %d\n", party_numbers[k], e_uc_join(party_numbers[k]));
	for (int k = 0; k < spawn_n; k++)
		printf("spawn: %d\n", e_world_spawn(spawn_type, (int16_t) (ax - spawn_n + 2 * k), (int16_t) (ay + 6), az));
	nnpcs = nnpcs + spawn_n;    /* (the world's own count went on) */
	if (combat_on)
		e_combat_mode(1);
	if (talk_npc >= 0 && out_pictures) {
		/* the conversation shown: a picture at each stop, the answers picked from the list (then
		 * bye, else the first offered) */
		const char *next = talk_answers;
		int pic = 0;
		if (put_type >= 0)
			e_thing_put((uint16_t) put_type, (int16_t) (ax + 1), ay, az, 10, NULL);   /* (beside it: quality 10) */
		e_set_view((int16_t) (ax - E_VIEW_CELLS_X / 2), (int16_t) (ay - E_VIEW_CELLS_Y / 2));
		e_follow(0);
		if (!e_talk_start(talk_npc)) {
			printf("no conversation\n");
			return;
		}
		while (e_talk_active() && pic < 300) {
			char name[256];
			e_draw(&frame);
			e_talk_draw(&frame);
			eb_finish();
			snprintf(name, sizeof name, "%s.talk%03d.ppm", out, pic++);
			save(name);
			printf("-- picture %d\n", pic - 1);
			for (int pl = 0; pl < 2; pl++)
				for (int l = 0; e_talk_line(pl, l); l++)
					printf("%d| %s\n", pl, heard_line(e_talk_line(pl, l)));
			char pick[64] = "";
			if (next != NULL && *next) {
				const char *c = strchr(next, ',');
				size_t len = c ? (size_t) (c - next) : strlen(next);
				snprintf(pick, sizeof pick, "%.*s", (int) len, next);
			}
			if (pick[0] && e_talk_choose(pick)) {
				printf("> %s\n", pick);
				const char *c = strchr(next, ',');
				next = c ? c + 1 : NULL;
			} else if (!pick[0] && e_talk_choose("bye"))
				printf("> bye\n");
			else
				e_talk_key(E_KEY_NEXT);
		}
		printf("(conversation over, %d pictures)\n", pic);
		return;
	}
	if (hand_keys != NULL) {
		/* the hand (the Jaguar's held A): opened at the avatar's feet, then the keys: m dx,dy
		 * moves it, a (A) takes or puts, b (B), o (Option: the paperdolls), k (the backpack),
		 * L R U D (the slider's left, right, up, down);
		 * after each its state and a picture */
		int pic = 0;
		e_set_view((int16_t) (ax - E_VIEW_CELLS_X / 2), (int16_t) (ay - E_VIEW_CELLS_Y / 2));
		e_follow(0);
		e_draw(&frame);
		if (put_type >= 0)
			printf("  put shape %d beside the avatar: %d\n", put_type,
				e_thing_put((uint16_t) put_type, (int16_t) (ax + 1), ay, az, 10, NULL));   /* (quality 10) */
		e_hand_open((E_VIEW_CELLS_X / 2) * 8 + 7 - az * 4, (E_VIEW_CELLS_Y / 2) * 8 + 7 - az * 4);
		for (const char *k = hand_keys; *k; ) {
			char c = *k++;
			int dx = 0, dy = 0;
			if (c == ' ')
				continue;
			if (c == 'm' && sscanf(k, "%d,%d", &dx, &dy) == 2) {
				while (*k && *k != ' ')
					k++;
				e_hand_move(dx, dy);
			} else if (c == 'a')
				e_hand_key(E_KEY_NEXT);
			else if (c == 'b')
				e_hand_key(E_KEY_BACK);
			else if (c == 'o')
				e_inv_avatar_key();
			else if (c == 'k')
				e_inv_open_avatar();
			else if (c == 'L' || c == 'R' || c == 'U' || c == 'D')
				e_hand_key(c == 'L' ? E_KEY_LEFT : c == 'R' ? E_KEY_RIGHT : c == 'U' ? E_KEY_UP : E_KEY_DOWN);
			else if (c == 'l')
				e_hand_look();  /* (the pad's C clicked: looked at) */
			else if (c == 'u') {
				e_hand_use();   /* (C double-clicked: used; a conversation run through) */
				for (int turns = 0; e_talk_active() && turns < 50; turns++) {
					for (int pl = 0; pl < 2; pl++)
						for (int l = 0; e_talk_line(pl, l); l++)
							printf("  %d| %s\n", pl, heard_line(e_talk_line(pl, l)));
					e_talk_key(E_KEY_NEXT);
				}
			} else if (c == 'g') {
				int16_t gx, gy;
				e_hand_where(&gx, &gy);
				e_hand_grab(gx, gy);    /* (C held and moved: a drag begun here) */
			} else if (c == 'p')
				e_hand_drop();  /* (C let go) */
			int16_t hx, hy;
			e_hand_where(&hx, &hy);
			int i = e_hand_carrying();
			{
				struct EThing pt;
				int pm, ph = e_pick(hx, hy, &pt, &pm);
				printf("  (under it: %s shape %d frame %d at %d,%d,%d mover %d class %d weight %d quality %d)\n",
					ph ? "item" : "ground", pt.tf & 0x3ff, pt.tf >> 10 & 31, pt.x, pt.y, pt.z, pm,
					e_shape_class(pt.tf & 0x3ff), e_type_weight(pt.tf & 0x3ff), ph ? e_thing_quality(&pt) : -9);
			}
			printf("  hand %c at %d,%d: %s%s", c, hx, hy, e_hand_active() ? "open" : "closed",
				e_hand_sliding() ? " (how many?)" : "");
			if (i >= 0)
				printf(", carrying shape %d frame %d quality byte %d", e_held_tf(i) & 0x3ff, e_held_tf(i) >> 10 & 31,
					e_held_byte(i));
			printf("; the avatar's gold %d, held items %d\n", e_held_count(E_HELD_ON(0), 644, -1, -1),
				e_held_used());
			if (out_pictures) {
				char name[256];
				e_draw(&frame);
				e_inv_draw(&frame);
				e_hand_draw(&frame);
				eb_finish();
				snprintf(name, sizeof name, "%s.hand%02d.ppm", out, pic++);
				save(name);
			}
		}
		return;
	}
	if (use_near) {
		/* each item about the avatar with usecode, used as the Jaguar's A uses it (the
		 * conversation screen's run: the first answer, the first number) */
		static struct EThing found[64];
		int16_t wx0, wy0, wx1, wy1;
		e_set_view((int16_t) (ax - E_VIEW_CELLS_X / 2), (int16_t) (ay - E_VIEW_CELLS_Y / 2));
		e_follow(0);
		e_draw(&frame);         /* (the world about read in) */
		e_near_window(&wx0, &wy0, &wx1, &wy1);
		for (int k = 0; k < 4 && find_types[k] > 0; k++) {
			static struct EThing f[32];
			int n = e_things((uint16_t) find_types[k], wx0, wy0, wx1, wy1, f, 32);
			for (int j = 0; j < n; j++)
				printf("found shape %d frame %d at %d,%d,%d (%+d,%+d from the avatar) quality %d\n",
					find_types[k], f[j].tf >> 10 & 31, f[j].x, f[j].y, f[j].z, f[j].x - ax, f[j].y - ay,
					e_thing_quality(&f[j]));
		}
		if (put_type >= 0)
			e_thing_add((uint16_t) put_type, (int16_t) (ax + 1), ay, az, NULL);
		if (use_ahead) {
			/* the item ahead, as the Jaguar's A finds it */
			struct EThing t;
			if (inv_avatar)
				e_inv_open_paperdoll(0);
			else if (!e_thing_ahead(ax, ay, az, use_dx, use_dy, e_inv_actionable, &t)) {
				printf("nothing usable ahead\n");
				return;
			} else {
				printf("== ahead: shape %d frame %d at %d,%d,%d\n", t.tf & 0x3ff, t.tf >> 10 & 31, t.x, t.y, t.z);
				if (uc_function >= 0)
					e_talk_run(uc_function, &t, uc_event);
				else if (!e_inv_open_thing(&t))
					e_talk_use(&t);
			}
			for (const char *k = inv_keys; e_inv_active(); k = k && *k ? k + 1 : k) {
				/* a container shown: its items, the keys pressed (then shut) */
				static int pic;
				int list[64], n = e_inv_items(list, 64);
				printf("  gumps %d, %d items (avatar's gold %d, held %d):", e_inv_depth(), n,
					e_held_count(E_HELD_ON(0), 644, -1, -1), e_held_used());
				for (int j = 0; j < n; j++)
					printf(" %s%d/%d", list[j] == e_inv_picked() ? "*" : "", e_held_tf(list[j]) & 0x3ff,
						e_held_quantity(list[j]));
				printf("%s\n", e_inv_refused() >= 0 ? " (refused)" : "");
				if (out_pictures) {
					char name[256];
					e_draw(&frame);
					e_inv_draw(&frame);
					eb_finish();
					snprintf(name, sizeof name, "%s.inv%02d.ppm", out, pic++);
					save(name);
				}
				char c = k && *k ? *k : 'b';
				printf("  key %c\n", c);
				if (c == 'o')
					e_inv_avatar_key();
				else
				e_inv_key(c == 'l' ? E_KEY_LEFT : c == 'r' ? E_KEY_RIGHT : c == 'u' ? E_KEY_UP
					: c == 'd' ? E_KEY_DOWN : c == 'a' ? E_KEY_NEXT : c == 'c' ? E_KEY_TAKE : E_KEY_BACK);
				for (int turns = 0; e_talk_active() && turns < 50; turns++) {
					for (int pl = 0; pl < 2; pl++)
						for (int l = 0; e_talk_line(pl, l); l++)
							printf("  %d| %s\n", pl, heard_line(e_talk_line(pl, l)));
					e_talk_key(E_KEY_NEXT);
				}
			}
			for (int turns = 0; e_talk_active() && turns < 50; turns++) {
				int16_t px, py;
				for (int pl = 0; pl < 2; pl++)
					for (int l = 0; e_talk_line(pl, l); l++)
						printf("  %d| %s\n", pl, heard_line(e_talk_line(pl, l)));
				if (e_talk_targeting(&px, &py)) {
					/* pointed at: from the avatar's feet on the screen (or let go) */
					struct EThing p;
					int m, sx = (E_VIEW_CELLS_X / 2) * 8 + 7 - az * 4 + aim_dx;
					int sy = (E_VIEW_CELLS_Y / 2) * 8 + 7 - az * 4 + aim_dy;
					e_talk_aim(sx, sy);
					int hit = e_pick((int16_t) sx, (int16_t) sy, &p, &m);
					printf("  target at %d,%d: %s shape %d frame %d at %d,%d,%d mover %d\n", sx, sy,
						hit ? "item" : "ground", p.tf & 0x3ff, p.tf >> 10 & 31, p.x, p.y, p.z, m);
					if (out_pictures) {
						char name[256];
						e_draw(&frame);
						e_talk_draw(&frame);
						eb_finish();
						snprintf(name, sizeof name, "%s.aim.ppm", out);
						save(name);
					}
					e_talk_key(aim_given ? E_KEY_NEXT : E_KEY_BACK);
					continue;
				}
				e_talk_key(E_KEY_NEXT);
			}
			printf("  (over)\n");
			for (int tick = 0; tick <= after_ticks; tick++) {
				/* then the scripts, the functions asked for (their questions: the first answer) */
				int16_t px, py;
				uint8_t pz;
				uint16_t ptf;
				int f, it, ev;
				if (e_world_avatar_pose(&px, &py, &pz, &ptf)) {
					printf("  tick %d: avatar at %d,%d,%d shape %d frame %d\n", tick, px, py, pz, ptf & 0x3ff,
						ptf >> 10 & 31);
					if (out_pictures) {
						char name[256];
						e_mover_set(0, ptf, px, py, pz);
						e_set_view((int16_t) (px - E_VIEW_CELLS_X / 2), (int16_t) (py - E_VIEW_CELLS_Y / 2));
						e_draw(&frame);
						eb_finish();
						snprintf(name, sizeof name, "%s.pose%03d.ppm", out, tick);
						save(name);
					}
				}
				static int was_faded;
				if (e_uc_faded() != was_faded)
					printf("  tick %d: %s, %02d:%02d\n", tick, (was_faded = e_uc_faded()) ? "faded out" : "faded in",
						e_world_minutes() / 60 % 24, e_world_minutes() % 60);
				if (!e_talk_active() && e_uc_request(&f, &it, &ev)) {
					printf("  tick %d: function 0x%x for %d (event %d)\n", tick, f, it, ev);
					e_talk_start_ref(f, it, ev);
				}
				for (int turns = 0; e_talk_active() && turns < 50; turns++) {
					for (int pl = 0; pl < 2; pl++)
						for (int l = 0; e_talk_line(pl, l); l++)
							printf("  %d| %s\n", pl, heard_line(e_talk_line(pl, l)));
					e_talk_key(E_KEY_NEXT);
				}
				e_uc_scripts_step();
			}
			return;
		}
		for (int type = 0; type < 1024; type++) {
			if (!e_usable((uint16_t) type))
				continue;
			int n = e_things((uint16_t) type, wx0, wy0, wx1, wy1, found, 64);
			for (int k = 0; k < n && k < 3; k++) {
				printf("== shape %d frame %d at %d,%d,%d\n", type, found[k].tf >> 10 & 31, found[k].x,
					found[k].y, found[k].z);
				int turns = 0;
				static int pic;
				e_talk_use(&found[k]);
				while (e_talk_active() && turns++ < 200) {
					for (int pl = 0; pl < 2; pl++)
						for (int l = 0; e_talk_line(pl, l); l++)
							printf("  %d| %s\n", pl, heard_line(e_talk_line(pl, l)));
					if (out_pictures) {
						char name[256];
						e_draw(&frame);
						e_talk_draw(&frame);
						eb_finish();
						snprintf(name, sizeof name, "%s.use%03d.ppm", out, pic++);
						save(name);
						printf("-- picture %d\n", pic - 1);
					}
					e_talk_key(E_KEY_NEXT);
				}
			}
		}
		return;
	}
	if (use_all) {
		/* each shape's function (0-1023) used on an item of that shape made for it (loose):
		 * the first answer, the first number, to its end */
		for (int type = 0; type < 1024; type++) {
			int i = e_held_add((uint16_t) type, 0, E_HELD_LOOSE);
			int r = e_uc_start(type, E_HELD_REF + i, 1), turns = 0;
			if (r == E_UC_DONE && i >= 0) {
				e_held_remove(i);
				continue;
			}
			printf("== shape %d\n", type);
			while (r != E_UC_DONE && turns++ < 200) {
				if (r == E_UC_SAY) {
					printf("  say: %.100s\n", e_uc_text());
					r = e_uc_resume(NULL);
				} else if (r == E_UC_NUMBER) {
					int lo, hi, st, in;
					e_uc_number(&lo, &hi, &st, &in);
					r = e_uc_resume_number(in);
				} else {
					const char *list[40];
					int n = e_uc_answers(list, 40);
					printf("  ask: %s\n", n > 0 ? list[0] : "-");
					r = e_uc_resume(n > 0 ? list[0] : "");
				}
			}
			e_held_remove(i);
		}
		return;
	}
	if (talk_npc >= 0) {
		/* the NPC's conversation (its usecode, as spoken to), the answers picked from the list
		 * (then "bye", else the first offered) */
		const char *next = talk_answers;
		int r = e_uc_start(0x400 + talk_npc, -talk_npc, 1), turns = 0;
		while (r != E_UC_DONE && turns++ < 400) {
			if (r == E_UC_SAY) {
				int frame, face = e_uc_speaker(&frame);
				printf("[face %d/%d] %s\n", face, frame, e_uc_text());
				r = e_uc_resume(NULL);
				continue;
			}
			if (r == E_UC_NUMBER) {
				/* a number: "#n" next in the list, else the first offered */
				int lo, hi, step, init, v;
				e_uc_number(&lo, &hi, &step, &init);
				v = init;
				if (next != NULL && *next == '#') {
					v = atoi(next + 1);
					const char *c = strchr(next, ',');
					next = c ? c + 1 : NULL;
				}
				printf("  number %d to %d by %d (%d): > %d\n", lo, hi, step, init, v);
				r = e_uc_resume_number(v);
				continue;
			}
			const char *list[40];
			char pick[64] = "";
			int n = e_uc_answers(list, 40);
			printf("  answers:");
			for (int k = 0; k < n; k++)
				printf(" [%s]", list[k]);
			printf("\n");
			static char tried[64][40];
			static int ntried;
			if (next != NULL && !strcmp(next, "auto")) {
				/* the newest answer not yet tried, forty at most, then bye */
				for (int k = n - 1; k >= 0 && !pick[0] && ntried < 40; k--) {
					int seen = !strcmp(list[k], "bye");
					for (int j = 0; j < ntried && !seen; j++)
						seen = !strcmp(tried[j], list[k]);
					if (!seen) {
						snprintf(pick, sizeof pick, "%s", list[k]);
						snprintf(tried[ntried++], sizeof tried[0], "%s", list[k]);
					}
				}
				if (!pick[0])
					snprintf(pick, sizeof pick, "%s", n > 0 ? "bye" : "");
			} else if (next != NULL && *next) {
				const char *c = strchr(next, ',');
				size_t len = c ? (size_t) (c - next) : strlen(next);
				snprintf(pick, sizeof pick, "%.*s", (int) len, next);
				next = c ? c + 1 : NULL;
			} else {
				for (int k = 0; k < n; k++)
					if (!strcmp(list[k], "bye"))
						snprintf(pick, sizeof pick, "bye");
				if (!pick[0] && n > 0)
					snprintf(pick, sizeof pick, "%s", list[0]);
			}
			printf("> %s\n", pick);
			r = e_uc_resume(pick);
		}
		printf("(conversation over; the avatar's gold %d, held items %d)\n",
			e_held_count(E_HELD_ON(0), 644, -1, -1), e_held_used());
		return;
	}
	if (path || route_x >= 0)
		n = 100000;
	if (play != NULL)
		n = 100000000;
	for (int f = 0; f < n; f++) {
		if (f > 0 && (f & 1) == 0) {
			/* the items' scripts a tick on, and a function they or the eggs ask for run (its
			 * questions: the first answer), as the Jaguar's walking */
			int uf, uit, uev;
			if (play != NULL && !e_talk_active() && !e_inv_active() && f >= 8 && route_x < 0) {
				char line[700], w[32];
				if (play_wait > 0)
					play_wait--;
				if (trek_on && play_wait == 0) {
					/* a trek's next leg: of the places about that a route reaches (16 ways, 16,
					 * 11 and 6 cells off, at the levels that can be stood on there), the one
					 * nearest the goal, those been at before put off; the goal itself when a
					 * route reaches it */
					static struct EWay way[E_ROUTE_WAYS];
					static const int8_t ring_x[16] = { 0, 6, 11, 15, 16, 15, 11, 6, 0, -6, -11, -15, -16, -15, -11, -6 };
					static const int8_t ring_y[16] = { -16, -15, -11, -6, 0, 6, 11, 15, 16, 15, 11, 6, 0, -6, -11, -15 };
					int far = abs(trek_x - ax) > abs(trek_y - ay) ? abs(trek_x - ax) : abs(trek_y - ay);
					int bx = -1, by = -1, bz = 0, best = 1 << 30;
					int foes = 0;
					for (int i = 0; i < e_world_npc_count() && combat_on; i++)
						foes += i != me && (npcs[i].status >> 3 & 3) >= 2 && !(npcs[i].status & 0x8080) && npcs[i].z / 5 == az / 5
							&& abs(npcs[i].x - ax) <= 12 && abs(npcs[i].y - ay) <= 12;
					if (ax != trek_held_x || ay != trek_held_y)
						trek_held = 0, trek_held_x = ax, trek_held_y = ay;
					if ((foes && ++trek_held < 40) || e_world_avatar_down()) {
						/* (foes about, in combat mode: the fight first, a while (one out of reach
						 * is left); the avatar down: no leg) */
						play_wait = 4;
						if (++trek_waited > 3000) {
							printf("FAIL frame %d: the trek held up at %d,%d,%d (%s): %s\n", f, ax, ay, az, foes ? "foes" : "the avatar down", trek_text);
							play_failed++;
							trek_on = 0;
						}
						goto trek_done;
					}
					if (ax == trek_from_x && ay == trek_from_y && trek_legs > 0)
						trek_seen[(trek_to_x >> 2 & 63) | (trek_to_y >> 2 & 63) << 6] += 3;    /* (a leg not walked: that way put off) */
					trek_seen[(ax >> 2 & 63) | (ay >> 2 & 63) << 6]++;
					if (far <= 2 && az == trek_z) {
						printf("PASS frame %d: trekked to %d,%d,%d in %d legs: %s\n", f, ax, ay, az, trek_legs, trek_text);
						play_passed++;
						trek_on = 0;
					} else if (trek_legs >= trek_most) {
						printf("FAIL frame %d: the trek stopped at %d,%d,%d after %d legs (%d,%d,%d wanted): %s\n", f, ax, ay, az, trek_legs,
							trek_x, trek_y, trek_z, trek_text);
						play_failed++;
						trek_on = 0;
					} else {
						e_mover_self(0);
						if (far <= 18 && e_route_plan(npcs[me].tf, ax, ay, az, (int16_t) trek_x, (int16_t) trek_y, (uint8_t) trek_z, 400, way) > 0)
							bx = trek_x, by = trek_y, bz = trek_z, best = 0;
						for (int ring = 0; ring < 3 && best > 0; ring++)
							for (int w16 = 0; w16 < 16; w16++) {
								int cx = ax + ring_x[w16] * (16 - 5 * ring) / 16, cy = ay + ring_y[w16] * (16 - 5 * ring) / 16;
								for (int cz = 0; cz < 14; cz++) {
									if (!e_can_stand(npcs[me].tf, (int16_t) cx, (int16_t) cy, (uint8_t) cz)
										|| (cz > 0 && e_can_stand(npcs[me].tf, (int16_t) cx, (int16_t) cy, (uint8_t) (cz - 1))))
										continue;
									int dgoal = (abs(trek_x - cx) > abs(trek_y - cy) ? abs(trek_x - cx) : abs(trek_y - cy)) + 4 * abs(trek_z - cz);
									int score = dgoal + 60 * trek_seen[(cx >> 2 & 63) | (cy >> 2 & 63) << 6];
									if (score < best && e_route_plan(npcs[me].tf, ax, ay, az, (int16_t) cx, (int16_t) cy, (uint8_t) cz, 400, way) > 0)
										best = score, bx = cx, by = cy, bz = cz;
								}
							}
						e_mover_self(-1);
						if (bx < 0) {
							printf("FAIL frame %d: the trek has no way on from %d,%d,%d (%d legs; %d,%d,%d wanted): %s\n", f, ax, ay, az, trek_legs,
								trek_x, trek_y, trek_z, trek_text);
							play_failed++;
							trek_on = 0;
						} else {
							printf("frame %d: trek leg %d: %d,%d,%d to %d,%d,%d\n", f, trek_legs, ax, ay, az, bx, by, bz);
							trek_legs++;
							trek_from_x = ax, trek_from_y = ay, trek_to_x = bx, trek_to_y = by;
							route_x = bx, route_y = by, route_z = bz;
							route_n = -1;
							play_walk_left = 60;
							play_wait = 2;
						}
					}
				}
			trek_done:
				if (play_sail_left > 0 && e_uc_vehicle()) {
					/* a play's sailing: the barge steered a step, the avatar where it carried it */
					int16_t px, py;
					uint8_t pz;
					uint16_t ptf;
					e_world_steer(play_sail_way);
					if (e_world_avatar_pose(&px, &py, &pz, &ptf))
						ax = px, ay = py, az = pz;
					play_sail_left--;
					play_wait = 1;
				}
				if (play_wait == 0 && play_fly_x >= 0) {
					/* a play's flight: the avatar set down 12 cells nearer each tick (no jump: the
					 * world is not given up and read again, as a long way on foot or by ship) */
					int dx = play_fly_x - ax, dy = play_fly_y - ay;
					ax = (int16_t) (ax + (dx > 12 ? 12 : dx < -12 ? -12 : dx));
					ay = (int16_t) (ay + (dy > 12 ? 12 : dy < -12 ? -12 : dy));
					az = 0;
					e_world_avatar_place(ax, ay, az, dir);
					if (ax == play_fly_x && ay == play_fly_y) {
						struct EEgg *t;
						printf("frame %d: flown to %d,%d: %d eggs in the table, %u lost\n", f, ax, ay, e_eggs(&t), e_stats.eggs_lost);
						play_fly_x = -1;
					}
					play_wait = 1;
				}
				while (play_wait == 0 && !play_over && !trek_on && route_x < 0) {
					int a = 0, b = 0, c = 0, at = 0;
					if (play_again[0]) {
						/* (a step put off: "talk" once the place gone to is read in) */
						snprintf(line, sizeof line, "%s", play_again);
						play_again[0] = 0;
					} else if (fgets(line, sizeof line, play) == NULL) {
						play_over = 1;
						break;
					}
					line[strcspn(line, "\r\n")] = 0;
					if (sscanf(line, "%31s %n", w, &at) < 1 || w[0] == '#')
						continue;
					const char *rest = line + at;
					if (strcmp(w, "heard") && strcmp(w, "wait") && strcmp(w, "expect") && strcmp(w, "count")
						&& strcmp(w, "atmost") && strcmp(w, "there") && strcmp(w, "say") && strcmp(w, "hatched")
						&& strcmp(w, "level") && strcmp(w, "at"))
						nheard = 0, heard[0] = 0;
					if (!strcmp(w, "end"))
						play_over = 1;
					else if (!strcmp(w, "named")) {
						/* named text: the avatar's name made that (as the front's new character's) */
						int k = avatar_index();
						if (k >= 0) {
							memset(npc[k].name, 0, sizeof npc[k].name);
							strncpy(npc[k].name, rest, sizeof npc[k].name - 1);
						}
						printf("frame %d: the avatar named %s\n", f, rest);
					} else if (!strcmp(w, "heard")) {
						/* heard text: said or read since the last step but waits and checks */
						int ok = strstr(heard, rest) != NULL;
						printf("%s frame %d: heard: %s\n", ok ? "PASS" : "FAIL", f, rest);
						ok ? play_passed++ : play_failed++;
					} else if (!strcmp(w, "say"))
						printf("== %s\n", rest);
					else if (!strcmp(w, "wait"))
						play_wait = atoi(rest);
					else if (!strcmp(w, "goto") && sscanf(rest, "%d %d %d", &a, &b, &c) >= 2) {
						/* (the nearest cell to it that can be stood on) */
						for (int r = 0, found = 0; r < 8 && !found; r++)
							for (int oy = -r; oy <= r && !found; oy++)
								for (int ox = -r; ox <= r && !found; ox++)
									if ((abs(ox) == r || abs(oy) == r) && e_can_stand(npcs[me].tf, (int16_t) (a + ox), (int16_t) (b + oy), (uint8_t) c)) {
										a += ox, b += oy;
										found = 1;
									}
						ax = (int16_t) a, ay = (int16_t) b, az = (uint8_t) c;
						e_uc_place_party(a, b, c);
						e_world_avatar_place(ax, ay, az, dir);
						printf("frame %d: goto %d,%d,%d\n", f, a, b, c);
						/* (goto x y z ticks: the wait after it, 4 unless given; 0: the next step
						 * at once) */
						play_wait = sscanf(rest, "%*d %*d %*d %d", &at) == 1 ? at : 4;
					} else if (!strcmp(w, "walk") && sscanf(rest, "%d %d %d", &a, &b, &c) >= 2) {
						/* walk x y z: there on a route, as a player walks (eggs on the way hatch) */
						route_x = a, route_y = b, route_z = c;
						route_n = -1;
						play_walk_left = 1500;
						play_wait = 2;
					} else if (!strcmp(w, "number") && sscanf(rest, "%d %n", &a, &at) >= 1 && nnumber_rules < 24) {
						/* number value text: the number given when one is asked for after text */
						number_value[nnumber_rules] = a;
						snprintf(number_text[nnumber_rules++], sizeof number_text[0], "%s", rest + at);
					} else if (!strcmp(w, "answers")) {
						snprintf(play_answers, sizeof play_answers, "%s", rest);
						play_next = play_answers;
					} else if (!strcmp(w, "talk") && sscanf(rest, "%d %n", &a, &at) >= 1) {
						int who = -1;
						snprintf(play_answers, sizeof play_answers, "%s", rest + at);
						play_next = play_answers;
						for (int i = 0; i < e_world_npc_count(); i++)
							if (npcs[i].number == a)
								who = i;
						if (who < 0 || (npcs[who].status & 0x8000)) {
							printf("FAIL frame %d: talk %d: %s\n", f, a, who < 0 ? "no such NPC" : "dead");
							play_failed++;
							continue;
						}
						if (play_went != a && (abs(npcs[who].x - ax) > 8 || abs(npcs[who].y - ay) > 8 || npcs[who].z != az)) {
							play_went = a;      /* (gone to once: talked to from there, wherever that is) */
							/* gone to: the nearest cell about it the avatar can stand on */
							int found = 0;
							for (int r = 1; r < 10 && !found; r++)
								for (int oy = -r; oy <= r && !found; oy++)
									for (int ox = -r; ox <= r && !found; ox++)
										for (int lz = npcs[who].z; lz >= 0 && !found; lz--)     /* (its level, else below: one on a bed or a dais) */
											if (e_can_stand(npcs[me].tf, (int16_t) (npcs[who].x + ox), (int16_t) (npcs[who].y + oy), (uint8_t) lz)) {
												ax = (int16_t) (npcs[who].x + ox), ay = (int16_t) (npcs[who].y + oy), az = (uint8_t) lz;
												found = 1;
											}
							if (!found) {
								printf("FAIL frame %d: talk %d: nowhere to stand by %d,%d,%d\n", f, a, npcs[who].x, npcs[who].y, npcs[who].z);
								play_failed++;
							}
							e_uc_place_party(ax, ay, az);
							e_world_avatar_place(ax, ay, az, dir);
							/* (the talk a few ticks on: what is about read in, as a player
							 * come there would find it) */
							snprintf(play_again, sizeof play_again, "%s", line);
							play_wait = 2;
							continue;
						}
						play_went = -1;
						printf("frame %d: talk %d (at %d,%d,%d; activity %d): %d\n", f, a, npcs[who].x, npcs[who].y,
							npcs[who].z, npcs[who].activity, e_talk_start(a));
						play_wait = 2;
					} else if (!strcmp(w, "use") && sscanf(rest, "%d %n", &a, &at) >= 1) {
						struct EThing got[16];
						int n = e_things((uint16_t) a, (int16_t) (ax - 12), (int16_t) (ay - 12), (int16_t) (ax + 12), (int16_t) (ay + 12), got, 16), best = -1;
						snprintf(play_answers, sizeof play_answers, "%s", rest + at);
						play_next = play_answers;
						for (int k = 0; k < n; k++)
							if (best < 0 || abs(got[k].x - ax) + abs(got[k].y - ay) < abs(got[best].x - ax) + abs(got[best].y - ay))
								best = k;
						if (best < 0) {
							printf("FAIL frame %d: use %d: none within 12 cells of %d,%d\n", f, a, ax, ay);
							play_failed++;
						} else {
							printf("frame %d: use %d at %d,%d\n", f, a, got[best].x, got[best].y);
							e_uc_request_function(a, e_thing_ref(&got[best]), 1);
						}
						play_wait = 2;
					} else if (!strcmp(w, "tap") && sscanf(rest, "%d %d %n", &a, &b, &at) >= 2) {
						/* tap way type text: what the pad's A finds ahead of the avatar facing way (0
						 * north, 1 east, 2 south, 3 west) is of that type, and it is used */
						static const int8_t face_x[4] = { 0, 1, 0, -1 }, face_y[4] = { -1, 0, 1, 0 };
						struct EThing t;
						int got = e_thing_ahead((int16_t) ax, (int16_t) ay, (uint8_t) az, face_x[a & 3], face_y[a & 3], e_inv_actionable, &t);
						int ok = got && (t.tf & 0x3ff) == b;
						printf("%s frame %d: A facing %d finds %s%d at %d,%d,%d (type %d wanted): %s\n", ok ? "PASS" : "FAIL", f, a & 3,
							got ? "type " : "nothing ", got ? t.tf & 0x3ff : 0, got ? t.x : 0, got ? t.y : 0, got ? t.z : 0, b, rest + at);
						ok ? play_passed++ : play_failed++;
						if (ok)
							e_uc_request_function(b, e_thing_ref(&t), 1);
						play_wait = 2;
					} else if (!strcmp(w, "toggle")) {
						/* (the nearest door within 12 cells that can be turned, opened or shut as the
						 * engine does it, with no usecode run; "toggle again": the same one) */
						static const uint16_t doors[8] = { 270, 376, 225, 392, 432, 433, 246, 250 };
						static int last = -1;
						if (strncmp(rest, "again", 5) != 0) {
							struct EThing got[16], pick = { 0, 0, 0, 0 };
							int best = -1;
							for (int t = 0; t < 8; t++) {
								int n = e_things(doors[t], (int16_t) (ax - 12), (int16_t) (ay - 12), (int16_t) (ax + 12),
									(int16_t) (ay + 12), got, 16);
								for (int k = 0; k < n; k++) {
									int far = abs(got[k].x - ax) + abs(got[k].y - ay) + 4 * abs(got[k].z - az);
									if ((got[k].tf >> 10 & 3) <= 1 && (best < 0 || far < best)) {
										best = far;
										pick = got[k];
									}
								}
							}
							last = best < 0 ? -1 : e_thing_ref(&pick) - 1;
						}
						if (last < 0)
							printf("frame %d: toggle: no door within 12 cells of %d,%d\n", f, ax, ay);
						else {
							int16_t tx, ty;
							e_door_place(last, &tx, &ty);
							printf("frame %d: toggle door %d at %d,%d: %d\n", f, last, tx, ty, e_door_toggle(last));
						}
						play_wait = 1;
					} else if (!strcmp(w, "uc") && sscanf(rest, "%i %d %d", &a, &b, &c) == 3) {
						e_uc_request_function(a, b, c);
						play_wait = 2;
					} else if (!strcmp(w, "flag") && sscanf(rest, "%d %d", &a, &b) == 2)
						e_uc_set_flag(a, b);
					else if (!strcmp(w, "expect") && sscanf(rest, "%d %d %n", &a, &b, &at) >= 2) {
						int ok = !!e_uc_flag(a) == !!b;
						printf("%s frame %d: flag %d is %d: %s\n", ok ? "PASS" : "FAIL", f, a, e_uc_flag(a), rest + at);
						ok ? play_passed++ : play_failed++;
					} else if (!strcmp(w, "give") && sscanf(rest, "%d %d %d", &a, &b, &c) >= 2) {
						for (int k = 0; k < (c > 0 ? c : 1); k++) {
							int g = e_held_add((uint16_t) a, (uint8_t) b, E_HELD_LOOSE);
							printf("frame %d: given type %d quality %d: %d\n", f, a, b, g >= 0 ? e_held_place(g, play_pack(), 99) : -1);
						}
					} else if (!strcmp(w, "count") && sscanf(rest, "%d %d %n", &a, &b, &at) >= 2) {
						int have = 0;
						for (int j = 0; e_uc_party_number(j) >= 0; j++)
							have += e_held_count(E_HELD_ON(e_uc_party_number(j)), a, -1, -1);
						printf("%s frame %d: the party has %d of type %d (%d wanted): %s\n", have >= b ? "PASS" : "FAIL", f, have, a, b, rest + at);
						have >= b ? play_passed++ : play_failed++;
					} else if (!strcmp(w, "take") && sscanf(rest, "%d %d", &a, &b) >= 1) {
						/* take type [from]: the nearest of the type taken up; or all of it out of
						 * the nearest container of type "from" (0: whatever it holds) */
						struct EThing got[16];
						int from = b, n = e_things((uint16_t) (from ? from : a), (int16_t) (ax - 12), (int16_t) (ay - 12), (int16_t) (ax + 12), (int16_t) (ay + 12), got, 16), best = -1, took = 0;
						for (int k = 0; k < n; k++)
							if (best < 0 || abs(got[k].x - ax) + abs(got[k].y - ay) < abs(got[best].x - ax) + abs(got[best].y - ay))
								best = k;
						if (best >= 0 && from) {
							int d = e_container_fill(&got[best]);
							for (int i = -1; d >= 0 && (i = e_held_find(E_HELD_WORLD(d), a ? a : -1, -1, -1, i)) >= 0; ) {
								printf("frame %d: out of the %d at %d,%d: type %d quality %d: %d\n", f, from, got[best].x, got[best].y,
									e_held_tf(i) & 0x3ff, e_held_quality(i), e_held_place(i, play_pack(), 99));
								took++;
								i = -1;
								if (took > 40)
									break;
							}
						} else if (best >= 0) {
							int g = e_held_add(got[best].tf, (uint8_t) e_thing_quality(&got[best]), E_HELD_LOOSE);
							int placed = g >= 0 ? e_held_place(g, play_pack(), 99) : -1;
							if (placed != 0 && g >= 0)
								placed = e_held_place(g, E_HELD_ON(0), 99);     /* (not in the pack: in hand) */
							took = placed == 0 && e_thing_remove(&got[best]);
							if (!took && g >= 0)
								e_held_remove(g);
							printf("frame %d: taken up type %d at %d,%d quality %d: %d (placing it: %d)\n", f, a, got[best].x, got[best].y,
								g >= 0 ? e_held_quality(g) : -1, took, placed);
						}
						if (!took) {
							printf("FAIL frame %d: take %s: nothing taken (%d found near %d,%d)\n", f, rest, n, ax, ay);
							play_failed++;
						}
					} else if (!strcmp(w, "find") && sscanf(rest, "%d %d", &a, &b) >= 1) {
						/* find type [reach]: where its like are, within reach cells (40) */
						struct EThing got[32];
						int reach = b > 0 ? b : 40, n = e_things_far((uint16_t) a, (int16_t) (ax - reach), (int16_t) (ay - reach), (int16_t) (ax + reach), (int16_t) (ay + reach), got, 32);
						printf("frame %d: find %d: %d\n", f, a, n);
						play_found = n;
						for (int k = 0; k < n; k++)
							printf("  type %d frame %d at %d,%d,%d quality %d ref %d\n", a, got[k].tf >> 10 & 31, got[k].x, got[k].y, got[k].z, e_thing_quality(&got[k]), e_thing_ref(&got[k]));
					} else if (!strcmp(w, "fewer") && sscanf(rest, "%d %d %n", &a, &b, &at) >= 2) {
						/* fewer type reach text: fewer of the type within reach cells than the last
						 * "find" counted */
						struct EThing got[32];
						int n = e_things_far((uint16_t) a, (int16_t) (ax - b), (int16_t) (ay - b), (int16_t) (ax + b), (int16_t) (ay + b), got, 32);
						printf("%s frame %d: %d of type %d within %d (%d before): %s\n", n < play_found ? "PASS" : "FAIL", f, n, a, b, play_found, rest + at);
						n < play_found ? play_passed++ : play_failed++;
					} else if (!strcmp(w, "target")) {
						/* target type | target npc n: what the next thing used is pointed at */
						play_target_npc = sscanf(rest, "npc %d", &a) == 1 ? a : -1;
						play_target_type = play_target_npc < 0 ? atoi(rest) : -1;
						if (sscanf(rest, "at %d %d", &a, &b) == 2) {
							/* (target at dx dy: the ground that many cells from the avatar) */
							play_target_type = -1;
							aim_dx = a * 8, aim_dy = b * 8;
						} else
							aim_dx = aim_dy = 0;
					} else if (!strcmp(w, "useheld") && sscanf(rest, "%d %d", &a, &b) >= 1) {
						/* useheld type [quality [frame]]: the party's item of the type used (-1: any) */
						int i = -1;
						for (int j = 0; i < 0 && e_uc_party_number(j) >= 0; j++)
							i = e_held_find(E_HELD_ON(e_uc_party_number(j)), a, sscanf(rest, "%*d %d", &b) == 1 ? b : -1,
								sscanf(rest, "%*d %*d %d", &c) == 1 ? c : -1, -1);
						if (i < 0) {
							printf("FAIL frame %d: useheld %s: the party has none\n", f, rest);
							play_failed++;
						} else
							printf("frame %d: useheld %d (frame %d quality %d): %d\n", f, a, e_held_tf(i) >> 10 & 31, e_held_quality(i), e_talk_use_held(i));
						play_wait = 2;
					} else if (!strcmp(w, "eggs")) {
						/* eggs [reach]: the eggs about (kind 7 usecode: data2 its function) */
						struct EEgg *t;
						int ne = e_eggs(&t), reach = atoi(rest) > 0 ? atoi(rest) : 20;
						for (int k = 0; k < ne; k++)
							if (abs(t[k].x - ax) <= reach && abs(t[k].y - ay) <= reach)
								printf("  egg %d,%d,%d kind %d criteria %d bits %04x chance %d data1 %04x data2 %04x state %d\n", t[k].x, t[k].y, t[k].z,
									t[k].bits & 15, t[k].bits >> 4 & 7, t[k].bits, t[k].chance, t[k].data1, t[k].data2, t[k].state);
					} else if (!strcmp(w, "hatched") && sscanf(rest, "%d %d %d %n", &a, &b, &c, &at) >= 3) {
						/* hatched x y 0|1 text: the egg at x, y is still set (0), or has hatched (1) */
						struct EEgg *t;
						int ne = e_eggs(&t), state = -1;
						for (int k = 0; k < ne; k++)
							if (t[k].x == a && t[k].y == b)
								state = t[k].state;
						int ok = state >= 0 && (c ? state != 2 : state == 2);
						printf("%s frame %d: the egg at %d,%d is in state %d (%s wanted): %s\n", ok ? "PASS" : "FAIL", f, a, b,
							state, c ? "hatched" : "set", rest + at);
						ok ? play_passed++ : play_failed++;
					} else if (!strcmp(w, "there") && sscanf(rest, "%d %d %n", &a, &b, &at) >= 2) {
						/* there type n text: n (0: none) of the type within 12 cells */
						struct EThing got[16];
						int n = e_things((uint16_t) a, (int16_t) (ax - 12), (int16_t) (ay - 12), (int16_t) (ax + 12), (int16_t) (ay + 12), got, 16);
						int ok = b ? n >= b : n == 0;
						printf("%s frame %d: %d of type %d about (%d wanted): %s\n", ok ? "PASS" : "FAIL", f, n, a, b, rest + at);
						ok ? play_passed++ : play_failed++;
					} else if (!strcmp(w, "levels")) {
						/* levels: the cells about (7 each way) the avatar could stand on above the
						 * ground: a row a line, each cell's lowest such level (. none) */
						for (int oy = -7; oy <= 7; oy++) {
							printf("  %5d ", ay + oy);
							for (int ox = -7; ox <= 7; ox++) {
								int z;
								for (z = 1; z < 14; z++)
									if (e_can_stand(npcs[me].tf, (int16_t) (ax + ox), (int16_t) (ay + oy), (uint8_t) z)
										&& !e_can_stand(npcs[me].tf, (int16_t) (ax + ox), (int16_t) (ay + oy), (uint8_t) (z - 1)))
										break;
								printf("%c", z < 14 ? "0123456789abcdef"[z] : '.');
							}
							printf("\n");
						}
					} else if (!strcmp(w, "at") && sscanf(rest, "%d %d %d %n", &a, &b, &c, &at) >= 3) {
						/* at x y reach text: the avatar within reach cells of x, y */
						int ok = abs(ax - a) <= c && abs(ay - b) <= c;
						printf("%s frame %d: the avatar at %d,%d,%d (%d,%d wanted): %s\n", ok ? "PASS" : "FAIL", f, ax, ay, az, a, b, rest + at);
						ok ? play_passed++ : play_failed++;
					} else if (!strcmp(w, "level") && sscanf(rest, "%d %n", &a, &at) >= 1) {
						/* level n text: the avatar at level n */
						int ok = az == a;
						printf("%s frame %d: the avatar at level %d (%d wanted): %s\n", ok ? "PASS" : "FAIL", f, az, a, rest + at);
						ok ? play_passed++ : play_failed++;
					} else if (!strcmp(w, "put")) {
						/* put type frame x y z [quality]: an item put in the world there (as one
						 * dragged there from the pack would be) */
						int pz = 0, pq = 0, px2 = 0, py2 = 0;
						if (sscanf(rest, "%d %d %d %d %d %d", &a, &b, &px2, &py2, &pz, &pq) >= 5)
							printf("frame %d: put type %d frame %d at %d,%d,%d: %d\n", f, a, b, px2, py2, pz,
								e_thing_put((uint16_t) (a | b << 10), (int16_t) px2, (int16_t) py2, (uint8_t) pz, (uint8_t) pq, NULL));
					} else if (!strcmp(w, "slay")) {
						/* slay type: the nearest living NPC or monster of the type killed, as
						 * combat kills one (a fight not played) */
						int best = -1;
						for (int i = 0; i < e_world_npc_count(); i++)
							if (i != me && (npcs[i].tf & 0x3ff) == atoi(rest) && !(npcs[i].status & 0x8000)
								&& (best < 0 || abs(npcs[i].x - ax) + abs(npcs[i].y - ay) < abs(npcs[best].x - ax) + abs(npcs[best].y - ay)))
								best = i;
						if (best < 0 || abs(npcs[best].x - ax) > 40 || abs(npcs[best].y - ay) > 40) {
							printf("FAIL frame %d: slay %s: none within 40 cells\n", f, rest);
							play_failed++;
						} else {
							int on = 0;
							for (int h = e_held_find(E_HELD_ON(npcs[best].number), -1, -1, -1, -1); h >= 0;
								h = e_held_find(E_HELD_ON(npcs[best].number), -1, -1, -1, h))
								on++;
							printf("frame %d: slain: NPC %d type %d at %d,%d (it carries %d)\n", f, npcs[best].number, npcs[best].tf & 0x3ff, npcs[best].x, npcs[best].y, on);
							play_slain_held = on;
							kind_kill(best);
						}
						play_wait = 4;
					} else if (!strcmp(w, "raise")) {
						/* raise: the party's dead raised, each as a healer's script raises it (the
						 * Resurrect call): a PASS when what the last slain carried was all in its
						 * body and is all on it again */
						static struct EThing dead[12];
						int n = kind_dead_party(dead, 12);
						if (n == 0) {
							printf("FAIL frame %d: raise: none of the party dead\n", f);
							play_failed++;
						}
						for (int k = 0; k < n; k++) {
							int d = e_container_fill(&dead[k]), in_body = 0, on = 0;
							for (int h = d >= 0 ? e_held_find(E_HELD_WORLD(d), -1, -1, -1, -1) : -1; h >= 0;
								h = e_held_find(E_HELD_WORLD(d), -1, -1, -1, h))
								in_body++;
							int r = kind_resurrect(&dead[k]), i = r < 0 ? -1 : r & 0xfff;
							e_npcs(npcs, 400);
							for (int h = i >= 0 ? e_held_find(E_HELD_ON(npcs[i].number), -1, -1, -1, -1) : -1; h >= 0;
								h = e_held_find(E_HELD_ON(npcs[i].number), -1, -1, -1, h))
								on++;
							/* (all it carried when it died was in its body, and is on it again) */
							int ok = i >= 0 && on == in_body && in_body == play_slain_held;
							printf("%s frame %d: raised: NPC %d (%d): it carried %d when slain, its body held %d, it carries %d\n",
								ok ? "PASS" : "FAIL", f, i >= 0 ? npcs[i].number : -1, r, play_slain_held, in_body, on);
							ok ? play_passed++ : play_failed++;
						}
						play_wait = 4;
					} else if (!strcmp(w, "seed")) {
						/* seed n: the game's chances from here as that seed has them (before a
						 * step with a roll in it: the Orb's gate throws the party back 1 time in
						 * 3 while the Sphere stands) */
						e_world_seed((uint32_t) strtoul(rest, NULL, 0));
					} else if (!strcmp(w, "usenpc") && sscanf(rest, "%d %n", &a, &at) >= 1) {
						/* usenpc type [answers]: the nearest NPC of the type double-clicked (one
						 * with no number of its own: its type's function, as a guard's or the
						 * Ferryman's) */
						int best = -1;
						snprintf(play_answers, sizeof play_answers, "%s", rest + at);
						play_next = play_answers;
						for (int i = 0; i < e_world_npc_count(); i++)
							if (i != me && (npcs[i].tf & 0x3ff) == a && !(npcs[i].status & 0x8000)
								&& (best < 0 || abs(npcs[i].x - ax) + abs(npcs[i].y - ay) < abs(npcs[best].x - ax) + abs(npcs[best].y - ay)))
								best = i;
						if (best < 0 || abs(npcs[best].x - ax) > 20 || abs(npcs[best].y - ay) > 20) {
							printf("FAIL frame %d: usenpc %d: none within 20 cells\n", f, a);
							play_failed++;
						} else {
							printf("frame %d: usenpc %d: NPC %d at %d,%d\n", f, a, npcs[best].number, npcs[best].x, npcs[best].y);
							e_uc_request_function(a, -npcs[best].number, 1);
						}
						play_wait = 2;
					} else if (!strcmp(w, "sail") && sscanf(rest, "%d %d", &a, &b) == 2) {
						/* sail way n: the ship the party is aboard steered that way (0 north, 2
						 * east, 4 south, 6 west) for n ticks */
						if (!e_uc_vehicle()) {
							printf("FAIL frame %d: sail: not under way (no vehicle)\n", f);
							play_failed++;
						} else {
							play_sail_way = a;
							play_sail_left = b;
							play_wait = 1;
						}
					} else if (!strcmp(w, "weather")) {
						/* weather: what it is now (0 fair, 1 snow, 2 a storm, 3 the sparkles, ..) */
						printf("frame %d: the weather is %d, %02d:%02d\n", f, e_weather_type(), e_world_minutes() / 60 % 24, e_world_minutes() % 60);
					} else if (!strcmp(w, "seasoned") && sscanf(rest, "%d", &a) == 1) {
						/* seasoned n: the party's strength, dexterity and combat made n, and all
						 * healed (a party as it would be late in the game, its training not
						 * played) */
						for (int j = 0; e_uc_party_number(j) >= 0; j++)
							for (int i = 0; i < e_world_npc_count(); i++)
								if (npcs[i].number == e_uc_party_number(j)) {
									npcs[i].strength = npcs[i].dexterity = npcs[i].combat = (uint8_t) a;
									npcs[i].hit_points = (uint8_t) a;
									break;
								}
					} else if (!strcmp(w, "trek") && sscanf(rest, "%d %d %d %d %n", &a, &b, &c, &trek_most, &at) >= 4) {
						/* trek x y z legs text: walked to, far off, a leg at a time as one finding
						 * the way would (the places a route reaches about, the nearest the goal,
						 * those been at put off); in at most that many legs */
						trek_x = a, trek_y = b, trek_z = c;
						trek_legs = trek_waited = 0;
						trek_on = 1;
						memset(trek_seen, 0, sizeof trek_seen);
						snprintf(trek_text, sizeof trek_text, "%s", rest + at);
						play_wait = 1;
					} else if (!strcmp(w, "menu")) {
						/* menu keys: the Pause menu opened and the keys pressed (u d: up, down; a:
						 * A; b: B), a picture after each (name.menuNN) */
						static int pic;
						e_menu_open();
						for (const char *k = rest; ; k++) {
							char name[300];
							e_draw(&frame);
							e_menu_draw(&frame);
							eb_finish();
							snprintf(name, sizeof name, "%s.menu%02d.ppm", out, pic++);
							save(name);
							if (!*k || !e_menu_active())
								break;
							int loaded = e_menu_key(*k == 'u' ? E_KEY_UP : *k == 'd' ? E_KEY_DOWN : *k == 'a' ? E_KEY_NEXT : E_KEY_BACK, (uint32_t) f * 4);
							printf("frame %d: menu key %c: %s%s\n", f, *k, e_menu_active() ? "open" : "shut", loaded ? " (a game loaded)" : "");
							if (loaded)
								e_world_avatar_where(&ax, &ay, &az);
						}
						play_wait = 2;
					} else if (!strcmp(w, "combat")) {
						/* combat 1|0: the party's combat mode (the avatar fights when it stands) */
						combat_on = atoi(rest) != 0;
						e_combat_mode(combat_on);
					} else if (!strcmp(w, "spawn") && sscanf(rest, "%d %d", &a, &b) == 2) {
						/* spawn type n: n monsters made 6 cells south of the avatar (a fight's foes
						 * where the game has none at hand) */
						for (int k = 0; k < b; k++)
							printf("frame %d: spawned type %d: %d\n", f, a, e_world_spawn(a, (int16_t) (ax - b + 2 * k), (int16_t) (ay + 6), az));
						play_wait = 2;
					} else if (!strcmp(w, "monsters") && sscanf(rest, "%d %d %n", &b, &a, &at) >= 2) {
						/* monsters type n text: n of the type alive within 40 cells */
						int n = 0;
						for (int i = 0; i < e_world_npc_count(); i++)
							n += (npcs[i].tf & 0x3ff) == b && !(npcs[i].status & 0x8000) && abs(npcs[i].x - ax) < 40 && abs(npcs[i].y - ay) < 40;
						printf("%s frame %d: %d of type %d alive (%d wanted): %s\n", n == a ? "PASS" : "FAIL", f, n, b, a, rest + at);
						n == a ? play_passed++ : play_failed++;
					} else if (!strcmp(w, "party") && sscanf(rest, "%d %n", &a, &at) >= 1) {
						/* party n text: n or more of the party (the avatar too) alive and up */
						int n = 0;
						for (int j = 0; e_uc_party_number(j) >= 0; j++)
							for (int i = 0; i < e_world_npc_count(); i++)
								if (npcs[i].number == e_uc_party_number(j) && !(npcs[i].status & 0x8080)) {
									n++;
									break;
								}
						printf("%s frame %d: %d of the party up (%d or more wanted): %s\n", n >= a ? "PASS" : "FAIL", f, n, a, rest + at);
						n >= a ? play_passed++ : play_failed++;
					} else if (!strcmp(w, "book")) {
						/* book: a spellbook of every spell and 10 of each reagent given the avatar
						 * (the spells not bought) */
						int bk = e_held_add(761, 0, E_HELD_LOOSE), q = e_book_read(NULL, 0);
						for (int sp = 0; sp < 72; sp++)
							e_book_add(q, sp);
						e_held_set_byte(bk, q);
						printf("frame %d: spellbook given: %d\n", f, e_held_place(bk, E_HELD_ON(0), 99));
						for (int r = 0; r < 8; r++) {
							int k = e_held_add((uint16_t) (842 | r << 10), 0, E_HELD_LOOSE);
							e_held_set_quantity(k, 10);
							e_held_place(k, play_pack(), 99);
						}
					} else if (!strcmp(w, "cast") && sscanf(rest, "%d %n", &a, &at) >= 1) {
						/* cast spell [answers]: cast from the avatar's spellbook, as its gump casts
						 * it (the level, the mana and the reagents needed and spent) */
						snprintf(play_answers, sizeof play_answers, "%s", rest + at);
						play_next = play_answers;
						int can = e_spell_can(a), mana = npcs[me].mana;
						int r = can ? e_spell_cast(a) : 0;
						printf("%s frame %d: cast spell %d: can %d, cast %d, mana %d to %d\n", can && r ? "PASS" : "FAIL", f, a, can, r, mana, npcs[me].mana);
						can && r ? play_passed++ : play_failed++;
						play_wait = 2;
					} else if (!strcmp(w, "near")) {
						/* near: what is about (the NPCs within 20 cells) */
						for (int i = 0; i < e_world_npc_count(); i++)
							if (i != me && abs(npcs[i].x - ax) < (atoi(rest) > 0 ? atoi(rest) : 20) && abs(npcs[i].y - ay) < (atoi(rest) > 0 ? atoi(rest) : 20) && !(npcs[i].status & 0x8000))
								printf("  npc %d type %d at %d,%d,%d activity %d\n", npcs[i].number, npcs[i].tf & 0x3ff, npcs[i].x, npcs[i].y, npcs[i].z, npcs[i].activity);
					} else if (!strcmp(w, "atmost") && sscanf(rest, "%d %d %n", &a, &b, &at) >= 2) {
						/* atmost type most text: the party has no more than that of the type (gold
						 * spent) */
						int have = 0;
						for (int j = 0; e_uc_party_number(j) >= 0; j++)
							have += e_held_count(E_HELD_ON(e_uc_party_number(j)), a, -1, -1);
						printf("%s frame %d: the party has %d of type %d (%d at most): %s\n", have <= b ? "PASS" : "FAIL", f, have, a, b, rest + at);
						have <= b ? play_passed++ : play_failed++;
					} else if (!strcmp(w, "join"))
						printf("frame %d: NPC %d joins: %d\n", f, atoi(rest), e_uc_join(atoi(rest)));
					else if (!strcmp(w, "hour")) {
						int now = e_world_minutes() % 1440, to = atoi(rest) * 60;
						e_world_advance(to > now ? to - now : to + 1440 - now);
						play_wait = 30;
					} else if (!strcmp(w, "save")) {
						e_world_avatar_place(ax, ay, az, dir);
						printf("frame %d: save %d: %d\n", f, atoi(rest), e_save_game(atoi(rest)));
					} else if (!strcmp(w, "load")) {
						int ok = e_load_game(atoi(rest), (uint32_t) f * 4);
						e_world_avatar_where(&ax, &ay, &az);
						printf("frame %d: load %d: %d at %d,%d,%d\n", f, atoi(rest), ok, ax, ay, az);
						play_wait = 4;
					} else if (!strcmp(w, "fly") && sscanf(rest, "%d %d", &a, &b) == 2) {
						play_fly_x = a, play_fly_y = b;
						play_wait = 1;
					} else if (!strcmp(w, "many")) {
						/* many text: an area's animated statics, too many to note each, were drawn as
						 * one part since the last "many" (anim_many) */
						static uint32_t many_before;
						int ok = e_stats.anim_many > many_before;
						printf("%s frame %d: %u times an area's animated statics drawn as one part: %s\n", ok ? "PASS" : "FAIL", f,
							e_stats.anim_many - many_before, rest);
						many_before = e_stats.anim_many;
						ok ? play_passed++ : play_failed++;
					} else if (!strcmp(w, "eggs?") ) {
						/* eggs? [n] text: the eggs of the region the avatar is in are in the table (some, or
						 * the n it has), and no step of the eggs went without a region's for want of room */
						struct EEgg *t;
						int n = e_eggs(&t), here = 0;
						for (int k = 0; k < n; k++)
							here += t[k].x >> 8 == ax >> 8 && t[k].y >> 8 == ay >> 8;
						/* ("eggs? n text": n of them, the region's count) */
						int want = 0, skip = 0;
						if (sscanf(rest, "%d %n", &want, &skip) < 1)
							want = 0, skip = 0;
						int ok = (want ? here == want : here > 0) && e_stats.eggs_lost == 0;
						printf("%s frame %d: %d eggs of this region in the table of %d, %u lost: %s\n", ok ? "PASS" : "FAIL", f, here, n,
							e_stats.eggs_lost, rest + skip);
						ok ? play_passed++ : play_failed++;
					} else if (!strcmp(w, "drawn")) {
						/* (the view settled: none of its areas waiting to be drawn again) */
						int owed = e_view_owed();
						if (owed == 0)
							printf("PASS frame %d: the view's areas all drawn: %s\n", f, rest);
						else {
							printf("FAIL frame %d: %d of the view's areas not drawn again: %s\n", f, owed, rest);
							play_failed++;
						}
					} else if (!strcmp(w, "shot")) {
						snprintf(play_shot, sizeof play_shot, "%s", rest);
						play_wait = 2;
					} else {
						printf("FAIL play: not a step: %s\n", line);
						play_failed++;
					}
					fflush(stdout);
				}
				if (play_over && play_wait == 0) {
					printf("play over at frame %d (%02d:%02d): %d passed, %d failed; avatar %d,%d,%d\n", f,
						e_world_minutes() / 60 % 24, e_world_minutes() % 60, play_passed, play_failed, ax, ay, az);
					printf("areas drawn %u, %u of them from plans; plans %u made in %u steps, %u begun again\n",
						e_stats.rebuilds, e_stats.planned, e_stats.plans, e_stats.plan_steps, e_stats.plan_again);
					printf("of them %u for animated statics lost, %u the view reached undrawn; %u frames changed in place, "
						"%u doors changed in place (%u turned)\n", e_stats.anim_lost, e_stats.missing, e_stats.frame_changes,
						e_stats.doors_in_place, e_stats.doors_turned);
					printf("doors' parts noted %u in areas built at once, %u in plans (%u of them drawn); not noted: %u areas "
						"with too many leaves, %u out of the occluders' box, %u a build cut short, %u too many out of order, "
						"%u no room, %u changed; %u pictures compared, %u steps walked, %u boxes grown\n",
						e_stats.doors_noted, e_stats.doors_planned, e_stats.doors_from_plans, e_stats.doors_refused[0],
						e_stats.doors_refused[1], e_stats.doors_refused[2], e_stats.doors_refused[3],
						e_stats.doors_refused[4], e_stats.doors_refused[5], e_stats.door_tests, e_stats.door_steps,
						e_stats.door_grown);
					printf("doors' parts drawn again as noted %u; areas drawn again whole for a door: %u not the door's own "
						"turn, %u no part noted, %u a chunk changed since, %u the ceiling, %u another door of the area "
						"turned, %u its leaves not alike; %u animated statics' lists given up\n", e_stats.door_parts,
						e_stats.door_falls[0], e_stats.door_falls[1], e_stats.door_falls[2], e_stats.door_falls[3],
						e_stats.door_falls[4], e_stats.door_falls[5], e_stats.door_lists);
					if (e_stats.anim_many)
						printf("%u times an area's animated statics, too many to note each, drawn as one part\n", e_stats.anim_many);
					printf("sounds: %u read into the cache (%u bytes); %u of the surroundings left out, %u cut off, for want of room in it\n",
						e_stats.sound_reads, e_stats.sound_read, e_stats.sound_left_out, e_stats.sound_cut);
					if (e_stats.eggs_lost)
						printf("FAIL play: %u eggs of regions about not in the table (no room)\n", e_stats.eggs_lost);
					break;
				}
			}
			if (sprite_n == 999 && f == 2)
				for (int n = 0; n < 64; n++)
					printf("  sprite %d: %d frames\n", n, e_sprite_frames(n));
			if (sprite_n >= 0 && (f == 20 || f == 21))
				printf("frame %d: sprite %d played: %d\n", f, sprite_n, e_sprite_play(sprite_n, (int16_t) (ax + sprite_dx), (int16_t) (ay + sprite_dy), 0, 0, 0, -1));
			if (f == knock_at || f == knock_at + 1) {
				printf("frame %d: the avatar knocked out\n", f);
				e_world_knock_avatar(-2);
			}
			{
				static int was_down;
				if (e_world_avatar_down() != was_down)
					printf("frame %d: the avatar %s\n", f, (was_down = e_world_avatar_down()) ? "down" : "up again");
			}
			if (f == die_at || f == die_at + 1) {
				printf("frame %d: the avatar killed\n", f);
				e_world_kill_avatar();
			}
			if (e_uc_restart()) {
				printf("frame %d: the game begun again (RestartGame)\n", f);
				if (play != NULL) {
					/* a play's: the ending asked for (EndGame) is its last check */
					int days = 0, state = e_ending_state(&days);
					printf("%s frame %d: the game over: %s (day %d)\n", state == E_ENDING_WON ? "PASS" : "FAIL", f,
						state == E_ENDING_WON ? "won, the ending to be played" : state == E_ENDING_LOST ? "lost" : "begun again", days);
					printf("sounds: %u read into the cache (%u bytes); %u of the surroundings left out, %u cut off, for want of room in it\n",
						e_stats.sound_reads, e_stats.sound_read, e_stats.sound_left_out, e_stats.sound_cut);
					printf("play over at frame %d: the game ended\n", f);
				}
				break;
			}
			if (f == weather_at && weather_type >= 0) {
				printf("frame %d: the weather %d\n", f, weather_type);
				if (weather_type == 255)
					e_weather_script(255);
				else
					e_weather_set(weather_type);
			}
			if (f == hurt_at)
				e_flash_damage();
			if (f == charm_at)
				for (int k = 0; k < e_world_npc_count(); k++)
					if (npcs[k].number >= E_SPAWNED && !(npcs[k].status & 0x8000)) {
						printf("frame %d: charmed %d\n", f, npcs[k].number);
						kind_charm(k, 1);
						break;
					}
			for (int u = 0; u < nuse_types; u++)
			if (f == use_type_at[u]) {
				struct EThing got[16];
				int16_t wx, wy;
				uint8_t wz;
				e_world_avatar_where(&wx, &wy, &wz);
				int n = e_things((uint16_t) use_type[u], (int16_t) (wx - 12), (int16_t) (wy - 12), (int16_t) (wx + 12), (int16_t) (wy + 12), got, 16), best = -1;
				for (int k = 0; k < n; k++)
					if (best < 0 || abs(got[k].x - wx) + abs(got[k].y - wy) < abs(got[best].x - wx) + abs(got[best].y - wy))
						best = k;
				{ int16_t a0, b0, a1, b1; struct EThing all[8]; e_near_window(&a0, &b0, &a1, &b1); int na = e_things((uint16_t) use_type[u], a0, b0, a1, b1, all, 8); printf("frame %d: used type %d (%d found near %d,%d; %d in the window %d,%d-%d,%d, first at %d,%d)\n", f, use_type[u], n, wx, wy, na, a0, b0, a1, b1, na ? all[0].x : -1, na ? all[0].y : -1); }
				if (best >= 0)
					e_uc_request_function(use_type[u], e_thing_ref(&got[best]), 1);
			}
			if (f == 6 && give_type >= 0) {
				int g = e_held_add((uint16_t) give_type, (uint8_t) give_quality, E_HELD_LOOSE);
				printf("frame 6: given type %d quality %d (usecode item %d): %d\n", give_type, give_quality, E_HELD_REF + g, g >= 0 ? e_held_place(g, E_HELD_ON(0), 99) : -1);
			}
			if (f == crime_at) {
				printf("frame %d: CallGuards\n", f);
				kind_report_crime(0, 0, 0, 0, 0, 1, 0);
			}
			if (f == guards_at) {
				printf("frame %d: guards called\n", f);
				kind_call_guards(0);
			}
			if (f == steal_at) {
				int16_t ax, ay, vx, vy;
				uint8_t az;
				struct EThing best = { 0, 0, 0, 0 }, got[16];
				int best_far = 99;
				e_world_avatar_where(&ax, &ay, &az);
				for (int type = 1; type < 1024; type++) {
					int c = e_shape_class(type);
					if ((c != 3 && c != 5 && c != 6) || e_type_weight(type) == 0)
						continue;
					int n = e_things((uint16_t) type, (int16_t) (ax - 3), (int16_t) (ay - 3), (int16_t) (ax + 3), (int16_t) (ay + 3), got, 16);
					for (int k = 0; k < n; k++) {
						int d = abs(got[k].x - ax) + abs(got[k].y - ay);
						if (!e_thing_okay(&got[k]) && d < best_far) {
							best_far = d;
							best = got[k];
						}
					}
				}
				e_view_corner(&vx, &vy);
				if (best.tf) {
					int px = (best.x - vx) * 8 + 4 - best.z * 4, py = (best.y - vy) * 8 + 4 - best.z * 4;
					for (int oy = 7; oy >= -8; oy--)
						for (int ox = 7; ox >= -8; ox--) {
							struct EThing pt;
							int pm, qx = (best.x - vx) * 8 + ox - best.z * 4, qy = (best.y - vy) * 8 + oy - best.z * 4;
							if (e_pick((int16_t) qx, (int16_t) qy, &pt, &pm) && pm < 0 && pt.tf == best.tf && pt.x == best.x
								&& pt.y == best.y && pt.z == best.z) {
								px = qx;
								py = qy;
								oy = ox = -99;
							}
						}
					e_hand_open(px, py);
					e_hand_key(E_KEY_NEXT);
					int carried = e_hand_carrying();
					e_hand_move(steal_dx, steal_dy);
					{
						struct EThing pt;
						int pm, ph = e_pick((int16_t) (px + steal_dx), (int16_t) (py + steal_dy), &pt, &pm);
						printf("  put on: %s shape %d mover %d\n", ph ? "item" : "ground", pt.tf & 0x3ff, pm);
					}
					e_hand_key(E_KEY_NEXT);
					printf("frame %d: stole shape %d at %d,%d,%d (taken %d, now carrying %d)\n", f, best.tf & 0x3ff,
						best.x, best.y, best.z, carried >= 0, e_hand_carrying());
					e_hand_close();
				} else
					printf("frame %d: nothing to steal\n", f);
			}
			if (f == calm_at) {
				printf("frame %d: the weather dying down\n", f);
				e_weather_script(255);
			}
			{
				static int was = -1;
				if (e_weather_type() != was && was >= 0)
					printf("frame %d: the weather now %d (song %d)\n", f, e_weather_type(), e_music_current());
				was = e_weather_type();
			}
			if (book_keys != NULL && f == 6) {
				int b = e_held_add(761, 0, E_HELD_LOOSE), q = e_book_read(NULL, 0), pic = 0;
				for (int sp = 0; sp < 72; sp++)
					e_book_add(q, sp);
				e_held_set_byte(b, q);
				printf("book given: %d\n", e_held_place(b, E_HELD_ON(0), 99));
				for (int r = 0; r < 8; r++) {
					int k = e_held_add((uint16_t) (842 | r << 10), 0, E_HELD_LOOSE);
					e_held_set_quantity(k, 10);
					e_held_place(k, E_HELD_ON(0), 99);
				}
				e_spell_open(b);
				for (const char *k = book_keys; ; k++) {
					if (out_pictures) {
						char name[256];
						e_draw(&frame);
						e_spell_draw(&frame);
						eb_finish();
						snprintf(name, sizeof name, "%s.book%02d.ppm", out, pic++);
						save(name);
					}
					if (!*k || !e_spell_active())
						break;
					char c = *k;
					if (c == 'w')
						continue;       /* (a picture more: the page turning) */
					e_spell_key(c == 'l' ? E_KEY_LEFT : c == 'r' ? E_KEY_RIGHT : c == 'u' ? E_KEY_UP : c == 'd'
						? E_KEY_DOWN : c == 'a' ? E_KEY_NEXT : E_KEY_BACK);
					printf("  book key %c: %s; mana %d\n", c, e_spell_active() ? "open" : "shut", npcs[me].mana);
				}
			}
			if (f == uc_at_frame || f == uc_at_frame + 1)  /* (the even one of the two) */
				e_uc_request_function(uc_at_function, uc_at_item, uc_at_event);     /* (-356: UC_AVATAR) */
			e_uc_scripts_step();
			if (e_uc_quake_step()) {
				jolt = 1;
				printf("frame %d: the earth shakes\n", f);
			}
			if (!e_talk_active() && e_uc_request(&uf, &uit, &uev)) {
				printf("frame %d: function 0x%x for %d (event %d)\n", f, uf, uit, uev);
				e_talk_start_ref(uf, uit, uev);
			}
			for (int turns = 0; e_talk_active() && turns < 50; turns++) {
				int16_t px, py;
				for (int pl = 0; pl < 2; pl++)
					for (int l = 0; e_talk_line(pl, l); l++)
						printf("  %d| %s\n", pl, heard_line(e_talk_line(pl, l)));
				if (e_talk_targeting(&px, &py)) {
					/* pointed at: the avatar's cell, moved by --aim (pixels) */
					int sx = (E_VIEW_CELLS_X / 2) * 8 + 7 - az * 4 + aim_dx;
					int sy = (E_VIEW_CELLS_Y / 2) * 8 + 7 - az * 4 + aim_dy;
					if (play_target_type >= 0 || play_target_npc >= 0) {
						/* (a play's: the nearest of the type, or the NPC; a little up and left
						 * of its hot spot, in its picture) */
						struct EThing got[16];
						int n = play_target_type >= 0 ? e_things((uint16_t) play_target_type, (int16_t) (ax - 12), (int16_t) (ay - 12), (int16_t) (ax + 12), (int16_t) (ay + 12), got, 16) : 0, best = -1;
						int tx = ax, ty = ay, tz = az;
						for (int k = 0; k < n; k++)
							if (best < 0 || abs(got[k].x - ax) + abs(got[k].y - ay) < abs(got[best].x - ax) + abs(got[best].y - ay))
								best = k;
						if (best >= 0)
							tx = got[best].x, ty = got[best].y, tz = got[best].z;
						for (int i = 0; i < e_world_npc_count(); i++)
							if (play_target_npc >= 0 && npcs[i].number == play_target_npc)
								tx = npcs[i].x, ty = npcs[i].y, tz = npcs[i].z, best = 0;
						if (best < 0) {
							printf("FAIL frame %d: nothing to point at\n", f);
							play_failed++;
						}
						sx = (tx - ax + E_VIEW_CELLS_X / 2) * 8 + 4 - tz * 4 - 2;
						sy = (ty - ay + E_VIEW_CELLS_Y / 2) * 8 + 4 - tz * 4 - 2;
						if (play_target_type >= 0 && best >= 0) {
							/* (an item: where the picture shows it, as a player points; the middle
							 * of the points that pick it) */
							int seen = 0, want = 0;
							for (int pass = 0; pass < 2; pass++) {
								int k = 0;
								for (int py2 = 0; py2 < E_VIEW_H; py2 += 2)
									for (int px2 = 0; px2 < E_VIEW_W; px2 += 2) {
										struct EThing pt;
										int pm;
										if (e_pick(px2, py2, &pt, &pm) && pm < 0 && (pt.tf & 0x3ff) == play_target_type
											&& pt.x == tx && pt.y == ty) {
											if (pass && k == want)
												sx = px2, sy = py2;
											k++;
										}
									}
								seen = k;
								want = k / 2;
							}
							if (!seen) {
								printf("FAIL frame %d: type %d at %d,%d,%d is not in sight\n", f, play_target_type, tx, ty, tz);
								play_failed++;
							}
						}
						play_target_type = play_target_npc = -1;
						{
							struct EThing pt;
							int pm, ph = e_pick(sx, sy, &pt, &pm);
							printf("frame %d: pointing at %d,%d: %s type %d frame %d at %d,%d,%d mover %d\n", f, sx, sy, ph ? "item" : "ground",
								pt.tf & 0x3ff, pt.tf >> 10 & 31, pt.x, pt.y, pt.z, pm);
						}
					}
					e_talk_aim(sx, sy);
					printf("frame %d: target at %d,%d\n", f, sx, sy);
				}
				if (play != NULL) {
					/* the answers given are taken when they are offered (in their order; "-x":
					 * x never picked); else the first not yet picked in this conversation, "bye"
					 * when all were */
					const char *list[24], *pick = NULL;
					int na = e_talk_asking() ? e_uc_answers(list, 24) : 0;
					if (!play_talking) {
						play_talking = 1;
						npicked = 0;
						if (play_next == NULL)
							ngiven = 0;
					}
					if (play_next != NULL) {
						ngiven = 0;
						for (const char *t = play_next; *t && ngiven < 24; ) {
							const char *c = strchr(t, ',');
							snprintf(given[ngiven], sizeof given[0], "%.*s", (int) (c ? (size_t) (c - t) : strlen(t)), t);
							used[ngiven++] = 0;
							t = c ? c + 1 : "";
						}
						play_next = NULL;
					}
					if (na == 0) {
						int lo, hi, st, in;
						if (e_uc_number(&lo, &hi, &st, &in)) {
							/* a number asked for: the rule whose text was said last ("number") */
							static char said[2000];
							int at = 0, best = -1;
							const char *best_at = NULL;
							for (int l = 0; e_talk_line(0, l); l++)
								at += snprintf(said + at, sizeof said - (size_t) at, "%s ", e_talk_line(0, l));
							for (int k = 0; k < nnumber_rules; k++) {
								const char *hit = NULL;
								for (const char *t = said; (t = strstr(t, number_text[k])) != NULL; t++)
									hit = t;
								if (hit != NULL && (best_at == NULL || hit > best_at))
									best_at = hit, best = k;
							}
							if (best >= 0) {
								char digits[12];
								snprintf(digits, sizeof digits, "%d", number_value[best]);
								e_talk_key(E_KEY_CLEAR);
								for (const char *d = digits; *d; d++)
									e_talk_key(E_KEY_DIGIT + (*d - '0'));
							}
							printf("frame %d: > number %s (%d-%d by %d, first %d)\n", f, best >= 0 ? number_text[best] : "as it is", lo, hi, st, in);
						}
						e_talk_key(E_KEY_NEXT);
						continue;
					}
					for (int g = 0; g < ngiven && pick == NULL; g++)
						for (int k = 0; k < na && !used[g] && given[g][0] != '-'; k++)
							if (!strcmp(list[k], given[g])) {
								pick = list[k];
								used[g] = 1;
								break;
							}
					for (int k = 0; k < na && pick == NULL && npicked < 200; k++) {
						int no = !strcmp(list[k], "bye") || !strcmp(list[k], "leave");  /* (nor a member sent away) */
						for (int j = 0; j < npicked; j++)
							no |= !strcmp(picked[j], list[k]);
						for (int g = 0; g < ngiven; g++)
							no |= given[g][0] == '-' && !strcmp(given[g] + 1, list[k]);
						if (!no)
							pick = list[k];
					}
					if (pick == NULL) {
						/* all asked: "bye", else the one asked least so far */
						int least = 1 << 30;
						for (int k = 0; k < na; k++) {
							int times = 0;
							for (int j = 0; j < npicked && j < 200; j++)
								times += !strcmp(picked[j], list[k]);
							if (!strcmp(list[k], "bye"))
								times = -1;
							if (times < least)
								least = times, pick = list[k];
						}
					}
					if (npicked < 200)
						snprintf(picked[npicked++], sizeof picked[0], "%s", pick);
					else if (npicked++ >= 200) {
						printf("FAIL frame %d: the conversation does not end (given up)\n", f);
						play_failed++;
						e_talk_stop();
						continue;
					}
					printf("frame %d: > %s  of", f, pick);
					for (int k = 0; k < na; k++)
						printf(" [%s]", list[k]);
					printf("\n");
					e_talk_choose(pick);
					continue;
				}
				{
					/* --answers (without --talk): the next one picked when it is offered */
					static const char *walk_next;
					char pick[64] = "";
					if (walk_next == NULL)
						walk_next = talk_answers;
					if (walk_next != NULL && *walk_next) {
						const char *c = strchr(walk_next, ',');
						snprintf(pick, sizeof pick, "%.*s", (int) (c ? (size_t) (c - walk_next) : strlen(walk_next)), walk_next);
					}
					if (pick[0] && e_talk_choose(pick)) {
						const char *c = strchr(walk_next, ',');
						printf("frame %d: > %s\n", f, pick);
						walk_next = c ? c + 1 : "";
						continue;
					}
				}
				e_talk_key(E_KEY_NEXT);
			}
			if (play_talking && !e_talk_active()) {
				play_talking = 0;
				for (int g = 0; g < ngiven; g++)
					if (!used[g] && given[g][0] != '-') {
						printf("FAIL frame %d: answer \"%s\" never offered\n", f, given[g]);
						play_failed++;
					}
				ngiven = 0;
				printf("frame %d: (the conversation over)\n", f);
			}
			{
				/* moved by a script or a function (the opening's steps out of the moongate, the
				 * party sent somewhere): where they put it */
				int16_t px, py;
				uint8_t pz;
				uint16_t ptf;
				if (e_world_avatar_pose(&px, &py, &pz, &ptf)) {
					ax = px;
					ay = py;
					az = pz;
					npcs[me].tf = ptf;
				}
			}
		}
		if (f > 0 && (f & 1) == 0 && route_x >= 0) {
			e_mover_self(0);
			int r = route_step(e_walk_frame(type, 2, 0), &ax, &ay, &az, &dx, &dy, f);
			e_mover_self(-1);
			if (play != NULL) {
				/* a play's walk: the party after it; there, or no way, the next step */
				e_world_avatar_place(ax, ay, az, dir);
				e_world_party_step(dx || dy);
				if (r < 0 || --play_walk_left <= 0) {
					int there = ax == route_x && ay == route_y && az == route_z;
					if (!trek_on) {
						printf("%s frame %d: walked to %d,%d,%d%s\n", there ? "PASS" : "FAIL", f, ax, ay, az, there ? "" : " (not there)");
						there ? play_passed++ : play_failed++;
					}
					route_x = route_n = -1;
				}
			} else if (r < 0 || f > 4000) {
				printf("end: avatar %d,%d,%d; doors opened or shut %u\n", ax, ay, az,
					e_stats.doors_turned);
				break;
			}
			if (dx || dy)
				dir = ((e_way_of(dx, dy) + 1) & 7) >> 1;
		} else if (f > 0 && (f & 1) == 0) {
			while (leg_n == 0 && next != NULL && *next) {
				if (sscanf(next, "%d,%d,%d", &leg_dx, &leg_dy, &leg_n) != 3)
					break;
				next = strchr(next, ';');
				next = next ? next + 1 : NULL;
			}
			if (leg_n == 0) {
				if (path) {
					printf("end: avatar %d,%d,%d; doors opened or shut %u\n", ax, ay, az,
						e_stats.doors_turned);
					break;
				}
				leg_dx = leg_dy = 0;
			} else
				leg_n--;
			dx = leg_dx;
			dy = leg_dy;
			if (e_world_avatar_down())
				dx = dy = 0;    /* (knocked out: it lies till it comes to) */
			if (dx || dy)
				dir = dy < 0 ? 0 : dx > 0 ? 1 : dy > 0 ? 2 : 3;
			for (int u = 0; u < nbsteps; u++)
				if (f == bstep_at[u]) {
					int b = e_barge_under(ax, ay);
					printf("frame %d: barge %d stepped %d: %d\n", f, b, bstep_way[u], b >= 0 ? e_world_barge_step(b, bstep_way[u]) : -1);
					int16_t px, py;
					uint8_t pz;
					uint16_t ptf;
					if (e_world_avatar_pose(&px, &py, &pz, &ptf)) {
						ax = px;
						ay = py;
						az = pz;
					}
				}
			if (f == sail_at) {
				int b = e_barge_under(ax, ay);
				printf("frame %d: sailing barge %d (ref %d)\n", f, b, b >= 0 ? e_barge_ref(b) : 0);
				e_uc_set_sailing(b >= 0 ? e_barge_ref(b) : 0);
			}
			if (e_uc_vehicle() && (dx || dy)) {
				/* sailing: the barge steered, the avatar where it carried it */
				int16_t px, py;
				uint8_t pz;
				uint16_t ptf;
				e_world_steer(e_way_of(dx, dy));
				if (e_world_avatar_pose(&px, &py, &pz, &ptf)) {
					ax = px;
					ay = py;
					az = pz;
					npcs[me].tf = ptf;
				}
				dx = dy = 0;
			}
			/* a step, veering round what is in the way, up or down stairs; a door opened */
			e_mover_self(0);
			int16_t was_x = ax, was_y = ay;
			if ((dx || dy) && e_walk(e_walk_frame(type, dir, 0), &ax, &ay, &az, dx, dy, 1)
				== E_STEP_DOOR)
				printf("frame %d: a door opened at %d,%d\n", f, ax + dx, ay + dy);
			e_mover_self(-1);
			/* in combat, left be: its own turn */
			static uint16_t swing_tf;
			swing_tf = 0;
			if (combat_on && !dx && !dy) {
				int fx, fy;
				int r = e_world_avatar_fight(&fx, &fy, &swing_tf);
				if (r == 1) {
					dir = fy < 0 ? 0 : fx > 0 ? 1 : fy > 0 ? 2 : 3;
					e_mover_self(0);
					e_walk(e_walk_frame(type, dir, 0), &ax, &ay, &az, fx, fy, 1);
					e_mover_self(-1);
				} else if (r == 2)
					printf("frame %d: the avatar swings\n", f);
			}
			/* the party after it */
			e_world_avatar_place(ax, ay, az, dir);
			e_world_party_step(ax != was_x || ay != was_y);
		}
		if (f == save_at) {
			e_world_avatar_place(ax, ay, az, dir);
			printf("frame %d: save 9: %d at %d,%d\n", f, e_save_game(9), ax, ay);
		}
		if (f == load_at) {
			int ok = e_load_game(9, (uint32_t) f * 4);
			e_world_avatar_where(&ax, &ay, &az);
			printf("frame %d: load 9: %d at %d,%d\n", f, ok, ax, ay);
			fflush(stdout);
		}
		sound_frame = f;
		if (appear_frame > 0 && f == appear_frame) {
			ax = appear_x;
			ay = appear_y;
		}
		e_music_service();
		mix(4);
		if ((f & 3) == 3)
			e_palette_cycle();  /* (the cycling colours a step on: 16 blanks, the Jaguar's 15) */
		e_mover_set(0, e_uc_dont_move() ? 0 : dx || dy ? e_walk_frame(type, dir, f / 2) : npcs[me].tf, ax, ay, az);
		/* a frame here is 4 blanks (the avatar a cell every 2 frames, the Jaguar's 8 blanks) */
		if (!e_view_active())   /* (the world waits while the view elsewhere is up) */
			world_blanks = (uint32_t) f * 4;
			e_world_step(world_blanks, ax, ay);
		static uint32_t routes_seen;
		if (e_stats.routes_planned + e_stats.routes_failed != routes_seen) {
			routes_seen = e_stats.routes_planned + e_stats.routes_failed;
			printf("frame %d: routes %u (%u not found), steps tried %u, time %u worst %u\n", f,
				e_stats.routes_planned, e_stats.routes_failed,
				e_stats.route_steps, e_stats.route_time, e_stats.route_worst);
		}
		static uint32_t doors_seen;
		if (e_stats.doors_turned != doors_seen) {
			doors_seen = e_stats.doors_turned;
			printf("frame %d: doors opened or shut %u\n", f, doors_seen);
		}
		int ceiling = e_follow(0);
		{
			int16_t cx = ax, cy = ay;   /* (centred elsewhere by the usecode: the ferry summoned) */
			e_uc_camera(&cx, &cy);
			e_set_view((int16_t) (cx - E_VIEW_CELLS_X / 2), (int16_t) (cy - E_VIEW_CELLS_Y / 2));
		}
		static uint8_t layer_buf[3][E_VIEW_H * E_VIEW_W];
		if (layers)
			frame.pixels = layer_buf[f % 3];
		e_draw(&frame);
		{
			/* the view elsewhere or the map: drawn; the eye turned by the walk each frame (4
			 * blanks, the Jaguar's), the others shut after 20 frames (a key) */
			static int view_from = -1;
			if (e_view_active()) {
				if (view_from < 0) {
					view_from = f;
					printf("frame %d: view %d open\n", f, e_view_active());
				}
				e_view_draw(&frame);
				if (e_view_active() == E_FAR_EYE)
					e_view_turn(dx, dy);
				else if (f - view_from >= 20)
					e_view_close();
				if (!e_view_active())
					printf("frame %d: view shut\n", f);
			} else
				view_from = -1;
		}
		if (jolt) {
			/* an earthquake's jolt: the picture 8 lines down, the top left black */
			memmove(frame.pixels + 8 * E_VIEW_W, frame.pixels, (size_t) (E_VIEW_H - 8) * E_VIEW_W);
			memset(frame.pixels, 0, 8 * E_VIEW_W);
			jolt = 0;
		}
		if (play_shot[0]) {
			char name[256];
			snprintf(name, sizeof name, "%s.%s.ppm", out, play_shot);
			save(name);
			play_shot[0] = 0;
		}
		if (play != NULL ? 0 : f % every == 0 || f == n - 1) {
			char name[256];
			snprintf(name, sizeof name, "%s.%04d.ppm", out, f);
			save(name);
			printf("frame %d: avatar %d,%d,%d ceiling %d\n", f, ax, ay, az, ceiling);
			for (int i = 0; i < nnpcs; i++)
				for (int k = 0; k < nparty_numbers; k++)
					if (npcs[i].number == party_numbers[k])
						printf("  party %d at %d,%d,%d (%+d,%+d) frame %d hp %d%s\n", npcs[i].number, npcs[i].x, npcs[i].y,
							npcs[i].z, npcs[i].x - ax, npcs[i].y - ay, npcs[i].tf >> 10 & 31, (int8_t) npcs[i].hit_points,
							npcs[i].status & 0x8000 ? " dead" : npcs[i].status & 0x80 ? " out" : "");
			for (int i = 0; i < e_world_npc_count(); i++)
				if (npcs[i].number >= E_SPAWNED && !(npcs[i].status & 0x8000))
					printf("  monster %d type %d at %d,%d (%+d,%+d) hp %d side %d%s%s\n", npcs[i].number, npcs[i].tf & 0x3ff,
						npcs[i].x, npcs[i].y, npcs[i].x - ax, npcs[i].y - ay, (int8_t) npcs[i].hit_points,
						npcs[i].status >> 3 & 3, npcs[i].status & 0x100 ? " charmed" : "",
						npcs[i].status & 0x8000 ? " dead" : npcs[i].status & 0x80 ? " out" : "");
			if (show_eggs) {
				struct EEgg *t;
				int ne = e_eggs(&t), states[4] = { 0, 0, 0, 0 };
				for (int k = 0; k < ne; k++)
					states[t[k].state & 3]++;
				printf("  eggs %d: out %d asleep %d set %d away %d\n", ne, states[0], states[1], states[2], states[3]);
				printf("  music %d\n", e_music_current());
				for (int k = 0; k < ne; k++)
					if ((t[k].bits & 15) == 1 && t[k].state)
						printf("    egg %d,%d kind %d crit %d state %d type %d\n", t[k].x, t[k].y, t[k].bits & 15,
							t[k].bits >> 4 & 7, t[k].state, t[k].data2 & 0x3ff);
			}
			if (npcs[me].number == 0 && combat_on)
				printf("  avatar hp %d\n", (int8_t) npcs[me].hit_points);
			/* the NPCs in view: number, place, frame (10 sitting, 13 lying) */
			for (int i = 0; i < nnpcs && list_npcs; i++)
				if (i != me && npcs[i].x >= ax - 20 && npcs[i].x < ax + 20 && npcs[i].y >= ay - 13
					&& npcs[i].y < ay + 13)
					printf("  npc %d at %d,%d,%d frame %d activity %d\n", npcs[i].number, npcs[i].x,
						npcs[i].y, npcs[i].z, npcs[i].tf >> 10 & 31, npcs[i].activity);
		}
	}
	if (save_slot > 0) {
		e_world_avatar_place(ax, ay, az, 2);
		printf("save %d: %d (avatar %d,%d,%d, %02d:%02d, held %d)\n", save_slot, e_save_game(save_slot), ax, ay,
			az, e_world_minutes() / 60 % 24, e_world_minutes() % 60, e_held_used());
	}
}

static uint32_t rng = 12345;
static int rnd(int n)
{
	rng = rng * 1103515245u + 12345u;
	return (int) ((rng >> 16) % (uint32_t) n);
}

/* --music n[,seconds] with --wav: song n played (as the usecode's PlayMusic) into the WAV for
 * the seconds (30 if not given), alone, after the engine is up. */
static int music_song = -1, music_seconds = 30;

int main(int argc, char **argv)
{
	static uint8_t memory[1600 * 1024];
	int x, y, dx = 0, dy = 0, n = 1, nm = 0, every = 1, sheet = -1, avatar = 0;
	const char *out = "view";
	struct { int16_t x, y; int dir; } walker[E_MOVERS];

	if (argc < 4) {
		fprintf(stderr, "u7engine <dir>/ <x> <y> [--walk dx dy n] [--movers n] [--out p] [--every k]\n");
		return 2;
	}
	x = atoi(argv[2]);
	y = atoi(argv[3]);
	for (int i = 4; i < argc; i++) {
		if (!strcmp(argv[i], "--walk") && i + 3 < argc) {
			dx = atoi(argv[++i]);
			dy = atoi(argv[++i]);
			n = atoi(argv[++i]);
		} else if (!strcmp(argv[i], "--movers") && i + 1 < argc)
			nm = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--out") && i + 1 < argc) {
			out = argv[++i];
			out_pictures = 1;
		}
		else if (!strcmp(argv[i], "--sheet") && i + 1 < argc)
			sheet = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--every") && i + 1 < argc)
			every = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--layers"))
			layers = 1;
		else if (!strcmp(argv[i], "--avatar"))
			avatar = 1;
		else if (!strcmp(argv[i], "--path") && i + 1 < argc)
			path = argv[++i];
		else if (!strcmp(argv[i], "--from") && i + 1 < argc)
			sscanf(argv[++i], "%d,%d,%d", &from_x, &from_y, &from_z);
		else if (!strcmp(argv[i], "--route") && i + 1 < argc)
			sscanf(argv[++i], "%d,%d,%d", &route_x, &route_y, &route_z);
		else if (!strcmp(argv[i], "--wav") && i + 1 < argc) {
			if ((wav = fopen(argv[++i], "wb")) == NULL) {
				perror(argv[i]);
				return 1;
			}
			wav_header();
		} else if (!strcmp(argv[i], "--music") && i + 1 < argc) {
			sscanf(argv[++i], "%d,%d", &music_song, &music_seconds);
		} else if (!strcmp(argv[i], "--use-ahead") && i + 1 < argc) {
			sscanf(argv[++i], "%d,%d", &use_dx, &use_dy);
			use_ahead = use_near = 1;
		} else if (!strcmp(argv[i], "--aim") && i + 1 < argc) {
			sscanf(argv[++i], "%d,%d", &aim_dx, &aim_dy);
			aim_given = 1;
		} else if (!strcmp(argv[i], "--find") && i + 1 < argc) {
			sscanf(argv[++i], "%d,%d,%d,%d", &find_types[0], &find_types[1], &find_types[2], &find_types[3]);
			use_near = 1;
		} else if (!strcmp(argv[i], "--inv") && i + 1 < argc)
			inv_keys = argv[++i];
		else if (!strcmp(argv[i], "--inv-avatar")) {
			inv_avatar = use_near = use_ahead = 1;
		} else if (!strcmp(argv[i], "--ticks") && i + 1 < argc)
			after_ticks = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--uc-function") && i + 1 < argc)
			uc_function = (int) strtol(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--uc-at") && i + 1 < argc)
			sscanf(argv[++i], "%d,%i,%d,%d", &uc_at_frame, &uc_at_function, &uc_at_event, &uc_at_item);
		else if (!strcmp(argv[i], "--uc-event") && i + 1 < argc)
			uc_event = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--spawn") && i + 1 < argc)
			sscanf(argv[++i], "%d,%d", &spawn_type, &spawn_n);
		else if (!strcmp(argv[i], "--save") && i + 1 < argc)
			save_slot = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--name") && i + 1 < argc)
			avatar_name = argv[++i];
		else if (!strcmp(argv[i], "--female"))
			female = 1;
		else if (!strcmp(argv[i], "--book") && i + 1 < argc)
			book_keys = argv[++i];
		else if (!strcmp(argv[i], "--hand") && i + 1 < argc)
			hand_keys = argv[++i];
		else if (!strcmp(argv[i], "--sprite") && i + 1 < argc)
			sscanf(argv[++i], "%d,%d,%d", &sprite_n, &sprite_dx, &sprite_dy);
		else if (!strcmp(argv[i], "--wield") && i + 1 < argc)
			sscanf(argv[++i], "%d,%d", &wield_type, &wield_ammo);
		else if (!strcmp(argv[i], "--knock") && i + 1 < argc)
			knock_at = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--die") && i + 1 < argc)
			die_at = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--flag") && i + 1 < argc && nset_flags < 8)
			set_flags[nset_flags++] = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--invisible"))
			invisible = 1;
		else if (!strcmp(argv[i], "--opening"))
			opening = 1;
		else if (!strcmp(argv[i], "--eggs"))
			show_eggs = 1;
		else if (!strcmp(argv[i], "--equipment"))
			show_equipment = 1;
		else if (!strcmp(argv[i], "--save-at") && i + 1 < argc)
			save_at = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--load-at") && i + 1 < argc)
			load_at = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--load") && i + 1 < argc)
			load_slot = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--combat"))
			combat_on = 1;
		else if (!strcmp(argv[i], "--party") && i + 1 < argc) {
			for (char *t = strtok(argv[++i], ","); t != NULL && nparty_numbers < 8; t = strtok(NULL, ","))
				party_numbers[nparty_numbers++] = atoi(t);
		} else if (!strcmp(argv[i], "--put") && i + 1 < argc)
			put_type = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--uc-trace"))
			e_uc_trace = 1;
		else if (!strcmp(argv[i], "--use-near"))
			use_near = 1;
		else if (!strcmp(argv[i], "--use-all"))
			use_all = 1;
		else if (!strcmp(argv[i], "--talk") && i + 1 < argc)
			talk_npc = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--play") && i + 1 < argc) {
			if ((play = fopen(argv[++i], "r")) == NULL) {
				perror(argv[i]);
				return 1;
			}
		}
		else if (!strcmp(argv[i], "--answers") && i + 1 < argc)
			talk_answers = argv[++i];
		else if (!strcmp(argv[i], "--appear") && i + 1 < argc)
			appear_frame = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--trace") && i + 1 < argc)
			e_world_trace = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--npcs"))
			list_npcs = 1;
		else if (!strcmp(argv[i], "--intro") && i + 1 < argc)
			intro_every = (uint32_t) atoi(argv[++i]), intro_run = 1;
		else if ((!strcmp(argv[i], "--credits") || !strcmp(argv[i], "--quotes") || !strcmp(argv[i], "--the-end"))
			&& i + 1 < argc) {
			screen_run = argv[i][2] == 'c' ? 1 : argv[i][2] == 'q' ? 2 : 3;
			intro_every = (uint32_t) atoi(argv[++i]);
		} else if (!strcmp(argv[i], "--ending") && i + 1 < argc) {
			unsigned every = 0;
			sscanf(argv[++i], "%u,%d", &every, &ending_days);
			intro_every = every;
			ending_run = 1;
		} else if (!strcmp(argv[i], "--front") && i + 1 < argc)
			front_keys = argv[++i];
		else if (!strcmp(argv[i], "--weather") && i + 1 < argc)
			sscanf(argv[++i], "%d,%d", &weather_type, &weather_at);
		else if (!strcmp(argv[i], "--use-type") && i + 1 < argc) {
			if (nuse_types < 4 && sscanf(argv[++i], "%d,%d", &use_type_at[nuse_types], &use_type[nuse_types]) == 2)
				nuse_types++;
		}
		else if (!strcmp(argv[i], "--give") && i + 1 < argc)
			sscanf(argv[++i], "%d,%d", &give_type, &give_quality);
		else if (!strcmp(argv[i], "--barge-step") && i + 1 < argc) {
			if (nbsteps < 8 && sscanf(argv[++i], "%d,%d", &bstep_at[nbsteps], &bstep_way[nbsteps]) == 2)
				nbsteps++;
		}
		else if (!strcmp(argv[i], "--sail") && i + 1 < argc)
			sail_at = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--charm") && i + 1 < argc)
			charm_at = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--crime") && i + 1 < argc)
			crime_at = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--guards") && i + 1 < argc)
			guards_at = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--steal") && i + 1 < argc)
			sscanf(argv[++i], "%d,%d,%d", &steal_at, &steal_dx, &steal_dy);
		else if (!strcmp(argv[i], "--calm") && i + 1 < argc)
			calm_at = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--hurt") && i + 1 < argc)
			hurt_at = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--time") && i + 1 < argc)
			start_minutes = atoi(argv[++i]), time_given = 1;
	}
	if (music_song >= 0 && wav == NULL) {
		fprintf(stderr, "--music needs --wav\n");
		return 2;
	}
	e_surface_rows(&frame);
	int r = e_init(argv[1], memory, sizeof memory);
	if (r != 0) {
		fprintf(stderr, "e_init: %d\n", r);
		return 1;
	}
	if (screen_run) {
		/* the menu's other screens (--credits k, --quotes k, --the-end k), a picture every k blanks */
		intro_out = out;
		intro_next = intro_every;
		int r = screen_run == 1 ? e_credits_run() : screen_run == 2 ? e_quotes_run() : e_the_end_run();
		printf("screen %d: %d after %u blanks (%.1f s)\n", screen_run, r, intro_blanks, intro_blanks / 60.0);
		if (wav != NULL) {
			wav_header();
			fclose(wav);
		}
		return 0;
	}
	if (ending_run) {
		/* the ending (its days: --ending k,days), a picture every k blanks */
		intro_out = out;
		intro_next = intro_every;
		int r = e_ending_run(ending_days);
		printf("ending: %d after %u blanks (%.1f s)\n", r, intro_blanks, intro_blanks / 60.0);
		if (wav != NULL) {
			wav_header();
			fclose(wav);
		}
		return 0;
	}
	if (intro_run) {
		intro_out = out;
		intro_next = intro_every;
		int r = e_intro_run();
		printf("intro: %d after %u blanks (%.1f s)\n", r, intro_blanks, intro_blanks / 60.0);
		if (wav != NULL) {
			wav_header();
			fclose(wav);
		}
		return 0;
	}
	if (front_keys != NULL) {
		static uint8_t pal[768];
		char chosen[15];
		int male, got = 0, ticks = 0;
		if (!e_front_open(e_save_last() > 0, 0, 0)) {
			fprintf(stderr, "e_front_open failed\n");
			return 1;
		}
		for (const char *k = front_keys; *k && !got; k++, ticks++) {
			static const char from[] = "udlrab";
			static const int to[] = { E_KEY_UP, E_KEY_DOWN, E_KEY_LEFT, E_KEY_RIGHT, E_KEY_NEXT, E_KEY_BACK };
			const char *at = strchr(from, *k);
			got = e_front_tick(at != NULL && *k ? to[at - from] : 0);
		}
		e_front_draw(&frame);
		eb_finish();
		e_front_palette(pal);
		save_palette = pal;
		save(out != NULL ? out : "front.ppm");
		e_front_result(chosen, &male);
		printf("front: %d after %d ticks, name '%s', %s\n", got, ticks, chosen, male ? "male" : "female");
		return 0;
	}
	if (music_song >= 0) {
		/* the song alone, into the WAV */
		if (music_song >= 60)
			e_music_song(music_song);   /* the intro's and menu's songs */
		else
			e_music_play(music_song);
		for (long b = 0; b < (long) music_seconds * 60; b++) {
			e_music_service();
			mix(1);
		}
		wav_header();
		fclose(wav);
		return 0;
	}
	if (sheet >= 0) {
		/* the shape's 32 frames on a grid of 8 by 4: draw each as a mover in its own cell */
		static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };
		memset(screen, 0, sizeof screen);
		for (int fr = 0; fr < 32; fr++) {
			const uint32_t *runs = e_frame_runs((uint16_t) sheet, (uint16_t) fr);
			if (runs != NULL)
				eb_shape(&frame, whole, runs, (int16_t) (fr % 8 * 40 + 32),
					(int16_t) (fr / 8 * 50 + 44), 0);
		}
		save("sheet.ppm");
		return 0;
	}
	if (avatar) {
		walk_avatar(dx, dy, n, out, every);
		if (wav != NULL) {
			wav_header();
			fclose(wav);
		}
		return 0;
	}
	for (int m = 0; m < nm && m < E_MOVERS; m++) {
		walker[m].x = (int16_t) (x + 4 + rnd(32));
		walker[m].y = (int16_t) (y + 4 + rnd(20));
		walker[m].dir = rnd(4);
		e_mover_add(721, walker[m].x, walker[m].y, 0);
	}
	clock_t t0 = clock();
	for (int f = 0; f < n; f++) {
		e_set_view((int16_t) (x + dx * f), (int16_t) (y + dy * f));
		for (int m = 0; m < nm && m < E_MOVERS; m++) {
			static const int8_t ddx[4] = { 0, 1, 0, -1 }, ddy[4] = { -1, 0, 1, 0 };
			if (rnd(8) == 0)
				walker[m].dir = rnd(4);
			walker[m].x = (int16_t) (walker[m].x + ddx[walker[m].dir]);
			walker[m].y = (int16_t) (walker[m].y + ddy[walker[m].dir]);
			e_mover_set(m, e_walk_frame(721, walker[m].dir, f), walker[m].x, walker[m].y, 0);
		}
		/* layers: three of them in turn, as the Jaguar's frames */
		static uint8_t layer_buf[3][E_VIEW_H * E_VIEW_W];
		if (layers)
			frame.pixels = layer_buf[f % 3];
		if (f & 1) {
			e_animate_tick();   /* (no world here: its ticks, as its step gives them) */
			e_sprites_tick();
		}
		e_draw(&frame);
		if ((f & 3) == 3)
			e_palette_cycle();  /* (the cycling colours a step on, as the walk's) */
		if (f % every == 0 || f == n - 1) {
			char name[256];
			snprintf(name, sizeof name, "%s.%04d.ppm", out, f);
			save(name);
		}
	}
	double s = (double) (clock() - t0) / CLOCKS_PER_SEC;
	printf("%d frames, %.3f ms each; rebuilds %u, statics %u, edges %u, pair tests %u, drawn %u, "
		"shapes %u KB (%u loads)\n", n, 1000.0 * s / n, e_stats.rebuilds, e_stats.statics,
		e_stats.edges, e_stats.pair_tests, e_stats.drawn, e_stats.shape_bytes / 1024,
		e_stats.shape_loads);
	printf("plans %u made, %u drawn; %u steps, %u begun again\n", e_stats.plans, e_stats.planned,
		e_stats.plan_steps, e_stats.plan_again);
	return 0;
}
