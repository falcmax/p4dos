/*
 * P4-DOS KERNEL.ELF: the command interpreter (the COMMAND.COM of P4-DOS).
 *
 * Loaded by the BIOS from \P4DOS\KERNEL.ELF on C: or D:. Runs CONFIG.SYS and AUTOEXEC.BAT
 * from the boot drive's root (unless the BIOS says P4BOOT=CLEAN: F5 at the POST, or Startup
 * Files disabled in Setup; P4BOOT=STEP, F8, asks for each line), then reads commands. Internal commands are below; anything else is run as
 * a program (.ELF, looked up in the current directory and along PATH) or a batch file (.BAT).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include "p4dos.h"

P4DOS_PROGRAM(64 * 1024, P4DOS_PROG_SYSTEM);

#define OS_VERSION "0.3"
#define API p4dos_api
#define MAX_ARGS 32
#define LINE 128

static int s_echo = 1;
static int s_exit;
static int s_errorlevel;
static int s_batch_depth;

static void attr(uint8_t a) { API->con_setattr(a); }

static void err(int e)
{
	printf("%s\n", API->strerror(-e));
}

/* Ctrl-C / Esc pressed? (consumes the key) */
static int interrupted(void)
{
	if (!API->con_kbhit())
		return 0;
	int k = API->con_getkey();
	if (k == 3 || k == P4DOS_KEY_ESC) {
		printf("^C\n");
		return 1;
	}
	return 0;
}

/* standard channels sent somewhere else than the console by > < | (API 4) */
static int std_redirected(int std)
{
	return API->version >= 4 && API->f_redirect(std, P4DOS_STD_QUERY) != P4DOS_STD_CON;
}

/* "Press any key" pause, for /P; returns 1 if the user asked to stop */
static int page_pause(int *lines)
{
	if (std_redirected(1))
		return 0;
	int rows;
	API->con_size(NULL, &rows);
	if (++*lines < rows - 1)
		return 0;
	*lines = 0;
	printf("Press any key to continue . . .");
	fflush(stdout);
	int k = API->con_getkey();
	printf("\r                                \r");
	return k == 3 || k == P4DOS_KEY_ESC;
}

/* ---------------- wildcards ---------------- */

static int wild_match(const char *pat, const char *s)
{
	/* DOS: "*.*" and "*" match everything */
	if (!strcmp(pat, "*.*"))
		pat = "*";
	while (*pat) {
		if (*pat == '*') {
			pat++;
			if (!*pat)
				return 1;
			for (; *s; s++)
				if (wild_match(pat, s))
					return 1;
			return wild_match(pat, s);
		}
		if (!*s)
			return 0;
		if (*pat != '?' && toupper((unsigned char)*pat) != toupper((unsigned char)*s))
			return 0;
		pat++;
		s++;
	}
	return *s == 0;
}

static int has_wild(const char *s)
{
	return strpbrk(s, "*?") != NULL;
}

/* split "C:\DIR\*.ELF" into directory "C:\DIR" and pattern "*.ELF" */
static void split_path(const char *path, char *dir, size_t dmax, char *pat, size_t pmax)
{
	const char *slash = NULL;
	for (const char *c = path; *c; c++)
		if (*c == '\\' || *c == '/' || (*c == ':' && c == path + 1))
			slash = c;
	if (!slash) {
		snprintf(dir, dmax, ".");
		snprintf(pat, pmax, "%s", path);
	} else if (*slash == ':') {
		snprintf(dir, dmax, "%.*s", (int)(slash - path + 1), path);
		snprintf(pat, pmax, "%s", slash + 1);
	} else {
		int n = slash - path;
		if (n == 0 || (n == 2 && path[1] == ':'))
			n++;   /* keep the root backslash */
		snprintf(dir, dmax, "%.*s", n, path);
		snprintf(pat, pmax, "%s", slash + 1);
	}
	if (!pat[0])
		snprintf(pat, pmax, "*");
}

static void join(char *out, size_t max, const char *dir, const char *name)
{
	const size_t n = strlen(dir);
	if (!strcmp(dir, "."))
		snprintf(out, max, "%s", name);
	else if (n && (dir[n - 1] == '\\' || dir[n - 1] == ':'))
		snprintf(out, max, "%s%s", dir, name);
	else
		snprintf(out, max, "%s\\%s", dir, name);
}

static int is_dir(const char *path)
{
	p4dos_stat_t st = { .size = sizeof(st) };
	return API->f_stat(path, &st) == 0 && (st.attr & P4DOS_ATTR_DIR);
}

/* ---------------- formatting ---------------- */

/* newlib-nano's printf has no %llu: digits by hand, with '.' thousands separators */
static void fmt_num(char *out, size_t max, unsigned long long v)
{
	char tmp[32];
	int n = 0;
	do {
		tmp[n++] = (char)('0' + (int)(v % 10));
		v /= 10;
	} while (v && n < 31);
	int o = 0;
	for (int i = n - 1; i >= 0 && o < (int)max - 1; i--) {
		out[o++] = tmp[i];
		if (i && i % 3 == 0 && o < (int)max - 1)
			out[o++] = '.';
	}
	out[o] = 0;
}

static void fmt_time(char *out, size_t max, int64_t t)
{
	/* civil from days (inverse of the SDK's days_from_civil) */
	int64_t days = t / 86400, secs = t % 86400;
	if (secs < 0) {
		secs += 86400;
		days--;
	}
	days += 719468;
	const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
	const unsigned doe = (unsigned)(days - era * 146097);
	const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const unsigned mp = (5 * doy + 2) / 153;
	const unsigned d = doy - (153 * mp + 2) / 5 + 1;
	const unsigned m = mp < 10 ? mp + 3 : mp - 9;
	const int y = (int)(yoe + era * 400 + (m <= 2));
	snprintf(out, max, "%02u/%02u/%04d  %02d:%02d", d, m, y, (int)(secs / 3600), (int)(secs / 60 % 60));
}

/* ---------------- commands ---------------- */

static int cmd_cd(int argc, char **argv)
{
	char buf[300];
	if (argc < 2) {
		API->dir_get(0, buf, sizeof(buf));
		printf("%s\n", buf);
		return 0;
	}
	if (strlen(argv[1]) == 2 && argv[1][1] == ':') {
		int r = API->dir_get(argv[1][0], buf, sizeof(buf));
		if (r < 0) {
			err(r);
			return 1;
		}
		printf("%s\n", buf);
		return 0;
	}
	int r = API->dir_set(argv[1]);
	if (r < 0) {
		printf(r == -P4DOS_ENOENT || r == -P4DOS_ENOTDIR ? "Invalid directory\n" : "%s\n", API->strerror(-r));
		return 1;
	}
	return 0;
}

static int cmd_md(int argc, char **argv)
{
	if (argc < 2) {
		printf("Required parameter missing\n");
		return 1;
	}
	int r = API->f_mkdir(argv[1]);
	if (r < 0) {
		printf(r == -P4DOS_EEXIST ? "A subdirectory or file %s already exists.\n" : "Unable to create directory\n", argv[1]);
		return 1;
	}
	return 0;
}

static int cmd_rd(int argc, char **argv)
{
	if (argc < 2) {
		printf("Required parameter missing\n");
		return 1;
	}
	int r = API->f_rmdir(argv[1]);
	if (r < 0) {
		printf(r == -P4DOS_ENOTEMPTY ? "Invalid path, not directory,\nor directory not empty\n" : "%s\n", API->strerror(-r));
		return 1;
	}
	return 0;
}

/* calls fn(path, name) for every match of a (wildcard) path; returns matches or <0 */
static int for_each(const char *spec, int (*fn)(const char *path, const char *name, void *ctx), void *ctx, int dirs_too)
{
	char full[300], dir[300], pat[128], path[300];
	int r = API->path_full(spec, full, sizeof(full));
	if (r < 0)
		return r;
	if (!has_wild(full)) {
		p4dos_stat_t st = { .size = sizeof(st) };
		r = API->f_stat(full, &st);
		if (r < 0)
			return r;
		const char *name = strrchr(full, '\\');
		r = fn(full, name ? name + 1 : full, ctx);
		return r < 0 ? r : 1;
	}
	split_path(full, dir, sizeof(dir), pat, sizeof(pat));
	int h = API->d_open(dir);
	if (h < 0)
		return h;
	p4dos_dirent_t e = { .size = sizeof(e) };
	int n = 0;
	while (API->d_read(h, &e) > 0) {
		if (!wild_match(pat, e.name) || ((e.attr & P4DOS_ATTR_DIR) && !dirs_too))
			continue;
		join(path, sizeof(path), dir, e.name);
		r = fn(path, e.name, ctx);
		if (r < 0) {
			API->d_close(h);
			return r;
		}
		n++;
	}
	API->d_close(h);
	return n;
}

static int del_one(const char *path, const char *name, void *ctx)
{
	(void)name;
	(void)ctx;
	int r = API->f_unlink(path);
	if (r < 0)
		printf("%s: %s\n", path, API->strerror(-r));
	return 0;
}

static int cmd_del(int argc, char **argv)
{
	if (argc < 2) {
		printf("Required parameter missing\n");
		return 1;
	}
	const char *spec = argv[1];
	if (!strcmp(spec, "*.*") || !strcmp(spec, "*") || (strlen(spec) > 3 && !strcmp(spec + strlen(spec) - 3, "*.*"))) {
		printf("All files in directory will be deleted!\nAre you sure (Y/N)?");
		fflush(stdout);
		int k = API->con_getkey();
		printf("%c\n", isprint(k) ? k : ' ');
		if (toupper(k) != 'Y')
			return 1;
	}
	char full[300], buf[300];
	if (!has_wild(spec) && API->path_full(spec, full, sizeof(full)) == 0 && is_dir(full)) {
		join(buf, sizeof(buf), full, "*");
		spec = buf;
	}
	int r = for_each(spec, del_one, NULL, 0);
	if (r <= 0) {
		printf(r == 0 ? "File not found\n" : "%s\n", API->strerror(-r));
		return 1;
	}
	return 0;
}

static int copy_file(const char *src, const char *dst)
{
	int in = API->f_open(src, P4DOS_O_RDONLY);
	if (in < 0)
		return in;
	int out = API->f_open(dst, P4DOS_O_WRONLY | P4DOS_O_CREAT | P4DOS_O_TRUNC);
	if (out < 0) {
		API->f_close(in);
		return out;
	}
	const uint32_t bufsize = 64 * 1024;
	char *buf = malloc(bufsize);
	int r = buf ? 0 : -P4DOS_ENOMEM;
	while (r == 0) {
		int32_t n = API->f_read(in, buf, bufsize);
		if (n <= 0) {
			r = n;
			break;
		}
		int32_t w = API->f_write(out, buf, n);
		if (w != n)
			r = w < 0 ? w : -P4DOS_ENOSPC;
	}
	free(buf);
	API->f_close(in);
	int c = API->f_close(out);
	if (r == 0)
		r = c;
	if (r < 0) {
		API->f_unlink(dst);
		return r;
	}
	/* the copy keeps the date of the original, as in MS-DOS */
	p4dos_stat_t st = { .size = sizeof(st) };
	if (API->f_stat(src, &st) == 0 && st.mtime)
		API->f_utime(dst, st.mtime);
	return 0;
}

static int cmd_ren(int argc, char **argv)
{
	if (argc < 3) {
		printf("Required parameter missing\n");
		return 1;
	}
	/* the new name is in the old one's directory, as in DOS */
	char full[300], dir[300], pat[128], dst[300];
	API->path_full(argv[1], full, sizeof(full));
	split_path(full, dir, sizeof(dir), pat, sizeof(pat));
	if (strpbrk(argv[2], "\\:"))
		snprintf(dst, sizeof(dst), "%s", argv[2]);
	else
		join(dst, sizeof(dst), dir, argv[2]);
	int r = API->f_rename(full, dst);
	if (r < 0) {
		printf(r == -P4DOS_EEXIST ? "Duplicate file name or file not found\n" : "%s\n", API->strerror(-r));
		return 1;
	}
	return 0;
}

/* ---------------- directory trees: XCOPY, ATTRIB, TREE, DELTREE ---------------- */

/* every entry of a directory, read at once (so the handle is closed before going deeper) */
typedef struct {
	int n, cap;
	p4dos_dirent_t *e;
} dlist_t;

static int dlist_read(const char *dir, dlist_t *l)
{
	l->n = l->cap = 0;
	l->e = NULL;
	int h = API->d_open(dir);
	if (h < 0)
		return h;
	p4dos_dirent_t e = { .size = sizeof(e) };
	while (API->d_read(h, &e) > 0) {
		if (l->n == l->cap) {
			const int cap = l->cap ? l->cap * 2 : 16;
			p4dos_dirent_t *p = realloc(l->e, cap * sizeof(*p));
			if (!p) {
				API->d_close(h);
				free(l->e);
				l->e = NULL;
				return -P4DOS_ENOMEM;
			}
			l->e = p;
			l->cap = cap;
		}
		l->e[l->n++] = e;
	}
	API->d_close(h);
	return l->n;
}

/* a switch like /S (or /-Y): returns its letters upper-cased, or NULL for a non-switch */
static const char *opt(const char *a)
{
	static char o[8];
	if (a[0] != '/' || !a[1] || strlen(a) >= sizeof(o) + 1)
		return NULL;
	int i = 0;
	for (const char *c = a + 1; *c; c++)
		o[i++] = (char)toupper((unsigned char)*c);
	o[i] = 0;
	return o;
}

/* make a directory and the missing ones above it ("C:\A\B\C") */
static int make_dirs(const char *full)
{
	char p[300];
	snprintf(p, sizeof(p), "%s", full);
	for (char *c = p + 3; ; c++) {
		if (*c == '\\' || !*c) {
			const char keep = *c;
			*c = 0;
			if (!is_dir(p)) {
				int r = API->f_mkdir(p);
				if (r < 0)
					return r;
			}
			*c = keep;
			if (!keep)
				return 0;
		}
	}
}

/* one key out of the given upper-case letters (Enter = the first, Esc = 'N' if allowed) */
static int ask_key(const char *keys)
{
	fflush(stdout);
	for (;;) {
		int k = toupper(API->con_getkey());
		if (k == P4DOS_KEY_ENTER)
			k = keys[0];
		if (k == P4DOS_KEY_ESC || k == 3)
			k = strchr(keys, 'N') ? 'N' : 0;
		if (k && strchr(keys, k)) {
			printf("%c\n", k);
			return k;
		}
	}
}

/* ---- DIR ---- */

typedef struct {
	int wide, pause, bare, sub;
	uint32_t on, off;            /* entries need every attribute in on and none in off */
	char order[8];               /* sort keys N E S D G; lower case = reversed */
	int lines, stop, cols;
	unsigned files, dirs, tfiles, tdirs, listed;
	unsigned long long bytes, tbytes;
} dir_t;

static const char *s_dir_order;

static const char *name_ext(const char *n)
{
	const char *d = strrchr(n, '.');
	return d ? d + 1 : "";
}

static int dir_cmp(const void *a, const void *b)
{
	const p4dos_dirent_t *x = a, *y = b;
	for (const char *o = s_dir_order; *o; o++) {
		int r = 0;
		switch (toupper((unsigned char)*o)) {
		case 'N': r = strcasecmp(x->name, y->name); break;
		case 'E': r = strcasecmp(name_ext(x->name), name_ext(y->name)); break;
		case 'S': r = x->file_size < y->file_size ? -1 : x->file_size > y->file_size; break;
		case 'D': r = x->mtime < y->mtime ? -1 : x->mtime > y->mtime; break;
		case 'G': r = !(x->attr & P4DOS_ATTR_DIR) - !(y->attr & P4DOS_ATTR_DIR); break;
		}
		if (islower((unsigned char)*o))
			r = -r;
		if (r)
			return r;
	}
	return 0;
}

