#include <gtest/gtest.h>
#include <cmath>
#include <cstdint>
#include <new>
#include <vector>

#include "esphome/components/pd_pioneer_ir/pd_pioneer_ir.h"
#include "esphome/components/remote_base/pd_pioneer_protocol.h"
#include "esphome/components/remote_base/remote_base.h"
#include "esphome/core/application.h"
#include "esphome/core/preferences.h"

namespace esphome::pd_pioneer_ir::testing {

using remote_base::PDPioneerData;
using Frame = std::vector<uint8_t>;

static constexpr uint32_t TOLERANCE_PERCENT = 25;
static constexpr uint8_t FRAME_SIZE = PDPioneerData::FRAME_SIZE;

class CapturingTransmitter : public remote_base::RemoteTransmitterBase {
 public:
  CapturingTransmitter() : RemoteTransmitterBase(nullptr) {}
  std::vector<remote_base::RawTimings> frames;

 protected:
  void send_internal(uint32_t send_times, uint32_t send_wait) override {
    this->frames.push_back(this->temp_.get_data());
  }
};

/// Fill in the checksum: the sum of the first 13 values, plus 15 for an odd burst
static Frame finalized(Frame frame) {
  uint8_t sum = frame[3] == 0x02 ? 15 : 0;
  for (size_t idx = 0; idx < FRAME_SIZE - 1; idx++)
    sum += frame[idx];
  frame[FRAME_SIZE - 1] = sum;
  return frame;
}

static Frame odd_frame(uint8_t fan5, uint8_t fan6, uint8_t swing) {
  return finalized({0x23, 0xCB, 0x26, 0x02, 0x00, fan5, fan6, swing, 0xC3, 0x00, 0x00, 0x00, 0x00, 0x00});
}

static Frame even_frame(uint8_t power, uint8_t mode, uint8_t temp, uint8_t fan8, uint8_t byte12) {
  return finalized({0x23, 0xCB, 0x26, 0x01, 0x00, power, mode, temp, fan8, 0x00, 0x00, 0x00, byte12, 0x00});
}

static remote_base::RawTimings encode(const Frame &frame) {
  remote_base::RemoteTransmitData data;
  remote_base::PDPioneerProtocol().encode(&data, PDPioneerData(frame));
  return data.get_data();
}

/// RemoteReceiveData keeps a reference to the timings, so they must outlive it
static remote_base::RemoteReceiveData rx(const remote_base::RawTimings &raw) {
  return remote_base::RemoteReceiveData(raw, TOLERANCE_PERCENT, remote_base::TOLERANCE_MODE_PERCENTAGE);
}

static Frame decode(const remote_base::RawTimings &raw) {
  const auto decoded = remote_base::PDPioneerProtocol().decode(rx(raw));
  EXPECT_TRUE(decoded.has_value());
  if (!decoded.has_value())
    return {};
  return Frame(decoded->data(), decoded->data() + FRAME_SIZE);
}

/// The display switch as generated with publish="after"
class DisplaySwitch : public switch_::Switch {
 public:
  explicit DisplaySwitch(PDPioneerIR *climate) : climate_(climate) {}

 protected:
  void write_state(bool state) override {
    this->climate_->set_display_on(state);
    this->publish_state(state);
  }
  PDPioneerIR *climate_;
};

struct Fixture {
  CapturingTransmitter transmitter;
  PDPioneerIR climate;
  DisplaySwitch display{&this->climate};
  float target_at_display_publish{NAN};

  explicit Fixture(optional<switch_::SwitchRestoreMode> display_restore = {}, bool inverted = false) {
    if (display_restore.has_value()) {
      this->display.set_restore_mode(*display_restore);
      this->display.set_inverted(inverted);
      this->climate.set_display_switch(&this->display);
      this->display.add_on_state_callback(
          [this](bool) { this->target_at_display_publish = this->climate.target_temperature; });
    }
    // A second fixture in the same test would otherwise restore what the first saved
    if (global_preferences != nullptr)
      global_preferences->reset();
    this->climate.set_transmitter(&this->transmitter);
    static_cast<Component &>(this->climate).setup();
  }

