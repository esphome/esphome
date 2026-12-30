#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "esphome/components/cover/cover.h"
#include "esphome/core/automation.h"

namespace esphome::cover::testing {

class TestCover final : public Cover {
 public:
  CoverTraits get_traits() override {
    CoverTraits traits;
    traits.set_supports_position(true);
    traits.set_supports_tilt(true);
    return traits;
  }
  void publish(float position, CoverOperation operation, float tilt = COVER_OPEN) {
    this->position = position;
    this->current_operation = operation;
    this->tilt = tilt;
    this->publish_state(false);
  }

 protected:
  void control(const CoverCall & /*call*/) override {}
};

class CountAction final : public Action<> {
 public:
  explicit CountAction(int *count) : count_(count) {}
  void play() override { ++*this->count_; }

 protected:
  int *count_;
};

// Publishes the same position again with a new tilt, as an on_opened action might.
class RepublishAction final : public Action<> {
 public:
  explicit RepublishAction(TestCover *cover) : cover_(cover) {}
  void play() override { this->cover_->publish(this->cover_->position, this->cover_->current_operation, 0.5f); }

 protected:
  TestCover *cover_;
};

// Publishes a new operation at the same position, as cover.template.publish in an on_opened action might.
class PublishOperationAction final : public Action<> {
 public:
  PublishOperationAction(TestCover *cover, CoverOperation operation) : cover_(cover), operation_(operation) {}
  void play() override { this->cover_->publish(this->cover_->position, this->operation_); }

 protected:
  TestCover *cover_;
  CoverOperation operation_;
};

struct Fired {
  int opened{0};
  int closed{0};
  int opening{0};
  int closing{0};
  int idle{0};
};

// The states in the order codegen runs their automations: on_opened, on_closed, on_closing, on_opening, on_idle
enum CoverStateIndex : uint8_t { STATE_OPENED, STATE_CLOSED, STATE_CLOSING, STATE_OPENING, STATE_IDLE, STATE_COUNT };

static bool in_state(const Cover &cover, uint8_t state) {
  switch (state) {
    case STATE_OPENED:
      return cover.position == COVER_OPEN;
    case STATE_CLOSED:
      return cover.position == COVER_CLOSED;
    case STATE_CLOSING:
      return cover.current_operation == COVER_OPERATION_CLOSING;
    case STATE_OPENING:
      return cover.current_operation == COVER_OPERATION_OPENING;
    default:
      return cover.current_operation == COVER_OPERATION_IDLE;
  }
}

// The callback codegen emits for a cover's state automations. Each state's watched value keeps one previous
// value, zero-initialized and stored before any automation runs; an automation runs on entering its state.
class StateAutomations {
 public:
  explicit StateAutomations(Cover *cover) : cover_(cover) {
    cover->add_on_state_callback([this]() { this->run_(); });
  }
  StateAutomations(const StateAutomations &) = delete;
  StateAutomations &operator=(const StateAutomations &) = delete;

  void attach(uint8_t state, Action<> *action) {
    auto &automation = this->automations_[state].emplace_back(std::make_unique<Automation<>>());
    automation->add_action(action);
  }
  void count(uint8_t state, int *counter) {
    this->attach(state, new CountAction(counter));  // NOLINT(cppcoreguidelines-owning-memory)
  }

 protected:
  void run_() {
    std::array<bool, STATE_COUNT> was{};
    std::array<bool, STATE_COUNT> now{};
    for (uint8_t state = 0; state < STATE_COUNT; state++) {
      was[state] = this->last_[state];
      now[state] = in_state(*this->cover_, state);
      this->last_[state] = now[state];
    }
    for (uint8_t state = 0; state < STATE_COUNT; state++) {
      for (auto &automation : this->automations_[state]) {
        // A publish from an earlier automation already ran this edge in its own call
        if (this->last_[state] == now[state] && now[state] && !was[state])
          automation->trigger();
      }
    }
  }

  Cover *cover_;
  std::array<std::vector<std::unique_ptr<Automation<>>>, STATE_COUNT> automations_;
  std::array<bool, STATE_COUNT> last_{};
};

class CoverTriggersTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->automations_.count(STATE_OPENED, &this->fired_.opened);
    this->automations_.count(STATE_CLOSED, &this->fired_.closed);
    this->automations_.count(STATE_OPENING, &this->fired_.opening);
    this->automations_.count(STATE_CLOSING, &this->fired_.closing);
    this->automations_.count(STATE_IDLE, &this->fired_.idle);
  }

  TestCover cover_;
  StateAutomations automations_{&this->cover_};
  Fired fired_;
};

TEST_F(CoverTriggersTest, FirstPublishOpenFiresOpenedAndIdle) {
  this->cover_.publish(COVER_OPEN, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->fired_.opened, 1);
  EXPECT_EQ(this->fired_.closed, 0);
  EXPECT_EQ(this->fired_.idle, 1);
  EXPECT_EQ(this->fired_.opening, 0);
  EXPECT_EQ(this->fired_.closing, 0);
}

