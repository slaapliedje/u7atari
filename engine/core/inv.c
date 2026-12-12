/* Containers shown (engine.h, e_inv_): a chest, a barrel, a bag, the avatar's backpack opened as
 * the original opens them, its gump with what it holds laid out in it; a container in it opened
 * over it (up to E_PANELS).
 *
 * The original's (its ContainerGump and ItemGrid): each kind of container its gump and the area
 * its contents are laid out in; the contents in their order, each placed after the one before
 * along a row by its picture's size, a row too long going on below, one too low starting again
 * from the top a little further in. What opens so (the original's Item_canBeOpened): the
 * container types, bodies.
 *
 * Not the original's (it has the mouse): the pad steps through the top gump's items, the
 * gauntlet on the one picked, its name under the gump. A uses it (a container: opened over it,
 * else its usecode run, shown as a conversation); B shuts the top gump; C moves it across: out
 * of a container in the world to the avatar (its first container with room), or from the
 * avatar's into the world's container under it. A refusal shows the original's word for it
 * (the pointer's TOO HEAVY, WON'T FIT, or the red X) till the next key.
 *
 * The hand (e_hand_, at the end): the original's mouse on a pad, a pointer over the view and the
 * gumps that takes and puts down by the original's drag-and-drop rules.
 */
#include <stdio.h>
#include <string.h>

#include "engine.h"
#include "kinds.h"

#define ITEMS 64                /* laid out in a gump */
#define POINTER_HAND 0          /* POINTERS.SHP's gauntlet */
#define POINTER_NO 1            /* the red X */
#define POINTER_HEAVY 3
#define POINTER_FULL 6
#define POINTER_FAR 49          /* out of reach */
#define SOUND_NO 76             /* a refusal's (the original's ReportNoCanDo) */
#define SOUND_PUT 73            /* an item put down */
#define STACK_MOST 100          /* a pile's most */

/* each kind's contents area from the gump's corner (the original's ContainerContentAreas) */
static const int16_t areas[11][4] = {
	{ 46, 28, 124, 63 }, { 49, 19, 117, 61 }, { 50, 50, 120, 86 }, { 44, 40, 118, 79 },
	{ 43, 32, 119, 58 }, { 0, 0, 0, 0 }, { 52, 18, 139, 51 }, { 39, 20, 102, 58 },
	{ 22, 20, 90, 73 }, { 31, 11, 120, 91 }, { 42, 15, 109, 48 },
};

/* each kind's close button from the gump's corner (the original's CloseButtonOffsets; the
 * paperdoll's 23, 124): gump 2, its hot spot at its lower right, 21 pixels square */
static const int16_t close_at[11][2] = {
	{ 23, 42 }, { 23, 52 }, { 23, 63 }, { 23, 52 }, { 23, 44 }, { 0, 0 },
	{ 23, 51 }, { 23, 35 }, { 26, 115 }, { 23, 84 }, { 23, 36 },
};
#define CLOSE_GUMP 2

static struct Open {
	int in;                     /* e_held_'s in: a held container, or the world's */
	int16_t npc;                /* a paperdoll: its NPC's number; else -1 */
	int16_t stats;              /* a stats gump (the original's StatsGump): its NPC's number; else -1 */
	int16_t kind, gump;
	int16_t x, y;               /* its corner on the view */
	int n;                      /* its items, laid out */
	int16_t item[ITEMS], ix[ITEMS], iy[ITEMS];     /* (its hot spot from the gump's corner) */
	int16_t cx[ITEMS], cy[ITEMS];  /* the middle of each one's picture */
} open[E_PANELS];
static int nopen, picked, refused = -1;
static int carry = -1;          /* the hand's: the held item it carries (not laid out), or -1 */
static int hand_on;             /* the hand open (e_hand_)*/
static uint32_t changes;

/* What opens as a container (the original's Item_canBeOpened; not the spellbook, 761, which
 * has a gump of its own). */
int e_inv_opens(uint16_t tf)
{
	switch (tf & 0x3ff) {
	case 283: case 400: case 405: case 406: case 407: case 414: case 416: case 507: case 679:
	case 762: case 778: case 799: case 800: case 801: case 802: case 803: case 804: case 819:
	case 892:
		return 1;
	}
	return 0;
}

/* Its kind and gump (the original's ContainerGump::initialize). */
static void kind_of(int type, int16_t *kind, int16_t *gump)
{
	switch (type) {
	case 799: *kind = 0; *gump = 0; break;      /* unsealed box */
	case 802: *kind = 1; *gump = 9; break;      /* bag */
	case 801: *kind = 3; *gump = 10; break;     /* backpack */
	case 803: *kind = 4; *gump = 11; break;     /* basket */
	case 804: *kind = 6; *gump = 1; break;      /* crate */
	case 800: *kind = 7; *gump = 22; break;     /* chest */
	case 819: *kind = 8; *gump = 8; break;      /* barrel */
	case 405: *kind = 9; *gump = 26; break;     /* ship's hold */
	case 283: case 406: case 407: case 416: case 679:   /* desk, nightstand, drawers */
		*kind = 10; *gump = 27; break;
	default: *kind = 2; *gump = 53; break;
	}
}

/* Its contents laid out (the original's ItemGrid::place, row by row). */
/* where each slot sits on the paperdoll (the middle of what is worn there: the original's
 * PaperdollSlotOffsets) */
static const int16_t slot_at[12][2] = {
	{ 116, 24 }, { 116, 55 }, { 36, 55 }, { 116, 37 }, { 36, 24 }, { 36, 37 },
	{ 116, 70 }, { 36, 70 }, { 36, 10 }, { 116, 10 }, { 116, 85 }, { 77, 97 },
};

/* A paperdoll's: what is worn in each slot, in the middle of its place (one taking two slots
 * shown in the first). */
static void lay_out_worn(struct Open *o)
{
	o->n = 0;
	for (int sl = 0; sl <= 11 && o->n < ITEMS; sl++) {
		int i = e_held_in_slot(o->npc, sl);
		int16_t box[4] = { 0, 0, 0, 0 };
		if (i < 0 || i == carry || (sl == 2 && e_held_slot(i) == E_SLOT_BOTH_HANDS)
			|| (sl == 7 && e_held_slot(i) == E_SLOT_BOTH_GLOVES))
			continue;
		e_item_box(e_held_tf(i), box);
		int w = box[0] + box[1] + 1, h = box[2] + box[3] + 1;
		int x = slot_at[sl][0] + (w >> 1), y = slot_at[sl][1] + (h >> 1);    /* (the original's) */
		o->item[o->n] = (int16_t) i;
		o->ix[o->n] = (int16_t) x;
		o->iy[o->n] = (int16_t) y;
		o->cx[o->n] = slot_at[sl][0];
		o->cy[o->n] = slot_at[sl][1];
		o->n++;
	}
}

static void lay_out(struct Open *o)
{
	if (o->stats >= 0) {
		o->n = 0;
		return;
	}
	if (o->npc >= 0) {
		lay_out_worn(o);
		return;
	}
	const int16_t *a = areas[o->kind];
	int rw = a[2] - a[0], rh = a[3] - a[1];
	int column = 0, row = 0, row_h = 0, inset = 0;

	o->n = 0;
	for (int i = e_held_find(o->in, -1, -1, -1, -1); i >= 0 && o->n < ITEMS;
		i = e_held_find(o->in, -1, -1, -1, i)) {
		int16_t box[4] = { 0, 0, 0, 0 };
		if (e_held_in(i) != o->in || i == carry)
			continue;           /* (deeper: in one of its containers; in the hand) */
		int w = 0, h = 0, x, y;
		if (e_item_box(e_held_tf(i), box)) {
			w = box[0] + box[1] + 1;
			h = box[2] + box[3] + 1;
		}
		if (rw <= w || rh <= h) {
			x = w;
			y = h;
		} else
			for (;;) {
				x = column + w + inset;
				y = row + h + inset;
				if (rw < x) {
					x = w;
					row += row_h;
					y = row + h;
					row_h = 0;
				}
				if (rh >= y)
					break;
				row = column = row_h = 0;
				inset += 8;
				if (inset > rh || inset > rw)
					inset = 0;
			}
		if (y > row_h)
			row_h = y;
		column = x;
		o->item[o->n] = (int16_t) i;
		x += a[0];
		y += a[1];
		o->ix[o->n] = (int16_t) x;
		o->iy[o->n] = (int16_t) y;
		o->cx[o->n] = (int16_t) (x + (w ? (box[0] - box[1]) / 2 : 0));
		o->cy[o->n] = (int16_t) (y + (h ? (box[3] - box[2]) / 2 : 0));
		o->n++;
	}
}

