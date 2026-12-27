/*
 * Mouse: USB HID mice (boot or report protocol, usb_hid.c) move a pointer over the screen.
 *
 * Programs choose with mouse_mode() which events reach them: each one is a P4DOS_KEY_MOUSE in
 * the keyboard queue, and mouse_event() gives the event that the last one brought (the
 * position, the buttons, the wheel, double clicks). Movements are joined: there is at most one
 * in the queue, and it gives the position at the time it is read. In text mode the console
 * draws the pointer as the cell under it in reverse colours (P4DOS_MOUSE_CURSOR).
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "bios.h"
#include "usb_hid.h"

#define SCR_W 1280
#define SCR_H 720
#define MQ 32
#define DCLICK_MS 400

typedef struct {
	uint8_t type, button, clicks, buttons;
	int8_t wheel;
	int16_t x, y;
	uint32_t mods;
} mev_t;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static int s_x = SCR_W / 2, s_y = SCR_H / 2;   /* pixels */
static uint32_t s_btn;
static volatile uint32_t s_flags;
static volatile bool s_present;
static bool s_motion_queued;
static mev_t s_q[MQ];
static int s_qh, s_qt;                          /* read at s_qh, write at s_qt */
static p4dos_mouse_t s_last;                    /* the event mouse_event gives */
static int s_col = -1, s_row = -1;
static TickType_t s_down_t;
static int s_down_btn = -1, s_down_col, s_down_row;

static void cursor_update(void)
{
	if ((s_flags & P4DOS_MOUSE_CURSOR) && s_present)
		con_mouse_cursor(s_col, s_row);
	else
		con_mouse_cursor(-1, -1);
}

/* the cell under the pointer; true if it changed */
static bool cell_update(void)
{
	int c, r;
	con_cell_at(s_x, s_y, &c, &r);
	if (c == s_col && r == s_row)
		return false;
	s_col = c;
	s_row = r;
	return true;
}

/* queues an event and its P4DOS_KEY_MOUSE; called with s_mux not held */
static void push(const mev_t *e)
{
	bool ok = false;
	portENTER_CRITICAL(&s_mux);
	const int n = (s_qt + 1) % MQ;
	if (n != s_qh) {
		s_q[s_qt] = *e;
		s_qt = n;
		ok = true;
		if (e->type == P4DOS_MOUSE_EV_MOVE)
			s_motion_queued = true;
	}
	portEXIT_CRITICAL(&s_mux);
	if (ok && !con_push_key_nowait(P4DOS_KEY_MOUSE)) {
		/* the key queue is full: take the event back */
		portENTER_CRITICAL(&s_mux);
		s_qt = (s_qt + MQ - 1) % MQ;
		if (e->type == P4DOS_MOUSE_EV_MOVE)
			s_motion_queued = false;
		portEXIT_CRITICAL(&s_mux);
	}
}

static void event(uint8_t type, int button, int wheel)
{
	mev_t e = { .type = type, .button = (uint8_t)button, .clicks = 1, .buttons = (uint8_t)s_btn,
	            .wheel = (int8_t)wheel, .x = (int16_t)s_x, .y = (int16_t)s_y, .mods = kbd_mods() };
	if (type == P4DOS_MOUSE_EV_DOWN) {
		const TickType_t now = xTaskGetTickCount();
		if (button == s_down_btn && now - s_down_t <= pdMS_TO_TICKS(DCLICK_MS) && s_col == s_down_col &&
		    s_row == s_down_row) {
			e.clicks = 2;
			s_down_btn = -1;   /* a third click starts again */
		} else {
			s_down_btn = button;
		}
		s_down_t = now;
		s_down_col = s_col;
		s_down_row = s_row;
	}
	push(&e);
}

static int speed(int d)
{
	const int a = d < 0 ? -d : d;
	return d * (a > 16 ? 6 : a > 8 ? 4 : 2);
}