static void dir_nl(dir_t *d)
{
	printf("\n");
	if (d->pause && page_pause(&d->lines))
		d->stop = 1;
	if (interrupted())
		d->stop = 1;
}

static int dir_attr_ok(const dir_t *d, uint32_t attr)
{
	return (attr & d->on) == d->on && !(attr & d->off);
}

static void dir_summary(dir_t *d, unsigned files, unsigned long long bytes)
{
	char b[24];
	fmt_num(b, sizeof(b), bytes);
	printf("%16u file(s) %17s bytes", files, b);
	dir_nl(d);
}

/* one directory (and, with /S, those below it); returns <0 if it cannot be read */
static int dir_list(dir_t *d, const char *dir, const char *pat)
{
	dlist_t l;
	int r = dlist_read(dir, &l);
	if (r < 0)
		return r;
	if (d->order[0]) {
		s_dir_order = d->order;
		qsort(l.e, l.n, sizeof(*l.e), dir_cmp);
	}
	const int dots = !d->bare && strlen(dir) > 3 && wild_match(pat, "..") &&
	                 !(d->on & ~P4DOS_ATTR_DIR) && !(d->off & P4DOS_ATTR_DIR);
	int shown = 0;
	for (int i = 0; i < l.n; i++)
		if (wild_match(pat, l.e[i].name) && dir_attr_ok(d, l.e[i].attr))
			shown++;
	if (shown || (dots && !d->sub)) {
		unsigned files = 0, dirs = 0, col = 0;
		unsigned long long bytes = 0;
		char path[300];
		if (!d->bare) {
			printf(" Directory of %s", dir);
			dir_nl(d);
			dir_nl(d);
		}
		if (dots && !d->stop) {
			if (d->wide) {
				printf("%-16s%-16s", "[.]", "[..]");
				col = 2;
			} else {
				printf("%-20s<DIR>          .", "");
				dir_nl(d);
				printf("%-20s<DIR>          ..", "");
				dir_nl(d);
			}
			dirs += 2;
		}
		for (int i = 0; i < l.n && !d->stop; i++) {
			const p4dos_dirent_t *e = &l.e[i];
			if (!wild_match(pat, e->name) || !dir_attr_ok(d, e->attr))
				continue;
			const int isdir = e->attr & P4DOS_ATTR_DIR;
			if (isdir) {
				dirs++;
			} else {
				files++;
				bytes += e->file_size;
			}
			if (d->bare) {
				if (d->sub) {
					join(path, sizeof(path), dir, e->name);
					printf("%s", path);
				} else {
					printf("%s", e->name);
				}
				dir_nl(d);
			} else if (d->wide) {
				char n[80];
				snprintf(n, sizeof(n), isdir ? "[%.13s]" : "%.15s", e->name);
				printf("%-16s", n);
				if (++col == (unsigned)d->cols) {
					col = 0;
					dir_nl(d);
				}
			} else {
				char t[32], sz[24];
				fmt_time(t, sizeof(t), e->mtime);
				if (isdir) {
					printf("%s    <DIR>          %s", t, e->name);
				} else {
					fmt_num(sz, sizeof(sz), e->file_size);
					printf("%s %17s %s", t, sz, e->name);
				}
				dir_nl(d);
			}
		}
		if (d->wide && col)
			dir_nl(d);
		if (!d->bare && !d->stop) {
			dir_summary(d, files, bytes);
			if (d->sub)
				dir_nl(d);
		}
		d->files += files;
		d->dirs += dirs;
		d->bytes += bytes;
		d->listed++;
	}
	if (d->sub) {
		char path[300];
		for (int i = 0; i < l.n && !d->stop; i++)
			if (l.e[i].attr & P4DOS_ATTR_DIR) {
				join(path, sizeof(path), dir, l.e[i].name);
				dir_list(d, path, pat);
			}
	}
	free(l.e);
	return 0;
}

/* one switch of DIR ("W", "A:HR", "O-D", "-P"...); 0 if it is not known */
static int dir_switch(dir_t *d, const char *s)
{
	const int neg = s[0] == '-';
	if (neg)
		s++;
	const char c = (char)toupper((unsigned char)s[0]);
	const char *v = s + 1;
	if (*v == ':')
		v++;
	if ((c == 'W' || c == 'P' || c == 'B' || c == 'S') && !s[1]) {
		int *f = c == 'W' ? &d->wide : c == 'P' ? &d->pause : c == 'B' ? &d->bare : &d->sub;
		*f = !neg;
		return 1;
	}
	if (c == 'A' && !neg) {
		d->on = d->off = 0;
		for (int n = 0; v[0]; v++) {
			uint32_t bit = 0;
			const int minus = v[0] == '-';
			if (minus && !*++v)
				return 0;
			switch (toupper((unsigned char)v[0])) {
			case 'D': bit = P4DOS_ATTR_DIR; break;
			case 'H': bit = P4DOS_ATTR_HIDDEN; break;
			case 'S': bit = P4DOS_ATTR_SYSTEM; break;
			case 'R': bit = P4DOS_ATTR_RDONLY; break;
			case 'A': bit = P4DOS_ATTR_ARCHIVE; break;
			default: return 0;
			}
			if (minus)
				d->off |= bit;
			else
				d->on |= bit;
			n++;
		}
		return 1;
	}
	if (c == 'O') {
		if (neg) {
			d->order[0] = 0;
			return 1;
		}
		if (!*v) {
			snprintf(d->order, sizeof(d->order), "GN");
			return 1;
		}
		int n = 0;
		for (; *v && n < (int)sizeof(d->order) - 1; v++) {
			const int minus = *v == '-';
			if (minus && !*++v)
				return 0;
			const char k = (char)toupper((unsigned char)*v);
			if (!strchr("NESDG", k))
				return 0;
			d->order[n++] = minus ? (char)tolower(k) : k;
		}
		d->order[n] = 0;
		return 1;
	}
	return 0;
}

/* "/W/P" or "/A:H": every switch of a word; 0 and the message if one is not known */
static int dir_switches(dir_t *d, const char *w)
{
	char buf[64];
	snprintf(buf, sizeof(buf), "%s", w);
	for (char *s = buf; *s;) {
		while (*s == '/')
			s++;
		if (!*s)
			break;
		char *e = strchr(s, '/');
		if (e)
			*e = 0;
		if (!dir_switch(d, s)) {
			printf("Invalid switch - /%s\n", s);
			return 0;
		}
		if (!e)
			break;
		s = e + 1;
	}
	return 1;
}

static int cmd_dir(int argc, char **argv)
{
	dir_t d = { 0 };
	d.off = P4DOS_ATTR_HIDDEN | P4DOS_ATTR_SYSTEM;
	const char *target = NULL;
	/* DIRCMD: switches DIR uses every time (a wrong one is ignored) */
	const char *dc = API->env_get("DIRCMD");
	if (dc && *dc) {
		char buf[LINE];
		snprintf(buf, sizeof(buf), "%s", dc);
		for (char *w = strtok(buf, " "); w; w = strtok(NULL, " ")) {
			dir_t t = d;
			if (w[0] == '/' && dir_switches(&t, w))
				d = t;
		}
	}
	for (int i = 1; i < argc; i++) {
		if (argv[i][0] == '/') {
			if (!dir_switches(&d, argv[i]))
				return 1;
		} else if (!target) {
			target = argv[i];
		} else {
			printf("Too many parameters - %s\n", argv[i]);
			return 1;
		}
	}
	char full[300], dir[300], pat[128];
	if (API->path_full(target ? target : ".", full, sizeof(full)) < 0) {
		err(-P4DOS_ENODEV);
		return 1;
	}
	if (!has_wild(full) && is_dir(full)) {
		snprintf(dir, sizeof(dir), "%s", full);
		snprintf(pat, sizeof(pat), "*");
	} else {
		split_path(full, dir, sizeof(dir), pat, sizeof(pat));
	}
	int cols = 80;
	API->con_size(&cols, NULL);
	d.cols = cols / 16 > 0 ? cols / 16 : 1;
	p4dos_drive_info_t di = { .size = sizeof(di) };
	int r = API->drv_info(full[0], &di);
	if (r < 0) {
		err(r);
		return 1;
	}
	if (!d.bare) {
		if (di.label[0])
			printf(" Volume in drive %c is %s", full[0], di.label);
		else
			printf(" Volume in drive %c has no label", full[0]);
		dir_nl(&d);
		d.lines = 2;
	}
	r = dir_list(&d, dir, pat);
	if (r < 0) {
		printf(r == -P4DOS_ENOENT ? "Path not found\n" : "%s\n", API->strerror(-r));
		return 1;
	}
	if (d.stop)
		return 1;
	if (!d.listed) {
		if (!d.bare)
			printf("\n");
		printf("File not found\n");
		return 1;
	}
	if (!d.bare) {
		char f[24];
		if (d.sub) {
			printf("Total Files Listed:");
			dir_nl(&d);
			dir_summary(&d, d.files, d.bytes);
		}
		fmt_num(f, sizeof(f), di.free_bytes);
		printf("%16u dir(s)  %17s bytes free\n", d.dirs, f);
	}
	return 0;
}

/* ---- COPY, MOVE ---- */

/* COPYCMD=/Y or /-Y; without it COPY and MOVE ask before overwriting, except in batch files */
static int overwrite_default(void)
{
	const char *c = API->env_get("COPYCMD");
	if (c && !strcasecmp(c, "/Y"))
		return 1;
	if (c && !strcasecmp(c, "/-Y"))
		return 0;
	return s_batch_depth > 0;
}

/* 1 = go on (dst is new, or the user said yes), 0 = leave it */
static int ask_overwrite(const char *dst, int *yes)
{
	p4dos_stat_t st = { .size = sizeof(st) };
	if (*yes || API->f_stat(dst, &st) != 0)
		return 1;
	printf("Overwrite %s (Yes/No/All)?", dst);
	const int k = ask_key("YNA");
	if (k == 'A')
		*yes = 1;
	return k != 'N';
}

static int is_con(const char *s)
{
	return !strcasecmp(s, "CON") || !strcasecmp(s, "CON:");
}

/* COPY CON file: what is typed, until Ctrl+Z or F6 (Ctrl+C gives up); 1 = given up */
static int copy_con(const char *dst)
{
	int fd = API->f_open(dst, P4DOS_O_WRONLY | P4DOS_O_CREAT | P4DOS_O_TRUNC);
	if (fd < 0)
		return fd;
	int r = 0;
	if (std_redirected(0)) {
		char buf[512];
		int32_t n;
		while ((n = API->f_read(0, buf, sizeof(buf))) > 0) {
			const char *z = memchr(buf, 0x1A, n);
			const int32_t m = z ? z - buf : n;
			if (API->f_write(fd, buf, m) != m) {
				r = -P4DOS_ENOSPC;
				break;
			}
			if (z)
				break;
		}
	} else {
		char line[256];
		int len = 0;
		for (;;) {
			fflush(stdout);
			const int k = API->con_getkey();
			if (k == 0x1A || k == P4DOS_KEY_F6) {
				printf("^Z\n");
				if (len && API->f_write(fd, line, len) != len)
					r = -P4DOS_ENOSPC;
				break;
			}
			if (k == 3) {
				printf("^C\n");
				r = 1;
				break;
			}
			if (k == P4DOS_KEY_ENTER) {
				printf("\n");
				line[len++] = '\r';
				line[len++] = '\n';
				if (API->f_write(fd, line, len) != len) {
					r = -P4DOS_ENOSPC;
					break;
				}
				len = 0;
			} else if (k == P4DOS_KEY_BACKSPACE) {
				if (len) {
					len--;
					printf("\b \b");
				}
			} else if (k >= 0x20 && k <= 0xFF && k != 0x7F && len < (int)sizeof(line) - 2) {
				line[len++] = (char)k;
				putchar(k);
			}
		}
	}
	const int c = API->f_close(fd);
	if (r == 0)
		r = c;
	if (r)
		API->f_unlink(dst);
	return r;
}

/* the contents of src added to the open file fd */
static int append_file(int fd, const char *src)
{
	int in = API->f_open(src, P4DOS_O_RDONLY);
	if (in < 0)
		return in;
	char *buf = malloc(32 * 1024);
	int r = buf ? 0 : -P4DOS_ENOMEM;
	while (r == 0) {
		const int32_t n = API->f_read(in, buf, 32 * 1024);
		if (n <= 0) {
			r = n;
			break;
		}
		const int32_t w = API->f_write(fd, buf, n);
		if (w != n)
			r = w < 0 ? w : -P4DOS_ENOSPC;
	}
	free(buf);
	API->f_close(in);
	return r;
}

typedef struct {
	const char *dest;
	int dest_is_dir, yes, copied, failed;
	int fd;                  /* concatenation: the file being written */
	char target[300];        /* its full name (a source with that name is skipped) */
	int sources;
} copy_ctx_t;

static int copy_one(const char *path, const char *name, void *vctx)
{
	copy_ctx_t *c = vctx;
	char dst[300], a[300];
	if (c->dest_is_dir)
		join(dst, sizeof(dst), c->dest, name);
	else
		snprintf(dst, sizeof(dst), "%s", c->dest);
	API->path_full(path, a, sizeof(a));
	char b[300];
	if (API->path_full(dst, b, sizeof(b)) == 0 && !strcasecmp(a, b)) {
		printf("File cannot be copied onto itself\n");
		c->failed++;
		return 0;
	}
	if (!ask_overwrite(b, &c->yes))
		return 0;
	printf("%s\n", name);
	int r = copy_file(path, dst);
	if (r < 0) {
		printf("%s\n", API->strerror(-r));
		c->failed++;
	} else {
		c->copied++;
	}
	return 0;
}

static int concat_one(const char *path, const char *name, void *vctx)
{
	(void)name;
	copy_ctx_t *c = vctx;
	char a[300];
	API->path_full(path, a, sizeof(a));
	if (!strcasecmp(a, c->target)) {
		if (c->sources)   /* the target named again later: its old contents are gone */
			printf("Content of destination lost before copy\n");
		c->sources++;
		return 0;
	}
	printf("%s\n", a);
	int r = append_file(c->fd, a);
	if (r < 0) {
		printf("%s\n", API->strerror(-r));
		c->failed++;
	}
	c->sources++;
	return 0;
}

