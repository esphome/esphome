#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

#include "esphome/components/control_loop/control_method.h"

namespace esphome::pid_loop {

/// PID controller in parallel form.
///   P = kp * (r - y), D = filtered derivative of -y (no setpoint kick), I with back-calculation anti-windup against
///   the clamped output. I is in output units.
/// Direction of action: kp, ki and kd all >= 0 or all <= 0. Plain C++, float only, no allocation.
class PID : public control_loop::ControlMethod {
 public:
  // set_gains() must be called first: the built-in defaults are placeholders, not a usable tuning.

  /// kp: output per unit of error, ki: per unit of error and second, kd: seconds, tf: derivative filter time in
  /// seconds (0 = Td / 10). max_dt: longest step that is integrated in full; a longer one (a busy main loop, a sensor
  /// gap) is integrated as max_dt. The derivative does not use it. 0 = default: 0.5 * Ti with P and I, otherwise no
  /// limit. The caller checks the update interval against it. Returns false and changes nothing if a value is not
  /// finite, the signs are mixed, all gains are zero, tf < 0, max_dt < 0, or kd != 0 with kp = 0 and no tf. Call it
  /// before the first update().
  bool set_gains(float kp, float ki, float kd = 0.0f, float tf = 0.0f, float max_dt = 0.0f);

  bool set_output_limits(float u_min, float u_max) override;

  /// One step in automatic mode. With fresh = false (a repeated sample) the derivative is held for as long as the last
  /// two fresh samples were apart, then fades in proportion to the time since the last one: a sensor that publishes
  /// only on change leaves no offset when it goes quiet. dt <= 0 or not finite: ignored. y or r not finite, or P + D
  /// overflows: output held, dt added to the next valid sample. Returns the clamped output.
  float update(float y, float r, float dt, bool fresh) override;

  /// Keeps the derivative running and stores u_applied unclamped (a non-finite one is ignored). With an integral, the
  /// first valid update() afterwards sets I so that the output continues from u_applied, and integrates only its own
  /// dt; P and PD controllers start from their error.
  void track(float y, float r, float u_applied, float dt, bool fresh) override;
  // Parameters as in use (defaults worked out).
  float get_kp() const { return this->kp_; }
  float get_ki() const { return this->ki_; }
  float get_kd() const { return this->kd_; }
  float get_derivative_filter() const { return this->tf_; }
  float get_tracking_time() const { return this->tt_; }
  float get_output_min() const { return this->u_min_; }
  float get_output_max() const { return this->u_max_; }

 protected:
  static constexpr float NO_LIMIT = std::numeric_limits<float>::infinity();

  /// Input handling of update() and track(). False if the sample is not used; otherwise sets h (time step incl.
  /// skipped samples).
  bool accept_(float y, bool other_inputs_finite, float dt, float &h);
  /// P and D of a valid sample; false if P + D overflows. new_prev: y becomes the derivative's previous sample.
  bool terms_(float y, float r, float h, bool fresh, float &p, float &d, bool &new_prev);
  /// Holds the output, keeps the time for the next sample, restarts the derivative.
  void reject_(float h);
  /// The derivative of the last fresh sample, faded after hd seconds without one (see update()).
  float faded_d_(float hd) const { return hd > this->d_span_ ? this->d_ * (this->d_span_ / hd) : this->d_; }
  void commit_(float y, float h, float d, bool new_prev);
  /// Effective tf, tt and max_dt; false if Ti or Td is not finite, or kd has no filter.
  static bool derive_timing(float kp, float ki, float kd, float tf_user, float max_dt_user, float &tf, float &tt,
                            float &max_dt_out);
  float clamp_(float u) const { return std::clamp(u, this->u_min_, this->u_max_); }
  float rest_() const { return this->clamp_(0.0f); }
  /// Holds the output; u_ may lie outside the limits after track(), from now on the plant gets the clamped value.
  float hold_() {
    this->u_ = this->clamp_(this->u_);
    return this->u_;
  }
  /// Band for I: two output ranges beyond each limit.
  float band_low_() const { return this->u_min_ - 2.0f * (this->u_max_ - this->u_min_); }
  float band_high_() const { return this->u_max_ + 2.0f * (this->u_max_ - this->u_min_); }
  /// I outside its band moved towards it as far as the output stays at the same limit.
  float toward_band_(float i, float base) const;

  // Parameters
  float kp_{1.0f};
  float ki_{0.0f};
  float kd_{0.0f};
  float tf_{0.0f};
  float tt_{0.0f};
  float max_dt_{NO_LIMIT};
  float u_min_{0.0f};
  float u_max_{1.0f};

  // State
  float i_{0.0f};
  float d_{0.0f};       // derivative at the last fresh sample (filter state, not faded)
  float d_span_{0.0f};  // time between the two fresh samples d_ comes from
  float y_prev_{NAN};   // the derivative's previous sample; NaN: none (start, gap)
  float d_h_{0.0f};     // time since y_prev_ was taken, up to the previous step
  float u_{0.0f};
  float pending_dt_{0.0f};   // time of skipped samples
  bool initialized_{false};  // a valid sample was used since the start
  bool tracking_{false};     // last call was track(): the next valid update() sets I
};

}  // namespace esphome::pid_loop
