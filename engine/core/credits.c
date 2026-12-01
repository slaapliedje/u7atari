/* The main menu's other screens (the original's MAINMENU: credits.c): the credits and the quotes
 * scrolling up (MAINSHP.FLX's texts 14 and 16, its pictures 20, its font 9), the butterfly after
 * the quotes (ENGINE/ENDSHAPE.FLX's 14 flying the original's path, then the bolt: SPRITES.VGA's
 * 1), and "The End" when the game is lost (text 21). On palette 6 of INTROPAL.DAT (the butterfly
 * 4, its flash 7), faded as the original's FadingPalette, over its 60 ticks, a key ending a fade
 * at once. The scrolls move a line a pixel each 7 ticks (its StepTicks); each line of the texts
 * may begin with \C, \L, \R (centred on x 159, from it, to it; kept for the lines after) or \Pn
 * (picture n), hold a second part after '|', #n for character n, ## for '#', #S marking it: a
 * marked quote turns "oink! oink!" as it passes the middle, sliding right.
 *
 * Their songs the menu's (INTROADM.DAT's 4 the credits, 5 the quotes, 0 the butterfly: MUSIC.FLX's
 * 64 on), faded out as the original's fadeOut; the speech U7SPEECH.SPC's 30 (the credits' end) and
 * 21 (the butterfly's, "The End"'s), from ENGINE/ENDING.FLX. In the spare room (before the world).
 * Not yet: the bolt's thunder. */

#include <string.h>

#include "engine.h"

#define CENTRE_X 159
#define LINES 21                /* the original's ScrollLines, reused as they go off the top */
#define SPACING 10
#define STEP_TICKS 7
#define FADE_TICKS 60
#define END_PAUSE 960
#define TEXT_MOST 64
#define TEXT_ROOM 8192

enum { ALIGN_LEFT, ALIGN_CENTRE, ALIGN_RIGHT };

static uint8_t *room;
static uint32_t room_size, room_used;
static struct EPicture font;
static const uint8_t *font_room;
static uint8_t *images;                 /* MAINSHP's 20, as the file has it */
static char *text;                      /* the text read, its lines ended */
#define LINES_READ 300
static char **line_at;
static int line_count;
static int descent, line_height, font_above;
/* The scroll's tape: the lines drawn into it once each (as they are set), its rows a circle;
 * each frame its 200 rows from origin copied by the backend (the 68000's 700 letters a frame were
 * 10 blanks, not the original's 7) */
#define TAPE_H 512
static struct ESurface tape;
static int origin;
static uint8_t *base, *shown, *red, *black, *flash, *from;     /* (768 each, in the room) */
static int key;

/* ---- the lines: two parts each (a line's text after '|' the second), as its ScrollLine ---- */

struct Part {
	char text[TEXT_MOST];
	uint8_t align, image, marked, shown;
	int8_t frame;
	int16_t width, image_height, dx;
};
struct Line {
	struct Part part[2];
	int16_t y;
};
static struct Line *lines;

static void fill(uint8_t *rgb, int r, int g, int b);

/* ---- the song (fed each blank shown; faded out over so many) and the speech ---- */

static int fade_left, fade_total;

static void blank_gone(void)
{
	e_music_service();
	if (fade_left > 0) {
		eb_music_gain(E_MUSIC_GAIN_INTRO * --fade_left / fade_total);
		if (fade_left == 0) {
			e_music_song(E_MUSIC_NONE);
			eb_music_gain(E_MUSIC_GAIN_INTRO);
		}
	}
}

static int fshow(const uint8_t *rgb, int ticks)
{
	blank_gone();
	return eb_frame_show(rgb, ticks);
}

static int fagain(const uint8_t *rgb, int ticks)
{
	blank_gone();
	return eb_frame_again(rgb, ticks);
}

static void song(int n)
{
	fade_left = 0;
	eb_music_gain(E_MUSIC_GAIN_INTRO);
	e_music_song(E_SONG_MENU + n);
}

