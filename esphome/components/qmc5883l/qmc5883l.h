#pragma once

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/i2c/i2c.h"
#include "esphome/core/hal.h"

namespace esphome::qmc5883l {

class QMC5883LComponent final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS((field_strength_x, "X Axis"), (field_strength_y, "Y Axis"), (field_strength_z, "Z Axis"),
              (heading, "Heading"), (temperature, "Temperature"))

 public:
  /// µT per LSB and the CONTROL_1 register byte, worked out in codegen.
  QMC5883LComponent(float ut_per_lsb, uint8_t control_1) : ut_per_lsb_(ut_per_lsb), control_1_(control_1) {}

  void setup() override;
  void dump_config() override;
  void update() override;
  void loop() override;

  void set_drdy_pin(GPIOPin *pin) { drdy_pin_ = pin; }

 protected:
  void read_sensor_();

  float ut_per_lsb_;
  GPIOPin *drdy_pin_{nullptr};
  uint8_t control_1_;
  bool drdy_use_isr_{false};
  i2c::ErrorCode read_bytes_16_le_(uint8_t a_register, uint16_t *data, uint8_t len = 1);
  HighFrequencyLoopRequester high_freq_;
};

}  // namespace esphome::qmc5883l
