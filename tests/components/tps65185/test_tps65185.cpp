#ifdef USE_HOST

#include <gtest/gtest.h>

#include <array>
#include <cmath>

#include "esphome/components/tps65185/tps65185.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::tps65185::testing {

static constexpr uint8_t REG_TMST_VALUE = 0x00;
static constexpr uint8_t REG_ENABLE = 0x01;
static constexpr uint8_t REG_VCOM1 = 0x03;
static constexpr uint8_t REG_VCOM2 = 0x04;
static constexpr uint8_t REG_INT1 = 0x07;
static constexpr uint8_t REG_INT2 = 0x08;
static constexpr uint8_t REG_TMST1 = 0x0D;
static constexpr uint8_t REG_PG = 0x0F;
static constexpr uint8_t REG_REVID = 0x10;
static constexpr int NO_FAULT = -1;

class FakePin final : public GPIOPin {
 public:
  void setup() override {}
  void pin_mode(gpio::Flags flags) override {}
  bool digital_read() override { return this->level; }
  void digital_write(bool value) override {
    if (value != this->level) {
      this->changed_at = millis();
      ++(value ? this->rises : this->falls);
    }
    this->level = value;
  }
  gpio::Flags get_flags() const override { return gpio::FLAG_NONE; }
  bool level{false};
  uint32_t changed_at{0};
  unsigned rises{0};
  unsigned falls{0};
};

// The chip as the driver sees it: registers behind I2C, gated by the WAKEUP and PWRUP pins
class TPS65185Model final : public i2c::I2CBus {
 public:
  explicit TPS65185Model(FakePin &wakeup, FakePin &pwrup) : wakeup_(wakeup), pwrup_(pwrup) { this->reset_(); }

  // PG reads after PWRUP rises before the rails are reported in regulation; negative never
  int rails_after_reads{2};
  int8_t temperature{24};
  int conversion_reads{1};
  int fail_read{NO_FAULT};
  int fail_write{NO_FAULT};
  int fail_write_count{1000};
  std::array<uint8_t, 0x11> registers{};
  unsigned pg_reads{0};
  unsigned early_accesses{0};

  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    this->track_pins_();
    if (!this->wakeup_.level)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (millis() - this->wakeup_.changed_at < 2) {
      ++this->early_accesses;
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    if (size == 0 || data[0] >= this->registers.size())
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    const uint8_t reg = data[0];
    if (size == 2) {
      if (reg == this->fail_write && this->fail_write_count > 0) {
        --this->fail_write_count;
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      }
      this->write_(reg, data[1]);
    }
    if (out_size != 0) {
      if (out_size != 1 || reg == this->fail_read)
        return i2c::ERROR_NOT_ACKNOWLEDGED;
      out[0] = this->read_(reg);
    }
    return i2c::ERROR_OK;
  }

  bool rails_good() const { return (this->registers[REG_PG] & 0xFA) == 0xFA; }

 protected:
  void reset_() {
    this->registers.fill(0);
    this->registers[REG_VCOM1] = 0x7D;
    this->registers[REG_VCOM2] = 0x04;
    this->registers[REG_TMST1] = 0x20;
    this->registers[REG_REVID] = 0x66;
  }

  // Pin edges are counted as they happen, so a sleep and wake between two transfers is still seen
  void track_pins_() {
    // Sleep resets the registers; a PWRUP rising edge starts the power-up sequence
    if (!this->wakeup_.level || this->wakeup_.falls != this->wakeup_falls_)
      this->reset_();
    if (this->pwrup_.rises != this->pwrup_rises_)
      this->pg_reads = 0;
    if (!this->pwrup_.level)
      this->registers[REG_PG] = 0;
    this->wakeup_falls_ = this->wakeup_.falls;
    this->pwrup_rises_ = this->pwrup_.rises;
  }

  void write_(uint8_t reg, uint8_t value) {
    if (reg == REG_TMST1 && (value & 0x80)) {
      this->conversion_left_ = this->conversion_reads;
      this->registers[REG_TMST1] = value & ~0x20;
      return;
    }
    this->registers[reg] = value;
  }

  uint8_t read_(uint8_t reg) {
    switch (reg) {
      case REG_PG:
        if (this->pwrup_.level && this->rails_after_reads >= 0 && ++this->pg_reads > unsigned(this->rails_after_reads))
          this->registers[REG_PG] = 0xFA;
        return this->registers[REG_PG];
      case REG_INT1:
      case REG_INT2: {
        const uint8_t value = this->registers[reg];
        this->registers[reg] = 0;
        return value;
      }
      case REG_TMST1:
        if (this->conversion_left_ > 0) {
          this->conversion_left_--;
          if (this->conversion_left_ == 0) {
            this->registers[REG_TMST1] = 0x20;
            this->registers[REG_TMST_VALUE] = static_cast<uint8_t>(this->temperature);
          }
        }
        return this->registers[REG_TMST1];
      default:
        return this->registers[reg];
    }
  }