/* Its fadeOut: over ticks (0: at once), going on while the screen does. */
static void song_fade(int ticks)
{
	if (ticks <= 0) {
		fade_left = 0;
		e_music_song(E_MUSIC_NONE);
		return;
	}
	fade_left = fade_total = ticks;
}

/* U7SPEECH.SPC's n (its 21, 30) started (the ending's speech's banks shown meanwhile): 1 when it
 * plays; speech_done shows the banks as they were again. */
static int speaking;

static int say(int spc)
{
	eb_ending_memory(1);
	speaking = e_ending_lines() && e_ending_say(spc == 21 ? 3 : 4);
	if (!speaking)
		eb_ending_memory(0);
	return speaking;
}

static void speech_done(void)
{
	if (speaking)
		eb_ending_memory(0);
	speaking = 0;
}

static void *take(uint32_t n)
{
	n = (n + 7) & ~7u;
	if (room == NULL || room_used + n > room_size)
		return NULL;
	void *p = room + room_used;
	room_used += n;
	return p;
}

/* The font (converted: the backend draws it) and the pictures (as they are), and the palette. */
static int open_room(int palette)
{
	eb_ending_memory(1);        /* (the speech read in, through the spare room, before it is taken) */
	eb_ending_memory(0);
	room = e_spare_room(&room_size);
	room_used = 0;
	tape.pixels = tape.rows = NULL;
	uint8_t *w = take(6 * 768);
	lines = take(LINES * sizeof *lines);
	line_at = take(LINES_READ * sizeof *line_at);
	if (w == NULL || lines == NULL || line_at == NULL)
		return 0;
	base = w, shown = w + 768, red = w + 2 * 768, black = w + 3 * 768, flash = w + 4 * 768, from = w + 5 * 768;
	fill(red, 63, 0, 0);
	fill(black, 0, 0, 0);
	if (!e_picture_load("STATIC", "MAINSHP.FLX", 9, room + room_used, room_size - room_used, &font))
		return 0;
	font_room = room;
	for (int k = 0; k < font.parts; k++)
		font.at[k] += room_used;
	room_used = (e_picture_used(room, &font) + 7) & ~7u;
	if (!e_palette_read("STATIC", "INTROPAL.DAT", palette, base))
		return 0;
	base[255 * 3] = base[255 * 3 + 1] = base[255 * 3 + 2] = 0;      /* E_BLACK */
	/* the font's reach below its baseline and its height over all its letters */
	int16_t r[4];
	int above = 0, below = 0;
	for (int c = 0; c < 256; c++)
		if (e_picture_reach(font_room, &font, c, r)) {
			if (r[2] > above)
				above = r[2];
			if (r[3] > below)
				below = r[3];
		}
	descent = below;
	font_above = above;
	line_height = above + below;
	return 1;
}

static int read_text(int entry)
{
	text = take(TEXT_ROOM);
	if (text == NULL)
		return 0;
	int32_t n = e_flex_read("STATIC", "MAINSHP.FLX", entry, (uint8_t *) text, TEXT_ROOM - 1);
	if (n <= 0)
		return 0;
	text[n] = 0;
	/* (as its TextFile: a CR LF pair ends a line) */
	line_count = 0;
	char *p = text, *line = text;
	for (int32_t left = n; left > 0 && line_count < LINES_READ; left--, p++)
		if (*p == '\r' || *p == '\n') {
			*p = 0;
			line_at[line_count++] = line;
			if (left > 1 && (p[1] == '\r' || p[1] == '\n'))
				p++, left--;
			line = p + 1;
		}
	return 1;
}


static int text_width(const char *s)
{
	int16_t r[4];
	int w = 0;

	for (; *s; s++)
		if (e_picture_reach(font_room, &font, (uint8_t) *s, r))
			w += r[0] + r[1] + 1 + 1;   /* (its spacing 1) */
	return w;
}

