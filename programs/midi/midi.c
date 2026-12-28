/* MIDI: a USB MIDI monitor and synthesizer (API 10).
 *
 * Shows the connected MIDI devices and every message they send, draws the notes held on a
 * 5-octave keyboard, and plays them with a small 16-voice synthesizer: four waveforms, an
 * envelope, velocity, sustain pedal (CC 64), pitch bend (+-2 semitones), modulation wheel
 * (vibrato) and volume (CC 7). The sound goes through a BIOS stream kept about 23 ms full
 * (snd_stream_queued), so the notes start when the keys are played.
 *
 *   MIDI            monitor and synthesizer
 *   MIDI /Q         synthesizer only, no message list (a little less work)
 *
 * Keys: 1-4 waveform, + - volume, T test note to the device, Space all notes off, Esc ends.
 * The title bar shows the synthesizer's CPU load and the gaps (the stream ran empty).
 */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "p4dos.h"

P4DOS_PROGRAM(32768, 0);

#define RATE    44100
#define VOICES  16
#define CHUNK   128                 /* frames rendered at a time */
#define LEAD    1024                /* frames kept queued: ~23 ms */
#define LOW     36                  /* keyboard drawn: C2 .. C7 */
#define KEYS    61

#define A (p4dos_api)

enum { W_SINE, W_SAW, W_SQUARE, W_ORGAN, W_N };
static const char *wave_name[W_N] = { "sine", "saw", "square", "organ" };

typedef struct {
	int note;                       /* -1: free */
	int stage;                      /* 0 attack/decay, 1 sustain, 2 release */
	float phase, env, vel;
	int held, sustained;
	uint32_t age;
} voice_t;

static voice_t vc[VOICES];
static float sine_tab[1024];
static int wave = W_SAW, volume = 70, quiet;
static float bend = 0.0f, mod = 0.0f, chvol = 1.0f, lfo;
static int sustain;
static uint32_t age_counter;
static uint8_t held[128];
static int cols, rows, log_top, log_rows, log_y;
static unsigned long xruns;       /* the stream ran empty: a gap in the sound */
static int cpu;                   /* % of the time spent computing the sound */

static const char *note_names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

static void gotoxy(int x, int y) { A->con_gotoxy(x, y); }
static void attr(uint8_t a) { A->con_setattr(a); }

/* ---- synthesizer ---- */

static float osc(float ph)          /* ph 0..1 */
{
	switch (wave) {
	case W_SINE:
		return sine_tab[(int)(ph * 1024.0f) & 1023];
	case W_SAW:
		return 2.0f * ph - 1.0f;
	case W_SQUARE:
		return ph < 0.5f ? 0.6f : -0.6f;
	default: {                      /* organ: 1st, 2nd, 3rd and 4th harmonics */
		const int i = (int)(ph * 1024.0f);
		return 0.5f * sine_tab[i & 1023] + 0.3f * sine_tab[(i * 2) & 1023] +
		       0.2f * sine_tab[(i * 3) & 1023] + 0.12f * sine_tab[(i * 4) & 1023];
	}
	}
}

static void note_on(int n, int v)
{
	int best = 0;
	for (int i = 0; i < VOICES; i++) {      /* the same note again, a free voice, or the oldest */
		if (vc[i].note == n) { best = i; break; }
		if (vc[i].note < 0 && vc[best].note >= 0) best = i;
		else if (vc[i].note >= 0 && vc[best].note >= 0 && vc[i].age < vc[best].age) best = i;
	}
	voice_t *x = &vc[best];
	if (x->note != n)
		x->phase = 0.0f, x->env = 0.0f;
	x->note = n;
	x->vel = v / 127.0f;
	x->stage = 0;
	x->held = 1;
	x->sustained = 0;
	x->age = ++age_counter;
}

static void note_off(int n)
{
	for (int i = 0; i < VOICES; i++)
		if (vc[i].note == n && vc[i].held) {
			vc[i].held = 0;
			if (sustain)
				vc[i].sustained = 1;
			else
				vc[i].stage = 2;
		}
}

