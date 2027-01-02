#pragma once

#include "esphome/core/component.h"
#include "esphome/core/frame_reader.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uart/uart.h"

namespace esphome::sm300d2 {

static constexpr uint8_t SM300D2_RESPONSE_LENGTH = 17;

class SM300D2Sensor final : public PollingComponent, public uart::UARTDevice {
  SUB_SENSORS((co2, "CO2"), (formaldehyde, "Formaldehyde"), (tvoc, "TVOC"), (pm_2_5, "PM2.5"), (pm_10_0, "PM10"),
              (temperature, "Temperature"), (humidity, "Humidity"))

 public:
  void loop() override;
  void update() override;
  void dump_config() override;

 protected:
  void read_frames_();
  void fail_request_();
  void publish_(const uint8_t *response);

  uint32_t last_rx_{0};
  uint32_t requested_at_{0};
  FrameReader<SM300D2_RESPONSE_LENGTH, 0x3C, 0x02> reader_;
  // Set by update(); the next valid frame is published
  bool requested_{false};
};

}  // namespace esphome::sm300d2
