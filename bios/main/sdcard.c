/*
 * microSD card on the Olimex ESP32-P4-PC (same procedure as ESP32_QUAKE2).
 * Uses the local esp_driver_sdmmc copy with a 500 ms data timeout: IDF 6.1's
 * fixed 100 ms made random sector reads fail now and then on this board.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"
#include "diskio_sdmmc.h"
#include "sdcard.h"

static const char *TAG = "sdcard";

/* The microSD supply is switched by a load switch on GPIO45 (active low). */
#define SD_PWR_GPIO     45
#define SD_PWR_ON_LEVEL 0

esp_err_t sdcard_mount(const char *base_path, int *out_pdrv)
{
	gpio_config_t pwr_cfg = {
		.pin_bit_mask = 1ULL << SD_PWR_GPIO,
		.mode = GPIO_MODE_OUTPUT,
	};
	gpio_config(&pwr_cfg);
	/* Short power cycle only: a long one made the card's inrush trip the brownout detector. */
	gpio_set_level(SD_PWR_GPIO, !SD_PWR_ON_LEVEL);
	vTaskDelay(pdMS_TO_TICKS(50));
	gpio_set_level(SD_PWR_GPIO, SD_PWR_ON_LEVEL);
	vTaskDelay(pdMS_TO_TICKS(100));

	esp_vfs_fat_sdmmc_mount_config_t mount_config = {
		.format_if_mount_failed = false,
		.max_files = 4,
		.allocation_unit_size = 64 * 1024,
	};

	sdmmc_host_t host = SDMMC_HOST_DEFAULT();
	host.slot = SDMMC_HOST_SLOT_0;
	host.max_freq_khz = SDMMC_FREQ_DEFAULT;   /* 20 MHz, as in ESP32_QUAKE2 */

	sd_pwr_ctrl_ldo_config_t ldo_config = { .ldo_chan_id = 4 };
	sd_pwr_ctrl_handle_t pwr_ctrl_handle = NULL;
	esp_err_t ret = sd_pwr_ctrl_new_on_chip_ldo(&ldo_config, &pwr_ctrl_handle);
	if (ret != ESP_OK) {
		ESP_LOGE(TAG, "on-chip LDO power control: %s", esp_err_to_name(ret));
		return ret;
	}
	host.pwr_ctrl_handle = pwr_ctrl_handle;

	/* Slot 0 IOMUX: CLK 43, CMD 44, D0-D3 39-42; external pull-ups on the board */
	sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
	slot_config.width = 4;

	static sdmmc_card_t *card;
	ret = esp_vfs_fat_sdmmc_mount(base_path, &host, &slot_config, &mount_config, &card);
	if (ret == ESP_OK) {
		*out_pdrv = ff_diskio_get_pdrv_card(card);
		ESP_LOGI(TAG, "mounted on %s: %s, %llu MB", base_path, card->cid.name,
		         ((unsigned long long)card->csd.capacity) * card->csd.sector_size / (1024 * 1024));
	} else
		ESP_LOGE(TAG, "mount failed: %s", esp_err_to_name(ret));
	return ret;
}
