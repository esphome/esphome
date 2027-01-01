#include <gtest/gtest.h>

#include <array>
#include <cmath>

#include "esphome/components/vl53l1x/vl53l1x.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::vl53l1x::testing {

static constexpr uint8_t DEFAULT_ADDRESS = 0x29;
static constexpr uint8_t ADDRESS = 0x31;
static constexpr uint16_t I2C_DEVICE_ADDRESS = 0x0001;
static constexpr uint16_t FIRMWARE_SYSTEM_STATUS = 0x00E5;
static constexpr uint16_t IDENTIFICATION_MODEL_ID = 0x010F;
static constexpr uint16_t MODEL_ID = 0xEACC;
static constexpr uint16_t PHASECAL_CONFIG_TIMEOUT_MACROP = 0x004B;
static constexpr uint8_t LONG_MODE_PHASECAL_TIMEOUT = 0x0A;
static constexpr uint16_t GPIO_TIO_HV_STATUS = 0x0031;
static constexpr uint16_t SYSTEM_INTERRUPT_CLEAR = 0x0086;
static constexpr uint16_t RESULT_RANGE_STATUS = 0x0089;
static constexpr uint8_t RANGE_STATUS_VALID = 9;
static constexpr uint32_t BUDGET_MS = 50;
static constexpr uint32_t TIMED_OUT_MS = BUDGET_MS * 2 + 101;

// Sets App.get_loop_component_start_time(); the guard leaves it set when it goes out of scope.
void set_loop_time(uint32_t now) { LoopBlockingGuard clock(nullptr, LOG_STR("test"), now); }

// One chip whose power comes from its enable pin. A power-off moves it back to the default
// address and clears a hang; a dead chip never answers.
class Chip final : public GPIOPin {
 public:
  Chip() {
    this->registers[FIRMWARE_SYSTEM_STATUS] = 0x01;  // booted
    this->registers[IDENTIFICATION_MODEL_ID] = MODEL_ID >> 8;
    this->registers[IDENTIFICATION_MODEL_ID + 1] = MODEL_ID & 0xFF;
  }
  void setup() override {}
  void pin_mode(gpio::Flags /*flags*/) override {}
  gpio::Flags get_flags() const override { return gpio::FLAG_OUTPUT; }
  bool digital_read() override { return this->powered; }
  void digital_write(bool value) override {
    if (this->powered && !value) {
      this->address = DEFAULT_ADDRESS;
      this->hung = false;
      this->power_offs++;
    }
    this->powered = value;
  }

  std::array<uint8_t, 0x200> registers{};
  uint32_t power_offs{0};
  uint8_t address{DEFAULT_ADDRESS};
  bool powered{true};
  bool hung{false};
  bool dead{false};
  uint16_t refused_register{0};  // a register access the chip does not acknowledge, 0 for none
};

class ChipBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    Chip &chip = this->chip;
    if (!chip.powered || chip.hung || chip.dead || address != chip.address)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    uint16_t reg = encode_uint16(data[0], data[1]);
    if (chip.refused_register != 0 && reg == chip.refused_register)
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (reg == I2C_DEVICE_ADDRESS && size == 3)
      chip.address = data[2];
    for (size_t i = 2; i < size; i++)
      chip.registers[reg++] = data[i];
    for (size_t i = 0; i < out_size; i++)
      out[i] = chip.registers[reg++];
    return i2c::ERROR_OK;
  }

  Chip chip;
};

struct RecoveryCase {
  const char *name;
  uint8_t max_timeouts;
};

// One sensor on the fake chip; start_() sets it up.
class VL53L1XTest : public ::testing::Test {
 protected:
  void start_(uint8_t max_timeouts, bool with_enable_pin = true) {
    this->sensor_.set_i2c_bus(&this->bus_);
    this->sensor_.set_i2c_address(ADDRESS);
    if (with_enable_pin)
      this->sensor_.set_enable_pin(&this->bus_.chip);
    this->sensor_.set_max_timeouts(max_timeouts);
    this->sensor_.setup();
    ASSERT_FALSE(this->sensor_.is_failed());
    ASSERT_EQ(this->bus_.chip.address, ADDRESS);
    this->power_offs_after_setup_ = this->bus_.chip.power_offs;
  }

