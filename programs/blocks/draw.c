/* BLOCKS - drawing: a 640x360 RGB565 screen surface the PPA scales 2x to 1280x720.
 * Shows gfx_open/gfx_present, off-screen surfaces and gfx_blit (background, tiles),
 * gfx_fill/gfx_rect/gfx_line/gfx_circle, gfx_text and the hardware blend (gfx_blend). */
#include <stdio.h>
#include <string.h>
#include "blocks.h"

static p4dos_surface_t *scr, *bg, *tile[9], *shade;

static const uint8_t colours[8][3] = {
	{ 0, 0, 0 },
	{ 40, 200, 220 }, { 250, 205, 60 }, { 175, 90, 235 }, { 90, 215, 100 },
	{ 235, 75, 85 }, { 70, 120, 245 }, { 250, 145, 50 },
};

static uint32_t rgb_scaled(const uint8_t *c, int pct)
{
	int r = c[0] * pct / 100, g = c[1] * pct / 100, b = c[2] * pct / 100;
	return P4DOS_RGB(r > 255 ? 255 : r, g > 255 ? 255 : g, b > 255 ? 255 : b);
}

/* a bevelled block: light top-left, dark bottom-right, a shine in the corner */
static p4dos_surface_t *make_tile(const uint8_t *c)
{
	p4dos_surface_t *t = API->gfx_new(CELL, CELL, P4DOS_PIX_RGB565);
	if (!t)
		return NULL;
	API->gfx_fill(t, 0, 0, CELL, CELL, rgb_scaled(c, 45));
	API->gfx_fill(t, 1, 1, CELL - 2, CELL - 2, rgb_scaled(c, 100));
	API->gfx_line(t, 1, 1, CELL - 2, 1, rgb_scaled(c, 150));
	API->gfx_line(t, 1, 2, CELL - 3, 2, rgb_scaled(c, 125));
	API->gfx_line(t, 1, 1, 1, CELL - 2, rgb_scaled(c, 140));
	API->gfx_line(t, 1, CELL - 2, CELL - 2, CELL - 2, rgb_scaled(c, 60));
	API->gfx_line(t, CELL - 2, 1, CELL - 2, CELL - 2, rgb_scaled(c, 70));
	API->gfx_fill(t, 4, 4, CELL - 8, CELL - 8, rgb_scaled(c, 85));
	API->gfx_fill(t, 4, 4, 3, 2, rgb_scaled(c, 170));
	return t;
}

/* sky gradient with faint stars, drawn once and copied every frame */
static void make_background(void)
{
	for (int y = 0; y < SH; y++) {
		const int r = 10 + y * 30 / SH, g = 8 + y * 10 / SH, b = 40 + y * 50 / SH;
		API->gfx_fill(bg, 0, y, SW, 1, P4DOS_RGB(r, g, b));
	}
	uint32_t s = 12345;
	for (int i = 0; i < 160; i++) {
		s = s * 1103515245u + 12345u;
		const int x = (s >> 8) % SW;
		s = s * 1103515245u + 12345u;
		const int y = (s >> 8) % SH;
		const int v = 90 + (s >> 4) % 120;
		API->gfx_pixel(bg, x, y, P4DOS_RGB(v, v, v + 30 > 255 ? 255 : v + 30));
	}
	/* the well and its frame */
	API->gfx_fill(bg, WELL_X - 4, WELL_Y - 4, BW * CELL + 8, BVIS * CELL + 8, P4DOS_RGB(120, 130, 170));
	API->gfx_fill(bg, WELL_X - 2, WELL_Y - 2, BW * CELL + 4, BVIS * CELL + 4, P4DOS_RGB(40, 44, 70));
	API->gfx_fill(bg, WELL_X, WELL_Y, BW * CELL, BVIS * CELL, P4DOS_RGB(8, 8, 20));
	for (int x = 1; x < BW; x++)
		API->gfx_line(bg, WELL_X + x * CELL, WELL_Y, WELL_X + x * CELL, WELL_Y + BVIS * CELL - 1, P4DOS_RGB(18, 18, 36));
	for (int y = 1; y < BVIS; y++)
		API->gfx_line(bg, WELL_X, WELL_Y + y * CELL, WELL_X + BW * CELL - 1, WELL_Y + y * CELL, P4DOS_RGB(18, 18, 36));
	/* side panels */
	API->gfx_rect(bg, 112, 60, 112, 72, P4DOS_RGB(90, 100, 150));
	API->gfx_rect(bg, 416, 20, 112, 160, P4DOS_RGB(90, 100, 150));
	API->gfx_text(bg, 120, 64, "HOLD", P4DOS_RGB(170, 180, 230), 0, P4DOS_FONT_8x8);
	API->gfx_text(bg, 424, 24, "NEXT", P4DOS_RGB(170, 180, 230), 0, P4DOS_FONT_8x8);
	API->gfx_text(bg, 112, 20, "BLOCKS", P4DOS_RGB(250, 205, 60), 0, P4DOS_FONT_8x16 | P4DOS_TEXT_SCALE(2));
	static const char *help[] = {
		"Left/Right move", "Up, X   turn", "Z       turn back", "Down    drop", "Space   hard drop",
		"C       hold", "P       pause", "M       music", "Esc     quit",
	};
	for (int i = 0; i < 9; i++)
		API->gfx_text(bg, 416, 200 + i * 14, help[i], P4DOS_RGB(130, 140, 180), 0, P4DOS_FONT_8x12);
}

