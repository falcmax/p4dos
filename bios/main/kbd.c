/*
 * USB keyboard: HID usages to P4-DOS key codes (CP437 characters or 0x100 + PC scan code),
 * Italian and US layouts, Caps/Num Lock, typematic repeat, Ctrl+Alt+Del.
 * Runs on the TinyUSB host task (usb_hid.c), which also serves the USB flash drive.
 */
#include <string.h>
#include <strings.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "nvs.h"
#include "hid_ev.h"
#include "usb_hid.h"
#include "bios.h"

/* modifier bits (HID usages 0xE0-0xE7) */
#define M_LCTRL  0x01
#define M_LSHIFT 0x02
#define M_LALT   0x04
#define M_RCTRL  0x10
#define M_RSHIFT 0x20
#define M_RALT   0x40   /* AltGr */

static volatile uint8_t s_mods;
static volatile bool s_caps, s_num = true, s_scroll;

static volatile uint32_t s_typ_delay = 500, s_typ_period = 33;   /* typematic, ms */

static void leds_update(void)
{
	usb_hid_set_leds((s_num ? 1 : 0) | (s_caps ? 2 : 0) | (s_scroll ? 4 : 0));
}

void kbd_set_typematic(int delay_ms, int period_ms)
{
	s_typ_delay = delay_ms;
	s_typ_period = period_ms;
}

void kbd_set_numlock(bool on)
{
	s_num = on;
	leds_update();
}
static volatile int s_layout = 2;   /* 0 = IT, 1 = US, 2 = UK */
static const char *const s_names[] = { "IT", "US", "UK" };
static volatile int s_repeat_key;
static volatile TickType_t s_repeat_at;
static TaskHandle_t s_repeat_task;
static volatile uint32_t s_downs, s_ups, s_repeats, s_dropped;
extern volatile uint32_t g_hid_xfer_ok, g_hid_xfer_err;

void kbd_stats(void)
{
	con_printf("  HID reports OK %lu, failed %lu\n  key down %lu, up %lu, repeats %lu, dropped (queue full) %lu\n",
	           (unsigned long)g_hid_xfer_ok, (unsigned long)g_hid_xfer_err, (unsigned long)s_downs,
	           (unsigned long)s_ups, (unsigned long)s_repeats, (unsigned long)s_dropped);
}

/* CP437 codes of the Italian letters */
#define E_GRAVE  0x8A
#define E_ACUTE  0x82
#define I_GRAVE  0x8D
#define O_GRAVE  0x95
#define A_GRAVE  0x85
#define U_GRAVE  0x97
#define C_CEDIL  0x87
#define DEGREE   0xF8
#define SECTION  0x15
#define POUND    0x9C
#define NOT_SIGN 0xAA

/* usage 0x1E-0x38: normal, shift, altgr, shift+altgr */
typedef struct { uint8_t n, s, a, sa; } keydef_t;