/* The part's text set from s (n characters, -1 all): its command, then the label (as CopyLabel). */
static void part_set(struct Part *p, const char *s, int n)
{
	if (n < 0)
		n = (int) strlen(s);
	p->image = 0;
	p->shown = 1;
	if (n >= 2 && s[0] == '\\') {
		switch (s[1]) {
		case 'C': case 'c': p->align = ALIGN_CENTRE; break;
		case 'L': case 'l': p->align = ALIGN_LEFT; break;
		case 'R': case 'r': p->align = ALIGN_RIGHT; break;
		case 'P': case 'p':
			p->frame = (int8_t) (n >= 3 ? s[2] - '0' : 0);
			p->image = 1;
			p->align = ALIGN_CENTRE;
			s++, n--;
			break;
		}
		s += 2;
		n -= 2;
	}
	int k = 0, escaped = 0;
	for (int i = 0; i < n && s[i] && k < TEXT_MOST - 1; i++) {
		char c = s[i];
		if (escaped) {
			escaped = 0;
			if (c == 'S' || c == 's') {
				p->marked = 1;
				continue;
			}
			if (c != '#')
				c = (char) (c - '0');
		} else if (c == '#') {
			escaped = 1;
			continue;
		}
		p->text[k++] = c;
	}
	p->text[k] = 0;
	int16_t r[4];
	if (p->image && e_raw_shape_reach(images, p->frame, r)) {
		p->width = (int16_t) (r[0] + r[1] + 1);
		p->image_height = (int16_t) (r[2] + r[3] + 1);
	} else {
		p->image = 0;
		p->width = (int16_t) text_width(p->text);
		p->image_height = (int16_t) line_height;
	}
}

static void line_set(struct Line *l, const char *s)
{
	const char *bar = strchr(s, '|');

	if (bar != NULL) {
		part_set(&l->part[1], bar + 1, -1);
		part_set(&l->part[0], s, (int) (bar - s));
	} else {
		l->part[1].shown = 0;
		part_set(&l->part[0], s, -1);
	}
}

static int part_above_top(const struct Part *p, int y)
{
	return p->image ? y + p->image_height < 0 : y + descent < 0;
}

static int part_above_middle(const struct Part *p, int y)
{
	return p->image ? y + p->image_height < 100 : y + descent < 100;
}

static int above_top(const struct Line *l)
{
	return part_above_top(&l->part[0], l->y) && part_above_top(&l->part[1], l->y);
}

static int above_middle(const struct Line *l)
{
	return part_above_middle(&l->part[0], l->y) && part_above_middle(&l->part[1], l->y);
}

static void draw_text(struct ESurface *f, int x, int y, const char *s)
{
	int16_t r[4];
	int w = 0;

	if (y < -40 || y > 240)
		return;
	for (; *s; s++) {
		if (!e_picture_reach(font_room, &font, (uint8_t) *s, r))
			continue;
		e_picture_draw(f, font_room, &font, (uint8_t) *s, (int16_t) (x + w + r[1]), (int16_t) y);
		w += r[0] + r[1] + 1 + 1;
	}
}

/* Each shown part drawn as its TextSprite: from the left its align gives on x 159 (and its own
 * slide), a picture with its top left there. */
static void paint(int n)
{
	struct ESurface *f = eb_frame_next();
	int raw = 0;

	eb_clear(f, 0, 0, E_VIEW_W, E_VIEW_H);
	for (int i = 0; i < n; i++)
		for (int k = 0; k < 2; k++) {
			const struct Part *p = &lines[i].part[k];
			if (!p->shown || (k == 1 && !lines[i].part[1].shown))
				continue;
			int x = CENTRE_X + p->dx;
			int left = p->align == ALIGN_CENTRE ? x - (p->width >> 1) : p->align == ALIGN_RIGHT ? x - p->width : x;
			if (p->image) {
				if (lines[i].y < 200 && lines[i].y + p->image_height >= 0) {
					if (!raw)
						eb_finish();
					raw = 1;
					e_raw_shape_draw(f, images, p->frame, left, lines[i].y);
				}
			} else
				draw_text(f, left, lines[i].y, p->text);
		}
	eb_finish();
	if (fshow(shown, 1))
		key = 1;
}

/* A blank gone with nothing new drawn (the palette as it is): 1 on a key. */
static int idle(void)
{
	if (fagain(shown, 1))
		key = 1;
	return key;
}

