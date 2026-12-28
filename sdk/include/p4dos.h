/*
 * P4-DOS application interface (API v4).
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
#define P4DOS_API_VERSION   12  /* 2: net_info, con_mode; 3: graphics, images, sound; 4: f_redirect;
                                 * 5: f_chmod, f_utime; 6: con_key_mods; 7: mouse; 8: sockets, ping;
                                 * 9: kbd_state, snd_music_volume, snd_pause, FLAC;
                                 * 10: USB MIDI, snd_stream_queued; 11: snd_audio_start/stop;
                                 * 12: net_config (static IP address) */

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

/* with modifiers (the PC BIOS codes): Shift+Fn = P4DOS_KEY_SHIFT_F(n), Ctrl+Fn, Alt+Fn likewise;
 * Alt+letter = 0x100 + its PC scan code (Alt+X = 0x12D); Alt+1-9,0 = 0x178-0x181. Shift with the arrows, Home, End,
 * PgUp, PgDn gives the plain key: ask con_key_mods() (API 6). */
#define P4DOS_KEY_SHIFT_F(n) ((n) <= 10 ? 0x153 + (n) : 0x17C + (n))
#define P4DOS_KEY_CTRL_F(n)  ((n) <= 10 ? 0x15D + (n) : 0x17E + (n))
#define P4DOS_KEY_ALT_F(n)   ((n) <= 10 ? 0x167 + (n) : 0x180 + (n))
#define P4DOS_KEY_SHIFT_TAB 0x10F
#define P4DOS_KEY_CTRL_LEFT  0x173
#define P4DOS_KEY_CTRL_RIGHT 0x174
#define P4DOS_KEY_CTRL_END   0x175
#define P4DOS_KEY_CTRL_PGDN  0x176
#define P4DOS_KEY_CTRL_HOME  0x177
#define P4DOS_KEY_CTRL_PGUP  0x184
#define P4DOS_KEY_CTRL_UP    0x18D
#define P4DOS_KEY_CTRL_DOWN  0x191
#define P4DOS_KEY_CTRL_INS   0x192
#define P4DOS_KEY_CTRL_DEL   0x193
#define P4DOS_KEY_CTRL_TAB   0x194

/* con_getkey() gives this when mouse events are on (mouse_mode, API 7): mouse_event() tells what */
#define P4DOS_KEY_MOUSE      0x1E0

/* con_key_mods() bits (API 6): the modifiers held with the last key con_getkey returned */
#define P4DOS_MOD_SHIFT     0x01
#define P4DOS_MOD_CTRL      0x02
#define P4DOS_MOD_ALT       0x04     /* left Alt */
#define P4DOS_MOD_ALTGR     0x08     /* right Alt */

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
/* network (API 8) */
#define P4DOS_EINTR         4     /* stopped by Ctrl+Break */
#define P4DOS_EADDRINUSE    98
#define P4DOS_ENETDOWN      100   /* no network (disabled, no cable or no address yet) */
#define P4DOS_ECONNRESET    104
#define P4DOS_ENOTCONN      107
#define P4DOS_ETIMEDOUT     110
#define P4DOS_ECONNREFUSED  111
#define P4DOS_EHOSTUNREACH  113
#define P4DOS_ENOHOST       120   /* the name was not found (DNS) */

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
#define P4DOS_ATTR_DEVICE   0x40     /* f_fstat of a standard handle on the console or NUL */

/* f_redirect targets besides an open file (API 4) */
#define P4DOS_STD_CON       (-1)     /* the console */
#define P4DOS_STD_NUL       (-2)     /* nothing: writes are dropped, reads give end of file */
#define P4DOS_STD_QUERY     (-3)     /* only ask */

typedef struct {
	uint32_t size;           /* sizeof(p4dos_stat_t) */
	uint32_t attr;           /* P4DOS_ATTR_* */
	uint64_t file_size;
	int64_t mtime;           /* seconds since 1970 (local time) */
} p4dos_stat_t;

