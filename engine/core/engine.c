/* The engine test's core: the world view from the original's files (engine.h, engine/README.md).
 *
 * What is done per frame is kept small. The static layer is a ring of 4 by 3 chunk areas, 512 by
 * 384 pixels: each area holds a chunk's terrain and every static object over it, drawn once, in
 * an order worked out among those objects alone. The areas the view covers are drawn when it
 * reaches them (at the start); the next ones ahead of it a little each frame, before it does.
 * Each frame copies the ring under the view (one to four blits), and draws the movers with,
 * clipped to each, the statics in front of it.
 *
 * World: 3072 by 3072 cells of 8 by 8 pixels; 16 by 16 cells a chunk, 16 by 16 chunks a region,
 * 12 by 12 regions. An object stands with its hot spot at the bottom right of its footprint, cell
 * (x, y), and is drawn lifted 4 pixels up and left for each level of z.
 */
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "engine.h"

#define TILE_TYPES 150          /* types below are flat 8 by 8 tiles */
#define REGION_SLOTS 4         /* the chunks in use touch at most 2 by 2 */
#define REGION_ITEMS 4096
#ifndef CHUNK_SLOTS
#define CHUNK_SLOTS 36         /* the ring's 4 by 3 areas and those around them, 6 by 5 */
#endif
#define CHUNK_OBJECTS 96       /* cells with an object shape */
#define CHUNK_STATICS 224      /* its objects, all told */
#define AREA_OBJECTS 512       /* objects over one area */
#define AREA_EDGES 4096
/* How far a shape reaches from its hot spot: 63 pixels left or up (frame headers), more 4 a level
 * up to 15 lifted; 8 right or down. So only the chunk's own objects and those of the 8 around it
 * can draw over a chunk's area. */
#define REACH_BEFORE 123
#define REACH_AFTER 8
#define CHUNK_BINS 8
#define CHUNK_BIN_ENTRIES 1024

struct EStats e_stats;

static inline uint16_t rd16(const uint8_t *p) { return (uint16_t) (p[0] | p[1] << 8); }
static inline int16_t rds16(const uint8_t *p) { return (int16_t) rd16(p); }
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t) v; p[1] = (uint8_t) (v >> 8); }
static inline uint32_t rd32(const uint8_t *p)
{
	return (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

/* ---- memory: a bump store; the shape cache takes what is left ---- */

static uint8_t *mem_next, *mem_end;

int rnd(int n);                 /* (world.c's) */

static uint8_t mem_sealed;      /* the shapes' pool has what was left: no more to take */

static void *take(uint32_t n)
{
	uint8_t *p = mem_next;

	n = (n + 7) & ~(uint32_t) 7;
	if (mem_sealed) {
		/* (taken then, it lay in the pool, over the shapes there: a palette's table read at
		 * every change of light, a font's at every book) */
		eb_log("take: after the start\n");
		return NULL;
	}
	if ((uint32_t) (mem_end - mem_next) < n)
		return NULL;
	mem_next += n;
	return p;
}

/* ---- files ---- */

static char prefix_path[200];

static int16_t open_game_file(const char *name);    /* (below: ENGINE/ or GAMEDAT/ first) */

static int16_t open_file(const char *dir, const char *name)
{
	char path[240];

	snprintf(path, sizeof path, "%s%s/%s", prefix_path, dir, name);
	return plat_file_open(path, PLAT_FILE_READ);
}

static int read_at(int16_t f, uint32_t at, void *buf, uint32_t n)
{
	return plat_file_seek(f, (int32_t) at, PLAT_SEEK_SET) == (int32_t) at
		&& plat_file_read(f, buf, (int32_t) n) == (int32_t) n;
}

/* ---- the game's speech (engine.h) ---- */

static int16_t speech_file = -2;        /* (-2: not opened yet, -1: none) */
static uint32_t speech_count, speech_end;

int e_speech_play(int track)
{
	uint8_t b[32];

	if (speech_file == -2) {
		speech_file = open_file("STATIC", "U7SPEECH.SPC");
		if (speech_file >= 0 && read_at(speech_file, 0x54, b, 4))
			speech_count = b[0] | b[1] << 8 | (uint32_t) b[2] << 16 | (uint32_t) b[3] << 24;
	}
	if (speech_file < 0 || track < 0 || (uint32_t) track >= speech_count || !read_at(speech_file, 0x80 + 8 * (uint32_t) track, b, 8))
		return 0;
	uint32_t at = b[0] | b[1] << 8 | (uint32_t) b[2] << 16 | (uint32_t) b[3] << 24;
	uint32_t size = b[4] | b[5] << 8 | (uint32_t) b[6] << 16 | (uint32_t) b[7] << 24;
	/* (its sound block at 26: kind 1, its size, the time constant, unpacked) */
	if (size <= 33 || !read_at(speech_file, at, b, 32) || b[26] != 1 || b[31] != 0)
		return 0;
	uint32_t n = (b[27] | b[28] << 8 | (uint32_t) b[29] << 16) - 2, rate = 1000000 / (256 - b[30]);
	if (n > size - 32)
		n = size - 32;
	if (eb_speech(speech_file, at + 32, n, rate, 80) < 0) {
		plat_file_close(speech_file);   /* (none: the file let go, the text instead) */
		speech_file = -1;
		return 0;
	}
	speech_end = eb_blanks() + (uint32_t) ((uint64_t) n * 60 / rate);
	return 1;
}

int e_speech_playing(void)
{
	return (int32_t) (speech_end - eb_blanks()) > 0;
}

/* A flex file: an 80-byte title, its magic and count, then (offset, size) per entry at 0x80. */
struct Flex {
	int16_t f;
	uint16_t count;
	uint32_t *table;            /* offset, size, in host order */
};

static int flex_open(struct Flex *x, const char *dir, const char *name)
{
	uint8_t head[8], *raw;

	if ((x->f = open_file(dir, name)) < 0 || !read_at(x->f, 0x50, head, 8))
		return -1;
	x->count = (uint16_t) rd32(head + 4);
	if ((x->table = take(x->count * 8u)) == NULL)
		return -1;
	raw = (uint8_t *) x->table;
	if (!read_at(x->f, 0x80, raw, x->count * 8u))
		return -1;
	for (uint16_t i = 0; i < x->count * 2u; i++)
		x->table[i] = rd32(raw + i * 4);
	return 0;
}

/* A flex file opened again, its table as flex_open read it (the files are shut between uses: a
 * GameDrive keeps few open; and the table is taken once, at the start). */
static void drops_room(void);

static int flex_again(struct Flex *x, const char *dir, const char *name)
{
	if (x->table == NULL)
		return flex_open(x, dir, name);
	return (x->f = open_file(dir, name)) < 0 ? -1 : 0;
}

/* ---- the shapes' facts (TFA.DAT, type.h's bits) ---- */

struct Info {
	uint8_t height, fx, fy, cls, flags;
	uint8_t anim;               /* its animation's kind (TFA.DAT's last 512 bytes), when animated */
};
#define INFO_ANIMATED 1
#define INFO_TRANSLUCENT 2
#define INFO_SOLID 4
#define INFO_DOOR 8
#define INFO_LIGHT 16           /* it gives light (TFA's) */
#define INFO_WATER 32           /* (a flat's) water */
#define INFO_BARGE 64           /* a barge's part: moves with it */
#define INFO_STRANGE 128        /* TFA's strange movement (an NPC not turned as others) */
#define CLASS_NONE 0

static struct Info info[1024];
static uint8_t ceiling = 15;    /* statics and movers above it are not drawn (e_follow) */
static uint8_t palette[768];
static uint8_t cycled[768];     /* the palette shown: the world's, its cycling ranges turned */
static uint16_t *map;           /* chunk number of each of the 192 by 192 chunks */
static struct Flex shapes;
static struct Flex palettes;    /* PALETTES.FLX (its table read once: flex_again) */
static int16_t chunk_file;
static int16_t chunk_data = -1;  /* the dataset's chunks (engine.h), or -1 */

/* ---- the shape cache: a ring, the oldest shapes giving way; the movers' kept below it ---- */

#define SHAPE_QUEUE 1024
static const uint8_t *shape_at[1024] __attribute__((aligned(8)));  /* the GPU reads it */
static uint8_t *pool, *pool_next, *pool_pinned, *pool_end;
static struct Resident {
	uint16_t type;
	uint8_t *start;
} queue[SHAPE_QUEUE];
static uint16_t queue_head, queue_count;

static uint16_t evictions;      /* counts shapes given way */

static void evict_oldest(void)
{
	evictions++;
	shape_at[queue[queue_head].type] = NULL;
	queue_head = (uint16_t) ((queue_head + 1) % SHAPE_QUEUE);
	queue_count--;
}

/* ---- converting a shape's frames to the engine's runs (engine.h) ---- */

static uint8_t converted;           /* shapes is the dataset's: object shapes made already */
static uint8_t *raw_shape;          /* an object shape as read, before it is converted */
static uint32_t raw_shape_size;
/* A shape, read in if need be: a flat's frames as they are, an object's converted; NULL when it
 * has none or cannot fit. On a backend that draws as the CPU goes on, reading in waits for the
 * drawing first (its plat_file_read): a shape given way to may still be being drawn from. */
/* Room at pool_next for size bytes: the oldest shapes in the way give way. */
static void make_room(uint32_t size)
{
	/* (a shape about to give way: the drawing asked for so far done first. A backend that draws
	 * as the CPU goes on may be drawing from it, or looking it up in shape_at: the Jaguar's GPU
	 * does, for the movers) */
	if ((uint32_t) (pool_end - pool_next) < size || queue_count == SHAPE_QUEUE
		|| (queue_count > 0 && queue[queue_head].start >= pool_next && queue[queue_head].start < pool_next + size))
		eb_finish();
	if ((uint32_t) (pool_end - pool_next) < size) {
		/* past the end: the oldest there give way, and on from the start */
		while (queue_count > 0 && queue[queue_head].start >= pool_next)
			evict_oldest();
		pool_next = pool_pinned;
	}
	while (queue_count > 0 && queue[queue_head].start >= pool_next
		&& queue[queue_head].start < pool_next + size)
		evict_oldest();
	if (queue_count == SHAPE_QUEUE)
		evict_oldest();
}

static const uint8_t *load_shape(uint16_t type);

#ifdef ENGINE_STAGES_FILES
/* (for tests: the shapes used since the last look, and their bytes) */
static uint8_t used_mark[4096 / 8];
uint32_t e_used_shapes, e_used_bytes;
void e_used_reset(void)
{
	memset(used_mark, 0, sizeof used_mark);
	e_used_shapes = e_used_bytes = 0;
}
#endif

static const uint8_t *shape(uint16_t type)
{
#ifdef ENGINE_STAGES_FILES
	if (type < shapes.count && type < 4096 && !(used_mark[type >> 3] & (1 << (type & 7)))) {
		used_mark[type >> 3] |= (uint8_t) (1 << (type & 7));
		e_used_shapes++;
		e_used_bytes += shapes.table[type * 2 + 1];
	}
#endif

	if (type >= shapes.count || shape_at[type] != NULL)
		return type < shapes.count ? shape_at[type] : NULL;
	uint32_t t0 = eb_clock();
	const uint8_t *got = load_shape(type);
	e_stats.load_time += eb_clock() - t0;
	return got;
}

static const uint8_t *load_shape(uint16_t type)
{
	uint32_t at, raw, size;

	at = shapes.table[type * 2];
	raw = shapes.table[type * 2 + 1];
	if (raw == 0)
		return NULL;
	if ((type < TILE_TYPES || converted) && plat_file_direct != NULL && !e_little_endian()) {
		/* the dataset's, or a flat, in the backend's memory as it is: used there, not copied
		 * (never given way) */
		const uint8_t *direct = plat_file_direct(shapes.f, at, raw);
		if (direct != NULL && (type < TILE_TYPES || *(const uint32_t *) direct == raw)) {
			shape_at[type] = direct;
			e_stats.shape_loads++;
			return direct;
		}
	}
	if (type >= TILE_TYPES && converted) {
		/* the dataset's: read as it is */
		size = (raw + 7) & ~(uint32_t) 7;
		if (size > (uint32_t) (pool_end - pool_pinned))
			return NULL;
		make_room(size);
		if (!read_at(shapes.f, at, pool_next, raw)
			|| (e_little_endian() && !e_swap_shape(pool_next, raw, 1))
			|| *(const uint32_t *) pool_next != raw)
			return NULL;
	} else if (type >= TILE_TYPES) {
		if (raw > raw_shape_size || raw < 8 || !read_at(shapes.f, at, raw_shape, raw))
			return NULL;
		uint32_t first = rd32(raw_shape + 4);
		if (rd32(raw_shape) != raw || first < 8 || first > raw || (first & 3))
			return NULL;
		/* made in one go where it goes, room made for more than any real shape needs (1.94
		 * times the original's at most); else measured first */
		uint32_t bound = (raw * 2 + 2 * E_CONVERT_SLACK + 7) & ~(uint32_t) 7;
		size = 0;
		if (bound <= (uint32_t) (pool_end - pool_pinned)) {
			make_room(bound);
			size = eb_convert(raw_shape, raw, pool_next, bound);
		}
		if (size == 0) {
			if ((size = eb_convert(raw_shape, raw, NULL, 0)) == 0)
				return NULL;
			size = (size + 7) & ~(uint32_t) 7;
			if (size > (uint32_t) (pool_end - pool_pinned))
				return NULL;
			make_room(size);
			eb_convert(raw_shape, raw, pool_next, size + E_CONVERT_SLACK);
		}
		size = (size + 7) & ~(uint32_t) 7;
	} else {
		size = (raw + 7) & ~(uint32_t) 7;
		if (size > (uint32_t) (pool_end - pool_pinned))
			return NULL;
		make_room(size);
		if (!read_at(shapes.f, at, pool_next, raw))
			return NULL;
	}
	shape_at[type] = pool_next;
	queue[(queue_head + queue_count) % SHAPE_QUEUE].type = type;
	queue[(queue_head + queue_count) % SHAPE_QUEUE].start = pool_next;
	queue_count++;
	pool_next += size;
	e_stats.shape_loads++;
	e_stats.shape_bytes = (uint32_t) (pool_end - pool_pinned);
	return shape_at[type];
}

/* An object shape's frame: its box (int16 right, left, above, below), its first run after it. */
static const int16_t *frame_of(uint16_t type, uint16_t frame)
{
	const uint32_t *s = (const uint32_t *) shape(type);

	if (s == NULL || type < TILE_TYPES)
		return NULL;
	if ((frame + 1) * 4u >= s[1])
		return NULL;
	return (const int16_t *) ((const uint8_t *) s + s[1 + frame]);
}

/* ---- regions: the fixed (U7IFIX) and movable (U7IREG) items of a region, per chunk ---- */

struct Item {
	uint16_t tf;                /* type, frame << 10, mirrored 0x8000 */
	uint8_t x, y;               /* cell in the region */
	uint8_t z;
	uint8_t quality;            /* a movable one's (a path marker's number of what to do) */
};

struct Region {
	int16_t id;
	uint32_t age;               /* (32 bits: 16 came round every few hundred frames, and the
	                             * slots in use were then the first given up) */
	uint16_t start[257];
	struct Item *items;
};

static struct Region regions[REGION_SLOTS];
static uint32_t age_now;
static uint8_t *scratch;        /* a file's worth of bytes */
#define SCRATCH 32768

static void add_ifix(struct Region *r, uint16_t *n, const uint8_t *e, int count, int chunk)
{
	int bx = (chunk & 15) << 4, by = (chunk >> 4) << 4;

	for (int i = 0; i < count && *n < REGION_ITEMS; i++, e += 4) {
		struct Item *it = &r->items[(*n)++];
		it->x = (uint8_t) (bx + (e[0] >> 4));
		it->y = (uint8_t) (by + (e[0] & 15));
		it->z = e[1] & 15;
		it->tf = rd16(e + 2);
		it->quality = 0;
	}
}

static void doors_into(struct Region *r);
static void barge_found(int16_t x, int16_t y, const uint8_t *d);

static struct EEgg *eggs;       /* (in the pool: E_EGGS) */
static int neggs;

int e_eggs(struct EEgg **table)
{
	*table = eggs;
	return eggs != NULL ? neggs : 0;
}

/* The eggs that hatch once, hatched: gone from the world for good, as the original's are taken
 * out of it (and saved so). Each x | y << 12 | z << 24. The Black Gate has 310 such eggs; were
 * there more than the room here, the oldest would give way. */
#define EGGS_GONE 352
static uint32_t *eggs_gone;
static uint16_t neggs_gone, eggs_gone_next;

static int egg_is_gone(int x, int y, int z)
{
	uint32_t key = (uint32_t) x | (uint32_t) y << 12 | (uint32_t) z << 24;

	for (int k = 0; k < neggs_gone; k++)
		if (eggs_gone[k] == key)
			return 1;
	return 0;
}

void e_egg_gone(const struct EEgg *g)
{
	if (eggs_gone == NULL || egg_is_gone(g->x, g->y, g->z))
		return;
	if (neggs_gone < EGGS_GONE)
		eggs_gone_next = neggs_gone++;
	else
		eggs_gone_next = (uint16_t) ((eggs_gone_next + 1) % EGGS_GONE);
	eggs_gone[eggs_gone_next] = (uint32_t) g->x | (uint32_t) g->y << 12 | (uint32_t) g->z << 24;
}

int e_eggs_section(int k, struct ESection *s)
{
	if (k != 0 || eggs_gone == NULL)
		return 0;
	memcpy(s->tag, "EGGO", 4);
	s->size = sizeof eggs_gone[0];
	s->count = neggs_gone;
	s->most = EGGS_GONE;
	s->data = eggs_gone;
	return 1;
}

void e_eggs_loaded(void)
{
	neggs_gone = (uint16_t) e_save_count("EGGO");   /* (none in a save from before: all there) */
	eggs_gone_next = neggs_gone ? (uint16_t) (neggs_gone - 1) : 0;
}

/* Region id read in: 1 when eggs of it are in the table from an earlier reading. They are left
 * as they are, their states and their places among the others. (They were read again: all came
 * back as not yet met and last in the table, so what hatched hung on which regions the four
 * slots happened to hold. An egg in the near window was rolled again, hatched or not, with the
 * avatar standing by it, and the dice went to the eggs in another order.) */
static int eggs_of_region(int id)
{
	for (int j = 0; j < neggs; j++)
		if (eggs[j].region == id)
			return 1;
	return 0;
}

static uint8_t eggs_grown;      /* (some read in since the table was last put in order) */
/* Regions read with no room in the table for all their eggs: none of theirs was kept (a part
 * of a region's eggs would be taken for all of them from then on), and e_eggs_tidy reads them
 * again once there is room. Each its id and how many eggs it has. */
#define EGGS_OWED 6
static uint8_t eggs_owed_id[EGGS_OWED], eggs_owed_n[EGGS_OWED], neggs_owed;

static struct Region *region(int id)
{
	struct Region *r = NULL, *old = &regions[0];
	char name[16];
	int16_t f;
	int32_t len;
	uint16_t n = 0;

	for (int i = 0; i < REGION_SLOTS; i++) {
		if (regions[i].id == id) {
			regions[i].age = ++age_now;
			return &regions[i];
		}
		if (regions[i].age < old->age)
			old = &regions[i];
	}
	r = old;
	r->id = (int16_t) id;
	r->age = ++age_now;
	uint32_t t_region = eb_clock();

	/* fixed items: a flex of 256 entries, one a chunk, of 4-byte records; and the movable ones:
	 * 256 trees, one a chunk, of records by length (6, 12, 18; 0 or 1 ends a level), whose
	 * containers' contents follow them a level down (not drawn) */
	uint16_t fixedStart[257];
	uint8_t *fixed = NULL;
	snprintf(name, sizeof name, "U7IFIX%02X", id);
	if (chunk_data < 0 && (f = open_file("STATIC", name)) >= 0) {
		len = plat_file_length(f);
		if (len > 0x80 + 256 * 8 && len <= SCRATCH && read_at(f, 0, scratch, (uint32_t) len))
			fixed = scratch;
		plat_file_close(f);
	}
	struct Item *items = r->items;
	uint16_t ireg = 0;
	static struct Item movable[REGION_ITEMS];
	/* (the scratch is done with once the files are read: merged into it, by chunk) */
	struct Item *merged = (struct Item *) scratch;
	snprintf(name, sizeof name, "U7IREG%02X", id);
	uint16_t movableStart[257];
	memset(movableStart, 0, sizeof movableStart);
	if (fixed != NULL) {
		for (int c = 0; c < 256; c++) {
			fixedStart[c] = n;
			uint32_t at = rd32(fixed + 0x80 + c * 8), size = rd32(fixed + 0x84 + c * 8);
			if (size && at + size <= (uint32_t) len)
				add_ifix(r, &n, fixed + at, (int) (size / 4), c);
		}
		fixedStart[256] = n;
	} else {
		for (int c = 0; c <= 256; c++)
			fixedStart[c] = 0;
	}
	/* the fixed ones are now items[0..n); read the movable ones beside, then merge per chunk */
	/* the dataset's (a new game's, with its NPC.DAT) or the save's */
	int eggs_kept = eggs != NULL && eggs_of_region(id), eggs_before = neggs, eggs_wanted = 0;
	if ((f = open_game_file(name)) >= 0) {
		len = plat_file_length(f);
		if (len > 0 && len <= SCRATCH && read_at(f, 0, scratch, (uint32_t) len)) {
			/* one run of records for the whole region, each in the chunk its cell is in; a
			 * container's contents follow it, ended by a 0 or 1 */
			static uint8_t in_chunk[REGION_ITEMS];
			int32_t i = 0;
			int depth = 0;
			while (i < len) {
				uint8_t l = scratch[i++];
				if (l == 0 || l == 1) {
					if (depth > 0)
						depth--;
					continue;
				}
				const uint8_t *d = scratch + i;
				i += l;
				if (i > len)
					break;
				if (depth == 0 && l == 12 && info[rd16(d + 2) & 0x3ff].cls == 7 && eggs != NULL && !eggs_kept
					&& !egg_is_gone(id % 12 * 256 + d[0], id / 12 * 256 + d[1], d[9] >> 4)) {
					/* an egg: its record kept (with no room for it, none of the region's: below) */
					eggs_wanted++;
					if (neggs < E_EGGS) {
						struct EEgg *g = &eggs[neggs++];
						eggs_grown = 1;
						g->x = (int16_t) (id % 12 * 256 + d[0]);
						g->y = (int16_t) (id / 12 * 256 + d[1]);
						g->z = d[9] >> 4;
						g->bits = rd16(d + 4);
						g->chance = d[6];
						g->data1 = rd16(d + 7);
						g->data2 = rd16(d + 10);
						g->region = (uint8_t) id;
						g->state = 0;
						g->frame = (uint8_t) (rd16(d + 2) >> 10 & 31);
						g->wait = 0;
					}
				}
				if (depth == 0 && l == 12 && info[rd16(d + 2) & 0x3ff].cls == 9)
					barge_found((int16_t) (id % 12 * 256 + d[0]), (int16_t) (id / 12 * 256 + d[1]), d);
				if (depth == 0 && ireg < REGION_ITEMS) {
					struct Item *it = &movable[ireg];
					it->x = d[0];
					it->y = d[1];
					it->tf = rd16(d + 2);
					it->z = (l == 6 ? d[4] : d[9]) >> 4;
					it->quality = l == 6 ? d[5] : l == 12 && info[it->tf & 0x3ff].cls == 6 ? d[7]
						: l == 18 && (it->tf & 0x3ff) == 761
						? (uint8_t) e_book_read(d, (uint32_t) (id + 1) << 20 | (uint32_t) i) : 0;
					in_chunk[ireg++] = (uint8_t) ((d[1] >> 4) * 16 + (d[0] >> 4));
				}
				/* contents follow only a type whose class has them (the original's
				 * CLASS_CONTENTS: containers, 6, and bodies, 12 and 13), not an egg's data */
				uint8_t cls = info[rd16(d + 2) & 0x3ff].cls;
				if (l >= 12 && rd16(d + 4) != 0 && (cls == 6 || cls == 12 || cls == 13))
					depth++;
			}
			/* by chunk, as they came within each (merged, below, lent for it) */
			struct Item *sorted = merged;
			for (uint16_t k = 0; k < ireg; k++)
				movableStart[in_chunk[k] + 1]++;
			for (int c = 0; c < 256; c++)
				movableStart[c + 1] = (uint16_t) (movableStart[c + 1] + movableStart[c]);
			for (uint16_t k = 0; k < ireg; k++)
				sorted[movableStart[in_chunk[k]]++] = movable[k];
			for (int c = 256; c > 0; c--)
				movableStart[c] = movableStart[c - 1];
			movableStart[0] = 0;
			memcpy(movable, sorted, ireg * sizeof *movable);
		}
		plat_file_close(f);
	}
	if (neggs - eggs_before < eggs_wanted) {
		/* (no room for all the region's eggs: none kept, and it is owed them) */
		int o = 0;
		neggs = eggs_before;
		while (o < neggs_owed && eggs_owed_id[o] != id)
			o++;
		if (o < EGGS_OWED) {
			eggs_owed_id[o] = (uint8_t) id;
			eggs_owed_n[o] = (uint8_t) (eggs_wanted > 255 ? 255 : eggs_wanted);
			if (o == neggs_owed)
				neggs_owed++;
		} else
			e_stats.eggs_lost += (uint32_t) eggs_wanted;    /* (more owed than can be noted) */
	}
	movableStart[256] = ireg;
	/* items: per chunk, its fixed ones then its movable ones */
	uint16_t m = 0;
	for (int c = 0; c < 256; c++) {
		r->start[c] = m;
		for (uint16_t k = fixedStart[c]; k < fixedStart[c + 1] && m < REGION_ITEMS; k++)
			merged[m++] = items[k];
		for (uint16_t k = movableStart[c]; k < movableStart[c + 1] && m < REGION_ITEMS; k++)
			merged[m++] = movable[k];
	}
	r->start[256] = m;
	memcpy(items, merged, m * sizeof *items);
	doors_into(r);
	e_stats.region_time += eb_clock() - t_region;
	return r;
}

/* ---- chunks: their cell words, and their static objects ---- */

static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* A static object: its type-frame word, the cell of its hot spot, its level, and its picture's
 * rectangle in world pixels (inclusive). */
struct Static {
	uint16_t tf;
	int16_t x, y;
	uint8_t z, flat;
	int16_t r[4];               /* x0, y0, x1, y1 */
	uint8_t fx, fy, height;     /* its footprint: cells west and north of x, y; levels up */
	uint8_t solid;              /* solid, not a door: its levels make a ceiling (e_follow) */
};

/* A static's footprint, from its shape's facts (turned if it is). */
static void set_footprint(struct Static *s)
{
	const struct Info *in = &info[s->tf & 0x3ff];

	s->fx = s->tf & 0x8000 ? in->fy : in->fx;
	s->fy = s->tf & 0x8000 ? in->fx : in->fy;
	s->height = in->height;
	s->flat = in->height == 0;
	/* doors (the original keeps them apart) do not make a ceiling */
	s->solid = (in->flags & (INFO_SOLID | INFO_DOOR)) == INFO_SOLID;
}

struct Chunk {
	int16_t cx, cy;
	uint32_t age;
	uint8_t nobj, built;
	uint16_t nstatic;
	uint16_t nfixed;            /* of them, those in the bins (the rest looked through) */
	int16_t reach[4];           /* the box round all their pictures (x0, y0, x1, y1) */
	uint32_t flats[5];          /* the flat types its cells use, a bit each */
	uint8_t cells[512];
	uint8_t obj[CHUNK_OBJECTS]; /* cells with a shape of class none: objects at z 0 */
	struct Static *statics;     /* its objects: those cells', its fixed items, its movable ones */
	/* its statics by where their pictures lie: 8 by 8 bins of 32 pixels from 120 pixels left of
	 * and above the chunk, as far as its objects reach (REACH_BEFORE, REACH_AFTER) */
	uint16_t bin_start[CHUNK_BINS * CHUNK_BINS + 1];
	uint8_t *bin_list;
	/* collision, as the original's grid: per cell the levels solid statics take, those doors
	 * take, and whether the ground is solid (water, rock); made when first asked for */
	uint16_t *solid_at, *door_at;
	uint16_t ground[16];        /* a row each, a bit a cell (x & 15) */
	uint16_t *mover_at;         /* the levels solid movers take, per cell (stamped, below) */
	uint8_t grid_ok;
	/* what its statics are, for those looking for one: a bit for each type's low five bits, and
	 * whether any is a door, or has a sound of its own (chunk_reach; most chunks have none of what is sought) */
	uint8_t has_door, has_ambient;
	uint8_t has_field, spare;   /* a fire or a field, of those an NPC standing in is hurt by (e_fields_in) */
	uint32_t kinds;
};

static struct Chunk *chunks;
static uint8_t *chunk_slot;     /* per chunk of the world, its slot + 1, or 0 */
static uint8_t movers_dirty = 1; /* a mover has moved: their levels to be stamped again */
static uint16_t chunk_gen[CHUNK_SLOTS]; /* per slot, counts the chunks given it: statics moved */

static void eggs_turn(int a, int b)
{
	for (b--; a < b; a++, b--) {
		struct EEgg t = eggs[a];
		eggs[a] = eggs[b];
		eggs[b] = t;
	}
}

/* The table put in order of region, a region's eggs as they were (their file's order). The
 * eggs coming into the window in one tick are rolled, and hatched, in the table's order, and a
 * region's eggs are put in last when it is read: without this the order was that of the
 * readings, which hangs on what the slots hold (after a long way one egg hatched with four
 * region slots and its neighbour with five). Each run out of place is turned into its place:
 * three reversals. */
static void eggs_in_order(void)
{
	for (int j = 1; j < neggs; ) {
		if (eggs[j].region >= eggs[j - 1].region) {
			j++;
			continue;
		}
		int e = j + 1, at = 0;
		while (e < neggs && eggs[e].region == eggs[j].region)
			e++;
		while (eggs[at].region <= eggs[j].region)
			at++;
		eggs_turn(at, j);
		eggs_turn(j, e);
		eggs_turn(at, e);
		j = e;
	}
}

/* The table looked after, before the eggs are stepped (kind_eggs: here, where none is being
 * stepped, as it moves them). Put in order when some were read in. And room kept: once it is
 * within two regions' worth of full, the eggs of regions no longer about are given up, a
 * region at a time: those no region slot holds, with no chunk in the chunk slots (a chunk held
 * is not read again, so neither is its region: its eggs must stay) and no egg in the near
 * window. Out of the window an egg keeps nothing (it is not yet met there), and they are read
 * again with their region when a chunk of it is. Nothing gave them up but a jump or a load
 * before: the map has 2700 eggs (75 the most in a region, some 20 the mean) and the table 384,
 * so a long way on foot or by ship filled it, and the regions come to after had no eggs: no
 * monsters, no music, no teleports, till the next jump or load. A region read with no room for
 * all its eggs (three dense ones read in one tick round a corner) is read again here once
 * there is. */
void e_eggs_tidy(void)
{
	uint8_t keep[32];
	int16_t wx0, wy0, wx1, wy1;
	int k = 0, owed = neggs_owed;

	if (!eggs_grown && !owed)
		return;
	if (eggs_grown) {
		eggs_grown = 0;
		eggs_in_order();
	}
	if (!owed && neggs <= E_EGGS - 160)
		return;
	memset(keep, 0, sizeof keep);
	e_near_window(&wx0, &wy0, &wx1, &wy1);
	for (int i = 0; i < REGION_SLOTS; i++)
		if (regions[i].id >= 0)
			keep[regions[i].id >> 3 & 31] |= (uint8_t) (1u << (regions[i].id & 7));
	for (int i = 0; i < CHUNK_SLOTS; i++)
		if (chunks[i].cx >= 0 && chunks[i].cy >= 0 && chunks[i].cx < 192 && chunks[i].cy < 192) {
			int id = (chunks[i].cy >> 4) * 12 + (chunks[i].cx >> 4);
			keep[id >> 3] |= (uint8_t) (1u << (id & 7));
		}
	for (int j = 0; j < neggs; j++)
		if (eggs[j].x >= wx0 && eggs[j].x <= wx1 && eggs[j].y >= wy0 && eggs[j].y <= wy1)
			keep[eggs[j].region >> 3] |= (uint8_t) (1u << (eggs[j].region & 7));
	for (int j = 0; j < neggs; j++)
		if (keep[eggs[j].region >> 3] >> (eggs[j].region & 7) & 1)
			eggs[k++] = eggs[j];
	neggs = k;
	/* those owed their eggs: one no longer about forgotten (they come with its next chunk),
	 * one there is still no room for left owed, the others read again (their slots given up
	 * first: a region held is not read) */
	neggs_owed = 0;
	for (int o = 0; o < owed; o++) {
		int id = eggs_owed_id[o], n = eggs_owed_n[o];
		if (!(keep[id >> 3] >> (id & 7) & 1))
			continue;
		if (E_EGGS - neggs < n) {
			eggs_owed_id[neggs_owed] = (uint8_t) id;
			eggs_owed_n[neggs_owed++] = (uint8_t) n;
			e_stats.eggs_lost += (uint32_t) n;      /* (about, and stepped without its eggs) */
			continue;
		}
		for (int i = 0; i < REGION_SLOTS; i++)
			if (regions[i].id == id) {
				regions[i].id = -1;
				regions[i].age = 0;
			}
		region(id);
	}
	if (eggs_grown) {
		eggs_grown = 0;
		eggs_in_order();
	}
}

static int chunk_record(struct Chunk *k);

/* The chunk's cells, read in if need be, the least lately used giving way. */
static struct Chunk *chunk(int cx, int cy)
{
	struct Chunk *k, *old = &chunks[0];
	uint8_t slot = chunk_slot[cy * 192 + cx];

	if (slot != 0) {
		k = &chunks[slot - 1];
		k->age = ++age_now;
		return k;
	}
	for (int i = 1; i < CHUNK_SLOTS; i++)
		if (chunks[i].age < old->age)
			old = &chunks[i];
	k = old;
	if (k->cx >= 0)
		chunk_slot[k->cy * 192 + k->cx] = 0;
	chunk_gen[k - chunks]++;
	chunk_slot[cy * 192 + cx] = (uint8_t) (k - chunks + 1);
	k->cx = (int16_t) cx;
	k->cy = (int16_t) cy;
	k->age = ++age_now;
	k->nobj = 0;
	k->built = 0;
	k->grid_ok = 0;
	memset(k->mover_at, 0, 256 * 2);
	movers_dirty = 1;
	k->nstatic = 0;
	memset(k->flats, 0, sizeof k->flats);
	uint32_t t_cells = eb_clock();
	/* (its cells are its type's, never changed: copied from a chunk held of the same type, as
	 * open country's grass mostly is, rather than read from the card, a seek each) */
	uint16_t type = map[cy * 192 + cx];
	const struct Chunk *same = NULL;
	for (int i = 0; i < CHUNK_SLOTS && same == NULL; i++)
		if (&chunks[i] != k && chunks[i].cx >= 0 && chunks[i].cy >= 0
			&& map[chunks[i].cy * 192 + chunks[i].cx] == type)
			same = &chunks[i];
	if (same != NULL) {
		memcpy(k->cells, same->cells, 512);
		e_stats.cells_copied++;
	} else if (!read_at(chunk_file, type * 512u, k->cells, 512))
		memset(k->cells, 0, 512);
	e_stats.cells_time += eb_clock() - t_cells;
	if (chunk_data >= 0) {
		/* the dataset's record: what the cells hold, and the fixed statics, binned */
		if (!chunk_record(k)) {
			k->nstatic = k->nfixed = 0;
			memset(k->bin_start, 0, sizeof k->bin_start);
		}
		return k;
	}
	for (int i = 0; i < 256; i++) {
		uint16_t type = rd16(k->cells + i * 2) & 0x3ff;
		if (type < TILE_TYPES)
			k->flats[type >> 5] |= 1UL << (type & 31);
		else if (info[type].cls == CLASS_NONE && k->nobj < CHUNK_OBJECTS)
			k->obj[k->nobj++] = (uint8_t) i;
	}
	return k;
}

/* The picture's rectangle of an object at a cell and level, from its frame's header; 0 when the
 * shape or frame is missing. */
static int picture_rect(uint16_t tf, int x, int y, int z, int16_t r[4])
{
	const int16_t *f = frame_of(tf & 0x3ff, (tf >> 10) & 31);
	int16_t right, left, above, below, px, py;

	if (f == NULL)
		return 0;
	right = f[0];
	left = f[1];
	above = f[2];
	below = f[3];
	if (tf & 0x8000) {
		int16_t t = left; left = above; above = t;
		t = right; right = below; below = t;
	}
	px = (int16_t) (x * 8 + 7 - z * 4);
	py = (int16_t) (y * 8 + 7 - z * 4);
	r[0] = (int16_t) (px - left);
	r[1] = (int16_t) (py - above);
	r[2] = (int16_t) (px + right);
	r[3] = (int16_t) (py + below);
	return 1;
}

/* A shape's box over all its frames, from the hot spot: right, left, above, below (as a frame's
 * header has them, unflipped); worked out once a shape. */
static int16_t (*shape_box)[4];
static uint8_t *shape_boxed;

static const int16_t *box_of(uint16_t type)
{
	if (!shape_boxed[type]) {
		const uint32_t *s = (const uint32_t *) shape(type);
		int16_t *b = shape_box[type];
		b[0] = b[1] = b[2] = b[3] = 0;
		if (s != NULL && type >= TILE_TYPES) {
			uint32_t frames = (s[1] - 4) / 4;
			for (uint32_t f = 0; f < frames; f++) {
				const int16_t *h = (const int16_t *) ((const uint8_t *) s + s[1 + f]);
				for (int i = 0; i < 4; i++)
					if (h[i] > b[i])
						b[i] = h[i];
			}
		}
		shape_boxed[type] = 1;
	}
	return shape_box[type];
}

/* The chunk with its statics listed, in the chunk's own order. */
/* ---- the dataset's chunks (engine.h): a chunk's fixed statics, binned ---- */

static inline uint16_t be16(const uint8_t *p) { return (uint16_t) (p[0] << 8 | p[1]); }
static inline void put_be16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t) (v >> 8);
	p[1] = (uint8_t) v;
}

/* Into k: its record's statics and bins. 0 when it cannot be read. */
static int chunk_record(struct Chunk *k)
{
	uint8_t at[8];
	uint32_t idx = (uint32_t) k->cy * 192 + (uint32_t) k->cx, from, size;

	if (!read_at(chunk_data, E_CHUNKS_TABLE + idx * 4, at, 8))
		return 0;
	from = (uint32_t) be16(at) << 16 | be16(at + 2);
	size = ((uint32_t) be16(at + 4) << 16 | be16(at + 6)) - from;
	if (size < E_CHUNK_HEAD || size > SCRATCH || !read_at(chunk_data, from, scratch, size))
		return 0;
	uint16_t n = be16(scratch), nl = be16(scratch + 2);
	const uint8_t *p = scratch + E_CHUNK_HEAD;
	if (n > CHUNK_STATICS || nl > CHUNK_BIN_ENTRIES
		|| size < E_CHUNK_HEAD + n * (uint32_t) E_CHUNK_STATIC + nl)
		return 0;
	for (int i = 0; i < 5; i++)
		k->flats[i] = (uint32_t) be16(scratch + 4 + i * 4) << 16 | be16(scratch + 6 + i * 4);
	for (int b = 0; b <= CHUNK_BINS * CHUNK_BINS; b++)
		k->bin_start[b] = be16(scratch + 24 + b * 2);
	if (!e_little_endian())
		memcpy(k->statics, p, n * (uint32_t) E_CHUNK_STATIC);
	else
		for (uint16_t i = 0; i < n; i++, p += E_CHUNK_STATIC) {
			struct Static *s = &k->statics[i];
			s->tf = be16(p);
			s->x = (int16_t) be16(p + 2);
			s->y = (int16_t) be16(p + 4);
			s->z = p[6];
			s->flat = p[7];
			for (int j = 0; j < 4; j++)
				s->r[j] = (int16_t) be16(p + 8 + j * 2);
			s->fx = p[16];
			s->fy = p[17];
			s->height = p[18];
			s->solid = p[19];
		}
	memcpy(k->bin_list, scratch + E_CHUNK_HEAD + n * (uint32_t) E_CHUNK_STATIC, nl);
	k->nstatic = k->nfixed = n;
	return 1;
}

static struct Chunk *chunk_statics_now(int cx, int cy);

uint32_t e_chunk_record(int cx, int cy, uint8_t *out)
{
	const struct Chunk *k = chunk_statics_now(cx, cy);
	uint16_t nl = k->bin_start[CHUNK_BINS * CHUNK_BINS];
	uint8_t *p = out + E_CHUNK_HEAD;

	if (nl > CHUNK_BIN_ENTRIES)
		nl = CHUNK_BIN_ENTRIES;
	put_be16(out, k->nstatic);
	put_be16(out + 2, nl);
	for (int i = 0; i < 5; i++) {
		put_be16(out + 4 + i * 4, (uint16_t) (k->flats[i] >> 16));
		put_be16(out + 6 + i * 4, (uint16_t) k->flats[i]);
	}
	for (int b = 0; b <= CHUNK_BINS * CHUNK_BINS; b++)
		put_be16(out + 24 + b * 2, k->bin_start[b]);
	for (uint16_t i = 0; i < k->nstatic; i++, p += E_CHUNK_STATIC) {
		const struct Static *s = &k->statics[i];
		put_be16(p, s->tf);
		put_be16(p + 2, (uint16_t) s->x);
		put_be16(p + 4, (uint16_t) s->y);
		p[6] = s->z;
		p[7] = s->flat;
		for (int j = 0; j < 4; j++)
			put_be16(p + 8 + j * 2, (uint16_t) s->r[j]);
		p[16] = s->fx;
		p[17] = s->fy;
		p[18] = s->height;
		p[19] = s->solid;
	}
	memcpy(p, k->bin_list, nl);
	return (uint32_t) (p - out) + nl;
}

static struct Chunk *chunk_statics(int cx, int cy)
{
	uint8_t slot = chunk_slot[cy * 192 + cx];

	if (slot != 0 && chunks[slot - 1].built) {
		chunks[slot - 1].age = ++age_now;
		return &chunks[slot - 1];
	}
	uint32_t t0 = eb_clock();
	struct Chunk *k = chunk_statics_now(cx, cy);
	e_stats.chunk_time += eb_clock() - t0;
	return k;
}

/* The box round all of a chunk's statics' pictures (empty: x0 > x1). */
/* The types with a sound of their own (e_ambient_tick's). */
static uint8_t ambient_types[128];

static int is_ambient(int type)
{
	if (ambient_types[0] == 0) {
		static const uint16_t t[] = { 551, 553, 630, 739, 782, 825, 895, 612, 613, 632, 699, 736, 751,
			808, 834, 875, 907, 911, 918, 1012, 1020, 1022, 334, 335, 695, 252, 893, 794, 157, 776, 777,
			779, 305, 234, 235, 236, 237, 238, 239, 240, 241, 242, 243, 244, 245, 711, 934, 941, 755, 767,
			770, 337, 748, 769, 900, 902, 768, 1010, 547, 548, 559, 562, 168, 230, 786, 529, 494, 389, 391 };
		for (unsigned k = 0; k < sizeof t / sizeof t[0]; k++)
			ambient_types[t[k] >> 3] |= (uint8_t) (1 << (t[k] & 7));
		ambient_types[0] |= 1;  /* (type 0: none; the table made) */
	}
	return type != 0 && (ambient_types[type >> 3] >> (type & 7) & 1);
}

static void chunk_reach(struct Chunk *k)
{
	int16_t x0 = 32767, y0 = 32767, x1 = -32768, y1 = -32768;

	uint32_t kinds = 0;
	uint8_t door = 0, sounding = 0, field = 0;

	for (uint16_t i = 0; i < k->nstatic; i++) {
		const int16_t *r = k->statics[i].r;
		uint16_t type = k->statics[i].tf & 0x3ff;
		kinds |= (uint32_t) 1 << (type & 31);
		if (type == 825 || type == 895 || type == 900 || type == 902 || type == 756)
			field = 1;
		if (info[type].flags & INFO_DOOR)
			door = 1;
		if (is_ambient(type))
			sounding = 1;
		if (r[0] < x0) x0 = r[0];
		if (r[1] < y0) y0 = r[1];
		if (r[2] > x1) x1 = r[2];
		if (r[3] > y1) y1 = r[3];
	}
	k->reach[0] = x0;
	k->reach[1] = y0;
	k->reach[2] = x1;
	k->reach[3] = y1;
	k->kinds = kinds;
	k->has_door = door;
	k->has_ambient = sounding;
	k->has_field = field;
}

static struct Chunk *chunk_statics_now(int cx, int cy)
{
	struct Chunk *k = chunk(cx, cy);

	if (k->built)
		return k;
	struct Region *r = region((cy >> 4) * 12 + (cx >> 4));
	int c = (cy & 15) * 16 + (cx & 15);
	int rx = (cx >> 4) << 8, ry = (cy >> 4) << 8;
	int n = k->nobj + r->start[c + 1] - r->start[c];

	/* with the dataset, the fixed ones are in (chunk()), and the region gave the movable ones
	 * alone; the chunk's own objects are among the fixed */
	k->nstatic = chunk_data >= 0 ? k->nfixed : 0;
	for (int i = 0; i < n && k->nstatic < CHUNK_STATICS; i++) {
		struct Static *s = &k->statics[k->nstatic];
		if (i < k->nobj) {
			int cell = k->obj[i];
			s->tf = rd16(k->cells + cell * 2);
			s->x = (int16_t) (cx * 16 + (cell & 15));
			s->y = (int16_t) (cy * 16 + (cell >> 4));
			s->z = 0;
		} else {
			struct Item *it = &r->items[r->start[c] + i - k->nobj];
			s->tf = it->tf;
			s->x = (int16_t) (rx + it->x);
			s->y = (int16_t) (ry + it->y);
			s->z = it->z;
		}
		if ((s->tf & 0x3ff) < TILE_TYPES || !picture_rect(s->tf, s->x, s->y, s->z, s->r))
			continue;
		/* the markers the original blanks (HideMarkerShapes: eggs, path markers, ...): kept, to
		 * be found, but drawn nowhere */
		uint16_t type = s->tf & 0x3ff;
		if (type == 275 || type == 200 || type == 961 || type == 607) {
			s->r[0] = s->r[1] = 32767;
			s->r[2] = s->r[3] = -32768;
		}
		set_footprint(s);
		k->nstatic++;
	}
	if (chunk_data >= 0) {
		chunk_reach(k);
		k->built = 1;
		return k;
	}
	k->nfixed = k->nstatic;
	/* the bins: counts, starts, the lists, the starts back */
	int16_t ox = (int16_t) (cx * 128 - 120), oy = (int16_t) (cy * 128 - 120);
	memset(k->bin_start, 0, sizeof k->bin_start);
	for (int pass = 0; pass < 2; pass++) {
		if (pass == 1) {
			uint16_t sum = 0;
			for (int b = 0; b < CHUNK_BINS * CHUNK_BINS; b++) {
				uint16_t c = k->bin_start[b];
				k->bin_start[b] = sum;
				sum = (uint16_t) (sum + c);
			}
			k->bin_start[CHUNK_BINS * CHUNK_BINS] = sum;
		}
		for (uint16_t i = 0; i < k->nstatic; i++) {
			const int16_t *r = k->statics[i].r;
			int bx0 = clampi((r[0] - ox) >> 5, 0, CHUNK_BINS - 1);
			int bx1 = clampi((r[2] - ox) >> 5, 0, CHUNK_BINS - 1);
			int by0 = clampi((r[1] - oy) >> 5, 0, CHUNK_BINS - 1);
			int by1 = clampi((r[3] - oy) >> 5, 0, CHUNK_BINS - 1);
			for (int by = by0; by <= by1; by++)
				for (int bx = bx0; bx <= bx1; bx++) {
					uint16_t *b = &k->bin_start[by * CHUNK_BINS + bx];
					if (pass == 0)
						(*b)++;
					else if (*b < CHUNK_BIN_ENTRIES)
						k->bin_list[(*b)++] = (uint8_t) i;
				}
		}
	}
	for (int b = CHUNK_BINS * CHUNK_BINS; b > 0; b--)
		k->bin_start[b] = k->bin_start[b - 1];
	k->bin_start[0] = 0;
	chunk_reach(k);
	k->built = 1;
	return k;
}

/* The chunk's statics whose pictures overlap q (x0, y0, x1, y1), each once, standing or flat as
 * asked, by their place in the chunk's list; how many, up to max. */
static int chunk_find(const struct Chunk *k, const int16_t q[4], int flat, uint8_t *out, int max)
{
	/* (most chunks asked do not reach the box: that first, before the bins are worked out) */
	if (q[2] < k->reach[0] || q[3] < k->reach[1] || q[0] > k->reach[2] || q[1] > k->reach[3])
		return 0;
	int16_t ox = (int16_t) (k->cx * 128 - 120), oy = (int16_t) (k->cy * 128 - 120);
	if (q[2] < ox || q[3] < oy || q[0] >= ox + CHUNK_BINS * 32 || q[1] >= oy + CHUNK_BINS * 32)
		return 0;
	int bx0 = clampi((q[0] - ox) >> 5, 0, CHUNK_BINS - 1), bx1 = clampi((q[2] - ox) >> 5, 0, CHUNK_BINS - 1);
	int by0 = clampi((q[1] - oy) >> 5, 0, CHUNK_BINS - 1), by1 = clampi((q[3] - oy) >> 5, 0, CHUNK_BINS - 1);
	int n = 0;

	if ((bx1 - bx0 + 1) * (by1 - by0 + 1) > 4) {
		/* a large query (an area): the list itself, in order, is quicker than many bins */
		for (uint16_t i = 0; i < k->nstatic && n < max; i++) {
			const int16_t *r = k->statics[i].r;
			if (k->statics[i].flat == flat && r[0] <= q[2] && q[0] <= r[2] && r[1] <= q[3]
				&& q[1] <= r[3])
				out[n++] = (uint8_t) i;
		}
		return n;
	}
	for (int by = by0; by <= by1; by++)
		for (int bx = bx0; bx <= bx1; bx++) {
			int b = by * CHUNK_BINS + bx;
			for (uint16_t p = k->bin_start[b]; p < k->bin_start[b + 1]; p++) {
				uint8_t i = k->bin_list[p];
				const int16_t *r = k->statics[i].r;
				if (k->statics[i].flat != flat || r[0] > q[2] || q[0] > r[2] || r[1] > q[3]
					|| q[1] > r[3])
					continue;
				/* only in the bin holding the overlap's top-left corner */
				int x = r[0] > q[0] ? r[0] : q[0], y = r[1] > q[1] ? r[1] : q[1];
				if (clampi((x - ox) >> 5, 0, CHUNK_BINS - 1) != bx
					|| clampi((y - oy) >> 5, 0, CHUNK_BINS - 1) != by)
					continue;
				int at = n < max ? n++ : max - 1;
				while (at > 0 && out[at - 1] > i) {
					out[at] = out[at - 1];
					at--;
				}
				out[at] = i;
			}
		}
	/* those not binned (the movable ones, with the dataset's chunks), after: later in the list */
	for (uint16_t i = k->nfixed; i < k->nstatic && n < max; i++) {
		const int16_t *r = k->statics[i].r;
		if (k->statics[i].flat == flat && r[0] <= q[2] && q[0] <= r[2] && r[1] <= q[3]
			&& q[1] <= r[3])
			out[n++] = (uint8_t) i;
	}
	return n;
}

/* The same for both kinds at once (standing to out_s, flat to out_f; their counts to n): one look
 * through the list where chunk_find would take two, when the box is a large one. */
static void chunk_find_both(const struct Chunk *k, const int16_t q[4], uint8_t *out_s, uint8_t *out_f,
	int max, int16_t n[2])
{
	n[0] = n[1] = 0;
	if (q[2] < k->reach[0] || q[3] < k->reach[1] || q[0] > k->reach[2] || q[1] > k->reach[3])
		return;
	int16_t ox = (int16_t) (k->cx * 128 - 120), oy = (int16_t) (k->cy * 128 - 120);
	if (q[2] < ox || q[3] < oy || q[0] >= ox + CHUNK_BINS * 32 || q[1] >= oy + CHUNK_BINS * 32)
		return;
	int bx0 = clampi((q[0] - ox) >> 5, 0, CHUNK_BINS - 1), bx1 = clampi((q[2] - ox) >> 5, 0, CHUNK_BINS - 1);
	int by0 = clampi((q[1] - oy) >> 5, 0, CHUNK_BINS - 1), by1 = clampi((q[3] - oy) >> 5, 0, CHUNK_BINS - 1);

	if ((bx1 - bx0 + 1) * (by1 - by0 + 1) <= 4) {
		n[0] = (int16_t) chunk_find(k, q, 0, out_s, max);
		n[1] = (int16_t) chunk_find(k, q, 1, out_f, max);
		return;
	}
	const struct Static *st = k->statics;
	int ns = 0, nf = 0;
	for (uint16_t i = 0; i < k->nstatic; i++, st++) {
		const int16_t *r = st->r;
		if (r[0] > q[2] || q[0] > r[2] || r[1] > q[3] || q[1] > r[3])
			continue;
		if (st->flat == 1) {
			if (nf < max)
				out_f[nf++] = (uint8_t) i;
		} else if (st->flat == 0 && ns < max)
			out_s[ns++] = (uint8_t) i;
	}
	n[0] = (int16_t) ns;
	n[1] = (int16_t) nf;
}

/* ---- order: among the objects over one area, or a mover and those near it ---- */

struct Local {
	const struct Static *s;
	int16_t r[4];               /* picture: x0, y0, x1, y1 */
	int16_t cx0, cx1, cy0, cy1; /* footprint, cells, inclusive */
	uint8_t z0, z1;             /* levels: bottom, top (bottom + height) */
	uint8_t mark;
	uint8_t hidden;             /* under occluders (occ_hidden): sorted but not drawn */
	uint16_t pred;              /* first of its "drawn before" list */
};

static void make_local(struct Local *l, const struct Static *s)
{
	l->s = s;
	memcpy(l->r, s->r, sizeof l->r);
	l->cx1 = s->x;
	l->cx0 = (int16_t) (s->x - s->fx);
	l->cy1 = s->y;
	l->cy0 = (int16_t) (s->y - s->fy);
	l->z0 = s->z;
	l->z1 = (uint8_t) (s->z + s->height);
}

static inline int overlaps(const int16_t *a, int16_t x0, int16_t y0, int16_t x1, int16_t y1)
{
	return a[0] <= x1 && x0 <= a[2] && a[1] <= y1 && y0 <= a[3];
}

/* ---- occlusion, as the original's (IsItemOccluded): the types OCCLUDE.DAT names (roofs, walls)
 * raise a depth mask of half cells over their footprints seen from above (x * 2 - z), a layer a
 * step up-left for each step of their height; a shape is not drawn at all when its box's two
 * top corners, its middle and its two bottom corners all lie under the mask (each at its own
 * level). It hides what the sort alone would show through a roof (a statue under one whose top
 * reaches the roof's level, in front of it by footprint). An area of the ring has a mask of its
 * own (occ_mask) over what is drawn there; a mover, a list of the occluders near it. ---- */
static uint8_t *occluders;      /* OCCLUDE.DAT: a bit a type; NULL: none read */
#define OCCLUDERS MOVER_CANDS
#define MASK_SIDE 128           /* half cells: 512 pixels */
static uint8_t *occ_mask;       /* MASK_SIDE by MASK_SIDE at most (loc_pairs' room); NULL: none */
static int16_t mask_x, mask_y, mask_w, mask_h;   /* its first half cell, and size */

struct Occ {
	int16_t x, y;               /* its footprint's first half cell (west, north), seen from above */
	uint8_t w, l, z, top;       /* half cells across and down; level; height less one */
};

static inline int is_occluder(const struct Static *s)
{
	int t = s->tf & 0x3ff;

	return occluders != NULL && (occluders[t >> 3] >> (t & 7) & 1);
}

static void occ_make(struct Occ *o, const struct Static *s)
{
	int w = (s->fx + 1) * 2, l = (s->fy + 1) * 2;

	o->x = (int16_t) (s->x * 2 - s->z - w);
	o->y = (int16_t) (s->y * 2 - s->z - l);
	o->w = (uint8_t) w;
	o->l = (uint8_t) l;
	o->z = s->z;
	o->top = (uint8_t) (s->height ? s->height - 1 : 0);
}

/* Half cell (x, y) under one of them, deeper than level t. */
static int occ_covers(const struct Occ *o, int n, int x, int y, int t)
{
	for (; n > 0; n--, o++) {
		int step = o->w < o->l ? o->w : o->l, ox = o->x, oy = o->y, z = o->z;
		for (int i = 0; i <= o->top; i += step, ox -= step, oy -= step, z += step)
			if (z > t && x >= ox && x < ox + o->w && y >= oy && y < oy + o->l)
				return 1;
	}
	return 0;
}

/* The mask over half cells x0, y0 to x1, y1 (as far as it can), nothing raised. */
static void mask_clear(int x0, int y0, int x1, int y1)
{
	mask_x = (int16_t) x0;
	mask_y = (int16_t) y0;
	mask_w = (int16_t) (x1 - x0 + 1 < MASK_SIDE ? x1 - x0 + 1 : MASK_SIDE);
	mask_h = (int16_t) (y1 - y0 + 1 < MASK_SIDE ? y1 - y0 + 1 : MASK_SIDE);
	memset(occ_mask, 0, (size_t) mask_w * (size_t) mask_h);
}

/* An occluder raised into the mask: each layer of it to its level. */
static void mask_raise(const struct Occ *o)
{
	int step = o->w < o->l ? o->w : o->l, ox = o->x - mask_x, oy = o->y - mask_y, z = o->z;

	for (int i = 0; i <= o->top; i += step, ox -= step, oy -= step, z += step) {
		int x0 = ox < 0 ? 0 : ox, x1 = ox + o->w > mask_w ? mask_w : ox + o->w;
		int y0 = oy < 0 ? 0 : oy, y1 = oy + o->l > mask_h ? mask_h : oy + o->l;
		for (int y = y0; y < y1; y++) {
			uint8_t *m = occ_mask + y * mask_w;
			for (int x = x0; x < x1; x++)
				if (m[x] < z)
					m[x] = (uint8_t) z;
		}
	}
}

static int mask_covers(int x, int y, int t)
{
	x -= mask_x;
	y -= mask_y;
	return x >= 0 && y >= 0 && x < mask_w && y < mask_h && occ_mask[y * mask_w + x] > t;
}

/* Its box's five points under the occluders: the list's (n of them) or, with o NULL, the mask's. */
static int occ_hidden(const struct Occ *o, int n, const struct Static *s)
{
	if (n == 0)
		return 0;
	int h = s->height ? s->height - 1 : 0, w = (s->fx + 1) * 2 + h, l = (s->fy + 1) * 2 + h;
	int x = s->x * 2 - s->z - w, y = s->y * 2 - s->z - l, z = s->z;

	if (o == NULL)
		return mask_covers(x, y, z + h) && mask_covers(x + w, y, z + h)
			&& mask_covers(x + w - w / 2, y + l / 2, z + h - h / 2)
			&& mask_covers(x, y + l, z) && mask_covers(x + w, y + l, z);
	return occ_covers(o, n, x, y, z + h) && occ_covers(o, n, x + w, y, z + h)
		&& occ_covers(o, n, x + w - w / 2, y + l / 2, z + h - h / 2)
		&& occ_covers(o, n, x, y + l, z) && occ_covers(o, n, x + w, y + l, z);
}

/* ---- translucent shapes (blood, glass, glows): XFORM.TBL's 17 tables, as the original's
 * LoadXformTables and DrawFrameTranslucent have them. A translucent shape's pixel 254 - i is
 * not a colour but table i (i 0-16, pixels 238-254): the pixel under it looked up there; its
 * other pixels as they are. Drawn here, by the 68000, after the backend's drawing so far
 * (eb_finish): they are few and small. ---- */
#define XFORMS 17
static uint8_t *xforms;         /* XFORMS tables of 256, or NULL: drawn as other shapes */

static void open_xforms(void)
{
	uint8_t *t = take(XFORMS * 256);
	if (t == NULL)
		return;
	for (int i = 0; i < XFORMS; i++)
		if (e_flex_read("STATIC", "XFORM.TBL", i, t + i * 256, 256) != 256)
			return;
	/* (black is E_BLACK here on both sides of a table, the file's 0: each table's 0s made
	 * E_BLACK and its entry for E_BLACK, which no pixel of the file's is, its entry for 0. A
	 * blender may then look a pixel up as it is: the Jaguar's GPU does, blend_gpu.s) */
	for (int i = 0; i < XFORMS * 256; i++)
		if (t[i] == 0)
			t[i] = E_BLACK;
	for (int i = 0; i < XFORMS; i++)
		t[i * 256 + E_BLACK] = t[i * 256];
	xforms = t;
}

/* Translucent colour c over colour under (E_BLACK being 0: the table's). */
static inline uint8_t blend(uint8_t c, uint8_t under)
{
	uint8_t b = xforms[(254 - c) * 256 + (under == E_BLACK ? 0 : under)];
	return b == 0 ? E_BLACK : b;
}

/* (Each run clipped once and its first pixel's place worked out once: a multiplication and four
 * compares a pixel were a quarter of what an area cost the 68000 to build.) */
static void draw_translucent(struct ESurface *dst, const int16_t clip[4], const uint32_t *runs,
	int16_t x, int16_t y, int flipped)
{
	const int16_t pitch = (int16_t) dst->pitch;

	eb_finish();                /* (first, as draw_blended has it: eb_blend is "after eb_finish()", and the Jaguar tops up the speech's ring there) */
#ifndef E_NO_STATIC_BLEND       /* (a measurement: the 68000's, as it was) */
	/* the backend's, one not turned: the Jaguar's GPU, given the clip as its surface (a patch of
	 * fire fields, each flame's part drawn again ten times a second with the flames over it:
	 * the 68000 blending them a pixel at a time gave a frame every three seconds there) */
	if (!flipped && clip[0] <= clip[2] && clip[1] <= clip[3]) {
		struct ESurface part = *dst;
		part.pixels = dst->pixels + clip[1] * pitch + clip[0];
		if (eb_blend(&part, runs, (int16_t) (x - clip[0]), (int16_t) (y - clip[1]), xforms,
			(int16_t) (clip[2] - clip[0] + 1), (int16_t) (clip[3] - clip[1] + 1)))
			return;
	}
#endif
	for (uint32_t h; (h = *runs++) != 0;) {
		int across = E_RUN_ACROSS(h), along = E_RUN_ALONG(h), len = (int) E_RUN_LENGTH(h);
		const uint8_t *px = (const uint8_t *) runs;
		int fill = h & E_RUN_FILL;
		runs += fill ? 1 : (len + 3) / 4;
		/* its pixels in the clip: i0 to i1 of them, from (fx, fy) along the row, or down the
		 * column when flipped */
		int i0 = 0, i1 = len - 1, fx, fy;
		if (flipped) {
			fx = x + across;
			fy = y + along;
			if (fx < clip[0] || fx > clip[2])
				continue;
			if (fy < clip[1])
				i0 = clip[1] - fy;
			if (fy + i1 > clip[3])
				i1 = clip[3] - fy;
		} else {
			fx = x + along;
			fy = y + across;
			if (fy < clip[1] || fy > clip[3])
				continue;
			if (fx < clip[0])
				i0 = clip[0] - fx;
			if (fx + i1 > clip[2])
				i1 = clip[2] - fx;
		}
		if (i0 > i1)
			continue;
		int step = flipped ? pitch : 1;
		uint8_t *to = dst->pixels + (int16_t) (flipped ? fy + i0 : fy) * pitch + (flipped ? fx : fx + i0);
		if (fill) {
			uint8_t c = px[0];
			if (c >= 255 - XFORMS && c <= 254) {
				const uint8_t *t = xforms + (254 - c) * 256;
				for (int i = i0; i <= i1; i++, to += step) {
					uint8_t under = *to, b = t[under == E_BLACK ? 0 : under];
					*to = b == 0 ? E_BLACK : b;
				}
			} else
				for (int i = i0; i <= i1; i++, to += step)
					*to = c;
		} else {
			px += i0;
			for (int i = i0; i <= i1; i++, to += step) {
				uint8_t c = *px++;
				*to = c >= 255 - XFORMS && c <= 254 ? blend(c, *to) : c;
			}
		}
	}
}

/* Draws a static into dst, world pixel (ox, oy) at dst's (0, 0), clipped. */
static uint32_t anim_tick;      /* the animation's ticks (the original's renderer's) */

/* The frame a static shows: an animated one of kind 0 (or 14, a quarter as fast) stepped on by
 * the animation's tick (the original's RendererState::frame), else its own. */
static int shown_frame(const struct Static *s)
{
	int type = s->tf & 0x3ff, frame = s->tf >> 10 & 31;

	if (!(info[type].flags & INFO_ANIMATED) || (info[type].anim != 0 && info[type].anim != 14))
		return frame;
	int n = e_shape_frames((uint16_t) type);
	return n > 1 ? (int) ((frame + (info[type].anim == 14 ? anim_tick >> 2 : anim_tick)) % (uint32_t) n) : frame;
}

static void draw_static(struct ESurface *dst, const int16_t clip[4], const struct Static *s,
	int16_t ox, int16_t oy)
{
	const int16_t *f = frame_of(s->tf & 0x3ff, (uint16_t) shown_frame(s));

	if (f == NULL)
		return;
	int16_t x = (int16_t) (s->x * 8 + 7 - s->z * 4 - ox), y = (int16_t) (s->y * 8 + 7 - s->z * 4 - oy);
	if (xforms != NULL && (info[s->tf & 0x3ff].flags & INFO_TRANSLUCENT))
		draw_translucent(dst, clip, (const uint32_t *) (f + 4), x, y, (s->tf & 0x8000) != 0);
	else
		eb_shape(dst, clip, (const uint32_t *) (f + 4), x, y, (s->tf & 0x8000) != 0);
}

/* ---- the ring of areas ---- */

#ifndef RING_AX
#define RING_AX 4
#define RING_AY 3
#endif
#define RING_W (RING_AX * 128)
#define RING_H (RING_AY * 128)
static struct ESurface ring;
static int16_t ring_ax[RING_AX * RING_AY], ring_ay[RING_AX * RING_AY];
static uint8_t ring_top[RING_AX * RING_AY];   /* the highest level among an area's statics */
static uint8_t ring_stale[RING_AX * RING_AY]; /* drawn for another ceiling: to be drawn again */
/* read by the GPU in longs: 4-byte aligned (the 68000's compiler gives 2) */
static struct EFlat flat_table[E_FLAT_TYPES] __attribute__((aligned(8)));

static struct Local *loc;
static uint16_t nloc;
static uint32_t *loc_pairs;
static uint16_t *loc_preds, *loc_order, nlocorder;

static void visit(uint16_t i)
{
	/* depth first, what lies behind first; a cycle is cut where it closes */
	if (loc[i].mark)
		return;
	loc[i].mark = 1;
	for (uint16_t k = loc[i].pred; k < loc[i + 1].pred; k++)
		visit(loc_preds[k]);
	loc_order[nlocorder++] = i;
}

/* Draws area (ax, ay) into its place in the ring: the chunk's terrain, then every static over
 * it, the flat ones first in the chunks' order, then the standing ones in order. */
/* An area object's picture and footprint, for comparing (order_of()'s, inline in draw_area). */
static struct Edge {
	int16_t x0, x1, y0, y1;
	int16_t cx0, cx1, cy0, cy1;
	uint8_t z0, z1;
	uint16_t pad;
} edges[AREA_OBJECTS];

/* ---- animation (the original's, as its renderer paints): the animated statics of each area in
 * the ring, noted as it is drawn; each animation tick (about ten a second) each steps its frame
 * by its type's kind (TFA.DAT), and where what it shows has changed its part of the ring is drawn
 * again (tiles and statics there, in order): the ring stays a picture to copy. ---- */

#ifndef ANIMS                   /* (-DANIMS=2: a test, nearly every area with animated statics one of "many") */
#define ANIMS 16
#endif
static struct {
	uint8_t n;
	uint8_t many;               /* more than can be noted each (anim_many): 1, 2 with their part to draw */
	int16_t all[4];             /* (many: the part of the area they are in, all of them) */
	struct { uint16_t chunk, gen, idx; uint8_t shown; } a[ANIMS];
} anims[RING_AX * RING_AY];
static uint32_t anim_due;       /* animation ticks not yet drawn */
static uint8_t anim_changed;    /* a static's frame was changed where it stands (frame_changed): its part to draw */

/* An animated static's part of its area, kept: the box round all its frames (whole cells, in the
 * area) and what is drawn there, in order, each a chunk of the nine round the area (the high
 * byte) and a static of it (the low). Its part is drawn again each time it steps, ten times a
 * second: finding and ordering what lies there anew each time took four fifths of a frame by
 * Trinsic's gate (two pennants: 4 frames a second, 20 without them). The list holds while the
 * chunks' statics and the ceiling are as they were (kept_serial). */
#define ANIM_ITEMS 2048
struct AnimKept {
	uint32_t epoch;             /* its area's kept_serial when it was made (0: none) */
	int16_t box[4];
	uint16_t list;              /* its items' place in anim_items */
	uint8_t n;
	uint8_t boxed;              /* box is worked out (for as long as the static is this slot's) */
};
/* (each slot's ANIMS, then one a slot for an area with too many to note each: anim_many) */
#define ANIM_KEPTS (RING_AX * RING_AY * (ANIMS + 1))
static struct AnimKept *anim_kept;      /* [ANIM_KEPTS] */
static uint16_t *anim_items;
static uint16_t anim_items_used;
static uint16_t *anim_rec;      /* draw_area_part to note what it draws here (NULL: not) */
static const int16_t *anim_only;        /* draw_area_part to draw in this box alone (below) */

/* Whether a static is drawn in the box: its picture over it; an animated one always (its
 * picture's box is its first frame's). */
static int in_only(const struct Static *s, const int16_t only[4])
{
	return (info[s->tf & 0x3ff].flags & INFO_ANIMATED) != 0
		|| (s->r[0] <= only[2] && only[0] <= s->r[2] && s->r[1] <= only[3] && only[1] <= s->r[3]);
}
static int anim_rec_n, anim_rec_max;

static void anim_note(int slot, struct Chunk *n, int idx)
{
	if (anims[slot].n < ANIMS) {
		int k = anims[slot].n++;
		anims[slot].a[k].chunk = (uint16_t) (n - chunks);
		anims[slot].a[k].gen = chunk_gen[n - chunks];
		anims[slot].a[k].idx = (uint16_t) idx;
		anims[slot].a[k].shown = (uint8_t) shown_frame(&n->statics[idx]);
		if (anim_kept != NULL) {
			anim_kept[slot * ANIMS + k].epoch = 0;
			anim_kept[slot * ANIMS + k].boxed = 0;
		}
	}
#ifndef E_NO_ANIM_MANY          /* (a measurement: as it was, those past ANIMS left out) */
	else
		anims[slot].many = 1;       /* (anim_many, once the area is drawn) */
#endif
}

/* (the animation's own dice: 0 to n - 1) */
static int anim_rnd(int n)
{
	static uint32_t seed = 12345;
	seed = seed * 1103515245u + 12345u;
	return n > 0 ? (int) ((seed >> 16) % (uint32_t) n) : 0;
}

/* A stateful kind's frame a step on (the original's paintItem): its new frame. */
static int anim_step(int kind, int frame, int n)
{
	switch (kind) {
	case 2: if (anim_rnd(100) >= 25) break;      /* fall through */
	case 1: frame = frame + 1 >= n ? 0 : frame + 1; break;
	case 5: if (frame) frame = frame + 1 >= n ? 0 : frame + 1; else if (anim_rnd(100) < 5) frame = 1; break;
	case 6: frame = anim_rnd(n); break;
	case 7: if (anim_rnd(100) < 5) frame ^= 1; break;
	case 8: frame = e_world_minutes() / 60; if (frame > n - 1) frame = n - 1; break;
	case 9: frame = frame == n - 1 && n >= 8 ? n - 8 : frame + 1; break;
	case 10: frame = frame == n - 1 && n >= 6 ? n - 6 : frame + 1; break;
	case 11: if (frame && ++frame >= n) frame = 1; break;
	case 12: if (!(anim_tick & 3) && ++frame >= n) frame = 0; break;
	case 13: if (frame < n - 1) frame++; break;
	}
	return frame < 0 ? 0 : frame >= n ? n - 1 : frame;
}

/* A chunk's flats in the cache, the tiles' table pointing at them. A chunk uses a few of the 150:
 * by its words' bits set, not a shift for each type. Where a flat is read in, the cache's oldest
 * shape gives way, and that may be a flat this very loop looked up a moment before, its table
 * entry then pointing at another shape's pixels (squares of the wrong ground, on the PC; the
 * Jaguar's flats lie in the GameDrive's memory and never give way): so again, till a pass reads
 * none in. */
static void flats_ready(const struct Chunk *k)
{
	for (int pass = 0; pass < 4; pass++) {
		uint32_t loads = e_stats.shape_loads;
		for (int w = 0; w < (E_FLAT_TYPES + 31) / 32; w++) {
			uint32_t bits = k->flats[w];
			for (int t = w * 32; bits != 0; t++, bits >>= 1)
				if (bits & 1) {
					const uint8_t *p = shape((uint16_t) t);
					flat_table[t].pixels = p;
					flat_table[t].frames = p != NULL ? shapes.table[t * 2 + 1] / 64 : 0;
				}
		}
		if (e_stats.shape_loads == loads)
			break;
	}
}

static void draw_area_part(int ax, int ay, const int16_t part[4], int full);
struct AnimKept;
static int draw_area_kept(int ax, int ay, const struct AnimKept *kp);
static void anim_many(int slot, int ax, int ay);
static uint32_t kept_serial(int slot, struct Chunk *const near[9]);
static void nine_chunks(int ax, int ay, struct Chunk *near[9]);

#ifdef E_CHECK_PARTS
/* A check (the PC's build with -DE_CHECK_PARTS): after a part of area ax, ay was drawn again, the
 * whole area drawn anew beside it; the two should be the same picture. Says where they are not,
 * and leaves the ring as the part's drawing made it. U7_PARTS=old in the environment: the parts
 * drawn the long way each time (no lists kept).
 *
 * A plan under way is kept through the check's drawing and goes on after it (check_keep). The
 * drawing uses the plan's store and began it again: with an animated static checked every tick
 * or two beside it, a plan never reached its end, and the areas of the view that waited for one
 * stayed as they were while the view stood (a door shown shut that was open, sixty frames on),
 * which the build without the check does not do. */
#include <stdio.h>
#include <stdlib.h>
static int check_planning(void);
static void check_keep(int ax, int ay, int keep);
static int check_part(int ax, int ay, const char *how, int type, const int16_t part[4])
{
	static uint8_t was[128 * 128];
	static unsigned long checks, bad;
	uint8_t *at = ring.pixels + (ay % RING_AY * 128) * RING_W + ax % RING_AX * 128;
	const int16_t whole[4] = { (int16_t) (ax * 128), (int16_t) (ay * 128), (int16_t) (ax * 128 + 127),
		(int16_t) (ay * 128 + 127) };
	int n = 0, x0 = 128, y0 = 128, x1 = -1, y1 = -1, planned = check_planning();

	eb_finish();
	for (int y = 0; y < 128; y++)
		memcpy(was + y * 128, at + y * RING_W, 128);
	if (planned)
		check_keep(ax, ay, 1);
	draw_area_part(ax, ay, whole, 0);
	eb_finish();
	/* (within the part: outside it, other animated statics may be a step behind) */
	for (int y = part[1] - whole[1]; y <= part[3] - whole[1]; y++)
		for (int x = part[0] - whole[0]; x <= part[2] - whole[0]; x++)
			if (was[y * 128 + x] != at[y * RING_W + x]) {
				n++;
				if (x < x0) x0 = x;
				if (x > x1) x1 = x;
				if (y < y0) y0 = y;
				if (y > y1) y1 = y;
			}
	/* (U7_CHECK_DUMP=n: every nth that differs written, chk-ax-ay-count.pgm, as it was beside anew) */
	if (n != 0 && getenv("U7_CHECK_DUMP") != NULL && bad % (unsigned long) atoi(getenv("U7_CHECK_DUMP")) == 0) {
		char name[64];
		snprintf(name, sizeof name, "chk-%d-%d-%lu.pgm", ax, ay, bad + 1);
		FILE *f = fopen(name, "wb");
		if (f != NULL) {
			fprintf(f, "P5 256 128 255\n");
			for (int y = 0; y < 128; y++) {
				fwrite(was + y * 128, 1, 128, f);
				fwrite(at + y * RING_W, 1, 128, f);
			}
			fclose(f);
		}
	}
	for (int y = 0; y < 128; y++)
		memcpy(at + y * RING_W, was + y * 128, 128);
	if (planned)
		check_keep(ax, ay, 0);
	checks++;
	if (n != 0) {
		bad++;
		fprintf(stderr, "PARTCHECK %s: area %d,%d type %d part %d,%d-%d,%d: %d pixels differ, %d,%d-%d,%d "
			"(%lu of %lu)\n", how, ax, ay, type, part[0] - whole[0], part[1] - whole[1], part[2] - whole[0],
			part[3] - whole[1], n, x0, y0, x1, y1, bad, checks);
	}
	return n;
}
#define CHECK_PART(how, part) ((void) check_part(ax, ay, how, type, part))
/* And (U7_CHECK_VIEW set): each area in view, where the view shows it, against the area drawn
 * anew, once the animated statics are drawn. */
static int in_ring(int ax, int ay);
static int check_stale(int ax, int ay);
static void check_view(int ax0, int ay0, int ax1, int ay1, const int16_t view[4])
{
	if (getenv("U7_CHECK_VIEW") == NULL)
		return;                 /* (with a plan under way too: check_part keeps it) */
	for (int ay = ay0; ay <= ay1; ay++)
		for (int ax = ax0; ax <= ax1; ax++) {
			int16_t wx = (int16_t) (ax * 128), wy = (int16_t) (ay * 128);
			int16_t part[4] = { view[0] > wx ? view[0] : wx, view[1] > wy ? view[1] : wy,
				view[2] < wx + 127 ? view[2] : (int16_t) (wx + 127), view[3] < wy + 127 ? view[3] : (int16_t) (wy + 127) };
			/* (not one drawn for another ceiling or before an item changed, its turn to come) */
			if (ax < 192 && ay < 192 && in_ring(ax, ay) && part[0] <= part[2] && part[1] <= part[3]
				&& !check_stale(ax, ay))
				(void) check_part(ax, ay, "view", -1, part);
		}
}
#define CHECK_VIEW() check_view(ax0, ay0, ax1, ay1, seen)
#else
#define CHECK_PART(how, part) ((void) 0)
#define CHECK_VIEW() ((void) 0)
#endif

/* A static's picture box (world pixels) at a frame, into box (grown to hold it). */
static void grow_box(const struct Static *s, int frame, int16_t box[4])
{
	const int16_t *f = frame_of(s->tf & 0x3ff, (uint16_t) frame);
	if (f == NULL)
		return;
	int hx = s->x * 8 + 7 - s->z * 4, hy = s->y * 8 + 7 - s->z * 4, turned = (s->tf & 0x8000) != 0;
	int x0 = hx - (turned ? f[3] : f[1]), y0 = hy - (turned ? f[1] : f[2]);
	int x1 = hx + (turned ? f[2] : f[0]), y1 = hy + (turned ? f[0] : f[3]);
	if (x0 < box[0]) box[0] = (int16_t) x0;
	if (y0 < box[1]) box[1] = (int16_t) y0;
	if (x1 > box[2]) box[2] = (int16_t) x1;
	if (y1 > box[3]) box[3] = (int16_t) y1;
}

/* A part of area ax, ay (slot) that an animated static steps in drawn again: from its kept list
 * (kp: its box is the part) while that holds, else the long way, in the whole area's order, with
 * what is drawn noted as its list from now on. kp NULL: no lists (no room for them), the long
 * way each time. type: the static's, for the check's words. */
static void anim_draw(int slot, int ax, int ay, int type, struct AnimKept *kp, const int16_t part[4])
{
	int16_t wx = (int16_t) (ax * 128), wy = (int16_t) (ay * 128);

	(void) type;
	if (kp == NULL) {
		draw_area_part(ax, ay, part, 0);
		CHECK_PART("long", part);
		return;
	}
	if (kp->epoch != 0 && draw_area_kept(ax, ay, kp)) {
		CHECK_PART("kept", part);
		return;
	}
	/* drawn the long way, in the whole area's order, what is drawn noted: its list from now on */
	kp->epoch = 0;
	if (anim_items_used > ANIM_ITEMS - 255) {
		/* (the lists' room full of lists given up since: all begun again. While there is not room
		 * for the longest list there can be, 255 items: begun again only at 32 left, a list of
		 * more than was left was not kept and the room not begun again either, and its part was
		 * drawn the long way at every tick for as long as the view stood there. Each such drawing
		 * begins the plan under way again: no plan was ever ready, and the view's areas waiting
		 * for one, drawn for another ceiling, stayed as they were) */
		for (int i = 0; i < ANIM_KEPTS; i++)
			anim_kept[i].epoch = 0;
		anim_items_used = 0;
	}
	anim_rec = anim_items + anim_items_used;
	anim_rec_max = ANIM_ITEMS - anim_items_used < 255 ? ANIM_ITEMS - anim_items_used : 255;
	anim_rec_n = 0;
	{
		const int16_t whole[4] = { wx, wy, (int16_t) (wx + 127), (int16_t) (wy + 127) };
		anim_only = part;
		draw_area_part(ax, ay, whole, 0);
		anim_only = NULL;
	}
	anim_rec = NULL;
	CHECK_PART("listed", part);
	if (anim_rec_n <= anim_rec_max) {
		kp->list = anim_items_used;
		kp->n = (uint8_t) anim_rec_n;
		struct Chunk *near[9];
		nine_chunks(ax, ay, near);
		kp->epoch = kept_serial(slot, near);
		anim_items_used = (uint16_t) (anim_items_used + anim_rec_n);
	}
}

/* A chunk's animated statics stepped, all of them (for an area with too many to note each): 1
 * if one of them shows another frame for it. before: the animation's tick as it was (those of
 * kind 0 and 14 show their frame by the tick, and are not stepped). */
static int anim_step_chunk(struct Chunk *k, uint32_t steps, uint32_t before)
{
	int changed = 0;

	for (int i = 0; i < k->nstatic; i++) {
		struct Static *st = &k->statics[i];
		int type = st->tf & 0x3ff;
		if (!(info[type].flags & INFO_ANIMATED))
			continue;
		int kind = info[type].anim, n = e_shape_frames((uint16_t) type);
		if (n <= 1)
			continue;
		if (kind == 0 || kind == 14) {
			uint32_t gone = kind == 14 ? (anim_tick >> 2) - (before >> 2) : anim_tick - before;
			if (gone % (uint32_t) n != 0)
				changed = 1;
			continue;
		}
		int was = shown_frame(st), frame = st->tf >> 10 & 31;
		for (uint32_t t = 0; t < steps; t++)
			frame = anim_step(kind, frame, n);
		st->tf = (uint16_t) ((st->tf & ~(31u << 10)) | (uint16_t) frame << 10);
		if (shown_frame(st) != was)
			changed = 1;
	}
	return changed;
}

/* An area with more animated statics than it notes each (ANIMS; a patch of fire or sleep fields:
 * six areas of the map have 18 to 37): none of them noted, and all of them one part of the area,
 * the box round every frame of each, drawn again whenever one of them steps (its own kept list,
 * as a noted one's part has). The ones past the sixteenth were noted nowhere here: they stood at
 * one frame in this area for good, and stepped in the next one if that had room for them, so a
 * flame was cut in two at the areas' edge. Called once the area is drawn whole. */
static void anim_many(int slot, int ax, int ay)
{
	struct Chunk *near[9];
	int16_t wx = (int16_t) (ax * 128), wy = (int16_t) (ay * 128);
	int16_t all[4] = { 32767, 32767, -32768, -32768 };

	nine_chunks(ax, ay, near);
	for (int q = 0; q < 9; q++)
		for (int i = 0; near[q] != NULL && i < near[q]->nstatic; i++) {
			const struct Static *st = &near[q]->statics[i];
			if (!(info[st->tf & 0x3ff].flags & INFO_ANIMATED) || st->z > ceiling)
				continue;
			int16_t box[4] = { 32767, 32767, -32768, -32768 };
			for (int f = e_shape_frames(st->tf & 0x3ff) - 1; f >= 0; f--)
				grow_box(st, f, box);
			if (box[0] > wx + 127 || box[2] < wx || box[1] > wy + 127 || box[3] < wy)
				continue;       /* (none of it in this area) */
			if (box[0] < all[0]) all[0] = box[0];
			if (box[1] < all[1]) all[1] = box[1];
			if (box[2] > all[2]) all[2] = box[2];
			if (box[3] > all[3]) all[3] = box[3];
		}
	/* (in the area, and to whole cells: the tiles are drawn a cell at a time) */
	all[0] = (int16_t) ((all[0] < wx ? wx : all[0]) & ~7);
	all[1] = (int16_t) ((all[1] < wy ? wy : all[1]) & ~7);
	all[2] = (int16_t) ((all[2] > wx + 127 ? wx + 127 : all[2]) | 7);
	all[3] = (int16_t) ((all[3] > wy + 127 ? wy + 127 : all[3]) | 7);
	anims[slot].n = 0;
	anims[slot].many = 1;
	memcpy(anims[slot].all, all, sizeof all);
	if (anim_kept != NULL) {
		struct AnimKept *kp = &anim_kept[RING_AX * RING_AY * ANIMS + slot];
		kp->epoch = 0;
		kp->boxed = 1;
		memcpy(kp->box, all, sizeof all);
	}
}

/* The ticks gone: the areas in view (ax0..ax1, ay0..ay1) with animated statics stepped, and
 * their parts that change drawn again: those in the view itself (view, world pixels). One out of
 * it in an area partly in view waits, as it was last drawn, till the view reaches it (Trinsic's
 * gate has two pennants beside the opening's view, drawn again ten times a second unseen). */
static void animate(int ax0, int ay0, int ax1, int ay1, const int16_t view[4])
{
	static uint8_t waiting;     /* some were left as they were, out of the view */
	if (anim_due == 0 && !waiting && !anim_changed)
		return;                 /* (no tick gone, but the view may have reached one left unseen) */
	anim_changed = 0;
#ifdef E_NO_ANIMATE             /* (a measurement: what the animated statics cost) */
	anim_due = 0;
	return;
#endif
	uint32_t before = anim_tick;
	anim_tick += anim_due;
	uint32_t steps = anim_due > 4 ? 4 : anim_due;
	anim_due = 0;
	waiting = 0;
	/* (each stepped once though in more than one area: those stepped this time) */
	static uint16_t stepped_chunk[ANIMS * 4], stepped_idx[ANIMS * 4];
	int nstepped = 0;
	/* first the areas with too many to note each (anim_many): the nine chunks about each stepped
	 * whole, once (1; 2: one of its statics shows another frame), and none of those chunks'
	 * statics stepped again as a noted one of another area, below */
	uint8_t chunk_stepped[CHUNK_SLOTS];
	memset(chunk_stepped, 0, sizeof chunk_stepped);
	for (int slot = 0; steps != 0 && slot < RING_AX * RING_AY; slot++) {
		int ax = ring_ax[slot], ay = ring_ay[slot];
		if (ax < ax0 || ax > ax1 || ay < ay0 || ay > ay1 || ring_stale[slot] || !anims[slot].many)
			continue;
		struct Chunk *near[9];
		nine_chunks(ax, ay, near);
		for (int q = 0; q < 9; q++) {
			if (near[q] == NULL)
				continue;
			int c = (int) (near[q] - chunks);
			if (!chunk_stepped[c])
				chunk_stepped[c] = (uint8_t) (1 + anim_step_chunk(near[q], steps, before));
			if (chunk_stepped[c] == 2)
				anims[slot].many = 2;
		}
	}
	for (int slot = 0; slot < RING_AX * RING_AY; slot++) {
		int ax = ring_ax[slot], ay = ring_ay[slot];
		if (ax < ax0 || ax > ax1 || ay < ay0 || ay > ay1 || ring_stale[slot])
			continue;
		if (anims[slot].many == 2) {
			const int16_t *all = anims[slot].all;
#ifndef E_NO_UNSEEN
			if (all[0] > view[2] || all[2] < view[0] || all[1] > view[3] || all[3] < view[1])
				waiting = 1;        /* (unseen: as it was last drawn, till the view reaches it) */
			else
#endif
			{
				anims[slot].many = 1;
				e_stats.anim_many++;
				anim_draw(slot, ax, ay, -2, anim_kept != NULL ? &anim_kept[RING_AX * RING_AY * ANIMS + slot] : NULL, all);
			}
		}
		for (int k = 0; k < anims[slot].n; k++) {
			int c = anims[slot].a[k].chunk;
			if (chunk_gen[c] != anims[slot].a[k].gen || anims[slot].a[k].idx >= chunks[c].nstatic) {
				/* its chunk's statics found anew since (an item of it changed, or the chunk given
				 * up and read again): which of them this was is not known now. The area drawn
				 * again, to note its animated ones anew: left, one of a chunk beside the area
				 * (a pennant over its edge) stood at the frame it had, for good */
				ring_stale[slot] = 1;
				e_stats.anim_lost++;
				break;
			}
			struct Static *st = &chunks[c].statics[anims[slot].a[k].idx];
			int type = st->tf & 0x3ff, n = e_shape_frames((uint16_t) type);
			/* (one noted for a script's change of its frame, frame_changed, steps by none) */
			int kind = info[type].flags & INFO_ANIMATED ? info[type].anim : 0;
			if (n <= 1)
				continue;
			if (kind != 0 && kind != 14 && !chunk_stepped[c]) {
				int seen = 0;
				for (int j = 0; j < nstepped && !seen; j++)
					seen = stepped_chunk[j] == c && stepped_idx[j] == anims[slot].a[k].idx;
				if (!seen) {
					int frame = st->tf >> 10 & 31;
					for (uint32_t t = 0; t < steps; t++)
						frame = anim_step(kind, frame, n);
					st->tf = (uint16_t) ((st->tf & ~(31u << 10)) | (uint16_t) frame << 10);
					if (nstepped < ANIMS * 4) {
						stepped_chunk[nstepped] = (uint16_t) c;
						stepped_idx[nstepped++] = anims[slot].a[k].idx;
					}
				}
			}
			int now = shown_frame(st), was = anims[slot].a[k].shown;
			if (now == was)
				continue;
			struct AnimKept *kp = anim_kept != NULL ? &anim_kept[slot * ANIMS + k] : NULL;
			int16_t wx = (int16_t) (ax * 128), wy = (int16_t) (ay * 128);
			int16_t part[4];
			if (kp != NULL && kp->boxed)
				memcpy(part, kp->box, sizeof part);
			else {
				/* (kept: the box round all its frames, not these two alone: one part and one
				 * list for every step; what is drawn again without need comes out as it was) */
				int16_t box[4] = { 32767, 32767, -32768, -32768 };
				if (kp != NULL)
					for (int f = 0; f < n; f++)
						grow_box(st, f, box);
				else {
					grow_box(st, was, box);
					grow_box(st, now, box);
				}
				part[0] = box[0] < wx ? wx : box[0];
				part[1] = box[1] < wy ? wy : box[1];
				part[2] = box[2] > wx + 127 ? (int16_t) (wx + 127) : box[2];
				part[3] = box[3] > wy + 127 ? (int16_t) (wy + 127) : box[3];
				/* (to whole cells: the tiles are drawn a cell at a time) */
				part[0] = (int16_t) (part[0] & ~7);
				part[1] = (int16_t) (part[1] & ~7);
				part[2] = (int16_t) (part[2] | 7);
				part[3] = (int16_t) (part[3] | 7);
				if (kp != NULL) {
					memcpy(kp->box, part, sizeof part);
					kp->boxed = 1;
				}
			}
			if (part[0] > part[2] || part[1] > part[3]) {
				anims[slot].a[k].shown = (uint8_t) now;     /* (none of it in this area) */
				continue;
			}
#ifndef E_NO_UNSEEN
			if (part[0] > view[2] || part[2] < view[0] || part[1] > view[3] || part[3] < view[1]) {
				waiting = 1;        /* (unseen: as it was last drawn, till the view reaches it) */
				continue;
			}
#endif
			anims[slot].a[k].shown = (uint8_t) now;
			anim_draw(slot, ax, ay, type, kp, part);
		}
	}
}

void e_animate_tick(void)
{
	anim_due++;
}

/* ---- an area's build, in steps. draw_area_part() does them one after the other; a plan (below)
 * a few a frame, for an area ahead of the view. What the steps share: ---- */
static struct Build {
	int16_t ax, ay, part[4], clip[4], ox, oy;
	uint8_t full, slot, top;
	struct Chunk *near[18];     /* the nine chunks round it, twice over: flat, then standing */
	uint32_t npairs;
	uint16_t next;              /* the pairs: the next object to compare with those after it */
	int16_t nocc;               /* the occluders raised into the mask */
	uint16_t nflat;             /* (the doors' parts noted:) the flat ones drawn, and whether any was
	                             * hidden, or more were drawn than there is room to note */
	uint8_t flat_hidden, flat_over;
} bld;

/* ---- a door's part of an area, noted when the area is built whole (doors_note, below the doors).
 * A door turned changes what is drawn where its two pictures lie, and its place in the area's
 * order: its areas are built anew for that (door_areas), 13-15 blanks of the Jaguar's 68000 each.
 * Here, for each leaf over the area that could be turned (the two leaves of a double door
 * together: a unit), a record: a box of the area's cells, and what is drawn in it, in the whole
 * area's order, as the leaves stand (list A) and as they would stand turned (list B). The turned
 * order is the build's own walk made again over its "drawn before" lists, the leaves' places in
 * them taken out and those of the leaves turned put in (alt_visit): what a build with them turned
 * would come to. Where the turn changes which of two other statics is drawn first, the box is
 * grown to hold where their pictures meet, so that outside the box the area turned is the area
 * as it is. When a leaf is turned (door_areas) an area whose record holds for it is not built
 * anew: the record is marked, and the frame's drawing draws its box again from the record
 * (door_parts_draw): its tiles, the flat ones, then list A or B as its leaves then stand, as an
 * animated static's kept part is drawn. An area with no record, or one that no longer holds, is
 * built anew as before, counted by why (e_stats.door_falls). The check build proves each record
 * against the real thing as it is noted (check_notes), and each box as it is drawn from one
 * (check_door_part).
 *
 * A record, in words: [0] leaf 0, a chunk of the nine (the high byte) and its static (the low), as
 * the lists' entries are; [1] leaf 1, or 0xffff; [2] the box, in cells of the area: x0 | y0 << 4
 * | x1 << 8 | y1 << 12; [3] how many flat ones | list A's length << 8; [4] list B's length |
 * flags << 8; then the flat ones drawn in the box, list A, list B. A ring slot's records are one
 * block; the blocks lie one after another in door_words, a new one always at the end. A block
 * holds while its nine chunks' statics are as they were (kept_moved); a record of it, with its own
 * leaves as noted or both turned (which list is drawn is read off them: nothing is swapped), while
 * the other records' leaves stand as noted (the lists have them so) and the ceiling is the one it
 * was noted under, or a lower one that hides nothing more (door_part_holds). ---- */
#define DOOR_WORDS 512          /* all the ring's records, in words (from the pool) */
#define DOOR_LEAVES 8           /* leaves looked at in one area's build */
#define DOOR_FAR 64             /* pixels: a door's picture further than this from an area's part is over it neither as
                                 * it stands nor turned (a turn moves its edges 27 at most, of the map's 513 doors) */
#define DOOR_INV 64             /* statics a turn may put out of their order, for a unit to be noted */
#define DOOR_FLATS 300          /* flat ones drawn in an area, for its units to be noted */
#define FLAT_WORDS (1 + (int) (sizeof(void *) / 2))     /* a flat one noted for them: its word, its static */
#define DP_HEAD 5
#define DP_NOTED0 1             /* (flags) leaf 0's state as noted (tf's bit 10); leaf 1's */
#define DP_NOTED1 2
#define DP_CLEAN 4              /* nothing over the box was hidden: it holds under a lower ceiling too */
#define DP_SHOWN 0x40           /* the ring has its box as list B draws it (the leaves turned), not A */
#define DP_DUE 0x80             /* a leaf turned since its box was drawn: e_draw draws it (door_parts_draw) */
#define DOOR_NO_MANY 0          /* why a unit was not noted (e_stats.doors_refused) */
#define DOOR_NO_BOX 1           /* (none now: no door's picture grows the occluders' box, area_begin) */
#define DOOR_NO_CUT 2
#define DOOR_NO_INV 3
#define DOOR_NO_ROOM 4
#define DOOR_NO_CHANGED 5
#define DOOR_FALL_TURN 1        /* why an area is built anew at a door's change (door_part_holds' answers; */
#define DOOR_FALL_NONE 2        /* e_stats.door_falls, less 1): not the door's own turn; no record of the */
#define DOOR_FALL_MOVED 3       /* leaf; a chunk of the nine changed since; another ceiling; another unit */
#define DOOR_FALL_CEILING 4     /* of the area not as noted; the record's two leaves not turned alike */
#define DOOR_FALL_OTHER 5
#define DOOR_FALL_MIXED 6
static uint16_t *door_words;    /* NULL: none noted (no room for them, or no dataset; or switched off) */
static uint16_t door_used;
static uint8_t doors_due;       /* some record is marked DP_DUE */
static struct {
	uint16_t at, n;             /* its records' place in door_words, and their words (0: none) */
	uint16_t moved;             /* its area's kept_moved when they were noted */
	uint8_t ceiling;            /* and the ceiling */
	uint8_t spare;
} door_block[RING_AX * RING_AY];
static uint16_t kept_moved[RING_AX * RING_AY];  /* per slot, counts its nine chunks' changes (kept_serial) */

/* The leaves a build found over its area (doors_over), for its later steps. */
static struct DoorWhat {
	const struct Static *s;     /* the leaf, */
	uint8_t q, idx;             /* which is this chunk of the nine's static */
	uint8_t unit;               /* its unit: the first leaf of it (itself, or the one it is turned with) */
	uint8_t there;              /* turned, its picture lies over the area */
	uint8_t hidden;             /* turned, the occluders hide it */
	uint8_t no;                 /* why its unit cannot be noted, + 1 (DOOR_NO_...); 0: it can */
	int16_t at;                 /* its place among the standing ones gathered, by chunk and static */
	int16_t skip;               /* which of them it is, as it stands (-1: not over the area) */
	uint16_t tf;                /* as it was found (a plan's steps are frames apart) */
} door_what[DOOR_LEAVES];
static uint8_t ndoor_what;

/* A ring slot's records given up (the slot another area's, or built anew): those after them moved
 * down. */
static void door_block_free(int slot)
{
	uint16_t at = door_block[slot].at, n = door_block[slot].n;

	if (n == 0)
		return;
	memmove(door_words + at, door_words + at + n, (size_t) (door_used - at - n) * 2);
	for (int a = 0; a < RING_AX * RING_AY; a++)
		if (door_block[a].n != 0 && door_block[a].at > at)
			door_block[a].at = (uint16_t) (door_block[a].at - n);
	door_used = (uint16_t) (door_used - n);
	door_block[slot].n = 0;
}

static int door_plain(const struct Static *s);
static void doors_over(void);
static void doors_masked(void);
static void doors_note(void);
static int door_part_holds(int a, const struct Chunk *k, int idx, uint16_t tf, int x, int y, uint16_t **found);
static void door_part_due(int a, uint16_t *rec);
#ifdef E_CHECK_PARTS            /* (the check of them: check_notes, below the noting) */
static void check_notes(int ax, int ay, const uint16_t *recs, int words, int top, const char *how);
static void check_plan_notes(int ax, int ay, const uint16_t *planned, int words);
static void check_door_area(const struct Static *st, uint16_t tf, int ax, int ay, int why);
static void check_door_part(int ax, int ay, struct Chunk *const near[9], const uint16_t *rec, int turned);
#define CHECK_DOOR_AREA(st, tf, ax, ay, why) check_door_area(st, tf, ax, ay, why)
#define CHECK_DOOR_PART(ax, ay, near, rec, turned) check_door_part(ax, ay, near, rec, turned)
#else
#define CHECK_DOOR_AREA(st, tf, ax, ay, why) ((void) 0)
#define CHECK_DOOR_PART(ax, ay, near, rec, turned) ((void) 0)
#endif

/* A plan: what an area's build draws, in order (a chunk of the nine, the high byte, and a static
 * of it, the low: as an animated static's kept list), worked out before the ring has room for it
 * and nothing drawn. Finding and ordering an area's statics is two thirds of building it (a
 * frame of 20 blanks on the Jaguar for each area the walk reaches, two or three for every 16
 * cells: a third of a second's pause each); from its plan it is the tiles and the drawing alone.
 * The plan is made a step a frame (plan_step). It holds while its nine chunks' statics and the
 * ceiling are as they were. */
#ifndef PLANS
#define PLANS 4
#endif
#define PLAN_ITEMS 640
#ifndef PLAN_DRAW
#define PLAN_DRAW 120           /* statics drawn a step, where the ring has room before the view comes */
#endif
struct Plan {
	int16_t ax, ay;             /* (ax -1: none) */
	uint8_t ready, ceiling, top, nanim;
	uint8_t slots[9];
	uint16_t gens[9];
	uint16_t n;                 /* (over PLAN_ITEMS: too many, the plan no use) */
	uint16_t drawn;             /* its statics drawn so far, + 1 (0: not begun) */
	uint16_t ndoor;             /* its doors' parts noted: their records' words, after the list's n */
	uint16_t anim[ANIMS];       /* its animated statics, as they are noted */
	uint16_t list[PLAN_ITEMS];
};
static struct Plan *plans;      /* NULL: none (no room) */
static struct Plan *plan_rec;   /* the build's steps to draw nothing and note it here (NULL: not) */
static struct {
	uint8_t stage;              /* 0: none under way; 1 its chunks, 2 its statics found, 3 gathered,
	                             * 4 their pairs, 5 their order */
	struct Plan *p;
} planning;

/* A ring slot is drawn in anew: a plan part drawn there (for another area) is not, any more. */
static void plan_slot_taken(int slot, const struct Plan *by)
{
	for (int i = 0; plans != NULL && i < PLANS; i++)
		if (&plans[i] != by && plans[i].ax >= 0 && plans[i].drawn != 0
			&& (plans[i].ay % RING_AY) * RING_AX + plans[i].ax % RING_AX == slot)
			plans[i].drawn = 0;
}

static void plan_add(int q, int idx)
{
	if (plan_rec->n < PLAN_ITEMS)
		plan_rec->list[plan_rec->n] = (uint16_t) (q << 8 | idx);
	plan_rec->n++;
}

/* The nine chunks' statics over the part, flat (found[0..8]) and standing (found[9..17]). */
static void area_find(uint8_t found[18][CHUNK_STATICS], int16_t count[18])
{
	for (int q = 0; q < 9; q++) {
		int16_t n[2] = { 0, 0 };
		if (bld.near[q] != NULL)
			chunk_find_both(bld.near[q], bld.part, found[q + 9], found[q], CHUNK_STATICS, n);
		count[q] = n[1];            /* (the flat ones first, then the standing) */
		count[q + 9] = n[0];
	}
}

/* The first step: the tiles drawn; the nine chunks' statics over the part found (into found and
 * count, the caller's), and the occluders among them raised into the mask. */
static void area_begin(int ax, int ay, const int16_t part[4], int full, uint8_t part_found[18][CHUNK_STATICS],
	int16_t part_count[18])
{
	int slot = (ay % RING_AY) * RING_AX + ax % RING_AX;
	int16_t rx = (int16_t) (ax % RING_AX * 128), ry = (int16_t) (ay % RING_AY * 128);
	int16_t wx = (int16_t) (ax * 128), wy = (int16_t) (ay * 128);
	int16_t ox = (int16_t) (wx - rx), oy = (int16_t) (wy - ry);
	/* (anim_only: the statics found and put in order over part, the whole area, but drawn in
	 * anim_only alone: an animated static's part in the order the whole area is drawn in. Over
	 * the part alone, two that a third outside it sets in order can come out the other way) */
	const int16_t *draw = anim_only != NULL ? anim_only : part;
	const int16_t clip[4] = { (int16_t) (draw[0] - ox), (int16_t) (draw[1] - oy), (int16_t) (draw[2] - ox),
		(int16_t) (draw[3] - oy) };
	struct Chunk **near = bld.near;

	bld.ax = (int16_t) ax;
	bld.ay = (int16_t) ay;
	memcpy(bld.part, part, sizeof bld.part);
	memcpy(bld.clip, clip, sizeof bld.clip);
	bld.ox = ox;
	bld.oy = oy;
	bld.full = (uint8_t) full;
	bld.slot = (uint8_t) slot;
	bld.npairs = 0;
	bld.next = 0;
	if (plan_rec == NULL) {
		struct Chunk *k = chunk(ax, ay);
		struct ETileChunk tc;
		int cx0 = (draw[0] - wx) >> 3, cy0 = (draw[1] - wy) >> 3, cx1 = (draw[2] - wx) >> 3, cy1 = (draw[3] - wy) >> 3;

		e_stats.rebuilds++;
		flats_ready(k);
		tc.cells = k->cells + (cy0 * 16 + cx0) * 2;
		tc.to = ring.pixels + (ry + cy0 * 8) * RING_W + rx + cx0 * 8;
		tc.across = (uint32_t) (cx1 - cx0 + 1);
		tc.down = (uint32_t) (cy1 - cy0 + 1);
		eb_tiles(&ring, flat_table, &tc, 1);
		if (full) {
			anims[slot].n = 0;
			anims[slot].many = 0;
			plan_slot_taken(slot, NULL);
			door_block_free(slot);
		}
	}
	ndoor_what = 0;
	bld.nflat = 0;
	bld.flat_hidden = bld.flat_over = 0;

	/* the nine chunks round the area, and their statics over the part, flat and standing: found
	 * once for the occluders' box and the drawing (an animated static's part is drawn again each
	 * time it steps: half the 68000's time near three of them, before) */
	/* (near[] twice over, flat then standing, so no index is divided: the 68000 has no divide
	 * to spare) */
	struct Chunk **np = near;
	for (int cy = ay - 1; cy <= ay + 1; cy++)
		for (int cx = ax - 1; cx <= ax + 1; cx++)
			*np++ = cx < 0 || cy < 0 || cx >= 192 || cy >= 192 ? NULL : chunk_statics(cx, cy);
	for (int q = 0; q < 9; q++)
		near[q + 9] = near[q];
	area_find(part_found, part_count);
	/* (the whole area: the door leaves over it that could be turned, their parts to note) */
	if (full && door_words != NULL)
		doors_over();

	/* the occluders over any static drawn here: those over the box round their pictures (the
	 * same for every part a static is drawn in, so it is hidden in all or none) */
	/* (but for a plain door's picture, which does not grow the box: a door turned where it
	 * stands would move the box with it, and what the mask hides hangs on the box at its edges,
	 * so no part noted for the turn (doors_note) could say what the area turned looks like. The
	 * box, and the mask, are the same however the doors over the area stand; a door is asked of
	 * the mask as it lies, and where its points are beyond it, is drawn) */
	int nocc = 0;
	if (occ_mask != NULL) {
		int16_t u[4] = { part[0], part[1], part[2], part[3] };
		for (int q = 0; q < 18; q++) {
			const struct Chunk *n = near[q];
			for (int i = 0; i < part_count[q]; i++) {
				const struct Static *s = &n->statics[part_found[q][i]];
				const int16_t *r = s->r;
				if (s->z > ceiling || ((info[s->tf & 0x3ff].flags & INFO_DOOR) && door_plain(s)))
					continue;
				u[0] = r[0] < u[0] ? r[0] : u[0];
				u[1] = r[1] < u[1] ? r[1] : u[1];
				u[2] = r[2] > u[2] ? r[2] : u[2];
				u[3] = r[3] > u[3] ? r[3] : u[3];
			}
		}
		/* (a picture's pixel x is 4 * (x * 2 - z) + 7: the half cells under the box) */
		mask_clear((u[0] - 7) >> 2, (u[1] - 7) >> 2, ((u[2] - 7) >> 2) + 1, ((u[3] - 7) >> 2) + 1);
		int same = u[0] == part[0] && u[1] == part[1] && u[2] == part[2] && u[3] == part[3];
		for (int q = 0; q < 18; q++) {
			const struct Chunk *n = near[q];
			uint8_t wider[CHUNK_STATICS];
			const uint8_t *found = part_found[q];
			int count = part_count[q];
			if (n == NULL)
				continue;
			if (!same) {
				count = chunk_find(n, u, q < 9, wider, CHUNK_STATICS);
				found = wider;
			}
			for (int i = 0; i < count; i++) {
				const struct Static *s = &n->statics[found[i]];
				if (s->z <= ceiling && is_occluder(s)) {
					struct Occ o;
					occ_make(&o, s);
					mask_raise(&o);
					nocc++;
				}
			}
		}
	}
	bld.nocc = (int16_t) nocc;
	if (ndoor_what != 0)
		doors_masked();
}

/* The second: the flat ones drawn (in the chunks' order) and the standing ones gathered, each
 * with whether the occluders hide it. found, count: area_begin's, or NULL (found again). */
static void area_gather(uint8_t (*part_found)[CHUNK_STATICS], int16_t *part_count)
{
	uint8_t found_again[18][CHUNK_STATICS];
	int16_t count_again[18];
	struct Chunk **near = bld.near;
	const int16_t *clip = bld.clip;
	int slot = bld.slot, full = bld.full, nocc = bld.nocc;
	int16_t ox = bld.ox, oy = bld.oy;

	if (part_found == NULL) {
		part_found = found_again;
		part_count = count_again;
		area_find(part_found, part_count);
	}
	nloc = 0;
	uint8_t top = 0;
	/* (the doors' parts to note, of a whole area with leaves over it: the flat ones drawn, kept
	 * at the top of the "drawn before" lists' room, which is filled from its start when the
	 * pairs are done; each standing one's chunk and static in its edge's spare word (bit 15:
	 * animated, drawn whatever the box); and the leaves' places among them: doors_note) */
	int doors = ndoor_what != 0;
	struct DoorWhat *leaf = door_what, *leaves_end = door_what + ndoor_what;
	struct Edge *spare = edges;
	uint16_t *flat_at = loc_preds + AREA_EDGES;
	for (int q = 0; q < 18; q++) {
		struct Chunk *n = near[q];
		const uint8_t *found = part_found[q];
		for (int i = 0; i < part_count[q]; i++) {
			const struct Static *s = &n->statics[found[i]];
			if (s->z > top)
				top = s->z;
			if (s->z > ceiling)
				continue;
			/* (one the occluders hide is not drawn, so not noted, nor counted toward too many: a
			 * mill's works under its roof, a cave's flames under the mountain, had their parts
			 * drawn again every tick from outside, with nothing of them to see) */
			int animated = full && (info[s->tf & 0x3ff].flags & INFO_ANIMATED);
			if (animated && !occ_hidden(NULL, nocc, s)) {
				if (plan_rec == NULL)
					anim_note(slot, n, found[i]);
				else if (plan_rec->nanim < ANIMS)
					plan_rec->anim[plan_rec->nanim++] = (uint16_t) ((q < 9 ? q : q - 9) << 8 | found[i]);
#ifndef E_NO_ANIM_MANY
				else
					plan_rec->nanim = ANIMS + 1;        /* (too many to note each: anim_many) */
#endif
			}
			if (q < 9) {
				if (!occ_hidden(NULL, nocc, s) && (anim_only == NULL || in_only(s, anim_only))) {
					if (doors) {
						if (bld.nflat < DOOR_FLATS) {
							flat_at -= FLAT_WORDS;
							flat_at[0] = (uint16_t) (q << 8 | found[i] | (animated ? 0x8000 : 0));
							memcpy(flat_at + 1, &s, sizeof s);
							bld.nflat++;
						} else
							bld.flat_over = 1;
					}
					if (plan_rec != NULL) {
						plan_add(q, found[i]);
						continue;
					}
					draw_static(&ring, clip, s, ox, oy);
					if (anim_rec != NULL) {
						if (anim_rec_n < anim_rec_max)
							anim_rec[anim_rec_n] = (uint16_t) (q << 8 | found[i]);
						anim_rec_n++;
					}
				} else if (doors)
					bld.flat_hidden = 1;
			} else if (nloc < AREA_OBJECTS) {
				if (doors) {
					uint16_t word = (uint16_t) ((q - 9) << 8 | found[i]);
					/* (the leaves are in the chunks' order, as these are) */
					for (; leaf < leaves_end && (uint16_t) (leaf->q << 8 | leaf->idx) <= word; leaf++) {
						leaf->at = (int16_t) nloc;
						if ((uint16_t) (leaf->q << 8 | leaf->idx) == word)
							leaf->skip = (int16_t) nloc;
					}
					spare->pad = (uint16_t) (animated ? word | 0x8000 : word);
					spare++;
				}
				make_local(&loc[nloc], s);
				loc[nloc++].hidden = (uint8_t) occ_hidden(NULL, nocc, s);
			}
		}
	}
	for (; leaf < leaves_end; leaf++)
		leaf->at = (int16_t) nloc;
	bld.top = top;
	e_stats.statics = nloc;

	uint32_t t_order = eb_clock();
	/* most of an area's pictures overlap, so nearly every pair is compared: the pictures' edges
	 * and the footprints side by side, and order_of() as it is, inline, without the calls */
	for (uint16_t i = 0; i < nloc; i++) {
		const struct Local *l = &loc[i];
		struct Edge *e = &edges[i];
		e->x0 = l->r[0];
		e->y0 = l->r[1];
		e->x1 = l->r[2];
		e->y1 = l->r[3];
		e->cx0 = l->cx0;
		e->cx1 = l->cx1;
		e->cy0 = l->cy0;
		e->cy1 = l->cy1;
		e->z0 = l->z0;
		e->z1 = l->z1;
	}
	e_stats.order_time += eb_clock() - t_order;
}

/* The third: each overlapping pair of the standing ones once, which of the two is drawn first.
 * At most `most` pairs tested, and then some (an object's all at once): 1 when all are done. */
static int area_pairs(uint32_t most)
{
	uint32_t t_order = eb_clock(), npairs = bld.npairs, tested = 0;
	uint16_t i = bld.next;

	for (; i < nloc && tested < most; i++) {
		const struct Edge *a = &edges[i], *b = a;
		for (uint16_t j = (uint16_t) (i + 1); j < nloc; j++) {
			b++;
			if (b->x0 > a->x1 || b->x1 < a->x0 || b->y0 > a->y1 || b->y1 < a->y0)
				continue;
			int xc = a->cx1 < b->cx0 ? -1 : a->cx0 > b->cx1 ? 1 : 0;
			int yc = a->cy1 < b->cy0 ? -1 : a->cy0 > b->cy1 ? 1 : 0;
			int zc = a->z1 <= b->z0 ? -1 : a->z0 >= b->z1 ? 1 : 0;
			int r;
			if (xc == 0 && yc == 0)
				/* (order_of()'s: the higher in front, at one level the shorter) */
				r = zc != 0 ? zc : a->z0 != b->z0 ? (a->z0 > b->z0 ? 1 : -1)
					: a->z1 != b->z1 ? (a->z1 < b->z1 ? 1 : -1) : 0;
			else if (zc != 0 && (xc == 0 || xc == zc) && (yc == 0 || yc == zc))
				r = zc;
			else if (xc == 0)
				r = yc;
			else if (yc == 0)
				r = xc;
			else
				r = xc == yc ? xc : 0;
			if (r != 0 && npairs < AREA_EDGES)
				loc_pairs[npairs++] = r < 0 ? (uint32_t) j << 16 | i : (uint32_t) i << 16 | j;
		}
		tested += (uint32_t) (nloc - i - 1);
	}
	bld.npairs = npairs;
	bld.next = i;
	e_stats.pair_tests += tested;
	e_stats.order_time += eb_clock() - t_order;
	return i >= nloc;
}

/* The last: by object its list of those drawn before it, and the walk; the standing ones drawn
 * in that order. The whole area (full): the ring has it now. */
static void area_end(void)
{
	uint32_t t_order = eb_clock(), npairs = bld.npairs;
	struct Chunk **near = bld.near;

	e_stats.edges = npairs;
	for (uint16_t i = 0; i <= nloc; i++)
		loc[i].pred = 0;
	for (uint32_t p = 0; p < npairs; p++)
		loc[loc_pairs[p] >> 16].pred++;
	uint16_t sum = 0;
	for (uint16_t i = 0; i <= nloc; i++) {
		uint16_t c = loc[i].pred;
		loc[i].pred = sum;
		sum = (uint16_t) (sum + c);
	}
	for (uint32_t p = 0; p < npairs; p++)
		loc_preds[loc[loc_pairs[p] >> 16].pred++] = (uint16_t) loc_pairs[p];
	for (uint16_t i = nloc; i > 0; i--)
		loc[i].pred = loc[i - 1].pred;
	loc[0].pred = 0;
	for (uint16_t i = 0; i < nloc; i++)
		loc[i].mark = 0;
	nlocorder = 0;
	for (uint16_t i = 0; i < nloc; i++)
		visit(i);
	e_stats.order_time += eb_clock() - t_order;
	for (uint16_t i = 0; i < nlocorder; i++)
		if (!loc[loc_order[i]].hidden) {
			const struct Static *st = loc[loc_order[i]].s;
			if (anim_only != NULL && !in_only(st, anim_only))
				continue;
			if (plan_rec == NULL)
				draw_static(&ring, bld.clip, st, bld.ox, bld.oy);
			if (anim_rec != NULL || plan_rec != NULL) {
				/* (whose it is: the chunk of the nine holding it) */
				int q = 0;
				while (q < 9 && (near[q] == NULL || st < near[q]->statics
					|| st >= near[q]->statics + near[q]->nstatic))
					q++;
				if (plan_rec != NULL) {
					if (q == 9)
						plan_rec->n = PLAN_ITEMS + 1;       /* (none: no plan) */
					else
						plan_add(q, (int) (st - near[q]->statics));
				} else if (q == 9)
					anim_rec_n = anim_rec_max + 1;      /* (none: not kept) */
				else {
					if (anim_rec_n < anim_rec_max)
						anim_rec[anim_rec_n] = (uint16_t) (q << 8 | (st - near[q]->statics));
					anim_rec_n++;
				}
			}
		}
	if (ndoor_what != 0)
		doors_note();
	if (!bld.full || plan_rec != NULL)
		return;
	ring_ax[bld.slot] = bld.ax;
	ring_ay[bld.slot] = bld.ay;
	ring_top[bld.slot] = bld.top;
	ring_stale[bld.slot] = 0;
}

/* Area ax, ay's part from world pixels part[0], part[1] to part[2], part[3] (within it) drawn into
 * the ring: its cells' tiles there, then its statics over it in order, clipped to it. The whole
 * area (full): its animated statics noted for the animation. (A plan under way is begun again
 * after: the steps' store is one.) */
static void draw_area_part(int ax, int ay, const int16_t part[4], int full)
{
	uint8_t found[18][CHUNK_STATICS];
	int16_t count[18];

	if (planning.stage > 2) {
		planning.stage = 1;
		e_stats.plan_again++;
	}
	area_begin(ax, ay, part, full, found, count);
	area_gather(found, count);
	area_pairs(~0u);
	area_end();
	int slot = bld.slot;
	if (full && anims[slot].many)
		anim_many(slot, ax, ay);
#ifdef E_CHECK_PARTS
	/* (the check: its doors' parts just noted, each against the real thing) */
	if (full && door_block[slot].n != 0)
		check_notes(ax, ay, door_words + door_block[slot].at, door_block[slot].n, ring_top[slot], "built");
#endif
}

/* What an area's kept lists hang on: the nine chunks their statics come from, as they were given
 * to their slots (chunk_gen), and the ceiling. kept_serial is the area's count of the times those
 * have changed, and a list is good while that is the count it was made at. (One count for all
 * the areas, at first: every chunk read in as the avatar walked threw all the lists away, an
 * area's worth of searching and ordering for each, a frame of 20 blanks.) */
static uint8_t kept_slot[RING_AX * RING_AY][9], kept_ceiling[RING_AX * RING_AY];
static uint16_t kept_gen[RING_AX * RING_AY][9];
static uint32_t kept_count[RING_AX * RING_AY];

static uint32_t kept_serial(int slot, struct Chunk *const near[9])
{
	int moved = kept_count[slot] == 0;

	for (int q = 0; q < 9 && !moved; q++) {
		uint8_t c = near[q] == NULL ? 255 : (uint8_t) (near[q] - chunks);
		if (kept_slot[slot][q] != c || (c != 255 && kept_gen[slot][q] != chunk_gen[c]))
			moved = 1;
	}
	if (moved) {
		for (int q = 0; q < 9; q++) {
			uint8_t c = near[q] == NULL ? 255 : (uint8_t) (near[q] - chunks);
			kept_slot[slot][q] = c;
			kept_gen[slot][q] = c == 255 ? 0 : chunk_gen[c];
		}
		/* (the chunks' changes counted on their own too: a door's part noted holds under some
		 * other ceilings, door_block) */
		kept_moved[slot]++;
	}
	if (moved || kept_ceiling[slot] != ceiling) {
		kept_ceiling[slot] = ceiling;
		kept_count[slot]++;
	}
	return kept_count[slot];
}

static void nine_chunks(int ax, int ay, struct Chunk *near[9])
{
	for (int cy = ay - 1; cy <= ay + 1; cy++)
		for (int cx = ax - 1; cx <= ax + 1; cx++)
			*near++ = cx < 0 || cy < 0 || cx >= 192 || cy >= 192 ? NULL : chunk_statics(cx, cy);
}

/* An animated static's kept part of area ax, ay drawn again from its list: 0 if the list does
 * not hold any more (a chunk of the nine made anew as it was asked for). */
static int draw_area_kept(int ax, int ay, const struct AnimKept *kp)
{
	struct Chunk *near[9];

	nine_chunks(ax, ay, near);
	const struct Chunk *k = near[4];
	if (kp->epoch != kept_serial((ay % RING_AY) * RING_AX + ax % RING_AX, near))
		return 0;
	int16_t rx = (int16_t) (ax % RING_AX * 128), ry = (int16_t) (ay % RING_AY * 128);
	int16_t wx = (int16_t) (ax * 128), wy = (int16_t) (ay * 128);
	int16_t ox = (int16_t) (wx - rx), oy = (int16_t) (wy - ry);
	const int16_t clip[4] = { (int16_t) (kp->box[0] - ox), (int16_t) (kp->box[1] - oy),
		(int16_t) (kp->box[2] - ox), (int16_t) (kp->box[3] - oy) };
	int cx0 = (kp->box[0] - wx) >> 3, cy0 = (kp->box[1] - wy) >> 3, cx1 = (kp->box[2] - wx) >> 3,
		cy1 = (kp->box[3] - wy) >> 3;
	struct ETileChunk tc;

	flats_ready(k);
	tc.cells = k->cells + (cy0 * 16 + cx0) * 2;
	tc.to = ring.pixels + (ry + cy0 * 8) * RING_W + rx + cx0 * 8;
	tc.across = (uint32_t) (cx1 - cx0 + 1);
	tc.down = (uint32_t) (cy1 - cy0 + 1);
	eb_tiles(&ring, flat_table, &tc, 1);
	const uint16_t *it = anim_items + kp->list;
	for (int i = 0; i < kp->n; i++, it++) {
		const struct Chunk *n = near[*it >> 8];
		if (n != NULL && (*it & 255) < n->nstatic)
			draw_static(&ring, clip, &n->statics[*it & 255], ox, oy);
	}
	e_stats.kept++;
	return 1;
}

/* ---- the plans (struct Plan, above) ---- */

static struct Plan *plan_of(int ax, int ay)
{
	if (plans != NULL)
		for (int i = 0; i < PLANS; i++)
			if (plans[i].ax == ax && plans[i].ay == ay)
				return &plans[i];
	return NULL;
}

/* Whether a plan's nine chunks and the ceiling are as it was made from; the chunks then not the
 * first to give way (they are read from the card). */
static int plan_holds(const struct Plan *p)
{
	int q = 0;

	if (p->ceiling != ceiling)
		return 0;
	for (int cy = p->ay - 1; cy <= p->ay + 1; cy++)
		for (int cx = p->ax - 1; cx <= p->ax + 1; cx++, q++) {
			if (cx < 0 || cy < 0 || cx >= 192 || cy >= 192) {
				if (p->slots[q] != 255)
					return 0;
				continue;
			}
			uint8_t slot = chunk_slot[cy * 192 + cx];
			if (slot == 0 || slot - 1 != p->slots[q] || !chunks[slot - 1].built
				|| chunk_gen[slot - 1] != p->gens[q])
				return 0;
		}
	for (q = 0; q < 9; q++)
		if (p->slots[q] != 255)
			chunks[p->slots[q]].age = ++age_now;
	return 1;
}

/* The plan under way a step on: its chunks fetched (one read from the card a step); its statics
 * found and gathered; their pairs, `most` tested a step; their order, and the plan ready.
 * most ~0: no step cut short. Begun again from its chunks if they have changed under it. */
static void plan_run(uint32_t most)
{
	struct Plan *p = planning.p;
	const int16_t whole[4] = { (int16_t) (p->ax * 128), (int16_t) (p->ay * 128), (int16_t) (p->ax * 128 + 127),
		(int16_t) (p->ay * 128 + 127) };

	e_stats.plan_steps++;
	if (planning.stage > 2 && !plan_holds(p)) {
		planning.stage = 1;
		e_stats.plan_again++;
	}
	e_stats.plan_stage = planning.stage;
	switch (planning.stage) {
	case 1:
		for (int cy = p->ay - 1; cy <= p->ay + 1; cy++)
			for (int cx = p->ax - 1; cx <= p->ax + 1; cx++) {
				if (cx < 0 || cy < 0 || cx >= 192 || cy >= 192)
					continue;
				uint8_t slot = chunk_slot[cy * 192 + cx];
				if (slot != 0 && chunks[slot - 1].built)
					continue;
				chunk_statics(cx, cy);
				if (most != ~0u)
					return;
			}
		planning.stage = 2;
		/* fall through */
	case 2: {
		uint8_t found[18][CHUNK_STATICS];
		int16_t count[18];
		p->ceiling = ceiling;
		p->n = 0;
		p->nanim = 0;
		p->ndoor = 0;
		p->ready = 0;
		p->drawn = 0;
		plan_rec = p;
		area_begin(p->ax, p->ay, whole, 1, found, count);
		plan_rec = NULL;
		for (int q = 0; q < 9; q++) {
			p->slots[q] = bld.near[q] == NULL ? 255 : (uint8_t) (bld.near[q] - chunks);
			p->gens[q] = bld.near[q] == NULL ? 0 : chunk_gen[bld.near[q] - chunks];
		}
		planning.stage = 3;
		if (most != ~0u)
			return;
		plan_rec = p;
		area_gather(found, count);
		plan_rec = NULL;
		planning.stage = 4;
	}
		/* fall through */
	case 3:
		if (planning.stage == 3) {
			plan_rec = p;
			area_gather(NULL, NULL);
			plan_rec = NULL;
			planning.stage = 4;
			if (most != ~0u)
				return;
		}
		/* fall through */
	case 4:
		if (!area_pairs(most))
			return;
		planning.stage = 5;
		if (most != ~0u)
			return;
		/* fall through */
	case 5:
		plan_rec = p;
		area_end();
		plan_rec = NULL;
		p->top = bld.top;
		p->ready = 1;
		planning.stage = 0;
		e_stats.plans++;
#ifdef E_CHECK_PARTS
		/* (the check: the plan's doors' parts, as those of an area built at once) */
		if (p->ndoor != 0)
			check_notes(p->ax, p->ay, p->list + p->n, p->ndoor, p->top, "planned");
#endif
	}
}

/* An area drawn into the ring from its plan: the tiles, its statics in the plan's order, its
 * animated ones noted. At most `most` statics a call, from where the last left off (the ring's
 * slot is nobody's meanwhile): 1 when the ring has the area, 0 when there is more to draw, -1
 * (and the slot nobody's) if the plan is not ready or does not hold. */
static int draw_area_planned(int ax, int ay, struct Plan *p, int most)
{
	if (!p->ready || p->n > PLAN_ITEMS || !plan_holds(p)) {
		if (p->drawn != 0)
			ring_ax[(ay % RING_AY) * RING_AX + ax % RING_AX] = ring_ay[(ay % RING_AY) * RING_AX + ax % RING_AX] = -1;
		return -1;
	}
	int slot = (ay % RING_AY) * RING_AX + ax % RING_AX;
	int16_t rx = (int16_t) (ax % RING_AX * 128), ry = (int16_t) (ay % RING_AY * 128);
	int16_t ox = (int16_t) (ax * 128 - rx), oy = (int16_t) (ay * 128 - ry);
	const int16_t clip[4] = { rx, ry, (int16_t) (rx + 127), (int16_t) (ry + 127) };
	struct Chunk *near[9];
	struct ETileChunk tc;

	for (int q = 0; q < 9; q++)
		near[q] = p->slots[q] == 255 ? NULL : &chunks[p->slots[q]];
	if (p->drawn == 0) {
#ifdef E_MISS_LOG
		{ char t[64]; snprintf(t, sizeof t, "PLANDRAW %d,%d over %d,%d\n", ax, ay, ring_ax[slot], ring_ay[slot]); eb_log(t); }
#endif
		e_stats.rebuilds++;
		e_stats.planned++;
		ring_ax[slot] = ring_ay[slot] = -1;
		ring_stale[slot] = 0;
		plan_slot_taken(slot, p);
		door_block_free(slot);
		flats_ready(near[4]);
		tc.cells = near[4]->cells;
		tc.to = ring.pixels + ry * RING_W + rx;
		tc.across = 16;
		tc.down = 16;
		eb_tiles(&ring, flat_table, &tc, 1);
		p->drawn = 1;
	}
	int i = p->drawn - 1, end = p->n - i > most ? i + most : p->n;
	for (const uint16_t *it = p->list + i; i < end; i++, it++)
		draw_static(&ring, clip, &near[*it >> 8]->statics[*it & 255], ox, oy);
	p->drawn = (uint16_t) (i + 1);
	if (i < p->n)
		return 0;
	anims[slot].n = 0;
	anims[slot].many = 0;
	for (int k = 0; k < p->nanim && k < ANIMS; k++)
		anim_note(slot, near[p->anim[k] >> 8], p->anim[k] & 255);
	ring_ax[slot] = (int16_t) ax;
	ring_ay[slot] = (int16_t) ay;
	ring_top[slot] = p->top;
	ring_stale[slot] = 0;
	/* its doors' parts, noted as it was planned: the ring's now, if there is room */
	if (p->ndoor != 0) {
		int units = 0;
		for (uint16_t at = 0; at < p->ndoor; units++) {
			const uint16_t *rec = p->list + p->n + at;
			at = (uint16_t) (at + DP_HEAD + (rec[3] & 255) + (rec[3] >> 8) + (rec[4] & 255));
		}
		if (p->ndoor <= DOOR_WORDS - door_used) {
			memcpy(door_words + door_used, p->list + p->n, (size_t) p->ndoor * 2);
			door_block[slot].at = door_used;
			door_block[slot].n = p->ndoor;
			door_block[slot].ceiling = p->ceiling;
			door_used = (uint16_t) (door_used + p->ndoor);
			kept_serial(slot, near);
			door_block[slot].moved = kept_moved[slot];
			e_stats.doors_from_plans += (uint32_t) units;
		} else
			e_stats.doors_refused[DOOR_NO_ROOM] += (uint32_t) units;
	}
	if (p->nanim > ANIMS)
		anim_many(slot, ax, ay);
	return 1;
}

#ifdef E_CHECK_PARTS
/* (the check: an area drawn from its plan, then anew: the same picture, the same notes) */
static void check_plan(int ax, int ay)
{
	static uint8_t was[128 * 128];
	static unsigned long checks, bad;
	int slot = (ay % RING_AY) * RING_AX + ax % RING_AX, n = 0;
	uint8_t *at = ring.pixels + (ay % RING_AY * 128) * RING_W + ax % RING_AX * 128;
	const int16_t whole[4] = { (int16_t) (ax * 128), (int16_t) (ay * 128), (int16_t) (ax * 128 + 127),
		(int16_t) (ay * 128 + 127) };
	uint8_t top = ring_top[slot], nanim = anims[slot].n, many = anims[slot].many != 0;
	uint16_t idx[ANIMS], chunk_of[ANIMS];

	for (int k = 0; k < nanim; k++) {
		idx[k] = anims[slot].a[k].idx;
		chunk_of[k] = anims[slot].a[k].chunk;
	}
	/* (and its doors' parts noted, against those the area built at once notes) */
	static uint16_t planned[DOOR_WORDS];
	int nplanned = door_block[slot].n;
	if (nplanned != 0)
		memcpy(planned, door_words + door_block[slot].at, (size_t) nplanned * 2);
	eb_finish();
	for (int y = 0; y < 128; y++)
		memcpy(was + y * 128, at + y * RING_W, 128);
	draw_area_part(ax, ay, whole, 1);
	eb_finish();
	check_plan_notes(ax, ay, planned, nplanned);
	for (int y = 0; y < 128; y++)
		for (int x = 0; x < 128; x++)
			n += was[y * 128 + x] != at[y * RING_W + x];
	int notes = top != ring_top[slot] || nanim != anims[slot].n || many != (anims[slot].many != 0);
	for (int k = 0; k < nanim && !notes; k++)
		notes = idx[k] != anims[slot].a[k].idx || chunk_of[k] != anims[slot].a[k].chunk;
	checks++;
	if (n != 0 || notes) {
		bad++;
		fprintf(stderr, "PLANCHECK area %d,%d: %d pixels differ%s (%lu of %lu)\n", ax, ay, n,
			notes ? ", the notes differ" : "", bad, checks);
	} else if (getenv("U7_PLAN_LOG") != NULL)
		fprintf(stderr, "PLANCHECK area %d,%d the same (%lu)\n", ax, ay, checks);
}
#define CHECK_PLAN(ax, ay) check_plan(ax, ay)
#else
#define CHECK_PLAN(ax, ay) ((void) 0)
#endif

/* An area drawn: from its plan if it has one (one under way finished first), else all at once. */
static void draw_area(int ax, int ay)
{
	const int16_t whole[4] = { (int16_t) (ax * 128), (int16_t) (ay * 128), (int16_t) (ax * 128 + 127),
		(int16_t) (ay * 128 + 127) };
	struct Plan *p = plan_of(ax, ay);

	if (p != NULL) {
		if (planning.stage != 0 && planning.p == p)
			for (int n = 0; n < 16 && planning.stage != 0; n++)
				plan_run(~0u);
		int ok = planning.stage != 0 && planning.p == p ? 0 : draw_area_planned(ax, ay, p, PLAN_ITEMS) > 0;
		if (planning.p == p)
			planning.stage = 0;
		p->ax = -1;
		if (ok) {
			CHECK_PLAN(ax, ay);
			return;
		}
	}
	draw_area_part(ax, ay, whole, 1);
}

static int in_ring(int ax, int ay)
{
	int slot = (ay % RING_AY) * RING_AX + ax % RING_AX;

	return ring_ax[slot] == ax && ring_ay[slot] == ay;
}

/* ---- movers ---- */

#define MOVER_FRONTS 32
#ifndef MOVER_MARGIN
#define MOVER_CANDS 160        /* statics kept near a mover */
#define MOVER_MARGIN 24        /* pixels round its box they are kept for */
#endif
#define MOVER_SLOTS 12         /* chunks they come from */
static struct Mover {
	uint16_t tf;
	int16_t x, y;
	uint8_t z, ok, look;
	uint8_t hidden;             /* under occluders (occ_hidden): not drawn (with its fronts) */
	struct Static s;
	/* the statics in front of it, in drawing order, worked out for it as it is (s); valid, or
	 * not yet */
	uint8_t cached, nfront;
	const struct Static *fronts[MOVER_FRONTS] __attribute__((aligned(4)));  /* a GPU reads them */
	/* the standing statics over its box and MOVER_MARGIN round it (near), from the chunks in
	 * slots (each still given the chunk it was: gens); kept while it moves within that box */
	int16_t near_box[4];
	uint8_t near_ok, nnear, nslot;
	uint16_t evictions;         /* the count when its fronts' shapes were last all read in */
	uint8_t slots[MOVER_SLOTS];
	uint16_t gens[MOVER_SLOTS];
	const struct Static **near;
} movers[E_MOVERS] __attribute__((aligned(8)));
static uint8_t nmovers;

/* ---- the ceiling over a mover, as the original's (UpdateCeiling): of the levels the solid
 * statics (not doors) take over its row of cells, those above it; the lowest less one, or 15 ---- */

static int listener;             /* the mover sounds are heard from (the one followed) */
static uint8_t far_kind;         /* the view elsewhere shown (e_view_open: E_FAR_...; 0 none) */

/* The ceiling made top: the areas with statics between the two drawn again (e_draw: one a frame,
 * nearest the middle of the view first, so there is no pause), and the fronts found again. */
static uint8_t roof_parts_due;  /* the ceiling changed: the stale areas' parts in view drawn (e_draw) */

static void ceiling_to(int top)
{
	if (top == ceiling)
		return;
	roof_parts_due = 1;
	int low = top < ceiling ? top : ceiling;
	ceiling = (uint8_t) top;
	e_stats.ceilings++;
	for (int a = 0; a < RING_AX * RING_AY; a++)
		if (ring_top[a] > low)
			ring_stale[a] = 1;
	for (uint8_t m = 0; m < nmovers; m++)
		movers[m].cached = 0;
}

int e_follow(int i)
{
	const struct Mover *v = &movers[i];

	listener = i;
	const struct Info *in = &info[v->tf & 0x3ff];
	int w = v->tf & 0x8000 ? in->fy : in->fx;
	uint16_t taken = 0, own = (uint16_t) (((1u << (in->height ? in->height : 1)) - 1) << v->z);
	int top = 15;

	/* a static covers the cells up to its footprint west and north of it: up to 7 */
	for (int cy = v->y >> 4; cy <= (v->y + 7) >> 4; cy++)
		for (int cx = (v->x - w) >> 4; cx <= (v->x + 7) >> 4; cx++) {
			if (cx < 0 || cy < 0 || cx >= 192 || cy >= 192)
				continue;
			const struct Chunk *k = chunk_statics(cx, cy);
			for (uint16_t j = 0; j < k->nstatic; j++) {
				const struct Static *s = &k->statics[j];
				if (!s->solid || s->height == 0 || v->y < s->y - s->fy || v->y > s->y
					|| v->x - w > s->x || v->x < s->x - s->fx)
					continue;
				taken |= (uint16_t) (((1u << s->height) - 1) << s->z);
			}
		}
	/* the levels above it alone (the original's mask: its own and those under cleared); the
	 * lowest of them less one */
	taken &= (uint16_t) ~(own | (own - 1));
	if (taken != 0)
		for (top = -1; !(taken & 1); taken = (uint16_t) (taken >> 1))
			top++;
	if (far_kind == 0)
		ceiling_to(top);        /* (looking elsewhere: that view's) */
	return ceiling;
}

/* Chunk cx, cy's collision grid, made if need be: from its statics and those of the chunks east
 * and south of it, whose footprints (west and north of their hot spots) reach into it. */
static struct Chunk *grid(int cx, int cy)
{
	struct Chunk *k = chunk_statics(cx, cy);

	if (k->grid_ok)
		return k;
	memset(k->solid_at, 0, 256 * 2);
	memset(k->door_at, 0, 256 * 2);
	memset(k->ground, 0, sizeof k->ground);
	for (int i = 0; i < 256; i++) {
		uint16_t type = rd16(k->cells + i * 2) & 0x3ff;
		if (type < TILE_TYPES && (info[type].flags & INFO_SOLID))
			k->ground[i >> 4] |= (uint16_t) (1u << (i & 15));
	}
	int x0 = cx * 16, y0 = cy * 16;
	for (int n = 0; n < 4; n++) {
		int ncx = cx + (n & 1), ncy = cy + (n >> 1);
		if (ncx >= 192 || ncy >= 192)
			continue;
		const struct Chunk *o = n == 0 ? k : chunk_statics(ncx, ncy);
		for (uint16_t j = 0; j < o->nstatic; j++) {
			const struct Static *st = &o->statics[j];
			const struct Info *in = &info[st->tf & 0x3ff];
			if (!(in->flags & INFO_SOLID) || st->height == 0 || st->x - st->fx > x0 + 15
				|| st->y - st->fy > y0 + 15 || st->x < x0 || st->y < y0)
				continue;
			uint16_t levels = (uint16_t) (((1u << st->height) - 1) << st->z);
			uint16_t *to = in->flags & INFO_DOOR ? k->door_at : k->solid_at;
			for (int y = clampi(st->y - st->fy, y0, y0 + 15); y <= st->y && y <= y0 + 15; y++)
				for (int x = clampi(st->x - st->fx, x0, x0 + 15); x <= st->x && x <= x0 + 15; x++)
					to[(y - y0) * 16 + x - x0] |= levels;
		}
	}
	k->grid_ok = 1;
	return k;
}

/* The solid movers in the collision grid, as the original adds NPCs to it: each one's levels over
 * its footprint, in the chunks held, stamped again (all) when one has moved. The cells stamped
 * are kept to be cleared. A walker is left out of its own steps (e_mover_self), as the original
 * takes it out of the grid for them. */
#define MOVER_STAMPS 512
static struct {
	uint8_t slot, cell;
} stamps[MOVER_STAMPS];
static uint16_t nstamps;
static int self_mover = -1;
static int16_t self_box[4];
static uint16_t self_levels;
static uint32_t self_with;      /* movers left out with mover 0 while it is the walker: the party's */
static int16_t with_box[8][4];
static uint16_t with_levels[8];
static uint8_t nwith;

static uint16_t body_of(uint16_t tf, uint8_t z, int *fx, int *fy);

static void restamp(void)
{
	for (uint16_t i = 0; i < nstamps; i++)
		chunks[stamps[i].slot].mover_at[stamps[i].cell] = 0;
	nstamps = 0;
	for (uint8_t m = 0; m < nmovers; m++) {
		const struct Mover *v = &movers[m];
		int fx, fy;
		if (v->tf == 0 || !(info[v->tf & 0x3ff].flags & INFO_SOLID))
			continue;
		uint16_t levels = body_of(v->tf, v->z, &fx, &fy);
		for (int y = v->y - fy; y <= v->y; y++)
			for (int x = v->x - fx; x <= v->x; x++) {
				uint8_t slot = x >= 0 && y >= 0 && x < 192 * 16 && y < 192 * 16
					? chunk_slot[(y >> 4) * 192 + (x >> 4)] : 0;
				if (slot == 0 || nstamps == MOVER_STAMPS)
					continue;
				uint8_t c = (uint8_t) ((y & 15) * 16 + (x & 15));
				chunks[slot - 1].mover_at[c] |= levels;
				stamps[nstamps].slot = (uint8_t) (slot - 1);
				stamps[nstamps++].cell = c;
			}
	}
	movers_dirty = 0;
}

static void self_set(void)
{
	int fx, fy;
	const struct Mover *v = &movers[self_mover];

	self_levels = 0;
	if (v->tf == 0 || !(info[v->tf & 0x3ff].flags & INFO_SOLID))
		return;
	self_levels = body_of(v->tf, v->z, &fx, &fy);
	self_box[0] = (int16_t) (v->x - fx);
	self_box[1] = (int16_t) (v->y - fy);
	self_box[2] = v->x;
	self_box[3] = v->y;
}

void e_mover_self(int i)
{
	self_mover = i;
	self_levels = 0;
	nwith = 0;
	if (i >= 0 && i < nmovers)
		self_set();
	/* the avatar's step: the party out of its way too, as the original takes the whole party
	 * out of its grid for it (RemovePartyFromCollision); a member stepped onto steps aside */
	for (int s = 1; i == 0 && s < nmovers && nwith < 8; s++) {
		const struct Mover *v = &movers[s];
		int fx, fy;
		if (!(self_with >> s & 1) || v->tf == 0 || !(info[v->tf & 0x3ff].flags & INFO_SOLID))
			continue;
		with_levels[nwith] = body_of(v->tf, v->z, &fx, &fy);
		with_box[nwith][0] = (int16_t) (v->x - fx);
		with_box[nwith][1] = (int16_t) (v->y - fy);
		with_box[nwith][2] = v->x;
		with_box[nwith][3] = v->y;
		nwith++;
	}
}

void e_mover_self_with(uint32_t mask)
{
	self_with = mask;
}

/* The levels the movers take at cell c (x, y) of chunk k, but the walker's own. */
static inline uint16_t movers_at(const struct Chunk *k, int c, int x, int y)
{
	uint16_t v = k->mover_at[c];

	if (v && self_levels && x >= self_box[0] && x <= self_box[2] && y >= self_box[1]
		&& y <= self_box[3])
		v &= (uint16_t) ~self_levels;
	for (int k = 0; k < nwith && v; k++)
		if (x >= with_box[k][0] && x <= with_box[k][2] && y >= with_box[k][1] && y <= with_box[k][3])
			v &= (uint16_t) ~with_levels[k];
	return v;
}

/* Levels (a bit each) the solid statics take over the cells x0..x1, y0..y1 (and the solid
 * movers, with_movers), and apart (as the original's collision grid keeps them) those the doors
 * take; and whether any of the cells' ground is solid. */
static inline __attribute__((always_inline)) uint16_t cells_taken(int x0, int y0, int x1, int y1,
	uint16_t *doors, int *ground, int with_movers)
{
	static struct Chunk *last;
	uint16_t taken = 0, door = 0;
	int hard = 0;

	if (with_movers && movers_dirty)
		restamp();
	/* most often all in one chunk, the one last asked about (routes ask a great deal) */
	if (x0 >> 4 == x1 >> 4 && y0 >> 4 == y1 >> 4 && x0 >= 0 && y0 >= 0) {
		const struct Chunk *k = last;
		if (k == NULL || k->cx != x0 >> 4 || k->cy != y0 >> 4 || !k->grid_ok) {
			if (x0 >> 4 >= 192 || y0 >> 4 >= 192)
				goto none;
			k = last = grid(x0 >> 4, y0 >> 4);
			/* (the query itself read a chunk in: its cells' stamps were cleared, and the movers
			 * standing in it are not there till stamped. An NPC stepped onto another so) */
			if (with_movers && movers_dirty)
				restamp();
		}
		unsigned row = (unsigned) (y0 & 15) * 16;
		uint16_t bits = (uint16_t) (((2u << (x1 & 15)) - 1) & ~((1u << (x0 & 15)) - 1));
		for (int y = y0; y <= y1; y++, row += 16) {
			const uint16_t *so = k->solid_at + row, *dr = k->door_at + row;
			for (int x = x0 & 15; x <= (x1 & 15); x++) {
				taken |= so[x];
				door |= dr[x];
				if (with_movers)
					taken |= movers_at(k, (int) row + x, (x0 & ~15) + x, y);
			}
			hard |= k->ground[row >> 4] & bits;
		}
		goto done;
	}
	for (int cy = y0 >> 4; cy <= y1 >> 4; cy++)
		for (int cx = x0 >> 4; cx <= x1 >> 4; cx++) {
			if (cx < 0 || cy < 0 || cx >= 192 || cy >= 192)
				continue;
			const struct Chunk *k = grid(cx, cy);
			if (with_movers && movers_dirty)
				restamp();
			for (int y = y0 > cy * 16 ? y0 : cy * 16; y <= y1 && y < cy * 16 + 16; y++)
				for (int x = x0 > cx * 16 ? x0 : cx * 16; x <= x1 && x < cx * 16 + 16; x++) {
					int c = (y & 15) * 16 + (x & 15);
					taken |= k->solid_at[c];
					door |= k->door_at[c];
					hard |= k->ground[c >> 4] >> (c & 15) & 1;
					if (with_movers)
						taken |= movers_at(k, c, x, y);
				}
		}
	goto done;
none:
	taken = door = 0;
done:
	if (doors != NULL)
		*doors = door;
	if (ground != NULL)
		*ground = hard;
	return taken;
}

static uint16_t levels_taken(int x0, int y0, int x1, int y1, uint16_t *doors)
{
	return cells_taken(x0, y0, x1, y1, doors, NULL, 0);
}

/* A shape's footprint (cells west and north of its hot spot) and the levels it takes at z. */
static uint16_t body_of(uint16_t tf, uint8_t z, int *fx, int *fy)
{
	const struct Info *in = &info[tf & 0x3ff];

	*fx = tf & 0x8000 ? in->fy : in->fx;
	*fy = tf & 0x8000 ? in->fx : in->fy;
	return (uint16_t) (((1u << (in->height ? in->height : 1)) - 1) << z);
}

int e_clear_line(int16_t x0, int16_t y0, uint8_t z0, int16_t x1, int16_t y1, uint8_t z1)
{
	int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
	int sx = x1 > x0 ? 1 : -1, sy = y1 > y0 ? 1 : -1, n = dx > dy ? dx : dy, err = dx - dy;
	int x = x0, y = y0;
	uint16_t doors;

	for (int k = 1; k < n; k++) {
		int e2 = 2 * err;
		if (e2 > -dy) {
			err -= dy;
			x += sx;
		}
		if (e2 < dx) {
			err += dx;
			y += sy;
		}
		/* at chest height, two levels over the ground between them */
		int z = z0 + (z1 - z0) * k / n + 2;
		if (z > 15)
			z = 15;
		if (levels_taken(x, y, x, y, &doors) >> z & 1)
			return 0;
	}
	return 1;
}

int e_cell_solid(int16_t x, int16_t y, int z)
{
	uint16_t doors;

	if (z < 0 || z > 15)
		return 0;
	return ((levels_taken(x, y, x, y, &doors) | doors) >> z & 1) != 0;
}

int e_blocked(uint16_t tf, int16_t x, int16_t y, uint8_t z)
{
	int fx, fy;
	uint16_t body = body_of(tf, z, &fx, &fy), door;

	return ((levels_taken(x - fx, y - fy, x, y, &door) | door) & body) != 0;
}

/* As the original's CanWalkAt, for a body taking levels body0 << z over cells whose solid
 * levels are taken (ground: theirs is solid): nothing solid where it would stand, and something
 * under it (the ground at 0, else a solid static's top over any of the cells). */
static int walk_ok(uint16_t body0, uint16_t taken, int ground, int z)
{
	if (taken & (uint16_t) (body0 << z))
		return 0;
	return z == 0 ? !ground : (taken >> (z - 1)) & 1;
}

/* The types that swim and do not walk (e_swimmer). */
static uint16_t swimmers[4];
static uint8_t nswimmers;

void e_swimmer(int type)
{
	for (int k = 0; k < nswimmers; k++)
		if (swimmers[k] == type)
			return;
	if (nswimmers < 4)
		swimmers[nswimmers++] = (uint16_t) type;
}

static int swims(uint16_t tf)
{
	for (int k = 0; k < nswimmers; k++)
		if (swimmers[k] == (tf & 0x3ff))
			return 1;
	return 0;
}

static int terrain_ok(int x1, int y1, int x2, int y2, int mode);

/* walk_ok for a swimmer: at the water's level, all under it water, nothing solid in it. */
static int swim_ok(uint16_t body0, uint16_t taken, int x0, int y0, int x1, int y1, int z)
{
	return z == 0 && !(taken & body0) && terrain_ok(x0, y0, x1, y1, 1);
}

/* Whether shape tf can stand at x, y, z (walk_ok); with a door there, *door. */
static int can_walk(uint16_t tf, int x, int y, int z, int *door)
{
	int fx, fy, ground;
	uint16_t body0 = body_of(tf, 0, &fx, &fy), doors;
	uint16_t taken = cells_taken(x - fx, y - fy, x, y, &doors, &ground, 1);

	*door = (doors & (uint16_t) (body0 << z)) != 0;
	if (swims(tf))
		return swim_ok(body0, taken, x - fx, y - fy, x, y, z);
	return walk_ok(body0, taken, ground, z);
}

void e_body(uint16_t tf, struct EBody *b)
{
	int fx, fy;

	b->levels = body_of(tf, 0, &fx, &fy);
	b->fx = (int8_t) fx;
	b->fy = (int8_t) fy;
	b->swims = (uint8_t) swims(tf);
}

int e_step_body(const struct EBody *b, int16_t *x, int16_t *y, uint8_t *z, int dx, int dy, int through)
{
	int nx = *x + dx, ny = *y + dy, nz = *z, ground;
	uint16_t body0 = b->levels, doors;
	uint16_t taken = cells_taken(nx - b->fx, ny - b->fy, nx, ny, &doors, &ground, 1);

	if (b->swims) {
		/* a swimmer: where it is water, at its level */
		if (!swim_ok(body0, taken, nx - b->fx, ny - b->fy, nx, ny, nz))
			return E_STEP_BLOCKED;
	} else
	/* as CheckMove for a walker: its level, else one up, else one down */
	if (!walk_ok(body0, taken, ground, nz)) {
		if (nz < 15 && walk_ok(body0, taken, ground, nz + 1))
			nz++;
		else if (nz > 0 && walk_ok(body0, taken, ground, nz - 1))
			nz--;
		else
			return E_STEP_BLOCKED;
	}
	int door = (doors & (uint16_t) (body0 << nz)) != 0;
	/* a door there: the avatar's step (and a route's) stops at it; a route planned goes on */
	if (door && !through)
		return E_STEP_DOOR;
	*x = (int16_t) nx;
	*y = (int16_t) ny;
	*z = (uint8_t) nz;
	return door ? E_STEP_DOOR : E_STEP_MADE;
}

int e_step(uint16_t tf, int16_t *x, int16_t *y, uint8_t *z, int dx, int dy)
{
	struct EBody b;

	e_body(tf, &b);
	return e_step_body(&b, x, y, z, dx, dy, 0);
}

int e_can_stand(uint16_t tf, int16_t x, int16_t y, uint8_t z)
{
	int door;

	return can_walk(tf, x, y, z, &door) && !door;
}

int e_walk(uint16_t tf, int16_t *x, int16_t *y, uint8_t *z, int dx, int dy, int open_doors)
{
	/* the eight ways, from north clockwise */
	static const int8_t way_x[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
	static const int8_t way_y[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };
	int way = 0, first;

	if (dx == 0 && dy == 0)
		return E_STEP_BLOCKED;
	while (way_x[way] != dx || way_y[way] != dy)
		way++;
	/* as the original's party step: that way, else an eighth one way, else the other */
	if ((first = e_step(tf, x, y, z, dx, dy)) == E_STEP_MADE)
		return E_STEP_MADE;
	for (int turn = 1; turn <= 7; turn += 6) {
		int w = (way + turn) & 7;
		if (e_step(tf, x, y, z, way_x[w], way_y[w]) == E_STEP_MADE)
			return E_STEP_MADE;
	}
	if (first == E_STEP_DOOR && open_doors) {
		int d = e_door_at(tf, (int16_t) (*x + dx), (int16_t) (*y + dy), *z);
		if (d >= 0 && e_door_shut(d) && e_door_toggle(d))
			return E_STEP_DOOR;
	}
	return E_STEP_BLOCKED;
}

/* ---- doors, and the other movable items the game changes (a bed's cover, food eaten): each
 * one touched is kept here (where it began, where and what it is now, the chunk whose list has
 * it, whether it is gone), and put back so when its region is read again ---- */

#define MOST_DOORS 512

static struct Door {
	int16_t x0, y0;             /* where it began, as its region's file has it */
	uint16_t tf0;
	int16_t x, y;               /* now */
	uint16_t tf;
	uint8_t z;
	uint8_t gone;               /* taken out of the world */
	uint8_t added;              /* put into the world (not in its region's file) */
	uint8_t filled;             /* a container whose contents are read in (e_container_fill: 1);
	                             * its free-to-take flag set (2), and so (4); one added, temporary
	                             * (8: gone once far off, as the original's) */
	int16_t lcx, lcy;           /* the chunk whose list holds it */
	uint8_t quality;            /* one added: its quality (a pile's count, a key's lock) */
	uint8_t z1;                 /* its level as it began, + 1 (0: as now; in what was padding) */
} doors[MOST_DOORS];
static int ndoors;

static int shut_at(uint16_t tf, int x, int y, uint8_t z);

int e_door_ahead(uint16_t tf, int16_t x, int16_t y, uint8_t z, int dx, int dy)
{
	/* the cell ahead, those either side of it, the one past it; then further to the sides, and
	 * the row past it: a door opened lies along the wall, its leaf turned on its hinge, and that
	 * of a door gone through north and south was two or three cells to one side of the avatar
	 * that had just opened it facing it, past the first four (A opened it and could not shut it;
	 * one gone through east and west was found) */
	static const int8_t ahead[12] = { 1, 1, 1, 2, 1, 1, 2, 2, 2, 2, 1, 1 };
	static const int8_t side[12] = { 0, 1, -1, 0, 2, -2, 1, -1, 2, -2, 3, -3 };

	for (int i = 0; i < 12; i++) {
		int tx = ahead[i] * dx - side[i] * dy, ty = ahead[i] * dy + side[i] * dx;
		int d = e_door_at(tf, (int16_t) (x + tx), (int16_t) (y + ty), z);
		if (d >= 0)
			return d;
	}
	/* else the nearest door standing open (each one opened is kept) within 4 cells of it, not
	 * behind it, at its level: on the console a leaf opened facing it was still past those */
	int best = -1, best_far = 5;
	for (int d = 0; d < ndoors; d++) {
		const struct Door *o = &doors[d];
		const struct Info *in = &info[o->tf & 0x3ff];
		if (o->gone || !(in->flags & INFO_DOOR) || shut_at(o->tf, o->x, o->y, o->z)
			|| o->z > z + 4 || o->z + 4 < z)
			continue;
		int fx = o->tf & 0x8000 ? in->fy : in->fx, fy = o->tf & 0x8000 ? in->fx : in->fy;
		int px = x < o->x - fx ? o->x - fx : x > o->x ? o->x : x;
		int py = y < o->y - fy ? o->y - fy : y > o->y ? o->y : y;
		int ox = px - x, oy = py - y, far = ox < 0 ? -ox : ox;
		if ((oy < 0 ? -oy : oy) > far)
			far = oy < 0 ? -oy : oy;
		if (far < best_far && ox * dx + oy * dy >= 0) {
			best = d;
			best_far = far;
		}
	}
	return best;
}

/* Whether two type-and-frame words are one item's. An animated type's frame is stepped where it
 * stands in its chunk (animate), not in its region's item nor in what is kept of it: those are
 * the same by type and turn alone (as check_in_place has it). */
static int same_tf(uint16_t a, uint16_t b)
{
	return ((a ^ b) & (info[a & 0x3ff].flags & INFO_ANIMATED ? 0x83ff : 0xffff)) == 0;
}

/* In region r, the item of chunk list c (within the region) that is tf at x, y (the region's
 * cells), z; or -1. */
static int find_item(const struct Region *r, int c, uint16_t tf, int x, int y, uint8_t z)
{
	for (int i = r->start[c]; i < r->start[c + 1]; i++) {
		const struct Item *it = &r->items[i];
		if (same_tf(it->tf, tf) && it->x == (uint8_t) x && it->y == (uint8_t) y && it->z == z)
			return i;
	}
	return -1;
}

/* Item i of region r from chunk list a to the end of chunk list b. */
static void move_item(struct Region *r, int i, int a, int b)
{
	struct Item it = r->items[i];

	if (a == b)
		return;
	memmove(&r->items[i], &r->items[i + 1], (size_t) (r->start[256] - i - 1) * sizeof it);
	for (int c = a + 1; c <= 256; c++)
		r->start[c]--;
	int at = r->start[b + 1];
	memmove(&r->items[at + 1], &r->items[at], (size_t) (r->start[256] - at) * sizeof it);
	r->items[at] = it;
	for (int c = b + 1; c <= 256; c++)
		r->start[c]++;
}

/* Item it put at the end of chunk list c of region r: 0 when the region is full. */
static int insert_item(struct Region *r, int c, const struct Item *it)
{
	if (r->start[256] >= REGION_ITEMS)
		return 0;
	int at = r->start[c + 1];
	memmove(&r->items[at + 1], &r->items[at], (size_t) (r->start[256] - at) * sizeof *it);
	r->items[at] = *it;
	for (int k = c + 1; k <= 256; k++)
		r->start[k]++;
	return 1;
}

/* Item i of region r, in chunk list c, taken out. */
static void remove_item(struct Region *r, int i, int c)
{
	memmove(&r->items[i], &r->items[i + 1], (size_t) (r->start[256] - i - 1) * sizeof r->items[0]);
	for (int k = c + 1; k <= 256; k++)
		r->start[k]--;
}

static int region_of(int x, int y) { return (y >> 8) * 12 + (x >> 8); }
static int list_of(int x, int y) { return (y >> 4 & 15) * 16 + (x >> 4 & 15); }

/* A region just read: its doors as the game has left them. */
static void doors_into(struct Region *r)
{
	for (int d = 0; d < ndoors; d++) {
		struct Door *o = &doors[d];
		if (o->added) {
			/* one put there: put back, where it is now */
			if (!o->gone && region_of(o->x, o->y) == r->id) {
				struct Item it = { o->tf, (uint8_t) o->x, (uint8_t) o->y, o->z, o->quality };
				insert_item(r, list_of(o->x, o->y), &it);
			}
			continue;
		}
		int here = region_of(o->x, o->y) == r->id;
		if (region_of(o->x0, o->y0) != r->id) {
			if (here && !o->gone) {
				/* moved here from another region: put here as it now is */
				struct Item it = { o->tf, (uint8_t) o->x, (uint8_t) o->y, o->z, o->quality };
				insert_item(r, list_of(o->x, o->y), &it);
			}
			continue;
		}
		if (o->x == o->x0 && o->y == o->y0 && o->tf == o->tf0 && !o->gone && (!o->z1 || o->z1 - 1 == o->z))
			continue;
		int c = list_of(o->x0, o->y0), i = find_item(r, c, o->tf0, o->x0, o->y0, o->z1 ? o->z1 - 1 : o->z);
		if (i < 0)
			continue;
		if (o->gone || !here) {
			if (!here)
				o->quality = r->items[i].quality;   /* (gone to another region) */
			remove_item(r, i, c);
			continue;
		}
		r->items[i].tf = o->tf;
		r->items[i].x = (uint8_t) o->x;
		r->items[i].y = (uint8_t) o->y;
		r->items[i].z = o->z;
		if (region_of(o->lcx * 16, o->lcy * 16) == r->id)
			move_item(r, i, c, (o->lcy & 15) * 16 + (o->lcx & 15));
	}
}

/* A free entry of the table: a new one, or (full) one as it began given up (looked at, not
 * changed); -1 when none is. */
static int new_kept(void)
{
	if (ndoors < MOST_DOORS)
		return ndoors++;
	for (int d = 0; d < ndoors; d++)
		if (doors[d].x == doors[d].x0 && doors[d].y == doors[d].y0 && doors[d].tf == doors[d].tf0
			&& !doors[d].gone && !doors[d].added && !doors[d].filled)
			return d;
	return -1;
}

/* The handle of the door that is static s of chunk cx, cy: kept, or made; -1 if none is left. */
static int door_of(const struct Static *s, int cx, int cy)
{
	for (int d = 0; d < ndoors; d++)
		if (doors[d].x == s->x && doors[d].y == s->y && same_tf(doors[d].tf, s->tf)
			&& doors[d].z == s->z && !doors[d].gone)
			return d;
	int d = new_kept();
	if (d < 0)
		return -1;
	struct Door *o = &doors[d];
	uint16_t tf = s->tf;
	if (info[tf & 0x3ff].flags & INFO_ANIMATED) {
		/* (the static's frame may have stepped: kept with the frame its region's item has) */
		const struct Region *r = region(region_of(s->x, s->y));
		int i = region_of(cx * 16, cy * 16) == r->id
			? find_item(r, list_of(cx * 16, cy * 16), tf, s->x, s->y, s->z) : -1;
		if (i >= 0)
			tf = r->items[i].tf;
	}
	o->x0 = o->x = s->x;
	o->y0 = o->y = s->y;
	o->tf0 = o->tf = tf;
	o->z = s->z;
	o->z1 = (uint8_t) (s->z + 1);
	o->gone = 0;
	o->added = 0;
	o->filled = 0;
	o->lcx = (int16_t) cx;
	o->lcy = (int16_t) cy;
	return d;
}

/* The door a body (levels taken, cells west and north) at x, y would be in, and its chunk; NULL
 * for none. */
static const struct Static *door_in(uint16_t body, int fx, int fy, int x, int y, int *ocx, int *ocy)
{
	int x0 = x - fx, y0 = y - fy;

	for (int cy = y0 >> 4; cy <= (y + 7) >> 4; cy++)
		for (int cx = x0 >> 4; cx <= (x + 7) >> 4; cx++) {
			if (cx < 0 || cy < 0 || cx >= 192 || cy >= 192)
				continue;
			const struct Chunk *k = chunk_statics(cx, cy);
			if (!k->has_door)
				continue;
			for (uint16_t j = 0; j < k->nstatic; j++) {
				const struct Static *s = &k->statics[j];
				if (!(info[s->tf & 0x3ff].flags & INFO_DOOR) || y0 > s->y || y < s->y - s->fy
					|| x0 > s->x || x < s->x - s->fx
					|| !((((1u << (s->height ? s->height : 1)) - 1) << s->z) & body))
					continue;
				*ocx = cx;
				*ocy = cy;
				return s;
			}
		}
	return NULL;
}

int e_door_at(uint16_t tf, int16_t x, int16_t y, uint8_t z)
{
	int fx, fy, cx, cy;
	uint16_t body = body_of(tf, z, &fx, &fy);
	const struct Static *s = door_in(body, fx, fy, x, y, &cx, &cy);

	return s != NULL ? door_of(s, cx, cy) : -1;
}

static int shut_at(uint16_t tf, int x, int y, uint8_t z);

int e_open_door_at(const struct EBody *b, int16_t x, int16_t y, uint8_t z)
{
	int cx, cy;
	const struct Static *s = door_in((uint16_t) (b->levels << z), b->fx, b->fy, x, y, &cx, &cy);

	return s != NULL && !shut_at(s->tf, s->x, s->y, s->z);
}

static int door_turned(uint16_t type, int state, uint16_t *to, int *mx, int *my);
static int shut_at(uint16_t tf, int x, int y, uint8_t z);

/* Whether a body at x, y, z stands where the shut door there will be once it is opened: its
 * hinge's end, which the leaf turned still takes (a route through the door planned over that
 * cell cannot be walked: the walker opened the door, could not step on, gave up, and the door
 * shut behind it: a man of Trinsic at his own door, over and over). */
int e_door_opens_onto(const struct EBody *b, int16_t x, int16_t y, uint8_t z)
{
	int cx, cy, mx, my;
	uint16_t to;
	const struct Static *s = door_in((uint16_t) (b->levels << z), b->fx, b->fy, x, y, &cx, &cy);

	if (s == NULL || !shut_at(s->tf, s->x, s->y, s->z)
		|| !door_turned(s->tf & 0x3ff, s->tf >> 10 & 3, &to, &mx, &my))
		return 0;
	const struct Info *in = &info[to];
	int fx = s->tf & 0x8000 ? in->fy : in->fx, fy = s->tf & 0x8000 ? in->fx : in->fy;
	int ox = s->x + mx, oy = s->y + my;
	return x >= ox - fx && x - b->fx <= ox && y >= oy - fy && y - b->fy <= oy;
}

/* The levels taken at cell x, y, solid or by a door. */
static uint16_t taken_at(int x, int y)
{
	uint16_t door = 0;

	return (uint16_t) (levels_taken(x, y, x, y, &door) | door);
}

/* Whether a door tf at x, y, z is shut: in a wall, something past each end of it, along its
 * length (a wall, or the other leaf of a double door). */
static int shut_at(uint16_t tf, int x, int y, uint8_t z)
{
	const struct Info *in = &info[tf & 0x3ff];
	int fx = tf & 0x8000 ? in->fy : in->fx, fy = tf & 0x8000 ? in->fx : in->fy;
	uint16_t levels = (uint16_t) (((1u << (in->height ? in->height : 1)) - 1) << z);

	if (fx >= fy)
		return (taken_at(x - fx - 1, y) & levels) && (taken_at(x + 1, y) & levels);
	return (taken_at(x, y - fy - 1) & levels) && (taken_at(x, y + 1) & levels);
}

int e_door_shut(int door)
{
	const struct Door *o = &doors[door];

	return shut_at(o->tf, o->x, o->y, o->z);
}

void e_door_place(int door, int16_t *x, int16_t *y)
{
	*x = doors[door].x;
	*y = doors[door].y;
}

static uint8_t dirty_collect;   /* (a barge moving) */
static int16_t dirty_box[4] = { 32767, 32767, -32768, -32768 };   /* world pixels to draw again */

/* The ring's areas under a picture, to be drawn again; and the chunk's statics made again. */
static void static_changed(uint16_t tf, int x, int y, int z, int cx, int cy)
{
	int16_t r[4];
	uint8_t slot = chunk_slot[cy * 192 + cx];

	if (slot != 0) {
		chunks[slot - 1].built = 0;
		chunk_gen[slot - 1]++;
	}
	/* its grid, and those west and north its footprint may reach into */
	for (int n = 0; n < 4; n++) {
		int gx = cx - (n & 1), gy = cy - (n >> 1);
		uint8_t g = gx >= 0 && gy >= 0 ? chunk_slot[gy * 192 + gx] : 0;
		if (g != 0)
			chunks[g - 1].grid_ok = 0;
	}
	if (dirty_collect && picture_rect(tf, x, y, z, r)) {
		/* (a barge moving: its parts' places drawn again at once, at the next frame) */
		if (r[0] < dirty_box[0]) dirty_box[0] = r[0];
		if (r[1] < dirty_box[1]) dirty_box[1] = r[1];
		if (r[2] > dirty_box[2]) dirty_box[2] = r[2];
		if (r[3] > dirty_box[3]) dirty_box[3] = r[3];
	} else if (picture_rect(tf, x, y, z, r))
		for (int ay = r[1] >> 7; ay <= r[3] >> 7; ay++)
			for (int ax = r[0] >> 7; ax <= r[2] >> 7; ax++)
				if (ax >= 0 && ay >= 0 && ax < 192 && ay < 192 && in_ring(ax, ay))
					ring_stale[(ay % RING_AY) * RING_AX + ax % RING_AX] = 1;
	for (uint8_t m = 0; m < nmovers; m++)
		movers[m].cached = 0;
}

#ifdef E_CHECK_PARTS
static int check_planning(void)
{
	return planning.stage > 2;
}
static int check_stale(int ax, int ay)
{
	return ring_stale[(ay % RING_AY) * RING_AX + ax % RING_AX];
}
#endif

/* A kept item's frame alone changed (a script's animation: a moongate rising is a frame a tick):
 * its static changed where it stands in its chunk, and its part of the ring drawn again as an
 * animated static's is (animate: from a kept list after the first time), not its whole area
 * built anew, 13-15 blanks of the Jaguar's 68000 a change. Its picture's box becomes the box
 * round all its frames, so what is drawn before and after it holds for every frame; the first
 * time that changes the box, what was worked out from the old one (plans, kept lists, the
 * movers' fronts) is given up. 0: not done so (the caller goes the long way): no dataset (its
 * chunk's bins hold the box), a door (its state is its frame), a barge's part, its chunk not
 * built, or an area with no room to note it. */
static int in_ring(int ax, int ay);

static int frame_changed(uint16_t was, uint16_t tf, int x, int y, int z, int cx, int cy)
{
	uint16_t type = tf & 0x3ff;
	uint8_t slot = chunk_slot[cy * 192 + cx];

	if (chunk_data < 0 || dirty_collect || slot == 0 || !chunks[slot - 1].built || (info[type].flags & INFO_DOOR)
		|| type == 275 || type == 200 || type == 961 || type == 607 || anim_kept == NULL)
		return 0;
#if defined E_NO_ANIMATE && defined E_CHECK_PARTS
	/* (the check's build with no animation: nothing there would draw it again, and its areas are
	 * compared whole: the long way) */
	return 0;
#endif
	struct Chunk *k = &chunks[slot - 1];
	struct Static *st = NULL;
	for (uint16_t j = k->nfixed; j < k->nstatic && st == NULL; j++)
		if (same_tf(k->statics[j].tf, was) && k->statics[j].x == x && k->statics[j].y == y && k->statics[j].z == z)
			st = &k->statics[j];
	if (st == NULL)
		return 0;
	int idx = (int) (st - k->statics), n = e_shape_frames(type);
	int16_t box[4] = { 32767, 32767, -32768, -32768 };
	for (int f = 0; f < n; f++)
		grow_box(st, f, box);
	if (box[0] > box[2])
		return 0;
	/* (every area its box is in must be able to note it, before anything is changed) */
	for (int ay = box[1] >> 7; ay <= box[3] >> 7; ay++)
		for (int ax = box[0] >> 7; ax <= box[2] >> 7; ax++) {
			if (ax < 0 || ay < 0 || ax >= 192 || ay >= 192 || !in_ring(ax, ay))
				continue;
			int a = (ay % RING_AY) * RING_AX + ax % RING_AX, noted = 0;
			for (int e = 0; e < anims[a].n && !noted; e++)
				noted = anims[a].a[e].chunk == slot - 1 && anims[a].a[e].gen == chunk_gen[slot - 1]
					&& anims[a].a[e].idx == idx;
			if (!noted && !ring_stale[a] && anims[a].n >= ANIMS)
				return 0;
		}
	st->tf = tf;
	if (memcmp(st->r, box, sizeof box) != 0) {
		/* its box grown: the chunk's statics are no longer as they were for those who keep what
		 * they found (but the animated ones noted keep their places in it) */
		uint16_t gen = chunk_gen[slot - 1];
		memcpy(st->r, box, sizeof box);
		if (box[0] < k->reach[0]) k->reach[0] = box[0];
		if (box[1] < k->reach[1]) k->reach[1] = box[1];
		if (box[2] > k->reach[2]) k->reach[2] = box[2];
		if (box[3] > k->reach[3]) k->reach[3] = box[3];
		chunk_gen[slot - 1]++;
		for (int a = 0; a < RING_AX * RING_AY; a++)
			for (int e = 0; e < anims[a].n; e++)
				if (anims[a].a[e].chunk == slot - 1 && anims[a].a[e].gen == gen)
					anims[a].a[e].gen = chunk_gen[slot - 1];
		for (uint8_t m = 0; m < nmovers; m++)
			movers[m].cached = 0;
	}
	for (int ay = box[1] >> 7; ay <= box[3] >> 7; ay++)
		for (int ax = box[0] >> 7; ax <= box[2] >> 7; ax++) {
			if (ax < 0 || ay < 0 || ax >= 192 || ay >= 192)
				continue;
			/* (an area being drawn from its plan, a part a frame: from the start again) */
			for (int i = 0; plans != NULL && i < PLANS; i++)
				if (plans[i].ax == ax && plans[i].ay == ay && plans[i].drawn != 0)
					plans[i].drawn = 0;
			if (!in_ring(ax, ay))
				continue;
			int a = (ay % RING_AY) * RING_AX + ax % RING_AX, noted = 0;
			if (ring_stale[a])
				continue;       /* (to be drawn again whole) */
			for (int e = 0; e < anims[a].n && !noted; e++)
				noted = anims[a].a[e].chunk == slot - 1 && anims[a].a[e].gen == chunk_gen[slot - 1]
					&& anims[a].a[e].idx == idx;
			if (!noted) {
				int e = anims[a].n++;
				anims[a].a[e].chunk = (uint16_t) (slot - 1);
				anims[a].a[e].gen = chunk_gen[slot - 1];
				anims[a].a[e].idx = (uint16_t) idx;
				anims[a].a[e].shown = 255;      /* (no frame: drawn at the next look) */
				anim_kept[a * ANIMS + e].epoch = 0;
				anim_kept[a * ANIMS + e].boxed = 0;
			}
		}
	anim_changed = 1;
	e_stats.frame_changes++;
#ifdef E_CHECK_PARTS
	if (getenv("U7_PLAN_LOG") != NULL)
		fprintf(stderr, "FRAMECHG type %d frame %d to %d\n", type, was >> 10 & 31, tf >> 10 & 31);
#endif
	return 1;
}

/* The collision grids holding cells x0..x1, y0..y1, to be made again when next asked for: a
 * static is written into the grids of the chunks its footprint's cells lie in, and no other
 * (grid). */
static void grids_under(int x0, int y0, int x1, int y1)
{
	for (int gy = y0 >> 4; gy <= y1 >> 4; gy++)
		for (int gx = x0 >> 4; gx <= x1 >> 4; gx++) {
			uint8_t g = gx >= 0 && gy >= 0 && gx < 192 && gy < 192 ? chunk_slot[gy * 192 + gx] : 0;
			if (g != 0)
				chunks[g - 1].grid_ok = 0;
		}
}

/* The areas under a door's picture, as it is (the static's own) or as it is about to be (now), as
 * the door is changed where it stands: static st of chunk k, to tf at x, y. Their plans, made
 * with the door as it was, are given up (the one under way begun again), which no generation does
 * for them here. The ring's picture of each: where the area has a record of the leaf's part that
 * holds for this change (door_part_holds) the area is not built anew: the record is marked, and
 * the frame's drawing draws its box again from the record (door_parts_draw). Any other is to be
 * drawn again whole, as static_changed has them, counted by why. Each area by the picture that
 * lies over it, one under both once; an area neither is over gets nothing. */
#define DOOR_AREA_STALE 7       /* (for the check's counts: to be drawn again already; not in the ring) */
#define DOOR_AREA_OUT 8
static void door_areas(const struct Chunk *k, const struct Static *st, uint16_t tf, int x, int y,
	const int16_t now[4])
{
	const int16_t *old = st->r;

	for (int pass = 0; pass < 2; pass++) {
		const int16_t *r = pass ? now : old;
		for (int ay = r[1] >> 7; ay <= r[3] >> 7; ay++)
			for (int ax = r[0] >> 7; ax <= r[2] >> 7; ax++) {
				if (ax < 0 || ay < 0 || ax >= 192 || ay >= 192)
					continue;
				if (pass && ax >= old[0] >> 7 && ax <= old[2] >> 7 && ay >= old[1] >> 7 && ay <= old[3] >> 7)
					continue;           /* (under both: once) */
				struct Plan *p = plan_of(ax, ay);
				if (p != NULL && planning.stage != 0 && planning.p == p) {
					if (planning.stage > 2) {   /* (its statics found: from its chunks again, as plan_run) */
						planning.stage = 1;
						e_stats.plan_again++;
					}
				} else if (p != NULL)
					p->ax = -1;                 /* (ready, or being drawn a part a frame: its slot is nobody's) */
				if (!in_ring(ax, ay)) {
					CHECK_DOOR_AREA(st, tf, ax, ay, DOOR_AREA_OUT);
					continue;
				}
				int a = (ay % RING_AY) * RING_AX + ax % RING_AX;
				/* (the leaf turned is one of the area's statics from now on: a ceiling that comes
				 * down below it has the area drawn again, as it would had a build found it there) */
				if ((pass || (ax >= now[0] >> 7 && ax <= now[2] >> 7 && ay >= now[1] >> 7 && ay <= now[3] >> 7))
					&& ring_top[a] < st->z)
					ring_top[a] = st->z;
				if (ring_stale[a]) {
					CHECK_DOOR_AREA(st, tf, ax, ay, DOOR_AREA_STALE);
					continue;           /* (to be drawn again whole already, the door as it then stands) */
				}
				uint16_t *rec = NULL;
				int why = door_part_holds(a, k, (int) (st - k->statics), tf, x, y, &rec);
				CHECK_DOOR_AREA(st, tf, ax, ay, why);
				if (why != 0) {
					ring_stale[a] = 1;
					e_stats.door_falls[why - 1]++;
				} else
					door_part_due(a, rec);
			}
	}
}

#if defined E_CHECK_PARTS && !defined E_DOORS_OLD
static uint8_t doors_old;       /* (U7_DOORS=old: every door the long way) */
#else
#define doors_old 0
#endif

/* A kept door turned, or its frame changed, within its chunk's list (was at x0, y0; now tf at
 * x, y): its static changed where it stands, the chunk's statics not made again. The long way
 * (static_changed) builds the chunk anew, clears four grids and every mover's fronts, and with
 * the chunk's generation gone gives up the kept lists and the plans of the nine areas round it
 * and the notes of its animated statics, whose areas are then drawn again too: a door 12 cells
 * from the avatar in Trinsic cost three frames of 10, 11 and 6 blanks where a frame is 3 or 4.
 * Here what the door touched is given up by where its two pictures and footprints lie: the
 * grids its cells are in, the fronts of the movers near it, the plans of the areas under it;
 * of those areas' pictures, the door's part where it was noted for the turn, else the area drawn
 * again as before (door_areas). The static is as a chunk built anew would have it, at
 * the same place in its chunk (the check build compares the two), so what is kept by a
 * static's place still holds: the animated ones' notes, their lists, the other areas' plans,
 * the statics kept near the movers. 0, nothing changed: the caller goes the long way (no
 * dataset: its chunk's bins hold its box; a barge moving; its chunk not built; a type that is
 * not a plain door: animated, flat, or one that hides what is under it). */
static int door_in_place(uint16_t was, int x0, int y0, uint16_t tf, int x, int y, int z, int cx, int cy)
{
#ifdef E_DOORS_OLD              /* (a measurement: what the long way costs) */
	(void) was; (void) x0; (void) y0; (void) tf; (void) x; (void) y; (void) z; (void) cx; (void) cy;
	return 0;
#else
	uint16_t t0 = was & 0x3ff, t1 = tf & 0x3ff;
	uint8_t slot = chunk_slot[cy * 192 + cx];
	int16_t old[4], now[4];

	if (doors_old || chunk_data < 0 || dirty_collect || slot == 0 || !chunks[slot - 1].built
		|| !(info[t0].flags & info[t1].flags & INFO_DOOR)
		|| ((info[t0].flags | info[t1].flags) & INFO_ANIMATED)
		|| info[t0].height == 0 || info[t1].height == 0
		|| (occluders != NULL && ((occluders[t0 >> 3] >> (t0 & 7) | occluders[t1 >> 3] >> (t1 & 7)) & 1))
		|| !picture_rect(tf, x, y, z, now))
		return 0;
	struct Chunk *k = &chunks[slot - 1];
	struct Static *st = NULL;
	for (uint16_t j = k->nfixed; j < k->nstatic && st == NULL; j++)
		if (k->statics[j].tf == was && k->statics[j].x == x0 && k->statics[j].y == y0 && k->statics[j].z == z)
			st = &k->statics[j];
	if (st == NULL)
		return 0;
	/* (nothing fails from here on) */
	door_areas(k, st, tf, x, y, now);   /* (the leaf still as it was: what its areas noted is asked by it) */
	memcpy(old, st->r, sizeof old);
	grids_under(x0 - st->fx, y0 - st->fy, x0, y0);
	st->tf = tf;
	st->x = (int16_t) x;
	st->y = (int16_t) y;
	memcpy(st->r, now, sizeof now);
	set_footprint(st);
	grids_under(x - st->fx, y - st->fy, x, y);
	chunk_reach(k);             /* (its reach and what kinds it holds: those looking for a door's twin) */
	for (uint8_t m = 0; m < nmovers; m++) {
		struct Mover *v = &movers[m];
		int was_near = overlaps(old, v->near_box[0], v->near_box[1], v->near_box[2], v->near_box[3]);
		int now_near = overlaps(now, v->near_box[0], v->near_box[1], v->near_box[2], v->near_box[3]);
		/* a mover's fronts are of the statics over its box, which lies within near_box while
		 * those near it are kept: one neither picture comes near cannot have the door among
		 * them, before or after */
		if (!v->near_ok || was_near || now_near)
			v->cached = 0;
		if (now_near && !was_near)
			v->near_ok = 0;         /* (not among those kept near it: found anew) */
	}
	e_stats.doors_in_place++;
	return 1;
#endif
}

#if defined E_CHECK_PARTS && !defined E_DOORS_OLD
/* (the check: the chunk of a door changed where it stands, against the chunk made anew: the
 * door the same static at the same place, the others where they were; and the grids left as
 * they were, of the four the long way clears, against the same made anew) */
static void check_in_place(int cx, int cy, uint16_t tf, int x, int y, int z)
{
	static struct Static keep[CHUNK_STATICS];
	static unsigned long checks, bad;
	struct Chunk *k = &chunks[chunk_slot[cy * 192 + cx] - 1];
	uint16_t n = k->nstatic;
	int16_t reach[4];
	uint32_t kinds = k->kinds;
	uint8_t has[3] = { k->has_door, k->has_ambient, k->has_field };
	int wrong = 0;

	memcpy(keep, k->statics, n * sizeof *keep);
	memcpy(reach, k->reach, sizeof reach);
	k->built = 0;
	chunk_statics_now(cx, cy);
	if (k->nstatic != n || k->kinds != kinds || k->has_door != has[0] || k->has_ambient != has[1]
		|| k->has_field != has[2])
		wrong = 1;
	for (uint16_t j = 0; j < n && !wrong; j++) {
		const struct Static *a = &keep[j], *b = &k->statics[j];
		if (a->tf == tf && a->x == x && a->y == y && a->z == z)
			wrong = memcmp(a, b, sizeof *a) != 0 ? 2 : 0;       /* (the door, or its like: every byte) */
		else {
			/* (an animated one steps where it stands; one whose frame a script changed has its
			 * frames' box: its type and place) */
			uint16_t same = info[a->tf & 0x3ff].flags & INFO_ANIMATED ? 0x83ff : 0xffff;
			if (j >= k->nfixed && (a->tf & 0x3ff) == (b->tf & 0x3ff) && e_shape_frames(a->tf & 0x3ff) > 1)
				same = 0x83ff;
			wrong = ((a->tf ^ b->tf) & same) != 0 || a->x != b->x || a->y != b->y || a->z != b->z ? 3 : 0;
		}
	}
	checks++;
	if (wrong) {
		bad++;
		fprintf(stderr, "INPLACE chunk %d,%d differs (%d) from the chunk made anew: door %d frame %d at %d,%d,%d "
			"(%lu of %lu)\n", cx, cy, wrong, tf & 0x3ff, tf >> 10 & 31, x, y, z, bad, checks);
	} else if (getenv("U7_PLAN_LOG") != NULL)
		fprintf(stderr, "INPLACE chunk %d,%d door %d frame %d at %d,%d,%d the same (%lu)\n", cx, cy, tf & 0x3ff,
			tf >> 10 & 31, x, y, z, checks);
	/* (as it was: the check build goes on as the plain one does) */
	memcpy(k->statics, keep, n * sizeof *keep);
	k->nstatic = n;
	memcpy(k->reach, reach, sizeof reach);
	k->kinds = kinds;
	k->has_door = has[0];
	k->has_ambient = has[1];
	k->has_field = has[2];
	k->built = 1;
	for (int q = 0; q < 4; q++) {
		static uint16_t solid[256], door[256], ground[16];
		int gx = cx - (q & 1), gy = cy - (q >> 1), held = gx >= 0 && gy >= 0;
		/* (only where making it anew reads no chunk in: its own, and those east and south) */
		for (int e = 0; e < 4 && held; e++) {
			int ex = gx + (e & 1), ey = gy + (e >> 1);
			uint8_t g = ex < 192 && ey < 192 ? chunk_slot[ey * 192 + ex] : 0;
			held = ex >= 192 || ey >= 192 || (g != 0 && chunks[g - 1].built);
		}
		if (!held || !chunks[chunk_slot[gy * 192 + gx] - 1].grid_ok)
			continue;
		struct Chunk *g = &chunks[chunk_slot[gy * 192 + gx] - 1];
		memcpy(solid, g->solid_at, sizeof solid);
		memcpy(door, g->door_at, sizeof door);
		memcpy(ground, g->ground, sizeof ground);
		g->grid_ok = 0;
		grid(gx, gy);
		if (memcmp(solid, g->solid_at, sizeof solid) != 0 || memcmp(door, g->door_at, sizeof door) != 0
			|| memcmp(ground, g->ground, sizeof ground) != 0)
			fprintf(stderr, "GRIDCHECK chunk %d,%d: its grid left as it was differs from one made anew: door %d "
				"at %d,%d,%d\n", gx, gy, tf & 0x3ff, x, y, z);
	}
}
#define CHECK_IN_PLACE(cx, cy, tf, x, y, z) check_in_place(cx, cy, tf, x, y, z)
#else
#define CHECK_IN_PLACE(cx, cy, tf, x, y, z) ((void) 0)
#endif

/* Kept item d made tf at x, y (in its region), or taken out (gone): its region's item too. 0 when
 * it is not there, or x, y is past its region's edge (left as it is). */
static int keep_move(int d, uint16_t tf, int x, int y, int z, int gone);

static int keep_set(int d, uint16_t tf, int x, int y, int gone)
{
	return keep_move(d, tf, x, y, doors[d].z, gone);
}

/* (keep_set at level z too) */
static int keep_move(int d, uint16_t tf, int x, int y, int z, int gone)
{
	struct Door *o = &doors[d];
	struct Region *r = region(region_of(o->x, o->y));
	int c = list_of(o->lcx * 16, o->lcy * 16), i = -1;

	if (o->gone)
		return 0;
	if (region_of(o->lcx * 16, o->lcy * 16) == r->id)
		i = find_item(r, c, o->tf, o->x, o->y, o->z);
	if (i < 0 || x < 0 || y < 0 || x >= E_WORLD_CELLS || y >= E_WORLD_CELLS)
		return 0;
	if (!gone && x == o->x && y == o->y && z == o->z && tf != o->tf && ((tf ^ o->tf) & 0x83ff) == 0
		&& frame_changed(o->tf, tf, x, y, z, o->lcx, o->lcy)) {
		r->items[i].tf = tf;
		if (!o->z1)
			o->z1 = (uint8_t) (o->z + 1);
		o->tf = tf;
		return 1;
	}
	/* (a door within its chunk's list: its static changed where it stands) */
	if (!gone && z == o->z && region_of(x, y) == r->id && list_of(x, y) == c
		&& door_in_place(o->tf, o->x, o->y, tf, x, y, z, o->lcx, o->lcy)) {
		r->items[i].tf = tf;
		r->items[i].x = (uint8_t) x;
		r->items[i].y = (uint8_t) y;
		if (!o->z1)
			o->z1 = (uint8_t) (o->z + 1);
		o->tf = tf;
		o->x = (int16_t) x;
		o->y = (int16_t) y;
		CHECK_IN_PLACE(o->lcx, o->lcy, tf, x, y, z);
		return 1;
	}
	static_changed(o->tf, o->x, o->y, o->z, o->lcx, o->lcy);
	if (gone) {
		remove_item(r, i, c);
		if (o->added) {
			/* one put there, gone again: its entry free (as one unchanged, of no item) */
			o->x = o->x0;
			o->y = o->y0;
			o->tf = o->tf0 = 0;
			o->added = o->filled = o->z1 = 0;
			return 1;
		}
		o->gone = 1;
		return 1;
	}
	if (region_of(x, y) != r->id) {
		/* into another region (a ship's part sailing on): out of this one's list, into that
		 * one's (read in as need be; doors_into puts it there again when it is read anew) */
		struct Item it = r->items[i];
		remove_item(r, i, c);
		o->quality = it.quality;
		it.tf = tf;
		it.x = (uint8_t) x;
		it.y = (uint8_t) y;
		it.z = (uint8_t) z;
		if (!o->z1)
			o->z1 = (uint8_t) (o->z + 1);
		o->z = (uint8_t) z;
		struct Region *to = region(region_of(x, y));    /* (read in before it is there: not put twice) */
		o->x = (int16_t) x;
		o->y = (int16_t) y;
		o->tf = tf;
		o->lcx = (int16_t) (x >> 4);
		o->lcy = (int16_t) (y >> 4);
		insert_item(to, list_of(x, y), &it);
		static_changed(tf, x, y, o->z, o->lcx, o->lcy);
		return 1;
	}
	r->items[i].tf = tf;
	r->items[i].x = (uint8_t) x;
	r->items[i].y = (uint8_t) y;
	r->items[i].z = (uint8_t) z;
	if (!o->z1)
		o->z1 = (uint8_t) (o->z + 1);
	o->z = (uint8_t) z;
	move_item(r, i, c, list_of(x, y));
	o->tf = tf;
	o->x = (int16_t) x;
	o->y = (int16_t) y;
	o->lcx = (int16_t) (x >> 4);
	o->lcy = (int16_t) (y >> 4);
	static_changed(tf, x, y, o->z, o->lcx, o->lcy);
	return 1;
}

/* One leaf opened or shut, as its usecode does it; 0 if it can't be. */
/* What a door of that type and state turns to when toggled: its type and how far it moves. */
static int door_turned(uint16_t type, int state, uint16_t *to, int *mx, int *my)
{
	*mx = *my = 0;
	switch (type) {
	case 270: *to = 376; break;
	case 376: *to = 270; break;
	case 225: *to = 392; break;
	case 392: *to = 225; break;
	case 432: case 246:
		*to = type == 432 ? 433 : 250;
		if (state == 1)
			*my = 3;
		else
			*mx = -3;
		break;
	case 433: case 250:
		*to = type == 433 ? 432 : 246;
		if (state == 1)
			*mx = 3;
		else
			*my = -3;
		break;
	default:
		return 0;
	}
	return 1;
}

/* What a door's word becomes when it is toggled, and how far it moves; 0 if it cannot be. */
static int door_turn_of(uint16_t tf, uint16_t *turned, int *mx, int *my)
{
	int state = tf >> 10 & 3;
	uint16_t to;

	/* as the original's toggleDoor (and the doors' usecode): 2 and 3 are locked */
	if (state > 1 || !door_turned(tf & 0x3ff, state, &to, mx, my))
		return 0;
	tf = (uint16_t) ((tf & ~(3u << 10)) | (uint16_t) (state ^ 1) << 10);
	*turned = (uint16_t) ((tf & ~0x3ffu) | to);
	return 1;
}

static int door_turn(int door)
{
	struct Door *o = &doors[door];
	int mx = 0, my = 0;
	uint16_t tf;

	if (!door_turn_of(o->tf, &tf, &mx, &my))
		return 0;
	if (!keep_set(door, tf, o->x + mx, o->y + my, 0))
		return 0;
	e_stats.doors_turned++;
	return 1;
}

/* The other leaf of a double door: as the doors' usecode looks for it, the partner type (270 and
 * 432, 376 and 433, 225 and 246, 392 and 250) within 7 cells of the leaf just turned, as open or
 * shut as that one was, on its row or its column (by type and state); -1 if there is none. */
/* (its rule, for the noting of doors' parts too: the partner's type, and whether it is on the
 * leaf's row (1: the same y; 0: the same x); and whether a static is that partner) */
static int partner_kind(uint16_t type, int state, uint16_t *want, int *row)
{
	switch (type) {
	case 270: *want = 432; break;
	case 432: *want = 270; break;
	case 225: *want = 246; break;
	case 246: *want = 225; break;
	case 376: *want = 433; break;
	case 433: *want = 376; break;
	case 392: *want = 250; break;
	case 250: *want = 392; break;
	default: return 0;
	}
	*row = (type == 270 || type == 432 || type == 225 || type == 246) ? state == 0 : state == 1;
	return 1;
}

static int partner_is(const struct Static *s, uint16_t want, int state, int row, int x, int y, int z)
{
	return (s->tf & 0x3ff) == want && (s->tf >> 10 & 3) == state && s->z == z
		&& s->x >= x - 7 && s->x <= x + 7 && s->y >= y - 7 && s->y <= y + 7
		&& (row ? s->y == y : s->x == x);
}

static int partner(uint16_t type, int state, int x, int y, uint8_t z)
{
	uint16_t want;
	int row;

	if (!partner_kind(type, state, &want, &row))
		return -1;
	for (int cy = (y - 7) >> 4; cy <= (y + 7) >> 4; cy++)
		for (int cx = (x - 7) >> 4; cx <= (x + 7) >> 4; cx++) {
			if (cx < 0 || cy < 0 || cx >= 192 || cy >= 192)
				continue;
			const struct Chunk *k = chunk_statics(cx, cy);
			if (!(k->kinds >> (want & 31) & 1))
				continue;
			for (uint16_t j = 0; j < k->nstatic; j++) {
				const struct Static *s = &k->statics[j];
				if (partner_is(s, want, state, row, x, y, z))
					return door_of(s, cx, cy);
			}
		}
	return -1;
}

int e_door_toggle(int door)
{
	uint16_t type = doors[door].tf & 0x3ff;
	int state = doors[door].tf >> 10 & 3;

	if (!door_turn(door))
		return 0;
	int other = partner(type, state, doors[door].x, doors[door].y, doors[door].z);
	if (other >= 0 && other != door)
		door_turn(other);
	/* as the original's toggleDoor: Black Gate's door opening (30) or shutting (31) */
	e_sound(state == 0 ? 30 : 31, doors[door].x, doors[door].y);
	return 1;
}

/* ---- the doors' parts noted (the records and their store: above the area's build) ---- */

/* A door of the plain kind, as door_in_place takes them: standing, not animated, hiding nothing
 * under it. The records count on it: such a door is in no ceiling and no mask, and its picture is
 * its one frame's. */
static int door_plain(const struct Static *s)
{
	const struct Info *in = &info[s->tf & 0x3ff];

	return (in->flags & (INFO_DOOR | INFO_ANIMATED)) == INFO_DOOR && in->height != 0 && !is_occluder(s);
}

/* What toggling makes of a door's static, into `to`: door_turn's word and place, and the static
 * door_in_place then leaves. 0 if it is no door to be turned where it stands: locked, not plain,
 * turned out of its chunk, or with no picture turned. */
static int door_other(const struct Static *s, struct Static *to)
{
	uint16_t tf;
	int mx, my;

	if (!door_turn_of(s->tf, &tf, &mx, &my))
		return 0;
	*to = *s;
	to->tf = tf;
	to->x = (int16_t) (s->x + mx);
	to->y = (int16_t) (s->y + my);
	if (to->x >> 4 != s->x >> 4 || to->y >> 4 != s->y >> 4 || !picture_rect(tf, to->x, to->y, to->z, to->r))
		return 0;
	set_footprint(to);
	return door_plain(s) && door_plain(to);
}

/* The first step's share: the leaves over the area that could be turned, as they stand or turned,
 * among the movable statics of the nine chunks that hold a door (a door is a movable one); and
 * which are turned together, by partner()'s rule among those found. More than DOOR_LEAVES: none
 * of the area's is noted. */
static void doors_over(void)
{
	const int16_t *part = bld.part;

	for (int q = 0; q < 9; q++) {
		const struct Chunk *n = bld.near[q];
		if (n == NULL || !n->has_door)
			continue;
		const struct Static *s = &n->statics[n->nfixed];
		for (uint16_t j = n->nfixed; j < n->nstatic; j++, s++) {
			struct Static to;
			/* (a door far off is not asked how it turns: one passed by wrongly would only have no
			 * record here, and the area be drawn whole when it turned) */
			if (!(info[s->tf & 0x3ff].flags & INFO_DOOR) || s->z > ceiling
				|| s->r[0] > part[2] + DOOR_FAR || s->r[2] < part[0] - DOOR_FAR
				|| s->r[1] > part[3] + DOOR_FAR || s->r[3] < part[1] - DOOR_FAR
				|| !door_other(s, &to))
				continue;
			int there = overlaps(to.r, part[0], part[1], part[2], part[3]);
			if (!there && !overlaps(s->r, part[0], part[1], part[2], part[3]))
				continue;
			if (ndoor_what == DOOR_LEAVES) {
				ndoor_what = 0;
				e_stats.doors_refused[DOOR_NO_MANY]++;
				return;
			}
			struct DoorWhat *w = &door_what[ndoor_what++];
			w->s = s;
			w->q = (uint8_t) q;
			w->idx = (uint8_t) j;
			w->unit = 255;
			w->there = (uint8_t) there;
			w->hidden = w->no = 0;
			w->at = w->skip = -1;
			w->tf = s->tf;
		}
	}
	struct DoorWhat *end = door_what + ndoor_what;
	for (struct DoorWhat *w = door_what; w < end; w++) {
		const struct Static *s = w->s;
		struct Static to;
		uint16_t want;
		int row, state = s->tf >> 10 & 3;
		if (w->unit != 255)
			continue;
		w->unit = (uint8_t) (w - door_what);
		/* (the other leaf: as partner() finds it once this one is turned, the first that will do) */
		if (!partner_kind(s->tf & 0x3ff, state, &want, &row) || !door_other(s, &to))
			continue;
		for (struct DoorWhat *o = door_what; o < end; o++)
			if (o != w && partner_is(o->s, want, state, row, to.x, to.y, s->z)) {
				if (o->unit == 255)
					o->unit = w->unit;
				break;
			}
	}
}

/* And once the occluders are raised: each leaf turned, whether they hide it (the mask's room is
 * the pairs' by the time the unit is noted). */
static void doors_masked(void)
{
	for (struct DoorWhat *w = door_what; w < door_what + ndoor_what; w++) {
		struct Static to;
		if (!door_other(w->s, &to)) {
			w->no = DOOR_NO_CHANGED + 1;
			continue;
		}
		w->hidden = (uint8_t) occ_hidden(NULL, bld.nocc, &to);
	}
}

/* Which of two standing ones is drawn first, by their pictures and footprints: area_pairs' test
 * (it has its own, inline). Below 0: a first; above: b; 0: their pictures are apart, or neither
 * need be. */
static inline int edge_order(const struct Edge *a, const struct Edge *b)
{
	if (b->x0 > a->x1 || b->x1 < a->x0 || b->y0 > a->y1 || b->y1 < a->y0)
		return 0;
	int xc = a->cx1 < b->cx0 ? -1 : a->cx0 > b->cx1 ? 1 : 0;
	int yc = a->cy1 < b->cy0 ? -1 : a->cy0 > b->cy1 ? 1 : 0;
	int zc = a->z1 <= b->z0 ? -1 : a->z0 >= b->z1 ? 1 : 0;

	if (xc == 0 && yc == 0)
		return zc != 0 ? zc : a->z0 != b->z0 ? (a->z0 > b->z0 ? 1 : -1)
			: a->z1 != b->z1 ? (a->z1 < b->z1 ? 1 : -1) : 0;
	if (zc != 0 && (xc == 0 || xc == zc) && (yc == 0 || yc == zc))
		return zc;
	if (xc == 0)
		return yc;
	if (yc == 0)
		return xc;
	return xc == yc ? xc : 0;
}

/* The walk made again with a unit turned. A build with its leaves turned would gather the same
 * statics in the same order but for the leaves: each leaf as it stands gone, each leaf turned (if
 * its picture is then over the area) at the place its chunk and static give it (DoorWhat's at).
 * Its "drawn before" lists would be this build's, each in rising order as these are, without the
 * leaves as they stand and with the leaves turned where they are drawn first (the marks, set
 * from edge_order). So the walk below is that build's visit(): each list gone through with the
 * turned leaves taken at their places in it. Its order goes to alt.seq (a leaf turned is nloc +
 * its number), each static's place in it to alt.pos.
 *
 * What the walk and the lists ask of each static they have by its number alone, in words and
 * bytes past the "drawn before" lists (doors_note lays them out): its marks, where its list
 * starts, its chunk and static. A struct's field by number is a multiply on the 68000, and
 * these are asked for at every step. */
#define ALT_SEEN 1
#define ALT_PRED(k) (2 << (k) * 2)      /* this one is drawn before leaf k turned */
#define ALT_SUCC(k) (4 << (k) * 2)      /* leaf k turned is drawn before this one */
#define ALT_OUT 32                      /* out of its order among the others, the unit turned */
#define ALT_HIDDEN 64                   /* the occluders hide it */
#define ALT_IN 128                      /* drawn in the unit's box */
static struct {
	const struct DoorWhat *w[2];
	uint8_t n, done[2];
	uint8_t before[2];          /* the other leaf turned is drawn before this one turned */
	uint16_t *seq, *pos, *inv, nseq;
	const uint16_t *start, *word;       /* by static: where its "drawn before" list starts; its chunk and static */
	uint8_t *mark;
	uint32_t steps;
} alt;

static void alt_visit(uint16_t i);

static void alt_leaf(int k)
{
	if (alt.done[k])
		return;
	alt.done[k] = 1;
	int other = alt.n == 2 && alt.before[k] ? 1 - k : -1;
	uint8_t before = (uint8_t) ALT_PRED(k);
	const uint8_t *m = alt.mark;
	for (uint16_t p = 0; p < nloc; p++, m++) {
		if (other >= 0 && alt.w[other]->at <= (int) p) {
			alt_leaf(other);
			other = -1;
		}
		if ((*m & before) && !(*m & ALT_SEEN))
			alt_visit(p);
	}
	if (other >= 0)
		alt_leaf(other);
	alt.steps += nloc;
	alt.seq[alt.nseq++] = (uint16_t) (nloc + k);
}

/* (Its callers ask the mark first as well: most of a list's are seen already, and the call alone,
 * with its registers kept, was a quarter of the walk's time on the 68000.) */
static void alt_visit(uint16_t i)
{
	uint8_t m = alt.mark[i];

	if (m & ALT_SEEN)
		return;                 /* (or a leaf as it stands: marked so before the walk) */
	alt.mark[i] = m | ALT_SEEN;
	int due = (m & ALT_SUCC(0) ? 1 : 0) | (m & ALT_SUCC(1) ? 2 : 0);
	const uint16_t *k = loc_preds + alt.start[i], *end = loc_preds + alt.start[i + 1];
	alt.steps += (uint32_t) (alt.start[i + 1] - alt.start[i]) + 1;
	for (; k < end; k++) {
		uint16_t p = *k;
		if ((due & 1) && alt.w[0]->at <= (int) p) {
			due &= ~1;
			alt_leaf(0);
		}
		if ((due & 2) && alt.w[1]->at <= (int) p) {
			due &= ~2;
			alt_leaf(1);
		}
		if (!(alt.mark[p] & ALT_SEEN))
			alt_visit(p);
	}
	if (due & 1)
		alt_leaf(0);
	if (due & 2)
		alt_leaf(1);
	alt.pos[i] = alt.nseq;
	alt.seq[alt.nseq++] = i;
}

/* A static's picture box for all it may show: an animated one's, round all its frames (either
 * way round, for one turned: grow_box's and picture_rect's). */
static const int16_t *door_reach(const struct Static *s, int16_t r[4])
{
	uint16_t type = s->tf & 0x3ff;

	if (!(info[type].flags & INFO_ANIMATED))
		return s->r;
	memcpy(r, s->r, 4 * sizeof r[0]);
	for (int f = e_shape_frames(type) - 1; f >= 0; f--) {
		int16_t p[4];
		grow_box(s, f, r);
		if (picture_rect((uint16_t) ((s->tf & ~(31u << 10)) | (uint16_t) f << 10), s->x, s->y, s->z, p)) {
			r[0] = p[0] < r[0] ? p[0] : r[0];
			r[1] = p[1] < r[1] ? p[1] : r[1];
			r[2] = p[2] > r[2] ? p[2] : r[2];
			r[3] = p[3] > r[3] ? p[3] : r[3];
		}
	}
	return r;
}

/* A box grown to hold r where it lies in the part. */
static void door_box(int16_t box[4], const int16_t r[4], const int16_t part[4])
{
	int16_t x0 = r[0] > part[0] ? r[0] : part[0], y0 = r[1] > part[1] ? r[1] : part[1];
	int16_t x1 = r[2] < part[2] ? r[2] : part[2], y1 = r[3] < part[3] ? r[3] : part[3];

	if (x0 > x1 || y0 > y1)
		return;
	box[0] = x0 < box[0] ? x0 : box[0];
	box[1] = y0 < box[1] ? y0 : box[1];
	box[2] = x1 > box[2] ? x1 : box[2];
	box[3] = y1 > box[3] ? y1 : box[3];
}

/* One unit's record (leaf a, and b if not -1, of door_what) written to out, which has room for
 * `room` words: its words; or, not noted, less than 0: why (-(DOOR_NO_...) - 1). The build is
 * done: its order is in loc_order, and doors_note has laid out the walk's room. */
static int door_unit(int a, int b, uint16_t *out, int room)
{
	const int16_t *part = bld.part;
	const struct Static *is[2] = { NULL, NULL };
	struct Static turned[2];
	struct Edge e[2];
	int16_t box[4] = { 32767, 32767, -32768, -32768 };
	uint32_t tests = 0;
	int clean = !bld.flat_hidden;

	alt.w[0] = &door_what[a];
	alt.w[1] = b >= 0 ? &door_what[b] : NULL;
	alt.n = b >= 0 ? 2 : 1;
	alt.done[0] = alt.done[1] = alt.before[0] = alt.before[1] = 0;
	alt.steps = 0;
	for (int k = 0; k < alt.n; k++) {
		const struct DoorWhat *w = alt.w[k];
		const struct Static *s = is[k] = w->s;
		const int16_t *t = turned[k].r;
		if (s->tf != w->tf || !door_other(s, &turned[k]))
			return -(DOOR_NO_CHANGED + 1);      /* (changed where it stands since the plan found it) */
		/* (The mask lies over the box round the part and the pictures of all that was found but
		 * the plain doors (area_begin's u), so it is the same whichever way the leaves stand: the
		 * mask of a build with them turned is this one, what it hides of the others the same, and
		 * what it hides of the leaf turned what doors_masked found.) */
		if (w->skip >= 0)
			door_box(box, s->r, part);
		if (w->there)
			door_box(box, t, part);
		if (w->hidden)
			clean = 0;
	}
	if (box[0] > box[2])
		return -(DOOR_NO_CUT + 1);
	{
		/* (the marks: none yet but which of them the occluders hide, and the leaves as they
		 * stand, which the walk is to pass by) */
		const struct Local *l = loc;
		uint8_t *m = alt.mark;
		for (uint16_t i = 0; i < nloc; i++, l++)
			*m++ = l->hidden ? ALT_HIDDEN : 0;
		for (int k = 0; k < alt.n; k++)
			if (alt.w[k]->skip >= 0)
				alt.mark[alt.w[k]->skip] |= ALT_SEEN;
	}
	/* each leaf turned against the others, and the two against each other: which is drawn first */
	for (int k = 0; k < alt.n; k++) {
		const struct Static *t = &turned[k];
		if (!alt.w[k]->there)
			continue;
		e[k].x0 = t->r[0];
		e[k].y0 = t->r[1];
		e[k].x1 = t->r[2];
		e[k].y1 = t->r[3];
		e[k].cx1 = t->x;
		e[k].cx0 = (int16_t) (t->x - t->fx);
		e[k].cy1 = t->y;
		e[k].cy0 = (int16_t) (t->y - t->fy);
		e[k].z0 = t->z;
		e[k].z1 = (uint8_t) (t->z + t->height);
		const struct Edge *o = edges;
		uint8_t *m = alt.mark, pred = (uint8_t) ALT_PRED(k), succ = (uint8_t) ALT_SUCC(k);
		for (uint16_t i = 0; i < nloc; i++, o++, m++) {
			if (*m & ALT_SEEN)
				continue;
			int r = edge_order(o, &e[k]);
			if (r < 0)
				*m |= pred;
			else if (r > 0)
				*m |= succ;
		}
		tests += nloc;
	}
	if (alt.n == 2 && alt.w[0]->there && alt.w[1]->there) {
		int r = edge_order(&e[0], &e[1]);
		if (r < 0)
			alt.before[1] = 1;
		else if (r > 0)
			alt.before[0] = 1;
	}
	alt.nseq = 0;
	for (uint16_t i = 0; i < nloc; i++) {
		for (int k = 0; k < alt.n; k++)
			if (!alt.done[k] && alt.w[k]->there && alt.w[k]->at <= (int) i)
				alt_leaf(k);
		if (!(alt.mark[i] & ALT_SEEN))
			alt_visit(i);
	}
	for (int k = 0; k < alt.n; k++)
		if (alt.w[k]->there)
			alt_leaf(k);

	/* the others, as they are drawn now against as they would be: one drawn after another now
	 * and before it then is out of order, and so is that other. Where the pictures of two such
	 * meet, the area turned is not the area as it is: into the box. (One the occluders hide is
	 * drawn in neither; but under a lower ceiling it might be: the record is then not clean.) */
	uint16_t *inv = alt.inv, most = 0, least = 0xffff;
	int ninv = 0, grown = 0, skip0 = alt.w[0]->skip, skip1 = alt.n == 2 ? alt.w[1]->skip : -1;
	for (uint16_t j = 0; j < nloc; j++) {
		uint16_t i = loc_order[j];
		if (i == skip0 || i == skip1)
			continue;
		if (alt.pos[i] < most)
			alt.mark[i] |= ALT_OUT;
		else
			most = alt.pos[i];
	}
	for (uint16_t j = nloc; j-- > 0; ) {
		uint16_t i = loc_order[j];
		if (i == skip0 || i == skip1)
			continue;
		if (alt.pos[i] > least)
			alt.mark[i] |= ALT_OUT;
		else
			least = alt.pos[i];
	}
	/* (those out of order, each asked once as loc is gone through: its box for all it may show
	 * and its place in the order turned, which the pairs below want over and over; by its
	 * number alone each is a multiply, and an animated one's box a pass over its frames. Its
	 * place among them goes where its place in the order was, so the next loop lists them as
	 * they are drawn now.) */
	int16_t reach[DOOR_INV][4];
	uint16_t then[DOOR_INV];
	{
		const struct Local *l = loc;
		const uint8_t *m = alt.mark;
		uint16_t *at = alt.pos;
		for (uint16_t i = 0; i < nloc; i++, l++, m++, at++) {
			if (!(*m & ALT_OUT))
				continue;
			if (*m & ALT_HIDDEN) {
				clean = 0;
				continue;
			}
			if (ninv == DOOR_INV)
				return -(DOOR_NO_INV + 1);
			const int16_t *r = door_reach(l->s, reach[ninv]);
			if (r != reach[ninv])
				memcpy(reach[ninv], r, sizeof reach[ninv]);
			then[ninv] = *at;
			*at = (uint16_t) ninv++;
		}
	}
	for (uint16_t j = 0, n = 0; j < nloc && n < ninv; j++) {
		uint16_t i = loc_order[j];
		if ((alt.mark[i] & (ALT_OUT | ALT_HIDDEN)) == ALT_OUT)
			inv[n++] = alt.pos[i];
	}
	for (int x = 0; x < ninv; x++) {
		const int16_t *rx = reach[inv[x]];
		uint16_t at = then[inv[x]];
		for (int y = x + 1; y < ninv; y++) {
			const int16_t *ry = reach[inv[y]];
			int16_t both[4];
			if (at < then[inv[y]])
				continue;       /* (these two the same way round) */
			both[0] = rx[0] > ry[0] ? rx[0] : ry[0];
			both[1] = rx[1] > ry[1] ? rx[1] : ry[1];
			both[2] = rx[2] < ry[2] ? rx[2] : ry[2];
			both[3] = rx[3] < ry[3] ? rx[3] : ry[3];
			if (both[0] > both[2] || both[1] > both[3])
				continue;
			int16_t was0 = box[0], was1 = box[1], was2 = box[2], was3 = box[3];
			door_box(box, both, part);
			grown |= was0 != box[0] || was1 != box[1] || was2 != box[2] || was3 != box[3];
		}
		tests += (uint32_t) (ninv - x - 1);
	}
	/* (to whole cells: the tiles are drawn a cell at a time) */
	box[0] = (int16_t) (box[0] & ~7);
	box[1] = (int16_t) (box[1] & ~7);
	box[2] = (int16_t) (box[2] | 7);
	box[3] = (int16_t) (box[3] | 7);
	{
		/* which of them are drawn in the box, as the area's own drawing takes them (in_only):
		 * the picture over it, or animated; none the occluders hide */
		const struct Local *l = loc;
		const uint16_t *word = alt.word;
		uint8_t *m = alt.mark;
		for (uint16_t i = 0; i < nloc; i++, l++, word++, m++)
			if ((*word & 0x8000)
				|| (l->r[0] <= box[2] && box[0] <= l->r[2] && l->r[1] <= box[3] && box[1] <= l->r[3])) {
				if (*m & ALT_HIDDEN)
					clean = 0;
				else
					*m |= ALT_IN;
			}
	}

	/* the record: the flat ones drawn in the box, then the standing ones as they are, then as
	 * they would be */
	uint16_t *o = out + DP_HEAD, *end = out + room;
	int nf = 0, na = 0, nb = 0;
	if (room < DP_HEAD)
		return -(DOOR_NO_ROOM + 1);
	const uint16_t *flat = loc_preds + AREA_EDGES;
	for (uint16_t j = 0; j < bld.nflat; j++) {
		const struct Static *s;
		flat -= FLAT_WORDS;
		memcpy(&s, flat + 1, sizeof s);
		if (!(flat[0] & 0x8000)
			&& !(s->r[0] <= box[2] && box[0] <= s->r[2] && s->r[1] <= box[3] && box[1] <= s->r[3]))
			continue;
		if (o == end)
			return -(DOOR_NO_ROOM + 1);
		*o++ = flat[0] & 0x7fff;
		nf++;
	}
	for (uint16_t j = 0; j < nloc; j++) {
		uint16_t i = loc_order[j];
		if (!(alt.mark[i] & ALT_IN))
			continue;
		if (o == end)
			return -(DOOR_NO_ROOM + 1);
		*o++ = alt.word[i] & 0x7fff;
		na++;
	}
	for (uint16_t j = 0; j < alt.nseq; j++) {
		uint16_t i = alt.seq[j];
		if (i >= nloc ? alt.w[i - nloc]->hidden : !(alt.mark[i] & ALT_IN))
			continue;
		if (o == end)
			return -(DOOR_NO_ROOM + 1);
		*o++ = i >= nloc ? (uint16_t) (alt.w[i - nloc]->q << 8 | alt.w[i - nloc]->idx) : alt.word[i] & 0x7fff;
		nb++;
	}
	if (nf > 255 || na > 255 || nb > 255)
		return -(DOOR_NO_ROOM + 1);
	int flags = (clean ? DP_CLEAN : 0) | (is[0]->tf & 0x400 ? DP_NOTED0 : 0)
		| (alt.n == 2 && (is[1]->tf & 0x400) ? DP_NOTED1 : 0);
	out[0] = (uint16_t) (alt.w[0]->q << 8 | alt.w[0]->idx);
	out[1] = alt.n == 2 ? (uint16_t) (alt.w[1]->q << 8 | alt.w[1]->idx) : 0xffff;
	out[2] = (uint16_t) ((box[0] - part[0]) >> 3 | (box[1] - part[1]) >> 3 << 4 | (box[2] - part[0]) >> 3 << 8
		| (box[3] - part[1]) >> 3 << 12);
	out[3] = (uint16_t) (nf | na << 8);
	out[4] = (uint16_t) (nb | flags << 8);
	e_stats.door_tests += tests;
	e_stats.door_steps += alt.steps;
	e_stats.door_grown += (uint32_t) grown;
	return (int) (o - out);
}

/* The last step's share: a record for each unit found over the area: into the plan, after its
 * list, or (built at once) the ring slot's block, at the end of the store. None if the build
 * was cut short anywhere (a build with a leaf turned might be cut elsewhere), or has not the room
 * the walk wants past its lists: its order (nloc + 2 words), each static's place in it (nloc),
 * those out of order (DOOR_INV), and by static its list's start (nloc + 1), its chunk and
 * static (nloc) and its marks (nloc bytes); with the flat ones noted at the room's top. */
static void doors_note(void)
{
	uint16_t *out = door_words + door_used;
	int room = DOOR_WORDS - door_used, used = 0;
	uint32_t need = bld.npairs + ((uint32_t) nloc << 2) + nloc + DOOR_INV + 8 + (uint32_t) bld.nflat * FLAT_WORDS;
	int cut = nloc >= AREA_OBJECTS || need > AREA_EDGES || bld.flat_over;

	if (plan_rec != NULL) {
		room = plan_rec->n > PLAN_ITEMS ? 0 : PLAN_ITEMS - plan_rec->n;
		out = plan_rec->list + PLAN_ITEMS - room;
	}
	if (!cut) {
		uint16_t *start, *word;
		const struct Local *l = loc;
		const struct Edge *e = edges;
		alt.seq = loc_preds + bld.npairs;
		alt.pos = alt.seq + nloc + 2;
		alt.inv = alt.pos + nloc;
		alt.start = start = alt.inv + DOOR_INV;
		alt.word = word = start + nloc + 1;
		alt.mark = (uint8_t *) (word + nloc);
		for (uint16_t i = 0; i < nloc; i++, l++, e++) {
			*start++ = l->pred;
			*word++ = e->pad;
		}
		*start = l->pred;
	}
	for (int a = 0; a < ndoor_what; a++) {
		int b = -1, no = door_what[a].no;
		if (door_what[a].unit != a)
			continue;
		for (int k = a + 1; k < ndoor_what; k++)
			if (door_what[k].unit == a) {
				b = k;
				no = no ? no : door_what[k].no;
			}
		int n = cut ? -(DOOR_NO_CUT + 1) : no ? -no : door_unit(a, b, out + used, room - used);
		if (n < 0) {
			e_stats.doors_refused[-n - 1]++;
			continue;
		}
		used += n;
		if (plan_rec != NULL)
			e_stats.doors_planned++;
		else
			e_stats.doors_noted++;
	}
	if (plan_rec != NULL)
		plan_rec->ndoor = (uint16_t) used;
	else if (used != 0) {
		door_block[bld.slot].at = door_used;
		door_block[bld.slot].n = (uint16_t) used;
		door_block[bld.slot].ceiling = ceiling;
		door_used = (uint16_t) (door_used + used);
		/* (its chunks as they now are: the count a later change of them moves on. The slot's
		 * kept lists are none the worse: a whole build has just begun them all again) */
		kept_serial(bld.slot, bld.near);
		door_block[bld.slot].moved = kept_moved[bld.slot];
	}
}

/* ---- the doors' parts drawn again from their records ---- */

/* A record's box of area ax, ay drawn again from the record: its tiles, the flat ones, then the
 * standing ones of list A, or (turned) of list B: as draw_area_kept draws an animated static's
 * part. */
static void door_part_draw(int ax, int ay, struct Chunk *const near[9], const uint16_t *rec, int turned)
{
	int16_t rx = (int16_t) (ax % RING_AX * 128), ry = (int16_t) (ay % RING_AY * 128);
	int16_t ox = (int16_t) (ax * 128 - rx), oy = (int16_t) (ay * 128 - ry);
	int cx0 = rec[2] & 15, cy0 = rec[2] >> 4 & 15, cx1 = rec[2] >> 8 & 15, cy1 = rec[2] >> 12;
	const int16_t clip[4] = { (int16_t) (rx + cx0 * 8), (int16_t) (ry + cy0 * 8), (int16_t) (rx + cx1 * 8 + 7),
		(int16_t) (ry + cy1 * 8 + 7) };
	int nflat = rec[3] & 255, na = rec[3] >> 8, nb = rec[4] & 255;
	const uint16_t *it = rec + DP_HEAD;
	struct ETileChunk tc;

	flats_ready(near[4]);
	tc.cells = near[4]->cells + (cy0 * 16 + cx0) * 2;
	tc.to = ring.pixels + (ry + cy0 * 8) * RING_W + rx + cx0 * 8;
	tc.across = (uint32_t) (cx1 - cx0 + 1);
	tc.down = (uint32_t) (cy1 - cy0 + 1);
	eb_tiles(&ring, flat_table, &tc, 1);
	for (int i = 0; i < nflat; i++, it++)
		draw_static(&ring, clip, &near[*it >> 8]->statics[*it & 255], ox, oy);
	if (turned)
		it += na;
	for (int i = turned ? nb : na; i > 0; i--, it++)
		draw_static(&ring, clip, &near[*it >> 8]->statics[*it & 255], ox, oy);
}

/* Ring slot a's nine chunks, into near: 1 if they are the ones its records were noted from, their
 * statics found no other way since (kept_serial has seen no change, and there is none it has yet
 * to see). No chunk is read in. */
static int door_block_holds(int a, struct Chunk *near[9])
{
	int ax = ring_ax[a], ay = ring_ay[a], q = 0;

	if (door_block[a].n == 0 || door_block[a].moved != kept_moved[a])
		return 0;
	for (int cy = ay - 1; cy <= ay + 1; cy++)
		for (int cx = ax - 1; cx <= ax + 1; cx++, q++) {
			uint8_t c = 255;
			near[q] = NULL;
			if (cx >= 0 && cy >= 0 && cx < 192 && cy < 192) {
				uint8_t slot = chunk_slot[cy * 192 + cx];
				if (slot == 0 || !chunks[slot - 1].built)
					return 0;
				c = (uint8_t) (slot - 1);
				near[q] = &chunks[c];
			}
			if (kept_slot[a][q] != c || (c != 255 && kept_gen[a][q] != chunk_gen[c]))
				return 0;
		}
	return 1;
}

/* Whether a record of slot a's block (its chunks in near, as door_block_holds has them) holds as
 * things stand, however its own leaves are turned: 0, or why not (DOOR_FALL_...). The ceiling
 * must be the one it was noted under, or a lower one that hides none of the area's statics nor a
 * leaf, the record saying nothing it counts on was hidden; and the other units noted with it
 * must stand as they were noted: its lists have their leaves so. */
static int door_rec_holds(int a, struct Chunk *const near[9], const uint16_t *rec)
{
	const uint16_t *recs = door_words + door_block[a].at;

	if (ceiling != door_block[a].ceiling) {
		if (ceiling > door_block[a].ceiling || ring_top[a] > ceiling || !(rec[4] >> 8 & DP_CLEAN))
			return DOOR_FALL_CEILING;
		for (int l = 0; l < 2; l++)
			if (rec[l] != 0xffff && near[rec[l] >> 8]->statics[rec[l] & 255].z > ceiling)
				return DOOR_FALL_CEILING;
	}
	for (uint16_t at = 0; at < door_block[a].n; ) {
		const uint16_t *o = recs + at;
		for (int l = 0; l < 2 && o != rec; l++)
			if (o[l] != 0xffff && (near[o[l] >> 8]->statics[o[l] & 255].tf >> 10 & 1) != (o[4] >> 8 >> l & 1))
				return DOOR_FALL_OTHER;
		at = (uint16_t) (at + DP_HEAD + (o[3] & 255) + (o[3] >> 8) + (o[4] & 255));
	}
	return 0;
}

/* Whether ring slot a has a record for a leaf (static idx of chunk k) that holds for the leaf's
 * change to tf at x, y, about to be made: 0, and the record to *found; else why not
 * (DOOR_FALL_...). Nothing is changed and no chunk read in. It holds if the change is the door's
 * own turn, the block's chunks are as they were, and the record holds as things stand (above).
 * (Whether its own two leaves are then turned alike is for the drawing to see: they are turned
 * one after the other.) */
static int door_part_holds(int a, const struct Chunk *k, int idx, uint16_t tf, int x, int y, uint16_t **found)
{
	struct Chunk *near[9];
	struct Static to;
	int leaf = 0;

	if (!door_other(&k->statics[idx], &to) || to.tf != tf || to.x != x || to.y != y)
		return DOOR_FALL_TURN;
	if (door_block[a].n == 0)
		return DOOR_FALL_NONE;
	if (!door_block_holds(a, near))
		return DOOR_FALL_MOVED;
	while (leaf < 9 && near[leaf] != k)
		leaf++;
	uint16_t *recs = door_words + door_block[a].at, word = (uint16_t) (leaf << 8 | idx);
	*found = NULL;
	for (uint16_t at = 0; at < door_block[a].n && *found == NULL; ) {
		uint16_t *rec = recs + at;
		if (rec[0] == word || rec[1] == word)
			*found = rec;
		at = (uint16_t) (at + DP_HEAD + (rec[3] & 255) + (rec[3] >> 8) + (rec[4] & 255));
	}
	if (*found == NULL)
		return DOOR_FALL_NONE;
	return door_rec_holds(a, near, *found);
}

/* A record of slot a marked: its box to be drawn again at the frame's drawing. An animated
 * static's kept list over the box was made with the door as it was: given up, and made again the
 * long way when the static next steps. (One whose box is clear of the record's stays: the door
 * draws nothing there, and where the turn changes which of two others is drawn first their
 * pictures meet inside the record's box alone.) */
static void door_part_due(int a, uint16_t *rec)
{
	rec[4] |= DP_DUE << 8;
	doors_due = 1;
	if (anim_kept == NULL)
		return;
	int16_t wx = (int16_t) (ring_ax[a] * 128), wy = (int16_t) (ring_ay[a] * 128);
	int16_t x0 = (int16_t) (wx + (rec[2] & 15) * 8), y0 = (int16_t) (wy + (rec[2] >> 4 & 15) * 8);
	int16_t x1 = (int16_t) (wx + (rec[2] >> 8 & 15) * 8 + 7), y1 = (int16_t) (wy + (rec[2] >> 12) * 8 + 7);
	struct AnimKept *kp = &anim_kept[a * ANIMS];
	for (int e = 0; e < anims[a].n; e++, kp++)
		if (kp->epoch != 0 && overlaps(kp->box, x0, y0, x1, y1)) {
			kp->epoch = 0;
			e_stats.door_lists++;
		}
	/* (and the one list of an area with too many to note each: anim_many) */
	kp = &anim_kept[RING_AX * RING_AY * ANIMS + a];
	if (anims[a].many && kp->epoch != 0 && overlaps(kp->box, x0, y0, x1, y1)) {
		kp->epoch = 0;
		e_stats.door_lists++;
	}
}

/* How a record's leaves stand against how they were noted: 0 as noted, 1 turned, -1 one of its
 * two turned and the other not. */
static int door_part_turned(struct Chunk *const near[9], const uint16_t *rec)
{
	int turned = -1;

	for (int l = 0; l < 2; l++)
		if (rec[l] != 0xffff) {
			int is = (near[rec[l] >> 8]->statics[rec[l] & 255].tf >> 10 & 1) != (rec[4] >> 8 >> l & 1);
			if (turned >= 0 && is != turned)
				return -1;
			turned = is;
		}
	return turned;
}

/* The frame's drawing of them: each record marked since the last has its box drawn again from
 * its list for the leaves as they now stand. Every ring slot's, in view or beside it: a door an
 * NPC turns beside the view is right when the view comes to it, and its area is not given up for
 * it. What was asked when the record was marked is asked again, for what has changed since
 * (another door of the area turned, the ceiling, a chunk), and its two leaves must be turned
 * alike; where it does not hold the area is drawn again whole instead. */
static void door_parts_draw(void)
{
	if (!doors_due)
		return;
	doors_due = 0;
	for (int a = 0; a < RING_AX * RING_AY; a++) {
		struct Chunk *near[9];
		int ax = ring_ax[a], ay = ring_ay[a], holds = -1;
		uint16_t *recs = door_words + door_block[a].at;
		for (uint16_t at = 0; at < door_block[a].n; ) {
			uint16_t *rec = recs + at;
			at = (uint16_t) (at + DP_HEAD + (rec[3] & 255) + (rec[3] >> 8) + (rec[4] & 255));
			if (!(rec[4] >> 8 & DP_DUE))
				continue;
			rec[4] &= (uint16_t) ~(DP_DUE << 8);
			if (ax < 0 || ring_stale[a])
				continue;           /* (to be drawn again whole, the door as it stands) */
			if (holds < 0)
				holds = door_block_holds(a, near);
			int why = holds ? door_rec_holds(a, near, rec) : DOOR_FALL_MOVED;
			int turned = why == 0 ? door_part_turned(near, rec) : -1;
			if (why == 0 && turned < 0)
				why = DOOR_FALL_MIXED;
			if (why != 0) {
				ring_stale[a] = 1;
				e_stats.door_falls[why - 1]++;
				continue;
			}
			door_part_draw(ax, ay, near, rec, turned);
			rec[4] = (uint16_t) (turned ? rec[4] | DP_SHOWN << 8 : rec[4] & ~(DP_SHOWN << 8));
			e_stats.door_parts++;
			e_stats.why += 65536;
			CHECK_DOOR_PART(ax, ay, near, rec, turned);
		}
	}
}

/* How many of the ring's areas from ax0, ay0 to ax1, ay1 have a door's part not drawn as its
 * leaves stand (a test's: none, once a frame is drawn; e_view_owed). */
static int door_parts_owed(int ax0, int ay0, int ax1, int ay1)
{
	int n = 0;

	for (int a = 0; a < RING_AX * RING_AY; a++) {
		struct Chunk *near[9];
		int ax = ring_ax[a], ay = ring_ay[a], owed = 0;
		if (ax < ax0 || ax > ax1 || ay < ay0 || ay > ay1 || ring_stale[a] || !door_block_holds(a, near))
			continue;
		const uint16_t *recs = door_words + door_block[a].at;
		for (uint16_t at = 0; at < door_block[a].n; ) {
			const uint16_t *rec = recs + at;
			if (door_part_turned(near, rec) != (rec[4] >> 8 & DP_SHOWN ? 1 : 0))
				owed = 1;
			at = (uint16_t) (at + DP_HEAD + (rec[3] & 255) + (rec[3] >> 8) + (rec[4] & 255));
		}
		n += owed;
	}
	return n;
}

/* The ring's pixels the core wrote itself, not by the backend's calls (e_ring_changed): their
 * box, in the ring, since it was last asked. */
static int16_t ring_box[4] = { 1, 1, 0, 0 };

int e_ring_changed(int16_t r[4])
{
	if (ring_box[0] > ring_box[2])
		return 0;
	memcpy(r, ring_box, sizeof ring_box);
	ring_box[0] = 1;
	ring_box[2] = 0;
	return 1;
}

#ifdef E_CHECK_PARTS
/* ---- the check of the doors' parts noted (the PC's build with -DE_CHECK_PARTS; NOTECHECK says
 * where one fails). Each record as it is noted (of an area built at once: after the build; of a
 * plan: at its last step, the ring's slot borrowed) against the real thing: the box listed the
 * long way (as an animated static's part is the first time) with the leaves as they stand, which
 * should give the flat ones and list A; the leaves then really turned where they stand, as
 * door_in_place leaves them, and the box listed again: the flat ones and list B. Then the
 * pictures: the whole area drawn anew with the leaves turned, and as they stand; the box drawn
 * from the record over the one should make the other, both ways, over the whole area: outside
 * the box nothing was owed. Where the record says it holds under a lower ceiling (DP_CLEAN), all
 * of it again under the lowest that hides none of the area's statics. And all put back: the
 * leaves, the ring's pixels, the build's store (a plan may be part made in it), the counts.
 *
 * A plan's records are also compared, once it is drawn, with those the same area built at once
 * notes (check_plan builds it).
 *
 * At a door's change where it stands (door_areas), each area under its picture, as it was or as
 * it now is, is counted by what becomes of it (U7_NOTE_LOG says each). Where its record held and
 * its box was drawn again from it (door_parts_draw), the leaves by then really turned by the
 * engine itself: the box listed the long way then should give the list it was drawn from, and
 * the area drawn anew the same picture: within the box (PARTCHECK door), and in the build with no
 * animation (-DE_NO_ANIMATE), where no animated static is a step behind outside it, over the
 * whole area (PARTCHECK door-area). And at each frame's drawing every record that holds should be
 * shown as its leaves stand (NOTECHECK shown): no leaf turned with its part left as it was. ---- */
static struct {
	unsigned long built, planned, clean, bad;   /* records proved: of areas built at once, of plans,
	                                             * under a lower ceiling too; and those that failed */
	unsigned long plan_same, plan_differs, plan_only, built_only;       /* plans drawn, against the area built */
	unsigned long why[9];                       /* doors changed in place: their areas, by what became of them */
	unsigned long served, served_bad, unshown;  /* boxes drawn from their records, against the area drawn anew;
	                                             * records found not shown as their leaves stand */
	unsigned long lower;                        /* ... of those drawn, under a lower ceiling than they were noted */
} note_n;
static const char *const note_whys[9] = { "its record holds", "not the door's own turn", "no record",
	"a chunk of its nine changed", "the ceiling", "another unit not as noted", "its leaves not turned alike",
	"to be drawn again already", "not in the ring" };
static uint16_t note_list[AREA_OBJECTS * 2];

static void note_report(void)
{
	fprintf(stderr, "NOTES proved: %lu of areas built at once, %lu of plans, %lu of them under a lower ceiling too; "
		"%lu failed. Plans drawn: %lu with the records the area built at once has, %lu with others, %lu with "
		"records where it has none, %lu with none where it has\n", note_n.built, note_n.planned, note_n.clean,
		note_n.bad, note_n.plan_same, note_n.plan_differs, note_n.plan_only, note_n.built_only);
	fprintf(stderr, "NOTES at %lu doors changed in place, their areas:", (unsigned long) e_stats.doors_in_place);
	for (int i = 0; i < 9; i++)
		fprintf(stderr, " %lu %s%s", note_n.why[i], note_whys[i], i < 8 ? "," : "\n");
	fprintf(stderr, "NOTES of the boxes drawn from their records: %lu the same as the box listed and the area drawn "
		"anew, %lu not (%lu of them all under a lower ceiling than noted); %lu records found not shown as their "
		"leaves stand\n", note_n.served, note_n.served_bad, note_n.lower, note_n.unshown);
}

static void note_begin(void)
{
	static uint8_t said;

	if (!said) {
		said = 1;
		atexit(note_report);
	}
}

/* The box listed the long way, into note_list: how many (more than there is room for: no list). */
static int note_listing(int ax, int ay, const int16_t box[4])
{
	const int16_t whole[4] = { (int16_t) (ax * 128), (int16_t) (ay * 128), (int16_t) (ax * 128 + 127),
		(int16_t) (ay * 128 + 127) };

	anim_rec = note_list;
	anim_rec_max = (int) (sizeof note_list / sizeof note_list[0]);
	anim_rec_n = 0;
	anim_only = box;
	draw_area_part(ax, ay, whole, 0);
	anim_only = NULL;
	anim_rec = NULL;
	return anim_rec_n;
}

/* The listing against a record's flat ones and its list A, or (turned) B: -1 the same, else where
 * they first differ. */
static int note_differs(const uint16_t *rec, int turned, int n)
{
	int nflat = rec[3] & 255, na = rec[3] >> 8, nb = rec[4] & 255, nlist = turned ? nb : na;
	const uint16_t *flats = rec + DP_HEAD, *list = flats + nflat + (turned ? na : 0);

	for (int i = 0; i < n && i < nflat + nlist; i++)
		if (note_list[i] != (i < nflat ? flats[i] : list[i - nflat]))
			return i;
	return n == nflat + nlist ? -1 : n < nflat + nlist ? n : nflat + nlist;
}

static void note_say(const char *how, int ax, int ay, struct Chunk *const near[9], const uint16_t *rec,
	const char *what, int a, int b)
{
	const struct Static *s = &near[rec[0] >> 8]->statics[rec[0] & 255];

	fprintf(stderr, "NOTECHECK %s: area %d,%d door %d frame %d at %d,%d,%d (leaf %04x%s) box %d,%d-%d,%d, %d flat, "
		"%d as noted, %d turned, ceiling %d: ", how, ax, ay, s->tf & 0x3ff, s->tf >> 10 & 31, s->x, s->y, s->z,
		rec[0], rec[1] != 0xffff ? " and another" : "", rec[2] & 15, rec[2] >> 4 & 15, rec[2] >> 8 & 15,
		rec[2] >> 12, rec[3] & 255, rec[3] >> 8, rec[4] & 255, ceiling);
	fprintf(stderr, what, a, b);
	fprintf(stderr, "\n");
	if (getenv("U7_NOTE_LOG") != NULL) {
		int nflat = rec[3] & 255, na = rec[3] >> 8, nb = rec[4] & 255;
		fprintf(stderr, "  flat:");
		for (int i = 0; i < nflat; i++)
			fprintf(stderr, " %04x", rec[DP_HEAD + i]);
		fprintf(stderr, "\n  as noted:");
		for (int i = 0; i < na; i++)
			fprintf(stderr, " %04x", rec[DP_HEAD + nflat + i]);
		fprintf(stderr, "\n  turned:");
		for (int i = 0; i < nb; i++)
			fprintf(stderr, " %04x", rec[DP_HEAD + nflat + na + i]);
		fprintf(stderr, "\n  listed:");
		for (int i = 0; i < anim_rec_n && i < (int) (sizeof note_list / sizeof note_list[0]); i++)
			fprintf(stderr, " %04x", note_list[i]);
		fprintf(stderr, "\n");
	}
}

/* A record's leaves and their chunks' reach kept (keep 1), turned where they stand (keep 0, turn
 * 1), or put back as kept (neither). */
static void note_leaves(struct Chunk *const near[9], const uint16_t *rec, int keep, int turn)
{
	static struct Static was[2];
	static struct { int16_t reach[4]; uint32_t kinds; uint8_t has[3]; } of[2];

	for (int l = 0; l < 2; l++) {
		if (rec[l] == 0xffff)
			continue;
		struct Chunk *k = near[rec[l] >> 8];
		struct Static *s = &k->statics[rec[l] & 255], to;
		if (keep) {
			was[l] = *s;
			memcpy(of[l].reach, k->reach, sizeof of[l].reach);
			of[l].kinds = k->kinds;
			of[l].has[0] = k->has_door;
			of[l].has[1] = k->has_ambient;
			of[l].has[2] = k->has_field;
		} else if (turn) {
			if (door_other(s, &to))
				*s = to;
			chunk_reach(k);
		}
	}
	for (int l = 1; l >= 0 && !keep && !turn; l--) {
		if (rec[l] == 0xffff)
			continue;
		struct Chunk *k = near[rec[l] >> 8];
		k->statics[rec[l] & 255] = was[l];
		memcpy(k->reach, of[l].reach, sizeof of[l].reach);
		k->kinds = of[l].kinds;
		k->has_door = of[l].has[0];
		k->has_ambient = of[l].has[1];
		k->has_field = of[l].has[2];
	}
}

/* The ring's picture of the area against one kept: the pixels that differ in the box (*in) and
 * outside it (*out). */
static void note_pixels(int ax, int ay, const uint16_t *rec, const uint8_t *kept, int *in, int *out)
{
	const uint8_t *at = ring.pixels + (ay % RING_AY * 128) * RING_W + ax % RING_AX * 128;
	int x0 = (rec[2] & 15) * 8, y0 = (rec[2] >> 4 & 15) * 8, x1 = (rec[2] >> 8 & 15) * 8 + 7, y1 = (rec[2] >> 12) * 8 + 7;

	*in = *out = 0;
	eb_finish();
	for (int y = 0; y < 128; y++)
		for (int x = 0; x < 128; x++)
			if (at[y * RING_W + x] != kept[y * 128 + x]) {
				if (x >= x0 && x <= x1 && y >= y0 && y <= y1)
					(*in)++;
				else
					(*out)++;
			}
}

static void ring_changed(int ax, int ay)
{
	int16_t x0 = (int16_t) (ax % RING_AX * 128), y0 = (int16_t) (ay % RING_AY * 128);
	if (ring_box[0] > ring_box[2]) {
		ring_box[0] = x0;
		ring_box[1] = y0;
		ring_box[2] = (int16_t) (x0 + 127);
		ring_box[3] = (int16_t) (y0 + 127);
		return;
	}
	ring_box[0] = x0 < ring_box[0] ? x0 : ring_box[0];
	ring_box[1] = y0 < ring_box[1] ? y0 : ring_box[1];
	ring_box[2] = x0 + 127 > ring_box[2] ? (int16_t) (x0 + 127) : ring_box[2];
	ring_box[3] = y0 + 127 > ring_box[3] ? (int16_t) (y0 + 127) : ring_box[3];
}

static void note_copy(int ax, int ay, uint8_t *kept, int back)
{
	uint8_t *at = ring.pixels + (ay % RING_AY * 128) * RING_W + ax % RING_AX * 128;

	eb_finish();
	if (back)
		ring_changed(ax, ay);
	for (int y = 0; y < 128; y++)
		if (back)
			memcpy(at + y * RING_W, kept + y * 128, 128);
		else
			memcpy(kept + y * 128, at + y * RING_W, 128);
}

/* One record against the real thing (above): how many ways it fails; -1 if its two leaves do
 * not stand alike (one turned since it was noted, the other not: nothing to prove). */
static int note_prove(int ax, int ay, struct Chunk *const near[9], const uint16_t *rec, const char *how)
{
	static uint8_t anew[2][128 * 128];
	const int16_t whole[4] = { (int16_t) (ax * 128), (int16_t) (ay * 128), (int16_t) (ax * 128 + 127),
		(int16_t) (ay * 128 + 127) };
	const int16_t box[4] = { (int16_t) (whole[0] + (rec[2] & 15) * 8), (int16_t) (whole[1] + (rec[2] >> 4 & 15) * 8),
		(int16_t) (whole[0] + (rec[2] >> 8 & 15) * 8 + 7), (int16_t) (whole[1] + (rec[2] >> 12) * 8 + 7) };
	int flags = rec[4] >> 8, turned = -1, bad = 0, n, at, in, out;

	for (int l = 0; l < 2; l++) {
		if (rec[l] == 0xffff)
			continue;
		const struct Chunk *k = near[rec[l] >> 8];
		struct Static to, back;
		if (k == NULL || (rec[l] & 255) >= k->nstatic) {
			fprintf(stderr, "NOTECHECK %s: area %d,%d: no static for leaf %04x\n", how, ax, ay, rec[l]);
			return 1;
		}
		const struct Static *s = &k->statics[rec[l] & 255];
		int is = (s->tf >> 10 & 1) != (flags >> l & 1);
		if (turned >= 0 && is != turned)
			return -1;
		turned = is;
		/* (turned and turned again, a leaf is as it was: every byte) */
		if (!door_other(s, &to) || !door_other(&to, &back) || memcmp(&back, s, sizeof back) != 0) {
			note_say(how, ax, ay, near, rec, "leaf %d cannot be turned, or turned twice is not as it was", l, 0);
			return 1;
		}
	}
	note_leaves(near, rec, 1, 0);
	n = note_listing(ax, ay, box);
	if ((at = note_differs(rec, turned, n)) >= 0) {
		note_say(how, ax, ay, near, rec, "as it stands, its list differs from the box listed at %d of %d", at, n);
		bad++;
	}
	note_leaves(near, rec, 0, 1);
	n = note_listing(ax, ay, box);
	if ((at = note_differs(rec, !turned, n)) >= 0) {
		note_say(how, ax, ay, near, rec, "turned, its list differs from the box listed at %d of %d", at, n);
		bad++;
	}
	draw_area_part(ax, ay, whole, 0);
	note_copy(ax, ay, anew[1], 0);
	note_leaves(near, rec, 0, 0);
	draw_area_part(ax, ay, whole, 0);
	note_copy(ax, ay, anew[0], 0);
	note_leaves(near, rec, 0, 1);
	door_part_draw(ax, ay, near, rec, !turned);
	note_pixels(ax, ay, rec, anew[1], &in, &out);
	if (in != 0 || out != 0) {
		note_say(how, ax, ay, near, rec, "turned and its box drawn from the record, %d pixels in the box and %d "
			"outside it differ from the area drawn anew", in, out);
		bad++;
	}
	note_copy(ax, ay, anew[1], 1);
	note_leaves(near, rec, 0, 0);
	door_part_draw(ax, ay, near, rec, turned);
	note_pixels(ax, ay, rec, anew[0], &in, &out);
	if (in != 0 || out != 0) {
		note_say(how, ax, ay, near, rec, "turned back and its box drawn from the record, %d pixels in the box "
			"and %d outside it differ from the area drawn anew", in, out);
		bad++;
	}
	return bad;
}

/* What the check's drawing changes kept (keep), or put back: the ring slot's pixels, the build's
 * store and a plan's progress in it, the counts, the chunks' and regions' ages. (The shapes it
 * reads in stay read in.) Two stores: the doors' checks' (note_state), and check_part's own for
 * a plan under way (check_keep), which a door's check may hold the other around. */
struct CheckKept {
	uint8_t pixels[128 * 128];
	struct EStats stats;
	struct Build bld;
	struct Edge edges[AREA_OBJECTS];
	struct DoorWhat what[DOOR_LEAVES];
	uint8_t nwhat, stage;
	uint16_t nloc, nlocorder;
	int16_t mask[4];
	uint32_t age_now, chunk_age[CHUNK_SLOTS], region_age[REGION_SLOTS];
	struct Local *loc;
	uint32_t *pairs;
	uint16_t *preds, *order;
};

static void state_keep(struct CheckKept *k, int ax, int ay, int keep)
{
	if (k->loc == NULL) {
		k->loc = malloc((AREA_OBJECTS + 1) * sizeof *k->loc);
		k->pairs = malloc(AREA_EDGES * 4);
		k->preds = malloc(AREA_EDGES * 2);
		k->order = malloc(AREA_OBJECTS * 2);
	}
	note_copy(ax, ay, k->pixels, !keep);
	if (keep) {
		k->stats = e_stats;
		k->bld = bld;
		memcpy(k->edges, edges, sizeof edges);
		memcpy(k->what, door_what, sizeof door_what);
		k->nwhat = ndoor_what;
		k->stage = planning.stage;
		k->nloc = nloc;
		k->nlocorder = nlocorder;
		k->mask[0] = mask_x;
		k->mask[1] = mask_y;
		k->mask[2] = mask_w;
		k->mask[3] = mask_h;
		k->age_now = age_now;
		for (int i = 0; i < CHUNK_SLOTS; i++)
			k->chunk_age[i] = chunks[i].age;
		for (int i = 0; i < REGION_SLOTS; i++)
			k->region_age[i] = regions[i].age;
		memcpy(k->loc, loc, (AREA_OBJECTS + 1) * sizeof *loc);
		memcpy(k->pairs, loc_pairs, AREA_EDGES * 4);
		memcpy(k->preds, loc_preds, AREA_EDGES * 2);
		memcpy(k->order, loc_order, AREA_OBJECTS * 2);
		planning.stage = 0;     /* (none under way, for the check's drawing to begin again) */
		return;
	}
	uint32_t loads = e_stats.shape_loads, bytes = e_stats.shape_bytes, time = e_stats.load_time;
	e_stats = k->stats;
	e_stats.shape_loads = loads;
	e_stats.shape_bytes = bytes;
	e_stats.load_time = time;
	bld = k->bld;
	memcpy(edges, k->edges, sizeof edges);
	memcpy(door_what, k->what, sizeof door_what);
	ndoor_what = k->nwhat;
	planning.stage = k->stage;
	nloc = k->nloc;
	nlocorder = k->nlocorder;
	mask_x = k->mask[0];
	mask_y = k->mask[1];
	mask_w = k->mask[2];
	mask_h = k->mask[3];
	age_now = k->age_now;
	for (int i = 0; i < CHUNK_SLOTS; i++)
		chunks[i].age = k->chunk_age[i];
	for (int i = 0; i < REGION_SLOTS; i++)
		regions[i].age = k->region_age[i];
	memcpy(loc, k->loc, (AREA_OBJECTS + 1) * sizeof *loc);
	memcpy(loc_pairs, k->pairs, AREA_EDGES * 4);
	memcpy(loc_preds, k->preds, AREA_EDGES * 2);
	memcpy(loc_order, k->order, AREA_OBJECTS * 2);
}

static void note_state(int ax, int ay, int keep)
{
	static struct CheckKept kept;
	state_keep(&kept, ax, ay, keep);
}

static void check_keep(int ax, int ay, int keep)
{
	static struct CheckKept kept;
	state_keep(&kept, ax, ay, keep);
}

/* The nine chunks round an area, if all are held with their statics found (none read in). */
static int note_chunks(int ax, int ay, struct Chunk *near[9])
{
	for (int cy = ay - 1; cy <= ay + 1; cy++)
		for (int cx = ax - 1; cx <= ax + 1; cx++, near++) {
			*near = NULL;
			if (cx < 0 || cy < 0 || cx >= 192 || cy >= 192)
				continue;
			uint8_t slot = chunk_slot[cy * 192 + cx];
			if (slot == 0 || !chunks[slot - 1].built)
				return 0;
			*near = &chunks[slot - 1];
		}
	return 1;
}

/* The records just noted for area ax, ay (of the ring, or a plan's), each proved. top: the
 * highest level among the area's statics. */
static void check_notes(int ax, int ay, const uint16_t *recs, int words, int top, const char *how)
{
	struct Chunk *near[9];

	note_begin();
	if (!note_chunks(ax, ay, near)) {
		fprintf(stderr, "NOTECHECK %s: area %d,%d: a chunk of its nine is not held\n", how, ax, ay);
		return;
	}
	note_state(ax, ay, 1);
	for (int at = 0; at < words; ) {
		const uint16_t *rec = recs + at;
		int bad = note_prove(ax, ay, near, rec, how);
		/* (and under a lower ceiling, where the record says it holds there: the lowest that hides
		 * none of the area's statics nor a leaf) */
		if (bad == 0 && (rec[4] >> 8 & DP_CLEAN)) {
			uint8_t was = ceiling;
			int low = top;
			for (int l = 0; l < 2; l++)
				if (rec[l] != 0xffff && near[rec[l] >> 8]->statics[rec[l] & 255].z > low)
					low = near[rec[l] >> 8]->statics[rec[l] & 255].z;
			if (low < ceiling) {
				ceiling = (uint8_t) low;
				bad = note_prove(ax, ay, near, rec, how[0] == 'b' ? "built, a lower ceiling" : "planned, a lower ceiling");
				ceiling = was;
				note_n.clean++;
			}
		}
		if (bad < 0)
			note_say(how, ax, ay, near, rec, "its two leaves do not stand alike as it is noted", 0, 0);
		if (bad != 0)
			note_n.bad++;
		if (how[0] == 'b')
			note_n.built++;
		else
			note_n.planned++;
		at += DP_HEAD + (rec[3] & 255) + (rec[3] >> 8) + (rec[4] & 255);
	}
	note_state(ax, ay, 0);
}

/* An area drawn from its plan, then built at once (check_plan): the records the plan gave the
 * ring against those the build noted. */
static void check_plan_notes(int ax, int ay, const uint16_t *planned, int words)
{
	int slot = (ay % RING_AY) * RING_AX + ax % RING_AX, n = door_block[slot].n;

	if (words == 0 && n == 0)
		return;
	if (words == 0)
		note_n.built_only++;
	else if (n == 0)
		note_n.plan_only++;
	else if (n != words || memcmp(planned, door_words + door_block[slot].at, (size_t) n * 2) != 0) {
		note_n.plan_differs++;
		fprintf(stderr, "NOTECHECK plan: area %d,%d: its records as planned (%d words) differ from those of the "
			"area built at once (%d)\n", ax, ay, words, n);
	} else
		note_n.plan_same++;
}

/* An area under a door about to be changed where it stands (door_areas), by what becomes of it
 * (note_whys): counted, and said. */
static void check_door_area(const struct Static *st, uint16_t tf, int ax, int ay, int why)
{
	note_begin();
	note_n.why[why]++;
	if (getenv("U7_NOTE_LOG") != NULL)
		fprintf(stderr, "NOTE turn: door %d frame %d at %d,%d,%d to %d frame %d: area %d,%d %s\n", st->tf & 0x3ff,
			st->tf >> 10 & 31, st->x, st->y, st->z, tf & 0x3ff, tf >> 10 & 31, ax, ay, note_whys[why]);
}

/* A record's box just drawn again from the record (door_parts_draw), its leaves turned by the
 * engine itself: the box listed the long way now, against the list it was drawn from; and the
 * area drawn anew, against the ring's picture: within the box, and (the build with no animation)
 * over the whole area. The ring is left as the record's drawing made it, and the build's store
 * as it was: a plan under way goes on, as in the plain build. */
static void check_door_part(int ax, int ay, struct Chunk *const near[9], const uint16_t *rec, int turned)
{
	const int16_t whole[4] = { (int16_t) (ax * 128), (int16_t) (ay * 128), (int16_t) (ax * 128 + 127),
		(int16_t) (ay * 128 + 127) };
	const int16_t box[4] = { (int16_t) (whole[0] + (rec[2] & 15) * 8), (int16_t) (whole[1] + (rec[2] >> 4 & 15) * 8),
		(int16_t) (whole[0] + (rec[2] >> 8 & 15) * 8 + 7), (int16_t) (whole[1] + (rec[2] >> 12) * 8 + 7) };
	const struct Static *st = &near[rec[0] >> 8]->statics[rec[0] & 255];
	int type = st->tf & 0x3ff, n, differs, pixels;

	note_begin();
	note_state(ax, ay, 1);
	n = note_listing(ax, ay, box);
	differs = note_differs(rec, turned, n);
	if (differs >= 0)
		note_say("drawn", ax, ay, near, rec, "its list differs from the box listed at %d of %d", differs, n);
	note_state(ax, ay, 0);
	note_state(ax, ay, 1);
	pixels = check_part(ax, ay, "door", type, box);
#ifdef E_NO_ANIMATE
	{
		/* (not while another record of the area is still marked, two doors of it turned in one
		 * frame: its box is as it was until door_parts_draw comes to it, or gives the area up) */
		int a = (ay % RING_AY) * RING_AX + ax % RING_AX, more = 0;
		const uint16_t *recs = door_words + door_block[a].at;
		for (uint16_t at = 0; at < door_block[a].n; ) {
			const uint16_t *o = recs + at;
			if (o != rec && (o[4] >> 8 & DP_DUE))
				more = 1;
			at = (uint16_t) (at + DP_HEAD + (o[3] & 255) + (o[3] >> 8) + (o[4] & 255));
		}
		if (!more)
			pixels += check_part(ax, ay, "door-area", type, whole);
	}
#else
	(void) whole;
#endif
	note_state(ax, ay, 0);
	if (differs >= 0 || pixels != 0)
		note_n.served_bad++;
	else
		note_n.served++;
	if (ceiling != door_block[(ay % RING_AY) * RING_AX + ax % RING_AX].ceiling)
		note_n.lower++;
	if (getenv("U7_NOTE_LOG") != NULL)
		fprintf(stderr, "NOTE drawn: area %d,%d door %d frame %d at %d,%d,%d: box %d,%d-%d,%d from its list %s%s\n",
			ax, ay, type, st->tf >> 10 & 31, st->x, st->y, st->z, rec[2] & 15, rec[2] >> 4 & 15, rec[2] >> 8 & 15,
			rec[2] >> 12, turned ? "turned" : "as noted", differs >= 0 || pixels != 0 ? ": NOT the same" : "");
}

/* A frame's drawing, the doors' parts drawn: every record of the ring that holds should be shown
 * as its leaves stand. */
static void check_doors_shown(void)
{
	for (int a = 0; a < RING_AX * RING_AY; a++) {
		struct Chunk *near[9];
		if (ring_ax[a] < 0 || ring_stale[a] || !door_block_holds(a, near))
			continue;
		const uint16_t *recs = door_words + door_block[a].at;
		for (uint16_t at = 0; at < door_block[a].n; ) {
			const uint16_t *rec = recs + at;
			int turned = door_part_turned(near, rec);
			if (turned != (rec[4] >> 8 & DP_SHOWN ? 1 : 0)) {
				note_begin();
				note_n.unshown++;
				note_say("shown", ring_ax[a], ring_ay[a], near, rec, "its leaves stand %d, its box is drawn as %d "
					"(0 as noted, 1 turned, -1 not alike), and the area is not to be drawn again", turned,
					rec[4] >> 8 & DP_SHOWN ? 1 : 0);
			}
			at = (uint16_t) (at + DP_HEAD + (rec[3] & 255) + (rec[3] >> 8) + (rec[4] & 255));
		}
	}
}
#endif

static uint8_t unseen[128];     /* a bit a type: TFA's transparent */

/* Whether a search for all things leaves type out: eggs and what hatches (class 7), a barge's
 * marker (9), the transparent. Exult's rule for FindNearby with no mask. */
static int left_out(int type)
{
	return info[type].cls == 7 || info[type].cls == 9 || (unseen[type >> 3] >> (type & 7) & 1);
}

static int things_in(uint16_t type, int16_t x0, int16_t y0, int16_t x1, int16_t y1, struct EThing *out,
	int most, int far)
{
	int16_t wx0, wy0, wx1, wy1;
	int n = 0;

	e_near_window(&wx0, &wy0, &wx1, &wy1);
	if (!far) {
		x0 = x0 < wx0 ? wx0 : x0;
		y0 = y0 < wy0 ? wy0 : y0;
		x1 = x1 > wx1 ? wx1 : x1;
		y1 = y1 > wy1 ? wy1 : y1;
	}
	x0 = x0 < 0 ? 0 : x0;
	y0 = y0 < 0 ? 0 : y0;
	x1 = x1 > E_WORLD_CELLS - 1 ? E_WORLD_CELLS - 1 : x1;
	y1 = y1 > E_WORLD_CELLS - 1 ? E_WORLD_CELLS - 1 : y1;
	for (int cy = y0 >> 4; cy <= y1 >> 4 && y0 <= y1; cy++)
		for (int cx = x0 >> 4; cx <= x1 >> 4 && x0 <= x1; cx++) {
			if (type == E_THINGS_ANY || cx < wx0 >> 4 || cx > wx1 >> 4 || cy < wy0 >> 4 || cy > wy1 >> 4) {
				/* past the chunks kept: a region read in already gives its movable ones (the
				 * horn's twin across the water; none read in for it). All things: the movable
				 * ones, so from the region's items here too. */
				const struct Region *r = NULL;
				for (int g = 0; g < REGION_SLOTS; g++)
					if (regions[g].id == (cy >> 4) * 12 + (cx >> 4) && regions[g].items != NULL)
						r = &regions[g];
				int c = (cy & 15) * 16 + (cx & 15), rx = (cx >> 4) << 8, ry = (cy >> 4) << 8;
				for (int i = r != NULL ? r->start[c] : 0; r != NULL && i < r->start[c + 1] && n < most; i++) {
					const struct Item *it = &r->items[i];
					if ((type == E_THINGS_ANY ? left_out(it->tf & 0x3ff) : (it->tf & 0x3ff) != type)
						|| rx + it->x < x0 || rx + it->x > x1 || ry + it->y < y0 || ry + it->y > y1)
						continue;
					out[n].tf = it->tf;
					out[n].x = (int16_t) (rx + it->x);
					out[n].y = (int16_t) (ry + it->y);
					out[n].z = it->z;
					n++;
				}
				continue;
			}
			const struct Chunk *k = chunk_statics(cx, cy);
			if (!(k->kinds >> (type & 31) & 1))
				continue;
			for (uint16_t j = 0; j < k->nstatic && n < most; j++) {
				const struct Static *s = &k->statics[j];
				if ((s->tf & 0x3ff) != type || s->x < x0 || s->x > x1 || s->y < y0 || s->y > y1)
					continue;
				out[n].tf = s->tf;
				out[n].x = s->x;
				out[n].y = s->y;
				out[n].z = s->z;
				n++;
			}
		}
	return n;
}

/* Whether a fire or a field (a campfire 825, a fire field 895, poison 900, sleep 902, caltrops
 * 756: what an NPC standing in is hurt by) is among the statics of the chunks over those cells,
 * of those kept (e_things looks no further). Nearly always none: and e_things, asked for each of
 * the five at every step of every NPC, was a twentieth of the 68000's time walking. */
int e_fields_in(int16_t x0, int16_t y0, int16_t x1, int16_t y1)
{
	int16_t wx0, wy0, wx1, wy1;

	e_near_window(&wx0, &wy0, &wx1, &wy1);
	x0 = x0 < wx0 ? wx0 : x0;
	y0 = y0 < wy0 ? wy0 : y0;
	x1 = x1 > wx1 ? wx1 : x1;
	y1 = y1 > wy1 ? wy1 : y1;
	x0 = x0 < 0 ? 0 : x0;
	y0 = y0 < 0 ? 0 : y0;
	x1 = x1 > E_WORLD_CELLS - 1 ? E_WORLD_CELLS - 1 : x1;
	y1 = y1 > E_WORLD_CELLS - 1 ? E_WORLD_CELLS - 1 : y1;
	for (int cy = y0 >> 4; cy <= y1 >> 4 && y0 <= y1; cy++)
		for (int cx = x0 >> 4; cx <= x1 >> 4 && x0 <= x1; cx++)
			if (chunk_statics(cx, cy)->has_field)
				return 1;
	return 0;
}

int e_things(uint16_t type, int16_t x0, int16_t y0, int16_t x1, int16_t y1, struct EThing *out,
	int most)
{
	return things_in(type, x0, y0, x1, y1, out, most, 0);
}

int e_things_far(uint16_t type, int16_t x0, int16_t y0, int16_t x1, int16_t y1, struct EThing *out,
	int most)
{
	return things_in(type, x0, y0, x1, y1, out, most, 1);
}

int e_thing_ahead(int16_t x, int16_t y, uint8_t z, int dx, int dy, int (*wanted)(uint16_t tf),
	struct EThing *out)
{
	/* the cells about the shape (its two by two, from its hot spot west and north, and those
	 * touching them), those it faces first: ahead, then aside, its own, behind (as near the middle
	 * of its feet as can be, each); then those two ahead. In the first with a wanted item, the
	 * highest from the shape's feet to a little over its head. (A tap of A: the original's
	 * double click reached anything within its arm.) */
	int8_t try_x[20], try_y[20];
	int score[20], n = 0;
	int16_t wx0, wy0, wx1, wy1;

	for (int oy = -2; oy <= 1; oy++)
		for (int ox = -2; ox <= 1; ox++) {
			/* (twice the offset from the middle of its two by two, x - 0.5, y - 0.5) */
			int mx = 2 * ox + 1, my = 2 * oy + 1;
			int k = n++;
			score[k] = -(mx * dx + my * dy) * 16 + (mx < 0 ? -mx : mx) + (my < 0 ? -my : my);
			try_x[k] = (int8_t) ox;
			try_y[k] = (int8_t) oy;
			while (k > 0 && score[k - 1] > score[k]) {
				int t = score[k]; score[k] = score[k - 1]; score[k - 1] = t;
				int8_t a = try_x[k]; try_x[k] = try_x[k - 1]; try_x[k - 1] = a;
				a = try_y[k]; try_y[k] = try_y[k - 1]; try_y[k - 1] = a;
				k--;
			}
		}
	/* then two ahead of its front (its far side's own: 2 cells out) */
	for (int side = 0; side < 2; side++) {
		try_x[n] = (int8_t) (dx > 0 ? 2 : dx < 0 ? -3 : -side);
		try_y[n] = (int8_t) (dy > 0 ? 2 : dy < 0 ? -3 : -side);
		if (dx != 0)
			try_y[n] = (int8_t) -side;
		if (dy != 0)
			try_x[n] = (int8_t) -side;
		n++;
	}
	e_near_window(&wx0, &wy0, &wx1, &wy1);
	for (int i = 0; i < n; i++) {
		int tx = x + try_x[i], ty = y + try_y[i], found = 0;
		if (tx < wx0 || ty < wy0 || tx > wx1 || ty > wy1)
			continue;
		for (int cy = ty >> 4; cy <= (ty + 7) >> 4 && cy < 192; cy++)
			for (int cx = tx >> 4; cx <= (tx + 7) >> 4 && cx < 192; cx++) {
				const struct Chunk *k = chunk_statics(cx, cy);
				for (uint16_t j = 0; j < k->nstatic; j++) {
					const struct Static *st = &k->statics[j];
					if (tx > st->x || tx < st->x - st->fx || ty > st->y || ty < st->y - st->fy
						|| st->z > z + 6 || st->z + st->height < z || !wanted(st->tf))
						continue;
					if (found && st->z + st->height <= out->z)
						continue;
					out->tf = st->tf;
					out->x = st->x;
					out->y = st->y;
					out->z = st->z;
					found = 1;
				}
			}
		if (found)
			return 1;
	}
	return 0;
}

/* The kept handle of thing t, a movable item (as e_things gave it) still there; or -1. */
static int thing_handle(const struct EThing *t)
{
	if (t->x < 0 || t->y < 0 || t->x >= E_WORLD_CELLS || t->y >= E_WORLD_CELLS)
		return -1;
	/* one kept already (its region read in as need be, its chunk not) */
	for (int d = 0; d < ndoors; d++)
		if (doors[d].x == t->x && doors[d].y == t->y && same_tf(doors[d].tf, t->tf)
			&& doors[d].z == t->z && !doors[d].gone)
			return d;
	int cx = t->x >> 4, cy = t->y >> 4;
	const struct Chunk *k = chunk_statics(cx, cy);
	for (uint16_t j = 0; j < k->nstatic; j++) {
		const struct Static *s = &k->statics[j];
		if (same_tf(s->tf, t->tf) && s->x == t->x && s->y == t->y && s->z == t->z)
			return door_of(s, cx, cy);
	}
	return -1;
}

int e_thing_set(struct EThing *t, uint16_t tf)
{
	int d = thing_handle(t);

	if (d < 0 || !keep_set(d, tf, t->x, t->y, 0))
		return 0;
	t->tf = tf;
	return 1;
}

int e_thing_lift(struct EThing *t, uint8_t z)
{
	int d = thing_handle(t);

	if (d < 0 || !keep_move(d, t->tf, t->x, t->y, z, 0))
		return 0;
	t->z = z;
	return 1;
}

static int put_kept(uint16_t tf, int16_t x, int16_t y, uint8_t z, uint8_t quality, struct EThing *out);

int e_thing_add(uint16_t tf, int16_t x, int16_t y, uint8_t z, struct EThing *out)
{
	return e_thing_put(tf, x, y, z, 0, out);
}

int e_thing_add_temporary(uint16_t tf, int16_t x, int16_t y, uint8_t z, struct EThing *out)
{
	int d = put_kept(tf, x, y, z, 0, out);

	if (d < 0)
		return 0;
	doors[d].filled |= 8;
	return 1;
}

void e_temporaries_sweep(int16_t x0, int16_t y0, int16_t x1, int16_t y1)
{
	for (int d = 0; d < ndoors; d++) {
		struct Door *o = &doors[d];
		if (!o->added || !(o->filled & 8) || o->gone || (o->x >= x0 && o->x <= x1 && o->y >= y0 && o->y <= y1))
			continue;
		int id = region_of(o->x, o->y), in = 0;
		for (int k = 0; k < REGION_SLOTS && !in; k++)
			in = regions[k].id == id;
		if (!in || !keep_set(d, o->tf, o->x, o->y, 1)) {
			/* (its region not read in: in no list; its entry free) */
			o->x = o->x0;
			o->y = o->y0;
			o->tf = o->tf0 = 0;
			o->added = o->filled = o->z1 = 0;
		}
	}
}

int e_thing_put(uint16_t tf, int16_t x, int16_t y, uint8_t z, uint8_t quality, struct EThing *out)
{
	return put_kept(tf, x, y, z, quality, out) >= 0;
}

/* (e_thing_put: its entry, or -1) */
static int put_kept(uint16_t tf, int16_t x, int16_t y, uint8_t z, uint8_t quality, struct EThing *out)
{
	if (x < 0 || y < 0 || x >= E_WORLD_CELLS || y >= E_WORLD_CELLS || (tf & 0x3ff) < TILE_TYPES)
		return -1;
	struct Region *r = region(region_of(x, y));
	struct Item it = { tf, (uint8_t) x, (uint8_t) y, z, quality };
	int d = new_kept();
	if (d < 0 || !insert_item(r, list_of(x, y), &it)) {
		if (d == ndoors - 1)
			ndoors--;
		return -1;
	}
	struct Door *o = &doors[d];
	o->x0 = o->x = x;
	o->y0 = o->y = y;
	o->tf0 = o->tf = tf;
	o->z = z;
	o->z1 = (uint8_t) (z + 1);
	o->gone = 0;
	o->added = 1;
	o->quality = quality;
	o->filled = 1;              /* (none in its region's file: empty) */
	o->lcx = (int16_t) (x >> 4);
	o->lcy = (int16_t) (y >> 4);
	static_changed(tf, x, y, z, o->lcx, o->lcy);
	if (out != NULL) {
		out->tf = tf;
		out->x = x;
		out->y = y;
		out->z = z;
	}
	return d;
}


/* ---- barges (the original's barge.c): a ship, cart or carpet. Its marker (961) is the south-east
 * corner of its deck, its record its width, height and facing (0, 2, 4, 6); what stands on the
 * deck at or over its level (of a class, and solid or a barge part, NPCs too: world.c's) moves
 * and turns with it. Kept here from their regions as read (where they began, where they are
 * now), saved (BARG). ---- */

#define BARGES 16
static struct BargeRec {
	int16_t x0, y0;             /* where it began (its region's file) */
	int16_t x, y;               /* its marker now */
	uint8_t z, w, h, dir;
} barges[BARGES], barges_kept[BARGES];
static int nbarges;

static void barge_found(int16_t x, int16_t y, const uint8_t *d)
{
	for (int b = 0; b < nbarges; b++)
		if (barges[b].x0 == x && barges[b].y0 == y)
			return;             /* (known: as it is now) */
	if (nbarges == BARGES)
		return;
	struct BargeRec *g = &barges[nbarges++];
	g->x0 = g->x = x;
	g->y0 = g->y = y;
	g->z = d[9] >> 4;
	g->w = d[4];
	g->h = d[5];
	g->dir = d[7] & 7;
}

int e_barge_under(int16_t x, int16_t y)
{
	for (int b = 0; b < nbarges; b++) {
		const struct BargeRec *g = &barges[b];
		if (x <= g->x && y <= g->y && x > g->x - g->w && y > g->y - g->h)
			return b;
	}
	return -1;
}

int e_barge_box(int b, int16_t box[4], uint8_t *z)
{
	if (b < 0 || b >= nbarges)
		return 0;
	const struct BargeRec *g = &barges[b];
	box[0] = (int16_t) (g->x - g->w + 1);
	box[1] = (int16_t) (g->y - g->h + 1);
	box[2] = g->x;
	box[3] = g->y;
	*z = g->z;
	return 1;
}

int e_barge_dir(int b)
{
	return b >= 0 && b < nbarges ? barges[b].dir : 0;
}

int e_barge_ref(int b)
{
	struct EThing t;

	if (b < 0 || b >= nbarges)
		return 0;
	t.tf = 961;
	t.x = barges[b].x;
	t.y = barges[b].y;
	t.z = barges[b].z;
	return e_thing_ref(&t);
}

int e_barge_of_ref(int ref)
{
	struct EThing t;

	if (!e_ref_thing(ref, &t) || (t.tf & 0x3ff) != 961)
		return -1;
	for (int b = 0; b < nbarges; b++)
		if (barges[b].x == t.x && barges[b].y == t.y)
			return b;
	return -1;
}

/* The ground's shape at cell x, y (its chunk read in as need be). */
static int flat_at(int x, int y)
{
	if (x < 0 || y < 0 || x >= E_WORLD_CELLS || y >= E_WORLD_CELLS)
		return 0;
	const struct Chunk *k = chunk_statics(x >> 4, y >> 4);
	return rd16(k->cells + ((y & 15) * 16 + (x & 15)) * 2) & 0x3ff;
}

int e_is_water(int x, int y)
{
	return x >= 0 && y >= 0 && x < 3072 && y < 3072 && (info[flat_at(x, y)].flags & INFO_WATER) != 0;
}

/* The ground under x1..x2, y1..y2 (Barge_checkTerrain): mode 0 none of it solid, 1 all water. */
static int terrain_ok(int x1, int y1, int x2, int y2, int mode)
{
	for (int y = y1; y <= y2; y++)
		for (int x = x1; x <= x2; x++) {
			int t = flat_at(x, y);
			if (x < 0 || y < 0 || (mode == 0 && (info[t].flags & INFO_SOLID))
				|| (mode == 1 && !(info[t].flags & INFO_WATER)))
				return 0;
		}
	return 1;
}

/* Whether the strip is free for barge g (Barge_isStripFree): nothing solid there from its level
 * up, and, at level 0, the ground right (water under one on water, else none solid). */
static int strip_free(const struct BargeRec *g, int x1, int y1, int x2, int y2)
{
	uint16_t doors;

	if (x2 < x1 || y2 < y1)
		return 1;
	if (cells_taken(x1, y1, x2, y2, &doors, NULL, 1) & (uint16_t) (0xffffu << g->z))
		return 0;
	if (g->z != 0)
		return 1;
	return terrain_ok(x1, y1, x2, y2, (info[flat_at(g->x, g->y)].flags & INFO_WATER) != 0);
}

static const int8_t barge_dx[8] = { 0, 1, 1, 1, 0, -1, -1, -1 }, barge_dy[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };

int e_barge_can_move(int b, int dir, int dist)
{
	if (b < 0 || b >= nbarges)
		return 0;
	const struct BargeRec *g = &barges[b];
	int x1 = g->x, y1 = g->y, x0 = x1 - g->w + 1, y0 = y1 - g->h + 1;

	switch (dir & 7) {
	case 0: y1 = y0 - 1; y0 -= dist; break;
	case 2: x0 = x1 + 1; x1 += dist; break;
	case 4: y0 = y1 + 1; y1 += dist; break;
	case 6: x1 = x0 - 1; x0 -= dist; break;
	case 1:
		if (!strip_free(g, x0 + dist, y0 - dist, x1 + dist, y0 - 1))
			return 0;
		x0 = x1 + 1; x1 += dist; y1 -= dist;
		break;
	case 3:
		if (!strip_free(g, x0 + dist, y1 + 1, x1 + dist, y1 + dist))
			return 0;
		x0 = x1 + 1; y0 += dist; x1 += dist;
		break;
	case 7:
		if (!strip_free(g, x0 - dist, y0 - dist, x1 - dist, y0 - 1))
			return 0;
		x1 = x0 - 1; x0 -= dist; y1 -= dist;
		break;
	case 5:
		if (!strip_free(g, x0 - dist, y1 + 1, x1 - dist, y1 + dist))
			return 0;
		x1 = x0 - 1; x0 -= dist; y0 += dist;
		break;
	}
	return strip_free(g, x0, y0, x1, y1);
}

/* What stands on barge g's deck to move with it: their kept handles (taken before any moves,
 * so one moved onto another's place is not taken for it); how many. */
#define DECK_MOST 96
static int deck_handles(const struct BargeRec *g, int16_t *out, struct EThing *things)
{
	int n = 0, x0 = g->x - g->w + 1, y0 = g->y - g->h + 1;

	for (int cy = y0 >> 4; cy <= g->y >> 4; cy++)
		for (int cx = x0 >> 4; cx <= g->x >> 4; cx++) {
			if (cx < 0 || cy < 0 || cx >= 192 || cy >= 192)
				continue;
			struct Region *r = region(region_of(cx * 16, cy * 16));
			int c = list_of(cx * 16, cy * 16);
			for (int i = r->start[c]; i < r->start[c + 1] && n < DECK_MOST; i++) {
				const struct Item *it = &r->items[i];
				int x = (r->id % 12) * 256 + it->x, y = (r->id / 12) * 256 + it->y;
				const struct Info *in = &info[it->tf & 0x3ff];
				if (x < x0 || x > g->x || y < y0 || y > g->y || it->z < g->z || in->cls == 0
					|| !(in->flags & (INFO_SOLID | INFO_BARGE)) || (it->tf & 0x3ff) == 961)
					continue;
				things[n].tf = it->tf;
				things[n].x = (int16_t) x;
				things[n].y = (int16_t) y;
				things[n].z = it->z;
				n++;
			}
		}
	for (int k = 0; k < n; k++) {
		out[k] = (int16_t) thing_handle(&things[k]);
	}
	return n;
}

/* The marker moved (its kept handle), to x, y. */
static void barge_marker_to(struct BargeRec *g, int x, int y)
{
	struct EThing t = { 961, g->x, g->y, g->z };
	int d = thing_handle(&t);

	dirty_collect = 1;
	if (d >= 0)
		keep_set(d, doors[d].tf, x, y, 0);
	dirty_collect = 0;
	g->x = (int16_t) x;
	g->y = (int16_t) y;
}

static int16_t handles[DECK_MOST];      /* (the deck's, for a move or a turn) */
static uint8_t barge_anim;      /* (the original's BargeAnimationDue: a frame drawn since the last move) */
static struct EThing things[DECK_MOST];

int e_barge_move(int b, int dir, int dist)
{

	if (b < 0 || b >= nbarges)
		return 0;
	struct BargeRec *g = &barges[b];
	int dx = barge_dx[dir & 7] * dist, dy = barge_dy[dir & 7] * dist;
	int n = deck_handles(g, handles, things);
	dirty_collect = 1;
	for (int k = 0; k < n; k++) {
		if (handles[k] < 0)
			continue;
		uint16_t tf = doors[handles[k]].tf;
		int type = tf & 0x3ff, frame = tf >> 10 & 31;
		if (barge_anim && type == 774)          /* (a cart's wheels, the horses' legs: as it goes) */
			frame = (frame + ((dir & 7) == 4 || (dir & 7) == 2 ? 1 : -1)) & 3;
		else if (barge_anim && (type == 796 || type == 757))
			frame = (frame + 4) & 15;
		tf = (uint16_t) ((tf & 0x83ff) | frame << 10);
		keep_set(handles[k], tf, doors[handles[k]].x + dx, doors[handles[k]].y + dy, 0);
	}
	barge_anim = 0;
	dirty_collect = 0;
	barge_marker_to(g, g->x + dx, g->y + dy);
	return 1;
}

/* The turn's centre and the even-sided offset (Barge_canTurn, Barge_turn): 0 when it cannot. */
static int barge_centre(const struct BargeRec *g, int *cx, int *cy, int *odd)
{
	if ((g->w & 1) && (g->h & 1))
		*odd = 0;
	else if (!(g->w & 1) && !(g->h & 1))
		*odd = 1;
	else
		return 0;
	int x1 = g->x - g->w + 1, y1 = g->y - g->h + 1;
	*cx = x1 + (g->x - x1) / 2;
	*cy = y1 + (g->y - y1) / 2;
	return 1;
}

int e_barge_can_turn(int b, int dir)
{
	int cx, cy, odd;

	if (b < 0 || b >= nbarges)
		return 0;
	const struct BargeRec *g = &barges[b];
	int turn = (dir - g->dir) & 7;
	if (turn == 0 || turn == 4)
		return 1;
	if ((turn & 1) || !barge_centre(g, &cx, &cy, &odd))
		return 0;
	int x2 = g->x, y2 = g->y, x1 = x2 - g->w + 1, y1 = y2 - g->h + 1;
	int nx1 = cx + (cy - y2) + odd, ny1 = cy + (x1 - cx), nx2 = cx + (cy - y1) + odd, ny2 = cy + (x2 - cx);
	if (nx2 > x2)
		return strip_free(g, x2 + 1, ny1, nx2, ny2) && strip_free(g, nx1, ny1, x1 - 1, ny2);
	if (nx2 < x2)
		return strip_free(g, nx1, ny1, nx2, y1 - 1) && strip_free(g, nx1, y2 + 1, nx2, ny2);
	return 1;
}

uint16_t e_barge_rotate(int turn, uint16_t tf)
{
	int type = tf & 0x3ff, frame = tf >> 10 & 31, npc = (info[type].cls == 12 || info[type].cls == 13)
		&& !(info[type].flags & INFO_STRANGE), part = (info[type].flags & INFO_BARGE) != 0;

	switch (turn & 7) {
	case 2:                     /* (RotateShapeQuarter) */
		if (npc) {
			if (tf & 0x8000)
				return (uint16_t) (tf & 0x7fff);
			return (uint16_t) ((type | (frame ^ 16) << 10) | 0x8000);
		}
		if (type == 292)
			return (uint16_t) ((tf & 0x8000) | type | ((frame & ~3) + ((frame + 1) & 3)) << 10);
		if (tf & 0x8000)
			return (uint16_t) (type | (part ? frame ^ 3 : frame) << 10);
		return (uint16_t) (type | (part ? frame ^ 1 : frame) << 10 | 0x8000);
	case 4:                     /* (RotateShapeHalf) */
		if (npc)
			return (uint16_t) ((tf & 0x8000) | type | (frame ^ 16) << 10);
		if (part || type == 292)
			return (uint16_t) ((tf & 0x8000) | type | (frame ^ 2) << 10);
		return tf;
	case 6:                     /* (RotateShapeBack) */
		if (npc) {
			if (tf & 0x8000)
				return (uint16_t) (type | (frame ^ 16) << 10);
			return (uint16_t) (tf | 0x8000);
		}
		if (type == 292)
			return (uint16_t) ((tf & 0x8000) | type | ((frame & ~3) + ((frame - 1) & 3)) << 10);
		if (tf & 0x8000)
			return (uint16_t) (type | (part ? frame ^ 1 : frame) << 10);
		return (uint16_t) (type | (part ? frame ^ 3 : frame) << 10 | 0x8000);
	}
	return tf;
}

void e_barge_turned(int b, int turn, uint16_t *tf, int16_t *x, int16_t *y)
{
	int cx, cy, odd, fx = 0, fy = 0;

	if (b < 0 || b >= nbarges || !barge_centre(&barges[b], &cx, &cy, &odd))
		return;
	body_of(*tf, 0, &fx, &fy);
	int nx = *x, ny = *y;
	switch (turn & 7) {
	case 2: nx = cx + (cy - *y + fy) + odd; ny = cy + (*x - cx); break;
	case 4: nx = cx + (cx - *x + fx) + odd; ny = cy + (cy - *y + fy) + odd; break;
	case 6: nx = cx + (*y - cy); ny = cy + (cx - *x + fx) + odd; break;
	}
	*tf = e_barge_rotate(turn, *tf);
	*x = (int16_t) nx;
	*y = (int16_t) ny;
}

int e_barge_turn(int b, int dir)
{
	int cx, cy, odd;

	if (b < 0 || b >= nbarges)
		return 0;
	struct BargeRec *g = &barges[b];
	int turn = (dir - g->dir) & 7;
	if (turn == 0)
		return 1;
	if (!barge_centre(g, &cx, &cy, &odd))
		return 0;
	int x2 = g->x, y2 = g->y, x1 = x2 - g->w + 1, y1 = y2 - g->h + 1, nx2 = x2, ny2 = y2;
	if (turn == 2 || turn == 6) {
		nx2 = cx + (cy - y1) + odd;
		ny2 = cy + (x2 - cx);
	} else if (turn == 4) {
		nx2 = cx + (cx - x1) + odd;
		ny2 = cy + (cy - y1) + odd;
	} else
		return 0;
	int n = deck_handles(g, handles, things);
	dirty_collect = 1;
	for (int k = 0; k < n; k++) {
		if (handles[k] < 0)
			continue;
		struct Door *o = &doors[handles[k]];
		uint16_t tf = o->tf;
		int16_t x = o->x, y = o->y;
		e_barge_turned(b, turn, &tf, &x, &y);
		keep_set(handles[k], tf, x, y, 0);
	}
	dirty_collect = 0;
	if (turn == 2 || turn == 6) {
		uint8_t w = g->w;
		g->w = g->h;
		g->h = w;
	}
	g->dir = (uint8_t) (dir & 7);
	barge_marker_to(g, nx2, ny2);
	return 1;
}

/* Barge g a level up or down with what is on its deck (Barge_rise, Barge_descend): 1 when it
 * went; down not into what is there, nor onto solid ground at level 0. */
static int barge_level(int b, int up)
{
	struct BargeRec *g = &barges[b];
	int x0 = g->x - g->w + 1, y0 = g->y - g->h + 1;
	uint16_t doors_at;

	if (!up) {
		if (g->z == 0 || (cells_taken(x0, y0, g->x, g->y, &doors_at, NULL, 1) >> (g->z - 1) & 1)
			|| (g->z == 1 && !terrain_ok(x0, y0, g->x, g->y, 0)))
			return 0;
	}
	if (up && g->z >= 10)
		return 0;               /* (no higher: Exult's ceiling for one, where the carpet flies) */
	int n = deck_handles(g, handles, things);
	if (up)
		for (int k = 0; k < n; k++)
			if (handles[k] >= 0 && doors[handles[k]].z + info[doors[handles[k]].tf & 0x3ff].height > 15)
				return 0;
	dirty_collect = 1;
	for (int k = 0; k < n; k++)
		if (handles[k] >= 0)
			keep_move(handles[k], doors[handles[k]].tf, doors[handles[k]].x, doors[handles[k]].y,
				doors[handles[k]].z + (up ? 1 : -1), 0);
	struct EThing t = { 961, g->x, g->y, g->z };
	int d = thing_handle(&t);
	if (d >= 0)
		keep_move(d, doors[d].tf, g->x, g->y, g->z + (up ? 1 : -1), 0);
	dirty_collect = 0;
	g->z = (uint8_t) (g->z + (up ? 1 : -1));
	return 1;
}

int e_barge_rise(int b)
{
	return b >= 0 && b < nbarges && barge_level(b, 1);
}

int e_barge_descend(int b)
{
	return b >= 0 && b < nbarges && barge_level(b, 0);
}

int e_barge_okay_to_land(int b)
{
	uint16_t doors_at;

	if (b < 0 || b >= nbarges)
		return 0;
	const struct BargeRec *g = &barges[b];
	int x0 = g->x - g->w + 1, y0 = g->y - g->h + 1;
	/* (IsBoxBlockedAt from 0, its level's height; then the ground none solid) */
	uint16_t below = (uint16_t) ((1u << g->z) - 1);
	if (g->z && (cells_taken(x0, y0, g->x, g->y, &doors_at, NULL, 1) & below))
		return 0;
	return terrain_ok(x0, y0, g->x, g->y, 0);
}

int e_barge_section(int k, struct ESection *s)
{
	if (k != 0)
		return 0;
	memcpy(s->tag, "BARG", 4);
	s->size = sizeof barges[0];
	s->count = (uint32_t) nbarges;
	s->most = BARGES;
	memcpy(barges_kept, barges, sizeof barges);
	s->data = barges_kept;
	return 1;
}

void e_barges_loaded(void)
{
	nbarges = (int) e_save_count("BARG");
	memcpy(barges, barges_kept, sizeof barges);     /* (none: found again as their regions are read) */
}

static int keeps_flags(uint16_t tf);

int e_container_fill(const struct EThing *t)
{
	int d = thing_handle(t);

	if (d < 0 || (doors[d].filled & 1))
		return d;
	doors[d].filled |= 1;
	/* its record in its region's movable items (where it began), then its contents a level down
	 * (and theirs further), each kept as held items, in it or the one they are in */
	struct Door *o = &doors[d];
	char name[16];
	int16_t f;
	snprintf(name, sizeof name, "U7IREG%02X", region_of(o->x0, o->y0));
	if ((f = open_game_file(name)) < 0)
		return d;
	int32_t len = plat_file_length(f);
	int ok = len > 0 && len <= SCRATCH && read_at(f, 0, scratch, (uint32_t) len);
	plat_file_close(f);
	if (!ok)
		return d;
	int depth = 0, found = 0, in[8];
	for (int32_t i = 0; i < len;) {
		uint8_t l = scratch[i++];
		if (l == 0 || l == 1) {
			if (depth > 0 && --depth == 0 && found)
				break;
			continue;
		}
		const uint8_t *r = scratch + i;
		i += l;
		if (i > len)
			break;
		uint16_t tf = rd16(r + 2);
		uint8_t cls = info[tf & 0x3ff].cls;
		int opens = l >= 12 && rd16(r + 4) != 0 && (cls == 6 || cls == 12 || cls == 13);
		if (depth == 0) {
			if (!found && opens && r[0] == (uint8_t) o->x0 && r[1] == (uint8_t) o->y0 && tf == o->tf0
				&& (r[9] >> 4) == o->z) {
				found = 1;
				in[1] = E_HELD_WORLD(d);
			}
		} else if (found) {
			/* its quality: a plain one's sixth byte, a container's eighth */
			int k = e_held_add(tf, l == 6 ? r[5] : l == 12 ? r[7] : l == 18 && (tf & 0x3ff) == 761
				? (uint8_t) e_book_read(r, (uint32_t) (region_of(o->x0, o->y0) + 1) << 20 | (uint32_t) i) : 0,
				in[depth < 8 ? depth : 7]);
			if (k >= 0 && l == 12 && keeps_flags(tf) && !(r[11] & 8))
				e_held_set_okay(k, 0);
			if (opens && depth + 1 < 8)
				in[depth + 1] = k >= 0 ? k : in[depth];
		}
		if (opens)
			depth++;
	}
	return d;
}

static int keeps_flags(uint16_t tf)
{
	int c = info[tf & 0x3ff].cls;
	return c == 6 || c == 12 || c == 13;
}

int e_thing_okay(const struct EThing *t)
{
	if (!keeps_flags(t->tf))
		return e_okay_to_take(t->tf, e_thing_quality(t));
	int d = thing_handle(t);
	if (d < 0)
		return 1;
	const struct Door *o = &doors[d];
	if (o->filled & 2)
		return (o->filled & 4) != 0;
	if (o->added)
		return 1;
	/* its record in its region's file (where it began): its quality flags' bit 3 */
	char name[16];
	int16_t f;
	snprintf(name, sizeof name, "U7IREG%02X", region_of(o->x0, o->y0));
	if ((f = open_game_file(name)) < 0)
		return 1;
	int32_t len = plat_file_length(f);
	int ok = len > 0 && len <= SCRATCH && read_at(f, 0, scratch, (uint32_t) len), free = 1;
	plat_file_close(f);
	int z0 = o->z1 ? o->z1 - 1 : o->z;
	for (int32_t i = 0, depth = 0; ok && i < len;) {
		uint8_t l = scratch[i++];
		if (l == 0 || l == 1) {
			if (depth > 0)
				depth--;
			continue;
		}
		const uint8_t *r = scratch + i;
		i += l;
		if (i > len)
			break;
		uint16_t tf = rd16(r + 2);
		if (depth == 0 && l == 12 && r[0] == (uint8_t) o->x0 && r[1] == (uint8_t) o->y0 && tf == o->tf0
			&& (r[9] >> 4) == z0) {
			free = (r[11] & 8) != 0;
			break;
		}
		if (l >= 12 && rd16(r + 4) != 0 && keeps_flags(tf))
			depth++;
	}
	return free;
}

void e_thing_set_okay(const struct EThing *t, int on)
{
	int d = keeps_flags(t->tf) ? thing_handle(t) : -1;
	if (d >= 0)
		doors[d].filled = (uint8_t) ((doors[d].filled & 1) | 2 | (on ? 4 : 0));
}

int e_shape_frames(uint16_t type)
{
	const uint32_t *s = (const uint32_t *) shape(type);

	return s == NULL || type < TILE_TYPES ? 0 : (int) (s[1] / 4 - 1);
}

int e_inside(void)
{
	return ceiling != 15;
}

int e_shape_class(int type)
{
	return type >= 0 && type < 1024 ? info[type].cls : 0;
}

int e_thing_ref(const struct EThing *t)
{
	int d = thing_handle(t);

	return d < 0 ? 0 : d + 1;
}

int e_ref_thing(int ref, struct EThing *t)
{
	if (ref < 1 || ref > ndoors || doors[ref - 1].gone)
		return 0;
	const struct Door *o = &doors[ref - 1];
	t->tf = o->tf;
	t->x = o->x;
	t->y = o->y;
	t->z = o->z;
	return 1;
}

int e_thing_quality(const struct EThing *t)
{
	if (t->x < 0 || t->y < 0 || t->x >= E_WORLD_CELLS || t->y >= E_WORLD_CELLS)
		return -1;
	struct Region *r = region(region_of(t->x, t->y));
	int i = find_item(r, list_of(t->x, t->y), t->tf, t->x & 255, t->y & 255, t->z);
	return i < 0 ? -1 : r->items[i].quality;
}

int e_thing_set_quality(const struct EThing *t, uint8_t quality)
{
	int d = thing_handle(t);

	if (d < 0 || doors[d].gone)
		return 0;
	struct Region *r = region(region_of(t->x, t->y));
	int i = find_item(r, list_of(t->x, t->y), t->tf, t->x & 255, t->y & 255, t->z);
	if (i < 0)
		return 0;
	r->items[i].quality = quality;
	doors[d].quality = quality;     /* (one put in the world, or moved, is put back with it; one
	                                 * of the map's own where it was has it only till its region
	                                 * is read again) */
	return 1;
}

int e_thing_remove(const struct EThing *t)
{
	int d = thing_handle(t);

	return d >= 0 && keep_set(d, t->tf, t->x, t->y, 1);
}

/* ---- sounds: the original's AdLib effects as the dataset has them rendered (ENGINE/SFX.FLX),
 * each read into a cache the first time it is played, the oldest giving way ---- */

#define SOUND_CACHE (64 * 1024)
static struct Flex sounds;
static uint8_t sounds_ok;
static uint8_t *sound_cache;
static uint32_t sound_next;
static uint16_t sound_at[256];  /* each sound's place in the cache in 8 bytes + 1, or 0 */

/* the continuous ones (e_ambient_tick's), and the channel each plays in; -1: not started;
 * CONT_CUT: started and cut off since (sound_data), so with no channel to be stopped */
#define CONT_CUT (-2)
#define CONTINUOUS 12
static const uint8_t cont_sfx[CONTINUOUS] = { 48, 50, 77, 78, 82, 80, 81, 114, 25, 52, 79, 113 };
static int8_t cont_chan[CONTINUOUS] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
/* where each goes on from at its end (the file's table: E_SOUNDS_LOOPS), in samples; 0: it does
 * not go round (a file from before the table; the two that end of themselves), and is started
 * again when it is over */
static uint16_t cont_from[CONTINUOUS];

static void open_sounds(void)
{
	uint8_t head[E_SOUNDS_LOOPS + 4];

	if (flex_open(&sounds, "ENGINE", "SFX.FLX") < 0)
		return;
	if (!read_at(sounds.f, 0, head, sizeof head)
		|| memcmp(head, E_SOUNDS_TITLE, sizeof E_SOUNDS_TITLE - 1) != 0
		|| (sound_cache = take(SOUND_CACHE)) == NULL) {
		plat_file_close(sounds.f);
		return;
	}
	sounds_ok = 1;
	uint32_t loops = rd32(head + E_SOUNDS_LOOPS);
	uint8_t at[2];
	for (int c = 0; loops != 0 && c < CONTINUOUS; c++)
		if (cont_sfx[c] < sounds.count && read_at(sounds.f, loops + 2u * cont_sfx[c], at, 2))
			cont_from[c] = (uint16_t) (at[0] | at[1] << 8);
}

/* Sound number where the backend has it to be read as it is (no cache, no reading), or NULL. */
static const uint8_t *sound_direct(int number)
{
	if (plat_file_direct == NULL)
		return NULL;
	return (const uint8_t *) plat_file_direct(sounds.f, sounds.table[number * 2],
		sounds.table[number * 2 + 1] & ~1u);
}

/* Whether sound number can be played without the card being read. */
static int sound_ready(int number)
{
	return sounds_ok && number >= 0 && number < sounds.count && number < 256
		&& (sound_at[number] != 0 || sound_direct(number) != NULL);
}

/* The bytes of the cache sound number takes while it plays (0: none, the backend has it itself;
 * or it is not to be had at all). */
static uint32_t sound_room(int number)
{
	if (!sounds_ok || number < 0 || number >= sounds.count || number >= 256)
		return 0;
	uint32_t n = sounds.table[number * 2 + 1] & ~1u;
	return n <= SOUND_CACHE && sound_direct(number) == NULL ? n : 0;
}

/* Sound number's samples (*size bytes) for the backend to play: where it has them itself, else
 * in the cache, read into it the first time. A sound still playing is not written over (it
 * played on as the one read in over it, from its middle, with a click: the fire's three, 36 to
 * 44 KB each, are no two of them in the cache at once): the new one is put past it. With no
 * such place, one of the world's own (must) cuts off those in its way and is played; one of
 * the surroundings is left out this time. NULL: no such sound, or none to be had. */
static const uint8_t *sound_data(int number, uint32_t *size, int must)
{
	if (!sounds_ok || number < 0 || number >= sounds.count || number >= 256)
		return NULL;
	uint32_t at = sounds.table[number * 2], n = sounds.table[number * 2 + 1] & ~1u;
	*size = n;
	if (n == 0)
		return NULL;
	const uint8_t *direct = sound_direct(number);
	if (direct != NULL)
		return direct;
	if (n > SOUND_CACHE)
		return NULL;
	if (sound_at[number] != 0)
		return sound_cache + (uint32_t) (sound_at[number] - 1) * 8;
	/* a place: from where the last ended, past each sound still playing, once round */
	uint32_t place = sound_next, tried = 0;
	int found = 0;
	while (!found && tried < 2 * SOUND_CACHE) {
		if (place + n > SOUND_CACHE) {
			tried += SOUND_CACHE - place;
			place = 0;
		}
		found = 1;
		for (int k = 0; k < sounds.count && k < 256; k++) {
			if (sound_at[k] == 0)
				continue;
			uint32_t from = (uint32_t) (sound_at[k] - 1) * 8, len = sounds.table[k * 2 + 1] & ~1u;
			if (from < place + n && from + len > place
				&& eb_sound_using(sound_cache + from, len, 0)) {
				uint32_t past = (from + len + 7) & ~7u;
				tried += past - place;
				place = past;
				found = 0;
				break;
			}
		}
	}
	if (!found) {
		if (!must) {
			e_stats.sound_left_out++;
			return NULL;
		}
		place = sound_next + n > SOUND_CACHE ? 0 : sound_next;
	}
	for (int k = 0; k < sounds.count && k < 256; k++) {
		if (sound_at[k] == 0)
			continue;
		uint32_t from = (uint32_t) (sound_at[k] - 1) * 8, len = sounds.table[k * 2 + 1] & ~1u;
		if (from < place + n && from + len > place) {
			if (eb_sound_using(sound_cache + from, len, 1)) {
				e_stats.sound_cut++;
				/* (a continuous one cut off has its channel no more: the next sound is given
				 * it, and the stop when its source went out of view stopped that one) */
				for (int c = 0; c < CONTINUOUS; c++)
					if (cont_sfx[c] == k && cont_chan[c] >= 0)
						cont_chan[c] = CONT_CUT;
			}
			sound_at[k] = 0;
		}
	}
	if (!read_at(sounds.f, at, sound_cache + place, n))
		return NULL;
	e_stats.sound_reads++;
	e_stats.sound_read += n;
#ifdef E_SOUND_LOG              /* (a test: each sound read from the card) */
	{
		char t[48];
		snprintf(t, sizeof t, "sfx read %d: %lu bytes\n", number, (unsigned long) n);
		eb_log(t);
	}
#endif
	sound_at[number] = (uint16_t) (place / 8 + 1);
	sound_next = (place + n + 7) & ~7u;
	return sound_cache + place;
}

void e_sound(int number, int16_t x, int16_t y)
{
	/* as the original's PlaySoundAtItem with the AdLib: fainter by 2 a cell across and down
	 * from the avatar, panned by 2 a cell across */
	const struct Mover *v = &movers[listener];
	int dx = x - v->x, dy = y - v->y;
	int volume = 127 - 2 * ((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy));
	int pan = clampi(64 + 2 * dx, 0, 127);
	uint32_t size;
	if (volume < 0)
		return;
	const uint8_t *data = sound_data(number, &size, 1);
	if (data != NULL)
		eb_sound(data, size / 2, volume, pan);
}

/* ---- ambient sounds (engine.h: the original's PlayItemAmbientSound, for what the view shows,
 * and PlayAmbientSounds) ---- */

/* A sound at a volume and pan (0-127): its channel, or -1; *end the blanks it ends at. */
static int sound_play(int number, int volume, int pan, uint32_t *end)
{
	uint32_t size;
	if (volume <= 0)
		return -1;
	const uint8_t *data = sound_data(number, &size, 0);
	if (data == NULL)
		return -1;
	if (end != NULL)
		*end = eb_blanks() + (uint32_t) ((uint64_t) (size / 2) * 60 / E_SOUND_RATE);
	return eb_sound(data, size / 2, volume > 127 ? 127 : volume, pan);
}

/* One of n sounds from first, by the animation's dice: of those to be had without the card
 * being read, if any is (one of the fire's three is in the cache at a time, and reading
 * another as each started stopped the walk for a quarter of a second, every second, by any
 * fire; where the backend has them all, any of them, as the original plays them). */
static int sound_of(int first, int n)
{
	int r = anim_rnd(n);
	for (int k = 0; k < n; k++)
		if (sound_ready(first + (r + k) % n))
			return first + (r + k) % n;
	return first + r;
}

/* the continuous ones (ContinuousSoundSfx: a pool, water, moongates, the Guardian's portal, the
 * generators, an orrery, ..., fields and ghosts, beams, bees), each at the loudest asked for */
static uint8_t cont_req[CONTINUOUS], cont_vol[CONTINUOUS];
static uint32_t cont_end[CONTINUOUS];

/* Whether continuous sound c, started in a channel and gone round there, is still the one in
 * it (the channel may have been taken for another sound). */
static int cont_round(int c)
{
	int number = cont_sfx[c];
	if (cont_chan[c] < 0 || cont_from[c] == 0)
		return 0;
	const uint8_t *data = sound_at[number] != 0
		? sound_cache + (uint32_t) (sound_at[number] - 1) * 8 : sound_direct(number);
	const uint8_t *from = eb_sound_from(cont_chan[c]);
	return data != NULL && from != NULL && from >= data
		&& from < data + (sounds.table[number * 2 + 1] & ~1u);
}
/* Ten of them are 2 s, 63.9 KB: each alone in the cache. The first of two in view by the table
 * was started again the tick its time was up, before the other was asked, and asked first the
 * tick the other's was: the other was left out for as long as both were in view, however near
 * it and far the first. So of those asked for that the cache cannot hold together one has it:
 * the one in it, till another is asked louder by this (nearer by four cells: not at each step
 * between two as near). The nearer is heard, and the card is read when that changes, not every
 * 2 s. */
#define CONT_LOUDER 8
/* those not started again while they play (the original's flags), by when they end */
static struct { uint8_t n; uint32_t end; } once[6];
static uint8_t wheel_played;

static void sound_once(int number, int volume, int pan)
{
	uint32_t now = eb_blanks(), end;
	int k, oldest = 0;
	for (k = 0; k < 6; k++) {
		if (once[k].n == number && (int32_t) (once[k].end - now) > 0)
			return;             /* (still playing) */
		if (once[k].end < once[oldest].end)
			oldest = k;
	}
	if (sound_play(number, volume, pan, &end) >= 0) {
		once[oldest].n = (uint8_t) number;
		once[oldest].end = end;
	}
}

/* The continuous sound a type makes, at that frame: its place in cont_sfx, or -1. */
static int cont_of(int type, int frame)
{
	switch (type) {
	case 893: return 0;                 /* a pool */
	case 794: return 1;                 /* water */
	case 157: case 776: case 777: case 779: return 2;   /* moongates */
	case 305: return 3;                 /* the Guardian's portal */
	case 234: case 235: case 236: case 237: return frame != 7 ? 5 : -1;    /* generators */
	case 238: case 239: case 240: case 241: return frame != 7 ? 4 : -1;
	case 242: case 243: case 244: case 245: return frame != 7 ? 6 : -1;
	case 755: case 767: case 770: return 7;     /* orreries */
	case 337: case 748: case 769: case 900: case 902: return 9;    /* a ghost, the Well of Souls, smoke, fields */
	case 168: case 230: case 786: return 10;    /* a beam, an ethereal one, the vortex cube */
	case 494: return 11;                /* a bee */
	}
	return -1;
}

/* One of them asked for by an item that far from the avatar: the loudest asked is played. */
static void cont_ask(int type, int frame, int dx, int dy)
{
	int volume = 127 - 2 * ((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy)), c = cont_of(type, frame);

	if (volume >= 0 && c >= 0 && cont_req[c] < volume)
		cont_req[c] = (uint8_t) volume;
}

static void ambient_item(int type, int frame, int dx, int dy, int chime)
{
	int volume = 127 - 2 * ((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy)), pan = clampi(64 + 2 * dx, 0, 127), c = -1;
	uint32_t r = (uint32_t) anim_rnd(100);

	if (volume < 0)
		return;
	switch (type) {
	case 551: case 553: case 630: case 739: case 782: case 825: case 895:   /* fire */
		if ((type == 739 && frame == 0) || (type == 825 && frame == 8))
			break;
		if (r < 60)
			sound_once(sound_of(20, 3), volume, pan);
		break;
	case 612: case 613: case 632: case 699: case 736: case 751: case 808: case 834: case 875:
	case 907: case 911: case 918: case 1012: case 1020: case 1022:      /* surf */
		if (r < 1)
			sound_play(49, volume, pan, NULL);
		break;
	case 334: case 335:                 /* bubbles */
		if (frame == 1)
			sound_play(sound_of(54, 5), volume, pan, NULL);
		break;
	case 695: case 252:                 /* clocks: tick, tock, and the hour struck */
		if (frame == 0 && (anim_tick & 3) == 0)
			sound_play(17, volume, pan, NULL);
		else if (frame == 1 && (anim_tick & 3) == 2)
			sound_play(18, volume, pan, NULL);
		if (chime)
			sound_play(19, volume, pan, NULL);
		break;
	case 711:                           /* a mill stone */
		if (frame == 0)
			sound_once(26, volume, pan);
		break;
	case 934: case 941:                 /* water wheels */
		if (frame == 0 && !wheel_played) {
			sound_once(59, volume, pan);
			wheel_played = 1;
		}
		break;
	case 768: case 1010:                /* an energy field, a prism */
		if (r < 20)
			sound_play(11, volume, pan, NULL);
		break;
	case 547: case 548: case 559: case 562:     /* magic weapons */
		if (r < 10)
			sound_play(104, volume, pan, NULL);
		break;
	case 529:                           /* slime */
		if (r < 5)
			sound_play(sound_of(54, 5), volume, pan, NULL);
		break;
	case 389: case 391:                 /* a cavern */
		if (r < 5)
			sound_play(103, volume, pan, NULL);
		break;
	default:                            /* the continuous ones: asked for (e_ambient_tick) */
		c = cont_of(type, frame);
		break;
	}
	if (c >= 0 && cont_req[c] < volume)
		cont_req[c] = (uint8_t) volume;
}

/* What the view shows (below its ceiling) and those moving in it that have a sound, each given to
 * ambient_item; or, to settle, only the continuous ones asked for, nothing played. */
static void ambient_scan(int16_t ax, int16_t ay, int chime, int settle)
{
	int16_t x0, y0;
	e_view_corner(&x0, &y0);
	int16_t x1 = (int16_t) (x0 + E_VIEW_CELLS_X + 3), y1 = (int16_t) (y0 + E_VIEW_CELLS_Y + 3);
	for (int cy = y0 >> 4; cy <= y1 >> 4 && cy < 192; cy++)
		for (int cx = x0 >> 4; cx <= x1 >> 4 && cx < 192; cx++) {
			if (cx < 0 || cy < 0)
				continue;
			const struct Chunk *k = chunk_statics(cx, cy);
			if (!k->has_ambient)
				continue;
			for (uint16_t j = 0; j < k->nstatic; j++) {
				const struct Static *st = &k->statics[j];
				int type = st->tf & 0x3ff;
				if (!(is_ambient(type) && st->x >= x0 && st->x <= x1
					&& st->y >= y0 && st->y <= y1 && st->z < ceiling))
					continue;
				if (settle)
					cont_ask(type, shown_frame(st), st->x - ax, st->y - ay);
				else
					ambient_item(type, shown_frame(st), st->x - ax, st->y - ay, chime);
			}
		}
	for (int m = 0; m < nmovers; m++) {
		int type = movers[m].s.tf & 0x3ff;
		if (!(movers[m].ok && is_ambient(type) && movers[m].look != 2))
			continue;
		if (settle)
			cont_ask(type, movers[m].s.tf >> 10 & 31, movers[m].x - ax, movers[m].y - ay);
		else
			ambient_item(type, movers[m].s.tf >> 10 & 31, movers[m].x - ax, movers[m].y - ay, 0);
	}
}

static int16_t ambient_x, ambient_y;    /* where the avatar was at the last tick */

/* The continuous sounds that nothing in view asks for any more, stopped now and not at the next
 * slow tick: called as the world's turns stop for the player to read or answer (talk.c). One
 * that goes round would go on for as long as that takes: the opening's moongate is removed by
 * the run that then has Iolo speak, and its hum went on under all he says, 14 s on the Jaguar.
 * (Played once and started again when over, it ended by itself within 2 s.) Those still asked
 * for go on, as a fountain does beside a conversation. */
void e_ambient_settle(void)
{
	int round = 0;

	if (!sounds_ok)
		return;
	for (int c = 0; c < CONTINUOUS; c++)
		round |= cont_round(c);
	if (!round)
		return;
	memset(cont_req, 0, sizeof cont_req);
	ambient_scan(ambient_x, ambient_y, 0, 1);
	for (int c = 0; c < CONTINUOUS; c++)
		if (!cont_req[c] && cont_round(c)) {
			eb_sound_stop(cont_chan[c]);
			cont_chan[c] = -1;
		}
}

/* (the types above, a bit each) */
void e_ambient_tick(int16_t ax, int16_t ay, int night, int dungeon, int chime, int slow)
{
	if (!sounds_ok)
		return;
	wheel_played = 0;
	ambient_x = ax;
	ambient_y = ay;
	ambient_scan(ax, ay, chime, 0);
	if (!slow)
		return;
	/* crickets in the night, out of the dungeons; the continuous ones started (again when over),
	 * stopped when none asks */
	if (!dungeon && night && (uint32_t) anim_rnd(100) < 20)
		sound_play(61, 25 + (int) ((uint32_t) anim_rnd(100)), 32 + anim_rnd(64), NULL);
	uint32_t now = eb_blanks();
	/* (the one that has the cache: the loudest asked for of those that need it, one in it as if
	 * louder by just less than CONT_LOUDER; of two as loud the first) */
	int has = -1, has_key = 0;
	for (int c = 0; c < CONTINUOUS; c++) {
		int key = 2 * cont_req[c] + (sound_ready(cont_sfx[c]) ? 2 * CONT_LOUDER - 1 : 0);
		if (cont_req[c] && sound_room(cont_sfx[c]) != 0 && key > has_key) {
			has = c;
			has_key = key;
		}
	}
	uint32_t has_room = has < 0 ? 0 : sound_room(cont_sfx[has]);
	for (int c = 0; c < CONTINUOUS; c++) {
		/* One that goes round plays for as long as its channel is its own. Played once, it was
		 * started again when it was over: 2 s of a sound that goes on until stopped, cut off
		 * wherever its wave was then (the moongate's at three quarters of its height), a moment's
		 * silence, and its start again: a knock every 2 s wherever one was heard. (One cut off
		 * is not started again before it would have ended, as before.) */
		int round = cont_round(c);
		int playing = round || (cont_chan[c] != -1 && (int32_t) (cont_end[c] - now) > 0
			&& !(cont_chan[c] >= 0 && cont_from[c] != 0));
		uint32_t room = sound_room(cont_sfx[c]), size;
		/* (the cache is another's: not asked, not started again; and one going round there is
		 * stopped for it, as it would not end of itself) */
		int ousted = has >= 0 && c != has && room != 0 && room + has_room > SOUND_CACHE;
		if (round && ousted)
			cont_req[c] = 0;
		if (cont_req[c] && !playing) {
			if (ousted)
				cont_chan[c] = -1;
			else {
				cont_chan[c] = (int8_t) sound_play(cont_sfx[c], cont_req[c], 64, &cont_end[c]);
				cont_vol[c] = cont_req[c];
				const uint8_t *data;
				if (cont_chan[c] >= 0 && cont_from[c] != 0
					&& (data = sound_data(cont_sfx[c], &size, 0)) != NULL
					&& (uint32_t) cont_from[c] * 2 < size)
					eb_sound_loop(cont_chan[c], data + 2u * cont_from[c], size / 2 - cont_from[c]);
			}
		} else if (!cont_req[c] && playing) {
			if (cont_chan[c] >= 0)
				eb_sound_stop(cont_chan[c]);
			cont_chan[c] = -1;
		} else if (round && cont_vol[c] != cont_req[c]) {
			/* (as loud as where the avatar now is: started again every 2 s it was that too) */
			cont_vol[c] = cont_req[c];
			eb_sound_volume(cont_chan[c], cont_vol[c] > 127 ? 127 : cont_vol[c], 64);
		}
		cont_req[c] = 0;
	}
}

/* ---- the music (engine.h, e_music_): ENGINE/MUSIC.FLX, each entry the original's song of
 * that number as its AdLib driver played it (engine/tools/muspack.py: the offset of its loop,
 * its ticks, then its writes, 0xFD its end), streamed into the backend's ring, which its synth
 * plays (core/opl.c's player) ---- */

#define MUSIC_RING (16 * 1024)
#define MUSIC_TRACKS 60
#define MUSIC_CHUNK 4096
/* (read only with so much room in the ring, a piece at a time: topped up every frame it was a
 * call to the card a frame, about 300 bytes each, 1 ms a call on the console before a byte;
 * 2.6% of a road walk's time) */
#ifndef MUSIC_LOW
#define MUSIC_LOW (MUSIC_CHUNK + 32)
#endif
/* the original's: 0 background, 2 a piece the background waits for, 1 one played once after the
 * current song (MusicTrackModes) */
static const uint8_t music_mode[MUSIC_TRACKS] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 2, 2, 2, 1, 1, 2,
	2, 2, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
};
static struct Flex music;
static uint8_t music_ok, *music_ring;
static uint32_t music_wr;
/* a song being streamed: its place in the file, size, loop's offset (or ~0), where it is */
struct Song {
	int track;
	uint32_t at, size, loop, pos;
};
static struct Song mu_feeding = { -1, 0, 0, 0, 0 }, mu_back = { -1, 0, 0, 0, 0 };
static int mu_short_due = -1;      /* a mode 1 song waiting for the current to come round */
static int mu_current = E_MUSIC_NONE, mu_deferred = E_MUSIC_NONE, mu_special, mu_resume, mu_background_due = 1;
static uint8_t mu_background = 6;  /* (the background song due: 6 land, 8 sea, 52 dungeons) */
static uint8_t music_end_written;

static void open_music(void)
{
	uint8_t title[64];

	if (flex_open(&music, "ENGINE", "MUSIC.FLX") < 0)
		return;
	if (!read_at(music.f, 0, title, sizeof title)
		|| memcmp(title, E_MUSIC_TITLE, sizeof E_MUSIC_TITLE - 1) != 0
		|| (music_ring = take(MUSIC_RING)) == NULL) {
		plat_file_close(music.f);
		return;
	}
	eb_music_ring(music_ring, MUSIC_RING);
	music_ok = 1;
}

/* The song of that number ready to stream from its start: 0 when there is none. */
static int song_of(int track, struct Song *g)
{
	uint8_t head[8];

	if (track < 0 || track >= music.count)
		return 0;
	g->at = music.table[track * 2];
	g->size = music.table[track * 2 + 1];
	if (g->size < 9 || !read_at(music.f, g->at, head, 8))
		return 0;
	g->loop = (uint32_t) head[0] << 24 | (uint32_t) head[1] << 16 | (uint32_t) head[2] << 8 | head[3];
	if (g->loop != 0xffffffffu && (g->loop < 8 || g->loop >= g->size))
		g->loop = 8;
	g->pos = 8;
	g->track = track;
	return 1;
}

static uint32_t music_room(void)
{
	return MUSIC_RING - 1 - ((music_wr - eb_music_read()) & (MUSIC_RING - 1));
}

static void music_put(const uint8_t *b, uint32_t n)
{
	for (uint32_t k = 0; k < n; k++) {
		music_ring[music_wr] = b[k];
		music_wr = (music_wr + 1) & (MUSIC_RING - 1);
	}
	eb_music_written(music_wr);
}

/* Between songs: every channel's key off, a tick. */
static void music_keys_off(void)
{
	uint8_t b[19];

	for (int c = 0; c < 9; c++) {
		b[c * 2] = (uint8_t) (0xb0 + c);
		b[c * 2 + 1] = 0;
	}
	b[18] = 0xff;
	music_put(b, sizeof b);
}

/* The synth silenced and the song streamed from its start. */
static void music_start(int track)
{
	eb_music_restart();
	music_wr = 0;
	eb_music_written(0);
	mu_back.track = -1;
	mu_short_due = -1;
	music_end_written = 0;
	if (!song_of(track, &mu_feeding))
		mu_feeding.track = -1;
	else
		eb_music_track(mu_feeding.track, mu_feeding.pos, music_wr);
}

static void music_stop(void)
{
	eb_music_restart();
	music_wr = 0;
	eb_music_written(0);
	mu_feeding.track = mu_back.track = mu_short_due = -1;
	music_end_written = 0;
}

/* The ring topped up by a chunk at most; at the song's end, round to its loop, on to the short
 * one due (and mu_back), or the end written. */
static void music_feed(void)
{
	if (mu_feeding.track < 0 || music_room() < MUSIC_LOW)
		return;
	uint32_t left = mu_feeding.size - 1 - mu_feeding.pos, n = music_room() - 32;
	if (n > MUSIC_CHUNK)
		n = MUSIC_CHUNK;
	if (n > left)
		n = left;
	if (n > MUSIC_RING - music_wr)
		n = MUSIC_RING - music_wr;
	if (n > 0) {
		if (!read_at(music.f, mu_feeding.at + mu_feeding.pos, music_ring + music_wr, n)) {
			mu_feeding.track = -1;
			return;
		}
		mu_feeding.pos += n;
		music_wr = (music_wr + n) & (MUSIC_RING - 1);
		eb_music_written(music_wr);
	}
	if (mu_feeding.pos < mu_feeding.size - 1)
		return;
	struct Song next;
	if (mu_short_due >= 0 && song_of(mu_short_due, &next)) {
		music_keys_off();
		mu_back = mu_feeding;
		mu_back.pos = mu_back.loop != 0xffffffffu ? mu_back.loop : 8;
		mu_feeding = next;
		mu_short_due = -1;
		eb_music_track(mu_feeding.track, mu_feeding.pos, music_wr);
	} else if (mu_back.track >= 0) {
		music_keys_off();
		mu_feeding = mu_back;
		mu_back.track = -1;
		eb_music_track(mu_feeding.track, mu_feeding.pos, music_wr);
	} else if (mu_feeding.loop != 0xffffffffu) {
		mu_feeding.pos = mu_feeding.loop;
		eb_music_track(mu_feeding.track, mu_feeding.pos, music_wr);
	} else {
		/* (two: the synth reads the ring only with two bytes there, as a write takes) */
		static const uint8_t end[2] = { 0xfd, 0xfd };
		music_put(end, 2);
		music_end_written = 1;
		mu_feeding.track = -1;
	}
}

static int song_stopped(void)
{
	return mu_feeding.track < 0 && (!music_end_written || eb_music_ended());
}

/* A song on its own (the front's and the intro's): played from its start, looping if it loops,
 * nothing after it; 255 stops it, and silence it is till the next (not the game's background
 * song, which played under the intro's first scene). The game's PlayMusic (e_music_play) takes
 * over again after, its background song first. */
static uint8_t mu_alone;

void e_music_song(int track)
{
	if (!music_ok)
		return;
	if (track == E_MUSIC_NONE) {
		music_stop();
		mu_alone = 1;
		mu_current = mu_deferred = E_MUSIC_NONE;
		mu_background_due = 1;
		return;
	}
	music_start(track);
	mu_alone = 1;
	mu_current = E_MUSIC_NONE;
}

int e_music_song_over(void)
{
	return !music_ok || song_stopped();
}

/* As the original's PlayMusic. */
void e_music_play(int track)
{
	int mode;

	if (!music_ok)
		return;
	mu_alone = 0;
	mu_resume = 0;
	if (track >= MUSIC_TRACKS && track != E_MUSIC_NONE)
		return;
	if (song_stopped()) {
		mu_current = mu_deferred = E_MUSIC_NONE;
		mu_special = 0;
	}
	mode = track == E_MUSIC_NONE ? 3 : music_mode[track];
	if (mu_special && mode == 0) {
		mu_deferred = track;
		return;
	}
	if (mode == 1 && (mu_short_due >= 0 || mu_back.track >= 0)) {
		mu_deferred = track;
		return;
	}
	if (track == mu_current)
		return;
	if (track == E_MUSIC_NONE)
		music_stop();
	else if (mode == 1) {
		struct Song g;
		if (mu_feeding.track < 0)
			music_start(track);
		else if (song_of(track, &g))
			mu_short_due = track;
		track = mu_current;
	} else {
		music_start(track);
		mu_background_due = 0;
	}
	mu_current = mu_deferred = track;
	if (mode == 2 || mode == 1)
		mu_special = 1;
	else
		mu_special = 0;
}

void e_music_resume(int r)
{
	mu_resume = r != 0;
}

/* The music saved (MUSC: the song going, the one to come again and whether it does, as the
 * original's CurrentMusic, DeferredMusic, MusicResume), played again when read (the original's
 * load: PlayMusic(CurrentMusic)). */
static int16_t music_kept[3];

int e_music_section(int k, struct ESection *s)
{
	if (k != 0)
		return 0;
	memcpy(s->tag, "MUSC", 4);
	music_kept[0] = (int16_t) mu_current;
	music_kept[1] = (int16_t) mu_deferred;
	music_kept[2] = (int16_t) mu_resume;
	s->size = sizeof music_kept;
	s->count = s->most = 1;
	s->data = music_kept;
	return 1;
}

void e_music_loaded(void)
{
	if (e_save_count("MUSC") != 1)
		return;                 /* (a save from before: the background in its time) */
	int song = music_kept[0], resume = music_kept[2];
	if (song != E_MUSIC_NONE)
		e_music_play(song);
	mu_deferred = music_kept[1];
	mu_resume = resume != 0;
}

int e_music_current(void)
{
	return mu_current;
}

void e_music_service(void)
{
	eb_sound_service();
	if (!music_ok)
		return;
#ifndef ENGINE_NO_MUSIC_FEED    /* (a console test: the DSP going, no song fed it) */
	music_feed();
#endif
	if (mu_alone)
		return;
	/* (the original's PlayAmbientSounds) a song over, the background again: the same if the
	 * egg said so, else at sea under sail the sea's (8), under a mountain the dungeons' (52),
	 * else the land's (6) */
	if ((song_stopped() && mu_current != E_MUSIC_NONE) || mu_background_due) {
		mu_background_due = 0;
		if (mu_resume) {
			e_music_play(mu_deferred);
			mu_resume = 1;
		} else
			e_music_play(mu_background);
	}
}

void e_music_background(int song)
{
	mu_background = (uint8_t) song;
}

/* ---- text (STATIC/TEXT.FLX) and barks: a line over an NPC's head a while, in the original's
 * yellow font (FONTS.VGA's first: its frames are the letters by their codes) ---- */

static void note_drawn(const struct ESurface *frame, const int16_t clip[4]);
static int drawn_noted;         /* e_note_drawn: noted with the ring copied as well */
static uint8_t ring_shown;      /* (below) */
struct Bark;
static int bark_box(const struct Bark *b, int16_t box[4]);
static struct Flex text_flex;
static struct Flex fonts;       /* FONTS.VGA (its table read once: flex_again) */
static uint8_t text_ok;
static uint8_t *font;           /* font 0, in the engine's form */
#define FONT_SPACING (-1)       /* the original's for font 0: between letters */
#define FONT_LEADING (-1)
#define BARKS 8
#define BARK_TEXT 72

static struct Bark {
	int8_t mover;               /* whose (a mover slot), or BARK_ITEM: over an item; -1: none */
	int16_t life;               /* blanks left */
	char text[BARK_TEXT];
	uint16_t tf;                /* (an item's: its type-frame word and cell) */
	int16_t x, y;
	uint8_t z;
} barks[BARKS];
#define BARK_ITEM (-2)

/* The picture a bark is over (world pixels), and its level: 0 when there is none. */
static int bark_over(const struct Bark *b, int16_t r[4], int *z)
{
	if (b->life <= 0)
		return 0;
	if (b->mover == BARK_ITEM) {
		*z = b->z;
		return picture_rect(b->tf, b->x, b->y, b->z, r);
	}
	if (b->mover < 0 || b->mover >= nmovers || movers[b->mover].tf == 0)
		return 0;
	const struct Mover *v = &movers[b->mover];
	*z = v->z;
	return picture_rect(v->tf, v->x, v->y, v->z, r);
}

static void open_text(void)
{
	uint32_t made;

	/* (the files shut: a GameDrive keeps few open; the text's is opened as a line is wanted) */
	text_ok = flex_open(&text_flex, "STATIC", "TEXT.FLX") == 0;
	if (text_flex.f >= 0)
		plat_file_close(text_flex.f);
	if (flex_again(&fonts, "STATIC", "FONTS.VGA") < 0 || fonts.count == 0) {
		if (fonts.f >= 0)
			plat_file_close(fonts.f);
		return;
	}
	uint32_t at = fonts.table[0], size = fonts.table[1];
	int ok = size != 0 && size <= SCRATCH && read_at(fonts.f, at, scratch, size);
	plat_file_close(fonts.f);
	if (!ok || (made = e_convert_shape(scratch, size, NULL, 0)) == 0
		|| (font = take(made + E_CONVERT_SLACK)) == NULL)
		return;
	if (e_convert_shape(scratch, size, font, made + E_CONVERT_SLACK) == 0)
		font = NULL;
}

/* Letter c's frame (its box, then its runs), or NULL. */
static const int16_t *letter(uint8_t c)
{
	const uint32_t *f = (const uint32_t *) font;

	if (f == NULL || (c + 1) * 4u >= f[1])
		return NULL;
	return (const int16_t *) (font + f[1 + c]);
}

const char *e_text(int section, int n)
{
	/* Black Gate's file: eight sections of 1024, 256, 256, ... entries */
	static const uint16_t start[9] = { 0, 1024, 1280, 1536, 1792, 2048, 2304, 2560, 2560 };
	static char line[BARK_TEXT];
	uint32_t k;

	line[0] = 0;
	if (!text_ok || section < 0 || section > 7 || n < 0 || n >= start[section + 1] - start[section])
		return line;
	k = start[section] + (uint32_t) n;
	if (k >= text_flex.count)
		return line;
	uint32_t at = text_flex.table[k * 2], size = text_flex.table[k * 2 + 1];
	if (size > sizeof line - 1)
		size = sizeof line - 1;
	int16_t f = size ? open_file("STATIC", "TEXT.FLX") : -1;
	if (f < 0 || !read_at(f, at, line, size))
		size = 0;
	if (f >= 0)
		plat_file_close(f);
	line[size] = 0;
	return line;
}

static void bark_set(int mover, const char *text, int blanks, uint16_t tf, int16_t x, int16_t y, uint8_t z);

void e_bark(int mover, const char *text, int blanks)
{
	if (mover < 0 || mover >= nmovers)
		return;
	bark_set(mover, text, blanks, 0, 0, 0, 0);
}

void e_bark_item(uint16_t tf, int16_t x, int16_t y, uint8_t z, const char *text, int blanks)
{
	bark_set(BARK_ITEM, text, blanks, tf, x, y, z);
}

static void bark_set(int mover, const char *text, int blanks, uint16_t tf, int16_t x, int16_t y, uint8_t z)
{
	struct Bark *b = NULL;

	if (text == NULL || text[0] == 0)
		return;
	/* its own last one gives way, else a free one, else the oldest */
	for (int k = 0; k < BARKS && b == NULL; k++)
		if (barks[k].life > 0 && barks[k].mover == mover
			&& (mover != BARK_ITEM || (barks[k].x == x && barks[k].y == y && barks[k].tf == tf)))
			b = &barks[k];
	for (int k = 0; k < BARKS && b == NULL; k++)
		if (barks[k].life <= 0)
			b = &barks[k];
	if (b == NULL) {
		b = &barks[0];
		for (int k = 1; k < BARKS; k++)
			if (barks[k].life < b->life)
				b = &barks[k];
	}
	b->mover = (int8_t) mover;
	b->life = (int16_t) blanks;
	b->tf = tf;
	b->x = x;
	b->y = y;
	b->z = z;
	int n = 0;
	for (; text[n] && n < BARK_TEXT - 1; n++)
		b->text[n] = text[n] == '@' ? '"' : text[n];   /* as the original: '@' a double quote */
	b->text[n] = 0;
	/* as the original's: the others it would overlap given up */
	int16_t mine[4], other[4];
	if (font != NULL && bark_box(b, mine))
		for (int k = 0; k < BARKS; k++)
			if (&barks[k] != b && bark_box(&barks[k], other) && other[0] <= mine[2]
				&& mine[0] <= other[2] && other[1] <= mine[3] && mine[1] <= other[3])
				barks[k].life = 0;
}

void e_barks_age(int blanks)
{
	for (int k = 0; k < BARKS; k++)
		if (barks[k].life > 0)
			barks[k].life = (int16_t) (barks[k].life - blanks);
}

/* Where bark b would be drawn, in world pixels (x0, y0, x1, y1): 0 when nowhere. */
static int bark_box(const struct Bark *b, int16_t box[4])
{
	int16_t r[4];
	int height = 0, width = 0, z;

	if (!bark_over(b, r, &z))
		return 0;
	for (const char *c = b->text; *c; c++) {
		const int16_t *f = letter((uint8_t) *c);
		if (f != NULL) {
			if (f[2] + f[3] + 1 > height)
				height = f[2] + f[3] + 1;
			width += f[0] + f[1] + 1 + 2 * FONT_SPACING;
		}
	}
	box[0] = r[0];
	box[1] = (int16_t) (r[1] - 2 - height);
	box[2] = (int16_t) (r[0] + width);
	box[3] = (int16_t) (r[1] - 2);
	return 1;
}

/* The barks of movers in view drawn into frame: above the speaker's picture, from its left. */
static void draw_barks(struct ESurface *frame, int16_t vx, int16_t vy)
{
	static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };
	int16_t r[4];

	if (font == NULL)
		return;
	for (int k = 0; k < BARKS; k++) {
		const struct Bark *b = &barks[k];
		int z;
		if (!bark_over(b, r, &z) || z > ceiling)
			continue;
		int x = r[0] - vx, base = r[1] - vy - 2, height = 0, width = 0;
		for (const char *c = b->text; *c; c++) {
			const int16_t *f = letter((uint8_t) *c);
			if (f != NULL) {
				if (f[2] + f[3] + 1 > height)
					height = f[2] + f[3] + 1;
				width += f[0] + f[1] + 1 + 2 * FONT_SPACING;
			}
		}
		if (x + width < 0 || x >= E_VIEW_W || base < 0 || base - height >= E_VIEW_H)
			continue;
		/* kept within the view across */
		if (x + width > E_VIEW_W)
			x = E_VIEW_W - width;
		if (x < 0)
			x = 0;
		int16_t box[4] = { (int16_t) x, (int16_t) (base - height), (int16_t) (x + width), (int16_t) base };
		for (const char *c = b->text; *c; c++) {
			const int16_t *f = letter((uint8_t) *c);
			if (f == NULL)
				continue;
			eb_shape(frame, whole, (const uint32_t *) (f + 4), (int16_t) (x + f[1]), (int16_t) base, 0);
			x += f[0] + f[1] + 1 + 2 * FONT_SPACING;   /* the printer's: spacing twice */
		}
		if (ring_shown || drawn_noted)
			note_drawn(frame, box);
	}
}

static void open_sprites(void);  /* (the sprites, below e_draw's helpers) */

/* ---- the conversation's pictures: faces (FACES.VGA), the pointer (POINTERS.SHP), text ---- */

#define FACE_SLOTS 3
#define FACE_ROOM (14 * 1024)
#define READ_ROOM (FACE_SLOTS * FACE_ROOM)
static struct {
	int16_t face;
	uint32_t age;
	uint8_t *s;
} faces[FACE_SLOTS];
static uint32_t face_age;
static uint8_t *pointer_shape;

/* A converted shape's frame, its box first, or NULL. */
static const int16_t *shape_frame(const uint8_t *s, int frame)
{
	const uint32_t *f = (const uint32_t *) s;

	if (s == NULL || frame < 0 || (frame + 1) * 4u >= f[1])
		return NULL;
	return (const int16_t *) (s + f[1 + frame]);
}

/* Whether every frame of a raw shape lies within the converter's offsets of its hot spot (a span
 * starts within -128 to 127 of it): then the backend's converter (the Jaguar's GPU, which does
 * not look) can take it. */
static int fits_offsets(const uint8_t *raw, uint32_t size)
{
	if (size < 8 || rd32(raw) != size)
		return 0;
	uint32_t first = rd32(raw + 4);
	if (first < 8 || first > size || (first & 3))
		return 0;
	for (uint32_t f = 0; f < (first - 4) / 4; f++) {
		uint32_t p = rd32(raw + 4 + f * 4);
		if (p + 8 > size || rds16(raw + p) > 127 || rds16(raw + p + 2) > 128 || rds16(raw + p + 4) > 128
			|| rds16(raw + p + 6) > 127)
			return 0;
	}
	return 1;
}

/* Shape bytes (raw, size) converted into room bytes at out (by the backend's converter): 1 when
 * they fit. */
static int convert_into(const uint8_t *raw, uint32_t size, uint8_t *out, uint32_t room)
{
	if (!fits_offsets(raw, size))
		return 0;
	uint32_t made = eb_convert(raw, size, NULL, 0);

	return made != 0 && made + E_CONVERT_SLACK <= room && eb_convert(raw, size, out, room) != 0;
}

/* What converting a shape makes (by the backend's converter), or 0 when it does not fit. */
static uint32_t convert_size(const uint8_t *raw, uint32_t size)
{
	return fits_offsets(raw, size) ? eb_convert(raw, size, NULL, 0) : 0;
}

static uint8_t *read_room;      /* the faces' slots, one block: a book's room while it is read */
static uint8_t panels_in_room;  /* the containers' gumps are in it (e_panels_load) */
static void read_room_taking(uint32_t end);

static void open_faces(void)
{
	/* one block: a book's, scroll's or sign's room while it is read (read_room) */
	uint8_t *block = take(FACE_SLOTS * FACE_ROOM);
	for (int k = 0; k < FACE_SLOTS; k++) {
		faces[k].face = -1;
		faces[k].s = block != NULL ? block + k * FACE_ROOM : NULL;
	}
	read_room = block;
	int16_t f = open_file("STATIC", "POINTERS.SHP");
	if (f < 0)
		return;
	int32_t len = plat_file_length(f);
	if (len > 0 && len <= SCRATCH && read_at(f, 0, scratch, (uint32_t) len)) {
		uint32_t made = e_convert_shape(scratch, (uint32_t) len, NULL, 0);
		if (made != 0 && (pointer_shape = take(made + E_CONVERT_SLACK)) != NULL
			&& !convert_into(scratch, (uint32_t) len, pointer_shape, made + E_CONVERT_SLACK))
			pointer_shape = NULL;
	}
	plat_file_close(f);
}

/* Face n (FACES.VGA's entry), read in if need be (the oldest giving way). */
static const uint8_t *face_shape(int n)
{
	int k, old = 0;
	uint8_t head[8];

	for (k = 0; k < FACE_SLOTS; k++) {
		if (faces[k].face == n && faces[k].s != NULL) {
			faces[k].age = ++face_age;
			return faces[k].s;
		}
		if (faces[k].age < faces[old].age)
			old = k;
	}
	if (faces[old].s == NULL)
		return NULL;
	if (panels_in_room) {
		/* the containers' gumps give way */
		panels_in_room = 0;
		for (k = 0; k < FACE_SLOTS; k++)
			faces[k].face = -1;
	}
	read_room_taking(READ_ROOM);
	int16_t f = open_file("STATIC", "FACES.VGA");
	if (f < 0)
		return NULL;
	int ok = read_at(f, 0x80 + 8 * (uint32_t) n, head, 8);
	uint32_t at = rd32(head), size = rd32(head + 4);
	ok = ok && n >= 0 && n < 1024 && size > 0 && size <= SCRATCH && read_at(f, at, scratch, size);
	plat_file_close(f);
	faces[old].face = -1;
	if (!ok || !convert_into(scratch, size, faces[old].s, FACE_ROOM))
		return NULL;
	faces[old].face = (int16_t) n;
	faces[old].age = ++face_age;
	return faces[old].s;
}

void e_draw_face(struct ESurface *frame, int face, int fr, int16_t x, int16_t y, int16_t *w, int16_t *h)
{
	static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };
	const int16_t *f = shape_frame(face_shape(face), fr);

	if (w != NULL)
		*w = f != NULL ? (int16_t) (f[0] + f[1] + 1) : 0;
	if (h != NULL)
		*h = f != NULL ? (int16_t) (f[2] + f[3] + 1) : 0;
	if (f != NULL && frame != NULL)
		eb_shape(frame, whole, (const uint32_t *) (f + 4), x, y, 0);
}

void e_draw_pointer(struct ESurface *frame, int fr, int16_t x, int16_t y)
{
	static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };
	const int16_t *f = shape_frame(pointer_shape, fr);

	if (f != NULL)
		eb_shape(frame, whole, (const uint32_t *) (f + 4), x, y, 0);
	else {
		static int told;
		if (!told++)
			eb_log(pointer_shape == NULL ? "no pointer shape\n" : "no pointer frame\n");
	}
}

/* ---- gumps (GUMPS.VGA), read in as wanted: the slider's a few kept; a book's, scroll's or
 * sign's in the faces' room while it is read (no face is shown then), with its font. Font 2 (the
 * slider's numbers). A gump wider or taller than the converter's offsets reach from its hot
 * spot (a span must start within -128 to 127 of it) is cut in bands up to 256 wide, each
 * centred on its own, drawn where its part of the gump is. ---- */

#define GUMP_ROOM (8 * 1024)
#define GUMP_TAIL (24 * 1024)  /* the top of the panels' room, theirs while it is free (the
                                * spellbook's two pages turning, a frame each: ~19K) */
#define GUMPS_KEPT 24
#define GUMP_PARTS E_PICTURE_PARTS
static uint8_t *gump_room, *font2;
static uint32_t gump_used;
static struct EPicture gumps_kept[GUMPS_KEPT];
static uint8_t gump_frames[GUMPS_KEPT];         /* the frame each holds alone (shown as its 0) */
static int ngumps_kept;
static uint8_t *gump_base;      /* where those kept are: gump_room, or the panels' room's top */
static uint32_t gump_size;
static uint32_t read_used;      /* how much of the reading room its own take (READ_ROOM: faces) */

/* The gumps kept given way (the room they were in wanted back). */
static void gumps_flush(void)
{
	ngumps_kept = 0;
	gump_used = 0;
	gump_base = NULL;
}

/* What the reading room holds is to reach end: the gumps kept in its top given way first. */
static void read_room_taking(uint32_t end)
{
	if (far_kind != 0)
		e_view_close();         /* (the view's picture in the room given way: shut) */
	if (gump_base != NULL && gump_base != gump_room && end > READ_ROOM - GUMP_TAIL)
		gumps_flush();
	read_used = end;
}
static struct EPicture reading;     /* the gump being read (parts 0: none) */
static uint8_t *reading_font;
static int reading_font_n = -1;
static uint8_t span_px[512];

static inline void wr32(uint8_t *p, uint32_t v)
{
	wr16(p, (uint16_t) v);
	wr16(p + 2, (uint16_t) (v >> 16));
}

static void open_gumps(void)
{
	uint32_t made;

	gump_room = take(GUMP_ROOM);
	if (flex_again(&fonts, "STATIC", "FONTS.VGA") < 0 || fonts.count < 3) {
		if (fonts.f >= 0)
			plat_file_close(fonts.f);
		return;
	}
	uint32_t at = fonts.table[2 * 2], size = fonts.table[2 * 2 + 1];
	int ok = size != 0 && size <= SCRATCH && read_at(fonts.f, at, scratch, size);
	plat_file_close(fonts.f);
	if (ok && (made = e_convert_shape(scratch, size, NULL, 0)) != 0
		&& (font2 = take(made + E_CONVERT_SLACK)) != NULL
		&& !convert_into(scratch, size, font2, made + E_CONVERT_SLACK))
		font2 = NULL;
}

/* Frame 0 of raw shape s, the part of it from along lo to hi, its hot spot moved to cx, cy: a raw
 * one-frame shape at out (run-encoded again: repeats of 3 or more filled): its size, or 0. */
static uint32_t cut_raw(const uint8_t *s, uint32_t size, int lo, int hi, int cx, int cy, uint8_t *out,
	uint32_t room)
{
	uint32_t p = rd32(s + 4), o = 16;

	if (p + 8 > size || room < 20)
		return 0;
	int right = rds16(s + p), left = rds16(s + p + 2), up = rds16(s + p + 4), down = rds16(s + p + 6);
	int r = right < hi - 1 ? right : hi - 1, l = -left > lo ? -left : lo;
	wr32(out + 4, 8);
	wr16(out + 8, (uint16_t) (r - cx));
	wr16(out + 10, (uint16_t) (cx - l));
	wr16(out + 12, (uint16_t) (up + cy));
	wr16(out + 14, (uint16_t) (down - cy));
	for (p += 8;;) {
		if (p + 2 > size)
			return 0;
		uint16_t head = rd16(s + p);
		if (head == 0)
			break;
		if (p + 6 > size)
			return 0;
		int len = head >> 1, along = rds16(s + p + 2), across = rds16(s + p + 4);
		p += 6;
		if (len > (int) sizeof span_px)
			return 0;
		if (!(head & 1)) {
			if (p + (uint32_t) len > size)
				return 0;
			memcpy(span_px, s + p, (size_t) len);
			p += (uint32_t) len;
		} else
			for (int pos = 0; pos < len;) {
				if (p >= size)
					return 0;
				int c = s[p] >> 1, fill = s[p] & 1;
				p++;
				if (pos + c > len || p + (fill ? 1u : (uint32_t) c) > size)
					return 0;
				if (fill)
					memset(span_px + pos, s[p++], (size_t) c);
				else {
					memcpy(span_px + pos, s + p, (size_t) c);
					p += (uint32_t) c;
				}
				pos += c;
			}
		int a = along > lo ? along : lo, e = along + len < hi ? along + len : hi;
		if (a >= e)
			continue;
		if (o + 6 > room)
			return 0;
		uint32_t h = o;
		o += 6;
		wr16(out + h, (uint16_t) ((e - a) << 1 | 1));
		wr16(out + h + 2, (uint16_t) (a - cx));
		wr16(out + h + 4, (uint16_t) (across - cy));
		const uint8_t *px = span_px - along;
		for (int i = a; i < e;) {
			int rep = 1;
			while (i + rep < e && rep < 127 && px[i + rep] == px[i])
				rep++;
			if (o + 2 + 127 > room)
				return 0;
			if (rep >= 3) {
				out[o++] = (uint8_t) (rep << 1 | 1);
				out[o++] = px[i];
				i += rep;
				continue;
			}
			uint32_t start = o++;
			int lit = 0;
			while (i < e && lit < 127) {
				if (lit > 0 && i + 2 < e && px[i] == px[i + 1] && px[i] == px[i + 2])
					break;
				out[o++] = px[i++];
				lit++;
			}
			out[start] = (uint8_t) (lit << 1);
		}
	}
	if (o + 2 > room)
		return 0;
	wr16(out + o, 0);
	o += 2;
	wr32(out, o);
	return o;
}

/* Entry n of the shape file dir/file read and converted into room bytes at out (cut in bands if
 * need be): 1 and g. */
/* A raw shape (size bytes at raw) converted into room bytes at out, cut in bands (through cut,
 * cut_room bytes) if need be: 1 and g. */
static int convert_picture(const uint8_t *raw, uint32_t size, uint8_t *cut, uint32_t cut_room, uint8_t *out,
	uint32_t room, struct EPicture *g)
{
	uint32_t used = 0;

	g->parts = 0;
	if (size < 16)
		return 0;
	uint32_t p = rd32(raw + 4);
	if (p + 8 > size)
		return 0;
	int right = rds16(raw + p), left = rds16(raw + p + 2), up = rds16(raw + p + 4), down = rds16(raw + p + 6);
	g->w = (int16_t) (right + left + 1);
	g->h = (int16_t) (up + down + 1);
	g->left = (int16_t) left;
	g->above = (int16_t) up;
	uint32_t made = convert_size(raw, size);
	if (made != 0) {
		if (made + E_CONVERT_SLACK > room || !convert_into(raw, size, out, made + E_CONVERT_SLACK))
			return 0;
		g->parts = 1;
		g->at[0] = 0;
		g->dx[0] = g->dy[0] = 0;
		return 1;
	}
	/* in bands, each centred */
	int cy = (down - up) / 2;
	for (int lo = -left; lo <= right && g->parts < GUMP_PARTS; lo += 256) {
		int hi = lo + 256 > right + 1 ? right + 1 : lo + 256, cx = lo + 128, k = g->parts;
		uint32_t c = cut_raw(raw, size, lo, hi, cx, cy, cut, cut_room);
		made = c ? convert_size(cut, c) : 0;
		if (made == 0 || used + made + E_CONVERT_SLACK > room
			|| !convert_into(cut, c, out + used, made + E_CONVERT_SLACK))
			return 0;
		g->at[k] = used;
		g->dx[k] = (int16_t) cx;
		g->dy[k] = (int16_t) cy;
		g->parts++;
		used = (used + made + E_CONVERT_SLACK + 7) & ~7u;
	}
	return g->parts > 0;
}

/* Entry n of the shape file dir/file read and converted into room bytes at out (cut in bands if
 * need be): 1 and g. */
static int load_frame(const char *dir, const char *file, int n, int fr, uint8_t *out, uint32_t room,
	struct EPicture *g)
{
	uint8_t head[8], *raw = scratch, *cut = scratch + SCRATCH / 2;

	g->parts = 0;
	int16_t f = open_file(dir, file);
	if (f < 0)
		return 0;
	int ok = read_at(f, 0x80 + 8 * (uint32_t) n, head, 8);
	uint32_t at = rd32(head), size = rd32(head + 4);
	ok = ok && size > 16 && size <= SCRATCH / 2 && read_at(f, at, raw, size);
	plat_file_close(f);
	g->n = (int16_t) n;
	uint32_t first = ok ? rd32(raw + 4) : 0, frames = (first - 4) / 4;
	if (ok && fr > 0 && frames <= 1)
		return 0;               /* (no such frame) */
	if (ok && fr >= 0 && first >= 8 && first < size && frames > 1) {
		/* frame fr alone, made a shape of one frame (its bytes up to the next frame's, or the
		 * end), so a gump of many frames takes the room of the one shown */
		uint32_t from = (uint32_t) fr < frames ? rd32(raw + 4 + 4 * (uint32_t) fr) : 0, to = size;
		if (from < first || from >= size)
			return 0;
		for (uint32_t k = 0; k < frames; k++) {
			uint32_t o = rd32(raw + 4 + 4 * k);
			if (o > from && o < to)
				to = o;
		}
		memmove(raw + 8, raw + from, to - from);
		size = 8 + to - from;
		wr32(raw, size);
		wr32(raw + 4, 8);
	}
	return ok && convert_picture(raw, size, cut, SCRATCH / 2, out, room, g);
}

static int load_picture(const char *dir, const char *file, int n, uint8_t *out, uint32_t room, struct EPicture *g)
{
	return load_frame(dir, file, n, -1, out, room, g);
}

void e_picture_head(const uint8_t *entry, struct EPicture *p)
{
	const uint16_t *h = (const uint16_t *) entry;
	const uint32_t *at = (const uint32_t *) (entry + 8);

	p->n = -1;
	p->parts = (uint8_t) h[0];
	p->w = (int16_t) h[1];
	p->h = (int16_t) h[2];
	for (int k = 0; k < E_PICTURE_PARTS; k++) {
		p->at[k] = at[k];
		p->dx[k] = (int16_t) h[8 + k];
		p->dy[k] = (int16_t) h[10 + k];
	}
	p->left = (int16_t) h[12];
	p->above = (int16_t) h[13];
}

int e_picture_convert(const uint8_t *raw, uint32_t size, uint8_t *cut, uint32_t cut_room, uint8_t *room,
	uint32_t room_size, struct EPicture *p)
{
	p->n = -1;
	return convert_picture(raw, size, cut, cut_room, room, room_size, p);
}

/* Gump n read and converted into room bytes at out (cut in bands if need be): 1 and g. */
static int load_gump(int n, uint8_t *out, uint32_t room, struct EPicture *g)
{
	return load_picture("STATIC", "GUMPS.VGA", n, out, room, g);
}

int e_picture_load(const char *dir, const char *file, int n, uint8_t *room, uint32_t size, struct EPicture *p)
{
	return scratch != NULL && room != NULL && load_picture(dir, file, n, room, size, p);
}

uint32_t e_picture_used(const uint8_t *room, const struct EPicture *p)
{
	uint32_t end = 0;
	for (int k = 0; k < p->parts; k++) {
		uint32_t e = p->at[k] + ((const uint32_t *) (room + p->at[k]))[0] + E_CONVERT_SLACK;
		if (e > end)
			end = e;
	}
	return (end + 7) & ~7u;
}

void e_picture_draw_clip(struct ESurface *frame, const uint8_t *room, const struct EPicture *p, int fr,
	int16_t x, int16_t y, const int16_t clip[4])
{
	for (int k = 0; k < p->parts; k++) {
		const int16_t *f = shape_frame(room + p->at[k], p->parts == 1 ? fr : 0);
		if (f != NULL)
			eb_shape(frame, clip, (const uint32_t *) (f + 4), (int16_t) (x + p->dx[k]),
				(int16_t) (y + p->dy[k]), 0);
	}
}

void e_picture_draw(struct ESurface *frame, const uint8_t *room, const struct EPicture *p, int fr, int16_t x,
	int16_t y)
{
	static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };

	e_picture_draw_clip(frame, room, p, fr, x, y, whole);
}

const uint8_t *e_flex_direct(const char *dir, const char *file, int n, uint32_t *size)
{
	uint8_t head[8];
	const uint8_t *at = NULL;

	if (plat_file_direct == NULL)
		return NULL;
	int16_t f = open_file(dir, file);
	if (f < 0)
		return NULL;
	if (n >= 0 && read_at(f, 0x80 + 8 * (uint32_t) n, head, 8) && rd32(head + 4) != 0) {
		*size = rd32(head + 4);
		at = (const uint8_t *) plat_file_direct(f, rd32(head), *size);
	}
	plat_file_close(f);
	return at;
}

int e_picture_reach(const uint8_t *room, const struct EPicture *p, int fr, int16_t reach[4])
{
	int banded = p->parts > 1 || p->dx[0] != 0 || p->dy[0] != 0;
	const int16_t *f = !banded ? shape_frame(room + p->at[0], fr) : NULL;

	if (f == NULL) {
		if (!banded || fr != 0)
			return 0;
		/* cut in bands: the whole of frame 0 */
		reach[0] = (int16_t) (p->w - 1 - p->left);
		reach[1] = p->left;
		reach[2] = p->above;
		reach[3] = (int16_t) (p->h - 1 - p->above);
		return 1;
	}
	for (int k = 0; k < 4; k++)
		reach[k] = f[k];
	return 1;
}

int32_t e_flex_read(const char *dir, const char *file, int n, uint8_t *to, uint32_t most)
{
	uint8_t head[8];
	int16_t f = open_file(dir, file);

	if (f < 0)
		return -1;
	int ok = n >= 0 && read_at(f, 0x80 + 8 * (uint32_t) n, head, 8);
	uint32_t at = rd32(head), size = rd32(head + 4);
	ok = ok && size <= most && read_at(f, at, to, size);
	plat_file_close(f);
	return ok ? (int32_t) size : -1;
}

int e_palette_read(const char *dir, const char *file, int n, uint8_t rgb[768])
{
	if (scratch == NULL || e_flex_read(dir, file, n, scratch, SCRATCH) != 1536)
		return 0;
	for (int k = 0; k < 768; k++)
		rgb[k] = scratch[2 * k] & 63;
	return 1;
}

uint8_t *e_spare_room(uint32_t *size)
{
	if (pool == NULL || queue_count != 0 || pool_next != pool || pool_pinned != pool)
		return NULL;
	*size = (uint32_t) (pool_end - pool);
	return pool;
}

static void draw_gump(struct ESurface *frame, const uint8_t *room, const struct EPicture *g, int fr, int16_t x, int16_t y)
{
	static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };

	for (int k = 0; k < g->parts; k++) {
		const int16_t *f = shape_frame(room + g->at[k], g->parts == 1 ? fr : 0);   /* (one cut in bands: its first) */
		if (f != NULL)
			eb_shape(frame, whole, (const uint32_t *) (f + 4), (int16_t) (x + g->dx[k]),
				(int16_t) (y + g->dy[k]), 0);
	}
}

static const struct EPicture *gump_shape(int n, int fr)
{
	for (int k = 0; k < ngumps_kept; k++)
		if (gumps_kept[k].n == n && gump_frames[k] == fr)
			return &gumps_kept[k];
	if (gump_room == NULL)
		return NULL;
	/* the panels' room's top while they leave it free (none of them read), else the gumps' own */
	uint8_t *want = read_room != NULL && panels_in_room && read_used <= READ_ROOM - GUMP_TAIL
		? read_room + READ_ROOM - GUMP_TAIL : gump_room;
	if (want != gump_base) {
		gumps_flush();
		gump_base = want;
		gump_size = want == gump_room ? GUMP_ROOM : GUMP_TAIL;
	}
	for (int tries = 0; tries < 2; tries++) {
		if (ngumps_kept == GUMPS_KEPT)
			ngumps_kept = 0, gump_used = 0;     /* full: all given way */
		struct EPicture *g = &gumps_kept[ngumps_kept];
		if (load_frame("STATIC", "GUMPS.VGA", n, fr, gump_base + gump_used, gump_size - gump_used, g)) {
			gump_frames[ngumps_kept] = (uint8_t) fr;
			uint32_t base = gump_used, end = 0;
			for (int k = 0; k < g->parts; k++) {
				g->at[k] += base;
				uint32_t sz = ((const uint32_t *) (gump_base + g->at[k]))[0];
				if (g->at[k] + sz > end)
					end = g->at[k] + sz;
			}
			gump_used = (end + E_CONVERT_SLACK + 7) & ~7u;
			if (gump_used > gump_size)
				gump_used = gump_size;
			ngumps_kept++;
			return g;
		}
		if (gump_used == 0)
			return NULL;
		ngumps_kept = 0, gump_used = 0;         /* no room left: all given way, once more */
	}
	return NULL;
}

void e_draw_gump(struct ESurface *frame, int n, int fr, int16_t x, int16_t y, int16_t *w, int16_t *h)
{
	const struct EPicture *g = fr >= 0 && fr < 256 ? gump_shape(n, fr) : NULL;

	if (w != NULL)
		*w = g != NULL ? g->w : 0;
	if (h != NULL)
		*h = g != NULL ? g->h : 0;
	if (g != NULL && frame != NULL)
		draw_gump(frame, gump_base, g, 0, x, y);       /* (the frame alone: its 0) */
}

#ifdef ENGINE_DESKTOP
int e_gump_box(int n, int fr, int16_t x, int16_t y, int16_t box[4])
{
	const struct EPicture *g = fr >= 0 && fr < 256 ? gump_shape(n, fr) : NULL;

	if (g == NULL || g->w <= 0)
		return 0;
	box[0] = (int16_t) (x - g->left);
	box[1] = (int16_t) (y - g->above);
	box[2] = g->w;
	box[3] = g->h;
	return 1;
}
#endif

static int font_at(int fontn, uint32_t used);

int e_reading_open(int gump, int fontn)
{
	for (int k = 0; k < FACE_SLOTS; k++)
		faces[k].face = -1;     /* (their room taken) */
	panels_in_room = 0;
	reading.parts = 0;
	reading_font = NULL;
	reading_font_n = -1;
	read_room_taking(READ_ROOM);
	if (read_room == NULL || !load_gump(gump, read_room, READ_ROOM, &reading))
		return 0;
	uint32_t used = 0;
	for (int k = 0; k < reading.parts; k++) {
		uint32_t end = reading.at[k] + ((const uint32_t *) (read_room + reading.at[k]))[0];
		if (end > used)
			used = end;
	}
	used = (used + E_CONVERT_SLACK + 7) & ~7u;
	return font_at(fontn, used);
}

/* Font fontn read in to the reading room at used (after what is there): the text font for it. */
static int font_at(int fontn, uint32_t used)
{
	uint32_t made;

	if (flex_again(&fonts, "STATIC", "FONTS.VGA") < 0 || fonts.count <= (uint32_t) fontn) {
		if (fonts.f >= 0)
			plat_file_close(fonts.f);
		return 0;
	}
	uint32_t at = fonts.table[fontn * 2], size = fonts.table[fontn * 2 + 1];
	int ok = size != 0 && size <= SCRATCH && read_at(fonts.f, at, scratch, size);
	plat_file_close(fonts.f);
	if (!ok || (made = convert_size(scratch, size)) == 0 || used + made + E_CONVERT_SLACK > READ_ROOM)
		return 0;
	read_room_taking(used + made + E_CONVERT_SLACK);
	if (!convert_into(scratch, size, read_room + used, made + E_CONVERT_SLACK))
		return 0;
	reading_font = read_room + used;
	reading_font_n = fontn;
	return 1;
}

void e_reading_close(void)
{
	reading.parts = 0;
	reading_font = NULL;
	reading_font_n = -1;
	e_text_font(0);
}

void e_draw_reading(struct ESurface *frame, int16_t x, int16_t y)
{
	draw_gump(frame, read_room, &reading, 0, x, y);
}

/* The containers' gumps (E_PANELS), one after another in the faces' room. */
static struct EPicture panels[E_PANELS];
static int npanels;
static uint32_t panels_used;    /* (the room they take: a font may follow) */

int e_panels_load(const int16_t *gumps, int n)
{
	if (n > E_PANELS)
		n = E_PANELS;
	if (panels_in_room && n <= npanels) {
		int same = 1;
		for (int k = 0; k < n; k++)
			same = same && panels[k].n == gumps[k] && panels[k].parts > 0;
		if (same)
			return 1;
	}
	if (read_room == NULL)
		return 0;
	for (int k = 0; k < FACE_SLOTS; k++)
		faces[k].face = -1;     /* (their room taken) */
	reading.parts = 0;
	reading_font = NULL;        /* (its room too) */
	reading_font_n = -1;
	read_room_taking(READ_ROOM);        /* (how much they take is not known till read) */
	panels_in_room = 1;
	npanels = 0;
	uint32_t used = 0;
	panels_used = 0;
	for (int k = 0; k < n; k++) {
		if (used >= READ_ROOM || !load_gump(gumps[k], read_room + used, READ_ROOM - used, &panels[k]))
			return 0;
		uint32_t end = used;
		for (int j = 0; j < panels[k].parts; j++) {
			panels[k].at[j] += used;
			uint32_t e = panels[k].at[j] + ((const uint32_t *) (read_room + panels[k].at[j]))[0];
			if (e > end)
				end = e;
		}
		used = (end + E_CONVERT_SLACK + 7) & ~7u;
		npanels = k + 1;
		panels_used = used;
		read_used = used;
	}
	return 1;
}

int e_panels_font(int fontn)
{
	if (!panels_in_room)
		return 0;
	if (reading_font != NULL && reading_font_n == fontn)
		return 1;
	return font_at(fontn, panels_used);
}

int e_panel_size(int k, int16_t *w, int16_t *h)
{
	if (!panels_in_room || k < 0 || k >= npanels)
		return 0;
	*w = panels[k].w;
	*h = panels[k].h;
	return 1;
}

void e_draw_panel(struct ESurface *frame, int k, int16_t x, int16_t y)
{
	if (panels_in_room && k >= 0 && k < npanels)
		draw_gump(frame, read_room, &panels[k], 0, x, y);
}

/* ---- the view elsewhere (the original's remote view: DisplayArea, the Wizard Eye) and the map
 * (ShowWorldMap): the world waits while either is up. The view: centred on a cell, the roofs over
 * a level lifted (the eye's: none), the original's frame round it (sprite 10); the eye moved by
 * the pad 4 cells a turn, so many turns. The map: sprite 22 in the middle, a cross at the avatar
 * (its place a sixteenth, from 65, 5) when the party has a sextant and is out of doors. In the
 * reading room: what was there (faces, panels) read again after. ---- */

#define FAR_FRAME 10            /* SPRITES.VGA: the view's frame, the map */
#define FAR_MAP 22

static uint32_t far_size;        /* the sprite's bytes as the file has them, in the reading room */
static int16_t far_x, far_y, far_turns, cross_x = -1, cross_y;

/* The sprite read in whole, as it is (too big to convert there: drawn by far_spans). */
static int far_picture(int sprite)
{
	uint8_t head[8];

	for (int k = 0; k < FACE_SLOTS; k++)
		faces[k].face = -1;     /* (their room taken) */
	panels_in_room = 0;
	reading.parts = 0;
	reading_font = NULL;
	reading_font_n = -1;
	read_room_taking(READ_ROOM);
	far_size = 0;
	int16_t f = read_room != NULL ? open_file("STATIC", "SPRITES.VGA") : -1;
	if (f < 0)
		return 0;
	int ok = read_at(f, 0x80 + 8 * (uint32_t) sprite, head, 8);
	uint32_t at = rd32(head), size = rd32(head + 4);
	ok = ok && size > 16 && size <= READ_ROOM && read_at(f, at, read_room, size);
	plat_file_close(f);
	if (ok)
		far_size = size;
	return ok;
}

static inline void far_put(uint8_t *row, int x, uint8_t c)
{
	if (row == NULL || x < 0 || x >= E_VIEW_W)
		return;
	/* (the translucent colours blended with what is under, as the original's; 0 the engine's
	 * black) */
	row[x] = xforms != NULL && c >= 255 - XFORMS && c <= 254 ? blend(c, row[x]) : c == 0 ? E_BLACK : c;
}

/* Its first frame drawn by the CPU, hot spot at x, y: the original's spans (a length, its low
 * bit set when in runs; x, y from the hot spot; the pixels, or runs: a count, its low bit set
 * for one colour so many times). */
static void far_spans(struct ESurface *frame, int16_t x, int16_t y)
{
	const uint8_t *r = read_room, *end = read_room + far_size;
	uint32_t at = rd32(r + 4);

	if (at + 8 >= far_size)
		return;
	const uint8_t *p = r + at + 8;
	while (p + 2 <= end) {
		int len = rd16(p);
		if (len == 0 || p + 6 > end)
			break;
		int sx = x + rds16(p + 2), sy = y + rds16(p + 4), n = len >> 1;
		uint8_t *row = sy >= 0 && sy < E_VIEW_H ? frame->pixels + (int32_t) sy * frame->pitch : NULL;
		p += 6;
		if (!(len & 1)) {
			for (int i = 0; i < n && p < end; i++)
				far_put(row, sx++, *p++);
		} else
			while (n > 0 && p < end) {
				int b = *p++, c = b >> 1;
				if (b & 1) {
					uint8_t v = p < end ? *p++ : 0;
					for (int i = 0; i < c; i++)
						far_put(row, sx++, v);
				} else
					for (int i = 0; i < c && p < end; i++)
						far_put(row, sx++, *p++);
				n -= c;
			}
	}
}

int e_view_open(int kind, int16_t x, int16_t y, int top, int turns)
{
	if (!far_picture(kind == E_FAR_MAP ? FAR_MAP : FAR_FRAME))
		return 0;
	far_kind = (uint8_t) kind;
	far_x = x;
	far_y = y;
	far_turns = (int16_t) turns;
	cross_x = -1;
	if (kind == E_FAR_MAP) {
		if (top >= 0) {         /* (the map: top 1 the cross drawn at x, y) */
			cross_x = (int16_t) (x / 16 + 65);
			cross_y = (int16_t) (y / 16 + 5);
		}
	} else {
		ceiling_to(top < 0 ? 15 : top > 15 ? 15 : top);
		e_world_look(1, x, y);  /* (the people there drawn) */
	}
	return 1;
}

int e_view_active(void)
{
	return far_kind;
}

int e_view_where(int16_t *x, int16_t *y)
{
	if (far_kind != E_FAR_AREA && far_kind != E_FAR_EYE)
		return 0;
	*x = far_x;
	*y = far_y;
	return 1;
}

void e_view_close(void)
{
	if (far_kind == 0)
		return;
	if (far_kind != E_FAR_MAP)
		e_world_look(0, 0, 0);
	far_kind = 0;
	far_size = 0;
	e_follow(listener);         /* (the ceiling over the one followed again) */
}

void e_view_turn(int dx, int dy)
{
	if (far_kind != E_FAR_EYE)
		return;
	far_x = (int16_t) (far_x + dx * 4);
	far_y = (int16_t) (far_y + dy * 4);
	far_x = far_x < E_VIEW_CELLS_X / 2 ? E_VIEW_CELLS_X / 2 : far_x > E_WORLD_CELLS - E_VIEW_CELLS_X / 2
		? (int16_t) (E_WORLD_CELLS - E_VIEW_CELLS_X / 2) : far_x;
	far_y = far_y < E_VIEW_CELLS_Y / 2 ? E_VIEW_CELLS_Y / 2 : far_y > E_WORLD_CELLS - E_VIEW_CELLS_Y / 2
		? (int16_t) (E_WORLD_CELLS - E_VIEW_CELLS_Y / 2) : far_y;
	static int16_t looked_x, looked_y;
	if ((far_x > looked_x ? far_x - looked_x : looked_x - far_x) + (far_y > looked_y ? far_y - looked_y : looked_y - far_y) >= 8) {
		e_world_look(1, far_x, far_y);  /* (gone 8 cells: the people there picked again) */
		looked_x = far_x;
		looked_y = far_y;
	}
	if (--far_turns <= 0)
		e_view_close();
}

void e_view_draw(struct ESurface *frame)
{
	static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };

	if (far_kind == 0 || far_size == 0)
		return;
	eb_finish();
	if (far_kind == E_FAR_MAP)
		far_spans(frame, 160, 100);
	else
		far_spans(frame, 159, 99);
	if (far_kind == E_FAR_MAP && cross_x >= 2 && cross_y >= 2 && cross_x < E_VIEW_W - 2
		&& cross_y < E_VIEW_H - 2)
		/* the cross: colour 4, 5 by 5 */
		for (int d = -2; d <= 2; d++) {
			frame->pixels[(int32_t) (cross_y + d) * frame->pitch + cross_x] = 4;
			frame->pixels[(int32_t) cross_y * frame->pitch + cross_x + d] = 4;
		}
	if (ring_shown || drawn_noted)
		note_drawn(frame, whole);
}

int e_item_box(uint16_t tf, int16_t box[4])
{
	const int16_t *f = frame_of(tf & 0x3ff, (tf >> 10) & 31);

	if (f == NULL)
		return 0;
	for (int k = 0; k < 4; k++)
		box[k] = f[k];
	return 1;
}

void e_draw_item(struct ESurface *frame, uint16_t tf, int16_t x, int16_t y)
{
	static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };
	const int16_t *f = frame_of(tf & 0x3ff, (tf >> 10) & 31);

	if (f != NULL)
		eb_shape(frame, whole, (const uint32_t *) (f + 4), x, y, 0);
}

void e_draw_small(struct ESurface *frame, int16_t x, int16_t y, const char *s)
{
	static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };

	/* font 2 as the slider sets it: no spacing, so a letter steps its width */
	for (; *s; s++) {
		const int16_t *f = shape_frame(font2, (uint8_t) *s);
		if (f == NULL)
			continue;
		eb_shape(frame, whole, (const uint32_t *) (f + 4), (int16_t) (x + f[1]), y, 0);
		x = (int16_t) (x + f[0] + f[1] + 1);
	}
}

int e_small_width(const char *s)
{
	int w = 0;

	for (; *s; s++) {
		const int16_t *f = shape_frame(font2, (uint8_t) *s);
		if (f != NULL)
			w += f[0] + f[1] + 1;
	}
	return w;
}

/* The text font (e_text_font): font 0, or the one read in for reading; the original's spacing
 * and leading for each (its FontLetterSpacing, FontLineSpacing). */
static const int8_t letter_spacing[8] = { -1, 1, 0, 1, 0, 0, 0, -1 };
static const int8_t line_spacing[8] = { -1, 0, -1, 0, 1, 1, 1, -1 };
static const uint8_t *text_font;
static int text_n;

int e_text_font(int n)
{
	if (n == reading_font_n && reading_font != NULL) {
		text_font = reading_font;
		text_n = n;
		return 1;
	}
	text_font = font;
	text_n = 0;
	return n == 0;
}

static const int16_t *text_letter(uint8_t c)
{
	if (text_font == NULL)
		text_font = font;
	return shape_frame(text_font, c);
}

int e_letter_width(uint8_t c)
{
	const int16_t *f = text_letter(c);

	/* as the original's: a letter's frame width, and the font's spacing */
	return f != NULL ? f[0] + f[1] + 1 + letter_spacing[text_n & 7] : 0;
}

int e_text_width(const char *s)
{
	int w = 0;

	for (; *s; s++)
		w += e_letter_width((uint8_t) *s) + letter_spacing[text_n & 7];   /* as its textWidth: twice */
	return w;
}

int e_line_height(void)
{
	static int height[8];

	if (height[text_n & 7] == 0) {
		/* the font's height over all its letters, and its leading */
		int h = 0;
		for (int c = 0; c < 256; c++) {
			const int16_t *f = text_letter((uint8_t) c);
			if (f != NULL && f[2] + f[3] + 1 > h)
				h = f[2] + f[3] + 1;
		}
		if (h == 0)
			return 0;
		height[text_n & 7] = h + line_spacing[text_n & 7];
	}
	return height[text_n & 7];
}

void e_draw_text(struct ESurface *frame, int16_t x, int16_t y, const char *s, int n)
{
	static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };

	for (int k = 0; k < n && s[k]; k++) {
		const int16_t *f = text_letter((uint8_t) s[k]);
		if (f == NULL)
			continue;
		eb_shape(frame, whole, (const uint32_t *) (f + 4), (int16_t) (x + f[1]), y, 0);
		x = (int16_t) (x + e_letter_width((uint8_t) s[k]) + letter_spacing[text_n & 7]);   /* its printChar */
	}
}

int16_t e_open_static(const char *name)
{
	return open_file("STATIC", name);
}

int16_t e_open_engine(const char *name)
{
	return open_file("ENGINE", name);
}

static uint8_t imported;         /* (e_imported) */

int e_imported(void)
{
	return imported;
}

/* A file a new game has in ENGINE/ (the dataset's) and a played one in GAMEDAT/: the imported
 * game's first. */
static int16_t open_game_file(const char *name)
{
	int16_t f;

	if (imported && (f = open_file("GAMEDAT", name)) >= 0)
		return f;
	if ((f = open_file("ENGINE", name)) >= 0)
		return f;
	return open_file("GAMEDAT", name);
}

int e_import_minutes(int fallback)
{
	uint8_t t[6];

	if (!imported || e_read_file("GAMEDAT", "GAMETIMM.DAT", t, 6) < 4)
		return fallback;
	/* ticks (1500 an hour, 25 a minute), days */
	return (t[2] | t[3] << 8) * 24 * 60 + (t[0] | t[1] << 8) / 25;
}

int32_t e_read_file(const char *dir, const char *name, uint8_t *to, uint32_t most)
{
	int16_t f = open_file(dir, name);
	int32_t n;

	if (f < 0)
		return -1;
	/* (exactly its length: the GameDrive's read of more than is there fails) */
	n = plat_file_length(f);
	if (n > (int32_t) most)
		n = (int32_t) most;
	n = n > 0 ? plat_file_read(f, to, n) : n;
	plat_file_close(f);
	return n;
}

/* ---- the NPCs of NPC.DAT (engine.h) ---- */

static int16_t npc_file;
static uint32_t npc_at, npc_have, npc_used;   /* the file read through scratch */

static int npc_byte(void)
{
	if (npc_used == npc_have) {
		int32_t n = plat_file_read(npc_file, scratch, SCRATCH);
		if (n <= 0)
			return -1;
		npc_at += npc_have;
		npc_have = (uint32_t) n;
		npc_used = 0;
	}
	return scratch[npc_used++];
}

static int npc_bytes(uint8_t *to, int n)
{
	for (int i = 0; i < n; i++) {
		int b = npc_byte();
		if (b < 0)
			return 0;
		to[i] = (uint8_t) b;
	}
	return 1;
}

uint32_t e_npc_more[E_NPCS_MOST];

/* An imported game's party (GAMEDAT/PARTY: its members' item references, as NPC.DAT's records
 * have them), found as the NPCs are read: each one's index, or -1. */
static uint16_t party_refs[8];
static int16_t party_index[8];
static uint8_t party_count;

int e_import_party(int j)
{
	return j >= 0 && j < party_count ? party_index[j] : -1;
}

int e_npcs(struct ENpc *out, int max)
{
	uint8_t rec[117];
	int n = 0;

	party_count = 0;
	if (imported && e_read_file("GAMEDAT", "PARTY", rec, 17) == 17) {
		party_count = rec[16] < 8 ? rec[16] : 8;
		for (int j = 0; j < 8; j++) {
			party_refs[j] = (uint16_t) (rec[j * 2] | rec[j * 2 + 1] << 8);
			party_index[j] = -1;
		}
	}
	if ((npc_file = open_game_file("NPC.DAT")) < 0)
		return 0;
	npc_at = npc_have = npc_used = 0;
	e_held_clear();
	if (!npc_bytes(rec, 4)) {
		plat_file_close(npc_file);
		return 0;
	}
	int count = rds16(rec) + rds16(rec + 2);
	for (int i = 0; i < count && npc_bytes(rec, 117); i++) {
		/* x, y in its region, type-frame; the extension: contents, region, .., z << 4; then the
		 * NPC's own: .., its item (0: not on the map), status */
		uint16_t tf = rd16(rec + 2), ref = rd16(rec + 14), status = rd16(rec + 16);
		if (ref != 0 && (tf & 0x3ff) != 0 && rd16(rec + 4) != 0) {
			/* what it carries, as a region's movable items: levels ended by 0 or 1; each kept
			 * (e_held_), in the NPC or the container it is in */
			int depth = 0, in[8], carried = 0;
			in[0] = E_HELD_ON(i);
			for (;;) {
				int l = npc_byte();
				uint8_t item[18];
				if (l < 0)
					goto done;
				if (l == 0 || l == 1) {
					if (depth-- == 0)
						break;
					continue;
				}
				if ((l != 6 && l != 12 && l != 18) || !npc_bytes(item, l))
					goto done;
				/* its quality: a plain one's sixth byte, a container's eighth */
				int k = e_held_add(rd16(item + 2), l == 6 ? item[5] : l == 12 ? item[7]
					: l == 18 && (rd16(item + 2) & 0x3ff) == 761
					? (uint8_t) e_book_read(item, 0xC8000000u | (uint32_t) i << 12 | (uint32_t) ++carried) : 0,
					in[depth < 8 ? depth : 7]);
				if (k >= 0 && l == 12 && keeps_flags(rd16(item + 2)) && !(item[11] & 8))
					e_held_set_okay(k, 0);
				if (l >= 12 && rd16(item + 4) != 0) {
					depth++;
					if (depth < 8)
						in[depth] = k >= 0 ? k : in[depth - 1];
				}
			}
			e_held_equip(i);    /* (worn where READY.DAT has each, as the original) */
		}
		if (ref == 0 || (tf & 0x3ff) == 0 || (status & 0x8000) || n >= max)
			continue;
		for (int j = 0; j < party_count; j++)
			if (party_refs[j] == ref)
				party_index[j] = (int16_t) n;
		uint8_t region = rec[6];
		out[n].tf = tf;
		out[n].x = (int16_t) (region % 12 * 256 + rec[0]);
		out[n].y = (int16_t) (region / 12 * 256 + rec[1]);
		out[n].z = rec[9] >> 4;
		out[n].activity = rec[22];      /* its work type: what it is doing */
		/* its buffer, from byte 12: status, strength, dexterity, intelligence, combat, work
		 * type, attack mode, type, hit points, magic, mana, face, ..., its name at 89 */
		out[n].status = (uint16_t) (rec[16] | rec[17] << 8);
		out[n].flags = rec[11] & 1;    /* (its quality flags: invisible) */
		E_SET_FOOD(&out[n], 18);        /* (a new game's: the original's ResetNpcSchedules gives all 18) */
		out[n].strength = rec[18];
		out[n].dexterity = rec[19];
		out[n].intelligence = rec[20];
		out[n].combat = rec[21];
		out[n].hit_points = rec[26];
		if (out[n].hit_points == 0)
			out[n].hit_points = rec[18];    /* (a new game's: none yet, so its strength, the most) */
		out[n].magic = rec[27];
		out[n].mana = rec[28];
		out[n].face = rec[29];
		out[n].male = (rec[52] & 2) != 0;
		memcpy(out[n].name, rec + 101, 16);
		out[n].name[15] = 0;
		out[n].number = (uint16_t) i;
		if (n < E_NPCS_MOST)    /* (experience at 32, 4 bytes; training at 36) */
			e_npc_more[n] = E_EXPERIENCE(rd16(rec + 32) | (uint32_t) rec[34] << 16)
				| (uint32_t) (rec[23] > 9 ? 0 : rec[23]) << 20 | (uint32_t) rec[36] << 24;
		n++;
	}
done:
	plat_file_close(npc_file);
	return n;
}

int e_mover_add(uint16_t tf, int16_t x, int16_t y, uint8_t z)
{
	if (nmovers >= E_MOVERS)
		return -1;
	/* before the first frame: its shape is kept below the ring of shapes, never given way */
	if (shape(tf & 0x3ff) != NULL && queue_count > 0) {
		pool_pinned = pool_next;
		queue_head = queue_count = 0;
	}
	e_mover_set(nmovers, tf, x, y, z);
	return nmovers++;
}

void e_mover_look(int i, int look)
{
	if (i >= 0 && i < E_MOVERS && movers[i].look != look) {
		movers[i].look = (uint8_t) look;
		movers_dirty = 1;
	}
}

void e_mover_set(int i, uint16_t tf, int16_t x, int16_t y, uint8_t z)
{
	if (movers[i].tf != tf || movers[i].x != x || movers[i].y != y || movers[i].z != z)
		movers_dirty = 1;
	movers[i].tf = tf;
	movers[i].x = x;
	movers[i].y = y;
	movers[i].z = z;
	if (i == self_mover)
		self_set();
}

/* Mover i put at x, y, z, its shape and frame as they are. */
void e_mover_place(int i, int16_t x, int16_t y, uint8_t z)
{
	e_mover_set(i, movers[i].tf, x, y, z);
}

/* Draws the movers into frame, behind ones first, each followed by the statics in front of it
 * (and those in front of them), clipped to it. */
/* -1: a is drawn before b; 1: after; 0: either. By the ranges of their footprints and levels:
 * what lies south or east, or above, is in front. (Inline in draw_area too, from struct Edge.) */
static inline int order_of(const struct Static *a, const struct Static *b)
{
	int ax0 = a->x - a->fx, ay0 = a->y - a->fy, bx0 = b->x - b->fx, by0 = b->y - b->fy;
	int az1 = a->z + a->height, bz1 = b->z + b->height;
	int xc = a->x < bx0 ? -1 : ax0 > b->x ? 1 : 0;
	int yc = a->y < by0 ? -1 : ay0 > b->y ? 1 : 0;
	int zc = az1 <= b->z ? -1 : a->z >= bz1 ? 1 : 0;

	/* overlapping every way: as the original's sort, the higher in front, at one level the
	 * shorter (a bed's cover over its sleeper) */
	if (xc == 0 && yc == 0)
		return zc != 0 ? zc : a->z != b->z ? (a->z > b->z ? 1 : -1)
			: a->height != b->height ? (a->height < b->height ? 1 : -1) : 0;
	if (zc != 0 && (xc == 0 || xc == zc) && (yc == 0 || yc == zc))
		return zc;
	if (xc == 0)
		return yc;
	if (yc == 0)
		return xc;
	return xc == yc ? xc : 0;
}

/* The chunks a mover's statics came from (near, and its fronts) still hold them. */
static int near_valid(const struct Mover *v)
{
	for (uint8_t i = 0; i < v->nslot; i++)
		if (chunk_gen[v->slots[i]] != v->gens[i])
			return 0;
	return 1;
}

/* The standing statics over a mover's box and MOVER_MARGIN round it, kept; near_ok 0 when there
 * are too many to keep (or too many chunks). */
static void find_near(struct Mover *v, const int16_t box[4])
{
	int16_t q[4] = {
		(int16_t) (box[0] - MOVER_MARGIN), (int16_t) (box[1] - MOVER_MARGIN),
		(int16_t) (box[2] + MOVER_MARGIN), (int16_t) (box[3] + MOVER_MARGIN),
	};

	e_stats.near_finds++;
	v->near_ok = 0;
	v->nnear = v->nslot = 0;
	memcpy(v->near_box, q, sizeof q);
	for (int cy = (q[1] - REACH_AFTER) >> 7; cy <= (q[3] + REACH_BEFORE) >> 7; cy++)
		for (int cx = (q[0] - REACH_AFTER) >> 7; cx <= (q[2] + REACH_BEFORE) >> 7; cx++) {
			if (cx < 0 || cy < 0 || cx >= 192 || cy >= 192)
				continue;
			struct Chunk *k = chunk_statics(cx, cy);
			uint8_t found[CHUNK_STATICS];
			int count = chunk_find(k, q, 0, found, CHUNK_STATICS);
			if (v->nslot == MOVER_SLOTS || v->nnear + count > MOVER_CANDS)
				return;
			v->slots[v->nslot] = (uint8_t) (k - chunks);
			v->gens[v->nslot++] = chunk_gen[k - chunks];
			for (int j = 0; j < count; j++)
				v->near[v->nnear++] = &k->statics[found[j]];
		}
	/* a chunk read in for a later one may have taken the slot of an earlier one */
	v->near_ok = (uint8_t) near_valid(v);
}

static void note_drawn(const struct ESurface *frame, const int16_t clip[4]);
static uint8_t ring_shown;      /* the last eb_view showed the ring itself */

/* A mover's fronts worked out anew (it moved, or a chunk they came from gave its slot up). */
static void find_fronts(struct Mover *v)
{
		uint32_t f0 = eb_clock();
		e_stats.front_misses++;
		const int16_t *b = box_of(v->tf & 0x3ff);
		int16_t px = (int16_t) (v->x * 8 + 7 - v->z * 4), py = (int16_t) (v->y * 8 + 7 - v->z * 4);
		int16_t box[4];
		if (v->tf & 0x8000) {
			box[0] = (int16_t) (px - b[2]); box[1] = (int16_t) (py - b[1]);
			box[2] = (int16_t) (px + b[3]); box[3] = (int16_t) (py + b[0]);
		} else {
			box[0] = (int16_t) (px - b[1]); box[1] = (int16_t) (py - b[2]);
			box[2] = (int16_t) (px + b[0]); box[3] = (int16_t) (py + b[3]);
		}
		const int16_t *q = box;
		const struct Static *cand[128];
		uint8_t ncand = 0;
		if (!v->near_ok || !near_valid(v) || box[0] < v->near_box[0] || box[1] < v->near_box[1]
			|| box[2] > v->near_box[2] || box[3] > v->near_box[3])
			find_near(v, box);
		if (v->near_ok) {
			/* those over the box itself, in the order the chunks would give them */
			for (uint8_t j = 0; j < v->nnear && ncand < 128; j++) {
				const int16_t *r = v->near[j]->r;
				if (r[0] <= q[2] && q[0] <= r[2] && r[1] <= q[3] && q[1] <= r[3]
					&& v->near[j]->z <= ceiling)
					cand[ncand++] = v->near[j];
			}
		} else {
			/* too many near it to keep: the statics over it, from the chunks whose objects
			 * can reach it */
			v->nslot = 0;
			for (int cy = (q[1] - REACH_AFTER) >> 7; cy <= (q[3] + REACH_BEFORE) >> 7; cy++)
				for (int cx = (q[0] - REACH_AFTER) >> 7; cx <= (q[2] + REACH_BEFORE) >> 7; cx++) {
					if (cx < 0 || cy < 0 || cx >= 192 || cy >= 192)
						continue;
					struct Chunk *k = chunk_statics(cx, cy);
					uint8_t found[CHUNK_STATICS];
					int count = chunk_find(k, q, 0, found, CHUNK_STATICS);
					if (v->nslot < MOVER_SLOTS) {
						v->slots[v->nslot] = (uint8_t) (k - chunks);
						v->gens[v->nslot++] = chunk_gen[k - chunks];
					}
					for (int j = 0; j < count && ncand < 128; j++)
						if (k->statics[found[j]].z <= ceiling)
							cand[ncand++] = &k->statics[found[j]];
				}
		}
		/* hidden under the occluders near it (those near enough to cover it), it is not drawn,
		 * nor its fronts; and of its fronts, those hidden as the ring has them are left out */
		struct Occ occ[OCCLUDERS];
		int nocc = 0;
		{
			const struct Static *const *from = v->near_ok ? v->near : cand;
			uint8_t nfrom = v->near_ok ? v->nnear : ncand;
			for (uint8_t j = 0; j < nfrom && nocc < OCCLUDERS; j++)
				if (from[j]->z <= ceiling && is_occluder(from[j]))
					occ_make(&occ[nocc++], from[j]);
		}
		v->hidden = (uint8_t) occ_hidden(occ, nocc, &v->s);
		if (v->hidden) {
			v->nfront = 0;
			v->cached = 1;
			e_stats.front_time += eb_clock() - f0;
			return;
		}
		/* in front of it, or of one found in front of it: each new one is tried against those
		 * left; then they are drawn each after those it is in front of */
		const struct Static *front[64];
		uint8_t nfront = 0, draw[64];
		e_stats.front_cands += ncand;
		for (int8_t against = -1; against < (int8_t) nfront; against++) {
			const struct Static *by = against < 0 ? &v->s : front[against];
			e_stats.front_compares += ncand;
			for (uint8_t j = 0; j < ncand && nfront < 64; j++)
				if (cand[j] != NULL && order_of(cand[j], by) > 0) {
					front[nfront++] = cand[j];
					cand[j] = NULL;
				}
		}
		if (nocc > 0) {
			uint8_t kept = 0;
			for (uint8_t f = 0; f < nfront; f++)
				if (!occ_hidden(occ, nocc, front[f]))
					front[kept++] = front[f];
			nfront = kept;
		}
		for (uint8_t f = 0; f < nfront; f++) {
			uint8_t at = f;
			while (at > 0 && order_of(front[f], front[draw[at - 1]]) < 0) {
				draw[at] = draw[at - 1];
				at--;
			}
			draw[at] = f;
		}
		v->nfront = nfront < MOVER_FRONTS ? nfront : MOVER_FRONTS;
		for (uint8_t f = 0; f < v->nfront; f++)
			v->fronts[f] = front[draw[f]];
		v->cached = 1;
		e_stats.front_time += eb_clock() - f0;
}

/* Each mover: where it is, and its fronts as they are there, their shapes read in (for a
 * backend that draws them from the shape table, eb_movers). Its picture: v->s.r, v->ok. */
static void ready_movers(int16_t vx, int16_t vy)
{
	for (uint8_t m = 0; m < nmovers; m++) {
		struct Mover *v = &movers[m];
		/* what is in front of it depends on where it stands and its shape, not on which frame it
		 * shows: the statics over the box of all its frames are found once it stands somewhere */
		int reshaped = ((v->s.tf ^ v->tf) & 0x83ff) != 0;
		if (v->s.x != v->x || v->s.y != v->y || v->s.z != v->z || reshaped)
			v->cached = 0;
		v->s.tf = v->tf;
		v->s.x = v->x;
		v->s.y = v->y;
		v->s.z = v->z;
		if (reshaped)
			set_footprint(&v->s);
		v->ok = v->z <= ceiling && picture_rect(v->tf, v->x, v->y, v->z, v->s.r);
		if (!v->ok || v->s.r[2] < vx || v->s.r[0] >= vx + E_VIEW_W || v->s.r[3] < vy
			|| v->s.r[1] >= vy + E_VIEW_H) {
			v->ok = 0;
			continue;
		}
		if (v->cached && !near_valid(v))
			v->cached = 0;
		if (!v->cached) {
			find_fronts(v);
			v->evictions = (uint16_t) (evictions - 1);
		}
	}
	/* the fronts' shapes, in; reading one in may put out another's, so until none goes */
	for (int round = 0; round < 4; round++) {
		uint16_t before = evictions;
		for (uint8_t m = 0; m < nmovers; m++) {
			struct Mover *v = &movers[m];
			if (!v->ok || v->evictions == evictions)
				continue;
			shape(v->tf & 0x3ff);
			for (uint8_t f = 0; f < v->nfront; f++)
				shape(v->fronts[f]->tf & 0x3ff);
			v->evictions = before;
		}
		if (evictions == before)
			break;
	}
}

/* A mover as glass (the original's invisible party, DrawFrameTranslated): its outline's pixels
 * what is under them through XFORM.TBL's second table; over a layer clear there, the ring's. */
static void draw_glass(struct ESurface *frame, const struct Static *s, int16_t ox, int16_t oy)
{
	const int16_t *f = frame_of(s->tf & 0x3ff, (uint16_t) shown_frame(s));
	int flipped = (s->tf & 0x8000) != 0;

	if (f == NULL || xforms == NULL)
		return;
	int16_t x = (int16_t) (s->x * 8 + 7 - s->z * 4 - ox), y = (int16_t) (s->y * 8 + 7 - s->z * 4 - oy);
	const uint32_t *runs = (const uint32_t *) (f + 4);
	eb_finish();
	for (uint32_t h; (h = *runs++) != 0;) {
		int across = E_RUN_ACROSS(h), along = E_RUN_ALONG(h), len = (int) E_RUN_LENGTH(h);
		int ax = flipped ? x + across : x + along, ay = flipped ? y + along : y + across;
		for (int i = 0; i < len; i++) {
			int px = flipped ? ax : ax + i, py = flipped ? ay + i : ay;
			if (px < 0 || px >= E_VIEW_W || py < 0 || py >= E_VIEW_H)
				continue;
			uint8_t *to = frame->pixels + (int32_t) py * frame->pitch + px, under = *to;
			if (under == 0 && ring_shown)
				under = ring.pixels[((oy + py) % RING_H) * RING_W + (ox + px) % RING_W];
			uint8_t b = xforms[256 + (under == E_BLACK ? 0 : under)];
			*to = b == 0 ? E_BLACK : b;
		}
		runs += h & E_RUN_FILL ? 1 : (len + 3) / 4;
	}
}

/* A mover tinted (the original's SetNpcTint: look 12-17 its XFORM.TBL table + 1, the flash,
 * poison, charm, curse, paralysis, protection): drawn as the original draws an NPC, translucent,
 * its tint's colours (NpcTintColors) what is under them through that table. */
static const uint8_t tint_colours[32] = {   /* (a bit a colour: 0x00, 0x0e, 0x1d, ... 0xe0, 0xdf) */
	0x01, 0x40, 0x00, 0x60, 0x00, 0x60, 0x00, 0x0c, 0x00, 0x02, 0x00, 0x01, 0x60, 0x00, 0x60, 0x00,
	0x60, 0x00, 0x18, 0x00, 0x08, 0x00, 0x06, 0x80, 0x01, 0x00, 0x03, 0x80, 0x01, 0x00, 0x00, 0x00,
};

static void draw_tinted(struct ESurface *frame, const struct Static *s, int16_t ox, int16_t oy, int table)
{
	const int16_t *f = frame_of(s->tf & 0x3ff, (uint16_t) shown_frame(s));
	int flipped = (s->tf & 0x8000) != 0;

	if (f == NULL || xforms == NULL)
		return;
	const uint8_t *t = xforms + (table - 1) * 256;
	int16_t x = (int16_t) (s->x * 8 + 7 - s->z * 4 - ox), y = (int16_t) (s->y * 8 + 7 - s->z * 4 - oy);
	const uint32_t *runs = (const uint32_t *) (f + 4);
	eb_finish();
	for (uint32_t h; (h = *runs++) != 0;) {
		int across = E_RUN_ACROSS(h), along = E_RUN_ALONG(h), len = (int) E_RUN_LENGTH(h);
		const uint8_t *px = (const uint8_t *) runs;
		int ax = flipped ? x + across : x + along, ay = flipped ? y + along : y + across;
		for (int i = 0; i < len; i++) {
			int qx = flipped ? ax : ax + i, qy = flipped ? ay + i : ay;
			if (qx < 0 || qx >= E_VIEW_W || qy < 0 || qy >= E_VIEW_H)
				continue;
			uint8_t c = h & E_RUN_FILL ? px[0] : px[i], *to = frame->pixels + (int32_t) qy * frame->pitch + qx, under = *to;
			if (tint_colours[c >> 3] >> (c & 7) & 1) {
				if (under == 0 && ring_shown)
					under = ring.pixels[((oy + qy) % RING_H) * RING_W + (ox + qx) % RING_W];
				uint8_t b = t[under == E_BLACK ? 0 : under];
				*to = b == 0 ? E_BLACK : b;
			} else
				*to = c >= 255 - XFORMS && c <= 254 ? blend(c, under) : c == 0 ? E_BLACK : c;
		}
		runs += h & E_RUN_FILL ? 1 : (len + 3) / 4;
	}
}

static void draw_movers(struct ESurface *frame, int16_t vx, int16_t vy)
{
	uint8_t sorted[E_MOVERS], n = 0;

	ready_movers(vx, vy);
	if (!ring_shown) {
		/* the backend's own way, from the shape table */
		static struct EMoverDraw list[E_MOVERS] __attribute__((aligned(8)));
		for (uint8_t m = 0; m < nmovers; m++) {
			int shown = movers[m].ok && !movers[m].hidden;
			list[m].s = shown && movers[m].look == 0 ? &movers[m].s : NULL;    /* (glass: after) */
			list[m].nfront = shown ? movers[m].nfront : 0;
			list[m].fronts = (const void *const *) movers[m].fronts;
		}
		if (eb_movers(frame, list, nmovers, vx, vy, (const void *const *) shape_at)) {
			/* the glass ones over them, each with the statics in front of it again */
			for (uint8_t m = 0; m < nmovers; m++) {
				struct Mover *v = &movers[m];
				if (!v->ok || v->hidden || (v->look != 1 && v->look < 12))
					continue;
				const int16_t *r = v->s.r;
				int16_t clip[4] = { (int16_t) (r[0] - vx), (int16_t) (r[1] - vy), (int16_t) (r[2] - vx), (int16_t) (r[3] - vy) };
				clip[0] = clip[0] < 0 ? 0 : clip[0];
				clip[1] = clip[1] < 0 ? 0 : clip[1];
				clip[2] = clip[2] > E_VIEW_W - 1 ? E_VIEW_W - 1 : clip[2];
				clip[3] = clip[3] > E_VIEW_H - 1 ? E_VIEW_H - 1 : clip[3];
				if (v->look == 1)
					draw_glass(frame, &v->s, vx, vy);
				else
					draw_tinted(frame, &v->s, vx, vy, v->look);
				for (uint8_t f = 0; f < v->nfront; f++)
					draw_static(frame, clip, v->fronts[f], vx, vy);
			}
			return;
		}
	}
	for (uint8_t m = 0; m < nmovers; m++) {
		struct Mover *v = &movers[m];
		if (!v->ok || v->look == 2 || v->hidden)
			continue;
		uint8_t k = n++;
		while (k > 0 && order_of(&v->s, &movers[sorted[k - 1]].s) < 0) {
			sorted[k] = sorted[k - 1];
			k--;
		}
		sorted[k] = m;
	}
	for (uint8_t i = 0; i < n; i++) {
		struct Mover *v = &movers[sorted[i]];
		const int16_t *r = v->s.r;
		int16_t clip[4] = {
			(int16_t) (r[0] - vx), (int16_t) (r[1] - vy), (int16_t) (r[2] - vx), (int16_t) (r[3] - vy),
		};
		static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };

		if (v->look == 1)
			draw_glass(frame, &v->s, vx, vy);
		else if (v->look >= 12)
			draw_tinted(frame, &v->s, vx, vy, v->look);
		else
			draw_static(frame, whole, &v->s, vx, vy);
		e_stats.drawn++;
		if (clip[0] < 0) clip[0] = 0;
		if (clip[1] < 0) clip[1] = 0;
		if (clip[2] > E_VIEW_W - 1) clip[2] = E_VIEW_W - 1;
		if (clip[3] > E_VIEW_H - 1) clip[3] = E_VIEW_H - 1;
		note_drawn(frame, clip);
		for (uint8_t f = 0; f < v->nfront; f++) {
			draw_static(frame, clip, v->fronts[f], vx, vy);
			e_stats.drawn++;
		}
	}
}

/* ---- the frame ---- */

int e_init(const char *prefix, uint8_t *memory, uint32_t size)
{
	uint8_t *tfa;
	int16_t f;

	snprintf(prefix_path, sizeof prefix_path, "%s", prefix);
	mem_next = memory;
	mem_end = memory + size;
	mem_sealed = 0;
	fonts.table = NULL;
	memset(&e_stats, 0, sizeof e_stats);
	if ((scratch = take(SCRATCH)) == NULL)
		return -1;

	if ((f = open_file("STATIC", "TFA.DAT")) < 0 || !read_at(f, 0, scratch, 3072 + 512))
		return -2;
	plat_file_close(f);
	imported = 0;
	if ((f = open_file("GAMEDAT", "NPC.DAT")) >= 0) {
		imported = 1;
		plat_file_close(f);
	}
	tfa = scratch;
	for (int i = 0; i < 1024; i++) {
		const uint8_t *t = tfa + i * 3;
		info[i].height = t[0] >> 5;
		info[i].cls = t[1] & 15;
		info[i].fx = t[2] & 7;
		info[i].fy = (t[2] >> 3) & 7;
		info[i].flags = (uint8_t) ((t[0] & 4 ? INFO_ANIMATED : 0) | (t[2] & 0x80 ? INFO_TRANSLUCENT : 0)
			| (t[0] & 8 ? INFO_SOLID : 0) | (t[1] & 0x20 ? INFO_DOOR : 0) | (t[2] & 0x40 ? INFO_LIGHT : 0)
			| (t[0] & 16 ? INFO_WATER : 0) | (t[1] & 0x40 ? INFO_BARGE : 0) | (t[0] & 2 ? INFO_STRANGE : 0));
		info[i].anim = (uint8_t) (tfa[3072 + (i >> 1)] >> (i & 1 ? 4 : 0) & 15);
		/* (the fish have no height in the original's table, and so never hatch: fishing
		 * catches nothing. One level, as the Nitpicker's Delight patch gives them.) */
		if (i == 509 && info[i].cls == 12 && info[i].height == 0)
			info[i].height = 1;
		unseen[i >> 3] = (uint8_t) ((unseen[i >> 3] & ~(1 << (i & 7))) | (t[1] & 0x80 ? 1 << (i & 7) : 0));
	}

	/* (without it, nothing hidden) */
	if ((f = open_file("STATIC", "OCCLUDE.DAT")) >= 0) {
		if ((occluders = take(128)) != NULL && !read_at(f, 0, occluders, 128))
			occluders = NULL;
		plat_file_close(f);
	}

	palettes.table = NULL;
	if (flex_open(&palettes, "STATIC", "PALETTES.FLX") < 0 || !read_at(palettes.f, palettes.table[0], palette, 768))
		return -3;
	memcpy(palette + E_BLACK * 3, palette, 3);
	memcpy(cycled, palette, sizeof cycled);
	plat_file_close(palettes.f);

	if ((map = take(192 * 192 * 2)) == NULL || (f = open_file("STATIC", "U7MAP")) < 0)
		return -4;
	for (int r = 0; r < 144; r++) {
		if (!read_at(f, r * 512u, scratch, 512))
			return -4;
		int rx = r % 12, ry = r / 12;
		for (int c = 0; c < 256; c++)
			map[(ry * 16 + c / 16) * 192 + rx * 16 + c % 16] = rd16(scratch + c * 2);
	}
	plat_file_close(f);

	if ((chunk_file = open_file("STATIC", "U7CHUNKS")) < 0)
		return -5;
	chunk_data = open_file("ENGINE", "CHUNKS.DAT");
	if (chunk_data >= 0) {
		char title[sizeof E_CHUNKS_TITLE];
		if (!read_at(chunk_data, 0, title, sizeof title - 1)
			|| memcmp(title, E_CHUNKS_TITLE, sizeof title - 1) != 0) {
			plat_file_close(chunk_data);
			chunk_data = -1;
		}
	}
	/* the dataset's shapes if there are any (engine.h), else the original's, converted as read */
	converted = 0;
	if (flex_open(&shapes, "ENGINE", "SHAPES.FLX") == 0) {
		char title[sizeof E_SHAPES_TITLE];
		if (read_at(shapes.f, 0, title, sizeof title - 1)
			&& memcmp(title, E_SHAPES_TITLE, sizeof title - 1) == 0)
			converted = 1;
		else
			plat_file_close(shapes.f);
	}
	if (!converted) {
		if (flex_open(&shapes, "STATIC", "SHAPES.VGA") < 0)
			return -6;
		/* room to read the largest object shape in before converting it */
		raw_shape_size = 0;
		for (uint16_t t = TILE_TYPES; t < shapes.count; t++)
			if (shapes.table[t * 2 + 1] > raw_shape_size)
				raw_shape_size = shapes.table[t * 2 + 1];
		if ((raw_shape = take(raw_shape_size)) == NULL)
			return -7;
	}

	for (int i = 0; i < REGION_SLOTS; i++) {
		regions[i].id = -1;
		if ((regions[i].items = take(REGION_ITEMS * sizeof(struct Item))) == NULL)
			return -7;
	}
	if ((shape_box = take(1024 * sizeof *shape_box)) == NULL || (shape_boxed = take(1024)) == NULL)
		return -7;
	memset(shape_boxed, 0, 1024);
	if ((chunks = take(CHUNK_SLOTS * sizeof *chunks)) == NULL
		|| (chunk_slot = take(192 * 192)) == NULL)
		return -7;
	memset(chunk_slot, 0, 192 * 192);
	for (int i = 0; i < CHUNK_SLOTS; i++) {
		chunks[i].cx = chunks[i].cy = -1000;
		if ((chunks[i].statics = take(CHUNK_STATICS * sizeof(struct Static))) == NULL
			|| (chunks[i].bin_list = take(CHUNK_BIN_ENTRIES)) == NULL
			|| (chunks[i].solid_at = take(256 * 2)) == NULL
			|| (chunks[i].door_at = take(256 * 2)) == NULL
			|| (chunks[i].mover_at = take(256 * 2)) == NULL)
			return -7;
	}
	ring.pitch = ring.w = RING_W;
	ring.h = RING_H;
	if ((ring.pixels = take(RING_W * RING_H)) == NULL || (ring.rows = take(RING_H * 4)) == NULL)
		return -7;
	e_surface_rows(&ring);
	for (int i = 0; i < RING_AX * RING_AY; i++) {
		ring_ax[i] = ring_ay[i] = -1;
		ring_stale[i] = 0;
	}
	if ((loc = take((AREA_OBJECTS + 1) * sizeof *loc)) == NULL
		|| (loc_pairs = take(AREA_EDGES * 4)) == NULL || (loc_preds = take(AREA_EDGES * 2)) == NULL
		|| (loc_order = take(AREA_OBJECTS * 2)) == NULL)
		return -7;
	/* (the area's pairs are found after its occlusion is done with: the mask uses their room) */
	if (occluders != NULL && AREA_EDGES * 4 >= MASK_SIDE * MASK_SIDE)
		occ_mask = (uint8_t *) loc_pairs;
	for (int i = 0; i < E_MOVERS; i++)
		if ((movers[i].near = take(MOVER_CANDS * sizeof *movers[i].near)) == NULL)
			return -7;
	open_sounds();
	open_xforms();
	open_music();
	open_text();
	open_faces();
	open_gumps();
	open_sprites();
	drops_room();
	{
		/* the usecode's rooms, when there is usecode to run */
		int16_t f = open_file("STATIC", "USECODE");
		if (f >= 0) {
			plat_file_close(f);
			void *c = take(E_UC_CODE), *h = take(E_UC_HEAP);
			if (c != NULL && h != NULL)
				e_uc_memory(c, h);
		}
	}
	e_combat_memory(take(E_COMBAT_ROOM), E_COMBAT_ROOM);
	eggs = take(E_EGGS * sizeof *eggs);
	eggs_gone = take(EGGS_GONE * sizeof *eggs_gone);
	neggs_gone = eggs_gone_next = 0;
	neggs = 0;
	/* (the animated statics' kept parts: without the room, drawn the long way each time) */
	anim_items = take(ANIM_ITEMS * 2);
	anim_kept = anim_items != NULL ? take(ANIM_KEPTS * sizeof *anim_kept) : NULL;
#ifdef E_CHECK_PARTS
	if (getenv("U7_PARTS") != NULL && !strcmp(getenv("U7_PARTS"), "old"))
		anim_kept = NULL;
#endif
	if (anim_kept != NULL)
		memset(anim_kept, 0, ANIM_KEPTS * sizeof *anim_kept);
	/* (the doors' parts noted: without the room, or the dataset, none are, and a door's areas are
	 * built anew each time it is turned) */
	door_words = chunk_data >= 0 ? take(DOOR_WORDS * 2) : NULL;
#if defined E_DOORS_STALE || defined E_DOORS_OLD
	/* (a measurement: what the parts noted save: none noted, the same room taken; with
	 * E_DOORS_OLD, the doors the long way besides) */
	door_words = NULL;
#endif
	door_used = 0;
	doors_due = 0;
	memset(door_block, 0, sizeof door_block);
	/* (the plans ahead of the view: without the room, every area built all at once) */
	plans = take(PLANS * sizeof *plans);
#ifdef E_CHECK_PARTS
	if (getenv("U7_PLANS") != NULL && !strcmp(getenv("U7_PLANS"), "off"))
		plans = NULL;
#endif
#ifdef E_CHECK_PARTS
	/* (U7_DOORS=stale: no door's part noted, its areas built anew; =old: the long way besides) */
	if (getenv("U7_DOORS") != NULL && (!strcmp(getenv("U7_DOORS"), "stale") || !strcmp(getenv("U7_DOORS"), "old")))
		door_words = NULL;
#ifndef E_DOORS_OLD
	doors_old = getenv("U7_DOORS") != NULL && !strcmp(getenv("U7_DOORS"), "old");
#endif
#endif
	for (int i = 0; plans != NULL && i < PLANS; i++)
		plans[i].ax = -1;
	planning.stage = 0;
	anim_items_used = 0;
	pool = pool_next = pool_pinned = mem_next;
	pool_end = mem_end;
	mem_sealed = 1;
	if (pool_end - pool < 240 * 1024)
		return -8;
	return 0;
}

/* ---- saving: the save file, and the kept items ---- */

static int16_t save_file = -1;
static int save_writing, save_ok;

int e_save_open(const char *name, int writing)
{
	char path[260];

	snprintf(path, sizeof path, "%sENGINE/%s", prefix_path, name);
	save_file = plat_file_open(path, writing ? PLAT_WRITE : 0);
	save_writing = writing;
	save_ok = save_file >= 0;
	return save_ok;
}

int e_save_io(void *data, uint32_t n)
{
	if (!save_ok || n == 0)
		return save_ok;
	int32_t done = save_writing ? plat_file_write(save_file, data, (int32_t) n)
		: plat_file_read(save_file, data, (int32_t) n);
	save_ok = done == (int32_t) n;
	return save_ok;
}

int e_save_seek(uint32_t at)
{
	save_ok = save_ok && plat_file_seek(save_file, (int32_t) at, 0) == (int32_t) at;
	return save_ok;
}

int32_t e_save_length(void)
{
	return save_file >= 0 ? plat_file_length(save_file) : -1;
}

int e_save_close(void)
{
	if (save_file >= 0)
		plat_file_close(save_file);
	save_file = -1;
	return save_ok;
}

int e_kept_section(int k, struct ESection *s)
{
	if (k != 0)
		return 0;
	memcpy(s->tag, "KEPT", 4);
	s->size = sizeof doors[0];
	s->count = (uint32_t) ndoors;
	s->most = MOST_DOORS;
	s->data = doors;
	return 1;
}

void e_kept_loaded(void)
{
	ndoors = (int) e_save_count("KEPT");
}

/* Everything read from the world's files given up (they are read again, the kept items as they
 * now are): regions, chunks, the ring's areas, the movers' statics. */
void e_world_flush(void)
{
	for (int i = 0; i < REGION_SLOTS; i++)
		regions[i].id = -1;
	neggs = 0;                  /* (read again with their regions) */
	neggs_owed = 0;
	for (int i = 0; i < CHUNK_SLOTS; i++) {
		if (chunks[i].cx >= 0 && chunks[i].cy >= 0 && chunks[i].cx < 192 && chunks[i].cy < 192)
			chunk_slot[chunks[i].cy * 192 + chunks[i].cx] = 0;
		chunks[i].cx = chunks[i].cy = -1000;
		chunks[i].built = 0;
		chunks[i].grid_ok = 0;
		chunk_gen[i]++;
	}
	for (int a = 0; a < RING_AX * RING_AY; a++) {
		ring_ax[a] = ring_ay[a] = -1;
		ring_stale[a] = 0;
		door_block[a].n = 0;
	}
	door_used = 0;
	doors_due = 0;
	for (int i = 0; plans != NULL && i < PLANS; i++)
		plans[i].ax = -1;
	planning.stage = 0;
	for (uint8_t m = 0; m < nmovers; m++) {
		movers[m].cached = 0;
		movers[m].near_ok = 0;
	}
	movers_dirty = 1;
}

uint32_t e_pool_size(void)
{
	return (uint32_t) (pool_end - pool);
}

void e_surface_rows(struct ESurface *s)
{
	for (uint16_t i = 0; i < s->h; i++) {
		uint32_t a = (uint32_t) i * s->pitch;
		s->rows[i * 4] = (uint8_t) a;
		s->rows[i * 4 + 1] = (uint8_t) (a >> 8);
		s->rows[i * 4 + 2] = (uint8_t) (a >> 16);
		s->rows[i * 4 + 3] = (uint8_t) (a >> 24);
	}
}

const uint32_t *e_frame_runs(uint16_t type, uint16_t frame)
{
	const int16_t *f = frame_of(type, frame);

	return f != NULL ? (const uint32_t *) (f + 4) : NULL;
}

/* The original's palette cycling (its Palette::cycle, every quarter second of game time): six
 * ranges of colours (water, lava, fire's glow) each turned on by one; the palette shown is the
 * world's with them turned (cycled). */
static const uint8_t cycle_range[6][2] = { { 224, 231 }, { 232, 239 }, { 240, 243 }, { 244, 247 },
	{ 248, 251 }, { 252, 254 } };
static uint32_t cycle_turn;

const uint8_t *e_palette(void)
{
	return cycled;
}

static void cycle_apply(void);
static uint8_t lightning, flash_shown, hurt_left, storm_day;     /* (the flashes: below) */
static void pal_tint(int lo, int hi);

const uint8_t *e_palette_cycle(void)
{
	cycle_turn++;
	cycle_apply();
	if (hurt_left)
		for (int k = 0; k < 6; k++)
			pal_tint(cycle_range[k][0], cycle_range[k][1]);
	return cycled;
}

static void cycle_apply(void)
{
	for (int k = 0; k < 6; k++) {
		int lo = cycle_range[k][0], len = cycle_range[k][1] - lo + 1;
		/* (each colour shows the one before it: the original's order turned right; the first's
		 * place found once for the range, not by two divisions for each colour) */
		int from = (len - (int) ((uint32_t) cycle_turn % (uint32_t) len)) % len;
		for (int j = 0; j < len; j++) {
			const uint8_t *in = palette + (lo + from) * 3;
			uint8_t *out = cycled + (lo + j) * 3;
			out[0] = in[0];
			out[1] = in[1];
			out[2] = in[2];
			if (++from == len)
				from = 0;
		}
	}
}

/* ---- the light (the original's ScreenPalette, its palettes from PALETTES.FLX): by day the day's
 * palette (0), or overcast (4) or fog (5) by the weather; dusk (1) at 5 and 20 o'clock, night (2)
 * from 21 to 4; each crept to over sixty minutes of the game's (the weather's over ten steps,
 * every two ticks). In the dark (night, or under a mountain: a dungeon, always) a Light spell's
 * palette (6), else the light about (lit things in view and in hands: a candle's, 7, under 7;
 * one light's, 11, under 20; many lights', 12), else night's; those put at once, and the time's
 * put back at once when they end. ---- */

static uint8_t pal_from[768], pal_to[768];
static uint8_t in_dungeon;      /* (the avatar's, from the last tick) */

static int pal_shown = -1;      /* the palette it is at, or creeping to (-1: none yet) */
static int16_t pal_steps, pal_left;
static uint8_t pal_by_minute, pal_was_now, pal_tick;
static int pal_minute = -1;
static uint32_t pal_changed;

static int pal_read(int n, uint8_t *out)
{
	int ok = flex_again(&palettes, "STATIC", "PALETTES.FLX") >= 0 && (uint32_t) n < palettes.count
		&& read_at(palettes.f, palettes.table[n * 2], out, 768);

	if (palettes.f >= 0)
		plat_file_close(palettes.f);
	return ok;
}

static void pal_refresh(void)
{
	memcpy(palette + E_BLACK * 3, palette, 3);
	memcpy(cycled, palette, sizeof cycled);
	cycle_apply();
	if (hurt_left)
		pal_tint(0, 255);
	pal_changed++;
}

static void pal_set(int n)
{
	if ((n == pal_shown && pal_left == 0) || !pal_read(n, palette))
		return;
	pal_shown = n;
	pal_left = 0;
	pal_refresh();
}

static void pal_creep(int n, int steps, int by_minute)
{
	if (n == pal_shown)
		return;
	memcpy(pal_from, palette, sizeof pal_from);
	if (!pal_read(n, pal_to))
		return;
	pal_shown = n;
	pal_steps = pal_left = (int16_t) steps;
	pal_by_minute = (uint8_t) by_minute;
}

static void pal_step(void)
{
	if (pal_left == 0)
		return;
	int k = pal_steps - --pal_left;
#if defined __mc68000__ && !defined E_C_PAL
	/* (the same colours: the difference times k is within 16 bits (255 by 60 steps at the most),
	 * so a muls.w and a divs.w, which rounds toward zero as C does; 768 calls of libgcc's each
	 * were a hundredth of the Jaguar's 68000 on a walk under changing weather) */
	for (int i = 0; i < 768; i++) {
		int32_t v = (int16_t) (pal_to[i] - pal_from[i]);
		__asm__ ("muls.w %1,%0" : "+d" (v) : "d" ((int16_t) k));
		__asm__ ("divs.w %1,%0" : "+d" (v) : "d" ((int16_t) pal_steps));
		palette[i] = (uint8_t) (pal_from[i] + (int16_t) v);
	}
#else
	for (int i = 0; i < 768; i++)
		palette[i] = (uint8_t) (pal_from[i] + (pal_to[i] - pal_from[i]) * k / pal_steps);
#endif
	pal_refresh();
}

static uint8_t light_invisible;

void e_light_invisible(int on)
{
	light_invisible = (uint8_t) on;
}

void e_light_tick(int minutes, int weather, int dungeon, int light, int spell)
{
	int hour = minutes / 60 % 24, minute = minutes % 60, night = hour > 20 || hour < 5;
	int dark = night || dungeon, want, now = 1;

	if (light_invisible)
		want = 3;               /* (the invisible avatar's, over all, at once) */
	else if (spell && dark)
		want = 6;
	else if (light > 0 && dark)
		want = light < 7 ? 7 : light < 20 ? 11 : 12;
	else if (dungeon)
		want = 2;
	else {
		now = 0;
		want = night ? 2 : hour == 5 || hour == 20 ? 1 : weather == 1 || weather == 2 || weather == 5 ? 4
			: weather == 4 ? 5 : 0;
	}
	if (now || pal_was_now || pal_shown < 0)
		pal_set(want);          /* (lights, and their end, at once; the first too) */
	else if (want != pal_shown) {
		int weathery = want == 4 || want == 5 || pal_shown == 4 || pal_shown == 5;
		pal_creep(want, weathery ? 10 : 60, !weathery);
	}
	pal_was_now = (uint8_t) now;
	in_dungeon = (uint8_t) dungeon;
	storm_day = (uint8_t) (!dungeon && !night && weather == 2);
	if (pal_by_minute ? minute != pal_minute : (++pal_tick & 1) == 0)
		pal_step();
	pal_minute = minute;
}

/* The flashes, a tick on with the sprites (the original's fades): lightning's palette (10) shown
 * a tick, then the time's a tick, one to three times, with thunder each time (by day in rain, a
 * chance of 3 in 99 a tick, or Lightning's); when the avatar is hurt badly, every colour red, then
 * stepped back 12 a tick five ticks (the original's 6-bit colours). */
static uint8_t towards(int from, int to, int by)
{
	return (uint8_t) (from < to ? (from + by < to ? from + by : to) : (from - by > to ? from - by : to));
}

static void pal_tint(int lo, int hi)
{
	int by = 12 * (6 - hurt_left);

	for (int i = lo * 3; i <= hi * 3 + 2 && i < 768; i += 3) {
		cycled[i] = towards(63, palette[i], by);
		cycled[i + 1] = towards(0, palette[i + 1], by);
		cycled[i + 2] = towards(0, palette[i + 2], by);
	}
}

void e_flash_lightning(void)
{
	if (!lightning && !hurt_left)
		lightning = (uint8_t) (rnd(3) + 1);
}

void e_flash_damage(void)
{
	if (!lightning && !hurt_left) {
		hurt_left = 6;
		pal_refresh();
	}
}

static void flashes_tick(void)
{
	if (hurt_left) {
		hurt_left--;
		pal_refresh();
		return;
	}
	if (!lightning && storm_day && rnd(99) < 3)
		lightning = (uint8_t) (rnd(3) + 1);
	if (flash_shown) {
		flash_shown = 0;
		pal_refresh();          /* (the time's palette back) */
	} else if (lightning) {
		lightning--;
		if (pal_read(10, cycled)) {
			flash_shown = 1;
			pal_changed++;
		}
		e_sound(62, movers[listener].x, movers[listener].y);    /* (thunder) */
	}
}

void e_light_reset(void)
{
	pal_shown = -1;             /* (the next tick puts the palette for the time at once) */
	pal_left = 0;
	lightning = flash_shown = hurt_left = 0;
}

uint32_t e_palette_changes(void)
{
	return pal_changed;
}

/* (the original's GetLightStrength: lit light sources by frame, the firepit by its) */
static const uint8_t light_source[32] = {
	1, 1, 2, 5, 5, 5, 1, 2, 2, 2, 5, 5, 2, 1, 1, 1, 1, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
};

int e_shape_light(int type)
{
	return type >= 0 && type < 1024 && (info[type].flags & INFO_LIGHT);
}

int e_light_of(uint16_t tf, int16_t x, int16_t y, int16_t ax, int16_t ay)
{
	int type = tf & 0x3ff, frame = tf >> 10 & 31, strength = 1;
	int dx = x - ax, dy = y - ay, value;

	if (type == 338)
		strength = light_source[frame];
	else if (type == 739)
		strength = frame * 2;
	else if (type == 179)
		strength = frame ? 5 : 0;
	else if (type == 198)
		strength = 3;
	else if (type == 701 || type == 782 || type == 553 || type == 551)
		strength = 5;
	else if (type == 526 || type == 825)
		strength = 7;
	value = 75 - ((dy < 0 ? -dy : dy) * 3 + (dx < 0 ? -dx : dx) * 2);
	return value > 0 ? strength * value : 0;
}

int e_light_about(int16_t ax, int16_t ay)
{
	/* the lit things the view shows (below its ceiling), each by its strength and nearness */
	int16_t x0, y0;
	e_view_corner(&x0, &y0);
	int16_t x1 = (int16_t) (x0 + E_VIEW_CELLS_X + 3), y1 = (int16_t) (y0 + E_VIEW_CELLS_Y + 3);
	int total = 0;

	for (int cy = y0 >> 4; cy <= y1 >> 4 && cy < 192; cy++)
		for (int cx = x0 >> 4; cx <= x1 >> 4 && cx < 192; cx++) {
			if (cx < 0 || cy < 0)
				continue;
			const struct Chunk *k = chunk_statics(cx, cy);
			for (uint16_t j = 0; j < k->nstatic; j++) {
				const struct Static *st = &k->statics[j];
				if ((info[st->tf & 0x3ff].flags & INFO_LIGHT) && st->x >= x0 && st->x <= x1 && st->y >= y0
					&& st->y <= y1 && st->z < ceiling)
					total += e_light_of(st->tf, st->x, st->y, ax, ay);
			}
		}
	return total;
}

int e_dungeon(int16_t x, int16_t y, uint8_t z, int height)
{
	/* (the original's IsUnderMountain: under a roof, a mountain's top over it in its chunk) */
	if (ceiling == 15 || x < 0 || y < 0)
		return 0;
	const struct Chunk *k = chunk_statics(x >> 4, y >> 4);
	for (uint16_t j = 0; j < k->nstatic; j++) {
		const struct Static *st = &k->statics[j];
		int type = st->tf & 0x3ff;
		if ((type == 969 || type == 983 || type == 180 || type == 182 || type == 183 || type == 324)
			&& st->x >= x && st->x - st->fx <= x && st->y >= y && st->y - st->fy <= y && st->z >= z + height)
			return 1;
	}
	return 0;
}

static int16_t view_x, view_y, last_x, last_y;
static int8_t heading_x, heading_y; /* the way the view last moved, per axis */

static uint8_t view_set;        /* (a view given: jumps from it read the world again) */
void e_set_view(int16_t x, int16_t y)
{
	/* the view kept in the world (as e_view_turn keeps the eye's): the one it follows within
	 * half a view of the map's edge (a ship: the sea reaches all four) is then off its middle.
	 * A view begun before cell 0 had area -1, whose place in the ring is before the ring's
	 * tables (in_ring, draw_area) */
	x = (int16_t) (x < 0 ? 0 : x > E_WORLD_CELLS - E_VIEW_CELLS_X ? E_WORLD_CELLS - E_VIEW_CELLS_X : x);
	y = (int16_t) (y < 0 ? 0 : y > E_WORLD_CELLS - E_VIEW_CELLS_Y ? E_WORLD_CELLS - E_VIEW_CELLS_Y : y);
	/* a jump (the party sent somewhere, a game loaded): what was read of the world given up
	 * and read again there, as a load does (the ring, the chunks and regions it had) */
	if ((x > view_x + 16 || x < view_x - 16 || y > view_y + 16 || y < view_y - 16) && view_set)
		e_world_flush();
	view_x = x;
	view_y = y;
	view_set = 1;
}

void e_shape_footprint(uint16_t tf, int *fx, int *fy)
{
	const struct Info *in = &info[tf & 0x3ff];

	*fx = tf & 0x8000 ? in->fy : in->fx;
	*fy = tf & 0x8000 ? in->fx : in->fy;
}

int e_shape_height(int type)
{
	return type >= 0 && type < 1024 ? info[type].height : 0;
}

void e_view_corner(int16_t *x, int16_t *y)
{
	*x = view_x;
	*y = view_y;
}

void e_near_window(int16_t *x0, int16_t *y0, int16_t *x1, int16_t *y1)
{
	/* the chunks under the view and one round them: those the chunk slots keep */
	*x0 = (int16_t) (((view_x >> 4) - 1) * 16);
	*y0 = (int16_t) (((view_y >> 4) - 1) * 16);
	*x1 = (int16_t) ((((view_x + E_VIEW_W / 8 - 1) >> 4) + 2) * 16 - 1);
	*y1 = (int16_t) ((((view_y + E_VIEW_H / 8 - 1) >> 4) + 2) * 16 - 1);
}

/* The next area ahead of the view not yet in the ring, if the ring has room for it beside what
 * the view covers: 1 and its place when there is one. */
void e_copy_view(struct ESurface *frame, const struct ESurface *r, int16_t tx, int16_t ty)
{
	int16_t w = (int16_t) (RING_W - tx < E_VIEW_W ? RING_W - tx : E_VIEW_W);
	int16_t h = (int16_t) (RING_H - ty < E_VIEW_H ? RING_H - ty : E_VIEW_H);

	eb_copy(frame, 0, 0, r, tx, ty, w, h);
	if (w < E_VIEW_W)
		eb_copy(frame, w, 0, r, 0, ty, (int16_t) (E_VIEW_W - w), h);
	if (h < E_VIEW_H) {
		eb_copy(frame, 0, h, r, tx, 0, w, (int16_t) (E_VIEW_H - h));
		if (w < E_VIEW_W)
			eb_copy(frame, w, h, r, 0, 0, (int16_t) (E_VIEW_W - w), (int16_t) (E_VIEW_H - h));
	}
}

/* Where the movers were drawn in each frame (a layer, shown over the ring), to be cleared before
 * it is drawn in again; a few frames' worth (the backend's buffers). */
#define DRAWN_FRAMES 4
static struct Drawn {
	const uint8_t *pixels;
	uint8_t n;
	int16_t r[E_MOVERS][4];
} drawn[DRAWN_FRAMES];

static struct Drawn *drawn_of(const struct ESurface *frame)
{
	struct Drawn *free_one = NULL;

	for (int i = 0; i < DRAWN_FRAMES; i++) {
		if (drawn[i].pixels == frame->pixels)
			return &drawn[i];
		if (drawn[i].pixels == NULL && free_one == NULL)
			free_one = &drawn[i];
	}
	if (free_one != NULL)
		free_one->pixels = frame->pixels;
	return free_one;
}

static void clear_drawn(struct ESurface *frame)
{
	struct Drawn *d = drawn_of(frame);

	if (d == NULL)
		return;
	for (uint8_t i = 0; i < d->n; i++) {
		int16_t x0 = (int16_t) (d->r[i][0] & ~7), x1 = (int16_t) ((d->r[i][2] + 8) & ~7);
		eb_clear(frame, x0, d->r[i][1], (int16_t) (x1 - x0), (int16_t) (d->r[i][3] - d->r[i][1] + 1));
	}
	d->n = 0;
}

void e_note_drawn(int on)
{
	drawn_noted = on;
}

int e_drawn_rects(const struct ESurface *frame, const int16_t (**r)[4])
{
	for (int i = 0; i < DRAWN_FRAMES; i++)
		if (drawn[i].pixels == frame->pixels) {
			*r = (const int16_t (*)[4]) drawn[i].r;
			return drawn[i].n;
		}
	return 0;
}

/* A mover's picture drawn in frame, clipped to it: to be cleared next time. */
static void note_drawn(const struct ESurface *frame, const int16_t clip[4])
{
	struct Drawn *d = drawn_of(frame);

	if (d == NULL)
		return;
	if (d->n < E_MOVERS)
		memcpy(d->r[d->n++], clip, sizeof d->r[0]);
	else {
		/* (no room: the last grown over it, so nothing drawn is left behind) */
		int16_t *r = d->r[E_MOVERS - 1];
		r[0] = clip[0] < r[0] ? clip[0] : r[0];
		r[1] = clip[1] < r[1] ? clip[1] : r[1];
		r[2] = clip[2] > r[2] ? clip[2] : r[2];
		r[3] = clip[3] > r[3] ? clip[3] : r[3];
	}
}

/* The next area ahead of the view, the way it last moved, that the ring has room for. The area
 * left behind is only given up a little way past: RING_TRAIL pixels when the backend shows the
 * ring itself (eb_view gave 0: it may still be on the screen for a frame or two), RING_BACK when
 * the frame is a copy. With none, an avatar a step or two from an area's edge that turned back
 * (or went to and fro, held up) had the area given up for the one ahead and then built again at
 * once, over and over: 34 areas built at once in a minute by a bench in Trinsic, none with 32. */
#define RING_TRAIL 16
#ifndef RING_BACK
#define RING_BACK 32
#endif
#define PLAN_LATELY 32
static uint8_t moved_x_ago = 255, moved_y_ago = 255;    /* frames since the view moved, per axis */

/* The side of the view to keep a column (or row) beside it on, along one axis: the way it moves,
 * if it moved that way a little while ago; else the side it is nearer to (lo, hi: pixels from
 * the view's edges to the areas beyond them). Only the way it moved, as it was, the column the
 * ring had room for stayed behind the view when the avatar turned off a street, and the areas
 * met round the corner were all built at once: half a second, at most corners of a walk through
 * Trinsic (ENGINE_DEMO_ROUTE). E_AHEAD_ONLY: as it was (to compare). */
static int beside(uint8_t moved_ago, int8_t heading, int lo, int hi)
{
#ifdef E_AHEAD_ONLY
	(void) moved_ago;
	(void) lo;
	(void) hi;
	return heading;
#else
	if (heading != 0 && moved_ago < PLAN_LATELY)
		return heading;
	return hi <= lo ? 1 : -1;
#endif
}

static int next_ahead(int16_t vx, int16_t vy, int ax0, int ay0, int ax1, int ay1, int *ax, int *ay)
{
	int trail = ring_shown ? RING_TRAIL : RING_BACK;
	int wx = beside(moved_x_ago, heading_x, vx - ax0 * 128, (ax1 + 1) * 128 - (vx + E_VIEW_W));
	int wy = beside(moved_y_ago, heading_y, vy - ay0 * 128, (ay1 + 1) * 128 - (vy + E_VIEW_H));
	int tx0 = wx > 0 ? (vx - trail) >> 7 : ax0;
	int tx1 = wx < 0 ? (vx + E_VIEW_W - 1 + trail) >> 7 : ax1;
	int ty0 = wy > 0 ? (vy - trail) >> 7 : ay0;
	int ty1 = wy < 0 ? (vy + E_VIEW_H - 1 + trail) >> 7 : ay1;

	/* (the axis it moved along last first) */
	for (int pass = 0; pass < 2; pass++)
		if ((pass == 0) == (moved_x_ago <= moved_y_ago)) {
			if (wx != 0 && tx1 - tx0 + 1 < RING_AX) {
				int col = wx > 0 ? ax1 + 1 : ax0 - 1;
				for (int y = ay0; y <= ay1; y++)
					if (col >= 0 && col < 192 && !in_ring(col, y)) {
						*ax = col;
						*ay = y;
						return 1;
					}
			}
		} else if (wy != 0 && ty1 - ty0 + 1 < RING_AY) {
			int row = wy > 0 ? ay1 + 1 : ay0 - 1;
			for (int x = ax0; x <= ax1; x++)
				if (row >= 0 && row < 192 && !in_ring(x, row)) {
					*ax = x;
					*ay = row;
					return 1;
				}
		}
	return 0;
}

/* The area to plan next: ahead of the view the way it moves, not in the ring and with no plan.
 * The column ahead for the rows the view is over, the row ahead for its columns; the axis it
 * moved along last first, the other only if it moved that way a little while ago (each area
 * planned brings three chunks more into the store, which holds the view's and one line ahead). */
#ifndef PLAN_PAIRS
#define PLAN_PAIRS 4000         /* pairs tested a step: about two blanks of the Jaguar's 68000 */
#endif

static int plan_wanted(int ax, int ay)
{
	return ax >= 0 && ay >= 0 && ax < 192 && ay < 192 && !in_ring(ax, ay) && plan_of(ax, ay) == NULL;
}

static int plan_next(int ax0, int ay0, int ax1, int ay1, int *ax, int *ay)
{
#ifndef E_AHEAD_ONLY
	/* (none ahead, with two places free: the side beside the view on an axis it is not moving
	 * along, as next_ahead keeps one; the places left for the areas ahead) */
	int vx = view_x * 8, vy = view_y * 8, nfree = 0;
	for (int i = 0; i < PLANS; i++)
		nfree += plans[i].ax < 0;
#endif
	for (int pass = 0; pass < 2; pass++)
		if ((pass == 0) == (moved_x_ago <= moved_y_ago)) {
			int col = heading_x > 0 ? ax1 + 1 : ax0 - 1;
			for (int y = ay0; heading_x != 0 && moved_x_ago < PLAN_LATELY && y <= ay1; y++)
				if (plan_wanted(col, y)) {
					*ax = col;
					*ay = y;
					return 1;
				}
		} else {
			int row = heading_y > 0 ? ay1 + 1 : ay0 - 1;
			for (int x = ax0; heading_y != 0 && moved_y_ago < PLAN_LATELY && x <= ax1; x++)
				if (plan_wanted(x, row)) {
					*ax = x;
					*ay = row;
					return 1;
				}
		}
#ifndef E_AHEAD_ONLY
	if (nfree >= 2) {
		if (heading_x == 0 || moved_x_ago >= PLAN_LATELY) {
			int col = beside(255, 0, vx - ax0 * 128, (ax1 + 1) * 128 - (vx + E_VIEW_W)) > 0 ? ax1 + 1 : ax0 - 1;
			for (int y = ay0; y <= ay1; y++)
				if (plan_wanted(col, y)) {
					*ax = col;
					*ay = y;
					return 1;
				}
		}
		if (heading_y == 0 || moved_y_ago >= PLAN_LATELY) {
			int row = beside(255, 0, vy - ay0 * 128, (ay1 + 1) * 128 - (vy + E_VIEW_H)) > 0 ? ay1 + 1 : ay0 - 1;
			for (int x = ax0; x <= ax1; x++)
				if (plan_wanted(x, row)) {
					*ax = x;
					*ay = row;
					return 1;
				}
		}
	}
#endif
	return 0;
}

/* A frame's step of planning: the plans that no longer hold dropped; the one under way a step
 * on, or one begun: for area (want_x, want_y) if it has none (want_x -1: none asked for), else
 * the next ahead. Its place in the table: a free one, or one whose area is no longer by the view
 * (or was built without it). */
static int plan_step(int ax0, int ay0, int ax1, int ay1, int want_x, int want_y)
{
	if (plans == NULL)
		return 0;
	/* (one of them a frame: each look costs the 68000 a hundredth of a blank a chunk) */
	static uint8_t turn;
	turn = (uint8_t) (turn + 1 < PLANS * 2 ? turn + 1 : 0);
	if (turn < PLANS && plans[turn].ax >= 0 && plans[turn].ready && plans[turn].drawn == 0
		&& !plan_holds(&plans[turn]))
		plans[turn].ax = -1;
	if (planning.stage == 0) {
		struct Plan *p = NULL;
		int ax = want_x, ay = want_y;

		if ((ax < 0 || plan_of(ax, ay) != NULL) && !plan_next(ax0, ay0, ax1, ay1, &ax, &ay))
			return 0;
		for (int i = 0; i < PLANS && p == NULL; i++)
			if (plans[i].ax < 0)
				p = &plans[i];
		for (int i = 0; i < PLANS && p == NULL; i++)
			if (plans[i].ax < ax0 - 1 || plans[i].ax > ax1 + 1 || plans[i].ay < ay0 - 1
				|| plans[i].ay > ay1 + 1 || (in_ring(plans[i].ax, plans[i].ay)
				&& !ring_stale[(plans[i].ay % RING_AY) * RING_AX + plans[i].ax % RING_AX]))
				p = &plans[i];
		/* (an area of the view to be drawn again comes before those planned ahead: with no place
		 * free it takes one whose plan is not being drawn, one made ahead if there is one. Four
		 * ready plans for the row and column ahead held every place while the view stood, and
		 * the area was never drawn: a door stayed as it had been, open or shut, till the avatar
		 * walked on) */
#ifndef E_PLAN_KEEP             /* (a measurement: the plans made ahead kept, as it was) */
		if (p == NULL && in_ring(ax, ay))
			for (int i = 0; i < PLANS; i++)
				if (plans[i].drawn == 0 && (p == NULL || !in_ring(plans[i].ax, plans[i].ay)))
					p = &plans[i];
#endif
		if (p == NULL)
			return 0;
		p->ax = (int16_t) ax;
		p->ay = (int16_t) ay;
		p->ready = 0;
		planning.p = p;
		planning.stage = 1;
	}
	plan_run(PLAN_PAIRS);
	return 1;
}

/* The time a frame's building may go on to: the backend's word, before each e_draw (eb_clock's
 * units). Past its one step a frame, the planning then goes on step after step till that time
 * (no step begun after it); unsaid, the one step (a backend whose frames are not to hang on its
 * clock: the PC's). A step a frame made a plan in five frames or so, and a walk reaches three new
 * areas every sixteen cells: the plans came late wherever more was wanted of them (the areas
 * drawn again for a roof gone, after a door), and the areas reached were then built whole, three
 * at once, half a second and more. Most of a walk's frames have two or three blanks to spare. */
static uint32_t plan_until;
static uint8_t plan_timed;

void e_plan_until(uint32_t clock)
{
	plan_until = clock;
	plan_timed = 1;
}

static int plan_time_left(void)
{
	return plan_timed && (int32_t) (plan_until - eb_clock()) > 0;
}

/* The area drawn for another ceiling to draw again first: in view, the nearest the view's middle
 * (its slot; -1: none; *d: how far, in pixels); those out of view given up. */
static int stale_nearest(int16_t vx, int16_t vy, int ax0, int ay0, int ax1, int ay1, int *d)
{
	int best = -1, best_d = 0;

	for (int a = 0; a < RING_AX * RING_AY; a++) {
		if (!ring_stale[a])
			continue;
		/* (one beside the view kept, to be drawn again in its turn: given up, it was missing
		 * once the view came to it, and drawn at once with the others of its row, four areas
		 * in one frame of 40 to 54 blanks on the Jaguar a few steps through a door, the roof
		 * still shown all the while) */
		if (ring_ax[a] < ax0 - 1 || ring_ax[a] > ax1 + 1 || ring_ay[a] < ay0 - 1 || ring_ay[a] > ay1 + 1) {
			ring_ax[a] = ring_ay[a] = -1;
			ring_stale[a] = 0;
			door_block_free(a);
			continue;
		}
		int dx = ring_ax[a] * 128 + 64 - (vx + E_VIEW_W / 2);
		int dy = ring_ay[a] * 128 + 64 - (vy + E_VIEW_H / 2);
		int far = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
		if (best < 0 || far < best_d) {
			best = a;
			best_d = far;
		}
	}
	*d = best_d;
	return best;
}

/* Whether ring area a holds the view's middle (the roof over the avatar: drawn again at once).
 * (It was its middle within 64 of the view's, by the sum of the two: half the area at the most,
 * none at all with the view's middle near an area's corner, and the roof stayed over the avatar
 * till a plan was made for it.) */
static int stale_mid(int a, int16_t vx, int16_t vy)
{
	int mx = vx + E_VIEW_W / 2, my = vy + E_VIEW_H / 2;

	return a >= 0 && mx >> 7 == ring_ax[a] && my >> 7 == ring_ay[a];
}

/* ---- sprites (SPRITES.VGA): the original's effects (its SpriteManager's playSprite): a shape
 * (its sprite n) at a cell, moved dx, dy pixels and a frame on each game tick: once through its
 * frames (life -1), till far off the view (-2, a projectile), else for life ticks. Drawn over
 * the world, at (cell - the view's corner) * 8 plus where it has moved; frames from 32 turned.
 * Each frame read in as it is wanted (only it read from the file), cut in bands if it is wide
 * (as the gumps), into SPRITE_ROOM; all given up when it is full. ---- */

#define SPRITES 16
#define SPRITE_ROOM (24 * 1024)
#define SPRITES_KEPT 12
#define SPRITE_FILES 32
static uint8_t *sprite_room;
static uint32_t sprite_used, *sprite_table;
static uint16_t sprite_count;
static int8_t sprite_nframes[SPRITE_FILES];    /* (0: not yet looked at, -1: none) */
static struct { int16_t n, frame; uint8_t ok, blend; struct EPicture pic; } sprites_kept[SPRITES_KEPT];
static int nsprites_kept;
/* (the clouds' three frames, read and converted at the start and kept at the store's front: each
 * is 268 pixels wide, cut in bands and converted by the 68000, 20 to 30 blanks the first time a
 * storm wanted it, and again whenever the store had been given up) */
#define CLOUD_SPRITE 2
static int sprites_pinned;
static uint32_t sprite_pinned_used;
static struct Play {
	int16_t n;                  /* the sprite (-1: none) */
	int16_t frame, life;
	int16_t x, y;               /* the cell */
	int16_t ox, oy, dx, dy;     /* pixels from it, and their step a tick */
} plays[SPRITES];

static int sprite_frames(int n);
static const struct EPicture *sprite_picture(int n, int frame);

static void open_sprites(void)
{
	struct Flex fx;

	for (int k = 0; k < SPRITES; k++)
		plays[k].n = -1;
	if ((sprite_room = take(SPRITE_ROOM)) == NULL || flex_open(&fx, "STATIC", "SPRITES.VGA") < 0) {
		sprite_room = NULL;
		return;
	}
	sprite_table = fx.table;
	sprite_count = fx.count;
	plat_file_close(fx.f);
	for (int frame = 0; frame < sprite_frames(CLOUD_SPRITE); frame++)
		sprite_picture(CLOUD_SPRITE, frame);
	sprites_pinned = nsprites_kept;
	sprite_pinned_used = sprite_used;
}

/* Sprite n's frame count (its offsets' table read once), 0 when it has none. */
static int sprite_frames(int n)
{
	if (sprite_room == NULL || n < 0 || n >= sprite_count || n >= SPRITE_FILES)
		return 0;
	if (sprite_nframes[n] == 0) {
		uint8_t head[8];
		uint32_t at = sprite_table[n * 2], size = sprite_table[n * 2 + 1];
		int f = size >= 16 ? open_file("STATIC", "SPRITES.VGA") : -1;
		int ok = f >= 0 && read_at(f, at, head, 8);
		if (f >= 0)
			plat_file_close(f);
		int frames = ok ? (int) (rd32(head + 4) - 4) / 4 : 0;
		sprite_nframes[n] = (int8_t) (frames > 0 && frames < 64 ? frames : -1);
	}
	return sprite_nframes[n] > 0 ? sprite_nframes[n] : 0;
}

/* Sprite n's frame (0-31) as a picture (read in if it is not), or NULL. */
static const struct EPicture *sprite_picture(int n, int frame)
{
	int frames = sprite_frames(n);

	if (frame < 0 || frame >= frames)
		return NULL;
	for (int k = 0; k < nsprites_kept; k++)
		if (sprites_kept[k].n == n && sprites_kept[k].frame == frame)
			return sprites_kept[k].ok ? &sprites_kept[k].pic : NULL;
	/* the frame alone, a one-frame raw shape in the scratch's first half (its size, its offset,
	 * the frame), cut and converted through the second as a gump is */
#ifdef E_SPRITE_LOG             /* (a test: each sprite frame read, how long it took, the store's use) */
	uint32_t log_t0 = eb_clock();
#endif
	uint32_t at = sprite_table[n * 2], size = sprite_table[n * 2 + 1], off[2];
	uint8_t *raw = scratch;
	int f = open_file("STATIC", "SPRITES.VGA"), ok = f >= 0;
	uint8_t head[8];
	ok = ok && read_at(f, at + 4 + 4 * (uint32_t) frame, head, 8);
	off[0] = rd32(head);
	off[1] = frame + 1 < frames ? rd32(head + 4) : size;
	uint32_t len = off[1] > off[0] ? off[1] - off[0] : 0;
	ok = ok && len >= 8 && len + 8 <= SCRATCH / 2 && read_at(f, at + off[0], raw + 8, len);
	if (f >= 0)
		plat_file_close(f);
	wr32(raw, len + 8);
	wr32(raw + 4, 8);
	if (nsprites_kept == SPRITES_KEPT) {
		nsprites_kept = sprites_pinned;     /* (all but the clouds given up, read again as wanted) */
		sprite_used = sprite_pinned_used;
	}
	struct EPicture pic;
	int made = ok && convert_picture(raw, len + 8, scratch + SCRATCH / 2, SCRATCH / 2, sprite_room + sprite_used,
		SPRITE_ROOM - sprite_used, &pic);
	if (!made && ok && sprite_used > sprite_pinned_used) {
		/* (no room left: all but the clouds given up, then tried again) */
		nsprites_kept = sprites_pinned;
		sprite_used = sprite_pinned_used;
		made = convert_picture(raw, len + 8, scratch + SCRATCH / 2, SCRATCH / 2, sprite_room + sprite_used,
			SPRITE_ROOM - sprite_used, &pic);
	}
#ifdef E_SPRITE_LOG
	{
		char t[80];
		snprintf(t, sizeof t, "sprite read %d.%d: %lu clock, %d kept, %lu used\n", n, frame,
			(unsigned long) (eb_clock() - log_t0), nsprites_kept, (unsigned long) sprite_used);
		eb_log(t);
	}
#endif
	int k = nsprites_kept++;
	sprites_kept[k].n = (int16_t) n;
	sprites_kept[k].frame = (int16_t) frame;
	sprites_kept[k].ok = (uint8_t) made;
	if (made) {
		/* (its parts' places in the room: from the room's start) */
		for (int j = 0; j < pic.parts; j++)
			pic.at[j] += sprite_used;
		sprites_kept[k].pic = pic;
		sprite_used = e_picture_used(sprite_room, &pic);
		/* whether it has the translucent colours (smoke, a cloud's shadow): then blended */
		sprites_kept[k].blend = 0;
		for (int j = 0; j < pic.parts && !sprites_kept[k].blend; j++) {
			const int16_t *fr = shape_frame(sprite_room + pic.at[j], 0);
			const uint32_t *r = fr != NULL ? (const uint32_t *) (fr + 4) : NULL;
			for (uint32_t h; r != NULL && (h = *r++) != 0;) {
				int len = (int) E_RUN_LENGTH(h), many = h & E_RUN_FILL ? 1 : len;
				for (int i = 0; i < many; i++) {
					uint8_t c = ((const uint8_t *) r)[i];
					if (c >= 255 - XFORMS && c <= 254)
						sprites_kept[k].blend = 1;
				}
				r += h & E_RUN_FILL ? 1 : (len + 3) / 4;
			}
		}
	}
	return made ? &sprites_kept[k].pic : NULL;
}

int e_sprite_play(int n, int16_t x, int16_t y, int dx, int dy, int frame, int life)
{
	for (int k = 0; k < SPRITES; k++)
		if (plays[k].n < 0) {
			struct Play *p = &plays[k];
			p->n = (int16_t) n;
			p->frame = (int16_t) frame;
			p->life = (int16_t) life;
			p->x = x;
			p->y = y;
			p->ox = p->oy = 0;
			p->dx = (int16_t) dx;
			p->dy = (int16_t) dy;
			return k;
		}
	return -1;
}

int e_sprite_play_on(int n, int16_t x, int16_t y, uint8_t z, int ox, int oy, int dx, int dy, int frame, int life)
{
	/* (the original's for an item: centred on its place less ox, oy) */
	const struct EPicture *pic = sprite_picture(n, frame & 31);
	int k = e_sprite_play(n, x, y, dx, dy, frame, life);
	if (k >= 0) {
		int w = pic != NULL ? pic->w : 0, h = pic != NULL ? pic->h : 0;
		plays[k].ox = (int16_t) (-ox - w / 2 - z * 4);
		plays[k].oy = (int16_t) (-oy - h / 2 - z * 4);
	}
	return k;
}

void e_sprites_tick(void)
{
	for (int k = 0; k < SPRITES; k++) {
		struct Play *p = &plays[k];
		if (p->n < 0)
			continue;
		p->ox = (int16_t) (p->ox + p->dx);
		p->oy = (int16_t) (p->oy + p->dy);
		if (p->life == -1) {
			if (++p->frame >= sprite_frames(p->n))
				p->n = -1;
		} else if (p->life == -2) {
			int sx = (p->x - view_x) * 8 + p->ox, sy = (p->y - view_y) * 8 + p->oy;
			if (sx < -319 || sx > 638 || sy < -319 || sy > 638)
				p->n = -1;
		} else if (--p->life <= 0)
			p->n = -1;
	}
}

/* A sprite's runs blended (the translucent colours through XFORM.TBL) at x, y of frame: over
 * what the frame holds, or where it holds nothing and the ring is shown under it, the ring's.
 * (Each run clipped once, a row's places in the frame and the ring worked out once a row: done
 * a pixel at a time, with two multiplications each, a storm's cloud over the view took nine
 * tenths of the 68000's time and the console showed two and a half frames a second.) */
static void draw_blended(struct ESurface *frame, const uint32_t *runs, int16_t x, int16_t y)
{
	const int16_t pitch = (int16_t) frame->pitch;
	int row_y = -1;
	uint8_t *row = NULL;
	const uint8_t *under_row = NULL;
	const uint16_t ring_x0 = (uint16_t) ((uint16_t) (view_x * 8) % RING_W);

	eb_finish();
	/* (the backend's, where the frame holds the ring's copy: the Jaguar's GPU, the 68000 at a
	 * sky full of cloud shadows giving 1.6 frames a second) */
	if (!ring_shown && eb_blend(frame, runs, x, y, xforms, E_VIEW_W, E_VIEW_H))
		return;
	for (uint32_t h; (h = *runs++) != 0;) {
		int across = E_RUN_ACROSS(h), along = E_RUN_ALONG(h), len = (int) E_RUN_LENGTH(h);
		const uint8_t *px = (const uint8_t *) runs;
		int fill = h & E_RUN_FILL;
		runs += fill ? 1 : (len + 3) / 4;
		int py = y + across, fx = x + along, i0 = 0, i1 = len - 1;
		if (py < 0 || py >= E_VIEW_H)
			continue;
		if (fx < 0)
			i0 = -fx;
		if (fx + i1 > E_VIEW_W - 1)
			i1 = E_VIEW_W - 1 - fx;
		if (i0 > i1)
			continue;
		if (py != row_y) {
			row_y = py;
			row = frame->pixels + (int32_t) ((int16_t) py * pitch);
			under_row = ring_shown ? ring.pixels + (uint32_t) ((uint16_t) (view_y * 8 + py) % RING_H) * RING_W : NULL;
		}
		uint8_t *to = row + fx + i0;
		uint16_t rx = (uint16_t) ((ring_x0 + (uint16_t) (fx + i0)) % RING_W);
		if (fill) {
			uint8_t c = px[0];
			if (c >= 255 - XFORMS && c <= 254) {
				/* (the tables hold E_BLACK for black on both sides: a pixel looked up as it
				 * is. The ring's row in pieces up to its end, not its place checked every
				 * pixel: a storm's clouds were up to 8 blanks a frame of the 68000's) */
				const uint8_t *t = xforms + (254 - c) * 256;
				uint8_t *end = to + (i1 - i0 + 1);
				if (under_row == NULL) {
					/* (four at a time where it can: a long read and written, not four bytes
					 * each way; each byte looked up in its place, either byte order) */
					typedef uint32_t __attribute__((may_alias)) word;
					for (; to < end && ((uintptr_t) to & 3) != 0; to++)
						*to = t[*to];
					for (; end - to >= 4; to += 4) {
						uint32_t w = *(word *) to;
						*(word *) to = (uint32_t) t[w >> 24] << 24 | (uint32_t) t[w >> 16 & 255] << 16
							| (uint32_t) t[w >> 8 & 255] << 8 | t[w & 255];
					}
					for (; to < end; to++)
						*to = t[*to];
				} else
					while (to < end) {
						const uint8_t *u = under_row + rx;
						uint8_t *piece = end - to > RING_W - rx ? to + (RING_W - rx) : end;
						for (; to < piece; to++, u++) {
							uint8_t under = *to;
							*to = t[under != 0 ? under : *u];
						}
						rx = 0;
					}
			} else
				for (int i = i0; i <= i1; i++)
					*to++ = c;
		} else {
			px += i0;
			for (int i = i0; i <= i1; i++, to++) {
				uint8_t c = *px++;
				if (c >= 255 - XFORMS && c <= 254) {
					uint8_t under = *to;
					if (under == 0 && under_row != NULL)
						under = under_row[rx];
					c = blend(c, under);
				}
				*to = c;
				if (++rx == RING_W)
					rx = 0;
			}
		}
	}
}

static void draw_sprites(struct ESurface *frame)
{
	static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };

	for (int k = 0; k < SPRITES; k++) {
		const struct Play *p = &plays[k];
		if (p->n < 0 || (p->n == 2 && (ceiling < 15 || in_dungeon)))
			continue;           /* (the original's: sprite 2 not under a roof or in a dungeon) */
		const struct EPicture *pic = sprite_picture(p->n, p->frame & 31);
		if (pic == NULL)
			continue;
		int turned = p->frame >= 32 && pic->parts == 1;     /* (turned: a one-part frame) */
		int16_t x = (int16_t) ((p->x - view_x) * 8 + p->ox), y = (int16_t) ((p->y - view_y) * 8 + p->oy);
		int16_t box[4] = { (int16_t) (x - pic->left), (int16_t) (y - pic->above),
			(int16_t) (x - pic->left + pic->w - 1), (int16_t) (y - pic->above + pic->h - 1) };
		if (turned) {
			box[0] = (int16_t) (x - pic->above);
			box[1] = (int16_t) (y - pic->left);
			box[2] = (int16_t) (box[0] + pic->h - 1);
			box[3] = (int16_t) (box[1] + pic->w - 1);
		}
		if (box[2] < 0 || box[0] >= E_VIEW_W || box[3] < 0 || box[1] >= E_VIEW_H)
			continue;
		int blend = 0;
		for (int j = 0; j < nsprites_kept; j++)
			if (&sprites_kept[j].pic == pic)
				blend = sprites_kept[j].blend && xforms != NULL && !turned;
		for (int j = 0; j < pic->parts; j++) {
			const int16_t *f = shape_frame(sprite_room + pic->at[j], 0);
			if (f == NULL)
				continue;
			if (blend)
				draw_blended(frame, (const uint32_t *) (f + 4), (int16_t) (x + pic->dx[j]), (int16_t) (y + pic->dy[j]));
			else
				eb_shape(frame, whole, (const uint32_t *) (f + 4), (int16_t) (x + pic->dx[j]),
					(int16_t) (y + pic->dy[j]), (uint8_t) turned);
		}
		if (ring_shown || drawn_noted) {
			box[0] = box[0] < 0 ? 0 : box[0];
			box[1] = box[1] < 0 ? 0 : box[1];
			box[2] = box[2] >= E_VIEW_W ? E_VIEW_W - 1 : box[2];
			box[3] = box[3] >= E_VIEW_H ? E_VIEW_H - 1 : box[3];
			note_drawn(frame, box);
		}
	}
}

/* Missiles (kinds.c's): each a shape at world pixels x, y lifted, drawn over the world as the
 * sprites are (tf 0: none). */
#define MISSILES_SHOWN 8
static struct { uint16_t tf; int16_t x, y, lift; } missiles_shown[MISSILES_SHOWN];

void e_missile_show(int k, uint16_t tf, int16_t x, int16_t y, int16_t lift)
{
	if (k >= 0 && k < MISSILES_SHOWN) {
		missiles_shown[k].tf = tf;
		missiles_shown[k].x = x;
		missiles_shown[k].y = y;
		missiles_shown[k].lift = lift;
	}
}

static void draw_missiles(struct ESurface *frame)
{
	static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };

	for (int k = 0; k < MISSILES_SHOWN; k++) {
		if (missiles_shown[k].tf == 0)
			continue;
		uint16_t tf = missiles_shown[k].tf;
		const int16_t *f = frame_of(tf & 0x3ff, tf >> 10 & 31);
		if (f == NULL)
			continue;
		int16_t x = (int16_t) (missiles_shown[k].x + 3 - missiles_shown[k].lift - view_x * 8);
		int16_t y = (int16_t) (missiles_shown[k].y + 3 - missiles_shown[k].lift - view_y * 8);
		int16_t box[4] = { (int16_t) (x - f[1]), (int16_t) (y - f[2]), (int16_t) (x + f[0]), (int16_t) (y + f[3]) };
		if (box[2] < 0 || box[0] >= E_VIEW_W || box[3] < 0 || box[1] >= E_VIEW_H)
			continue;
		eb_shape(frame, whole, (const uint32_t *) (f + 4), x, y, 0);
		if (ring_shown || drawn_noted) {
			box[0] = box[0] < 0 ? 0 : box[0];
			box[1] = box[1] < 0 ? 0 : box[1];
			box[2] = box[2] >= E_VIEW_W ? E_VIEW_W - 1 : box[2];
			box[3] = box[3] >= E_VIEW_H ? E_VIEW_H - 1 : box[3];
			note_drawn(frame, box);
		}
	}
}

/* ---- the weather (the original's): rain (2), snow (1) or sparkles (3), each up to 125 drops
 * falling along a diagonal from the view's top, x + y across and y down, to a place picked at
 * random (sprite 0's frames: each one pixel), snow's and the sparkles' ending in a sparkle; not
 * under a roof or in a dungeon (the sparkles anywhere). A storm (rain, snow, 5, 6) first blows
 * clouds (sprite 2) in from the edge the avatar faces, three at least, before the drops come;
 * then they build up, a drop more a tick, hold, and die down when the weather is stopped (an
 * egg's end). Rain brings song 4 and snow 5; by day rain's lightning flashes now and then. All
 * a tick on with the sprites (about ten a second). ---- */

#define DROPS 125
#define DROP_FRAMES 28
static struct Drop { int16_t x; uint8_t y, end, splash, frame; } *drops;
static struct EWeather {
	uint8_t type, phase, speed, first, frames, splash_first, splash_frames, splashes, way, bursts;
	int16_t target, most, active, delay;
} wx, wx_kept;
static int8_t drop_dx[DROP_FRAMES], drop_dy[DROP_FRAMES];
static uint8_t drop_colour[DROP_FRAMES], drops_read, wx_facing, facing_known;
static const int8_t way_dx[8] = { 0, 1, 1, 1, 0, -1, -1, -1 }, way_dy[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };

/* Sprite 0's frames' pixels (each frame's first): read once. */
static void read_drops(void)
{
	uint8_t *raw = scratch;
	uint32_t at, size;
	int f;

	drops_read = 1;
	if (sprite_room == NULL || sprite_count == 0 || (size = sprite_table[1]) < 8 || size > SCRATCH)
		return;
	at = sprite_table[0];
	f = open_file("STATIC", "SPRITES.VGA");
	int ok = f >= 0 && read_at(f, at, raw, size);
	if (f >= 0)
		plat_file_close(f);
	int frames = ok ? (int) (rd32(raw + 4) - 4) / 4 : 0;
	for (int k = 0; k < DROP_FRAMES && k < frames; k++) {
		uint32_t off = rd32(raw + 4 + 4 * k) + 8;
		if (off + 7 > size || rd16(raw + off) == 0)
			continue;
		drop_dx[k] = (int8_t) rds16(raw + off + 2);
		drop_dy[k] = (int8_t) rds16(raw + off + 4);
		drop_colour[k] = raw[off + 6];
	}
}

static void drops_room(void)
{
	drops = take(DROPS * sizeof *drops);
}

static void drops_clear(void)
{
	if (drops != NULL)
		memset(drops, 0, DROPS * sizeof *drops);
	wx.active = 0;
}

static void weather_start(int storm, int most, int speed, int first, int frames, int splashes, int splash_first,
	int splash_frames)
{
	if (!drops_read)
		read_drops();
	drops_clear();
	wx.target = 1;
	wx.way = (uint8_t) (facing_known ? (wx_facing + 3 + rnd(3)) % 8 : 255);   /* (255: at the first tick) */
	wx.bursts = 0;
	wx.delay = (int16_t) (storm * 25 / 2);
	wx.most = (int16_t) most;
	wx.speed = (uint8_t) speed;
	wx.first = (uint8_t) first;
	wx.frames = (uint8_t) frames;
	wx.splashes = (uint8_t) splashes;
	wx.splash_first = (uint8_t) splash_first;
	wx.splash_frames = (uint8_t) splash_frames;
	wx.phase = storm ? 1 : 2;
}

void e_weather_set(int type)
{
	wx.type = (uint8_t) type;
	switch (type) {
	case 0:
		wx.phase = 4;
		if (e_music_current() == 5 || e_music_current() == 4)
			e_music_play(255);
		break;
	case 1: weather_start(2, 125, 1, 13, 8, 1, 21, 7); e_music_play(5); break;
	case 2: weather_start(2, 125, 6, 3, 4, 0, 0, 0); e_music_play(4); break;
	case 3: weather_start(0, 125, 10, 0, 0, 1, 21, 7); break;
	case 5: case 6: weather_start(2, 1, 6, 0, 0, 0, 0, 0); break;
	}
}

int e_weather_type(void)
{
	return wx.type;
}

int e_weather_script(int type)
{
	if (type == 255)
		wx.phase = 4;           /* (dying down) */
	else if (wx.type == 0)
		e_weather_set(type);
	else
		return 0;
	return 1;
}

/* A cloud (sprite 2's frame) put just past the view's edge the avatar faces, somewhere along
 * it, blown way at speed pixels a tick (the original's playEdgeSprite). */
static void cloud(int way, int speed, int frame)
{
	const struct EPicture *pic = sprite_picture(2, frame);
	int16_t cx = (int16_t) (view_x + E_VIEW_W / 16), cy = (int16_t) (view_y + E_VIEW_H / 16);
	int face = wx_facing & 7;

	if (pic == NULL)
		return;
	int k = e_sprite_play(2, cx, cy, way_dx[way] * speed, way_dy[way] * speed, frame, -2);
	if (k < 0)
		return;
	int sx = (cx - view_x) * 8, sy = (cy - view_y) * 8;
	int x0 = sx - pic->left - pic->w / 2, y0 = sy - pic->above - pic->h / 2;
	while (x0 + pic->w > 0 && x0 < E_VIEW_W && y0 + pic->h > 0 && y0 < E_VIEW_H) {
		x0 += way_dx[face] * 8;
		y0 += way_dy[face] * 8;
	}
	if (face == 2 || face == 6)
		y0 += rnd(199) - 99;
	else
		x0 += rnd(319) - 159;
	plays[k].ox = (int16_t) (x0 + pic->left - sx);
	plays[k].oy = (int16_t) (y0 + pic->above - sy);
}

static int drop_add(struct Drop *d)
{
	d->x = (int16_t) (rnd(518) - 199);
	d->end = (uint8_t) (rnd(198) + 1);
	d->y = d->splash = d->frame = 0;
	if (d->end + d->x > 0) {
		wx.active++;
		d->y = (uint8_t) rnd(d->end);
		return 1;
	}
	d->end = 0;
	return 0;
}

static void flashes_tick(void);

void e_weather_tick(int facing)
{
	wx_facing = (uint8_t) facing;
	facing_known = 1;
	if (wx.way > 7)
		wx.way = (uint8_t) ((wx_facing + 3 + rnd(3)) % 8);
	flashes_tick();
	if (wx.type == 0 || drops == NULL)
		return;
	int fresh = rnd(12) + 1;
	for (int i = 0; i < DROPS; i++) {
		struct Drop *d = &drops[i];
		if (d->end == 0) {
			if (wx.active < wx.target && fresh && drop_add(d))
				fresh--;
		} else if (d->y >= d->end) {
			if (wx.splashes && d->splash)
				d->splash--;
			else {
				d->end = 0;
				wx.active--;
			}
		} else {
			if (wx.frames && ++d->frame == wx.frames)
				d->frame = 0;
			d->y = (uint8_t) (d->y + wx.speed);
			if (d->y >= d->end)
				d->splash = wx.splash_frames;
			if (d->x + d->y >= 319) {
				d->end = 0;
				wx.active--;
			}
		}
	}
	int chance = 75;
	switch (wx.phase) {
	case 1:
		if (wx.bursts < 3 && wx.delay)
			chance = wx.delay;
		else
			wx.phase = 2;
		break;
	case 2:
		if (wx.target >= wx.most)
			wx.phase = 3;
		else
			wx.target++;
		break;
	case 4:
		chance = 9999;
		if (wx.target <= 0)
			wx.phase = 5;
		else
			wx.target--;
		break;
	case 5:
		if (wx.active <= 0) {
			e_weather_set(0);
			wx.phase = 5;
		}
		break;
	}
	if (wx.delay && rnd(chance) == 0) {
		cloud(wx.way, rnd(3) + 1, rnd(3));
		wx.bursts++;
	}
}

static int weather_drawn(void)
{
	return wx.type != 0 && drops != NULL && (wx.type == 3 || (!in_dungeon && ceiling >= 15));
}

static void draw_weather(struct ESurface *frame)
{
	int16_t box[4] = { E_VIEW_W, E_VIEW_H, -1, -1 };

	if (!weather_drawn())
		return;
	eb_finish();
	for (int i = 0; i < DROPS; i++) {
		const struct Drop *d = &drops[i];
		int f;
		if (d->end == 0)
			continue;
		if (d->y < d->end) {
			if (!wx.frames)
				continue;
			f = wx.first + d->frame;
		} else if (wx.splashes && d->splash)
			f = wx.splash_first + wx.splash_frames - d->splash;
		else
			continue;
		if (f < 0 || f >= DROP_FRAMES || drop_colour[f] == 0)
			continue;
		int x = d->x + d->y + drop_dx[f], y = d->y + drop_dy[f];
		if (x < 0 || y < 0 || x >= E_VIEW_W || y >= E_VIEW_H)
			continue;
		frame->pixels[(int32_t) y * frame->pitch + x] = drop_colour[f];
		box[0] = x < box[0] ? (int16_t) x : box[0];
		box[1] = y < box[1] ? (int16_t) y : box[1];
		box[2] = x > box[2] ? (int16_t) x : box[2];
		box[3] = y > box[3] ? (int16_t) y : box[3];
	}
	if ((ring_shown || drawn_noted) && box[2] >= 0)
		note_drawn(frame, box);
}

int e_weather_section(int k, struct ESection *s)
{
	if (k != 0)
		return 0;
	memcpy(s->tag, "WTHR", 4);
	s->size = sizeof wx;
	s->count = s->most = 1;
	wx_kept = wx;               /* (saved from a copy, and read into it: the world's start clears wx) */
	s->data = &wx_kept;
	return 1;
}

void e_weather_clear(void)
{
	memset(&wx, 0, sizeof wx);
	drops_clear();
}

void e_weather_loaded(void)
{
	if (e_save_count("WTHR") == 0)
		memset(&wx, 0, sizeof wx);
	else
		wx = wx_kept;
	if (!drops_read)
		read_drops();
	drops_clear();              /* (the drops not kept: they fall anew) */
}

int e_sprite_frames(int n)
{
	int frames = sprite_frames(n), ok = 0;
	for (int f = 0; f < frames; f++)
		ok += sprite_picture(n, f) != NULL;
	return ok == frames ? frames : -ok;     /* (all drawable: their count; else less those drawn) */
}

int e_sprites_active(void)
{
	for (int k = 0; k < SPRITES; k++)
		if (plays[k].n >= 0)
			return 1;
	return 0;
}

/* A frame's building ahead of the view, none of it seen this frame: an area drawn for another
 * ceiling planned a step (the others than the view's middle's: e_draw has that one at once), or
 * drawn once its plan is ready; else the next ahead that the ring has room for, drawn from its
 * plan a part a step (all at once without the plans); else a step of planning, that one first. A
 * step a frame, and more while there is time (plan_time_left). */
static uint8_t ahead_idle;      /* e_plan_idle's: between frames, a whole area is not begun */

static void build_ahead(int16_t vx, int16_t vy, int ax0, int ay0, int ax1, int ay1)
{
	int ax = -1, ay = -1;

	for (int turn = 0; ; turn++) {
		if (turn > 0 && !plan_time_left())
			break;
		int best_d, best = stale_nearest(vx, vy, ax0, ay0, ax1, ay1, &best_d);
		if (best >= 0) {
			const struct Plan *p = plan_of(ring_ax[best], ring_ay[best]);
			if (plans == NULL || stale_mid(best, vx, vy) || (p != NULL && p->ready)) {
				if (ahead_idle)
					break;      /* (a whole area: a frame's, not the wait's) */
				draw_area(ring_ax[best], ring_ay[best]);
				e_stats.why += 256;
			} else if (!plan_step(ax0, ay0, ax1, ay1, ring_ax[best], ring_ay[best]))
				break;
			continue;
		}
		int ahead = next_ahead(vx, vy, ax0, ay0, ax1, ay1, &ax, &ay);
		if (ahead) {
			struct Plan *p = plan_of(ax, ay);
			if (plans == NULL) {
				if (!ahead_idle)
					draw_area(ax, ay);
				break;
			}
			if (p != NULL && p->ready) {
				/* (a part of it a step; if its plan no longer holds, planned again) */
				int did = draw_area_planned(ax, ay, p, PLAN_DRAW);
				e_stats.why += 4096;
				if (did != 0)
					p->ax = -1;
				if (did > 0)
					CHECK_PLAN(ax, ay);
				continue;
			}
		}
		if (!plan_step(ax0, ay0, ax1, ay1, ahead ? ax : -1, ay))
			break;
	}
}

/* In a dungeon, what is not under its roof is black (the original's DrawCeilingMask): each cell
 * of the view with nothing solid at the level over the ceiling filled, as that level is seen
 * (half the ceiling's cells in, its odd half-cell as the original rounds it). */
static void draw_ceiling_mask(struct ESurface *frame)
{
	if (!in_dungeon || far_kind != 0 || ceiling >= 15)
		return;
	int half = ceiling / 2, origin = (ceiling & 1) * 4 - 4;
	uint16_t bit = (uint16_t) (1u << (ceiling + 1));
	int any = 0;

	for (int j = 0, py = origin; py < E_VIEW_H; j++, py += 8) {
		int wy = view_y + half + j, y0 = py < 0 ? 0 : py, y1 = py + 8 > E_VIEW_H ? E_VIEW_H : py + 8;
		int start = -1;
		for (int i = 0, px = origin; ; i++, px += 8) {
			int wx = view_x + half + i, open = 0;
			if (px < E_VIEW_W) {
				open = 1;
				if (wx >= 0 && wy >= 0 && wx < 3072 && wy < 3072) {
					const struct Chunk *k = grid(wx >> 4, wy >> 4);
					open = !(k->solid_at[(wy & 15) * 16 + (wx & 15)] & bit);
				}
			}
			if (open && start < 0)
				start = px < 0 ? 0 : px;
			else if (!open && start >= 0) {
				int end = px > E_VIEW_W ? E_VIEW_W : px;
				eb_fill(frame, (int16_t) start, (int16_t) y0, (int16_t) (end - start), (int16_t) (y1 - y0), E_BLACK);
				start = -1;
				any = 1;
			}
			if (px >= E_VIEW_W)
				break;
		}
	}
	if (any && (ring_shown || drawn_noted)) {
		static const int16_t whole[4] = { 0, 0, E_VIEW_W - 1, E_VIEW_H - 1 };
		note_drawn(frame, whole);
	}
}

/* How many of the view's areas wait to be drawn again, or are not drawn at all, or have a door's
 * part not drawn as the door stands (a test's: none once the view has settled). */
int e_view_owed(void)
{
	int16_t vx = (int16_t) (view_x * 8), vy = (int16_t) (view_y * 8);
	int ax0 = vx >> 7, ay0 = vy >> 7, ax1 = (vx + E_VIEW_W - 1) >> 7, ay1 = (vy + E_VIEW_H - 1) >> 7, n = 0;

	for (int ay = ay0; ay <= ay1; ay++)
		for (int ax = ax0; ax <= ax1; ax++)
			if (ax < 192 && ay < 192
				&& (!in_ring(ax, ay) || ring_stale[(ay % RING_AY) * RING_AX + ax % RING_AX]))
				n++;
	return n + door_parts_owed(ax0, ay0, ax1, ay1);
}

/* The building ahead of the view between frames, for a backend that waits before it shows one
 * (the Jaguar, to show the avatar's steps evenly spaced): step after step till the clock, none
 * begun after it, and no whole area (that is a frame's); the backend's drawing done when it
 * returns. The waiting is then the plans': fewer areas come into view unbuilt. */
void e_plan_idle(uint32_t clock)
{
	int16_t vx = (int16_t) (view_x * 8), vy = (int16_t) (view_y * 8);
	int ax0 = vx >> 7, ay0 = vy >> 7, ax1 = (vx + E_VIEW_W - 1) >> 7, ay1 = (vy + E_VIEW_H - 1) >> 7;
	uint32_t t0 = eb_clock();

	if ((int32_t) (clock - t0) <= 0)
		return;
	plan_until = clock;
	plan_timed = 1;
	ahead_idle = 1;
	build_ahead(vx, vy, ax0, ay0, ax1, ay1);
	ahead_idle = 0;
	plan_timed = 0;
	eb_finish();
	e_stats.build_time += eb_clock() - t0;
	e_stats.idle_time += eb_clock() - t0;
}

/* While the backend still draws: planning, no drawing (an area of the view to be drawn again
 * first, else the next ahead), till it is done or nothing is left to plan. */
static void busy_plan(int16_t vx, int16_t vy, int ax0, int ay0, int ax1, int ay1)
{
#ifndef E_NO_BUSY_PLAN
	if (plans != NULL)
		while (eb_busy()) {
			int best_d, best = stale_nearest(vx, vy, ax0, ay0, ax1, ay1, &best_d);
			int wx = -1, wy = 0;
			if (best >= 0) {
				const struct Plan *p = plan_of(ring_ax[best], ring_ay[best]);
				if (p == NULL || !p->ready) {
					wx = ring_ax[best];
					wy = ring_ay[best];
				}
			}
			if (!plan_step(ax0, ay0, ax1, ay1, wx, wy))
				break;
			e_stats.busy_plans++;
		}
#else
	(void) vx; (void) vy; (void) ax0; (void) ay0; (void) ax1; (void) ay1;
#endif
}

void e_draw(struct ESurface *frame)
{
	int16_t vx = (int16_t) (view_x * 8), vy = (int16_t) (view_y * 8);
	int ax0 = vx >> 7, ay0 = vy >> 7, ax1 = (vx + E_VIEW_W - 1) >> 7, ay1 = (vy + E_VIEW_H - 1) >> 7;
	uint32_t t0 = eb_clock(), t1;
	int drew = 0, ax, ay;

	moved_x_ago = (uint8_t) (view_x != last_x ? 0 : moved_x_ago < 255 ? moved_x_ago + 1 : 255);
	moved_y_ago = (uint8_t) (view_y != last_y ? 0 : moved_y_ago < 255 ? moved_y_ago + 1 : 255);
	if (view_x != last_x)
		heading_x = view_x > last_x ? 1 : -1;
	if (view_y != last_y)
		heading_y = view_y > last_y ? 1 : -1;
	last_x = view_x;
	last_y = view_y;

	/* the areas under the view, now; else one ahead of it */
	for (ay = ay0; ay <= ay1; ay++)
		for (ax = ax0; ax <= ax1; ax++)
			if (ax < 192 && ay < 192 && !in_ring(ax, ay)) {
#ifdef E_MISS_LOG
				{
					const struct Plan *mp = plan_of(ax, ay);
					int slot = (ay % RING_AY) * RING_AX + ax % RING_AX;
					char t[160];
					snprintf(t, sizeof t, "MISS %d,%d view %d,%d-%d,%d head %d,%d ago %d,%d plan %d/%d slot %d,%d st%d stage %d %d,%d\n",
						ax, ay, ax0, ay0, ax1, ay1, heading_x, heading_y, moved_x_ago, moved_y_ago,
						mp ? 1 + mp->ready : 0, mp ? mp->drawn : 0, ring_ax[slot], ring_ay[slot], ring_stale[slot],
						planning.stage, planning.stage ? planning.p->ax : -1, planning.stage ? planning.p->ay : -1);
					eb_log(t);
				}
#endif
				draw_area(ax, ay);
				e_stats.missing++;
				e_stats.why += 1;
				drew = 1;
			}
	barge_anim = 1;
	/* what a barge's move changed: drawn again at once where the ring has it */
	if (dirty_box[0] <= dirty_box[2]) {
		for (int a = 0; a < RING_AX * RING_AY; a++) {
			int ax = ring_ax[a], ay = ring_ay[a];
			if (ring_stale[a] || ax < 0 || ay < 0)
				continue;       /* (all the ring has, in view or kept beside it) */
			int16_t wx = (int16_t) (ax * 128), wy = (int16_t) (ay * 128);
			int16_t part[4] = { dirty_box[0] < wx ? wx : dirty_box[0], dirty_box[1] < wy ? wy : dirty_box[1],
				dirty_box[2] > wx + 127 ? (int16_t) (wx + 127) : dirty_box[2],
				dirty_box[3] > wy + 127 ? (int16_t) (wy + 127) : dirty_box[3] };
			part[0] = (int16_t) (part[0] & ~7);
			part[1] = (int16_t) (part[1] & ~7);
			part[2] = (int16_t) (part[2] | 7);
			part[3] = (int16_t) (part[3] | 7);
			if (part[0] <= part[2] && part[1] <= part[3]) {
				draw_area_part(ax, ay, part, 0);
				e_stats.why += 16;
			}
		}
		dirty_box[0] = dirty_box[1] = 32767;
		dirty_box[2] = dirty_box[3] = -32768;
	}
	/* the doors turned since the last frame: their parts of the ring drawn again as noted */
	door_parts_draw();
#ifdef E_CHECK_PARTS
	check_doors_shown();
#endif
	/* areas drawn for another ceiling: out of view, given up; in view, the one nearest the middle
	 * drawn again. The one the view's middle is in at once (the roof over the avatar), or one
	 * whose plan is ready; the others each from a plan, made as the areas ahead are (build_ahead):
	 * six or nine at 20 blanks each was two or three seconds at 3 frames a second every time the
	 * avatar went in or out of a door. */
	int best_d, best = stale_nearest(vx, vy, ax0, ay0, ax1, ay1, &best_d);
	int ahead_due = !drew;      /* the frame's building ahead: left till the view is drawn (below) */
	if (!drew && best >= 0) {
		const struct Plan *p = plan_of(ring_ax[best], ring_ay[best]);
		if (plans == NULL || stale_mid(best, vx, vy) || (p != NULL && p->ready)) {
			draw_area(ring_ax[best], ring_ay[best]);
			e_stats.why += 256;
			ahead_due = 0;      /* (a whole area: no more this frame) */
		}
	}
	/* the ceiling changed: of each other area drawn for the old one, the part the view shows
	 * drawn now, cell by cell, the area left to be drawn again whole in its turn. (A roof the
	 * avatar went under stayed in the areas not its own a second or two, each waiting for its
	 * plan; the original draws the whole view anew each frame.) The parts' drawing begins a plan
	 * under way again: done this once, not as the view moves on. */
	if (roof_parts_due && !drew) {
		roof_parts_due = 0;
		for (int a = 0; a < RING_AX * RING_AY; a++) {
			int rx = ring_ax[a], ry = ring_ay[a];
			if (!ring_stale[a] || rx < ax0 || rx > ax1 || ry < ay0 || ry > ay1)
				continue;
			int16_t wx = (int16_t) (rx * 128), wy = (int16_t) (ry * 128);
			int16_t part[4] = { vx > wx ? vx : wx, vy > wy ? vy : wy,
				(int16_t) (vx + E_VIEW_W - 1 < wx + 127 ? vx + E_VIEW_W - 1 : wx + 127),
				(int16_t) (vy + E_VIEW_H - 1 < wy + 127 ? vy + E_VIEW_H - 1 : wy + 127) };
			part[0] = (int16_t) (part[0] & ~7);
			part[1] = (int16_t) (part[1] & ~7);
			part[2] = (int16_t) (part[2] | 7);
			part[3] = (int16_t) (part[3] | 7);
			draw_area_part(rx, ry, part, 0);
			e_stats.why += 0x100000;
		}
	}
	e_stats.stale_shown = 0;
	for (int a = 0; a < RING_AX * RING_AY; a++)
		if (ring_stale[a] && ring_ax[a] >= ax0 && ring_ax[a] <= ax1 && ring_ay[a] >= ay0 && ring_ay[a] <= ay1)
			e_stats.stale_shown++;
#ifdef E_AHEAD_FIRST            /* (a test: the building ahead before the view is drawn, as it was) */
	if (ahead_due) {
		build_ahead(vx, vy, ax0, ay0, ax1, ay1);
		ahead_due = 0;
	}
#endif
	t1 = eb_clock();
	{
		/* (the animated statics' parts, drawn again as they change) */
		const int16_t seen[4] = { vx, vy, (int16_t) (vx + E_VIEW_W - 1), (int16_t) (vy + E_VIEW_H - 1) };
		animate(ax0, ay0, ax1, ay1, seen);
		CHECK_VIEW();
	}
	e_stats.build_time += t1 - t0;
	t0 = t1;

	/* the ring under the view: copied, or shown under the frame with the frame cleared where the
	 * movers were drawn in it before */
	ring_shown = !eb_view(frame, &ring, (int16_t) (vx % RING_W), (int16_t) (vy % RING_H));
	if (ring_shown)
		clear_drawn(frame);
	else if (drawn_noted) {
		struct Drawn *d = drawn_of(frame);     /* (the backend had them in eb_view) */
		if (d != NULL)
			d->n = 0;
	}
	t1 = eb_clock();
	e_stats.copy_time += t1 - t0;
	t0 = t1;
	e_stats.drawn = 0;
	draw_movers(frame, vx, vy);
	draw_ceiling_mask(frame);
#ifndef E_TEST_NO_DROPS          /* (tests: what the rain and the sprites cost a frame) */
	/* (the drops are put in by the 68000, over the movers: they are waited for first, a frame's
	 * movers 0.8 blank in a storm on the Jaguar, planning meanwhile, as for the clouds below) */
	if (weather_drawn())
		busy_plan(vx, vy, ax0, ay0, ax1, ay1);
	draw_weather(frame);
#endif
#ifndef E_TEST_NO_SPRITES
	draw_sprites(frame);
#endif
	draw_missiles(frame);
	draw_barks(frame, vx, vy);
	t1 = eb_clock();
	e_stats.object_time += t1 - t0;
	/* the building ahead of the view, now: none of it is in this frame's picture, and a backend
	 * that draws as the 68000 goes on is still at the view's copy and the movers: the planning
	 * goes on beside it, where before it the 68000 then waited for them (an eighth of a walk's
	 * time waited, on the Jaguar) */
	if (ahead_due) {
		build_ahead(vx, vy, ax0, ay0, ax1, ay1);
		t0 = eb_clock();
		e_stats.build_time += t0 - t1;
		t1 = t0;
	}
	plan_timed = 0;
#ifndef E_NO_BUSY_PLAN
	/* while the backend still draws (a storm's cloud shadows, blended by the Jaguar's GPU, were
	 * a sixteenth of a walk's time waited for here): planning, no drawing. An area of the view to
	 * be drawn again first, else the next ahead. */
	busy_plan(vx, vy, ax0, ay0, ax1, ay1);
	t0 = eb_clock();
	e_stats.build_time += t0 - t1;
	t1 = t0;
#endif
	eb_finish();
	e_stats.finish_time += eb_clock() - t1;
}

/* ---- what is under a point of the view (the original's click on an item) ---- */

/* Whether a frame (from its hot spot drawn at px, py, turned or not) has a pixel at x, y. */
static int frame_hits(uint16_t tf, int px, int py, int x, int y)
{
	const int16_t *f = frame_of(tf & 0x3ff, (tf >> 10) & 31);

	if (f == NULL)
		return 0;
	int dx = x - px, dy = y - py;
	if (tf & 0x8000) {
		int t = dx; dx = dy; dy = t;
	}
	if (dx < -f[1] || dx > f[0] || dy < -f[2] || dy > f[3])
		return 0;
	for (const uint32_t *r = (const uint32_t *) (f + 4); *r != 0;) {
		uint32_t h = *r++;
		int across = (int8_t) (h >> 24), along = (int8_t) (h >> 16), len = (int) E_RUN_LENGTH(h);
		if (across == dy && dx >= along && dx < along + len)
			return 1;
		r += h & E_RUN_FILL ? 1 : (uint32_t) (len + 3) / 4;
	}
	return 0;
}

static int static_hits(const struct Static *s, int x, int y)
{
	return s->z <= ceiling && x >= s->r[0] && x <= s->r[2] && y >= s->r[1] && y <= s->r[3]
		&& frame_hits(s->tf, s->x * 8 + 7 - s->z * 4, s->y * 8 + 7 - s->z * 4, x, y);
}

int e_pick(int16_t sx, int16_t sy, struct EThing *out, int *mover)
{
	int x = view_x * 8 + sx, y = view_y * 8 + sy;
	const struct Static *best = NULL;
	int16_t wx0, wy0, wx1, wy1;

	*mover = -1;
	e_near_window(&wx0, &wy0, &wx1, &wy1);
	for (int cy = wy0 >> 4; cy <= wy1 >> 4 && cy < 192; cy++)
		for (int cx = wx0 >> 4; cx <= wx1 >> 4 && cx < 192; cx++) {
			const struct Chunk *k = chunk_statics(cx, cy);
			if (x < k->reach[0] || x > k->reach[2] || y < k->reach[1] || y > k->reach[3])
				continue;
			for (uint16_t j = 0; j < k->nstatic; j++) {
				const struct Static *s = &k->statics[j];
				if (static_hits(s, x, y) && (best == NULL || order_of(s, best) >= 0))
					best = s;
			}
		}
	for (uint8_t m = 0; m < nmovers; m++)
		if (movers[m].ok && movers[m].look != 2 && static_hits(&movers[m].s, x, y)
			&& (best == NULL || order_of(&movers[m].s, best) >= 0)) {
			best = &movers[m].s;
			*mover = m;
		}
	if (best == NULL) {
		/* the ground: its cell */
		out->tf = 0;
		out->x = (int16_t) (x >> 3);
		out->y = (int16_t) (y >> 3);
		out->z = 0;
		return 0;
	}
	if (*mover >= 0 && best != &movers[*mover].s)
		*mover = -1;
	out->tf = best->tf;
	out->x = best->x;
	out->y = best->y;
	out->z = best->z;
	return 1;
}