int draw_init(void)
{
	scr = API->gfx_open(SW, SH, P4DOS_PIX_RGB565, 0);
	if (!scr)
		return -1;
	bg = API->gfx_new(SW, SH, P4DOS_PIX_RGB565);
	shade = API->gfx_new(256, 96, P4DOS_PIX_ARGB8888);
	if (!bg || !shade)
		return -1;
	static const uint8_t white[3] = { 230, 230, 240 };
	for (int i = 1; i <= 7; i++)
		if (!(tile[i] = make_tile(colours[i])))
			return -1;
	if (!(tile[8] = make_tile(white)))
		return -1;
	API->gfx_fill(shade, 0, 0, 256, 96, P4DOS_RGBA(0, 0, 0, 255));
	API->gfx_rect(shade, 0, 0, 256, 96, P4DOS_RGBA(150, 160, 220, 255));
	make_background();
	return 0;
}

void draw_done(void)
{
	API->gfx_close();
}

/* ---------------- sparks ---------------- */

#define NSPARK 160
static struct { float x, y, vx, vy; int life, c; } spark[NSPARK];
static uint32_t spark_seed = 99;

static int srnd(int n)
{
	spark_seed = spark_seed * 1103515245u + 12345u;
	return (int)((spark_seed >> 8) % (uint32_t)n);
}

void draw_burst(int row)
{
	const int y = WELL_Y + (row - (BH - BVIS)) * CELL + CELL / 2;
	for (int n = 0, i = 0; i < NSPARK && n < 30; i++) {
		if (spark[i].life > 0)
			continue;
		spark[i].x = (float)(WELL_X + srnd(BW * CELL));
		spark[i].y = (float)y;
		spark[i].vx = (float)(srnd(200) - 100) / 40.0f;
		spark[i].vy = (float)(-srnd(160)) / 40.0f;
		spark[i].life = 30 + srnd(30);
		spark[i].c = 1 + srnd(7);
		n++;
	}
}

static void sparks(void)
{
	for (int i = 0; i < NSPARK; i++) {
		if (spark[i].life <= 0)
			continue;
		spark[i].x += spark[i].vx;
		spark[i].y += spark[i].vy;
		spark[i].vy += 0.12f;
		spark[i].life--;
		const int pct = spark[i].life > 30 ? 150 : 50 + spark[i].life * 3;
		const int sz = spark[i].life > 20 ? 2 : 1;
		API->gfx_fill(scr, (int)spark[i].x, (int)spark[i].y, sz, sz, rgb_scaled(colours[spark[i].c], pct));
	}
}

/* ---------------- the frame ---------------- */

static void cell_at(int x, int y, int t)
{
	API->gfx_blit(scr, x, y, tile[t], 0, 0, CELL, CELL, 0, 0);
}

/* a piece in a panel, centred in a 96x48 box at (x, y) */
static void mini_piece(int type, int x, int y, int dim)
{
	int minc = 4, maxc = -1, minr = 4, maxr = -1;
	for (int r = 0; r < 4; r++)
		for (int c = 0; c < 4; c++)
			if (shapes[type][0][r] & (8 >> c)) {
				if (c < minc) minc = c;
				if (c > maxc) maxc = c;
				if (r < minr) minr = r;
				if (r > maxr) maxr = r;
			}
	const int w = (maxc - minc + 1) * CELL, h = (maxr - minr + 1) * CELL;
	const int ox = x + (96 - w) / 2 - minc * CELL, oy = y + (48 - h) / 2 - minr * CELL;
	for (int r = 0; r < 4; r++)
		for (int c = 0; c < 4; c++)
			if (shapes[type][0][r] & (8 >> c)) {
				if (dim)
					API->gfx_fill(scr, ox + c * CELL, oy + r * CELL, CELL - 1, CELL - 1, P4DOS_RGB(70, 70, 80));
				else
					cell_at(ox + c * CELL, oy + r * CELL, type + 1);
			}
}

static void overlay(const char *title, const char *line)
{
	const int x = WELL_X + BW * CELL / 2 - 128, y = 130;
	API->gfx_blend(scr, x, y, shade, 0, 0, 256, 96, 200);
	const uint32_t f = P4DOS_FONT_8x16 | P4DOS_TEXT_SCALE(2);
	const int tw = (int)strlen(title) * 16;
	API->gfx_text(scr, x + (256 - tw) / 2, y + 16, title, P4DOS_RGB(250, 205, 60), 0, f);
	const int lw = (int)strlen(line) * 8;
	API->gfx_text(scr, x + (256 - lw) / 2, y + 62, line, P4DOS_RGB(210, 215, 240), 0, P4DOS_FONT_8x16);
}

