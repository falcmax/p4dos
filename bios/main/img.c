/*
 * P4-DOS images (API 3): JPEG with the P4's hardware codec, PNG (inflate from the chip ROM's
 * miniz), BMP; saving as JPEG (hardware encoder) or BMP; PrtScr saves the screen.
 */
#include <string.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "driver/jpeg_decode.h"
#include "driver/jpeg_encode.h"
#include "miniz.h"
#include "bios.h"

static const char *TAG = "img";

static SemaphoreHandle_t s_lock;
static jpeg_decoder_handle_t s_jdec;
static jpeg_encoder_handle_t s_jenc;
static int s_err;
static TaskHandle_t s_shot_task;

static int fmt_bpp(int fmt)
{
	return fmt == P4DOS_PIX_I8 ? 1 : fmt == P4DOS_PIX_RGB565 ? 2 : fmt == P4DOS_PIX_RGB888 ? 3 :
	       fmt == P4DOS_PIX_ARGB8888 ? 4 : 0;
}

/* a surface in another format (src released) */
static p4dos_surface_t *convert(p4dos_surface_t *src, int fmt)
{
	if (!src || !fmt || (uint32_t)fmt == src->format)
		return src;
	p4dos_surface_t *d = gfx_surface_alloc(src->w, src->h, fmt, src->w, src->h);
	if (d)
		gfx_blit(d, 0, 0, src, 0, 0, src->w, src->h, 0, 0);
	gfx_surface_release(src);
	return d;
}

/* ---------------- JPEG ---------------- */

static p4dos_surface_t *jpeg_decode(const uint8_t *data, uint32_t size, int fmt, p4dos_surface_t *into)
{
	jpeg_decode_picture_info_t info;
	if (jpeg_decoder_get_info(data, size, &info) != ESP_OK || !info.width || !info.height) {
		s_err = P4DOS_EINVAL;
		return NULL;
	}
	if (!s_jdec) {
		jpeg_decode_engine_cfg_t c = { .intr_priority = 0, .timeout_ms = 2000 };
		if (jpeg_new_decoder_engine(&c, &s_jdec) != ESP_OK) {
			s_jdec = NULL;
			s_err = P4DOS_ENODEV;
			return NULL;
		}
	}
	const bool gray = info.sample_method == JPEG_DOWN_SAMPLING_GRAY;
	const int mw = (info.sample_method == JPEG_DOWN_SAMPLING_YUV420 || info.sample_method == JPEG_DOWN_SAMPLING_YUV422) ? 16 : 8;
	const int mh = info.sample_method == JPEG_DOWN_SAMPLING_YUV420 ? 16 : 8;
	const int pw = (info.width + mw - 1) / mw * mw, ph = (info.height + mh - 1) / mh * mh;
	/* the hardware gives RGB565, RGB888 or grey; the rest is converted afterwards */
	int out_fmt = (fmt == P4DOS_PIX_RGB565 && !gray) ? P4DOS_PIX_RGB565 : gray ? P4DOS_PIX_I8 : P4DOS_PIX_RGB888;
	if (!fmt)
		fmt = P4DOS_PIX_RGB888;
	p4dos_surface_t *s = NULL;
	if (into && gfx_valid(into) && into->w == (int)info.width && into->h == (int)info.height &&
	    into->format == (uint32_t)out_fmt && into->stride == pw * fmt_bpp(out_fmt) && !gray)
		s = into;
	else
		s = gfx_surface_alloc(info.width, info.height, out_fmt, pw, ph);
	if (!s) {
		s_err = P4DOS_ENOMEM;
		return NULL;
	}
	jpeg_decode_cfg_t dc = {
		.output_format = gray ? JPEG_DECODE_OUT_FORMAT_GRAY :
		                 out_fmt == P4DOS_PIX_RGB565 ? JPEG_DECODE_OUT_FORMAT_RGB565 : JPEG_DECODE_OUT_FORMAT_RGB888,
		.rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR,
		.conv_std = JPEG_YUV_RGB_CONV_STD_BT601,
	};
	uint32_t out = 0;
	const uint32_t cap = (((uint32_t)s->stride * ph) + 127) & ~127u;
	const esp_err_t e = jpeg_decoder_process(s_jdec, &dc, data, size, s->pixels, cap, &out);
	if (e != ESP_OK) {
		ESP_LOGW(TAG, "JPEG decode: %s", esp_err_to_name(e));
		if (s != into)
			gfx_surface_release(s);
		s_err = P4DOS_EINVAL;   /* progressive JPEG, or damaged */
		return NULL;
	}
	if (s == into)
		return s;
	if (gray) {
		/* grey bytes: an I8 picture with a grey palette */
		for (int i = 0; i < 256; i++)
			s->palette[i] = i << 16 | i << 8 | i;
	}
	return convert(s, fmt);
}

