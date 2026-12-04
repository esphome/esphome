#pragma once

#include <utility>

#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"
#include "humidifier_model.h"

namespace esphome::humidifier {

class Humidifier : public EntityBase {
 public:
  void set_modes(const char *const *modes, size_t count) { this->model_.set_modes(modes, count); }
  template<size_t N> void set_modes(const char *const (&modes)[N]) { this->model_.set_modes(modes, N); }
  void set_humidity_range(float min, float max, float step) { this->model_.set_humidity_range(min, max, step); }
  float min_humidity() const { return this->model_.min_humidity(); }
  float max_humidity() const { return this->model_.max_humidity(); }
  float humidity_step() const { return this->model_.humidity_step(); }
  const ConstVector<const char *, true> &modes() const { return this->model_.modes(); }
  size_t mode_count() const { return this->model_.modes().size(); }
  std::optional<uint16_t> find_mode(const char *mode, size_t len) const { return this->model_.find_mode(mode, len); }
  bool is_on() const { return this->model_.is_on(); }
  bool is_active() const { return this->model_.is_active(); }
  float current_humidity() const { return this->model_.current_humidity(); }
  float target_humidity() const { return this->model_.target_humidity(); }
  const char *mode() const { return this->model_.mode(); }
  bool set_current_humidity(float value) {
    bool valid = this->model_.set_current_humidity(value);
    this->publish_state();
    return valid;
  }
  void set_active(bool value) {
    this->model_.set_active(value);
    this->publish_state();
  }
  // True means the command was valid and dispatched, not that hardware accepted it.
  bool apply(const HumidifierCommand &command) {
    if (!this->model_.validate(command) || !this->can_control()) {
      return false;
    }
    this->control(command);
    return true;
  }
  // Publish only state observed from the device, or explicitly assumed by an optimistic platform.
  bool publish_confirmed_state(const HumidifierCommand &state) {
    if (!this->model_.apply(state)) {
      return false;
    }
    // Only a confirmed on/off value makes the power state known; humidity-only updates must not
    // report an unknown humidifier as off to API clients.
    if (state.on) {
      this->set_has_state(true);
    }
    this->publish_state();
    return true;
  }
  void publish_state();
  template<typename F> void add_on_state_callback(F &&callback) { this->callbacks_.add(std::forward<F>(callback)); }

 protected:
  // Implementations dispatch commands; they publish later when state is known.
  virtual bool can_control() { return true; }
  virtual void control(const HumidifierCommand &command) = 0;
  HumidifierModel model_;
  EntityCallbackManager<void()> callbacks_;
};

}  // namespace esphome::humidifier