void draw_frame(const game_t *g, uint32_t now)
{
	API->gfx_blit(scr, 0, 0, bg, 0, 0, SW, SH, 0, 0);

	/* the well */
	const int flash = g->state == ST_CLEAR && ((now - g->clear_t) / 60) % 2 == 0;
	for (int y = BH - BVIS; y < BH; y++) {
		int clearing = 0;
		for (int i = 0; i < g->clear_n; i++)
			clearing |= g->clear_rows[i] == y;
		for (int x = 0; x < BW; x++) {
			const int t = g->cell[y][x];
			if (!t)
				continue;
			const int px = WELL_X + x * CELL, py = WELL_Y + (y - (BH - BVIS)) * CELL;
			cell_at(px, py, clearing && flash ? 8 : t);
		}
	}

	/* the ghost and the falling piece */
	if (g->state == ST_PLAY || g->state == ST_PAUSE) {
		const int gy = game_ghost_y(g);
		const uint8_t *c = colours[g->cur.type + 1];
		for (int r = 0; r < 4; r++)
			for (int col = 0; col < 4; col++) {
				if (!(shapes[g->cur.type][g->cur.rot][r] & (8 >> col)))
					continue;
				const int px = WELL_X + (g->cur.x + col) * CELL;
				const int gpy = WELL_Y + (gy + r - (BH - BVIS)) * CELL;
				if (gy + r >= BH - BVIS) {
					API->gfx_rect(scr, px + 1, gpy + 1, CELL - 2, CELL - 2, rgb_scaled(c, 70));
					API->gfx_rect(scr, px + 2, gpy + 2, CELL - 4, CELL - 4, rgb_scaled(c, 35));
				}
				const int y = g->cur.y + r;
				if (y >= BH - BVIS)
					cell_at(px, WELL_Y + (y - (BH - BVIS)) * CELL, g->cur.type + 1);
			}
	}

	/* panels */
	if (g->hold >= 0)
		mini_piece(g->hold, 120, 76, g->hold_used);
	for (int i = 0; i < 3; i++)
		mini_piece(g->next[i], 424, 36 + i * 46, 0);

	char t[32];
	const uint32_t lab = P4DOS_RGB(170, 180, 230), val = P4DOS_RGB(255, 255, 255);
	const uint32_t big = P4DOS_FONT_8x16, f8 = P4DOS_FONT_8x8;
	API->gfx_text(scr, 112, 150, "SCORE", lab, 0, f8);
	snprintf(t, sizeof(t), "%d", g->score);
	API->gfx_text(scr, 112, 162, t, val, 0, big | P4DOS_TEXT_SCALE(2));
	API->gfx_text(scr, 112, 200, "LINES", lab, 0, f8);
	snprintf(t, sizeof(t), "%d", g->lines);
	API->gfx_text(scr, 112, 212, t, val, 0, big);
	API->gfx_text(scr, 112, 238, "LEVEL", lab, 0, f8);
	snprintf(t, sizeof(t), "%d", g->level);
	API->gfx_text(scr, 112, 250, t, val, 0, big);
	API->gfx_text(scr, 112, 276, "BEST", lab, 0, f8);
	snprintf(t, sizeof(t), "%d", g->best > g->score ? g->best : g->score);
	API->gfx_text(scr, 112, 288, t, P4DOS_RGB(250, 205, 60), 0, big);
	API->gfx_text(scr, 112, 320, sound_music_on() ? "music on" : "music off", P4DOS_RGB(110, 120, 160), 0, f8);

	/* the level meter: a ring that fills with the lines of this level */
	const int done = g->lines % 10;
	API->gfx_circle(scr, 196, 252, 13, P4DOS_RGB(50, 55, 90), 1);
	for (int i = 0; i < 10; i++) {
		static const int8_t dx[10] = { 0, 6, 10, 10, 6, 0, -6, -10, -10, -6 };
		static const int8_t dy[10] = { -10, -8, -3, 3, 8, 10, 8, 3, -3, -8 };
		API->gfx_circle(scr, 196 + dx[i], 252 + dy[i], 2, i < done ? P4DOS_RGB(250, 205, 60) : P4DOS_RGB(80, 85, 120), 1);
	}

	sparks();

	if (g->state == ST_PAUSE)
		overlay("PAUSE", "P to continue");
	else if (g->state == ST_OVER)
		overlay("GAME OVER", "Enter: again   Esc: quit");

	API->gfx_present();
}

void draw_message(const char *msg)
{
	API->gfx_blit(scr, 0, 0, bg, 0, 0, SW, SH, 0, 0);
	const int w = (int)strlen(msg) * 8;
	API->gfx_text(scr, WELL_X + (BW * CELL - w) / 2, 170, msg, P4DOS_RGB(220, 225, 245), 0, P4DOS_FONT_8x16);
	API->gfx_present();
}
