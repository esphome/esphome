#pragma once

#include <list>
#include <new>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "esphome/components/logger/logger.h"
#include "esphome/components/nextion/nextion.h"
#include "esphome/components/uart/uart_component.h"
#include "esphome/core/application.h"

namespace esphome::nextion::testing {

// Explicit instantiation skips access checks, which lets the tests reach the queue and run the steps of loop() and the
// answer handlers one at a time without making them public on the component
template<std::list<NextionQueue *> Nextion::*Q, void (Nextion::*N)(int), void (Nextion::*S)(const std::string &),
         void (Nextion::*R)(NextionQueue *), bool NextionBase::*U, bool (Nextion::*RQ)(bool), void (Nextion::*PP)(),
         void (Nextion::*RS)(bool), void (Nextion::*PS)(), void (Nextion::*PC)()>
struct NextionAccess {
  friend std::list<NextionQueue *> &queue(Nextion &nextion) { return nextion.*Q; }
  friend void numeric_return(Nextion &nextion, int value) { (nextion.*N)(value); }
  friend void string_return(Nextion &nextion, const std::string &value) { (nextion.*S)(value); }
  friend void release_queue_entry(Nextion &nextion, NextionQueue *entry) { (nextion.*R)(entry); }
  friend void mark_setup(Nextion &nextion) { nextion.*U = true; }
  friend bool remove_from_q(Nextion &nextion, bool report_empty) { return (nextion.*RQ)(report_empty); }
  friend void process_pending(Nextion &nextion) { (nextion.*PP)(); }
  friend void clear_queue(Nextion &nextion) { (nextion.*RS)(false); }
  friend void read_answers(Nextion &nextion) { (nextion.*PS)(); }
  friend void handle_answers(Nextion &nextion) { (nextion.*PC)(); }
};
std::list<NextionQueue *> &queue(Nextion &nextion);
void numeric_return(Nextion &nextion, int value);
void string_return(Nextion &nextion, const std::string &value);
void release_queue_entry(Nextion &nextion, NextionQueue *entry);
void mark_setup(Nextion &nextion);
bool remove_from_q(Nextion &nextion, bool report_empty);
void process_pending(Nextion &nextion);
void clear_queue(Nextion &nextion);
void read_answers(Nextion &nextion);
void handle_answers(Nextion &nextion);
template struct NextionAccess<&Nextion::nextion_queue_, &Nextion::set_numeric_return_, &Nextion::set_string_return_,
                              &Nextion::release_queue_entry_, &Nextion::is_setup_, &Nextion::remove_from_q_,
                              &Nextion::process_pending_in_queue_, &Nextion::reset_, &Nextion::process_serial_,
                              &Nextion::process_nextion_commands_>;

/// Sets the loop clock the component reads through App.get_loop_component_start_time(), as the main loop does at the
/// start of a component's loop(). The guard only publishes the time; it does not restore it on destruction.
inline void set_loop_time(uint32_t now_ms) { LoopBlockingGuard clock{nullptr, nullptr, now_ms}; }

/// Records each command the component writes, and holds what a test makes the display send until it is read
class RecordingUART : public uart::UARTComponent {
 public:
  void write_array(const uint8_t *data, size_t len) override {
    for (size_t i = 0; i < len; i++) {
      if (data[i] != 0xFF) {
        this->current_ += static_cast<char>(data[i]);
      } else if (!this->current_.empty()) {
        // The first of the three 0xFF bytes ends the command
        this->commands.push_back(this->current_);
        this->current_.clear();
      }
    }
  }
  bool peek_byte(uint8_t *data) override {
    if (this->received_.empty())
      return false;
    *data = static_cast<uint8_t>(this->received_[0]);
    return true;
  }
  bool read_array(uint8_t *data, size_t len) override {
    if (this->received_.size() < len)
      return false;
    this->received_.copy(reinterpret_cast<char *>(data), len);
    this->received_.erase(0, len);
    return true;
  }
  size_t available() override { return this->received_.size(); }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif  // defined(USE_ESP8266) || defined(USE_ESP32)