  void command(climate::ClimateMode mode, float temperature, climate::ClimateFanMode fan,
               climate::ClimateSwingMode swing = climate::CLIMATE_SWING_OFF,
               climate::ClimatePreset preset = climate::CLIMATE_PRESET_NONE) {
    auto call = this->climate.make_call();
    call.set_mode(mode);
    call.set_target_temperature(temperature);
    call.set_fan_mode(fan);
    call.set_swing_mode(swing);
    call.set_preset(preset);
    call.perform();
  }

  void command_custom_fan(climate::ClimateMode mode, float temperature, const char *fan) {
    auto call = this->climate.make_call();
    call.set_mode(mode);
    call.set_target_temperature(temperature);
    call.set_fan_mode(fan);
    call.perform();
  }

  /// The odd and even bursts of the last command, decoded by the protocol
  std::pair<Frame, Frame> last_pair() const {
    EXPECT_GE(this->transmitter.frames.size(), 2u);
    if (this->transmitter.frames.size() < 2)
      return {};
    const size_t n = this->transmitter.frames.size();
    return {decode(this->transmitter.frames[n - 2]), decode(this->transmitter.frames[n - 1])};
  }

  bool receive(const remote_base::RawTimings &raw) {
    // The receiver calls through the listener interface, where on_receive is public
    return static_cast<remote_base::RemoteReceiverListener &>(this->climate).on_receive(rx(raw));
  }

  bool receive(const Frame &frame) { return this->receive(encode(frame)); }
};

TEST(PDPioneerIR, ProtocolRoundTripsAFrame) {
  const Frame frame = even_frame(0x24, 0x03, 0x07, 0x05, 0x80);
  EXPECT_EQ(decode(encode(frame)), frame);
  const Frame odd = odd_frame(0x40, 0xC0, 0x00);
  EXPECT_EQ(decode(encode(odd)), odd);
}

TEST(PDPioneerIR, ProtocolRejectsBadChecksumAndUnknownBurst) {
  Frame frame = even_frame(0x24, 0x03, 0x07, 0x05, 0x80);
  frame[13] ^= 0x01;
  const remote_base::RawTimings bad = encode(frame);
  EXPECT_FALSE(remote_base::PDPioneerProtocol().decode(rx(bad)).has_value());
  Frame unknown = even_frame(0x24, 0x03, 0x07, 0x05, 0x80);
  unknown[3] = 0x03;
  unknown = finalized(unknown);
  const remote_base::RawTimings other = encode(unknown);
  EXPECT_FALSE(remote_base::PDPioneerProtocol().decode(rx(other)).has_value());
}

TEST(PDPioneerIR, EncodesEachMode) {
  struct Case {
    climate::ClimateMode mode;
    uint8_t code;
  };
  // 24 C: 31.75 - 24 = 7.75, position 7 = 7, bit 2 of position 12 clear
  static constexpr Case CASES[] = {
      {climate::CLIMATE_MODE_COOL, 0x03},
      {climate::CLIMATE_MODE_HEAT, 0x01},
      {climate::CLIMATE_MODE_DRY, 0x02},
      {climate::CLIMATE_MODE_HEAT_COOL, 0x08},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(static_cast<int>(c.mode));
    Fixture f;
    f.command(c.mode, 24.0f, climate::CLIMATE_FAN_HIGH);
    const auto [odd, even] = f.last_pair();
    EXPECT_EQ(odd, odd_frame(0x40, 0xC0, 0x00));
    EXPECT_EQ(even, even_frame(0x24, c.code, 0x07, 0x05, 0x80));
  }
}

TEST(PDPioneerIR, FanOnlyCarriesNoTemperature) {
  Fixture f;
  f.command(climate::CLIMATE_MODE_FAN_ONLY, 24.0f, climate::CLIMATE_FAN_LOW);
  const auto [odd, even] = f.last_pair();
  EXPECT_EQ(odd, odd_frame(0x60, 0x40, 0x00));
  // Position 7 keeps the template value 0x0B and position 8 follows the fan
  EXPECT_EQ(even, even_frame(0x24, 0x07, 0x0B, 0x02, 0x80));
}

TEST(PDPioneerIR, EncodesOff) {
  Fixture f;
  f.command(climate::CLIMATE_MODE_OFF, 24.0f, climate::CLIMATE_FAN_HIGH);
  const auto [odd, even] = f.last_pair();
  EXPECT_EQ(odd, odd_frame(0x40, 0xC0, 0x00));
  EXPECT_EQ(even, even_frame(0xA0, 0x01, 0x0C, 0x05, 0x80));
}

TEST(PDPioneerIR, EncodesFanModes) {
  struct Case {
    climate::ClimateFanMode fan;
    uint8_t odd5;
    uint8_t odd6;
    uint8_t even8;
  };
  static constexpr Case CASES[] = {
      {climate::CLIMATE_FAN_AUTO, 0x40, 0x20, 0x00},
      {climate::CLIMATE_FAN_LOW, 0x60, 0x40, 0x02},
      {climate::CLIMATE_FAN_MEDIUM, 0x40, 0x60, 0x03},
      {climate::CLIMATE_FAN_HIGH, 0x40, 0xC0, 0x05},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(static_cast<int>(c.fan));
    Fixture f;
    f.command(climate::CLIMATE_MODE_COOL, 24.0f, c.fan);
    const auto [odd, even] = f.last_pair();
    EXPECT_EQ(odd, odd_frame(c.odd5, c.odd6, 0x00));
    EXPECT_EQ(even, even_frame(0x24, 0x03, 0x07, c.even8, 0x80));
  }
}

TEST(PDPioneerIR, EncodesEveryCustomFanMode) {
  struct Case {
    const char *name;
    uint8_t odd5;
    uint8_t odd6;
    uint8_t even8;
    uint8_t even6;
  };
  static constexpr Case CASES[] = {
      {"Oscillate", 0x40, 0x20, 0x00, 0x03}, {"Speed 1", 0x60, 0x40, 0x02, 0x03}, {"Speed 2", 0x40, 0x40, 0x02, 0x03},
      {"Speed 3", 0x40, 0x60, 0x03, 0x03},   {"Speed 4", 0x40, 0x80, 0x03, 0x03}, {"Speed 5", 0x40, 0xA0, 0x05, 0x03},
      {"Speed 6", 0x40, 0xC0, 0x05, 0x03},   {"Strong", 0x40, 0xC0, 0x05, 0x43},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.name);
    Fixture f;
    f.command_custom_fan(climate::CLIMATE_MODE_COOL, 24.0f, c.name);
    EXPECT_EQ(f.climate.get_custom_fan_mode(), c.name);
    EXPECT_FALSE(f.climate.fan_mode.has_value());
    const auto [odd, even] = f.last_pair();
    EXPECT_EQ(odd, odd_frame(c.odd5, c.odd6, 0x00));
    EXPECT_EQ(even, even_frame(0x24, c.even6, 0x07, c.even8, 0x80));
  }
}

