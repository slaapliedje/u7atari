/* The game played (play.h): the front, the avatar walked by the pad and the hand, the frames
 * drawn and kept to the walk's steps. Moved from the Jaguar's backend (jaguar/main.c) as it was,
 * its pad's bits, its blanks (eb_blanks: 60 a second, or 50) and its frames now the backend's
 * calls, so another backend (TOS's) plays the game the same. The ENGINE_* flags are the Jaguar's
 * test builds'. */
#include <stdio.h>
#include <string.h>

#include "engine.h"
#include "play.h"

#ifdef ENGINE_LOAD_STAGES
#define PLAY_MARK(rgb) eb_mark(rgb)
#else
#define PLAY_MARK(rgb) ((void) 0)
#endif

int16_t e_play_ax, e_play_ay;
uint8_t e_play_az, e_play_dir;
int16_t e_play_mid_x = E_VIEW_CELLS_X / 2, e_play_mid_y = E_VIEW_CELLS_Y / 2;
#ifdef ENGINE_FRAME_LOG
uint32_t e_play_fl_update, e_play_fl_world, e_play_fl_plan, e_play_fl_card;
#endif

/* the mouse moved with the hand shut (e_play_mouse): the hand opened by the frame's code */
static volatile uint8_t mouse_moved;
#ifdef ENGINE_DESKTOP
/* (a mouse and keyboard's: the backend's choice, at its start) where the pointer is (view
 * pixels): the hand there in the game */
int e_play_desktop = 1;
static volatile int16_t ptr_x = E_VIEW_W / 2, ptr_y = E_VIEW_H / 2;
#endif

unsigned long e_play_tenths(uint32_t units)
{
	return (unsigned long) ((uint64_t) units * 10 / eb_blank_clock());
}

/* The hand moved by the pad each blank (in its interrupt: as fast whatever a frame takes; a tap
 * a pixel): quarter pixels a blank 4 (its first fifth of a second), then 6, 10, at most 16 (from a
 * second); near the avatar (40 pixels of its feet) never over 4, and 2 for its first 0.3 s, so
 * small things among many are picked; a press's first blank a whole pixel. Not on the how-many
 * slider (its keys the pad's then). */
void e_play_hand_pad(uint32_t h)
{
	static int held, fx, fy;
	int dx = (h & (1UL << 23) ? 1 : 0) - (h & (1UL << 22) ? 1 : 0);
	int dy = (h & (1UL << 21) ? 1 : 0) - (h & (1UL << 20) ? 1 : 0);

#ifdef ENGINE_DESKTOP
	if (e_play_desktop)
		dx = dy = 0;            /* (the keys walk; the mouse alone moves the hand) */
#endif
	if (!e_hand_active() || e_hand_sliding() || (dx == 0 && dy == 0)) {
		held = fx = fy = 0;
		return;
	}
	int16_t px, py;
	e_hand_where(&px, &py);
	int feet_x = e_play_mid_x * 8 + 3 - e_play_az * 4, feet_y = e_play_mid_y * 8 + 3 - e_play_az * 4;
	int near = px - feet_x < 40 && feet_x - px < 40 && py - feet_y < 40 && feet_y - py < 40;
	int q = held < 12 ? 4 : held < 30 ? 6 : held < 60 ? 10 : 16;
	if (near)
		q = held < 18 ? 2 : 4;
	if (held == 0)
		q = 4;              /* (the first blank: a pixel) */
	held++;
	fx += dx * q;
	fy += dy * q;
	int mx = fx / 4, my = fy / 4;
	fx -= mx * 4;
	fy -= my * 4;
	if (mx || my)
		e_hand_move(mx, my);
}

/* The mouse moved (dx, dy pixels): the hand moved a pixel a count, or, the hand shut, asked open
 * (mouse_moved, for the frame's code). */
void e_play_mouse(int dx, int dy)
{
	if (dx == 0 && dy == 0)
		return;
#ifdef ENGINE_DESKTOP
	if (e_play_desktop) {
		int x = ptr_x + dx, y = ptr_y + dy;
		ptr_x = (int16_t) (x < 0 ? 0 : x >= E_VIEW_W ? E_VIEW_W - 1 : x);
		ptr_y = (int16_t) (y < 0 ? 0 : y >= E_VIEW_H ? E_VIEW_H - 1 : y);
		if (e_hand_active() && !e_hand_sliding()) {
			int16_t hx, hy;
			e_hand_where(&hx, &hy);
			e_hand_move(ptr_x - hx, ptr_y - hy);
		}
		mouse_moved = 1;
		return;
	}
#endif
	if (e_hand_active() && !e_hand_sliding())
		e_hand_move(dx, dy);
	else
		mouse_moved = 1;
}

/* ---- the walk: the avatar and the NPCs of a new game (ENGINE/NPC.DAT), the pad walking it ---- */

#define WALK_BLANKS 8           /* a cell every 8 blanks: 7.5 a second */
#ifndef ENGINE_PLAN_TENTHS
#define ENGINE_PLAN_TENTHS 0    /* tenths of a blank from a frame's start that its planning may go on to (0: a step a
                                 * frame: 40 and 50 gained nothing over the test's walk, README) */
#endif
static uint32_t frame_began;    /* the clock when the last frame was shown */
static struct ENpc npcs[400];
static int nnpcs, me = -1;
#ifndef START_MINUTES
#define START_MINUTES (6 * 60)  /* the world's time to start at */
#endif
static uint16_t walk_steps;
static uint32_t walk_tick;
/* untouched, it walks this (for runs without a pad): into the stables at Trinsic and out */
static const struct { int8_t dx, dy, n; } demo[] = {
#ifdef ENGINE_DEMO_SQUARE       /* (a test's walk: that many cells west, south, east, north) */
	{ -1, 0, ENGINE_DEMO_SQUARE }, { 0, 1, ENGINE_DEMO_SQUARE }, { 1, 0, ENGINE_DEMO_SQUARE },
	{ 0, -1, ENGINE_DEMO_SQUARE },
#elif defined ENGINE_DEMO_ROUTE /* (a test's walk: the console route timed against the DOS original, README) */
	{ -1, 0, 14 }, { 0, 1, 33 }, { -1, 0, 32 }, { 0, 1, 44 }, { 1, 0, 45 }, { 0, -1, 20 }, { 1, 0, 18 },
	{ 0, 0, 120 },
#else
	{ 0, -1, 6 }, { -1, 0, 9 }, { 0, -1, 9 }, { 1, 0, 5 }, { -1, 0, 5 }, { 0, 1, 9 }, { 1, 0, 9 },
	{ 0, 1, 6 },
#endif
};
static uint8_t demo_leg, demo_left, touched, a_held;

/* The world's clock: blanks; under ENGINE_FRAME_STEPS (n: a walk's cell every n frames;
 * ENGINE_FRAME_SUMS has it 2), 4 a frame, so the frames hang on the frame count alone: the same
 * walk whatever each frame costs, to time one build against another. */
#if defined ENGINE_FRAME_SUMS && !defined ENGINE_FRAME_STEPS
#define ENGINE_FRAME_STEPS 2
#endif
#ifdef ENGINE_FRAME_STEPS
static uint32_t sum_frames;
#define world_clock() (sum_frames * 4)
#else
#define world_clock() eb_blanks()
#endif

/* The frames kept to the avatar's steps. A step is due every WALK_BLANKS blanks and a frame costs
 * from 3 to 9: each shown as it was ready, the steps came 5 to 9 blanks apart (the walk fast, then
 * a pause), and a frame begun just before a step was due held that step back by its own length.
 * So, while the avatar walks: (1) no frame is begun that would not be done by the next step's
 * tick; (2) a frame with a step in it is shown pace_late blanks after its tick, not sooner: what
 * the second longest of the last eight such frames took (one long frame, an area built at once,
 * is late whatever is done), 3 at the least, WALK_BLANKS at the most; raised at once, lowered a
 * blank every eight steps. The steps are then shown WALK_BLANKS apart exactly wherever a frame
 * costs no more than that, and the waiting is the plans' (e_plan_idle). ENGINE_NO_PACE: not (to
 * compare); nor under ENGINE_FRAME_STEPS, whose frames hang on their count. */
#if defined ENGINE_FRAME_STEPS && !defined ENGINE_NO_PACE
#define ENGINE_NO_PACE
#endif
#if defined ENGINE_WALK_TWO || defined ENGINE_FRAME_STEPS  /* (ENGINE_WALK_TWO: the steps a long frame missed all made up in the next, as it was: to compare) */
#define WALK_ONE 0
#else
#define WALK_ONE 1
#endif
#ifndef ENGINE_NO_PACE
static uint8_t pace_stepped;        /* the last tick was a step of the avatar's */
static uint8_t pace_late = 5;       /* blanks from a step's tick to its frame shown */
static uint8_t pace_plain = 3;      /* blanks a frame with no step in it takes */
static uint8_t pace_costs[8], pace_at, pace_plains;
static uint32_t pace_waited, pace_over;     /* (the frame log's: blanks waited, blanks late) */

/* Till the blank counter is at `to`, the plans made meanwhile but in the last blank of it. */
static void pace_wait(uint32_t to)
{
	int32_t blanks = (int32_t) (to - eb_blanks());

	if (blanks <= 0)
		return;
	pace_waited += (uint32_t) blanks;
	if (blanks > 1)
		e_plan_idle(eb_clock() + (uint32_t) (blanks - 1) * eb_blank_clock());
	while ((int32_t) (to - eb_blanks()) > 0)
		eb_sound_service();
}
#endif


/* The new character the front made (its name and sex), when it made one. */
static char chosen_name[15];
static int chosen, chosen_male = 1;
static int journey;             /* Journey Onward: the game going on loaded once the world is set */

/* The front (core/front.c): the original's main menu and new-character screen, a tick at a time
 * (each blank's, however long a frame takes), the pad's presses its keys, its palette set each
 * frame for its fades. Until the intro and the credits are made, those bring the menu back. */
#ifdef ENGINE_FRONT_SONG         /* (a console test: another song under the menu) */
#define FRONT_SONG ENGINE_FRONT_SONG
#else
#define FRONT_SONG (64 + 3)     /* INTROADM.DAT's song 3, the menu's */
#endif

/* The menu opened: Journey Onward when a game is saved, Endgame once the ending is seen, Quotes
 * once the credits are seen to their end (the original's ENDGAME.FLG, QUOTES.FLG). */
static int front_open(void)
{
	return e_front_open(e_save_last() > 0, e_ending_state(NULL) == E_ENDING_SEEN, e_save_flag_get("QUOTES.DAT"));
}

