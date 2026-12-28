/*
 * USB HID input for ESP32_QUAKE2, on TinyUSB's host stack.
 *
 * The Olimex ESP32-P4-PC routes its USB-A ports through an onboard High-Speed hub.
 * espressif/usb has no split-transaction (TT) support, so Low/Full-Speed keyboards and
 * mice behind that hub never enumerate. TinyUSB's DWC2 host driver does split
 * transactions (same approach as the bmds project, which works on this board).
 *
 * Interface towards input.c is unchanged: usb_hid_task() and usb_hid_receive_hid_event().
 */

#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_private/usb_phy.h"
#include "tusb.h"
#include "hid_ev.h"
#include "usb_hid.h"
#include "esp_timer.h"
#include "bios.h"

static const char *TAG = "usb_hid";

#define USB_RHPORT       1            /* TinyUSB's number for the P4 high-speed controller */
#define HUB_RESET_GPIO   21           /* Olimex ESP32-P4-PC: onboard hub reset, active low */
#define HUB_RESET_MS     10

#define MAX_HID          8

typedef enum { HID_KIND_NONE = 0, HID_KIND_KEYBOARD, HID_KIND_MOUSE, HID_KIND_GENERIC } hid_kind_t;

typedef struct {
	hid_kind_t kind;
	uint8_t addr;
	uint8_t inst;
	uint8_t prev_keys[6];
	uint8_t prev_mods;
	uint8_t prev_buttons;
	hidev_device_t *dev;      /* report-descriptor parser, for non-boot devices */
	hidev_mouse_t ml;         /* mouse: report layout from the descriptor */
	bool has_layout;          /* mouse: ml is valid, SET_PROTOCOL(report) asked */
	volatile bool report_mode;   /* mouse: the device now sends reports in that layout */
	volatile bool armed;      /* an IN transfer is queued for the next report */
	uint8_t part[8];          /* keyboard: a report that arrived in pieces, so far */
	uint8_t part_len;
	uint32_t part_ms;
	/* keyboard resync: GET_REPORT while a key is down (see usb_hid_task) */
	uint8_t gr_buf[8];
	bool gr_pending;
	uint32_t gr_ms;           /* when the last one was asked */
	uint32_t rep_count;       /* interrupt reports so far */
	uint32_t gr_rep_count;    /* rep_count when the GET_REPORT was asked */
	/* keyboard LEDs: SET_REPORT(output) when they differ from s_leds */
	uint8_t led_buf;          /* the value being sent */
	uint8_t led_sent;         /* the keyboard's LEDs as last set (0xFF: unknown) */
	bool led_pending;
	uint32_t led_ms;          /* when the last request was sent (retry pacing) */
} hid_slot_t;

static hid_slot_t s_hid[MAX_HID];
static volatile uint8_t s_leds;   /* HID LED bits wanted on every keyboard */

void usb_hid_set_leds(uint8_t leds)
{
	s_leds = leds;   /* sent by the USB task (TinyUSB is not thread-safe) */
}
static QueueHandle_t hidev_event_queue = NULL;

static void (*volatile s_hook)(const hid_ev_t *ev);

void usb_hid_set_event_hook(void (*hook)(const hid_ev_t *ev))
{
	s_hook = hook;
}

static void hidev_cb(hid_ev_t *event)
{
	if (s_hook) {
		s_hook(event);
		return;
	}
	if (!hidev_event_queue)
		return;
	/* Never block the USB task: if the queue is full, drop the oldest event. */
	if (xQueueSend(hidev_event_queue, event, 0) != pdTRUE) {
		hid_ev_t discard;
		xQueueReceive(hidev_event_queue, &discard, 0);
		xQueueSend(hidev_event_queue, event, 0);
	}
}

int usb_hid_receive_hid_event(hid_ev_t *ev)
{
	if (!hidev_event_queue)
		return 0;
	return xQueueReceive(hidev_event_queue, ev, 0);
}

static void send_key(int keycode, bool down)
{
	hid_ev_t ev = { .type = down ? HIDEV_EVENT_KEY_DOWN : HIDEV_EVENT_KEY_UP };
	ev.key.keycode = keycode;
	hidev_cb(&ev);
}

