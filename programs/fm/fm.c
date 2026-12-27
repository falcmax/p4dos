/*
 * FM.ELF - P4 Commander: two-panel file manager for P4-DOS.
 *
 *   FM [left-dir [right-dir]]
 *
 * Panels: arrows, PgUp/PgDn, Home/End, Enter (into a folder, runs .ELF/.BAT, shows pictures,
 * plays music, views other files), Backspace or Ctrl+PgUp parent folder, Tab other panel,
 * Ins or Shift+arrows select, + / - / * select by mask / unselect / invert, Alt+letter jump
 * to a name, Ctrl+R read again, Ctrl+U swap the panels.
 * F1 help, F2 or Alt+F1/Alt+F2 drive, F3 view, F4 edit (EDIT.ELF; IDE.ELF for C and .PRJ), Shift+F4 edit a new file,
 * F5 copy, F6 move/rename, F7 make folder, F8 delete, F9 sort (or Ctrl+F3 name, Ctrl+F4
 * extension, Ctrl+F5 date, Ctrl+F6 size), F10 quit.
 * Command line: what you type runs in the panel's folder through the shell (KERNEL /C);
 * Ctrl+Enter puts the file name there, Ctrl+F the full path, Ctrl+E / Ctrl+X go through the
 * previous commands, Esc clears it. CD and X: change the panel's folder.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>
#include "p4dos.h"

P4DOS_PROGRAM(64 * 1024, 0);

#define API p4dos_api
#define PATHMAX 260
#define CANCEL (-1000)

/* ---------------- screen: a back buffer flushed to the console where it changed ---------------- */

static int cols, rows;
static uint8_t *scr_c, *scr_a;     /* the frame being built */
static uint8_t *shadow;            /* what is on the console: char, attr */
static int cur_x = -1, cur_y = -1; /* cursor to show after the flush (-1 hidden) */

static uint8_t A_PANEL, A_BORDER, A_FILE, A_DIR, A_HIDDEN, A_EXEC, A_SEL, A_CUR, A_CURSEL, A_TITLE,
	A_TITLE_ACT, A_HEAD, A_CMD, A_KEYNUM, A_KEYTXT, A_DLG, A_DLG_IN, A_ERR, A_ERR_IN, A_BAR;

static void cell(int x, int y, unsigned char c, uint8_t a)
{
	if (x < 0 || y < 0 || x >= cols || y >= rows)
		return;
	scr_c[y * cols + x] = c;
	scr_a[y * cols + x] = a;
}

static unsigned char shown(unsigned char c)
{
	return (c == 0 || c == 7 || c == 8 || c == 9 || c == 10 || c == 13 || c == 27) ? '.' : c;
}

/* text clipped to w cells (padded with spaces when pad) */
static int text(int x, int y, const char *s, uint8_t a, int w, int pad)
{
	int i = 0;
	for (; s[i] && i < w; i++)
		cell(x + i, y, shown((unsigned char)s[i]), a);
	if (pad)
		for (int k = i; k < w; k++)
			cell(x + k, y, ' ', a);
	return i;
}

static void fill(int x, int y, int w, int h, unsigned char c, uint8_t a)
{
	for (int j = 0; j < h; j++)
		for (int i = 0; i < w; i++)
			cell(x + i, y + j, c, a);
}

static void hline(int x, int y, int w, unsigned char l, unsigned char m, unsigned char r, uint8_t a)
{
	cell(x, y, l, a);
	for (int i = 1; i < w - 1; i++)
		cell(x + i, y, m, a);
	cell(x + w - 1, y, r, a);
}

/* double frame */
static void frame(int x, int y, int w, int h, uint8_t a)
{
	hline(x, y, w, 0xC9, 0xCD, 0xBB, a);
	for (int j = 1; j < h - 1; j++) {
		cell(x, y + j, 0xBA, a);
		cell(x + w - 1, y + j, 0xBA, a);
	}
	hline(x, y + h - 1, w, 0xC8, 0xCD, 0xBC, a);
}

static void flush(void)
{
	for (int y = 0; y < rows; y++) {
		/* the last cell of the screen is left alone: writing it could scroll */
		const int n = y == rows - 1 ? cols - 1 : cols;
		const uint8_t *c = scr_c + y * cols, *a = scr_a + y * cols;
		uint8_t *sh = shadow + (size_t)y * cols * 2;
		int x = 0;
		while (x < n) {
			if (sh[x * 2] == c[x] && sh[x * 2 + 1] == a[x]) {
				x++;
				continue;
			}
			int e = x;
			while (e < n && a[e] == a[x] && (sh[e * 2] != c[e] || sh[e * 2 + 1] != a[e]))
				e++;
			API->con_gotoxy(x, y);
			API->con_setattr(a[x]);
			API->con_write((const char *)c + x, e - x);
			for (int k = x; k < e; k++) {
				sh[k * 2] = c[k];
				sh[k * 2 + 1] = a[k];
			}
			x = e;
		}
	}
	if (cur_x >= 0) {
		API->con_gotoxy(cur_x, cur_y);
		API->con_cursor(1);
	} else {
		API->con_cursor(0);
	}
}

static void forget_screen(void)
{
	memset(shadow, 0xFF, (size_t)cols * rows * 2);
}

/* ---------------- panels ---------------- */

typedef struct {
	char *name;
	uint32_t attr;
	uint64_t size;
	int64_t mtime;
	uint8_t sel;
} ent_t;

enum { SORT_NAME, SORT_EXT, SORT_DATE, SORT_SIZE, SORT_COUNT };
static const char *s_sort_name[] = { "Name", "Ext", "Date", "Size" };

typedef struct {
	char path[PATHMAX];
	ent_t *e;
	int n, cap;
	int cur, top;
	int sort;
	int nsel;
	uint64_t selbytes;
	uint64_t free_bytes;
	int x, w;
} panel_t;

static panel_t P[2];
static int act;                    /* the active panel */
static int ph;                     /* panel height in rows */
static char cmd[256];
static int cmdlen;
static char hist[16][256];
static int nhist, hpos;
static char comspec[PATHMAX];

static int is_root(const char *p)
{
	return strlen(p) == 3 && p[1] == ':' && p[2] == '\\';
}

static void join(char *out, size_t max, const char *dir, const char *name)
{
	const size_t l = strlen(dir);
	snprintf(out, max, "%s%s%s", dir, (l && dir[l - 1] == '\\') ? "" : "\\", name);
}

static const char *ext_of(const char *n)
{
	const char *d = strrchr(n, '.');
	return (d && d != n) ? d + 1 : "";
}

static int has_ext(const char *n, const char *list)
{
	/* list like "JPG PNG BMP" */
	const char *e = ext_of(n);
	if (!*e)
		return 0;
	const size_t el = strlen(e);
	for (const char *p = list; *p;) {
		while (*p == ' ')
			p++;
		const char *q = p;
		while (*q && *q != ' ')
			q++;
		if ((size_t)(q - p) == el && !strncasecmp(p, e, el))
			return 1;
		p = q;
	}
	return 0;
}

static int is_up(const ent_t *e)
{
	return !strcmp(e->name, "..");
}

static int cmp_sort;
static int ent_cmp(const void *a, const void *b)
{
	const ent_t *x = a, *y = b;
	if (is_up(x)) return -1;
	if (is_up(y)) return 1;
	const int dx = !!(x->attr & P4DOS_ATTR_DIR), dy = !!(y->attr & P4DOS_ATTR_DIR);
	if (dx != dy)
		return dy - dx;
	int r = 0;
	switch (cmp_sort) {
	case SORT_EXT:
		r = strcasecmp(ext_of(x->name), ext_of(y->name));
		break;
	case SORT_DATE:
		r = x->mtime < y->mtime ? 1 : x->mtime > y->mtime ? -1 : 0;   /* newest first */
		break;
	case SORT_SIZE:
		r = x->size < y->size ? 1 : x->size > y->size ? -1 : 0;       /* largest first */
		break;
	}
	return r ? r : strcasecmp(x->name, y->name);
}

static void panel_free(panel_t *p)
{
	for (int i = 0; i < p->n; i++)
		free(p->e[i].name);
	p->n = 0;
}

static int panel_add(panel_t *p, const char *name, uint32_t attr, uint64_t size, int64_t mtime)
{
	if (p->n == p->cap) {
		const int cap = p->cap ? p->cap * 2 : 128;
		ent_t *e = realloc(p->e, cap * sizeof(ent_t));
		if (!e)
			return 0;
		p->e = e;
		p->cap = cap;
	}
	ent_t *e = &p->e[p->n];
	e->name = strdup(name);
	if (!e->name)
		return 0;
	e->attr = attr;
	e->size = size;
	e->mtime = mtime;
	e->sel = 0;
	p->n++;
	return 1;
}

static void panel_count(panel_t *p)
{
	p->nsel = 0;
	p->selbytes = 0;
	for (int i = 0; i < p->n; i++)
		if (p->e[i].sel) {
			p->nsel++;
			p->selbytes += p->e[i].size;
		}
}

static void panel_sort(panel_t *p)
{
	char keep[PATHMAX] = "";
	if (p->cur < p->n)
		snprintf(keep, sizeof(keep), "%s", p->e[p->cur].name);
	cmp_sort = p->sort;
	qsort(p->e, p->n, sizeof(ent_t), ent_cmp);
	for (int i = 0; i < p->n; i++)
		if (!strcmp(p->e[i].name, keep))
			p->cur = i;
}

