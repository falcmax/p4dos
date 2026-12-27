/*
 * IDE.ELF - P4-DOS C development environment, text mode, in the style of Turbo C.
 *
 *   IDE [file ...] [project.PRJ]
 *
 * An editor for several files with C syntax colours, selection with Shift, clipboard, undo,
 * find and replace; F9 compiles with CC (TinyCC) and lists the messages, Enter on one goes to
 * the line; Ctrl+F9 compiles if needed and runs the program. F10 or Alt+letter opens the menus.
 * The options and the open files are kept in C:\P4DOS\IDE.INI.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "p4dos.h"

P4DOS_PROGRAM(128 * 1024, 0);

#define API p4dos_api
#define MAXBUF 9
#define PATHMAX 260
#define MAXCOLS 512
#define INI_PATH "C:\\P4DOS\\IDE.INI"
#define LOG_PATH "C:\\P4DOS\\IDE.LOG"
#define RSP_PATH "C:\\P4DOS\\IDE.RSP"

#define KEY_ALT_X  0x12D
#define KEY_CTRL_RBRACKET 29

/* ---------------- data ---------------- */

typedef struct {
	char *s;
	int len, cap;
	uint8_t cs;               /* syntax state at the start of the line (cache) */
} line_t;

typedef struct {
	uint8_t ins;              /* 1: text inserted at (y, x); 0: text deleted from there */
	int y, x;
	char *t;
	int n;
	int group;                /* records of one command undo together */
} urec_t;

typedef struct {
	line_t *L;
	int nl, lcap;
	int cy, cx, want, top, left;
	int sel, sy, sx;          /* selection: from the anchor (sy, sx) to the cursor */
	int crlf, final_nl, csyn;
	char fname[PATHMAX];
	urec_t *u;
	int nu, ucap, upos, saved, merge;
	int hl_valid;             /* lines [0, hl_valid) have a valid cs */
} buf_t;

typedef struct {
	char *text;
	char file[PATHMAX];
	int line, kind;           /* kind: 0 text, 1 warning, 2 error */
} msg_t;

static buf_t *bufs[MAXBUF];
static int nbuf, cur;
#define B (bufs[cur])

static int cols, rows, ey0 = 2, eh, my, mh, gw;
static uint8_t *shadow;   /* what the screen shows: char, attr per cell */
static uint8_t *back;     /* what the IDE drew since: flush() sends the cells that differ */
static char msg[400];
static int edit_gen, ugroup, gdepth, gseq, typing;
static int insert_mode = 1;

/* options */
static int tabw = 4, opt_ln = 1, opt_case = 0, opt_tabs = 1, opt_autoind = 1, ide_mode = -1;
static char cc_opts[200], run_args[200];

static char find_s[128], repl_s[128];
static char *clipb;
static int clipn, clip_line;
static char comspec[PATHMAX], cc_path[PATHMAX];

/* project */
static char proj[PATHMAX];

/* messages */
static msg_t *M;
static int nm, mcap, msel = -1, mtop, show_msgs, focus_msgs, mark_gen = -1;
static int built_gen = -1, built_ok;
static char built_target[PATHMAX];

/* mouse (API 7) */
static p4dos_mouse_t mev;
static int dragging, tab_x0[MAXBUF], tab_x1[MAXBUF];

/* a key; for P4DOS_KEY_MOUSE mev has the event */
static void flush(void);

static int getkey(void)
{
	flush();
	const int k = API->con_getkey();
	if (k == P4DOS_KEY_MOUSE) {
		mev.size = sizeof(mev);
		API->mouse_event(&mev);
	}
	return k;
}

/* a key or a mouse click; movements and releases are skipped */
static int anykey(void)
{
	for (;;) {
		const int k = getkey();
		if (k != P4DOS_KEY_MOUSE || mev.type == P4DOS_MOUSE_EV_DOWN)
			return k;
	}
}

static uint8_t A_MENU, A_MENUHOT, A_MENUSEL, A_MENUSELHOT, A_TAB, A_TABACT, A_STATUS, A_STATUSHOT,
	A_MSG, A_GUTTER, A_GUTTERCUR, A_SEL, A_ERRLINE, A_PLAIN, A_BOX, A_BOXHOT, A_BOXSEL, A_FIELD,
	A_MSGBAR, A_MSGBARF, A_MTEXT, A_MWARN, A_MERR, A_MSEL;
enum { H_TEXT, H_KEY, H_COMMENT, H_PRE, H_STR, H_NUM, H_PUNCT, H_N };
static uint8_t hl_attr[H_N];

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

static int lines_reserve(buf_t *b, int n)
{
	if (n <= b->lcap)
		return 1;
	int cap = b->lcap ? b->lcap * 2 : 256;
	while (cap < n)
		cap *= 2;
	line_t *p = realloc(b->L, cap * sizeof(*p));
	if (!p)
		return 0;
	memset(p + b->lcap, 0, (cap - b->lcap) * sizeof(*p));
	b->L = p;
	b->lcap = cap;
	return 1;
}

static int line_insert(buf_t *b, int at, const char *s, int len)
{
	if (!lines_reserve(b, b->nl + 1))
		return 0;
	line_t l = { 0 };
	if (!line_reserve(&l, len + 1))
		return 0;
	memcpy(l.s, s, len);
	l.len = len;
	memmove(&b->L[at + 1], &b->L[at], (b->nl - at) * sizeof(line_t));
	b->L[at] = l;
	b->nl++;
	return 1;
}

/* removes lines [at, at + n) */
static void lines_remove(buf_t *b, int at, int n)
{
	for (int i = at; i < at + n; i++)
		free(b->L[i].s);
	memmove(&b->L[at], &b->L[at + n], (b->nl - at - n) * sizeof(line_t));
	b->nl -= n;
	memset(&b->L[b->nl], 0, n * sizeof(line_t));
}

static int dcol(const line_t *l, int i)
{
	int c = 0;
	for (int k = 0; k < i && k < l->len; k++)
		c = l->s[k] == '\t' ? (c / tabw + 1) * tabw : c + 1;
	return c;
}

static int idx_at(const line_t *l, int col)
{
	int c = 0, k = 0;
	for (; k < l->len; k++) {
		const int n = l->s[k] == '\t' ? (c / tabw + 1) * tabw : c + 1;
		if (n > col)
			break;
		c = n;
	}
	return k;
}

static int indent_of(const line_t *l)
{
	int i = 0;
	while (i < l->len && (l->s[i] == ' ' || l->s[i] == '\t'))
		i++;
	return i;
}

/* ---------------- text changes and undo ---------------- */

static void hl_dirty(buf_t *b, int y)
{
	if (b->hl_valid > y + 1)
		b->hl_valid = y + 1;
}

/* inserts t (n bytes, may contain '\n') at (y, x); *ey, *ex: the end */
static int raw_insert(buf_t *b, int y, int x, const char *t, int n, int *ey, int *ex)
{
	hl_dirty(b, y);
	edit_gen++;
	line_t *l = &b->L[y];
	const char *nlp = memchr(t, '\n', n);
	if (!nlp) {
		if (!line_reserve(l, l->len + n + 1))
			return 0;
		memmove(l->s + x + n, l->s + x, l->len - x);
		memcpy(l->s + x, t, n);
		l->len += n;
		*ey = y;
		*ex = x + n;
		return 1;
	}
	const int tail = l->len - x;
	char *ts = malloc(tail + 1);
	if (!ts)
		return 0;
	memcpy(ts, l->s + x, tail);
	const int first = nlp - t;
	if (!line_reserve(l, x + first + 1)) {
		free(ts);
		return 0;
	}
	memcpy(l->s + x, t, first);
	l->len = x + first;
	int yy = y;
	const char *p = nlp + 1, *end = t + n;
	for (;;) {
		const char *q = memchr(p, '\n', end - p);
		const int seg = q ? q - p : end - p;
		if (!line_insert(b, yy + 1, p, seg))
			break;
		yy++;
		if (!q)
			break;
		p = q + 1;
	}
	line_t *ll = &b->L[yy];
	*ey = yy;
	*ex = ll->len;
	if (line_reserve(ll, ll->len + tail + 1)) {
		memcpy(ll->s + ll->len, ts, tail);
		ll->len += tail;
	}
	free(ts);
	return 1;
}

static char *raw_get(buf_t *b, int y1, int x1, int y2, int x2, int *n)
{
	int sz = 0;
	for (int y = y1; y <= y2; y++) {
		const int a = y == y1 ? x1 : 0, e = y == y2 ? x2 : b->L[y].len;
		sz += e - a + (y < y2);
	}
	char *t = malloc(sz + 1);
	if (!t)
		return NULL;
	int k = 0;
	for (int y = y1; y <= y2; y++) {
		const int a = y == y1 ? x1 : 0, e = y == y2 ? x2 : b->L[y].len;
		memcpy(t + k, b->L[y].s + a, e - a);
		k += e - a;
		if (y < y2)
			t[k++] = '\n';
	}
	t[k] = 0;
	*n = k;
	return t;
}

static void raw_delete(buf_t *b, int y1, int x1, int y2, int x2)
{
	hl_dirty(b, y1);
	edit_gen++;
	line_t *l = &b->L[y1];
	if (y1 == y2) {
		memmove(l->s + x1, l->s + x2, l->len - x2);
		l->len -= x2 - x1;
		return;
	}
	line_t *e = &b->L[y2];
	const int tail = e->len - x2;
	if (!line_reserve(l, x1 + tail + 1))
		return;
	e = &b->L[y2];
	memcpy(l->s + x1, e->s + x2, tail);
	l->len = x1 + tail;
	lines_remove(b, y1 + 1, y2 - y1);
}

static void end_of(const urec_t *r, int *ey, int *ex)
{
	int y = r->y, last = -1;
	for (int i = 0; i < r->n; i++)
		if (r->t[i] == '\n') {
			y++;
			last = i;
		}
	*ey = y;
	*ex = last < 0 ? r->x + r->n : r->n - last - 1;
}

static void g_begin(void)
{
	if (!gdepth++)
		ugroup = ++gseq;
}

static void g_end(void)
{
	if (!--gdepth)
		ugroup = 0;
}

static void u_push(buf_t *b, int ins, int y, int x, const char *t, int n)
{
	/* typing: the character joins the last record */
	if (ins && n == 1 && t[0] != '\n' && !ugroup && b->merge && b->upos == b->nu && b->nu &&
	    b->saved != b->upos) {
		urec_t *r = &b->u[b->nu - 1];
		if (r->ins && r->y == y && r->x + r->n == x && !memchr(r->t, '\n', r->n)) {
			char *p = realloc(r->t, r->n + 1);
			if (p) {
				p[r->n++] = t[0];
				r->t = p;
				return;
			}
		}
	}
	for (int i = b->upos; i < b->nu; i++)
		free(b->u[i].t);
	b->nu = b->upos;
	if (b->saved > b->nu)
		b->saved = -1;
	if (b->nu == b->ucap) {
		if (b->ucap >= 20000) {
			/* forget the oldest */
			for (int i = 0; i < 2000; i++)
				free(b->u[i].t);
			memmove(b->u, b->u + 2000, (b->nu - 2000) * sizeof(urec_t));
			b->nu -= 2000;
			b->saved = b->saved >= 2000 ? b->saved - 2000 : -1;
		} else {
			const int cap = b->ucap ? b->ucap * 2 : 256;
			urec_t *p = realloc(b->u, cap * sizeof(urec_t));
			if (!p)
				return;
			b->u = p;
			b->ucap = cap;
		}
	}
	urec_t r = { (uint8_t)ins, y, x, malloc(n + 1), n, ugroup ? ugroup : ++gseq };
	if (!r.t)
		return;
	memcpy(r.t, t, n);
	b->u[b->nu++] = r;
	b->upos = b->nu;
}

static void ed_insert(buf_t *b, int y, int x, const char *t, int n, int *ey, int *ex)
{
	if (!n) {
		*ey = y;
		*ex = x;
		return;
	}
	u_push(b, 1, y, x, t, n);
	raw_insert(b, y, x, t, n, ey, ex);
}

static void ed_delete(buf_t *b, int y1, int x1, int y2, int x2)
{
	if (y1 == y2 && x1 == x2)
		return;
	int n;
	char *t = raw_get(b, y1, x1, y2, x2, &n);
	if (!t)
		return;
	u_push(b, 0, y1, x1, t, n);
	free(t);
	raw_delete(b, y1, x1, y2, x2);
}

static int modified(const buf_t *b)
{
	return b->upos != b->saved;
}

static void undo(buf_t *b)
{
	if (!b->upos) {
		snprintf(msg, sizeof(msg), "Nothing to undo");
		return;
	}
	const int g = b->u[b->upos - 1].group;
	while (b->upos > 0 && b->u[b->upos - 1].group == g) {
		urec_t *r = &b->u[--b->upos];
		int ey, ex;
		if (r->ins) {
			end_of(r, &ey, &ex);
			raw_delete(b, r->y, r->x, ey, ex);
			b->cy = r->y;
			b->cx = r->x;
		} else {
			raw_insert(b, r->y, r->x, r->t, r->n, &ey, &ex);
			b->cy = ey;
			b->cx = ex;
		}
	}
	b->sel = 0;
	b->want = dcol(&b->L[b->cy], b->cx);
}

static void redo(buf_t *b)
{
	if (b->upos == b->nu) {
		snprintf(msg, sizeof(msg), "Nothing to redo");
		return;
	}
	const int g = b->u[b->upos].group;
	while (b->upos < b->nu && b->u[b->upos].group == g) {
		urec_t *r = &b->u[b->upos++];
		int ey, ex;
		if (r->ins) {
			raw_insert(b, r->y, r->x, r->t, r->n, &ey, &ex);
			b->cy = ey;
			b->cx = ex;
		} else {
			end_of(r, &ey, &ex);
			raw_delete(b, r->y, r->x, ey, ex);
			b->cy = r->y;
			b->cx = r->x;
		}
	}
	b->sel = 0;
	b->want = dcol(&b->L[b->cy], b->cx);
}

/* ---------------- selection ---------------- */

static int sel_range(const buf_t *b, int *y1, int *x1, int *y2, int *x2)
{
	if (!b->sel)
		return 0;
	if (b->sy < b->cy || (b->sy == b->cy && b->sx < b->cx)) {
		*y1 = b->sy; *x1 = b->sx; *y2 = b->cy; *x2 = b->cx;
	} else {
		*y1 = b->cy; *x1 = b->cx; *y2 = b->sy; *x2 = b->sx;
	}
	return !(*y1 == *y2 && *x1 == *x2);
}

static int del_sel(buf_t *b)
{
	int y1, x1, y2, x2;
	if (!sel_range(b, &y1, &x1, &y2, &x2)) {
		b->sel = 0;
		return 0;
	}
	ed_delete(b, y1, x1, y2, x2);
	b->cy = y1;
	b->cx = x1;
	b->sel = 0;
	return 1;
}

/* ---------------- buffers and files ---------------- */

static int is_c_name(const char *n)
{
	const char *e = strrchr(n, '.');
	if (!e)
		return 0;
	static const char *x[] = { ".C", ".H", ".CPP", ".CC", ".HPP", ".CXX", ".S", ".INC" };
	for (unsigned i = 0; i < sizeof(x) / sizeof(x[0]); i++)
		if (!strcasecmp(e, x[i]))
			return 1;
	return 0;
}

static const char *base_name(const char *p)
{
	const char *s = strrchr(p, '\\');
	return s ? s + 1 : p;
}

static buf_t *buf_new(void)
{
	buf_t *b = calloc(1, sizeof(buf_t));
	if (!b)
		return NULL;
	b->crlf = 1;
	b->final_nl = 1;
	line_insert(b, 0, "", 0);
	if (!b->nl) {
		free(b);
		return NULL;
	}
	return b;
}

