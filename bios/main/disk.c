/*
 * Drives: C: = microSD card (mounted once at boot), D: = USB flash drive (hot plug).
 * File access goes straight to FatFs with "N:" drive prefixes (dosfs.c); the VFS mounts
 * (/C, /D) exist too, for BIOS code that prefers stdio.
 */
#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "ff.h"
#include "usb_msc.h"
#include "sdcard.h"
#include "bios.h"

static const char *TAG = "disk";

static int s_sd_pdrv = -1;

void disk_init(void)
{
	int pdrv = -1;
	if (sdcard_mount("/C", &pdrv) == ESP_OK)
		s_sd_pdrv = pdrv;

	/* The USB host itself is started by kbd_init() (keyboard and drive share TinyUSB) */
	usb_msc_config_t cfg = USB_MSC_CONFIG_DEFAULT();
	cfg.start_host = false;
	ESP_ERROR_CHECK(usb_msc_init(&cfg));
	ESP_ERROR_CHECK(usb_msc_mount("/D", 8));
}

void disk_wait_usb(uint32_t ms)
{
	usb_msc_wait_connected(ms);
}

int disk_fat_drive(int letter)
{
	if (letter == 'C')
		return s_sd_pdrv;
	if (letter == 'D')
		return usb_msc_is_connected() ? usb_msc_fat_drive() : -1;
	return -1;
}

bool disk_present(int letter)
{
	return disk_fat_drive(letter) >= 0;
}

int disk_info(int letter, p4dos_drive_info_t *info)
{
	if (!info || info->size < sizeof(p4dos_drive_info_t))
		return -22;
	memset(((uint8_t *)info) + 4, 0, sizeof(*info) - 4);
	const int pdrv = disk_fat_drive(letter);
	if (pdrv < 0)
		return letter == 'C' || letter == 'D' ? -19 : -19;   /* -ENODEV */
	char drv[3] = { (char)('0' + pdrv), ':', 0 };
	DWORD free_clusters = 0;
	FATFS *fs = NULL;
	FRESULT fr = f_getfree(drv, &free_clusters, &fs);
	if (fr != FR_OK)
		return dosfs_errno(fr);
#if FF_MAX_SS != FF_MIN_SS
	const uint64_t ss = fs->ssize;
#else
	const uint64_t ss = FF_MAX_SS;
#endif
	info->present = 1;
	info->total_bytes = (uint64_t)(fs->n_fatent - 2) * fs->csize * ss;
	info->free_bytes = (uint64_t)free_clusters * fs->csize * ss;
	strcpy(info->fs_type, fs->fs_type == FS_FAT12 ? "FAT12" : fs->fs_type == FS_FAT16 ? "FAT16" : "FAT32");
	char label[24] = { 0 };
	if (f_getlabel(drv, label, NULL) == FR_OK) {
		snprintf(info->label, sizeof(info->label), "%.15s", label);
	}
	(void)TAG;
	return 0;
}
