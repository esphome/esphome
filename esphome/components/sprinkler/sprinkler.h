#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/components/number/number.h"
#include "esphome/components/switch/switch.h"
#include "sprinkler_planner.h"

#include <cstdint>
#include <span>
#include <vector>

namespace esphome::sprinkler {

inline constexpr const char *MIN_STR = "min";

enum SprinklerState : uint8_t {
  IDLE,      // system is off
  STARTING,  // a valve is on its way to running but no water flows yet
  ACTIVE,    // a valve is running its cycle
  STOPPING,  // system is shutting down; a valve or pump may still be on
  BYPASS     // no longer used
};

enum SprinklerValveRunRequestOrigin : uint8_t {
  USER,
  CYCLE,
  QUEUE,
};

class Sprinkler;                  // this component
class SprinklerControllerNumber;  // number components that appear in the front end; based on number core
class SprinklerControllerSwitch;  // switches that appear in the front end; based on switch core

struct SprinklerQueueItem {
  size_t valve_number;
  uint32_t run_duration;
};

struct SprinklerPump {
  switch_::Switch *pump_switch;
  /// This controller needs the pump on; a pump goes off only once no controller claims it
  bool claimed;
};

/// A zone the controller is starting, running or stopping
struct SprinklerZoneRun {
  size_t valve{0};
  uint32_t duration_ms{0};
  /// millis() when the run began; a run that starts over in place begins again
  uint32_t start_ms{0};
  /// millis() when water began to flow
  uint32_t water_start_ms{0};
  SprinklerValveRunRequestOrigin origin{USER};
  bool present{false};
  bool flowing{false};
};

/// The next zone to run and what asked for it
struct SprinklerNextRun {
  size_t valve;
  /// Seconds
  uint32_t run_duration;
  SprinklerValveRunRequestOrigin origin;
  /// Choosing this zone starts a repeat of the full cycle
  bool repeat;
  /// The rest of a paused run, which the minimum run duration does not lengthen
  bool resumed;
};

enum class SprinklerPhase : uint8_t {
  SPRINKLER_PHASE_IDLE,
  /// The steps of a plan are running; they always run to the end
  SPRINKLER_PHASE_SEQUENCE,
  /// A zone is running and nothing is switching
  SPRINKLER_PHASE_RUNNING,
};

/// What the controller was asked to do while it could not do it at once; the latest request replaces any earlier one
enum class SprinklerPending : uint8_t {
  SPRINKLER_PENDING_NONE,
  SPRINKLER_PENDING_STOP,
  SPRINKLER_PENDING_PAUSE,
  SPRINKLER_PENDING_START_NEXT,
  SPRINKLER_PENDING_START_VALVE,
};

struct SprinklerValve {
  SprinklerControllerNumber *run_duration_number;
  SprinklerControllerSwitch *controller_switch;
  SprinklerControllerSwitch *enable_switch;
  switch_::Switch *valve_switch;
  uint32_t run_duration;
  optional<size_t> pump_switch_index;
  bool valve_cycle_complete;
};

class SprinklerControllerNumber final : public number::Number, public Component {
 public:
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::PROCESSOR; }

  Trigger<float> *get_set_trigger() { return &this->set_trigger_; }
  void set_initial_value(float initial_value) { initial_value_ = initial_value; }
  void set_restore_value(bool restore_value) { this->restore_value_ = restore_value; }

 protected:
  void control(float value) override;
  float initial_value_{NAN};
  bool restore_value_{true};
  Trigger<float> set_trigger_;

#ifdef USE_SPRINKLER_NUMBER_PREFERENCES
  ESPPreferenceObject pref_;
#endif
};

class SprinklerControllerSwitch final : public switch_::Switch, public Component {
 public:
  static constexpr size_t MAIN_SWITCH = SIZE_MAX;
  static constexpr size_t STANDBY_SWITCH = SIZE_MAX - 1;

  SprinklerControllerSwitch();

  void setup() override;
  void dump_config() override;

  /// Hand writes to the controller; a valve number or MAIN_SWITCH also mirrors that state every loop, STANDBY_SWITCH
  /// does not
  void set_controller(Sprinkler *controller, size_t role) {
    this->controller_ = controller;
    this->role_ = role;
  }
  void loop() override;

  float get_setup_priority() const override;

 protected:
  void write_state(bool state) override;

  Sprinkler *controller_{nullptr};
  size_t role_{0};
};

