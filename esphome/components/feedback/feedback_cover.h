#pragma once

#include "esphome/core/component.h"
#include "esphome/core/automation.h"

#ifdef USE_BINARY_SENSOR
#include "esphome/components/binary_sensor/binary_sensor.h"
#endif
#include "esphome/components/cover/cover.h"

namespace esphome::feedback {

class FeedbackCover final : public cover::Cover, public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_open_action(TriggerTarget<> target) { this->open_action_ = target; }
  void set_close_action(TriggerTarget<> target) { this->close_action_ = target; }
  void set_stop_action(TriggerTarget<> target) { this->stop_action_ = target; }

  // The on_* methods are called from the binary sensors' listener blocks
#ifdef USE_FEEDBACK_COVER_ENDSTOP
  void set_open_endstop(binary_sensor::BinarySensor *open_endstop) { this->open_endstop_ = open_endstop; }
  void set_close_endstop(binary_sensor::BinarySensor *close_endstop) { this->close_endstop_ = close_endstop; }
  void on_open_endstop(bool state) {
    if (state)
      this->endstop_reached_(true);
  }
  void on_close_endstop(bool state) {
    if (state)
      this->endstop_reached_(false);
  }
#endif
#ifdef USE_FEEDBACK_COVER_MOVEMENT
  void set_open_sensor(binary_sensor::BinarySensor *open_feedback) { this->open_feedback_ = open_feedback; }
  void set_close_sensor(binary_sensor::BinarySensor *close_feedback) { this->close_feedback_ = close_feedback; }
  void on_open_feedback(bool state) { this->on_feedback_(true, state); }
  void on_close_feedback(bool state) { this->on_feedback_(false, state); }
  void set_infer_endstop(bool infer_endstop) { this->infer_endstop_ = infer_endstop; }
#endif
#ifdef USE_FEEDBACK_COVER_OBSTACLE
  void set_open_obstacle_sensor(binary_sensor::BinarySensor *open_obstacle) { this->open_obstacle_ = open_obstacle; }
  void set_close_obstacle_sensor(binary_sensor::BinarySensor *close_obstacle) {
    this->close_obstacle_ = close_obstacle;
  }
  void on_open_obstacle(bool state) { this->on_obstacle_(true, state); }
  void on_close_obstacle(bool state) { this->on_obstacle_(false, state); }
  void set_obstacle_rollback(float obstacle_rollback) { this->obstacle_rollback_ = obstacle_rollback; }
#endif
  void set_open_duration(uint32_t duration) { this->open_duration_ = duration; }
  void set_close_duration(uint32_t duration) { this->close_duration_ = duration; }
  void set_has_built_in_endstop(bool value) { this->has_built_in_endstop_ = value; }
  void set_assumed_state(bool value) { this->assumed_state_ = value; }
  void set_max_duration(uint32_t max_duration) { this->max_duration_ = max_duration; }
#ifdef USE_FEEDBACK_COVER_OVERSHOOT
  void set_overshoot_duration(uint32_t overshoot_duration) { this->overshoot_duration_ = overshoot_duration; }
#endif
  void set_update_interval(uint32_t interval) { this->update_interval_ = interval; }
  void set_direction_change_waittime(uint32_t waittime) { this->direction_change_waittime_ = waittime; }
  void set_acceleration_wait_time(uint32_t waittime) { this->acceleration_wait_time_ = waittime; }

  cover::CoverTraits get_traits() override;

 protected:
  void control(const cover::CoverCall &call) override;
  void stop_prev_action_();
  bool is_at_target_() const;
  void start_direction_(cover::CoverOperation dir, bool skip_wait = false);
  void update_operation_(cover::CoverOperation dir);
  void endstop_reached_(bool open_endstop);
  void recompute_position_();
  void set_current_operation_(cover::CoverOperation operation, bool is_triggered);
#ifdef USE_FEEDBACK_COVER_MOVEMENT
  void on_feedback_(bool open, bool state);
#endif
#ifdef USE_FEEDBACK_COVER_OBSTACLE
  void on_obstacle_(bool open, bool state);
#endif

  bool has_endstop_(bool open) const {
#ifdef USE_FEEDBACK_COVER_ENDSTOP
    if ((open ? this->open_endstop_ : this->close_endstop_) != nullptr)
      return true;
#endif
#ifdef USE_FEEDBACK_COVER_MOVEMENT
    return this->infer_endstop_;
#else
    return false;
#endif
  }
  bool has_movement_sensors_() const {
#ifdef USE_FEEDBACK_COVER_MOVEMENT
    return this->open_feedback_ != nullptr && this->close_feedback_ != nullptr;
#else
    return false;
#endif
  }
  bool is_awaiting_movement_() const {
#ifdef USE_FEEDBACK_COVER_MOVEMENT
    return this->awaiting_movement_;
#else
    return false;
#endif
  }

#ifdef USE_FEEDBACK_COVER_ENDSTOP
  binary_sensor::BinarySensor *open_endstop_{nullptr};
  binary_sensor::BinarySensor *close_endstop_{nullptr};
#endif
#ifdef USE_FEEDBACK_COVER_MOVEMENT
  binary_sensor::BinarySensor *open_feedback_{nullptr};
  binary_sensor::BinarySensor *close_feedback_{nullptr};
#endif
#ifdef USE_FEEDBACK_COVER_OBSTACLE
  binary_sensor::BinarySensor *open_obstacle_{nullptr};
  binary_sensor::BinarySensor *close_obstacle_{nullptr};
#endif
  TriggerTarget<> open_action_;
  TriggerTarget<> close_action_;
  TriggerTarget<> stop_action_;

  uint32_t open_duration_{0};
  uint32_t close_duration_{0};
  uint32_t max_duration_{UINT32_MAX};
#ifdef USE_FEEDBACK_COVER_OVERSHOOT
  uint32_t overshoot_duration_{0};
#endif
  uint32_t direction_change_waittime_{UINT32_MAX};
  uint32_t acceleration_wait_time_{0};
  bool has_built_in_endstop_{false};
  bool assumed_state_{false};
#ifdef USE_FEEDBACK_COVER_MOVEMENT
  bool infer_endstop_{false};
  bool awaiting_movement_{false};
#endif

  cover::CoverOperation last_operation_{cover::COVER_OPERATION_OPENING};
  cover::CoverOperation current_trigger_operation_{cover::COVER_OPERATION_IDLE};
  TriggerTarget<> prev_command_action_;
  uint32_t last_recompute_time_{0};
  uint32_t start_dir_time_{0};
  uint32_t last_publish_time_{0};
#ifdef USE_FEEDBACK_COVER_OVERSHOOT
  uint32_t start_overshoot_time_{0};
#endif
  float target_position_{0};
#ifdef USE_FEEDBACK_COVER_OBSTACLE
  float obstacle_rollback_{0};
#endif
  uint32_t update_interval_{1000};
};

}  // namespace esphome::feedback
