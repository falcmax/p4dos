/* BLOCKS - a falling-blocks puzzle for P4-DOS.
 * main.c: start, keys, the game loop (one frame per vertical blank), the best score file. */
#include <stdio.h>
#include <string.h>
#include "blocks.h"

static char best_path[128];

static void best_load(game_t *g)
{
	FILE *f = fopen(best_path, "r");
	if (f) {
		if (fscanf(f, "%d", &g->best) != 1)
			g->best = 0;
		fclose(f);
	}
}

static void best_save(game_t *g)
{
	if (g->score <= g->best)
		return;
	g->best = g->score;
	FILE *f = fopen(best_path, "w");
	if (f) {
		fprintf(f, "%d\n", g->best);
		fclose(f);
	}
}

static int is(int k, int c)
{
	return k == c || k == c - 'a' + 'A';
}

int main(int argc, char **argv)
{
	/* the best score lives next to the program: D:\BLOCKS\BLOCKS.HI */
	snprintf(best_path, sizeof(best_path), "%s", argc > 0 ? argv[0] : "BLOCKS.ELF");
	char *slash = strrchr(best_path, '\\');
	snprintf(slash ? slash + 1 : best_path, sizeof(best_path) - (size_t)(slash ? slash + 1 - best_path : 0), "BLOCKS.HI");

	if (API->version < 6) {
		printf("BLOCKS needs P4-DOS API 6 or later\n");
		return 1;
	}
	if (draw_init()) {
		draw_done();
		printf("BLOCKS: no graphics (out of memory?)\n");
		return 1;
	}
	draw_message("Tuning the instruments...");
	char dir[128];
	snprintf(dir, sizeof(dir), "%s", best_path);
	dir[strlen(dir) - strlen("BLOCKS.HI")] = 0;
	sound_init(dir);

	static game_t g;
	game_new(&g);
	best_load(&g);

	for (;;) {
		const uint32_t now = API->time_ms();
		while (API->con_kbhit()) {
			const int k = API->con_getkey();
			if (k == P4DOS_KEY_ESC)
				goto quit;
			if (is(k, 'm'))
				sound_music(!sound_music_on());
			if (g.state == ST_PLAY) {
				if (k == P4DOS_KEY_LEFT || k == P4DOS_KEY_RIGHT) {
					if (game_move(&g, k == P4DOS_KEY_LEFT ? -1 : 1))
						sound_play(SFX_MOVE);
				} else if (k == P4DOS_KEY_UP || is(k, 'x')) {
					if (game_rotate(&g, 1))
						sound_play(SFX_ROTATE);
				} else if (is(k, 'z')) {
					if (game_rotate(&g, -1))
						sound_play(SFX_ROTATE);
				} else if (k == P4DOS_KEY_DOWN) {
					game_soft_drop(&g);
				} else if (k == ' ') {
					game_hard_drop(&g);
					sound_play(SFX_DROP);
				} else if (is(k, 'c')) {
					if (game_hold(&g))
						sound_play(SFX_HOLD);
				} else if (is(k, 'p')) {
					g.state = ST_PAUSE;
				}
			} else if (g.state == ST_PAUSE) {
				if (is(k, 'p')) {
					g.state = ST_PLAY;
					g.fall_ms = now + game_fall_interval(&g);
					if (g.lock_ms > 1)
						g.lock_ms = now + 500;
				}
			} else if (g.state == ST_OVER) {
				if (k == P4DOS_KEY_ENTER || k == ' ')
					game_new(&g);
			}
		}

		const int ev = game_tick(&g, now);
		if (ev & EV_CLEAR) {
			sound_play(g.clear_n == 4 ? SFX_QUAD : SFX_CLEAR);
			for (int i = 0; i < g.clear_n; i++)
				draw_burst(g.clear_rows[i]);
		} else if (ev & EV_LOCK) {
			sound_play(SFX_LOCK);
		}
		if (ev & EV_LEVEL)
			sound_play(SFX_LEVEL);
		if (ev & EV_OVER) {
			sound_play(SFX_OVER);
			best_save(&g);
		}

		draw_frame(&g, now);   /* gfx_present: at most one frame per vertical blank */
	}
quit:
	if (g.state != ST_OVER)
		best_save(&g);
	sound_done();
	draw_done();
	return 0;
}