static void buf_free(buf_t *b)
{
	for (int i = 0; i < b->nl; i++)
		free(b->L[i].s);
	free(b->L);
	for (int i = 0; i < b->nu; i++)
		free(b->u[i].t);
	free(b->u);
	free(b);
}

/* 1 loaded, 0 the file does not exist, < 0 error */
static int buf_load(buf_t *b, const char *path)
{
	p4dos_stat_t st = { .size = sizeof(st) };
	if (API->f_stat(path, &st) < 0)
		return 0;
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
	if (got && buf[got - 1] == 0x1A)
		got--;
	int has_cr = 0, has_lf = 0;
	lines_remove(b, 0, b->nl);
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
			if (i == got && s == got && b->nl > 0)
				break;
			if (!line_insert(b, b->nl, buf + s, e - s)) {
				free(buf);
				return -P4DOS_ENOMEM;
			}
			s = i + 1;
		}
	}
	if (!b->nl)
		line_insert(b, 0, "", 0);
	b->final_nl = got == 0 || buf[got - 1] == '\n';
	b->crlf = has_lf ? has_cr : 1;
	free(buf);
	b->hl_valid = 0;
	return 1;
}

static int buf_save(buf_t *b, const char *path)
{
	int fd = API->f_open(path, P4DOS_O_WRONLY | P4DOS_O_CREAT | P4DOS_O_TRUNC);
	if (fd < 0)
		return fd;
	const char *eol = b->crlf ? "\r\n" : "\n";
	const int el = b->crlf ? 2 : 1;
	const int bsz = 32 * 1024;
	char *o = malloc(bsz);
	int bn = 0, r = o ? 0 : -P4DOS_ENOMEM;
	for (int i = 0; i < b->nl && r == 0; i++) {
		const int parts = i == b->nl - 1 && !b->final_nl ? 1 : 2;
		for (int p = 0; p < parts && r == 0; p++) {
			const char *s = p ? eol : b->L[i].s;
			int n = p ? el : b->L[i].len;
			while (n > 0 && r == 0) {
				int c = bsz - bn < n ? bsz - bn : n;
				memcpy(o + bn, s, c);
				bn += c;
				s += c;
				n -= c;
				if (bn == bsz) {
					if (API->f_write(fd, o, bn) != bn)
						r = -P4DOS_ENOSPC;
					bn = 0;
				}
			}
		}
	}
	if (r == 0 && bn && API->f_write(fd, o, bn) != bn)
		r = -P4DOS_ENOSPC;
	free(o);
	const int c = API->f_close(fd);
	return r ? r : c;
}

static int find_buf(const char *full)
{
	for (int i = 0; i < nbuf; i++)
		if (!strcasecmp(bufs[i]->fname, full))
			return i;
	return -1;
}

/* opens (or switches to) a file; returns its index or -1 */
static int open_file(const char *path)
{
	char full[PATHMAX];
	if (API->path_full(path, full, sizeof(full)) < 0) {
		snprintf(msg, sizeof(msg), "Invalid name: %s", path);
		return -1;
	}
	int i = find_buf(full);
	if (i >= 0) {
		cur = i;
		return i;
	}
	/* an empty untitled buffer is replaced */
	int reuse = -1;
	if (nbuf && !B->fname[0] && !modified(B) && B->nl == 1 && !B->L[0].len)
		reuse = cur;
	if (reuse < 0 && nbuf == MAXBUF) {
		snprintf(msg, sizeof(msg), "Too many files open (%d): close one with Alt+F3", MAXBUF);
		return -1;
	}
	buf_t *b = buf_new();
	if (!b) {
		snprintf(msg, sizeof(msg), "Not enough memory");
		return -1;
	}
	const int r = buf_load(b, full);
	if (r < 0) {
		snprintf(msg, sizeof(msg), "%s: %s", full, API->strerror(-r));
		buf_free(b);
		return -1;
	}
	if (r == 0)
		snprintf(msg, sizeof(msg), "New file %s", full);
	snprintf(b->fname, sizeof(b->fname), "%s", full);
	b->csyn = is_c_name(full);
	if (reuse >= 0) {
		buf_free(bufs[reuse]);
		bufs[reuse] = b;
		cur = reuse;
	} else {
		bufs[nbuf] = b;
		cur = nbuf++;
	}
	return cur;
}

static void new_file(void)
{
	if (nbuf == MAXBUF) {
		snprintf(msg, sizeof(msg), "Too many files open (%d)", MAXBUF);
		return;
	}
	buf_t *b = buf_new();
	if (!b)
		return;
	bufs[nbuf] = b;
	cur = nbuf++;
}

/* ---------------- screen ---------------- */

static void redraw_all(void)
{
	memset(shadow, 0xFF, (size_t)cols * rows * 2);
}

static void layout(void)
{
	int c, r;
	API->con_size(&c, &r);
	if (c > MAXCOLS)
		c = MAXCOLS;
	if (c != cols || r != rows || !shadow) {
		cols = c;
		rows = r;
		free(shadow);
		free(back);
		shadow = malloc((size_t)cols * rows * 2);
		back = malloc((size_t)cols * rows * 2);
		if (back)
			for (size_t i = 0; i < (size_t)cols * rows; i++) {
				back[i * 2] = ' ';
				back[i * 2 + 1] = A_PLAIN;
			}
		redraw_all();
	}
	mh = show_msgs ? (rows >= 40 ? 10 : 5) : 0;
	eh = rows - 3 - (show_msgs ? mh + 1 : 0);
	if (eh < 2) {
		show_msgs = focus_msgs = 0;
		mh = 0;
		eh = rows - 3;
	}
	my = ey0 + eh;
}

static void put_row(int x0, int y, const char *text, const uint8_t *attr, int n)
{
	if (y < 0 || y >= rows || x0 >= cols)
		return;
	if (x0 + n > cols)
		n = cols - x0;
	/* the last cell of the screen is left alone: writing it could scroll */
	if (y == rows - 1 && x0 + n > cols - 1)
		n = cols - 1 - x0;
	if (!back)
		return;
	uint8_t *bk = back + ((size_t)y * cols + x0) * 2;
	for (int x = 0; x < n; x++) {
		bk[x * 2] = (uint8_t)text[x];
		bk[x * 2 + 1] = attr[x];
	}
}

/* forgets what was drawn and not shown: the screen is about to be the program's */
static void discard(void)
{
	if (shadow && back)
		memcpy(back, shadow, (size_t)cols * rows * 2);
}

/* Sends to the screen the cells drawn since the last time that differ from what it shows.
 * Drawing goes to `back` only, so a box drawn over the editor, cleared and filled again
 * never shows its intermediate states (no flicker). Called before waiting for a key. */
static void flush(void)
{
	if (!shadow || !back)
		return;
	int cx, cy;
	API->con_getxy(&cx, &cy);
	const uint8_t ca = API->con_getattr();
	int moved = 0;
	char txt[MAXCOLS];
	for (int y = 0; y < rows; y++) {
		uint8_t *sh = shadow + (size_t)y * cols * 2, *bk = back + (size_t)y * cols * 2;
		const int n = y == rows - 1 ? cols - 1 : cols;   /* the last cell could scroll */
		int x = 0;
		while (x < n) {
			if (sh[x * 2] == bk[x * 2] && sh[x * 2 + 1] == bk[x * 2 + 1]) {
				x++;
				continue;
			}
			const uint8_t a = bk[x * 2 + 1];
			int e = x;
			while (e < n && bk[e * 2 + 1] == a && (sh[e * 2] != bk[e * 2] || sh[e * 2 + 1] != a)) {
				txt[e - x] = (char)bk[e * 2];
				sh[e * 2] = bk[e * 2];
				sh[e * 2 + 1] = a;
				e++;
			}
			API->con_gotoxy(x, y);
			API->con_setattr(a);
			API->con_write(txt, e - x);
			moved = 1;
			x = e;
		}
	}
	if (moved) {
		API->con_gotoxy(cx, cy);
		API->con_setattr(ca);
	}
}

static char rowc[MAXCOLS];
static uint8_t rowa[MAXCOLS];

static void row_fill(int n, char c, uint8_t a)
{
	for (int i = 0; i < n && i < MAXCOLS; i++) {
		rowc[i] = c;
		rowa[i] = a;
	}
}

/* writes s at rowc[x] with attribute a; '~' toggles the hot attribute h. Returns the end. */
static int row_str(int x, const char *s, uint8_t a, uint8_t h)
{
	int hot = 0;
	for (; *s && x < MAXCOLS; s++) {
		if (*s == '~' && h) {
			hot = !hot;
			continue;
		}
		rowc[x] = *s;
		rowa[x] = hot ? h : a;
		x++;
	}
	return x;
}

static unsigned char shown(unsigned char c)
{
	return (c == 0 || c == 7 || c == 8 || c == 9 || c == 10 || c == 13 || c == 27) ? '.' : c;
}

/* ---------------- syntax colours ---------------- */

static const char *kw[] = {
	"NULL", "_Bool", "_Static_assert", "auto", "bool", "break", "case", "char", "const", "continue",
	"default", "do", "double", "else", "enum", "extern", "false", "float", "for", "goto", "if",
	"inline", "int", "int16_t", "int32_t", "int64_t", "int8_t", "long", "register", "restrict",
	"return", "short", "signed", "size_t", "sizeof", "static", "struct", "switch", "true",
	"typedef", "uint16_t", "uint32_t", "uint64_t", "uint8_t", "union", "unsigned", "void",
	"volatile", "while",
};

static int is_kw(const char *s, int n)
{
	for (unsigned i = 0; i < sizeof(kw) / sizeof(kw[0]); i++)
		if (kw[i][0] == s[0] && (int)strlen(kw[i]) == n && !memcmp(kw[i], s, n))
			return 1;
	return 0;
}

static int find2(const char *s, int i, int n, char a, char b)
{
	for (; i + 1 < n; i++)
		if (s[i] == a && s[i + 1] == b)
			return i;
	return -1;
}

#define ISAL(c) (isalpha((unsigned char)(c)) || (c) == '_')
#define ISALN(c) (isalnum((unsigned char)(c)) || (c) == '_')

/* colours line l (a may be NULL) from state st: 0 code, 1 in a comment, 2 a continued
 * preprocessor line. Returns the state at the end. */
static int hl_line(const line_t *l, int st, uint8_t *a)
{
	const char *s = l->s;
	const int n = l->len;
	int i = 0;
#define MARK(f, t, c) do { if (a) for (int k_ = (f); k_ < (t); k_++) a[k_] = (c); } while (0)
	if (st == 1) {
		const int j = find2(s, 0, n, '*', '/');
		if (j < 0) {
			MARK(0, n, H_COMMENT);
			return 1;
		}
		MARK(0, j + 2, H_COMMENT);
		i = j + 2;
	}
	int pre = st == 2;
	if (!pre) {
		const int j = indent_of(l);
		if (j < n && s[j] == '#' && i <= j)
			pre = 1;
	}
	while (i < n) {
		const char c = s[i];
		if (c == '/' && i + 1 < n && s[i + 1] == '/') {
			MARK(i, n, H_COMMENT);
			i = n;
			break;
		}
		if (c == '/' && i + 1 < n && s[i + 1] == '*') {
			const int j = find2(s, i + 2, n, '*', '/');
			if (j < 0) {
				MARK(i, n, H_COMMENT);
				return 1;
			}
			MARK(i, j + 2, H_COMMENT);
			i = j + 2;
			continue;
		}
		if (c == '"' || c == '\'') {
			int j = i + 1;
			while (j < n && s[j] != c) {
				if (s[j] == '\\')
					j++;
				j++;
			}
			if (j < n)
				j++;
			if (j > n)
				j = n;
			MARK(i, j, H_STR);
			i = j;
			continue;
		}
		if (pre) {
			MARK(i, i + 1, H_PRE);
			i++;
			continue;
		}
		if (isdigit((unsigned char)c) || (c == '.' && i + 1 < n && isdigit((unsigned char)s[i + 1]))) {
			int j = i + 1;
			while (j < n && (ISALN(s[j]) || s[j] == '.' ||
			                 ((s[j] == '+' || s[j] == '-') && strchr("eEpP", s[j - 1]))))
				j++;
			MARK(i, j, H_NUM);
			i = j;
			continue;
		}
		if (ISAL(c)) {
			int j = i + 1;
			while (j < n && ISALN(s[j]))
				j++;
			MARK(i, j, is_kw(s + i, j - i) ? H_KEY : H_TEXT);
			i = j;
			continue;
		}
		MARK(i, i + 1, (c == ' ' || c == '\t') ? H_TEXT : H_PUNCT);
		i++;
	}
	return pre && n && s[n - 1] == '\\' ? 2 : 0;
#undef MARK
}

static void hl_upto(buf_t *b, int y)
{
	if (b->hl_valid == 0) {
		b->L[0].cs = 0;
		b->hl_valid = 1;
	}
	while (b->hl_valid <= y && b->hl_valid < b->nl) {
		const int i = b->hl_valid;
		b->L[i].cs = (uint8_t)hl_line(&b->L[i - 1], b->L[i - 1].cs, NULL);
		b->hl_valid++;
	}
}

/* ---------------- drawing ---------------- */

static const char *menu_names[] = { "~F~ile", "~E~dit", "~S~earch", "~C~ompile", "~R~un", "~O~ptions", "~W~indow", "~H~elp" };
#define NMENU 8
static int menu_x[NMENU];

static void draw_menubar(int active)
{
	row_fill(cols, ' ', A_MENU);
	int x = 1;
	for (int i = 0; i < NMENU; i++) {
		menu_x[i] = x;
		const uint8_t a = i == active ? A_MENUSEL : A_MENU, h = i == active ? A_MENUSELHOT : A_MENUHOT;
		x = row_str(x, " ", a, 0);
		x = row_str(x, menu_names[i], a, h);
		x = row_str(x, " ", a, 0);
	}
	char r[64];
	snprintf(r, sizeof(r), "%s ", proj[0] ? base_name(proj) : "");
	const int rl = strlen(r);
	if (x + rl < cols)
		row_str(cols - rl, r, A_MENU, 0);
	put_row(0, 0, rowc, rowa, cols);
}

static void draw_tabs(void)
{
	row_fill(cols, ' ', A_TAB);
	int x = 0;
	for (int i = 0; i < nbuf && x < cols; i++) {
		char t[80];
		snprintf(t, sizeof(t), " %d %.40s%s ", i + 1, bufs[i]->fname[0] ? base_name(bufs[i]->fname) : "UNTITLED",
		         modified(bufs[i]) ? "*" : "");
		tab_x0[i] = x;
		x = row_str(x, t, i == cur ? A_TABACT : A_TAB, 0);
		tab_x1[i] = x;
		if (x < cols)
			x = row_str(x, " ", A_TAB, 0);
	}
	put_row(0, 1, rowc, rowa, cols);
}

static uint8_t *la;
static int lacap;

static void scroll_to_cursor(void)
{
	buf_t *b = B;
	if (b->cy < b->top)
		b->top = b->cy;
	if (b->cy >= b->top + eh)
		b->top = b->cy - eh + 1;
	if (b->top < 0)
		b->top = 0;
	const int tw = cols - gw;
	const int ccol = dcol(&b->L[b->cy], b->cx);
	if (ccol < b->left)
		b->left = ccol;
	if (ccol >= b->left + tw)
		b->left = ccol - tw + 1;
}