/* COPY [/Y|/-Y] src[+src...] [dest]; COPY CON file; COPY *.TXT ALL.TXT joins the files */
static int cmd_copy(int argc, char **argv)
{
	copy_ctx_t c = { .yes = overwrite_default(), .fd = -1 };
	char *tok[MAX_ARGS];
	int nt = 0;
	for (int i = 1; i < argc; i++) {
		const char *o = opt(argv[i]);
		if (!o)
			tok[nt++] = argv[i];
		else if (!strcmp(o, "Y"))
			c.yes = 1;
		else if (!strcmp(o, "-Y"))
			c.yes = 0;
		else if (strcmp(o, "A") && strcmp(o, "B") && strcmp(o, "V")) {
			printf("Invalid switch - %s\n", argv[i]);
			return 1;
		}
	}
	if (!nt) {
		printf("Required parameter missing\n");
		return 1;
	}
	/* the sources: "A+B", "A + B", "A +B"... */
	char srcs[LINE * 2];
	int i = 0;
	snprintf(srcs, sizeof(srcs), "%s", tok[i++]);
	while (i < nt && (tok[i][0] == '+' || srcs[strlen(srcs) - 1] == '+'))
		strncat(srcs, tok[i++], sizeof(srcs) - strlen(srcs) - 1);
	const char *dest = i < nt ? tok[i++] : NULL;
	if (i < nt) {
		printf("Too many parameters - %s\n", tok[i]);
		return 1;
	}
	char *part[16];
	int np = 0;
	for (char *s = strtok(srcs, "+"); s && np < 16; s = strtok(NULL, "+"))
		part[np++] = s;
	if (!np) {
		printf("Required parameter missing\n");
		return 1;
	}

	char dfull[300];
	if (np == 1 && is_con(part[0])) {
		if (!dest || API->path_full(dest, dfull, sizeof(dfull)) < 0 || is_dir(dfull)) {
			printf("Invalid destination\n");
			return 1;
		}
		if (!ask_overwrite(dfull, &c.yes))
			return 1;
		int r = copy_con(dfull);
		if (r < 0)
			err(r);
		printf("%9d file(s) copied\n", r == 0);
		return r != 0;
	}

	int dest_dir = 0;
	if (dest) {
		if (API->path_full(dest, dfull, sizeof(dfull)) < 0) {
			err(-P4DOS_ENODEV);
			return 1;
		}
		const size_t dl = strlen(dest);
		dest_dir = is_dir(dfull) || dest[dl - 1] == ':' || dest[dl - 1] == '\\';
	}
	const int concat = np > 1 || (has_wild(part[0]) && dest && !dest_dir && !has_wild(dest));
	if (!concat) {
		c.dest = dest ? dfull : ".";
		c.dest_is_dir = dest ? dest_dir : 1;
		if (!dest)
			API->path_full(".", dfull, sizeof(dfull)), c.dest = dfull;
		int r = for_each(part[0], copy_one, &c, 0);
		if (r <= 0) {
			printf(r == 0 || r == -P4DOS_ENOENT ? "File not found - %s\n" : "%s\n",
			       r == 0 || r == -P4DOS_ENOENT ? part[0] : API->strerror(-r));
			return 1;
		}
		printf("%9d file(s) copied\n", c.copied);
		return c.copied ? 0 : 1;
	}

	/* joining files: into dest, or added to the first source */
	int first = 0;
	if (dest) {
		if (dest_dir) {
			printf("Invalid destination\n");
			return 1;
		}
		snprintf(c.target, sizeof(c.target), "%s", dfull);
		int y = c.yes;
		if (!ask_overwrite(c.target, &y))
			return 1;
		c.fd = API->f_open(c.target, P4DOS_O_WRONLY | P4DOS_O_CREAT | P4DOS_O_TRUNC);
	} else {
		if (has_wild(part[0]) || API->path_full(part[0], c.target, sizeof(c.target)) < 0) {
			printf("Invalid destination\n");
			return 1;
		}
		printf("%s\n", c.target);
		c.fd = API->f_open(c.target, P4DOS_O_WRONLY | P4DOS_O_APPEND);
		if (c.fd >= 0)
			API->f_lseek(c.fd, 0, P4DOS_SEEK_END);
		first = 1;
		c.sources = 1;
	}
	if (c.fd < 0) {
		err(c.fd);
		return 1;
	}
	for (int k = first; k < np; k++) {
		int r = for_each(part[k], concat_one, &c, 0);
		if (r == 0 || r == -P4DOS_ENOENT)
			printf("File not found - %s\n", part[k]);
		else if (r < 0)
			err(r);
	}
	const int r = API->f_close(c.fd);
	if (r < 0)
		err(r);
	printf("%9d file(s) copied\n", r == 0 && !c.failed);
	return r < 0 || c.failed;
}

typedef struct {
	const char *dest;
	int dest_is_dir, yes, moved, failed;
} move_t;

static int move_one(const char *path, const char *name, void *vctx)
{
	move_t *m = vctx;
	char a[300], dst[300];
	API->path_full(path, a, sizeof(a));
	if (m->dest_is_dir)
		join(dst, sizeof(dst), m->dest, name);
	else
		snprintf(dst, sizeof(dst), "%s", m->dest);
	if (!strcasecmp(a, dst))
		return 0;
	p4dos_stat_t ss = { .size = sizeof(ss) }, ds = { .size = sizeof(ds) };
	API->f_stat(a, &ss);
	int r = 0;
	if (API->f_stat(dst, &ds) == 0) {
		if ((ss.attr | ds.attr) & P4DOS_ATTR_DIR) {
			printf("%s => %s [%s]\n", a, dst, "Destination already exists");
			m->failed++;
			return 0;
		}
		if (!ask_overwrite(dst, &m->yes))
			return 0;
		if (ds.attr & P4DOS_ATTR_RDONLY)
			API->f_chmod(dst, 0, P4DOS_ATTR_RDONLY);
		r = API->f_unlink(dst);
	}
	if (r == 0)
		r = API->f_rename(a, dst);
	if (r == -P4DOS_EXDEV && !(ss.attr & P4DOS_ATTR_DIR)) {
		/* another drive: copy, then delete the original */
		r = copy_file(a, dst);
		if (r == 0) {
			if (ss.attr & P4DOS_ATTR_RDONLY)
				API->f_chmod(a, 0, P4DOS_ATTR_RDONLY);
			r = API->f_unlink(a);
		}
	}
	printf("%s => %s [%s]\n", a, dst, r < 0 ? API->strerror(-r) : "ok");
	if (r < 0)
		m->failed++;
	else
		m->moved++;
	return 0;
}

/* MOVE [/Y|/-Y] files[,files...] dest: moves files (to another drive too) or renames a directory */
static int cmd_move(int argc, char **argv)
{
	move_t m = { .yes = overwrite_default() };
	char *tok[MAX_ARGS];
	int nt = 0;
	for (int i = 1; i < argc; i++) {
		const char *o = opt(argv[i]);
		if (!o)
			tok[nt++] = argv[i];
		else if (!strcmp(o, "Y"))
			m.yes = 1;
		else if (!strcmp(o, "-Y"))
			m.yes = 0;
		else {
			printf("Invalid switch - %s\n", argv[i]);
			return 1;
		}
	}
	if (nt < 2) {
		printf("Required parameter missing\n");
		return 1;
	}
	char srcs[LINE * 2] = "";
	for (int i = 0; i < nt - 1; i++) {
		if (i)
			strncat(srcs, ",", sizeof(srcs) - strlen(srcs) - 1);
		strncat(srcs, tok[i], sizeof(srcs) - strlen(srcs) - 1);
	}
	const char *dest = tok[nt - 1];
	char dfull[300];
	if (API->path_full(dest, dfull, sizeof(dfull)) < 0) {
		err(-P4DOS_ENODEV);
		return 1;
	}
	const size_t dl = strlen(dest);
	const int ends = dest[dl - 1] == '\\' || dest[dl - 1] == ':';
	m.dest_is_dir = is_dir(dfull) || ends;
	if (ends && !is_dir(dfull)) {
		int r = make_dirs(dfull);
		if (r < 0) {
			err(r);
			return 1;
		}
	}
	const int many = strchr(srcs, ',') || has_wild(srcs);
	if (many && !m.dest_is_dir) {
		printf("Cannot move multiple files to a single file\n");
		return 1;
	}
	m.dest = dfull;
	for (char *s = strtok(srcs, ","); s; s = strtok(NULL, ",")) {
		int r = for_each(s, move_one, &m, 0);
		if (r == 0 || r == -P4DOS_ENOENT)
			printf("File not found - %s\n", s);
		else if (r < 0)
			err(r);
	}
	return m.failed || !m.moved;
}

/* ---- CHOICE ---- */

/* CHOICE [/C[:]keys] [/N] [/S] [/T[:]c,nn | /T nn /D c] [/M text] [text]: ERRORLEVEL is the
 * position of the key pressed (1 = the first) */
static int cmd_choice(int argc, char **argv)
{
	char keys[40] = "YN", text[LINE * 2] = "";
	int nolist = 0, cs = 0, tdef = 0, tsec = -1;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (a[0] == '/' && a[1]) {
			const char c = (char)toupper((unsigned char)a[1]);
			const char *v = a + 2;
			if (*v == ':')
				v++;
			if (!*v && strchr("CTDM", c) && i + 1 < argc)
				v = argv[++i];
			if (c == 'C' && *v)
				snprintf(keys, sizeof(keys), "%s", v);
			else if (c == 'N' && !a[2])
				nolist = 1;
			else if (c == 'S' && !a[2])
				cs = 1;
			else if (c == 'T' && *v) {
				if (v[0] && v[1] == ',') {
					tdef = (unsigned char)v[0];
					tsec = atoi(v + 2);
				} else {
					tsec = atoi(v);
				}
			} else if (c == 'D' && *v)
				tdef = (unsigned char)v[0];
			else if (c == 'M' && *v)
				snprintf(text, sizeof(text), "%s", v);
			else {
				printf("CHOICE: invalid switch - %s\n", a);
				return 255;
			}
		} else {
			if (text[0])
				strncat(text, " ", sizeof(text) - strlen(text) - 1);
			strncat(text, a, sizeof(text) - strlen(text) - 1);
		}
	}
	if (!cs) {
		for (char *k = keys; *k; k++)
			*k = (char)toupper((unsigned char)*k);
		tdef = toupper(tdef);
	}
	if (tsec >= 0 && (!tdef || !strchr(keys, tdef))) {
		printf("CHOICE: the default key for /T must be one of the choices\n");
		return 255;
	}
	printf("%s", text);
	if (!nolist) {
		printf("%s[", text[0] ? " " : "");
		for (const char *k = keys; *k; k++)
			printf(k[1] ? "%c," : "%c", *k);
		printf("]?");
	}
	fflush(stdout);
	const uint32_t until = API->time_ms() + (uint32_t)(tsec > 0 ? tsec : 0) * 1000u;
	for (;;) {
		int k;
		if (tsec >= 0) {
			while (!API->con_kbhit() && (int32_t)(API->time_ms() - until) < 0)
				API->delay_ms(20);
			k = API->con_kbhit() ? API->con_getkey() : tdef;
		} else {
			k = API->con_getkey();
		}
		if (k == 3) {
			printf("^C\n");
			return 0;
		}
		if (k <= 0 || k > 0xFF)
			continue;
		if (!cs)
			k = toupper(k);
		const char *p = strchr(keys, k);
		if (!p) {
			tsec = -1;   /* a wrong key stops the countdown, as in MS-DOS */
			continue;
		}
		printf("%c\n", k);
		return (int)(p - keys) + 1;
	}
}

/* ---- XCOPY ---- */

typedef struct {
	int sub, empty, yes, quiet, hidden;
	int copied, failed, stop;
} xcopy_t;

static int xcopy_dir(xcopy_t *x, const char *sdir, const char *ddir, const char *pat)
{
	dlist_t l;
	int r = dlist_read(sdir, &l);
	if (r < 0) {
		printf("%s: %s\n", sdir, API->strerror(-r));
		x->failed++;
		return 0;
	}
	if (x->empty)
		make_dirs(ddir);
	char src[300], dst[300];
	for (int i = 0; i < l.n && !x->stop; i++) {
		const p4dos_dirent_t *e = &l.e[i];
		if ((e->attr & P4DOS_ATTR_DIR) || !wild_match(pat, e->name))
			continue;
		if (!x->hidden && (e->attr & (P4DOS_ATTR_HIDDEN | P4DOS_ATTR_SYSTEM)))
			continue;
		if (interrupted()) {
			x->stop = 1;
			break;
		}
		join(src, sizeof(src), sdir, e->name);
		join(dst, sizeof(dst), ddir, e->name);
		p4dos_stat_t st = { .size = sizeof(st) };
		if (!x->yes && API->f_stat(dst, &st) == 0) {
			printf("Overwrite %s (Yes/No/All)?", dst);
			const int k = ask_key("YNA");
			if (k == 'N')
				continue;
			if (k == 'A')
				x->yes = 1;
		}
		r = make_dirs(ddir);
		if (r == 0 && (st.attr & P4DOS_ATTR_RDONLY))
			API->f_chmod(dst, 0, P4DOS_ATTR_RDONLY);   /* XCOPY /Y replaces read-only files too */
		if (!x->quiet)
			printf("%s\n", src);
		if (r == 0)
			r = copy_file(src, dst);
		if (r < 0) {
			printf("%s: %s\n", dst, API->strerror(-r));
			x->failed++;
		} else {
			x->copied++;
		}
	}
	for (int i = 0; x->sub && i < l.n && !x->stop; i++) {
		const p4dos_dirent_t *e = &l.e[i];
		if (!(e->attr & P4DOS_ATTR_DIR))
			continue;
		if (!x->hidden && (e->attr & (P4DOS_ATTR_HIDDEN | P4DOS_ATTR_SYSTEM)))
			continue;
		join(src, sizeof(src), sdir, e->name);
		join(dst, sizeof(dst), ddir, e->name);
		xcopy_dir(x, src, dst, pat);
	}
	free(l.e);
	return 0;
}

/* errorlevel as MS-DOS: 0 copied, 1 nothing found, 2 stopped with Ctrl-C, 4 bad parameters, 5 write error */
static int cmd_xcopy(int argc, char **argv)
{
	xcopy_t x = { 0 };
	const char *src = NULL, *dst = NULL;
	for (int i = 1; i < argc; i++) {
		const char *o = opt(argv[i]);
		if (!o) {
			if (!src)
				src = argv[i];
			else if (!dst)
				dst = argv[i];
			else {
				printf("Too many parameters - %s\n", argv[i]);
				return 4;
			}
		} else if (!strcmp(o, "S")) x.sub = 1;
		else if (!strcmp(o, "E")) x.sub = x.empty = 1;
		else if (!strcmp(o, "Y")) x.yes = 1;
		else if (!strcmp(o, "-Y")) x.yes = 0;
		else if (!strcmp(o, "Q")) x.quiet = 1;
		else if (!strcmp(o, "H")) x.hidden = 1;
		else {
			printf("Invalid switch - %s\n", argv[i]);
			return 4;
		}
	}
	if (!src) {
		printf("Required parameter missing\n");
		return 4;
	}
	char sfull[300], sdir[300], pat[128], dfull[300];
	int r = API->path_full(src, sfull, sizeof(sfull));
	if (r == 0)
		r = API->path_full(dst ? dst : ".", dfull, sizeof(dfull));
	if (r < 0) {
		err(r);
		return 4;
	}
	const int src_dir = !has_wild(sfull) && is_dir(sfull);
	if (src_dir) {
		snprintf(sdir, sizeof(sdir), "%s", sfull);
		snprintf(pat, sizeof(pat), "*");
	} else {
		split_path(sfull, sdir, sizeof(sdir), pat, sizeof(pat));
		if (!is_dir(sdir)) {
			printf("Path not found - %s\n", src);
			return 4;
		}
	}
	/* a destination that does not exist: a directory or a file? */
	const size_t dl = strlen(dst ? dst : "");
	int to_dir = is_dir(dfull) || (dl && (dst[dl - 1] == '\\' || dst[dl - 1] == '/' || dst[dl - 1] == ':'));
	if (!to_dir) {
		p4dos_stat_t st = { .size = sizeof(st) };
		if (src_dir || has_wild(sfull) || x.sub)
			to_dir = 1;
		else if (API->f_stat(dfull, &st) != 0) {
			printf("Does %s specify a file name\nor directory name on the target\n(F = file, D = directory)?", dst);
			to_dir = ask_key("FD") == 'D';
		}
	}
	if (!to_dir) {
		/* one file to a file name */
		if (!strcasecmp(sfull, dfull)) {
			printf("File cannot be copied onto itself\n");
			return 4;
		}
		p4dos_stat_t st = { .size = sizeof(st) };
		if (!x.yes && API->f_stat(dfull, &st) == 0) {
			printf("Overwrite %s (Yes/No/All)?", dfull);
			if (ask_key("YNA") == 'N') {
				printf("0 File(s) copied\n");
				return 0;
			}
		}
		if (!x.quiet)
			printf("%s\n", sfull);
		r = copy_file(sfull, dfull);
		if (r < 0) {
			err(r);
			return 5;
		}
		printf("1 File(s) copied\n");
		return 0;
	}
	const size_t sl = strlen(sdir);
	if (!strcasecmp(sdir, dfull) && !x.sub) {
		printf("File cannot be copied onto itself\n");
		return 4;
	}
	if (x.sub && !strncasecmp(dfull, sdir, sl) && (dfull[sl] == 0 || dfull[sl] == '\\' || sdir[sl - 1] == '\\')) {
		printf("Cannot perform a cyclic copy\n");
		return 4;
	}
	xcopy_dir(&x, sdir, dfull, pat);
	const int none = !x.copied && !x.failed && !x.stop && !x.empty;
	if (none)
		printf("File not found - %s\n", pat);
	printf("%d File(s) copied\n", x.copied);
	return x.stop ? 2 : x.failed ? 5 : none ? 1 : 0;
}

