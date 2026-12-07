/* What world.c (the clock, the periods, walking) and kinds.c (what each kind of schedule does)
 * share. Not part of the engine's interface (engine.h). */
#ifndef KINDS_H
#define KINDS_H

#include "engine.h"

#define MOST_NPCS E_NPCS_MOST
#define SPAWNED E_SPAWNED
#define STEP_BLANKS 10          /* an NPC walks a cell every 10 blanks: 6 a second */
#define TICK_BLANKS 10          /* the original's schedule ticks (its waits), a step's time */

/* the kinds (schedule types, the original's work types) */
#define K_COMBAT 0
#define K_HOR_PACE 1
#define K_VER_PACE 2
#define K_TALK 3
#define K_DANCE 4
#define K_EAT 5
#define K_FARM 6
#define K_SHOP 7
#define K_MINER 8
#define K_HOUND 9
#define K_STAND 10
#define K_LOITER 11
#define K_WANDER 12
#define K_SMITH 13
#define K_SLEEP 14
#define K_WAIT 15
#define K_MAJOR_SIT 16
#define K_GRAZE 17
#define K_BAKE 18
#define K_SEW 19
#define K_SHY 20
#define K_LAB 21
#define K_THIEF 22
#define K_WAITER 23
#define K_KIDS 25
#define K_EAT_INN 26
#define K_DUEL 27
#define K_PREACH 28
#define K_PATROL 29
#define K_DESK 30
#define K_GOTO_ITEM 32
#define K_SIT 35
#define K_READ 37
#define K_PAY_RESPECTS 38
#define K_ARCHERY 40
#define K_FENCING 41
#define K_READY_HAND 42
#define K_PAUSE 43
#define K_MOVE_ITEM 44
#define K_TAG 46
#define K_GOTO_PLACE 49
#define K_GOTO_REM_L 50
#define K_CHECK_AREA 52
#define K_GRAB_ITEM 33
#define K_DROP_ITEM 34
#define K_FILL_BUCKET 36
#define K_FILL_TROUGH 39
#define K_CHECK_LIGHT 45
#define K_CHECK_SHUTTERS 51
#define K_FOLLOW 31             /* the party's: following the avatar */
#define K_ARREST 48             /* a guard's: up to the avatar, then its arrest (0x625) */
#define K_BOARD 47              /* a party member to its seat on a barge (BoardBargeSchedule) */

/* a level of what an NPC does: a kind pushed over another runs, then the other goes on (as the
 * original's schedule stack): its state, its two arguments, a counter */
struct Level {
	uint8_t kind, state;
	int16_t x, y;
	uint8_t counter;
};
#define LEVELS 4

#define W_NONE 0
#define W_PATH 1                /* a route to a goal near (start_path) */
#define W_PLACE 2               /* to its schedule's place, near or far */

struct Doing {
	struct Level level[LEVELS];
	uint8_t depth;              /* levels in use; level[depth - 1] runs */
	int16_t result;             /* how the last walk or level pushed ended: < 0 blocked (a walk
	                             * to an item: its type) */
	uint8_t dir;                /* facing 0-3 (north, east, south, west) */
	uint8_t pose;               /* the frame shown (0-15: 0 standing, 10 sitting, ...) */
	uint8_t face8;              /* the way (0-7) to face at the end of a walk */
	uint8_t walking;            /* W_ */
	uint8_t toggle;
	int16_t value;              /* the original's scheduleValue */
	int16_t mark_x, mark_y;     /* where something began (the original's sVr) */
	int16_t place_x, place_y;   /* its schedule's place */
	int16_t goal_x, goal_y;     /* where it is walking */
	uint8_t goal_z, limit;
	uint16_t steps;
	int16_t wait;               /* blanks before it does the next thing */
	int8_t door;                /* a door it opened and is to shut behind it, or -1 */
	uint8_t nearest;            /* the nearest it has been to that door */
	int8_t route;               /* the route it walks, or -1 */
	uint8_t no_route, retry, replans;
	uint16_t held[4];           /* the items it carries (type-frame words; 0: none) */
	struct EThing use;          /* the bed it sleeps in */
	struct EThing cover;        /* the bed's cover it turned over it (tf 0: none) */
	int16_t spot_x, spot_y;     /* where it got into bed */
	uint8_t spot_z;
	uint8_t pc, script_len, loops, mark;
	uint8_t script[30];         /* a script of poses and waits (kinds.c's S_ ops) */
	uint8_t lost;               /* a party member too far from its place (walks, or is put, back) */
	uint8_t scripted;           /* a usecode script holds it (its schedule waits meanwhile) */
	uint8_t attack_mode;        /* in combat (the original's ATTACK_: 0 nearest, 7 flee, ...) */
	int16_t oppressor;          /* the NPC it flees or answers (SetOppressor), or -1 */
};

