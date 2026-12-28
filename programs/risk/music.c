/* DOMINIUM - music and sound effects.
 * Two original pieces take turns, each played once through:
 *  - "March": D minor, 96 BPM, 16 bars (A and B section) for brass and horns (two detuned
 *    band-limited saws through a filter with its own envelope), a string pad, bass, timpani,
 *    snare and cymbal;
 *  - "Nocturne": a slow waltz in A minor, 3/4 at 84 BPM, 32 bars, as far from the march as it
 *    gets: a flute tune (sines with a breath of vibrato), a harp in eighths, a soft string pad
 *    and a low bass; no brass, no snare, the timpani only at the phrases.
 * Both are played live in the BIOS audio callback (snd_audio_start, 32 kHz stereo): at each
 * bar the score puts its notes in a pool of voices, each voice computes its own samples, and
 * a ping-pong delay (a dotted eighth) adds room. Nothing is stored, so any number of pieces
 * costs no memory (one pre-built 40 s piece took 5 MB of PSRAM).
 * The effects are made with the same voices once, during loading, into short sounds played
 * with snd_play. A MUSIC.MP3/OGG/WAV of the player's own next to the program replaces the
 * music. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "dominium.h"

#define RATE 32000
#define BLOCK 256                       /* frames per callback call */
#define TWO_PI 6.2831853f
#define NV 80                           /* voices in a pool */
#define FB 0.28f                        /* delay feedback */

static p4dos_sound_t sfx[SFX_N];
static int build_step, stream = -1, music_on, music_vol = 70;
static volatile float music_gain = 0.7f * 32767.0f;
static char music_file[160];
static uint32_t rng = 0x1234567u;

/* ---------------- small helpers ---------------- */

static float frand(void)                /* -1..1 */
{
	rng = rng * 1664525u + 1013904223u;
	return (float)(int32_t)rng * (1.0f / 2147483648.0f);
}

static float midi_hz(float n)
{
	return 440.0f * powf(2.0f, (n - 69.0f) / 12.0f);
}

/* band-limited step correction for a saw at phase t (0..1), increment dt */
static float polyblep(float t, float dt)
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

static void pan_gains(float pan, float *gl, float *gr)
{
	*gl = sqrtf(0.5f * (1.0f - pan));
	*gr = sqrtf(0.5f * (1.0f + pan));
}

/* a sine table: no sinf in the inner loops */
#define SIN_N 4096
static float sin_tab[SIN_N];

static void sin_init(void)
{
	if (sin_tab[SIN_N / 4] != 0.0f)
		return;
	for (int i = 0; i < SIN_N; i++)
		sin_tab[i] = sinf(TWO_PI * i / SIN_N);
}

static inline float sin1(float ph)              /* ph 0..1 */
{
	return sin_tab[(int)(ph * SIN_N) & (SIN_N - 1)];
}

/* the per-frame factor of an exponential decay at `rate` per second (exp(-rate / RATE)) */
static float decay(float rate)
{
	return expf(-rate / RATE);
}

static inline int16_t clamp16(float v)
{
	return (int16_t)(v > 32767.0f ? 32767 : v < -32767.0f ? -32767 : (int)v);
}

/* ---------------- voices ---------------- */

enum { V_FREE, V_TONE, V_TIMP, V_SNARE, V_CYM };
enum { I_BRASS, I_HORN, I_STRINGS, I_BASS, I_PLUCK, I_FLUTE };

typedef struct {
	uint8_t kind, inst;
	int wait;                           /* frames before it starts */
	int i, len, total, natt, nrel;
	float gl, gr, vel, env, step;
	/* tones */
	float dt1, dt2, p1, p2, lp1, lp2, a, vph, m, e2, k2, cut0, cut1, vib;
	/* drums */
	float f, ph, ph2, bend, kb, ke, kn, en, lp, et, kt;
} voice_t;

typedef struct {
	voice_t v[NV];
	int seed;
} pool_t;

static pool_t mpool;                    /* the music, used only in the audio callback */
static pool_t spool;                    /* the effects, made during loading */

static voice_t *ev_new(pool_t *pl, int at, int kind)
{
	for (int i = 0; i < NV; i++)
		if (!pl->v[i].kind) {
			voice_t *v = &pl->v[i];
			memset(v, 0, sizeof(*v));
			v->kind = (uint8_t)kind;
			v->wait = at;
			return v;
		}
	return NULL;
}

