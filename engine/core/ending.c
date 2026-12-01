/* The ending (the original's ENDGAME.EXE): its three films (STATIC/ENDGAME.DAT's FLICs, the
 * original's Autodesk FLI: 320x200, palettes of 0-63, frames by line deltas), the Guardian's
 * flames over the first two (its SHAP's frames 1-7), his lines printed under them, the cards
 * between, the epilogue's pages and how long the game took, as the original plays them when it
 * has no speech. Its timer's 60 ticks a second are the blanks; a frame waits FRAME_TICKS (and
 * one more, as its Timer_wait does); its fades a step each retrace (each blank here), so many
 * entries each (its batch). Its waits for a key take the pad's.
 *
 * Its room: the core's spare room (the shapes' pool, before the world is begun): the picture
 * (64000), a frame read (50K at most), the fonts and the flames as the file has them, drawn by
 * the CPU. Not yet: the music, the speech, the credits after. */

#include <stdio.h>
#include <string.h>

#include "engine.h"

#define FRAME_TICKS 5           /* the original's 4: its Timer_wait waits one tick more */
#define LEAD_IN_FRAMES 171      /* flic1's first frame held so many before it plays */
#define NO_FRAME 155            /* where the Guardian cries out */
#define DAMN_FRAME 34           /* flic2's flames only after it */
#define SHAPE_CYCLE 8
#define PAGE_TICKS 1000
#define FADE_SPEED 1
#define SCENE_DELAY 90
#define SCREEN_BYTES 64000
#define FRAME_MOST (80 * 1024)    /* a frame read (50K at most); or the third film's first frame
                                 * decoded (64000) and its others read after it */
#define RUNS_MOST 2048          /* the text's runs (the threat's six lines: 1845) */

static int16_t file = -1;
static uint8_t *room, *bitmap, *frame_buf, *flames, *fonts[4];
static uint32_t room_size, room_used;
static uint8_t *pal, *shown, *black, *err, *delta, *next, *last_pal;    /* (768 each, in the room) */
static int8_t *dir;
static struct ESurface pic;

/* (the song fed each frame shown: the original's AIL plays it from its timer) */
static int fshow(const uint8_t *rgb, int ticks)
{
	e_music_service();
	return eb_frame_show(rgb, ticks);
}

static int fagain(const uint8_t *rgb, int ticks)
{
	e_music_service();
	return eb_frame_again(rgb, ticks);
}

/* ---- the speech (ENGINE/ENDING.FLX, where the backend shows it: e_ending_lines) ---- */

#define SPEECH_VOLUME 80        /* (as the intro's: under the song) */
static const uint8_t *line_at[E_ENDING_LINES];
static uint32_t line_n[E_ENDING_LINES], speech_end;
static int speech_channel = -1;

int e_ending_lines(void)
{
	int all = 1;

	for (int k = 0; k < E_ENDING_LINES; k++) {
		uint32_t size = 0;
		line_at[k] = e_flex_direct("ENGINE", "ENDING.FLX", k, &size);
		line_n[k] = line_at[k] != NULL ? size / 2 : 0;
		all = all && (line_n[k] != 0 || k == E_ENDING_THUNDER);
	}
	return all;
}

int e_ending_say(int k)
{
	return e_ending_sound(k, SPEECH_VOLUME);
}

int e_ending_sound(int k, int volume)
{
	if (k < 0 || k >= E_ENDING_LINES || line_n[k] == 0)
		return 0;
	speech_channel = eb_sound(line_at[k], line_n[k], volume, 64);
	speech_end = eb_blanks() + (uint32_t) ((uint64_t) line_n[k] * 60 / E_SOUND_RATE);
	return 1;
}

int e_ending_saying(void)
{
	return (int32_t) (speech_end - eb_blanks()) > 0;
}

void e_ending_hush(void)
{
	if (speech_channel >= 0 && e_ending_saying())
		eb_sound_stop(speech_channel);
	speech_channel = -1;
	speech_end = eb_blanks();
}