void e_play_front(void)
{
	static const uint32_t bit[6] = { 1UL << 20, 1UL << 21, 1UL << 22, 1UL << 23, PAD_A, PAD_B };
	static const int key[6] = { E_KEY_UP, E_KEY_DOWN, E_KEY_LEFT, E_KEY_RIGHT, E_KEY_NEXT, E_KEY_BACK };
	static uint8_t pal[768];
	uint32_t ticked = eb_blanks();
	int f = 0;

	/* a game ended: the ending first (the original's ENDGAME.EXE, run as the game exited), then
	 * the menu; else the original's start: its intro first (B ends it), then the menu */
	int days, ending = e_ending_state(&days);
#ifdef ENGINE_SCREEN_TEST
	/* (a test: the credits 1, the quotes 2, "The End" 3 first) */
	if (ENGINE_SCREEN_TEST == 1)
		e_credits_run();
	else if (ENGINE_SCREEN_TEST == 2)
		e_quotes_run();
	else
		e_the_end_run();
#endif
	if (ending == E_ENDING_WON) {
		e_ending_set(E_ENDING_SEEN, days);  /* (seen, before: a fault in it not met each start) */
		e_ending_run(days);
		e_credits_run();                    /* (the original's ending exits to the credits) */
	} else if (ending == E_ENDING_LOST) {
		e_ending_set(E_ENDING_NONE, 0);
		e_the_end_run();
	} else {
#ifndef ENGINE_NO_INTRO
		e_intro_run();
#endif
	}
	if (!front_open())
		return;
	eb_music_gain(E_MUSIC_GAIN_INTRO);
	e_music_song(FRONT_SONG);
	eb_pad_take(E_PAD_PRESSED);
	ticked = eb_blanks();     /* (the last tick run: from now, not the intro's blanks, run
	                         * through as the menu's ticks at once, its idle time over and
	                         * the intro again) */
	for (;;) {
		/* the menu's song, again whenever it ends (as the original's menu) */
		e_music_service();
		if (e_music_song_over())
			e_music_song(FRONT_SONG);
		uint32_t pressed = eb_pad_take(E_PAD_PRESSED);
		int k = 0, r = E_FRONT_RUNNING;
		for (int b = 0; b < 6 && k == 0; b++)
			if (pressed & bit[b])
				k = key[b];
#ifdef ENGINE_DESKTOP
		/* the keyboard: the name typed; Return (or Space) as A, Esc as B. The mouse: the entry
		 * under it lit, a click on one picks it (elsewhere, as a key: the fades and messages) */
		if (e_play_desktop) {
			for (int c; (c = eb_key_take()) != 0;)
				if (!e_front_char(c) && k == 0)
					k = c == E_DESKTOP_ESC ? E_KEY_BACK : c == 13 || c == ' ' ? E_KEY_NEXT : 0;
			if (mouse_moved) {
				mouse_moved = 0;
				e_front_hover(ptr_x, ptr_y);
			}
			if ((pressed & MOUSE_LEFT) && e_front_click(ptr_x, ptr_y) == 2 && k == 0)
				k = E_KEY_NEXT;
		}
#endif
		/* the ticks due since the last run (one at least): the first takes the key. Counted
		 * up to the blanks, not till equal to them: a frame quicker than a blank had them
		 * never equal, and the menu ran ticks on and on (its idle time over at once, and
		 * the intro again, on the console). */
		do {
			r = e_front_tick(k);
			k = 0;
			ticked++;
		} while (r == E_FRONT_RUNNING && (int32_t) (eb_blanks() - ticked) > 0);
		if (r == E_FRONT_NEW) {
			e_front_result(chosen_name, &chosen_male);
			chosen = 1;
			break;
		}
		if (r == E_FRONT_JOURNEY) {
			journey = 1;
			break;
		}
		if (r != E_FRONT_RUNNING) {
			e_music_song(E_MUSIC_NONE);
			if (r == E_FRONT_INTRO)
				e_intro_run();
			else if (r == E_FRONT_CREDITS)
				e_credits_run();
			else if (r == E_FRONT_QUOTES)
				e_quotes_run();
			else if (r == E_FRONT_ENDGAME) {
				/* the ending again (the original's menu runs ENDGAME.EXE, then the credits) */
				int d;
				e_ending_state(&d);
				e_ending_run(d);
				e_credits_run();
			}
			if (!front_open())
				break;
			eb_music_gain(E_MUSIC_GAIN_INTRO);
			e_music_song(FRONT_SONG);
			eb_pad_take(E_PAD_PRESSED);
			ticked = eb_blanks();
			continue;
		}
		struct ESurface *drawing = eb_surface(f = (f + 1) % eb_surfaces());
		e_front_draw(drawing);
#ifdef ENGINE_DESKTOP
		if (e_play_desktop)
			e_draw_pointer(drawing, 0, ptr_x, ptr_y);
#endif
		eb_finish();
		e_front_palette(pal);
		eb_palette(pal);
#ifdef ENGINE_SOUND_PROBE
		eb_probe_bars(drawing);
#endif
		eb_show(drawing);
		/* the card's data read on behind the menu: two pieces a frame (30 ms; the menu's ticks
		 * keep to the blanks whatever a frame takes) */
		eb_front_idle();
		while ((int32_t) (eb_blanks() - ticked) < 0)
			;       /* (not ahead of the blanks) */
	}
	e_music_song(E_MUSIC_NONE);
	e_music_play(E_MUSIC_NONE);     /* (the game's music now: its background song first) */
	eb_music_gain(E_MUSIC_GAIN);
	/* black till the world's palette, and nothing shown that the world's palette would colour */
	memset(pal, 0, sizeof pal);
	eb_palette(pal);
	struct ESurface *blank = eb_surface(f = (f + 1) % eb_surfaces());
	eb_clear(blank, 0, 0, E_VIEW_W, E_VIEW_H);
	eb_finish();
	eb_show(blank);
	uint32_t t = eb_blanks();
	while (eb_blanks() - t < 2)
		;
}

int e_play_init(void)
{
	nnpcs = e_npcs(npcs, 400);
	PLAY_MARK(0xF800);               /* red: the NPCs read */
	for (int i = 0; i < nnpcs; i++)
		if (npcs[i].number == 0)
			me = i;
	if (me < 0)
		return 0;
#ifdef ENGINE_FEMALE
	chosen = 1;                 /* (a test: the avatar a woman) */
	chosen_male = 0;
#endif
	if (chosen && !e_imported()) {
		/* the new character's (the front's): the name, and a woman her shape (989) and the
		 * flag off, as the original's game makes them from its GAMEARGS.DAT */
		if (chosen_name[0])
			memcpy(npcs[me].name, chosen_name, sizeof chosen_name);
		npcs[me].male = (uint8_t) (chosen_male != 0);
		if (!chosen_male)
			npcs[me].tf = (uint16_t) ((npcs[me].tf & ~0x3ffu) | 989);
	}
	e_play_ax = npcs[me].x;
	e_play_ay = npcs[me].y;
	e_play_az = npcs[me].z;
#ifdef ENGINE_START_AT          /* (a test: the Avatar put there, "x, y") */
	{
		static const int16_t at[2] = { ENGINE_START_AT };
		npcs[me].x = e_play_ax = at[0];
		npcs[me].y = e_play_ay = at[1];
	}
#endif
	for (int m = 0; m < E_MOVERS; m++)
		e_mover_add(0, 0, 0, 0);
	e_mover_set(0, npcs[me].tf, e_play_ax, e_play_ay, e_play_az);
	e_world_init(npcs, nnpcs, e_import_minutes(START_MINUTES), world_clock());
	e_uc_import();              /* (a played game imported: its flags, party, timers) */
	PLAY_MARK(0x7FC0);               /* purple: the world set going */
	e_world_step(world_clock(), e_play_ax, e_play_ay);
	e_follow(0);
#ifdef ENGINE_START_AT
	e_uc_set_dont_move(0);      /* (a test away from the opening: nothing would let it go) */
#endif
#ifdef ENGINE_JOIN              /* (a test: that NPC joined at the start, to see it follow) */
	e_uc_join(ENGINE_JOIN);
#endif
#ifdef ENGINE_PARTY             /* (a test: those NPCs joined at the start, "a, b, ..") */
	{
		static const int16_t party[] = { ENGINE_PARTY };
		for (unsigned k = 0; k < sizeof party / sizeof party[0]; k++)
			e_uc_join(party[k]);
		e_uc_place_party(e_play_ax, e_play_ay, e_play_az);    /* (and all about the avatar) */
	}
#endif
#ifdef ENGINE_SAIL_TEST
	{
		/* (a test: the barge under the avatar sailed from the start; the pad steers it) */
		int b = e_barge_under(e_play_ax, e_play_ay);
		e_uc_set_sailing(b >= 0 ? e_barge_ref(b) : 0);
		touched = 1;            /* (no tour: the avatar stays aboard) */
	}
#endif
#ifdef ENGINE_SET_FLAG
	e_uc_set_flag(ENGINE_SET_FLAG, 1);  /* (a test) */
#endif
#ifdef ENGINE_WIELD_TEST
	{
		/* (a test: the avatar armed with "weapon, ammunition[, monster]" (20 of the ammunition, 20
		 * charges), two of the monster (skeletons) south, combat on) */
		static const int wield[3] = { ENGINE_WIELD_TEST };
		int h = e_held_in_slot(0, 1), w, a, mt = wield[2] ? wield[2] : 528;
		if (h >= 0)
			e_held_remove(h);
		if ((w = e_held_add((uint16_t) wield[0], 20, E_HELD_LOOSE)) >= 0)
			e_held_wear(w, 0, 99);
		if (wield[1] > 0 && (a = e_held_add((uint16_t) wield[1], 20, E_HELD_LOOSE)) >= 0)
			e_held_wear(a, 0, 99);
		e_world_spawn(mt, (int16_t) (e_play_ax - 2), (int16_t) (e_play_ay + 11), e_play_az);
		e_world_spawn(mt, (int16_t) (e_play_ax + 1), (int16_t) (e_play_ay + 11), e_play_az);
		e_combat_mode(1);
		touched = 1;
	}
#endif
#ifdef ENGINE_BOOK_TEST
	{
		/* (a test: a spellbook of every spell and 10 of each reagent given the avatar, the
		 * backpack and the book opened) */
		int b = e_held_add(761, 0, E_HELD_LOOSE), q = e_book_read(NULL, 0);
		for (int sp = 0; sp < 72; sp++)
			e_book_add(q, sp);
		e_held_set_byte(b, q);
		e_held_place(b, E_HELD_ON(0), 99);
		for (int r = 0; r < 8; r++) {
			int k = e_held_add((uint16_t) (842 | r << 10), 0, E_HELD_LOOSE);
			e_held_set_quantity(k, 10);
			e_held_place(k, E_HELD_ON(0), 99);
		}
		e_inv_open_avatar();
		e_spell_open(b);
		touched = 1;
	}
#endif
#ifdef ENGINE_HURT_TEST
	e_flash_damage();           /* (a test: the avatar's damage flash at the start) */
#endif
#ifdef ENGINE_PUT_TEST
	/* (a test: an item of type ENGINE_PUT_TEST beside the avatar, quality 10, for the hand) */
	e_set_view((int16_t) (e_play_ax - E_VIEW_CELLS_X / 2), (int16_t) (e_play_ay - E_VIEW_CELLS_Y / 2));
	e_draw(eb_surface(0));
	e_thing_put(ENGINE_PUT_TEST, (int16_t) (e_play_ax + 1), e_play_ay, e_play_az, 10, NULL);
	touched = 1;                /* (no tour) */
#endif
#ifdef ENGINE_FRAME_STEPS
	walk_tick = 0;
#else
	walk_tick = eb_blanks();
#endif
	demo_left = (uint8_t) demo[0].n;
#if !defined(ENGINE_NO_FRONT) || defined(ENGINE_NO_TOUR)
	touched = 1;                /* (a game from the menu: no tour, the avatar the player's;
	                             * ENGINE_NO_TOUR: a test without the menu the same) */
#endif
#ifdef ENGINE_JOURNEY
	journey = 1;                /* (a test without the menu: the game going on, LAST.DAT's slot) */
#endif
	if (journey) {
		/* the game going on (Journey Onward), as the Pause menu loads one */
		int slot = e_save_last();
		if (slot > 0 && e_load_game(slot, world_clock())) {
			e_world_avatar_where(&e_play_ax, &e_play_ay, &e_play_az);
			nnpcs = (int) e_save_count("NPCS");
			e_mover_set(0, e_walk_frame(npcs[me].tf & 0x3ff, e_play_dir, 0), e_play_ax, e_play_ay, e_play_az);
			e_world_step(world_clock(), e_play_ax, e_play_ay);
			e_follow(0);
		}
	}
	return 1;
}

