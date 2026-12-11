/* Saved games (engine.h, e_save_game, e_load_game): the engine's own, in U7/ENGINE/SAVEn.DAT.
 *
 * "U7E3", then each part's sections in turn: a tag, the size of its records and how many, then
 * the records as they are in memory (this machine's byte order: a save is the machine's own).
 * The parts: the world (the clock, the NPCs), the usecode (its flags, the party), the held items,
 * the kept world items. A load first goes through the whole file, each section's tag, record
 * size and count checked against this build's; only when all fit is anything read into place,
 * then each part does what follows (the NPCs begun again, the party following, the world's
 * files read again).
 */
#include <stdio.h>
#include <string.h>

#include "engine.h"

#define MAGIC "U7E5"           /* (2: the held items keep their slots; 3: the NPCs a man or not;
                                 * 4: the avatar held, OSTA; 5: the kept items' quality; sections
                                 * added since, in the later parts, anywhere among them: a save
                                 * without one still read, that one as none) */
#define SECTIONS 24

typedef int (*Sections)(int k, struct ESection *s);
static const Sections parts[] = { e_world_section, e_uc_section, e_held_section, e_kept_section, e_more_section,
	e_weather_section, e_ship_section, e_held_flags_section, e_dead_section, e_music_section, e_eggs_section };
#define PARTS_NEEDED 4          /* (a save written before the later parts ends before them: those
                                 * sections are then read as none) */
#define PARTS (int) (sizeof parts / sizeof parts[0])

static struct { char tag[4]; uint32_t count; } got[SECTIONS];
static int ngot;

static void name_of(int slot, char *name, size_t n)
{
	snprintf(name, n, "SAVE%d.DAT", slot);
}

#define MENU_SLOTS 6
static int menu_slot = 1;
/* LAST.DAT: the slot of the game going on, then each slot's turn (1 on: the higher the later
 * saved; 0 never, or a file from before the turns were kept). */
static uint8_t last_file[1 + MENU_SLOTS];

static void last_read(void)
{
	memset(last_file, 0, sizeof last_file);
	if (e_save_open("LAST.DAT", 0)) {
		for (int k = 0; k < (int) sizeof last_file; k++)
			if (!e_save_io(&last_file[k], 1)) {
				last_file[k] = 0;
				break;
			}
		e_save_close();
	}
}

/* The game going on (the original's GAMEDAT, which each save and load leaves as that game):
 * its slot, in LAST.DAT, for Journey Onward; the Pause menu's slot from then on. Saved: its
 * turn the latest. */
static void last_write(int slot, int saved)
{
	if (slot < 1 || slot > MENU_SLOTS)
		return;                 /* (a test's slot: not the menu's) */
	menu_slot = slot;
	last_read();
	last_file[0] = (uint8_t) slot;
	if (saved) {
		int most = 0;
		for (int k = 1; k <= MENU_SLOTS; k++)
			if (k != slot && last_file[k] > most)
				most = last_file[k];
		if (most >= 250) {
			/* (the turns kept small: each its place among the others, 1 on) */
			uint8_t old[1 + MENU_SLOTS];
			memcpy(old, last_file, sizeof old);
			most = 0;
			for (int k = 1; k <= MENU_SLOTS; k++) {
				int rank = 1;
				if (k == slot || !old[k])
					continue;
				for (int j = 1; j <= MENU_SLOTS; j++)
					rank += j != slot && old[j] && old[j] < old[k];
				last_file[k] = (uint8_t) rank;
				if (rank > most)
					most = rank;
			}
		}
		last_file[slot] = (uint8_t) (most + 1);
	}
	if (e_save_open("LAST.DAT", 1)) {
		e_save_io(last_file, sizeof last_file);
		e_save_close();
	}
}