static inline uint16_t le16(const uint8_t *p) { return (uint16_t) (p[0] | p[1] << 8); }
static inline uint32_t le32(const uint8_t *p) { return le16(p) | (uint32_t) le16(p + 2) << 16; }
static inline uint32_t be32(const uint8_t *p) { return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]; }

static void *take(uint32_t n)
{
	n = (n + 7) & ~7u;
	if (room == NULL || room_used + n > room_size)
		return NULL;
	void *p = room + room_used;
	room_used += n;
	return p;
}

static int read_at(uint32_t at, void *to, uint32_t n)
{
	return plat_file_seek(file, (int32_t) at, PLAT_SEEK_SET) == (int32_t) at
		&& plat_file_read(file, to, (int32_t) n) == (int32_t) n;
}

/* ENDGAME.DAT's chunk id called name (its first 8 bytes; NULL: the first of id): where what
 * follows the name starts, and its size. */
static int chunk(const char *id, const char *name, uint32_t *at, uint32_t *size)
{
	uint8_t head[16];
	uint32_t p = 12, end = 0;

	if (!read_at(0, head, 12) || memcmp(head, "FORM", 4) != 0)
		return 0;
	end = 8 + be32(head + 4);
	while (p + 8 <= end && read_at(p, head, 16)) {
		uint32_t sz = be32(head + 4);
		if (memcmp(head, id, 4) == 0) {
			if (name == NULL) {
				*at = p + 8;
				*size = sz;
				return 1;
			}
			if (strncmp((const char *) head + 8, name, 8) == 0) {
				*at = p + 16;
				*size = sz - 8;
				return 1;
			}
		}
		p += 8 + sz + (sz & 1);
	}
	return 0;
}

/* A chunk read whole into the room (fonts, the flames). */
static uint8_t *chunk_read(const char *id, const char *name)
{
	uint32_t at, size;
	uint8_t *p;

	if (!chunk(id, name, &at, &size) || (p = take(size)) == NULL || !read_at(at, p, size))
		return NULL;
	return p;
}

/* ---- a shape as the file has it, drawn by the CPU (the flames, the letters) ---- */

static const uint8_t *frame_of(const uint8_t *shape, int fr, int *right, int *left, int *above)
{
	if (shape == NULL)
		return NULL;
	uint32_t first = le32(shape + 4), frames = (first - 4) / 4;
	if (fr < 0 || (uint32_t) fr >= frames)
		return NULL;
	const uint8_t *f = shape + le32(shape + 4 + 4 * (uint32_t) fr);
	*right = (int16_t) le16(f);
	*left = (int16_t) le16(f + 2);
	*above = (int16_t) le16(f + 4);
	return f;
}

int e_raw_shape_reach(const uint8_t *shape, int fr, int16_t r[4])
{
	int right, left, above;
	const uint8_t *f = frame_of(shape, fr, &right, &left, &above);

	if (f == NULL)
		return 0;
	r[0] = (int16_t) right;
	r[1] = (int16_t) left;
	r[2] = (int16_t) above;
	r[3] = (int16_t) le16(f + 6);
	return 1;
}

void e_raw_shape_draw(struct ESurface *s, const uint8_t *shape, int fr, int x, int y)
{
	int right, left, above;
	const uint8_t *p = frame_of(shape, fr, &right, &left, &above);

	if (p == NULL)
		return;
	for (p += 8;;) {
		int len = le16(p);
		if (len == 0)
			break;
		int sx = x + (int16_t) le16(p + 2), sy = y + (int16_t) le16(p + 4), n = len >> 1;
		uint8_t *row = sy >= 0 && sy < s->h ? s->pixels + (int32_t) sy * s->pitch : NULL;
		p += 6;
#define PUT(c) do { uint8_t v_ = (c); if (row != NULL && sx >= 0 && sx < s->w) row[sx] = v_; sx++; } while (0)
		if (!(len & 1)) {
			if (row != NULL && sx >= 0 && sx + n <= s->w) {
				memcpy(row + sx, p, (size_t) n);    /* (all of it in: at once) */
				p += n;
			} else
				for (int i = 0; i < n; i++)
					PUT(*p++);
		} else
			while (n > 0) {
				int b = *p++, c = b >> 1;
				int in = row != NULL && sx >= 0 && sx + c <= s->w;
				if (b & 1) {
					uint8_t one = *p++;
					if (in) {
						memset(row + sx, one, (size_t) c);
						sx += c;
					} else
						for (int i = 0; i < c; i++)
							PUT(one);
				} else if (in) {
					memcpy(row + sx, p, (size_t) c);
					p += c;
					sx += c;
				} else
					for (int i = 0; i < c; i++)
						PUT(*p++);
				n -= c;
			}
#undef PUT
	}
}

