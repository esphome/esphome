#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/gpio/switch/gpio_switch.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::gpio::testing {

static constexpr uint32_t WAIT_MS = 500;

class RecordingPin : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  gpio::Flags get_flags() const override { return gpio::FLAG_OUTPUT; }
  bool digital_read() override { return this->level; }
  void digital_write(bool value) override {
    this->level = value;
    this->written.push_back(value);
  }

  bool level{false};
  std::vector<bool> written;
};

static void run_scheduler_after(uint32_t ms) {
  delay(ms);
  App.scheduler.call(millis());
}

// Every member shares one table that lists the member itself too, as the generated code does
class GPIOSwitchInterlock : public ::testing::Test {
 protected:
  void SetUp() override {
    GPIOSwitch *const switches[] = {&this->a_, &this->b_, &this->c_};
    RecordingPin *const pins[] = {&this->pin_a_, &this->pin_b_, &this->pin_c_};
    for (size_t i = 0; i < 3; i++) {
      switches[i]->set_pin(pins[i]);
      switches[i]->set_interlock(this->group_, 3);
      switches[i]->set_interlock_wait_time(WAIT_MS);
    }
  }
  void TearDown() override {
    for (auto *sw : this->group_)
      sw->turn_off();
  }

  GPIOSwitch a_, b_, c_;
  RecordingPin pin_a_, pin_b_, pin_c_;
  switch_::Switch *const group_[3] = {&a_, &b_, &c_};
};

TEST_F(GPIOSwitchInterlock, TurnsOnAfterTheWait) {
  this->a_.turn_on();
  this->b_.turn_on();
  EXPECT_FALSE(this->pin_a_.level);
  run_scheduler_after(WAIT_MS / 2);
  EXPECT_FALSE(this->pin_b_.level);
  run_scheduler_after(WAIT_MS);
  EXPECT_FALSE(this->pin_a_.level);
  EXPECT_TRUE(this->pin_b_.level);
}

TEST_F(GPIOSwitchInterlock, SwitchTurnedOnAgainDuringTheWaitStaysOn) {
  this->a_.turn_on();
  this->b_.turn_on();
  run_scheduler_after(WAIT_MS / 2);
  this->a_.turn_on();
  for (int i = 0; i < 4; i++) {
    run_scheduler_after(WAIT_MS);
    EXPECT_TRUE(this->a_.state);
    EXPECT_TRUE(this->pin_a_.level);
  }
  EXPECT_TRUE(this->pin_b_.written.empty());
}

TEST_F(GPIOSwitchInterlock, SwitchWithoutAWaitCancelsTheWaitOfAnother) {
  this->c_.set_interlock_wait_time(0);
  this->a_.turn_on();
  this->b_.turn_on();
  run_scheduler_after(WAIT_MS / 2);
  this->c_.turn_on();
  for (int i = 0; i < 4; i++) {
    run_scheduler_after(WAIT_MS);
    EXPECT_TRUE(this->pin_c_.level);
  }
  EXPECT_TRUE(this->pin_b_.written.empty());
}

// The wait must end for good, not come back once the switch that ended it is off
TEST_F(GPIOSwitchInterlock, CancelledSwitchStaysOffAfterTheLastIsTurnedOff) {
  this->a_.turn_on();
  this->b_.turn_on();
  this->a_.turn_on();
  this->a_.turn_off();
  run_scheduler_after(2 * WAIT_MS);
  EXPECT_FALSE(this->pin_a_.level);
  EXPECT_TRUE(this->pin_b_.written.empty());
}

TEST_F(GPIOSwitchInterlock, InvertedSwitchesKeepTheLastCommand) {
  this->a_.set_inverted(true);
  this->b_.set_inverted(true);
  this->a_.turn_on();
  this->b_.turn_on();
  EXPECT_TRUE(this->pin_a_.level);
  this->a_.turn_on();
  run_scheduler_after(2 * WAIT_MS);
  EXPECT_TRUE(this->a_.state);
  EXPECT_FALSE(this->pin_a_.level);
  EXPECT_TRUE(this->pin_b_.written.empty());
}

TEST_F(GPIOSwitchInterlock, SwitchThatFailedDuringTheWaitStaysOff) {
  this->a_.turn_on();
  this->b_.turn_on();
  run_scheduler_after(WAIT_MS / 2);
  this->b_.mark_failed();
  run_scheduler_after(2 * WAIT_MS);
  EXPECT_FALSE(this->b_.state);
  EXPECT_FALSE(this->pin_b_.level);
}

}  // namespace esphome::gpio::testing