  ChipBus bus_;
  VL53L1XSensor sensor_;
  uint32_t power_offs_after_setup_{0};
};

class VL53L1XRecoveryTest : public VL53L1XTest, public ::testing::WithParamInterface<RecoveryCase> {
 protected:
  void SetUp() override { this->start_(GetParam().max_timeouts); }

  // Polls until one measurement short of a recovery, then once more.
  void fail_until_recovery_() {
    const uint32_t power_offs = this->bus_.chip.power_offs;
    for (uint8_t i = 1; i < GetParam().max_timeouts; i++)
      this->sensor_.update();
    EXPECT_EQ(this->bus_.chip.power_offs, power_offs);
    this->sensor_.update();
  }
};

TEST_P(VL53L1XRecoveryTest, HungSensorIsPowerCycledAndMovedBackToItsAddress) {
  this->bus_.chip.hung = true;
  this->bus_.chip.registers[PHASECAL_CONFIG_TIMEOUT_MACROP] = 0x00;
  this->fail_until_recovery_();
  EXPECT_TRUE(std::isnan(this->sensor_.state));
  EXPECT_EQ(this->bus_.chip.power_offs, this->power_offs_after_setup_ + 1);
  EXPECT_TRUE(this->bus_.chip.powered);
  EXPECT_EQ(this->bus_.chip.address, ADDRESS);
  EXPECT_EQ(this->sensor_.get_i2c_address(), ADDRESS);
  EXPECT_EQ(this->bus_.chip.registers[PHASECAL_CONFIG_TIMEOUT_MACROP], LONG_MODE_PHASECAL_TIMEOUT);
  EXPECT_FALSE(this->sensor_.is_failed());
}

TEST_P(VL53L1XRecoveryTest, FailedRecoveryHoldsTheSensorInResetAndKeepsItsAddress) {
  this->bus_.chip.dead = true;
  this->fail_until_recovery_();
  EXPECT_FALSE(this->bus_.chip.powered);
  EXPECT_EQ(this->sensor_.get_i2c_address(), ADDRESS);
  EXPECT_FALSE(this->sensor_.is_failed());
}

TEST_P(VL53L1XRecoveryTest, SensorThatComesBackLaterIsReconfiguredBeforeMeasuring) {
  this->bus_.chip.dead = true;
  this->fail_until_recovery_();
  this->bus_.chip.dead = false;
  this->bus_.chip.registers[PHASECAL_CONFIG_TIMEOUT_MACROP] = 0x00;
  // Still held in reset, so the next round of failures power-cycles it again.
  this->fail_until_recovery_();
  EXPECT_TRUE(this->bus_.chip.powered);
  EXPECT_EQ(this->bus_.chip.address, ADDRESS);
  EXPECT_EQ(this->bus_.chip.registers[PHASECAL_CONFIG_TIMEOUT_MACROP], LONG_MODE_PHASECAL_TIMEOUT);
}

INSTANTIATE_TEST_SUITE_P(MaxTimeouts, VL53L1XRecoveryTest,
                         ::testing::Values(RecoveryCase{"first_failure", 1}, RecoveryCase{"third_failure", 3}),
                         [](const ::testing::TestParamInfo<RecoveryCase> &info) { return info.param.name; });

// Without an enable pin a failed re-init cannot hold the chip in reset, so update() writes the
// configuration again before it measures with the chip's power-on settings.
TEST_F(VL53L1XTest, FailedSoftReInitIsRetriedBeforeTheNextMeasurement) {
  this->start_(3, false);
  this->bus_.chip.dead = true;
  for (int i = 0; i < 3; i++)
    this->sensor_.update();
  this->bus_.chip.dead = false;
  this->bus_.chip.registers[PHASECAL_CONFIG_TIMEOUT_MACROP] = 0x00;
  this->sensor_.update();
  EXPECT_EQ(this->bus_.chip.registers[PHASECAL_CONFIG_TIMEOUT_MACROP], LONG_MODE_PHASECAL_TIMEOUT);
  EXPECT_EQ(this->bus_.chip.power_offs, 0u);
}