static hid_slot_t *slot_find(uint8_t addr, uint8_t inst)
{
	for (int i = 0; i < MAX_HID; i++)
		if (s_hid[i].kind != HID_KIND_NONE && s_hid[i].addr == addr && s_hid[i].inst == inst)
			return &s_hid[i];
	return NULL;
}

static bool contains(const uint8_t *keys, uint8_t k)
{
	for (int i = 0; i < 6; i++)
		if (keys[i] == k)
			return true;
	return false;
}

/* Boot keyboard report: modifiers, reserved, 6 key usages. */
static bool keys_down(const hid_slot_t *s);

static void keyboard_report(hid_slot_t *s, const uint8_t *data, uint16_t len)
{
	if (len < 8)
		return;
	const uint8_t mods = data[0];
	const uint8_t *keys = &data[2];

	/* Rollover error (all 0x01): ignore the report. */
	if (keys[0] == 0x01)
		return;

	const uint8_t changed = mods ^ s->prev_mods;
	for (int b = 0; b < 8; b++)
		if (changed & (1 << b))
			send_key(0xE0 + b, (mods & (1 << b)) != 0);   /* KEY_LEFTCTRL .. KEY_RIGHTMETA */

	for (int i = 0; i < 6; i++)
		if (s->prev_keys[i] > 0x03 && !contains(keys, s->prev_keys[i]))
			send_key(s->prev_keys[i], false);
	for (int i = 0; i < 6; i++)
		if (keys[i] > 0x03 && !contains(s->prev_keys, keys[i]))
			send_key(keys[i], true);

	s->prev_mods = mods;
	memcpy(s->prev_keys, keys, 6);
}

/* Boot mouse report: buttons, dx, dy and (on most mice) a wheel byte. */
static void mouse_report(hid_slot_t *s, const uint8_t *data, uint16_t len)
{
	if (len < 3)
		return;
	const int8_t dx = (int8_t)data[1];
	const int8_t dy = (int8_t)data[2];
	if (dx || dy) {
		hid_ev_t ev = { .type = HIDEV_EVENT_MOUSE_MOTION };
		ev.mouse_motion.dx = dx;
		ev.mouse_motion.dy = dy;
		hidev_cb(&ev);
	}
	const uint8_t btn = data[0] & 0x07;
	for (int b = 0; b < 3; b++) {
		const uint8_t m = 1 << b;
		if ((btn ^ s->prev_buttons) & m) {
			hid_ev_t ev = { .type = (btn & m) ? HIDEV_EVENT_MOUSE_BUTTONDOWN : HIDEV_EVENT_MOUSE_BUTTONUP, .no = b };
			hidev_cb(&ev);
		}
	}
	s->prev_buttons = btn;
	if (len >= 4 && data[3]) {
		hid_ev_t ev = { .type = HIDEV_EVENT_MOUSE_WHEEL };
		ev.mouse_wheel.d = (int8_t)data[3];
		hidev_cb(&ev);
	}
}

/* Report-protocol mouse report, decoded with the layout of its report descriptor: the
 * boot report of many mice has no wheel byte. */
static void mouse_report_desc(hid_slot_t *s, const uint8_t *data, uint16_t len)
{
	const hidev_mouse_t *m = &s->ml;
	if (m->report_id) {
		if (len < 2 || data[0] != m->report_id)
			return;   /* another report of the device (keys, consumer...) */
		data++;
		len--;
	}
	uint8_t b[4];
	b[0] = 0;
	for (int i = 0; i < 3; i++)
		if (hidev_mouse_field(data, len, &m->button[i]))
			b[0] |= 1 << i;
	int32_t dx = hidev_mouse_field(data, len, &m->x);
	int32_t dy = hidev_mouse_field(data, len, &m->y);
	int32_t w = hidev_mouse_field(data, len, &m->wheel);
	b[1] = (uint8_t)(dx < -127 ? -127 : dx > 127 ? 127 : dx);
	b[2] = (uint8_t)(dy < -127 ? -127 : dy > 127 ? 127 : dy);
	b[3] = (uint8_t)(w < -127 ? -127 : w > 127 ? 127 : w);
	mouse_report(s, b, 4);
}

/* number of mice attached; *wheel set if one of them reports a wheel */
int usb_hid_mice(bool *wheel)
{
	int n = 0;
	*wheel = false;
	for (int i = 0; i < MAX_HID; i++)
		if (s_hid[i].kind == HID_KIND_MOUSE) {
			n++;
			if (s_hid[i].has_layout && s_hid[i].ml.wheel.size)
				*wheel = true;
		}
	return n;
}

