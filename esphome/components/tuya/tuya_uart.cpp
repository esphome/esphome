#include "tuya_uart.h"
#include "esphome/core/application.h"
#include "esphome/core/gpio.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/util.h"
#include <algorithm>
#include <cctype>
#include <cstring>

#ifdef USE_NETWORK
#include "esphome/components/network/util.h"
#endif

#ifdef USE_WIFI
#include "esphome/components/wifi/wifi_component.h"
#endif

#ifdef USE_CAPTIVE_PORTAL
#include "esphome/components/captive_portal/captive_portal.h"
#endif

namespace esphome::tuya {

ESPHOME_LOG_TAG(TAG, "tuya");

static const int COMMAND_DELAY = 10;
static constexpr size_t MAX_QUEUED_COMMANDS = 32;
static constexpr size_t MAX_PENDING_ACKS = 64;
// Timing of Tuya's module firmware
static constexpr uint32_t INIT_HEARTBEAT_INTERVAL = 3000;
static constexpr uint32_t HEARTBEAT_INTERVAL = 15000;
static constexpr uint32_t RESPONSE_TIMEOUT = 1000;
static constexpr uint8_t MAX_DATAPOINT_QUERY_MISSES = 3;
// after three misses a write without a report is followed by a query at most this often
static constexpr uint32_t DATAPOINT_QUERY_RETRY_INTERVAL = 600000;
static constexpr uint32_t RX_FRAME_TIMEOUT = 400;
static constexpr uint32_t FORCE_TIME_SYNC_CHECK_INTERVAL = 1000;
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
// action: reset reboots the module when this many resets in a row brought no heartbeat answer
static constexpr uint8_t MAX_UNANSWERED_RESETS = 3;
#endif

// Command whose missing reply fails an init step. INIT_WIFI has no query of its own, the heartbeat stands in.
static TuyaCommandType init_step_query(TuyaInitState state) {
  switch (state) {
    case TuyaInitState::INIT_PRODUCT:
      return TuyaCommandType::PRODUCT_QUERY;
    case TuyaInitState::INIT_CONF:
      return TuyaCommandType::CONF_QUERY;
    case TuyaInitState::INIT_DATAPOINT:
      return TuyaCommandType::DATAPOINT_QUERY;
    default:
      return TuyaCommandType::HEARTBEAT;
  }
}

// Size of the entry at the start of a report, 0 for one that handle_datapoints_ stops at
static size_t report_entry_size(const uint8_t *buffer, size_t len) {
  if (len < 4)
    return 0;
  const size_t data_size = encode_uint16(buffer[2], buffer[3]);
  if (data_size > len - 4)
    return 0;
  switch (static_cast<TuyaDatapointType>(buffer[1])) {
    case TuyaDatapointType::RAW:
    case TuyaDatapointType::STRING:
      break;
    case TuyaDatapointType::BOOLEAN:
    case TuyaDatapointType::ENUM:
      if (data_size != 1)
        return 0;
      break;
    case TuyaDatapointType::INTEGER:
      if (data_size != 4)
        return 0;
      break;
    case TuyaDatapointType::BITMASK:
      if (data_size != 1 && data_size != 2 && data_size != 4)
        return 0;
      break;
    default:
      return 0;
  }
  return 4 + data_size;
}

// Whether handle_datapoints_ publishes the datapoint from this report: entries after one it cannot parse are not read
static bool report_has_datapoint(const uint8_t *buffer, size_t len, uint8_t id) {
  while (const size_t entry_size = report_entry_size(buffer, len)) {
    if (buffer[0] == id)
      return true;
    buffer += entry_size;
    len -= entry_size;
  }
  return false;
}

static bool network_is_connected() {
#ifdef USE_NETWORK
  return network::is_connected();
#else
  return false;
#endif
}

void TuyaUART::setup() {
  if (this->heartbeat_) {
    this->schedule_heartbeat_(0);
  } else {
    this->init_state_ = TuyaInitState::INIT_PRODUCT;
    this->start_init_retry_();
    this->send_empty_command_(TuyaCommandType::PRODUCT_QUERY);
  }
#ifdef USE_TIME
  if (this->force_time_sync_) {
    this->register_local_time_sync_callback_();
    this->set_interval(FORCE_TIME_SYNC_INTERVAL_ID, FORCE_TIME_SYNC_CHECK_INTERVAL,
                       [this] { this->check_force_time_sync_(); });
  }
#endif
  if (this->status_pin_ != nullptr) {
    this->status_pin_->setup();
    this->status_pin_->digital_write(false);
  }
}

void TuyaUART::loop() {
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
  if (this->tx_break_active_) {
    // signed: the break starts at millis(), which can be later than the time of this loop pass
    if (static_cast<int32_t>(App.get_loop_component_start_time() - this->tx_break_start_) <
        static_cast<int32_t>(this->watchdog_reset_time_))
      return;
    this->end_tx_break_();
  }
#endif
  // the break starts from the reply waits, which end after the read: the UART is not read while TX is low
  auto handler = [this](const uint8_t *frame, size_t len) { return this->handle_frame_(frame, len); };
  // Holds commands back for the whole read, the idle search and its log lines included
  this->handling_frame_ = true;
  this->read_frames(this->reader_, handler, App.get_loop_component_start_time(), this->last_rx_char_timestamp_,
                    RX_FRAME_TIMEOUT);
  // a partial frame idle for the frame timeout is not completed by later bytes
  this->reader_.drop_kept();
  this->handling_frame_ = false;
  // the reply to the query after a dropped write came without its datapoint: back to the last value from the MCU
  if (this->queried_datapoint_pending_ && this->queried_datapoint_answered_ &&
      App.get_loop_component_start_time() - this->queried_datapoint_answer_time_ >= RESPONSE_TIMEOUT) {
    this->queried_datapoint_pending_ = false;
    this->republish_datapoint_(this->queried_datapoint_id_);
  }
  process_command_queue_();
}

// A timeout that sets itself again: a change of the interval keeps the time of the last heartbeat
void TuyaUART::schedule_heartbeat_(uint32_t delay) {
  this->set_timeout(HEARTBEAT_TIMEOUT_ID, delay, [this] {
    this->schedule_heartbeat_(this->working_mode_received_ ? HEARTBEAT_INTERVAL : INIT_HEARTBEAT_INTERVAL);
    this->send_heartbeat_();
  });
}

void TuyaUART::set_heartbeat_interval_(uint32_t interval) {
  const uint32_t elapsed = millis() - this->last_heartbeat_timestamp_;
  this->schedule_heartbeat_(elapsed < interval ? interval - elapsed : 0);
}

// Ahead of the commands that wait: a backlog does not delay the check of the MCU
void TuyaUART::send_heartbeat_() {
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
  if (this->tx_break_active_)
    return;
#endif
  const size_t first = std::min<size_t>(this->head_on_wire_() ? 1 : 0, this->command_queue_.size());
  // one heartbeat waits at most: they do not pile up behind a reply wait longer than the interval
  if (std::none_of(this->command_queue_.begin() + first, this->command_queue_.end(),
                   [](const TuyaCommand &c) { return c.cmd == TuyaCommandType::HEARTBEAT; })) {
    this->command_queue_.insert(this->command_queue_.begin() + first,
                                TuyaCommand{.cmd = TuyaCommandType::HEARTBEAT, .payload = std::vector<uint8_t>{}});
  }
  this->process_command_queue_();
}

void TuyaUART::retry_init_() {
  if (!this->command_queue_.empty())
    return;
  switch (this->init_state_) {
    case TuyaInitState::INIT_PRODUCT:
      this->send_empty_command_(TuyaCommandType::PRODUCT_QUERY);
      break;
    case TuyaInitState::INIT_WIFI:
      this->resend_wifi_status_();
      break;
    case TuyaInitState::INIT_DATAPOINT:
      if (this->datapoint_query_misses_ < MAX_DATAPOINT_QUERY_MISSES)
        this->send_empty_command_(TuyaCommandType::DATAPOINT_QUERY);
      break;
    default:
      break;
  }
}

// The status has no reply timeout: the third retry without a reply is the failure
void TuyaUART::resend_wifi_status_() {
  if (this->wifi_status_retries_ < 3) {
    this->wifi_status_retries_++;
    if (this->wifi_status_retries_ == 3)
      this->log_init_failure_();
  }
  this->wifi_status_ = -1;
}

// Without a heartbeat no reply restarts a failed step: it is sent again every 3 s until answered
void TuyaUART::start_init_retry_() {
  this->set_interval(INIT_RETRY_INTERVAL_ID, INIT_HEARTBEAT_INTERVAL, [this] { this->retry_init_(); });
}

// The warning status stays while a heartbeat is unanswered or the initialization waits for the first report.
// After a reset only the heartbeat answered in time ends it
void TuyaUART::clear_warning_() {
  const bool init_waits =
      this->init_state_ == TuyaInitState::INIT_DATAPOINT && this->datapoint_query_misses_ >= MAX_DATAPOINT_QUERY_MISSES;
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
  if (this->tx_break_unconfirmed_ || this->tx_break_failures_ != 0)
    return;
#endif
  if (!this->heartbeat_missed_ && !init_waits)
    this->status_clear_warning();
}

void TuyaUART::log_init_failure_() {
  if (this->init_failure_logged_ && this->init_failure_state_ == this->init_state_)
    return;
  this->init_failure_logged_ = true;
  this->init_failure_state_ = this->init_state_;
  ESP_LOGE(TAG, "Initialization failed at init_state %u", static_cast<uint8_t>(this->init_state_));
}

void TuyaUART::start_network_status_() {
  if (this->status_pin_ != nullptr) {
    this->init_state_ = TuyaInitState::INIT_DATAPOINT;
    this->send_empty_command_(TuyaCommandType::DATAPOINT_QUERY);
    this->set_interval(WIFI_STATUS_INTERVAL_ID, 1000, [this] { this->set_status_pin_(); });
  } else {
    this->init_state_ = TuyaInitState::INIT_WIFI;
    this->wifi_status_ = -1;
    this->wifi_status_retries_ = 0;
    this->set_interval(WIFI_STATUS_INTERVAL_ID, 1000, [this] { this->send_wifi_status_(); });
  }
}

void TuyaUART::dump_config() {
  this->dump_mcu_config_();
  Tuya::dump_config();
}

// Also logged again once the MCU reports its datapoints
void TuyaUART::dump_mcu_config_() {
  ESP_LOGCONFIG(TAG, "Tuya:");
  if (!this->heartbeat_ || this->datapoint_ack_) {
    ESP_LOGCONFIG(TAG, "  Heartbeat: %s, Datapoint Ack: %s", YESNO(this->heartbeat_), YESNO(this->datapoint_ack_));
    if (!this->heartbeat_) {
      ESP_LOGCONFIG(TAG, "  MCU restart is seen only from a heartbeat sent by the MCU, a silent MCU is not detected");
    }
  }
#ifdef USE_TUYA_MCU_WATCHDOG
  if (this->watchdog_missed_heartbeats_ != 0) {
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
    if (this->watchdog_reset_time_ != 0) {
      ESP_LOGCONFIG(TAG,
                    "  MCU Watchdog: reset after %u unanswered heartbeats\n"
                    "  Reset Time: %" PRIu32 " ms, MCU Resets: %" PRIu32,
                    this->watchdog_missed_heartbeats_, this->watchdog_reset_time_, this->mcu_resets_);
      if (!this->working_mode_received_) {
        ESP_LOGCONFIG(TAG, "  The reboot after failed resets is not armed before the working mode reply of the MCU");
      }
    } else
#endif
    {
      ESP_LOGCONFIG(TAG, "  MCU Watchdog: reboot after %u unanswered heartbeats", this->watchdog_missed_heartbeats_);
      if (!this->working_mode_received_) {
        ESP_LOGCONFIG(TAG, "  MCU Watchdog is not armed before the working mode reply of the MCU");
      }
    }
  }
#endif
  if (this->init_state_ != TuyaInitState::INIT_DONE) {
    if (this->init_failed_ || this->init_failure_logged_) {
      ESP_LOGCONFIG(TAG, "  Initialization failed. Current init_state: %u", static_cast<uint8_t>(this->init_state_));
    } else {
      ESP_LOGCONFIG(TAG, "  Configuration will be reported when setup is complete. Current init_state: %u",
                    static_cast<uint8_t>(this->init_state_));
    }
    ESP_LOGCONFIG(TAG, "  If no further output is received, confirm that this is a supported Tuya device.");
    return;
  }
  this->dump_datapoints_();
  if ((this->status_pin_reported_ != -1) || (this->reset_pin_reported_ != -1)) {
    ESP_LOGCONFIG(TAG, "  GPIO Configuration: status: pin %d, reset: pin %d", this->status_pin_reported_,
                  this->reset_pin_reported_);
  }
  LOG_PIN("  Status Pin: ", this->status_pin_);
  ESP_LOGCONFIG(TAG, "  Product: '%s'",
                this->product_invalid_ ? LOG_STR_LITERAL(R"({"p":"INVALID"})")
                                       : (this->product_ ? this->product_.get() : LOG_STR_LITERAL("")));
#ifdef USE_TIME
  if (this->time_id_ != nullptr) {
    ESP_LOGCONFIG(TAG, "  Force time sync: %s", YESNO(this->force_time_sync_));
  }
#endif
#ifdef USE_TUYA_WEATHER
  ESP_LOGCONFIG(TAG, "  Weather service: update interval %" PRIu32 " s (0 = on request only), enabled: %s%s",
                this->weather_update_interval_ / 1000, YESNO(this->weather_enabled_),
                this->parent_->get_baud_rate() != 0 ? LOG_STR_LITERAL("") : LOG_STR_LITERAL(", baud rate unknown"));
#endif
}

void warn_too_long(size_t len) {
  ESP_LOGW(TAG, "Skipped a %u byte frame, longer than the %u byte buffer", static_cast<unsigned>(len),
           static_cast<unsigned>(MAX_FRAME_SIZE));
}

bool TuyaUART::handle_frame_(const uint8_t *frame, size_t len) {
  // Last byte: sum of all bytes before it, header included, modulo 256
  const uint8_t rx_checksum = frame[len - 1];
  const uint8_t calc_checksum = sum_bytes(frame, len - 1);
  if (rx_checksum != calc_checksum) {
    ESP_LOGW(TAG, "Tuya Received invalid message checksum %02X!=%02X", rx_checksum, calc_checksum);
    return false;
  }
  const uint8_t version = frame[2];
  const uint8_t command = frame[3];
  const uint8_t *message_data = frame + TuyaLength::PAYLOAD_AT;
  const size_t length = len - TuyaLength::PAYLOAD_AT - 1;
#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  char hex_buf[format_hex_pretty_size(MAX_DATAPOINT_LOG_BYTES)];
  ESP_LOGV(TAG, "Received Tuya: CMD=0x%02X VERSION=%u DATA=[%s] INIT_STATE=%u", command, version,
           format_hex_pretty_to(hex_buf, message_data, length), static_cast<uint8_t>(this->init_state_));
#endif
  this->handle_command_(command, version, message_data, length);
  return true;
}

void TuyaUART::handle_command_(uint8_t command, uint8_t version, const uint8_t *buffer, size_t len) {
  TuyaCommandType command_type = (TuyaCommandType) command;

#ifdef USE_TUYA_WEATHER
  const bool weather_request = command_type == TuyaCommandType::WEATHER_ENABLE ||  // or 0x34/0x03
                               (command_type == TuyaCommandType::EXTENDED_SERVICES && len != 0 &&
                                buffer[0] == static_cast<uint8_t>(TuyaExtendedServicesCommandType::REQUEST_WEATHER));
  if (this->weather_tx_stalled_ && weather_request) {  // an answer would only add to the queue
    ESP_LOGW(TAG, "Weather request 0x%02X dropped, the UART takes no bytes", command);
    return;
  }
  if (this->weather_tx_active_ && command_type == TuyaCommandType::WEATHER_DATA) {
    if (this->weather_tx_offset_ < this->weather_buffer_.size()) {
      ESP_LOGW(TAG, "Weather ack before the end of the frame, dropped");
      return;
    }
    this->weather_tx_active_ = this->weather_tx_stalled_ = false;  // the ack ends the wait by the baud estimate
    this->clear_warning_();
  }
#endif
  // a datapoint command is answered by either kind of report
  const TuyaCommandType reply_type =
      command_type == TuyaCommandType::DATAPOINT_REPORT_SYNC ? TuyaCommandType::DATAPOINT_REPORT_ASYNC : command_type;
  bool answered = this->expected_response_.has_value() && this->expected_response_ == reply_type;
  // a datapoint command is answered by a report of its datapoint, a query by any report
  if (answered && reply_type == TuyaCommandType::DATAPOINT_REPORT_ASYNC && !this->command_queue_.empty()) {
    const TuyaCommand &sent = this->command_queue_.front();
    if (sent.cmd == TuyaCommandType::DATAPOINT_DELIVER && !sent.payload.empty())
      answered = report_has_datapoint(buffer, len, sent.payload[0]);
  }
  // a reply to the second send that is read after its wait is a miss: it stays for the timeout after the read
  if (answered && command_type == TuyaCommandType::HEARTBEAT && this->resent_ &&
      millis() - this->last_command_timestamp_ > RESPONSE_TIMEOUT)
    answered = false;
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
  // after a reset a reply without its status byte is no answer: the heartbeat counts as missed and the resets
  // add up to the reboot. A skipped reset did not restart the MCU: with no reset before it such a reply answers
  if (answered && command_type == TuyaCommandType::HEARTBEAT && len == 0 && this->tx_break_held_) {
    answered = false;
    if (!this->empty_heartbeat_logged_) {
      ESP_LOGW(TAG, "Heartbeat reply without a status byte, reset not confirmed");
      this->empty_heartbeat_logged_ = true;
    }
  }
#endif
  if (answered) {
    this->expected_response_.reset();
    if (this->command_queue_.empty()) {
      ESP_LOGW(TAG, "Reply arrived without a queued command");
    } else {
      if (this->command_queue_.front().cmd == TuyaCommandType::DATAPOINT_QUERY) {
        this->datapoint_query_misses_ = 0;
        // the datapoint of the dropped write may come in a later frame of the reply
        this->queried_datapoint_answered_ = this->queried_datapoint_pending_;
        this->queried_datapoint_answer_time_ = App.get_loop_component_start_time();
      }
      this->command_queue_.erase(this->command_queue_.begin());
    }
#ifdef USE_TUYA_MCU_WATCHDOG
    // answered at the first send and within the reply wait: a blocked loop pass reads an overdue reply here
    const bool in_time = !this->resent_ && millis() - this->last_command_timestamp_ <= RESPONSE_TIMEOUT;
    // two heartbeats in a row answered in time take one miss off: an MCU that skips one now and then
    // is not counted out. A stalled MCU answers late: a late answer takes none off and ends the row
    if (command_type == TuyaCommandType::HEARTBEAT) {
      this->unarmed_misses_logged_ = false;
      if (!in_time) {
        this->heartbeat_answers_ = 0;
      } else if (++this->heartbeat_answers_ == 2) {
        this->heartbeat_answers_ = 0;
        if (this->heartbeat_misses_ != 0)
          this->heartbeat_misses_--;
      }
    }
#endif
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
    if (command_type == TuyaCommandType::HEARTBEAT && in_time &&
        (this->tx_break_unconfirmed_ || this->tx_break_failures_ != 0)) {
      if (this->tx_break_unconfirmed_) {
        ESP_LOGI(TAG, "MCU answers heartbeats again after the reset");
      }
      this->tx_break_unconfirmed_ = this->tx_break_held_ = false;
      this->tx_break_failures_ = 0;
      this->empty_heartbeat_logged_ = false;
      this->clear_warning_();
    }
#endif
    this->resent_ = false;
  }

#ifdef USE_TUYA_WEATHER
  bool answer_weather = false;
#endif
  switch (command_type) {
    case TuyaCommandType::HEARTBEAT:
      if (len == 0) {
        ESP_LOGD(TAG, "MCU Heartbeat without a status byte, not taken as a restart");
      } else {
        ESP_LOGV(TAG, "MCU Heartbeat (0x%02X)", buffer[0]);
      }
      this->protocol_version_ = version;
      // not a late reply and not a heartbeat that no sent one waits for
      if (answered && this->heartbeat_missed_) {
        this->heartbeat_missed_ = false;
        this->clear_warning_();
      }
      if (len != 0 && buffer[0] == 0) {
        ESP_LOGI(TAG, "MCU restarted");
        this->init_state_ = TuyaInitState::INIT_HEARTBEAT;
#ifdef USE_TUYA_WEATHER
        this->reset_weather_();
#endif
        this->init_failure_logged_ = false;
        this->datapoint_query_misses_ = 0;
        this->clear_warning_();
        // the datapoint query of the new initialization may not bring the value of a dropped write: its entities
        // go back to the last value from the MCU
        if (this->queried_datapoint_pending_) {
          this->queried_datapoint_pending_ = false;
          this->defer([this, id = this->queried_datapoint_id_]() { this->republish_datapoint_(id); });
        }
        if (!this->heartbeat_) {
          this->start_init_retry_();
        } else if (this->working_mode_received_) {
          this->working_mode_received_ = false;
          this->set_heartbeat_interval_(INIT_HEARTBEAT_INTERVAL);
        }
      }
      // a failed initialization starts again with the next heartbeat reply, a failed datapoint query alone
      if (this->init_failed_) {
        this->init_failed_ = false;
        if (this->init_state_ == TuyaInitState::INIT_DATAPOINT) {
          this->send_empty_command_(TuyaCommandType::DATAPOINT_QUERY);
        } else if (this->init_state_ != TuyaInitState::INIT_DONE) {
          this->init_state_ = TuyaInitState::INIT_HEARTBEAT;
        }
      }
      if (this->init_state_ == TuyaInitState::INIT_HEARTBEAT) {
        this->init_state_ = TuyaInitState::INIT_PRODUCT;
        this->send_empty_command_(TuyaCommandType::PRODUCT_QUERY);
      } else if (this->init_state_ == TuyaInitState::INIT_WIFI) {
        this->resend_wifi_status_();
      }
      break;
    case TuyaCommandType::PRODUCT_QUERY: {
      // check it is a valid string made up of printable characters
      bool valid = true;
      for (size_t i = 0; i < len; i++) {
        if (!std::isprint(buffer[i])) {
          valid = false;
          break;
        }
      }
      if (valid) {
        this->product_ = std::make_unique<char[]>(len + 1);
        memcpy(this->product_.get(), buffer, len);
      } else {
        this->product_.reset();
      }
      this->product_invalid_ = !valid;
      if (this->init_state_ == TuyaInitState::INIT_PRODUCT) {
        if (this->heartbeat_) {
          this->init_state_ = TuyaInitState::INIT_CONF;
          this->send_empty_command_(TuyaCommandType::CONF_QUERY);
        } else {
          // no heartbeat reply to take the version from, and no working mode query
          this->protocol_version_ = version;
          this->start_network_status_();
        }
      }
      break;
    }
    case TuyaCommandType::CONF_QUERY: {
      if (len >= 2) {
        this->status_pin_reported_ = buffer[0];
        this->reset_pin_reported_ = buffer[1];
      }
      // Tuya's module firmware goes to the normal heartbeat interval with this reply
      if (this->heartbeat_ && !this->working_mode_received_) {
        this->working_mode_received_ = true;
        this->set_heartbeat_interval_(HEARTBEAT_INTERVAL);
#ifdef USE_TUYA_MCU_WATCHDOG
        // the reboot is armed here: misses from before do not count towards it
        this->heartbeat_misses_ = 0;
        this->heartbeat_answers_ = 0;
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
        this->tx_break_failures_ = 0;
#endif
#endif
      }
      if (this->init_state_ == TuyaInitState::INIT_CONF) {
        // If mcu returned status gpio, then we can omit sending wifi state
        if (this->status_pin_reported_ != -1) {
          this->init_state_ = TuyaInitState::INIT_DATAPOINT;
          this->send_empty_command_(TuyaCommandType::DATAPOINT_QUERY);
          if (this->status_pin_ != nullptr) {
            if (this->status_pin_->get_pin() != this->status_pin_reported_) {
              ESP_LOGW(TAG, "Supplied status_pin does not equal the reported pin %i. Using supplied pin anyway.",
                       this->status_pin_reported_);
            }
            ESP_LOGV(TAG, "Configured status pin %i", this->status_pin_->get_pin());
            this->set_interval(WIFI_STATUS_INTERVAL_ID, 1000, [this] { this->set_status_pin_(); });
          } else {
            ESP_LOGW(TAG, "MCU reported status_pin %i but no status_pin was configured; running in limited mode.",
                     this->status_pin_reported_);
          }
        } else {
          this->init_state_ = TuyaInitState::INIT_WIFI;
          this->wifi_status_ = -1;
          this->wifi_status_retries_ = 0;
          ESP_LOGV(TAG, "Configured WIFI_STATE periodic send");
          this->set_interval(WIFI_STATUS_INTERVAL_ID, 1000, [this] { this->send_wifi_status_(); });
        }
      }
      break;
    }
    case TuyaCommandType::WIFI_STATE:
      if (this->init_state_ == TuyaInitState::INIT_WIFI) {
        this->init_state_ = TuyaInitState::INIT_DATAPOINT;
        this->send_empty_command_(TuyaCommandType::DATAPOINT_QUERY);
      }
      break;
    case TuyaCommandType::WIFI_SELECT:
    case TuyaCommandType::WIFI_RESET: {
      const bool is_select = (len >= 1);
      // Send WIFI_SELECT ACK
      TuyaCommand ack;
      ack.cmd = is_select ? TuyaCommandType::WIFI_SELECT : TuyaCommandType::WIFI_RESET;
      ack.payload.clear();
      this->send_command_(ack);
      // Establish pairing mode for correct first WIFI_STATE byte, EZ (0x00) default
      uint8_t first = 0x00;
      const char *mode_str = "EZ";
      if (is_select && buffer[0] == 0x01) {
        first = 0x01;
        mode_str = "AP";
      }
      // Send WIFI_STATE response, MCU exits pairing mode
      TuyaCommand st;
      st.cmd = TuyaCommandType::WIFI_STATE;
      st.payload.resize(1);
      st.payload[0] = first;
      this->send_command_(st);
      st.payload[0] = 0x02;
      this->send_command_(st);
      st.payload[0] = 0x03;
      this->send_command_(st);
      st.payload[0] = 0x04;
      this->send_command_(st);
      ESP_LOGI(TAG, "%s received (%s), replied with WIFI_STATE confirming connection established",
               is_select ? LOG_STR_LITERAL("WIFI_SELECT") : LOG_STR_LITERAL("WIFI_RESET"), mode_str);
      break;
    }
    case TuyaCommandType::DATAPOINT_DELIVER:
      break;
    case TuyaCommandType::DATAPOINT_REPORT_ASYNC:
    case TuyaCommandType::DATAPOINT_REPORT_SYNC:
      if (this->init_state_ == TuyaInitState::INIT_DATAPOINT) {
        this->init_state_ = TuyaInitState::INIT_DONE;
        this->init_failed_ = false;
        this->init_failure_logged_ = false;
        this->clear_warning_();
        if (!this->heartbeat_)
          this->cancel_interval(INIT_RETRY_INTERVAL_ID);
        this->set_timeout(DATAPOINT_DUMP_TIMEOUT_ID, 1000, [this] { this->dump_mcu_config_(); });
        this->mark_initialized_();
#ifdef USE_TUYA_WEATHER
        answer_weather = this->weather_enabled_ && !this->weather_answer_queued_();
#endif
      }
      this->handle_datapoints_(buffer, len,
                               this->datapoint_ack_ && command_type == TuyaCommandType::DATAPOINT_REPORT_ASYNC);
#ifdef USE_TUYA_WEATHER
      if (answer_weather)
        this->answer_weather_enable_();
#endif

      if (command_type == TuyaCommandType::DATAPOINT_REPORT_SYNC) {
        this->send_command_(
            TuyaCommand{.cmd = TuyaCommandType::DATAPOINT_REPORT_ACK, .payload = std::vector<uint8_t>{0x01}});
      }
      break;
    case TuyaCommandType::DATAPOINT_QUERY:
      break;
    case TuyaCommandType::WIFI_TEST:
      this->send_command_(TuyaCommand{.cmd = TuyaCommandType::WIFI_TEST, .payload = std::vector<uint8_t>{0x00, 0x00}});
      break;
    case TuyaCommandType::WIFI_RSSI:
      this->send_command_(
          TuyaCommand{.cmd = TuyaCommandType::WIFI_RSSI, .payload = std::vector<uint8_t>{get_wifi_rssi_()}});
      break;
    case TuyaCommandType::LOCAL_TIME_QUERY:
#ifdef USE_TIME
      if (this->time_id_ != nullptr) {
        this->send_local_time_();
        this->register_local_time_sync_callback_();
      } else
#endif
      {
        ESP_LOGW(TAG, "LOCAL_TIME_QUERY is not handled because time is not configured");
      }
      break;
    case TuyaCommandType::GMT_TIME_QUERY:
#ifdef USE_TIME
      if (this->time_id_ != nullptr) {
        this->send_gmt_time_();

        if (!this->gmt_time_sync_callback_registered_) {
          // tuya mcu supports time, so we let them know when our time changed
          this->time_id_->add_on_time_sync_callback([this] { this->send_gmt_time_(); });
          this->gmt_time_sync_callback_registered_ = true;
        }
      } else
#endif
      {
        ESP_LOGW(TAG, "GMT_TIME_QUERY is not handled because time is not configured");
      }
      break;
    case TuyaCommandType::VACUUM_MAP_UPLOAD:
      this->send_command_(
          TuyaCommand{.cmd = TuyaCommandType::VACUUM_MAP_UPLOAD, .payload = std::vector<uint8_t>{0x01}});
      ESP_LOGW(TAG, "Vacuum map upload requested, responding that it is not enabled.");
      break;
    case TuyaCommandType::GET_NETWORK_STATUS: {
      uint8_t wifi_status = this->get_wifi_status_code_();

      this->send_command_(
          TuyaCommand{.cmd = TuyaCommandType::GET_NETWORK_STATUS, .payload = std::vector<uint8_t>{wifi_status}});
      ESP_LOGV(TAG, "Network status requested, reported as %i", wifi_status);
      break;
    }
#ifdef USE_TUYA_WEATHER
    case TuyaCommandType::WEATHER_ENABLE:
      this->handle_weather_enable_(buffer, len);
      break;
    case TuyaCommandType::WEATHER_DATA:
      this->handle_weather_ack_();
      break;
#endif
    case TuyaCommandType::EXTENDED_SERVICES: {
      if (len == 0) {
        ESP_LOGD(TAG, "Extended services request without a subcommand is not handled");
        break;
      }
      uint8_t subcommand = buffer[0];
      switch ((TuyaExtendedServicesCommandType) subcommand) {
#ifdef USE_TUYA_WEATHER
        case TuyaExtendedServicesCommandType::REQUEST_WEATHER:
          this->handle_weather_request_();
          break;
#endif
        case TuyaExtendedServicesCommandType::RESET_NOTIFICATION: {
          this->send_command_(
              TuyaCommand{.cmd = TuyaCommandType::EXTENDED_SERVICES,
                          .payload = std::vector<uint8_t>{
                              static_cast<uint8_t>(TuyaExtendedServicesCommandType::RESET_NOTIFICATION), 0x00}});
          ESP_LOGV(TAG, "Reset status notification enabled");
          break;
        }
        case TuyaExtendedServicesCommandType::MODULE_RESET: {
          ESP_LOGE(TAG, "EXTENDED_SERVICES::MODULE_RESET is not handled");
          break;
        }
        case TuyaExtendedServicesCommandType::UPDATE_IN_PROGRESS: {
          ESP_LOGE(TAG, "EXTENDED_SERVICES::UPDATE_IN_PROGRESS is not handled");
          break;
        }
        default:
          ESP_LOGE(TAG, "Invalid extended services subcommand (0x%02X) received", subcommand);
      }
      break;
    }
    default:
      ESP_LOGE(TAG, "Invalid command (0x%02X) received", command);
  }
}

void TuyaUART::handle_datapoints_(const uint8_t *buffer, size_t len, bool ack) {
  if (this->queried_datapoint_pending_ && report_has_datapoint(buffer, len, this->queried_datapoint_id_))
    this->queried_datapoint_pending_ = false;
  if (ack) {
    // own pass: a datapoint that cannot be parsed ends the parsing below, the ones after it are acknowledged too
    const uint8_t *entry = buffer;
    size_t rest = len;
    while (rest >= 4) {
      const size_t entry_size = 4 + encode_uint16(entry[2], entry[3]);
      if (entry_size > rest)
        break;
      if (this->pending_acks_.size() < MAX_PENDING_ACKS) {
        this->pending_acks_.push_back(entry[0]);
      } else if (!this->ack_drop_logged_) {
        this->ack_drop_logged_ = true;
        ESP_LOGW(TAG, "Datapoint %u report not acknowledged: %u acknowledgements wait for the MCU", entry[0],
                 static_cast<unsigned>(MAX_PENDING_ACKS));
      }
      entry += entry_size;
      rest -= entry_size;
    }
  }
  while (len >= 4) {
    TuyaDatapoint datapoint{};
    datapoint.id = buffer[0];
    datapoint.type = (TuyaDatapointType) buffer[1];
    datapoint.value_uint = 0;

    size_t data_size = encode_uint16(buffer[2], buffer[3]);
    const uint8_t *data = buffer + 4;
    size_t data_len = len - 4;
    if (data_size > data_len) {
      ESP_LOGW(TAG, "Datapoint %u is truncated and cannot be parsed (%zu > %zu)", datapoint.id, data_size, data_len);
      return;
    }

    datapoint.len = data_size;

    switch (datapoint.type) {
      case TuyaDatapointType::RAW:
        datapoint.value_raw = std::vector<uint8_t>(data, data + data_size);
        {
          char hex_buf[format_hex_pretty_size(MAX_DATAPOINT_LOG_BYTES)];
          ESP_LOGD(TAG, "Datapoint %u update to %s", datapoint.id,
                   format_hex_pretty_to(hex_buf, datapoint.value_raw.data(), datapoint.value_raw.size()));
        }
        break;
      case TuyaDatapointType::BOOLEAN:
        if (data_size != 1) {
          ESP_LOGW(TAG, "Datapoint %u has bad boolean len %zu", datapoint.id, data_size);
          return;
        }
        datapoint.value_bool = data[0];
        ESP_LOGD(TAG, "Datapoint %u update to %s", datapoint.id, ONOFF(datapoint.value_bool));
        break;
      case TuyaDatapointType::INTEGER:
        if (data_size != 4) {
          ESP_LOGW(TAG, "Datapoint %u has bad integer len %zu", datapoint.id, data_size);
          return;
        }
        datapoint.value_uint = encode_uint32(data[0], data[1], data[2], data[3]);
        ESP_LOGD(TAG, "Datapoint %u update to %d", datapoint.id, datapoint.value_int);
        break;
      case TuyaDatapointType::STRING:
        datapoint.value_string = std::string(reinterpret_cast<const char *>(data), data_size);
        ESP_LOGD(TAG, "Datapoint %u update to %s", datapoint.id, datapoint.value_string.c_str());
        break;
      case TuyaDatapointType::ENUM:
        if (data_size != 1) {
          ESP_LOGW(TAG, "Datapoint %u has bad enum len %zu", datapoint.id, data_size);
          return;
        }
        datapoint.value_enum = data[0];
        ESP_LOGD(TAG, "Datapoint %u update to %d", datapoint.id, datapoint.value_enum);
        break;
      case TuyaDatapointType::BITMASK:
        switch (data_size) {
          case 1:
            datapoint.value_bitmask = encode_uint32(0, 0, 0, data[0]);
            break;
          case 2:
            datapoint.value_bitmask = encode_uint32(0, 0, data[0], data[1]);
            break;
          case 4:
            datapoint.value_bitmask = encode_uint32(data[0], data[1], data[2], data[3]);
            break;
          default:
            ESP_LOGW(TAG, "Datapoint %u has bad bitmask len %zu", datapoint.id, data_size);
            return;
        }
        ESP_LOGD(TAG, "Datapoint %u update to %#08" PRIX32, datapoint.id, datapoint.value_bitmask);
        break;
      default:
        ESP_LOGW(TAG, "Datapoint %u has unknown type %#02hhX", datapoint.id, static_cast<uint8_t>(datapoint.type));
        return;
    }

    len -= data_size + 4;
    buffer = data + data_size;

    this->handle_datapoint_(datapoint);
  }
}

void TuyaUART::send_raw_command_(TuyaCommand &command) {
  switch (command.cmd) {
    case TuyaCommandType::HEARTBEAT:
      this->expected_response_ = TuyaCommandType::HEARTBEAT;
      this->last_heartbeat_timestamp_ = millis();
      break;
    case TuyaCommandType::PRODUCT_QUERY:
      this->expected_response_ = TuyaCommandType::PRODUCT_QUERY;
      break;
    case TuyaCommandType::CONF_QUERY:
      this->expected_response_ = TuyaCommandType::CONF_QUERY;
      break;
    case TuyaCommandType::DATAPOINT_DELIVER:
    case TuyaCommandType::DATAPOINT_QUERY:
      this->expected_response_ = TuyaCommandType::DATAPOINT_REPORT_ASYNC;
      break;
#ifdef USE_TUYA_WEATHER
    case TuyaCommandType::WEATHER_DATA: {
      this->expected_response_ = TuyaCommandType::WEATHER_DATA;
      this->weather_in_flight_ = this->weather_tx_active_ = true;  // set before a write: its debug action may send
      std::vector<uint8_t> &frame = this->weather_buffer_;         // written from there in loop passes, checksum too
      frame.swap(command.payload);                                 // the queue keeps the entry
      frame.insert(frame.begin(), {0x55, 0xAA, 0x00, 0x21, (uint8_t) (frame.size() >> 8), (uint8_t) frame.size()});
      frame.push_back(sum_bytes(frame.data(), frame.size()));
      this->weather_tx_end_ = this->last_command_timestamp_ = millis();
      this->weather_tx_offset_ = 0;
      this->weather_tx_last_ = App.get_loop_component_start_time();
      return;
    }
#endif
    default:
      break;
  }
  this->send_frame_(command.cmd, command.payload.data(), command.payload.size());
}

void TuyaUART::send_frame_(TuyaCommandType cmd, const uint8_t *payload, size_t len) {
  uint8_t len_hi = (uint8_t) (len >> 8);
  uint8_t len_lo = (uint8_t) (len & 0xFF);
  uint8_t version = 0;

  this->last_command_timestamp_ = millis();

#if ESPHOME_LOG_LEVEL >= ESPHOME_LOG_LEVEL_VERBOSE
  char hex_buf[format_hex_pretty_size(MAX_DATAPOINT_LOG_BYTES)];
  ESP_LOGV(TAG, "Sending Tuya: CMD=0x%02X VERSION=%u DATA=[%s] INIT_STATE=%u", static_cast<uint8_t>(cmd), version,
           format_hex_pretty_to(hex_buf, payload, len), static_cast<uint8_t>(this->init_state_));
#endif

  // The payload may be the one of the first queued command: a UART debug action that runs inside a write only
  // queues, the queue is not processed until the checksum is written
  const bool handling_frame = this->handling_frame_;
  this->handling_frame_ = true;
  this->write_array({0x55, 0xAA, version, (uint8_t) cmd, len_hi, len_lo});
  if (len != 0)
    this->write_array(payload, len);

  const uint8_t header_sum = 0x55 + 0xAA + (uint8_t) cmd + len_hi + len_lo;
  this->write_byte(sum_bytes(payload, len, header_sum));
  this->handling_frame_ = handling_frame;
}

bool TuyaUART::head_on_wire_() const { return this->expected_response_.has_value() || this->resent_; }

#ifdef USE_TUYA_WEATHER
void TuyaUART::continue_weather_tx_() {
  if (this->handling_frame_)
    return;
  this->handling_frame_ = true;
  const std::vector<uint8_t> &frame = this->weather_buffer_;
  const size_t at = this->weather_tx_offset_;
  const size_t chunk = std::min(frame.size() - at, this->parent_->paced_write_room(this->weather_tx_last_));
  if (chunk != 0) {
    this->weather_tx_offset_ += chunk;
    this->weather_tx_last_ = App.get_loop_component_start_time();
    this->write_array(frame.data() + at, chunk);
    const uint32_t now = millis(), baud = this->parent_->get_baud_rate(), end = this->weather_tx_end_;
    this->weather_tx_end_ = (static_cast<int32_t>(now - end) > 0 ? now : end) + (baud == 0 ? 0 : chunk * 10000 / baud);
  } else if (at < frame.size() &&
             static_cast<int32_t>(millis() - this->weather_tx_end_) > static_cast<int32_t>(RESPONSE_TIMEOUT)) {
    if (!this->weather_tx_stalled_) {
      ESP_LOGW(TAG, "Weather data: the UART takes no bytes, the frame and the commands after it wait");
    }
    this->status_set_warning(LOG_STR("UART takes no bytes"));  // again when a restart of the MCU cleared it
    this->weather_tx_stalled_ = true;  // the MCU parser would fill a cut frame from the next command and drop both
  }
  if (this->weather_tx_offset_ == frame.size() && static_cast<int32_t>(millis() - this->weather_tx_end_) >= 0) {
    this->weather_tx_active_ = this->weather_tx_stalled_ = false;
    this->last_command_timestamp_ = millis();
    this->clear_warning_();  // not while heartbeats are missed
  }
  this->handling_frame_ = false;
}
#endif

void TuyaUART::process_command_queue_() {
  // A frame handler only queues: the reply waits end and the commands go out after the whole read,
  // so a reply still in the UART buffer is not counted as missing
  if (this->handling_frame_)
    return;
#ifdef USE_TUYA_WEATHER
  if (this->weather_tx_active_) {
    this->continue_weather_tx_();
    return;
  }
#endif
  uint32_t now = millis();
  uint32_t delay = now - this->last_command_timestamp_;

  // A reply still coming in, or held behind a corrupt length, is waited for. So are bytes not read yet: a timer
  // or a write may call this ahead of the read of a loop that started late
  if (this->expected_response_.has_value() && delay > RESPONSE_TIMEOUT && !this->reader_.receiving() &&
      this->available() == 0) {
    this->expected_response_.reset();
    if (this->command_queue_.empty()) {
      ESP_LOGW(TAG, "Reply wait ended without a queued command");
      this->resent_ = false;
    } else if (!this->resent_ && this->command_queue_.front().cmd != TuyaCommandType::DATAPOINT_DELIVER &&
#ifdef USE_TUYA_WEATHER
               this->command_queue_.front().cmd != TuyaCommandType::WEATHER_DATA &&  // sent again by its service
#endif
               (this->command_queue_.front().cmd != TuyaCommandType::DATAPOINT_QUERY ||
                this->init_state_ != TuyaInitState::INIT_DONE)) {
      // stays at the front of the queue and is sent once more; a datapoint command is sent once, as on some
      // devices every write is a key press, and so is the query that follows a write without a report
      this->resent_ = true;
    } else {
      this->resent_ = false;
      const TuyaCommandType dropped = this->command_queue_.front().cmd;
      const bool has_datapoint_id = !this->command_queue_.front().payload.empty();
      const uint8_t dropped_datapoint_id = has_datapoint_id ? this->command_queue_.front().payload[0] : 0;
#ifdef USE_TUYA_WEATHER
      if (dropped == TuyaCommandType::WEATHER_DATA) {
        this->handling_frame_ = true;  // a command queued by the callback waits until the frame has left the queue
        this->handle_weather_lost_();
        this->handling_frame_ = false;
      }
#endif
      this->command_queue_.erase(command_queue_.begin());
      if (this->init_state_ != TuyaInitState::INIT_DONE && dropped == init_step_query(this->init_state_)) {
        // without a heartbeat the step is tried again by retry_init_. An MCU without the datapoint query is
        // asked three times, then the first report ends the initialization
        const bool query_given_up = dropped == TuyaCommandType::DATAPOINT_QUERY &&
                                    ++this->datapoint_query_misses_ >= MAX_DATAPOINT_QUERY_MISSES;
        this->init_failed_ = this->heartbeat_ && !query_given_up;
        this->log_init_failure_();
        if (query_given_up)
          this->status_set_warning(LOG_STR("MCU does not answer the datapoint query"));
      } else if (dropped == TuyaCommandType::DATAPOINT_DELIVER) {
        // The MCU may have taken it without a report: a datapoint query brings the entities to its real state. Not
        // before the initialization ends, and to an MCU that left three queries unanswered once in 10 min
        if (this->init_state_ == TuyaInitState::INIT_DONE &&
            (this->datapoint_query_misses_ < MAX_DATAPOINT_QUERY_MISSES ||
             millis() - this->datapoint_query_miss_time_ >= DATAPOINT_QUERY_RETRY_INTERVAL) &&
            std::none_of(this->command_queue_.begin(), this->command_queue_.end(),
                         [](const TuyaCommand &c) { return c.cmd == TuyaCommandType::DATAPOINT_QUERY; })) {
          ESP_LOGW(TAG, "Datapoint %u command got no report from the MCU, dropped, datapoints queried",
                   dropped_datapoint_id);
          this->command_queue_.push_back(TuyaCommand{.cmd = TuyaCommandType::DATAPOINT_QUERY, .payload = {}});
          // the restore of an earlier dropped write still waits for the later frames of its query reply
          if (this->queried_datapoint_pending_ && this->queried_datapoint_id_ != dropped_datapoint_id)
            this->defer([this, id = this->queried_datapoint_id_]() { this->republish_datapoint_(id); });
          this->queried_datapoint_pending_ = has_datapoint_id;
          this->queried_datapoint_answered_ = false;
          this->queried_datapoint_id_ = dropped_datapoint_id;
        } else {
          ESP_LOGW(TAG, "Datapoint %u command got no report from the MCU, dropped", dropped_datapoint_id);
          // no query follows: the entities go back to the last value from the MCU, as for a full queue
          if (has_datapoint_id)
            this->defer([this, dropped_datapoint_id]() { this->republish_datapoint_(dropped_datapoint_id); });
        }
      } else if (dropped == TuyaCommandType::DATAPOINT_QUERY && this->init_state_ == TuyaInitState::INIT_DONE) {
        const bool counted_out = this->datapoint_query_misses_ == MAX_DATAPOINT_QUERY_MISSES - 1;
        if (this->datapoint_query_misses_ < MAX_DATAPOINT_QUERY_MISSES)
          this->datapoint_query_misses_++;
        this->datapoint_query_miss_time_ = millis();
        // the query that followed a dropped write: its entities go back to the last value from the MCU
        if (this->queried_datapoint_pending_) {
          this->queried_datapoint_pending_ = false;
          this->defer([this, id = this->queried_datapoint_id_]() { this->republish_datapoint_(id); });
        }
        if (counted_out) {
          ESP_LOGW(TAG,
                   "MCU left %u datapoint queries unanswered, a write without a report is followed by one query "
                   "in 10 min at most",
                   MAX_DATAPOINT_QUERY_MISSES);
        } else {
          ESP_LOGD(TAG, "Datapoint query got no reply, dropped");
        }
      } else if (dropped == TuyaCommandType::HEARTBEAT) {
        // logged and counted below
      } else if (this->init_state_ != TuyaInitState::INIT_DONE) {
        ESP_LOGD(TAG, "Command 0x%02X got no reply at init_state %u", static_cast<uint8_t>(dropped),
                 static_cast<uint8_t>(this->init_state_));
      } else {
        ESP_LOGD(TAG, "Command 0x%02X got no reply, dropped", static_cast<uint8_t>(dropped));
      }
      // in every init state, also where it fails the heartbeat or WiFi step, once until the next reply
      if (dropped == TuyaCommandType::HEARTBEAT) {
        if (!this->heartbeat_missed_) {
          this->heartbeat_missed_ = true;
          ESP_LOGW(TAG, "MCU does not answer heartbeats");
          this->status_set_warning(LOG_STR("MCU does not answer heartbeats"));
        }
#ifdef USE_TUYA_MCU_WATCHDOG
        this->note_missed_heartbeat_();
#endif
      }
    }
  }

#ifdef USE_TUYA_MCU_WATCHDOG_RESET
  if (this->tx_break_active_)
    return;
#endif

  // Left check of delay since last command in case there's ever a command sent by calling send_raw_command_ directly
  // A partial frame kept by an idle flush does not hold commands back; a command clears it, so it cannot merge into
  // the reply
  if (delay <= COMMAND_DELAY || this->reader_.receiving() || this->expected_response_.has_value())
    return;
  // between two exchanges and ahead of the commands that wait: the MCU repeats a report that is not acknowledged
  if (!this->pending_acks_.empty()) {
    const uint8_t ack[] = {this->pending_acks_.front(), 0x00};
    this->pending_acks_.erase(this->pending_acks_.begin());
    if (this->pending_acks_.empty())
      this->ack_drop_logged_ = false;
    this->reader_.drop_kept();
    this->send_frame_(TuyaCommandType::DATAPOINT_REPORT_ASYNC, ack, sizeof(ack));
    return;
  }
  if (!this->command_queue_.empty()) {
    this->reader_.drop_kept();
    this->handling_frame_ = true;
    this->send_raw_command_(this->command_queue_.front());
    this->handling_frame_ = false;
    if (!this->expected_response_.has_value())
      this->command_queue_.erase(command_queue_.begin());
  }
}

#ifdef USE_TUYA_MCU_WATCHDOG
void TuyaUART::note_missed_heartbeat_() {
  this->heartbeat_answers_ = 0;
  if (this->watchdog_missed_heartbeats_ == 0 || ++this->heartbeat_misses_ < this->watchdog_missed_heartbeats_)
    return;
  this->heartbeat_misses_ = 0;
#ifdef USE_TUYA_MCU_WATCHDOG_RESET
  if (this->watchdog_reset_time_ != 0) {
    if (this->tx_break_unconfirmed_) {
      // resets that do not bring the MCU back end in a reboot, like the reboot action not before the working mode reply
      if (this->tx_break_failures_ < MAX_UNANSWERED_RESETS)
        this->tx_break_failures_++;
      if (this->tx_break_failures_ == MAX_UNANSWERED_RESETS && this->working_mode_received_) {
        ESP_LOGE(TAG, "MCU did not answer after %u reset attempts in a row, rebooting", MAX_UNANSWERED_RESETS);
        App.safe_reboot();
        return;
      }
    }
    this->start_tx_break_();
    return;
  }
#endif
  // Tuya's module firmware does not reset itself before the working mode reply
  if (!this->working_mode_received_) {
    // once until the next answered heartbeat: an MCU that is not there would repeat it without end
    if (!this->unarmed_misses_logged_) {
      this->unarmed_misses_logged_ = true;
      ESP_LOGW(TAG, "MCU left %u heartbeats unanswered before the working mode reply, not rebooting",
               this->watchdog_missed_heartbeats_);
    }
    return;
  }
  ESP_LOGE(TAG, "MCU left %u heartbeats unanswered, rebooting", this->watchdog_missed_heartbeats_);
  App.safe_reboot();
}

#ifdef USE_TUYA_MCU_WATCHDOG_RESET
void TuyaUART::start_tx_break_() {
  const bool again = this->tx_break_unconfirmed_;
  const uart::UARTFlushResult flushed = this->flush();
  if (flushed == uart::UARTFlushResult::UART_FLUSH_RESULT_TIMEOUT ||
      flushed == uart::UARTFlushResult::UART_FLUSH_RESULT_FAILED) {
    // a break would cut into the bytes still sent; the next misses try again
    if (this->tx_break_failures_ < MAX_UNANSWERED_RESETS)
      this->tx_break_failures_++;
    this->tx_break_unconfirmed_ = false;
    if (this->tx_break_failures_ == MAX_UNANSWERED_RESETS && this->working_mode_received_) {
      ESP_LOGE(TAG, "MCU did not answer after %u reset attempts in a row, rebooting", MAX_UNANSWERED_RESETS);
      App.safe_reboot();
      return;
    }
    ESP_LOGW(TAG, "UART bus did not finish sending, MCU reset skipped");
    this->status_set_warning(LOG_STR("MCU does not answer heartbeats"));
    return;
  }
  if (!this->parent_->set_tx_break(true)) {
    if (!this->working_mode_received_) {
      // no reboot comes of this count, the working mode reply clears it: while it is not 0 the warning stays
      // until a heartbeat is answered in time
      if (this->tx_break_failures_ < MAX_UNANSWERED_RESETS)
        this->tx_break_failures_++;
      ESP_LOGE(TAG, "UART bus cannot hold TX low");
      this->status_set_warning(LOG_STR("MCU does not answer heartbeats"));
      return;
    }
    ESP_LOGE(TAG, "UART bus cannot hold TX low, rebooting");
    App.safe_reboot();
    return;
  }
  if (again) {
    ESP_LOGE(TAG, "MCU left %u heartbeats unanswered after a reset, holding TX low again",
             this->watchdog_missed_heartbeats_);
  } else {
    ESP_LOGW(TAG, "MCU left %u heartbeats unanswered, holding TX low", this->watchdog_missed_heartbeats_);
  }
  // not the time of this loop pass: the flush above took a part of it and the break would end early
  this->tx_break_start_ = millis();
  this->tx_break_active_ = true;
  this->tx_break_unconfirmed_ = this->tx_break_held_ = true;
  this->mcu_resets_++;
  this->status_set_warning(LOG_STR("MCU does not answer heartbeats"));
}

void TuyaUART::end_tx_break_() {
  this->tx_break_active_ = false;
  if (!this->parent_->set_tx_break(false)) {
    ESP_LOGE(TAG, "UART bus did not release TX after the MCU reset, rebooting");
    App.safe_reboot();
    return;
  }
  // bytes received during the break are not replies to anything sent after it
  this->discard_available();
  this->reader_.reset();
  this->pending_acks_.clear();
  this->ack_drop_logged_ = false;
  // ahead of the commands that waited through the stall: the entities get the state of the MCU first
  std::erase_if(this->command_queue_, [](const TuyaCommand &c) { return c.cmd == TuyaCommandType::DATAPOINT_QUERY; });
  this->command_queue_.insert(this->command_queue_.begin(),
                              TuyaCommand{.cmd = TuyaCommandType::DATAPOINT_QUERY, .payload = std::vector<uint8_t>{}});
  this->process_command_queue_();
}
#endif  // USE_TUYA_MCU_WATCHDOG_RESET
#endif  // USE_TUYA_MCU_WATCHDOG

void TuyaUART::send_command_(TuyaCommand command) {
  command_queue_.push_back(std::move(command));
  process_command_queue_();
}

void TuyaUART::send_empty_command_(TuyaCommandType command) {
  send_command_(TuyaCommand{.cmd = command, .payload = std::vector<uint8_t>{}});
}

void TuyaUART::send_datapoint_command(uint8_t datapoint_id, TuyaDatapointType datapoint_type, const uint8_t *data,
                                      size_t len) {
  this->send_datapoint_write(datapoint_id, datapoint_type, data, len, false);
}

void TuyaUART::send_datapoint_write(uint8_t datapoint_id, TuyaDatapointType datapoint_type, const uint8_t *data,
                                    size_t len, bool forced) {
  std::vector<uint8_t> buffer;
  buffer.reserve(4 + len);
  buffer.push_back(datapoint_id);
  buffer.push_back(static_cast<uint8_t>(datapoint_type));
  buffer.push_back(len >> 8);
  buffer.push_back(len >> 0);
  buffer.insert(buffer.end(), data, data + len);

  // A write that still waits takes the newer value of its datapoint in place: a slow MCU gets the last value, the
  // writes that wait stay at one per datapoint, and a full queue does not drop it. Raw and string values and forced
  // writes can be commands (a cover gets STOP, then OPEN): each of them is sent, in its order
  if (!forced && datapoint_type != TuyaDatapointType::RAW && datapoint_type != TuyaDatapointType::STRING) {
    const size_t first = this->head_on_wire_() ? 1 : 0;
    for (size_t i = this->command_queue_.size(); i-- > first;) {
      TuyaCommand &waiting = this->command_queue_[i];
      if (waiting.cmd != TuyaCommandType::DATAPOINT_DELIVER || waiting.payload.size() < 2 ||
          waiting.payload[0] != datapoint_id)
        continue;
      // the last write of the datapoint only: ahead of a forced, raw or string one the order would change
      const auto waiting_type = static_cast<TuyaDatapointType>(waiting.payload[1]);
      if (waiting.forced || waiting_type == TuyaDatapointType::RAW || waiting_type == TuyaDatapointType::STRING)
        break;
      waiting.payload = std::move(buffer);
      return;
    }
  }
  if (this->command_queue_.size() >= MAX_QUEUED_COMMANDS) {
    ESP_LOGW(TAG, "Datapoint %u command dropped: %u commands wait for the MCU", datapoint_id,
             static_cast<unsigned>(this->command_queue_.size()));
    // The entity published the new value after this call: it goes back to the last value from the MCU
    this->defer([this, datapoint_id]() { this->republish_datapoint_(datapoint_id); });
    return;
  }
  this->send_command_(
      TuyaCommand{.cmd = TuyaCommandType::DATAPOINT_DELIVER, .payload = std::move(buffer), .forced = forced});
}

bool TuyaUART::datapoint_write_waits(uint8_t datapoint_id) const {
  return std::any_of(this->command_queue_.begin(), this->command_queue_.end(), [datapoint_id](const TuyaCommand &c) {
    return c.cmd == TuyaCommandType::DATAPOINT_DELIVER && !c.payload.empty() && c.payload[0] == datapoint_id;
  });
}

void TuyaUART::republish_datapoint_(uint8_t datapoint_id) {
  // a newer write of the datapoint waits: the entities keep its value until the MCU answers it
  if (this->datapoint_write_waits(datapoint_id))
    return;
  if (std::find(this->ignore_mcu_update_on_datapoints_.begin(), this->ignore_mcu_update_on_datapoints_.end(),
                datapoint_id) != this->ignore_mcu_update_on_datapoints_.end()) {
    ESP_LOGW(TAG, "Datapoint %u ignores MCU updates, its entities keep the value not sent", datapoint_id);
    return;
  }
  const TuyaDatapoint *datapoint = this->get_datapoint_(datapoint_id);
  if (datapoint == nullptr) {
    ESP_LOGW(TAG, "No MCU value to restore for datapoint %u, its entities keep the value not sent", datapoint_id);
    return;
  }
  // the stored value itself: it is not copied and no listener changes the stored datapoints
  this->handle_datapoint_(*datapoint, true);
}

void TuyaUART::set_status_pin_() {
  bool is_network_ready = network_is_connected() && remote_is_connected();
  this->status_pin_->digital_write(is_network_ready);
}

uint8_t TuyaUART::get_wifi_status_code_() {
  uint8_t status = 0x02;

  if (network_is_connected()) {
    status = 0x03;

    // Protocol version 3 also supports specifying when connected to "the cloud"
    if (this->protocol_version_ >= 0x03 && remote_is_connected()) {
      status = 0x04;
    }
  } else {
#ifdef USE_CAPTIVE_PORTAL
    if (captive_portal::global_captive_portal != nullptr && captive_portal::global_captive_portal->is_active()) {
      status = 0x01;
    }
#endif
  };

  return status;
}

uint8_t TuyaUART::get_wifi_rssi_() {
#ifdef USE_WIFI
  if (wifi::global_wifi_component != nullptr)
    return wifi::global_wifi_component->wifi_rssi();
#endif

  return 0;
}

void TuyaUART::send_wifi_status_() {
  uint8_t status = this->get_wifi_status_code_();

  if (status == this->wifi_status_) {
    return;
  }

  ESP_LOGD(TAG, "Sending WiFi Status");
  this->wifi_status_ = status;
  this->send_command_(TuyaCommand{.cmd = TuyaCommandType::WIFI_STATE, .payload = std::vector<uint8_t>{status}});
}

#ifdef USE_TIME
void TuyaUART::register_local_time_sync_callback_() {
  if (this->time_sync_callback_registered_) {
    return;
  }
  this->time_id_->add_on_time_sync_callback([this] { this->send_local_time_(); });
  this->time_sync_callback_registered_ = true;
}

void TuyaUART::check_force_time_sync_() {
  ESPTime now = this->time_id_->now();
  if (!now.is_valid() || now.minute == this->last_force_time_sync_minute_)
    return;
  this->last_force_time_sync_minute_ = now.minute;
  this->send_local_time_(true);
}

void TuyaUART::send_local_time_(bool periodic) {
  std::vector<uint8_t> payload;
  ESPTime now = this->time_id_->now();
  if (now.is_valid()) {
    uint8_t year = now.year - 2000;
    uint8_t month = now.month;
    uint8_t day_of_month = now.day_of_month;
    uint8_t hour = now.hour;
    uint8_t minute = now.minute;
    uint8_t second = now.second;
    // Tuya days starts from Monday, esphome uses Sunday as day 1
    uint8_t day_of_week = now.day_of_week - 1;
    if (day_of_week == 0) {
      day_of_week = 7;
    }
    // The forced send repeats every minute, so it stays out of the debug log
    if (periodic) {
      ESP_LOGV(TAG, "Sending local time");
    } else {
      ESP_LOGD(TAG, "Sending local time");
    }
    payload = std::vector<uint8_t>{0x01, year, month, day_of_month, hour, minute, second, day_of_week};
  } else {
    // By spec we need to notify MCU that the time was not obtained if this is a response to a query
    ESP_LOGW(TAG, "Sending missing local time");
    payload = std::vector<uint8_t>{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  }
  this->send_command_(TuyaCommand{.cmd = TuyaCommandType::LOCAL_TIME_QUERY, .payload = payload});
}
void TuyaUART::send_gmt_time_() {
  std::vector<uint8_t> payload;
  ESPTime now = this->time_id_->utcnow();
  if (now.is_valid()) {
    uint8_t year = now.year - 2000;
    uint8_t month = now.month;
    uint8_t day_of_month = now.day_of_month;
    uint8_t hour = now.hour;
    uint8_t minute = now.minute;
    uint8_t second = now.second;
    ESP_LOGD(TAG, "Sending gmt time");
    payload = std::vector<uint8_t>{0x01, year, month, day_of_month, hour, minute, second};
  } else {
    // By spec we need to notify MCU that the time was not obtained if this is a response to a query
    ESP_LOGW(TAG, "Sending missing gmt time");
    payload = std::vector<uint8_t>{0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  }
  this->send_command_(TuyaCommand{.cmd = TuyaCommandType::GMT_TIME_QUERY, .payload = payload});
}
#endif

TuyaInitState TuyaUART::get_init_state() { return this->init_state_; }

}  // namespace esphome::tuya
