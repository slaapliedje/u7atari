/* The game played (play.c): the front (intro, menu, new character), the avatar walked by a pad
 * and the hand, the frames drawn and kept to the walk's steps. Shared by the backends that play
 * the game (the Jaguar's, TOS's); each gives it the calls below (eb_*), and engine.h's.
 *
 * A pad here is the Jaguar's: its bits are the Jaguar's pad's (jaguar/main.c reads them so); a
 * backend with a keyboard and a mouse makes the same bits of them. */
#ifndef PLAY_H
#define PLAY_H

#include <stdint.h>
#include "engine.h"

/* the pad held or pressed: the ways (bits 20-23: up, down, left, right), the buttons, the mouse's */
#define PAD_UP (1UL << 20)
#define PAD_DOWN (1UL << 21)
#define PAD_LEFT (1UL << 22)
#define PAD_RIGHT (1UL << 23)
#define PAD_WAYS 0x00F00000UL
#define PAD_B (1UL << 25)
#define PAD_C (1UL << 26)
#define PAD_OPTION (1UL << 27)
#define PAD_PAUSE (1UL << 28)
#define PAD_A (1UL << 29)
#define MOUSE_LEFT (1UL << 30)
#define MOUSE_RIGHT (1UL << 31)
/* the keypad typed: bit d for digit d, and these */
#define KEY_STAR (1u << 10)
#define KEY_HASH (1u << 11)

/* the presses gathered since last taken (eb_pad_take) */
#define E_PAD_PRESSED 0                 /* the pad's and the mouse's buttons pressed */
#define E_PAD_TYPED 1                   /* the keypad's keys */
#define E_PAD_WAYS 2                    /* the pad's ways pressed since the walk's tick took them */

/* ---- the backend's ---- */

uint32_t eb_pad_held(void);             /* the pad (and the mouse's buttons) held now */
uint32_t eb_pad_take(int which);        /* presses gathered since last taken, cleared */
uint32_t eb_blank_clock(void);          /* eb_clock's units in a blank */
int eb_surfaces(void);                  /* the frames drawn in turn */
struct ESurface *eb_surface(int n);     /* frame n (of eb_surfaces) */
void eb_show(struct ESurface *s);       /* s shown from the next blank */
void eb_palette(const uint8_t rgb[768]); /* the palette set */
void eb_palette_cycle(void);            /* the palette's cycling colours (water, fire) turned on as due */
void eb_jolt(void);                     /* an earthquake's: the next frame shown shaken */
void eb_front_idle(void);               /* a frame of the menu's spare time (the card's data read on) */
void eb_frame_done(uint32_t frame);     /* a game's frame shown (a backend's own logging, a profile) */
uint32_t eb_sound_dry(void);            /* times the sound ran dry (for the log) */
void eb_restart(void) __attribute__((noreturn)); /* everything begun again, from the loading */

/* ---- play.c's ---- */

extern int16_t e_play_ax, e_play_ay;    /* the avatar's cell, its level, its facing */
extern uint8_t e_play_az, e_play_dir;
/* the cell of the screen the avatar is in: the middle, but nearer the edge where the view stops at
 * the map's (where the hand and the pointer take its feet to be) */
extern int16_t e_play_mid_x, e_play_mid_y;

void e_play_front(void);                /* the front till a game is begun (or the game going on) */
int e_play_init(void);                  /* the world set going (0: no avatar) */
void e_play_run(void) __attribute__((noreturn));    /* the game, frame after frame */
void e_play_hand_pad(uint32_t held);    /* a blank's: the hand moved by the pad's ways held */
void e_play_mouse(int dx, int dy);      /* the mouse moved: the hand, or (shut) it asked open */
#ifdef ENGINE_DESKTOP
/* (a mouse and keyboard's: the TT and Falcon) The backend's keys typed, one at a time: a character
 * (8 Backspace, 13 Return, 27 Esc), or 0. The pointer always shown: in the game the hand, its
 * left button the original's left, its right the right; menus and conversations clicked. */
int eb_key_take(void);
extern int e_play_desktop;               /* 1 (the default): these; 0: the Jaguar's pad's (a Falcon's port) */
#define E_DESKTOP_ESC 27
#endif
unsigned long e_play_tenths(uint32_t units);    /* clock units in tenths of a blank (logs) */

/* the Jaguar's test builds' (only under their flags) */
#ifdef ENGINE_LOAD_STAGES
void eb_mark(uint16_t rgb);
#endif
#ifdef ENGINE_STAGES
void eb_stage_frame_begin(void);
void eb_stage_part(int part);
void eb_stage_cells(struct ESurface *s);
#endif
#ifdef ENGINE_FRAME_LOG
extern uint32_t e_play_fl_update, e_play_fl_world, e_play_fl_plan, e_play_fl_card;
#endif
#ifdef ENGINE_IO_SUMS
void eb_io_sums(int said);
#endif
#ifdef ENGINE_BLEND_CHECK
void eb_blend_spare(struct ESurface *s);
#endif
#ifdef ENGINE_SPEECH_TEST
uint32_t eb_speech_test_at(void);
int eb_speech_test_channel(void);
#endif
#ifdef ENGINE_SOUND_PROBE
void eb_probe_bars(struct ESurface *s);
#endif

#endif
