/*
 * P4-DOS console: text in code page 437 on HDMI 1280x720, mirrored on the USB serial port
 * (COM7) with ANSI colours and UTF-8, and a key queue fed by the USB keyboard and the serial
 * port (ANSI escape sequences and UTF-8 translated to P4-DOS key codes).
 *
 * Text modes (con_set_mode): 0 80x25, cells 16x28 (the VGA 8x16 font, rows 1-14 drawn twice as
 * tall and twice as wide); 1 160x45, the 8x16 font as it is; 2 160x60, an 8x12 font; 3 160x80,
 * an 8x8 font in 8x9 cells (a blank row between text rows).
 */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_mipi_dsi.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "driver/usb_serial_jtag.h"
#include "esp_async_memcpy.h"
#include "esp_attr.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "font_8x16.h"
#include "font_8x8.h"
#include "bios.h"
#include "usb_hid.h"

static const char *TAG = "console";

#define MAX_COLS    160
#define MAX_ROWS    90
#define SCR_W       1280
#define SCR_H       720
#define BPP         3

typedef struct { uint8_t cols, rows, cell_w, cell_h, font_h; const uint8_t *font; } con_mode_t;
static const con_mode_t s_modes[CON_MODES] = {
	{ 80, 25, 16, 28, 16, fontdata_8x16 },
	{ 160, 45, 8, 16, 16, fontdata_8x16 },
	{ 160, 60, 8, 12, 12, fontdata_8x12 },
	{ 160, 80, 8, 9, 8, fontdata_8x8 },
};
static int s_mode;
static int COLS = 80, ROWS = 25, CELL_W = 16, CELL_H = 28, TOP = (SCR_H - 25 * 28) / 2;
#define ROW_BYTES   (SCR_W * BPP * CELL_H)

static uint8_t (*s_chr)[MAX_COLS];   /* PSRAM, MAX_ROWS rows */
static uint8_t (*s_att)[MAX_COLS];
static SemaphoreHandle_t s_render_lock;   /* the render task against a mode change */
static int s_x, s_y;
static uint8_t s_attr = P4DOS_ATTR(P4DOS_LIGHTGRAY, P4DOS_BLACK);
static volatile bool s_cursor_on = true;
static volatile int s_mcx = -1, s_mcy = -1;   /* the mouse pointer cell (mouse.c) */
static uint32_t s_dirty[3];   /* a bit per row */
/* Scrolling: the text moves at once, the frame buffer later in the render task, by DMA
 * (AXI GDMA, PSRAM to PSRAM) and not by drawing every row again: that took ~100 ms of CPU. */
static volatile int s_scroll_pending;   /* rows the frame buffer has to move up */
static async_memcpy_handle_t s_mcp;
static SemaphoreHandle_t s_mcp_done;
static SemaphoreHandle_t s_lock;
static QueueHandle_t s_keys;
static uint8_t *s_fb, *s_fb2, *s_fb3;   /* 2 and 3: graphics mode (gfx.c) */
static esp_lcd_panel_handle_t s_panel;
static volatile bool s_gfx;        /* graphics mode: the renderer leaves the screen alone */
static bool s_hdmi;
static bool s_serial_echo = true;
static uint8_t s_serial_attr = 0xFF;   /* attribute last sent as SGR */

/* CGA palette, as B, G, R bytes */
static const uint8_t s_pal[16][3] = {
	{ 0x00, 0x00, 0x00 }, { 0xAA, 0x00, 0x00 }, { 0x00, 0xAA, 0x00 }, { 0xAA, 0xAA, 0x00 },
	{ 0x00, 0x00, 0xAA }, { 0xAA, 0x00, 0xAA }, { 0x00, 0x55, 0xAA }, { 0xAA, 0xAA, 0xAA },
	{ 0x55, 0x55, 0x55 }, { 0xFF, 0x55, 0x55 }, { 0x55, 0xFF, 0x55 }, { 0xFF, 0xFF, 0x55 },
	{ 0x55, 0x55, 0xFF }, { 0xFF, 0x55, 0xFF }, { 0x55, 0xFF, 0xFF }, { 0xFF, 0xFF, 0xFF },
};

/* CP437 0x80-0xFF to Unicode */
static const uint16_t s_cp437[128] = {
	0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
	0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
	0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
	0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
	0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
	0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
	0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
	0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};

/* ---------------- serial mirror ---------------- */

#define SER_BUF 256
static char s_ser[SER_BUF];
static int s_ser_len;

static void ser_flush(void)
{
	if (s_ser_len && usb_serial_jtag_is_connected())
		usb_serial_jtag_write_bytes(s_ser, s_ser_len, 0);   /* never wait: nobody may be reading COM7 */
	s_ser_len = 0;
}

