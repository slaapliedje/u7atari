/* What each kind of schedule does (kinds.h), as the original's schedules do it.
 *
 * As the original, each kind is a set of numbered states run one a tick while the NPC is not
 * walking or showing a script; a kind may push another over itself (walk to the place, sit,
 * walk to an item, pause, loiter, ...), which runs until it pops, and then the one under it goes
 * on at its next state, the popped one's result (-1: it could not) to look at. A walk started
 * (start_path) and a script posted (poses, turns, waits, sounds, a tick each) end with the state
 * moved on, as the original's ContinueScheduleWalk and schedule scripts do. The states, ranges,
 * waits and chances are the original's (the decompilation's main/schedule/ files).
 *
 * Not yet: usecode (but what using shutters and lights does), held weapons and missiles (no
 * weapons drawn, so archery and fencing are the poses and sounds alone, and the arrows hit),
 * combat, waking to chase the avatar.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kinds.h"

/* things looked for */
#define T_BED 1011
#define T_BED_2 696
#define T_FUTON 312
#define T_FUTON_2 363
#define T_CHAIR 873
#define T_SEAT 292
#define T_PLATE 717
#define T_FOOD 377
#define T_DESK 283
#define T_DESK_2 407
#define T_BOOK 642
#define T_PATH 607
#define T_PODIUM 697
#define T_ICON 724
#define T_TOMBSTONE 715
#define T_TARGET 735
#define T_DUMMY 860

/* the original's pose frames */
#define ATTACK_NEAREST 0         /* the original's attack modes (its quality in combat) */
#define ATTACK_WEAKEST 1
#define ATTACK_STRONGEST 2
#define ATTACK_BERSERK 3
#define ATTACK_PROTECT 4         /* guarding its group's leader */
#define ATTACK_DEFEND 5
#define ATTACK_FLANK 6           /* round the foe's side, then defending */
#define ATTACK_FLEE 7            /* running from its oppressor */
#define ATTACK_RANDOM 8
#define ATTACK_MANUAL 9          /* (the avatar's: no blows of its own) */
#define F_STAND 0
#define F_READY 3
#define F_RAISE1 4
#define F_EXTEND1 5
#define F_THRUST1 6
#define F_RAISE2 7
#define F_EXTEND2 8
#define F_THRUST2 9
#define F_SIT 10
#define F_BEND 11
#define F_KNEEL 12
#define F_LIE 13
#define F_UP 14
#define F_OUT 15

/* script ops, each with its argument */
#define S_POSE 1                /* show frame n (a tick) */
#define S_FACE 2                /* face way n, 0-7 (a tick) */
#define S_WAIT 3                /* n ticks */
#define S_SOUND 4               /* sound n, at once */
#define S_LOOP 5                /* back to the mark (or the start) again, n times */
#define S_MARK 6                /* where a loop goes back to */
#define P(n) S_POSE, (n)
#define FACE(n) S_FACE, (n)
#define WAIT(n) S_WAIT, (n)
#define SOUND(n) S_SOUND, (n)

static const int8_t way_x[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
static const int8_t way_y[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };

static struct Level *cur(struct Doing *d)
{
	return &d->level[d->depth - 1];
}

static int chance(int n)       /* the original's RollChance: 1 in n */
{
	return rnd(n) == 0;
}

static int range(int lo, int hi)
{
	return lo + rnd(hi - lo + 1);
}

/* A path to a place picked within rx, ry cells of x, y, for one who asks again while told to
 * (start_path's 1): its route may be planned a part a step of the world, and the place picked
 * is kept till it is found, or found to have none. */
static int path_about(int i, int x, int y, int rx, int ry, int z, int limit)
{
	if (path_pending(i)) {
		x = doing[i].goal_x;
		y = doing[i].goal_y;
		z = doing[i].goal_z;
	} else {
		int dy = range(-ry, ry);

		x += range(-rx, rx);
		y += dy;
	}
	path_parts = 1;
	int r = start_path(i, x, y, z, limit);
	path_parts = 0;
	return r;
}

static void push(int i, int kind, int x, int y)
{
	struct Doing *d = &doing[i];

	if (d->depth == LEVELS)
		d->depth--;
	struct Level *l = &d->level[d->depth++];
	memset(l, 0, sizeof *l);
	l->kind = (uint8_t) kind;
	l->x = (int16_t) x;
	l->y = (int16_t) y;
}

static void pop(int i, int result)
{
	struct Doing *d = &doing[i];

	d->result = (int16_t) result;
	if (d->depth > 1) {
		d->depth--;
		cur(d)->state++;
	} else
		cur(d)->state = 0;      /* the outermost: from the start again */
}

/* NPC i now does kind alone, from its first state. */
static int attack_mode_for(int i);

static void set_kind(int i, int kind)
{
	struct Doing *d = &doing[i];

	d->depth = 0;
	d->attack_mode = (uint8_t) attack_mode_for(i);
	push(i, kind, -1, -1);
	if (kind == K_COMBAT)
		d->value = 0;           /* (its armour not yet worked out) */
}

static int show(int i)
{
	struct Doing *d = &doing[i];
	uint16_t tf = e_pose_frame(npc[i].tf & 0x3ff, d->dir, d->pose);

	if (npc[i].tf == tf)
		return 0;
	npc[i].tf = tf;
	return 1;
}

static void face(int i, int way)
{
	doing[i].dir = (uint8_t) (((way + 1) & 7) >> 1);
}

/* A script of (op, argument) pairs shown from the next tick; the state moves on. */
static void post(int i, const uint8_t *steps, int n)
{
	struct Doing *d = &doing[i];

	if (n > (int) sizeof d->script)
		n = (int) sizeof d->script;
	memcpy(d->script, steps, (size_t) n);
	d->script_len = (uint8_t) n;
	d->pc = 0;
	d->loops = 0;
	d->mark = 0;
	cur(d)->state++;
	d->wait = 1;
}
#define POST(i, ...) do { static const uint8_t s_[] = { __VA_ARGS__ }; post(i, s_, sizeof s_); } while (0)

static int run_script(int i)
{
	struct Doing *d = &doing[i];

	while (d->pc < d->script_len) {
		uint8_t op = d->script[d->pc], arg = d->script[d->pc + 1];
		d->pc += 2;
		switch (op) {
		case S_POSE:
			d->pose = arg;
			d->wait = TICK_BLANKS;
			return show(i);
		case S_FACE:
			face(i, arg);
			d->wait = TICK_BLANKS;
			return show(i);
		case S_WAIT:
			d->wait = (int16_t) (arg * TICK_BLANKS);
			return 0;
		case S_SOUND:
			e_sound(arg, npc[i].x, npc[i].y);
			break;
		case S_LOOP:
			if (d->loops < arg) {
				d->loops++;
				d->pc = d->mark;
			}
			break;
		case S_MARK:
			d->mark = d->pc;
			break;
		}
	}
	d->wait = 1;
	return 0;
}

/* NPC k says one of count lines from the text's barks (section 1), first on (the original's
 * barkOnItem, 15 of its ticks). */
#define BARK_BLANKS (15 * TICK_BLANKS)
static int in_view_slot(int k);

static void bark(int k, int first, int count)
{
	int s = in_view_slot(k);

	if (s)
		e_bark(s, e_text(1, first + rnd(count)), BARK_BLANKS);
}

/* Where NPC k is (the avatar's from the world step). */
static int avatar = -1;

static int in_view_slot(int k)
{
	return k == avatar ? 0 : in_slot(k);
}

int avatar_index(void)
{
	return avatar;
}

static void place_of(int k, int *x, int *y)
{
	if (k == avatar) {
		*x = me_x;
		*y = me_y;
	} else {
		*x = npc[k].x;
		*y = npc[k].y;
	}
}

/* The nearest of type within r cells of x, y (and of level z0 to z1; of two as near, the lower;
 * frame, unless -1) into t: 1; 0 for none. */
static int nearest(uint16_t type, int x, int y, int r, int z0, int z1, int frame, struct EThing *t)
{
	static struct EThing found[64];
	int n = e_things(type, (int16_t) (x - r), (int16_t) (y - r), (int16_t) (x + r), (int16_t) (y + r),
		found, 64), best = -1, best_far = 0;

	for (int k = 0; k < n; k++) {
		int far = far_of(x, y, found[k].x, found[k].y) * 16 + found[k].z;
		if (found[k].z < z0 || found[k].z > z1 || (frame >= 0 && (found[k].tf >> 10 & 31) != frame)
			|| (best >= 0 && far >= best_far))
			continue;
		best = k;
		best_far = far;
	}
	if (best < 0)
		return 0;
	*t = found[best];
	return 1;
}

#include "usespots.h"

/* A type-frame argument (as the original's TypeFrame): the frame counts when bit 15 is set. */
#define TF(type, frame) ((int16_t) ((type) | (frame) << 10 | 0x8000))
#define SPEC_TYPE(spec) ((uint16_t) ((spec) & 0x3ff))
#define SPEC_FRAME(spec) ((spec) & 0x8000 ? (spec) >> 10 & 31 : -1)

/* How many levels an item stands. */
static int height_of(uint16_t tf)
{
	struct EBody b;
	int h = 0;

	e_body(tf, &b);
	for (uint16_t l = b.levels; l; l >>= 1)
		h += l & 1;
	return h;
}

/* A spot NPC i could stand on to use t from (Operate::findUseSpot): 1, with it and the way to
 * face. With top (a type, else 0), one of it must fit on t's top ahead of the spot too. */
static int use_spot(int i, const struct EThing *t, int *x, int *y, int *z, int *way, uint16_t top)
{
	uint16_t type = t->tf & 0x3ff, tf = e_walk_frame(npc[i].tf & 0x3ff, 2, 0);
	int frame = t->tf >> 10 & 31, k, first, last;
	int8_t spot[4];

	if (type == T_CHAIR || type == T_SEAT || type == T_PODIUM) {
		first = 0;
		last = 1;
	} else {
		for (k = 0; k < USE_TYPES && use_types[k] != type; k++)
			;
		if (k == USE_TYPES)
			return 0;
		first = use_starts[k];
		last = use_starts[k + 1];
	}
	for (int j = first; j < last; j++) {
		if (type == T_CHAIR || type == T_SEAT) {    /* (a seat aboard: before it, its way, as BoardBargeSchedule) */
			spot[3] = (int8_t) ((frame & 3) * 2);
			spot[0] = way_x[spot[3]];
			spot[1] = way_y[spot[3]];
			spot[2] = 0;
		} else if (type == T_PODIUM) {
			if (frame != 0 && frame != 2)
				return 0;
			spot[0] = -1;
			spot[1] = (int8_t) -(frame == 2);
			spot[2] = 2;            /* this level alone */
			spot[3] = (int8_t) (frame ? 4 : 2);
		} else
			memcpy(spot, use_spots[j], 4);
		int zlo = t->z, zhi = t->z;
		if (spot[2] == -1)
			zlo = t->z - 2;
		else if (spot[2] == 1)
			zhi = t->z + 2;
		if (type == T_CHAIR || type == T_SEAT)
			zlo = zhi = t->z;
		zlo = zlo < 0 ? 0 : zlo;
		zhi = zhi > 15 ? 15 : zhi;
		*x = t->x + spot[0];
		*y = t->y + spot[1];
		*way = spot[3];
		if (!in_near_window(*x, *y))
			continue;
		for (*z = zlo; *z <= zhi; (*z)++) {
			if (!e_can_stand(tf, (int16_t) *x, (int16_t) *y, (uint8_t) *z))
				continue;
			if (top == 0 || e_can_stand(top, (int16_t) (*x + way_x[*way]), (int16_t) (*y + way_y[*way]),
				(uint8_t) (t->z + height_of(t->tf))))
				return 1;
		}
	}
	return 0;
}

/* d->result for a walk path_next_to began, and for one that ended blocked (told it next time) */
#define NEAR_WALK 0x7ffe
#define NEAR_BLOCKED (-2)

/* A walk to the free cell beside NPC (or the avatar) k nearest NPC i, in at most limit steps:
 * 1 when it is walking there (or already beside it, or it may try again), 0 when not. The state
 * stays as it is (the original's PathNextToItem). */
static int path_next_to(int i, int k, int limit)
{
	int tx, ty, best = -1, bx = 0, by = 0;
	uint16_t tf = e_walk_frame(npc[i].tf & 0x3ff, 2, 0);

	if (doing[i].result == NEAR_BLOCKED) {
		doing[i].result = -1;   /* the walk it began blocked (a locked door): none, as the original's */
		return 0;
	}
	place_of(k, &tx, &ty);
	if (far_of(npc[i].x, npc[i].y, tx, ty) <= 1)
		return 1;
	for (int w = 0; w < 8; w++) {
		int x = tx + way_x[w], y = ty + way_y[w], far = far_of(npc[i].x, npc[i].y, x, y);
		if ((best < 0 || far < best) && in_near_window(x, y)
			&& e_can_stand(tf, (int16_t) x, (int16_t) y, npc[i].z)) {
			best = far;
			bx = x;
			by = y;
		}
	}
	if (best < 0)
		return 0;
	int r = start_path(i, bx, by, npc[i].z, limit);
	if (r == 0) {
		cur(&doing[i])->state--;        /* walking ends it with the state moved on: undone */
		doing[i].result = NEAR_WALK;
	}
	return r != 2;
}

/* Another NPC in the cell way w from NPC i. */
static int npc_ahead(int i, int w)
{
	int x = npc[i].x + way_x[w & 7], y = npc[i].y + way_y[w & 7];

	if (me_x == x && me_y == y)
		return 1;
	for (int s = 1; s < E_MOVERS; s++)
		if (slot_npc[s] >= 0 && slot_npc[s] != i && npc[slot_npc[s]].x == x && npc[slot_npc[s]].y == y)
			return 1;
	return 0;
}

/* A step way w (0-7) as the original's StepItem: 1 when made. */
static int step(int i, int w)
{
	struct Doing *d = &doing[i];
	struct ENpc *p = &npc[i];

	face(i, w);
	if (e_step(e_walk_frame(p->tf & 0x3ff, d->dir, 0), &p->x, &p->y, &p->z, way_x[w & 7],
		way_y[w & 7]) != E_STEP_MADE)
		return 0;
	d->steps++;
	d->pose = 0;
	p->tf = e_walk_frame(p->tf & 0x3ff, d->dir, d->steps);
	d->wait = STEP_BLANKS;
	kind_stepped(i);
	return 1;
}

/* An NPC (not the avatar unless party) in front of NPC i, facing east or south, at random (the
 * original's ChooseNpcInFront): its index, or -1. */
static int npc_in_front(int i, int party)
{
	int x0, y0, x1, y1, n = 0, k;

	if (doing[i].dir == 1) {
		x0 = npc[i].x + 1, y0 = npc[i].y - 7, x1 = npc[i].x + 20, y1 = npc[i].y + 7;
	} else if (doing[i].dir == 2) {
		x0 = npc[i].x - 7, y0 = npc[i].y + 1, x1 = npc[i].x + 7, y1 = npc[i].y + 20;
	} else
		return -1;
	for (int pass = 0; pass < 2; pass++) {
		int pick = pass ? rnd(n) : -1;
		for (k = 0; k < nnpc; k++) {
			int x, y;
			if (k == i || (k == avatar && !party))
				continue;
			place_of(k, &x, &y);
			if (x < x0 || x > x1 || y < y0 || y > y1)
				continue;
			if (pass == 0)
				n++;
			else if (pick-- == 0)
				return k;
		}
		if (n == 0)
			return -1;
	}
	return -1;
}

/* ---- the kinds pushed by others ---- */

/* Walk to the place (WalkToScheduleSchedule): world.c's. */
static int goto_place(int i)
{
	struct Doing *d = &doing[i];

	if (npc[i].x == d->place_x && npc[i].y == d->place_y)
		pop(i, 0);
	else
		start_place(i);
	return 0;
}

/* Walk to the use spot of the nearest item x (a type-frame) within 25 cells (near one of y,
 * unless -1), and face it; pops its type (WalkToItemSchedule). The state's 0x80 (a put down's
 * second try): the nearest x itself, the item y carries fitting on top of it. */
static int goto_item(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t, a;
	int x, y, z, way, r, retry = 0;

	if (l->state & 0x80) {
		retry = 1;
		l->state &= 0x7f;
	}
	switch (l->state) {
	case 0:
		if (planned || searched) {
			if (retry)
				l->state |= 0x80;
			d->wait = 1;
			return 0;
		}
		searched = 1;
		if (l->y == -1 || retry ? !nearest(SPEC_TYPE(l->x), npc[i].x, npc[i].y, 25, 0, 15, SPEC_FRAME(l->x), &t)
			: !nearest(SPEC_TYPE(l->y), npc[i].x, npc[i].y, 25, 0, 15, SPEC_FRAME(l->y), &a)
				|| !nearest(SPEC_TYPE(l->x), a.x, a.y, 25, 0, 15, SPEC_FRAME(l->x), &t)) {
			pop(i, -1);
			return 0;
		}
		if (!use_spot(i, &t, &x, &y, &z, &way, retry ? SPEC_TYPE(l->y) : 0)
			|| (r = start_path(i, x, y, z, 100)) == 2) {
			pop(i, -1);
			return 0;
		}
		if (r == 1) {
			if (retry)
				l->state |= 0x80;
			d->wait = 1;
			return 0;
		}
		d->face8 = (uint8_t) way;
		l->state++;
		return 0;
	case 1:
		l->state++;
		return 0;
	case 2:
		if (d->result < 0) {
			pop(i, -1);
			return 0;
		}
		face(i, d->face8);
		l->state++;
		d->wait = TICK_BLANKS;
		return show(i);
	case 3:
		pop(i, SPEC_TYPE(l->x));
		return 0;
	}
	return 0;
}

/* Sit (DoWorkSit): a chair (else a seat) near an item of type x within 25 cells, or (x -1) one
 * within 12 cells picked at random, else the first that will do; in front of it, facing its way,
 * standing, bending, sitting. */
static int sit(int i)
{
	static struct EThing found[48];
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct ENpc *p = &npc[i];
	struct EThing a, t;
	int x, y, z, way, r = 2;

	switch (l->state) {
	case 0:
	case 4:
		if (planned || searched) {
			d->wait = 1;
			return 0;
		}
		searched = 1;
		if (l->state == 0 && l->x == -1) {
			l->state = 4;
			d->wait = 1;
			return 0;
		}
		for (int pass = 0; pass < 2; pass++) {
			uint16_t type = pass ? T_SEAT : T_CHAIR;
			int n;
			if (l->state == 0) {
				n = nearest((uint16_t) l->x, p->x, p->y, 25, 0, 15, -1, &a)
					&& nearest(type, a.x, a.y, 12, 0, 15, -1, &found[0]);
			} else
				n = e_things(type, (int16_t) (p->x - 12), (int16_t) (p->y - 12), (int16_t) (p->x + 12),
					(int16_t) (p->y + 12), found, 48);
			for (int k = n > 0 ? -1 : 0; k < n; k++) {
				/* first the one picked at random, then each in turn */
				t = found[k < 0 ? (l->state == 0 ? 0 : rnd(n)) : k];
				if (!use_spot(i, &t, &x, &y, &z, &way, 0))
					continue;
				r = start_path(i, x, y, t.z, 100);
				if (r == 1) {
					d->wait = 1;
					return 0;
				}
				if (r == 0) {
					d->face8 = (uint8_t) way;
					l->state = l->state == 0 ? 8 : 5;
					return 0;
				}
				if (l->state == 0)
					break;
			}
		}
		pop(i, -1);
		return 0;
	case 6:
		l->state = d->result < 0 ? 4 : 9;
		return 0;
	case 9:
		if (d->result < 0) {
			pop(i, -1);
			return 0;
		}
		face(i, d->face8);
		POST(i, P(F_STAND), WAIT(2), P(F_BEND), WAIT(2), P(F_SIT), WAIT(2));
		return show(i);
	case 10:
		pop(i, 0);
		return 0;
	}
	return 0;
}

/* Whether all the party but i sit aboard (the avatar sat, the others at their seats). */
static int party_seated(int i)
{
	for (int j = 0, n; (n = e_uc_party_number(j)) >= 0; j++) {
		int k = -1;
		for (int m = 0; m < nnpc && k < 0; m++)
			if (npc[m].number == n)
				k = m;
		if (k < 0 || k == i || (npc[k].status & 0x8000))
			continue;
		if (k == avatar ? doing[k].pose != F_SIT
			: !(doing[k].depth && cur(&doing[k])->kind == K_BOARD && cur(&doing[k])->state >= 6))
			return 0;
	}
	return 1;
}

/* All the party seated now: the barge's usecode (BargeUsable, 0x634, event 1, as the original's
 * BoardBargeSchedule asks for it when the last sits). */
static void seated(int i)
{
	if (party_seated(i))
		e_uc_request_function(0x634, -356, 1);
}

void kind_party_sit(int k, const struct EThing *seat)
{
	if (k < 0 || k == avatar)
		return;
	doing[k].use = *seat;
	stop_walk(k);
	set_kind(k, K_BOARD);
}

/* Boarding (BoardBargeSchedule): to the front of its seat, a few tries if the way is blocked,
 * facing its way, standing, bending, sitting; the last of the party to sit sets sail. */
static int board(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	int x, y, z, way, r;

	switch (l->state) {
	case 0:
		l->counter = 0;
		l->state = 1;
		return 0;
	case 1:
		if (!use_spot(i, &d->use, &x, &y, &z, &way, 0)) {
			l->state = 3;
			d->result = -1;
			return 0;
		}
		r = start_path(i, x, y, z, 100);
		if (r == 1) {
			d->wait = 1;
			return 0;
		}
		d->face8 = (uint8_t) way;
		if (r == 2) {
			d->result = -1;
			l->state = 3;
		} else
			l->state = 2;   /* (walking: its end moves it on) */
		return 0;
	case 3:
		if (d->result < 0) {
			if (l->counter < 3) {
				l->counter++;
				l->state = 1;
				push(i, K_PAUSE, 5, -1);
			} else {
				set_kind(i, K_FOLLOW);
				cur(d)->state = 1;
			}
			return 0;
		}
		l->state = 4;
		return 0;
	case 4:
		face(i, d->face8);
		POST(i, P(F_STAND), WAIT(2), P(F_BEND), WAIT(2), P(F_SIT), WAIT(2));
		return show(i);
	case 5:
		l->state = 6;
		seated(i);
		return 0;
	}
	return 0;
}

/* Pause x ticks. */
static int pause_kind(int i)
{
	struct Level *l = cur(&doing[i]);

	if (l->state == 0) {
		uint8_t s[2] = { S_WAIT, (uint8_t) (l->x > 255 ? 255 : l->x < 1 ? 1 : l->x) };
		post(i, s, 2);
	} else
		pop(i, 0);
	return 0;
}

/* Read (DoWorkRead): sit at a book, open it (frames in threes: the first shown while read), read
 * a while, stand up, shut it. */
static int find_book(int i, struct EThing *t)
{
	for (int k = 0; k <= 9; k++) {
		int w = (doing[i].dir * 2 + k) & 7, x = npc[i].x + way_x[w], y = npc[i].y + way_y[w];
		if (e_things(T_BOOK, (int16_t) x, (int16_t) y, (int16_t) x, (int16_t) y, t, 1))
			return 1;
	}
	return 0;
}

static int read_kind(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t;

	switch (l->state) {
	case 0:
		push(i, K_SIT, T_BOOK, -1);
		return 0;
	case 1:
		if (d->result < 0) {
			pop(i, -1);
			return 0;
		}
		if (find_book(i, &t) && (t.tf >> 10 & 31) % 3 != 0)
			e_thing_set(&t, (uint16_t) ((t.tf & ~(31u << 10)) | ((t.tf >> 10 & 31) / 3 * 3) << 10));
		{
			uint8_t s[2] = { S_WAIT, (uint8_t) range(25, 40) };
			post(i, s, 2);
		}
		return 0;
	case 2:
		POST(i, P(F_BEND), WAIT(2), P(F_STAND), WAIT(2));
		if (find_book(i, &t) && (t.tf >> 10 & 31) % 3 == 0)
			e_thing_set(&t, (uint16_t) (t.tf + (1u << 10)));
		return 0;
	case 3:
		pop(i, 0);
		return 0;
	}
	return 0;
}

/* Pay respects (DoWorkPayRespects): (with y, an item to leave, taken up first) walk to an item of
 * type x, (leave it there,) kneel a while, get up. */
static int pay_respects(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);

	switch (l->state) {
	case 0:
		if (l->y == -1)
			l->state++;
		else
			push(i, K_GRAB_ITEM, l->y, 1);
		return 0;
	case 1:
		push(i, K_GOTO_ITEM, l->x, -1);
		return 0;
	case 2:
		if (l->y == -1)
			l->state++;
		else
			push(i, K_DROP_ITEM, l->y, -1);
		return 0;
	case 3:
		if (d->result < 0) {
			pop(i, -1);
			return 0;
		}
		POST(i, P(F_STAND), WAIT(2), P(F_UP), WAIT(2), P(F_BEND), WAIT(2), P(F_KNEEL), WAIT(3),
			WAIT(40));
		return 0;
	case 4:
		POST(i, P(F_BEND), WAIT(2), P(F_UP), WAIT(2), P(F_STAND), WAIT(2));
		return 0;
	case 5:
		pop(i, 0);
		return 0;
	}
	return 0;
}

/* Tag (DoWorkTag): someone within 10 cells, walked up to; then maybe another. */
static int tag(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	int x, y, n = 0, pick;

	switch (l->state) {
	case 0:
		for (int k = 0; k < nnpc; k++) {
			place_of(k, &x, &y);
			n += far_of(npc[i].x, npc[i].y, x, y) <= 10;
		}
		if (n <= 1) {
			pop(i, -1);
			return 0;
		}
		pick = rnd(n);
		for (int k = 0; k < nnpc; k++) {
			place_of(k, &x, &y);
			if (far_of(npc[i].x, npc[i].y, x, y) <= 10 && pick-- == 0) {
				if (k == i)
					return 0;
				d->value = (int16_t) k;
				l->state++;
				return 0;
			}
		}
		return 0;
	case 1:
		if (!path_next_to(i, d->value, 30)) {
			pop(i, -1);
			return 0;
		}
		place_of(d->value, &x, &y);
		if (far_of(npc[i].x, npc[i].y, x, y) <= 1)
			l->state = 3;
		return 0;
	case 3:
		place_of(d->value, &x, &y);
		if (far_of(npc[i].x, npc[i].y, x, y) <= 2) {
			bark(i, 128, 5);            /* "Catch me if thou canst!", "Tag!  Thou art it!" */
			l->state = 4;
		} else
			l->state = 1;
		return 0;
	case 4:
		POST(i, P(F_STAND), WAIT(5));
		return show(i);
	case 5:
		if (chance(4))
			pop(i, 0);
		else
			l->state = 0;
		return 0;
	}
	return 0;
}

/* Fencing (DoWorkFencing): to the dummy, swinging at it (the sword's sounds, 2 and 4). */
static int fencing(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);

	switch (l->state) {
	case 0:
		push(i, K_READY_HAND, 602, 1);
		return 0;
	case 1:
		push(i, K_GOTO_ITEM, T_DUMMY, -1);
		return 0;
	case 2:
		if (d->result < 0)
			pop(i, -1);
		else
			l->state++;
		return 0;
	case 3:
		if (chance(2))
			POST(i, P(F_READY), WAIT(1), P(F_RAISE1), WAIT(1), SOUND(2), P(F_EXTEND1), WAIT(1),
				P(F_THRUST1), SOUND(4), WAIT(2), P(F_READY), WAIT(4));
		else
			POST(i, P(F_READY), WAIT(1), P(F_RAISE2), WAIT(1), SOUND(2), P(F_EXTEND2), WAIT(1),
				P(F_THRUST2), SOUND(4), WAIT(4), P(F_READY), WAIT(4));
		return 0;
	case 4:
		if (chance(3))
			pop(i, 0);
		else
			l->state = 3;
		return 0;
	}
	return 0;
}

/* Archery (DoWorkArchery): to the target, its arrows pulled out (its frame back, one a turn),
 * fourteen steps east, turned west, shooting till the arrows (1 to 3) are gone; each hit shows
 * on the target. (No bow drawn, no arrow flying.) */
static int archery(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t;
	int frame;

	switch (l->state) {
	case 0:
		l->state++;
		return 0;
	case 1:
		push(i, K_GOTO_ITEM, T_TARGET, -1);
		return 0;
	case 2:
		if (d->result < 0)
			pop(i, -1);
		else
			l->state++;
		return 0;
	case 3:
		if (nearest(T_TARGET, npc[i].x, npc[i].y, 4, 0, 15, -1, &t) && (t.tf >> 10 & 31) != 0) {
			d->toggle = (t.tf >> 10 & 31) % 3 == 1;
			POST(i, P(F_READY), WAIT(2), P(F_RAISE1), WAIT(1), P(F_EXTEND1), WAIT(2), P(F_THRUST1),
				WAIT(2));
		} else
			l->state = 5;
		return show(i);
	case 4:
		if (nearest(T_TARGET, npc[i].x, npc[i].y, 4, 0, 15, -1, &t)) {
			frame = d->toggle ? 0 : (t.tf >> 10 & 31) - 1;
			e_thing_set(&t, (uint16_t) ((t.tf & ~(31u << 10)) | (uint16_t) frame << 10));
			l->state = frame == 0 ? 5 : 3;
		} else
			l->state = 5;
		return 0;
	case 5:
		push(i, K_READY_HAND, 597, 1);
		return 0;
	case 6:
		/* arrows: one to three, as the original makes them */
		frame = rnd(10);
		l->counter = (uint8_t) (frame < 2 ? 1 : frame < 5 ? 2 : 3);
		l->state++;
		return 0;
	case 7:
		d->value = 0;
		l->state++;
		return 0;
	case 8:
		if (d->value == 14) {
			l->state++;
			return 0;
		}
		if (step(i, 2)) {
			d->value++;
			return 1;
		}
		if (chance(5) || !npc_ahead(i, 2))
			pop(i, -1);
		else {
			bark(i, 93, 3);             /* "Step aside so that I can practice!" */
			uint8_t s[2] = { S_WAIT, 15 };
			post(i, s, 2);
			l->state = 8;
		}
		return 0;
	case 9:
		d->toggle = 0;
		POST(i, FACE(6), WAIT(5));
		return 0;
	case 10:
		if (!e_things(T_TARGET, (int16_t) (npc[i].x - 17), (int16_t) (npc[i].y + 1), npc[i].x,
			(int16_t) (npc[i].y + 1), &t, 1)) {
			pop(i, -1);
			return 0;
		}
		if (d->toggle) {
			/* the last arrow hit: one more in the target */
			d->toggle = 0;
			frame = t.tf >> 10 & 31;
			if (frame == 0)
				frame = rnd(8) * 3 + 1;
			else if (frame % 3 != 0)
				frame++;
			e_thing_set(&t, (uint16_t) ((t.tf & ~(31u << 10)) | (uint16_t) frame << 10));
		}
		if (l->counter == 0) {
			if (chance(3))
				pop(i, 0);
			else
				l->state = 0;
			return 0;
		}
		l->counter--;
		d->toggle = 1;
		POST(i, P(F_READY), WAIT(1), P(F_RAISE1), WAIT(1), P(F_EXTEND1), WAIT(1), P(F_READY),
			WAIT(2));
		l->state = 10;
		return 0;
	}
	return 0;
}

/* ---- carrying ---- */

/* The item NPC i carries that is spec (a type-frame), or -1. */
static int held_find(int i, int spec)
{
	for (int k = 0; k < 4; k++) {
		uint16_t tf = doing[i].held[k];
		if (tf != 0 && (tf & 0x3ff) == SPEC_TYPE(spec)
			&& (SPEC_FRAME(spec) < 0 || (tf >> 10 & 31) == SPEC_FRAME(spec)))
			return k;
	}
	return -1;
}

static int held_free(int i)
{
	for (int k = 0; k < 4; k++)
		if (doing[i].held[k] == 0)
			return 1;
	return 0;
}

/* A frame within type's (the original's ClampShapeFrame). */
static int clamp_frame(uint16_t type, int frame)
{
	int n = e_shape_frames(type);

	return frame >= n ? (n > 0 ? n - 1 : 0) : frame;
}

/* NPC i carries a new item (the original's CreateCarriedItem): its slot, or -1. */
static int held_add(int i, uint16_t tf)
{
	for (int k = 0; k < 4; k++)
		if (doing[i].held[k] == 0) {
			doing[i].held[k] = tf;
			return k;
		}
	return -1;
}

static uint16_t spec_tf(int spec)
{
	return (uint16_t) (SPEC_TYPE(spec) | (SPEC_FRAME(spec) < 0 ? 0 : SPEC_FRAME(spec)) << 10);
}

/* Where NPC i could put an item of type down beside it, the way it faces first (FindDropSpot):
 * 1, with the way and the level. */
static int drop_spot(int i, uint16_t type, int *way, int *z)
{
	for (int pass = 0; pass < 2; pass++)
		for (int h = 0; h < 3; h++)
			for (int k = 0; k < 4; k++) {
				int w = pass ? 1 + 2 * k : (doing[i].dir * 2 + 2 * k) & 7;
				if (e_can_stand(type, (int16_t) (npc[i].x + way_x[w]), (int16_t) (npc[i].y + way_y[w]),
					(uint8_t) (npc[i].z + h))) {
					*way = w;
					*z = npc[i].z + h;
					return 1;
				}
			}
	return 0;
}

/* Pick up an item x (a type-frame): walked to and taken; with y 1, one made when none is found
 * (PickUpItemSchedule). */
static int grab_item(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t;

	switch (l->state) {
	case 0:
		if (held_find(i, l->x) >= 0)
			pop(i, 0);
		else
			push(i, K_GOTO_ITEM, l->x, -1);
		return 0;
	case 1:
		if (d->result < 0) {
			pop(i, l->y == 1 && held_add(i, spec_tf(l->x)) >= 0 ? 0 : -1);
			return 0;
		}
		if (nearest(SPEC_TYPE(l->x), npc[i].x, npc[i].y, 8, 0, 15, SPEC_FRAME(l->x), &t)
			&& t.z >= npc[i].z + 2) {
			l->counter = 1;
			POST(i, P(F_STAND), WAIT(1), P(F_READY), WAIT(2));
		} else {
			l->counter = 0;
			POST(i, P(F_STAND), WAIT(2), P(F_BEND), WAIT(2));
		}
		return 0;
	case 2:
		if (held_free(i)
			&& nearest(SPEC_TYPE(l->x), npc[i].x, npc[i].y, 8, 0, 15, SPEC_FRAME(l->x), &t)
			&& e_thing_remove(&t)) {
			held_add(i, t.tf);
			l->state++;
		} else
			pop(i, -1);
		return 0;
	case 3:
		if (l->counter)
			POST(i, P(F_READY), WAIT(1), P(F_STAND), WAIT(2));
		else
			POST(i, P(F_BEND), WAIT(2), P(F_STAND), WAIT(2));
		return 0;
	case 4:
		pop(i, 0);
		return 0;
	}
	return 0;
}

/* Put down the item x it carries: beside it (y -1), else on the item y, walked to
 * (PutDownItemSchedule; its sound, 18). */
