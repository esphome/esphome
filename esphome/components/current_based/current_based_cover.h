#pragma once

#include "esphome/components/cover/cover.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include <cfloat>

namespace esphome::current_based {

namespace testing {
class CoverClockAccess;
}  // namespace testing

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

#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
  // Called after both durations are set
  void set_open_end_margin(uint32_t margin, uint8_t max_early_stops) {
    this->open_end_ = cover::COVER_OPEN / (cover::COVER_OPEN - this->part_below_end_(margin));
    // The first run is a reference run
    this->max_early_stops_ = this->early_stops_ = max_early_stops;
  }
#endif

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

  void set_malfunction_detection(bool malfunction_detection) { this->malfunction_detection_ = malfunction_detection; }
  void set_start_sensing_delay(uint32_t start_sensing_delay) { this->start_sensing_delay_ = start_sensing_delay; }
  void set_direction_change_wait_time(uint32_t wait_time) { this->direction_change_wait_time_ = wait_time; }

#ifdef USE_CURRENT_BASED_MALFUNCTION_TRIGGER
  void set_on_malfunction(void (*callback)()) { this->on_malfunction_ = callback; }
#endif

  cover::CoverTraits get_traits() override;

 protected:
  friend class testing::CoverClockAccess;

  // A movement that waits for its start: a rollback or a change of direction
  static constexpr uint32_t START_TIMEOUT_ID = 0;
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
  static constexpr uint32_t EARLY_STOP_TIMEOUT_ID = 1;
#endif

  /// Marks the commands that come from an action or a state callback of this cover, which may send its position back
  class CallbackGuard {
   public:
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
    explicit CallbackGuard(CurrentBasedCover &cover) : cover_(cover), outer_(cover.in_callback_) {
      cover.in_callback_ = true;
    }
    ~CallbackGuard() { this->cover_.in_callback_ = this->outer_; }

   protected:
    CurrentBasedCover &cover_;
    bool outer_;
#else
    explicit CallbackGuard(CurrentBasedCover & /*cover*/) {}
#endif
  };

  void control(const cover::CoverCall &call) override;
  void stop_prev_action_();

  bool is_at_position_(float pos) const;
  bool is_at_target_() const;
  bool is_opening_() const;
  bool is_opening_blocked_() const;
  bool is_closing_() const;
  bool is_closing_blocked_() const;
  bool is_initial_delay_finished_() const;

  void publish_(bool save = true);
  void direction_idle_(float new_position = FLT_MAX);
  void schedule_rollback_();
  void start_direction_(cover::CoverOperation dir);
  /// Stops at an end position, an obstacle, a malfunction or without a reading; returns whether it did
  bool stop_by_current_();
  /// Stops after max_duration; returns whether it did
  bool stop_by_max_duration_();

  void recompute_position_();
  /// Whether the cover is opening and stops before the open end, not at the end switch
  bool stops_early_() const {
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
    return this->current_operation == cover::COVER_OPERATION_OPENING && this->target_position_ == cover::COVER_OPEN &&
           this->early_stops_ < this->max_early_stops_;
#else
    return false;
#endif
  }
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
  void schedule_early_stop_();
  void early_stop_();
  /// A roller shutter opens slower than it closes because the motor lifts its weight, which is small near the open end.
  /// So both directions are taken as equally fast there, and opening as slower the further the cover is closed. A drive
  /// that is slower there too stops a little lower after each short run, not at the end switch.
  bool opens_slower_below_() const {
    return this->close_duration_ != 0 && this->open_duration_ > this->close_duration_;
  }
  /// Time in ms that opening takes from this position to the open end
  float time_to_end_(float way) const;
  /// The inverse: the part of the whole way that is left when the open end is this many ms away
  float part_below_end_(float time) const;
#endif
  void notify_malfunction_() {
#ifdef USE_CURRENT_BASED_MALFUNCTION_TRIGGER
    if (this->on_malfunction_ != nullptr) {
      CallbackGuard guard(*this);
      this->on_malfunction_();
    }
#endif
  }

  TriggerTarget<> stop_action_;

  TriggerTarget<> open_action_;
  float open_moving_current_threshold_{0.0f};
  float open_obstacle_current_threshold_{FLT_MAX};
  uint32_t open_duration_{0};
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
  // The open end in units of the position, where COVER_OPEN is the early stop
  float open_end_{cover::COVER_OPEN};
  float past_open_{0.0f};       // way past the early stop, in units of the position; only above 0 at COVER_OPEN
  uint8_t max_early_stops_{0};  // between two runs to the open end
  uint8_t early_stops_{0};      // since the last such run; at the maximum, the next opening is one
  bool opened_{false};          // the last movement was an opening that was not stopped before its end
  bool in_callback_{false};     // see CallbackGuard
#endif

  TriggerTarget<> close_action_;
  float close_moving_current_threshold_{0.0f};
  float close_obstacle_current_threshold_{FLT_MAX};
  uint32_t close_duration_{0};

  uint32_t max_duration_{UINT32_MAX};
  uint32_t start_sensing_delay_{0};
  uint32_t direction_change_wait_time_{0};  // standstill between a movement and one in the other direction
  float obstacle_rollback_{0.0f};

  TriggerTarget<> prev_command_action_;
#ifdef USE_CURRENT_BASED_MALFUNCTION_TRIGGER
  void (*on_malfunction_)(){nullptr};
#endif
  uint32_t last_recompute_time_{0};
  uint32_t start_dir_time_{0};  // start of the movement or of the standstill
  uint32_t last_publish_time_{0};
  float target_position_{0};

  cover::CoverOperation last_operation_{cover::COVER_OPERATION_OPENING};
  bool malfunction_detection_ : 1 {true};
  bool rollback_done_ : 1 {false};
  bool stop_running_ : 1 {false};  // inside the stop action
  uint8_t command_count_{0};       // tells whether the stop action has sent a command
};

}  // namespace esphome::current_based
