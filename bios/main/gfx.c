/*
 * P4-DOS graphics (API 3): surfaces, drawing, and the graphics screen.
 *
 * The HDMI output is 1280x720 RGB888 with three frame buffers. In text mode the console draws in
 * the first. gfx_open stops the console renderer and blacks them out; gfx_present scales the
 * program's screen surface with the PPA (scale, rotate, mirror, colour conversion in hardware)
 * into a buffer neither on screen nor queued, and queues it for the next frame. The DPI driver
 * changes buffer when its DMA starts a frame: the frame event after that frees the old one.
 *
 * Surfaces live in PSRAM aligned to the 128-byte cache line (the PPA writes whole lines).
 * CPU drawing goes through the cache: before the PPA writes into a surface the rows it covers
 * are written back, so its cache invalidation cannot drop the CPU's newer pixels next to them.
 */
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_attr.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_mipi_dsi.h"
#include "driver/ppa.h"
#include "font_8x16.h"
#include "font_8x8.h"
#include "bios.h"

static const char *TAG = "gfx";

#define SCR_W       1280
#define SCR_H       720
#define FB_SIZE     (SCR_W * SCR_H * 3)
#define SURF_MAGIC  0x46525553u   /* "SURF" */
#define ALIGN128(x) (((x) + 127u) & ~127u)

typedef struct surf {
	p4dos_surface_t s;       /* first: what the program sees */
	uint32_t magic;
	proc_t *owner;
	struct surf *next;
	void *mem;               /* pixel block (NULL: the display memory) */
	uint32_t mem_size;       /* multiple of 128 */
} surf_t;

static SemaphoreHandle_t s_lock;
static surf_t *s_list;
static ppa_client_handle_t s_srm, s_blend, s_fill;

/* display */
static esp_lcd_panel_handle_t s_panel;
static uint8_t *s_fbs[3];
static uint8_t *volatile s_front, *volatile s_pending;
static SemaphoreHandle_t s_vsync_sem, s_flip_sem;
static volatile uint32_t s_frame;

/* graphics mode */
static bool s_open;
static proc_t *s_gfx_owner;
static surf_t *s_screen;
static uint32_t s_flags;
static uint16_t *s_conv;          /* I8 screen: converted to RGB565 here for the PPA */
static uint32_t s_conv_size;
static int s_ox, s_oy;            /* where the picture goes on the display */
static float s_scale_x, s_scale_y;

static int bpp(uint32_t fmt)
{
	switch (fmt) {
	case P4DOS_PIX_I8: return 1;
	case P4DOS_PIX_RGB565: return 2;
	case P4DOS_PIX_RGB888: return 3;
	case P4DOS_PIX_ARGB8888: return 4;
	default: return 0;
	}
}

