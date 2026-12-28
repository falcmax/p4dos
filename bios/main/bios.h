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
uint32_t con_key_mods(void);               /* P4DOS_MOD_* of the last key read */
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
void con_mouse_cursor(int col, int row);   /* the mouse pointer cell in text mode; -1 hides it */
void con_cell_at(int px, int py, int *col, int *row);   /* screen pixel to text cell */

/* ---- mouse.c ---- */
uint32_t mouse_mode(uint32_t flags);
int mouse_get(p4dos_mouse_t *m);
int mouse_event(p4dos_mouse_t *m);
void mouse_set(int x, int y);
bool mouse_take(void);                      /* con_getkey read a P4DOS_KEY_MOUSE */
void mouse_screen_changed(void);
void mouse_detached(void);
int usb_hid_mice(bool *wheel);
void kbd_state(uint8_t keys[32]);           /* kbd.c: USB keys held (HID usage bits), API 9 */
int snd_music_volume(int volume);           /* snd.c, API 9 */
void snd_pause(int on);                     /* snd.c, API 9 */
int snd_stream_queued(int h);               /* snd.c, API 10 */
int snd_audio_start(int rate, int channels, int block, p4dos_audio_cb_t cb, void *user);   /* API 11 */
void snd_audio_stop(int h);
/* ---- midi.c (API 10) ---- */
int midi_info(int port, p4dos_midi_info_t *info);
int midi_read(p4dos_midi_t *ev, int max);
int midi_write(int port, const uint8_t *data, int len);
void midi_dump(void);                       /* Ctrl+\\ diagnostics */
void midi_poll(void);                       /* USB task: sends the queued bytes */
int midi_ports(const char **first);         /* POST: devices, the first one's name */
struct esp_lcd_panel_t;
bool con_display(struct esp_lcd_panel_t **panel, uint8_t *fb[3]);   /* for gfx.c */
void con_gfx_take(void);                    /* graphics mode: the text renderer stops */
void con_gfx_release(void);                 /* text mode again: everything redrawn */

/* ---- kbd.c: USB keyboard (TinyUSB host task) ---- */
void kbd_init(void);                        /* also starts the USB host */
int kbd_set_layout(const char *name);
const char *kbd_layout_name(void);
int kbd_mod_key(int k, uint32_t mods);     /* plain key + P4DOS_MOD_* to the PC BIOS code */
void kbd_stats(void);
void kbd_set_typematic(int delay_ms, int period_ms);
void kbd_set_numlock(bool on);
uint32_t kbd_mods(void);                    /* P4DOS_MOD_* held now */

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
	/* added with API 12 */
	uint8_t ip_static;      /* 0: address from DHCP, 1: the address below */
	uint8_t ip[4], netmask[4], gateway[4], dns[4];
} bios_setup_t;
extern bios_setup_t g_setup;
bool setup_store(void);                     /* g_setup -> NVS */
void bios_flash_call(void (*fn)(void *), void *arg);   /* fn on a task with an internal stack (NVS writes) */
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
int api_redirect(int std, int fd);
int api_chmod(const char *path, uint32_t attr, uint32_t mask);
int api_utime(const char *path, int64_t mtime);

/* ---- loader.c: processes ---- */
typedef struct proc proc_t;
void loader_init(void);
proc_t *proc_current(void);                 /* NULL for BIOS tasks */
int proc_std(int i);                        /* standard handle i: file fd, P4DOS_STD_CON/NUL */
int proc_set_std(int i, int fd);            /* returns the previous one */
int proc_exec(const char *path, int argc, char **argv);
void proc_exit(int code) __attribute__((noreturn));
void proc_break(void);                      /* Ctrl+Break: stop the program in the foreground */
bool proc_break_pending(void);              /* the current program was asked to stop: BIOS waits return */
int proc_audio_start(void (*fn)(void *), void *arg, void **task);   /* the program's audio task (snd.c, API 11) */
void proc_audio_stop(proc_t *p, volatile bool *quit);
void sock_proc_end(proc_t *p);              /* netapi.c: close the program's sockets */
void midi_proc_end(proc_t *p);              /* midi.c: the program stops reading MIDI */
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
uint32_t net_dns_server(int i);             /* DNS server 0 or 1 (P4DOS_IP order), 0 if none */
int net_config(p4dos_net_config_t *cfg, int set);   /* net.c, API 12 */