static int drop_item(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t;
	int way, z, k;

	switch (l->state) {
	case 0:
		l->counter = l->y != -1;
		if (l->y != -1) {
			l->state = 4;
			return 0;
		}
		k = held_find(i, l->x);
		if (k < 0 || !drop_spot(i, d->held[k], &way, &z)) {
			pop(i, -1);
			return 0;
		}
		face(i, way & 6);
		l->y = (int16_t) z;
		d->value = (int16_t) way;
		if (npc[i].z + 2 <= z)
			POST(i, P(F_STAND), WAIT(1), P(F_READY), WAIT(2));
		else
			POST(i, P(F_STAND), WAIT(2), P(F_BEND), WAIT(2));
		return show(i);
	case 1: {
		int x = npc[i].x + way_x[d->value & 7], y = npc[i].y + way_y[d->value & 7];
		k = held_find(i, l->x);
		if (k >= 0 && e_can_stand(d->held[k], (int16_t) x, (int16_t) y, (uint8_t) l->y)
			&& e_thing_add(d->held[k], (int16_t) x, (int16_t) y, (uint8_t) l->y, NULL)) {
			d->held[k] = 0;
			e_sound(18, (int16_t) x, (int16_t) y);
			l->state++;
		} else
			pop(i, -1);
		return 0;
	}
	case 2:
		if (l->counter && l->y >= npc[i].z + 2)
			POST(i, P(F_READY), WAIT(1), P(F_STAND), WAIT(2));
		else
			POST(i, P(F_BEND), WAIT(2), P(F_STAND), WAIT(2));
		return 0;
	case 3:
		pop(i, 0);
		return 0;
	case 4:
		push(i, K_GOTO_ITEM, l->y, l->x);
		cur(d)->state = 0x80;   /* its second try: the item carried fitting on top */
		return 0;
	case 5:
		if (d->result < 0 || !nearest(SPEC_TYPE(l->y), npc[i].x, npc[i].y, 8, 0, 15, SPEC_FRAME(l->y), &t)) {
			pop(i, -1);
			return 0;
		}
		l->y = (int16_t) (t.z + height_of(t.tf));
		d->value = (int16_t) (d->dir * 2);
		if (l->y >= npc[i].z + 2)
			POST(i, P(F_STAND), WAIT(2), P(F_READY), WAIT(1));
		else
			POST(i, P(F_STAND), WAIT(2), P(F_BEND), WAIT(2));
		l->state = 1;
		return 0;
	}
	return 0;
}

/* Carry an item x to an item y: taken up (made if none is found), put on it (CarryItemSchedule). */
static int move_item(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);

	switch (l->state) {
	case 0:
		l->state = held_find(i, l->x) >= 0 ? 1 : 5;
		return 0;
	case 1:
		push(i, K_DROP_ITEM, l->x, l->y);
		return 0;
	case 2:
		pop(i, d->result < 0 ? -1 : 0);
		return 0;
	case 5:
		push(i, K_GRAB_ITEM, l->x, 1);
		return 0;
	case 6:
		if (held_find(i, l->x) >= 0)
			l->state = 1;
		else
			pop(i, -1);
		return 0;
	}
	return 0;
}

/* ---- the items' scripts (the original's PostScriptToItem): frames, waits, sounds, a tick each
 * but the sounds ---- */

#define I_FRAME 1
#define I_WAIT 2
#define I_SOUND 3
#define I_NEXT 4                /* the next frame, round to the first */
#define I_NEXT_MAX 5            /* the next frame, but not past the last */
#define I_PREV_MIN 6            /* the frame before, but not before the first */
#define I_MARK 7
#define I_LOOP 8                /* back to the mark (or the start), n times */
#define THING_SCRIPTS 16

static struct ThingScript {
	struct EThing t;
	uint8_t on, pc, len, mark, loops;
	int16_t wait;
	uint8_t s[48];
} thing_scripts[THING_SCRIPTS];

/* A script for item t (one it had given way); nothing for none. */
static void post_thing(const struct EThing *t, const uint8_t *steps, int n, int found)
{
	struct ThingScript *o = NULL;

	if (!found)
		return;
	for (int k = 0; k < THING_SCRIPTS && o == NULL; k++)
		if (thing_scripts[k].on && thing_scripts[k].t.x == t->x && thing_scripts[k].t.y == t->y
			&& thing_scripts[k].t.z == t->z && (thing_scripts[k].t.tf & 0x3ff) == (t->tf & 0x3ff))
			o = &thing_scripts[k];
	for (int k = 0; k < THING_SCRIPTS && o == NULL; k++)
		if (!thing_scripts[k].on)
			o = &thing_scripts[k];
	if (o == NULL)
		return;
	o->t = *t;
	o->on = 1;
	o->pc = o->mark = o->loops = 0;
	o->wait = 0;
	o->len = (uint8_t) (n > (int) sizeof o->s ? (int) sizeof o->s : n);
	memcpy(o->s, steps, o->len);
}
#define THING(t, found, ...) do { static const uint8_t s_[] = { __VA_ARGS__ }; \
	post_thing(t, s_, sizeof s_, found); } while (0)

/* Items to be taken away in so many ticks (the original's SCRIPT_WAIT n, SCRIPT_REMOVE: an
 * arrival's fire); when full, the one soonest due taken away early. */
#define FADES 24
static struct {
	struct EThing t;
	int16_t wait;
} fades[FADES];

static void fade(const struct EThing *t, int ticks)
{
	int k = 0, best = 0;

	for (; k < FADES && fades[k].t.tf != 0; k++)
		if (fades[k].wait < fades[best].wait)
			best = k;
	if (k == FADES) {
		k = best;
		e_thing_remove(&fades[k].t);    /* (full: the one soonest due taken away now) */
	}
	fades[k].t = *t;
	fades[k].wait = (int16_t) (ticks * TICK_BLANKS);
}

void kind_things(int blanks)
{
	for (int k = 0; k < FADES; k++)
		if (fades[k].t.tf != 0 && (fades[k].wait = (int16_t) (fades[k].wait - blanks)) <= 0) {
			e_thing_remove(&fades[k].t);
			fades[k].t.tf = 0;
		}
	static int16_t sweep;
	if ((sweep = (int16_t) (sweep - blanks)) <= 0) {
		/* the temporary items (an arrival's fire and dust) gone once outside the chunks held */
		int16_t x0, y0, x1, y1;
		sweep = 10 * TICK_BLANKS;
		e_near_window(&x0, &y0, &x1, &y1);
		e_temporaries_sweep(x0, y0, x1, y1);
	}
	for (int k = 0; k < THING_SCRIPTS; k++) {
		struct ThingScript *o = &thing_scripts[k];
		if (!o->on)
			continue;
		o->wait = (int16_t) (o->wait - blanks);
		while (o->on && o->wait <= 0) {
			if (o->pc >= o->len) {
				o->on = 0;
				break;
			}
			uint8_t op = o->s[o->pc], arg = o->s[o->pc + 1];
			int frame = o->t.tf >> 10 & 31, n = e_shape_frames(o->t.tf & 0x3ff), to = -1;
			o->pc += 2;
			switch (op) {
			case I_FRAME: to = arg; break;
			case I_NEXT: to = n > 0 ? (frame + 1) % n : 0; break;
			case I_NEXT_MAX: to = frame + 1 < n ? frame + 1 : frame; break;
			case I_PREV_MIN: to = frame > 0 ? frame - 1 : 0; break;
			case I_WAIT: o->wait = (int16_t) (o->wait + arg * TICK_BLANKS); break;
			case I_SOUND: e_sound(arg, o->t.x, o->t.y); break;
			case I_MARK: o->mark = o->pc; break;
			case I_LOOP:
				if (o->loops < arg) {
					o->loops++;
					o->pc = o->mark;
				}
				break;
			}
			if (to >= 0) {
				if (to != frame && !e_thing_set(&o->t, (uint16_t) ((o->t.tf & ~(31u << 10)) | (uint16_t) to << 10)))
					o->on = 0;      /* gone */
				o->wait = (int16_t) (o->wait + TICK_BLANKS);
			}
		}
	}
}

/* Fill a bucket (DoWorkFillBucket): the bucket taken (made if none), at the trough (x), or the
 * well (x), or (x -1) the trough unless it is empty; the bucket full (frame 1). */
static int fill_bucket(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t;
	int k, found;

	switch (l->state) {
	case 0:
		if (held_find(i, 810) >= 0)
			l->state++;
		else
			push(i, K_GRAB_ITEM, 810, 1);
		return 0;
	case 1: {
		int type = l->x == 719 || l->x == 470 ? l->x : 719;
		if (l->x != 719 && l->x != 470 && (!nearest(719, npc[i].x, npc[i].y, 25, 0, 15, -1, &t)
			|| (t.tf >> 10 & 31) == 0))
			type = 470;
		if (d->result < 0)
			pop(i, -1);
		else
			push(i, K_GOTO_ITEM, type, -1);
		return 0;
	}
	case 2:
		if (d->result < 0) {
			k = held_find(i, 810);
			if (k >= 0)
				d->held[k] = 810 | 1 << 10;
			pop(i, 0);
		} else if (d->result == 719) {
			POST(i, P(F_STAND), WAIT(2), P(F_BEND), WAIT(2), P(F_BEND), WAIT(2), P(F_STAND), WAIT(2));
			found = nearest(719, npc[i].x, npc[i].y, 25, 0, 15, -1, &t);
			THING(&t, found, I_WAIT, 5, I_PREV_MIN, 0);
		} else {
			POST(i, P(F_READY), P(F_READY), P(F_THRUST1), P(F_THRUST1), P(F_RAISE1), P(F_RAISE1),
				P(F_EXTEND1), P(F_EXTEND1), P(F_RAISE1), P(F_RAISE1), P(F_THRUST1), P(F_THRUST1),
				P(F_READY), P(F_READY));
			found = nearest(740, npc[i].x, npc[i].y, 25, 0, 15, -1, &t);
			THING(&t, found, I_FRAME, 1, I_FRAME, 1, I_FRAME, 2, I_FRAME, 2, I_FRAME, 3, I_WAIT, 5,
				I_FRAME, 4, I_FRAME, 4, I_FRAME, 5, I_FRAME, 5, I_FRAME, 0);
		}
		return 0;
	case 3:
		k = held_find(i, 810);
		if (k >= 0)
			d->held[k] = 810 | 1 << 10;
		pop(i, 0);
		return 0;
	}
	return 0;
}

/* Fill the water trough (DoWorkFillWaterTrough): buckets from the well poured in till it is
 * full (frame 3). */
static int fill_trough(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t;
	int k, found;

	switch (l->state) {
	case 0:
		if (nearest(719, npc[i].x, npc[i].y, 25, 0, 15, -1, &t) && (t.tf >> 10 & 31) == 3)
			pop(i, 0);
		else
			l->state++;
		return 0;
	case 1:
		push(i, K_FILL_BUCKET, 470, -1);
		return 0;
	case 2:
		if (d->result < 0)
			pop(i, -1);
		else
			push(i, K_GOTO_ITEM, 719, -1);
		return 0;
	case 3:
		if (d->result < 0) {
			pop(i, -1);
			return 0;
		}
		POST(i, P(F_STAND), WAIT(2), P(F_BEND), WAIT(2));
		found = nearest(719, npc[i].x, npc[i].y, 5, 0, 15, -1, &t);
		THING(&t, found, I_WAIT, 4, I_SOUND, 46, I_NEXT_MAX, 0);
		return 0;
	case 4:
		k = held_find(i, 810);
		if (k >= 0)
			d->held[k] = 810;
		POST(i, P(F_BEND), WAIT(2), P(F_STAND), WAIT(2));
		if (nearest(719, npc[i].x, npc[i].y, 5, 0, 15, -1, &t) && (t.tf >> 10 & 31) < 3)
			l->state = 1;
		return 0;
	case 5:
		push(i, K_DROP_ITEM, 810, -1);
		return 0;
	case 6:
		pop(i, 0);
		return 0;
	}
	return 0;
}

/* ---- looking round: the lights and the shutters ---- */

static int daytime(void)       /* the original's IsDaytime: from 5:00 till 21:00 */
{
	int hour = e_world_minutes() / 60;

	return hour > 4 && hour < 21;
}

/* Item t used, as its usecode does for shutters and lights: shutters opened or shut (their
 * sound, 2), a lamp post lit (its glow, 440, put 3 cells along; sound 106) or put out (46), a
 * light source lit or put out. 1 when it was one of these. */
static int use_item(struct EThing *t)
{
	uint16_t type = t->tf & 0x3ff, to;
	struct EThing glow;

	switch (type) {
	case 290: to = 372; break;
	case 291: to = 322; break;
	case 322: to = 291; break;
	case 372: to = 290; break;
	case 336: to = 338; break;
	case 338: to = 336; break;
	case 889: to = 526; break;
	case 526: to = 889; break;
	default: return 0;
	}
	if (!e_thing_set(t, (uint16_t) ((t->tf & ~0x3ffu) | to)))
		return 0;
	if (type == 889) {
		e_thing_add(440, (int16_t) (t->x + 3), (int16_t) (t->y + 3), t->z, NULL);
		e_sound(106, t->x, t->y);
	} else if (type == 526) {
		if (e_things(440, (int16_t) (t->x + 3), (int16_t) (t->y + 3), (int16_t) (t->x + 3),
			(int16_t) (t->y + 3), &glow, 1) && glow.z == t->z)
			e_thing_remove(&glow);
		e_sound(46, t->x, t->y);
	} else if (type < 336 || type > 338)
		e_sound(2, t->x, t->y);
	return 1;
}

/* Look round (DoWorkCheckArea): the lights or the shutters, whichever comes up, then the other
 * if that found nothing to do. */
static int check_area(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);

	switch (l->state) {
	case 0:
		l->state++;
		return 0;
	case 1:
		l->y = chance(2) ? K_CHECK_LIGHT : K_CHECK_SHUTTERS;
		push(i, l->y, l->x, -1);
		return 0;
	case 2:
		if (d->result < 0)
			push(i, l->y == K_CHECK_LIGHT ? K_CHECK_SHUTTERS : K_CHECK_LIGHT, l->x, -1);
		else
			pop(i, 0);
		return 0;
	case 3:
		pop(i, d->result < 0 ? -1 : 0);
		return 0;
	}
	return 0;
}

/* The nearer of what t0 and t1 found (have0, have1): 1 with it in t. */
static int nearer(int i, int have0, const struct EThing *t0, int have1, const struct EThing *t1,
	struct EThing *t)
{
	if (!have0 && !have1)
		return 0;
	*t = !have1 || (have0 && far_of(npc[i].x, npc[i].y, t0->x, t0->y)
		< far_of(npc[i].x, npc[i].y, t1->x, t1->y)) ? *t0 : *t1;
	return 1;
}

/* Check the lights (DoWorkCheckLight) or the shutters (DoWorkCheckShutters): to the nearest in the
 * wrong state for the hour (lit by day, dark by night; shut by day, open by night; a spent light
 * at any hour), used; with x 1, walked back after. */
static int check_lights(int i, int shutters)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing a, b, c, t;
	uint8_t under = d->level[0].kind;
	int done = 0;

	switch (l->state) {
	case 0: {
		if (planned || searched) {
			d->wait = 1;
			return 0;
		}
		searched = 1;
		if (l->x == 1) {
			l->x = npc[i].x;
			l->y = npc[i].y;
		}
		int x = npc[i].x, y = npc[i].y, day = daytime(), r;
		if (shutters) {
			r = under == K_PREACH ? 12 : under == K_SLEEP || under == K_WAITER ? 10 : 15;
			int ha = nearest(day ? 291 : 372, x, y, r, 0, 15, -1, &a);
			int hb = nearest(day ? 290 : 322, x, y, r, 0, 15, -1, &b);
			if (!nearer(i, ha, &a, hb, &b, &t)) {
				pop(i, -1);
				return 0;
			}
		} else {
			r = under == K_SLEEP || under == K_WAITER ? 8 : 12;
			int ha = nearest(day ? 526 : 889, x, y, r, 0, 15, -1, &a);        /* lamp posts */
			int hb = nearest(day ? 338 : 336, x, y, r, 0, 15, -1, &b);        /* light sources */
			int hc = nearest(997, x, y, r, 0, 15, -1, &c);                    /* spent */
			struct EThing ab;
			int hab = nearer(i, ha, &a, hb, &b, &ab);
			if (!nearer(i, hab, &ab, hc, &c, &t)) {
				pop(i, -1);
				return 0;
			}
			/* a lit light source in frame 7 or 9 is passed over for a lamp or a spent light */
			if ((t.tf & 0x3ff) == 338 && ((t.tf >> 10 & 31) == 7 || (t.tf >> 10 & 31) == 9)
				&& !nearer(i, ha, &a, hc, &c, &t)) {
				pop(i, -1);
				return 0;
			}
		}
		push(i, K_GOTO_ITEM, t.tf & 0x3ff, -1);
		return 0;
	}
	case 1:
		if (d->result < 0)
			pop(i, -1);
		else
			POST(i, P(F_STAND), WAIT(1), P(F_READY), WAIT(2));
		return 0;
	case 2: {
		int type = d->result, w = d->dir * 2;
		int x = npc[i].x + way_x[w], y = npc[i].y + way_y[w], found;
		if (shutters)
			found = nearest((uint16_t) type, npc[i].x, npc[i].y, 3, 0, 15, -1, &t);
		else
			found = e_things((uint16_t) type, (int16_t) x, (int16_t) y, (int16_t) x, (int16_t) y, &t, 1);
		if (found) {
			if (type == 997) {
				/* a spent light swapped for a fresh one */
				if (e_thing_remove(&t))
					e_thing_add((uint16_t) ((daytime() ? 336 : 338) | (t.tf & 0x7c00)), t.x, t.y, t.z, NULL);
			} else
				use_item(&t);
			done = 1;
			if (shutters)
				/* "These should be closed." ..., else "Ah, 'tis better!" ... */
				bark(i, type == 372 || type == 322 ? 113 : 116, 3);
			else if (chance(3))
				bark(i, 99, 3);         /* "Ah, 'tis better." */
			else if (chance(3))
				bark(i, type == 336 || type == 889 ? 102 : type == 997 ? 104 : 103, 1);
		}
		POST(i, P(F_STAND), WAIT(15));
		if (l->x == -1)
			pop(i, done ? 0 : -1);
		else if (start_path(i, l->x, l->y, 0, 100) == 0) {
			l->x = (int16_t) done;
			/* the walk back ends the state on */
		} else
			pop(i, -1);
		return 0;
	}
	case 4:
		pop(i, l->x ? 0 : -1);
		return 0;
	}
	return 0;
}

/* ---- the kinds of the schedules ---- */

/* Stand (RunStandSchedule). */
static int stand_kind(int i)
{
	struct Level *l = cur(&doing[i]);

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		doing[i].pose = F_STAND;
		l->state++;
		return show(i);
	}
	doing[i].wait = 60 * TICK_BLANKS;
	return 0;
}

/* Loiter (RunLoiterSchedule): walks to places within 15 cells of where it began (8 under combat
 * or a patrol), resting between. Pushed over another, it goes back to that now and then. */
static int loiter(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct ENpc *p = &npc[i];
	int outer = d->depth == 1, r;
	uint8_t under = d->level[0].kind;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		d->mark_x = p->x;
		d->mark_y = p->y;
		d->value = 0;
		l->state++;
		return 0;
	case 2:
		l->state++;
		return 0;
	case 3:
		if (outer && chance(3)) {
			d->value = 0;
			l->state = 2;
			push(i, K_CHECK_AREA, 1, -1);
		} else if (outer && chance(15))
			;                   /* its usecode: not yet */
		else if (d->value > 2)
			l->state = 5;
		else {
			int near = under == K_COMBAT || under == K_PATROL, w = near ? 8 : 15;
			r = path_about(i, d->mark_x, d->mark_y, w, w, p->z, near ? 15 : 30);
			if (r == 0)
				l->state++;
			else if (r == 2)
				d->value++;
			else
				d->wait = 1;
		}
		return 0;
	case 5:
		d->value = 0;
		{
			uint8_t s[2] = { S_WAIT, (uint8_t) (outer ? range(20, 40) : range(15, 25)) };
			post(i, s, 2);
		}
		d->pose = F_STAND;
		return show(i);
	case 6:
		if (outer)
			l->state = 2;
		else if (under == K_PATROL && l->x == 40 && far_of(p->x, p->y, me_x, me_y) <= 10)
			pop(i, 1);
		else if (under == K_COMBAT || chance(4))
			pop(i, 0);          /* back to where it was: not walked yet */
		else
			l->state = 2;
		return 0;
	case 7:
		pop(i, d->result);
		return 0;
	}
	return 0;
}

/* Wander (RunWanderSchedule): to places within 15 cells of where it is; after three walks not
 * found, a rest. */
static int wander(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct ENpc *p = &npc[i];
	int r;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		d->value = 0;
		l->state++;
		return 0;
	case 2:
		if (chance(3)) {
			d->value = 0;
			l->state = 1;
			push(i, K_CHECK_AREA, -1, -1);
		} else if (d->value > 2)
			l->state = 4;
		else if ((r = path_about(i, p->x, p->y, 15, 15, p->z, 45)) == 0)
			l->state++;
		else if (r == 2)
			d->value++;
		else
			d->wait = 1;
		return 0;
	case 4:
		{
			uint8_t s[2] = { S_WAIT, (uint8_t) range(20, 40) };
			post(i, s, 2);
		}
		d->pose = F_STAND;
		return show(i);
	case 5:
		l->state = 1;
		return 0;
	}
	return 0;
}

/* Tend shop (RunTendShopSchedule): walks within 8 cells of where it began, rests after a few walks
 * not found, and half the time goes to meet the avatar within 20 cells of there. */
static int shop(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct ENpc *p = &npc[i];
	int r;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		d->mark_x = p->x;
		d->mark_y = p->y;
		d->value = 0;
		l->state++;
		return 0;
	case 2:
		if (chance(3)) {
			d->value = 0;
			l->state = 1;
			push(i, K_CHECK_AREA, 1, -1);
		} else if (d->value > 3)
			l->state = 4;
		else if (chance(2)) {
			d->value = 0;
			l->state = 10;
		} else if ((r = path_about(i, d->mark_x, d->mark_y, 8, 8, 0, 15)) == 0)
			l->state++;
		else if (r == 2)
			d->value++;
		else
			d->wait = 1;
		return 0;
	case 4:
		d->value = 0;
		{
			uint8_t s[2] = { S_WAIT, (uint8_t) range(25, 50) };
			post(i, s, 2);
		}
		d->pose = F_STAND;
		return show(i);
	case 5:
		l->state = 2;
		return 0;
	case 10:
		if (far_of(p->x, p->y, me_x, me_y) <= 2) {
			uint8_t s[4] = { S_POSE, F_STAND, S_WAIT, (uint8_t) range(15, 25) };
			post(i, s, 4);
		} else if (far_of(me_x, me_y, d->mark_x, d->mark_y) < 20) {
			if (!path_next_to(i, avatar, 50))
				l->state = 2;
		} else
			l->state = 2;
		return 0;
	case 11:
		l->state = 2;
		return 0;
	}
	return 0;
}

/* ---- sleep (RunSleepSchedule) ---- */

/* The nearer of the two beds (futons for one wider than a cell) within 25 cells, and a spot to get
 * in from: walking there, 1; 0 no bed; -1 a bed but no spot; 2 to ask again. */
static int find_bed(int i)
{
	struct ENpc *p = &npc[i];
	struct Doing *d = &doing[i];
	struct EBody b;
	struct EThing a, c;
	int x, y, z, way, r;

	e_body(e_walk_frame(p->tf & 0x3ff, 2, 0), &b);
	int fits = b.fx == 0 && b.fy == 0;
	int have_a = nearest(fits ? T_BED : T_FUTON, p->x, p->y, 25, 0, 15, -1, &a);
	int have_c = nearest(fits ? T_BED_2 : T_FUTON_2, p->x, p->y, 25, 0, 15, -1, &c);
	if (!have_a && !have_c)
		return 0;
	if (!have_a || (have_c && far_of(p->x, p->y, c.x, c.y) < far_of(p->x, p->y, a.x, a.y)))
		a = c;
	if (!use_spot(i, &a, &x, &y, &z, &way, 0))
		return -1;
	if ((r = start_path(i, x, y, z, 100)) == 1)
		return 2;
	if (r == 2)
		return -1;
	d->use = a;
	d->spot_x = (int16_t) x;
	d->spot_y = (int16_t) y;
	d->spot_z = (uint8_t) z;
	d->face8 = (uint8_t) way;
	return 1;
}

/* At the spot: into the bed, lying along it, its cover (a bed of its type a level up nearby, an
 * odd frame) turned over the sleeper; 0 when the bed is gone or taken. */
static int into_bed(int i)
{
	struct ENpc *p = &npc[i];
	struct Doing *d = &doing[i];
	uint16_t bed = d->use.tf & 0x3ff;
	struct EThing in_cell[4], t;
	int fits = bed == T_BED || bed == T_BED_2;
	int x = d->use.x + (bed == T_BED && (d->use.tf >> 10 & 31) == 17), y = d->use.y, there = 0;
	uint8_t z = (uint8_t) (p->z + fits);

	for (int k = e_things(bed, d->use.x, d->use.y, d->use.x, d->use.y, in_cell, 4); k-- > 0; )
		there |= in_cell[k].tf == d->use.tf && in_cell[k].z == d->use.z;
	for (int s = 1; s < E_MOVERS && there; s++)
		if (slot_npc[s] >= 0 && slot_npc[s] != i && npc[slot_npc[s]].x == x
			&& npc[slot_npc[s]].y == y)
			there = 0;
	if (!there)
		return 0;
	if (fits && nearest(bed, p->x, p->y, 5, z, z, -1, &t) && (t.tf >> 10 & 1)
		&& e_thing_set(&t, (uint16_t) (t.tf + (1u << 10))))
		d->cover = t;
	p->x = (int16_t) x;
	p->y = (int16_t) y;
	p->z = z;
	d->dir = bed == T_BED || bed == T_FUTON ? 0 : 3;
	d->pose = F_LIE;
	show(i);
	return 1;
}

/* Woken (WakeUpNpc): the cover back, a step off the bed (south-west, else south, off a bed of
 * 1011; north-east, else east, off a 696), standing. */
static void wake_up(int i)
{
	struct Doing *d = &doing[i];
	struct ENpc *p = &npc[i];
	struct EThing t;

	if (d->cover.tf != 0) {
		e_thing_set(&d->cover, (uint16_t) (d->cover.tf - (1u << 10)));
		d->cover.tf = 0;
	}
	int w0 = -1, w1 = -1;
	if (e_things(T_BED, p->x, p->y, p->x, p->y, &t, 1)) {
		w0 = 5;
		w1 = 4;
	} else if (e_things(T_BED_2, p->x, p->y, p->x, p->y, &t, 1)) {
		w0 = 1;
		w1 = 2;
	}
	d->pose = F_STAND;
	if (w0 >= 0 && !step(i, w0))
		step(i, w1);
	d->pose = F_STAND;
	show(i);
}

/* ---- the party following the avatar (the original's MoveParty): each member's place in a
 * formation by party size (member 0 the avatar), hanging off a leader, turned with the avatar
 * a quarter at a time; after each step of the avatar every member steps (two passes, one when it
 * stands) to the free cell nearest its place within reach of its leader, never into a doorway
 * nor onto a member ahead of it in the party. Over 3 cells from its leader it is lost: walks back
 * to the avatar on a route, or (off the screen) is put just past the screen's edge. ---- */

static const int8_t form_x[8][8] = {
	{ 0 }, { 0, -2 }, { 0, -2, 2 }, { 0, -2, 2, 0 }, { 0, -2, 2, -1, 1 }, { 0, -2, 2, -2, 2, 0 },
	{ 0, -2, 2, -1, 1, -2, 2 }, { 0, -2, 2, 0, -3, 3, -2, 2 },
};
static const int8_t form_y[8][8] = {
	{ 0 }, { 0, 2 }, { 0, 2, 2 }, { 0, 2, 2, 4 }, { 0, 2, 2, 4, 4 }, { 0, 2, 2, 4, 4, 6 },
	{ 0, 2, 2, 4, 4, 6, 6 }, { 0, 2, 2, 4, 4, 4, 6, 6 },
};
static const int8_t form_lead[8][8] = {
	{ 0 }, { 0, 0 }, { 0, 0, 0 }, { 0, 0, 0, 1 }, { 0, 0, 0, 1, 2 }, { 0, 0, 0, 1, 2, 3 },
	{ 0, 0, 0, 1, 2, 3, 4 }, { 0, 0, 0, 1, 1, 2, 3, 3 },
};

static void party_at(int j, int *x, int *y, int *z)
{
	int i = uc_party(j);

	*x = j == 0 ? me_x : npc[i].x;
	*y = j == 0 ? me_y : npc[i].y;
	*z = npc[i].z;
}

/* An offset in the formation (written facing north) turned to the avatar's facing. */
static void turned(int dx, int dy, int *ox, int *oy)
{
	switch (avatar >= 0 ? doing[avatar].dir : 0) {
	case 1: *ox = -dy; *oy = dx; break;
	case 2: *ox = -dx; *oy = -dy; break;
	case 3: *ox = dy; *oy = -dx; break;
	default: *ox = dx; *oy = dy; break;
	}
}

static int manhattan(int x0, int y0, int x1, int y1)
{
	return (x1 > x0 ? x1 - x0 : x0 - x1) + (y1 > y0 ? y1 - y0 : y0 - y1);
}

/* Member j's step toward its place: 1 when it moved. */
static int follow_step(int j, int n)
{
	int i = uc_party(j), lead = form_lead[n - 1][j], lx, ly, lz, tx, ty, ox, oy;
	struct ENpc *p = &npc[i];
	struct Doing *d = &doing[i];
	uint16_t tf = e_walk_frame(p->tf & 0x3ff, d->dir, 0);

	party_at(lead, &lx, &ly, &lz);
	turned(form_x[n - 1][j] - form_x[n - 1][lead], form_y[n - 1][j] - form_y[n - 1][lead], &ox, &oy);
	tx = lx + ox;
	ty = ly + oy;
	if (far_of(p->x, p->y, lx, ly) > 3 || p->z > lz + 3 || p->z + 3 < lz) {
		d->lost = 1;
		return 0;
	}
	/* staying, beside its leader, no further from its place: it stays */
	if (far_of(p->x, p->y, lx, ly) <= 1 && p->z == lz && p->x == tx && p->y == ty)
		return 0;
	int best = -2, best_score = 0, best_lead = 0, best_m = 0, bx = p->x, by = p->y, bz = p->z;
	for (int w = -1; w < 8; w++) {
		/* the cell a step that way ends on (e_step's, when it is made): what is cheap to ask of
		 * it is asked first, and whether it would be chosen at all, and only then whether the
		 * step can be made and whether a door is there. (Each of those looks through the
		 * statics about; asked first of all nine cells, they were a fifteenth of the 68000's
		 * time on a walk with a party.) */
		int16_t cx = (int16_t) (p->x + (w >= 0 ? way_x[w] : 0)), cy = (int16_t) (p->y + (w >= 0 ? way_y[w] : 0));
		uint8_t cz = p->z;
		int taken = 0;
		for (int k = 0; k < j && !taken; k++) {
			int kx, ky, kz;
			party_at(k, &kx, &ky, &kz);
			taken = kx == cx && ky == cy;
		}
		if (taken || far_of(cx, cy, lx, ly) > 2)
			continue;
		int on = cx == tx && cy == ty, near_lead = far_of(cx, cy, lx, ly);
		int score = on ? 0 : far_of(cx, cy, tx, ty) + near_lead, m = manhattan(cx, cy, tx, ty);
		/* staying first; a step only when it is better (by its place, then its leader, then
		 * straight distance to its place) */
		if (best == -2 || score < best_score || (score == best_score && (near_lead < best_lead
			|| (near_lead == best_lead && m < best_m)))) {
			if (w >= 0) {
				int16_t sx = p->x, sy = p->y;
				if (e_step(tf, &sx, &sy, &cz, way_x[w], way_y[w]) != E_STEP_MADE)
					continue;
			}
			if (e_door_at(tf, cx, cy, cz) >= 0 || cz > lz + 1 || cz + 1 < lz)
				continue;
			best = w;
			best_score = score;
			best_lead = near_lead;
			best_m = m;
			bx = cx;
			by = cy;
			bz = cz;
		}
	}
	if (best < 0)
		return 0;               /* (staying, or nowhere to go) */
	face(i, best);
	p->x = (int16_t) bx;
	p->y = (int16_t) by;
	p->z = (uint8_t) bz;
	d->steps++;
	d->pose = F_STAND;
	p->tf = e_walk_frame(p->tf & 0x3ff, d->dir, d->steps);
	return 1;
}

/* The members following (those kind_party_step steps), a bit per mover slot. */
uint32_t kind_party_movers(void)
{
	uint32_t mask = 0;

	for (int j = 1; j < 8 && uc_party(j) >= 0; j++) {
		int i = uc_party(j), s = in_slot(i);
		if (s && !doing[i].lost && doing[i].depth != 0 && cur(&doing[i])->kind == K_FOLLOW
			&& doing[i].walking == W_NONE)
			mask |= 1u << s;
	}
	return mask;
}

/* The avatar has stepped from ox, oy, oz onto a cell a member following stands on (they are out
 * of its way): the member steps aside, any way but the avatar's, first toward its place (the
 * original's StepAroundMember), or with nowhere to go takes the cell the avatar left. */
void kind_avatar_into(int ox, int oy, int oz)
{
	int n = 0;

	if (avatar < 0)
		return;
	while (n < 8 && uc_party(n) >= 0)
		n++;
	uint32_t mask = kind_party_movers();
	int away = e_way_of(npc[avatar].x - ox, npc[avatar].y - oy);
	for (int j = 1; j < n; j++) {
		int i = uc_party(j), s = in_slot(i), lead = form_lead[n - 1][j], lx, ly, lz, vx, vy, done = 0;
		struct ENpc *p = &npc[i];
		if (!(mask >> s & 1) || p->x != npc[avatar].x || p->y != npc[avatar].y)
			continue;
		uint16_t tf = e_walk_frame(p->tf & 0x3ff, doing[i].dir, 0);
		party_at(lead, &lx, &ly, &lz);
		turned(form_x[n - 1][j] - form_x[n - 1][lead], form_y[n - 1][j] - form_y[n - 1][lead], &vx, &vy);
		int first = e_way_of(lx + vx - p->x, ly + vy - p->y);
		if (first < 0)
			first = 0;
		e_mover_self(s);
		for (int k = 0; k < 8 && !done; k++) {
			int w = (first + k) & 7;
			int16_t cx = p->x, cy = p->y;
			uint8_t cz = p->z;
			if (w == away || e_step(tf, &cx, &cy, &cz, way_x[w], way_y[w]) != E_STEP_MADE
				|| e_door_at(tf, cx, cy, cz) >= 0)
				continue;
			face(i, w);
			p->x = cx;
			p->y = cy;
			p->z = cz;
			done = 1;
		}
		e_mover_self(-1);
		if (!done) {
			p->x = (int16_t) ox;
			p->y = (int16_t) oy;
			p->z = (uint8_t) oz;
		}
		doing[i].steps++;
		doing[i].pose = F_STAND;
		p->tf = e_walk_frame(p->tf & 0x3ff, doing[i].dir, doing[i].steps);
		e_mover_set(s, p->tf, p->x, p->y, p->z);
	}
}

void kind_party_step(int moved)
{
	int n = 0;

	while (n < 8 && uc_party(n) >= 0)
		n++;
	for (int pass = 0; pass < (moved ? 2 : 1); pass++)
		for (int j = 1; j < n; j++) {
			int i = uc_party(j), s = in_slot(i);
			if (doing[i].lost || doing[i].depth == 0 || cur(&doing[i])->kind != K_FOLLOW
				|| doing[i].walking != W_NONE)
				continue;
			e_mover_self(s);
			if (follow_step(j, n) && s)
				e_mover_set(s, npc[i].tf, npc[i].x, npc[i].y, npc[i].z);
			e_mover_self(-1);
		}
}