/* write back to PSRAM in pieces: a cache operation runs with interrupts off */
void gfx_wb(const void *p, size_t n)
{
	const uint8_t *a = p;
	while (n) {
		const size_t k = n > 16384 ? 16384 : n;
		esp_cache_msync((void *)a, k, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
		a += k;
		n -= k;
	}
}

bool gfx_valid(const p4dos_surface_t *s)
{
	return s && esp_ptr_external_ram(s) && ((const surf_t *)s)->magic == SURF_MAGIC;
}

/* ---------------- colours ---------------- */

static inline uint32_t pack(uint32_t fmt, uint32_t c)
{
	switch (fmt) {
	case P4DOS_PIX_I8: return c & 0xFF;
	case P4DOS_PIX_RGB565: return ((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F);
	case P4DOS_PIX_RGB888: return c & 0xFFFFFF;
	default: return c;
	}
}

static inline uint32_t rd_raw(const p4dos_surface_t *s, int x, int y)
{
	const uint8_t *p = (const uint8_t *)s->pixels + (size_t)y * s->stride;
	switch (s->format) {
	case P4DOS_PIX_I8: return p[x];
	case P4DOS_PIX_RGB565: return ((const uint16_t *)p)[x];
	case P4DOS_PIX_RGB888: p += x * 3; return p[0] | (p[1] << 8) | (p[2] << 16);
	default: return ((const uint32_t *)p)[x];
	}
}

static inline void wr_raw(p4dos_surface_t *s, int x, int y, uint32_t v)
{
	uint8_t *p = (uint8_t *)s->pixels + (size_t)y * s->stride;
	switch (s->format) {
	case P4DOS_PIX_I8: p[x] = v; break;
	case P4DOS_PIX_RGB565: ((uint16_t *)p)[x] = v; break;
	case P4DOS_PIX_RGB888: p += x * 3; p[0] = v; p[1] = v >> 8; p[2] = v >> 16; break;
	default: ((uint32_t *)p)[x] = v; break;
	}
}

/* raw pixel to 0xAARRGGBB */
static inline uint32_t to_argb(const p4dos_surface_t *s, uint32_t v)
{
	switch (s->format) {
	case P4DOS_PIX_I8: return 0xFF000000u | (s->palette[v & 0xFF] & 0xFFFFFF);
	case P4DOS_PIX_RGB565: {
		uint32_t r = (v >> 11) & 31, g = (v >> 5) & 63, b = v & 31;
		return 0xFF000000u | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
	}
	case P4DOS_PIX_RGB888: return 0xFF000000u | v;
	default: return v;
	}
}

/* nearest palette entry (blits into I8 from colour surfaces) */
static uint8_t nearest(const uint32_t *pal, uint32_t c)
{
	int best = 0, bd = 1 << 30;
	const int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255;
	for (int i = 0; i < 256; i++) {
		const int dr = r - ((pal[i] >> 16) & 255), dg = g - ((pal[i] >> 8) & 255), db = b - (pal[i] & 255);
		const int d = dr * dr * 3 + dg * dg * 4 + db * db * 2;
		if (d < bd) {
			bd = d;
			best = i;
			if (!d)
				break;
		}
	}
	return best;
}

static void default_palette(uint32_t *pal)
{
	static const uint32_t cga[16] = {
		0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
		0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
	};
	memcpy(pal, cga, sizeof(cga));
	int i = 16;
	for (int r = 0; r < 6; r++)
		for (int g = 0; g < 6; g++)
			for (int b = 0; b < 6; b++)
				pal[i++] = (r * 51) << 16 | (g * 51) << 8 | (b * 51);
	for (int k = 0; k < 24; k++, i++) {
		const uint32_t v = 8 + k * 10;
		pal[i] = v << 16 | v << 8 | v;
	}
}

/* ---------------- surfaces ---------------- */

/* pad_w/pad_h: allocated size when larger (the JPEG decoder writes whole 16x16 blocks) */
p4dos_surface_t *gfx_surface_alloc(int w, int h, int fmt, int pad_w, int pad_h)
{
	const int b = bpp(fmt);
	if (!b || w <= 0 || h <= 0 || w > 8192 || h > 8192)
		return NULL;
	if (pad_w < w) pad_w = w;
	if (pad_h < h) pad_h = h;
	surf_t *n = heap_caps_calloc(1, sizeof(surf_t), MALLOC_CAP_SPIRAM);
	if (!n)
		return NULL;
	n->mem_size = ALIGN128((uint32_t)pad_w * b * pad_h);
	n->mem = heap_caps_aligned_calloc(128, 1, n->mem_size, MALLOC_CAP_SPIRAM);
	if (fmt == P4DOS_PIX_I8) {
		n->s.palette = heap_caps_malloc(256 * 4, MALLOC_CAP_SPIRAM);
		if (n->s.palette)
			default_palette(n->s.palette);
	}
	if (!n->mem || (fmt == P4DOS_PIX_I8 && !n->s.palette)) {
		heap_caps_free(n->mem);
		heap_caps_free(n->s.palette);
		heap_caps_free(n);
		return NULL;
	}
	n->s.size = sizeof(p4dos_surface_t);
	n->s.w = w;
	n->s.h = h;
	n->s.stride = pad_w * b;
	n->s.format = fmt;
	n->s.pixels = n->mem;
	n->s.clip_w = w;
	n->s.clip_h = h;
	n->magic = SURF_MAGIC;
	n->owner = proc_current();
	gfx_wb(n->mem, n->mem_size);   /* the zeros, before the PPA ever reads it */
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	n->next = s_list;
	s_list = n;
	xSemaphoreGiveRecursive(s_lock);
	return &n->s;
}

void gfx_surface_release(p4dos_surface_t *s)
{
	if (!gfx_valid(s))
		return;
	surf_t *n = (surf_t *)s;
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	for (surf_t **pp = &s_list; *pp; pp = &(*pp)->next)
		if (*pp == n) {
			*pp = n->next;
			break;
		}
	n->magic = 0;
	xSemaphoreGiveRecursive(s_lock);
	heap_caps_free(n->mem);
	heap_caps_free(n->s.palette);
	heap_caps_free(n);
}

p4dos_surface_t *gfx_new(int w, int h, int fmt)
{
	return gfx_surface_alloc(w, h, fmt, w, h);
}

static void close_locked(void);

void gfx_free(p4dos_surface_t *s)
{
	if (!gfx_valid(s))
		return;
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	if (s_open && s == &s_screen->s)
		close_locked();   /* freeing the screen surface ends graphics mode */
	else
		gfx_surface_release(s);
	xSemaphoreGiveRecursive(s_lock);
}

/* ---------------- drawing ---------------- */

/* clip a rectangle to the surface's clip rectangle; false if nothing is left */
static bool clip(const p4dos_surface_t *s, int *x, int *y, int *w, int *h)
{
	int cx = s->clip_x, cy = s->clip_y, cw = s->clip_w, ch = s->clip_h;
	if (cx < 0) { cw += cx; cx = 0; }
	if (cy < 0) { ch += cy; cy = 0; }
	if (cx + cw > s->w) cw = s->w - cx;
	if (cy + ch > s->h) ch = s->h - cy;
	int x0 = *x, y0 = *y, x1 = *x + *w, y1 = *y + *h;
	if (x0 < cx) x0 = cx;
	if (y0 < cy) y0 = cy;
	if (x1 > cx + cw) x1 = cx + cw;
	if (y1 > cy + ch) y1 = cy + ch;
	if (x1 <= x0 || y1 <= y0)
		return false;
	*x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
	return true;
}

static inline bool in_clip(const p4dos_surface_t *s, int x, int y)
{
	return x >= s->clip_x && y >= s->clip_y && x < s->clip_x + s->clip_w && y < s->clip_y + s->clip_h &&
	       x >= 0 && y >= 0 && x < s->w && y < s->h;
}

static void fill_sw(p4dos_surface_t *s, int x, int y, int w, int h, uint32_t v)
{
	const int b = bpp(s->format);
	uint8_t *row = (uint8_t *)s->pixels + (size_t)y * s->stride + x * b;
	for (int j = 0; j < h; j++, row += s->stride) {
		switch (s->format) {
		case P4DOS_PIX_I8: memset(row, v, w); break;
		case P4DOS_PIX_RGB565: {
			uint16_t *p = (uint16_t *)row;
			for (int i = 0; i < w; i++) p[i] = v;
			break;
		}
		case P4DOS_PIX_RGB888: {
			uint8_t *p = row;
			for (int i = 0; i < w; i++, p += 3) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; }
			break;
		}
		default: {
			uint32_t *p = (uint32_t *)row;
			for (int i = 0; i < w; i++) p[i] = v;
			break;
		}
		}
	}
}

static ppa_fill_color_mode_t fill_cm(uint32_t fmt)
{
	return fmt == P4DOS_PIX_RGB565 ? PPA_FILL_COLOR_MODE_RGB565 :
	       fmt == P4DOS_PIX_RGB888 ? PPA_FILL_COLOR_MODE_RGB888 : PPA_FILL_COLOR_MODE_ARGB8888;
}

static uint32_t surf_buf_size(const p4dos_surface_t *s)
{
	const surf_t *n = (const surf_t *)s;
	return n->mem ? n->mem_size : FB_SIZE;
}

void gfx_fill(p4dos_surface_t *s, int x, int y, int w, int h, uint32_t color)
{
	if (!gfx_valid(s) || !clip(s, &x, &y, &w, &h))
		return;
	if (s->format != P4DOS_PIX_I8 && w * h >= 4096 && h > 1 && s_fill) {
		/* the PPA: the rows it covers written back first (see the top) */
		gfx_wb((uint8_t *)s->pixels + (size_t)y * s->stride, (size_t)h * s->stride);
		ppa_fill_oper_config_t f = {
			.out = {
				.buffer = s->pixels, .buffer_size = surf_buf_size(s),
				.pic_w = s->stride / bpp(s->format), .pic_h = s->h,
				.block_offset_x = x, .block_offset_y = y, .fill_cm = fill_cm(s->format),
			},
			.fill_block_w = w, .fill_block_h = h,
			.mode = PPA_TRANS_MODE_BLOCKING,
		};
		f.fill_argb_color.val = color;
		if (ppa_do_fill(s_fill, &f) == ESP_OK)
			return;
	}
	fill_sw(s, x, y, w, h, pack(s->format, color));
}

void gfx_pixel(p4dos_surface_t *s, int x, int y, uint32_t color)
{
	if (gfx_valid(s) && in_clip(s, x, y))
		wr_raw(s, x, y, pack(s->format, color));
}

uint32_t gfx_getpixel(const p4dos_surface_t *s, int x, int y)
{
	if (!gfx_valid(s) || x < 0 || y < 0 || x >= s->w || y >= s->h)
		return 0;
	const uint32_t v = rd_raw(s, x, y);
	return s->format == P4DOS_PIX_I8 ? v : to_argb(s, v);
}

void gfx_line(p4dos_surface_t *s, int x0, int y0, int x1, int y1, uint32_t color)
{
	if (!gfx_valid(s))
		return;
	if (y0 == y1) {
		if (x1 < x0) { int t = x0; x0 = x1; x1 = t; }
		gfx_fill(s, x0, y0, x1 - x0 + 1, 1, color);
		return;
	}
	if (x0 == x1) {
		if (y1 < y0) { int t = y0; y0 = y1; y1 = t; }
		gfx_fill(s, x0, y0, 1, y1 - y0 + 1, color);
		return;
	}
	const uint32_t v = pack(s->format, color);
	const int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
	const int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
	int err = dx + dy;
	for (int n = 0; n < 65536; n++) {
		if (in_clip(s, x0, y0))
			wr_raw(s, x0, y0, v);
		if (x0 == x1 && y0 == y1)
			break;
		const int e2 = 2 * err;
		if (e2 >= dy) { err += dy; x0 += sx; }
		if (e2 <= dx) { err += dx; y0 += sy; }
	}
}

void gfx_rect(p4dos_surface_t *s, int x, int y, int w, int h, uint32_t color)
{
	if (w <= 0 || h <= 0)
		return;
	gfx_fill(s, x, y, w, 1, color);
	gfx_fill(s, x, y + h - 1, w, 1, color);
	gfx_fill(s, x, y + 1, 1, h - 2, color);
	gfx_fill(s, x + w - 1, y + 1, 1, h - 2, color);
}

void gfx_circle(p4dos_surface_t *s, int cx, int cy, int r, uint32_t color, int filled)
{
	if (!gfx_valid(s) || r < 0)
		return;
	const uint32_t v = pack(s->format, color);
	int x = r, y = 0, err = 1 - r;
	while (x >= y) {
		if (filled) {
			gfx_fill(s, cx - x, cy + y, 2 * x + 1, 1, color);
			gfx_fill(s, cx - x, cy - y, 2 * x + 1, 1, color);
			gfx_fill(s, cx - y, cy + x, 2 * y + 1, 1, color);
			gfx_fill(s, cx - y, cy - x, 2 * y + 1, 1, color);
		} else {
			const int px[8] = { cx + x, cx - x, cx + x, cx - x, cx + y, cx - y, cx + y, cx - y };
			const int py[8] = { cy + y, cy + y, cy - y, cy - y, cy + x, cy + x, cy - x, cy - x };
			for (int i = 0; i < 8; i++)
				if (in_clip(s, px[i], py[i]))
					wr_raw(s, px[i], py[i], v);
		}
		y++;
		if (err < 0)
			err += 2 * y + 1;
		else {
			x--;
			err += 2 * (y - x) + 1;
		}
	}
}

int gfx_text(p4dos_surface_t *s, int x, int y, const char *text, uint32_t fg, uint32_t bg, uint32_t font)
{
	if (!gfx_valid(s) || !text)
		return 0;
	const uint8_t *data;
	int fh;
	switch (font & 15) {
	case P4DOS_FONT_8x8: data = fontdata_8x8; fh = 8; break;
	case P4DOS_FONT_8x12: data = fontdata_8x12; fh = 12; break;
	default: data = fontdata_8x16; fh = 16; break;
	}
	int sc = (font >> 8) & 15;
	if (!sc)
		sc = 1;
	const bool opaque = font & P4DOS_TEXT_BG;
	const uint32_t vf = pack(s->format, fg), vb = pack(s->format, bg);
	const int x0 = x;
	int maxw = 0;
	for (const uint8_t *c = (const uint8_t *)text; *c; c++) {
		if (*c == '\n') {
			if (x - x0 > maxw) maxw = x - x0;
			x = x0;
			y += fh * sc;
			continue;
		}
		const uint8_t *g = &data[*c * fh];
		for (int r = 0; r < fh; r++) {
			const uint8_t bits = g[r];
			for (int b = 0; b < 8; b++) {
				const bool on = bits & (0x80 >> b);
				if (!on && !opaque)
					continue;
				if (sc == 1) {
					if (in_clip(s, x + b, y + r))
						wr_raw(s, x + b, y + r, on ? vf : vb);
				} else
					gfx_fill(s, x + b * sc, y + r * sc, sc, sc, on ? fg : bg);
			}
		}
		x += 8 * sc;
	}
	return (x - x0 > maxw ? x - x0 : maxw);
}

void gfx_blit(p4dos_surface_t *dst, int dx, int dy, const p4dos_surface_t *src, int sx, int sy,
                   int w, int h, uint32_t flags, uint32_t key)
{
	if (!gfx_valid(dst) || !gfx_valid(src) || w <= 0 || h <= 0)
		return;
	/* the source rectangle inside the source */
	if (sx < 0) { w += sx; dx -= sx; sx = 0; }
	if (sy < 0) { h += sy; dy -= sy; sy = 0; }
	if (sx + w > src->w) w = src->w - sx;
	if (sy + h > src->h) h = src->h - sy;
	if (w <= 0 || h <= 0)
		return;
	/* then the destination, moving the source edge that is cut (mirrored: the other one) */
	int cx = dx, cy = dy, cw = w, ch = h;
	if (!clip(dst, &cx, &cy, &cw, &ch))
		return;
	const bool fx = flags & P4DOS_BLIT_FLIPX, fy = flags & P4DOS_BLIT_FLIPY;
	sx += fx ? (dx + w) - (cx + cw) : cx - dx;
	sy += fy ? (dy + h) - (cy + ch) : cy - dy;
	dx = cx; dy = cy; w = cw; h = ch;

	const bool same = dst->format == src->format;
	if (same && !(flags & (P4DOS_BLIT_KEY | P4DOS_BLIT_FLIPX | P4DOS_BLIT_ALPHA))) {
		const int b = bpp(src->format);
		for (int j = 0; j < h; j++) {
			const int srow = fy ? sy + h - 1 - j : sy + j;
			memmove((uint8_t *)dst->pixels + (size_t)(dy + j) * dst->stride + dx * b,
			        (const uint8_t *)src->pixels + (size_t)srow * src->stride + sx * b, (size_t)w * b);
		}
		return;
	}
	const uint32_t kraw = pack(src->format, key);
	const bool alpha = (flags & P4DOS_BLIT_ALPHA) && src->format == P4DOS_PIX_ARGB8888;
	if (same && !alpha && src->format != P4DOS_PIX_RGB888) {
		/* sprites: typed loops */
		const bool keyed = flags & P4DOS_BLIT_KEY;
		const int step = fx ? -1 : 1;
		for (int j = 0; j < h; j++) {
			const int srow = fy ? sy + h - 1 - j : sy + j;
			const int s0 = fx ? sx + w - 1 : sx;
			#define SPRITE_ROW(T) do { \
				const T *sp = (const T *)((const uint8_t *)src->pixels + (size_t)srow * src->stride) + s0; \
				T *dp = (T *)((uint8_t *)dst->pixels + (size_t)(dy + j) * dst->stride) + dx; \
				const T k = (T)kraw; \
				if (keyed) { for (int i = 0; i < w; i++, sp += step) if (*sp != k) dp[i] = *sp; } \
				else { for (int i = 0; i < w; i++, sp += step) dp[i] = *sp; } \
			} while (0)
			switch (src->format) {
			case P4DOS_PIX_I8: SPRITE_ROW(uint8_t); break;
			case P4DOS_PIX_RGB565: SPRITE_ROW(uint16_t); break;
			default: SPRITE_ROW(uint32_t); break;
			}
			#undef SPRITE_ROW
		}
		return;
	}
	for (int j = 0; j < h; j++) {
		const int srow = fy ? sy + h - 1 - j : sy + j;
		for (int i = 0; i < w; i++) {
			const int scol = fx ? sx + w - 1 - i : sx + i;
			const uint32_t raw = rd_raw(src, scol, srow);
			if ((flags & P4DOS_BLIT_KEY) && raw == kraw)
				continue;
			if (same && !alpha) {
				wr_raw(dst, dx + i, dy + j, raw);
				continue;
			}
			uint32_t c = to_argb(src, raw);
			if (alpha) {
				const uint32_t a = c >> 24;
				if (!a)
					continue;
				if (a < 255) {
					const uint32_t d = to_argb(dst, rd_raw(dst, dx + i, dy + j));
					uint32_t r = (((c >> 16) & 255) * a + ((d >> 16) & 255) * (255 - a)) / 255;
					uint32_t g = (((c >> 8) & 255) * a + ((d >> 8) & 255) * (255 - a)) / 255;
					uint32_t b = ((c & 255) * a + (d & 255) * (255 - a)) / 255;
					c = 0xFF000000u | r << 16 | g << 8 | b;
				}
			}
			wr_raw(dst, dx + i, dy + j, dst->format == P4DOS_PIX_I8 ? nearest(dst->palette, c) : pack(dst->format, c));
		}
	}
}

