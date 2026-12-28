/* DOMINIUM - the rules.
 *
 * Start: the territories are dealt at random (or claimed in turns, PH_DRAFT) with one army
 * each; then the players place the rest of their starting armies one at a time (PH_SETUP):
 * 40, 35, 30, 25, 20 each for 2 to 6 players.
 * A turn: reinforcements (territories / 3, at least 3, plus the continent bonuses, plus card
 * sets), attacks (the attacker rolls up to 3 dice, one less than its armies, the defender up to
 * 2; the highest dice are compared pairwise, ties go to the defender), after a conquest at
 * least as many armies as dice move in, then one move of armies between two connected
 * territories. A card at the end of a turn with a conquest; a player wiped out hands its cards
 * to the winner. Goals: every territory, a secret mission, or every capital (each capital
 * starts with a garrison of 4 more armies and its defender rolls up to 3 dice). */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "dominium.h"

static const int start_armies[MAX_PLAYERS + 1] = { 0, 0, 40, 35, 30, 25, 20 };

static void say(game_t *g, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(g->msg, sizeof(g->msg), fmt, ap);
	va_end(ap);
}

uint32_t game_rand(game_t *g, uint32_t n)
{
	/* xorshift32 */
	uint32_t x = g->seed;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	g->seed = x;
	return n ? x % n : x;
}

int game_card_type(int card)
{
	return card >= NT ? 3 : card % 3;
}

const char *game_card_name(int card)
{
	static const char *const n[] = { "Infantry", "Cavalry", "Artillery", "Wild" };
	return n[game_card_type(card)];
}

int game_terr_count(const game_t *g, int p)
{
	int n = 0;
	for (int t = 0; t < NT; t++)
		n += g->owner[t] == p;
	return n;
}

int game_army_count(const game_t *g, int p)
{
	int n = 0;
	for (int t = 0; t < NT; t++)
		if (g->owner[t] == p)
			n += g->armies[t];
	return n;
}

int game_owns_cont(const game_t *g, int p, int c)
{
	for (int i = 0; i < cont_size[c]; i++)
		if (g->owner[cont_first[c] + i] != p)
			return 0;
	return 1;
}

int game_reinforcements(const game_t *g, int p)
{
	int n = game_terr_count(g, p) / 3;
	if (n < 3)
		n = 3;
	for (int c = 0; c < NCONT; c++)
		if (game_owns_cont(g, p, c))
			n += cont_bonus[c];
	return n;
}

/* ---------------- missions ---------------- */

/* 0-7 as below, 8 + k: wipe out player k */
static const char *const mission_text[8] = {
	"Conquer North America and Africa",
	"Conquer North America and Australia",
	"Conquer Asia and South America",
	"Conquer Asia and Africa",
	"Conquer Europe, South America and one more continent",
	"Conquer Europe, Australia and one more continent",
	"Occupy 24 territories",
	"Occupy 18 territories with at least 2 armies each",
};

const char *game_mission_text(const game_t *g, int p)
{
	static char buf[80];
	const int m = g->pl[p].mission;
	if (m < 8)
		return mission_text[m];
	snprintf(buf, sizeof(buf), "Wipe out the %s armies", player_colour_name[m - 8]);
	return buf;
}

static int conts_owned(const game_t *g, int p)
{
	int n = 0;
	for (int c = 0; c < NCONT; c++)
		n += game_owns_cont(g, p, c);
	return n;
}

static int mission_done(const game_t *g, int p)
{
	const int m = g->pl[p].mission;
	switch (m) {
	case 0: return game_owns_cont(g, p, 0) && game_owns_cont(g, p, 3);
	case 1: return game_owns_cont(g, p, 0) && game_owns_cont(g, p, 5);
	case 2: return game_owns_cont(g, p, 4) && game_owns_cont(g, p, 1);
	case 3: return game_owns_cont(g, p, 4) && game_owns_cont(g, p, 3);
	case 4: return game_owns_cont(g, p, 2) && game_owns_cont(g, p, 1) && conts_owned(g, p) >= 3;
	case 5: return game_owns_cont(g, p, 2) && game_owns_cont(g, p, 5) && conts_owned(g, p) >= 3;
	case 6: return game_terr_count(g, p) >= 24;
	case 7: {
		int n = 0;
		for (int t = 0; t < NT; t++)
			n += g->owner[t] == p && g->armies[t] >= 2;
		return n >= 18;
	}
	default:
		return !g->pl[m - 8].alive;
	}
}

