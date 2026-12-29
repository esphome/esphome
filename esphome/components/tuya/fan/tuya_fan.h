#pragma once

#include "esphome/core/component.h"
#include "esphome/components/tuya/tuya.h"
#include "esphome/components/fan/fan.h"

namespace esphome::tuya {

class TuyaFan final : public Component, public fan::Fan {
 public:
  TuyaFan(Tuya *parent, int speed_count) : parent_(parent), speed_count_(speed_count) {}
  void setup() override;
  void dump_config() override;
  void set_speed_id(uint8_t speed_id) { this->speed_id_ = speed_id; }
  void set_switch_id(uint8_t switch_id) { this->switch_id_ = switch_id; }
  void set_oscillation_id(uint8_t oscillation_id) { this->oscillation_id_ = oscillation_id; }
  void set_direction_id(uint8_t direction_id) { this->direction_id_ = direction_id; }
  void set_optimistic(bool optimistic) { this->optimistic_ = optimistic; }

  fan::FanTraits get_traits() override;

 protected:
  void set_boolean_(uint8_t datapoint_id, bool value);
  void set_enum_(uint8_t datapoint_id, uint8_t value);
  void set_integer_(uint8_t datapoint_id, uint32_t value);
  void set_string_(uint8_t datapoint_id, const char *value);

  void control(const fan::FanCall &call) override;

  Tuya *parent_;
  optional<uint8_t> speed_id_{};
  optional<uint8_t> switch_id_{};
  optional<uint8_t> oscillation_id_{};
  optional<uint8_t> direction_id_{};
    // Values of a call that turned the fan off, held back until a call turns it on
  optional<bool> held_oscillating_;
  optional<fan::FanDirection> held_direction_;
  optional<int> held_speed_;
  int speed_count_{};
  TuyaDatapointType speed_type_{};
  TuyaDatapointType oscillation_type_{};
  bool optimistic_{false};
};

}  // namespace esphome::tuya
