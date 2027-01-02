#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <type_traits>

#include "esphome/core/entity_base.h"
#include "esphome/core/optional.h"
#include "esphome/core/string_ref.h"
#include "humidifier_traits.h"

namespace esphome::humidifier {

#define LOG_HUMIDIFIER(prefix, type, obj) log_humidifier(TAG, prefix, LOG_STR_LITERAL(type), obj)

class Humidifier;

class HumidifierCall {
 public:
  explicit HumidifierCall(Humidifier &parent) : parent_(parent) {}

  HumidifierCall &set_state(bool state) {
    this->state_ = state;
    return *this;
  }
  HumidifierCall &set_target_humidity(float target_humidity) {
    this->target_humidity_ = target_humidity;
    return *this;
  }
  /// Index into the traits' modes; perform() rejects the call when it is out of range.
  HumidifierCall &set_mode_index(size_t index) {
    this->mode_ = index < INVALID_MODE ? static_cast<uint8_t>(index) : INVALID_MODE;
    return *this;
  }
  /// Looks the name up in the traits; perform() rejects the call when it is not one of them.
  HumidifierCall &set_mode(const char *mode, size_t len);
  HumidifierCall &set_mode(const char *mode) { return this->set_mode(mode, strlen(mode)); }
  HumidifierCall &set_mode(const std::string &mode) { return this->set_mode(mode.data(), mode.size()); }

  /// Sends the call to the platform when every field set is valid; otherwise logs and drops the whole call.
  void perform();

  optional<bool> get_state() const {
    return this->state_ == UNSET ? optional<bool>{} : optional<bool>{this->state_ != 0};
  }
  /// NAN when not set.
  float get_target_humidity() const { return this->target_humidity_; }
  bool has_mode() const { return this->mode_ != UNSET; }
  /// Only meaningful when has_mode().
  uint8_t get_mode_index() const { return this->mode_; }
  /// nullptr when not set.
  const char *get_mode() const;

 protected:
  static constexpr uint8_t UNSET = 0xFF;
  static constexpr uint8_t INVALID_MODE = 0xFE;

  bool validate_() const;

  Humidifier &parent_;
  float target_humidity_{NAN};
  uint8_t state_{UNSET};
  uint8_t mode_{UNSET};
};
// Small and trivially copyable, so a deferred call (web_server) is stored in the scheduler item, not the heap
static_assert(std::is_trivially_copyable_v<HumidifierCall> && (sizeof(void *) != 4 || sizeof(HumidifierCall) <= 12),
              "HumidifierCall must stay trivially copyable and within 12 bytes on 32-bit");

class Humidifier : public EntityBase {
 protected:
  static constexpr uint8_t NO_MODE = 0xFF;

  // First, so these two bytes use the padding at the end of EntityBase
  uint8_t mode_{NO_MODE};
  bool on_ : 1 {false};
  bool active_ : 1 {false};

 public:
  HumidifierTraits traits;

  HumidifierCall make_call() { return HumidifierCall(*this); }

  bool is_on() const { return this->on_; }
  /// Only meaningful when traits.get_supports_active().
  bool is_active() const { return this->active_; }
  float get_current_humidity() const { return this->current_humidity_; }
  float get_target_humidity() const { return this->target_humidity_; }
  /// Empty when the mode is unknown.
  StringRef get_mode() const {
    const auto &modes = this->traits.get_modes();
    return this->mode_ < modes.size() ? StringRef(modes[this->mode_]) : StringRef();
  }

  // State observed from the device, or assumed by an optimistic platform. None of these publish;
  // call publish_state() once they are set. A value that is not valid is stored as unknown.
  /// Also makes the state known, which only a confirmed on/off value does.
  void set_on(bool on) {
    this->on_ = on;
    this->set_has_state(true);
  }
  void set_active(bool active) { this->active_ = active; }
  /// NAN reports the humidity as unknown. Returns false when the value is not a humidity.
  bool set_current_humidity(float current_humidity);
  /// The range and step limit commands only, so a confirmed target only has to be a humidity.
  bool set_target_humidity(float target_humidity);
  /// Index into the traits' modes. Returns false when out of range.
  bool set_mode(size_t index);

  void publish_state();

 protected:
  friend HumidifierCall;

  /// Dispatch the validated call to the device; publish once the state is known.
  virtual void control(const HumidifierCall &call) = 0;

  float current_humidity_{NAN};
  float target_humidity_{NAN};
};

/// Entity header, device class, icon and traits for a platform's dump_config(); use LOG_HUMIDIFIER.
void log_humidifier(const char *tag, const char *prefix, const char *type, Humidifier *obj);

}  // namespace esphome::humidifier
