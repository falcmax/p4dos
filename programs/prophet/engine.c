/* P4-5 POLYSYNTH - the sound engine.
 *
 * Control rate every BLOCK frames (pitch, glide, LFO, wheel-mod, the voices' base values);
 * audio rate for the envelopes, the oscillators (band-limited with polyBLEP), poly-mod and
 * the filter: a 4-pole ladder (four one-pole stages, the output fed back to the input
 * through a soft saturation), whose cutoff moves at audio rate with the envelope and
 * poly-mod. Floats only: the ESP32-P4 has a single-precision FPU.
 */
#include <string.h>
#include <math.h>
#include "synth.h"

typedef struct {
	int active;                 /* sounding (an envelope not finished) */
	int note, gate, sustained;
	uint32_t age;
	float vel;                  /* 0..1 */
	float pitch, target;        /* semitones (MIDI note numbers), glide between them */
	float drift;                /* semitones, this voice's analog detune */
	float pa, pb;               /* oscillator phases 0..1 */
	float fe, ae;               /* envelope levels */
	int fs, as;                 /* stages: 0 off, 1 attack, 2 decay/sustain, 3 release */
	float y1, y2, y3, y4;       /* filter */
} voice_t;

/* values derived from the program (engine_params_changed) */
static struct {
	int a_saw, a_pulse, a_sync;
	float a_semis, a_pw;
	int b_saw, b_tri, b_pulse, b_lo, b_kbd;
	float b_semis, b_pw;
	float la, lb, ln;
	float cut, res, env_amt, kbd;
	float fe_a, fe_d, fe_s, fe_r, ae_a, ae_d, ae_s, ae_r;
	float pm_fe, pm_b;
	int pm_freq, pm_pw, pm_filt;
	float lfo_step, lfo_amt;
	int lfo_shape;
	float wm_mix;
	int wm_fa, wm_fb, wm_pwa, wm_pwb, wm_filt;
	float glide;                /* per block, 1 = none */
	int unison, voices;
	float vel_f, vel_a, bend, drift, vol;
} k;

static voice_t vc[MAX_VOICES];
static uint32_t age_counter, rnd = 0x12345678u;
static float lfo_phase, lfo_val, lfo_sh, wm_noise;
static uint8_t held[128];
static int stack[16], nstack;   /* unison: the notes held, the last one plays */
static float peak;

/* ---- helpers ---- */

static uint32_t rand32(void)
{
	rnd ^= rnd << 13;
	rnd ^= rnd >> 17;
	rnd ^= rnd << 5;
	return rnd;
}

static float frand(void)        /* -1..1 */
{
	return (float)(int32_t)rand32() * (1.0f / 2147483648.0f);
}

/* 2^x for |x| < 60, about 1e-4 relative error: much cheaper than powf */
static float exp2_fast(float x)
{
	int i = (int)(x + 64.0f) - 64;          /* floor */
	float f = x - (float)i;
	float p = 1.0f + f * (0.6951786f + f * (0.2261211f + f * 0.0781035f));
	union { float f; int32_t i; } u;
	u.i = (i + 127) << 23;
	return u.f * p;
}

static float semis_to_dt(float note)       /* MIDI note (fractional) to phase step */
{
	return 440.0f / RATE * exp2_fast((note - 69.0f) * (1.0f / 12.0f));
}

/* polyBLEP: the correction around a step of the waveform at phase 0 */
static float blep(float t, float dt)
{
	if (t < dt) {
		t /= dt;
		return t + t - t * t - 1.0f;
	}
	if (t > 1.0f - dt) {
		t = (t - 1.0f) / dt;
		return t * t + t + t + 1.0f;
	}
	return 0.0f;
}

static float env_rate(int p, float stages)   /* 0-100 -> 1 ms..10 s */
{
	float t = 0.001f * powf(10.0f, p * 0.04f);
	return 1.0f - expf(-stages / (t * RATE));
}

/* ---- parameters ---- */

static void e_all_off(int hard);