static void all_off(void)
{
	for (int i = 0; i < VOICES; i++)
		vc[i].note = -1;
	memset(held, 0, sizeof held);
	sustain = 0;
}

static void render(int16_t *out, int n)
{
	/* envelope per sample: attack ~5 ms, decay to 0.7 in ~300 ms, release ~250 ms */
	const float att = 1.0f / (0.005f * RATE), dec = 1.0f - 1.0f / (0.3f * RATE),
	            rel = 1.0f - 1.0f / (0.06f * RATE);
	const float lfo_step = 6.0f / RATE;     /* vibrato 6 Hz */
	float mix[CHUNK];
	memset(mix, 0, sizeof mix);
	for (int i = 0; i < VOICES; i++) {
		voice_t *x = &vc[i];
		if (x->note < 0)
			continue;
		/* pitch once per chunk (2.9 ms): bend and vibrato change slower than that */
		const float vib = mod * 0.5f * sine_tab[(int)(lfo * 1024.0f) & 1023];
		const float step = 440.0f * powf(2.0f, (x->note - 69 + bend + vib) / 12.0f) / RATE;
		for (int k = 0; k < n; k++) {
			x->phase += step;
			if (x->phase >= 1.0f) x->phase -= 1.0f;
			if (x->stage == 0) {
				x->env += att;
				if (x->env >= 1.0f) { x->env = 1.0f; x->stage = 1; }
			} else if (x->stage == 1) {
				x->env = 0.7f + (x->env - 0.7f) * dec;
			} else {
				x->env *= rel;
				if (x->env < 0.0005f) { x->note = -1; break; }
			}
			mix[k] += osc(x->phase) * x->env * x->vel;
		}
	}
	lfo += lfo_step * n;
	while (lfo >= 1.0f) lfo -= 1.0f;
	const float g = 0.5f * chvol * volume / 100.0f * 32767.0f;   /* one loud note about -6 dBFS */
	for (int k = 0; k < n; k++) {
		float s = mix[k] * g;
		/* soft limit instead of clipping when many notes are loud */
		if (s > 24000.0f) s = 24000.0f + (s - 24000.0f) * 0.2f;
		if (s < -24000.0f) s = -24000.0f + (s + 24000.0f) * 0.2f;
		out[k] = (int16_t)(s > 32767.0f ? 32767 : s < -32767.0f ? -32767 : s);
	}
}

/* ---- screen ---- */

static void header(void)
{
	attr(0x1F);
	gotoxy(0, 0);
	char line[256];
	snprintf(line, sizeof line, " MIDI monitor/synth   wave %-6s  vol %3d%%   1-4 wave  +- vol  T test  Space off  Esc quit"
	         "   synth CPU %3d%%  gaps %lu", wave_name[wave], volume, cpu, xruns);
	printf("%-*.*s", cols, cols, line);
	attr(0x07);
}

static void devices(void)
{
	int any = 0;
	char line[256] = "";
	for (int p = 0; p < P4DOS_MIDI_PORTS; p++) {
		p4dos_midi_info_t in = { .size = sizeof in };
		if (A->midi_info(p, &in) == 1) {
			char d[96];
			snprintf(d, sizeof d, "%s%d: %s (%04X:%04X)", any ? "   " : " ", p, in.name, in.vid, in.pid);
			strncat(line, d, sizeof line - strlen(line) - 1);
			any = 1;
		}
	}
	static char shown[256] = "?";
	if (!strcmp(shown, line))
		return;                         /* nothing plugged in or out */
	strcpy(shown, line);
	gotoxy(0, 1);
	attr(any ? 0x0A : 0x0E);
	printf("%-*.*s", cols, cols, any ? line : " No MIDI device: connect one to a USB port");
	attr(0x07);
}