/* ---- the text, as its TextWindow's print("%Y%J...", y, JUSTIFY_CENTER) with the font's spacing
 * set (-1, -1, 0): a space as wide as '-', a letter its right reach and one, a pixel less between
 * letters; drawn at the font's baseline (the top of 'A' down) ---- */

static int letter_width(const uint8_t *font, int c)
{
	int right, left, above;

	if (c == ' ')
		c = '-';
	return frame_of(font, c, &right, &left, &above) != NULL ? right + 1 : 0;
}

static void print_centred(struct ESurface *s, const uint8_t *font, const char *t, int y)
{
	int right, left, above, w = 0, n = 0;

	if (font == NULL || frame_of(font, 'A', &right, &left, &above) == NULL)
		return;
	int baseline = above + 1;
	for (const char *c = t; *c; c++, n++)
		w += letter_width(font, (uint8_t) *c);
	if (n)
		w -= n - 1;
	int x = (319 - w) / 2;
	for (const char *c = t; *c; c++) {
		if (*c != ' ')
			e_raw_shape_draw(s, font, (uint8_t) *c, x, y + baseline);
		x += letter_width(font, (uint8_t) *c) - 1;
	}
}

/* The lines of a part printed once into runs (where in the frame, how many, the bytes or the
 * one colour), so each frame of the film under them takes them at once (the CPU's spans, a
 * multiply a row, were 7 blanks a frame for the threat's six lines). */
struct Run {
	uint32_t off;               /* in the frame: y * pitch + x */
	const uint8_t *from;        /* the bytes; NULL: fill */
	uint16_t n;
	uint8_t fill;
};
static struct Run *runs;
static int nruns;

static void runs_of(const uint8_t *font, const char *const *lines, const int *ys, int n, int pitch)
{
	int right, left, above;

	nruns = 0;
	if (runs == NULL || font == NULL || frame_of(font, 'A', &right, &left, &above) == NULL)
		return;
	int baseline = above + 1;
	for (int l = 0; l < n; l++) {
		int w = 0, count = 0;
		for (const char *c = lines[l]; *c; c++, count++)
			w += letter_width(font, (uint8_t) *c);
		if (count)
			w -= count - 1;
		int x = (319 - w) / 2;
		for (const char *c = lines[l]; *c; c++) {
			const uint8_t *p = *c != ' ' ? frame_of(font, (uint8_t) *c, &right, &left, &above) : NULL;
			for (p = p != NULL ? p + 8 : NULL; p != NULL && le16(p) != 0;) {
				int len = le16(p), sx = x + (int16_t) le16(p + 2), sy = ys[l] + baseline + (int16_t) le16(p + 4);
				int k = len >> 1, ok = sy >= 0 && sy < 200;
				p += 6;
#define RUN(src, cnt, val) do { if (ok && sx >= 0 && sx + (cnt) <= 320 && nruns < RUNS_MOST) { \
	runs[nruns].off = (uint32_t) sy * (uint32_t) pitch + (uint32_t) sx; runs[nruns].from = (src); \
	runs[nruns].n = (uint16_t) (cnt); runs[nruns].fill = (val); nruns++; } sx += (cnt); } while (0)
				if (!(len & 1)) {
					RUN(p, k, 0);
					p += k;
				} else
					while (k > 0) {
						int b = *p++, cnt = b >> 1;
						if (b & 1) {
							RUN(NULL, cnt, *p);
							p++;
						} else {
							RUN(p, cnt, 0);
							p += cnt;
						}
						k -= cnt;
					}
#undef RUN
			}
			x += letter_width(font, (uint8_t) *c) - 1;
		}
	}
}

