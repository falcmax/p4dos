/* DOMINIUM - a world-conquest strategy game for P4-DOS (territories, armies, dice).
 * Project: DOMINIUM.PRJ (main.c draw.c menu.c music.c), built on the board with CC.
 * The world map is RISK.PNG (720x480) in the program's folder. */
#ifndef DOMINIUM_H
#define DOMINIUM_H

#include <stdint.h>
#include "p4dos.h"

#define API p4dos_api

/* the screen surface: the native 1280x720, RGB565 */
#define SW 1280
#define SH 720

/* the map (720x480) drawn 1.5 times as large: 1080x720 in the middle */
#define MAP_W 720
#define MAP_H 480
#define MAP_X 100
#define MAP_SW 1080
#define MAP_SH 720

#define MAX_PLAYERS 6

enum { PT_HUMAN, PT_CPU };
enum { DIFF_EASY, DIFF_NORMAL, DIFF_HARD, DIFF_N };
enum { DEAL_RANDOM, DEAL_CHOOSE, DEAL_N };
enum { GOAL_WORLD, GOAL_MISSION, GOAL_CAPITALS, GOAL_N };
enum { CARDS_RISING, CARDS_FIXED, CARDS_N };

typedef struct {
	int players;                    /* 2-6 */
	int type[MAX_PLAYERS];          /* PT_* */
	int difficulty;                 /* DIFF_* */
	int deal;                       /* DEAL_* */
	int goal;                       /* GOAL_* */
	int cards;                      /* CARDS_* */
	int music;                      /* 0 off, 1 on */
	int volume;                     /* music volume 0-100 */
} options_t;

/* ---------------- the world (world.c) ---------------- */
#define NT 42                           /* territories */
#define NCONT 6
/* the game screen: the map 4/3 as large (960x640) at the top left, under a 40-pixel bar */
#define GMX 0
#define GMY 40
#define GMW 960
#define GMH 640

extern const char *const terr_name[NT];
extern const int8_t terr_cont[NT];
extern const int8_t terr_adj[NT][7];          /* -1 at the end */
extern const char *const cont_name[NCONT];
extern const int8_t cont_bonus[NCONT], cont_first[NCONT], cont_size[NCONT];
extern int16_t tok_x[NT], tok_y[NT];          /* army token centres on the screen */
extern int16_t box_x0[NT], box_y0[NT], box_x1[NT], box_y1[NT];   /* screen boxes */
extern uint8_t *terr_ids;                     /* MAP_W x MAP_H, territory + 1; NULL if none */
int world_load(const char *path);             /* RISK.TER; < 0: built-in token places only */
int world_at(int x, int y);                   /* the territory at a screen point, or -1 */
int world_adjacent(int a, int b);

/* ---------------- the game (game.c) ---------------- */
enum { PH_DRAFT, PH_SETUP, PH_REINFORCE, PH_ATTACK, PH_OCCUPY, PH_FORTIFY, PH_TRANSFER, PH_OVER };
#define MAXCARDS 12
#define NCARDS 44                       /* one per territory (3 symbols) and 2 wild cards */
#define NMISSIONS 14

typedef struct {
	int type;                           /* PT_HUMAN, PT_CPU */
	int alive;
	int mission;                        /* GOAL_MISSION: 0..NMISSIONS-1 */
	int capital;                        /* GOAL_CAPITALS: the territory */
	int setup_left;                     /* armies still to place at the start */
	int ncards;
	int8_t cards[MAXCARDS];
} player_t;

typedef struct {
	options_t opt;
	int np;
	player_t pl[MAX_PLAYERS];
	int owner[NT], armies[NT];          /* owner -1: free (draft) */
	int cur, phase, round;
	int to_place;                       /* reinforcements still to place */
	int resume_attack;                  /* placing cards won mid-turn: back to attacking */
	int sel, target;                    /* selected territories, -1 none */
	int move_min, move_max, move_n;     /* PH_OCCUPY / PH_TRANSFER */
	int conquered;                      /* this turn: a card at its end */
	int8_t deck[NCARDS];
	int deck_n;
	int trades;                         /* sets traded so far (rising values) */
	int winner;
	int dice_a[3], dice_d[3], na, nd, lost_a, lost_d;
	uint32_t battles;                   /* counts battles: the screen shows new dice */
	uint32_t seed;
	char msg[160];                      /* the last event */
} game_t;

