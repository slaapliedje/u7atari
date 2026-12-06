/* Routes (engine.h): an NPC's way to a place, planned as the original plans one.
 *
 * The original walks a straight line at the goal, a step at a time, the way that is most
 * straight, else along the longer axis, else the shorter. Where that is blocked it sends two
 * walkers along the obstacle from there, one keeping it on the left and one on the right, a step
 * each in turn, and takes the first that comes back nearer the goal than it has been and can step
 * straight at it (or reaches it). Waypoints are kept where a wall walker turns and where the
 * level changes. When the goal is higher up, it plans from the goal back (easier down stairs than
 * up), then turns the list round. Last it straightens the route: from each waypoint, the furthest
 * one a straight walk reaches, those between dropped; with a waypoint either side of each door
 * that walk goes through. While planning, doors are walked through as if open: the walk opens
 * them.
 *
 * Here routes are planned within the chunks the engine holds near the view (as the original's
 * collision grid covers only the world near the avatar).
 */
#include <string.h>

#include "engine.h"

/* the eight ways, from north clockwise */
static const int8_t way_x[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
static const int8_t way_y[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };

static int sign(int v) { return (v > 0) - (v < 0); }
static int mag(int v) { return v < 0 ? -v : v; }

int e_way_of(int dx, int dy)
{
	static const int8_t by_sign[3][3] = { { 7, 0, 1 }, { 6, -1, 2 }, { 5, 4, 3 } };

	return by_sign[sign(dy) + 1][sign(dx) + 1];
}

/* A walker: a shape where it is, where it is going, and how its last step went. */
struct Walker {
	const struct EBody *body;
	int16_t x, y;
	uint8_t z;
	int16_t tx, ty;
	uint8_t tz;
	uint8_t mode;               /* E_ROUTE_THROUGH, E_ROUTE_AVOID, E_ROUTE_STOP */
	uint8_t climbed, door;      /* the last step's level changed; it was into a door */
};

static int16_t win_x0, win_y0, win_x1, win_y1;
static uint32_t tried;          /* steps tried, counted (a plan is run so many at a time) */

/* A step way d: 1 when taken (or, stopping at doors, when a door is there: not moved). */
static int try_step(struct Walker *w, int d)
{
	int16_t x = w->x, y = w->y;
	uint8_t z = w->z;
	int nx = x + way_x[d], ny = y + way_y[d];

	w->climbed = w->door = 0;
	tried++;
	if (nx < win_x0 || nx > win_x1 || ny < win_y0 || ny > win_y1)
		return 0;
	int r = e_step_body(w->body, &x, &y, &z, way_x[d], way_y[d], w->mode != E_ROUTE_STOP);
	if (r == E_STEP_BLOCKED)
		return 0;
	if (r == E_STEP_DOOR) {
		w->door = 1;
		if (w->mode == E_ROUTE_AVOID)
			return 0;
		if (w->mode == E_ROUTE_STOP)
			return 1;
		/* through a shut door (it opens), but not over where its leaf will then be; an open
		 * one's leaf is in the way */
		if (e_open_door_at(w->body, x, y, z) || e_door_opens_onto(w->body, x, y, z))
			return 0;
	}
	w->climbed = z != w->z;
	w->x = x;
	w->y = y;
	w->z = z;
	return 1;
}

/* A step towards the goal: straight at it, else (going slantwise) along the longer axis, else the
 * shorter. The way taken, or -1 (none; or at the goal's cell). */
static int choose_step(struct Walker *w)
{
	int dx = w->tx - w->x, dy = w->ty - w->y;
	int d = e_way_of(dx, dy);

	if (d < 0)
		return -1;
	if (try_step(w, d))
		return d;
	if (dx != 0 && dy != 0) {
		int first = mag(dx) >= mag(dy) ? e_way_of(dx, 0) : e_way_of(0, dy);
		int second = mag(dx) >= mag(dy) ? e_way_of(0, dy) : e_way_of(dx, 0);
		if (try_step(w, first))
			return first;
		if (try_step(w, second))
			return second;
	}
	return -1;
}

static int at_goal(const struct Walker *w)
{
	return w->x == w->tx && w->y == w->ty && w->z == w->tz;
}

static int goal_distance(const struct Walker *w)
{
	int dx = mag(w->tx - w->x), dy = mag(w->ty - w->y);

	return dx > dy ? dx : dy;
}

/* A list of waypoints being made. */
struct List {
	struct EWay *way;
	int n, most;
};

static int add(struct List *l, int16_t x, int16_t y, uint8_t z)
{
	if (l->n >= l->most)
		return 0;
	l->way[l->n].x = x;
	l->way[l->n].y = y;
	l->way[l->n].z = z;
	l->n++;
	return 1;
}

static int add_at(struct List *l, const struct Walker *w)
{
	return add(l, w->x, w->y, w->z);
}

/* ---- a plan, which can be left after any step tried and gone on with later ----
 *
 * The original plans a route in one go. A step tried costs the Jaguar's 68000 about a twentieth
 * of a blank and a route up to a couple of hundred of them: ten blanks and more of one frame. So
 * what the plan's three loops hold is kept here, and it is run a number of tries at a time: all
 * of them (e_route_plan), or some (e_route_part), the rest at the next call. One plan at a time. */
enum {
	P_WALK,                     /* walking at the goal: the top of its loop */
	P_WALK_ON,                  /* its step (where it goes on, once off an obstacle met on another
	                             * level than the goal's) */
	P_WALL,                     /* two walkers along an obstacle, a step each in turn */
	P_FROM,                     /* straightening: from a waypoint */
	P_TO,                       /* a straight walk from it to a later one, the furthest first */
	P_ALONG                     /* that walk */
};

static struct EWay trail_way[2][E_ROUTE_WAYS], kept_way[E_ROUTE_WAYS], extra_way[8];

static struct {
	uint8_t active, stage;
	/* what was asked, and the chunks held then */
	uint16_t tf;
	int16_t x, y, tx, ty;
	uint8_t z, tz;
	int16_t limit;
	struct EWay *way;
	int16_t win[4];
	/* the walk at the goal */
	struct EBody body;
	struct List l;
	struct Walker w;
	int16_t count;
	int8_t tries, detour, last, saved, reversed;
	uint8_t gz;
	int16_t gx, gy;
	/* along an obstacle: whose step is next; where the walk goes on once off it */
	uint8_t side, after;
	struct List trail[2];
	struct Walker end[2];
	int8_t dir[2], turn[2];
	int16_t nearest[2];
	/* straightening */
	struct List kept, extra;
	int16_t i, j, next;
	struct Walker sw;
	int16_t px, py;
	uint8_t pz, in_door;
} pl;

/* From pl.w, blocked: two walkers along the obstacle, heading way at first, one turning right
 * round it (keeping it on its left) and one left, until one is nearer the goal than it has been
 * and can step straight at it, or reaches it (wall_step). 0 with no room to note where. */
static int wall_begin(int way)
{
	for (int i = 0; i < 2; i++) {
		pl.trail[i] = (struct List) { trail_way[i], 0, E_ROUTE_WAYS };
		pl.end[i] = pl.w;
		pl.dir[i] = (int8_t) way;
		pl.turn[i] = 0;
		pl.nearest[i] = (int16_t) (pl.w.z == pl.w.tz ? goal_distance(&pl.w) : 9999);
	}
	pl.side = 0;
	return add_at(&pl.l, &pl.w);
}

/* A step of walker i along the obstacle: 0 when it (or the two of them) gets nowhere; 1 when it
 * is off the obstacle: its turns on the list, and pl.w put where it left it; 2 to go on. */
static int wall_step(int i)
{
	struct Walker *e = &pl.end[i];
	int d = -1;

	/* the first way free, sweeping from a turn towards the wall round the other way */
	for (int j = 0; j < 8 && d < 0; j++) {
		int t = i == 0 ? (pl.dir[i] - pl.turn[i] + j) & 7 : (pl.dir[i] + pl.turn[i] - j) & 7;
		if (try_step(e, t))
			d = t;
	}
	if (d < 0)
		return 0;
	pl.count++;
	if (d != pl.dir[i] || e->climbed) {
		if (!add_at(&pl.trail[i], e))
			return 0;
		pl.dir[i] = (int8_t) d;
	}
	pl.turn[i] = (int8_t) ((pl.dir[i] & 1) + 1);
	struct Walker back = *e;
	int left = at_goal(e);
	if (!left && e->z == e->tz && goal_distance(e) <= pl.nearest[i]) {
		pl.nearest[i] = (int16_t) goal_distance(e);
		left = try_step(e, e_way_of(e->tx - e->x, e->ty - e->y)) && !e->climbed;
		if (!left)
			*e = back;
	}
	if (left) {
		/* off the wall: its trail (and the step off) onto the list, the walk on from there */
		if (!add_at(&pl.trail[i], e))
			return 0;
		for (int k = 0; k < pl.trail[i].n; k++)
			if (!add(&pl.l, pl.trail[i].way[k].x, pl.trail[i].way[k].y, pl.trail[i].way[k].z))
				return 0;
		pl.w.x = back.x;
		pl.w.y = back.y;
		pl.w.z = back.z;
		return 1;
	}
	/* the two met going different ways: round the obstacle, unless they only cross */
	if (pl.end[0].x == pl.end[1].x && pl.end[0].y == pl.end[1].y && pl.end[0].z == pl.end[1].z
		&& pl.dir[0] != pl.dir[1]) {
		int other = (pl.dir[1 - i] + 4) & 7, crossed = 0;
		for (int j = 0; j < 8 && !crossed; j++) {
			int t = i == 0 ? (pl.dir[i] - pl.turn[i] + j) & 7 : (pl.dir[i] + pl.turn[i] - j) & 7;
			if (t == other)
				return 0;
			back = *e;
			if (try_step(e, t)) {
				*e = back;
				crossed = 1;
			}
		}
		if (!crossed)
			return 0;
	}
	return 2;
}

/* A plan begun: 0 when there can be none (the goal beyond the chunks held, or not to be stood on). */
static int begin(uint16_t tf, int16_t x, int16_t y, uint8_t z, int16_t tx, int16_t ty, uint8_t tz,
	int limit, struct EWay *way)
{
	pl.active = 0;
	e_near_window(&win_x0, &win_y0, &win_x1, &win_y1);
	if (tx < win_x0 || tx > win_x1 || ty < win_y0 || ty > win_y1 || !e_can_stand(tf, tx, ty, tz))
		return 0;
	pl.tf = tf;
	pl.x = x;
	pl.y = y;
	pl.z = z;
	pl.tx = tx;
	pl.ty = ty;
	pl.tz = tz;
	pl.limit = (int16_t) limit;
	pl.way = way;
	pl.win[0] = win_x0;
	pl.win[1] = win_y0;
	pl.win[2] = win_x1;
	pl.win[3] = win_y1;
	pl.l = (struct List) { way, 0, E_ROUTE_WAYS };
	pl.kept = (struct List) { kept_way, 0, E_ROUTE_WAYS };
	pl.extra = (struct List) { extra_way, 0, 8 };
	pl.count = 0;
	pl.tries = pl.detour = pl.last = pl.saved = 0;
	/* up stairs: planned from the top down, turned round after */
	pl.reversed = tz > z;
	e_body(tf, &pl.body);
	pl.w = (struct Walker) { &pl.body, x, y, z, tx, ty, tz, E_ROUTE_THROUGH, 0, 0 };
	if (pl.reversed) {
		pl.w.x = tx; pl.w.y = ty; pl.w.z = tz;
		pl.w.tx = x; pl.w.ty = y; pl.w.tz = z;
	}
	pl.gx = pl.w.tx;
	pl.gy = pl.w.ty;
	pl.gz = pl.w.tz;
	if (!add_at(&pl.l, &pl.w))
		return 0;
	pl.stage = P_WALK;
	pl.active = 1;
	return 1;
}

/* The plan run on till `most` steps have been tried (and the few more of the one it is then
 * at): the count of waypoints, 0 (no route), or E_ROUTE_MORE. */
static int run(uint32_t most)
{
	uint32_t from = tried;
	struct Walker *w = &pl.w;
	struct List *l = &pl.l;

	for (;;) {
		if (tried - from >= most)
			return E_ROUTE_MORE;
		switch (pl.stage) {
		case P_WALK:
			if (at_goal(w)) {
				/* there: the goal the last waypoint, then straightened: the waypoints a
				 * straight walk can go past dropped, one put either side of each door such a
				 * walk goes through */
				if (!add(l, pl.gx, pl.gy, pl.gz))
					return 0;
				if (pl.reversed)
					for (int i = 0, j = l->n - 1; i < j; i++, j--) {
						struct EWay t = l->way[i];
						l->way[i] = l->way[j];
						l->way[j] = t;
					}
				pl.kept.n = 0;
				pl.i = 0;
				pl.stage = P_FROM;
				break;
			}
			if (pl.count > pl.limit)
				return 0;
			if (pl.detour) {
				/* on another level than the goal and stuck: on the way it was going, then along */
				if (pl.tries++ > 15)
					return 0;
				if (try_step(w, pl.saved))
					break;
				if (!add_at(l, w))
					return 0;
				pl.detour = 0;
				pl.tries = 0;
				pl.last = pl.saved;
				if (!wall_begin(pl.saved))
					return 0;
				pl.after = P_WALK_ON;
				pl.stage = P_WALL;
				break;
			}
			pl.stage = P_WALK_ON;
			break;
		case P_WALK_ON: {
			int prev = pl.last;
			pl.last = (int8_t) choose_step(w);
			pl.stage = P_WALK;
			if (pl.last < 0 && w->z != w->tz) {
				pl.detour = 1;
				pl.saved = (int8_t) prev;
				pl.last = (int8_t) prev;
				break;
			}
			if (pl.last >= 0) {
				pl.count++;
				if (w->climbed && !add_at(l, w))
					return 0;
			} else {
				int d = e_way_of(w->tx - w->x, w->ty - w->y);
				pl.last = (int8_t) d;
				if (!wall_begin(d))
					return 0;
				pl.after = P_WALK;
				pl.stage = P_WALL;
			}
			break;
		}
		case P_WALL: {
			if (pl.side == 0 && pl.count > pl.limit)
				return 0;
			int r = wall_step(pl.side);
			if (r == 0)
				return 0;
			if (r == 1)
				pl.stage = pl.after;
			else
				pl.side ^= 1;
			break;
		}
		case P_FROM:
			if (pl.i >= l->n - 1) {
				if (!add(&pl.kept, l->way[l->n - 1].x, l->way[l->n - 1].y, l->way[l->n - 1].z))
					return 0;
				memcpy(l->way, pl.kept.way, (size_t) pl.kept.n * sizeof *pl.kept.way);
				l->n = pl.kept.n;
				e_stats.routes_planned++;
				e_stats.route_steps += (uint32_t) pl.count;
				return l->n;
			}
			if (!add(&pl.kept, l->way[pl.i].x, l->way[pl.i].y, l->way[pl.i].z))
				return 0;
			pl.next = (int16_t) (pl.i + 1);
			pl.j = (int16_t) (l->n - 1);
			pl.stage = P_TO;
			break;
		case P_TO:
			if (pl.j <= pl.i + 1) {
				pl.i = pl.next;
				pl.stage = P_FROM;
				break;
			}
			pl.sw = (struct Walker) { &pl.body, l->way[pl.i].x, l->way[pl.i].y, l->way[pl.i].z,
				l->way[pl.j].x, l->way[pl.j].y, l->way[pl.j].z, E_ROUTE_THROUGH, 0, 0 };
			pl.in_door = 0;
			pl.px = pl.sw.x;
			pl.py = pl.sw.y;
			pl.pz = pl.sw.z;
			pl.extra.n = 0;
			pl.stage = P_ALONG;
			break;
		case P_ALONG: {
			struct Walker *s = &pl.sw;
			const struct EWay *a = &l->way[pl.i];
			int ok = 1;
			if (!at_goal(s)) {
				if (choose_step(s) < 0)
					ok = 0;
				else if (s->door && !pl.in_door) {
					/* before the door, unless that is hardly away from the start */
					if ((mag(pl.px - a->x) > 3 || mag(pl.py - a->y) > 3 || pl.pz != a->z)
						&& !add(&pl.extra, pl.px, pl.py, pl.pz))
						ok = 0;
				} else if (!s->door && pl.in_door && !add_at(&pl.extra, s))
					ok = 0;
				if (ok) {
					pl.in_door = s->door;
					pl.px = s->x;
					pl.py = s->y;
					pl.pz = s->z;
					break;      /* (on along it) */
				}
			}
			if (ok) {
				/* it reaches: those between dropped */
				for (int k = 0; k < pl.extra.n; k++)
					if (!add(&pl.kept, pl.extra.way[k].x, pl.extra.way[k].y, pl.extra.way[k].z))
						return 0;
				pl.i = pl.j;
				pl.stage = P_FROM;
			} else {
				pl.j--;
				pl.stage = P_TO;
			}
			break;
		}
		}
	}
}

/* What a call took, counted; a plan over (found or not), no longer under way. */
static int planned_for(int n, uint32_t t0)
{
	uint32_t t = eb_clock() - t0;

	e_stats.route_time += t;
	if (t > e_stats.route_worst)
		e_stats.route_worst = t;
	if (n == E_ROUTE_MORE)
		return n;
	pl.active = 0;
	if (n == 0)
		e_stats.routes_failed++;
	return n;
}

int e_route_plan(uint16_t tf, int16_t x, int16_t y, uint8_t z, int16_t tx, int16_t ty, uint8_t tz,
	int limit, struct EWay *way)
{
	uint32_t t0 = eb_clock();

	return planned_for(begin(tf, x, y, z, tx, ty, tz, limit, way) ? run(0xffffffffu) : 0, t0);
}

int e_route_part(uint16_t tf, int16_t x, int16_t y, uint8_t z, int16_t tx, int16_t ty, uint8_t tz,
	int limit, struct EWay *way, int most)
{
	uint32_t t0 = eb_clock();
	int on = pl.active && pl.tf == tf && pl.x == x && pl.y == y && pl.z == z && pl.tx == tx
		&& pl.ty == ty && pl.tz == tz && pl.limit == limit && pl.way == way;

	if (on) {
		/* the chunks held are others (the view has moved on): begun again */
		e_near_window(&win_x0, &win_y0, &win_x1, &win_y1);
		on = pl.win[0] == win_x0 && pl.win[1] == win_y0 && pl.win[2] == win_x1 && pl.win[3] == win_y1;
	}
	if (!on && !begin(tf, x, y, z, tx, ty, tz, limit, way))
		return planned_for(0, t0);
	return planned_for(run((uint32_t) most), t0);
}

void e_route_drop(void)
{
	pl.active = 0;
}

int e_route_step(uint16_t tf, int16_t *x, int16_t *y, uint8_t *z, int16_t tx, int16_t ty, uint8_t tz,
	int mode, int *door)
{
	struct EBody body;
	e_body(tf, &body);
	struct Walker w = { &body, *x, *y, *z, tx, ty, tz, (uint8_t) mode, 0, 0 };

	e_near_window(&win_x0, &win_y0, &win_x1, &win_y1);
	int d = choose_step(&w);
	*door = w.door;
	*x = w.x;
	*y = w.y;
	*z = w.z;
	return d;
}
