#include <gtest/gtest.h>

#include <array>
#include <vector>

#include "esphome/components/drv2605/drv2605.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::drv2605::testing {

static constexpr uint8_t ADDRESS = 0x5A;
static constexpr uint8_t STATUS_DRV2605L = DRV2605L_ID << 5;

// The chip's registers behind an address pointer that moves on after every byte. GO stays set until finish().
class RegisterBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (this->absent || (this->fail_reads && out_size != 0))
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    if (size != 0) {
      this->pointer_ = data[0];
      for (size_t i = 1; i < size; i++) {
        this->writes.emplace_back(this->pointer_, data[i]);
        this->registers[this->next_()] = data[i];
      }
    }
    for (size_t i = 0; i < out_size; i++)
      out[i] = this->registers[this->next_()];
    return i2c::ERROR_OK;
  }

  // The chip ends playback or calibration
  void finish() { this->registers[DRV2605_REG_GO] = 0; }

  std::array<uint8_t, 0x23> registers{};
  std::vector<std::pair<uint8_t, uint8_t>> writes;
  bool absent{false};
  bool fail_reads{false};

 protected:
  size_t next_() { return this->pointer_++ % this->registers.size(); }

  uint8_t pointer_{0};
};

class DRV2605Test : public ::testing::Test {
 protected:
  void SetUp() override {
    this->bus_.registers[DRV2605_REG_STATUS] = STATUS_DRV2605L;
    this->bus_.registers[DRV2605_REG_FEEDBACK] = 0x36;  // The reset value: ERM
    this->bus_.registers[DRV2605_REG_CONTROL1] = 0x93;
    this->haptic_.set_i2c_bus(&this->bus_);
    this->haptic_.set_i2c_address(ADDRESS);
  }

  // Runs loop() once its poll interval has passed, with the loop time it would see
  void poll_() {
    delay(25);
    LoopBlockingGuard guard(&this->haptic_, nullptr, millis());
    this->haptic_.loop();
  }

  uint8_t reg_(uint8_t reg) const { return this->bus_.registers[reg]; }

  RegisterBus bus_;
  DRV2605Component haptic_;
};

TEST_F(DRV2605Test, SetsUpAnLraAndCalibrates) {
  this->haptic_.set_lra(true);
  this->haptic_.set_library(6);
  this->haptic_.set_rated_voltage(0x50);
  this->haptic_.set_overdrive_clamp(0x89);
  this->haptic_.set_drive_time(24);
  this->haptic_.setup();
  ASSERT_FALSE(this->haptic_.is_failed());
  EXPECT_TRUE(this->haptic_.is_calibrating());
  EXPECT_EQ(this->reg_(DRV2605_REG_FEEDBACK), 0xB6);
  EXPECT_EQ(this->reg_(DRV2605_REG_LIBRARY), 6);
  EXPECT_EQ(this->reg_(DRV2605_REG_RATED_VOLTAGE), 0x50);
  EXPECT_EQ(this->reg_(DRV2605_REG_OD_CLAMP), 0x89);
  EXPECT_EQ(this->reg_(DRV2605_REG_CONTROL1), 0x80 | 24);
  EXPECT_EQ(this->reg_(DRV2605_REG_MODE), DRV2605_MODE_AUTO_CALIBRATION);
  EXPECT_EQ(this->reg_(DRV2605_REG_GO), DRV2605_GO);

  this->poll_();
  EXPECT_TRUE(this->haptic_.is_calibrating());
  this->bus_.registers[DRV2605_REG_CAL_COMPENSATION] = 0x0C;
  this->bus_.registers[DRV2605_REG_CAL_BACK_EMF] = 0x7A;
  this->bus_.finish();
  this->poll_();
  EXPECT_FALSE(this->haptic_.is_calibrating());
  EXPECT_FALSE(this->haptic_.status_has_warning());
  EXPECT_EQ(this->reg_(DRV2605_REG_MODE), DRV2605_MODE_STANDBY);
}

TEST_F(DRV2605Test, FailedCalibrationWarns) {
  this->haptic_.setup();
  this->bus_.registers[DRV2605_REG_STATUS] |= DRV2605_STATUS_DIAG_RESULT;
  this->bus_.finish();
  this->poll_();
  EXPECT_FALSE(this->haptic_.is_calibrating());
  EXPECT_TRUE(this->haptic_.status_has_warning());
}

TEST_F(DRV2605Test, CalibrationThatDoesNotEndTimesOut) {
  this->haptic_.setup();
  for (int i = 0; i < 100 && this->haptic_.is_calibrating(); i++)
    this->poll_();
  EXPECT_FALSE(this->haptic_.is_calibrating());
  EXPECT_TRUE(this->haptic_.status_has_warning());
  EXPECT_EQ(this->reg_(DRV2605_REG_GO), 0);
}

TEST_F(DRV2605Test, WithoutCalibrationGoesToStandby) {
  this->haptic_.set_auto_calibrate(false);
  this->haptic_.setup();
  EXPECT_FALSE(this->haptic_.is_calibrating());
  EXPECT_EQ(this->reg_(DRV2605_REG_MODE), DRV2605_MODE_STANDBY);
  EXPECT_EQ(this->reg_(DRV2605_REG_FEEDBACK), 0x36);
}

TEST_F(DRV2605Test, MissingChipFails) {
  this->bus_.absent = true;
  this->haptic_.setup();
  EXPECT_TRUE(this->haptic_.is_failed());
}

TEST_F(DRV2605Test, ChipWithoutTheLibrariesFails) {
  this->bus_.registers[DRV2605_REG_STATUS] = 6 << 5;  // DRV2604L
  this->haptic_.setup();
  EXPECT_TRUE(this->haptic_.is_failed());
}

