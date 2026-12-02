/* Minimal nvs_flash.h stub for host-testing. */
#pragma once

#include "esp_err.h"

#define ESP_ERR_NVS_NO_FREE_PAGES 0x1101
#define ESP_ERR_NVS_NEW_VERSION_FOUND 0x1102

esp_err_t nvs_flash_init(void);
esp_err_t nvs_flash_erase(void);