/* mouse_mode() flags (API 7) */
#define P4DOS_MOUSE_BUTTONS 0x01     /* button presses, releases and the wheel as events */
#define P4DOS_MOUSE_MOVE    0x02     /* an event when the pointer reaches another text cell */
#define P4DOS_MOUSE_PIXEL   0x04     /* an event at every movement (graphics) */
#define P4DOS_MOUSE_CURSOR  0x08     /* show the pointer in text mode (the cell in reverse colours) */

/* p4dos_mouse_t.type */
#define P4DOS_MOUSE_EV_DOWN  1
#define P4DOS_MOUSE_EV_UP    2
#define P4DOS_MOUSE_EV_MOVE  3
#define P4DOS_MOUSE_EV_WHEEL 4

/* p4dos_mouse_t.buttons / .button */
#define P4DOS_MOUSE_LEFT    1
#define P4DOS_MOUSE_RIGHT   2
#define P4DOS_MOUSE_MIDDLE  4

typedef struct {
	uint32_t size;           /* sizeof(p4dos_mouse_t) */
	uint32_t type;           /* P4DOS_MOUSE_EV_* (mouse_event), 0 for mouse_get */
	int32_t x, y;            /* screen pixels, 0-1279 and 0-719 */
	int32_t col, row;        /* the text cell under the pointer */
	uint32_t buttons;        /* held now: P4DOS_MOUSE_LEFT | RIGHT | MIDDLE */
	uint32_t button;         /* DOWN/UP: the button */
	int32_t wheel;           /* WHEEL: steps, > 0 away from the user (scroll up) */
	uint32_t clicks;         /* DOWN: 2 for a double click */
	uint32_t mods;           /* P4DOS_MOD_* held */
	uint32_t present;        /* a mouse is connected */
} p4dos_mouse_t;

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
#define P4DOS_NET_IP        0x04     /* an address (from DHCP, or static) */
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

/* ---- sockets (API 8) ----
 * IPv4 addresses are uint32_t with the first number in the top byte: P4DOS_IP(192,168,1,1).
 * Sockets are handles >= 0, closed by the BIOS when the program ends. Timeouts in ms:
 * 0 = do not wait, -1 = wait for ever (Ctrl+Break still stops the program). */
#define P4DOS_IP(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))
#define P4DOS_SOCK_TCP      1
#define P4DOS_SOCK_UDP      2
typedef struct {
	uint32_t size;           /* sizeof(p4dos_ping_t) */
	uint32_t ip;             /* who answered */
	uint32_t rtt_us;         /* round trip time */
	uint32_t ttl;            /* of the reply */
	uint32_t bytes;          /* data bytes in the reply */
} p4dos_ping_t;

/* ---- audio callback (API 11) ----
 * Called in the program's audio task (core 1, above the program) to fill `count` frames
 * (interleaved if stereo); it must not block, print or allocate. */
typedef void (*p4dos_audio_cb_t)(int16_t *frames, int count, void *user);

/* network address settings (net_config, API 12), saved with the BIOS SETUP */
typedef struct {
	uint32_t size;           /* sizeof(p4dos_net_config_t) */
	uint8_t ip_static;       /* 0: address from DHCP, 1: the address below */
	uint8_t reserved[3];
	uint8_t ip[4], netmask[4], gateway[4], dns[4];   /* most significant byte first */
} p4dos_net_config_t;

/* ---- MIDI (API 10) ---- */
#define P4DOS_MIDI_PORTS    4

/* midi_read: one MIDI message, or up to 3 bytes of a SysEx. A Note On with velocity 0 is
 * a Note Off, as in MIDI. */
typedef struct {
	uint32_t time_ms;        /* when it came (the time_us clock / 1000) */
	uint8_t port;            /* the device, 0-3 (midi_info) */
	uint8_t cable;           /* the device's virtual cable, 0-15 */
	uint8_t len;             /* bytes in msg: 1-3 */
	uint8_t msg[3];          /* status byte, then data bytes */
	uint8_t reserved[2];
} p4dos_midi_t;