TEST(PDPioneerIR, StrongIsSentInEveryModeButOff) {
  for (const auto mode : {climate::CLIMATE_MODE_HEAT, climate::CLIMATE_MODE_DRY, climate::CLIMATE_MODE_FAN_ONLY}) {
    SCOPED_TRACE(static_cast<int>(mode));
    Fixture f;
    f.command_custom_fan(mode, 24.0f, "Strong");
    EXPECT_NE(f.last_pair().second[6] & 0x40, 0);
  }
  Fixture off;
  off.command_custom_fan(climate::CLIMATE_MODE_OFF, 24.0f, "Strong");
  EXPECT_EQ(off.last_pair().second[6], 0x01);
}

TEST(PDPioneerIR, StandardFanModeReplacesCustomOne) {
  Fixture f;
  f.command_custom_fan(climate::CLIMATE_MODE_COOL, 24.0f, "Speed 4");
  EXPECT_TRUE(f.climate.has_custom_fan_mode());
  f.command(climate::CLIMATE_MODE_COOL, 24.0f, climate::CLIMATE_FAN_MEDIUM);
  EXPECT_FALSE(f.climate.has_custom_fan_mode());
  EXPECT_EQ(f.climate.fan_mode, climate::CLIMATE_FAN_MEDIUM);
  EXPECT_EQ(f.last_pair().first, odd_frame(0x40, 0x60, 0x00));
}

