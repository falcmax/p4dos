/* DOMSIM - plays DOMINIUM games between computer players only, in text mode, to test the
 * rules and the computer players: every goal, deal and difficulty. Reports how each game
 * ended and checks the state after every step (armies, owners, cards).
 * build: p4cc -O2 -o DOMSIM.ELF tools/sim.c world.c game.c ai.c */
#include <stdio.h>
#include <string.h>
#include "../dominium.h"

const uint8_t player_rgb[MAX_PLAYERS][3];
const char *const player_colour_name[MAX_PLAYERS] = { "Red", "Blue", "Green", "Gold", "Purple", "Black" };

static int check(const game_t *g, const char *where)
{
	int cards = g->deck_n;
	for (int p = 0; p < g->np; p++) {
		cards += g->pl[p].ncards;
		if (g->pl[p].ncards < 0 || g->pl[p].ncards > MAXCARDS) {
			printf("BAD %s: player %d has %d cards\n", where, p, g->pl[p].ncards);
			return 1;
		}
	}
	if (cards > NCARDS) {
		printf("BAD %s: %d cards in play\n", where, cards);
		return 1;
	}
	if (g->phase >= PH_REINFORCE)
		for (int t = 0; t < NT; t++)
			if (g->owner[t] < 0 || g->owner[t] >= g->np || (g->armies[t] < 1 && !(g->phase == PH_OCCUPY && t == g->target))) {
				printf("BAD %s: territory %d owner %d armies %d\n", where, t, g->owner[t], g->armies[t]);
				return 1;
			}
	return 0;
}

static game_t G;

int main(int argc, char **argv)
{
	int games = argc > 1 ? 0 : 60;
	if (argc > 1)
		sscanf(argv[1], "%d", &games);
	int bad = 0, stuck = 0, wins[MAX_PLAYERS] = { 0 }, rounds_sum = 0;
	const uint32_t t0 = API->time_ms();
	for (int n = 0; n < games; n++) {
		options_t o;
		memset(&o, 0, sizeof(o));
		o.players = 2 + n % 5;
		for (int p = 0; p < MAX_PLAYERS; p++)
			o.type[p] = PT_CPU;
		o.difficulty = n / 5 % 3;
		o.deal = n / 15 % 2;
		o.goal = n / 2 % 3;
		o.cards = n % 2;
		game_new(&G, &o, 12345u + (uint32_t)n * 7919u);
		long steps = 0;
		int f, t, k;
		while (G.phase != PH_OVER && steps < 200000 && G.round < 400) {
			switch (G.phase) {
			case PH_DRAFT: game_claim(&G, ai_draft(&G)); break;
			case PH_SETUP: game_place(&G, ai_place(&G), 1); break;
			case PH_REINFORCE:
				if (ai_wants_trade(&G) && game_trade(&G))
					break;
				game_place(&G, ai_place(&G), G.to_place > 3 ? (G.to_place + 2) / 3 : G.to_place);
				break;
			case PH_ATTACK:
				if (ai_attack(&G, &f, &t)) {
					G.sel = f;
					G.target = t;
					game_attack(&G);
				} else
					game_end_attack(&G);
				break;
			case PH_OCCUPY: G.move_n = ai_occupy(&G); game_occupy(&G); break;
			case PH_FORTIFY:
				if (ai_fortify(&G, &f, &t, &k)) {
					G.sel = f;
					G.target = t;
					game_start_transfer(&G);
					G.move_n = k;
				} else
					game_end_turn(&G);
				break;
			case PH_TRANSFER: game_transfer(&G); break;
			}
			steps++;
			if (check(&G, "step")) {
				bad++;
				break;
			}
		}
		if (G.phase == PH_OVER) {
			wins[G.winner]++;
			rounds_sum += G.round;
		} else {
			stuck++;
		}
		printf("game %2d: %d players, %s, %s, goal %d, cards %d: %s after %d rounds, %ld steps\n", n, o.players,
		       o.difficulty == 0 ? "recruit" : o.difficulty == 1 ? "officer" : "general",
		       o.deal ? "draft" : "random", o.goal, o.cards,
		       G.phase == PH_OVER ? player_colour_name[G.winner] : "NO WINNER", G.round, steps);
	}
	printf("%d games in %u ms: %d without a winner, %d bad states, average %d rounds\n", games,
	       (unsigned)(API->time_ms() - t0), stuck, bad, games - stuck ? rounds_sum / (games - stuck) : 0);
	return bad || stuck;
}
