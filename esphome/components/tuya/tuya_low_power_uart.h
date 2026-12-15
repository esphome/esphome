#pragma once

#include "esphome/core/defines.h"

#ifdef USE_TUYA_LOW_POWER

#include <bitset>
#include <initializer_list>

#include "tuya_low_power.h"
#include "tuya_low_power_product.h"
#include "tuya_low_power_wire_transactions.h"
#include "tuya_uart.h"

namespace esphome::tuya {

// A low_power datapoint write while it waits in the queue; a version-3 MCU gets it as CMD06
constexpr auto LP_WRITE_CMD = static_cast<TuyaCommandType>(0x09);

/// Tuya MCU controller for battery devices whose MCU wakes the module, reports and asks it to sleep again (the
/// low-power protocol, frame version 0 or 3).
class TuyaLowPowerUART final : public TuyaUARTTransport {
 public:
  TuyaLowPowerUART() : TuyaUARTTransport(LP_WRITE_CMD) {}
  void setup() override;
  void loop() override;
  void dump_config() override;
  void set_mcu_wake_pin(GPIOPin *pin) { this->mcu_wake_pin_ = pin; }
  /// Called once after boot, when the MCU's state is known and it takes writes.
  template<typename F> void add_on_mcu_ready_callback(F &&callback) {
    this->mcu_ready_callback_.add(std::forward<F>(callback));
  }

 protected:
  void dump_mcu_config_();
  void handle_command_(uint8_t command, uint8_t version, const uint8_t *buffer, size_t len) override;
  void datapoint_reported_(uint8_t datapoint_id) override;
  bool accepts_frame_version_(uint8_t version) const override;
  // A command leaves the queue when it is sent, so none waits on the wire
  bool head_on_wire_() const override { return false; }
  void process_command_queue_() override;
  bool datapoint_write_waits(uint8_t datapoint_id) const override;
  void handle_low_power_command_(uint8_t command, uint8_t version, const uint8_t *data, size_t len);
  void send_low_power_raw_command_(const TuyaCommand &command);
  void send_low_power_direct_(uint8_t command, const uint8_t *data, size_t len);
  // The list lives on the stack, so short replies need no heap
  void send_low_power_direct_(uint8_t command, std::initializer_list<uint8_t> payload) {
    this->send_low_power_direct_(command, payload.begin(), payload.size());
  }
  void send_low_power_time_(uint8_t command);
  void send_low_power_network_();
  void send_low_power_product_query_(bool direct_probe);
  void poll_low_power_product_probe_();
  void send_product_query_now_(bool direct_probe);
  void begin_mcu_wake_pulse_();
  bool mcu_wake_pulse_running_();
  void poll_low_power_v3_status_();
  void begin_low_power_product_retry_(uint32_t now);
  void poll_low_power_product_recovery_();
  void finish_low_power_sync_();

  GPIOPin *mcu_wake_pin_{nullptr};
  TuyaLowPowerSession lp_session_{};
  TuyaLowPowerWireTransactions lp_wire_{};
  CallbackManager<void()> mcu_ready_callback_{};
  uint32_t lp_product_retry_at_{0};
  uint32_t lp_product_probe_ms_{0};  // Last product query of a recovery
  uint32_t lp_v3_last_poll_ms_{0};
  uint32_t lp_mcu_wake_pulse_until_{0};
  uint32_t lp_mcu_woken_ms_{0};  // End of the last wake pulse
  uint32_t lp_mcu_heard_ms_{0};  // Last valid frame from the MCU
  uint32_t lp_write_sent_ms_{0};
  std::bitset<256> lp_unreported_writes_;  // Given up REPORT_TIMEOUT_MS after the last write was sent
  enum class ProductProbe : uint8_t { PRODUCT_PROBE_NONE, PRODUCT_PROBE_QUEUED, PRODUCT_PROBE_DIRECT };
  // A product query waiting for the wake pulse to end.
  ProductProbe lp_probe_pending_{ProductProbe::PRODUCT_PROBE_NONE};
  uint8_t lp_product_retries_{0};     // Fast CMD01 retries left before the slow ones
  uint8_t lp_mcu_wake_pulse_ms_{50};  // From the product info (mwkpt)
  uint8_t lp_network_status_{0xFF};
  bool lp_product_retry_active_{false};
  // The MCU frames with protocol version 3: status via CMD08/CMD07, writes via CMD06.
  bool lp_v3_{false};
  bool lp_v3_mode_acked_{false};
  // The MCU sent a report nobody asked for: it pushes changes, so the status poll is not needed.
  bool lp_v3_pushes_{false};
  bool lp_v3_late_reply_{false};  // A CMD06/CMD08 was given up on: the next CMD07 may be its late answer
  bool lp_mcu_wake_pulse_active_{false};
  HighFrequencyLoopRequester lp_high_freq_;  // While a wake pulse runs, so it ends on time
};

}  // namespace esphome::tuya

#endif  // USE_TUYA_LOW_POWER