TEST(PDPioneerIR, ReceivesEachFanStepFromTheRemote) {
  struct Case {
    uint8_t odd5;
    uint8_t odd6;
    uint8_t even8;
    uint8_t even6;
    optional<climate::ClimateFanMode> standard;  // empty when a custom fan mode shows the step
    const char *custom;
  };
  static const Case CASES[] = {
      {0x40, 0x20, 0x00, 0x03, climate::CLIMATE_FAN_AUTO, nullptr},
      {0x60, 0x40, 0x02, 0x03, climate::CLIMATE_FAN_LOW, nullptr},
      {0x40, 0x40, 0x02, 0x03, {}, "Speed 2"},
      {0x40, 0x60, 0x03, 0x03, climate::CLIMATE_FAN_MEDIUM, nullptr},
      {0x40, 0x80, 0x03, 0x03, {}, "Speed 4"},
      {0x40, 0xA0, 0x05, 0x03, {}, "Speed 5"},
      {0x40, 0xC0, 0x05, 0x03, climate::CLIMATE_FAN_HIGH, nullptr},
      {0x40, 0xC0, 0x05, 0x43, {}, "Strong"},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.odd6 + (c.even6 << 8));
    Fixture f;
    EXPECT_FALSE(f.receive(odd_frame(c.odd5, c.odd6, 0x00)));
    EXPECT_TRUE(f.receive(even_frame(0x24, c.even6, 0x07, c.even8, 0x80)));
    // A Strong frame keeps its mode, which the flag in the mode byte used to hide
    EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_COOL);
    EXPECT_EQ(f.climate.fan_mode, c.standard);
    if (c.custom == nullptr) {
      EXPECT_FALSE(f.climate.has_custom_fan_mode());
    } else {
      EXPECT_EQ(f.climate.get_custom_fan_mode(), c.custom);
    }
  }
}

TEST(PDPioneerIR, ReceivedFanStepWithoutItsOddBurstShowsTheGroup) {
  Fixture f;
  // Position 8 of 0x05 is speeds 5 and 6, shown as the standard high mode
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x03, 0x07, 0x05, 0x80)));
  EXPECT_EQ(f.climate.fan_mode, climate::CLIMATE_FAN_HIGH);
  // Strong is carried by the even burst alone
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x43, 0x07, 0x05, 0x80)));
  EXPECT_EQ(f.climate.get_custom_fan_mode(), "Strong");
  // An odd burst from another group does not override the even burst
  EXPECT_FALSE(f.receive(odd_frame(0x60, 0x40, 0x00)));
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x03, 0x07, 0x03, 0x80)));
  EXPECT_EQ(f.climate.fan_mode, climate::CLIMATE_FAN_MEDIUM);
}

TEST(PDPioneerIR, OddBurstWhoseEvenBurstWasLostIsNotApplied) {
  // Sets the loop clock the component reads through App.get_loop_component_start_time()
  const auto set_loop_time = [](uint32_t now) { LoopBlockingGuard clock(nullptr, LOG_STR("test"), now); };
  Fixture f;
  // Speed 2 with horizontal swing, whose even burst is lost
  set_loop_time(1000);
  EXPECT_FALSE(f.receive(odd_frame(0x40, 0x40, 0x90)));
  // Speed 1's even burst, whose odd burst is lost, is in the same group but shows Low with no horizontal swing
  set_loop_time(4000);
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x03, 0x07, 0x02, 0x80)));
  EXPECT_EQ(f.climate.fan_mode, climate::CLIMATE_FAN_LOW);
  EXPECT_FALSE(f.climate.has_custom_fan_mode());
  EXPECT_EQ(f.climate.swing_mode, climate::CLIMATE_SWING_OFF);
  // A pair the receiver hears in full is still combined
  EXPECT_FALSE(f.receive(odd_frame(0x40, 0x40, 0x90)));
  set_loop_time(4200);
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x03, 0x07, 0x02, 0x80)));
  EXPECT_EQ(f.climate.get_custom_fan_mode(), "Speed 2");
  EXPECT_EQ(f.climate.swing_mode, climate::CLIMATE_SWING_HORIZONTAL);
}

