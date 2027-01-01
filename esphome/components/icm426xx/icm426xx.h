#pragma once

#include <cstdint>

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/motion/motion_component.h"
#include "esphome/core/log.h"

namespace esphome::icm426xx {

// WHO_AM_I values of the supported chips, whose registers used here are the same
static constexpr uint8_t ICM426XX_WHO_AM_I_ICM42627 = 0x20;
static constexpr uint8_t ICM426XX_WHO_AM_I_ICM42605 = 0x42;
static constexpr uint8_t ICM426XX_WHO_AM_I_ICM42688P = 0x47;

// Accelerometer full-scale range: ACCEL_FS_SEL, bits [7:5] of ACCEL_CONFIG0
enum ICM426xxAccelRange : uint8_t {
  ICM426XX_ACCEL_RANGE_16G = 0x00,
  ICM426XX_ACCEL_RANGE_8G = 0x01,
  ICM426XX_ACCEL_RANGE_4G = 0x02,
  ICM426XX_ACCEL_RANGE_2G = 0x03,
};

// Gyroscope full-scale range: GYRO_FS_SEL, bits [7:5] of GYRO_CONFIG0
enum ICM426xxGyroRange : uint8_t {
  ICM426XX_GYRO_RANGE_2000 = 0x00,
  ICM426XX_GYRO_RANGE_1000 = 0x01,
  ICM426XX_GYRO_RANGE_500 = 0x02,
  ICM426XX_GYRO_RANGE_250 = 0x03,
  ICM426XX_GYRO_RANGE_125 = 0x04,
};

// Output data rate: bits [3:0] of ACCEL_CONFIG0 and GYRO_CONFIG0
enum ICM426xxODR : uint8_t {
  ICM426XX_ODR_8000 = 0x03,
  ICM426XX_ODR_4000 = 0x04,
  ICM426XX_ODR_2000 = 0x05,
  ICM426XX_ODR_1000 = 0x06,
  ICM426XX_ODR_200 = 0x07,
  ICM426XX_ODR_100 = 0x08,
  ICM426XX_ODR_50 = 0x09,
  ICM426XX_ODR_25 = 0x0A,
  ICM426XX_ODR_12_5 = 0x0B,
  ICM426XX_ODR_500 = 0x0F,
};

/// Chip name for a WHO_AM_I value, or nullptr when the chip is not supported.
const LogString *chip_name_from_who_am_i(uint8_t who_am_i);

class ICM426xxComponent final : public motion::MotionComponent, public i2c::I2CDevice {
 public:
  void setup() override;
  void dump_config() override;

  void set_accel_range(ICM426xxAccelRange range) { this->accel_range_ = range; }
  void set_accel_odr(ICM426xxODR odr) { this->accel_odr_ = odr; }
  void set_gyro_range(ICM426xxGyroRange range) { this->gyro_range_ = range; }
  void set_gyro_odr(ICM426xxODR odr) { this->gyro_odr_ = odr; }

 protected:
  bool update_data(motion::MotionData &data) override;

  const LogString *chip_name_{nullptr};
  uint32_t started_at_{0};
  ICM426xxAccelRange accel_range_{ICM426XX_ACCEL_RANGE_4G};
  ICM426xxODR accel_odr_{ICM426XX_ODR_100};
  ICM426xxGyroRange gyro_range_{ICM426XX_GYRO_RANGE_2000};
  ICM426xxODR gyro_odr_{ICM426XX_ODR_100};
};

}  // namespace esphome::icm426xx
