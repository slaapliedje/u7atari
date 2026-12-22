/* A Jaguar-first engine test for Ultima VII: the world view drawn from the original's data files,
 * built so the 68000 does little per frame. See engine/README.md.
 *
 * The core is portable C. A backend (engine/host, engine/jaguar) gives it files (plat.h's
 * plat_file_* names), a clock, and the drawing: rectangle copies and shape frames, into surfaces.
 */
#ifndef ENGINE_H
#define ENGINE_H

#include <stdint.h>

#define E_VIEW_W 320
#define E_VIEW_H 200
#define E_VIEW_CELLS_X 40
#define E_VIEW_CELLS_Y 25
#define E_WORLD_CELLS 3072

/* An 8-bit picture: pitch bytes a row (a multiple of 8, pixels phrase aligned), and per row the
 * offset of its first pixel as a little-endian long (the GPU's row table). */
struct ESurface {
	uint8_t *pixels;
	uint16_t pitch, w, h;
	uint8_t *rows;
};
/* Fills in rows (h * 4 bytes, the caller's) for pixels, pitch, w and h. */
void e_surface_rows(struct ESurface *s);

/* ---- from the backend ---- */

#define PLAT_FILE_READ 1
#define PLAT_SEEK_SET 0
#define PLAT_WRITE 2            /* plat_file_open's mode: made (emptied) to be written (PLAT_FILE_READ is 1) */
int16_t plat_file_open(const char *name, int16_t mode);
int32_t plat_file_write(int16_t file, const void *buffer, int32_t count);
void plat_file_close(int16_t file);
int32_t plat_file_read(int16_t file, void *buffer, int32_t count);
int32_t plat_file_seek(int16_t file, int32_t offset, int16_t origin);
int32_t plat_file_length(int16_t file);
/* Optional (weak): where n bytes at file's place at can be read as they are, in memory, or NULL.
 * A backend whose shape file sits in its address space (the Jaguar's GameDrive) has it. */
const void *plat_file_direct(int16_t file, uint32_t at, uint32_t n) __attribute__((weak));

/* w by h pixels from (sx, sy) of src to (dx, dy) of dst; x and w multiples of 8. */
void eb_copy(struct ESurface *dst, int16_t dx, int16_t dy, const struct ESurface *src, int16_t sx,
	int16_t sy, int16_t w, int16_t h);
/* The view's background: the ring's window from (sx, sy), E_VIEW_W by E_VIEW_H, wrapping at the
 * ring's edges; the movers are then drawn into frame. 1 when the backend copied it into frame
 * (e_copy_view does); 0 when it shows the ring itself under frame, frame being a layer whose 0 is
 * clear: then the core clears frame (eb_clear) where it drew in it before. */
int eb_view(struct ESurface *frame, const struct ESurface *ring, int16_t sx, int16_t sy);
/* w by h pixels at (x, y) of dst set to 0; x and w multiples of 8. */
void eb_clear(struct ESurface *dst, int16_t x, int16_t y, int16_t w, int16_t h);
/* w by h pixels at (x, y) of dst set to colour c (any x and w). */
void eb_fill(struct ESurface *dst, int16_t x, int16_t y, int16_t w, int16_t h, uint8_t c);
/* The movers drawn by the backend's own means, when it has them (else 0, and the core draws
 * them): each its static (s, NULL when not in view) and those in front of it in drawing order,
 * clipped to its picture. A static (20 bytes): type-frame word (bits 0-9 type, 10-14 frame,
 * 15 turned), x, y (cells), z, a byte, its picture's rectangle (4 words), its footprint west,
 * north and up (bytes), a byte. shapes: the core's table of shapes by type (each the size, the
 * frames' offsets, the frames as eb_shape's runs follow their box; NULL when not read in: all a
 * mover and its fronts use are in). The movers go behind ones first: order_of() in the core. */
struct EMoverDraw {
	const void *s;
	uint32_t nfront;
	const void *const *fronts;
	uint32_t pad;
};
int eb_movers(struct ESurface *frame, const struct EMoverDraw *list, int n, int16_t vx,
	int16_t vy, const void *const *shapes);
/* A translucent sprite's frame (runs, hot spot at x, y) blended into the frame's first w by h
 * pixels by the backend's own means, when it has them (else 0, and the core does it): a pixel
 * 238-254 is table 254 - pixel of tables' 17 of 256, the pixel under it looked up there as it is
 * (the tables hold E_BLACK for black on both sides); any other pixel as it is. After
 * eb_finish(). */
int eb_blend(struct ESurface *frame, const uint32_t *runs, int16_t x, int16_t y, const uint8_t *tables,
	int16_t w, int16_t h);
/* A shape frame from its first run (E_RUN_ below), hot spot at (x, y) of dst, clipped to clip
 * (x0, y0, x1, y1, inclusive); flipped: mirrored across the diagonal, as the original. */
void eb_shape(struct ESurface *dst, const int16_t clip[4], const uint32_t *runs, int16_t x,
	int16_t y, uint8_t flipped);

/* The engine's frames, made from the original's spans as a shape is read (core/engine.c), for a
 * drawer that loads longs: the frame's box (right, left, above, below from the hot spot, int16),
 * then its runs, each a long in the CPU's byte order:
 *   bits 24-31 the row from the hot spot (signed)  16-23 the first column (signed)
 *   8-15 the length (1-255)  0 a fill
 * then a fill's pixel (the byte four times), or the raw pixels padded to a long. 0 ends the frame.
 * Flipped, a run goes down a column: its row is the column from the hot spot, and its first
 * column the first row. Fills are only kept from E_FILL_SHORTEST pixels; shorter ones are made
 * raw, so a span is mostly one run. */
#define E_RUN_ACROSS(h) ((int8_t) ((h) >> 24))
#define E_RUN_ALONG(h) ((int8_t) ((h) >> 16))
#define E_RUN_LENGTH(h) (((h) >> 8) & 255)
#define E_RUN_FILL 1
/* Colour 0 (black) is kept as E_BLACK, which no shape uses, and the palette has E_BLACK as black
 * too: so a layer drawn over another can take 0 as clear (the Jaguar's object processor's
 * transparent colour). */
#define E_BLACK 255
#define E_FILL_SHORTEST 8
/* An object shape of the original's (size bytes at raw, its first long its size) made into the
 * engine's form at out, or only measured when out is NULL: the size made, 0 when it cannot be,
 * or (writing) when it might need more than room bytes. The form: the size, the frames' offsets
 * from the start (as many as the original's: the first offset - 4, over 4), then the frames.
 * e_convert_shape is the core's own, in C. */
#define E_CONVERT_SLACK 1024    /* room is checked at each span: a span makes less than this */
uint32_t eb_convert(const uint8_t *raw, uint32_t size, uint8_t *out, uint32_t room);
uint32_t e_convert_shape(const uint8_t *raw, uint32_t size, uint8_t *out, uint32_t room);
/* A converted shape's longs and words (not its pixels) turned to the other byte order, in place:
 * foreign, from the other order to the CPU's; else from the CPU's. 0 when it is not well formed. */
int e_swap_shape(uint8_t *s, uint32_t size, int foreign);
int e_little_endian(void);
/* The dataset (engine/tools/jagdata.c): ENGINE/SHAPES.FLX under the data's root, a flex file as
 * the original's (little-endian table) of SHAPES.VGA's entries, the flats as they are and the
 * object shapes converted, big-endian (the Jaguar's order). Its title starts E_SHAPES_TITLE. */
#define E_SHAPES_TITLE "U7 engine shapes 2, big-endian"
/* And ENGINE/CHUNKS.DAT: each world chunk's fixed statics (its own objects and its U7IFIX items),
 * as the engine makes them, binned. Its title starts E_CHUNKS_TITLE (in the first 64 bytes);
 * then at E_CHUNKS_TABLE, 192 * 192 + 1 big-endian longs, chunk (cy * 192 + cx)'s record's
 * offset (the next one's is where it ends). A record: its statics and bin entries (big-endian
 * words), the flat types its cells use (150 bits in 5 longs), its 65 bin starts, then 20 bytes a
 * static (type-frame, x, y, z, flat, its picture's rectangle, its footprint west, north and up,
 * solid: words but z, flat, the footprint and solid), then its bin entries. */
#define E_CHUNKS_TITLE "U7 engine chunks 4, big-endian"
#define E_CHUNKS_TABLE 64
#define E_CHUNK_HEAD (4 + 5 * 4 + 65 * 2)
#define E_CHUNK_STATIC 20
#define E_CHUNK_MOST (E_CHUNK_HEAD + 224 * E_CHUNK_STATIC + 1024)
/* A world chunk's record, made from the original's files (the dataset tool); its size. */
uint32_t e_chunk_record(int cx, int cy, uint8_t *out);
/* Terrain: n chunks of 16 by 16 cells into dst. Each chunk: its cell words (little-endian: type in
 * bits 0-9, frame in 10-14), dst's pixel under its first cell, and the cells across and down that
 * fall in dst. A cell is the 64 bytes at flats[type].pixels + 64 * frame, for a type below
 * E_FLAT_TYPES with pixels set and frame below its frames; else black. All phrase aligned. */
#define E_FLAT_TYPES 150
struct EFlat {
	const uint8_t *pixels;
	uint32_t frames;
};
struct ETileChunk {
	const uint8_t *cells;
	uint8_t *to;
	uint32_t across, down;
};
#define E_TILE_CHUNKS 12
void eb_tiles(struct ESurface *dst, const struct EFlat flats[E_FLAT_TYPES],
	const struct ETileChunk *chunks, int n);
/* A sound started: n samples (16-bit, big-endian, signed, mono, at E_SOUND_RATE) at samples,
 * which stay put while it plays; volume 0-127 (more, up to 254, for a sound to be louder than a
 * side's whole: each side held at its whole) and pan 0-127 (0 left). On a free channel, else the
 * one nearest its end. */
/* a side's volume (0-255, 255 the whole) of a sound's volume and its pan's share of that side */
#define E_SIDE(volume, share) ((volume) * (share) * 2 / 127 > 255 ? 255 : (volume) * (share) * 2 / 127)
#define E_SOUND_RATE 15980
int eb_sound(const uint8_t *samples, uint32_t n, int volume, int pan);
/* A sound eb_sound started (the channel it gave) stopped, if it still plays: faded out over a
 * few milliseconds where the backend can, not cut (a click, of a sound stopped mid-wave). */
void eb_sound_stop(int channel);
/* The sound eb_sound has just started in a channel goes round: at its end it goes on with the n
 * samples at from (within it), again and again, until it is stopped. A channel going round is
 * the last eb_sound takes for another sound. */