TEST(PDPioneerIR, ReceivedFanStepKeepsTheNameAlreadyShown) {
  Fixture f;
  f.command_custom_fan(climate::CLIMATE_MODE_COOL, 24.0f, "Speed 3");
  EXPECT_FALSE(f.receive(odd_frame(0x40, 0x60, 0x00)));
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x03, 0x07, 0x03, 0x80)));
  EXPECT_EQ(f.climate.get_custom_fan_mode(), "Speed 3");
  EXPECT_FALSE(f.climate.fan_mode.has_value());
  // A different step replaces it
  EXPECT_FALSE(f.receive(odd_frame(0x40, 0x80, 0x00)));
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x03, 0x07, 0x03, 0x80)));
  EXPECT_EQ(f.climate.get_custom_fan_mode(), "Speed 4");
}

TEST(PDPioneerIR, ReceivedCustomStepReplacesTheStandardMode) {
  Fixture f;
  EXPECT_FALSE(f.receive(odd_frame(0x60, 0x40, 0x00)));
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x03, 0x07, 0x02, 0x80)));
  EXPECT_EQ(f.climate.fan_mode, climate::CLIMATE_FAN_LOW);
  EXPECT_FALSE(f.climate.has_custom_fan_mode());
  EXPECT_FALSE(f.receive(odd_frame(0x40, 0x40, 0x00)));
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x03, 0x07, 0x02, 0x80)));
  EXPECT_FALSE(f.climate.fan_mode.has_value());
  EXPECT_EQ(f.climate.get_custom_fan_mode(), "Speed 2");
  // And back to a standard mode
  EXPECT_FALSE(f.receive(odd_frame(0x40, 0x60, 0x00)));
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x03, 0x07, 0x03, 0x80)));
  EXPECT_EQ(f.climate.fan_mode, climate::CLIMATE_FAN_MEDIUM);
  EXPECT_FALSE(f.climate.has_custom_fan_mode());
}

TEST(PDPioneerIR, CustomFanModeIsReceivedBack) {
  Fixture sender;
  sender.command_custom_fan(climate::CLIMATE_MODE_HEAT, 22.0f, "Strong");
  Fixture receiver;
  const size_t n = sender.transmitter.frames.size();
  EXPECT_FALSE(receiver.receive(sender.transmitter.frames[n - 2]));
  EXPECT_TRUE(receiver.receive(sender.transmitter.frames[n - 1]));
  EXPECT_EQ(receiver.climate.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(receiver.climate.get_custom_fan_mode(), "Strong");
}

TEST(PDPioneerIR, EncodesSwing) {
  struct Case {
    climate::ClimateSwingMode swing;
    uint8_t odd7;
    uint8_t even8;
  };
  // Vertical swing also ORs 0x38 into the fan field of the even burst (0x05 for high)
  static constexpr Case CASES[] = {
      {climate::CLIMATE_SWING_VERTICAL, 0x08, 0x3D},
      {climate::CLIMATE_SWING_HORIZONTAL, 0x90, 0x05},
      {climate::CLIMATE_SWING_BOTH, 0x98, 0x3D},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(static_cast<int>(c.swing));
    Fixture f;
    f.command(climate::CLIMATE_MODE_COOL, 24.0f, climate::CLIMATE_FAN_HIGH, c.swing);
    const auto [odd, even] = f.last_pair();
    EXPECT_EQ(odd, odd_frame(0x40, 0xC0, c.odd7));
    EXPECT_EQ(even, even_frame(0x24, 0x03, 0x07, c.even8, 0x80));
  }
}

TEST(PDPioneerIR, SwingAndFanEncodeInAnyOrder) {
  ControlData fan_first;
  fan_first.set_fan_mode(climate::CLIMATE_FAN_LOW);
  fan_first.set_swing_mode(climate::CLIMATE_SWING_BOTH);
  fan_first.finalize();
  ControlData swing_first;
  swing_first.set_swing_mode(climate::CLIMATE_SWING_BOTH);
  swing_first.set_fan_mode(climate::CLIMATE_FAN_LOW);
  swing_first.finalize();
  EXPECT_EQ(swing_first.odd(), fan_first.odd());
  EXPECT_EQ(swing_first.even(), fan_first.even());
  EXPECT_EQ(swing_first.odd()[7], 0x98);
  EXPECT_EQ(swing_first.even()[8], 0x3A);
}

TEST(PDPioneerIR, EncodesTemperatureInHalfDegrees) {
  struct Case {
    float temperature;
    uint8_t byte7;
    uint8_t byte12;
  };
  // 31 - C in whole degrees, plus a bit for the half: 16 -> 15, 24.5 -> 7 with the bit set, 31 -> 0
  static constexpr Case CASES[] = {
      {16.0f, 0x0F, 0x80}, {24.0f, 0x07, 0x80}, {24.5f, 0x07, 0x84},
      {31.0f, 0x00, 0x80}, {10.0f, 0x0F, 0x80}, {35.0f, 0x00, 0x80},
  };
  for (const auto &c : CASES) {
    SCOPED_TRACE(c.temperature);
    Fixture f;
    f.command(climate::CLIMATE_MODE_COOL, c.temperature, climate::CLIMATE_FAN_HIGH);
    const auto [odd, even] = f.last_pair();
    EXPECT_EQ(even, even_frame(0x24, 0x03, c.byte7, 0x05, c.byte12));
  }
}

TEST(PDPioneerIR, EncodesEcoPreset) {
  Fixture f;
  f.command(climate::CLIMATE_MODE_COOL, 24.0f, climate::CLIMATE_FAN_HIGH, climate::CLIMATE_SWING_OFF,
            climate::CLIMATE_PRESET_ECO);
  const auto [odd, even] = f.last_pair();
  EXPECT_EQ(even, even_frame(0x25, 0x03, 0x07, 0x05, 0x80));
}

TEST(PDPioneerIR, OffWithEcoPresetStaysOff) {
  Fixture f;
  f.command(climate::CLIMATE_MODE_OFF, 24.0f, climate::CLIMATE_FAN_HIGH, climate::CLIMATE_SWING_OFF,
            climate::CLIMATE_PRESET_ECO);
  const auto [odd, even] = f.last_pair();
  EXPECT_EQ(even, even_frame(0xA0, 0x01, 0x0C, 0x05, 0x80));
}

TEST(PDPioneerIR, ReceivesAnOddAndEvenPair) {
  Fixture f;
  // The odd burst alone changes nothing; the even burst completes the command
  EXPECT_FALSE(f.receive(odd_frame(0x60, 0x40, 0x98)));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_OFF);
  EXPECT_TRUE(f.receive(even_frame(0x25, 0x01, 0x07, 0x3A, 0x84)));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 24.5f);
  EXPECT_EQ(f.climate.fan_mode, climate::CLIMATE_FAN_LOW);
  EXPECT_EQ(f.climate.swing_mode, climate::CLIMATE_SWING_BOTH);
  EXPECT_EQ(f.climate.preset, climate::CLIMATE_PRESET_ECO);
}

