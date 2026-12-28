/*
 * MIDI: USB MIDI 1.0 devices (keyboards, controllers, sound modules), API 10.
 *
 * TinyUSB's MIDI host driver (class/midi/midi_host.c) opens the device's MIDI streaming
 * interface; this file sits on its callbacks, all of which run in the USB task (usb_hid.c):
 *  - input: every 4-byte USB-MIDI packet becomes a p4dos_midi_t in one ring (1024 events),
 *    with the time it came and the port (device) and cable it came from;
 *  - output: programs queue bytes (midi_write) in a ring per port, and the USB task sends
 *    them (midi_poll), since TinyUSB may only be called from the task that runs it.
 * The ring has one reader at a time: the first midi_read of a program drops what came
 * before, so a program does not get the notes played while the shell was running.
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "tusb.h"
#include "bios.h"

#define MAX_PORTS  P4DOS_MIDI_PORTS
#define RX_RING    1024           /* events, power of two */
#define TX_RING    1024           /* bytes per port, power of two */

typedef struct {
	volatile bool mounted;
	uint8_t daddr;
	uint16_t vid, pid;
	uint8_t in_cables, out_cables;
	char name[48];
	uint16_t str[40];           /* UTF-16 product string as it comes */
	uint8_t tx[TX_RING];
	volatile uint32_t tx_wr, tx_rd;
} midi_port_t;

static const char *TAG = "midi";
static midi_port_t s_port[MAX_PORTS];
static p4dos_midi_t s_rx[RX_RING];
static volatile uint32_t s_rx_wr, s_rx_rd;
static volatile uint32_t s_rx_lost;
static volatile uint32_t s_rx_bad;   /* packets whose CIN does not match the status byte */
static proc_t *s_reader;
static portMUX_TYPE s_tx_mux = portMUX_INITIALIZER_UNLOCKED;

/* bytes in a message from its status byte (0 for a data byte or a SysEx byte) */
static int msg_len(uint8_t st)
{
	if (st < 0x80)
		return 0;
	if (st < 0xF0)
		return (st & 0xE0) == 0xC0 ? 2 : 3;   /* Cx program, Dx pressure: 2 */
	switch (st) {
	case 0xF1: case 0xF3: return 2;
	case 0xF2: return 3;
	case 0xF0: case 0xF7: return 0;            /* SysEx: by the packet's CIN */
	default: return 1;
	}
}

static void product_cb(tuh_xfer_t *xfer)
{
	const int i = (int)xfer->user_data;
	if (i < 0 || i >= MAX_PORTS || xfer->result != XFER_RESULT_SUCCESS)
		return;
	midi_port_t *p = &s_port[i];
	/* string descriptor: bLength, bDescriptorType, then UTF-16LE */
	const uint8_t *d = (const uint8_t *)p->str;
	int n = (d[0] - 2) / 2, o = 0;
	if (n > (int)(sizeof p->str / 2) - 1)
		n = sizeof p->str / 2 - 1;
	for (int k = 0; k < n && o < (int)sizeof p->name - 1; k++) {
		const uint16_t c = d[2 + 2 * k] | (d[3 + 2 * k] << 8);
		p->name[o++] = c >= 32 && c < 127 ? (char)c : '?';
	}
	while (o > 0 && p->name[o - 1] == ' ')
		o--;
	if (o)
		p->name[o] = 0;
	ESP_LOGI(TAG, "port %d: %s", i, p->name);
}

void tuh_midi_mount_cb(uint8_t idx, const tuh_midi_mount_cb_t *m)
{
	if (idx >= MAX_PORTS)
		return;
	midi_port_t *p = &s_port[idx];
	p->daddr = m->daddr;
	p->in_cables = m->rx_cable_count;
	p->out_cables = m->tx_cable_count;
	tuh_vid_pid_get(m->daddr, &p->vid, &p->pid);
	snprintf(p->name, sizeof p->name, "USB MIDI %04X:%04X", p->vid, p->pid);
	p->tx_wr = p->tx_rd = 0;
	memset(p->str, 0, sizeof p->str);
	tuh_descriptor_get_product_string(m->daddr, 0x0409, p->str, sizeof p->str, product_cb, idx);
	p->mounted = true;
	ESP_LOGI(TAG, "port %d: device %u, %u in / %u out cables", idx, m->daddr,
	         m->rx_cable_count, m->tx_cable_count);
}

void tuh_midi_umount_cb(uint8_t idx)
{
	if (idx < MAX_PORTS) {
		s_port[idx].mounted = false;
		ESP_LOGI(TAG, "port %d removed", idx);
	}
}

static void rx_push(uint8_t port, const uint8_t pk[4])
{
	const uint8_t cin = pk[0] & 0x0F;
	/* a channel message: the CIN is its status nibble (a packet that came damaged, or out of
	 * step, would otherwise give stray messages, a Program Change among them) */
	if (cin >= 0x8 && cin <= 0xE && (pk[1] >> 4) != cin) {
		s_rx_bad++;
		return;
	}
	if (cin < 0x8 && cin >= 0x2 && pk[1] >= 0x80 && pk[1] < 0xF0) {
		s_rx_bad++;   /* a system CIN with a channel status */
		return;
	}
	int len = msg_len(pk[1]);
	if (!len) {
		/* SysEx and the like: the CIN says how many bytes are in the packet */
		static const uint8_t cin_len[16] = { 0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1 };
		len = cin_len[cin];
		if (!len)
			return;   /* reserved, or an empty packet */
	}
	const uint32_t wr = s_rx_wr;
	if (wr - s_rx_rd >= RX_RING) {
		s_rx_lost++;
		return;
	}
	p4dos_midi_t *e = &s_rx[wr & (RX_RING - 1)];
	e->time_ms = (uint32_t)(esp_timer_get_time() / 1000);
	e->port = port;
	e->cable = pk[0] >> 4;
	e->len = (uint8_t)len;
	e->msg[0] = pk[1];
	e->msg[1] = len > 1 ? pk[2] : 0;
	e->msg[2] = len > 2 ? pk[3] : 0;
	__atomic_store_n(&s_rx_wr, wr + 1, __ATOMIC_RELEASE);
}