typedef struct {
	uint32_t size;           /* sizeof(p4dos_midi_info_t) */
	uint16_t vid, pid;       /* USB vendor and product */
	uint8_t in_cables;       /* cables it sends on (keyboard to P4) */
	uint8_t out_cables;      /* cables it takes (P4 to device); 0: midi_write can't */
	uint8_t reserved[2];
	char name[48];           /* the USB product string */
} p4dos_midi_info_t;

/* ---- graphics (API 3) ----
 * The program draws into surfaces (memory pictures) and shows one of them, the screen surface
 * from gfx_open, with gfx_present: the BIOS scales it to the 1280x720 HDMI output with the P4's
 * pixel processing accelerator (PPA), keeping the pixels square unless asked otherwise, and
 * shows it from the next vertical blank (three display buffers: no tearing, 60 Hz at most).
 * The program may also write surface pixels itself. Back in text mode at gfx_close and when
 * the program ends. */
#define P4DOS_PIX_I8        1   /* 1 byte per pixel: index into the surface's palette */
#define P4DOS_PIX_RGB565    2   /* uint16_t rrrrrggggggbbbbb */
#define P4DOS_PIX_RGB888    3   /* 3 bytes: blue, green, red (the display's own format) */
#define P4DOS_PIX_ARGB8888  4   /* uint32_t 0xAARRGGBB, alpha 255 = opaque */

/* Colours are 0xAARRGGBB (the alpha counts only where noted); on I8 surfaces the palette index. */
#define P4DOS_RGB(r, g, b)  (0xFF000000u | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))
#define P4DOS_RGBA(r, g, b, a) (((uint32_t)(a) << 24) | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

typedef struct {
	uint32_t size;           /* sizeof(p4dos_surface_t) */
	int32_t w, h;            /* pixels */
	int32_t stride;          /* bytes from one row to the next */
	uint32_t format;         /* P4DOS_PIX_* */
	void *pixels;            /* the program may draw here directly */
	uint32_t *palette;       /* I8: 256 colours 0x00RRGGBB (writable), else NULL */
	int32_t clip_x, clip_y, clip_w, clip_h;   /* the drawing functions stay inside (default: all) */
} p4dos_surface_t;

/* gfx_open flags */
#define P4DOS_GFX_STRETCH   0x0001   /* fill the whole screen (pixels no longer square) */
#define P4DOS_GFX_INTEGER   0x0002   /* whole scale factors only: sharp pixels, wider borders */
#define P4DOS_GFX_ROT90     0x0010   /* the picture turned 90 degrees counter-clockwise */
#define P4DOS_GFX_ROT180    0x0020
#define P4DOS_GFX_ROT270    0x0030
#define P4DOS_GFX_DIRECT    0x0100   /* 1280x720 RGB888 only: the screen surface is the display
                                        memory itself (fastest). After gfx_present `pixels` points
                                        to another buffer holding an older frame: redraw it all. */

/* gfx_text font: P4DOS_FONT_* | P4DOS_TEXT_SCALE(n) | P4DOS_TEXT_BG */
#define P4DOS_FONT_8x8      0
#define P4DOS_FONT_8x12     1
#define P4DOS_FONT_8x16     2
#define P4DOS_TEXT_SCALE(n) ((uint32_t)((n) & 15) << 8)   /* 1-15 times as large */
#define P4DOS_TEXT_BG       0x10000                         /* fill the cells with bg */

/* gfx_blit / gfx_stretch flags */
#define P4DOS_BLIT_KEY      0x0001   /* gfx_blit: pixels equal to key are transparent */
#define P4DOS_BLIT_FLIPX    0x0002   /* mirrored left-right */
#define P4DOS_BLIT_FLIPY    0x0004   /* mirrored top-bottom */
#define P4DOS_BLIT_ALPHA    0x0008   /* gfx_blit: an ARGB8888 source blended by its alpha */
#define P4DOS_BLIT_ROT90    0x0010   /* gfx_stretch: turned counter-clockwise */
#define P4DOS_BLIT_ROT180   0x0020
#define P4DOS_BLIT_ROT270   0x0030

