/*
 * EDIT.ELF - full-screen text editor for P4-DOS.
 *
 *   EDIT [file]
 *
 * Keys: arrows, Home/End, PgUp/PgDn, Ctrl+T / Ctrl+B top and bottom of the file, Ins insert or
 * overwrite, Tab, Backspace/Del (they join lines at the ends), Enter (keeps the indentation).
 * F1 help, F2 or Ctrl+S save, F4 save as, Esc/F10/Ctrl+Q quit, Ctrl+F find, F3 or Ctrl+L find
 * next, Ctrl+R replace, Ctrl+G go to line, Ctrl+Y delete line, Ctrl+K cut line (several in a
 * row go together), Ctrl+D copy line, Ctrl+U paste.
 *
 * Tabs are kept and shown every 8 columns; the end of line (CR LF or LF) of the file is kept,
 * new files get CR LF. Lines are in PSRAM, so the file size is limited only by memory.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "p4dos.h"

#define API p4dos_api
#define TAB 8

typedef struct {
	char *s;
	int len, cap;
} line_t;

static line_t *L;            /* the text */
static int nl, lcap;
static line_t *clip;         /* lines cut or copied */
static int nclip, clipcap, last_cut;

static int cy, cx, want;     /* cursor: line, byte in the line, wanted screen column */
static int top, left;        /* first line and column shown */
static int cols, rows, text_rows;
static int insert_mode = 1, modified, crlf = 1, final_nl = 1;
static char fname[260];
static char find_s[80], repl_s[80];
static char msg[320];
static uint8_t *shadow;      /* what is on screen: char and attribute per cell */

static uint8_t A_TEXT, A_BAR, A_STATUS, A_MSG, A_BOX;

/* ---------------- lines ---------------- */

static int line_reserve(line_t *l, int n)
{
	if (n <= l->cap)
		return 1;
	int cap = l->cap ? l->cap : 16;
	while (cap < n)
		cap *= 2;
	char *p = realloc(l->s, cap);
	if (!p)
		return 0;
	l->s = p;
	l->cap = cap;
	return 1;
}

static int lines_reserve(int n)
{
	if (n <= lcap)
		return 1;
	int cap = lcap ? lcap * 2 : 256;
	while (cap < n)
		cap *= 2;
	line_t *p = realloc(L, cap * sizeof(*p));
	if (!p)
		return 0;
	memset(p + lcap, 0, (cap - lcap) * sizeof(*p));
	L = p;
	lcap = cap;
	return 1;
}

/* a new line at index at with the text s */
static int line_insert(int at, const char *s, int len)
{
	if (!lines_reserve(nl + 1))
		return 0;
	line_t l = { 0 };
	if (!line_reserve(&l, len + 1))
		return 0;
	memcpy(l.s, s, len);
	l.len = len;
	memmove(&L[at + 1], &L[at], (nl - at) * sizeof(*L));
	L[at] = l;
	nl++;
	return 1;
}

static void line_delete(int at)
{
	free(L[at].s);
	memmove(&L[at], &L[at + 1], (nl - at - 1) * sizeof(*L));
	nl--;
	memset(&L[nl], 0, sizeof(*L));
	if (!nl)
		line_insert(0, "", 0);
}

/* screen column of byte i of line l */
static int dcol(const line_t *l, int i)
{
	int c = 0;
	for (int k = 0; k < i && k < l->len; k++)
		c = l->s[k] == '\t' ? (c / TAB + 1) * TAB : c + 1;
	return c;
}

/* the byte of line l at (or just before) screen column col */
static int idx_at(const line_t *l, int col)
{
	int c = 0, k = 0;
	for (; k < l->len; k++) {
		const int n = l->s[k] == '\t' ? (c / TAB + 1) * TAB : c + 1;
		if (n > col)
			break;
		c = n;
	}
	return k;
}

/* ---------------- screen ---------------- */