static void runs_put(struct ESurface *s)
{
	for (int i = 0; i < nruns; i++) {
		uint8_t *to = s->pixels + runs[i].off;
		int n = runs[i].n;
		const uint8_t *from = runs[i].from;
		if (from == NULL) {
			uint8_t v = runs[i].fill;
			while (n-- > 0)
				*to++ = v;
		} else
			while (n-- > 0)
				*to++ = *from++;
	}
}

/* ---- the films ---- */

struct Flic {
	uint32_t first, next;       /* its frames' place in the file; the next one's */
	int frames;
	const uint8_t *kept;        /* its first frame decoded, kept (in the frames' room), or NULL */
	uint32_t first_size;        /* that frame's bytes in the file */
	uint8_t *buf;               /* where a frame is read */
	uint32_t buf_most;
};

static int flic_load(struct Flic *f, const char *name)
{
	uint32_t at, size;
	uint8_t head[128];

	if (!chunk("FLIC", name, &at, &size) || !read_at(at, head, 128) || le16(head + 4) != 0xAF11)
		return 0;
	f->first = f->next = at + 128;
	f->frames = le16(head + 6);
	f->kept = NULL;
	f->buf = frame_buf;
	f->buf_most = FRAME_MOST;
	(void) size;
	return 1;
}

static int flic_next(struct Flic *f);
static void flic_rewind(struct Flic *f);

/* Its first frame decoded and kept, its loops then not decoding it again (the third film's: its
 * ring frame does not give it back, and its runs took 20 blanks on the 68000); the others read
 * after it, when they fit. */
static int flic_keep_first(struct Flic *f)
{
	flic_rewind(f);
	if (!flic_next(f))
		return 0;
	f->first_size = f->next - f->first;
	memcpy(frame_buf, bitmap, SCREEN_BYTES);
	f->kept = frame_buf;
	f->buf = frame_buf + SCREEN_BYTES;
	f->buf_most = FRAME_MOST - SCREEN_BYTES;
	return 1;
}

static void flic_rewind(struct Flic *f)
{
	f->next = f->first;
}

/* (short runs by hand: the library's calls cost more than they move, a run a few bytes) */
static inline void copy_n(uint8_t *to, const uint8_t *from, int n)
{
	if (n > 24)
		memcpy(to, from, (size_t) n);
	else
		while (n-- > 0)
			*to++ = *from++;
}

static inline void fill_n(uint8_t *to, uint8_t v, int n)
{
	if (n > 24)
		memset(to, v, (size_t) n);
	else
		while (n-- > 0)
			*to++ = v;
}

