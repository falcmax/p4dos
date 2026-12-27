/* BLOCKS - a falling-blocks puzzle for P4-DOS: a demo of the graphics and sound APIs.
 * Project: BLOCKS.PRJ (main.c game.c draw.c sound.c), built on the board with CC. */
#ifndef BLOCKS_H
#define BLOCKS_H

#include <stdint.h>
#include "p4dos.h"

#define API p4dos_api

/* the well */
#define BW 10
#define BH 22             /* 2 hidden rows on top */
#define BVIS 20
#define CELL 16

/* the screen surface: 640x360, scaled 2x to 1280x720 by the PPA */
#define SW 640
#define SH 360
#define WELL_X 240
#define WELL_Y 20

enum { ST_PLAY, ST_CLEAR, ST_PAUSE, ST_OVER };

typedef struct {
	int type, rot, x, y;
} piece_t;

typedef struct {
	uint8_t cell[BH][BW];        /* 0 empty, 1-7 piece colour */
	piece_t cur;
	int next[3];
	int hold, hold_used;
	int bag[7], bag_n;
	int score, lines, level, best;
	int state;
	uint32_t fall_ms, lock_ms;   /* when it falls next, when it locks (0: not on the floor) */
	int lock_moves;
	int clear_rows[4], clear_n;
	uint32_t clear_t;            /* start of the line clear flash */
	int combo;
	uint32_t seed;
} game_t;

/* game.c */
extern uint8_t shapes[7][4][4];   /* [type][rot][row]: 4 bits, 8 = left column */
void game_new(game_t *g);
int game_fits(const game_t *g, int type, int rot, int x, int y);
int game_move(game_t *g, int dx);            /* 1 if moved */
int game_rotate(game_t *g, int dir);         /* +1 cw, -1 ccw; 1 if turned */
int game_soft_drop(game_t *g);               /* 1 if moved down */
int game_hard_drop(game_t *g);               /* cells dropped */
int game_hold(game_t *g);
int game_ghost_y(const game_t *g);
/* advance time: gravity, lock, clears. Returns events (EV_*) */
int game_tick(game_t *g, uint32_t now);
void game_finish_clear(game_t *g);
uint32_t game_fall_interval(const game_t *g);

#define EV_LOCK   1
#define EV_CLEAR  2     /* rows in clear_rows / clear_n */
#define EV_LEVEL  4
#define EV_OVER   8

/* draw.c */
int draw_init(void);
void draw_frame(const game_t *g, uint32_t now);
void draw_done(void);
void draw_burst(int row);                    /* sparks along a cleared row */
void draw_message(const char *msg);          /* centred text on the screen, presented */

/* sound.c */
enum { SFX_MOVE, SFX_ROTATE, SFX_LOCK, SFX_DROP, SFX_CLEAR, SFX_QUAD, SFX_LEVEL, SFX_OVER, SFX_HOLD, SFX_N };
int sound_init(const char *dir);           /* dir: the program's folder, with the final \\ */
void sound_play(int sfx);
void sound_music(int on);
int sound_music_on(void);
void sound_done(void);

#endif