extern struct Doing doing[MOST_NPCS];
extern struct ENpc *npc;
extern int nnpc;
extern int first_spawned;        /* no spawned monster is before this index (world.c) */
extern int16_t me_x, me_y;      /* the avatar */
extern int planned;             /* a route planned this step: the rest wait for the next */
extern int searched;            /* an item looked for this step (a bed, a chair): likewise */
extern int16_t slot_npc[E_MOVERS];

int rnd(int n);
int far_of(int x0, int y0, int x1, int y1);
int in_near_window(int x, int y);
int in_slot(int i);
/* The way (0-7) to the first waypoint of a route for NPC i to tx, ty, tz (limit steps searched;
 * a route a step, as the walks' own), or -1. */
int world_route_way(int i, int tx, int ty, int tz, int limit);
void world_flash(int i);        /* NPC i struck: its tint's flash, the next it is drawn */

/* world.c: walking. A route to x, y, z planned in at most limit steps and walked: 0 when it is
 * (the level's state goes on when it ends: d->result 0 there, -1 not), 1 when none could be
 * planned this step (ask again), 2 when there is none. */
int start_path(int i, int x, int y, int z, int limit);
/* Set round a start_path by one for whom the answer can wait (it asks for the same again while
 * told to, 1): the route may then be planned a part a step. path_pending: i's is so planned now. */
extern int path_parts;
int path_pending(int i);
/* To its schedule's place (planned and walked as world.c does it; put there when far). */
void start_place(int i);
void stop_walk(int i);          /* its walk given up (a door it opened shut behind it) */

/* kinds.c */
int kind_tick(int i);           /* the next thing it does: 1 when its look or place changed */
void kind_walked(int i, int ok);
void kind_stepped(int i);
void kind_dead_loaded(void);   /* the party's dead read in (DEAD) */       /* a step made: what it stepped into (a field) */        /* a walk has ended */
void kind_lost(int i);          /* no way to its place: it wanders */
void kind_period(int i, int kind);      /* its next entry has come round */
void kind_init(int i);          /* as the game was left */
void kind_things(int blanks);   /* the items' scripts (a bellows, a loom), blanks on */
int avatar_index(void);         /* the avatar's NPC index, or -1 */
/* The avatar sat in a chair (SitDown), into a bed (the sleep schedule's NapTime: the walk there
 * not walked, it being at hand): 1 when it is; stood up again (out of bed, its cover back); and
 * whether it has been moved so since last asked (its place and look in npc[]). */
int kind_avatar_sit(const struct EThing *chair);
void kind_party_sit(int k, const struct EThing *seat);  /* SitDown for one of the party: to it, sat (boarding) */
int kind_avatar_bed(const struct EThing *bed);
void kind_avatar_stand(void);
int kind_avatar_moved(void);
int kind_avatar_posed(void);    /* sitting or in bed (its place the usecode's, not the pad's) */
/* The usecode's scripts (the original's action queue) on NPC i (-1: none): held from its
 * schedule while one runs, or let go; a step a cell way (0-7, north clockwise; walking: in its
 * walking frames, else only moved); turned that way; shown in pose 0-15 (the scripts' a-p). */