TEST(PDPioneerIR, ReceivesAnEvenBurstWithoutItsOddBurst) {
  Fixture f;
  // Position 8 is the medium fan code 0x03 with the vertical swing mask 0x38
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x03, 0x07, 0x3B, 0x80)));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(f.climate.fan_mode, climate::CLIMATE_FAN_MEDIUM);
  EXPECT_EQ(f.climate.swing_mode, climate::CLIMATE_SWING_VERTICAL);
  // Horizontal swing from an earlier pair does not carry over to an even burst whose odd burst was missed
  EXPECT_FALSE(f.receive(odd_frame(0x60, 0x40, 0x98)));
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x03, 0x07, 0x3A, 0x80)));
  EXPECT_EQ(f.climate.swing_mode, climate::CLIMATE_SWING_BOTH);
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x03, 0x07, 0x00, 0x80)));
  EXPECT_EQ(f.climate.fan_mode, climate::CLIMATE_FAN_AUTO);
  EXPECT_EQ(f.climate.swing_mode, climate::CLIMATE_SWING_OFF);
}

TEST(PDPioneerIR, ReceivedUnknownModeIsIgnored) {
  Fixture f;
  f.command(climate::CLIMATE_MODE_COOL, 22.0f, climate::CLIMATE_FAN_HIGH);
  // Mode byte 0x05 belongs to no mode of this remote
  EXPECT_FALSE(f.receive(even_frame(0x24, 0x05, 0x07, 0x05, 0x80)));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 22.0f);
}

TEST(PDPioneerIR, ReceivedTemperatureIsClamped) {
  Fixture f;
  // Position 7 above 0x0F would decode below the 16 C minimum
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x03, 0x1F, 0x05, 0x80)));
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 16.0f);
}

