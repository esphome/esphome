#pragma once

#include <array>

#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"

namespace esphome::cover {

/// Moves the position of a cover that works it out from how long its motor has run.
///
/// Without calibration points the cover moves at a constant speed. The points, a PROGMEM table that code
/// generation builds from `position_calibration`, give the position reached after each share of the full
/// travel time. They run from {0, 0} to {1, 1} and rise strictly in both columns, so one curve serves both
/// directions, whatever their durations.
class PositionCalibration final {
 public:
#ifdef USE_COVER_POSITION_CALIBRATION
  /// {share of the full travel time, measured from closed; position reached}
  using Point = std::array<float, 2>;

  void set_points(const Point *points) { this->points_ = points; }
#endif

  /// Returns `position` moved by `travel`, a share of the full travel time that is negative when closing,
  /// kept within [0, 1].
  float advance(float position, float travel) const {
#ifdef USE_COVER_POSITION_CALIBRATION
    if (this->points_ != nullptr)
      return this->advance_calibrated_(position, travel);
#endif
    return clamp(position + travel, 0.0f, 1.0f);
  }

  /// As above, but kept within [`min_pos`, `max_pos`], which lie within [0, 1]. The bounds are references, as
  /// std::clamp takes them: by value, GCC compiles feedback's call 45 bytes larger on ESP8266.
  float advance(float position, float travel, const float &min_pos, const float &max_pos) const {
#ifdef USE_COVER_POSITION_CALIBRATION
    if (this->points_ != nullptr)
      return clamp(this->advance_calibrated_(position, travel), min_pos, max_pos);
#endif
    return clamp(position + travel, min_pos, max_pos);
  }

#ifdef USE_COVER_POSITION_CALIBRATION
 protected:
  float advance_calibrated_(float position, float travel) const;

  const Point *points_{nullptr};
#endif
};

}  // namespace esphome::cover
