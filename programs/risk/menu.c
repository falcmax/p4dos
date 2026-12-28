/* DOMINIUM - the start screen: the armies (how many, human or computer) on the left, the rules
 * on the right, the buttons at the bottom. Keyboard (arrows, Enter, Esc, Tab, M) and mouse
 * (pointer, click, right click, wheel). */
#include <stdio.h>
#include <string.h>
#include "dominium.h"

enum {
	IT_PLAYERS, IT_P0, IT_P5 = IT_P0 + 5,
	IT_DIFF, IT_DEAL, IT_GOAL, IT_CARDS, IT_MUSIC, IT_VOL,
	IT_START, IT_QUIT, IT_N
};

#define GOLD   P4DOS_RGB(240, 200, 110)
#define PARCH  P4DOS_RGB(236, 222, 190)
#define DIM    P4DOS_RGB(120, 105, 85)
#define WHITE  P4DOS_RGB(255, 250, 235)

static const char *const diff_name[DIFF_N] = { "Recruit", "Officer", "General" };
static const char *const deal_name[DEAL_N] = { "Random", "Draft" };
static const char *const goal_name[GOAL_N] = { "World", "Missions", "Capitals" };
static const char *const cards_name[CARDS_N] = { "Rising", "Fixed" };

static int active(const options_t *o, int it)
{
	return !(it >= IT_P0 && it <= IT_P5) || it - IT_P0 < o->players;
}

static void item_rect(int it, int *x, int *y, int *w, int *h)
{
	if (it == IT_PLAYERS) {
		*x = 140; *y = 242; *w = 460; *h = 40;
	} else if (it >= IT_P0 && it <= IT_P5) {
		*x = 140; *y = 296 + (it - IT_P0) * 46; *w = 460; *h = 40;
	} else if (it >= IT_DIFF && it <= IT_VOL) {
		*x = 680; *y = 242 + (it - IT_DIFF) * 58; *w = 460; *h = 40;
	} else if (it == IT_START) {
		*x = 300; *y = 618; *w = 440; *h = 54;
	} else {
		*x = 780; *y = 618; *w = 200; *h = 54;
	}
}

static const char *label(int it)
{
	static const char *const l[] = { "Players", "", "", "", "", "", "",
		"Difficulty", "Territories", "Goal", "Cards", "Music", "Volume",
		"START THE CONQUEST", "QUIT" };
	return l[it];
}

static void value(const options_t *o, int it, char *buf, int n)
{
	switch (it) {
	case IT_PLAYERS: snprintf(buf, n, "%d", o->players); break;
	case IT_DIFF:    snprintf(buf, n, "%s", diff_name[o->difficulty]); break;
	case IT_DEAL:    snprintf(buf, n, "%s", deal_name[o->deal]); break;
	case IT_GOAL:    snprintf(buf, n, "%s", goal_name[o->goal]); break;
	case IT_CARDS:   snprintf(buf, n, "%s", cards_name[o->cards]); break;
	case IT_MUSIC:   snprintf(buf, n, "%s", o->music ? "On" : "Off"); break;
	case IT_VOL:     snprintf(buf, n, "%d%%", o->volume); break;
	default:
		if (it >= IT_P0 && it <= IT_P5)
			snprintf(buf, n, "%s", o->type[it - IT_P0] == PT_HUMAN ? "Human" : "Computer");
		else
			buf[0] = 0;
	}
}

static const char *hint(const options_t *o, int it)
{
	switch (it) {
	case IT_PLAYERS: return "From 2 to 6 armies fight for the world.";
	case IT_DIFF: {
		static const char *const h[] = {
			"Recruit: the computer attacks at random and defends poorly.",
			"Officer: the computer guards its borders and picks its battles.",
			"General: the computer goes for continents and punishes mistakes." };
		return h[o->difficulty];
	}
	case IT_DEAL:
		return o->deal == DEAL_RANDOM ? "The territories are dealt out at random."
		                              : "Players take turns claiming a free territory.";
	case IT_GOAL: {
		static const char *const h[] = {
			"Conquer every territory in the world to win.",
			"Each player gets a secret mission: the first to complete it wins.",
			"Each player has a capital: hold all the capitals to win." };
		return h[o->goal];
	}
	case IT_CARDS:
		return o->cards == CARDS_RISING ? "Each set of cards traded in is worth more than the last one."
		                                : "A set is worth a fixed number of armies by its symbols.";
	case IT_MUSIC: return "Press M at any time to switch the music on or off.";
	case IT_VOL:   return "Music volume (arrow keys or mouse wheel).";
	case IT_START: return "Enter: to war!   Esc: quit   Arrows and mouse: choose";
	case IT_QUIT:  return "Back to P4-DOS.";
	default:
		return "Human: you command it.  Computer: the P4 leads this army.";
	}
}

