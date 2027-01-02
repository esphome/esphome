// The ble_client.ble_write action: a node on the platform-neutral interface,
// so one implementation serves both engines (the esp32 bridge and the
// neutral engine).

#pragma once

#include "esphome/core/defines.h"

#ifdef USE_BLE_CLIENT_GATT_NODES

#include <tuple>
#include <vector>

// One of the two engine headers resolves per build.
#include "ble_client.h"
#include "ble_client_gatt.h"
#include "ble_client_node.h"
#include "esphome/core/automation.h"

namespace esphome::ble_client {

/// The part of the write action that does not depend on the automation's arguments.
class BLEClientWriteNode : public BLEClientNode {
 public:
  explicit BLEClientWriteNode(BLEClient *ble_client) { ble_client->register_gatt_node(this); }

  void set_service_uuid16(uint16_t uuid) { this->service_uuid_ = ble_device_base::ESPBTUUID::from_uint16(uuid); }
  void set_service_uuid32(uint32_t uuid) { this->service_uuid_ = ble_device_base::ESPBTUUID::from_uint32(uuid); }
  void set_service_uuid128(uint8_t *uuid) { this->service_uuid_ = ble_device_base::ESPBTUUID::from_raw(uuid); }

  void set_char_uuid16(uint16_t uuid) { this->char_uuid_ = ble_device_base::ESPBTUUID::from_uint16(uuid); }
  void set_char_uuid32(uint32_t uuid) { this->char_uuid_ = ble_device_base::ESPBTUUID::from_uint32(uuid); }
  void set_char_uuid128(uint8_t *uuid) { this->char_uuid_ = ble_device_base::ESPBTUUID::from_raw(uuid); }

  /// Initiate the write; the completion arrives in on_write_result.
  bool write(const uint8_t *data, size_t len);

  void on_connected() override;

 protected:
  /// Whether a write result completes this action's write.
  bool take_write_result_(uint16_t handle, int error);

  ble_device_base::ESPBTUUID service_uuid_;
  ble_device_base::ESPBTUUID char_uuid_;
  uint16_t char_handle_{0};  // 0 = not resolved
  bool write_response_{false};
};

template<typename... Ts> class BLEClientWriteAction final : public Action<Ts...>, public BLEClientWriteNode {
 public:
  using BLEClientWriteNode::BLEClientWriteNode;

  void set_value_template(std::vector<uint8_t> (*func)(Ts...)) {
    this->value_.func = func;
    this->len_ = -1;  // Sentinel value indicates template mode
  }

  // Store pointer to static data in flash (no RAM copy)
  void set_value_simple(const uint8_t *data, size_t len) {
    this->value_.data = data;
    this->len_ = len;  // Length >= 0 indicates static mode
  }

  void play(const Ts &...x) override {}

  void play_complex(const Ts &...x) override {
    this->num_running_++;
    this->var_ = std::make_tuple(x...);

    bool result;
    if (this->len_ >= 0) {
      result = this->write(this->value_.data, this->len_);
    } else {
      std::vector<uint8_t> value = this->value_.func(x...);
      result = this->write(value.data(), value.size());
    }

    // on write failure, continue the automation chain rather than stopping so
    // that e.g. disconnect can work.
    if (!result)
      this->play_next_(x...);
  }

  void on_disconnected() override {
    this->char_handle_ = 0;
    if (this->num_running_ != 0)
      this->stop_complex();
  }

  void on_write_result(uint16_t handle, int error) override {
    if (this->num_running_ != 0 && this->take_write_result_(handle, error))
      this->parent()->run_later([this]() { this->play_next_tuple_(this->var_); });
  }

 private:
  ssize_t len_{-1};  // -1 = template mode, >=0 = static mode with length
  union Value {
    std::vector<uint8_t> (*func)(Ts...);  // Function pointer (stateless lambdas)
    const uint8_t *data;                  // Pointer to static data in flash
  } value_;
  std::tuple<Ts...> var_{};
};

}  // namespace esphome::ble_client

#endif  // USE_BLE_CLIENT_GATT_NODES