/* read the folder; the cursor goes to `focus` if given, else stays on the same name */
static int panel_read(panel_t *p, const char *focus)
{
	char keep[PATHMAX] = "";
	if (focus)
		snprintf(keep, sizeof(keep), "%s", focus);
	else if (p->cur < p->n)
		snprintf(keep, sizeof(keep), "%s", p->e[p->cur].name);
	/* keep the selection when reading the same folder again */
	char **sel = NULL;
	int nsel = 0;
	if (!focus && p->nsel) {
		sel = malloc(p->nsel * sizeof(char *));
		for (int i = 0; sel && i < p->n; i++)
			if (p->e[i].sel)
				sel[nsel++] = strdup(p->e[i].name);
	}
	panel_free(p);

	const int dh = API->d_open(p->path);
	if (dh < 0) {
		for (int i = 0; i < nsel; i++)
			free(sel[i]);
		free(sel);
		return dh;
	}
	if (!is_root(p->path))
		panel_add(p, "..", P4DOS_ATTR_DIR, 0, 0);
	p4dos_dirent_t d = { .size = sizeof(d) };
	while (API->d_read(dh, &d) == 1) {
		if (!strcmp(d.name, ".") || !strcmp(d.name, ".."))
			continue;
		if (!panel_add(p, d.name, d.attr, d.file_size, d.mtime))
			break;
	}
	API->d_close(dh);
	for (int i = 0; i < nsel; i++) {
		for (int k = 0; k < p->n; k++)
			if (!strcmp(p->e[k].name, sel[i]))
				p->e[k].sel = 1;
		free(sel[i]);
	}
	free(sel);
	cmp_sort = p->sort;
	qsort(p->e, p->n, sizeof(ent_t), ent_cmp);
	p->cur = 0;
	for (int i = 0; i < p->n; i++)
		if (!strcasecmp(p->e[i].name, keep))
			p->cur = i;
	panel_count(p);
	p4dos_drive_info_t di = { .size = sizeof(di) };
	p->free_bytes = API->drv_info(p->path[0], &di) == 0 ? di.free_bytes : 0;
	return 0;
}

static int panel_cd(panel_t *p, const char *path, const char *focus)
{
	char full[PATHMAX], old[PATHMAX];
	if (API->path_full(path, full, sizeof(full)) < 0)
		return -P4DOS_EINVAL;
	snprintf(old, sizeof(old), "%s", p->path);
	snprintf(p->path, sizeof(p->path), "%s", full);
	const int r = panel_read(p, focus ? focus : "");
	if (r < 0) {
		snprintf(p->path, sizeof(p->path), "%s", old);
		panel_read(p, NULL);
	}
	return r;
}

static void panel_up(panel_t *p)
{
	if (is_root(p->path))
		return;
	char from[PATHMAX], parent[PATHMAX];
	const char *b = strrchr(p->path, '\\');
	snprintf(from, sizeof(from), "%s", b + 1);
	snprintf(parent, sizeof(parent), "%s", p->path);
	char *s = strrchr(parent, '\\');
	if (s == parent + 2)
		s[1] = 0;      /* "C:\" */
	else
		*s = 0;
	panel_cd(p, parent, from);
}

static ent_t *cur_ent(panel_t *p)
{
	return p->cur < p->n ? &p->e[p->cur] : NULL;
}

/* ---------------- drawing ---------------- */

