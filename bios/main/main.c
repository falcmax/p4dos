/*
 * P4-DOS BIOS: power-on self test, drive detection and boot.
 *
 * Boot order: C: (microSD), then D: (USB flash drive). The system is \P4DOS\KERNEL.ELF,
 * an ordinary P4-DOS program flagged P4DOS_PROG_SYSTEM. Esc during the POST, or a disk
 * without the system, gives the BIOS monitor (monitor.c).
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_chip_info.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "nvs_flash.h"
#include "bios.h"

#define SYSTEM_FILE "\\P4DOS\\KERNEL.ELF"

char g_boot_drive;

static void attr(uint8_t a) { con_setattr(a); }

static void banner(void)
{
	/* a blue bar exactly one screen row wide, whatever the text mode (the padded string was
	 * 82 characters: the bar ran into the next row) */
	const uint8_t bar = P4DOS_ATTR(P4DOS_WHITE, P4DOS_BLUE);
	int cols, x, y;
	con_size(&cols, NULL);
	con_getxy(&x, &y);
	attr(bar);
	con_puts("  P4-DOS BIOS " BIOS_VERSION);
	con_attr_rect(0, y, cols, 1, bar);
	attr(P4DOS_ATTR(P4DOS_LIGHTGRAY, P4DOS_BLACK));
	con_puts("\n");
	esp_chip_info_t ci;
	esp_chip_info(&ci);
	con_printf("  %s, ESP32-P4 rev v%d.%d, %d cores at %d MHz\n\n", BIOS_BOARD, ci.revision / 100,
	           ci.revision % 100, ci.cores, CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ);
}

static void post_memory(void)
{
	const size_t internal = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
	const size_t psram = esp_psram_get_size();
	con_printf("  Memory test:  internal %u KB, PSRAM %u KB ", (unsigned)(internal / 1024),
	           (unsigned)(psram / 1024));
	/* quick test of 1 MB of PSRAM */
	uint32_t *t = heap_caps_malloc(1024 * 1024, MALLOC_CAP_SPIRAM);
	bool ok = t != NULL;
	if (t) {
		for (uint32_t i = 0; i < 262144; i++)
			t[i] = i * 2654435761u;
		for (uint32_t i = 0; i < 262144 && ok; i++)
			ok = t[i] == i * 2654435761u;
		heap_caps_free(t);
	}
	attr(ok ? P4DOS_ATTR(P4DOS_LIGHTGREEN, P4DOS_BLACK) : P4DOS_ATTR(P4DOS_LIGHTRED, P4DOS_BLACK));
	con_puts(ok ? "OK\n" : "FAILED\n");
	attr(P4DOS_ATTR(P4DOS_LIGHTGRAY, P4DOS_BLACK));
}

static void show_drive(int letter, const char *what)
{
	p4dos_drive_info_t di = { .size = sizeof(di) };
	con_printf("  Drive %c:      %-16s ", letter, what);
	if (disk_info(letter, &di) == 0) {
		con_printf("%llu MB %s", (unsigned long long)(di.total_bytes / (1024 * 1024)), di.fs_type);
		if (di.label[0])
			con_printf(" \"%s\"", di.label);
		con_puts("\n");
	} else {
		attr(P4DOS_ATTR(P4DOS_DARKGRAY, P4DOS_BLACK));
		con_puts("not present\n");
		attr(P4DOS_ATTR(P4DOS_LIGHTGRAY, P4DOS_BLACK));
	}
}

static bool has_system(int letter)
{
	char path[32];
	snprintf(path, sizeof(path), "%c:%s", letter, SYSTEM_FILE);
	p4dos_stat_t st = { .size = sizeof(st) };
	return disk_present(letter) && api_stat(path, &st) == 0 && !(st.attr & P4DOS_ATTR_DIR);
}

