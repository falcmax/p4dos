/*
 * GFXDEMO.ELF - the P4-DOS graphics and sound services (API 3).
 *
 *   GFXDEMO          all the scenes; a key goes to the next, ESC ends
 *   GFXDEMO n        only scene n (1-6)
 *
 * 1 primitives and text, 320x240 RGB565      4 PPA scale, rotate and alpha blend
 * 2 sprites with a colour key, 320x240        5 direct drawing in display memory 1280x720
 * 3 256-colour palette plasma, 320x200 I8     6 sound: tone, voices, a synthesized stream
 *
 *   GFXDEMO 6 file   also plays a WAV/MP3/OGG file loaded with snd_load
 *   GFXDEMO crash    crashes in graphics mode with a sound playing: the BIOS cleans up
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include "p4dos.h"

static const p4dos_api_t *api;
static const char *s_sound_file;

/* the frames shown and the time, for a frame rate on the serial console */
static uint32_t t0, frames;

static int key(void)
{
	return api->con_kbhit() ? api->con_getkey() : 0;
}

static void fps_start(void)
{
	t0 = api->time_ms();
	frames = 0;
}

static void fps_report(const char *scene)
{
	const uint32_t ms = api->time_ms() - t0;
	printf("%s: %lu frames in %lu ms = %lu.%lu fps\n", scene, (unsigned long)frames, (unsigned long)ms,
	       (unsigned long)(ms ? frames * 1000 / ms : 0), (unsigned long)(ms ? frames * 10000 / ms % 10 : 0));
}

/* ---- 1: primitives ---- */
static int scene_primitives(void)
{
	p4dos_surface_t *s = api->gfx_open(320, 240, P4DOS_PIX_RGB565, 0);
	if (!s)
		return -1;
	fps_start();
	int k = 0;
	for (int t = 0; !(k = key()); t++) {
		api->gfx_fill(s, 0, 0, 320, 240, P4DOS_RGB(0, 0, 64));
		for (int i = 0; i < 16; i++)
			api->gfx_line(s, 160, 120, 160 + (int)(150 * cosf((t + i * 22) * 0.02f)),
			              120 + (int)(110 * sinf((t + i * 22) * 0.02f)), P4DOS_RGB(255, 16 * i, 255 - 16 * i));
		api->gfx_circle(s, 60, 60, 40, P4DOS_RGB(255, 200, 0), 1);
		api->gfx_circle(s, 260, 60, 40, P4DOS_RGB(0, 255, 128), 0);
		api->gfx_rect(s, 10, 150, 120, 70, P4DOS_RGB(255, 255, 255));
		api->gfx_fill(s, 200, 150, 100, 70, P4DOS_RGB(200, 0, 0));
		api->gfx_text(s, 12, 154, "P4-DOS", P4DOS_RGB(255, 255, 0), 0, P4DOS_FONT_8x16 | P4DOS_TEXT_SCALE(2));
		api->gfx_text(s, 12, 190, "8x8 font\x01\x03", P4DOS_RGB(0, 255, 255), P4DOS_RGB(0, 0, 128),
		              P4DOS_FONT_8x8 | P4DOS_TEXT_BG);
		char buf[32];
		snprintf(buf, sizeof(buf), "frame %d", t);
		api->gfx_text(s, 205, 175, buf, P4DOS_RGB(255, 255, 255), 0, P4DOS_FONT_8x12);
		api->gfx_present();
		frames++;
	}
	fps_report("primitives 320x240");
	return k;
}

