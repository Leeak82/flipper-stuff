/* Minimal FreeRTOS stub for host-testing firmware/main/pmf_audit.c.
 * Only the types/macros the firmware actually uses. NOT a FreeRTOS
 * implementation — the test never runs the scheduler. */
#pragma once

#include <stdint.h>

typedef void* SemaphoreHandle_t;
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef unsigned int UBaseType_t;
typedef void (*TaskFunction_t)(void*);
typedef void* TaskHandle_t;
typedef uint32_t configSTACK_DEPTH_TYPE;

#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdFAIL 0
#define portMAX_DELAY ((TickType_t)0xffffffffUL)
#define pdMS_TO_TICKS(x) ((TickType_t)(x))