void eb_sound_loop(int channel, const uint8_t *from, uint32_t n);
/* A playing channel's volume and pan (as eb_sound's) changed, a little a blank till it is there. */
void eb_sound_volume(int channel, int volume, int pan);
/* Where a channel's next samples are to be taken from; NULL when it has none to take (whether
 * a sound started in it is still the one there). */
const uint8_t *eb_sound_from(int channel);
/* Whether a sound eb_sound started has samples still to be taken from the n bytes at from (the
 * engine's cache, about to hold another sound there); with stop, each such is stopped. */
int eb_sound_using(const uint8_t *from, uint32_t n, int stop);
/* The sounds playing kept fed (a backend that streams them: each frame, and with the music). */
void eb_sound_service(void);
/* The game's speech: n 8-bit unsigned samples at rate Hz at byte at of the open file f
 * (U7SPEECH.SPC's), played as eb_sound plays: its channel, or -1 when the backend cannot (the
 * Jaguar: the file not kept in the GameDrive's memory). */
int eb_speech(int16_t f, uint32_t at, uint32_t n, uint32_t rate, int volume);
/* All drawing asked for so far is done when this returns (before the CPU touches a surface). */
void eb_finish(void);
/* Whether drawing asked for is still going on (a backend that draws beside the CPU; else 0):
 * the core plans meanwhile, where it would wait in eb_finish. */
int eb_busy(void);
void eb_log(const char *text);
/* A clock for the stats: any unit, counting up (the Jaguar's: vertical blanks). */
uint32_t eb_clock(void);

/* ---- the engine ---- */

struct EStats {
	uint32_t rebuilds;          /* times the static layer was built */
	uint32_t kept;              /* times an animated static's part was drawn again from its list */
	uint32_t plans;             /* areas' plans made ahead of the view */
	uint32_t planned;           /* areas drawn from their plans */
	uint32_t plan_steps;        /* steps of planning (a frame each), and those begun again */
	uint32_t plan_again;
	uint32_t idle_time;         /* of build_time, between frames (e_plan_idle) */
	uint32_t ceilings;          /* times the ceiling over the view changed (the areas above it drawn again) */
	uint32_t stale_shown;       /* areas in the frame drawn for another ceiling (e_draw's, each frame) */
	uint32_t busy_plans;        /* planning steps taken while the backend drew */
	uint32_t cells_copied;      /* chunks' cells copied from one held of the same type */
	uint32_t anim_lost;         /* areas drawn again for an animated static whose chunk was found anew */
	uint32_t anim_many;         /* times the part of an area's animated statics, too many to note each, was drawn */
	uint32_t sound_reads;       /* sounds read into the cache, and their bytes */
	uint32_t sound_read;
	uint32_t sound_left_out;    /* sounds of the surroundings not played: the cache full of sounds playing */
	uint32_t sound_cut;         /* sounds cut off for another's place in the cache */
	uint32_t missing;           /* areas the view reached with none drawn: drawn at once, no plan */
	uint32_t frame_changes;     /* items whose frame alone changed, drawn again in their own parts */
	uint32_t doors_in_place;    /* doors changed where they stand in their chunks (turned, locked): the chunk not made anew */
	uint32_t doors_noted;       /* doors' parts noted as an area was built at once (a leaf, or a double door's two) */
	uint32_t doors_planned;     /* ... as an area was planned; and of those, the ring's once the plan was drawn */
	uint32_t doors_from_plans;
	uint32_t doors_refused[6];  /* ... not noted: an area with too many leaves over it; a leaf's picture
	                             * out of the occluders' box; the build cut short; too many statics put out
	                             * of order; no room; a leaf changed since its plan began */
	uint32_t door_tests;        /* noting them: pictures compared, and the steps of the walks */
	uint32_t door_steps;
	uint32_t door_grown;        /* ... and those whose box grew to hold others the turn puts in another order */
	uint32_t door_parts;        /* doors' parts of an area drawn again from what was noted, at a door's turn */
	uint32_t door_falls[6];     /* ... areas drawn again whole instead: not the door's own turn (locked,
	                             * another type); no part noted for the leaf; a chunk round the area changed
	                             * since; another ceiling; another door of the area turned since; a double
	                             * door's leaves not turned alike */
	uint32_t door_lists;        /* animated statics' kept lists given up for a door's part drawn over them */
	uint32_t eggs_lost;         /* eggs of regions about that a step of the eggs went without, for want of room in
	                             * the table (none on this map, with e_eggs_tidy) */
	uint32_t plan_stage;        /* the stage the last step began at (plan_run's; a test's) */
	uint32_t why;               /* (a test's) areas drawn at once: 1 a missing one in view, 16 a
	                             * moved thing's part, 256 one for another ceiling, 4096 the next ahead;
	                             * 65536 a door's part from what was noted */
	uint32_t statics;           /* objects in the window at the last build */
	uint32_t edges;             /* "drawn before" pairs found then */
	uint32_t drawn;             /* shapes drawn in the last frame */
	uint32_t shape_bytes;       /* shape cache in use */
	uint32_t shape_loads;       /* shapes read from the file so far */
	uint32_t build_time;        /* eb_clock units spent building the static layer, in all */
	uint32_t copy_time;         /* ... copying it to the frame */
	uint32_t object_time;       /* ... placing movers and handing out their shapes */
	uint32_t finish_time;       /* ... waiting for the drawing to finish */
	uint32_t front_time;        /* of object_time, working out what is in front of movers */
	uint32_t front_misses;      /* movers whose fronts were worked out anew */
	uint32_t load_time;         /* of build_time and object_time, reading shapes in */
	uint32_t chunk_time;        /* of build_time, reading chunks and their objects (regions too) */
	uint32_t order_time;        /* of build_time, putting an area's objects in order */
	uint32_t pair_tests;        /* pictures tested for overlap then */
	uint32_t region_time;       /* of chunk_time, reading regions' items */
	uint32_t cells_time;        /* of chunk_time, reading chunks' cells */
	uint32_t near_finds;        /* statics near a mover looked for anew */
	uint32_t front_cands;       /* statics over movers tried for being in front */
	uint32_t front_compares;    /* compares then */
	uint32_t doors_turned;      /* doors opened or shut */
	uint32_t routes_planned;    /* routes found */
	uint32_t routes_failed;     /* routes looked for and not found */
	uint32_t route_steps;       /* steps tried planning them */
	uint32_t route_time;        /* eb_clock units planning routes (found or not) */
	uint32_t route_worst;       /* the most one took */
};
extern struct EStats e_stats;

/* Opens the data: STATIC/ and GAMEDAT/ under the backend's root (prefix: "" or "dir/").
 * Memory: the engine's working store, all it uses. 0 when it worked. */
int e_init(const char *prefix, uint8_t *memory, uint32_t size);
/* The palette, 256 RGB triples of 0-63. */
const uint8_t *e_palette(void);
/* The light (the original's ScreenPalette): a tick, the game's time (minutes from midnight), the
 * weather (SetWeather's), whether the avatar is in a dungeon, the light about (the original's light
 * level: e_light_of's summed, a 32nd), a Light spell on; the palette's changes (all its colours to
 * show again); whether a type gives light; one's light at x, y for the avatar at ax, ay; the lit
 * things in view's; whether one at x, y, z of height is under a mountain (a dungeon). */
void e_light_tick(int minutes, int weather, int dungeon, int light, int spell);
uint32_t e_palette_changes(void);
void e_light_reset(void);               /* (a game begun or loaded: the palette put at once) */
int e_shape_light(int type);
int e_light_of(uint16_t tf, int16_t x, int16_t y, int16_t ax, int16_t ay);
int e_light_about(int16_t ax, int16_t ay);
int e_dungeon(int16_t x, int16_t y, uint8_t z, int height);
const uint8_t *e_palette_cycle(void);   /* the cycling colours (224-254) turned on a step: the palette shown */
/* The view's top-left cell. */
void e_set_view(int16_t x, int16_t y);
/* A frame's first run, for tests; NULL when missing. */
const uint32_t *e_frame_runs(uint16_t type, uint16_t frame);
/* Draws the view into frame (E_VIEW_W by E_VIEW_H), or the movers into it (eb_view). */
void e_draw(struct ESurface *frame);
/* How many of the view's areas wait to be drawn again or are not drawn (a test's: 0 when settled). */
int e_view_owed(void);
/* Before an e_draw: the time (eb_clock's) its building ahead of the view may go on to, step after
 * step; no step is begun after it. Unsaid, e_draw takes one step, whatever the clock (the same
 * frames from the same moves, on a backend that is to give them: the PC's). */
void e_plan_until(uint32_t clock);
/* Between frames: the building ahead of the view gone on with till clock (no step begun after
 * it, no whole area), for a backend that waits before showing a frame. */
void e_plan_idle(uint32_t clock);
/* The ring's window copied into frame, in up to four pieces where it wraps (for eb_view). */
void e_copy_view(struct ESurface *frame, const struct ESurface *ring, int16_t sx, int16_t sy);
/* For a backend that keeps what a frame held (eb_view giving 1, the ring copied): e_note_drawn(1)
 * has the core note where it drew in a frame itself, not by the backend's calls; e_drawn_rects
 * gives them, each left, top, right, bottom (inclusive), since that frame's last eb_view (to be
 * asked in eb_view: the list starts again after it). e_ring_changed: the box in the ring of
 * pixels the core wrote there itself since last asked, 1 if any. */
void e_note_drawn(int on);
int e_drawn_rects(const struct ESurface *frame, const int16_t (**r)[4]);
int e_ring_changed(int16_t r[4]);

/* The dataset's sounds (engine/tools/mksfx.sh): ENGINE/SFX.FLX, a flex file as the original's,
 * each entry the original's AdLib effect of that number (STATIC/ADLIBSFX.DAT) played by its
 * effects driver and rendered, as eb_sound takes it. Its title starts E_SOUNDS_TITLE. One that
 * sounds until stopped is cut to go round; the long at E_SOUNDS_LOOPS of the header is the place
 * of a table of each entry's loop (16 bits, little-endian: the sample it goes on from at its
 * end; 0, as is the long in a file made before 2026-12-06: played once). */
#define E_SOUNDS_LOOPS 0x5C
#define E_SOUNDS_TITLE "U7 engine sounds 1, 16-bit big-endian at 15980 Hz"
/* ENGINE/USECODE.IDX: where each function of STATIC/USECODE starts, so that the file need not
 * be walked through to find them (a seek and a read for each of its 1012: five seconds of the
 * game's start on the Jaguar). 32 bytes of title (E_USECODE_TITLE), USECODE's length, the count
 * of functions, then for each, in the file's order, its number and its place (all 32 bits,
 * little-endian as the file itself). Not there, or not this USECODE's: the file is walked. */