static void draw_text(void)
{
	buf_t *b = B;
	int sy1 = 0, sx1 = 0, sy2 = 0, sx2 = 0;
	const int hs = sel_range(b, &sy1, &sx1, &sy2, &sx2);
	int err_line = -1;
	if (msel >= 0 && msel < nm && mark_gen == edit_gen && M[msel].line > 0 && !strcasecmp(M[msel].file, b->fname))
		err_line = M[msel].line - 1;
	if (b->csyn)
		hl_upto(b, b->top + eh);
	const int tw = cols - gw;
	for (int y = 0; y < eh; y++) {
		const int li = b->top + y;
		row_fill(cols, ' ', b->csyn ? hl_attr[H_TEXT] : A_PLAIN);
		if (gw) {
			if (li < b->nl) {
				char g[16];
				snprintf(g, sizeof(g), "%*d ", gw - 1, li + 1);
				row_str(0, g, li == b->cy ? A_GUTTERCUR : A_GUTTER, 0);
			} else {
				for (int i = 0; i < gw; i++)
					rowa[i] = A_GUTTER;
			}
		}
		if (li < b->nl) {
			const line_t *l = &b->L[li];
			if (l->len > lacap) {
				uint8_t *p = realloc(la, l->len + 64);
				if (p) {
					la = p;
					lacap = l->len + 64;
				}
			}
			const int colour = b->csyn && l->len <= lacap;
			if (colour)
				hl_line(l, l->cs, la);
			int c = 0, k;
			for (k = 0; k < l->len && c < b->left + tw; k++) {
				const int w = l->s[k] == '\t' ? (c / tabw + 1) * tabw - c : 1;
				uint8_t at = colour ? hl_attr[la[k]] : A_PLAIN;
				if (li == err_line)
					at = A_ERRLINE;
				if (hs && (li > sy1 || (li == sy1 && k >= sx1)) && (li < sy2 || (li == sy2 && k < sx2)))
					at = A_SEL;
				for (int q = 0; q < w; q++, c++)
					if (c >= b->left && c < b->left + tw) {
						rowc[gw + c - b->left] = l->s[k] == '\t' ? ' ' : (char)shown((unsigned char)l->s[k]);
						rowa[gw + c - b->left] = at;
					}
			}
			/* the end of a line inside the selection */
			if (hs && k == l->len && li >= sy1 && li < sy2 && c >= b->left && c < b->left + tw)
				rowa[gw + c - b->left] = A_SEL;
			if (li == err_line)
				for (int x = gw; x < cols; x++)
					if (rowa[x] != A_SEL)
						rowa[x] = A_ERRLINE;
		}
		put_row(0, ey0 + y, rowc, rowa, cols);
	}
}

static void draw_msgs(void)
{
	row_fill(cols, (char)0xC4, focus_msgs ? A_MSGBARF : A_MSGBAR);
	row_str(1, focus_msgs ? " Messages (F6 back to the editor, Enter goes to the line) " : " Messages (F6) ",
	        focus_msgs ? A_MSGBARF : A_MSGBAR, 0);
	put_row(0, my, rowc, rowa, cols);
	if (msel >= 0) {
		if (msel < mtop)
			mtop = msel;
		if (msel >= mtop + mh)
			mtop = msel - mh + 1;
	}
	for (int y = 0; y < mh; y++) {
		const int i = mtop + y;
		row_fill(cols, ' ', A_MTEXT);
		if (i < nm) {
			uint8_t a = M[i].kind == 2 ? A_MERR : M[i].kind == 1 ? A_MWARN : A_MTEXT;
			if (i == msel && focus_msgs)
				a = A_MSEL;
			else if (i == msel)
				a = (uint8_t)((a & 0x0F) | (P4DOS_BLUE << 4));
			row_fill(cols, ' ', a);
			int x = 1;
			for (const char *s = M[i].text; *s && x < cols; s++)
				rowc[x++] = *s == '\t' ? ' ' : (char)shown((unsigned char)*s);
		}
		put_row(0, my + 1 + y, rowc, rowa, cols);
	}
}

static const struct {
	const char *t;
	int key;
} st_items[] = {
	{ "~F1~ Help", P4DOS_KEY_F1 }, { "~F2~ Save", P4DOS_KEY_F2 }, { "~F3~ Next", P4DOS_KEY_F3 },
	{ "~F9~ Compile", P4DOS_KEY_F9 }, { "~^F9~ Run", P4DOS_KEY_CTRL_F(9) }, { "~F10~ Menu", P4DOS_KEY_F10 },
	{ "~Alt+X~ Exit", KEY_ALT_X },
};
#define NST (int)(sizeof(st_items) / sizeof(st_items[0]))
static int st_x0[NST], st_x1[NST];

static void draw_status(void)
{
	if (msg[0]) {
		row_fill(cols, ' ', A_MSG);
		row_str(1, msg, A_MSG, 0);
		for (int i = 0; i < NST; i++)
			st_x0[i] = st_x1[i] = -1;
	} else {
		row_fill(cols, ' ', A_STATUS);
		int x = 1;
		for (int i = 0; i < NST; i++) {
			st_x0[i] = x;
			x = row_str(x, st_items[i].t, A_STATUS, A_STATUSHOT);
			st_x1[i] = x;
			x += 2;
		}
		char pos[64];
		const buf_t *b = B;
		snprintf(pos, sizeof(pos), "%s %s %d:%d ", b->crlf ? "" : "LF", insert_mode ? "INS" : "OVR", b->cy + 1,
		         dcol(&b->L[b->cy], b->cx) + 1);
		const int pl = strlen(pos);
		if (x + pl < cols)
			row_str(cols - 1 - pl, pos, A_STATUS, 0);
	}
	put_row(0, rows - 1, rowc, rowa, cols);
}

static void draw(void)
{
	layout();
	gw = 0;
	if (opt_ln) {
		gw = 1;
		for (int n = B->nl; n; n /= 10)
			gw++;
		if (gw < 4)
			gw = 4;
		if (gw > cols / 2)
			gw = 0;
	}
	scroll_to_cursor();
	draw_menubar(-1);
	draw_tabs();
	draw_text();
	if (show_msgs)
		draw_msgs();
	draw_status();
	if (focus_msgs) {
		API->con_cursor(0);
	} else {
		API->con_gotoxy(gw + dcol(&B->L[B->cy], B->cx) - B->left, ey0 + B->cy - B->top);
		API->con_setattr(B->csyn ? hl_attr[H_TEXT] : A_PLAIN);
		API->con_cursor(1);
	}
}

/* ---------------- boxes and questions ---------------- */

static void box(int x, int y, int w, int h, uint8_t a, const char *title)
{
	for (int r = 0; r < h; r++) {
		char c = ' ', l = (char)0xBA, rr = (char)0xBA;
		if (r == 0) {
			c = (char)0xCD; l = (char)0xC9; rr = (char)0xBB;
		} else if (r == h - 1) {
			c = (char)0xCD; l = (char)0xC8; rr = (char)0xBC;
		}
		row_fill(w, c, a);
		rowc[0] = l;
		rowc[w - 1] = rr;
		if (r == 0 && title && *title) {
			char t[100];
			snprintf(t, sizeof(t), " %s ", title);
			const int tl = strlen(t);
			if (tl < w - 2)
				row_str((w - tl) / 2, t, a, 0);
		}
		put_row(x, y + r, rowc, rowa, w);
	}
}

static void box_text(int x, int y, int w, const char *s, uint8_t a)
{
	row_fill(w, ' ', a);
	for (int i = 0; s[i] && i < w; i++)
		rowc[i] = s[i];
	put_row(x, y, rowc, rowa, w);
}

/* text lines separated by \n in a box; keys: allowed answers (upper case), "" any key.
 * Returns the key, 0 for Esc. */
static int ask_box(const char *title, const char *text, const char *keys)
{
	const char *ls[24];
	int n = 0, w = title ? (int)strlen(title) + 6 : 10;
	static char tb[1024];
	snprintf(tb, sizeof(tb), "%s", text);
	for (char *p = tb; p && n < 24;) {
		ls[n++] = p;
		char *q = strchr(p, '\n');
		if (q)
			*q++ = 0;
		p = q;
	}
	for (int i = 0; i < n; i++)
		if ((int)strlen(ls[i]) + 4 > w)
			w = strlen(ls[i]) + 4;
	if (w > cols - 2)
		w = cols - 2;
	const int h = n + 2, x = (cols - w) / 2, y = (rows - h) / 2;
	box(x, y, w, h, A_BOX, title);
	for (int i = 0; i < n; i++)
		box_text(x + 2, y + 1 + i, w - 4, ls[i], A_BOX);
	API->con_cursor(0);
	for (;;) {
		const int k = getkey();
		if (k == P4DOS_KEY_MOUSE) {
			if (mev.type == P4DOS_MOUSE_EV_DOWN && !*keys)
				return k;
			continue;
		}
		if (k == P4DOS_KEY_ESC)
			return 0;
		if (!*keys)
			return k;
		const int u = k < 0x100 ? toupper(k) : 0;
		if (u && strchr(keys, u))
			return u;
		if (k == P4DOS_KEY_ENTER && strchr(keys, '\r'))
			return '\r';
	}
}

/* a line of input in a box; returns the length or -1 for Esc */
static int input_box(const char *title, const char *prompt, char *buf, int max)
{
	int w = cols - 8 < 70 ? cols - 8 : 70;
	const int x = (cols - w) / 2, y = (rows - 5) / 2;
	int len = strlen(buf), first = 1;
	for (;;) {
		box(x, y, w, 5, A_BOX, title);
		box_text(x + 2, y + 1, w - 4, prompt, A_BOX);
		const int fw = w - 4;
		const int off = len >= fw ? len - fw + 1 : 0;
		row_fill(fw, ' ', A_FIELD);
		for (int i = off; i < len; i++)
			rowc[i - off] = buf[i];
		if (first)
			for (int i = 0; i < len - off; i++)
				rowa[i] = A_BOXSEL;
		put_row(x + 2, y + 2, rowc, rowa, fw);
		box_text(x + 2, y + 3, w - 4, "Enter: OK   Esc: cancel", A_BOX);
		API->con_gotoxy(x + 2 + len - off, y + 2);
		API->con_setattr(A_FIELD);
		API->con_cursor(1);
		const int k = getkey();
		if (k == P4DOS_KEY_MOUSE)
			continue;
		if (k == P4DOS_KEY_ENTER)
			return len;
		if (k == P4DOS_KEY_ESC)
			return -1;
		if (k == P4DOS_KEY_BACKSPACE) {
			if (first)
				len = 0;
			else if (len)
				len--;
			buf[len] = 0;
		} else if (k == 25) {
			len = 0;
			buf[0] = 0;
		} else if (k >= 0x20 && k <= 0xFF && k != 0x7F && len < max - 1) {
			if (first)
				len = 0;
			buf[len++] = (char)k;
			buf[len] = 0;
		} else if (k != P4DOS_KEY_LEFT && k != P4DOS_KEY_RIGHT && k != P4DOS_KEY_END) {
			continue;
		}
		first = 0;
	}
}

/* ---------------- open dialog ---------------- */

typedef struct {
	char *name;
	int dir;
	uint32_t size;
} ent_t;

static int wild1(const char *m, const char *n)
{
	for (; *m && *m != ';'; m++, n++) {
		if (*m == '*') {
			for (const char *p = n;; p++) {
				if (wild1(m + 1, p))
					return 1;
				if (!*p)
					return 0;
			}
		}
		if (!*n || (*m != '?' && toupper((unsigned char)*m) != toupper((unsigned char)*n)))
			return 0;
	}
	return !*n;
}

static int wild(const char *masks, const char *n)
{
	for (const char *m = masks; m; m = strchr(m, ';') ? strchr(m, ';') + 1 : NULL)
		if (wild1(m, n))
			return 1;
	return 0;
}

static int ent_cmp(const void *a, const void *b)
{
	const ent_t *x = a, *y = b;
	if (x->dir != y->dir)
		return y->dir - x->dir;
	if (!strcmp(x->name, ".."))
		return -1;
	if (!strcmp(y->name, ".."))
		return 1;
	return strcasecmp(x->name, y->name);
}

static void join(char *out, int max, const char *dir, const char *name)
{
	const int l = strlen(dir);
	snprintf(out, max, "%s%s%s", dir, l && dir[l - 1] == '\\' ? "" : "\\", name);
}

/* chooses a file; out gets the full path. Returns 1 if chosen. */
static int open_dialog(const char *title, const char *mask0, char *out)
{
	static char dir[PATHMAX], mask[64];
	if (!dir[0] || !mask0) {
		if (B->fname[0]) {
			snprintf(dir, sizeof(dir), "%s", B->fname);
			char *s = strrchr(dir, '\\');
			if (s)
				*(s == dir + 2 ? s + 1 : s) = 0;
		} else {
			API->dir_get(0, dir, sizeof(dir));
		}
	}
	snprintf(mask, sizeof(mask), "%s", mask0 ? mask0 : "*.C;*.H;*.PRJ");
	char field[PATHMAX] = "";
	ent_t *E = NULL;
	int ne = 0, sel = 0, etop = 0, reload = 1, result = 0;
	const int w = cols - 4 < 70 ? cols - 4 : 70, h = rows - 4 < 22 ? rows - 4 : 22;
	const int x = (cols - w) / 2, y = (rows - h) / 2, lh = h - 5;
	for (;;) {
		if (reload) {
			for (int i = 0; i < ne; i++)
				free(E[i].name);
			ne = 0;
			int cap = 0;
			const int dh = API->d_open(dir);
			if (dh >= 0) {
				p4dos_dirent_t e = { .size = sizeof(e) };
				int parent = strlen(dir) > 3;
				for (;;) {
					ent_t t = { 0 };
					if (parent) {
						t.name = strdup("..");
						t.dir = 1;
						parent = 0;
					} else {
						if (API->d_read(dh, &e) != 1)
							break;
						if (!strcmp(e.name, ".") || !strcmp(e.name, ".."))
							continue;
						const int isdir = (e.attr & P4DOS_ATTR_DIR) != 0;
						if (!isdir && !wild(mask, e.name))
							continue;
						t.name = strdup(e.name);
						t.dir = isdir;
						t.size = (uint32_t)e.file_size;
					}
					if (!t.name)
						break;
					if (ne == cap) {
						cap = cap ? cap * 2 : 64;
						ent_t *p = realloc(E, cap * sizeof(ent_t));
						if (!p) {
							free(t.name);
							break;
						}
						E = p;
					}
					E[ne++] = t;
				}
				API->d_close(dh);
			}
			if (ne)
				qsort(E, ne, sizeof(ent_t), ent_cmp);
			sel = etop = 0;
			reload = 0;
		}
		box(x, y, w, h, A_BOX, title);
		char t[PATHMAX + 16];
		snprintf(t, sizeof(t), "Name: %s", field);
		box_text(x + 2, y + 1, w - 4, t, A_BOX);
		snprintf(t, sizeof(t), "In:   %s\\%s", dir, mask);
		box_text(x + 2, y + 2, w - 4, t, A_BOX);
		if (sel < etop)
			etop = sel;
		if (sel >= etop + lh)
			etop = sel - lh + 1;
		for (int i = 0; i < lh; i++) {
			const int k = etop + i;
			char l[300] = "";
			if (k < ne) {
				if (E[k].dir)
					snprintf(l, sizeof(l), " %-40.40s   <DIR>", E[k].name);
				else
					snprintf(l, sizeof(l), " %-40.40s %8lu", E[k].name, (unsigned long)E[k].size);
			}
			box_text(x + 2, y + 3 + i, w - 4, l, k == sel && k < ne ? A_BOXSEL : A_FIELD);
		}
		box_text(x + 2, y + h - 2, w - 4, "Enter: open  Up/Down: choose  *.X: mask  Esc: cancel", A_BOX);
		const int fx = x + 8 + (int)strlen(field);
		API->con_gotoxy(fx < x + w - 2 ? fx : x + w - 3, y + 1);
		API->con_setattr(A_BOX);
		API->con_cursor(1);
		int k = getkey();
		if (k == P4DOS_KEY_MOUSE) {
			const int li = mev.row - (y + 3);
			if (mev.type == P4DOS_MOUSE_EV_WHEEL) {
				sel -= mev.wheel * 3;
				if (sel >= ne) sel = ne - 1;
				if (sel < 0) sel = 0;
				etop = sel - lh / 2 > 0 ? sel - lh / 2 : 0;
				continue;
			}
			if (mev.type != P4DOS_MOUSE_EV_DOWN)
				continue;
			if (li >= 0 && li < lh && mev.col > x && mev.col < x + w - 1 && etop + li < ne) {
				sel = etop + li;
				snprintf(field, sizeof(field), "%s%s", E[sel].name, E[sel].dir && strcmp(E[sel].name, "..") ? "\\" : "");
				if (mev.clicks < 2)
					continue;
				k = P4DOS_KEY_ENTER;
			} else if (mev.row < y || mev.row >= y + h || mev.col < x || mev.col >= x + w) {
				k = P4DOS_KEY_ESC;
			} else {
				continue;
			}
		}
		if (k == P4DOS_KEY_ESC)
			break;
		if (k == P4DOS_KEY_UP || k == P4DOS_KEY_DOWN || k == P4DOS_KEY_PGUP || k == P4DOS_KEY_PGDN ||
		    k == P4DOS_KEY_HOME || k == P4DOS_KEY_END) {
			if (k == P4DOS_KEY_UP) sel--;
			if (k == P4DOS_KEY_DOWN) sel++;
			if (k == P4DOS_KEY_PGUP) sel -= lh;
			if (k == P4DOS_KEY_PGDN) sel += lh;
			if (k == P4DOS_KEY_HOME) sel = 0;
			if (k == P4DOS_KEY_END) sel = ne - 1;
			if (sel >= ne) sel = ne - 1;
			if (sel < 0) sel = 0;
			if (ne)
				snprintf(field, sizeof(field), "%s%s", E[sel].name, E[sel].dir && strcmp(E[sel].name, "..") ? "\\" : "");
			continue;
		}
		if (k == P4DOS_KEY_BACKSPACE) {
			const int l = strlen(field);
			if (l)
				field[l - 1] = 0;
			continue;
		}
		if (k == 25) {
			field[0] = 0;
			continue;
		}
		if (k >= 0x20 && k <= 0xFF && k != 0x7F) {
			const int l = strlen(field);
			if (l < (int)sizeof(field) - 1) {
				field[l] = (char)k;
				field[l + 1] = 0;
			}
			continue;
		}
		if (k != P4DOS_KEY_ENTER)
			continue;
		if (!field[0]) {
			if (!ne)
				continue;
			snprintf(field, sizeof(field), "%s", E[sel].name);
		}
		if (strchr(field, '*') || strchr(field, '?')) {
			snprintf(mask, sizeof(mask), "%s", field);
			field[0] = 0;
			reload = 1;
			continue;
		}
		char p[PATHMAX], full[PATHMAX];
		if (field[1] == ':' || field[0] == '\\')
			snprintf(p, sizeof(p), "%s", field);
		else
			join(p, sizeof(p), dir, field);
		const int fl = strlen(p);
		if (fl > 3 && p[fl - 1] == '\\')
			p[fl - 1] = 0;
		if (API->path_full(p, full, sizeof(full)) < 0) {
			field[0] = 0;
			continue;
		}
		p4dos_stat_t st = { .size = sizeof(st) };
		if ((API->f_stat(full, &st) == 0 && (st.attr & P4DOS_ATTR_DIR)) || (strlen(full) == 3 && full[1] == ':')) {
			snprintf(dir, sizeof(dir), "%s", full);
			field[0] = 0;
			reload = 1;
			continue;
		}
		snprintf(out, PATHMAX, "%s", full);
		result = 1;
		break;
	}
	for (int i = 0; i < ne; i++)
		free(E[i].name);
	free(E);
	redraw_all();
	return result;
}

