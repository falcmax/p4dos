/* BLOCKS - sound: every effect and the music are synthesised at start into p4dos_sound_t
 * buffers (16-bit mono, 44100 Hz) and played by the BIOS mixer with snd_play; the music
 * loops on its own voice (P4DOS_SND_LOOP). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "blocks.h"

#define RATE 44100

static p4dos_sound_t sfx[SFX_N], music;
static int music_voice = -1, music_wanted = 1;
static char music_file[160];   /* MUSIC.MP3/OGG/WAV next to the program, played from disk */

enum { W_SQUARE, W_TRIANGLE, W_NOISE, W_PULSE };

static uint32_t noise_seed = 7;

/* one sample of a waveform at phase p (32-bit, one period = 2^32), -32767..32767 */
static int wave(int w, uint32_t p)
{
	switch (w) {
	case W_SQUARE:
		return p < 0x80000000u ? 32767 : -32767;
	case W_PULSE:
		return p < 0x40000000u ? 32767 : -32767;
	case W_TRIANGLE: {
		const int v = (int)(p >> 16);                 /* 0..65535 */
		return v < 32768 ? v * 2 - 32767 : (65535 - v) * 2 - 32767;
	}
	default:
		noise_seed = noise_seed * 1103515245u + 12345u;
		return (int)(noise_seed >> 16) - 32768;
	}
}

static uint32_t step_of(float hz)
{
	return (uint32_t)(hz * (4294967296.0f / RATE));
}

/* adds a note to buf: frequency sliding from f0 to f1, linear decay, volume 0-100 */
static void note(int16_t *buf, int start, int len, int w, float f0, float f1, int vol)
{
	uint32_t p = 0;
	for (int i = 0; i < len; i++) {
		const float f = f0 + (f1 - f0) * (float)i / (float)len;
		p += step_of(f);
		int env = 256 - i * 256 / len;                /* decay */
		if (i < 64)
			env = env * i / 64;                       /* no click at the start */
		int s = buf[start + i] + wave(w, p) * env / 256 * vol / 100;
		buf[start + i] = (int16_t)(s > 32767 ? 32767 : s < -32767 ? -32767 : s);
	}
}

static int16_t *alloc_sound(p4dos_sound_t *s, int ms)
{
	const int frames = RATE * ms / 1000;
	int16_t *d = calloc((size_t)frames, sizeof(int16_t));
	memset(s, 0, sizeof(*s));
	s->size = sizeof(*s);
	s->data = d;
	s->frames = d ? (uint32_t)frames : 0;
	s->rate = RATE;
	s->channels = 1;
	s->bits = 16;
	return d;
}

#define MS(x) (RATE * (x) / 1000)

/* MIDI note number to Hz */
static float hz(int n)
{
	float f = 440.0f;
	while (n > 69) { f *= 1.0594631f; n--; }
	while (n < 69) { f /= 1.0594631f; n++; }
	return f;
}

static void make_effects(void)
{
	int16_t *b;
	if ((b = alloc_sound(&sfx[SFX_MOVE], 25)))
		note(b, 0, MS(25), W_PULSE, 900, 900, 18);
	if ((b = alloc_sound(&sfx[SFX_ROTATE], 45)))
		note(b, 0, MS(45), W_TRIANGLE, 500, 1000, 40);
	if ((b = alloc_sound(&sfx[SFX_LOCK], 60)))
		note(b, 0, MS(60), W_TRIANGLE, 180, 120, 50);
	if ((b = alloc_sound(&sfx[SFX_DROP], 140))) {
		note(b, 0, MS(140), W_TRIANGLE, 160, 50, 70);
		note(b, 0, MS(60), W_NOISE, 0, 0, 25);
	}
	if ((b = alloc_sound(&sfx[SFX_HOLD], 80))) {
		note(b, 0, MS(40), W_SQUARE, hz(76), hz(76), 15);
		note(b, MS(40), MS(40), W_SQUARE, hz(83), hz(83), 15);
	}
	/* a rising arpeggio, longer and brighter for four rows */
	static const int arp[] = { 72, 76, 79, 84 };
	if ((b = alloc_sound(&sfx[SFX_CLEAR], 320)))
		for (int i = 0; i < 4; i++)
			note(b, MS(55 * i), MS(100), W_TRIANGLE, hz(arp[i]), hz(arp[i]), 55);
	static const int quad[] = { 72, 76, 79, 84, 88, 91, 96 };
	if ((b = alloc_sound(&sfx[SFX_QUAD], 700)))
		for (int i = 0; i < 7; i++) {
			note(b, MS(60 * i), MS(250), W_TRIANGLE, hz(quad[i]), hz(quad[i]), 50);
			note(b, MS(60 * i), MS(120), W_PULSE, hz(quad[i]), hz(quad[i]), 10);
		}
	static const int lvl[] = { 67, 72, 76, 79, 84 };
	if ((b = alloc_sound(&sfx[SFX_LEVEL], 600)))
		for (int i = 0; i < 5; i++)
			note(b, MS(90 * i), MS(200), W_SQUARE, hz(lvl[i]), hz(lvl[i]), 18);
	if ((b = alloc_sound(&sfx[SFX_OVER], 1400))) {
		static const int down[] = { 72, 67, 63, 60 };
		for (int i = 0; i < 4; i++)
			note(b, MS(300 * i), MS(i == 3 ? 500 : 280), W_TRIANGLE, hz(down[i]), hz(down[i]) * (i == 3 ? 0.5f : 1.0f), 55);
	}
}