static void e_params_changed(void)
{
	const int16_t *v = g_cur.v;
	k.a_saw = v[P_A_SAW];
	k.a_pulse = v[P_A_PULSE];
	k.a_sync = v[P_A_SYNC];
	k.a_semis = v[P_A_FREQ];
	k.a_pw = v[P_A_PW] / 100.0f;
	k.b_saw = v[P_B_SAW];
	k.b_tri = v[P_B_TRI];
	k.b_pulse = v[P_B_PULSE];
	k.b_lo = v[P_B_LO];
	k.b_kbd = v[P_B_KBD];
	k.b_semis = v[P_B_FREQ] + v[P_B_FINE] / 100.0f;
	k.b_pw = v[P_B_PW] / 100.0f;
	/* the levels: a curve, so the low settings are usable */
	k.la = v[P_MIX_A] / 100.0f; k.la *= k.la;
	k.lb = v[P_MIX_B] / 100.0f; k.lb *= k.lb;
	k.ln = v[P_MIX_N] / 100.0f; k.ln *= k.ln * 0.7f;
	k.cut = v[P_F_CUT] * (10.0f / 127.0f);          /* octaves above 20 Hz */
	k.res = v[P_F_RES] * 0.042f;                     /* 0..4.2: oscillates near the top */
	k.env_amt = v[P_F_ENV] * 0.1f;                   /* up to 10 octaves */
	k.kbd = v[P_F_KBD] * 0.5f;                       /* off, half, full */
	k.fe_a = env_rate(v[P_FE_A], 1.609f);
	k.fe_d = env_rate(v[P_FE_D], 4.6f);
	k.fe_s = v[P_FE_S] / 100.0f;
	k.fe_r = env_rate(v[P_FE_R], 4.6f);
	k.ae_a = env_rate(v[P_AE_A], 1.609f);
	k.ae_d = env_rate(v[P_AE_D], 4.6f);
	k.ae_s = v[P_AE_S] / 100.0f;
	k.ae_r = env_rate(v[P_AE_R], 4.6f);
	k.pm_fe = v[P_PM_FENV] / 100.0f;
	k.pm_b = v[P_PM_OSCB] / 100.0f;
	k.pm_freq = v[P_PM_FREQA];
	k.pm_pw = v[P_PM_PWA];
	k.pm_filt = v[P_PM_FILT];
	k.lfo_step = 0.05f * powf(2.0f, v[P_LFO_RATE] * 0.092f) * BLOCK / RATE;
	k.lfo_shape = v[P_LFO_SHAPE];
	k.lfo_amt = v[P_LFO_AMT] / 100.0f;
	k.wm_mix = v[P_WM_MIX] / 100.0f;
	k.wm_fa = v[P_WM_FREQA];
	k.wm_fb = v[P_WM_FREQB];
	k.wm_pwa = v[P_WM_PWA];
	k.wm_pwb = v[P_WM_PWB];
	k.wm_filt = v[P_WM_FILT];
	if (v[P_GLIDE] == 0)
		k.glide = 1.0f;
	else {
		float t = 0.005f * powf(10.0f, v[P_GLIDE] * 0.025f);   /* 5 ms .. 1.6 s */
		k.glide = 1.0f - expf(-(float)BLOCK / (t * RATE) * 4.6f);
	}
	if (k.unison != v[P_UNISON] || k.voices != v[P_VOICES])
		e_all_off(0);
	k.unison = v[P_UNISON];
	k.voices = v[P_VOICES] < 1 ? 1 : v[P_VOICES] > MAX_VOICES ? MAX_VOICES : v[P_VOICES];
	k.vel_f = v[P_VEL_F] / 100.0f;
	k.vel_a = v[P_VEL_A] / 100.0f;
	k.bend = v[P_BEND];
	k.drift = v[P_DRIFT] / 100.0f;
	k.vol = v[P_VOL] / 100.0f;
}

void engine_init(void)
{
	memset(vc, 0, sizeof vc);
	for (int i = 0; i < MAX_VOICES; i++)
		vc[i].note = -1;
	rnd ^= (uint32_t)A->time_us();
	engine_params_changed();
}

