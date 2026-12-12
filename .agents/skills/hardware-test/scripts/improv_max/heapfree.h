#pragma once
#ifdef USE_ESP8266
#include <Esp.h>
#include <HardwareSerial.h>
static inline uint32_t hw_free_heap() { return ESP.getFreeHeap(); }
static inline int hw_rx_size() { return (int) Serial.getRxBufferSize(); }
static inline bool hw_rx_overrun() { return Serial.hasOverrun(); }
#elif defined(USE_RP2)
#include <Arduino.h>
static inline uint32_t hw_free_heap() { return rp2040.getFreeHeap(); }
#ifdef ESPHOME_LOGGER_CONSOLE_RX_BUFFER_SIZE
static inline int hw_rx_size() { return ESPHOME_LOGGER_CONSOLE_RX_BUFFER_SIZE; }
#else
static inline int hw_rx_size() { return 32; }
#endif
static inline bool hw_rx_overrun() { return Serial1.overflow(); }
#else
#include <esp_heap_caps.h>
static inline uint32_t hw_free_heap() { return heap_caps_get_free_size(MALLOC_CAP_INTERNAL); }
static inline int hw_rx_size() { return -1; }
static inline bool hw_rx_overrun() { return false; }
#endif
