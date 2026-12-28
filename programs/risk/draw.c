/* DOMINIUM - drawing. A 1280x720 RGB565 screen surface (the native HDMI size: no scaling).
 * Built once at start: the map (RISK.PNG, scaled 1.5x by the PPA with gfx_stretch) on a dark
 * leather border with a vignette, the gold title, the menu backdrop with its two panels.
 * Every frame: one gfx_blit of a backdrop, then the moving parts (selection glow with
 * gfx_blend, armies pulsing on the map, the mouse pointer). */
#include <stdio.h>
#include <string.h>
#include "dominium.h"

static p4dos_surface_t *tgt, *scr, *map, *comp, *dark, *menu_bg, *title, *fill, *glow;
static int title_w, title_h;
static const uint32_t KEY = P4DOS_RGB(255, 0, 255);

const uint8_t player_rgb[MAX_PLAYERS][3] = {
	{ 205, 40, 40 }, { 45, 95, 215 }, { 40, 160, 70 },
	{ 235, 185, 40 }, { 150, 60, 190 }, { 60, 60, 66 },
};
const char *const player_colour_name[MAX_PLAYERS] = {
	"Red", "Blue", "Green", "Gold", "Purple", "Black",
};

#define GOLD     P4DOS_RGB(240, 200, 110)
#define GOLD_DK  P4DOS_RGB(140, 100, 40)
#define PARCH    P4DOS_RGB(236, 222, 190)

static uint32_t seed = 0xC0FFEEu;
static int rnd(int n)
{
	seed = seed * 1103515245u + 12345u;
	return (int)((seed >> 8) % (uint32_t)n);
}

static inline uint16_t *row565(p4dos_surface_t *s, int y)
{
	return (uint16_t *)((uint8_t *)s->pixels + (size_t)y * s->stride);
}

