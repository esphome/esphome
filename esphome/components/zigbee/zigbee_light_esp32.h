#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_ZIGBEE) && defined(USE_LIGHT_CALLER_ID)

#include <atomic>

#include "zigbee_entity_base_esp32.h"
#include "esphome/components/light/light_state.h"
#include "esp_zigbee.h"
#include "zigbee_esp32.h"
#include "zigbee_transition_samples.h"

namespace esphome::zigbee {

/// What the next attribute write is for.
enum class ZigbeeSyncState : uint8_t {
  /// The reported values, such as the light's own progress
  ZIGBEE_SYNC_STATE_REPORTED,
  /// A local change: stop the stack's fades and timed off first
  ZIGBEE_SYNC_STATE_LOCAL_CHANGE,
  /// After a Zigbee call over values the light wrote: its target, with the values Zigbee sent
  ZIGBEE_SYNC_STATE_WRITE_BACK,
};

class ZigbeeLight final : public ZigbeeEntityBase, public ZigbeeAttributeInterface {
 public:
  ZigbeeLight(ZigbeeComponent *parent, uint8_t endpoint_id, light::LightState *light_state)
      : ZigbeeEntityBase(parent, endpoint_id), light_state_(light_state) {}

  void setup() override;
  void loop() override;
  /// Dispatch a Zigbee write by attribute id and type, which are unique among the light's attributes.
  void on_value(ezb_zcl_attribute_t attribute) override;
#ifdef USE_LIGHT_BRIGHTNESS
  /// handle color_mode_change message. Called from zigbee task
  void handle_mode_change(ezb_zcl_color_control_color_mode_change_message_t *message);
#endif

  // After light setup (traits), before zigbee (WIFI)
  float get_setup_priority() const override { return setup_priority::AFTER_BLUETOOTH; }

 protected:
  /// Called on every publish of the light's state.
  void on_remote_values_();
  // Zigbee writes this soon after the light stopped a timed off are taken as late events of its own off or on; they
  // come more than once and up to tens of ms later, and each gets the light's state written again
  static constexpr uint32_t TIMER_STOP_HOLD_MS = 400;
  // The same after stopping a fade, for steps queued before the stop, which arrive within a loop pass or two. Short and
  // not restarted by a fade the hub starts during it, so a stream of hub commands (a dragged slider) is not overwritten
  static constexpr uint32_t FADE_STOP_HOLD_MS = 100;
  void schedule_call_();
  void clear_zigbee_values_();
  void make_call_();
  void set_attr_internal() override;
  void report_internal(bool has_lock) override;
  // A hub move publishes 10 to 15 times a second, and reporting every step crowds the hub's commands off the network
  static constexpr uint32_t FORCED_REPORT_INTERVAL_MS = 500;
  /// Forced report, at most one per FORCED_REPORT_INTERVAL_MS; a held one reports the latest values when it ends.
  void send_forced_report_(bool has_lock);
  /// True shortly after a timed off or a fade was stopped; the light's state is then written again over the value.
  bool held_();
  template<typename T> bool read_attr_(uint16_t cluster_id, uint16_t attr_id, T &value) const {
    return ZigbeeComponent::read_attr(this->endpoint_id_, cluster_id, attr_id, value);
  }
  template<typename T> void write_attr_(uint16_t cluster_id, uint16_t attr_id, T value) const {
    ZigbeeComponent::write_attr(this->endpoint_id_, cluster_id, attr_id, value);
  }
  /// Stop the stack's timed off, fades and moves before a local change is written; needs the Zigbee lock. False when
  /// a timed off was stopped: its off or on goes first, and the change is written in a later pass.
  bool stop_stack_changes_();
  void start_hold_(bool after_timer);
  bool holding_(uint32_t now) const {
    return this->hold_active_ &&
           now - this->hold_start_ < (this->hold_after_timer_ ? TIMER_STOP_HOLD_MS : FADE_STOP_HOLD_MS);
  }
  void apply_on_off_(bool on);
#ifdef USE_LIGHT_BRIGHTNESS
  // CurrentLevel has no value 0xFF, so it stands for no level from Zigbee
  static constexpr uint8_t LEVEL_UNSET = 0xFF;
  /// Add the brightness, color and color temperature Zigbee sent to the call.
  void add_zigbee_color_(light::LightCall &call);
  /// Add the Options (execute if off) and RemainingTime attributes of the level or color cluster.
  void add_transition_attrs_(uint16_t cluster_id, uint16_t options_id, uint16_t remaining_time_id);
  /// Zigbee color temperature of the values: from the cold/warm white mix in that mode, else the stored one.
  uint16_t ct_from_values_(const light::LightColorValues &values);
  /// Write only ColorMode when the light's mode differs from it, after a change that came from Zigbee.
  void sync_color_mode_();
  /// Write ColorMode and EnhancedColorMode; needs the Zigbee lock.
  void write_color_mode_(uint8_t mode);
#endif
  light::LightState *light_state_;
  // When set_attr_internal() stopped a timed off or a fade; Zigbee writes soon after are held
  uint32_t hold_start_{0};
  // Zigbee events queued when a local change was last written; older ones carry values it overwrote and are dropped
  uint32_t drop_before_{0};
  RateLimiter<FORCED_REPORT_INTERVAL_MS> forced_report_limit_;
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  TransitionSamples samples_;
  // The first Zigbee event of the pending call
  uint32_t call_event_{0};
#endif
#ifdef USE_LIGHT_BRIGHTNESS
  // The last X/Y from Zigbee or written
  uint16_t x_{0xFFFF};
  uint16_t y_{0xFFFF};
  // The pending call's values from Zigbee, also written back exactly; 0 and LEVEL_UNSET are none
  uint16_t zigbee_ct_{0};
  uint8_t zigbee_level_{LEVEL_UNSET};
  // The color mode the stack is in, also set from the Zigbee task when a command changes it
  std::atomic<uint8_t> stack_color_mode_{0};
#endif
  ZigbeeSyncState sync_state_{ZigbeeSyncState::ZIGBEE_SYNC_STATE_REPORTED};
  bool call_pending_ : 1 {false};
  bool hold_active_ : 1 {false};
  bool hold_after_timer_ : 1 {false};
  bool forced_report_due_ : 1 {false};
  // The pending call's on/off from Zigbee
  bool zigbee_on_set_ : 1 {false};
  bool zigbee_on_ : 1 {false};
#ifdef USE_LIGHT_BRIGHTNESS
  bool zigbee_xy_set_ : 1 {false};
  // Clusters exposed by setup()
  bool has_level_ : 1 {false};
  bool has_xy_ : 1 {false};
  bool has_ct_ : 1 {false};
#endif
};

}  // namespace esphome::zigbee

#endif
