#pragma once

#include <algorithm>
#include <cstdint>

#include "esphome/components/control_loop/control_method.h"

namespace esphome::adrc_loop {

/// First-order ADRC (active disturbance rejection control).
///   Plant model dy/dt = f + b0 * u. An extended state observer estimates y (z1) and the disturbance f (z2);
///   u = (wc * (r - z1) - z2) / b0. The observer gets the clamped output, so there is no windup.
/// Plain C++, float only, no allocation: the dead time buffer comes from the caller.
class ADRC : public control_loop::ControlMethod {
 public:
  /// Longest observer step times wo; a longer step is split into sub-steps.
  static constexpr float MAX_STEP_TIMES_WO = 0.5f;
  /// Most sub-steps per call; a longer step (sensor gap) restarts the estimate from the measurement.
  static constexpr uint8_t MAX_SUB_STEPS = 16;

  /// b0: plant gain (dy/dt per unit of output, its sign is the direction of action), wc: controller bandwidth (1/s),
  /// wo: observer bandwidth (1/s, typically 3..5 * wc). Returns false and changes nothing if a value is not finite,
  /// b0 is 0 or wc or wo is not positive. Call it before the first update(): the defaults are placeholders.
  bool set_gains(float b0, float wc, float wo);

  bool set_output_limits(float u_min, float u_max) override;

  /// Dead time: the observer sees the output from `slots` slots of slot_time seconds ago. The caller owns the buffer of
  /// `slots` floats; 0 slots: no dead time. False if the buffer is null or slot_time is not positive.
  bool set_input_delay(float *buffer, uint16_t slots, float slot_time);

  /// fresh is not used. dt <= 0 or not finite: ignored. y or r not finite: output held, the dead time buffer moves on,
  /// and the next valid sample first predicts over the skipped time. Returns the clamped output.
  float update(float y, float r, float dt, bool fresh) override;

  /// Runs the observer with the output applied so far, then stores u_applied unclamped. The next update() continues
  /// from it and fades the difference to the control law out with 1 / wc, counted over the update() steps.
  void track(float y, float r, float u_applied, float dt, bool fresh) override;

  float get_b0() const { return this->b0_; }
  float get_wc() const { return this->wc_; }
  float get_wo() const { return this->wo_; }
  uint16_t get_input_delay() const { return this->delay_len_; }

 protected:
  /// Input handling of update() and track(). False if the sample is not used; otherwise sets h (time step incl.
  /// skipped samples).
  bool accept_(float y, bool other_inputs_finite, float dt, float &h);
  /// Observer over h in sub-steps, or a restart after a gap. False if the estimate overflowed: the sample is dropped,
  /// after two in a row the estimate starts over from y.
  bool observe_(float y, float r, float h, float dt);
  /// Disturbance to start with after track(): the applied output holds the plant, and the control law continues from
  /// it. The part for the control error is left out where the law stays at its limit without it.
  float start_disturbance_(float y, float r) const;
  void integrate_(float y, float h, float u_obs);
  /// Advances the dead time buffer by dt with the held output; returns the mean output that reached the plant.
  float delay_advance_(float dt);
  /// Pushes u and returns the output from delay_len_ slots ago.
  float delay_shift_(float u);
  void fill_delay_(float u);
  float clamp_(float u) const { return std::clamp(u, this->u_min_, this->u_max_); }

  // Parameters
  float b0_{-1.0f};
  float inv_b0_{-1.0f};
  float wc_{0.1f};
  float wo_{0.4f};
  float u_min_{0.0f};
  float u_max_{1.0f};
  float max_step_{MAX_STEP_TIMES_WO / 0.4f};

  // State
  float z1_{0.0f};
  float z2_{0.0f};
  float u_{0.0f};
  float bump_{0.0f};          // offset after track(), set by the first update() after it
  float pending_dt_{0.0f};    // time of skipped samples
  float pending_u_dt_{0.0f};  // output the observer would have seen in them, times their time

  // Dead time: ring buffer owned by the caller, read and written at the same index (FIFO of length delay_len_)
  float *delay_buf_{nullptr};
  float slot_time_{0.0f};
  float slot_rest_{0.0f};  // time since the last whole slot (may be slightly negative after rounding up)
  uint16_t delay_len_{0};
  uint16_t delay_pos_{0};

  bool initialized_{false};
  bool tracking_{false};    // last call was track(): the next update() sets bump_
  bool overflowed_{false};  // the last sample overflowed the estimate (observe_())
};

}  // namespace esphome::adrc_loop