/* The palette faded from what is shown to rgb over the original's ticks (a key: there at once). */
static void fade_to(const uint8_t *rgb)
{
	memcpy(from, shown, 768);
	for (int t = 1; t <= FADE_TICKS && !key; t++) {
		for (int i = 0; i < 768; i++)
			shown[i] = (uint8_t) (from[i] + (rgb[i] - from[i]) * t / FADE_TICKS);
		idle();
	}
	memcpy(shown, rgb, 768);
	fagain(shown, 1);
}

static void fill(uint8_t *rgb, int r, int g, int b)
{
	for (int i = 0; i < 256; i++) {
		rgb[i * 3] = (uint8_t) r;
		rgb[i * 3 + 1] = (uint8_t) g;
		rgb[i * 3 + 2] = (uint8_t) b;
	}
}

static void tape_clear(int from, int n)
{
	from = ((from % TAPE_H) + TAPE_H) % TAPE_H;
	while (n > 0) {
		int k = from + n > TAPE_H ? TAPE_H - from : n;
		eb_clear(&tape, 0, (int16_t) from, 320, (int16_t) k);
		n -= k;
		from = 0;
	}
}

/* Line i drawn into the tape where it is, across the circle's seam (over what is there, as the
 * original draws its lines in turn: the rows were cleared as they went off the top; redrawn, its
 * band cleared first). */
static void tape_line(int i, int again)
{
	static const int16_t clip[4] = { 0, 0, 319, TAPE_H - 1 };
	const struct Line *l = &lines[i];
	int top = -font_above, bottom = descent;

	for (int k = 0; k < 2; k++)
		if (l->part[k].shown && l->part[k].image) {
			top = top < 0 ? top : 0;
			bottom = bottom > l->part[k].image_height - 1 ? bottom : l->part[k].image_height - 1;
		}
	int ty = ((origin + l->y) % TAPE_H + TAPE_H) % TAPE_H;
	if (again)
		tape_clear(ty + top, bottom - top + 1);
	eb_finish();
	for (int pass = -1; pass <= 1; pass++) {
		int y = ty + pass * TAPE_H;
		if (y + bottom < 0 || y + top >= TAPE_H)
			continue;
		for (int k = 0; k < 2; k++) {
			const struct Part *p = &l->part[k];
			if (!p->shown)
				continue;
			int x = CENTRE_X + p->dx;
			int left = p->align == ALIGN_CENTRE ? x - (p->width >> 1) : p->align == ALIGN_RIGHT ? x - p->width : x;
			if (p->image) {
				eb_finish();
				e_raw_shape_draw(&tape, images, p->frame, left, y);
			} else {
				int16_t r[4];
				int w = 0;
				for (const char *c = p->text; *c; c++) {
					if (!e_picture_reach(font_room, &font, (uint8_t) *c, r))
						continue;
					e_picture_draw_clip(&tape, font_room, &font, (uint8_t) *c, (int16_t) (left + w + r[1]),
						(int16_t) y, clip);
					w += r[0] + r[1] + 1 + 1;
				}
			}
		}
	}
	eb_finish();
}

/* The tape's window shown: its rows from origin (one copy, or two across the seam). */
static void tape_paint(void)
{
	struct ESurface *f = eb_frame_next();
	int k = origin + 200 > TAPE_H ? TAPE_H - origin : 200;

	eb_copy(f, 0, 0, &tape, 0, (int16_t) origin, 320, (int16_t) k);
	if (k < 200)
		eb_copy(f, 0, (int16_t) k, &tape, 0, 0, 320, (int16_t) (200 - k));
	eb_finish();
	if (fshow(shown, 1))
		key = 1;
}

/* A step: every line up a pixel (the tape's origin on; the row left above cleared). */
static void tape_step(int n)
{
	for (int i = 0; i < n; i++)
		if (!above_top(&lines[i]))
			lines[i].y--;
	tape_clear(origin, 1);
	origin = (origin + 1) % TAPE_H;
}

