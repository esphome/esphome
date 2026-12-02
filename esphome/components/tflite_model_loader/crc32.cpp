#include "crc32.h"

#ifdef USE_TFLITE_MICRO_HELPER
#include <cinttypes>
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::tflite_model_loader {

ESPHOME_LOG_TAG(TAG, "tflite_model_loader");

bool verify_model_crc(const uint8_t *model_data, size_t length, uint32_t expected_crc) {
  if (expected_crc == 0) {
    ESP_LOGD(TAG, "No expected CRC32 provided, skipping verification");
    return true;
  }
  if (model_data == nullptr) {
    ESP_LOGE(TAG, "Model data pointer is NULL, cannot verify CRC32");
    return false;
  }

  // The CRC32 (IEEE 802.3) code generation computes with zlib.crc32().
  const uint32_t crc = crc32(0, model_data, length);
  if (crc != expected_crc) {
    ESP_LOGE(TAG, "Model CRC32 mismatch: expected 0x%08" PRIX32 ", got 0x%08" PRIX32, expected_crc, crc);
    return false;
  }
  ESP_LOGD(TAG, "Model CRC32 verified: 0x%08" PRIX32, crc);
  return true;
}

}  // namespace esphome::tflite_model_loader

#endif  // USE_TFLITE_MICRO_HELPER
