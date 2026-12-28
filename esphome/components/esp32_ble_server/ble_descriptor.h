#pragma once

#include "esphome/components/esp32_ble/ble_uuid.h"
#include "esphome/components/bytebuffer/bytebuffer.h"

#ifdef USE_ESP32

#include <esp_gatt_defs.h>
#include <esp_gatts_api.h>
#include <span>
#include <functional>
#include <memory>

namespace esphome::esp32_ble_server {

using namespace esp32_ble;
using namespace bytebuffer;

class BLECharacteristic;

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

  void gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t *param);

  bool is_created() { return this->state_ == CREATED; }
  bool is_creating() const { return this->state_ == CREATING || this->state_ == CREATING_CHANGED; }
  bool is_failed() { return this->state_ == FAILED; }

  // Direct callback registration - only allocates when callback is set
  void on_write(std::function<void(std::span<const uint8_t>, uint16_t)> &&callback) {
    this->on_write_callback_ =
        std::make_unique<std::function<void(std::span<const uint8_t>, uint16_t)>>(std::move(callback));
  }

 protected:
  /// Give the value to the Bluetooth stack, which answers reads from its own copy. Empty without the set_value action.
  void publish_value_();

  BLECharacteristic *characteristic_{nullptr};
  ESPBTUUID uuid_;
  uint16_t handle_{0xFFFF};

  esp_attr_value_t value_{};

  std::unique_ptr<std::function<void(std::span<const uint8_t>, uint16_t)>> on_write_callback_;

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
