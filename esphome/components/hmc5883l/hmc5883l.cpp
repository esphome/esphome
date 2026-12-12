#include "hmc5883l.h"
#include "esphome/core/log.h"
#include "esphome/core/application.h"

#include <numbers>

namespace esphome::hmc5883l {

ESPHOME_LOG_TAG(TAG, "hmc5883l");
static const uint8_t HMC5883L_ADDRESS = 0x1E;
static const uint8_t HMC5883L_REGISTER_CONFIG_A = 0x00;
static const uint8_t HMC5883L_REGISTER_CONFIG_B = 0x01;
static const uint8_t HMC5883L_REGISTER_MODE = 0x02;
static const uint8_t HMC5883L_REGISTER_DATA_X_MSB = 0x03;
static const uint8_t HMC5883L_REGISTER_DATA_X_LSB = 0x04;
static const uint8_t HMC5883L_REGISTER_DATA_Z_MSB = 0x05;
static const uint8_t HMC5883L_REGISTER_DATA_Z_LSB = 0x06;
static const uint8_t HMC5883L_REGISTER_DATA_Y_MSB = 0x07;
static const uint8_t HMC5883L_REGISTER_DATA_Y_LSB = 0x08;
static const uint8_t HMC5883L_REGISTER_STATUS = 0x09;
static const uint8_t HMC5883L_REGISTER_IDENTIFICATION_A = 0x0A;
static const uint8_t HMC5883L_REGISTER_IDENTIFICATION_B = 0x0B;
static const uint8_t HMC5883L_REGISTER_IDENTIFICATION_C = 0x0C;

void HMC5883LComponent::setup() {
  uint8_t id[3];
  if (!this->read_byte(HMC5883L_REGISTER_IDENTIFICATION_A, &id[0]) ||
      !this->read_byte(HMC5883L_REGISTER_IDENTIFICATION_B, &id[1]) ||
      !this->read_byte(HMC5883L_REGISTER_IDENTIFICATION_C, &id[2])) {
    this->mark_failed(LOG_STR(ESP_LOG_MSG_COMM_FAIL));
    return;
  }

  if (this->get_update_interval() < App.get_loop_interval()) {
    high_freq_.start();
  }

  if (id[0] != 0x48 || id[1] != 0x34 || id[2] != 0x33) {
    this->mark_failed(LOG_STR("The ID registers don't match - Is this really an HMC5883L?"));
    return;
  }

  if (!this->setup_check(this->write_byte(HMC5883L_REGISTER_CONFIG_A, this->config_a_)))
    return;
  if (!this->setup_check(this->write_byte(HMC5883L_REGISTER_CONFIG_B, this->config_b_)))
    return;

  uint8_t mode = 0;
  // Continuous Measurement Mode
  mode |= 0b00;
  if (!this->setup_check(this->write_byte(HMC5883L_REGISTER_MODE, mode)))
    return;
}
void HMC5883LComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "HMC5883L:");
  LOG_I2C_DEVICE(this);
  LOG_UPDATE_INTERVAL(this);

  LOG_SENSOR("  ", "X Axis", this->field_strength_x_sensor_);
  LOG_SENSOR("  ", "Y Axis", this->field_strength_y_sensor_);
  LOG_SENSOR("  ", "Z Axis", this->field_strength_z_sensor_);
  LOG_SENSOR("  ", "Heading", this->heading_sensor_);
}
void HMC5883LComponent::update() {
  uint16_t raw_x = 0, raw_y = 0, raw_z = 0;
  if (!this->status_comm_result(this->read_byte_16(HMC5883L_REGISTER_DATA_X_MSB, &raw_x) &&
                                this->read_byte_16(HMC5883L_REGISTER_DATA_Y_MSB, &raw_y) &&
                                this->read_byte_16(HMC5883L_REGISTER_DATA_Z_MSB, &raw_z)))
    return;

  const float x = int16_t(raw_x) * this->ut_per_lsb_;
  const float y = int16_t(raw_y) * this->ut_per_lsb_;
  const float z = int16_t(raw_z) * this->ut_per_lsb_;

  float heading = atan2f(0.0f - x, y) * 180.0f / std::numbers::pi_v<float>;
  ESP_LOGD(TAG, "Got x=%0.02fµT y=%0.02fµT z=%0.02fµT heading=%0.01f°", x, y, z, heading);

  PUBLISH_STATE(this->field_strength_x_sensor_, x);
  PUBLISH_STATE(this->field_strength_y_sensor_, y);
  PUBLISH_STATE(this->field_strength_z_sensor_, z);
  PUBLISH_STATE(this->heading_sensor_, heading);
}

}  // namespace esphome::hmc5883l
