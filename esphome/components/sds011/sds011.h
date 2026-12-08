#pragma once

#include "esphome/core/component.h"
#include "esphome/core/frame_reader.h"
#include "esphome/core/helpers.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uart/uart.h"

namespace esphome::sds011 {

#define SDS011_SUB_SENSORS(SENSOR) \
  SENSOR(pm_2_5, "PM2.5") \
  SENSOR(pm_10_0, "PM10.0")

class SDS011Component final : public Component, public uart::UARTDevice {
  SUB_SENSORS(SDS011_SUB_SENSORS)

 public:
  SDS011Component() = default;

  /// Manually set the rx-only mode. Defaults to false.
  void set_rx_mode_only(bool rx_mode_only) { this->rx_mode_only_ = rx_mode_only; }

  void setup() override;
  void dump_config() override;
  void loop() override;

  void set_update_interval_min(uint8_t update_interval_min) { this->update_interval_min_ = update_interval_min; }
  void set_working_state(bool working_state);

 protected:
  void sds011_write_command_(const uint8_t *command);
  uint8_t sds011_checksum_(const uint8_t *command_data, uint8_t length) const;
  static constexpr uint8_t FRAME_SIZE = 10;

  bool check_frame_(const uint8_t *frame) const;
  void parse_data_(const uint8_t *frame);

  // Data frames start with the message head 0xAA and the data command id 0xC0
  FrameReader<FRAME_SIZE, 0xAA, 0xC0> reader_;
  uint32_t last_transmission_{0};
  uint8_t update_interval_min_;

  bool rx_mode_only_;
};

}  // namespace esphome::sds011