static void put_row(int y, const char *text, const uint8_t *attr, int n)
{
	/* the last cell of the screen is left alone: writing it could scroll */
	if (y == rows - 1 && n > cols - 1)
		n = cols - 1;
	uint8_t *sh = shadow + (size_t)y * cols * 2;
	int x = 0;
	while (x < n) {
		if (sh[x * 2] == (uint8_t)text[x] && sh[x * 2 + 1] == attr[x]) {
			x++;
			continue;
		}
		/* a run of changed cells with the same attribute */
		int e = x;
		while (e < n && attr[e] == attr[x] && (sh[e * 2] != (uint8_t)text[e] || sh[e * 2 + 1] != attr[e]))
			e++;
		API->con_gotoxy(x, y);
		API->con_setattr(attr[x]);
		API->con_write(text + x, e - x);
		for (int k = x; k < e; k++) {
			sh[k * 2] = (uint8_t)text[k];
			sh[k * 2 + 1] = attr[k];
		}
		x = e;
	}
}

static void put_text(int y, const char *s, uint8_t a)
{
	char row[512];
	uint8_t at[512];
	int n = cols < 512 ? cols : 512;
	for (int i = 0; i < n; i++) {
		row[i] = ' ';
		at[i] = a;
	}
	for (int i = 0; s[i] && i < n; i++)
		row[i] = s[i];
	put_row(y, row, at, n);
}

static unsigned char shown(unsigned char c)
{
	/* the console acts on these instead of drawing them */
	return (c == 0 || c == 7 || c == 8 || c == 9 || c == 10 || c == 13 || c == 27) ? '.' : c;
}

static void draw(void)
{
	/* keep the cursor on screen */
	if (cy < top)
		top = cy;
	if (cy >= top + text_rows)
		top = cy - text_rows + 1;
	const int ccol = dcol(&L[cy], cx);
	if (ccol < left)
		left = ccol;
	if (ccol >= left + cols)
		left = ccol - cols + 1;

	char title[300];
	const char *base = fname[0] ? fname : "UNTITLED";
	snprintf(title, sizeof(title), " P4-DOS Editor - %s%s", base, modified ? " *" : "");
	put_text(0, title, A_BAR);

	char row[512];
	uint8_t at[512];
	const int n = cols < 512 ? cols : 512;
	for (int y = 0; y < text_rows; y++) {
		const int li = top + y;
		for (int i = 0; i < n; i++) {
			row[i] = ' ';
			at[i] = A_TEXT;
		}
		if (li < nl) {
			const line_t *l = &L[li];
			int c = 0;
			for (int k = 0; k < l->len && c < left + n; k++) {
				if (l->s[k] == '\t') {
					const int nc = (c / TAB + 1) * TAB;
					c = nc;
					continue;
				}
				if (c >= left)
					row[c - left] = (char)shown((unsigned char)l->s[k]);
				c++;
			}
		}
		put_row(y + 1, row, at, n);
	}

	char st[400];
	if (msg[0]) {
		snprintf(st, sizeof(st), " %s", msg);
		put_text(rows - 1, st, A_MSG);
	} else {
		char pos[48];
		snprintf(pos, sizeof(pos), "%s  Line %d/%d  Col %d ", insert_mode ? "INS" : "OVR", cy + 1, nl, ccol + 1);
		snprintf(st, sizeof(st), " F1=Help  F2=Save  Esc=Exit  ^F=Find  ^K=Cut  ^U=Paste  %s", crlf ? "" : "(LF)");
		int sl = strlen(st), pl = strlen(pos);
		if (sl + pl < cols - 1) {
			memset(st + sl, ' ', cols - 1 - sl - pl);
			strcpy(st + cols - 1 - pl, pos);
		}
		put_text(rows - 1, st, A_STATUS);
	}
	API->con_gotoxy(ccol - left, cy - top + 1);
	API->con_setattr(A_TEXT);
	API->con_cursor(1);
}

static void redraw_all(void)
{
	memset(shadow, 0xFF, (size_t)cols * rows * 2);
}