/* The next frame read and decoded into the bitmap and the palette: 0 when there is none. */
static int flic_next(struct Flic *f)
{
	uint8_t head[16];
	const uint8_t *c;

	if (f->kept != NULL && f->next == f->first) {
		memcpy(bitmap, f->kept, SCREEN_BYTES);  /* (the same picture, its palette as it was) */
		f->next += f->first_size;
		return 1;
	}
	if (!read_at(f->next, head, 16) || le16(head + 4) != 0xF1FA)
		return 0;
	uint32_t size = le32(head), chunks = le16(head + 6);
	if (size < 16 || size - 16 > f->buf_most || !read_at(f->next + 16, f->buf, size - 16))
		return 0;
	c = f->buf;
	f->next += size;
	const uint8_t *end = c + size - 16;
	for (uint32_t k = 0; k < chunks && c + 6 <= end; k++) {
		uint32_t cs = le32(c);
		const uint8_t *d = c + 6;
		switch (le16(c + 4)) {
		case 11: {              /* the palette: packets of a skip, a count (0: 256), the colours */
			int packets = le16(d), at = 0;
			d += 2;
			while (packets-- > 0) {
				at += *d++;
				int n = *d++;
				if (n == 0)
					n = 256;
				for (int i = 0; i < n && at < 256; i++, at++) {
					pal[at * 3] = d[0] & 63;
					pal[at * 3 + 1] = d[1] & 63;
					pal[at * 3 + 2] = d[2] & 63;
					d += 3;
				}
			}
			break;
		}
		case 12: {              /* the lines changed: the first, how many; each its packets of a
		                         * skip and a count (above 0: copied; below: one repeated) */
			int y = le16(d), lines = le16(d + 2);
			d += 4;
			for (; lines > 0 && y < 200; lines--, y++) {
				uint8_t *row = bitmap + y * 320;
				int packets = *d++, x = 0;
				while (packets-- > 0) {
					x += *d++;
					int n = (int8_t) *d++;
					if (n > 0) {
						if (x + n > 320)
							n = 320 - x;
						copy_n(row + x, d, n);
						d += n;
						x += n;
					} else if (n < 0) {
						n = -n;
						if (x + n > 320)
							n = 320 - x;
						fill_n(row + x, *d++, n);
						x += n;
					}
				}
			}
			break;
		}
		case 13:                /* black */
			memset(bitmap, 0, SCREEN_BYTES);
			break;
		case 15:                /* the whole picture by runs (above 0: one repeated; below: copied) */
			for (int y = 0; y < 200; y++) {
				uint8_t *row = bitmap + y * 320;
				int x = 0;
				d++;            /* (its packets' count: the runs go on to the line's end) */
				while (x < 320) {
					int n = (int8_t) *d++;
					if (n > 0) {
						fill_n(row + x, *d++, x + n > 320 ? 320 - x : n);
						x += n;
					} else if (n < 0) {
						n = -n;
						copy_n(row + x, d, x + n > 320 ? 320 - x : n);
						d += n;
						x += n;
					} else
						break;
				}
			}
			break;
		case 16:
			memcpy(bitmap, d, SCREEN_BYTES);
			break;
		}
		c += cs;
	}
	return 1;
}

/* The bitmap into the next frame (the flames over it, frame shape, when not 0; the text runs
 * made last over all, when text). */
static struct ESurface *frame_with(int shape, int text)
{
	struct ESurface *s = eb_frame_next();

	eb_copy(s, 0, 0, &pic, 0, 0, 320, 200);
	eb_finish();
	if (shape)
		e_raw_shape_draw(s, flames, shape, 0, 0);
	if (text)
		runs_put(s);
	return s;
}

/* The runs made for one line at 175 (his cries), the frames' pitch. */
static void runs_line(const uint8_t *font, const char *line)
{
	static const int at[1] = { 175 };
	const char *const lines[1] = { line };

	runs_of(font, lines, at, 1, eb_frame_next()->pitch);
}

/* ---- the palette: the original's fades, each component a step at a time so that all arrive
 * together (its StepPaletteComponents); batch entries a retrace (blank) ---- */

static void fade(const uint8_t *to, int batch)
{
	int largest = 0;

	for (int i = 0; i < 768; i++) {
		int d = shown[i] - to[i];
		dir[i] = (int8_t) (d < 0 ? 1 : -1);
		delta[i] = (uint8_t) (d < 0 ? -d : d);
		if (delta[i] > largest)
			largest = delta[i];
	}
	for (int i = 0; i < 768; i++)
		err[i] = (uint8_t) (largest / 2);
	memcpy(next, shown, 768);
	for (int steps = largest; steps > 0; steps--) {
		for (int i = 0; i < 768; i++) {
			err[i] = (uint8_t) (err[i] + delta[i]);
			if (err[i] > largest) {
				err[i] = (uint8_t) (err[i] - largest);
				next[i] = (uint8_t) (next[i] + dir[i]);
			}
		}
		/* written batch parts, a blank each */
		int size = 256 / batch + (256 % batch != 0);
		for (int at = 0; at < 256; at += size) {
			int n = at + size > 256 ? 256 - at : size;
			memcpy(shown + at * 3, next + at * 3, (size_t) n * 3);
			fagain(shown, 1);
		}
	}
}

