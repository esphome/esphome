#include "pd_pioneer_data.h"
#include "esphome/components/climate_ir/climate_ir.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::pd_pioneer_ir {

using climate_ir::IRCode;

const char *const FAN_STEP_NAMES[FAN_STEP_COUNT] PROGMEM = {"Oscillate", "Speed 1", "Speed 2", "Speed 3",
                                                            "Speed 4",   "Speed 5", "Speed 6", "Strong"};

// Default frames stay in flash; the constructor copies them with progmem_memcpy. Even byte 5 is PWR_ON, byte 6
// MODE_COOL
static const uint8_t DEFAULT_ODD[] PROGMEM = {0x23, 0xCB, 0x26, 0x02, 0x00, 0x40, 0xC0,
                                              0x00, 0xC3, 0x00, 0x00, 0x00, 0x00};
static const uint8_t DEFAULT_EVEN[] PROGMEM = {0x23, 0xCB, 0x26, 0x01, 0x00, 0x24, 0x03,
                                               0x0B, 0x05, 0x00, 0x00, 0x00, 0x80};

// Odd positions 5 and 6, then the even position 8 fan code, indexed by FanStep. Strong repeats speed 6
static const uint8_t FAN_CODES[FAN_STEP_COUNT][3] PROGMEM = {{0x40, 0x20, 0x00}, {0x60, 0x40, 0x02}, {0x40, 0x40, 0x02},
                                                             {0x40, 0x60, 0x03}, {0x40, 0x80, 0x03}, {0x40, 0xA0, 0x05},
                                                             {0x40, 0xC0, 0x05}, {0x40, 0xC0, 0x05}};

// The step each standard fan mode sends
static constexpr IRCode STANDARD_FANS[] PROGMEM = {
    {climate::CLIMATE_FAN_AUTO, static_cast<uint8_t>(FanStep::FAN_STEP_OSCILLATE)},
    {climate::CLIMATE_FAN_LOW, static_cast<uint8_t>(FanStep::FAN_STEP_SPEED_1)},
    {climate::CLIMATE_FAN_MEDIUM, static_cast<uint8_t>(FanStep::FAN_STEP_SPEED_3)},
    {climate::CLIMATE_FAN_HIGH, static_cast<uint8_t>(FanStep::FAN_STEP_SPEED_6)},
};

ControlData::ControlData() : odd_(DEFAULT_ODD, sizeof(DEFAULT_ODD)), even_(DEFAULT_EVEN, sizeof(DEFAULT_EVEN)) {}

void ControlData::set_temp(float temp_c) {
  // The temperature travels as 31 - C in whole degrees at position 7, with bit 2 of position 12 adding a half
  temp_c = clamp(temp_c, static_cast<float>(PDPIONEER_TEMPC_MIN), static_cast<float>(PDPIONEER_TEMPC_MAX));
  // Round to a quarter, then down to a half, so Fahrenheit set points encode as before
  const int halves = static_cast<int>(lroundf(temp_c * 4)) / 2;
  this->even_[7] = static_cast<uint8_t>(31 - halves / 2);
  this->even_[12] = static_cast<uint8_t>(0x80 | ((halves & 1) ? 0x04 : 0x00));
}

void ControlData::set_mode(ClimateMode mode) {
  switch (mode) {
    case ClimateMode::CLIMATE_MODE_OFF:
      this->even_[5] = PWR_OFF;
      this->even_[6] = MODE_HEAT;
      this->even_[7] = 0x0C;
      this->even_[12] = 0x80;
      return;
    case ClimateMode::CLIMATE_MODE_COOL:
      this->even_[6] = MODE_COOL;
      break;
    case ClimateMode::CLIMATE_MODE_DRY:
      this->even_[6] = MODE_DRY;
      break;
    case ClimateMode::CLIMATE_MODE_FAN_ONLY:
      this->even_[6] = MODE_FAN_ONLY;
      break;
    case ClimateMode::CLIMATE_MODE_HEAT:
      this->even_[6] = MODE_HEAT;
      break;
    default:
      this->even_[6] = MODE_AUTO;
      break;
  }
  this->even_[5] = PWR_ON;
}

optional<ClimateMode> ControlData::get_mode(const PDPioneerData &even) {
  if ((even[5] & ~DISPLAY_OFF) == PWR_OFF)
    return ClimateMode::CLIMATE_MODE_OFF;
  switch (even[6] & ~FAN_STRONG) {
    case MODE_COOL:
      return ClimateMode::CLIMATE_MODE_COOL;
    case MODE_DRY:
      return ClimateMode::CLIMATE_MODE_DRY;
    case MODE_FAN_ONLY:
      return ClimateMode::CLIMATE_MODE_FAN_ONLY;
    case MODE_HEAT:
      return ClimateMode::CLIMATE_MODE_HEAT;
    case MODE_AUTO:
      return ClimateMode::CLIMATE_MODE_HEAT_COOL;
    default:
      return {};
  }
}

