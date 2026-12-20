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

/// The on_multi_click state machine; FireCallback supplies the call to the automation.
class MultiClickBase : public FiringComponent<> {
 public:
  /// `timing` is a codegen PROGMEM table shared by automations with the same timing.
  MultiClickBase(BinarySensor *parent, const MultiClickTriggerEvent *timing, uint8_t timing_count)
      : parent_(parent), timing_(timing), timing_count_(timing_count) {}

  void setup() override {
    this->last_state_ = this->parent_->get_state_default(false);
    this->parent_->add_on_state_callback([this](bool state) { this->on_state_(state); });
  }

  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  void set_invalid_cooldown(uint32_t invalid_cooldown) { this->invalid_cooldown_ = invalid_cooldown; }

  void cancel();
  MultiClickBase(const MultiClickBase &) = delete;
  MultiClickBase &operator=(const MultiClickBase &) = delete;

 protected:
  void on_state_(bool state);
  void schedule_cooldown_();
  void schedule_is_valid_(uint32_t min_length);
  void schedule_is_not_valid_(uint32_t max_length);
  void trigger_();

  BinarySensor *parent_;
  const MultiClickTriggerEvent *timing_;
  uint32_t invalid_cooldown_{1000};  // Must match DEFAULT_INVALID_COOLDOWN_MS in __init__.py
  uint8_t timing_count_;
  uint8_t at_index_{0};  // 0: not matching, otherwise the index of the next timing event
  bool last_state_{false};
  bool is_in_cooldown_{false};
  bool is_valid_{false};
};

/// Whether a long-press stage has fired during the current press. One per binary sensor,
/// shared by its on_long_press stages and on_short_click automations.
struct LongPressState {
  bool long_fired{false};
};

/// Press and release edges for on_long_press and on_short_click. A press only counts if it
/// began after setup, so a button already held at boot does nothing until it is pressed again.
class PressBase : public FiringComponent<> {
 public:
  PressBase(BinarySensor *parent, LongPressState *state) : parent_(parent), state_(state) {}

  void setup() override {
    this->pressed_ = this->parent_->get_state_default(false);
    this->parent_->add_on_state_callback([this](bool state) { this->on_state_(state); });
    // Invalidation only reaches the full-state callbacks
    this->parent_->add_full_state_callback([this](optional<bool> /*previous*/, optional<bool> current) {
      if (!current.has_value())
        this->on_invalidate_();
    });
  }

  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  PressBase(const PressBase &) = delete;
  PressBase &operator=(const PressBase &) = delete;

 protected:
  void on_state_(bool state);
  void on_invalidate_();
  virtual void on_press_() = 0;
  virtual void on_release_() = 0;
  /// The press ended without a release, as the state became unknown: nothing fires.
  virtual void on_cancel_() {}

  BinarySensor *parent_;
  LongPressState *state_;
  bool pressed_{false};   ///< The last state seen.
  bool tracking_{false};  ///< A press that began after setup is under way.
};

/// One on_long_press stage: fires once the press has lasted min_length, while it is still held.
class LongPressStage : public PressBase {
 public:
  LongPressStage(BinarySensor *parent, LongPressState *state, uint32_t min_length)
      : PressBase(parent, state), min_length_(min_length) {}

 protected:
  void on_press_() override;
  void on_release_() override;
  void on_cancel_() override;

  uint32_t min_length_;
};

/// on_short_click: fires on release of a press of at least min_length, but only if no
/// long-press stage fired during that press.
class ShortClick : public PressBase {
 public:
  ShortClick(BinarySensor *parent, LongPressState *state, uint32_t min_length)
      : PressBase(parent, state), min_length_(min_length) {}

 protected:
  void on_press_() override { this->start_time_ = millis(); }
  void on_release_() override;

  uint32_t min_length_;
  uint32_t start_time_{0};  ///< The millis() time when the press started.
};

}  // namespace esphome::binary_sensor
