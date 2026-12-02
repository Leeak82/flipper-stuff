/* Minimal esp_wifi.h stub for host-testing firmware/main/pmf_audit.c.
 * Only the types/functions the firmware references. */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    WIFI_PKT_MGMT,
    WIFI_PKT_DATA,
    WIFI_PKT_MISC
} wifi_promiscuous_pkt_type_t;

typedef struct {
    int sig_len;
    int rssi;
    int channel;
} wifi_pkt_rx_ctrl_t;

typedef struct {
    wifi_pkt_rx_ctrl_t rx_ctrl;
    uint8_t payload[0];
} wifi_promiscuous_pkt_t;

typedef struct {
    uint32_t filter_mask;
} wifi_promiscuous_filter_t;

typedef struct {
    int dummy;
} wifi_init_config_t;

#define WIFI_INIT_CONFIG_DEFAULT() \
    { 0 }

typedef enum {
    WIFI_MODE_NULL = 0
} wifi_mode_t;

typedef enum {
    WIFI_SECOND_CHAN_NONE = 0
} wifi_second_chan_t;

typedef enum {
    WIFI_STORAGE_RAM = 0
} wifi_storage_t;

#define WIFI_PROMIS_FILTER_MASK_MGMT (1u << 0)
#define WIFI_PROMIS_FILTER_MASK_DATA (1u << 1)

esp_err_t esp_wifi_init(const wifi_init_config_t* config);
esp_err_t esp_wifi_set_storage(wifi_storage_t storage);
esp_err_t esp_wifi_set_mode(wifi_mode_t mode);
esp_err_t esp_wifi_start(void);
esp_err_t esp_wifi_set_promiscuous_filter(const wifi_promiscuous_filter_t* filter);
esp_err_t esp_wifi_set_promiscuous_rx_cb(void (*cb)(void*, wifi_promiscuous_pkt_type_t));
esp_err_t esp_wifi_set_promiscuous(bool en);
esp_err_t esp_wifi_set_channel(uint8_t primary, wifi_second_chan_t second);