static void check(void);

static int push(int in, int type)
{
	if (nopen == E_PANELS)
		return 0;
	struct Open *o = &open[nopen];
	o->in = in;
	o->npc = -1;
	o->stats = -1;
	kind_of(type, &o->kind, &o->gump);
	o->x = (int16_t) (16 + nopen * 24);
	o->y = (int16_t) (8 + nopen * 16);
	nopen++;
	picked = 0;
	refused = -1;
	changes++;
	return 1;
}

int e_inv_open_thing(const struct EThing *t)
{
	if (!e_inv_opens(t->tf))
		return 0;
	int d = e_container_fill(t);
	return d >= 0 && push(E_HELD_WORLD(d), t->tf & 0x3ff);
}

int e_inv_open_held(int i)
{
	return e_held_ok(i) && e_inv_opens(e_held_tf(i)) && push(i, e_held_tf(i) & 0x3ff);
}

int e_inv_open_paperdoll(int number)
{
	if (nopen == E_PANELS)
		return 0;
	struct Open *o = &open[nopen];
	o->in = E_HELD_ON(number);
	o->npc = (int16_t) number;
	o->stats = -1;
	o->kind = 2;
	/* the original's: the companions' own (1-10); the avatar's, a man's or a woman's (anyone
	 * else's the same, by the avatar) */
	o->gump = (int16_t) (number >= 1 && number <= 10 ? 58 + number : e_uc_avatar_male() ? 57 : 58);
	o->x = (int16_t) (16 + nopen * 24);
	o->y = (int16_t) (8 + nopen * 16);
	nopen++;
	picked = 0;
	refused = -1;
	changes++;
	return 1;
}

#define STATS_GUMP 47            /* the original's StatsGump (1406) */
#define STATS_BUTTON_GUMP 25    /* the paperdoll's button for it, at 123, 129 (its hot spot at its
                                 * lower right, 17 by 13) */
#define STATUS_GUMP 28          /* its status icons, frames 0-6 */
/* the paperdoll's other buttons (the original's InventoryGump's: each its hot spot at its lower
 * right): combat (46, the avatar's: on, off), the disk (24, the avatar's: the save menu), protect
 * (7: the party guards this one, its group's leader), the attack mode (12: its frame the mode) */
static const int16_t button[4][5] = {   /* gump, x, y, across, down */
	{ 46, 51, 100, 24, 22 }, { 24, 124, 114, 16, 12 }, { 7, 47, 110, 16, 8 }, { 12, 48, 131, 18, 18 },
};

static int index_of(int number);

/* Button b's frame on paperdoll o (-1: not on it). */
static int button_frame(const struct Open *o, int b)
{
	int k = index_of(o->npc);
	switch (b) {
	case 0: return o->npc == 0 ? e_combat_mode(-1) != 0 : -1;
	case 1: return o->npc == 0 ? 0 : -1;
	case 2: return kind_leader(1, -2) == o->npc;      /* (the party's leader) */
	case 3: return k >= 0 ? E_ATTACK_MODE(e_npc_more[k]) : -1;
	}
	return -1;
}

/* Button b pressed on paperdoll o (the original's InventoryGump::handle). */
static void press_button(struct Open *o, int b)
{
	int k = index_of(o->npc);
	switch (b) {
	case 0:
		e_combat_mode(!e_combat_mode(-1));
		break;
	case 1:
		e_inv_close();
		e_menu_open();
		break;
	case 2:
		/* (not while it protects; the party more than the avatar) */
		if (kind_leader(1, -2) == o->npc)
			kind_leader(1, -1);
		else if (k >= 0 && E_ATTACK_MODE(e_npc_more[k]) != 4 && e_uc_party_number(1) >= 0)
			kind_leader(1, o->npc);
		break;
	case 3:
		if (k >= 0) {
			/* the next, past protecting while it is guarded; the avatar's only nearest,
			 * weakest, strongest, defend and manual, the others' all but manual */
			int mode = (E_ATTACK_MODE(e_npc_more[k]) + 1) % 10;
			if (mode == 4 && kind_leader(1, -2) == o->npc)
				mode++;
			if (o->npc != 0 && mode == 9)
				mode = 0;
			else if (o->npc == 0 && (mode == 3 || mode == 4))
				mode = 5;
			else if (o->npc == 0 && mode >= 6 && mode <= 8)
				mode = 9;
			kind_default_mode(k, mode);
		}
		break;
	}
	changes++;
}

int e_inv_open_stats(int number)
{
	if (nopen == E_PANELS)
		return 0;
	struct Open *o = &open[nopen];
	o->in = -1;
	o->npc = -1;
	o->stats = (int16_t) number;
	o->kind = 5;                /* (no contents' area) */
	o->gump = STATS_GUMP;
	o->n = 0;
	o->x = (int16_t) (16 + nopen * 24);
	o->y = (int16_t) (8 + nopen * 16);
	nopen++;
	picked = 0;
	refused = -1;
	changes++;
	return 1;
}

void e_inv_avatar_key(void)
{
	/* the avatar's paperdoll; on one already, its stats (the original's Z); on those, the next
	 * party member's paperdoll; after the last, all shut */
	if (nopen > 0 && open[nopen - 1].npc >= 0) {
		int number = open[nopen - 1].npc;
		nopen--;
		e_inv_open_stats(number);
		return;
	}
	if (nopen > 0 && open[nopen - 1].stats >= 0) {
		int j = 0;
		while (e_uc_party_number(j) >= 0 && e_uc_party_number(j) != open[nopen - 1].stats)
			j++;
		int next = e_uc_party_number(j) >= 0 ? e_uc_party_number(j + 1) : -1;
		nopen--;
		if (next < 0)
			e_inv_close();
		else
			e_inv_open_paperdoll(next);
		return;
	}
	e_inv_open_paperdoll(0);
}

int e_inv_open_avatar(void)
{
	/* (no paperdoll yet: the backpack it carries) */
	for (int i = e_held_find(E_HELD_ON(0), 801, -1, -1, -1); i >= 0; i = e_held_find(E_HELD_ON(0), 801, -1, -1, i))
		if (e_held_in(i) == E_HELD_ON(0))
			return e_inv_open_held(i);
	return 0;
}

int e_inv_actionable(uint16_t tf)
{
	return e_inv_opens(tf) || e_usable(tf);
}

int e_inv_items(int *out, int most)
{
	if (nopen == 0)
		return 0;
	check();
	int n = open[nopen - 1].n < most ? open[nopen - 1].n : most;
	for (int k = 0; k < n; k++)
		out[k] = open[nopen - 1].item[k];
	return n;
}

int e_inv_picked(void)
{
	return nopen > 0 && open[nopen - 1].n > 0 ? open[nopen - 1].item[picked] : -1;
}

int e_inv_depth(void)
{
	return nopen;
}

int e_inv_refused(void)
{
	return refused;
}

int e_inv_active(void)
{
	return nopen > 0;
}

void e_inv_close(void)
{
	nopen = 0;
	changes++;
}

uint32_t e_inv_changes(void)
{
	return changes;
}

/* The gumps still there (a container used up, taken away: it and those over it shut), each
 * laid out again. */
static void check(void)
{
	for (int k = 0; k < nopen; k++) {
		int in = open[k].in;
		if (open[k].npc < 0 && in >= 0 && (!e_held_ok(in) || e_held_root(in) == E_HELD_LOOSE)) {
			nopen = k;
			break;
		}
	}
	for (int k = 0; k < nopen; k++)
		lay_out(&open[k]);
	if (nopen > 0 && picked >= open[nopen - 1].n)
		picked = open[nopen - 1].n > 0 ? open[nopen - 1].n - 1 : 0;
}

