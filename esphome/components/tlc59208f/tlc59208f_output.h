#pragma once

#include "esphome/core/component.h"
#include "esphome/components/i2c/i2c.h"

namespace esphome::tlc59208f {

/// 8-bit PWM LED driver of the TLC59208F / PCA9635 family. The devices differ in channel count, so the LEDOUT
/// registers that follow the PWM and group registers move with it, and in the MODE values code generation passes.
class TLC59208FOutput final : public Component, public i2c::I2CDevice {
 public:
  /// reset_address is the 7-bit address of the software reset call, 0 to skip the reset.
  TLC59208FOutput(uint8_t channels, uint8_t mode1, uint8_t mode2, uint8_t reset_address)
      : channels_(channels), mode1_(mode1), mode2_(mode2), reset_address_(reset_address) {}

  /// state is 0 to 1, as the output platform delivers it; channel is checked by the config validation.
  void write_channel(uint8_t channel, float state);

  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::HARDWARE; }
  void loop() override;

 protected:
  static constexpr uint8_t MAX_CHANNELS = 16;

  /// Writes the LEDOUT register of channel, with channel at value and its neighbours as last written.
  bool write_ledout_(uint8_t channel, uint8_t value);

  /// Requested duty values and the values last written to the chip.
  uint8_t pwm_values_[MAX_CHANNELS]{};
  uint8_t pwm_written_[MAX_CHANNELS]{};
  const uint8_t channels_;
  const uint8_t mode1_;
  const uint8_t mode2_;
  const uint8_t reset_address_;
};

}  // namespace esphome::tlc59208f