#define E_USECODE_TITLE "U7 engine usecode index 1"
/* Sound number played at world cell x, y, heard from the mover followed (e_follow), as the
 * original plays one at an item. Nothing without the dataset's sounds. */
void e_sound(int number, int16_t x, int16_t y);

/* The game's text (STATIC/TEXT.FLX, Black Gate's sections): entry n of section s (1: the
 * barks), into a buffer of the engine's kept till the next call ("" when there is none). */
const char *e_text(int section, int n);
/* A line said over mover i's head (as the original's barks: yellow, above its picture) for
 * blanks; its last one gives way. */
void e_bark(int mover, const char *text, int blanks);
/* The same over an item tf at x, y, z (the original's barkOnItem: a look's name). */
void e_bark_item(uint16_t tf, int16_t x, int16_t y, uint8_t z, const char *text, int blanks);
/* The barks' time going on (e_world_step does it). */
void e_barks_age(int blanks);
/* Sprites (SPRITES.VGA, the original's effects): sprite n played at cell x, y, moved dx, dy
 * pixels a game tick, from frame (32 on: turned), for life ticks (-1: once through its frames;
 * -2: till far off, a projectile): its slot, or -1; one for an item at x, y, z, centred there
 * less ox, oy; a game tick's moves and frames; whether any is playing. */
int e_sprite_play(int n, int16_t x, int16_t y, int dx, int dy, int frame, int life);
int e_sprite_play_on(int n, int16_t x, int16_t y, uint8_t z, int ox, int oy, int dx, int dy, int frame, int life);
void e_sprites_tick(void);
void e_animate_tick(void);               /* an animation tick gone (the animated statics step at the next draw) */
int e_sprites_active(void);
int e_sprite_frames(int n);              /* sprite n's frames (0: it cannot be drawn) */
/* How mover i is drawn: 0 as it is, 1 as glass (the original's invisible party: what is under
 * it seen through XFORM.TBL's second table), 2 not at all (an invisible other), 12-17 tinted
 * (its tint colours what is under them through XFORM.TBL's table look - 1); and the
 * avatar's invisibility (the light: the invisible palette, 3). */
void e_mover_look(int i, int look);
void e_light_invisible(int on);
/* The weather (the original's SetWeather): 0 none (at once), 1 snow, 2 rain, 3 sparkles, 4 fog,
 * 5 and 6 clouds; its type; an egg's script's (255: dying down; another only when there is none:
 * 0 then); a tick on (with the sprites; facing the avatar's way, 0-7). */
void e_weather_set(int type);
int e_weather_type(void);
int e_weather_script(int type);
void e_weather_tick(int facing);
struct ESection;
int e_weather_section(int k, struct ESection *s);
void e_weather_loaded(void);
void e_weather_clear(void);              /* none (a game begun) */
/* Barges (the original's: ships, carts, carpets): the one whose deck is over cell x, y (-1:
 * none); its deck (x0, y0, x1, y1) and level; its facing (0, 2, 4, 6); its marker's usecode
 * number, and the barge a number is; whether it can move dist cells way dir, and it (and what
 * stands on its deck but NPCs: world.c moves them) moved; turned to face dir (likewise; a
 * shape and place turned with it, turn the facings' difference); free to land; saved (BARG). */
int e_barge_under(int16_t x, int16_t y);
int e_barge_box(int b, int16_t box[4], uint8_t *z);
int e_barge_dir(int b);
int e_barge_ref(int b);
int e_barge_of_ref(int ref);
int e_barge_can_move(int b, int dir, int dist);
int e_barge_move(int b, int dir, int dist);
int e_barge_can_turn(int b, int dir);
int e_barge_turn(int b, int dir);
uint16_t e_barge_rotate(int turn, uint16_t tf);
void e_barge_turned(int b, int turn, uint16_t *tf, int16_t *x, int16_t *y);
int e_barge_okay_to_land(int b);
int e_barge_rise(int b);                /* a level up with its deck (the carpet), 1 when it went */
int e_barge_descend(int b);             /* a level down (not into anything, nor onto solid ground) */
int e_barge_section(int k, struct ESection *s);
void e_barges_loaded(void);
/* While the party sails (the usecode's active barge): it steered way 0-7 instead of a step (the
 * original's SteerVehicle): 1 when there is one to steer. */
int e_world_steer(int way);
int e_world_barge_step(int b, int way);  /* a script's step of barge b: 9 up, 8 down, else 4 cells way */
/* The flashes: lightning's (one to three, with thunder), the avatar badly hurt (red). */
void e_flash_lightning(void);
void e_flash_damage(void);
void e_missile_show(int k, uint16_t tf, int16_t x, int16_t y, int16_t lift);  /* missile k drawn there (world pixels; tf 0: none) */

/* Things that move (NPCs): up to E_MOVERS, re-placed every frame. */
#define E_MOVERS 32
int e_mover_add(uint16_t typeFrame, int16_t x, int16_t y, uint8_t z);
void e_mover_set(int i, uint16_t typeFrame, int16_t x, int16_t y, uint8_t z);
/* Up to most bytes of dir/name under the data's root into to: how many, or -1. */
int32_t e_read_file(const char *dir, const char *name, uint8_t *to, uint32_t most);
/* The NPCs on the map and alive in NPC.DAT: ENGINE/NPC.DAT (a new game's, from INITGAME.DAT: the
 * dataset tool) or else GAMEDAT/NPC.DAT. Up to max into out; how many. */
struct ENpc {
	uint16_t tf;                /* type-frame word */
	int16_t x, y;               /* world cell */
	uint8_t z;
	uint8_t activity;           /* what it is doing (a schedule's type: 11 loiter, 14 sleep, ..) */
	uint8_t intelligence;
	uint8_t flags;              /* the original's quality flags: 1 invisible (in what was padding);
	                             * bits 3-7 its food (0-31: E_FOOD) */
	uint16_t status;            /* the original's status bits (dead, asleep, in the party, ...) */
	uint8_t strength, dexterity, combat, hit_points, magic, mana, face;
	uint8_t male;               /* the original's typeFlagsHigh bit 2: a man (the avatar's chosen) */
	char name[16];
	uint16_t number;            /* in NPC.DAT; the avatar is 0 */
};
#define E_FOOD(p) ((p)->flags >> 3)       /* (the original's food: 10 on fed, 5-9 hungry, 1-4 very, 0 famished) */
#define E_SET_FOOD(p, f) ((p)->flags = (uint8_t) (((p)->flags & 7) | ((f) < 0 ? 0 : (f) > 31 ? 31 : (f)) << 3))
int e_npcs(struct ENpc *out, int max);
/* A played game imported (tools/save2engine.py): GAMEDAT holds an NPC.DAT (a new game's never
 * does), and then GAMEDAT's NPC.DAT and U7IREGxx come before ENGINE/'s. */
int e_imported(void);
/* The imported game's clock (GAMEDAT/GAMETIMM.DAT: minutes from day 0's midnight), else fallback. */
int e_import_minutes(int fallback);
/* After e_world_init: the imported game's flags (FLAGINIT), party (PARTY), usecode timers
 * (GAMETIMA-L) and whether the avatar is held (U7_OSTIA.DAT's first byte). */
void e_uc_import(void);
int e_import_party(int j);      /* (its party's member j: an NPC's index, or -1) */
/* What NPC.DAT gives besides (e_npcs fills it as out): each one's experience (low 20 bits: at
 * most 999999), its default attack mode (the original's defaultAttackMode, bits 20-23: 0 nearest
 * ... 9 manual) and training points (high 8), kept and saved with the world (EXPR). */
#define E_EXPERIENCE(m) ((m) & 0xfffffu)
#define E_ATTACK_MODE(m) ((int) ((m) >> 20 & 15))
#define E_NPCS_MOST 400
extern uint32_t e_npc_more[E_NPCS_MOST];

/* What NPCs carry (core/held.c), read by e_npcs from NPC.DAT's contents: each item in an NPC
 * (E_HELD_ON(its number)), in another held item (its index), or loose (made or taken up, not
 * yet put anywhere). The original's rules: a counted item's count in its quality's low 7 bits;
 * what a locked chest or sealed box holds not counted; an NPC carries twice its strength in
 * stones, a container what its bulk leaves room for. */
#define E_HELD_MOST 1200
#define E_HELD_LOOSE (-1)
#define E_HELD_REF 0x4000       /* held item i is E_HELD_REF + i to the usecode */
#define E_HELD_ON(n) (-2 - (n))
#define E_HELD_WORLD(d) (-1000 - (d))   /* in the world's container whose number is d + 1 */
#define E_SPAWNED 500   /* spawned monsters numbered E_SPAWNED + their index (kept under 998, so
                         * what they carry, E_HELD_ON, stays clear of E_HELD_WORLD) */
#define E_HELD_IS_NPC(in) ((in) <= E_HELD_ON(0) && (in) > E_HELD_WORLD(0))
#define E_HELD_IS_WORLD(in) ((in) <= E_HELD_WORLD(0) && (in) > E_HELD_WORLD(4000))
void e_held_clear(void);
int e_held_add(uint16_t tf, uint8_t quality, int in);   /* its index, or -1: no room */
int e_held_ok(int i);
int e_held_in(int i);
uint16_t e_held_tf(int i);
void e_held_set_tf(int i, uint16_t tf);
int e_held_quality(int i);
int e_held_byte(int i);                 /* its quality byte as kept (a pile's count too) */
void e_held_set_byte(int i, int q);     /* (its quality byte itself: a spellbook's book) */
int e_held_set_quality(int i, int q);   /* 0: it has none */
/* Free to take (the original's OkayToTake): a counted one by its quality's top bit, one of class 5
 * (quality flags) by its bit 3, others always (a container's own flags are not kept: always);
 * a held one's; set or cleared on it and all it holds. */
int e_okay_to_take(uint16_t tf, int q);
int e_held_okay(int i);
void e_held_set_okay(int i, int on);
/* A container's or a body's (the original's quality flags' bit 3) in the world: as its region's
 * file has it, else as set (a held one put down: its own); others' as e_okay_to_take. */
struct EThing;
int e_thing_okay(const struct EThing *t);
void e_thing_set_okay(const struct EThing *t, int on);
int e_held_quantity(int i);             /* (1 for those not counted) */
int e_held_set_quantity(int i, int n);  /* (the frame too, of those that show it) */
int e_held_frame_counts(int type);      /* those: the frame their count starts at, else -1 */
int e_held_owner(int i);                /* the NPC (number) it is on, deep, or -1 */
int e_held_root(int i);                 /* the "in" outside all its containers (an NPC, the
                                         * world's container, loose) */
