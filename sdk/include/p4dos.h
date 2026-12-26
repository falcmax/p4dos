/*
 * P4-DOS application interface (API v1).
 *
 * The only header a P4-DOS program needs (besides the C library). The BIOS in flash
 * implements these services and passes a pointer to the table to every program's
 * entry point (the SDK's crt0 keeps it in p4dos_api).
 *
 * ABI RULES (do not break programs):
 *  - the table is append-only: never reorder, remove or change a slot;
 *  - structs crossing the boundary start with uint32_t size and only grow at the end;
 *  - errors are negative errno values (-ENOENT, ...), success is >= 0.
 *
 * Paths: DOS style ("C:\DIR\FILE.TXT", "\DIR", "FILE.TXT", "..\X") or with '/'.
 * Drives: C: = microSD card, D: = USB flash drive. Names are case-insensitive (FAT).
 *
 * Text: the console uses code page 437 (the IBM PC character set, box drawing included).
 */
#ifndef P4DOS_H
#define P4DOS_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define P4DOS_API_MAGIC     0x41443450u   /* "P4DA" */
#define P4DOS_API_VERSION   2   /* 2: net_info, con_mode */

/* ---- ELF note identifying a P4-DOS program (section .note.p4dos) ---- */
#define P4DOS_NOTE_NAME     "P4DOS"
#define P4DOS_NOTE_TYPE     0x50340001u
#define P4DOS_PROG_MAGIC    0x50524F47u   /* "PROG" */

typedef struct {
	uint32_t magic;          /* P4DOS_PROG_MAGIC */
	uint32_t api_version;    /* minimum API version the program needs */
	uint32_t stack_size;     /* bytes, 0 = default (32 KB) */
	uint32_t flags;          /* P4DOS_PROG_* */
} p4dos_prog_note_t;

#define P4DOS_PROG_SYSTEM   0x00000001u   /* the operating system itself (KERNEL.ELF) */

/* ---- console attributes (CGA colours: bits 0-3 foreground, 4-6 background) ---- */
enum {
	P4DOS_BLACK, P4DOS_BLUE, P4DOS_GREEN, P4DOS_CYAN, P4DOS_RED, P4DOS_MAGENTA, P4DOS_BROWN,
	P4DOS_LIGHTGRAY, P4DOS_DARKGRAY, P4DOS_LIGHTBLUE, P4DOS_LIGHTGREEN, P4DOS_LIGHTCYAN,
	P4DOS_LIGHTRED, P4DOS_LIGHTMAGENTA, P4DOS_YELLOW, P4DOS_WHITE
};
#define P4DOS_ATTR(fg, bg)  ((uint8_t)(((bg) << 4) | (fg)))

/* ---- keys returned by con_getkey(): CP437 characters 0x01-0xFF, or 0x100 + PC scan code ---- */
#define P4DOS_KEY_F1        0x13B
#define P4DOS_KEY_F2        0x13C
#define P4DOS_KEY_F3        0x13D
#define P4DOS_KEY_F4        0x13E
#define P4DOS_KEY_F5        0x13F
#define P4DOS_KEY_F6        0x140
#define P4DOS_KEY_F7        0x141
#define P4DOS_KEY_F8        0x142
#define P4DOS_KEY_F9        0x143
#define P4DOS_KEY_F10       0x144
#define P4DOS_KEY_F11       0x185
#define P4DOS_KEY_F12       0x186
#define P4DOS_KEY_HOME      0x147
#define P4DOS_KEY_UP        0x148
#define P4DOS_KEY_PGUP      0x149
#define P4DOS_KEY_LEFT      0x14B
#define P4DOS_KEY_RIGHT     0x14D
#define P4DOS_KEY_END       0x14F
#define P4DOS_KEY_DOWN      0x150
#define P4DOS_KEY_PGDN      0x151
#define P4DOS_KEY_INS       0x152
#define P4DOS_KEY_DEL       0x153
#define P4DOS_KEY_ESC       0x1B
#define P4DOS_KEY_ENTER     0x0D
#define P4DOS_KEY_BACKSPACE 0x08
#define P4DOS_KEY_TAB       0x09

/* ---- error numbers (negated in return values; same values as newlib's errno) ---- */
#define P4DOS_ENOENT        2
#define P4DOS_E2BIG         7
#define P4DOS_EIO           5
#define P4DOS_ENOEXEC       8
#define P4DOS_EBADF         9
#define P4DOS_ENOMEM        12
#define P4DOS_EACCES        13
#define P4DOS_EBUSY         16
#define P4DOS_EEXIST        17
#define P4DOS_EXDEV         18
#define P4DOS_ENODEV        19
#define P4DOS_ENOTDIR       20
#define P4DOS_EISDIR        21
#define P4DOS_EINVAL        22
#define P4DOS_EMFILE        24
#define P4DOS_ENOSPC        28
#define P4DOS_ESPIPE        29
#define P4DOS_EROFS         30
#define P4DOS_ENOSYS        88
#define P4DOS_ENOTEMPTY     90
#define P4DOS_ENAMETOOLONG  91

