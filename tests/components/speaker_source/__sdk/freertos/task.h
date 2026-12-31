#pragma once

#include "FreeRTOS.h"

using TaskHandle_t = void *;
using TaskFunction_t = void (*)(void *);
using StackType_t = uint8_t;
struct StaticTask_t {};
inline constexpr BaseType_t tskNO_AFFINITY = 0x7FFFFFFF;
inline void vTaskSuspend(TaskHandle_t) {}
inline void vTaskResume(TaskHandle_t) {}
inline void vTaskDelete(TaskHandle_t) {}
