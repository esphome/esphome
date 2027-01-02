#pragma once

#include <cstdint>

#include "esphome/core/log.h"

namespace esphome::emontx {

/// How a flash ended. FAILED_UNTOUCHED: before the first erase, so this attempt left the flash as it was.
enum class FlashResult : uint8_t {
  FLASH_RESULT_SUCCEEDED,
  FLASH_RESULT_FAILED_UNTOUCHED,
  FLASH_RESULT_FAILED_ERASED,
};

/// What a failed flash logs.
inline const LogString *flash_failure_message(FlashResult result) {
  if (result == FlashResult::FLASH_RESULT_FAILED_UNTOUCHED)
    return LOG_STR("Firmware flash FAILED before erasing; this attempt changed nothing on the emonTx.");
  return LOG_STR("Firmware flash FAILED. The emonTx may have no working firmware now: flash it again.");
}

}  // namespace esphome::emontx