void tuh_hid_set_protocol_complete_cb(uint8_t dev_addr, uint8_t idx, uint8_t protocol)
{
	hid_slot_t *s = slot_find(dev_addr, idx);
	if (s && s->kind == HID_KIND_MOUSE && s->has_layout) {
		s->report_mode = (protocol == HID_PROTOCOL_REPORT);
		ESP_LOGI(TAG, "dev %u HID %u: mouse in %s protocol", dev_addr, idx, s->report_mode ? "report" : "boot");
	}
}

static void release_all(hid_slot_t *s)
{
	if (s->kind == HID_KIND_KEYBOARD) {
		for (int b = 0; b < 8; b++)
			if (s->prev_mods & (1 << b))
				send_key(0xE0 + b, false);
		for (int i = 0; i < 6; i++)
			if (s->prev_keys[i] > 0x03)
				send_key(s->prev_keys[i], false);
	} else if (s->kind == HID_KIND_MOUSE) {
		for (int b = 0; b < 3; b++)
			if (s->prev_buttons & (1 << b)) {
				hid_ev_t ev = { .type = HIDEV_EVENT_MOUSE_BUTTONUP, .no = b };
				hidev_cb(&ev);
			}
	}
}

/* ---------------- TinyUSB callbacks (run on the USB task) ---------------- */

/* diag: the last USB attach/detach events, for the Ctrl+\ dump */
#define DEVLOG_N 16
static struct { uint32_t ms; uint16_t vid, pid; uint8_t addr, on; } s_devlog[DEVLOG_N];
static volatile uint32_t s_devlog_w;

static void devlog(uint8_t daddr, uint16_t vid, uint16_t pid, uint8_t on)
{
	const uint32_t i = s_devlog_w % DEVLOG_N;
	s_devlog[i].ms = (uint32_t)(esp_timer_get_time() / 1000);
	s_devlog[i].addr = daddr;
	s_devlog[i].vid = vid;
	s_devlog[i].pid = pid;
	s_devlog[i].on = on;
	s_devlog_w++;
}

void tuh_mount_cb(uint8_t daddr)
{
	uint16_t vid = 0, pid = 0;
	tuh_vid_pid_get(daddr, &vid, &pid);
	devlog(daddr, vid, pid, 1);
	ESP_LOGI(TAG, "device %u mounted (%04x:%04x)", daddr, vid, pid);
}

void tuh_umount_cb(uint8_t daddr)
{
	devlog(daddr, 0, 0, 0);
	ESP_LOGI(TAG, "device %u removed", daddr);
}

void tuh_hid_mount_cb(uint8_t dev_addr, uint8_t idx, const uint8_t *desc_report, uint16_t desc_len)
{
	const uint8_t proto = tuh_hid_interface_protocol(dev_addr, idx);
	hid_slot_t *s = NULL;
	for (int i = 0; i < MAX_HID; i++)
		if (s_hid[i].kind == HID_KIND_NONE) { s = &s_hid[i]; break; }
	if (!s) {
		ESP_LOGW(TAG, "dev %u HID %u: no free slot", dev_addr, idx);
		return;
	}
	memset(s, 0, sizeof(*s));
	s->led_sent = 0xFF;
	s->addr = dev_addr;
	s->inst = idx;
	if (proto == HID_ITF_PROTOCOL_KEYBOARD) {
		s->kind = HID_KIND_KEYBOARD;
		ESP_LOGI(TAG, "dev %u HID %u: keyboard", dev_addr, idx);
	} else if (proto == HID_ITF_PROTOCOL_MOUSE) {
		s->kind = HID_KIND_MOUSE;
		ESP_LOGI(TAG, "dev %u HID %u: mouse", dev_addr, idx);
		mouse_attached();
		/* boot reports often lack the wheel: switch to report protocol when the
		 * descriptor tells where X, Y and the rest are */
		if (desc_report && desc_len && hidev_mouse_layout(desc_report, desc_len, &s->ml)) {
			s->has_layout = true;
			if (!tuh_hid_set_protocol(dev_addr, idx, HID_PROTOCOL_REPORT))
				s->has_layout = false;
		}
	} else {
		/* Not a boot interface: parse reports with its report descriptor. */
		s->dev = hidev_device_from_descriptor((uint8_t *)desc_report, desc_len, dev_addr, &hidev_cb);
		if (!s->dev) {
			ESP_LOGI(TAG, "dev %u HID %u: unsupported, ignored", dev_addr, idx);
			return;
		}
		s->kind = HID_KIND_GENERIC;
		ESP_LOGI(TAG, "dev %u HID %u: generic (report protocol)", dev_addr, idx);
	}
	s->armed = tuh_hid_receive_report(dev_addr, idx);
	if (!s->armed)
		ESP_LOGW(TAG, "dev %u HID %u: cannot request report (retrying)", dev_addr, idx);
}