/* ---- ATTRIB ---- */

typedef struct {
	uint32_t set, mask;
	int sub, dirs, found, failed;
} attrib_t;

static void attrib_one(attrib_t *a, const char *path, uint32_t attr)
{
	a->found++;
	if (a->mask) {
		int r = API->f_chmod(path, a->set, a->mask);
		if (r < 0) {
			printf("%s: %s\n", path, API->strerror(-r));
			a->failed++;
		}
		return;
	}
	printf("%c  %c%c%c     %s\n", attr & P4DOS_ATTR_ARCHIVE ? 'A' : ' ', attr & P4DOS_ATTR_SYSTEM ? 'S' : ' ',
	       attr & P4DOS_ATTR_HIDDEN ? 'H' : ' ', attr & P4DOS_ATTR_RDONLY ? 'R' : ' ', path);
}

static void attrib_dir(attrib_t *a, const char *dir, const char *pat)
{
	dlist_t l;
	if (dlist_read(dir, &l) < 0)
		return;
	char path[300];
	for (int i = 0; i < l.n; i++) {
		const p4dos_dirent_t *e = &l.e[i];
		if (wild_match(pat, e->name) && (!(e->attr & P4DOS_ATTR_DIR) || a->dirs)) {
			join(path, sizeof(path), dir, e->name);
			attrib_one(a, path, e->attr);
		}
	}
	for (int i = 0; a->sub && i < l.n; i++)
		if (l.e[i].attr & P4DOS_ATTR_DIR) {
			join(path, sizeof(path), dir, l.e[i].name);
			attrib_dir(a, path, pat);
		}
	free(l.e);
}

static int cmd_attrib(int argc, char **argv)
{
	attrib_t a = { 0 };
	const char *spec = NULL;
	for (int i = 1; i < argc; i++) {
		const char *w = argv[i];
		const char *o = opt(w);
		uint32_t bit = 0;
		if ((w[0] == '+' || w[0] == '-') && w[1] && !w[2]) {
			switch (toupper((unsigned char)w[1])) {
			case 'R': bit = P4DOS_ATTR_RDONLY; break;
			case 'H': bit = P4DOS_ATTR_HIDDEN; break;
			case 'S': bit = P4DOS_ATTR_SYSTEM; break;
			case 'A': bit = P4DOS_ATTR_ARCHIVE; break;
			}
		}
		if (bit) {
			a.mask |= bit;
			if (w[0] == '+')
				a.set |= bit;
			else
				a.set &= ~bit;
		} else if (o && !strcmp(o, "S")) {
			a.sub = 1;
		} else if (o && !strcmp(o, "D")) {
			a.dirs = 1;
		} else if (o || w[0] == '+' || (w[0] == '-' && w[1] && !w[2])) {
			printf("Invalid switch - %s\n", w);
			return 1;
		} else if (!spec) {
			spec = w;
		} else {
			printf("Too many parameters - %s\n", w);
			return 1;
		}
	}
	char full[300], dir[300], pat[128];
	int r = API->path_full(spec ? spec : "*", full, sizeof(full));
	if (r < 0) {
		err(r);
		return 1;
	}
	p4dos_stat_t st = { .size = sizeof(st) };
	if (!has_wild(full) && !a.sub) {
		/* one file or directory by name */
		r = API->f_stat(full, &st);
		if (r < 0) {
			printf("File not found - %s\n", full);
			return 1;
		}
		attrib_one(&a, full, st.attr);
		return a.failed ? 1 : 0;
	}
	if (!has_wild(full) && is_dir(full)) {
		/* ATTRIB dir /S: everything below dir */
		snprintf(dir, sizeof(dir), "%s", full);
		snprintf(pat, sizeof(pat), "*");
	} else {
		split_path(full, dir, sizeof(dir), pat, sizeof(pat));
	}
	attrib_dir(&a, dir, pat);
	if (!a.found) {
		printf("File not found - %s\n", full);
		return 1;
	}
	return a.failed ? 1 : 0;
}

/* ---- TREE ---- */

typedef struct {
	int files, ascii, stop;
} tree_t;

static void tree_line(tree_t *t, const char *prefix, const char *branch, const char *name)
{
	if (t->stop)
		return;
	if (interrupted()) {
		t->stop = 1;
		return;
	}
	printf("%s%s%s\n", prefix, branch, name);
}

static void tree_dir(tree_t *t, const char *dir, char *prefix, size_t pmax)
{
	dlist_t l;
	if (dlist_read(dir, &l) < 0)
		return;
	int nsub = 0, nfile = 0;
	for (int i = 0; i < l.n; i++)
		if (l.e[i].attr & P4DOS_ATTR_DIR)
			nsub++;
	const char *bar = t->ascii ? "|   " : "\xB3   ";
	const char *tee = t->ascii ? "+---" : "\xC3\xC4\xC4\xC4";
	const char *end = t->ascii ? "\\---" : "\xC0\xC4\xC4\xC4";
	if (t->files) {
		for (int i = 0; i < l.n && !t->stop; i++)
			if (!(l.e[i].attr & P4DOS_ATTR_DIR)) {
				tree_line(t, prefix, nsub ? bar : "    ", l.e[i].name);
				nfile++;
			}
		if (nfile)
			tree_line(t, prefix, nsub ? (t->ascii ? "|" : "\xB3") : "", "");
	}
	const size_t pl = strlen(prefix);
	char path[300];
	for (int i = 0, k = 0; i < l.n && !t->stop; i++) {
		if (!(l.e[i].attr & P4DOS_ATTR_DIR))
			continue;
		const int last = ++k == nsub;
		tree_line(t, prefix, last ? end : tee, l.e[i].name);
		if (pl + 5 < pmax) {
			strcpy(prefix + pl, last ? "    " : bar);
			join(path, sizeof(path), dir, l.e[i].name);
			tree_dir(t, path, prefix, pmax);
			prefix[pl] = 0;
		}
	}
	free(l.e);
}

static int cmd_tree(int argc, char **argv)
{
	tree_t t = { 0 };
	const char *spec = NULL;
	for (int i = 1; i < argc; i++) {
		const char *o = opt(argv[i]);
		if (o && !strcmp(o, "F"))
			t.files = 1;
		else if (o && !strcmp(o, "A"))
			t.ascii = 1;
		else if (o) {
			printf("Invalid switch - %s\n", argv[i]);
			return 1;
		} else if (!spec)
			spec = argv[i];
		else {
			printf("Too many parameters - %s\n", argv[i]);
			return 1;
		}
	}
	char full[300];
	int r = API->path_full(spec ? spec : ".", full, sizeof(full));
	if (r < 0 || !is_dir(full)) {
		printf("Invalid path - %s\n", spec ? spec : ".");
		return 1;
	}
	p4dos_drive_info_t di = { .size = sizeof(di) };
	if (API->drv_info(full[0], &di) == 0 && di.label[0])
		printf("Folder PATH listing for volume %s\n", di.label);
	else
		printf("Folder PATH listing\n");
	printf("%s\n", full);
	/* "no subfolders" only when the tree would be empty */
	dlist_t l;
	int any = 0;
	if (dlist_read(full, &l) >= 0) {
		for (int i = 0; i < l.n; i++)
			if ((l.e[i].attr & P4DOS_ATTR_DIR) || t.files)
				any = 1;
		free(l.e);
	}
	if (!any) {
		printf("No subfolders exist\n");
		return 0;
	}
	char prefix[200] = "";
	tree_dir(&t, full, prefix, sizeof(prefix));
	return t.stop ? 1 : 0;
}

/* ---- DELTREE ---- */

static int deltree_rm(const char *path, uint32_t attr)
{
	int r, failed = 0;
	if (attr & P4DOS_ATTR_DIR) {
		dlist_t l;
		r = dlist_read(path, &l);
		if (r < 0) {
			printf("%s: %s\n", path, API->strerror(-r));
			return 1;
		}
		char sub[300];
		for (int i = 0; i < l.n; i++) {
			join(sub, sizeof(sub), path, l.e[i].name);
			failed += deltree_rm(sub, l.e[i].attr);
		}
		free(l.e);
		if (failed)
			return failed;
		if (attr & P4DOS_ATTR_RDONLY)
			API->f_chmod(path, 0, P4DOS_ATTR_RDONLY);
		r = API->f_rmdir(path);
	} else {
		if (attr & P4DOS_ATTR_RDONLY)
			API->f_chmod(path, 0, P4DOS_ATTR_RDONLY);
		r = API->f_unlink(path);
	}
	if (r < 0) {
		printf("%s: %s\n", path, API->strerror(-r));
		return 1;
	}
	return 0;
}

typedef struct {
	int yes, done, failed;
} deltree_t;

static int deltree_one(const char *path, const char *name, void *vctx)
{
	(void)name;
	deltree_t *d = vctx;
	p4dos_stat_t st = { .size = sizeof(st) };
	if (API->f_stat(path, &st) < 0)
		return 0;
	if (strlen(path) <= 3) {
		printf("Cannot delete the root directory %s\n", path);
		d->failed++;
		return 0;
	}
	if (!d->yes) {
		if (st.attr & P4DOS_ATTR_DIR)
			printf("Delete directory \"%s\" and all its subdirectories? [yn] ", path);
		else
			printf("Delete file \"%s\"? [yn] ", path);
		if (ask_key("YN") != 'Y')
			return 0;
	}
	printf("Deleting %s...\n", path);
	if (deltree_rm(path, st.attr))
		d->failed++;
	else
		d->done++;
	return 0;
}

static int cmd_deltree(int argc, char **argv)
{
	deltree_t d = { 0 };
	int n = 0;
	for (int i = 1; i < argc; i++) {
		const char *o = opt(argv[i]);
		if (o && !strcmp(o, "Y"))
			d.yes = 1;
		else if (o) {
			printf("Invalid switch - %s\n", argv[i]);
			return 1;
		}
	}
	for (int i = 1; i < argc; i++) {
		if (opt(argv[i]))
			continue;
		n++;
		int r = for_each(argv[i], deltree_one, &d, 1);
		if (r == 0 || r == -P4DOS_ENOENT)
			printf("File not found - %s\n", argv[i]);
		else if (r < 0)
			printf("%s: %s\n", argv[i], API->strerror(-r));
	}
	if (!n) {
		printf("Required parameter missing\n");
		return 1;
	}
	return d.failed ? 1 : 0;
}

/* ---------------- paging (TYPE /P, MORE) and reading lines ---------------- */

typedef struct {
	int on, cols, rows, col, lines;
	const char *prompt;
} pager_t;

static void pager_init(pager_t *pg, int on, const char *prompt)
{
	memset(pg, 0, sizeof(*pg));
	pg->on = on && !std_redirected(1);   /* no pauses when the output goes to a file */
	pg->prompt = prompt;
	API->con_size(&pg->cols, &pg->rows);
}

/* the prompt goes straight to the screen even if stdout is redirected */
static int pager_prompt(pager_t *pg)
{
	fflush(stdout);
	API->con_write(pg->prompt, strlen(pg->prompt));
	int k = API->con_getkey();
	API->con_write("\r", 1);
	for (size_t i = 0; i < strlen(pg->prompt); i++)
		API->con_write(" ", 1);
	API->con_write("\r", 1);
	return k == 3 || k == P4DOS_KEY_ESC || k == 'q' || k == 'Q';
}

/* writes to stdout, a pause each screenful (long lines count as the rows they take); 1 = stop */
static int pager_write(pager_t *pg, const char *buf, int n)
{
	if (!pg->on) {
		fwrite(buf, 1, n, stdout);
		return 0;
	}
	int start = 0;
	for (int i = 0; i < n; i++) {
		const char c = buf[i];
		int eol = 0;
		if (c == '\n')
			eol = 1;
		else if (c == '\t')
			pg->col = (pg->col | 7) + 1;
		else if (c != '\r')
			pg->col++;
		if (pg->col >= pg->cols)
			eol = 1;
		if (eol) {
			fwrite(buf + start, 1, i + 1 - start, stdout);
			start = i + 1;
			pg->col = 0;
			if (++pg->lines >= pg->rows - 1) {
				pg->lines = 0;
				if (pager_prompt(pg))
					return 1;
			}
		}
	}
	if (start < n)
		fwrite(buf + start, 1, n - start, stdout);
	return 0;
}

/* reads text lines from a file or a standard channel (fd 0); stops at a DOS end of file (^Z) */
typedef struct {
	int fd, eof;
	int32_t len, pos;
	char buf[512];
} reader_t;

static void reader_init(reader_t *r, int fd)
{
	r->fd = fd;
	r->eof = 0;
	r->len = r->pos = 0;
}

/* the next line without its CR LF (longer ones are cut), or -1 at the end */
static int reader_line(reader_t *r, char *out, int max)
{
	int n = 0, any = 0;
	for (;;) {
		if (r->pos >= r->len) {
			if (r->eof)
				break;
			r->len = API->f_read(r->fd, r->buf, sizeof(r->buf));
			r->pos = 0;
			if (r->len <= 0) {
				r->len = 0;
				r->eof = 1;
				break;
			}
		}
		const char c = r->buf[r->pos++];
		any = 1;
		if (c == 0x1A) {
			r->eof = 1;
			r->len = r->pos = 0;
			break;
		}
		if (c == '\n')
			break;
		if (c != '\r' && n < max - 1)
			out[n++] = c;
	}
	out[n] = 0;
	return (any || n) ? n : -1;
}

static int cmd_type(int argc, char **argv)
{
	const char *name = NULL;
	int pause = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcasecmp(argv[i], "/P"))
			pause = 1;
		else if (!name)
			name = argv[i];
	}
	if (!name) {
		printf("Required parameter missing\n");
		return 1;
	}
	int fd = API->f_open(name, P4DOS_O_RDONLY);
	if (fd < 0) {
		err(fd);
		return 1;
	}
	pager_t pg;
	pager_init(&pg, pause, "Press any key to continue . . .");
	char buf[512];
	int32_t n;
	int stop = 0;
	while (!stop && (n = API->f_read(fd, buf, sizeof(buf))) > 0) {
		for (int i = 0; i < n; i++)
			if (buf[i] == 0x1A) {   /* DOS end of file */
				n = i;
				stop = 1;
				break;
			}
		if (pager_write(&pg, buf, n))
			break;
		if (interrupted())
			break;
	}
	API->f_close(fd);
	return 0;
}

/* ---------------- MORE, FIND, SORT: filters for | ---------------- */

/* the file named on the command line, or stdin when it is redirected; -1 (message shown) if neither */
static int filter_input(const char *name, const char *cmd)
{
	if (name) {
		int fd = API->f_open(name, P4DOS_O_RDONLY);
		if (fd < 0)
			printf("File not found - %s\n", name);
		return fd < 0 ? -1 : fd;
	}
	if (!std_redirected(0)) {
		printf("%s reads a file, or the output of another command: %s file, or command | %s\n", cmd, cmd, cmd);
		return -1;
	}
	return 0;
}

