/*
 * P4-DOS sound (API 3): a mixer at 44100 Hz stereo on the ES8311 codec (I2S).
 *
 * The mixer task (core 0) adds up, every 256 frames (5.8 ms):
 *  - voices: sounds in memory (8/16-bit, mono/stereo, any rate: resampled with linear
 *    interpolation), volume, pan, loop;
 *  - streams: rings the programs fill with snd_stream_write (one of them carries the music);
 *  - the tone generator (PC speaker square wave; the console bell).
 * Writing to the codec paces the task. Everything a program started stops when it ends,
 * before its memory is freed (snd_proc_end).
 */
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_memory_utils.h"
#include "bsp/esp-bsp.h"
#include "esp_codec_dev.h"
#include "snd_dec.h"
#include "bios.h"

static const char *TAG = "snd";

#define RATE        44100
#define CHUNK       256
#define NVOICES     32
#define NSTREAMS    5           /* the last one is the music's */
#define MUSIC       (NSTREAMS - 1)
#define RING        16384       /* stereo frames per stream, power of two */
#define SOUND_MAGIC 0x444E5553u /* "SUND" */

typedef struct {
	p4dos_sound_t snd;
	uint64_t pos;               /* 32.32 frames */
	uint64_t step;
	int vl, vr;                 /* 0-256 */
	int volume, pan;            /* as asked */
	uint32_t flags;
	proc_t *owner;
	uint8_t gen;
	bool active;
} voice_t;

typedef struct {
	bool open;
	proc_t *owner;
	int16_t *ring;              /* stereo */
	volatile uint32_t wr, rd;   /* frames written / taken (source rate) */
	uint32_t frac;              /* 0.16 position between rd and rd + 1 */
	uint32_t step;              /* 16.16 */
	int16_t last_l, last_r;
} stream_t;

typedef struct sndbuf {
	p4dos_sound_t s;
	uint32_t magic;
	proc_t *owner;
	struct sndbuf *next;
} sndbuf_t;

static esp_codec_dev_handle_t s_codec;
static SemaphoreHandle_t s_lock;
static voice_t s_voices[NVOICES];
static stream_t s_streams[NSTREAMS];

/* audio callback streams (API 11), see snd_audio_start */
typedef struct {
	proc_t *owner;
	int handle, ch, block;
	uint32_t target;
	p4dos_audio_cb_t cb;
	void *user;
	int16_t *buf;
	volatile bool quit;
	TaskHandle_t volatile task;   /* woken by the mixer; NULL once it is being stopped */
} audio_cb_t;

static audio_cb_t s_cb[MUSIC];
static sndbuf_t *s_sounds;
static int s_volume = 80;   /* about -3 dB on the curve set in snd_init */

/* tone */
static volatile uint32_t s_tone_left;   /* frames */
static uint32_t s_tone_phase, s_tone_step;   /* 0.32 cycle */
static int s_tone_amp;

/* music */
static TaskHandle_t s_music_task;
static char s_music_path[260];
static volatile uint32_t s_music_flags;
static volatile bool s_music_stop, s_music_busy;
static proc_t *s_music_owner;
static volatile int s_music_gain = 256;    /* snd_music_volume, 0-256 */
static proc_t *volatile s_paused;          /* snd_pause: this program's sounds are held */

/* ---------------- mixer ---------------- */

static inline int smp(const p4dos_sound_t *s, uint32_t i, int c)
{
	if (s->bits == 8)
		return (((const uint8_t *)s->data)[i * s->channels + c] - 128) << 8;
	return ((const int16_t *)s->data)[i * s->channels + c];
}

static void mix_voice(voice_t *v, int32_t *acc)
{
	const p4dos_sound_t *s = &v->snd;
	for (int i = 0; i < CHUNK; i++) {
		uint32_t idx = v->pos >> 32;
		if (idx >= s->frames) {
			if ((v->flags & P4DOS_SND_LOOP) && s->loop_start < s->frames) {
				v->pos -= (uint64_t)(s->frames - s->loop_start) << 32;
				idx = v->pos >> 32;
			} else {
				v->active = false;
				return;
			}
		}
		const uint32_t nxt = idx + 1 < s->frames ? idx + 1 : idx;
		const int f = (v->pos >> 16) & 0xFFFF;
		int l = smp(s, idx, 0), ln = smp(s, nxt, 0);
		l += ((ln - l) * f) >> 16;
		int r = l;
		if (s->channels == 2) {
			r = smp(s, idx, 1);
			const int rn = smp(s, nxt, 1);
			r += ((rn - r) * f) >> 16;
		}
		acc[2 * i] += (l * v->vl) >> 8;
		acc[2 * i + 1] += (r * v->vr) >> 8;
		v->pos += v->step;
	}
}