/* ---------------- saving ---------------- */

static int save_buf_as(int i)
{
	buf_t *b = bufs[i];
	char name[PATHMAX];
	snprintf(name, sizeof(name), "%s", b->fname);
	if (input_box("Save as", "File name:", name, sizeof(name)) <= 0)
		return 0;
	char full[PATHMAX];
	if (API->path_full(name, full, sizeof(full)) < 0) {
		snprintf(msg, sizeof(msg), "Invalid name: %s", name);
		return 0;
	}
	p4dos_stat_t st = { .size = sizeof(st) };
	if (strcasecmp(full, b->fname) && API->f_stat(full, &st) == 0) {
		char q[PATHMAX + 40];
		snprintf(q, sizeof(q), "%s exists.\nReplace it? (Y/N)", full);
		if (ask_box("Save as", q, "YN") != 'Y')
			return 0;
	}
	const int r = buf_save(b, full);
	if (r < 0) {
		snprintf(msg, sizeof(msg), "Not saved: %s", API->strerror(-r));
		return 0;
	}
	snprintf(b->fname, sizeof(b->fname), "%s", full);
	b->csyn = is_c_name(full);
	b->hl_valid = 0;
	b->saved = b->upos;
	snprintf(msg, sizeof(msg), "Saved %s", full);
	return 1;
}

static int save_buf(int i)
{
	buf_t *b = bufs[i];
	if (!b->fname[0]) {
		const int c = cur;
		cur = i;
		const int r = save_buf_as(i);
		cur = c;
		return r;
	}
	const int r = buf_save(b, b->fname);
	if (r < 0) {
		snprintf(msg, sizeof(msg), "%s not saved: %s", base_name(b->fname), API->strerror(-r));
		return 0;
	}
	b->saved = b->upos;
	snprintf(msg, sizeof(msg), "Saved %s (%d lines)", b->fname, b->nl);
	return 1;
}

static int save_all(void)
{
	for (int i = 0; i < nbuf; i++)
		if (modified(bufs[i]) && !save_buf(i))
			return 0;
	return 1;
}

/* asks to save a modified buffer; 0 = cancel */
static int close_ok(int i)
{
	if (!modified(bufs[i]))
		return 1;
	char q[PATHMAX + 60];
	snprintf(q, sizeof(q), "%s has changed.\nSave it? (Y/N, Esc cancels)",
	         bufs[i]->fname[0] ? bufs[i]->fname : "UNTITLED");
	const int k = ask_box("Save", q, "YN");
	redraw_all();
	if (k == 'N')
		return 1;
	if (k == 'Y')
		return save_buf(i);
	return 0;
}

static void close_buf(void)
{
	if (!close_ok(cur))
		return;
	buf_free(B);
	memmove(&bufs[cur], &bufs[cur + 1], (nbuf - cur - 1) * sizeof(buf_t *));
	nbuf--;
	if (cur >= nbuf)
		cur = nbuf - 1;
	if (!nbuf) {
		cur = 0;
		new_file();
	}
}

/* ---------------- options file ---------------- */

static void ini_save(void)
{
	FILE *f = fopen(INI_PATH, "w");
	if (!f)
		return;
	fprintf(f, "; P4-DOS IDE settings\n");
	fprintf(f, "tab=%d\nlines=%d\ncase=%d\ntabs=%d\nautoindent=%d\nmode=%d\n", tabw, opt_ln, opt_case,
	        opt_tabs, opt_autoind, ide_mode);
	fprintf(f, "ccopts=%s\nargs=%s\nproject=%s\n", cc_opts, run_args, proj);
	for (int i = 0; i < nbuf; i++)
		if (bufs[i]->fname[0])
			fprintf(f, "file=%d,%d,%d,%s\n", bufs[i]->cy, bufs[i]->cx, bufs[i]->top, bufs[i]->fname);
	fprintf(f, "active=%d\n", cur);
	fclose(f);
}

/* reopen: open the files of the last session */
static void ini_load(int reopen)
{
	FILE *f = fopen(INI_PATH, "r");
	if (!f)
		return;
	char l[600];
	int active = 0;
	while (fgets(l, sizeof(l), f)) {
		l[strcspn(l, "\r\n")] = 0;
		char *v = strchr(l, '=');
		if (!v || l[0] == ';')
			continue;
		*v++ = 0;
		if (!strcmp(l, "tab")) tabw = atoi(v) >= 1 && atoi(v) <= 16 ? atoi(v) : 4;
		else if (!strcmp(l, "lines")) opt_ln = atoi(v);
		else if (!strcmp(l, "case")) opt_case = atoi(v);
		else if (!strcmp(l, "tabs")) opt_tabs = atoi(v);
		else if (!strcmp(l, "autoindent")) opt_autoind = atoi(v);
		else if (!strcmp(l, "mode")) ide_mode = atoi(v);
		else if (!strcmp(l, "ccopts")) snprintf(cc_opts, sizeof(cc_opts), "%s", v);
		else if (!strcmp(l, "args")) snprintf(run_args, sizeof(run_args), "%s", v);
		else if (!strcmp(l, "project") && reopen) snprintf(proj, sizeof(proj), "%s", v);
		else if (!strcmp(l, "active")) active = atoi(v);
		else if (!strcmp(l, "file") && reopen) {
			int y = 0, x = 0, t = 0, n = 0;
			if (sscanf(v, "%d,%d,%d,%n", &y, &x, &t, &n) >= 3 && n > 0) {
				p4dos_stat_t st = { .size = sizeof(st) };
				if (API->f_stat(v + n, &st) == 0 && open_file(v + n) >= 0) {
					if (y >= B->nl) y = B->nl - 1;
					if (y < 0) y = 0;
					if (x > B->L[y].len) x = B->L[y].len;
					B->cy = y;
					B->cx = x < 0 ? 0 : x;
					B->top = t >= 0 && t <= y ? t : y;
					B->want = dcol(&B->L[y], B->cx);
				}
			}
		}
	}
	fclose(f);
	if (reopen && active >= 0 && active < nbuf)
		cur = active;
	msg[0] = 0;
}

/* ---------------- messages ---------------- */

static void msgs_clear(void)
{
	for (int i = 0; i < nm; i++)
		free(M[i].text);
	nm = 0;
	msel = -1;
	mtop = 0;
}

static void msg_add(const char *text, int kind, const char *file, int line)
{
	if (nm == mcap) {
		const int cap = mcap ? mcap * 2 : 64;
		msg_t *p = realloc(M, cap * sizeof(msg_t));
		if (!p)
			return;
		M = p;
		mcap = cap;
	}
	msg_t m = { strdup(text), "", line, kind };
	if (!m.text)
		return;
	snprintf(m.file, sizeof(m.file), "%s", file ? file : "");
	M[nm++] = m;
}

/* "file:line: error: text" from CC; the file is resolved from dir */
static void msg_parse(const char *line, const char *dir)
{
	int kind = 0;
	if (strstr(line, "error:") || strstr(line, "error "))
		kind = 2;
	else if (strstr(line, "warning:"))
		kind = 1;
	const char *s = line;
	if (!strncmp(s, "In file included from ", 22))
		s += 22;
	while (*s == ' ' || *s == '\t' || *s == '>')
		s++;
	char file[PATHMAX] = "";
	int ln = 0;
	for (const char *p = s + (ISAL(s[0]) && s[1] == ':' ? 2 : 0); (p = strchr(p, ':')) != NULL; p++) {
		const char *q = p + 1;
		if (!isdigit((unsigned char)*q))
			continue;
		int n = 0;
		while (isdigit((unsigned char)*q))
			n = n * 10 + *q++ - '0';
		if (*q != ':' && *q != 0 && *q != ',')
			continue;
		const int fl = p - s;
		if (fl <= 0 || fl >= PATHMAX)
			break;
		char f[PATHMAX];
		memcpy(f, s, fl);
		f[fl] = 0;
		if (!strcmp(f, "tcc") || !strcmp(f, "cc"))
			break;
		char j[PATHMAX];
		if (f[1] == ':' || f[0] == '\\')
			snprintf(j, sizeof(j), "%s", f);
		else
			join(j, sizeof(j), dir, f);
		for (char *c = j; *c; c++)
			if (*c == '/')
				*c = '\\';
		if (API->path_full(j, file, sizeof(file)) < 0)
			file[0] = 0;
		else
			ln = n;
		break;
	}
	msg_add(line, kind, file, ln);
}

static int goto_msg(int i)
{
	if (i < 0 || i >= nm)
		return 0;
	msel = i;
	if (!M[i].file[0] || M[i].line <= 0)
		return 0;
	if (open_file(M[i].file) < 0)
		return 0;
	buf_t *b = B;
	int y = M[i].line - 1;
	if (y >= b->nl)
		y = b->nl - 1;
	b->cy = y;
	b->cx = indent_of(&b->L[y]);
	b->want = dcol(&b->L[y], b->cx);
	b->sel = 0;
	if (b->cy < b->top || b->cy >= b->top + eh)
		b->top = b->cy > eh / 2 ? b->cy - eh / 2 : 0;
	mark_gen = edit_gen;
	snprintf(msg, sizeof(msg), "%.390s", M[i].text);
	return 1;
}

/* the next (dir 1) or previous (-1) message with a line */
static void next_msg(int dir)
{
	if (!nm) {
		snprintf(msg, sizeof(msg), "No messages");
		return;
	}
	for (int i = msel + dir; i >= 0 && i < nm; i += dir)
		if (M[i].line > 0) {
			show_msgs = 1;
			goto_msg(i);
			return;
		}
	snprintf(msg, sizeof(msg), dir > 0 ? "No more messages" : "No messages before this one");
}

/* ---------------- compiling and running ---------------- */

static void find_cc(void)
{
	const char *path = API->env_get("PATH");
	char p[PATHMAX];
	if (path) {
		const char *s = path;
		while (*s) {
			const char *e = strchr(s, ';');
			const int l = e ? e - s : (int)strlen(s);
			if (l > 0 && l < PATHMAX - 10) {
				char d[PATHMAX];
				memcpy(d, s, l);
				d[l] = 0;
				join(p, sizeof(p), d, "CC.ELF");
				p4dos_stat_t st = { .size = sizeof(st) };
				if (API->f_stat(p, &st) == 0) {
					snprintf(cc_path, sizeof(cc_path), "%s", p);
					return;
				}
			}
			if (!e)
				break;
			s = e + 1;
		}
	}
	snprintf(cc_path, sizeof(cc_path), "C:\\P4DOS\\BIN\\CC.ELF");
}

/* the sources, options and output of the build: the project or the current file */
typedef struct {
	char dir[PATHMAX];
	char out[PATHMAX];
	char opts[400];
	char srcs[2048];
	char first[PATHMAX];
} build_t;

static int build_setup(build_t *bd, int obj)
{
	memset(bd, 0, sizeof(*bd));
	snprintf(bd->opts, sizeof(bd->opts), "%s", cc_opts);
	if (proj[0]) {
		FILE *f = fopen(proj, "r");
		if (!f) {
			snprintf(msg, sizeof(msg), "Cannot read the project %s", proj);
			return 0;
		}
		snprintf(bd->dir, sizeof(bd->dir), "%s", proj);
		*strrchr(bd->dir, '\\') = 0;
		if (strlen(bd->dir) == 2)
			strcat(bd->dir, "\\");
		char l[300];
		while (fgets(l, sizeof(l), f)) {
			l[strcspn(l, "\r\n;")] = 0;
			char *s = l;
			while (*s == ' ' || *s == '\t')
				s++;
			int e = strlen(s);
			while (e && (s[e - 1] == ' ' || s[e - 1] == '\t'))
				s[--e] = 0;
			if (!*s)
				continue;
			if (!strncmp(s, "-o ", 3) || !strncmp(s, "-o\t", 3)) {
				char *o = s + 3;
				while (*o == ' ' || *o == '\t')
					o++;
				join(bd->out, sizeof(bd->out), bd->dir, o);
				if (o[1] == ':' || o[0] == '\\')
					snprintf(bd->out, sizeof(bd->out), "%s", o);
			} else if (*s == '-') {
				const int ol = strlen(bd->opts);
				snprintf(bd->opts + ol, sizeof(bd->opts) - ol, " %s", s);
			} else {
				const int sl = strlen(bd->srcs);
				snprintf(bd->srcs + sl, sizeof(bd->srcs) - sl, "%s\"%s\"", sl ? " " : "", s);
				if (!bd->first[0])
					snprintf(bd->first, sizeof(bd->first), "%s", s);
			}
		}
		fclose(f);
		if (!bd->srcs[0]) {
			snprintf(msg, sizeof(msg), "The project %s lists no source files", base_name(proj));
			return 0;
		}
		if (!bd->out[0]) {
			join(bd->out, sizeof(bd->out), bd->dir, base_name(proj));
			char *d = strrchr(bd->out, '.');
			if (d && d > strrchr(bd->out, '\\'))
				*d = 0;
			strcat(bd->out, ".ELF");
		}
	} else {
		if (!B->fname[0] && !save_buf(cur))
			return 0;
		snprintf(bd->dir, sizeof(bd->dir), "%s", B->fname);
		*strrchr(bd->dir, '\\') = 0;
		if (strlen(bd->dir) == 2)
			strcat(bd->dir, "\\");
		snprintf(bd->first, sizeof(bd->first), "%s", base_name(B->fname));
		snprintf(bd->srcs, sizeof(bd->srcs), "\"%s\"", bd->first);
		snprintf(bd->out, sizeof(bd->out), "%s", B->fname);
		char *d = strrchr(bd->out, '.');
		if (d && d > strrchr(bd->out, '\\'))
			*d = 0;
		strcat(bd->out, ".ELF");
	}
	if (obj) {
		char *d = strrchr(bd->out, '.');
		if (d)
			strcpy(d, ".O");
	}
	return 1;
}

