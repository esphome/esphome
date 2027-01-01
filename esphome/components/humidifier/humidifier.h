#pragma once

#include "esphome/core/entity_base.h"
#include "humidifier_model.h"

namespace esphome::humidifier {

class Humidifier : public EntityBase {
 public:
  void set_modes(const char *const *modes, size_t count) { this->model_.set_modes(modes, count); }
  template<size_t N> void set_modes(const char *const (&modes)[N]) { this->model_.set_modes(modes, N); }
  // Returns false and keeps the previous range when the new range is invalid.
  bool set_humidity_range(uint8_t min, uint8_t max, uint8_t step);
  float min_humidity() const { return this->model_.min_humidity(); }
  float max_humidity() const { return this->model_.max_humidity(); }
  float humidity_step() const { return this->model_.humidity_step(); }
  const ConstVector<const char *, true> &modes() const { return this->model_.modes(); }
  std::optional<uint16_t> find_mode(const char *mode, size_t len) const { return this->model_.find_mode(mode, len); }
  bool is_on() const { return this->model_.is_on(); }
  bool is_active() const { return this->model_.is_active(); }
  float current_humidity() const { return this->model_.current_humidity(); }
  float target_humidity() const { return this->model_.target_humidity(); }
  const char *mode() const { return this->model_.mode(); }
  bool set_current_humidity(float value);
  void set_active(bool value) {
    this->model_.set_active(value);
    this->publish_state();
  }
  // True means the command was valid and dispatched, not that hardware accepted it.
  bool apply(const HumidifierCommand &command);
  // Publish only state observed from the device, or explicitly assumed by an optimistic platform.
  // Returns true when every field present was applied; false for an empty state or a rejected field.
  bool publish_confirmed_state(const HumidifierCommand &state);
  void publish_state();

 protected:
  // Implementations dispatch commands; they publish later when state is known.
  virtual void control(const HumidifierCommand &command) = 0;
  HumidifierModel model_;
};

}  // namespace esphome::humidifier