/* Put just past the screen's edge on its side of the avatar (the original's FindArrivalSpot). */
static int arrive(int i)
{
	struct ENpc *p = &npc[i];
	int dx = p->x - me_x, dy = p->y - me_y, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
	uint16_t tf = e_walk_frame(p->tf & 0x3ff, 2, 0);

	for (int tries = 0; tries < 12; tries++) {
		int x, y;
		if (ay * 22 >= ax * 14) {
			x = me_x - 22 + rnd(45);
			y = dy < 0 ? me_y - 18 + rnd(5) : me_y + 14 + rnd(5);
		} else {
			x = dx < 0 ? me_x - 26 + rnd(5) : me_x + 22 + rnd(5);
			y = me_y - 14 + rnd(29);
		}
		if (!in_near_window(x, y))
			continue;
		for (int z = 0; z < 16; z++)
			if (e_can_stand(tf, (int16_t) x, (int16_t) y, (uint8_t) z)) {
				p->x = (int16_t) x;
				p->y = (int16_t) y;
				p->z = (uint8_t) z;
				return 1;
			}
	}
	return 0;
}

/* The follow kind's own: a lost member walked or put back. */
static int follow(int i)
{
	struct Doing *d = &doing[i];
	struct ENpc *p = &npc[i];
	int az = avatar >= 0 ? npc[avatar].z : 0;

	if (!d->lost)
		return 0;
	if (far_of(p->x, p->y, me_x, me_y) <= 2 && p->z <= az + 1 && p->z + 1 >= az) {
		d->lost = 0;
		d->walking = W_NONE;
		return 0;
	}
	if (d->walking != W_NONE)
		return 0;
	/* a route to beside the avatar; none, and off the screen: put just past its edge (and from
	 * there a route next time) */
	int r = start_path(i, me_x + 1, me_y, az, 100);
	d->wait = TICK_BLANKS;
	if (r == 2 && (p->x < me_x - 20 || p->x > me_x + 20 || p->y < me_y - 13 || p->y > me_y + 13))
		return arrive(i);
	return 0;
}

void kind_join(int i, int on)
{
	struct Doing *d = &doing[i];

	stop_walk(i);
	if (on) {
		set_kind(i, K_FOLLOW);
		d->lost = 1;            /* (as the original: found its place from wherever it is) */
		d->pose = F_STAND;
		show(i);
	} else {
		d->lost = 0;
		set_kind(i, K_LOITER);
	}
}

/* ---- combat (the original's, simply): melee only. Each combatant gains its dexterity in
 * points a tick (56 at most); a step costs 16, a swing 24. It fights the nearest hostile (by
 * alignment: good, evil and chaotic each against the other two; neutral against none), steps
 * toward it (straight, else 45 degrees either side) till within reach, and swings: the
 * original's roll (1-30: 1 misses, 30 hits, else roll + its combat + 6 - the other's combat
 * >= 15), its damage (1 to a third of its strength, plus 1 to its weapon's: the weapon it
 * holds, else its kind's own attack, else 1), less 1 to the other's armour (its kind's, and the
 * armour it holds). Hit points under nothing knock it out (it lies there); under minus a third
 * of its strength it dies, leaving its body (the original's table) with what it carried in it.
 *
 * Reach is the original's (range_of, in_reach below). Not the original's: the weapon and armour are
 * those it carries itself, not in a bag (no slots kept yet); no spells (missiles and fleeing below),
 * blood; the avatar is not killed (it stays at 1). ---- */

static const uint8_t *weapons_dat, *armor_dat, *monsters_dat, *ready_dat, *ammo_dat, *equip_dat;
static uint8_t combat_mode;

void e_combat_memory(void *room, uint32_t size)
{
	uint8_t *r = room;
	int32_t n;

	weapons_dat = armor_dat = monsters_dat = ready_dat = ammo_dat = equip_dat = NULL;
	if (r == NULL)
		return;
	if ((n = e_read_file("STATIC", "WEAPONS.DAT", r, size)) > 0 && n == 1 + r[0] * 21) {
		weapons_dat = r;
		r += n;
		size -= (uint32_t) n;
	}
	if ((n = e_read_file("STATIC", "ARMOR.DAT", r, size)) > 0 && n == 1 + r[0] * 10) {
		armor_dat = r;
		r += n;
		size -= (uint32_t) n;
	}
	if ((n = e_read_file("STATIC", "MONSTERS.DAT", r, size)) > 0 && n == 1 + r[0] * 25) {
		/* (its ninth byte: 1 flies, 2 swims, 4 walks. Those that swim and do not walk: the
		 * fish, the sea serpents, the tentacles) */
		for (int k = 0; k < r[0]; k++)
			if ((r[1 + k * 25 + 9] & 6) == 2)
				e_swimmer(r[1 + k * 25] | r[2 + k * 25] << 8);
		monsters_dat = r;
		r += n;
		size -= (uint32_t) n;
	}
	if ((n = e_read_file("STATIC", "READY.DAT", r, size)) > 0 && n == 1 + r[0] * 9) {
		ready_dat = r;
		r += n;
		size -= (uint32_t) n;
	}
	if ((n = e_read_file("STATIC", "AMMO.DAT", r, size)) > 0 && n == 1 + r[0] * 13) {
		ammo_dat = r;
		r += n;
		size -= (uint32_t) n;
	}
	if ((n = e_read_file("STATIC", "EQUIP.DAT", r, size)) > 0 && n == 1 + r[0] * 60)
		equip_dat = r;
}

static const uint8_t *record(const uint8_t *dat, int size, int type)
{
	for (int k = 0; dat != NULL && k < dat[0]; k++) {
		const uint8_t *r = dat + 1 + k * size;
		if ((r[0] | r[1] << 8) == type)
			return r;
	}
	return NULL;
}

static int avatar_weapon = -1, avatar_armour = -1;     /* the avatar's, worked out (-1: not yet) */

/* Where i keeps its weapon (a WEAPONS.DAT record + 1, 0 none; -1 not yet) and its armour (+1;
 * 0 not yet), worked out once a fight (the held items are many to look through). */
static int16_t *weapon_cache(int i)
{
	return i == avatar ? (int16_t *) NULL : doing[i].depth && cur(&doing[i])->kind == K_COMBAT
		? &cur(&doing[i])->y : (int16_t *) NULL;
}

static const uint8_t *weapon_held(int i);

int e_ready_slot(int type)
{
	const uint8_t *r = record(ready_dat, 9, type);

	return r != NULL ? r[2] >> 3 : 0;
}

/* The weapon it holds (on itself, melee), or NULL. */
static const uint8_t *weapon_of(int i)
{
	int16_t *c = weapon_cache(i);
	int v = i == avatar ? avatar_weapon : c != NULL ? *c : -1;

	if (v < 0) {
		const uint8_t *w = weapon_held(i);
		v = w == NULL ? 0 : (int) ((w - weapons_dat - 1) / 21) + 1;
		if (i == avatar)
			avatar_weapon = v;
		else if (c != NULL)
			*c = (int16_t) v;
	}
	return v == 0 ? NULL : weapons_dat + 1 + (v - 1) * 21;
}

static const uint8_t *weapon_held(int i)
{
	/* what it holds in its weapon hand (the original's slot 1), else its kind's own (the
	 * original's GetNpcWeapon: a monster's own record, its bite, spit or breath) */
	int k = e_held_in_slot(npc[i].number, 1);
	const uint8_t *w = k >= 0 ? record(weapons_dat, 21, e_held_tf(k) & 0x3ff) : NULL;

	return w != NULL ? w : record(weapons_dat, 21, npc[i].tf & 0x3ff);
}

static void select_weapon(int i);

/* i's weapon forgotten (to be worked out again: its hand changed). */
static void weapon_changed(int i)
{
	if (i == avatar)
		avatar_weapon = -1;
	else if (weapon_cache(i) != NULL)
		*weapon_cache(i) = -1;
}

static int armour_held(int i);

static int armour_of(int i)
{
	int16_t *c = i == avatar ? NULL : doing[i].depth && cur(&doing[i])->kind == K_COMBAT ? &doing[i].value : NULL;
	int v = i == avatar ? avatar_armour + 1 : c != NULL ? *c : 0;

	if (v <= 0) {
		v = armour_held(i) + 1;
		if (i == avatar)
			avatar_armour = v - 1;
		else if (c != NULL)
			*c = (int16_t) v;
	}
	return v - 1;
}

static int armour_held(int i)
{
	/* its kind's, and what it wears (every slot but 3, as the original) */
	int a = 0;
	const uint8_t *m = record(monsters_dat, 25, npc[i].tf & 0x3ff), *r;

	if (m != NULL)
		a += m[6] >> 4;
	for (int s = 0; s <= 11; s++) {
		int k = s == 3 ? -1 : e_held_in_slot(npc[i].number, s);
		if (k >= 0 && e_held_slot(k) == s && (r = record(armor_dat, 10, e_held_tf(k) & 0x3ff)) != NULL)
			a += (int8_t) r[2];
	}
	return a;
}

static int alignment(int i)
{
	/* (a charmed one its charmer's side, in the party or not) */
	return (npc[i].status & 0x0100) ? npc[i].status >> 3 & 3 : i == avatar || (npc[i].status & 0x0800) ? 1
		: npc[i].status >> 3 & 3;
}

static int hostile(int a, int b)
{
	int x = alignment(a), y = alignment(b);

	return x != 0 && y != 0 && x != y;
}

static int fighting(int i)
{
	return i >= 0 && !(npc[i].status & 0x8080);    /* (not dead, not out) */
}

static void npc_place(int k, int *x, int *y)
{
	place_of(k, x, y);
}

/* The original's distances, by footprints and heights: its place and its footprint across and
 * down (TFA's: cells less one); the greatest distance between two (Item_greatestDeltaToItem);
 * from i's middle at its top to k's middle (GetMissileDistance). */
static void body_box(int i, int *x, int *y, int *fx, int *fy)
{
	struct EBody b;

	npc_place(i, x, y);
	e_body(npc[i].tf, &b);
	*fx = b.fx;                 /* (the original's footprint: TFA's, its cells less one) */
	*fy = b.fy;
}

static int gap_between(int i, int k)
{
	int x1, y1, x2, y2, fx1, fy1, fx2, fy2;
	int z1 = npc[i].z, z2 = npc[k].z, h1 = e_shape_height(npc[i].tf & 0x3ff), h2 = e_shape_height(npc[k].tf & 0x3ff);

	body_box(i, &x1, &y1, &fx1, &fy1);
	body_box(k, &x2, &y2, &fx2, &fy2);
	if (x1 < x2)
		x2 -= fx2;
	else if (x2 < x1)
		x1 -= fx1;
	if (y1 < y2)
		y2 -= fy2;
	else if (y2 < y1)
		y1 -= fy1;
	if (z1 < z2)
		z1 = z2 < z1 + h1 ? z2 : z1 + h2;
	else if (z2 < z1)
		z2 = z1 < z2 + h2 ? z1 : z2 + h1;
	int dx = abs(x1 - x2), dy = abs(y1 - y2), dz = abs(z1 - z2);
	return dx > dy ? (dx > dz ? dx : dz) : (dy > dz ? dy : dz);
}

static int centre_far(int i, int k)
{
	int x1, y1, x2, y2, fx1, fy1, fx2, fy2;

	body_box(i, &x1, &y1, &fx1, &fy1);
	body_box(k, &x2, &y2, &fx2, &fy2);
	int z1 = npc[i].z + e_shape_height(npc[i].tf & 0x3ff) - 1, z2 = npc[k].z + e_shape_height(npc[k].tf & 0x3ff) / 2;
	z1 = z1 < 0 ? 0 : z1;
	z2 = z2 > 15 ? 15 : z2;
	int dx = abs((x1 - fx1 / 2) - (x2 - fx2 / 2)), dy = abs((y1 - fy1 / 2) - (y2 - fy2 / 2)), dz = abs(z1 - z2);
	return dx > dy ? (dx > dz ? dx : dz) : (dy > dz ? dy : dz);
}

/* i's reach (GetAttackRange, GetWeaponRange): its weapon's range (a thrown one's at least its
 * combat, or twice, as its strength allows), else its kind's. */
static int range_of(int i)
{
	const uint8_t *w = weapon_of(i), *m = record(monsters_dat, 25, npc[i].tf & 0x3ff);
	int range, c = npc[i].combat, str = npc[i].strength;

	if (w == NULL)
		return m != NULL ? m[8] & 15 : 3;
	range = w[8] >> 3;
	switch (w[8] >> 1 & 3) {
	case 2: c = 2 * c < 2 * str ? 2 * c : 2 * str; return c > range ? c : range;
	case 1: c = c < str ? c : str; return c > range ? c : range;
	}
	return range;
}

/* Whether i can strike k now (PrepareAttack's test): k's middle within its reach, in its line. */
static int line_of_fire(int i, int k);

static int in_reach(int i, int k)
{
	return centre_far(i, k) <= range_of(i) && line_of_fire(i, k);
}

/* Whether i's blow at k is a shot (IsRangedAttack): a shooting weapon's always, a melee one's
 * never, a thrown one's past its own range of the gap. */
static int ranged_at(int i, int k)
{
	const uint8_t *w = weapon_of(i);
	int uses = w != NULL ? w[8] >> 1 & 3 : 0;

	return uses == 3 || (uses != 0 && gap_between(i, k) > (w[8] >> 3));
}

/* Whether i fights k: hostile, standing (or, for the party, a monster lying helpless: finished). */
/* Whether i sees k: k visible, or i's kind sees the invisible (MONSTERS.DAT's). */
static int sees(int i, int k)
{
	const uint8_t *m;

	if (!(npc[k].flags & 1))
		return 1;
	m = record(monsters_dat, 25, npc[i].tf & 0x3ff);
	return m != NULL && (m[9] & 0x80);
}

static int foe(int i, int k)
{
	if (k < 0 || k == i || (npc[k].status & 0x8000) || !hostile(i, k) || !sees(i, k))
		return 0;
	return !(npc[k].status & 0x0080) || (alignment(i) == 1 && alignment(k) != 1);
}

/* The nearest hostile within r cells of i, among those that act (the mover slots, the avatar). */
static int nearest_foe(int i, int r);

/* Its attack mode as its activity is set (the original's Npc_setSchedule): the party's (and the
 * avatar's) its default; others' by their kind's category (MONSTERS.DAT's), by the odds
 * (CategoryAttackModes, CategoryAttackOdds), that their default too. */
static int attack_mode_for(int i)
{
	static const uint8_t modes[5][4] = { { 0, 8, 7, 0 }, { 1, 0, 0, 0 }, { 0, 8, 0, 0 }, { 6, 5, 1, 2 }, { 3, 0, 0, 0 } };
	static const uint8_t odds[5][4] = { { 5, 2, 1, 0 }, { 1, 0, 0, 0 }, { 2, 1, 0, 0 }, { 2, 2, 2, 1 }, { 1, 0, 0, 0 } };
	if (i == avatar || (npc[i].status & 0x0800))      /* (i < MOST_NPCS, E_NPCS_MOST) */
		return E_ATTACK_MODE(e_npc_more[i]);
	const uint8_t *m = record(monsters_dat, 25, npc[i].tf & 0x3ff);
	int c = m != NULL ? (m[13] & 7) - 1 : -1, g = 0;
	if (c < 0 || c > 4)
		return 0;
	while (g < 3 && rnd(odds[c][g]) != 0)
		g++;
	e_npc_more[i] = (e_npc_more[i] & ~0xf00000u) | (uint32_t) modes[c][g] << 20;
	return modes[c][g];
}

/* i's foe within r by its attack mode (the original's ChooseTarget): defending, the weakest once
 * its hit points are half its strength or less, else the nearest; the weakest or strongest by hit
 * points; berserk, one at random a third of the time, else the nearest; at random; else (and
 * protecting, flanking: not yet) the nearest. */
static int choose_foe(int i, int r, int mode)
{
	if (mode == ATTACK_DEFEND)
		mode = (int8_t) npc[i].hit_points <= npc[i].strength / 2 ? ATTACK_WEAKEST : ATTACK_NEAREST;
	if (mode == ATTACK_BERSERK)
		mode = chance(3) ? ATTACK_RANDOM : ATTACK_NEAREST;
	if (mode != ATTACK_WEAKEST && mode != ATTACK_STRONGEST && mode != ATTACK_RANDOM)
		return nearest_foe(i, r);
	int x, y, best = -1, n = 0, pick = -1;
	npc_place(i, &x, &y);
	for (int pass = 0; pass < 2; pass++) {
		for (int s = 0; s < E_MOVERS; s++) {
			int k = s == 0 ? avatar : slot_npc[s], kx, ky;
			if (!foe(i, k))
				continue;
			npc_place(k, &kx, &ky);
			if (far_of(x, y, kx, ky) > r)
				continue;
			if (mode == ATTACK_RANDOM) {
				if (pass == 0)
					n++;
				else if (pick-- == 0)
					return k;
				continue;
			}
			int hp = (int8_t) npc[k].hit_points;
			if (best < 0 || (mode == ATTACK_WEAKEST ? hp < (int8_t) npc[best].hit_points : hp > (int8_t) npc[best].hit_points))
				best = k;
		}
		if (mode != ATTACK_RANDOM || n == 0)
			break;
		pick = rnd(n);
	}
	return best;
}

void kind_default_mode(int i, int mode)
{
	e_npc_more[i] = (e_npc_more[i] & ~0xf00000u) | (uint32_t) (mode & 15) << 20;
	if (combat_mode && i != avatar && doing[i].depth && cur(&doing[i])->kind == K_COMBAT)
		doing[i].attack_mode = (uint8_t) mode;  /* (in combat, now too) */
}

static int nearest_foe(int i, int r)
{
	int best = -1, best_far = r * 2 + 2, x, y;

	npc_place(i, &x, &y);
	for (int s = 0; s < E_MOVERS; s++) {
		int k = s == 0 ? avatar : slot_npc[s], kx, ky;
		if (!foe(i, k))
			continue;
		npc_place(k, &kx, &ky);
		int f = far_of(x, y, kx, ky) * 2 + ((npc[k].status & 0x0080) != 0);   /* (standing first) */
		if (f < best_far) {
			best_far = f;
			best = k;
		}
	}
	return best;
}

static void knock_out(int i);
static void kill_npc(int i);

/* i's roll to hit k (the original's RollToHit): 1 when it hits. */
static int roll_hit(int i, int k)
{
	int roll = rnd(30) + 1;

	return roll != 1 && (roll == 30 || roll + npc[i].combat + 6 - npc[k].combat >= 15);
}

static int hurt(int i, int k, int d);
static void strike(int i, int k, int damage, int effects);

/* A blow's damage (the original's DealDamage, before armour): up to a third of the strength
 * and up to the weapon's, a point or more of each there is. */
static int damage_of(int str, int damage)
{
	int d = 0;

	if (str / 3 > 0)
		d += 1 + rnd(str / 3);
	if (damage > 0)
		d += 1 + rnd(damage);
	return d;
}

/* i swings at k: hit or not, its damage done. */
static void swing(int i, int k)
{
	const uint8_t *w = weapon_of(i), *m = record(monsters_dat, 25, npc[i].tf & 0x3ff);
	if (w != NULL && w[15] != 0)
		e_sound(w[15] - 1, npc[i].x, npc[i].y);     /* (the original's: its sound, less one) */
	if (!roll_hit(i, k))
		return;
	if (w == NULL)              /* (its own blow: its strength's damage always, as the original's) */
		hurt(i, k, damage_of(npc[i].strength, m != NULL ? m[8] >> 4 : 1));
	else
		strike(i, k, (int8_t) w[6], w[11]);
}

static int harm(int i, int k, int d);
static void rally(int k);
static void call_for_help(int k, int foe_of);
static int sentient(int i);
static int16_t leaders[4];
static const uint8_t protect_chance[4], help_chance[4];

/* k hurt d by i (before its armour): its hit points down, knocked out or killed; what it took. */
static int hurt(int i, int k, int d)
{
	int armour = armour_of(k);
	if (armour > 0)
		d -= 1 + rnd(armour);
	if (d <= 0) {
		if (!(npc[k].status & 0x0080)) {
			world_flash(k);     /* (a harmless hit: the original's ShowHarmlessHit) */
			e_sound(5, npc[k].x, npc[k].y);
			return 0;
		}
		d = (npc[k].strength / 3 > 0 ? rnd(npc[k].strength / 3) : 0) + 1;
	}
	return harm(i, k, d);
}

/* How strong a fighter k is (the original's GetCombatStrength): its attributes, its kind's
 * traits, its weapons' and armour's worth; 1 at least. */
static int combat_strength(int k)
{
	const uint8_t *m = record(monsters_dat, 25, npc[k].tf & 0x3ff), *w, *r;
	struct ENpc *p = &npc[k];
	int score = p->strength + p->combat + (p->dexterity + 1) / 3 + p->intelligence / 5, in = E_HELD_ON(p->number);

	if (m != NULL) {
		score += (m[2] & 1) + (m[2] >> 1 & 1) + (m[3] >> 1 & 1) + (m[4] & 1) + (m[4] >> 1 & 1) + (m[6] >> 3 & 1)
			+ (m[9] & 1) + (m[9] >> 1 & 1) + (m[6] >> 4) + (m[8] >> 4) + ((m[8] & 15) > 3) + ((m[8] & 15) > 5)
			+ ((m[6] >> 2 & 1) + (m[9] >> 6 & 1)) * 8 + ((m[9] >> 3 & 1) + (m[6] & 1) + (m[9] >> 5 & 1) + (m[9] >> 7)) * 2
			+ (m[3] & 1);
		for (int b = m[11]; b != 0; b >>= 1)
			score += b & 1;
		for (int b = m[10]; b != 0; b >>= 1)
			score -= b & 1;
	}
	for (int h = e_held_find(in, -1, -1, -1, -1); h >= 0; h = e_held_find(in, -1, -1, -1, h)) {
		int t = e_held_tf(h) & 0x3ff;
		if ((w = record(weapons_dat, 21, t)) != NULL) {
			int e = w[11];
			score += (int8_t) w[6] + (w[7] >> 1 & 1) + (w[7] >> 2 & 1) + (w[8] & 1) * 10
				+ ((e & 1) + (e >> 1 & 1) + (e >> 4 & 1) + (e >> 7 & 1)) * 2
				+ ((e >> 2 & 1) + (e >> 3 & 1) + (e >> 5 & 1) + (e >> 6 & 1)) * 2;
			switch (w[8] >> 1 & 3) {
			case 0: score += ((w[8] >> 3) > 3) + ((w[8] >> 3) > 5); break;
			case 1: score += p->combat / 5; break;
			case 2: score += p->combat / 3; break;
			case 3: score += (w[8] >> 3) / 2; break;
			}
		}
		if ((r = record(armor_dat, 10, t)) != NULL)
			score += (int8_t) r[2];
	}
	return score > 0 ? score : 1;
}

void kind_award(int i, int amount)
{
	/* (the original's AwardExperience: half of it; three training points each time it passes 100,
	 * 200, 400, ...) */
	if (i < 0 || i >= E_NPCS_MOST || amount <= 0)
		return;
	uint32_t old = E_EXPERIENCE(e_npc_more[i]), now = old + (uint32_t) (amount >> 1);
	int tp = (int) (e_npc_more[i] >> 24);
	uint32_t level = 100;
	if (now > 999999)
		now = 999999;
	while (level != 0 && level <= old)
		level <<= 1;
	for (; level != 0 && level <= now; level <<= 1)
		tp += 3;
	e_npc_more[i] = now | (e_npc_more[i] & 0xf00000u) | (uint32_t) (tp > 255 ? 255 : tp) << 24;
}

int kind_level(int i)
{
	int level = 1;

	for (uint32_t e = i >= 0 && i < E_NPCS_MOST ? E_EXPERIENCE(e_npc_more[i]) / 100 : 0; e != 0; e >>= 1)
		level++;
	return level;
}

/* k's hit points down d (by i, -1 none): knocked out or killed; d. */
static int harm(int i, int k, int d)
{
	int hp = (int8_t) npc[k].hit_points - d;
	world_flash(k);             /* (its tint flashed, the next it is drawn) */
	npc[k].hit_points = (uint8_t) (hp < -100 ? -100 : hp);
	if (k == avatar && (npc[k].strength / 3 < d || npc[k].strength / 4 > hp))
		e_flash_damage();       /* (the original's: a hard blow, or few hit points left) */
	if (hp < -(npc[k].strength / 3)) {
		if (i >= 0)
			kind_award(i, combat_strength(k));  /* (the original's: for a kill, or a knock-out) */
		kill_npc(k);
	} else if (hp <= 0 && !(npc[k].status & 0x0080)) {
		if (i >= 0)
			kind_award(i, combat_strength(k));
		knock_out(k);
	}
	else if (i >= 0 && k != avatar && doing[k].depth && cur(&doing[k])->kind == K_COMBAT)
		cur(&doing[k])->x = (int16_t) i;     /* it fights back at whoever hit it */
	/* (RespondToHit's: struck by another side, a thinking one down rallies its side round it, by
	 * its chance, if it has no leader; else it calls for help, by its side's chance) */
	if (i >= 0 && hp >= -(npc[k].strength / 3) && alignment(i) != alignment(k) && sentient(k)) {
		int side = alignment(k) & 3;
		if (hp <= 0 && leaders[side] < 0 && rnd(100) < protect_chance[side])
			rally(k);
		else if (rnd(100) < help_chance[side])
			call_for_help(k, i);
	}
	return d;
}

/* The original's RollToWin. */
static int roll_win(int attack, int defence)
{
	int roll = rnd(30) + 1;

	return roll != 1 && (roll == 30 || roll + attack - defence >= 15);
}

/* A weapon's ills (WEAPONS.DAT's and AMMO.DAT's effect bits: 1 sleep, 2 charm, 4 the curse, 8
 * poison, 16 paralysis) put on k unless it is warded (protected), safe from them by its kind, or
 * wins its roll against resist (its intelligence for sleep, its strength for poison and
 * paralysis), charm to side (against its intelligence). */
static void afflict(int k, int effects, int resist, int side)
{
	const uint8_t *m = record(monsters_dat, 25, npc[k].tf & 0x3ff);
	int power = m != NULL && (m[6] & 4);
	struct ENpc *p = &npc[k];

	if (!effects || (p->status & 0x8000) || (p->status & 0x4000))
		return;
	if ((effects & 1) && !(p->status & 0x0080) && !power && !(m != NULL && (m[2] & 1)) && !roll_win(p->intelligence, resist))
		knock_out(k);           /* (asleep: as one out, it comes to by chance) */
	if ((effects & 2) && !roll_win(p->intelligence, resist))
		kind_charm(k, side);
	if ((effects & 4) && !power && !(m != NULL && (m[3] & 1)) && !roll_win(p->intelligence, resist))
		p->status |= 0x0200;
	if ((effects & 8) && !power && !(m != NULL && (m[4] & 1)) && !roll_win(p->strength, resist))
		p->status |= 0x2000;
	if ((effects & 16) && !power && !(m != NULL && (m[3] & 2)) && !roll_win(p->strength, resist))
		p->status |= 0x1000;
}

/* k struck by i's weapon of damage (0: one only for its ills) and ills: hurt, and its ills put on
 * it (as the original's ApplyHit: when it took some, or the weapon does no damage). */
static void strike(int i, int k, int damage, int effects)
{
	int took = damage != 0 ? hurt(i, k, damage_of(i >= 0 ? npc[i].strength : 0, damage)) : -1;

	if (took != 0 && effects)
		afflict(k, effects, damage != 0 || i < 0 ? 16 : npc[i].intelligence, i >= 0 ? alignment(i) : 1);
}

/* ---- missiles (the original's MissileTracker, simply): arrows, bolts, thrown weapons, a
 * monster's spit or breath and the wands' bolts flying along its path in eighths of a cell, half
 * a cell, one or two a tick by the weapon's speed, drawn in its direction's frame. A homing one
 * (the original's: a hawk, energy mist, the firedoom staff) turns after its target as it moves,
 * and always hits; a returning one (a boomerang, the magic axe) flies back to the hand that
 * threw it. At its mark: an explosive one bursts there (the original's Explode: its effect, its
 * sound, its damage done to all about within its radius and in its sight), else the hit rolled
 * and the weapon's damage and the ammunition's done; what it was left where it came down unless
 * the original takes it away (it hit; or bolts, charges, breath and bursts never stay).
 *
 * Not the original's: it is not stopped by walls or others in its way on the way (it is fired
 * only along a clear line); continuous ones (the death vortex) are not done. ---- */

#define MISSILES 8
#define MF_HOMING 1
#define MF_RETURNS 2
#define MF_EXPLODES 4
#define MF_PASSES 8             /* (its explosion through walls) */
#define MF_KEEP 16              /* left where it stops even when it hit */
#define MF_BACK 32              /* (on its way back) */
#define MF_CERTAIN 64           /* (it always hits) */
#define MF_CONTINUOUS 128       /* (the death vortex's: bursting as it goes, not stopping at its target) */
static struct Missile {
	uint8_t on, speed, frame_step, flags;
	int16_t from, to;           /* NPC indices */
	int8_t damage;              /* the weapon's and the ammunition's */
	uint8_t effects;            /* their ills */
	uint16_t shape;             /* what is drawn flying (its type; its frame by its way) */
	uint16_t leave;             /* the held type-frame left where it lands (0: none) */
	uint16_t burst;             /* the type whose explosion it is (the ammunition's, else the weapon's) */
	int16_t life;               /* ticks left (homing, returning; 0: none kept) */
	int16_t aim_x, aim_y;       /* where its target was when it turned to it */
	int16_t ref;                /* (at a spot: the item there, for its weapon's usecode; else 0) */
	uint16_t wtype;             /* its weapon's type (for the usecode its hit runs) */
	uint8_t leave_q, frame;
	int16_t x, y, z;            /* eighths of a cell (z of a level) */
	int16_t steps, first_steps; /* eighths left along the major way, and at the start */
	uint8_t major, middle, minor;
	int16_t mid_step, mid_err, mid_cor, min_step, min_err, min_cor;
} missiles[MISSILES];
static const int8_t path_x[6] = { 1, -1, 0, 0, 0, 0 }, path_y[6] = { 0, 0, 1, -1, 0, 0 },
	path_z[6] = { 0, 0, 0, 0, 1, -1 };
static const uint8_t missile_frames[6] = { 12, 20, 16, 8, 22, 14 };
static const int8_t missile_turns[4][4] = { { 0, 0, 1, -1 }, { 0, 0, -1, 1 }, { -1, 1, 0, 0 }, { 1, -1, 0, 0 } };

/* (the original's Path::initialize: the major, middle and minor ways and their errors) */
static void missile_path(struct Missile *m, int x0, int y0, int z0, int x1, int y1, int z1)
{
	int dx = x1 - x0, dy = y1 - y0, dz = z1 - z0;
	int major = dx < 0 ? 1 : 0, middle = dy < 0 ? 3 : 2, minor = dz < 0 ? 5 : 4;
	int steps = dx < 0 ? -dx : dx, mid = dy < 0 ? -dy : dy, min = dz < 0 ? -dz : dz, t;

	m->x = (int16_t) (x0 * 8 + 4);
	m->y = (int16_t) (y0 * 8 + 4);
	m->z = (int16_t) (z0 * 8 + 4);
	if (min > mid) { t = min; min = mid; mid = t; t = minor; minor = middle; middle = t; }
	if (steps < min) { t = min; min = steps; steps = t; t = minor; minor = major; major = t; }
	if (steps < mid) { t = mid; mid = steps; steps = t; t = middle; middle = major; major = t; }
	m->major = (uint8_t) major;
	m->middle = (uint8_t) middle;
	m->minor = (uint8_t) minor;
	m->mid_step = (int16_t) (mid * 2);
	m->mid_err = (int16_t) (mid * 2 - steps);
	m->mid_cor = (int16_t) (mid * 2 - 2 * steps);
	m->min_step = (int16_t) (min * 2);
	m->min_err = (int16_t) (min * 2 - steps);
	m->min_cor = (int16_t) (min * 2 - 2 * steps);
	m->steps = m->first_steps = (int16_t) (steps * 8);
	/* its frame by its way (the original's setFrame, its slope at the start; those turning as
	 * they fly keep theirs) */
	if (m->frame_step)
		return;
	int frame = missile_frames[major];
	if (major < 4) {
		int rise = middle < 4 ? mid * 2 : min * 2, turn = missile_turns[major][middle < 4 ? middle : minor];
		int slope = steps ? (rise << 3) / steps : 0;
		if (slope > 3)
			frame += turn;
		if (slope > 11)
			frame += turn;
		if (frame < 8)
			frame += 16;
		if (frame > 23)
			frame -= 16;
	}
	m->frame = (uint8_t) frame;
}

/* The missile turned to k where it is now (the original's home). */
static void missile_home(struct Missile *m, int k)
{
	int x, y;

	npc_place(k, &x, &y);
	m->to = (int16_t) k;
	m->aim_x = (int16_t) x;
	m->aim_y = (int16_t) y;
	missile_path(m, m->x >> 3, m->y >> 3, m->z >> 3, x, y, npc[k].z + 2);
}

static void missile_step(struct Missile *m, int way)
{
	m->x = (int16_t) (m->x + path_x[way]);
	m->y = (int16_t) (m->y + path_y[way]);
	m->z = (int16_t) (m->z + path_z[way]);
}

/* What i's weapon w fires: its projectile's type, and the held item it takes from (the
 * ammunition readied, the weapon itself thrown or its charges), or -1 for none; 0 when it cannot
 * (none ready, no charges, or nothing to fire). */
static int missile_of(int i, const uint8_t *w, int *from_item, const uint8_t **ammo)
{
	int family = (int16_t) (w[2] | w[3] << 8), proj = (int16_t) (w[4] | w[5] << 8);
	int type = w[0] | w[1] << 8, k;

	*from_item = -1;
	*ammo = NULL;
	if (family >= 0) {
		/* the ammunition readied (its slot, 8) of the weapon's family */
		k = e_held_in_slot(npc[i].number, 8);
		const uint8_t *a = k >= 0 ? record(ammo_dat, 13, e_held_tf(k) & 0x3ff) : NULL;
		if (a == NULL || (int16_t) (a[2] | a[3] << 8) != family || e_held_quantity(k) <= 0)
			return 0;
		*from_item = k;
		*ammo = a;
		proj = (int16_t) (a[4] | a[5] << 8);
	} else if (family == -2 || family == -3) {
		/* its charges (a wand's quality), or itself thrown: the one in its hand (none for a
		 * monster's own) */
		k = e_held_in_slot(npc[i].number, 1);
		if (k >= 0 && (e_held_tf(k) & 0x3ff) == type) {
			if (family == -2 && e_held_byte(k) <= 0)
				return 0;
			*from_item = k;
			if (family == -3)
				*ammo = record(ammo_dat, 13, type);     /* (those that come back have one) */
		}
	}
	return proj > 0 ? proj : 0;
}

/* The missile turned to the spot x, y, z (no one: what it meets on the way, else the spot). */
static void missile_aim(struct Missile *m, int x, int y, int z)
{
	m->to = -1;
	m->aim_x = (int16_t) x;
	m->aim_y = (int16_t) y;
	missile_path(m, m->x >> 3, m->y >> 3, m->z >> 3, x, y, z);
}

/* A missile of weapon w (and ammunition a; item the held one it takes from, or -1) drawn as
 * shape, fired by i (-1: an item at sx, sy, sz) at k (-1: the spot tx, ty, tz, with ref the item
 * there); reach > 0: it flies that many cells only (fired a way). 1 when it flies. */