/* The "in" outside all of a gump's containers: the world's container, an NPC. */
static int root_of(const struct Open *o)
{
	return o->in >= 0 ? e_held_root(o->in) : o->in;
}

/* The nearest paperdoll under the top gump: its index, or -1. */
static int doll_under(void)
{
	for (int k = nopen - 2; k >= 0; k--)
		if (open[k].npc >= 0)
			return k;
	return -1;
}

/* Item i moved across (C): 0, or the pointer frame saying why not. On a paperdoll: taken off,
 * into what is worn on the back. From a container with a paperdoll under it: worn (from the
 * world's, first carried). From the world's container: to the avatar (its first container with
 * room). From a carried one: into the world's container under it. */
static int move_across(int i)
{
	struct Open *top = &open[nopen - 1];
	int r, d = doll_under();

	if (top->npc >= 0) {
		int bag = e_held_in_slot(top->npc, 0);
		if (bag < 0 || bag == i || !e_inv_opens(e_held_tf(bag)))
			return POINTER_NO;
		r = e_held_place(i, bag, 0);
	} else if (d >= 0) {
		r = e_held_wear(i, open[d].npc, e_uc_strength(open[d].npc));
	} else if (E_HELD_IS_WORLD(root_of(top)))
		r = e_held_place(i, E_HELD_ON(0), e_uc_strength(0));   /* to the avatar */
	else {
		/* into the world's container under it */
		int k = nopen - 2;
		while (k >= 0 && !E_HELD_IS_WORLD(root_of(&open[k])))
			k--;
		if (k < 0)
			return POINTER_NO;
		r = e_held_place(i, open[k].in, 0);
	}
	if (r == 0 && e_shape_class(e_held_tf(i) & 0x3ff) == 3 && e_held_slot(i) == E_SLOT_NONE) {
		/* a counted one joins a pile of its kind there (as the original's stacking) */
		int in = e_held_in(i), type = e_held_tf(i) & 0x3ff;
		int frame = e_held_frame_counts(type) >= 0 ? -1 : e_held_tf(i) >> 10 & 31;
		for (int k = e_held_find(in, type, -1, frame, -1); k >= 0; k = e_held_find(in, type, -1, frame, k))
			if (k != i && e_held_in(k) == in && e_held_slot(k) == E_SLOT_NONE
				&& e_held_quantity(k) + e_held_quantity(i) <= STACK_MOST) {
				e_held_set_quantity(k, e_held_quantity(k) + e_held_quantity(i));
				e_held_remove(i);
				break;
			}
	}
	return r == 0 ? 0 : r == 1 ? POINTER_HEAVY : r == 4 ? POINTER_FULL : POINTER_NO;
}

void e_inv_key(int key)
{
	if (nopen == 0)
		return;
	changes++;
	check();
	refused = -1;
	struct Open *top = &open[nopen - 1];
	int n = top->n;
	switch (key) {
	case E_KEY_BACK:
		nopen--;
		picked = 0;
		return;
	case E_KEY_LEFT:
		if (n > 0)
			picked = picked > 0 ? picked - 1 : n - 1;
		return;
	case E_KEY_RIGHT:
		if (n > 0)
			picked = picked + 1 < n ? picked + 1 : 0;
		return;
	case E_KEY_UP:
	case E_KEY_DOWN: {
		/* the nearest item above or below (its middle a few pixels or more up or down) */
		int best = -1, best_d = 0;
		for (int k = 0; k < n; k++) {
			int dy = top->cy[k] - top->cy[picked], dx = top->cx[k] - top->cx[picked];
			if (key == E_KEY_UP ? dy > -4 : dy < 4)
				continue;
			int d = (dy < 0 ? -dy : dy) * 2 + (dx < 0 ? -dx : dx);
			if (best < 0 || d < best_d) {
				best = k;
				best_d = d;
			}
		}
		if (best >= 0)
			picked = best;
		return;
	}
	}
	if (n == 0)
		return;
	int i = top->item[picked];
	if (key == E_KEY_NEXT) {
		if (e_inv_opens(e_held_tf(i)))
			e_inv_open_held(i);
		else if (!e_spell_open(i))
			e_talk_use_held(i);
	} else if (key == E_KEY_TAKE) {
		refused = move_across(i);
		if (refused == 0)
			refused = -1;
		check();
	}
}

/* An item's name as the original gives it (its ProduceItemDisplayName): TEXT.FLX's entry for
 * its type, or for its frame among section 2's (reagents, amulets, food, sextants, desk items);
 * "article/base/singular/plural", one without '/' all base; a counted one of more than one
 * "count base plural", else "article base singular". */
static void name_of_tf(uint16_t tf, int quantity, char *out, size_t room);

static void name_of(int i, char *out, size_t room)
{
	int type = e_held_tf(i) & 0x3ff;

	name_of_tf(e_held_tf(i), e_shape_class(type) == 3 ? e_held_quantity(i) : 0, out, room);
}

/* (the same for any item: its type-frame word, how many when counted) */
static void name_of_tf(uint16_t tf, int quantity, char *out, size_t room)
{
	char name[96], part[4][64];
	int type = tf & 0x3ff, frame = tf >> 10 & 31;
	int count = e_shape_class(type) == 3 ? quantity : 0;
	static const struct { int16_t type, count, first; } framed[4] = {
		{ 842, 8, 0 }, { 955, 3, 8 }, { 377, 32, 11 }, { 675, 21, 45 },
	};

	snprintf(name, sizeof name, "%.60s", e_text(0, type));
	for (int k = 0; k < 4; k++)
		if (framed[k].type == type)
			snprintf(name, sizeof name, "%.60s",
				e_text(2, framed[k].first + (frame < framed[k].count ? frame : framed[k].count - 1)));
	if (type == 650)
		snprintf(name, sizeof name, "%.60s", e_text(2, frame == 1 ? 43 : 44));
	memset(part, 0, sizeof part);
	if (strchr(name, '/') == NULL)
		snprintf(part[1], sizeof part[1], "%.60s", name);
	else {
		const char *p = name;
		for (int k = 0; k < 4 && p != NULL; k++) {
			const char *e = strchr(p, '/');
			size_t n = e ? (size_t) (e - p) : strlen(p);
			snprintf(part[k], sizeof part[k], "%.*s", (int) n, p);
			p = e ? e + 1 : NULL;
		}
	}
	if (count > 1)
		snprintf(out, room, "%d %.30s%.15s", count, part[1], part[3]);
	else
		snprintf(out, room, "%.15s%s%.30s%.15s", part[0], part[0][0] ? " " : "", part[1], part[2]);
}

/* Gump k's close button (its hot spot on the view): 1, or 0 when it has none. */
static int close_of(int k, int16_t *x, int16_t *y)
{
	const struct Open *o = &open[k];
	int doll = o->npc >= 0 || o->stats >= 0;    /* (both at 23, 124) */
	int cx = doll ? 23 : o->kind >= 0 && o->kind < 11 ? close_at[o->kind][0] : 0;
	int cy = doll ? 124 : o->kind >= 0 && o->kind < 11 ? close_at[o->kind][1] : 0;

	if (cx == 0 && cy == 0)
		return 0;
	*x = (int16_t) (o->x + cx);
	*y = (int16_t) (o->y + cy);
	return 1;
}

/* Gump k shut, those over it moving down. */
static void close_gump(int k)
{
	for (int j = k; j + 1 < nopen; j++)
		open[j] = open[j + 1];
	nopen--;
	picked = 0;
	changes++;
}

/* NPC number's index in the world's, or -1. */
static int index_of(int number)
{
	for (int k = 0; k < nnpc; k++)
		if (npc[k].number == number)
			return k;
	return -1;
}

/* A stats gump's own (the original's StatsGump::draw, font 2): its name in the middle at the top,
 * its numbers set right at 124, its state's icons along the foot. */