/* A page of lines (y each) on black in font, faded in from black with the palette p. */
static void page(const uint8_t *font, const char *const *lines, const int *ys, int n, const uint8_t *p, int batch)
{
	struct ESurface *s = eb_frame_next();

	eb_clear(s, 0, 0, 320, 200);
	eb_finish();
	for (int i = 0; i < n; i++)
		print_centred(s, font, lines[i], ys[i]);
	memset(shown, 0, 768);
	fshow(shown, 1);
	fade(p, batch);
}

/* ticks blanks, or till a key: 1 when one was pressed */
static int wait_or_key(uint32_t ticks)
{
	for (uint32_t t = 0; t < ticks; t++)
		if (fagain(shown, 1))
			return 1;
	return 0;
}

static void hold(uint32_t ticks)
{
	for (uint32_t t = 0; t < ticks; t++)
		fagain(shown, 1);
}

int e_ending_run(int days)
{
	struct Flic flic;

	/* the speech where it is read as it is (first read in, through the spare room: before it is
	 * taken), the score (ENDSCORE.XMI's AdLib songs: MUSIC.FLX's 70, 71) */
	eb_ending_memory(1);
	int speech = e_ending_lines();
	/* (AIL's XMIDI volumes a third of the menu's songs' at the same gain: the game's songs' gain,
	 * the score then under the speech) */
	eb_music_gain(E_MUSIC_GAIN);
	room = e_spare_room(&room_size);
	room_used = 0;
	file = e_open_static("ENDGAME.DAT");
	if (file < 0)
		return -1;
	bitmap = take(SCREEN_BYTES);
	frame_buf = take(FRAME_MOST);
	runs = take(RUNS_MOST * sizeof *runs);
	uint8_t *work = take(8 * 768 + 200 * 4);
	if (work == NULL)
		return -1;
	memset(work, 0, 8 * 768);
	pal = work, shown = work + 768, black = work + 2 * 768, err = work + 3 * 768;
	delta = work + 4 * 768, next = work + 5 * 768, last_pal = work + 6 * 768;
	dir = (int8_t *) (work + 7 * 768);
	pic.rows = work + 8 * 768;
	flames = chunk_read("SHAP", NULL);
	static const char *const names[4] = { "font1", "font2", "font3", "font4" };
	for (int k = 0; k < 4; k++)
		fonts[k] = chunk_read("FONT", names[k]);
	if (bitmap == NULL || frame_buf == NULL || flames == NULL || runs == NULL) {
		plat_file_close(file);
		return -1;
	}
	pic.pixels = bitmap;
	pic.pitch = pic.w = 320;
	pic.h = 200;
	e_surface_rows(&pic);
	memset(bitmap, 0, SCREEN_BYTES);

	/* The Guardian at the Gate: the first frame held, then the film; his cry (printed without
	 * the speech) */
	if (flic_load(&flic, "flic1")) {
		e_music_song(E_SONG_SCORE);
		for (int i = 0; i < LEAD_IN_FRAMES; i++) {
			/* (the original's rewinds and decodes the first frame each time: the same picture,
			 * the flames drawn over it in the frame; decoded once here, not read 171 times) */
			if (i == 0) {
				flic_rewind(&flic);
				flic_next(&flic);
			}
			frame_with(i < SHAPE_CYCLE ? i : i % SHAPE_CYCLE, 0);
			memcpy(shown, pal, 768);
			fshow(shown, FRAME_TICKS);
		}
		flic_rewind(&flic);
		int say_no = 0;
		runs_line(fonts[1], "No!  You must not!");
		for (int i = 0; i < flic.frames; i++) {
			if (i == NO_FRAME && !(speech && e_ending_say(0)))
				say_no = 1;
			flic_next(&flic);
			frame_with(i < SHAPE_CYCLE ? i : i % SHAPE_CYCLE, say_no);
			memcpy(shown, pal, 768);
			fshow(shown, FRAME_TICKS);
		}
	}
	/* The Gate destroyed: his curse (printed without the speech), the flames after DAMN_FRAME;
	 * with it, the flames on over the last frame till he is done */
	if (flic_load(&flic, "flic2")) {
		int said = speech && e_ending_say(1);
		e_music_song(E_SONG_SCORE + 1);
		runs_line(fonts[1], "Damn you Avatar!  Damn you!");
		for (int i = 0; i < flic.frames; i++) {
			flic_next(&flic);
			frame_with(i > DAMN_FRAME ? i % SHAPE_CYCLE : 0, !said);
			memcpy(shown, pal, 768);
			fshow(shown, FRAME_TICKS);
		}
		if (said)
			while (e_ending_saying())
				for (int i = 0; i < SHAPE_CYCLE; i++) {
					frame_with(i % SHAPE_CYCLE, 0);
					fshow(shown, FRAME_TICKS);
				}
		else
			hold(120);
		memcpy(last_pal, pal, 768);
		fade(black, FADE_SPEED);
		hold(SCENE_DELAY);
		static const char *const gate[1] = { "The Black Gate is destroyed." };
		static const char *const stopped[1] = { "The Guardian has been stopped." };
		static const int at80[1] = { 80 };
		page(fonts[0], gate, at80, 1, last_pal, 2);
		hold(100);
		fade(black, 2);
		page(fonts[0], stopped, at80, 1, last_pal, 2);
		hold(100);
		fade(black, 2);
	}
	/* The Guardian's parting threat (printed), then the epilogue */
	if (flic_load(&flic, "flic3")) {
		if (!flic_keep_first(&flic)) {
			flic_rewind(&flic);
			flic_next(&flic);
		}
		frame_with(0, 0);
		memset(shown, 0, 768);
		fshow(shown, 1);
		memcpy(last_pal, pal, 768);
		fade(last_pal, FADE_SPEED);
		static const char *const threat[6] = {
			"Avatar!  You think you have won?", "Think again!  You are unable to",
			"leave Britannia, whereas I am free", "to enter other worlds!  Hmmm...",
			"Perhaps your puny Earth shall be", "my NEXT target!",
		};
		static const int ty[6] = { 40, 55, 70, 85, 100, 115 };
		runs_of(fonts[2], threat, ty, 6, eb_frame_next()->pitch);
		int said = 0;
		for (int part = 0; part < 2; part++) {
			/* whole turns of the film till the time is up: first quiet, then his words (said,
			 * till he is done; else printed, 1200 ticks), and till the score has ended */
			/* (its hold a timer: the time gone, not the frames) */
			uint32_t most = part == 0 ? SCENE_DELAY + 100 : 1200, from = eb_blanks();
			if (part == 1 && speech)
				said = e_ending_say(2), most = 0;
			while (part == 0 ? eb_blanks() - from < most
				: (said ? e_ending_saying() : eb_blanks() - from < most) || !e_music_song_over()) {
				for (int i = 0; i < flic.frames; i++) {
					flic_next(&flic);
					frame_with(0, part == 1 && !said);
					memcpy(shown, pal, 768);
					fshow(shown, FRAME_TICKS);
				}
				flic_rewind(&flic);
			}
		}
		memcpy(last_pal, pal, 768);
		fade(black, FADE_SPEED);
		static const char *const p1[9] = {
			"In the months following the climactic", "battle at The Black Gate, Britannia",
			"is set upon the long road to recovery", "from its various plights.",
			"Upon your return to Britain,", "Lord British decreed that", "The Fellowship be outlawed,",
			"and all of the branches were", "soon destroyed.",
		};
		static const int y1[9] = { 25, 40, 55, 70, 100, 115, 130, 145, 160 };
		static const char *const p2[6] = {
			"The frustration you feel at having been", "stranded in Britannia is somewhat",
			"alleviated by the satisfaction that you", "solved the gruesome murders committed",
			"by The Fellowship and even avenged the", "death of Spark's father.",
		};
		static const char *const p3[6] = {
			"And although you are, at the moment, ", "helpless to do anything about",
			"The Guardian's final threat,", "another thought nags at you...",
			"what became of Batlin, the fiend", "who got away?",
		};
		static const int y2[6] = { 55, 70, 85, 100, 115, 130 };
		static const char *const p4[4] = {
			"That is another story...", "one that will take you", "to a place called", "The Serpent Isle...",
		};
		static const int y4[4] = { 70, 85, 100, 115 };
		const char *const *pages[4] = { p1, p2, p3, p4 };
		const int *ys[4] = { y1, y2, y2, y4 };
		static const int counts[4] = { 9, 6, 6, 4 };
		for (int k = 0; k < 4; k++) {
			page(fonts[3], pages[k], ys[k], counts[k], last_pal, FADE_SPEED);
			wait_or_key(PAGE_TICKS);
			fade(black, FADE_SPEED);
		}
		/* how long it took (the game's days: years of 364, months of 28) */
		if (days >= 0) {
			static char took[64];
			int year = days / 364, month = days % 364 / 28, day = days % 364 % 28, comma = 0;
			took[0] = 0;
			if (year) {
				snprintf(took, sizeof took, "%d year%s", year, year > 1 ? "s" : "");
				comma = 1;
			}
			if (month) {
				size_t l = strlen(took);
				snprintf(took + l, sizeof took - l, "%s%d month%s", comma ? ", " : "", month, month > 1 ? "s" : "");
				comma = 1;
			}
			if (day) {
				size_t l = strlen(took);
				snprintf(took + l, sizeof took - l, "%s%d day%s.", comma ? ", & " : "", day, day > 1 ? "s" : "");
			}
			const char *const done[7] = {
				"Congratulations!", "You have completed Ultima VII in", took, "Please write Lord British,",
				"in care of Origin Systems Inc.,", "telling him of your", "accomplishment!",
			};
			static const int yd[7] = { 40, 55, 70, 85, 100, 115, 130 };
			page(fonts[3], done, yd, 7, last_pal, FADE_SPEED);
			while (!wait_or_key(36000))
				;
			fade(black, FADE_SPEED);
		}
	}
	plat_file_close(file);
	file = -1;
	e_music_song(E_MUSIC_NONE);
	eb_ending_memory(0);
	return 0;
}

