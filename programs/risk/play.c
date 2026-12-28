/* DOMINIUM - the game screen.
 * Left: the map (960x640) with every territory tinted in its owner's colour and an army token.
 * Right: the commanders, the phase with what to do, buttons, the last battle's dice, the cards.
 * Top bar: round, player, goal. Bottom bar: the last event and the keys.
 * Mouse: click territories (right click: cancel / place everything), wheel to choose numbers.
 * Keyboard: arrows move the focus between territories, Enter acts on it, Backspace cancels,
 * Space ends the phase, the letters on the buttons, F fast computer turns, M music, Esc quits. */
#include <stdio.h>
#include <string.h>
#include "dominium.h"

#define PX 960                  /* the panel */
#define PW 320
#define GOLD   P4DOS_RGB(240, 200, 110)
#define GOLDDK P4DOS_RGB(140, 100, 40)
#define PARCH  P4DOS_RGB(236, 222, 190)
#define DIM    P4DOS_RGB(130, 115, 95)
#define WHITE  P4DOS_RGB(255, 250, 235)

enum { A_NONE, A_END_ATTACK, A_END_TURN, A_TRADE, A_AUTO, A_BLITZ, A_CONFIRM, A_CANCEL, A_MENU };

typedef struct {
	int action;
	int key;                    /* the letter, or P4DOS_KEY_* */
	char label[40];
} button_t;

static game_t G;
static view_t shown;            /* what the still picture shows */
static game_t panel_g;          /* the game state the panel shows */
static int panel_fast = -1, panel_anim = -1;
static int focus = -1;          /* the territory under the pointer or the keyboard cursor */
static int fast, quitting, blitz;
static uint32_t anim_until, cpu_at, shown_battles;
static int mouse_x = -100, mouse_y = -100, mouse_on;

/* the player colour, lighter for text on the dark panel */
static uint32_t text_rgb(int p)
{
	const uint8_t *c = player_rgb[p];
	return P4DOS_RGB((c[0] + 255) / 2, (c[1] + 255) / 2, (c[2] + 255) / 2);
}

static int human_turn(void)
{
	return G.phase != PH_OVER && G.pl[G.cur].type == PT_HUMAN;
}

/* ---------------- buttons ---------------- */

static int buttons(button_t *b)
{
	int n = 0;
	int idx[3];
#define ADD(a, k, l) do { b[n].action = (a); b[n].key = (k); snprintf(b[n].label, sizeof(b[n].label), "%s", (l)); n++; } while (0)
	if (G.phase == PH_OVER) {
		ADD(A_MENU, P4DOS_KEY_ENTER, "[Enter] Back to the menu");
		return n;
	}
	if (!human_turn())
		return 0;
	switch (G.phase) {
	case PH_DRAFT:
		ADD(A_AUTO, 'a', "[A] Claim one for me");
		break;
	case PH_SETUP:
		ADD(A_AUTO, 'a', "[A] Place the rest for me");
		break;
	case PH_REINFORCE:
		if (game_best_set(&G, G.cur, idx))
			ADD(A_TRADE, 't', "[T] Trade in cards");
		ADD(A_AUTO, 'a', "[A] Place them for me");
		break;
	case PH_ATTACK:
		if (game_can_attack(&G, G.sel, G.target))
			ADD(A_BLITZ, 'b', "[B] Blitz: attack to the end");
		ADD(A_END_ATTACK, ' ', "[Space] End the attacks");
		break;
	case PH_OCCUPY:
		ADD(A_CONFIRM, P4DOS_KEY_ENTER, "[Enter] Move the armies in");
		break;
	case PH_FORTIFY:
		ADD(A_END_TURN, ' ', "[Space] End the turn");
		break;
	case PH_TRANSFER:
		ADD(A_CONFIRM, P4DOS_KEY_ENTER, "[Enter] Move the armies");
		ADD(A_CANCEL, P4DOS_KEY_BACKSPACE, "[Bksp] Cancel");
		break;
	}
#undef ADD
	return n;
}

static void button_rect(int i, int *x, int *y, int *w, int *h)
{
	*x = PX + 12;
	*y = 452 + i * 38;
	*w = PW - 24;
	*h = 32;
}

/* ---------------- the still picture: the panel and the bars ---------------- */

