#pragma once

#include "esphome/core/component.h"
#include "esphome/core/frame_reader.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uart/uart.h"

namespace esphome::hlw8032 {

// From the check byte (0x5A) to the checksum; the state register before it varies, so it is not part of the header
static constexpr uint8_t CHECK_REG = 0x5A;
static constexpr uint8_t FRAME_SIZE = 23;

class HLW8032Component final : public Component, public uart::UARTDevice {
  SUB_SENSORS((voltage, "Voltage"),                //
              (current, "Current"),                //
              (power, "Power"),                    //
              (apparent_power, "Apparent Power"),  //
              (power_factor, "Power Factor"))

 public:
  void loop() override;
  void dump_config() override;

  void set_current_resistor(float current_resistor) { this->current_resistor_ = current_resistor; }
  void set_voltage_divider(float voltage_divider) { this->voltage_divider_ = voltage_divider; }

 protected:
  void parse_data_(uint8_t state_reg, const uint8_t *frame);

  float current_resistor_{0.001f};
  float voltage_divider_{1.720f};
  FrameReader<FRAME_SIZE, CHECK_REG> reader_;
  uint8_t prev_byte_{0};
  uint8_t state_reg_{0};
};

}  // namespace esphome::hlw8032
