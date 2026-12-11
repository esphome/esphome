#include "mq_gas_sensor.h"

#include <algorithm>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>

#include "esphome/core/application.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

namespace esphome::mq_gas_sensors {

ESPHOME_LOG_TAG(TAG, "mq_gas_sensors");

/// Indexed by `RegressionMethod - 1`, so the order matches the enum values.
PROGMEM_STRING_TABLE(RegressionMethodNames, "exponential", "linear", "inverse");

/// Human readable name of a `RegressionMethod` value.
static const LogString *regression_method_name(RegressionMethod method) {
  return RegressionMethodNames::get_log_str(static_cast<uint8_t>(method) - 1, 0);
}

#ifdef USE_MQ_GAS_SENSORS_LOG_SENSOR
void MQGasSensor::publish_log_(LogSeverity level, const char *message) {
  if (this->log_sensor_ == nullptr)
    return;
  if (level == LogSeverity::LOG_SEVERITY_VERBOSE) {
    // The per-update line: at a 1 s update interval a text state per second would
    // flood the Home Assistant recorder, so it is mirrored at most every
    // LOG_SENSOR_VERBOSE_INTERVAL_MS (the console log keeps every line).
    const uint32_t now = App.get_loop_component_start_time();
    if (this->last_log_sensor_verbose_ != 0 && now - this->last_log_sensor_verbose_ < LOG_SENSOR_VERBOSE_INTERVAL_MS)
      return;
    this->last_log_sensor_verbose_ = now;
  }
  this->log_sensor_->publish_state(message);
}
#endif

void MQGasSensor::log_message_(LogSeverity level, const LogString *format, ...) {
  char message[LOG_BUFFER_SIZE];
  // A failed `snprintf` leaves the buffer untouched, and the message below is both
  // logged and published as a string, so it must never be uninitialized.
  message[0] = '\0';
  const int prefix = std::snprintf(message, sizeof(message), "'%s %s': ", this->type_.c_str(), this->gas_.c_str());
  // A failed or truncated prefix must not take the message with it: the body is what
  // carries the fault, so it is formatted from the start of the buffer when the
  // prefix does not leave room for it.
  size_t used = 0;
  if (prefix > 0 && static_cast<size_t>(prefix) < sizeof(message) - 1) {
    used = static_cast<size_t>(prefix);
  } else {
    message[0] = '\0';
  }
  va_list args;
  va_start(args, format);
#ifdef USE_ESP8266
  // The format is in flash (see LOG_STR), so it is read from there with the
  // `_P` variant - the same call the logger itself makes.
  vsnprintf_P(message + used, sizeof(message) - used, LOG_STR_ARG(format), args);
#else
  std::vsnprintf(message + used, sizeof(message) - used, LOG_STR_ARG(format), args);
#endif
  va_end(args);

  switch (level) {
    case LogSeverity::LOG_SEVERITY_ERROR:
      ESP_LOGE(TAG, "%s", message);
      break;
    case LogSeverity::LOG_SEVERITY_WARN:
      ESP_LOGW(TAG, "%s", message);
      break;
    case LogSeverity::LOG_SEVERITY_INFO:
      ESP_LOGI(TAG, "%s", message);
      break;
    case LogSeverity::LOG_SEVERITY_DEBUG:
      ESP_LOGD(TAG, "%s", message);
      break;
    default:
      ESP_LOGV(TAG, "%s", message);
      break;
  }

#ifdef USE_MQ_GAS_SENSORS_LOG_SENSOR
  this->publish_log_(level, message);
#endif
}

void MQGasSensor::log_reading_(float ppm) {
  if (!this->log_ppm_ || !std::isfinite(ppm))
    return;
  // Console only: the detailed chain is what reaches `log_sensor_` (rate
  // limited there), and a text state per second would flood the recorder.
  ESP_LOGI(TAG, "'%s %s': %.1f ppm", this->type_.c_str(), this->gas_.c_str(), ppm);
}

void MQGasSensor::setup() {
  if (this->calibration_enabled_) {
    this->calibration_pending_ = true;
    this->set_timeout(CALIBRATION_START_ID, this->calibration_delay_, [this]() { this->begin_calibration_(); });
    this->log_message_(LogSeverity::LOG_SEVERITY_INFO,
                       LOG_STR("R0 calibration in %" PRIu32 " s - the sensor must be in clean air"),
                       this->calibration_delay_ / 1000);
  }

  this->disable_loop();
}

void MQGasSensor::dump_config() {
  LOG_SENSOR("", "MQ gas sensor", this);
  LOG_UPDATE_INTERVAL(this);
  ESP_LOGCONFIG(TAG,
                "  Type: %s, target gas: %s\n"
                "  Curve: %s (a=%.6g, b=%.6g)\n"
                "  VCC: %.2f V, RL: %.2f kOhm, AO multiplier: x%.3f, range: %.1f - %.1f ppm\n"
                "  RS/R0 in clean air: %.2f\n"
                "  AO samples per reading: %u, calibration: %s, sample spacing: %" PRIu32 " ms",
                this->type_.c_str(), this->gas_.c_str(), LOG_STR_ARG(regression_method_name(this->regression_method_)),
                this->a_, this->b_, this->vcc_, this->rl_, this->voltage_multiplier_, this->min_ppm_, this->max_ppm_,
                this->ratio_in_clean_air_, static_cast<unsigned>(this->samples_),
                this->calibration_enabled_ ? LOG_STR_LITERAL("enabled") : LOG_STR_LITERAL("disabled"),
                this->sample_interval_);
  if (this->has_r0()) {
    ESP_LOGCONFIG(TAG, "  R0: %.4f kOhm (%s)", this->r0_,
                  this->calibration_enabled_ ? LOG_STR_LITERAL("calibrated") : LOG_STR_LITERAL("configured"));
  } else {
    ESP_LOGCONFIG(TAG, "  R0: not available yet");
  }
}

float MQGasSensor::sample_voltage_() {
  float sum = 0.0f;
  this->sample_count_ = 0;
  for (uint8_t i = 0; i < this->samples_; i++) {
    const float sample = this->source_->sample();
    // A conversion the sampler could not complete is not a measurement: drop it
    // instead of letting one NaN poison the average of the whole window.
    if (!std::isfinite(sample))
      continue;
    sum += sample;
    this->sample_count_++;
  }
  if (this->sample_count_ == 0)
    return NAN;
  return (sum / static_cast<float>(this->sample_count_)) * this->voltage_multiplier_;
}

float MQGasSensor::current_rs_() const { return mqmath::rs_from_voltage(this->sensor_voltage_, this->vcc_, this->rl_); }

float MQGasSensor::current_ratio_() const {
  return mqmath::ratio_from_rs(this->rs_, this->r0_, this->correction_factor_, this->ratio_mode_);
}

float MQGasSensor::read_ppm_() {
  const float ppm = mqmath::ppm_from_ratio(this->a_, this->b_, this->ratio_, this->regression_method_);
  if (!std::isfinite(ppm))
    return NAN;
  return mqmath::clamp_ppm(ppm, this->min_ppm_, this->max_ppm_);
}

void MQGasSensor::publish_diagnostics_() {
  PUBLISH_STATE(this->voltage_sensor_, this->sensor_voltage_);
  PUBLISH_STATE(this->rs_sensor_, this->rs_);
  PUBLISH_STATE(this->ratio_sensor_, this->ratio_);
}

void MQGasSensor::publish_fault_diagnostics_() {
  // The voltage is a real reading even when no resistance can be derived from
  // it; RS and the ratio are not, and 0 kOhm would look like a measurement.
  this->rs_ = NAN;
  this->ratio_ = NAN;
  this->publish_diagnostics_();
}

void MQGasSensor::update() {
  if (this->is_failed())
    return;

  if (this->calibrating_) {
    // The R0 is about to change: never keep a value that was computed with the
    // previous one. The message also reaches `log_sensor:`.
    this->publish_state(NAN);
    this->log_message_(LogSeverity::LOG_SEVERITY_VERBOSE,
                       LOG_STR("update skipped, a calibration is running - the sensor must be in clean air"));
    return;
  }

  if (this->calibration_pending_) {
    this->publish_state(NAN);
    return;
  }

  this->sensor_voltage_ = this->sample_voltage_();
  if (!std::isfinite(this->sensor_voltage_)) {
    // The sampler itself could not produce a conversion: this is not the same
    // fault as a wiring that reads 0 V, and pointing at the AO wiring would hide
    // a failed ADC or I2C device.
    if (!this->warned_sampler_failure_) {
      this->warned_sampler_failure_ = true;
      this->wiring_warning_ = true;
      this->log_message_(LogSeverity::LOG_SEVERITY_WARN,
                         LOG_STR("the voltage sampler returned no reading - check the sampler (I2C bus, ADC)"));
    }
    this->status_set_warning(LOG_STR("the voltage sampler returned no reading"));
    this->publish_fault_diagnostics_();
    this->publish_state(NAN);
    return;
  }
  if (this->sample_count_ < this->samples_) {
    // A sampler that answers only part of the window is degrading without failing
    // outright; the average still uses what came back, so say so once.
    if (!this->warned_partial_window_) {
      this->warned_partial_window_ = true;
      this->log_message_(LogSeverity::LOG_SEVERITY_WARN,
                         LOG_STR("only %u of %u conversions returned a reading - check the sampler (I2C bus, ADC)"),
                         static_cast<unsigned>(this->sample_count_), static_cast<unsigned>(this->samples_));
    }
  } else {
    this->warned_partial_window_ = false;
  }
  if (!this->voltage_usable_(this->sensor_voltage_)) {
    if (!this->warned_low_voltage_) {
      this->warned_low_voltage_ = true;
      this->log_message_(LogSeverity::LOG_SEVERITY_WARN,
                         LOG_STR("analog output reads %.4f V - open circuit, missing supply or bad "
                                 "divider? check the AO wiring (RS would be invalid)"),
                         this->sensor_voltage_);
      this->wiring_warning_ = true;
    }
    // Raised on every update while the fault lasts, not only when it appears: any
    // other warning that cleared the status must not hide it.
    this->status_set_warning(LOG_STR("analog output reads at or below 0.01 V - check the AO wiring"));
    this->publish_fault_diagnostics_();
    this->publish_state(NAN);
    return;
  }
  bool saturated = false;
  if (this->sensor_voltage_ >= this->vcc_) {
    // A sensor whose resistance collapses drives its output to the supply, and the
    // supply itself can sit a few percent above the configured `vcc:`. Up to the
    // tolerance that is the top of the measuring range; beyond it the reading cannot
    // come from the sensor the configuration describes.
    saturated = this->sensor_voltage_ <= this->vcc_ * (1.0f + SATURATION_TOLERANCE);
    if (!saturated) {
      if (!this->warned_high_voltage_) {
        this->warned_high_voltage_ = true;
        this->log_message_(LogSeverity::LOG_SEVERITY_WARN,
                           LOG_STR("analog output reads %.4f V, above the configured vcc (%.2f V) by more than "
                                   "%.0f %% - check 'vcc:' and the divider"),
                           this->sensor_voltage_, this->vcc_, SATURATION_TOLERANCE * 100.0f);
        this->wiring_warning_ = true;
      }
      // See the low-voltage branch: the status warning is a state, not an event.
      this->status_set_warning(LOG_STR("analog output is far above vcc - check 'vcc:' and the divider"));
      this->publish_fault_diagnostics_();
      this->publish_state(NAN);
      return;
    }
  }
  // The wiring reads as expected again, so both voltage faults are over and the
  // status warning raised for them goes away with them. A warning raised for the
  // ratio (below) or by a failed calibration is not this component's to clear
  // here, so only a wiring warning is cleared.
  this->warned_sampler_failure_ = false;
  this->warned_low_voltage_ = false;
  this->warned_high_voltage_ = false;
  if (this->wiring_warning_) {
    this->wiring_warning_ = false;
    this->refresh_status_warning_();
  }

  if (!this->has_r0()) {
    // Exactly one of `r0:` and `calibration:` is configured, so an unknown R0 here
    // is a boot calibration that has not succeeded; `finish_calibration_()` logged
    // the cause and raised the warning.
    // The voltage and RS are real readings even without R0, so the diagnostics
    // that show the wiring keep working; the ratio and the ppm need R0 and stay
    // unknown until it is known. At the supply rail RS has collapsed, so the same 0
    // a saturated reading with R0 reports is used instead of the negative RS that
    // `current_rs_()` would derive from the voltage.
    this->rs_ = saturated ? 0.0f : this->current_rs_();
    this->ratio_ = NAN;
    this->publish_diagnostics_();
    this->publish_state(NAN);
    return;
  }

  if (saturated) {
    // RS has collapsed to 0. The curve decides what that means: one that grows as
    // the ratio falls reports its top, which is a real high concentration and must
    // not look like a broken sensor; one that falls there has no concentration to
    // report, and the maximum would contradict the configured curve.
    // At the rail RS is 0, so the corrected ratio is the correction factor itself
    // (clamped at zero like the reading path); evaluating the curve at 0 would
    // report the wrong end when a correction offset is configured.
    const float rail_ratio = std::max(this->correction_factor_, 0.0f);
    const float saturation_ppm =
        mqmath::rail_ppm(this->a_, this->b_, this->regression_method_, this->ratio_mode_, this->correction_factor_);
    this->rs_ = 0.0f;
    // In r0_rs mode R0/RS grows without bound when RS reaches zero, so there is no
    // finite ratio to report; the PPM above uses the curve's limit at that end.
    this->ratio_ =
        this->ratio_mode_ == RatioMode::RATIO_MODE_R0_RS || !std::isfinite(saturation_ppm) ? NAN : rail_ratio;

    // The rail limit is clamped like a normal reading: a curve at the top of the
    // range reports the ceiling, one with a positive correction offset reports its
    // finite value there. Only a curve with no usable value - zero, or not
    // evaluable - is reported as unknown.
    const float ppm = mqmath::clamp_ppm(saturation_ppm, this->min_ppm_, this->max_ppm_);
    if (!std::isfinite(ppm) || ppm <= 0.0f) {
      if (!this->warned_unusable_ratio_) {
        this->warned_unusable_ratio_ = true;
        this->log_message_(LogSeverity::LOG_SEVERITY_WARN,
                           LOG_STR("V=%.4f V is at the supply, but the configured curve has no value there - "
                                   "publishing unknown"),
                           this->sensor_voltage_);
      }
      this->status_set_warning(LOG_STR("the input is saturated, but the curve has no value there"));
      this->publish_diagnostics_();
      this->publish_state(NAN);
      return;
    }

    // A ratio fault from an earlier update is over: this is a valid reading.
    this->clear_ratio_warning_();
    this->log_reading_(ppm);
    this->warn_ceiling_(ppm);
    this->log_message_(LogSeverity::LOG_SEVERITY_VERBOSE,
                       LOG_STR("V=%.4f V is at the supply - the sensor is saturated, reporting the top of the range"),
                       this->sensor_voltage_);
    this->publish_diagnostics_();
    this->publish_state(ppm);
    return;
  }

  this->rs_ = this->current_rs_();
  this->ratio_ = this->current_ratio_();
  const float ppm = this->read_ppm_();

  if (!std::isfinite(ppm)) {
    // The wiring reads fine but the ratio is unusable: the curve cannot evaluate
    // it for the coefficients and mode in use. Publishing unknown in silence would
    // look like a sensor that simply reads nothing.
    if (!this->warned_unusable_ratio_) {
      this->warned_unusable_ratio_ = true;
      this->log_message_(LogSeverity::LOG_SEVERITY_WARN,
                         LOG_STR("V=%.4f V, RS=%.4f kOhm gives ratio %.4f, which the curve cannot evaluate - check "
                                 "'correction_factor:' and the coefficients"),
                         this->sensor_voltage_, this->rs_, this->ratio_);
    }
    // Raised on every update, not only the first one: every reading is unknown for
    // as long as the ratio stays unusable, and nothing else may report the
    // component as healthy while that is the case.
    this->status_set_warning(
        LOG_STR("the ratio is not a measurement - check 'correction_factor:' and the coefficients"));
    this->publish_diagnostics_();
    this->publish_state(NAN);
    return;
  }
  this->clear_ratio_warning_();
  this->warn_ceiling_(ppm);

  this->log_reading_(ppm);
  this->log_message_(LogSeverity::LOG_SEVERITY_VERBOSE, LOG_STR("V=%.4f V, RS=%.4f kOhm, ratio=%.4f -> %.1f ppm"),
                     this->sensor_voltage_, this->rs_, this->ratio_, ppm);

  this->publish_diagnostics_();
  this->publish_state(ppm);
}

void MQGasSensor::refresh_status_warning_() {
  // The status slot holds one warning: when a fault that raised it ends, a warning
  // that is still current has to be restated.
  if (this->r0_warning_ != nullptr) {
    this->status_set_warning(this->r0_warning_);
  } else {
    this->status_clear_warning();
  }
}

void MQGasSensor::clear_ratio_warning_() {
  // A valid reading ends a ratio fault from an earlier update. The saturated branch
  // publishes the top of the range without going through the curve, so it has to
  // clear the fault itself.
  if (!this->warned_unusable_ratio_)
    return;
  this->warned_unusable_ratio_ = false;
  this->refresh_status_warning_();
}

void MQGasSensor::warn_ceiling_(float ppm) {
  // The value is clamped to the range and a saturated sensor reports its ceiling, so
  // say so once: neither may pass for a measurement at that value.
  const bool at_ceiling = ppm >= this->max_ppm_;
  if (at_ceiling == this->warned_over_range_)
    return;
  this->warned_over_range_ = at_ceiling;
  if (at_ceiling) {
    this->log_message_(LogSeverity::LOG_SEVERITY_WARN,
                       LOG_STR("V=%.4f V is beyond %.1f ppm - reporting the top of the range"), this->sensor_voltage_,
                       this->max_ppm_);
  }
}

void MQGasSensor::set_calibration(uint32_t delay, uint32_t samples, uint32_t sample_interval) {
  this->calibration_enabled_ = true;
  this->calibration_delay_ = delay;
  this->calibration_samples_ = samples;
  this->sample_interval_ = sample_interval;
}

void MQGasSensor::loop() {
  if (!this->calibrating_)
    return;

  const uint32_t now = App.get_loop_component_start_time();
  if (now - this->calibration_last_sample_ < this->sample_interval_)
    return;

  this->calibration_last_sample_ = now;
  this->process_calibration_();
}

void MQGasSensor::begin_calibration_() {
  this->calibration_pending_ = false;
  this->calibrating_ = true;
  this->calibration_last_sample_ = App.get_loop_component_start_time();
  this->calibration_count_ = 0;
  this->calibration_attempts_ = 0;
  this->calibration_rejected_low_ = 0;
  this->calibration_rejected_high_ = 0;
  this->calibration_rejected_nonfinite_ = 0;
  this->calibration_rejected_rs_ = 0;
  this->calibration_partial_ = 0;
  this->calibration_sum_ = 0.0f;
  this->calibration_rejection_logged_ = false;
  this->enable_loop();

  this->log_message_(
      LogSeverity::LOG_SEVERITY_INFO,
      LOG_STR("calibrating R0 (RS/R0 in clean air = %.2f), %" PRIu32 " samples - keep the sensor in clean air"),
      this->ratio_in_clean_air_, this->calibration_samples_);
}

void MQGasSensor::process_calibration_() {
  this->calibration_attempts_++;

  const float voltage = this->sample_voltage_();
  // A window the sampler answered only in part is a second, quieter shape of the
  // same fault the rejection counts name: count it so the failure message can
  // point at the sampler instead of only at the wiring.
  if (this->sample_count_ < this->samples_)
    this->calibration_partial_++;
  bool rejected = false;
  if (!std::isfinite(voltage)) {
    this->calibration_rejected_nonfinite_++;
    rejected = true;
  } else if (!this->voltage_usable_(voltage)) {
    this->calibration_rejected_low_++;
    rejected = true;
  } else if (voltage >= this->vcc_) {
    this->calibration_rejected_high_++;
    rejected = true;
  } else {
    this->sensor_voltage_ = voltage;
    this->rs_ = this->current_rs_();
    const float r0 = mqmath::r0_from_clean_air(this->rs_, this->ratio_in_clean_air_);
    if (r0 > 0.0f) {
      this->calibration_sum_ += r0;
      this->calibration_count_++;
    } else {
      this->calibration_rejected_rs_++;
      rejected = true;
    }
  }

  if (rejected && !this->calibration_rejection_logged_) {
    // The final message names the causes; this line keeps the actual value of the
    // first rejected sample available for a wiring check without repeating it for
    // every sample.
    this->calibration_rejection_logged_ = true;
    this->log_message_(LogSeverity::LOG_SEVERITY_DEBUG, LOG_STR("first rejected calibration sample reads %.4f V"),
                       voltage);
  }

  if (this->calibration_attempts_ >= this->calibration_samples_)
    this->finish_calibration_();
}

void MQGasSensor::finish_calibration_() {
  this->calibrating_ = false;
  this->disable_loop();

  const uint32_t attempts = this->calibration_attempts_;
  const uint32_t valid = this->calibration_count_;
  const uint32_t required = std::max<uint32_t>(attempts / 2 + 1, 2);

  if (valid < required) {
    // Name the reason each rejected sample failed, so a wrong `vcc:` is not
    // mistaken for a wiring fault just because the generic message says so.
    this->log_message_(LogSeverity::LOG_SEVERITY_ERROR,
                       LOG_STR("calibration failed, %" PRIu32 " of %" PRIu32 " valid RS: %" PRIu32
                               " below %.2f V, %" PRIu32 " at/above vcc, %" PRIu32 " non-finite, %" PRIu32
                               " bad RS, %" PRIu32 " partial windows - check AO wiring and supply"),
                       valid, attempts, this->calibration_rejected_low_, MIN_VALID_VOLTAGE,
                       this->calibration_rejected_high_, this->calibration_rejected_nonfinite_,
                       this->calibration_rejected_rs_, this->calibration_partial_);
    this->r0_warning_ = LOG_STR("clean-air calibration failed");
    this->status_set_warning(this->r0_warning_);
    return;
  }

  this->r0_ = this->calibration_sum_ / static_cast<float>(valid);

  this->log_message_(LogSeverity::LOG_SEVERITY_INFO, LOG_STR("R0 = %.4f kOhm (%" PRIu32 "/%" PRIu32 " samples valid)"),
                     this->r0_, valid, attempts);
  this->log_message_(LogSeverity::LOG_SEVERITY_INFO,
                     LOG_STR("hard-code 'r0: %.4f' in the YAML to skip the calibration at boot"), this->r0_);
}

}  // namespace esphome::mq_gas_sensors
