#include <gtest/gtest.h>
#include <vector>

#include "esphome/components/daikin_brc52a61/daikin_brc52a61.h"

namespace esphome::daikin_brc52a61::testing {

// Records the last transmission instead of sending it
class CapturingTransmitter : public remote_base::RemoteTransmitterBase {
 public:
  CapturingTransmitter() : RemoteTransmitterBase(nullptr) {}
  remote_base::RawTimings last;

 protected:
  void send_internal(uint32_t, uint32_t) override { this->last = this->temp_.get_data(); }
};

// The class is final, so explicit instantiation, which skips access checks, reaches its protected transmit_state().
template<void (DaikinBrc52a61Climate::*M)()> struct Transmit {
  friend void transmit(DaikinBrc52a61Climate &climate) { (climate.*M)(); }
};
void transmit(DaikinBrc52a61Climate &climate);
template struct Transmit<&DaikinBrc52a61Climate::transmit_state>;

using Frame = std::vector<uint8_t>;

// Two leader pairs, a header pair, a mark and a short or long space per bit (least significant first), the footer
remote_base::RawTimings encode(const Frame &frame) {
  remote_base::RawTimings timings{9800, -9800, 9800, -9800, 4600, -2500};
  for (uint8_t byte : frame) {
    for (uint8_t bit = 0; bit < 8; bit++) {
      timings.push_back(400);
      timings.push_back(byte & (1 << bit) ? -920 : -340);
    }
  }
  timings.insert(timings.end(), {400, -20000, 4600});
  return timings;
}

// A frame with the nibble checksum in the high nibble of the last byte
Frame with_checksum(Frame f) {
  uint8_t sum = f[7] & 0x0F;
  for (size_t i = 0; i < 7; i++)
    sum += (f[i] >> 4) + (f[i] & 0x0F);
  f[7] = (f[7] & 0x0F) | (sum << 4);
  return f;
}

// Cool, fan medium, 22 C, clock 07:20, no timers; `toggle` sets the remote's power toggle bit.
Frame remote_frame(bool toggle) {
  return with_checksum({0x16, 0x42, 0x20, 0x07, 0, 0, 0x22, static_cast<uint8_t>(toggle ? 0x0C : 0x04)});
}

struct Fixture {
  DaikinBrc52a61Climate sut;
  CapturingTransmitter transmitter;

  explicit Fixture(climate::ClimateMode mode) {
    this->sut.set_transmitter(&this->transmitter);
    this->sut.mode = mode;
    this->sut.target_temperature = 25;
    this->sut.fan_mode = climate::CLIMATE_FAN_AUTO;
  }

