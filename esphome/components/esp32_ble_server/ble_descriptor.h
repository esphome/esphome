#pragma once

#include "esphome/components/esp32_ble/ble_uuid.h"
#include "esphome/components/bytebuffer/bytebuffer.h"
#include "esphome/core/helpers.h"

#ifdef USE_ESP32

#include <esp_gatt_defs.h>
#include <esp_gatts_api.h>
#include <span>
#include <utility>

namespace esphome::esp32_ble_server {

using namespace esp32_ble;
using namespace bytebuffer;

class BLECharacteristic;

/// Store a callable in a slot whose owner frees it with free_if_boxed(). One that captures only `this` needs no heap.
template<typename... Ts, typename F> void replace_callback(Callback<void(Ts...)> &slot, F &&callback) {
  using CallbackType = Callback<void(Ts...)>;
  slot.free_if_boxed();
  if constexpr (CallbackType::template fits_inline<F>()) {
    slot = CallbackType::create(std::forward<F>(callback));
  } else {
    slot = CallbackType::create_boxed(std::forward<F>(callback));
  }
}

// Base class for BLE descriptors
class BLEDescriptor {
 public:
  BLEDescriptor(ESPBTUUID uuid, uint16_t max_len = 100, bool read = true, bool write = true);
  BLEDescriptor(ESPBTUUID uuid, uint16_t max_len, esp_gatt_perm_t permissions);
  virtual ~BLEDescriptor();
  void do_create(BLECharacteristic *characteristic);
  /// The stack dropped its copy of the value; the next do_create() hands it over again.
  void do_delete() { this->state_ = INIT; }
  ESPBTUUID get_uuid() const { return this->uuid_; }

  void set_value(const uint8_t *data, size_t length);
  void set_value(std::vector<uint8_t> &&buffer);
  void set_value(std::initializer_list<uint8_t> data);
  void set_value(ByteBuffer buffer) { this->set_value(buffer.get_data()); }

  void gatts_event_handler(esp_gatts_cb_event_t event, esp_ble_gatts_cb_param_t *param,
                           BLECharacteristic *characteristic);

  bool is_created() { return this->state_ == CREATED; }
  bool is_creating() const { return this->state_ == CREATING || this->state_ == CREATING_CHANGED; }
  bool is_failed() { return this->state_ == FAILED; }

  template<typename F> void on_write(F &&callback) {
    replace_callback(this->on_write_callback_, std::forward<F>(callback));
  }

 protected:
  /// Give the value to the Bluetooth stack, which answers reads from its own copy. Empty without the set_value action.
  void publish_value_();

  friend class BLECharacteristic;
  BLEDescriptor *next_{nullptr};  // In the characteristic's list
  ESPBTUUID uuid_;
  uint16_t handle_{0xFFFF};

  esp_attr_value_t value_{};

  Callback<void(std::span<const uint8_t>, uint16_t)> on_write_callback_{};

  esp_gatt_perm_t permissions_;

  enum State : uint8_t {
    FAILED = 0x00,
    INIT,
    CREATING,
    CREATING_CHANGED,  // set_value() ran after do_create()
    CREATED,
  } state_{INIT};
};

}  // namespace esphome::esp32_ble_server

#endif