/* ---- notes ---- */

static void voice_start(voice_t *x, int note, float vel, int retrigger)
{
	if (!x->active) {
		x->pitch = (float)note;     /* a silent voice does not glide from its old note */
		x->pa = x->pb = 0.0f;
		x->y1 = x->y2 = x->y3 = x->y4 = 0.0f;
		x->fe = x->ae = 0.0f;
	}
	x->note = note;
	x->target = (float)note;
	x->vel = vel;
	x->gate = 1;
	x->sustained = 0;
	x->active = 1;
	x->age = ++age_counter;
	x->drift = frand() * (k.drift * 0.12f + (k.unison ? 0.06f : 0.0f));   /* unison: always a little spread */
	if (retrigger || x->fs == 0 || x->fs == 3)
		x->fs = 1;
	if (retrigger || x->as == 0 || x->as == 3)
		x->as = 1;
}

static void voice_release(voice_t *x)
{
	x->gate = 0;
	x->sustained = 0;
	if (x->active) {
		x->fs = 3;
		x->as = 3;
	}
}

static void e_note_on(int note, int vel)
{
	if (note < 0 || note > 127)
		return;
	held[note] = 1;
	const float v = vel / 127.0f;
	if (k.unison) {
		int i;
		for (i = 0; i < nstack; i++)
			if (stack[i] == note)
				break;
		if (i < nstack) {               /* already held: to the top */
			for (; i < nstack - 1; i++)
				stack[i] = stack[i + 1];
			nstack--;
		}
		const int was_held = nstack > 0;
		if (nstack == 16) {
			memmove(stack, stack + 1, 15 * sizeof stack[0]);
			nstack--;
		}
		stack[nstack++] = note;
		for (i = 0; i < k.voices; i++)
			voice_start(&vc[i], note, v, !was_held);
		return;
	}
	/* poly: the voice already on this note, the oldest free one, the oldest released one,
	 * else the oldest playing */
	int best = -1;
	for (int i = 0; i < k.voices; i++)
		if (vc[i].note == note && vc[i].active) { best = i; break; }
	if (best < 0)
		for (int i = 0; i < k.voices; i++)
			if (!vc[i].active && (best < 0 || vc[i].age < vc[best].age)) best = i;
	if (best < 0)
		for (int i = 0; i < k.voices; i++)
			if (!vc[i].gate && !vc[i].sustained && (best < 0 || vc[i].age < vc[best].age)) best = i;
	if (best < 0)
		for (int i = 0; i < k.voices; i++)
			if (best < 0 || vc[i].age < vc[best].age) best = i;
	voice_start(&vc[best], note, v, 1);
}

static void e_note_off(int note)
{
	if (note < 0 || note > 127)
		return;
	held[note] = 0;
	if (k.unison) {
		int i;
		for (i = 0; i < nstack; i++)
			if (stack[i] == note)
				break;
		if (i == nstack)
			return;
		for (; i < nstack - 1; i++)
			stack[i] = stack[i + 1];
		nstack--;
		for (i = 0; i < k.voices; i++) {
			if (nstack) {               /* back to the previous note, no new attack */
				vc[i].note = stack[nstack - 1];
				vc[i].target = (float)vc[i].note;
			} else if (g_perf.sustain)
				vc[i].sustained = 1, vc[i].gate = 0;
			else
				voice_release(&vc[i]);
		}
		return;
	}
	for (int i = 0; i < MAX_VOICES; i++)
		if (vc[i].note == note && vc[i].gate) {
			if (g_perf.sustain) {
				vc[i].gate = 0;
				vc[i].sustained = 1;
			} else
				voice_release(&vc[i]);
		}
}

static void e_sustain(int on)
{
	g_perf.sustain = on;
	if (!on)
		for (int i = 0; i < MAX_VOICES; i++)
			if (vc[i].sustained)
				voice_release(&vc[i]);
}