TEST(PDPioneerIR, ReceivedAutoModeIsIgnoredWithoutHeatCool) {
  Fixture f;
  f.climate.set_supports_heat_cool(false);
  f.command(climate::CLIMATE_MODE_COOL, 22.0f, climate::CLIMATE_FAN_HIGH);
  EXPECT_FALSE(f.receive(odd_frame(0x60, 0x40, 0x08)));
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x08, 0x07, 0x3A, 0x80)));
  // The mode stays as it was; the rest of the command still applies
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 24.0f);
  EXPECT_EQ(f.climate.fan_mode, climate::CLIMATE_FAN_LOW);
  EXPECT_EQ(f.climate.swing_mode, climate::CLIMATE_SWING_VERTICAL);
}

TEST(PDPioneerIR, ReceivedOffAndFanOnlyKeepTheTemperature) {
  Fixture f;
  f.command(climate::CLIMATE_MODE_COOL, 22.0f, climate::CLIMATE_FAN_HIGH);
  EXPECT_FALSE(f.receive(odd_frame(0x40, 0xC0, 0x00)));
  EXPECT_TRUE(f.receive(even_frame(0xA0, 0x01, 0x0C, 0x03, 0x80)));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_OFF);
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 22.0f);
  EXPECT_FALSE(f.receive(odd_frame(0x40, 0xC0, 0x00)));
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x07, 0x0B, 0x05, 0x80)));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_FAN_ONLY);
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 22.0f);
}

TEST(PDPioneerIR, TransmittedCommandIsReceivedBack) {
  Fixture sender;
  sender.command(climate::CLIMATE_MODE_DRY, 19.0f, climate::CLIMATE_FAN_MEDIUM, climate::CLIMATE_SWING_VERTICAL);
  Fixture receiver;
  const size_t n = sender.transmitter.frames.size();
  EXPECT_FALSE(receiver.receive(sender.transmitter.frames[n - 2]));
  EXPECT_TRUE(receiver.receive(sender.transmitter.frames[n - 1]));
  EXPECT_EQ(receiver.climate.mode, climate::CLIMATE_MODE_DRY);
  EXPECT_FLOAT_EQ(receiver.climate.target_temperature, 19.0f);
  EXPECT_EQ(receiver.climate.fan_mode, climate::CLIMATE_FAN_MEDIUM);
  EXPECT_EQ(receiver.climate.swing_mode, climate::CLIMATE_SWING_VERTICAL);
}

TEST(PDPioneerIR, AutoFanIsReceivedBack) {
  Fixture sender;
  sender.command(climate::CLIMATE_MODE_COOL, 24.0f, climate::CLIMATE_FAN_AUTO);
  Fixture receiver;
  const size_t n = sender.transmitter.frames.size();
  EXPECT_FALSE(receiver.receive(sender.transmitter.frames[n - 2]));
  EXPECT_TRUE(receiver.receive(sender.transmitter.frames[n - 1]));
  EXPECT_EQ(receiver.climate.fan_mode, climate::CLIMATE_FAN_AUTO);
}

TEST(PDPioneerIR, StaticCodeIsSentWithItsChecksum) {
  // A 13-byte code, filled and finalized as the transmit action does
  static const uint8_t CODE[] = {0x23, 0xCB, 0x26, 0x01, 0x00, 0x24, 0x03, 0x07, 0x05, 0x00, 0x00, 0x00, 0x80};
  remote_base::PDPioneerData data(CODE, sizeof(CODE));
  data.finalize();
  remote_base::RemoteTransmitData dst;
  remote_base::PDPioneerProtocol().encode(&dst, data);
  EXPECT_EQ(decode(dst.get_data()), even_frame(0x24, 0x03, 0x07, 0x05, 0x80));
}