/* a question on the status line; returns the length, -1 for Esc */
static int ask(const char *prompt, char *buf, int max)
{
	int len = strlen(buf);
	for (;;) {
		char st[400];
		snprintf(st, sizeof(st), " %s%s", prompt, buf);
		put_text(rows - 1, st, A_MSG);
		int x = 1 + strlen(prompt) + len;
		API->con_gotoxy(x < cols - 1 ? x : cols - 2, rows - 1);
		API->con_setattr(A_MSG);
		const int k = API->con_getkey();
		if (k == P4DOS_KEY_ENTER)
			return len;
		if (k == P4DOS_KEY_ESC)
			return -1;
		if (k == P4DOS_KEY_BACKSPACE) {
			if (len)
				buf[--len] = 0;
		} else if (k == 25) {   /* Ctrl+Y: clear */
			len = 0;
			buf[0] = 0;
		} else if (k >= 0x20 && k <= 0xFF && k != 0x7F && len < max - 1) {
			buf[len++] = (char)k;
			buf[len] = 0;
		}
	}
}

/* Y / N (/ A) on the status line; Esc gives 0 */
static int ask_key(const char *prompt, const char *keys)
{
	put_text(rows - 1, prompt, A_MSG);
	int x = strlen(prompt);
	API->con_gotoxy(x < cols - 1 ? x : cols - 2, rows - 1);
	for (;;) {
		const int k = toupper(API->con_getkey());
		if (k == P4DOS_KEY_ESC)
			return 0;
		if (k > 0 && k < 0x100 && strchr(keys, k))
			return k;
	}
}

static void help(void)
{
	static const char *h[] = {
		"P4-DOS Editor",
		"",
		"Arrows, Home, End, PgUp, PgDn   move",
		"Ctrl+T / Ctrl+B                 top / bottom of the file",
		"Ins                             insert or overwrite",
		"Enter, Tab, Backspace, Del      as usual (Enter keeps the indentation)",
		"",
		"F2 or Ctrl+S                    save",
		"F4                              save with another name",
		"Esc, F10 or Ctrl+Q              exit (asks to save)",
		"",
		"Ctrl+F                          find (case does not matter)",
		"F3 or Ctrl+L                    find again",
		"Ctrl+R                          replace",
		"Ctrl+G                          go to line",
		"",
		"Ctrl+Y                          delete the line",
		"Ctrl+K                          cut the line (several Ctrl+K in a row go together)",
		"Ctrl+D                          copy the line",
		"Ctrl+U                          paste the lines cut or copied",
		"",
		"Press a key to go back",
	};
	const int nh = sizeof(h) / sizeof(h[0]);
	int w = 0;
	for (int i = 0; i < nh; i++)
		if ((int)strlen(h[i]) > w)
			w = strlen(h[i]);
	w += 4;
	if (w > cols)
		w = cols;
	const int x0 = (cols - w) / 2, y0 = rows > nh + 2 ? (rows - nh - 2) / 2 : 0;
	char line[512];
	for (int i = -1; i <= nh && y0 + i + 1 < rows; i++) {
		memset(line, ' ', w);
		line[w] = 0;
		if (i == -1 || i == nh) {
			memset(line, 0xCD, w);
			line[0] = i == -1 ? (char)0xC9 : (char)0xC8;
			line[w - 1] = i == -1 ? (char)0xBB : (char)0xBC;
		} else {
			line[0] = line[w - 1] = (char)0xBA;
			const int l = strlen(h[i]);
			memcpy(line + 2, h[i], l < w - 4 ? l : w - 4);
		}
		API->con_gotoxy(x0, y0 + i + 1);
		API->con_setattr(A_BOX);
		API->con_write(line, w);
	}
	API->con_cursor(0);
	API->con_getkey();
	redraw_all();
}

/* ---------------- files ---------------- */

static int load(const char *path)
{
	p4dos_stat_t st = { .size = sizeof(st) };
	if (API->f_stat(path, &st) < 0)
		return 0;   /* a new file */
	if (st.attr & P4DOS_ATTR_DIR)
		return -P4DOS_EISDIR;
	int fd = API->f_open(path, P4DOS_O_RDONLY);
	if (fd < 0)
		return fd;
	const uint32_t size = (uint32_t)st.file_size;
	char *buf = malloc(size + 1);
	if (!buf) {
		API->f_close(fd);
		return -P4DOS_ENOMEM;
	}
	uint32_t got = 0;
	while (got < size) {
		int32_t n = API->f_read(fd, buf + got, size - got);
		if (n <= 0)
			break;
		got += n;
	}
	API->f_close(fd);
	if (got && buf[got - 1] == 0x1A)   /* an old DOS end-of-file mark */
		got--;
	int has_cr = 0, has_lf = 0;
	nl = 0;
	uint32_t s = 0;
	for (uint32_t i = 0; i <= got; i++) {
		if (i == got || buf[i] == '\n') {
			uint32_t e = i;
			if (i < got) {
				has_lf = 1;
				if (e > s && buf[e - 1] == '\r') {
					e--;
					has_cr = 1;
				}
			}
			if (i == got && s == got && nl > 0)
				break;   /* the file ends with a new line */
			if (!line_insert(nl, buf + s, e - s)) {
				free(buf);
				return -P4DOS_ENOMEM;
			}
			s = i + 1;
		}
	}
	final_nl = got == 0 || buf[got - 1] == '\n';
	crlf = has_lf ? has_cr : 1;
	free(buf);
	return 1;
}

