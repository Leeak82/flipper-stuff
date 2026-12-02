/* Minimal driver/uart.h stub for host-testing. */
#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#define UART_NUM_0 0

esp_err_t uart_driver_install(int uart_num, int rx_buffer_size, int tx_buffer_size,
                              int queue_size, void* uart_queue, int intr_alloc_flags);
int uart_read_bytes(int uart_num, uint8_t* buf, uint32_t length, TickType_t ticks_to_wait);
