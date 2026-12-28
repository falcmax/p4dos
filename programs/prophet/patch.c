/* P4-5 POLYSYNTH - parameters, programs and the bank file.
 *
 * PROPHET.BNK next to the program holds the 40 programs: "P45B", version, the number of
 * parameters and of programs (16-bit little-endian), then per program a 16-byte name and
 * the parameters as 16-bit values. A bank from an older version with fewer parameters
 * loads with the new ones at their defaults.
 */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "synth.h"

static const char *const lfo_shapes[] = { "triangle", "saw", "square", "random" };
static const char *const kbd_track[] = { "off", "half", "full" };

const char *const g_section_name[NSECTION] = {
	"POLY-MOD", "LFO", "WHEEL-MOD", "OSCILLATOR A", "OSCILLATOR B",
	"MIXER", "FILTER", "FILTER ENVELOPE", "AMPLIFIER ENVELOPE", "GLOBAL",
};

/* label, help, section, type, min, max, default */
const param_def_t g_param[NPARAM] = {
	[P_PM_FENV]  = { "Filt env", "Poly-mod source: how much of the filter envelope", S_POLYMOD, T_KNOB, 0, 100, 0 },
	[P_PM_OSCB]  = { "Osc B", "Poly-mod source: how much of oscillator B (audio rate)", S_POLYMOD, T_KNOB, 0, 100, 0 },
	[P_PM_FREQA] = { "> Freq A", "Poly-mod to oscillator A's pitch (up to 2 octaves): sync sweeps, bells", S_POLYMOD, T_SWITCH, 0, 1, 0 },
	[P_PM_PWA]   = { "> PW A", "Poly-mod to oscillator A's pulse width", S_POLYMOD, T_SWITCH, 0, 1, 0 },
	[P_PM_FILT]  = { "> Filter", "Poly-mod to the filter cutoff (up to 5 octaves): growls, FM-like tones", S_POLYMOD, T_SWITCH, 0, 1, 0 },

	[P_LFO_RATE] = { "Rate", "LFO speed, 0.05-30 Hz", S_LFO, T_KNOB, 0, 100, 55 },
	[P_LFO_SHAPE]= { "Shape", "LFO waveform", S_LFO, T_CHOICE, 0, 3, 0, lfo_shapes },
	[P_LFO_AMT]  = { "Initial", "Modulation without the wheel (the wheel adds to it)", S_LFO, T_KNOB, 0, 100, 0 },

	[P_WM_MIX]   = { "LFO/Noise", "Wheel-mod source: 0 the LFO .. 100 noise", S_WHEEL, T_KNOB, 0, 100, 0 },
	[P_WM_FREQA] = { "> Freq A", "Wheel-mod to oscillator A's pitch (vibrato)", S_WHEEL, T_SWITCH, 0, 1, 1 },
	[P_WM_FREQB] = { "> Freq B", "Wheel-mod to oscillator B's pitch (vibrato)", S_WHEEL, T_SWITCH, 0, 1, 1 },
	[P_WM_PWA]   = { "> PW A", "Wheel-mod to oscillator A's pulse width", S_WHEEL, T_SWITCH, 0, 1, 0 },
	[P_WM_PWB]   = { "> PW B", "Wheel-mod to oscillator B's pulse width", S_WHEEL, T_SWITCH, 0, 1, 0 },
	[P_WM_FILT]  = { "> Filter", "Wheel-mod to the filter cutoff (wah, tremolo of tone)", S_WHEEL, T_SWITCH, 0, 1, 0 },

	[P_A_FREQ]   = { "Freq", "Oscillator A pitch in semitones", S_OSCA, T_KNOB, -24, 24, 0 },
	[P_A_SAW]    = { "Saw", "Oscillator A sawtooth", S_OSCA, T_SWITCH, 0, 1, 1 },
	[P_A_PULSE]  = { "Pulse", "Oscillator A pulse (width below)", S_OSCA, T_SWITCH, 0, 1, 0 },
	[P_A_PW]     = { "Width", "Oscillator A pulse width, 50 = square", S_OSCA, T_KNOB, 5, 95, 50 },
	[P_A_SYNC]   = { "Sync", "Oscillator A restarts with B (hard sync): move A's pitch for the classic sweep", S_OSCA, T_SWITCH, 0, 1, 0 },

	[P_B_FREQ]   = { "Freq", "Oscillator B pitch in semitones", S_OSCB, T_KNOB, -24, 24, 0 },
	[P_B_FINE]   = { "Fine", "Oscillator B fine tune in cents: a few cents thicken the sound", S_OSCB, T_KNOB, -50, 50, 7 },
	[P_B_SAW]    = { "Saw", "Oscillator B sawtooth", S_OSCB, T_SWITCH, 0, 1, 1 },
	[P_B_TRI]    = { "Triangle", "Oscillator B triangle", S_OSCB, T_SWITCH, 0, 1, 0 },
	[P_B_PULSE]  = { "Pulse", "Oscillator B pulse", S_OSCB, T_SWITCH, 0, 1, 0 },
	[P_B_PW]     = { "Width", "Oscillator B pulse width", S_OSCB, T_KNOB, 5, 95, 50 },
	[P_B_LO]     = { "Lo freq", "Oscillator B 7 octaves down: a per-voice LFO for poly-mod", S_OSCB, T_SWITCH, 0, 1, 0 },
	[P_B_KBD]    = { "Keyboard", "Oscillator B follows the keys (off: fixed pitch)", S_OSCB, T_SWITCH, 0, 1, 1 },

	[P_MIX_A]    = { "Osc A", "Oscillator A level", S_MIXER, T_KNOB, 0, 100, 100 },
	[P_MIX_B]    = { "Osc B", "Oscillator B level", S_MIXER, T_KNOB, 0, 100, 0 },
	[P_MIX_N]    = { "Noise", "White noise level", S_MIXER, T_KNOB, 0, 100, 0 },

	[P_F_CUT]    = { "Cutoff", "Filter cutoff frequency (4-pole low-pass, 24 dB/octave)", S_FILTER, T_KNOB, 0, 127, 127 },
	[P_F_RES]    = { "Resonance", "Filter resonance: near the top it whistles on its own", S_FILTER, T_KNOB, 0, 100, 0 },
	[P_F_ENV]    = { "Env amt", "How far the filter envelope opens the filter", S_FILTER, T_KNOB, 0, 100, 0 },
	[P_F_KBD]    = { "Keyboard", "The cutoff follows the keys", S_FILTER, T_CHOICE, 0, 2, 2, kbd_track },

	[P_FE_A]     = { "Attack", "Filter envelope attack", S_FENV, T_KNOB, 0, 100, 0 },
	[P_FE_D]     = { "Decay", "Filter envelope decay", S_FENV, T_KNOB, 0, 100, 50 },
	[P_FE_S]     = { "Sustain", "Filter envelope sustain level", S_FENV, T_KNOB, 0, 100, 100 },
	[P_FE_R]     = { "Release", "Filter envelope release", S_FENV, T_KNOB, 0, 100, 30 },

	[P_AE_A]     = { "Attack", "Amplifier envelope attack", S_AENV, T_KNOB, 0, 100, 0 },
	[P_AE_D]     = { "Decay", "Amplifier envelope decay", S_AENV, T_KNOB, 0, 100, 50 },
	[P_AE_S]     = { "Sustain", "Amplifier envelope sustain level", S_AENV, T_KNOB, 0, 100, 100 },
	[P_AE_R]     = { "Release", "Amplifier envelope release", S_AENV, T_KNOB, 0, 100, 30 },

	[P_GLIDE]    = { "Glide", "Portamento time (0 off)", S_GLOBAL, T_KNOB, 0, 100, 0 },
	[P_UNISON]   = { "Unison", "Every voice on the last note held, slightly detuned", S_GLOBAL, T_SWITCH, 0, 1, 0 },
	[P_VOICES]   = { "Voices", "Polyphony (each voice costs CPU)", S_GLOBAL, T_KNOB, 1, MAX_VOICES, 5 },
	[P_VEL_F]    = { "Vel>Filt", "Key velocity to the filter envelope amount", S_GLOBAL, T_KNOB, 0, 100, 30 },
	[P_VEL_A]    = { "Vel>Amp", "Key velocity to the volume", S_GLOBAL, T_KNOB, 0, 100, 50 },
	[P_BEND]     = { "Bend", "Pitch bend range in semitones", S_GLOBAL, T_KNOB, 1, 12, 2 },
	[P_DRIFT]    = { "Drift", "Analog drift: each note slightly out of tune", S_GLOBAL, T_KNOB, 0, 100, 15 },
	[P_VOL]      = { "Volume", "Program volume", S_GLOBAL, T_KNOB, 0, 100, 80 },
};

