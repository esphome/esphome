#include "esphome/core/log.h"
#include "ufire_ec.h"
#include <cmath>

namespace esphome::ufire_ec {

ESPHOME_LOG_TAG(TAG, "ufire_ec");

static constexpr uint32_t DATA_TIMEOUT_ID = 0;

void UFireECComponent::setup() {
  uint8_t version;
  if (!this->read_byte(REGISTER_VERSION, &version) || version == 0xFF) {
    this->mark_failed();
    return;
  }
  ESP_LOGI(TAG, "Found ufire_ec board version 0x%02X", version);

  // Write option for temperature adjustments
  const bool compensate = this->temperature_sensor_ != nullptr || this->external_temperature_sensor_ != nullptr;
  this->update_register(REGISTER_CONFIG, CONFIG_TEMP_COMPENSATION, compensate ? CONFIG_TEMP_COMPENSATION : 0);

  // Update temperature compensation
  this->set_compensation_(this->temperature_compensation_);
  this->set_coefficient_(this->temperature_coefficient_);
}

void UFireECComponent::update() {
  int wait = 0;

  if (this->temperature_sensor_ != nullptr) {
    this->write_byte(REGISTER_TASK, COMMAND_MEASURE_TEMP);
    wait += 750;
  } else if (this->external_temperature_sensor_ != nullptr) {
    this->set_temperature_(this->external_temperature_sensor_->state);
  }

  if (this->ec_sensor_ != nullptr) {
    this->write_byte(REGISTER_TASK, COMMAND_MEASURE_EC);
    wait += 750;
  }

  if (wait > 0) {
    this->set_timeout(DATA_TIMEOUT_ID, wait, [this]() { this->update_internal_(); });
  }
}

void UFireECComponent::update_internal_() {
  bool ok = true;
  if (this->temperature_sensor_ != nullptr) {
    float temperature = this->measure_temperature_();
    if (std::isnan(temperature)) {
      ok = false;
    } else {
      this->temperature_sensor_->publish_state(temperature);
    }
  }
  if (this->ec_sensor_ != nullptr) {
    float ms = this->measure_ms_();
    if (std::isnan(ms)) {
      ok = false;
    } else {
      this->ec_sensor_->publish_state(ms);
    }
  }
  this->status_comm_result(ok);
}

float UFireECComponent::measure_temperature_() { return this->read_data_(REGISTER_TEMP); }

float UFireECComponent::measure_ms_() { return this->read_data_(REGISTER_MS); }

bool UFireECComponent::set_solution_(float solution, float temperature) {
  float denom = 1 - (this->temperature_coefficient_ * (temperature - 25));
  if (std::abs(denom) < 1e-6f) {
    ESP_LOGE(TAG, "Temperature compensation denominator is zero");
    return false;
  }
  solution /= denom;
  this->write_data_(REGISTER_SOLUTION, solution);
  return true;
}

void UFireECComponent::set_compensation_(float temperature) { this->write_data_(REGISTER_COMPENSATION, temperature); }

void UFireECComponent::set_coefficient_(float coefficient) { this->write_data_(REGISTER_COEFFICIENT, coefficient); }

void UFireECComponent::set_temperature_(float temperature) { this->write_data_(REGISTER_TEMP, temperature); }

void UFireECComponent::calibrate_probe(float solution, float temperature) {
  if (!this->set_solution_(solution, temperature))
    return;
  this->write_byte(REGISTER_TASK, COMMAND_CALIBRATE_PROBE);
}

void UFireECComponent::reset_board() { this->write_data_(REGISTER_CALIBRATE_OFFSET, NAN); }

float UFireECComponent::read_data_(uint8_t reg) {
  float f;
  uint8_t temp[4];

  // A failed transfer gives NAN instead of the uninitialized buffer, so the caller can skip it.
  if (this->write(&reg, 1) != i2c::ERROR_OK)
    return NAN;
  delay(10);

  for (uint8_t i = 0; i < 4; i++) {
    if (!this->read_bytes_raw(temp + i, 1))
      return NAN;
  }
  memcpy(&f, temp, sizeof(f));

  return f;
}

void UFireECComponent::write_data_(uint8_t reg, float data) {
  uint8_t temp[4];

  memcpy(temp, &data, sizeof(data));
  this->write_bytes(reg, temp, 4);
  delay(10);
}

void UFireECComponent::dump_config() {
  ESP_LOGCONFIG(TAG,
                "uFire-EC:\n"
                "  Temperature Compensation: %f\n"
                "  Temperature Coefficient: %f",
                this->temperature_compensation_, this->temperature_coefficient_);
  LOG_I2C_DEVICE(this)
  LOG_UPDATE_INTERVAL(this);
  LOG_SENSOR("  ", "EC Sensor", this->ec_sensor_);
  LOG_SENSOR("  ", "Temperature Sensor", this->temperature_sensor_);
  LOG_SENSOR("  ", "Temperature Sensor external", this->external_temperature_sensor_);
}

}  // namespace esphome::ufire_ec
