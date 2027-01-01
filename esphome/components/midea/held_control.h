#pragma once

#include <type_traits>
#include <utility>

namespace esphome::midea::ac {

/// True if an older fan speed not sent yet must be dropped: the fan mode is in the same byte, and MideaUART sets it to
/// auto for the auto mode and the presets, so sending the speed afterwards would undo the control.
template<typename Control> bool replaces_fan_speed(const Control &control) {
  using Mode = std::decay_t<decltype(control.mode.value())>;
  using Preset = std::decay_t<decltype(control.preset.value())>;
  return control.fanMode.hasValue() || control.mode == Mode::MODE_AUTO ||
         (control.preset.hasValue() && control.preset.value() != Preset::PRESET_NONE);
}

/// Climate controls held until the request on its way is done; newer values replace older ones.
/// A template of MideaUART's Control struct, so it also builds for the unit tests, without MideaUART.
template<typename Control> class HeldControl {
 public:
  using Mode = std::decay_t<decltype(std::declval<Control>().mode.value())>;

  bool active() const { return this->active_; }

  void add(const Control &control) {
    merge(this->control_.targetTemp, control.targetTemp);
    merge(this->control_.mode, control.mode);
    merge(this->control_.preset, control.preset);
    merge(this->control_.fanMode, control.fanMode);
    merge(this->control_.swingMode, control.swingMode);
    if (!(control.mode == Mode::MODE_OFF))
      merge(this->on_mode_, control.mode);
    this->active_ = true;
  }

  /// Turn on in the mode last used: the last one held, else the one take() is given, which a request on its way may
  /// still change
  void add_power_on() {
    if (this->control_.mode == Mode::MODE_OFF)
      this->control_.mode = this->on_mode_;
    this->power_on_ = true;
    this->active_ = true;
  }

  Control take(Mode last_mode) {
    Control control = this->control_;
    if (this->power_on_ && !control.mode.hasValue())
      control.mode = last_mode;
    *this = {};
    return control;
  }

 protected:
  template<typename T> static void merge(T &dst, const T &src) {
    if (src.hasValue())
      dst = src;
  }

  Control control_{};
  decltype(Control::mode) on_mode_{};  // the last held mode other than off
  bool power_on_{false};
  bool active_{false};
};

}  // namespace esphome::midea::ac