static int cmd_more(int argc, char **argv)
{
	const char *name = argc > 1 ? argv[1] : NULL;
	int fd = filter_input(name, "MORE");
	if (fd < 0)
		return 1;
	pager_t pg;
	pager_init(&pg, 1, "-- More --");
	static reader_t rd;
	reader_init(&rd, fd);
	char line[1024];
	int n;
	while ((n = reader_line(&rd, line, sizeof(line) - 1)) >= 0) {
		line[n++] = '\n';
		if (pager_write(&pg, line, n))
			break;
		if (interrupted())
			break;
	}
	if (fd > 0)
		API->f_close(fd);
	return 0;
}

typedef struct {
	const char *str;
	int invert, count, number, nocase;
	int found;                /* any line printed (or counted) */
} find_t;

static int find_has(const find_t *f, const char *line)
{
	if (!f->nocase)
		return strstr(line, f->str) != NULL;
	const size_t m = strlen(f->str);
	for (const char *p = line; *p; p++)
		if (!strncasecmp(p, f->str, m))
			return 1;
	return m == 0;
}

/* one input: header with the name (files only), the lines or their count */
static int find_fd(find_t *f, int fd, const char *name)
{
	static reader_t rd;
	reader_init(&rd, fd);
	char line[1024];
	long ln = 0, hits = 0;
	if (name && !f->count)
		printf("\n---------- %s\n", name);
	while (reader_line(&rd, line, sizeof(line)) >= 0) {
		ln++;
		if (find_has(f, line) == f->invert)
			continue;
		hits++;
		if (f->count)
			continue;
		if (f->number)
			printf("[%ld]%s\n", ln, line);
		else
			printf("%s\n", line);
		if (interrupted())
			return 1;
	}
	if (f->count) {
		if (name)
			printf("---------- %s: %ld\n", name, hits);
		else
			printf("%ld\n", hits);
	}
	if (hits)
		f->found = 1;
	return 0;
}

static int find_one(const char *path, const char *name, void *ctx)
{
	(void)name;
	int fd = API->f_open(path, P4DOS_O_RDONLY);
	if (fd < 0) {
		printf("File not found - %s\n", path);
		return 0;
	}
	find_fd(ctx, fd, path);
	API->f_close(fd);
	return 0;
}

/* FIND [/V] [/C] [/N] [/I] "string" [files]: exit status 0 if found, 1 if not, 2 on errors */
static int cmd_find(int argc, char **argv)
{
	find_t f = { 0 };
	int files = 0, first = 0;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (a[0] == '/' && a[1] && !a[2]) {
			switch (toupper((unsigned char)a[1])) {
			case 'V': f.invert = 1; break;
			case 'C': f.count = 1; break;
			case 'N': f.number = 1; break;
			case 'I': f.nocase = 1; break;
			default: printf("Invalid switch - %s\n", a); return 2;
			}
		} else if (!f.str) {
			f.str = a;
		} else {
			if (!first)
				first = i;
			files++;
		}
	}
	if (!f.str) {
		printf("FIND [/V] [/C] [/N] [/I] \"string\" [files]  (or command | FIND \"string\")\n"
		       "  /V lines without the string  /C only count  /N line numbers  /I ignore case\n");
		return 2;
	}
	if (!files) {
		int fd = filter_input(NULL, "FIND");
		if (fd < 0)
			return 2;
		find_fd(&f, fd, NULL);
	} else {
		for (int i = first; i < argc; i++) {
			if (argv[i][0] == '/' || argv[i] == f.str)
				continue;
			int r = for_each(argv[i], find_one, &f, 0);
			if (r == 0 || r == -P4DOS_ENOENT)
				printf("File not found - %s\n", argv[i]);
			else if (r < 0)
				err(r);
		}
	}
	return f.found ? 0 : 1;
}

static int s_sort_col, s_sort_rev;

static int sort_cmp(const void *a, const void *b)
{
	const char *x = *(char *const *)a, *y = *(char *const *)b;
	const size_t lx = strlen(x), ly = strlen(y);
	x += (size_t)s_sort_col < lx ? (size_t)s_sort_col : lx;
	y += (size_t)s_sort_col < ly ? (size_t)s_sort_col : ly;
	const int r = strcasecmp(x, y);
	return s_sort_rev ? -r : r;
}

/* SORT [/R] [/+n] [file]: the lines in order, ignoring case (/R reversed, /+n from column n) */
static int cmd_sort(int argc, char **argv)
{
	const char *name = NULL;
	s_sort_col = 0;
	s_sort_rev = 0;
	for (int i = 1; i < argc; i++) {
		if (!strcasecmp(argv[i], "/R"))
			s_sort_rev = 1;
		else if (argv[i][0] == '/' && argv[i][1] == '+')
			s_sort_col = atoi(argv[i] + 2) > 0 ? atoi(argv[i] + 2) - 1 : 0;
		else if (argv[i][0] == '/') {
			printf("Invalid switch - %s\n", argv[i]);
			return 1;
		} else
			name = argv[i];
	}
	int fd = filter_input(name, "SORT");
	if (fd < 0)
		return 1;
	static reader_t rd;
	reader_init(&rd, fd);
	char line[1024];
	char **lines = NULL;
	int n = 0, cap = 0, len, rc = 0;
	while ((len = reader_line(&rd, line, sizeof(line))) >= 0) {
		if (n == cap) {
			cap = cap ? cap * 2 : 256;
			char **nl = realloc(lines, cap * sizeof(char *));
			if (!nl) {
				rc = 1;
				break;
			}
			lines = nl;
		}
		if (!(lines[n] = malloc(len + 1))) {
			rc = 1;
			break;
		}
		memcpy(lines[n++], line, len + 1);
	}
	if (fd > 0)
		API->f_close(fd);
	if (rc)
		printf("Insufficient memory\n");
	else {
		qsort(lines, n, sizeof(char *), sort_cmp);
		for (int i = 0; i < n; i++)
			printf("%s\n", lines[i]);
	}
	for (int i = 0; i < n; i++)
		free(lines[i]);
	free(lines);
	return rc;
}

static int cmd_ver(void)
{
	p4dos_sysinfo_t si = { .size = sizeof(si) };
	API->sysinfo(&si);
	printf("\nP4-DOS Version %s  (BIOS %s, API %lu)\n", OS_VERSION, si.bios_version, (unsigned long)si.api_version);
	printf("%s, %lu cores at %lu MHz\n\n", si.board, (unsigned long)si.cores, (unsigned long)si.cpu_mhz);
	return 0;
}

static int cmd_vol(int argc, char **argv)
{
	int d = argc > 1 ? toupper((unsigned char)argv[1][0]) : API->drv_get();
	p4dos_drive_info_t di = { .size = sizeof(di) };
	int r = API->drv_info(d, &di);
	if (r < 0) {
		err(r);
		return 1;
	}
	if (di.label[0])
		printf(" Volume in drive %c is %s\n", d, di.label);
	else
		printf(" Volume in drive %c has no label\n", d);
	char t[24], f[24];
	fmt_num(t, sizeof(t), di.total_bytes);
	fmt_num(f, sizeof(f), di.free_bytes);
	printf(" %s, %s bytes total, %s bytes free\n", di.fs_type, t, f);
	return 0;
}

static int cmd_mem(void)
{
	p4dos_mem_info_t m = { .size = sizeof(m) };
	API->mem_info(&m);
	char a[24], b[24], c[24], d[24], e[24];
	fmt_num(a, sizeof(a), m.internal_total);
	fmt_num(b, sizeof(b), m.internal_free);
	fmt_num(c, sizeof(c), m.psram_total);
	fmt_num(d, sizeof(d), m.psram_free);
	fmt_num(e, sizeof(e), m.psram_largest);
	printf("\nMemory Type        Total          Free\n");
	printf("----------------  -------------  -------------\n");
	printf("Internal RAM      %13s  %13s\n", a, b);
	printf("PSRAM             %13s  %13s\n", c, d);
	printf("\nLargest executable program size  %13s bytes\n\n", e);
	return 0;
}

static const char *s_days[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };

static int cmd_date(int argc, char **argv)
{
	p4dos_time_t t = { .size = sizeof(t) };
	API->time_get(&t);
	char line[LINE];
	const char *in = argc > 1 ? argv[1] : NULL;
	if (!in) {
		printf("Current date is %s %02u/%02u/%04u\nEnter new date (dd-mm-yyyy): ", s_days[t.weekday % 7], t.day, t.month, t.year);
		fflush(stdout);
		if (API->con_readline(line, sizeof(line)) <= 0)
			return 0;
		in = line;
	}
	unsigned d, m, y;
	if (sscanf(in, "%u%*[-/.]%u%*[-/.]%u", &d, &m, &y) != 3) {
		printf("Invalid date\n");
		return 1;
	}
	if (y < 100)
		y += 2000;
	t.day = d;
	t.month = m;
	t.year = y;
	if (API->time_set(&t) < 0) {
		printf("Invalid date\n");
		return 1;
	}
	return 0;
}

static int cmd_time(int argc, char **argv)
{
	p4dos_time_t t = { .size = sizeof(t) };
	API->time_get(&t);
	char line[LINE];
	const char *in = argc > 1 ? argv[1] : NULL;
	if (!in) {
		printf("Current time is %02u:%02u:%02u\nEnter new time: ", t.hour, t.minute, t.second);
		fflush(stdout);
		if (API->con_readline(line, sizeof(line)) <= 0)
			return 0;
		in = line;
	}
	unsigned h, m, s = 0;
	if (sscanf(in, "%u:%u:%u", &h, &m, &s) < 2) {
		printf("Invalid time\n");
		return 1;
	}
	t.hour = h;
	t.minute = m;
	t.second = s;
	if (API->time_set(&t) < 0) {
		printf("Invalid time\n");
		return 1;
	}
	return 0;
}

static int cmd_set(const char *rest)
{
	if (!rest || !*rest) {
		char buf[300];
		for (int i = 0; API->env_list(i, buf, sizeof(buf)) > 0; i++)
			printf("%s\n", buf);
		return 0;
	}
	const char *eq = strchr(rest, '=');
	if (!eq) {
		const char *v = API->env_get(rest);
		if (v)
			printf("%s=%s\n", rest, v);
		else
			printf("Environment variable %s not defined\n", rest);
		return v ? 0 : 1;
	}
	char name[64];
	snprintf(name, sizeof(name), "%.*s", (int)(eq - rest), rest);
	int r = API->env_set(name, eq + 1);
	if (r < 0) {
		printf("Out of environment space\n");
		return 1;
	}
	return 0;
}

static int cmd_help(void)
{
	fputs("P4-DOS internal commands:\n"
	       "  ATTRIB [+R|-R] [+H|-H] [+S|-S] [+A|-A] [files] [/S] [/D]  show or change attributes\n"
	       "  CALL file [args]      run a batch file and come back\n"
	       "  CD / CHDIR [path]     show or change the current directory\n"
	       "  CLS                   clear the screen\n"
	       "  CHOICE [/C keys] [/N] [/T c,nn] [text]  ask for a key (ERRORLEVEL = its place)\n"
	       "  COPY [/Y|/-Y] src[+src] [dest]  copy or join files; COPY CON file: type it in\n"
	       "  DATE [dd-mm-yyyy]     show or set the date\n"
	       "  DEL / ERASE files     delete files (wildcards allowed)\n"
	       "  DELTREE [/Y] path     delete a directory with everything in it\n"
	       "  DIR [path] [/W /P /B /S] [/A[:]HSRDA] [/O[:]NESDG]  list files (- = not, reversed)\n"
	       "  FOR %V IN (set) DO cmd  cmd for each item or file (%%V in batch files)\n"
	       "  GOTO label            jump to :label in a batch file (GOTO :EOF ends it)\n"
	       "  FIND [/V/C/N/I] \"text\" [files]  lines containing the text\n"
	       "  ECHO [ON|OFF|text]    show text, or turn command echo on/off\n"
	       "  EXIT                  leave the command interpreter\n"
	       "  IF [NOT] ERRORLEVEL n|EXIST file|[/I] a==b cmd  run cmd if true\n"
	       "  IPCONFIG [/STATIC ip [mask [gw [dns]]] | /DHCP]  network address, SSH server\n"
	       "  KEYB [UK|IT|US]       keyboard layout\n"
	       "  MD / MKDIR dir        make a directory\n"
	       "  MEM                   show memory\n"
	       "  MOVE [/Y|/-Y] files dest  move files (to another drive too) or rename a directory\n"
	       "  MORE [file]           show a screen at a time (command | MORE)\n"
	       "  MODE [160x60]         text mode: 80x25, 160x45, 160x60, 160x80\n"
	       "  PATH [dirs]           show or set the program search path\n"
	       "  PAUSE                 wait for a key\n"
	       "  PLAY [file] [/L]      play WAV/MP3/OGG/FLAC music in the background (/L: loop);\n"
	       "                        PLAY alone stops it\n"
	       "  PROMPT [text]         set the prompt ($P path, $G >, $N drive, $D date, $T time)\n"
	       "  REBOOT                restart the computer\n"
	       "  REM                   comment (in batch files)\n"
	       "  REN / RENAME old new  rename a file\n"
	       "  RD / RMDIR dir        remove an empty directory\n"
	       "  SET [name[=value]]    show or set environment variables\n"
	       "  SHIFT                 move the batch arguments: %2 becomes %1...\n"
	       "  SORT [/R] [/+n] [file] sort lines (/R reverse, /+n from column n)\n"
	       "  TIME [hh:mm[:ss]]     show or set the time\n"
	       "  TREE [path] [/F] [/A] draw the directory tree (/F with files, /A in ASCII)\n"
	       "  TYPE file [/P]        show a text file (/P: a screen at a time)\n"
	       "  VER                   show the version\n"
	       "  VOL [d:]              show the volume label and space\n"
	       "  VOLUME [0-100]        show or set the sound volume\n"
	       "  XCOPY src [dest] [/S] [/E] [/Y] [/Q] [/H]  copy files and directory trees\n"
	       "  X:                    change the current drive (C: SD card, D: USB drive)\n"
	       "Programs (.ELF) and batch files (.BAT) run by name.\n"
	       "  cmd > file   output to a file (>> appends, > NUL discards; 2> errors, 2>&1 both)\n"
	       "  cmd < file   input from a file\n"
	       "  cmd1 | cmd2  output of cmd1 as input of cmd2 (e.g. DIR | SORT | MORE)\n", stdout);
	return 0;
}

/* ---------------- running ---------------- */

static int run_batch(const char *path, int argc, char **argv);

static int ends_with(const char *s, const char *ext)
{
	const size_t n = strlen(s), m = strlen(ext);
	return n >= m && !strcasecmp(s + n - m, ext);
}

/* finds a .BAT for name (as given, with .BAT, along PATH); 1 if found */
static int find_batch(const char *name, char *out, size_t max)
{
	p4dos_stat_t st = { .size = sizeof(st) };
	char cand[300];
	const int with_ext = ends_with(name, ".BAT");
	snprintf(cand, sizeof(cand), with_ext ? "%s" : "%s.BAT", name);
	if (API->f_stat(cand, &st) == 0 && !(st.attr & P4DOS_ATTR_DIR)) {
		snprintf(out, max, "%s", cand);
		return 1;
	}
	if (strpbrk(name, "\\:/"))
		return 0;
	const char *pe = API->env_get("PATH");
	while (pe && *pe) {
		const char *e = strchr(pe, ';');
		const int n = e ? (int)(e - pe) : (int)strlen(pe);
		snprintf(cand, sizeof(cand), "%.*s\\%s%s", n, pe, name, with_ext ? "" : ".BAT");
		if (n && API->f_stat(cand, &st) == 0 && !(st.attr & P4DOS_ATTR_DIR)) {
			snprintf(out, max, "%s", cand);
			return 1;
		}
		pe = e ? e + 1 : NULL;
	}
	return 0;
}

