/*
 * The API table passed to every program (sdk/include/p4dos.h). Append only.
 */
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_chip_info.h"
#include "bios.h"

extern char g_boot_drive;

static void a_con_write(const char *s, uint32_t len) { con_write(s, len); }
static void a_con_clear(void) { con_clear(); }

static int a_drv_info(int letter, p4dos_drive_info_t *info)
{
	if (letter >= 'a' && letter <= 'z')
		letter -= 32;
	return disk_info(letter, info);
}

static int a_path_full(const char *path, char *buf, uint32_t max)
{
	return dosfs_full(path, buf, max);
}

static void *a_alloc(uint32_t size) { return proc_alloc(size); }
static void a_free(void *p) { proc_free(p); }
static void *a_realloc(void *p, uint32_t size) { return proc_realloc(p, size); }

static int a_mem_info(p4dos_mem_info_t *m)
{
	if (!m || m->size < sizeof(*m))
		return -P4DOS_EINVAL;
	m->internal_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
	m->internal_total = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
	m->psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
	m->psram_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
	m->psram_largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
	return 0;
}

static uint32_t a_time_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
static uint64_t a_time_us(void) { return (uint64_t)esp_timer_get_time(); }
static void a_delay_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1)); }

static int a_time_get(p4dos_time_t *t)
{
	if (!t || t->size < sizeof(*t))
		return -P4DOS_EINVAL;
	time_t now = time(NULL);
	struct tm tm;
	localtime_r(&now, &tm);
	t->year = tm.tm_year + 1900;
	t->month = tm.tm_mon + 1;
	t->day = tm.tm_mday;
	t->hour = tm.tm_hour;
	t->minute = tm.tm_min;
	t->second = tm.tm_sec;
	t->weekday = tm.tm_wday;
	return 0;
}

static int a_time_set(const p4dos_time_t *t)
{
	if (!t || t->size < sizeof(*t) || t->year < 1980 || t->month < 1 || t->month > 12 || t->day < 1 ||
	    t->day > 31 || t->hour > 23 || t->minute > 59 || t->second > 59)
		return -P4DOS_EINVAL;
	struct tm tm = {
		.tm_year = t->year - 1900, .tm_mon = t->month - 1, .tm_mday = t->day,
		.tm_hour = t->hour, .tm_min = t->minute, .tm_sec = t->second, .tm_isdst = -1,
	};
	struct timeval tv = { .tv_sec = mktime(&tm), .tv_usec = 0 };
	return settimeofday(&tv, NULL) == 0 ? 0 : -P4DOS_EINVAL;
}

/* the program run starts without mouse events; its parent gets its own setting back */
static int a_exec(const char *path, int argc, char **argv)
{
	const uint32_t m = mouse_mode(0);
	const int r = proc_exec(path, argc, argv);
	mouse_mode(m);
	return r;
}
static void __attribute__((noreturn)) a_exit(int code) { proc_exit(code); }

static void __attribute__((noreturn)) a_reboot(void)
{
	con_puts("\nRebooting...\n");
	vTaskDelay(pdMS_TO_TICKS(100));
	esp_restart();
}

static int a_sysinfo(p4dos_sysinfo_t *s)
{
	if (!s || s->size < sizeof(*s))
		return -P4DOS_EINVAL;
	esp_chip_info_t ci;
	esp_chip_info(&ci);
	memset(((uint8_t *)s) + 4, 0, sizeof(*s) - 4);
	s->api_version = P4DOS_API_VERSION;
	strcpy(s->bios_version, BIOS_VERSION);
	strcpy(s->board, BIOS_BOARD);
	s->cpu_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
	s->cores = ci.cores;
	s->chip_revision = ci.revision;
	s->boot_drive = g_boot_drive;
	return 0;
}

static const char *a_strerror(int err) { return dosfs_strerror(err); }

static int api_con_mode(int mode)
{
	if (mode >= 0 && con_set_mode(mode) < 0)
		return -1;
	return con_get_mode();
}