static int jpeg_save(const p4dos_surface_t *src, const char *path, int quality)
{
	if (!s_jenc) {
		jpeg_encode_engine_cfg_t c = { .intr_priority = 0, .timeout_ms = 2000 };
		if (jpeg_new_encoder_engine(&c, &s_jenc) != ESP_OK) {
			s_jenc = NULL;
			return -P4DOS_ENODEV;
		}
	}
	/* the encoder takes RGB888 or RGB565 rows without padding */
	const p4dos_surface_t *in = src;
	p4dos_surface_t *tmp = NULL;
	const int b = fmt_bpp(src->format);
	if ((src->format != P4DOS_PIX_RGB888 && src->format != P4DOS_PIX_RGB565) || src->stride != src->w * b) {
		const int f = src->format == P4DOS_PIX_RGB565 ? P4DOS_PIX_RGB565 : P4DOS_PIX_RGB888;
		tmp = gfx_surface_alloc(src->w, src->h, f, src->w, src->h);
		if (!tmp)
			return -P4DOS_ENOMEM;
		gfx_blit(tmp, 0, 0, src, 0, 0, src->w, src->h, 0, 0);
		in = tmp;
	}
	jpeg_encode_memory_alloc_cfg_t mc = { .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER };
	size_t cap = 0;
	const uint32_t want = (uint32_t)in->w * in->h * 3 / 2 + 4096;
	uint8_t *outbuf = jpeg_alloc_encoder_mem(want, &mc, &cap);
	int r = 0;
	if (!outbuf)
		r = -P4DOS_ENOMEM;
	else {
		jpeg_encode_cfg_t ec = {
			.width = in->w, .height = in->h,
			.src_type = in->format == P4DOS_PIX_RGB565 ? JPEG_ENCODE_IN_FORMAT_RGB565 : JPEG_ENCODE_IN_FORMAT_RGB888,
			.sub_sample = JPEG_DOWN_SAMPLING_YUV420,
			.image_quality = quality < 1 ? 90 : quality > 100 ? 100 : quality,
		};
		uint32_t len = 0;
		gfx_wb(in->pixels, (size_t)in->stride * in->h);
		if (jpeg_encoder_process(s_jenc, &ec, in->pixels, (uint32_t)in->stride * in->h, outbuf, cap, &len) != ESP_OK)
			r = -P4DOS_EIO;
		else {
			const int fd = api_open(path, P4DOS_O_WRONLY | P4DOS_O_CREAT | P4DOS_O_TRUNC);
			if (fd < 0)
				r = fd;
			else {
				const int32_t w = api_write(fd, outbuf, len);
				api_close(fd);
				r = w == (int32_t)len ? 0 : (w < 0 ? w : -P4DOS_ENOSPC);
			}
		}
		heap_caps_free(outbuf);
	}
	if (tmp)
		gfx_surface_release(tmp);
	return r;
}

/* ---------------- PNG ---------------- */

