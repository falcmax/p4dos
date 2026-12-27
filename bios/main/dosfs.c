/*
 * DOS file services: drive letters and per-drive current directories, path parsing
 * ("C:\A\B", "\X", "..\Y", '/' accepted), file and directory handles on FatFs, owned by
 * the process that opened them and closed automatically when it exits.
 */
#include <string.h>
#include <ctype.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_heap_caps.h"
#include "ff.h"
#include "bios.h"

#define MAX_FD    64
#define MAX_DIR   16
#define PATH_MAX_ 260

typedef struct {
	bool used;
	void *owner;
	FIL *fil;
	uint8_t letter;
} fd_t;

typedef struct {
	bool used;
	void *owner;
	FF_DIR dir;
	uint8_t letter;
} dh_t;

static fd_t s_fd[MAX_FD];
static dh_t *s_dh[MAX_DIR];
static SemaphoreHandle_t s_lock;
static int s_drive = 'C';
static char s_cwd[2][PATH_MAX_];   /* C:, D: without the drive, "" = root, else "\A\B" */

/* stdin line buffer */
static char s_line[130];
static int s_line_len, s_line_pos;

void dosfs_init(void)
{
	s_lock = xSemaphoreCreateMutex();
	s_cwd[0][0] = s_cwd[1][0] = 0;
}

int dosfs_errno(int fr)
{
	switch (fr) {
	case FR_OK: return 0;
	case FR_NO_FILE: case FR_NO_PATH: return -P4DOS_ENOENT;
	case FR_INVALID_NAME: return -P4DOS_EINVAL;
	case FR_DENIED: return -P4DOS_EACCES;
	case FR_EXIST: return -P4DOS_EEXIST;
	case FR_INVALID_OBJECT: return -P4DOS_EBADF;
	case FR_WRITE_PROTECTED: return -P4DOS_EROFS;
	case FR_INVALID_DRIVE: case FR_NOT_READY: case FR_NOT_ENABLED: case FR_NO_FILESYSTEM:
		return -P4DOS_ENODEV;
	case FR_TIMEOUT: case FR_LOCKED: return -P4DOS_EBUSY;
	case FR_NOT_ENOUGH_CORE: return -P4DOS_ENOMEM;
	case FR_TOO_MANY_OPEN_FILES: return -P4DOS_EMFILE;
	case FR_INVALID_PARAMETER: return -P4DOS_EINVAL;
	default: return -P4DOS_EIO;
	}
}

const char *dosfs_strerror(int err)
{
	if (err < 0)
		err = -err;
	switch (err) {
	case 0: return "No error";
	case P4DOS_ENOENT: return "File not found";
	case P4DOS_E2BIG: return "Argument list too long";
	case P4DOS_EIO: return "General failure reading or writing drive";
	case P4DOS_ENOEXEC: return "Not a P4-DOS program";
	case P4DOS_EBADF: return "Invalid handle";
	case P4DOS_ENOMEM: return "Insufficient memory";
	case P4DOS_EACCES: return "Access denied";
	case P4DOS_EBUSY: return "Resource busy";
	case P4DOS_EEXIST: return "File exists";
	case P4DOS_EXDEV: return "Not same device";
	case P4DOS_ENODEV: return "Drive not ready";
	case P4DOS_ENOTDIR: return "Invalid directory";
	case P4DOS_EISDIR: return "Is a directory";
	case P4DOS_EINVAL: return "Invalid parameter";
	case P4DOS_EMFILE: return "Too many open files";
	case P4DOS_ENOSPC: return "Insufficient disk space";
	case P4DOS_ESPIPE: return "Illegal seek";
	case P4DOS_EROFS: return "Write protect error";
	case P4DOS_ENOSYS: return "Function not supported";
	case P4DOS_ENOTEMPTY: return "Directory not empty";
	case P4DOS_ENAMETOOLONG: return "Path too long";
	case P4DOS_EINTR: return "Interrupted";
	case P4DOS_EADDRINUSE: return "Address in use";
	case P4DOS_ENETDOWN: return "Network not available";
	case P4DOS_ECONNRESET: return "Connection reset";
	case P4DOS_ENOTCONN: return "Not connected";
	case P4DOS_ETIMEDOUT: return "Timed out";
	case P4DOS_ECONNREFUSED: return "Connection refused";
	case P4DOS_EHOSTUNREACH: return "Host unreachable";
	case P4DOS_ENOHOST: return "Host not found";
	default: return "Unknown error";
	}
}