static int launch(int i, int sx, int sy, int sz, const uint8_t *w, const uint8_t *a, int item, int shape,
	int k, int tx, int ty, int tz, int ref, int reach)
{
	struct Missile *m = NULL;
	int family;

	if (shape <= 0)
		return 0;
	for (int j = 0; j < MISSILES && m == NULL; j++)
		if (!missiles[j].on)
			m = &missiles[j];
	if (m == NULL)
		return 0;
	family = (int16_t) (w[2] | w[3] << 8);
	m->flags = (uint8_t) ((w[9] & 2 ? MF_HOMING | MF_CERTAIN : 0) | (w[9] & 1 ? MF_RETURNS : 0)
		| (w[7] & 2 ? MF_EXPLODES : 0) | (w[7] & 4 ? MF_PASSES : 0) | (w[8] & 1 ? MF_CERTAIN : 0));
	m->effects = w[11];
	if (a != NULL) {
		m->flags |= (uint8_t) ((a[7] & 4 ? MF_RETURNS : 0) | (a[7] & 0x40 ? MF_EXPLODES : 0) | (a[7] & 8 ? MF_PASSES : 0)
			| (a[7] & 2 ? MF_CERTAIN : 0) | (a[7] & 0x20 || family == -3 ? MF_KEEP : 0));
		m->effects |= a[10];
	}
	if (i < 0)
		m->flags &= (uint8_t) ~MF_RETURNS;
	m->burst = (uint16_t) (a != NULL ? a[0] | a[1] << 8 : w[0] | w[1] << 8);
	m->wtype = (uint16_t) (w[0] | w[1] << 8);
	m->ref = (int16_t) (k < 0 ? ref : 0);
	m->leave = 0;
	m->leave_q = 0;
	if (item >= 0) {
		uint16_t tf = e_held_tf(item);
		int q = e_held_quantity(item);
		if (family == -2) {
			/* a charge used: the wand gone with its last, if the original says it is used up */
			e_held_set_quality(item, e_held_byte(item) - 1);
			if (e_held_byte(item) <= 0 && (w[7] & 8)) {
				e_held_remove(item);
				weapon_changed(i);
				if (i != avatar && !(npc[i].status & 0x0800))
					select_weapon(i);
			}
		} else {
			/* one of the ammunition, or of what it throws, taken (left where it lands, as the
			 * original leaves it) */
			int counted = e_held_frame_counts(tf & 0x3ff);
			if (family == -3 && q <= 1)
				m->leave = tf, m->leave_q = (uint8_t) e_held_byte(item);
			else
				m->leave = (uint16_t) ((tf & 0x3ff) | (counted >= 0 ? counted << 10 : tf & 0x7c00)), m->leave_q = 1;
			if (q <= 1) {
				e_held_remove(item);
				if (family == -3)
					weapon_changed(i);
				if (family == -3 && !(m->flags & MF_RETURNS) && i != avatar && !(npc[i].status & 0x0800))
					select_weapon(i);      /* (the original's: another taken up) */
			} else
				e_held_set_quantity(item, q - 1);
		}
	}
	/* (the original's stop: bolts, charges, a monster's own and bursts never left) */
	if (family == -1 || family == -2 || (m->flags & MF_EXPLODES) || (a != NULL && (a[7] & 0x10)))
		m->leave = 0;
	{
		/* continuous (its ammunition, else its own record as ammunition, kept and removed at its
		 * stop: the original's) */
		const uint8_t *c = a != NULL ? a : record(ammo_dat, 13, shape);
		if (c != NULL && (c[7] & 0x30) == 0x30)
			m->flags |= MF_CONTINUOUS;
	}
	m->frame_step = (uint8_t) (w[9] >> 4);
	m->frame = 8;
	missile_path(m, sx, sy, sz, 0, 0, 0);       /* (from where it is fired) */
	if (k >= 0)
		missile_home(m, k);
	else
		missile_aim(m, tx, ty, tz);
	if (reach > 0 && m->steps > reach * 8)
		m->steps = m->first_steps = (int16_t) (reach * 8);
	m->on = 1;
	m->from = (int16_t) i;
	m->shape = (uint16_t) shape;
	m->speed = (uint8_t) (w[9] >> 2 & 3);
	m->damage = (int8_t) ((int8_t) w[6] + (a != NULL ? (int8_t) a[6] : 0));
	m->life = (int16_t) (m->flags & MF_HOMING ? ((w[8] >> 3) == 31 ? 6000 : (w[8] >> 3) * 10)
		: m->flags & MF_RETURNS ? (w[8] >> 3) * 10 : 0);
	if (w[15] != 0)
		e_sound(w[15] - 1, (int16_t) sx, (int16_t) sy);
	return 1;
}

/* Whether a missile from i would reach k (the original's HasLineOfFire, its test missile): its
 * path from i's chest to k's, stopped by a wall or a door, or by another standing in the way. */
static int line_of_fire(int i, int k)
{
	struct Missile t;
	int x0, y0, x1, y1;

	npc_place(i, &x0, &y0);
	npc_place(k, &x1, &y1);
	if (far_of(x0, y0, x1, y1) <= 1)
		return 1;
	memset(&t, 0, sizeof t);
	t.frame_step = 1;           /* (no frame worked out) */
	missile_path(&t, x0, y0, npc[i].z + 2, x1, y1, npc[k].z + 2);
	int cx = x0, cy = y0, cz = t.z >> 3;
	while (t.steps > 0) {
		missile_step(&t, t.major);
		t.steps--;
		if (t.mid_err < 0)
			t.mid_err = (int16_t) (t.mid_err + t.mid_step);
		else {
			missile_step(&t, t.middle);
			t.mid_err = (int16_t) (t.mid_err + t.mid_cor);
		}
		if (t.min_err < 0)
			t.min_err = (int16_t) (t.min_err + t.min_step);
		else {
			missile_step(&t, t.minor);
			t.min_err = (int16_t) (t.min_err + t.min_cor);
		}
		int nx = t.x >> 3, ny = t.y >> 3, nz = t.z >> 3;
		if (nx == cx && ny == cy && nz == cz)
			continue;
		cx = nx;
		cy = ny;
		cz = nz;
		if (nx == x1 && ny == y1)
			return 1;
		if (nz < 0 || nz > 15 || e_cell_solid((int16_t) nx, (int16_t) ny, nz))
			return 0;
		for (int s = 0; s < E_MOVERS; s++) {
			int q = s == 0 ? avatar : slot_npc[s];
			if (q >= 0 && q != i && q != k && !(npc[q].status & 0x8000) && npc[q].x == nx && npc[q].y == ny
				&& nz >= npc[q].z && nz < npc[q].z + 4)
				return 0;
		}
	}
	return 1;
}

/* i fires its weapon at k: 1 when it does. */
static int fire(int i, int k)
{
	const uint8_t *w = weapon_of(i), *a;
	int item, shape, x0, y0, x1, y1;

	if (w == NULL || (shape = missile_of(i, w, &item, &a)) == 0)
		return 0;
	npc_place(i, &x0, &y0);
	npc_place(k, &x1, &y1);
	return launch(i, x0, y0, npc[i].z + 2, w, a, item, shape, k, x1, y1, npc[k].z + 2, 0, 0);
}

/* NPC k as the usecode knows it. */
static int npc_ref(int k)
{
	return k == avatar ? -356 : -(int) npc[k].number;
}

/* The usecode a weapon's hit runs (WEAPONS.DAT's function, event 4) on what it struck (0: none). */
static void weapon_event(const uint8_t *w, int ref)
{
	int fn = w != NULL ? w[13] | w[14] << 8 : 0;

	if (fn != 0)
		e_uc_request_function(fn, ref, 4);
}

/* (the original's: each explosive type's effect and sound; each effect's radius) */
static const uint16_t burst_types[11] = { 554, 769, 565, 856, 78, 621, 704, 639, 399, 702, 287 };
static const uint8_t burst_sprites[12] = { 19, 6, 18, 5, 4, 4, 4, 8, 13, 4, 23, 5 };
static const int8_t burst_sounds[12] = { 7, 36, 7, 65, 8, 9, 9, 63, 65, 9, 65, -1 };
static const uint8_t burst_radii[25] = { 3, 3, 3, 3, 7, 7, 3, 14, 4, 3, 3, 3, 3, 3, 3, 3, 3, 3, 4, 5, 3, 3, 0, 6, 2 };

/* The missile bursts at x, y, z: its effect played, its sound, and its damage done to all within
 * its radius (not the one that fired it), in sight of it unless it passes walls. */
static void explode(struct Missile *m, int x, int y, int z)
{
	int b = 0;

	while (b < 11 && burst_types[b] != m->burst)
		b++;
	int effect = burst_sprites[b], r = burst_radii[effect];
	if (burst_sounds[b] >= 0)
		e_sound(burst_sounds[b], (int16_t) x, (int16_t) y);
	e_sprite_play(effect, (int16_t) (x - z / 2), (int16_t) (y - z / 2), 0, 0, 0, -1);
	for (int s = 0; s < E_MOVERS; s++) {
		int k = s == 0 ? avatar : slot_npc[s], kx, ky;
		if (k < 0 || k == m->from || (npc[k].status & 0x8000))
			continue;
		npc_place(k, &kx, &ky);
		if (kx < x - r || kx > x + r || ky < y - r || ky > y + r)
			continue;
		if (!(m->flags & MF_PASSES)
			&& !e_clear_line((int16_t) x, (int16_t) y, (uint8_t) z, npc[k].x, npc[k].y, (uint8_t) (npc[k].z + 2)))
			continue;
		strike(m->from, k, m->damage, m->effects);
		weapon_event(record(weapons_dat, 21, m->wtype), npc_ref(k));
	}
}

/* The missile come down at its cell (hit: k struck): what it leaves put there; it is done. */
static void missile_land(struct Missile *m, int hit)
{
	int x = m->x >> 3, y = m->y >> 3, z = m->z >> 3;

	m->on = 0;
	e_missile_show((int) (m - missiles), 0, 0, 0, 0);
	if (m->leave != 0 && (!hit || (m->flags & MF_KEEP))) {
		z = z < 0 ? 0 : z > 15 ? 15 : z;
		while (z > 0 && !e_can_stand(m->leave, (int16_t) x, (int16_t) y, (uint8_t) z))
			z--;
		e_thing_put(m->leave, (int16_t) x, (int16_t) y, (uint8_t) z, m->leave_q, NULL);
	}
}

/* A returning missile back in its thrower's hand (else carried; else, no room, dropped). */
static void missile_caught(struct Missile *m)
{
	int i = m->from, n = npc[i].number;
	int k = m->leave ? e_held_add(m->leave, m->leave_q, E_HELD_ON(n)) : -1;

	m->on = 0;
	e_missile_show((int) (m - missiles), 0, 0, 0, 0);
	if (m->leave && k < 0) {
		m->on = 1;
		missile_land(m, 0);
		return;
	}
	if (k >= 0 && e_held_ready(k, n, 1))
		weapon_changed(i);
}

/* A tick of the missiles: each flies its speed; at its mark (or meeting its target on the way)
 * the hit rolled. */
void kind_missiles_tick(void)
{
	for (int j = 0; j < MISSILES; j++) {
		struct Missile *m = &missiles[j];
		if (!m->on)
			continue;
		int k = m->to, done = 0, x, y;
		int gone = k < 0 || (npc[k].status & 0x8000);
		if ((m->flags & (MF_HOMING | MF_BACK)) && !gone) {
			/* homing, or coming back: turned to where its target (or thrower) is now */
			npc_place(k, &x, &y);
			if (x != m->aim_x || y != m->aim_y)
				missile_home(m, k);
		}
		int n = m->speed == 0 ? 4 : m->speed == 1 ? 8 : 16, burst = 0;
		int cx = m->x >> 3, cy = m->y >> 3, cz = m->z >> 3;
		for (int t = 0; t < n && !done; t++) {
			if (m->steps <= 0 && (m->flags & MF_CONTINUOUS)) {
				if (!gone)
					missile_home(m, k);     /* (on to its target again; on it, or it gone: bursting there) */
				if (m->steps <= 0) {
					if (!burst && (m->flags & MF_EXPLODES))
						explode(m, m->x >> 3, m->y >> 3, m->z >> 3);
					burst = 1;
					break;
				}
			}
			if (m->steps <= 0) {
				done = 1;
				break;
			}
			missile_step(m, m->major);
			m->steps--;
			if (m->mid_err < 0)
				m->mid_err = (int16_t) (m->mid_err + m->mid_step);
			else {
				missile_step(m, m->middle);
				m->mid_err = (int16_t) (m->mid_err + m->mid_cor);
			}
			if (m->min_err < 0)
				m->min_err = (int16_t) (m->min_err + m->min_step);
			else {
				missile_step(m, m->minor);
				m->min_err = (int16_t) (m->min_err + m->min_cor);
			}
			int nx = m->x >> 3, ny = m->y >> 3, nz = m->z >> 3;
			if ((m->flags & MF_CONTINUOUS) && !burst && (nx != cx || ny != cy || nz != cz)) {
				burst = 1;          /* (once an update, where it was: ApplyHitAtCoords) */
				if (m->flags & MF_EXPLODES)
					explode(m, cx, cy, cz);
			}
			if (nz < 0 || nz > 15)
				done = 3;           /* (out of the world's levels: down) */
			else if ((nx != cx || ny != cy || nz != cz) && !gone && npc[k].x == nx && npc[k].y == ny)
				done = 2;           /* (its target met on the way) */
			else if ((nx != cx || ny != cy || nz != cz) && !(m->flags & (MF_BACK | MF_PASSES))) {
				/* something in the way (the original's): one there (not who fired it) struck by the
				 * roll of its damage, less the farther it has come, against that one's combat
				 * (else on past it); a wall, a door: it stops, down where it was */
				int o = -1;
				for (int s = 0; s < E_MOVERS && o < 0; s++) {
					int q = s == 0 ? avatar : slot_npc[s];
					if (q >= 0 && !(npc[q].status & 0x8000) && npc[q].x == nx && npc[q].y == ny
						&& nz >= npc[q].z && nz < npc[q].z + 4)
						o = q;
				}
				if (o >= 0 && o != m->from && m->speed != 4) {
					int far0 = m->first_steps > 0 ? m->first_steps : 1;
					if (roll_win((far0 - (m->steps >> 3)) * m->damage / far0, npc[o].combat)) {
						m->to = (int16_t) (k = o);
						gone = 0;
						m->flags |= MF_CERTAIN;
						done = 2;
					}
				} else if (o < 0 && e_cell_solid((int16_t) nx, (int16_t) ny, nz)) {
					m->x = (int16_t) (cx * 8 + 4);
					m->y = (int16_t) (cy * 8 + 4);
					m->z = (int16_t) (cz * 8);
					done = 3;
				}
			}
			cx = nx;
			cy = ny;
			cz = nz;
			if (done == 2 && (m->flags & MF_CONTINUOUS))
				done = 0;           /* (at its target: on, about it, till its time is out) */
		}

		if (m->frame_step)
			m->frame = (uint8_t) (((m->frame + m->frame_step - 8) & 15) + 8);
		if (m->life > 0 && --m->life == 0 && !done)
			done = 3;               /* (its time out: it comes down where it is) */
		if (!done) {
			e_missile_show(j, (uint16_t) (m->shape | m->frame << 10), m->x, m->y, (int16_t) (m->z / 2));
			continue;
		}
		if (m->flags & MF_BACK) {
			/* back: caught (its thrower there), else down where it is */
			if (done != 3 && !gone && k == m->from && far_of(npc[k].x, npc[k].y, m->x >> 3, m->y >> 3) <= 1)
				missile_caught(m);
			else
				missile_land(m, 0);
			continue;
		}
		/* at its mark: a burst there; else its target struck if the roll says so (a homing one
		 * always), else a miss */
		int hit = 0;
		const uint8_t *w = record(weapons_dat, 21, m->wtype);
		if (m->flags & MF_EXPLODES)
			explode(m, m->x >> 3, m->y >> 3, m->z >> 3);
		else if (!gone && done != 3) {
			npc_place(k, &x, &y);
			if (far_of(x, y, m->x >> 3, m->y >> 3) <= 1
				&& ((m->flags & MF_CERTAIN) || m->from < 0 || roll_hit(m->from, k))) {
				hit = 1;
				if (m->damage != 0)
					e_sound(1, npc[k].x, npc[k].y);
				strike(m->from, k, m->damage, m->effects);
				weapon_event(w, npc_ref(k));
			}
		} else if (k < 0 && done != 3)
			weapon_event(w, m->ref);    /* (at its spot: on the item there, else none) */
		if ((m->flags & MF_RETURNS) && m->from >= 0 && !(npc[m->from].status & 0x8000) && done != 3) {
			/* a returning one turns back to the hand that threw it */
			m->flags |= MF_BACK;
			missile_home(m, m->from);
			e_missile_show(j, (uint16_t) (m->shape | m->frame << 10), m->x, m->y, (int16_t) (m->z / 2));
			continue;
		}
		missile_land(m, hit);
	}
}

/* i strikes with the weapon of type wtype at k (-1: the spot x, y, z, ref the item there) (the
 * original's StrikeItemWithWeapon, ResolveAttack): a missile when the weapon is ranged (always a
 * missile weapon, else past its reach), else a blow; its own weapon's ammunition or charges taken,
 * one given (a spell's) none. 1 when it is done. */
int kind_strike(int i, int k, int x, int y, int z, int ref, int wtype)
{
	const uint8_t *w = record(weapons_dat, 21, wtype), *a = NULL;
	int ix, iy, item = -1, shape;

	if (i < 0 || w == NULL || (npc[i].status & 0x8000) || (k >= 0 && (npc[k].status & 0x8000)))
		return 0;
	if (k >= 0) {
		npc_place(k, &x, &y);
		z = npc[k].z + 2;
	}
	npc_place(i, &ix, &iy);
	int delta = far_of(ix, iy, x, y), uses = w[8] >> 1 & 3, range = w[8] >> 3;
	int ranged = uses == 3 || delta > range, proj = (int16_t) (w[4] | w[5] << 8);
	if ((uses == 0 || uses == 3) && delta > range)
		return 0;
	if (x != ix || y != iy)
		face(i, e_way_of(x - ix, y - iy));
	if (w == weapon_of(i)) {
		if ((shape = missile_of(i, w, &item, &a)) == 0 && ranged)
			return 0;               /* (its own: no ammunition, no charges) */
	} else {
		shape = proj == -3 ? wtype : proj;
		a = record(ammo_dat, 13, wtype);
	}
	if (ranged)
		return launch(i, ix, iy, npc[i].z + 2, w, a, item, shape, k, x, y, z, ref, 0);
	/* a blow: the hit rolled (on one), then a burst there, or its damage and ills */
	if (k >= 0 && !(w[8] & 1) && !roll_hit(i, k))
		return 1;
	if (w[7] & 2) {
		struct Missile b;
		memset(&b, 0, sizeof b);
		b.from = (int16_t) i;
		b.burst = (uint16_t) wtype;
		b.wtype = (uint16_t) wtype;
		b.flags = (uint8_t) (w[7] & 4 ? MF_PASSES : 0);
		b.damage = (int8_t) w[6];
		b.effects = w[11];
		explode(&b, x, y, z);
		return 1;
	}
	if (k >= 0)
		strike(i, k, (int8_t) w[6], w[11]);
	weapon_event(w, k >= 0 ? npc_ref(k) : ref);
	return 1;
}

/* ReduceHealth: k's hit points down d (no armour). ApplyDamage: k struck as by one of strength
 * str with a weapon of damage (its armour against it): what it took. */
void kind_reduce(int k, int d)
{
	if (k >= 0 && k < nnpc && !(npc[k].status & 0x8000) && d > 0)
		harm(-1, k, d);
}

int kind_deal(int k, int str, int damage)
{
	if (k < 0 || k >= nnpc || (npc[k].status & 0x8000))
		return 0;
	return hurt(-1, k, damage_of(str, damage));
}

static int spawn(int type, int16_t x, int16_t y, uint8_t z, int align, int work);

/* Summon (and Clone, of type): a monster of type on the avatar's side made at a free spot
 * beside it (the original's spawnGroup, summoned: within 10 across and 8 down), fighting its
 * foes: its index, or -1. */
int kind_summon(int type)
{
	int16_t ax, ay;
	uint8_t az;

	if (avatar < 0)
		return -1;
	ax = npc[avatar].x;
	ay = npc[avatar].y;
	az = npc[avatar].z;
	for (int r = 1; r <= 10; r++)
		for (int dy = -r; dy <= r; dy++)
			for (int dx = -r; dx <= r; dx++) {
				if ((dx > -r && dx < r && dy > -r && dy < r) || dy < -8 || dy > 8)
					continue;
				int taken = 0;
				for (int o = 0; o < nnpc && !taken; o++)
					taken = !(npc[o].status & 0x8000) && npc[o].x == ax + dx && npc[o].y == ay + dy;
				if (!taken && e_can_stand((uint16_t) type, (int16_t) (ax + dx), (int16_t) (ay + dy), az))
					return spawn(type, (int16_t) (ax + dx), (int16_t) (ay + dy), az, 1, K_COMBAT);
			}
	return -1;
}

/* Armageddon: every NPC but the avatar, Lord British and Batlin dead. */
static uint8_t armageddon_done;     /* (no guards after it) */

void kind_armageddon(void)
{
	armageddon_done = 1;
	for (int i = 0; i < nnpc; i++) {
		int type = npc[i].tf & 0x3ff;
		if (i != avatar && type != 466 && type != 482 && !(npc[i].status & 0x8000)) {
			npc[i].hit_points = (uint8_t) -10;
			kill_npc(i);
		}
	}
}

/* ---- charm (the original's CharmNpc, UncharmNpc) ---- */

/* Those fighting k let go of it (the original's: dead a moment, out of the fight), to choose
 * again; its sides changed. */
static void let_go(int k)
{
	for (int j = 0; j < nnpc; j++) {
		struct Doing *d = &doing[j];
		if (d->depth && cur(d)->kind == K_COMBAT && cur(d)->x == k)
			cur(d)->state = 0;
		if (d->oppressor == k)
			d->oppressor = -1;
	}
}

/* k fights again for its side (when fighting is its work). */
static void fight_anew(int k)
{
	if (k != avatar && npc[k].activity == K_COMBAT) {
		set_kind(k, K_COMBAT);
		cur(&doing[k])->state = 1;
		cur(&doing[k])->x = -1;
	}
}

/* k charmed to side (its own kept, the status's 0x60, the first time), unless its kind is safe
 * from charms or power, or it is dead. The avatar too: on that side, it fights the party (in
 * combat, as the original's: its blows at the nearest of them), and they it. */
void kind_charm(int k, int side)
{
	const uint8_t *m;

	if (k < 0 || k >= nnpc || (npc[k].status & 0x8000))
		return;
	m = record(monsters_dat, 25, npc[k].tf & 0x3ff);
	if (m != NULL && ((m[6] & 4) || (m[2] & 2)))
		return;
	struct ENpc *p = &npc[k];
	if (!(p->status & 0x0100))
		p->status = (uint16_t) ((p->status & ~0x60u) | (uint16_t) ((p->status >> 3 & 3) << 5));
	p->status |= 0x0100;
	let_go(k);
	p->status = (uint16_t) ((p->status & ~0x18u) | (uint16_t) ((side & 3) << 3));
	fight_anew(k);
}

/* k's charm over: its own side back. */
void kind_uncharm(int k)
{
	if (k < 0 || k >= nnpc || !(npc[k].status & 0x0100) || (npc[k].status & 0x8000))
		return;
	struct ENpc *p = &npc[k];
	p->status &= (uint16_t) ~0x0100;
	let_go(k);
	p->status = (uint16_t) ((p->status & ~0x18u) | (uint16_t) ((p->status >> 5 & 3) << 3));
	fight_anew(k);
}

/* ---- crimes (the original's ReportCrime, callGuards, SetGuardsOnAvatar, the arrest) ---- */

#define GUARD 946

/* Whether i thinks (the original's IsSentient: its kind's intelligence 6 or more). */
static int sentient(int i)
{
	const uint8_t *m = record(monsters_dat, 25, npc[i].tf & 0x3ff);

	return m == NULL || (m[4] >> 2) >= 6;
}

static int party_size(void)
{
	int n = 0;

	for (int k = 0; k < nnpc; k++)
		if (k != avatar && (npc[k].status & 0x0800) && !(npc[k].status & 0x8000))
			n++;
	return n;
}

/* The guards (spawned, 946, chaotic) set on the avatar: each fighting it (SetGuardsOnAvatar). */
void kind_guards_on_avatar(void)
{
	e_music_play(11);
	for (int k = 0; k < nnpc; k++) {
		struct Doing *d = &doing[k];
		if (npc[k].number < SPAWNED || (npc[k].tf & 0x3ff) != GUARD || !in_near_window(npc[k].x, npc[k].y)
			|| npc[k].activity != K_COMBAT || (npc[k].status & 0x8080) || d->attack_mode == ATTACK_FLEE)
			continue;
		set_kind(k, K_COMBAT);
		cur(d)->state = 1;
		cur(d)->x = (int16_t) avatar;
		d->oppressor = (int16_t) avatar;
	}
}

/* A guard (or one summoned) put 24 to 32 cells from the avatar, straight off one way (the
 * original's PlaceNpcNearAvatar): 1, or 0 when there is nowhere. */
static int place_guard(int i)
{
	int first = rnd(8) & ~1;
	uint16_t tf = e_walk_frame(npc[i].tf & 0x3ff, 2, 0);

	for (int r = 0; r < 10; r += 2)
		for (int w = first; w < first + 8; w += 2) {
			int x = me_x + way_x[w & 7] * (r + 24), y = me_y + way_y[w & 7] * (r + 24);
			if (in_near_window(x, y) && e_can_stand(tf, (int16_t) x, (int16_t) y, 0)) {
				int16_t was_x = npc[i].x, was_y = npc[i].y;
				npc[i].x = (int16_t) x;
				npc[i].y = (int16_t) y;
				npc[i].z = 0;
				/* (only where it can walk to the avatar from, in 100 steps: the original's) */
				planned = 0;    /* (this one planned now, whatever else was this step) */
				int r = path_next_to(i, avatar, 100) && doing[i].walking != W_NONE;
				stop_walk(i);
				if (!r) {
					npc[i].x = was_x;
					npc[i].y = was_y;
					continue;
				}
				doing[i].place_x = doing[i].goal_x = (int16_t) x;
				doing[i].place_y = doing[i].goal_y = (int16_t) y;
				return 1;
			}
		}
	return 0;
}

/* The guards called (callGuards): one to three more chaotic guards, no more than the party and
 * two in all, coming from off the screen to arrest the avatar (quiet: to fight it at once). */
static void call_guards(int quiet)
{
	int count = 0, n;

	if (armageddon_done || avatar < 0)
		return;
	for (int k = 0; k < nnpc; k++)
		if (npc[k].number >= SPAWNED && (npc[k].tf & 0x3ff) == GUARD && (npc[k].status >> 3 & 3) == 3
			&& !(npc[k].status & 0x8000) && in_near_window(npc[k].x, npc[k].y))
			count++;
	n = rnd(3) + 1;
	if (n + count > party_size() + 2)
		n = party_size() - count + 2;
	if (n <= 0)
		return;
	for (int j = 0; j < n; j++) {
		int i = spawn(GUARD, me_x, me_y, 0, 3, K_COMBAT);
		if (i < 0)
			break;
		if (!place_guard(i)) {
			npc[i].status |= 0x8000;    /* (nowhere: given up, its slot free again) */
			break;
		}
		struct Doing *d = &doing[i];
		cur(d)->state = 1;
		if (!quiet) {
			cur(d)->x = (int16_t) avatar;
			push(i, K_ARREST, -1, -1);
		}
	}
	world_repick();
	if (quiet)
		kind_guards_on_avatar();
	else
		e_music_play(10);
}

void kind_call_guards(int quiet)
{
	call_guards(quiet);
}

/* A crime seen to (ReportCrime): ref the item taken (0: none), at x, y, z (owned: it has a
 * place); hostile, an attack, else a theft. Those about who saw it (neutral, thinking, within
 * 20 cells of the avatar or the item, in sight of either; some asleep woken) call out and
 * follow the avatar about (the hound), or fight it if it was an attack (or they were fighting,
 * or one hounding it already), then calling the guards. Seen by none, the usecode's (0x633 an
 * attack, 0x63a a theft: a party member's scolding) when usable. */
void kind_report_crime(int ref, int16_t ox, int16_t oy, uint8_t oz, int owned, int hostile, int usable)
{
	int noticed = 0, alerted = 0;

	if (avatar < 0 || e_dungeon(npc[avatar].x, npc[avatar].y, npc[avatar].z, e_shape_height(npc[avatar].tf & 0x3ff)))
		return;
	for (int k = 0; k < nnpc; k++) {
		struct ENpc *p = &npc[k];
		struct Doing *d = &doing[k];
		int type = p->tf & 0x3ff, woken = 0;
		if (k == avatar || !in_near_window(p->x, p->y)
			|| (far_of(p->x, p->y, me_x, me_y) > 20 && (!owned || far_of(p->x, p->y, ox, oy) > 20))
			|| (p->status & 0x0800) || d->attack_mode == ATTACK_FLEE || !sentient(k) || (p->status >> 3 & 3) != 0
			|| p->activity == K_WAIT || type == 519 || type == 317 || type == 299)
			continue;
		if ((p->status & 0x1000) || (int8_t) p->hit_points <= 0 || (p->status & 0x8000))
			continue;
		if (p->status & 0x0080) {
			if (p->activity == K_SLEEP && p->number != 150 && chance(3))
				woken = 1;
			else
				continue;
		}
		if (!e_clear_line(npc[avatar].x, npc[avatar].y, npc[avatar].z, p->x, p->y, p->z)
			&& !(owned && e_clear_line(ox, oy, oz, p->x, p->y, p->z)))
			continue;
		noticed = 1;
		if (woken)
			wake_up(k);
		if ((d->depth && cur(d)->kind == K_HOUND && chance(3)) || p->activity == K_COMBAT)
			alerted = hostile = 1;
		if (!sees(k, avatar)) {
			bark(k, 133, 3);            /* (the avatar unseen: a voice from nowhere) */
			continue;
		}
		if (hostile && !woken) {
			bark(k, 60, 3);
			set_kind(k, K_COMBAT);
			cur(d)->state = 1;
			cur(d)->x = (int16_t) avatar;
			d->oppressor = (int16_t) avatar;
			alerted = 1;
			continue;
		}
		bark(k, woken ? 149 : 110, woken ? 6 : 3);
		set_kind(k, p->activity);
		if (p->number < 256)
			cur(d)->state = 255;        /* (after the hound, its schedule from the start) */
		push(k, K_HOUND, -1, -1);
		cur(d)->state = 1;
	}
	if (noticed) {
		if (hostile && alerted)
			call_guards(0);
	} else if (usable)
		e_uc_request_function(hostile ? 0x633 : 0x63a, ref, 1);
}

/* Arrest (ArrestAvatarSchedule): a guard walks up to the avatar, calling out, and within 2 cells
 * in its sight stands and runs the arrest (0x625, event 1); then loiters. */
static int arrest(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);

	switch (l->state) {
	case 0:
		l->state = 1;
		return 0;
	case 1:
		if (!sees(i, avatar) || !path_next_to(i, avatar, 75)) {
			l->state = 0;
			push(i, K_LOITER, -1, -1);
			cur(d)->state = 1;
		} else if (d->depth < 2 || d->level[d->depth - 2].x != avatar)
			pop(i, -1);
		else if (far_of(npc[i].x, npc[i].y, me_x, me_y) <= 2
			&& e_clear_line(npc[i].x, npc[i].y, npc[i].z, me_x, me_y, npc[avatar].z))
			l->state++;
		else if (chance(35))
			bark(i, 23, 3);
		return 0;
	case 2:
		POST(i, P(F_STAND));
		return 0;
	case 3:
		l->state++;
		e_uc_request_function(0x625, npc_ref(i), 1);
		return 0;
	case 4:
		set_kind(i, K_LOITER);
		cur(d)->state = 1;
		return 0;
	}
	return 0;
}

/* SetToAttack: who is to strike what, with what, when its script says (the attack step). */
#define ATTACKERS 8
static struct {
	int16_t i, k, x, y, ref;
	uint8_t z;
	uint16_t wtype;
} attackers[ATTACKERS];
static int nattackers;

int kind_set_attack(int i, int k, int x, int y, int z, int ref, int wtype)
{
	int j = 0;

	if (i < 0 || record(weapons_dat, 21, wtype) == NULL)
		return 0;
	while (j < nattackers && attackers[j].i != i)
		j++;
	if (j == nattackers) {
		if (nattackers == ATTACKERS)
			memmove(&attackers[0], &attackers[1], (ATTACKERS - 1) * sizeof attackers[0]), j = --nattackers;
		nattackers++;
	}
	attackers[j].i = (int16_t) i;
	attackers[j].k = (int16_t) k;
	attackers[j].x = (int16_t) x;
	attackers[j].y = (int16_t) y;
	attackers[j].z = (uint8_t) z;
	attackers[j].ref = (int16_t) ref;
	attackers[j].wtype = (uint16_t) wtype;
	return 1;
}

int kind_attack(int i)
{
	for (int j = 0; j < nattackers; j++)
		if (attackers[j].i == i)
			return kind_strike(i, attackers[j].k, attackers[j].x, attackers[j].y, attackers[j].z,
				attackers[j].ref, attackers[j].wtype);
	return 0;
}

/* FireProjectile: a missile of type proj (weapon wtype, ammunition atype) fired from x, y, z its
 * way (0-7) the weapon's range, fast, of damage (as the original passes it). */
int kind_fire_from(int x, int y, int z, int way, int proj, int damage, int wtype, int atype)
{
	const uint8_t *w = record(weapons_dat, 21, wtype);
	int r;

	if (w == NULL || way < 0 || way > 7)
		return 0;
	r = w[8] >> 3;
	if (!launch(-1, x, y, z, w, record(ammo_dat, 13, atype), -1, proj, -1, x + way_x[way] * r, y + way_y[way] * r, z, 0, r))
		return 0;
	for (int j = 0; j < MISSILES; j++)
		if (missiles[j].on && missiles[j].from == -1 && missiles[j].shape == proj) {
			missiles[j].speed = 2;
			missiles[j].damage = (int8_t) damage;
		}
	return 1;
}

static void knock_out(int i)
{
	struct Doing *d = &doing[i];

	npc[i].status |= 0x0080;
	stop_walk(i);
	d->script_len = 0;
	d->pose = F_LIE;
	show(i);
	kind_script_shown(i);       /* (the avatar: the backend takes its look) */
}

/* One knocked out (or asleep, not in bed) coming to: up again (kneeling, standing). */
static void come_to(int i)
{
	npc[i].status &= (uint16_t) ~0x0080;
	if (doing[i].pose != F_LIE)
		return;
	doing[i].pose = F_KNEEL;
	show(i);
	kind_script_shown(i);
	if (i != avatar)
		POST(i, WAIT(2), P(F_STAND));
	else {
		doing[i].pose = F_STAND;
		show(i);
		kind_script_shown(i);
	}
}

/* i's hurt of d of damage type kind (0 plain, 1 fire...: the original's ReduceHealth): none if
 * its kind is immune, twice if it is vulnerable. */
