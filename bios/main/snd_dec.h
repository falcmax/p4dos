/* Audio file decoders (snd_dec.c): WAV, MP3, Ogg Vorbis, FLAC from memory to 16-bit samples. */
#pragma once
#include <stdint.h>
#include <stdbool.h>

enum { DEC_NONE, DEC_WAV, DEC_MP3, DEC_OGG, DEC_FLAC };

typedef struct {
	int kind;
	const uint8_t *data;
	uint32_t size, pos, end;
	int rate, channels;           /* channels 1 or 2 after dec_open */
	/* WAV */
	int wav_bits, wav_frame;
	bool wav_float;
	/* MP3 */
	void *mp3, *scratch;
	int16_t *pcm;
	int pcm_len, pcm_pos;
	/* Ogg */
	void *vorbis, *vheap;
	/* FLAC */
	void *flac;
	int flac_channels;            /* in the file (more than 2: the first two are kept) */
	int16_t *flac_buf;
} dec_t;

int dec_open(dec_t *d, const uint8_t *data, uint32_t size);   /* 0, or -1 if not a sound file */
int dec_read(dec_t *d, int16_t *out, int max_frames);         /* interleaved frames; 0 at the end */
int dec_rewind(dec_t *d);
void dec_close(dec_t *d);
