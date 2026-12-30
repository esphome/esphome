#pragma once

#include "esphome/core/component.h"
#include "esphome/core/automation.h"
#include "esphome/components/cover/cover.h"
#include "esphome/components/cover/position_calibration.h"

namespace esphome::time_based {

class TimeBasedCover final : public cover::Cover, public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_open_action(TriggerTarget<> target) { this->open_action_ = target; }
  void set_close_action(TriggerTarget<> target) { this->close_action_ = target; }
  void set_stop_action(TriggerTarget<> target) { this->stop_action_ = target; }
  void set_open_duration(uint32_t open_duration) { this->open_duration_ = open_duration; }
  void set_close_duration(uint32_t close_duration) { this->close_duration_ = close_duration; }
  cover::CoverTraits get_traits() override;
  void set_has_built_in_endstop(bool value) { this->has_built_in_endstop_ = value; }
  void set_manual_control(bool value) { this->manual_control_ = value; }
  void set_assumed_state(bool value) { this->assumed_state_ = value; }
#ifdef USE_COVER_POSITION_CALIBRATION
  void set_position_calibration(const cover::PositionCalibration::Point *points) {
    this->position_calibration_.set_points(points);
  }
#endif
  cover::CoverOperation get_last_operation() const { return this->last_operation_; }

 protected:
  void control(const cover::CoverCall &call) override;
  void stop_prev_action_();
  bool is_at_target_() const;

  void start_direction_(cover::CoverOperation dir);

  void recompute_position_();

  TriggerTarget<> open_action_;
  uint32_t open_duration_;
  TriggerTarget<> close_action_;
  uint32_t close_duration_;
  TriggerTarget<> stop_action_;

  TriggerTarget<> prev_command_action_;
  uint32_t last_recompute_time_{0};
  uint32_t start_dir_time_{0};
  uint32_t last_publish_time_{0};
  float target_position_{0};
  [[no_unique_address]] cover::PositionCalibration position_calibration_;
  bool has_built_in_endstop_{false};
  bool manual_control_{false};
  bool assumed_state_{false};
  cover::CoverOperation last_operation_{cover::COVER_OPERATION_OPENING};
};

}  // namespace esphome::time_based