/* ---- 2: sprites ---- */
static int scene_sprites(void)
{
	p4dos_surface_t *s = api->gfx_open(320, 240, P4DOS_PIX_RGB565, P4DOS_GFX_INTEGER);
	p4dos_surface_t *spr = api->gfx_new(16, 16, P4DOS_PIX_RGB565);
	if (!s || !spr)
		return -1;
	/* a ball on magenta, the transparent colour */
	const uint32_t key_c = P4DOS_RGB(255, 0, 255);
	api->gfx_fill(spr, 0, 0, 16, 16, key_c);
	api->gfx_circle(spr, 7, 7, 7, P4DOS_RGB(255, 255, 255), 1);
	api->gfx_circle(spr, 7, 7, 5, P4DOS_RGB(0, 160, 255), 1);
	api->gfx_pixel(spr, 5, 4, P4DOS_RGB(255, 255, 255));
	enum { N = 200 };
	static int x[N], y[N], dx[N], dy[N];
	for (int i = 0; i < N; i++) {
		x[i] = rand() % (304 << 4);
		y[i] = rand() % (224 << 4);
		dx[i] = (rand() % 61) - 30;
		dy[i] = (rand() % 61) - 30;
	}
	fps_start();
	int k = 0;
	while (!(k = key())) {
		for (int j = 0; j < 240; j += 16)
			api->gfx_fill(s, 0, j, 320, 16, ((j / 16) & 1) ? P4DOS_RGB(30, 30, 30) : P4DOS_RGB(50, 50, 50));
		for (int i = 0; i < N; i++) {
			x[i] += dx[i];
			y[i] += dy[i];
			if (x[i] < 0 || x[i] > (304 << 4)) dx[i] = -dx[i];
			if (y[i] < 0 || y[i] > (224 << 4)) dy[i] = -dy[i];
			api->gfx_blit(s, x[i] >> 4, y[i] >> 4, spr, 0, 0, 16, 16, P4DOS_BLIT_KEY, key_c);
		}
		api->gfx_text(s, 4, 4, "200 sprites, colour key", P4DOS_RGB(255, 255, 0), 0, P4DOS_FONT_8x8);
		api->gfx_present();
		frames++;
	}
	fps_report("sprites 320x240");
	api->gfx_free(spr);
	return k;
}

/* ---- 3: palette plasma ---- */
static int scene_plasma(void)
{
	p4dos_surface_t *s = api->gfx_open(320, 200, P4DOS_PIX_I8, 0);
	if (!s)
		return -1;
	static uint8_t sintab[256];
	for (int i = 0; i < 256; i++)
		sintab[i] = (uint8_t)(128 + 127 * sinf(i * 3.14159f / 128));
	uint8_t *px = s->pixels;
	for (int y = 0; y < 200; y++)
		for (int x = 0; x < 320; x++)
			px[y * s->stride + x] = (sintab[(x * 2) & 255] + sintab[(y * 3) & 255] + sintab[(x + y) & 255] +
			                         sintab[(int)(sqrtf((x - 160) * (x - 160) + (y - 100) * (y - 100)) * 4) & 255]) / 4;
	fps_start();
	int k = 0;
	for (int t = 0; !(k = key()); t++) {
		/* only the palette changes */
		for (int i = 0; i < 256; i++) {
			const int r = sintab[(i + t) & 255], g = sintab[(i * 2 + t * 3 + 85) & 255], b = sintab[(i + 170 - t * 2) & 255];
			s->palette[i] = r << 16 | g << 8 | b;
		}
		api->gfx_text(s, 4, 4, "palette cycling, 320x200x256", 15, 0, P4DOS_FONT_8x8);
		api->gfx_present();
		frames++;
	}
	fps_report("plasma 320x200 I8");
	return k;
}

