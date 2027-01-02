#include "sprinkler.h"

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#include <algorithm>
#include <cinttypes>
#include <utility>

namespace esphome::sprinkler {

ESPHOME_LOG_TAG(TAG, "sprinkler");

static constexpr uint32_t SEQUENCE_TIMER_ID = 0;
static constexpr uint32_t VALVE_SELECTION_TIMER_ID = 1;

void SprinklerControllerNumber::setup() {
  float value = this->initial_value_;
#ifdef USE_SPRINKLER_NUMBER_PREFERENCES
  if (this->restore_value_) {
    this->pref_ = this->make_entity_preference<float>();
    if (!this->pref_.load(&value)) {
      value = !std::isnan(this->initial_value_) ? this->initial_value_ : this->traits.get_min_value();
    }
  }
#endif
  this->publish_state(value);
}

void SprinklerControllerNumber::control(float value) {
  this->set_trigger_.trigger(value);

  this->publish_state(value);

#ifdef USE_SPRINKLER_NUMBER_PREFERENCES
  if (this->restore_value_)
    this->pref_.save(&value);
#endif
}

void SprinklerControllerNumber::dump_config() { LOG_NUMBER("", "Sprinkler Controller Number", this); }

SprinklerControllerSwitch::SprinklerControllerSwitch() = default;

void SprinklerControllerSwitch::loop() {
  // Loop is only enabled for a valve or main role (see setup())
  this->publish_state(this->controller_->controller_switch_state(this->role_));
}

void SprinklerControllerSwitch::write_state(bool state) {
  if (this->controller_ != nullptr) {
    this->controller_->controller_switch_written(this->role_, state);
  }
  this->publish_state(state);
}

float SprinklerControllerSwitch::get_setup_priority() const { return setup_priority::HARDWARE; }

void SprinklerControllerSwitch::setup() {
  this->state = this->get_initial_state_with_restore_mode().value_or(false);
  // Only valve and main switches mirror a state
  if (this->controller_ == nullptr || this->role_ == STANDBY_SWITCH) {
    this->disable_loop();
  }
}

void SprinklerControllerSwitch::dump_config() { LOG_SWITCH("", "Sprinkler Switch", this); }

Sprinkler::Sprinkler(const char *name, std::span<SprinklerValve> valves) : name_(name) { this->valve_.init(valves); }

void Sprinkler::setup() { this->all_valves_off_(true); }

void Sprinkler::add_valve(SprinklerControllerSwitch *valve_sw, SprinklerControllerSwitch *enable_sw) {
  auto new_valve_number = this->number_of_valves();
  SprinklerValve *new_valve = this->valve_.emplace_back();
  if (new_valve == nullptr)
    return;

  new_valve->controller_switch = valve_sw;
  new_valve->controller_switch->set_controller(this, new_valve_number);

  if (enable_sw != nullptr) {
    new_valve->enable_switch = enable_sw;
  }
}

void Sprinkler::set_controller_main_switch(SprinklerControllerSwitch *controller_switch) {
  this->controller_sw_ = controller_switch;
  controller_switch->set_controller(this, SprinklerControllerSwitch::MAIN_SWITCH);
}

void Sprinkler::set_controller_standby_switch(SprinklerControllerSwitch *standby_switch) {
  this->standby_sw_ = standby_switch;
  standby_switch->set_controller(this, SprinklerControllerSwitch::STANDBY_SWITCH);
}

void Sprinkler::configure_valve_switch(size_t valve_number, switch_::Switch *valve_switch, uint32_t run_duration) {
  if (this->is_a_valid_valve(valve_number)) {
    this->valve_[valve_number].valve_switch = valve_switch;
    this->valve_[valve_number].run_duration = run_duration;
  }
}

void Sprinkler::configure_valve_pump_switch(size_t valve_number, switch_::Switch *pump_switch) {
  if (this->is_a_valid_valve(valve_number)) {
    for (size_t i = 0; i < this->pump_.size(); i++) {      // check each existing registered pump
      if (this->pump_[i].pump_switch == pump_switch) {     // if the "new" pump matches one we already have...
        this->valve_[valve_number].pump_switch_index = i;  // ...save its index in the pump vector...
        return;                                            // ...and we are done
      }
    }  // if we end up here, no pumps matched, so add a new one
    this->pump_.push_back({pump_switch, false});
    this->valve_[valve_number].pump_switch_index = this->pump_.size() - 1;  // save the index to the new pump
  }
}

void Sprinkler::configure_valve_run_duration_number(size_t valve_number,
                                                    SprinklerControllerNumber *run_duration_number) {
  if (this->is_a_valid_valve(valve_number)) {
    this->valve_[valve_number].run_duration_number = run_duration_number;
  }
}

void Sprinkler::set_divider(optional<uint32_t> divider) {
  if (!divider.has_value()) {
    return;
  }
  if (divider.value() > 0) {
    this->set_multiplier(1.0 / divider.value());
    this->set_repeat(divider.value() - 1);
  } else if (divider.value() == 0) {
    this->set_multiplier(1.0);
    this->set_repeat(0);
  }
}

void Sprinkler::set_multiplier(const optional<float> multiplier) {
  if ((!multiplier.has_value()) || (multiplier.value() < 0)) {
    return;
  }
  this->multiplier_ = multiplier.value();
  if (this->multiplier_number_ == nullptr) {
    return;
  }
  if (this->multiplier_number_->state == multiplier.value()) {
    return;
  }
  auto call = this->multiplier_number_->make_call();
  call.set_value(multiplier.value());
  call.perform();
}

void Sprinkler::set_pump_start_delay(uint32_t start_delay) {
  this->plan_config_.start_delay_is_valve_delay = false;
  this->plan_config_.start_delay_ms = start_delay * 1000;
}

void Sprinkler::set_pump_stop_delay(uint32_t stop_delay) {
  this->plan_config_.stop_delay_is_valve_delay = false;
  this->plan_config_.stop_delay_ms = stop_delay * 1000;
}

void Sprinkler::set_valve_start_delay(uint32_t start_delay) {
  this->plan_config_.start_delay_is_valve_delay = true;
  this->plan_config_.start_delay_ms = start_delay * 1000;
}

void Sprinkler::set_valve_stop_delay(uint32_t stop_delay) {
  this->plan_config_.stop_delay_is_valve_delay = true;
  this->plan_config_.stop_delay_ms = stop_delay * 1000;
}

void Sprinkler::set_valve_open_delay(const uint32_t valve_open_delay) {
  this->plan_config_.valve_overlap = false;
  this->plan_config_.switching_ms = valve_open_delay * 1000;
}

void Sprinkler::set_valve_overlap(uint32_t valve_overlap) {
  this->plan_config_.valve_overlap = valve_overlap > 0;
  this->plan_config_.switching_ms = valve_overlap * 1000;
  this->plan_config_.pump_off_during_open_delay = false;  // incompatible option
}

void Sprinkler::set_manual_selection_delay(uint32_t manual_selection_delay) {
  if (manual_selection_delay > 0) {
    this->manual_selection_delay_ = manual_selection_delay;
  } else {
    this->manual_selection_delay_.reset();
  }
}

void Sprinkler::set_valve_run_duration(const optional<size_t> valve_number, const optional<uint32_t> run_duration) {
  if (!valve_number.has_value() || !run_duration.has_value()) {
    return;
  }
  if (!this->is_a_valid_valve(valve_number.value())) {
    return;
  }
  this->valve_[valve_number.value()].run_duration = run_duration.value();
  if (this->valve_[valve_number.value()].run_duration_number == nullptr) {
    return;
  }
  if (this->valve_[valve_number.value()].run_duration_number->state == run_duration.value()) {
    return;
  }
  auto call = this->valve_[valve_number.value()].run_duration_number->make_call();
  if (this->valve_[valve_number.value()].run_duration_number->get_unit_of_measurement_ref() == MIN_STR) {
    call.set_value(run_duration.value() / 60.0);
  } else {
    call.set_value(run_duration.value());
  }
  call.perform();
}

void Sprinkler::set_auto_advance(const bool auto_advance) {
  if (this->auto_adv_sw_ == nullptr) {
    return;
  }
  if (this->auto_adv_sw_->state == auto_advance) {
    return;
  }
  this->auto_adv_sw_->control(auto_advance);
}

void Sprinkler::set_repeat(optional<uint32_t> repeat) {
  this->target_repeats_ = repeat;
  if (this->repeat_number_ == nullptr) {
    return;
  }
  if (this->repeat_number_->state == repeat.value_or(0)) {
    return;
  }
  auto call = this->repeat_number_->make_call();
  call.set_value(repeat.value_or(0));
  call.perform();
}

void Sprinkler::set_queue_enable(bool queue_enable) {
  if (this->queue_enable_sw_ == nullptr) {
    return;
  }
  if (this->queue_enable_sw_->state == queue_enable) {
    return;
  }
  this->queue_enable_sw_->control(queue_enable);
}

void Sprinkler::set_reverse(const bool reverse) {
  if (this->reverse_sw_ == nullptr) {
    return;
  }
  if (this->reverse_sw_->state == reverse) {
    return;
  }
  this->reverse_sw_->control(reverse);
}

void Sprinkler::set_standby(const bool standby) {
  if (this->standby_sw_ == nullptr) {
    return;
  }
  if (this->standby_sw_->state == standby) {
    return;
  }
  this->standby_sw_->control(standby);
}

uint32_t Sprinkler::valve_run_duration(const size_t valve_number) {
  if (!this->is_a_valid_valve(valve_number)) {
    return 0;
  }
  if (this->valve_[valve_number].run_duration_number != nullptr) {
    if (this->valve_[valve_number].run_duration_number->get_unit_of_measurement_ref() == MIN_STR) {
      return static_cast<uint32_t>(roundf(this->valve_[valve_number].run_duration_number->state * 60));
    } else {
      return static_cast<uint32_t>(roundf(this->valve_[valve_number].run_duration_number->state));
    }
  }
  return this->valve_[valve_number].run_duration;
}

uint32_t Sprinkler::valve_run_duration_adjusted(const size_t valve_number) {
  return this->lengthen_run_duration_(this->valve_run_duration_scaled_(valve_number));
}

uint32_t Sprinkler::valve_run_duration_scaled_(const size_t valve_number) {
  const float scaled = this->valve_run_duration(valve_number) * this->multiplier();
  // A very small multiplier must not round a run down to nothing; only a multiplier of zero skips a valve
  return scaled > 0 ? std::max<uint32_t>(static_cast<uint32_t>(roundf(scaled)), 1) : 0;
}

uint32_t Sprinkler::lengthen_run_duration_(uint32_t run_duration, bool resumed) {
  return resumed || run_duration == 0 ? run_duration : std::max(run_duration, this->minimum_run_duration_);
}

uint32_t Sprinkler::with_switching_(uint32_t total, uint32_t gaps) {
  const uint32_t switching = this->plan_config_.switching_ms / 1000 * gaps;
  if (!this->plan_config_.valve_overlap) {
    return total + switching;
  }
  return total > switching ? total - switching : 0;
}

bool Sprinkler::auto_advance() {
  if (this->auto_adv_sw_ != nullptr) {
    return this->auto_adv_sw_->state;
  }
  return true;
}

float Sprinkler::multiplier() {
  if (this->multiplier_number_ != nullptr) {
    return this->multiplier_number_->state;
  }
  return this->multiplier_;
}

optional<uint32_t> Sprinkler::repeat() {
  if (this->repeat_number_ != nullptr) {
    return static_cast<uint32_t>(roundf(this->repeat_number_->state));
  }
  return this->target_repeats_;
}

optional<uint32_t> Sprinkler::repeat_count() {
  // if there is an active valve and auto-advance is enabled, we may be repeating, so return the count
  if (this->current_.present && this->auto_advance()) {
    return this->repeat_count_;
  }
  return nullopt;
}

bool Sprinkler::queue_enabled() {
  if (this->queue_enable_sw_ != nullptr) {
    return this->queue_enable_sw_->state;
  }
  return true;
}

bool Sprinkler::reverse() {
  if (this->reverse_sw_ != nullptr) {
    return this->reverse_sw_->state;
  }
  return false;
}

bool Sprinkler::standby() {
  if (this->standby_sw_ != nullptr) {
    return this->standby_sw_->state;
  }
  return false;
}

void Sprinkler::start_from_queue() {
  if (this->standby()) {
    this->log_standby_warning_(LOG_STR("start_from_queue"));
    return;
  }
  if (this->multiplier() == 0) {
    this->log_multiplier_zero_warning_(LOG_STR("start_from_queue"));
    return;
  }
  if (this->queued_valves_.empty()) {
    return;  // if there is nothing in the queue, don't do anything
  }
  if (this->pending_ == SprinklerPending::SPRINKLER_PENDING_NONE && this->queue_enabled() &&
      this->active_valve().has_value()) {
    return;  // if there is already a valve running from the queue, do nothing
  }

  this->set_auto_advance(false);
  this->set_queue_enable(true);

  this->reset_cycle_states_();  // just in case auto-advance is switched on later
  this->repeat_count_ = 0;
  this->request_(SprinklerPending::SPRINKLER_PENDING_START_NEXT);  // picks up from the queue (it has priority)
}

void Sprinkler::start_full_cycle() {
  if (this->standby()) {
    this->log_standby_warning_(LOG_STR("start_full_cycle"));
    return;
  }
  if (this->multiplier() == 0) {
    this->log_multiplier_zero_warning_(LOG_STR("start_full_cycle"));
    return;
  }
  if (this->pending_ == SprinklerPending::SPRINKLER_PENDING_NONE && this->auto_advance() &&
      this->active_valve().has_value()) {
    return;  // if auto-advance is already enabled and there is already a valve running, do nothing
  }

  this->set_queue_enable(false);

  this->prep_full_cycle_();
  this->repeat_count_ = 0;
  if (!this->current_.present) {
    this->request_(SprinklerPending::SPRINKLER_PENDING_START_NEXT);
  } else {
    // The valve that is active becomes part of the cycle, so an earlier request to stop or change it is dropped
    this->pending_ = SprinklerPending::SPRINKLER_PENDING_NONE;
    this->service_();  // the handover to the next valve may have to begin earlier than the stop the timer is set for
  }
}

void Sprinkler::start_single_valve(const optional<size_t> valve_number, optional<uint32_t> run_duration) {
  if (this->standby()) {
    this->log_standby_warning_(LOG_STR("start_single_valve"));
    return;
  }
  if (this->multiplier() == 0) {
    this->log_multiplier_zero_warning_(LOG_STR("start_single_valve"));
    return;
  }
  if (!valve_number.has_value() || !this->is_a_valid_valve(*valve_number)) {
    ESP_LOGW(TAG, "start_single_valve called with an invalid valve number; no action taken");
    return;
  }
  // Nothing to do for the valve the controller is running or moving to; active_valve() can still be the one it
  // is leaving
  if (this->pending_ == SprinklerPending::SPRINKLER_PENDING_NONE && this->current_.present &&
      *valve_number == this->current_.valve) {
    return;
  }

  this->set_auto_advance(false);
  this->set_queue_enable(false);

  this->reset_cycle_states_();  // just in case auto-advance is switched on later
  this->repeat_count_ = 0;
  this->request_(SprinklerPending::SPRINKLER_PENDING_START_VALVE, valve_number.value(), run_duration.value_or(0));
}

void Sprinkler::queue_valve(optional<size_t> valve_number, optional<uint32_t> run_duration) {
  if (valve_number.has_value()) {
    if (this->is_a_valid_valve(valve_number.value()) && (this->queued_valves_.size() < this->max_queue_size_)) {
      SprinklerQueueItem item{valve_number.value(), run_duration.value_or(0)};
      this->queued_valves_.insert(this->queued_valves_.begin(), item);
      ESP_LOGD(TAG, "Valve %zu placed into queue with run duration of %" PRIu32 " seconds", valve_number.value_or(0),
               run_duration.value_or(0));
      // The handover to this valve may have to begin earlier than the one the timer is set for
      this->service_();
    }
  }
}

void Sprinkler::clear_queued_valves() {
  this->queued_valves_.clear();
  ESP_LOGD(TAG, "Queue cleared");
}

void Sprinkler::next_valve() {
  if (this->standby()) {
    this->log_standby_warning_(LOG_STR("next_valve"));
    return;
  }

  if (this->phase_ == SprinklerPhase::SPRINKLER_PHASE_IDLE) {
    this->reset_cycle_states_();  // just in case auto-advance is switched on later
  }

  this->manual_valve_ = this->next_valve_number_(this->selected_valve_().value_or(this->number_of_valves() - 1),
                                                 !this->next_prev_ignore_disabled_, true);

  if (!this->manual_valve_.has_value()) {
    ESP_LOGD(TAG, "next_valve was called but no valve could be started; perhaps next_prev_ignore_disabled allows only "
                  "enabled valves and no valves are enabled?");
    return;
  }
  this->start_manual_valve_();
}

void Sprinkler::previous_valve() {
  if (this->standby()) {
    this->log_standby_warning_(LOG_STR("previous_valve"));
    return;
  }

  if (this->phase_ == SprinklerPhase::SPRINKLER_PHASE_IDLE) {
    this->reset_cycle_states_();  // just in case auto-advance is switched on later
  }

  this->manual_valve_ =
      this->previous_valve_number_(this->selected_valve_().value_or(0), !this->next_prev_ignore_disabled_, true);

  if (!this->manual_valve_.has_value()) {
    ESP_LOGD(TAG, "previous_valve was called but no valve could be started; perhaps next_prev_ignore_disabled allows "
                  "only enabled valves and no valves are enabled?");
    return;
  }
  this->start_manual_valve_();
}

optional<size_t> Sprinkler::selected_valve_() {
  if (this->manual_valve_.has_value()) {
    return this->manual_valve_;
  }
  if (this->pending_ == SprinklerPending::SPRINKLER_PENDING_START_VALVE) {
    return this->pending_run_.valve;
  }
  if (this->current_.present) {
    return this->current_.valve;
  }
  return nullopt;
}

void Sprinkler::start_manual_valve_() {
  if (this->manual_selection_delay_.has_value()) {
    this->set_timeout(VALVE_SELECTION_TIMER_ID, *this->manual_selection_delay_ * 1000,
                      [this]() { this->valve_selection_callback_(); });
    return;
  }
  this->valve_selection_callback_();
}

void Sprinkler::shutdown(bool clear_queue) {
  this->cancel_timeout(VALVE_SELECTION_TIMER_ID);
  this->manual_valve_.reset();
  this->request_(SprinklerPending::SPRINKLER_PENDING_STOP);
  if (clear_queue) {
    this->clear_queued_valves();
    this->repeat_count_ = 0;
  }
}

void Sprinkler::pause() {
  if (this->paused_valve_.has_value() || !this->current_.present) {
    return;  // we can't pause if we're already paused or if there is no active valve
  }
  this->cancel_timeout(VALVE_SELECTION_TIMER_ID);
  this->manual_valve_.reset();
  // The valve and its time remaining are saved when its water stops, which is after a sequence in progress
  this->request_(SprinklerPending::SPRINKLER_PENDING_PAUSE);
}

void Sprinkler::resume() {
  if (this->standby()) {
    this->log_standby_warning_(LOG_STR("resume"));
    return;
  }

  if (this->paused_valve_.has_value() && (this->resume_duration_.has_value())) {
    const size_t paused_valve = *this->paused_valve_;
    const uint32_t resume_duration = *this->resume_duration_;
    // Resume only if valve has not been completed yet
    if (!this->valve_cycle_complete_(paused_valve)) {
      ESP_LOGD(TAG, "Resuming valve %zu with %" PRIu32 " seconds remaining", paused_valve, resume_duration);
      this->request_(SprinklerPending::SPRINKLER_PENDING_START_VALVE, paused_valve, resume_duration, true);
    }
    this->reset_resume();
  } else if (this->pending_ == SprinklerPending::SPRINKLER_PENDING_PAUSE) {
    this->pending_ = SprinklerPending::SPRINKLER_PENDING_NONE;  // not paused yet, so just carry on
  } else {
    ESP_LOGD(TAG, "No valve to resume!");
  }
}

void Sprinkler::resume_or_start_full_cycle() {
  if ((this->paused_valve_.has_value() && this->resume_duration_.has_value()) ||
      this->pending_ == SprinklerPending::SPRINKLER_PENDING_PAUSE) {
    this->resume();
  } else {
    this->start_full_cycle();
  }
}

void Sprinkler::reset_resume() {
  this->paused_valve_.reset();
  this->resume_duration_.reset();
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
const char *Sprinkler::valve_name(const size_t valve_number) {
  if (this->is_a_valid_valve(valve_number)) {
    return this->valve_[valve_number].controller_switch->get_name().c_str();
  }
  return nullptr;
}
#pragma GCC diagnostic pop

const LogString *Sprinkler::valve_log_name(const size_t valve_number) {
  if (this->is_a_valid_valve(valve_number)) {
    return this->valve_[valve_number].controller_switch->get_log_name();
  }
  return nullptr;
}

optional<SprinklerValveRunRequestOrigin> Sprinkler::active_valve_request_is_from() {
  if (this->current_.present) {
    return this->current_.origin;
  }
  return nullopt;
}

const SprinklerZoneRun *Sprinkler::reported_run_() {
  if (!this->current_.present) {
    return nullptr;
  }
  // Without overlap, the valve being left is the active one until its water stops
  if (!this->plan_config_.valve_overlap && this->previous_.flowing) {
    return &this->previous_;
  }
  return &this->current_;
}

optional<size_t> Sprinkler::active_valve() {
  if (const auto *run = this->reported_run_(); run != nullptr) {
    return run->valve;
  }
  return nullopt;
}

optional<size_t> Sprinkler::queued_valve() {
  if (!this->queued_valves_.empty()) {
    return this->queued_valves_.back().valve_number;
  }
  return nullopt;
}

bool Sprinkler::is_a_valid_valve(const size_t valve_number) { return (valve_number < this->number_of_valves()); }

bool Sprinkler::pump_in_use(switch_::Switch *pump_switch) {
  for (const auto &pump : this->pump_) {
    if (pump.pump_switch == pump_switch) {
      return pump.claimed;
    }
  }
  return false;
}

bool Sprinkler::pump_held_elsewhere_(switch_::Switch *pump_switch) {
  for (auto &controller : this->other_controllers_) {
    if (controller != this && controller->pump_in_use(pump_switch)) {
      return true;
    }
  }
  return false;
}

void Sprinkler::claim_pump_(switch_::Switch *pump_switch, bool claim) {
  for (auto &pump : this->pump_) {
    if (pump.pump_switch == pump_switch) {
      pump.claimed = claim;
    }
  }
  this->set_pump_state(pump_switch, claim);
}

void Sprinkler::set_pump_state(switch_::Switch *pump_switch, bool state) {
  if (pump_switch == nullptr) {
    return;  // we can't do anything if there's nothing to check
  }

  const bool hold_pump_on = this->pump_held_elsewhere_(pump_switch);
  if (hold_pump_on && !state) {
    ESP_LOGD(TAG, "Leaving pump on because another controller instance is using it");
  }

  if (state) {  // ...and now we can set the new state of the switch
    pump_switch->turn_on();
  } else if (!hold_pump_on && !this->pump_in_use(pump_switch)) {
    pump_switch->turn_off();
  }
}

uint32_t Sprinkler::total_cycle_time_all_valves() {
  uint32_t total_time_remaining = 0;
  uint32_t valve_count = 0;

  // In all of these estimates, a valve that is passed over because it has no run time adds no switching time either
  for (size_t valve = 0; valve < this->number_of_valves(); valve++) {
    if (const uint32_t run_duration = this->valve_run_duration_adjusted(valve); run_duration != 0) {
      total_time_remaining += run_duration;
      valve_count++;
    }
  }

  return valve_count ? this->with_switching_(total_time_remaining, valve_count - 1) : total_time_remaining;
}

uint32_t Sprinkler::total_cycle_time_enabled_valves() {
  uint32_t total_time_remaining = 0;
  uint32_t valve_count = 0;

  for (size_t valve = 0; valve < this->number_of_valves(); valve++) {
    if (this->valve_is_enabled_(valve) && this->valve_run_duration_adjusted(valve) != 0) {
      total_time_remaining += this->valve_run_duration_adjusted(valve);
      valve_count++;
    }
  }

  return valve_count ? this->with_switching_(total_time_remaining, valve_count - 1) : total_time_remaining;
}

uint32_t Sprinkler::total_cycle_time_enabled_incomplete_valves() {
  uint32_t total_time_remaining = 0;
  uint32_t enabled_valve_count = 0;
  uint32_t incomplete_valve_count = 0;

  for (size_t valve = 0; valve < this->number_of_valves(); valve++) {
    if (this->valve_is_enabled_(valve) && this->valve_run_duration_adjusted(valve) != 0) {
      enabled_valve_count++;
      if (!this->valve_cycle_complete_(valve)) {
        // The active valve is counted by time_remaining_active_valve()
        auto active = this->active_valve();
        if (!active.has_value() || (valve != *active)) {
          total_time_remaining += this->valve_run_duration_adjusted(valve);
          incomplete_valve_count++;
        }
      }
    }
  }

  if (incomplete_valve_count > 0 && incomplete_valve_count >= enabled_valve_count) {
    incomplete_valve_count--;
  }
  return this->with_switching_(total_time_remaining, incomplete_valve_count);
}

uint32_t Sprinkler::total_queue_time() {
  uint32_t total_time_remaining = 0;
  uint32_t valve_count = 0;

  for (auto &valve : this->queued_valves_) {
    const uint32_t run_duration = valve.run_duration ? this->lengthen_run_duration_(valve.run_duration)
                                                     : this->valve_run_duration_adjusted(valve.valve_number);
    if (run_duration != 0) {
      total_time_remaining += run_duration;
      valve_count++;
    }
  }

  return valve_count ? this->with_switching_(total_time_remaining, valve_count - 1) : total_time_remaining;
}

optional<uint32_t> Sprinkler::time_remaining_active_valve() {
  const auto *run = this->reported_run_();
  if (run == nullptr) {
    return nullopt;
  }
  if (!run->flowing) {
    return run->duration_ms / 1000;  // hasn't been started yet
  }
  const uint32_t elapsed = millis() - run->start_ms;
  return elapsed < run->duration_ms ? (run->duration_ms - elapsed) / 1000 : 0;
}

optional<uint32_t> Sprinkler::time_remaining_current_operation() {
  if (!this->time_remaining_active_valve().has_value() && this->phase_ == SprinklerPhase::SPRINKLER_PHASE_IDLE) {
    return nullopt;
  }

  auto total_time_remaining = this->time_remaining_active_valve().value_or(0);
  if (this->auto_advance()) {
    total_time_remaining += this->total_cycle_time_enabled_incomplete_valves();
    if (this->repeat().value_or(0) > 0) {
      total_time_remaining +=
          (this->total_cycle_time_enabled_valves() * (this->repeat().value_or(0) - this->repeat_count().value_or(0)));
    }
  }

  if (this->queue_enabled()) {
    total_time_remaining += this->total_queue_time();
  }
  return total_time_remaining;
}

SprinklerState Sprinkler::controller_state() {
  if (this->phase_ == SprinklerPhase::SPRINKLER_PHASE_IDLE) {
    return IDLE;
  }
  if (!this->current_.present) {
    return STOPPING;
  }
  return this->current_.flowing || this->previous_.flowing ? ACTIVE : STARTING;
}

bool Sprinkler::any_controller_is_active() {
  for (auto &controller : this->other_controllers_) {
    if (controller != this && controller->controller_state() != IDLE) {
      return true;
    }
  }
  return this->phase_ != SprinklerPhase::SPRINKLER_PHASE_IDLE;
}

SprinklerControllerSwitch *Sprinkler::control_switch(size_t valve_number) {
  if (this->is_a_valid_valve(valve_number)) {
    return this->valve_[valve_number].controller_switch;
  }
  return nullptr;
}

SprinklerControllerSwitch *Sprinkler::enable_switch(size_t valve_number) {
  if (this->is_a_valid_valve(valve_number)) {
    return this->valve_[valve_number].enable_switch;
  }
  return nullptr;
}

switch_::Switch *Sprinkler::valve_switch(const size_t valve_number) {
  if (this->is_a_valid_valve(valve_number)) {
    return this->valve_[valve_number].valve_switch;
  }
  return nullptr;
}

switch_::Switch *Sprinkler::valve_pump_switch(const size_t valve_number) {
  if (this->is_a_valid_valve(valve_number)) {
    auto idx = this->valve_[valve_number].pump_switch_index;
    if (idx.has_value()) {
      return this->pump_[*idx].pump_switch;
    }
  }
  return nullptr;
}

switch_::Switch *Sprinkler::valve_pump_switch_by_pump_index(size_t pump_index) {
  if (pump_index < this->pump_.size()) {
    return this->pump_[pump_index].pump_switch;
  }
  return nullptr;
}

void Sprinkler::controller_switch_written(size_t role, bool state) {
  if (role == SprinklerControllerSwitch::STANDBY_SWITCH) {
    if (state) {
      this->shutdown();
    }
  } else if (!state) {
    this->shutdown();
  } else if (role == SprinklerControllerSwitch::MAIN_SWITCH) {
    this->resume_or_start_full_cycle();
  } else {
    this->start_single_valve(role);
  }
}

bool Sprinkler::controller_switch_state(const size_t valve_number) {
  if (valve_number == SprinklerControllerSwitch::MAIN_SWITCH) {
    for (size_t valve = 0; valve < this->number_of_valves(); valve++) {
      if (this->valve_[valve].controller_switch->state) {
        return true;
      }
    }
    return this->current_.present;
  }
  auto *valve = this->valve_switch(valve_number);
  auto *pump = this->valve_pump_switch(valve_number);
  if (valve == nullptr) {
    return false;
  }
  if (pump != nullptr) {
    return valve->state && pump->state;
  }
  return valve->state;
}

bool Sprinkler::valve_is_enabled_(const size_t valve_number) {
  if (this->is_a_valid_valve(valve_number)) {
    if (this->valve_[valve_number].enable_switch != nullptr) {
      return this->valve_[valve_number].enable_switch->state;
    } else {
      return true;
    }
  }
  return false;
}

void Sprinkler::mark_valve_cycle_complete_(const size_t valve_number) {
  if (this->is_a_valid_valve(valve_number)) {
    ESP_LOGD(TAG, "Marking valve %u complete", valve_number);
    this->valve_[valve_number].valve_cycle_complete = true;
  }
}

bool Sprinkler::valve_cycle_complete_(const size_t valve_number) {
  if (this->is_a_valid_valve(valve_number)) {
    return this->valve_[valve_number].valve_cycle_complete;
  }
  return false;
}

optional<size_t> Sprinkler::next_valve_number_(const optional<size_t> first_valve, const bool include_disabled,
                                               const bool include_complete) {
  auto valve = first_valve.value_or(0);
  size_t start = first_valve.has_value() ? 1 : 0;

  if (!this->is_a_valid_valve(valve)) {
    valve = 0;
  }

  for (size_t offset = start; offset < this->number_of_valves(); offset++) {
    auto valve_of_interest = valve + offset;
    if (!this->is_a_valid_valve(valve_of_interest)) {
      valve_of_interest -= this->number_of_valves();
    }

    // A valve with a run duration of zero is passed over
    if ((this->valve_is_enabled_(valve_of_interest) || include_disabled) &&
        (!this->valve_cycle_complete_(valve_of_interest) || include_complete) &&
        this->valve_run_duration(valve_of_interest) != 0) {
      return valve_of_interest;
    }
  }
  return nullopt;
}

optional<size_t> Sprinkler::previous_valve_number_(const optional<size_t> first_valve, const bool include_disabled,
                                                   const bool include_complete) {
  auto valve = first_valve.value_or(this->number_of_valves() - 1);
  size_t start = first_valve.has_value() ? 1 : 0;

  if (!this->is_a_valid_valve(valve)) {
    valve = this->number_of_valves() - 1;
  }

  for (size_t offset = start; offset < this->number_of_valves(); offset++) {
    auto valve_of_interest = valve - offset;
    if (!this->is_a_valid_valve(valve_of_interest)) {
      valve_of_interest += this->number_of_valves();
    }

    // A valve with a run duration of zero is passed over
    if ((this->valve_is_enabled_(valve_of_interest) || include_disabled) &&
        (!this->valve_cycle_complete_(valve_of_interest) || include_complete) &&
        this->valve_run_duration(valve_of_interest) != 0) {
      return valve_of_interest;
    }
  }
  return nullopt;
}

optional<size_t> Sprinkler::next_valve_number_in_cycle_(const optional<size_t> first_valve) {
  if (this->reverse()) {
    return this->previous_valve_number_(first_valve, false, false);
  }
  return this->next_valve_number_(first_valve, false, false);
}

optional<SprinklerNextRun> Sprinkler::peek_next_(const optional<size_t> after) {
  while (this->queue_enabled() && !this->queued_valves_.empty()) {
    const auto &item = this->queued_valves_.back();
    if (item.run_duration == 0 && this->valve_run_duration(item.valve_number) == 0) {
      ESP_LOGW(TAG, "Valve %zu has a run duration of zero; removed from the queue", item.valve_number);
      this->queued_valves_.pop_back();  // it would block every entry behind it
      continue;
    }
    const uint32_t run_duration =
        item.run_duration ? item.run_duration : this->valve_run_duration_scaled_(item.valve_number);
    if (run_duration == 0) {
      return nullopt;  // the multiplier is zero
    }
    return SprinklerNextRun{item.valve_number, run_duration, QUEUE, false, false};
  }
  if (!this->auto_advance() || this->multiplier() == 0) {
    return nullopt;
  }
  auto valve = this->next_valve_number_in_cycle_(after);
  bool repeat = false;
  if (!valve.has_value() && this->repeat_count_ < this->repeat().value_or(0)) {
    // A repeat runs every enabled valve again, or every valve if none is enabled (see prep_full_cycle_())
    const bool include_disabled = !this->any_valve_is_enabled_();
    valve = this->reverse() ? this->previous_valve_number_(nullopt, include_disabled, true)
                            : this->next_valve_number_(nullopt, include_disabled, true);
    repeat = true;
  }
  if (!valve.has_value()) {
    return nullopt;
  }
  return SprinklerNextRun{*valve, this->valve_run_duration_scaled_(*valve), CYCLE, repeat, false};
}

void Sprinkler::commit_next_(const SprinklerNextRun &next) {
  if (next.origin == QUEUE) {
    this->queued_valves_.pop_back();
  } else if (next.repeat) {
    this->repeat_count_++;
    ESP_LOGD(TAG, "Repeating - starting cycle %" PRIu32 " of %" PRIu32, this->repeat_count_ + 1,
             this->repeat().value_or(0) + 1);
    this->prep_full_cycle_();
  }
}

bool Sprinkler::any_valve_is_enabled_() {
  for (size_t valve_number = 0; valve_number < this->number_of_valves(); valve_number++) {
    if (this->valve_is_enabled_(valve_number))
      return true;
  }
  return false;
}

void Sprinkler::all_valves_off_(const bool include_pump) {
  for (size_t valve_index = 0; valve_index < this->number_of_valves(); valve_index++) {
    auto *valve_sw = this->valve_[valve_index].valve_switch;
    if ((valve_sw != nullptr) && valve_sw->state) {
      valve_sw->turn_off();
    }
    if (include_pump) {
      this->set_pump_state(this->valve_pump_switch(valve_index), false);
    }
  }
  ESP_LOGD(TAG, "All valves stopped%s", include_pump ? LOG_STR_LITERAL(", including pumps") : "");
}

void Sprinkler::prep_full_cycle_() {
  this->set_auto_advance(true);

  if (!this->any_valve_is_enabled_()) {
    for (auto &valve : this->valve_) {
      if (valve.enable_switch != nullptr) {
        if (!valve.enable_switch->state) {
          valve.enable_switch->turn_on();
        }
      }
    }
  }
  this->reset_cycle_states_();
}

void Sprinkler::reset_cycle_states_() {
  for (auto &valve : this->valve_) {
    valve.valve_cycle_complete = false;
  }
}

void Sprinkler::request_(SprinklerPending kind, size_t valve, uint32_t run_duration, bool resumed) {
  this->pending_ = kind;
  this->pending_run_ = {valve, run_duration, USER, false, resumed};
  this->service_();
}

void Sprinkler::service_() {
  // A switch written by a step may call back into the controller; that request is picked up by the loop below
  if (this->servicing_) {
    return;
  }
  this->servicing_ = true;
  bool busy = true;
  while (busy) {
    const uint32_t now = millis();
    if (this->phase_ == SprinklerPhase::SPRINKLER_PHASE_SEQUENCE) {
      bool waiting = false;
      while (this->step_index_ < this->plan_.count) {
        const SprinklerStep &step = this->plan_.steps[this->step_index_];
        const uint32_t elapsed = now - this->sequence_start_;
        if (elapsed < step.offset_ms) {
          this->set_timeout(SEQUENCE_TIMER_ID, step.offset_ms - elapsed, [this]() { this->service_(); });
          waiting = true;
          break;
        }
        this->step_index_++;
        this->run_step_(step, now);
      }
      if (waiting) {
        break;
      }
      this->previous_ = {};
      if (this->current_.present) {
        this->phase_ = SprinklerPhase::SPRINKLER_PHASE_RUNNING;
      } else {
        this->phase_ = SprinklerPhase::SPRINKLER_PHASE_IDLE;
        this->cancel_timeout(SEQUENCE_TIMER_ID);
        this->all_valves_off_(true);
      }
    }
    busy = (this->pending_ != SprinklerPending::SPRINKLER_PENDING_NONE && this->start_pending_(now)) ||
           (this->phase_ == SprinklerPhase::SPRINKLER_PHASE_RUNNING && this->advance_if_due_(now));
  }
  this->servicing_ = false;
}

bool Sprinkler::start_pending_(uint32_t now) {
  const SprinklerPending kind = this->pending_;
  const bool running = this->phase_ == SprinklerPhase::SPRINKLER_PHASE_RUNNING;
  // A valve is not left for another one before its minimum run is over, so that quick skips do not pulse it;
  // the request waits and advance_if_due_() wakes up for it. A stop or a pause is never held back
  const bool start =
      kind == SprinklerPending::SPRINKLER_PENDING_START_NEXT || kind == SprinklerPending::SPRINKLER_PENDING_START_VALVE;
  if (running && start && now - this->current_.water_start_ms < this->minimum_run_duration_ * 1000 &&
      (kind != SprinklerPending::SPRINKLER_PENDING_START_VALVE || this->pending_run_.valve != this->current_.valve)) {
    ESP_LOGD(TAG, "Valve %zu stays on until its minimum run is over", this->current_.valve);
    return false;
  }
  this->pending_ = SprinklerPending::SPRINKLER_PENDING_NONE;

  if (kind == SprinklerPending::SPRINKLER_PENDING_START_VALVE) {
    const SprinklerNextRun run = this->pending_valve_run_();
    if (run.run_duration == 0) {
      ESP_LOGW(TAG, "Valve %zu not started: its run duration or the multiplier is zero", run.valve);
      return false;
    }
    if (running && this->current_.valve == run.valve) {
      this->restart_run_(run, now);
      return false;
    }
    this->begin_sequence_(&run, now);
    return true;
  }

  if (kind == SprinklerPending::SPRINKLER_PENDING_START_NEXT) {
    if (auto next = this->peek_next_(running ? optional<size_t>(this->current_.valve) : nullopt); next.has_value()) {
      this->commit_next_(*next);
      if (running && next->valve == this->current_.valve) {
        this->restart_run_(*next, now);
      } else {
        this->begin_sequence_(&*next, now);
      }
      return true;
    }
  }

  // A stop or a pause, or nothing to start next
  if (kind == SprinklerPending::SPRINKLER_PENDING_START_NEXT && !running) {
    ESP_LOGW(TAG, "No valve to start: none is queued, or none is enabled with a run duration above zero");
  }
  if (running) {
    if (kind == SprinklerPending::SPRINKLER_PENDING_PAUSE) {
      const uint32_t elapsed = now - this->current_.start_ms;
      this->paused_valve_ = this->current_.valve;
      // Zero would mean the valve's full run duration when it is resumed, so at least one second is kept
      this->resume_duration_ = elapsed < this->current_.duration_ms
                                   ? std::max<uint32_t>((this->current_.duration_ms - elapsed) / 1000, 1)
                                   : 1;
      ESP_LOGD(TAG, "Paused valve %zu with %" PRIu32 " seconds remaining", this->current_.valve,
               *this->resume_duration_);
    }
    this->begin_sequence_(nullptr, now);
  } else if (kind == SprinklerPending::SPRINKLER_PENDING_STOP) {
    // Also switches off a valve or pump that was switched on directly, which the controller is not running
    this->all_valves_off_(true);
    // A switch turning off may have made a request. Another stop is already done; acting on it would sweep again
    // and, with a switch that asks for a stop whenever it is turned off, never end
    if (this->pending_ == SprinklerPending::SPRINKLER_PENDING_STOP) {
      this->pending_ = SprinklerPending::SPRINKLER_PENDING_NONE;
    }
    return this->pending_ != SprinklerPending::SPRINKLER_PENDING_NONE;
  }
  return running;
}

SprinklerNextRun Sprinkler::pending_valve_run_() {
  SprinklerNextRun run = this->pending_run_;
  if (run.run_duration == 0) {
    run.run_duration = this->valve_run_duration_scaled_(run.valve);
  }
  return run;
}

bool Sprinkler::advance_if_due_(uint32_t now) {
  // A valve start still pending here is held back for the minimum run (see start_pending_()); it is the next
  // valve, whatever the cycle or the queue would pick
  optional<SprinklerNextRun> next;
  if (this->pending_ == SprinklerPending::SPRINKLER_PENDING_START_VALVE) {
    if (const SprinklerNextRun run = this->pending_valve_run_(); run.run_duration != 0) {
      next = run;
    }
  }
  const bool held = next.has_value();
  if (!held) {
    next = this->peek_next_(this->current_.valve);
  }
  // A repeat or the queue can pick the valve that is running; it then simply carries on with the next run
  const bool same_valve = next.has_value() && next->valve == this->current_.valve;
  const SprinklerPlan plan =
      same_valve ? SprinklerPlan{}
                 : plan_transition(this->plan_config_,
                                   this->plan_zones_(next.has_value() ? optional<size_t>(next->valve) : nullopt));
  const uint32_t duration = this->current_.duration_ms;
  const uint32_t elapsed = now - this->current_.start_ms;
  // The sequence begins early by its lead so that the water stops when the run duration is up
  const uint32_t due = duration > plan.lead_ms ? duration - plan.lead_ms : 0;
  if (elapsed < due) {
    // Wake up early enough for the longest lead, in case the next valve changes before then
    const uint32_t longest_lead =
        this->plan_config_.start_delay_ms + (this->plan_config_.valve_overlap ? this->plan_config_.switching_ms : 0);
    const uint32_t check = duration > longest_lead ? duration - longest_lead : 0;
    uint32_t wake = elapsed < check ? check : due;
    if (this->pending_ != SprinklerPending::SPRINKLER_PENDING_NONE) {
      const uint32_t minimum = this->minimum_run_duration_ * 1000;
      const uint32_t watered = now - this->current_.water_start_ms;
      wake = std::min(wake, elapsed + (minimum > watered ? minimum - watered : 0));
    }
    this->set_timeout(SEQUENCE_TIMER_ID, wake - elapsed, [this]() { this->service_(); });
    return false;
  }
  // The run ended by itself: a held request for the next valve is met, and a held valve start begins below
  if (held || this->pending_ == SprinklerPending::SPRINKLER_PENDING_START_NEXT) {
    this->pending_ = SprinklerPending::SPRINKLER_PENDING_NONE;
  }

  // The sequences around a run always run in full, so a run too short to fit them ends late
  if (elapsed + plan.lead_ms >= duration + 1000) {
    ESP_LOGW(TAG, "Valve %zu run is too short for the configured delays; lengthened by %" PRIu32 " ms",
             this->current_.valve, elapsed + plan.lead_ms - duration);
  }
  if (this->current_.origin != QUEUE) {
    this->mark_valve_cycle_complete_(this->current_.valve);
  }
  if (next.has_value()) {
    if (!held) {
      this->commit_next_(*next);
    }
    if (same_valve) {
      this->restart_run_(*next, now);
    } else {
      this->begin_sequence_(&*next, now);
    }
  } else {
    this->begin_sequence_(nullptr, now);
  }
  return true;
}

void Sprinkler::restart_run_(const SprinklerNextRun &next, uint32_t now) {
  const uint32_t run_duration = this->lengthen_run_duration_(next.run_duration, next.resumed);
  ESP_LOGD(TAG, "%s is running valve %zu for another %" PRIu32 " seconds, cycle %" PRIu32 " of %" PRIu32,
           LOG_STR_ARG(this->req_as_str_(next.origin)), next.valve, run_duration, this->repeat_count_ + 1,
           this->repeat().value_or(0) + 1);
  this->current_.duration_ms = run_duration * 1000;
  this->current_.start_ms = now;
  this->current_.origin = next.origin;
}

SprinklerPlanZones Sprinkler::plan_zones_(const optional<size_t> to) {
  auto *from_pump = this->current_.present ? this->valve_pump_switch(this->current_.valve) : nullptr;
  auto *to_pump = to.has_value() ? this->valve_pump_switch(*to) : nullptr;
  return {
      .from = this->current_.present,
      .to = to.has_value(),
      .from_has_pump = from_pump != nullptr,
      .to_has_pump = to_pump != nullptr,
      .same_pump = from_pump != nullptr && from_pump == to_pump,
      // Read once for the whole sequence: if another controller claims or releases a shared pump while the
      // steps run, this valve can have water for up to one pump delay longer than its run duration
      .from_pump_held = from_pump != nullptr && this->pump_held_elsewhere_(from_pump),
      .to_pump_held = to_pump != nullptr && this->pump_held_elsewhere_(to_pump),
  };
}

void Sprinkler::begin_sequence_(const SprinklerNextRun *to, uint32_t now) {
  this->plan_ =
      plan_transition(this->plan_config_, this->plan_zones_(to != nullptr ? optional<size_t>(to->valve) : nullopt));
  this->previous_ = this->current_;
  this->current_ = {};
  if (to != nullptr) {
    const uint32_t run_duration = this->lengthen_run_duration_(to->run_duration, to->resumed);
    if (run_duration != to->run_duration) {
      ESP_LOGW(TAG, "Valve %zu run of %" PRIu32 " seconds is below the minimum; lengthened to %" PRIu32 " seconds",
               to->valve, to->run_duration, run_duration);
    }
    ESP_LOGD(TAG, "%s is starting valve %zu for %" PRIu32 " seconds, cycle %" PRIu32 " of %" PRIu32,
             LOG_STR_ARG(this->req_as_str_(to->origin)), to->valve, run_duration, this->repeat_count_ + 1,
             this->repeat().value_or(0) + 1);
    this->current_ = {
        .valve = to->valve, .duration_ms = run_duration * 1000, .start_ms = 0, .origin = to->origin, .present = true};
  }
  this->step_index_ = 0;
  this->sequence_start_ = now;
  this->phase_ = SprinklerPhase::SPRINKLER_PHASE_SEQUENCE;
}

// Step names indexed by SprinklerStepOp
PROGMEM_STRING_TABLE(SprinklerStepStrings, "off", "pump off", "on", "pump on", "running", "");

void Sprinkler::run_step_(const SprinklerStep &step, uint32_t now) {
  const bool from = step.op == SprinklerStepOp::SPRINKLER_STEP_OP_FROM_VALVE_OFF ||
                    step.op == SprinklerStepOp::SPRINKLER_STEP_OP_FROM_PUMP_OFF;
  ESP_LOGD(TAG, "+%" PRIu32 " ms: valve %zu %s", step.offset_ms, from ? this->previous_.valve : this->current_.valve,
           LOG_STR_ARG(SprinklerStepStrings::get_log_str(static_cast<uint8_t>(step.op))));
  switch (step.op) {
    case SprinklerStepOp::SPRINKLER_STEP_OP_FROM_VALVE_OFF:
      this->previous_.flowing = false;
      this->valve_[this->previous_.valve].valve_switch->turn_off();
      break;
    case SprinklerStepOp::SPRINKLER_STEP_OP_FROM_PUMP_OFF:
      this->previous_.flowing = false;
      this->claim_pump_(this->valve_pump_switch(this->previous_.valve), false);
      break;
    case SprinklerStepOp::SPRINKLER_STEP_OP_TO_VALVE_ON:
      this->valve_[this->current_.valve].valve_switch->turn_on();
      break;
    case SprinklerStepOp::SPRINKLER_STEP_OP_TO_PUMP_ON:
      this->claim_pump_(this->valve_pump_switch(this->current_.valve), true);
      break;
    case SprinklerStepOp::SPRINKLER_STEP_OP_TO_RUN_START:
      this->current_.flowing = true;
      this->current_.start_ms = now;
      this->current_.water_start_ms = now;
      break;
  }
}

void Sprinkler::log_standby_warning_(const LogString *method_name) {
  ESP_LOGW(TAG, "%s called but standby is enabled; no action taken", LOG_STR_ARG(method_name));
}

void Sprinkler::log_multiplier_zero_warning_(const LogString *method_name) {
  ESP_LOGW(TAG, "%s called but multiplier is set to zero; no action taken", LOG_STR_ARG(method_name));
}

// Request origin strings indexed by SprinklerValveRunRequestOrigin enum (0-2): USER, CYCLE, QUEUE
PROGMEM_STRING_TABLE(SprinklerRequestOriginStrings, "USER", "CYCLE", "QUEUE", "UNKNOWN");

const LogString *Sprinkler::req_as_str_(SprinklerValveRunRequestOrigin origin) {
  return SprinklerRequestOriginStrings::get_log_str(origin);
}

void Sprinkler::valve_selection_callback_() {
  if (this->manual_valve_.has_value()) {
    const size_t valve = *this->manual_valve_;
    this->manual_valve_.reset();
    this->request_(SprinklerPending::SPRINKLER_PENDING_START_VALVE, valve);
  }
}

void Sprinkler::dump_config() {
  ESP_LOGCONFIG(TAG, "Sprinkler Controller -- %s", this->name_);
  if (this->manual_selection_delay_.has_value()) {
    ESP_LOGCONFIG(TAG, "  Manual Selection Delay: %" PRIu32 " seconds", this->manual_selection_delay_.value_or(0));
  }
  if (this->repeat().has_value()) {
    ESP_LOGCONFIG(TAG, "  Repeat Cycles: %" PRIu32 " times", this->repeat().value_or(0));
  }
  const auto &config = this->plan_config_;
  if (config.start_delay_ms) {
    ESP_LOGCONFIG(TAG, "  Pump Start %s Delay: %" PRIu32 " seconds",
                  config.start_delay_is_valve_delay ? LOG_STR_LITERAL("Valve") : LOG_STR_LITERAL("Pump"),
                  config.start_delay_ms / 1000);
  }
  if (config.stop_delay_ms) {
    ESP_LOGCONFIG(TAG, "  Pump Stop %s Delay: %" PRIu32 " seconds",
                  config.stop_delay_is_valve_delay ? LOG_STR_LITERAL("Valve") : LOG_STR_LITERAL("Pump"),
                  config.stop_delay_ms / 1000);
  }
  if (config.switching_ms) {
    if (config.valve_overlap) {
      ESP_LOGCONFIG(TAG, "  Valve Overlap: %" PRIu32 " seconds", config.switching_ms / 1000);
    } else {
      ESP_LOGCONFIG(TAG,
                    "  Valve Open Delay: %" PRIu32 " seconds\n"
                    "  Pump Switch Off During Valve Open Delay: %s",
                    config.switching_ms / 1000, YESNO(config.pump_off_during_open_delay));
    }
  }
  if (this->minimum_run_duration_) {
    ESP_LOGCONFIG(TAG, "  Valve Minimum Run Duration: %" PRIu32 " seconds", this->minimum_run_duration_);
  }
  for (size_t valve_number = 0; valve_number < this->number_of_valves(); valve_number++) {
    ESP_LOGCONFIG(TAG,
                  "  Valve %zu:\n"
                  "    Name: %s\n"
                  "    Run Duration: %" PRIu32 " seconds",
                  valve_number, LOG_STR_ARG(this->valve_log_name(valve_number)),
                  this->valve_run_duration(valve_number));
  }
  if (!this->pump_.empty()) {
    ESP_LOGCONFIG(TAG, "  Total number of pumps: %zu", this->pump_.size());
  }
  if (!this->valve_.empty()) {
    ESP_LOGCONFIG(TAG, "  Total number of valves: %zu", this->valve_.size());
  }
}

}  // namespace esphome::sprinkler