int e_save_last(void)
{
	uint8_t b = 0;

	if (e_save_open("LAST.DAT", 0)) {
		if (!e_save_io(&b, 1))
			b = 0;
		e_save_close();
	}
	if (b >= 1 && b <= MENU_SLOTS && e_save_exists(b))
		return b;
	for (int k = 1; k <= MENU_SLOTS; k++)   /* (none said: the first there) */
		if (e_save_exists(k))
			return k;
	return 0;
}

int e_save_game(int slot)
{
	char name[16];
	struct ESection s;

	name_of(slot, name, sizeof name);
	if (!e_save_open(name, 1))
		return 0;
	e_save_io(MAGIC, 4);
	for (int p = 0; p < PARTS; p++)
		for (int k = 0; parts[p](k, &s); k++) {
			uint32_t head[2] = { s.size, s.count };
			e_save_io(s.tag, 4);
			e_save_io(head, sizeof head);
			e_save_io(s.data, s.size * s.count);
		}
	if (!e_save_close())
		return 0;
	last_write(slot, 1);
	return 1;
}

uint32_t e_save_count(const char *tag)
{
	for (int k = 0; k < ngot; k++)
		if (!memcmp(got[k].tag, tag, 4))
			return got[k].count;
	return 0;
}

/* One pass through the file: checked (apply 0), or read into place (1). */
static int pass(int apply)
{
	struct ESection s;
	char magic[4], tag[4];
	uint32_t at = 4, head[2];
	int held = 0;               /* a section's tag and head read, not yet matched to this build's */

	if (!e_save_seek(0) || !e_save_io(magic, 4) || memcmp(magic, MAGIC, 4))
		return 0;
	ngot = 0;
	for (int p = 0; p < PARTS; p++)
		for (int k = 0; parts[p](k, &s); k++) {
			if (!held) {
				if (p >= PARTS_NEEDED && (int32_t) at == e_save_length())
					return 1;   /* (an older save: what is after, none) */
				if (!e_save_io(tag, 4) || !e_save_io(head, sizeof head))
					return 0;
				at += 4 + sizeof head;
				held = 1;
			}
			if (memcmp(tag, s.tag, 4)) {
				if (p >= PARTS_NEEDED)
					continue;   /* (a section added since the save was written, in among the
					             * later parts: none; the one read is matched to the next) */
				return 0;
			}
			if (head[0] != s.size || head[1] > s.most || ngot == SECTIONS)
				return 0;
			held = 0;
			memcpy(got[ngot].tag, tag, 4);
			got[ngot++].count = head[1];
			if (apply) {
				if (!e_save_io(s.data, s.size * head[1]))
					return 0;
			}
			at += s.size * head[1];
			if (!apply && !e_save_seek(at))
				return 0;
		}
	if (held)
		return 0;               /* (a section this build has none of) */
	return !apply ? (int32_t) at == e_save_length() : 1;
}

int e_load_game(int slot, uint32_t blanks)
{
	char name[16];

	name_of(slot, name, sizeof name);
	if (!e_save_open(name, 0))
		return 0;
	if (!pass(0)) {
		e_save_close();
		return 0;
	}
	int ok = pass(1);
	ok = e_save_close() && ok;
	if (!ok)
		return 0;               /* (it fitted, yet could not be read: the game as it is, mixed) */
	e_world_loaded(blanks);
	e_uc_loaded();
	e_held_loaded();
	e_kept_loaded();
	e_eggs_loaded();
	e_book_loaded();
	e_weather_loaded();
	e_ship_loaded();
	e_music_loaded();
	e_world_flush();
	last_write(slot, 0);
	return 1;
}

int e_save_exists(int slot)
{
	char name[16];

	name_of(slot, name, sizeof name);
	if (!e_save_open(name, 0))
		return 0;
	int ok = pass(0);
	e_save_close();
	return ok;
}

/* ---- the menu (the Jaguar's Pause): Save game, Load game, Continue. Save and Load open the
 * list of the slots, the latest saved first (LAST.DAT's turns), each with its game's day and
 * hour, an empty one said so; up and down pick, A does it (saving over a game: A again), B
 * back. What came of it is said under. ---- */