static void keyboard(void)
{
	static const int black[12] = { 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0 };
	const int x0 = (cols - KEYS) / 2 > 0 ? (cols - KEYS) / 2 : 0;
	for (int r = 0; r < 2; r++) {
		gotoxy(x0, rows - 3 + r);
		for (int k = 0; k < KEYS; k++) {
			const int n = LOW + k, b = black[n % 12];
			if (r == 0 && b)
				attr(held[n] ? 0x4F : 0x08), putchar(0xDB);
			else if (r == 0)
				attr(held[n] ? 0x4F : 0x70), putchar(held[n] ? 0xDB : ' ');
			else
				attr(held[n] && !b ? 0x4F : 0x70), putchar(b ? 0xB3 : (held[n] ? 0xDB : ' '));
		}
	}
	attr(0x07);
	gotoxy(x0, rows - 1);
	printf("C2%*sC7", KEYS - 4, "");
	fflush(stdout);
}

static void log_line(const char *s)
{
	if (quiet)
		return;
	gotoxy(0, log_top + log_y);
	printf("%-*.*s", cols - 1, cols - 1, s);
	log_y = (log_y + 1) % log_rows;
	gotoxy(0, log_top + log_y);
	attr(0x08);
	printf("%-*s", cols - 1, "--");
	attr(0x07);
}

static void describe(const p4dos_midi_t *e, char *s, int n)
{
	int st = e->msg[0], ch = (st & 15) + 1, d1 = e->msg[1], d2 = e->msg[2];
	char nn[8];
	snprintf(nn, sizeof nn, "%s%d", note_names[d1 % 12], d1 / 12 - 1);
	int o = snprintf(s, n, "%10lu ms  %d:%-2d  %02X %02X %02X  ", (unsigned long)e->time_ms, e->port,
	                 e->cable, st, d1, d2);
	if (e->len < 3)
		memset(s + o - 4, ' ', 2);       /* no third byte */
	if (e->len < 2)
		memset(s + o - 7, ' ', 2);       /* no second byte */
	s += o;
	n -= o;
	switch (st & 0xF0) {
	case 0x80: snprintf(s, n, "ch %-2d Note Off  %-4s vel %d", ch, nn, d2); break;
	case 0x90: snprintf(s, n, "ch %-2d Note %-3s  %-4s vel %d", ch, d2 ? "On" : "Off", nn, d2); break;
	case 0xA0: snprintf(s, n, "ch %-2d Aftertouch %-4s %d", ch, nn, d2); break;
	case 0xB0: snprintf(s, n, "ch %-2d Control %d = %d%s", ch, d1, d2,
	                    d1 == 1 ? " (modulation)" : d1 == 7 ? " (volume)" : d1 == 64 ? " (sustain)" :
	                    d1 == 123 ? " (all notes off)" : ""); break;
	case 0xC0: snprintf(s, n, "ch %-2d Program %d", ch, d1 + 1); break;
	case 0xD0: snprintf(s, n, "ch %-2d Channel pressure %d", ch, d1); break;
	case 0xE0: snprintf(s, n, "ch %-2d Pitch bend %+d", ch, ((d2 << 7) | d1) - 8192); break;
	default:
		if (st == 0xF0 || st < 0x80 || st == 0xF7) snprintf(s, n, "SysEx");
		else if (st == 0xF8) snprintf(s, n, "Clock");
		else if (st == 0xFA) snprintf(s, n, "Start");
		else if (st == 0xFC) snprintf(s, n, "Stop");
		else if (st == 0xFE) snprintf(s, n, "Active sensing");
		else snprintf(s, n, "System");
	}
}