void app_main(void)
{
	if (nvs_flash_init() != ESP_OK) {
		nvs_flash_erase();
		nvs_flash_init();
	}
	esp_log_level_set("*", ESP_LOG_WARN);
	setup_load();

	con_init();
	if (g_setup.video_mode)
		con_set_mode(g_setup.video_mode);   /* before the POST text: a mode change clears */
	con_clear();
	banner();
	if (g_setup.quick_boot)
		con_puts("  Memory test:  skipped (Quick Boot)\n");
	else
		post_memory();

	dosfs_init();
	gfx_init();
	img_init();
	snd_init();
	loader_init();
	disk_init();
	kbd_init();
	setup_apply();
	net_init();
	int cols, rows;
	con_size(&cols, &rows);
	if (con_hdmi_ok())
		con_printf("  Video:        HDMI 1280x720, text %dx%d\n", cols, rows);
	else
		con_puts("  Video:        HDMI not available\n");
	con_printf("  Sound:        %s\n", snd_ok() ? "ES8311, 44100 Hz stereo (line out)" : "not available");
	con_puts("  Keyboard:     USB (layout ");
	con_puts(kbd_layout_name());
	con_puts("), serial console on USB-C\n");
	if (g_setup.net_enable)
	{
		char a[40] = "address from DHCP";
		if (g_setup.ip_static)
			snprintf(a, sizeof a, "static address %u.%u.%u.%u", g_setup.ip[0], g_setup.ip[1], g_setup.ip[2], g_setup.ip[3]);
		con_printf("  Network:      Ethernet, %s%s\n", a, g_setup.ssh_enable ? "; SSH/SFTP/SCP server" : "");
	}
	show_drive('C', "microSD");
	if (setup_usb_wait_ms()) {
		con_puts("  Detecting USB drives...\r");
		disk_wait_usb(setup_usb_wait_ms());
	}
	show_drive('D', "USB drive");
	bool wheel;
	if (usb_hid_mice(&wheel))
		con_printf("  Mouse:        USB%s\n", wheel ? ", with wheel" : "");
	const char *midi_name;
	const int midis = midi_ports(&midi_name);
	if (midis)
		con_printf("  MIDI:         %s%s\n", midi_name, midis > 1 ? " and others" : "");

	con_puts("\n  Press DEL to enter SETUP, ESC for the BIOS monitor, F5/F8 for startup options\r");
	bool monitor = false, setup = false;
	const char *bootmode = g_setup.startup_files ? NULL : "CLEAN";
	const uint32_t wait = setup_post_wait_ms();
	for (uint32_t t = 0; t < wait && !monitor && !setup; t += 100) {
		int k = con_getkey_timeout(100);
		if (k == P4DOS_KEY_DEL || k == P4DOS_KEY_F2)
			setup = true;
		else if (k == P4DOS_KEY_ESC)
			monitor = true;
		else if (k == P4DOS_KEY_F5 || k == P4DOS_KEY_F8) {
			bootmode = k == P4DOS_KEY_F5 ? "CLEAN" : "STEP";
			break;
		}
	}
	con_puts("                                                                               \r");
	if (setup)
		setup_run();   /* returns when left without saving (saving restarts) */
	if (bootmode)
		env_set("P4BOOT", bootmode);   /* read by the kernel: CONFIG.SYS / AUTOEXEC.BAT */

	for (;;) {
		if (monitor) {
			monitor_run();
			monitor = false;
		}
		/* boot order from Setup */
		static const char order[4][3] = { "CD", "DC", "C", "D" };
		int boot = 0;
		for (const char *o = order[g_setup.boot_order]; *o && !boot; o++)
			if (has_system(*o))
				boot = *o;
		if (!boot) {
			con_puts("\nNon-System disk or disk error\nReplace and press any key when ready (ESC: monitor)\n");
			int k = con_getkey();
			if (k == P4DOS_KEY_ESC)
				monitor = true;
			continue;
		}
		g_boot_drive = (char)boot;
		api_drv_set(boot);
		char path[32];
		snprintf(path, sizeof(path), "%c:%s", boot, SYSTEM_FILE);
		char comspec[32];
		snprintf(comspec, sizeof(comspec), "%c:%s", boot, SYSTEM_FILE);
		env_set("COMSPEC", comspec);
		con_printf("Starting P4-DOS from %c:...\n\n", boot);
		char *argv[] = { path, NULL };
		int r = proc_exec(path, 1, argv);
		if (r < 0)
			con_printf("\nCannot start %s: %s\n", path, dosfs_strerror(r));
		else
			con_printf("\nThe system has ended (code %d).\n", r);
		con_puts("Press any key to restart, ESC for the BIOS monitor\n");
		con_flush_keys();
		if (con_getkey() == P4DOS_KEY_ESC)
			monitor = true;
		else
			esp_restart();
	}
}
