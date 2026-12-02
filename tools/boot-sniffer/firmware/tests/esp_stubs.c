/* Stub definitions for the ESP-IDF / FreeRTOS functions referenced by
 * firmware/main/pmf_audit.c. The host test never runs the scheduler or
 * the radio; these exist only so the real firmware TU links. */
#include <stdint.h>
#include <stddef.h>

#include "freertos/FreeRTOS.h"
#include "esp_err.h"
#include "esp_wifi.h"

SemaphoreHandle_t xSemaphoreCreateMutex(void) {
    return (SemaphoreHandle_t)1;
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t xSemaphore, TickType_t xBlockTime) {
    (void)xSemaphore;
    (void)xBlockTime;
    return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t xSemaphore) {
    (void)xSemaphore;
    return pdTRUE;
}

void vTaskDelay(TickType_t xTicksToDelay) {
    (void)xTicksToDelay;
}

BaseType_t xTaskCreate(TaskFunction_t pvTaskCode, const char* const pcName,
                       configSTACK_DEPTH_TYPE usStackDepth,
                       void* const pvParameters, UBaseType_t uxPriority,
                       TaskHandle_t* const pxCreatedTask) {
    (void)pvTaskCode;
    (void)pcName;
    (void)usStackDepth;
    (void)pvParameters;
    (void)uxPriority;
    (void)pxCreatedTask;
    return pdPASS;
}

void esp_log_level_set(const char* tag, int level) {
    (void)tag;
    (void)level;
}

esp_err_t nvs_flash_init(void) {
    return ESP_OK;
}

esp_err_t nvs_flash_erase(void) {
    return ESP_OK;
}

esp_err_t esp_netif_init(void) {
    return ESP_OK;
}

esp_err_t esp_event_loop_create_default(void) {
    return ESP_OK;
}

esp_err_t esp_wifi_init(const wifi_init_config_t* config) {
    (void)config;
    return ESP_OK;
}

esp_err_t esp_wifi_set_storage(wifi_storage_t storage) {
    (void)storage;
    return ESP_OK;
}

esp_err_t esp_wifi_set_mode(wifi_mode_t mode) {
    (void)mode;
    return ESP_OK;
}

esp_err_t esp_wifi_start(void) {
    return ESP_OK;
}

esp_err_t esp_wifi_set_promiscuous_filter(const wifi_promiscuous_filter_t* filter) {
    (void)filter;
    return ESP_OK;
}

esp_err_t esp_wifi_set_promiscuous_rx_cb(void (*cb)(void*, wifi_promiscuous_pkt_type_t)) {
    (void)cb;
    return ESP_OK;
}

esp_err_t esp_wifi_set_promiscuous(bool en) {
    (void)en;
    return ESP_OK;
}

esp_err_t esp_wifi_set_channel(uint8_t primary, wifi_second_chan_t second) {
    (void)primary;
    (void)second;
    return ESP_OK;
}

esp_err_t uart_driver_install(int uart_num, int rx_buffer_size, int tx_buffer_size,
                              int queue_size, void* uart_queue, int intr_alloc_flags) {
    (void)uart_num;
    (void)rx_buffer_size;
    (void)tx_buffer_size;
    (void)queue_size;
    (void)uart_queue;
    (void)intr_alloc_flags;
    return ESP_OK;
}

int uart_read_bytes(int uart_num, uint8_t* buf, uint32_t length, TickType_t ticks_to_wait) {
    (void)uart_num;
    (void)buf;
    (void)length;
    (void)ticks_to_wait;
    return 0;
}
