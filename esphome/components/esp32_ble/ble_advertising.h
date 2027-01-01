#pragma once

#include "esphome/core/defines.h"
#include "ble_uuid.h"

#include <array>
#include <functional>
#include <span>
#include <vector>

#ifdef USE_ESP32
#ifdef USE_ESP32_BLE_ADVERTISING

#include <esp_gap_ble_api.h>

namespace esphome::esp32_ble {

class BLEAdvertising {
 public:
  BLEAdvertising(uint32_t advertising_cycle_time);

  void loop();

  void add_service_uuid(ESPBTUUID uuid);
  void remove_service_uuid(ESPBTUUID uuid);
  void set_manufacturer_data(const std::vector<uint8_t> &data);
  void set_appearance(uint16_t appearance) { this->appearance_ = appearance; }
  void set_service_data(const std::vector<uint8_t> &data);
  void set_service_data(std::span<const uint8_t> data);
  void set_include_name(bool include_name) { this->include_name_in_adv_ = include_name; }
  /// Give `uuid` and the service data the advertising packet; the rest moves to the scan response.
  void set_priority_uuid(ESPBTUUID uuid) { this->priority_uuid_ = uuid; }
  void clear_priority_uuid() { this->priority_uuid_ = {}; }
  void register_raw_advertisement_callback(std::function<void(bool)> &&callback);
  /// Whether the services advertisement takes a turn in the rotation with the raw
  /// advertisements. Off, only the raw ones (e.g. a beacon) are sent.
  void set_advertise_services(bool advertise) { this->advertise_services_ = advertise; }

  void start();
  void stop();
  /// Send from the next loop(): a burst of refreshes becomes one send instead of flooding the Bluetooth task queue.
  void request_start() { this->start_pending_ = true; }
  void cancel_start() { this->start_pending_ = false; }
  bool is_start_pending() const { return this->start_pending_; }

 protected:
  // An element longer than this never fits in a 31 byte packet
  static constexpr size_t MAX_DATA_LEN = 29;

  esp_err_t services_advertisement_();
  /// Whether the standard advertisement has anything to offer (services, data, appearance, name in the packet,
  /// or the connectable advertising a BLE server with its own services needs) and advertise_services is on.
  /// When it has not, raw advertisements (e.g. an iBeacon) get the air to themselves instead of alternating with
  /// an empty one every advertising_cycle_time.
  bool has_services_() const {
    // advertise_services: false leaves the standard advertisement out whatever it holds
#ifdef USE_ESP32_BLE_SERVER_ADVERTISING
    return this->advertise_services_;
#else
    return this->advertise_services_ &&
           (!this->advertising_uuids_.empty() || this->service_data_len_ > 0 || this->manufacturer_data_len_ > 0 ||
            this->appearance_ != 0 || this->include_name_in_adv_);
#endif
  }
  /// Slots taking turns on air: the standard advertisement (if it has anything) and each raw one.
  size_t slot_count_() const { return this->raw_advertisements_callbacks_.size() + (this->has_services_() ? 1 : 0); }

  esp_ble_adv_params_t advertising_params_;
  std::vector<ESPBTUUID> advertising_uuids_;

  std::vector<std::function<void(bool)>> raw_advertisements_callbacks_;

  const uint32_t advertising_cycle_time_;
  uint32_t last_advertisement_time_{0};
  std::array<uint8_t, MAX_DATA_LEN> manufacturer_data_;
  std::array<uint8_t, MAX_DATA_LEN> service_data_;
  ESPBTUUID priority_uuid_;  // unset when no service has priority
  uint16_t appearance_{0};
  int8_t current_adv_index_{-1};  // -1 means standard scan response
  uint8_t manufacturer_data_len_{0};
  uint8_t service_data_len_{0};
  bool include_name_in_adv_{false};
  bool advertise_services_{true};
  bool start_pending_{false};
};

}  // namespace esphome::esp32_ble

#endif  // USE_ESP32_BLE_ADVERTISING
#endif  // USE_ESP32
