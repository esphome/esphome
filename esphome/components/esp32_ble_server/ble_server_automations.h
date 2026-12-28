#pragma once

#include "ble_server.h"
#include "ble_characteristic.h"
#include "ble_descriptor.h"

#include "esphome/core/automation.h"

#include <optional>
#include <tuple>
#include <type_traits>

#ifdef USE_ESP32

// Interface to interact with ESPHome actions and triggers
namespace esphome::esp32_ble_server::esp32_ble_server_automations {

using namespace esp32_ble;

/// Sets a characteristic or descriptor value from a constant flash table or a lambda's vector.
// Not TemplatableBytes::visit, which would copy the lambda's vector instead of moving it into the value.
template<typename T, typename V, typename... Xs> void apply_value(T *target, const V &value, Xs &&...x) {
  if (value.is_static()) {
    target->set_value(value.data(), value.size());
  } else {
    target->set_value(value.value(x...));
  }
}

#ifdef USE_ESP32_BLE_SERVER_SET_VALUE_ACTION
template<typename... Ts> class BLECharacteristicSetValueAction final : public Action<Ts...> {
 public:
  BLECharacteristicSetValueAction(BLECharacteristic *characteristic) : parent_(characteristic) {}
  TEMPLATABLE_BYTES(buffer)
  void play(const Ts &...x) override {
    this->args_.emplace(x...);
    this->update_();
    // The last action to run provides the value for later reads and notifies
    this->parent_->on_read([this](uint16_t id) { this->update_(); });
  }

 protected:
  void update_() {
    // Not const, for triggers passing args by reference (e.g. climate on_control's ClimateCall&). See #17142.
    std::apply([this](auto &...x) { apply_value(this->parent_, this->buffer_, x...); }, *this->args_);
  }

  BLECharacteristic *parent_;
  // Arguments of the last run
  std::optional<std::tuple<std::decay_t<Ts>...>> args_;
};
#endif  // USE_ESP32_BLE_SERVER_SET_VALUE_ACTION

#ifdef USE_ESP32_BLE_SERVER_NOTIFY_ACTION
template<typename... Ts> class BLECharacteristicNotifyAction final : public Action<Ts...> {
 public:
  BLECharacteristicNotifyAction(BLECharacteristic *characteristic) : parent_(characteristic) {}
  void play(const Ts &...x) override {
    this->parent_->refresh_value();
    this->parent_->notify();
  }

 protected:
  BLECharacteristic *parent_;
};
#endif  // USE_ESP32_BLE_SERVER_NOTIFY_ACTION

#ifdef USE_ESP32_BLE_SERVER_DESCRIPTOR_SET_VALUE_ACTION
template<typename... Ts> class BLEDescriptorSetValueAction final : public Action<Ts...> {
 public:
  BLEDescriptorSetValueAction(BLEDescriptor *descriptor) : parent_(descriptor) {}
  TEMPLATABLE_BYTES(buffer)
  void play(const Ts &...x) override { apply_value(this->parent_, this->buffer_, x...); }

 protected:
  BLEDescriptor *parent_;
};
#endif  // USE_ESP32_BLE_SERVER_DESCRIPTOR_SET_VALUE_ACTION

}  // namespace esphome::esp32_ble_server::esp32_ble_server_automations

#endif