  FakePin &wakeup_;
  FakePin &pwrup_;
  int conversion_left_{0};
  unsigned wakeup_falls_{0};
  unsigned pwrup_rises_{0};
};

class TPS65185Test : public ::testing::Test {
 protected:
  FakePin wakeup_;
  FakePin pwrup_;
  FakePin vcom_ctrl_;
  FakePin power_good_;
  TPS65185Model model_{wakeup_, pwrup_};
  TPS65185 chip_{&wakeup_, &pwrup_, &vcom_ctrl_, 156};
  sensor::Sensor temperature_;
  uint32_t now_{1000};
  unsigned publications_{0};
  float last_temperature_{0};

  void SetUp() override {
    this->chip_.set_i2c_bus(&this->model_);
    this->chip_.set_i2c_address(0x68);
    this->chip_.set_temperature_sensor(&this->temperature_);
    this->temperature_.add_on_state_callback([this](float value) {
      ++this->publications_;
      this->last_temperature_ = value;
    });
  }

  // Runs setup(), then moves the loop clock past the wait for a discharge after setup when settle is set
  void setup_chip_(bool settle = true) {
    {
      LoopBlockingGuard clock{nullptr, nullptr, this->now_};
      this->chip_.setup();
    }
    if (settle)
      this->now_ += 200;
  }

  // Runs loop() passes, moving the loop clock on by step_ms each time; millis() moves on 1 ms too, for the wake wait
  void run_(int passes, uint32_t step_ms = 1) {
    for (int i = 0; i != passes; i++) {
      this->now_ += step_ms;
      delay(1);
      LoopBlockingGuard clock{nullptr, nullptr, this->now_};
      this->chip_.loop();
    }
  }

  // Runs loop() until the power state is no longer STARTING, at most a given number of passes
  PowerState run_until_settled_(int passes = 50, uint32_t step_ms = 1) {
    for (int i = 0; i != passes && this->chip_.get_power_state() == PowerState::POWER_STATE_STARTING; i++)
      this->run_(1, step_ms);
    return this->chip_.get_power_state();
  }
};

TEST_F(TPS65185Test, SetupReadsRevisionAndSleeps) {
  this->setup_chip_();
  EXPECT_FALSE(this->chip_.is_failed());
  EXPECT_FALSE(this->wakeup_.level);
  EXPECT_FALSE(this->pwrup_.level);
  EXPECT_FALSE(this->vcom_ctrl_.level);
  EXPECT_EQ(this->model_.early_accesses, 0);
  this->run_(1);
  EXPECT_TRUE(this->chip_.is_idle());
}

TEST_F(TPS65185Test, PowerRequestedBeforeSetupIsServed) {
  this->chip_.request_power(true);
  this->setup_chip_();
  EXPECT_FALSE(this->chip_.is_idle());
  EXPECT_EQ(this->run_until_settled_(), PowerState::POWER_STATE_GOOD);
}

TEST_F(TPS65185Test, PowerUpWritesVcomAndEnablesAllRails) {
  this->setup_chip_();
  this->chip_.request_power(true);
  EXPECT_EQ(this->chip_.get_power_state(), PowerState::POWER_STATE_STARTING);
  EXPECT_EQ(this->run_until_settled_(), PowerState::POWER_STATE_GOOD);
  EXPECT_TRUE(this->wakeup_.level);
  EXPECT_TRUE(this->pwrup_.level);
  EXPECT_TRUE(this->vcom_ctrl_.level);
  EXPECT_EQ(this->model_.registers[REG_VCOM1], 0x9C);
  EXPECT_EQ(this->model_.registers[REG_VCOM2], 0x04);
  EXPECT_EQ(this->model_.registers[REG_ENABLE], 0x3F);
  EXPECT_EQ(this->model_.early_accesses, 0);
  EXPECT_FALSE(this->chip_.status_has_warning());
  this->run_(1);
  EXPECT_TRUE(this->chip_.is_idle());

  this->chip_.request_power(false);
  EXPECT_EQ(this->chip_.get_power_state(), PowerState::POWER_STATE_OFF);
  this->run_(3);
  EXPECT_FALSE(this->pwrup_.level);
  EXPECT_FALSE(this->vcom_ctrl_.level);
  EXPECT_FALSE(this->wakeup_.level);
}

