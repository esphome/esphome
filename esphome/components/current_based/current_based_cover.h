#pragma once

#include "esphome/components/cover/cover.h"
#include "esphome/components/cover/position_calibration.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include <cfloat>

namespace esphome::current_based {

class CurrentBasedCover final : public cover::Cover, public Component {
  SUB_SENSORS((open, "Open Sensor"), (close, "Close Sensor"))

 public:
  void setup() override;
  void loop() override;
  void dump_config() override;

  void set_stop_action(TriggerTarget<> target) { this->stop_action_ = target; }

  void set_open_action(TriggerTarget<> target) { this->open_action_ = target; }
  void set_open_moving_current_threshold(float open_moving_current_threshold) {
    this->open_moving_current_threshold_ = open_moving_current_threshold;
  }
  void set_open_obstacle_current_threshold(float open_obstacle_current_threshold) {
    this->open_obstacle_current_threshold_ = open_obstacle_current_threshold;
  }
  void set_open_duration(uint32_t open_duration) { this->open_duration_ = open_duration; }

  void set_close_action(TriggerTarget<> target) { this->close_action_ = target; }
  void set_close_moving_current_threshold(float close_moving_current_threshold) {
    this->close_moving_current_threshold_ = close_moving_current_threshold;
  }
  void set_close_obstacle_current_threshold(float close_obstacle_current_threshold) {
    this->close_obstacle_current_threshold_ = close_obstacle_current_threshold;
  }
  void set_close_duration(uint32_t close_duration) { this->close_duration_ = close_duration; }

  void set_max_duration(uint32_t max_duration) { this->max_duration_ = max_duration; }
  void set_obstacle_rollback(float obstacle_rollback) { this->obstacle_rollback_ = obstacle_rollback; }
#ifdef USE_COVER_POSITION_CALIBRATION
  void set_position_calibration(const cover::PositionCalibration::Point *points) {
    this->position_calibration_.set_points(points);
  }
#endif

  void set_malfunction_detection(bool malfunction_detection) { this->malfunction_detection_ = malfunction_detection; }
  void set_start_sensing_delay(uint32_t start_sensing_delay) { this->start_sensing_delay_ = start_sensing_delay; }

#ifdef USE_CURRENT_BASED_MALFUNCTION_TRIGGER
  void set_on_malfunction(void (*callback)()) { this->on_malfunction_ = callback; }
#endif

  cover::CoverTraits get_traits() override;

 protected:
  void control(const cover::CoverCall &call) override;
  void stop_prev_action_();

  bool is_at_target_() const;
  bool is_opening_() const;
  bool is_opening_blocked_() const;
  bool is_closing_() const;
  bool is_closing_blocked_() const;
  bool is_initial_delay_finished_() const;

  void direction_idle_(float new_position = FLT_MAX);
  void start_direction_(cover::CoverOperation dir);

  void recompute_position_();
  void notify_malfunction_() {
#ifdef USE_CURRENT_BASED_MALFUNCTION_TRIGGER
    if (this->on_malfunction_ != nullptr)
      this->on_malfunction_();
#endif
  }

  TriggerTarget<> stop_action_;

  TriggerTarget<> open_action_;
  float open_moving_current_threshold_{0.0f};
  float open_obstacle_current_threshold_{FLT_MAX};
  uint32_t open_duration_{0};

  TriggerTarget<> close_action_;
  float close_moving_current_threshold_{0.0f};
  float close_obstacle_current_threshold_{FLT_MAX};
  uint32_t close_duration_{0};

  uint32_t max_duration_{UINT32_MAX};
  uint32_t start_sensing_delay_{0};
  float obstacle_rollback_{0.0f};

  TriggerTarget<> prev_command_action_;
#ifdef USE_CURRENT_BASED_MALFUNCTION_TRIGGER
  void (*on_malfunction_)(){nullptr};
#endif
  uint32_t last_recompute_time_{0};
  uint32_t start_dir_time_{0};
  uint32_t last_publish_time_{0};
  float target_position_{0};
  [[no_unique_address]] cover::PositionCalibration position_calibration_;

  cover::CoverOperation last_operation_{cover::COVER_OPERATION_OPENING};
  bool malfunction_detection_{true};
};

}  // namespace esphome::current_based