program_t g_bank[NPROG];
program_t g_cur;
int g_prog, g_edited;

void patch_init_program(program_t *p, const char *name)
{
	memset(p, 0, sizeof *p);
	snprintf(p->name, sizeof p->name, "%s", name);
	for (int i = 0; i < NPARAM; i++)
		p->v[i] = g_param[i].def;
}

/* the factory programs: changes from the init program, a list ending with -1 */
typedef struct { const char *name; int16_t set[72]; } factory_t;

static const factory_t factory[] = {
	{ "Big Brass", { P_B_FINE, 7, P_MIX_A, 90, P_MIX_B, 80, P_F_CUT, 45, P_F_RES, 15, P_F_ENV, 55,
	                 P_FE_A, 35, P_FE_D, 55, P_FE_S, 45, P_FE_R, 45, P_AE_A, 20, P_AE_R, 45, P_VEL_F, 40, P_DRIFT, 20, -1 } },
	{ "Sync Sweep", { P_A_FREQ, 12, P_A_SYNC, 1, P_MIX_B, 0, P_PM_FENV, 60, P_PM_FREQA, 1, P_F_CUT, 95, P_F_RES, 10,
	                  P_F_ENV, 20, P_FE_A, 0, P_FE_D, 62, P_FE_S, 0, P_FE_R, 40, P_AE_R, 35, -1 } },
	{ "Soft Strings", { P_A_SAW, 0, P_A_PULSE, 1, P_A_PW, 35, P_B_FINE, 9, P_MIX_A, 80, P_MIX_B, 70, P_LFO_RATE, 45,
	                    P_LFO_AMT, 25, P_WM_PWA, 1, P_WM_FREQA, 0, P_WM_FREQB, 0, P_F_CUT, 62, P_F_RES, 5, P_F_ENV, 20,
	                    P_FE_A, 60, P_FE_D, 60, P_FE_S, 70, P_FE_R, 60, P_AE_A, 62, P_AE_R, 66, P_DRIFT, 30, -1 } },
	{ "Fat Bass", { P_UNISON, 1, P_VOICES, 3, P_B_SAW, 0, P_B_PULSE, 1, P_B_PW, 40, P_B_FREQ, -12, P_MIX_B, 90,
	                P_F_CUT, 30, P_F_RES, 35, P_F_ENV, 50, P_FE_A, 0, P_FE_D, 45, P_FE_S, 15, P_FE_R, 30, P_AE_R, 20,
	                P_GLIDE, 20, P_F_KBD, 1, -1 } },
	{ "Poly Bell", { P_PM_OSCB, 55, P_PM_FREQA, 1, P_B_SAW, 0, P_B_TRI, 1, P_B_FREQ, 19, P_B_FINE, 0, P_MIX_B, 0,
	                 P_F_CUT, 105, P_AE_A, 0, P_AE_D, 72, P_AE_S, 0, P_AE_R, 70, P_VEL_A, 70, -1 } },
	{ "Clavi", { P_A_SAW, 0, P_A_PULSE, 1, P_A_PW, 15, P_F_CUT, 55, P_F_RES, 20, P_F_ENV, 55, P_FE_A, 0, P_FE_D, 40,
	             P_FE_S, 0, P_FE_R, 30, P_AE_D, 50, P_AE_S, 30, P_AE_R, 25, P_VEL_F, 70, P_VEL_A, 50, -1 } },
	{ "Warm Pad", { P_B_FINE, -8, P_MIX_B, 85, P_LFO_RATE, 22, P_LFO_AMT, 15, P_WM_FILT, 1, P_WM_FREQA, 0, P_WM_FREQB, 0,
	                P_F_CUT, 50, P_F_RES, 20, P_F_ENV, 30, P_FE_A, 70, P_FE_D, 70, P_FE_S, 50, P_FE_R, 70,
	                P_AE_A, 68, P_AE_D, 60, P_AE_S, 90, P_AE_R, 75, P_DRIFT, 40, -1 } },
	{ "Noise Wind", { P_MIX_A, 0, P_MIX_N, 100, P_F_CUT, 60, P_F_RES, 80, P_LFO_RATE, 15, P_LFO_AMT, 60, P_WM_FILT, 1,
	                  P_WM_FREQA, 0, P_WM_FREQB, 0, P_AE_A, 70, P_AE_R, 70, P_F_KBD, 0, -1 } },
	{ "Mono Lead", { P_UNISON, 1, P_VOICES, 2, P_GLIDE, 30, P_B_FREQ, 12, P_B_FINE, 5, P_MIX_B, 60, P_F_CUT, 70,
	                 P_F_RES, 30, P_F_ENV, 30, P_FE_A, 10, P_FE_D, 50, P_FE_S, 40, P_FE_R, 30, P_AE_A, 5, P_AE_R, 30, -1 } },
	{ "Hollow Organ", { P_A_SAW, 0, P_A_PULSE, 1, P_B_SAW, 0, P_B_PULSE, 1, P_B_FREQ, 12, P_B_FINE, 0, P_MIX_B, 60,
	                    P_F_CUT, 110, P_AE_D, 0, P_AE_R, 15, P_DRIFT, 5, -1 } },
	{ "Growl Filter", { P_PM_OSCB, 40, P_PM_FILT, 1, P_B_FREQ, -12, P_B_FINE, 0, P_MIX_B, 30, P_F_CUT, 40, P_F_RES, 45,
	                    P_F_ENV, 40, P_FE_D, 55, P_FE_S, 30, P_AE_R, 30, -1 } },
	{ "Slow Wobble", { P_B_LO, 1, P_B_KBD, 0, P_B_FREQ, 0, P_B_TRI, 1, P_B_SAW, 0, P_MIX_B, 0, P_PM_OSCB, 50,
	                   P_PM_FILT, 1, P_PM_PWA, 1, P_A_PULSE, 1, P_F_CUT, 55, P_F_RES, 40, P_AE_R, 40, -1 } },
};