static void text_lines(int y, const char *const *l, int n)
{
	for (int i = 0; i < n; i++)
		if (l[i])
			draw_text_shadow(PX + 14, y + i * 18, l[i], PARCH, 1);
}

static void draw_bars(void)
{
	p4dos_surface_t *s = draw_surface();
	for (int y = 0; y < GMY; y++) {
		const int k = 46 - y / 3;
		API->gfx_fill(s, 0, y, SW, 1, P4DOS_RGB(k, k * 2 / 3, k / 3));
	}
	API->gfx_fill(s, 0, GMY - 2, SW, 2, GOLDDK);
	for (int y = GMY + GMH; y < SH; y++) {
		const int k = 26 + (y - GMY - GMH) / 3;
		API->gfx_fill(s, 0, y, SW, 1, P4DOS_RGB(k, k * 2 / 3, k / 3));
	}
	API->gfx_fill(s, 0, GMY + GMH, SW, 2, GOLDDK);

	char t[200];
	int x = 14;
	if (G.phase == PH_DRAFT || G.phase == PH_SETUP)
		x += draw_text_shadow(x, 12, "DEPLOYMENT", GOLD, 1);
	else {
		snprintf(t, sizeof(t), "ROUND %d", G.round);
		x += draw_text_shadow(x, 12, t, GOLD, 1);
	}
	x += 24;
	if (G.phase != PH_OVER) {
		snprintf(t, sizeof(t), "%s %s", player_colour_name[G.cur], G.pl[G.cur].type == PT_HUMAN ? "(human)" : "(computer)");
		draw_text_shadow(x, 12, t, text_rgb(G.cur), 1);
	}
	/* the goal on the right */
	const char *goal;
	if (G.opt.goal == GOAL_WORLD)
		goal = "Goal: conquer the whole world";
	else if (G.opt.goal == GOAL_CAPITALS)
		goal = "Goal: hold every capital (gold star)";
	else if (G.phase != PH_OVER && G.pl[G.cur].type == PT_HUMAN) {
		snprintf(t, sizeof(t), "Mission: %s", game_mission_text(&G, G.cur));
		goal = t;
	} else
		goal = "Mission: secret";
	draw_text_shadow(SW - 14 - text_width(goal, 1), 12, goal, PARCH, 1);

	draw_text_shadow(14, GMY + GMH + 12, G.msg, PARCH, 1);
	const char *keys = fast ? "FAST  F: normal speed  M: music  Esc: menu" : "F: fast  M: music  Esc: menu";
	draw_text_shadow(SW - 14 - text_width(keys, 1), GMY + GMH + 12, keys, DIM, 1);
	draw_damage(0, 0, SW, GMY);
	draw_damage(0, GMY + GMH, SW, SH - GMY - GMH);
}

static void draw_card(int x, int y, int card)
{
	p4dos_surface_t *s = draw_surface();
	static const char sym[4] = { 'I', 'C', 'A', '*' };
	API->gfx_fill(s, x + 1, y + 1, 22, 30, P4DOS_RGB(15, 10, 5));
	API->gfx_fill(s, x, y, 22, 30, P4DOS_RGB(232, 218, 180));
	API->gfx_rect(s, x, y, 22, 30, GOLDDK);
	const char str[2] = { sym[game_card_type(card)], 0 };
	API->gfx_text(s, x + 7, y + 7, str, P4DOS_RGB(90, 30, 10), 0, P4DOS_FONT_8x16);
}

