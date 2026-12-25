/*
 * USB flash drive (USB Mass Storage, Bulk-Only Transport + SCSI) as a FAT filesystem.
 *
 * Runs on TinyUSB's host stack (components/tinyusb_host), so it coexists with the TinyUSB
 * HID code used for keyboards behind the Olimex ESP32-P4-PC's onboard hub.
 *
 * Usage:
 *     usb_msc_config_t cfg = USB_MSC_CONFIG_DEFAULT();
 *     usb_msc_init(&cfg);            // starts the USB host too, unless cfg.start_host = false
 *     usb_msc_mount("/usb", 8);      // may be called before a drive is plugged in
 *     ... fopen("/usb/file.bin", "rb") ...
 *
 * Hot plug: the mount stays registered across unplug/replug. While no drive is present,
 * file operations fail with EIO; when a drive is plugged in again, FatFs remounts it on the
 * next access. Files that were open when the drive was removed become invalid: close them.
 *
 * Only one drive (LUN 0), FAT12/16/32 (ESP-IDF's FatFs has no exFAT), up to 2 TB.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
	USB_MSC_EVENT_CONNECTED,      /* drive enumerated and ready (capacity known) */
	USB_MSC_EVENT_DISCONNECTED,   /* drive removed */
} usb_msc_event_t;

/* Called from the usb_msc task: keep it short, do not do file I/O in it. */
typedef void (*usb_msc_event_cb_t)(usb_msc_event_t event, void *user_ctx);

typedef struct {
	bool start_host;              /* true: bring up PHY, hub and TinyUSB task here.
	                                 false: the application already runs tuh_task(). */
	int host_task_core;           /* core for the TinyUSB task (start_host only) */
	int host_task_priority;
	usb_msc_event_cb_t event_cb;  /* optional */
	void *user_ctx;
} usb_msc_config_t;

#define USB_MSC_CONFIG_DEFAULT() { \
	.start_host = true, .host_task_core = 0, .host_task_priority = 5, \
	.event_cb = NULL, .user_ctx = NULL }

typedef struct {
	uint16_t vid, pid;
	char vendor[9];               /* SCSI INQUIRY strings, trimmed */
	char product[17];
	char revision[5];
	uint32_t block_count;
	uint32_t block_size;
} usb_msc_info_t;

esp_err_t usb_msc_init(const usb_msc_config_t *config);

/* Register the FAT filesystem at base_path (e.g. "/usb"). Mounts immediately if a drive
 * is connected, otherwise lazily on first access after one is plugged in. */
esp_err_t usb_msc_mount(const char *base_path, size_t max_files);
esp_err_t usb_msc_unmount(void);

bool usb_msc_is_connected(void);
bool usb_msc_is_mounted(void);

/* Block until a drive is connected and ready, or timeout. */
bool usb_msc_wait_connected(uint32_t timeout_ms);

esp_err_t usb_msc_get_info(usb_msc_info_t *info);

/* FatFs drive number of the mounted volume (for f_* calls with "N:"), or -1. */
int usb_msc_fat_drive(void);

#ifdef __cplusplus
}
#endif