/* ---- the credits and the quotes: the lines up a pixel each STEP_TICKS, each taking the next
 * line of the text as it goes off the top, after the lowest (or at 200 once that is above the
 * middle); then the last up to above the middle ---- */

static int scroll(int entry, int quotes)
{
	int next = 0, top = 0, bottom = LINES - 1, oinks = 0, acc = 0, n = 0;

	if (!read_text(entry))
		return -1;
	if (tape.pixels == NULL || tape.rows == NULL) {
		tape.pixels = take(320 * TAPE_H);
		tape.rows = take(TAPE_H * 4);
		if (tape.pixels == NULL || tape.rows == NULL)
			return -1;
		tape.pitch = tape.w = 320;
		tape.h = TAPE_H;
		e_surface_rows(&tape);
	}
	origin = 0;
	tape_clear(0, TAPE_H);
	memset(lines, 0, LINES * sizeof *lines);
	for (int i = 0, y = 200; i < LINES && next < line_count; i++, n++) {
		lines[i].part[0].align = lines[i].part[1].align = ALIGN_CENTRE;
		lines[i].y = (int16_t) (quotes ? 200 + i * SPACING : y);
		line_set(&lines[i], line_at[next++]);
		y += lines[i].part[0].image ? lines[i].part[0].image_height : SPACING;
		tape_line(i, 0);
	}
	memcpy(shown, base, 768);
	key = 0;
	song(quotes ? 5 : 4);
	tape_paint();
	int done = 0, ran_out = 0;
	while (!done && !key) {
		int moved = 0;
		if (++acc > STEP_TICKS) {
			for (; acc > STEP_TICKS && !ran_out; acc -= STEP_TICKS) {
				moved = 1;
				if (above_top(&lines[top])) {
					lines[top].part[0].marked = lines[top].part[1].marked = 0;
					if (next >= line_count) {
						ran_out = 1;
						break;
					}
					const struct Line *last = &lines[bottom];
					if (!above_middle(last))
						lines[top].y = (int16_t) (last->y + (quotes || !last->part[0].image ? SPACING
							: last->part[0].image_height));
					else
						lines[top].y = 200;
					lines[top].part[0].dx = lines[top].part[1].dx = 0;
					line_set(&lines[top], line_at[next++]);
					tape_line(top, 0);
					if (++top >= LINES)
						top = 0;
					if (++bottom >= LINES)
						bottom = 0;
				}
				tape_step(n);
				for (int i = 0; i < n; i++)
					if (!above_top(&lines[i])) {
						struct Part *p = &lines[i].part[0];
						if (quotes && p->marked && part_above_middle(p, lines[i].y)) {
							part_set(p, oinks++ % 5 == 0 ? "\\LOINK! OINK!" : "\\Loink! oink!", -1);
							p->dx += 2;
							tape_line(i, 1);
						}
					}
			}
			if (ran_out)
				done = 1;
		}
		if (moved)
			tape_paint();
		else
			idle();
	}
	int seen = ran_out && !key;
	if (seen) {
		/* the last line up to above the middle */
		while (!above_middle(&lines[bottom]) && !key) {
			if (++acc > STEP_TICKS) {
				for (; acc > STEP_TICKS; acc -= STEP_TICKS)
					tape_step(n);
				tape_paint();
			} else
				idle();
		}
		/* the credits' last words; the song to its end (a key: on) */
		if (!quotes)
			say(30);
		while (!key && (!e_music_song_over() || (speaking && e_ending_saying())))
			idle();
	}
	song_fade(120);
	if (speaking) {
		e_ending_hush();       /* (its SpeechCard.stop) */
		speech_done();
	}
	key = 0;
	return seen;
}

int e_credits_run(void)
{
	if (!open_room(6))
		return -1;
	int16_t r[4];
	uint32_t size = 0;
	if ((images = take(36 * 1024)) == NULL
		|| (int32_t) (size = (uint32_t) e_flex_read("STATIC", "MAINSHP.FLX", 20, images, 36 * 1024)) <= 0
		|| !e_raw_shape_reach(images, 0, r))
		return -1;
	int seen = scroll(14, 0);
	if (seen > 0)
		e_save_flag("QUOTES.DAT", 1);    /* (seen to its end: the quotes in the menu) */
	fade_to(red);
	key = 0;
	fade_to(black);
	key = 0;
	return seen;
}

