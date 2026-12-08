#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"

namespace esphome::mics_4514 {

#define MICS_4514_SUB_SENSORS(X) \
  X(carbon_monoxide, "Carbon Monoxide") \
  X(nitrogen_dioxide, "Nitrogen Dioxide") \
  X(methane, "Methane") \
  X(ethanol, "Ethanol") \
  X(hydrogen, "Hydrogen") \
  X(ammonia, "Ammonia")

class MICS4514Component final : public PollingComponent, public i2c::I2CDevice {
  SUB_SENSORS(MICS_4514_SUB_SENSORS)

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
