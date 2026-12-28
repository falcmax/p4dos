/* P4-5 POLYSYNTH - the panel: text mode 160x45, ten sections in two rows of boxes.
 *
 * Only what changes is drawn again (a parameter, the title, the keys, the meters), so
 * the main loop keeps the audio stream fed.
 *
 * Arrows choose a parameter, + - change it by 1, [ ] by 10, 0-9 set it to 0-100 %,
 * Enter or Space flips a switch; the mouse selects (click on a bar sets the value, the
 * wheel turns it). PgUp/PgDn change program, F2 stores it, F3 renames it, F5 init, F6
 * factory sound, Tab the PC keyboard as a piano (Z-M and Q-P rows, Left/Right octave).
 */
#include <stdio.h>
#include <string.h>
#include "synth.h"

#define BOX_W   32
#define ROW0_Y  3
#define ROW1_Y  14
#define HELP_Y  25
#define METER_Y 27
#define KEYS_Y  30
#define LOW     36              /* keys drawn: C2..C7 */
#define NKEYS   61

/* colours: background << 4 | foreground */
#define C_TITLE  0x1F
#define C_BOX    0x03
#define C_SEC    0x0E
#define C_LABEL  0x07
#define C_SEL    0x70
#define C_BAR    0x0C
#define C_BAR0   0x08
#define C_VALUE  0x0F
#define C_ON     0x0C
#define C_OFF    0x08
#define C_HELP   0x0B
#define C_DIM    0x08

static int sec_list[NSECTION][10], sec_n[NSECTION];
static int cur_sec = S_OSCA, cur_idx;
static int play, octave = 4;          /* play mode: the PC keyboard's lower row starts at C<octave> */
static int renaming, ren_len;
static char ren_buf[16];
static char midi_name[64] = "none";
static int old_mode = -1;

static void put(int x, int y, uint8_t attr, const char *s)
{
	A->con_gotoxy(x, y);
	A->con_setattr(attr);
	A->con_write(s, strlen(s));
}

static void putn(int x, int y, uint8_t attr, const char *s, int w)   /* padded or cut to w */
{
	char b[200];
	if (w > (int)sizeof b - 1) w = sizeof b - 1;
	int n = (int)strlen(s);
	if (n > w) n = w;
	memcpy(b, s, n);
	memset(b + n, ' ', w - n);
	b[w] = 0;
	put(x, y, attr, b);
}

static int sec_x(int s) { return (s % 5) * BOX_W; }
static int sec_y(int s) { return s < 5 ? ROW0_Y : ROW1_Y; }

static void box(int s)
{
	const int x = sec_x(s), y = sec_y(s), h = 10;
	char line[BOX_W + 1];
	/* top border with the name */
	memset(line, 0xC4, BOX_W);
	line[0] = (char)0xDA;
	line[BOX_W - 1] = (char)0xBF;
	line[BOX_W] = 0;
	put(x, y, C_BOX, line);
	char t[40];
	snprintf(t, sizeof t, " %s ", g_section_name[s]);
	put(x + 2, y, C_SEC, t);
	for (int r = 1; r < h - 1; r++) {
		put(x, y + r, C_BOX, "\xB3");
		put(x + BOX_W - 1, y + r, C_BOX, "\xB3");
	}
	memset(line, 0xC4, BOX_W);
	line[0] = (char)0xC0;
	line[BOX_W - 1] = (char)0xD9;
	put(x, y + h - 1, C_BOX, line);
}

void ui_draw_param(int id)
{
	const param_def_t *d = &g_param[id];
	const int s = d->section;
	int idx = 0;
	while (idx < sec_n[s] && sec_list[s][idx] != id)
		idx++;
	const int x = sec_x(s) + 2, y = sec_y(s) + 1 + idx;
	const int v = g_cur.v[id];
	const int sel = s == cur_sec && idx == cur_idx;
	putn(x, y, sel ? C_SEL : C_LABEL, d->label, 10);
	char val[24];
	patch_value_text(id, v, val, sizeof val);
	if (d->type == T_SWITCH) {
		put(x + 11, y, v ? C_ON : C_OFF, v ? "\xFE ON       " : "\xFA off      ");
		putn(x + 22, y, C_VALUE, "", 7);
		return;
	}
	if (d->type == T_CHOICE) {
		putn(x + 11, y, C_ON, val, 10);
		putn(x + 21, y, C_VALUE, "", 8);
		return;
	}
	/* a bar of 10 cells */
	char bar[11];
	const int range = d->max - d->min;
	const int fill = range ? ((v - d->min) * 10 + range / 2) / range : 0;
	memset(bar, 0xFE, fill);
	bar[fill] = 0;
	put(x + 11, y, C_BAR, bar);
	memset(bar, 0xFA, 10 - fill);
	bar[10 - fill] = 0;
	put(x + 11 + fill, y, C_BAR0, bar);
	char v8[32];
	snprintf(v8, sizeof v8, "%8s", val);
	putn(x + 21, y, C_VALUE, v8, 8);
}