static int save(const char *path)
{
	int fd = API->f_open(path, P4DOS_O_WRONLY | P4DOS_O_CREAT | P4DOS_O_TRUNC);
	if (fd < 0)
		return fd;
	const char *eol = crlf ? "\r\n" : "\n";
	const int el = crlf ? 2 : 1;
	/* a buffer, so the file is written in big pieces */
	const int bsz = 32 * 1024;
	char *b = malloc(bsz);
	int bn = 0, r = b ? 0 : -P4DOS_ENOMEM;
	for (int i = 0; i < nl && r == 0; i++) {
		const int last = i == nl - 1;
		const int parts = last && !final_nl ? 1 : 2;
		for (int p = 0; p < parts && r == 0; p++) {
			const char *s = p ? eol : L[i].s;
			int n = p ? el : L[i].len;
			while (n > 0 && r == 0) {
				int c = bsz - bn < n ? bsz - bn : n;
				memcpy(b + bn, s, c);
				bn += c;
				s += c;
				n -= c;
				if (bn == bsz) {
					if (API->f_write(fd, b, bn) != bn)
						r = -P4DOS_ENOSPC;
					bn = 0;
				}
			}
		}
	}
	if (r == 0 && bn && API->f_write(fd, b, bn) != bn)
		r = -P4DOS_ENOSPC;
	free(b);
	const int c = API->f_close(fd);
	return r ? r : c;
}

static int save_as(void)
{
	char name[260];
	snprintf(name, sizeof(name), "%s", fname);
	if (ask("Save as: ", name, sizeof(name)) <= 0)
		return 0;
	char full[260];
	if (API->path_full(name, full, sizeof(full)) < 0) {
		snprintf(msg, sizeof(msg), "Invalid name: %s", name);
		return 0;
	}
	p4dos_stat_t st = { .size = sizeof(st) };
	if (strcasecmp(full, fname) && API->f_stat(full, &st) == 0) {
		char q[300];
		snprintf(q, sizeof(q), " %s exists. Replace it (Y/N)? ", full);
		if (ask_key(q, "YN") != 'Y')
			return 0;
	}
	int r = save(full);
	if (r < 0) {
		snprintf(msg, sizeof(msg), "Not saved: %s", API->strerror(-r));
		return 0;
	}
	snprintf(fname, sizeof(fname), "%s", full);
	modified = 0;
	snprintf(msg, sizeof(msg), "Saved %s", fname);
	return 1;
}

static int do_save(void)
{
	if (!fname[0])
		return save_as();
	int r = save(fname);
	if (r < 0) {
		snprintf(msg, sizeof(msg), "Not saved: %s", API->strerror(-r));
		return 0;
	}
	modified = 0;
	snprintf(msg, sizeof(msg), "Saved %s (%d lines)", fname, nl);
	return 1;
}

/* ---------------- editing ---------------- */

static void insert_char(int c)
{
	line_t *l = &L[cy];
	if (!insert_mode && cx < l->len) {
		l->s[cx++] = (char)c;
	} else {
		if (!line_reserve(l, l->len + 2))
			return;
		memmove(l->s + cx + 1, l->s + cx, l->len - cx);
		l->s[cx++] = (char)c;
		l->len++;
	}
	modified = 1;
}