TEST_F(DRV2605Test, PlaysAnEffectThenStandsBy) {
  this->haptic_.set_auto_calibrate(false);
  this->haptic_.setup();
  this->haptic_.play_effect(47);
  EXPECT_TRUE(this->haptic_.is_playing());
  EXPECT_EQ(this->reg_(DRV2605_REG_MODE), DRV2605_MODE_INTERNAL_TRIGGER);
  EXPECT_EQ(this->reg_(DRV2605_REG_SEQUENCE), 47);
  EXPECT_EQ(this->reg_(DRV2605_REG_SEQUENCE + 1), 0);
  EXPECT_EQ(this->reg_(DRV2605_REG_GO), DRV2605_GO);
  this->poll_();
  EXPECT_TRUE(this->haptic_.is_playing());
  this->bus_.finish();
  this->poll_();
  EXPECT_FALSE(this->haptic_.is_playing());
  EXPECT_EQ(this->reg_(DRV2605_REG_MODE), DRV2605_MODE_STANDBY);
}

TEST_F(DRV2605Test, FailedPollStillStandsBy) {
  this->haptic_.set_auto_calibrate(false);
  this->haptic_.setup();
  this->haptic_.play_effect(47);
  this->bus_.fail_reads = true;
  this->poll_();
  EXPECT_FALSE(this->haptic_.is_playing());
  EXPECT_EQ(this->reg_(DRV2605_REG_MODE), DRV2605_MODE_STANDBY);
}

TEST_F(DRV2605Test, PlaysASequenceOfEightAtMost) {
  this->haptic_.set_auto_calibrate(false);
  this->haptic_.setup();
  const uint8_t sequence[] = {1, DRV2605_SEQUENCE_WAIT | 10, 2, 3, 4, 5, 6, 7, 8};
  this->haptic_.play_sequence(sequence, sizeof(sequence));
  for (uint8_t i = 0; i < DRV2605_SEQUENCE_LENGTH; i++)
    EXPECT_EQ(this->reg_(DRV2605_REG_SEQUENCE + i), sequence[i]);
  EXPECT_EQ(this->reg_(DRV2605_REG_GO), DRV2605_GO);
}

TEST_F(DRV2605Test, EffectOutsideTheLibraryIsIgnored) {
  this->haptic_.set_auto_calibrate(false);
  this->haptic_.setup();
  this->haptic_.play_effect(124);
  this->haptic_.play_effect(0);
  EXPECT_FALSE(this->haptic_.is_playing());
  EXPECT_EQ(this->reg_(DRV2605_REG_GO), 0);
}

TEST_F(DRV2605Test, StopEndsPlayback) {
  this->haptic_.set_auto_calibrate(false);
  this->haptic_.setup();
  this->haptic_.play_effect(47);
  this->haptic_.stop();
  EXPECT_FALSE(this->haptic_.is_playing());
  EXPECT_EQ(this->reg_(DRV2605_REG_GO), 0);
  EXPECT_EQ(this->reg_(DRV2605_REG_MODE), DRV2605_MODE_STANDBY);
}

TEST_F(DRV2605Test, PlaybackWaitsForCalibration) {
  this->haptic_.setup();
  this->haptic_.play_effect(47);
  EXPECT_TRUE(this->haptic_.is_playing());
  EXPECT_EQ(this->reg_(DRV2605_REG_SEQUENCE), 0);
  this->bus_.finish();
  this->poll_();
  EXPECT_FALSE(this->haptic_.is_calibrating());
  EXPECT_TRUE(this->haptic_.is_playing());
  EXPECT_EQ(this->reg_(DRV2605_REG_SEQUENCE), 47);
  EXPECT_EQ(this->reg_(DRV2605_REG_MODE), DRV2605_MODE_INTERNAL_TRIGGER);
}

TEST_F(DRV2605Test, StopDuringCalibrationDropsThePendingEffect) {
  this->haptic_.setup();
  this->haptic_.play_effect(47);
  this->haptic_.stop();
  EXPECT_FALSE(this->haptic_.is_playing());
  EXPECT_TRUE(this->haptic_.is_calibrating());
  this->bus_.finish();
  this->poll_();
  EXPECT_FALSE(this->haptic_.is_playing());
  EXPECT_EQ(this->reg_(DRV2605_REG_SEQUENCE), 0);
  EXPECT_EQ(this->reg_(DRV2605_REG_MODE), DRV2605_MODE_STANDBY);
}

TEST_F(DRV2605Test, SequenceWithAnEffectOutsideTheLibraryIsIgnored) {
  this->haptic_.set_auto_calibrate(false);
  this->haptic_.setup();
  const uint8_t sequence[] = {1, DRV2605_SEQUENCE_WAIT | 10, 124};
  this->haptic_.play_sequence(sequence, sizeof(sequence));
  EXPECT_FALSE(this->haptic_.is_playing());
  EXPECT_EQ(this->reg_(DRV2605_REG_GO), 0);
}

TEST_F(DRV2605Test, NewEffectStopsTheOneThatPlays) {
  this->haptic_.set_auto_calibrate(false);
  this->haptic_.setup();
  this->haptic_.play_effect(47);
  this->bus_.writes.clear();
  this->haptic_.play_effect(1);
  ASSERT_FALSE(this->bus_.writes.empty());
  EXPECT_EQ(this->bus_.writes.front(), std::make_pair(uint8_t{DRV2605_REG_GO}, uint8_t{0}));
  EXPECT_EQ(this->reg_(DRV2605_REG_SEQUENCE), 1);
  EXPECT_EQ(this->reg_(DRV2605_REG_GO), DRV2605_GO);
}

}  // namespace esphome::drv2605::testing