/* ---------------- paths ---------------- */

int dosfs_full(const char *in, char *out, uint32_t max)
{
	if (!in || !out || max < 4)
		return -P4DOS_EINVAL;
	int drive = s_drive;
	const char *p = in;
	while (*p == ' ')
		p++;
	if (isalpha((unsigned char)p[0]) && p[1] == ':') {
		drive = toupper((unsigned char)p[0]);
		p += 2;
	}
	if (drive != 'C' && drive != 'D')
		return -P4DOS_ENODEV;

	char buf[PATH_MAX_];
	int len = 0;
	if (*p != '\\' && *p != '/') {
		len = strlen(s_cwd[drive - 'C']);
		memcpy(buf, s_cwd[drive - 'C'], len);
	}
	buf[len] = 0;

	while (*p) {
		while (*p == '\\' || *p == '/')
			p++;
		if (!*p)
			break;
		const char *e = p;
		while (*e && *e != '\\' && *e != '/')
			e++;
		const int n = e - p;
		if (n == 1 && p[0] == '.') {
			/* nothing */
		} else if (n == 2 && p[0] == '.' && p[1] == '.') {
			while (len > 0 && buf[len - 1] != '\\')
				len--;
			if (len > 0)
				len--;   /* the backslash */
			buf[len] = 0;
		} else {
			if (len + 1 + n >= PATH_MAX_)
				return -P4DOS_ENAMETOOLONG;
			buf[len++] = '\\';
			memcpy(buf + len, p, n);
			len += n;
			buf[len] = 0;
		}
		p = e;
	}
	/* trailing spaces/dots are not valid FAT names */
	if ((uint32_t)len + 4 > max)
		return -P4DOS_ENAMETOOLONG;
	out[0] = (char)drive;
	out[1] = ':';
	if (len == 0) {
		out[2] = '\\';
		out[3] = 0;
	} else {
		memcpy(out + 2, buf, len + 1);
	}
	return 0;
}

int dosfs_fatpath(const char *path, char *out, uint32_t max)
{
	char full[PATH_MAX_ + 4];
	int r = dosfs_full(path, full, sizeof(full));
	if (r < 0)
		return r;
	const int pdrv = disk_fat_drive(full[0]);
	if (pdrv < 0)
		return -P4DOS_ENODEV;
	const size_t n = strlen(full + 2);
	if (n + 3 > max)
		return -P4DOS_ENAMETOOLONG;
	out[0] = (char)('0' + pdrv);
	out[1] = ':';
	for (size_t i = 0; i <= n; i++)
		out[2 + i] = full[2 + i] == '\\' ? '/' : full[2 + i];
	return 0;
}

static bool is_root(const char *fatpath)
{
	return fatpath[2] == '/' && fatpath[3] == 0;
}

/* FAT date and time to the API's "seconds since 1970, local time": the fields as they are,
 * no time zone applied (mktime would apply the BIOS TZ and programs would show UTC) */
static int64_t fat_time(WORD fdate, WORD ftime)
{
	int y = ((fdate >> 9) & 0x7F) + 1980, m = (fdate >> 5) & 0x0F, d = fdate & 0x1F;
	if (m < 1 || m > 12 || d < 1)
		return 0;
	/* days from 1970-01-01 (H. Hinnant's days_from_civil) */
	y -= m <= 2;
	const int era = y / 400, yoe = y - era * 400;
	const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	const int64_t days = (int64_t)era * 146097 + doe - 719468;
	return days * 86400 + ((ftime >> 11) & 0x1F) * 3600 + ((ftime >> 5) & 0x3F) * 60 + (ftime & 0x1F) * 2;
}

/* ---------------- files ---------------- */

static void *owner(void)
{
	return proc_current();
}

static fd_t *get_fd(int fd)
{
	if (fd < 3 || fd >= MAX_FD || !s_fd[fd].used)
		return NULL;
	return &s_fd[fd];
}

/* a standard handle (0-2) as the program has it: a file fd, P4DOS_STD_CON or P4DOS_STD_NUL */
static int std_target(int fd)
{
	return fd >= 0 && fd < 3 ? proc_std(fd) : fd;
}