static void deal_missions(game_t *g)
{
	int used[NMISSIONS] = { 0 };
	for (int p = 0; p < g->np; p++) {
		for (;;) {
			int m = (int)game_rand(g, NMISSIONS);
			if (m >= 8 && (m - 8 >= g->np || m - 8 == p))
				continue;            /* no such enemy */
			if (used[m])
				continue;
			used[m] = 1;
			g->pl[p].mission = m;
			break;
		}
	}
}

/* the owned territory with most own neighbours: the capital */
static void choose_capitals(game_t *g)
{
	for (int p = 0; p < g->np; p++) {
		int best = -1, bs = -1;
		for (int t = 0; t < NT; t++) {
			if (g->owner[t] != p)
				continue;
			int s = (int)game_rand(g, 3);
			for (int i = 0; terr_adj[t][i] >= 0; i++)
				s += g->owner[terr_adj[t][i]] == p ? 4 : 0;
			if (s > bs) {
				bs = s;
				best = t;
			}
		}
		g->pl[p].capital = best;
		if (best >= 0)
			g->armies[best] += 4;            /* the capital's garrison */
	}
}

static int check_win(game_t *g, int p)
{
	int won = 0;
	if (g->opt.goal == GOAL_WORLD) {
		won = game_terr_count(g, p) == NT;
	} else if (g->opt.goal == GOAL_MISSION) {
		won = mission_done(g, p) || game_terr_count(g, p) == NT;
	} else {
		won = 1;
		for (int q = 0; q < g->np; q++)
			if (g->owner[g->pl[q].capital] != p)
				won = 0;
	}
	/* the last army standing wins whatever the goal */
	int alive = 0;
	for (int q = 0; q < g->np; q++)
		alive += g->pl[q].alive;
	if (alive == 1 && g->pl[p].alive)
		won = 1;
	if (won) {
		g->winner = p;
		g->phase = PH_OVER;
		g->sel = g->target = -1;
	}
	return won;
}

/* ---------------- start ---------------- */

static void begin_turn(game_t *g);

static void after_deal(game_t *g)
{
	if (g->opt.goal == GOAL_CAPITALS)
		choose_capitals(g);
	for (int p = 0; p < g->np; p++)
		g->pl[p].setup_left = start_armies[g->np] - game_terr_count(g, p);
	/* (the garrison is a gift, not taken from the starting armies) */
	g->phase = PH_SETUP;
	g->cur = 0;
	say(g, "Place your armies on your territories, one at a time.");
}

void game_new(game_t *g, const options_t *o, uint32_t seed)
{
	memset(g, 0, sizeof(*g));
	g->opt = *o;
	g->np = o->players;
	g->seed = seed | 1;
	g->sel = g->target = -1;
	g->winner = -1;
	for (int p = 0; p < g->np; p++) {
		g->pl[p].type = o->type[p];
		g->pl[p].alive = 1;
		g->pl[p].capital = -1;
	}
	for (int t = 0; t < NT; t++) {
		g->owner[t] = -1;
		g->armies[t] = 0;
	}
	/* the cards, shuffled */
	for (int i = 0; i < NCARDS; i++)
		g->deck[i] = (int8_t)i;
	for (int i = NCARDS - 1; i > 0; i--) {
		const int j = (int)game_rand(g, (uint32_t)i + 1);
		const int8_t c = g->deck[i];
		g->deck[i] = g->deck[j];
		g->deck[j] = c;
	}
	g->deck_n = NCARDS;
	if (o->goal == GOAL_MISSION)
		deal_missions(g);

	if (o->deal == DEAL_RANDOM) {
		int order[NT];
		for (int t = 0; t < NT; t++)
			order[t] = t;
		for (int i = NT - 1; i > 0; i--) {
			const int j = (int)game_rand(g, (uint32_t)i + 1), x = order[i];
			order[i] = order[j];
			order[j] = x;
		}
		for (int i = 0; i < NT; i++) {
			g->owner[order[i]] = i % g->np;
			g->armies[order[i]] = 1;
		}
		after_deal(g);
	} else {
		g->phase = PH_DRAFT;
		g->cur = 0;
		say(g, "Claim the territories in turns.");
	}
}

