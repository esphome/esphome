#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <limits>
#include <utility>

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

  // Walks only this poller, as Application walks the codegen poller table
  uint32_t run(uint32_t now) {
    PollingComponent *list[] = {this};
    return run_due_polls(list, list + 1, now);
  }
  static uint32_t run_all(PollingComponent *const *first, PollingComponent *const *last, uint32_t now) {
    return run_due_polls(first, last, now);
  }
  // start_poller() as for a poller in the codegen table; test pollers are not in it
  void start() { this->start_poller_(true); }
  void arm_at(uint32_t deadline) { this->arm_poller_(deadline); }
  uint32_t next_update() const { return this->next_update_; }
  bool armed() const { return this->is_poller_armed_(); }
  uint8_t raw_state() const { return this->component_state_; }
  // Whether the scheduler held a POLLING_UPDATE interval for this poller; removes it
  bool take_scheduler_interval() { return this->cancel_interval(InternalSchedulerID::POLLING_UPDATE); }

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
  EXPECT_FALSE(poller.take_scheduler_interval());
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

static constexpr uint32_t MAX_DEADLINE_INTERVAL = std::numeric_limits<int32_t>::max();

TEST(PollingDeadline, ListedNeverStaysDisarmedOffScheduler) {
  TestPoller poller(SCHEDULER_DONT_RUN);
  poller.start();
  EXPECT_FALSE(poller.armed());
  EXPECT_FALSE(poller.take_scheduler_interval());
}

TEST(PollingDeadline, RestartWithNeverDisarms) {
  TestPoller poller(1000);
  poller.start();
  ASSERT_TRUE(poller.armed());
  poller.set_update_interval(SCHEDULER_DONT_RUN);
  poller.start();
  EXPECT_FALSE(poller.armed());
  EXPECT_FALSE(poller.take_scheduler_interval());
}

TEST(PollingDeadline, ListedLongIntervalIsClampedOffScheduler) {
  TestPoller poller(MAX_DEADLINE_INTERVAL + 1);
  poller.start();
  EXPECT_TRUE(poller.armed());
  EXPECT_FALSE(poller.take_scheduler_interval());
}

TEST(PollingDeadline, DueRunWithNeverDisarms) {
  TestPoller poller(1000);
  poller.arm_at(100);
  poller.set_update_interval(SCHEDULER_DONT_RUN);
  poller.run(100);
  EXPECT_EQ(poller.updates, 1);
  EXPECT_FALSE(poller.armed());
  EXPECT_FALSE(poller.take_scheduler_interval());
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
  EXPECT_FALSE(poller.take_scheduler_interval());
}

TEST(PollingDeadline, PollerOutsideTheTableStaysOnScheduler) {
  // Codegen lists only the pollers it registers; one made at run time keeps the scheduler interval
  TestPoller poller(1000);
  poller.start_poller();
  EXPECT_FALSE(poller.armed());
  EXPECT_TRUE(poller.take_scheduler_interval());
}

TEST(PollingDeadline, UnlistedLongIntervalStaysOnScheduler) {
  TestPoller poller(MAX_DEADLINE_INTERVAL + 1);
  poller.start_poller();
  EXPECT_FALSE(poller.armed());
  EXPECT_TRUE(poller.take_scheduler_interval());
}

TEST(PollingDeadline, WalkSkipsUnarmedAndNull) {
  TestPoller due(1000);
  TestPoller later(1000);
  TestPoller stopped(1000);
  due.arm_at(100);
  later.arm_at(900);
  // nullptr is the entry of a class that only Python declares as a PollingComponent
  PollingComponent *list[] = {&due, nullptr, &later, &stopped};
  TestPoller::run_all(list, list + 4, 100);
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
  TestPoller::run_all(list, list + 1, 100);
  EXPECT_EQ(listed.updates, 1);
  EXPECT_EQ(outside.updates, 0);
  EXPECT_EQ(outside.next_update(), 100u);
}

// Reaches Application's poller limit, which only the generated setup() sets
class AppPollerLimit : public Application {
 public:
  static uint32_t run(PollingComponent *const *list, poller_count_t limit, uint32_t now) {
    poller_count_t Application::*field = &AppPollerLimit::poller_limit_;
    const poller_count_t saved = std::exchange(App.*field, limit);
    now = (App.*(&AppPollerLimit::run_poller_list_))(list, now);
    App.*field = saved;
    return now;
  }
};

TEST(PollingDeadline, WalkStopsAtPollerLimit) {
  TestPoller first(1000);
  TestPoller second(1000);
  first.arm_at(100);
  second.arm_at(100);
  PollingComponent *list[] = {&first, &second};
  AppPollerLimit::run(list, 1, 100);
  EXPECT_EQ(first.updates, 1);
  EXPECT_EQ(second.updates, 0);
  // Safe mode with no poller constructed before its return walks nothing
  AppPollerLimit::run(list, 0, 2000);
  EXPECT_EQ(first.updates, 1);
  EXPECT_EQ(second.updates, 0);
  AppPollerLimit::run(list, 2, 2000);
  EXPECT_EQ(first.updates, 2);
  EXPECT_EQ(second.updates, 1);
}

// PollingComponent as a second base, as in template_::TemplateNumber, so its address is offset
struct OtherBase {
  virtual ~OtherBase() = default;
  int value{0};
};
struct SecondBasePoller : OtherBase, TestPoller {};
// NOLINTBEGIN(cppcoreguidelines-avoid-non-const-global-variables,fuchsia-virtual-inheritance)
alignas(SecondBasePoller) static unsigned char second_base_storage[sizeof(SecondBasePoller)];
alignas(Component) static unsigned char plain_storage[sizeof(Component)];
struct VirtualBasePoller : virtual PollingComponent {
  void update() override {}
};
alignas(VirtualBasePoller) static unsigned char virtual_base_storage[sizeof(VirtualBasePoller)];
// NOLINTEND(cppcoreguidelines-avoid-non-const-global-variables,fuchsia-virtual-inheritance)

TEST(PollingDeadline, PollerEntryKeepsBaseOffsetAndDropsNonPollers) {
  auto *object = reinterpret_cast<SecondBasePoller *>(second_base_storage);
  EXPECT_EQ((app_lists::POLLER_ENTRY<SecondBasePoller, second_base_storage>), static_cast<PollingComponent *>(object));
  EXPECT_NE(static_cast<void *>(app_lists::POLLER_ENTRY<SecondBasePoller, second_base_storage>),
            static_cast<void *>(second_base_storage));
  EXPECT_EQ((app_lists::POLLER_ENTRY<Component, plain_storage>), nullptr);
  EXPECT_EQ((app_lists::POLLER_ENTRY<VirtualBasePoller, virtual_base_storage>), nullptr);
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
  TestPoller::run_all(nullptr, nullptr, now);
  EXPECT_EQ(App.next_poll_in(now), static_cast<uint32_t>(std::numeric_limits<int32_t>::max()));
  poller.arm_at(now + 300);
  EXPECT_EQ(App.next_poll_in(now), 300u);
  poller.arm_at(now);
  EXPECT_EQ(App.next_poll_in(now), 0u);
}

}  // namespace esphome::core::testing