int api_redirect(int std, int fd)
{
	if (std < 0 || std > 2)
		return -P4DOS_EINVAL;
	if (fd == P4DOS_STD_QUERY)
		return proc_std(std);
	if (fd != P4DOS_STD_CON && fd != P4DOS_STD_NUL && !get_fd(fd))
		return -P4DOS_EBADF;
	return proc_set_std(std, fd);
}

int api_open(const char *path, int flags)
{
	char fp[PATH_MAX_ + 4];
	int r = dosfs_fatpath(path, fp, sizeof(fp));
	if (r < 0)
		return r;
	BYTE mode = 0;
	switch (flags & 3) {
	case P4DOS_O_RDONLY: mode = FA_READ; break;
	case P4DOS_O_WRONLY: mode = FA_WRITE; break;
	default: mode = FA_READ | FA_WRITE; break;
	}
	if (flags & P4DOS_O_CREAT) {
		if (flags & P4DOS_O_EXCL)
			mode |= FA_CREATE_NEW;
		else if (flags & P4DOS_O_TRUNC)
			mode |= FA_CREATE_ALWAYS;
		else
			mode |= FA_OPEN_ALWAYS;
	} else if (flags & P4DOS_O_TRUNC) {
		mode |= FA_CREATE_ALWAYS;   /* truncating an existing file */
		FILINFO fi;
		if (f_stat(fp, &fi) != FR_OK)
			return -P4DOS_ENOENT;
	}
	if ((flags & P4DOS_O_APPEND) && (mode & FA_WRITE))
		mode = (mode & ~FA_OPEN_ALWAYS) | FA_OPEN_APPEND;

	FIL *fil = heap_caps_calloc(1, sizeof(FIL), MALLOC_CAP_SPIRAM);
	if (!fil)
		return -P4DOS_ENOMEM;
	FRESULT fr = f_open(fil, fp, mode);
	if (fr != FR_OK) {
		heap_caps_free(fil);
		return dosfs_errno(fr);
	}
	xSemaphoreTake(s_lock, portMAX_DELAY);
	int fd = -1;
	for (int i = 3; i < MAX_FD; i++)
		if (!s_fd[i].used) {
			fd = i;
			s_fd[i] = (fd_t){ .used = true, .owner = owner(), .fil = fil, .letter = (uint8_t)toupper((unsigned char)fp[0]) };
			break;
		}
	xSemaphoreGive(s_lock);
	if (fd < 0) {
		f_close(fil);
		heap_caps_free(fil);
		return -P4DOS_EMFILE;
	}
	return fd;
}

int api_close(int fd)
{
	if (fd >= 0 && fd < 3)
		return 0;
	xSemaphoreTake(s_lock, portMAX_DELAY);
	fd_t *f = get_fd(fd);
	FIL *fil = f ? f->fil : NULL;
	if (f)
		f->used = false;
	xSemaphoreGive(s_lock);
	if (!fil)
		return -P4DOS_EBADF;
	FRESULT fr = f_close(fil);
	heap_caps_free(fil);
	return fr == FR_OK || fr == FR_INVALID_OBJECT ? 0 : dosfs_errno(fr);
}

int32_t api_read(int fd, void *buf, uint32_t n)
{
	fd = std_target(fd);
	if (fd == P4DOS_STD_NUL)
		return 0;
	if (fd == P4DOS_STD_CON) {
		/* cooked console input, a line at a time */
		if (s_line_pos >= s_line_len) {
			int l = con_readline(s_line, sizeof(s_line) - 1);
			if (l < 0)
				l = 0;
			s_line[l++] = '\n';
			s_line_len = l;
			s_line_pos = 0;
		}
		uint32_t k = s_line_len - s_line_pos;
		if (k > n)
			k = n;
		memcpy(buf, s_line + s_line_pos, k);
		s_line_pos += k;
		return k;
	}
	fd_t *f = get_fd(fd);
	if (!f)
		return -P4DOS_EBADF;
	UINT got = 0;
	FRESULT fr = f_read(f->fil, buf, n, &got);
	return fr == FR_OK ? (int32_t)got : dosfs_errno(fr);
}

