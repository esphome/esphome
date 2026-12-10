#pragma once

#include "esphome/core/component.h"
#include "esphome/core/frame_reader.h"
#include "esphome/core/helpers.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uart/uart.h"

namespace esphome::gcja5 {

class GCJA5Component final : public Component, public uart::UARTDevice {
  SUB_SENSORS((pm_1_0, "PM1.0"), (pm_2_5, "PM2.5"), (pm_10_0, "PM10.0"), (pmc_0_3, "PMC0.3"), (pmc_0_5, "PMC0.5"),
              (pmc_1_0, "PMC1.0"), (pmc_2_5, "PMC2.5"), (pmc_5_0, "PMC5.0"), (pmc_10_0, "PMC10.0"))

 public:
  void dump_config() override;
  void loop() override;

 protected:
  static constexpr uint8_t FRAME_SIZE = 32;

  bool check_frame_(const uint8_t *frame);

  uint32_t last_transmission_{0};
  FrameReader<FRAME_SIZE, 0x02> reader_;

  bool first_status_log_{false};
};

}  // namespace esphome::gcja5
