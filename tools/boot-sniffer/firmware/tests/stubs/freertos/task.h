/* Minimal FreeRTOS task.h stub for host-testing. */
#pragma once

#include "freertos/FreeRTOS.h"

void vTaskDelay(TickType_t xTicksToDelay);
BaseType_t xTaskCreate(TaskFunction_t pvTaskCode, const char* const pcName,
                       configSTACK_DEPTH_TYPE usStackDepth,
                       void* const pvParameters, UBaseType_t uxPriority,
                       TaskHandle_t* const pxCreatedTask);
