#pragma once

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/valve/valve.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "current_based_actuator.h"

namespace esphome::current_based {

class CurrentBasedValve final : public valve::Valve, public Component {
  SUB_SENSORS((open, "Open Sensor"), (close, "Close Sensor"))

 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  /// After the GPIO, output and template switches, so that the relays can be switched off while a later component holds
  /// up the setup.
  float get_setup_priority() const override { return setup_priority::HARDWARE - 3.0f; }

  valve::ValveTraits get_traits() override;

  void set_open_action(TriggerTarget<> target) { this->open_action_ = target; }
  void set_close_action(TriggerTarget<> target) { this->close_action_ = target; }
  void set_stop_action(TriggerTarget<> target) { this->stop_action_ = target; }
#ifdef USE_CURRENT_BASED_MALFUNCTION_TRIGGER
  void set_on_malfunction(void (*callback)()) { this->on_malfunction_ = callback; }
#endif

  void set_open_duration(uint32_t ms) { this->actuator_.config.open_duration = ms; }
  void set_close_duration(uint32_t ms) { this->actuator_.config.close_duration = ms; }
  void set_open_moving_current_threshold(float a) { this->actuator_.config.open_moving_current_threshold = a; }
  void set_open_obstacle_current_threshold(float a) { this->actuator_.config.open_obstacle_current_threshold = a; }
  void set_close_moving_current_threshold(float a) { this->actuator_.config.close_moving_current_threshold = a; }
  void set_close_obstacle_current_threshold(float a) { this->actuator_.config.close_obstacle_current_threshold = a; }
  void set_max_duration(uint32_t ms) { this->actuator_.config.max_duration = ms; }
  void set_start_sensing_delay(uint32_t ms) { this->actuator_.config.start_sensing_delay = ms; }
  void set_obstacle_rollback(float fraction) { this->actuator_.config.obstacle_rollback = fraction; }
  void set_malfunction_detection(bool on) { this->actuator_.config.malfunction_detection = on; }
  void set_sensor_timeout(uint32_t ms) { this->actuator_.config.sensor_timeout = ms; }
  void set_direction_change_wait_time(uint32_t ms) { this->actuator_.config.direction_change_wait_time = ms; }

 protected:
  friend class testing::ValveClockAccess;

  /// A run that waits for its start: a rollback or a change of direction.
  static constexpr uint32_t START_TIMEOUT_ID = 0;

  void control(const valve::ValveCall &call) override;
  /// Take over the saved position, once: before the first command, which may come before setup().
  void restore_position_();
  /// Called for each new reading of either sensor.
  void on_reading_();
  void step_actuator_(bool stop_at_target);
  /// Fire triggers, log, publish and switch the loop on or off as the step requires.
  void apply_(const Step &step);
  /// `if_idle`: leave the action alone if it still runs.
  void fire_(Motion motion, bool if_idle = false);
  void sync_state_();
  void log_event_(const Step &step);

  CurrentBasedActuator actuator_;
  TriggerTarget<> open_action_;
  TriggerTarget<> close_action_;
  TriggerTarget<> stop_action_;
  TriggerTarget<> prev_command_action_;
#ifdef USE_CURRENT_BASED_MALFUNCTION_TRIGGER
  void (*on_malfunction_)(){nullptr};
#endif
  uint32_t open_reading_time_{0};
  uint32_t close_reading_time_{0};
  uint32_t setup_stop_time_{0};  ///< Last stop action while another component held up the setup.
  HighFrequencyLoopRequester high_freq_;
  uint8_t fire_count_{0};     ///< Counts fired actions, to notice one fired from within another.
  bool started_{false};       ///< All components are set up and the stop action has run once.
  bool relays_known_{false};  ///< An action has switched the relays since then.
  bool stop_running_{false};  ///< Inside the stop action.
  bool restored_{false};
};

}  // namespace esphome::current_based