static int run_external(int argc, char **argv)
{
	char bat[300];
	if (!ends_with(argv[0], ".ELF") && find_batch(argv[0], bat, sizeof(bat)))
		return run_batch(bat, argc, argv);
	int r = API->exec(argv[0], argc, argv);
	if (r == -P4DOS_ENOENT) {
		printf("Bad command or file name\n");
		return s_errorlevel = 1;
	}
	if (r < 0) {
		err(r);
		return s_errorlevel = 1;
	}
	/* a program may leave the colours or the cursor changed */
	API->con_cursor(1);
	return s_errorlevel = r;
}

static int split_args(char *line, char **argv)
{
	int argc = 0;
	char *p = line;
	while (*p && argc < MAX_ARGS - 1) {
		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p)
			break;
		if (*p == '"') {
			argv[argc++] = ++p;
			while (*p && *p != '"')
				p++;
		} else {
			argv[argc++] = p;
			while (*p && *p != ' ' && *p != '\t')
				p++;
		}
		if (*p)
			*p++ = 0;
	}
	argv[argc] = NULL;
	return argc;
}

static const char *s_internal[] = {
	"CD", "CHDIR", "CLS", "COPY", "DATE", "DEL", "ERASE", "DIR", "ECHO", "EXIT", "HELP", "IPCONFIG", "KEYB", "MODE",
	"MD", "MKDIR", "MEM", "MORE", "FIND", "SORT", "PATH", "PAUSE", "PLAY", "PROMPT", "REBOOT", "REM", "REN", "RENAME", "RD",
	"RMDIR", "SET", "XCOPY", "ATTRIB", "TREE", "DELTREE", "MOVE", "CHOICE", "TIME", "IF", "FOR", "GOTO", "CALL", "SHIFT", "TYPE", "VER", "VOL", "VOLUME", NULL
};

static int execute(char *line);

/* the batch file running now (GOTO, SHIFT and %0-%9 act on it) */
typedef struct batch {
	char *text;                 /* the whole file */
	size_t len, pos;            /* pos: start of the next line */
	int argc, shift;
	char **argv;
	int done;                   /* GOTO :EOF, or a label not found */
} batch_t;

static batch_t *s_batch;

/* %0-%9 (batch arguments, after SHIFT), %NAME% from the environment, %ERRORLEVEL%, %CD%,
 * %DATE%, %TIME%; %% is %. keep: unknown names stay as written (the command prompt) */
static void expand(const char *in, char *out, size_t max, int argc, char **argv, int keep)
{
	size_t o = 0;
	const int shift = s_batch && argv == s_batch->argv ? s_batch->shift : 0;
	char tmp[300];
	while (*in && o < max - 1) {
		const char *v = NULL;
		if (in[0] == '%' && in[1] == '%' && argv) {
			out[o++] = '%';
			in += 2;
			continue;
		} else if (in[0] == '%' && isdigit((unsigned char)in[1]) && argv) {
			const int i = in[1] - '0' + shift;
			if (i < argc)
				v = argv[i];
			in += 2;
		} else if (in[0] == '%' && in[1] && in[1] != ' ' && strchr(in + 1, '%')) {
			const char *e = strchr(in + 1, '%');
			char name[64];
			snprintf(name, sizeof(name), "%.*s", (int)(e - in - 1), in + 1);
			v = API->env_get(name);
			p4dos_time_t t = { .size = sizeof(t) };
			if (v) {
			} else if (!strcasecmp(name, "ERRORLEVEL")) {
				snprintf(tmp, sizeof(tmp), "%d", s_errorlevel);
				v = tmp;
			} else if (!strcasecmp(name, "CD")) {
				API->dir_get(0, tmp, sizeof(tmp));
				v = tmp;
			} else if (!strcasecmp(name, "DATE") && API->time_get(&t) == 0) {
				snprintf(tmp, sizeof(tmp), "%02u/%02u/%04u", t.day, t.month, t.year);
				v = tmp;
			} else if (!strcasecmp(name, "TIME") && API->time_get(&t) == 0) {
				snprintf(tmp, sizeof(tmp), "%02u:%02u:%02u", t.hour, t.minute, t.second);
				v = tmp;
			} else if (keep) {
				v = NULL;
				for (const char *c = in; c <= e && o < max - 1; c++)
					out[o++] = *c;
			}
			in = e + 1;
		} else {
			out[o++] = *in++;
			continue;
		}
		if (v)
			for (; *v && o < max - 1; v++)
				out[o++] = *v;
	}
	out[o] = 0;
}

/* the next line of the batch file (CR LF cut); 0 at the end */
static int batch_line(batch_t *b, char *out, size_t max)
{
	if (b->done || b->pos >= b->len)
		return 0;
	size_t n = 0;
	while (b->pos < b->len && b->text[b->pos] != '\n') {
		const char c = b->text[b->pos++];
		if (c != '\r' && n < max - 1)
			out[n++] = c;
	}
	if (b->pos < b->len)
		b->pos++;
	out[n] = 0;
	return 1;
}

/* GOTO label: the line after ":label" (case-insensitive, first word); :EOF ends the batch */
static int cmd_goto(const char *label)
{
	if (!s_batch)
		return 0;   /* outside a batch file: ignored, as in DOS */
	while (*label == ':')
		label++;
	int n = 0;
	while (label[n] && label[n] != ' ' && label[n] != '\t')
		n++;
	if (!n) {
		printf("Label not specified\n");
		s_batch->done = 1;
		return 1;
	}
	if (n == 3 && !strncasecmp(label, "EOF", 3)) {
		s_batch->done = 1;
		return 0;
	}
	char line[LINE * 2];
	s_batch->pos = 0;
	while (batch_line(s_batch, line, sizeof(line))) {
		const char *l = line;
		while (*l == ' ' || *l == '\t')
			l++;
		if (*l != ':')
			continue;
		l++;
		int m = 0;
		while (l[m] && l[m] != ' ' && l[m] != '\t')
			m++;
		if (m == n && !strncasecmp(l, label, n))
			return 0;
	}
	printf("Label not found - %.*s\n", n, label);
	s_batch->done = 1;
	return 1;
}

static int run_batch(const char *path, int argc, char **argv)
{
	if (s_batch_depth > 8) {
		printf("Batch nesting too deep\n");
		return 1;
	}
	FILE *f = fopen(path, "rb");
	if (!f) {
		printf("Batch file missing\n");
		return 1;
	}
	batch_t b = { .argc = argc, .argv = argv };
	fseek(f, 0, SEEK_END);
	long sz = ftell(f);
	fseek(f, 0, SEEK_SET);
	b.text = malloc(sz > 0 ? sz : 1);
	if (!b.text) {
		fclose(f);
		printf("Insufficient memory\n");
		return 1;
	}
	b.len = sz > 0 ? fread(b.text, 1, sz, f) : 0;
	fclose(f);
	for (size_t i = 0; i < b.len; i++)
		if (b.text[i] == 0x1A) {   /* DOS end of file */
			b.len = i;
			break;
		}

	batch_t *const outer = s_batch;
	s_batch = &b;
	s_batch_depth++;
	char raw[LINE * 2], line[LINE * 2];
	while (!s_exit && batch_line(&b, raw, sizeof(raw))) {
		char *l = raw;
		while (*l == ' ' || *l == '\t')
			l++;
		if (!*l || *l == ':')
			continue;
		int quiet = 0;
		if (*l == '@') {
			quiet = 1;
			l++;
		}
		expand(l, line, sizeof(line), argc, argv, 0);
		if (s_echo && !quiet) {
			char cwd[300];
			API->dir_get(0, cwd, sizeof(cwd));
			printf("%s>%s\n", cwd, line);
		}
		execute(line);
		if (interrupted()) {
			printf("Terminate batch job (Y/N)? Y\n");
			break;
		}
	}
	s_batch_depth--;
	s_batch = outer;
	free(b.text);
	return s_errorlevel;
}

/* ---------------- IF, FOR ---------------- */

/* IF [NOT] ERRORLEVEL n | EXIST file | [/I] a==b  command */
static int cmd_if(const char *rest)
{
	const char *p = rest;
	int not = 0, nocase = 0, cond;
	#define SKIP() while (*p == ' ' || *p == '\t') p++
	#define WORD(w) (!strncasecmp(p, w, strlen(w)) && (p[strlen(w)] == ' ' || p[strlen(w)] == '\t'))
	SKIP();
	if (WORD("/I")) {
		nocase = 1;
		p += 2;
		SKIP();
	}
	if (WORD("NOT")) {
		not = 1;
		p += 3;
		SKIP();
	}
	if (WORD("/I")) {
		nocase = 1;
		p += 2;
		SKIP();
	}
	if (WORD("ERRORLEVEL")) {
		p += 10;
		SKIP();
		if (!isdigit((unsigned char)*p))
			goto syntax;
		cond = s_errorlevel >= atoi(p);
		while (*p && *p != ' ' && *p != '\t')
			p++;
	} else if (WORD("EXIST")) {
		p += 5;
		SKIP();
		char name[260];
		int n = 0;
		if (*p == '"') {
			p++;
			while (*p && *p != '"' && n < (int)sizeof(name) - 1)
				name[n++] = *p++;
			if (*p == '"')
				p++;
		} else {
			while (*p && *p != ' ' && *p != '\t' && n < (int)sizeof(name) - 1)
				name[n++] = *p++;
		}
		name[n] = 0;
		if (!n)
			goto syntax;
		p4dos_stat_t st = { .size = sizeof(st) };
		if (has_wild(name)) {
			char full[300], dir[300], pat[128];
			cond = 0;
			if (API->path_full(name, full, sizeof(full)) == 0) {
				split_path(full, dir, sizeof(dir), pat, sizeof(pat));
				int h = API->d_open(dir);
				if (h >= 0) {
					p4dos_dirent_t e = { .size = sizeof(e) };
					while (!cond && API->d_read(h, &e) > 0)
						cond = wild_match(pat, e.name) && !(e.attr & P4DOS_ATTR_DIR);
					API->d_close(h);
				}
			}
		} else {
			cond = API->f_stat(name, &st) == 0;
		}
	} else {
		/* a==b: the strings as written, quotes included; a may be empty ("%1"=="") */
		const char *eq = strstr(p, "==");
		if (!eq)
			goto syntax;
		const char *a = p, *ae = eq;
		while (ae > a && (ae[-1] == ' ' || ae[-1] == '\t'))
			ae--;
		const char *bp = eq + 2;
		while (*bp == ' ' || *bp == '\t')
			bp++;
		const char *be = bp;
		if (*be == '"') {
			be++;
			while (*be && *be != '"')
				be++;
			if (*be == '"')
				be++;
		} else {
			while (*be && *be != ' ' && *be != '\t')
				be++;
		}
		const size_t la = ae - a, lb = be - bp;
		cond = la == lb && (nocase ? !strncasecmp(a, bp, la) : !strncmp(a, bp, la));
		p = be;
	}
	SKIP();
	if (!*p)
		goto syntax;
	if (cond != not) {
		char cmd[LINE * 2 + 2];
		snprintf(cmd, sizeof(cmd), "%s", p);
		return execute(cmd);
	}
	return 0;
syntax:
	printf("Syntax error\n");
	return 1;
	#undef SKIP
	#undef WORD
}

typedef struct {
	const char *var, *cmd;
	char prefix[260];
} for_t;

/* the command with every %V replaced by the item */
static void for_run(const for_t *f, const char *item)
{
	char cmd[LINE * 2 + 2];
	size_t o = 0;
	const size_t vl = strlen(f->var);
	for (const char *c = f->cmd; *c && o < sizeof(cmd) - 1;) {
		if (!strncmp(c, f->var, vl)) {
			for (const char *i = item; *i && o < sizeof(cmd) - 1; i++)
				cmd[o++] = *i;
			c += vl;
		} else {
			cmd[o++] = *c++;
		}
	}
	cmd[o] = 0;
	if (s_echo && s_batch) {
		char cwd[300];
		API->dir_get(0, cwd, sizeof(cwd));
		printf("%s>%s\n", cwd, cmd);
	}
	execute(cmd);
}

static int for_one(const char *path, const char *name, void *ctx)
{
	(void)path;
	const for_t *f = ctx;
	char item[300];
	snprintf(item, sizeof(item), "%s%s", f->prefix, name);
	for_run(f, item);
	return interrupted() ? -1 : 0;
}

/* FOR %V IN (set) DO command (%%V in a batch file); file names in the set may have wildcards */
static int cmd_for(const char *rest)
{
	const char *p = rest;
	while (*p == ' ' || *p == '\t')
		p++;
	char var[4];
	if (p[0] != '%' || !p[1] || p[1] == ' ' || (p[2] != ' ' && p[2] != '\t'))
		goto syntax;
	snprintf(var, sizeof(var), "%%%c", p[1]);
	p += 2;
	while (*p == ' ' || *p == '\t')
		p++;
	if (strncasecmp(p, "IN", 2))
		goto syntax;
	p += 2;
	while (*p == ' ' || *p == '\t')
		p++;
	if (*p != '(')
		goto syntax;
	const char *set = ++p;
	const char *close = strchr(set, ')');
	if (!close)
		goto syntax;
	p = close + 1;
	while (*p == ' ' || *p == '\t')
		p++;
	if (strncasecmp(p, "DO", 2) || (p[2] != ' ' && p[2] != '\t'))
		goto syntax;
	p += 2;
	while (*p == ' ' || *p == '\t')
		p++;
	if (!*p)
		goto syntax;
	for_t f = { .var = var, .cmd = p };
	char item[260];
	const char *s = set;
	while (s < close) {
		while (s < close && (*s == ' ' || *s == '\t' || *s == ',' || *s == ';'))
			s++;
		int n = 0;
		if (s < close && *s == '"') {
			item[n++] = *s++;
			while (s < close && *s != '"' && n < (int)sizeof(item) - 2)
				item[n++] = *s++;
			if (s < close)
				item[n++] = *s++;
		} else {
			while (s < close && *s != ' ' && *s != '\t' && *s != ',' && *s != ';' && n < (int)sizeof(item) - 1)
				item[n++] = *s++;
		}
		item[n] = 0;
		if (!n)
			continue;
		if (has_wild(item)) {
			/* the matching files, with the directory as written */
			const char *sl = NULL;
			for (const char *c = item; *c; c++)
				if (*c == '\\' || *c == '/' || *c == ':')
					sl = c;
			snprintf(f.prefix, sizeof(f.prefix), "%.*s", sl ? (int)(sl - item + 1) : 0, item);
			if (for_each(item, for_one, &f, 0) < 0)
				break;
		} else {
			for_run(&f, item);
			if (interrupted())
				break;
		}
		if (s_exit || (s_batch && s_batch->done))
			break;
	}
	return 0;
syntax:
	printf("Syntax error\n");
	return 1;
}

/* returns the command's exit status */

/* MODE [CON] [COLS=c] [LINES=l] | MODE 160x60 | MODE 80: the console text mode */
static const struct { int cols, rows; } s_modes[] = { { 80, 25 }, { 160, 45 }, { 160, 60 }, { 160, 80 } };

