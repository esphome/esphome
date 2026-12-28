#include <gtest/gtest.h>
#include <array>
#include "esphome/components/mitsubishi/mitsubishi.h"

namespace esphome::mitsubishi::testing {

TEST(MitsubishiClimateTest, HeatCoolOverrideAdvertisedWithoutHeat) {
  MitsubishiClimate climate;
  climate.set_supports_heat(false);
  climate.set_supports_cool(true);
  climate.set_supports_heat_cool(true);
  auto traits = climate.get_traits();
  EXPECT_TRUE(traits.supports_mode(climate::CLIMATE_MODE_HEAT_COOL));
  EXPECT_FALSE(traits.supports_mode(climate::CLIMATE_MODE_HEAT));
}

TEST(MitsubishiClimateTest, HeatCoolOverrideHiddenWithHeatAndCool) {
  MitsubishiClimate climate;
  climate.set_supports_heat(true);
  climate.set_supports_cool(true);
  climate.set_supports_heat_cool(false);
  auto traits = climate.get_traits();
  EXPECT_FALSE(traits.supports_mode(climate::CLIMATE_MODE_HEAT_COOL));
  EXPECT_TRUE(traits.supports_mode(climate::CLIMATE_MODE_HEAT));
  EXPECT_TRUE(traits.supports_mode(climate::CLIMATE_MODE_COOL));
}

TEST(MitsubishiClimateTest, FanModesFor3Levels) {
  MitsubishiClimate climate;
  climate.set_fan_mode(MITSUBISHI_FAN_3L);
  auto traits = climate.get_traits();
  EXPECT_TRUE(traits.supports_fan_mode(climate::CLIMATE_FAN_AUTO));
  EXPECT_TRUE(traits.supports_fan_mode(climate::CLIMATE_FAN_LOW));
  EXPECT_TRUE(traits.supports_fan_mode(climate::CLIMATE_FAN_MEDIUM));
  EXPECT_TRUE(traits.supports_fan_mode(climate::CLIMATE_FAN_HIGH));
  EXPECT_FALSE(traits.supports_fan_mode(climate::CLIMATE_FAN_MIDDLE));
  EXPECT_FALSE(traits.supports_fan_mode(climate::CLIMATE_FAN_QUIET));
}

TEST(MitsubishiClimateTest, FanModesFor4Levels) {
  MitsubishiClimate climate;
  climate.set_fan_mode(MITSUBISHI_FAN_4L);
  auto traits = climate.get_traits();
  EXPECT_TRUE(traits.supports_fan_mode(climate::CLIMATE_FAN_MIDDLE));
  EXPECT_FALSE(traits.supports_fan_mode(climate::CLIMATE_FAN_QUIET));
}

TEST(MitsubishiClimateTest, FanModesForQuietAnd4Levels) {
  MitsubishiClimate climate;
  climate.set_fan_mode(MITSUBISHI_FAN_Q4L);
  auto traits = climate.get_traits();
  EXPECT_TRUE(traits.supports_fan_mode(climate::CLIMATE_FAN_MIDDLE));
  EXPECT_TRUE(traits.supports_fan_mode(climate::CLIMATE_FAN_QUIET));
}

TEST(MitsubishiClimateTest, FanModesFollowTheLastSetFanMode) {
  MitsubishiClimate climate;
  climate.set_fan_mode(MITSUBISHI_FAN_Q4L);
  climate.set_fan_mode(MITSUBISHI_FAN_3L);
  auto traits = climate.get_traits();
  EXPECT_FALSE(traits.supports_fan_mode(climate::CLIMATE_FAN_MIDDLE));
  EXPECT_FALSE(traits.supports_fan_mode(climate::CLIMATE_FAN_QUIET));
  EXPECT_TRUE(traits.supports_fan_mode(climate::CLIMATE_FAN_HIGH));
}

// Frame timings, as mitsubishi.cpp sends them
static constexpr int32_t HEADER_MARK = 3500;
static constexpr int32_t HEADER_SPACE = 1700;
static constexpr int32_t BIT_MARK = 430;
static constexpr int32_t ONE_SPACE = 1250;
static constexpr int32_t ZERO_SPACE = 390;
static constexpr size_t FRAME_SIZE = 18;
using Frame = std::array<uint8_t, FRAME_SIZE>;

class CapturingTransmitter : public remote_base::RemoteTransmitterBase {
 public:
  CapturingTransmitter() : RemoteTransmitterBase(nullptr) {}
  const remote_base::RawTimings &timings() const { return this->temp_.get_data(); }