void ControlData::finalize() {
  const size_t idx = static_cast<size_t>(this->fan_);
  this->odd_[5] = progmem_read_byte(&FAN_CODES[idx][0]);
  this->odd_[6] = progmem_read_byte(&FAN_CODES[idx][1]);
  this->odd_[7] = this->swing_;
  this->even_[8] = static_cast<uint8_t>(progmem_read_byte(&FAN_CODES[idx][2]) |
                                        ((this->swing_ & SWING_VERTICAL) ? SWING_VERTICAL_EVEN_MASK : 0));
  // An off command carries no fan flag
  if (this->fan_ == FanStep::FAN_STEP_STRONG && (this->even_[5] & ~DISPLAY_OFF) != PWR_OFF)
    this->even_[6] |= FAN_STRONG;
  this->odd_.finalize();
  this->even_.finalize();
}

FanStep ControlData::fan_step_for(ClimateFanMode mode) {
  return static_cast<FanStep>(
      climate_ir::to_ir_code(STANDARD_FANS, mode, static_cast<uint8_t>(FanStep::FAN_STEP_SPEED_6)));
}

optional<ClimateFanMode> ControlData::fan_mode_for(FanStep step) {
  const auto entry = climate_ir::find_ir_code(STANDARD_FANS, static_cast<uint8_t>(step), true);
  if (!entry.has_value())
    return {};
  return static_cast<ClimateFanMode>(entry->value);
}

const char *ControlData::fan_step_name(FanStep step) {
  return progmem_read_ptr(&FAN_STEP_NAMES[static_cast<size_t>(step)]);
}

optional<FanStep> ControlData::fan_step_from_name(StringRef name) {
  for (size_t idx = 0; idx < FAN_STEP_COUNT; idx++) {
    if (name == progmem_read_ptr(&FAN_STEP_NAMES[idx]))
      return static_cast<FanStep>(idx);
  }
  return {};
}

optional<FanStep> ControlData::get_odd_fan_step(const PDPioneerData &odd) {
  // Strong shares speed 6's odd bytes, so the odd burst never reports it
  for (size_t idx = 0; idx < FAN_STEP_COUNT - 1; idx++) {
    if (progmem_read_byte(&FAN_CODES[idx][0]) == odd[5] && progmem_read_byte(&FAN_CODES[idx][1]) == odd[6])
      return static_cast<FanStep>(idx);
  }
  return {};
}

FanStep ControlData::get_fan_step(const PDPioneerData &even, optional<FanStep> odd_step) {
  if ((even[6] & FAN_STRONG) != 0)
    return FanStep::FAN_STEP_STRONG;
  const uint8_t code = even[8] & ~SWING_VERTICAL_EVEN_MASK;
  // The odd burst gives the exact speed when it belongs to the same fan group as the even burst
  if (odd_step.has_value() && progmem_read_byte(&FAN_CODES[static_cast<size_t>(*odd_step)][2]) == code)
    return *odd_step;
  // Without it, the group is shown as the step a standard fan mode sends
  for (const auto &entry : STANDARD_FANS) {
    const uint8_t step = progmem_read_byte(&entry.code);
    if (progmem_read_byte(&FAN_CODES[step][2]) == code)
      return static_cast<FanStep>(step);
  }
  return FanStep::FAN_STEP_SPEED_6;
}

void ControlData::set_swing_mode(climate::ClimateSwingMode mode) {
  const bool vertical = mode == climate::CLIMATE_SWING_VERTICAL || mode == climate::CLIMATE_SWING_BOTH;
  const bool horizontal = mode == climate::CLIMATE_SWING_HORIZONTAL || mode == climate::CLIMATE_SWING_BOTH;
  this->swing_ = static_cast<uint8_t>((vertical ? SWING_VERTICAL : 0) | (horizontal ? SWING_HORIZONTAL : 0));
}

climate::ClimateSwingMode ControlData::get_swing_mode(const PDPioneerData &even, bool horizontal) {
  const bool vertical = (even[8] & SWING_VERTICAL_EVEN_MASK) == SWING_VERTICAL_EVEN_MASK;
  if (vertical)
    return horizontal ? climate::CLIMATE_SWING_BOTH : climate::CLIMATE_SWING_VERTICAL;
  return horizontal ? climate::CLIMATE_SWING_HORIZONTAL : climate::CLIMATE_SWING_OFF;
}

}  // namespace esphome::pd_pioneer_ir