/* a sustained note: two detuned saws, a two-pole low-pass whose cutoff opens at the attack,
 * vibrato after a while, attack and release envelope. len in frames (the release comes after). */
static void ev_tone(pool_t *pl, int at, int len, float note, int inst, float vel, float pan)
{
	voice_t *v = ev_new(pl, at, V_TONE);
	if (!v)
		return;
	float att, rel, det;
	switch (inst) {
	case I_BRASS:   att = 0.030f; rel = 0.09f; det = 0.06f; v->cut0 = 3800; v->cut1 = 1500; v->vib = 0.12f; break;
	case I_HORN:    att = 0.060f; rel = 0.15f; det = 0.08f; v->cut0 = 1700; v->cut1 = 900;  v->vib = 0.08f; break;
	case I_STRINGS: att = 0.300f; rel = 0.40f; det = 0.12f; v->cut0 = 1900; v->cut1 = 1900; v->vib = 0.10f; break;
	case I_PLUCK:   att = 0.003f; rel = 0.30f; det = 0.02f; v->cut0 = 3400; v->cut1 = 600;  v->vib = 0.0f;  break;
	case I_FLUTE:   att = 0.070f; rel = 0.22f; det = 0.04f; v->cut0 = 6000; v->cut1 = 4500; v->vib = 0.30f; break;
	default:        att = 0.005f; rel = 0.05f; det = 0.03f; v->cut0 = 900;  v->cut1 = 320;  v->vib = 0.0f;  break;
	}
	if (len < 1)
		len = 1;
	v->inst = (uint8_t)inst;
	v->len = len;
	v->natt = (int)(att * RATE);
	v->nrel = (int)(rel * RATE);
	v->total = len + v->nrel;
	const float f = midi_hz(note);
	v->dt1 = f * powf(2.0f, det / 12.0f) / RATE;
	v->dt2 = f * powf(2.0f, -det / 12.0f) / RATE;
	v->p1 = (float)((pl->seed++ * 337) % 1000) / 1000.0f;
	v->p2 = 0.37f;
	v->m = 1.0f;
	pan_gains(pan, &v->gl, &v->gr);
	v->vel = vel * 0.5f;                              /* two oscillators */
	v->e2 = inst == I_BASS ? 0.35f : 1.0f;
	v->k2 = decay(inst == I_BASS ? 1.0f / 0.12f : 3.5f);
	v->step = 1.0f / v->natt;
}

static void run_tone(voice_t *v, float *acc, int n)
{
	int i = v->i;
	float p1 = v->p1, p2 = v->p2, lp1 = v->lp1, lp2 = v->lp2, a = v->a, m = v->m;
	float env = v->env, step = v->step, e2 = v->e2;
	const float dt1 = v->dt1, dt2 = v->dt2, vel = v->vel, gl = v->gl, gr = v->gr, k2 = v->k2;
	const int len = v->len, natt = v->natt, nrel = v->nrel, total = v->total, inst = v->inst;
	for (int k = 0; k < n; k++, i++) {
		if (i >= total) {
			v->kind = V_FREE;
			return;
		}
		/* every 32 frames: the cutoff falling from cut0 to cut1 in 0.25 s, the vibrato */
		if ((i & 31) == 0) {
			const float t = i < RATE / 4 ? (float)i / (RATE / 4) : 1.0f;
			const float fc = v->cut0 + (v->cut1 - v->cut0) * t;
			a = 1.0f - expf(-TWO_PI * fc / RATE);
			if (v->vib > 0 && i > RATE / 5) {
				v->vph += 32 * 5.2f / RATE;
				if (v->vph >= 1.0f)
					v->vph -= 1.0f;
				m = 1.0f + v->vib * 0.03f * sin1(v->vph);
			}
		}
		const float d1 = dt1 * m, d2 = dt2 * m;
		float s;
		if (inst == I_FLUTE) {
			/* sines (a little of the second harmonic) and a breath of noise */
			s = 1.3f * (sin1(p1) + sin1(p2)) + 0.25f * sin1(p1 + p1) + 0.06f * frand();
		} else {
			s = (2.0f * p1 - 1.0f) + (2.0f * p2 - 1.0f);
			if (p1 < d1 || p1 > 1.0f - d1)
				s -= polyblep(p1, d1);
			if (p2 < d2 || p2 > 1.0f - d2)
				s -= polyblep(p2, d2);
		}
		p1 += d1;
		if (p1 >= 1.0f)
			p1 -= 1.0f;
		p2 += d2;
		if (p2 >= 1.0f)
			p2 -= 1.0f;
		lp1 += a * (s - lp1);
		lp2 += a * (lp1 - lp2);
		if (i >= len) {                           /* the release, also from inside the attack */
			if (i == len)
				step = env / nrel;
			env -= step;
		} else if (i < natt) {
			env += step;
		} else if (inst == I_BASS) {
			e2 *= k2;
			env = 0.65f + e2;
		} else if (inst == I_PLUCK) {
			e2 *= k2;
			env = e2;
		} else {
			env = 1.0f;
		}
		const float o = lp2 * env * vel;
		acc[2 * k] += o * gl;
		acc[2 * k + 1] += o * gr;
	}
	v->i = i;
	v->p1 = p1; v->p2 = p2; v->lp1 = lp1; v->lp2 = lp2; v->a = a; v->m = m;
	v->env = env; v->step = step; v->e2 = e2;
}