static void ser_put(const char *s, int n)
{
	if (!s_serial_echo)
		return;
	while (n > 0) {
		int k = SER_BUF - s_ser_len;
		if (k > n)
			k = n;
		memcpy(s_ser + s_ser_len, s, k);
		s_ser_len += k;
		s += k;
		n -= k;
		if (s_ser_len == SER_BUF)
			ser_flush();
	}
}

static void ser_attr(uint8_t a)
{
	static const uint8_t ansi[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };   /* CGA -> ANSI order */
	if (a == s_serial_attr)
		return;
	s_serial_attr = a;
	char buf[24];
	const int fg = a & 15, bg = (a >> 4) & 7;
	int n = snprintf(buf, sizeof(buf), "\x1b[0;%d;%dm", (fg & 8 ? 90 : 30) + ansi[fg & 7], 40 + ansi[bg]);
	ser_put(buf, n);
}

static void ser_char(uint8_t c)
{
	if (c < 0x80 && c >= 0x20) {
		ser_put((const char *)&c, 1);
		return;
	}
	/* CP437 graphics below 0x20 that full-screen programs use: arrows, triangles, paragraph */
	static const uint16_t low[32] = {
		' ', 0x263A, 0x263B, 0x2665, 0x2666, 0x2663, 0x2660, 0x2022, 0x25D8, 0x25CB, 0x25D9, 0x2642,
		0x2640, 0x266A, 0x266B, 0x263C, 0x25BA, 0x25C4, 0x2195, 0x203C, 0x00B6, 0x00A7, 0x25AC, 0x21A8,
		0x2191, 0x2193, 0x2192, 0x2190, 0x221F, 0x2194, 0x25B2, 0x25BC,
	};
	uint16_t u = c >= 0x80 ? s_cp437[c - 0x80] : low[c];
	char b[3];
	if (u < 0x800) {
		b[0] = 0xC0 | (u >> 6);
		b[1] = 0x80 | (u & 0x3F);
		ser_put(b, 2);
	} else {
		b[0] = 0xE0 | (u >> 12);
		b[1] = 0x80 | ((u >> 6) & 0x3F);
		b[2] = 0x80 | (u & 0x3F);
		ser_put(b, 3);
	}
}

/* ---------------- screen ---------------- */

static inline void mark(int row)
{
	__atomic_or_fetch(&s_dirty[row >> 5], 1u << (row & 31), __ATOMIC_RELAXED);
}

static void mark_all(void)
{
	for (int i = 0; i < 3; i++)
		__atomic_store_n(&s_dirty[i], 0xFFFFFFFFu, __ATOMIC_RELAXED);
}

static void scroll_up(void)
{
	/* the render task must not be between reading the dirty rows and drawing them */
	const bool locked = s_render_lock && xSemaphoreTake(s_render_lock, portMAX_DELAY);
	memmove(s_chr[0], s_chr[1], (size_t)(ROWS - 1) * MAX_COLS);
	memmove(s_att[0], s_att[1], (size_t)(ROWS - 1) * MAX_COLS);
	memset(s_chr[ROWS - 1], ' ', COLS);
	memset(s_att[ROWS - 1], s_attr, COLS);
	if (s_mcp && !s_gfx && s_scroll_pending < ROWS) {
		/* the rows to draw again move up with the text; the new bottom row is drawn */
		uint32_t d[3];
		for (int i = 0; i < 3; i++)
			d[i] = __atomic_load_n(&s_dirty[i], __ATOMIC_RELAXED);
		for (int i = 0; i < 3; i++) {
			uint32_t v = d[i] >> 1;
			if (i < 2 && (d[i + 1] & 1))
				v |= 0x80000000u;
			__atomic_store_n(&s_dirty[i], v, __ATOMIC_RELAXED);
		}
		mark(ROWS - 1);
		s_scroll_pending++;
	} else
		mark_all();
	if (locked)
		xSemaphoreGive(s_render_lock);
}

static void newline(void)
{
	s_x = 0;
	if (++s_y >= ROWS) {
		s_y = ROWS - 1;
		scroll_up();
	}
}

static void put_raw(uint8_t c)
{
	s_chr[s_y][s_x] = c;
	s_att[s_y][s_x] = s_attr;
	mark(s_y);
	ser_attr(s_attr);
	ser_char(c);
	if (++s_x >= COLS) {
		/* the serial terminal wraps by itself */
		s_x = 0;
		if (++s_y >= ROWS) {
			s_y = ROWS - 1;
			scroll_up();
		}
	}
}