/* The next held item after "after" (deep) in "in" of type, quality, frame (< 0: any) and
 * counted (none locked between), or -1; and the sum of their counts. */
int e_held_find(int in, int type, int quality, int frame, int after);
int e_held_count(int in, int type, int quality, int frame);
/* i put in "in" (E_HELD_ON: its first container with room, else on it), the NPC it comes to
 * of the strength given: 0, or the original's errors: 1 too heavy, 2 into itself, 3 no place
 * (locked), 4 no room. */
int e_held_place(int i, int in, int strength);
/* i put in "in" (the world's container, or loose) whatever its room: a body takes all its NPC
 * carried, as the original's does (a backpack is as big as a body: by the room it never went
 * in, and a dead companion's pack could not be got at). 1. */
int e_held_force(int i, int in);
/* Worn (the original's equipment slots): 0 the back, 1 and 2 the hands, 4 the neck, 5 the body,
 * 6 and 7 the fingers, 8 ammunition, 9 the head, 10 the legs, 11 the feet; READY.DAT gives each
 * type its slot (20: both hands, 21: both of 6 and 7). An item put on an NPC itself is worn when
 * its slot is free; e_npcs wears what each carries (the original's EquipCarriedItems). */
#define E_SLOT_NONE 255
#define E_SLOT_BOTH_HANDS 20
#define E_SLOT_BOTH_GLOVES 21
int e_held_slot(int i);                 /* the slot it is worn in, or E_SLOT_NONE */
int e_held_in_slot(int n, int s);       /* what NPC number n wears in slot s (0-11), or -1 */
void e_held_equip(int n);               /* what n carries on itself worn where free */
/* i worn by NPC number n in its slot (of the strength given): 0, 1 too heavy, 2 none, 3 the
 * slot taken. */
int e_held_wear(int i, int n, int strength);
/* i put on NPC number n in slot s itself (1: the weapon hand, both when READY.DAT says so;
 * E_SLOT_NONE: taken off, still carried), if free: 1. */
int e_held_ready(int i, int n, int s);
int e_held_weight(int in);              /* (tenths of a stone) what is in it, deep */
int e_ready_slot(int type);             /* READY.DAT's slot for the type (0 when not listed) */
struct EThing;
/* The world's container t's contents read in (from its region's movable items, the first time):
 * its number less one (held items in it are in E_HELD_WORLD of it), or -1. */
int e_container_fill(const struct EThing *t);
void e_held_remove(int i);              /* and what it holds */
int e_held_used(void);
int e_shape_class(int type);            /* a type's class (TFA.DAT) */
int e_inside(void);                     /* the avatar under a roof (the view's ceiling lowered) */

/* ---- usecode (core/usecode.c): the original's (STATIC/USECODE), run as its interpreter runs
 * it, stopping where the player is waited for ---- */

#define E_UC_DONE 0             /* the run has ended */
#define E_UC_SAY 1              /* text to show (e_uc_text); then e_uc_resume(NULL) */
#define E_UC_ASK 2              /* an answer to pick (e_uc_answers); then e_uc_resume(it) */
#define E_UC_NUMBER 3           /* a number to choose (e_uc_number); then e_uc_resume_number */
#define E_UC_SIGN 4             /* a sign shown (e_uc_sign, its lines e_uc_text split by \r); then
                                 * e_uc_resume(NULL) */
#define E_UC_TARGET 5           /* something to point at (the original's click on an item); then
                                 * e_uc_resume_target */
#define E_UC_CODE (128 * 1024)  /* room for the functions a run calls (the engine's store) */
#define E_UC_HEAP (64 * 1024)   /* ... the values it makes */
/* Usecode function (an NPC's conversation is 0x400 + its number) for item (an NPC: -its
 * number, the avatar -356) on event (1: used, as spoken to): E_UC_. */
int e_uc_start(int function, int item, int event);
int e_uc_has(int function);             /* whether there is usecode function n */
int e_uc_book(void);                    /* what is said is read in a book (3), a scroll (2); or 0 */
int e_uc_sign(void);                    /* the sign's gump while one is shown, else -1 */
/* A function a run asked to be run when it ended (the original's after its walk to the item:
 * PathRunUsecode): 1 and it, its item and event, taken; else 0. */
int e_uc_pending(int *function, int *item, int *event);
int e_uc_resume(const char *answer);
/* The number asked for: its range, step and first value (1), or 0 when none is. */
int e_uc_number(int *low, int *high, int *step, int *initial);
int e_uc_resume_number(int value);
void e_uc_speech(int track);            /* the game's speech: the voice, else its text (0x614) */
int e_uc_strength(int number);          /* NPC number's strength (0: none) */
int e_uc_join(int number);              /* NPC number into the party (as JoinParty): 1 */
int e_uc_in_party(int number);          /* NPC number is in the party */
int e_uc_party_number(int j);           /* party member j's NPC number (0: the avatar), or -1 */
int e_uc_avatar_male(void);             /* the avatar is a man (as chosen) */
/* The items' scripts (Post) a tick on (the original's: about 8 a second); a function they or the
 * schedules asked to be run, taken: 1 and it (run it through e_talk_start_ref); whether the
 * usecode has faded the screen out (FadePalette). */
void e_uc_scripts_step(void);
void e_uc_post_bytes(int ref, const uint8_t *b, int n);     /* a script of bytes posted for the item */
int e_uc_request(int *function, int *item, int *event);
void e_uc_request_function(int function, int item, int event);  /* (one asked for) */
int e_uc_faded(void);
int e_uc_vehicle(void);                 /* on a moving barge: the vehicle's number (0: none) */
int e_uc_vehicle_type(void);            /* (its type: 251 a ship's sails; 0 none) */
int e_uc_active_barge(void);            /* the barge steered (its marker's number, 0: none) */
int e_uc_camera(int16_t *x, int16_t *y); /* the view centred elsewhere (Camera_setCenterOn): 1 and where */
void e_uc_set_sailing(int ref);         /* (tests) sailing the barge whose marker's number it is (0: not) */
int e_ship_section(int k, struct ESection *s);  /* the barges and who sails (BARG, SHIP) */
void e_ship_loaded(void);
int e_uc_light(void);                   /* a Light spell's ticks left (CauseLight's) */
void e_uc_light_spent(void);            /* (a tick of it gone, in the dark) */
/* What was pointed at (picked 0: nothing, let go): its usecode number (an item's, -an NPC's; 0
 * the ground) and cell. */
int e_uc_resume_target(int picked, int ref, int x, int y, int z);
/* What is said (the original's text: '~' a new line, '*' wait for a key, "@" quotes). */
const char *e_uc_text(void);
/* The answers offered, up to most into list: how many. */
int e_uc_answers(const char **list, int most);
/* Whose face is shown (an NPC's number, 0 the avatar; -1 none), and its frame. */
int e_uc_speaker(int *frame);
/* A game flag. */
int e_uc_flag(int n);
void e_uc_set_flag(int n, int on);       /* (tests) */
/* Faces shown: the speaker in each of the two places (an NPC's number, 0 the avatar; -1 none)
 * and its frame; which speaks (0 or 1, or -1). */
int e_uc_face(int place, int *frame);
int e_uc_speaking(void);
/* The conversation's pictures: face n (FACES.VGA) frame fr with its hot spot at x, y (its
 * width and height into w, h unless NULL; frame NULL: only measured); the pointer's frame fr;
 * text in the original's yellow font (font 0) with its letters' feet at y, n letters at most;
 * a letter's and a text's width (as the original's printer measures them), the lines' height. */
void e_draw_face(struct ESurface *frame, int face, int fr, int16_t x, int16_t y, int16_t *w, int16_t *h);
void e_draw_pointer(struct ESurface *frame, int fr, int16_t x, int16_t y);
void e_draw_text(struct ESurface *frame, int16_t x, int16_t y, const char *s, int n);
int e_letter_width(uint8_t c);
int e_text_width(const char *s);
int e_line_height(void);
/* The engine's own: a static file opened, or -1 (and one of the dataset's, in ENGINE/); the
 * usecode's rooms given it. */
int16_t e_open_static(const char *name);
int16_t e_open_engine(const char *name);
void e_uc_memory(void *code_room, void *heap_room);

/* ---- a conversation shown (core/talk.c), as the original's: faces, what is said a page at a
 * time, the answers with the pointer on the one picked ---- */

#define E_KEY_NEXT 1            /* on: the next page, or the answer picked */
#define E_KEY_LEFT 2            /* the answer before */
#define E_KEY_RIGHT 3           /* ... after */
#define E_KEY_UP 4              /* ... on the line above */
#define E_KEY_DOWN 5            /* ... below */
#define E_KEY_CLEAR 6           /* a number typed cleared (the Jaguar's * key) */
#define E_KEY_BACK 7            /* let go: nothing pointed at, a gump shut (the Jaguar's B) */
#define E_KEY_TAKE 8            /* an item moved across (the Jaguar's C) */
#define E_KEY_DIGIT 10          /* E_KEY_DIGIT + d: digit d typed (the Jaguar's keypad) */
/* NPC number's conversation begun (its usecode as spoken to): 1 when there is one. */
int e_talk_start(int number);
int e_talk_active(void);
void e_talk_key(int key);
/* An answer picked by its words (for tests): 1 when answers were asked for. */
int e_talk_choose(const char *answer);
void e_uc_stop(void);                   /* (tests) the usecode running given up */
void e_talk_stop(void);                 /* (tests) the conversation given up */
int e_talk_asking(void);               /* an answer is waited for (e_uc_answers) */
/* Something is to be pointed at: 1 and where the cross-hairs are (view pixels); and they put
 * at x, y (within the view). */
int e_talk_targeting(int16_t *x, int16_t *y);
void e_talk_aim(int x, int y);
#ifdef ENGINE_DESKTOP
/* (a mouse's) a click at x, y: the answer there picked, else the page on (asking: nothing) */
void e_talk_click(int x, int y);
#endif
/* Line n of what face place p shows now (for tests), or NULL. */
const char *e_talk_line(int place, int line);
/* Gump n (GUMPS.VGA's entry) drawn with its hot spot at x, y (frame NULL: only its size);
 * text in font 2 (the slider's numbers) from x on its line at y. */
void e_draw_gump(struct ESurface *frame, int n, int fr, int16_t x, int16_t y, int16_t *w, int16_t *h);
#ifdef ENGINE_DESKTOP
/* Gump n's frame fr drawn with its hot spot at x, y: its box (left, top, width, height): 1, else 0. */
int e_gump_box(int n, int fr, int16_t x, int16_t y, int16_t box[4]);
#endif
void e_draw_slider(struct ESurface *frame, int low, int high, int value);     /* the original's */