/* timpani: a sine with a slight downward pitch bend and a soft mallet noise */
static void ev_timp(pool_t *pl, int at, float note, float vel)
{
	voice_t *v = ev_new(pl, at, V_TIMP);
	if (!v)
		return;
	v->f = midi_hz(note) / RATE;
	v->total = (int)(1.1f * RATE);
	v->kb = decay(25.0f);
	v->ke = decay(3.2f);
	v->k2 = decay(8.0f);
	v->kn = decay(40.0f);
	v->bend = 0.04f;
	v->env = vel * 0.42f;
	v->e2 = 0.35f;
	v->en = 2.0f;
}

static void run_timp(voice_t *v, float *acc, int n)
{
	for (int k = 0; k < n; k++, v->i++) {
		if (v->i >= v->total) {
			v->kind = V_FREE;
			return;
		}
		const float d = v->f * (1.0f + v->bend);
		v->bend *= v->kb;
		v->ph += d;
		v->ph2 += d * 1.5f;
		if (v->ph >= 1.0f) v->ph -= 1.0f;
		if (v->ph2 >= 1.0f) v->ph2 -= 1.0f;
		float s = sin1(v->ph) + v->e2 * sin1(v->ph2);
		v->e2 *= v->k2;
		if (v->en > 0.001f) {
			v->lp += 0.08f * (frand() - v->lp);
			s += v->lp * v->en;
			v->en *= v->kn;
		}
		const float o = s * v->env;
		v->env *= v->ke;
		acc[2 * k] += o;
		acc[2 * k + 1] += o;
	}
}

/* snare: band-passed noise and a short body tone */
static void ev_snare(pool_t *pl, int at, float vel)
{
	voice_t *v = ev_new(pl, at, V_SNARE);
	if (!v)
		return;
	v->total = (int)(0.18f * RATE);
	v->kn = decay(22.0f);
	v->kt = decay(35.0f);
	v->en = 0.7f * vel * 0.22f;
	v->et = 0.5f * vel * 0.22f;
	pan_gains(-0.25f, &v->gl, &v->gr);
}

static void run_snare(voice_t *v, float *acc, int n)
{
	for (int k = 0; k < n; k++, v->i++) {
		if (v->i >= v->total) {
			v->kind = V_FREE;
			return;
		}
		const float nz = frand();
		v->lp += 0.35f * (nz - v->lp);
		v->ph += 190.0f / RATE;
		if (v->ph >= 1.0f) v->ph -= 1.0f;
		const float o = (nz - v->lp * 0.6f) * v->en + sin1(v->ph) * v->et;
		v->en *= v->kn;
		v->et *= v->kt;
		acc[2 * k] += o * v->gl;
		acc[2 * k + 1] += o * v->gr;
	}
}

