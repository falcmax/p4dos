/* DOMINIUM - the computer players.
 * Recruit: reinforces and attacks almost at random, stops early, rarely moves armies.
 * Officer: reinforces the most threatened borders, attacks with a clear advantage, brings
 *          idle armies from the interior to the front.
 * General: picks a continent to take and hold, stacks its armies on one front, attacks to
 *          complete continents and to break the enemies' ones, guards what it holds. */
#include <string.h>
#include "dominium.h"

static int diff(const game_t *g)
{
	return g->opt.difficulty;
}

static int enemy_neighbours(const game_t *g, int t, int *armies)
{
	int n = 0, a = 0;
	for (int i = 0; terr_adj[t][i] >= 0; i++) {
		const int x = terr_adj[t][i];
		if (g->owner[x] != g->owner[t]) {
			n++;
			a += g->armies[x];
		}
	}
	if (armies)
		*armies = a;
	return n;
}

/* own territories in continent c, of its size */
static int cont_own(const game_t *g, int p, int c)
{
	int n = 0;
	for (int i = 0; i < cont_size[c]; i++)
		n += g->owner[cont_first[c] + i] == p;
	return n;
}

/* the continent the General goes for: the most of it held, small ones preferred */
static int target_cont(const game_t *g, int p)
{
	int best = 0, bs = -1000;
	for (int c = 0; c < NCONT; c++) {
		const int own = cont_own(g, p, c);
		int enemy = 0;
		for (int i = 0; i < cont_size[c]; i++) {
			const int t = cont_first[c] + i;
			if (g->owner[t] != p)
				enemy += g->armies[t];
		}
		const int s = own * 100 / cont_size[c] + cont_bonus[c] * 6 - enemy * 3 - cont_size[c] * 2;
		if (s > bs) {
			bs = s;
			best = c;
		}
	}
	return best;
}

int ai_draft(game_t *g)
{
	const int p = g->cur;
	int best = -1, bs = -100000;
	for (int t = 0; t < NT; t++) {
		if (g->owner[t] >= 0)
			continue;
		int s = (int)game_rand(g, 20);
		if (diff(g) != DIFF_EASY) {
			const int c = terr_cont[t];
			s += cont_own(g, p, c) * 40 / cont_size[c] * 3;
			for (int i = 0; i < cont_size[c]; i++) {
				const int o = g->owner[cont_first[c] + i];
				if (o >= 0 && o != p)
					s -= 25;
			}
			if (cont_size[c] <= 4)
				s += 15;
			for (int i = 0; terr_adj[t][i] >= 0; i++)
				if (g->owner[terr_adj[t][i]] == p)
					s += 10;
		}
		if (s > bs) {
			bs = s;
			best = t;
		}
	}
	return best;
}

int ai_place(game_t *g)
{
	const int p = g->cur, d = diff(g);
	const int tc = target_cont(g, p);
	int best = -1, bs = -100000;
	for (int t = 0; t < NT; t++) {
		if (g->owner[t] != p)
			continue;
		int ea;
		const int en = enemy_neighbours(g, t, &ea);
		int s;
		if (d == DIFF_EASY) {
			s = (int)game_rand(g, 100) + (en ? 50 : 0);
		} else if (d == DIFF_NORMAL) {
			if (!en)
				continue;
			s = ea * 3 - g->armies[t] * 2 + (int)game_rand(g, 6);
			if (cont_own(g, p, terr_cont[t]) * 2 > cont_size[terr_cont[t]])
				s += 6;
		} else {
			if (!en)
				continue;
			/* stack on the front of the chosen continent: inside it or next to it */
			int near = terr_cont[t] == tc;
			for (int i = 0; terr_adj[t][i] >= 0; i++) {
				const int x = terr_adj[t][i];
				if (g->owner[x] != p && terr_cont[x] == tc)
					near = 2;
			}
			s = near * 40 + g->armies[t] * 3 + ea - (int)game_rand(g, 4);
			/* a continent held: its border must stand */
			if (game_owns_cont(g, p, terr_cont[t]))
				s += ea * 4 - g->armies[t] * 3 + 20;
			if (g->opt.goal == GOAL_CAPITALS && g->pl[p].capital == t)
				s += 30;
		}
		if (s > bs) {
			bs = s;
			best = t;
		}
	}
	if (best < 0)
		for (int t = 0; t < NT; t++)
			if (g->owner[t] == p) {
				best = t;
				break;
			}
	return best;
}