/* changes the item by dir (+1 / -1); 1 if something changed */
static int change(options_t *o, int it, int dir)
{
	switch (it) {
	case IT_PLAYERS: {
		const int n = o->players + dir;
		if (n < 2 || n > MAX_PLAYERS)
			return 0;
		o->players = n;
		return 1;
	}
	case IT_DIFF:  o->difficulty = (o->difficulty + dir + DIFF_N) % DIFF_N; return 1;
	case IT_DEAL:  o->deal = (o->deal + dir + DEAL_N) % DEAL_N; return 1;
	case IT_GOAL:  o->goal = (o->goal + dir + GOAL_N) % GOAL_N; return 1;
	case IT_CARDS: o->cards = (o->cards + dir + CARDS_N) % CARDS_N; return 1;
	case IT_MUSIC:
		o->music = !o->music;
		music_play(o->music);
		return 1;
	case IT_VOL: {
		const int v = o->volume + dir * 10;
		if (v < 0 || v > 100)
			return 0;
		o->volume = v;
		music_volume(v);
		return 1;
	}
	default:
		if (it >= IT_P0 && it <= IT_P5) {
			o->type[it - IT_P0] = !o->type[it - IT_P0];
			return 1;
		}
		return 0;
	}
}

static void draw_item(const options_t *o, int it, int sel, uint32_t now)
{
	int x, y, w, h;
	item_rect(it, &x, &y, &w, &h);
	const int on = active(o, it);
	if (it == IT_START || it == IT_QUIT) {
		draw_panel(x, y, w, h, sel ? 250 : 200);
		if (sel)
			draw_glow(x + 6, y + 6, w - 12, h - 12, now);
		const char *t = label(it);
		draw_text_shadow(x + (w - text_width(t, 2)) / 2, y + (h - 32) / 2, t, sel ? WHITE : GOLD, 2);
		return;
	}
	if (sel)
		draw_glow(x, y, w, h, now);
	const uint32_t fg = !on ? DIM : sel ? WHITE : PARCH;
	const int ty = y + (h - 32) / 2;
	if (it >= IT_P0 && it <= IT_P5) {
		const int p = it - IT_P0;
		draw_banner(x + 12, y + 5, p, o->type[p] == PT_CPU);
		draw_text_shadow(x + 52, ty, player_colour_name[p], fg, 2);
		if (!on) {
			draw_text_shadow(x + w - 190, ty, "-", DIM, 2);
			return;
		}
	} else {
		draw_text_shadow(x + 14, ty, label(it), fg, 2);
	}
	/* the value between two arrows, in a 200-pixel box on the right */
	char v[24];
	value(o, it, v, sizeof(v));
	const int vx = x + w - 214;
	draw_text_shadow(vx, ty, "\x11", sel ? GOLD : DIM, 2);
	draw_text_shadow(vx + 184, ty, "\x10", sel ? GOLD : DIM, 2);
	if (it == IT_VOL) {
		/* a small level bar instead of only the number */
		const int bx = vx + 24, bw = 80;
		draw_text_shadow(bx + bw + 8, ty, v, fg, 2);
		for (int i = 0; i < 10; i++) {
			const int bh = 6 + i * 2;
			const uint32_t c = i < o->volume / 10 ? GOLD : P4DOS_RGB(70, 55, 35);
			draw_fill(bx + i * 8, y + h - 8 - bh, 6, bh, c);
		}
	} else {
		draw_text_shadow(vx + 16 + (168 - text_width(v, 2)) / 2, ty, v, fg, 2);
	}
}

/* the order the arrows go through */
static int order(const options_t *o, int *list)
{
	int n = 0;
	for (int it = 0; it < IT_N; it++)
		if (active(o, it))
			list[n++] = it;
	return n;
}

static int hit(const options_t *o, int mx, int my)
{
	for (int it = 0; it < IT_N; it++) {
		int x, y, w, h;
		item_rect(it, &x, &y, &w, &h);
		if (active(o, it) && mx >= x && mx < x + w && my >= y && my < y + h)
			return it;
	}
	return -1;
}

/* an item into the still picture: the backdrop back under it (the frame's corner diamonds
 * reach 6 pixels out), then the item unless it is the selected one, drawn every frame */
static void base_item(const options_t *o, int it, int sel)
{
	int x, y, w, h;
	item_rect(it, &x, &y, &w, &h);
	draw_base_restore(x - 6, y - 6, w + 12, h + 12);
	if (it != sel) {
		draw_target_base(1);
		draw_item(o, it, 0, 0);
		draw_target_base(0);
	}
}

static void base_hint(const options_t *o, int sel)
{
	draw_base_restore(0, 684, SW, 26);
	draw_target_base(1);
	const char *t = hint(o, sel);
	draw_text_shadow((SW - text_width(t, 1)) / 2, 690, t, PARCH, 1);
	draw_target_base(0);
}