// Even bursts captured from the remote's display button: 0x64 with the display off, 0x24 with it on
TEST(PDPioneerIR, DisplayOffSetsItsFlagOnTheNextCommand) {
  Fixture f;
  f.command(climate::CLIMATE_MODE_HEAT, 20.0f, climate::CLIMATE_FAN_HIGH);
  const size_t sent = f.transmitter.frames.size();
  f.climate.set_display_on(false);
  EXPECT_EQ(f.transmitter.frames.size(), sent + 2);
  EXPECT_EQ(f.last_pair().second, even_frame(0x64, 0x01, 0x0B, 0x05, 0x80));
  f.command(climate::CLIMATE_MODE_HEAT, 20.0f, climate::CLIMATE_FAN_HIGH, climate::CLIMATE_SWING_OFF,
            climate::CLIMATE_PRESET_ECO);
  EXPECT_EQ(f.last_pair().second, even_frame(0x65, 0x01, 0x0B, 0x05, 0x80));
  f.climate.set_display_on(true);
  EXPECT_EQ(f.last_pair().second, even_frame(0x25, 0x01, 0x0B, 0x05, 0x80));
}

TEST(PDPioneerIR, DisplayChangeWhileOffSendsNothing) {
  Fixture f;
  f.command(climate::CLIMATE_MODE_OFF, 20.0f, climate::CLIMATE_FAN_HIGH);
  const size_t sent = f.transmitter.frames.size();
  f.climate.set_display_on(false);
  EXPECT_EQ(f.transmitter.frames.size(), sent);
  // The off command never carries the flag; the next on command does
  f.command(climate::CLIMATE_MODE_OFF, 20.0f, climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(f.last_pair().second, even_frame(0xA0, 0x01, 0x0C, 0x05, 0x80));
  f.command(climate::CLIMATE_MODE_COOL, 24.0f, climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(f.last_pair().second, even_frame(0x64, 0x03, 0x07, 0x05, 0x80));
}

TEST(PDPioneerIR, ReceivedDisplayFlagKeepsModeAndEco) {
  Fixture f(switch_::SWITCH_ALWAYS_ON);
  EXPECT_TRUE(f.receive(even_frame(0x64, 0x01, 0x0B, 0x05, 0x84)));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(f.climate.preset, climate::CLIMATE_PRESET_NONE);
  EXPECT_FALSE(f.display.state);
  EXPECT_TRUE(f.receive(even_frame(0x65, 0x01, 0x0B, 0x05, 0x84)));
  EXPECT_EQ(f.climate.preset, climate::CLIMATE_PRESET_ECO);
  // An off frame carries no display flag, so the switch keeps its setting
  EXPECT_TRUE(f.receive(even_frame(0xA0, 0x01, 0x0B, 0x05, 0x84)));
  EXPECT_FALSE(f.display.state);
  // The display stays off in what is sent next
  f.command(climate::CLIMATE_MODE_HEAT, 20.0f, climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(f.last_pair().second, even_frame(0x64, 0x01, 0x0B, 0x05, 0x80));
  EXPECT_TRUE(f.receive(even_frame(0x24, 0x01, 0x0B, 0x05, 0x84)));
  EXPECT_TRUE(f.display.state);
}

struct RestoreCase {
  switch_::SwitchRestoreMode mode;
  bool inverted;
  bool state;
  uint8_t power;
};

class DisplayRestore : public ::testing::TestWithParam<RestoreCase> {};

TEST_P(DisplayRestore, SendsNothingAtBootAndGoesOutWithTheFirstOnCommand) {
  Fixture f(GetParam().mode, GetParam().inverted);
  EXPECT_TRUE(f.transmitter.frames.empty());
  EXPECT_EQ(f.display.state, GetParam().state);
  // The switch publishes after the climate is set up, so its automations see the climate's settings
  EXPECT_FALSE(std::isnan(f.target_at_display_publish));
  f.command(climate::CLIMATE_MODE_HEAT, 20.0f, climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(f.last_pair().second, even_frame(GetParam().power, 0x01, 0x0B, 0x05, 0x80));
}

INSTANTIATE_TEST_SUITE_P(PDPioneerIR, DisplayRestore,
                         ::testing::Values(RestoreCase{switch_::SWITCH_RESTORE_DEFAULT_ON, false, true, 0x24},
                                           RestoreCase{switch_::SWITCH_RESTORE_DEFAULT_OFF, false, false, 0x64},
                                           RestoreCase{switch_::SWITCH_ALWAYS_OFF, true, false, 0x24},
                                           RestoreCase{switch_::SWITCH_ALWAYS_ON, true, true, 0x64}));

}  // namespace esphome::pd_pioneer_ir::testing