int ai_attack(game_t *g, int *from, int *to)
{
	const int p = g->cur, d = diff(g);
	if (d == DIFF_EASY && game_rand(g, 100) < 15)
		return 0;                              /* loses heart */
	const int tc = target_cont(g, p);
	int bf = -1, bt = -1, bs = -100000;
	for (int f = 0; f < NT; f++) {
		if (!game_can_attack_from(g, f))
			continue;
		const int a = g->armies[f];
		for (int i = 0; terr_adj[f][i] >= 0; i++) {
			const int t = terr_adj[f][i];
			if (g->owner[t] == p)
				continue;
			const int def = g->armies[t];
			int s;
			if (d == DIFF_EASY) {
				if (a < def + 2)
					continue;
				s = (int)game_rand(g, 100);
			} else if (d == DIFF_NORMAL) {
				if (a < 3 || (a - 1) * 10 < def * 13)
					continue;
				s = (a - def) * 5 + (int)game_rand(g, 5);
				if (cont_size[terr_cont[t]] - cont_own(g, p, terr_cont[t]) <= 2)
					s += 15;
			} else {
				const int c = terr_cont[t];
				const int left = cont_size[c] - cont_own(g, p, c);
				int need = def * 12 / 10 + 1;          /* armies wanted against it */
				if (c == tc || left <= 2)
					need = def;                        /* worth a risk */
				if (game_owns_cont(g, g->owner[t], c))
					need = def;                        /* break their bonus */
				if (g->opt.goal == GOAL_CAPITALS && g->pl[g->owner[t]].capital == t)
					need = def;
				if (a - 1 < need || a < 3)
					continue;
				s = (a - def) * 4 + (c == tc ? 30 : 0) + (left <= 2 ? 25 : 0) +
				    (game_owns_cont(g, g->owner[t], c) ? 20 : 0) - def * 2;
				if (g->opt.goal == GOAL_MISSION && g->pl[p].mission >= 8 && g->owner[t] == g->pl[p].mission - 8)
					s += 25;
			}
			if (s > bs) {
				bs = s;
				bf = f;
				bt = t;
			}
		}
	}
	if (bf < 0)
		return 0;
	*from = bf;
	*to = bt;
	return 1;
}

int ai_occupy(game_t *g)
{
	const int from = g->sel;
	int other = 0;
	for (int i = 0; terr_adj[from][i] >= 0; i++) {
		const int x = terr_adj[from][i];
		if (x != g->target && g->owner[x] != g->cur)
			other += g->armies[x];
	}
	if (diff(g) == DIFF_EASY || !other)
		return g->move_max;
	/* the old front is still a front: leave enough behind */
	int n = g->move_max - other;
	if (n < (g->move_max + 1) / 2)
		n = (g->move_max + 1) / 2;
	return n;
}

int ai_fortify(game_t *g, int *from, int *to, int *n)
{
	const int p = g->cur, d = diff(g);
	if (d == DIFF_EASY && game_rand(g, 100) < 60)
		return 0;
	/* the interior territory with most armies to spare */
	int bf = -1, ba = 1;
	for (int t = 0; t < NT; t++)
		if (g->owner[t] == p && !enemy_neighbours(g, t, NULL) && g->armies[t] > ba) {
			ba = g->armies[t];
			bf = t;
		}
	if (bf < 0)
		return 0;
	int bt = -1, bs = -100000;
	for (int t = 0; t < NT; t++) {
		if (g->owner[t] != p || t == bf)
			continue;
		int ea;
		if (!enemy_neighbours(g, t, &ea) || !game_connected(g, bf, t))
			continue;
		const int s = ea * 2 - g->armies[t] + (game_owns_cont(g, p, terr_cont[t]) ? 8 : 0);
		if (s > bs) {
			bs = s;
			bt = t;
		}
	}
	if (bt < 0)
		return 0;
	*from = bf;
	*to = bt;
	*n = g->armies[bf] - 1;
	return 1;
}

int ai_wants_trade(game_t *g)
{
	int idx[3];
	if (!game_best_set(g, g->cur, idx))
		return 0;
	/* the Recruit only trades when it must (the rules force five) */
	return diff(g) != DIFF_EASY || g->pl[g->cur].ncards >= 4;
}