/* ---------------- PPA: scale/rotate/mirror and blend ---------------- */

static ppa_srm_color_mode_t srm_cm(uint32_t fmt)
{
	return fmt == P4DOS_PIX_RGB565 ? PPA_SRM_COLOR_MODE_RGB565 :
	       fmt == P4DOS_PIX_RGB888 ? PPA_SRM_COLOR_MODE_RGB888 : PPA_SRM_COLOR_MODE_ARGB8888;
}

/* I8 block to RGB565 for the PPA, in a buffer kept for the next time */
static const uint16_t *i8_to_565(const p4dos_surface_t *s, int sx, int sy, int w, int h)
{
	const uint32_t need = ALIGN128((uint32_t)w * h * 2);
	if (need > s_conv_size) {
		heap_caps_free(s_conv);
		s_conv = heap_caps_aligned_alloc(128, need, MALLOC_CAP_SPIRAM);
		s_conv_size = s_conv ? need : 0;
		if (!s_conv)
			return NULL;
	}
	uint16_t lut[256];
	for (int i = 0; i < 256; i++)
		lut[i] = pack(P4DOS_PIX_RGB565, s->palette[i]);
	uint16_t *o = s_conv;
	for (int j = 0; j < h; j++) {
		const uint8_t *p = (const uint8_t *)s->pixels + (size_t)(sy + j) * s->stride + sx;
		for (int i = 0; i < w; i++)
			*o++ = lut[p[i]];
	}
	return s_conv;
}

