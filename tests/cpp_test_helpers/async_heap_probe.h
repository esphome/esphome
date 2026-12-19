#pragma once

// Counts heap allocations for the async fold heap tests through AddressSanitizer's malloc hooks, as in
// modbus/heap_probe_test.cpp. AddressSanitizer takes only five hook pairs per binary and every test links into one,
// so the async heap tests share this one pair.

#include <atomic>
#include <cstddef>

#ifndef __has_feature
#define __has_feature(x) 0
#endif
#if defined(__SANITIZE_ADDRESS__) || __has_feature(address_sanitizer)
#define ASYNC_HEAP_PROBE_HAS_ASAN
extern "C" int __sanitizer_install_malloc_and_free_hooks(void (*malloc_hook)(const volatile void *, size_t),
                                                         void (*free_hook)(const volatile void *));
#endif

namespace esphome::testing::async_heap {

inline std::atomic<size_t> &allocations() {
  static std::atomic<size_t> count{0};
  return count;
}
inline void malloc_hook(const volatile void * /*ptr*/, size_t /*size*/) { allocations()++; }
inline void free_hook(const volatile void * /*ptr*/) {}

#ifdef ASYNC_HEAP_PROBE_HAS_ASAN
inline constexpr bool AVAILABLE = true;
/// Installs the shared hooks once; false if AddressSanitizer refused them (more than five pairs in the binary).
inline bool install() {
  static const bool installed = __sanitizer_install_malloc_and_free_hooks(malloc_hook, free_hook) != 0;
  return installed;
}
#else
inline constexpr bool AVAILABLE = false;
inline bool install() { return false; }
#endif

}  // namespace esphome::testing::async_heap
