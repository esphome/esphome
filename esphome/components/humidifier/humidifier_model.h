#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>

#include "esphome/core/helpers.h"

namespace esphome::humidifier {

// A command carries only requested changes; false and zero remain meaningful.
struct HumidifierCommand {
  std::optional<bool> on;
  std::optional<float> target_humidity;
  std::optional<uint16_t> mode;
};

// Protocol-independent state. This does not control hardware.
class HumidifierModel {
 public:
  HumidifierModel() = default;
  // Points at a codegen table that outlives the model; no heap allocation.
  void set_modes(const char *const *modes, size_t count) { this->modes_.assign_static(modes, count); }
  bool set_humidity_range(uint8_t min, uint8_t max, uint8_t step) {
    if (max > 100 || min >= max || step == 0 || step > max - min) {
      return false;
    }
    if ((max - min) % step != 0) {
      return false;
    }
    this->min_ = min;
    this->max_ = max;
    this->step_ = step;
    return true;
  }
  float min_humidity() const { return this->min_; }
  float max_humidity() const { return this->max_; }
  float humidity_step() const { return this->step_; }
  const ConstVector<const char *, true> &modes() const { return this->modes_; }

  std::optional<uint16_t> find_mode(const char *mode, size_t len) const {
    if (mode == nullptr || len == 0) {
      return std::nullopt;
    }
    for (size_t i = 0; i < this->modes_.size(); i++) {
      const char *candidate = this->modes_[i];
      if (candidate != nullptr && std::strlen(candidate) == len && std::memcmp(candidate, mode, len) == 0) {
        return static_cast<uint16_t>(i);
      }
    }
    return std::nullopt;
  }

  bool validate(const HumidifierCommand &command) const {
    if (command.target_humidity && !this->valid_target_(*command.target_humidity)) {
      return false;
    }
    if (command.mode && *command.mode >= this->modes_.size()) {
      return false;
    }
    return true;
  }

  bool apply(const HumidifierCommand &command) {
    if (!this->validate(command)) {
      return false;
    }
    if (command.on) {
      this->on_ = *command.on;
    }
    if (command.target_humidity) {
      this->target_humidity_ = *command.target_humidity;
    }
    if (command.mode) {
      this->mode_index_ = *command.mode;
    }
    return true;
  }

  bool set_current_humidity(float value) {
    if (std::isnan(value)) {
      this->current_humidity_ = value;
      return true;
    }
    if (!valid_humidity(value)) {
      this->current_humidity_ = std::numeric_limits<float>::quiet_NaN();
      return false;
    }
    this->current_humidity_ = value;
    return true;
  }
  // Confirmed values from the device. The step and range limit commands only, so a confirmed target
  // only has to be a humidity. A rejected value clears the field instead of keeping the old one.
  void set_on(bool on) { this->on_ = on; }
  bool set_target_humidity(float value) {
    if (!valid_humidity(value)) {
      this->target_humidity_ = std::numeric_limits<float>::quiet_NaN();
      return false;
    }
    this->target_humidity_ = value;
    return true;
  }
  bool set_mode(uint16_t mode) {
    if (mode >= this->modes_.size()) {
      this->mode_index_ = NO_MODE;
      return false;
    }
    this->mode_index_ = mode;
    return true;
  }
  void set_active(bool active) { this->active_ = active; }
  bool is_on() const { return this->on_; }
  bool is_active() const { return this->active_; }
  float current_humidity() const { return this->current_humidity_; }
  float target_humidity() const { return this->target_humidity_; }
  const char *mode() const { return this->mode_index_ < this->modes_.size() ? this->modes_[this->mode_index_] : ""; }

 private:
  static constexpr uint16_t NO_MODE = 0xFFFF;
  static bool valid_humidity(float value) { return std::isfinite(value) && value >= 0 && value <= 100; }
  bool valid_target_(float value) const {
    if (!valid_humidity(value) || value < this->min_ || value > this->max_) {
      return false;
    }
    float steps = (value - this->min_) / this->step_;
    return std::fabs(steps - std::round(steps)) <= 1e-4f;
  }
  uint8_t min_{0}, max_{100}, step_{1};
  float current_humidity_{std::numeric_limits<float>::quiet_NaN()};
  float target_humidity_{std::numeric_limits<float>::quiet_NaN()};
  ConstVector<const char *, true> modes_;
  uint16_t mode_index_{NO_MODE};
  bool on_{false};
  bool active_{false};
};

}  // namespace esphome::humidifier