static void mix_stream(stream_t *st, int32_t *acc, int gain)
{
	for (int i = 0; i < CHUNK; i++) {
		const uint32_t avail = st->wr - st->rd;
		int l = st->last_l, r = st->last_r;
		if (avail >= 2) {
			const uint32_t a = st->rd & (RING - 1), b = (st->rd + 1) & (RING - 1);
			const int f = st->frac;
			l = st->ring[2 * a] + (((st->ring[2 * b] - st->ring[2 * a]) * f) >> 16);
			r = st->ring[2 * a + 1] + (((st->ring[2 * b + 1] - st->ring[2 * a + 1]) * f) >> 16);
			st->frac += st->step;
			st->rd += st->frac >> 16;
			st->frac &= 0xFFFF;
			st->last_l = l;
			st->last_r = r;
		} else if (avail == 1 && st->step >= 0x10000) {
			l = st->last_l = st->ring[2 * (st->rd & (RING - 1))];
			r = st->last_r = st->ring[2 * (st->rd & (RING - 1)) + 1];
			st->rd++;
		} else {
			/* underrun: fade the held sample instead of clicking */
			st->last_l -= st->last_l >> 6;
			st->last_r -= st->last_r >> 6;
		}
		acc[2 * i] += (l * gain) >> 8;
		acc[2 * i + 1] += (r * gain) >> 8;
	}
}

