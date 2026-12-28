#include "fan.h"
#include "automation.h"
#include "esphome/core/defines.h"
#include "esphome/core/controller_registry.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"

namespace esphome::fan {

ESPHOME_LOG_TAG(TAG, "fan");

static const FanPresetModes EMPTY_PRESET_MODES;  // NOLINT

const FanPresetModes &FanTraits::supported_preset_modes() const {
  return this->preset_modes_ != nullptr ? *this->preset_modes_ : EMPTY_PRESET_MODES;
}

// Fan direction strings indexed by FanDirection enum (0-1): FORWARD, REVERSE, plus UNKNOWN
PROGMEM_STRING_TABLE(FanDirectionStrings, "FORWARD", "REVERSE", "UNKNOWN");

const LogString *fan_direction_to_string(FanDirection direction) { return FanDirectionStrings::get_log_str(direction); }

FanCall &FanCall::set_preset_mode(const std::string &preset_mode) {
  return this->set_preset_mode(preset_mode.data(), preset_mode.size());
}

FanCall &FanCall::set_preset_mode(const char *preset_mode) {
  return this->set_preset_mode(preset_mode, preset_mode ? strlen(preset_mode) : 0);
}

FanCall &FanCall::set_preset_mode(const char *preset_mode, size_t len) {
  this->preset_mode_ = UNSET;
  if (preset_mode == nullptr || len == 0) {
    return *this;
  }

  // Validate against the traits immediately and keep the index; traits only ever reference the fan's own list
  auto traits = this->parent_.get_traits();
  const auto &modes = traits.supported_preset_modes();
  for (size_t i = 0; i < modes.size() && i < UNSET; i++) {
    if (strncmp(modes[i], preset_mode, len) == 0 && modes[i][len] == '\0') {
      this->preset_mode_ = i;
      return *this;
    }
  }
  ESP_LOGW(TAG, "%s: Preset mode '%.*s' not supported", LOG_STR_ARG(this->parent_.get_log_name()), (int) len,
           preset_mode);
  return *this;
}

const char *FanCall::get_preset_mode() const {
  return this->preset_mode_ == UNSET ? nullptr : this->parent_.supported_preset_modes_[this->preset_mode_];
}

bool FanCall::parse_oscillating(const char *str, const char *on, const char *off) {
  auto val = parse_on_off(str, on, off);
  if (val == PARSE_NONE)
    return false;
  this->set_oscillating(val == PARSE_TOGGLE ? !this->parent_.oscillating : val == PARSE_ON);
  return true;
}

void FanCall::perform() {
  ESP_LOGV(TAG, "'%s' - Setting:", LOG_STR_ARG(this->parent_.get_log_name()));
  this->validate_();
  if (this->binary_state_ != UNSET) {
    ESP_LOGV(TAG, "  State: %s", ONOFF(this->binary_state_));
  }
  if (this->oscillating_ != UNSET) {
    ESP_LOGV(TAG, "  Oscillating: %s", YESNO(this->oscillating_));
  }
  if (this->speed_ != NO_SPEED) {
    ESP_LOGV(TAG, "  Speed: %d", this->speed_);
  }
  if (this->direction_ != UNSET) {
    ESP_LOGV(TAG, "  Direction: %s", LOG_STR_ARG(fan_direction_to_string(static_cast<FanDirection>(this->direction_))));
  }
  if (this->preset_mode_ != UNSET) {
    ESP_LOGV(TAG, "  Preset Mode: %s", this->get_preset_mode());
  }
  this->parent_.control(*this);
}

void FanCall::validate_() {
  auto traits = this->parent_.get_traits();

  // The fan's preset list may have been replaced since the index was taken
  if (this->preset_mode_ >= this->parent_.supported_preset_modes_.size())
    this->preset_mode_ = UNSET;

  if (this->speed_ != NO_SPEED) {
    this->speed_ = clamp(this->speed_, 1, traits.supported_speed_count());

    // https://developers.home-assistant.io/docs/core/entity/fan/#preset-modes
    // "Manually setting a speed must disable any set preset mode"
    this->preset_mode_ = UNSET;
  }

  // when turning on...
  if (!this->parent_.state &&
      this->binary_state_ == 1
      // ..,and no preset mode will be active...
      && !this->has_preset_mode() &&
      !this->parent_.has_preset_mode()
      // ...and neither current nor new speed is available...
      && traits.supports_speed() && this->parent_.speed == 0 && this->speed_ == NO_SPEED) {
    // ...set speed to 100%
    this->speed_ = traits.supported_speed_count();
  }

  if (this->oscillating_ != UNSET && !traits.supports_oscillation()) {
    ESP_LOGW(TAG, "%s: Oscillation not supported", LOG_STR_ARG(this->parent_.get_log_name()));
    this->oscillating_ = UNSET;
  }

  if (this->speed_ != NO_SPEED && !traits.supports_speed()) {
    ESP_LOGW(TAG, "%s: Speed control not supported", LOG_STR_ARG(this->parent_.get_log_name()));
    this->speed_ = NO_SPEED;
  }

  if (this->direction_ != UNSET && !traits.supports_direction()) {
    ESP_LOGW(TAG, "%s: Direction control not supported", LOG_STR_ARG(this->parent_.get_log_name()));
    this->direction_ = UNSET;
  }
}

FanCall FanRestoreState::to_call(Fan &fan) {
  auto call = fan.make_call();
  call.set_state(this->state);
  call.set_oscillating(this->oscillating);
  call.set_speed(this->speed);
  call.set_direction(this->direction);

  auto traits = fan.get_traits();
  if (traits.supports_preset_modes()) {
    // Use stored preset index to get preset name
    const auto &preset_modes = traits.supported_preset_modes();
    if (this->preset_mode < preset_modes.size()) {
      call.set_preset_mode(preset_modes[this->preset_mode]);
    }
  }
  return call;
}
void FanRestoreState::apply(Fan &fan) {
  fan.state = this->state;
  fan.oscillating = this->oscillating;
  fan.speed = this->speed;
  fan.direction = this->direction;

  auto traits = fan.get_traits();
  if (traits.supports_preset_modes()) {
    // Use stored preset index to get preset name from traits
    const auto &preset_modes = traits.supported_preset_modes();
    if (this->preset_mode < preset_modes.size()) {
      fan.set_preset_mode_(preset_modes[this->preset_mode]);
    }
  }

  fan.publish_state();
}

const char *Fan::find_preset_mode_(const char *preset_mode) {
  return this->find_preset_mode_(preset_mode, preset_mode ? strlen(preset_mode) : 0);
}

const char *Fan::find_preset_mode_(const char *preset_mode, size_t len) {
  if (preset_mode == nullptr || len == 0) {
    return nullptr;
  }
  for (const char *mode : this->supported_preset_modes_) {
    if (strncmp(mode, preset_mode, len) == 0 && mode[len] == '\0') {
      return mode;
    }
  }
  return nullptr;
}

bool Fan::set_preset_mode_(const char *preset_mode, size_t len) {
  if (preset_mode == nullptr || len == 0) {
    // Treat nullptr or empty string as clearing the preset mode (no valid preset is "")
    if (this->preset_mode_ == nullptr) {
      return false;  // No change
    }
    this->clear_preset_mode_();
    return true;
  }
  const char *validated = this->find_preset_mode_(preset_mode, len);
  if (validated == nullptr || this->preset_mode_ == validated) {
    return false;  // Preset mode not supported or no change
  }
  this->preset_mode_ = validated;
  return true;
}

bool Fan::set_preset_mode_(const char *preset_mode) {
  return this->set_preset_mode_(preset_mode, preset_mode ? strlen(preset_mode) : 0);
}

bool Fan::set_preset_mode_(const std::string &preset_mode) {
  return this->set_preset_mode_(preset_mode.data(), preset_mode.size());
}

bool Fan::set_preset_mode_(StringRef preset_mode) {
  // Safe: find_preset_mode_ only uses the input for comparison and returns
  // a pointer from traits, so the input StringRef's lifetime doesn't matter.
  return this->set_preset_mode_(preset_mode.c_str(), preset_mode.size());
}

void Fan::clear_preset_mode_() { this->preset_mode_ = nullptr; }

void Fan::apply_preset_mode_(const FanCall &call) {
  if (call.has_preset_mode()) {
    this->preset_mode_ = this->supported_preset_modes_[call.preset_mode_];  // checked by FanCall::validate_()
  } else if (call.speed_ != FanCall::NO_SPEED) {
    // Manually setting speed clears preset (per Home Assistant convention)
    this->clear_preset_mode_();
  }
}

void Fan::publish_state() {
  auto traits = this->get_traits();

  ESP_LOGV(TAG,
           "'%s' >>\n"
           "  State: %s",
           LOG_STR_ARG(this->get_log_name()), ONOFF(this->state));
  if (traits.supports_speed()) {
    ESP_LOGV(TAG, "  Speed: %d", this->speed);
  }
  if (traits.supports_oscillation()) {
    ESP_LOGV(TAG, "  Oscillating: %s", YESNO(this->oscillating));
  }
  if (traits.supports_direction()) {
    ESP_LOGV(TAG, "  Direction: %s", LOG_STR_ARG(fan_direction_to_string(this->direction)));
  }
  if (this->preset_mode_ != nullptr) {
    ESP_LOGV(TAG, "  Preset Mode: %s", this->preset_mode_);
  }
  this->state_callback_.call();
#if defined(USE_FAN) && defined(USE_CONTROLLER_REGISTRY)
  ControllerRegistry::notify_fan_update(this);
#endif
#ifdef USE_FAN_PREFERENCES
  this->save_state_();
#endif
}

#ifdef USE_FAN_PREFERENCES
// Random 32-bit value, change this every time the layout of the FanRestoreState struct changes.
constexpr uint32_t RESTORE_STATE_VERSION = 0x71700ABB;
optional<FanRestoreState> Fan::restore_state_() {
  FanRestoreState recovered{};
  this->rtc_ = this->make_entity_preference<FanRestoreState>(RESTORE_STATE_VERSION);
  bool restored = this->rtc_.load(&recovered);

  if (!restored) {
    // No valid saved data; ensure preset_mode sentinel is set
    recovered.preset_mode = FanRestoreState::NO_PRESET;
  }

  switch (this->restore_mode_) {
    case FanRestoreMode::NO_RESTORE:
      return {};
    case FanRestoreMode::ALWAYS_OFF:
      recovered.state = false;
      return recovered;
    case FanRestoreMode::ALWAYS_ON:
      recovered.state = true;
      return recovered;
    case FanRestoreMode::RESTORE_DEFAULT_OFF:
      recovered.state = restored ? recovered.state : false;
      return recovered;
    case FanRestoreMode::RESTORE_DEFAULT_ON:
      recovered.state = restored ? recovered.state : true;
      return recovered;
    case FanRestoreMode::RESTORE_INVERTED_DEFAULT_OFF:
      recovered.state = restored ? !recovered.state : false;
      return recovered;
    case FanRestoreMode::RESTORE_INVERTED_DEFAULT_ON:
      recovered.state = restored ? !recovered.state : true;
      return recovered;
  }

  return {};
}
void Fan::save_state_() {
  if (this->restore_mode_ == FanRestoreMode::NO_RESTORE) {
    return;
  }

  FanRestoreState state{};
  state.state = this->state;
  state.oscillating = this->oscillating;
  state.speed = this->speed;
  state.direction = this->direction;
  state.preset_mode = FanRestoreState::NO_PRESET;

  if (this->has_preset_mode()) {
    for (size_t i = 0; i < this->supported_preset_modes_.size(); i++) {
      if (this->supported_preset_modes_[i] == this->preset_mode_) {
        state.preset_mode = i;
        break;
      }
    }
  }

  this->rtc_.save(&state);
}
#endif

void Fan::dump_traits_(const char *tag, const char *prefix) {
  auto traits = this->get_traits();

  if (traits.supports_speed()) {
    ESP_LOGCONFIG(tag,
                  "%s  Speed: YES\n"
                  "%s  Speed count: %d",
                  prefix, prefix, traits.supported_speed_count());
  }
  if (traits.supports_oscillation()) {
    ESP_LOGCONFIG(tag, "%s  Oscillation: YES", prefix);
  }
  if (traits.supports_direction()) {
    ESP_LOGCONFIG(tag, "%s  Direction: YES", prefix);
  }
  if (traits.supports_preset_modes()) {
    ESP_LOGCONFIG(tag, "%s  Supported presets:", prefix);
    for (const char *s : traits.supported_preset_modes()) {
      ESP_LOGCONFIG(tag, "%s    - %s", prefix, s);
    }
  }
}

void cycle_speed(Fan *fan, bool off_speed_cycle) {
  const int supported_speed_count = fan->get_traits().supported_speed_count();
  if (supported_speed_count == 0) {
    fan->toggle().perform();
    return;
  }
  const int speed = fan->state ? fan->speed + 1 : 1;
  if (speed > supported_speed_count && off_speed_cycle) {
    // Past the top speed: turn off, and resume at speed 1 when turned on
    fan->turn_off().set_speed(1).perform();
  } else {
    fan->turn_on().set_speed(speed > supported_speed_count ? 1 : speed).perform();
  }
}

}  // namespace esphome::fan