static void hurt_by(int i, int d, int kind)
{
	const uint8_t *m = record(monsters_dat, 25, npc[i].tf & 0x3ff);
	if (m != NULL && (m[11] >> kind & 1))
		return;
	if (m != NULL && (m[10] >> kind & 1))
		d <<= 1;
	harm(-1, i, d);
}

/* Something i stands in (the original's CheckContactEffects, ApplyContactEffect): a campfire (lit)
 * or a fire field burning (2-3, fire), caltrops (1); a poison field (frame 6 on) poisoning, a sleep
 * field putting to sleep (those not safe from it), the field then dying down. */
static void contact(int i)
{
	static const uint16_t types[5] = { 825, 895, 900, 902, 756 };
	struct ENpc *p = &npc[i];

	p->status &= (uint16_t) ~0x0400;   /* (the original's: hurt by one this step, so far not) */
	int fx, fy;
	struct EThing t[4];

	e_shape_footprint(p->tf, &fx, &fy);
	/* (none of the five in the chunks it stands in, nearly always: asked once, not five times) */
	if (!e_fields_in((int16_t) (p->x - fx), (int16_t) (p->y - fy), (int16_t) (p->x + 3), (int16_t) (p->y + 3)))
		return;
	int top = p->z + e_shape_height(p->tf & 0x3ff) - 1;
	for (int k = 0; k < 5; k++) {
		int n = e_things(types[k], (int16_t) (p->x - fx), (int16_t) (p->y - fy), (int16_t) (p->x + 3), (int16_t) (p->y + 3), t, 4);
		for (int j = 0; j < n; j++) {
			int tx, ty, frame = t[j].tf >> 10 & 31;
			e_shape_footprint(t[j].tf, &tx, &ty);
			if (t[j].x < p->x - fx || t[j].x - tx > p->x || t[j].y < p->y - fy || t[j].y - ty > p->y
				|| t[j].z + e_shape_height(types[k]) - 1 < p->z || t[j].z > top)
				continue;
			const uint8_t *m = record(monsters_dat, 25, p->tf & 0x3ff);
			int both = 0;
			switch (types[k]) {
			case 825:
				if (frame == 8)
					continue;
				/* fall through */
			case 895: hurt_by(i, rnd(2) + 2, 1); break;
			case 756: hurt_by(i, 1, 0); break;
			case 900:
				if (frame >= 6 && !(p->status & 0x2000) && !(m != NULL && (m[4] & 1)))
					p->status |= 0x2000, both = 1;
				break;
			case 902:
				if (frame >= 6 && !(p->status & 0x8080) && !(m != NULL && ((m[6] & 4) || (m[2] & 1))))
					knock_out(i), both = 1;
				break;
			}
			p->status |= 0x0400;
			if (both) {
				/* (the field dying down a frame at a time) */
				uint8_t s[8] = { I_MARK, 0, I_PREV_MIN, 0, I_WAIT, 1, I_LOOP, (uint8_t) frame };
				post_thing(&t[j], s, 8, 1);
			}
			return;
		}
	}
}

void kind_stepped(int i)
{
	/* (stepped into one: TripContactItem's, unless hurt by one since it was last looked at) */
	if (i >= 0 && !(npc[i].status & 0x8400) && (int8_t) npc[i].hit_points > 0)
		contact(i);
}

/* The original's UpdateNPCStatus, a tick: the hour come round (hour), every NPC hurt heals a
 * sixteenth of its strength (one at least; the party's only when well fed), one down coming to
 * above 0, people's mana half back, the party's food one less;
 * and those about (in the mover slots, the avatar too) by chance: one down a hit point (15 in
 * 1000, up at 1), one asleep out of bed waking (10), poison, charm, paralysis, the curse and
 * protection wearing off (5, 5, 10, 5, 5 in 1000; poison 5 in 10000), poison hurting (5). */
void kind_status_tick(int hour)
{
	for (int i = 0; i < nnpc && hour; i++) {
		struct ENpc *p = &npc[i];
		if (p->status & 0x8000)
			continue;
		int hp = (int8_t) p->hit_points, party = (p->status & 0x0800) != 0;
		/* (the party's healing only when well fed: food 10 or more, or down) */
		if (hp < p->strength && (hp <= 0 || !party || E_FOOD(p) >= 10)) {
			int inc = p->strength >> 4 ? p->strength >> 4 : 1;
			hp = hp + inc > p->strength ? p->strength : hp + inc;
			int was_down = (int8_t) p->hit_points <= 0;
			p->hit_points = (uint8_t) hp;
			if (was_down && hp > 0 && (p->status & 0x0080) && doing[i].pose == F_LIE
				&& !(doing[i].depth && cur(&doing[i])->kind == K_SLEEP))
				come_to(i);
		}
		/* people's mana back, half the way to their magic (one at least); the party's food down */
		if (e_shape_class(p->tf & 0x3ff) == 12 && p->mana < p->magic) {
			int m = (p->mana + p->magic + 1) / 2;
			p->mana = (uint8_t) (m == p->mana ? m + 1 : m);
		}
		if (party && E_FOOD(p) > 0)
			E_SET_FOOD(p, E_FOOD(p) - 1);
	}
	for (int s = 0; s < E_MOVERS; s++) {
		int i = s == 0 ? avatar : slot_npc[s];
		if (i < 0 || (npc[i].status & 0x8000))
			continue;
		struct ENpc *p = &npc[i];
		int in_bed = doing[i].depth && cur(&doing[i])->kind == K_SLEEP;
		if ((int8_t) p->hit_points <= 0 && rnd(1000) < 15) {
			p->hit_points = (uint8_t) ((int8_t) p->hit_points + 1);
			if ((int8_t) p->hit_points >= 1 && (p->status & 0x0080))
				come_to(i);
		}
		if ((p->status & 0x0080) && (int8_t) p->hit_points > 0 && !in_bed && rnd(1000) < 10)
			come_to(i);
		if ((p->status & 0x2000) && rnd(10000) < 5)
			p->status &= (uint16_t) ~0x2000;
		if ((p->status & 0x2000) && rnd(1000) < 5)
			p->hit_points = (uint8_t) ((int8_t) p->hit_points - 1);
		if (p->flags & 1) {
			/* invisibility wearing off (WearOffInvisibility): a ring of it carried (296) lasts,
			 * used up when it does */
			int ring = e_held_find(E_HELD_ON(p->number), 296, -1, -1, -1);
			if (ring >= 0 ? rnd(10000) < 5 : rnd(1000) < 5) {
				if (ring >= 0)
					e_held_remove(ring);
				p->flags &= (uint8_t) ~1;
			}
		}
		if ((p->status & 0x0100) && rnd(1000) < 5)
			kind_uncharm(i);
		if ((p->status & 0x1000) && rnd(1000) < 10)
			p->status &= (uint16_t) ~0x1000;
		if ((p->status & 0x0200) && rnd(1000) < 5)
			p->status &= (uint16_t) ~0x0200;
		if ((p->status & 0x4000) && rnd(1000) < 5)
			p->status &= (uint16_t) ~0x4000;
		if ((int8_t) p->hit_points > 0 && rnd(1000) < 100)
			contact(i);
		if (p->status & 0x0800) {
			/* hungry (the original's): 5-9 now and then saying so, 1-4 more often, 0 hurting
			 * (in a fight, hurting only) */
			int food = E_FOOD(p), fighting_now = doing[i].depth && doing[i].level[0].kind == K_COMBAT;
			if (food == 0 && (int8_t) p->hit_points > 0 && rnd(1000) < 15)
				harm(-1, i, 1);
			if (!fighting_now) {
				if (food >= 5 && food < 10 && rnd(1000) < 4)
					bark(i, 119, 3);
				else if (food >= 1 && food < 5 && rnd(1000) < 8)
					bark(i, 122, 3);
				else if (food == 0 && rnd(1000) < 15)
					bark(i, 125, 3);
			}
		}
	}
}

void kind_avatar_knock_out(int hp)
{
	if (avatar >= 0) {
		npc[avatar].hit_points = (uint8_t) hp;
		knock_out(avatar);
	}
}

int kind_avatar_down(void)
{
	return avatar >= 0 && (npc[avatar].status & 0x0080) && doing[avatar].pose == F_LIE;
}

/* The body it leaves (the original's BodyTable: its type, the body's shape and frame). */
static const uint16_t bodies[120][3] = {
	{ 721, 400, 1 }, { 989, 400, 2 }, { 445, 400, 3 }, { 446, 400, 4 }, { 318, 400, 5 }, { 448, 400, 6 },
	{ 449, 400, 7 }, { 450, 400, 8 }, { 319, 400, 9 }, { 452, 400, 10 }, { 455, 400, 11 }, { 454, 400, 12 },
	{ 451, 400, 13 }, { 456, 400, 14 }, { 457, 400, 15 }, { 458, 400, 16 }, { 459, 400, 17 }, { 460, 400, 18 },
	{ 461, 400, 19 }, { 462, 400, 20 }, { 463, 400, 21 }, { 464, 400, 22 }, { 720, 400, 23 }, { 467, 400, 24 },
	{ 468, 400, 25 }, { 469, 400, 26 }, { 265, 400, 27 }, { 304, 400, 28 }, { 864, 400, 29 }, { 471, 400, 30 },
	{ 472, 400, 31 }, { 473, 414, 1 }, { 274, 414, 2 }, { 475, 414, 3 }, { 299, 414, 4 }, { 317, 414, 5 },
	{ 477, 414, 6 }, { 382, 414, 7 }, { 952, 414, 8 }, { 957, 414, 9 }, { 478, 414, 10 }, { 479, 414, 11 },
	{ 519, 414, 12 }, { 466, 414, 13 }, { 480, 414, 14 }, { 482, 414, 16 }, { 485, 414, 17 }, { 465, 414, 18 },
	{ 487, 414, 19 }, { 488, 414, 20 }, { 489, 414, 21 }, { 490, 414, 22 }, { 617, 414, 23 }, { 229, 414, 27 },
	{ 228, 414, 28 }, { 476, 778, 1 }, { 375, 778, 2 }, { 381, 778, 3 }, { 380, 778, 4 }, { 861, 778, 5 },
	{ 501, 778, 6 }, { 504, 778, 7 }, { 505, 778, 8 }, { 727, 778, 9 }, { 533, 778, 10 }, { 500, 778, 11 },
	{ 502, 778, 12 }, { 882, 892, 1 }, { 881, 892, 2 }, { 227, 892, 3 }, { 805, 892, 4 }, { 884, 892, 5 },
	{ 929, 892, 6 }, { 946, 892, 7 }, { 806, 892, 8 }, { 534, 892, 9 }, { 394, 892, 10 }, { 447, 892, 11 },
	{ 491, 892, 12 }, { 492, 892, 13 }, { 493, 892, 14 }, { 494, 892, 15 }, { 716, 892, 16 }, { 811, 892, 17 },
	{ 495, 892, 18 }, { 506, 892, 19 }, { 498, 892, 20 }, { 499, 892, 21 }, { 496, 892, 24 }, { 784, 892, 25 },
	{ 509, 377, 12 }, { 510, 892, 27 }, { 230, 892, 28 }, { 226, 892, 29 }, { 883, 762, 1 }, { 511, 762, 2 },
	{ 337, 762, 3 }, { 513, 762, 4 }, { 532, 762, 5 }, { 514, 762, 6 }, { 517, 762, 7 }, { 354, 762, 8 },
	{ 661, 762, 9 }, { 521, 762, 10 }, { 523, 762, 11 }, { 524, 762, 12 }, { 525, 762, 13 }, { 970, 762, 14 },
	{ 528, 762, 16 }, { 529, 762, 17 }, { 530, 762, 18 }, { 865, 762, 19 }, { 753, 762, 20 }, { 537, 762, 21 },
	{ 154, 762, 22 }, { 247, 762, 23 }, { 259, 762, 24 }, { 401, 762, 25 }, { 706, 762, 26 }, { 965, 400, 30 },
};

/* The party's dead (the original's DeadPartyMembers): NPC indices. */
#define DEAD_MOST 12
static int16_t dead_party[DEAD_MOST];
static int ndead;
/* The avatar dead: blanks till the original's removal runs its usecode (0x60e, event 4). */
static int16_t avatar_dying = -1;

static void kill_npc(int i)
{
	int type = npc[i].tf & 0x3ff, shape = 400, frame = 0;
	const uint8_t *m = record(monsters_dat, 25, type);
	struct EThing t;

	if (type == 506)            /* Hook's death (the original's KillNpc): the avatar runs 0x1fa,
	                             * Batlin's farewell, and Batlin is gone */
		e_uc_request_function(0x1fa, -356, 2);

	for (int k = 0; k < 120; k++)
		if (bodies[k][0] == type) {
			shape = bodies[k][1];
			frame = bodies[k][2];
		}
	npc[i].status |= 0x8000;
	stop_walk(i);
	if (i == avatar) {
		/* the avatar: its body left (what it carries kept), it gone from the world (held: not
		 * drawn, the pad not taken) and, lying a moment, the original's removal (0x60e) */
		e_thing_add((uint16_t) (shape | frame << 10 | (npc[i].tf & 0x8000)), npc[i].x, npc[i].y, npc[i].z, &t);
		e_uc_set_dont_move(1);
		avatar_dying = 2 * 60;
		return;
	}
	if ((npc[i].status & 0x0800) && ndead < DEAD_MOST)
		dead_party[ndead++] = (int16_t) i;
	if ((m == NULL || !(m[9] & 0x10))
		&& e_thing_add((uint16_t) (shape | frame << 10 | (npc[i].tf & 0x8000)), npc[i].x, npc[i].y, npc[i].z, &t)) {
		/* what it carried, in its body */
		int d = e_container_fill(&t), in = E_HELD_ON(npc[i].number);
		for (int k = e_held_find(in, -1, -1, -1, -1); d >= 0 && k >= 0; k = e_held_find(in, -1, -1, -1, k))
			if (e_held_in(k) == in)
				e_held_force(k, E_HELD_WORLD(d));   /* (all of it, whatever the body's room) */
	}
	world_gone(i);
}

/* NPC i's body (where it died, the shape its type leaves): 1 and it in t. */
static int body_of(int i, struct EThing *t)
{
	int type = npc[i].tf & 0x3ff, shape = 400, frame = 0;
	static struct EThing found[8];

	for (int k = 0; k < 120; k++)
		if (bodies[k][0] == type) {
			shape = bodies[k][1];
			frame = bodies[k][2];
		}
	int n = e_things((uint16_t) shape, (int16_t) (npc[i].x - 1), (int16_t) (npc[i].y - 1), (int16_t) (npc[i].x + 1),
		(int16_t) (npc[i].y + 1), found, 8);
	for (int k = 0; k < n; k++)
		if ((found[k].tf >> 10 & 31) == frame) {
			*t = found[k];
			return 1;
		}
	return 0;
}

int kind_dead_party(struct EThing *out, int most)
{
	int n = 0;

	for (int j = 0; j < ndead && n < most; j++)
		if (body_of(dead_party[j], &out[n]))
			n++;
	return n;
}

int kind_resurrect(const struct EThing *body)
{
	/* whose it is: one dead (not made) of its type where it lies */
	for (int i = 0; i < nnpc; i++) {
		struct EThing t;
		if (!(npc[i].status & 0x8000) || npc[i].number >= SPAWNED || i == avatar || !body_of(i, &t)
			|| t.x != body->x || t.y != body->y || t.z != body->z || t.tf != body->tf)
			continue;
		/* the original's ResurrectBody: what the body holds back on it, its ills gone, its hit
		 * points its strength, up there loitering (lying, kneeling, standing) */
		int d = e_container_fill(&t), in = E_HELD_ON(npc[i].number);
		/* (whatever its weight: it is what it carried. One there is no place for on it, with
		 * more put in the body since than it can hold, is laid where the body lay: the
		 * original loses it, weapons mostly; Exult puts all on it) */
		for (int k = d >= 0 ? e_held_find(E_HELD_WORLD(d), -1, -1, -1, -1) : -1; k >= 0;
			k = e_held_find(E_HELD_WORLD(d), -1, -1, -1, k))
			if (e_held_in(k) == E_HELD_WORLD(d) && e_held_place(k, in, 255) != 0
				&& !(e_held_force(k, E_HELD_LOOSE) && e_inv_lay(k, t.x, t.y, t.z)))
				e_held_remove(k);
		e_thing_remove(&t);
		npc[i].status &= (uint16_t) ~(0x8000 | 0x0080 | 0x0100 | 0x0200 | 0x1000 | 0x2000 | 0x4000);
		npc[i].flags &= (uint8_t) ~1;  /* (visible again: the original's)*/
		npc[i].hit_points = npc[i].strength;
		npc[i].x = t.x;
		npc[i].y = t.y;
		npc[i].z = t.z;
		set_kind(i, K_LOITER);
		cur(&doing[i])->state = 0;  /* (the script posted moves it on: 1, as the original's) */
		doing[i].pose = F_LIE;
		show(i);
		POST(i, P(F_KNEEL), P(F_STAND));
		for (int j = 0; j < ndead; j++)
			if (dead_party[j] == i) {
				memmove(&dead_party[j], &dead_party[j + 1], (size_t) (ndead - j - 1) * sizeof dead_party[0]);
				ndead--;
				return i | 0x1000;      /* (back into the party) */
			}
		return i;
	}
	return -1;
}

int kind_avatar_dying(int blanks)
{
	if (avatar_dying < 0)
		return 0;
	avatar_dying = (int16_t) (avatar_dying - blanks);
	if (avatar_dying > 0)
		return 0;
	avatar_dying = -1;
	return 1;
}

void kind_dead_clear(void)
{
	ndead = 0;
	avatar_dying = -1;
}

int e_dead_section(int k, struct ESection *s)
{
	if (k != 0)
		return 0;
	memcpy(s->tag, "DEAD", 4);  /* (the party's dead: their NPC indices) */
	s->size = sizeof dead_party[0];
	s->count = (uint32_t) ndead;
	s->most = DEAD_MOST;
	s->data = dead_party;
	return 1;
}

void kind_dead_loaded(void)
{
	ndead = (int) e_save_count("DEAD");     /* (a save from before: none) */
	avatar_dying = -1;
}

void kind_avatar_die(void)
{
	if (avatar >= 0 && !(npc[avatar].status & 0x8000))
		kill_npc(avatar);
}

void kind_kill(int i)
{
	if (i >= 0 && i != avatar && !(npc[i].status & 0x8000))
		kill_npc(i);
}

/* RemoveNpc (the original's SendNPCToLunch): told to wait, and out of the world, to a place
 * no one sees (1440-1455, 1280-1295); one made (a monster, temporary) gone. */
void kind_lunch(int i)
{
	if (i < 0 || i == avatar)
		return;
	stop_walk(i);
	set_kind(i, K_WAIT);
	if (npc[i].number >= SPAWNED) {
		npc[i].status |= 0x8000;
		world_gone(i);
		return;
	}
	kind_put(i, 1440 + rnd(16), 1280 + rnd(16), 0);
}

/* i at k, far cells off: a shot (a thrown or shooting weapon, k in its range and sight, the
 * original's "ranged": a missile weapon always, a thrown one past its reach): 1 when it fires,
 * 2 when its last is still flying (it waits), 0 when it does not shoot. */
/* How i would strike k: 2 waiting (its last missile still flying, or coming back), 1 a shot
 * (something to shoot or throw), 0 a shot with nothing to shoot, -1 a blow. */
static int strike_kind(int i, int k)
{
	const uint8_t *w = weapon_of(i), *a;
	int item;

	if (w == NULL || !ranged_at(i, k))
		return -1;
	for (int j = 0; j < MISSILES; j++)
		if (missiles[j].on && missiles[j].from == i)
			return 2;
	return missile_of(i, w, &item, &a) != 0;
}

/* ---- protecting and flanking (the original's combat groups: a leader for each side, those
 * protecting guarding it; flankers round the foe's side) ---- */

static int16_t leaders[4] = { -1, -1, -1, -1 };     /* each side's leader (an NPC index), or -1 */
static const uint8_t protect_chance[4] = { 100, 75, 50, 25 };
static const uint8_t help_chance[4] = { 100, 85, 70, 55 };

int kind_leader(int side, int number)
{
	if (number >= -1 && side >= 0 && side < 4) {
		int k = -1;
		for (int j = 0; number >= 0 && j < nnpc && k < 0; j++)
			if (npc[j].number == number)
				k = j;
		leaders[side] = (int16_t) k;
	}
	return side >= 0 && side < 4 && leaders[side] >= 0 ? npc[leaders[side]].number : -1;
}

/* Those of k's side about rallied round it, down (the original's RallyProtectors): with no leader
 * yet, by its side's chance; each thinking one there not fleeing nor berserk, not the avatar (the
 * party only in combat), in sight or within 25, by the chance again, protecting it; one or more,
 * it their leader, a cry. */
static void rally(int k)
{
	int side = alignment(k), count = 0;

	if (side > 3 || leaders[side] >= 0 || !sentient(k))
		return;
	for (int s = 1; s < E_MOVERS; s++) {
		int j = slot_npc[s];
		if (j < 0 || j == k || !fighting(j) || alignment(j) != side || !sentient(j)
			|| doing[j].attack_mode == ATTACK_FLEE || doing[j].attack_mode == ATTACK_BERSERK
			|| ((npc[j].status & 0x0800) && !combat_mode) || rnd(100) >= protect_chance[side])
			continue;
		if (far_of(npc[j].x, npc[j].y, npc[k].x, npc[k].y) > 25
			&& !e_clear_line(npc[j].x, npc[j].y, (uint8_t) (npc[j].z + 2), npc[k].x, npc[k].y, (uint8_t) (npc[k].z + 2)))
			continue;
		kind_attack_mode(j, ATTACK_PROTECT);
		count++;
	}
	if (count) {
		leaders[side] = (int16_t) k;
		bark(k, 48, 4);
	}
}

/* Help called for by k, struck by foe_of (the original's CallForHelp): up to two of its side about,
 * thinking, not down, not fleeing nor protecting nor on their way to a flanking spot, not already
 * after it (the party only in combat), in its line or within 25, after foe_of: into the fight if
 * not in it, else if they are after none. */
static int flank_of(int i);

static void call_for_help(int k, int foe_of)
{
	int count = 0;

	for (int s = 0; s < E_MOVERS && count < 2; s++) {
		int j = s == 0 ? avatar : slot_npc[s];
		struct Doing *d;
		if (j < 0 || j == k || j == avatar || !fighting(j) || (int8_t) npc[j].hit_points <= 0
			|| alignment(j) != alignment(k) || !sentient(j))
			continue;
		d = &doing[j];
		if (d->attack_mode == ATTACK_FLEE || d->attack_mode == ATTACK_PROTECT
			|| (d->attack_mode == ATTACK_FLANK && flank_of(j) >= 0) || ((npc[j].status & 0x0800) && !combat_mode))
			continue;
		int in_fight = d->depth && cur(d)->kind == K_COMBAT;
		if (in_fight && cur(d)->x == foe_of)
			continue;
		if (far_of(npc[j].x, npc[j].y, npc[k].x, npc[k].y) > 25 && !line_of_fire(k, j))
			continue;
		if (!in_fight) {
			stop_walk(j);
			set_kind(j, K_COMBAT);
			cur(d)->state = 1;
			cur(d)->x = (int16_t) foe_of;
		} else if (cur(d)->x < 0 || cur(d)->state == 0)
			cur(d)->x = (int16_t) foe_of, cur(d)->state = 1;
		count++;
	}
}

/* A foe fighting i's leader that none other protecting it is after (FindLeaderAttacker), or -1. */
static int leader_attacker(int i, int ld)
{
	for (int s = 0; s < E_MOVERS; s++) {
		int e = s == 0 ? avatar : slot_npc[s], taken = 0;
		if (e < 0 || !foe(i, e) || !doing[e].depth || cur(&doing[e])->kind != K_COMBAT || cur(&doing[e])->x != ld)
			continue;
		for (int t = 1; t < E_MOVERS && !taken; t++) {
			int a = slot_npc[t];
			taken = a >= 0 && a != i && doing[a].attack_mode == ATTACK_PROTECT && doing[a].depth
				&& cur(&doing[a])->kind == K_COMBAT && cur(&doing[a])->x == e;
		}
		if (!taken)
			return e;
	}
	return -1;
}

/* Flankers' spots (the original's iVr, then sVr): a few at a time, those fighting near. */
#define FLANKERS 8
static struct {
	int16_t i, x, y, x2, y2;    /* (i -1: free; x2 -1: no second) */
} flank[FLANKERS] = { { -1, 0, 0, 0, 0 }, { -1, 0, 0, 0, 0 }, { -1, 0, 0, 0, 0 }, { -1, 0, 0, 0, 0 },
	{ -1, 0, 0, 0, 0 }, { -1, 0, 0, 0, 0 }, { -1, 0, 0, 0, 0 }, { -1, 0, 0, 0, 0 } };

static int flank_of(int i)
{
	for (int f = 0; f < FLANKERS; f++)
		if (flank[f].i == i)
			return f;
	return -1;
}

/* The middle of i's side (hostile: of its foes) about the view (FindGroupCentre): 1, or 0 none. */
static int group_centre(int i, int foes, int *x, int *y)
{
	long sx = 0, sy = 0;
	int n = 0;

	for (int s = 0; s < E_MOVERS; s++) {
		int k = s == 0 ? avatar : slot_npc[s];
		if (k < 0 || (npc[k].status & 0x8000) || (foes ? !hostile(i, k) : alignment(k) != alignment(i)))
			continue;
		sx += npc[k].x;
		sy += npc[k].y;
		n++;
	}
	if (n == 0)
		return 0;
	*x = (int) (sx / n);
	*y = (int) (sy / n);
	return 1;
}

/* Those of i's side flanking without a spot defending instead (StopFlanking). */
static void stop_flanking(int i)
{
	for (int s = 1; s < E_MOVERS; s++) {
		int k = slot_npc[s];
		if (k >= 0 && alignment(k) == alignment(i) && doing[k].attack_mode == ATTACK_FLANK && flank_of(k) < 0)
			doing[k].attack_mode = ATTACK_DEFEND;
	}
}

/* The farthest cell it could stand on, up to reach along the line through lx, ly of slope dx/dy
 * (steep: stepped by y), one way (way 1) or the other: the original's search across the gap. */
static void flank_point(uint16_t tf, int lx, int ly, int dx, int dy, int steep, int reach, int way, uint8_t z,
	int *ox, int *oy)
{
	int intercept = ly - dx * lx / dy, x = lx, y = ly;

	for (int k = reach; k >= 1; k--) {
		if (steep) {
			y = ly + way * k;
			x = (y * dy - intercept * dy) / dx;
		} else {
			x = lx + way * k;
			y = dx * x / dy + intercept;
		}
		if (e_can_stand(tf, (int16_t) x, (int16_t) y, z))
			break;
	}
	*ox = x;
	*oy = y;
}

/* Spots for i's side's flankers without them (the original's): a line across the gap between the
 * two sides' middles, a fifth of the way from the foe's, and one through its own; each flanker
 * by turns to one side or the other, first beside its own side (seven tenths of the gap out),
 * then beside the foe's (the gap out). 0 when there is no foe (or no line). */
static int flank_spots(int i)
{
	int fx, fy, ox, oy;
	uint16_t tf = e_walk_frame(npc[i].tf & 0x3ff, 2, 0);
	uint8_t z = npc[i].z;

	for (int f = 0; f < FLANKERS; f++) {
		int k = flank[f].i;
		if (k >= 0 && (!fighting(k) || doing[k].attack_mode != ATTACK_FLANK || !in_slot(k)))
			flank[f].i = -1;    /* (out of it) */
	}
	if (!group_centre(i, 1, &fx, &fy))
		return 0;
	group_centre(i, 0, &ox, &oy);
	int reach = far_of(ox, oy, fx, fy), lx = (fx * 4 + ox) / 5, ly = (fy * 4 + oy) / 5;
	int dx = -(fx - ox), dy = fy - oy;
	if (dy == 0 || ((dx / dy > 1 || dx / dy < -1) && dx == 0)) {
		stop_flanking(i);
		return 0;
	}
	int steep = dx / dy > 1 || dx / dy < -1;
	int fax, fay, fbx, fby, nax, nay, nbx, nby;
	flank_point(tf, lx, ly, dx, dy, steep, reach, 1, z, &fax, &fay);
	flank_point(tf, lx, ly, dx, dy, steep, reach, -1, z, &fbx, &fby);
	flank_point(tf, ox, oy, dx, dy, steep, reach * 7 / 10, 1, z, &nax, &nay);
	flank_point(tf, ox, oy, dx, dy, steep, reach * 7 / 10, -1, z, &nbx, &nby);
	int other = 0;
	for (int s = 1; s < E_MOVERS; s++) {
		int k = slot_npc[s], f;
		if (k < 0 || alignment(k) != alignment(i) || doing[k].attack_mode != ATTACK_FLANK || flank_of(k) >= 0)
			continue;
		int a = other, nx = a ? nax : nbx, ny = a ? nay : nby;
		other = !other;
		if (npc[k].x == nx && npc[k].y == ny)
			continue;
		for (f = 0; f < FLANKERS && flank[f].i >= 0; f++)
			;
		if (f == FLANKERS)
			break;
		flank[f].i = (int16_t) k;
		flank[f].x = (int16_t) nx;
		flank[f].y = (int16_t) ny;
		flank[f].x2 = (int16_t) (a ? fax : fbx);
		flank[f].y2 = (int16_t) (a ? fay : fby);
	}
	return 1;
}

/* A flanker's step to its spot (ApproachTarget's: by a route if it thinks, intelligence 15 or
 * more, else straight at it): there (or stuck), on to its second, else defending. 1 when it stepped. */
static int flank_step(int i, int f, struct Level *l)
{
	int x = npc[i].x, y = npc[i].y;
	int w = e_way_of(flank[f].x - x, flank[f].y - y), moved = 0;
	if (npc[i].intelligence >= 15 && w >= 0) {
		/* (a thinking one by a route there, the original's PathToSpot: 60 steps searched) */
		int r = world_route_way(i, flank[f].x, flank[f].y, npc[i].z, 60);
		if (r >= 0)
			w = r;
	}

	if (l->counter < 16)
		return 0;
	if (w >= 0)
		for (int t = 0; t < 3 && !moved; t++)
			moved = step(i, (w + (t == 1 ? 1 : t == 2 ? 7 : 0)) & 7);
	if (moved)
		l->counter -= 16;
	if (!moved || far_of(npc[i].x, npc[i].y, flank[f].x, flank[f].y) <= 1) {
		if (flank[f].x2 >= 0) {
			flank[f].x = flank[f].x2;
			flank[f].y = flank[f].y2;
			flank[f].x2 = -1;
		} else {
			flank[f].i = -1;
			doing[i].attack_mode = ATTACK_DEFEND;
		}
	}
	return moved;
}

/* Where one arrives by magic (the original's makeArrivalEffect): a fire field (895, gone in low
 * to high ticks; low < 0: left), and on the ground not water, dust (224) about it; temporary. */
static void arrival_effect(int x, int y, int z, int low, int high)
{
	static const uint8_t dust[4] = { 2, 4, 1, 3 };
	struct EThing t;

	x &= ~1;
	y &= ~1;
	if (e_thing_add_temporary(895, (int16_t) x, (int16_t) y, (uint8_t) z, &t) && low >= 0) {
		fade(&t, range(low, high));
	}
	if (z || e_is_water(x, y))
		return;
	for (int j = 0; j < 8; j += 2)
		e_thing_add_temporary((uint16_t) (224 | dust[j >> 1] << 10), (int16_t) (x + way_x[j]), (int16_t) (y + way_y[j]),
			0, NULL);
	e_thing_add_temporary(224 | 5 << 10, (int16_t) x, (int16_t) y, 0, NULL);
}

static int one_of(int type, const uint16_t *types, int n)
{
	while (n-- > 0)
		if (types[n] == type)
			return 1;
	return 0;
}

static const uint16_t teleports[9] = { 445, 446, 154, 317, 299, 382, 519, 534, 354 };     /* (CanTeleport's) */

/* A teleport in a fight (TeleportInCombat): to a spot about the avatar (fleeing: about itself,
 * further from the one it fights) that it could walk to in 60 steps (and, not fleeing, in that
 * one's line); four tries. Its arrival effect left behind, sprite 7, sound 43: 1 when it went. */
static int combat_teleport(int i, int k, int fleeing)
{
	struct ENpc *p = &npc[i];
	int ox = fleeing ? p->x : me_x, oy = fleeing ? p->y : me_y, z = fleeing ? p->z : npc[avatar].z;
	uint16_t tf = e_walk_frame(p->tf & 0x3ff, 2, 0);

	for (int t = 0; t < 4 && !planned; t++) {
		int x = fleeing ? rnd(17) + ox - 8 : rnd(35) + ox - 17, y = fleeing ? rnd(9) + oy - 4 : rnd(17) + oy - 8;
		if (fleeing && far_of(p->x, p->y, npc[k].x, npc[k].y) >= far_of(npc[k].x, npc[k].y, x, y))
			continue;
		if (!in_near_window(x, y) || !e_can_stand(tf, (int16_t) x, (int16_t) y, (uint8_t) z))
			continue;
		if (!fleeing && !e_clear_line(npc[k].x, npc[k].y, (uint8_t) (npc[k].z + 2), (int16_t) x, (int16_t) y,
			(uint8_t) (z + 2)))
			continue;
		int r = start_path(i, x, y, z, 60) == 0 && doing[i].walking != W_NONE;
		stop_walk(i);
		if (!r)
			continue;
		const uint8_t *m = record(monsters_dat, 25, p->tf & 0x3ff);
		int skill = p->intelligence;
		if (m != NULL && (m[11] >> 1 & 1))
			arrival_effect(p->x, p->y, p->z, -1, -1);
		else
			arrival_effect(p->x, p->y, p->z, skill + 10, skill * 2 + 10);
		p->x = (int16_t) x;
		p->y = (int16_t) y;
		p->z = (uint8_t) z;
		e_sprite_play_on(7, p->x, p->y, p->z, 0, 0, 0, 0, 0, -1);
		e_sound(43, me_x, me_y);
		return 1;
	}
	return 0;
}

/* Monsters summoned in a fight (SummonMonsters): a kind by the odds, so many (half again or
 * half less), on its side; skeletons rise from the ground about the avatar in sight of the one
 * it fights (their arrival effect, kneeling, lying, rising), others come from off the screen.
 * Sprite 13, and sound 60 (skeletons) or 67. */
