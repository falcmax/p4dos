/* P4-5 POLYSYNTH - main loop: MIDI in, the PC keyboard as a piano, the audio stream.
 *
 *   PROPHET            the synthesizer (programs in PROPHET.BNK next to the program)
 *   PROPHET /BENCH     CPU load of 1..8 voices playing, without the panel
 *
 * With API 11 the sound is made in the BIOS audio callback (snd_audio_start): the program's
 * audio task renders 128 frames at a time about 12 ms ahead of the output, above the main
 * loop, so neither the panel nor writing the bank interrupts it; notes and changes go to the
 * engine through its queue. With API 10 the loop itself renders whenever fewer than LEAD
 * frames are queued in the stream (~25 ms behind the keys).
 */
#include <stdio.h>
#include <string.h>
#include "synth.h"

P4DOS_PROGRAM(65536, 0);

#define CHUNK   128
#define LEAD    1024

char g_bank_path[200];
perf_t g_perf = { 0.0f, 0.0f, 0, 1.0f };

static int stream = -1;
static int use_cb;                 /* the audio callback renders (API 11) */
static unsigned long gaps;
static volatile uint32_t busy_us;   /* the callback adds to it: 32 bits, one store */
static int keys_dirty;

static void audio_cb(int16_t *frames, int count, void *user)
{
	(void)user;
	const uint64_t t0 = A->time_us();
	engine_render(frames, count);
	busy_us += (uint32_t)(A->time_us() - t0);
}

static void fill(int target)
{
	int16_t buf[CHUNK];
	if (use_cb)
		return;
	int q = A->snd_stream_queued(stream);
	while (q < target) {
		const uint64_t t0 = A->time_us();
		engine_render(buf, CHUNK);
		busy_us += (uint32_t)(A->time_us() - t0);
		A->snd_stream_write(stream, buf, CHUNK, 0);
		q += CHUNK;
	}
}

/* before something slow (writing the bank): ~200 ms of sound queued */
void main_flush_audio(void)
{
	fill(8192);
}

static void midi_in(void)
{
	p4dos_midi_t ev[32];
	int n;
	while ((n = A->midi_read(ev, 32)) > 0)
		for (int i = 0; i < n; i++) {
			const int st = ev[i].msg[0], d1 = ev[i].msg[1] & 127, d2 = ev[i].msg[2] & 127;
			switch (st & 0xF0) {
			case 0x90:
				if (d2) { engine_note_on(d1, d2); keys_dirty = 1; break; }
				/* velocity 0: note off */
			case 0x80:
				engine_note_off(d1);
				keys_dirty = 1;
				break;
			case 0xB0:
				switch (d1) {
				case 1: g_perf.wheel = d2 / 127.0f; break;
				case 7: g_perf.expr = d2 / 127.0f; break;
				case 64: engine_sustain(d2 >= 64); break;
				case 74: ui_set_from_midi(P_F_CUT, d2); break;
				case 71: ui_set_from_midi(P_F_RES, d2); break;
				case 79: ui_set_from_midi(P_F_ENV, d2); break;
				case 73: ui_set_from_midi(P_AE_A, d2); break;
				case 72: ui_set_from_midi(P_AE_R, d2); break;
				case 120: case 123: engine_all_off(d1 == 120); keys_dirty = 1; break;
				}
				break;
			case 0xC0:
				patch_select(d1 % NPROG);
				ui_program_changed();
				{
					char m[64];
					snprintf(m, sizeof m, " MIDI Program Change %d (port %d)", d1 + 1, ev[i].port);
					ui_draw_status(m);
				}
				break;
			case 0xE0:
				g_perf.bend = (((d2 << 7) | d1) - 8192) / 8192.0f;
				break;
			}
		}
}

/* the PC keyboard as a piano: HID usages of the two rows, semitones from C */
static const uint8_t pc_usage[] = {
	0x1D, 0x16, 0x1B, 0x07, 0x06, 0x19, 0x0A, 0x05, 0x0B, 0x11, 0x0D, 0x10, 0x36, 0x0F, 0x37, 0x33, 0x38,
	0x14, 0x1F, 0x1A, 0x20, 0x08, 0x15, 0x22, 0x17, 0x23, 0x1C, 0x24, 0x18, 0x0C, 0x26, 0x12, 0x27, 0x13,
};
static const int8_t pc_semi[] = {
	0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
	12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28,
};
#define NPC ((int)sizeof pc_usage)
static int pc_note[NPC];          /* the note each key plays now, -1 none */
static int pc_octave = -1;

static void pc_keys(void)
{
	const int oct = ui_play_mode();
	if (oct != pc_octave) {           /* play mode on/off or another octave: keys up */
		for (int i = 0; i < NPC; i++)
			if (pc_note[i] >= 0) engine_note_off(pc_note[i]), pc_note[i] = -1;
		pc_octave = oct;
		keys_dirty = 1;
	}
	if (oct < 0)
		return;
	uint8_t k[32];
	A->kbd_state(k);
	for (int i = 0; i < NPC; i++) {
		const int down = (k[pc_usage[i] >> 3] >> (pc_usage[i] & 7)) & 1;
		if (down && pc_note[i] < 0) {
			pc_note[i] = 12 * (oct + 1) + pc_semi[i];
			engine_note_on(pc_note[i], 100);
			keys_dirty = 1;
		} else if (!down && pc_note[i] >= 0) {
			engine_note_off(pc_note[i]);
			pc_note[i] = -1;
			keys_dirty = 1;
		}
	}
}