/* cymbal: high-passed noise with a long tail */
static void ev_cym(pool_t *pl, int at, float vel)
{
	voice_t *v = ev_new(pl, at, V_CYM);
	if (!v)
		return;
	v->total = (int)(1.8f * RATE);
	v->ke = decay(2.2f);
	v->env = vel * 0.12f;
	pan_gains(0.45f, &v->gl, &v->gr);
}

static void run_cym(voice_t *v, float *acc, int n)
{
	for (int k = 0; k < n; k++, v->i++) {
		if (v->i >= v->total) {
			v->kind = V_FREE;
			return;
		}
		const float nz = frand();
		v->lp += 0.5f * (nz - v->lp);
		const float o = (nz - v->lp) * v->env;
		v->env *= v->ke;
		acc[2 * k] += o * v->gl;
		acc[2 * k + 1] += o * v->gr;
	}
}

/* adds n frames of every voice of the pool to acc (stereo, interleaved) */
static void pool_run(pool_t *pl, float *acc, int n)
{
	for (int i = 0; i < NV; i++) {
		voice_t *v = &pl->v[i];
		if (!v->kind)
			continue;
		if (v->wait >= n) {
			v->wait -= n;
			continue;
		}
		const int off = v->wait;
		v->wait = 0;
		float *a = acc + 2 * off;
		switch (v->kind) {
		case V_TONE:  run_tone(v, a, n - off); break;
		case V_TIMP:  run_timp(v, a, n - off); break;
		case V_SNARE: run_snare(v, a, n - off); break;
		default:      run_cym(v, a, n - off); break;
		}
	}
}

/* ---------------- the scores ---------------- */

static int beat, bar_len, s16;          /* frames, for the piece playing */

/* a chord tone placed in [lo, lo + 12) */
static int place(int pc, int lo)
{
	return lo + ((pc - lo) % 12 + 12) % 12;
}

/* the tune of a bar: (MIDI note, eighths) pairs, 0 = rest, ending with a 0 length */
typedef int8_t tune_t[12];

/* --- the March, D minor --- */
static const int8_t march_root[16] = { 2, 10, 0, 9, 2, 7, 9, 2,   5, 0, 2, 10, 7, 0, 9, 9 };
static const int8_t march_min[16]  = { 1, 0, 0, 0,  1, 1, 0, 1,   0, 0, 1, 0,  1, 0, 0, 0 };
static const tune_t march_tune[16] = {
	{ 62, 3, 62, 1, 69, 4, 0, 0 },
	{ 70, 3, 69, 1, 67, 2, 65, 2, 0, 0 },
	{ 64, 3, 65, 1, 67, 4, 0, 0 },
	{ 69, 2, 67, 1, 65, 1, 64, 4, 0, 0 },
	{ 62, 3, 62, 1, 69, 3, 72, 1, 0, 0 },
	{ 74, 4, 72, 1, 70, 1, 69, 2, 0, 0 },
	{ 67, 2, 69, 2, 73, 4, 0, 0 },
	{ 74, 6, 0, 2, 0, 0 },
	{ 72, 3, 69, 1, 65, 4, 0, 0 },
	{ 67, 3, 69, 1, 72, 4, 0, 0 },
	{ 74, 2, 72, 2, 69, 2, 65, 2, 0, 0 },
	{ 70, 4, 74, 4, 0, 0 },
	{ 74, 3, 72, 1, 70, 2, 67, 2, 0, 0 },
	{ 72, 3, 70, 1, 69, 4, 0, 0 },
	{ 69, 2, 73, 2, 76, 4, 0, 0 },
	{ 73, 2, 69, 2, 64, 2, 0, 2, 0, 0 },
};