static void put_char(uint8_t c)
{
	switch (c) {
	case '\n':
		mark(s_y);
		newline();
		ser_put("\r\n", 2);
		break;
	case '\r':
		mark(s_y);
		s_x = 0;
		ser_put("\r", 1);
		break;
	case '\b':
		mark(s_y);
		if (s_x > 0)
			s_x--;
		else if (s_y > 0) {
			s_y--;
			s_x = COLS - 1;
		}
		ser_put("\b", 1);
		break;
	case '\t':
		do
			put_raw(' ');
		while (s_x & 7);
		break;
	case '\a':
		ser_put("\a", 1);
		snd_tone(880, 120, 40);
		break;
	case 0:
		break;
	default:
		put_raw(c);
		break;
	}
}

void con_write(const char *s, uint32_t len)
{
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	for (uint32_t i = 0; i < len; i++)
		put_char((uint8_t)s[i]);
	mark(s_y);
	ser_flush();
	xSemaphoreGiveRecursive(s_lock);
}

void con_puts(const char *s)
{
	con_write(s, strlen(s));
}

void con_printf(const char *fmt, ...)
{
	char buf[256];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n > (int)sizeof(buf) - 1)
		n = sizeof(buf) - 1;
	if (n > 0)
		con_write(buf, n);
}

void con_clear(void)
{
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	memset(s_chr, ' ', (size_t)MAX_ROWS * MAX_COLS);
	memset(s_att, s_attr, (size_t)MAX_ROWS * MAX_COLS);
	s_x = s_y = 0;
	mark_all();
	s_serial_attr = 0xFF;
	ser_attr(s_attr);
	ser_put("\x1b[2J\x1b[H", 7);
	ser_flush();
	xSemaphoreGiveRecursive(s_lock);
}

void con_gotoxy(int x, int y)
{
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x >= COLS) x = COLS - 1;
	if (y >= ROWS) y = ROWS - 1;
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	mark(s_y);
	s_x = x;
	s_y = y;
	mark(s_y);
	char buf[16];
	int n = snprintf(buf, sizeof(buf), "\x1b[%d;%dH", y + 1, x + 1);
	ser_put(buf, n);
	ser_flush();
	xSemaphoreGiveRecursive(s_lock);
}

/* Full-screen output: cells written in place, the cursor neither moved nor scrolled. */
static void ser_goto(int x, int y)
{
	char buf[16];
	int n = snprintf(buf, sizeof(buf), "\x1b[%d;%dH", y + 1, x + 1);
	ser_put(buf, n);
}

void con_putcells(int x, int y, const char *s, int n, uint8_t attr)
{
	if (y < 0 || y >= ROWS || x >= COLS)
		return;
	if (x < 0) {
		s -= x;
		n += x;
		x = 0;
	}
	if (n > COLS - x)
		n = COLS - x;
	if (n <= 0)
		return;
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	memcpy(&s_chr[y][x], s, n);
	memset(&s_att[y][x], attr, n);
	mark(y);
	if (s_serial_echo) {
		ser_goto(x, y);
		ser_attr(attr);
		for (int i = 0; i < n; i++)
			ser_char((uint8_t)s[i]);
		ser_goto(s_x, s_y);
		ser_flush();
	}
	xSemaphoreGiveRecursive(s_lock);
}

void con_attr_rect(int x, int y, int w, int h, uint8_t attr)
{
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	for (int r = y; r < y + h; r++) {
		if (r < 0 || r >= ROWS)
			continue;
		int x0 = x < 0 ? 0 : x, x1 = x + w > COLS ? COLS : x + w;
		if (x0 >= x1)
			continue;
		memset(&s_att[r][x0], attr, x1 - x0);
		mark(r);
		if (s_serial_echo) {
			ser_goto(x0, r);
			ser_attr(attr);
			for (int c = x0; c < x1; c++)
				ser_char(s_chr[r][c]);
		}
	}
	if (s_serial_echo) {
		ser_goto(s_x, s_y);
		ser_flush();
	}
	xSemaphoreGiveRecursive(s_lock);
}

void con_getxy(int *x, int *y)
{
	if (x) *x = s_x;
	if (y) *y = s_y;
}

void con_setattr(uint8_t attr) { s_attr = attr; }
uint8_t con_getattr(void) { return s_attr; }

void con_size(int *cols, int *rows)
{
	if (cols) *cols = COLS;
	if (rows) *rows = ROWS;
}

int con_get_mode(void) { return s_mode; }

