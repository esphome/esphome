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

  struct Stored {
    Setting setting;
    uint8_t old_target;
    bool operator==(const Stored &) const = default;
  };

  static constexpr Setting NO_SETTING{0, climate::CLIMATE_MODE_OFF};

  climate::ClimateTraits traits() override;
  void control(const climate::ClimateCall &call) override;
  void send_setting_(const Setting &setting);
  void save_();

  Device *const device_;
  ESPPreferenceObject preference_;
  /// Empty if nothing was set yet
  optional<Setting> setting_;
  /// What the thermostat has, to return to it if a new setting is lost. Not its own program.
  optional<Setting> reported_;
  Stored stored_{NO_SETTING, 0};
  /// The target from before a new mode, which is a command of its own. With it, the new mode was not set by hand. Else
  /// 0.
  uint8_t old_target_{0};
  bool is_cooling_{false};
  bool is_half_sent_{false};  // It has the new mode, but not the target yet
};

}  // namespace esphome::homematicip