void tuh_hid_umount_cb(uint8_t dev_addr, uint8_t idx)
{
	hid_slot_t *s = slot_find(dev_addr, idx);
	if (!s)
		return;
	release_all(s);
	if (s->kind == HID_KIND_MOUSE)
		mouse_detached();
	/* hidev_device_t has no free function: the leak is bounded by the replug count. */
	memset(s, 0, sizeof(*s));
	ESP_LOGI(TAG, "dev %u HID %u: removed", dev_addr, idx);
}

static uint32_t s_kbd_whole, s_kbd_head, s_kbd_tail, s_kbd_tail_lost;   /* reports, for the dump */

void tuh_hid_report_received_cb(uint8_t dev_addr, uint8_t idx, const uint8_t *report, uint16_t len)
{
	hid_slot_t *s = slot_find(dev_addr, idx);
	if (s && s->kind == HID_KIND_KEYBOARD) {
		kbdlog_add(len > 0 ? 'R' : 'E', report, len);
		s->rep_count++;
	}
	if (s && s->kind == HID_KIND_KEYBOARD && len > 0) {
		/* A low-speed keyboard's 8-byte report crosses the board's high-speed hub as a split
		 * transaction; when it straddles a microframe the hub returns it in two pieces
		 * (seen: 5+3, 6+2) and the slave-mode DWC2 driver completes a transfer for each.
		 * The tail piece is sometimes lost, so the head (modifiers and the first keys) is
		 * used at once, the missing keys taken as up; a tail that follows within 20 ms
		 * completes the report, which is applied again (no change makes no events).
		 * A short piece with no head before it is ignored: taken as a head it would
		 * release every key. */
		const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
		if (s->part_len && now - s->part_ms > 20) {
			kbdlog_add('T', s->part, s->part_len);   /* the tail never came */
			s_kbd_tail_lost++;
			s->part_len = 0;
		}
		if (len < 8) {
			if (s->part_len == 0 && len >= 4) {          /* head */
				memset(s->part, 0, 8);
				memcpy(s->part, report, len);
				s->part_len = len;
				s->part_ms = now;
				kbdlog_add('H', s->part, 8);
				s_kbd_head++;
				keyboard_report(s, s->part, 8);
			} else if (s->part_len && s->part_len + len <= 8) {   /* tail */
				memcpy(s->part + s->part_len, report, len);
				s->part_len = 0;
				kbdlog_add('C', s->part, 8);
				s_kbd_tail++;
				keyboard_report(s, s->part, 8);
			} else if (len <= 3 && !(report[0] | report[1] | (len > 2 ? report[2] : 0)) && keys_down(s)) {
				/* an empty tail with its head lost, while keys are held: the keyboard sends a
				 * report only when something changes, and with keys down that is almost always
				 * the release (seen: Enter held for 1.7 s, repeating, until the next key).
				 * The keys go up, the modifiers are kept (the head had them). */
				uint8_t up[8] = { s->prev_mods };
				kbdlog_add('L', report, len);            /* lost head: keys released */
				keyboard_report(s, up, 8);
				s->part_len = 0;
			} else {
				kbdlog_add('I', report, len);            /* ignored */
				s->part_len = 0;
			}
			len = 0;   /* handled here */
		} else {
			s->part_len = 0;   /* a whole report: any head waiting is old news */
			s_kbd_whole++;
		}
	}
	if (s && len > 0) {
		if (s->kind == HID_KIND_KEYBOARD)
			keyboard_report(s, report, len);
		else if (s->kind == HID_KIND_MOUSE && s->report_mode)
			mouse_report_desc(s, report, len);
		else if (s->kind == HID_KIND_MOUSE)
			mouse_report(s, report, len);
		else if (s->kind == HID_KIND_GENERIC && s->dev)
			hidev_parse_report(s->dev, (uint8_t *)report, 0);
	}
	/* re-arm; if that fails the task loop retries, so the keyboard never goes deaf */
	const bool ok = tuh_hid_receive_report(dev_addr, idx);
	if (s)
		s->armed = ok;
}

