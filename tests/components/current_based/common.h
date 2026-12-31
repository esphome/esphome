#pragma once

#include <gtest/gtest.h>

#include "esphome/components/current_based/current_based_cover.h"
#include "esphome/core/application.h"
#include "esphome/core/automation.h"
#include "esphome/core/hal.h"

namespace esphome::current_based::testing {

using cover::COVER_CLOSED;
using cover::COVER_OPEN;
using cover::COVER_OPERATION_CLOSING;
using cover::COVER_OPERATION_IDLE;
using cover::COVER_OPERATION_OPENING;
using cover::CoverOperation;

// The two motor relays switched by the cover's actions, and what else the actions saw
struct Relays {
  bool open{false};
  bool close{false};
  bool both_on{false};  // both relays were on at the same time
  int stops{0};
  int close_stopped{0};  // stop_action() reached the close action
  int malfunctions{0};
};

inline Relays relays;                             // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
inline CurrentBasedCover *stop_closes = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
inline CurrentBasedCover *stop_holds = nullptr;   // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
inline CurrentBasedCover *stop_stops = nullptr;   // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)
inline CurrentBasedCover *open_stops = nullptr;   // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Sends the shown position back when the malfunction action runs
inline CurrentBasedCover *malfunction_holds = nullptr;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

inline uint32_t open_blocks_ms = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

inline uint32_t stop_blocks_ms = 0;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Sends the shown position back to the cover, as an automation may
inline void send_position_back(CurrentBasedCover &cover) { cover.make_call().set_position(cover.position).perform(); }

inline void relay_open(TriggerTargetOp op) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    return;
  delay(open_blocks_ms);
  relays.open = true;
  relays.both_on |= relays.close;
  if (open_stops != nullptr)
    open_stops->make_call().set_command_stop().perform();
}

inline void relay_close(TriggerTargetOp op) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP) {
    relays.close_stopped++;
    return;
  }
  relays.close = true;
  relays.both_on |= relays.open;
}

// Also sends a close command to the cover if stop_closes is set, as a cover.close in the stop action would
inline void relay_stop(TriggerTargetOp op) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    return;
  delay(stop_blocks_ms);
  relays.open = false;
  relays.close = false;
  relays.stops++;
  if (stop_closes != nullptr)
    stop_closes->make_call().set_command_close().perform();
  if (stop_stops != nullptr)
    stop_stops->make_call().set_command_stop().perform();
  if (stop_holds != nullptr)
    send_position_back(*stop_holds);
}

inline void malfunction() { relays.malfunctions++; }

// A timeout runs on the scheduler, which on the host build reads the real time (USE_NATIVE_64BIT_TIME),
// so the test waits for it. The scheduler also sets the loop clock to millis().
inline void run_scheduler(uint32_t ms) {
  const uint32_t start = millis();
  while (millis() - start < ms) {
    App.scheduler.call(millis());
    delay(5);
  }
  App.scheduler.call(millis());  // a sleep past the end must not skip a timeout that is due
}

// Lets time pass without waiting for it: the clock stays the real one, the times the cover has stored move back
class CoverClockAccess {
 public:
  static void age(CurrentBasedCover &cover, uint32_t ms) {
    cover.start_dir_time_ -= ms;
    cover.last_recompute_time_ -= ms;
    cover.last_publish_time_ -= ms;
  }
  static bool cancel_start(CurrentBasedCover &cover) {
    return cover.cancel_timeout(CurrentBasedCover::START_TIMEOUT_ID);
  }
#ifdef USE_CURRENT_BASED_OPEN_END_MARGIN
  static void cancel_early_stop(CurrentBasedCover &cover) {
    cover.cancel_timeout(CurrentBasedCover::EARLY_STOP_TIMEOUT_ID);
  }
  // Sets what the code generation computes from the margin and the durations set so far
  static void set_open_end_margin(CurrentBasedCover &cover, uint32_t margin, uint8_t reference_run_every) {
    cover.set_open_end(COVER_OPEN / (COVER_OPEN - cover.part_below_end_(margin)), reference_run_every - 1);
  }
#endif
};

class CurrentBasedCoverRunTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->cover_.set_open_sensor(&this->open_sensor_);
    this->cover_.set_close_sensor(&this->close_sensor_);
    this->cover_.set_open_moving_current_threshold(0.5f);
    this->cover_.set_close_moving_current_threshold(0.5f);
    this->cover_.set_open_obstacle_current_threshold(0.8f);
    this->cover_.set_close_obstacle_current_threshold(0.8f);
    this->cover_.set_open_duration(10000);
    this->cover_.set_close_duration(10000);
    this->cover_.set_start_sensing_delay(500);
    this->cover_.set_direction_change_wait_time(300);
    this->cover_.set_obstacle_rollback(0.1f);
    relays = {};
    stop_closes = nullptr;
    stop_stops = nullptr;
    stop_holds = nullptr;
    malfunction_holds = nullptr;
    open_stops = nullptr;
    open_blocks_ms = 0;
    stop_blocks_ms = 0;
    this->cover_.set_open_action(TriggerTarget<>(relay_open));
    this->cover_.set_close_action(TriggerTarget<>(relay_close));
    this->cover_.set_stop_action(TriggerTarget<>(relay_stop));
    this->cover_.set_on_malfunction(malfunction);
    this->cover_.position = 0.5f;
    this->set_currents_(0.0f, 0.0f);
    this->tick_(0);
  }

  void TearDown() override { this->cancel_start_(); }

  void set_currents_(float open, float close) {
    this->open_sensor_.publish_state(open);
    this->close_sensor_.publish_state(close);
  }

  // Lets time pass and runs one loop of the cover
  void tick_(uint32_t ms) {
    CoverClockAccess::age(this->cover_, ms);
    LoopBlockingGuard clock{nullptr, nullptr, millis()};
    this->cover_.loop();
  }

  void start_(CoverOperation operation) {
    auto call = this->cover_.make_call();
    if (operation == COVER_OPERATION_OPENING) {
      call.set_command_open();
    } else {
      call.set_command_close();
    }
    call.perform();
  }

  void open_() {
    this->start_(COVER_OPERATION_OPENING);
    this->set_currents_(0.6f, 0.0f);
  }

  void close_() {
    this->start_(COVER_OPERATION_CLOSING);
    this->set_currents_(0.0f, 0.6f);
  }

  // Cancels a movement that waits for its start; returns whether one was waiting
  bool cancel_start_() { return CoverClockAccess::cancel_start(this->cover_); }

  CurrentBasedCover cover_;
  sensor::Sensor open_sensor_;
  sensor::Sensor close_sensor_;
};

}  // namespace esphome::current_based::testing
