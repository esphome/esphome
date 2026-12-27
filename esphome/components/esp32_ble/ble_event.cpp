#include "esphome/core/defines.h"
#include "ble_event.h"

#ifdef USE_ESP32_BLE_WORD_ONLY_EVENTS

#include <algorithm>
#include <cstddef>

#include "esphome/core/word_access.h"

namespace esphome::esp32_ble {

namespace {
using GattcEvent = decltype(BLEEvent::event_.gattc);
using GattsEvent = decltype(BLEEvent::event_.gatts);

// The variable payload is always the last member, so the words a pooled copy needs are one leading range
static_assert(offsetof(GattcEvent, data) + sizeof(GattcEvent::data) == sizeof(GattcEvent),
              "GATTC data must be the last member");
static_assert(offsetof(GattsEvent, data) + sizeof(GattsEvent::data) == sizeof(GattsEvent),
              "GATTS data must be the last member");
static_assert(offsetof(BLEScanResult, ble_adv) + sizeof(BLEScanResult::ble_adv) == sizeof(BLEScanResult),
              "ble_adv must be the last member");
// type_ and the stored count are in word 0, which the copy out reads first
static_assert(offsetof(BLEEvent, type_) < sizeof(uint32_t) && offsetof(BLEEvent, pooled_words_) < sizeof(uint32_t),
              "type_ and pooled_words_ must be in the first word");

constexpr size_t SCAN_DATA_OFFSET = offsetof(BLEEvent, event_.gap.scan_result.ble_adv);
constexpr size_t GATTC_DATA_OFFSET = offsetof(BLEEvent, event_.gattc.data);
constexpr size_t GATTS_DATA_OFFSET = offsetof(BLEEvent, event_.gatts.data);
// The advertisement goes word by word from the stack's buffer into the pool
static_assert(SCAN_DATA_OFFSET % sizeof(uint32_t) == 0, "ble_adv must start on a word boundary");
static_assert(offsetof(esp_ble_gap_cb_param_t, scan_rst.ble_adv) % sizeof(uint32_t) == 0,
              "the stack's ble_adv must start on a word boundary");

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
    // No more than ble_adv holds, so the copy in never reads past the stack's buffer
    bytes = SCAN_DATA_OFFSET + std::min<size_t>(scan.adv_data_len + scan.scan_rsp_len, sizeof(scan.ble_adv));
  } else {
    bytes = event.type_ == BLEEvent::GATTC ? gatt_bytes(event.event_.gattc, GATTC_DATA_OFFSET)
                                           : gatt_bytes(event.event_.gatts, GATTS_DATA_OFFSET);
  }
  // Never past the event, even if the stack reported more than the data holds
  return std::min((bytes + sizeof(uint32_t) - 1) / sizeof(uint32_t), BLEEventWords::WORDS);
}

// Point an inline GATT event's value at this copy's inline data
template<typename Gatt, typename Slot> void point_value_at_inline(Gatt &gatt, const Slot &slot) {
  if (gatt.is_inline && slot.value != nullptr)
    *slot.value = gatt.data.inline_data;
}
}  // namespace

// Out of line so the unrolled copies are not repeated at every queue site; they run for every queued event
BLEEvent::BLEEvent(const BLEEventWords &pooled) {
  // Word 0 holds type_ and the count of words the copy in stored
  word_store(this, word_load(pooled.words));
  word_copy(words_of(this) + 1, pooled.words + 1, this->pooled_words_ - 1);
  if (this->type_ != GAP)
    this->rebind_inline_data_();
}

void BLEEvent::move_to(BLEEventWords &pooled) {
  this->pooled_words_ = used_words(*this);
  word_copy(pooled.words, this, this->pooled_words_);
  // The pooled event owns the heap data now; GAP events release nothing
  this->type_ = GAP;
}

void BLEEvent::pool_gap_event(BLEEventWords &pooled, esp_gap_ble_cb_event_t e, esp_ble_gap_cb_param_t *p) {
  BLEEvent built(e, p);
  if (e != ESP_GAP_BLE_SCAN_RESULT_EVT || p == nullptr) {
    built.move_to(pooled);
    return;
  }
  // The header from the built event, the advertisement straight from the stack's buffer; the round up to a word
  // reads the fields after it there
  built.pooled_words_ = used_words(built);
  constexpr size_t header_words = SCAN_DATA_OFFSET / sizeof(uint32_t);
  word_copy(pooled.words, &built, header_words);
  word_copy(pooled.words + header_words, p->scan_rst.ble_adv, built.pooled_words_ - header_words);
}

void BLEEvent::rebind_inline_data_() {
  if (this->type_ == GATTC) {
    point_value_at_inline(this->event_.gattc,
                          gattc_value_slot(this->event_.gattc.gattc_event, this->event_.gattc.gattc_param));
  } else if (this->type_ == GATTS) {
    point_value_at_inline(this->event_.gatts,
                          gatts_value_slot(this->event_.gatts.gatts_event, this->event_.gatts.gatts_param));
  }
}

}  // namespace esphome::esp32_ble

#endif  // USE_ESP32_BLE_WORD_ONLY_EVENTS