/* ---- the butterfly after the quotes ---- */

static const int16_t flight_x[96] = {
	6, 18, 30, 41, 52, 62, 70, 78, 86, 95, 104, 113, 122, 132, 139, 146, 151, 155, 157, 158, 157, 155, 151, 146,
	139, 132, 124, 116, 108, 102, 96, 93, 93, 93, 95, 99, 109, 111, 118, 125, 132, 140, 148, 157, 164, 171, 178,
	184, 190, 196, 203, 211, 219, 228, 237, 246, 254, 259, 262, 264, 265, 265, 263, 260, 256, 251, 245, 239, 232,
	226, 219, 212, 208, 206, 206, 209, 212, 216, 220, 224, 227, 234, 231, 232, 233, 233, 233, 233, 234, 236, 239,
	243, 247, 250, 258, 265
};
static const int16_t flight_y[96] = {
	155, 153, 151, 150, 149, 148, 148, 148, 148, 149, 150, 150, 150, 149, 147, 142, 137, 131, 125, 118, 110, 103,
	98, 94, 92, 91, 91, 91, 92, 95, 99, 104, 110, 117, 123, 127, 131, 134, 135, 135, 135, 135, 135, 134, 132, 129,
	127, 123, 119, 115, 112, 109, 104, 102, 101, 102, 109, 109, 114, 119, 125, 131, 138, 144, 149, 152, 156, 158,
	159, 159, 158, 155, 150, 144, 137, 130, 124, 118, 112, 105, 99, 93, 86, 80, 73, 66, 59, 53, 47, 42, 38, 35, 32,
	29, 26, 25
};

static uint32_t seed = 0x2468ace1;

static int rnd(int n)
{
	seed = seed * 1103515245u + 12345u;
	return (int) ((seed >> 16) % (uint32_t) n);
}

static struct EPicture fly;
static const uint8_t *fly_room;
static uint8_t *zap;

/* black, the butterfly's frame at x, y (fr < 0: none), the bolt's frame (zfr < 0: none) */
static void paint_butterfly(int fr, int x, int y, int zfr)
{
	struct ESurface *f = eb_frame_next();

	eb_clear(f, 0, 0, E_VIEW_W, E_VIEW_H);
	if (fr >= 0 && fly_room != NULL)
		e_picture_draw(f, fly_room, &fly, fr, (int16_t) x, (int16_t) y);
	eb_finish();
	if (zfr >= 0 && zap != NULL)
		e_raw_shape_draw(f, zap, zfr, x, y);
	if (fshow(shown, 1))
		key = 1;
}

static void wait_ticks(int t)
{
	while (t-- > 0)
		fagain(shown, 1);
}

