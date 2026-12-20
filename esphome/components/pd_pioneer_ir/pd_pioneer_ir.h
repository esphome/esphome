#pragma once

#include "esphome/components/climate_ir/climate_ir.h"
#include "esphome/core/defines.h"
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif
#include "pd_pioneer_data.h"

namespace esphome::pd_pioneer_ir {

class PDPioneerIR : public climate_ir::ClimateIR {
 public:
  PDPioneerIR()
      : climate_ir::ClimateIR(PDPIONEER_TEMPC_MIN, PDPIONEER_TEMPC_MAX, 1.0f, true, true,
                              {climate::CLIMATE_FAN_AUTO, climate::CLIMATE_FAN_LOW, climate::CLIMATE_FAN_MEDIUM,
                               climate::CLIMATE_FAN_HIGH},
                              {climate::CLIMATE_SWING_OFF, climate::CLIMATE_SWING_VERTICAL,
                               climate::CLIMATE_SWING_HORIZONTAL, climate::CLIMATE_SWING_BOTH},
                              {climate::CLIMATE_PRESET_NONE, climate::CLIMATE_PRESET_ECO}) {
    this->set_supported_custom_fan_modes_static(FAN_STEP_NAMES, FAN_STEP_COUNT);
  }

  void setup() override;

  void set_fahrenheit(bool value) { this->temperature_step_ = value ? 0.5f : 1.0f; }
  /// Turns the unit's display on or off
  void set_display_on(bool on);

#ifdef USE_SWITCH
  SUB_SWITCH(display)
#endif

 protected:
  void control(const climate::ClimateCall &call) override;
  void transmit_state() override;
  bool on_receive(remote_base::RemoteReceiveData data) override;

  /// The fan step the entity currently shows, whether it is a standard or a custom fan mode
  FanStep current_fan_step_() const;
  /// Shows a fan step received from the remote
  void show_fan_step_(FanStep step);

  // Fan step and horizontal swing from the odd burst, applied to the even burst that follows it
  uint32_t rx_odd_time_{0};
  optional<FanStep> rx_fan_step_;
  bool rx_horizontal_swing_{false};
  bool display_on_{true};
};

}  // namespace esphome::pd_pioneer_ir