 protected:
  void send_internal(uint32_t send_times, uint32_t send_wait) override {}
};

class MitsubishiReceiveTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->climate_.set_transmitter(&this->transmitter_);
    this->climate_.set_fan_mode(MITSUBISHI_FAN_3L);
    this->climate_.mode = climate::CLIMATE_MODE_OFF;
    this->climate_.target_temperature = 20;
  }

  // The first frame of the last transmission: the header takes two timings and every bit two more
  Frame sent_frame_() const {
    const auto &timings = this->transmitter_.timings();
    Frame frame{};
    for (size_t bit = 0; bit < FRAME_SIZE * 8; bit++) {
      if (timings[2 + bit * 2 + 1] == -ONE_SPACE)
        frame[bit / 8] |= 1 << (bit % 8);
    }
    return frame;
  }

  void send_(climate::ClimateMode mode, float temperature, climate::ClimatePreset preset) {
    auto call = this->climate_.make_call();
    call.set_mode(mode);
    call.set_target_temperature(temperature);
    call.set_preset(preset);
    call.perform();
  }

  // Header, 18 bytes least significant bit first, footer mark
  bool receive_(const Frame &frame) {
    remote_base::RawTimings timings{HEADER_MARK, -HEADER_SPACE};
    for (uint8_t byte : frame) {
      for (uint8_t bit = 0; bit < 8; bit++) {
        timings.push_back(BIT_MARK);
        timings.push_back(byte & (1 << bit) ? -ONE_SPACE : -ZERO_SPACE);
      }
    }
    timings.push_back(BIT_MARK);
    remote_base::RemoteReceiveData data(timings, 25, remote_base::TOLERANCE_MODE_PERCENTAGE);
    return static_cast<remote_base::RemoteReceiverListener &>(this->climate_).on_receive(data);
  }

  static uint8_t checksum_(const Frame &frame) {
    uint8_t sum = 0;
    for (size_t i = 0; i < FRAME_SIZE - 1; i++)
      sum += frame[i];
    return sum;
  }

  MitsubishiClimate climate_;
  CapturingTransmitter transmitter_;
};

TEST_F(MitsubishiReceiveTest, AcceptsAFrameWithAValidChecksum) {
  this->send_(climate::CLIMATE_MODE_COOL, 22, climate::CLIMATE_PRESET_NONE);
  const Frame frame = this->sent_frame_();
  ASSERT_EQ(frame[FRAME_SIZE - 1], checksum_(frame));
  this->climate_.mode = climate::CLIMATE_MODE_OFF;
  this->climate_.target_temperature = 20;

  EXPECT_TRUE(this->receive_(frame));
  EXPECT_EQ(this->climate_.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(this->climate_.target_temperature, 22);
}

TEST_F(MitsubishiReceiveTest, RejectsAFrameWithABadChecksum) {
  this->send_(climate::CLIMATE_MODE_COOL, 22, climate::CLIMATE_PRESET_NONE);
  Frame frame = this->sent_frame_();
  // One flipped bit in the temperature byte, as a noisy capture gives: 22 C becomes 30 C
  frame[7] ^= 0x08;
  this->climate_.mode = climate::CLIMATE_MODE_OFF;
  this->climate_.target_temperature = 20;

  EXPECT_FALSE(this->receive_(frame));
  EXPECT_EQ(this->climate_.mode, climate::CLIMATE_MODE_OFF);
  EXPECT_EQ(this->climate_.target_temperature, 20);
}

}  // namespace esphome::mitsubishi::testing