static float quant16(float f)
{
	f = (float)(int)(f * 16.0f) / 16.0f;
	return f < 1.0f / 16 ? 1.0f / 16 : (f > 255.0f ? 255.0f : f);
}

/* the PPA call shared by gfx_stretch and gfx_present */
static int srm(void *out, uint32_t out_size, int out_pic_w, int out_pic_h, uint32_t out_fmt, int ox, int oy,
               const void *in, int in_pic_w, int in_pic_h, uint32_t in_fmt, int bx, int by, int bw, int bh,
               float scx, float scy, int rot, bool mx, bool my)
{
	ppa_srm_oper_config_t c = {
		.in = {
			.buffer = in, .pic_w = in_pic_w, .pic_h = in_pic_h, .block_w = bw, .block_h = bh,
			.block_offset_x = bx, .block_offset_y = by, .srm_cm = srm_cm(in_fmt),
		},
		.out = {
			.buffer = out, .buffer_size = out_size, .pic_w = out_pic_w, .pic_h = out_pic_h,
			.block_offset_x = ox, .block_offset_y = oy, .srm_cm = srm_cm(out_fmt),
		},
		.rotation_angle = (ppa_srm_rotation_angle_t)rot,
		.scale_x = scx, .scale_y = scy, .mirror_x = mx, .mirror_y = my,
		.alpha_update_mode = PPA_ALPHA_NO_CHANGE,
		.mode = PPA_TRANS_MODE_BLOCKING,
	};
	return ppa_do_scale_rotate_mirror(s_srm, &c) == ESP_OK ? 0 : -P4DOS_EINVAL;
}