static void handle(const p4dos_midi_t *e, int *redraw)
{
	const uint8_t st = e->msg[0], d1 = e->msg[1] & 127, d2 = e->msg[2] & 127;
	switch (st & 0xF0) {
	case 0x90:
		if (d2) { note_on(d1, d2); held[d1] = 1; *redraw = 1; break; }
		/* fall through: velocity 0 is a Note Off */
	case 0x80:
		note_off(d1); held[d1] = 0; *redraw = 1; break;
	case 0xB0:
		if (d1 == 1) mod = d2 / 127.0f;
		else if (d1 == 7) chvol = d2 / 127.0f;
		else if (d1 == 64) {
			sustain = d2 >= 64;
			if (!sustain)
				for (int i = 0; i < VOICES; i++)
					if (vc[i].sustained) vc[i].sustained = 0, vc[i].stage = 2;
		} else if (d1 == 120 || d1 == 123) { all_off(); *redraw = 1; }
		break;
	case 0xE0:
		bend = (((d2 << 7) | d1) - 8192) / 8192.0f * 2.0f;
		break;
	}
	/* clock and active sensing would fill the list */
	if (st != 0xF8 && st != 0xFE) {
		char s[160];
		describe(e, s, sizeof s);
		log_line(s);
	}
}

int main(int argc, char **argv)
{
	if (A->version < 10) {
		printf("MIDI needs P4-DOS API 10 (BIOS with USB MIDI)\n");
		return 1;
	}
	for (int i = 1; i < argc; i++)
		if (!strcmp(argv[i], "/Q") || !strcmp(argv[i], "/q"))
			quiet = 1;
	for (int i = 0; i < 1024; i++)
		sine_tab[i] = sinf(i * 6.2831853f / 1024.0f);
	all_off();

	const int st = A->snd_stream_open(RATE, 1);
	if (st < 0) {
		printf("No sound stream (%d)\n", st);
		return 1;
	}
	A->con_size(&cols, &rows);
	A->con_cursor(0);
	A->con_clear();
	log_top = 3;
	log_rows = rows - 3 - 4;
	if (log_rows < 1) log_rows = 1;
	header();
	devices();
	if (quiet) { gotoxy(1, 3); printf("(no message list: /Q)"); }
	keyboard();

	int16_t buf[CHUNK];
	uint64_t next_dev = 0, last_dev = 0, busy_us = 0;
	int started = 0;
	for (;;) {
		p4dos_midi_t ev[32];
		int redraw = 0, n;
		while ((n = A->midi_read(ev, 32)) > 0)
			for (int i = 0; i < n; i++)
				handle(&ev[i], &redraw);
		if (redraw)
			keyboard();

		int q = A->snd_stream_queued(st);
		if (q == 0 && started)
			xruns++;
		while (q < LEAD) {
			const uint64_t t0 = A->time_us();
			render(buf, CHUNK);
			busy_us += A->time_us() - t0;
			A->snd_stream_write(st, buf, CHUNK, 0);
			q += CHUNK;
			started = 1;
		}

		if (A->con_kbhit()) {
			const int k = A->con_getkey();
			if (k == P4DOS_KEY_ESC)
				break;
			if (k >= '1' && k <= '4') wave = k - '1';
			else if (k == '+' || k == '=') volume = volume < 100 ? volume + 10 : 100;
			else if (k == '-') volume = volume > 0 ? volume - 10 : 0;
			else if (k == ' ') { all_off(); keyboard(); }
			else if (k == 't' || k == 'T') {
				/* middle C to every device that takes MIDI, ~0.3 s */
				static const uint8_t on[3] = { 0x90, 60, 100 }, off[3] = { 0x80, 60, 0 };
				int sent = 0;
				for (int p = 0; p < P4DOS_MIDI_PORTS; p++)
					if (A->midi_write(p, on, 3) == 3) sent++;
				A->delay_ms(300);
				for (int p = 0; p < P4DOS_MIDI_PORTS; p++)
					A->midi_write(p, off, 3);
				log_line(sent ? "test note C4 sent to the MIDI device(s)" : "no device takes MIDI input");
			}
			header();
		}

		const uint64_t now = A->time_us();
		if (now >= next_dev) {           /* a device plugged in or out; the load */
			devices();
			if (next_dev) {
				cpu = (int)(busy_us * 100 / (now - last_dev));
				header();
			}
			busy_us = 0;
			last_dev = now;
			next_dev = now + 500000;
		}
		A->delay_ms(1);
	}
	A->snd_stream_close(st);
	A->con_cursor(1);
	attr(0x07);
	A->con_clear();
	return 0;
}