static void draw_help(void)
{
	const int id = sec_list[cur_sec][cur_idx];
	char h[200];
	snprintf(h, sizeof h, " %s / %s: %s", g_section_name[cur_sec], g_param[id].label, g_param[id].help);
	putn(0, HELP_Y, C_HELP, h, 160);
}

void ui_draw_title(void)
{
	char t[200];
	if (renaming)
		snprintf(t, sizeof t, " P4-5 POLYSYNTH   Program %02d: %-15s_   (type the name, Enter keeps it, Esc cancels)",
		         g_prog + 1, ren_buf);
	else
		snprintf(t, sizeof t, " P4-5 POLYSYNTH   Program %02d: %-15s %s   %s", g_prog + 1, g_cur.name,
		         g_edited ? "(edited)" : "        ",
		         play ? "PLAY MODE: Z-M / Q-P are keys, Left/Right octave, Tab back to editing" : "");
	putn(0, 0, C_TITLE, t, 160);
}

void ui_draw_status(const char *msg)
{
	putn(0, METER_Y + 1, 0x0A, msg ? msg : "", 160);
}

void ui_set_midi_name(const char *name)
{
	snprintf(midi_name, sizeof midi_name, "%s", name);
}

void ui_meter(int cpu, unsigned long gaps, float peak, int busy)
{
	char lv[11];
	int n = (int)(peak * 10.0f + 0.5f);
	if (n > 10) n = 10;
	memset(lv, 0xFE, n);
	memset(lv + n, 0xFA, 10 - n);
	lv[10] = 0;
	char t[200];
	snprintf(t, sizeof t, " CPU %3d%%   gaps %-5lu   voices %d/%d   level ", cpu, gaps, busy, g_cur.v[P_VOICES]);
	put(0, METER_Y, C_LABEL, t);
	int x = (int)strlen(t);
	put(x, METER_Y, peak > 1.0f ? 0x0C : 0x0A, lv);
	x += 10;
	snprintf(t, sizeof t, "   MIDI: %s   octave (PC keys) C%d", midi_name, octave);
	putn(x, METER_Y, C_LABEL, t, 160 - x);
}

void ui_draw_keys(void)
{
	static const int black[12] = { 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0 };
	const uint8_t *held = engine_held_notes();
	const int x0 = (160 - NKEYS) / 2;
	char c[2] = { 0, 0 };
	for (int r = 0; r < 2; r++) {
		A->con_gotoxy(x0, KEYS_Y + r);
		for (int k = 0; k < NKEYS; k++) {
			const int n = LOW + k, b = black[n % 12];
			uint8_t at;
			if (r == 0 && b) {
				at = held[n] ? 0x4C : 0x08;
				c[0] = (char)0xDB;
			} else if (r == 0) {
				at = held[n] ? 0x4F : 0x70;
				c[0] = held[n] ? (char)0xDB : ' ';
			} else {
				at = held[n] && !b ? 0x4F : 0x70;
				c[0] = b ? (char)0xB3 : (held[n] ? (char)0xDB : ' ');
			}
			A->con_setattr(at);
			A->con_write(c, 1);
		}
	}
	char t[NKEYS + 1];
	memset(t, ' ', NKEYS);
	t[NKEYS] = 0;
	memcpy(t, "C2", 2);
	memcpy(t + 24, "C4", 2);
	memcpy(t + NKEYS - 2, "C7", 2);
	put(x0, KEYS_Y + 2, C_DIM, t);
}

void ui_draw_all(void)
{
	A->con_setattr(0x07);
	A->con_clear();
	ui_draw_title();
	for (int s = 0; s < NSECTION; s++) {
		box(s);
		for (int i = 0; i < sec_n[s]; i++)
			ui_draw_param(sec_list[s][i]);
	}
	draw_help();
	ui_draw_keys();
	put(0, 36, C_DIM, " Arrows choose   + - change   [ ] by 10   0-9 set 0-100%   Enter/Space switch   mouse: click, wheel");
	put(0, 37, C_DIM, " PgUp/PgDn program   F2 store   F3 rename   F5 init sound   F6 factory sound   Tab play on the PC keyboard   Esc quit");
	put(0, 39, C_DIM, " MIDI: notes and velocity, pitch bend, modulation wheel (CC 1), volume (CC 7), sustain (CC 64), program change,");
	put(0, 40, C_DIM, "       cutoff (CC 74), resonance (CC 71), filter env amount (CC 79), attack (CC 73), release (CC 72)");
}

