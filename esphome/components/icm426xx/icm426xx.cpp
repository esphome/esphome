#include "icm426xx.h"

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/progmem.h"

namespace esphome::icm426xx {

ESPHOME_LOG_TAG(TAG, "icm426xx");

// Bank 0, except REG_BANK_SEL, which is in every bank
static constexpr uint8_t REG_DEVICE_CONFIG = 0x11;
static constexpr uint8_t REG_TEMP_DATA1 = 0x1D;
static constexpr uint8_t REG_PWR_MGMT0 = 0x4E;
static constexpr uint8_t REG_GYRO_CONFIG0 = 0x4F;
static constexpr uint8_t REG_ACCEL_CONFIG0 = 0x50;
static constexpr uint8_t REG_WHO_AM_I = 0x75;
static constexpr uint8_t REG_BANK_SEL = 0x76;

static constexpr uint8_t DEVICE_CONFIG_SOFT_RESET = 0x01;
// GYRO_MODE and ACCEL_MODE both low noise, the temperature sensor on
static constexpr uint8_t PWR_MGMT0_LOW_NOISE = 0x0F;
// Bit position of GYRO_FS_SEL and ACCEL_FS_SEL
static constexpr uint8_t FS_SEL_SHIFT = 5;

// Every axis reads this from power-on until its first sample
static constexpr int16_t NO_SAMPLE = INT16_MIN;

// Ample for the sensors to start and take a sample at the lowest data rate
static constexpr uint32_t STARTUP_TIME_MS = 500;

// Temperature, then accelerometer X, Y, Z, then gyroscope X, Y, Z: big-endian 16-bit values
static constexpr uint8_t DATA_LEN = 14;
static constexpr uint8_t ACCEL_OFFSET = 2;
static constexpr uint8_t GYRO_OFFSET = 8;

// Datasheet: degrees C = raw / 132.48 + 25
static constexpr float TEMPERATURE_SENSITIVITY = 132.48f;
static constexpr float TEMPERATURE_OFFSET = 25.0f;

// Output data rates in Hz, indexed by the ODR code; the codes between 12.5 and 500 Hz are for the low-power mode
PROGMEM_STRING_TABLE(OdrStrings, "", "", "", "8000", "4000", "2000", "1000", "200", "100", "50", "25", "12.5", "", "",
                     "", "500");

const LogString *chip_name_from_who_am_i(uint8_t who_am_i) {
  switch (who_am_i) {
    case ICM426XX_WHO_AM_I_ICM42605:
      return LOG_STR("ICM-42605");
    case ICM426XX_WHO_AM_I_ICM42627:
      return LOG_STR("ICM-42627");
    case ICM426XX_WHO_AM_I_ICM42688P:
      return LOG_STR("ICM-42688-P");
    default:
      return nullptr;
  }
}

void ICM426xxComponent::setup() {
  MotionComponent::setup();

  // The chip stays powered through a restart, so it may still be on another bank
  uint8_t who_am_i = 0;
  if (!this->setup_check(this->write_byte(REG_BANK_SEL, 0) && this->read_byte(REG_WHO_AM_I, &who_am_i)))
    return;
  this->chip_name_ = chip_name_from_who_am_i(who_am_i);
  if (this->chip_name_ == nullptr) {
    ESP_LOGE(TAG, "Unsupported WHO_AM_I 0x%02X", who_am_i);
    this->mark_failed(LOG_STR("Wrong chip ID"));
    return;
  }

  if (!this->setup_check(this->write_byte(REG_DEVICE_CONFIG, DEVICE_CONFIG_SOFT_RESET)))
    return;
  delay(2);  // Datasheet: 1 ms before the next register access

  // The sensors are switched on last: no register may be written for 200 us after that
  this->setup_check(this->write_byte(REG_GYRO_CONFIG0, (this->gyro_range_ << FS_SEL_SHIFT) | this->gyro_odr_) &&
                    this->write_byte(REG_ACCEL_CONFIG0, (this->accel_range_ << FS_SEL_SHIFT) | this->accel_odr_) &&
                    this->write_byte(REG_PWR_MGMT0, PWR_MGMT0_LOW_NOISE));
  this->started_at_ = millis();
}

void ICM426xxComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "ICM-426xx:");
  LOG_I2C_DEVICE(this);
  if (this->is_failed())
    return;
  ESP_LOGCONFIG(TAG,
                "  Chip: %s\n"
                "  Accelerometer range: ±%ug\n"
                "  Accelerometer data rate: %s Hz\n"
                "  Gyroscope range: ±%u°/s\n"
                "  Gyroscope data rate: %s Hz",
                LOG_STR_ARG(this->chip_name_), 16u >> this->accel_range_,
                LOG_STR_ARG(OdrStrings::get_log_str(this->accel_odr_)), 2000u >> this->gyro_range_,
                LOG_STR_ARG(OdrStrings::get_log_str(this->gyro_odr_)));
  MotionComponent::dump_config();
}

static bool has_sample(const int16_t *axes) {
  return axes[0] != NO_SAMPLE || axes[1] != NO_SAMPLE || axes[2] != NO_SAMPLE;
}

bool ICM426xxComponent::update_data(motion::MotionData &data) {
  if (this->is_failed())
    return false;

  uint8_t raw[DATA_LEN];
  if (!this->status_comm_check(this->read_bytes(REG_TEMP_DATA1, raw, sizeof(raw))))
    return false;

  int16_t accel[3];
  int16_t gyro[3];
  for (uint8_t axis = 0; axis != 3; axis++) {
    accel[axis] = encode_value<int16_t>(&raw[ACCEL_OFFSET + axis * 2]);
    gyro[axis] = encode_value<int16_t>(&raw[GYRO_OFFSET + axis * 2]);
  }
  if (!has_sample(accel) || !has_sample(gyro)) {
    // Later than this the sensors are off, as after a loss of power that did not restart the ESP
    if (millis() - this->started_at_ > STARTUP_TIME_MS)
      this->status_set_warning(LOG_STR("No samples"));
    return false;
  }
  this->status_clear_warning();

  const float accel_scale = static_cast<float>(16u >> this->accel_range_) / 32768.0f;
  const float gyro_scale = static_cast<float>(2000u >> this->gyro_range_) / 32768.0f;
  for (uint8_t axis = 0; axis != 3; axis++) {
    data.acceleration[axis] = accel[axis] * accel_scale;
    data.angular_rate[axis] = gyro[axis] * gyro_scale;
  }

#ifdef USE_MOTION_TEMPERATURE_PUBLISHER
  if (this->temperature_publisher_ != nullptr)
    this->temperature_publisher_(encode_value<int16_t>(raw) / TEMPERATURE_SENSITIVITY + TEMPERATURE_OFFSET);
#endif
  return true;
}

}  // namespace esphome::icm426xx