void game_claim(game_t *g, int t)
{
	if (g->phase != PH_DRAFT || t < 0 || g->owner[t] >= 0)
		return;
	g->owner[t] = g->cur;
	g->armies[t] = 1;
	say(g, "%s claims %s.", player_colour_name[g->cur], terr_name[t]);
	for (int i = 0; i < NT; i++)
		if (g->owner[i] < 0) {
			g->cur = (g->cur + 1) % g->np;
			return;
		}
	after_deal(g);
}

/* ---------------- cards ---------------- */

static int set_value(const game_t *g, const int8_t c[3])
{
	int n[4] = { 0 };
	for (int i = 0; i < 3; i++)
		n[game_card_type(c[i])]++;
	const int wild = n[3];
	int same = -1, mixed = 0;
	for (int k = 0; k < 3; k++)
		if (n[k] + wild == 3 && n[k] > 0)
			same = k;
	if (wild == 3)
		same = 2;
	if ((n[0] > 0) + (n[1] > 0) + (n[2] > 0) + wild == 3 && n[0] <= 1 && n[1] <= 1 && n[2] <= 1)
		mixed = 1;
	if (same < 0 && !mixed)
		return 0;
	if (g->opt.cards == CARDS_RISING) {
		static const int v[] = { 4, 6, 8, 10, 12, 15 };
		return g->trades < 6 ? v[g->trades] : 15 + 5 * (g->trades - 5);
	}
	static const int fixed[3] = { 4, 6, 8 };
	return mixed ? 10 : fixed[same];       /* with wild cards the best reading */
}

int game_best_set(const game_t *g, int p, int idx[3])
{
	const player_t *pl = &g->pl[p];
	int best = 0;
	for (int a = 0; a < pl->ncards; a++)
		for (int b = a + 1; b < pl->ncards; b++)
			for (int c = b + 1; c < pl->ncards; c++) {
				const int8_t s[3] = { pl->cards[a], pl->cards[b], pl->cards[c] };
				int v = set_value(g, s);
				if (!v)
					continue;
				/* a card of an owned territory adds 2 armies there: a small preference */
				int score = v * 4;
				for (int i = 0; i < 3; i++)
					if (s[i] < NT && g->owner[s[i]] == p)
						score++;
				if (score > best) {
					best = score;
					idx[0] = a;
					idx[1] = b;
					idx[2] = c;
				}
			}
	if (!best)
		return 0;
	const int8_t s[3] = { pl->cards[idx[0]], pl->cards[idx[1]], pl->cards[idx[2]] };
	return set_value(g, s);
}

int game_trade(game_t *g)
{
	int idx[3];
	player_t *pl = &g->pl[g->cur];
	const int v = game_best_set(g, g->cur, idx);
	if (!v)
		return 0;
	int bonus_t = -1;
	for (int i = 0; i < 3; i++) {
		const int c = pl->cards[idx[i]];
		if (bonus_t < 0 && c < NT && g->owner[c] == g->cur)
			bonus_t = c;
		memmove(g->deck + 1, g->deck, (size_t)g->deck_n);   /* back under the deck */
		g->deck[0] = (int8_t)c;
		g->deck_n++;
	}
	/* remove the three (highest index first) */
	for (int i = 2; i >= 0; i--) {
		for (int k = idx[i]; k < pl->ncards - 1; k++)
			pl->cards[k] = pl->cards[k + 1];
		pl->ncards--;
	}
	g->trades++;
	g->to_place += v;
	if (bonus_t >= 0) {
		g->armies[bonus_t] += 2;
		say(g, "%s trades in a set: %d armies, and 2 on %s.", player_colour_name[g->cur], v, terr_name[bonus_t]);
	} else {
		say(g, "%s trades in a set: %d armies.", player_colour_name[g->cur], v);
	}
	return v;
}

/* ---------------- turns ---------------- */

static void begin_turn(game_t *g)
{
	g->phase = PH_REINFORCE;
	g->conquered = 0;
	g->resume_attack = 0;
	g->sel = g->target = -1;
	g->to_place = game_reinforcements(g, g->cur);
	/* five cards or more: a set must go */
	while (g->pl[g->cur].ncards >= 5 && game_trade(g))
		;
	say(g, "%s receives %d armies.", player_colour_name[g->cur], g->to_place);
}