void patch_factory(void)
{
	char name[16];
	for (int i = 0; i < NPROG; i++) {
		if (i < (int)(sizeof factory / sizeof factory[0])) {
			patch_init_program(&g_bank[i], factory[i].name);
			for (const int16_t *s = factory[i].set; *s >= 0; s += 2)
				g_bank[i].v[s[0]] = s[1];
		} else {
			snprintf(name, sizeof name, "Init %02d", i + 1);
			patch_init_program(&g_bank[i], name);
		}
	}
}

static int clamp_param(int id, int v)
{
	return v < g_param[id].min ? g_param[id].min : v > g_param[id].max ? g_param[id].max : v;
}

int patch_load_bank(const char *path)
{
	const int fd = A->f_open(path, P4DOS_O_RDONLY);
	if (fd < 0)
		return fd;
	uint8_t h[10];
	int r = -1;
	if (A->f_read(fd, h, 10) == 10 && !memcmp(h, "P45B", 4)) {
		const int np = h[6] | (h[7] << 8), nprog = h[8] | (h[9] << 8);
		int16_t v[256];
		if (np > 0 && np <= 256) {
			r = 0;
			for (int i = 0; i < nprog && i < NPROG; i++) {
				program_t *p = &g_bank[i];
				char name[16];
				if (A->f_read(fd, name, 16) != 16 || A->f_read(fd, v, np * 2) != np * 2)
					break;
				patch_init_program(p, "");
				memcpy(p->name, name, 15);
				p->name[15] = 0;
				for (int j = 0; j < np && j < NPARAM; j++)
					p->v[j] = (int16_t)clamp_param(j, v[j]);
			}
		}
	}
	A->f_close(fd);
	return r;
}