int gfx_stretch(p4dos_surface_t *dst, int dx, int dy, int dw, int dh, const p4dos_surface_t *src, int sx, int sy,
                     int sw, int sh, uint32_t flags)
{
	if (!gfx_valid(dst) || !gfx_valid(src) || dst->format == P4DOS_PIX_I8 || dw <= 0 || dh <= 0 || sw <= 0 ||
	    sh <= 0 || sx < 0 || sy < 0 || sx + sw > src->w || sy + sh > src->h || !s_srm)
		return -P4DOS_EINVAL;
	const int rot = (flags >> 4) & 3;
	const bool turned = rot & 1;
	float scx = quant16((float)dw / (turned ? sh : sw)), scy = quant16((float)dh / (turned ? sw : sh));
	/* the destination clip: cut the source as well (not turned only) */
	/* the PPA scales in steps of 1/16: the block may come out a little smaller than asked,
	 * and is then centred in the rectangle */
	const int ow = (int)((turned ? sh : sw) * scx), oh = (int)((turned ? sw : sh) * scy);
	if (ow < dw) { dx += (dw - ow) / 2; dw = ow; }
	if (oh < dh) { dy += (dh - oh) / 2; dh = oh; }
	int cx = dx, cy = dy, cw = dw, ch = dh;
	if (!clip(dst, &cx, &cy, &cw, &ch))
		return 0;
	if (cx != dx || cy != dy || cw != dw || ch != dh) {
		if (rot)
			return -P4DOS_EINVAL;
		const bool fx = flags & P4DOS_BLIT_FLIPX, fy = flags & P4DOS_BLIT_FLIPY;
		const int l = (int)((cx - dx) / scx), r = (int)(((dx + dw) - (cx + cw)) / scx);
		const int t = (int)((cy - dy) / scy), b = (int)(((dy + dh) - (cy + ch)) / scy);
		sx += fx ? r : l;
		sw -= l + r;
		sy += fy ? b : t;
		sh -= t + b;
		if (sw <= 0 || sh <= 0)
			return 0;
	}
	const void *in = src->pixels;
	int in_w = src->stride / bpp(src->format), in_h = src->h;
	uint32_t in_fmt = src->format;
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	if (src->format == P4DOS_PIX_I8) {
		in = i8_to_565(src, sx, sy, sw, sh);
		if (!in) {
			xSemaphoreGiveRecursive(s_lock);
			return -P4DOS_ENOMEM;
		}
		in_w = sw; in_h = sh; sx = 0; sy = 0;
		in_fmt = P4DOS_PIX_RGB565;
	}
	/* written back: the rows the PPA writes (see the top) */
	gfx_wb((uint8_t *)dst->pixels + (size_t)cy * dst->stride, (size_t)ch * dst->stride);
	const int r = srm(dst->pixels, surf_buf_size(dst), dst->stride / bpp(dst->format), dst->h, dst->format, cx, cy,
	                  in, in_w, in_h, in_fmt, sx, sy, sw, sh, scx, scy, rot,
	                  flags & P4DOS_BLIT_FLIPX, flags & P4DOS_BLIT_FLIPY);
	xSemaphoreGiveRecursive(s_lock);
	return r;
}