static void combat_summon(int i, int k)
{
	static const uint16_t types[10] = { 528, 514, 532, 337, 501, 505, 504, 530, 517, 661 };
	static const uint8_t counts[10] = { 4, 4, 2, 1, 1, 1, 1, 4, 8, 3 };
	static const uint8_t odds[10] = { 50, 65, 69, 73, 77, 81, 85, 89, 95, 100 };
	int roll = rnd(100), n = 0, side = alignment(i), made = 0;

	while (n < 9 && odds[n] <= roll)
		n++;
	int type = types[n], count = counts[n];
	if (count != 1)
		count = chance(2) ? count + count / 2 : count - count / 2;
	for (int j = 0; j < count; j++) {
		int o = spawn(type, me_x, me_y, 0, side == 0 ? 3 : side, K_COMBAT);
		if (o < 0)
			break;
		if (type == 528) {
			int t;
			uint16_t tf = e_walk_frame(528, 2, 0);
			for (t = 0; t < 8; t++) {
				int x = (rnd(35) + me_x - 17) & ~1, y = (rnd(17) + me_y - 8) & ~1, z = npc[avatar].z;
				if (in_near_window(x, y) && e_can_stand(tf, (int16_t) x, (int16_t) y, (uint8_t) z)
					&& e_clear_line(npc[k].x, npc[k].y, (uint8_t) (npc[k].z + 2), (int16_t) x, (int16_t) y, (uint8_t) (z + 2))) {
					arrival_effect(x, y, z, 50, 70);
					npc[o].x = (int16_t) x;
					npc[o].y = (int16_t) y;
					npc[o].z = (uint8_t) z;
					doing[o].place_x = doing[o].goal_x = (int16_t) x;
					doing[o].place_y = doing[o].goal_y = (int16_t) y;
					break;
				}
			}
			if (t == 8) {
				npc[o].status |= 0x8000;
				break;
			}
			uint8_t s[] = { S_POSE, F_KNEEL, S_WAIT, (uint8_t) (rnd(16) + 15), S_POSE, F_LIE, S_WAIT, 3,
				S_POSE, F_BEND, S_WAIT, 3, S_POSE, F_STAND, S_WAIT, 3 };
			doing[o].pose = F_KNEEL;
			post(o, s, sizeof s);
		} else if (!place_guard(o)) {
			npc[o].status |= 0x8000;
			break;
		}
		cur(&doing[o])->state = 1;
		made = 1;
	}
	if (made)
		world_repick();
	e_sprite_play_on(13, npc[i].x, npc[i].y, npc[i].z, 0, 0, 0, 0, 0, -1);
	e_sound(type == 528 ? 60 : 67, me_x, me_y);
}

/* A combatant's turn (the K_COMBAT kind): 1 when its look or place changed. */
static int combat_kind(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	int x, y, kx, ky;

	if (!fighting(i) || (npc[i].status & 0x1000))
		return 0;               /* (out, or paralysed) */
	l->counter = (uint8_t) (l->counter + npc[i].dexterity > 56 ? 56 : l->counter + npc[i].dexterity);
	if (d->attack_mode == ATTACK_FLEE) {
		/* fleeing (the original's): a step away from the one it flees (else the nearest foe),
		 * straight away, else either side; cornered, it swings back; 20 cells off, it is safe */
		int p = d->oppressor;
		if (p < 0 || p >= nnpc || (npc[p].status & 0x8000))
			p = nearest_foe(i, 12);
		d->oppressor = (int16_t) p;
		if (p < 0)
			return 0;
		npc_place(i, &x, &y);
		npc_place(p, &kx, &ky);
		int far = far_of(x, y, kx, ky);
		if (far > 20 || l->counter < 16)
			return 0;
		l->counter -= 16;
		int away = e_way_of(x - kx, y - ky);
		if (away < 0)
			away = rnd(8);
		static const uint8_t turn[5] = { 0, 1, 7, 2, 6 };
		for (int t = 0; t < 5; t++)
			if (step(i, (away + turn[t]) & 7))
				return 1;
		/* cornered: a teleporter's turn first (TakeCombatTurn's, fleeing: away about itself) */
		if (l->counter >= 24 && one_of(npc[i].tf & 0x3ff, teleports, 9) && rnd(45) < npc[i].intelligence
			&& ((far <= range_of(p) && (range_of(i) > range_of(p) || chance(2))) || (chance(3) && rnd(60) < npc[i].intelligence))
			&& combat_teleport(i, p, 1)) {
			l->counter -= 24;
			return 1;
		}
		if (in_reach(i, p) && !ranged_at(i, p)) {
			face(i, e_way_of(kx - x, ky - y));
			POST(i, P(F_READY), WAIT(1), P(F_RAISE1), WAIT(1), P(F_THRUST1), WAIT(1), P(F_STAND));
			swing(i, p);
			return show(i);
		}
		return 0;
	}
	if (d->attack_mode == ATTACK_FLANK) {
		/* flanking: to its spots (given them, those of its side without, as the original's) */
		int f = flank_of(i);
		if (f < 0 && flank_spots(i))
			f = flank_of(i);
		if (f >= 0)
			return flank_step(i, f, l);
		if (d->attack_mode == ATTACK_FLANK)
			d->attack_mode = ATTACK_DEFEND;   /* (no foe, or no room: as one that stopped) */
	}
	int ld = d->attack_mode == ATTACK_PROTECT ? leaders[alignment(i) & 3] : -1;
	if (d->attack_mode == ATTACK_PROTECT && (ld < 0 || !fighting(ld))) {
		if (ld >= 0)
			leaders[alignment(i) & 3] = -1;     /* (its leader gone: all released, as nearest) */
		d->attack_mode = ATTACK_NEAREST;
		ld = -1;
	}
	int k = l->x;
	if (l->state == 0 || k < 0 || k >= nnpc || (!foe(i, k) && !(k == d->oppressor && fighting(k)))
		|| (k != avatar && !in_slot(k))) {
		/* protecting: one after its leader (none: back beside it, 6 cells or nearer) */
		k = ld >= 0 ? leader_attacker(i, ld) : choose_foe(i, 12, d->attack_mode);
		l->x = (int16_t) k;
		l->state = 1;
		if (k < 0 && ld >= 0) {
			int lx, ly;
			npc_place(i, &x, &y);
			npc_place(ld, &lx, &ly);
			if (far_of(x, y, lx, ly) <= 6 || l->counter < 16)
				return 0;
			l->counter -= 16;
			int w = e_way_of(lx - x, ly - y);
			for (int t = 0; t < 3; t++)
				if (step(i, (w + (t == 1 ? 1 : t == 2 ? 7 : 0)) & 7))
					return 1;
			return 0;
		}
	}
	npc_place(i, &x, &y);
	if ((npc[i].status & 0x0800) && (far_of(x, y, me_x, me_y) > 8 || d->walking != W_NONE)) {
		/* a party member far off: back as when following (walked, or put past the screen) */
		d->lost = 1;
		return follow(i);
	}
	if (k < 0) {
		/* none: a party member keeps near the avatar */
		if ((npc[i].status & 0x0800) && far_of(x, y, me_x, me_y) > 3 && l->counter >= 16) {
			l->counter -= 16;
			return step(i, e_way_of(me_x - x, me_y - y));
		}
		return 0;
	}
	/* the kinds that can, now and then (by their intelligence) teleporting, turning invisible,
	 * or summoning others, with the points for a blow (the original's CanTeleport,
	 * CanTurnInvisible, CanSummon: their effects and sounds) */
	static const uint16_t vanishes[9] = { 445, 446, 154, 317, 299, 519, 504, 511, 354 };
	static const uint16_t summons[5] = { 445, 446, 154, 519, 354 };
	int type = npc[i].tf & 0x3ff, skill = npc[i].intelligence;
	if (l->counter >= 24 && !(npc[k].status & 0x0080) && one_of(type, teleports, 9) && rnd(45) < skill) {
		int far = far_of(npc[i].x, npc[i].y, npc[k].x, npc[k].y), reach = range_of(k);
		if (((far <= reach && (range_of(i) > reach || chance(2))) || (chance(3) && rnd(60) < skill))
			&& combat_teleport(i, k, 0)) {
			l->counter -= 24;
			return 1;
		}
	}
	/* outreaching it, a clever one keeps its distance (the original's FleeStep, not in a panic): a
	 * step away (three ways tried) to where it can still shoot at it */
	if (!(npc[k].status & 0x0080)) {
		int far = far_of(npc[i].x, npc[i].y, npc[k].x, npc[k].y), reach = range_of(k), range = range_of(i);
		int theirs = k == avatar ? doing[k].level[0].counter : doing[k].depth ? cur(&doing[k])->counter : 0;
		if (range > reach && (far <= reach || (far + 1 <= range && chance(2)))
			&& (l->counter >= theirs + 16 || chance(2)) && skill >= 18) {
			static const uint8_t away[8][5] = { { 3, 4, 5, 3, 4 }, { 4, 5, 6, 4, 5 }, { 5, 6, 7, 5, 6 },
				{ 6, 7, 0, 6, 7 }, { 7, 0, 1, 7, 0 }, { 0, 1, 2, 0, 1 }, { 1, 2, 3, 1, 2 }, { 2, 3, 4, 2, 3 } };
			if (l->counter < 16)
				return 0;       /* (its turn spent waiting) */
			int w = e_way_of(npc[k].x - npc[i].x, npc[k].y - npc[i].y), first = rnd(3);
			for (int t = 0; t < 3 && w >= 0; t++) {
				int st = away[w][first + t];
				int16_t ox = npc[i].x, oy = npc[i].y;
				npc[i].x = (int16_t) (ox + way_x[st]);
				npc[i].y = (int16_t) (oy + way_y[st]);
				int still = line_of_fire(i, k);
				npc[i].x = ox;
				npc[i].y = oy;
				if (still && step(i, st)) {
					l->counter -= 16;
					return 1;
				}
			}
		}
	}
	if (l->counter >= 24 && !(npc[i].flags & 1) && one_of(type, vanishes, 9) && rnd(375) < skill) {
		struct ENpc *p = &npc[i];
		e_sprite_play_on(12, p->x, p->y, p->z, 0, 0, 0, 0, 0, -1);
		e_sound(44, p->x, p->y);
		l->counter -= 24;
		p->flags |= 1;
		return 1;
	}
	if (l->counter >= 24 && one_of(type, summons, 5) && rnd(600) < skill) {
		combat_summon(i, k);
		l->counter -= 24;
		return 0;
	}
	npc_place(k, &kx, &ky);
	int w = e_way_of(kx - x, ky - y);
	int how = in_reach(i, k) ? strike_kind(i, k) : 0;
	if (how == 2)
		return 0;
	if (how != 0 || (in_reach(i, k) && gap_between(i, k) <= 1)) {
		/* (a shooting or thrown weapon with nothing to shoot: a blow, only from beside) */
		if (l->counter < 24)
			return 0;
		if (how == 1 && fire(i, k)) {
			l->counter -= 24;
			face(i, w);
			POST(i, P(F_READY), WAIT(1), P(F_RAISE1), WAIT(1), P(F_EXTEND1), WAIT(1), P(F_STAND));
			return show(i);
		}
		l->counter -= 24;
		face(i, w);
		POST(i, P(F_READY), WAIT(1), P(F_RAISE1), WAIT(1), P(F_THRUST1), WAIT(1), P(F_STAND));
		swing(i, k);
		return show(i);
	}
	if (l->counter < 16)
		return 0;
	/* far off (15 or more), a teleporter now and then (ApproachTarget's: 1 in 5, with the points
	 * for a blow, as fleeing: about itself) */
	if (l->counter >= 24 && far_of(x, y, kx, ky) >= 15 && one_of(npc[i].tf & 0x3ff, teleports, 9) && chance(5)
		&& combat_teleport(i, k, 1)) {
		l->counter -= 24;
		return 1;
	}
	l->counter -= 16;
	for (int t = 0; t < 3; t++)
		if (step(i, (w + (t == 1 ? 1 : t == 2 ? 7 : 0)) & 7))
			return 1;
	return 0;
}

void kind_attack_mode(int i, int mode)
{
	if (i < 0 || i == avatar)
		return;
	if (!doing[i].depth || cur(&doing[i])->kind != K_COMBAT) {
		stop_walk(i);
		set_kind(i, K_COMBAT);
		cur(&doing[i])->state = 1;
	}
	doing[i].attack_mode = (uint8_t) mode;
	if (mode == ATTACK_FLEE)
		bark(i, 55, 1);         /* (the original's: its flight cried) */
}

void kind_oppressor(int i, int k)
{
	if (i >= 0 && k != i)
		doing[i].oppressor = (int16_t) k;
}

int kind_in_combat(void)
{
	for (int s = 1; s < E_MOVERS; s++) {
		int i = slot_npc[s];
		if (i >= 0 && fighting(i) && doing[i].depth && cur(&doing[i])->kind == K_COMBAT
			&& (doing[i].attack_mode == ATTACK_FLEE ? doing[i].oppressor >= 0 : nearest_foe(i, 12) >= 0))
			return 1;
	}
	return 0;
}

void kind_fight(int i, int on)
{
	stop_walk(i);
	set_kind(i, on ? K_COMBAT : K_FOLLOW);
	doing[i].value = 0;
	doing[i].lost = !on;
}

int e_combat_mode(int on)
{
	if (on >= 0) {
		combat_mode = (uint8_t) on;
		for (int j = 1; uc_party(j) >= 0; j++)
			if (fighting(uc_party(j)))
				kind_fight(uc_party(j), on);
		if (avatar >= 0)
			doing[avatar].level[0].counter = 0;
		avatar_weapon = avatar_armour = -1;    /* (worked out again: what it holds may change) */
	}
	return combat_mode;
}

int e_world_avatar_fight(int *dx, int *dy, uint16_t *tf)
{
	int i = avatar;

	if (i < 0 || !combat_mode)
		return 0;
	struct Doing *d = &doing[i];
	uint8_t *points = &d->level[0].counter;
	*points = (uint8_t) (*points + npc[i].dexterity > 56 ? 56 : *points + npc[i].dexterity);
	/* (its mode its default, as the original's on its schedule: manual, none of its own) */
	int mode = E_ATTACK_MODE(e_npc_more[i]);
	int k = mode == ATTACK_MANUAL ? -1 : choose_foe(i, 10, mode);
	if (k < 0)
		return 0;
	int kx, ky;
	npc_place(k, &kx, &ky);
	int w = e_way_of(kx - me_x, ky - me_y);
	face(i, w);
	int how = in_reach(i, k) ? strike_kind(i, k) : 0;
	if (how == 2)
		return 0;
	if (how != 0 || (in_reach(i, k) && gap_between(i, k) <= 1)) {
		if (*points < 24)
			return 0;
		if (how == 1 && fire(i, k)) {
			*points -= 24;
			*tf = e_pose_frame(npc[i].tf & 0x3ff, d->dir, F_EXTEND1);
			return 2;
		}
		*points -= 24;
		swing(i, k);
		*tf = e_pose_frame(npc[i].tf & 0x3ff, d->dir, F_THRUST1);
		return 2;
	}
	if (*points < 16)
		return 0;
	*points -= 16;
	*dx = way_x[w];
	*dy = way_y[w];
	return 1;
}

/* How good held item h is as i's weapon (the original's RateWeapon; h < 0: its kind's own): -1
 * when it cannot be used (no ammunition, no charges, nothing to throw). */
static int rate_weapon(int i, int h)
{
	int n = npc[i].number, type = h >= 0 ? e_held_tf(h) & 0x3ff : npc[i].tf & 0x3ff, count = 0;
	const uint8_t *w = record(weapons_dat, 21, type);

	if (w == NULL || type == 702 || type == 704)
		return h >= 0 ? -1 : 0;      /* (cannon, powder keg: not taken up) */
	int score = (int8_t) w[6], family = (int16_t) (w[2] | w[3] << 8);
	if (w[7] & 2)
		score = 29000;
	else if ((w[13] | w[14] << 8) == 0x689)
		score = 30000;
	else
		score += (w[11] & 1) * 20 + (w[11] >> 1 & 1) * 15 + (w[11] >> 4 & 1) * 20 + (w[11] >> 7 & 1)
			+ (w[11] >> 2 & 1) + (w[11] >> 3 & 1) * 10 + (w[8] >> 3);
	if ((w[9] & 1) || family == -1)
		return score;
	if (family == -2)
		count = h >= 0 ? e_held_byte(h) : 1;
	else if (family == -3) {
		if (!(w[8] >> 1 & 3))
			return score;
		count = e_held_count(E_HELD_ON(n), type, -1, -1);
	} else {
		for (int k = e_held_find(E_HELD_ON(n), -1, -1, -1, -1); k >= 0; k = e_held_find(E_HELD_ON(n), -1, -1, -1, k)) {
			int t = e_held_tf(k) & 0x3ff;
			const uint8_t *a = record(ammo_dat, 13, t);
			if (t == family || (a != NULL && (int16_t) (a[2] | a[3] << 8) == family))
				count += e_held_quantity(k);
		}
	}
	return count < 1 ? -1 : score;
}

/* i's best weapon put in its hand, and the best ammunition for it in its quiver (the original's
 * SelectWeapon, for those not of the party). */
static void select_weapon(int i)
{
	int n = npc[i].number, in = E_HELD_ON(n), cur = e_held_in_slot(n, 1);
	int best = -1, best_score, r;

	if (cur >= 0)
		e_held_ready(cur, n, E_SLOT_NONE);
	best_score = rate_weapon(i, -1);
	for (int k = e_held_find(in, -1, -1, -1, -1); k >= 0; k = e_held_find(in, -1, -1, -1, k))
		if ((r = rate_weapon(i, k)) > best_score || (r == best_score && r >= 0 && best < 0)) {
			best_score = r;
			best = k;
		}
	weapon_changed(i);
	if (best < 0)
		return;
	if (e_held_slot(best) != E_SLOT_NONE)
		e_held_ready(best, n, E_SLOT_NONE);
	if (e_ready_slot(e_held_tf(best) & 0x3ff) == E_SLOT_BOTH_HANDS && (cur = e_held_in_slot(n, 2)) >= 0)
		e_held_ready(cur, n, E_SLOT_NONE);
	e_held_ready(best, n, 1);
	const uint8_t *w = record(weapons_dat, 21, e_held_tf(best) & 0x3ff);
	int family = w != NULL ? (int16_t) (w[2] | w[3] << 8) : -1, q = e_held_in_slot(n, 8), pick = -1, pick_score = -1;
	if (family < 0)
		return;
	const uint8_t *a = q >= 0 ? record(ammo_dat, 13, e_held_tf(q) & 0x3ff) : NULL;
	if (q >= 0 && ((e_held_tf(q) & 0x3ff) == family || (a != NULL && (int16_t) (a[2] | a[3] << 8) == family)))
		return;
	for (int k = e_held_find(in, -1, -1, -1, -1); k >= 0; k = e_held_find(in, -1, -1, -1, k)) {
		int t = e_held_tf(k) & 0x3ff;
		a = record(ammo_dat, 13, t);
		if (t == family)
			r = 0;
		else if (a == NULL || (int16_t) (a[2] | a[3] << 8) != family)
			r = -1;
		else {
			r = (int8_t) a[6] + (a[7] & 1) + ((a[9] >> 4) != 0) + (a[10] & 0x93 ? 6 : 0) + (a[10] & 0x6c ? 1 : 0);
			if (a[7] & 2)
				r *= 2;
			if (a[7] & 8)
				r *= 2;
			if (e_held_quantity(k) < 5)
				r /= 2;
		}
		if (r > pick_score) {
			pick_score = r;
			pick = k;
		}
	}
	if (pick >= 0) {
		if (q >= 0)
			e_held_ready(q, n, E_SLOT_NONE);
		e_held_ready(pick, n, 8);
	}
}

/* What a monster made carries (the original's EquipCreature: its kind's list in EQUIP.DAT, each
 * by its chance; a weapon with ammunition some of it, a wand its charges, food its meat), worn where it goes,
 * its best weapon readied; the rest in a chest, a backpack or a bag (unless its kind has none). */
/* Its meat (food, 377: the original's GetMeatFrame): a sheep's, a chicken's, a deer's, a horse's,
 * a cow's or a rabbit's, else any. */
static int meat_frame(int type)
{
	switch (type) {
	case 970: return 8;
	case 498: return 10;
	case 502: return 14;
	case 727: return 23;
	case 500: case 811: return 9;
	}
	return rnd(32);
}

static void equip(int i, const uint8_t *m)
{
	int e = m[14], n = npc[i].number, in = E_HELD_ON(n), bag = 0, made = 0;

	if (equip_dat == NULL || e == 0 || e > equip_dat[0])
		return;
	const uint8_t *list = equip_dat + 1 + (e - 1) * 60;
	for (int j = 0; j < 10; j++) {
		const uint8_t *en = list + j * 6;
		int type = (int16_t) (en[0] | en[1] << 8), count = en[3], k;
		if (type == 0)
			break;
		int tf = type == 377 ? 377 | meat_frame(npc[i].tf & 0x3ff) << 10 : type;
		if (type < 0 || rnd(100) >= en[2] || (k = e_held_add((uint16_t) tf, 0, in)) < 0)
			continue;
		made = 1;
		const uint8_t *w = record(weapons_dat, 21, type), *r = record(ready_dat, 9, type);
		int family = w != NULL ? (int16_t) (w[2] | w[3] << 8) : -1, done = 0;
		if (family == -2) {
			e_held_set_quality(k, count);
			done = 1;
		} else if (family >= 0) {
			int a = e_held_add((uint16_t) family, 0, in);
			if (a >= 0 && !e_held_set_quantity(a, rnd(10) + rnd(10) + 2))
				e_held_remove(a);
		}
		if (!done) {
			if (e_held_set_quantity(k, rnd(count ? count : 1) + 1) == 0)
				for (int c = count - 1; c > 0 && e_held_add((uint16_t) (type == 377 ? 377 | meat_frame(npc[i].tf & 0x3ff) << 10 : type), 0, in) >= 0; c--)
					;
		}
		int slot = r != NULL ? r[2] >> 3 : 0, spell = r != NULL && (r[2] & 1);
		if (slot != 0) {
			if (e_held_wear(k, n, 0) != 0 && !spell)
				bag = 1;
		} else if (!spell && type != 377)
			bag = 1;
	}
	if (!made)
		return;
	select_weapon(i);
	if (bag && !(m[12] & 0x20)) {
		static const uint16_t bags[5] = { 800, 522, 522, 801, 802 };
		int c = rnd(5), b = e_held_add(bags[c], c == 2 ? 255 : 0, in);
		for (int k = 0; b >= 0 && k < E_HELD_MOST; k++) {
			const uint8_t *r;
			if (k != b && e_held_in(k) == in && e_held_slot(k) == E_SLOT_NONE
				&& !((r = record(ready_dat, 9, e_held_tf(k) & 0x3ff)) != NULL && (r[2] & 1)))
				e_held_place(k, b, 0);
		}
	}
}

/* What NPC number n carries, gone (a spawned one's place taken by the next). */
static void drop_held(int n)
{
	for (int k = 0; k < E_HELD_MOST; k++)
		if (e_held_in(k) == E_HELD_ON(n))
			e_held_remove(k);
}

/* A monster of type made at x, y, z (alignment 0: its kind's), doing work: its index, or -1. A
 * spawned one gone (dead, or left far behind) gives its place to the next. */
static int spawn(int type, int16_t x, int16_t y, uint8_t z, int align, int work)
{
	const uint8_t *m = record(monsters_dat, 25, type);
	int i = -1;

	if (m == NULL)
		return -1;
	for (int k = first_spawned; k < nnpc && i < 0; k++)
		if (npc[k].number >= SPAWNED && (npc[k].status & 0x8000) && !in_slot(k))
			i = k;
	if (i < 0) {
		if (nnpc >= MOST_NPCS)
			return -1;
		i = nnpc++;
	}
	if (i < first_spawned)
		first_spawned = i;
	drop_held(SPAWNED + i);
	struct ENpc *p = &npc[i];
	memset(p, 0, sizeof *p);
	p->tf = (uint16_t) type;
	p->x = x;
	p->y = y;
	p->z = z;
	p->strength = m[2] >> 2;
	p->dexterity = m[3] >> 2;
	p->intelligence = m[4] >> 2;
	p->combat = m[5] >> 2;
	p->hit_points = p->strength;
	p->status = (uint16_t) (((align ? align : m[5]) & 3) << 3);
	p->activity = (uint8_t) work;
	p->male = 1;
	p->number = (uint16_t) (SPAWNED + i);
	p->flags = (uint8_t) ((m[9] & 0x40) != 0);    /* (its kind starts invisible) */
	memset(&doing[i], 0, sizeof doing[i]);
	doing[i].door = doing[i].route = -1;
	doing[i].place_x = doing[i].goal_x = x;
	doing[i].place_y = doing[i].goal_y = y;
	kind_init(i);
	equip(i, m);
	world_repick();             /* (about at once, not at the next two-second pick) */
	return i;
}

int e_world_spawn(int type, int16_t x, int16_t y, uint8_t z)
{
	return spawn(type, x, y, z, 0, K_COMBAT);
}

/* ---- eggs (the original's, its monster, usecode and sound eggs): one coming into the window
 * of chunks held rolls its chance and, it falling, is set (the original's LoadChunkItems);
 * set, it hatches at once (criteria 0) or when the avatar (1, 2, 4) or one of the party (3, 5)
 * comes within its distance; a repeating one, once all have gone away again, is set again.
 * Leaving the window it is reset (UnloadChunk). Hatched: a monster egg makes its monsters (data1:
 * count << 2 | alignment, their work; data2: their type), one to its count, about it when more
 * than one, where they can stand; a usecode egg runs its function (data2) for itself (event 2);
 * a sound egg plays its sound; a music egg its song (data1's low byte, if any) and says whether
 * it comes again when it ends (the high byte), till all go away (a near one always repeats).
 * Stepped on (criteria 6): an item put down or taken up within its distance (kind_eggs_under).
 * A missile egg fires its weapon's missile (data1) a way (data2's low byte; 8: at the avatar),
 * again each data2's high byte ticks while it is near; a teleport egg sends the party to its
 * destination egg (frame 6, its data1's low byte the same) about its region, or (255) to data2's
 * place in data1's high byte's region; a button egg sets off the button eggs (criteria 7) within
 * data1's low byte (10 if none).
 * A speech egg plays its track (data1's low byte), or without speech shows its text (0x614).
 * A monster egg hatches only under a roof when the avatar is under one (and out in the open when
 * it is); one of an item puts it down (temporary, free to take; a field crackling). ---- */

#define EGG_OUT 0
#define EGG_ASLEEP 1            /* in the window, its chance failed (or hatched, once) */
#define EGG_SET 2
#define EGG_AWAY 3              /* hatched, repeating: waiting for all to go away */
#define EGG_DONE 4              /* a stepped-on one hatched (not repeating) */

/* A footpad's distance from one standing at x, y: from its feet's 2 by 2 cells (x, y their
 * bottom right). */
static int pad_of(int ex, int ey, int x, int y)
{
	int dx = ex < x - 1 ? x - 1 - ex : ex > x ? ex - x : 0, dy = ey < y - 1 ? y - 1 - ey : ey > y ? ey - y : 0;

	return dx > dy ? dx : dy;
}

/* Whether one at level z is at egg g's level: its own or one above or below; a missile egg
 * four; music, sounds and speech at any (Exult's rule for an egg hatched by nearness, found by
 * trial against the original). Asked only of an avatar aboard a barge, which is the carpet in
 * the air (a ship's deck is at 1): the original lets one flying far above hatch an egg, and
 * flown over, the Isle of the Avatar's mountains shut a door in the dungeon under them for
 * good. On foot the original's rule stands (any level but for a teleport egg): the Dark
 * Tower's hall is filled from the floor above as it was. */
static int egg_level(const struct EEgg *g, int z)
{
	int kind = g->bits & 15, dz = z - g->z;

	if (kind == 2 || kind == 3 || kind == 4)
		return 1;
	return kind == 6 ? dz > -5 && dz < 5 : dz >= -1 && dz <= 1;
}

static int egg_near(const struct EEgg *g)
{
	int crit = g->bits >> 4 & 7, dist = g->bits >> 10 & 31;

	if (crit == 0)
		return 1;
	if (crit == 1 || crit == 2) {
		int16_t ax, ay;
		uint8_t az;
		e_world_avatar_where(&ax, &ay, &az);
		/* (a teleport egg only for an avatar at its level, the original's Item_isAvatarNear:
		 * the one on the Dark Tower's upper floor leaves those in the hall below be) */
		if ((g->bits & 15) == 7 ? az != g->z : e_barge_under(ax, ay) >= 0 && !egg_level(g, az))
			return 0;
		return far_of(g->x, g->y, me_x, me_y) <= dist;
	}
	if (crit == 4)
		return pad_of(g->x, g->y, me_x, me_y) <= dist;
	if (crit == 3 || crit == 5) {
		for (int j = 0; uc_party(j) >= 0; j++) {
			int x, y;
			place_of(uc_party(j), &x, &y);
			if ((crit == 3 ? far_of(g->x, g->y, x, y) : pad_of(g->x, g->y, x, y)) <= dist)
				return 1;
		}
	}
	return 0;
}

static void hatch(struct EEgg *g);

/* One that hatches once (its bit 8), hatched: gone for good, as the original takes the item out
 * of the world when its script ends (not read in again: e_egg_gone). Others pressing it in the
 * same step still find it (the original's scripts queued in one tick each play it: the
 * Guardian's line in the Sultan's vault twice, two buttons in reach); from the next it is no
 * egg (kind 0). */
static uint8_t eggs_spent;      /* some hatched this step: made no eggs at the next */

static void egg_once(struct EEgg *g)
{
	if (!(g->bits & 0x100) || (g->bits & 0x8000))
		return;
	e_egg_gone(g);
	g->wait = 255;
	eggs_spent = 1;
}

/* The teleport egg's destination (the original's Item_teleport): 1 and the party sent there. */
static int egg_teleport(int16_t ex, int16_t ey, uint16_t data1, uint16_t data2)
{
	int x, y, z = 0;

	if ((data1 & 255) != 255) {
		/* the destination egg about the region: frame 6, the same quality (data1's low byte).
		 * The original looks through the 2 by 2 regions it holds, which are the egg's own and
		 * the one north or south, west or east of it as the view stands in them. Which of
		 * those is not kept here: the egg's region and all eight round it are looked through
		 * (each of the map's 31 such eggs has one path egg of its quality in them). From the
		 * egg's own corner, as it was, a path egg north or west of the region's edge was never
		 * found: six pads of the teleporter maze did nothing. */
		struct EEgg *t;
		int n = e_eggs(&t), found = 0, x0 = (ex & ~255) - 256, y0 = (ey & ~255) - 256;
		for (int k = 0; k < n && !found; k++)
			if (t[k].frame == 6 && (t[k].data1 & 255) == (data1 & 255) && t[k].x >= x0 && t[k].x < x0 + 768
				&& t[k].y >= y0 && t[k].y < y0 + 768) {
				x = t[k].x;
				y = t[k].y;
				z = t[k].z;
				found = 1;
			}
		if (!found)
			return 0;
	} else {
		int r = data1 >> 8;
		x = r % 12 * 256 + (data2 & 255);
		y = r / 12 * 256 + (data2 >> 8);
	}
	e_uc_place_party(x, y, z);
	return 1;
}

int kind_egg_teleport_at(int x, int y, int z)
{
	struct EEgg *t;
	int n = e_eggs(&t);

	for (int k = 0; k < n; k++)
		if (t[k].x == x && t[k].y == y && t[k].z == z && (t[k].bits & 15) == 7)
			return egg_teleport(t[k].x, t[k].y, t[k].data1, t[k].data2);
	return 0;
}

int kind_egg_hatch_at(int x, int y, int z)
{
	struct EEgg *t;
	int n = e_eggs(&t);

	for (int k = 0; k < n; k++)
		if (t[k].x == x && t[k].y == y && t[k].z == z && !(t[k].bits & 0x2000)) {
			hatch(&t[k]);
			return (t[k].bits & 0x1000) != 0;   /* (once: the item taken away, as the original's) */
		}
	return 0;
}

static void hatch(struct EEgg *g)
{
	int kind = g->bits & 15;

	if (kind == 1) {
		int type = g->data2 & 0x3ff, count = (g->data1 & 255) >> 2, made = 0;
		int cls = e_shape_class(type);
		/* (only under a roof when the avatar is, and out under the sky when it is) */
		if (avatar >= 0 && e_dungeon(g->x, g->y, g->z, 1)
			!= e_dungeon(npc[avatar].x, npc[avatar].y, npc[avatar].z, e_shape_height(npc[avatar].tf & 0x3ff)))
			return;
		if (count < 1)
			count = 1;
		else if (count > 1)
			count = rnd(count) + 1;
		int16_t x = g->x, y = g->y;
		for (int tries = 100, alone = count == 1; made < count && tries > 0; ) {
			if (count > 1) {
				/* (each about the last tried, as the original's) */
				x = (int16_t) (x + rnd(8) + rnd(8) - 7);
				y = (int16_t) (y + rnd(8) + rnd(8) - 7);
			}
			int ok;
			if (cls == 12 || cls == 13)
				ok = in_near_window(x, y) && e_can_stand(e_walk_frame((uint16_t) type, 2, 0), x, y, g->z)
					&& e_clear_line(g->x, g->y, g->z, x, y, (uint8_t) (g->z + e_shape_height(type) - 1))
					&& spawn(type, x, y, g->z, g->data1 & 3, g->data1 >> 8) >= 0;
			else {
				/* an item (SpawnObject): where it fits and is in the egg's line (but alone),
				 * temporary, free to take; a field crackling */
				struct EThing t;
				ok = in_near_window(x, y) && (alone || ((e_can_stand(g->data2, x, y, g->z) || !e_blocked(g->data2, x, y, g->z))
					&& e_clear_line(g->x, g->y, g->z, x, y, (uint8_t) (g->z + e_shape_height(type)))))
					&& e_thing_add_temporary(g->data2, x, y, g->z, &t);
				if (ok) {
					e_thing_set_okay(&t, 1);
					if (type == 895 || type == 900 || type == 768)
						e_sound(7, x, y);
				}
			}
			if (ok)
				made++;
			else
				tries--;
		}
	} else if (kind == 4)
		e_uc_speech(g->data1 & 255);    /* (its track: the voice, else its text) */
	else if (kind == 5) {
		struct EThing t = { 0, g->x, g->y, g->z };
		/* (the egg itself: its type-frame from the world) */
		struct EThing found[4];
		int n = e_things(275, g->x, g->y, g->x, g->y, found, 4);
		for (int k = 0; k < n; k++)
			if (found[k].z == g->z)
				t = found[k];
		e_uc_request_function(g->data2, t.tf ? e_thing_ref(&t) : 0, 3);   /* (event 3: hatched) */
	} else if (kind == 8) {
		/* (the original's: the weather, for data1's second byte's minutes, else a long while, then
		 * dying down; a script of the egg's, FINISH first) */
		struct EThing found[4];
		int n = e_things(275, g->x, g->y, g->x, g->y, found, 4), ref = 0;
		for (int k = 0; k < n; k++)
			if (found[k].z == g->z)
				ref = e_thing_ref(&found[k]);
		uint8_t b[7] = { ',', 'Z', (uint8_t) (g->data1 & 255), '(', (uint8_t) (g->data1 >> 8), 'Z', 255 };
		if (b[4] == 0) {
			b[3] = ')';
			b[4] = 100;
		}
		if (ref)
			e_uc_post_bytes(ref, b, 7);
		else
			e_weather_script(g->data1 & 255);
	} else if (kind == 6) {
		/* a missile: its weapon's (or ammunition's) missile, at the avatar or a way */
		int type = g->data1 & 0x3ff, way = g->data2 & 255;
		const uint8_t *w = record(weapons_dat, 21, type), *a = record(ammo_dat, 13, type);
		if (w == NULL)
			return;
		int proj = (int16_t) (w[4] | w[5] << 8);
		if (a != NULL) {
			int ap = (int16_t) (a[4] | a[5] << 8), af = (int16_t) (a[2] | a[3] << 8);
			if (ap != af && ap != -1)
				proj = ap;
		}
		if (proj == -3)
			proj = g->data1;
		int ok = way == 8
			? launch(-1, g->x, g->y, g->z, w, a, -1, proj, avatar, npc[avatar].x, npc[avatar].y, npc[avatar].z + 2, 0, 0)
			: way < 8 && launch(-1, g->x, g->y, g->z, w, a, -1, proj, -1, g->x + way_x[way] * 25,
				g->y + way_y[way] * 25, g->z, 0, 25);
		if (ok)
			e_sound(7, g->x, g->y);
	} else if (kind == 7)
		egg_teleport(g->x, g->y, g->data1, g->data2);
	else if (kind == 10) {
		/* a button: the button eggs within its reach set off */
		struct EEgg *t;
		int n = e_eggs(&t), r = g->data1 & 255 ? g->data1 & 255 : 10;
		for (int k = 0; k < n; k++)
			if (&t[k] != g && (t[k].bits >> 4 & 7) == 7 && (t[k].bits & 15) && t[k].x >= g->x - r && t[k].x <= g->x + r
				&& t[k].y >= g->y - r && t[k].y <= g->y + r && in_near_window(t[k].x, t[k].y)) {
				hatch(&t[k]);
				egg_once(&t[k]);
			}
	} else if (kind == 3)
		e_sound(g->data1 & 255, g->x, g->y);
	else if (kind == 2) {
		if (g->data1 & 255)
			e_music_play(g->data1 & 255);
		e_music_resume(g->data1 >> 8 & 255);
	}
}