/* the next player with starting armies left; none: the first turn */
static void setup_next(game_t *g)
{
	for (int i = 1; i <= g->np; i++) {
		const int q = (g->cur + i) % g->np;
		if (g->pl[q].setup_left > 0) {
			g->cur = q;
			return;
		}
	}
	g->cur = 0;
	g->round = 1;
	begin_turn(g);
}

void game_setup_auto(game_t *g, int (*pick)(game_t *g))
{
	if (g->phase != PH_SETUP)
		return;
	player_t *pl = &g->pl[g->cur];
	while (pl->setup_left > 0) {
		const int t = pick(g);
		if (t < 0 || g->owner[t] != g->cur)
			break;
		g->armies[t]++;
		pl->setup_left--;
	}
	setup_next(g);
}

void game_place(game_t *g, int t, int n)
{
	if (t < 0 || g->owner[t] != g->cur || n <= 0)
		return;
	if (g->phase == PH_SETUP) {
		player_t *pl = &g->pl[g->cur];
		if (pl->setup_left <= 0)
			return;
		g->armies[t]++;
		pl->setup_left--;
		setup_next(g);
		return;
	}
	if (g->phase != PH_REINFORCE)
		return;
	if (n > g->to_place)
		n = g->to_place;
	g->armies[t] += n;
	g->to_place -= n;
	if (g->to_place == 0) {
		g->phase = PH_ATTACK;
		g->sel = g->target = -1;
		if (!g->resume_attack)
			say(g, "%s: attack!", player_colour_name[g->cur]);
		g->resume_attack = 0;
	}
}

int game_can_attack_from(const game_t *g, int t)
{
	if (t < 0 || g->owner[t] != g->cur || g->armies[t] < 2)
		return 0;
	for (int i = 0; terr_adj[t][i] >= 0; i++)
		if (g->owner[terr_adj[t][i]] != g->cur)
			return 1;
	return 0;
}

int game_can_attack(const game_t *g, int from, int to)
{
	return game_can_attack_from(g, from) && to >= 0 && g->owner[to] != g->cur && world_adjacent(from, to);
}

static void sort_desc(int *d, int n)
{
	for (int i = 0; i < n; i++)
		for (int j = i + 1; j < n; j++)
			if (d[j] > d[i]) {
				const int x = d[i];
				d[i] = d[j];
				d[j] = x;
			}
}

int game_attack(game_t *g)
{
	const int from = g->sel, to = g->target;
	if (g->phase != PH_ATTACK || !game_can_attack(g, from, to))
		return 0;
	const int def = g->owner[to];
	g->na = g->armies[from] - 1 < 3 ? g->armies[from] - 1 : 3;
	/* a capital is a fortress: its defender rolls up to 3 dice */
	int maxd = 2;
	if (g->opt.goal == GOAL_CAPITALS)
		for (int p = 0; p < g->np; p++)
			if (g->pl[p].capital == to)
				maxd = 3;
	g->nd = g->armies[to] < maxd ? g->armies[to] : maxd;
	for (int i = 0; i < g->na; i++)
		g->dice_a[i] = 1 + (int)game_rand(g, 6);
	for (int i = 0; i < g->nd; i++)
		g->dice_d[i] = 1 + (int)game_rand(g, 6);
	sort_desc(g->dice_a, g->na);
	sort_desc(g->dice_d, g->nd);
	g->lost_a = g->lost_d = 0;
	for (int i = 0; i < g->na && i < g->nd; i++) {
		if (g->dice_a[i] > g->dice_d[i])
			g->lost_d++;
		else
			g->lost_a++;
	}
	g->armies[from] -= g->lost_a;
	g->armies[to] -= g->lost_d;
	g->battles++;
	say(g, "%s attacks %s from %s: loses %d, destroys %d.", player_colour_name[g->cur], terr_name[to],
	    terr_name[from], g->lost_a, g->lost_d);
	if (g->armies[to] > 0)
		return 0;

	/* conquered */
	g->owner[to] = g->cur;
	g->conquered = 1;
	g->move_min = g->na;
	g->move_max = g->armies[from] - 1;
	if (g->move_min > g->move_max)
		g->move_min = g->move_max;
	g->move_n = g->move_max;
	g->phase = PH_OCCUPY;
	say(g, "%s conquers %s!", player_colour_name[g->cur], terr_name[to]);
	if (game_terr_count(g, def) == 0) {
		player_t *d = &g->pl[def], *a = &g->pl[g->cur];
		d->alive = 0;
		for (int i = 0; i < d->ncards && a->ncards < MAXCARDS; i++)
			a->cards[a->ncards++] = d->cards[i];
		d->ncards = 0;
		say(g, "%s wipes out the %s armies!", player_colour_name[g->cur], player_colour_name[def]);
		/* a mission to wipe them out that someone else now cannot do: 24 territories */
		for (int p = 0; p < g->np; p++)
			if (p != g->cur && g->pl[p].mission == 8 + def)
				g->pl[p].mission = 6;
	}
	return 1;
}