/* from the USB task (kbd.c) */
void mouse_hid_event(const hid_ev_t *ev)
{
	const uint32_t f = s_flags;
	const bool was = s_present;
	s_present = true;
	switch (ev->type) {
	case HIDEV_EVENT_MOUSE_MOTION: {
		/* in quarter pixels: half speed for slow moves (precise on 16x28 text cells),
		 * then up to 1.5x for fast ones; the remainder carries to the next report */
		static int rx, ry;
		rx += speed(ev->mouse_motion.dx);
		ry += speed(ev->mouse_motion.dy);
		s_x += rx / 4;
		s_y += ry / 4;
		rx %= 4;
		ry %= 4;
		if (s_x < 0) s_x = 0;
		if (s_x >= SCR_W) s_x = SCR_W - 1;
		if (s_y < 0) s_y = 0;
		if (s_y >= SCR_H) s_y = SCR_H - 1;
		const bool cell = cell_update();
		if (cell || !was)
			cursor_update();
		if ((f & P4DOS_MOUSE_PIXEL) || ((f & P4DOS_MOUSE_MOVE) && cell)) {
			portENTER_CRITICAL(&s_mux);
			const bool q = s_motion_queued;
			portEXIT_CRITICAL(&s_mux);
			if (!q)
				event(P4DOS_MOUSE_EV_MOVE, 0, 0);
		}
		break;
	}
	case HIDEV_EVENT_MOUSE_BUTTONDOWN:
	case HIDEV_EVENT_MOUSE_BUTTONUP: {
		if (ev->no < 0 || ev->no > 2)
			break;
		/* HID order: left, right, middle */
		const uint32_t b = 1u << ev->no;
		const bool down = ev->type == HIDEV_EVENT_MOUSE_BUTTONDOWN;
		s_btn = down ? (s_btn | b) : (s_btn & ~b);
		if (!was) {
			cell_update();
			cursor_update();
		}
		if (f & P4DOS_MOUSE_BUTTONS)
			event(down ? P4DOS_MOUSE_EV_DOWN : P4DOS_MOUSE_EV_UP, (int)b, 0);
		break;
	}
	case HIDEV_EVENT_MOUSE_WHEEL:
		if ((f & P4DOS_MOUSE_BUTTONS) && ev->mouse_wheel.d)
			event(P4DOS_MOUSE_EV_WHEEL, 0, ev->mouse_wheel.d);
		break;
	default:
		break;
	}
}

static void fill(p4dos_mouse_t *m, const mev_t *e)
{
	memset(m, 0, sizeof(*m));
	m->size = sizeof(*m);
	m->present = s_present;
	if (e) {
		m->type = e->type;
		m->x = e->x;
		m->y = e->y;
		m->buttons = e->buttons;
		m->button = e->button;
		m->wheel = e->wheel;
		m->clicks = e->clicks;
		m->mods = e->mods;
	} else {
		m->x = s_x;
		m->y = s_y;
		m->buttons = s_btn;
		m->mods = kbd_mods();
	}
	int c, r;
	con_cell_at(m->x, m->y, &c, &r);
	m->col = c;
	m->row = r;
}

/* con_getkey read a P4DOS_KEY_MOUSE: its event becomes the current one. False: no event (the
 * events were turned off since), the key is skipped. */
bool mouse_take(void)
{
	mev_t e;
	bool got = false;
	portENTER_CRITICAL(&s_mux);
	if (s_qh != s_qt) {
		e = s_q[s_qh];
		s_qh = (s_qh + 1) % MQ;
		got = true;
		if (e.type == P4DOS_MOUSE_EV_MOVE) {
			s_motion_queued = false;
			/* a movement gives where the pointer is now */
			e.x = (int16_t)s_x;
			e.y = (int16_t)s_y;
			e.buttons = (uint8_t)s_btn;
		}
	}
	portEXIT_CRITICAL(&s_mux);
	if (!got || !(s_flags & (P4DOS_MOUSE_BUTTONS | P4DOS_MOUSE_MOVE | P4DOS_MOUSE_PIXEL)))
		return false;
	fill(&s_last, &e);
	return true;
}

uint32_t mouse_mode(uint32_t flags)
{
	const uint32_t old = s_flags;
	portENTER_CRITICAL(&s_mux);
	s_qh = s_qt = 0;   /* events queued for the old setting are dropped (their keys skipped) */
	s_motion_queued = false;
	portEXIT_CRITICAL(&s_mux);
	s_flags = flags;
	cell_update();
	cursor_update();
	return old;
}

int mouse_get(p4dos_mouse_t *m)
{
	if (!m || m->size < sizeof(*m))
		return -P4DOS_EINVAL;
	fill(m, NULL);
	return s_present;
}

int mouse_event(p4dos_mouse_t *m)
{
	if (!m || m->size < sizeof(*m))
		return -P4DOS_EINVAL;
	*m = s_last;
	return s_last.type != 0;
}

void mouse_set(int x, int y)
{
	s_x = x < 0 ? 0 : x >= SCR_W ? SCR_W - 1 : x;
	s_y = y < 0 ? 0 : y >= SCR_H ? SCR_H - 1 : y;
	if (cell_update())
		cursor_update();
}

/* the text mode changed: the pointer is in another cell */
void mouse_screen_changed(void)
{
	s_col = s_row = -1;
	cell_update();
	cursor_update();
}

void mouse_attached(void)
{
	s_present = true;
	cell_update();
	cursor_update();
}

void mouse_detached(void)
{
	s_present = false;
	s_btn = 0;
	cursor_update();
}
