#pragma once

#include <cstdint>

#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"
#include "humidifier_model.h"

namespace esphome::humidifier {

enum class HumidifierPublishResult : uint8_t {
  HUMIDIFIER_PUBLISH_RESULT_NONE,      // No recognized state fields.
  HUMIDIFIER_PUBLISH_RESULT_PARTIAL,   // Some fields applied, some rejected.
  HUMIDIFIER_PUBLISH_RESULT_APPLIED,   // Every recognized field applied.
  HUMIDIFIER_PUBLISH_RESULT_REJECTED,  // Recognized fields were present but none applied.
};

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
  HumidifierPublishResult publish_confirmed_state(const HumidifierCommand &state);
  void publish_state();

 protected:
  // Implementations dispatch commands; they publish later when state is known.
  virtual bool can_control() { return true; }
  virtual void control(const HumidifierCommand &command) = 0;
  HumidifierModel model_;
};

}  // namespace esphome::humidifier
