#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <numbers>  // required for generated lambda code

namespace esphome::motion {

// ---Data class

struct MotionData {
  // Filled in the constructor: initialized arrays are copied from a constant, which is RAM on ESP8266
  MotionData() {
    std::fill(std::begin(this->acceleration), std::end(this->acceleration), NAN);
    std::fill(std::begin(this->angular_rate), std::end(this->angular_rate), NAN);
  }
  float acceleration[3];
  float angular_rate[3];
  // TODO - compass
};

// indices into data arrays
static constexpr uint8_t X_AXIS = 0;
static constexpr uint8_t Y_AXIS = 1;
static constexpr uint8_t Z_AXIS = 2;

/// Compute the device's in-plane orientation from the gravity vector.
///
/// Returns NAN when the device is flat (lying face up or face down), i.e. when the
/// horizontal component of gravity, normalised by the total acceleration, is below
/// `flat_threshold` (the sine of the minimum tilt angle). Otherwise returns the
/// rotation snapped to the nearest of 0, 90, 180 or 270 degrees, derived from the
/// direction of the horizontal gravity component.
inline float orientation_degrees(const MotionData &data, float flat_threshold) {
  float ax = data.acceleration[X_AXIS];
  float ay = data.acceleration[Y_AXIS];
  float az = data.acceleration[Z_AXIS];
  if (std::isnan(ax) || std::isnan(ay) || std::isnan(az))
    return NAN;
  float mag = std::sqrt(ax * ax + ay * ay + az * az);
  if (mag < 0.1f)
    return NAN;
  // Horizontal component of gravity; near zero when the device lies flat.
  float h = std::sqrt(ax * ax + ay * ay);
  if (h / mag < flat_threshold)
    return NAN;
  // Direction of the horizontal component, snapped to the nearest 90°.
  float angle = std::atan2(ay, ax) * (180.0f / std::numbers::pi_v<float>);
  int quadrant = static_cast<int>(std::lround(angle / 90.0f));
  quadrant = ((quadrant % 4) + 4) % 4;  // normalise to 0..3
  return quadrant * 90.0f;
}

// Persisted calibration. `base_hash` ties the stored matrix to the build-time
// (axis_map / transform_matrix) base; if the base changes the saved calibration
// is ignored. Stored under a stable, ID-derived key so it overwrites in place.
struct CalibrationPref {
  uint32_t base_hash;
  float matrix[9];
} PACKED;

// Main component class
class MotionComponent : public PollingComponent {
 public:
  MotionComponent() {
    MotionComponent::set_identity(this->matrix_);
    MotionComponent::set_identity(this->base_matrix_);
  }

  // Lifecycle
  void setup() override;
  void update() override;
  void dump_config() override;

  void set_matrix(const std::array<float, 9> &m) {
    memcpy(this->base_matrix_, m.data(), sizeof(this->base_matrix_));
    memcpy(this->matrix_, m.data(), sizeof(this->matrix_));
  }
  void set_calibration_key(uint32_t key) { this->pref_key_ = key; }

  /// Calibrate the matrix so the current reading maps to [0, 0, 1] (device flat).
  bool calibrate_level();
  /// Assuming Y-axis rotation only, correct the heading so X/Y align correctly.
  bool calibrate_heading();
  /// Save the current matrix to NVS.
  bool save_calibration();
  /// Restore the build-time (axis_map / transform_matrix) base, discarding calibration,
  /// and persist that base when `save` is set.
  void clear_calibration(bool save = false);

#ifdef USE_MOTION_DATA_PUBLISHER
  HUB_PUBLISHER(data, const MotionData &)
#endif
#ifdef USE_MOTION_TEMPERATURE_PUBLISHER
  HUB_PUBLISHER(temperature, float)
#endif

#ifdef USE_MOTION_TAP
  /// Platforms with a tap block convert this to chip steps and clamp it.
  virtual void set_tap_threshold(float threshold_g);
  // Callback args: (axis after axis_map, negative side)
  template<typename F> void add_on_tap_callback(F &&cb) { this->tap_callback_.add(std::forward<F>(cb)); }
  template<typename F> void add_on_double_tap_callback(F &&cb) { this->double_tap_callback_.add(std::forward<F>(cb)); }
#ifdef USE_MOTION_TRIPLE_TAP
  template<typename F> void add_on_triple_tap_callback(F &&cb) { this->triple_tap_callback_.add(std::forward<F>(cb)); }
#endif
#endif

