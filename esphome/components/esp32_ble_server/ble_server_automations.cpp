#include "ble_server_automations.h"

#ifdef USE_ESP32

// Interface to interact with ESPHome automations and triggers
namespace esphome::esp32_ble_server::esp32_ble_server_automations {

using namespace esp32_ble;

#ifdef USE_ESP32_BLE_SERVER_SET_VALUE_ACTION
bool BLECharacteristicSetValueActionManager::set_listener(BLECharacteristic *characteristic, const void *owner,
                                                          std::function<void()> &&pre_notify_listener) {
  for (auto &entry : this->listeners_) {
    if (entry.characteristic == characteristic) {
      if (entry.owner == owner)
        return false;
      entry.owner = owner;
      entry.pre_notify_listener = std::move(pre_notify_listener);
      return true;
    }
  }
  this->listeners_.push_back({characteristic, owner, std::move(pre_notify_listener)});
  return true;
}
#endif

}  // namespace esphome::esp32_ble_server::esp32_ble_server_automations

#endif