static void enter(void)
{
	line_t *l = &L[cy];
	int ind = 0;
	while (ind < cx && (l->s[ind] == ' ' || l->s[ind] == '\t'))
		ind++;
	/* the new line: the indentation, then what was after the cursor */
	char *tmp = malloc(ind + (l->len - cx) + 1);
	if (!tmp)
		return;
	memcpy(tmp, l->s, ind);
	memcpy(tmp + ind, l->s + cx, l->len - cx);
	const int n = ind + l->len - cx;
	l->len = cx;
	if (line_insert(cy + 1, tmp, n)) {
		cy++;
		cx = ind;
	}
	free(tmp);
	modified = 1;
}

static void backspace(void)
{
	if (cx > 0) {
		line_t *l = &L[cy];
		memmove(l->s + cx - 1, l->s + cx, l->len - cx);
		l->len--;
		cx--;
		modified = 1;
	} else if (cy > 0) {
		line_t *p = &L[cy - 1];
		const int pl = p->len;
		if (!line_reserve(p, p->len + L[cy].len + 1))
			return;
		memcpy(p->s + p->len, L[cy].s, L[cy].len);
		p->len += L[cy].len;
		line_delete(cy);
		cy--;
		cx = pl;
		modified = 1;
	}
}

static void del(void)
{
	line_t *l = &L[cy];
	if (cx < l->len) {
		memmove(l->s + cx, l->s + cx + 1, l->len - cx - 1);
		l->len--;
		modified = 1;
	} else if (cy < nl - 1) {
		if (!line_reserve(l, l->len + L[cy + 1].len + 1))
			return;
		memcpy(l->s + l->len, L[cy + 1].s, L[cy + 1].len);
		l->len += L[cy + 1].len;
		line_delete(cy + 1);
		modified = 1;
	}
}

static void clip_clear(void)
{
	for (int i = 0; i < nclip; i++)
		free(clip[i].s);
	nclip = 0;
}

static void clip_add(const line_t *l)
{
	if (nclip == clipcap) {
		int cap = clipcap ? clipcap * 2 : 16;
		line_t *p = realloc(clip, cap * sizeof(*p));
		if (!p)
			return;
		clip = p;
		clipcap = cap;
	}
	line_t c = { 0 };
	if (!line_reserve(&c, l->len + 1))
		return;
	memcpy(c.s, l->s, l->len);
	c.len = l->len;
	clip[nclip++] = c;
}

static void paste(void)
{
	for (int i = 0; i < nclip; i++)
		line_insert(cy + i, clip[i].s, clip[i].len);
	if (nclip) {
		cy += nclip;
		cx = 0;
		modified = 1;
	}
}

/* ---------------- find, replace ---------------- */

/* the next match from (y, x); 1 and the position if found */
static int search(const char *s, int y, int x, int *fy, int *fx)
{
	const int n = strlen(s);
	if (!n)
		return 0;
	for (int k = 0; k <= nl; k++) {
		const int li = (y + k) % nl;
		const line_t *l = &L[li];
		for (int i = k == 0 ? x : 0; i + n <= l->len; i++)
			if (!strncasecmp(l->s + i, s, n)) {
				*fy = li;
				*fx = i;
				return 1;
			}
	}
	return 0;
}

static void find_next(int from_next)
{
	int fy, fx;
	if (!find_s[0])
		return;
	if (search(find_s, cy, cx + (from_next ? 1 : 0), &fy, &fx)) {
		if (fy < cy || (fy == cy && fx < cx + from_next))
			snprintf(msg, sizeof(msg), "Search went on from the top");
		cy = fy;
		cx = fx;
		want = dcol(&L[cy], cx);
	} else {
		snprintf(msg, sizeof(msg), "Not found: %s", find_s);
	}
}

