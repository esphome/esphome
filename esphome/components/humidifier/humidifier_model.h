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

// Experimental protocol-independent model. This does not control hardware.
class HumidifierModel {
 public:
  HumidifierModel() = default;
  // Points at a codegen table that outlives the model; no heap allocation.
  void set_modes(const char *const *modes, size_t count) { modes_.assign_static(modes, count); }
  void set_humidity_range(float min, float max, float step) {
    min_ = min;
    max_ = max;
    step_ = step;
  }
  float min_humidity() const { return min_; }
  float max_humidity() const { return max_; }
  float humidity_step() const { return step_; }
  const ConstVector<const char *, true> &modes() const { return modes_; }
  size_t mode_count() const { return modes_.size(); }

  std::optional<uint16_t> find_mode(const char *mode, size_t len) const {
    if (mode == nullptr || len == 0) {
      return std::nullopt;
    }
    for (size_t i = 0; i < modes_.size(); i++) {
      const char *candidate = modes_[i];
      if (candidate != nullptr && std::strlen(candidate) == len && std::memcmp(candidate, mode, len) == 0) {
        return static_cast<uint16_t>(i);
      }
    }
    return std::nullopt;
  }

  bool validate(const HumidifierCommand &command) const {
    if (command.target_humidity && !valid_target_(*command.target_humidity)) {
      return false;
    }
    if (command.mode && *command.mode >= modes_.size()) {
      return false;
    }
    return true;
  }

  bool apply(const HumidifierCommand &command) {
    if (!validate(command)) {
      return false;
    }
    if (command.on) {
      on_ = *command.on;
    }
    if (command.target_humidity) {
      target_humidity_ = *command.target_humidity;
    }
    if (command.mode) {
      mode_index_ = *command.mode;
    }
    return true;
  }

  bool set_current_humidity(float value) {
    if (!valid_humidity(value)) {
      current_humidity_ = std::numeric_limits<float>::quiet_NaN();
      return false;
    }
    current_humidity_ = value;
    return true;
  }
  // Source state can become invalid independently of command validation.
  void clear_target_humidity() { target_humidity_ = std::numeric_limits<float>::quiet_NaN(); }
  void clear_mode() { mode_index_ = NO_MODE; }
  void set_active(bool active) { active_ = active; }
  bool is_on() const { return on_; }
  bool is_active() const { return active_; }
  float current_humidity() const { return current_humidity_; }
  float target_humidity() const { return target_humidity_; }
  const char *mode() const { return mode_index_ < modes_.size() ? modes_[mode_index_] : ""; }

 private:
  static constexpr uint16_t NO_MODE = 0xFFFF;
  static bool valid_humidity(float value) { return std::isfinite(value) && value >= 0 && value <= 100; }
  bool valid_target_(float value) const {
    if (!valid_humidity(value) || value < min_ || value > max_) {
      return false;
    }
    float steps = (value - min_) / step_;
    return std::fabs(steps - std::round(steps)) <= 1e-4f;
  }
  float min_{0}, max_{100}, step_{1};
  ConstVector<const char *, true> modes_;
  uint16_t mode_index_{NO_MODE};
  float current_humidity_{std::numeric_limits<float>::quiet_NaN()};
  float target_humidity_{std::numeric_limits<float>::quiet_NaN()};
  bool on_{false};
  bool active_{false};
};

}  // namespace esphome::humidifier