static void draw_panel_all(void)
{
	p4dos_surface_t *s = draw_surface();
	API->gfx_fill(s, PX, GMY, PW, GMH, P4DOS_RGB(28, 18, 10));
	API->gfx_fill(s, PX, GMY, 3, GMH, GOLDDK);
	API->gfx_rect(s, PX + 6, GMY + 4, PW - 10, GMH - 8, GOLDDK);

	/* the commanders */
	draw_text_shadow(PX + 14, 50, "COMMANDERS", GOLD, 1);
	draw_text_shadow(PX + 166, 50, "Terr Armies Cards", DIM, 1);
	for (int p = 0; p < G.np; p++) {
		const int y = 70 + p * 30;
		const player_t *pl = &G.pl[p];
		if (p == G.cur && G.phase != PH_OVER) {
			API->gfx_fill(s, PX + 10, y - 1, PW - 18, 28, P4DOS_RGB(70, 50, 22));
			API->gfx_rect(s, PX + 10, y - 1, PW - 18, 28, GOLD);
		}
		draw_banner(PX + 16, y - 2, p, pl->type == PT_CPU);
		draw_text_shadow(PX + 48, y + 5, player_colour_name[p], pl->alive ? text_rgb(p) : DIM, 1);
		if (!pl->alive) {
			draw_text_shadow(PX + 166, y + 5, "defeated", DIM, 1);
			continue;
		}
		char t[16];
		snprintf(t, sizeof(t), "%d", game_terr_count(&G, p));
		draw_text_shadow(PX + 198 - text_width(t, 1), y + 5, t, PARCH, 1);
		snprintf(t, sizeof(t), "%d", game_army_count(&G, p));
		draw_text_shadow(PX + 254 - text_width(t, 1), y + 5, t, PARCH, 1);
		snprintf(t, sizeof(t), "%d", pl->ncards);
		draw_text_shadow(PX + 298 - text_width(t, 1), y + 5, t, PARCH, 1);
	}
	API->gfx_line(s, PX + 20, 256, PX + PW - 20, 256, GOLDDK);

	/* the phase */
	static const char *const phase_name[] = { "DRAFT", "DEPLOYMENT", "REINFORCE", "ATTACK", "MOVE IN",
		"FORTIFY", "MOVE", "VICTORY" };
	draw_text_shadow(PX + 14, 266, phase_name[G.phase], GOLD, 2);
	char t[80], t2[80];
	const char *l[6] = { 0 };
	if (G.phase == PH_OVER) {
		snprintf(t, sizeof(t), "The %s armies have won!", player_colour_name[G.winner]);
		l[0] = t;
		l[1] = G.opt.goal == GOAL_WORLD ? "The whole world is theirs." :
		       G.opt.goal == GOAL_CAPITALS ? "Every capital is in their hands." : "Their mission is complete:";
		if (G.opt.goal == GOAL_MISSION) {
			snprintf(t2, sizeof(t2), "%s.", game_mission_text(&G, G.winner));
			l[2] = t2;
		}
		text_lines(310, l, 3);
	} else if (!human_turn()) {
		snprintf(t, sizeof(t), "%s is making its move...", player_colour_name[G.cur]);
		l[0] = t;
		l[1] = fast ? "Fast: press F for normal speed." : "Press F to speed it up.";
		text_lines(310, l, 2);
	} else {
		switch (G.phase) {
		case PH_DRAFT:
			l[0] = "Click a free territory to claim it.";
			break;
		case PH_SETUP:
			l[0] = "Click one of your territories";
			l[1] = "to place an army there.";
			break;
		case PH_REINFORCE:
			l[0] = "Click your territories to place";
			l[1] = "reinforcements. A right click";
			l[2] = "places all the rest there.";
			{
				int idx[3];
				if (game_best_set(&G, G.cur, idx))
					l[3] = "You can trade in a set of cards.";
			}
			break;
		case PH_ATTACK:
			if (G.sel < 0) {
				l[0] = "Click one of your territories with";
				l[1] = "two or more armies to attack from.";
			} else {
				snprintf(t, sizeof(t), "Attacking from %s.", terr_name[G.sel]);
				l[0] = t;
				l[1] = "Click an enemy neighbour to roll.";
				l[2] = "Right click: choose another one.";
			}
			break;
		case PH_OCCUPY:
			snprintf(t, sizeof(t), "%s is yours!", terr_name[G.target]);
			l[0] = t;
			l[1] = "How many armies move in: arrows,";
			l[2] = "mouse wheel, or click the two";
			l[3] = "territories.";
			break;
		case PH_FORTIFY:
			if (G.sel < 0) {
				l[0] = "You may move armies once between";
				l[1] = "two connected territories of yours:";
				l[2] = "click the one to move them from.";
			} else {
				snprintf(t, sizeof(t), "From %s:", terr_name[G.sel]);
				l[0] = t;
				l[1] = "click where the armies go.";
				l[2] = "Right click: choose another one.";
			}
			break;
		case PH_TRANSFER:
			snprintf(t, sizeof(t), "%s to %s.", terr_name[G.sel], terr_name[G.target]);
			l[0] = t;
			l[1] = "How many armies: arrows, mouse";
			l[2] = "wheel, or click the two territories.";
			break;
		}
		text_lines(310, l, 4);
	}
	/* the number that matters now */
	t[0] = 0;
	if (G.phase == PH_SETUP)
		snprintf(t, sizeof(t), "Armies to place: %d", G.pl[G.cur].setup_left);
	else if (G.phase == PH_REINFORCE)
		snprintf(t, sizeof(t), "Armies to place: %d", G.to_place);
	else if (G.phase == PH_OCCUPY || G.phase == PH_TRANSFER)
		snprintf(t, sizeof(t), "Armies to move: %d  (%d-%d)", G.move_n, G.move_min, G.move_max);
	if (t[0])
		draw_text_shadow(PX + 14, 418, t, WHITE, 1);

	button_t b[3];
	const int nb = buttons(b);
	for (int i = 0; i < nb; i++) {
		int x, y, w, h;
		button_rect(i, &x, &y, &w, &h);
		draw_panel(x, y, w, h, 230);
		draw_text_shadow(x + (w - text_width(b[i].label, 1)) / 2, y + 8, b[i].label, GOLD, 1);
	}

	/* the last battle */
	API->gfx_line(s, PX + 20, 566, PX + PW - 20, 566, GOLDDK);
	draw_text_shadow(PX + 14, 574, "Last battle", DIM, 1);
	if (G.battles) {
		for (int i = 0; i < G.na; i++)
			draw_die(PX + 14 + i * 32, 594, G.dice_a[i], 1);
		draw_text_shadow(PX + 116, 600, "vs", DIM, 1);
		for (int i = 0; i < G.nd; i++)
			draw_die(PX + 142 + i * 32, 594, G.dice_d[i], 0);
		snprintf(t, sizeof(t), "lost %d : %d", G.lost_a, G.lost_d);
		draw_text_shadow(PX + PW - 16 - text_width(t, 1), 574, t, PARCH, 1);
	}
	/* the cards of the human player on turn */
	draw_text_shadow(PX + 14, 640, "Cards", DIM, 1);
	if (G.phase != PH_OVER && G.pl[G.cur].type == PT_HUMAN) {
		for (int i = 0; i < G.pl[G.cur].ncards && i < 9; i++)
			draw_card(PX + 70 + i * 26, 634, G.pl[G.cur].cards[i]);
	} else if (G.phase != PH_OVER) {
		snprintf(t, sizeof(t), "%d hidden", G.pl[G.cur].ncards);
		draw_text_shadow(PX + 70, 640, t, DIM, 1);
	}
	draw_damage(PX, GMY, PW, GMH);
}