TEST_F(CoverTriggersTest, FirstPublishClosedFiresClosed) {
  this->cover_.publish(COVER_CLOSED, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->fired_.opened, 0);
  EXPECT_EQ(this->fired_.closed, 1);
  EXPECT_EQ(this->fired_.idle, 1);
}

TEST_F(CoverTriggersTest, FirstPublishBetweenFiresOnlyOperation) {
  this->cover_.publish(0.5f, COVER_OPERATION_OPENING);
  EXPECT_EQ(this->fired_.opened, 0);
  EXPECT_EQ(this->fired_.closed, 0);
  EXPECT_EQ(this->fired_.opening, 1);
  EXPECT_EQ(this->fired_.idle, 0);
}

TEST_F(CoverTriggersTest, RepeatedPublishDoesNotRefire) {
  this->cover_.publish(COVER_OPEN, COVER_OPERATION_IDLE);
  this->cover_.publish(COVER_OPEN, COVER_OPERATION_IDLE);
  this->cover_.publish(COVER_OPEN, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->fired_.opened, 1);
  EXPECT_EQ(this->fired_.idle, 1);

  this->cover_.publish(0.4f, COVER_OPERATION_CLOSING);
  this->cover_.publish(0.3f, COVER_OPERATION_CLOSING);
  this->cover_.publish(0.2f, COVER_OPERATION_CLOSING);
  EXPECT_EQ(this->fired_.closing, 1);
}

TEST_F(CoverTriggersTest, TiltOnlyChangesDoNotFire) {
  this->cover_.publish(COVER_CLOSED, COVER_OPERATION_IDLE, 0.0f);
  this->cover_.publish(COVER_CLOSED, COVER_OPERATION_IDLE, 0.5f);
  this->cover_.publish(COVER_CLOSED, COVER_OPERATION_IDLE, 1.0f);
  EXPECT_EQ(this->fired_.closed, 1);
  EXPECT_EQ(this->fired_.opened, 0);
  EXPECT_EQ(this->fired_.idle, 1);
}

TEST_F(CoverTriggersTest, FullCycleFiresEachEdgeOnce) {
  this->cover_.publish(COVER_CLOSED, COVER_OPERATION_IDLE);
  this->cover_.publish(0.1f, COVER_OPERATION_OPENING);
  this->cover_.publish(0.6f, COVER_OPERATION_OPENING);
  this->cover_.publish(COVER_OPEN, COVER_OPERATION_IDLE);
  this->cover_.publish(0.7f, COVER_OPERATION_CLOSING);
  this->cover_.publish(COVER_CLOSED, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->fired_.closed, 2);
  EXPECT_EQ(this->fired_.opened, 1);
  EXPECT_EQ(this->fired_.opening, 1);
  EXPECT_EQ(this->fired_.closing, 1);
  EXPECT_EQ(this->fired_.idle, 3);
}

TEST_F(CoverTriggersTest, ReachingEndWhileStillMovingFiresPosition) {
  this->cover_.publish(0.5f, COVER_OPERATION_OPENING);
  this->cover_.publish(COVER_OPEN, COVER_OPERATION_OPENING);
  EXPECT_EQ(this->fired_.opened, 1);
  this->cover_.publish(COVER_OPEN, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->fired_.opened, 1);
  EXPECT_EQ(this->fired_.idle, 1);
  EXPECT_EQ(this->fired_.opening, 1);
}

TEST_F(CoverTriggersTest, OperationChangeWithoutPositionChange) {
  this->cover_.publish(COVER_CLOSED, COVER_OPERATION_IDLE);
  this->cover_.publish(COVER_CLOSED, COVER_OPERATION_OPENING);
  this->cover_.publish(COVER_CLOSED, COVER_OPERATION_IDLE);
  this->cover_.publish(COVER_CLOSED, COVER_OPERATION_OPENING);
  EXPECT_EQ(this->fired_.closed, 1);
  EXPECT_EQ(this->fired_.opening, 2);
  EXPECT_EQ(this->fired_.idle, 2);
}

TEST_F(CoverTriggersTest, DirectOpenToClosedFiresClosed) {
  this->cover_.publish(COVER_OPEN, COVER_OPERATION_IDLE);
  this->cover_.publish(COVER_CLOSED, COVER_OPERATION_IDLE);
  this->cover_.publish(COVER_OPEN, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->fired_.opened, 2);
  EXPECT_EQ(this->fired_.closed, 1);
  EXPECT_EQ(this->fired_.idle, 1);
}

TEST_F(CoverTriggersTest, OutOfRangePositionIsClampedToEnd) {
  this->cover_.publish(0.5f, COVER_OPERATION_IDLE);
  this->cover_.publish(1.5f, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->fired_.opened, 1);
  this->cover_.publish(-0.5f, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->fired_.closed, 1);
}

