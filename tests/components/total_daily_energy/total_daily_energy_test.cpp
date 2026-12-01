#include <gtest/gtest.h>

#include <cmath>

#include "esphome/components/sensor/sensor.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/components/total_daily_energy/total_daily_energy.h"
#include "esphome/core/application.h"

namespace esphome::total_daily_energy::testing {

static constexpr uint32_t MS_PER_HOUR = 3600 * 1000;

// No valid time, so setup() schedules no midnight reset.
class NoTimeClock : public time::RealTimeClock {
 public:
  time_t timestamp_now() override { return 0; }
  void update() override {}
};

// Sets App.get_loop_component_start_time(); the guard leaves it set when it goes out of scope.
static void set_loop_time(uint32_t now) { LoopBlockingGuard clock(nullptr, LOG_STR("test"), now); }

class TotalDailyEnergyTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->energy_.set_parent(&this->power_);
    this->energy_.set_time(&this->clock_);
    this->energy_.set_method(TOTAL_DAILY_ENERGY_METHOD_TRAPEZOID);
    this->energy_.set_restore(false);
    set_loop_time(0);
    this->energy_.setup();
  }

  sensor::Sensor power_;
  NoTimeClock clock_;
  TotalDailyEnergy energy_;
};

// The first reading after boot only starts the time base: the time since setup adds nothing,
// instead of being integrated as if the power had been 0 W at setup.
TEST_F(TotalDailyEnergyTest, FirstReadingOnlyStartsTheTimeBase) {
  set_loop_time(MS_PER_HOUR);
  this->power_.publish_state(1000.0f);  // without the fix: 1 h * (0 + 1000 W) / 2 = 500 Wh
  EXPECT_EQ(this->energy_.state, 0.0f);

  set_loop_time(2 * MS_PER_HOUR);
  this->power_.publish_state(1000.0f);  // 1 h * 1000 W
  EXPECT_FLOAT_EQ(this->energy_.state, 1000.0f);
}

// A NaN reading drops the time base: the first valid reading after the gap only restarts it,
// so the gap adds nothing, and integration carries on from there.
TEST_F(TotalDailyEnergyTest, NaNGapAddsNothing) {
  this->power_.publish_state(0.0f);
  set_loop_time(MS_PER_HOUR);
  this->power_.publish_state(NAN);
  set_loop_time(9 * MS_PER_HOUR);
  this->power_.publish_state(1000.0f);  // without the reset: 9 h * (0 + 1000 W) / 2 = 4500 Wh
  EXPECT_EQ(this->energy_.state, 0.0f);

  set_loop_time(10 * MS_PER_HOUR);
  this->power_.publish_state(1000.0f);  // 1 h * 1000 W
  EXPECT_FLOAT_EQ(this->energy_.state, 1000.0f);
}

}  // namespace esphome::total_daily_energy::testing