static ppa_blend_color_mode_t blend_cm(uint32_t fmt)
{
	return fmt == P4DOS_PIX_RGB565 ? PPA_BLEND_COLOR_MODE_RGB565 :
	       fmt == P4DOS_PIX_RGB888 ? PPA_BLEND_COLOR_MODE_RGB888 : PPA_BLEND_COLOR_MODE_ARGB8888;
}

int gfx_blend(p4dos_surface_t *dst, int dx, int dy, const p4dos_surface_t *src, int sx, int sy, int w, int h,
                   int alpha)
{
	if (!gfx_valid(dst) || !gfx_valid(src) || dst->format == P4DOS_PIX_I8 || src->format == P4DOS_PIX_I8 || !s_blend)
		return -P4DOS_EINVAL;
	if (sx < 0) { w += sx; dx -= sx; sx = 0; }
	if (sy < 0) { h += sy; dy -= sy; sy = 0; }
	if (sx + w > src->w) w = src->w - sx;
	if (sy + h > src->h) h = src->h - sy;
	int cx = dx, cy = dy, cw = w, ch = h;
	if (w <= 0 || h <= 0 || !clip(dst, &cx, &cy, &cw, &ch))
		return 0;
	sx += cx - dx;
	sy += cy - dy;
	if (alpha <= 0)
		return 0;
	if (alpha > 255)
		alpha = 255;
	gfx_wb((uint8_t *)dst->pixels + (size_t)cy * dst->stride, (size_t)ch * dst->stride);
	ppa_blend_oper_config_t c = {
		.in_bg = {
			.buffer = dst->pixels, .pic_w = dst->stride / bpp(dst->format), .pic_h = dst->h,
			.block_w = cw, .block_h = ch, .block_offset_x = cx, .block_offset_y = cy, .blend_cm = blend_cm(dst->format),
		},
		.in_fg = {
			.buffer = src->pixels, .pic_w = src->stride / bpp(src->format), .pic_h = src->h,
			.block_w = cw, .block_h = ch, .block_offset_x = sx, .block_offset_y = sy, .blend_cm = blend_cm(src->format),
		},
		.out = {
			.buffer = dst->pixels, .buffer_size = surf_buf_size(dst), .pic_w = dst->stride / bpp(dst->format),
			.pic_h = dst->h, .block_offset_x = cx, .block_offset_y = cy, .blend_cm = blend_cm(dst->format),
		},
		.bg_alpha_update_mode = PPA_ALPHA_FIX_VALUE, .bg_alpha_fix_val = 255,
		.mode = PPA_TRANS_MODE_BLOCKING,
	};
	if (src->format != P4DOS_PIX_ARGB8888) {
		c.fg_alpha_update_mode = PPA_ALPHA_FIX_VALUE;
		c.fg_alpha_fix_val = alpha;
	} else if (alpha < 255) {
		c.fg_alpha_update_mode = PPA_ALPHA_SCALE;
		c.fg_alpha_scale_ratio = alpha / 256.0f;
	}
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	const esp_err_t e = ppa_do_blend(s_blend, &c);
	xSemaphoreGiveRecursive(s_lock);
	return e == ESP_OK ? 0 : -P4DOS_EINVAL;
}

