#pragma once

#include "esphome/components/climate_ir/climate_ir.h"

namespace esphome::daikin_brc52a61 {

static constexpr uint8_t DAIKIN_TEMP_MIN = 16;  // Celsius
static constexpr uint8_t DAIKIN_TEMP_MAX = 30;  // Celsius

/// Daikin BRC52A61 remote. Its power button only toggles, so every send sets the unit's clock to 00:00 and arms an
/// on or off timer that fires at once, which replaces any timer set from the remote.
class DaikinBrc52a61Climate final : public climate_ir::ClimateIR {
 public:
  DaikinBrc52a61Climate()
      : climate_ir::ClimateIR(DAIKIN_TEMP_MIN, DAIKIN_TEMP_MAX, 1.0f, true, true,
                              {climate::CLIMATE_FAN_AUTO, climate::CLIMATE_FAN_QUIET, climate::CLIMATE_FAN_LOW,
                               climate::CLIMATE_FAN_MEDIUM, climate::CLIMATE_FAN_HIGH},
                              {climate::CLIMATE_SWING_OFF, climate::CLIMATE_SWING_VERTICAL}) {}

 protected:
  void transmit_state() override;
  bool on_receive(remote_base::RemoteReceiveData data) override;
};

}  // namespace esphome::daikin_brc52a61