static void butterfly(void)
{
	uint32_t size;

	if (!e_palette_read("STATIC", "INTROPAL.DAT", 4, shown) || !e_palette_read("STATIC", "INTROPAL.DAT", 7, flash))
		return;
	shown[255 * 3] = shown[255 * 3 + 1] = shown[255 * 3 + 2] = 0;
	flash[255 * 3] = flash[255 * 3 + 1] = flash[255 * 3 + 2] = 0;
	eb_intro_memory(1);             /* (the intro's pictures where they are read as they are) */
	const uint8_t *e = e_flex_direct("ENGINE", "ENDSHAPE.FLX", 14, &size);
	if (e != NULL && size > E_PICTURE_HEAD) {
		e_picture_head(e, &fly);
		fly_room = e + E_PICTURE_HEAD;
	}
	if ((zap = take(46 * 1024)) != NULL && e_flex_read("STATIC", "SPRITES.VGA", 1, zap, 46 * 1024) <= 0)
		zap = NULL;
	/* the flight: from point to point in 3 steps (its MovingSprite: the division's remainders
	 * carried), the wings beating 4 in 5 steps (frames 0-3 and back), 3 ticks a step */
	int x = flight_x[0], y = flight_y[0], frame = 0, frame_step = 1;
	key = 0;
	song(0);
	for (int point = 1; point < 96 && !key; point++) {
		int x0 = flight_x[point - 1], y0 = flight_y[point - 1], x1 = flight_x[point], y1 = flight_y[point];
		int ex = 0, ey = 0;
		x = x0;
		y = y0;
		for (int step = 0; step != 3; ) {
			if (rnd(5) < 4) {
				if (frame == 3)
					frame_step = -1;
				else if (frame == 0)
					frame_step = 1;
				frame += frame_step;
			}
			step++;
			x += (x1 - x0) / 3;
			y += (y1 - y0) / 3;
			ex += (x1 - x0) % 3;
			ey += (y1 - y0) % 3;
			if (ex > 3 || ex < -3) {
				x += ex > 0 ? 1 : -1;
				ex -= (ex > 0 ? 1 : -1) * 3;
			}
			if (ey > 3 || ey < -3) {
				y += ey > 0 ? 1 : -1;
				ey -= (ey > 0 ? 1 : -1) * 3;
			}
			paint_butterfly(frame, x, y, -1);
			wait_ticks(2);
		}
	}
	static const int8_t land[8] = { 3, 4, 3, 4, 3, 2, 1, 0 };
	static const int8_t hold[8] = { 10, 25, 15, 25, 25, 25, 25, 20 };
	for (int k = 0; k < 8; k++) {
		paint_butterfly(land[k], x, y, -1);
		wait_ticks(hold[k] - 1);
	}
	song_fade(0);
	/* the bolt (its last frame not drawn, as its loop), its thunder (ENDING.FLX's: the speech's
	 * banks shown, the butterfly's picture done with) at the effects' level, as the intro's */
	memcpy(shown, flash, 768);
	paint_butterfly(-1, x, y, -1);
	eb_intro_memory(0);
	eb_ending_memory(1);
	e_ending_lines();
	e_ending_sound(E_ENDING_THUNDER, E_MUSIC_GAIN_INTRO / 4);
	int16_t r[4];
	for (int z = 0; zap != NULL && e_raw_shape_reach(zap, z + 1, r); z++) {
		paint_butterfly(-1, x, y, z);
		wait_ticks(3);
	}
	paint_butterfly(-1, x, y, -1);
	eb_ending_memory(0);
	if (say(21))
		while (e_ending_saying())
			idle();
	speech_done();
	key = 0;
	fade_to(black);
	key = 0;
}

int e_quotes_run(void)
{
	if (!open_room(6))
		return -1;
	images = NULL;
	int r = scroll(16, 1);
	fade_to(black);
	key = 0;
	butterfly();
	return r;
}

/* ---- The End: the lost game's lines, then the end ---- */

int e_the_end_run(void)
{
	if (!open_room(6) || !read_text(21))
		return -1;
	images = NULL;
	int n = line_count < LINES ? line_count : LINES;
	memset(lines, 0, LINES * sizeof *lines);
	for (int i = 0; i < n; i++) {
		lines[i].part[0].align = ALIGN_CENTRE;
		lines[i].y = (int16_t) (i * SPACING + 30);
		line_set(&lines[i], line_at[i]);
	}
	memcpy(shown, black, 768);
	key = 0;
	paint(n);
	fade_to(base);
	key = 0;
	wait_ticks(END_PAUSE);
	say(21);
	static const char *const ends[2] = { "\\CTHE END OF ULTIMA VII", "\\CTHE END OF BRITANNIA AS YOU KNOW IT..." };
	for (int k = 0; k < 2; k++) {
		lines[0].y = 100;
		fade_to(black);
		key = 0;
		line_set(&lines[0], ends[k]);
		memcpy(shown, black, 768);
		paint(1);
		fade_to(base);
		key = 0;
		wait_ticks(300);
	}
	while (speaking && e_ending_saying())
		idle();
	speech_done();
	fade_to(red);
	key = 0;
	fade_to(black);
	key = 0;
	return 0;
}