/* ---- the front (core/front.c): the original's main menu and new-character screen, driven a
 * 60 Hz tick at a time. Opened in the shapes' spare room (e_spare_room: before the world), with
 * whether a game is saved (Journey Onward), and the endgame and quotes seen (their entries
 * shown). e_front_tick takes a key (E_KEY_UP/DOWN/LEFT/RIGHT, E_KEY_NEXT the pad's A, E_KEY_BACK
 * its B; 0 none) and says what the player chose once the screen has faded out. e_front_draw
 * draws it (320x200), e_front_palette gives its palette now (0-63, its fades in it, 255 black).
 * e_front_result: the new character's name and sex. ---- */
#define E_FRONT_RUNNING 0
#define E_FRONT_INTRO 1
#define E_FRONT_NEW 2           /* a new game, with the name and sex chosen */
#define E_FRONT_JOURNEY 3       /* the saved game */
#define E_FRONT_CREDITS 4
#define E_FRONT_QUOTES 5
#define E_FRONT_ENDGAME 6
int e_front_open(int saved, int endgame_seen, int quotes_seen);
int e_front_tick(int key);
void e_front_draw(struct ESurface *frame);
void e_front_palette(uint8_t rgb[768]);
void e_front_result(char name[15], int *male);
#ifdef ENGINE_DESKTOP
/* (a mouse and keyboard's, the TT and Falcon: core/play.c) the entry under the pointer picked (a
 * click: done, 1 when it hit one, 2 when the screen wants a key); a character typed (8: rubbed
 * out, 13: typing ended) */
void e_front_hover(int x, int y);
int e_front_click(int x, int y);
int e_front_char(int c);       /* 1: taken (else a key's, for e_front_tick) */
#endif

/* ---- pictures from any of the data's shape files (the main menu's MAINSHP.FLX, the intro's),
 * read into a room of the caller's: a shape whose frames all lie within the converter's reach of
 * its hot spot is kept whole (every frame); a wider one (a 320-wide background) is cut in bands,
 * its frame 0 only. Entry n of dir/file: 1 when read. ---- */
#define E_PICTURE_PARTS 2
struct EPicture {
	int16_t n, w, h;            /* (w, h: frame 0's) */
	int16_t left, above;        /* frame 0's reach left of and above its hot spot */
	uint8_t parts;
	uint32_t at[E_PICTURE_PARTS];       /* each part, converted, in the room */
	int16_t dx[E_PICTURE_PARTS], dy[E_PICTURE_PARTS];   /* its hot spot's from the picture's */
};
int e_picture_load(const char *dir, const char *file, int n, uint8_t *room, uint32_t size, struct EPicture *p);
/* A picture as the data's tools write them (ENGINE/ENDSHAPE.FLX, the intro's): a head of
 * E_PICTURE_HEAD bytes (parts, w, h, 0, at[2], dx[2], dy[2], left, above, 0, 0, in the CPU's
 * order), then its room.
 * p from the head; the room is entry + E_PICTURE_HEAD. */
#define E_PICTURES_TITLE "U7 engine pictures 2"
#define E_PICTURE_HEAD 32
void e_picture_head(const uint8_t *entry, struct EPicture *p);
/* The same from a raw shape of the caller's (size bytes at raw; cut: room to cut bands in, as
 * big as the shape): the data's tools, for shapes bigger than the core's scratch room. */
int e_picture_convert(const uint8_t *raw, uint32_t size, uint8_t *cut, uint32_t cut_room, uint8_t *room,
	uint32_t room_size, struct EPicture *p);
/* As e_picture_draw, clipped to clip (x0, y0, x1, y1 inclusive) of frame (which may be any surface). */
void e_picture_draw_clip(struct ESurface *frame, const uint8_t *room, const struct EPicture *p, int fr,
	int16_t x, int16_t y, const int16_t clip[4]);
/* Entry n of dir/file where the backend keeps it to be read as it is (plat_file_direct), and its
 * size; NULL when it does not. */
const uint8_t *e_flex_direct(const char *dir, const char *file, int n, uint32_t *size);
/* The room's bytes it took (from the room's start to its last part's end). */
uint32_t e_picture_used(const uint8_t *room, const struct EPicture *p);
/* Frame fr (frame 0 if cut in bands) with its hot spot at x, y. */
void e_picture_draw(struct ESurface *frame, const uint8_t *room, const struct EPicture *p, int fr, int16_t x,
	int16_t y);
/* Frame fr's reach from its hot spot (right, left, above, below): 1, or 0 if it has none. */
int e_picture_reach(const uint8_t *room, const struct EPicture *p, int fr, int16_t reach[4]);
/* Entry n of the flex dir/file as it is (a text, a palette), most bytes at most: its size, or -1. */
int32_t e_flex_read(const char *dir, const char *file, int n, uint8_t *to, uint32_t most);
/* Palette n of a palette flex (INTROPAL.DAT: 768 little-endian words, R G B, 0-63): 1 when read. */
int e_palette_read(const char *dir, const char *file, int n, uint8_t rgb[768]);
/* The shapes' room before the world takes any of it (the main menu's, the intro's): its start and
 * size, or NULL once shapes are in it. */
uint8_t *e_spare_room(uint32_t *size);
void e_draw_small(struct ESurface *frame, int16_t x, int16_t y, const char *s);
int e_small_width(const char *s);       /* (its width so drawn) */
/* A book's, scroll's or sign's gump and font read in to be read (the faces' room taken: none is
 * shown meanwhile): 1 when both are; drawn with its hot spot at x, y; given up. */
int e_reading_open(int gump, int font);
/* The containers' gumps (GUMPS.VGA entries, up to E_PANELS) read in to the faces' room (none is
 * shown meanwhile; a face or a book read in takes it back, and they are read again): 1 when all
 * are. Panel k's size; drawn with its corner (its hot spot) at x, y. */
#define E_PANELS 3
int e_panels_load(const int16_t *gumps, int n);
int e_panels_font(int fontn);            /* font fontn read in after them (the text font for it): 1 */
int e_panel_size(int k, int16_t *w, int16_t *h);
void e_draw_panel(struct ESurface *frame, int k, int16_t x, int16_t y);
/* A world shape's frame (type-frame word): its box from the hot spot (right, left, above,
 * below): 1; drawn with its hot spot at x, y of the view. */
int e_item_box(uint16_t tf, int16_t box[4]);
void e_draw_item(struct ESurface *frame, uint16_t tf, int16_t x, int16_t y);
void e_draw_reading(struct ESurface *frame, int16_t x, int16_t y);
void e_reading_close(void);
/* The font the text functions (e_letter_width, e_text_width, e_line_height, e_draw_text) use:
 * 0 (the conversations'), or the one read in for reading; 1 when it is that. */
int e_text_font(int n);
/* An item used (double-clicked, the original's): its usecode (by its type; a book of quality
 * 100 on, the books' function) run for it, what it says shown as a conversation: 1 while that
 * goes on. And whether an item's type has usecode to run. */
struct EThing;
int e_talk_use(const struct EThing *t);
int e_talk_use_held(int i);             /* (a held item: the same) */
int e_talk_run(int function, const struct EThing *t, int event);   /* a function for it */
int e_talk_start_ref(int function, int ref, int event);    /* for a usecode number */
int e_usable(uint16_t tf);

/* ---- containers shown (core/inv.c), as the original's gumps: the top one's items stepped
 * through (E_KEY_LEFT..DOWN), used (E_KEY_NEXT), moved across (E_KEY_TAKE), it shut
 * (E_KEY_BACK) ---- */
int e_inv_opens(uint16_t tf);           /* whether the type opens as a container */
int e_inv_lay(int i, int16_t x, int16_t y, uint8_t z);  /* held item i laid in the world there, with what it holds: 1 */
int e_inv_actionable(uint16_t tf);      /* it opens, or has usecode: what A finds ahead */
/* For tests: the top gump's items (held), the one picked (or -1), how many gumps are open, the
 * last refusal (a pointer frame, or -1). */
int e_inv_items(int *out, int most);
int e_inv_picked(void);
int e_inv_depth(void);
int e_inv_refused(void);
int e_inv_open_thing(const struct EThing *t);   /* the world's container opened: 1 */
int e_inv_open_held(int i);
int e_inv_open_avatar(void);            /* the avatar's backpack */
int e_inv_open_paperdoll(int number);   /* NPC number's paperdoll (what it wears) */
int e_inv_open_stats(int number);       /* NPC number's stats (the original's StatsGump) */
/* (Option) the avatar's paperdoll opened over the rest; on a paperdoll, the next party
 * member's; after the last, all shut. */
void e_inv_avatar_key(void);
int e_inv_active(void);
void e_inv_close(void);
void e_inv_key(int key);
void e_inv_draw(struct ESurface *frame);
uint32_t e_inv_changes(void);           /* (as e_talk_changes) */
/* The spellbook (761): held item i's opened (1), shown till cast or shut; the pad's keys (left,
 * right across the pages, up, down the spells; A casts, B shuts); drawn over the gumps (its
 * changes counted with theirs). Whether the avatar can cast a spell (0-71: its circle the eighth)
 * and it cast (the reagents and mana taken, its function asked for). */
int e_spell_open(int i);
int e_spell_active(void);
void e_spell_close(void);
void e_spell_key(int key);
#ifdef ENGINE_DESKTOP
void e_spell_click(int x, int y);       /* (a mouse's) a spell there cast, the page turned, outside it shut */
#endif
void e_spell_draw(struct ESurface *frame);
int e_spell_can(int spell);
int e_spell_cast(int spell);
/* The hand (core/inv.c): the original's mouse on a pad, a pointer over the view and the gumps
 * (x, y view pixels). Opened at a place; moved; A (E_KEY_NEXT) takes what is under it and puts
 * it down where it is next, by the original's rules (reach, weight, room; refused: its pointer
 * says why and it goes back); B (E_KEY_BACK) puts back what it holds, else closes it. Changes
 * are counted with the containers' (e_inv_changes). */
void e_hand_open(int x, int y);
int e_hand_active(void);
int e_hand_carrying(void);              /* the held item carried, or -1 */
int e_hand_sliding(void);               /* asking how many of a pile (the slider: E_KEY_LEFT..DOWN, digits, A, B) */
void e_hand_where(int16_t *x, int16_t *y);
void e_hand_move(int dx, int dy);
void e_hand_key(int key);
/* The hand's clicks as the original's left button (e_hand_look a click: the name barked, a
 * gump's close button pressed; e_hand_use a double click; e_hand_grab a drag begun where it was
 * pressed, e_hand_drop let go), the world's cell under it (for walking there), its own time. */