static void march_bar(pool_t *p, int bar)
{
	const int b_section = bar >= 8;
	const int root = march_root[bar], third = march_min[bar] ? 3 : 4;

	/* the string pad: the chord for the whole bar, voiced around G3-F#4 */
	const float pad = b_section ? 0.30f : 0.26f;
	ev_tone(p, 0, bar_len - s16, (float)place(root, 55), I_STRINGS, pad, -0.55f);
	ev_tone(p, 0, bar_len - s16, (float)place(root + third, 55), I_STRINGS, pad, 0.55f);
	ev_tone(p, 0, bar_len - s16, (float)place(root + 7, 55), I_STRINGS, pad, 0.0f);

	/* bass: a marching figure on the sixteenth grid */
	static const int8_t bpos[] = { 0, 3, 4, 8, 11, 12, 14 };
	static const int8_t bint[] = { 0, 0, 0, 0, 0, 7, 12 };
	const int bass = place(root, 38);
	for (int i = 0; i < 7; i++)
		if (bar >= 4 || i == 0 || i == 3)
			ev_tone(p, bpos[i] * s16, s16 * (i == 0 || i == 3 ? 3 : 2) - 300,
			        (float)(bass + bint[i]), I_BASS, bar >= 4 ? 0.34f : 0.30f, 0.0f);

	/* the tune: horns in the first four bars, then brass; in the B section horns double it
	 * an octave below */
	int pos = 0;
	for (int i = 0; march_tune[bar][i + 1]; i += 2) {
		const int n = march_tune[bar][i], len = march_tune[bar][i + 1] * s16 * 2;
		if (n) {
			if (bar < 4)
				ev_tone(p, pos, len - 600, (float)n, I_HORN, 0.36f, 0.15f);
			else
				ev_tone(p, pos, len - 500, (float)n, I_BRASS, 0.34f, 0.12f);
			if (b_section)
				ev_tone(p, pos, len - 600, (float)(n - 12), I_HORN, 0.22f, -0.2f);
		}
		pos += len;
	}

	/* timpani: beat 1 (and 3 when it builds), a roll into the next section */
	const int tim = place(root, 33);
	ev_timp(p, 0, (float)tim, 0.9f);
	if (bar >= 4)
		ev_timp(p, 2 * beat, (float)place(root + 7, 33), 0.6f);
	if (bar == 7 || bar == 15)
		for (int i = 0; i < 4; i++)
			ev_timp(p, 12 * s16 + i * s16, (float)tim, 0.45f + i * 0.15f);

	/* snare: a quiet roll at first, then a march */
	static const int8_t march[] = { 0, 3, 4, 6, 8, 11, 12, 14 };
	if (bar < 4) {
		for (int i = 12; i < 16; i++)
			ev_snare(p, i * s16, 0.2f + (i - 12) * 0.08f);
	} else {
		for (int i = 0; i < 8; i++)
			ev_snare(p, march[i] * s16, march[i] % 8 == 0 ? 0.85f : 0.45f);
		if (b_section) {
			ev_snare(p, 13 * s16, 0.35f);
			ev_snare(p, 15 * s16, 0.5f);
		}
	}

	if (bar == 0 || bar == 8)
		ev_cym(p, 0, bar == 8 ? 1.0f : 0.7f);
}

/* --- the Nocturne, a slow waltz in A minor: the quiet hours between the battles.
 * 16 bars of 3/4 played twice, the second time with strings under the flute --- */
static const int8_t noc_root[16] = { 9, 9, 2, 2,  7, 7, 0, 4,   5, 5, 2, 9,  2, 4, 9, 4 };
static const int8_t noc_min[16]  = { 1, 1, 1, 1,  0, 0, 0, 0,   0, 0, 1, 1,  1, 0, 1, 0 };
static const tune_t noc_tune[16] = {
	{ 76, 4, 72, 2, 0, 0 },
	{ 71, 2, 72, 2, 69, 2, 0, 0 },
	{ 74, 4, 77, 2, 0, 0 },
	{ 76, 2, 74, 2, 72, 2, 0, 0 },
	{ 71, 4, 74, 2, 0, 0 },
	{ 72, 2, 71, 2, 67, 2, 0, 0 },
	{ 72, 2, 76, 2, 79, 2, 0, 0 },
	{ 80, 4, 76, 2, 0, 0 },
	{ 81, 4, 77, 2, 0, 0 },
	{ 76, 2, 77, 2, 72, 2, 0, 0 },
	{ 74, 4, 69, 2, 0, 0 },
	{ 72, 2, 71, 2, 69, 2, 0, 0 },
	{ 77, 2, 76, 2, 74, 2, 0, 0 },
	{ 71, 4, 68, 2, 0, 0 },
	{ 69, 6, 0, 0 },
	{ 0, 2, 64, 2, 68, 2, 0, 0 },
};

