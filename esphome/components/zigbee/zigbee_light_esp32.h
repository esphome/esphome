#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_ZIGBEE) && defined(USE_LIGHT_CALLER_ID)

#include "zigbee_entity_base_esp32.h"
#include "esphome/components/light/light_state.h"
#include "esp_zigbee.h"
#include "zigbee_esp32.h"
#include "zigbee_transition_samples.h"

namespace esphome::zigbee {

/// What the next attribute write is for.
enum class ZigbeeSyncState : uint8_t {
  ZIGBEE_SYNC_STATE_IDLE,
  /// A local change: stop the stack's fades and timed off first
  ZIGBEE_SYNC_STATE_LOCAL_CHANGE,
  /// An interval publish of a local transition: the reported values
  ZIGBEE_SYNC_STATE_WRITE_REPORTED,
  /// After a Zigbee call over values the light wrote: its target, with the values Zigbee sent
  ZIGBEE_SYNC_STATE_WRITE_BACK,
};

class ZigbeeLight final : public ZigbeeEntityBase, public ZigbeeAttributeInterface {
 public:
  ZigbeeLight(ZigbeeComponent *parent, uint8_t endpoint_id, light::LightState *light_state)
      : ZigbeeEntityBase(parent, endpoint_id), light_state_(light_state), next_call_(light_state->make_call()) {}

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
  /// Add the Options (execute if off) and RemainingTime attributes of the level or color cluster.
  void add_transition_attrs_(uint16_t cluster_id, uint16_t options_id, uint16_t remaining_time_id);
  /// Zigbee color temperature of the values: from the cold/warm white mix in that mode, else the stored one.
  uint16_t ct_from_values_(const light::LightColorValues &values);
  /// Write only ColorMode when the light's mode differs from it, after a change that came from Zigbee.
  void sync_color_mode_();
  void apply_level_(uint8_t level);
  void apply_x_(uint16_t x);
  void apply_y_(uint16_t y);
  void apply_ct_(uint16_t ct);
  void apply_color_();
#endif
  light::LightState *light_state_;
  light::LightCall next_call_;
  // When set_attr_internal() stopped a timed off or a fade; Zigbee writes soon after are held
  uint32_t hold_start_{0};
  // Zigbee events queued when a local change was last written; older ones carry values it overwrote
  uint32_t write_events_{0};
#ifdef USE_LIGHT_TRANSITION_PUBLISH_INTERVAL
  TransitionSamples samples_;
  // The first Zigbee event of the pending call
  uint32_t call_event_{0};
#ifdef USE_LIGHT_BRIGHTNESS
  // What the pending call's Zigbee values were, written back exactly
  uint16_t zigbee_ct_{0};
  uint8_t zigbee_level_{0};
#endif
#endif
  ZigbeeSyncState sync_state_{ZigbeeSyncState::ZIGBEE_SYNC_STATE_IDLE};
  bool call_pending_ : 1 {false};
  bool hold_active_ : 1 {false};
  bool hold_after_timer_ : 1 {false};
#if defined(USE_LIGHT_TRANSITION_PUBLISH_INTERVAL) && defined(USE_LIGHT_BRIGHTNESS)
  bool zigbee_level_set_ : 1 {false};
  bool zigbee_xy_set_ : 1 {false};
  bool zigbee_ct_set_ : 1 {false};
#endif
#ifdef USE_LIGHT_BRIGHTNESS
  // Clusters exposed by setup()
  bool has_level_ : 1 {false};
  bool has_xy_ : 1 {false};
  bool has_ct_ : 1 {false};
  uint16_t x_{0xFFFF};
  uint16_t y_{0xFFFF};
#endif
};

}  // namespace esphome::zigbee

#endif
