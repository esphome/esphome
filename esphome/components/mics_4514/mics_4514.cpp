#include "mics_4514.h"

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#include <cmath>

namespace esphome::mics_4514 {

ESPHOME_LOG_TAG(TAG, "mics_4514");

static constexpr uint32_t WARMUP_TIMEOUT_ID = 0;

static const uint8_t SENSOR_REGISTER = 0x04;
static const uint8_t POWER_MODE_REGISTER = 0x0a;

#ifdef USE_MICS_4514_BASELINE
// Time constant of a baseline moving towards clean air (RED up, OX down); away from it uses `learning_time`.
static constexpr uint32_t CLEAN_AIR_TIME_CONSTANT_MS = 10 * 60 * 1000;
// Shorter steps are too small to move a float baseline with a long learning time.
static constexpr uint32_t MIN_STEP_MS = 30 * 1000;
#endif

#ifdef USE_MICS_4514_PREFERENCES
struct StoredBaseline {
  float red;
  float ox;
};
#endif

void MICS4514Component::setup() {
#ifdef USE_MICS_4514_PREFERENCES
  if (this->preference_key_ != 0)
    this->restore_baseline_();
#endif
  uint8_t power_mode;
  this->read_register(POWER_MODE_REGISTER, &power_mode, 1);
  if (power_mode == 0x00) {
    ESP_LOGCONFIG(TAG, "Waking up MICS 4514, sensors will have data after 3 minutes");
    power_mode = 0x01;
    this->write_register(POWER_MODE_REGISTER, &power_mode, 1);
    delay(100);  // NOLINT
    this->set_timeout(WARMUP_TIMEOUT_ID, 3 * 60 * 1000, [this]() {
      this->warmed_up_ = true;
#ifdef USE_MICS_4514_BASELINE
      // The warm-up gave no readings, so it must not count towards the first learning step
      this->last_step_ms_ = millis();
#endif
    });
    this->status_set_warning();
    return;
  }
  ESP_LOGCONFIG(TAG, "Device already awake.");
  this->warmed_up_ = true;
}
void MICS4514Component::dump_config() {
  ESP_LOGCONFIG(TAG, "MICS 4514:");
  LOG_I2C_DEVICE(this);
  LOG_UPDATE_INTERVAL(this);
#ifdef USE_MICS_4514_BASELINE
  if (this->learning_time_ms_ != 0) {
    ESP_LOGCONFIG(TAG, "  Learning time: %" PRIu32 " s", this->learning_time_ms_ / 1000);
  }
#endif
#ifdef USE_MICS_4514_PREFERENCES
  if (this->preference_key_ != 0) {
    ESP_LOGCONFIG(TAG, "  Baseline stored in flash");
  }
#endif
  LOG_SENSOR("  ", "Nitrogen Dioxide", this->nitrogen_dioxide_sensor_);
  LOG_SENSOR("  ", "Carbon Monoxide", this->carbon_monoxide_sensor_);
  LOG_SENSOR("  ", "Methane", this->methane_sensor_);
  LOG_SENSOR("  ", "Ethanol", this->ethanol_sensor_);
  LOG_SENSOR("  ", "Hydrogen", this->hydrogen_sensor_);
  LOG_SENSOR("  ", "Ammonia", this->ammonia_sensor_);
  LOG_SENSOR("  ", "Reducing Ratio", this->reducing_ratio_sensor_);
  LOG_SENSOR("  ", "Oxidizing Ratio", this->oxidizing_ratio_sensor_);
}
void MICS4514Component::update() {
  if (!this->warmed_up_) {
    return;
  }
  uint8_t data[6];
  if (!this->status_comm_result(this->read_register(SENSOR_REGISTER, data, 6) == i2c::ERROR_OK))
    return;
  ESP_LOGV_HEX(TAG, data, sizeof(data), sizeof(data), "Got data: %s");
  uint16_t ox = encode_uint16(data[0], data[1]);
  uint16_t red = encode_uint16(data[2], data[3]);
  uint16_t power = encode_uint16(data[4], data[5]);

  if (this->initial_) {
    this->initial_ = false;
    this->ox_calibration_ = (float) (power - ox);
    this->red_calibration_ = (float) (power - red);
#ifdef USE_MICS_4514_BASELINE
    this->last_step_ms_ = millis();
#endif
    return;
  }

  if (this->red_calibration_ <= 0 || this->ox_calibration_ <= 0) {
    ESP_LOGW(TAG, "Calibration values are not positive, retrying");
    this->status_set_warning();
    this->initial_ = true;
    return;
  }

#ifdef USE_MICS_4514_BASELINE
  this->track_baseline_((float) (power - red), (float) (power - ox));
#endif

  float red_f = (float) (power - red) / this->red_calibration_;
  float ox_f = (float) (power - ox) / this->ox_calibration_;

  PUBLISH_STATE(this->reducing_ratio_sensor_, red_f);
  PUBLISH_STATE(this->oxidizing_ratio_sensor_, ox_f);

  if (this->carbon_monoxide_sensor_ != nullptr) {
    float co = 0.0f;
    if (red_f > 3.4f) {
      co = 0.0;
    } else if (red_f < 0.01f) {
      co = 1000.0;
    } else {
      co = 4.2f / powf(red_f, 1.2f);
    }
    this->carbon_monoxide_sensor_->publish_state(co);
  }

  if (this->nitrogen_dioxide_sensor_ != nullptr) {
    const float nitrogendioxide = ox_f < 0.3f ? 0.0f : 0.164f * powf(ox_f, 0.975f);
    this->nitrogen_dioxide_sensor_->publish_state(nitrogendioxide);
  }

  if (this->methane_sensor_ != nullptr) {
    // 0 outside the sensor's range
    const float methane = (red_f > 0.9f || red_f < 0.5f) ? 0.0f : 630 / powf(red_f, 4.4f);
    this->methane_sensor_->publish_state(methane);
  }

  if (this->ethanol_sensor_ != nullptr) {
    // 0 outside the sensor's range
    const float ethanol = (red_f > 1.0f || red_f < 0.02f) ? 0.0f : 1.52f / powf(red_f, 1.55f);
    this->ethanol_sensor_->publish_state(ethanol);
  }

  if (this->hydrogen_sensor_ != nullptr) {
    // 0 outside the sensor's range
    const float hydrogen = (red_f > 0.9f || red_f < 0.02f) ? 0.0f : 0.85f / powf(red_f, 1.75f);
    this->hydrogen_sensor_->publish_state(hydrogen);
  }

  if (this->ammonia_sensor_ != nullptr) {
    // 0 outside the sensor's range
    const float ammonia = (red_f > 0.98f || red_f < 0.2532f) ? 0.0f : 0.9f / powf(red_f, 4.6f);
    this->ammonia_sensor_->publish_state(ammonia);
  }
}

#ifdef USE_MICS_4514_BASELINE
void MICS4514Component::track_baseline_(float red, float ox) {
  if (this->learning_time_ms_ == 0)
    return;
  const uint32_t now = millis();
  const uint32_t elapsed_ms = now - this->last_step_ms_;
  // A reading that is not positive is a glitch
  if (elapsed_ms < MIN_STEP_MS || red <= 0.0f || ox <= 0.0f)
    return;
  this->last_step_ms_ = now;
  const float clean_air_gain = -expm1f(-(float) elapsed_ms / CLEAN_AIR_TIME_CONSTANT_MS);
  const float learning_gain = -expm1f(-(float) elapsed_ms / this->learning_time_ms_);
  this->red_calibration_ +=
      (red - this->red_calibration_) * (red > this->red_calibration_ ? clean_air_gain : learning_gain);
  this->ox_calibration_ += (ox - this->ox_calibration_) * (ox < this->ox_calibration_ ? clean_air_gain : learning_gain);
#ifdef USE_MICS_4514_PREFERENCES
  if (this->preference_key_ != 0 && this->store_limit_.allow(now))
    this->save_baseline_();
#endif
}
#endif

#ifdef USE_MICS_4514_PREFERENCES
void MICS4514Component::restore_baseline_() {
  // Flash, not RTC memory: the baseline has to survive a power cycle
  this->baseline_pref_ = global_preferences->make_preference<StoredBaseline>(this->preference_key_, true);
  StoredBaseline stored{};
  if (!this->baseline_pref_.load(&stored))
    return;
  if (!std::isfinite(stored.red) || !std::isfinite(stored.ox) || stored.red <= 0.0f || stored.ox <= 0.0f) {
    ESP_LOGW(TAG, "Ignoring invalid stored baseline (red %.1f, ox %.1f)", stored.red, stored.ox);
    return;
  }
  this->red_calibration_ = stored.red;
  this->ox_calibration_ = stored.ox;
  this->initial_ = false;
  this->last_step_ms_ = millis();
  this->store_limit_.mark(this->last_step_ms_);
  ESP_LOGD(TAG, "Restored baseline (red %.1f, ox %.1f)", stored.red, stored.ox);
}

void MICS4514Component::on_shutdown() {
  // Keeps the learning across a reboot, an OTA update or deep sleep; the hourly save covers a power loss
  if (this->preference_key_ != 0 && this->red_calibration_ > 0.0f && this->ox_calibration_ > 0.0f)
    this->save_baseline_();
}

void MICS4514Component::save_baseline_() {
  const StoredBaseline stored{this->red_calibration_, this->ox_calibration_};
  if (!this->baseline_pref_.save(&stored)) {
    ESP_LOGW(TAG, "Could not store the baseline");
  }
}
#endif

}  // namespace esphome::mics_4514