void e_hand_look(void);
void e_hand_use(void);
void e_hand_grab(int x, int y);
void e_hand_drop(void);
int e_hand_spot(int16_t *x, int16_t *y, uint8_t *z);
void e_hand_age(int blanks);
void e_hand_close(void);                /* (what it holds put back) */
void e_hand_draw(struct ESurface *frame);
/* Counts the changes to what the conversation shows (while it is the same, so is the
 * picture: the world waits). */
uint32_t e_talk_changes(void);
/* The conversation drawn over the view (after e_draw). */
void e_talk_draw(struct ESurface *frame);

/* ---- the world (core/world.c): a clock, and the NPCs on their schedules (SCHEDULE.DAT) ---- */

/* The NPCs to keep (npcs stays the caller's, changed as they move), the time to start at (minutes
 * from midnight) and the clock then (blanks). Each goes on with what it is doing where it is,
 * until its schedule's next period (3 hours). */
void e_world_init(struct ENpc *npcs, int n, int start, uint32_t blanks);
/* The world at clock (eb_clock's units: blanks), the avatar at x, y: the time; the NPCs whose
 * period has come walk to their place if near the avatar, else are put there; those near walk
 * and wander; movers 1 to E_MOVERS - 1 are the NPCs nearest the avatar. */
void e_world_step(uint32_t blanks, int16_t x, int16_t y);
/* The NPC (by number) whose schedule's kinds and states are logged as they change (eb_log), or -1:
 * for tests. */
extern int e_world_trace;
extern int e_uc_trace;           /* nonzero: each intrinsic called logged */
/* The NPC (its number) ahead of one at x, y facing dx, dy (1 or 2 cells), else the nearest
 * within 2 cells; -1 for none. */
int e_world_npc_near(int16_t x, int16_t y, int dx, int dy);
/* The game clock moved on m minutes at once (sleeping). */
void e_world_advance(int m);
/* The avatar where the backend has it (way 0-3: north, east, south, west); and, when the
 * usecode has moved it (sat it down, put it to bed, stood it up), its place and look: 1 (once);
 * stood up (the pad moves it on). */
void e_world_avatar_place(int16_t x, int16_t y, uint8_t z, int dir);
int e_world_avatar_pose(int16_t *x, int16_t *y, uint8_t *z, uint16_t *tf);
void e_world_avatar_stand(void);
/* Combat (kinds.c): its data files read into room (WEAPONS, ARMOR, MONSTERS: 4.5 KB) by
 * e_init; the party into combat mode or out of it (-1: only asked), whether it is; in combat,
 * the avatar's own turn when the pad leaves it be: 0 nothing, 1 a step (dx, dy), 2 a swing (tf
 * the frame to show); a monster of type put at x, y, z fighting (its NPC index, or -1). */
#define E_COMBAT_ROOM (7168)          /* (and READY, AMMO, EQUIP.DAT) */
void e_combat_memory(void *room, uint32_t size);
uint32_t e_pool_size(void);             /* the shapes' pool e_init left (bytes) */

/* Eggs (the original's): the region's movable items of class 7, their record (bytes 4-11 of
 * the region's 12): a word of kind (low 4 bits: 1 monster, 2 music, 3 sound, 4 speech, 5
 * usecode, 6 missile, 7 teleport, 8 weather, 10 button), criteria (3: 0 at once, 1-3 something
 * near, 4-5 stepped on, 6 an item, 7 a button), nocturnal (1), once (1), hatched (1), distance
 * (5), repeat (1); the chance in 100; data1 (a monster's count << 2 | alignment, its work);
 * data2 (a monster's type-frame). Kept for the regions read in (the engine's), what becomes of
 * them the world's (state). */
struct EEgg {
	int16_t x, y;
	uint16_t bits, data1, data2;
	uint8_t z, chance, region, state;
	uint8_t frame, wait;        /* its frame (6: a teleport's destination); a missile egg's ticks to go */
};
#define E_EGGS 384
void e_uc_place_party(int x, int y, int z);     /* the party put about x, y, z (TeleportParty) */
int e_eggs(struct EEgg **table);        /* the table, and how many are in it */
void e_eggs_tidy(void);                 /* it put in order and room kept in it (before the eggs are stepped) */
void e_egg_gone(const struct EEgg *g);  /* one that hatches once, hatched: not read in again (saved, EGGO) */
struct ESection;
int e_eggs_section(int k, struct ESection *s);
void e_eggs_loaded(void);

/* ---- the OPL2 (core/opl.c): the engine's own, for the original's music (its register writes)
 * at E_OPL_RATE, mono, a block at a time; as the Jaguar's DSP plays it (jaguar/opl_dsp.s) ---- */
#define E_OPL_RATE 15980
#define E_OPL_BLOCK 16
/* A song's writes as ENGINE/MUSIC.FLX has them (tick by tick), coming through a ring (its size
 * a power of 2): the player's place in it (rd) and the end of what is there (wr). */
struct EOplStream {
	const uint8_t *ring;
	uint32_t mask, rd, wr, wait, frac;
	uint8_t ended;              /* its end (0xFD) reached */
};
/* The tables the DSP is given (made once): half a sine (13 bits), the gains 2^(-k/32) (<< 16),
 * each rate's decay step and attack fraction a block. */
struct EOplTables {
	int32_t hsine[512], gain32[32], decay_step[64], attack_keep[64];
};
const struct EOplTables *e_opl_tables(void);
void e_opl_reset(void);
void e_opl_write(int reg, int value);
/* A block's samples, the stream's ticks due first (none without one). */
void e_opl_block(struct EOplStream *s, int16_t out[E_OPL_BLOCK]);

/* ---- the music (engine.c): the original's songs from ENGINE/MUSIC.FLX (engine/tools/
 * mkmusic.sh), streamed into the backend's ring and played there (eb_music), as the original's
 * PlayMusic has them: background songs (mode 0) loop or end; a piece (2) holds the background
 * off till it ends; a short one (1) plays once after the current song comes round, then that
 * goes on. A song over, the background (6) again (not yet the sea's or dungeons'), or the same
 * if a music egg asked. ---- */
#define E_MUSIC_TITLE "U7 engine music 1, AdLib writes at 60 Hz"
#define E_MUSIC_NONE 255
void e_music_play(int track);           /* 255: stops it */
void e_music_resume(int resume);        /* the music egg's: the song comes again when it ends */
void e_music_service(void);
void e_music_background(int song);
/* Ambient sounds (the original's): a game step's for what the view shows (fire, surf, clocks, ...;
 * chime: the hour being struck), and (slow) its PlayAmbientSounds: crickets at night, the
 * continuous ones (fountains, moongates, fields, bees) kept going. */
void e_ambient_tick(int16_t ax, int16_t ay, int night, int dungeon, int chime, int slow);
/* The continuous sounds nothing in view asks for any more, stopped at once: as the world's turns
 * stop for the player to read or answer. */
void e_ambient_settle(void);
int e_music_section(int k, struct ESection *s);  /* (MUSC: the songs, saved) */
void e_music_loaded(void);      /* the background song due when one ends (6 land, 8 sea, 52 dungeons) */             /* the ring kept filled, the songs' ends seen to */
int e_music_current(void);
/* A song on its own, the front's and intro's (ENGINE/MUSIC.FLX's entry: INTROADM's n as 64 + n):
 * from its start, looping if it loops, no background after (255 stops it); whether it is over. */
void e_music_song(int track);
int e_music_song_over(void);
/* The backend's: its ring (made once, by e_music_service), the player's place in it, telling it
 * where what is written ends, starting over (the synth silenced, the place 0, waited for), and
 * whether it has reached the song's end. */
void eb_music_ring(uint8_t *ring, uint32_t size);
uint32_t eb_music_read(void);
void eb_music_written(uint32_t wr);
void eb_music_restart(void);
int eb_music_ended(void);
/* What comes next in the ring, from ring_at on: song track's stream from byte pos of its entry (8,
 * its start; or its loop). For a backend that plays the songs recorded (TOS: ENGINE/MUSIC.PCM)
 * rather than the writes; the others do nothing. */
void eb_music_track(int track, uint32_t pos, uint32_t ring_at);
/* The music's loudness, in 256ths of the synth's own (the game's songs: 1024, as loud as the
 * sound effects; the intro's and menu's songs, recorded at the player's full volume, 384: the loudest, the menu's, then peaks at 28000). */
#define E_MUSIC_GAIN 1024
#define E_MUSIC_GAIN_INTRO 384
void eb_music_gain(int gain);
/* The intro's sounds and pictures shown where plat_file_direct finds them (the Jaguar's
 * GameDrive pages; a backend that keeps them in its memory anyway does nothing), or not. */
void eb_intro_memory(int on);
/* The same for the ending's speech (ENGINE/ENDING.FLX: the Jaguar's banks 12-15, read from the
 * card the first time, before the ending takes the spare room). */
void eb_ending_memory(int on);
/* A bitmap (w by h bytes, its pitch w) drawn into dst with its top left at x0, y0, scaled by
 * scale/256 (nearest), its 0 left clear, clipped to dst (the intro's zooms). */
void eb_scaled(struct ESurface *dst, const uint8_t *px, int w, int h, int x0, int y0, int scale);

/* ---- the intro (core/intro.c): the original's INTRO, its six scenes, from ENGINE/ENDSHAPE.FLX
 * (the pictures, made ahead), ENGINE/INTRO.FLX (its synth effects and the speech), MUSIC.FLX's
 * songs 64-66, STATIC/INTROPAL.DAT and MAINSHP.FLX (the speech's sync track). The pad: B ends it
 * (the original's Esc), any other key cuts short what is going on (its other keys). Returns 0
 * when it ran to its end, 1 when B ended it, -1 when its data is not there. ---- */
int e_intro_run(void);
/* The ending (core/ending.c): the original's ENDGAME.EXE, its films and pages, how long the game
 * took (days; -1: not said); in the spare room (before the world is begun). 0 when it ran, -1
 * when its data or room is not there. e_ending_state: ENGINE/ENDING.DAT's (E_ENDING_, the days);
 * e_ending_set writes it. */
#define E_ENDING_NONE 0
#define E_ENDING_WON 1          /* asked for: the ending to play */
#define E_ENDING_SEEN 2         /* played (the menu's Endgame shown) */
#define E_ENDING_LOST 3         /* the game ended without it ("The End") */
int e_ending_run(int days);
/* Its speech (ENGINE/ENDING.FLX, shown by eb_ending_memory): the Guardian's three lines, then
 * U7SPEECH.SPC's 21 ("The End", the butterfly's) and 30 (the credits' last), then the menu's
 * thunder. e_ending_lines finds them (1 when the speech is all there), e_ending_say starts one, e_ending_saying: still going. The score:
 * MUSIC.FLX's E_SONG_SCORE and the next (ENDSCORE.XMI's AdLib 3 and 4); the menu's songs 64 on. */