static void replace(void)
{
	if (ask("Find: ", find_s, sizeof(find_s)) <= 0)
		return;
	if (ask("Replace with: ", repl_s, sizeof(repl_s)) < 0)
		return;
	const int fl = strlen(find_s), rl = strlen(repl_s);
	int all = 0, count = 0, y = cy, x = cx, wrapped = 0;
	const int sy = cy, sx = cx;
	for (;;) {
		int fy, fx;
		if (!search(find_s, y, x, &fy, &fx))
			break;
		/* stop after one round through the text */
		if (fy < y || (fy == y && fx < x))
			wrapped = 1;
		if (wrapped && (fy > sy || (fy == sy && fx >= sx)))
			break;
		cy = fy;
		cx = fx;
		int k = 'Y';
		if (!all) {
			msg[0] = 0;
			draw();
			k = ask_key(" Replace (Y)es, (N)o, (A)ll, Esc stops? ", "YNA");
			if (!k)
				break;
			if (k == 'A')
				all = 1;
		}
		if (k != 'N') {
			line_t *l = &L[fy];
			if (!line_reserve(l, l->len - fl + rl + 1))
				break;
			memmove(l->s + fx + rl, l->s + fx + fl, l->len - fx - fl);
			memcpy(l->s + fx, repl_s, rl);
			l->len += rl - fl;
			modified = 1;
			count++;
			x = fx + rl;
			if (fy == sy && fx < sx)
				;   /* before the start: the start stays where it was in the text */
		} else {
			x = fx + 1;
		}
		y = fy;
		if (x > L[y].len) {
			y = (y + 1) % nl;
			x = 0;
			if (y == 0)
				wrapped = 1;
		}
	}
	want = dcol(&L[cy], cx);
	snprintf(msg, sizeof(msg), "%d replaced", count);
}

static void go_line(void)
{
	char b[16] = "";
	if (ask("Go to line: ", b, sizeof(b)) <= 0)
		return;
	int n = atoi(b);
	if (n < 1)
		n = 1;
	if (n > nl)
		n = nl;
	cy = n - 1;
	cx = 0;
	want = 0;
	top = cy > text_rows / 2 ? cy - text_rows / 2 : 0;
}

/* ---------------- main ---------------- */

static int quit_ok(void)
{
	if (!modified)
		return 1;
	const int k = ask_key(" Save the changes (Y/N)? Esc goes back ", "YN");
	if (k == 'N')
		return 1;
	if (k == 'Y')
		return do_save();
	return 0;
}