void ui_init(void)
{
	for (int i = 0; i < NPARAM; i++) {
		const int s = g_param[i].section;
		sec_list[s][sec_n[s]++] = i;
	}
	old_mode = A->con_mode(-1);
	if (old_mode != P4DOS_MODE_160x45)
		A->con_mode(P4DOS_MODE_160x45);
	A->con_cursor(0);
	A->mouse_mode(P4DOS_MOUSE_BUTTONS | P4DOS_MOUSE_CURSOR);
	ui_draw_all();
}

void ui_done(void)
{
	A->mouse_mode(0);
	A->con_setattr(0x07);
	A->con_clear();
	if (old_mode >= 0 && old_mode != P4DOS_MODE_160x45)
		A->con_mode(old_mode);
	A->con_cursor(1);
}

int ui_play_mode(void)
{
	return play ? octave : -1;
}

static void select_param(int s, int idx)
{
	const int old = sec_list[cur_sec][cur_idx];
	if (idx >= sec_n[s]) idx = sec_n[s] - 1;
	if (idx < 0) idx = 0;
	cur_sec = s;
	cur_idx = idx;
	ui_draw_param(old);
	ui_draw_param(sec_list[cur_sec][cur_idx]);
	draw_help();
}

static void set_param(int id, int v)
{
	const param_def_t *d = &g_param[id];
	if (v < d->min) v = d->min;
	if (v > d->max) v = d->max;
	if (g_cur.v[id] == v)
		return;
	g_cur.v[id] = (int16_t)v;
	engine_params_changed();
	ui_draw_param(id);
	if (!g_edited) {
		g_edited = 1;
		ui_draw_title();
	}
}

static void change(int delta)
{
	const int id = sec_list[cur_sec][cur_idx];
	const param_def_t *d = &g_param[id];
	if (d->type != T_KNOB && (delta > 1 || delta < -1))
		delta = delta > 0 ? 1 : -1;
	set_param(id, g_cur.v[id] + delta);
}

/* used by MIDI control changes */
void ui_set_from_midi(int id, int cc_value)
{
	const param_def_t *d = &g_param[id];
	set_param(id, d->min + (d->max - d->min) * cc_value / 127);
}

static void program_changed(void)
{
	engine_all_off(0);
	ui_draw_title();
	for (int i = 0; i < NPARAM; i++)
		ui_draw_param(i);
}

void ui_program_changed(void)
{
	program_changed();
}

static int mouse(void)
{
	p4dos_mouse_t m = { .size = sizeof m };
	A->mouse_event(&m);
	/* which parameter is under the pointer */
	for (int s = 0; s < NSECTION; s++) {
		const int x = sec_x(s), y = sec_y(s);
		if (m.col < x + 1 || m.col >= x + BOX_W - 1 || m.row <= y || m.row > y + sec_n[s])
			continue;
		const int idx = m.row - y - 1, id = sec_list[s][idx];
		if (s != cur_sec || idx != cur_idx)
			select_param(s, idx);
		if (m.type == P4DOS_MOUSE_EV_WHEEL)
			change(m.wheel * ((m.mods & P4DOS_MOD_SHIFT) ? 10 : 1));
		else if (m.type == P4DOS_MOUSE_EV_DOWN && m.button == P4DOS_MOUSE_LEFT) {
			const param_def_t *d = &g_param[id];
			const int bx = m.col - (x + 2 + 11);
			if (d->type == T_SWITCH)
				set_param(id, !g_cur.v[id]);
			else if (d->type == T_CHOICE)
				set_param(id, g_cur.v[id] >= d->max ? d->min : g_cur.v[id] + 1);
			else if (bx >= 0 && bx < 10)
				set_param(id, d->min + ((d->max - d->min) * bx + 4) / 9);
		}
		return 0;
	}
	return 0;
}

