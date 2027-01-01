#pragma once

// The signal history and the 30 inputs of the thermal forecast model. Plain C++ without ESPHome, so it
// is tested on a PC. Adapted from esphome/forecast_features.h of github.com/nliaudat/tiny-thermal-model;
// the inputs are defined in its docs/forecast-model-spec.md.

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace esphome::tflite_forecast {

/// The inputs, in the order the model was trained with.
static constexpr size_t FEATURE_COUNT = 30;
/// Hours ahead of each model output, in output order.
static constexpr int HORIZON_HOURS[] = {1, 3, 6, 12, 24, 48};
static constexpr size_t HORIZON_COUNT = sizeof(HORIZON_HOURS) / sizeof(HORIZON_HOURS[0]);

/// The present values of the four signals. NaN for one that is missing.
struct Readings {
  float room;     // deg C
  float target;   // deg C
  float outdoor;  // deg C
  float solar;    // W/m^2
};

enum class FeatureStatus {
  FEATURE_STATUS_OK,
  FEATURE_STATUS_SHORT_HISTORY,    // less than 48 hours are recorded
  FEATURE_STATUS_MISSING_READING,  // a signal is missing now
  FEATURE_STATUS_HISTORY_GAP,      // a past value is missing, or a window has under 80 % of its readings
};

/// @brief 48 hours of 15 minute averages of the four signals.
class ForecastHistory {
 public:
  static constexpr int STEPS_PER_HOUR = 4;
  /// Readings expected in one step, one a minute.
  static constexpr int SAMPLES_PER_STEP = 15;
  /// 48 hours, plus the step just closed.
  static constexpr int STEPS = 48 * STEPS_PER_HOUR + 1;

  /// Call once a minute, SAMPLES_PER_STEP times a step. A missing value is left out of the average.
  void add(const Readings &readings) {
    const float values[SIGNALS] = {readings.room, readings.target, readings.outdoor, readings.solar};
    for (int i = 0; i < SIGNALS; i++) {
      this->now_[i] = std::isfinite(values[i]) ? values[i] : NAN;
      if (std::isfinite(values[i])) {
        this->sum_[i] += values[i];
        this->count_[i]++;
      }
    }
  }

  /// Call every 15 minutes: stores the average of the values added since the last call.
  void close_step() {
    this->head_ = (this->head_ + 1) % STEPS;
    for (int i = 0; i < SIGNALS; i++) {
      this->data_[this->head_][i] = this->count_[i] != 0 ? this->sum_[i] / this->count_[i] : NAN;
      this->samples_[this->head_][i] = this->count_[i];
      this->sum_[i] = 0.0f;
      this->count_[i] = 0;
    }
    if (this->filled_ < STEPS)
      this->filled_++;
  }

  /// Whole hours recorded, 0 to 48.
  int hours_filled() const { return this->filled_ == 0 ? 0 : (this->filled_ - 1) / STEPS_PER_HOUR; }

  float room_now() const { return this->now_[ROOM]; }

  /// Write the FEATURE_COUNT model inputs to @p out, whose content is unusable unless OK is returned.
  /// @param hour         Local time of day, 13.5 for 13:30.
  /// @param day_of_year  1 January is 1.
  FeatureStatus features(float hour, int day_of_year, float *out) const {
    const float room = this->now_[ROOM], target = this->now_[TARGET];
    const float outdoor = this->now_[OUTDOOR], solar = this->now_[SOLAR];
    if (std::isnan(room) || std::isnan(target) || std::isnan(outdoor) || std::isnan(solar))
      return FeatureStatus::FEATURE_STATUS_MISSING_READING;
    if (this->filled_ < STEPS)
      return FeatureStatus::FEATURE_STATUS_SHORT_HISTORY;
    size_t n = 0;
    out[n++] = room - ROOM_LEVEL;
    out[n++] = outdoor - room;
    out[n++] = solar / SOLAR_SCALE;
    out[n++] = target - room;
    for (size_t i = 0; i < HORIZON_COUNT; i++)
      out[n++] = this->ago_(HORIZON_HOURS[i] * STEPS_PER_HOUR, ROOM) - room;
    static constexpr int WINDOW_HOURS[][2] = {{0, 3}, {3, 12}, {12, 24}, {24, 48}};
    for (const auto &window : WINDOW_HOURS) {
      const int near = window[0] * STEPS_PER_HOUR, far = window[1] * STEPS_PER_HOUR;
      out[n++] = this->mean_(near, far, ROOM) - room;
      out[n++] = this->mean_(near, far, TARGET) - room;
      out[n++] = this->mean_(near, far, OUTDOOR) - room;
      out[n++] = this->mean_(near, far, SOLAR) / SOLAR_SCALE;
    }
    static constexpr float TWO_PI_F = 6.2831853f;
    out[n++] = std::sin(TWO_PI_F * hour / 24.0f);
    out[n++] = std::cos(TWO_PI_F * hour / 24.0f);
    out[n++] = std::sin(TWO_PI_F * day_of_year / 365.0f);
    out[n++] = std::cos(TWO_PI_F * day_of_year / 365.0f);
    for (size_t i = 0; i < n; i++) {
      if (std::isnan(out[i]))
        return FeatureStatus::FEATURE_STATUS_HISTORY_GAP;
    }
    return FeatureStatus::FEATURE_STATUS_OK;
  }

 private:
  static constexpr int SIGNALS = 4;
  static constexpr int ROOM = 0;
  static constexpr int TARGET = 1;
  static constexpr int OUTDOOR = 2;
  static constexpr int SOLAR = 3;
  static constexpr float ROOM_LEVEL = 21.0f;    // deg C the present room temperature is measured from
  static constexpr float SOLAR_SCALE = 500.0f;  // W/m^2

  /// The average stored @p steps steps before the newest one.
  float ago_(int steps, int signal) const { return this->data_[this->slot_(steps)][signal]; }
  int slot_(int steps) const { return (this->head_ - steps + STEPS) % STEPS; }

  /// The average of the readings in the steps [near, far) ago; NaN if less than 80 % of them are known.
  float mean_(int near, int far, int signal) const {
    float sum = 0.0f;
    int count = 0;
    for (int i = near; i < far; i++) {
      const int slot = this->slot_(i);
      const int samples = this->samples_[slot][signal];
      if (samples != 0) {
        sum += this->data_[slot][signal] * samples;
        count += samples;
      }
    }
    return count * 5 >= (far - near) * SAMPLES_PER_STEP * 4 ? sum / count : NAN;
  }

  float data_[STEPS][SIGNALS]{};
  float now_[SIGNALS]{NAN, NAN, NAN, NAN};
  float sum_[SIGNALS]{};
  uint8_t samples_[STEPS][SIGNALS]{};  // readings behind each average in data_
  uint8_t count_[SIGNALS]{};
  int head_{0};
  int filled_{0};
};

}  // namespace esphome::tflite_forecast
