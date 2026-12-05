#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <limits>

#include "esphome/core/application.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"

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

  // Walks only this poller, as Application walks its component list
  uint32_t run(uint32_t now) {
    Component *list[] = {this};
    return run_due_polls(list, list + 1, now);
  }
  static uint32_t run_all(Component *const *first, Component *const *last, uint32_t now) {
    return run_due_polls(first, last, now);
  }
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
    poller.start_poller();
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
  poller.start_poller();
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
    poller.start_poller();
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
  poller.start_poller();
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

static constexpr uint32_t MAX_DEADLINE_INTERVAL = std::numeric_limits<int32_t>::max();

TEST(PollingDeadline, NeverStaysDisarmed) {
  TestPoller poller(SCHEDULER_DONT_RUN);
  poller.start_poller();
  EXPECT_FALSE(poller.armed());
}

TEST(PollingDeadline, RestartWithNeverDisarms) {
  TestPoller poller(1000);
  poller.start_poller();
  ASSERT_TRUE(poller.armed());
  poller.set_update_interval(SCHEDULER_DONT_RUN);
  poller.start_poller();
  EXPECT_FALSE(poller.armed());
}

TEST(PollingDeadline, LongIntervalStaysArmed) {
  TestPoller poller(MAX_DEADLINE_INTERVAL + 1);
  poller.start_poller();
  EXPECT_TRUE(poller.armed());
}

TEST(PollingDeadline, DueRunWithNeverDisarms) {
  TestPoller poller(1000);
  poller.arm_at(100);
  poller.set_update_interval(SCHEDULER_DONT_RUN);
  poller.run(100);
  EXPECT_EQ(poller.updates, 1);
  EXPECT_FALSE(poller.armed());
  poller.run(200);
  EXPECT_EQ(poller.updates, 1);
}

TEST(PollingDeadline, DueRunClampsLongIntervalToInt32Max) {
  TestPoller poller(1000);
  poller.arm_at(100);
  poller.set_update_interval(MAX_DEADLINE_INTERVAL + 1);
  poller.run(100);
  EXPECT_EQ(poller.updates, 1);
  EXPECT_TRUE(poller.armed());
  EXPECT_EQ(poller.next_update(), 100 + MAX_DEADLINE_INTERVAL);
}

// A plain registered component that would reach update() if the walk took it for a poller
class PlainComponent : public Component {};

TEST(PollingDeadline, WalkSkipsPlainComponentsAndStoppedPollers) {
  TestPoller due(1000);
  TestPoller later(1000);
  TestPoller stopped(1000);
  PlainComponent plain;
  due.arm_at(100);
  later.arm_at(900);
  Component *list[] = {&plain, &due, &later, &stopped};
  TestPoller::run_all(list, list + 4, 100);
  EXPECT_EQ(due.updates, 1);
  EXPECT_EQ(later.updates, 0);
  EXPECT_EQ(stopped.updates, 0);
  EXPECT_EQ(App.next_poll_in(100), 800u);
}

// PollingComponent as a second base, as in template_::TemplateNumber, so its Component is offset
struct OtherBase {
  virtual ~OtherBase() = default;
  int value{0};
};
struct SecondBasePoller : OtherBase, TestPoller {
  SecondBasePoller() : TestPoller(1000) {}
};

TEST(PollingDeadline, WalkReachesPollerBehindAnotherBase) {
  SecondBasePoller poller;
  PlainComponent plain;
  poller.arm_at(100);
  Component *list[] = {&plain, &poller, &plain};
  TestPoller::run_all(list, list + 3, 100);
  EXPECT_EQ(poller.updates, 1);
  EXPECT_EQ(poller.next_update(), 1100u);
}

TEST(PollingDeadline, ComponentStateHidesPollerBits) {
  TestPoller poller(1000);
  EXPECT_NE(poller.raw_state() & COMPONENT_IS_POLLER, 0);
  EXPECT_EQ(PlainComponent().get_component_state() & COMPONENT_IS_POLLER, 0);
  poller.arm_at(100);
  EXPECT_NE(poller.raw_state() & COMPONENT_POLLER_ARMED, 0);
  // Still compares equal to the state constants
  EXPECT_EQ(poller.get_component_state(), COMPONENT_STATE_CONSTRUCTION);
}

TEST(PollingDeadline, NextPollInCoversArmedDeadline) {
  TestPoller poller(1000);
  const uint32_t now = millis();
  // An empty walk leaves the deadline at its far default
  TestPoller::run_all(nullptr, nullptr, now);
  EXPECT_EQ(App.next_poll_in(now), static_cast<uint32_t>(std::numeric_limits<int32_t>::max()));
  poller.arm_at(now + 300);
  EXPECT_EQ(App.next_poll_in(now), 300u);
  poller.arm_at(now);
  EXPECT_EQ(App.next_poll_in(now), 0u);
}

}  // namespace esphome::core::testing