/* ---------------- the graphics screen ----------------
 * Up to three frame buffers: the one on screen (s_front), the one queued to show from the next
 * frame (s_pending), and a free one the PPA (or a DIRECT program) draws the next picture into
 * while the queued one waits for the vertical blank. One picture is queued at a time, so the
 * pictures go out at 60 Hz at most, none dropped. */

static portMUX_TYPE s_flip_mux = portMUX_INITIALIZER_UNLOCKED;
static int s_nfb;

static bool IRAM_ATTR on_frame(esp_lcd_panel_handle_t panel, esp_lcd_dpi_panel_event_data_t *ed, void *ctx)
{
	BaseType_t woke = pdFALSE;
	s_frame++;
	xSemaphoreGiveFromISR(s_vsync_sem, &woke);
	portENTER_CRITICAL_ISR(&s_flip_mux);
	if (s_pending) {
		/* the DMA has just started this frame from the queued buffer */
		s_front = s_pending;
		s_pending = NULL;
		xSemaphoreGiveFromISR(s_flip_sem, &woke);
	}
	portEXIT_CRITICAL_ISR(&s_flip_mux);
	return woke == pdTRUE;
}

static void wait_pending(void)
{
	for (int i = 0; s_pending && i < 10; i++)
		xSemaphoreTake(s_flip_sem, pdMS_TO_TICKS(20));
	if (s_pending) {   /* no frame events (HDMI stopped?): carry on */
		s_front = s_pending;
		s_pending = NULL;
	}
}

/* a buffer neither on screen nor queued (waits for one with two buffers) */
static uint8_t *free_buf(void)
{
	for (;;) {
		for (int i = 0; i < s_nfb; i++)
			if (s_fbs[i] != s_front && s_fbs[i] != s_pending)
				return s_fbs[i];
		wait_pending();
	}
}

/* queue fb to show from the next frame */
static void flip(uint8_t *fb)
{
	wait_pending();
	xSemaphoreTake(s_flip_sem, 0);
	portENTER_CRITICAL(&s_flip_mux);
	esp_lcd_panel_draw_bitmap(s_panel, 0, 0, SCR_W, 1, fb);   /* in a frame buffer: only switches */
	s_pending = fb;
	portEXIT_CRITICAL(&s_flip_mux);
}

static void black(uint8_t *fb)
{
	memset(fb, 0, FB_SIZE);
	gfx_wb(fb, FB_SIZE);
}

static void drop_screen(void)
{
	surf_t *sc = s_screen;
	s_screen = NULL;
	if (sc) {
		if (!sc->mem)
			sc->s.pixels = NULL;   /* the display memory: not freed */
		gfx_surface_release(&sc->s);
	}
}

static void close_locked(void)
{
	if (!s_open)
		return;
	wait_pending();
	drop_screen();
	s_open = false;
	heap_caps_free(s_conv);
	s_conv = NULL;
	s_conv_size = 0;
	/* back to the text buffer */
	black(s_fbs[0]);
	if (s_front != s_fbs[0]) {
		flip(s_fbs[0]);
		wait_pending();
	}
	con_gfx_release();
}

