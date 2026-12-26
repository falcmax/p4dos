/*
 * P4-DOS BIOS internal interfaces (not part of the program ABI).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <time.h>
#include "p4dos.h"

#define BIOS_VERSION   "0.3"
#define BIOS_BOARD     "Olimex ESP32-P4-PC"

/* ---- console.c: HDMI 80x25 text + serial mirror ---- */
void con_init(void);
bool con_hdmi_ok(void);
void con_write(const char *s, uint32_t len);
void con_puts(const char *s);
void con_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
int con_getkey(void);
int con_getkey_timeout(uint32_t ms);        /* -1 on timeout */
int con_kbhit(void);
void con_push_key(int key);                 /* from the keyboard and the serial port */
void con_flush_keys(void);
bool con_push_key_nowait(int key);         /* never blocks (USB task) */
int con_pending_keys(void);
void con_clear(void);
void con_gotoxy(int x, int y);
void con_getxy(int *x, int *y);
void con_setattr(uint8_t attr);
uint8_t con_getattr(void);
void con_size(int *cols, int *rows);
void con_cursor(int visible);
#define CON_MODES 4                         /* 0 80x25, 1 160x45 (8x16), 2 160x60 (8x12), 3 160x80 (8x8) */
int con_set_mode(int mode);                 /* clears the screen; -1 if mode is not valid */
int con_get_mode(void);
int con_readline(char *buf, int max);
void con_serial_echo(bool on);              /* false: screen output not mirrored to serial */
void con_serial_raw(const char *s, int n);  /* serial only, not shown on screen */
void con_putcells(int x, int y, const char *s, int n, uint8_t attr);   /* no cursor move, no scroll */
void con_attr_rect(int x, int y, int w, int h, uint8_t attr);          /* recolour, text kept */

/* ---- kbd.c: USB keyboard (TinyUSB host task) ---- */
void kbd_init(void);                        /* also starts the USB host */
int kbd_set_layout(const char *name);
const char *kbd_layout_name(void);
void kbd_stats(void);
void kbd_set_typematic(int delay_ms, int period_ms);
void kbd_set_numlock(bool on);

/* ---- setup.c: BIOS settings (NVS) and the SETUP screen ---- */
typedef struct {
	uint8_t version;
	uint8_t boot_order;     /* 0 C: then D:, 1 D: then C:, 2 C: only, 3 D: only */
	uint8_t post_wait;      /* index into the POST key wait choices */
	uint8_t usb_wait;       /* index into the USB drive detection choices */
	uint8_t quick_boot;     /* 1: skip the memory test */
	uint8_t startup_files;  /* 1: the kernel runs CONFIG.SYS and AUTOEXEC.BAT */
	uint8_t numlock;        /* 1: Num Lock on at boot */
	uint8_t typ_delay;      /* index: 250, 500, 750, 1000 ms */
	uint8_t typ_rate;       /* index: 30, 20, 15, 10 characters per second */
	uint8_t show_log;       /* reserved */
	/* added in BIOS 0.3 (an older, shorter record keeps the defaults for these) */
	uint8_t net_enable;     /* 1: Ethernet + DHCP */
	uint8_t ssh_enable;     /* 1: SSH file server (SFTP/SCP) on port 22 */
	uint8_t video_mode;     /* console text mode, con_set_mode() */
	uint8_t ntp_enable;     /* 1: clock from pool.ntp.org once the network is up */
	uint8_t time_zone;      /* index into the time zone choices (setup.c) */
} bios_setup_t;
extern bios_setup_t g_setup;
void setup_load(void);                      /* NVS -> g_setup, defaults if missing */
void setup_apply(void);                     /* keyboard settings from g_setup */
uint32_t setup_post_wait_ms(void);
uint32_t setup_usb_wait_ms(void);
void setup_run(void);                       /* the full-screen SETUP utility */

/* ---- disk.c: C: microSD, D: USB drive ---- */
void disk_init(void);
bool disk_present(int letter);
int disk_fat_drive(int letter);             /* FatFs drive number or -1 */
int disk_info(int letter, p4dos_drive_info_t *info);
void disk_wait_usb(uint32_t ms);

/* ---- dosfs.c: DOS paths, files, directories ---- */
void dosfs_init(void);
int dosfs_full(const char *path, char *out, uint32_t max);   /* "C:\A\B" */
int dosfs_fatpath(const char *path, char *out, uint32_t max);/* "0:/A/B" */
int dosfs_errno(int fresult);
const char *dosfs_strerror(int err);
void dosfs_close_owned(void *owner);
int dosfs_read_file(const char *path, uint8_t **data, uint32_t *size);  /* PSRAM buffer */
extern const p4dos_api_t bios_api;
int api_open(const char *path, int flags);
int api_close(int fd);
int32_t api_read(int fd, void *buf, uint32_t n);
int32_t api_write(int fd, const void *buf, uint32_t n);
int32_t api_lseek(int fd, int32_t off, int whence);
int api_stat(const char *path, p4dos_stat_t *st);
int api_fstat(int fd, p4dos_stat_t *st);
int api_unlink(const char *path);
int api_rename(const char *from, const char *to);
int api_mkdir(const char *path);
int api_rmdir(const char *path);
int api_fsync(int fd);
int api_dopen(const char *path);
int api_dread(int dh, p4dos_dirent_t *e);
int api_dclose(int dh);
int api_drv_get(void);
int api_drv_set(int letter);
int api_dir_get(int letter, char *buf, uint32_t max);
int api_dir_set(const char *path);

/* ---- loader.c: processes ---- */
typedef struct proc proc_t;
void loader_init(void);
proc_t *proc_current(void);                 /* NULL for BIOS tasks */
int proc_exec(const char *path, int argc, char **argv);
void proc_exit(int code) __attribute__((noreturn));
void proc_break(void);                      /* Ctrl+Break: stop the program in the foreground */
void *proc_alloc(uint32_t size);
void proc_free(void *p);
void *proc_realloc(void *p, uint32_t size);
const char *env_get(const char *name);
int env_set(const char *name, const char *value);
int env_list(int index, char *buf, uint32_t max);

/* ---- net.c: Ethernet, DHCP and the SSH file server ---- */
void net_init(void);                        /* if enabled in Setup; returns at once */
int net_info(p4dos_net_info_t *info);
bool net_time_synced(time_t *when);         /* clock set by NTP, and when */

/* ---- monitor.c: serial/keyboard BIOS monitor ---- */
void monitor_run(void);