/* ---------------- the map ---------------- */

static void make_view(view_t *v)
{
	for (int t = 0; t < NT; t++) {
		v->owner[t] = (int16_t)G.owner[t];
		v->armies[t] = (int16_t)G.armies[t];
		v->hl[t] = 0;
		v->capital[t] = 0;
	}
	if (G.opt.goal == GOAL_CAPITALS)
		for (int p = 0; p < G.np; p++)
			if (G.pl[p].capital >= 0)
				v->capital[G.pl[p].capital] = 1;
	if (G.sel >= 0)
		v->hl[G.sel] = 1;
	if (G.target >= 0)
		v->hl[G.target] = 2;
	if (human_turn() && G.sel >= 0 && G.target < 0) {
		for (int t = 0; t < NT; t++) {
			if (G.phase == PH_ATTACK && game_can_attack(&G, G.sel, t))
				v->hl[t] = 2;
			if (G.phase == PH_FORTIFY && t != G.sel && game_connected(&G, G.sel, t))
				v->hl[t] = 2;
		}
	}
}

/* brings the still picture up to date: changed territories, the panel, the bars */
static void refresh(int force)
{
	draw_target_base(1);
	view_t v;
	make_view(&v);
	for (int t = 0; t < NT; t++)
		if (force || v.owner[t] != shown.owner[t] || v.armies[t] != shown.armies[t] || v.hl[t] != shown.hl[t] ||
		    v.capital[t] != shown.capital[t]) {
			shown.owner[t] = v.owner[t];
			shown.armies[t] = v.armies[t];
			shown.hl[t] = v.hl[t];
			shown.capital[t] = v.capital[t];
			if (!force)
				draw_map_rect(box_x0[t], box_y0[t], box_x1[t] - box_x0[t], box_y1[t] - box_y0[t], &shown);
		}
	if (force)
		draw_map_rect(GMX, GMY, GMW, GMH, &shown);
	game_t cmp = G;
	cmp.seed = panel_g.seed;
	const int anim = anim_until != 0;
	if (force || memcmp(&cmp, &panel_g, sizeof(cmp)) || panel_fast != fast || panel_anim != anim) {
		panel_g = G;
		panel_fast = fast;
		panel_anim = anim;
		draw_panel_all();
		draw_bars();
		if (G.phase == PH_OVER) {
			/* the victory banner on the map */
			const int w = 560, h = 120, x = GMX + (GMW - w) / 2, y = GMY + 250;
			draw_panel(x, y, w, h, 235);
			char t[64];
			snprintf(t, sizeof(t), "%s VICTORY", player_colour_name[G.winner]);
			for (char *c = t; *c; c++)
				if (*c >= 'a' && *c <= 'z')
					*c -= 32;
			draw_text_shadow(x + (w - text_width(t, 3)) / 2, y + 18, t, text_rgb(G.winner), 3);
			const char *sub = "The world bows to a new master.";
			draw_text_shadow(x + (w - text_width(sub, 1)) / 2, y + 86, sub, PARCH, 1);
			draw_damage(x - 6, y - 6, w + 12, h + 12);
		}
	}
	draw_target_base(0);
}