int32_t api_write(int fd, const void *buf, uint32_t n)
{
	fd = std_target(fd);
	if (fd == P4DOS_STD_NUL)
		return n;
	if (fd == P4DOS_STD_CON) {
		con_write(buf, n);
		return n;
	}
	fd_t *f = get_fd(fd);
	if (!f)
		return -P4DOS_EBADF;
	UINT put = 0;
	FRESULT fr = f_write(f->fil, buf, n, &put);
	if (fr != FR_OK)
		return dosfs_errno(fr);
	if (put < n && n)
		return put ? (int32_t)put : -P4DOS_ENOSPC;
	return put;
}

int32_t api_lseek(int fd, int32_t off, int whence)
{
	fd = std_target(fd);
	if (fd < 3)
		return -P4DOS_ESPIPE;
	fd_t *f = get_fd(fd);
	if (!f)
		return -P4DOS_EBADF;
	int64_t pos;
	switch (whence) {
	case P4DOS_SEEK_SET: pos = off; break;
	case P4DOS_SEEK_CUR: pos = (int64_t)f_tell(f->fil) + off; break;
	case P4DOS_SEEK_END: pos = (int64_t)f_size(f->fil) + off; break;
	default: return -P4DOS_EINVAL;
	}
	if (pos < 0 || pos > 0x7FFFFFFF)
		return -P4DOS_EINVAL;
	FRESULT fr = f_lseek(f->fil, (FSIZE_t)pos);
	return fr == FR_OK ? (int32_t)pos : dosfs_errno(fr);
}

int api_fsync(int fd)
{
	fd_t *f = get_fd(fd);
	if (!f)
		return fd >= 0 && fd < 3 ? 0 : -P4DOS_EBADF;
	return dosfs_errno(f_sync(f->fil));
}

int api_stat(const char *path, p4dos_stat_t *st)
{
	if (!st || st->size < sizeof(p4dos_stat_t))
		return -P4DOS_EINVAL;
	char fp[PATH_MAX_ + 4];
	int r = dosfs_fatpath(path, fp, sizeof(fp));
	if (r < 0)
		return r;
	memset(((uint8_t *)st) + 4, 0, sizeof(*st) - 4);
	if (is_root(fp)) {
		st->attr = P4DOS_ATTR_DIR;
		return 0;
	}
	FILINFO fi;
	FRESULT fr = f_stat(fp, &fi);
	if (fr != FR_OK)
		return dosfs_errno(fr);
	st->attr = fi.fattrib;
	st->file_size = fi.fsize;
	st->mtime = fat_time(fi.fdate, fi.ftime);
	return 0;
}

int api_chmod(const char *path, uint32_t attr, uint32_t mask)
{
	char fp[PATH_MAX_ + 4];
	int r = dosfs_fatpath(path, fp, sizeof(fp));
	if (r < 0)
		return r;
	if (is_root(fp))
		return -P4DOS_EACCES;
	mask &= AM_RDO | AM_HID | AM_SYS | AM_ARC;
	return dosfs_errno(f_chmod(fp, (BYTE)(attr & mask), (BYTE)mask));
}

int api_utime(const char *path, int64_t mtime)
{
	char fp[PATH_MAX_ + 4];
	int r = dosfs_fatpath(path, fp, sizeof(fp));
	if (r < 0)
		return r;
	if (is_root(fp))
		return -P4DOS_EACCES;
	/* seconds since 1970 to the FAT fields (H. Hinnant's civil_from_days) */
	int64_t days = mtime / 86400, sec = mtime % 86400;
	if (sec < 0) {
		sec += 86400;
		days--;
	}
	days += 719468;
	const int64_t era = (days >= 0 ? days : days - 146096) / 146097;
	const int doe = (int)(days - era * 146097);
	const int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const int mp = (5 * doy + 2) / 153;
	const int d = doy - (153 * mp + 2) / 5 + 1;
	const int m = mp < 10 ? mp + 3 : mp - 9;
	const int y = (int)(yoe + era * 400) + (m <= 2);
	if (y < 1980 || y > 2107)
		return -P4DOS_EINVAL;
	FILINFO fi = { 0 };
	fi.fdate = (WORD)(((y - 1980) << 9) | (m << 5) | d);
	fi.ftime = (WORD)(((sec / 3600) << 11) | (((sec / 60) % 60) << 5) | ((sec % 60) / 2));
	return dosfs_errno(f_utime(fp, &fi));
}

