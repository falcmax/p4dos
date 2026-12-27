/*
 * Audio file decoders for the sound services: WAV (PCM 8/16/24/32-bit, float), MP3 (minimp3,
 * CC0), Ogg Vorbis (stb_vorbis, public domain) and FLAC (dr_flac, public domain or MIT-0);
 * from the BMDS project's copies in third_party/. Files are decoded from memory.
 */
#include <string.h>
#include "esp_heap_caps.h"
#include "snd_dec.h"

/* both decoders have a static get_bits() */
#define get_bits mp3_get_bits
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD
#include "third_party/minimp3.h"
#undef get_bits

#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "third_party/stb_vorbis.c"

#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_OGG
#define DR_FLAC_NO_SIMD
#include "third_party/dr_flac.h"

#define VORBIS_HEAP (256 * 1024)

static inline uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }

static int wav_open(dec_t *d)
{
	const uint8_t *p = d->data;
	if (d->size < 44 || memcmp(p + 8, "WAVE", 4))
		return -1;
	bool fmt = false;
	for (uint32_t o = 12; o + 8 <= d->size;) {
		const uint32_t len = le32(p + o + 4);
		if (!memcmp(p + o, "fmt ", 4) && len >= 16) {
			int tag = le16(p + o + 8);
			d->channels = le16(p + o + 10);
			d->rate = le32(p + o + 12);
			d->wav_bits = le16(p + o + 22);
			if (tag == 0xFFFE && len >= 40)
				tag = le16(p + o + 32);   /* WAVE_FORMAT_EXTENSIBLE: the sub-format */
			d->wav_float = tag == 3;
			if ((tag != 1 && tag != 3) || !d->channels || !d->rate)
				return -1;
			fmt = true;
		} else if (!memcmp(p + o, "data", 4) && fmt) {
			d->pos = o + 8;
			d->end = len > d->size - d->pos ? d->size : d->pos + len;
			d->wav_frame = d->channels * (d->wav_bits / 8);
			if (!d->wav_frame || (d->wav_bits != 8 && d->wav_bits != 16 && d->wav_bits != 24 && d->wav_bits != 32))
				return -1;
			return 0;
		}
		o += 8 + len + (len & 1);
	}
	return -1;
}

static int wav_read(dec_t *d, int16_t *out, int max)
{
	const int ch = d->channels > 2 ? 2 : d->channels;
	int n = 0;
	while (n < max && d->pos + d->wav_frame <= d->end) {
		const uint8_t *f = d->data + d->pos;
		for (int c = 0; c < ch; c++) {
			const uint8_t *s = f + c * (d->wav_bits / 8);
			int v;
			switch (d->wav_bits) {
			case 8: v = (s[0] - 128) << 8; break;
			case 16: v = (int16_t)le16(s); break;
			case 24: v = (int16_t)(s[1] | s[2] << 8); break;
			default:
				if (d->wav_float) {
					float x;
					memcpy(&x, s, 4);
					x = x > 1.0f ? 1.0f : x < -1.0f ? -1.0f : x;
					v = (int)(x * 32767.0f);
				} else
					v = (int16_t)le16(s + 2);
				break;
			}
			out[n * ch + c] = v;
		}
		d->pos += d->wav_frame;
		n++;
	}
	return n;
}

/* ---- MP3 ---- */

static int mp3_open(dec_t *d)
{
	/* an ID3v2 tag in front */
	if (d->size > 10 && !memcmp(d->data, "ID3", 3)) {
		const uint32_t t = (d->data[6] & 0x7F) << 21 | (d->data[7] & 0x7F) << 14 | (d->data[8] & 0x7F) << 7 | (d->data[9] & 0x7F);
		d->pos = 10 + t + ((d->data[5] & 0x10) ? 10 : 0);
	}
	d->end = d->size;
	d->mp3 = heap_caps_calloc(1, sizeof(mp3dec_t), MALLOC_CAP_SPIRAM);
	d->scratch = heap_caps_malloc(mp3dec_scratch_bytes(), MALLOC_CAP_SPIRAM);
	d->pcm = heap_caps_malloc(MINIMP3_MAX_SAMPLES_PER_FRAME * sizeof(int16_t), MALLOC_CAP_SPIRAM);
	if (!d->mp3 || !d->scratch || !d->pcm)
		return -1;
	mp3dec_init(d->mp3);
	/* the first frame tells the rate and the channels */
	mp3dec_frame_info_t info;
	for (int tries = 0; tries < 64 && d->pos < d->end; tries++) {
		const int n = mp3dec_decode_frame_scratch(d->mp3, d->data + d->pos, d->end - d->pos, d->pcm, &info, d->scratch);
		if (!info.frame_bytes)
			return -1;
		d->pos += info.frame_bytes;
		if (n > 0) {
			d->rate = info.hz;
			d->channels = info.channels;
			d->pcm_len = n;
			d->pcm_pos = 0;
			return 0;
		}
	}
	return -1;
}