static void midi_device_name(void)
{
	static char last[64] = "?";
	char name[64] = "none";
	for (int p = 0; p < P4DOS_MIDI_PORTS; p++) {
		p4dos_midi_info_t in = { .size = sizeof in };
		if (A->midi_info(p, &in) == 1) {
			snprintf(name, sizeof name, "%s", in.name);
			break;
		}
	}
	if (strcmp(name, last)) {
		strcpy(last, name);
		ui_set_midi_name(name);
	}
}

static int bench(void)
{
	int16_t buf[CHUNK];
	patch_select(0);
	printf("P4-5 POLYSYNTH benchmark: program \"%s\", 1 s of sound per test (%d Hz)\n", g_cur.name, RATE);
	for (int nv = 0; nv <= MAX_VOICES; nv++) {
		g_cur.v[P_VOICES] = (int16_t)(nv ? nv : 1);
		engine_params_changed();
		engine_all_off(1);
		for (int i = 0; i < nv; i++)
			engine_note_on(48 + i * 4, 100);
		const uint64_t t0 = A->time_us();
		for (int f = 0; f < RATE; f += CHUNK)
			engine_render(buf, CHUNK);
		const uint64_t us = A->time_us() - t0;
		printf("  %d voice%s: %6lu us for 1 s = CPU %3lu%%\n", nv, nv > 1 ? "s" : " ", (unsigned long)us,
		       (unsigned long)(us / 10000));
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (A->version < 10) {
		printf("PROPHET needs P4-DOS API 10 (BIOS with USB MIDI)\n");
		return 1;
	}
	/* the bank next to the program */
	char full[200];
	if (A->path_full(argv[0], full, sizeof full) < 0)
		snprintf(full, sizeof full, "%s", argv[0]);
	char *slash = strrchr(full, '\\');
	if (slash) slash[1] = 0; else full[0] = 0;
	snprintf(g_bank_path, sizeof g_bank_path, "%sPROPHET.BNK", full);

	engine_init();
	patch_factory();
	int new_bank = patch_load_bank(g_bank_path) != 0;
	if (new_bank)
		patch_factory();

	for (int i = 1; i < argc; i++)
		if (!strcmp(argv[i], "/BENCH") || !strcmp(argv[i], "/bench"))
			return bench();

	patch_select(0);
	if (A->version >= 11) {
		engine_async(1);
		stream = A->snd_audio_start(RATE, 1, CHUNK, audio_cb, NULL);
		use_cb = stream >= 0;
		if (!use_cb)
			engine_async(0);
	}
	if (!use_cb)
		stream = A->snd_stream_open(RATE, 1);
	if (stream < 0) {
		printf("No sound stream (%d)\n", stream);
		return 1;
	}
	for (int i = 0; i < NPC; i++)
		pc_note[i] = -1;
	ui_init();
	if (new_bank) {
		const int r = patch_save_bank(g_bank_path);
		char m[260];
		snprintf(m, sizeof m, r ? " Could not create %s" : " New bank with the factory programs: %s", g_bank_path);
		ui_draw_status(m);
	}

	uint64_t next_meter = 0, last_meter = A->time_us();
	int started = 0, quit_armed = 0;
	for (;;) {
		midi_in();
		pc_keys();
		const int q = A->snd_stream_queued(stream);
		if (q == 0 && started)
			gaps++;
		fill(LEAD);
		started = 1;
		if (keys_dirty) {
			keys_dirty = 0;
			ui_draw_keys();
		}

		while (A->con_kbhit()) {
			const int k = A->con_getkey();
			if (k == P4DOS_KEY_ESC && g_edited && !quit_armed && ui_play_mode() < 0) {
				quit_armed = 1;
				ui_draw_status(" The program is edited and not stored: F2 stores it, Esc again quits without storing");
				continue;
			}
			if (ui_key(k))
				goto out;
			if (k != P4DOS_KEY_ESC)
				quit_armed = 0;
			fill(LEAD);
		}

		const uint64_t now = A->time_us();
		if (now >= next_meter) {
			midi_device_name();
			const int cpu = (int)((uint64_t)busy_us * 100 / (now - last_meter + 1));
			ui_meter(cpu, gaps, engine_peak(), engine_voices_busy());
			busy_us = 0;
			last_meter = now;
			next_meter = now + 250000;
		}
		A->delay_ms(1);
	}
out:
	engine_all_off(1);
	if (use_cb)
		A->snd_audio_stop(stream);
	else
		A->snd_stream_close(stream);
	engine_async(0);
	ui_done();
	return 0;
}