static inline uint32_t be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static inline int paeth(int a, int b, int c)
{
	const int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
	return (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
}

/* undo the row filters of a w x h (sub)image starting at raw; returns the bytes used */
static int unfilter(uint8_t *raw, int rowbytes, int h, int bpp)
{
	uint8_t *prev = NULL;
	for (int y = 0; y < h; y++) {
		uint8_t *row = raw + (size_t)y * (rowbytes + 1);
		const int f = row[0];
		uint8_t *p = row + 1;
		for (int i = 0; i < rowbytes; i++) {
			const int a = i >= bpp ? p[i - bpp] : 0, b = prev ? prev[i] : 0, c = (prev && i >= bpp) ? prev[i - bpp] : 0;
			switch (f) {
			case 1: p[i] += a; break;
			case 2: p[i] += b; break;
			case 3: p[i] += (a + b) >> 1; break;
			case 4: p[i] += paeth(a, b, c); break;
			case 0: break;
			default: return -1;
			}
		}
		prev = p;
	}
	return h * (rowbytes + 1);
}

typedef struct {
	int depth, ctype, channels;
	uint32_t pal[256];            /* 0xAARRGGBB */
	int trns_gray, trns_r, trns_g, trns_b;   /* -1: none */
} png_t;

static inline int sample(const uint8_t *row, int x, int depth, int ch, int c)
{
	if (depth == 8)
		return row[x * ch + c];
	if (depth == 16)
		return row[(x * ch + c) * 2];   /* high byte */
	const int bit = x * depth;
	return (row[bit >> 3] >> (8 - depth - (bit & 7))) & ((1 << depth) - 1);
}

static uint32_t png_pixel(const png_t *pg, const uint8_t *row, int x)
{
	const int d = pg->depth;
	switch (pg->ctype) {
	case 0: {   /* grey */
		int v = sample(row, x, d, 1, 0);
		int raw = d == 16 ? (row[x * 2] << 8 | row[x * 2 + 1]) : v;
		if (d < 8)
			v = v * 255 / ((1 << d) - 1);
		const uint32_t a = (pg->trns_gray >= 0 && raw == pg->trns_gray) ? 0 : 255;
		return a << 24 | v << 16 | v << 8 | v;
	}
	case 2: {   /* RGB */
		const int r = sample(row, x, d, 3, 0), g = sample(row, x, d, 3, 1), b = sample(row, x, d, 3, 2);
		uint32_t a = 255;
		if (pg->trns_r >= 0) {
			const int rr = d == 16 ? (row[x * 6] << 8 | row[x * 6 + 1]) : r;
			const int gg = d == 16 ? (row[x * 6 + 2] << 8 | row[x * 6 + 3]) : g;
			const int bb = d == 16 ? (row[x * 6 + 4] << 8 | row[x * 6 + 5]) : b;
			if (rr == pg->trns_r && gg == pg->trns_g && bb == pg->trns_b)
				a = 0;
		}
		return a << 24 | r << 16 | g << 8 | b;
	}
	case 3:
		return pg->pal[sample(row, x, d, 1, 0)];
	case 4: {
		const int v = sample(row, x, d, 2, 0), a = sample(row, x, d, 2, 1);
		return (uint32_t)a << 24 | v << 16 | v << 8 | v;
	}
	default: {
		const int r = sample(row, x, d, 4, 0), g = sample(row, x, d, 4, 1), b = sample(row, x, d, 4, 2), a = sample(row, x, d, 4, 3);
		return (uint32_t)a << 24 | r << 16 | g << 8 | b;
	}
	}
}

static p4dos_surface_t *png_decode(const uint8_t *data, uint32_t size, int fmt)
{
	s_err = P4DOS_EINVAL;
	if (size < 33 || memcmp(data + 12, "IHDR", 4))
		return NULL;
	const int w = be32(data + 16), h = be32(data + 20);
	png_t *pg = heap_caps_calloc(1, sizeof(png_t), MALLOC_CAP_SPIRAM);
	if (!pg) {
		s_err = P4DOS_ENOMEM;
		return NULL;
	}
	pg->depth = data[24];
	pg->ctype = data[25];
	const int interlace = data[28];
	pg->trns_gray = pg->trns_r = -1;
	static const int chans[7] = { 1, 0, 3, 1, 2, 0, 4 };
	if (w <= 0 || h <= 0 || w > 8192 || h > 8192 || pg->ctype > 6 || !chans[pg->ctype] || data[26] || data[27]) {
		heap_caps_free(pg);
		return NULL;
	}
	pg->channels = chans[pg->ctype];
	for (int i = 0; i < 256; i++)
		pg->pal[i] = 0xFF000000u;
	/* the chunks: palette, transparency, and the compressed data joined */
	uint8_t *z = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
	uint32_t zlen = 0;
	bool alpha = pg->ctype == 4 || pg->ctype == 6;
	for (uint32_t o = 8; z && o + 12 <= size;) {
		const uint32_t len = be32(data + o);
		const uint8_t *t = data + o + 4, *d = data + o + 8;
		if (len > size - o - 12)
			break;
		if (!memcmp(t, "PLTE", 4))
			for (uint32_t i = 0; i < len / 3 && i < 256; i++)
				pg->pal[i] = 0xFF000000u | d[i * 3] << 16 | d[i * 3 + 1] << 8 | d[i * 3 + 2];
		else if (!memcmp(t, "tRNS", 4)) {
			alpha = true;
			if (pg->ctype == 3)
				for (uint32_t i = 0; i < len && i < 256; i++)
					pg->pal[i] = (pg->pal[i] & 0xFFFFFF) | (uint32_t)d[i] << 24;
			else if (pg->ctype == 0 && len >= 2)
				pg->trns_gray = d[0] << 8 | d[1];
			else if (pg->ctype == 2 && len >= 6) {
				pg->trns_r = d[0] << 8 | d[1];
				pg->trns_g = d[2] << 8 | d[3];
				pg->trns_b = d[4] << 8 | d[5];
			}
		} else if (!memcmp(t, "IDAT", 4)) {
			memcpy(z + zlen, d, len);
			zlen += len;
		} else if (!memcmp(t, "IEND", 4))
			break;
		o += len + 12;
	}
	if (pg->depth < 8 && pg->ctype == 0 && pg->trns_gray >= 0)
		pg->trns_gray &= (1 << pg->depth) - 1;
	if (pg->depth == 8) {
		if (pg->trns_gray >= 0) pg->trns_gray &= 0xFF;
		if (pg->trns_r >= 0) { pg->trns_r &= 0xFF; pg->trns_g &= 0xFF; pg->trns_b &= 0xFF; }
	}
	/* the raw size: every pass with a filter byte per row */
	static const int ax0[7] = { 0, 4, 0, 2, 0, 1, 0 }, ay0[7] = { 0, 0, 4, 0, 2, 0, 1 };
	static const int adx[7] = { 8, 8, 4, 4, 2, 2, 1 }, ady[7] = { 8, 8, 8, 4, 4, 2, 2 };
	const int bits = pg->depth * pg->channels;
	const int passes = interlace ? 7 : 1;
	size_t raw_size = 0;
	for (int p = 0; p < passes; p++) {
		const int pw = interlace ? (w - ax0[p] + adx[p] - 1) / adx[p] : w;
		const int ph = interlace ? (h - ay0[p] + ady[p] - 1) / ady[p] : h;
		if (pw > 0 && ph > 0)
			raw_size += (size_t)ph * (((size_t)pw * bits + 7) / 8 + 1);
	}
	uint8_t *raw = z ? heap_caps_malloc(raw_size, MALLOC_CAP_SPIRAM) : NULL;
	tinfl_decompressor *inf = raw ? heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM) : NULL;
	p4dos_surface_t *s = NULL;
	if (!inf)
		s_err = P4DOS_ENOMEM;
	else {
		tinfl_init(inf);
		size_t in_len = zlen, out_len = raw_size;
		const tinfl_status st = tinfl_decompress(inf, z, &in_len, raw, raw, &out_len,
		                                         TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
		if ((st == TINFL_STATUS_DONE || st == TINFL_STATUS_HAS_MORE_OUTPUT) && out_len == raw_size)
			s = gfx_surface_alloc(w, h, alpha ? P4DOS_PIX_ARGB8888 : P4DOS_PIX_RGB888, w, h);
		if (!s && st == TINFL_STATUS_DONE)
			s_err = P4DOS_ENOMEM;
	}
	if (s) {
		const int pix_bytes = bits >= 8 ? bits / 8 : 1;
		uint8_t *r = raw;
		for (int p = 0; p < passes && s; p++) {
			const int pw = interlace ? (w - ax0[p] + adx[p] - 1) / adx[p] : w;
			const int ph = interlace ? (h - ay0[p] + ady[p] - 1) / ady[p] : h;
			if (pw <= 0 || ph <= 0)
				continue;
			const int rowbytes = (pw * bits + 7) / 8;
			if (unfilter(r, rowbytes, ph, pix_bytes) < 0) {
				gfx_surface_release(s);
				s = NULL;
				break;
			}
			for (int y = 0; y < ph; y++) {
				const uint8_t *row = r + (size_t)y * (rowbytes + 1) + 1;
				const int oy = interlace ? ay0[p] + y * ady[p] : y;
				uint8_t *o = (uint8_t *)s->pixels + (size_t)oy * s->stride;
				for (int x = 0; x < pw; x++) {
					const int ox = interlace ? ax0[p] + x * adx[p] : x;
					const uint32_t c = png_pixel(pg, row, x);
					if (alpha)
						((uint32_t *)o)[ox] = c;
					else {
						o[ox * 3] = c;
						o[ox * 3 + 1] = c >> 8;
						o[ox * 3 + 2] = c >> 16;
					}
				}
			}
			r += (size_t)ph * (rowbytes + 1);
		}
	}
	heap_caps_free(inf);
	heap_caps_free(raw);
	heap_caps_free(z);
	heap_caps_free(pg);
	if (!s)
		return NULL;
	return convert(s, fmt);
}

/* ---------------- BMP ---------------- */

static inline uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static inline uint16_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }

