/* BLOCKS - the rules: well, pieces, gravity, lock delay, line clears, score. */
#include <string.h>
#include "blocks.h"

uint8_t shapes[7][4][4];

/* the seven pieces in their spawn rotation, and the size of the box they turn in */
static const char *base[7] = {
	"....XXXX........",   /* I */
	"XX..XX..........",   /* O */
	".X..XXX.........",   /* T */
	".XX.XX..........",   /* S */
	"XX...XX.........",   /* Z */
	"X...XXX.........",   /* J */
	"..X.XXX.........",   /* L */
};
static const int box[7] = { 4, 2, 3, 3, 3, 3, 3 };

static void make_shapes(void)
{
	for (int t = 0; t < 7; t++) {
		const int n = box[t];
		uint8_t m[4][4];
		for (int r = 0; r < 4; r++)
			for (int c = 0; c < 4; c++)
				m[r][c] = base[t][r * 4 + c] == 'X';
		for (int rot = 0; rot < 4; rot++) {
			for (int r = 0; r < 4; r++) {
				uint8_t bits = 0;
				for (int c = 0; c < 4; c++)
					if (m[r][c])
						bits |= 8 >> c;
				shapes[t][rot][r] = bits;
			}
			/* turn clockwise inside the n x n box */
			uint8_t t2[4][4] = { { 0 } };
			for (int r = 0; r < n; r++)
				for (int c = 0; c < n; c++)
					t2[c][n - 1 - r] = m[r][c];
			memcpy(m, t2, sizeof(m));
		}
	}
}

static uint32_t rnd(game_t *g)
{
	uint32_t x = g->seed;
	x ^= x << 13;
	x ^= x >> 17;
	x ^= x << 5;
	return g->seed = x;
}

/* a shuffled bag of the seven pieces: no long droughts */
static int bag_take(game_t *g)
{
	if (g->bag_n == 0) {
		for (int i = 0; i < 7; i++)
			g->bag[i] = i;
		for (int i = 6; i > 0; i--) {
			const int j = rnd(g) % (i + 1);
			const int t = g->bag[i];
			g->bag[i] = g->bag[j];
			g->bag[j] = t;
		}
		g->bag_n = 7;
	}
	return g->bag[--g->bag_n];
}

int game_fits(const game_t *g, int type, int rot, int x, int y)
{
	for (int r = 0; r < 4; r++) {
		const uint8_t bits = shapes[type][rot & 3][r];
		for (int c = 0; c < 4; c++) {
			if (!(bits & (8 >> c)))
				continue;
			const int bx = x + c, by = y + r;
			if (bx < 0 || bx >= BW || by >= BH)
				return 0;
			if (by >= 0 && g->cell[by][bx])
				return 0;
		}
	}
	return 1;
}

uint32_t game_fall_interval(const game_t *g)
{
	static const uint16_t ms[] = { 800, 700, 610, 530, 460, 390, 330, 270, 220, 180,
	                               150, 125, 105, 90, 75, 62, 52, 44, 37, 30 };
	const int l = g->level - 1;
	return ms[l < 0 ? 0 : l > 19 ? 19 : l];
}

static int spawn(game_t *g, int type)
{
	g->cur.type = type;
	g->cur.rot = 0;
	g->cur.x = 3;
	g->cur.y = type == 0 ? 0 : 1;   /* the top rows are hidden */
	g->lock_ms = 0;
	g->lock_moves = 0;
	g->fall_ms = API->time_ms() + game_fall_interval(g);
	return game_fits(g, g->cur.type, 0, g->cur.x, g->cur.y);
}

static int spawn_next(game_t *g)
{
	const int t = g->next[0];
	g->next[0] = g->next[1];
	g->next[1] = g->next[2];
	g->next[2] = bag_take(g);
	g->hold_used = 0;
	return spawn(g, t);
}

void game_new(game_t *g)
{
	static int made;
	if (!made) {
		make_shapes();
		made = 1;
	}
	const int best = g->best;
	uint32_t seed = (uint32_t)API->time_us() * 2654435761u;
	memset(g, 0, sizeof(*g));
	g->best = best;
	g->seed = seed ? seed : 1;
	g->level = 1;
	g->hold = -1;
	for (int i = 0; i < 3; i++)
		g->next[i] = bag_take(g);
	spawn_next(g);
	g->state = ST_PLAY;
}

static int on_floor(const game_t *g)
{
	return !game_fits(g, g->cur.type, g->cur.rot, g->cur.x, g->cur.y + 1);
}

/* a move on the floor gives the player more time, a few times */
static void moved(game_t *g)
{
	if (g->lock_ms && g->lock_moves < 15) {
		g->lock_ms = API->time_ms() + 500;
		g->lock_moves++;
	}
	if (!on_floor(g))
		g->lock_ms = 0;
}