static void nocturne_bar(pool_t *p, int bar)
{
	const int second = bar >= 16;
	bar &= 15;
	const int root = noc_root[bar], third = noc_min[bar] ? 3 : 4;

	/* a soft, low string pad */
	const float pad = second ? 0.17f : 0.14f;
	ev_tone(p, 0, bar_len - s16, (float)place(root, 52), I_STRINGS, pad, -0.5f);
	ev_tone(p, 0, bar_len - s16, (float)place(root + third, 52), I_STRINGS, pad, 0.5f);
	ev_tone(p, 0, bar_len - s16, (float)place(root + 7, 52), I_STRINGS, pad, 0.0f);

	/* the harp: the chord up and down in eighths, the waltz's lilt on the first */
	int8_t arp[6] = { 0, 7, 12, 0, 19, 12 };
	arp[3] = (int8_t)(12 + third);
	const int harp = place(root, 50);
	for (int i = 0; i < 6; i++)
		ev_tone(p, i * 2 * s16, 2 * s16 - 200, (float)(harp + arp[i]), I_PLUCK,
		        i == 0 ? 0.26f : 0.17f, (i & 1) ? 0.4f : -0.4f);

	/* bass: one low note for the bar */
	ev_tone(p, 0, bar_len - 2 * s16, (float)place(root, 33), I_BASS, 0.24f, 0.0f);

	/* the tune on the flute; the second time strings an octave below join it */
	int pos = 0;
	for (int i = 0; noc_tune[bar][i + 1]; i += 2) {
		const int n = noc_tune[bar][i], len = noc_tune[bar][i + 1] * s16 * 2;
		if (n) {
			ev_tone(p, pos, len - 500, (float)n, I_FLUTE, 0.30f, 0.15f);
			if (second)
				ev_tone(p, pos, len - 500, (float)(n - 12), I_STRINGS, 0.13f, -0.3f);
		}
		pos += len;
	}

	/* soft timpani at the phrases, a gentle swell into the second time */
	if (bar % 8 == 0)
		ev_timp(p, 0, (float)place(root, 33), 0.4f);
	if (bar == 15 && !second)
		ev_cym(p, 4 * s16, 0.3f);
}

typedef struct {
	int bpm, beats, bars;               /* beats in a bar */
	void (*bar)(pool_t *p, int bar);
} piece_t;

static const piece_t pieces[] = {
	{ 96, 4, 16, march_bar },
	{ 84, 3, 32, nocturne_bar },
};
#define NPIECES ((int)(sizeof(pieces) / sizeof(pieces[0])))

/* ---------------- the live music ---------------- */

static int cur_piece, cur_bar, bar_left;
static float *dl;                       /* the delay line (stereo, after the delay) */
static int dl_max, dlen, dpos;
static float acc[2 * BLOCK];
#ifdef MUSIC_LOAD
static uint64_t load_us, load_frames;
static uint32_t load_max;
#endif

static void set_tempo(int piece)
{
	beat = RATE * 60 / pieces[piece].bpm;
	bar_len = beat * pieces[piece].beats;
	s16 = beat / 4;
	dlen = s16 * 3;                     /* a dotted eighth */
	if (dlen > dl_max)
		dlen = dl_max;
	dpos = 0;
	if (dl)
		memset(dl, 0, (size_t)dl_max * 2 * sizeof(float));
}

static void next_bar(void)
{
	if (cur_bar >= pieces[cur_piece].bars) {
		cur_piece = (cur_piece + 1) % NPIECES;
		cur_bar = 0;
		set_tempo(cur_piece);
	}
	pieces[cur_piece].bar(&mpool, cur_bar++);
	bar_left = bar_len;
}

static void audio_cb(int16_t *out, int count, void *user)
{
	(void)user;
	const float g = music_gain;
#ifdef MUSIC_LOAD
	const uint64_t t0 = API->time_us();
	load_frames += count;
#endif
	while (count > 0) {
		if (bar_left <= 0)
			next_bar();
		int n = count < BLOCK ? count : BLOCK;
		if (n > bar_left)
			n = bar_left;
		memset(acc, 0, (size_t)n * 2 * sizeof(float));
		pool_run(&mpool, acc, n);
		for (int k = 0; k < n; k++) {
			float l = acc[2 * k], r = acc[2 * k + 1];
			if (dl) {
				l += dl[2 * dpos + 1] * FB;     /* ping-pong: the left echo comes from the right */
				r += dl[2 * dpos] * FB;
				dl[2 * dpos] = l;
				dl[2 * dpos + 1] = r;
				if (++dpos >= dlen)
					dpos = 0;
			}
			out[2 * k] = clamp16(l * g);
			out[2 * k + 1] = clamp16(r * g);
		}
		out += 2 * n;
		count -= n;
		bar_left -= n;
	}
#ifdef MUSIC_LOAD
	const uint32_t dt = (uint32_t)(API->time_us() - t0);
	load_us += dt;
	if (dt > load_max)
		load_max = dt;
#endif
}

