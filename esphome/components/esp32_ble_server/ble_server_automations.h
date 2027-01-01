#pragma once

#include "ble_server.h"
#include "ble_characteristic.h"
#include "ble_descriptor.h"

#include "esphome/core/automation.h"

#include <memory>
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

template<typename... Ts> class BLECharacteristicSetValueAction final : public Action<Ts...> {
 public:
  BLECharacteristicSetValueAction(BLECharacteristic *characteristic) : parent_(characteristic) {}
  TEMPLATABLE_BYTES(buffer)
  void play(const Ts &...x) override {
    // With the original arguments, as the lambda may change a referenced one (climate on_control's ClimateCall&)
    apply_value(this->parent_, this->buffer_, x...);
    // The last action to run decides later reads and notifies: a constant stays as set, a lambda runs again
    if (this->buffer_.is_static()) {
      this->parent_->clear_on_read();
      return;
    }
    if constexpr (sizeof...(Ts) != 0)
      this->keep_args_(x...);
    this->parent_->on_read([this](uint16_t id) { this->update_(); });
  }

 protected:
  using Args = std::tuple<stored_trigger_arg_t<Ts>...>;
  struct NoArgs {};

  void keep_args_(const Ts &...x) {
    // Assigning reuses the memory of a string or vector argument
    if constexpr (requires { *this->args_ = std::tie(x...); }) {
      if (this->args_ != nullptr) {
        *this->args_ = std::tie(x...);
        return;
      }
    }
    this->args_ = std::make_unique<Args>(x...);
  }

  // Only for a lambda
  void update_() {
    if constexpr (sizeof...(Ts) == 0) {
      this->parent_->set_value(this->buffer_.value());
    } else {
      // Not const, for a lambda that takes a non-const reference. See #17142.
      std::apply([this](auto &...x) { this->parent_->set_value(this->buffer_.value(x...)); }, *this->args_);
    }
  }

  BLECharacteristic *parent_;
  // Arguments of the last run, only for a lambda
  [[no_unique_address]] std::conditional_t<sizeof...(Ts) != 0, std::unique_ptr<Args>, NoArgs> args_;
};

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
