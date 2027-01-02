#pragma once

#include <cinttypes>
#include <memory>
#include <vector>

#include "tuya.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/frame_reader.h"
#include "esphome/core/helpers.h"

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

size_t report_entry_size(const uint8_t *buffer, size_t len);  // Size of the first entry, 0 if parse_datapoints_ stops
bool report_has_datapoint(const uint8_t *buffer, size_t len, uint8_t id);  // Published by parse_datapoints_

#ifdef USE_TUYA_MCU_WATCHDOG
namespace testing {
class TuyaWatchdogTest;
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
class TuyaResetTest;
#endif
}  // namespace testing
#endif

/// The part of a Tuya MCU controller over UART that all its protocols share: reading frames and datapoint reports,
/// sending frames, the command queue and the datapoint writes that wait in it.
class TuyaUARTTransport : public Tuya, public uart::UARTDevice {
 public:
  TuyaInitState get_init_state() { return this->init_state_; }
#ifdef USE_TIME
  void set_time_id(time::RealTimeClock *time_id) { this->time_id_ = time_id; }
#endif

 protected:
  /// write_cmd: the command of a datapoint write in the queue
  explicit TuyaUARTTransport(TuyaCommandType write_cmd) : write_cmd_(write_cmd) {}
  /// Reads the received bytes and hands each valid frame to handle_command()
  void read_frames_();
  /// Returns false for a frame that fails the checksum
  bool handle_frame_(const uint8_t *frame, size_t len);
  virtual void handle_command(uint8_t command, uint8_t version, const uint8_t *buffer, size_t len) = 0;
  /// Publishes the datapoints of a report, up to the first one that cannot be parsed
  void parse_datapoints_(const uint8_t *buffer, size_t len);
  /// Called for each datapoint of a report right before its listeners
  virtual void datapoint_reported(uint8_t datapoint_id) {}
  /// A write the full queue dropped; its entities go back to the last value from the MCU
  virtual void write_dropped(uint8_t datapoint_id) {
    this->defer([this, datapoint_id]() { this->republish_datapoint_(datapoint_id); });
  }
  virtual bool accepts_frame_version(uint8_t version) const { return true; }  // Else searched for frames inside
  void send_frame_(TuyaCommandType cmd, const uint8_t *payload, size_t len);
  /// Whether the first queued command is written and waits for its reply
  virtual bool head_on_wire() const = 0;
  virtual void process_command_queue() = 0;
  void send_command_(TuyaCommand command);
  void send_empty_command_(TuyaCommandType command);
  void send_datapoint_command(uint8_t datapoint_id, TuyaDatapointType datapoint_type, const uint8_t *data,
                              size_t len) override;
  void send_datapoint_write(uint8_t datapoint_id, TuyaDatapointType datapoint_type, const uint8_t *data, size_t len,
                            bool forced) override;
  bool datapoint_write_waits(uint8_t datapoint_id) const override;
  /// Sends the last value the MCU reported for this datapoint to its listeners again
  void republish_datapoint_(uint8_t datapoint_id);

#ifdef USE_TIME
  time::RealTimeClock *time_id_{nullptr};
#endif
  uint32_t last_command_timestamp_ = 0;
  uint32_t last_rx_char_timestamp_ = 0;
  std::unique_ptr<char[]> product_;
  std::vector<TuyaCommand> command_queue_;
  optional<TuyaCommandType> expected_response_{};
  TuyaInitState init_state_ = TuyaInitState::INIT_HEARTBEAT;
  const TuyaCommandType write_cmd_;
  // Holds commands back while a received frame is handled
  bool handling_frame_{false};
  LengthFrameReader<MAX_FRAME_SIZE, TuyaFrame> reader_;
};

/// Tuya MCU controller connected over UART (the standard Tuya serial protocol).
class TuyaUART final : public TuyaUARTTransport {
 public:
  TuyaUART() : TuyaUARTTransport(TuyaCommandType::DATAPOINT_DELIVER) {}
  void setup() override;
  void loop() override;
  void dump_config() override;
  void set_status_pin(InternalGPIOPin *status_pin) { this->status_pin_ = status_pin; }
  void set_heartbeat(bool heartbeat) { this->heartbeat_ = heartbeat; }
  void set_datapoint_ack(bool datapoint_ack) { this->datapoint_ack_ = datapoint_ack; }
#ifdef USE_TUYA_MCU_WATCHDOG
  void set_mcu_watchdog(uint8_t missed_heartbeats) { this->watchdog_missed_heartbeats_ = missed_heartbeats; }
#endif
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
  /// Time TX is held low to reset the MCU instead of a reboot.
  void set_mcu_watchdog_reset(uint32_t reset_time) { this->watchdog_reset_time_ = reset_time; }
#endif
#ifdef USE_TIME
  void set_force_time_sync(bool force_time_sync) { this->force_time_sync_ = force_time_sync; }
#endif

 protected:
  void dump_mcu_config_();
  void handle_datapoints_(const uint8_t *buffer, size_t len, bool ack);

  void handle_command(uint8_t command, uint8_t version, const uint8_t *buffer, size_t len) override;
  void send_raw_command_(const TuyaCommand &command);
  /// Also while the command waits for its second send
  bool head_on_wire() const override;
  void process_command_queue() override;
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
  bool force_time_sync_{false};
  uint8_t last_force_time_sync_minute_{0xFF};  // 0xFF: no minute seen yet
  bool time_sync_callback_registered_{false};
  bool gmt_time_sync_callback_registered_{false};
#endif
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
  uint32_t last_heartbeat_timestamp_ = 0;
  // datapoint ids of the reports to acknowledge; keeps its memory, an acknowledgement allocates nothing
  std::vector<uint8_t> pending_acks_;
  bool ack_drop_logged_{false};
  uint8_t wifi_status_ = -1;
  bool product_invalid_{false};
  bool working_mode_received_{false};
  bool resent_{false};
  bool heartbeat_{true};
  bool datapoint_ack_{false};
};

}  // namespace esphome::tuya
