#include <gtest/gtest.h>
#include <array>
#include "esphome/components/daikin_brc/daikin_brc.h"

namespace esphome::daikin_brc::testing {

class DaikinBrcReceiveTest : public ::testing::Test {
 protected:
  // A state frame as the remote sends it: header, frame type 0, mode, temperature, fan and swing, checksum.
  static std::array<uint8_t, DAIKIN_BRC_STATE_FRAME_SIZE> frame(uint8_t mode, uint8_t temperature) {
    std::array<uint8_t, DAIKIN_BRC_STATE_FRAME_SIZE> frame{0x11, 0xDA, 0x17, 0x18, 0x00};
    frame[7] = mode;
    frame[10] = temperature;
    frame[11] = DAIKIN_BRC_FAN_2 | DAIKIN_BRC_IR_SWING_OFF;
    frame[13] = 0x20;
    uint8_t sum = 0;
    for (size_t i = 0; i < DAIKIN_BRC_STATE_FRAME_SIZE - 1; i++)
      sum += frame[i];
    frame[DAIKIN_BRC_STATE_FRAME_SIZE - 1] = sum;
    return frame;
  }

  static uint8_t celsius(uint8_t degrees) { return (degrees - 9) << 1; }

  // Header, then the frame bytes least significant bit first, then the footer mark.
  void receive_(const std::array<uint8_t, DAIKIN_BRC_STATE_FRAME_SIZE> &frame) {
    remote_base::RawTimings timings{DAIKIN_BRC_HEADER_MARK, -static_cast<int32_t>(DAIKIN_BRC_HEADER_SPACE)};
    for (uint8_t byte : frame) {
      for (uint8_t bit = 0; bit < 8; bit++) {
        timings.push_back(DAIKIN_BRC_BIT_MARK);
        timings.push_back(-static_cast<int32_t>(byte & (1 << bit) ? DAIKIN_BRC_BIT_TIMINGS.one_space
                                                                  : DAIKIN_BRC_BIT_TIMINGS.zero_space));
      }
    }
    timings.push_back(DAIKIN_BRC_BIT_MARK);
    remote_base::RemoteReceiveData data(timings, 25, remote_base::TOLERANCE_MODE_PERCENTAGE);
    ASSERT_TRUE(static_cast<remote_base::RemoteReceiverListener &>(this->climate_).on_receive(data));
  }

  static constexpr uint8_t COOL = DAIKIN_BRC_MODE_ON | DAIKIN_BRC_MODE_COOL;
  static constexpr uint8_t DRY = DAIKIN_BRC_MODE_ON | DAIKIN_BRC_MODE_DRY;
  static constexpr uint8_t FAN = DAIKIN_BRC_MODE_ON | DAIKIN_BRC_MODE_FAN;

  DaikinBrcClimate climate_;
};

TEST_F(DaikinBrcReceiveTest, CoolFrameSetsTheTargetTemperature) {
  this->receive_(frame(COOL, celsius(24)));
  EXPECT_EQ(this->climate_.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 24.0f);
}

TEST_F(DaikinBrcReceiveTest, FanFrameKeepsTheTargetTemperature) {
  this->receive_(frame(COOL, celsius(24)));
  this->receive_(frame(FAN, DAIKIN_BRC_IR_DRY_FAN_TEMP_C));
  EXPECT_EQ(this->climate_.mode, climate::CLIMATE_MODE_FAN_ONLY);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 24.0f);
}

TEST_F(DaikinBrcReceiveTest, DryFrameKeepsTheTargetTemperature) {
  this->receive_(frame(COOL, celsius(24)));
  this->receive_(frame(DRY, DAIKIN_BRC_IR_DRY_FAN_TEMP_C));
  EXPECT_EQ(this->climate_.mode, climate::CLIMATE_MODE_DRY);
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 24.0f);
}

TEST_F(DaikinBrcReceiveTest, OffFrameFromDryOrFanKeepsTheTargetTemperature) {
  for (uint8_t mode_bits : {DAIKIN_BRC_MODE_DRY, DAIKIN_BRC_MODE_FAN}) {
    SCOPED_TRACE(mode_bits);
    this->receive_(frame(COOL, celsius(24)));
    this->receive_(frame(DAIKIN_BRC_MODE_ON | mode_bits, DAIKIN_BRC_IR_DRY_FAN_TEMP_C));
    // Turning the unit off keeps the mode bits and the placeholder temperature, only the power bit is cleared
    this->receive_(frame(mode_bits, DAIKIN_BRC_IR_DRY_FAN_TEMP_C));
    EXPECT_EQ(this->climate_.mode, climate::CLIMATE_MODE_OFF);
    EXPECT_FLOAT_EQ(this->climate_.target_temperature, 24.0f);
  }
}

TEST_F(DaikinBrcReceiveTest, FahrenheitFanFrameKeepsTheTargetTemperature) {
  this->climate_.set_fahrenheit(true);
  this->receive_(frame(COOL, 77));
  ASSERT_FLOAT_EQ(this->climate_.target_temperature, 25.0f);
  this->receive_(frame(FAN, DAIKIN_BRC_IR_DRY_FAN_TEMP_F));
  EXPECT_FLOAT_EQ(this->climate_.target_temperature, 25.0f);
}

}  // namespace esphome::daikin_brc::testing