void kind_scripted(int i, int on);
void kind_put(int i, int x, int y, int z);      /* put there at once (MoveObject): its walk given up */
void kind_kill(int i);          /* dead (KillNpc): its body left with what it carried */
void kind_avatar_die(void);     /* the avatar dead (its body left, its removal's usecode after) */
void kind_lunch(int i);         /* out of the world (RemoveNpc: the original's SendNPCToLunch) */
int kind_leader(int side, int number);  /* side's leader (by number, -1 none), set first unless number < -1 */
void kind_default_mode(int i, int mode);        /* its default attack mode (the paperdoll's button) */
void kind_attack_mode(int i, int mode);  /* SetAttackMode: into combat, so (7: fleeing) */
void kind_oppressor(int i, int k);      /* SetOppressor: the one it flees or answers */
int kind_in_combat(void);       /* one in view fighting (InCombat) */
void kind_missiles_tick(void);   /* the missiles flying a tick on */
void kind_status_tick(int hour);        /* UpdateNPCStatus: healing (hour: its hourly), coming to, ills wearing off */
int kind_avatar_down(void);     /* the avatar knocked out (lying, the pad not taken) */
void kind_avatar_knock_out(int hp);     /* (tests) */
/* The dead: the party's bodies (GetDeadParty) into out, how many; a body's NPC raised (the
 * original's ResurrectBody): its index (| 0x1000: one of the party's dead, back into it), or
 * -1; the avatar dead, its time lying gone (1 once: its removal's usecode to run); all
 * forgotten (a new game, a load). */
struct EThing;
int kind_dead_party(struct EThing *out, int most);
int kind_resurrect(const struct EThing *body);
int kind_avatar_dying(int blanks);
void kind_dead_clear(void);
void kind_script_step(int i, int way, int walking);
void kind_script_face(int i, int way);
void kind_script_pose(int i, int pose);
void kind_script_frame(int i, int frame);  /* frame 0-63: the original's, 32 turned */
void kind_script_shown(int i);  /* its npc[] look and place shown */

void kind_join(int i, int on);  /* into the party (following the avatar), or out of it */
uint32_t kind_party_movers(void);
void kind_avatar_into(int ox, int oy, int oz);
void kind_party_step(int moved);        /* the party's step after the avatar's (or its pause) */
void kind_fight(int i, int on); /* a party member into combat, or back to following */
void kind_eggs(void);           /* the eggs in the window set, hatched (a tick) */
int kind_egg_hatch_at(int x, int y, int z);     /* the egg there hatched (a script's H): 1 when once */
int kind_egg_teleport_at(int x, int y, int z);  /* the teleport egg there: the party sent (a script's Q) */
int kind_eggs_under(int16_t x, int16_t y);     /* stepped-on eggs set off by an item there */
void world_repick(void);        /* one made: the movers picked again at the next step */
void world_gone(int i);         /* dead: out of the mover slots and the party */

/* usecode.c */
void uc_world_init(void);       /* the party: the avatar alone */
int uc_party(int j);            /* party member j's NPC index (0: the avatar), or -1 */
void uc_party_leave(int i);     /* out of the party (dead) */

/* Spells' strikes (SetToAttack, the script's attack step, AttackObject, FireProjectile). */
int kind_strike(int i, int k, int x, int y, int z, int ref, int wtype);
int kind_set_attack(int i, int k, int x, int y, int z, int ref, int wtype);
int kind_attack(int i);
void kind_reduce(int k, int d);
void kind_award(int i, int amount);     /* experience (the original's AwardExperience) */
int kind_level(int i);                  /* its level: 1, and one for each doubling of its experience from 100 */
int kind_deal(int k, int str, int damage);
int kind_summon(int type);
void kind_armageddon(void);
/* Crimes: one seen to (the original's ReportCrime: ref the item, 0 none; its place when owned;
 * hostile an attack, else a theft; usable: the usecode's when none saw it); the guards called
 * (quiet: to fight at once); the guards set on the avatar (AttackAvatar). */
void kind_report_crime(int ref, int16_t ox, int16_t oy, uint8_t oz, int owned, int hostile, int usable);
void kind_call_guards(int quiet);
void kind_guards_on_avatar(void);
/* Charm (CharmNpc: to side, its own kept) and its end. */
void kind_charm(int k, int side);
void kind_uncharm(int k);
int kind_fire_from(int x, int y, int z, int way, int proj, int damage, int wtype, int atype);

#endif
