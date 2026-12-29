#pragma once

#include <cinttypes>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

namespace esphome::tuya {

// Max bytes to log for datapoint values (larger values are truncated)
static constexpr size_t MAX_DATAPOINT_LOG_BYTES = 16;

enum class TuyaDatapointType : uint8_t {
  RAW = 0x00,      // variable length
  BOOLEAN = 0x01,  // 1 byte (0/1)
  INTEGER = 0x02,  // 4 byte
  STRING = 0x03,   // variable length
  ENUM = 0x04,     // 1 byte
  BITMASK = 0x05,  // 1/2/4 bytes
};

struct TuyaDatapoint {
  uint8_t id;
  TuyaDatapointType type;
  size_t len;
  union {
    bool value_bool;
    int value_int;
    uint32_t value_uint;
    uint8_t value_enum;
    uint32_t value_bitmask;
  };
  std::string value_string;
  std::vector<uint8_t> value_raw;

  /// Log a warning when this datapoint is not of type `expected`, and return it.
  const TuyaDatapoint &expect_type(TuyaDatapointType expected) const;
};

struct TuyaDatapointListener {
  uint8_t datapoint_id;
  Callback<void(const TuyaDatapoint &)> on_datapoint;
  /// Runs only for values the MCU reported, not for a value restored after a dropped write: an
  /// on_datapoint_update trigger, an optimistic entity
  bool reported_only{false};
};

/// Transport-agnostic Tuya controller. Subclasses implement send_datapoint_command(), feed received datapoints
/// to handle_datapoint_(), and call mark_initialized_() once the MCU has reported.
class Tuya : public Component {
 public:
  float get_setup_priority() const override { return setup_priority::LATE; }
  /// Prints each child entity's dump; a transport that overrides it prints its own block first, then calls this
  void dump_config() override {
#ifdef USE_TUYA_DUMP_PUBLISHER
    if (this->dump_publisher_ != nullptr)
      this->dump_publisher_();
#endif
  }
#ifdef USE_TUYA_DUMP_PUBLISHER
  HUB_PUBLISHER(dump)
#endif
  template<typename F> void register_listener(uint8_t datapoint_id, F &&func) {
    this->register_listener_(datapoint_id, Callback<void(const TuyaDatapoint &)>::create(std::forward<F>(func)));
  }
  /// @param reported_only the listener keeps its own value when the last MCU value is restored after a dropped write
  template<typename F> void register_listener(uint8_t datapoint_id, bool reported_only, F &&func) {
    this->register_listener_(datapoint_id, Callback<void(const TuyaDatapoint &)>::create(std::forward<F>(func)),
                             reported_only);
  }
  template<typename F> void register_update_trigger(uint8_t datapoint_id, F &&func) {
    this->register_listener_(datapoint_id, Callback<void(const TuyaDatapoint &)>::create(std::forward<F>(func)), true);
  }
  void set_raw_datapoint_value(uint8_t datapoint_id, const std::vector<uint8_t> &value);
  void set_boolean_datapoint_value(uint8_t datapoint_id, bool value);
  void set_integer_datapoint_value(uint8_t datapoint_id, uint32_t value);
  void set_string_datapoint_value(uint8_t datapoint_id, const std::string &value);
  void set_string_datapoint_value(uint8_t datapoint_id, const char *value);
  void set_enum_datapoint_value(uint8_t datapoint_id, uint8_t value);
  void set_bitmask_datapoint_value(uint8_t datapoint_id, uint32_t value, uint8_t length);
  void force_set_raw_datapoint_value(uint8_t datapoint_id, const std::vector<uint8_t> &value);
  void force_set_boolean_datapoint_value(uint8_t datapoint_id, bool value);
  void force_set_integer_datapoint_value(uint8_t datapoint_id, uint32_t value);
  void force_set_string_datapoint_value(uint8_t datapoint_id, const std::string &value);
  void force_set_string_datapoint_value(uint8_t datapoint_id, const char *value);
  void force_set_enum_datapoint_value(uint8_t datapoint_id, uint8_t value);
  void force_set_bitmask_datapoint_value(uint8_t datapoint_id, uint32_t value, uint8_t length);
  void add_ignore_mcu_update_on_datapoints(uint8_t ignore_mcu_update_on_datapoints) {
    this->ignore_mcu_update_on_datapoints_.push_back(ignore_mcu_update_on_datapoints);
  }
  template<typename F> void add_on_initialized_callback(F &&callback) {
    this->initialized_callback_.add(std::forward<F>(callback));
  }

 protected:
  void register_listener_(uint8_t datapoint_id, Callback<void(const TuyaDatapoint &)> func, bool reported_only = false);
  /// Store a datapoint received from the MCU and notify listeners. A republished value is the stored one: it is not
  /// stored again and skips the listeners that take reported values only.
  void handle_datapoint_(const TuyaDatapoint &datapoint, bool republish = false);
  void mark_initialized_() { this->initialized_callback_.call(); }
  const TuyaDatapoint *get_datapoint_(uint8_t datapoint_id) const;
  void dump_datapoints_();
  void set_numeric_datapoint_value_(uint8_t datapoint_id, TuyaDatapointType datapoint_type, uint32_t value,
                                    uint8_t length, bool forced);
  void set_string_datapoint_value_(uint8_t datapoint_id, const char *value, size_t len, bool forced);
  void set_raw_datapoint_value_(uint8_t datapoint_id, const std::vector<uint8_t> &value, bool forced);

  void log_unknown_datapoint_(uint8_t datapoint_id) const;

  /// Deliver a datapoint value to the MCU over the subclass's transport.
  /// The payload is borrowed for the duration of the call only.
  virtual void send_datapoint_command(uint8_t datapoint_id, TuyaDatapointType datapoint_type, const uint8_t *data,
                                      size_t len) = 0;
  /// The same with the forced flag of the set call: a forced write is a command to the MCU, not a state that a
  /// newer value replaces. A transport that treats both alike keeps this default.
  virtual void send_datapoint_write(uint8_t datapoint_id, TuyaDatapointType datapoint_type, const uint8_t *data,
                                    size_t len, bool forced) {
    this->send_datapoint_command(datapoint_id, datapoint_type, data, len);
  }
  /// Whether a write of the datapoint is not answered yet: the value the MCU reported last is then not the
  /// value it is going to have, and a write of that value is not an unchanged one.
  virtual bool datapoint_write_waits(uint8_t datapoint_id) const { return false; }

  virtual bool expects_mcu_reports() const override { return !this->send_only_; }

  std::vector<TuyaDatapointListener> listeners_;
  std::vector<TuyaDatapoint> datapoints_;
  std::vector<uint8_t> ignore_mcu_update_on_datapoints_{};

 private:
  CallbackManager<void()> initialized_callback_{};
};

}  // namespace esphome::tuya
