#pragma once
#include <cstdint>
using TickType_t = uint32_t;
using UBaseType_t = unsigned;
using BaseType_t = int;
inline constexpr BaseType_t pdPASS = 1;
inline constexpr BaseType_t pdTRUE = 1;
inline constexpr BaseType_t pdFALSE = 0;
inline constexpr TickType_t portMAX_DELAY = 0xFFFFFFFFu;
inline constexpr uint32_t configMAX_TASK_NAME_LEN = 16;
inline constexpr TickType_t pdMS_TO_TICKS(uint32_t ms) { return ms; }
inline void vTaskDelay(TickType_t /*ticks*/) {}