static void e_all_off(int hard)
{
	for (int i = 0; i < MAX_VOICES; i++) {
		voice_release(&vc[i]);
		if (hard) {
			vc[i].active = 0;
			vc[i].fs = vc[i].as = 0;
			vc[i].note = -1;
		}
	}
	nstack = 0;
	memset(held, 0, sizeof held);
}

/* ---- the calls from the main loop ----
 * With the audio callback (engine_async(1)) the render runs in another task, above the main
 * loop on the same core: a note or a change is queued and done at the start of the next
 * render, so it never sees a voice half changed. */

enum { EV_ON, EV_OFF, EV_SUST, EV_ALLOFF };
typedef struct { uint8_t type, a, b, pad; } ev_t;
#define NEV 256
static ev_t evq[NEV];
static volatile unsigned ev_wr, ev_rd;
static volatile int async_on, params_dirty;

void engine_async(int on)
{
	async_on = on;
}

static void ev_push(int type, int a, int b)
{
	if (!async_on) {
		switch (type) {
		case EV_ON: e_note_on(a, b); break;
		case EV_OFF: e_note_off(a); break;
		case EV_SUST: e_sustain(a); break;
		default: e_all_off(a); break;
		}
		return;
	}
	const unsigned w = ev_wr;
	if (w - ev_rd >= NEV)
		return;                 /* full: the render is stuck */
	ev_t *e = &evq[w % NEV];
	e->type = (uint8_t)type;
	e->a = (uint8_t)a;
	e->b = (uint8_t)b;
	ev_wr = w + 1;              /* after the event: the render reads up to here */
}

static void ev_drain(void)
{
	if (params_dirty) {
		params_dirty = 0;
		e_params_changed();
	}
	unsigned r = ev_rd;
	const unsigned w = ev_wr;
	while (r != w) {
		const ev_t *e = &evq[r % NEV];
		switch (e->type) {
		case EV_ON: e_note_on(e->a, e->b); break;
		case EV_OFF: e_note_off(e->a); break;
		case EV_SUST: e_sustain(e->a); break;
		default: e_all_off(e->a); break;
		}
		r++;
	}
	ev_rd = r;
}

void engine_note_on(int note, int vel)
{
	if (note >= 0 && note <= 127)
		ev_push(EV_ON, note, vel);
}

void engine_note_off(int note)
{
	if (note >= 0 && note <= 127)
		ev_push(EV_OFF, note, 0);
}

void engine_sustain(int on)
{
	ev_push(EV_SUST, on, 0);
}

void engine_all_off(int hard)
{
	ev_push(EV_ALLOFF, hard, 0);
}

void engine_params_changed(void)
{
	if (async_on)
		params_dirty = 1;
	else
		e_params_changed();
}

int engine_voices_busy(void)
{
	int n = 0;
	for (int i = 0; i < MAX_VOICES; i++)
		n += vc[i].active;
	return n;
}

uint8_t *engine_held_notes(void)
{
	return held;
}

float engine_peak(void)
{
	float p = peak;
	peak = 0.0f;
	return p;
}

/* ---- sound ---- */

static void lfo_tick(void)
{
	lfo_phase += k.lfo_step;
	if (lfo_phase >= 1.0f) {
		lfo_phase -= 1.0f;
		lfo_sh = frand();
	}
	switch (k.lfo_shape) {
	case 0: lfo_val = lfo_phase < 0.5f ? 4.0f * lfo_phase - 1.0f : 3.0f - 4.0f * lfo_phase; break;
	case 1: lfo_val = 2.0f * lfo_phase - 1.0f; break;
	case 2: lfo_val = lfo_phase < 0.5f ? 1.0f : -1.0f; break;
	default: lfo_val = lfo_sh; break;
	}
	wm_noise = frand();
}