static void draw_stats(struct ESurface *frame, const struct Open *o)
{
	int k = index_of(o->stats);
	if (k < 0)
		return;
	const struct ENpc *p = &npc[k];
	char name[20], text[16];
	snprintf(name, sizeof name, "%.19s", p->name);
	e_draw_small(frame, (int16_t) (o->x + 47 - (e_small_width(name) >> 1) + 28), (int16_t) (o->y + 12), name);
	/* (intelligence as the original's Npc_getIntelligence has it: less for the curse, a charm,
	 * sleep) */
	int in = p->intelligence - (p->status & 0x0200 ? 3 : 0) - (p->status & 0x0100 ? 1 : 0)
		- (p->status & 0x0080 ? 1 : 0);
	uint32_t more = k < E_NPCS_MOST ? e_npc_more[k] : 0;
	static const uint8_t rows[10] = { 23, 32, 41, 52, 61, 72, 81, 92, 101, 110 };
	for (int r = 0; r < 10; r++) {
		switch (r) {
		case 0: snprintf(text, sizeof text, "%2d", e_uc_strength(o->stats)); break;
		case 1: snprintf(text, sizeof text, "%2d", p->dexterity); break;
		case 2: snprintf(text, sizeof text, "%2d", in); break;
		case 3: snprintf(text, sizeof text, "%2d", p->combat); break;
		case 4: snprintf(text, sizeof text, o->stats == 0 ? "%2d" : "n/a", p->magic); break;
		case 5: snprintf(text, sizeof text, "%2d", (int8_t) p->hit_points); break;
		case 6: snprintf(text, sizeof text, o->stats == 0 ? "%2d" : "n/a", p->mana); break;
		case 7: snprintf(text, sizeof text, "%6ld", (long) E_EXPERIENCE(more)); break;
		case 8: snprintf(text, sizeof text, "%2d", kind_level(k)); break;
		case 9: snprintf(text, sizeof text, "%2d", (int) (more >> 24)); break;
		}
		e_draw_small(frame, (int16_t) (o->x + 124 - e_small_width(text)), (int16_t) (o->y + rows[r]), text);
	}
	/* asleep, poisoned, charmed, hungry (food under 10), protected, cursed, paralysed */
	static const uint16_t bit[7] = { 0x0080, 0x2000, 0x0100, 0, 0x4000, 0x0200, 0x1000 };
	static const uint8_t icon_x[7] = { 42, 54, 68, 83, 97, 110, 125 };
	for (int i = 0; i < 7; i++)
		if ((p->status & bit[i]) || (i == 3 && E_FOOD(p) < 10))
			e_draw_gump(frame, STATUS_GUMP, i, (int16_t) (o->x + icon_x[i]), (int16_t) (o->y + 130), NULL, NULL);
}

void e_inv_draw(struct ESurface *frame)
{
	int16_t gumps[E_PANELS];

	if (nopen == 0 || e_spell_active())
		return;                 /* (the spellbook over them: its page in their room) */
	check();
	for (int k = 0; k < nopen; k++)
		gumps[k] = open[k].gump;
	if (!e_panels_load(gumps, nopen))
		return;
	for (int k = 0; k < nopen; k++) {
		struct Open *o = &open[k];
		int16_t w, h;
		if (e_panel_size(k, &w, &h)) {
			/* (within the view) */
			if (o->x + w > E_VIEW_W)
				o->x = (int16_t) (E_VIEW_W - w);
			if (o->y + h > E_VIEW_H)
				o->y = (int16_t) (E_VIEW_H - h);
		}
		e_draw_panel(frame, k, o->x, o->y);
		if (o->npc >= 0) {
			/* its load: stones carried of twice its strength (the original's, font 2) */
			char load[24];
			int w = e_held_weight(E_HELD_ON(o->npc));
			snprintf(load, sizeof load, "%02d/%02d", (w + 9) / 10, e_uc_strength(o->npc) * 2);
			e_draw_small(frame, (int16_t) (o->x + 77 - 12), (int16_t) (o->y + 126), load);
			e_draw_gump(frame, STATS_BUTTON_GUMP, 0, (int16_t) (o->x + 123), (int16_t) (o->y + 129), NULL, NULL);
			for (int b = 0; b < 4; b++) {
				int f = button_frame(o, b);
				if (f >= 0)
					e_draw_gump(frame, button[b][0], f, (int16_t) (o->x + button[b][1]), (int16_t) (o->y + button[b][2]),
						NULL, NULL);
			}
		}
		if (o->stats >= 0)
			draw_stats(frame, o);
		for (int j = 0; j < o->n; j++)
			e_draw_item(frame, e_held_tf(o->item[j]), (int16_t) (o->x + o->ix[j]), (int16_t) (o->y + o->iy[j]));
		if (o->npc >= 0) {
			/* one item in both hands, or both of slots 6 and 7: the original's marks (48) on the
			 * second slot */
			int h = e_held_in_slot(o->npc, 1), g = e_held_in_slot(o->npc, 6);
			if (h >= 0 && h == e_held_in_slot(o->npc, 2))
				e_draw_gump(frame, 48, 0, (int16_t) (o->x + slot_at[2][0]), (int16_t) (o->y + slot_at[2][1]), NULL, NULL);
			if (g >= 0 && g == e_held_in_slot(o->npc, 7))
				e_draw_gump(frame, 48, 1, (int16_t) (o->x + slot_at[7][0]), (int16_t) (o->y + slot_at[7][1]), NULL, NULL);
		}
		int16_t cx, cy;
		if (close_of(k, &cx, &cy))
			e_draw_gump(frame, CLOSE_GUMP, 0, cx, cy, NULL, NULL);
	}
	struct Open *top = &open[nopen - 1];
	if (hand_on)
		return;                 /* (the hand points instead) */
	if (top->n > 0) {
		/* the gauntlet on the item picked, its name under the gump */
		int16_t box[4], w, h;
		int i = top->item[picked];
		int x = top->x + top->ix[picked];
		int y = top->y + top->iy[picked];
		if (e_item_box(e_held_tf(i), box)) {
			/* (its finger at the picture's lower right, not over a small one) */
			x += box[0];
			y += box[3];
		}
		e_draw_pointer(frame, refused >= 0 ? refused : POINTER_HAND, (int16_t) x, (int16_t) y);
		char name[80];
		name_of(i, name, sizeof name);
		if (e_panel_size(nopen - 1, &w, &h)) {
			int ny = top->y + h + e_line_height();
			if (ny > E_VIEW_H - 2)
				ny = top->y - 2;
			e_draw_text(frame, top->x, (int16_t) ny, name, (int) sizeof name);
		}
	} else if (refused >= 0)
		e_draw_pointer(frame, refused, (int16_t) (top->x + 40), (int16_t) (top->y + 40));
}

/* ---- the hand (engine.h, e_hand_): the original's mouse on a pad. A pointer over the view and
 * the gumps; A takes what is under it and puts it down where it is next (the original's drag
 * and drop, by its rules: WorldGump, ContainerGump, InventoryGump); B puts back what it holds,
 * then closes it. ---- */

static int16_t hand_x, hand_y;  /* view pixels: the gauntlet's finger */
static int hand_said = -1;      /* a refusal's pointer frame, shown till the hand moves */
/* where what it carries came from: the world (put back there), else a held one, not moved
 * till it is put down */
static uint8_t from_world, from_z;
static int16_t from_x, from_y;
static uint8_t theft_told;      /* (the original's TheftReported: once while the hand is open) */
static struct EThing last_put;  /* (the last put into the world) */

/* Held item i now among what someone carries (the original's MarkItemOkayToTake): free to take,
 * it and what it holds; not so before and a theft told already, this one told too (hostile:
 * the original's, as it has it). */
static void mark_okay(int i)
{
	if (e_held_okay(i))
		return;
	if (theft_told) {
		int16_t x, y;
		uint8_t z;
		e_world_avatar_where(&x, &y, &z);
		kind_report_crime(E_HELD_REF + i, x, y, z, 1, 1, 1);
	}
	e_held_set_okay(i, 1);
}

/* An item not free to take put down in the world (the original's WorldGump drop): the theft
 * told, the first time while the hand is open. */
static void put_stolen(void)
{
	if (theft_told)
		return;
	theft_told = 1;
	kind_report_crime(e_thing_ref(&last_put), last_put.x, last_put.y, last_put.z, 1, 0, 1);
}

static int refuse(int frame)
{
	int16_t x, y;
	e_view_corner(&x, &y);
	e_sound(SOUND_NO, (int16_t) (x + E_VIEW_CELLS_X / 2), (int16_t) (y + E_VIEW_CELLS_Y / 2));
	hand_said = frame;
	changes++;
	return 0;
}

