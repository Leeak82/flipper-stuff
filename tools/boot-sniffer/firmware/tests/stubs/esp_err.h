/* Minimal esp_err.h stub for host-testing. */
#pragma once

typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERROR_CHECK(x) \
    do {                   \
        esp_err_t __err = (x); \
        (void)__err;       \
    } while(0)
