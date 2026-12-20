#pragma once

#include <cinttypes>
#include <type_traits>
#include <utility>

#include "esphome/core/component.h"
#include "esphome/core/automation.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/components/binary_sensor/binary_sensor.h"

namespace esphome::binary_sensor {

struct MultiClickTriggerEvent {
  uint32_t state;  // Not bool: all-word fields allow aligned loads from PROGMEM on ESP8266
  uint32_t min_length;
  uint32_t max_length;
};
// Read straight from PROGMEM; a byte-sized field would fault on ESP8266.
static_assert(std::is_same_v<decltype(MultiClickTriggerEvent::state), uint32_t> &&
                  sizeof(MultiClickTriggerEvent) == 3 * sizeof(uint32_t),
              "MultiClickTriggerEvent fields must all be uint32_t");

bool match_interval(uint32_t min_length, uint32_t max_length, uint32_t length);

/// Times the presses of one on_click automation.
class ClickDetector {
 public:
  /// Whether `state` ends a press of min_length to max_length ms; a max_length of 0 means no maximum.
  bool check(bool state, uint32_t min_length, uint32_t max_length);

 protected:
  uint32_t start_time_{0};  ///< The millis() time when the press started.
};

/// Times the presses of one on_double_click automation.
class DoubleClickDetector {
 public:
  /// Whether `state` is the second press, with the first press and the gap both in the window.
  bool check(bool state, uint32_t min_length, uint32_t max_length);

 protected:
  uint32_t start_time_{0};  ///< The millis() time of the edge before the last one.
  uint32_t end_time_{0};    ///< The millis() time of the last edge.
};

/// One on_multi_click automation, a codegen PROGMEM entry. All words, for aligned loads on ESP8266.
struct MultiClickAutomation {
  const MultiClickTriggerEvent *timing;  ///< Codegen PROGMEM table, shared by automations with the same timing.
  void (*fire)();                        ///< Runs the automation's actions.
  uint32_t invalid_cooldown;
  uint32_t timing_count;
};

/// Where one on_multi_click automation is in its timing.
struct MultiClickState {
  uint8_t at_index;  ///< 0: not matching, otherwise the index of the next timing event.
  bool in_cooldown;
  bool valid;
};

/// The on_multi_click state machines of one binary sensor: one Component and one state callback
/// for all of the sensor's on_multi_click automations.
class MultiClickTracker final : public Component {
 public:
  /// `automations` is a codegen PROGMEM table and `states` a codegen static array, both `count` long.
  MultiClickTracker(BinarySensor *parent, const MultiClickAutomation *automations, MultiClickState *states,
                    uint8_t count)
      : parent_(parent), automations_(automations), states_(states), count_(count) {}

  void setup() override {
    this->last_state_ = this->parent_->get_state_default(false);
    this->parent_->add_on_state_callback([this](bool state) { this->on_state_(state); });
  }

  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  MultiClickTracker(const MultiClickTracker &) = delete;
  MultiClickTracker &operator=(const MultiClickTracker &) = delete;

 protected:
  void on_state_(bool state);
  void step_(uint8_t index, bool state);
  void schedule_cooldown_(uint8_t index);
  void schedule_is_valid_(uint8_t index, uint32_t min_length);
  void schedule_is_not_valid_(uint8_t index, uint32_t max_length);
  void schedule_trigger_(uint8_t index, uint32_t delay);
  void trigger_(uint8_t index);
  void cancel_timers_(uint8_t index);

  BinarySensor *parent_;
  const MultiClickAutomation *automations_;
  MultiClickState *states_;
  uint8_t count_;
  bool last_state_{false};
};

}  // namespace esphome::binary_sensor