/* ---- 4: PPA ---- */
static int scene_ppa(void)
{
	p4dos_surface_t *s = api->gfx_open(640, 360, P4DOS_PIX_RGB888, 0);
	p4dos_surface_t *pic = api->gfx_new(64, 64, P4DOS_PIX_RGB888);
	p4dos_surface_t *glass = api->gfx_new(200, 120, P4DOS_PIX_ARGB8888);
	if (!s || !pic || !glass)
		return -1;
	/* a small picture: checks and an arrow, to see the turns */
	for (int y = 0; y < 64; y++)
		for (int x = 0; x < 64; x++)
			api->gfx_pixel(pic, x, y, ((x / 8 + y / 8) & 1) ? P4DOS_RGB(255, 255, 255) : P4DOS_RGB(0, 128, 0));
	api->gfx_fill(pic, 28, 8, 8, 40, P4DOS_RGB(255, 0, 0));
	for (int i = 0; i < 12; i++)
		api->gfx_line(pic, 32 - i, 8 + i, 32 + i, 8 + i, P4DOS_RGB(255, 0, 0));
	/* half-transparent glass with a solid frame */
	api->gfx_fill(glass, 0, 0, 200, 120, P4DOS_RGBA(0, 80, 255, 110));
	api->gfx_rect(glass, 0, 0, 200, 120, P4DOS_RGBA(255, 255, 255, 255));
	api->gfx_text(glass, 10, 10, "alpha blend (PPA)", P4DOS_RGBA(255, 255, 255, 255), 0, P4DOS_FONT_8x16);
	fps_start();
	int k = 0;
	for (int t = 0; !(k = key()); t++) {
		for (int y = 0; y < 360; y += 20)
			api->gfx_fill(s, 0, y, 640, 20, P4DOS_RGB(y / 2, 0, 180 - y / 2));
		const int z = 32 + (int)(48 * (1 + sinf(t * 0.05f)));
		api->gfx_stretch(s, 20, 20, z, z, pic, 0, 0, 64, 64, 0);
		api->gfx_stretch(s, 200, 20, 128, 128, pic, 0, 0, 64, 64, P4DOS_BLIT_ROT90);
		api->gfx_stretch(s, 340, 20, 128, 128, pic, 0, 0, 64, 64, P4DOS_BLIT_ROT180);
		api->gfx_stretch(s, 480, 20, 128, 128, pic, 0, 0, 64, 64, P4DOS_BLIT_FLIPX);
		api->gfx_text(s, 200, 152, "ROT90     ROT180     FLIPX", P4DOS_RGB(255, 255, 255), 0, P4DOS_FONT_8x16);
		api->gfx_blend(s, 220 + (int)(200 * sinf(t * 0.03f)), 200, glass, 0, 0, 200, 120, 255);
		api->gfx_present();
		frames++;
	}
	fps_report("PPA 640x360");
	api->gfx_free(pic);
	api->gfx_free(glass);
	return k;
}

/* ---- 5: direct ---- */
static int scene_direct(void)
{
	p4dos_surface_t *s = api->gfx_open(0, 0, P4DOS_PIX_RGB888, P4DOS_GFX_DIRECT);
	if (!s)
		return -1;
	fps_start();
	int k = 0;
	for (int t = 0; !(k = key()); t++) {
		/* the whole frame each time: the buffer holds the frame before last */
		api->gfx_fill(s, 0, 0, 1280, 720, P4DOS_RGB(0, 0, 0));
		for (int i = 0; i < 12; i++) {
			const int x = 640 + (int)(500 * sinf(t * 0.02f + i * 0.5f)) - 60;
			const int y = 360 + (int)(280 * cosf(t * 0.03f + i * 0.7f)) - 60;
			api->gfx_fill(s, x, y, 120, 120, P4DOS_RGB(20 * i, 255 - 20 * i, 128));
		}
		api->gfx_text(s, 20, 20, "1280x720 direct", P4DOS_RGB(255, 255, 255), 0, P4DOS_FONT_8x16 | P4DOS_TEXT_SCALE(3));
		api->gfx_present();
		frames++;
	}
	fps_report("direct 1280x720");
	return k;
}