static inline uint16_t pack565(int r, int g, int b)
{
	r = r < 0 ? 0 : r > 255 ? 255 : r;
	g = g < 0 ? 0 : g > 255 ? 255 : g;
	b = b < 0 ? 0 : b > 255 ? 255 : b;
	return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

/* multiplies a block by f/256 (0-256) */
static void darken(p4dos_surface_t *s, int x0, int y0, int w, int h, int f)
{
	for (int y = y0; y < y0 + h && y < s->h; y++) {
		uint16_t *p = row565(s, y);
		for (int x = x0; x < x0 + w && x < s->w; x++) {
			const uint16_t c = p[x];
			const int r = (c >> 11) * f >> 8, g = ((c >> 5) & 63) * f >> 8, b = (c & 31) * f >> 8;
			p[x] = (uint16_t)((r << 11) | (g << 5) | b);
		}
	}
}

/* darker towards the corners: strength 0-256 */
static void vignette(p4dos_surface_t *s, int strength)
{
	static int16_t nx[SW], ny[SH];
	for (int x = 0; x < SW; x++) {
		const int d = (x - SW / 2) * 256 / (SW / 2);
		nx[x] = (int16_t)(d * d >> 8);                 /* 0..256 */
	}
	for (int y = 0; y < SH; y++) {
		const int d = (y - SH / 2) * 256 / (SH / 2);
		ny[y] = (int16_t)(d * d >> 8);
	}
	for (int y = 0; y < SH; y++) {
		uint16_t *p = row565(s, y);
		for (int x = 0; x < SW; x++) {
			int f = 256 - (strength * (nx[x] + ny[y]) >> 9);
			if (f < 40)
				f = 40;
			const uint16_t c = p[x];
			const int r = (c >> 11) * f >> 8, g = ((c >> 5) & 63) * f >> 8, b = (c & 31) * f >> 8;
			p[x] = (uint16_t)((r << 11) | (g << 5) | b);
		}
	}
}

/* dark tooled leather for the borders */
static void leather(p4dos_surface_t *s)
{
	for (int y = 0; y < SH; y++) {
		uint16_t *p = row565(s, y);
		for (int x = 0; x < SW; x++) {
			const int n = rnd(18) - 9 + ((x * 7 + y * 3) % 23 == 0 ? -10 : 0);
			p[x] = pack565(52 + n, 32 + n * 2 / 3, 20 + n / 2);
		}
	}
}

/* a parchment field in case the map picture is missing */
static void parchment(p4dos_surface_t *s, int x0, int y0, int w, int h)
{
	for (int y = y0; y < y0 + h; y++) {
		uint16_t *p = row565(s, y);
		for (int x = x0; x < x0 + w; x++) {
			const int n = rnd(16) - 8;
			p[x] = pack565(205 + n, 180 + n, 130 + n);
		}
	}
}

/* a gold frame: outer bright line, dark gap, inner thin line, small diamonds at the corners */
static void frame(p4dos_surface_t *s, int x, int y, int w, int h)
{
	API->gfx_rect(s, x, y, w, h, GOLD);
	API->gfx_rect(s, x + 1, y + 1, w - 2, h - 2, GOLD_DK);
	API->gfx_rect(s, x + 4, y + 4, w - 8, h - 8, GOLD_DK);
	const int cx[4] = { x, x + w - 1, x, x + w - 1 }, cy[4] = { y, y, y + h - 1, y + h - 1 };
	for (int i = 0; i < 4; i++)
		for (int d = 0; d <= 5; d++) {
			API->gfx_line(s, cx[i] - (5 - d), cy[i] - d, cx[i] + (5 - d), cy[i] - d, GOLD);
			API->gfx_line(s, cx[i] - (5 - d), cy[i] + d, cx[i] + (5 - d), cy[i] + d, GOLD);
		}
}

static void panel_on(p4dos_surface_t *s, int x, int y, int w, int h, int alpha)
{
	API->gfx_blend(s, x, y, fill, 0, 0, w, h, alpha);
	frame(s, x, y, w, h);
}

int text_width(const char *s, int scale)
{
	return (int)strlen(s) * 8 * scale;
}

static int text_on(p4dos_surface_t *s, int x, int y, const char *t, uint32_t fg, int scale)
{
	return API->gfx_text(s, x, y, t, fg, 0, P4DOS_FONT_8x16 | P4DOS_TEXT_SCALE(scale));
}

static void text_shadow_on(p4dos_surface_t *s, int x, int y, const char *t, uint32_t fg, int scale)
{
	const int d = scale < 2 ? 1 : 2;
	text_on(s, x + d, y + d, t, P4DOS_RGB(10, 6, 2), scale);
	text_on(s, x, y, t, fg, scale);
}

/* The title: big 8x16 letters with a dark outline and a gold gradient, keyed on magenta */
static void make_title(void)
{
	static const char *name = "DOMINIUM";
	const int scale = 6, pad = 8;
	title_w = text_width(name, scale) + pad * 2;
	title_h = 16 * scale + pad * 2;
	title = API->gfx_new(title_w, title_h, P4DOS_PIX_RGB565);
	if (!title)
		return;
	API->gfx_fill(title, 0, 0, title_w, title_h, KEY);
	for (int dy = -4; dy <= 4; dy++)
		for (int dx = -4; dx <= 4; dx++)
			if (dx * dx + dy * dy <= 18)
				text_on(title, pad + dx, pad + dy, name, P4DOS_RGB(36, 18, 4), scale);
	text_on(title, pad, pad, name, P4DOS_RGB(255, 255, 255), scale);
	/* the gradient: pale gold at the top, a bright band, deep amber at the bottom */
	for (int y = 0; y < title_h; y++) {
		const int t = (y - pad) * 256 / (16 * scale);
		int r, g, b;
		if (t < 110) {
			r = 255; g = 244 - t / 4; b = 190 - t;
		} else if (t < 128) {
			r = 255; g = 250; b = 215;                /* the shine */
		} else {
			const int k = t - 128;
			r = 245 - k * 3 / 4; g = 190 - k * 3 / 4; b = 70 - k / 3;
		}
		const uint16_t c = pack565(r, g, b);
		uint16_t *p = row565(title, y);
		for (int x = 0; x < title_w; x++)
			if (p[x] == 0xFFFF)
				p[x] = c;
	}
}

static void put_title(p4dos_surface_t *s, int y)
{
	if (!title)
		return;
	const int x = (SW - title_w) / 2;
	API->gfx_blit(s, x, y, title, 0, 0, title_w, title_h, P4DOS_BLIT_KEY, KEY);
	static const char *sub = "C O N Q U E S T   O F   T H E   W O R L D";
	const int w = text_width(sub, 2);
	text_shadow_on(s, (SW - w) / 2, y + title_h + 2, sub, PARCH, 2);
	/* ornament lines either side of the subtitle */
	const int ly = y + title_h + 18;
	API->gfx_line(s, (SW - w) / 2 - 150, ly, (SW - w) / 2 - 20, ly, GOLD);
	API->gfx_line(s, (SW + w) / 2 + 20, ly, (SW + w) / 2 + 150, ly, GOLD);
	API->gfx_circle(s, (SW - w) / 2 - 154, ly, 3, GOLD, 1);
	API->gfx_circle(s, (SW + w) / 2 + 154, ly, 3, GOLD, 1);
}

int draw_init(void)
{
	scr = API->gfx_open(SW, SH, P4DOS_PIX_RGB565, 0);
	if (!scr)
		return -1;
	comp = API->gfx_new(SW, SH, P4DOS_PIX_RGB565);
	dark = API->gfx_new(SW, SH, P4DOS_PIX_RGB565);
	menu_bg = API->gfx_new(SW, SH, P4DOS_PIX_RGB565);
	fill = API->gfx_new(800, 460, P4DOS_PIX_RGB565);
	glow = API->gfx_new(480, 44, P4DOS_PIX_RGB565);
	if (!comp || !dark || !menu_bg || !fill || !glow)
		return -1;
	API->gfx_fill(fill, 0, 0, fill->w, fill->h, P4DOS_RGB(22, 14, 8));
	/* the selection glow: gold, brightest in the middle */
	for (int x = 0; x < glow->w; x++) {
		const int d = x < glow->w / 2 ? x : glow->w - 1 - x;
		const int k = d > 120 ? 256 : d * 256 / 120;
		API->gfx_fill(glow, x, 0, 1, glow->h, P4DOS_RGB(200 * k >> 8, 150 * k >> 8, 50 * k >> 8));
	}
	/* the loading backdrop: dark brown, lighter in the middle */
	for (int y = 0; y < SH; y++) {
		uint16_t *p = row565(dark, y);
		for (int x = 0; x < SW; x++)
			p[x] = pack565(34 + rnd(6), 22 + rnd(4), 14 + rnd(3));
	}
	vignette(dark, 230);
	make_title();
	API->gfx_blit(scr, 0, 0, dark, 0, 0, SW, SH, 0, 0);
	put_title(scr, 40);
	API->gfx_present();
	return 0;
}

int draw_load_map(const char *path)
{
	map = API->img_load(path, P4DOS_PIX_RGB565);
	if (!map)
		map = API->img_load(path, 0);
	return map ? 0 : -1;
}

void draw_build_backgrounds(void)
{
	/* the map on leather, framed, with a vignette */
	leather(comp);
	if (map)
		API->gfx_stretch(comp, MAP_X, 0, MAP_SW, MAP_SH, map, 0, 0, map->w, map->h, 0);
	else
		parchment(comp, MAP_X, 0, MAP_SW, MAP_SH);
	API->gfx_fill(comp, MAP_X - 4, 0, 3, SH, P4DOS_RGB(20, 12, 6));
	API->gfx_fill(comp, MAP_X + MAP_SW + 1, 0, 3, SH, P4DOS_RGB(20, 12, 6));
	API->gfx_line(comp, MAP_X - 6, 0, MAP_X - 6, SH - 1, GOLD_DK);
	API->gfx_line(comp, MAP_X + MAP_SW + 5, 0, MAP_X + MAP_SW + 5, SH - 1, GOLD_DK);
	vignette(comp, 150);

	/* the menu: the map dimmed, a dark band behind the title, the two panels */
	API->gfx_blit(menu_bg, 0, 0, comp, 0, 0, SW, SH, 0, 0);
	darken(menu_bg, 0, 0, SW, SH, 170);
	for (int y = 0; y < 170; y++)
		darken(menu_bg, 0, y, SW, 1, 110 + y * 146 / 170);
	put_title(menu_bg, 6);
	panel_on(menu_bg, 120, 172, 500, 430, 205);
	panel_on(menu_bg, 660, 172, 500, 430, 205);
	static const char *h1 = "ARMIES", *h2 = "RULES OF WAR";
	text_shadow_on(menu_bg, 120 + (500 - text_width(h1, 2)) / 2, 186, h1, GOLD, 2);
	text_shadow_on(menu_bg, 660 + (500 - text_width(h2, 2)) / 2, 186, h2, GOLD, 2);
	for (int i = 0; i < 2; i++) {
		const int x = i ? 660 : 120;
		API->gfx_line(menu_bg, x + 40, 226, x + 460, 226, GOLD_DK);
		API->gfx_circle(menu_bg, x + 250, 226, 3, GOLD, 1);
	}
}

void draw_loading(int percent, const char *status, uint32_t now)
{
	API->gfx_blit(scr, 0, 0, dark, 0, 0, SW, SH, 0, 0);
	if (map)
		API->gfx_blend(scr, 0, 0, comp, 0, 0, SW, SH, 20 + percent * 150 / 100);
	put_title(scr, 40);

	/* the progress bar */
	const int bx = 340, by = 590, bw = 600, bh = 20;
	API->gfx_blend(scr, bx - 14, by - 14, fill, 0, 0, bw + 28, bh + 70, 200);
	frame(scr, bx - 14, by - 14, bw + 28, bh + 70);
	API->gfx_fill(scr, bx, by, bw, bh, P4DOS_RGB(30, 20, 10));
	const int fw = bw * percent / 100;
	for (int y = 0; y < bh; y++) {
		const int k = y < bh / 3 ? 255 : 255 - (y - bh / 3) * 6;
		API->gfx_fill(scr, bx, by + y, fw, 1, P4DOS_RGB(230 * k >> 8, 170 * k >> 8, 60 * k >> 8));
	}
	/* a soft gleam running along the filled part: the bar colour lightened towards the middle */
	if (fw > 60) {
		const int gw = 56, gx = bx + (int)(now / 4 % (uint32_t)(fw + gw)) - gw;
		for (int i = 0; i < gw; i++) {
			const int x = gx + i;
			if (x < bx || x >= bx + fw)
				continue;
			const int d = i < gw / 2 ? i : gw - 1 - i;       /* 0 at the edges */
			const int a = d * 2 * 110 / gw;                   /* up to about 110/256 */
			for (int y = 0; y < bh; y++) {
				const int k = y < bh / 3 ? 255 : 255 - (y - bh / 3) * 6;
				const int r = 230 * k >> 8, g = 170 * k >> 8, b = 60 * k >> 8;
				API->gfx_pixel(scr, x, by + y, P4DOS_RGB(r + ((255 - r) * a >> 8), g + ((240 - g) * a >> 8),
				                                       b + ((200 - b) * a >> 8)));
			}
		}
	}
	API->gfx_rect(scr, bx - 1, by - 1, bw + 2, bh + 2, GOLD);
	char pc[16];
	snprintf(pc, sizeof(pc), "%d%%", percent);
	text_shadow_on(scr, bx + bw - text_width(pc, 1), by + 28, pc, GOLD, 1);
	text_shadow_on(scr, bx, by + 28, status, PARCH, 1);
	API->gfx_present();
}

void draw_fade_to_menu(void)
{
	/* the last loading frame is still in scr: keep it in `dark` and blend the menu over it */
	API->gfx_blit(dark, 0, 0, scr, 0, 0, SW, SH, 0, 0);
	for (int a = 16; a <= 256; a += 16) {
		API->gfx_blit(scr, 0, 0, dark, 0, 0, SW, SH, 0, 0);
		API->gfx_blend(scr, 0, 0, menu_bg, 0, 0, SW, SH, a > 255 ? 255 : a);
		API->gfx_present();
	}
}

/* ---------------- the menu: direct mode and damaged rectangles ----------------
 * At 1280x720 a whole frame costs too much (a full copy plus the PPA conversion in
 * gfx_present: about 9 frames a second), so the menu uses P4DOS_GFX_DIRECT: the program draws
 * in the display memory itself (RGB888), gfx_present only swaps buffers. `base` holds the
 * still picture (backdrop and every item but the selected one); each frame puts back from it
 * only the rectangles that changed since this buffer was last on screen (the buffers rotate:
 * the history remembers the last frames' rectangles), then draws the moving parts. */
#define HIST 8
#define MAXR 24
typedef struct { int16_t x, y, w, h; } rect_t;
static rect_t hist[HIST][MAXR], cur[MAXR];
static uint8_t hist_n[HIST], hist_full[HIST], cur_n, cur_full;
static uint32_t frame_no = 1;
static struct { void *ptr; uint32_t frame; } bufs[4];
static p4dos_surface_t *base, *menu888, *mapbg;
static int direct;

static p4dos_surface_t *to888(p4dos_surface_t *src)
{
	p4dos_surface_t *d = API->gfx_new(SW, SH, P4DOS_PIX_RGB888);
	if (d)
		API->gfx_stretch(d, 0, 0, SW, SH, src, 0, 0, SW, SH, 0);   /* the PPA converts */
	return d;
}

static void release(p4dos_surface_t **s)
{
	if (*s)
		API->gfx_free(*s);
	*s = NULL;
}

int draw_menu_mode(void)
{
	/* the menu backdrop in the display format; the loading pictures then go, making room for
	 * the still picture (and for the BIOS's screenshot copy) */
	menu888 = to888(menu_bg);
	release(&menu_bg);
	release(&dark);
	release(&comp);
	if (!menu888)
		return -1;
	p4dos_surface_t *s = API->gfx_open(SW, SH, P4DOS_PIX_RGB888, P4DOS_GFX_DIRECT);
	if (s) {
		scr = s;
		direct = 1;
	} else {
		scr = API->gfx_open(SW, SH, P4DOS_PIX_RGB888, 0);
		if (!scr)
			return -1;
	}
	base = API->gfx_new(SW, SH, P4DOS_PIX_RGB888);
	if (!base)
		return -1;
	API->gfx_blit(base, 0, 0, menu888, 0, 0, SW, SH, 0, 0);
	draw_damage_all();
	return 0;
}

void draw_target_base(int on)
{
	tgt = on ? base : scr;
}

void draw_base_restore(int x, int y, int w, int h)
{
	API->gfx_blit(base, x, y, menu888, x, y, w, h, 0, 0);
	draw_damage(x, y, w, h);
}

void draw_damage(int x, int y, int w, int h)
{
	if (cur_n < MAXR)
		cur[cur_n++] = (rect_t){ (int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h };
	else
		cur_full = 1;
}

void draw_damage_all(void)
{
	cur_full = 1;
}

/* puts back in the buffer about to be drawn what changed since it was last on screen */
void draw_begin_frame(void)
{
	tgt = scr;
	int full = cur_full || !direct, last = -1;
	for (int i = 0; i < 4; i++)
		if (bufs[i].ptr == scr->pixels)
			last = (int)bufs[i].frame;
	if (last < 0 || frame_no - (uint32_t)last > HIST)
		full = 1;
	if (!full)
		for (uint32_t f = (uint32_t)last; f < frame_no; f++)
			if (hist_full[f % HIST])
				full = 1;
	if (full) {
		API->gfx_blit(scr, 0, 0, base, 0, 0, SW, SH, 0, 0);
	} else {
		for (uint32_t f = (uint32_t)last; f < frame_no; f++)
			for (int i = 0; i < hist_n[f % HIST]; i++) {
				const rect_t *r = &hist[f % HIST][i];
				API->gfx_blit(scr, r->x, r->y, base, r->x, r->y, r->w, r->h, 0, 0);
			}
		for (int i = 0; i < cur_n; i++)
			API->gfx_blit(scr, cur[i].x, cur[i].y, base, cur[i].x, cur[i].y, cur[i].w, cur[i].h, 0, 0);
	}
}

void draw_end_frame(void)
{
	/* this frame's rectangles (the base changes and the moving parts) into the history */
	const int h = (int)(frame_no % HIST);
	memcpy(hist[h], cur, sizeof(rect_t) * cur_n);
	hist_n[h] = cur_n;
	hist_full[h] = cur_full;
	cur_n = 0;
	cur_full = 0;
	int slot = -1;
	for (int i = 0; i < 4; i++)
		if (bufs[i].ptr == scr->pixels)
			slot = i;
	if (slot < 0) {
		slot = 0;
		for (int i = 1; i < 4; i++)
			if (bufs[i].frame < bufs[slot].frame)
				slot = i;
	}
	bufs[slot].ptr = scr->pixels;
	bufs[slot].frame = frame_no++;
	API->gfx_present();
}

int draw_text(int x, int y, const char *s, uint32_t fg, int scale)
{
	return text_on(tgt, x, y, s, fg, scale);
}

int draw_text_shadow(int x, int y, const char *s, uint32_t fg, int scale)
{
	text_shadow_on(tgt, x, y, s, fg, scale);
	return text_width(s, scale);
}

void draw_panel(int x, int y, int w, int h, int alpha)
{
	panel_on(tgt, x, y, w, h, alpha);
}

void draw_glow(int x, int y, int w, int h, uint32_t now)
{
	/* the alpha breathes */
	int t = (int)(now % 1200);
	t = t < 600 ? t : 1200 - t;
	API->gfx_blend(tgt, x, y, glow, (glow->w - w) / 2 > 0 ? (glow->w - w) / 2 : 0, 0,
	               w < glow->w ? w : glow->w, h < glow->h ? h : glow->h, 100 + t / 8);
	API->gfx_rect(tgt, x, y, w, h, GOLD);
}

void draw_fill(int x, int y, int w, int h, uint32_t c)
{
	API->gfx_fill(tgt, x, y, w, h, c);
}

/* a swallow-tailed pennant on a pole, 26x30 */
void draw_banner(int x, int y, int p, int cpu)
{
	const uint8_t *c = player_rgb[p];
	const uint32_t col = P4DOS_RGB(c[0], c[1], c[2]);
	const uint32_t dk = P4DOS_RGB(c[0] / 2, c[1] / 2, c[2] / 2);
	API->gfx_fill(tgt, x, y, 3, 30, P4DOS_RGB(110, 80, 40));
	API->gfx_circle(tgt, x + 1, y, 2, GOLD, 1);
	for (int r = 0; r < 18; r++) {
		const int notch = r < 9 ? r : 17 - r;           /* the tail cut */
		const int w = 22 - (notch < 4 ? 4 - notch : 0) * 2;
		API->gfx_fill(tgt, x + 3, y + 3 + r, w, 1, r == 0 || r == 17 ? dk : col);
	}
	API->gfx_line(tgt, x + 3, y + 3, x + 3, y + 20, dk);
	if (cpu) {
		/* a small ring for computer players */
		API->gfx_circle(tgt, x + 13, y + 12, 4, P4DOS_RGB(240, 240, 240), 0);
		API->gfx_pixel(tgt, x + 13, y + 12, P4DOS_RGB(240, 240, 240));
	} else {
		API->gfx_circle(tgt, x + 13, y + 9, 2, P4DOS_RGB(240, 240, 240), 1);
		API->gfx_fill(tgt, x + 10, y + 13, 7, 4, P4DOS_RGB(240, 240, 240));
	}
}

/* armies standing on the parts of the map the panels leave visible */
void draw_markers(uint32_t now, int players)
{
	static const int16_t pts[][2] = {
		{ 145, 100 }, { 245, 96 }, { 985, 78 }, { 1078, 82 },
		{ 1012, 640 }, { 1095, 620 }, { 1105, 690 },
	};
	const int n = (int)(sizeof(pts) / sizeof(pts[0]));
	for (int i = 0; i < n; i++) {
		const int p = (i * 5 + 1) % (players > 0 ? players : 1);
		const uint8_t *c = player_rgb[p];
		const int ph = (int)((now + (uint32_t)i * 377u) % 1600u);
		/* a ring spreading out and fading */
		if (ph < 900) {
			const int r = 10 + ph * 16 / 900, k = 256 - ph * 256 / 900;
			API->gfx_circle(tgt, pts[i][0], pts[i][1], r, P4DOS_RGB(c[0] * k >> 8, c[1] * k >> 8, c[2] * k >> 8), 0);
		}
		API->gfx_circle(tgt, pts[i][0] + 2, pts[i][1] + 2, 10, P4DOS_RGB(20, 12, 6), 1);
		API->gfx_circle(tgt, pts[i][0], pts[i][1], 10, P4DOS_RGB(30, 20, 10), 1);
		API->gfx_circle(tgt, pts[i][0], pts[i][1], 9, P4DOS_RGB(c[0], c[1], c[2]), 1);
		API->gfx_circle(tgt, pts[i][0] - 3, pts[i][1] - 3, 2,
		                P4DOS_RGB((c[0] + 255) / 2, (c[1] + 255) / 2, (c[2] + 255) / 2), 1);
		char num[4];
		snprintf(num, sizeof(num), "%d", 1 + (i * 7 + 3) % 9);
		text_on(tgt, pts[i][0] - 3, pts[i][1] - 7, num, P4DOS_RGB(255, 255, 255), 1);
		draw_damage(pts[i][0] - 27, pts[i][1] - 27, 56, 56);
	}
}

/* an arrow pointer: '#' outline, '.' fill */
void draw_pointer(int x, int y)
{
	static const char *arrow[] = {
		"#", "##", "#.#", "#..#", "#...#", "#....#", "#.....#", "#......#", "#.......#",
		"#........#", "#.....#####", "#..#..#", "#.# #..#", "##  #..#", "#    #..#", "     #..#", "      ##",
	};
	const int rows = (int)(sizeof(arrow) / sizeof(arrow[0]));
	for (int r = 0; r < rows; r++)
		for (int c = 0; arrow[r][c]; c++)
			if (arrow[r][c] != ' ')
				API->gfx_pixel(tgt, x + c, y + r,
				               arrow[r][c] == '#' ? P4DOS_RGB(20, 10, 0) : P4DOS_RGB(255, 236, 180));
	draw_damage(x, y, 12, rows);
}

void draw_message_screen(const char *head, const char *const *lines, int n)
{
	/* the menu backdrop, its panels covered by an almost opaque one */
	tgt = scr;
	API->gfx_blit(scr, 0, 0, menu888, 0, 0, SW, SH, 0, 0);
	const int w = 760, h = 120 + n * 30, x = (SW - w) / 2, y = 220;
	panel_on(scr, x, y, w, h, 250);
	text_shadow_on(scr, x + (w - text_width(head, 2)) / 2, y + 22, head, GOLD, 2);
	for (int i = 0; i < n; i++)
		text_shadow_on(scr, x + (w - text_width(lines[i], 1)) / 2, y + 76 + i * 30, lines[i], PARCH, 1);
	draw_damage_all();
	draw_end_frame();
	draw_damage_all();     /* back in the menu: everything again */
}

void draw_done(void)
{
	p4dos_surface_t *s[] = { map, comp, dark, menu_bg, title, fill, glow, base, menu888, mapbg };
	for (int i = 0; i < (int)(sizeof(s) / sizeof(s[0])); i++)
		if (s[i])
			API->gfx_free(s[i]);
	API->gfx_close();
}

/* ---------------- the game screen ----------------
 * The map, 4/3 as large (960x640), in `mapbg` as the PPA scaled it; each territory is tinted
 * with its owner's colour pixel by pixel (RISK.TER) into the still picture, with the army
 * tokens on top. Only the boxes of the territories that changed are painted again. */
static int16_t ox_of[GMW];

void draw_menu_enter(void)
{
	API->gfx_blit(base, 0, 0, menu888, 0, 0, SW, SH, 0, 0);
	draw_damage_all();
}

p4dos_surface_t *draw_surface(void)
{
	return tgt;
}

int draw_game_enter(void)
{
	if (!mapbg) {
		mapbg = API->gfx_new(GMW, GMH, P4DOS_PIX_RGB888);
		if (!mapbg)
			return -1;
		if (map)
			API->gfx_stretch(mapbg, 0, 0, GMW, GMH, map, 0, 0, map->w, map->h, 0);
		else
			API->gfx_fill(mapbg, 0, 0, GMW, GMH, P4DOS_RGB(205, 180, 130));
		for (int x = 0; x < GMW; x++)
			ox_of[x] = (int16_t)(x * 3 / 4);
	}
	draw_damage_all();
	return 0;
}

static void token(const view_t *v, int t)
{
	const int x = tok_x[t], y = tok_y[t], o = v->owner[t];
	p4dos_surface_t *s = base;
	if (o < 0) {
		API->gfx_circle(s, x, y, 5, P4DOS_RGB(90, 70, 40), 1);
		return;
	}
	const uint8_t *c = player_rgb[o];
	API->gfx_circle(s, x + 2, y + 2, 13, P4DOS_RGB(25, 15, 8), 1);
	API->gfx_circle(s, x, y, 13, v->hl[t] == 1 ? P4DOS_RGB(255, 250, 220) : P4DOS_RGB(30, 20, 10), 1);
	API->gfx_circle(s, x, y, 11, P4DOS_RGB(c[0], c[1], c[2]), 1);
	API->gfx_circle(s, x - 4, y - 4, 3, P4DOS_RGB((c[0] + 255) / 2, (c[1] + 255) / 2, (c[2] + 255) / 2), 1);
	char num[8];
	snprintf(num, sizeof(num), "%d", v->armies[t]);
	const int n = (int)strlen(num);
	if (n <= 2) {
		API->gfx_text(s, x - n * 4 + 1, y - 7, num, P4DOS_RGB(0, 0, 0), 0, P4DOS_FONT_8x16);
		API->gfx_text(s, x - n * 4, y - 8, num, P4DOS_RGB(255, 255, 255), 0, P4DOS_FONT_8x16);
	} else {
		API->gfx_text(s, x - n * 4 + 1, y - 3, num, P4DOS_RGB(0, 0, 0), 0, P4DOS_FONT_8x8);
		API->gfx_text(s, x - n * 4, y - 4, num, P4DOS_RGB(255, 255, 255), 0, P4DOS_FONT_8x8);
	}
	if (v->capital[t]) {
		/* a gold star badge */
		API->gfx_circle(s, x + 12, y - 12, 7, P4DOS_RGB(30, 20, 10), 1);
		API->gfx_circle(s, x + 12, y - 12, 6, GOLD, 1);
		API->gfx_text(s, x + 8, y - 20, "\x0F", P4DOS_RGB(120, 40, 10), 0, P4DOS_FONT_8x16);
	}
}

/* paints a block of the map into the still picture: tinted pixels, then the tokens in it */
void draw_map_rect(int x0, int y0, int w, int h, const view_t *v)
{
	if (x0 < GMX) { w -= GMX - x0; x0 = GMX; }
	if (y0 < GMY) { h -= GMY - y0; y0 = GMY; }
	if (x0 + w > GMX + GMW) w = GMX + GMW - x0;
	if (y0 + h > GMY + GMH) h = GMY + GMH - y0;
	if (w <= 0 || h <= 0)
		return;
	for (int y = y0; y < y0 + h; y++) {
		uint8_t *d = (uint8_t *)base->pixels + (size_t)y * base->stride + x0 * 3;
		const uint8_t *s = (const uint8_t *)mapbg->pixels + (size_t)(y - GMY) * mapbg->stride + (x0 - GMX) * 3;
		const uint8_t *idr = terr_ids ? terr_ids + ((y - GMY) * 3 / 4) * MAP_W : NULL;
		for (int x = x0; x < x0 + w; x++, d += 3, s += 3) {
			const int id = idr ? idr[ox_of[x - GMX]] : 0;
			const int o = id ? v->owner[id - 1] : -1;
			if (o < 0) {
				d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
				continue;
			}
			const uint8_t *c = player_rgb[o];
			const int hl = v->hl[id - 1];
			int a = 84;
			if (hl == 2 && ((x + y) >> 3) & 1)
				a = 160;                               /* a target: hatched */
			int b = s[0] + ((c[2] - s[0]) * a >> 8);
			int g = s[1] + ((c[1] - s[1]) * a >> 8);
			int r = s[2] + ((c[0] - s[2]) * a >> 8);
			if (hl == 1) {                             /* selected: lighter */
				b += (255 - b) * 90 >> 8;
				g += (255 - g) * 90 >> 8;
				r += (255 - r) * 90 >> 8;
			}
			d[0] = (uint8_t)b; d[1] = (uint8_t)g; d[2] = (uint8_t)r;
		}
	}
	/* the tokens touching the block, clipped to it */
	const int cx = base->clip_x, cy = base->clip_y, cw = base->clip_w, ch = base->clip_h;
	base->clip_x = x0; base->clip_y = y0; base->clip_w = w; base->clip_h = h;
	for (int t = 0; t < NT; t++)
		if (tok_x[t] + 22 > x0 && tok_x[t] - 22 < x0 + w && tok_y[t] + 22 > y0 && tok_y[t] - 22 < y0 + h)
			token(v, t);
	base->clip_x = cx; base->clip_y = cy; base->clip_w = cw; base->clip_h = ch;
	draw_damage(x0, y0, w, h);
}

/* a die 26x26: red for the attacker, ivory for the defender */
void draw_die(int x, int y, int value, int attacker)
{
	p4dos_surface_t *s = tgt;
	const uint32_t face = attacker ? P4DOS_RGB(190, 35, 30) : P4DOS_RGB(240, 230, 205);
	const uint32_t pip = attacker ? P4DOS_RGB(255, 245, 230) : P4DOS_RGB(30, 20, 10);
	API->gfx_fill(s, x + 2, y + 2, 26, 26, P4DOS_RGB(15, 10, 5));
	API->gfx_fill(s, x, y, 26, 26, face);
	API->gfx_rect(s, x, y, 26, 26, P4DOS_RGB(30, 20, 10));
	static const uint16_t pips[7] = { 0, 0x010, 0x101, 0x111, 0x145, 0x155, 0x16D };
	/* bits: 0x001 top left, 0x004 top right, 0x008 middle left, 0x010 centre, 0x020 middle right,
	 * 0x040 bottom left, 0x100 bottom right */
	const int px[9] = { 7, 13, 19, 7, 13, 19, 7, 13, 19 }, py[9] = { 7, 7, 7, 13, 13, 13, 19, 19, 19 };
	const uint16_t m = pips[value < 1 ? 1 : value > 6 ? 6 : value];
	for (int i = 0; i < 9; i++)
		if (m & (1 << i))
			API->gfx_circle(s, x + px[i], y + py[i], 2, pip, 1);
}