int patch_save_bank(const char *path)
{
	const int fd = A->f_open(path, P4DOS_O_WRONLY | P4DOS_O_CREAT | P4DOS_O_TRUNC);
	if (fd < 0)
		return fd;
	uint8_t h[10] = { 'P', '4', '5', 'B', 1, 0, NPARAM & 255, NPARAM >> 8, NPROG & 255, NPROG >> 8 };
	int ok = A->f_write(fd, h, 10) == 10;
	for (int i = 0; ok && i < NPROG; i++)
		ok = A->f_write(fd, g_bank[i].name, 16) == 16 &&
		     A->f_write(fd, g_bank[i].v, NPARAM * 2) == NPARAM * 2;
	A->f_close(fd);
	return ok ? 0 : -P4DOS_EIO;
}

void patch_select(int slot)
{
	if (slot < 0) slot = NPROG - 1;
	if (slot >= NPROG) slot = 0;
	g_prog = slot;
	g_cur = g_bank[slot];
	g_edited = 0;
	engine_params_changed();
}

void patch_store(void)
{
	g_bank[g_prog] = g_cur;
	g_edited = 0;
}

static const char *fmt_time(float s, char *buf, int n)
{
	if (s < 1.0f)
		snprintf(buf, n, "%dms", (int)(s * 1000.0f + 0.5f));
	else
		snprintf(buf, n, "%.1fs", s);
	return buf;
}

