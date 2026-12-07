#pragma once

#include "esphome/core/component.h"
#include "esphome/core/frame_reader.h"
#include "esphome/core/helpers.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uart/uart.h"

namespace esphome::cse7766 {

class CSE7766Component final : public Component, public uart::UARTDevice {
  SUB_SENSORS((voltage, "Voltage"),                //
              (current, "Current"),                //
              (power, "Power"),                    //
              (energy, "Energy"),                  //
              (apparent_power, "Apparent Power"),  //
              (reactive_power, "Reactive Power"),  //
              (power_factor, "Power Factor"))

 public:
  void loop() override;
  void dump_config() override;

 protected:
  // The second header byte starts a frame; the first varies, so the byte before it is kept as header1_
  static constexpr uint8_t HEADER2 = 0x5A;
  // From HEADER2 to the checksum
  static constexpr size_t FRAME_SIZE = 23;

  /// Returns false when the frame reports an error instead of measurements.
  bool parse_data_(uint8_t header1, const uint8_t *d);

  uint32_t last_transmission_{0};
  uint32_t cf_pulses_total_{0};
  // Power cycle of the last frame that carried a new power measurement, 0 if none
  uint32_t last_power_cycle_{0};
  uint16_t cf_pulses_last_{0};
  FrameReader<FRAME_SIZE, HEADER2> reader_;
  uint8_t prev_byte_{0};
  uint8_t header1_{0};
};

}  // namespace esphome::cse7766