  /// The display sends these bytes and the three 0xFF that end each message
  void send_from_display(const std::string &message) { this->received_ += message + "\xFF\xFF\xFF"; }
  /// Bytes from the display without the terminator, as a damaged message leaves them
  void send_raw_from_display(const std::string &bytes) { this->received_ += bytes; }
  /// The display answers a command with success
  void send_success_answer() { this->send_from_display("\x01"); }
  /// The display sends 0x88 when it is ready after a start; some pages send it when they open
  void send_display_ready() { this->send_from_display("\x88"); }

  std::vector<std::string> commands;

 protected:
  void check_logger_conflict() override {}

  std::string current_;
  std::string received_;
};

/// Stands in for a sensor, switch or text sensor and records the value it receives
class MockComponent : public NextionComponentBase {
 public:
  explicit MockComponent(const std::string &name, NextionQueueType type = NextionQueueType::SENSOR) : type_(type) {
    this->set_variable_name(name);
  }

  NextionQueueType get_queue_type() const override { return this->type_; }
  void set_state_from_int(int state_value, bool publish, bool send_to_nextion) override {
    this->received = true;
    this->int_value = state_value;
  }
  void set_state_from_string(const std::string &state_value, bool publish, bool send_to_nextion) override {
    this->received = true;
    this->str_value = state_value;
  }

  bool received{false};
  int int_value{0};
  std::string str_value;

 protected:
  NextionQueueType type_;
};

/// A sensor that draws a waveform; its values go out after the display has answered the addt command with 0xFE
class WaveformSensor : public NextionComponentBase {
 public:
  explicit WaveformSensor(uint8_t channel) {
    this->set_component_id(1);
    this->set_wave_channel_id(channel);
  }
  NextionQueueType get_queue_type() const override { return NextionQueueType::WAVEFORM_SENSOR; }
  void add_values(size_t count, uint8_t value) { this->wave_buffer_.insert(this->wave_buffer_.end(), count, value); }
  void add_value(uint8_t value) { this->add_values(1, value); }
};

/// Collects what the component logs at warning level and above
class WarningLog {
 public:
  WarningLog() : previous_(logger::global_logger) {
    this->logger_.pre_setup();
    this->logger_.set_log_level(ESPHOME_LOG_LEVEL_WARN);
    this->logger_.add_log_callback([this](uint8_t /*level*/, const char * /*tag*/, const char *message, size_t len) {
      this->lines.emplace_back(message, len);
    });
  }
  ~WarningLog() { logger::global_logger = this->previous_; }

  /// The logged lines that contain `text`
  size_t count(const std::string &text) const {
    size_t found = 0;
    for (const auto &line : this->lines)
      found += line.find(text) != std::string::npos;
    return found;
  }

  std::vector<std::string> lines;

 protected:
  logger::Logger *previous_;
  logger::Logger logger_{0};
};

/// Runs Nextion::loop() at chosen times against a RecordingUART
class NextionTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->uart_.set_baud_rate(115200);
    this->nextion_.set_uart_parent(&this->uart_);
  }
  void TearDown() override {
    // Drops the timer a held-back command planned for this display; later tests use App too
    App.~Application();
    new (&App) Application();
  }

  /// One loop pass of the component at the given time
  void loop_at_(uint32_t now_ms) {
    set_loop_time(now_ms);
    this->nextion_.loop();
  }

  /// The display connects and reports its start, and the setup commands go out at 1620 ms
  void start_display_() {
    // The first pass sends "connect", and a pass more than 500 ms later reads the display's answer
    this->loop_at_(1000);
    this->uart_.send_from_display("comok 1,0,NX4832T035_011R,52,0,0,0");
    this->loop_at_(1600);

    // One pass reads the 0x88, the next sends the setup commands
    this->uart_.send_display_ready();
    this->loop_at_(1610);
    this->loop_at_(1620);
  }

  /// The display connects, reports its start and answers the setup commands, all before 2000 ms
  void connect_display_() {
    this->start_display_();
    for (size_t i = this->nextion_.queue_size(); i > 0; i--)
      this->uart_.send_success_answer();
    this->loop_at_(1630);
    ASSERT_TRUE(this->nextion_.is_setup());
    ASSERT_EQ(this->nextion_.queue_size(), 0u);
  }

  RecordingUART uart_;
  Nextion nextion_;
};

}  // namespace esphome::nextion::testing