#define E_ENDING_LINES 6         /* (5: the menu's thunder, the bolt after the quotes) */
#define E_ENDING_THUNDER 5
#define E_SONG_SCORE 70
#define E_SONG_MENU 64          /* (INTROADM.DAT's: 4 the credits, 5 the quotes, 0 the butterfly) */
int e_ending_lines(void);
/* The game's speech (STATIC/U7SPEECH.SPC: each entry one block of 8-bit samples, from its byte
 * 32): track played, 1 when it is (0: none there, or no speech, the usecode shows its text);
 * whether one still plays. */
int e_speech_play(int track);
int e_speech_playing(void);
int e_ending_say(int k);
int e_ending_sound(int k, int volume);  /* (the same at a volume: the thunder) */
int e_ending_saying(void);
void e_ending_hush(void);              /* the one going on stopped */
/* A shape as the data's files have it (its size, its frames' offsets, each frame's reach then its
 * spans) drawn by the CPU into s (320x200), frame fr's hot spot at x, y, clipped: for those too
 * big to convert (ENDGAME.DAT's, MAINSHP.FLX's 20, SPRITES.VGA's 1). */
void e_raw_shape_draw(struct ESurface *s, const uint8_t *shape, int fr, int x, int y);
int e_raw_shape_reach(const uint8_t *shape, int fr, int16_t r[4]);  /* right, left, above, below: 1 */
int e_ending_state(int *days);
void e_ending_set(int state, int days);
int e_save_flag_get(const char *name);  /* a byte kept in ENGINE/name (0: none) */
void e_save_flag(const char *name, int value);
/* The menu's other screens (core/credits.c), in the spare room: the credits (1 when seen to the
 * end: the quotes then opened), the quotes and the butterfly, "The End" of a lost game; -1 when
 * their data is not there. */
int e_credits_run(void);
int e_quotes_run(void);
int e_the_end_run(void);
/* The backend's for it: the frame to draw the next picture in (320x200); that frame shown with
 * the palette rgb (0-63; 255 black), ticks blanks after the one before (0: at once, the next
 * blank), and the key pressed since (E_KEY_; 0 none); the blanks since it began. */
struct ESurface *eb_frame_next(void);
int eb_frame_show(const uint8_t rgb[768], int ticks);
/* the frame shown last shown again, with the palette rgb, as eb_frame_show (a fade's steps: one
 * picture drawn for them all) */
int eb_frame_again(const uint8_t rgb[768], int ticks);
/* The time in sixtieths of a second, whatever the screen's rate (a PAL Jaguar's 50: scaled). */
uint32_t eb_blanks(void);
/* Nothing on the screen moves for the next blanks blanks (the same frame shown again each): the
 * backend may spend one of them on work of its own (the Jaguar's: the card's data read on
 * behind the intro), the frame shown again that much later. */
void eb_idle(int32_t blanks);

/* ---- saved games (core/save.c): U7/ENGINE/SAVEn.DAT, the engine's own (not the original's
 * format): the clock, the NPCs, the usecode's flags and party, what is held and carried, the
 * world's items changed. Each part a section (its tag, the size of its records, how many); a
 * load checks the whole file first and changes nothing when it does not fit this build. ---- */
struct ESection {
	char tag[4];
	uint32_t size, count, most;     /* a record's size; how many (now); the most there may be */
	void *data;
};
int e_save_game(int slot);              /* 1 when written */
int e_load_game(int slot, uint32_t blanks);     /* 1 when read (the world at the backend's blanks) */
int e_save_exists(int slot);
int e_save_last(void);                  /* the game going on (Journey Onward): its slot, or 0 */
/* The save menu (the Jaguar's Pause): opened; whether it is; a key (E_KEY_: up, down the line,
 * left, right the slot, NEXT does it, BACK shuts it): 1 when a game was loaded (the avatar to be
 * placed again: e_world_avatar_where); drawn; its changes counted (as e_talk_changes). */
void e_menu_open(void);
int e_menu_active(void);
int e_menu_key(int key, uint32_t blanks);
void e_menu_draw(struct ESurface *frame);
uint32_t e_menu_changes(void);
#ifdef ENGINE_DESKTOP
int e_menu_point(int x, int y);         /* (a mouse's) the line there picked: 1 (A does it) */
#endif
uint32_t e_save_count(const char *tag); /* (while loading) how many records the file had for it */
/* Each part's sections (k from 0: 0 past the last), and what is done once they are read. */
int e_kept_section(int k, struct ESection *s);
int e_more_section(int k, struct ESection *s);  /* the NPCs' experience, the spellbooks */
void e_kept_loaded(void);
void e_world_flush(void);               /* the world's files read again (the kept items as now) */
int e_held_section(int k, struct ESection *s);
int e_dead_section(int k, struct ESection *s);  /* (DEAD: the party's dead) */
int e_held_flags_section(int k, struct ESection *s);  /* (HOKY: the containers not free to take) */
/* Spellbooks (761): an item's quality is its book (0: an empty one). One read from the game's
 * files (its record of 18) from origin (where it was: read again, the same book): its quality;
 * whether it has a spell (0-71), it added (1: new), its bookmark. */
int e_book_read(const uint8_t *r, uint32_t origin);
int e_book_has(int q, int spell);
int e_book_add(int q, int spell);
int e_book_mark(int q);
void e_book_set_mark(int q, int spell);
int e_book_section(int k, struct ESection *s);
void e_book_loaded(void);
void e_held_loaded(void);
int e_uc_section(int k, struct ESection *s);
void e_uc_loaded(void);
/* The avatar held (the original's AvatarDontMove): not drawn, the pad not taken; set at a new
 * game's start till the opening's moongate lets it go. */
int e_uc_dont_move(void);
void e_uc_set_dont_move(int on);
/* A game frame's earthquake (the original's Earthquake): 1 when this one shakes (its sound
 * played; the backend shows the picture jolted 8 lines down, once). */
int e_uc_quake_step(void);
int e_uc_restart(void);                 /* RestartGame asked for (1 once): back to the start */
int e_world_section(int k, struct ESection *s);
void e_world_loaded(uint32_t blanks);
/* Where the world has the avatar (after a load). */
void e_world_avatar_where(int16_t *x, int16_t *y, uint8_t *z);
/* The save file's own: opened in U7/ENGINE (writing: made anew), written or read, shut (1 when
 * all went well). */
int e_save_open(const char *name, int writing);
int e_save_io(void *data, uint32_t n);
int e_save_seek(uint32_t at);
int32_t e_save_length(void);
int e_save_close(void);
int e_combat_mode(int on);
int e_world_avatar_fight(int *dx, int *dy, uint16_t *tf);
int e_world_spawn(int type, int16_t x, int16_t y, uint8_t z);
void e_world_stop_time(int ticks);      /* (StopTime: all but the avatar stand still for ticks) */
int e_world_npc_count(void);            /* NPCs (and monsters made) in the world's table */
/* The party's step after the avatar's (moved: it stepped; else it stood a step's time). */
void e_world_party_step(int moved);
/* The number of the NPC in mover slot s (0: the avatar), or -1. */
int e_world_mover_npc(int s);
/* The time of day, in minutes from midnight. */
int e_world_minutes(void);
/* The NPCs drawn picked about x, y (on: the view elsewhere, the world waiting), or about the
 * avatar again (off). */
void e_world_look(int on, int16_t x, int16_t y);
int e_world_hours(void);                /* the game's hours since it began (the timers' clock) */
void e_world_seed(uint32_t seed);      /* (tests) the game's chances from this seed on */
/* Blanks a game minute: the original's clock, 25 ticks a minute (1500 an hour), one a game
 * step, ours 10 blanks (kinds.h's TICK_BLANKS): an hour about four real minutes. */
#define E_WORLD_MINUTE 250
/* The ceiling over mover i (the avatar), as the original works it out: statics and movers above
 * it are not drawn (roofs over it lifted). The view is drawn again when it changes. Call when it
 * has moved; returns the ceiling (15: none). */
int e_follow(int i);
/* The view elsewhere (the original's remote view) or the map, the world waiting while it is up:
 * E_FAR_AREA centred on x, y with the roofs over level top lifted till a key (DisplayArea);
 * E_FAR_EYE the same, moved by e_view_turn for so many turns (the Wizard Eye: top 15);
 * E_FAR_MAP the map of Britannia, a cross at the avatar's x, y when top >= 0 (ShowWorldMap).
 * 1 when shown. e_view_where: the view's centre (area, eye). */
#define E_FAR_AREA 1
#define E_FAR_EYE 2
#define E_FAR_MAP 3
int e_view_open(int kind, int16_t x, int16_t y, int top, int turns);
int e_view_active(void);
int e_view_where(int16_t *x, int16_t *y);
void e_view_turn(int dx, int dy);       /* the eye moved 4 cells (dx, dy: -1 to 1), a turn gone */
void e_view_close(void);
void e_view_draw(struct ESurface *frame);
/* Whether one at x0, y0, z0 can see one at x1, y1, z1: nothing solid at chest height (2 levels
 * up) on the cells between (a stand-in for the original's test missile). */
int e_clear_line(int16_t x0, int16_t y0, uint8_t z0, int16_t x1, int16_t y1, uint8_t z1);
/* Whether a shape (type-frame word) standing at x, y, z would be in a solid static or a door. */
int e_blocked(uint16_t tf, int16_t x, int16_t y, uint8_t z);
/* Whether level z of cell x, y is taken by something solid, or a door (IsBoxBlockedAt's 1 by 1 by 1). */
int e_cell_solid(int16_t x, int16_t y, int z);
/* A walker's step of dx, dy (a cell) from x, y, z, as the original's: at its level, or failing
 * that one up or one down, where it is clear and stood on (the ground, or a solid static's top):
 * so up and down stairs. E_STEP_MADE with x, y, z moved; E_STEP_DOOR when a door is in the way
 * (e_door_at it); else E_STEP_BLOCKED. */
#define E_STEP_BLOCKED 0
#define E_STEP_MADE 1
#define E_STEP_DOOR 2
int e_step(uint16_t tf, int16_t *x, int16_t *y, uint8_t *z, int dx, int dy);
/* A walker's body, for its steps: its footprint (cells west and north of where it stands) and
 * the levels it takes standing at 0. */
