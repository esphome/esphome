#pragma once

#include "esphome/components/climate/climate.h"
#include "esphome/components/homematicip/homematicip.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"

namespace esphome::homematicip {

/// A wall thermostat, which controls the heating itself.
class HomematicIPClimate final : public climate::Climate, public Component {
 public:
  explicit HomematicIPClimate(Device *device) : device_(device) {}

  void setup() override;
  void dump_config() override;
  bool on_status(const Status &status);

 protected:
  /// Kept in flash, as the thermostat forgets it without power
  struct Setting {
    uint8_t target;  // In steps of 0.5 degrees
    climate::ClimateMode mode;
    bool operator==(const Setting &) const = default;
  };

  climate::ClimateTraits traits() override;
  void control(const climate::ClimateCall &call) override;
  void send_setting_();
  void save_setting_(const Setting &setting);

  Device *const device_;
  ESPPreferenceObject preference_;
  /// Empty if nothing was set yet
  optional<Setting> setting_;
  /// What was set at the thermostat, to return to it if a new setting is lost. Not its own program.
  optional<Setting> reported_;
  bool is_cooling_{false};
};

}  // namespace esphome::homematicip
