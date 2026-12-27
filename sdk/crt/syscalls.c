/*
 * newlib's system layer on the P4-DOS API: stdio, files, time, exit, and the C heap
 * (malloc and friends go to the BIOS, which frees what a program leaves behind).
 */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/times.h>
#include <reent.h>
#include "p4dos.h"

#undef errno
extern int errno;

#define API p4dos_api

static int ret(int r)
{
	if (r < 0) {
		errno = -r;
		return -1;
	}
	return r;
}

int _read(int fd, void *buf, size_t n) { return ret(API->f_read(fd, buf, n)); }
int _write(int fd, const void *buf, size_t n) { return ret(API->f_write(fd, buf, n)); }
int _open(const char *path, int flags, int mode) { (void)mode; return ret(API->f_open(path, flags)); }
int _close(int fd) { return ret(API->f_close(fd)); }
off_t _lseek(int fd, off_t off, int whence) { return ret(API->f_lseek(fd, off, whence)); }
int _unlink(const char *path) { return ret(API->f_unlink(path)); }
int _rename(const char *a, const char *b) { return ret(API->f_rename(a, b)); }
int rename(const char *a, const char *b) { return ret(API->f_rename(a, b)); }
int _link(const char *a, const char *b) { (void)a; (void)b; errno = ENOSYS; return -1; }
int mkdir(const char *path, mode_t mode) { (void)mode; return ret(API->f_mkdir(path)); }
int rmdir(const char *path) { return ret(API->f_rmdir(path)); }
int chdir(const char *path) { return ret(API->dir_set(path)); }
char *getcwd(char *buf, size_t size)
{
	if (ret(API->dir_get(0, buf, size)) < 0)
		return NULL;
	return buf;
}

static void to_stat(const p4dos_stat_t *s, struct stat *st)
{
	memset(st, 0, sizeof(*st));
	st->st_mode = (s->attr & P4DOS_ATTR_DIR) ? (S_IFDIR | 0777) : (S_IFREG | ((s->attr & P4DOS_ATTR_RDONLY) ? 0555 : 0777));
	st->st_size = (off_t)s->file_size;
	st->st_mtime = (time_t)s->mtime;
	st->st_atime = st->st_ctime = st->st_mtime;
	st->st_nlink = 1;
	st->st_blksize = 512;
}

/* a standard channel is a terminal unless the shell redirected it to a file (API 4) */
int _isatty(int fd)
{
	if (fd < 0 || fd > 2)
		return 0;
	if (API->version < 4)
		return 1;
	int t = API->f_redirect(fd, P4DOS_STD_QUERY);
	return t == P4DOS_STD_CON;
}

int _fstat(int fd, struct stat *st)
{
	if (fd >= 0 && fd < 3 && _isatty(fd)) {
		memset(st, 0, sizeof(*st));
		st->st_mode = S_IFCHR;
		return 0;
	}
	p4dos_stat_t s = { .size = sizeof(s) };
	int r = ret(API->f_fstat(fd, &s));
	if (r == 0)
		to_stat(&s, st);
	return r;
}

int _stat(const char *path, struct stat *st)
{
	p4dos_stat_t s = { .size = sizeof(s) };
	int r = ret(API->f_stat(path, &s));
	if (r == 0)
		to_stat(&s, st);
	return r;
}


/* fdopen() asks for the mode; files have no descriptor flags */
int _fcntl(int fd, int cmd, int arg)
{
	(void)arg;
	if (fd < 0)
		return ret(-EBADF);
	switch (cmd) {
	case F_GETFL: return O_RDWR;
	case F_SETFL: case F_GETFD: case F_SETFD: return 0;
	default: errno = ENOSYS; return -1;
	}
}

int _getpid(void) { return 1; }
int _kill(int pid, int sig) { (void)pid; (void)sig; errno = ENOSYS; return -1; }

__attribute__((noreturn)) void _exit(int code)
{
	API->exit(code);
}

/* days from 1970-01-01 (proleptic Gregorian) */
static int64_t days_from_civil(int y, unsigned m, unsigned d)
{
	y -= m <= 2;
	const int era = (y >= 0 ? y : y - 399) / 400;
	const unsigned yoe = (unsigned)(y - era * 400);
	const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

int _gettimeofday(struct timeval *tv, void *tz)
{
	(void)tz;
	p4dos_time_t t = { .size = sizeof(t) };
	API->time_get(&t);
	if (tv) {
		tv->tv_sec = (time_t)(days_from_civil(t.year, t.month, t.day) * 86400 + t.hour * 3600 + t.minute * 60 + t.second);
		tv->tv_usec = (suseconds_t)(API->time_us() % 1000000);
	}
	return 0;
}

clock_t _times(struct tms *buf)
{
	const clock_t c = (clock_t)(API->time_us() / (1000000 / CLOCKS_PER_SEC));
	if (buf) {
		buf->tms_utime = c;
		buf->tms_stime = buf->tms_cutime = buf->tms_cstime = 0;
	}
	return c;
}

void *_sbrk(ptrdiff_t incr)
{
	(void)incr;
	errno = ENOMEM;
	return (void *)-1;
}

/* ---- heap: every symbol of newlib's malloc object, so it is never linked ---- */

void *malloc(size_t n) { return API->mem_alloc(n ? n : 1); }
void free(void *p) { API->mem_free(p); }
void *realloc(void *p, size_t n) { return API->mem_realloc(p, n); }
void *calloc(size_t a, size_t b)
{
	const size_t n = a * b;
	if (b && n / b != a)
		return NULL;
	void *p = malloc(n);
	if (p)
		memset(p, 0, n);
	return p;
}
void *memalign(size_t align, size_t n)
{
	/* the BIOS heap aligns to 16 bytes; larger alignments are not supported in API v1 */
	if (align <= 16)
		return malloc(n);
	errno = EINVAL;
	return NULL;
}
void *aligned_alloc(size_t align, size_t n) { return memalign(align, n); }
int posix_memalign(void **out, size_t align, size_t n)
{
	void *p = memalign(align, n);
	if (!p)
		return ENOMEM;
	*out = p;
	return 0;
}

void *_malloc_r(struct _reent *r, size_t n) { (void)r; return malloc(n); }
void _free_r(struct _reent *r, void *p) { (void)r; free(p); }
void *_realloc_r(struct _reent *r, void *p, size_t n) { (void)r; return realloc(p, n); }
void *_calloc_r(struct _reent *r, size_t a, size_t b) { (void)r; return calloc(a, b); }
void *_memalign_r(struct _reent *r, size_t align, size_t n) { (void)r; return memalign(align, n); }

/* newlib is built with dynamic reentrancy: one program, one thread, one reent */
extern struct _reent *_impure_ptr;
struct _reent *__getreent(void) { return _impure_ptr; }