/* ---- open() flags (same values as newlib's) ---- */
#define P4DOS_O_RDONLY      0x0000
#define P4DOS_O_WRONLY      0x0001
#define P4DOS_O_RDWR        0x0002
#define P4DOS_O_APPEND      0x0008
#define P4DOS_O_CREAT       0x0200
#define P4DOS_O_TRUNC       0x0400
#define P4DOS_O_EXCL        0x0800

#define P4DOS_SEEK_SET      0
#define P4DOS_SEEK_CUR      1
#define P4DOS_SEEK_END      2

/* file attributes (FAT) */
#define P4DOS_ATTR_RDONLY   0x01
#define P4DOS_ATTR_HIDDEN   0x02
#define P4DOS_ATTR_SYSTEM   0x04
#define P4DOS_ATTR_DIR      0x10
#define P4DOS_ATTR_ARCHIVE  0x20

typedef struct {
	uint32_t size;           /* sizeof(p4dos_stat_t) */
	uint32_t attr;           /* P4DOS_ATTR_* */
	uint64_t file_size;
	int64_t mtime;           /* seconds since 1970 (local time) */
} p4dos_stat_t;

typedef struct {
	uint32_t size;           /* sizeof(p4dos_dirent_t) */
	uint32_t attr;
	uint64_t file_size;
	int64_t mtime;
	char name[256];
} p4dos_dirent_t;

typedef struct {
	uint32_t size;           /* sizeof(p4dos_drive_info_t) */
	uint32_t present;        /* medium inserted and mounted */
	uint64_t total_bytes;
	uint64_t free_bytes;
	char label[16];
	char fs_type[8];         /* "FAT12", "FAT16", "FAT32" */
} p4dos_drive_info_t;

typedef struct {
	uint32_t size;           /* sizeof(p4dos_mem_info_t) */
	uint32_t internal_free;
	uint32_t internal_total;
	uint32_t psram_free;
	uint32_t psram_total;
	uint32_t psram_largest;
} p4dos_mem_info_t;

typedef struct {
	uint32_t size;           /* sizeof(p4dos_sysinfo_t) */
	uint32_t api_version;
	char bios_version[16];
	char board[32];
	uint32_t cpu_mhz;
	uint32_t cores;
	uint32_t chip_revision;  /* e.g. 103 = v1.3 */
	char boot_drive;         /* 'C' or 'D' */
	char reserved[3];
} p4dos_sysinfo_t;

typedef struct {
	uint32_t size;           /* sizeof(p4dos_time_t) */
	uint16_t year;
	uint8_t month, day, hour, minute, second, weekday;   /* weekday 0 = Sunday */
} p4dos_time_t;

/* network state (net_info, API 2) */
#define P4DOS_NET_ENABLED   0x01     /* Ethernet on in the BIOS SETUP */
#define P4DOS_NET_LINK      0x02     /* cable connected */
#define P4DOS_NET_IP        0x04     /* address from DHCP */
#define P4DOS_NET_SSH       0x08     /* SSH/SFTP/SCP server running */
#define P4DOS_NET_TIME      0x10     /* clock set from an internet time server (NTP) */
typedef struct {
	uint32_t size;           /* sizeof(p4dos_net_info_t) */
	uint32_t flags;          /* P4DOS_NET_* */
	uint32_t speed_mbps;     /* 10 or 100, 0 without link */
	char ip[16], netmask[16], gateway[16];
	char mac[18];            /* "aa:bb:cc:dd:ee:ff" */
	uint32_t ssh_sessions;   /* SSH sessions ended since boot */
} p4dos_net_info_t;