static int pointer_of(int r)
{
	return r == 1 ? POINTER_HEAVY : r == 4 ? POINTER_FULL : POINTER_NO;
}

/* A counted one just put in "in" joined to a pile of its kind there (as the original's
 * stacking; move_across's). */
static void stack(int i)
{
	if (e_shape_class(e_held_tf(i) & 0x3ff) != 3 || e_held_slot(i) != E_SLOT_NONE)
		return;
	int in = e_held_in(i), type = e_held_tf(i) & 0x3ff;
	int frame = e_held_frame_counts(type) >= 0 ? -1 : e_held_tf(i) >> 10 & 31;
	for (int k = e_held_find(in, type, -1, frame, -1); k >= 0; k = e_held_find(in, type, -1, frame, k))
		if (k != i && e_held_in(k) == in && e_held_slot(k) == E_SLOT_NONE
			&& e_held_quantity(k) + e_held_quantity(i) <= STACK_MOST) {
			e_held_set_quantity(k, e_held_quantity(k) + e_held_quantity(i));
			e_held_remove(i);
			return;
		}
}

/* The top gump under view pixel x, y: its index, or -1; and the item of it there (or -1). */
static int gump_at(int x, int y, int *item)
{
	*item = -1;
	for (int k = nopen - 1; k >= 0; k--) {
		struct Open *o = &open[k];
		int16_t w, h;
		if (!e_panel_size(k, &w, &h) || x < o->x || y < o->y || x >= o->x + w || y >= o->y + h)
			continue;
		for (int j = o->n - 1; j >= 0; j--) {
			int16_t box[4];
			int ix = o->x + o->ix[j], iy = o->y + o->iy[j];
			if (e_item_box(e_held_tf(o->item[j]), box) && x >= ix - box[1] && x <= ix + box[0]
				&& y >= iy - box[2] && y <= iy + box[3]) {
				*item = o->item[j];
				break;
			}
		}
		return k;
	}
	return -1;
}

/* The NPC whose number a mover is (0 the avatar), or -1. */
static int number_of_mover(int m)
{
	return m >= 0 ? e_world_mover_npc(m) : -1;
}

/* Held item i's contents moved into "in" (a world container's, the item taken up). */
static void contents_to(int from, int in)
{
	for (int k = e_held_find(from, -1, -1, -1, -1); k >= 0; k = e_held_find(from, -1, -1, -1, -1)) {
		if (e_held_place(k, in, 0) != 0) {
			e_held_remove(k);   /* (no room after all: not kept) */
		}
	}
}

/* Held item i put into the world at x, y, z with what it holds: 1. */
static int into_world(int i, int16_t x, int16_t y, uint8_t z)
{
	struct EThing put;
	if (!e_thing_put(e_held_tf(i), x, y, z, (uint8_t) e_held_byte(i), &put))
		return 0;
	e_thing_set_okay(&put, e_held_okay(i));     /* (a container's: its own flag with it) */
	if (e_held_find(i, -1, -1, -1, -1) >= 0) {
		int d = e_container_fill(&put);
		if (d >= 0)
			contents_to(i, E_HELD_WORLD(d));
	}
	e_held_remove(i);
	last_put = put;
	return 1;
}

int e_inv_lay(int i, int16_t x, int16_t y, uint8_t z)
{
	struct EThing was = last_put;
	int r = into_world(i, x, y, z);

	last_put = was;
	return r;
}

/* The world item t taken up: the loose held item it now is (what it held in it), or -1. */
static int out_of_world(const struct EThing *t)
{
	int q = e_thing_quality(t), d = e_inv_opens(t->tf) ? e_container_fill(t) : -1, free = e_thing_okay(t);
	if (!e_thing_remove(t))
		return -1;
	int i = e_held_add(t->tf, (uint8_t) (q < 0 ? 0 : q), E_HELD_LOOSE);
	if (i >= 0 && !free)
		e_held_set_okay(i, 0);
	if (i >= 0 && d >= 0)
		contents_to(E_HELD_WORLD(d), i);
	return i;
}

static void put_back(void)
{
	if (carry >= 0 && from_world && e_held_ok(carry))
		into_world(carry, from_x, from_y, from_z);
	carry = -1;
	from_world = 0;
	check();
}

/* A: what is under the hand taken up. */
static void take(void)
{
	int item, k = gump_at(hand_x, hand_y, &item);
	struct EThing t;
	int m;

	if (k >= 0) {
		if (item >= 0) {
			carry = item;
			from_world = 0;
		}
		return;
	}
	if (!e_pick(hand_x, hand_y, &t, &m) || m >= 0)
		return;                 /* (the ground, a person: nothing taken) */
	int type = t.tf & 0x3ff, family = e_shape_class(type);
	if (family == 0 || family == 7 || family == 9 || family == 12 || family == 13)
		return;                 /* (fixed, eggs, ships, people, monsters) */
	if (e_type_weight(type) == 0) {
		refuse(POINTER_HEAVY);
		return;
	}
	if (!e_world_reach(t.x, t.y, t.z)) {
		refuse(POINTER_FAR);
		return;
	}
	int i = out_of_world(&t);
	if (i < 0)
		return;
	carry = i;
	from_world = 1;
	from_x = t.x;
	from_y = t.y;
	from_z = t.z;
}

/* A again: what the hand carries put down where it is: 1, or 0 when it is refused (gone back,
 * the pointer saying why). */
static int put(void)
{
	int item, k = gump_at(hand_x, hand_y, &item), r;
	int i = carry;
	int16_t put_at_x = -1, put_at_y = -1;       /* (in the world: where it came down) */

	if (k >= 0) {
		struct Open *o = &open[k];
		if (o->stats >= 0) {
			put_back();         /* (a stats gump holds nothing) */
			return refuse(POINTER_NO);
		}
		if (o->npc >= 0)
			r = e_held_place(i, E_HELD_ON(o->npc), e_uc_strength(o->npc));     /* (worn if it can be) */
		else {
			int in = item >= 0 && item != i && e_inv_opens(e_held_tf(item)) ? item : o->in;
			int root = in >= 0 ? e_held_root(in) : in;
			r = e_held_place(i, in, E_HELD_IS_NPC(root) ? e_uc_strength(E_HELD_ON(0) - root) : 0);
		}
		if (r != 0) {
			put_back();
			return refuse(pointer_of(r));
		}
		if (E_HELD_IS_NPC(e_held_root(i)))
			mark_okay(i);       /* (in someone's pack, or worn) */
		stack(i);
	} else {
		struct EThing t;
		int m, hit = e_pick(hand_x, hand_y, &t, &m);
		int n = number_of_mover(m);
		if (hit && m >= 0 && n >= 0 && e_uc_in_party(n)) {
			/* to a party member: into its pack */
			r = e_held_place(i, E_HELD_ON(n), e_uc_strength(n));
			if (r != 0) {
				put_back();
				return refuse(pointer_of(r));
			}
			mark_okay(i);
			stack(i);
		} else if (hit && m < 0 && (t.tf & 0x3ff) == (e_held_tf(i) & 0x3ff)
			&& e_shape_class(t.tf & 0x3ff) == 3
			&& (e_held_frame_counts(t.tf & 0x3ff) >= 0 || (t.tf ^ e_held_tf(i)) == 0)
			&& (e_thing_quality(&t) & 0x7f) + e_held_quantity(i) <= STACK_MOST) {
			/* onto a pile of its kind: the two one pile there (the original's CanStackWith) */
			if (!e_world_reach(t.x, t.y, t.z)) {
				put_back();
				return refuse(POINTER_FAR);
			}
			int q = e_thing_quality(&t);
			if (!e_thing_remove(&t)) {
				put_back();
				return refuse(POINTER_NO);
			}
			e_held_set_quantity(i, (q & 0x7f) + e_held_quantity(i));
			int stolen = !e_held_okay(i);
			into_world(i, t.x, t.y, t.z);
			if (stolen)
				put_stolen();
			put_at_x = t.x;
			put_at_y = t.y;
		} else {
			/* onto what is under the hand (its top), else the ground there: the cell its hot
			 * spot, the hand's finger, is over */
			int z = 0;
			if (hit && m < 0)
				z = t.z + e_shape_height(t.tf & 0x3ff);
			else if (hit && m >= 0)
				z = t.z;
			int16_t vx, vy;
			e_view_corner(&vx, &vy);
			int16_t x = (int16_t) (vx + (hand_x + z * 4) / 8), y = (int16_t) (vy + (hand_y + z * 4) / 8);
			uint16_t tf = e_held_tf(i);
			if (z > 15 || !e_can_stand(tf, x, y, (uint8_t) z)) {
				put_back();
				return refuse(POINTER_NO);
			}
			if (!e_world_reach(x, y, (uint8_t) z)) {
				put_back();
				return refuse(POINTER_FAR);
			}
			int stolen = !e_held_okay(i);
			if (!into_world(i, x, y, (uint8_t) z)) {
				put_back();
				return refuse(POINTER_NO);
			}
			if (stolen)
				put_stolen();
			put_at_x = x;
			put_at_y = y;
		}
	}
	/* the eggs under it where it came down, else where it was taken from (the original's) */
	if ((put_at_x >= 0 && e_world_eggs_under(put_at_x, put_at_y)) || !from_world)
		;
	else
		e_world_eggs_under(from_x, from_y);
	carry = -1;
	from_world = 0;
	{
		int16_t vx, vy;
		e_view_corner(&vx, &vy);
		e_sound(SOUND_PUT, (int16_t) (vx + E_VIEW_CELLS_X / 2), (int16_t) (vy + E_VIEW_CELLS_Y / 2));
	}
	check();
	return 1;
}

