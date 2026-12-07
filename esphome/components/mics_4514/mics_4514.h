#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"

namespace esphome::mics_4514 {

class MICS4514Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS((carbon_monoxide, "Carbon Monoxide"),    //
              (nitrogen_dioxide, "Nitrogen Dioxide"),  //
              (methane, "Methane"),                    //
              (ethanol, "Ethanol"),                    //
              (hydrogen, "Hydrogen"),                  //
              (ammonia, "Ammonia"))

 public:
  void setup() override;
  void dump_config() override;
  void update() override;

 protected:
  bool warmed_up_{false};
  bool initial_{true};

  float ox_calibration_{0};
  float red_calibration_{0};
};

}  // namespace esphome::mics_4514