TEST_F(CoverTriggersTest, UnknownPositionDoesNotFire) {
  this->cover_.publish(NAN, COVER_OPERATION_IDLE);
  this->cover_.publish(NAN, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->fired_.opened, 0);
  EXPECT_EQ(this->fired_.closed, 0);
  this->cover_.publish(COVER_OPEN, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->fired_.opened, 1);
}

TEST_F(CoverTriggersTest, PublishFromTriggerDoesNotRefire) {
  this->automations_.attach(STATE_OPENED,
                            new RepublishAction(&this->cover_));  // NOLINT(cppcoreguidelines-owning-memory)
  this->cover_.publish(COVER_OPEN, COVER_OPERATION_IDLE);
  EXPECT_EQ(this->fired_.opened, 1);
  EXPECT_EQ(this->fired_.idle, 1);
  EXPECT_EQ(this->cover_.tilt, 0.5f);
}

// An operation republished from its own trigger fires that trigger once.
TEST_F(CoverTriggersTest, OperationPublishFromTriggerDoesNotRefire) {
  this->automations_.attach(STATE_OPENING,
                            new RepublishAction(&this->cover_));  // NOLINT(cppcoreguidelines-owning-memory)
  this->cover_.publish(0.5f, COVER_OPERATION_OPENING);
  EXPECT_EQ(this->fired_.opening, 1);
  EXPECT_EQ(this->cover_.tilt, 0.5f);
}

class RecordAction final : public Action<> {
 public:
  RecordAction(std::string *log, char name) : log_(log), name_(name) {}
  void play() override { this->log_->push_back(this->name_); }

 protected:
  std::string *log_;
  char name_;
};

// Codegen runs the automations in this order: on_opened, on_closed, on_closing, on_opening, on_idle.
TEST(CoverTriggerOrderTest, FiresInStateOrder) {
  TestCover cover;
  StateAutomations automations(&cover);
  std::string log;
  automations.attach(STATE_IDLE, new RecordAction(&log, 'i'));     // NOLINT(cppcoreguidelines-owning-memory)
  automations.attach(STATE_OPENING, new RecordAction(&log, 'O'));  // NOLINT(cppcoreguidelines-owning-memory)
  automations.attach(STATE_CLOSING, new RecordAction(&log, 'C'));  // NOLINT(cppcoreguidelines-owning-memory)
  automations.attach(STATE_CLOSED, new RecordAction(&log, 'c'));   // NOLINT(cppcoreguidelines-owning-memory)
  automations.attach(STATE_OPENED, new RecordAction(&log, 'o'));   // NOLINT(cppcoreguidelines-owning-memory)
  cover.publish(COVER_OPEN, COVER_OPERATION_OPENING);
  cover.publish(COVER_CLOSED, COVER_OPERATION_IDLE);
  cover.publish(0.5f, COVER_OPERATION_CLOSING);
  EXPECT_EQ(log, "oOciC");
}

// A publish from an action runs only the edges it makes; the outer publish's on_idle runs after it returns.
TEST(CoverTriggerOrderTest, PublishFromTriggerLeavesOuterEdgesToTheOuterCall) {
  TestCover cover;
  StateAutomations automations(&cover);
  std::string log;
  automations.attach(STATE_OPENED, new RecordAction(&log, 'o'));  // NOLINT(cppcoreguidelines-owning-memory)
  automations.attach(STATE_OPENED, new RepublishAction(&cover));  // NOLINT(cppcoreguidelines-owning-memory)
  automations.attach(STATE_IDLE, new RecordAction(&log, 'i'));    // NOLINT(cppcoreguidelines-owning-memory)
  cover.add_on_state_callback([&log]() { log.push_back('x'); });
  cover.publish(COVER_OPEN, COVER_OPERATION_IDLE);
  EXPECT_EQ(log, "oxix");
}

// on_idle never runs for the IDLE that an on_opened action replaced.
TEST(CoverNestedPublishTest, OperationPublishedFromTriggerReplacesOuterOperation) {
  TestCover cover;
  StateAutomations automations(&cover);
  Fired fired;
  automations.attach(STATE_OPENED, new PublishOperationAction(
                                       &cover, COVER_OPERATION_CLOSING));  // NOLINT(cppcoreguidelines-owning-memory)
  automations.count(STATE_CLOSING, &fired.closing);
  automations.count(STATE_IDLE, &fired.idle);
  cover.publish(COVER_OPEN, COVER_OPERATION_IDLE);
  EXPECT_EQ(fired.closing, 1);
  EXPECT_EQ(fired.idle, 0);
  EXPECT_EQ(cover.current_operation, COVER_OPERATION_CLOSING);
}

}  // namespace esphome::cover::testing
