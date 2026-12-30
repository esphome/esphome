#pragma once

#include "ble_descriptor.h"
#include "esphome/components/esp32_ble/ble_uuid.h"
#include "esphome/components/bytebuffer/bytebuffer.h"
#include "esphome/core/helpers.h"

#include <memory>
#include <vector>
#include <span>
#include <utility>

#ifdef USE_ESP32

#include <esp_gap_ble_api.h>
#include <esp_gatt_defs.h>
#include <esp_gattc_api.h>
#include <esp_gatts_api.h>
#include <esp_bt_defs.h>

namespace esphome::esp32_ble_server {

using namespace esp32_ble;
using namespace bytebuffer;

class BLEService;

class BLECharacteristic final {
 public:
  BLECharacteristic(ESPBTUUID uuid, uint32_t properties, esp_gatt_perm_t permissions);
  ~BLECharacteristic();

  void set_value(ByteBuffer buffer);
  void set_value(const uint8_t *data, size_t length);
  void set_value(std::vector<uint8_t> &&buffer);
  void set_value(std::initializer_list<uint8_t> data);
  void set_value(const std::string &buffer);

  void set_broadcast_property(bool value);
  void set_indicate_property(bool value);
  void set_notify_property(bool value);
  void set_read_property(bool value);
  void set_write_property(bool value);
  void set_write_no_response_property(bool value);

  void notify();

  void do_create(BLEService *service);
  void do_delete();
  void gatts_event_handler(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t *param);

  void add_descriptor(BLEDescriptor *descriptor);
  void remove_descriptor(BLEDescriptor *descriptor);

  BLEService *get_service() { return this->service_; }
  ESPBTUUID get_uuid() { return this->uuid_; }
  std::vector<uint8_t> &get_value() { return this->value_; }
  /// Whether this connection's CCCD enables notifications or indications for this characteristic.
  bool is_subscribed(uint16_t conn_id) const {
    return conn_id < 16 && (this->subscribed_clients_ & (1u << conn_id)) != 0;
  }

  static constexpr uint32_t PROPERTY_READ = 1 << 0;
  static constexpr uint32_t PROPERTY_WRITE = 1 << 1;
  static constexpr uint32_t PROPERTY_NOTIFY = 1 << 2;
  static constexpr uint32_t PROPERTY_BROADCAST = 1 << 3;
  static constexpr uint32_t PROPERTY_INDICATE = 1 << 4;
  static constexpr uint32_t PROPERTY_WRITE_NR = 1 << 5;

  bool is_created();
  bool is_failed();

  template<typename F> void on_write(F &&callback) {
    replace_callback(this->get_callbacks_().on_write, std::forward<F>(callback));
  }
  template<typename F> void on_read(F &&callback) {
    replace_callback(this->get_callbacks_().on_read, std::forward<F>(callback));
  }
  void clear_on_read() {
    if (this->callbacks_ != nullptr) {
      this->callbacks_->on_read.free_if_boxed();
      this->callbacks_->on_read = {};
    }
  }
  /// Connection id the read callback gets when no client is reading.
  static constexpr uint16_t NO_CONNECTION = 0xFFFF;
  /// Lets the read callback update the value before a notify, unless no client is subscribed.
  void refresh_value() {
    if (this->subscribed_clients_ != 0)
      this->call_on_read_(NO_CONNECTION);
  }

 protected:
  BLEService *service_{};
  ESPBTUUID uuid_;
  esp_gatt_char_prop_t properties_;

  enum State : uint8_t {
    FAILED = 0x00,
    INIT,
    CREATING,
    CREATING_DEPENDENTS,
    CREATED,
  } state_{INIT};

  uint16_t handle_{0xFFFF};

  std::vector<uint8_t> value_;
  BLEDescriptor *descriptors_{nullptr};

  void set_property_bit_(esp_gatt_char_prop_t bit, bool value);

  struct Callbacks {
    Callback<void(std::span<const uint8_t>, uint16_t)> on_write{};
    Callback<void(uint16_t)> on_read{};
    ~Callbacks() {
      this->on_write.free_if_boxed();
      this->on_read.free_if_boxed();
    }
  };
  Callbacks &get_callbacks_() {
    if (this->callbacks_ == nullptr)
      this->callbacks_ = std::make_unique<Callbacks>();
    return *this->callbacks_;
  }
  void call_on_read_(uint16_t conn_id);
  void call_on_write_(uint16_t conn_id);

  // Allocated when one is set, as most characteristics use neither
  std::unique_ptr<Callbacks> callbacks_;

  // One bit per connection id, the stack's link index (at most 10 links)
  uint16_t subscribed_clients_{0};
  esp_gatt_perm_t permissions_;
};

}  // namespace esphome::esp32_ble_server

#endif
