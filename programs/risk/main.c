/* DOMINIUM - a world-conquest strategy game for P4-DOS.
 * main.c: start, the loading screen (map, pictures and music built step by step with a real
 * progress bar), the start menu, the options file DOMINIUM.CFG next to the program. */
#include <stdio.h>
#include <string.h>
#include "dominium.h"

static char dir[128];   /* the program's folder, with the final \ */

static void path_of(char *buf, int n, const char *name)
{
	snprintf(buf, n, "%s%s", dir, name);
}

static void defaults(options_t *o)
{
	memset(o, 0, sizeof(*o));
	o->players = 4;
	for (int i = 1; i < MAX_PLAYERS; i++)
		o->type[i] = PT_CPU;
	o->difficulty = DIFF_NORMAL;
	o->deal = DEAL_RANDOM;
	o->goal = GOAL_WORLD;
	o->cards = CARDS_RISING;
	o->music = 1;
	o->volume = 70;
}

static int clampi(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static void options_load(options_t *o)
{
	char p[160], line[64];
	path_of(p, sizeof(p), "DOMINIUM.CFG");
	FILE *f = fopen(p, "r");
	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		char key[24];
		int v;
		if (sscanf(line, "%23[^=]=%d", key, &v) != 2)
			continue;
		if (!strcmp(key, "players"))         o->players = clampi(v, 2, MAX_PLAYERS);
		else if (!strcmp(key, "difficulty")) o->difficulty = clampi(v, 0, DIFF_N - 1);
		else if (!strcmp(key, "deal"))       o->deal = clampi(v, 0, DEAL_N - 1);
		else if (!strcmp(key, "goal"))       o->goal = clampi(v, 0, GOAL_N - 1);
		else if (!strcmp(key, "cards"))      o->cards = clampi(v, 0, CARDS_N - 1);
		else if (!strcmp(key, "music"))      o->music = !!v;
		else if (!strcmp(key, "volume"))     o->volume = clampi(v / 10 * 10, 0, 100);
		else if (!strncmp(key, "player", 6) && key[6] >= '1' && key[6] <= '6' && !key[7])
			o->type[key[6] - '1'] = v ? PT_CPU : PT_HUMAN;
	}
	fclose(f);
}

static void options_save(const options_t *o)
{
	char p[160];
	path_of(p, sizeof(p), "DOMINIUM.CFG");
	FILE *f = fopen(p, "w");
	if (!f)
		return;
	fprintf(f, "players=%d\ndifficulty=%d\ndeal=%d\ngoal=%d\ncards=%d\nmusic=%d\nvolume=%d\n",
	        o->players, o->difficulty, o->deal, o->goal, o->cards, o->music, o->volume);
	for (int i = 0; i < MAX_PLAYERS; i++)
		fprintf(f, "player%d=%d\n", i + 1, o->type[i]);
	fclose(f);
}

/* the loading screen: each step does a piece of the work, then draws a frame */
static int loading(options_t *o)
{
	char p[160];
	uint32_t now = API->time_ms();
	draw_loading(0, "Unrolling the world map...", now);
	path_of(p, sizeof(p), "RISK.PNG");
	const int have_map = draw_load_map(p) == 0;
	draw_loading(8, have_map ? "Drawing the borders..." : "RISK.PNG not found: a blank map", API->time_ms());
	draw_build_backgrounds();
	draw_loading(11, "Charting the territories...", API->time_ms());
	path_of(p, sizeof(p), "RISK.TER");
	world_load(p);

	music_init(dir);
	music_volume(o->volume);
	int playing = 0;
	for (;;) {
		const int m = music_build_step();
		if (o->music && !playing && music_can_play()) {
			music_play(1);
			playing = 1;
		}
		const int pc = 14 + m * 84 / 100;
		const char *s = m < 30 ? "Tuning the trumpets..." :
		                m < 60 ? "Stretching the drum skins..." :
		                m < 85 ? "Deploying the armies..." : "Raising the banners...";
		draw_loading(pc, s, API->time_ms());
		if (m >= 100)
			break;
	}
	/* a moment on the full bar, the gleam still running */
	const uint32_t until = API->time_ms() + 700;
	while ((now = API->time_ms()) < until)
		draw_loading(100, "Ready for battle!", now);
	draw_fade_to_menu();
	return draw_menu_mode();
}

int main(int argc, char **argv)
{
	snprintf(dir, sizeof(dir), "%s", argc > 0 ? argv[0] : "");
	char *slash = strrchr(dir, '\\');
	if (slash)
		slash[1] = 0;
	else
		dir[0] = 0;

	if (API->version < 9) {
		printf("DOMINIUM needs P4-DOS API 9 or later\n");
		return 1;
	}
	static options_t opt;
	defaults(&opt);
	options_load(&opt);

	if (draw_init()) {
		draw_done();
		printf("DOMINIUM: no graphics (out of memory?)\n");
		return 1;
	}
	if (loading(&opt)) {
		music_done();
		draw_done();
		printf("DOMINIUM: not enough memory for the menu\n");
		return 1;
	}
	for (;;) {
		const int r = menu_run(&opt);
		options_save(&opt);
		if (r == MENU_QUIT)
			break;
		API->delay_ms(400);   /* let the fanfare start */
		if (play_run(&opt) < 0)
			break;            /* no memory for the game screen */
	}
	music_done();
	draw_done();
	return 0;
}