/* The slider (the original's, as it asks when part of a pile is put somewhere else): how many
 * of the one carried, from all of them. */
static int sliding, slide_value, slide_typed = -1;

/* n of the pile carried put down where the hand is (the original's: a clone of n put there, the
 * rest left where it came from). */
static void put_some(int n)
{
	int total = e_held_quantity(carry);
	if (n <= 0) {
		put_back();
		return;
	}
	if (n >= total) {
		put();
		return;
	}
	int part = e_held_add(e_held_tf(carry), (uint8_t) ((e_held_byte(carry) & 0x80) | n), E_HELD_LOOSE);
	if (part < 0) {
		put_back();
		refuse(POINTER_NO);
		return;
	}
	e_held_set_quantity(part, n);
	e_held_set_quantity(carry, total - n);
	int rest = carry;
	uint8_t rest_world = from_world;
	carry = part;
	from_world = 0;
	if (!put()) {
		/* refused: the part back with the rest */
		e_held_set_quantity(rest, total);
		e_held_remove(part);
	}
	carry = rest;
	from_world = rest_world;
	put_back();
}

/* Whether putting down there asks how many: a pile of more than one, put anywhere but the
 * container it is in. */
static int asks_how_many(void)
{
	int item, k = gump_at(hand_x, hand_y, &item);
	if (e_shape_class(e_held_tf(carry) & 0x3ff) != 3 || e_held_quantity(carry) <= 1)
		return 0;
	if (k >= 0 && !from_world && open[k].npc < 0
		&& (item >= 0 && item != carry && e_inv_opens(e_held_tf(item)) ? item : open[k].in) == e_held_in(carry))
		return 0;
	return 1;
}

/* ---- the hand's clicks, as the original's left button: a click looks (the name barked over it;
 * on a gump's close button, the gump shut), a double click uses (UseAtPointer: opens, uses,
 * talks; a party member's paperdoll in combat), a drag takes (from where it was pressed) and
 * puts down where it is let go ---- */

static char hand_name[64];      /* a look at a gump's item: its name under the hand, so long */
static int hand_name_life;

void e_hand_look(void)
{
	int item, k = gump_at(hand_x, hand_y, &item);
	char name[64];
	struct EThing t;
	int m;

	if (k >= 0) {
		int16_t cx, cy;
		if (close_of(k, &cx, &cy) && hand_x <= cx && hand_x >= cx - 20 && hand_y <= cy && hand_y >= cy - 20) {
			close_gump(k);
			return;
		}
		const struct Open *o = &open[k];
		if (o->npc >= 0 && hand_x <= o->x + 123 && hand_x >= o->x + 123 - 16 && hand_y <= o->y + 129
			&& hand_y >= o->y + 129 - 12) {
			e_inv_open_stats(o->npc);       /* (its stats button) */
			return;
		}
		for (int b = 0; o->npc >= 0 && b < 4; b++) {
			int bx = o->x + button[b][1], by = o->y + button[b][2];
			if (button_frame(o, b) >= 0 && hand_x <= bx && hand_x >= bx - button[b][3] && hand_y <= by
				&& hand_y >= by - button[b][4]) {
				press_button(&open[k], b);
				return;
			}
		}
		if (item >= 0) {
			name_of(item, hand_name, sizeof hand_name);
			hand_name_life = 15 * TICK_BLANKS;
			changes++;
		}
		return;
	}
	if (!e_pick(hand_x, hand_y, &t, &m))
		return;                 /* (the ground: nothing said) */
	int type = t.tf & 0x3ff;
	int q = m < 0 && e_shape_class(type) == 3 ? e_thing_quality(&t) & 0x7f : 0;
	name_of_tf(t.tf, q, name, sizeof name);
	if (m >= 0)
		e_bark(m, name, 15 * TICK_BLANKS);
	else
		e_bark_item(t.tf, t.x, t.y, t.z, name, 15 * TICK_BLANKS);
}

void e_hand_use(void)
{
	int item, k = gump_at(hand_x, hand_y, &item);
	struct EThing t;
	int m;

	if (k >= 0) {
		if (item >= 0) {
			if (e_inv_opens(e_held_tf(item)))
				e_inv_open_held(item);
			else if (!e_spell_open(item))
				e_talk_use_held(item);
		}
		return;
	}
	if (!e_pick(hand_x, hand_y, &t, &m))
		return;
	if (m >= 0) {
		/* a person: the avatar or a party member in combat, its paperdoll; else spoken to (not
		 * fighting, within 3 levels) */
		int n = number_of_mover(m);
		int16_t ax, ay;
		uint8_t az;
		e_world_avatar_where(&ax, &ay, &az);
		if (n == 0 || (n > 0 && e_uc_in_party(n) && e_combat_mode(-1)))
			e_inv_open_paperdoll(n);
		else if (n > 0 && (t.z > az ? t.z - az : az - t.z) <= 3)
			e_talk_start(n);
		return;
	}
	if (!e_world_reach(t.x, t.y, t.z)) {
		refuse(POINTER_FAR);
		return;
	}
	int door = e_door_at(t.tf, t.x, t.y, t.z);
	if (door >= 0 && !e_door_toggle(door) && e_usable(t.tf)) {
		e_talk_use(&t);         /* (locked: its usecode says so) */
		return;
	}
	if (door >= 0)
		return;
	if (e_inv_opens(t.tf))
		e_inv_open_thing(&t);
	else
		e_talk_use(&t);
}

/* A drag begun where the hand was pressed (x, y): what is there taken up. */
void e_hand_grab(int x, int y)
{
	int16_t was_x = hand_x, was_y = hand_y;

	if (!hand_on || carry >= 0 || sliding)
		return;
	hand_x = (int16_t) x;
	hand_y = (int16_t) y;
	take();
	hand_x = was_x;
	hand_y = was_y;
	changes++;
}

/* Let go: what it carries put down where it is (a pile asking how many first). */
void e_hand_drop(void)
{
	if (!hand_on || carry < 0 || sliding)
		return;
	e_hand_key(E_KEY_NEXT);
}

/* The world's cell under the hand (its finger, at the level of what is there): 1. */
int e_hand_spot(int16_t *x, int16_t *y, uint8_t *z)
{
	struct EThing t;
	int m, hit = e_pick(hand_x, hand_y, &t, &m), lz = hit ? t.z : 0;
	int16_t vx, vy;

	e_view_corner(&vx, &vy);
	*x = (int16_t) (vx + (hand_x + lz * 4) / 8);
	*y = (int16_t) (vy + (hand_y + lz * 4) / 8);
	*z = (uint8_t) lz;
	return 1;
}