 protected:
  // platforms must implement this method to update raw data.
  virtual bool update_data(MotionData &data) = 0;

#ifdef USE_MOTION_TAP
  // chip_axis is the sensor's own axis; it is reported in the axis_map frame
  void report_tap_(uint8_t chip_axis, bool chip_negative);
  // Also drops a single tap held by hold_tap_()
  void report_double_tap_(uint8_t chip_axis, bool chip_negative);
  // Called by chips that detect triple taps; a no-op unless on_triple_tap is configured
  void report_triple_tap_(uint8_t chip_axis, bool chip_negative);
  // For chips that report the first tap of a double as a single: hold it for tap_hold_ms_
  void hold_tap_(uint8_t chip_axis, bool chip_negative, uint32_t now);
  // Reports a held single tap once tap_hold_ms_ has passed with no double tap
  void release_held_tap_(uint32_t now);
#endif

  // for mapping axes
  // In code: a braced identity initializer is copied from a RAM constant on ESP8266
  static void set_identity(float m[9]) {
    for (uint8_t i = 0; i < 9; i++)
      m[i] = i % 4 == 0 ? 1.0f : 0.0f;
  }

  float matrix_[9];
  // build-time base (axis_map / transform_matrix); used to detect config changes
  // and to restore on clear_calibration().
  float base_matrix_[9];

  void map_axes_(float output[3], const float input[3]) const {
    output[0] = input[X_AXIS] * this->matrix_[0] + input[Y_AXIS] * this->matrix_[1] + input[Z_AXIS] * this->matrix_[2];
    output[1] = input[X_AXIS] * this->matrix_[3] + input[Y_AXIS] * this->matrix_[4] + input[Z_AXIS] * this->matrix_[5];
    output[2] = input[X_AXIS] * this->matrix_[6] + input[Y_AXIS] * this->matrix_[7] + input[Z_AXIS] * this->matrix_[8];
  }

  uint32_t pref_key_{0};
  uint32_t base_hash_{0};  // hash of base_matrix_, captured in setup()
  ESPPreferenceObject pref_{};

#ifdef USE_MOTION_TAP
  void resolve_tap_axis_(uint8_t chip_axis, bool chip_negative, uint8_t &axis, bool &negative) const;

  LazyCallbackManager<void(uint8_t, bool)> tap_callback_{};
  LazyCallbackManager<void(uint8_t, bool)> double_tap_callback_{};
#ifdef USE_MOTION_TRIPLE_TAP
  LazyCallbackManager<void(uint8_t, bool)> triple_tap_callback_{};
#endif
  uint32_t tap_hold_ms_{0};
  uint32_t tap_held_since_{0};
  uint8_t tap_held_axis_{0};
  bool tap_held_negative_{false};
  bool tap_held_{false};
#endif
};

// --- Actions ---

/// Shared by the calibrate actions: the parent, the save flag and the on_success and on_error automations
class CalibrateActionBase {
 public:
  explicit CalibrateActionBase(MotionComponent *parent) : parent_(parent) {}
  void set_save(bool save) { this->save_ = save; }
#ifdef USE_MOTION_CALIBRATE_ON_SUCCESS
  void set_on_success(void (*callback)()) { this->on_success_ = callback; }
#endif
#ifdef USE_MOTION_CALIBRATE_ON_ERROR
  void set_on_error(void (*callback)()) { this->on_error_ = callback; }
#endif

 protected:
  /// Runs on_success or on_error; with save set, success also needs the save to succeed
  void report_(bool calibrated) {
    const bool success = calibrated && (!this->save_ || this->parent_->save_calibration());
#ifdef USE_MOTION_CALIBRATE_ON_SUCCESS
    if (success && this->on_success_ != nullptr)
      this->on_success_();
#endif
#ifdef USE_MOTION_CALIBRATE_ON_ERROR
    if (!success && this->on_error_ != nullptr)
      this->on_error_();
#endif
  }

  MotionComponent *parent_;
#ifdef USE_MOTION_CALIBRATE_ON_SUCCESS
  void (*on_success_)(){nullptr};
#endif
#ifdef USE_MOTION_CALIBRATE_ON_ERROR
  void (*on_error_)(){nullptr};
#endif
  bool save_{false};
};

template<typename... Ts> class CalibrateLevelAction final : public Action<Ts...>, public CalibrateActionBase {
 public:
  using CalibrateActionBase::CalibrateActionBase;

 protected:
  void play(const Ts &...) override { this->report_(this->parent_->calibrate_level()); }
};

template<typename... Ts> class CalibrateHeadingAction final : public Action<Ts...>, public CalibrateActionBase {
 public:
  using CalibrateActionBase::CalibrateActionBase;

 protected:
  void play(const Ts &...) override { this->report_(this->parent_->calibrate_heading()); }
};

}  // namespace esphome::motion