static void wait_box(const char *text)
{
	const int w = (int)strlen(text) + 6 < cols ? (int)strlen(text) + 6 : cols;
	const int x = (cols - w) / 2, y = (rows - 3) / 2;
	box(x, y, w, 3, A_BOX, NULL);
	box_text(x + 2, y + 1, w - 4, text, A_BOX);
	API->con_cursor(0);
}

/* builds the program (obj: only the objects of the sources); 1 if it worked */
static int compile(int obj)
{
	if (!save_all())
		return 0;
	build_t bd;
	if (!build_setup(&bd, obj))
		return 0;
	FILE *f = fopen(RSP_PATH, "w");
	if (!f) {
		snprintf(msg, sizeof(msg), "Cannot write %s", RSP_PATH);
		return 0;
	}
	if (obj)
		fprintf(f, "-c %s %s\n", bd.opts, bd.srcs);
	else
		fprintf(f, "%s -o \"%s\" %s\n", bd.opts, bd.out, bd.srcs);
	fclose(f);

	char t[PATHMAX + 40];
	snprintf(t, sizeof(t), "Compiling %s ...", proj[0] ? base_name(proj) : bd.first);
	wait_box(t);

	char olddir[PATHMAX] = "";
	API->dir_get(0, olddir, sizeof(olddir));
	API->drv_set(bd.dir[0]);
	API->dir_set(bd.dir);
	const int fd = API->f_open(LOG_PATH, P4DOS_O_WRONLY | P4DOS_O_CREAT | P4DOS_O_TRUNC);
	int p1 = 0, p2 = 0;
	if (fd >= 0) {
		p1 = API->f_redirect(1, fd);
		p2 = API->f_redirect(2, fd);
	}
	char rsp[PATHMAX + 2];
	snprintf(rsp, sizeof(rsp), "@%s", RSP_PATH);
	char *av[] = { cc_path, rsp, NULL };
	const uint32_t t0 = API->time_ms();
	flush();   /* the "compiling" message */
	const int r = API->exec(cc_path, 2, av);
	const uint32_t ms = API->time_ms() - t0;
	if (fd >= 0) {
		API->f_redirect(1, p1);
		API->f_redirect(2, p2);
		API->f_close(fd);
	}
	if (olddir[0]) {
		API->drv_set(olddir[0]);
		API->dir_set(olddir);
	}

	msgs_clear();
	int nerr = 0, nwarn = 0;
	FILE *lf = fopen(LOG_PATH, "r");
	if (lf) {
		char l[600];
		while (fgets(l, sizeof(l), lf)) {
			l[strcspn(l, "\r\n")] = 0;
			if (!l[0])
				continue;
			const int n0 = nm;
			msg_parse(l, bd.dir);
			if (nm > n0 && M[nm - 1].kind == 2) nerr++;
			if (nm > n0 && M[nm - 1].kind == 1) nwarn++;
		}
		fclose(lf);
	}
	char sum[PATHMAX + 100];
	if (r < 0) {
		snprintf(sum, sizeof(sum), "Cannot run %s: %s", cc_path, API->strerror(-r));
		nerr++;
	} else if (r == 0) {
		p4dos_stat_t st = { .size = sizeof(st) };
		long sz = API->f_stat(bd.out, &st) == 0 ? (long)st.file_size : -1;
		if (obj)
			snprintf(sum, sizeof(sum), "Compiled in %u.%u s: %d warnings", (unsigned)(ms / 1000),
			         (unsigned)(ms % 1000 / 100), nwarn);
		else
			snprintf(sum, sizeof(sum), "Built %s (%ld bytes) in %u.%u s: %d warnings", bd.out, sz,
			         (unsigned)(ms / 1000), (unsigned)(ms % 1000 / 100), nwarn);
	} else {
		snprintf(sum, sizeof(sum), "Failed (exit code %d): %d errors, %d warnings", r, nerr ? nerr : 1, nwarn);
		if (!nerr)
			nerr = 1;
	}
	msg_add(sum, r == 0 ? 0 : 2, NULL, 0);
	snprintf(msg, sizeof(msg), "%s", sum);
	redraw_all();
	if (r == 0 && !obj) {
		built_ok = 1;
		built_gen = edit_gen;
		snprintf(built_target, sizeof(built_target), "%s", bd.out);
	} else {
		built_ok = 0;
	}
	if (nerr || nwarn) {
		show_msgs = 1;
		msel = -1;
		for (int i = 0; i < nm; i++)
			if (M[i].line > 0 && (M[i].kind == 2 || !nerr)) {
				goto_msg(i);
				break;
			}
	}
	return r == 0;
}

static int split_args(char *s, char **av, int max)
{
	int n = 0;
	while (*s && n < max) {
		while (*s == ' ')
			s++;
		if (!*s)
			break;
		if (*s == '"') {
			av[n++] = ++s;
			while (*s && *s != '"')
				s++;
		} else {
			av[n++] = s;
			while (*s && *s != ' ')
				s++;
		}
		if (*s)
			*s++ = 0;
	}
	return n;
}

static void restore_after_program(void)
{
	if (ide_mode >= 0 && API->con_mode(-1) != ide_mode)
		API->con_mode(ide_mode);
	API->con_setattr(A_PLAIN);
	API->con_clear();
	free(shadow);
	shadow = NULL;
	layout();
	redraw_all();
}

static void press_key(const char *what)
{
	char t[120];
	snprintf(t, sizeof(t), "\r\n%s - press a key to return to the IDE ", what);
	API->con_setattr(P4DOS_ATTR(P4DOS_YELLOW, P4DOS_BLACK));
	API->con_write(t, strlen(t));
	API->con_cursor(0);
	while (API->con_kbhit())
		API->con_getkey();
	anykey();
}

static void run(void)
{
	build_t bd;
	if (!build_setup(&bd, 0))
		return;
	int need = !built_ok || built_gen != edit_gen || strcasecmp(built_target, bd.out);
	p4dos_stat_t st = { .size = sizeof(st) };
	if (API->f_stat(bd.out, &st) < 0)
		need = 1;
	for (int i = 0; i < nbuf; i++)
		if (modified(bufs[i]))
			need = 1;
	if (need && !compile(0))
		return;
	char args[sizeof(run_args)];
	snprintf(args, sizeof(args), "%s", run_args);
	char *av[34];
	av[0] = bd.out;
	const int n = 1 + split_args(args, av + 1, 32);
	av[n] = NULL;
	char olddir[PATHMAX] = "";
	API->dir_get(0, olddir, sizeof(olddir));
	API->drv_set(bd.dir[0]);
	API->dir_set(bd.dir);
	discard();
	API->con_setattr(P4DOS_ATTR(P4DOS_LIGHTGRAY, P4DOS_BLACK));
	API->con_clear();
	API->con_cursor(1);
	const int r = API->exec(bd.out, n, av);
	if (olddir[0]) {
		API->drv_set(olddir[0]);
		API->dir_set(olddir);
	}
	char t[80];
	if (r < 0)
		snprintf(t, sizeof(t), "%s: %s", base_name(bd.out), API->strerror(-r));
	else
		snprintf(t, sizeof(t), "Exit code %d", r);
	press_key(t);
	restore_after_program();
	snprintf(msg, sizeof(msg), "%s: %s", base_name(bd.out), t);
}

static void dos_shell(void)
{
	discard();
	API->con_setattr(P4DOS_ATTR(P4DOS_LIGHTGRAY, P4DOS_BLACK));
	API->con_clear();
	API->con_cursor(1);
	const char *t = "Type EXIT to return to the IDE.\r\n";
	API->con_write(t, strlen(t));
	char *av[] = { comspec, NULL };
	const int r = API->exec(comspec, 1, av);
	if (r < 0)
		press_key(API->strerror(-r));
	restore_after_program();
}

static void set_project(const char *path)
{
	char full[PATHMAX];
	if (API->path_full(path, full, sizeof(full)) < 0)
		return;
	snprintf(proj, sizeof(proj), "%s", full);
	build_t bd;
	if (build_setup(&bd, 0) && bd.first[0]) {
		char p[PATHMAX];
		if (bd.first[1] == ':' || bd.first[0] == '\\')
			snprintf(p, sizeof(p), "%s", bd.first);
		else
			join(p, sizeof(p), bd.dir, bd.first);
		open_file(p);
	}
	snprintf(msg, sizeof(msg), "Project %s: F9 builds %s", base_name(proj), bd.out[0] ? base_name(bd.out) : "it");
}

/* ---------------- editing commands ---------------- */

static void indent_unit(char *u)
{
	if (opt_tabs) {
		strcpy(u, "\t");
	} else {
		memset(u, ' ', tabw);
		u[tabw] = 0;
	}
}

static void insert_text(const char *t, int n)
{
	buf_t *b = B;
	g_begin();
	del_sel(b);
	ed_insert(b, b->cy, b->cx, t, n, &b->cy, &b->cx);
	g_end();
	b->want = dcol(&b->L[b->cy], b->cx);
}

static void type_char(int c)
{
	buf_t *b = B;
	int y1, x1, y2, x2;
	const int hs = sel_range(b, &y1, &x1, &y2, &x2);
	const line_t *l = &b->L[b->cy];
	const int ovr = !insert_mode && b->cx < l->len;
	const int unind = c == '}' && opt_autoind && b->csyn && indent_of(l) == b->cx && b->cx > 0;
	char ch = (char)c;
	if (!hs && !ovr && !unind) {
		b->sel = 0;
		ed_insert(b, b->cy, b->cx, &ch, 1, &b->cy, &b->cx);
		typing = 1;
	} else {
		g_begin();
		del_sel(b);
		if (ovr)
			ed_delete(b, b->cy, b->cx, b->cy, b->cx + 1);
		if (unind) {
			const line_t *ll = &b->L[b->cy];
			int k = b->cx;
			if (ll->s[k - 1] == '\t') {
				k--;
			} else {
				int n = 0;
				while (k > 0 && ll->s[k - 1] == ' ' && n < tabw)
					k--, n++;
			}
			ed_delete(b, b->cy, k, b->cy, b->cx);
			b->cx = k;
		}
		ed_insert(b, b->cy, b->cx, &ch, 1, &b->cy, &b->cx);
		g_end();
	}
	b->want = dcol(&b->L[b->cy], b->cx);
}

static void enter(void)
{
	buf_t *b = B;
	g_begin();
	del_sel(b);
	const line_t *l = &b->L[b->cy];
	char t[600];
	int n = 0;
	t[n++] = '\n';
	if (opt_autoind) {
		int ind = indent_of(l);
		if (ind > b->cx)
			ind = b->cx;
		if (ind > 500)
			ind = 500;
		memcpy(t + n, l->s, ind);
		n += ind;
		/* after '{' one level more; between '{' and '}' the '}' goes on its own line */
		int p = b->cx - 1;
		while (p >= 0 && (l->s[p] == ' ' || l->s[p] == '\t'))
			p--;
		if (b->csyn && p >= 0 && l->s[p] == '{') {
			char u[20];
			indent_unit(u);
			memcpy(t + n, u, strlen(u));
			n += strlen(u);
			if (b->cx < l->len && l->s[b->cx] == '}') {
				const int cy = b->cy;
				int ey, ex;
				ed_insert(b, cy, b->cx, t, n, &ey, &ex);
				int ey2, ex2;
				char t2[520];
				t2[0] = '\n';
				memcpy(t2 + 1, b->L[cy].s, ind);
				ed_insert(b, ey, ex, t2, ind + 1, &ey2, &ex2);
				b->cy = ey;
				b->cx = ex;
				g_end();
				b->want = dcol(&b->L[b->cy], b->cx);
				return;
			}
		}
	}
	ed_insert(b, b->cy, b->cx, t, n, &b->cy, &b->cx);
	g_end();
	b->want = dcol(&b->L[b->cy], b->cx);
}

static void backspace(void)
{
	buf_t *b = B;
	if (del_sel(b))
		return;
	if (b->cx > 0) {
		ed_delete(b, b->cy, b->cx - 1, b->cy, b->cx);
		b->cx--;
	} else if (b->cy > 0) {
		const int pl = b->L[b->cy - 1].len;
		ed_delete(b, b->cy - 1, pl, b->cy, 0);
		b->cy--;
		b->cx = pl;
	}
	b->want = dcol(&b->L[b->cy], b->cx);
}

static void del(void)
{
	buf_t *b = B;
	if (del_sel(b))
		return;
	if (b->cx < b->L[b->cy].len)
		ed_delete(b, b->cy, b->cx, b->cy, b->cx + 1);
	else if (b->cy < b->nl - 1)
		ed_delete(b, b->cy, b->cx, b->cy + 1, 0);
}

static void delete_line(void)
{
	buf_t *b = B;
	b->sel = 0;
	if (b->nl == 1)
		ed_delete(b, 0, 0, 0, b->L[0].len);
	else if (b->cy < b->nl - 1)
		ed_delete(b, b->cy, 0, b->cy + 1, 0);
	else {
		ed_delete(b, b->cy - 1, b->L[b->cy - 1].len, b->cy, b->L[b->cy].len);
		b->cy--;
	}
	b->cx = idx_at(&b->L[b->cy], b->want);
}

static void copy(int cut)
{
	buf_t *b = B;
	int y1, x1, y2, x2, n;
	free(clipb);
	clipb = NULL;
	clipn = 0;
	if (sel_range(b, &y1, &x1, &y2, &x2)) {
		clipb = raw_get(b, y1, x1, y2, x2, &n);
		clip_line = 0;
		if (cut)
			del_sel(b);
	} else {
		/* no selection: the whole line */
		const line_t *l = &b->L[b->cy];
		clipb = malloc(l->len + 2);
		if (!clipb)
			return;
		memcpy(clipb, l->s, l->len);
		clipb[l->len] = '\n';
		n = l->len + 1;
		clip_line = 1;
		if (cut)
			delete_line();
	}
	if (clipb)
		clipn = n;
	snprintf(msg, sizeof(msg), "%s %d bytes%s", cut ? "Cut" : "Copied", clipn, clip_line ? " (a line)" : "");
}

static void paste(void)
{
	buf_t *b = B;
	if (!clipb || !clipn)
		return;
	if (clip_line && !b->sel) {
		/* a whole line goes above the current one */
		int ey, ex;
		ed_insert(b, b->cy, 0, clipb, clipn, &ey, &ex);
		b->cy = ey;
	} else {
		insert_text(clipb, clipn);
	}
	b->want = dcol(&b->L[b->cy], b->cx);
}