static const char *fmt_hz(float hz, char *buf, int n)
{
	if (hz < 1.0f)
		snprintf(buf, n, "%.2fHz", hz);
	else if (hz < 1000.0f)
		snprintf(buf, n, "%dHz", (int)(hz + 0.5f));
	else
		snprintf(buf, n, "%.1fk", hz / 1000.0f);
	return buf;
}

const char *patch_value_text(int id, int v, char *buf, int n)
{
	const param_def_t *d = &g_param[id];
	if (d->type == T_SWITCH) {
		snprintf(buf, n, v ? "ON" : "off");
		return buf;
	}
	if (d->type == T_CHOICE) {
		snprintf(buf, n, "%s", d->choices[v]);
		return buf;
	}
	switch (id) {
	case P_A_FREQ: case P_B_FREQ:
		snprintf(buf, n, "%+d", v);
		return buf;
	case P_B_FINE:
		snprintf(buf, n, "%+dc", v);
		return buf;
	case P_F_CUT:
		return fmt_hz(20.0f * powf(2.0f, v * 10.0f / 127.0f), buf, n);
	case P_LFO_RATE:
		return fmt_hz(0.05f * powf(2.0f, v * 0.092f), buf, n);
	case P_FE_A: case P_FE_D: case P_FE_R: case P_AE_A: case P_AE_D: case P_AE_R:
		return fmt_time(0.001f * powf(10.0f, v * 0.04f), buf, n);
	case P_GLIDE:
		if (!v) { snprintf(buf, n, "off"); return buf; }
		return fmt_time(0.005f * powf(10.0f, v * 0.025f), buf, n);
	case P_BEND:
		snprintf(buf, n, "%dst", v);
		return buf;
	default:
		snprintf(buf, n, "%d", v);
		return buf;
	}
}
