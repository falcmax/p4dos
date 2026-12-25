/*
 * BIOS monitor: a minimal command line in flash, reachable with Esc during the POST or when
 * no disk holds the system. Its "recv" command receives a file over the serial port
 * (base64, see tools/p4upload.py), so the system can be installed without moving the card.
 */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_rom_crc.h"
#include "bios.h"

static int b64(int c)
{
	if (c >= 'A' && c <= 'Z') return c - 'A';
	if (c >= 'a' && c <= 'z') return c - 'a' + 26;
	if (c >= '0' && c <= '9') return c - '0' + 52;
	if (c == '+') return 62;
	if (c == '/') return 63;
	return -1;
}

/* make every directory on the way to path */
static void make_dirs(const char *path)
{
	char full[300];
	if (dosfs_full(path, full, sizeof(full)) < 0)
		return;
	for (char *p = full + 3; *p; p++) {
		if (*p == '\\') {
			*p = 0;
			api_mkdir(full);
			*p = '\\';
		}
	}
}

static void cmd_recv(const char *path, uint32_t size)
{
	uint8_t *buf = heap_caps_malloc(size ? size : 1, MALLOC_CAP_SPIRAM);
	if (!buf) {
		con_puts("ERR no memory\n");
		return;
	}
	con_serial_echo(true);
	con_puts("READY\n");
	uint32_t n = 0, acc = 0;
	int bits = 0, lines = 0;
	while (n < size) {
		int k = con_getkey_timeout(5000);
		if (k < 0) {
			con_puts("ERR timeout\n");
			heap_caps_free(buf);
			return;
		}
		if (k == P4DOS_KEY_ESC) {
			con_puts("ERR aborted\n");
			heap_caps_free(buf);
			return;
		}
		if (k == P4DOS_KEY_ENTER && ++lines % 16 == 0)
			con_serial_raw("#", 1);   /* flow control: the sender waits for it */
		int v = b64(k);
		if (v < 0)
			continue;   /* newlines, '=' padding */
		acc = (acc << 6) | v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			buf[n++] = (uint8_t)(acc >> bits);
		}
	}
	const uint32_t crc = esp_rom_crc32_le(0, buf, size);
	make_dirs(path);
	int fd = api_open(path, P4DOS_O_WRONLY | P4DOS_O_CREAT | P4DOS_O_TRUNC);
	if (fd < 0) {
		con_printf("ERR %s\n", dosfs_strerror(fd));
		heap_caps_free(buf);
		return;
	}
	int32_t w = api_write(fd, buf, size);
	api_close(fd);
	heap_caps_free(buf);
	if (w != (int32_t)size)
		con_printf("ERR %s\n", w < 0 ? dosfs_strerror(w) : "short write");
	else
		con_printf("OK %08lx\n", (unsigned long)crc);
}

static void cmd_dir(const char *path)
{
	int h = api_dopen(path && *path ? path : "\\");
	if (h < 0) {
		con_printf("%s\n", dosfs_strerror(h));
		return;
	}
	p4dos_dirent_t e = { .size = sizeof(e) };
	while (api_dread(h, &e) > 0) {
		if (e.attr & P4DOS_ATTR_DIR)
			con_printf("  %-40s <DIR>\n", e.name);
		else
			con_printf("  %-40s %10llu\n", e.name, (unsigned long long)e.file_size);
	}
	api_dclose(h);
}

void monitor_run(void)
{
	con_puts("\nP4-DOS BIOS monitor. Type HELP for the commands.\n");
	char line[128];
	for (;;) {
		char cwd[64];
		api_dir_get(0, cwd, sizeof(cwd));
		con_printf("MON %s> ", cwd);
		if (con_readline(line, sizeof(line)) < 0)
			continue;
		char *argv[4] = { 0 };
		int argc = 0;
		for (char *t = strtok(line, " "); t && argc < 4; t = strtok(NULL, " "))
			argv[argc++] = t;
		if (!argc)
			continue;
		const char *c = argv[0];
		if (!strcasecmp(c, "help") || !strcmp(c, "?")) {
			con_puts("  BOOT              start the system from disk\n"
			         "  RUN file.elf      run a program\n"
			         "  DIR [path]        list a directory\n"
			         "  CD path / C: D:   change directory or drive\n"
			         "  DEL file          delete a file\n"
			         "  RECV path size    receive a file (base64) over the serial port\n"
			         "  KEYB UK|IT|US     keyboard layout\n"
			         "  SETUP             BIOS setup utility\n"
			         "  KBDINFO           keyboard / USB statistics\n"
			         "  REBOOT            restart the board\n");
		} else if (!strcasecmp(c, "boot")) {
			return;
		} else if (!strcasecmp(c, "reboot")) {
			esp_restart();
		} else if (!strcasecmp(c, "dir")) {
			cmd_dir(argv[1]);
		} else if (!strcasecmp(c, "cd") && argc > 1) {
			int r = api_dir_set(argv[1]);
			if (r < 0)
				con_printf("%s\n", dosfs_strerror(r));
		} else if (strlen(c) == 2 && c[1] == ':') {
			int r = api_drv_set(c[0]);
			if (r < 0)
				con_printf("%s\n", dosfs_strerror(r));
		} else if (!strcasecmp(c, "del") && argc > 1) {
			int r = api_unlink(argv[1]);
			if (r < 0)
				con_printf("%s\n", dosfs_strerror(r));
		} else if (!strcasecmp(c, "recv") && argc > 2) {
			con_serial_echo(false);
			cmd_recv(argv[1], strtoul(argv[2], NULL, 10));
			con_serial_echo(true);
		} else if (!strcasecmp(c, "run") && argc > 1) {
			int r = proc_exec(argv[1], argc - 1, &argv[1]);
			if (r < 0)
				con_printf("%s\n", dosfs_strerror(r));
			else
				con_printf("[exit code %d]\n", r);
		} else if (!strcasecmp(c, "kbdinfo")) {
			kbd_stats();
		} else if (!strcasecmp(c, "setup")) {
			setup_run();
		} else if (!strcasecmp(c, "keyb") && argc > 1) {
			if (kbd_set_layout(argv[1]) < 0)
				con_puts("Layouts: UK, IT, US\n");
		} else {
			con_puts("Bad command. Type HELP.\n");
		}
	}
}