int ui_key(int k)
{
	if (k == P4DOS_KEY_MOUSE)
		return mouse();
	if (renaming) {
		if (k == P4DOS_KEY_ENTER) {
			if (ren_len) {
				memset(g_cur.name, 0, sizeof g_cur.name);
				memcpy(g_cur.name, ren_buf, ren_len);
				g_edited = 1;
			}
			renaming = 0;
		} else if (k == P4DOS_KEY_ESC)
			renaming = 0;
		else if (k == P4DOS_KEY_BACKSPACE) {
			if (ren_len) ren_buf[--ren_len] = 0;
		} else if (k >= 32 && k < 127 && ren_len < 15) {
			ren_buf[ren_len++] = (char)k;
			ren_buf[ren_len] = 0;
		}
		ui_draw_title();
		return 0;
	}
	if (k == P4DOS_KEY_TAB) {
		play = !play;
		if (!play)
			engine_all_off(0);
		ui_draw_title();
		return 0;
	}
	if (k == P4DOS_KEY_PGUP || k == P4DOS_KEY_PGDN) {
		patch_select(g_prog + (k == P4DOS_KEY_PGDN ? 1 : -1));
		program_changed();
		return 0;
	}
	if (play) {
		/* the letters are notes (main.c reads kbd_state); only these keys do something */
		if (k == P4DOS_KEY_LEFT && octave > 1) octave--, engine_all_off(0);
		else if (k == P4DOS_KEY_RIGHT && octave < 7) octave++, engine_all_off(0);
		else if (k == P4DOS_KEY_ESC) { play = 0; engine_all_off(0); ui_draw_title(); }
		return 0;
	}
	switch (k) {
	case P4DOS_KEY_ESC:
		return 1;
	case P4DOS_KEY_UP:
		if (cur_idx > 0) select_param(cur_sec, cur_idx - 1);
		else if (cur_sec >= 5) select_param(cur_sec - 5, sec_n[cur_sec - 5] - 1);
		break;
	case P4DOS_KEY_DOWN:
		if (cur_idx < sec_n[cur_sec] - 1) select_param(cur_sec, cur_idx + 1);
		else if (cur_sec < 5) select_param(cur_sec + 5, 0);
		break;
	case P4DOS_KEY_LEFT:
		select_param(cur_sec % 5 ? cur_sec - 1 : cur_sec + 4, cur_idx);
		break;
	case P4DOS_KEY_RIGHT:
		select_param(cur_sec % 5 != 4 ? cur_sec + 1 : cur_sec - 4, cur_idx);
		break;
	case '+': case '=': change(1); break;
	case '-': case '_': change(-1); break;
	case ']': change(10); break;
	case '[': change(-10); break;
	case P4DOS_KEY_ENTER: case ' ': {
		const int id = sec_list[cur_sec][cur_idx];
		if (g_param[id].type == T_SWITCH)
			set_param(id, !g_cur.v[id]);
		else if (g_param[id].type == T_CHOICE)
			set_param(id, g_cur.v[id] >= g_param[id].max ? g_param[id].min : g_cur.v[id] + 1);
		break;
	}
	case P4DOS_KEY_F2: {
		main_flush_audio();
		patch_store();
		const int r = patch_save_bank(g_bank_path);
		char m[260];
		if (r)
			snprintf(m, sizeof m, " Could not write %s (%d)", g_bank_path, r);
		else
			snprintf(m, sizeof m, " Program %02d stored in %s", g_prog + 1, g_bank_path);
		ui_draw_status(m);
		ui_draw_title();
		break;
	}
	case P4DOS_KEY_F3:
		renaming = 1;
		snprintf(ren_buf, sizeof ren_buf, "%s", g_cur.name);
		ren_len = (int)strlen(ren_buf);
		ui_draw_title();
		break;
	case P4DOS_KEY_F5: {
		char name[16];
		snprintf(name, sizeof name, "%s", g_cur.name);
		patch_init_program(&g_cur, name);
		g_edited = 1;
		engine_params_changed();
		program_changed();
		ui_draw_status(" Init sound: one sawtooth, filter open (F2 stores it)");
		break;
	}
	case P4DOS_KEY_F6: {
		const int slot = g_prog;
		program_t keep[NPROG];
		memcpy(keep, g_bank, sizeof keep);
		patch_factory();
		g_cur = g_bank[slot];
		memcpy(g_bank, keep, sizeof keep);
		g_edited = 1;
		engine_params_changed();
		program_changed();
		ui_draw_status(" The factory sound of this slot (F2 stores it)");
		break;
	}
	default:
		if (k >= '0' && k <= '9') {
			const int id = sec_list[cur_sec][cur_idx];
			const param_def_t *d = &g_param[id];
			if (d->type == T_KNOB)
				set_param(id, d->min + (d->max - d->min) * (k - '0') / 9);
		}
		break;
	}
	return 0;
}