/* Off: the keyboard on the board answers GET_REPORT with all keys up even while one is
 * held, which released the key and pressed it again ("ddir" when typing overlapped). */
#define KBD_GET_REPORT_RESYNC 0

/* GET_REPORT answer: the keyboard's state now, through a control transfer (retried by the
 * stack), so a lost interrupt report (a release, mostly) is put right. Ignored if an
 * interrupt report came in meanwhile: that one is newer. */
void tuh_hid_get_report_complete_cb(uint8_t dev_addr, uint8_t idx, uint8_t report_id, uint8_t report_type, uint16_t len)
{
	(void)report_id; (void)report_type;
	hid_slot_t *s = slot_find(dev_addr, idx);
	if (!s || s->kind != HID_KIND_KEYBOARD)
		return;
	s->gr_pending = false;
	if (len == 8 && s->rep_count == s->gr_rep_count) {
		kbdlog_add('G', s->gr_buf, 8);
		keyboard_report(s, s->gr_buf, 8);
	}
}

void tuh_hid_set_report_complete_cb(uint8_t dev_addr, uint8_t idx, uint8_t report_id, uint8_t report_type, uint16_t len)
{
	(void)report_id; (void)report_type;
	hid_slot_t *s = slot_find(dev_addr, idx);
	if (!s || s->kind != HID_KIND_KEYBOARD)
		return;
	s->led_pending = false;
	if (len)
		s->led_sent = s->led_buf;   /* on failure the task loop tries again */
}

static bool keys_down(const hid_slot_t *s)
{
	if (s->prev_mods)
		return true;
	for (int i = 0; i < 6; i++)
		if (s->prev_keys[i])
			return true;
	return false;
}

/* ---------------- Task ---------------- */

void usb_hid_task(void *arg)
{
	(void)arg;
	hidev_event_queue = xQueueCreate(64, sizeof(hid_ev_t));

	/* Hold the onboard hub in reset while the controller is set up. */
	const gpio_config_t io = {
		.pin_bit_mask = 1ULL << HUB_RESET_GPIO,
		.mode = GPIO_MODE_OUTPUT,
	};
	gpio_config(&io);
	gpio_set_level(HUB_RESET_GPIO, 0);

	/* UTMI PHY from ESP-IDF; TinyUSB drives the DWC2 controller. */
	usb_phy_config_t phy = {
		.controller = USB_PHY_CTRL_OTG,
		.target = USB_PHY_TARGET_UTMI,
		.otg_mode = USB_OTG_MODE_HOST,
		.otg_speed = USB_PHY_SPEED_UNDEFINED,
	};
	usb_phy_handle_t phy_hdl = NULL;
	esp_err_t err = usb_new_phy(&phy, &phy_hdl);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "usb_new_phy failed: %s", esp_err_to_name(err));
		vTaskDelete(NULL);
	}

	const tusb_rhport_init_t rh = { .role = TUSB_ROLE_HOST, .speed = TUSB_SPEED_HIGH };
	if (!tuh_rhport_init(USB_RHPORT, &rh)) {
		ESP_LOGE(TAG, "tuh_rhport_init failed");
		usb_del_phy(phy_hdl);
		vTaskDelete(NULL);
	}

	vTaskDelay(pdMS_TO_TICKS(HUB_RESET_MS));
	gpio_set_level(HUB_RESET_GPIO, 1);
	ESP_LOGI(TAG, "TinyUSB host started, waiting for HID devices");

	for (;;) {
		tuh_task_ext(10, false);
		midi_poll();
		for (int i = 0; i < MAX_HID; i++) {
			hid_slot_t *h = &s_hid[i];
			if (h->kind != HID_KIND_NONE && !h->armed && tuh_hid_mounted(h->addr, h->inst))
				h->armed = tuh_hid_receive_report(h->addr, h->inst);
			/* this keyboard ignores SET_IDLE, and a report lost behind the hub is never sent
			 * again: while a key is down, ask its state every 100 ms (before the 500 ms
			 * repeat delay, so a lost release no longer repeats the key) */
			/* keyboard LEDs (Num, Caps, Scroll Lock); a failed request is retried after 250 ms */
			if (h->kind == HID_KIND_KEYBOARD && !h->led_pending && h->led_sent != s_leds) {
				const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
				if (h->led_sent == 0xFF || h->led_ms == 0 || now - h->led_ms >= 250 || h->led_buf != s_leds) {
					h->led_buf = s_leds;
					h->led_ms = now ? now : 1;
					h->led_pending = tuh_hid_set_report(h->addr, h->inst, 0, HID_REPORT_TYPE_OUTPUT, &h->led_buf, 1);
				}
			}
			if (KBD_GET_REPORT_RESYNC && h->kind == HID_KIND_KEYBOARD && !h->gr_pending && keys_down(h)) {
				const uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
				if (now - h->gr_ms >= 100) {
					h->gr_ms = now;
					h->gr_rep_count = h->rep_count;
					h->gr_pending = tuh_hid_get_report(h->addr, h->inst, 0, HID_REPORT_TYPE_INPUT, h->gr_buf, 8);
				}
			}
		}
	}
}