/* the C library of the SDK prints no 64-bit integers */
static char *u64s(char *b, uint64_t v)
{
	char t[24];
	int n = 0;
	do {
		t[n++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	for (int i = 0; i < n; i++)
		b[i] = t[n - 1 - i];
	b[n] = 0;
	return b;
}

static void fmt_size(char *b, size_t m, uint64_t s)
{
	char t[24];
	if (s < 10000000ull)
		snprintf(b, m, "%s", u64s(t, s));
	else if (s < 10000000000ull)
		snprintf(b, m, "%sK", u64s(t, s >> 10));
	else
		snprintf(b, m, "%sM", u64s(t, s >> 20));
}

static void fmt_big(char *b, size_t m, uint64_t s)
{
	/* 1,234,567 */
	char t[32];
	u64s(t, s);
	const int l = strlen(t);
	int o = 0;
	for (int i = 0; i < l && o < (int)m - 2; i++) {
		if (i && (l - i) % 3 == 0)
			b[o++] = ',';
		b[o++] = t[i];
	}
	b[o] = 0;
}

static void fmt_date(char *b, size_t m, int64_t t, int with_time)
{
	time_t tt = (time_t)t;
	struct tm tm;
	gmtime_r(&tt, &tm);   /* mtime is already local time */
	if (with_time)
		snprintf(b, m, "%02d-%02d-%02d %02d:%02d", tm.tm_mday, tm.tm_mon + 1, tm.tm_year % 100,
		         tm.tm_hour, tm.tm_min);
	else
		snprintf(b, m, "%02d-%02d-%02d", tm.tm_mday, tm.tm_mon + 1, tm.tm_year % 100);
}

static uint8_t ent_attr(const ent_t *e)
{
	if (e->sel)
		return A_SEL;
	if (e->attr & (P4DOS_ATTR_HIDDEN | P4DOS_ATTR_SYSTEM))
		return A_HIDDEN;
	if (e->attr & P4DOS_ATTR_DIR)
		return A_DIR;
	if (has_ext(e->name, "ELF BAT"))
		return A_EXEC;
	return A_FILE;
}

static int list_rows(void)
{
	return ph - 5;   /* top border, header, ..., separator, info, bottom border */
}

static void draw_panel(int i)
{
	panel_t *p = &P[i];
	const int x = p->x, w = p->w, iw = w - 2;
	const int lr = list_rows();
	const int with_time = iw >= 56;
	const int dw = with_time ? 14 : 8, sw = 10;
	int nw = iw - dw - sw - 2;
	if (nw < 8)
		nw = 8;

	/* keep the cursor in view */
	if (p->cur >= p->n)
		p->cur = p->n ? p->n - 1 : 0;
	if (p->cur < p->top)
		p->top = p->cur;
	if (p->cur >= p->top + lr)
		p->top = p->cur - lr + 1;
	if (p->top < 0)
		p->top = 0;

	fill(x, 0, w, ph, ' ', A_PANEL);
	frame(x, 0, w, ph, A_BORDER);
	/* the column lines */
	const int c1 = x + 1 + nw, c2 = c1 + 1 + sw;
	for (int y = 1; y < ph - 3; y++) {
		cell(c1, y, 0xB3, A_BORDER);
		cell(c2, y, 0xB3, A_BORDER);
	}
	cell(c1, 0, 0xD1, A_BORDER);
	cell(c2, 0, 0xD1, A_BORDER);
	hline(x, ph - 3, w, 0xC7, 0xC4, 0xB6, A_BORDER);
	cell(c1, ph - 3, 0xC1, A_BORDER);
	cell(c2, ph - 3, 0xC1, A_BORDER);

	/* the folder in the top border */
	char t[PATHMAX + 4];
	snprintf(t, sizeof(t), " %s ", p->path);
	int tl = strlen(t);
	const char *ts = t;
	if (tl > iw - 2) {
		ts = t + (tl - (iw - 2));
		tl = iw - 2;
	}
	text(x + (w - tl) / 2, 0, ts, i == act ? A_TITLE_ACT : A_TITLE, tl, 0);

	text(x + 1 + (nw - 4) / 2, 1, "Name", A_HEAD, 4, 0);
	text(c1 + 1 + (sw - 4) / 2, 1, "Size", A_HEAD, 4, 0);
	text(c2 + 1 + (dw - 4) / 2, 1, "Date", A_HEAD, 4, 0);
	/* sort mode in the top-left corner */
	char sm[2] = { s_sort_name[p->sort][0], 0 };
	text(x + 1, 0, sm, A_BORDER, 1, 0);

	for (int r = 0; r < lr; r++) {
		const int k = p->top + r;
		const int y = 2 + r;
		if (k >= p->n)
			continue;
		const ent_t *e = &p->e[k];
		uint8_t a = ent_attr(e);
		const int on = i == act && k == p->cur;
		if (on)
			a = e->sel ? A_CURSEL : A_CUR;
		char sz[24], dt[32];
		if (is_up(e))
			snprintf(sz, sizeof(sz), "%*s", sw, "UP--DIR");
		else if (e->attr & P4DOS_ATTR_DIR)
			snprintf(sz, sizeof(sz), "%*s", sw, "SUB-DIR");
		else {
			char s[16];
			fmt_size(s, sizeof(s), e->size);
			snprintf(sz, sizeof(sz), "%*s", sw, s);
		}
		if (is_up(e))
			dt[0] = 0;
		else
			fmt_date(dt, sizeof(dt), e->mtime, with_time);
		char nm[PATHMAX + 2];
		snprintf(nm, sizeof(nm), "%s", e->name);
		const int nl = strlen(nm);
		if (nl > nw) {   /* long names: the end marked with } as in Norton Commander */
			nm[nw - 1] = '}';
			nm[nw] = 0;
		}
		text(x + 1, y, nm, a, nw, 1);
		cell(c1, y, 0xB3, on ? a : A_BORDER);
		text(c1 + 1, y, sz, a, sw, 1);
		cell(c2, y, 0xB3, on ? a : A_BORDER);
		text(c2 + 1, y, dt, a, dw, 1);
	}

	/* info line: the file under the cursor */
	const ent_t *e = cur_ent(p);
	if (e) {
		char info[PATHMAX + 64], sz[32], dt[32];
		if (e->attr & P4DOS_ATTR_DIR)
			snprintf(sz, sizeof(sz), "%s", is_up(e) ? "Up" : "Folder");
		else
			fmt_big(sz, sizeof(sz), e->size);
		if (is_up(e))
			dt[0] = 0;
		else
			fmt_date(dt, sizeof(dt), e->mtime, 1);
		char at[5] = "----";
		if (e->attr & P4DOS_ATTR_RDONLY) at[0] = 'R';
		if (e->attr & P4DOS_ATTR_HIDDEN) at[1] = 'H';
		if (e->attr & P4DOS_ATTR_SYSTEM) at[2] = 'S';
		if (e->attr & P4DOS_ATTR_ARCHIVE) at[3] = 'A';
		const int right = strlen(sz) + strlen(dt) + 8;
		int nmw = iw - right;
		if (nmw < 4)
			nmw = 4;
		snprintf(info, sizeof(info), "%-*.*s %s %s %s", nmw, nmw, e->name, sz, dt, at);
		text(x + 1, ph - 2, info, A_PANEL, iw, 1);
	}
	/* bottom border: selection or free space */
	char b[96], n1[32];
	if (p->nsel) {
		fmt_big(n1, sizeof(n1), p->selbytes);
		snprintf(b, sizeof(b), " %s bytes in %d selected ", n1, p->nsel);
		text(x + (w - (int)strlen(b)) / 2, ph - 1, b, A_SEL, iw, 0);
	} else {
		fmt_big(n1, sizeof(n1), p->free_bytes);
		snprintf(b, sizeof(b), " %s bytes free ", n1);
		text(x + (w - (int)strlen(b)) / 2, ph - 1, b, A_BORDER, iw, 0);
	}
}

static void draw_bottom(void)
{
	/* command line */
	char pr[PATHMAX + 2];
	snprintf(pr, sizeof(pr), "%s>", P[act].path);
	fill(0, rows - 2, cols, 1, ' ', A_CMD);
	int pl = strlen(pr);
	if (pl > cols / 2) {
		text(0, rows - 2, pr + pl - cols / 2, A_CMD, cols / 2, 0);
		pl = cols / 2;
	} else {
		text(0, rows - 2, pr, A_CMD, pl, 0);
	}
	const int room = cols - pl - 1;
	const char *c = cmd;
	if (cmdlen > room)
		c = cmd + cmdlen - room;
	text(pl, rows - 2, c, A_CMD, room, 0);
	cur_x = pl + (cmdlen > room ? room : cmdlen);
	cur_y = rows - 2;

	/* key bar */
	static const char *k[] = { "Help", "Drive", "View", "Edit", "Copy", "RenMov", "MkFold", "Delete",
	                           "Sort", "Quit" };
	fill(0, rows - 1, cols, 1, ' ', A_KEYTXT);
	const int slot = cols / 10;
	for (int i = 0; i < 10; i++) {
		const int x = i * slot;
		char n[4];
		snprintf(n, sizeof(n), "%d", i + 1);
		const int nl = strlen(n);
		fill(x, rows - 1, slot, 1, ' ', A_KEYTXT);
		text(x, rows - 1, n, A_KEYNUM, nl, 0);
		text(x + nl, rows - 1, k[i], A_KEYTXT, slot - nl - 1, 0);
		if (slot > nl + 1)
			cell(x + slot - 1, rows - 1, ' ', A_KEYNUM);
	}
}

static void draw(void)
{
	draw_panel(0);
	draw_panel(1);
	draw_bottom();
}

/* ---------------- dialogs (drawn over the panels) ---------------- */

typedef struct {
	int x, y, w, h;
	uint8_t a;
} box_t;

static box_t box_open(int w, int h, const char *title, uint8_t a)
{
	if (w > cols - 2)
		w = cols - 2;
	box_t b = { (cols - w) / 2, (rows - 2 - h) / 2, w, h, a };
	if (b.y < 0)
		b.y = 0;
	fill(b.x, b.y, w, h, ' ', a);
	frame(b.x + 1, b.y, w - 2, h, a);
	if (title && *title) {
		char t[100];
		snprintf(t, sizeof(t), " %s ", title);
		const int tl = strlen(t);
		text(b.x + (w - tl) / 2, b.y, t, a, tl, 0);
	}
	return b;
}

/* a line of text in a box, centred when centre */
static void box_line(const box_t *b, int row, const char *s, int centre)
{
	const int iw = b->w - 6;
	int l = strlen(s);
	const char *p = s;
	if (l > iw) {
		p = s + l - iw;   /* long paths: the end counts more */
		l = iw;
	}
	text(b->x + 3 + (centre ? (iw - l) / 2 : 0), b->y + row, p, b->a, l, 0);
}

/* mouse (API 7): the event of the last P4DOS_KEY_MOUSE wait_key gave */
static p4dos_mouse_t fm_mev;

/* a key; P4DOS_KEY_MOUSE only for a button press or the wheel (fm_mev) */
static int wait_key(void)
{
	for (;;) {
		const int k = API->con_getkey();
		if (k != P4DOS_KEY_MOUSE)
			return k;
		fm_mev.size = sizeof(fm_mev);
		API->mouse_event(&fm_mev);
		if (fm_mev.type == P4DOS_MOUSE_EV_DOWN || fm_mev.type == P4DOS_MOUSE_EV_WHEEL)
			return k;
	}
}

/* message lines separated by \n; keys: allowed answers (upper case), "" = any key.
 * Returns the key (upper case), 0 for Esc. */
static int dialog(const char *title, const char *msg, const char *keys, int error)
{
	char buf[1024];
	snprintf(buf, sizeof(buf), "%s", msg);
	const char *lines[16];
	int n = 0, w = (int)strlen(title) + 8;
	for (char *s = strtok(buf, "\n"); s && n < 16; s = strtok(NULL, "\n")) {
		lines[n++] = s;
		if ((int)strlen(s) + 8 > w)
			w = strlen(s) + 8;
	}
	if (w < 30)
		w = 30;
	draw();
	const box_t b = box_open(w, n + 2, title, error ? A_ERR : A_DLG);
	for (int i = 0; i < n; i++)
		box_line(&b, 1 + i, lines[i], 1);
	cur_x = -1;
	flush();
	for (;;) {
		const int k = wait_key();
		if (k == P4DOS_KEY_ESC)
			return 0;
		if (!*keys)
			return k;
		if (k == P4DOS_KEY_ENTER && keys[0])
			return (unsigned char)keys[0];   /* Enter: the first answer */
		const int u = toupper(k);
		if (u > 0 && u < 0x100 && strchr(keys, u))
			return u;
	}
}

static void error_box(const char *what, const char *name, int err)
{
	char m[600];
	snprintf(m, sizeof(m), "%s\n%s\n%s", what, name, API->strerror(err < 0 ? -err : err));
	dialog("Error", m, "", 1);
}

/* one line of input in a box; returns the length or -1 for Esc */
static int input_box(const char *title, const char *prompt, char *buf, int max)
{
	int len = strlen(buf), pos = len, first = 1;
	for (;;) {
		draw();
		int w = cols * 2 / 3;
		if (w < 40)
			w = cols - 2;
		const box_t b = box_open(w, 4, title, A_DLG);
		box_line(&b, 1, prompt, 0);
		const int fw = b.w - 6;
		int off = pos > fw - 1 ? pos - (fw - 1) : 0;
		fill(b.x + 3, b.y + 2, fw, 1, ' ', A_DLG_IN);
		text(b.x + 3, b.y + 2, buf + off, A_DLG_IN, fw, 0);
		cur_x = b.x + 3 + pos - off;
		cur_y = b.y + 2;
		flush();
		const int k = wait_key();
		if (k == P4DOS_KEY_ENTER)
			return len;
		if (k == P4DOS_KEY_ESC)
			return -1;
		if (k == P4DOS_KEY_LEFT) { if (pos) pos--; }
		else if (k == P4DOS_KEY_RIGHT) { if (pos < len) pos++; }
		else if (k == P4DOS_KEY_HOME) pos = 0;
		else if (k == P4DOS_KEY_END) pos = len;
		else if (k == P4DOS_KEY_BACKSPACE) {
			if (pos) {
				memmove(buf + pos - 1, buf + pos, len - pos + 1);
				pos--, len--;
			}
		} else if (k == P4DOS_KEY_DEL) {
			if (pos < len) {
				memmove(buf + pos, buf + pos + 1, len - pos);
				len--;
			}
		} else if (k == 25) {   /* Ctrl+Y */
			len = pos = 0;
			buf[0] = 0;
		} else if (k >= 0x20 && k <= 0xFF && k != 0x7F) {
			if (first) {   /* typing at once replaces the proposal */
				len = pos = 0;
				buf[0] = 0;
			}
			if (len < max - 1) {
				memmove(buf + pos + 1, buf + pos, len - pos + 1);
				buf[pos++] = (char)k;
				len++;
			}
		}
		first = 0;
	}
}

/* ---------------- running programs and commands ---------------- */

static void enter_dir_of(panel_t *p)
{
	API->drv_set(p->path[0]);
	API->dir_set(p->path);
}

static void restore_screen(void)
{
	API->con_setattr(A_PANEL);
	API->con_clear();
	forget_screen();
	panel_read(&P[0], NULL);
	panel_read(&P[1], NULL);
}

/* runs a command line through the shell; pause: wait for a key before the panels come back */
static int run_line(const char *line, int pause)
{
	enter_dir_of(&P[act]);
	API->con_setattr(P4DOS_ATTR(P4DOS_LIGHTGRAY, P4DOS_BLACK));
	API->con_clear();
	API->con_cursor(1);
	if (pause) {
		printf("%s>%s\n", P[act].path, line);
		fflush(stdout);
	}
	char l[300];
	snprintf(l, sizeof(l), "%s", line);
	char *av[] = { comspec, "/C", l, NULL };
	const int r = API->exec(comspec, 3, av);
	fflush(stdout);
	if (pause) {
		API->con_setattr(P4DOS_ATTR(P4DOS_YELLOW, P4DOS_BLACK));
		if (r < 0)
			printf("\n%s: %s", comspec, API->strerror(-r));
		printf("\nPress any key to return to P4 Commander...");
		fflush(stdout);
		API->con_cursor(0);
		wait_key();
	}
	restore_screen();
	return r;
}

static void quote_name(char *out, size_t m, const char *name)
{
	if (strchr(name, ' '))
		snprintf(out, m, "\"%s\"", name);
	else
		snprintf(out, m, "%s", name);
}

static void hist_add(const char *line)
{
	if (nhist && !strcmp(hist[nhist - 1], line)) {
		hpos = nhist;
		return;
	}
	if (nhist == 16) {
		memmove(hist[0], hist[1], sizeof(hist[0]) * 15);
		nhist--;
	}
	snprintf(hist[nhist++], sizeof(hist[0]), "%s", line);
	hpos = nhist;
}

/* CD and X: change the panel instead of running */
static int panel_command(const char *line)
{
	while (*line == ' ')
		line++;
	if (isalpha((unsigned char)line[0]) && line[1] == ':' && (!line[2] || line[2] == ' ')) {
		char d[PATHMAX];
		if (API->dir_get(toupper((unsigned char)line[0]), d, sizeof(d)) < 0)
			snprintf(d, sizeof(d), "%c:\\", toupper((unsigned char)line[0]));
		const int r = panel_cd(&P[act], d, NULL);
		if (r < 0)
			error_box("Cannot read the drive", d, r);
		return 1;
	}
	const char *arg = NULL;
	if (!strncasecmp(line, "CD", 2) && (line[2] == ' ' || line[2] == '\\' || line[2] == '.'))
		arg = line + 2;
	else if (!strncasecmp(line, "CHDIR ", 6))
		arg = line + 6;
	if (!arg)
		return 0;
	while (*arg == ' ')
		arg++;
	if (!*arg)
		return 0;   /* plain CD: let the shell print the folder */
	char a[PATHMAX], full[PATHMAX];
	snprintf(a, sizeof(a), "%s", arg);
	for (int l = strlen(a); l && a[l - 1] == ' '; )
		a[--l] = 0;
	if (a[0] == '"') {
		memmove(a, a + 1, strlen(a));
		char *q = strchr(a, '"');
		if (q)
			*q = 0;
	}
	enter_dir_of(&P[act]);
	if (API->path_full(a, full, sizeof(full)) < 0 || panel_cd(&P[act], full, NULL) < 0)
		error_box("Cannot change to", a, -P4DOS_ENOENT);
	return 1;
}

static void exec_cmdline(void)
{
	if (!cmdlen)
		return;
	char line[256];
	snprintf(line, sizeof(line), "%s", cmd);
	hist_add(line);
	cmd[0] = 0;
	cmdlen = 0;
	if (!strcasecmp(line, "EXIT"))
		return;
	if (!panel_command(line))
		run_line(line, 1);
}

static void cmd_insert(const char *s)
{
	for (; *s && cmdlen < (int)sizeof(cmd) - 1; s++)
		cmd[cmdlen++] = *s;
	cmd[cmdlen] = 0;
}

/* ---------------- viewer (F3) ---------------- */

static void view_file(const char *path)
{
	const int fd = API->f_open(path, P4DOS_O_RDONLY);
	if (fd < 0) {
		error_box("Cannot open", path, fd);
		return;
	}
	p4dos_stat_t st = { .size = sizeof(st) };
	API->f_fstat(fd, &st);
	uint32_t size = st.file_size > 64u * 1024 * 1024 ? 64u * 1024 * 1024 : (uint32_t)st.file_size;
	char *data = malloc(size + 1);
	if (!data) {
		API->f_close(fd);
		error_box("Not enough memory for", path, -P4DOS_ENOMEM);
		return;
	}
	uint32_t got = 0;
	while (got < size) {
		const int32_t r = API->f_read(fd, data + got, size - got > 65536 ? 65536 : size - got);
		if (r <= 0)
			break;
		got += r;
	}
	API->f_close(fd);
	size = got;

	/* line starts */
	int nlines = 0, lcap = 1024;
	uint32_t *ls = malloc(lcap * sizeof(uint32_t));
	if (!ls) {
		free(data);
		return;
	}
	ls[nlines++] = 0;
	int binary = 0;
	for (uint32_t i = 0; i < size; i++) {
		const unsigned char c = data[i];
		if (c == 0)
			binary = 1;
		if (c == '\n' && i + 1 < size) {
			if (nlines == lcap) {
				lcap *= 2;
				uint32_t *n = realloc(ls, lcap * sizeof(uint32_t));
				if (!n)
					break;
				ls = n;
			}
			ls[nlines++] = i + 1;
		}
	}
	int hex = binary, top = 0, left = 0;
	const int vr = rows - 2;
	const int bpl = cols >= 160 ? 32 : 16;
	const int hrows = (int)((size + bpl - 1) / bpl);
	for (;;) {
		fill(0, 0, cols, rows, ' ', A_PANEL);
		char t[PATHMAX + 80];
		const int total = hex ? hrows : nlines;
		const int pct = total > vr ? (int)((int64_t)(top + vr) * 100 / total) : 100;
		snprintf(t, sizeof(t), " %s   %lu bytes   %s   %d%% ", path, (unsigned long)size,
		         hex ? "Hex" : "Text", pct > 100 ? 100 : pct);
		text(0, 0, t, A_TITLE_ACT, cols, 1);
		for (int r = 0; r < vr; r++) {
			const int y = r + 1;
			if (hex) {
				const uint32_t off = (uint32_t)(top + r) * bpl;
				if (off >= size)
					break;
				char h[16];
				snprintf(h, sizeof(h), "%08lX:", (unsigned long)off);
				text(0, y, h, A_HEAD, 9, 0);
				for (int k = 0; k < bpl && off + k < size; k++) {
					const unsigned char c = data[off + k];
					snprintf(h, sizeof(h), "%02X", c);
					text(10 + k * 3 + (k >= bpl / 2), y, h, A_FILE, 2, 0);
					cell(12 + bpl * 3 + k, y, shown(c), A_DIR);
				}
			} else {
				const int li = top + r;
				if (li >= nlines)
					break;
				const uint32_t s = ls[li], e = li + 1 < nlines ? ls[li + 1] : size;
				int col = 0;
				for (uint32_t i = s; i < e; i++) {
					const unsigned char c = data[i];
					if (c == '\n' || c == '\r')
						continue;
					if (c == '\t') {
						col = (col / 8 + 1) * 8;
						continue;
					}
					if (col >= left && col - left < cols)
						cell(col - left, y, shown(c), A_FILE);
					col++;
				}
			}
		}
		fill(0, rows - 1, cols, 1, ' ', A_KEYTXT);
		text(0, rows - 1, " Esc/F3/F10 Exit   F4 Hex/Text   Arrows PgUp PgDn Home End", A_KEYTXT, cols - 1, 0);
		cur_x = -1;
		flush();
		const int k = wait_key();
		const int maxtop = total > vr ? total - vr : 0;
		if (k == P4DOS_KEY_MOUSE && fm_mev.type == P4DOS_MOUSE_EV_WHEEL)
			top -= fm_mev.wheel * 3;
		switch (k) {
		case P4DOS_KEY_ESC: case P4DOS_KEY_F3: case P4DOS_KEY_F10: case 'q': case 'Q':
			free(ls);
			free(data);
			forget_screen();
			return;
		case P4DOS_KEY_F4: top = 0; left = 0; hex = !hex; break;
		case P4DOS_KEY_UP: if (top) top--; break;
		case P4DOS_KEY_DOWN: if (top < maxtop) top++; break;
		case P4DOS_KEY_PGUP: top -= vr; break;
		case P4DOS_KEY_PGDN: case ' ': top += vr; break;
		case P4DOS_KEY_HOME: case P4DOS_KEY_CTRL_HOME: top = 0; left = 0; break;
		case P4DOS_KEY_END: case P4DOS_KEY_CTRL_END: top = maxtop; break;
		case P4DOS_KEY_LEFT: if (left >= 8) left -= 8; else left = 0; break;
		case P4DOS_KEY_RIGHT: if (!hex) left += 8; break;
		}
		if (top > maxtop) top = maxtop;
		if (top < 0) top = 0;
	}
}

/* ---------------- file operations ---------------- */

typedef struct {
	uint64_t total, done;      /* bytes */
	int files, nfiles;
	int overwrite;             /* 0 ask, 'A' all, 'S' skip all */
	const char *title;
	uint32_t last_ms;
	char *buf;
} op_t;

static int is_dir(const char *p)
{
	p4dos_stat_t st = { .size = sizeof(st) };
	return API->f_stat(p, &st) == 0 && (st.attr & P4DOS_ATTR_DIR);
}

static int exists(const char *p)
{
	p4dos_stat_t st = { .size = sizeof(st) };
	return API->f_stat(p, &st) == 0;
}

/* the names in a folder, read in one go (no handle stays open while recursing) */
typedef struct {
	char **name;
	uint32_t *attr;
	int n;
} names_t;

static int names_read(const char *dir, names_t *out)
{
	memset(out, 0, sizeof(*out));
	const int dh = API->d_open(dir);
	if (dh < 0)
		return dh;
	int cap = 0;
	p4dos_dirent_t d = { .size = sizeof(d) };
	while (API->d_read(dh, &d) == 1) {
		if (!strcmp(d.name, ".") || !strcmp(d.name, ".."))
			continue;
		if (out->n == cap) {
			cap = cap ? cap * 2 : 32;
			out->name = realloc(out->name, cap * sizeof(char *));
			out->attr = realloc(out->attr, cap * sizeof(uint32_t));
			if (!out->name || !out->attr)
				break;
		}
		out->attr[out->n] = d.attr;
		out->name[out->n++] = strdup(d.name);
	}
	API->d_close(dh);
	return 0;
}

static void names_free(names_t *n)
{
	for (int i = 0; i < n->n; i++)
		free(n->name[i]);
	free(n->name);
	free(n->attr);
}

static void scan_size(const char *path, op_t *op)
{
	p4dos_stat_t st = { .size = sizeof(st) };
	if (API->f_stat(path, &st) < 0)
		return;
	if (!(st.attr & P4DOS_ATTR_DIR)) {
		op->total += st.file_size;
		op->nfiles++;
		return;
	}
	names_t n;
	if (names_read(path, &n) < 0)
		return;
	for (int i = 0; i < n.n; i++) {
		char c[PATHMAX];
		join(c, sizeof(c), path, n.name[i]);
		scan_size(c, op);
	}
	names_free(&n);
}

static int check_cancel(void)
{
	while (API->con_kbhit()) {
		if (wait_key() == P4DOS_KEY_ESC &&
		    dialog("Interrupted", "Stop the operation?\n[Y]es  [N]o", "YN", 1) == 'Y')
			return 1;
	}
	return 0;
}

static void progress(op_t *op, const char *from, const char *to, int force)
{
	const uint32_t now = API->time_ms();
	if (!force && now - op->last_ms < 150)
		return;
	op->last_ms = now;
	draw();
	const int w = cols * 2 / 3 < 50 ? cols - 2 : cols * 2 / 3;
	const box_t b = box_open(w, to ? 7 : 6, op->title, A_DLG);
	box_line(&b, 1, from, 0);
	int row = 2;
	if (to) {
		box_line(&b, 2, "to", 0);
		box_line(&b, 3, to, 0);
		row = 4;
	}
	const int bw = b.w - 6;
	const int f = op->total ? (int)(op->done * bw / op->total) : 0;
	for (int i = 0; i < bw; i++)
		cell(b.x + 3 + i, b.y + row, i < f ? 0xDB : 0xB0, A_DLG);
	char s[64];
	snprintf(s, sizeof(s), "%d of %d files", op->files, op->nfiles);
	box_line(&b, row + 1, s, 1);
	cur_x = -1;
	flush();
}

/* the overwrite question; returns 1 overwrite, 0 skip, CANCEL */
static int ask_overwrite(op_t *op, const char *dst)
{
	if (op->overwrite == 'A')
		return 1;
	if (op->overwrite == 'S')
		return 0;
	char m[600];
	snprintf(m, sizeof(m), "The file already exists:\n%s\n[Y]es  [N]o  [A]ll  [S]kip all  Esc cancel", dst);
	const int k = dialog("Warning", m, "YNAS", 1);
	if (!k)
		return CANCEL;
	if (k == 'A' || k == 'S')
		op->overwrite = k;
	return k == 'Y' || k == 'A';
}

static int copy_file(op_t *op, const char *src, const char *dst)
{
	p4dos_stat_t st = { .size = sizeof(st) };
	int r = API->f_stat(src, &st);
	if (r < 0)
		return r;
	p4dos_stat_t ds = { .size = sizeof(ds) };
	if (API->f_stat(dst, &ds) == 0) {
		if (ds.attr & P4DOS_ATTR_DIR)
			return -P4DOS_EISDIR;
		const int a = ask_overwrite(op, dst);
		if (a != 1) {
			op->done += st.file_size;
			op->files++;
			return a == CANCEL ? CANCEL : 0;
		}
		if (ds.attr & P4DOS_ATTR_RDONLY)
			API->f_chmod(dst, 0, P4DOS_ATTR_RDONLY);
	}
	const int in = API->f_open(src, P4DOS_O_RDONLY);
	if (in < 0)
		return in;
	const int out = API->f_open(dst, P4DOS_O_WRONLY | P4DOS_O_CREAT | P4DOS_O_TRUNC);
	if (out < 0) {
		API->f_close(in);
		return out;
	}
	progress(op, src, dst, 1);
	r = 0;
	for (;;) {
		const int32_t n = API->f_read(in, op->buf, 65536);
		if (n < 0) { r = n; break; }
		if (n == 0)
			break;
		const int32_t w = API->f_write(out, op->buf, n);
		if (w != n) { r = w < 0 ? w : -P4DOS_ENOSPC; break; }
		op->done += n;
		progress(op, src, dst, 0);
		if (check_cancel()) { r = CANCEL; break; }
	}
	API->f_close(in);
	API->f_close(out);
	if (r < 0) {
		API->f_unlink(dst);   /* no half files */
		return r;
	}
	API->f_utime(dst, st.mtime);
	API->f_chmod(dst, st.attr, P4DOS_ATTR_RDONLY | P4DOS_ATTR_HIDDEN | P4DOS_ATTR_SYSTEM | P4DOS_ATTR_ARCHIVE);
	op->files++;
	return 0;
}

static int copy_tree(op_t *op, const char *src, const char *dst)
{
	if (!is_dir(src))
		return copy_file(op, src, dst);
	if (!is_dir(dst)) {
		const int r = API->f_mkdir(dst);
		if (r < 0)
			return r;
	}
	names_t n;
	int r = names_read(src, &n);
	if (r < 0)
		return r;
	for (int i = 0; i < n.n && r != CANCEL; i++) {
		char s[PATHMAX], d[PATHMAX];
		join(s, sizeof(s), src, n.name[i]);
		join(d, sizeof(d), dst, n.name[i]);
		const int e = copy_tree(op, s, d);
		if (e == CANCEL)
			r = CANCEL;
		else if (e < 0) {
			error_box("Cannot copy", s, e);
			if (dialog("Error", "Go on with the others?\n[Y]es  [N]o", "YN", 1) != 'Y')
				r = CANCEL;
		}
	}
	names_free(&n);
	p4dos_stat_t st = { .size = sizeof(st) };
	if (API->f_stat(src, &st) == 0)
		API->f_chmod(dst, st.attr, P4DOS_ATTR_RDONLY | P4DOS_ATTR_HIDDEN | P4DOS_ATTR_SYSTEM);
	return r == CANCEL ? CANCEL : 0;
}

static int delete_tree(op_t *op, const char *path)
{
	p4dos_stat_t st = { .size = sizeof(st) };
	int r = API->f_stat(path, &st);
	if (r < 0)
		return r;
	if (st.attr & P4DOS_ATTR_RDONLY)
		API->f_chmod(path, 0, P4DOS_ATTR_RDONLY);
	if (!(st.attr & P4DOS_ATTR_DIR)) {
		progress(op, path, NULL, 0);
		op->files++;
		return API->f_unlink(path);
	}
	names_t n;
	r = names_read(path, &n);
	if (r < 0)
		return r;
	for (int i = 0; i < n.n; i++) {
		char c[PATHMAX];
		join(c, sizeof(c), path, n.name[i]);
		r = delete_tree(op, c);
		if (r < 0)
			break;
		if (check_cancel()) {
			r = CANCEL;
			break;
		}
	}
	names_free(&n);
	if (r < 0)
		return r;
	return API->f_rmdir(path);
}

/* the items the operation works on: the selection, or the file under the cursor */
static int op_items(panel_t *p, int **idx)
{
	*idx = malloc((p->n ? p->n : 1) * sizeof(int));
	if (!*idx)
		return 0;
	int n = 0;
	for (int i = 0; i < p->n; i++)
		if (p->e[i].sel)
			(*idx)[n++] = i;
	if (!n && p->cur < p->n && !is_up(&p->e[p->cur]))
		(*idx)[n++] = p->cur;
	return n;
}

static void op_title(char *b, size_t m, const char *verb, panel_t *p, int *idx, int n)
{
	if (n == 1)
		snprintf(b, m, "%s \"%s\" to:", verb, p->e[idx[0]].name);
	else
		snprintf(b, m, "%s %d items to:", verb, n);
}

/* src\name inside dst? (copying a folder into itself) */
static int inside(const char *dst, const char *src)
{
	const size_t l = strlen(src);
	return !strncasecmp(dst, src, l) && (dst[l] == '\\' || dst[l] == 0);
}

static void do_copy_move(int move)
{
	panel_t *p = &P[act], *o = &P[!act];
	int *idx;
	const int n = op_items(p, &idx);
	if (!n) {
		free(idx);
		return;
	}
	char prompt[PATHMAX + 40], dest[PATHMAX];
	op_title(prompt, sizeof(prompt), move ? "Rename or move" : "Copy", p, idx, n);
	if (move && n == 1 && !strcasecmp(o->path, p->path))
		snprintf(dest, sizeof(dest), "%s", p->e[idx[0]].name);   /* same folder: rename */
	else
		snprintf(dest, sizeof(dest), "%s", o->path);
	if (input_box(move ? "Rename/Move" : "Copy", prompt, dest, sizeof(dest)) <= 0) {
		free(idx);
		return;
	}
	enter_dir_of(p);   /* a relative destination is taken from the active panel */
	char dfull[PATHMAX];
	if (API->path_full(dest, dfull, sizeof(dfull)) < 0) {
		error_box("Invalid name", dest, -P4DOS_EINVAL);
		free(idx);
		return;
	}
	const size_t dl = strlen(dest);
	const int to_dir = is_dir(dfull) || (dl && (dest[dl - 1] == '\\' || dest[dl - 1] == '/'));
	if (!to_dir && n > 1) {
		error_box("Cannot put several items into one file", dfull, -P4DOS_ENOTDIR);
		free(idx);
		return;
	}
	if (to_dir && !is_dir(dfull)) {
		const int r = API->f_mkdir(dfull);
		if (r < 0) {
			error_box("Cannot make the folder", dfull, r);
			free(idx);
			return;
		}
	}

	op_t op = { .title = move ? "Move" : "Copy" };
	op.buf = malloc(65536);
	if (!op.buf) {
		free(idx);
		return;
	}
	for (int i = 0; i < n; i++) {
		char s[PATHMAX];
		join(s, sizeof(s), p->path, p->e[idx[i]].name);
		if (!(move && toupper((unsigned char)s[0]) == toupper((unsigned char)dfull[0])))
			scan_size(s, &op);
	}
	int stop = 0;
	for (int i = 0; i < n && !stop; i++) {
		ent_t *e = &p->e[idx[i]];
		char s[PATHMAX], d[PATHMAX];
		join(s, sizeof(s), p->path, e->name);
		if (to_dir)
			join(d, sizeof(d), dfull, e->name);
		else
			snprintf(d, sizeof(d), "%s", dfull);
		if (!strcasecmp(s, d)) {
			if (!move)
				error_box("Cannot copy a file onto itself", s, -P4DOS_EINVAL);
			continue;
		}
		if ((e->attr & P4DOS_ATTR_DIR) && inside(d, s)) {
			error_box("Cannot put a folder inside itself", d, -P4DOS_EINVAL);
			continue;
		}
		int r;
		if (move && toupper((unsigned char)s[0]) == toupper((unsigned char)d[0])) {
			/* same drive: a rename */
			if (exists(d) && strcasecmp(s, d)) {
				if (is_dir(d) || (e->attr & P4DOS_ATTR_DIR)) {
					error_box("Already exists", d, -P4DOS_EEXIST);
					continue;
				}
				const int a = ask_overwrite(&op, d);
				if (a == CANCEL)
					break;
				if (!a)
					continue;
				API->f_chmod(d, 0, P4DOS_ATTR_RDONLY);
				API->f_unlink(d);
			}
			r = API->f_rename(s, d);
		} else {
			r = copy_tree(&op, s, d);
			if (r == 0 && move) {
				op_t del = { .title = "Move" };
				r = delete_tree(&del, s);
			}
		}
		if (r == CANCEL)
			stop = 1;
		else if (r < 0) {
			error_box(move ? "Cannot move" : "Cannot copy", s, r);
			if (i + 1 < n && dialog("Error", "Go on with the others?\n[Y]es  [N]o", "YN", 1) != 'Y')
				stop = 1;
		} else {
			e->sel = 0;
		}
	}
	free(op.buf);
	free(idx);
	panel_count(p);
	char focus[PATHMAX];
	if (move && n == 1 && !to_dir && !strncasecmp(dfull, p->path, strlen(p->path))) {
		const char *b = strrchr(dfull, '\\');
		snprintf(focus, sizeof(focus), "%s", b ? b + 1 : dfull);
		panel_read(p, focus);
	} else {
		panel_read(p, NULL);
	}
	panel_read(o, NULL);
}

static void do_delete(void)
{
	panel_t *p = &P[act];
	int *idx;
	const int n = op_items(p, &idx);
	if (!n) {
		free(idx);
		return;
	}
	char m[PATHMAX + 160];
	if (n == 1)
		snprintf(m, sizeof(m), "Delete the %s\n%s\n[Y]es  [N]o",
		         (p->e[idx[0]].attr & P4DOS_ATTR_DIR) ? "folder" : "file", p->e[idx[0]].name);
	else
		snprintf(m, sizeof(m), "Delete %d items?\n[Y]es  [N]o", n);
	if (dialog("Delete", m, "YN", 1) != 'Y') {
		free(idx);
		return;
	}
	op_t op = { .title = "Deleting" };
	int all = 0;
	for (int i = 0; i < n; i++) {
		ent_t *e = &p->e[idx[i]];
		char s[PATHMAX];
		join(s, sizeof(s), p->path, e->name);
		if ((e->attr & P4DOS_ATTR_DIR) && !all) {
			names_t nn;
			if (names_read(s, &nn) == 0 && nn.n) {
				snprintf(m, sizeof(m), "The folder is not empty:\n%s\nDelete it with all it holds?\n[Y]es  [N]o  [A]ll  Esc cancel", s);
				const int k = dialog("Delete folder", m, "YNA", 1);
				names_free(&nn);
				if (!k)
					break;
				if (k == 'N')
					continue;
				if (k == 'A')
					all = 1;
			} else if (nn.n == 0) {
				names_free(&nn);
			}
		}
		const int r = delete_tree(&op, s);
		if (r == CANCEL)
			break;
		if (r < 0) {
			error_box("Cannot delete", s, r);
			if (i + 1 < n && dialog("Error", "Go on with the others?\n[Y]es  [N]o", "YN", 1) != 'Y')
				break;
		}
	}
	free(idx);
	/* the cursor to the next name that is still there */
	char focus[PATHMAX] = "";
	for (int i = p->cur; i < p->n; i++) {
		char s[PATHMAX];
		join(s, sizeof(s), p->path, p->e[i].name);
		if (is_up(&p->e[i]) || exists(s)) {
			snprintf(focus, sizeof(focus), "%s", p->e[i].name);
			break;
		}
	}
	p->nsel = 0;
	panel_read(p, focus[0] ? focus : NULL);
	panel_read(&P[!act], NULL);
}

static void do_mkdir(void)
{
	char name[PATHMAX] = "";
	if (input_box("Make folder", "Create the folder:", name, sizeof(name)) <= 0)
		return;
	enter_dir_of(&P[act]);
	char full[PATHMAX];
	if (API->path_full(name, full, sizeof(full)) < 0) {
		error_box("Invalid name", name, -P4DOS_EINVAL);
		return;
	}
	/* every missing level */
	for (char *s = full + 3; ; s++) {
		if (*s == '\\' || !*s) {
			const char c = *s;
			*s = 0;
			if (!is_dir(full)) {
				const int r = API->f_mkdir(full);
				if (r < 0) {
					error_box("Cannot make the folder", full, r);
					return;
				}
			}
			*s = c;
			if (!c)
				break;
		}
	}
	/* the cursor on the new folder (its first level inside the panel) */
	const size_t pl = strlen(P[act].path);
	char focus[PATHMAX] = "";
	if (!strncasecmp(full, P[act].path, pl)) {
		const char *r = full + pl + (is_root(P[act].path) ? 0 : 1);
		snprintf(focus, sizeof(focus), "%s", r);
		char *b = strchr(focus, '\\');
		if (b)
			*b = 0;
	}
	panel_read(&P[act], focus[0] ? focus : NULL);
	panel_read(&P[!act], NULL);
}

static void choose_drive(int pi)
{
	char drives[8];
	int n = 0;
	for (int l = 'C'; l <= 'D'; l++) {
		p4dos_drive_info_t di = { .size = sizeof(di) };
		if (API->drv_info(l, &di) == 0 && di.present)
			drives[n++] = (char)l;
	}
	if (!n)
		return;
	int sel = 0;
	for (int i = 0; i < n; i++)
		if (drives[i] == P[pi].path[0])
			sel = i;
	for (;;) {
		draw();
		const int w = P[pi].w - 2 < 44 ? P[pi].w - 2 : 44;
		box_t b = { P[pi].x + (P[pi].w - w) / 2, (rows - 2 - (n + 2)) / 2, w, n + 2, A_DLG };
		fill(b.x, b.y, w, n + 2, ' ', A_DLG);
		frame(b.x + 1, b.y, w - 2, n + 2, A_DLG);
		const char *tt = pi ? " Right drive " : " Left drive ";
		text(b.x + (w - (int)strlen(tt)) / 2, b.y, tt, A_DLG, strlen(tt), 0);
		for (int i = 0; i < n; i++) {
			p4dos_drive_info_t di = { .size = sizeof(di) };
			API->drv_info(drives[i], &di);
			char s[96], fr[32];
			fmt_size(fr, sizeof(fr), di.free_bytes);
			snprintf(s, sizeof(s), " %c: %-11s %-5s %s free", drives[i], di.label[0] ? di.label : (drives[i] == 'C' ? "microSD" : "USB"),
			         di.fs_type, fr);
			text(b.x + 2, b.y + 1 + i, s, i == sel ? A_CUR : A_DLG, w - 4, 1);
		}
		cur_x = -1;
		flush();
		const int k = wait_key();
		if (k == P4DOS_KEY_ESC)
			return;
		if (k == P4DOS_KEY_UP && sel > 0) sel--;
		else if (k == P4DOS_KEY_DOWN && sel < n - 1) sel++;
		else {
			int pick = -1;
			if (k == P4DOS_KEY_ENTER)
				pick = sel;
			for (int i = 0; i < n; i++)
				if (toupper(k) == drives[i])
					pick = i;
			if (pick >= 0) {
				char d[PATHMAX];
				if (API->dir_get(drives[pick], d, sizeof(d)) < 0)
					snprintf(d, sizeof(d), "%c:\\", drives[pick]);
				int r = panel_cd(&P[pi], d, NULL);
				if (r < 0) {
					snprintf(d, sizeof(d), "%c:\\", drives[pick]);
					r = panel_cd(&P[pi], d, NULL);
				}
				if (r < 0)
					error_box("Cannot read the drive", d, r);
				act = pi;
				return;
			}
		}
	}
}

static void select_mask(int on)
{
	panel_t *p = &P[act];
	static char mask[64] = "*.*";
	if (input_box(on ? "Select" : "Unselect", "Files matching:", mask, sizeof(mask)) <= 0)
		return;
	for (int i = 0; i < p->n; i++) {
		ent_t *e = &p->e[i];
		if (is_up(e))
			continue;
		/* * and ? like DOS; "*.*" matches everything */
		const char *m = mask, *s = e->name, *ms = NULL, *ss = NULL;
		int ok;
		if (!strcmp(mask, "*.*") || !strcmp(mask, "*"))
			ok = 1;
		else {
			for (;;) {
				if (*m == '*') { ms = ++m; ss = s; continue; }
				if (!*s) { while (*m == '*') m++; ok = !*m; break; }
				if (*m && (*m == '?' || toupper((unsigned char)*m) == toupper((unsigned char)*s))) { m++; s++; continue; }
				if (ms) { m = ms; s = ++ss; continue; }
				ok = 0;
				break;
			}
		}
		if (ok && !(on && (e->attr & P4DOS_ATTR_DIR) && strcmp(mask, "*.*") && strcmp(mask, "*")))
			e->sel = on;
	}
	panel_count(p);
}

static void help(void)
{
	static const char *h =
		"Tab          other panel          Enter   open / run\n"
		"Backspace    parent folder        Ctrl+R  read again\n"
		"Ins, Shift+arrows  select         Ctrl+U  swap panels\n"
		"+  -  *      select by mask, unselect, invert\n"
		"Alt+letter   jump to a name starting with it\n"
		"F2, Alt+F1, Alt+F2  drive         F3 view   F4 edit\n"
		"Shift+F4     edit a new file      F5 copy   F6 move\n"
		"F7 folder    F8 delete            F9 sort   F10 quit\n"
		"Ctrl+F3/F4/F5/F6  sort by name / ext / date / size\n"
		"Command line: Ctrl+Enter file name, Ctrl+F full path,\n"
		"Ctrl+E / Ctrl+X previous / next command, Esc clear";
	char buf[1024];
	snprintf(buf, sizeof(buf), "%s", h);
	const char *lines[16];
	int n = 0;
	for (char *s = strtok(buf, "\n"); s && n < 16; s = strtok(NULL, "\n"))
		lines[n++] = s;
	draw();
	const box_t b = box_open(62, n + 4, "P4 Commander - Help", A_DLG);
	for (int i = 0; i < n; i++)
		box_line(&b, 1 + i, lines[i], 0);
	box_line(&b, n + 2, "Press any key", 1);
	cur_x = -1;
	flush();
	wait_key();
}

/* Enter on a file */
static void open_file(panel_t *p, ent_t *e)
{
	char full[PATHMAX], q[PATHMAX + 2], line[PATHMAX + 16];
	join(full, sizeof(full), p->path, e->name);
	quote_name(q, sizeof(q), e->name);
	if (has_ext(e->name, "ELF BAT")) {
		run_line(q, 1);
	} else if (has_ext(e->name, "JPG JPEG PNG BMP")) {
		snprintf(line, sizeof(line), "VIEW %s", q);
		run_line(line, 0);
	} else if (has_ext(e->name, "WAV MP3 OGG FLA FLAC")) {
		snprintf(line, sizeof(line), "PLAY %s", q);
		run_line(line, 0);
	} else {
		view_file(full);
	}
}

static void edit_file(const char *name)
{
	char q[PATHMAX + 2], line[PATHMAX + 16];
	quote_name(q, sizeof(q), name);
	/* C sources and projects go to the IDE */
	snprintf(line, sizeof(line), "%s %s", has_ext(name, "C H CPP HPP CC S PRJ") ? "IDE" : "EDIT", q);
	run_line(line, 0);
}

static int alt_letter(int k)
{
	static const uint8_t scan[26] = {
		0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32,
		0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C,
	};
	if (k < 0x110 || k > 0x132)
		return 0;
	for (int i = 0; i < 26; i++)
		if (scan[i] == k - 0x100)
			return 'A' + i;
	return 0;
}

static void jump_to(panel_t *p, int letter)
{
	for (int k = 1; k <= p->n; k++) {
		const int i = (p->cur + k) % p->n;
		if (toupper((unsigned char)p->e[i].name[0]) == letter) {
			p->cur = i;
			return;
		}
	}
}

/* a mouse event in the panels or on the key bar; returns a key to act as, or 0 */
static int mouse_key(int *open)
{
	const p4dos_mouse_t *m = &fm_mev;
	const int c = m->col, r = m->row, lr = list_rows();
	*open = 0;
	if (r == rows - 1 && m->type == P4DOS_MOUSE_EV_DOWN) {
		const int i = c / (cols / 10);
		return i < 10 ? P4DOS_KEY_F1 + i : 0;
	}
	for (int i = 0; i < 2; i++) {
		panel_t *p = &P[i];
		if (c < p->x || c >= p->x + p->w || r >= ph)
			continue;
		if (m->type == P4DOS_MOUSE_EV_WHEEL) {
			p->cur -= m->wheel * 3;
			if (p->cur >= p->n) p->cur = p->n - 1;
			if (p->cur < 0) p->cur = 0;
			return 0;
		}
		act = i;
		const int k = p->top + r - 2;
		if (r < 2 || r >= 2 + lr || k >= p->n)
			return 0;
		p->cur = k;
		if (m->button == P4DOS_MOUSE_RIGHT) {
			/* right button: select or deselect, as in Norton Commander */
			if (!is_up(&p->e[k]))
				p->e[k].sel = !p->e[k].sel;
			panel_count(p);
			return 0;
		}
		if (m->button == P4DOS_MOUSE_LEFT && m->clicks >= 2) {
			*open = 1;
			return P4DOS_KEY_ENTER;
		}
		return 0;
	}
	return 0;
}

static void layout(void)
{
	ph = rows - 2;
	P[0].x = 0;
	P[0].w = cols / 2;
	P[1].x = cols / 2;
	P[1].w = cols - cols / 2;
}

int main(int argc, char **argv)
{
	if (API->version < 6) {
		printf("FM needs BIOS API 6 or later (this BIOS has %lu)\n", (unsigned long)API->version);
		return 1;
	}
	API->con_size(&cols, &rows);
	if (cols < 60 || rows < 12) {
		printf("FM: the screen is too small (MODE 80x25 or larger)\n");
		return 1;
	}
	scr_c = malloc((size_t)cols * rows);
	scr_a = malloc((size_t)cols * rows);
	shadow = malloc((size_t)cols * rows * 2);
	if (!scr_c || !scr_a || !shadow) {
		printf("FM: not enough memory\n");
		return 1;
	}
	const char *cs = API->env_get("COMSPEC");
	snprintf(comspec, sizeof(comspec), "%s", cs ? cs : "C:\\P4DOS\\KERNEL.ELF");

	A_PANEL = P4DOS_ATTR(P4DOS_LIGHTCYAN, P4DOS_BLUE);
	A_BORDER = P4DOS_ATTR(P4DOS_LIGHTCYAN, P4DOS_BLUE);
	A_FILE = P4DOS_ATTR(P4DOS_LIGHTCYAN, P4DOS_BLUE);
	A_DIR = P4DOS_ATTR(P4DOS_WHITE, P4DOS_BLUE);
	A_HIDDEN = P4DOS_ATTR(P4DOS_CYAN, P4DOS_BLUE);
	A_EXEC = P4DOS_ATTR(P4DOS_LIGHTGREEN, P4DOS_BLUE);
	A_SEL = P4DOS_ATTR(P4DOS_YELLOW, P4DOS_BLUE);
	A_CUR = P4DOS_ATTR(P4DOS_BLACK, P4DOS_CYAN);
	A_CURSEL = P4DOS_ATTR(P4DOS_YELLOW, P4DOS_CYAN);
	A_TITLE = P4DOS_ATTR(P4DOS_LIGHTCYAN, P4DOS_BLUE);
	A_TITLE_ACT = P4DOS_ATTR(P4DOS_BLACK, P4DOS_CYAN);
	A_HEAD = P4DOS_ATTR(P4DOS_YELLOW, P4DOS_BLUE);
	A_CMD = P4DOS_ATTR(P4DOS_LIGHTGRAY, P4DOS_BLACK);
	A_KEYNUM = P4DOS_ATTR(P4DOS_LIGHTGRAY, P4DOS_BLACK);
	A_KEYTXT = P4DOS_ATTR(P4DOS_BLACK, P4DOS_CYAN);
	A_DLG = P4DOS_ATTR(P4DOS_BLACK, P4DOS_LIGHTGRAY);
	A_DLG_IN = P4DOS_ATTR(P4DOS_BLACK, P4DOS_CYAN);
	A_ERR = P4DOS_ATTR(P4DOS_WHITE, P4DOS_RED);
	A_ERR_IN = P4DOS_ATTR(P4DOS_BLACK, P4DOS_CYAN);
	A_BAR = A_DLG;
	(void)A_ERR_IN;
	(void)A_BAR;

	layout();
	char start[PATHMAX];
	API->dir_get(0, start, sizeof(start));
	for (int i = 0; i < 2; i++) {
		const char *want = argc > 1 + i ? argv[1 + i] : start;
		if (API->path_full(want, P[i].path, sizeof(P[i].path)) < 0 || panel_read(&P[i], "") < 0) {
			snprintf(P[i].path, sizeof(P[i].path), "%s", start);
			panel_read(&P[i], "");
		}
	}

	const uint8_t old_attr = API->con_getattr();
	API->con_setattr(A_PANEL);
	API->con_clear();
	forget_screen();
	if (API->version >= 7)
		API->mouse_mode(P4DOS_MOUSE_BUTTONS | P4DOS_MOUSE_CURSOR);

	for (;;) {
		draw();
		flush();
		int k = wait_key();
		int mouse_open = 0;
		if (k == P4DOS_KEY_MOUSE) {
			k = mouse_key(&mouse_open);
			if (!k)
				continue;
		}
		const uint32_t mods = mouse_open ? 0 : API->con_key_mods();
		panel_t *p = &P[act];
		ent_t *e = cur_ent(p);
		const int lr = list_rows();
		const int shift = (mods & P4DOS_MOD_SHIFT) != 0;

		/* Shift+arrows: select while moving */
		if (shift && (k == P4DOS_KEY_UP || k == P4DOS_KEY_DOWN) && e) {
			if (!is_up(e))
				e->sel = !e->sel;
			panel_count(p);
		}

		switch (k) {
		case P4DOS_KEY_UP: if (p->cur > 0) p->cur--; continue;
		case P4DOS_KEY_DOWN: if (p->cur < p->n - 1) p->cur++; continue;
		case P4DOS_KEY_PGUP: p->cur -= lr - 1; if (p->cur < 0) p->cur = 0; continue;
		case P4DOS_KEY_PGDN: p->cur += lr - 1; if (p->cur >= p->n) p->cur = p->n - 1; continue;
		case P4DOS_KEY_HOME: case P4DOS_KEY_CTRL_HOME: p->cur = 0; continue;
		case P4DOS_KEY_END: case P4DOS_KEY_CTRL_END: p->cur = p->n - 1; continue;
		case P4DOS_KEY_LEFT: if (!cmdlen) { p->cur -= lr; if (p->cur < 0) p->cur = 0; } continue;
		case P4DOS_KEY_RIGHT: if (!cmdlen) { p->cur += lr; if (p->cur >= p->n) p->cur = p->n - 1; } continue;
		case P4DOS_KEY_TAB: case P4DOS_KEY_SHIFT_TAB: act = !act; continue;
		case P4DOS_KEY_INS:
			if (e && !is_up(e))
				e->sel = !e->sel;
			if (p->cur < p->n - 1)
				p->cur++;
			panel_count(p);
			continue;
		case P4DOS_KEY_CTRL_PGUP: panel_up(p); continue;
		case P4DOS_KEY_CTRL_PGDN:
			if (e && (e->attr & P4DOS_ATTR_DIR)) {
				if (is_up(e)) panel_up(p);
				else { char d[PATHMAX]; join(d, sizeof(d), p->path, e->name); panel_cd(p, d, ""); }
			}
			continue;
		case 18:   /* Ctrl+R */
			panel_read(p, NULL);
			continue;
		case 21: { /* Ctrl+U */
			panel_t t = P[0];
			P[0] = P[1];
			P[1] = t;
			layout();
			act = !act;
			continue;
		}
		case P4DOS_KEY_F1: help(); continue;
		case P4DOS_KEY_F2: choose_drive(act); continue;
		case 0x168: choose_drive(0); continue;   /* Alt+F1 */
		case 0x169: choose_drive(1); continue;   /* Alt+F2 */
		case P4DOS_KEY_F3:
			if (e && (e->attr & P4DOS_ATTR_DIR)) {
				/* a folder: its size */
				op_t op = { 0 };
				char d[PATHMAX], m[PATHMAX + 96], b[32];
				join(d, sizeof(d), p->path, e->name);
				if (!is_up(e)) {
					scan_size(d, &op);
					fmt_big(b, sizeof(b), op.total);
					snprintf(m, sizeof(m), "%s\n%s bytes in %d files", d, b, op.nfiles);
					dialog("Folder", m, "", 0);
				}
			} else if (e) {
				char f[PATHMAX];
				join(f, sizeof(f), p->path, e->name);
				view_file(f);
			}
			continue;
		case P4DOS_KEY_F4:
			if (e && !(e->attr & P4DOS_ATTR_DIR))
				edit_file(e->name);
			continue;
		case 0x157: { /* Shift+F4 */
			char name[PATHMAX] = "";
			if (input_box("Edit", "Edit the file:", name, sizeof(name)) > 0) {
				edit_file(name);
				panel_read(p, NULL);
			}
			continue;
		}
		case P4DOS_KEY_F5: do_copy_move(0); continue;
		case P4DOS_KEY_F6: do_copy_move(1); continue;
		case P4DOS_KEY_F7: do_mkdir(); continue;
		case P4DOS_KEY_F8: case P4DOS_KEY_DEL:
			if (k == P4DOS_KEY_DEL && cmdlen)
				continue;
			do_delete();
			continue;
		case P4DOS_KEY_F9:
			p->sort = (p->sort + 1) % SORT_COUNT;
			panel_sort(p);
			continue;
		case 0x160: p->sort = SORT_NAME; panel_sort(p); continue;   /* Ctrl+F3 */
		case 0x161: p->sort = SORT_EXT; panel_sort(p); continue;    /* Ctrl+F4 */
		case 0x162: p->sort = SORT_DATE; panel_sort(p); continue;   /* Ctrl+F5 */
		case 0x163: p->sort = SORT_SIZE; panel_sort(p); continue;   /* Ctrl+F6 */
		case P4DOS_KEY_F10:
			if (dialog("Quit", "Do you want to quit P4 Commander?\n[Y]es  [N]o", "YN", 0) == 'Y')
				goto quit;
			continue;
		case P4DOS_KEY_ESC:
			cmdlen = 0;
			cmd[0] = 0;
			continue;
		case P4DOS_KEY_BACKSPACE:
			if (cmdlen)
				cmd[--cmdlen] = 0;
			else
				panel_up(p);
			continue;
		case 25:   /* Ctrl+Y: clear the command line */
			cmdlen = 0;
			cmd[0] = 0;
			continue;
		case 6:    /* Ctrl+F: the full path to the command line */
			if (e && !is_up(e)) {
				char f[PATHMAX], q[PATHMAX + 2];
				join(f, sizeof(f), p->path, e->name);
				quote_name(q, sizeof(q), f);
				cmd_insert(q);
				cmd_insert(" ");
			}
			continue;
		case 5:    /* Ctrl+E: previous command */
			if (hpos > 0) {
				hpos--;
				snprintf(cmd, sizeof(cmd), "%s", hist[hpos]);
				cmdlen = strlen(cmd);
			}
			continue;
		case 24:   /* Ctrl+X: next command */
			if (hpos < nhist - 1) {
				hpos++;
				snprintf(cmd, sizeof(cmd), "%s", hist[hpos]);
			} else {
				hpos = nhist;
				cmd[0] = 0;
			}
			cmdlen = strlen(cmd);
			continue;
		case P4DOS_KEY_ENTER:
			if (mods & P4DOS_MOD_CTRL) {   /* Ctrl+Enter: the name to the command line */
				if (e && !is_up(e)) {
					char q[PATHMAX + 2];
					quote_name(q, sizeof(q), e->name);
					cmd_insert(q);
					cmd_insert(" ");
				}
				continue;
			}
			if (cmdlen && !mouse_open) {
				const int was_exit = !strcasecmp(cmd, "EXIT");
				exec_cmdline();
				if (was_exit)
					goto quit;
				continue;
			}
			if (!e)
				continue;
			if (is_up(e))
				panel_up(p);
			else if (e->attr & P4DOS_ATTR_DIR) {
				char d[PATHMAX];
				join(d, sizeof(d), p->path, e->name);
				const int r = panel_cd(p, d, "");
				if (r < 0)
					error_box("Cannot open the folder", d, r);
			} else
				open_file(p, e);
			continue;
		}
		const int al = alt_letter(k);
		if (al) {
			jump_to(p, al);
			continue;
		}
		if (!cmdlen && (k == '+' || k == '-')) {
			select_mask(k == '+');
			continue;
		}
		if (!cmdlen && k == '*') {
			for (int i = 0; i < p->n; i++)
				if (!is_up(&p->e[i]) && !(p->e[i].attr & P4DOS_ATTR_DIR))
					p->e[i].sel = !p->e[i].sel;
			panel_count(p);
			continue;
		}
		if (k >= 0x20 && k <= 0xFF && k != 0x7F && cmdlen < (int)sizeof(cmd) - 1) {
			if (!(k == ' ' && !cmdlen)) {
				cmd[cmdlen++] = (char)k;
				cmd[cmdlen] = 0;
			} else if (e && !is_up(e)) {   /* Space with an empty command line: select */
				e->sel = !e->sel;
				if (p->cur < p->n - 1)
					p->cur++;
				panel_count(p);
			}
		}
	}
quit:
	if (API->version >= 7)
		API->mouse_mode(0);
	enter_dir_of(&P[act]);   /* the shell goes on in the active panel's folder */
	API->con_setattr(old_attr);
	API->con_clear();
	API->con_cursor(1);
	return 0;
}