class Sprinkler final : public Component {
 public:
  Sprinkler(const char *name, std::span<SprinklerValve> valves);
  void setup() override;
  void dump_config() override;

  /// add a valve to the controller
  void add_valve(SprinklerControllerSwitch *valve_sw, SprinklerControllerSwitch *enable_sw = nullptr);

  // Other controllers, to check if pumps/main valves are in use
  SLOT_LIST(Sprinkler, other_controllers_, add_controller, SPRINKLER_OTHER_CONTROLLER_COUNT)

  /// configure important controller switches
  void set_controller_main_switch(SprinklerControllerSwitch *controller_switch);
  void set_controller_auto_adv_switch(SprinklerControllerSwitch *auto_adv_switch) {
    this->auto_adv_sw_ = auto_adv_switch;
  }
  void set_controller_queue_enable_switch(SprinklerControllerSwitch *queue_enable_switch) {
    this->queue_enable_sw_ = queue_enable_switch;
  }
  void set_controller_reverse_switch(SprinklerControllerSwitch *reverse_switch) { this->reverse_sw_ = reverse_switch; }
  void set_controller_standby_switch(SprinklerControllerSwitch *standby_switch);

  /// configure important controller number components
  void set_controller_multiplier_number(SprinklerControllerNumber *multiplier_number) {
    this->multiplier_number_ = multiplier_number;
  }
  void set_controller_repeat_number(SprinklerControllerNumber *repeat_number) { this->repeat_number_ = repeat_number; }

  /// configure a valve's switch object and run duration. run_duration is time in seconds.
  void configure_valve_switch(size_t valve_number, switch_::Switch *valve_switch, uint32_t run_duration);

  /// configure a valve's associated pump switch object
  void configure_valve_pump_switch(size_t valve_number, switch_::Switch *pump_switch);

  /// configure a valve's run duration number component
  void configure_valve_run_duration_number(size_t valve_number, SprinklerControllerNumber *run_duration_number);

  /// sets the multiplier value to '1 / divider' and sets repeat value to divider
  void set_divider(optional<uint32_t> divider);

  /// value multiplied by configured run times -- used to extend or shorten the cycle
  void set_multiplier(optional<float> multiplier);

  /// enable/disable skipping of disabled valves by the next and previous actions
  void set_next_prev_ignore_disabled_valves(bool ignore_disabled) {
    this->next_prev_ignore_disabled_ = ignore_disabled;
  }

  /// set how long the pump should start after the valve (when the pump is starting)
  void set_pump_start_delay(uint32_t start_delay);

  /// set how long the pump should stop after the valve (when the pump is starting)
  void set_pump_stop_delay(uint32_t stop_delay);

  /// set how long the valve should start after the pump (when the pump is stopping)
  void set_valve_start_delay(uint32_t start_delay);

  /// set how long the valve should stop after the pump (when the pump is stopping)
  void set_valve_stop_delay(uint32_t stop_delay);

  /// if pump_switch_off_during_valve_open_delay is true, the controller will switch off the pump during the
  ///  valve_open_delay interval
  void set_pump_switch_off_during_valve_open_delay(bool pump_switch_off_during_valve_open_delay) {
    this->plan_config_.pump_off_during_open_delay = pump_switch_off_during_valve_open_delay;
  }

  /// set how long the controller should wait to open/switch on the valve after it becomes active
  void set_valve_open_delay(uint32_t valve_open_delay);

  /// set how long the controller should wait after opening a valve before closing the previous valve
  void set_valve_overlap(uint32_t valve_overlap);

  /// set the shortest time in seconds a valve runs; a shorter run is lengthened to it
  void set_valve_minimum_run_duration(uint32_t minimum_run_duration) {
    this->minimum_run_duration_ = minimum_run_duration;
  }

  /// set how long the controller should wait to activate a valve after next_valve() or previous_valve() is called
  void set_manual_selection_delay(uint32_t manual_selection_delay);

  /// set how long the valve should remain on/open. run_duration is time in seconds
  void set_valve_run_duration(optional<size_t> valve_number, optional<uint32_t> run_duration);

  /// if auto_advance is true, controller will iterate through all enabled valves
  void set_auto_advance(bool auto_advance);

  /// set the number of times to repeat a full cycle
  void set_repeat(optional<uint32_t> repeat);

  /// if queue_enable is true, controller will iterate through valves in the queue
  void set_queue_enable(bool queue_enable);