static void mixer_task(void *arg)
{
	(void)arg;
	static int32_t acc[CHUNK * 2];
	static int16_t out[CHUNK * 2];
	for (;;) {
		memset(acc, 0, sizeof(acc));
		xSemaphoreTake(s_lock, portMAX_DELAY);
		proc_t *const held = s_paused;
		for (int i = 0; i < NVOICES; i++)
			if (s_voices[i].active && (!held || s_voices[i].owner != held))
				mix_voice(&s_voices[i], acc);
		for (int i = 0; i < NSTREAMS; i++) {
			if (!s_streams[i].open)
				continue;
			if (held && (i == MUSIC ? s_music_owner == held : s_streams[i].owner == held))
				continue;   /* paused: the ring stays full, the writer waits */
			mix_stream(&s_streams[i], acc, i == MUSIC ? s_music_gain : 256);
		}
		for (int i = 0; i < MUSIC; i++)
			if (s_cb[i].task)
				xTaskNotifyGive(s_cb[i].task);   /* an audio callback: fill the stream again */
		xSemaphoreGive(s_lock);
		if (s_tone_left) {
			uint32_t n = s_tone_left < CHUNK ? s_tone_left : CHUNK;
			for (uint32_t i = 0; i < n; i++) {
				const int v = (s_tone_phase & 0x80000000u) ? s_tone_amp : -s_tone_amp;
				acc[2 * i] += v;
				acc[2 * i + 1] += v;
				s_tone_phase += s_tone_step;
			}
			s_tone_left -= n;
		}
		for (int i = 0; i < CHUNK * 2; i++) {
			const int32_t v = acc[i];
			out[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
		}
		esp_codec_dev_write(s_codec, out, sizeof(out));   /* paces the task */
	}
}

/* ---------------- voices ---------------- */

static void set_vol(voice_t *v, int volume, int pan)
{
	if (volume < 0) volume = 0;
	if (volume > 100) volume = 100;
	if (pan < -100) pan = -100;
	if (pan > 100) pan = 100;
	v->volume = volume;
	v->pan = pan;
	const int base = volume * 256 / 100;
	v->vl = pan > 0 ? base * (100 - pan) / 100 : base;
	v->vr = pan < 0 ? base * (100 + pan) / 100 : base;
}

static bool sound_ok(const p4dos_sound_t *s)
{
	return s && s->data && s->frames && s->rate >= 1000 && s->rate <= 192000 &&
	       (s->channels == 1 || s->channels == 2) && (s->bits == 8 || s->bits == 16);
}

int snd_play(const p4dos_sound_t *snd, int volume, int pan, uint32_t flags)
{
	if (!s_codec)
		return -P4DOS_ENODEV;
	if (!sound_ok(snd))
		return -P4DOS_EINVAL;
	xSemaphoreTake(s_lock, portMAX_DELAY);
	int i = 0;
	while (i < NVOICES && s_voices[i].active)
		i++;
	if (i == NVOICES) {
		xSemaphoreGive(s_lock);
		return -P4DOS_EBUSY;
	}
	voice_t *v = &s_voices[i];
	memcpy(&v->snd, snd, sizeof(p4dos_sound_t));
	v->snd.size = sizeof(p4dos_sound_t);
	v->pos = 0;
	v->step = ((uint64_t)snd->rate << 32) / RATE;
	v->flags = flags;
	v->owner = proc_current();
	v->gen = (v->gen % 127) + 1;
	set_vol(v, volume, pan);
	v->active = true;
	const int h = v->gen << 8 | i;
	xSemaphoreGive(s_lock);
	return h;
}

static voice_t *voice(int h)
{
	const int i = h & 0xFF;
	if (h < 0 || i >= NVOICES || s_voices[i].gen != ((h >> 8) & 0x7F))
		return NULL;
	return &s_voices[i];
}

int snd_voice(int h, int volume, int pan, int rate)
{
	xSemaphoreTake(s_lock, portMAX_DELAY);
	voice_t *v = voice(h);
	int r = 0;
	if (v && v->active) {
		set_vol(v, volume >= 0 ? volume : v->volume, pan != -1 ? pan : v->pan);   /* -1 keeps */
		if (rate > 0)
			v->step = ((uint64_t)rate << 32) / RATE;
		r = 1;
	}
	xSemaphoreGive(s_lock);
	return r;
}

void snd_stop(int h)
{
	xSemaphoreTake(s_lock, portMAX_DELAY);
	if (h == -1) {
		proc_t *p = proc_current();
		for (int i = 0; i < NVOICES; i++)
			if (s_voices[i].owner == p)
				s_voices[i].active = false;
	} else {
		voice_t *v = voice(h);
		if (v)
			v->active = false;
	}
	xSemaphoreGive(s_lock);
}

/* ---------------- streams ---------------- */

static int stream_open(int idx, int rate, proc_t *owner)
{
	stream_t *st = &s_streams[idx];
	if (!st->ring) {
		st->ring = heap_caps_calloc(RING * 2, sizeof(int16_t), MALLOC_CAP_SPIRAM);
		if (!st->ring)
			return -P4DOS_ENOMEM;
	}
	xSemaphoreTake(s_lock, portMAX_DELAY);
	st->wr = st->rd = 0;
	st->frac = 0;
	st->step = (uint32_t)(((uint64_t)rate << 16) / RATE);
	st->last_l = st->last_r = 0;
	st->owner = owner;
	st->open = true;
	xSemaphoreGive(s_lock);
	return idx;
}

int snd_stream_open(int rate, int channels)
{
	if (!s_codec)
		return -P4DOS_ENODEV;
	if (rate < 1000 || rate > 192000 || (channels != 1 && channels != 2))
		return -P4DOS_EINVAL;
	for (int i = 0; i < MUSIC; i++)
		if (!s_streams[i].open) {
			/* the ring is stereo: the handle keeps the channels the program writes */
			const int r = stream_open(i, rate, proc_current());
			return r >= 0 ? (channels << 8) | i : r;
		}
	return -P4DOS_EBUSY;
}

static int stream_write(stream_t *st, const int16_t *f, uint32_t count, int ch, bool wait, volatile bool *abort)
{
	uint32_t done = 0;
	while (done < count && st->open) {
		const uint32_t room = RING - (st->wr - st->rd);
		uint32_t n = count - done < room ? count - done : room;
		for (uint32_t i = 0; i < n; i++) {
			const uint32_t p = (st->wr + i) & (RING - 1);
			const int16_t *s = f + (size_t)(done + i) * ch;
			st->ring[2 * p] = s[0];
			st->ring[2 * p + 1] = ch == 2 ? s[1] : s[0];
		}
		__atomic_store_n(&st->wr, st->wr + n, __ATOMIC_RELEASE);
		done += n;
		if (done < count) {
			if (!wait || (abort && *abort))
				break;
			vTaskDelay(pdMS_TO_TICKS(3));
		}
	}
	return done;
}

int snd_stream_queued(int h)
{
	const int i = h & 0xFF;
	if (h < 0 || i >= MUSIC || !s_streams[i].open)
		return -P4DOS_EINVAL;
	return (int)(s_streams[i].wr - s_streams[i].rd);
}

int snd_stream_write(int h, const int16_t *frames, uint32_t count, int wait)
{
	const int i = h & 0xFF, ch = (h >> 8) & 3;
	if (h < 0 || i >= MUSIC || !s_streams[i].open || !frames || (ch != 1 && ch != 2))
		return -P4DOS_EINVAL;
	return stream_write(&s_streams[i], frames, count, ch, wait, NULL);
}

void snd_stream_close(int h)
{
	const int i = h & 0xFF;
	if (h < 0 || i >= MUSIC)
		return;
	xSemaphoreTake(s_lock, portMAX_DELAY);
	s_streams[i].open = false;
	xSemaphoreGive(s_lock);
}

/* ---------------- audio callback (API 11) ----------------
 * A stream filled by the program's callback in its audio task (loader.c: core 1, above the
 * program): the mixer wakes the task after every chunk, and the task calls the callback until
 * `target` frames are queued, about 12 ms at 44100 Hz with 128-frame blocks. */


static void audio_loop(void *arg)
{
	audio_cb_t *a = arg;
	stream_t *st = &s_streams[a->handle & 0xFF];
	while (!a->quit) {
		uint32_t q = st->wr - st->rd;
		while (q < a->target && !a->quit && st->open) {
			a->cb(a->buf, a->block, a->user);
			stream_write(st, a->buf, a->block, a->ch, false, NULL);
			q += a->block;
		}
		ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10));
	}
}

