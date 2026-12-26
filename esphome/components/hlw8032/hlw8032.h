#pragma once

#include "esphome/core/component.h"
#include "esphome/core/frame_reader.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uart/uart.h"

namespace esphome::hlw8032 {

// From the check byte (0x5A) to the checksum; the state register before it varies, so it is not part of the header
static constexpr uint8_t CHECK_REG = 0x5A;
static constexpr uint8_t FRAME_SIZE = 23;
// Above the 24-bit register range: no current register is held
static constexpr uint32_t NO_CURRENT_REG = UINT32_MAX;

class HLW8032Component final : public Component, public uart::UARTDevice {
  SUB_SENSORS((voltage, "Voltage"), (current, "Current"), (power, "Power"), (apparent_power, "Apparent Power"),
              (power_factor, "Power Factor"))

 public:
  HLW8032Component(float voltage_divider, float current_multiplier)
      : voltage_divider_(voltage_divider), current_multiplier_(current_multiplier) {}

  void loop() override;
  void dump_config() override;

 protected:
  void parse_data_(uint8_t state_reg, const uint8_t *frame);

  float voltage_divider_;
  float current_multiplier_;
  uint32_t last_current_reg_{NO_CURRENT_REG};
  FrameReader<FRAME_SIZE, CHECK_REG> reader_;
  uint8_t prev_byte_{0};
  uint8_t state_reg_{0};
  uint8_t overflow_state_reg_{0};
};

}  // namespace esphome::hlw8032