static void dup_line(void)
{
	buf_t *b = B;
	const line_t *l = &b->L[b->cy];
	char *t = malloc(l->len + 2);
	if (!t)
		return;
	t[0] = '\n';
	memcpy(t + 1, l->s, l->len);
	int ey, ex;
	b->sel = 0;
	ed_insert(b, b->cy, l->len, t, l->len + 1, &ey, &ex);
	free(t);
	b->cy++;
	b->cx = idx_at(&b->L[b->cy], b->want);
}

/* dir > 0 indents the selected lines (or the current one), < 0 takes one level away */
static void indent_lines(int dir)
{
	buf_t *b = B;
	int y1, x1, y2, x2;
	if (!sel_range(b, &y1, &x1, &y2, &x2)) {
		y1 = y2 = b->cy;
		x2 = 1;
	}
	if (x2 == 0 && y2 > y1)
		y2--;
	char u[20];
	indent_unit(u);
	g_begin();
	for (int y = y1; y <= y2; y++) {
		const line_t *l = &b->L[y];
		int ey, ex;
		if (dir > 0) {
			if (l->len)
				ed_insert(b, y, 0, u, strlen(u), &ey, &ex);
		} else if (l->len && l->s[0] == '\t') {
			ed_delete(b, y, 0, y, 1);
		} else {
			int k = 0;
			while (k < l->len && k < tabw && l->s[k] == ' ')
				k++;
			ed_delete(b, y, 0, y, k);
		}
	}
	g_end();
	if (y1 != y2 || b->sel) {
		b->sel = 1;
		b->sy = y1;
		b->sx = 0;
		if (y2 + 1 < b->nl) {
			b->cy = y2 + 1;
			b->cx = 0;
		} else {
			b->cy = y2;
			b->cx = b->L[y2].len;
		}
	} else if (b->cx > b->L[b->cy].len) {
		b->cx = b->L[b->cy].len;
	}
	b->want = dcol(&b->L[b->cy], b->cx);
}

static int match_at(const line_t *l, int i, const char *s, int n)
{
	return opt_case ? !strncmp(l->s + i, s, n) : !strncasecmp(l->s + i, s, n);
}

static int search(buf_t *b, const char *s, int y, int x, int *fy, int *fx)
{
	const int n = strlen(s);
	if (!n)
		return 0;
	for (int k = 0; k <= b->nl; k++) {
		const int li = (y + k) % b->nl;
		const line_t *l = &b->L[li];
		for (int i = k == 0 ? x : 0; i + n <= l->len; i++)
			if (match_at(l, i, s, n)) {
				*fy = li;
				*fx = i;
				return 1;
			}
	}
	return 0;
}

static void select_match(buf_t *b, int fy, int fx, int n)
{
	b->sel = 1;
	b->sy = fy;
	b->sx = fx;
	b->cy = fy;
	b->cx = fx + n;
	b->want = dcol(&b->L[b->cy], b->cx);
	if (b->cy < b->top || b->cy >= b->top + eh)
		b->top = b->cy > eh / 2 ? b->cy - eh / 2 : 0;
}

static void find_next(void)
{
	buf_t *b = B;
	int fy, fx;
	if (!find_s[0])
		return;
	if (search(b, find_s, b->cy, b->cx, &fy, &fx)) {
		if (fy < b->cy || (fy == b->cy && fx < b->cx))
			snprintf(msg, sizeof(msg), "Search went on from the top");
		select_match(b, fy, fx, strlen(find_s));
	} else {
		snprintf(msg, sizeof(msg), "Not found: %s", find_s);
	}
}

/* the selection (on one line) as the text to find */
static void sel_to_find(void)
{
	buf_t *b = B;
	int y1, x1, y2, x2;
	if (sel_range(b, &y1, &x1, &y2, &x2) && y1 == y2 && x2 - x1 < (int)sizeof(find_s)) {
		memcpy(find_s, b->L[y1].s + x1, x2 - x1);
		find_s[x2 - x1] = 0;
		b->cy = y1;
		b->cx = x1;
		b->sel = 0;
	}
}

static void find(void)
{
	sel_to_find();
	if (input_box("Find", opt_case ? "Text to find (case matters):" : "Text to find:", find_s, sizeof(find_s)) > 0)
		find_next();
	redraw_all();
}

static void replace(void)
{
	buf_t *b = B;
	sel_to_find();
	if (input_box("Replace", "Text to find:", find_s, sizeof(find_s)) <= 0) {
		redraw_all();
		return;
	}
	if (input_box("Replace", "Replace with:", repl_s, sizeof(repl_s)) < 0) {
		redraw_all();
		return;
	}
	redraw_all();
	const int fl = strlen(find_s), rl = strlen(repl_s);
	int all = 0, count = 0, y = b->cy, x = b->cx, wrapped = 0;
	const int sy = b->cy, sx = b->cx;
	g_begin();
	for (;;) {
		int fy, fx;
		if (!search(b, find_s, y, x, &fy, &fx))
			break;
		if (fy < y || (fy == y && fx < x))
			wrapped = 1;
		if (wrapped && (fy > sy || (fy == sy && fx >= sx)))
			break;
		int k = 'Y';
		if (!all) {
			select_match(b, fy, fx, fl);
			msg[0] = 0;
			draw();
			k = ask_box("Replace", "Replace this one?\n(Y)es  (N)o  (A)ll  Esc: stop", "YNA");
			redraw_all();
			if (!k)
				break;
			if (k == 'A')
				all = 1;
		}
		if (k != 'N') {
			int ey, ex;
			ed_delete(b, fy, fx, fy, fx + fl);
			ed_insert(b, fy, fx, repl_s, rl, &ey, &ex);
			count++;
			x = fx + rl;
		} else {
			x = fx + 1;
		}
		y = fy;
		if (x > b->L[y].len) {
			y = (y + 1) % b->nl;
			x = 0;
			if (y == 0)
				wrapped = 1;
		}
		b->cy = y;
		b->cx = x <= b->L[y].len ? x : b->L[y].len;
	}
	g_end();
	b->sel = 0;
	b->want = dcol(&b->L[b->cy], b->cx);
	snprintf(msg, sizeof(msg), "%d replaced", count);
}

static void go_line(void)
{
	char t[16] = "";
	if (input_box("Go to line", "Line number:", t, sizeof(t)) > 0) {
		buf_t *b = B;
		int n = atoi(t);
		if (n < 1) n = 1;
		if (n > b->nl) n = b->nl;
		b->cy = n - 1;
		b->cx = indent_of(&b->L[b->cy]);
		b->want = dcol(&b->L[b->cy], b->cx);
		b->sel = 0;
		b->top = b->cy > eh / 2 ? b->cy - eh / 2 : 0;
	}
	redraw_all();
}

/* the bracket that matches the one at (or just before) the cursor */
static void match_brace(void)
{
	buf_t *b = B;
	static const char *open = "([{", *close = ")]}";
	int y = b->cy, x = b->cx;
	const line_t *l = &b->L[y];
	char c = x < l->len ? l->s[x] : 0;
	if (!c || (!strchr(open, c) && !strchr(close, c))) {
		if (x > 0 && (strchr(open, l->s[x - 1]) || strchr(close, l->s[x - 1])))
			c = l->s[--x];
		else {
			snprintf(msg, sizeof(msg), "No bracket at the cursor");
			return;
		}
	}
	const char *o = strchr(open, c);
	const int dir = o ? 1 : -1;
	const char want_c = o ? close[o - open] : open[strchr(close, c) - close];
	int depth = 0;
	for (;;) {
		const char ch = b->L[y].s[x];
		if (ch == c)
			depth++;
		else if (ch == want_c && --depth == 0) {
			b->cy = y;
			b->cx = x;
			b->want = dcol(&b->L[y], x);
			b->sel = 0;
			return;
		}
		x += dir;
		while (x < 0 || x >= b->L[y].len) {
			y += dir;
			if (y < 0 || y >= b->nl) {
				snprintf(msg, sizeof(msg), "No matching bracket");
				return;
			}
			x = dir > 0 ? 0 : b->L[y].len - 1;
			if (b->L[y].len == 0)
				x = -1;
			if (b->L[y].len)
				break;
		}
	}
}

static int wclass(int c)
{
	return ISALN(c) ? 2 : (c == ' ' || c == '\t') ? 0 : 1;
}

/* cursor movement; returns 1 if k moved */
static int move(int k)
{
	buf_t *b = B;
	const line_t *l = &b->L[b->cy];
	switch (k) {
	case P4DOS_KEY_UP:
		if (b->cy > 0) b->cy--;
		b->cx = idx_at(&b->L[b->cy], b->want);
		return 1;
	case P4DOS_KEY_DOWN:
		if (b->cy < b->nl - 1) b->cy++;
		b->cx = idx_at(&b->L[b->cy], b->want);
		return 1;
	case P4DOS_KEY_LEFT:
		if (b->cx > 0) b->cx--;
		else if (b->cy > 0) b->cx = b->L[--b->cy].len;
		break;
	case P4DOS_KEY_RIGHT:
		if (b->cx < l->len) b->cx++;
		else if (b->cy < b->nl - 1) b->cy++, b->cx = 0;
		break;
	case P4DOS_KEY_CTRL_LEFT:
		if (b->cx == 0) {
			if (b->cy > 0) b->cx = b->L[--b->cy].len;
		} else {
			while (b->cx > 0 && wclass(l->s[b->cx - 1]) == 0) b->cx--;
			if (b->cx > 0) {
				const int c0 = wclass(l->s[b->cx - 1]);
				while (b->cx > 0 && wclass(l->s[b->cx - 1]) == c0) b->cx--;
			}
		}
		break;
	case P4DOS_KEY_CTRL_RIGHT:
		if (b->cx >= l->len) {
			if (b->cy < b->nl - 1) b->cy++, b->cx = 0;
		} else {
			const int c0 = wclass(l->s[b->cx]);
			if (c0)
				while (b->cx < l->len && wclass(l->s[b->cx]) == c0) b->cx++;
			while (b->cx < l->len && wclass(l->s[b->cx]) == 0) b->cx++;
		}
		break;
	case P4DOS_KEY_HOME: {
		const int ind = indent_of(l);
		b->cx = b->cx == ind ? 0 : ind;
		break;
	}
	case P4DOS_KEY_END:
		b->cx = l->len;
		break;
	case P4DOS_KEY_PGUP:
		b->cy = b->cy > eh - 1 ? b->cy - (eh - 1) : 0;
		b->top = b->top > eh - 1 ? b->top - (eh - 1) : 0;
		b->cx = idx_at(&b->L[b->cy], b->want);
		return 1;
	case P4DOS_KEY_PGDN:
		b->cy = b->cy + eh - 1 < b->nl ? b->cy + eh - 1 : b->nl - 1;
		if (b->top + eh - 1 < b->nl - eh + 1)
			b->top += eh - 1;
		b->cx = idx_at(&b->L[b->cy], b->want);
		return 1;
	case P4DOS_KEY_CTRL_HOME:
	case P4DOS_KEY_CTRL_PGUP:
		b->cy = b->cx = 0;
		break;
	case P4DOS_KEY_CTRL_END:
	case P4DOS_KEY_CTRL_PGDN:
		b->cy = b->nl - 1;
		b->cx = b->L[b->cy].len;
		break;
	case P4DOS_KEY_CTRL_UP:
		if (b->top > 0) b->top--;
		if (b->cy >= b->top + eh) b->cy = b->top + eh - 1;
		b->cx = idx_at(&b->L[b->cy], b->want);
		return 1;
	case P4DOS_KEY_CTRL_DOWN:
		if (b->top < b->nl - 1) b->top++;
		if (b->cy < b->top) b->cy = b->top;
		b->cx = idx_at(&b->L[b->cy], b->want);
		return 1;
	default:
		return 0;
	}
	b->want = dcol(&b->L[b->cy], b->cx);
	return 1;
}

/* ---------------- menus ---------------- */

enum {
	C_NONE, C_NEW, C_OPEN, C_SAVE, C_SAVEAS, C_SAVEALL, C_CLOSE, C_SHELL, C_EXIT,
	C_UNDO, C_REDO, C_CUT, C_COPY, C_PASTE, C_SELALL, C_DELLINE, C_DUPLINE, C_INDENT, C_UNINDENT,
	C_FIND, C_REPLACE, C_FINDNEXT, C_GOTO, C_MATCH, C_NEXTMSG, C_PREVMSG,
	C_BUILD, C_COMPOBJ, C_PROJECT, C_EDITPRJ, C_CLOSEPRJ, C_CCOPTS,
	C_RUN, C_ARGS,
	C_TABSIZE, C_LINENUM, C_CASE, C_TABS, C_AUTOIND, C_MODE,
	C_NEXTWIN, C_PREVWIN, C_MSGWIN, C_MSGFOCUS,
	C_HELP, C_ABOUT,
	C_WIN0 = 100
};

typedef struct {
	const char *name;
	const char *key;
	int cmd;
} mitem_t;

static const mitem_t m_file[] = {
	{ "~N~ew", "Ctrl+N", C_NEW }, { "~O~pen...", "Ctrl+O", C_OPEN }, { "~S~ave", "F2", C_SAVE },
	{ "Save ~a~s...", "", C_SAVEAS }, { "Save a~l~l", "", C_SAVEALL }, { "~C~lose", "Alt+F3", C_CLOSE },
	{ "-", "", 0 }, { "~D~OS shell", "", C_SHELL }, { "E~x~it", "Alt+X", C_EXIT },
};
static const mitem_t m_edit[] = {
	{ "~U~ndo", "Ctrl+Z", C_UNDO }, { "~R~edo", "Ctrl+Shift+Z", C_REDO }, { "-", "", 0 },
	{ "Cu~t~", "Ctrl+X", C_CUT }, { "~C~opy", "Ctrl+C", C_COPY }, { "~P~aste", "Ctrl+V", C_PASTE },
	{ "Select ~a~ll", "Ctrl+A", C_SELALL }, { "-", "", 0 },
	{ "~D~elete line", "Ctrl+Y", C_DELLINE }, { "D~u~plicate line", "Ctrl+D", C_DUPLINE },
	{ "~I~ndent", "Tab", C_INDENT }, { "U~n~indent", "Shift+Tab", C_UNINDENT },
};
static const mitem_t m_search[] = {
	{ "~F~ind...", "Ctrl+F", C_FIND }, { "~R~eplace...", "Ctrl+R", C_REPLACE },
	{ "Find ~n~ext", "F3", C_FINDNEXT }, { "~G~o to line...", "Ctrl+G", C_GOTO },
	{ "~M~atching bracket", "Ctrl+]", C_MATCH }, { "-", "", 0 },
	{ "Next ~e~rror", "Alt+F8", C_NEXTMSG }, { "~P~revious error", "Alt+F7", C_PREVMSG },
};
static const mitem_t m_compile[] = {
	{ "~B~uild", "F9", C_BUILD }, { "~C~ompile to object", "Alt+F9", C_COMPOBJ }, { "-", "", 0 },
	{ "~P~roject...", "", C_PROJECT }, { "~E~dit project file", "", C_EDITPRJ },
	{ "C~l~ose project", "", C_CLOSEPRJ }, { "-", "", 0 }, { "C~o~mpiler options...", "", C_CCOPTS },
};
static const mitem_t m_run[] = {
	{ "~R~un", "Ctrl+F9", C_RUN }, { "~A~rguments...", "", C_ARGS },
};
static const mitem_t m_options[] = {
	{ "~T~ab size", "", C_TABSIZE }, { "Insert t~a~bs", "", C_TABS }, { "Auto ~i~ndent", "", C_AUTOIND },
	{ "~L~ine numbers", "", C_LINENUM }, { "~M~atch case", "", C_CASE }, { "~S~creen mode", "", C_MODE },
};
static const mitem_t m_window[] = {
	{ "~N~ext", "Ctrl+Tab", C_NEXTWIN }, { "~P~revious", "", C_PREVWIN },
	{ "~M~essages", "", C_MSGWIN }, { "Messages ~f~ocus", "F6", C_MSGFOCUS }, { "-", "", 0 },
};
static const mitem_t m_help[] = {
	{ "~K~eys", "F1", C_HELP }, { "~A~bout", "", C_ABOUT },
};