#ifdef ENGINE_ROUTE_BENCH
static void route_bench(void)
{
	/* routes from the avatar to every 6th cell it could stand on near the view, twice (the
	 * first reads the chunks in): blanks for all, the most one took, how many found */
	static struct EWay way[E_ROUTE_WAYS];
	static char text[160];
	int16_t x0, y0, x1, y1;
	uint16_t tf = e_walk_frame(npcs[me].tf & 0x3ff, 2, 0);
	e_set_view((int16_t) (e_play_ax - E_VIEW_CELLS_X / 2), (int16_t) (e_play_ay - E_VIEW_CELLS_Y / 2));
	e_near_window(&x0, &y0, &x1, &y1);
	for (int pass = 0; pass < 2; pass++) {
		uint32_t all = 0, most = 0, found = 0, tried = 0, steps = e_stats.route_steps;
		for (int ty = y0; ty <= y1; ty += 6)
			for (int tx = x0; tx <= x1; tx += 6) {
				if (!e_can_stand(tf, (int16_t) tx, (int16_t) ty, 0))
					continue;
				uint32_t t0 = eb_clock();
				found += e_route_plan(tf, e_play_ax, e_play_ay, e_play_az, (int16_t) tx, (int16_t) ty, 0, 150, way) > 0;
				uint32_t t = eb_clock() - t0;
				all += t;
				most = t > most ? t : most;
				tried++;
			}
		snprintf(text, sizeof text, "route bench %d: %lu tried %lu found, steps %lu, blanks "
			"%lu.%lu, worst %lu.%lu\n", pass, (unsigned long) tried, (unsigned long) found,
			(unsigned long) (e_stats.route_steps - steps), e_play_tenths(all) / 10, e_play_tenths(all) % 10,
			e_play_tenths(most) / 10, e_play_tenths(most) % 10);
		eb_log(text);
	}
}
#endif

/* A cell for each WALK_BLANKS blanks gone: the pad's way, or the demo's; veering round what is in
 * the way, up and down stairs, a shut door in the way opened. A: the door ahead opened or shut.
 * The NPCs near it picked again when it has gone 8 cells; the ceiling over it. */
static uint32_t world_time;      /* blanks the world's step took (the stats' 64 frames) */
static int swing_ticks;         /* the avatar's swing shown, walk ticks left */

/* A as the hand wants it, a frame at a time (pressed, held: the pad's): a press let go within
 * half a second is a tap (1, as it is let go); held longer, the hand opens at the avatar's feet
 * and the press is spent. */
static int a_tapped_pad(uint32_t pressed, uint32_t held)
{
	static uint8_t down;
	static uint32_t since;

	if (pressed & PAD_A) {
		down = 1;
		since = eb_blanks();
		return 0;
	}
	if (!down)
		return 0;
	if (held & PAD_A) {
		if (eb_blanks() - since >= 30) {
			down = 0;
			e_hand_open(e_play_mid_x * 8 + 7 - e_play_az * 4, e_play_mid_y * 8 + 7 - e_play_az * 4);
		}
		return 0;
	}
	down = 0;
	return 1;
}
#define a_tapped() a_tapped_pad(pressed, held)


/* The hand's right button (B, the original's): held, the avatar walks toward the hand (its 8
 * ways, as the original's arrow pointers turn); double-clicked, it walks to the spot by a route
 * (the original's StartAutoroute), till there, or the pad or the button moves it. */
static int8_t hand_walk_dx, hand_walk_dy;
/* How far off the hand is (the original's arrow's length, GetArrowLength: 1 within the box of
 * half the view's size about the avatar, 3 within 10 pixels of the view's edge, but 2 in a
 * fight, else 2): steps a tick, as the original's (that many steps to a drawing), a half, one,
 * one and a half */
static uint8_t hand_walk_len, hand_walk_credit, hand_walk_on;
#define DOUBLE_TICKS 20         /* a double click's two presses within (a third of a second) */
static uint8_t walk_route_on;
static int16_t walk_route_x, walk_route_y;
static uint8_t walk_route_z;
static struct EWay walk_way[E_ROUTE_WAYS];
static int walk_ways, walk_next, walk_fails;

static void walk_route_to(uint16_t tf, int16_t x, int16_t y, uint8_t z)
{
	walk_route_x = x;
	walk_route_y = y;
	walk_route_z = z;
	e_mover_self(0);            /* (the avatar and the party following out of its way, as for its step) */
	walk_ways = e_route_plan(tf, e_play_ax, e_play_ay, e_play_az, x, y, z, 400, walk_way);
	e_mover_self(-1);
	walk_next = walk_fails = 0;
	walk_route_on = walk_ways > 0;
}

static void walk_route_step(uint16_t tf, int *dx, int *dy)
{
	static const int8_t way_x[8] = { 0, 1, 1, 1, 0, -1, -1, -1 };
	static const int8_t way_y[8] = { -1, -1, 0, 1, 1, 1, 0, -1 };
	int door;

	if (e_play_ax == walk_route_x && e_play_ay == walk_route_y) {
		walk_route_on = 0;
		return;
	}
	if (walk_fails > 3) {
		walk_route_to(tf, walk_route_x, walk_route_y, walk_route_z);
		if (!walk_route_on)
			return;
	}
	if (walk_next < walk_ways - 1 && e_play_ax == walk_way[walk_next].x && e_play_ay == walk_way[walk_next].y)
		walk_next++;
	int16_t x = e_play_ax, y = e_play_ay;
	uint8_t z = e_play_az;
	const struct EWay *w = &walk_way[walk_next];
	e_mover_self(0);
	int d = e_route_step(tf, &x, &y, &z, w->x, w->y, w->z, E_ROUTE_STOP, &door);
	e_mover_self(-1);
	if (d >= 0 && door) {
		int k = e_door_at(tf, (int16_t) (x + way_x[d]), (int16_t) (y + way_y[d]), z);
		if (k >= 0 && e_door_shut(k) && e_door_toggle(k))
			return;         /* (a door in the way opened: on next step) */
		x = e_play_ax, y = e_play_ay, z = e_play_az;
		e_mover_self(0);
		d = e_route_step(tf, &x, &y, &z, w->x, w->y, w->z, E_ROUTE_AVOID, &door);
		e_mover_self(-1);
	}
	if (d < 0) {
		walk_fails++;
		return;
	}
	*dx = way_x[d];
	*dy = way_y[d];
}