/* "a.b.c.d" -> 4 bytes; 0 if not an address */
static int parse_ip(const char *s, uint8_t out[4])
{
	for (int i = 0; i < 4; i++) {
		if (*s < '0' || *s > '9')
			return 0;
		unsigned v = 0;
		int n = 0;
		while (*s >= '0' && *s <= '9' && n < 4)
			v = v * 10 + (unsigned)(*s++ - '0'), n++;
		if (v > 255 || n > 3)
			return 0;
		out[i] = (uint8_t)v;
		if (i < 3 && *s++ != '.')
			return 0;
	}
	return *s == 0;
}

/* IPCONFIG /STATIC ip [netmask [gateway [dns]]] | /DHCP: saved in the BIOS SETUP, used at once */
static int cmd_ipconfig_set(int argc, char **argv)
{
	if (API->version < 12) {
		printf("The BIOS has no static address support (API 12)\n");
		return 1;
	}
	p4dos_net_config_t nc = { .size = sizeof(nc) };
	API->net_config(&nc, 0);
	if (!strcasecmp(argv[1], "/DHCP") && argc == 2) {
		nc.ip_static = 0;
	} else if (!strcasecmp(argv[1], "/STATIC") && argc >= 3 && argc <= 6) {
		if (!parse_ip(argv[2], nc.ip)) {
			printf("Not an IP address: %s\n", argv[2]);
			return 1;
		}
		/* defaults: a /24 network, the gateway at .1, the gateway as DNS server */
		const uint8_t m24[4] = { 255, 255, 255, 0 };
		memcpy(nc.netmask, m24, 4);
		if (argc > 3 && !parse_ip(argv[3], nc.netmask)) {
			printf("Not a netmask: %s\n", argv[3]);
			return 1;
		}
		for (int i = 0; i < 4; i++)
			nc.gateway[i] = nc.ip[i] & nc.netmask[i];
		nc.gateway[3] |= 1;
		if (argc > 4 && !parse_ip(argv[4], nc.gateway)) {
			printf("Not a gateway address: %s\n", argv[4]);
			return 1;
		}
		memcpy(nc.dns, nc.gateway, 4);
		if (argc > 5 && !parse_ip(argv[5], nc.dns)) {
			printf("Not a DNS server address: %s\n", argv[5]);
			return 1;
		}
		nc.ip_static = 1;
	} else {
		printf("IPCONFIG                                   the network state\n"
		       "IPCONFIG /STATIC ip [netmask [gateway [dns]]]  a fixed address (netmask 255.255.255.0,\n"
		       "                                           gateway .1 of the network, DNS = gateway)\n"
		       "IPCONFIG /DHCP                             the address from the router again\n"
		       "Saved in the BIOS SETUP (Network page) and used at once.\n");
		return 1;
	}
	const int r = API->net_config(&nc, 1);
	if (r < 0) {
		printf("Not changed (error %d)\n", r);
		return 1;
	}
	if (nc.ip_static)
		printf("Static address %u.%u.%u.%u, netmask %u.%u.%u.%u, gateway %u.%u.%u.%u, DNS %u.%u.%u.%u: saved\n",
		       nc.ip[0], nc.ip[1], nc.ip[2], nc.ip[3], nc.netmask[0], nc.netmask[1], nc.netmask[2], nc.netmask[3],
		       nc.gateway[0], nc.gateway[1], nc.gateway[2], nc.gateway[3], nc.dns[0], nc.dns[1], nc.dns[2], nc.dns[3]);
	else
		printf("Address from DHCP: saved, asking the router\n");
	return 0;
}

static int cmd_mode(int argc, char **argv)
{
	int cols = 0, rows = 0;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (!strcasecmp(a, "CON") || !strcasecmp(a, "CON:"))
			continue;
		if (!strncasecmp(a, "COLS=", 5))
			cols = atoi(a + 5);
		else if (!strncasecmp(a, "LINES=", 6))
			rows = atoi(a + 6);
		else if (!strcasecmp(a, "CO80") || !strcasecmp(a, "BW80"))
			cols = 80;
		else if (a[0] >= '0' && a[0] <= '9') {
			cols = atoi(a);
			const char *x = strpbrk(a, "xX,");
			if (x)
				rows = atoi(x + 1);
		} else {
			printf("Invalid parameter - %s\n", a);
			return 1;
		}
	}
	if (API->con_mode == NULL) {
		printf("The BIOS has no text modes\n");
		return 1;
	}
	if (cols == 0 && rows == 0) {
		int c, r;
		API->con_size(&c, &r);
		printf("\nStatus for device CON:\n----------------------\n    Columns=%d\n    Lines=%d\n\n", c, r);
		printf("Modes: MODE 80x25, 160x45, 160x60, 160x80 (also MODE CON COLS=c LINES=l)\n");
		return 0;
	}
	for (int m = 0; m < (int)(sizeof(s_modes) / sizeof(s_modes[0])); m++) {
		if ((cols == 0 || cols == s_modes[m].cols) && (rows == 0 || rows == s_modes[m].rows)) {
			API->con_mode(m);
			return 0;
		}
	}
	printf("Text mode not available: modes are 80x25, 160x45, 160x60, 160x80\n");
	return 1;
}

static int execute_cmd(char *line)
{
	while (*line == ' ' || *line == '\t')
		line++;
	if (!*line)
		return 0;

	/* "CD.." "DIR/W" "CD\": split an internal command glued to its argument */
	char glued[LINE * 2 + 2];
	{
		int n = 0;
		while (isalpha((unsigned char)line[n]))
			n++;
		if (n && (line[n] == '.' || line[n] == '\\' || line[n] == '/') && !(n == 4 && !strncasecmp(line, "ECHO", 4))) {
			for (int i = 0; s_internal[i]; i++)
				if ((int)strlen(s_internal[i]) == n && !strncasecmp(line, s_internal[i], n)) {
					snprintf(glued, sizeof(glued), "%.*s %s", n, line, line + n);
					line = glued;
					break;
				}
		}
	}

	/* commands that take the raw rest of the line */
	char word[16];
	int wn = 0;
	while (line[wn] && line[wn] != ' ' && line[wn] != '\t' && wn < 15) {
		word[wn] = line[wn];
		wn++;
	}
	word[wn] = 0;
	const char *rest = line + wn;
	while (*rest == ' ' || *rest == '\t')
		rest++;

	if (!strcasecmp(word, "REM"))
		return 0;
	if (!strcasecmp(word, "ECHO") || !strncasecmp(line, "ECHO.", 5)) {
		if (!strncasecmp(line, "ECHO.", 5))
			printf("%s\n", line + 5);
		else if (!*rest)
			printf("ECHO is %s\n", s_echo ? "on" : "off");
		else if (!strcasecmp(rest, "ON"))
			s_echo = 1;
		else if (!strcasecmp(rest, "OFF"))
			s_echo = 0;
		else
			printf("%s\n", line + wn + 1);   /* only the one space after ECHO goes, as in MS-DOS */
		return 0;
	}
	if (!strcasecmp(word, "SET"))
		return cmd_set(rest);
	if (!strcasecmp(word, "IF"))
		return cmd_if(rest);
	if (!strcasecmp(word, "FOR"))
		return cmd_for(rest);
	if (!strcasecmp(word, "GOTO"))
		return cmd_goto(rest);
	if (!strcasecmp(word, "CALL")) {
		if (!*rest)
			return 0;
		char cmd[LINE * 2 + 2];
		snprintf(cmd, sizeof(cmd), "%s", rest);
		return execute(cmd);
	}
	if (!strcasecmp(word, "SHIFT")) {
		if (s_batch)
			s_batch->shift++;
		return 0;
	}
	if (!strcasecmp(word, "PATH")) {
		if (!*rest) {
			const char *p = API->env_get("PATH");
			printf(p ? "PATH=%s\n" : "No Path\n", p);
		} else {
			API->env_set("PATH", strcmp(rest, ";") ? rest : NULL);
		}
		return 0;
	}
	if (!strcasecmp(word, "PROMPT")) {
		API->env_set("PROMPT", *rest ? rest : "$P$G");
		return 0;
	}

	char buf[LINE * 2 + 2];
	snprintf(buf, sizeof(buf), "%s", line);
	char *argv[MAX_ARGS];
	int argc = split_args(buf, argv);
	if (!argc)
		return 0;
	const char *c = argv[0];

	if (strlen(c) == 2 && c[1] == ':' && isalpha((unsigned char)c[0])) {
		int r = API->drv_set(c[0]);
		if (r < 0) {
			printf("%s reading drive %c\n", API->strerror(-r), toupper((unsigned char)c[0]));
			return 1;
		}
		return 0;
	}
	if (!strcasecmp(c, "DIR")) return cmd_dir(argc, argv);
	if (!strcasecmp(c, "CD") || !strcasecmp(c, "CHDIR")) return cmd_cd(argc, argv);
	if (!strcasecmp(c, "MD") || !strcasecmp(c, "MKDIR")) return cmd_md(argc, argv);
	if (!strcasecmp(c, "RD") || !strcasecmp(c, "RMDIR")) return cmd_rd(argc, argv);
	if (!strcasecmp(c, "DEL") || !strcasecmp(c, "ERASE")) return cmd_del(argc, argv);
	if (!strcasecmp(c, "COPY")) return cmd_copy(argc, argv);
	if (!strcasecmp(c, "MOVE")) return cmd_move(argc, argv);
	if (!strcasecmp(c, "CHOICE")) return s_errorlevel = cmd_choice(argc, argv);
	if (!strcasecmp(c, "XCOPY")) return s_errorlevel = cmd_xcopy(argc, argv);
	if (!strcasecmp(c, "ATTRIB")) return cmd_attrib(argc, argv);
	if (!strcasecmp(c, "TREE")) return cmd_tree(argc, argv);
	if (!strcasecmp(c, "DELTREE")) return cmd_deltree(argc, argv);
	if (!strcasecmp(c, "REN") || !strcasecmp(c, "RENAME")) return cmd_ren(argc, argv);
	if (!strcasecmp(c, "TYPE")) return cmd_type(argc, argv);
	if (!strcasecmp(c, "MORE")) return cmd_more(argc, argv);
	if (!strcasecmp(c, "FIND")) return s_errorlevel = cmd_find(argc, argv);
	if (!strcasecmp(c, "SORT")) return cmd_sort(argc, argv);
	if (!strcasecmp(c, "CLS")) { API->con_clear(); return 0; }
	if (!strcasecmp(c, "VER")) return cmd_ver();
	if (!strcasecmp(c, "VOL")) return cmd_vol(argc, argv);
	if (!strcasecmp(c, "MEM")) return cmd_mem();
	if (!strcasecmp(c, "DATE")) return cmd_date(argc, argv);
	if (!strcasecmp(c, "TIME")) return cmd_time(argc, argv);
	if (!strcasecmp(c, "HELP") || !strcmp(c, "?")) return cmd_help();
	if (!strcasecmp(c, "EXIT")) { s_exit = 1; return 0; }
	if (!strcasecmp(c, "REBOOT")) API->reboot();
	if (!strcasecmp(c, "PAUSE")) {
		printf("Press any key to continue . . .");
		fflush(stdout);
		API->con_getkey();
		printf("\n");
		return 0;
	}
	if (!strcasecmp(c, "IPCONFIG") && argc > 1)
		return cmd_ipconfig_set(argc, argv);
	if (!strcasecmp(c, "IPCONFIG")) {
		p4dos_net_info_t ni = { .size = sizeof(ni) };
		p4dos_net_config_t nc = { .size = sizeof(nc) };
		const int have_cfg = API->version >= 12 && API->net_config(&nc, 0) == 0;
		if (API->version < 2 || API->net_info(&ni) < 0) {
			printf("The BIOS has no network support\n");
			return 1;
		}
		printf("\nEthernet adapter:\n\n");
		if (!(ni.flags & P4DOS_NET_ENABLED)) {
			printf("   Disabled in the BIOS SETUP (Network page)\n");
			return 1;
		}
		printf("   Physical address . . . : %s\n", ni.mac);
		if (!(ni.flags & P4DOS_NET_LINK)) {
			printf("   Media state  . . . . . : cable disconnected\n");
			return 1;
		}
		printf("   Link speed . . . . . . : %lu Mbps\n", (unsigned long)ni.speed_mbps);
		printf("   Address from . . . . . : %s\n", have_cfg && nc.ip_static ? "static (IPCONFIG /DHCP for DHCP)" : "DHCP");
		if (!(ni.flags & P4DOS_NET_IP)) {
			printf("   IP address . . . . . . : waiting for DHCP\n");
			return 1;
		}
		printf("   IP address . . . . . . : %s\n", ni.ip);
		printf("   Subnet mask  . . . . . : %s\n", ni.netmask);
		printf("   Default gateway  . . . : %s\n", ni.gateway);
		if (API->version >= 8) {
			const uint32_t d = API->net_dns(0);
			if (d)
				printf("   DNS server . . . . . . : %lu.%lu.%lu.%lu\n", (unsigned long)(d >> 24), (unsigned long)(d >> 16 & 255),
				       (unsigned long)(d >> 8 & 255), (unsigned long)(d & 255));
		}
		printf("   Internet time  . . . . : %s\n", (ni.flags & P4DOS_NET_TIME) ? "clock set from pool.ntp.org" :
		       "not set (BIOS SETUP, Network page)");
		if (ni.flags & P4DOS_NET_SSH)
			printf("\n   SSH/SFTP/SCP server  . : p4dos@%s, port 22 (drives /C and /D)\n", ni.ip);
		return 0;
	}
	if (!strcasecmp(c, "MODE"))
		return cmd_mode(argc, argv);
	if (!strcasecmp(c, "PLAY") || !strcasecmp(c, "VOLUME")) {
		if (API->version < 3) {
			printf("The BIOS has no sound support\n");
			return 1;
		}
		if (!strcasecmp(c, "VOLUME")) {
			if (argc > 1)
				API->snd_volume(atoi(argv[1]));
			printf("Sound volume: %d\n", API->snd_volume(-1));
			return 0;
		}
		const char *file = NULL;
		uint32_t flags = 0;
		for (int i = 1; i < argc; i++) {
			if (!strcasecmp(argv[i], "/L"))
				flags |= P4DOS_SND_LOOP;
			else
				file = argv[i];
		}
		if (!file) {
			const int was = API->snd_music(NULL, P4DOS_SND_STATUS);
			API->snd_music(NULL, 0);
			printf(was ? "Music stopped\n" : "No music playing\n");
			return 0;
		}
		const int r = API->snd_music(file, flags);
		if (r < 0) {
			printf("%s: %s\n", file, API->strerror(-r));
			return 1;
		}
		printf("Playing %s%s (PLAY alone stops it)\n", file, (flags & P4DOS_SND_LOOP) ? " in a loop" : "");
		return 0;
	}
	if (!strcasecmp(c, "KEYB")) {
		if (argc > 1 && API->kbd_layout(argv[1]) < 0) {
			printf("Invalid keyboard code (UK, IT, US)\n");
			return 1;
		}
		printf("Keyboard layout: %s\n", API->kbd_layout_name());
		return 0;
	}
	return run_external(argc, argv);
}

/* ---------------- > >> < | ---------------- */

#define MAX_PIPE 8

typedef struct {
	char *cmd;
	char in[128], out[128], err[128];
	int append, err_append, err_out;   /* err_out: 2>&1 */
} seg_t;

/* takes the file name after < or > out of the line (blanks it); 0 if missing */
static int take_name(char *p, char *out, size_t max)
{
	while (*p == ' ' || *p == '\t')
		p++;
	size_t n = 0;
	if (*p == '"') {
		*p++ = ' ';
		while (*p && *p != '"') {
			if (n < max - 1)
				out[n++] = *p;
			*p++ = ' ';
		}
		if (*p)
			*p = ' ';
	} else {
		while (*p && *p != ' ' && *p != '\t' && *p != '<' && *p != '>' && *p != '|') {
			if (n < max - 1)
				out[n++] = *p;
			*p++ = ' ';
		}
	}
	out[n] = 0;
	return n > 0;
}