/* ---------------- actions ---------------- */

static void start_dice(void)
{
	sfx_play(SFX_DICE);
	anim_until = API->time_ms() + (fast ? 150 : 420);
	if (anim_until == 0)
		anim_until = 1;
}

static void after_battle(int conquered)
{
	if (conquered) {
		sfx_play(SFX_CONQUER);
		blitz = 0;
	}
	if (G.phase == PH_OVER)
		sfx_play(SFX_VICTORY);
}

static void do_attack(void)
{
	start_dice();
	after_battle(game_attack(&G));
}

static void auto_place_all(void)
{
	if (G.phase == PH_SETUP)
		game_setup_auto(&G, ai_place);
	while (G.phase == PH_REINFORCE && G.to_place > 0)
		game_place(&G, ai_place(&G), 1);
}

static void act(int a)
{
	switch (a) {
	case A_END_ATTACK:
		blitz = 0;
		game_end_attack(&G);
		sfx_play(SFX_CHANGE);
		break;
	case A_END_TURN:
		game_end_turn(&G);
		sfx_play(SFX_CHANGE);
		break;
	case A_TRADE:
		if (game_trade(&G))
			sfx_play(SFX_SELECT);
		break;
	case A_AUTO:
		if (G.phase == PH_DRAFT)
			game_claim(&G, ai_draft(&G));
		else
			auto_place_all();
		sfx_play(SFX_PLACE);
		break;
	case A_BLITZ:
		if (game_can_attack(&G, G.sel, G.target)) {
			blitz = 1;
			do_attack();
		}
		break;
	case A_CONFIRM:
		if (G.phase == PH_OCCUPY)
			game_occupy(&G);
		else
			game_transfer(&G);
		sfx_play(SFX_PLACE);
		if (G.phase == PH_OVER)
			sfx_play(SFX_VICTORY);
		break;
	case A_CANCEL:
		if (G.phase == PH_TRANSFER) {
			G.phase = PH_FORTIFY;
			G.sel = G.target = -1;
		}
		break;
	}
}

static void adjust(int d)
{
	if (G.phase != PH_OCCUPY && G.phase != PH_TRANSFER)
		return;
	const int n = G.move_n + d;
	if (n >= G.move_min && n <= G.move_max) {
		G.move_n = n;
		sfx_play(SFX_MOVE);
	}
}