static int menu_on, menu_line, menu_page;       /* (page 0: the three; 1: saving; 2: loading) */
static const char *menu_said;
static uint32_t menu_changes;
static uint8_t menu_order[MENU_SLOTS], menu_sure;
static int32_t menu_minutes[MENU_SLOTS + 1];    /* each slot's game's clock, or -1: none */
static int8_t menu_place[MENU_SLOTS + 1];       /* and the town its avatar is by, or -1 */

/* The towns a saved game is named by: the one within 160 cells of its avatar. */
static const struct { int16_t x, y; char name[14]; } places[] = {
	{ 1040, 2200, "Trinsic" }, { 940, 1250, "Britain" }, { 1670, 500, "Minoc" }, { 850, 1730, "Paws" },
	{ 1620, 1250, "Cove" }, { 250, 1520, "Skara Brae" }, { 2740, 1390, "Moonglow" },
	{ 2230, 1900, "New Magincia" }, { 2070, 2810, "Terfin" }, { 1830, 2550, "Spektran" },
};

/* The slots listed: each one's clock read (its first section, CLOK), the latest saved first,
 * then those with no turn kept by number, the empty ones last. */
static void menu_list(void)
{
	last_read();
	for (int k = 1; k <= MENU_SLOTS; k++) {
		char name[16];
		struct { char magic[4], tag[4]; uint32_t head[2]; int32_t minutes; } h;
		struct { char tag[4]; uint32_t head[2]; struct ENpc first; } n;
		menu_minutes[k] = -1;
		menu_place[k] = -1;
		name_of(k, name, sizeof name);
		if (e_save_open(name, 0)) {
			if (e_save_io(&h, sizeof h) && !memcmp(h.tag, "CLOK", 4))
				menu_minutes[k] = h.minutes;
			/* (the NPCs follow, the avatar the first of them in a game of the dataset's) */
			if (menu_minutes[k] >= 0 && e_save_io(&n, sizeof n) && !memcmp(n.tag, "NPCS", 4) && n.first.number == 0)
				for (int t = 0; t < (int) (sizeof places / sizeof places[0]); t++) {
					int dx = n.first.x - places[t].x, dy = n.first.y - places[t].y;
					if (dx > -160 && dx < 160 && dy > -160 && dy < 160)
						menu_place[k] = (int8_t) t;
				}
			e_save_close();
		}
		menu_order[k - 1] = (uint8_t) k;
	}
	for (int a = 1; a < MENU_SLOTS; a++)
		for (int b = a; b > 0; b--) {
			int p = menu_order[b - 1], q = menu_order[b];
			int kp = menu_minutes[p] < 0 ? -1 : last_file[p], kq = menu_minutes[q] < 0 ? -1 : last_file[q];
			if (kq > kp) {
				menu_order[b - 1] = (uint8_t) q;
				menu_order[b] = (uint8_t) p;
			}
		}
}

void e_menu_open(void)
{
	menu_on = 1;
	menu_line = menu_page = 0;
	menu_said = NULL;
	menu_changes++;
}

int e_menu_active(void)
{
	return menu_on;
}

uint32_t e_menu_changes(void)
{
	return menu_changes;
}

