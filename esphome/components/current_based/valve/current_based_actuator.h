#pragma once

#include <cfloat>
#include <cstdint>

namespace esphome::current_based {

namespace testing {
class ValveClockAccess;
}  // namespace testing

/// Direction the motor is driven in.
enum class Motion : uint8_t { MOTION_STOP, MOTION_OPEN, MOTION_CLOSE };

/// Why a call stopped the motor (or NONE if it did not stop it).
enum class Event : uint8_t {
  EVENT_NONE,
  EVENT_OPEN_REACHED,      ///< Current fell below the moving threshold while opening.
  EVENT_CLOSED_REACHED,    ///< Current fell below the moving threshold while closing.
  EVENT_TARGET_REACHED,    ///< The estimated position reached an intermediate target.
  EVENT_BLOCKED,           ///< Current rose above the obstacle threshold.
  EVENT_MALFUNCTION,       ///< Current flows in the circuit of the other direction.
  EVENT_MAX_DURATION,      ///< The run took longer than max_duration.
  EVENT_END_NOT_DETECTED,  ///< Like MAX_DURATION, towards an end position the run time says is reached; taken as
                           ///< reached.
  EVENT_NO_READING,        ///< The active current sensor reads NaN, or gave no reading for sensor_timeout or in the
                           ///< whole run.
};

/// A current reading and the time it was taken (millis()).
struct Reading {
  float value;
  uint32_t time;
};

/// How the entity state has to be published after a call.
enum class Publish : uint8_t { PUBLISH_NONE, PUBLISH_PROGRESS, PUBLISH_STATE };

/// Result of one call into CurrentBasedActuator.
struct Step {
  Motion from;  ///< Motion before the call; compare with motion() to see a change.
  Event event{Event::EVENT_NONE};
  Publish publish{Publish::PUBLISH_NONE};
  uint32_t run_ms{0};  ///< Length of the run that this call ended, if it ended one.
};

/** Position by run time and end positions by motor current, for an open/close motor.
 *
 * Holds no ESPHome entity, trigger or sensor: the platform passes in the time and the current readings, then acts on
 * the returned Step (fire triggers, log, publish). The behavior follows the current_based cover.
 */
class CurrentBasedActuator final {
 public:
  void set_open_duration(uint32_t ms) { this->open_duration_ = ms; }
  void set_close_duration(uint32_t ms) { this->close_duration_ = ms; }
  void set_open_moving_current_threshold(float a) { this->open_moving_ = a; }
  void set_open_obstacle_current_threshold(float a) { this->open_obstacle_ = a; }
  void set_close_moving_current_threshold(float a) { this->close_moving_ = a; }
  void set_close_obstacle_current_threshold(float a) { this->close_obstacle_ = a; }
  void set_max_duration(uint32_t ms) { this->max_duration_ = ms; }
  void set_start_sensing_delay(uint32_t ms) { this->start_sensing_delay_ = ms; }
  void set_obstacle_rollback(float fraction) { this->obstacle_rollback_ = fraction; }
  void set_malfunction_detection(bool on) { this->malfunction_detection_ = on; }
  void set_sensor_timeout(uint32_t ms) { this->sensor_timeout_ = ms; }
  void set_direction_change_wait_time(uint32_t ms) { this->direction_change_wait_time_ = ms; }

  uint32_t get_open_duration() const { return this->open_duration_; }
  uint32_t get_close_duration() const { return this->close_duration_; }
  float get_open_moving_current_threshold() const { return this->open_moving_; }
  float get_open_obstacle_current_threshold() const { return this->open_obstacle_; }
  float get_close_moving_current_threshold() const { return this->close_moving_; }
  float get_close_obstacle_current_threshold() const { return this->close_obstacle_; }
  uint32_t get_max_duration() const { return this->max_duration_; }
  uint32_t get_start_sensing_delay() const { return this->start_sensing_delay_; }
  float get_obstacle_rollback() const { return this->obstacle_rollback_; }
  bool get_malfunction_detection() const { return this->malfunction_detection_; }
  uint32_t get_sensor_timeout() const { return this->sensor_timeout_; }
  uint32_t get_direction_change_wait_time() const { return this->direction_change_wait_time_; }

  /// Set the position without moving, e.g. the restored one. 0 = closed, 1 = open. An end position set this way
  /// counts as not confirmed, so the next command to it drives into the end switch.
  void set_position(float position);
  float position() const { return this->position_; }
  Motion motion() const { return this->motion_; }
  float target() const { return this->target_; }

  Step stop(uint32_t now);
  Step toggle(uint32_t now);
  /// `target` must not be NaN; the valve rejects it before the call.
  Step move_to(uint32_t now, float target);

  /// The motor never reverses at once. A run in the other direction than the last one, also the rollback after an
  /// obstacle, first waits until the motor has stood still for direction_change_wait_time. Any command replaces it.
  bool is_waiting() const { return this->waiting_ != Motion::MOTION_STOP; }
  /// Whether the waiting run, or the last run if none waits, moves back from an obstacle.
  bool is_rollback() const { return this->rolled_back_; }
  /// Time left until the waiting run may start.
  uint32_t wait_left(uint32_t now) const;
  /// Start the waiting run, if there still is one.
  Step start_waiting(uint32_t now);

  /// Tell when the action of the last start or stop has finished. An action may block (sending by radio), and the
  /// motor starts or stops only at its end. `now` may be later than the time passed to the next calls.
  void action_done(uint32_t now);

  /// Call regularly while the motor runs, and for each new reading, with the latest readings of both current
  /// sensors. Only readings taken after start_sensing_delay count; one older is from before the run or the inrush.
  Step loop(uint32_t now, Reading open, Reading close);

 protected:
  friend class testing::ValveClockAccess;

  /// Start towards `motion`, or stop and wait first if the motor would reverse.
  Step run_(uint32_t now, Motion motion);
  void start_(uint32_t now, Motion motion);
  void recompute_position_(uint32_t now);
  bool is_at_target_() const;
  float tolerance_(float target) const;
  bool counts_(const Reading &reading, uint32_t now) const;

  uint32_t open_duration_{0};
  uint32_t close_duration_{0};
  float open_moving_{0.0f};
  float open_obstacle_{FLT_MAX};
  float close_moving_{0.0f};
  float close_obstacle_{FLT_MAX};
  uint32_t max_duration_{UINT32_MAX};
  uint32_t start_sensing_delay_{0};
  uint32_t sensor_timeout_{UINT32_MAX};
  uint32_t direction_change_wait_time_{0};
  float obstacle_rollback_{0.0f};

  float position_{0.5f};
  float target_{0.0f};
  bool malfunction_detection_{true};
  Motion motion_{Motion::MOTION_STOP};
  Motion last_motion_{Motion::MOTION_OPEN};
  Motion waiting_{Motion::MOTION_STOP};  ///< Direction of the run that waits, or STOP.
  bool has_run_{false};                  ///< The motor ran since the restart; before that nothing has to wait.
  bool rolled_back_{false};              ///< Set by an obstacle, cleared by the next command.
  /// The position is an end position confirmed by the current since the last run.
  bool end_confirmed_{false};
  uint32_t start_time_{0};  ///< Start of the run or of the standstill.
  uint32_t last_recompute_time_{0};
  uint32_t last_publish_time_{0};
};

}  // namespace esphome::current_based
