#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include "esphome/components/text_sensor/filter.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/application.h"

namespace esphome::text_sensor::testing {

static_assert(!HasLoopOverride<TimeoutFilterLast>::value);
static_assert(!HasLoopOverride<TimeoutFilterConfigured>::value);
static_assert(!HasLoopOverride<TimeoutThrottleFilter>::value);

/// Runs the filter's poll deadline the way App's poll walk does
template<typename F> class Driven : public F {
 public:
  using F::F;
  static void run_all(Component *const *first, Component *const *last, uint32_t now) {
    PollingComponent::run_due_polls(first, last, now);
  }
  void run(uint32_t now) {
    Component *list[] = {this};
    run_all(list, list + 1, now);
  }
  uint32_t deadline() const { return this->next_update_; }
  bool armed() const { return this->is_poller_armed_(); }
};

class TextFilterTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sensor_.add_on_state_callback([this](const std::string &state) { this->seen_.push_back(state); });
  }
  void publish_at_(uint32_t now, const char *value) {
    LoopBlockingGuard guard{nullptr, nullptr, now};
    this->sensor_.publish_state(value);
  }
  TextSensor sensor_;
  std::vector<std::string> seen_;
};

static constexpr const char *PRIORITIZED[] = {"NA", nullptr};

TEST_F(TextFilterTest, ThrottleDropsValuesInsideThePeriod) {
  ThrottleFilter throttle(1000);
  this->sensor_.add_filter(&throttle);
  this->publish_at_(1000, "a");
  this->publish_at_(1500, "b");
  this->publish_at_(2000, "c");
  EXPECT_EQ(this->seen_, (std::vector<std::string>{"a", "c"}));
}

TEST_F(TextFilterTest, PrioritizedValuePassesAtOnce) {
  ThrottleWithPriorityFilter throttle(1000, PRIORITIZED);
  this->sensor_.add_filter(&throttle);
  this->publish_at_(1000, "a");
  this->publish_at_(1100, "NA");
  this->publish_at_(1200, "b");
  this->publish_at_(2100, "c");
  EXPECT_EQ(this->seen_, (std::vector<std::string>{"a", "NA", "c"}));
}

TEST_F(TextFilterTest, TimeoutRearmsOnEachValueAndFiresOnce) {
  Driven<TimeoutFilterLast> timeout(1000);
  this->sensor_.add_filter(&timeout);
  this->publish_at_(1000, "a");
  this->publish_at_(1800, "b");
  EXPECT_EQ(timeout.deadline(), 2800u);
  timeout.run(2799);
  EXPECT_EQ(this->seen_, (std::vector<std::string>{"a", "b"}));
  EXPECT_TRUE(timeout.armed());
  timeout.run(2800);
  EXPECT_EQ(this->seen_, (std::vector<std::string>{"a", "b", "b"}));
  EXPECT_FALSE(timeout.armed());
  timeout.run(9000);
  EXPECT_EQ(this->seen_.size(), 3u);
}

TEST_F(TextFilterTest, TimeoutNotArmedAtBoot) {
  Driven<TimeoutFilterLast> timeout(1000);
  this->sensor_.add_filter(&timeout);
  timeout.call_setup();
  EXPECT_FALSE(timeout.armed());
  timeout.run(9000);
  EXPECT_TRUE(this->seen_.empty());
}

// stop_poller() must run before sending, so a value published from the timeout's own send re-arms the filter
TEST_F(TextFilterTest, TimeoutValuePublishedDuringExpiryRearms) {
  Driven<TimeoutFilterConfigured> timeout(1000, "Offline");
  this->sensor_.add_filter(&timeout);
  this->sensor_.add_on_state_callback([this](const std::string &state) {
    if (state == "Offline")
      this->sensor_.publish_state("back");
  });
  this->publish_at_(1000, "a");
  timeout.run(2000);
  EXPECT_EQ(this->seen_, (std::vector<std::string>{"a", "Offline", "back"}));
  EXPECT_TRUE(timeout.armed());
  EXPECT_EQ(timeout.deadline(), 3000u);
}

TEST_F(TextFilterTest, TimeoutSendsTheConfiguredValue) {
  Driven<TimeoutFilterConfigured> timeout(1000, "Offline");
  this->sensor_.add_filter(&timeout);
  this->publish_at_(1000, "a");
  timeout.run(2000);
  EXPECT_EQ(this->seen_, (std::vector<std::string>{"a", "Offline"}));
}

TEST_F(TextFilterTest, EveryFilterRunsInOrderThenTheSensorGetsTheValue) {
  // Each step only gives this result in this order, and only if none is skipped
  AppendFilter append_b("b");
  ToUpperFilter upper;
  AppendFilter append_c("c");
  this->sensor_.add_filters({&append_b, &upper, &append_c});
  this->sensor_.publish_state("a");
  EXPECT_EQ(this->seen_, (std::vector<std::string>{"ABc"}));
}

// A timeout that is not the last filter sends its value on through the rest of the chain
TEST_F(TextFilterTest, TimeoutBeforeTheLastSendsThroughTheChain) {
  Driven<TimeoutFilterConfigured> timeout(1000, "offline");
  ToUpperFilter upper;
  this->sensor_.add_filters({&timeout, &upper});
  this->publish_at_(1000, "a");
  timeout.run(2000);
  EXPECT_EQ(this->seen_, (std::vector<std::string>{"A", "OFFLINE"}));
}

TEST_F(TextFilterTest, PublishUnfilteredWithoutFiltersIsAPublish) {
  int raw_calls = 0;
  this->sensor_.add_on_raw_state_callback([&raw_calls](const std::string &) { raw_calls++; });
  this->sensor_.publish_state_unfiltered("a");
  EXPECT_EQ(this->seen_, (std::vector<std::string>{"a"}));
  EXPECT_EQ(raw_calls, 1);
}

