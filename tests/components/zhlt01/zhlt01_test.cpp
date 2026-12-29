#include <gtest/gtest.h>
#include <array>
#include "esphome/components/zhlt01/zhlt01.h"

namespace esphome::zhlt01::testing {

static constexpr size_t FRAME_LENGTH = 12;

class ZHLT01ReceiveTest : public ::testing::Test {
 protected:
  // A remote frame: every even byte is the inverse of the command byte after it, byte 11 is the remote ID.
  static std::array<uint8_t, FRAME_LENGTH> frame(uint8_t byte3, uint8_t byte7, uint8_t byte9) {
    std::array<uint8_t, FRAME_LENGTH> frame{};
    frame[3] = byte3;
    frame[7] = byte7;
    frame[9] = byte9;
    frame[11] = 0xD5;
    for (size_t i = 0; i < FRAME_LENGTH; i += 2)
      frame[i] = ~frame[i + 1];
    return frame;
  }

  // Header, 12 bytes least significant bit first, footer mark.
  void receive_(const std::array<uint8_t, FRAME_LENGTH> &frame) {
    remote_base::RawTimings timings{AC1_HDR_MARK, -static_cast<int32_t>(AC1_HDR_SPACE)};
    for (uint8_t byte : frame) {
      for (uint8_t bit = 0; bit < 8; bit++) {
        timings.push_back(AC1_BIT_MARK);
        timings.push_back(
            -static_cast<int32_t>(byte & (1 << bit) ? AC1_BIT_TIMINGS.one_space : AC1_BIT_TIMINGS.zero_space));
      }
    }
    timings.push_back(AC1_BIT_MARK);
    remote_base::RemoteReceiveData data(timings, 25, remote_base::TOLERANCE_MODE_PERCENTAGE);
    ASSERT_TRUE(static_cast<remote_base::RemoteReceiverListener &>(this->climate_).on_receive(data));
  }

  static constexpr uint8_t ON_FIXED = AC1_POWER_ON | AC1_HDIR_FIXED | AC1_VDIR_FIXED;
  static constexpr uint8_t COOL_24 = AC1_MODE_COOL | (24 - 16);

  ZHLT01Climate climate_;
};

TEST_F(ZHLT01ReceiveTest, TurboFrameSetsBoost) {
  this->receive_(frame(AC1_FAN_TURBO, ON_FIXED | AC1_FAN3, COOL_24));
  EXPECT_EQ(this->climate_.preset, climate::CLIMATE_PRESET_BOOST);
  EXPECT_EQ(this->climate_.fan_mode, climate::CLIMATE_FAN_HIGH);
}

TEST_F(ZHLT01ReceiveTest, FrameWithoutTurboClearsBoost) {
  this->receive_(frame(AC1_FAN_TURBO, ON_FIXED | AC1_FAN3, COOL_24));
  ASSERT_EQ(this->climate_.preset, climate::CLIMATE_PRESET_BOOST);
  this->receive_(frame(0x00, ON_FIXED | AC1_FAN2, COOL_24));
  EXPECT_EQ(this->climate_.preset, climate::CLIMATE_PRESET_NONE);
  EXPECT_EQ(this->climate_.fan_mode, climate::CLIMATE_FAN_MEDIUM);
}

TEST_F(ZHLT01ReceiveTest, FrameWithoutSilentClearsSleep) {
  this->receive_(frame(0x00, ON_FIXED | AC1_FAN_SILENT, COOL_24));
  ASSERT_EQ(this->climate_.preset, climate::CLIMATE_PRESET_SLEEP);
  this->receive_(frame(0x00, ON_FIXED | AC1_FAN_AUTO, COOL_24));
  EXPECT_EQ(this->climate_.preset, climate::CLIMATE_PRESET_NONE);
  EXPECT_EQ(this->climate_.fan_mode, climate::CLIMATE_FAN_AUTO);
}

TEST_F(ZHLT01ReceiveTest, FrameWithUnknownFanCodeStillClearsThePreset) {
  this->receive_(frame(AC1_FAN_TURBO, ON_FIXED | AC1_FAN3, COOL_24));
  ASSERT_EQ(this->climate_.preset, climate::CLIMATE_PRESET_BOOST);
  // 0x80 is not a fan code the remote sends; the fan mode is kept, but the frame has no turbo bit.
  this->receive_(frame(0x00, ON_FIXED | 0x80, COOL_24));
  EXPECT_EQ(this->climate_.preset, climate::CLIMATE_PRESET_NONE);
  EXPECT_EQ(this->climate_.fan_mode, climate::CLIMATE_FAN_HIGH);
}

}  // namespace esphome::zhlt01::testing
