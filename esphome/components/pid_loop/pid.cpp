#include "pid.h"

#include <cmath>

namespace esphome::pid_loop {

bool PID::set_gains(float kp, float ki, float kd, float tf) {
  if (!std::isfinite(kp) || !std::isfinite(ki) || !std::isfinite(kd) || !std::isfinite(tf) || tf < 0.0f)
    return false;
  bool all_pos = kp >= 0.0f && ki >= 0.0f && kd >= 0.0f;
  bool all_neg = kp <= 0.0f && ki <= 0.0f && kd <= 0.0f;
  if (!(all_pos || all_neg) || (kp == 0.0f && ki == 0.0f && kd == 0.0f))
    return false;
  float tf_eff, tt_eff, max_dt_eff;
  if (!derive_timing(kp, ki, kd, tf, this->max_dt_user_, tf_eff, tt_eff, max_dt_eff))
    return false;
  this->kp_ = kp;
  this->ki_ = ki;
  this->kd_ = kd;
  this->tf_user_ = tf;
  this->tf_ = tf_eff;
  this->tt_ = tt_eff;
  this->max_dt_ = max_dt_eff;
  return true;
}

bool PID::set_max_dt(float max_dt) {
  if (!std::isfinite(max_dt) || max_dt < 0.0f)
    return false;
  float tf_eff, tt_eff, max_dt_eff;
  if (!derive_timing(this->kp_, this->ki_, this->kd_, this->tf_user_, max_dt, tf_eff, tt_eff, max_dt_eff))
    return false;
  this->max_dt_user_ = max_dt;
  this->max_dt_ = max_dt_eff;
  return true;
}

bool PID::set_output_limits(float u_min, float u_max) {
  if (!std::isfinite(u_min) || !std::isfinite(u_max) || !(u_min < u_max))
    return false;
  this->u_min_ = u_min;
  this->u_max_ = u_max;
  if (!this->initialized_ && !this->tracking_) {  // keep a warm start value from track()
    this->i_ = this->rest_();
    this->u_ = this->i_;
  }
  return true;
}

float PID::update(float y, float r, float dt, bool fresh) {
  float h, p, d;
  bool new_prev;
  if (!this->accept_(y, std::isfinite(r), dt, h) || !this->terms_(y, r, h, fresh, p, d, new_prev)) {
    // u_ may lie outside the limits after track(); from now on the plant gets the clamped value.
    this->u_ = this->clamp_(this->u_);
    return this->u_;
  }
  float base = p + d;
  // First step after track(): choose I so that the output continues from the applied one (only with an integral,
  // which takes the shift back over time).
  bool transfer = this->tracking_ && this->ki_ != 0.0f;
  float i = this->toward_band_(transfer ? this->clamp_(this->u_) - base : this->i_, base);
  // The time spent tracking is not integrated: the error then was not this controller's doing.
  float h_int = this->tracking_ ? std::fmin(h, dt) : h;
  float v = base + i;
  if (!std::isfinite(v)) {
    this->reject_(h);
    this->u_ = this->clamp_(this->u_);
    return this->u_;
  }
  float u = this->clamp_(v);
  if (this->ki_ != 0.0f && h_int <= this->max_dt_) {  // no integration over a sensor gap
    // Back-calculation: pull I towards the value that would just reach the limit. Per step the correction can cancel
    // the integral step and move I by at most one output range more, so I cannot wind up beyond the limit, and a
    // single wild measurement (huge P with a saturated output) moves I by little.
    float span = this->u_max_ - this->u_min_;
    float integral = this->ki_ * (r - y) * h_int;
    float gain = h_int / (this->tt_ + h_int);
    float back = (u - v) * gain;
    float back_max = std::fabs(integral) + span * gain;
    back = std::clamp(back, -back_max, back_max);
    float i_new = i + (integral + back);
    // Band for I; if I is already outside (see toward_band_()), it may only move towards the band.
    float i_low = std::fmin(this->u_min_ - 2.0f * span, i);
    float i_high = std::fmax(this->u_max_ + 2.0f * span, i);
    i_new = std::clamp(i_new, i_low, i_high);
    if (std::isfinite(i_new))
      i = i_new;
  }
  this->i_ = i;
  this->tracking_ = false;
  this->u_ = u;
  this->commit_(y, h, d, new_prev);
  return u;
}

void PID::track(float y, float r, float u_applied, float dt, bool fresh) {
  bool u_finite = std::isfinite(u_applied);
  float h, p, d;
  bool new_prev;
  if (this->accept_(y, std::isfinite(r) && u_finite, dt, h) && this->terms_(y, r, h, fresh, p, d, new_prev))
    this->commit_(y, h, d, new_prev);  // keeps the derivative running; I is set by the next update()
  if (!u_finite)
    return;
  this->u_ = u_applied;  // the plant sees it, valid measurement or not
  this->tracking_ = true;
}

float PID::toward_band_(float i, float base) const {
  float span = this->u_max_ - this->u_min_;
  float low = this->u_min_ - 2.0f * span, high = this->u_max_ + 2.0f * span;
  float v = base + i;
  if (i < low) {
    if (v >= this->u_max_)
      return low;  // the output stays at the upper limit
    if (v <= this->u_min_)
      return std::fmin(low, this->u_min_ - base);  // as far as it stays at the lower limit
  } else if (i > high) {
    if (v <= this->u_min_)
      return high;
    if (v >= this->u_max_)
      return std::fmax(high, this->u_max_ - base);
  }
  return i;
}

bool PID::accept_(float y, bool other_inputs_finite, float dt, float &h) {
  if (!std::isfinite(dt) || dt <= 0.0f)
    return false;
  if (!std::isfinite(y) || !other_inputs_finite) {
    this->pending_dt_ += dt;  // the next valid sample covers this time
    return false;
  }
  h = dt + this->pending_dt_;
  this->pending_dt_ = 0.0f;
  return true;
}

bool PID::terms_(float y, float r, float h, bool fresh, float &p, float &d, bool &new_prev) {
  p = this->kp_ * (r - y);
  float hd = this->d_h_ + h;  // time since the previous sample of the derivative
  new_prev = true;
  bool has_prev = !std::isnan(this->y_prev_);
  // No gap check here: over a long time the filtered derivative tends to the mean slope, which is what happened.
  if (this->kd_ == 0.0f || !has_prev) {
    d = 0.0f;
    // A repeated sample is not a new reference: the next fresh one is compared with the last fresh one, so its
    // time span covers the whole time between them (also with kd = 0, for a kd set later).
    new_prev = fresh || !has_prev;
  } else if (!fresh) {
    d = this->faded_d_(hd);
    new_prev = false;
  } else {
    // The filter continues from the derivative given out last (faded up to the previous step), so a fresh sample
    // after a quiet time does not bring back the derivative from before it.
    d = (this->tf_ * this->faded_d_(this->d_h_) - this->kd_ * (y - this->y_prev_)) / (this->tf_ + hd);
  }
  if (std::isfinite(p + d))
    return true;
  this->reject_(h);
  return false;
}

void PID::reject_(float h) {
  this->pending_dt_ = h;
  this->y_prev_ = NAN;
  this->d_ = 0.0f;
  this->d_span_ = 0.0f;
  this->d_h_ = 0.0f;
}

void PID::commit_(float y, float h, float d, bool new_prev) {
  if (new_prev) {
    this->d_ = d;
    this->d_span_ = this->d_h_ + h;
    this->y_prev_ = y;
    this->d_h_ = 0.0f;
  } else {
    this->d_h_ += h;  // d_ stays the fresh value; the faded one is worked out from the time
  }
  this->initialized_ = true;
}

bool PID::derive_timing(float kp, float ki, float kd, float tf_user, float max_dt_user, float &tf, float &tt,
                        float &max_dt_out) {
  bool has_ti = kp != 0.0f && ki != 0.0f;
  float ti = has_ti ? kp / ki : 0.0f;  // > 0: the gains have the same sign
  float td = kp != 0.0f ? kd / kp : 0.0f;
  if (!std::isfinite(ti) || !std::isfinite(td) || (has_ti && !(ti > 0.0f)))
    return false;
  tf = tf_user > 0.0f ? tf_user : 0.1f * td;
  if (kd != 0.0f && !(tf > 0.0f))
    return false;  // kd without a filter (kp = 0 and no tf, or Td too small)
  // Anti-windup time constant; without Ti none (no integral, or a pure I controller held exactly at the limit).
  tt = has_ti ? std::fmin(std::fmax(std::sqrt(ti * td), 0.3f * ti), ti) : 0.0f;
  max_dt_out = max_dt_user > 0.0f ? max_dt_user : (has_ti ? 0.5f * ti : NO_LIMIT);
  return std::isfinite(tf) && std::isfinite(tt);
}

}  // namespace esphome::pid_loop
