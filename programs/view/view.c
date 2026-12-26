/*
 * VIEW.ELF - picture viewer: JPEG (hardware decoder), PNG, BMP, fitted to the screen with the
 * PPA.
 *
 *   VIEW file|pattern ...      e.g. VIEW C:\PHOTOS\*.JPG
 *
 * Keys: Space / Right / PgDn next, Backspace / Left / PgUp previous, Home first,
 *       I hides or shows the name line, Esc ends.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "p4dos.h"

static const p4dos_api_t *api;
static char **files;
static int nfiles, cap;

static void add(const char *path)
{
	if (nfiles == cap) {
		cap = cap ? cap * 2 : 64;
		files = realloc(files, cap * sizeof(char *));
	}
	files[nfiles++] = strdup(path);
}

static int match(const char *p, const char *s)
{
	for (; *p; p++, s++) {
		if (*p == '*') {
			for (p++; ; s++) {
				if (match(p, s))
					return 1;
				if (!*s)
					return 0;
			}
		}
		if (!*s || (*p != '?' && toupper((unsigned char)*p) != toupper((unsigned char)*s)))
			return 0;
	}
	return !*s;
}

static int is_picture(const char *n)
{
	const char *e = strrchr(n, '.');
	return e && (!strcasecmp(e, ".JPG") || !strcasecmp(e, ".JPEG") || !strcasecmp(e, ".PNG") || !strcasecmp(e, ".BMP"));
}

/* a name with * or ?: the matching pictures in its directory, sorted */
static void expand(const char *arg)
{
	if (!strpbrk(arg, "*?")) {
		add(arg);
		return;
	}
	char dir[260];
	strncpy(dir, arg, sizeof(dir) - 1);
	dir[sizeof(dir) - 1] = 0;
	char *slash = strrchr(dir, '\\');
	if (!slash)
		slash = strrchr(dir, '/');
	if (!slash)
		slash = strchr(dir, ':');
	char pattern[260];
	strcpy(pattern, slash ? arg + (slash - dir) + 1 : arg);
	if (slash)
		slash[1] = 0;
	else
		strcpy(dir, ".");
	const int first = nfiles;
	const int dh = api->d_open(dir);
	if (dh < 0)
		return;
	p4dos_dirent_t e = { .size = sizeof(e) };
	while (api->d_read(dh, &e) == 1) {
		if ((e.attr & P4DOS_ATTR_DIR) || !match(pattern, e.name) || !is_picture(e.name))
			continue;
		char path[520];
		snprintf(path, sizeof(path), "%s%s", strcmp(dir, ".") ? dir : "", e.name);
		add(path);
	}
	api->d_close(dh);
	for (int i = first; i < nfiles; i++)
		for (int j = i + 1; j < nfiles; j++)
			if (strcasecmp(files[i], files[j]) > 0) {
				char *t = files[i];
				files[i] = files[j];
				files[j] = t;
			}
}

static void show(p4dos_surface_t *scr, int i, int info)
{
	api->gfx_fill(scr, 0, 0, scr->w, scr->h, P4DOS_RGB(0, 0, 0));
	char line[400];
	const uint32_t t = api->time_ms();
	p4dos_surface_t *pic = api->img_load(files[i], P4DOS_PIX_RGB565);
	if (!pic) {
		snprintf(line, sizeof(line), "%s: %s", files[i], api->strerror(api->img_error()));
		api->gfx_text(scr, 20, 20, line, P4DOS_RGB(255, 80, 80), 0, P4DOS_FONT_8x16);
	} else {
		const uint32_t ms = api->time_ms() - t;
		/* fitted, keeping the proportions; small pictures are not enlarged past 4 times */
		float s = (float)scr->w / pic->w;
		if ((float)scr->h / pic->h < s)
			s = (float)scr->h / pic->h;
		if (s > 4)
			s = 4;
		int dw = (int)(pic->w * s), dh = (int)(pic->h * s);
		if (dw < 1) dw = 1;
		if (dh < 1) dh = 1;
		if (api->gfx_stretch(scr, (scr->w - dw) / 2, (scr->h - dh) / 2, dw, dh, pic, 0, 0, pic->w, pic->h, 0) < 0)
			api->gfx_text(scr, 20, 20, "too large to scale", P4DOS_RGB(255, 80, 80), 0, P4DOS_FONT_8x16);
		snprintf(line, sizeof(line), " %d/%d  %s  %ldx%ld  (%lu ms) ", i + 1, nfiles, files[i], (long)pic->w,
		         (long)pic->h, (unsigned long)ms);
		api->gfx_free(pic);
	}
	if (info)
		api->gfx_text(scr, 0, scr->h - 16, line, P4DOS_RGB(255, 255, 255), P4DOS_RGB(0, 0, 96),
		              P4DOS_FONT_8x16 | P4DOS_TEXT_BG);
	api->gfx_present();
}

int main(int argc, char **argv)
{
	api = p4dos_api;
	if (api->version < 3) {
		printf("VIEW needs BIOS API 3\n");
		return 1;
	}
	for (int i = 1; i < argc; i++)
		expand(argv[i]);
	if (!nfiles) {
		printf("usage: VIEW file|pattern ...   (JPEG, PNG, BMP)\n");
		return 1;
	}
	p4dos_surface_t *scr = api->gfx_open(1280, 720, P4DOS_PIX_RGB888, 0);
	if (!scr) {
		printf("graphics mode not available\n");
		return 1;
	}
	int i = 0, info = 1;
	for (;;) {
		show(scr, i, info);
		const int k = api->con_getkey();
		if (k == P4DOS_KEY_ESC || k == 'q' || k == 'Q')
			break;
		if (k == ' ' || k == P4DOS_KEY_RIGHT || k == P4DOS_KEY_PGDN || k == P4DOS_KEY_ENTER)
			i = (i + 1) % nfiles;
		else if (k == P4DOS_KEY_BACKSPACE || k == P4DOS_KEY_LEFT || k == P4DOS_KEY_PGUP)
			i = (i + nfiles - 1) % nfiles;
		else if (k == P4DOS_KEY_HOME)
			i = 0;
		else if (k == 'i' || k == 'I')
			info = !info;
	}
	api->gfx_close();
	return 0;
}