void tuh_midi_rx_cb(uint8_t idx, uint32_t xferred_bytes)
{
	(void)xferred_bytes;
	uint8_t pk[4];
	while (tuh_midi_packet_read(idx, pk))
		if (idx < MAX_PORTS && pk[0] | pk[1] | pk[2] | pk[3])
			rx_push(idx, pk);
}

/* USB task: send what the programs queued */
void midi_poll(void)
{
	for (int i = 0; i < MAX_PORTS; i++) {
		midi_port_t *p = &s_port[i];
		if (!p->mounted || !p->out_cables)
			continue;
		bool sent = false;
		while (p->tx_rd != p->tx_wr) {
			uint8_t buf[64];
			uint32_t n = 0, rd = p->tx_rd;
			while (rd != p->tx_wr && n < sizeof buf)
				buf[n++] = p->tx[rd++ & (TX_RING - 1)];
			const uint32_t q = tuh_midi_stream_write((uint8_t)i, 0, buf, n);
			p->tx_rd += q;
			sent |= q > 0;
			if (q < n)
				break;   /* TinyUSB's buffer is full: the rest next time */
		}
		(void)sent;
		tuh_midi_write_flush((uint8_t)i);   /* also what an earlier call could not send */
	}
}

/* ---- API 10 ---- */

int midi_info(int port, p4dos_midi_info_t *info)
{
	if (port < 0 || port >= MAX_PORTS || !info)
		return -P4DOS_EINVAL;
	const midi_port_t *p = &s_port[port];
	if (!p->mounted)
		return 0;
	memset(info, 0, sizeof *info);
	info->size = sizeof *info;
	info->vid = p->vid;
	info->pid = p->pid;
	info->in_cables = p->in_cables;
	info->out_cables = p->out_cables;
	strlcpy(info->name, p->name, sizeof info->name);
	return 1;
}

int midi_read(p4dos_midi_t *ev, int max)
{
	if (!ev || max < 0)
		return -P4DOS_EINVAL;
	proc_t *const me = proc_current();
	if (me != s_reader) {
		s_reader = me;
		s_rx_rd = s_rx_wr;    /* a new reader: what came before is not for it */
	}
	int n = 0;
	uint32_t rd = s_rx_rd;
	const uint32_t wr = __atomic_load_n(&s_rx_wr, __ATOMIC_ACQUIRE);
	while (n < max && rd != wr)
		ev[n++] = s_rx[rd++ & (RX_RING - 1)];
	s_rx_rd = rd;
	return n;
}

int midi_write(int port, const uint8_t *data, int len)
{
	if (port < 0 || port >= MAX_PORTS || !data || len < 0)
		return -P4DOS_EINVAL;
	midi_port_t *p = &s_port[port];
	if (!p->mounted)
		return -P4DOS_ENODEV;
	if (!p->out_cables)
		return -P4DOS_ENOSYS;
	int n = 0;
	taskENTER_CRITICAL(&s_tx_mux);
	while (n < len && p->tx_wr - p->tx_rd < TX_RING)
		p->tx[p->tx_wr++ & (TX_RING - 1)] = data[n++];
	taskEXIT_CRITICAL(&s_tx_mux);
	return n;
}

void midi_proc_end(proc_t *p)
{
	if (s_reader == p)
		s_reader = NULL;
}

/* POST: how many MIDI devices, and the first one's name */
int midi_ports(const char **first)
{
	int n = 0;
	for (int i = 0; i < MAX_PORTS; i++)
		if (s_port[i].mounted) {
			if (!n && first)
				*first = s_port[i].name;
			n++;
		}
	return n;
}

/* diag (Ctrl+\\ dump): the MIDI ports and what came in */
static volatile uint32_t s_desc_seen;

void tuh_midi_descriptor_cb(uint8_t idx, const tuh_midi_descriptor_cb_t *d)
{
	(void)idx; (void)d;
	s_desc_seen++;
}

void midi_dump(void)
{
	char line[128];
	int n = snprintf(line, sizeof line, "MIDI: interfaces seen %lu, events %lu, lost %lu, bad packets %lu\r\n",
	                 (unsigned long)s_desc_seen, (unsigned long)s_rx_wr, (unsigned long)s_rx_lost,
	                 (unsigned long)s_rx_bad);
	con_serial_raw(line, n);
	/* the last messages */
	const uint32_t wr = s_rx_wr;
	for (uint32_t k = wr > 16 ? wr - 16 : 0; k < wr; k++) {
		const p4dos_midi_t *e = &s_rx[k & (RX_RING - 1)];
		n = snprintf(line, sizeof line, "  %8lu p%u c%u %02X %02X %02X\r\n", (unsigned long)e->time_ms, e->port, e->cable,
		             e->msg[0], e->msg[1], e->msg[2]);
		con_serial_raw(line, n);
	}
	for (int i = 0; i < MAX_PORTS; i++)
		if (s_port[i].mounted) {
			n = snprintf(line, sizeof line, "  port %d: addr %u %04X:%04X in %u out %u \"%s\"\r\n", i, s_port[i].daddr,
			             s_port[i].vid, s_port[i].pid, s_port[i].in_cables, s_port[i].out_cables, s_port[i].name);
			con_serial_raw(line, n);
		}
}