/* a click on territory t (right: the second button) */
static void click(int t, int right)
{
	if (!human_turn() || t < 0)
		return;
	switch (G.phase) {
	case PH_DRAFT:
		if (G.owner[t] < 0) {
			game_claim(&G, t);
			sfx_play(SFX_PLACE);
		}
		break;
	case PH_SETUP:
		if (G.owner[t] == G.cur) {
			game_place(&G, t, 1);
			sfx_play(SFX_PLACE);
		}
		break;
	case PH_REINFORCE:
		if (G.owner[t] == G.cur) {
			game_place(&G, t, right ? G.to_place : 1);
			sfx_play(SFX_PLACE);
		}
		break;
	case PH_ATTACK:
		if (right) {
			G.sel = G.target = -1;
			blitz = 0;
		} else if (game_can_attack_from(&G, t)) {
			G.sel = t;
			G.target = -1;
			sfx_play(SFX_MOVE);
		} else if (game_can_attack(&G, G.sel, t)) {
			G.target = t;
			do_attack();
		}
		break;
	case PH_OCCUPY:
	case PH_TRANSFER:
		if (right && G.phase == PH_TRANSFER)
			act(A_CANCEL);
		else if (t == G.target)
			adjust(1);
		else if (t == G.sel)
			adjust(-1);
		break;
	case PH_FORTIFY:
		if (right) {
			G.sel = -1;
		} else if (G.sel >= 0 && t != G.sel && game_connected(&G, G.sel, t)) {
			G.target = t;
			game_start_transfer(&G);
			sfx_play(SFX_MOVE);
		} else if (G.owner[t] == G.cur && G.armies[t] >= 2) {
			G.sel = t;
			sfx_play(SFX_MOVE);
		}
		break;
	}
}

/* the arrow keys move the focus to the nearest token that way */
static void move_focus(int dx, int dy)
{
	if (focus < 0) {
		/* start on the selection, else on the largest army of the player in turn */
		focus = G.sel;
		if (focus < 0) {
			focus = 0;
			for (int t = 0, most = 0; t < NT; t++)
				if (G.owner[t] == G.cur && G.armies[t] > most) {
					most = G.armies[t];
					focus = t;
				}
		}
		return;
	}
	int best = -1, bs = 1 << 30;
	for (int t = 0; t < NT; t++) {
		if (t == focus)
			continue;
		const int x = tok_x[t] - tok_x[focus], y = tok_y[t] - tok_y[focus];
		const int along = x * dx + y * dy, across = x * dy - y * dx;
		if (along <= 0)
			continue;
		const int s = along + (across < 0 ? -across : across) * 2;
		if (s < bs) {
			bs = s;
			best = t;
		}
	}
	if (best >= 0)
		focus = best;
}

/* ---------------- the computer's moves, one step at a time ---------------- */

static void cpu_step(uint32_t now)
{
	int wait = 300;
	int f, t, n;
	switch (G.phase) {
	case PH_DRAFT:
		game_claim(&G, ai_draft(&G));
		wait = 140;
		break;
	case PH_SETUP:
		game_place(&G, ai_place(&G), 1);
		wait = 30;
		break;
	case PH_REINFORCE:
		if (ai_wants_trade(&G) && game_trade(&G)) {
			wait = 600;
			break;
		}
		n = G.to_place > 3 ? (G.to_place + 2) / 3 : G.to_place;
		game_place(&G, ai_place(&G), n);
		sfx_play(SFX_PLACE);
		wait = 260;
		break;
	case PH_ATTACK:
		if (ai_attack(&G, &f, &t)) {
			if (f == G.sel && t == G.target) {
				do_attack();
				wait = 120;
			} else {
				G.sel = f;
				G.target = t;
				wait = 550;            /* the arrow shows the plan first */
			}
		} else {
			game_end_attack(&G);
			wait = 400;
		}
		break;
	case PH_OCCUPY:
		G.move_n = ai_occupy(&G);
		game_occupy(&G);
		if (G.phase == PH_OVER)
			sfx_play(SFX_VICTORY);
		wait = 350;
		break;
	case PH_FORTIFY:
		if (ai_fortify(&G, &f, &t, &n)) {
			G.sel = f;
			G.target = t;
			game_start_transfer(&G);
			G.move_n = n;
			wait = 600;
		} else {
			game_end_turn(&G);
			wait = 500;
		}
		break;
	case PH_TRANSFER:
		game_transfer(&G);
		wait = 500;
		break;
	}
	if (fast)
		wait /= 5;
	cpu_at = now + (uint32_t)wait;
}

/* ---------------- the moving parts ---------------- */

static void arrow(int a, int b, uint32_t col)
{
	p4dos_surface_t *s = draw_surface();
	const int x0 = tok_x[a], y0 = tok_y[a], x1 = tok_x[b], y1 = tok_y[b];
	for (int d = -1; d <= 1; d++) {
		API->gfx_line(s, x0 + d, y0, x1 + d, y1, col);
		API->gfx_line(s, x0, y0 + d, x1, y1 + d, col);
	}
	API->gfx_circle(s, x1, y1, 16, col, 0);
	API->gfx_circle(s, x1, y1, 17, col, 0);
	int lx = x0 < x1 ? x0 : x1, ly = y0 < y1 ? y0 : y1;
	int hx = x0 < x1 ? x1 : x0, hy = y0 < y1 ? y1 : y0;
	draw_damage(lx - 20, ly - 20, hx - lx + 40, hy - ly + 40);
}