static int mask_shift(uint32_t m) { int s = 0; if (!m) return 0; while (!(m & 1)) { m >>= 1; s++; } return s; }
static int mask_bits(uint32_t m) { int n = 0; while (m) { n += m & 1; m >>= 1; } return n; }

static inline uint32_t mask_get(uint32_t v, uint32_t m)
{
	if (!m)
		return 255;
	const int sh = mask_shift(m), n = mask_bits(m);
	const uint32_t x = (v & m) >> sh;
	return n >= 8 ? x >> (n - 8) : x * 255 / ((1u << n) - 1);
}

static p4dos_surface_t *bmp_decode(const uint8_t *d, uint32_t size, int fmt)
{
	s_err = P4DOS_EINVAL;
	if (size < 54)
		return NULL;
	const uint32_t off = le32(d + 10), dib = le32(d + 14);
	const int w = (int32_t)le32(d + 18);
	int h = (int32_t)le32(d + 22);
	const int bits = le16(d + 28), comp = le32(d + 30);
	const bool top_down = h < 0;
	if (top_down)
		h = -h;
	if (w <= 0 || h <= 0 || w > 8192 || h > 8192 || (comp != 0 && comp != 3) ||
	    (bits != 1 && bits != 4 && bits != 8 && bits != 16 && bits != 24 && bits != 32))
		return NULL;
	const uint32_t stride = ((uint32_t)w * bits + 31) / 32 * 4;
	if (off >= size || (uint64_t)off + (uint64_t)stride * h > size)
		return NULL;
	uint32_t rm = 0x7C00, gm = 0x03E0, bm = 0x001F, am = 0;
	if (bits == 32) { rm = 0xFF0000; gm = 0xFF00; bm = 0xFF; }
	if (comp == 3 && 14 + 40 + 12 <= size) {
		rm = le32(d + 54); gm = le32(d + 58); bm = le32(d + 62);
		if (dib >= 56)
			am = le32(d + 66);
	}
	uint32_t pal[256] = { 0 };
	if (bits <= 8) {
		uint32_t n = le32(d + 46);
		if (!n || n > 256)
			n = 1u << bits;
		const uint8_t *p = d + 14 + dib;
		for (uint32_t i = 0; i < n && p + 4 <= d + size; i++, p += 4)
			pal[i] = 0xFF000000u | p[2] << 16 | p[1] << 8 | p[0];
	}
	p4dos_surface_t *s = gfx_surface_alloc(w, h, am ? P4DOS_PIX_ARGB8888 : P4DOS_PIX_RGB888, w, h);
	if (!s) {
		s_err = P4DOS_ENOMEM;
		return NULL;
	}
	for (int y = 0; y < h; y++) {
		const uint8_t *row = d + off + (size_t)(top_down ? y : h - 1 - y) * stride;
		uint8_t *o = (uint8_t *)s->pixels + (size_t)y * s->stride;
		for (int x = 0; x < w; x++) {
			uint32_t c;
			switch (bits) {
			case 1: c = pal[(row[x >> 3] >> (7 - (x & 7))) & 1]; break;
			case 4: c = pal[(row[x >> 1] >> ((x & 1) ? 0 : 4)) & 15]; break;
			case 8: c = pal[row[x]]; break;
			case 16: {
				const uint32_t v = le16(row + x * 2);
				c = mask_get(v, am) << 24 | mask_get(v, rm) << 16 | mask_get(v, gm) << 8 | mask_get(v, bm);
				break;
			}
			case 24: c = 0xFF000000u | row[x * 3 + 2] << 16 | row[x * 3 + 1] << 8 | row[x * 3]; break;
			default: {
				const uint32_t v = le32(row + x * 4);
				c = mask_get(v, am) << 24 | mask_get(v, rm) << 16 | mask_get(v, gm) << 8 | mask_get(v, bm);
				break;
			}
			}
			if (am)
				((uint32_t *)o)[x] = c;
			else {
				o[x * 3] = c;
				o[x * 3 + 1] = c >> 8;
				o[x * 3 + 2] = c >> 16;
			}
		}
	}
	return convert(s, fmt);
}