void e_hand_open(int x, int y)
{
	hand_on = 1;
	hand_x = (int16_t) x;
	hand_y = (int16_t) y;
	hand_said = -1;
	carry = -1;
	theft_told = 0;
	changes++;
}

int e_hand_active(void)
{
	return hand_on;
}

int e_hand_carrying(void)
{
	return carry;
}

int e_hand_sliding(void)
{
	return sliding;
}

void e_hand_where(int16_t *x, int16_t *y)
{
	*x = hand_x;
	*y = hand_y;
}

void e_hand_move(int dx, int dy)
{
	int x = hand_x + dx, y = hand_y + dy;
	if (dx == 0 && dy == 0)
		return;
	hand_x = (int16_t) (x < 0 ? 0 : x > E_VIEW_W - 1 ? E_VIEW_W - 1 : x);
	hand_y = (int16_t) (y < 0 ? 0 : y > E_VIEW_H - 1 ? E_VIEW_H - 1 : y);
	hand_said = -1;
	changes++;
}

void e_hand_key(int key)
{
	if (!hand_on)
		return;
	changes++;
	hand_said = -1;
	check();
	if (sliding) {
		int total = e_held_quantity(carry);
		if (key == E_KEY_NEXT || key == E_KEY_BACK) {
			sliding = 0;
			put_some(key == E_KEY_NEXT ? slide_value : 0);
		} else if (key >= E_KEY_DIGIT && key <= E_KEY_DIGIT + 9) {
			/* typed (the keypad, as the conversation's slider takes it) */
			int d = key - E_KEY_DIGIT, n = slide_typed < 0 ? d : slide_typed * 10 + d;
			if (n > total && slide_typed > 0)
				n = d;
			slide_typed = n;
			slide_value = n > total ? total : n;
			return;
		} else if (key == E_KEY_CLEAR)
			slide_value = 0;
		else {
			int step = key == E_KEY_UP || key == E_KEY_DOWN ? 10 : 1;
			slide_value += key == E_KEY_RIGHT || key == E_KEY_UP ? step : -step;
			slide_value = slide_value < 0 ? 0 : slide_value > total ? total : slide_value;
		}
		slide_typed = -1;
		return;
	}
	if (key == E_KEY_NEXT) {
		if (carry < 0)
			take();
		else if (asks_how_many()) {
			sliding = 1;
			slide_value = e_held_quantity(carry);
			slide_typed = -1;
		} else
			put();
	} else if (key == E_KEY_BACK) {
		if (carry >= 0)
			put_back();
		else
			hand_on = 0;
	}
}

/* The hand's own time going on (a look's name fading): blanks gone. */
void e_hand_age(int blanks)
{
	if (hand_name_life > 0 && (hand_name_life -= blanks) <= 0) {
		hand_name_life = 0;
		changes++;
	}
}

void e_hand_close(void)
{
	sliding = 0;
	put_back();
	hand_on = 0;
	changes++;
}

void e_hand_draw(struct ESurface *frame)
{
	if (!hand_on)
		return;
	if (carry >= 0 && e_held_ok(carry))
		e_draw_item(frame, e_held_tf(carry), hand_x, hand_y);
	e_draw_pointer(frame, hand_said >= 0 ? hand_said : POINTER_HAND, hand_x, hand_y);
	if (hand_name_life > 0 && hand_name[0]) {
		/* a gump item's name, under the hand (kept within the view) */
		int w = e_text_width(hand_name), x = hand_x - w / 2, y = hand_y + 18;
		x = x < 0 ? 0 : x + w > E_VIEW_W ? E_VIEW_W - w : x;
		e_draw_text(frame, (int16_t) x, (int16_t) (y > E_VIEW_H - 4 ? E_VIEW_H - 4 : y), hand_name, 63);
	}
	if (sliding)
		e_draw_slider(frame, 0, e_held_quantity(carry), slide_value);
}


/* ---- the spellbook (the original's Spellbook gump and casting, CanCastSpell, TryToCastSpell):
 * a circle a page, its eight spells' pictures (those the book has), how many times each can be
 * cast by the reagents the avatar carries, the bookmark on the last one cast. Cast, its circle
 * in mana (the caster's level as high), a reagent of each it needs taken from the avatar, the
 * gumps shut and the spell's function (0x640 on) run for the avatar, as when used.
 *
 * Not the original's (it has the mouse): the gauntlet on a spell, left and right across the
 * pages (a circle on past the page's edge), up and down the spells; A casts, B shuts the book.
 * A page turns as the original's turnTo: the side it goes to shows the new circle at once, the
 * text goes, the page-turn's four frames (gump 41) are drawn over the book, then the other side
 * turns too and the bookmark moves. A frame a draw, as the original's a screen copy. ---- */

#define BOOK_GUMP 43            /* its gumps: the book, the spells' pictures from 33 (frame the */
#define SPELL_GUMP 33           /* circle), the bookmark, the page corners */
#define MARK_GUMP 42
#define FLIP_GUMP 41            /* the page turning, 4 frames */
#define FLIP_DRAWS 1            /* draws each frame is shown (the Jaguar: ~2.5 blanks a draw) */
#define PREV_GUMP 44
#define NEXT_GUMP 45
#define REAGENT 842             /* its frame the reagent */

/* (the original's: the reagents each spell needs, a bit each) */
static const uint8_t spell_reagents[72] = {
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x38, 0x30, 0x44, 0x50, 0xc0, 0x80, 0x04, 0x30,
	0x82, 0x09, 0x81, 0x88, 0x38, 0xb0, 0x0b, 0xcf, 0x94, 0x70, 0x0e, 0xb8, 0x44, 0x0c, 0x07, 0x45,
	0x48, 0x89, 0x0b, 0x9c, 0x0b, 0x82, 0xce, 0x82, 0x45, 0x1a, 0xd1, 0x8b, 0x78, 0x06, 0xc1, 0x64,
	0x1c, 0xee, 0xc9, 0x83, 0x8e, 0x45, 0x61, 0x8a, 0x48, 0x85, 0xcb, 0xc9, 0x8e, 0x4d, 0x29, 0x78,
	0xff, 0x8e, 0x3e, 0x0f, 0xf0, 0x1a, 0x0d, 0x1a,
};

static int book = -1;           /* the held spellbook shown, or -1 */
static int book_page, book_pick;        /* the circle shown; the spell the gauntlet is on (0-7) */
static int book_said = -1;      /* a refusal's pointer, till the gauntlet moves */
static int flip_way, flip_drawn;        /* a page turning: 1 on, -1 back (0: none); draws so far */

/* How many times the avatar can cast it by the reagents it carries (255: it needs none). */
static int casts(int spell)
{
	int n = 255;

	for (int r = 0; r < 8; r++)
		if (spell_reagents[spell] >> r & 1) {
			int have = e_held_count(E_HELD_ON(0), REAGENT, -1, r);
			if (have < n)
				n = have;
		}
	return n;
}

int e_spell_can(int spell)
{
	int a = avatar_index(), circle = spell >> 3;

	return a >= 0 && spell >= 0 && spell < 72 && npc[a].mana >= circle && kind_level(a) >= circle && casts(spell) > 0;
}

int e_spell_cast(int spell)
{
	int a = avatar_index(), circle = spell >> 3;

	if (!e_spell_can(spell))
		return 0;
	for (int r = 0; r < 8; r++)
		if (spell_reagents[spell] >> r & 1) {
			int k = e_held_find(E_HELD_ON(0), REAGENT, -1, r, -1), n = e_held_quantity(k);
			if (n > 1)
				e_held_set_quantity(k, n - 1);
			else
				e_held_remove(k);
		}
	npc[a].mana = (uint8_t) (npc[a].mana - circle);
	e_uc_request_function(0x640 + spell, -356, 1);  /* (UC_AVATAR) */
	return 1;
}

int e_spell_open(int i)
{
	if (!e_held_ok(i) || (e_held_tf(i) & 0x3ff) != 761)
		return 0;
	int mark = e_book_mark(e_held_byte(i));
	book = i;
	book_page = mark >> 3;
	book_pick = mark & 7;
	book_said = -1;
	flip_way = 0;
	changes++;
	return 1;
}

