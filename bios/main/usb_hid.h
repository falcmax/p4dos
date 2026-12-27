#include "hid_ev.h"

void usb_hid_task(void *arg);
void kbdlog_add(char type, const uint8_t *d, int n);
void kbdlog_dump(void);
void usb_hid_set_leds(uint8_t leds);   /* HID LED bits: 1 Num, 2 Caps, 4 Scroll Lock */
int usb_hid_receive_hid_event(hid_ev_t *ev);
void mouse_hid_event(const hid_ev_t *ev);   /* mouse.c */
void mouse_attached(void);

/* Galagino: handle every event in the USB task as it arrives instead of
 * queueing it (a full queue drops events, e.g. a key press). */
void usb_hid_set_event_hook(void (*hook)(const hid_ev_t *ev));
