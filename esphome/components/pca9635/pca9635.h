#pragma once

#include "esphome/core/component.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::pca9635 {

/// 16-channel 8-bit PWM LED driver (PCA9635).
class PCA9635Component final : public Component, public i2c::I2CDevice {
 public:
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  void register_channel(uint8_t channel);
  void write_channel(uint8_t channel, float state);

 protected:
  uint8_t pwm_values_[16] = {0};
  bool channel_used_[16] = {false};
};

}  // namespace esphome::pca9635