/* ---- ENGINE/ENDING.DAT: the ending asked for (the original's exit to ENDGAME.EXE, its
 * ENDSTATS.DAT the game's date), then seen (its ENDGAME.FLG): a byte (E_ENDING_), the days ---- */

int e_ending_state(int *days)
{
	uint8_t b[3] = { 0, 0, 0 };

	if (e_save_open("ENDING.DAT", 0)) {
		if (!e_save_io(b, 3))
			b[0] = 0;
		e_save_close();
	}
	if (days != NULL)
		*days = b[1] | b[2] << 8;
	return b[0];
}

void e_ending_set(int state, int days)
{
	uint8_t b[3] = { (uint8_t) state, (uint8_t) days, (uint8_t) (days >> 8) };

	if (e_save_open("ENDING.DAT", 1)) {
		e_save_io(b, 3);
		e_save_close();
	}
}

/* A flag kept in ENGINE/name (a byte): the quotes opened by the credits seen (the original's
 * QUOTES.FLG). */
int e_save_flag_get(const char *name)
{
	uint8_t b = 0;

	if (e_save_open(name, 0)) {
		if (!e_save_io(&b, 1))
			b = 0;
		e_save_close();
	}
	return b;
}

void e_save_flag(const char *name, int value)
{
	uint8_t b = (uint8_t) value;

	if (e_save_open(name, 1)) {
		e_save_io(&b, 1);
		e_save_close();
	}
}