const p4dos_api_t bios_api = {
	.magic = P4DOS_API_MAGIC,
	.version = P4DOS_API_VERSION,
	.size = sizeof(p4dos_api_t),

	.con_write = a_con_write,
	.con_getkey = con_getkey,
	.con_kbhit = con_kbhit,
	.con_clear = a_con_clear,
	.con_gotoxy = con_gotoxy,
	.con_getxy = con_getxy,
	.con_setattr = con_setattr,
	.con_getattr = con_getattr,
	.con_size = con_size,
	.con_cursor = con_cursor,
	.con_readline = con_readline,

	.f_open = api_open,
	.f_close = api_close,
	.f_read = api_read,
	.f_write = api_write,
	.f_lseek = api_lseek,
	.f_stat = api_stat,
	.f_fstat = api_fstat,
	.f_unlink = api_unlink,
	.f_rename = api_rename,
	.f_mkdir = api_mkdir,
	.f_rmdir = api_rmdir,
	.f_sync = api_fsync,

	.d_open = api_dopen,
	.d_read = api_dread,
	.d_close = api_dclose,

	.drv_get = api_drv_get,
	.drv_set = api_drv_set,
	.drv_info = a_drv_info,
	.dir_get = api_dir_get,
	.dir_set = api_dir_set,
	.path_full = a_path_full,

	.mem_alloc = a_alloc,
	.mem_free = a_free,
	.mem_realloc = a_realloc,
	.mem_info = a_mem_info,

	.time_ms = a_time_ms,
	.time_us = a_time_us,
	.delay_ms = a_delay_ms,
	.time_get = a_time_get,
	.time_set = a_time_set,

	.exec = a_exec,
	.exit = a_exit,
	.env_get = env_get,
	.env_set = env_set,
	.env_list = env_list,
	.reboot = a_reboot,
	.sysinfo = a_sysinfo,
	.strerror = a_strerror,

	.kbd_layout = kbd_set_layout,
	.net_info = net_info,
	.con_mode = api_con_mode,
	.kbd_layout_name = kbd_layout_name,

	.gfx_open = gfx_open,
	.gfx_close = gfx_close,
	.gfx_present = gfx_present,
	.gfx_vsync = gfx_vsync,
	.gfx_new = gfx_new,
	.gfx_free = gfx_free,
	.gfx_fill = gfx_fill,
	.gfx_pixel = gfx_pixel,
	.gfx_getpixel = gfx_getpixel,
	.gfx_line = gfx_line,
	.gfx_rect = gfx_rect,
	.gfx_circle = gfx_circle,
	.gfx_text = gfx_text,
	.gfx_blit = gfx_blit,
	.gfx_stretch = gfx_stretch,
	.gfx_blend = gfx_blend,

	.img_load = img_load,
	.img_decode = img_decode,
	.img_save = img_save,
	.img_error = img_error,

	.snd_load = snd_load,
	.snd_free = snd_free,
	.snd_play = snd_play,
	.snd_voice = snd_voice,
	.snd_stop = snd_stop,
	.snd_stream_open = snd_stream_open,
	.snd_stream_write = snd_stream_write,
	.snd_stream_close = snd_stream_close,
	.snd_music = snd_music,
	.snd_tone = snd_tone,
	.snd_volume = snd_volume,

	.f_redirect = api_redirect,

	.f_chmod = api_chmod,
	.f_utime = api_utime,

	.con_key_mods = con_key_mods,
	.mouse_mode = mouse_mode,
	.mouse_get = mouse_get,
	.mouse_event = mouse_event,
	.mouse_set = mouse_set,
	.net_resolve = netapi_resolve,
	.net_ping = netapi_ping,
	.sock_open = netapi_open,
	.sock_close = netapi_close,
	.sock_connect = netapi_connect,
	.sock_bind = netapi_bind,
	.sock_listen = netapi_listen,
	.sock_accept = netapi_accept,
	.sock_send = netapi_send,
	.sock_recv = netapi_recv,
	.sock_sendto = netapi_sendto,
	.sock_recvfrom = netapi_recvfrom,
	.net_dns = net_dns_server,
	.kbd_state = kbd_state,
	.snd_music_volume = snd_music_volume,
	.snd_pause = snd_pause,
	.midi_info = midi_info,
	.midi_read = midi_read,
	.midi_write = midi_write,
	.snd_stream_queued = snd_stream_queued,
	.snd_audio_start = snd_audio_start,
	.snd_audio_stop = snd_audio_stop,
	.net_config = net_config,
};