TEST_F(TPS65185Test, PowerGoodPinIsUsedInsteadOfPgRegister) {
  this->chip_.set_power_good_pin(&this->power_good_);
  this->setup_chip_();
  this->model_.rails_after_reads = 0;
  this->chip_.request_power(true);
  this->run_(10);
  // Without PWR_GOOD the driver waits, and reads PG only once the pin rises
  EXPECT_EQ(this->chip_.get_power_state(), PowerState::POWER_STATE_STARTING);
  EXPECT_EQ(this->model_.pg_reads, 0);
  this->power_good_.level = true;
  EXPECT_EQ(this->run_until_settled_(), PowerState::POWER_STATE_GOOD);
}

TEST_F(TPS65185Test, PowerUpTimeoutFailsAndSleeps) {
  this->setup_chip_();
  this->model_.rails_after_reads = -1;
  this->chip_.request_power(true);
  this->run_(5);
  this->model_.registers[REG_INT2] = 0x80;  // positive boost undervoltage
  EXPECT_EQ(this->run_until_settled_(20, 50), PowerState::POWER_STATE_FAILED);
  EXPECT_TRUE(this->chip_.status_has_warning());
  EXPECT_FALSE(this->pwrup_.level);
  EXPECT_FALSE(this->vcom_ctrl_.level);
  EXPECT_FALSE(this->wakeup_.level);

  // A new request clears the failure and powers up from sleep
  this->model_.rails_after_reads = 1;
  this->chip_.request_power(true);
  EXPECT_EQ(this->chip_.get_power_state(), PowerState::POWER_STATE_STARTING);
  EXPECT_EQ(this->run_until_settled_(30, 20), PowerState::POWER_STATE_GOOD);
  EXPECT_FALSE(this->chip_.status_has_warning());
}

TEST_F(TPS65185Test, FailedEnableWriteIsRetriedBeforePowerGood) {
  this->setup_chip_();
  this->model_.fail_write = REG_ENABLE;
  this->model_.fail_write_count = 3;
  this->chip_.request_power(true);
  EXPECT_EQ(this->run_until_settled_(), PowerState::POWER_STATE_GOOD);
  EXPECT_EQ(this->model_.registers[REG_ENABLE], 0x3F);
}

TEST_F(TPS65185Test, EnableWriteThatNeverSucceedsTimesOut) {
  this->setup_chip_();
  this->model_.fail_write = REG_ENABLE;
  this->chip_.request_power(true);
  EXPECT_EQ(this->run_until_settled_(20, 50), PowerState::POWER_STATE_FAILED);
}

TEST_F(TPS65185Test, UnreadableStatusAfterTimeoutStillSleeps) {
  this->setup_chip_();
  this->model_.rails_after_reads = -1;
  this->chip_.request_power(true);
  this->run_(5);
  this->model_.fail_read = REG_INT1;
  EXPECT_EQ(this->run_until_settled_(20, 50), PowerState::POWER_STATE_FAILED);
  EXPECT_FALSE(this->wakeup_.level);
}

TEST_F(TPS65185Test, VcomWriteFailureFailsPowerAndPendingReading) {
  this->setup_chip_();
  this->model_.fail_write = REG_VCOM1;
  this->chip_.request_temperature();
  this->chip_.request_power(true);
  EXPECT_EQ(this->run_until_settled_(), PowerState::POWER_STATE_FAILED);
  EXPECT_TRUE(this->chip_.status_has_warning());
  EXPECT_FALSE(this->wakeup_.level);
  EXPECT_EQ(this->publications_, 1);
  EXPECT_TRUE(std::isnan(this->last_temperature_));
}

TEST_F(TPS65185Test, VcomFailureOnTemperatureWakeKeepsPowerFailure) {
  this->setup_chip_();
  this->model_.rails_after_reads = -1;
  this->chip_.request_power(true);
  EXPECT_EQ(this->run_until_settled_(20, 50), PowerState::POWER_STATE_FAILED);
  this->model_.fail_write = REG_VCOM1;
  this->chip_.request_temperature();
  this->run_(20, 20);
  EXPECT_EQ(this->chip_.get_power_state(), PowerState::POWER_STATE_FAILED);
  EXPECT_TRUE(std::isnan(this->last_temperature_));
}

TEST_F(TPS65185Test, FailedSetupReportsPowerFailed) {
  this->model_.fail_read = REG_REVID;
  this->setup_chip_();
  EXPECT_TRUE(this->chip_.is_failed());
  this->chip_.request_power(true);
  EXPECT_EQ(this->chip_.get_power_state(), PowerState::POWER_STATE_FAILED);
  this->chip_.request_temperature();
  EXPECT_EQ(this->publications_, 1);
  EXPECT_TRUE(std::isnan(this->last_temperature_));
}

