#include "adrc.h"

#include <cmath>

namespace esphome::adrc_loop {

bool ADRC::set_gains(float b0, float wc, float wo) {
  if (!std::isfinite(b0) || b0 == 0.0f || !std::isfinite(wc) || wc <= 0.0f || !std::isfinite(wo) || wo <= 0.0f)
    return false;
  float inv_b0 = 1.0f / b0;
  float max_step = MAX_STEP_TIMES_WO / wo;
  if (!std::isfinite(inv_b0))
    return false;
  this->b0_ = b0;
  this->inv_b0_ = inv_b0;
  this->wc_ = wc;
  this->wo_ = wo;
  this->max_step_ = max_step;
  return true;
}

bool ADRC::set_output_limits(float u_min, float u_max) {
  if (!std::isfinite(u_min) || !std::isfinite(u_max) || !(u_min < u_max))
    return false;
  this->u_min_ = u_min;
  this->u_max_ = u_max;
  if (!this->initialized_ && !this->tracking_) {  // keep a warm start value from track()
    this->u_ = this->clamp_(0.0f);
    this->fill_delay_(this->u_);
  }
  return true;
}

bool ADRC::set_input_delay(float *buffer, uint16_t slots, float slot_time) {
  if (slots > 0 && (buffer == nullptr || !std::isfinite(slot_time) || !(slot_time > 0.0f)))
    return false;
  this->delay_buf_ = slots > 0 ? buffer : nullptr;
  this->delay_len_ = slots;
  this->delay_pos_ = 0;
  this->slot_time_ = slot_time;
  this->fill_delay_(this->u_);
  return true;
}

float ADRC::update(float y, float r, float dt, bool /*fresh*/) {
  float h;
  if (!this->accept_(y, std::isfinite(r), dt, h) || !this->observe_(y, r, h, dt)) {
    // u_ may lie outside the limits after track(); from now on the plant gets the clamped value, so the dead time
    // buffer and the observer must see that one as well.
    this->u_ = this->clamp_(this->u_);
    return this->u_;
  }
  float u = (this->wc_ * (r - this->z1_) - this->z2_) * this->inv_b0_;
  if (this->tracking_) {
    // Continue from the applied output. Both sides are clamped, so the offset never exceeds the output range.
    this->bump_ = this->clamp_(this->u_) - this->clamp_(u);
    this->tracking_ = false;
  }
  if (this->bump_ != 0.0f) {
    u = this->clamp_(u) + this->bump_;
    // Over this call's dt, not h: neither the time in track() nor skipped samples may fade the offset.
    float decay = 1.0f - this->wc_ * dt;
    this->bump_ = decay > 0.0f ? this->bump_ * decay : 0.0f;
  }
  this->u_ = this->clamp_(u);
  return this->u_;
}

void ADRC::track(float y, float r, float u_applied, float dt, bool /*fresh*/) {
  bool u_finite = std::isfinite(u_applied);
  float h;
  if (this->accept_(y, u_finite, dt, h)) {
    if (!this->initialized_) {
      this->u_ = u_applied;  // warm start: assume u_applied was applied before
      this->tracking_ = true;
    }
    // A measurement that overflows the estimate is dropped here as in update(); there is no output to hold.
    this->observe_(y, r, h, dt);
  }
  if (!u_finite)
    return;
  this->u_ = u_applied;  // the plant sees it, valid measurement or not
  this->tracking_ = true;
}

bool ADRC::accept_(float y, bool other_inputs_finite, float dt, float &h) {
  if (!std::isfinite(dt) || dt <= 0.0f)
    return false;
  if (!std::isfinite(y) || !other_inputs_finite) {
    if (this->initialized_) {
      // The next valid sample covers this time (before the first one there is no estimate), with the output the
      // plant got in it; the dead time buffer stays in step with time.
      this->pending_dt_ += dt;
      this->pending_u_dt_ += this->delay_advance_(dt) * dt;
    }
    return false;
  }
  h = dt + this->pending_dt_;
  this->pending_dt_ = 0.0f;
  return true;
}

float ADRC::start_disturbance_(float y, float r) const {
  float z2 = -this->b0_ * this->u_;
  float p = this->wc_ * (r - y);
  if (!std::isfinite(p))
    p = 0.0f;  // no setpoint yet
  if (this->clamp_(this->u_ + p * this->inv_b0_) != this->clamp_(this->u_))
    z2 += p;
  return z2;
}

bool ADRC::observe_(float y, float r, float h, float dt) {
  float z1 = this->z1_, z2 = this->z2_, pending_u = this->pending_u_dt_;
  float h_all = h;
  bool initialized = this->initialized_;
  if (!initialized) {
    this->z1_ = y;
    if (this->tracking_)
      this->z2_ = this->start_disturbance_(y, r);
    this->fill_delay_(this->u_);
    this->initialized_ = true;
  }
  if (h > MAX_SUB_STEPS * this->max_step_) {
    // Sensor gap: restart the state estimate from y, keep the disturbance estimate, and assume the held output
    // was applied all along.
    this->z1_ = y;
    this->fill_delay_(this->u_);
    this->pending_u_dt_ = 0.0f;
    return true;
  }
  if (h > dt) {
    // Skipped samples: predict over their time with the output the plant got in it, without correction; the new
    // measurement then corrects over this step only.
    this->z1_ += (h - dt) * this->z2_ + this->pending_u_dt_ * this->b0_;
    this->pending_u_dt_ = 0.0f;
    h = dt;
  }
  float u_obs = this->delay_advance_(dt);
  // Sub-steps with y and u held; at most MAX_SUB_STEPS (+1 for rounding).
  while (h > this->max_step_) {
    this->integrate_(y, this->max_step_, u_obs);
    h -= this->max_step_;
  }
  this->integrate_(y, h, u_obs);
  if (std::isfinite(this->z1_) && std::isfinite(this->z2_)) {
    this->overflowed_ = false;
    return true;
  }
  // A measurement far beyond the range of the estimate (a glitch of 1e38) overflowed it. The sample is dropped as a
  // NaN would be. If the next one overflows as well, the estimate starts over from y, without a disturbance estimate.
  bool again = this->overflowed_;
  this->overflowed_ = !again;
  if (again) {
    this->z1_ = y;
    this->z2_ = 0.0f;
    this->pending_u_dt_ = 0.0f;
    return false;
  }
  this->z1_ = z1;
  this->z2_ = z2;
  this->initialized_ = initialized;
  if (!initialized)
    return false;  // a dropped first sample does not start the estimate, and its time does not count
  this->pending_dt_ = h_all;
  this->pending_u_dt_ = pending_u + u_obs * dt;
  return false;
}

void ADRC::integrate_(float y, float h, float u_obs) {
  float e = this->z1_ - y;
  this->z1_ += h * (this->z2_ + this->b0_ * u_obs - 2.0f * this->wo_ * e);
  this->z2_ -= h * (this->wo_ * this->wo_ * e);
}

float ADRC::delay_advance_(float dt) {
  if (this->delay_len_ == 0)
    return this->u_;
  // Whole slots in the elapsed time, rounded to the nearest, so that small jitter around one slot gives one slot.
  float slots = (this->slot_rest_ + dt) / this->slot_time_;
  if (slots >= static_cast<float>(this->delay_len_)) {
    // The whole buffer has passed: the plant now gets the held output. Mean over the elapsed time.
    float sum = 0.0f;
    for (uint16_t i = 0; i < this->delay_len_; i++)
      sum += this->delay_buf_[i];
    float mean = (sum + (slots - static_cast<float>(this->delay_len_)) * this->u_) / slots;
    this->fill_delay_(this->u_);
    return mean;
  }
  // The rest can be down to -0.5 slot after rounding up, so a very short step gives slightly less than -0.5: no slot.
  auto k = slots < 0.5f ? uint16_t{0} : static_cast<uint16_t>(std::lround(slots));
  this->slot_rest_ += dt - static_cast<float>(k) * this->slot_time_;
  if (k == 0)
    return this->delay_buf_[this->delay_pos_];  // within the current slot
  float sum = 0.0f;
  for (uint16_t i = 0; i < k; i++)
    sum += this->delay_shift_(this->u_);
  return sum / static_cast<float>(k);
}

float ADRC::delay_shift_(float u) {
  float oldest = this->delay_buf_[this->delay_pos_];
  this->delay_buf_[this->delay_pos_] = u;
  if (++this->delay_pos_ >= this->delay_len_)
    this->delay_pos_ = 0;
  return oldest;
}

void ADRC::fill_delay_(float u) {
  this->slot_rest_ = 0.0f;
  for (uint16_t i = 0; i < this->delay_len_; i++)
    this->delay_buf_[i] = u;
}

}  // namespace esphome::adrc_loop