  bool receive(const remote_base::RawTimings &timings) {
    // The receiver calls through the listener interface, where on_receive is public
    return static_cast<remote_base::RemoteReceiverListener &>(this->sut).on_receive(
        remote_base::RemoteReceiveData(timings, 25, remote_base::TOLERANCE_MODE_PERCENTAGE));
  }
};

TEST(DaikinBrc52a61Tests, OwnFramesSetThePowerState) {
  struct Case {
    climate::ClimateMode sent;
    climate::ClimateMode before;
  };
  for (const auto &c : {Case{climate::CLIMATE_MODE_HEAT, climate::CLIMATE_MODE_OFF},
                        Case{climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_COOL},
                        Case{climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_OFF}}) {
    SCOPED_TRACE(static_cast<int>(c.sent));
    Fixture f(c.sent);
    f.sut.target_temperature = 21;
    f.sut.fan_mode = climate::CLIMATE_FAN_HIGH;
    f.sut.swing_mode = climate::CLIMATE_SWING_VERTICAL;
    transmit(f.sut);

    Fixture g(c.before);
    EXPECT_TRUE(g.receive(f.transmitter.last));
    EXPECT_EQ(g.sut.mode, c.sent);
    EXPECT_FLOAT_EQ(g.sut.target_temperature, 21.0f);
    EXPECT_EQ(g.sut.fan_mode, climate::CLIMATE_FAN_HIGH);
    EXPECT_EQ(g.sut.swing_mode, climate::CLIMATE_SWING_VERTICAL);
  }
}

TEST(DaikinBrc52a61Tests, RemoteFramesKeepOrToggleThePower) {
  struct Case {
    const char *name;
    climate::ClimateMode before;
    bool toggle;
    climate::ClimateMode after;
  };
  const Case cases[] = {
      {"setting while off", climate::CLIMATE_MODE_OFF, false, climate::CLIMATE_MODE_OFF},
      {"setting while on", climate::CLIMATE_MODE_HEAT, false, climate::CLIMATE_MODE_COOL},
      {"power button while off", climate::CLIMATE_MODE_OFF, true, climate::CLIMATE_MODE_COOL},
      {"power button while on", climate::CLIMATE_MODE_HEAT, true, climate::CLIMATE_MODE_OFF},
  };
  for (const auto &c : cases) {
    SCOPED_TRACE(c.name);
    Fixture f(c.before);
    EXPECT_TRUE(f.receive(encode(remote_frame(c.toggle))));
    EXPECT_EQ(f.sut.mode, c.after);
    EXPECT_FLOAT_EQ(f.sut.target_temperature, 22.0f);
    EXPECT_EQ(f.sut.fan_mode, climate::CLIMATE_FAN_MEDIUM);
  }
}

TEST(DaikinBrc52a61Tests, ReadsTheIRremoteESP8266KnownGoodFrame) {
  // kDaikin64KnownGoodState 0x7C16161607204216, least significant byte first: cool, fan medium, 16 C, power toggle.
  Fixture f(climate::CLIMATE_MODE_OFF);
  EXPECT_TRUE(f.receive(encode({0x16, 0x42, 0x20, 0x07, 0x16, 0x16, 0x16, 0x7C})));
  EXPECT_EQ(f.sut.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_FLOAT_EQ(f.sut.target_temperature, 16.0f);
  EXPECT_EQ(f.sut.fan_mode, climate::CLIMATE_FAN_MEDIUM);
}

TEST(DaikinBrc52a61Tests, TurboIsReadAsHighAndHighSendsHigh) {
  Fixture f(climate::CLIMATE_MODE_COOL);
  EXPECT_TRUE(f.receive(encode(with_checksum({0x16, 0x32, 0x20, 0x07, 0, 0, 0x22, 0x04}))));
  EXPECT_EQ(f.sut.fan_mode, climate::CLIMATE_FAN_HIGH);

  transmit(f.sut);
  Fixture g(climate::CLIMATE_MODE_COOL);
  g.sut.fan_mode = climate::CLIMATE_FAN_AUTO;
  EXPECT_TRUE(g.receive(f.transmitter.last));
  EXPECT_EQ(g.sut.fan_mode, climate::CLIMATE_FAN_HIGH);
  // The high code, not turbo, went out: fan in the high nibble of byte 1 (bits 8-15, one mark and space per bit).
  uint8_t byte1 = 0;
  for (size_t bit = 0; bit < 8; bit++) {
    if (-f.transmitter.last[6 + 2 * (8 + bit) + 1] > 600)
      byte1 |= 1 << bit;
  }
  EXPECT_EQ(byte1 >> 4, 0x02);
}

TEST(DaikinBrc52a61Tests, RejectsBadFrames) {
  for (const Frame &frame :
       {Frame{0x16, 0x42, 0x20, 0x07, 0x16, 0x16, 0x16, 0x6C}, Frame{0x17, 0x42, 0x20, 0x07, 0x16, 0x16, 0x16, 0x8C}}) {
    Fixture f(climate::CLIMATE_MODE_HEAT);
    EXPECT_FALSE(f.receive(encode(frame)));
    EXPECT_EQ(f.sut.mode, climate::CLIMATE_MODE_HEAT);
    EXPECT_FLOAT_EQ(f.sut.target_temperature, 25.0f);
  }
}

}  // namespace esphome::daikin_brc52a61::testing