TEST_F(TPS65185Test, RetryFromCallbackAfterFailedSetupDoesNotRecurse) {
  this->model_.fail_read = REG_REVID;
  this->setup_chip_();
  this->temperature_.add_on_state_callback([this](float) { this->chip_.request_temperature(); });
  this->chip_.request_temperature();
  EXPECT_EQ(this->publications_, 1);
  this->chip_.request_temperature();
  EXPECT_EQ(this->publications_, 2);
}

TEST_F(TPS65185Test, TemperatureWhileAsleepWakesReadsAndSleeps) {
  this->setup_chip_();
  this->model_.conversion_reads = 3;
  this->chip_.request_temperature();
  this->run_(15);
  EXPECT_EQ(this->publications_, 1);
  EXPECT_FLOAT_EQ(this->last_temperature_, 24);
  EXPECT_FALSE(this->wakeup_.level);
  EXPECT_FALSE(this->pwrup_.level);
  EXPECT_EQ(this->chip_.get_power_state(), PowerState::POWER_STATE_OFF);
}

TEST_F(TPS65185Test, NegativeTemperatureIsSigned) {
  this->setup_chip_();
  this->model_.temperature = -5;
  this->chip_.request_temperature();
  this->run_(10);
  EXPECT_FLOAT_EQ(this->last_temperature_, -5);
}

TEST_F(TPS65185Test, ConversionThatNeverEndsPublishesNan) {
  this->setup_chip_();
  this->model_.conversion_reads = 1000;
  this->chip_.request_temperature();
  this->run_(10, 20);
  EXPECT_EQ(this->publications_, 1);
  EXPECT_TRUE(std::isnan(this->last_temperature_));
  EXPECT_TRUE(this->chip_.status_has_warning());
  // A good reading clears the warning
  this->model_.conversion_reads = 1;
  this->chip_.request_temperature();
  this->run_(20, 20);
  EXPECT_FLOAT_EQ(this->last_temperature_, 24);
  EXPECT_FALSE(this->chip_.status_has_warning());
}

TEST_F(TPS65185Test, PowerOffRequestedFromTemperatureCallbackIsNotLost) {
  this->setup_chip_();
  this->chip_.request_power(true);
  ASSERT_EQ(this->run_until_settled_(), PowerState::POWER_STATE_GOOD);
  this->temperature_.add_on_state_callback([this](float) { this->chip_.request_power(false); });
  this->chip_.request_temperature();
  for (int i = 0; i != 10 && this->publications_ == 0; i++)
    this->run_(1);
  ASSERT_EQ(this->publications_, 1);
  // The pass that published must leave the loop running for the power-off
  EXPECT_FALSE(this->chip_.is_idle());
  this->run_(5);
  EXPECT_FALSE(this->pwrup_.level);
  EXPECT_FALSE(this->wakeup_.level);
  EXPECT_TRUE(this->chip_.is_idle());
}

TEST_F(TPS65185Test, SleepResetsTheRegisters) {
  this->setup_chip_();
  this->chip_.request_power(true);
  EXPECT_EQ(this->run_until_settled_(), PowerState::POWER_STATE_GOOD);
  EXPECT_EQ(this->model_.registers[REG_ENABLE], 0x3F);
  this->chip_.request_power(false);
  this->run_(3);
  this->chip_.request_temperature();
  this->run_(20, 20);
  EXPECT_EQ(this->publications_, 1);
  EXPECT_EQ(this->model_.registers[REG_ENABLE], 0x00);
  EXPECT_EQ(this->model_.registers[REG_VCOM1], 0x9C);
}

TEST_F(TPS65185Test, WakeWaitsForThePowerDownToFinish) {
  this->setup_chip_();
  this->chip_.request_power(true);
  EXPECT_EQ(this->run_until_settled_(), PowerState::POWER_STATE_GOOD);
  this->chip_.request_power(false);
  this->run_(3);
  EXPECT_FALSE(this->wakeup_.level);
  this->chip_.request_temperature();
  this->run_(1, 100);
  EXPECT_FALSE(this->wakeup_.level);
  this->run_(1, 100);
  EXPECT_TRUE(this->wakeup_.level);
  this->run_(10);
  EXPECT_EQ(this->publications_, 1);
}

