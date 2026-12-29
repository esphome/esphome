#pragma once
#include "esphome/core/component.h"
#include "esphome/components/ble_client/ble_client.h"

namespace esphome::notelog {

// Client-side GATT event log: search complete, notify registrations, notifications and write results by handle.
class NoteLog : public Component, public ble_client::BLEClientNode {
 public:
  void gattc_event_handler(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                           esp_ble_gattc_cb_param_t *param) override;
};

}  // namespace esphome::notelog