void game_new(game_t *g, const options_t *o, uint32_t seed);
uint32_t game_rand(game_t *g, uint32_t n);
int game_terr_count(const game_t *g, int p);
int game_army_count(const game_t *g, int p);
int game_owns_cont(const game_t *g, int p, int c);
int game_reinforcements(const game_t *g, int p);
int game_best_set(const game_t *g, int p, int idx[3]);   /* armies a set is worth, 0: none */
int game_trade(game_t *g);              /* the current player trades its best set: armies */
void game_claim(game_t *g, int t);      /* PH_DRAFT */
void game_place(game_t *g, int t, int n);   /* PH_SETUP (1), PH_REINFORCE */
void game_setup_auto(game_t *g, int (*pick)(game_t *g));   /* all the current player's starting armies */
int game_can_attack_from(const game_t *g, int t);
int game_can_attack(const game_t *g, int from, int to);
int game_attack(game_t *g);             /* one roll sel -> target; 1 if conquered */
void game_occupy(game_t *g);            /* move_n armies in after a conquest */
void game_end_attack(game_t *g);
int game_connected(const game_t *g, int from, int to);
void game_start_transfer(game_t *g);    /* sel -> target in PH_FORTIFY */
void game_transfer(game_t *g);          /* move_n armies, the turn ends */
void game_end_turn(game_t *g);
const char *game_mission_text(const game_t *g, int p);
const char *game_card_name(int card);   /* "Infantry", "Cavalry", "Artillery", "Wild" */
int game_card_type(int card);           /* 0-2, 3 wild */

/* ---------------- the computer players (ai.c) ---------------- */
int ai_draft(game_t *g);                /* a free territory to claim */
int ai_place(game_t *g);                /* one of its territories to reinforce */
int ai_attack(game_t *g, int *from, int *to);   /* 1: attack from -> to */
int ai_occupy(game_t *g);               /* armies to move in after a conquest */
int ai_fortify(game_t *g, int *from, int *to, int *n);   /* 1: move */
int ai_wants_trade(game_t *g);

/* ---------------- the game screen (play.c) ---------------- */
int play_run(options_t *o);             /* a whole game; returns at its end or on quit */

/* the player colours (banners, armies) */
extern const uint8_t player_rgb[MAX_PLAYERS][3];
extern const char *const player_colour_name[MAX_PLAYERS];

/* draw.c */
int draw_init(void);                          /* graphics mode, the static pictures */
void draw_done(void);
int draw_load_map(const char *path);          /* 0 or < 0: the map picture */
void draw_build_backgrounds(void);            /* the loading and menu backdrops (after the map) */
void draw_loading(int percent, const char *status, uint32_t now);   /* one frame, presented */
void draw_fade_to_menu(void);                 /* cross-fade from the loading screen */
/* the menu: direct mode, only the changed rectangles redrawn (see draw.c) */
int draw_menu_mode(void);                     /* after the fade; 0 or < 0 */
void draw_target_base(int on);                /* draw_* below go to the still picture (1) or the screen */
void draw_base_restore(int x, int y, int w, int h);   /* the backdrop back in the still picture */
void draw_damage(int x, int y, int w, int h); /* this rectangle changed */
void draw_damage_all(void);
void draw_begin_frame(void);                  /* the screen buffer brought up to date */
void draw_end_frame(void);                    /* gfx_present */
int draw_text(int x, int y, const char *s, uint32_t fg, int scale);         /* returns the width */
int draw_text_shadow(int x, int y, const char *s, uint32_t fg, int scale);
int text_width(const char *s, int scale);
void draw_fill(int x, int y, int w, int h, uint32_t color);
void draw_panel(int x, int y, int w, int h, int alpha);                     /* a framed dark panel */
void draw_glow(int x, int y, int w, int h, uint32_t now);                   /* the selection bar */
void draw_banner(int x, int y, int player, int cpu);                        /* a small flag */
void draw_markers(uint32_t now, int players);                               /* armies on the map */
void draw_pointer(int x, int y);
void draw_message_screen(const char *title, const char *const *lines, int n);   /* presented */

/* the game screen (still picture = `base`) */
typedef struct {
	int16_t owner[NT], armies[NT];
	uint8_t hl[NT];                     /* 1 selected, 2 a possible target */
	uint8_t capital[NT];
} view_t;
void draw_menu_enter(void);                   /* the menu backdrop back in the still picture */
p4dos_surface_t *draw_surface(void);          /* where draw_* draw now */
int draw_game_enter(void);
void draw_map_rect(int x, int y, int w, int h, const view_t *v);
void draw_die(int x, int y, int value, int attacker);

/* menu.c */
enum { MENU_START, MENU_QUIT };
int menu_run(options_t *o);                   /* MENU_START or MENU_QUIT */

/* music.c */
enum { SFX_MOVE, SFX_CHANGE, SFX_SELECT, SFX_BACK, SFX_DICE, SFX_CONQUER, SFX_VICTORY, SFX_PLACE, SFX_N };
/* the work is done a piece at a time so the loading screen can show it: returns the percent
 * done (100: ready) */
int music_build_step(void);
int music_can_play(void);                     /* enough built to start playing */
int music_init(const char *dir);              /* dir: the program's folder, with the final \\ */
void music_play(int on);
void music_volume(int v);                     /* 0-100 */
void sfx_play(int s);
void music_done(void);

#endif
