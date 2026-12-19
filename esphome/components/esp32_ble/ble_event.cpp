#include "esphome/core/defines.h"
#include "ble_event.h"

#ifdef USE_ESP32_BLE_WORD_ONLY_EVENTS

#include <algorithm>
#include <cstddef>

#include "esphome/core/word_access.h"

namespace esphome::esp32_ble {

namespace {
// event_ fills the words before type_; type_ and the padding after it are the tail
constexpr size_t UNION_WORDS = offsetof(BLEEvent, type_) / sizeof(uint32_t);
constexpr size_t TAIL_WORDS = BLEEventWords::WORDS - UNION_WORDS;
// A scan result's header words hold gap_event and every field before ble_adv, the lengths included
constexpr size_t SCAN_DATA_OFFSET = offsetof(BLEEvent, event_.gap.scan_result.ble_adv);
constexpr size_t HEADER_WORDS = (SCAN_DATA_OFFSET + sizeof(uint32_t) - 1) / sizeof(uint32_t);

static_assert(offsetof(BLEEvent, event_) == 0 && sizeof(BLEEvent::event_) <= UNION_WORDS * sizeof(uint32_t),
              "event_ must fill the words before type_");
static_assert(offsetof(BLEEvent, event_.gap.scan_result.adv_data_len) < SCAN_DATA_OFFSET &&
                  offsetof(BLEEvent, event_.gap.scan_result.scan_rsp_len) < SCAN_DATA_OFFSET &&
                  offsetof(BLEEvent, event_.gap.scan_result.search_evt) < SCAN_DATA_OFFSET,
              "the scan result lengths must come before ble_adv");
static_assert(SCAN_DATA_OFFSET + sizeof(BLEScanResult::ble_adv) <= UNION_WORDS * sizeof(uint32_t),
              "a full scan result must fit the union words");

uint32_t *words_of(BLEEvent *event) { return reinterpret_cast<uint32_t *>(event); }

// Leading words of event_ a pooled copy carries: a scan result's only up to its data, every other event's all
__attribute__((always_inline)) inline size_t union_words(const BLEEvent &event) {
  if (event.type_ != BLEEvent::GAP || event.event_.gap.gap_event != ESP_GAP_BLE_SCAN_RESULT_EVT)
    return UNION_WORDS;
  const auto &scan = event.event_.gap.scan_result;
  const size_t bytes = SCAN_DATA_OFFSET + scan.adv_data_len + scan.scan_rsp_len;
  // Never past the union, even if the stack reported more than ble_adv holds
  return std::min((bytes + sizeof(uint32_t) - 1) / sizeof(uint32_t), UNION_WORDS);
}
}  // namespace

// Out of line so the unrolled copies are not repeated at every queue site; they run for every queued event
BLEEvent::BLEEvent(const BLEEventWords &pooled) {
  // type_ and the scan result lengths first: they say how many more words to copy
  word_copy_out(words_of(this) + UNION_WORDS, pooled.words + UNION_WORDS, TAIL_WORDS);
  word_copy_out(this, pooled.words, HEADER_WORDS);
  word_copy_out(words_of(this) + HEADER_WORDS, pooled.words + HEADER_WORDS, union_words(*this) - HEADER_WORDS);
  this->rebind_inline_data_();
}

void BLEEvent::move_to(BLEEventWords &pooled) {
  word_copy_in(pooled.words, this, union_words(*this));
  word_copy_in(pooled.words + UNION_WORDS, words_of(this) + UNION_WORDS, TAIL_WORDS);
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