  /// if reverse is true, controller will iterate through all enabled valves in reverse (descending) order
  void set_reverse(bool reverse);

  /// if standby is true, controller will refuse to activate any valves
  void set_standby(bool standby);

  /// returns valve_number's run duration in seconds
  uint32_t valve_run_duration(size_t valve_number);

  /// returns valve_number's run duration (in seconds) adjusted by multiplier_ and lengthened to the minimum run
  /// duration
  uint32_t valve_run_duration_adjusted(size_t valve_number);

  /// returns true if auto_advance is enabled
  bool auto_advance();

  /// returns the current value of the multiplier
  float multiplier();

  /// returns the number of times the controller is set to repeat cycles, if at all. check with 'has_value()'
  optional<uint32_t> repeat();

  /// if a cycle is active, returns the number of times the controller has repeated the cycle. check with 'has_value()'
  optional<uint32_t> repeat_count();

  /// returns true if the queue is enabled to run
  bool queue_enabled();

  /// returns true if reverse is enabled
  bool reverse();

  /// returns true if standby is enabled
  bool standby();

  /// starts the controller from the first valve in the queue and disables auto_advance.
  /// if the queue is empty, does nothing.
  void start_from_queue();

  /// starts a full cycle of all enabled valves and enables auto_advance.
  /// if no valves are enabled, all valves will be enabled.
  void start_full_cycle();

  /// activates a single valve and disables auto_advance.
  void start_single_valve(optional<size_t> valve_number, optional<uint32_t> run_duration = nullopt);

  /// adds a valve into the queue. queued valves have priority over valves to be run as a part of a full cycle.
  /// NOTE: queued valves will always run, regardless of auto-advance and/or valve enable switches.
  void queue_valve(optional<size_t> valve_number, optional<uint32_t> run_duration);

  /// clears/removes all valves from the queue
  void clear_queued_valves();

  /// advances to the next valve (numerically)
  void next_valve();

  /// advances to the previous valve (numerically)
  void previous_valve();

  /// turns off all valves, effectively shutting down the system.
  void shutdown(bool clear_queue = false);

  /// same as shutdown(), but also stores active_valve() and time_remaining() allowing resume() to continue the cycle
  void pause();

  /// resumes a cycle that was suspended using pause()
  void resume();

  /// if a cycle was suspended using pause(), resumes it. otherwise calls start_full_cycle()
  void resume_or_start_full_cycle();

  /// resets resume state
  void reset_resume();

  /// returns a pointer to a valve's name string object; returns nullptr if valve_number is invalid
  ESPDEPRECATED("Use valve_log_name() or control_switch()->get_name_to() instead. Will be removed in ESPHome 2027.5.0",
                "2026.11.0")
  const char *valve_name(size_t valve_number);
  /// returns a valve's name for a "%s" log argument; returns nullptr if valve_number is invalid
  const LogString *valve_log_name(size_t valve_number);

  /// returns what invoked the valve that is currently active, if any. check with 'has_value()'
  optional<SprinklerValveRunRequestOrigin> active_valve_request_is_from();

  /// returns the number of the valve that is currently active, if any. check with 'has_value()'
  optional<size_t> active_valve();

  /// returns the number of the valve that is paused, if any. check with 'has_value()'
  optional<size_t> paused_valve() { return this->paused_valve_; }

  /// returns the number of the next valve in the queue, if any. check with 'has_value()'
  optional<size_t> queued_valve();

  /// returns the number of the valve that is manually selected, if any. check with 'has_value()'
  ///  this is set by next_valve() and previous_valve() when manual_selection_delay_ > 0
  optional<size_t> manual_valve() { return this->manual_valve_; }

  /// returns the number of valves the controller is configured with
  size_t number_of_valves() { return this->valve_.size(); }

  /// returns true if valve number is valid
  bool is_a_valid_valve(size_t valve_number);

  /// returns true if the pump the pointer points to is in use
  bool pump_in_use(switch_::Switch *pump_switch);

  /// switches on/off a pump "safely" by checking that the new state will not conflict with another controller
  void set_pump_state(switch_::Switch *pump_switch, bool state);

  /// returns the amount of time in seconds required for all valves
  uint32_t total_cycle_time_all_valves();

  /// returns the amount of time in seconds required for all enabled valves
  uint32_t total_cycle_time_enabled_valves();

  /// returns the amount of time in seconds required for all enabled & incomplete valves, not including the active valve
  uint32_t total_cycle_time_enabled_incomplete_valves();