struct EBody {
	int8_t fx, fy;
	uint16_t levels;
	uint8_t swims;              /* of a type that swims and does not walk (e_swimmer) */
};
void e_body(uint16_t tf, struct EBody *b);
/* A type that swims and does not walk (MONSTERS.DAT's: fish, sea serpents, tentacles; four at
 * most): it stands and steps only at level 0, where all under it is water and nothing solid
 * is in it. Others cannot stand on water at all. */
void e_swimmer(int type);
/* e_step for a body; when through, into a door's cells as if it were open (E_STEP_DOOR, moved):
 * routes are planned so, as the original's. */
int e_step_body(const struct EBody *b, int16_t *x, int16_t *y, uint8_t *z, int dx, int dy, int through);
/* Whether a shape could stand at x, y, z: clear of solid statics, doors and solid ground, and
 * stood on something. */
int e_can_stand(uint16_t tf, int16_t x, int16_t y, uint8_t z);
/* The solid movers stand in the walkers' way, as the original's NPCs in its collision grid; the
 * walker stepping now (mover i, or -1 for none) is left out of its own way, as the original
 * takes it out of the grid for its steps. */
void e_mover_self(int i);
void e_mover_self_with(uint32_t mask);  /* movers left out with mover 0 while it is the walker */
void e_mover_place(int i, int16_t x, int16_t y, uint8_t z);     /* (its shape and frame kept) */
/* The cells (inclusive) of the chunks under the view and one round them: as the original's
 * collision grid covers only the world near the avatar, routes are planned within these. */
void e_near_window(int16_t *x0, int16_t *y0, int16_t *x1, int16_t *y1);
/* The avatar's step towards dx, dy (each -1 to 1), as the original's party step: that way, or
 * failing that an eighth to one side or the other. A shut door in the way opened when open_doors
 * (as if it were used): E_STEP_DOOR, not moved. */
int e_walk(uint16_t tf, int16_t *x, int16_t *y, uint8_t *z, int dx, int dy, int open_doors);
/* The door just ahead of a shape at x, y, z facing dx, dy (or beside that, or one further), to
 * use; or -1. */
int e_door_ahead(uint16_t tf, int16_t x, int16_t y, uint8_t z, int dx, int dy);

/* Routes (route.c), as the original plans them: a straight walk, along obstacles where that is
 * blocked (two walkers, one each way round), then straightened. Up to E_ROUTE_WAYS waypoints, the
 * last the goal; planned within e_near_window. */
#define E_ROUTE_WAYS 100
struct EWay {
	int16_t x, y;
	uint8_t z;
};
/* Ways a walker takes a door: walks through it as if open (planning), turns from it, or stops
 * at it (walking: the step is "taken" without moving, *door set, to open it). */
#define E_ROUTE_THROUGH 0
#define E_ROUTE_AVOID 1
#define E_ROUTE_STOP 2
/* A route for shape tf from x, y, z to tx, ty, tz, in at most limit steps searched: the count of
 * waypoints put in way (E_ROUTE_WAYS of room), or 0 when there is none. */
int e_route_plan(uint16_t tf, int16_t x, int16_t y, uint8_t z, int16_t tx, int16_t ty, uint8_t tz,
	int limit, struct EWay *way);
/* The same a part at a time: at most `most` steps tried a call (and the few of the one it is
 * then at), E_ROUTE_MORE while there is more to do: asked for again, the same, it goes on from
 * there (anything else asked, or the chunks held near the view others, it is begun again). One
 * plan is kept: e_route_plan, or a part of another, gives up the one under way; so does
 * e_route_drop (the world another: a game loaded). */
#define E_ROUTE_MORE (-1)
int e_route_part(uint16_t tf, int16_t x, int16_t y, uint8_t z, int16_t tx, int16_t ty, uint8_t tz,
	int limit, struct EWay *way, int most);
void e_route_drop(void);
/* A walker's step at tx, ty, tz as the original's: straight, else along the longer axis, else
 * the shorter. The way (0-7, north clockwise) taken, x, y, z moved; or -1. */
int e_route_step(uint16_t tf, int16_t *x, int16_t *y, uint8_t *z, int16_t tx, int16_t ty, uint8_t tz,
	int mode, int *door);
/* The way (0-7, north clockwise) of a step dx, dy; -1 for none. */
int e_way_of(int dx, int dy);

/* Doors. The door a shape standing at x, y, z would be in, or -1: a handle, kept while the game
 * runs, as is what has been done to the door. */
int e_door_at(uint16_t tf, int16_t x, int16_t y, uint8_t z);
/* Opens a shut door or shuts an open one, as the original (its type swapped for its other, turned
 * a quarter, some moved 3 cells; the frame's state flipped): 1. 0 when it is locked. */
int e_door_toggle(int door);
/* Whether the door is shut: in a wall, something solid past each end of it (as Exult tells). */
int e_door_shut(int door);
/* Whether a body at x, y, z would be in a door that is open (its leaf in the way: planned round,
 * not through). */
int e_open_door_at(const struct EBody *b, int16_t x, int16_t y, uint8_t z);
int e_door_opens_onto(const struct EBody *b, int16_t x, int16_t y, uint8_t z);
/* Where the door is now (its hot spot). */
void e_door_place(int door, int16_t *x, int16_t *y);

/* Movable items (as doors) the game looks for and changes: a bed, a chair, food. */
struct EThing {
	uint16_t tf;                /* type-frame word */
	int16_t x, y;               /* its hot spot's cell */
	uint8_t z;
};
/* Up to most items and objects of type within cells x0, y0 to x1, y1 (inclusive; only those in
 * e_near_window) into out: how many. */
int e_things(uint16_t type, int16_t x0, int16_t y0, int16_t x1, int16_t y1, struct EThing *out,
	int most);
/* Whether a fire or a field (types 825, 895, 900, 902, 756) is in the chunks over those cells,
 * as e_things looks: 0, and e_things would find none of them there. */
int e_fields_in(int16_t x0, int16_t y0, int16_t x1, int16_t y1);
/* The same, and past the chunks kept: the movable ones of regions read in already (the usecode's
 * FindNearby, as far as the original's: the ferry's horns across the water). */
int e_things_far(uint16_t type, int16_t x0, int16_t y0, int16_t x1, int16_t y1, struct EThing *out,
	int most);
/* For e_things_far's type: every thing that can be moved (its region's items: not the land's
 * own), but for eggs and their like, a barge's marker and what TFA calls transparent. What the
 * usecode's FindNearby for any type gives beside the people. */
#define E_THINGS_ANY 0xffff
/* A movable item made tf where it is (t too), kept so when its region is read again: 1; 0 when
 * it is not there (or not a movable item). */
int e_thing_set(struct EThing *t, uint16_t tf);
/* The same item (its number to the usecode kept) at level z where it is (t too): 1. */
int e_thing_lift(struct EThing *t, uint8_t z);
/* A movable item tf put into the world at x, y, z (kept so when its region is read again):
 * 1, with it in out (unless NULL); 0 when it cannot be. */
int e_thing_add(uint16_t tf, int16_t x, int16_t y, uint8_t z, struct EThing *out);
/* (one temporary, as the original's: gone once outside x0, y0 - x1, y1 when swept) */
int e_thing_add_temporary(uint16_t tf, int16_t x, int16_t y, uint8_t z, struct EThing *out);
void e_temporaries_sweep(int16_t x0, int16_t y0, int16_t x1, int16_t y1);
int e_thing_put(uint16_t tf, int16_t x, int16_t y, uint8_t z, uint8_t quality, struct EThing *out);   /* (with its quality) */
int e_type_weight(int type);            /* WGTVOL.DAT's weight (0: cannot be lifted) */
int e_shape_height(int type);           /* TFA's levels up */
void e_shape_footprint(uint16_t tf, int *fx, int *fy);  /* (its cells west and north of its place, turned as tf is) */
void e_view_corner(int16_t *x, int16_t *y);     /* the view's top left cell (as e_set_view) */
int e_world_reach(int16_t x, int16_t y, uint8_t z);     /* the avatar can reach it (CanAvatarReach) */
int e_world_eggs_under(int16_t x, int16_t y);   /* an item put down or taken up there: stepped-on eggs (1: one hatched) */
void e_world_kill_avatar(void);         /* (tests) the avatar killed, as combat kills it */
int e_world_avatar_down(void);          /* knocked out: lying, the pad not taken till it comes to */
void e_world_knock_avatar(int hp);      /* (tests) the avatar knocked out, at hp */
/* How many frames an object shape has (0: none, or a flat). */
int e_shape_frames(uint16_t type);
/* The item ahead of a shape at x, y, z facing dx, dy (as e_door_ahead looks: the cell ahead, either
 * side of it, past it) that wanted takes: 1 and it in out, else 0. */
/* What is drawn at view pixel sx, sy, the frontmost: 1, with mover set to its mover slot if it
 * is one (else -1); 0 when only the ground is, out holding its cell. */
int e_pick(int16_t sx, int16_t sy, struct EThing *out, int *mover);
int e_thing_ahead(int16_t x, int16_t y, uint8_t z, int dx, int dy, int (*wanted)(uint16_t tf),
	struct EThing *out);
/* A movable item's number for the usecode (1 on, kept while the game runs), or 0; and the item
 * a number is now: 1, or 0 when it is none (or gone). */
int e_thing_ref(const struct EThing *t);
int e_ref_thing(int ref, struct EThing *t);
/* A movable item's quality (a path marker's what to do), or -1 when it is not one there. */
int e_thing_quality(const struct EThing *t);
int e_thing_set_quality(const struct EThing *t, uint8_t quality);   /* (a world item's: 1 when set) */
/* A movable item taken out of the world, as eaten: 1; 0 when it is not there. */
int e_is_water(int x, int y);           /* the ground at x, y water (IsWater) */
int e_thing_remove(const struct EThing *t);

/* An NPC shape's type-frame word in a pose (frames 0-15 as the original's: 0 standing, 1 and 2
 * walking, 10 sitting, 11 bending, 13 lying) facing 0-3 (north, east, south, west): frames 0-15
 * face north, 16-31 south; east and west are those turned (0x8000). */
#define E_POSE_STAND 0
#define E_POSE_SIT 10
#define E_POSE_BEND 11
#define E_POSE_LIE 13
static inline uint16_t e_pose_frame(uint16_t type, int dir, int pose)
{
	uint16_t frame = (uint16_t) (pose + (dir == 2 || dir == 1 ? 16 : 0));

	return (uint16_t) (type | frame << 10 | (dir & 1 ? 0x8000 : 0));
}
/* ... walking, step n. */
static inline uint16_t e_walk_frame(uint16_t type, int dir, int n)
{
	static const uint8_t steps[4] = { 0, 1, 0, 2 };

	return e_pose_frame(type, dir, steps[n & 3]);
}

#endif
