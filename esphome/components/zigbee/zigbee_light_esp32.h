#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_ZIGBEE) && defined(USE_LIGHT)

#include "zigbee_entity_base_esp32.h"
#include "esphome/components/light/light_state.h"
#include "esp_zigbee.h"
#include "zigbee_esp32.h"

namespace esphome::zigbee {

enum ZigbeeSyncT {
  ZIGBEE_SYNC,
  ZIGBEE_BLOCK,
  ZIGBEE_SET_VALUE,
  ZIGBEE_SET_VALUE_NO_STOP,
};

class ZigbeeLight final : public ZigbeeEntityBase,
                          public ZigbeeAttributeInterface,
                          public light::LightRemoteValuesListener {
 public:
  ZigbeeLight(ZigbeeComponent *parent, uint8_t endpoint_id, light::LightState *light_state)
      : ZigbeeEntityBase(parent, endpoint_id), light_state_(light_state) {}

  void setup() override;
  void loop() override;
  /// Dispatch a Zigbee write by attribute id and type, which are unique among the light's attributes.
  void on_value(ezb_zcl_attribute_t attribute) override;
  void on_light_remote_values_update() override;
#ifdef USE_LIGHT_BRIGHTNESS
  /// handle color_mode_change message. Called from zigbee task
  void handle_mode_change(ezb_zcl_color_control_color_mode_change_message_t *message);
#endif

  // After light setup (traits), before zigbee (WIFI)
  float get_setup_priority() const override { return setup_priority::AFTER_BLUETOOTH; }

 protected:
  // Zigbee writes this soon after the light stopped a timed off are taken as late events of its own off or on; they
  // come more than once and up to tens of ms later, and each gets the light's state written again
  static constexpr uint32_t TIMER_STOP_HOLD_MS = 400;
  // The same after stopping a fade, for steps queued before the stop, which arrive within a loop pass or two. Short and
  // not restarted by a fade the hub starts during it, so a stream of hub commands (a dragged slider) is not overwritten
  static constexpr uint32_t FADE_STOP_HOLD_MS = 100;
  // A Zigbee value this recent may be a fade step, whose last one can still come after a local change
  static constexpr uint32_t FADE_STEP_MS = 150;
  static constexpr uint32_t OLD_TRANSITION_MIN_DIFF_MS = 100;
  void schedule_call_();
  void make_call_();
  void set_attr_internal() override;
  void report_internal(bool has_lock) override;
  /// True while a local change is written or shortly after a timed off or a fade was stopped; the pending write then
  /// overwrites the Zigbee value.
  bool blocked_();
#ifdef USE_LIGHT_BRIGHTNESS
  /// blocked_() for a level, color or color temperature value, which marks when one was last applied
  bool step_blocked_();
#endif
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
  light::LightCall next_call_ = light::LightCall(nullptr);
  // When set_attr_internal() stopped a timed off or a fade; Zigbee writes soon after count as blocked
  uint32_t hold_start_{0};
#ifdef USE_LIGHT_BRIGHTNESS
  // When Zigbee last wrote a level, color or color temperature
  uint32_t zigbee_value_ms_{0};
#endif
#ifdef USE_LIGHT_BRIGHTNESS
  uint16_t x_{0xFFFF};
  uint16_t y_{0xFFFF};
#endif
  bool call_pending_{false};
  ZigbeeSyncT sync_zigbee_{ZIGBEE_SYNC};
  bool hold_active_ : 1 {false};
  bool hold_after_timer_ : 1 {false};
#ifdef USE_LIGHT_BRIGHTNESS
  // Clusters exposed by setup()
  bool has_level_ : 1 {false};
  bool has_xy_ : 1 {false};
  bool has_ct_ : 1 {false};
#endif
};

}  // namespace esphome::zigbee

#endif