  /// returns the amount of time in seconds required for all valves in the queue
  uint32_t total_queue_time();

  /// returns the amount of time remaining in seconds for the active valve, if any
  optional<uint32_t> time_remaining_active_valve();

  /// returns the amount of time remaining in seconds for all valves remaining, including the active valve, if any
  optional<uint32_t> time_remaining_current_operation();

  /// returns true if this or any sprinkler controller this controller knows about is active
  bool any_controller_is_active();

  /// returns the current state of the sprinkler controller
  SprinklerState controller_state();

  /// returns a pointer to a valve's control switch object
  SprinklerControllerSwitch *control_switch(size_t valve_number);

  /// returns a pointer to a valve's enable switch object
  SprinklerControllerSwitch *enable_switch(size_t valve_number);

  /// returns a pointer to a valve's switch object
  switch_::Switch *valve_switch(size_t valve_number);

  /// returns a pointer to a valve's pump switch object
  switch_::Switch *valve_pump_switch(size_t valve_number);

  /// returns a pointer to a valve's pump switch object
  switch_::Switch *valve_pump_switch_by_pump_index(size_t pump_index);

  /// state shown by a valve's controller switch, or by the main switch for MAIN_SWITCH
  bool controller_switch_state(size_t valve_number);

  /// runs what a write to a controller switch asks for (see SprinklerControllerSwitch::set_controller)
  void controller_switch_written(size_t role, bool state);

 protected:
  /// returns true if valve number is enabled
  bool valve_is_enabled_(size_t valve_number);

  /// marks a valve's cycle as complete
  void mark_valve_cycle_complete_(size_t valve_number);

  /// returns true if valve's cycle is flagged as complete
  bool valve_cycle_complete_(size_t valve_number);

  /// returns the number of the next valve in the vector or nullopt if no valves match criteria
  optional<size_t> next_valve_number_(optional<size_t> first_valve = nullopt, bool include_disabled = true,
                                      bool include_complete = true);

  /// returns the number of the previous valve in the vector or nullopt if no valves match criteria
  optional<size_t> previous_valve_number_(optional<size_t> first_valve = nullopt, bool include_disabled = true,
                                          bool include_complete = true);

  /// returns the number of the next valve that should be activated in a full cycle.
  ///  if no valve is next (cycle is complete), returns no value (check with 'has_value()')
  optional<size_t> next_valve_number_in_cycle_(optional<size_t> first_valve = nullopt);

  /// returns the valve to run after `after`: the queue first, then the cycle, then a repeat of the cycle. changes
  ///  nothing, except that queue entries that can never run are dropped. if no valve is next, returns no value
  optional<SprinklerNextRun> peek_next_(optional<size_t> after);

  /// takes a valve returned by peek_next_() out of the queue, or starts the repeat it stands for
  void commit_next_(const SprinklerNextRun &next);

  /// returns true if any valve is enabled
  bool any_valve_is_enabled_();

  /// turns off/closes all valves, including pump if include_pump is true
  void all_valves_off_(bool include_pump = false);

  /// prepares for a full cycle by verifying auto-advance is on as well as one or more valve enable switches.
  void prep_full_cycle_();

  /// resets the cycle state for all valves
  void reset_cycle_states_();

  /// returns valve_number's run duration (in seconds) adjusted by multiplier_; zero only if either of them is zero
  uint32_t valve_run_duration_scaled_(size_t valve_number);

  /// returns run_duration (in seconds) lengthened to the minimum run duration, unless it is zero or the rest of a
  ///  paused run
  uint32_t lengthen_run_duration_(uint32_t run_duration, bool resumed = false);

  /// returns total (in seconds) with the open delays between gaps + 1 runs added, or their overlaps taken off
  uint32_t with_switching_(uint32_t total, uint32_t gaps);

  /// returns the valve start that is pending, with its run duration worked out; zero if it cannot run
  SprinklerNextRun pending_valve_run_();

  /// starts next's run on the valve that is already running, without a handover
  void restart_run_(const SprinklerNextRun &next, uint32_t now);

  /// asks the controller to stop or to start a valve; it happens now if no sequence is running, otherwise when the
  ///  sequence ends. run_duration is in seconds; zero means the valve's own run duration
  void request_(SprinklerPending kind, size_t valve = 0, uint32_t run_duration = 0, bool resumed = false);