static int bmp_save(const p4dos_surface_t *s, const char *path)
{
	const uint32_t stride = ((uint32_t)s->w * 3 + 3) & ~3u;
	const uint32_t data = stride * s->h;
	uint8_t hdr[54] = { 'B', 'M' };
	uint8_t *p = hdr;
	#define W32(o, v) do { p[o] = (v); p[o + 1] = (v) >> 8; p[o + 2] = (v) >> 16; p[o + 3] = (v) >> 24; } while (0)
	W32(2, 54 + data);
	W32(10, 54);
	W32(14, 40);
	W32(18, (uint32_t)s->w);
	W32(22, (uint32_t)s->h);
	p[26] = 1;
	p[28] = 24;
	W32(34, data);
	#undef W32
	uint8_t *row = heap_caps_malloc(stride, MALLOC_CAP_SPIRAM);
	if (!row)
		return -P4DOS_ENOMEM;
	const int fd = api_open(path, P4DOS_O_WRONLY | P4DOS_O_CREAT | P4DOS_O_TRUNC);
	if (fd < 0) {
		heap_caps_free(row);
		return fd;
	}
	int r = api_write(fd, hdr, 54) == 54 ? 0 : -P4DOS_ENOSPC;
	memset(row, 0, stride);
	for (int y = s->h - 1; y >= 0 && !r; y--) {
		for (int x = 0; x < s->w; x++) {
			uint32_t c = gfx_getpixel(s, x, y);
			if (s->format == P4DOS_PIX_I8)
				c = s->palette[c & 0xFF];
			row[x * 3] = c;
			row[x * 3 + 1] = c >> 8;
			row[x * 3 + 2] = c >> 16;
		}
		if (api_write(fd, row, stride) != (int32_t)stride)
			r = -P4DOS_ENOSPC;
	}
	api_close(fd);
	heap_caps_free(row);
	return r;
}