/* ---- sound (API 3) ----
 * A mixer in the BIOS plays at 44100 Hz stereo on the board's ES8311 codec (3.5 mm jack):
 * sounds (samples in memory) on up to 32 voices, sample streams the program writes, one music
 * file streamed from disk in the background (WAV, MP3, OGG) and a tone like the PC speaker. */
typedef struct {
	uint32_t size;           /* sizeof(p4dos_sound_t) */
	void *data;              /* samples, the channels interleaved */
	uint32_t frames;         /* samples per channel */
	uint32_t rate;           /* Hz */
	uint16_t channels;       /* 1 or 2 */
	uint16_t bits;           /* 8 (unsigned) or 16 (signed) */
	uint32_t loop_start;     /* the frame P4DOS_SND_LOOP goes back to */
} p4dos_sound_t;

#define P4DOS_SND_LOOP      0x0001   /* snd_play, snd_music: start again at the end */
#define P4DOS_SND_STATUS    0x0100   /* snd_music: only ask (1 playing, 0 not) */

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

	/* ---- graphics (API 3) ---- */
	/* Graphics mode with a w x h screen surface (0, 0: the native 1280x720), format P4DOS_PIX_*,
	 * flags P4DOS_GFX_*. NULL if it cannot. Calling it again changes the mode. */
	p4dos_surface_t *(*gfx_open)(int w, int h, int format, uint32_t flags);
	void (*gfx_close)(void);                            /* back to the text screen */
	/* Show the screen surface from the next vertical blank (60 Hz); returns the frame number.
	 * It waits only while the previous picture is still being put on screen. */
	uint32_t (*gfx_present)(void);
	uint32_t (*gfx_vsync)(void);                        /* wait for the next blank; frame number */
	p4dos_surface_t *(*gfx_new)(int w, int h, int format);   /* cleared to 0 */
	void (*gfx_free)(p4dos_surface_t *s);
	void (*gfx_fill)(p4dos_surface_t *s, int x, int y, int w, int h, uint32_t color);
	void (*gfx_pixel)(p4dos_surface_t *s, int x, int y, uint32_t color);
	uint32_t (*gfx_getpixel)(const p4dos_surface_t *s, int x, int y);   /* as a colour, I8: index */
	void (*gfx_line)(p4dos_surface_t *s, int x0, int y0, int x1, int y1, uint32_t color);
	void (*gfx_rect)(p4dos_surface_t *s, int x, int y, int w, int h, uint32_t color);
	void (*gfx_circle)(p4dos_surface_t *s, int cx, int cy, int r, uint32_t color, int filled);
	/* CP437 text with the BIOS fonts; returns the width drawn in pixels */
	int (*gfx_text)(p4dos_surface_t *s, int x, int y, const char *text, uint32_t fg, uint32_t bg,
	                uint32_t font);
	/* copy w x h pixels (any formats: converted), P4DOS_BLIT_KEY/FLIPX/FLIPY/ALPHA */
	void (*gfx_blit)(p4dos_surface_t *dst, int dx, int dy, const p4dos_surface_t *src, int sx, int sy,
	                 int w, int h, uint32_t flags, uint32_t key);
	/* hardware scale (1/16 to 255 times) and turn/mirror of a block (PPA):
	 * P4DOS_BLIT_FLIPX/FLIPY/ROT*; I8 is not taken as destination */
	int (*gfx_stretch)(p4dos_surface_t *dst, int dx, int dy, int dw, int dh,
	                   const p4dos_surface_t *src, int sx, int sy, int sw, int sh, uint32_t flags);
	/* hardware alpha blend (PPA) of src over dst: the source alpha (ARGB8888) times alpha/255 */
	int (*gfx_blend)(p4dos_surface_t *dst, int dx, int dy, const p4dos_surface_t *src, int sx, int sy,
	                 int w, int h, int alpha);

	/* ---- images (API 3) ---- */
	/* JPEG (baseline, hardware decoder), PNG, BMP into a new surface; format 0 = RGB888, or
	 * ARGB8888 for a PNG with transparency. NULL on error (see img_error). */
	p4dos_surface_t *(*img_load)(const char *path, int format);
	/* the same from memory; into != NULL: decoded into that surface if size and format match
	 * (video frames without allocating) */
	p4dos_surface_t *(*img_decode)(const void *data, uint32_t size, int format, p4dos_surface_t *into);
	int (*img_save)(const p4dos_surface_t *s, const char *path, int quality);  /* .JPG (1-100) or .BMP */
	int (*img_error)(void);                             /* the last img_load/img_decode error */

	/* ---- sound (API 3) ---- */
	p4dos_sound_t *(*snd_load)(const char *path);       /* WAV, MP3, OGG decoded into memory */
	void (*snd_free)(p4dos_sound_t *snd);
	/* play on a free voice: volume 0-100, pan -100 (left) to 100; returns the voice >= 0. The
	 * descriptor is copied, the samples must stay. */
	int (*snd_play)(const p4dos_sound_t *snd, int volume, int pan, uint32_t flags);
	/* change a voice (-1 = keep; rate in Hz: pitch); returns 1 playing, 0 ended */
	int (*snd_voice)(int voice, int volume, int pan, int rate);
	void (*snd_stop)(int voice);                        /* -1: all the program's voices */
	int (*snd_stream_open)(int rate, int channels);     /* returns a stream >= 0 */
	/* queue 16-bit frames; wait != 0 blocks until all fit. Returns the frames taken. */
	int (*snd_stream_write)(int stream, const int16_t *frames, uint32_t count, int wait);
	void (*snd_stream_close)(int stream);
	/* stream a WAV/MP3/OGG file in the background; NULL stops. Ends with the program that
	 * started it (the shell's goes on). */
	int (*snd_music)(const char *path, uint32_t flags);
	void (*snd_tone)(int freq_hz, int ms, int volume);  /* square wave; freq 0 stops */
	int (*snd_volume)(int volume);                      /* master 0-100, -1 asks; returns it */

	/* ---- standard handles (API 4) ---- */
	/* Point the program's standard input (0), output (1) or error (2) to an open file (fd >= 3),
	 * P4DOS_STD_CON or P4DOS_STD_NUL; programs it runs from then on inherit them (how the shell
	 * does > < and |). Returns the previous setting, or an error. P4DOS_STD_QUERY only asks. */
	int (*f_redirect)(int std, int fd);

	/* ---- file attributes and dates (API 5) ---- */
	/* Change the attributes in mask (P4DOS_ATTR_RDONLY, HIDDEN, SYSTEM, ARCHIVE) to those in
	 * attr; the others stay. Works on files and directories. */
	int (*f_chmod)(const char *path, uint32_t attr, uint32_t mask);
	/* Set the modification time (seconds since 1970, local time, as f_stat gives it). */
	int (*f_utime)(const char *path, int64_t mtime);

	/* ---- keyboard modifiers (API 6) ---- */
	/* P4DOS_MOD_* held with the last key con_getkey returned (0 for keys from the serial port) */
	uint32_t (*con_key_mods)(void);

	/* ---- mouse (API 7) ---- */
	/* P4DOS_MOUSE_* flags: which events come as P4DOS_KEY_MOUSE and whether the text-mode
	 * pointer is shown. Returns the previous flags. A program starts with 0 (nothing), and
	 * its parent gets its own setting back when it ends. */
	uint32_t (*mouse_mode)(uint32_t flags);
	int (*mouse_get)(p4dos_mouse_t *m);      /* the state now; returns 1 if a mouse is there */
	int (*mouse_event)(p4dos_mouse_t *m);    /* the event of the last P4DOS_KEY_MOUSE */
	void (*mouse_set)(int x, int y);         /* moves the pointer (screen pixels) */

	/* ---- network (API 8): errors are -P4DOS_E* ---- */
	int (*net_resolve)(const char *host, uint32_t *ip);   /* a name (DNS) or "a.b.c.d" */
	/* one ICMP echo of `bytes` data bytes (0-1400); 0 and *r filled, or -P4DOS_ETIMEDOUT */
	int (*net_ping)(uint32_t ip, int seq, int bytes, int timeout_ms, p4dos_ping_t *r);
	int (*sock_open)(int type);                            /* P4DOS_SOCK_TCP or _UDP */
	int (*sock_close)(int s);
	int (*sock_connect)(int s, uint32_t ip, int port, int timeout_ms);
	int (*sock_bind)(int s, int port);                     /* local port, 0: any */
	int (*sock_listen)(int s, int backlog);
	int (*sock_accept)(int s, uint32_t *ip, int *port, int timeout_ms);   /* a new socket */
	int32_t (*sock_send)(int s, const void *buf, uint32_t n);             /* all of it, or an error */
	/* bytes received (up to n), 0 when the other side has closed, -P4DOS_ETIMEDOUT */
	int32_t (*sock_recv)(int s, void *buf, uint32_t n, int timeout_ms);
	int32_t (*sock_sendto)(int s, const void *buf, uint32_t n, uint32_t ip, int port);
	int32_t (*sock_recvfrom)(int s, void *buf, uint32_t n, uint32_t *ip, int *port, int timeout_ms);
	uint32_t (*net_dns)(int i);                            /* DNS server i (0, 1); 0 if none */

	/* ---- games (API 9) ---- */
	/* The USB keys held now, or pressed since the last call: bit (u & 7) of keys[u >> 3] for
	 * the HID usage u (4 = A, 0x28 Enter, 0x29 Esc, 0x2C Space, 0x4F-0x52 arrows, 0xE0-0xE7
	 * modifiers). Keys still come to con_getkey too. Serial-console keys are not here. */
	void (*kbd_state)(uint8_t keys[32]);
	int (*snd_music_volume)(int volume);                   /* 0-100 (100 at start), -1 asks */
	void (*snd_pause)(int on);                             /* holds the program's voices, streams, music */

	/* ---- MIDI (API 10): USB MIDI devices, ports 0-3 ---- */
	/* 1 and *info filled if a device is on the port, 0 if not */
	int (*midi_info)(int port, p4dos_midi_info_t *info);
	/* the messages that came (up to max, no waiting): the number; the first call of a
	 * program drops the ones that came before it */
	int (*midi_read)(p4dos_midi_t *ev, int max);
	/* MIDI bytes (whole messages, SysEx too) to the device: the number queued */
	int (*midi_write)(int port, const uint8_t *data, int len);
	/* stereo frames still to play in the stream (to keep a synthesizer's latency low) */
	int (*snd_stream_queued)(int stream);

	/* ---- audio callback (API 11) ---- */
	/* a stream filled by cb, `block` frames (16-2048) at a time, about 12 ms ahead of the
	 * output (block 128 at 44100 Hz); one per program: the stream handle, or < 0. cb can run
	 * before this returns. Stopped by snd_audio_stop or at the program's end */
	int (*snd_audio_start)(int rate, int channels, int block, p4dos_audio_cb_t cb, void *user);
	void (*snd_audio_stop)(int stream);

	/* ---- network address (API 12) ---- */
	/* set 0: *cfg filled with the settings; set 1: *cfg saved (BIOS SETUP, NVS) and used at
	 * once (DHCP started again, or the static address set): 0, or < 0 */
	int (*net_config)(p4dos_net_config_t *cfg, int set);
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
