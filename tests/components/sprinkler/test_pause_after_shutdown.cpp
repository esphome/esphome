#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <thread>

#include "esphome/components/sprinkler/sprinkler.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::sprinkler::testing {

class TestValveSwitch : public switch_::Switch {
 protected:
  void write_state(bool state) override { this->publish_state(state); }
};

class SprinklerPauseTest : public ::testing::Test {
 protected:
  void SetUp() override {
    for (size_t i = 0; i < this->valve_sw_.size(); i++) {
      this->controller_.add_valve(&this->controller_sw_[i]);
      this->controller_.configure_valve_switch(i, &this->valve_sw_[i], 600);
    }
  }

  // Leave no timer behind that points at this fixture.
  void TearDown() override {
    this->controller_.shutdown(true);
    this->wait_for_idle_();
  }

  // Let the controller's stopping timer expire so it returns to idle.
  void wait_for_idle_() {
    const uint32_t start = millis();
    while (millis() - start < 1500) {
      App.scheduler.call(millis());
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
  }

  std::array<SprinklerValve, 2> valves_{};
  Sprinkler controller_{"test", this->valves_};
  std::array<SprinklerControllerSwitch, 2> controller_sw_{};
  std::array<TestValveSwitch, 2> valve_sw_{};
};

// esphome/issues#5996: pause, shutdown, start again, pause again
TEST_F(SprinklerPauseTest, PauseWorksAfterShutdownWhilePaused) {
  this->controller_.start_full_cycle();
  ASSERT_EQ(this->controller_.active_valve(), optional<size_t>(0));
  ASSERT_TRUE(this->valve_sw_[0].state);

  this->controller_.pause();
  EXPECT_EQ(this->controller_.paused_valve(), optional<size_t>(0));
  EXPECT_FALSE(this->valve_sw_[0].state);

  this->controller_.shutdown();
  this->wait_for_idle_();

  this->controller_.start_full_cycle();
  ASSERT_EQ(this->controller_.active_valve(), optional<size_t>(0));
  ASSERT_TRUE(this->valve_sw_[0].state);
  // A new cycle has started, so the earlier pause no longer applies
  EXPECT_FALSE(this->controller_.paused_valve().has_value());

  this->controller_.pause();
  EXPECT_EQ(this->controller_.paused_valve(), optional<size_t>(0));
  EXPECT_FALSE(this->valve_sw_[0].state);
}

TEST_F(SprinklerPauseTest, StartSingleValveDropsEarlierPause) {
  this->controller_.start_full_cycle();
  this->controller_.pause();
  ASSERT_EQ(this->controller_.paused_valve(), optional<size_t>(0));
  this->wait_for_idle_();

  this->controller_.start_single_valve(1);
  ASSERT_EQ(this->controller_.active_valve(), optional<size_t>(1));
  EXPECT_FALSE(this->controller_.paused_valve().has_value());

  this->controller_.pause();
  EXPECT_EQ(this->controller_.paused_valve(), optional<size_t>(1));
  EXPECT_FALSE(this->valve_sw_[1].state);
}

TEST_F(SprinklerPauseTest, ResumeStillContinuesPausedValve) {
  this->controller_.start_full_cycle();
  this->controller_.pause();
  ASSERT_EQ(this->controller_.paused_valve(), optional<size_t>(0));
  this->wait_for_idle_();

  this->controller_.resume_or_start_full_cycle();
  EXPECT_EQ(this->controller_.active_valve(), optional<size_t>(0));
  EXPECT_TRUE(this->valve_sw_[0].state);
  EXPECT_FALSE(this->controller_.paused_valve().has_value());
}

}  // namespace esphome::sprinkler::testing