static int mp3_read(dec_t *d, int16_t *out, int max)
{
	const int ch = d->channels;
	int n = 0;
	while (n < max) {
		if (d->pcm_pos >= d->pcm_len) {
			if (d->pos >= d->end)
				break;
			mp3dec_frame_info_t info;
			const int k = mp3dec_decode_frame_scratch(d->mp3, d->data + d->pos, d->end - d->pos, d->pcm, &info, d->scratch);
			if (!info.frame_bytes) {
				d->pos = d->end;
				break;
			}
			d->pos += info.frame_bytes;
			if (k <= 0 || info.channels != ch)
				continue;
			d->pcm_len = k;
			d->pcm_pos = 0;
		}
		int k = d->pcm_len - d->pcm_pos;
		if (k > max - n)
			k = max - n;
		memcpy(out + n * ch, d->pcm + d->pcm_pos * ch, (size_t)k * ch * sizeof(int16_t));
		d->pcm_pos += k;
		n += k;
	}
	return n;
}

/* ---- Ogg Vorbis ---- */

static int ogg_open(dec_t *d)
{
	d->vheap = heap_caps_malloc(VORBIS_HEAP, MALLOC_CAP_SPIRAM);
	if (!d->vheap)
		return -1;
	stb_vorbis_alloc a = { .alloc_buffer = d->vheap, .alloc_buffer_length_in_bytes = VORBIS_HEAP };
	int err = 0;
	d->vorbis = stb_vorbis_open_memory(d->data, d->size, &err, &a);
	if (!d->vorbis)
		return -1;
	const stb_vorbis_info i = stb_vorbis_get_info(d->vorbis);
	d->rate = i.sample_rate;
	d->channels = i.channels;
	return d->rate && d->channels ? 0 : -1;
}

static int ogg_read(dec_t *d, int16_t *out, int max)
{
	const int ch = d->channels > 2 ? 2 : d->channels;
	return stb_vorbis_get_samples_short_interleaved(d->vorbis, ch, out, max * ch);
}

/* ---- FLAC ---- */

static void *fl_malloc(size_t n, void *u) { (void)u; return heap_caps_malloc(n, MALLOC_CAP_SPIRAM); }
static void *fl_realloc(void *p, size_t n, void *u) { (void)u; return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM); }
static void fl_free(void *p, void *u) { (void)u; heap_caps_free(p); }

#define FLAC_CHUNK 1024

static int flac_open(dec_t *d)
{
	const drflac_allocation_callbacks a = { .onMalloc = fl_malloc, .onRealloc = fl_realloc, .onFree = fl_free };
	drflac *f = drflac_open_memory(d->data, d->size, &a);
	if (!f)
		return -1;
	d->flac = f;
	d->rate = (int)f->sampleRate;
	d->flac_channels = f->channels;
	d->channels = f->channels > 2 ? 2 : f->channels;
	if (f->channels > 2) {
		d->flac_buf = heap_caps_malloc((size_t)FLAC_CHUNK * f->channels * sizeof(int16_t), MALLOC_CAP_SPIRAM);
		if (!d->flac_buf)
			return -1;
	}
	return 0;
}

static int flac_read(dec_t *d, int16_t *out, int max)
{
	drflac *f = d->flac;
	if (!d->flac_buf)
		return (int)drflac_read_pcm_frames_s16(f, (drflac_uint64)max, out);
	int done = 0;
	while (done < max) {
		const int n = (int)drflac_read_pcm_frames_s16(f, max - done < FLAC_CHUNK ? max - done : FLAC_CHUNK, d->flac_buf);
		if (n <= 0)
			break;
		for (int i = 0; i < n; i++) {
			out[(done + i) * 2] = d->flac_buf[i * d->flac_channels];
			out[(done + i) * 2 + 1] = d->flac_buf[i * d->flac_channels + 1];
		}
		done += n;
	}
	return done;
}

/* ---- common ---- */

void dec_close(dec_t *d)
{
	if (d->vorbis)
		stb_vorbis_close(d->vorbis);
	if (d->flac)
		drflac_close(d->flac);
	heap_caps_free(d->flac_buf);
	heap_caps_free(d->vheap);
	heap_caps_free(d->mp3);
	heap_caps_free(d->scratch);
	heap_caps_free(d->pcm);
	const uint8_t *data = d->data;
	const uint32_t size = d->size;
	memset(d, 0, sizeof(*d));
	d->data = data;
	d->size = size;
}

int dec_open(dec_t *d, const uint8_t *data, uint32_t size)
{
	memset(d, 0, sizeof(*d));
	d->data = data;
	d->size = size;
	int r;
	if (size >= 12 && !memcmp(data, "RIFF", 4)) {
		d->kind = DEC_WAV;
		r = wav_open(d);
	} else if (size >= 4 && !memcmp(data, "fLaC", 4)) {
		d->kind = DEC_FLAC;
		r = flac_open(d);
	} else if (size >= 4 && !memcmp(data, "OggS", 4)) {
		d->kind = DEC_OGG;
		r = ogg_open(d);
	} else {
		d->kind = DEC_MP3;
		r = mp3_open(d);
	}
	if (r < 0) {
		dec_close(d);
		return -1;
	}
	if (d->channels > 2)
		d->channels = 2;   /* WAV, OGG: the first two */
	return 0;
}

int dec_read(dec_t *d, int16_t *out, int max_frames)
{
	switch (d->kind) {
	case DEC_WAV: return wav_read(d, out, max_frames);
	case DEC_MP3: return mp3_read(d, out, max_frames);
	case DEC_OGG: return ogg_read(d, out, max_frames);
	case DEC_FLAC: return flac_read(d, out, max_frames);
	default: return 0;
	}
}

int dec_rewind(dec_t *d)
{
	const uint8_t *data = d->data;
	const uint32_t size = d->size;
	dec_close(d);
	return dec_open(d, data, size);
}
