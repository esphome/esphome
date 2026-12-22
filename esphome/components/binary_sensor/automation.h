#pragma once

#include <cinttypes>
#include <type_traits>

#include "esphome/core/component.h"
#include "esphome/core/hal.h"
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

/// The sensor's on_long_press and on_short_click, a codegen PROGMEM entry. All words, for aligned
/// loads on ESP8266.
struct LongPressAutomation {
  void (*long_press)();         ///< Runs on_long_press's actions.
  void (*short_click)();        ///< Runs on_short_click's actions; nullptr without one.
  uint32_t long_press_length;   ///< on_long_press fires once the press has lasted this long, while held.
  uint32_t short_click_length;  ///< The shortest press that counts as a short click.
};

/// Tracks the presses of one binary sensor for its timed triggers: one Component for all of the
/// sensor's on_multi_click automations, and for its on_long_press and on_short_click.
class PressTracker final : public Component {
 public:
#ifdef USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER
  /// `automations` is a codegen PROGMEM table and `states` a codegen static array, both `count` long;
  /// left out for a sensor without on_multi_click.
  explicit PressTracker(BinarySensor *parent, const MultiClickAutomation *automations = nullptr,
                        MultiClickState *states = nullptr, uint8_t count = 0)
      : parent_(parent), automations_(automations), states_(states), count_(count) {}
#else
  explicit PressTracker(BinarySensor *parent) : parent_(parent) {}
#endif

#ifdef USE_BINARY_SENSOR_LONG_PRESS_TRIGGER
  /// `long_press` is a codegen PROGMEM entry.
  void set_long_press(const LongPressAutomation *long_press) { this->long_press_ = long_press; }
#endif

  void setup() override;
#ifdef USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER
  /// From the binary sensor's listener block, which also runs before setup().
  void on_state(bool state) {
    if (this->is_ready())
      this->on_state_(state);
  }
#endif

  float get_setup_priority() const override { return setup_priority::HARDWARE; }

 protected:
#ifdef USE_BINARY_SENSOR_LONG_PRESS_TRIGGER
  void on_long_press_state_(optional<bool> previous, optional<bool> current);
#endif
  void on_state_(bool state);
  void step_(uint8_t index, bool state);
  void schedule_cooldown_(uint8_t index);
  void schedule_is_valid_(uint8_t index, uint32_t min_length);
  void schedule_is_not_valid_(uint8_t index, uint32_t max_length);
  void schedule_trigger_(uint8_t index, uint32_t delay);
  void trigger_(uint8_t index);

  BinarySensor *parent_;
#ifdef USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER
  const MultiClickAutomation *automations_;
  MultiClickState *states_;
#endif
#ifdef USE_BINARY_SENSOR_LONG_PRESS_TRIGGER
  const LongPressAutomation *long_press_{nullptr};
  uint32_t press_start_{0};  ///< The millis() time when the press started.
#endif
#ifdef USE_BINARY_SENSOR_MULTI_CLICK_TRIGGER
  uint8_t count_;
  bool last_state_{false};
#endif
};

}  // namespace esphome::binary_sensor
