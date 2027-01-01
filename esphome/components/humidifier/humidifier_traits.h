#pragma once

#include <cstdint>
#include <cstring>

#include "esphome/core/helpers.h"
#include "esphome/core/optional.h"

namespace esphome::humidifier {

/// Mode names: a codegen table that outlives the humidifier.
using HumidifierModes = ConstVector<const char *, true>;

class HumidifierTraits {
 public:
  HumidifierTraits() = default;
  HumidifierTraits(const HumidifierTraits &) = delete;
  HumidifierTraits &operator=(const HumidifierTraits &) = delete;

  /// Range clients may request. Returns false and keeps the previous range when the new range is invalid.
  bool set_humidity_range(uint8_t min, uint8_t max, uint8_t step) {
    if (max > 100 || min >= max || step == 0 || (max - min) % step != 0)
      return false;
    this->min_humidity_ = min;
    this->max_humidity_ = max;
    this->humidity_step_ = step;
    return true;
  }
  float get_min_humidity() const { return this->min_humidity_; }
  float get_max_humidity() const { return this->max_humidity_; }
  float get_humidity_step() const { return this->humidity_step_; }

  /// Points at a table that outlives the humidifier; no heap allocation.
  void set_modes(const char *const *modes, size_t count) { this->modes_.assign_static(modes, count); }
  template<size_t N> void set_modes(const char *const (&modes)[N]) { this->set_modes(modes, N); }
  const HumidifierModes &get_modes() const { return this->modes_; }
  /// Index of the mode with this name; mode need not be null-terminated.
  optional<size_t> find_mode(const char *mode, size_t len) const {
    for (size_t i = 0; i < this->modes_.size(); i++) {
      // Length first: strncmp would stop at a NUL inside mode and then read past a shorter name
      if (std::strlen(this->modes_[i]) == len && std::memcmp(this->modes_[i], mode, len) == 0)
        return i;
    }
    return {};
  }

  /// Whether the platform reports if the humidifier is running; without it the activity is unknown.
  bool get_supports_active() const { return this->supports_active_; }
  void set_supports_active(bool supports_active) { this->supports_active_ = supports_active; }

 protected:
  HumidifierModes modes_;
  uint8_t min_humidity_{0};
  uint8_t max_humidity_{100};
  uint8_t humidity_step_{1};
  bool supports_active_{false};
};

}  // namespace esphome::humidifier