/* Text mode 0-2 (see the top of the file); the screen is cleared. */
int con_set_mode(int mode)
{
	if (mode < 0 || mode >= CON_MODES)
		return -1;
	xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
	if (s_render_lock)
		xSemaphoreTake(s_render_lock, portMAX_DELAY);
	const con_mode_t *m = &s_modes[mode];
	s_mode = mode;
	COLS = m->cols;
	ROWS = m->rows;
	CELL_W = m->cell_w;
	CELL_H = m->cell_h;
	TOP = (SCR_H - ROWS * CELL_H) / 2;
	s_scroll_pending = 0;      /* the screen is cleared and drawn again */
	if (s_fb) {
		memset(s_fb, 0, SCR_W * SCR_H * BPP);
		esp_cache_msync(s_fb, SCR_W * SCR_H * BPP, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
	}
	if (s_render_lock)
		xSemaphoreGive(s_render_lock);
	/* a terminal that takes the xterm resize request follows the mode */
	char buf[24];
	int n = snprintf(buf, sizeof(buf), "\x1b[8;%d;%dt", ROWS, COLS);
	ser_put(buf, n);
	con_clear();
	xSemaphoreGiveRecursive(s_lock);
	s_mcx = s_mcy = -1;
	mouse_screen_changed();
	return 0;
}

void con_mouse_cursor(int col, int row)
{
	const int oc = s_mcx, orow = s_mcy;
	if (col == oc && row == orow)
		return;
	if (row < 0 || col < 0 || row >= ROWS || col >= COLS)
		col = row = -1;
	s_mcx = col;
	s_mcy = row;
	if (orow >= 0 && orow < ROWS)
		mark(orow);
	if (row >= 0)
		mark(row);
}

void con_cell_at(int px, int py, int *col, int *row)
{
	int c = px / (SCR_W / COLS), r = (py - TOP) / CELL_H;
	if (py < TOP) r = 0;
	if (c < 0) c = 0;
	if (c >= COLS) c = COLS - 1;
	if (r < 0) r = 0;
	if (r >= ROWS) r = ROWS - 1;
	*col = c;
	*row = r;
}

void con_cursor(int visible)
{
	s_cursor_on = visible != 0;
	mark(s_y);
	ser_put(visible ? "\x1b[?25h" : "\x1b[?25l", 6);
	ser_flush();
}

void con_serial_raw(const char *s, int n)
{
	if (usb_serial_jtag_is_connected())
		usb_serial_jtag_write_bytes(s, n, pdMS_TO_TICKS(20));   /* upload acks: the sender is reading */
}

void con_serial_echo(bool on)
{
	s_serial_echo = on;
}

bool con_hdmi_ok(void)
{
	return s_hdmi;
}

bool con_display(struct esp_lcd_panel_t **panel, uint8_t *fb[3])
{
	*panel = s_panel;
	fb[0] = s_fb;
	fb[1] = s_fb2;
	fb[2] = s_fb3;
	return s_hdmi;
}

void con_gfx_take(void)
{
	xSemaphoreTake(s_render_lock, portMAX_DELAY);   /* a row being drawn finishes first */
	s_gfx = true;
	xSemaphoreGive(s_render_lock);
}

void con_gfx_release(void)
{
	s_gfx = false;
	mark_all();
}

/* ---------------- rendering task ---------------- */

static void render_row(int r, bool show_cursor)
{
	uint8_t *base = s_fb + (size_t)(TOP + r * CELL_H) * SCR_W * BPP;
	const int cur_x = show_cursor ? s_x : -1;
	const int mouse_x = r == s_mcy ? s_mcx : -1;
	for (int col = 0; col < COLS; col++) {
		const uint8_t ch = s_chr[r][col];
		const uint8_t a = s_att[r][col];
		const uint8_t *fg = s_pal[a & 15], *bg = s_pal[(a >> 4) & 7];
		if (col == mouse_x) {
			/* the mouse pointer: the cell in reverse colours */
			const uint8_t *t = fg;
			fg = bg;
			bg = t;
			if (fg == bg)
				fg = s_pal[15];
		}
		const bool cur = col == cur_x;
		if (s_mode == 0) {
			const uint8_t *glyph = &fontdata_8x16[ch * 16];
			for (int y = 0; y < CELL_H; y++) {
				uint8_t bits = glyph[1 + (y >> 1)];
				if (cur && y >= 24 && y <= 26)
					bits = 0xFF;
				uint8_t *p = base + ((size_t)y * SCR_W + col * CELL_W) * BPP;
				for (int x = 0; x < 8; x++) {
					const uint8_t *c = (bits & (0x80 >> x)) ? fg : bg;
					p[0] = c[0]; p[1] = c[1]; p[2] = c[2];
					p[3] = c[0]; p[4] = c[1]; p[5] = c[2];
					p += 6;
				}
			}
		} else {
			/* 8 pixels wide, the font rows as they are, blank rows below the font */
			const con_mode_t *m = &s_modes[s_mode];
			const uint8_t *glyph = &m->font[ch * m->font_h];
			const int cur_y1 = CELL_H == 16 ? 15 : CELL_H;   /* cursor: the two rows above */
			for (int y = 0; y < CELL_H; y++) {
				uint8_t bits = y < m->font_h ? glyph[y] : 0;
				if (cur && y >= cur_y1 - 2 && y < cur_y1)
					bits = 0xFF;
				uint8_t *p = base + ((size_t)y * SCR_W + col * 8) * BPP;
				for (int x = 0; x < 8; x++) {
					const uint8_t *c = (bits & (0x80 >> x)) ? fg : bg;
					p[0] = c[0]; p[1] = c[1]; p[2] = c[2];
					p += 3;
				}
			}
		}
	}
	/* a cache operation runs with interrupts off: small pieces keep USB split transactions
	 * (keyboard behind the hub) on time */
	for (uint32_t o = 0; o < ROW_BYTES; o += 8192) {
		const uint32_t k = ROW_BYTES - o > 8192 ? 8192 : ROW_BYTES - o;
		esp_cache_msync(base + o, k, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
	}
}

static bool IRAM_ATTR mcp_done_cb(async_memcpy_handle_t h, async_memcpy_event_t *e, void *arg)
{
	(void)h; (void)e; (void)arg;
	BaseType_t woken = pdFALSE;
	xSemaphoreGiveFromISR(s_mcp_done, &woken);
	return woken == pdTRUE;
}

/* the text rows of the frame buffer up by n rows (the region below them is left alone) */
static bool fb_scroll(int n)
{
	const size_t stride = (size_t)SCR_W * BPP;
	uint8_t *dst = s_fb + (size_t)TOP * stride;
	uint8_t *src = dst + (size_t)n * CELL_H * stride;
	const size_t len = (size_t)(ROWS - n) * CELL_H * stride;
	/* forward copy with dst below src: every byte is read before it is overwritten */
	if (esp_async_memcpy(s_mcp, dst, src, len, mcp_done_cb, NULL) != ESP_OK)
		return false;
	if (xSemaphoreTake(s_mcp_done, pdMS_TO_TICKS(500)) != pdTRUE) {
		ESP_LOGE(TAG, "scroll DMA timed out");
		return false;
	}
	return true;
}

static void render_task(void *arg)
{
	(void)arg;
	TickType_t last_blink = xTaskGetTickCount();
	bool blink = true;
	int cursor_row = -1, mouse_row = -1;
	for (;;) {
		vTaskDelay(pdMS_TO_TICKS(16));
		if (xTaskGetTickCount() - last_blink >= pdMS_TO_TICKS(250)) {
			last_blink = xTaskGetTickCount();
			blink = !blink;
			mark(s_y);
		}
		if (s_gfx)
			continue;   /* the rows stay dirty: redrawn when text comes back */
		xSemaphoreTake(s_render_lock, portMAX_DELAY);
		const int n = s_scroll_pending;
		if (n) {
			s_scroll_pending = 0;
			if (n < ROWS && fb_scroll(n)) {
				/* the cursor and the mouse pointer moved up with the picture */
				if (cursor_row >= 0)
					cursor_row = cursor_row >= n ? cursor_row - n : -1;
				if (cursor_row >= 0)
					mark(cursor_row);
				if (mouse_row >= n)
					mark(mouse_row - n);   /* the pointer's copy */
				if (s_mcy >= 0)
					mark(s_mcy);           /* the pointer drawn again where it is */
			} else
				mark_all();
		}
		uint32_t d[3];
		for (int i = 0; i < 3; i++)
			d[i] = __atomic_exchange_n(&s_dirty[i], 0, __ATOMIC_RELAXED);
		const int cy = s_y;
		mouse_row = s_mcy;
		if (cursor_row >= 0 && cursor_row != cy && cursor_row < ROWS)
			d[cursor_row >> 5] |= 1u << (cursor_row & 31);   /* erase the old cursor */
		for (int r = 0; r < ROWS; r++)
			if (d[r >> 5] & (1u << (r & 31)))
				render_row(r, s_cursor_on && blink && r == cy);
		cursor_row = cy;
		xSemaphoreGive(s_render_lock);
	}
}

/* ---------------- keys ---------------- */

/* Ctrl+C three times within a second: Ctrl+Break (a serial terminal has no Break key) */
static bool check_break(int key)
{
	key &= 0xFFFF;   /* without the modifier bits */
	static TickType_t t[3];
	static int n;
	if (key != 3) {
		n = 0;
		return false;
	}
	t[n % 3] = xTaskGetTickCount();
	n++;
	if (n >= 3 && t[(n - 1) % 3] - t[n % 3] <= pdMS_TO_TICKS(1000)) {
		n = 0;
		proc_break();   /* the program flushes the first two when it stops */
		return true;
	}
	return false;
}

void con_push_key(int key)
{
	if (check_break(key))
		return;
	if (s_keys)
		xQueueSend(s_keys, &key, pdMS_TO_TICKS(50));
}

bool con_push_key_nowait(int key)
{
	if (check_break(key))
		return true;
	return s_keys && xQueueSend(s_keys, &key, 0) == pdTRUE;
}

int con_pending_keys(void)
{
	return s_keys ? (int)uxQueueMessagesWaiting(s_keys) : 0;
}

/* keys travel with the modifiers held (P4DOS_MOD_* << 16); con_getkey gives the code and keeps
 * the modifiers for con_key_mods */
static volatile uint32_t s_key_mods;

int con_getkey(void)
{
	int k;
	do
		xQueueReceive(s_keys, &k, portMAX_DELAY);
	while ((k & 0xFFFF) == P4DOS_KEY_MOUSE && !mouse_take());
	s_key_mods = (uint32_t)k >> 16;
	return k & 0xFFFF;
}

int con_getkey_timeout(uint32_t ms)
{
	int k;
	do
		if (xQueueReceive(s_keys, &k, pdMS_TO_TICKS(ms)) != pdTRUE)
			return -1;
	while ((k & 0xFFFF) == P4DOS_KEY_MOUSE && !mouse_take());
	s_key_mods = (uint32_t)k >> 16;
	return k & 0xFFFF;
}

uint32_t con_key_mods(void)
{
	return s_key_mods;
}

int con_kbhit(void)
{
	return uxQueueMessagesWaiting(s_keys) > 0;
}

void con_flush_keys(void)
{
	xQueueReset(s_keys);
}

static int utf8_to_cp437(uint32_t u)
{
	if (u < 0x80)
		return u;
	if (u == 0xA7)
		return 0x15;
	for (int i = 0; i < 128; i++)
		if (s_cp437[i] == u)
			return 0x80 + i;
	return -1;
}

static int ser_getc(uint32_t ms)
{
	uint8_t c;
	return usb_serial_jtag_read_bytes(&c, 1, pdMS_TO_TICKS(ms)) == 1 ? c : -1;
}

/* Serial input: ANSI/VT escape sequences and UTF-8 to key codes. */
static void serial_task(void *arg)
{
	(void)arg;
	bool last_cr = false;
	for (;;) {
		int c = ser_getc(1000);
		if (c < 0)
			continue;
		if (c == '\n' && last_cr) {
			last_cr = false;
			continue;
		}
		last_cr = (c == '\r');
		if (c == '\r' || c == '\n') {
			con_push_key(P4DOS_KEY_ENTER);
		} else if (c == 0x7F) {
			con_push_key(P4DOS_KEY_BACKSPACE);
		} else if (c == 0x1C) {
			kbdlog_dump();   /* Ctrl+\\ : keyboard diagnostics log, serial only */
		} else if (c == 0x1D) {
			img_screenshot();   /* Ctrl+] : PrtScr from a serial terminal */
		} else if (c == 0x1B) {
			int c1 = ser_getc(30);
			if (c1 < 0) {
				con_push_key(P4DOS_KEY_ESC);
			} else if (c1 == '[' || c1 == 'O') {
				int num = 0, c2, mod = 0;
				while ((c2 = ser_getc(30)) >= '0' && c2 <= '9')
					num = num * 10 + (c2 - '0');
				while (c2 == ';') {   /* xterm modifiers: 1 + (1 Shift, 2 Alt, 4 Ctrl) */
					mod = 0;
					while ((c2 = ser_getc(30)) >= '0' && c2 <= '9')
						mod = mod * 10 + (c2 - '0');
				}
				uint32_t mods = 0;
				if (mod > 1) {
					if ((mod - 1) & 1) mods |= P4DOS_MOD_SHIFT;
					if ((mod - 1) & 2) mods |= P4DOS_MOD_ALT;
					if ((mod - 1) & 4) mods |= P4DOS_MOD_CTRL;
				}
				int k = 0;
				switch (c2) {
				case 'A': k = P4DOS_KEY_UP; break;
				case 'B': k = P4DOS_KEY_DOWN; break;
				case 'C': k = P4DOS_KEY_RIGHT; break;
				case 'D': k = P4DOS_KEY_LEFT; break;
				case 'H': k = P4DOS_KEY_HOME; break;
				case 'F': k = P4DOS_KEY_END; break;
				case 'P': k = P4DOS_KEY_F1; break;
				case 'Q': k = P4DOS_KEY_F2; break;
				case 'R': k = P4DOS_KEY_F3; break;
				case 'S': k = P4DOS_KEY_F4; break;
				case 'Z': k = P4DOS_KEY_TAB + 0x100; break;   /* Shift+Tab */
				case '~':
					switch (num) {
					case 1: case 7: k = P4DOS_KEY_HOME; break;
					case 2: k = P4DOS_KEY_INS; break;
					case 3: k = P4DOS_KEY_DEL; break;
					case 4: case 8: k = P4DOS_KEY_END; break;
					case 5: k = P4DOS_KEY_PGUP; break;
					case 6: k = P4DOS_KEY_PGDN; break;
					case 11: case 12: case 13: case 14: case 15: k = P4DOS_KEY_F1 + num - 11; break;
					case 17: case 18: case 19: case 20: case 21: k = P4DOS_KEY_F6 + num - 17; break;
					case 23: k = P4DOS_KEY_F11; break;
					case 24: k = P4DOS_KEY_F12; break;
					}
					break;
				}
				if (k == P4DOS_KEY_TAB + 0x100)
					k = P4DOS_KEY_SHIFT_TAB;
				if (k)
					con_push_key(kbd_mod_key(k, mods) | (int)(mods << 16));
			} else if (isalnum(c1)) {
				/* ESC + letter or digit: Alt (Meta) as terminals send it */
				con_push_key(kbd_mod_key(c1, P4DOS_MOD_ALT) | (int)(P4DOS_MOD_ALT << 16));
			} else {
				con_push_key(P4DOS_KEY_ESC);
				con_push_key(c1);
			}
		} else if (c >= 0xC0) {
			/* UTF-8 sequence */
			int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
			uint32_t u = c & (0x3F >> extra);
			bool ok = true;
			for (int i = 0; i < extra; i++) {
				int cc = ser_getc(30);
				if (cc < 0 || (cc & 0xC0) != 0x80) {
					ok = false;
					break;
				}
				u = (u << 6) | (cc & 0x3F);
			}
			int k = ok ? utf8_to_cp437(u) : -1;
			if (k > 0)
				con_push_key(k);
		} else if (c < 0x80) {
			con_push_key(c);
		}
	}
}

/* ---------------- line editor ---------------- */

#define HIST 16
static char s_hist[HIST][128];
static int s_hist_n;

int con_readline(char *buf, int max)
{
	if (max <= 1)
		return 0;
	if (max > 128)
		max = 128;
	int len = 0, pos = 0, h = s_hist_n;
	bool insert = true;
	buf[0] = 0;

	for (;;) {
		int k = con_getkey();
		if (k == P4DOS_KEY_ENTER) {
			buf[len] = 0;
			con_write("\n", 1);
			if (len && (s_hist_n == 0 || strcmp(s_hist[(s_hist_n - 1) % HIST], buf) != 0)) {
				strcpy(s_hist[s_hist_n % HIST], buf);
				s_hist_n++;
			}
			return len;
		}
		if (k == 3) {   /* Ctrl-C */
			con_write("^C\n", 3);
			buf[0] = 0;
			return -1;
		}

		char nb[128];
		int nlen = len, npos = pos;
		memcpy(nb, buf, len);
		bool replace = false;   /* whole line replaced (history, Esc) */

		if (k == P4DOS_KEY_BACKSPACE) {
			if (npos > 0) {
				memmove(nb + npos - 1, nb + npos, nlen - npos);
				npos--;
				nlen--;
			}
		} else if (k == P4DOS_KEY_DEL) {
			if (npos < nlen) {
				memmove(nb + npos, nb + npos + 1, nlen - npos - 1);
				nlen--;
			}
		} else if (k == P4DOS_KEY_LEFT) {
			if (npos > 0) npos--;
		} else if (k == P4DOS_KEY_RIGHT) {
			if (npos < nlen) npos++;
		} else if (k == P4DOS_KEY_HOME) {
			npos = 0;
		} else if (k == P4DOS_KEY_END) {
			npos = nlen;
		} else if (k == P4DOS_KEY_INS) {
			insert = !insert;
		} else if (k == P4DOS_KEY_ESC) {
			nlen = npos = 0;
			replace = true;
		} else if (k == P4DOS_KEY_UP || k == P4DOS_KEY_DOWN || k == P4DOS_KEY_F3) {
			int nh = h;
			if (k == P4DOS_KEY_UP || k == P4DOS_KEY_F3) {
				if (nh > 0 && nh > s_hist_n - HIST) nh--;
			} else if (nh < s_hist_n) {
				nh++;
			}
			if (nh != h || k == P4DOS_KEY_F3) {
				h = nh;
				const char *src = h < s_hist_n ? s_hist[h % HIST] : "";
				nlen = strlen(src);
				if (nlen > max - 1) nlen = max - 1;
				memcpy(nb, src, nlen);
				npos = nlen;
				replace = true;
			}
		} else if (k >= 0x20 && k <= 0xFF && k != 0x7F) {
			if (insert || npos == nlen) {
				if (nlen < max - 1) {
					memmove(nb + npos + 1, nb + npos, nlen - npos);
					nb[npos++] = (char)k;
					nlen++;
				}
			} else {
				nb[npos++] = (char)k;
			}
		} else {
			continue;
		}

		/* redraw with backspaces: works the same on screen and on a serial terminal */
		xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
		int start = 0;
		if (!replace) {
			start = pos < npos ? pos : npos;
			while (start < len && start < nlen && buf[start] == nb[start])
				start++;
			if (start > pos) start = pos;
		}
		for (int i = pos; i > start; i--)
			put_char('\b');
		for (int i = start; i < nlen; i++)
			put_char((uint8_t)nb[i]);
		int cur = nlen;
		for (int i = nlen; i < len; i++) {
			put_char(' ');
			cur++;
		}
		for (; cur > npos; cur--)
			put_char('\b');
		mark(s_y);
		ser_flush();
		xSemaphoreGiveRecursive(s_lock);

		memcpy(buf, nb, nlen);
		len = nlen;
		pos = npos;
		buf[len] = 0;
	}
}

/* ---------------- init ---------------- */

/* ESP-IDF log output: straight to the USB serial port, never waiting (a task such as the
 * USB host must not stall because no program on the PC reads COM7) */
static int log_vprintf(const char *fmt, va_list ap)
{
	char buf[192];
	int n = vsnprintf(buf, sizeof(buf), fmt, ap);
	if (n > (int)sizeof(buf) - 1)
		n = sizeof(buf) - 1;
	if (n > 0 && usb_serial_jtag_is_connected())
		usb_serial_jtag_write_bytes(buf, n, 0);
	return n;
}

void con_init(void)
{
	s_lock = xSemaphoreCreateRecursiveMutex();
	s_keys = xQueueCreate(64, sizeof(int));
	s_render_lock = xSemaphoreCreateMutex();
	s_chr = heap_caps_malloc((size_t)MAX_ROWS * MAX_COLS, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
	s_att = heap_caps_malloc((size_t)MAX_ROWS * MAX_COLS, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
	memset(s_chr, ' ', (size_t)MAX_ROWS * MAX_COLS);
	memset(s_att, s_attr, (size_t)MAX_ROWS * MAX_COLS);

	usb_serial_jtag_driver_config_t ucfg = { .tx_buffer_size = 4096, .rx_buffer_size = 4096 };
	if (usb_serial_jtag_driver_install(&ucfg) == ESP_OK) {
		usb_serial_jtag_vfs_use_driver();
		esp_log_set_vprintf(log_vprintf);
	}
	xTaskCreatePinnedToCore(serial_task, "con_serial", 3072, NULL, 5, NULL, 0);

	const bsp_display_config_t cfg = {
		.hdmi_resolution = BSP_HDMI_RES_DEFAULT,
		.dsi_bus = {
			.phy_clk_src = MIPI_DSI_PHY_CLK_SRC_DEFAULT,
			.lane_bit_rate_mbps = BSP_LCD_MIPI_DSI_LANE_BITRATE_MBPS,
		},
	};
	esp_lcd_panel_io_handle_t io = NULL;
	if (bsp_display_new(&cfg, &s_panel, &io) == ESP_OK &&
	    esp_lcd_dpi_panel_get_frame_buffer(s_panel, 3, (void **)&s_fb, (void **)&s_fb2, (void **)&s_fb3) == ESP_OK && s_fb) {
		memset(s_fb, 0, SCR_W * SCR_H * BPP);
		esp_cache_msync(s_fb, SCR_W * SCR_H * BPP, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
		s_hdmi = true;
		mark_all();
		async_memcpy_config_t mc = ASYNC_MEMCPY_DEFAULT_CONFIG();
		mc.backlog = 2;
		mc.dma_burst_size = 64;
		s_mcp_done = xSemaphoreCreateBinary();
		if (esp_async_memcpy_install_gdma_axi(&mc, &s_mcp) != ESP_OK) {
			ESP_LOGW(TAG, "no DMA for scrolling: rows drawn again");
			s_mcp = NULL;
		}
		/* core 0, below the USB host (5) and the mixer (7): the programs have core 1 to
		 * themselves (a full redraw is ~100 ms of CPU; on core 1 at priority 4 it stopped
		 * the program, and a synthesizer's sound with it) */
		xTaskCreatePinnedToCore(render_task, "con_render", 3072, NULL, 3, NULL, 0);
	} else {
		ESP_LOGE(TAG, "HDMI not available: serial console only");
	}
}
