#pragma once

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace esphome::humidifier {

// A command carries only requested changes; false and zero remain meaningful.
struct HumidifierCommand {
  std::optional<bool> on;
  std::optional<float> target_humidity;
  std::optional<std::string> mode;
};

// Experimental protocol-independent model. This does not control hardware.
class HumidifierModel {
 public:
  explicit HumidifierModel(std::vector<std::string> modes) : modes_(std::move(modes)) {}
  void set_modes(std::vector<std::string> modes) { modes_ = std::move(modes); }
  void set_humidity_range(float min, float max, float step) {
    min_ = min;
    max_ = max;
    step_ = step;
  }
  float min_humidity() const { return min_; }
  float max_humidity() const { return max_; }
  float humidity_step() const { return step_; }
  const std::vector<std::string> &modes() const { return modes_; }

  bool validate(const HumidifierCommand &command) const {
    if (command.target_humidity && !valid_target_(*command.target_humidity)) {
      return false;
    }
    if (command.mode && std::find(modes_.begin(), modes_.end(), *command.mode) == modes_.end()) {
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
      mode_ = *command.mode;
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
  void clear_mode() { mode_.clear(); }
  void set_active(bool active) { active_ = active; }
  bool is_on() const { return on_; }
  bool is_active() const { return active_; }
  float current_humidity() const { return current_humidity_; }
  float target_humidity() const { return target_humidity_; }
  const std::string &mode() const { return mode_; }

 private:
  static bool valid_humidity(float value) { return std::isfinite(value) && value >= 0 && value <= 100; }
  bool valid_target_(float value) const {
    if (!valid_humidity(value) || value < min_ || value > max_) {
      return false;
    }
    float steps = (value - min_) / step_;
    return std::fabs(steps - std::round(steps)) <= 1e-4f;
  }
  float min_{0}, max_{100}, step_{1};
  std::vector<std::string> modes_;
  std::string mode_;
  float current_humidity_{std::numeric_limits<float>::quiet_NaN()};
  float target_humidity_{std::numeric_limits<float>::quiet_NaN()};
  bool on_{false};
  bool active_{false};
};

}  // namespace esphome::humidifier
