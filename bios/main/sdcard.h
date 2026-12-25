#pragma once
#include "esp_err.h"

/* Mount the microSD card on base_path (Olimex ESP32-P4-PC wiring); *out_pdrv = FatFs drive. */
esp_err_t sdcard_mount(const char *base_path, int *out_pdrv);