/* ---- netapi.c: names, ping, sockets for programs (API 8) ---- */
int netapi_resolve(const char *host, uint32_t *ip);
int netapi_ping(uint32_t ip, int seq, int bytes, int timeout_ms, p4dos_ping_t *r);
int netapi_open(int type);
int netapi_close(int s);
int netapi_connect(int s, uint32_t ip, int port, int timeout_ms);
int netapi_bind(int s, int port);
int netapi_listen(int s, int backlog);
int netapi_accept(int s, uint32_t *ip, int *port, int timeout_ms);
int32_t netapi_send(int s, const void *buf, uint32_t n);
int32_t netapi_recv(int s, void *buf, uint32_t n, int timeout_ms);
int32_t netapi_sendto(int s, const void *buf, uint32_t n, uint32_t ip, int port);
int32_t netapi_recvfrom(int s, void *buf, uint32_t n, uint32_t *ip, int *port, int timeout_ms);

/* ---- gfx.c: graphics (API 3) ---- */
void gfx_init(void);
void gfx_proc_end(proc_t *p);
void gfx_wb(const void *p, size_t n);       /* cache write-back in pieces */
bool gfx_valid(const p4dos_surface_t *s);
p4dos_surface_t *gfx_surface_alloc(int w, int h, int fmt, int pad_w, int pad_h);
void gfx_surface_release(p4dos_surface_t *s);
bool gfx_snapshot(uint8_t *dst);            /* copy of the screen, 1280x720 RGB888 */
p4dos_surface_t *gfx_open(int w, int h, int format, uint32_t flags);
void gfx_close(void);
uint32_t gfx_present(void);
uint32_t gfx_vsync(void);
p4dos_surface_t *gfx_new(int w, int h, int format);
void gfx_free(p4dos_surface_t *s);
void gfx_fill(p4dos_surface_t *s, int x, int y, int w, int h, uint32_t color);
void gfx_pixel(p4dos_surface_t *s, int x, int y, uint32_t color);
uint32_t gfx_getpixel(const p4dos_surface_t *s, int x, int y);
void gfx_line(p4dos_surface_t *s, int x0, int y0, int x1, int y1, uint32_t color);
void gfx_rect(p4dos_surface_t *s, int x, int y, int w, int h, uint32_t color);
void gfx_circle(p4dos_surface_t *s, int cx, int cy, int r, uint32_t color, int filled);
int gfx_text(p4dos_surface_t *s, int x, int y, const char *text, uint32_t fg, uint32_t bg, uint32_t font);
void gfx_blit(p4dos_surface_t *dst, int dx, int dy, const p4dos_surface_t *src, int sx, int sy, int w, int h,
              uint32_t flags, uint32_t key);
int gfx_stretch(p4dos_surface_t *dst, int dx, int dy, int dw, int dh, const p4dos_surface_t *src, int sx, int sy,
                int sw, int sh, uint32_t flags);
int gfx_blend(p4dos_surface_t *dst, int dx, int dy, const p4dos_surface_t *src, int sx, int sy, int w, int h, int alpha);

/* ---- img.c: images (API 3) ---- */
void img_init(void);
void img_screenshot(void);                  /* PrtScr: saved by a BIOS task */
p4dos_surface_t *img_load(const char *path, int format);
p4dos_surface_t *img_decode(const void *data, uint32_t size, int format, p4dos_surface_t *into);
int img_save(const p4dos_surface_t *s, const char *path, int quality);
int img_error(void);

/* ---- snd.c: sound (API 3) ---- */
void snd_init(void);
bool snd_ok(void);
void snd_proc_end(proc_t *p);
p4dos_sound_t *snd_load(const char *path);
void snd_free(p4dos_sound_t *snd);
int snd_play(const p4dos_sound_t *snd, int volume, int pan, uint32_t flags);
int snd_voice(int voice, int volume, int pan, int rate);
void snd_stop(int voice);
int snd_stream_open(int rate, int channels);
int snd_stream_write(int stream, const int16_t *frames, uint32_t count, int wait);
void snd_stream_close(int stream);
int snd_music(const char *path, uint32_t flags);
void snd_tone(int freq_hz, int ms, int volume);
int snd_volume(int volume);

/* ---- monitor.c: serial/keyboard BIOS monitor ---- */
void monitor_run(void);
