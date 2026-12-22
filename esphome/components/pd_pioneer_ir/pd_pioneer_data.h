#pragma once

#include "esphome/components/remote_base/pd_pioneer_protocol.h"
#include "esphome/components/climate/climate_mode.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::pd_pioneer_ir {

constexpr uint8_t PDPIONEER_TEMPC_MIN = 16;
constexpr uint8_t PDPIONEER_TEMPC_MAX = 31;

using climate::ClimateMode;
using climate::ClimateFanMode;
using remote_base::PDPioneerData;

/// The remote's fan button cycles through these in order, then wraps back to the first
enum class FanStep : uint8_t {
  FAN_STEP_OSCILLATE,  // the fan pulses from low to high
  FAN_STEP_SPEED_1,
  FAN_STEP_SPEED_2,
  FAN_STEP_SPEED_3,
  FAN_STEP_SPEED_4,
  FAN_STEP_SPEED_5,
  FAN_STEP_SPEED_6,
  FAN_STEP_STRONG,  // speed 6 with a flag in the even burst
};
static constexpr size_t FAN_STEP_COUNT = static_cast<size_t>(FanStep::FAN_STEP_STRONG) + 1;

/// Custom fan mode names, indexed by FanStep
extern const char *const FAN_STEP_NAMES[FAN_STEP_COUNT];

class ControlData {
 public:
  ControlData();
  void set_temp(float temp_c);
  void set_mode(ClimateMode mode);
  void set_fan_step(FanStep step) { this->fan_ = step; }
  void set_fan_mode(ClimateFanMode mode) { this->fan_ = fan_step_for(mode); }
  void set_swing_mode(climate::ClimateSwingMode mode);
  void set_eco(bool enabled) {
    if (enabled)
      this->even_[5] = PWR_ECO;
  }

  /// The display flag shares the power byte, so call this after set_eco()
  void set_display(bool on) {
    if (!on && this->even_[5] != PWR_OFF)
      this->even_[5] |= DISPLAY_OFF;
  }

  /// Write the fan and swing positions, which share bytes, then the checksums
  void finalize();
  const PDPioneerData &odd() const { return this->odd_; }
  const PDPioneerData &even() const { return this->even_; }

  /// Clamped to the set point range, so a frame from a sibling remote cannot publish an impossible value
  static float get_temp(const PDPioneerData &even) {
    const float temp = ((even[12] & 0x04) ? 31.5f : 31.0f) - static_cast<float>(even[7]);
    return clamp(temp, static_cast<float>(PDPIONEER_TEMPC_MIN), static_cast<float>(PDPIONEER_TEMPC_MAX));
  }
  /// Empty for a mode byte this remote does not use
  static optional<ClimateMode> get_mode(const PDPioneerData &even);
  static bool is_off(const PDPioneerData &even) { return (even[5] & ~DISPLAY_OFF) == PWR_OFF; }
  static bool get_eco(const PDPioneerData &even) { return (even[5] & ~DISPLAY_OFF) == PWR_ECO; }
  static bool get_display(const PDPioneerData &even) { return (even[5] & DISPLAY_OFF) == 0; }
  /// The step a standard fan mode is sent as
  static FanStep fan_step_for(ClimateFanMode mode);
  /// The standard fan mode that sends exactly this step, if there is one
  static optional<ClimateFanMode> fan_mode_for(FanStep step);
  /// Compares pointers, so name must be an entry of FAN_STEP_NAMES
  static optional<FanStep> fan_step_from_name(const char *name);
  static const char *fan_step_name(FanStep step) {
    return progmem_read_ptr(&FAN_STEP_NAMES[static_cast<size_t>(step)]);
  }
  /// Empty when the odd burst's fan bytes are not one of the remote's steps
  static optional<FanStep> get_odd_fan_step(const PDPioneerData &odd);
  /// The even burst alone tells Strong and the fan group; a matching odd burst adds the exact speed.
  /// A lost odd burst therefore cannot publish a stale speed.
  static FanStep get_fan_step(const PDPioneerData &even, optional<FanStep> odd_step);
  /// Only the odd burst carries horizontal swing; the even burst carries vertical swing
  static bool get_horizontal_swing(const PDPioneerData &odd) { return (odd[7] & SWING_HORIZONTAL) == SWING_HORIZONTAL; }
  static climate::ClimateSwingMode get_swing_mode(const PDPioneerData &even, bool horizontal);

 protected:
  static constexpr uint8_t MODE_HEAT = 0x01;
  static constexpr uint8_t MODE_DRY = 0x02;
  static constexpr uint8_t MODE_COOL = 0x03;
  static constexpr uint8_t MODE_FAN_ONLY = 0x07;
  static constexpr uint8_t MODE_AUTO = 0x08;

  static constexpr uint8_t PWR_ON = 0x24;
  static constexpr uint8_t PWR_ECO = 0x25;
  static constexpr uint8_t PWR_OFF = 0xA0;
  /// Set on even position 5, next to PWR_ON or PWR_ECO, to turn the unit's display off
  static constexpr uint8_t DISPLAY_OFF = 0x40;

  /// Set on even position 6, next to the mode, while the fan is on Strong
  static constexpr uint8_t FAN_STRONG = 0x40;

  static constexpr uint8_t SWING_VERTICAL = 0x08;
  static constexpr uint8_t SWING_HORIZONTAL = 0x90;
  /// Vertical swing also sets this mask on even frame position 8 (fan sub-code).
  static constexpr uint8_t SWING_VERTICAL_EVEN_MASK = 0x38;

  PDPioneerData odd_;
  PDPioneerData even_;
  FanStep fan_{FanStep::FAN_STEP_SPEED_6};
  /// Odd-burst position 7: SWING_VERTICAL and SWING_HORIZONTAL flags
  uint8_t swing_{0};
};

}  // namespace esphome::pd_pioneer_ir
