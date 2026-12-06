#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>
#include "gpio.h"
#include "esphome/core/defines.h"

#include "esphome/core/time_64.h"
#include "esphome/core/time_conversion.h"

/// Address tables in ESP8266 flash must be constant-initialized: a runtime initializer would write to flash.
#if defined(USE_ESP8266) && defined(__GNUC__) && !defined(__clang__)
#define ESPHOME_FLASH_CONSTINIT constinit
#else
#define ESPHOME_FLASH_CONSTINIT
#endif

// Per-platform HAL bits (IRAM_ATTR / PROGMEM macros, in_isr_context(),
// inline yield/delay/micros/millis/millis_64 wrappers, ESP8266 progmem
// helpers) live next to each platform component as components/<platform>/hal.h
// and are dispatched here based on the active USE_* platform define. Each
// header guards its body with the matching #ifdef USE_<platform> and re-enters
// namespace esphome {} so it is safe to be re-included.
#if defined(USE_ESP32)
#include "esphome/components/esp32/hal.h"
#elif defined(USE_ESP8266)
#include "esphome/components/esp8266/hal.h"
#elif defined(USE_LIBRETINY)
#include "esphome/components/libretiny/hal.h"
#elif defined(USE_RP2)
#include "esphome/components/rp2/hal.h"
#elif defined(USE_HOST)
#include "esphome/components/host/hal.h"
#elif defined(USE_ZEPHYR)
#include "esphome/components/zephyr/hal.h"
#else
#error "hal.h: not implemented for this platform"
#endif

namespace esphome {

// Cross-platform declarations. delayMicroseconds(), arch_feed_wdt(),
// arch_get_cpu_cycle_count(), arch_init(), arch_get_cpu_freq_hz() vary
// per platform (some inline, some out-of-line) so they live in
// components/<platform>/hal.h.
void __attribute__((noreturn)) arch_restart();

#ifndef USE_ESP8266
// All non-ESP8266 platforms: PROGMEM is a no-op, so these are direct dereferences.
// ESP8266's out-of-line declarations live in components/esp8266/hal.h.
inline uint8_t progmem_read_byte(const uint8_t *addr) { return *addr; }
inline const char *progmem_read_ptr(const char *const *addr) { return *addr; }
inline uint16_t progmem_read_uint16(const uint16_t *addr) { return *addr; }
// Bulk copy out of PROGMEM. PROGMEM is a no-op everywhere except ESP8266, so a
// plain `std::memcpy` is correct and the fast path here.
inline void progmem_memcpy(void *dst, const void *src, size_t len) { std::memcpy(dst, src, len); }
#endif

/// True when progmem_load reads `T` with aligned 32-bit word loads on ESP8266 instead of `progmem_memcpy`.
template<typename T> constexpr bool progmem_word_readable() {
  return alignof(T) >= 4 && sizeof(T) % 4 == 0 && sizeof(T) <= 16;
}

/// Read the object at `src`, which may be in PROGMEM (on ESP8266 a plain read of a struct in flash faults).
/// A copy on ESP8266 and a reference to `*src` elsewhere, so bind it to `const auto &`; a function that passes
/// the result on returns `progmem_ref_t<T>`. Bytes handed to a bus or DMA need a local copy (`const T x = ...`),
/// since a reference points into flash off ESP8266.
#ifdef USE_ESP8266
template<typename T> using progmem_ref_t = T;
// Forced inline: GCC 10 otherwise emits it out of line at -Os.
template<typename T> __attribute__((always_inline)) inline T progmem_load(const T *src) {
  static_assert(std::is_trivially_copyable_v<T>, "progmem_load needs a trivially copyable type");
  static_assert(std::is_default_constructible_v<T>, "progmem_load needs a default-constructible type");
  T value;
  if constexpr (progmem_word_readable<T>()) {
    // Aligned 32-bit flash reads are safe, so a small word-aligned type skips the memcpy_P call. The empty asm
    // keeps the compiler from narrowing a word read into a byte read, which faults.
    using word_t = uint32_t __attribute__((may_alias));
    uint32_t words[sizeof(T) / 4];
    for (size_t i = 0; i < sizeof(T) / 4; i++) {
      uint32_t word = reinterpret_cast<const word_t *>(src)[i];
      __asm__("" : "+r"(word));
      words[i] = word;
    }
    __builtin_memcpy(&value, words, sizeof(T));
  } else {
    progmem_memcpy(&value, src, sizeof(T));
  }
  return value;
}
#else
template<typename T> using progmem_ref_t = const T &;
template<typename T> inline const T &progmem_load(const T *src) {
  static_assert(std::is_trivially_copyable_v<T>, "progmem_load needs a trivially copyable type");
  static_assert(std::is_default_constructible_v<T>, "progmem_load needs a default-constructible type");
  return *src;
}
#endif

}  // namespace esphome