TEST_F(TPS65185Test, PowerOffDuringAReadingTurnsTheRailsOffAtOnce) {
  this->setup_chip_();
  this->chip_.request_power(true);
  EXPECT_EQ(this->run_until_settled_(), PowerState::POWER_STATE_GOOD);
  this->model_.conversion_reads = 1000;
  this->chip_.request_temperature();
  this->run_(3);
  EXPECT_EQ(this->publications_, 0);
  this->chip_.request_power(false);
  this->run_(1);
  EXPECT_FALSE(this->pwrup_.level);
  EXPECT_FALSE(this->vcom_ctrl_.level);
  this->run_(20, 10);
  EXPECT_EQ(this->publications_, 1);
  EXPECT_TRUE(std::isnan(this->last_temperature_));
  EXPECT_FALSE(this->wakeup_.level);
}

TEST_F(TPS65185Test, PowerOffWhileStartingStopsThePowerUp) {
  this->setup_chip_();
  this->model_.rails_after_reads = 20;
  this->chip_.request_power(true);
  this->run_(6);
  ASSERT_TRUE(this->pwrup_.level);
  this->chip_.request_power(false);
  this->run_(3);
  EXPECT_FALSE(this->pwrup_.level);
  EXPECT_FALSE(this->wakeup_.level);
  EXPECT_EQ(this->chip_.get_power_state(), PowerState::POWER_STATE_OFF);
}

TEST_F(TPS65185Test, PowerdownTurnsTheRailsOff) {
  this->setup_chip_();
  this->chip_.request_power(true);
  ASSERT_EQ(this->run_until_settled_(), PowerState::POWER_STATE_GOOD);
  this->chip_.on_powerdown();
  EXPECT_FALSE(this->pwrup_.level);
  EXPECT_FALSE(this->vcom_ctrl_.level);
  EXPECT_FALSE(this->wakeup_.level);
  EXPECT_EQ(this->chip_.get_power_state(), PowerState::POWER_STATE_OFF);
}

TEST_F(TPS65185Test, WakeAfterSetupWaitsForADischarge) {
  this->setup_chip_(false);
  this->chip_.request_power(true);
  this->run_(1, 100);
  EXPECT_FALSE(this->wakeup_.level);
  this->run_(1, 100);
  EXPECT_TRUE(this->wakeup_.level);
  EXPECT_EQ(this->run_until_settled_(), PowerState::POWER_STATE_GOOD);
}

TEST_F(TPS65185Test, PowerOnDuringThePowerDownWaitsForIt) {
  this->setup_chip_();
  this->chip_.request_power(true);
  ASSERT_EQ(this->run_until_settled_(), PowerState::POWER_STATE_GOOD);
  this->chip_.request_power(false);
  this->run_(1);
  ASSERT_FALSE(this->pwrup_.level);
  this->chip_.request_power(true);
  this->run_(4, 20);
  EXPECT_FALSE(this->pwrup_.level);
  EXPECT_EQ(this->chip_.get_power_state(), PowerState::POWER_STATE_STARTING);
  EXPECT_EQ(this->run_until_settled_(), PowerState::POWER_STATE_GOOD);
  EXPECT_EQ(this->pwrup_.rises, 2);
}

TEST_F(TPS65185Test, TeardownReadsThePgRegisterInsteadOfThePin) {
  this->chip_.set_power_good_pin(&this->power_good_);
  this->setup_chip_();
  this->chip_.request_power(true);
  bool done = false;
  for (int i = 0; i != 50 && !done; i++) {
    delay(1);
    this->chip_.teardown();
    done = this->chip_.get_power_state() != PowerState::POWER_STATE_STARTING;
  }
  EXPECT_EQ(this->chip_.get_power_state(), PowerState::POWER_STATE_GOOD);
  EXPECT_NE(this->model_.pg_reads, 0);
  this->chip_.on_powerdown();
}

TEST_F(TPS65185Test, TemperatureRequestWithoutASensorIsIgnored) {
  TPS65185 chip{&this->wakeup_, &this->pwrup_, &this->vcom_ctrl_, 156};
  chip.set_i2c_bus(&this->model_);
  chip.set_i2c_address(0x68);
  chip.request_temperature();
  EXPECT_FALSE(chip.status_has_warning());
  chip.mark_failed();
  chip.request_temperature();
}

TEST_F(TPS65185Test, TeardownWaitsWhileThePowerIsRequested) {
  this->setup_chip_();
  this->chip_.request_power(true);
  EXPECT_FALSE(this->chip_.teardown());
  this->chip_.request_power(false);
  EXPECT_TRUE(this->chip_.teardown());
  this->run_(20);
  EXPECT_FALSE(this->pwrup_.level);
}

}  // namespace esphome::tps65185::testing

#endif  // USE_HOST
