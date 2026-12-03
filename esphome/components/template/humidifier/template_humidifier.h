#pragma once
#include <utility>

#include "esphome/core/component.h"
#include "esphome/components/humidifier/humidifier.h"
#ifdef USE_SWITCH
#include "esphome/components/switch/switch.h"
#endif
#ifdef USE_SENSOR
#include "esphome/components/sensor/sensor.h"
#endif
#ifdef USE_NUMBER
#include "esphome/components/number/number.h"
#endif
#ifdef USE_SELECT
#include "esphome/components/select/select.h"
#endif
#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif

namespace esphome::template_ {
class TemplateHumidifier final : public Component, public humidifier::Humidifier {
 public:
#ifdef USE_SWITCH
  void set_power(switch_::Switch *v) { power_ = v; }
#endif
#ifdef USE_SENSOR
  void set_current_humidity_sensor(sensor::Sensor *v) { current_ = v; }
#endif
#ifdef USE_NUMBER
  void set_target_humidity(number::Number *v) { target_ = v; }
#endif
#ifdef USE_SELECT
  void set_mode(select::Select *v) { mode_select_ = v; }
#endif
#ifdef USE_BINARY_SENSOR
  void set_active_binary_sensor(binary_sensor::BinarySensor *v) { active_ = v; }
#endif
  void setup() override {
#ifdef USE_SELECT
    if (mode_select_) {
      mode_select_->add_on_state_callback([this](size_t) { this->sync_(); });
    }
#endif
#ifdef USE_SENSOR
    if (current_) {
      current_->add_on_state_callback([this](float) { this->sync_(); });
    }
#endif
#ifdef USE_NUMBER
    if (target_) {
      target_->add_on_state_callback([this](float) { this->sync_(); });
    }
#endif
#ifdef USE_BINARY_SENSOR
    if (active_) {
      active_->add_on_state_callback([this](bool) { this->sync_(); });
    }
#endif
#ifdef USE_SWITCH
    if (power_) {
      power_->add_on_state_callback([this](bool) { this->sync_(); });
      this->sync_();
    }
#endif
  }
  void loop() override {
    const bool ready = this->check_traits_();
    if (!ready) {
      if (!traits_warning_) {
        this->status_set_warning("linked entity traits do not match the humidifier configuration");
        traits_warning_ = true;
      }
    } else {
      if (traits_warning_) {
        this->status_clear_warning();
        traits_warning_ = false;
      }
      if (!traits_ready_) {
        this->sync_();
      }
    }
    traits_ready_ = ready;
  }

 protected:
  bool can_control() override {
    const bool ready = this->check_traits_();
    if (!ready) {
      traits_ready_ = false;
    }
    return ready;
  }
  bool check_traits_() {
#ifdef USE_NUMBER
    if (target_ && (target_->traits.get_min_value() != this->min_humidity() ||
                    target_->traits.get_max_value() != this->max_humidity() ||
                    target_->traits.get_step() != this->humidity_step())) {
      return false;
    }
#endif
#ifdef USE_SELECT
    if (mode_select_) {
      const auto &options = mode_select_->traits.get_options();
      if (options.size() != this->modes().size()) {
        return false;
      }
      for (size_t i = 0; i < options.size(); i++) {
        if (this->modes()[i] != options[i]) {
          return false;
        }
      }
    }
#endif
    return !this->is_failed();
  }
  void sync_() {
    if (!this->can_control()) {
      return;
    }
#ifdef USE_SWITCH
    if (!power_ || !power_->has_state()) {
      return;
    }
    humidifier::HumidifierCommand snapshot;
    snapshot.on = power_->state;
#ifdef USE_NUMBER
    if (target_ && target_->has_state()) {
      snapshot.target_humidity = target_->state;
    }
#endif
#ifdef USE_SELECT
    if (mode_select_) {
      const auto index = mode_select_->active_index();
      if (index && mode_select_->has_index(*index)) {
        snapshot.mode = mode_select_->option_at(*index);
      } else {
        this->model_.clear_mode();
      }
    }
#endif
#ifdef USE_SENSOR
    if (current_ && current_->has_state()) {
      this->model_.set_current_humidity(current_->state);
    }
#endif
#ifdef USE_BINARY_SENSOR
    this->model_.set_active(active_ != nullptr && active_->has_state() && active_->state);
#endif
    // Validate attributes independently so one invalid source cannot hide another.
    auto target = snapshot.target_humidity;
    auto mode = std::move(snapshot.mode);
    snapshot.target_humidity.reset();
    snapshot.mode.reset();
    this->model_.apply(snapshot);
    if (target) {
      humidifier::HumidifierCommand update;
      update.target_humidity = target;
      if (!this->model_.apply(update)) {
        this->model_.clear_target_humidity();
      }
    }
    if (mode) {
      humidifier::HumidifierCommand update;
      update.mode = std::move(mode);
      this->model_.apply(update);
    }
    // A linked source may itself be optimistic; its state is not proof of hardware feedback.
    this->publish_state();
#endif
  }
  void control(const humidifier::HumidifierCommand &command) override {
    if (!this->check_traits_()) {
      return;
    }
#ifdef USE_SWITCH
    if (power_) {
      if (command.on) {
        power_->control(*command.on);
      }
#ifdef USE_NUMBER
      if (command.target_humidity && target_) {
        target_->make_call().set_value(*command.target_humidity).perform();
      }
#endif
#ifdef USE_SELECT
      if (command.mode && mode_select_) {
        mode_select_->make_call().set_option(*command.mode).perform();
      }
#endif
      return;
    }
#endif
    // Legacy standalone simulation deliberately remains optimistic.
    this->publish_confirmed_state(command);
  }
  bool traits_ready_{false};
  bool traits_warning_{false};
#ifdef USE_SWITCH
  switch_::Switch *power_{nullptr};
#endif
#ifdef USE_SENSOR
  sensor::Sensor *current_{nullptr};
#endif
#ifdef USE_NUMBER
  number::Number *target_{nullptr};
#endif
#ifdef USE_SELECT
  select::Select *mode_select_{nullptr};
#endif
#ifdef USE_BINARY_SENSOR
  binary_sensor::BinarySensor *active_{nullptr};
#endif
};
}  // namespace esphome::template_