/* An original tune, 8 bars at 128 BPM in A minor: Am F C G / Am F G E.
 * Bass on a triangle in eighths, a pulse lead, a soft noise hi-hat. */
static void make_music(void)
{
	const int beat = RATE * 60 / 128;                  /* frames per beat */
	const int bars = 8, len = bars * 4 * beat;
	int16_t *b = alloc_sound(&music, len * 1000 / RATE + 1);
	if (!b)
		return;
	music.frames = (uint32_t)len;
	static const int root[8] = { 45, 41, 48, 43, 45, 41, 43, 40 };       /* A F C G A F G E */
	static const int third[8] = { 3, 4, 4, 4, 3, 4, 4, 4 };
	/* the lead: one note per eighth, 0 = rest, as semitones above the bar's root + 24 */
	static const int8_t lead[8][8] = {
		{ 12, 0, 15, 12, 19, 0, 17, 15 },
		{ 12, 0, 16, 12, 19, 17, 16, 0 },
		{ 7, 0, 12, 11, 12, 0, 16, 14 },
		{ 14, 0, 11, 7, 12, 11, 7, 0 },
		{ 12, 0, 15, 17, 19, 0, 22, 19 },
		{ 19, 0, 16, 19, 24, 0, 23, 19 },
		{ 14, 16, 17, 0, 14, 0, 11, 0 },
		{ 16, 0, 20, 0, 23, 0, 0, 0 },
	};
	const int e = beat / 2;
	for (int bar = 0; bar < bars; bar++) {
		const int r = root[bar], at = bar * 4 * beat;
		for (int i = 0; i < 8; i++) {
			/* bass: root, root, fifth, root an octave up... */
			static const int bpat[8] = { 0, 0, 7, 0, 12, 0, 7, 0 };
			note(b, at + i * e, e - 200, W_TRIANGLE, hz(r + bpat[i]), hz(r + bpat[i]), 40);
			if (lead[bar][i]) {
				const int left = len - at - i * e, n = e * 2 - 400;
				note(b, at + i * e, n < left ? n : left, W_PULSE,
				     hz(r + 24 + lead[bar][i]), hz(r + 24 + lead[bar][i]), 14);
			}
			note(b, at + i * e, MS(25), W_NOISE, 0, 0, i % 2 ? 6 : 10);
		}
		/* a quiet chord on beats 1 and 3 */
		for (int k = 0; k < 2; k++) {
			note(b, at + k * 2 * beat, beat, W_TRIANGLE, hz(r + 12), hz(r + 12), 9);
			note(b, at + k * 2 * beat, beat, W_TRIANGLE, hz(r + 12 + third[bar]), hz(r + 12 + third[bar]), 9);
			note(b, at + k * 2 * beat, beat, W_TRIANGLE, hz(r + 19), hz(r + 19), 9);
		}
	}
	music.loop_start = 0;
}

int sound_init(const char *dir)
{
	make_effects();
	/* a music file of the player's own next to the program replaces the built-in tune */
	static const char *names[] = { "MUSIC.MP3", "MUSIC.OGG", "MUSIC.WAV" };
	for (int i = 0; i < 3 && !music_file[0]; i++) {
		snprintf(music_file, sizeof(music_file), "%s%s", dir, names[i]);
		p4dos_stat_t st = { .size = sizeof(st) };
		if (API->f_stat(music_file, &st) < 0)
			music_file[0] = 0;
	}
	if (!music_file[0])
		make_music();
	sound_music(1);
	return 0;
}

void sound_play(int s)
{
	if (s >= 0 && s < SFX_N && sfx[s].data)
		API->snd_play(&sfx[s], 80, 0, 0);
}

void sound_music(int on)
{
	music_wanted = on;
	if (music_file[0]) {
		API->snd_music(on ? music_file : NULL, P4DOS_SND_LOOP);
		return;
	}
	if (on && music_voice < 0 && music.data)
		music_voice = API->snd_play(&music, 55, 0, P4DOS_SND_LOOP);
	else if (!on && music_voice >= 0) {
		API->snd_stop(music_voice);
		music_voice = -1;
	}
}

int sound_music_on(void)
{
	return music_wanted;
}

void sound_done(void)
{
	if (music_file[0])
		API->snd_music(NULL, 0);
	API->snd_stop(-1);
}
