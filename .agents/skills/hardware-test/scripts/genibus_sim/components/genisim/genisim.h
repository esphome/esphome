#pragma once

#include <cstdint>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include <esp_gap_ble_api.h>
#include <esp_gatts_api.h>

namespace esphome::genisim {

// Fault modes, switched over the API
enum Mode : int {
  MODE_NORMAL = 0,
  MODE_NO_REPLY = 1,
  MODE_BAD_CRC = 2,
  MODE_MALFORMED = 3,
  MODE_REJECT_PAIR = 4,
  MODE_CCCD_NEVER = 5,
  MODE_CCCD_DELAY = 6,
  MODE_DROP_MID = 7,
  MODE_LATE = 8,
  MODE_LATE2 = 9,
};

class GeniSim : public Component {
 public:
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::AFTER_BLUETOOTH; }

  // count: how many requests (or connections, for pairing/CCCD modes) the fault applies to; 0 = until changed
  void set_mode(int mode, int count);
  void cycle(int hold_ms);
  void wipe_bonds();
  void set_chunk(int size, int gap_ms);
  void stats();

  void on_gap(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param);
  void on_gatts(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if, esp_ble_gatts_cb_param_t *param);

 protected:
  bool take_fault_(int mode);
  void handle_request_();
  void start_adv_();

  Mutex lock_;
  int mode_{MODE_NORMAL};
  int mode_count_{0};
  esp_gatt_if_t gatts_if_{ESP_GATT_IF_NONE};
  uint16_t handles_[4]{};
  uint16_t conn_id_{0};
  esp_bd_addr_t remote_{};
  bool connected_{false};
  bool encrypted_{false};
  bool notify_on_{false};
  bool advertising_{false};
  bool adv_ready_{false};
  uint32_t adv_hold_until_{0};

  uint8_t rx_[300]{};
  uint16_t rx_len_{0};
  uint16_t rx_writes_{0};
  uint8_t wsz_[16]{};

  uint8_t reply_[300]{};
  uint16_t reply_len_{0};
  uint16_t reply_off_{0};
  uint16_t reply_notifies_{0};
  uint32_t reply_due_{0};
  bool reply_pending_{false};
  bool drop_mid_{false};
  bool staged_{false};
  bool queued_pending_{false};
  uint8_t held_[300]{};
  uint16_t held_len_{0};
  uint8_t queued_[300]{};
  uint16_t queued_len_{0};

  bool cccd_pending_{false};
  uint32_t cccd_due_{0};
  uint32_t cccd_trans_{0};
  uint16_t cccd_conn_{0};

  int chunk_size_{8};
  int chunk_gap_ms_{15};

  uint32_t n_req_{0};
  uint32_t n_reply_{0};
  uint32_t n_conn_{0};
  uint32_t n_pair_ok_{0};
  uint32_t n_pair_fail_{0};
  uint32_t n_fault_{0};
  uint32_t n_unenc_{0};
  uint32_t last_stats_{0};
};

}  // namespace esphome::genisim