int menu_run(options_t *o)
{
	int sel = IT_START, list[IT_N], drawn_sel = -1;
	options_t drawn;
	memset(&drawn, 0, sizeof(drawn));
	API->mouse_mode(P4DOS_MOUSE_BUTTONS | P4DOS_MOUSE_PIXEL);
	draw_menu_enter();
	for (;;) {
		const uint32_t now = API->time_ms();
		while (API->con_kbhit()) {
			const int k = API->con_getkey();
			const int n = order(o, list);
			int pos = 0;
			while (pos < n && list[pos] != sel)
				pos++;
			if (k == P4DOS_KEY_MOUSE) {
				p4dos_mouse_t m = { .size = sizeof(m) };
				API->mouse_event(&m);
				const int it = hit(o, m.x, m.y);
				if (it < 0)
					continue;
				if (it != sel && (m.type == P4DOS_MOUSE_EV_MOVE || m.type == P4DOS_MOUSE_EV_DOWN)) {
					sel = it;
					sfx_play(SFX_MOVE);
				}
				if (m.type == P4DOS_MOUSE_EV_DOWN) {
					if (it == IT_START) {
						sfx_play(SFX_SELECT);
						return MENU_START;
					}
					if (it == IT_QUIT) {
						sfx_play(SFX_BACK);
						return MENU_QUIT;
					}
					int x, y, w, h;
					item_rect(it, &x, &y, &w, &h);
					/* the left half of the value box goes back, the rest forward */
					const int dir = m.button == P4DOS_MOUSE_RIGHT ? -1 :
					                (m.x >= x + w - 214 && m.x < x + w - 114) ? -1 : 1;
					if (change(o, it, dir))
						sfx_play(SFX_CHANGE);
				} else if (m.type == P4DOS_MOUSE_EV_WHEEL && it != IT_START && it != IT_QUIT) {
					if (change(o, it, m.wheel > 0 ? 1 : -1))
						sfx_play(SFX_CHANGE);
				}
				continue;
			}
			if (k == P4DOS_KEY_ESC) {
				sfx_play(SFX_BACK);
				return MENU_QUIT;
			}
			if (k == 'm' || k == 'M') {
				change(o, IT_MUSIC, 1);
			} else if (k == P4DOS_KEY_UP || k == P4DOS_KEY_SHIFT_TAB) {
				if (sel == IT_QUIT)
					pos--;
				sel = list[(pos + n - 1) % n];
				sfx_play(SFX_MOVE);
			} else if (k == P4DOS_KEY_DOWN || k == P4DOS_KEY_TAB) {
				sel = list[(pos + 1) % n];
				sfx_play(SFX_MOVE);
			} else if (k == P4DOS_KEY_LEFT || k == P4DOS_KEY_RIGHT) {
				const int dir = k == P4DOS_KEY_LEFT ? -1 : 1;
				if (sel == IT_START || sel == IT_QUIT) {
					sel = sel == IT_START ? IT_QUIT : IT_START;
					sfx_play(SFX_MOVE);
				} else if (change(o, sel, dir)) {
					sfx_play(SFX_CHANGE);
				}
			} else if (k == P4DOS_KEY_ENTER || k == ' ') {
				if (sel == IT_START) {
					sfx_play(SFX_SELECT);
					return MENU_START;
				}
				if (sel == IT_QUIT) {
					sfx_play(SFX_BACK);
					return MENU_QUIT;
				}
				if (change(o, sel, 1))
					sfx_play(SFX_CHANGE);
			}
			/* fewer players: the selection may now be on a row that is gone */
			if (!active(o, sel))
				sel = IT_P0 + o->players - 1;
		}

		/* the still picture: the items that changed (all of them when an option changed,
		 * the old and new selection when only that moved) */
		if (memcmp(&drawn, o, sizeof(drawn)) || drawn_sel < 0) {
			for (int it = 0; it < IT_N; it++)
				base_item(o, it, sel);
			base_hint(o, sel);
		} else if (drawn_sel != sel) {
			base_item(o, drawn_sel, sel);
			base_item(o, sel, sel);
			base_hint(o, sel);
		}
		drawn = *o;
		drawn_sel = sel;

		/* the moving parts on the screen */
		draw_begin_frame();
		draw_markers(now, o->players);
		draw_item(o, sel, 1, now);
		int x, y, w, h;
		item_rect(sel, &x, &y, &w, &h);
		draw_damage(x - 6, y - 6, w + 12, h + 12);
		p4dos_mouse_t m = { .size = sizeof(m) };
		if (API->mouse_get(&m) && m.present)
			draw_pointer(m.x, m.y);
		draw_end_frame();
	}
}