  /// runs every step that is due, acts on a pending request and on the end of a run, then sets the timer for
  ///  whatever comes next. All switching happens here
  void service_();

  /// acts on the pending request; returns true if a sequence was started
  bool start_pending_(uint32_t now);

  /// while a valve runs: starts the sequence that ends its run once it is due (returns true), otherwise sets the
  ///  timer for it
  bool advance_if_due_(uint32_t now);

  /// starts the sequence from the current valve (if any) to `to`, or to idle if `to` is nullptr
  void begin_sequence_(const SprinklerNextRun *to, uint32_t now);

  void run_step_(const SprinklerStep &step, uint32_t now);

  /// describes a transition from the current valve (if any) to `to` (if any) for the planner
  SprinklerPlanZones plan_zones_(optional<size_t> to);

  /// records whether this controller needs the pump, then switches it
  void claim_pump_(switch_::Switch *pump_switch, bool claim);

  /// returns true if another controller needs the pump on
  bool pump_held_elsewhere_(switch_::Switch *pump_switch);

  /// the run that active_valve() and time_remaining_active_valve() describe, or nullptr
  const SprinklerZoneRun *reported_run_();

  /// starts manual_valve_, after manual_selection_delay_ if configured
  void start_manual_valve_();

  /// log error message when a method is called but standby is enabled
  void log_standby_warning_(const LogString *method_name);

  /// the valve next_valve() and previous_valve() step from: the one being selected, about to start, or active
  optional<size_t> selected_valve_();

  /// log error message when a method is called but multiplier is zero
  void log_multiplier_zero_warning_(const LogString *method_name);

  /// return the specified SprinklerValveRunRequestOrigin as a string
  const LogString *req_as_str_(SprinklerValveRunRequestOrigin origin);

  void valve_selection_callback_();

  /// Maximum allowed queue size
  const uint8_t max_queue_size_{100};

  /// When set to true, the next and previous actions will skip disabled valves
  bool next_prev_ignore_disabled_{false};

  bool servicing_{false};

  SprinklerPhase phase_{SprinklerPhase::SPRINKLER_PHASE_IDLE};

  SprinklerPending pending_{SprinklerPending::SPRINKLER_PENDING_NONE};

  /// Index of the next step of plan_ to run
  uint8_t step_index_{0};

  const char *name_{""};

  /// Valve and pump timing options
  SprinklerPlanConfig plan_config_;

  /// Shortest run in seconds, as configured
  uint32_t minimum_run_duration_{0};

  /// The steps being run while phase_ is SPRINKLER_PHASE_SEQUENCE, and millis() at their start
  SprinklerPlan plan_;
  uint32_t sequence_start_{0};

  /// The valve the controller is starting or running
  SprinklerZoneRun current_;

  /// During a sequence, the valve the controller is leaving
  SprinklerZoneRun previous_;

  /// The valve to start for SPRINKLER_PENDING_START_VALVE
  SprinklerNextRun pending_run_{};

  /// The number of the manually selected valve currently selected
  optional<size_t> manual_valve_;

  /// The number of the valve to resume from (if paused)
  optional<size_t> paused_valve_;

  /// Set the number of times to repeat a full cycle
  optional<uint32_t> target_repeats_;

  /// Set from time_remaining() when paused
  optional<uint32_t> resume_duration_;

  /// Manual switching delay
  optional<uint32_t> manual_selection_delay_;

  /// Number of times the full cycle has been repeated
  uint32_t repeat_count_{0};

  /// Sprinkler valve run time multiplier value
  float multiplier_{1.0};

  /// Queue of valves to activate next, regardless of auto-advance
  std::vector<SprinklerQueueItem> queued_valves_;

  /// Sprinkler valve pump switches
  std::vector<SprinklerPump> pump_;

  /// Sprinkler valve objects
  StaticFixedVector<SprinklerValve> valve_;

  /// Switches we'll present to the front end
  SprinklerControllerSwitch *auto_adv_sw_{nullptr};
  SprinklerControllerSwitch *controller_sw_{nullptr};
  SprinklerControllerSwitch *queue_enable_sw_{nullptr};
  SprinklerControllerSwitch *reverse_sw_{nullptr};
  SprinklerControllerSwitch *standby_sw_{nullptr};

  /// Number components we'll present to the front end
  SprinklerControllerNumber *multiplier_number_{nullptr};
  SprinklerControllerNumber *repeat_number_{nullptr};
};

}  // namespace esphome::sprinkler