/* ---------------- effects ---------------- */

/* the effects pool rendered into a new sound of `ms` (what goes on past the end is cut) */
static void sfx_render(p4dos_sound_t *s, int ms)
{
	static float a[2 * BLOCK];
	const int frames = RATE * ms / 1000;
	int16_t *d = calloc((size_t)frames * 2, sizeof(int16_t));
	memset(s, 0, sizeof(*s));
	if (d) {
		for (int pos = 0; pos < frames; ) {
			const int n = frames - pos < BLOCK ? frames - pos : BLOCK;
			memset(a, 0, (size_t)n * 2 * sizeof(float));
			pool_run(&spool, a, n);
			for (int k = 0; k < 2 * n; k++)
				d[2 * pos + k] = clamp16(a[k] * 32767.0f);
			pos += n;
		}
		s->size = sizeof(*s);
		s->data = d;
		s->frames = (uint32_t)frames;
		s->rate = RATE;
		s->channels = 2;
		s->bits = 16;
	}
	memset(&spool, 0, sizeof(spool));
}

static void make_sfx(int which)
{
	pool_t *p = &spool;
	const int f = RATE / 10;
	switch (which) {
	case SFX_MOVE:
		ev_tone(p, 0, RATE / 50, 84, I_HORN, 0.25f, 0.0f);
		sfx_render(&sfx[SFX_MOVE], 200);
		break;
	case SFX_CHANGE:
		ev_tone(p, 0, RATE / 40, 79, I_BRASS, 0.25f, -0.2f);
		ev_tone(p, RATE / 30, RATE / 40, 86, I_BRASS, 0.25f, 0.2f);
		sfx_render(&sfx[SFX_CHANGE], 200);
		break;
	case SFX_SELECT:
		ev_tone(p, 0, f, 62, I_BRASS, 0.4f, 0.0f);
		ev_tone(p, f, f, 66, I_BRASS, 0.4f, 0.0f);
		ev_tone(p, 2 * f, f * 3, 69, I_BRASS, 0.45f, 0.0f);
		ev_tone(p, 2 * f, f * 3, 74, I_HORN, 0.3f, 0.0f);
		ev_timp(p, 2 * f, 38, 0.8f);
		sfx_render(&sfx[SFX_SELECT], 1300);
		break;
	case SFX_DICE: {
		/* dice rattling on a table: short clicks, closer together then settling */
		static const int at[] = { 0, 40, 75, 105, 140, 170, 210, 255, 310 };
		for (int i = 0; i < 9; i++)
			ev_snare(p, RATE * at[i] / 1000, 0.9f - i * 0.07f);
		sfx_render(&sfx[SFX_DICE], 380);
		break;
	}
	case SFX_CONQUER: {
		const int e = RATE / 9;
		ev_tone(p, 0, e, 67, I_BRASS, 0.4f, 0.0f);
		ev_tone(p, e, e, 67, I_BRASS, 0.4f, 0.0f);
		ev_tone(p, 2 * e, e * 3, 72, I_BRASS, 0.45f, 0.0f);
		ev_tone(p, 2 * e, e * 3, 64, I_HORN, 0.3f, 0.0f);
		ev_timp(p, 2 * e, 36, 0.7f);
		sfx_render(&sfx[SFX_CONQUER], 900);
		break;
	}
	case SFX_VICTORY: {
		const int q = RATE / 5;
		static const int8_t mel[] = { 62, 66, 69, 74, 0, 74, 76, 78 };
		static const int8_t len[] = { 1, 1, 1, 2, 1, 1, 1, 5 };
		int at = 0;
		for (int i = 0; i < 8; i++) {
			if (mel[i]) {
				ev_tone(p, at, len[i] * q - 400, mel[i], I_BRASS, 0.42f, 0.1f);
				ev_tone(p, at, len[i] * q - 400, mel[i] - 12, I_HORN, 0.25f, -0.2f);
			}
			at += len[i] * q;
		}
		ev_tone(p, 7 * q, 4 * q, 62, I_STRINGS, 0.3f, -0.5f);
		ev_tone(p, 7 * q, 4 * q, 66, I_STRINGS, 0.3f, 0.5f);
		ev_timp(p, 0, 38, 0.8f);
		ev_timp(p, 7 * q, 38, 0.9f);
		ev_cym(p, 7 * q, 0.8f);
		sfx_render(&sfx[SFX_VICTORY], 2600);
		break;
	}
	case SFX_PLACE:
		ev_timp(p, 0, 50, 0.35f);
		ev_snare(p, 0, 0.25f);
		sfx_render(&sfx[SFX_PLACE], 160);
		break;
	case SFX_BACK:
		ev_tone(p, 0, RATE / 20, 69, I_HORN, 0.3f, 0.0f);
		ev_tone(p, RATE / 16, RATE / 12, 62, I_HORN, 0.3f, 0.0f);
		sfx_render(&sfx[SFX_BACK], 340);
		break;
	}
}