/* ---------------- the API ---------------- */

p4dos_surface_t *img_decode(const void *data, uint32_t size, int fmt, p4dos_surface_t *into)
{
	const uint8_t *d = data;
	if (!d || size < 8 || (fmt && !fmt_bpp(fmt))) {
		s_err = P4DOS_EINVAL;
		return NULL;
	}
	xSemaphoreTake(s_lock, portMAX_DELAY);
	p4dos_surface_t *s;
	s_err = 0;
	if (d[0] == 0xFF && d[1] == 0xD8)
		s = jpeg_decode(d, size, fmt, into);
	else if (!memcmp(d, "\x89PNG\r\n\x1a\n", 8))
		s = png_decode(d, size, fmt);
	else if (d[0] == 'B' && d[1] == 'M')
		s = bmp_decode(d, size, fmt);
	else {
		s_err = P4DOS_ENOEXEC;
		s = NULL;
	}
	if (s)
		gfx_wb(s->pixels, (size_t)s->stride * s->h);
	xSemaphoreGive(s_lock);
	return s;
}

p4dos_surface_t *img_load(const char *path, int fmt)
{
	uint8_t *data;
	uint32_t size;
	const int r = dosfs_read_file(path, &data, &size);
	if (r < 0) {
		s_err = -r;
		return NULL;
	}
	p4dos_surface_t *s = img_decode(data, size, fmt, NULL);
	heap_caps_free(data);
	return s;
}