static void ring(int t, int r, uint32_t col)
{
	p4dos_surface_t *s = draw_surface();
	API->gfx_circle(s, tok_x[t], tok_y[t], r, col, 0);
	API->gfx_circle(s, tok_x[t], tok_y[t], r + 1, col, 0);
	draw_damage(tok_x[t] - r - 3, tok_y[t] - r - 3, 2 * r + 7, 2 * r + 7);
}

static void tooltip(int t)
{
	if (t < 0 || !mouse_on)
		return;
	char l1[48], l2[48];
	snprintf(l1, sizeof(l1), "%s", terr_name[t]);
	if (G.owner[t] >= 0)
		snprintf(l2, sizeof(l2), "%s, %d arm%s - %s", player_colour_name[G.owner[t]], G.armies[t],
		         G.armies[t] == 1 ? "y" : "ies", cont_name[terr_cont[t]]);
	else
		snprintf(l2, sizeof(l2), "free - %s", cont_name[terr_cont[t]]);
	const int w1 = text_width(l1, 1), w2 = text_width(l2, 1);
	const int w = (w1 > w2 ? w1 : w2) + 16, h = 44;
	int x = mouse_x + 18, y = mouse_y + 18;
	if (x + w > GMX + GMW) x = mouse_x - w - 8;
	if (y + h > GMY + GMH) y = mouse_y - h - 8;
	draw_panel(x, y, w, h, 225);
	draw_text_shadow(x + 8, y + 6, l1, GOLD, 1);
	draw_text_shadow(x + 8, y + 23, l2, G.owner[t] >= 0 ? text_rgb(G.owner[t]) : PARCH, 1);
	draw_damage(x - 6, y - 6, w + 12, h + 12);
}

static void quit_box(void)
{
	const int w = 520, h = 110, x = GMX + (GMW - w) / 2, y = GMY + 260;
	draw_panel(x, y, w, h, 245);
	const char *a = "Leave this war and go back to the menu?", *b = "Y: yes      N: no";
	draw_text_shadow(x + (w - text_width(a, 1)) / 2, y + 30, a, PARCH, 1);
	draw_text_shadow(x + (w - text_width(b, 1)) / 2, y + 64, b, GOLD, 1);
	draw_damage(x - 6, y - 6, w + 12, h + 12);
}

static void frame(uint32_t now)
{
	draw_begin_frame();
	const int pulse = (int)(now % 800) < 400;
	if (G.sel >= 0)
		ring(G.sel, 16 + pulse, P4DOS_RGB(255, 245, 200));
	if (G.sel >= 0 && G.target >= 0 && (G.phase == PH_ATTACK || G.phase == PH_OCCUPY))
		arrow(G.sel, G.target, P4DOS_RGB(220, 40, 30));
	else if (G.sel >= 0 && G.target >= 0)
		arrow(G.sel, G.target, P4DOS_RGB(240, 200, 110));
	if (focus >= 0 && human_turn())
		ring(focus, 20, pulse ? P4DOS_RGB(255, 255, 255) : P4DOS_RGB(200, 200, 200));
	if (anim_until) {
		/* rolling dice over the last battle box */
		uint32_t r = now * 2654435761u;
		for (int i = 0; i < G.na; i++, r = r * 1103515245u + 12345u)
			draw_die(PX + 14 + i * 32, 594, 1 + (int)((r >> 16) % 6), 1);
		for (int i = 0; i < G.nd; i++, r = r * 1103515245u + 12345u)
			draw_die(PX + 142 + i * 32, 594, 1 + (int)((r >> 16) % 6), 0);
		draw_damage(PX + 10, 590, 260, 36);
	}
	tooltip(focus);
	if (quitting)
		quit_box();
	if (mouse_on)
		draw_pointer(mouse_x, mouse_y);
	draw_end_frame();
}

/* ---------------- the loop ---------------- */