int snd_audio_start(int rate, int channels, int block, p4dos_audio_cb_t cb, void *user)
{
	if (!cb || block < 16 || block > 2048)
		return -P4DOS_EINVAL;
	const int h = snd_stream_open(rate, channels);
	if (h < 0)
		return h;
	audio_cb_t *a = &s_cb[h & 0xFF];
	memset(a, 0, sizeof *a);
	a->buf = heap_caps_malloc((size_t)block * channels * sizeof(int16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
	if (!a->buf) {
		snd_stream_close(h);
		return -P4DOS_ENOMEM;
	}
	a->owner = proc_current();
	a->handle = h;
	a->ch = channels;
	a->block = block;
	/* what the mixer takes in one chunk (in the stream's frames), and two blocks more */
	a->target = (uint32_t)((uint64_t)CHUNK * rate / RATE) + 1 + 2 * (uint32_t)block;
	if (a->target > RING - (uint32_t)block)
		a->target = RING - block;
	a->cb = cb;
	a->user = user;
	void *t = NULL;
	const int r = proc_audio_start(audio_loop, a, &t);   /* it may call cb before we return */
	if (r == 0) {
		xSemaphoreTake(s_lock, portMAX_DELAY);
		a->task = (TaskHandle_t)t;
		xSemaphoreGive(s_lock);
	}
	if (r < 0) {
		heap_caps_free(a->buf);
		memset(a, 0, sizeof *a);
		snd_stream_close(h);
		return r;
	}
	return h;
}

static void audio_stop(audio_cb_t *a)
{
	xSemaphoreTake(s_lock, portMAX_DELAY);
	a->task = NULL;              /* the mixer stops waking it */
	xSemaphoreGive(s_lock);
	proc_audio_stop(a->owner, &a->quit);
	heap_caps_free(a->buf);
	memset(a, 0, sizeof *a);
}

void snd_audio_stop(int h)
{
	const int i = h & 0xFF;
	if (h < 0 || i >= MUSIC || !s_cb[i].cb || s_cb[i].owner != proc_current())
		return;
	audio_stop(&s_cb[i]);
	snd_stream_close(h);
}

/* ---------------- sounds from files ---------------- */

p4dos_sound_t *snd_load(const char *path)
{
	uint8_t *data;
	uint32_t size;
	int r = dosfs_read_file(path, &data, &size);
	if (r < 0)
		return NULL;
	dec_t d;
	sndbuf_t *sb = NULL;
	if (dec_open(&d, data, size) == 0) {
		uint32_t cap = d.kind == DEC_WAV ? (d.end - d.pos) / (d.wav_frame ? d.wav_frame : 1) + 16 : (uint32_t)d.rate * 10;
		int16_t *pcm = heap_caps_malloc((size_t)cap * d.channels * 2, MALLOC_CAP_SPIRAM);
		uint32_t n = 0;
		while (pcm) {
			if (n + 4096 > cap) {
				cap = cap * 3 / 2 + 8192;
				int16_t *np = heap_caps_realloc(pcm, (size_t)cap * d.channels * 2, MALLOC_CAP_SPIRAM);
				if (!np) {
					heap_caps_free(pcm);
					pcm = NULL;
					break;
				}
				pcm = np;
			}
			const int k = dec_read(&d, pcm + (size_t)n * d.channels, 4096);
			if (k <= 0)
				break;
			n += k;
		}
		if (pcm && n) {
			sb = heap_caps_calloc(1, sizeof(sndbuf_t), MALLOC_CAP_SPIRAM);
			if (sb) {
				sb->s.size = sizeof(p4dos_sound_t);
				sb->s.data = heap_caps_realloc(pcm, (size_t)n * d.channels * 2, MALLOC_CAP_SPIRAM);
				if (!sb->s.data)
					sb->s.data = pcm;
				sb->s.frames = n;
				sb->s.rate = d.rate;
				sb->s.channels = d.channels;
				sb->s.bits = 16;
				sb->magic = SOUND_MAGIC;
				sb->owner = proc_current();
				xSemaphoreTake(s_lock, portMAX_DELAY);
				sb->next = s_sounds;
				s_sounds = sb;
				xSemaphoreGive(s_lock);
			} else
				heap_caps_free(pcm);
		} else
			heap_caps_free(pcm);
		dec_close(&d);
	}
	heap_caps_free(data);
	return sb ? &sb->s : NULL;
}

static void free_sound_locked(sndbuf_t *sb)
{
	/* voices playing it stop first */
	for (int i = 0; i < NVOICES; i++)
		if (s_voices[i].active && s_voices[i].snd.data == sb->s.data)
			s_voices[i].active = false;
	for (sndbuf_t **pp = &s_sounds; *pp; pp = &(*pp)->next)
		if (*pp == sb) {
			*pp = sb->next;
			break;
		}
	sb->magic = 0;
	heap_caps_free(sb->s.data);
	heap_caps_free(sb);
}

void snd_free(p4dos_sound_t *s)
{
	sndbuf_t *sb = (sndbuf_t *)s;
	if (!s || !esp_ptr_external_ram(s) || sb->magic != SOUND_MAGIC)
		return;
	xSemaphoreTake(s_lock, portMAX_DELAY);
	free_sound_locked(sb);
	xSemaphoreGive(s_lock);
}

/* ---------------- music ---------------- */

static void music_task(void *arg)
{
	(void)arg;
	int16_t *buf = heap_caps_malloc(2048 * 2 * sizeof(int16_t), MALLOC_CAP_SPIRAM);
	for (;;) {
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
		uint8_t *data = NULL;
		uint32_t size;
		dec_t d;
		if (dosfs_read_file(s_music_path, &data, &size) < 0 || dec_open(&d, data, size) < 0) {
			ESP_LOGW(TAG, "music: cannot play %s", s_music_path);
			heap_caps_free(data);
			s_music_busy = false;
			continue;
		}
		stream_open(MUSIC, d.rate, NULL);
		while (!s_music_stop) {
			const int n = dec_read(&d, buf, 2048);
			if (n <= 0) {
				if ((s_music_flags & P4DOS_SND_LOOP) && dec_rewind(&d) == 0)
					continue;
				break;
			}
			stream_write(&s_streams[MUSIC], buf, n, d.channels, true, &s_music_stop);
		}
		/* let the ring play out unless stopped */
		while (!s_music_stop && s_streams[MUSIC].wr - s_streams[MUSIC].rd > 1)
			vTaskDelay(pdMS_TO_TICKS(10));
		xSemaphoreTake(s_lock, portMAX_DELAY);
		s_streams[MUSIC].open = false;
		xSemaphoreGive(s_lock);
		dec_close(&d);
		heap_caps_free(data);
		s_music_busy = false;
	}
}

static void music_stop(void)
{
	if (!s_music_busy)
		return;
	s_music_stop = true;
	for (int i = 0; i < 200 && s_music_busy; i++)
		vTaskDelay(pdMS_TO_TICKS(5));
}

int snd_music(const char *path, uint32_t flags)
{
	if (flags & P4DOS_SND_STATUS)
		return s_music_busy ? 1 : 0;
	if (!s_codec || !s_music_task)
		return -P4DOS_ENODEV;
	music_stop();
	if (!path || !*path)
		return 0;
	p4dos_stat_t st = { .size = sizeof(st) };
	const int r = api_stat(path, &st);
	if (r < 0)
		return r;
	/* the full path: the music task has no current directory of the caller's */
	if (dosfs_full(path, s_music_path, sizeof(s_music_path)) < 0)
		strncpy(s_music_path, path, sizeof(s_music_path) - 1);
	s_music_flags = flags;
	s_music_owner = proc_current();
	s_music_stop = false;
	s_music_busy = true;
	xTaskNotifyGive(s_music_task);
	return 0;
}

/* ---------------- tone, volume ---------------- */

void snd_tone(int freq, int ms, int volume)
{
	if (!s_codec)
		return;
	if (freq <= 0 || ms <= 0) {
		s_tone_left = 0;
		return;
	}
	if (volume < 0) volume = 0;
	if (volume > 100) volume = 100;
	s_tone_amp = volume * 120;   /* full scale is harsh: at most about a third */
	s_tone_step = (uint32_t)(((uint64_t)freq << 32) / RATE);
	s_tone_left = (uint32_t)((uint64_t)ms * RATE / 1000);
}

int snd_volume(int volume)
{
	if (volume >= 0) {
		s_volume = volume > 100 ? 100 : volume;
		if (s_codec)
			esp_codec_dev_set_out_vol(s_codec, s_volume);
	}
	return s_volume;
}

int snd_music_volume(int volume)
{
	if (volume >= 0)
		s_music_gain = (volume > 100 ? 100 : volume) * 256 / 100;
	return s_music_gain * 100 / 256;
}

void snd_pause(int on)
{
	proc_t *p = proc_current();
	if (on)
		s_paused = p;
	else if (s_paused == p)
		s_paused = NULL;
}

/* ---------------- programs ending ---------------- */

void snd_proc_end(proc_t *p)
{
	if (!s_lock)
		return;
	if (s_paused == p)
		s_paused = NULL;
	if (s_music_owner == p && s_music_busy)
		music_stop();
	if (s_music_owner == p)
		s_music_gain = 256;
	for (int i = 0; i < MUSIC; i++)
		if (s_cb[i].cb && s_cb[i].owner == p)
			audio_stop(&s_cb[i]);   /* its task first: it runs the program's code */
	xSemaphoreTake(s_lock, portMAX_DELAY);
	for (int i = 0; i < NVOICES; i++)
		if (s_voices[i].owner == p)
			s_voices[i].active = false;
	for (int i = 0; i < MUSIC; i++)
		if (s_streams[i].owner == p)
			s_streams[i].open = false;
	for (;;) {
		sndbuf_t *sb = s_sounds;
		while (sb && sb->owner != p)
			sb = sb->next;
		if (!sb)
			break;
		free_sound_locked(sb);
	}
	xSemaphoreGive(s_lock);
}

void snd_init(void)
{
	s_lock = xSemaphoreCreateMutex();
	bsp_i2c_init();
	bsp_audio_init(NULL);
	s_codec = bsp_audio_codec_speaker_init();
	esp_codec_dev_sample_info_t fs = {
		.bits_per_sample = 16, .channel = 2, .channel_mask = 0, .sample_rate = RATE, .mclk_multiple = 0,
	};
	if (!s_codec || esp_codec_dev_open(s_codec, &fs) != ESP_CODEC_DEV_OK) {
		ESP_LOGE(TAG, "ES8311 codec not available: no sound");
		s_codec = NULL;
		return;
	}
	/* esp_codec_dev's default curve is 0-100 -> -50..0 dB, so the old default 70 was -15 dB
	 * and everything sounded faint on the line out. 0-100 -> -40..+6 dB instead: the ES8311
	 * DAC goes to +32 dB, and +6 dB only clips sounds already near full scale. */
	esp_codec_dev_vol_map_t vmap[2] = { { .vol = 1, .db_value = -40.0f }, { .vol = 100, .db_value = 6.0f } };
	esp_codec_dev_vol_curve_t curve = { .vol_map = vmap, .count = 2 };
	esp_codec_dev_set_vol_curve(s_codec, &curve);
	esp_codec_dev_set_out_vol(s_codec, s_volume);
	esp_codec_dev_set_out_mute(s_codec, false);
	xTaskCreatePinnedToCore(mixer_task, "snd_mix", 4096, NULL, 7, NULL, 0);
	xTaskCreatePinnedToCore(music_task, "snd_music", 8192, NULL, 4, &s_music_task, 0);
}

bool snd_ok(void)
{
	return s_codec != NULL;
}
