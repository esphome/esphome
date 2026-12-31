#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::hmc5883l {

class HMC5883LComponent final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS((field_strength_x, "X Axis"), (field_strength_y, "Y Axis"), (field_strength_z, "Z Axis"),
              (heading, "Heading"))

 public:
  /// µT per LSB and the CONFIG_A and CONFIG_B register bytes, worked out in codegen.
  HMC5883LComponent(float ut_per_lsb, uint8_t config_a, uint8_t config_b)
      : ut_per_lsb_(ut_per_lsb), config_a_(config_a), config_b_(config_b) {}

  void setup() override;
  void dump_config() override;
  void update() override;

 protected:
  float ut_per_lsb_;
  uint8_t config_a_;
  uint8_t config_b_;
  HighFrequencyLoopRequester high_freq_;
};

}  // namespace esphome::hmc5883l
