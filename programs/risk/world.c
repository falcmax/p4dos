/* DOMINIUM - the world: 42 territories in 6 continents, who borders whom, and where they are
 * on the screen. RISK.TER (made by tools/mkterr.py from RISK.PNG) gives the territory of every
 * map pixel, used to click on territories and to tint them in their owner's colour, and the
 * point for each army token. Without it the tokens go to built-in places and a click picks the
 * nearest token. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dominium.h"

const char *const terr_name[NT] = {
	"Alaska", "North West Territory", "Greenland", "Alberta", "Ontario", "Quebec",
	"Western United States", "Eastern United States", "Central America",
	"Venezuela", "Peru", "Brazil", "Argentina",
	"Iceland", "Great Britain", "Scandinavia", "Northern Europe", "Western Europe",
	"Southern Europe", "Ukraine",
	"North Africa", "Egypt", "East Africa", "Congo", "South Africa", "Madagascar",
	"Ural", "Siberia", "Yakutsk", "Kamchatka", "Irkutsk", "Mongolia", "Japan",
	"Afghanistan", "China", "Middle East", "India", "Siam",
	"Indonesia", "New Guinea", "Western Australia", "Eastern Australia",
};

const int8_t terr_cont[NT] = {
	0, 0, 0, 0, 0, 0, 0, 0, 0,
	1, 1, 1, 1,
	2, 2, 2, 2, 2, 2, 2,
	3, 3, 3, 3, 3, 3,
	4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
	5, 5, 5, 5,
};

/* the neighbours of each territory, -1 at the end */
const int8_t terr_adj[NT][7] = {
	{ 1, 3, 29, -1 },                    /* Alaska */
	{ 0, 3, 4, 2, -1 },                  /* North West Territory */
	{ 1, 4, 5, 13, -1 },                 /* Greenland */
	{ 0, 1, 4, 6, -1 },                  /* Alberta */
	{ 1, 3, 6, 7, 5, 2, -1 },            /* Ontario */
	{ 4, 7, 2, -1 },                     /* Quebec */
	{ 3, 4, 7, 8, -1 },                  /* Western United States */
	{ 6, 4, 5, 8, -1 },                  /* Eastern United States */
	{ 6, 7, 9, -1 },                     /* Central America */
	{ 8, 10, 11, -1 },                   /* Venezuela */
	{ 9, 11, 12, -1 },                   /* Peru */
	{ 9, 10, 12, 20, -1 },               /* Brazil */
	{ 10, 11, -1 },                      /* Argentina */
	{ 2, 14, 15, -1 },                   /* Iceland */
	{ 13, 15, 16, 17, -1 },              /* Great Britain */
	{ 13, 14, 16, 19, -1 },              /* Scandinavia */
	{ 14, 15, 19, 18, 17, -1 },          /* Northern Europe */
	{ 14, 16, 18, 20, -1 },              /* Western Europe */
	{ 17, 16, 19, 35, 21, 20, -1 },      /* Southern Europe */
	{ 15, 16, 18, 26, 33, 35, -1 },      /* Ukraine */
	{ 11, 17, 18, 21, 22, 23, -1 },      /* North Africa */
	{ 20, 18, 35, 22, -1 },              /* Egypt */
	{ 21, 20, 23, 24, 25, 35, -1 },      /* East Africa */
	{ 20, 22, 24, -1 },                  /* Congo */
	{ 23, 22, 25, -1 },                  /* South Africa */
	{ 24, 22, -1 },                      /* Madagascar */
	{ 19, 27, 34, 33, -1 },              /* Ural */
	{ 26, 28, 30, 31, 34, -1 },          /* Siberia */
	{ 27, 29, 30, -1 },                  /* Yakutsk */
	{ 28, 30, 31, 32, 0, -1 },           /* Kamchatka */
	{ 27, 28, 29, 31, -1 },              /* Irkutsk */
	{ 30, 27, 29, 32, 34, -1 },          /* Mongolia */
	{ 29, 31, -1 },                      /* Japan */
	{ 19, 26, 34, 36, 35, -1 },          /* Afghanistan */
	{ 33, 26, 27, 31, 37, 36, -1 },      /* China */
	{ 19, 18, 21, 22, 36, 33, -1 },      /* Middle East */
	{ 35, 33, 34, 37, -1 },              /* India */
	{ 36, 34, 38, -1 },                  /* Siam */
	{ 37, 39, 40, -1 },                  /* Indonesia */
	{ 38, 40, 41, -1 },                  /* New Guinea */
	{ 38, 39, 41, -1 },                  /* Western Australia */
	{ 39, 40, -1 },                      /* Eastern Australia */
};

const char *const cont_name[NCONT] = {
	"North America", "South America", "Europe", "Africa", "Asia", "Australia",
};
const int8_t cont_bonus[NCONT] = { 5, 2, 5, 3, 7, 2 };
const int8_t cont_first[NCONT] = { 0, 9, 13, 20, 26, 38 };
const int8_t cont_size[NCONT] = { 9, 4, 7, 6, 12, 4 };

