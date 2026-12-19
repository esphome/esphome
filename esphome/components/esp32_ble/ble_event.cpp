#include "esphome/core/defines.h"
#include "ble_event.h"

#ifdef USE_ESP32_BLE_WORD_ONLY_EVENTS

#include "esphome/core/word_access.h"

namespace esphome::esp32_ble {

// The event's own storage, seen as words without breaking aliasing rules
using AliasWord = uint32_t __attribute__((may_alias));

// Out of line, one copy loop each (a zero-overhead hardware loop on Xtensa): they run for every queued event
BLEEvent::BLEEvent(const BLEEventWords &pooled) {
  auto *dst = reinterpret_cast<AliasWord *>(this);
  for (size_t i = 0; i < BLEEventWords::WORDS; i++)
    dst[i] = word_load(&pooled.words[i]);
  this->rebind_inline_data_();
}

void BLEEvent::move_to(BLEEventWords &pooled) {
  const auto *src = reinterpret_cast<const AliasWord *>(this);
  for (size_t i = 0; i < BLEEventWords::WORDS; i++)
    word_store(&pooled.words[i], src[i]);
  // The pooled event owns the heap data now; GAP events release nothing
  this->type_ = GAP;
}

void BLEEvent::rebind_inline_data_() {
  if (this->type_ == GATTC && this->event_.gattc.is_inline) {
    auto &param = this->event_.gattc.gattc_param;
    switch (this->event_.gattc.gattc_event) {
      case ESP_GATTC_NOTIFY_EVT:
        param.notify.value = this->event_.gattc.data.inline_data;
        break;
      case ESP_GATTC_READ_CHAR_EVT:
      case ESP_GATTC_READ_DESCR_EVT:
        param.read.value = this->event_.gattc.data.inline_data;
        break;
      default:
        break;
    }
  } else if (this->type_ == GATTS && this->event_.gatts.is_inline &&
             this->event_.gatts.gatts_event == ESP_GATTS_WRITE_EVT) {
    this->event_.gatts.gatts_param.write.value = this->event_.gatts.data.inline_data;
  }
}

}  // namespace esphome::esp32_ble

#endif  // USE_ESP32_BLE_WORD_ONLY_EVENTS
