/*
 * TinyUSB host bring-up on the Olimex ESP32-P4-PC (same procedure as MiniMAME-P4's
 * usb_hid.c): UTMI PHY from ESP-IDF, TinyUSB drives the DWC2 high-speed controller
 * (TinyUSB root port 1), onboard hub held in reset (GPIO21, active low) during init.
 *
 * Projects that already run tuh_task() (e.g. for HID) set start_host = false.
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_private/usb_phy.h"
#include "tusb.h"
#include "usb_msc_priv.h"

static const char *TAG = "usb_msc_host";

#define USB_RHPORT       1
#define HUB_RESET_GPIO   21
#define HUB_RESET_MS     10

static SemaphoreHandle_t s_started;
static bool s_ok;

static void usb_host_task(void *arg)
{
	(void)arg;
	const gpio_config_t io = {
		.pin_bit_mask = 1ULL << HUB_RESET_GPIO,
		.mode = GPIO_MODE_OUTPUT,
	};
	gpio_config(&io);
	gpio_set_level(HUB_RESET_GPIO, 0);

	usb_phy_config_t phy = {
		.controller = USB_PHY_CTRL_OTG,
		.target = USB_PHY_TARGET_UTMI,
		.otg_mode = USB_OTG_MODE_HOST,
		.otg_speed = USB_PHY_SPEED_UNDEFINED,
	};
	usb_phy_handle_t phy_hdl = NULL;
	esp_err_t err = usb_new_phy(&phy, &phy_hdl);
	if (err != ESP_OK) {
		ESP_LOGE(TAG, "usb_new_phy failed: %s", esp_err_to_name(err));
		xSemaphoreGive(s_started);
		vTaskDelete(NULL);
	}

	const tusb_rhport_init_t rh = { .role = TUSB_ROLE_HOST, .speed = TUSB_SPEED_HIGH };
	if (!tuh_rhport_init(USB_RHPORT, &rh)) {
		ESP_LOGE(TAG, "tuh_rhport_init failed");
		usb_del_phy(phy_hdl);
		xSemaphoreGive(s_started);
		vTaskDelete(NULL);
	}

	vTaskDelay(pdMS_TO_TICKS(HUB_RESET_MS));
	gpio_set_level(HUB_RESET_GPIO, 1);
	ESP_LOGI(TAG, "TinyUSB host started");
	s_ok = true;
	xSemaphoreGive(s_started);

	for (;;)
		tuh_task();
}

esp_err_t usb_msc_host_start(int core, int priority)
{
	s_started = xSemaphoreCreateBinary();
	if (!s_started)
		return ESP_ERR_NO_MEM;
	if (xTaskCreatePinnedToCore(usb_host_task, "tusb_host", 4096, NULL, priority, NULL, core) != pdPASS)
		return ESP_ERR_NO_MEM;
	xSemaphoreTake(s_started, portMAX_DELAY);
	vSemaphoreDelete(s_started);
	return s_ok ? ESP_OK : ESP_FAIL;
}