// Measurements that finish in loop(), with an enable pin and max_timeouts: 3.
class VL53L1XLoopTest : public VL53L1XTest {
 protected:
  void SetUp() override {
    this->start_(3);
    this->bus_.chip.registers[RESULT_RANGE_STATUS] = RANGE_STATUS_VALID;
  }

  // Starts a measurement and runs loop() once, `after_ms` later.
  void measure_(uint32_t after_ms) {
    set_loop_time(this->now_);
    this->sensor_.update();
    this->now_ += after_ms;
    set_loop_time(this->now_);
    this->sensor_.loop();
    this->now_ += 1000;
  }

  uint32_t now_{1000};
};

TEST_F(VL53L1XLoopTest, RangingTimeoutsCountAsFailures) {
  this->bus_.chip.registers[GPIO_TIO_HV_STATUS] = 0x00;  // never ready
  this->measure_(TIMED_OUT_MS);
  this->measure_(TIMED_OUT_MS);
  EXPECT_EQ(this->bus_.chip.power_offs, this->power_offs_after_setup_);
  this->measure_(TIMED_OUT_MS);
  EXPECT_EQ(this->bus_.chip.power_offs, this->power_offs_after_setup_ + 1);
}

// A sensor that answers but never finishes ranging is recovered once per update(), not once per ranging timeout
TEST_F(VL53L1XLoopTest, FailedRecoveryRangingWaitsForTheNextUpdate) {
  this->sensor_.set_max_timeouts(1);
  this->bus_.chip.registers[GPIO_TIO_HV_STATUS] = 0x00;  // never ready
  this->measure_(TIMED_OUT_MS);
  EXPECT_EQ(this->bus_.chip.power_offs, this->power_offs_after_setup_ + 1);
  // The ranging the recovery started gets its full time, then times out too; a recovery stamps it with millis()
  const uint32_t recovered_at = millis();
  set_loop_time(recovered_at + BUDGET_MS);
  this->sensor_.loop();
  EXPECT_TRUE(this->sensor_.is_in_loop_state());
  set_loop_time(recovered_at + TIMED_OUT_MS);
  this->sensor_.loop();
  EXPECT_EQ(this->bus_.chip.power_offs, this->power_offs_after_setup_ + 1);
  this->sensor_.update();
  EXPECT_EQ(this->bus_.chip.power_offs, this->power_offs_after_setup_ + 2);
}

class VL53L1XResultFailureTest : public VL53L1XLoopTest, public ::testing::WithParamInterface<uint16_t> {};

TEST_P(VL53L1XResultFailureTest, FailedResultCountsAsAFailure) {
  this->bus_.chip.registers[GPIO_TIO_HV_STATUS] = 0x01;  // ready
  this->bus_.chip.refused_register = GetParam();
  this->measure_(BUDGET_MS);
  this->measure_(BUDGET_MS);
  EXPECT_EQ(this->bus_.chip.power_offs, this->power_offs_after_setup_);
  this->measure_(BUDGET_MS);
  EXPECT_EQ(this->bus_.chip.power_offs, this->power_offs_after_setup_ + 1);
}

INSTANTIATE_TEST_SUITE_P(Register, VL53L1XResultFailureTest,
                         ::testing::Values(RESULT_RANGE_STATUS, SYSTEM_INTERRUPT_CLEAR),
                         [](const ::testing::TestParamInfo<uint16_t> &info) {
                           return info.param == RESULT_RANGE_STATUS ? "result_read" : "interrupt_clear";
                         });

TEST_F(VL53L1XLoopTest, GoodReadResetsTheFailureCount) {
  this->bus_.chip.dead = true;
  this->sensor_.update();
  this->sensor_.update();
  this->bus_.chip.dead = false;
  this->bus_.chip.registers[GPIO_TIO_HV_STATUS] = 0x01;  // ready
  this->measure_(BUDGET_MS);
  this->bus_.chip.dead = true;
  this->sensor_.update();
  this->sensor_.update();
  EXPECT_EQ(this->bus_.chip.power_offs, this->power_offs_after_setup_);
  this->sensor_.update();
  EXPECT_GT(this->bus_.chip.power_offs, this->power_offs_after_setup_);
}

}  // namespace esphome::vl53l1x::testing
