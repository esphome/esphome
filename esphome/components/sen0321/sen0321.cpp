#include "sen0321.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::sen0321_sensor {

ESPHOME_LOG_TAG(TAG, "sen0321_sensor.sensor");

void Sen0321Sensor::setup() {
  if (!this->write_byte(SENSOR_MODE_REGISTER, SENSOR_MODE_AUTO)) {
    ESP_LOGW(TAG, "Error setting measurement mode.");
    this->mark_failed(LOG_STR(ESP_LOG_MSG_COMM_FAIL));
  };
}

void Sen0321Sensor::update() { this->read_data_(); }

void Sen0321Sensor::dump_config() {
  ESP_LOGCONFIG(TAG, "DF Robot Ozone Sensor sen0321:");
  LOG_I2C_DEVICE(this);
  LOG_UPDATE_INTERVAL(this);
}

void Sen0321Sensor::read_data_() {
  uint8_t result[2];
  if (!this->status_comm_result(this->read_bytes(SENSOR_AUTO_READ_REG, result, 2)))
    return;
  this->publish_state(encode_uint16(result[0], result[1]));
}

}  // namespace esphome::sen0321_sensor