int e_spell_active(void)
{
	return book >= 0 && e_held_ok(book) && (e_held_tf(book) & 0x3ff) == 761;
}

void e_spell_close(void)
{
	book = -1;
	changes++;
}

void e_spell_key(int key)
{
	if (!e_spell_active() || flip_way != 0)
		return;                 /* (turning: as the original's, nothing till it is done) */
	changes++;
	book_said = -1;
	switch (key) {
	case E_KEY_BACK:
		e_spell_close();
		return;
	case E_KEY_LEFT:
		if (book_pick >= 4)
			book_pick -= 4;
		else if (book_page > 0)
			book_page--, book_pick += 4, flip_way = -1, flip_drawn = 0;
		return;
	case E_KEY_RIGHT:
		if (book_pick < 4)
			book_pick += 4;
		else if (book_page < 8)
			book_page++, book_pick -= 4, flip_way = 1, flip_drawn = 0;
		return;
	case E_KEY_UP:
		book_pick = (book_pick & 4) | ((book_pick + 3) & 3);
		return;
	case E_KEY_DOWN:
		book_pick = (book_pick & 4) | ((book_pick + 1) & 3);
		return;
	case E_KEY_NEXT: {
		int q = e_held_byte(book), spell = book_page * 8 + book_pick;
		if (!e_book_has(q, spell))
			return;
		e_book_set_mark(q, spell);
		if (!e_spell_can(spell)) {
			int16_t x, y;
			e_view_corner(&x, &y);
			e_sound(SOUND_NO, (int16_t) (x + E_VIEW_CELLS_X / 2), (int16_t) (y + E_VIEW_CELLS_Y / 2));
			book_said = POINTER_NO;
			return;
		}
		e_spell_close();
		e_inv_close();
		e_spell_cast(spell);
		return;
	}
	}
}

#ifdef ENGINE_DESKTOP
/* A mouse's click on the open book (laid out as e_spell_draw lays it): a spell cast, a corner's
 * arrow the page turned; off the book, it shut. */
static int in_box(const int16_t r[4], int x, int y, int pad)
{
	return x >= r[0] - pad && y >= r[1] - pad && x < r[0] + r[2] + pad && y < r[1] + r[3] + pad;
}

void e_spell_click(int x, int y)
{
	int16_t w, h;
	static const int16_t page[1] = { BOOK_GUMP };

	if (!e_spell_active() || flip_way != 0 || !e_panels_load(page, 1) || !e_panel_size(0, &w, &h))
		return;
	int bx = (E_VIEW_W - w) / 2, by = (E_VIEW_H - h) / 2;
	if (x < bx || y < by || x >= bx + w || y >= by + h) {
		e_spell_key(E_KEY_BACK);
		return;
	}
	int16_t r[4];               /* (the arrows' 7 by 7 dog-ears taken 3 wider each way) */
	if (book_page > 0 && e_gump_box(PREV_GUMP, 0, (int16_t) (bx + 43), (int16_t) (by + 25), r) && in_box(r, x, y, 3)) {
		book_pick &= 3;         /* (on the left page: Left turns back) */
		e_spell_key(E_KEY_LEFT);
		return;
	}
	if (book_page < 8 && e_gump_box(NEXT_GUMP, 0, (int16_t) (bx + 137), (int16_t) (by + 25), r) && in_box(r, x, y, 3)) {
		book_pick |= 4;         /* (on the right page: Right turns on) */
		e_spell_key(E_KEY_RIGHT);
		return;
	}
	for (int i = 0; i < 8; i++) {
		/* a spell the book has: its label (the name and its picture, drawn by its hot spot) */
		if (!e_book_has(e_held_byte(book), book_page * 8 + i)
			|| !e_gump_box(SPELL_GUMP + i, book_page, (int16_t) (bx + (i >> 2) * 54 + 82),
				(int16_t) (by + (i & 3) * 17 + 40), r) || !in_box(r, x, y, 0))
			continue;
		book_pick = i;
		changes++;
		e_spell_key(E_KEY_NEXT);
		return;
	}
}
#endif

void e_spell_draw(struct ESurface *frame)
{
	int16_t w, h;

	if (!e_spell_active())
		return;
	static const int16_t page[1] = { BOOK_GUMP };
	if (!e_panels_load(page, 1) || !e_panel_size(0, &w, &h))
		return;
	int x = (E_VIEW_W - w) / 2, y = (E_VIEW_H - h) / 2, q = e_held_byte(book), mark = e_book_mark(q);
	/* a page turning: the side turned to shows the new circle, the other the old, no text */
	int turning = flip_way != 0 && flip_drawn < 4 * FLIP_DRAWS;
	int old_page = book_page - flip_way, shown = turning ? old_page : book_page;
	if (flip_way != 0 && !turning)
		flip_way = 0;
	e_panels_font(5);           /* (the original's SpellbookTextPrinter's) */
	e_text_font(5);
	e_draw_panel(frame, 0, (int16_t) x, (int16_t) y);
	if (book_page > 0)
		e_draw_gump(frame, PREV_GUMP, 0, (int16_t) (x + 43), (int16_t) (y + 25), NULL, NULL);
	if (book_page < 8)
		e_draw_gump(frame, NEXT_GUMP, 0, (int16_t) (x + 137), (int16_t) (y + 25), NULL, NULL);
	for (int i = 0; i < 8; i++) {
		int on = turning && (i >= 4) != (flip_way > 0) ? old_page : book_page, spell = on * 8 + i;
		if (e_book_has(q, spell))
			e_draw_gump(frame, SPELL_GUMP + i, on, (int16_t) (x + (i >> 2) * 54 + 82),
				(int16_t) (y + (i & 3) * 17 + 40), NULL, NULL);
	}
	if (turning) {
		/* the bookmark where it was, the page's frame over all (on: 3 to 0; back: 0 to 3) */
		int step = flip_drawn++ / FLIP_DRAWS;
		int right = mark / 8 < shown ? 0 : mark / 8 > shown ? 1 : (mark & 7) >= 4;
		e_draw_gump(frame, MARK_GUMP, mark / 8 == shown ? (mark & 3) + 1 : 0, (int16_t) (x + (right ? 119 : 71)),
			(int16_t) (y + 92), NULL, NULL);
		e_draw_gump(frame, FLIP_GUMP, flip_way > 0 ? 3 - step : step, (int16_t) (x + 87), (int16_t) (y + 15),
			NULL, NULL);
		changes++;              /* (drawn again next frame) */
		return;
	}
	/* then the text over them (as the original paints it): the circle across the pages' heads,
	 * how many times each can be cast */
	if (book_page > 0) {
		char t[24];
		snprintf(t, sizeof t, "%.20s", e_text(2, book_page + 69));
		e_draw_text(frame, (int16_t) (x + 60 - e_text_width(t) / 2), (int16_t) (y + 24), t, 20);
		snprintf(t, sizeof t, "%.20s", e_text(2, 69));
		e_draw_text(frame, (int16_t) (x + 115 - e_text_width(t) / 2), (int16_t) (y + 24), t, 20);
	}
	for (int i = 0; i < 8; i++) {
		int spell = book_page * 8 + i, n;
		if (spell >= 8 && e_book_has(q, spell) && (n = casts(spell)) != 0) {
			char t[8];
			snprintf(t, sizeof t, "%3d", n);
			e_draw_text(frame, (int16_t) (x + (i >> 2) * 54 + 71), (int16_t) (y + (i & 3) * 17 + 40), t, 4);
		}
	}
	/* the bookmark: on its spell's side of its page, else on the side towards it */
	int right = mark / 8 < book_page ? 0 : mark / 8 > book_page ? 1 : (mark & 7) >= 4;
	e_draw_gump(frame, MARK_GUMP, mark / 8 == book_page ? (mark & 3) + 1 : 0, (int16_t) (x + (right ? 119 : 71)),
		(int16_t) (y + 92), NULL, NULL);
	e_text_font(0);
	/* the gauntlet on the spell picked */
	e_draw_pointer(frame, book_said >= 0 ? book_said : POINTER_HAND, (int16_t) (x + (book_pick >> 2) * 54 + 90),
		(int16_t) (y + (book_pick & 3) * 17 + 48));
}
