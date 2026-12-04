#pragma once

#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"
#include "humidifier_model.h"

namespace esphome::humidifier {

class Humidifier : public EntityBase {
 public:
  void set_modes(const char *const *modes, size_t count) { model_.set_modes(modes, count); }
  template<size_t N> void set_modes(const char *const (&modes)[N]) { model_.set_modes(modes, N); }
  void set_humidity_range(float min, float max, float step) { model_.set_humidity_range(min, max, step); }
  float min_humidity() const { return model_.min_humidity(); }
  float max_humidity() const { return model_.max_humidity(); }
  float humidity_step() const { return model_.humidity_step(); }
  const ConstVector<const char *, true> &modes() const { return model_.modes(); }
  size_t mode_count() const { return model_.mode_count(); }
  std::optional<uint16_t> find_mode(const char *mode, size_t len) const { return model_.find_mode(mode, len); }
  bool is_on() const { return model_.is_on(); }
  bool is_active() const { return model_.is_active(); }
  float current_humidity() const { return model_.current_humidity(); }
  float target_humidity() const { return model_.target_humidity(); }
  const char *mode() const { return model_.mode(); }
  bool set_current_humidity(float value) {
    bool valid = model_.set_current_humidity(value);
    publish_state();
    return valid;
  }
  void set_active(bool value) {
    model_.set_active(value);
    publish_state();
  }
  // True means the command was valid and dispatched, not that hardware accepted it.
  bool apply(const HumidifierCommand &command) {
    if (!model_.validate(command) || !this->can_control()) {
      return false;
    }
    this->control(command);
    return true;
  }
  // Publish only state observed from the device, or explicitly assumed by an optimistic platform.
  bool publish_confirmed_state(const HumidifierCommand &state) {
    if (!model_.apply(state)) {
      return false;
    }
    publish_state();
    return true;
  }
  void publish_state();
  void add_on_state_callback(std::function<void()> callback) { callbacks_.add(std::move(callback)); }

 protected:
  // Implementations dispatch commands; they publish later when state is known.
  virtual bool can_control() { return true; }
  virtual void control(const HumidifierCommand &command) = 0;
  HumidifierModel model_;
  CallbackManager<void()> callbacks_;
};

}  // namespace esphome::humidifier