int api_fstat(int fd, p4dos_stat_t *st)
{
	if (!st || st->size < sizeof(p4dos_stat_t))
		return -P4DOS_EINVAL;
	memset(((uint8_t *)st) + 4, 0, sizeof(*st) - 4);
	fd = std_target(fd);
	if (fd < 3) {
		st->attr = P4DOS_ATTR_DEVICE;   /* the console or NUL */
		return 0;
	}
	fd_t *f = get_fd(fd);
	if (!f)
		return -P4DOS_EBADF;
	st->attr = P4DOS_ATTR_ARCHIVE;
	st->file_size = f_size(f->fil);
	return 0;
}

int api_unlink(const char *path)
{
	char fp[PATH_MAX_ + 4];
	int r = dosfs_fatpath(path, fp, sizeof(fp));
	if (r < 0)
		return r;
	FILINFO fi;
	FRESULT fr = f_stat(fp, &fi);
	if (fr != FR_OK)
		return dosfs_errno(fr);
	if (fi.fattrib & AM_DIR)
		return -P4DOS_EISDIR;
	return dosfs_errno(f_unlink(fp));
}

int api_rename(const char *from, const char *to)
{
	char a[PATH_MAX_ + 4], b[PATH_MAX_ + 4];
	int r = dosfs_fatpath(from, a, sizeof(a));
	if (r < 0)
		return r;
	r = dosfs_fatpath(to, b, sizeof(b));
	if (r < 0)
		return r;
	if (a[0] != b[0])
		return -P4DOS_EXDEV;
	/* FatFs wants the new name without the drive */
	return dosfs_errno(f_rename(a, b + 2));
}

int api_mkdir(const char *path)
{
	char fp[PATH_MAX_ + 4];
	int r = dosfs_fatpath(path, fp, sizeof(fp));
	if (r < 0)
		return r;
	return dosfs_errno(f_mkdir(fp));
}

int api_rmdir(const char *path)
{
	char fp[PATH_MAX_ + 4];
	int r = dosfs_fatpath(path, fp, sizeof(fp));
	if (r < 0)
		return r;
	if (is_root(fp))
		return -P4DOS_EACCES;
	FILINFO fi;
	FRESULT fr = f_stat(fp, &fi);
	if (fr != FR_OK)
		return dosfs_errno(fr);
	if (!(fi.fattrib & AM_DIR))
		return -P4DOS_ENOTDIR;
	FF_DIR d;
	if (f_opendir(&d, fp) == FR_OK) {
		FILINFO e;
		bool empty = f_readdir(&d, &e) == FR_OK && e.fname[0] == 0;
		f_closedir(&d);
		if (!empty)
			return -P4DOS_ENOTEMPTY;
	}
	/* refuse to remove a current directory */
	char full[PATH_MAX_ + 4];
	dosfs_full(path, full, sizeof(full));
	if (!strcasecmp(full + 2, s_cwd[full[0] - 'C']))
		return -P4DOS_EBUSY;
	return dosfs_errno(f_unlink(fp));
}

/* ---------------- directories ---------------- */

int api_dopen(const char *path)
{
	char fp[PATH_MAX_ + 4];
	int r = dosfs_fatpath(path, fp, sizeof(fp));
	if (r < 0)
		return r;
	dh_t *d = heap_caps_calloc(1, sizeof(dh_t), MALLOC_CAP_SPIRAM);
	if (!d)
		return -P4DOS_ENOMEM;
	FRESULT fr = f_opendir(&d->dir, fp);
	if (fr != FR_OK) {
		heap_caps_free(d);
		return fr == FR_NO_FILE ? -P4DOS_ENOENT : dosfs_errno(fr);
	}
	d->used = true;
	d->owner = owner();
	xSemaphoreTake(s_lock, portMAX_DELAY);
	int h = -1;
	for (int i = 0; i < MAX_DIR; i++)
		if (!s_dh[i]) {
			s_dh[i] = d;
			h = i;
			break;
		}
	xSemaphoreGive(s_lock);
	if (h < 0) {
		f_closedir(&d->dir);
		heap_caps_free(d);
		return -P4DOS_EMFILE;
	}
	return h;
}