static const mitem_t *menus[NMENU] = { m_file, m_edit, m_search, m_compile, m_run, m_options, m_window, m_help };
static const int menu_n[NMENU] = {
	sizeof(m_file) / sizeof(mitem_t), sizeof(m_edit) / sizeof(mitem_t), sizeof(m_search) / sizeof(mitem_t),
	sizeof(m_compile) / sizeof(mitem_t), sizeof(m_run) / sizeof(mitem_t), sizeof(m_options) / sizeof(mitem_t),
	sizeof(m_window) / sizeof(mitem_t), sizeof(m_help) / sizeof(mitem_t),
};

static const char *mode_names[] = { "80x25", "160x45", "160x60", "160x80" };

static void item_key(const mitem_t *it, char *k, int max)
{
	switch (it->cmd) {
	case C_TABSIZE: snprintf(k, max, "%d", tabw); return;
	case C_TABS: snprintf(k, max, "%s", opt_tabs ? "On" : "Off (spaces)"); return;
	case C_AUTOIND: snprintf(k, max, "%s", opt_autoind ? "On" : "Off"); return;
	case C_LINENUM: snprintf(k, max, "%s", opt_ln ? "On" : "Off"); return;
	case C_CASE: snprintf(k, max, "%s", opt_case ? "On" : "Off"); return;
	case C_MODE: {
		const int m = API->con_mode(-1);
		snprintf(k, max, "%s", m >= 0 && m < 4 ? mode_names[m] : "?");
		return;
	}
	case C_MSGWIN: snprintf(k, max, "%s", show_msgs ? "On" : "Off"); return;
	}
	snprintf(k, max, "%s", it->key);
}

static int build_menu(int m, mitem_t *out, char names[MAXBUF][64])
{
	int n = 0;
	for (int i = 0; i < menu_n[m]; i++)
		out[n++] = menus[m][i];
	if (m == 6)
		for (int i = 0; i < nbuf; i++) {
			snprintf(names[i], 64, "~%d~ %.40s%s", i + 1, bufs[i]->fname[0] ? base_name(bufs[i]->fname) : "UNTITLED",
			         modified(bufs[i]) ? " *" : "");
			out[n].name = names[i];
			out[n].key = i == cur ? "*" : "";
			out[n].cmd = C_WIN0 + i;
			n++;
		}
	return n;
}

static int hot_of(const char *name)
{
	const char *t = strchr(name, '~');
	return t ? toupper((unsigned char)t[1]) : 0;
}

static int menu_letter(int k)
{
	static const struct { int code; char c; } map[] = {
		{ 0x121, 'F' }, { 0x112, 'E' }, { 0x11F, 'S' }, { 0x12E, 'C' },
		{ 0x113, 'R' }, { 0x118, 'O' }, { 0x111, 'W' }, { 0x123, 'H' },
	};
	for (unsigned i = 0; i < sizeof(map) / sizeof(map[0]); i++)
		if (map[i].code == k)
			return (int)i;
	return -1;
}

/* the menu whose title is at column c, or -1 */
static int menu_at(int c)
{
	for (int i = 0; i < NMENU; i++) {
		int l = 2;
		for (const char *s = menu_names[i]; *s; s++)
			l += *s != '~';
		if (c >= menu_x[i] && c < menu_x[i] + l)
			return i;
	}
	return -1;
}

static int menu_run(int m)
{
	mitem_t items[40];
	char names[MAXBUF][64];
	int sel = 0;
	int shown = -1;   /* the menu whose box is on the screen */
	for (;;) {
		const int n = build_menu(m, items, names);
		if (sel >= n)
			sel = 0;
		while (items[sel].name[0] == '-')
			sel++;
		/* the editor under the box is drawn again only when another menu opens:
		 * drawing it on every key made the box flash */
		if (m != shown) {
			draw();
			draw_menubar(m);
			shown = m;
		}
		int w = 0, kw = 0;
		for (int i = 0; i < n; i++) {
			char k[40];
			item_key(&items[i], k, sizeof(k));
			int l = 0;
			for (const char *s = items[i].name; *s; s++)
				l += *s != '~';
			if (l > w) w = l;
			if ((int)strlen(k) > kw) kw = strlen(k);
		}
		const int bw = w + kw + 6 < cols ? w + kw + 6 : cols;
		int x = menu_x[m];
		if (x + bw > cols)
			x = cols - bw;
		box(x, 1, bw, n + 2, A_BOX, NULL);
		for (int i = 0; i < n; i++) {
			const int s = i == sel;
			if (items[i].name[0] == '-') {
				row_fill(bw, (char)0xC4, A_BOX);
				rowc[0] = (char)0xC7;
				rowc[bw - 1] = (char)0xB6;
				put_row(x, 2 + i, rowc, rowa, bw);
				continue;
			}
			row_fill(bw - 2, ' ', s ? A_BOXSEL : A_BOX);
			row_str(1, items[i].name, s ? A_BOXSEL : A_BOX, s ? A_BOXSEL : A_BOXHOT);
			char k[40];
			item_key(&items[i], k, sizeof(k));
			row_str(bw - 3 - (int)strlen(k), k, s ? A_BOXSEL : A_BOX, 0);
			put_row(x + 1, 2 + i, rowc, rowa, bw - 2);
		}
		API->con_cursor(0);
		const int k = getkey();
		if (k == P4DOS_KEY_MOUSE) {
			const int mc = mev.col, mr = mev.row;
			const int in_box = mc > x && mc < x + bw - 1 && mr >= 2 && mr < 2 + n && items[mr - 2].name[0] != '-';
			const int held = (mev.buttons & P4DOS_MOUSE_LEFT) != 0;
			if (mr == 0 && (mev.type == P4DOS_MOUSE_EV_DOWN || held)) {
				const int hm = menu_at(mc);
				if (hm >= 0 && hm != m) {
					m = hm;
					sel = 0;
				} else if (hm == m && mev.type == P4DOS_MOUSE_EV_DOWN) {
					redraw_all();
					return 0;
				}
				continue;
			}
			if (in_box && (mev.type == P4DOS_MOUSE_EV_MOVE || mev.type == P4DOS_MOUSE_EV_DOWN))
				sel = mr - 2;
			else if (in_box && mev.type == P4DOS_MOUSE_EV_UP) {
				redraw_all();
				return items[mr - 2].cmd;
			} else if (mev.type == P4DOS_MOUSE_EV_DOWN && !(mc >= x && mc < x + bw && mr >= 1 && mr < 3 + n)) {
				redraw_all();
				return 0;
			}
			continue;
		}
		if (k == P4DOS_KEY_ESC || k == P4DOS_KEY_F10) {
			redraw_all();
			return 0;
		}
		const int ml = menu_letter(k);
		if (ml >= 0) {
			m = ml;
			sel = 0;
			continue;
		}
		if (k == P4DOS_KEY_LEFT || k == P4DOS_KEY_RIGHT) {
			m = (m + (k == P4DOS_KEY_LEFT ? NMENU - 1 : 1)) % NMENU;
			sel = 0;
			continue;
		}
		if (k == P4DOS_KEY_UP || k == P4DOS_KEY_DOWN) {
			const int d = k == P4DOS_KEY_UP ? n - 1 : 1;
			do
				sel = (sel + d) % n;
			while (items[sel].name[0] == '-');
			continue;
		}
		if (k == P4DOS_KEY_HOME) { sel = 0; continue; }
		if (k == P4DOS_KEY_END) { sel = n - 1; continue; }
		if (k == P4DOS_KEY_ENTER) {
			redraw_all();
			return items[sel].cmd;
		}
		if (k > 0 && k < 0x100)
			for (int i = 0; i < n; i++)
				if (items[i].name[0] != '-' && hot_of(items[i].name) == toupper(k)) {
					redraw_all();
					return items[i].cmd;
				}
	}
}

/* ---------------- help ---------------- */

static void help(void)
{
	static const char *h[] = {
		"Editing",
		"  Arrows, PgUp, PgDn, Home, End   move (Home: text, then column 1)",
		"  Ctrl+Left/Right                 word by word",
		"  Ctrl+Home/End, Ctrl+PgUp/PgDn   start / end of the file",
		"  Ctrl+Up/Down                    scroll a line",
		"  Shift + any of these            select",
		"  Ctrl+A                          select all",
		"  Ctrl+X, Ctrl+C, Ctrl+V          cut, copy, paste (no selection: the line)",
		"  Shift+Del, Ctrl+Ins, Shift+Ins  cut, copy, paste",
		"  Ctrl+Z, Ctrl+Shift+Z            undo, redo",
		"  Ctrl+Y / Ctrl+D                 delete / duplicate the line",
		"  Tab, Shift+Tab                  indent (with a selection: the lines)",
		"  Ins                             insert or overwrite",
		"Find",
		"  Ctrl+F, F3 or Ctrl+L            find, find next",
		"  Ctrl+R, Ctrl+G, Ctrl+]          replace, go to line, matching bracket",
		"Files and windows",
		"  Ctrl+N, Ctrl+O, F2 or Ctrl+S    new, open, save",
		"  Alt+F3 or Ctrl+W                close",
		"  Alt+1..9, Ctrl+Tab              go to a file",
		"  Alt+X or Ctrl+Q                 exit (the open files come back next time)",
		"Compile and run",
		"  F9                              build (saves the files first)",
		"  Alt+F9                          compile to an object",
		"  Ctrl+F9                         build if needed, then run",
		"  F6                              to the messages and back",
		"  Alt+F8 / Alt+F7                 next / previous error",
		"  Enter on a message              go to its line",
		"Menus: F10 or Alt + the red letter.  Esc: leave the selection.",
		"",
		"A project (Compile > Project) is a text file .PRJ: one source per line,",
		"-o NAME.ELF for the program, other lines starting with - are options.",
	};
	const int nh = sizeof(h) / sizeof(h[0]);
	int w = 0;
	for (int i = 0; i < nh; i++)
		if ((int)strlen(h[i]) > w)
			w = strlen(h[i]);
	w += 4;
	if (w > cols)
		w = cols;
	const int bh = nh + 2 < rows ? nh + 2 : rows, lh = bh - 2;
	const int x = (cols - w) / 2, y = (rows - bh) / 2;
	int t = 0;
	for (;;) {
		box(x, y, w, bh, A_BOX, lh < nh ? "Keys (Up/Down scroll, Esc closes)" : "Keys (Esc closes)");
		for (int i = 0; i < lh; i++)
			box_text(x + 2, y + 1 + i, w - 4, t + i < nh ? h[t + i] : "",
			         t + i < nh && h[t + i][0] != ' ' ? A_BOXHOT : A_BOX);
		API->con_cursor(0);
		const int k = getkey();
		if (k == P4DOS_KEY_MOUSE) {
			if (mev.type == P4DOS_MOUSE_EV_WHEEL) {
				t -= mev.wheel * 3;
				if (t > nh - lh) t = nh - lh;
				if (t < 0) t = 0;
				continue;
			}
			if (mev.type == P4DOS_MOUSE_EV_DOWN)
				break;
			continue;
		}
		if (k == P4DOS_KEY_DOWN && t + lh < nh)
			t++;
		else if (k == P4DOS_KEY_UP && t > 0)
			t--;
		else if (k == P4DOS_KEY_PGDN)
			t = nh - lh > 0 ? nh - lh : 0;
		else if (k == P4DOS_KEY_PGUP)
			t = 0;
		else if (k != P4DOS_KEY_DOWN && k != P4DOS_KEY_UP)
			break;
	}
	redraw_all();
}

/* ---------------- commands ---------------- */

static int quit_ok(void)
{
	for (int i = 0; i < nbuf; i++)
		if (!close_ok(i))
			return 0;
	return 1;
}

static int want_exit;

static void do_cmd(int c)
{
	buf_t *b = B;
	switch (c) {
	case C_NEW: new_file(); break;
	case C_OPEN: {
		char p[PATHMAX];
		if (open_dialog("Open", NULL, p)) {
			const int e = strlen(p);
			if (e > 4 && !strcasecmp(p + e - 4, ".PRJ"))
				set_project(p);
			else
				open_file(p);
		}
		break;
	}
	case C_SAVE: save_buf(cur); break;
	case C_SAVEAS: save_buf_as(cur); redraw_all(); break;
	case C_SAVEALL: if (save_all()) snprintf(msg, sizeof(msg), "All saved"); break;
	case C_CLOSE: close_buf(); break;
	case C_SHELL: dos_shell(); break;
	case C_EXIT: if (quit_ok()) want_exit = 1; break;
	case C_UNDO: undo(b); break;
	case C_REDO: redo(b); break;
	case C_CUT: copy(1); break;
	case C_COPY: copy(0); break;
	case C_PASTE: paste(); break;
	case C_SELALL:
		b->sel = 1; b->sy = 0; b->sx = 0;
		b->cy = b->nl - 1; b->cx = b->L[b->cy].len;
		break;
	case C_DELLINE: delete_line(); break;
	case C_DUPLINE: dup_line(); break;
	case C_INDENT: indent_lines(1); break;
	case C_UNINDENT: indent_lines(-1); break;
	case C_FIND: find(); break;
	case C_REPLACE: replace(); break;
	case C_FINDNEXT:
		if (!find_s[0])
			find();
		else
			find_next();
		break;
	case C_GOTO: go_line(); break;
	case C_MATCH: match_brace(); break;
	case C_NEXTMSG: next_msg(1); break;
	case C_PREVMSG: next_msg(-1); break;
	case C_BUILD: compile(0); break;
	case C_COMPOBJ: compile(1); break;
	case C_PROJECT: {
		char p[PATHMAX];
		if (open_dialog("Project", "*.PRJ", p))
			set_project(p);
		break;
	}
	case C_EDITPRJ:
		if (proj[0])
			open_file(proj);
		else
			snprintf(msg, sizeof(msg), "No project: Compile > Project chooses one");
		break;
	case C_CLOSEPRJ:
		proj[0] = 0;
		snprintf(msg, sizeof(msg), "No project: F9 builds the current file");
		break;
	case C_CCOPTS:
		input_box("Compiler options", "Options for CC (e.g. -DDEBUG -I INC -Wall):", cc_opts, sizeof(cc_opts));
		redraw_all();
		break;
	case C_RUN: run(); break;
	case C_ARGS:
		input_box("Arguments", "Arguments for the program:", run_args, sizeof(run_args));
		redraw_all();
		break;
	case C_TABSIZE:
		tabw = tabw == 2 ? 4 : tabw == 4 ? 8 : 2;
		snprintf(msg, sizeof(msg), "Tab size %d", tabw);
		break;
	case C_TABS: opt_tabs = !opt_tabs; break;
	case C_AUTOIND: opt_autoind = !opt_autoind; break;
	case C_LINENUM: opt_ln = !opt_ln; break;
	case C_CASE: opt_case = !opt_case; break;
	case C_MODE: {
		int m = API->con_mode(-1);
		m = m < 0 ? 0 : (m + 1) % 4;
		if (API->con_mode(m) >= 0)
			ide_mode = m;
		API->con_setattr(A_PLAIN);
		API->con_clear();
		free(shadow);
		shadow = NULL;
		layout();
		snprintf(msg, sizeof(msg), "Screen %s", mode_names[ide_mode >= 0 ? ide_mode : 0]);
		break;
	}
	case C_NEXTWIN: cur = (cur + 1) % nbuf; break;
	case C_PREVWIN: cur = (cur + nbuf - 1) % nbuf; break;
	case C_MSGWIN:
		show_msgs = !show_msgs;
		if (!show_msgs)
			focus_msgs = 0;
		break;
	case C_MSGFOCUS:
		if (focus_msgs) {
			focus_msgs = 0;
		} else {
			show_msgs = focus_msgs = 1;
			if (msel < 0 && nm)
				msel = 0;
		}
		break;
	case C_HELP: help(); break;
	case C_ABOUT:
		ask_box("About", "P4-DOS IDE 1.0\n\nEditor and front end for CC (TinyCC 0.9.28 for P4-DOS).\n"
		        "Settings and open files: " INI_PATH "\n\nPress a key", "");
		redraw_all();
		break;
	default:
		if (c >= C_WIN0 && c < C_WIN0 + nbuf)
			cur = c - C_WIN0;
		break;
	}
}