static void render_voice(voice_t *x, float *mix, int n)
{
	/* control rate */
	x->pitch += (x->target - x->pitch) * k.glide;
	float wheel = k.lfo_amt + g_perf.wheel;
	if (wheel > 1.0f) wheel = 1.0f;
	const float src = (lfo_val * (1.0f - k.wm_mix) + wm_noise * k.wm_mix) * wheel;
	const float bend = g_perf.bend * k.bend;
	const float base = x->pitch + x->drift + bend;

	float na = base + k.a_semis + (k.wm_fa ? src * 12.0f : 0.0f);
	const float dta0 = semis_to_dt(na);
	float nb = (k.b_kbd ? base : 60.0f + x->drift + bend) + k.b_semis + (k.wm_fb ? src * 12.0f : 0.0f);
	float dtb = semis_to_dt(nb);
	if (k.b_lo)
		dtb *= 1.0f / 128.0f;          /* sub-audio: an LFO per voice for poly-mod */
	if (dtb > 0.45f) dtb = 0.45f;
	float pwa0 = k.a_pw + (k.wm_pwa ? src * 0.4f : 0.0f);
	if (pwa0 < 0.02f) pwa0 = 0.02f;
	if (pwa0 > 0.98f) pwa0 = 0.98f;
	float pwb = k.b_pw + (k.wm_pwb ? src * 0.4f : 0.0f);
	if (pwb < 0.02f) pwb = 0.02f;
	if (pwb > 0.98f) pwb = 0.98f;

	const float velf = 1.0f - k.vel_f * (1.0f - x->vel);
	const float vela = 1.0f - k.vel_a * (1.0f - x->vel);
	const float cut0 = k.cut + k.kbd * (x->pitch - 60.0f) * (1.0f / 12.0f) + (k.wm_filt ? src * 4.0f : 0.0f);
	const float envamt = k.env_amt * velf;
	const float res = k.res;
	const float twopi_over = 6.2831853f * 20.0f / RATE;

	float pa = x->pa, pb = x->pb, fe = x->fe, ae = x->ae;
	float y1 = x->y1, y2 = x->y2, y3 = x->y3, y4 = x->y4;
	int fs = x->fs, as = x->as;

	/* everything the loop reads, in locals: TinyCC (CC on the board) keeps nothing in
	 * registers and inlines nothing, so a global or a call per sample costs a lot */
	const float fe_a = k.fe_a, fe_d = k.fe_d, fe_s = k.fe_s, fe_r = k.fe_r;
	const float ae_a = k.ae_a, ae_d = k.ae_d, ae_s = k.ae_s, ae_r = k.ae_r;
	const int b_saw = k.b_saw, b_tri = k.b_tri, b_pulse = k.b_pulse;
	const int a_saw = k.a_saw, a_pulse = k.a_pulse, a_sync = k.a_sync;
	const int pm_freq = k.pm_freq, pm_pw = k.pm_pw, pm_filt = k.pm_filt;
	const float pm_fe = k.pm_fe, pm_b = k.pm_b, la = k.la, lb = k.lb, ln = k.ln;
	const float gain = (1.0f + res * 0.35f) * vela;   /* resonance takes some level */
	float dta = dta0, g = 0.0f;

	for (int i = 0; i < n; i++) {
		/* envelopes */
		if (fs == 1) {
			fe += (1.25f - fe) * fe_a;
			if (fe >= 1.0f) { fe = 1.0f; fs = 2; }
		} else if (fs == 2)
			fe += (fe_s - fe) * fe_d;
		else if (fs == 3)
			fe -= fe * fe_r;
		if (as == 1) {
			ae += (1.25f - ae) * ae_a;
			if (ae >= 1.0f) { ae = 1.0f; as = 2; }
		} else if (as == 2)
			ae += (ae_s - ae) * ae_d;
		else if (as == 3) {
			ae -= ae * ae_r;
			if (ae < 0.0002f) { as = 0; fs = 0; ae = 0.0f; x->active = 0; x->note = -1; break; }
		}

		/* oscillator B */
		pb += dtb;
		int wrapped = 0;
		if (pb >= 1.0f) { pb -= 1.0f; wrapped = 1; }
		float ob = 0.0f;
		if (b_saw) {
			ob += pb + pb - 1.0f;
			if (pb < dtb || pb > 1.0f - dtb) ob -= blep(pb, dtb);
		}
		if (b_tri)
			ob += pb < 0.5f ? 4.0f * pb - 1.0f : 3.0f - 4.0f * pb;
		if (b_pulse) {
			float t2 = pb + 1.0f - pwb;
			if (t2 >= 1.0f) t2 -= 1.0f;
			ob += pb < pwb ? 1.0f : -1.0f;
			if (pb < dtb || pb > 1.0f - dtb) ob += blep(pb, dtb);
			if (t2 < dtb || t2 > 1.0f - dtb) ob -= blep(t2, dtb);
		}

		/* poly-mod */
		const float pm = fe * pm_fe + ob * pm_b;

		/* oscillator A */
		if (pm_freq) {
			dta = dta0 * exp2_fast(pm * 2.0f);
			if (dta > 0.45f) dta = 0.45f;
		}
		pa += dta;
		if (a_sync && wrapped)
			pa = pb * dta / dtb;        /* hard sync: restarts with B */
		else if (pa >= 1.0f)
			pa -= 1.0f;
		float oa = 0.0f;
		if (a_saw) {
			oa += pa + pa - 1.0f;
			if (pa < dta || pa > 1.0f - dta) oa -= blep(pa, dta);
		}
		if (a_pulse) {
			float pwa = pwa0;
			if (pm_pw) {
				pwa += pm * 0.45f;
				if (pwa < 0.02f) pwa = 0.02f;
				if (pwa > 0.98f) pwa = 0.98f;
			}
			float t2 = pa + 1.0f - pwa;
			if (t2 >= 1.0f) t2 -= 1.0f;
			oa += pa < pwa ? 1.0f : -1.0f;
			if (pa < dta || pa > 1.0f - dta) oa += blep(pa, dta);
			if (t2 < dta || t2 > 1.0f - dta) oa -= blep(t2, dta);
		}

		float in = oa * la + ob * lb;
		if (ln > 0.0f)
			in += frand() * ln;

		/* filter: cutoff in octaves above 20 Hz, every sample with poly-mod to the filter,
		 * else every 8 samples (the envelope moves slower than that) */
		if (pm_filt || (i & 7) == 0) {
			float oct = cut0 + fe * envamt + (pm_filt ? pm * 5.0f : 0.0f);
			if (oct > 10.5f) oct = 10.5f;
			float w = twopi_over * exp2_fast(oct);
			if (w > 1.6f) w = 1.6f;
			g = w / (1.0f + w);
		}
		float u = in - res * y4;
		/* soft saturation (rational tanh), as the input stage of the analog ladder */
		if (u > 3.0f) u = 3.0f;
		if (u < -3.0f) u = -3.0f;
		u = u * (27.0f + u * u) / (27.0f + 9.0f * u * u);
		y1 += g * (u - y1);
		y2 += g * (y1 - y2);
		y3 += g * (y2 - y3);
		y4 += g * (y3 - y4);

		mix[i] += y4 * gain * ae;
	}
	x->pa = pa; x->pb = pb; x->fe = fe; x->ae = ae;
	x->y1 = y1; x->y2 = y2; x->y3 = y3; x->y4 = y4;
	x->fs = fs; x->as = as;
}

void engine_render(int16_t *out, int frames)
{
	float mix[BLOCK];
	ev_drain();
	while (frames > 0) {
		const int n = frames < BLOCK ? frames : BLOCK;
		memset(mix, 0, sizeof mix);
		lfo_tick();
		for (int v = 0; v < MAX_VOICES; v++)
			if (vc[v].active)
				render_voice(&vc[v], mix, n);
		const float gain = k.vol * g_perf.expr * 0.45f;
		for (int i = 0; i < n; i++) {
			float s = mix[i] * gain;
			const float a = s < 0.0f ? -s : s;
			if (a > peak) peak = a;
			if (s > 1.5f) s = 1.5f;
			if (s < -1.5f) s = -1.5f;
			s = s - (4.0f / 27.0f) * s * s * s;   /* soft clip, 1.0 at 1.5 */
			out[i] = (int16_t)(s * 32000.0f);
		}
		out += n;
		frames -= n;
	}
}