static const keydef_t s_it[0x39 - 0x1E] = {
	{ '1', '!', 0, 0 }, { '2', '"', 0, 0 }, { '3', POUND, 0, 0 }, { '4', '$', 0, 0 },
	{ '5', '%', 0, 0 }, { '6', '&', 0, 0 }, { '7', '/', '{', 0 }, { '8', '(', '[', 0 },
	{ '9', ')', ']', 0 }, { '0', '=', '}', 0 },
	{ 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { ' ', ' ', ' ', ' ' },   /* 0x28-0x2C */
	{ '\'', '?', '`', 0 },            /* 0x2D */
	{ I_GRAVE, '^', '~', 0 },         /* 0x2E */
	{ E_GRAVE, E_ACUTE, '[', '{' },   /* 0x2F */
	{ '+', '*', ']', '}' },           /* 0x30 */
	{ U_GRAVE, SECTION, 0, 0 },       /* 0x31 */
	{ U_GRAVE, SECTION, 0, 0 },       /* 0x32 (ISO) */
	{ O_GRAVE, C_CEDIL, '@', 0 },     /* 0x33 */
	{ A_GRAVE, DEGREE, '#', 0 },      /* 0x34 */
	{ '\\', '|', 0, 0 },              /* 0x35 */
	{ ',', ';', 0, 0 },               /* 0x36 */
	{ '.', ':', 0, 0 },               /* 0x37 */
	{ '-', '_', 0, 0 },               /* 0x38 */
};

static const keydef_t s_us[0x39 - 0x1E] = {
	{ '1', '!', 0, 0 }, { '2', '@', 0, 0 }, { '3', '#', 0, 0 }, { '4', '$', 0, 0 },
	{ '5', '%', 0, 0 }, { '6', '^', 0, 0 }, { '7', '&', 0, 0 }, { '8', '*', 0, 0 },
	{ '9', '(', 0, 0 }, { '0', ')', 0, 0 },
	{ 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { ' ', ' ', ' ', ' ' },
	{ '-', '_', 0, 0 }, { '=', '+', 0, 0 }, { '[', '{', 0, 0 }, { ']', '}', 0, 0 },
	{ '\\', '|', 0, 0 }, { '\\', '|', 0, 0 }, { ';', ':', 0, 0 }, { '\'', '"', 0, 0 },
	{ '`', '~', 0, 0 }, { ',', '<', 0, 0 }, { '.', '>', 0, 0 }, { '/', '?', 0, 0 },
};

static const keydef_t s_uk[0x39 - 0x1E] = {
	{ '1', '!', 0, 0 }, { '2', '"', 0, 0 }, { '3', POUND, 0, 0 }, { '4', '$', 0, 0 },
	{ '5', '%', 0, 0 }, { '6', '^', 0, 0 }, { '7', '&', 0, 0 }, { '8', '*', 0, 0 },
	{ '9', '(', 0, 0 }, { '0', ')', 0, 0 },
	{ 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { 0, 0, 0, 0 }, { ' ', ' ', ' ', ' ' },
	{ '-', '_', 0, 0 }, { '=', '+', 0, 0 }, { '[', '{', 0, 0 }, { ']', '}', 0, 0 },
	{ '\\', '|', 0, 0 },            /* 0x31 (ANSI keyboards) */
	{ '#', '~', 0, 0 },               /* 0x32 (ISO, next to Enter) */
	{ ';', ':', 0, 0 }, { '\'', '@', 0, 0 },
	{ '`', NOT_SIGN, '|', 0 },        /* 0x35 */
	{ ',', '<', 0, 0 }, { '.', '>', 0, 0 }, { '/', '?', 0, 0 },
};

static const keydef_t *layout_table(void)
{
	return s_layout == 0 ? s_it : s_layout == 1 ? s_us : s_uk;
}

static int translate(uint8_t u)
{
	const uint8_t m = s_mods;
	const bool shift = m & (M_LSHIFT | M_RSHIFT);
	const bool ctrl = m & (M_LCTRL | M_RCTRL);
	const bool altgr = (m & M_RALT) || ((m & M_LALT) && ctrl && s_layout == 0);

	if (u >= 0x04 && u <= 0x1D) {   /* letters */
		int c = 'a' + (u - 0x04);
		if (ctrl && !altgr)
			return c - 'a' + 1;
		if (shift ^ s_caps)
			c -= 32;
		return c;
	}
	if (u >= 0x1E && u <= 0x38) {
		const keydef_t *d = &layout_table()[u - 0x1E];
		if (d->n) {
			uint8_t c = altgr ? (shift ? d->sa : d->a) : (shift ? d->s : d->n);
			return c ? c : -1;
		}
	}
	switch (u) {
	case 0x28: case 0x58: return P4DOS_KEY_ENTER;
	case 0x29: return P4DOS_KEY_ESC;
	case 0x2A: return P4DOS_KEY_BACKSPACE;
	case 0x2B: return P4DOS_KEY_TAB;
	case 0x64: return s_layout == 0 ? (shift ? '>' : '<') : (shift ? '|' : '\\');
	case 0x49: return P4DOS_KEY_INS;
	case 0x4A: return P4DOS_KEY_HOME;
	case 0x4B: return P4DOS_KEY_PGUP;
	case 0x4C: return P4DOS_KEY_DEL;
	case 0x4D: return P4DOS_KEY_END;
	case 0x4E: return P4DOS_KEY_PGDN;
	case 0x4F: return P4DOS_KEY_RIGHT;
	case 0x50: return P4DOS_KEY_LEFT;
	case 0x51: return P4DOS_KEY_DOWN;
	case 0x52: return P4DOS_KEY_UP;
	case 0x54: return '/';
	case 0x55: return '*';
	case 0x56: return '-';
	case 0x57: return '+';
	}
	if (u >= 0x3A && u <= 0x43)
		return P4DOS_KEY_F1 + (u - 0x3A);
	if (u == 0x44) return P4DOS_KEY_F11;
	if (u == 0x45) return P4DOS_KEY_F12;
	if (u >= 0x59 && u <= 0x63) {   /* keypad 1-9, 0, . */
		static const char num[] = "1234567890.";
		static const int nav[] = { P4DOS_KEY_END, P4DOS_KEY_DOWN, P4DOS_KEY_PGDN, P4DOS_KEY_LEFT, 0,
		                           P4DOS_KEY_RIGHT, P4DOS_KEY_HOME, P4DOS_KEY_UP, P4DOS_KEY_PGUP,
		                           P4DOS_KEY_INS, P4DOS_KEY_DEL };
		const int i = u - 0x59;
		if (s_num ^ shift)
			return num[i];
		return nav[i] ? nav[i] : -1;
	}
	return -1;
}

static void key_event(const hid_ev_t *ev)
{
	if (ev->type != HIDEV_EVENT_KEY_DOWN && ev->type != HIDEV_EVENT_KEY_UP)
		return;
	const uint8_t u = ev->key.keycode & 0xFF;
	const bool down = ev->type == HIDEV_EVENT_KEY_DOWN;
	kbdlog_add(down ? 'D' : 'U', &u, 1);

	if (u >= 0xE0 && u <= 0xE7) {
		const uint8_t bit = 1 << (u - 0xE0);
		s_mods = down ? (s_mods | bit) : (s_mods & ~bit);
		return;
	}
	if (down && u == 0x48 && (s_mods & (M_LCTRL | M_RCTRL))) {
		proc_break();   /* Ctrl+Break (Ctrl+Pause) */
		return;
	}
	if (down && u == 0x46) {
		img_screenshot();   /* PrtScr: the screen to \SCREEN\SHOTnnnn.JPG */
		return;
	}
	if (!down) {
		s_ups++;
		if (s_repeat_key == u)
			s_repeat_key = 0;
		return;
	}
	if (u == 0x39) { s_caps = !s_caps; leds_update(); return; }
	if (u == 0x53) { s_num = !s_num; leds_update(); return; }
	if (u == 0x47) { s_scroll = !s_scroll; leds_update(); return; }

	const uint8_t m = s_mods;
	if ((m & (M_LCTRL | M_RCTRL)) && (m & (M_LALT | M_RALT)) && (u == 0x4C || u == 0x63))
		esp_restart();   /* Ctrl+Alt+Del */
	if ((m & (M_LCTRL | M_RCTRL)) && (m & (M_LALT | M_RALT)) && u == 0x0E) {
		kbd_stats();     /* Ctrl+Alt+K: keyboard diagnostics, anywhere */
		return;
	}

	const int k = translate(u);
	if (k < 0)
		return;
	s_downs++;
	const uint8_t kb[2] = { k & 0xFF, k >> 8 };
	if (!con_push_key_nowait(k)) {  /* never block the USB task */
		s_dropped++;
		kbdlog_add('X', kb, 2);
	} else {
		kbdlog_add('P', kb, 2);
	}
	s_repeat_key = u;
	s_repeat_at = xTaskGetTickCount() + pdMS_TO_TICKS(s_typ_delay);
	xTaskNotifyGive(s_repeat_task);
}

static void repeat_task(void *arg)
{
	(void)arg;
	for (;;) {
		if (!s_repeat_key) {
			ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
			continue;
		}
		vTaskDelay(pdMS_TO_TICKS(10));
		const int u = s_repeat_key;
		if (u && (int32_t)(xTaskGetTickCount() - s_repeat_at) >= 0) {
			const int k = translate(u);
			/* like a PC BIOS: repeats do not pile up while nobody reads them */
			if (k >= 0 && con_pending_keys() < 2) {
				con_push_key_nowait(k);
				s_repeats++;
			}
			s_repeat_at = xTaskGetTickCount() + pdMS_TO_TICKS(s_typ_period);
		}
	}
}

int kbd_set_layout(const char *name)
{
	int l = -1;
	for (int i = 0; i < 3; i++)
		if (!strcasecmp(name, s_names[i]))
			l = i;
	if (!strcasecmp(name, "GB"))
		l = 2;
	if (l < 0)
		return -22;   /* -EINVAL */
	s_layout = l;
	nvs_handle_t h;
	if (nvs_open("bios", NVS_READWRITE, &h) == ESP_OK) {
		nvs_set_u8(h, "keyb", (uint8_t)l);
		nvs_commit(h);
		nvs_close(h);
	}
	return 0;
}

const char *kbd_layout_name(void)
{
	return s_names[s_layout];
}

void kbd_init(void)
{
	nvs_handle_t h;
	uint8_t l = 2;   /* UK unless KEYB chose another one */
	if (nvs_open("bios", NVS_READONLY, &h) == ESP_OK) {
		nvs_get_u8(h, "keyb", &l);
		nvs_close(h);
	}
	s_layout = l <= 2 ? l : 2;
	xTaskCreatePinnedToCore(repeat_task, "kbd_repeat", 2048, NULL, 5, &s_repeat_task, 0);
	leds_update();   /* Num Lock on at start, as on a PC */
	usb_hid_set_event_hook(key_event);
	xTaskCreatePinnedToCore(usb_hid_task, "usb_host", 4096, NULL, 5, NULL, 0);
}
