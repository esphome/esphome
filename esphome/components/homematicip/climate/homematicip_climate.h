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
    bool is_changing;
    bool is_lost;  // Nothing was confirmed before it. Only sent again if the thermostat is still off because of it.
    bool operator==(const Stored &) const = default;
  };

  static constexpr Setting NO_SETTING{0, climate::CLIMATE_MODE_OFF};
  static constexpr uint32_t CHECK_TIMEOUT_ID = 0;
  static constexpr uint32_t MIN_CHECK_DELAY_MS = 10 * 1000;
  static constexpr uint32_t MAX_CHECK_DELAY_MS = 15 * 60 * 1000;  // Several of them share the airtime

  climate::ClimateTraits traits() override;
  void control(const climate::ClimateCall &call) override;
  bool send_next_(const Setting &setting, const Status &status, bool is_off);
  void save_();
  void update_can_drop_();
  void check_later_();

  Device *const device_;
  ESPPreferenceObject preference_;
  Stored stored_{NO_SETTING, false, true};
  /// Empty if nothing was set yet
  optional<Setting> setting_;
  /// What the thermostat had before, to return to it if a new setting is lost. Not its own program.
  optional<Setting> confirmed_;
  /// The last one that was lost, as a part of it may have arrived
  Setting lost_{NO_SETTING};
  uint32_t check_delay_ms_{MIN_CHECK_DELAY_MS};
  optional<bool> is_cooling_;  // Empty if that is not certain
  bool is_changing_{false};    // Between heating and cooling. If it is off then, nobody wanted that.
  /// Whether someone who uses the thermostat can replace the command that waits. Not if a part of a change was sent.
  bool can_drop_{false};
};

}  // namespace esphome::homematicip
