#include "sht4x.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::sht4x {

ESPHOME_LOG_TAG(TAG, "sht4x");

static constexpr uint8_t SERIAL_NUMBER_COMMAND = 0x89;

// Conversion constants from SHT4x datasheet
static constexpr float TEMPERATURE_OFFSET = -45.0f;
static constexpr float TEMPERATURE_SPAN = 175.0f;
static constexpr float HUMIDITY_OFFSET = -6.0f;
static constexpr float HUMIDITY_SPAN = 125.0f;
static constexpr float RAW_MAX = 65535.0f;

void SHT4XComponent::read_serial_number_() {
  uint16_t buffer[2];
  if (!this->get_8bit_register(SERIAL_NUMBER_COMMAND, buffer, 2, 10)) {
    ESP_LOGE(TAG, "Get serial number failed");
    this->serial_number_ = 0;
    return;
  }
  this->serial_number_ = (uint32_t(buffer[0]) << 16) | (uint32_t(buffer[1]));
  ESP_LOGD(TAG, "Serial number: %08" PRIx32, this->serial_number_);
#ifdef USE_TEXT_SENSOR
  if (this->serial_number_text_sensor_ != nullptr) {
    char serial_number[format_hex_size(sizeof(this->serial_number_))];
    format_hex_to(serial_number, this->serial_number_);
    this->serial_number_text_sensor_->publish_state(serial_number);
  }
#endif
}

void SHT4XComponent::setup() {
  auto err = this->write(nullptr, 0);
  if (!this->setup_check(err == i2c::ERROR_OK))
    return;

  this->read_serial_number_();
}

void SHT4XComponent::dump_config() {
  ESP_LOGCONFIG(TAG,
                "SHT4x:\n"
                "  Serial number: %08" PRIx32,
                this->serial_number_);
  if (this->heater_interval_ > 0) {
    ESP_LOGCONFIG(TAG, "  Heater: command 0x%02X every %" PRIu32 " ms", this->heater_command_, this->heater_interval_);
  }

  LOG_I2C_DEVICE(this);
  if (this->serial_number_ == 0) {
    ESP_LOGW(TAG, "Get serial number failed");
  }
  LOG_SUB_SENSORS(this);
}

void SHT4XComponent::update() {
  // Send command
  if (!this->write_command(this->measure_command_)) {
    // Warning will be printed only if warning status is not set yet
    this->status_set_warning(LOG_STR("Failed to send measurement command"));
    return;
  }

  this->set_timeout(10, [this]() {
    uint16_t buffer[2];

    // Read measurement
    if (!this->status_comm_result(this->read_data(buffer, 2))) {
      // Using ESP_LOGW to force the warning to be printed
      ESP_LOGW(TAG, "Sensor read failed");
      return;
    }

    // Evaluate and publish measurements
    // Temperature is in the first result word, relative humidity in the second
    PUBLISH_STATE(this->temperature_sensor_,
                  TEMPERATURE_OFFSET + TEMPERATURE_SPAN * static_cast<float>(buffer[0]) / RAW_MAX);
    PUBLISH_STATE(this->humidity_sensor_, HUMIDITY_OFFSET + HUMIDITY_SPAN * static_cast<float>(buffer[1]) / RAW_MAX);

    // Fire heater after measurement to maximize cooldown time before the next reading.
    // The heater command produces a measurement that we don't need (datasheet 4.9).
    if (this->heater_interval_ > 0) {
      uint32_t now = millis();
      if (now - this->last_heater_millis_ >= this->heater_interval_) {
        ESP_LOGD(TAG, "Heater turning on");
        if (this->write_command(this->heater_command_)) {
          this->last_heater_millis_ = now;
        }
      }
    }
  });
}

}  // namespace esphome::sht4x