int api_dread(int h, p4dos_dirent_t *e)
{
	if (h < 0 || h >= MAX_DIR || !s_dh[h])
		return -P4DOS_EBADF;
	if (!e || e->size < sizeof(p4dos_dirent_t))
		return -P4DOS_EINVAL;
	FILINFO fi;
	FRESULT fr = f_readdir(&s_dh[h]->dir, &fi);
	if (fr != FR_OK)
		return dosfs_errno(fr);
	if (fi.fname[0] == 0)
		return 0;
	e->attr = fi.fattrib;
	e->file_size = fi.fsize;
	e->mtime = fat_time(fi.fdate, fi.ftime);
	strncpy(e->name, fi.fname, sizeof(e->name) - 1);
	e->name[sizeof(e->name) - 1] = 0;
	return 1;
}

int api_dclose(int h)
{
	xSemaphoreTake(s_lock, portMAX_DELAY);
	dh_t *d = (h >= 0 && h < MAX_DIR) ? s_dh[h] : NULL;
	if (d)
		s_dh[h] = NULL;
	xSemaphoreGive(s_lock);
	if (!d)
		return -P4DOS_EBADF;
	f_closedir(&d->dir);
	heap_caps_free(d);
	return 0;
}

void dosfs_close_owned(void *who)
{
	for (int i = 3; i < MAX_FD; i++)
		if (s_fd[i].used && s_fd[i].owner == who)
			api_close(i);
	for (int i = 0; i < MAX_DIR; i++)
		if (s_dh[i] && s_dh[i]->owner == who)
			api_dclose(i);
}

/* ---------------- drives and current directory ---------------- */

int api_drv_get(void)
{
	return s_drive;
}

int api_drv_set(int letter)
{
	letter = toupper(letter);
	if (letter != 'C' && letter != 'D')
		return -P4DOS_ENODEV;
	if (!disk_present(letter))
		return -P4DOS_ENODEV;
	s_drive = letter;
	return 0;
}

int api_dir_get(int letter, char *buf, uint32_t max)
{
	if (letter == 0)
		letter = s_drive;
	letter = toupper(letter);
	if (letter != 'C' && letter != 'D')
		return -P4DOS_ENODEV;
	const char *c = s_cwd[letter - 'C'];
	if (strlen(c) + 4 > max)
		return -P4DOS_ENAMETOOLONG;
	buf[0] = (char)letter;
	buf[1] = ':';
	strcpy(buf + 2, c[0] ? c : "\\");
	return 0;
}

int api_dir_set(const char *path)
{
	char full[PATH_MAX_ + 4], fp[PATH_MAX_ + 4];
	int r = dosfs_full(path, full, sizeof(full));
	if (r < 0)
		return r;
	r = dosfs_fatpath(full, fp, sizeof(fp));
	if (r < 0)
		return r;
	if (!is_root(fp)) {
		FILINFO fi;
		FRESULT fr = f_stat(fp, &fi);
		if (fr != FR_OK)
			return fr == FR_NO_FILE ? -P4DOS_ENOENT : dosfs_errno(fr);
		if (!(fi.fattrib & AM_DIR))
			return -P4DOS_ENOTDIR;
	}
	char *c = s_cwd[full[0] - 'C'];
	if (full[2] == '\\' && full[3] == 0) {
		c[0] = 0;
	} else {
		size_t i = 0;
		for (; full[2 + i]; i++)
			c[i] = (char)toupper((unsigned char)full[2 + i]);
		c[i] = 0;
	}
	return 0;
}

/* ---------------- whole-file read (loader) ---------------- */

int dosfs_read_file(const char *path, uint8_t **data, uint32_t *size)
{
	int fd = api_open(path, P4DOS_O_RDONLY);
	if (fd < 0)
		return fd;
	p4dos_stat_t st = { .size = sizeof(st) };
	api_fstat(fd, &st);
	if (st.file_size > 16 * 1024 * 1024) {
		api_close(fd);
		return -P4DOS_ENOMEM;
	}
	uint8_t *buf = heap_caps_malloc(st.file_size ? st.file_size : 1, MALLOC_CAP_SPIRAM);
	if (!buf) {
		api_close(fd);
		return -P4DOS_ENOMEM;
	}
	int32_t got = api_read(fd, buf, st.file_size);
	api_close(fd);
	if (got < 0 || (uint64_t)got != st.file_size) {
		heap_caps_free(buf);
		return got < 0 ? got : -P4DOS_EIO;
	}
	*data = buf;
	*size = st.file_size;
	return 0;
}