typedef struct p4dos_api {
	uint32_t magic;          /* P4DOS_API_MAGIC */
	uint32_t version;        /* P4DOS_API_VERSION */
	uint32_t size;           /* sizeof(p4dos_api_t) as built into the BIOS */
	uint32_t reserved;

	/* ---- console ---- */
	void (*con_write)(const char *s, uint32_t len);     /* handles \n \r \b \t \a */
	int (*con_getkey)(void);                            /* blocking; see P4DOS_KEY_* */
	int (*con_kbhit)(void);                             /* 1 if a key is waiting */
	void (*con_clear)(void);
	void (*con_gotoxy)(int x, int y);                   /* 0-based */
	void (*con_getxy)(int *x, int *y);
	void (*con_setattr)(uint8_t attr);
	uint8_t (*con_getattr)(void);
	void (*con_size)(int *cols, int *rows);
	void (*con_cursor)(int visible);
	int (*con_readline)(char *buf, int max);            /* line editor; returns length, -1 on Ctrl-C */

	/* ---- files (fd 0/1/2 = console) ---- */
	int (*f_open)(const char *path, int flags);
	int (*f_close)(int fd);
	int32_t (*f_read)(int fd, void *buf, uint32_t n);
	int32_t (*f_write)(int fd, const void *buf, uint32_t n);
	int32_t (*f_lseek)(int fd, int32_t offset, int whence);
	int (*f_stat)(const char *path, p4dos_stat_t *st);
	int (*f_fstat)(int fd, p4dos_stat_t *st);
	int (*f_unlink)(const char *path);
	int (*f_rename)(const char *from, const char *to);
	int (*f_mkdir)(const char *path);
	int (*f_rmdir)(const char *path);
	int (*f_sync)(int fd);

	/* ---- directories ---- */
	int (*d_open)(const char *path);                    /* returns a handle >= 0 */
	int (*d_read)(int dh, p4dos_dirent_t *e);           /* 1 = entry, 0 = end */
	int (*d_close)(int dh);

	/* ---- drives and current directory ---- */
	int (*drv_get)(void);                               /* current drive letter */
	int (*drv_set)(int letter);
	int (*drv_info)(int letter, p4dos_drive_info_t *info);
	int (*dir_get)(int letter, char *buf, uint32_t max);  /* "C:\DIR" ; letter 0 = current */
	int (*dir_set)(const char *path);
	int (*path_full)(const char *path, char *buf, uint32_t max);  /* canonical "C:\A\B.TXT" */

	/* ---- memory (PSRAM, freed automatically when the program exits) ---- */
	void *(*mem_alloc)(uint32_t size);
	void (*mem_free)(void *p);
	void *(*mem_realloc)(void *p, uint32_t size);
	int (*mem_info)(p4dos_mem_info_t *info);

	/* ---- time ---- */
	uint32_t (*time_ms)(void);                          /* since boot */
	uint64_t (*time_us)(void);
	void (*delay_ms)(uint32_t ms);
	int (*time_get)(p4dos_time_t *t);                   /* local date and time */
	int (*time_set)(const p4dos_time_t *t);

	/* ---- programs ---- */
	int (*exec)(const char *path, int argc, char **argv);   /* run a .ELF, returns its exit code */
	void (*exit)(int code) __attribute__((noreturn));
	const char *(*env_get)(const char *name);
	int (*env_set)(const char *name, const char *value);    /* value NULL = remove */
	int (*env_list)(int index, char *buf, uint32_t max);    /* "NAME=value"; 0 past the end */
	void (*reboot)(void) __attribute__((noreturn));
	int (*sysinfo)(p4dos_sysinfo_t *info);
	const char *(*strerror)(int err);                   /* err > 0 */

	/* ---- keyboard ---- */
	int (*kbd_layout)(const char *name);                /* "IT" or "US" */
	const char *(*kbd_layout_name)(void);

	/* ---- network (API 2) ---- */
	int (*net_info)(p4dos_net_info_t *info);

	/* ---- console text mode (API 2) ---- */
	/* mode P4DOS_MODE_*: set it (the screen is cleared); -1: only ask. Returns the mode now
	 * in use, or -1 if mode is not valid. con_size gives the columns and rows. */
	int (*con_mode)(int mode);
} p4dos_api_t;

#define P4DOS_MODE_80x25    0   /* 16x28 cells: the 8x16 font drawn large */
#define P4DOS_MODE_160x45   1   /* the 8x16 font */
#define P4DOS_MODE_160x60   2   /* an 8x12 font */
#define P4DOS_MODE_160x80   3   /* an 8x8 font, cells 8x9 */

/* Set by the SDK's crt0 before main() runs. */
extern const p4dos_api_t *p4dos_api;

/* Entry point the loader calls (the SDK's crt0 provides it). */
typedef int (*p4dos_entry_t)(const p4dos_api_t *api, int argc, char **argv);

/* Declares the program's note: P4DOS_PROGRAM(stack_bytes, flags) once in a source file.
 * The SDK's crt0 has a default one (32 KB stack), so it is only needed to change it. */
#define P4DOS_PROGRAM(stack, flags_) \
	__attribute__((section(".note.p4dos"), used, aligned(4))) \
	const struct { uint32_t namesz, descsz, type; char name[8]; p4dos_prog_note_t desc; } \
	p4dos_program_note = { 6, sizeof(p4dos_prog_note_t), P4DOS_NOTE_TYPE, P4DOS_NOTE_NAME, \
	                       { P4DOS_PROG_MAGIC, P4DOS_API_VERSION, (stack), (flags_) } }

#ifdef __cplusplus
}
#endif

#endif /* P4DOS_H */