/* ---------------- keyboard diagnostics log (dumped on serial with Ctrl+\) ---------------- */

typedef struct {
	uint32_t ms;
	char type;          /* R report, E failed transfer, D/U key down/up, P char pushed, X push dropped */
	uint8_t n;          /* R: identical reports that followed */
	uint16_t len;       /* R/E: transfer length */
	uint8_t d[8];
} kbdlog_t;

#define KBDLOG_N 256
static kbdlog_t s_log[KBDLOG_N];
static volatile uint32_t s_log_w;
static uint8_t s_log_lastrep[8];

void kbdlog_add(char type, const uint8_t *d, int n)
{
	if (0 && type == 'R' && s_log_w && n == 8 && !memcmp(d, s_log_lastrep, 8)) {
		/* the keyboard's idle report: count it on the last report entry, if that is the newest */
		kbdlog_t *e = &s_log[(s_log_w - 1) % KBDLOG_N];
		if (e->type == 'R' && e->n < 255) {
			e->n++;
			return;
		}
	}
	kbdlog_t *e = &s_log[s_log_w % KBDLOG_N];
	e->ms = (uint32_t)(esp_timer_get_time() / 1000);
	e->type = type;
	e->n = 0;
	e->len = n;
	memset(e->d, 0, 8);
	if (d && n > 0)
		memcpy(e->d, d, n > 8 ? 8 : n);
	if (type == 'R' && n == 8)
		memcpy(s_log_lastrep, d, 8);
	s_log_w++;
}

extern volatile uint32_t g_hid_xfer_ok, g_hid_xfer_err;
extern volatile uint32_t tuh_dwc2_unhandled_halts, tuh_dwc2_unhandled_hcint;