/* NUL and CON are devices; anything else is opened (or created). 0 and *fd, or an error */
static int open_std(const char *name, int write, int append, int *fd)
{
	char n[8];
	snprintf(n, sizeof(n), "%s", name);
	size_t l = strlen(n);
	if (l && n[l - 1] == ':')
		n[l - 1] = 0;
	if (!strcasecmp(n, "NUL")) {
		*fd = P4DOS_STD_NUL;
		return 0;
	}
	if (!strcasecmp(n, "CON")) {
		*fd = P4DOS_STD_CON;
		return 0;
	}
	int r = write ? API->f_open(name, P4DOS_O_WRONLY | P4DOS_O_CREAT | (append ? 0 : P4DOS_O_TRUNC))
	              : API->f_open(name, P4DOS_O_RDONLY);
	if (r < 0)
		return r;
	if (append)
		API->f_lseek(r, 0, P4DOS_SEEK_END);
	*fd = r;
	return 0;
}

static void pipe_name(char *out, size_t max, int i)
{
	/* %TEMP% if that directory exists, else \P4DOS on the boot drive */
	const char *t = API->env_get("TEMP");
	static char def[16];
	if (!t || !*t || !is_dir(t)) {
		p4dos_sysinfo_t si = { .size = sizeof(si) };
		API->sysinfo(&si);
		snprintf(def, sizeof(def), "%c:\\P4DOS", si.boot_drive ? si.boot_drive : 'C');
		t = def;
	}
	snprintf(out, max, "%s%sP4PIPE%d.TMP", t, t[strlen(t) - 1] == '\\' ? "" : "\\", i & 1);
}

/* runs a command line: splits it at | and takes < > >> out of each part, then runs the parts
 * one after the other, DOS style, through temporary files */
static int execute(char *line)
{
	if (!strpbrk(line, "<>|") || API->version < 4)
		return execute_cmd(line);
	{
		/* REM keeps its text as it is */
		const char *l = line;
		while (*l == ' ' || *l == '\t')
			l++;
		if (!strncasecmp(l, "REM", 3) && (l[3] == ' ' || l[3] == '\t' || !l[3]))
			return 0;
	}
	char buf[LINE * 2 + 2];
	snprintf(buf, sizeof(buf), "%s", line);
	seg_t seg[MAX_PIPE];
	memset(seg, 0, sizeof(seg));
	int ns = 0;
	seg[ns++].cmd = buf;
	int q = 0;
	for (char *p = buf; *p; p++) {
		if (*p == '"') {
			q = !q;
			continue;
		}
		if (q)
			continue;
		seg_t *sg = &seg[ns - 1];
		if (*p == '|') {
			if (ns == MAX_PIPE) {
				printf("Too many pipes\n");
				return 1;
			}
			*p = 0;
			seg[ns++].cmd = p + 1;
		} else if (*p == '<' || *p == '>') {
			const int out = *p == '>';
			/* "2>" (standard error) and "1>": the digit right before, at the start of a word */
			const int digit = out && p > buf && (p[-1] == '1' || p[-1] == '2') &&
			                  (p - 1 == buf || p[-2] == ' ' || p[-2] == '\t');
			const int to_err = digit && p[-1] == '2';
			if (digit)
				p[-1] = ' ';
			*p = ' ';
			int append = 0;
			if (out) {
				append = p[1] == '>';
				if (append)
					*++p = ' ';
			}
			if (to_err && p[1] == '&' && p[2] == '1') {
				p[1] = p[2] = ' ';
				p += 2;
				sg->err_out = 1;
				continue;
			}
			if (to_err)
				sg->err_append = append;
			else if (out)
				sg->append = append;
			if (!take_name(p + 1, to_err ? sg->err : out ? sg->out : sg->in, sizeof(sg->out))) {
				printf("Syntax error\n");
				return 1;
			}
		}
	}
	for (int i = 0; i < ns; i++) {
		char *c = seg[i].cmd;
		size_t l = strlen(c);
		while (l && (c[l - 1] == ' ' || c[l - 1] == '\t'))
			c[--l] = 0;
		while (*c == ' ' || *c == '\t')
			c++;
		seg[i].cmd = c;
		if (!*c && ns > 1) {
			printf("Syntax error\n");
			return 1;
		}
	}

	char tmp[2][160];
	pipe_name(tmp[0], sizeof(tmp[0]), 0);
	pipe_name(tmp[1], sizeof(tmp[1]), 1);
	int rc = 0;
	for (int i = 0; i < ns; i++) {
		int in = P4DOS_STD_QUERY, out = P4DOS_STD_QUERY, r = 0;
		const char *iname = seg[i].in[0] ? seg[i].in : (i > 0 ? tmp[(i - 1) & 1] : NULL);
		const char *oname = seg[i].out[0] ? seg[i].out : (i < ns - 1 ? tmp[i & 1] : NULL);
		if (iname && (r = open_std(iname, 0, 0, &in)) < 0) {
			printf("File not found - %s\n", iname);
			rc = 1;
			break;
		}
		if (oname && (r = open_std(oname, 1, seg[i].out[0] && seg[i].append, &out)) < 0) {
			printf("%s - %s\n", API->strerror(-r), oname);
			if (in >= 0)
				API->f_close(in);
			rc = 1;
			break;
		}
		int errfd = P4DOS_STD_QUERY;
		if (seg[i].err[0] && (r = open_std(seg[i].err, 1, seg[i].err_append, &errfd)) < 0) {
			printf("%s - %s\n", API->strerror(-r), seg[i].err);
			if (in >= 0)
				API->f_close(in);
			if (out >= 0)
				API->f_close(out);
			rc = 1;
			break;
		}
		fflush(stdout);
		fflush(stderr);
		const int old_in = in != P4DOS_STD_QUERY ? API->f_redirect(0, in) : P4DOS_STD_QUERY;
		const int old_out = out != P4DOS_STD_QUERY ? API->f_redirect(1, out) : P4DOS_STD_QUERY;
		const int efd = seg[i].err_out ? API->f_redirect(1, P4DOS_STD_QUERY) : errfd;
		const int old_err = efd != P4DOS_STD_QUERY ? API->f_redirect(2, efd) : P4DOS_STD_QUERY;
		rc = execute_cmd(seg[i].cmd);
		fflush(stdout);
		fflush(stderr);
		if (old_err != P4DOS_STD_QUERY)
			API->f_redirect(2, old_err);
		if (errfd >= 0)
			API->f_close(errfd);
		if (old_out != P4DOS_STD_QUERY)
			API->f_redirect(1, old_out);
		if (old_in != P4DOS_STD_QUERY)
			API->f_redirect(0, old_in);
		if (out >= 0)
			API->f_close(out);
		if (in >= 0)
			API->f_close(in);
		if (s_exit)
			break;
	}
	if (ns > 1) {
		API->f_unlink(tmp[0]);
		API->f_unlink(tmp[1]);
	}
	return rc;
}

static void show_prompt(void)
{
	const char *p = API->env_get("PROMPT");
	if (!p)
		p = "$P$G";
	char cwd[300];
	p4dos_time_t t = { .size = sizeof(t) };
	for (; *p; p++) {
		if (*p != '$' || !p[1]) {
			putchar(*p);
			continue;
		}
		switch (toupper((unsigned char)*++p)) {
		case 'P': API->dir_get(0, cwd, sizeof(cwd)); printf("%s", cwd); break;
		case 'N': putchar(API->drv_get()); break;
		case 'G': putchar('>'); break;
		case 'L': putchar('<'); break;
		case 'B': putchar('|'); break;
		case 'Q': putchar('='); break;
		case '$': putchar('$'); break;
		case '_': putchar('\n'); break;
		case 'D': API->time_get(&t); printf("%02u/%02u/%04u", t.day, t.month, t.year); break;
		case 'T': API->time_get(&t); printf("%02u:%02u:%02u", t.hour, t.minute, t.second); break;
		case 'V': printf("P4-DOS %s", OS_VERSION); break;
		default: break;
		}
	}
	fflush(stdout);
}

/* ---------------- CONFIG.SYS ---------------- */

static int s_step;              /* F8 at the POST: confirm each line */
static char s_shell[LINE];      /* SHELL= : run instead of the built-in prompt */

static int ask_yn(const char *what)
{
	printf("%s [Y,N]?", what);
	fflush(stdout);
	for (;;) {
		int k = API->con_getkey();
		if (k == 'y' || k == 'Y' || k == P4DOS_KEY_ENTER) {
			printf("Y\n");
			return 1;
		}
		if (k == 'n' || k == 'N' || k == P4DOS_KEY_ESC) {
			printf("N\n");
			return 0;
		}
	}
}

/*
 * Directives (case does not matter, "name=value" or "name value"):
 *   REM text, ; text          comments
 *   SET name=value            environment variable
 *   PATH=..., PROMPT=...      the same as SET PATH=..., SET PROMPT=...
 *   KEYB=UK|IT|US             keyboard layout
 *   INSTALL=program [args]    runs a program now
 *   SHELL=program [args]      runs that program instead of the P4-DOS prompt
 * FILES, BUFFERS, STACKS, FCBS, LASTDRIVE, DOS and BREAK from an MS-DOS CONFIG.SYS are
 * accepted and ignored; DEVICE and DEVICEHIGH are reported as not supported.
 */
static void config_line(char *l, int n)
{
	while (*l == ' ' || *l == '\t')
		l++;
	size_t len = strlen(l);
	while (len && (l[len - 1] == ' ' || l[len - 1] == '\t'))
		l[--len] = 0;
	if (!*l || *l == ';' || *l == '[')
		return;
	if (!strncasecmp(l, "REM", 3) && (!l[3] || l[3] == ' ' || l[3] == '\t'))
		return;
	/* the directive's name, then '=' or blanks, then the value */
	char name[16];
	int i = 0;
	while (l[i] && l[i] != '=' && l[i] != ' ' && l[i] != '\t' && i < (int)sizeof(name) - 1) {
		name[i] = toupper((unsigned char)l[i]);
		i++;
	}
	name[i] = 0;
	char *v = l + i;
	while (*v == ' ' || *v == '\t')
		v++;
	if (*v == '=')
		v++;
	while (*v == ' ' || *v == '\t')
		v++;

	if (s_step) {
		if (!ask_yn(l))
			return;
	}
	if (!strcmp(name, "SET")) {
		if (!strchr(v, '=') || cmd_set(v))
			printf("Error in CONFIG.SYS line %d\n", n);
	} else if (!strcmp(name, "PATH") || !strcmp(name, "PROMPT")) {
		if (API->env_set(name, v) < 0)
			printf("Error in CONFIG.SYS line %d\n", n);
	} else if (!strcmp(name, "KEYB")) {
		if (API->kbd_layout(v) < 0)
			printf("Invalid keyboard code in CONFIG.SYS line %d\n", n);
	} else if (!strcmp(name, "INSTALL")) {
		char buf[LINE];
		char *av[MAX_ARGS];
		snprintf(buf, sizeof(buf), "%s", v);
		if (split_args(buf, av) > 0) {
			int ac = 0;
			while (av[ac])
				ac++;
			run_external(ac, av);
		}
	} else if (!strcmp(name, "SHELL")) {
		snprintf(s_shell, sizeof(s_shell), "%s", v);
	} else if (!strcmp(name, "FILES") || !strcmp(name, "BUFFERS") || !strcmp(name, "STACKS") ||
	           !strcmp(name, "FCBS") || !strcmp(name, "LASTDRIVE") || !strcmp(name, "DOS") ||
	           !strcmp(name, "BREAK")) {
		/* MS-DOS settings with no meaning here */
	} else if (!strcmp(name, "DEVICE") || !strcmp(name, "DEVICEHIGH")) {
		printf("Device drivers are not supported: CONFIG.SYS line %d ignored\n", n);
	} else {
		printf("Unrecognized command in CONFIG.SYS\nError in CONFIG.SYS line %d\n", n);
	}
}

static void run_config(const char *path)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	char line[LINE * 2];
	int n = 0;
	while (fgets(line, sizeof(line), f)) {
		n++;
		line[strcspn(line, "\r\n")] = 0;
		config_line(line, n);
	}
	fclose(f);
}

int main(int argc, char **argv)
{
	/* line buffered even if the first output goes to a file (> or |) */
	setvbuf(stdout, NULL, _IOLBF, 256);

	/* KERNEL /C command: run one command line (as COMMAND.COM /C) and return its ERRORLEVEL;
	 * how programs such as the file manager run internal commands */
	if (argc >= 2 && !strcasecmp(argv[1], "/C")) {
		char line[LINE];
		int n = 0;
		line[0] = 0;
		/* one argument: the line as it is (KERNEL /C "DIR /W"); more: joined again */
		if (argc == 3)
			n = snprintf(line, LINE, "%s", argv[2]);
		else for (int i = 2; i < argc && n < LINE - 4; i++) {
			const int q = strchr(argv[i], ' ') != NULL;
			n += snprintf(line + n, LINE - n, q ? "%s\"%s\"" : "%s%s", n ? " " : "", argv[i]);
		}
		if (n >= LINE)
			n = LINE - 1;
		if (n > 0) {
			char exp[LINE * 2];
			expand(line, exp, sizeof(exp), 0, NULL, 1);
			execute(exp);
			fflush(stdout);
		}
		return s_errorlevel;
	}
	p4dos_sysinfo_t si = { .size = sizeof(si) };
	API->sysinfo(&si);

	attr(P4DOS_ATTR(P4DOS_LIGHTCYAN, P4DOS_BLACK));
	printf("P4-DOS %s", OS_VERSION);
	attr(P4DOS_ATTR(P4DOS_LIGHTGRAY, P4DOS_BLACK));
	printf("  -  type HELP for the list of commands\n\n");

	/* CONFIG.SYS and AUTOEXEC.BAT on the boot drive */
	const char drv = si.boot_drive ? si.boot_drive : 'C';
	const char *mode = API->env_get("P4BOOT");
	const int clean = mode && !strcasecmp(mode, "CLEAN");
	s_step = mode && !strcasecmp(mode, "STEP");
	if (clean)
		printf("P4-DOS is bypassing your CONFIG.SYS and AUTOEXEC.BAT files.\n\n");
	else if (s_step)
		printf("P4-DOS will prompt you to confirm each CONFIG.SYS command.\n\n");
	char path[32];
	p4dos_stat_t st = { .size = sizeof(st) };
	snprintf(path, sizeof(path), "%c:\\CONFIG.SYS", drv);
	if (!clean && API->f_stat(path, &st) == 0)
		run_config(path);
	snprintf(path, sizeof(path), "%c:\\AUTOEXEC.BAT", drv);
	if (!clean && API->f_stat(path, &st) == 0 && (!s_step || ask_yn("Process AUTOEXEC.BAT"))) {
		char *av[] = { path, NULL };
		run_batch(path, 1, av);
		s_echo = 1;
	}
	s_step = 0;

	/* SHELL= in CONFIG.SYS: that program instead of the built-in prompt */
	if (s_shell[0]) {
		char *av[MAX_ARGS];
		int ac = split_args(s_shell, av);
		if (ac > 0) {
			run_external(ac, av);
			printf("\nThe shell has ended; back to the P4-DOS prompt.\n");
		}
	}

	char line[LINE];
	while (!s_exit) {
		show_prompt();
		int n = API->con_readline(line, sizeof(line));
		if (n <= 0)
			continue;
		char exp[LINE * 2];
		expand(line, exp, sizeof(exp), 0, NULL, 1);
		execute(exp);
		printf("\n");
	}
	return 0;
}
