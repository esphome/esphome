#include <gtest/gtest.h>

#include <string>

#include "esphome/components/current_based/current_based_cover.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::current_based::testing {

namespace {

std::string events;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

// Logs a trigger as the target's letter and a stop as '-' plus the letter
template<char NAME> void record(TriggerTargetOp op) {
  if (op == TriggerTargetOp::TRIGGER_TARGET_OP_STOP)
    events += '-';
  events += NAME;
}

}  // namespace

// Runs one direction with current on the other circuit and returns the events
std::string run_malfunction(bool opening, bool with_callback) {
  events.clear();
  sensor::Sensor open_sensor;
  sensor::Sensor close_sensor;
  CurrentBasedCover cover;
  cover.set_open_sensor(&open_sensor);
  cover.set_close_sensor(&close_sensor);
  cover.set_open_duration(10000);
  cover.set_close_duration(10000);
  cover.set_open_action(TriggerTarget<>(record<'O'>));
  cover.set_close_action(TriggerTarget<>(record<'C'>));
  cover.set_stop_action(TriggerTarget<>(record<'S'>));
  cover.set_malfunction_detection(true);
  if (with_callback)
    cover.set_on_malfunction([] { events += 'M'; });
  cover.position = 0.5f;

  if (opening) {
    cover.make_call().set_command_open().perform();
    close_sensor.publish_state(1.0f);
  } else {
    cover.make_call().set_command_close().perform();
    open_sensor.publish_state(1.0f);
  }
  // The current is only judged after start_sensing_delay (0 here), so the loop runs a moment after the start
  LoopBlockingGuard clock{nullptr, nullptr, App.get_loop_component_start_time() + 1};
  cover.loop();
  return events;
}

TEST(CurrentBasedCoverTest, MalfunctionRunsAfterTheStop) {
  EXPECT_EQ(run_malfunction(true, true), "O-OSM");
  EXPECT_EQ(run_malfunction(false, true), "C-CSM");
}

TEST(CurrentBasedCoverTest, MalfunctionWithoutCallbackOnlyStops) {
  EXPECT_EQ(run_malfunction(true, false), "O-OS");
  EXPECT_EQ(run_malfunction(false, false), "C-CS");
}

TEST(CurrentBasedCoverTest, StopsThePreviousActionBeforeTheNextOne) {
  LoopBlockingGuard clock{nullptr, nullptr, millis()};
  events.clear();
  sensor::Sensor open_sensor;
  sensor::Sensor close_sensor;
  CurrentBasedCover cover;
  cover.set_direction_change_wait_time(300);
  cover.set_open_sensor(&open_sensor);
  cover.set_close_sensor(&close_sensor);
  cover.set_open_duration(10000);
  cover.set_close_duration(10000);
  cover.set_open_action(TriggerTarget<>(record<'O'>));
  cover.set_close_action(TriggerTarget<>(record<'C'>));
  cover.set_stop_action(TriggerTarget<>(record<'S'>));
  cover.position = 0.5f;

  cover.make_call().set_command_open().perform();
  EXPECT_EQ(events, "O");
  // A change of direction runs the stop action first, and the close action after a pause
  cover.make_call().set_command_close().perform();
  EXPECT_EQ(events, "O-OS");
  const uint32_t start = millis();
  while (millis() - start < 400) {
    App.scheduler.call(millis());
    delay(5);
  }
  App.scheduler.call(millis());
  EXPECT_EQ(events, "O-OS-SC");
  cover.make_call().set_command_stop().perform();
  EXPECT_EQ(events, "O-OS-SC-CS");
}

}  // namespace esphome::current_based::testing
