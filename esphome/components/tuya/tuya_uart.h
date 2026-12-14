#pragma once

#include <bitset>
#include <cinttypes>
#include <memory>
#include <vector>

#include "tuya.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/frame_reader.h"
#include "esphome/core/helpers.h"

#ifdef USE_TUYA_LOW_POWER
#include <initializer_list>
#include "tuya_low_power.h"
#include "tuya_low_power_product.h"
#include "tuya_low_power_wire_transactions.h"
#endif  // USE_TUYA_LOW_POWER

#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/time.h"
#endif

namespace esphome::tuya {

// Longest frame accepted, as in Tasmota; keeps the reader's positions 8 bit
static constexpr size_t MAX_FRAME_SIZE = 255;

// 55 AA, version, command, payload length (2, BE), payload, checksum
using TuyaLength = PayloadLengthU16BE<LengthField{.offset = 4, .trailer = 1}>;
void warn_too_long(size_t len);
using TuyaFrame = FrameFormat<FrameHeader<0x55, 0xAA>, TuyaLength, WarnIfLongerThan<MAX_FRAME_SIZE, warn_too_long>>;

enum class TuyaCommandType : uint8_t {
  HEARTBEAT = 0x00,
  PRODUCT_QUERY = 0x01,
  CONF_QUERY = 0x02,
  WIFI_STATE = 0x03,
  WIFI_RESET = 0x04,
  WIFI_SELECT = 0x05,
  DATAPOINT_DELIVER = 0x06,
  DATAPOINT_REPORT_ASYNC = 0x07,
  DATAPOINT_QUERY = 0x08,
  GMT_TIME_QUERY = 0x0C,
  WIFI_TEST = 0x0E,
  LOCAL_TIME_QUERY = 0x1C,
  DATAPOINT_REPORT_SYNC = 0x22,
  DATAPOINT_REPORT_ACK = 0x23,
  WIFI_RSSI = 0x24,
  VACUUM_MAP_UPLOAD = 0x28,
  GET_NETWORK_STATUS = 0x2B,
  EXTENDED_SERVICES = 0x34,
};

enum class TuyaExtendedServicesCommandType : uint8_t {
  RESET_NOTIFICATION = 0x04,
  MODULE_RESET = 0x05,
  UPDATE_IN_PROGRESS = 0x0A,
};

enum class TuyaInitState : uint8_t {
  INIT_HEARTBEAT = 0x00,
  INIT_PRODUCT,
  INIT_CONF,
  INIT_WIFI,
  INIT_DATAPOINT,
  INIT_DONE,
};

struct TuyaCommand {
  TuyaCommandType cmd;
  std::vector<uint8_t> payload;
  bool forced{false};  // a datapoint write that no newer write replaces
};

#ifdef USE_TUYA_LOW_POWER
// A low_power datapoint write while it waits in the queue; a version-3 MCU gets it as CMD06
constexpr auto LP_WRITE_CMD = static_cast<TuyaCommandType>(0x09);
#endif
// Size of the datapoint entry at the start of a report, 0 for one that handle_datapoints_ stops at
size_t report_entry_size(const uint8_t *buffer, size_t len);

#ifdef USE_TUYA_MCU_WATCHDOG
namespace testing {
class TuyaWatchdogTest;
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
class TuyaResetTest;
#endif
}  // namespace testing
#endif

/// Tuya MCU controller connected over UART (the standard Tuya serial protocol).
class TuyaUART final : public Tuya, public uart::UARTDevice {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  void set_status_pin(InternalGPIOPin *status_pin) { this->status_pin_ = status_pin; }
#ifdef USE_TUYA_LOW_POWER
  void set_low_power() { this->low_power_ = true; }
  void set_mcu_wake_pin(GPIOPin *pin) { this->mcu_wake_pin_ = pin; }
  /// Called once after boot, when the MCU's state is known and it takes writes.
  template<typename F> void add_on_mcu_ready_callback(F &&callback) {
    this->mcu_ready_callback_.add(std::forward<F>(callback));
  }
#endif  // USE_TUYA_LOW_POWER
  void set_heartbeat(bool heartbeat) { this->heartbeat_ = heartbeat; }
  void set_datapoint_ack(bool datapoint_ack) { this->datapoint_ack_ = datapoint_ack; }
#ifdef USE_TUYA_MCU_WATCHDOG
  void set_mcu_watchdog(uint8_t missed_heartbeats) { this->watchdog_missed_heartbeats_ = missed_heartbeats; }
#endif
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
  /// Time TX is held low to reset the MCU instead of a reboot.
  void set_mcu_watchdog_reset(uint32_t reset_time) { this->watchdog_reset_time_ = reset_time; }
#endif
  TuyaInitState get_init_state();
#ifdef USE_TIME
  void set_time_id(time::RealTimeClock *time_id) { this->time_id_ = time_id; }
  void set_force_time_sync(bool force_time_sync) { this->force_time_sync_ = force_time_sync; }
#endif