static void walk_update(void)
{
	uint16_t type = npcs[me].tf & 0x3ff;
	int moved = 0, walking = 0;
	static int posed;           /* the usecode has the avatar sitting or in bed */

	if (e_uc_restart())
		eb_restart();

	/* the avatar as the usecode has put it (sat down, into bed, stood up) */
	{
		uint16_t tf;
		if (e_world_avatar_pose(&e_play_ax, &e_play_ay, &e_play_az, &tf)) {
			int f = tf >> 10 & 15;
			posed = f == 10 || f == 13;
			e_mover_set(0, e_uc_dont_move() ? 0 : tf, e_play_ax, e_play_ay, e_play_az);
		}
	}
	/* held (a new game's start, till the opening's moongate): not drawn */
	{
		static uint8_t hidden;
		if (e_uc_dont_move()) {
			e_mover_set(0, 0, e_play_ax, e_play_ay, e_play_az);
			hidden = 1;
		} else if (hidden) {
			e_mover_set(0, e_walk_frame(type, e_play_dir, 0), e_play_ax, e_play_ay, e_play_az);
			hidden = 0;
		}
	}

	/* presses, every frame (a short one may fall between the walk's ticks) */
	{
		uint32_t held = eb_pad_held(), pressed = eb_pad_take(E_PAD_PRESSED);
		int16_t aim_x, aim_y;
		static int aiming;      /* frames the cross-hairs have been out, the pad held */
		/* the mouse: moved or a button pressed, the hand opened at the avatar's feet (as A held
		 * opens it; the press spent); the hand open, its left button as C and its right as B */
#ifdef ENGINE_DESKTOP
		/* a mouse and keyboard's (the original's): the hand always out, at the pointer, its left
		 * button the left (C's), its right the right (B's); the rest by the keys and clicks */
		if (e_play_desktop) {
			int esc = 0, ret = 0, back = 0;
			char letter = 0;
			for (int c; (c = eb_key_take()) != 0;) {
				if (c == E_DESKTOP_ESC)
					esc = 1;
				else if (c == 13 || c == ' ')
					ret = 1;
				else if (c == 8)
					back = 1;
				else if (c >= 'A' && c <= 'Z')
					letter = (char) (c - 'A' + 'a');
				else if (c >= 'a' && c <= 'z')
					letter = (char) c;
			}
			uint32_t left = pressed & MOUSE_LEFT, right = pressed & MOUSE_RIGHT;
			pressed &= ~(MOUSE_LEFT | MOUSE_RIGHT);
			if (e_view_active()) {
				if (left || right || esc || ret)
					pressed |= PAD_A;
			} else if (e_menu_active()) {
				if (left && e_menu_point(ptr_x, ptr_y))
					pressed |= PAD_A;
				if (ret)
					pressed |= PAD_A;
				if (right || esc)
					pressed |= PAD_B;
			} else if (e_uc_faded() && !e_talk_active()) {
			} else if (e_talk_targeting(&aim_x, &aim_y)) {
				aiming = 1;
				e_talk_aim(ptr_x, ptr_y);
				if (left || ret)
					pressed |= PAD_A;
				if (right || esc)
					pressed |= PAD_B;
			} else if (e_talk_active()) {
				if (left)
					e_talk_click(ptr_x, ptr_y);
				if (ret)
					pressed |= PAD_A;
				if (back)
					e_talk_key(E_KEY_CLEAR);
				if (left)
					touched = 1;
			} else {
				if (!e_hand_active())
					e_hand_open(ptr_x, ptr_y);
				held |= (held & MOUSE_LEFT ? PAD_C : 0) | (held & MOUSE_RIGHT ? PAD_B : 0);
				if (e_spell_active()) {
					/* (the book open: clicked; the hand's own buttons not) */
					held &= ~(PAD_B | PAD_C);
					if (left)
						e_spell_click(ptr_x, ptr_y);
					if (right || esc)
						e_spell_key(E_KEY_BACK);
				} else if (e_hand_sliding()) {
					if (left || ret)
						pressed |= PAD_C;
					if (right || esc)
						e_hand_key(E_KEY_BACK);
					if (back)
						e_hand_key(E_KEY_CLEAR);
				} else {
					pressed |= (left ? PAD_C : 0) | (right ? PAD_B : 0);
					if (esc && e_inv_active())
						e_inv_key(E_KEY_BACK);      /* (the top gump shut) */
					/* the original's keys: I the avatar's paperdoll (again: the next one's), Z
					 * its stats, C combat, S the save menu */
					if (letter == 'i')
						e_inv_avatar_key();
					else if (letter == 'z')
						e_inv_open_stats(0);
					else if (letter == 'c')
						e_combat_mode(!e_combat_mode(-1));
					else if (letter == 's') {
						if (!posed)
							e_world_avatar_place(e_play_ax, e_play_ay, e_play_az, e_play_dir);
						e_menu_open();
					}
				}
				touched = 1;
			}
		} else
#endif
		if (!e_talk_active()) {
			if (!e_hand_active() && (mouse_moved || (pressed & (MOUSE_LEFT | MOUSE_RIGHT)))) {
				e_hand_open(e_play_mid_x * 8 + 7 - e_play_az * 4, e_play_mid_y * 8 + 7 - e_play_az * 4);
				pressed &= ~(MOUSE_LEFT | MOUSE_RIGHT);
				held &= ~(MOUSE_LEFT | MOUSE_RIGHT);
				touched = 1;
			}
			if (e_hand_active()) {
				held |= (held & MOUSE_LEFT ? PAD_C : 0) | (held & MOUSE_RIGHT ? PAD_B : 0);
				pressed |= (pressed & MOUSE_LEFT ? PAD_C : 0) | (pressed & MOUSE_RIGHT ? PAD_B : 0);
			}
		}
		mouse_moved = 0;
#ifdef ENGINE_TALK_TEST
		/* NPC ENGINE_TALK_TEST's conversation (-DENGINE_TALK_TEST alone: Iolo's), two seconds in */
		static int frames_in;
		if (++frames_in == 40)
			e_talk_start(ENGINE_TALK_TEST);
#endif
#ifdef ENGINE_COMBAT_TEST
		/* Iolo, Shamino and Dupre join; ENGINE_COMBAT_TEST skeletons 6 cells south; combat on */
		static int fight_in;
		if (++fight_in == 40) {
			int joined = e_uc_join(1) + e_uc_join(3) + e_uc_join(4), made = 0;
			for (int k = 0; k < ENGINE_COMBAT_TEST; k++)
				made += e_world_spawn(528, (int16_t) (e_play_ax - ENGINE_COMBAT_TEST + 2 * k), (int16_t) (e_play_ay + 6), e_play_az) >= 0;
			e_combat_mode(1);
			touched = 1;
			char text[64];
			snprintf(text, sizeof text, "combat test: %d joined, %d skeletons\n", joined, made);
			eb_log(text);
		}
#endif
#ifdef ENGINE_USE_TEST
		/* the nearest item of shape ENGINE_USE_TEST used, two seconds in (to see a book, a
		 * scroll or a sign shown) */
		static int use_in;
		e_uc_trace = 1;
		if (++use_in == 40) {
			static struct EThing found[16];
			int n = e_things(ENGINE_USE_TEST, (int16_t) (e_play_ax - 20), (int16_t) (e_play_ay - 40), (int16_t) (e_play_ax + 20),
				(int16_t) (e_play_ay + 48), found, 16), best = -1, bd = 0;
			for (int k = 0; k < n; k++) {
				int d = (found[k].x > e_play_ax ? found[k].x - e_play_ax : e_play_ax - found[k].x)
					+ (found[k].y > e_play_ay ? found[k].y - e_play_ay : e_play_ay - found[k].y);
				if (best < 0 || d < bd)
					best = k, bd = d;
			}
			if (best < 0 && e_thing_add(ENGINE_USE_TEST, (int16_t) (e_play_ax + 1), e_play_ay, e_play_az, &found[0]))
				best = 0;       /* (none about: one put beside the avatar) */
			int used = best >= 0 && e_talk_use(&found[best]);
			char text[64];
			snprintf(text, sizeof text, "use test: %d found, used %d\n", n, used);
			eb_log(text);
		}
#endif
		if (e_view_active()) {
			/* the view elsewhere or the map: A or B shuts it; the eye moved by the pad held, 4
			 * cells a turn (4 blanks), the turns counted whether it moves or not */
			static uint32_t eye_tick;
			if (e_view_active() == E_FAR_EYE) {
				int dx = (held & (1UL << 23) ? 1 : 0) - (held & (1UL << 22) ? 1 : 0);
				int dy = (held & (1UL << 21) ? 1 : 0) - (held & (1UL << 20) ? 1 : 0);
				if (eb_blanks() - eye_tick > 16)
					eye_tick = eb_blanks() - 4;
				while (e_view_active() && eb_blanks() - eye_tick >= 4) {
					eye_tick += 4;
					e_view_turn(dx, dy);
				}
			} else
				eye_tick = eb_blanks();
			if (pressed & (PAD_A | PAD_B))
				e_view_close();
			touched = 1;
			a_held = 1;
		} else if (e_menu_active()) {
			/* the save menu: the pad picks, A does it, B (or Pause) goes on; a game loaded, the
			 * avatar where it was saved */
			static const uint32_t bit[6] = { 1UL << 20, 1UL << 21, 1UL << 22, 1UL << 23, PAD_A, PAD_B };
			static const int key[6] = { E_KEY_UP, E_KEY_DOWN, E_KEY_LEFT, E_KEY_RIGHT, E_KEY_NEXT, E_KEY_BACK };
			for (int k = 0; k < 6; k++)
				if ((pressed & bit[k]) && e_menu_key(key[k], world_clock())) {
					e_world_avatar_where(&e_play_ax, &e_play_ay, &e_play_az);
					nnpcs = (int) e_save_count("NPCS");
					posed = 0;
					swing_ticks = 0;
					e_mover_set(0, e_walk_frame(type, e_play_dir, 0), e_play_ax, e_play_ay, e_play_az);
				}
			if (pressed & PAD_PAUSE)
				e_menu_key(E_KEY_BACK, 0);
			touched = 1;
			a_held = 1;
		} else if (e_uc_faded() && !e_talk_active()) {
			/* asleep: the pad does nothing */
		} else if (e_talk_targeting(&aim_x, &aim_y)) {
			/* something to point at: the cross-hairs, first a cell ahead of the avatar, moved
			 * by the pad (faster as it is held); A points, B lets go */
			static const int8_t face_x[4] = { 0, 1, 0, -1 }, face_y[4] = { -1, 0, 1, 0 };
			int fx = e_play_mid_x * 8 + 3 - e_play_az * 4, fy = e_play_mid_y * 8 + 3 - e_play_az * 4;
			int dx = (held & (1UL << 23) ? 1 : 0) - (held & (1UL << 22) ? 1 : 0);
			int dy = (held & (1UL << 21) ? 1 : 0) - (held & (1UL << 20) ? 1 : 0);
			if (aiming == 0) {
				e_talk_aim(fx + face_x[e_play_dir] * 16, fy + face_y[e_play_dir] * 16);
				aiming = 1;
			} else if (dx != 0 || dy != 0) {
				int speed = aiming < 8 ? 1 : aiming < 24 ? 2 : 4;
				aiming++;
				e_talk_aim(aim_x + dx * speed, aim_y + dy * speed);
			} else
				aiming = 1;
			if (pressed & PAD_A)
				e_talk_key(E_KEY_NEXT);
			else if (pressed & PAD_B)
				e_talk_key(E_KEY_BACK);
			if (!e_talk_targeting(&aim_x, &aim_y))
				aiming = 0;
			touched = 1;
			a_held = 1;
		} else if (!e_talk_active() && e_hand_active()) {
			/* the hand (A held): the original's mouse; the pad moves it, slowly at first,
			 * faster the longer it is held (by the blanks gone, not the frames); the world goes
			 * on (gumps open: it waits, as with them) */
			static uint32_t hand_tick, hand_held;
			uint32_t gone = eb_blanks() - hand_tick;
			int dx = (held & (1UL << 23) ? 1 : 0) - (held & (1UL << 22) ? 1 : 0);
			int dy = (held & (1UL << 21) ? 1 : 0) - (held & (1UL << 20) ? 1 : 0);
			hand_tick = eb_blanks();
			if (gone > 6)
				gone = 6;
			e_hand_age((int) gone);
			if (e_hand_sliding()) {
				/* how many of a pile: left and right a step, up and down ten (again every
				 * sixth of a second held), the keypad's digits typed, * cleared */
				static uint32_t slid;
				uint32_t typed = eb_pad_take(E_PAD_TYPED);
				/* (a press, though let go before this frame, counts: pressed latches it) */
				int key = pressed & (1UL << 23) ? E_KEY_RIGHT : pressed & (1UL << 22) ? E_KEY_LEFT
					: pressed & (1UL << 20) ? E_KEY_UP : pressed & (1UL << 21) ? E_KEY_DOWN
					: dx > 0 ? E_KEY_RIGHT : dx < 0 ? E_KEY_LEFT : dy < 0 ? E_KEY_UP : dy > 0 ? E_KEY_DOWN : 0;
				if (key && ((pressed & 0xF00000UL) || eb_blanks() - slid >= 10)) {
					e_hand_key(key);
					slid = eb_blanks();
				}
				for (int d = 0; d < 10; d++)
					if (typed & 1u << d)
						e_hand_key(E_KEY_DIGIT + d);
				if (typed & KEY_STAR)
					e_hand_key(E_KEY_CLEAR);
				dx = dy = 0;
			}
			/* (the hand moved by the pad in the blank's interrupt: hand_vbl) */
			(void) hand_held;
			/* its buttons as the original's mouse's (a double click: two presses within
			 * DOUBLE_TICKS, the original's 12 given more room for a pad's thumb): C the left (a
			 * click looks, once those are past; a double click uses; held
			 * and moved, a drag from where it was pressed, put down as it is let go; on the how
			 * many slider, its OK), B the right (held: walk toward the hand; a double click: walk
			 * there), A tapped puts the hand away (on the slider: none), Option the paperdolls */
			static uint32_t c_first, b_first;
			static uint8_t c_down, c_drag, c_click, c_skip, b_click, b_quiet;
			static int16_t c_x, c_y;
			int16_t hx, hy;
			e_hand_where(&hx, &hy);
			if (pressed & PAD_A) {
				if (e_hand_sliding())
					e_hand_key(E_KEY_BACK);
				else {
					e_hand_close();
					c_click = b_click = 0;
				}
			}
			if (pressed & PAD_C) {
				if (e_hand_sliding()) {
					e_hand_key(E_KEY_NEXT);
					c_skip = 1;
				} else if (c_click && eb_blanks() - c_first <= DOUBLE_TICKS) {
					c_click = 0;
					c_skip = 1;
					e_hand_use();
				} else {
					c_first = eb_blanks();
					c_x = hx;
					c_y = hy;
					c_skip = 0;
				}
				c_down = 1;
				c_drag = 0;
			}
			if (c_down && (held & PAD_C)) {
				if (!c_skip && !c_drag && (hx != c_x || hy != c_y)) {
					c_drag = 1;
					c_click = 0;
					e_hand_grab(c_x, c_y);
				}
			} else if (c_down) {
				c_down = 0;
				if (c_drag)
					e_hand_drop();
				else if (!c_skip)
					c_click = 1;
				c_drag = 0;
			}
			if (c_click && !c_down && eb_blanks() - c_first > DOUBLE_TICKS) {
				c_click = 0;
				e_hand_look();
			}
			if (pressed & PAD_B) {
				if (b_click && eb_blanks() - b_first <= DOUBLE_TICKS) {
					int16_t x, y;
					uint8_t z;
					b_click = 0;
					b_quiet = 1;    /* (that press held: not walking toward the hand, the route on) */
					if (e_hand_spot(&x, &y, &z))
						walk_route_to(e_walk_frame(npcs[me].tf & 0x3ff, e_play_dir, 0), x, y, z);
				} else {
					b_click = 1;
					b_first = eb_blanks();
				}
			}
			if (b_click && eb_blanks() - b_first > DOUBLE_TICKS)
				b_click = 0;
			hand_walk_dx = hand_walk_dy = 0;
			if (!(held & PAD_B))
				b_quiet = 0;
			if ((held & PAD_B) && !b_quiet && e_hand_active() && !e_hand_sliding() && !e_inv_active()) {
				/* toward the hand from the avatar's feet: its 8 ways (a way within 22.5 degrees of
				 * an axis taken alone: 5 to 12 across), nothing when it is on the avatar */
				int fx = e_play_mid_x * 8 + 3 - e_play_az * 4, fy = e_play_mid_y * 8 + 3 - e_play_az * 4;
				int wx = hx - fx, wy = hy - fy, mx = wx < 0 ? -wx : wx, my = wy < 0 ? -wy : wy;
				if (mx > 4 || my > 4) {
					hand_walk_dx = (int8_t) (mx * 5 > my * 2 ? (wx > 0 ? 1 : -1) : 0);
					hand_walk_dy = (int8_t) (my * 5 > mx * 2 ? (wy > 0 ? 1 : -1) : 0);
					if (hx < 10 || hy < 10 || hx >= E_VIEW_W - 10 || hy >= E_VIEW_H - 10)
						hand_walk_len = e_combat_mode(-1) ? 2 : 3;
					else if (wx >= -69 && wx <= 81 && wy >= -39 && wy <= 51)
						hand_walk_len = 1;
					else
						hand_walk_len = 2;
				}
			}
			if (pressed & PAD_OPTION)
				e_inv_avatar_key();
			touched = 1;
			a_held = 1;
		} else if (!e_talk_active() && e_inv_active()) {
			/* containers open: the pad steps through the top one's items; A uses one (as it is
			 * let go: held, the hand), C moves it across, B shuts it, Option all; the world
			 * waits */
			static const uint32_t bit[6] = { 1UL << 20, 1UL << 21, 1UL << 22, 1UL << 23, PAD_B, PAD_C };
			static const int key[6] = { E_KEY_UP, E_KEY_DOWN, E_KEY_LEFT, E_KEY_RIGHT,
				E_KEY_BACK, E_KEY_TAKE };
			/* (the spellbook opened from them: its keys, the pad across its pages and spells, A
			 * casts, B shuts it) */
			void (*to)(int) = e_spell_active() ? e_spell_key : e_inv_key;
			for (int k = 0; k < 6; k++)
				if (pressed & bit[k])
					to(key[k]);
			if (a_tapped())
				to(E_KEY_NEXT);
			if ((pressed & PAD_OPTION) && !e_spell_active())
				e_inv_avatar_key();
			touched = 1;
			a_held = 1;
		} else if (e_talk_active()) {
			/* talking: A on (or the answer picked), the pad moves the pointer; the world waits */
			if (pressed & PAD_A)
				e_talk_key(E_KEY_NEXT);
			if (pressed & (1UL << 20))
				e_talk_key(E_KEY_UP);
			if (pressed & (1UL << 21))
				e_talk_key(E_KEY_DOWN);
			if (pressed & (1UL << 22))
				e_talk_key(E_KEY_LEFT);
			if (pressed & (1UL << 23))
				e_talk_key(E_KEY_RIGHT);
			/* the keypad: digits type a number asked for, * clears it, # takes it (as A) */
			uint32_t typed = eb_pad_take(E_PAD_TYPED);
			for (int d = 0; d < 10; d++)
				if (typed & 1u << d)
					e_talk_key(E_KEY_DIGIT + d);
			if (typed & KEY_STAR)
				e_talk_key(E_KEY_CLEAR);
			if (typed & KEY_HASH)
				e_talk_key(E_KEY_NEXT);
			if (pressed || typed)
				touched = 1;
			if (e_talk_active() || pressed & PAD_A)
				a_held = 1;     /* (the A that ended it is not a door's) */
		} else if (a_tapped()) {
			/* A (let go soon: held, the hand): the door ahead opened or shut (the engine's, as
			 * the original's doors do it); else the item ahead used, as the original's
			 * double-click */
			static const int8_t face_x[4] = { 0, 1, 0, -1 }, face_y[4] = { -1, 0, 1, 0 };
			struct EThing t;
			int door = e_door_ahead(e_walk_frame(type, e_play_dir, 0), e_play_ax, e_play_ay, e_play_az,
				face_x[e_play_dir], face_y[e_play_dir]);
			touched = 1;
			if (door >= 0) {
				/* (locked: its usecode says so) */
				if (!e_door_toggle(door) && e_ref_thing(door + 1, &t) && e_usable(t.tf))
					e_talk_use(&t);
			} else if (e_thing_ahead(e_play_ax, e_play_ay, e_play_az, face_x[e_play_dir], face_y[e_play_dir], e_inv_actionable, &t)
				&& !e_inv_open_thing(&t))
				e_talk_use(&t);
		} else if (pressed & PAD_PAUSE) {
			/* Pause: the save menu (the avatar where it is, to be saved) */
			touched = 1;
			if (!posed)
				e_world_avatar_place(e_play_ax, e_play_ay, e_play_az, e_play_dir);
			e_menu_open();
		} else if (pressed & PAD_C) {
			/* C: combat mode on or off (the original's C key) */
			touched = 1;
			e_combat_mode(!e_combat_mode(-1));
		} else if (pressed & PAD_OPTION) {
			/* Option: the avatar's paperdoll (again: the next party member's) */
			touched = 1;
			e_inv_avatar_key();
		} else if (pressed & PAD_B) {
			/* B: the NPC ahead (or the nearest within 2 cells) spoken to */
			static const int8_t face_x[4] = { 0, 1, 0, -1 }, face_y[4] = { -1, 0, 1, 0 };
			int number = e_world_npc_near(e_play_ax, e_play_ay, face_x[e_play_dir], face_y[e_play_dir]);
			touched = 1;
			if (number > 0)
				e_talk_start(number);
		}
	}

	int stepped = 0;            /* the avatar has made a step in this frame's ticks */
#ifdef ENGINE_FRAME_STEPS
	/* by frames, not time, so the frames hang on the frame count alone */
	uint32_t now = (sum_frames++ / ENGINE_FRAME_STEPS) * WALK_BLANKS;
	while (now - walk_tick >= WALK_BLANKS) {
#else
	/* a long frame (the card slow, a file opened again) not made up all at once: the avatar
	 * would jump */
	if (eb_blanks() - walk_tick > 3 * WALK_BLANKS)
		walk_tick = eb_blanks() - WALK_BLANKS;
	while (eb_blanks() - walk_tick >= WALK_BLANKS) {
#endif
		uint32_t held = eb_pad_held();
		int dx = 0, dy = 0, from_pad = 0, extra = 0;
		static uint8_t stood = 1;   /* (the last tick it did not walk) */
		walk_tick += WALK_BLANKS;
		if (held)
			touched = 1;
		if (e_talk_active() || e_inv_active() || e_menu_active() || e_view_active()) {
			a_held = (held & PAD_A) != 0;
			(void) eb_pad_take(E_PAD_WAYS); /* (the ways there are theirs) */
			continue;       /* (the hand alone: the world goes on, as under the original's mouse) */
		}
		/* the items' scripts a tick on; a function they (or the schedules) ask for run; faded
		 * out (asleep), nothing else */
#ifdef ENGINE_SPRITE_TEST
		{
			/* (a test: sprite ENGINE_SPRITE_TEST played by the avatar every two seconds) */
			static int sprite_ticks;
			if (++sprite_ticks % 15 == 0)
				e_sprite_play(ENGINE_SPRITE_TEST, (int16_t) (e_play_ax + 2), e_play_ay, 0, 0, 0, -1);
		}
#endif
#ifdef ENGINE_DIE_AT
		{
			/* (a test: the avatar killed t ticks in, as combat kills it) */
			static int die_ticks;
			if (++die_ticks == ENGINE_DIE_AT)
				e_world_kill_avatar();
		}
#endif
#ifdef ENGINE_INVISIBLE_TEST
		{
			static int ticks;
			if (++ticks == 60)
				npcs[me].flags |= 1;    /* (a test: the avatar invisible, 60 ticks in) */
		}
#endif
#ifdef ENGINE_SPEECH_TEST
		{
			static int ticks;
			if (++ticks == 60)  /* (a test: track ENGINE_SPEECH_TEST said, 60 ticks in; the avatar says if it played) */
				e_bark(0, e_speech_play(ENGINE_SPEECH_TEST) ? "speech" : "no speech", 600);
			static uint32_t start;
			if (ticks == 61)
				start = eb_speech_test_at();
			if (ticks == 61 + 30) {
				static char t[48];  /* (half a second on: how far it has read in, its channel) */
				snprintf(t, sizeof t, "read %lu c %d", (unsigned long) (eb_speech_test_at() - start), eb_speech_test_channel());
				e_bark(0, t, 600);
			}
		}
#endif
#ifdef ENGINE_TINT_TEST
		{
			static int ticks;
			if (++ticks == 60)
				npcs[me].status |= ENGINE_TINT_TEST;    /* (a test: the avatar's status so, its tint, 60 ticks in) */
		}
#endif
#ifdef ENGINE_CRIME_TEST
		{
			/* (a test: an attack seen to, as CallGuards, 60 ticks in) */
			extern void kind_report_crime(int ref, int16_t ox, int16_t oy, uint8_t oz, int owned, int hostile, int usable);
			static int ticks;
			if (++ticks == 60)
				kind_report_crime(0, 0, 0, 0, 0, 1, 0);
		}
#endif
#ifdef ENGINE_WEATHER_TEST
		{
			/* (a test: the weather of that type, 60 ticks in, the view by then shown) */
			static int ticks;
			if (++ticks == 60)
				e_weather_set(ENGINE_WEATHER_TEST);
		}
#endif
#ifdef ENGINE_UC_AT
		{
			/* (a test: function f asked for, event e, for the avatar, t ticks in: "t, f, e") */
			static const int at[3] = { ENGINE_UC_AT };
			static int ticks;
			if (++ticks == at[0]) {
				e_uc_request_function(at[1], -356, at[2]);
#ifdef ENGINE_GD_DEBUG
				e_uc_trace = 1;
#endif
			}
		}
#endif
		e_uc_scripts_step();
		{
			/* moved by a script (the opening's steps out of the moongate): there now */
			uint16_t tf;
			if (e_world_avatar_pose(&e_play_ax, &e_play_ay, &e_play_az, &tf)) {
				e_mover_set(0, e_uc_dont_move() ? 0 : tf, e_play_ax, e_play_ay, e_play_az);
				e_follow(0);
			}
		}
		if (e_uc_quake_step())
			eb_jolt();
		{
			int f, it, ev;
			if (e_uc_request(&f, &it, &ev)) {
				uint16_t tf;
				e_talk_start_ref(f, it, ev);
				if (e_world_avatar_pose(&e_play_ax, &e_play_ay, &e_play_az, &tf)) {
					e_mover_set(0, e_uc_dont_move() ? 0 : tf, e_play_ax, e_play_ay, e_play_az);     /* (moved by it: MoveObject) */
					e_follow(0);
				}
				continue;
			}
		}
		if (e_uc_faded())
			continue;
		a_held = (held & PAD_A) != 0;
		if (e_uc_dont_move() || e_world_avatar_down())
			continue;           /* (held, or knocked out: the pad not taken) */
		/* a frame longer than a tick: the tick's scripts above made up, the avatar's second
		 * step not: a cell a frame at the most, the walk slower where the frames are long (as
		 * the original's on a slow machine), not two cells at once and then a pause */
		if (WALK_ONE && stepped)
			continue;
#ifdef ENGINE_DESKTOP
		/* (the hand always out: the keys' ways walk as the pad's, the hand's right button else) */
		if (e_hand_active() && (!e_play_desktop || e_hand_sliding() || !(held & PAD_WAYS))) {
#else
		if (e_hand_active()) {
#endif
			/* the hand's: the pad moves it; its right button (B) held walks toward it */
			dx = hand_walk_dx;
			dy = hand_walk_dy;
			if (dx == 0 && dy == 0)
				hand_walk_on = 0;
			else {
				/* (a half: every other tick, from the first; one and a half: a second step every
				 * other tick) */
				if (!hand_walk_on) {
					hand_walk_on = 1;
					hand_walk_credit = hand_walk_len == 1;
				}
				hand_walk_credit = (uint8_t) (hand_walk_credit + hand_walk_len);
				if (hand_walk_credit < 2)
					continue;   /* (walking on, not a step this tick: nor standing, nor fighting) */
				else {
					hand_walk_credit -= 2;
					extra = hand_walk_credit >= 2;
					if (extra)
						hand_walk_credit -= 2;
				}
			}
		} else if (touched) {
			/* the ways held; else one tapped since the last tick and let go before it (a tick
			 * every 8 blanks: a quick tap to turn to a door fell between two and was lost) */
			uint32_t ways = eb_pad_take(E_PAD_WAYS);
			if (!(held & 0xF00000UL))
				held |= ways & 0xF00000UL;
			dx = (held & (1UL << 23) ? 1 : 0) - (held & (1UL << 22) ? 1 : 0);
			dy = (held & (1UL << 21) ? 1 : 0) - (held & (1UL << 20) ? 1 : 0);
			from_pad = dx != 0 || dy != 0;
		}
		if (touched && (dx != 0 || dy != 0))
			walk_route_on = 0;  /* (the pad or the button: the walk there given up) */
		else if (touched && walk_route_on)
			walk_route_step(e_walk_frame(type, e_play_dir, 0), &dx, &dy);
#if defined ENGINE_DEMO_SQUARE || defined ENGINE_DEMO_LINE || defined ENGINE_DEMO_ROUTE
		if (0) {                    /* (the test's walk whatever the pad has done: A, to end a talk) */
#else
		if (touched) {
#endif
#ifdef ENGINE_DEMO_FROM         /* (the test's walk from that many blanks in: an opening talked through first) */
		} else if (eb_blanks() < ENGINE_DEMO_FROM) {
#endif
#ifdef ENGINE_DEMO_LINE
		} else {
			/* (the test's line: west to that many cells from where it began and back east, by
			 * where the avatar is, and back to the line's row where a step slipped off it: the
			 * same ground whatever the frames' lengths, to compare builds) */
			/* (-DENGINE_DEMO_PLACE=x,y: put there first, the party left to follow; -DENGINE_DEMO_NORTH:
			 * the line north and back south instead) */
			static int16_t line_x, line_y, line_was, line_ticks;
			static int8_t line_way;
#ifdef ENGINE_DEMO_NORTH
#define LINE_ALONG e_play_ay
#define LINE_ACROSS e_play_ax
#else
#define LINE_ALONG e_play_ax
#define LINE_ACROSS e_play_ay
#endif
			if (line_way == 0) {
#ifdef ENGINE_DEMO_PLACE
				static const int16_t place[2] = { ENGINE_DEMO_PLACE };
				e_play_ax = place[0];
				e_play_ay = place[1];
				e_play_az = 0;
				e_world_avatar_place(e_play_ax, e_play_ay, e_play_az, e_play_dir);
				e_mover_set(0, e_walk_frame(type, e_play_dir, 0), e_play_ax, e_play_ay, e_play_az);
				e_follow(0);
#endif
				line_way = -1;
				line_x = (int16_t) (LINE_ALONG & ~7);   /* (builds begin it a cell or two apart: the same ends) */
				line_y = LINE_ACROSS;
			}
			/* (turned at each end; and where it has not got on for 16 ticks: something in the way) */
			if (LINE_ALONG != line_was) {
				line_was = LINE_ALONG;
				line_ticks = 0;
			}
			if ((line_way < 0 && LINE_ALONG <= line_x - ENGINE_DEMO_LINE) || (line_way > 0 && LINE_ALONG >= line_x)
				|| ++line_ticks > 16) {
				line_way = (int8_t) -line_way;
				line_ticks = 0;
			}
#ifdef ENGINE_DEMO_NORTH
			dy = line_way;
			dx = e_play_ax < line_y ? 1 : e_play_ax > line_y ? -1 : 0;
#else
			dx = line_way;
			dy = e_play_ay < line_y ? 1 : e_play_ay > line_y ? -1 : 0;
#endif
		}
#else
		} else {
			dx = demo[demo_leg].dx;
			dy = demo[demo_leg].dy;
			if (--demo_left == 0) {
				demo_leg = (uint8_t) ((demo_leg + 1) % (sizeof demo / sizeof demo[0]));
				demo_left = (uint8_t) demo[demo_leg].n;
			}
		}
#endif
		if (dx == 0 && dy == 0 && !posed && e_combat_mode(-1)) {
			/* in combat, the pad leaving it be: the avatar fights on its own */
			int fx, fy;
			uint16_t tf;
			int r = e_world_avatar_fight(&fx, &fy, &tf);
			if (r == 1) {
				dx = fx;
				dy = fy;
			} else if (r == 2) {
				e_mover_set(0, e_uc_dont_move() ? 0 : tf, e_play_ax, e_play_ay, e_play_az);
				swing_ticks = 2;
			}
		}
		if (swing_ticks > 0 && --swing_ticks == 0)
			e_mover_set(0, e_walk_frame(type, e_play_dir, 0), e_play_ax, e_play_ay, e_play_az);
		if (dx == 0 && dy == 0) {
			/* the party settles about it */
			stood = 1;
			e_world_avatar_place(e_play_ax, e_play_ay, e_play_az, e_play_dir);
			e_world_party_step(0);
			continue;
		}
		if (e_uc_vehicle()) {
			/* sailing: the barge steered (4 cells a step), the avatar where it carried it (seated
			 * still) */
			uint16_t tf;
			e_world_steer(e_way_of(dx, dy));
			if (e_world_avatar_pose(&e_play_ax, &e_play_ay, &e_play_az, &tf)) {
				e_mover_set(0, e_uc_dont_move() ? 0 : tf, e_play_ax, e_play_ay, e_play_az);
				moved = 1;
				stepped = 1;
			}
			continue;
		}
		if (posed) {
			/* up out of the chair or the bed first */
			e_world_avatar_stand();
			posed = 0;
			continue;
		}
		{
			/* standing, the pad another way: this tick it turns only (a tap turns it to look;
			 * held on, it walks from the next) */
			uint8_t dir = (uint8_t) (dy < 0 ? 0 : dx > 0 ? 1 : dy > 0 ? 2 : 3);
			if (stood && from_pad && dir != e_play_dir && !e_uc_vehicle()) {
				e_play_dir = dir;
				stood = 0;
				e_mover_set(0, e_walk_frame(type, e_play_dir, 0), e_play_ax, e_play_ay, e_play_az);
				e_world_avatar_place(e_play_ax, e_play_ay, e_play_az, e_play_dir);
				continue;
			}
			stood = 0;
		}
		walking = 1;
		e_play_dir = (uint8_t) (dy < 0 ? 0 : dx > 0 ? 1 : dy > 0 ? 2 : 3);
		e_mover_self(0);            /* the avatar out of its own way */
		int step = e_walk(e_walk_frame(type, e_play_dir, 0), &e_play_ax, &e_play_ay, &e_play_az, dx, dy, 1);
		e_mover_self(-1);
		e_world_avatar_place(e_play_ax, e_play_ay, e_play_az, e_play_dir);
		e_world_party_step(step == E_STEP_MADE);
		if (step != E_STEP_MADE)
			continue;
		walk_steps++;
		moved = 1;
		stepped = 1;
		if (extra) {
			e_mover_self(0);
			step = e_walk(e_walk_frame(type, e_play_dir, 0), &e_play_ax, &e_play_ay, &e_play_az, dx, dy, 1);
			e_mover_self(-1);
			e_world_avatar_place(e_play_ax, e_play_ay, e_play_az, e_play_dir);
			e_world_party_step(step == E_STEP_MADE);
			if (step == E_STEP_MADE)
				walk_steps++;
		}
	}
	if (walking || moved)
		e_mover_set(0, e_walk_frame(type, e_play_dir, walk_steps), e_play_ax, e_play_ay, e_play_az);
	if (!e_talk_active() && !e_inv_active() && !e_menu_active() && !e_uc_faded()
		&& !e_view_active())
		eb_palette_cycle();
	if (!e_talk_active() && !e_inv_active() && !e_menu_active() && !e_view_active())
	{
		if (!posed)
			e_world_avatar_place(e_play_ax, e_play_ay, e_play_az, e_play_dir);
		uint32_t t0 = eb_clock();
		e_world_step(world_clock(), e_play_ax, e_play_ay);
		world_time += eb_clock() - t0;
#ifdef E_WORLD_PARTS
		if (eb_clock() - t0 > 6u * eb_blank_clock()) {
			extern uint32_t e_world_parts[8];
			char t[160];
			snprintf(t, sizeof t, "world %lu at %lu: pick %lu things %lu eggs %lu (hatching %lu, kinds %lx) sprites %lu status %lu npcs %lu\n",
				e_play_tenths(eb_clock() - t0), (unsigned long) eb_blanks(), e_play_tenths(e_world_parts[0]), e_play_tenths(e_world_parts[1]),
				e_play_tenths(e_world_parts[2]), e_play_tenths(e_world_parts[6]), (unsigned long) e_world_parts[7], e_play_tenths(e_world_parts[3]), e_play_tenths(e_world_parts[4]), e_play_tenths(e_world_parts[5]));
			eb_log(t);
		}
#endif
#ifdef ENGINE_FRAME_LOG
		e_play_fl_world += eb_clock() - t0;
#endif
	}
#ifdef ENGINE_BARK_TEST
	/* a line over mover 1 every two seconds, to see barks drawn */
	{
		static uint32_t said;
		if (world_clock() / 120 != said) {
			said = world_clock() / 120;
			e_bark(1, e_text(1, 128), 90);
		}
	}
#endif
	if (moved)
		e_follow(0);
}

/* The game, frame after frame: the walk's update, the view drawn, what is open over it, the frame
 * shown (kept to the avatar's steps: pace), the logs. */
void e_play_run(void)
{
	char text[320];
	int16_t x = 880, y = 1330;
	uint32_t frame = 0, mark_ticks, mark_frame = 0, last_shown, worst = 0;


#ifdef ENGINE_ROUTE_BENCH
	route_bench();
#endif
	eb_log("engine test: running\n");
	mark_ticks = last_shown = eb_blanks();
	for (;;) {
#ifdef ENGINE_STAGES
		eb_stage_frame_begin();
#endif
		e_music_service();
#ifdef ENGINE_STAGES
		eb_stage_part(0);
#endif
#ifndef ENGINE_NO_PACE
		int pace_plainly = !e_talk_active() && !e_inv_active() && !e_menu_active() && !e_view_active()
			&& !e_uc_faded();
		if (pace_plainly && pace_stepped) {
			/* (1): the next step's tick waited for, if a frame would not be done by it */
			int32_t to_due = (int32_t) (walk_tick + WALK_BLANKS - eb_blanks());
			if (to_due > 0 && to_due < pace_plain)
				pace_wait(walk_tick + WALK_BLANKS);
		}
		uint32_t pace_began = eb_blanks(), pace_tick_was = walk_tick;
		uint16_t pace_steps_was = walk_steps;
#endif
#ifdef ENGINE_FRAME_LOG
		{
			uint32_t t0 = eb_clock();
			walk_update();
			e_play_fl_update += eb_clock() - t0;
		}
#else
		walk_update();
#endif
#ifndef ENGINE_NO_PACE
		int pace_step = walk_steps != pace_steps_was;
		if (walk_tick != pace_tick_was)
			pace_stepped = (uint8_t) pace_step;
#endif
#ifdef ENGINE_STAGES
		eb_stage_part(1);
#endif
		x = (int16_t) (e_play_ax - E_VIEW_CELLS_X / 2);
		y = (int16_t) (e_play_ay - E_VIEW_CELLS_Y / 2);
		{
			int16_t cx, cy;     /* (centred elsewhere by the usecode: the ferry summoned) */
			if (e_uc_camera(&cx, &cy)) {
				x = (int16_t) (cx - E_VIEW_CELLS_X / 2);
				y = (int16_t) (cy - E_VIEW_CELLS_Y / 2);
			}
		}
		/* talking, the world waits: once each frame holds what it shows, nothing is drawn
		 * till it changes (the letters, a shape each, would halve the frame rate) */
		static uint32_t talk_seen, talk_drawn;
		if (e_talk_active() || e_inv_active() || e_menu_active()) {
			if (e_talk_changes() + e_inv_changes() + e_menu_changes() != talk_seen) {
				talk_seen = e_talk_changes() + e_inv_changes() + e_menu_changes();
				talk_drawn = 0;
			} else if (talk_drawn >= (uint32_t) eb_surfaces()) {
				uint32_t t = eb_blanks();
				while (eb_blanks() == t)
					;
				continue;
			}
			talk_drawn++;
		}
		struct ESurface *drawing = eb_surface((frame + 1) % eb_surfaces());
#ifdef ENGINE_BLEND_CHECK
		eb_blend_spare(eb_surface((frame + 2) % eb_surfaces()));
#endif
		e_set_view(x, y);
		{
			int16_t vx, vy;
			e_view_corner(&vx, &vy);
			e_play_mid_x = (int16_t) (E_VIEW_CELLS_X / 2 + x - vx);
			e_play_mid_y = (int16_t) (E_VIEW_CELLS_Y / 2 + y - vy);
		}
#if !defined ENGINE_FRAME_SUMS && ENGINE_PLAN_TENTHS > 0
		/* the building ahead: on till that long since the last frame was shown. A walk's cell is
		 * 8 blanks; what follows the building (the view copied, the movers, the GPU waited for)
		 * is two or so, and a step begun just before the time another two */
#ifdef ENGINE_FRAME_LOG
		{
			uint32_t t0 = eb_clock();
			e_plan_until(frame_began + (uint32_t) eb_blank_clock() * ENGINE_PLAN_TENTHS / 10);
			e_play_fl_plan += eb_clock() - t0;
		}
#else
		e_plan_until(frame_began + (uint32_t) eb_blank_clock() * ENGINE_PLAN_TENTHS / 10);
#endif
#endif
		/* (the speech's ring topped up between the world's turn and the drawing too: a long
		 * one of either is most of the ring's 128 ms) */
		eb_sound_service();
		if (e_uc_faded())
			eb_clear(drawing, 0, 0, E_VIEW_W, E_VIEW_H);  /* (faded out: asleep) */
		else
			e_draw(drawing);
#ifdef ENGINE_STAGES
		eb_finish();
		eb_stage_part(2);
		eb_stage_cells(drawing);
#endif
		if (e_talk_active()) {
			e_talk_draw(drawing);
			eb_finish();
		} else if (e_inv_active() || e_hand_active()) {
			e_inv_draw(drawing);
			e_spell_draw(drawing);
			e_hand_draw(drawing);
			eb_finish();
		}
		if (e_view_active()) {
			e_view_draw(drawing);
			eb_finish();
		}
		if (e_menu_active()) {
			e_menu_draw(drawing);
			eb_finish();
		}
#ifdef ENGINE_DESKTOP
		/* (the pointer: the hand put away (a conversation), or under a menu or the map) */
		if (e_play_desktop && (!e_hand_active() || e_menu_active() || e_view_active()) && !e_uc_faded()) {
			e_draw_pointer(drawing, 0, ptr_x, ptr_y);
			eb_finish();
		}
#endif
#ifdef ENGINE_FRAME_SUMS
		/* each frame's pixels summed, to compare builds (the frames hang on the frame count
		 * alone, not on time) */
		if (frame < 400) {
			const uint32_t *p = (const uint32_t *) drawing->pixels;
			uint32_t sum = 0;
			for (int i = 0; i < E_VIEW_W * E_VIEW_H / 4; i++)
				sum = (sum << 1 | sum >> 31) ^ p[i];
			snprintf(text, sizeof text, "sum %lu %08lx\n", (unsigned long) frame,
				(unsigned long) sum);
			eb_log(text);
		}
#endif
#if !defined ENGINE_NO_PACE
		if (pace_plainly && pace_step) {
			/* (2): a step's frame shown pace_late blanks after its tick */
			uint32_t need = eb_blanks() - walk_tick;
			uint8_t most = 0, next = 0;
			pace_costs[pace_at++ & 7] = (uint8_t) (need > 255 ? 255 : need);
			for (int k = 0; k < 8; k++) {
				uint8_t c = pace_costs[k];
				if (c > most) {
					next = most;
					most = c;
				} else if (c > next)
					next = c;
			}
			if (next < 3)
				next = 3;
			if (next > WALK_BLANKS)
				next = WALK_BLANKS;
			if (next > pace_late)
				pace_late = next;
			else if (next < pace_late && (pace_at & 7) == 0)
				pace_late--;
			if (need > pace_late)
				pace_over += need - pace_late;
			/* (a frame with no step in it costs no more than one with) */
			if (need < pace_plain)
				pace_plain = (uint8_t) (need < 1 ? 1 : need);
			pace_wait(walk_tick + pace_late);
		} else if (pace_plainly) {
			uint32_t cost = eb_blanks() - pace_began;
			if (cost < 1)
				cost = 1;
			if (cost > WALK_BLANKS)
				cost = WALK_BLANKS;
			if (cost >= pace_plain) {
				pace_plain = (uint8_t) cost;
				pace_plains = 0;
			} else if (++pace_plains >= 8) {
				pace_plain--;
				pace_plains = 0;
			}
		}
#endif
		eb_show(drawing);
		frame_began = eb_clock();
		frame++;
		eb_frame_done(frame);
#ifdef ENGINE_DOOR_TEST         /* (a test: from,every, in blanks: the door nearest the avatar in view opened and shut) */
		{
			static const uint32_t span[2] = { ENGINE_DOOR_TEST };
			static int test_door = -2;
			static uint32_t door_due;
			if (eb_blanks() >= span[0] && test_door == -2) {
				int16_t px = e_play_ax, py = e_play_ay;
				uint8_t pz = e_play_az;
				uint16_t ptf = 721;     /* (the avatar's shape: its footprint is what matters) */
				int best = 1000;
				test_door = -1;
				for (int dy = -9; dy <= 9; dy++)
					for (int dx = -14; dx <= 14; dx++) {
						int d = e_door_at(ptf, (int16_t) (px + dx), (int16_t) (py + dy), pz);
						int far = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
						if (d >= 0 && far < best) {
							best = far;
							test_door = d;
						}
					}
				snprintf(text, sizeof text, "door test: door %d, %d cells off\n", test_door, best);
				eb_log(text);
				door_due = eb_blanks() + span[1];
			}
			if (test_door >= 0 && eb_blanks() >= door_due) {
				int did = e_door_toggle(test_door);
				/* (and so far: its parts drawn again as noted; areas drawn again whole, by why) */
				snprintf(text, sizeof text, "door toggled (%d) before f %lu; parts %lu, whole %lu %lu %lu %lu %lu %lu, "
					"lists %lu\n", did, (unsigned long) frame, (unsigned long) e_stats.door_parts,
					(unsigned long) e_stats.door_falls[0], (unsigned long) e_stats.door_falls[1],
					(unsigned long) e_stats.door_falls[2], (unsigned long) e_stats.door_falls[3],
					(unsigned long) e_stats.door_falls[4], (unsigned long) e_stats.door_falls[5],
					(unsigned long) e_stats.door_lists);
				eb_log(text);
				door_due = eb_blanks() + span[1];
			}
		}
#endif
#ifdef ENGINE_WALK_SUMS         /* (from,to, in blanks: the counts at each, one line: a walk measured with no log in it) */
		{
			static const uint32_t at[2] = { ENGINE_WALK_SUMS };
			static uint8_t said;
			if (said < 2 && eb_blanks() >= at[said]) {
				said++;
				snprintf(text, sizeof text, "sums at %lu: frames %lu steps %u missing %lu planned %lu areas %lu "
					"ceilings %lu idle %lu again %lu turned %lu busy %lu copied %lu at %d,%d\n", (unsigned long) eb_blanks(),
					(unsigned long) frame, walk_steps, (unsigned long) e_stats.missing,
					(unsigned long) e_stats.planned, (unsigned long) e_stats.rebuilds,
					(unsigned long) e_stats.ceilings, e_play_tenths(e_stats.idle_time),
					(unsigned long) e_stats.plan_again, (unsigned long) e_stats.doors_turned,
					(unsigned long) e_stats.busy_plans, (unsigned long) e_stats.cells_copied, e_play_ax, e_play_ay);
				eb_log(text);
#ifdef ENGINE_IO_SUMS
				eb_io_sums(said);
#endif
			}
		}
#endif
#ifdef ENGINE_FRAME_LOG         /* (from,to, in blanks since the start: each frame then: its blanks and what it built) */
#if !defined ENGINE_NO_PACE
#define FL_OVER pace_over
#define FL_WAITED pace_waited
#else
#define FL_OVER 0
#define FL_WAITED 0
#endif
		{
			static const uint32_t span[2] = { ENGINE_FRAME_LOG };
			static uint32_t was[10];
			uint32_t is[10] = { e_stats.rebuilds, e_stats.build_time, e_stats.planned, e_stats.order_time,
				e_stats.object_time, e_stats.copy_time, e_stats.sound_reads, e_stats.sound_read,
				e_stats.sound_left_out + e_stats.sound_cut, walk_steps };
			if (eb_blanks() >= span[0] && eb_blanks() < span[1]) {
				snprintf(text, sizeof text, "f %lu: %lu blanks; areas %lu (planned %lu) stage %lu; tenths: build %lu "
					"(order %lu) copy %lu movers %lu why %lx at %lu; sounds read %lu (%lu bytes) out %lu; update %lu (world %lu) plan %lu card %lu steps %lu late %lu waited %lu\n", (unsigned long) frame, (unsigned long) (eb_blanks() - last_shown),
					(unsigned long) (is[0] - was[0]), (unsigned long) (is[2] - was[2]),
					(unsigned long) e_stats.plan_stage, (unsigned long) e_play_tenths(is[1] - was[1]),
					(unsigned long) e_play_tenths(is[3] - was[3]), (unsigned long) e_play_tenths(is[5] - was[5]),
					(unsigned long) e_play_tenths(is[4] - was[4]), (unsigned long) e_stats.why, (unsigned long) eb_blanks(),
					(unsigned long) (is[6] - was[6]), (unsigned long) (is[7] - was[7]), (unsigned long) (is[8] - was[8]),
					e_play_tenths(e_play_fl_update), e_play_tenths(e_play_fl_world), e_play_tenths(e_play_fl_plan), e_play_tenths(e_play_fl_card),
					(unsigned long) (is[9] - was[9]), (unsigned long) FL_OVER, (unsigned long) FL_WAITED);
				eb_log(text);
				{
					/* (what makes areas draw again, when any did; where the avatar is) */
					static uint32_t was2[5];
					uint32_t falls = 0;
					for (int k = 0; k < 6; k++)
						falls += e_stats.door_falls[k];
					uint32_t is2[5] = { e_stats.anim_lost, falls, e_stats.doors_turned, e_stats.ceilings,
						e_stats.plan_again };
					static uint32_t stale_was;
					if (memcmp(is2, was2, 4 * sizeof is2[0]) != 0 || (frame & 15) == 0
						|| e_stats.stale_shown != stale_was) {
						stale_was = e_stats.stale_shown;
						snprintf(text, sizeof text, "g %lu: at %d,%d lost %lu falls %lu turned %lu ceilings %lu again %lu stale %lu\n",
							(unsigned long) frame, e_play_ax, e_play_ay, (unsigned long) is2[0], (unsigned long) is2[1],
							(unsigned long) is2[2], (unsigned long) is2[3], (unsigned long) is2[4],
							(unsigned long) e_stats.stale_shown);
						eb_log(text);
						memcpy(was2, is2, sizeof is2);
					}
				}
			}
			e_play_fl_update = e_play_fl_world = e_play_fl_plan = e_play_fl_card = 0;
#if !defined ENGINE_NO_PACE
			pace_over = pace_waited = 0;
#endif
			e_stats.why = 0;
			e_stats.plan_stage = 0;
			memcpy(was, is, sizeof was);
		}
#endif
#ifdef ENGINE_LONG_FRAMES       /* (each frame of that many blanks or more: what it built) */
		{
			static uint32_t was[5];
			uint32_t is[5] = { e_stats.rebuilds, e_stats.build_time, e_stats.chunk_time, e_stats.order_time,
				e_stats.object_time };
			if (eb_blanks() - last_shown >= ENGINE_LONG_FRAMES && frame > 1) {
				snprintf(text, sizeof text, "long %lu: %lu b, areas %lu why %lx, build %lu (chunks %lu order %lu) movers %lu at %d,%d\n",
					(unsigned long) frame, (unsigned long) (eb_blanks() - last_shown), (unsigned long) (is[0] - was[0]),
					(unsigned long) e_stats.why,
					(unsigned long) (is[1] - was[1]), (unsigned long) (is[2] - was[2]), (unsigned long) (is[3] - was[3]),
					(unsigned long) (is[4] - was[4]), e_play_ax, e_play_ay);
				eb_log(text);
			}
			memcpy(was, is, sizeof was);
#ifndef ENGINE_FRAME_LOG
			e_stats.why = 0;
#endif
		}
#endif
#ifdef ENGINE_SAVE_AT           /* (a test: the game saved at that frame, "frame, slot") */
		{
			static const int16_t save_at[2] = { ENGINE_SAVE_AT };
			if (frame == (uint32_t) save_at[0]) {
				snprintf(text, sizeof text, "save %d at %lu: %d, avatar %d,%d\n", save_at[1],
					(unsigned long) frame, e_save_game(save_at[1]), e_play_ax, e_play_ay);
				eb_log(text);
			}
		}
#endif
#ifdef ENGINE_JOIN
		if ((frame & 15) == 0)
			for (int k = 0; k < nnpcs; k++)
				if (npcs[k].number == ENGINE_JOIN) {
					snprintf(text, sizeof text, "join %lu: %d,%d avatar %d,%d\n", (unsigned long) frame,
						npcs[k].x, npcs[k].y, e_play_ax, e_play_ay);
					eb_log(text);
				}
#endif
		if (eb_blanks() - last_shown > worst && frame > 1)
			worst = eb_blanks() - last_shown;
		last_shown = eb_blanks();
		if ((frame & 63) == 0) {
			uint32_t now = eb_blanks(), fps10 = (frame - mark_frame) * 600 / (now - mark_ticks);
			/* the timings in blanks, to a tenth */
#define T(v) e_play_tenths(v) / 10, e_play_tenths(v) % 10
			snprintf(text, sizeof text, "fps %lu.%lu (frame %lu) areas %lu shapes %luK; blanks: "
				"build %lu.%lu (chunks %lu.%lu: regions %lu.%lu cells %lu.%lu; order %lu.%lu) "
				"copy %lu.%lu movers %lu.%lu (fronts %lu.%lu) finish %lu.%lu shapes read "
				"%lu.%lu; worst %lu; misses %lu finds %lu cands %lu cmp %lu dry %lu\n",
				(unsigned long) fps10 / 10, (unsigned long) fps10 % 10, (unsigned long) frame,
				(unsigned long) e_stats.rebuilds, (unsigned long) e_stats.shape_bytes / 1024,
				T(e_stats.build_time), T(e_stats.chunk_time), T(e_stats.region_time),
				T(e_stats.cells_time), T(e_stats.order_time), T(e_stats.copy_time),
				T(e_stats.object_time), T(e_stats.front_time), T(e_stats.finish_time),
				T(e_stats.load_time), (unsigned long) worst, (unsigned long) e_stats.front_misses,
				(unsigned long) e_stats.near_finds, (unsigned long) e_stats.front_cands,
				(unsigned long) e_stats.front_compares, (unsigned long) eb_sound_dry());
			e_stats.near_finds = e_stats.front_cands = e_stats.front_compares = 0;
#undef T
			text[255] = 0;          /* (the GameDrive's debug text's most) */
			e_stats.pair_tests = 0;
			e_stats.region_time = e_stats.cells_time = 0;
			worst = 0;
			e_stats.load_time = e_stats.chunk_time = e_stats.order_time = 0;
			e_stats.front_time = e_stats.front_misses = 0;
			e_stats.build_time = e_stats.copy_time = e_stats.object_time = e_stats.finish_time = 0;
			eb_log(text);
			snprintf(text, sizeof text, "plans %lu made, %lu drawn; %lu steps, %lu begun again\n",
				(unsigned long) e_stats.plans, (unsigned long) e_stats.planned,
				(unsigned long) e_stats.plan_steps, (unsigned long) e_stats.plan_again);
			eb_log(text);
			snprintf(text, sizeof text, "world %lu.%lu blanks over 64 frames\n", e_play_tenths(world_time) / 10,
				e_play_tenths(world_time) % 10);
			eb_log(text);
			world_time = 0;
			if (e_stats.routes_planned != 0) {
				/* routes planned (found), steps tried, blanks spent in all and the most one took */
				snprintf(text, sizeof text, "routes %lu steps %lu blanks %lu.%lu worst %lu.%lu\n",
					(unsigned long) e_stats.routes_planned, (unsigned long) e_stats.route_steps,
					e_play_tenths(e_stats.route_time) / 10, e_play_tenths(e_stats.route_time) % 10,
					e_play_tenths(e_stats.route_worst) / 10, e_play_tenths(e_stats.route_worst) % 10);
				eb_log(text);
			}
			mark_ticks = now;
			mark_frame = frame;
		}
	}
}
