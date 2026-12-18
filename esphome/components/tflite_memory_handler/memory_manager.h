#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TFLITE_MICRO_HELPER

#include <cstddef>
#include <cstdint>
#include "esphome/core/helpers.h"

namespace esphome::tflite_memory_handler {

class MemoryManager {
 public:
  struct AllocationResult {
    /// Freed back to the heap it was taken from by RAMDeleter.
    RAMUniquePtr<uint8_t[]> data;
    size_t actual_size{0};

    // Source of allocation for logging / diagnostics
    bool from_psram{false};

    operator bool() const { return static_cast<bool>(data); }

    /// @brief Release the arena and reset the reported size.
    void reset() {
      this->data.reset();
      this->actual_size = 0;
      this->from_psram = false;
    }
  };

  /// @param prefer_internal Try internal RAM first, for speed, then the arena_location heap.
  [[nodiscard]] static AllocationResult allocate_tensor_arena(size_t requested_size, bool prefer_internal = false);
  static void report_memory_status(size_t requested_size, size_t allocated_size, size_t peak_usage, size_t model_size);

  /**
   * @brief Check if PSRAM (SPIRAM) is available on this device.
   * @return true if PSRAM is present and has non-zero total size.
   */
  static bool has_psram();
};

}  // namespace esphome::tflite_memory_handler

#endif  // USE_TFLITE_MICRO_HELPER