static bool ends_with(const char *s, const char *ext)
{
	const size_t n = strlen(s), m = strlen(ext);
	if (n < m)
		return false;
	for (size_t i = 0; i < m; i++) {
		char c = s[n - m + i];
		if (c >= 'a' && c <= 'z')
			c -= 32;
		if (c != ext[i])
			return false;
	}
	return true;
}

int img_save(const p4dos_surface_t *s, const char *path, int quality)
{
	if (!gfx_valid(s) || !path)
		return -P4DOS_EINVAL;
	xSemaphoreTake(s_lock, portMAX_DELAY);
	int r;
	if (ends_with(path, ".BMP"))
		r = bmp_save(s, path);
	else if (ends_with(path, ".JPG") || ends_with(path, ".JPEG"))
		r = jpeg_save(s, path, quality);
	else
		r = -P4DOS_EINVAL;
	xSemaphoreGive(s_lock);
	return r;
}

int img_error(void)
{
	return s_err;
}

/* ---------------- PrtScr: the screen to C:\SCREEN\SHOTnnnn.JPG ---------------- */

static void shot_task(void *arg)
{
	(void)arg;
	for (;;) {
		ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
		p4dos_surface_t *s = gfx_surface_alloc(1280, 720, P4DOS_PIX_RGB888, 1280, 720);
		if (!s)
			continue;
		if (!gfx_snapshot(s->pixels)) {
			gfx_surface_release(s);
			continue;
		}
		char dir[16], path[40];
		snprintf(dir, sizeof(dir), "%c:\\SCREEN", disk_present('C') ? 'C' : 'D');
		api_mkdir(dir);
		int n = 1;
		p4dos_stat_t st = { .size = sizeof(st) };
		for (; n < 10000; n++) {
			snprintf(path, sizeof(path), "%s\\SHOT%04d.JPG", dir, n);
			if (api_stat(path, &st) < 0)
				break;
		}
		const int r = img_save(s, path, 92);
		gfx_surface_release(s);
		if (r == 0) {
			ESP_LOGI(TAG, "screen saved to %s", path);
			snd_tone(1500, 60, 40);
		} else
			ESP_LOGW(TAG, "screenshot: %s", dosfs_strerror(-r));
	}
}

void img_screenshot(void)
{
	if (s_shot_task)
		xTaskNotifyGive(s_shot_task);
}

void img_init(void)
{
	s_lock = xSemaphoreCreateMutex();
	xTaskCreatePinnedToCore(shot_task, "screenshot", 4096, NULL, 3, &s_shot_task, 0);
}
