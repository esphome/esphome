#include "esphome/core/defines.h"
#include "ble_event.h"

#ifdef USE_ESP32_BLE_WORD_ONLY_EVENTS

#include <algorithm>
#include <cstddef>

#include "esphome/core/word_access.h"

namespace esphome::esp32_ble {

namespace {
// A scan result's header words hold type_, gap_event and every field before ble_adv, the lengths included
constexpr size_t SCAN_DATA_OFFSET = offsetof(BLEEvent, event_.gap.scan_result.ble_adv);
constexpr size_t HEADER_WORDS = SCAN_DATA_OFFSET / sizeof(uint32_t);

static_assert(offsetof(BLEEvent, type_) == 0 && offsetof(BLEEvent, event_.gap.gap_event) < SCAN_DATA_OFFSET,
              "type_ and gap_event must come before the scan result data");
static_assert(offsetof(BLEEvent, event_.gap.scan_result.adv_data_len) < SCAN_DATA_OFFSET &&
                  offsetof(BLEEvent, event_.gap.scan_result.scan_rsp_len) < SCAN_DATA_OFFSET &&
                  offsetof(BLEEvent, event_.gap.scan_result.search_evt) < SCAN_DATA_OFFSET,
              "the scan result lengths must come before ble_adv");
static_assert(SCAN_DATA_OFFSET % sizeof(uint32_t) == 0, "ble_adv must start on a word boundary");
static_assert(SCAN_DATA_OFFSET + sizeof(BLEScanResult::ble_adv) <= sizeof(BLEEvent),
              "a full scan result must fit the event");

// GATT events: every field before the data, so the count of data words can be read once these are copied
constexpr size_t GATTC_DATA_OFFSET = offsetof(BLEEvent, event_.gattc.data);
constexpr size_t GATTS_DATA_OFFSET = offsetof(BLEEvent, event_.gatts.data);
constexpr size_t GATT_FIELD_WORDS = (std::max(GATTC_DATA_OFFSET, GATTS_DATA_OFFSET) + 3) / sizeof(uint32_t);

static_assert(offsetof(BLEEvent, event_.gattc.data_len) < GATTC_DATA_OFFSET &&
                  offsetof(BLEEvent, event_.gattc.gattc_if) < GATTC_DATA_OFFSET &&
                  offsetof(BLEEvent, event_.gattc.is_inline) < GATTC_DATA_OFFSET &&
                  GATTC_DATA_OFFSET + sizeof(BLEEvent::event_.gattc.data) <= sizeof(BLEEvent),
              "the GATTC fields must come before its data");
static_assert(offsetof(BLEEvent, event_.gatts.data_len) < GATTS_DATA_OFFSET &&
                  offsetof(BLEEvent, event_.gatts.gatts_if) < GATTS_DATA_OFFSET &&
                  offsetof(BLEEvent, event_.gatts.is_inline) < GATTS_DATA_OFFSET &&
                  GATTS_DATA_OFFSET + sizeof(BLEEvent::event_.gatts.data) <= sizeof(BLEEvent),
              "the GATTS fields must come before its data");
static_assert(HEADER_WORDS <= GATT_FIELD_WORDS, "the GATT fields start after the header words");

uint32_t *words_of(BLEEvent *event) { return reinterpret_cast<uint32_t *>(event); }

// Bytes up to the end of a GATT event's data: the inline bytes it holds, or else the heap pointer
template<typename Gatt> __attribute__((always_inline)) inline size_t gatt_bytes(const Gatt &gatt, size_t data_offset) {
  return data_offset + (gatt.is_inline ? gatt.data_len : sizeof(gatt.data.heap_data));
}

// Leading words a pooled copy carries: a scan result's and a GATT event's only up to their data, every other
// event's all of them
__attribute__((always_inline)) inline size_t used_words(const BLEEvent &event) {
  size_t bytes;
  if (event.type_ == BLEEvent::GAP) {
    if (event.event_.gap.gap_event != ESP_GAP_BLE_SCAN_RESULT_EVT)
      return BLEEventWords::WORDS;
    const auto &scan = event.event_.gap.scan_result;
    bytes = SCAN_DATA_OFFSET + scan.adv_data_len + scan.scan_rsp_len;
  } else {
    bytes = event.type_ == BLEEvent::GATTC ? gatt_bytes(event.event_.gattc, GATTC_DATA_OFFSET)
                                           : gatt_bytes(event.event_.gatts, GATTS_DATA_OFFSET);
    // The copy out reads the fields of either GATT type before counting
    bytes = std::max(bytes, GATT_FIELD_WORDS * sizeof(uint32_t));
  }
  // Never past the event, even if the stack reported more than the data holds
  return std::min((bytes + sizeof(uint32_t) - 1) / sizeof(uint32_t), BLEEventWords::WORDS);
}
}  // namespace

// Out of line so the unrolled copies are not repeated at every queue site; they run for every queued event
BLEEvent::BLEEvent(const BLEEventWords &pooled) {
  // The header first: type_ and the scan result lengths say how many more words to copy
  word_copy(this, pooled.words, HEADER_WORDS);
  if (this->type_ != GAP) {
    // A GATT event's lengths sit after the header, with the rest of its fields
    word_copy(words_of(this) + HEADER_WORDS, pooled.words + HEADER_WORDS, GATT_FIELD_WORDS - HEADER_WORDS);
    word_copy(words_of(this) + GATT_FIELD_WORDS, pooled.words + GATT_FIELD_WORDS, used_words(*this) - GATT_FIELD_WORDS);
    this->rebind_inline_data_();
    return;
  }
  word_copy(words_of(this) + HEADER_WORDS, pooled.words + HEADER_WORDS, used_words(*this) - HEADER_WORDS);
}

void BLEEvent::move_to(BLEEventWords &pooled) {
  word_copy(pooled.words, this, used_words(*this));
  // The pooled event owns the heap data now; GAP events release nothing
  this->type_ = GAP;
}

void BLEEvent::rebind_inline_data_() {
  if (this->type_ == GATTC && this->event_.gattc.is_inline) {
    auto &gattc = this->event_.gattc;
    if (uint8_t **value = gattc_value_slot(gattc.gattc_event, gattc.gattc_param).value; value != nullptr)
      *value = gattc.data.inline_data;
  } else if (this->type_ == GATTS && this->event_.gatts.is_inline) {
    auto &gatts = this->event_.gatts;
    if (uint8_t **value = gatts_value_slot(gatts.gatts_event, gatts.gatts_param).value; value != nullptr)
      *value = gatts.data.inline_data;
  }
}

}  // namespace esphome::esp32_ble

#endif  // USE_ESP32_BLE_WORD_ONLY_EVENTS