/* ---------------- the public part ---------------- */

/* one effect per step (the music itself needs no preparation) */
int music_build_step(void)
{
	if (build_step < SFX_N)
		make_sfx(build_step++);
	return build_step * 100 / SFX_N;
}

int music_can_play(void)
{
	return 1;
}

int music_init(const char *dir)
{
	sin_init();
	static const char *names[] = { "MUSIC.MP3", "MUSIC.OGG", "MUSIC.WAV" };
	for (int i = 0; i < 3 && !music_file[0]; i++) {
		snprintf(music_file, sizeof(music_file), "%s%s", dir, names[i]);
		p4dos_stat_t st = { .size = sizeof(st) };
		if (API->f_stat(music_file, &st) < 0)
			music_file[0] = 0;
	}
	if (!music_file[0]) {
		/* the longest delay of all the pieces */
		for (int i = 0; i < NPIECES; i++) {
			const int d = RATE * 60 / pieces[i].bpm / 4 * 3;
			if (d > dl_max)
				dl_max = d;
		}
		dl = calloc((size_t)dl_max * 2, sizeof(float));
		cur_piece = 0;
		cur_bar = 0;
		bar_left = 0;
		set_tempo(0);
	}
	return 0;
}

void music_volume(int v)
{
	music_vol = v < 0 ? 0 : v > 100 ? 100 : v;
	music_gain = music_vol * (32767.0f / 100.0f);
	if (music_file[0])
		API->snd_music_volume(music_vol);
}

void music_play(int on)
{
	music_on = on;
	if (music_file[0]) {
		API->snd_music(on ? music_file : NULL, P4DOS_SND_LOOP);
		if (on)
			API->snd_music_volume(music_vol);
		return;
	}
	if (on && stream < 0) {
		const int h = API->snd_audio_start(RATE, 2, BLOCK, audio_cb, NULL);
		stream = h >= 0 ? h : -1;
	} else if (!on && stream >= 0) {
		API->snd_audio_stop(stream);
		stream = -1;
	}
}

void sfx_play(int s)
{
	if (s >= 0 && s < SFX_N && sfx[s].data)
		API->snd_play(&sfx[s], 75, 0, 0);
}

void music_done(void)
{
	if (music_file[0])
		API->snd_music(NULL, 0);
	if (stream >= 0) {
		API->snd_audio_stop(stream);
		stream = -1;
	}
	API->snd_stop(-1);
#ifdef MUSIC_LOAD
	if (load_frames)
		printf("music: piece %d bar %d, %d.%d%% of a core, longest call %u us (a block is %d us)\n",
		       cur_piece, cur_bar, (int)(load_us * 100000 / (load_frames * 1000000 / RATE) / 1000),
		       (int)(load_us * 100000 / (load_frames * 1000000 / RATE) % 1000 / 100),
		       (unsigned)load_max, BLOCK * 1000000 / RATE);
#endif
}