int game_move(game_t *g, int dx)
{
	if (!game_fits(g, g->cur.type, g->cur.rot, g->cur.x + dx, g->cur.y))
		return 0;
	g->cur.x += dx;
	moved(g);
	return 1;
}

int game_rotate(game_t *g, int dir)
{
	const int rot = (g->cur.rot + dir) & 3;
	/* simple wall kicks: in place, sideways, up */
	static const int kick[][2] = { { 0, 0 }, { -1, 0 }, { 1, 0 }, { -2, 0 }, { 2, 0 }, { 0, -1 }, { -1, -1 }, { 1, -1 } };
	for (unsigned i = 0; i < sizeof(kick) / sizeof(kick[0]); i++) {
		const int x = g->cur.x + kick[i][0], y = g->cur.y + kick[i][1];
		if (game_fits(g, g->cur.type, rot, x, y)) {
			g->cur.rot = rot;
			g->cur.x = x;
			g->cur.y = y;
			moved(g);
			return 1;
		}
	}
	return 0;
}

int game_soft_drop(game_t *g)
{
	if (on_floor(g))
		return 0;
	g->cur.y++;
	g->score += 1;
	g->fall_ms = API->time_ms() + game_fall_interval(g);
	return 1;
}

int game_ghost_y(const game_t *g)
{
	int y = g->cur.y;
	while (game_fits(g, g->cur.type, g->cur.rot, g->cur.x, y + 1))
		y++;
	return y;
}

int game_hard_drop(game_t *g)
{
	const int y = game_ghost_y(g);
	const int n = y - g->cur.y;
	g->cur.y = y;
	g->score += 2 * n;
	g->lock_ms = 1;   /* lock at the next tick */
	return n;
}

int game_hold(game_t *g)
{
	if (g->hold_used)
		return 0;
	const int t = g->cur.type;
	if (g->hold < 0) {
		g->hold = t;
		spawn_next(g);
	} else {
		const int h = g->hold;
		g->hold = t;
		spawn(g, h);
	}
	g->hold_used = 1;
	return 1;
}

/* the piece becomes part of the well; full rows start the clear flash */
static int lock(game_t *g, uint32_t now)
{
	int ev = EV_LOCK;
	for (int r = 0; r < 4; r++)
		for (int c = 0; c < 4; c++)
			if (shapes[g->cur.type][g->cur.rot][r] & (8 >> c)) {
				const int y = g->cur.y + r;
				if (y >= 0 && y < BH)
					g->cell[y][g->cur.x + c] = (uint8_t)(g->cur.type + 1);
			}
	g->clear_n = 0;
	for (int y = 0; y < BH; y++) {
		int full = 1;
		for (int x = 0; x < BW && full; x++)
			full = g->cell[y][x] != 0;
		if (full && g->clear_n < 4)
			g->clear_rows[g->clear_n++] = y;
	}
	if (g->clear_n) {
		g->state = ST_CLEAR;
		g->clear_t = now;
		return ev | EV_CLEAR;
	}
	g->combo = 0;
	if (!spawn_next(g)) {
		g->state = ST_OVER;
		ev |= EV_OVER;
	}
	return ev;
}

void game_finish_clear(game_t *g)
{
	static const int points[5] = { 0, 100, 300, 500, 800 };
	for (int i = 0; i < g->clear_n; i++) {
		const int row = g->clear_rows[i];
		memmove(&g->cell[1][0], &g->cell[0][0], (size_t)row * BW);
		memset(&g->cell[0][0], 0, BW);
	}
	g->score += points[g->clear_n] * g->level + 50 * g->combo * g->level;
	g->combo++;
	g->lines += g->clear_n;
	g->clear_n = 0;
	g->state = ST_PLAY;
	if (!spawn_next(g))
		g->state = ST_OVER;
}

int game_tick(game_t *g, uint32_t now)
{
	int ev = 0;
	if (g->state == ST_CLEAR) {
		if (now - g->clear_t >= 300) {
			const int lvl = g->level;
			game_finish_clear(g);
			g->level = 1 + g->lines / 10;
			if (g->level > lvl)
				ev |= EV_LEVEL;
			if (g->state == ST_OVER)
				ev |= EV_OVER;
		}
		return ev;
	}
	if (g->state != ST_PLAY)
		return 0;
	if (g->lock_ms == 1)   /* hard drop */
		return lock(g, now);
	if (on_floor(g)) {
		if (!g->lock_ms)
			g->lock_ms = now + 500;
		else if ((int32_t)(now - g->lock_ms) >= 0)
			return lock(g, now);
	} else if ((int32_t)(now - g->fall_ms) >= 0) {
		g->cur.y++;
		g->fall_ms = now + game_fall_interval(g);
	}
	return ev;
}