void game_occupy(game_t *g)
{
	if (g->phase != PH_OCCUPY)
		return;
	int n = g->move_n;
	if (n < g->move_min) n = g->move_min;
	if (n > g->move_max) n = g->move_max;
	g->armies[g->sel] -= n;
	g->armies[g->target] += n;
	g->phase = PH_ATTACK;
	const int from = g->sel;
	g->target = -1;
	if (!game_can_attack_from(g, from))
		g->sel = -1;
	if (check_win(g, g->cur))
		return;
	/* cards taken from a wiped out player: six or more must be traded now */
	if (g->pl[g->cur].ncards >= 6) {
		g->to_place = 0;
		while (g->pl[g->cur].ncards >= 5 && game_trade(g))
			;
		if (g->to_place > 0) {
			g->phase = PH_REINFORCE;
			g->resume_attack = 1;
		}
	}
}

void game_end_attack(game_t *g)
{
	if (g->phase != PH_ATTACK)
		return;
	g->phase = PH_FORTIFY;
	g->sel = g->target = -1;
	say(g, "%s: you may move armies once.", player_colour_name[g->cur]);
}

/* from and to joined by a chain of own territories */
int game_connected(const game_t *g, int from, int to)
{
	if (from < 0 || to < 0 || from == to || g->owner[from] != g->owner[to])
		return 0;
	uint8_t seen[NT] = { 0 };
	int q[NT], qh = 0, qt = 0;
	q[qt++] = from;
	seen[from] = 1;
	while (qh < qt) {
		const int t = q[qh++];
		if (t == to)
			return 1;
		for (int i = 0; terr_adj[t][i] >= 0; i++) {
			const int n = terr_adj[t][i];
			if (!seen[n] && g->owner[n] == g->owner[from]) {
				seen[n] = 1;
				q[qt++] = n;
			}
		}
	}
	return 0;
}

void game_start_transfer(game_t *g)
{
	if (g->phase != PH_FORTIFY || g->sel < 0 || g->target < 0)
		return;
	g->move_min = 1;
	g->move_max = g->armies[g->sel] - 1;
	g->move_n = g->move_max;
	g->phase = PH_TRANSFER;
}

void game_transfer(game_t *g)
{
	if (g->phase != PH_TRANSFER)
		return;
	int n = g->move_n;
	if (n < 1) n = 1;
	if (n > g->move_max) n = g->move_max;
	g->armies[g->sel] -= n;
	g->armies[g->target] += n;
	say(g, "%s moves %d armies from %s to %s.", player_colour_name[g->cur], n, terr_name[g->sel], terr_name[g->target]);
	game_end_turn(g);
}

void game_end_turn(game_t *g)
{
	if (g->phase == PH_OVER)
		return;
	player_t *pl = &g->pl[g->cur];
	if (g->conquered && g->deck_n > 0 && pl->ncards < MAXCARDS)
		pl->cards[pl->ncards++] = g->deck[--g->deck_n];
	if (check_win(g, g->cur))
		return;
	for (int i = 1; i <= g->np; i++) {
		const int q = (g->cur + i) % g->np;
		if (g->pl[q].alive) {
			if (q <= g->cur)
				g->round++;
			g->cur = q;
			break;
		}
	}
	begin_turn(g);
}