int e_menu_key(int key, uint32_t blanks)
{
	int lines = menu_page ? MENU_SLOTS : 3;

	menu_changes++;
	if (key != E_KEY_NEXT)
		menu_sure = 0;
	switch (key) {
	case E_KEY_UP:
		menu_line = (menu_line + lines - 1) % lines;
		break;
	case E_KEY_DOWN:
		menu_line = (menu_line + 1) % lines;
		break;
	case E_KEY_BACK:
		if (menu_page) {
			menu_line = menu_page - 1;
			menu_page = 0;
			menu_said = NULL;
		} else
			menu_on = 0;
		break;
	case E_KEY_NEXT:
		if (!menu_page) {
			if (menu_line == 2)
				menu_on = 0;
			else {
				menu_page = menu_line + 1;
				menu_line = 0;
				menu_said = NULL;
				menu_list();
			}
			break;
		}
		menu_slot = menu_order[menu_line];
		if (menu_page == 1) {
			if (menu_minutes[menu_slot] >= 0 && !menu_sure) {
				menu_sure = 1;
#ifdef ENGINE_DESKTOP
				menu_said = "Again: saved over this game.";
#else
				menu_said = "A again: saved over this game.";
#endif
				break;
			}
			menu_sure = 0;
			menu_said = e_save_game(menu_slot) ? "Saved." : "It could not be saved.";
			menu_list();
			menu_line = 0;      /* (the one just saved: the first now) */
		} else if (menu_minutes[menu_slot] < 0)
			menu_said = "Nothing is saved there.";
		else if (e_load_game(menu_slot, blanks)) {
			menu_on = 0;
			return 1;
		} else
			menu_said = "It could not be loaded.";
		break;
	}
	return 0;
}

#ifdef ENGINE_DESKTOP
/* A mouse's click: the line under it (laid out as e_menu_draw lays them) picked: 1 (for A to do). */
int e_menu_point(int x, int y)
{
	int lh = e_line_height(), x0 = menu_page ? 40 : 100, y0 = menu_page ? 52 : 70;
	int lines = menu_page ? MENU_SLOTS : 3, w = menu_page ? 250 : 124;

	if (!menu_on || x < x0 - 12 || x >= x0 - 12 + w)
		return 0;
	for (int k = 0; k < lines; k++) {
		int base = y0 + k * lh;
		if (y > base - lh + 1 && y <= base + 1) {
			if (menu_line != k)
				menu_sure = 0;
			menu_line = k;
			menu_changes++;
			return 1;
		}
	}
	return 0;
}
#endif

void e_menu_draw(struct ESurface *frame)
{
	char line[48];
	int lh = e_line_height(), x = menu_page ? 40 : 100, y = menu_page ? 52 : 70;
	int lines = menu_page ? MENU_SLOTS : 3;

	if (!menu_on)
		return;
	eb_clear(frame, (int16_t) (x - 12), (int16_t) (y - lh * (menu_page ? 2 : 1) - 8), (int16_t) (menu_page ? 262 : 136),
		(int16_t) (lh * (lines + (menu_page ? 4 : 2)) + 12));
	if (menu_page)
		e_draw_text(frame, (int16_t) x, (int16_t) (y - lh - 4), menu_page == 1 ? "Save game in:" : "Load game:", 32);
	for (int k = 0; k < lines; k++) {
		if (!menu_page)
			snprintf(line, sizeof line, "%s", k == 0 ? "Save game" : k == 1 ? "Load game" : "Continue");
		else {
			int slot = menu_order[k];
			int32_t m = menu_minutes[slot];
			if (m < 0)
				snprintf(line, sizeof line, "%d  empty", slot);
			else
				snprintf(line, sizeof line, "%d  %s%sday %d, %02d:%02d%s", slot, menu_place[slot] >= 0 ? places[menu_place[slot]].name : "",
					menu_place[slot] >= 0 ? ", " : "", (int) (m / 1440) + 1, (int) (m / 60 % 24), (int) (m % 60),
					k == 0 && last_file[slot] ? "  latest" : "");
		}
		e_draw_text(frame, (int16_t) x, (int16_t) (y + k * lh), line, 48);
		if (k == menu_line)
			e_draw_pointer(frame, 0, (int16_t) (x + e_text_width(line) + 6), (int16_t) (y + k * lh - 2));
	}
	if (menu_said != NULL)
		e_draw_text(frame, (int16_t) x, (int16_t) (y + lines * lh + 2), menu_said, 40);
}