int main(int argc, char **argv)
{
	API->con_size(&cols, &rows);
	if (cols > 512)
		cols = 512;
	if (rows < 5) {
		printf("EDIT: the screen is too small\n");
		return 1;
	}
	text_rows = rows - 2;
	shadow = malloc((size_t)cols * rows * 2);
	if (!shadow) {
		printf("EDIT: not enough memory\n");
		return 1;
	}
	A_TEXT = P4DOS_ATTR(P4DOS_WHITE, P4DOS_BLUE);
	A_BAR = P4DOS_ATTR(P4DOS_BLACK, P4DOS_LIGHTGRAY);
	A_STATUS = P4DOS_ATTR(P4DOS_BLACK, P4DOS_CYAN);
	A_MSG = P4DOS_ATTR(P4DOS_YELLOW, P4DOS_RED);
	A_BOX = P4DOS_ATTR(P4DOS_BLACK, P4DOS_LIGHTGRAY);

	if (argc > 1) {
		if (API->path_full(argv[1], fname, sizeof(fname)) < 0) {
			printf("EDIT: invalid name %s\n", argv[1]);
			return 1;
		}
		int r = load(fname);
		if (r < 0) {
			printf("EDIT: %s: %s\n", fname, API->strerror(-r));
			return 1;
		}
		if (r == 0)
			snprintf(msg, sizeof(msg), "New file %s - F1 for help", fname);
	} else {
		snprintf(msg, sizeof(msg), "F1 for help");
	}
	if (!nl)
		line_insert(0, "", 0);

	const uint8_t old_attr = API->con_getattr();
	API->con_setattr(A_TEXT);
	API->con_clear();
	redraw_all();

	for (;;) {
		draw();
		const int k = API->con_getkey();
		msg[0] = 0;
		const int was_cut = last_cut;
		last_cut = 0;
		line_t *l = &L[cy];
		switch (k) {
		case P4DOS_KEY_UP:
			if (cy > 0) cy--;
			cx = idx_at(&L[cy], want);
			break;
		case P4DOS_KEY_DOWN:
			if (cy < nl - 1) cy++;
			cx = idx_at(&L[cy], want);
			break;
		case P4DOS_KEY_LEFT:
			if (cx > 0) cx--;
			else if (cy > 0) cx = L[--cy].len;
			want = dcol(&L[cy], cx);
			break;
		case P4DOS_KEY_RIGHT:
			if (cx < l->len) cx++;
			else if (cy < nl - 1) cy++, cx = 0;
			want = dcol(&L[cy], cx);
			break;
		case P4DOS_KEY_HOME: {
			/* first to the text, then to the start of the line */
			int ind = 0;
			while (ind < l->len && (l->s[ind] == ' ' || l->s[ind] == '\t'))
				ind++;
			cx = cx == ind ? 0 : ind;
			want = dcol(l, cx);
			break;
		}
		case P4DOS_KEY_END:
			cx = l->len;
			want = dcol(l, cx);
			break;
		case P4DOS_KEY_PGUP:
			cy = cy > text_rows - 1 ? cy - (text_rows - 1) : 0;
			top = top > text_rows - 1 ? top - (text_rows - 1) : 0;
			cx = idx_at(&L[cy], want);
			break;
		case P4DOS_KEY_PGDN:
			cy = cy + text_rows - 1 < nl ? cy + text_rows - 1 : nl - 1;
			if (top + text_rows - 1 < nl - text_rows + 1)
				top += text_rows - 1;
			cx = idx_at(&L[cy], want);
			break;
		case 20:   /* Ctrl+T */
			cy = cx = want = 0;
			break;
		case 2:    /* Ctrl+B */
			cy = nl - 1;
			cx = L[cy].len;
			want = dcol(&L[cy], cx);
			break;
		case P4DOS_KEY_INS:
			insert_mode = !insert_mode;
			break;
		case P4DOS_KEY_ENTER:
			enter();
			want = dcol(&L[cy], cx);
			break;
		case P4DOS_KEY_BACKSPACE:
			backspace();
			want = dcol(&L[cy], cx);
			break;
		case P4DOS_KEY_DEL:
			del();
			break;
		case P4DOS_KEY_F1:
			help();
			break;
		case P4DOS_KEY_F2:
		case 19:   /* Ctrl+S */
			do_save();
			break;
		case P4DOS_KEY_F4:
			save_as();
			break;
		case P4DOS_KEY_ESC:
		case P4DOS_KEY_F10:
		case 17:   /* Ctrl+Q */
			if (quit_ok()) {
				API->con_setattr(old_attr);
				API->con_clear();
				API->con_cursor(1);
				return 0;
			}
			break;
		case 6:    /* Ctrl+F */
			if (ask("Find: ", find_s, sizeof(find_s)) > 0)
				find_next(0);
			break;
		case P4DOS_KEY_F3:
		case 12:   /* Ctrl+L */
			if (!find_s[0] && ask("Find: ", find_s, sizeof(find_s)) <= 0)
				break;
			find_next(1);
			break;
		case 18:   /* Ctrl+R */
			replace();
			break;
		case 7:    /* Ctrl+G */
			go_line();
			break;
		case 25:   /* Ctrl+Y */
			line_delete(cy);
			if (cy >= nl)
				cy = nl - 1;
			cx = idx_at(&L[cy], want);
			modified = 1;
			break;
		case 11:   /* Ctrl+K */
			if (!was_cut)
				clip_clear();
			clip_add(&L[cy]);
			if (nl > 1 || L[0].len) {
				line_delete(cy);
				if (cy >= nl)
					cy = nl - 1;
				modified = 1;
			}
			cx = idx_at(&L[cy], want);
			last_cut = 1;
			snprintf(msg, sizeof(msg), "%d line%s cut - Ctrl+U pastes", nclip, nclip == 1 ? "" : "s");
			break;
		case 4:    /* Ctrl+D */
			clip_clear();
			clip_add(&L[cy]);
			snprintf(msg, sizeof(msg), "Line copied - Ctrl+U pastes");
			break;
		case 21:   /* Ctrl+U */
			paste();
			want = 0;
			break;
		default:
			if (k == P4DOS_KEY_TAB || (k >= 0x20 && k <= 0xFF && k != 0x7F)) {
				insert_char(k);
				want = dcol(&L[cy], cx);
			}
			break;
		}
		if (cx > L[cy].len)
			cx = L[cy].len;
	}
}