 protected:
  void dump_mcu_config_();
  /// Returns false for a frame that fails the checksum
  bool handle_frame_(const uint8_t *frame, size_t len);
  void handle_datapoints_(const uint8_t *buffer, size_t len, bool ack);

  void handle_command_(uint8_t command, uint8_t version, const uint8_t *buffer, size_t len);
#ifdef USE_TUYA_LOW_POWER
  // Entry points called from the standard Tuya code paths in tuya_uart.cpp.
  void setup_low_power_();
  void loop_low_power_();
  void handle_low_power_frame_(uint8_t command, uint8_t version, const uint8_t *buffer, size_t len);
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
  void process_low_power_queue_();
  void begin_low_power_product_retry_(uint32_t now);
  void poll_low_power_product_recovery_();
  void finish_low_power_sync_();
#endif  // USE_TUYA_LOW_POWER
  /// The command of a queued datapoint write
  TuyaCommandType datapoint_write_cmd_() const {
#ifdef USE_TUYA_LOW_POWER
    if (this->low_power_)
      return LP_WRITE_CMD;
#endif
    return TuyaCommandType::DATAPOINT_DELIVER;
  }
  void send_raw_command_(const TuyaCommand &command);
  void send_frame_(TuyaCommandType cmd, const uint8_t *payload, size_t len);
  /// Whether the first queued command is written and waits for its reply or its second send
  bool head_on_wire_() const;
  void process_command_queue_();
  void send_command_(TuyaCommand command);
  void send_empty_command_(TuyaCommandType command);
  void send_datapoint_command(uint8_t datapoint_id, TuyaDatapointType datapoint_type, const uint8_t *data,
                              size_t len) override;
  void send_datapoint_write(uint8_t datapoint_id, TuyaDatapointType datapoint_type, const uint8_t *data, size_t len,
                            bool forced) override;
  bool datapoint_write_waits(uint8_t datapoint_id) const override;
  /// Sends the last value the MCU reported for this datapoint to its listeners again
  void republish_datapoint_(uint8_t datapoint_id);
  void set_status_pin_();
  void schedule_heartbeat_(uint32_t delay);
  void set_heartbeat_interval_(uint32_t interval);
  void send_heartbeat_();
  void retry_init_();
  void start_init_retry_();
  void log_init_failure_();
  void clear_warning_();
  void start_network_status_();
  void send_wifi_status_();
  void resend_wifi_status_();
  uint8_t get_wifi_status_code_();
  uint8_t get_wifi_rssi_();

#ifdef USE_TUYA_MCU_WATCHDOG
  // clang-tidy compiles the host tests without USE_HOST, so the friend is not under it
  friend class testing::TuyaWatchdogTest;
  void note_missed_heartbeat_();
  uint8_t watchdog_missed_heartbeats_{0};
  uint8_t heartbeat_misses_{0};        // unanswered heartbeats, less one per two answered in a row at the first send
  uint8_t heartbeat_answers_{0};       // heartbeats in a row answered at the first send, 0 or 1
  bool unarmed_misses_logged_{false};  // count reached before the working mode reply, logged once
#endif
  bool heartbeat_missed_{false};  // unanswered heartbeat logged, until the next reply
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
  // clang-tidy compiles the host tests without USE_HOST, so the friend is unconditional
  friend class testing::TuyaResetTest;
  void start_tx_break_();
  void end_tx_break_();
  uint32_t watchdog_reset_time_{0};  // 0 = reboot
  uint32_t tx_break_start_{0};
  uint32_t mcu_resets_{0};
  bool tx_break_active_{false};
  bool tx_break_unconfirmed_{false};    // no heartbeat answered in time since the last reset
  bool tx_break_held_{false};           // the same, and a later skipped reset does not end it
  bool empty_heartbeat_logged_{false};  // a reply without a status byte left the reset unconfirmed
  uint8_t tx_break_failures_{0};        // resets in a row, skipped ones included, without such an answer
#endif
#ifdef USE_TIME
  void register_local_time_sync_callback_();
  void check_force_time_sync_();
  void send_local_time_(bool periodic = false);
  void send_gmt_time_();
  time::RealTimeClock *time_id_{nullptr};
  bool force_time_sync_{false};
  uint8_t last_force_time_sync_minute_{0xFF};  // 0xFF: no minute seen yet
  bool time_sync_callback_registered_{false};
  bool gmt_time_sync_callback_registered_{false};
#endif
#ifdef USE_TUYA_LOW_POWER
  GPIOPin *mcu_wake_pin_{nullptr};
  TuyaLowPowerSession lp_session_{};
  TuyaLowPowerWireTransactions lp_wire_{};
  CallbackManager<void()> mcu_ready_callback_{};
  uint32_t lp_product_retry_at_{0};
  uint32_t lp_product_probe_ms_{0};  // Last product query of a recovery
  uint8_t lp_product_retries_{0};    // Fast CMD01 retries left before the slow ones
  bool lp_product_retry_active_{false};
  // The MCU frames with protocol version 3: status via CMD08/CMD07, writes via CMD06.
  bool lp_v3_{false};
  bool lp_v3_mode_acked_{false};
  // The MCU sent a report nobody asked for: it pushes changes, so the status poll is not needed.
  bool lp_v3_pushes_{false};
  bool lp_v3_late_reply_{false};  // A CMD06/CMD08 was given up on: the next CMD07 may be its late answer
  uint32_t lp_v3_last_poll_ms_{0};
  uint32_t lp_mcu_wake_pulse_until_{0};
  uint32_t lp_mcu_woken_ms_{0};  // End of the last wake pulse
  uint32_t lp_mcu_heard_ms_{0};  // Last valid frame from the MCU
  uint32_t lp_write_sent_ms_{0};
  std::bitset<256> lp_unreported_writes_;  // Given up REPORT_TIMEOUT_MS after the last write was sent
  enum class ProductProbe : uint8_t { PRODUCT_PROBE_NONE, PRODUCT_PROBE_QUEUED, PRODUCT_PROBE_DIRECT };
  // A product query waiting for the wake pulse to end.
  ProductProbe lp_probe_pending_{ProductProbe::PRODUCT_PROBE_NONE};
  bool lp_mcu_wake_pulse_active_{false};
  bool low_power_{false};
  uint8_t lp_mcu_wake_pulse_ms_{50};  // From the product info (mwkpt)
  uint8_t lp_network_status_{0xFF};
  HighFrequencyLoopRequester lp_high_freq_;  // While a wake pulse runs, so it ends on time
#endif                                       // USE_TUYA_LOW_POWER
  TuyaInitState init_state_ = TuyaInitState::INIT_HEARTBEAT;
  bool init_failed_{false};
  bool init_failure_logged_{false};
  uint8_t datapoint_query_misses_{0};                                // unanswered datapoint queries since the MCU start
  uint32_t datapoint_query_miss_time_{0};                            // time of the last unanswered datapoint query
  TuyaInitState init_failure_state_{TuyaInitState::INIT_HEARTBEAT};  // step of the last logged failure
  uint8_t wifi_status_retries_{0};                                   // WiFi status sends without a reply
  uint8_t queried_datapoint_id_{0};                                  // datapoint of the dropped write a query follows
  bool queried_datapoint_pending_{false};                            // no report of that datapoint since the write
  bool queried_datapoint_answered_{false};                           // that query got a reply
  uint32_t queried_datapoint_answer_time_{0};                        // time of that reply
  uint8_t protocol_version_ = -1;
  InternalGPIOPin *status_pin_{nullptr};
  int status_pin_reported_ = -1;
  int reset_pin_reported_ = -1;
  uint32_t last_command_timestamp_ = 0;
  uint32_t last_rx_char_timestamp_ = 0;
  uint32_t last_heartbeat_timestamp_ = 0;
  std::unique_ptr<char[]> product_;
  std::vector<TuyaCommand> command_queue_;
  // datapoint ids of the reports to acknowledge; keeps its memory, an acknowledgement allocates nothing
  std::vector<uint8_t> pending_acks_;
  bool ack_drop_logged_{false};
  optional<TuyaCommandType> expected_response_{};
  uint8_t wifi_status_ = -1;
  bool product_invalid_{false};
  // Holds commands back while a received frame is handled
  bool handling_frame_{false};
  bool working_mode_received_{false};
  bool resent_{false};
  bool heartbeat_{true};
  bool datapoint_ack_{false};
  LengthFrameReader<MAX_FRAME_SIZE, TuyaFrame> reader_;
};

}  // namespace esphome::tuya