int play_run(options_t *o)
{
	game_new(&G, o, (uint32_t)API->time_us());
	memset(&panel_g, 0xFF, sizeof(panel_g));
	focus = -1;
	fast = quitting = blitz = 0;
	anim_until = 0;
	shown_battles = 0;
	cpu_at = API->time_ms() + 800;
	if (draw_game_enter())
		return -1;
	refresh(1);
	API->mouse_mode(P4DOS_MOUSE_BUTTONS | P4DOS_MOUSE_PIXEL);

	for (;;) {
		const uint32_t now = API->time_ms();
		while (API->con_kbhit()) {
			int k = API->con_getkey();
			if (k >= 'A' && k <= 'Z')
				k += 32;
			if (k == P4DOS_KEY_MOUSE) {
				p4dos_mouse_t m = { .size = sizeof(m) };
				API->mouse_event(&m);
				mouse_x = m.x;
				mouse_y = m.y;
				mouse_on = 1;
				if (quitting || anim_until)
					continue;
				const int t = world_at(m.x, m.y);
				if (m.type == P4DOS_MOUSE_EV_MOVE) {
					focus = t;
				} else if (m.type == P4DOS_MOUSE_EV_DOWN) {
					/* a button? */
					button_t b[3];
					const int nb = buttons(b);
					int hitb = 0;
					for (int i = 0; i < nb; i++) {
						int x, y, w, h;
						button_rect(i, &x, &y, &w, &h);
						if (m.x >= x && m.x < x + w && m.y >= y && m.y < y + h) {
							if (b[i].action == A_MENU)
								return 0;
							act(b[i].action);
							hitb = 1;
						}
					}
					if (!hitb)
						click(t, m.button == P4DOS_MOUSE_RIGHT);
				} else if (m.type == P4DOS_MOUSE_EV_WHEEL) {
					adjust(m.wheel > 0 ? 1 : -1);
				}
				continue;
			}
			if (quitting) {
				if (k == 'y' || k == P4DOS_KEY_ENTER)
					return 0;
				if (k == 'n' || k == P4DOS_KEY_ESC)
					quitting = 0;
				continue;
			}
			if (k == P4DOS_KEY_ESC) {
				if (G.phase == PH_OVER)
					return 0;
				quitting = 1;
				sfx_play(SFX_BACK);
				continue;
			}
			if (k == 'm') {
				o->music = !o->music;
				music_play(o->music);
				continue;
			}
			if (k == 'f') {
				fast = !fast;
				continue;
			}
			if (anim_until)
				continue;
			button_t b[3];
			const int nb = buttons(b);
			int done = 0;
			for (int i = 0; i < nb && !done; i++)
				if (b[i].key == k) {
					if (b[i].action == A_MENU)
						return 0;
					act(b[i].action);
					done = 1;
				}
			if (done)
				continue;
			mouse_on = 0;           /* the keyboard leads now: no tooltip, no pointer */
			if (G.phase == PH_OCCUPY || G.phase == PH_TRANSFER) {
				if (k == P4DOS_KEY_UP || k == P4DOS_KEY_RIGHT || k == '+')
					adjust(1);
				else if (k == P4DOS_KEY_DOWN || k == P4DOS_KEY_LEFT || k == '-')
					adjust(-1);
				continue;
			}
			if (k == P4DOS_KEY_LEFT) move_focus(-1, 0);
			else if (k == P4DOS_KEY_RIGHT) move_focus(1, 0);
			else if (k == P4DOS_KEY_UP) move_focus(0, -1);
			else if (k == P4DOS_KEY_DOWN) move_focus(0, 1);
			else if (k == P4DOS_KEY_ENTER) click(focus, 0);
			else if (k == P4DOS_KEY_BACKSPACE) click(focus >= 0 ? focus : 0, 1);
		}

		/* the dice stop rolling; blitz rolls again */
		if (anim_until && (int32_t)(now - anim_until) >= 0) {
			anim_until = 0;
			if (blitz && G.phase == PH_ATTACK && game_can_attack(&G, G.sel, G.target))
				do_attack();
			else
				blitz = 0;
		}
		/* the computer plays */
		if (!anim_until && !quitting && G.phase != PH_OVER && G.pl[G.cur].type == PT_CPU &&
		    (int32_t)(now - cpu_at) >= 0)
			cpu_step(now);
		if (!anim_until)
			refresh(0);
		frame(now);
	}
}