/* ---- 6: sound ---- */
static int scene_sound(void)
{
	p4dos_surface_t *s = api->gfx_open(320, 240, P4DOS_PIX_RGB565, 0);
	if (!s)
		return -1;
	api->gfx_fill(s, 0, 0, 320, 240, P4DOS_RGB(0, 40, 0));
	api->gfx_text(s, 10, 10, "Sound", P4DOS_RGB(255, 255, 255), 0, P4DOS_FONT_8x16 | P4DOS_TEXT_SCALE(2));
	api->gfx_text(s, 10, 50, "tone, voices, stream", P4DOS_RGB(200, 255, 200), 0, P4DOS_FONT_8x16);
	api->gfx_present();

	/* the PC speaker */
	static const int notes[] = { 523, 659, 784, 1047 };
	for (int i = 0; i < 4; i++) {
		api->snd_tone(notes[i], 120, 50);
		api->delay_ms(140);
	}
	/* a voice: a decaying sine made in memory, played at three pitches and pans */
	enum { SR = 22050, LEN = SR / 2 };
	int16_t *pcm = malloc(LEN * sizeof(int16_t));
	p4dos_sound_t snd = { .size = sizeof(snd), .data = pcm, .frames = LEN, .rate = SR, .channels = 1, .bits = 16 };
	for (int i = 0; i < LEN; i++)
		pcm[i] = (int16_t)(20000 * sinf(i * 2 * 3.14159f * 440 / SR) * expf(-6.0f * i / LEN));
	api->snd_play(&snd, 80, -100, 0);
	api->delay_ms(300);
	snd.rate = SR * 5 / 4;
	api->snd_play(&snd, 80, 0, 0);
	api->delay_ms(300);
	snd.rate = SR * 3 / 2;
	api->snd_play(&snd, 80, 100, 0);
	api->delay_ms(600);

	/* a stream: a little tune synthesized as it plays */
	int st = api->snd_stream_open(32000, 2);
	static const int tune[] = { 392, 392, 440, 392, 523, 494, 0, 392, 392, 440, 392, 587, 523, 0 };
	int16_t buf[2 * 512];
	float ph = 0;
	int k = 0;
	for (unsigned n = 0; n < sizeof(tune) / sizeof(tune[0]) && !(k = key()); n++) {
		for (int blk = 0; blk < 16; blk++) {   /* 16 x 512 frames = 0.256 s */
			for (int i = 0; i < 512; i++) {
				const float env = (blk == 15) ? (512 - i) / 512.0f : 1.0f;
				const int16_t v = tune[n] ? (int16_t)(9000 * env * (sinf(ph) + 0.3f * sinf(3 * ph))) : 0;
				ph += 2 * 3.14159f * tune[n] / 32000;
				if (ph > 6.2832f) ph -= 6.2832f;
				buf[2 * i] = v;
				buf[2 * i + 1] = v;
			}
			api->snd_stream_write(st, buf, 512, 1);
		}
	}
	api->delay_ms(300);
	api->snd_stream_close(st);
	if (s_sound_file && !k) {
		const uint32_t t = api->time_ms();
		p4dos_sound_t *f = api->snd_load(s_sound_file);
		if (f) {
			printf("%s: %lu frames, %lu Hz, %u ch, decoded in %lu ms\n", s_sound_file, (unsigned long)f->frames,
			       (unsigned long)f->rate, f->channels, (unsigned long)(api->time_ms() - t));
			const int v = api->snd_play(f, 90, 0, 0);
			while (!(k = key()) && api->snd_voice(v, -1, -1, -1))
				api->delay_ms(50);
			api->snd_free(f);
		} else
			printf("%s: cannot load\n", s_sound_file);
	}
	api->gfx_text(s, 10, 200, "a key: next", P4DOS_RGB(255, 255, 0), 0, P4DOS_FONT_8x16);
	api->gfx_present();
	if (!k)
		k = api->con_getkey();
	free(pcm);
	return k;
}

int main(int argc, char **argv)
{
	api = p4dos_api;
	int (*const scenes[])(void) = { scene_primitives, scene_sprites, scene_plasma, scene_ppa, scene_direct, scene_sound };
	const int n = sizeof(scenes) / sizeof(scenes[0]);
	int first = 0, last = n - 1;
	if (argc > 1 && !strcasecmp(argv[1], "crash")) {
		p4dos_surface_t *s = api->gfx_open(320, 240, P4DOS_PIX_RGB565, 0);
		api->gfx_fill(s, 0, 0, 320, 240, P4DOS_RGB(128, 0, 0));
		api->gfx_present();
		api->snd_tone(440, 3000, 30);
		int st = api->snd_stream_open(22050, 1);
		static int16_t z[4096];
		api->snd_stream_write(st, z, 4096, 0);
		api->delay_ms(1500);
		*(volatile int *)0 = 1;
	}
	if (argc > 1) {
		first = last = atoi(argv[1]) - 1;
		if (argc > 2)
			s_sound_file = argv[2];
		if (first < 0 || first >= n) {
			printf("usage: GFXDEMO [1-%d]\n", n);
			return 1;
		}
	}
	for (int i = first; i <= last; i++) {
		const int k = scenes[i]();
		if (k < 0) {
			api->gfx_close();
			printf("scene %d: graphics mode not available\n", i + 1);
			return 1;
		}
		if (k == P4DOS_KEY_ESC)
			break;
	}
	api->gfx_close();
	return 0;
}