p4dos_surface_t *gfx_open(int w, int h, int fmt, uint32_t flags)
{
	if (!s_panel || s_nfb < 2 || !s_srm)
		return NULL;
	if (!fmt)
		fmt = P4DOS_PIX_RGB565;
	if (!w || !h) {
		w = SCR_W;
		h = SCR_H;
	}
	const bool direct = flags & P4DOS_GFX_DIRECT;
	if (!bpp(fmt) || w < 8 || h < 8 || w > 4096 || h > 4096 ||
	    (direct && (w != SCR_W || h != SCR_H || fmt != P4DOS_PIX_RGB888)))
		return NULL;
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	if (s_open) {
		wait_pending();
		drop_screen();
	} else {
		con_gfx_take();   /* the console stops drawing */
		black(s_fbs[1]);
		flip(s_fbs[1]);
		wait_pending();
		black(s_fbs[0]);
		if (s_nfb > 2)
			black(s_fbs[2]);
		s_open = true;
	}
	surf_t *sc;
	if (direct) {
		sc = heap_caps_calloc(1, sizeof(surf_t), MALLOC_CAP_SPIRAM);
		if (sc) {
			sc->s.size = sizeof(p4dos_surface_t);
			sc->s.w = SCR_W;
			sc->s.h = SCR_H;
			sc->s.stride = SCR_W * 3;
			sc->s.format = P4DOS_PIX_RGB888;
			sc->s.pixels = free_buf();
			sc->s.clip_w = SCR_W;
			sc->s.clip_h = SCR_H;
			sc->magic = SURF_MAGIC;
			sc->owner = proc_current();
			sc->next = s_list;
			s_list = sc;
		}
	} else
		sc = (surf_t *)gfx_surface_alloc(w, h, fmt, w, h);
	if (!sc) {
		close_locked();
		xSemaphoreGiveRecursive(s_lock);
		return NULL;
	}
	s_screen = sc;
	s_flags = flags;
	s_gfx_owner = proc_current();
	/* placement: square pixels, centred, unless STRETCH */
	const bool turned = (flags >> 4) & 1;
	const int ew = turned ? h : w, eh = turned ? w : h;
	float fx = (float)SCR_W / ew, fy = (float)SCR_H / eh;
	if (!(flags & P4DOS_GFX_STRETCH))
		fx = fy = fx < fy ? fx : fy;
	if (flags & P4DOS_GFX_INTEGER) {
		if (fx >= 1) fx = (int)fx;
		if (fy >= 1) fy = (int)fy;
	}
	s_scale_x = quant16(fx);
	s_scale_y = quant16(fy);
	int ow = (int)(ew * s_scale_x), oh = (int)(eh * s_scale_y);
	if (ow > SCR_W) ow = SCR_W;
	if (oh > SCR_H) oh = SCR_H;
	s_ox = (SCR_W - ow) / 2;
	s_oy = (SCR_H - oh) / 2;
	xSemaphoreGiveRecursive(s_lock);
	return &sc->s;
}

void gfx_close(void)
{
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	close_locked();
	xSemaphoreGiveRecursive(s_lock);
}

uint32_t gfx_present(void)
{
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	if (!s_open || !s_screen) {
		xSemaphoreGiveRecursive(s_lock);
		return s_frame;
	}
	p4dos_surface_t *s = &s_screen->s;
	if (!s_screen->mem) {
		/* DIRECT: the program drew in a free buffer */
		gfx_wb(s->pixels, FB_SIZE);
		flip(s->pixels);
		s->pixels = free_buf();
	} else {
		const void *in = s->pixels;
		int in_w = s->stride / bpp(s->format);
		uint32_t fmt = s->format;
		if (fmt == P4DOS_PIX_I8) {
			in = i8_to_565(s, 0, 0, s->w, s->h);
			in_w = s->w;
			fmt = P4DOS_PIX_RGB565;
		}
		if (in) {
			uint8_t *b = free_buf();
			srm(b, FB_SIZE, SCR_W, SCR_H, P4DOS_PIX_RGB888, s_ox, s_oy, in, in_w, s->h, fmt, 0, 0, s->w, s->h,
			    s_scale_x, s_scale_y, (s_flags >> 4) & 3, false, false);
			flip(b);
		}
	}
	const uint32_t f = s_frame;
	xSemaphoreGiveRecursive(s_lock);
	return f;
}

uint32_t gfx_vsync(void)
{
	xSemaphoreTake(s_vsync_sem, 0);
	xSemaphoreTake(s_vsync_sem, pdMS_TO_TICKS(100));
	return s_frame;
}

/* a copy of the picture on screen (screenshots): no swap while copying */
bool gfx_snapshot(uint8_t *dst)
{
	if (!s_front)
		return false;
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	wait_pending();
	memcpy(dst, s_front, FB_SIZE);
	xSemaphoreGiveRecursive(s_lock);
	return true;
}

/* the program ended: its surfaces go, and graphics mode if it was its */
void gfx_proc_end(proc_t *p)
{
	if (!s_lock)
		return;
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	if (s_open && s_gfx_owner == p)
		close_locked();
	for (;;) {
		surf_t *n = s_list;
		while (n && n->owner != p)
			n = n->next;
		if (!n)
			break;
		gfx_surface_release(&n->s);
	}
	xSemaphoreGiveRecursive(s_lock);
}

void gfx_init(void)
{
	s_lock = xSemaphoreCreateRecursiveMutex();
	s_vsync_sem = xSemaphoreCreateBinary();
	s_flip_sem = xSemaphoreCreateBinary();
	ppa_client_config_t c = { .oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 1 };
	if (ppa_register_client(&c, &s_srm) != ESP_OK)
		s_srm = NULL;
	c.oper_type = PPA_OPERATION_BLEND;
	if (ppa_register_client(&c, &s_blend) != ESP_OK)
		s_blend = NULL;
	c.oper_type = PPA_OPERATION_FILL;
	c.data_burst_length = PPA_DATA_BURST_LENGTH_16;   /* a fill only writes: shorter bursts leave the display its share */
	if (ppa_register_client(&c, &s_fill) != ESP_OK)
		s_fill = NULL;
	if (!con_display(&s_panel, s_fbs) || !s_fbs[1]) {
		ESP_LOGW(TAG, "no second frame buffer: no graphics mode");
		return;
	}
	s_nfb = s_fbs[2] ? 3 : 2;
	s_front = s_fbs[0];
	esp_lcd_dpi_panel_event_callbacks_t cbs = { .on_frame_buf_complete = on_frame };
	esp_lcd_dpi_panel_register_event_callbacks(s_panel, &cbs, NULL);
}