void kbdlog_dump(void)
{
	char line[200];
	int n = snprintf(line, sizeof(line), "\r\n=== KBD LOG now %lu ms, xfer ok %lu err %lu, unhandled halts %lu (hcint %lx)\r\n",
	                 (unsigned long)(esp_timer_get_time() / 1000), (unsigned long)g_hid_xfer_ok,
	                 (unsigned long)g_hid_xfer_err, (unsigned long)tuh_dwc2_unhandled_halts,
	                 (unsigned long)tuh_dwc2_unhandled_hcint);
	con_serial_raw(line, n);
	for (int i = 0; i < MAX_HID; i++)
		if (s_hid[i].kind != HID_KIND_NONE) {
			n = snprintf(line, sizeof(line), "slot %d kind %d addr %u inst %u armed %d layout %d report %d id %d wheel %u@%u\r\n",
			             i, s_hid[i].kind, s_hid[i].addr, s_hid[i].inst, s_hid[i].armed, s_hid[i].has_layout,
			             s_hid[i].report_mode, s_hid[i].ml.report_id, s_hid[i].ml.wheel.size, s_hid[i].ml.wheel.pos);
			con_serial_raw(line, n);
		}
	const uint32_t w = s_log_w;
	for (uint32_t i = w > KBDLOG_N ? w - KBDLOG_N : 0; i < w; i++) {
		const kbdlog_t *e = &s_log[i % KBDLOG_N];
		n = snprintf(line, sizeof(line), "%8lu %c %02x %02x %02x %02x %02x %02x %02x %02x x%u len %u\r\n", (unsigned long)e->ms,
		             e->type, e->d[0], e->d[1], e->d[2], e->d[3], e->d[4], e->d[5], e->d[6], e->d[7], e->n, e->len);
		con_serial_raw(line, n);
	}
	extern volatile uint32_t tuh_dwc2_irqs;
	const uint32_t i0 = tuh_dwc2_irqs;
	vTaskDelay(pdMS_TO_TICKS(100));
	n = snprintf(line, sizeof(line), "USB interrupts: %lu/s (total %lu)\r\n",
	             (unsigned long)(tuh_dwc2_irqs - i0) * 10, (unsigned long)tuh_dwc2_irqs);
	con_serial_raw(line, n);
	extern volatile uint32_t tuh_dwc2_mdata, tuh_dwc2_mdata_fail, tuh_dwc2_csplit_retry;
	n = snprintf(line, sizeof(line), "Keyboard reports: whole %lu, in pieces %lu (tail came %lu, lost %lu); "
	             "MDATA splits continued %lu, given up %lu; complete splits retried after an error %lu\r\n",
	             (unsigned long)s_kbd_whole, (unsigned long)s_kbd_head, (unsigned long)s_kbd_tail,
	             (unsigned long)s_kbd_tail_lost, (unsigned long)tuh_dwc2_mdata, (unsigned long)tuh_dwc2_mdata_fail,
	             (unsigned long)tuh_dwc2_csplit_retry);
	con_serial_raw(line, n);
	extern volatile uint32_t tuh_dwc2_nyet_giveup, tuh_dwc2_split_delayed;
	n = snprintf(line, sizeof(line), "Periodic splits given up after too many NYETs: %lu; start splits moved to an early microframe: %lu\r\n",
	             (unsigned long)tuh_dwc2_nyet_giveup, (unsigned long)tuh_dwc2_split_delayed);
	con_serial_raw(line, n);
	extern void tuh_dwc2_dump(void);
	tuh_dwc2_dump();   /* the channels in use */
	extern volatile uint32_t tuh_dwc2_dpid[4], tuh_dwc2_dlen[9];
	n = snprintf(line, sizeof(line), "Periodic split IN data: DATA0 %lu DATA2 %lu DATA1 %lu MDATA %lu; bytes 0-8:",
	             (unsigned long)tuh_dwc2_dpid[0], (unsigned long)tuh_dwc2_dpid[1], (unsigned long)tuh_dwc2_dpid[2],
	             (unsigned long)tuh_dwc2_dpid[3]);
	for (int i = 0; i <= 8; i++)
		n += snprintf(line + n, sizeof(line) - n, " %lu", (unsigned long)tuh_dwc2_dlen[i]);
	n += snprintf(line + n, sizeof(line) - n, "\r\n");
	con_serial_raw(line, n);
	for (uint8_t a = 1; a <= CFG_TUH_DEVICE_MAX + CFG_TUH_HUB; a++)
		if (tuh_mounted(a)) {
			uint16_t vid = 0, pid = 0;
			tuh_vid_pid_get(a, &vid, &pid);
			n = snprintf(line, sizeof(line), "device %u: %04x:%04x\r\n", a, vid, pid);
			con_serial_raw(line, n);
		}
	const uint32_t dw = s_devlog_w;
	for (uint32_t i = dw > DEVLOG_N ? dw - DEVLOG_N : 0; i < dw; i++) {
		n = snprintf(line, sizeof(line), "%8lu %s addr %u %04x:%04x\r\n", (unsigned long)s_devlog[i % DEVLOG_N].ms,
		             s_devlog[i % DEVLOG_N].on ? "mount " : "remove", s_devlog[i % DEVLOG_N].addr,
		             s_devlog[i % DEVLOG_N].vid, s_devlog[i % DEVLOG_N].pid);
		con_serial_raw(line, n);
	}
	midi_dump();
	con_serial_raw("=== END\r\n", 9);
}

