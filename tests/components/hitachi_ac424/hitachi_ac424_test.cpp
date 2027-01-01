#include <gtest/gtest.h>
#include "esphome/components/hitachi_ac424/hitachi_ac424.h"

namespace esphome::hitachi_ac424::testing {

class CapturingTransmitter : public remote_base::RemoteTransmitterBase {
 public:
  CapturingTransmitter() : RemoteTransmitterBase(nullptr) {}
  const remote_base::RemoteTransmitData &data() const { return this->temp_; }

 protected:
  void send_internal(uint32_t send_times, uint32_t send_wait) override {}
};

class HitachiAc424Test : public ::testing::Test {
 protected:
  void SetUp() override {
    this->climate_.set_transmitter(&this->transmitter_);
    this->climate_.mode = climate::CLIMATE_MODE_COOL;
    this->climate_.target_temperature = 24;
    this->climate_.fan_mode = climate::CLIMATE_FAN_MEDIUM;
    this->climate_.swing_mode = climate::CLIMATE_SWING_HORIZONTAL;
  }

  HitachiClimate climate_;
  CapturingTransmitter transmitter_;
};

TEST_F(HitachiAc424Test, TransmitIncludesLeaderBeforeHeaderAndPayload) {
  auto call = this->climate_.make_call();
  call.set_mode(climate::CLIMATE_MODE_COOL);
  call.set_target_temperature(22);
  call.perform();

  const auto &tx = this->transmitter_.data();
  const auto &timings = tx.get_data();
  EXPECT_EQ(tx.get_carrier_frequency(), HITACHI_AC424_FREQ);
  ASSERT_EQ(timings.size(), 2u + 2u + HITACHI_AC424_BITS * 2u + 2u);
  EXPECT_EQ(timings[0], static_cast<int32_t>(HITACHI_AC424_LDR_MARK));
  EXPECT_EQ(timings[1], -static_cast<int32_t>(HITACHI_AC424_LDR_SPACE));
  EXPECT_EQ(timings[2], static_cast<int32_t>(HITACHI_AC424_HDR_MARK));
  EXPECT_EQ(timings[3], -static_cast<int32_t>(HITACHI_AC424_HDR_SPACE));
  EXPECT_EQ(timings[timings.size() - 2], static_cast<int32_t>(HITACHI_AC424_BIT_MARK));
  EXPECT_EQ(timings[timings.size() - 1], -static_cast<int32_t>(HITACHI_AC424_MIN_GAP));
}

TEST_F(HitachiAc424Test, OnReceiveDecodesFrameWithLeader) {
  auto call = this->climate_.make_call();
  call.set_mode(climate::CLIMATE_MODE_HEAT);
  call.set_target_temperature(25);
  call.set_fan_mode(climate::CLIMATE_FAN_HIGH);
  call.set_swing_mode(climate::CLIMATE_SWING_OFF);
  call.perform();

  const auto &timings = this->transmitter_.data().get_data();
  remote_base::RemoteReceiveData data(timings, 25, remote_base::TOLERANCE_MODE_PERCENTAGE);

  HitachiClimate receiver;
  ASSERT_TRUE(static_cast<remote_base::RemoteReceiverListener &>(receiver).on_receive(data));
  EXPECT_EQ(receiver.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_FLOAT_EQ(receiver.target_temperature, 25.0f);
  EXPECT_EQ(receiver.fan_mode, climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(receiver.swing_mode, climate::CLIMATE_SWING_OFF);
}

TEST_F(HitachiAc424Test, OnReceiveDecodesMeasuredRemoteLeader) {
  auto call = this->climate_.make_call();
  call.set_mode(climate::CLIMATE_MODE_COOL);
  call.set_target_temperature(21);
  call.perform();

  remote_base::RawTimings timings = this->transmitter_.data().get_data();
  // Measured timings from original RAR-5M2 remote (issue #21618).
  timings[0] = 30624;
  timings[1] = -51114;
  timings[2] = 3324;
  timings[3] = -1694;
  remote_base::RemoteReceiveData data(timings, 25, remote_base::TOLERANCE_MODE_PERCENTAGE);

  HitachiClimate receiver;
  ASSERT_TRUE(static_cast<remote_base::RemoteReceiverListener &>(receiver).on_receive(data));
  EXPECT_EQ(receiver.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_FLOAT_EQ(receiver.target_temperature, 21.0f);
}

TEST_F(HitachiAc424Test, OnReceiveDecodesFrameWithoutLeader) {
  auto call = this->climate_.make_call();
  call.set_mode(climate::CLIMATE_MODE_DRY);
  call.set_target_temperature(23);
  call.perform();

  const auto &full = this->transmitter_.data().get_data();
  remote_base::RawTimings without_leader(full.begin() + 2, full.end());
  remote_base::RemoteReceiveData data(without_leader, 25, remote_base::TOLERANCE_MODE_PERCENTAGE);

  HitachiClimate receiver;
  ASSERT_TRUE(static_cast<remote_base::RemoteReceiverListener &>(receiver).on_receive(data));
  EXPECT_EQ(receiver.mode, climate::CLIMATE_MODE_DRY);
  EXPECT_FLOAT_EQ(receiver.target_temperature, 23.0f);
}

TEST_F(HitachiAc424Test, OnReceiveRejectsLoneLeaderWithoutHeader) {
  remote_base::RawTimings lone_leader{static_cast<int32_t>(HITACHI_AC424_LDR_MARK),
                                      -static_cast<int32_t>(HITACHI_AC424_LDR_SPACE)};
  remote_base::RemoteReceiveData data(lone_leader, 25, remote_base::TOLERANCE_MODE_PERCENTAGE);

  HitachiClimate receiver;
  EXPECT_FALSE(static_cast<remote_base::RemoteReceiverListener &>(receiver).on_receive(data));
}

}  // namespace esphome::hitachi_ac424::testing