/* the token points on the 720x480 picture, used when RISK.TER is missing */
static const int16_t def_pos[NT][2] = {
	{ 26, 86 }, { 94, 58 }, { 240, 58 }, { 98, 123 }, { 140, 108 }, { 185, 136 }, { 107, 178 },
	{ 174, 172 }, { 111, 214 }, { 148, 284 }, { 157, 336 }, { 209, 332 }, { 175, 406 },
	{ 303, 99 }, { 296, 160 }, { 354, 105 }, { 334, 174 }, { 306, 233 }, { 341, 209 },
	{ 425, 132 }, { 331, 295 }, { 364, 275 }, { 429, 358 }, { 384, 351 }, { 377, 405 },
	{ 449, 425 }, { 495, 97 }, { 531, 55 }, { 580, 68 }, { 633, 73 }, { 568, 128 },
	{ 599, 148 }, { 658, 180 }, { 478, 189 }, { 571, 227 }, { 439, 256 }, { 523, 264 },
	{ 567, 260 }, { 595, 344 }, { 654, 324 }, { 624, 407 }, { 685, 428 },
};

int16_t tok_x[NT], tok_y[NT];
int16_t box_x0[NT], box_y0[NT], box_x1[NT], box_y1[NT];
uint8_t *terr_ids;                       /* MAP_W x MAP_H: territory + 1, 0 = none */

int world_adjacent(int a, int b)
{
	for (int i = 0; terr_adj[a][i] >= 0; i++)
		if (terr_adj[a][i] == b)
			return 1;
	return 0;
}

static void set_positions(const int16_t pos[NT][2])
{
	for (int t = 0; t < NT; t++) {
		tok_x[t] = (int16_t)(GMX + pos[t][0] * 4 / 3);
		tok_y[t] = (int16_t)(GMY + pos[t][1] * 4 / 3);
		/* without the pixel map: a box around the token */
		box_x0[t] = (int16_t)(tok_x[t] - 20);
		box_y0[t] = (int16_t)(tok_y[t] - 20);
		box_x1[t] = (int16_t)(tok_x[t] + 20);
		box_y1[t] = (int16_t)(tok_y[t] + 20);
	}
}

int world_load(const char *path)
{
	set_positions(def_pos);
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	static uint8_t buf[32768];
	const int n = (int)fread(buf, 1, sizeof(buf), f);
	fclose(f);
	if (n < 8 || memcmp(buf, "TER1", 4))
		return -1;
	const int w = buf[4] | buf[5] << 8, h = buf[6] | buf[7] << 8;
	if (w != MAP_W || h != MAP_H)
		return -1;
	uint8_t *ids = malloc((size_t)w * h);
	if (!ids)
		return -1;
	int i = 8, o = 0;
	while (o < w * h && i + 1 < n) {
		const int cnt = buf[i], v = buf[i + 1] <= NT ? buf[i + 1] : 0;
		i += 2;
		for (int k = 0; k < cnt && o < w * h; k++)
			ids[o++] = (uint8_t)v;
	}
	if (o < w * h) {
		free(ids);
		return -1;
	}
	if (i + 4 + NT * 4 <= n && !memcmp(buf + i, "POS1", 4)) {
		static int16_t pos[NT][2];
		for (int t = 0; t < NT; t++) {
			pos[t][0] = (int16_t)(buf[i + 4 + t * 4] | buf[i + 5 + t * 4] << 8);
			pos[t][1] = (int16_t)(buf[i + 6 + t * 4] | buf[i + 7 + t * 4] << 8);
		}
		set_positions(pos);
	}
	/* each territory's box on the screen */
	for (int t = 0; t < NT; t++) {
		box_x0[t] = box_y0[t] = 32767;
		box_x1[t] = box_y1[t] = -1;
	}
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++) {
			const int t = ids[y * w + x] - 1;
			if (t < 0)
				continue;
			const int sx = GMX + x * 4 / 3, sy = GMY + y * 4 / 3;
			if (sx < box_x0[t]) box_x0[t] = (int16_t)sx;
			if (sy < box_y0[t]) box_y0[t] = (int16_t)sy;
			if (sx + 2 > box_x1[t]) box_x1[t] = (int16_t)(sx + 2);
			if (sy + 2 > box_y1[t]) box_y1[t] = (int16_t)(sy + 2);
		}
	for (int t = 0; t < NT; t++) {
		/* the token may stand out of the territory a little */
		if (tok_x[t] - 18 < box_x0[t]) box_x0[t] = (int16_t)(tok_x[t] - 18);
		if (tok_y[t] - 18 < box_y0[t]) box_y0[t] = (int16_t)(tok_y[t] - 18);
		if (tok_x[t] + 18 > box_x1[t]) box_x1[t] = (int16_t)(tok_x[t] + 18);
		if (tok_y[t] + 18 > box_y1[t]) box_y1[t] = (int16_t)(tok_y[t] + 18);
	}
	terr_ids = ids;
	return 0;
}

/* the territory under a screen point, or -1 */
int world_at(int x, int y)
{
	if (x < GMX || y < GMY || x >= GMX + GMW || y >= GMY + GMH)
		return -1;
	if (terr_ids) {
		const int ox = (x - GMX) * 3 / 4, oy = (y - GMY) * 3 / 4;
		for (int r = 0; r <= 4; r++)
			for (int dy = -r; dy <= r; dy++)
				for (int dx = -r; dx <= r; dx++) {
					const int ax = ox + dx, ay = oy + dy;
					if (ax >= 0 && ay >= 0 && ax < MAP_W && ay < MAP_H && terr_ids[ay * MAP_W + ax])
						return terr_ids[ay * MAP_W + ax] - 1;
				}
	}
	/* the nearest token, if close */
	int best = -1, bd = 30 * 30;
	for (int t = 0; t < NT; t++) {
		const int dx = x - tok_x[t], dy = y - tok_y[t], d = dx * dx + dy * dy;
		if (d < bd) {
			bd = d;
			best = t;
		}
	}
	return best;
}