TEST_F(TextFilterTest, PublishUnfilteredSkipsTheFilters) {
  int raw_calls = 0;
  this->sensor_.add_on_raw_state_callback([&raw_calls](const std::string &) { raw_calls++; });
  AppendFilter append("!");
  this->sensor_.add_filter(&append);
  this->sensor_.publish_state("a");
  this->sensor_.publish_state_unfiltered("b");
  EXPECT_EQ(this->sensor_.get_raw_state(), "b");
  EXPECT_EQ(this->seen_, (std::vector<std::string>{"a!", "b"}));
  EXPECT_EQ(raw_calls, 2);
}

// A raw callback that publishes again wins: the outer call does not overwrite it with its own value
TEST_F(TextFilterTest, PublishUnfilteredKeepsValueFromRawCallback) {
  AppendFilter append("!");
  this->sensor_.add_filter(&append);
  this->sensor_.add_on_raw_state_callback([this](const std::string &state) {
    if (state == "a")
      this->sensor_.publish_state_unfiltered("b");
  });
  this->sensor_.publish_state_unfiltered("a");
  EXPECT_EQ(this->sensor_.state, "b");
  EXPECT_EQ(this->sensor_.get_raw_state(), "b");
}

// The raw state goes through the filters again, and the raw callbacks are not called
TEST_F(TextFilterTest, ReapplyFiltersSkipsRawCallbacks) {
  int raw_calls = 0;
  this->sensor_.add_on_raw_state_callback([&raw_calls](const std::string &) { raw_calls++; });
  AppendFilter append("!");
  this->sensor_.add_filter(&append);
  this->sensor_.publish_state_unfiltered("a");
  this->sensor_.reapply_filters();
  EXPECT_EQ(this->seen_, (std::vector<std::string>{"a", "a!"}));
  EXPECT_EQ(raw_calls, 1);
}

// Feeds the same values to the timeout + throttle chain and to the merged filter
template<typename T> static std::vector<std::string> run_sequence(std::initializer_list<Filter *> filters, T &timeout) {
  TextSensor sensor;
  std::vector<std::string> seen;
  sensor.add_on_state_callback([&seen](const std::string &state) { seen.push_back(state); });
  sensor.add_filters(filters);
  const auto publish_at = [&sensor](uint32_t now, const char *value) {
    LoopBlockingGuard guard{nullptr, nullptr, now};
    sensor.publish_state(value);
  };
  publish_at(1000, "a");
  publish_at(1200, "b");  // held by the throttle, sent once updates pause
  timeout.run(2200);
  publish_at(2300, "c");
  publish_at(2400, "NA");  // a priority value passes at once
  publish_at(2500, "d");
  timeout.run(3500);
  return seen;
}

TEST(TextFilterChain, CombinedTimeoutThrottleMatchesTheChain) {
  Driven<TimeoutFilterLast> timeout(1000);
  ThrottleWithPriorityFilter throttle(1000, PRIORITIZED);
  const auto chain = run_sequence({&timeout, &throttle}, timeout);
  Driven<TimeoutThrottleFilter> combined(1000, PRIORITIZED);
  EXPECT_EQ(run_sequence({&combined}, combined), chain);
  EXPECT_EQ(chain, (std::vector<std::string>{"a", "b", "NA", "d"}));
}

TEST_F(TextFilterTest, CombinedWithoutPriorityIsAPlainThrottle) {
  Driven<TimeoutThrottleFilter> combined(1000, nullptr);
  this->sensor_.add_filter(&combined);
  this->publish_at_(1000, "a");
  this->publish_at_(1300, "NA");
  combined.run(2300);
  EXPECT_EQ(this->seen_, (std::vector<std::string>{"a", "NA"}));
}

// A polled text sensor like template: its filters are registered before it
class PolledTextSensor : public TextSensor, public PollingComponent {
 public:
  explicit PolledTextSensor(uint32_t interval) : PollingComponent(interval) {}
  void update() override { this->publish_state("fresh"); }
  float get_setup_priority() const override { return setup_priority::HARDWARE; }
  void arm_at(uint32_t deadline) { this->arm_poller_(deadline); }
};

// The producer's poll due at the timeout's own deadline runs first, so the timeout re-arms instead of firing
template<typename F, typename... Args> void expect_fresh_value_on_coincident_deadline(Args... args) {
  PolledTextSensor sensor(1000);
  Driven<F> timeout(1000, args...);
  sensor.add_filter(&timeout);
  std::vector<std::string> seen;
  sensor.add_on_state_callback([&seen](const std::string &state) { seen.push_back(state); });
  {
    LoopBlockingGuard guard{nullptr, nullptr, 1000};
    sensor.publish_state("a");
  }
  // Registration order, stably sorted by setup priority as Application::setup() does
  Component *list[] = {&timeout, &sensor};
  std::stable_sort(std::begin(list), std::end(list), [](Component *a, Component *b) {
    return a->get_actual_setup_priority() > b->get_actual_setup_priority();
  });
  sensor.arm_at(timeout.deadline());
  timeout.run_all(list, std::end(list), 2000);
  EXPECT_EQ(seen, (std::vector<std::string>{"a", "fresh"}));
  EXPECT_TRUE(timeout.armed());
}

TEST(TextFilterOrder, ProducerRunsBeforeACoincidentTimeout) {
  expect_fresh_value_on_coincident_deadline<TimeoutFilterLast>();
  expect_fresh_value_on_coincident_deadline<TimeoutFilterConfigured>("Offline");
  expect_fresh_value_on_coincident_deadline<TimeoutThrottleFilter>(PRIORITIZED);
}

}  // namespace esphome::text_sensor::testing
