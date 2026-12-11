#include "esphome/core/defines.h"
#ifdef USE_COVER_POSITION_CALIBRATION

#include "position_calibration.h"

namespace esphome::cover {

static constexpr size_t TIME = 0;
static constexpr size_t POSITION = 1;

// Returns column `to` at `value` of column `from`. The last point is 1 in both columns, which ends the scan for any
// value, NaN included. The tables hold only floats, so aligned 32-bit loads from PROGMEM are safe on ESP8266.
static float interpolate(const PositionCalibration::Point *points, size_t from, float value, size_t to) {
  for (const auto *point = points + 1;; point++) {
    const auto &prev = point[-1];
    if (value <= (*point)[from] || (*point)[from] >= 1.0f) {
      // Exact at fractions 0 and 1 like std::lerp, so the ends stay exactly 0 and 1, but smaller without an FPU.
      const float fraction = (value - prev[from]) / ((*point)[from] - prev[from]);
      return prev[to] * (1.0f - fraction) + (*point)[to] * fraction;
    }
  }
}

float PositionCalibration::advance_calibrated_(float position, float travel) const {
  const float time = clamp(interpolate(this->points_, POSITION, position, TIME) + travel, 0.0f, 1.0f);
  return interpolate(this->points_, TIME, time, POSITION);
}

}  // namespace esphome::cover

#endif  // USE_COVER_POSITION_CALIBRATION