/* An item put down at x, y or taken up from there: the stepped-on eggs (criteria 6) within
 * their distance of it, not yet hatched, hatched (the original's TriggerEggsUnderItem): 1 when
 * one is. */
int kind_eggs_under(int16_t x, int16_t y)
{
	struct EEgg *t;
	int n = e_eggs(&t), any = 0;

	for (int k = 0; k < n; k++) {
		struct EEgg *g = &t[k];
		int crit = g->bits >> 4 & 7, dist = g->bits >> 10 & 31;
		if (crit != 6 || g->state == EGG_DONE || !in_near_window(g->x, g->y)
			|| far_of(g->x, g->y, x, y) > dist)
			continue;
		hatch(g);
		g->state = (g->bits & 0x8000) ? EGG_ASLEEP : EGG_DONE;
		egg_once(g);
		any = 1;
	}
	return any;
}

#ifdef E_WORLD_PARTS
extern uint32_t e_world_parts[8];
#endif
void kind_eggs(void)
{
	struct EEgg *t;
	e_eggs_tidy();              /* (here, where none is being stepped: it moves them) */
	int n = e_eggs(&t);
#ifdef E_WORLD_PARTS
	e_world_parts[6] = e_world_parts[7] = 0;
#endif

	if (eggs_spent) {
		/* those that hatched once, last step: no eggs any more */
		eggs_spent = 0;
		for (int k = 0; k < n; k++)
			if (t[k].wait == 255 && (t[k].bits & 0x100)) {
				t[k].bits &= (uint16_t) ~15u;
				t[k].wait = 0;
				t[k].state = EGG_ASLEEP;
			}
	}

	/* (the near window once for them all: in_near_window()'s, asked of each, was a thirtieth of
	 * the 68000's time walking) */
	int16_t wx0, wy0, wx1, wy1;
	e_near_window(&wx0, &wy0, &wx1, &wy1);
	for (int k = 0; k < n; k++) {
		struct EEgg *g = &t[k];
		int kind = g->bits & 15, crit = g->bits >> 4 & 7;
		if (g->x < wx0 || g->x > wx1 || g->y < wy0 || g->y > wy1) {
			g->state = EGG_OUT;
			continue;
		}
		if (g->state == EGG_DONE)
			continue;
		if (g->state == EGG_OUT) {
			int hour = e_world_minutes() / 60 % 24, night = hour < 5 || hour > 20;
			g->state = ((kind >= 1 && kind <= 8)
				|| kind == 10) && crit <= 5 && rnd(100) < g->chance
				&& (!(g->bits & 0x80) || night) ? EGG_SET : EGG_ASLEEP;
			g->wait = 0;
		}
		if (g->state == EGG_SET && g->wait > 0) {
			g->wait--;          /* (a missile egg's delay before it fires again) */
			continue;
		}
		if (g->state == EGG_SET && egg_near(g)) {
#ifdef E_WORLD_PARTS
			uint32_t t0 = eb_clock();
			hatch(g);
			e_world_parts[6] += eb_clock() - t0;
			e_world_parts[7] = e_world_parts[7] * 16 + (uint32_t) kind;
#else
			hatch(g);
#endif
			if (kind == 6 && (g->data2 >> 8)) {
				g->wait = (uint8_t) ((g->data2 >> 8) + 1);  /* (its delay, and the original's script's
				                                             * step back to its near check) */
				continue;
			}
			g->state = ((g->bits & 0x8000) || (kind == 2 && crit <= 3)) && crit != 0 ? EGG_AWAY : EGG_ASLEEP;
			if (g->state == EGG_ASLEEP)
				egg_once(g);
		} else if (g->state == EGG_AWAY && !egg_near(g)) {
			g->state = EGG_SET;
			if (kind == 2)
				e_music_resume(0);
		}
	}
	/* spawned monsters left far behind, gone (their places for the next) */
	const struct ENpc *q = npc + first_spawned;     /* (by pointer: an index is a multiplication on the 68000) */
	for (int i = first_spawned; i < nnpc; i++, q++)
		if (q->number >= SPAWNED && !(q->status & 0x8000)
			&& far_of(q->x, q->y, me_x, me_y) > 64) {
			npc[i].status |= 0x8000;
			world_gone(i);
		}
}


/* ---- the avatar put in a chair or a bed by the usecode ---- */

static uint8_t avatar_moved, avatar_posed;
static int avatar_kind = -1;    /* its work before (what GetWorkType says meanwhile: sitting, asleep) */

static void avatar_work(int kind)
{
	struct Doing *d = &doing[avatar];

	if (avatar_kind < 0)
		avatar_kind = d->depth ? d->level[0].kind : K_STAND;
	set_kind(avatar, kind);
}

int kind_avatar_sit(const struct EThing *chair)
{
	int i = avatar, x, y, z, way;

	if (i < 0 || !use_spot(i, chair, &x, &y, &z, &way, 0))
		return 0;
	npc[i].x = (int16_t) x;
	npc[i].y = (int16_t) y;
	npc[i].z = (uint8_t) z;
	face(i, way);
	doing[i].pose = F_SIT;
	show(i);
	avatar_work(K_MAJOR_SIT);
	avatar_moved = avatar_posed = 1;
	if (e_barge_under(npc[i].x, npc[i].y) >= 0)
		seated(i);              /* (aboard: the last of the party to sit sets sail) */
	return 1;
}

int kind_avatar_bed(const struct EThing *bed)
{
	int i = avatar, x, y, z, way;

	if (i < 0 || !use_spot(i, bed, &x, &y, &z, &way, 0))
		return 0;
	int16_t ox = npc[i].x, oy = npc[i].y;
	uint8_t oz = npc[i].z;
	npc[i].x = (int16_t) x;
	npc[i].y = (int16_t) y;
	npc[i].z = (uint8_t) z;
	doing[i].use = *bed;
	if (!into_bed(i)) {
		npc[i].x = ox;
		npc[i].y = oy;
		npc[i].z = oz;
		return 0;
	}
	avatar_work(K_SLEEP);
	avatar_moved = avatar_posed = 1;
	return 1;
}

void kind_avatar_stand(void)
{
	int i = avatar;

	if (i >= 0)
		npc[i].status &= (uint16_t) ~0x0080;  /* (awake: as after the original's revival) */
	if (i < 0 || !avatar_posed)
		return;
	if (doing[i].pose == F_LIE)
		wake_up(i);
	doing[i].pose = F_STAND;
	show(i);
	if (avatar_kind >= 0)
		set_kind(i, avatar_kind);
	avatar_kind = -1;
	avatar_posed = 0;
	avatar_moved = 1;
}

int kind_avatar_posed(void)
{
	return avatar_posed;
}

void kind_scripted(int i, int on)
{
	if (i < 0)
		return;
	doing[i].scripted = (uint8_t) (on != 0);
	if (on)
		stop_walk(i);
}

/* (a scripted NPC shown as now: the avatar by the backend, the others by its mover) */
void kind_script_shown(int i)
{
	if (i == avatar)
		avatar_moved = 1;
	else {
		int s = in_slot(i);
		if (s > 0)
			e_mover_set(s, npc[i].tf, npc[i].x, npc[i].y, npc[i].z);
	}
}

void kind_put(int i, int x, int y, int z)
{
	if (i < 0)
		return;
	stop_walk(i);
	doing[i].lost = 0;
	npc[i].x = (int16_t) x;
	npc[i].y = (int16_t) y;
	npc[i].z = (uint8_t) z;
	kind_script_shown(i);
}

void kind_script_step(int i, int way, int walking)
{
	static const int8_t wx[8] = { 0, 1, 1, 1, 0, -1, -1, -1 }, wy[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };
	if (i < 0)
		return;
	struct Doing *d = &doing[i];
	npc[i].x = (int16_t) (npc[i].x + wx[way & 7]);
	npc[i].y = (int16_t) (npc[i].y + wy[way & 7]);
	face(i, way);
	if (walking) {
		static const uint8_t steps[4] = { 0, 1, 0, 2 };
		d->steps++;
		npc[i].tf = e_pose_frame(npc[i].tf & 0x3ff, d->dir, steps[d->steps & 3]);
	} else
		show(i);
	kind_script_shown(i);
}

void kind_script_face(int i, int way)
{
	if (i < 0)
		return;
	face(i, way);
	show(i);
	kind_script_shown(i);
}

void kind_script_frame(int i, int frame)
{
	if (i < 0)
		return;
	int south = (frame & 31) >= 16, turned = (frame & 32) != 0;
	doing[i].dir = (uint8_t) (turned ? (south ? 1 : 3) : (south ? 2 : 0));
	doing[i].pose = (uint8_t) (frame & 15);
	show(i);
	kind_script_shown(i);
}

void kind_script_pose(int i, int pose)
{
	if (i < 0)
		return;
	doing[i].pose = (uint8_t) (pose & 15);
	show(i);
	kind_script_shown(i);
}

int kind_avatar_moved(void)
{
	int m = avatar_moved;

	avatar_moved = 0;
	return m;
}

static int sleep_kind(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	int r;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		push(i, K_CHECK_AREA, 1, -1);
		return 0;
	case 2:
		l->state = d->result < 0 ? 3 : 1;
		return 0;
	case 3:
		if (planned || searched) {
			d->wait = 1;
			return 0;
		}
		searched = 1;
		r = find_bed(i);
		if (r == 2)
			d->wait = 1;
		else if (r == 1)
			l->state++;
		else if (r == 0)
			l->state = 10;
		else {
			set_kind(i, K_LOITER);
			cur(d)->state = 1;
		}
		return 0;
	case 5:
		face(i, d->face8);
		l->state++;
		d->wait = TICK_BLANKS;
		return show(i);
	case 6:
		if (d->result < 0 || !into_bed(i)) {
			set_kind(i, K_LOITER);
			cur(d)->state = 1;
			return 0;
		}
		l->state++;
		return 1;
	case 7:
		/* asleep: now and then, the brighter the more often, woken by the avatar near (not
		 * Penumbra, 150): it barks, follows the avatar a while, then goes back to bed */
		if (rnd(750) < npc[i].intelligence && npc[i].number != 150
			&& far_of(npc[i].x, npc[i].y, me_x, me_y) <= 15
			&& e_clear_line(npc[i].x, npc[i].y, npc[i].z, me_x, me_y, npc[avatar].z)) {
			int number = npc[i].number;
			wake_up(i);
			set_kind(i, K_SLEEP);
			if (number < 256)
				cur(d)->state = 255;    /* after the hound, from the start: back to bed */
			push(i, K_HOUND, -1, -1);
			cur(d)->state = 1;
			bark(i, 149, 6);
			return 1;
		}
		return 0;
	case 10:
		d->spot_x = npc[i].x;
		d->spot_y = npc[i].y;
		d->spot_z = npc[i].z;
		POST(i, P(F_LIE));
		return 0;
	}
	d->wait = 600 * TICK_BLANKS;
	return 0;
}

/* ---- sitting, eating ---- */

/* Sit (RunMajorSitSchedule, not in the party). */
static int major_sit(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		push(i, K_SIT, -1, -1);
		return 0;
	case 2:
		if (d->result < 0) {
			set_kind(i, K_LOITER);
			cur(d)->state = 1;
		} else
			l->state++;
		return 0;
	}
	d->wait = 600 * TICK_BLANKS;
	return 0;
}

/* The food a cell (or, far, two) ahead of a sitter eaten: 1 when there was some. */
static int eat_ahead(int i, int far)
{
	struct ENpc *p = &npc[i];
	struct EThing t;
	int w = doing[i].dir * 2;
	int x0 = p->x + way_x[w], y0 = p->y + way_y[w], x1 = p->x + way_x[w] * far, y1 = p->y + way_y[w] * far;

	if (!e_things(T_FOOD, (int16_t) (x0 < x1 ? x0 : x1), (int16_t) (y0 < y1 ? y0 : y1),
		(int16_t) (x0 > x1 ? x0 : x1), (int16_t) (y0 > y1 ? y0 : y1), &t, 1))
		return 0;
	return e_thing_remove(&t);
}

/* Eat at the inn (RunEatAtInnSchedule): sits, and now and then eats the food ahead (or calls for
 * service: a bark). */
static int eat_inn(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		push(i, K_SIT, -1, -1);
		return 0;
	case 2:
		if (d->result < 0) {
			set_kind(i, K_LOITER);
			cur(d)->state = 1;
		} else
			push(i, K_PAUSE, range(40, 100), -1);
		return 0;
	case 3:
		if (chance(2)) {
			if (eat_ahead(i, 2))
				bark(i, 37, 3);         /* "Mmmm, tasty!", "Burp!", "Mmmm..." */
		} else
			bark(i, 32, 5);             /* "More food!", "Service!", ... */
		l->state = 2;
		return 0;
	}
	return 0;
}

/* Eat (RunEatSchedule): (food put on a plate: not yet) sits at the plate, waits, eats. */
static int eat(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		push(i, K_MOVE_ITEM, T_FOOD, T_PLATE);
		return 0;
	case 2:
	case 4:
		if (d->result < 0) {
			set_kind(i, K_LOITER);
			cur(d)->state = 1;
		} else
			l->state++;
		return 0;
	case 3:
		push(i, K_SIT, T_PLATE, -1);
		return 0;
	case 5:
		{
			uint8_t s[2] = { S_WAIT, (uint8_t) range(20, 50) };
			post(i, s, 2);
		}
		return 0;
	case 6:
		eat_ahead(i, 1);
		l->state++;
		return 0;
	}
	d->wait = 600 * TICK_BLANKS;
	return 0;
}

/* Desk work (RunDeskWorkSchedule): sits at the nearer desk a while, (takes a new desk item to a
 * table: not yet,) looks round. */
static int desk(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing a, c;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		l->state = (uint8_t) ((rnd(3) + 1) * 10);
		return 0;
	case 10: {
		if (planned || searched) {
			d->wait = 1;
			return 0;
		}
		searched = 1;
		int have_a = nearest(T_DESK, npc[i].x, npc[i].y, 25, 0, 15, -1, &a);
		int have_c = nearest(T_DESK_2, npc[i].x, npc[i].y, 25, 0, 15, -1, &c);
		push(i, K_SIT, have_a && (!have_c || far_of(npc[i].x, npc[i].y, a.x, a.y)
			< far_of(npc[i].x, npc[i].y, c.x, c.y)) ? T_DESK : T_DESK_2, -1);
		return 0;
	}
	case 11:
		if (d->result < 0)
			l->state = 1;
		else {
			uint8_t s[2] = { S_WAIT, (uint8_t) range(60, 90) };
			post(i, s, 2);
		}
		return 0;
	case 12:
	case 21:
	case 31:
		l->state = 1;
		return 0;
	case 20: {
		/* a new desk item, taken to one of the desks and tables in reach */
		static const uint16_t places[4] = { 407, 633, 1000, 283 };
		static const uint8_t frames[13] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 12, 13, 15 };
		int found[4], any = 0, pick;
		if (planned || searched) {
			d->wait = 1;
			return 0;
		}
		searched = 1;
		for (int k = 0; k < 4; k++)
			any |= found[k] = nearest(places[k], npc[i].x, npc[i].y, 25, 0, 15, -1, &a);
		if (!any) {
			l->state = 1;
			return 0;
		}
		do
			pick = rnd(4);
		while (!found[pick]);
		push(i, K_MOVE_ITEM, TF(675, frames[rnd(13)]), places[pick]);
		return 0;
	}
	case 30:
		push(i, K_CHECK_AREA, 1, -1);
		return 0;
	}
	return 0;
}

/* ---- the kinds that walk and show ---- */

/* Pace (RunPaceSchedule): back and forth (horizontal: west first; vertical: north), turning about
 * where the way is blocked, waiting for an NPC in the way. */
static int pace(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	int h;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		d->value = 0;
		l->x = l->kind == K_HOR_PACE ? 6 : 0;
		l->state++;
		return 0;
	case 2:
		if (d->value == 0) {
			if (step(i, l->x))
				return 1;
			if (npc_ahead(i, l->x)) {
				d->pose = F_STAND;
				bark(i, 0, 3);          /* "Step aside!", "Stand away!", "Move on!" */
				d->value++;
				return show(i);
			}
			l->state++;
		} else if (d->value > 15)
			d->value = 0;
		else
			d->value++;
		return 0;
	case 3: {
		h = l->x;
		uint8_t s[] = { S_POSE, F_STAND, S_WAIT, 2, S_FACE, (uint8_t) ((h + 6) & 7), S_WAIT, 2,
			S_FACE, (uint8_t) ((h + 4) & 7), S_WAIT, 2 };
		post(i, s, sizeof s);
		return 0;
	}
	case 4:
		if (d->level[0].kind != K_HOR_PACE && d->level[0].kind != K_VER_PACE && chance(4))
			pop(i, 0);          /* back where it was (not walked yet) */
		else {
			l->x = (int16_t) ((l->x + 4) & 7);
			l->state = 2;
		}
		return 0;
	case 5:
		pop(i, d->result);
		return 0;
	}
	return 0;
}

/* Hound (DoWorkHound): keeps within 5 cells of the avatar, now and then walking near it. */
static int hound(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct ENpc *p = &npc[i];

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		l->counter = 0;
		if (!sees(i, avatar)) {
			/* (the avatar invisible: about where it is, within ten cells) */
			if (path_about(i, p->x, p->y, 10, 10, p->z, 30) == 0) {
				l->state++;
				l->counter = 1;
			} else if (!path_pending(i) && chance(4))
				l->state = 3;   /* (its route being planned: asked again) */
		} else if (far_of(p->x, p->y, me_x, me_y) > 5) {
			if (!path_next_to(i, avatar, 60)) {
				l->counter = 1;
				l->state = 3;
			}
		} else if (chance(10) && d->depth == 1)
			e_uc_request_function(p->number < 256 ? 0x400 + p->number : p->tf & 0x3ff, npc_ref(i), 0);
		else if (chance(100) && d->depth > 1)
			pop(i, 0);          /* (pushed over its schedule: back to it now and then) */
		else if ((path_pending(i) || chance(10)) && path_about(i, me_x, me_y, 5, 5, p->z, 30) == 0)
			l->state++;
		return 0;
	case 3: {
		uint8_t s[2] = { S_WAIT, (uint8_t) (l->counter ? range(10, 20) : range(3, 7)) };
		post(i, s, 2);
		return 0;
	}
	case 4:
		l->state = 1;
		return 0;
	}
	return 0;
}

/* Talk (RunTalkSchedule): walks up to the avatar, calling out, and once within 3 cells in its
 * sight stands and starts its conversation. Near enough is asked before the way there: the spot
 * beside the avatar it made for may be taken by the time it comes (Iolo stood on Finnigan's at
 * the console's speed, a cell short of it), and with no way it loiters; back from that it asks
 * again, where it then is (it had talked from wherever the loitering left it). */
static int talk(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		if (sees(i, avatar) && far_of(npc[i].x, npc[i].y, me_x, me_y) <= 3
			&& e_clear_line(npc[i].x, npc[i].y, npc[i].z, me_x, me_y, npc[avatar].z))
			l->state++;
		else if (!sees(i, avatar) || !path_next_to(i, avatar, 75)) {
			l->state = 0;       /* (the loitering over, this state again) */
			push(i, K_LOITER, -1, -1);
			cur(d)->state = 1;
		} else if (chance(20))
			bark(i, 20, 3);             /* "Stop!", "I would have words with thee." */
		return 0;
	case 2:
		POST(i, P(F_STAND));
		return 0;
	case 3:
		/* its conversation (its function, event 1: as the avatar's click on it) */
		e_uc_request_function(0x400 + npc[i].number, -npc[i].number, 1);
		l->state++;
		return 0;
	}
	d->wait = 60 * TICK_BLANKS;
	return 0;
}

/* Shy (RunShySchedule): the avatar within 10 cells, it steps to a spot within 5 that is further. */
static int shy(int i)
{
	struct Level *l = cur(&doing[i]);
	struct ENpc *p = &npc[i];

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1: {
		int far = far_of(p->x, p->y, me_x, me_y);
		if (far <= 10) {
			int x = p->x + range(-5, 5), y = p->y + range(-5, 5);
			if (far_of(me_x, me_y, x, y) > far + 2 && start_path(i, x, y, p->z, 100) == 0)
				l->state++;
		}
		return 0;
	}
	case 3:
		l->state = 1;
		return 0;
	}
	return 0;
}

/* Dance (RunDanceSchedule): poses and turns on the spot, now and then a step or two. */
static int dance(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	int w = d->dir * 2;
	uint8_t t2 = (uint8_t) ((w + 2) & 7), t4 = (uint8_t) ((w + 4) & 7), t6 = (uint8_t) ((w + 6) & 7);

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		d->mark_x = npc[i].x;
		d->mark_y = npc[i].y;
		l->state++;
		return 0;
	case 2:
		POST(i, P(F_READY), P(F_READY), P(F_RAISE1), P(F_RAISE1), P(F_EXTEND1), P(F_EXTEND1),
			P(F_THRUST1), P(F_THRUST1), P(F_READY), P(F_READY));
		l->state = 8;
		return 0;
	case 3:
	case 4:
	case 5: {
		uint8_t s[] = { S_POSE, l->state == 3 ? F_OUT : F_UP, S_POSE, l->state == 3 ? F_OUT : F_UP,
			S_FACE, t2, S_WAIT, 2, S_FACE, t4, S_WAIT, 2, S_FACE, t6, S_WAIT, 2, S_FACE, (uint8_t) w,
			S_WAIT, 2 };
		if (l->state == 5)
			post(i, s + 4, sizeof s - 4);
		else
			post(i, s, sizeof s);
		l->state = 8;
		return 0;
	}
	case 6: {
		uint8_t s[] = { S_POSE, F_UP, S_POSE, F_UP, S_POSE, F_OUT, S_POSE, F_OUT, S_LOOP,
			(uint8_t) range(1, 4) };
		post(i, s, sizeof s);
		l->state = 8;
		return 0;
	}
	case 7:
		l->state = start_path(i, d->mark_x + range(-3, 3), d->mark_y + range(-3, 3), 0, 10) == 0 ? 8 : 9;
		return 0;
	case 8:
	case 9:
		l->state = (uint8_t) range(2, 7);
		return 0;
	}
	return 0;
}

/* Preach (RunPreachSchedule): at the podium, exhorting the congregation; visiting one of them;
 * praying at the Fellowship's icon. (The words are barks: not yet.) */
static int preach(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	int k;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		d->toggle = 1;
		l->state++;
		return 0;
	case 2:
		if (chance(3)) {
			l->state = 1;
			push(i, K_CHECK_AREA, 1, -1);
			return 0;
		}
		l->state = d->toggle ? 10 : (uint8_t) ((rnd(3) + 1) * 10);
		d->toggle = !d->toggle;
		return 0;
	case 10:
		push(i, K_GOTO_ITEM, T_PODIUM, -1);
		return 0;
	case 11:
		if (d->result < 0) {
			set_kind(i, K_LOITER);
			cur(d)->state = 1;
		} else
			l->state++;
		return 0;
	case 12:
		POST(i, WAIT(20));
		return 0;
	case 13:
		bark(i, 3, 5);                  /* "Strive for unity!", "Trust thy brother!" */
		POST(i, WAIT(20));
		if ((k = npc_in_front(i, 0)) >= 0)
			bark(k, 12, 4);             /* "I am worthy!", "I believe!", "Yes!" */
		return 0;
	case 14:
	case 23:
	case 31:
		l->state = 2;
		return 0;
	case 20:
		k = npc_in_front(i, 1);
		if (k >= 0) {
			d->value = (int16_t) k;
			l->state++;
		} else
			l->state = 2;
		return 0;
	case 21: {
		int x, y;
		place_of(d->value, &x, &y);
		if (!path_next_to(i, d->value, 100))
			l->state = 1;
		else if (far_of(npc[i].x, npc[i].y, x, y) <= 1)
			l->state++;
		return 0;
	}
	case 22:
		bark(i, 8, 4);                  /* "Say it with me, brother!" */
		POST(i, P(F_STAND), WAIT(30));
		return 0;
	case 30:
		push(i, K_PAY_RESPECTS, T_ICON, -1);
		return 0;
	}
	return 0;
}

/* Kid games (RunKidGamesSchedule): tag, over and over. */
static int kids(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		l->state = 10;
		return 0;
	case 2:
		if (d->result < 0) {
			push(i, K_LOITER, -1, -1);
			cur(d)->state = 1;
		} else
			l->state = 1;
		return 0;
	case 3:
		l->state = 1;
		return 0;
	case 10:
		push(i, K_TAG, -1, -1);
		return 0;
	case 11:
		l->state = 2;
		return 0;
	}
	return 0;
}

/* Duel (RunDuelSchedule): archery or fencing practice, at a target or a dummy within 25 cells. */
static int duel(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t;
	int x = npc[i].x, y = npc[i].y;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		if (planned || searched) {
			d->wait = 1;
			return 0;
		}
		searched = 1;
		if (chance(2) && e_things(T_TARGET, (int16_t) (x - 25), (int16_t) (y - 25), (int16_t) (x + 25),
			(int16_t) (y + 25), &t, 1))
			push(i, K_ARCHERY, -1, -1);
		else if (e_things(T_DUMMY, (int16_t) (x - 25), (int16_t) (y - 25), (int16_t) (x + 25),
			(int16_t) (y + 25), &t, 1))
			push(i, K_FENCING, -1, -1);
		else
			d->wait = 30 * TICK_BLANKS;
		return 0;
	case 2:
		l->state = 1;
		return 0;
	}
	return 0;
}

/* Patrol (RunPatrolSchedule): from path marker to path marker (their frames number them, 0 to 31),
 * back and forth along them; each marker's quality says what to do there. */
static void patrol_next(struct Level *l)
{
	if (l->y) {
		if (l->x < 31)
			l->x++;
		else
			l->y = 0;
	} else {
		if (l->x > 0)
			l->x--;
		else
			l->y = 1;
	}
}

static int patrol(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t;
	int r;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		if (planned || searched) {
			d->wait = 1;
			return 0;
		}
		searched = 1;
		l->state = nearest(T_PATH, npc[i].x, npc[i].y, 25, 0, 15, -1, &t) ? 2 : 40;
		return 0;
	case 2:
		l->x = 0;
		l->y = 0;
		l->counter = 0;
		l->state++;
		return 0;
	case 3:
		if (l->counter & 0x40) {
			/* act at this marker again */
			d->result = 0;
			l->state = 5;
			return 0;
		}
		if (planned || searched) {
			d->wait = 1;
			return 0;
		}
		{
			int16_t was_x = l->x, was_y = l->y;
			patrol_next(l);
			searched = 1;
			if (!nearest(T_PATH, npc[i].x, npc[i].y, 25, 0, 15, l->x, &t)) {
				l->y = !l->y;
				return 0;
			}
			r = start_path(i, t.x, t.y, t.z, 100);
			if (r == 1) {
				/* again next step, to the same marker */
				l->x = was_x;
				l->y = was_y;
				d->wait = 1;
				return 0;
			}
		}
		if (r == 2) {
			l->y = !l->y;
			return 0;
		}
		r = e_thing_quality(&t);
		l->counter = (uint8_t) (r < 0 ? 0 : r);
		l->state++;
		return 0;
	case 5:
		if (d->result < 0) {
			l->y = !l->y;
			l->state = 3;
			return 0;
		}
		l->state = 3;
		switch (l->counter & 0x1f) {
		case 1:
			l->x = 0;
			l->y = 0;
			break;
		case 2:
			l->state = 2;
			push(i, K_PAUSE, 15, -1);
			break;
		case 3:
			l->state = 2;
			push(i, K_PAUSE, range(45, 90), -1);
			cur(d)->state = 255;        /* the pause after the sitting: 255 + 1 wraps to 0 */
			push(i, K_SIT, -1, -1);
			break;
		case 4:
			l->state = 2;
			{
				static const uint8_t flowers[5] = { 1, 2, 3, 6, 7 };
				push(i, K_PAY_RESPECTS, T_TOMBSTONE, TF(999, flowers[rnd(5)]));
			}
			break;
		case 5:
			POST(i, P(F_STAND), WAIT(2), P(F_BEND), WAIT(2), P(F_KNEEL), WAIT(20), P(F_BEND), WAIT(2),
				P(F_STAND), WAIT(2));
			l->state = 3;
			break;
		case 6:
			l->state = 2;
			push(i, K_LOITER, -1, -1);
			cur(d)->state = 1;
			break;
		case 7:
		case 8: {
			int w = d->dir * 2;
			uint8_t s[] = { S_POSE, F_STAND, S_WAIT, 2, S_FACE,
				(uint8_t) ((w + ((l->counter & 0x1f) == 7 ? 6 : 2)) & 7), S_WAIT, 2, S_FACE,
				(uint8_t) ((w + 4) & 7), S_WAIT, 2 };
			post(i, s, sizeof s);
			l->state = 3;
			break;
		}
		case 9:
		case 10:
			l->state = 2;
			push(i, (l->counter & 0x1f) == 9 ? K_HOR_PACE : K_VER_PACE, -1, -1);
			cur(d)->state = 1;
			break;
		case 11:
			if (chance(2))
				l->y = !l->y;
			break;
		case 12:
			if (chance(2))
				patrol_next(l);
			break;
		case 13:
			l->state = 20;
			break;
		case 14:
			l->state = 2;
			push(i, K_CHECK_AREA, 1, -1);
			break;
		case 16:
			POST(i, P(F_STAND), WAIT(2), P(F_BEND), WAIT(2), P(F_STAND), WAIT(2));
			l->state = 3;
			break;
		case 17:
			POST(i, P(F_BEND), WAIT(2), P(F_STAND), WAIT(2));
			l->state = 3;
			break;
		case 18:
			l->state = 30;
			break;
		case 19:
			/* the patrollers waiting at a marker go on */
			for (int k = 0; k < nnpc; k++)
				if (doing[k].depth && cur(&doing[k])->kind == K_PATROL && cur(&doing[k])->state == 30)
					cur(&doing[k])->state++;
			break;
		case 22:
			POST(i, P(F_READY), P(F_RAISE1), P(F_EXTEND1), P(F_THRUST1), P(F_READY), P(F_STAND));
			l->state = 3;
			break;
		case 23:
			POST(i, P(F_READY), P(F_RAISE2), P(F_EXTEND2), P(F_THRUST2), P(F_READY), P(F_STAND));
			l->state = 3;
			break;
		case 24:
			l->state = 2;
			push(i, K_READ, -1, -1);
			break;
		case 25:
			if (chance(2)) {
				l->x = 0;
				l->y = 0;
			}
			break;
		}
		return 0;
	case 20:
		push(i, K_READY_HAND, 623, 1);
		return 0;
	case 21: {
		/* the hammer (its sound, 45) a few times */
		uint8_t s[] = { S_POSE, F_READY, S_WAIT, 2, S_POSE, F_RAISE1, S_WAIT, 2, S_POSE, F_OUT,
			S_SOUND, 45, S_WAIT, 2, S_POSE, F_READY, S_WAIT, 2, S_LOOP, (uint8_t) range(0, 2) };
		post(i, s, sizeof s);
		return 0;
	}
	case 22:
	case 31:
		l->state = 3;
		return 0;
	case 30:
		d->wait = 10 * TICK_BLANKS;     /* till another patroller's marker says go on */
		return 0;
	case 40:
		push(i, K_LOITER, 40, -1);
		cur(d)->state = 1;
		return 0;
	case 41:
		l->state = 40;
		return 0;
	}
	return 0;
}

/* ---- the kinds that carry and make things ---- */

/* A diner (eating at the inn, sitting) within 25 cells of waiter i with no serving spec ahead,
 * room ahead for one, and a free cell to one side to serve from (FindUnservedDiner): -1 for none. */
static int unserved_diner(int i, int spec)
{
	uint16_t type = SPEC_TYPE(spec), wtf = e_walk_frame(npc[i].tf & 0x3ff, 2, 0);
	struct EThing t;

	for (int k = 0; k < nnpc; k++) {
		struct Doing *e = &doing[k];
		if (k == i || k == avatar || e->depth == 0 || e->level[0].kind != K_EAT_INN || e->pose != F_SIT
			|| far_of(npc[i].x, npc[i].y, npc[k].x, npc[k].y) > 25)
			continue;
		int w = e->dir * 2, ax = npc[k].x + way_x[w], ay = npc[k].y + way_y[w];
		if (e_things(type, (int16_t) ax, (int16_t) ay, (int16_t) ax, (int16_t) ay, &t, 1)
			&& (SPEC_FRAME(spec) < 0 || (t.tf >> 10 & 31) == SPEC_FRAME(spec)))
			continue;
		if (!e_can_stand(type, (int16_t) ax, (int16_t) ay, (uint8_t) (npc[k].z + (type == T_PLATE ? 2 : 3))))
			continue;
		for (int side = 6; side <= 10; side += 4) {
			int sw = (w + side) & 7;
			if (e_can_stand(wtf, (int16_t) (npc[k].x + way_x[sw]), (int16_t) (npc[k].y + way_y[sw]), npc[i].z))
				return k;
		}
	}
	return -1;
}

/* A walk to the cell beside x, y to the left or right of one facing way w (8: any side), as the
 * original's WalkBesideItem: what start_path gives, 0 also when beside it already (with the state
 * moved past the walk), 2 when no cell is free. */
static int walk_beside(int i, int x, int y, int w)
{
	struct Doing *d = &doing[i];
	uint16_t tf = e_walk_frame(npc[i].tf & 0x3ff, 2, 0);
	int tx, ty, r;

	if (far_of(npc[i].x, npc[i].y, x, y) == 1 && (npc[i].x == x || npc[i].y == y)) {
		cur(d)->state++;        /* no walk: as if it had ended */
		d->result = 0;
		return 0;
	}
	if (w == 8) {
		int k;
		for (k = 2; k < 10; k += 2)
			if (e_can_stand(tf, (int16_t) (x + way_x[k & 7]), (int16_t) (y + way_y[k & 7]), npc[i].z))
				break;
		if (k == 10)
			return 2;
		tx = x + way_x[k & 7];
		ty = y + way_y[k & 7];
		w = (k + 4) & 7;
	} else if (e_can_stand(tf, (int16_t) (x + way_x[(w + 6) & 7]), (int16_t) (y + way_y[(w + 6) & 7]), npc[i].z)) {
		d->value = 0;
		tx = x + way_x[(w + 6) & 7];
		ty = y + way_y[(w + 6) & 7];
	} else if (e_can_stand(tf, (int16_t) (x + way_x[(w + 2) & 7]), (int16_t) (y + way_y[(w + 2) & 7]), npc[i].z)) {
		d->value = 1;
		tx = x + way_x[(w + 2) & 7];
		ty = y + way_y[(w + 2) & 7];
	} else
		return 2;
	r = start_path(i, tx, ty, 0, 100);
	if (r == 0)
		d->face8 = (uint8_t) w;
	return r;
}