static int key_cmd(int k, uint32_t mods);

/* the cursor to the text at screen row y of the text area, column c */
static void place(buf_t *b, int y, int c)
{
	int li = b->top + y;
	if (li >= b->nl)
		li = b->nl - 1;
	if (li < 0)
		li = 0;
	b->cy = li;
	b->cx = c < gw ? 0 : idx_at(&b->L[li], c - gw + b->left);
	b->want = dcol(&b->L[li], b->cx);
}

static void select_word(buf_t *b)
{
	const line_t *l = &b->L[b->cy];
	int s = b->cx, e = b->cx;
	if (e < l->len && wclass(l->s[e]) == 2) {
		while (s > 0 && wclass(l->s[s - 1]) == 2)
			s--;
		while (e < l->len && wclass(l->s[e]) == 2)
			e++;
		b->sel = 1;
		b->sy = b->cy;
		b->sx = s;
		b->cx = e;
		b->want = dcol(l, e);
	}
}

static void mouse_main(void)
{
	buf_t *b = B;
	const int c = mev.col, r = mev.row;
	if (mev.type == P4DOS_MOUSE_EV_WHEEL) {
		const int d = -mev.wheel * 3;
		if (show_msgs && r > my) {
			msel += d;
			if (msel >= nm) msel = nm - 1;
			if (msel < 0) msel = nm ? 0 : -1;
			return;
		}
		b->top += d;
		if (b->top > b->nl - 1) b->top = b->nl - 1;
		if (b->top < 0) b->top = 0;
		if (b->cy < b->top) b->cy = b->top;
		if (b->cy >= b->top + eh) b->cy = b->top + eh - 1;
		if (b->cy >= b->nl) b->cy = b->nl - 1;
		b->cx = idx_at(&b->L[b->cy], b->want);
		return;
	}
	if (mev.type == P4DOS_MOUSE_EV_UP) {
		dragging = 0;
		return;
	}
	if (mev.type == P4DOS_MOUSE_EV_MOVE) {
		if (!dragging || !(mev.buttons & P4DOS_MOUSE_LEFT)) {
			dragging = 0;
			return;
		}
		int y = r - ey0;
		if (y < 0) {
			y = 0;
			if (b->top > 0) b->top--;
		}
		if (y >= eh) {
			y = eh - 1;
			if (b->top + eh < b->nl) b->top++;
		}
		place(b, y, c);
		return;
	}
	if (mev.type != P4DOS_MOUSE_EV_DOWN || mev.button != P4DOS_MOUSE_LEFT)
		return;
	if (r == 0) {
		const int m = menu_at(c);
		if (m >= 0) {
			const int cmd = menu_run(m);
			if (cmd)
				do_cmd(cmd);
		}
		return;
	}
	if (r == 1) {
		for (int i = 0; i < nbuf; i++)
			if (c >= tab_x0[i] && c < tab_x1[i])
				cur = i;
		return;
	}
	if (r == rows - 1) {
		for (int i = 0; i < NST; i++)
			if (c >= st_x0[i] && c < st_x1[i]) {
				if (st_items[i].key == P4DOS_KEY_F10) {
					const int cmd = menu_run(0);
					if (cmd)
						do_cmd(cmd);
				} else {
					do_cmd(key_cmd(st_items[i].key, 0));
				}
			}
		return;
	}
	if (show_msgs && r == my) {
		do_cmd(C_MSGFOCUS);
		return;
	}
	if (show_msgs && r > my && r <= my + mh) {
		const int i = mtop + r - my - 1;
		if (i < nm) {
			msel = i;
			focus_msgs = 1;
			if (mev.clicks >= 2 && goto_msg(i))
				focus_msgs = 0;
		}
		return;
	}
	if (r >= ey0 && r < ey0 + eh) {
		focus_msgs = 0;
		const int oy = b->cy, ox = b->cx;
		place(b, r - ey0, c);
		if (mev.mods & P4DOS_MOD_SHIFT) {
			if (!b->sel) {
				b->sel = 1;
				b->sy = oy;
				b->sx = ox;
			}
		} else {
			/* the anchor of a drag */
			b->sel = 1;
			b->sy = b->cy;
			b->sx = b->cx;
		}
		dragging = 1;
		if (mev.clicks >= 2) {
			select_word(b);
			dragging = 0;
		}
	}
}

static int msgs_key(int k)
{
	switch (k) {
	case P4DOS_KEY_UP: if (msel > 0) msel--; return 1;
	case P4DOS_KEY_DOWN: if (msel < nm - 1) msel++; return 1;
	case P4DOS_KEY_PGUP: msel = msel > mh ? msel - mh : 0; return 1;
	case P4DOS_KEY_PGDN: msel = msel + mh < nm ? msel + mh : nm - 1; return 1;
	case P4DOS_KEY_HOME: msel = nm ? 0 : -1; return 1;
	case P4DOS_KEY_END: msel = nm - 1; return 1;
	case P4DOS_KEY_ENTER:
		if (goto_msg(msel))
			focus_msgs = 0;
		return 1;
	case P4DOS_KEY_ESC:
		focus_msgs = 0;
		return 1;
	}
	return 0;
}

static int key_cmd(int k, uint32_t mods)
{
	const int shift = (mods & P4DOS_MOD_SHIFT) != 0;
	switch (k) {
	case P4DOS_KEY_F1: return C_HELP;
	case P4DOS_KEY_F2: case 19: return C_SAVE;
	case P4DOS_KEY_F3: case 12: return C_FINDNEXT;
	case P4DOS_KEY_F6: return C_MSGFOCUS;
	case P4DOS_KEY_F9: return C_BUILD;
	case P4DOS_KEY_CTRL_TAB: return shift ? C_PREVWIN : C_NEXTWIN;
	case 14: return C_NEW;
	case 15: return C_OPEN;
	case 23: return C_CLOSE;
	case 17: case KEY_ALT_X: return C_EXIT;
	case 26: return shift ? C_REDO : C_UNDO;
	case 24: return C_CUT;
	case 3: return C_COPY;
	case 22: return C_PASTE;
	case 1: return C_SELALL;
	case 25: return C_DELLINE;
	case 4: return C_DUPLINE;
	case 6: return C_FIND;
	case 18: return C_REPLACE;
	case 7: return C_GOTO;
	case KEY_CTRL_RBRACKET: return C_MATCH;
	case P4DOS_KEY_SHIFT_TAB: return C_UNINDENT;
	case P4DOS_KEY_CTRL_INS: return C_COPY;
	}
	if (k == P4DOS_KEY_CTRL_F(9)) return C_RUN;
	if (k == P4DOS_KEY_ALT_F(9)) return C_COMPOBJ;
	if (k == P4DOS_KEY_ALT_F(3)) return C_CLOSE;
	if (k == P4DOS_KEY_ALT_F(7)) return C_PREVMSG;
	if (k == P4DOS_KEY_ALT_F(8)) return C_NEXTMSG;
	if (k == P4DOS_KEY_DEL && shift) return C_CUT;
	if (k == P4DOS_KEY_INS && shift) return C_PASTE;
	if (k >= 0x178 && k <= 0x180 && k - 0x178 < nbuf) return C_WIN0 + (k - 0x178);
	return 0;
}

static void colours(void)
{
	A_MENU = P4DOS_ATTR(P4DOS_BLACK, P4DOS_LIGHTGRAY);
	A_MENUHOT = P4DOS_ATTR(P4DOS_RED, P4DOS_LIGHTGRAY);
	A_MENUSEL = P4DOS_ATTR(P4DOS_BLACK, P4DOS_GREEN);
	A_MENUSELHOT = P4DOS_ATTR(P4DOS_RED, P4DOS_GREEN);
	A_TAB = P4DOS_ATTR(P4DOS_BLACK, P4DOS_CYAN);
	A_TABACT = P4DOS_ATTR(P4DOS_WHITE, P4DOS_BLUE);
	A_STATUS = P4DOS_ATTR(P4DOS_BLACK, P4DOS_LIGHTGRAY);
	A_STATUSHOT = P4DOS_ATTR(P4DOS_RED, P4DOS_LIGHTGRAY);
	A_MSG = P4DOS_ATTR(P4DOS_YELLOW, P4DOS_RED);
	A_GUTTER = P4DOS_ATTR(P4DOS_CYAN, P4DOS_BLUE);
	A_GUTTERCUR = P4DOS_ATTR(P4DOS_LIGHTCYAN, P4DOS_BLUE);
	A_SEL = P4DOS_ATTR(P4DOS_BLACK, P4DOS_LIGHTGRAY);
	A_ERRLINE = P4DOS_ATTR(P4DOS_WHITE, P4DOS_RED);
	A_PLAIN = P4DOS_ATTR(P4DOS_WHITE, P4DOS_BLUE);
	A_BOX = P4DOS_ATTR(P4DOS_BLACK, P4DOS_LIGHTGRAY);
	A_BOXHOT = P4DOS_ATTR(P4DOS_RED, P4DOS_LIGHTGRAY);
	A_BOXSEL = P4DOS_ATTR(P4DOS_BLACK, P4DOS_GREEN);
	A_FIELD = P4DOS_ATTR(P4DOS_WHITE, P4DOS_BLUE);
	A_MSGBAR = P4DOS_ATTR(P4DOS_BLACK, P4DOS_CYAN);
	A_MSGBARF = P4DOS_ATTR(P4DOS_WHITE, P4DOS_CYAN);
	A_MTEXT = P4DOS_ATTR(P4DOS_LIGHTGRAY, P4DOS_BLACK);
	A_MWARN = P4DOS_ATTR(P4DOS_YELLOW, P4DOS_BLACK);
	A_MERR = P4DOS_ATTR(P4DOS_LIGHTRED, P4DOS_BLACK);
	A_MSEL = P4DOS_ATTR(P4DOS_BLACK, P4DOS_CYAN);
	hl_attr[H_TEXT] = P4DOS_ATTR(P4DOS_YELLOW, P4DOS_BLUE);
	hl_attr[H_KEY] = P4DOS_ATTR(P4DOS_WHITE, P4DOS_BLUE);
	hl_attr[H_COMMENT] = P4DOS_ATTR(P4DOS_LIGHTGRAY, P4DOS_BLUE);
	hl_attr[H_PRE] = P4DOS_ATTR(P4DOS_LIGHTGREEN, P4DOS_BLUE);
	hl_attr[H_STR] = P4DOS_ATTR(P4DOS_LIGHTCYAN, P4DOS_BLUE);
	hl_attr[H_NUM] = P4DOS_ATTR(P4DOS_LIGHTMAGENTA, P4DOS_BLUE);
	hl_attr[H_PUNCT] = P4DOS_ATTR(P4DOS_YELLOW, P4DOS_BLUE);
}

int main(int argc, char **argv)
{
	colours();
	const char *cs = API->env_get("COMSPEC");
	snprintf(comspec, sizeof(comspec), "%s", cs ? cs : "C:\\P4DOS\\KERNEL.ELF");
	find_cc();
	const int orig_mode = API->con_mode(-1);
	const uint8_t old_attr = API->con_getattr();

	ini_load(0);
	if (ide_mode >= 0 && ide_mode != orig_mode && API->con_mode(ide_mode) < 0)
		ide_mode = -1;
	if (ide_mode < 0)
		ide_mode = orig_mode;
	layout();
	if (rows < 10 || cols < 40) {
		printf("IDE: the screen is too small\n");
		return 1;
	}
	if (argc > 1) {
		for (int i = 1; i < argc; i++) {
			const int e = strlen(argv[i]);
			if (e > 4 && !strcasecmp(argv[i] + e - 4, ".PRJ"))
				set_project(argv[i]);
			else
				open_file(argv[i]);
		}
	} else {
		ini_load(1);
	}
	if (!nbuf)
		new_file();
	if (!nbuf) {
		printf("IDE: not enough memory\n");
		return 1;
	}
	if (!msg[0])
		snprintf(msg, sizeof(msg), "F1: keys   F10: menu   F9: compile   Ctrl+F9: run");

	API->con_setattr(A_PLAIN);
	API->con_clear();
	redraw_all();
	if (API->version >= 7)
		API->mouse_mode(P4DOS_MOUSE_BUTTONS | P4DOS_MOUSE_MOVE | P4DOS_MOUSE_CURSOR);

	while (!want_exit) {
		draw();
		const int k = getkey();
		const uint32_t mods = API->con_key_mods();
		if (k == P4DOS_KEY_MOUSE) {
			/* a movement keeps the message on the status line */
			if (mev.type != P4DOS_MOUSE_EV_MOVE)
				msg[0] = 0;
			B->merge = 0;
			mouse_main();
			if (B->cy >= B->nl)
				B->cy = B->nl - 1;
			if (B->cx > B->L[B->cy].len)
				B->cx = B->L[B->cy].len;
			continue;
		}
		msg[0] = 0;
		typing = 0;
		const int cb = cur;

		const int ml = menu_letter(k);
		int c = 0, handled = 0;
		if (k == P4DOS_KEY_F10 || ml >= 0) {
			c = menu_run(ml >= 0 ? ml : 0);
			handled = 1;
		} else if (focus_msgs && msgs_key(k)) {
			handled = 1;
		} else {
			c = key_cmd(k, mods);
		}
		if (c) {
			do_cmd(c);
		} else if (!handled && !focus_msgs) {
			buf_t *b = B;
			const int sel_keys = (mods & P4DOS_MOD_SHIFT) != 0;
			const int ox = b->cx, oy = b->cy;
			if ((k >= P4DOS_KEY_HOME && k <= P4DOS_KEY_PGDN) || (k >= P4DOS_KEY_CTRL_LEFT && k <= P4DOS_KEY_CTRL_HOME) ||
			    k == P4DOS_KEY_CTRL_PGUP || k == P4DOS_KEY_CTRL_UP || k == P4DOS_KEY_CTRL_DOWN) {
				if (move(k)) {
					if (sel_keys) {
						if (!b->sel) {
							b->sel = 1;
							b->sy = oy;
							b->sx = ox;
						}
					} else {
						b->sel = 0;
					}
				}
			} else {
				switch (k) {
				case P4DOS_KEY_INS: insert_mode = !insert_mode; break;
				case P4DOS_KEY_ENTER: enter(); break;
				case P4DOS_KEY_BACKSPACE: backspace(); break;
				case P4DOS_KEY_DEL: del(); break;
				case P4DOS_KEY_ESC: b->sel = 0; break;
				case P4DOS_KEY_TAB: {
					int y1, x1, y2, x2;
					if (sel_range(b, &y1, &x1, &y2, &x2) && y1 != y2) {
						indent_lines(1);
					} else if (opt_tabs) {
						type_char('\t');
					} else {
						const int n = tabw - dcol(&b->L[b->cy], b->cx) % tabw;
						char sp[17];
						memset(sp, ' ', n);
						insert_text(sp, n);
					}
					break;
				}
				default:
					if (k >= 0x20 && k <= 0xFF && k != 0x7F)
						type_char(k);
					break;
				}
			}
		}
		if (cb < nbuf)
			bufs[cb]->merge = typing;
		if (B->cy >= B->nl)
			B->cy = B->nl - 1;
		if (B->cx > B->L[B->cy].len)
			B->cx = B->L[B->cy].len;
	}
	ini_save();
	if (API->version >= 7)
		API->mouse_mode(0);
	if (API->con_mode(-1) != orig_mode && orig_mode >= 0)
		API->con_mode(orig_mode);
	API->con_setattr(old_attr);
	API->con_clear();
	API->con_cursor(1);
	return 0;
}
