#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <limits>
#include <thread>

#include "esphome/core/application.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/core/scheduler.h"

namespace esphome::core::testing {

class TestPoller : public PollingComponent {
 public:
  explicit TestPoller(uint32_t interval) : PollingComponent(interval) {}
  ~TestPoller() { this->stop_poller(); }

  void update() override {
    this->updates++;
    if (this->on_update)
      this->on_update();
  }

  // Walks only this poller, as Application walks the codegen poller table
  uint32_t run(uint32_t now) {
    PollingComponent *list[] = {this};
    return run_due_polls(list, list + 1, now, now);
  }
  static uint32_t run_all(PollingComponent *const *first, PollingComponent *const *last, uint32_t now,
                          uint32_t due_by) {
    return run_due_polls(first, last, now, due_by);
  }
  // start_poller() as for a poller in the codegen table; test pollers are not in it
  void start() { this->start_poller_(true); }
  void arm_at(uint32_t deadline) { this->arm_poller_(deadline); }
  uint32_t next_update() const { return this->next_update_; }
  bool armed() const { return this->is_poller_armed_(); }
  uint8_t raw_state() const { return this->component_state_; }

  int updates{0};
  std::function<void()> on_update;
};

TEST(PollingDeadline, RunsOnlyWhenDue) {
  TestPoller poller(1000);
  poller.arm_at(5000);
  poller.run(4999);
  EXPECT_EQ(poller.updates, 0);
  poller.run(5000);
  EXPECT_EQ(poller.updates, 1);
  EXPECT_EQ(poller.next_update(), 6000u);
  // Re-armed from the tick, not from the old deadline
  poller.run(6500);
  EXPECT_EQ(poller.updates, 2);
  EXPECT_EQ(poller.next_update(), 7500u);
}

TEST(PollingDeadline, StartStaggersLikeSetInterval) {
  for (uint32_t interval : {1u, 100u, 1000u, 60000u}) {
    TestPoller poller(interval);
    const uint32_t before = millis();
    poller.start();
    const uint32_t after = millis();
    ASSERT_TRUE(poller.armed());
    const uint32_t max_offset = std::min(interval / 2, 5000u);
    EXPECT_GE(static_cast<int32_t>(poller.next_update() - before), 0);
    EXPECT_LE(poller.next_update() - before, after - before + max_offset);
  }
}

TEST(PollingDeadline, StopAndStart) {
  TestPoller poller(1000);
  poller.arm_at(100);
  poller.stop_poller();
  EXPECT_FALSE(poller.armed());
  poller.run(200);
  EXPECT_EQ(poller.updates, 0);
  poller.start();
  EXPECT_TRUE(poller.armed());
  poller.run(poller.next_update());
  EXPECT_EQ(poller.updates, 1);
}

TEST(PollingDeadline, SetUpdateIntervalAppliesOnRearm) {
  TestPoller poller(1000);
  poller.arm_at(100);
  poller.set_update_interval(250);
  poller.run(100);
  EXPECT_EQ(poller.next_update(), 350u);
}

TEST(PollingDeadline, WrapsAround) {
  TestPoller poller(1000);
  const uint32_t deadline = std::numeric_limits<uint32_t>::max() - 100;
  poller.arm_at(deadline);
  poller.run(deadline - 1);
  EXPECT_EQ(poller.updates, 0);
  // A tick past the wrap is still after the deadline
  poller.run(50);
  EXPECT_EQ(poller.updates, 1);
  EXPECT_EQ(poller.next_update(), 1050u);
  poller.run(1049);
  EXPECT_EQ(poller.updates, 1);
  poller.run(1050);
  EXPECT_EQ(poller.updates, 2);
}

TEST(PollingDeadline, StopInsideUpdateStaysStopped) {
  TestPoller poller(1000);
  poller.on_update = [&poller]() { poller.stop_poller(); };
  poller.arm_at(0);
  poller.run(0);
  EXPECT_EQ(poller.updates, 1);
  EXPECT_FALSE(poller.armed());
  poller.run(5000);
  EXPECT_EQ(poller.updates, 1);
}

TEST(PollingDeadline, StartInsideUpdateWins) {
  TestPoller poller(60000);
  poller.on_update = [&poller]() {
    poller.set_update_interval(1000);
    poller.start();
  };
  const uint32_t now = millis();
  poller.arm_at(now);
  poller.run(now);
  ASSERT_TRUE(poller.armed());
  // The restart staggers by under 500 ms, so it cannot be the re-arm at now + 60000
  EXPECT_LE(poller.next_update() - now, millis() - now + 500);
}

TEST(PollingDeadline, FailedPollerIsSkippedUntilItRecovers) {
  TestPoller poller(1000);
  poller.arm_at(0);
  poller.mark_failed();
  poller.run(0);
  EXPECT_EQ(poller.updates, 0);
  // Still armed, so a component that sets itself up again polls again
  EXPECT_TRUE(poller.armed());
  EXPECT_EQ(poller.next_update(), 1000u);
  poller.reset_to_construction_state();
  poller.run(1000);
  EXPECT_EQ(poller.updates, 1);
}

TEST(PollingDeadline, ZeroIntervalRearmsOneMillisecondAhead) {
  TestPoller poller(0);
  poller.start();
  ASSERT_TRUE(poller.armed());
  poller.run(poller.next_update());
  EXPECT_EQ(poller.updates, 1);
  const uint32_t first = poller.next_update();
  poller.run(first - 1);
  EXPECT_EQ(poller.updates, 1);
  poller.run(first);
  EXPECT_EQ(poller.updates, 2);
  EXPECT_EQ(poller.next_update(), first + 1);
}

static constexpr uint32_t OUT_OF_RANGE_INTERVALS[] = {SCHEDULER_DONT_RUN,
                                                      static_cast<uint32_t>(std::numeric_limits<int32_t>::max()) + 1};

TEST(PollingDeadline, OutOfRangeIntervalsStayOnScheduler) {
  for (uint32_t interval : OUT_OF_RANGE_INTERVALS) {
    TestPoller poller(interval);
    poller.start_poller();
    EXPECT_FALSE(poller.armed());
  }
}

TEST(PollingDeadline, DueRunHandsOutOfRangeIntervalToScheduler) {
  for (uint32_t interval : OUT_OF_RANGE_INTERVALS) {
    TestPoller poller(1000);
    poller.arm_at(100);
    poller.set_update_interval(interval);
    poller.run(100);
    // The scheduler runs the next update() a full interval later, not this pass
    EXPECT_EQ(poller.updates, 0);
    EXPECT_FALSE(poller.armed());
    poller.run(200);
    EXPECT_EQ(poller.updates, 0);
  }
}

TEST(PollingDeadline, PollerOutsideTheTableStaysOnScheduler) {
  // Codegen lists only the pollers it registers; one made at run time keeps the scheduler interval
  TestPoller poller(1000);
  poller.start_poller();
  EXPECT_FALSE(poller.armed());
}

TEST(PollingDeadline, WalkSkipsUnarmed) {
  TestPoller due(1000);
  TestPoller later(1000);
  TestPoller stopped(1000);
  due.arm_at(100);
  later.arm_at(900);
  PollingComponent *list[] = {&due, &later, &stopped};
  TestPoller::run_all(list, list + 3, 100, 100);
  EXPECT_EQ(due.updates, 1);
  EXPECT_EQ(later.updates, 0);
  EXPECT_EQ(stopped.updates, 0);
}

TEST(PollingDeadline, WalkTouchesOnlyListedPollers) {
  TestPoller listed(1000);
  TestPoller outside(1000);
  listed.arm_at(100);
  outside.arm_at(100);
  PollingComponent *list[] = {&listed};
  TestPoller::run_all(list, list + 1, 100, 100);
  EXPECT_EQ(listed.updates, 1);
  EXPECT_EQ(outside.updates, 0);
  EXPECT_EQ(outside.next_update(), 100u);
}

TEST(PollingDeadline, ComponentStateHidesArmedBit) {
  TestPoller poller(1000);
  poller.arm_at(100);
  EXPECT_NE(poller.raw_state() & COMPONENT_POLLER_ARMED, 0);
  // Still compares equal to the state constants
  EXPECT_EQ(poller.get_component_state(), COMPONENT_STATE_CONSTRUCTION);
}

TEST(PollingDeadline, NextPollInCoversArmedDeadline) {
  TestPoller poller(1000);
  const uint32_t now = millis();
  // An empty walk leaves the deadline at its far default
  TestPoller::run_all(nullptr, nullptr, now, now);
  EXPECT_EQ(App.next_poll_in(now), static_cast<uint32_t>(std::numeric_limits<int32_t>::max()));
  poller.arm_at(now + 300);
  EXPECT_EQ(App.next_poll_in(now), 300u);
  poller.arm_at(now);
  EXPECT_EQ(App.next_poll_in(now), 0u);
}

TEST(PollingDeadline, DueByLeavesLaterPollsForAfterTheScheduler) {
  TestPoller early(1000);
  TestPoller late(1000);
  early.arm_at(100);
  late.arm_at(200);
  PollingComponent *list[] = {&early, &late};
  // A scheduler item due at 150 runs between the two
  TestPoller::run_all(list, list + 2, 300, 150);
  EXPECT_EQ(early.updates, 1);
  EXPECT_EQ(early.next_update(), 1300u);
  EXPECT_EQ(late.updates, 0);
  EXPECT_EQ(App.next_poll_in(300), 0u);
  TestPoller::run_all(list, list + 2, 300, 300);
  EXPECT_EQ(late.updates, 1);
}

TEST(PollingDeadline, FirstDueAtIsWhenTheFirstDueItemBecameDue) {
  Scheduler scheduler;
  TestPoller owner(1000);
  scheduler.set_timeout(&owner, 1U, 60000, []() {});
  scheduler.process_to_add();
  const uint32_t before = millis();
  EXPECT_EQ(scheduler.first_due_at(before), before);
  scheduler.cancel_timeout(&owner, 1U);

  const uint32_t start = millis();
  scheduler.set_timeout(&owner, 2U, 10, []() {});
  scheduler.process_to_add();
  std::this_thread::sleep_for(std::chrono::milliseconds(30));
  const uint32_t now = millis();
  const uint32_t due = scheduler.first_due_at(now);
  // The scheduler reads its own clock, which may have ticked once past now
  EXPECT_GE(due - start, 9u);
  EXPECT_LT(due - start, now - start);
  scheduler.cancel_timeout(&owner, 2U);
}

}  // namespace esphome::core::testing