/* A serving set on the table ahead of the diner beside the waiter (SetDownServing): a plate on the
 * table top, food on the plate. */
static void set_down_serving(int i, int spec)
{
	static const uint8_t plates[2] = { 4, 5 };
	static const uint8_t foods[17] = { 0, 2, 3, 6, 9, 11, 12, 15, 16, 17, 19, 24, 25, 27, 29, 30, 31 };
	uint16_t type = SPEC_TYPE(spec);
	int frame = type == T_PLATE ? plates[rnd(2)] : type == T_FOOD ? foods[rnd(17)] : SPEC_FRAME(spec);
	int w = (doing[i].dir * 2 + (doing[i].value ? 7 : 1)) & 7;
	int x = npc[i].x + way_x[w], y = npc[i].y + way_y[w], z = npc[i].z + (type == T_PLATE ? 0 : 1) + 2;
	struct EThing t;

	if (e_things(type, (int16_t) x, (int16_t) y, (int16_t) x, (int16_t) y, &t, 1))
		return;
	if (e_can_stand(type, (int16_t) x, (int16_t) y, (uint8_t) z))
		e_thing_add((uint16_t) (type | clamp_frame(type, frame < 0 ? 0 : frame) << 10), (int16_t) x,
			(int16_t) y, (uint8_t) z, NULL);
}

/* An item spec within 25 cells with no one beside it but the waiter and a side free to reach
 * (FindItemToClear): 1, into t. */
static int item_to_clear(int i, int spec, struct EThing *t)
{
	static struct EThing found[48];
	uint16_t tf = e_walk_frame(npc[i].tf & 0x3ff, 2, 0);
	int n = e_things(SPEC_TYPE(spec), (int16_t) (npc[i].x - 25), (int16_t) (npc[i].y - 25),
		(int16_t) (npc[i].x + 25), (int16_t) (npc[i].y + 25), found, 48);

	for (int k = 0; k < n; k++) {
		int busy = 0, w;
		if (SPEC_FRAME(spec) >= 0 && (found[k].tf >> 10 & 31) != SPEC_FRAME(spec))
			continue;
		for (w = 0; w < 8 && !busy; w += 2) {
			int x = found[k].x + way_x[w], y = found[k].y + way_y[w];
			busy = me_x == x && me_y == y;
			for (int s = 1; s < E_MOVERS && !busy; s++)
				busy = slot_npc[s] >= 0 && slot_npc[s] != i && npc[slot_npc[s]].x == x && npc[slot_npc[s]].y == y;
		}
		if (busy)
			continue;
		for (w = 0; w < 8; w += 2)
			if (e_can_stand(tf, (int16_t) (found[k].x + way_x[w]), (int16_t) (found[k].y + way_y[w]), npc[i].z)) {
				*t = found[k];
				return 1;
			}
	}
	return 0;
}

/* The item spec in the cell NPC i faces taken away (RemoveItemAhead). */
static void remove_ahead(int i, int spec)
{
	struct EThing t[4];
	int w = doing[i].dir * 2, x = npc[i].x + way_x[w], y = npc[i].y + way_y[w];
	int n = e_things(SPEC_TYPE(spec), (int16_t) x, (int16_t) y, (int16_t) x, (int16_t) y, t, 4);

	for (int k = 0; k < n; k++)
		if (SPEC_FRAME(spec) < 0 || (t[k].tf >> 10 & 31) == SPEC_FRAME(spec)) {
			e_thing_remove(&t[k]);
			return;
		}
}

/* Waiter (RunWaiterSchedule): plates and then food served to diners at the inn, tableware set
 * out, the cauldron stirred, plates and food cleared away. */
static int waiter(int i)
{
	static const uint16_t types[5] = { 944, 388, 616, 681, 628 };   /* pot, utensils, bottle, jar, cup */
	static const uint16_t tables[2] = { 1003, 1018 };
	static const uint16_t places[3] = { 1003, 1018, 872 };          /* two tables and a stove */
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t;
	int k, r;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		if (chance(3)) {
			l->state = 0;
			push(i, K_CHECK_AREA, 1, -1);
		} else {
			l->state = chance(2) ? 10 : (uint8_t) ((rnd(3) + 2) * 10);
			l->x = 0;
		}
		return 0;
	case 10:
		if (planned || searched) {
			d->wait = 1;
			return 0;
		}
		searched = 1;
		if (l->x == 0)
			l->x = T_PLATE;
		k = unserved_diner(i, l->x);
		if (k >= 0) {
			r = walk_beside(i, npc[k].x, npc[k].y, doing[k].dir * 2);
			if (r == 0 && l->state == 10)
				l->state++;
			else if (r == 1)
				d->wait = 1;
		} else if (l->x == T_PLATE)
			l->x = T_FOOD;
		else
			l->state = 1;
		return 0;
	case 11:
		l->state++;
		return 0;
	case 12:
		if (d->result < 0)
			l->state = 1;
		else {
			face(i, d->face8);
			POST(i, WAIT(0));
			return show(i);
		}
		return 0;
	case 13:
		if (chance(3)) {
			bark(i, 27, 5);             /* "Can I help thee?", "What wilt thou have?" */
			POST(i, WAIT(15), P(F_READY), WAIT(2));
		}
		else
			POST(i, P(F_READY), WAIT(2));
		return 0;
	case 14:
		set_down_serving(i, l->x);
		POST(i, P(F_READY), WAIT(2), P(F_STAND), WAIT(2));
		l->state = 10;
		return 0;
	case 20:
		l->y = (int16_t) types[rnd(5)];
		push(i, K_MOVE_ITEM, l->y, l->y == 944 ? places[rnd(3)] : tables[rnd(2)]);
		return 0;
	case 21:
	case 32:
		l->state = 1;
		return 0;
	case 30:
		push(i, K_GOTO_ITEM, 995, -1);
		return 0;
	case 31:
		if (d->result < 0)
			l->state = 1;
		else {
			uint8_t s[4] = { S_FACE, d->face8, S_WAIT, (uint8_t) range(10, 20) };
			post(i, s, 4);
		}
		return 0;
	case 40:
		if (planned || searched) {
			d->wait = 1;
			return 0;
		}
		searched = 1;
		if (l->x == 0)
			l->x = T_FOOD;
		if (item_to_clear(i, l->x, &t) && (r = walk_beside(i, t.x, t.y, 8)) != 2) {
			if (r == 1) {
				d->wait = 1;
				return 0;
			}
			l->counter = t.z;
			if (l->state == 40)
				l->state++;
		} else if (l->x == T_FOOD)
			l->x = T_PLATE;
		else
			l->state = 1;
		return 0;
	case 41:
		l->state++;
		return 0;
	case 42:
		face(i, d->face8);
		if (l->counter >= 2)
			POST(i, P(F_STAND), WAIT(1), P(F_READY), WAIT(2));
		else
			POST(i, P(F_STAND), WAIT(2), P(F_BEND), WAIT(2));
		return show(i);
	case 43:
		/* a plate goes with the food on it */
		if (l->x == T_PLATE)
			remove_ahead(i, T_FOOD);
		remove_ahead(i, l->x);
		if (l->counter >= 2)
			POST(i, P(F_READY), WAIT(1), P(F_STAND), WAIT(2));
		else
			POST(i, P(F_BEND), WAIT(2), P(F_STAND), WAIT(2));
		return 0;
	case 44:
		l->state = 40;
		return 0;
	}
	return 0;
}

/* Farm (RunFarmSchedule): working the crops (a knife or scythe), each now and then cut. */
static int farm(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		push(i, K_READY_HAND, chance(2) ? 615 : 618, 1);
		return 0;
	case 2:
		d->value = 0;
		l->state++;
		return 0;
	case 3:
		push(i, K_GOTO_ITEM, TF(423, rnd(8) * 4 + rnd(3)), -1);
		return 0;
	case 4:
		if (d->result < 0) {
			if (chance(8))
				bark(i, 96, 3);         /* "Whew!  'Tis hot!", "We need rain..." */
			l->state = 3;
		} else if (chance(2))
			POST(i, P(F_READY), WAIT(1), P(F_RAISE1), WAIT(1), P(F_EXTEND1), WAIT(1), P(F_THRUST1), WAIT(2),
				P(F_READY));
		else
			POST(i, P(F_READY), WAIT(1), P(F_RAISE2), WAIT(1), P(F_EXTEND2), WAIT(1), P(F_THRUST2), WAIT(2),
				P(F_READY));
		return 0;
	case 5:
		if (chance(4)) {
			/* crops come in fours of frames: these to the last of theirs */
			int w = d->dir * 2, x = npc[i].x + way_x[w], y = npc[i].y + way_y[w];
			if (e_things(423, (int16_t) x, (int16_t) y, (int16_t) x, (int16_t) y, &t, 1))
				e_thing_set(&t, (uint16_t) (t.tf | 3u << 10));
			l->state = 2;
		} else {
			if (d->value >= 5) {
				bark(i, 63, 3);         /* "Blast!", "Ouch - cut myself!" */
				d->value = 0;
			} else
				d->value++;
			l->state = 4;
		}
		return 0;
	}
	return 0;
}

/* Mine (RunMinerSchedule): a pick at lead or iron ore; the rock now and then cracks a frame
 * further, or an uncracked one gives way to a gold nugget or a gem. */
static int miner(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		push(i, K_READY_HAND, 624, 1);
		return 0;
	case 2:
		l->x = 0;
		l->state++;
		return 0;
	case 3:
		l->y = chance(2) ? 915 : 916;
		push(i, K_GOTO_ITEM, TF(l->y, 0), -1);
		return 0;
	case 4:
		if (d->result < 0) {
			if (chance(5)) {
				set_kind(i, K_LOITER);
				cur(d)->state = 1;
			} else
				l->state = 3;
		} else if (chance(2))
			POST(i, P(F_READY), WAIT(1), P(F_RAISE1), WAIT(1), P(F_EXTEND1), WAIT(1), P(F_THRUST1), SOUND(4),
				WAIT(1), P(F_READY));
		else
			POST(i, P(F_READY), WAIT(1), P(F_RAISE2), WAIT(1), P(F_EXTEND2), WAIT(1), P(F_THRUST2), SOUND(4),
				WAIT(1), P(F_READY));
		return 0;
	case 5:
		l->state = 4;
		if (chance(4)) {
			int w = d->dir * 2, x = npc[i].x + way_x[w] * 3, y = npc[i].y + way_y[w] * 3;
			if (!e_things((uint16_t) l->y, (int16_t) x, (int16_t) y, (int16_t) x, (int16_t) y, &t, 1)) {
				l->state = 2;
				return 0;
			}
			int frame = t.tf >> 10 & 31;
			if (frame == 0 && chance(10)) {
				uint16_t found = chance(2) ? 645 : 760;
				if (e_thing_remove(&t))
					e_thing_add(found, t.x, t.y, t.z, NULL);
				if (chance(2))
					bark(i, 69, 3);     /* "Eureka!", "I am rich!" */
				l->state = 2;
				return 0;
			}
			frame = clamp_frame((uint16_t) l->y, frame + 1);
			e_thing_set(&t, (uint16_t) ((t.tf & ~(31u << 10)) | (uint16_t) frame << 10));
			if (frame == 3) {
				l->state = 2;
				return 0;
			}
			l->x = 0;
		} else if (l->x >= 5) {
			bark(i, 66, 3);             /* "Still no gold!", "Whew!" */
			l->x = 0;
		} else
			l->x++;
		return 0;
	}
	return 0;
}

/* Blacksmith (RunBlacksmithSchedule): a sword blank heated in the firepit (the bellows worked),
 * hammered on the anvil, quenched in the trough, the tools put back. */
static int smith(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t, pit;
	int found, k;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		if (chance(3)) {
			l->state = 0;
			push(i, K_CHECK_AREA, 1, -1);
		} else
			push(i, K_MOVE_ITEM, TF(668, 0), 739);
		return 0;
	case 2:
		push(i, K_GOTO_ITEM, 431, -1);
		return 0;
	case 3:
		if (d->result < 0) {
			l->state = 1;
			return 0;
		}
		/* the bellows worked while the firepit and the blank heat up */
		POST(i, P(F_STAND), WAIT(2), P(F_UP), WAIT(2), P(F_BEND), WAIT(2), P(F_UP), WAIT(2), P(F_STAND),
			WAIT(2), S_LOOP, 7);
		found = nearest(431, npc[i].x, npc[i].y, 5, 0, 15, -1, &t);
		THING(&t, found, I_FRAME, 0, I_WAIT, 2, I_FRAME, 1, I_WAIT, 2, I_SOUND, 47, I_FRAME, 2, I_WAIT, 2,
			I_FRAME, 1, I_WAIT, 2, I_FRAME, 0, I_WAIT, 2, I_LOOP, 7);
		found = nearest(739, npc[i].x, npc[i].y, 10, 0, 15, -1, &pit);
		THING(&pit, found, I_WAIT, 34, I_NEXT_MAX, 0, I_WAIT, 29, I_NEXT_MAX, 0, I_WAIT, 29, I_NEXT_MAX, 0,
			I_WAIT, 45, I_PREV_MIN, 0, I_WAIT, 60, I_PREV_MIN, 0, I_WAIT, 105, I_PREV_MIN, 0);
		found = found ? nearest(668, pit.x, pit.y, 10, 0, 15, -1, &t)
			: nearest(668, npc[i].x, npc[i].y, 10, 0, 15, -1, &t);
		THING(&t, found, I_WAIT, 34, I_NEXT_MAX, 0, I_MARK, 0, I_WAIT, 14, I_NEXT_MAX, 0, I_LOOP, 3);
		return show(i);
	case 4:
		push(i, K_READY_HAND, 994, 1);
		return 0;
	case 5:
		push(i, K_MOVE_ITEM, 668, 991);
		return 0;
	case 6:
		if (d->result < 0)
			l->state = 1;
		else
			push(i, K_READY_HAND, 623, 1);
		return 0;
	case 7:
		push(i, K_GOTO_ITEM, 991, -1);
		return 0;
	case 8:
		POST(i, P(F_READY), WAIT(2), P(F_RAISE1), WAIT(2), P(F_OUT), SOUND(45), WAIT(2), P(F_READY), WAIT(2),
			S_LOOP, 2);
		found = nearest(668, npc[i].x, npc[i].y, 10, 0, 15, -1, &t);
		THING(&t, found, I_WAIT, 8, I_PREV_MIN, 0, I_LOOP, 2);
		return 0;
	case 9:
		if (nearest(719, npc[i].x, npc[i].y, 25, 0, 15, -1, &t) && (t.tf >> 10 & 31) == 0)
			push(i, K_FILL_TROUGH, -1, -1);
		else
			l->state++;
		return 0;
	case 10:
		push(i, K_GRAB_ITEM, 668, -1);
		return 0;
	case 11:
		if (d->result < 0)
			l->state = 1;
		else
			push(i, K_GOTO_ITEM, 719, -1);
		return 0;
	case 12:
		if (d->result < 0) {
			l->state = 1;
			return 0;
		}
		POST(i, P(F_STAND), WAIT(2), P(F_UP), WAIT(2), P(F_BEND), WAIT(2), P(F_UP), WAIT(2), P(F_STAND),
			WAIT(2), S_LOOP, 2);
		found = nearest(719, npc[i].x, npc[i].y, 5, 0, 15, -1, &t);
		THING(&t, found, I_WAIT, 7, I_SOUND, 46, I_WAIT, 15, I_SOUND, 46, I_WAIT, 15, I_SOUND, 46,
			I_PREV_MIN, 0);
		return 0;
	case 13:
		k = held_find(i, 668);
		if (k >= 0)
			d->held[k] = 668;   /* cooled: frame 0 */
		l->state++;
		return 0;
	case 14:
		push(i, K_MOVE_ITEM, 623, 1003);
		return 0;
	case 15:
		push(i, K_MOVE_ITEM, 994, 1003);
		return 0;
	case 16:
		l->state = 1;
		return 0;
	}
	return 0;
}

/* Bake (RunBakeSchedule): kitchen things set out, a wait at the hearth, the bread there taken to a
 * table, dough made from flour and kneaded and put in the hearth, the dough in it baked. */
static int bake(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t, hearth;
	int k;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		if (!chance(4))
			l->state = (uint8_t) ((rnd(6) + 1) * 10);
		return 0;
	case 10:
		push(i, K_MOVE_ITEM, TF(863, rnd(e_shape_frames(863) > 0 ? e_shape_frames(863) : 1)),
			chance(2) ? 1003 : 1018);
		return 0;
	case 11:
	case 22:
	case 61:
		l->state = 1;
		return 0;
	case 20:
	case 31:
		push(i, K_GOTO_ITEM, 831, -1);
		return 0;
	case 21: {
		uint8_t s[2] = { S_WAIT, (uint8_t) range(12, 20) };
		post(i, s, 2);
		return 0;
	}
	case 30:
	case 50:
		if (!nearest(831, npc[i].x, npc[i].y, 25, 0, 15, -1, &hearth)) {
			set_kind(i, K_LOITER);
			cur(d)->state = 1;
			return 0;
		}
		k = e_things(l->state == 30 ? T_FOOD : 658, (int16_t) (hearth.x - 1), hearth.y, (int16_t) (hearth.x - 1),
			hearth.y, &t, 1);
		if (l->state == 30) {
			l->state = k ? 31 : 1;
			return 0;
		}
		if (k && e_thing_remove(&t)) {
			static const uint8_t baked[6] = { 0, 2, 3, 4, 5, 6 };
			e_thing_add((uint16_t) (T_FOOD | baked[rnd(6)] << 10), t.x, t.y, t.z, NULL);
		}
		l->state = 1;
		return 0;
	case 32:
		if (d->result < 0)
			l->state = 1;
		else
			push(i, K_MOVE_ITEM, T_FOOD, 633);
		return 0;
	case 33:
		if (d->result < 0)
			while ((k = held_find(i, T_FOOD)) >= 0)
				d->held[k] = 0;
		l->state = 1;
		return 0;
	case 40:
		push(i, K_GOTO_ITEM, TF(863, 13), -1);
		return 0;
	case 41:
		POST(i, P(F_STAND), WAIT(2), P(F_BEND), WAIT(2));
		return 0;
	case 42:
		POST(i, P(F_BEND), WAIT(2), P(F_STAND), WAIT(2));
		held_add(i, 863);
		return 0;
	case 43:
		push(i, K_DROP_ITEM, 863, chance(2) ? 1003 : 1018);
		return 0;
	case 44:
		push(i, K_GRAB_ITEM, TF(863, 0), -1);
		return 0;
	case 45:
		if ((k = held_find(i, TF(863, 0))) >= 0)
			d->held[k] = 0;
		held_add(i, 658);
		l->state++;
		return 0;
	case 46:
		push(i, K_DROP_ITEM, TF(658, 0), chance(2) ? 1003 : 1018);
		return 0;
	case 47: {
		int w = d->dir * 2, x = npc[i].x + way_x[w], y = npc[i].y + way_y[w];
		POST(i, P(F_STAND), WAIT(8), P(F_READY), WAIT(5), P(F_STAND), WAIT(4), P(F_READY), WAIT(5),
			P(F_STAND), WAIT(3));
		k = e_things(658, (int16_t) x, (int16_t) y, (int16_t) x, (int16_t) y, &t, 1);
		THING(&t, k, I_WAIT, 10, I_NEXT, 0, I_WAIT, 10, I_NEXT, 0);
		return 0;
	}
	case 48:
		push(i, K_MOVE_ITEM, TF(658, 2), 831);
		return 0;
	case 49:
		if (d->result < 0 && (k = held_find(i, 658)) >= 0)
			d->held[k] = 0;
		l->state = 1;
		return 0;
	case 60:
		push(i, K_CHECK_AREA, 1, -1);
		return 0;
	}
	return 0;
}

/* Sew (RunSewSchedule): wool spun into thread at the wheel, the thread woven into cloth at the
 * loom, the cloth cut into clothes with shears. */
static int sew(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t;
	int k, found;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		if (chance(3)) {
			l->state = 0;
			push(i, K_CHECK_AREA, 1, -1);
		} else
			push(i, K_GRAB_ITEM, 653, -1);
		return 0;
	case 2:
		push(i, K_DROP_ITEM, 653, -1);
		return 0;
	case 3:
		push(i, K_SIT, 651, -1);
		return 0;
	case 4:
	case 10:
	case 14:
	case 16:
		if (d->result < 0) {
			set_kind(i, K_LOITER);
			cur(d)->state = 1;
			return 0;
		}
		if (l->state == 4)
			l->state++;
		else if (l->state == 10) {
			found = nearest(261, npc[i].x, npc[i].y, 5, 0, 15, -1, &t);
			THING(&t, found, I_SOUND, 102, I_NEXT, 0, I_NEXT, 0, I_NEXT, 0, I_NEXT, 0, I_NEXT, 0, I_NEXT, 0,
				I_NEXT, 0, I_NEXT, 0, I_LOOP, 6);
			POST(i, WAIT(52));
		} else if (l->state == 14)
			push(i, K_READY_HAND, 698, 1);
		else
			POST(i, P(F_RAISE1), P(F_RAISE1), P(F_EXTEND1), P(F_EXTEND1), P(F_THRUST1), P(F_THRUST1),
				P(F_RAISE1), P(F_RAISE1), P(F_EXTEND1), P(F_EXTEND1), P(F_THRUST1), P(F_THRUST1));
		return 0;
	case 5:
		POST(i, WAIT(40));
		found = nearest(651, npc[i].x, npc[i].y, 5, 0, 15, -1, &t);
		THING(&t, found, I_SOUND, 97, I_NEXT, 0, I_LOOP, 39);
		return 0;
	case 6:
		held_add(i, 654);
		l->state++;
		return 0;
	case 7:
		push(i, K_DROP_ITEM, 654, -1);
		return 0;
	case 8:
		if (d->result < 0)
			l->state++;
		else
			push(i, K_GRAB_ITEM, 654, -1);
		return 0;
	case 9:
		push(i, K_GOTO_ITEM, 261, -1);
		return 0;
	case 11:
		held_add(i, (uint16_t) (851 | rnd(5) << 10));
		if ((k = held_find(i, 654)) >= 0)
			d->held[k] = 0;
		l->state++;
		return 0;
	case 12:
		push(i, K_DROP_ITEM, 851, -1);
		return 0;
	case 13:
		push(i, K_MOVE_ITEM, 851, 971);
		return 0;
	case 15:
		push(i, K_GOTO_ITEM, 851, -1);
		return 0;
	case 17: {
		int w = d->dir * 2, x = npc[i].x + way_x[w], y = npc[i].y + way_y[w];
		if (e_things(851, (int16_t) x, (int16_t) y, (int16_t) x, (int16_t) y, &t, 1) && e_thing_remove(&t)) {
			e_thing_add(738, t.x, t.y, t.z, NULL);
			held_add(i, (uint16_t) (851 | (rnd(5) + 5) << 10));
			l->state++;
		} else {
			set_kind(i, K_LOITER);
			cur(d)->state = 1;
		}
		return 0;
	}
	case 18:
		push(i, K_DROP_ITEM, 851, -1);
		return 0;
	case 19:
		push(i, K_GRAB_ITEM, 738, -1);
		return 0;
	case 20:
		push(i, K_MOVE_ITEM, 738, chance(2) ? 971 : 890);
		return 0;
	case 21:
		if (d->result < 0)
			while ((k = held_find(i, 738)) >= 0)
				d->held[k] = 0;
		push(i, K_GRAB_ITEM, 851, -1);
		return 0;
	case 22:
		if ((k = held_find(i, 851)) >= 0)
			d->held[k] = 0;
		l->state++;
		return 0;
	case 23:
		push(i, K_DROP_ITEM, 698, 890);
		return 0;
	case 24:
		l->state = 1;
		return 0;
	}
	return 0;
}

/* Lab work (RunLabSchedule): reading, then a potion taken to the cauldron, stirred, and put on a
 * table. */
static int lab(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	struct EThing t;
	int found;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		push(i, K_READ, -1, -1);
		return 0;
	case 2:
		if (chance(3))
			push(i, K_CHECK_AREA, 1, -1);
		else
			l->state++;
		return 0;
	case 3:
		push(i, K_GRAB_ITEM, TF(340, rnd(8)), 1);
		return 0;
	case 4:
		if (d->result < 0)
			l->state = 1;
		else
			push(i, K_GOTO_ITEM, 995, -1);
		return 0;
	case 5:
		if (d->result < 0) {
			l->state = 1;
			return 0;
		}
		POST(i, P(F_STAND), WAIT(2), P(F_BEND), WAIT(2));
		if (chance(2)) {
			found = nearest(995, npc[i].x, npc[i].y, 1, 0, 15, -1, &t);
			uint8_t s[] = { I_WAIT, 6, I_FRAME, (uint8_t) range(1, 4), I_WAIT, (uint8_t) range(40, 130),
				I_FRAME, 0 };
			post_thing(&t, s, sizeof s, found);
		}
		return 0;
	case 6:
		POST(i, P(F_BEND), WAIT(2), P(F_STAND), WAIT(2));
		return 0;
	case 7:
		push(i, K_DROP_ITEM, 340, rnd(2) ? 1018 : 1003);
		return 0;
	case 8:
		l->state = chance(4) ? 1 : 2;
		return 0;
	}
	return 0;
}

/* Thief (RunThiefSchedule): follows the avatar about, and now and then sidles up to it: beside
 * it in its sight, a greeting, and the first gold of the avatar's (coins, nuggets, bars: 644-646)
 * into its own. */
static int thief(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		if (far_of(npc[i].x, npc[i].y, me_x, me_y) > 8) {
			if (!path_next_to(i, avatar, 100))
				l->state = 3;
		} else
			l->state = chance(5) ? 2 : 3;
		return 0;
	case 2:
		if (!path_next_to(i, avatar, 100))
			l->state = 1;
		else if (far_of(npc[i].x, npc[i].y, me_x, me_y) <= 2
			&& e_clear_line(npc[i].x, npc[i].y, (uint8_t) (npc[i].z + 2), me_x, me_y, (uint8_t) (npc[avatar].z + 2))) {
			bark(i, 16, 4);             /* "Nice weather today.", "Good day." */
			POST(i, WAIT(15));
			for (int h = e_held_find(E_HELD_ON(0), -1, -1, -1, -1); h >= 0; h = e_held_find(E_HELD_ON(0), -1, -1, -1, h)) {
				int t = e_held_tf(h) & 0x3ff;
				if (t >= 644 && t <= 646) {
					e_held_place(h, E_HELD_ON(npc[i].number), 255);   /* (picked) */
					break;
				}
			}
		}
		return 0;
	case 3:
		d->value = 0;
		l->state++;
		return 0;
	case 4: {
		int r = path_about(i, me_x, me_y, 8, 8, npc[i].z, 100);
		if (r == 0)
			l->state++;
		else if (r == 2 && d->value++ > 3)
			l->state = 1;
		return 0;
	}
	case 5:
		if (far_of(npc[i].x, npc[i].y, me_x, me_y) > 8) {
			stop_walk(i);       /* (the avatar gone on: after it) */
			l->state = 1;
		}
		return 0;
	case 6: {
		uint8_t s[2] = { S_WAIT, (uint8_t) range(5, 10) };
		post(i, s, 2);
		l->state = 1;
		return 0;
	}
	}
	return 0;
}

/* Graze (RunGrazeSchedule): wanders within 7 cells of where it began, standing, raising and
 * lowering its head between. */
static int graze(int i)
{
	struct Doing *d = &doing[i];
	struct Level *l = cur(d);
	int r;

	switch (l->state) {
	case 0:
		push(i, K_GOTO_PLACE, -1, -1);
		return 0;
	case 1:
		d->mark_x = npc[i].x;
		d->mark_y = npc[i].y;
		d->value = 0;
		l->state++;
		return 0;
	case 2:
		if (d->value > 2)
			l->state = 4;
		else if ((r = path_about(i, d->mark_x, d->mark_y, 7, 7, npc[i].z, 25)) == 0)
			l->state++;
		else if (r == 2)
			d->value++;
		return 0;
	case 4: {
		d->value = 0;
		uint8_t s[] = { S_POSE, F_STAND, S_WAIT, (uint8_t) range(2, 5), S_MARK, 0, S_POSE, F_UP, S_WAIT,
			(uint8_t) range(2, 5), S_POSE, F_OUT, S_WAIT, (uint8_t) range(2, 5), S_LOOP, (uint8_t) range(2, 5) };
		post(i, s, sizeof s);
		return 0;
	}
	case 5:
		l->state = 2;
		return 0;
	}
	return 0;
}

/* ---- running them ---- */

#ifndef E_TRACE_NPC
#define E_TRACE_NPC (-1)     /* (a test: -DE_TRACE_NPC=n traces NPC n's schedule from the start) */
#endif
int e_world_trace = E_TRACE_NPC;

static void trace(int i, const char *what)
{
	struct Doing *d = &doing[i];
	static uint8_t last_kind, last_state, last_depth;
	char text[160];
	int n = 0;

	if (npc[i].number != e_world_trace || (d->depth == last_depth && cur(d)->kind == last_kind
		&& cur(d)->state == last_state && what == NULL))
		return;
	last_kind = cur(d)->kind;
	last_state = cur(d)->state;
	last_depth = d->depth;
	n = snprintf(text, sizeof text, "npc %d at %d,%d,%d:", npc[i].number, npc[i].x, npc[i].y, npc[i].z);
	for (int k = 0; k < d->depth && n < 120; k++)
		n += snprintf(text + n, sizeof text - (size_t) n, " %d/%d", d->level[k].kind, d->level[k].state);
	snprintf(text + n, sizeof text - (size_t) n, " result %d%s%s\n", d->result, what ? " " : "",
		what ? what : "");
	eb_log(text);
}

int kind_tick(int i)
{
	struct Doing *d = &doing[i];

	if (d->depth)
		trace(i, NULL);
	if (d->pc < d->script_len)
		return run_script(i);
	d->script_len = 0;
	d->wait = TICK_BLANKS;
	if (d->depth == 0)
		set_kind(i, K_STAND);
	switch (cur(d)->kind) {
	case K_GOTO_PLACE: return goto_place(i);
	case K_GOTO_ITEM: return goto_item(i);
	case K_SIT: return sit(i);
	case K_PAUSE: return pause_kind(i);
	case K_READ: return read_kind(i);
	case K_PAY_RESPECTS: return pay_respects(i);
	case K_TAG: return tag(i);
	case K_FENCING: return fencing(i);
	case K_ARCHERY: return archery(i);
	case K_GRAB_ITEM: return grab_item(i);
	case K_DROP_ITEM: return drop_item(i);
	case K_MOVE_ITEM: return move_item(i);
	case K_FILL_BUCKET: return fill_bucket(i);
	case K_FILL_TROUGH: return fill_trough(i);
	/* not yet: these say they are done (READY_HAND: no weapon in hand, drawn; GOTO_REM_L: where
	 * it was is where it is) */
	case K_READY_HAND:
	case K_GOTO_REM_L:
		pop(i, 0);
		return 0;
	case K_CHECK_AREA: return check_area(i);
	case K_CHECK_LIGHT: return check_lights(i, 0);
	case K_CHECK_SHUTTERS: return check_lights(i, 1);
	case K_STAND: return stand_kind(i);
	case K_LOITER: return loiter(i);
	case K_WANDER: return wander(i);
	case K_SHOP: return shop(i);
	case K_SLEEP: return sleep_kind(i);
	case K_FOLLOW: return follow(i);
	case K_COMBAT: return combat_kind(i);
	case K_MAJOR_SIT: return major_sit(i);
	case K_EAT_INN: return eat_inn(i);
	case K_EAT: return eat(i);
	case K_DESK: return desk(i);
	case K_HOR_PACE:
	case K_VER_PACE: return pace(i);
	case K_HOUND: return hound(i);
	case K_ARREST: return arrest(i);
	case K_BOARD: return board(i);
	case K_TALK: return talk(i);
	case K_SHY: return shy(i);
	case K_DANCE: return dance(i);
	case K_PREACH: return preach(i);
	case K_KIDS: return kids(i);
	case K_DUEL: return duel(i);
	case K_PATROL: return patrol(i);
	case K_WAITER: return waiter(i);
	case K_WAIT:
		/* (the original's RunWaitSchedule: it stays where it is, till the usecode moves it) */
		d->wait = TICK_BLANKS * 4;
		return 0;
	case K_FARM: return farm(i);
	case K_MINER: return miner(i);
	case K_SMITH: return smith(i);
	case K_BAKE: return bake(i);
	case K_SEW: return sew(i);
	case K_LAB: return lab(i);
	case K_THIEF: return thief(i);
	case K_GRAZE: return graze(i);
	default:
		/* the kinds not done yet loiter */
		set_kind(i, K_LOITER);
		cur(d)->state = 1;
		return 0;
	}
}

void kind_walked(int i, int ok)
{
	struct Doing *d = &doing[i];

	d->result = (int16_t) (ok ? 0 : d->result == NEAR_WALK ? NEAR_BLOCKED : -1);
	trace(i, ok ? "walked" : "walk failed");
	if (cur(d)->kind == K_GOTO_PLACE)
		pop(i, d->result);
	else
		cur(d)->state++;
	d->wait = 1;
}

void kind_lost(int i)
{
	set_kind(i, K_WANDER);
	cur(&doing[i])->state = 1;
}

/* Out of bed (its cover back, back where it got in) or up from a chair. */
static void leave(int i)
{
	struct ENpc *p = &npc[i];
	struct Doing *d = &doing[i];

	if (d->cover.tf != 0) {
		e_thing_set(&d->cover, (uint16_t) (d->cover.tf - (1u << 10)));
		d->cover.tf = 0;
	}
	if (d->pose == F_LIE && (p->x != d->spot_x || p->y != d->spot_y || p->z != d->spot_z)
		&& (!in_near_window(d->spot_x, d->spot_y)
			|| e_can_stand(e_walk_frame(p->tf & 0x3ff, 2, 0), d->spot_x, d->spot_y, d->spot_z))) {
		p->x = d->spot_x;
		p->y = d->spot_y;
		p->z = d->spot_z;
	}
	d->script_len = 0;
	if (d->pose != F_STAND) {
		d->pose = F_STAND;
		show(i);
		int s = in_slot(i);
		if (s)
			e_mover_set(s, p->tf, p->x, p->y, p->z);
	}
}

void kind_period(int i, int kind)
{
	leave(i);
	set_kind(i, kind);
}

void kind_init(int i)
{
	struct Doing *d = &doing[i];
	if (i == 0) {
		/* (the world read anew: no leaders, no flankers) */
		for (int s = 0; s < 4; s++)
			leaders[s] = -1;
		for (int f = 0; f < FLANKERS; f++)
			flank[f].i = -1;
	}
	d->oppressor = -1;
	d->attack_mode = 0;
	int kind = npc[i].activity, pose = npc[i].tf >> 10 & 15;

	if (npc[i].number == 0)
		avatar = i;
	set_kind(i, kind);
	d->pose = (uint8_t) pose;
	d->spot_x = npc[i].x;
	d->spot_y = npc[i].y;
	d->spot_z = npc[i].z;
	/* in bed or sitting already, as the game was left */
	if (kind == K_SLEEP && pose == F_LIE)
		cur(d)->state = 7;
	else if (pose == F_SIT && (kind == K_MAJOR_SIT || kind == K_EAT_INN || kind == K_EAT
		|| kind == K_DESK))
		cur(d)->state = kind == K_MAJOR_SIT ? 3 : kind == K_EAT_INN ? 2 : kind == K_EAT ? 5 : 11;
	else
		d->pose = F_STAND;
}
