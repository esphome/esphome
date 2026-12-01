#include <gtest/gtest.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <vector>

#include "esphome/components/remote_base/remote_base.h"
#include "esphome/components/whirlpool/whirlpool.h"
#include "esphome/core/helpers.h"

namespace esphome::whirlpool::testing {

template<size_t N> using Bytes = std::array<uint8_t, N>;
static constexpr size_t FRAME_LEN = 21;
using Frame = Bytes<FRAME_LEN>;
static constexpr size_t WLP_FRAME_LEN = 14;
using WlpFrame = Bytes<WLP_FRAME_LEN>;

struct Protocol {
  int32_t header_mark;
  int32_t header_space;
  int32_t bit_mark;
  int32_t one_space;
  int32_t zero_space;
  int32_t gap_space;
  bool dividers;      // a mark and gap after bytes 6 and 14
  bool trailing_gap;  // a gap after the final mark
};
static constexpr Protocol WHIRLPOOL_PROTOCOL{9000, 4494, 572, 1659, 553, 7960, true, false};
static constexpr Protocol WLP_PROTOCOL{3350, 1375, 560, 1045, 310, 1375, false, true};

/// The frame length picks the protocol
template<size_t N> static constexpr const Protocol &protocol() {
  static_assert(N == FRAME_LEN || N == WLP_FRAME_LEN);
  return N == WLP_FRAME_LEN ? WLP_PROTOCOL : WHIRLPOOL_PROTOCOL;
}

static bool divider_after(const Protocol &p, size_t bytes_sent) {
  return p.dividers && (bytes_sent == 6 || bytes_sent == 14);
}

/// The waveform for a frame: header, bytes LSB first, dividers if the protocol has them, final mark
template<size_t N> static remote_base::RawTimings waveform(const Bytes<N> &bytes) {
  const Protocol &p = protocol<N>();
  remote_base::RawTimings raw;
  raw.push_back(p.header_mark);
  raw.push_back(-p.header_space);
  for (size_t i = 0; i < N; i++) {
    for (int bit = 0; bit < 8; bit++) {
      raw.push_back(p.bit_mark);
      raw.push_back((bytes[i] >> bit) & 1 ? -p.one_space : -p.zero_space);
    }
    if (divider_after(p, i + 1)) {
      raw.push_back(p.bit_mark);
      raw.push_back(-p.gap_space);
    }
  }
  raw.push_back(p.bit_mark);
  return raw;
}

/// Decodes a captured waveform back into bytes, checking header, dividers and footer positions
template<size_t N> static ::testing::AssertionResult decode(const remote_base::RawTimings &raw, Bytes<N> &out) {
  const Protocol &p = protocol<N>();
  const size_t expected_len = 2 + N * 16 + (p.dividers ? 2 * 2 : 0) + 1 + (p.trailing_gap ? 1 : 0);
  if (raw.size() != expected_len)
    return ::testing::AssertionFailure() << "timing count " << raw.size() << ", expected " << expected_len;
  if (raw[0] != p.header_mark || raw[1] != -p.header_space)
    return ::testing::AssertionFailure() << "bad header " << raw[0] << " " << raw[1];
  size_t pos = 2;
  for (size_t i = 0; i < N; i++) {
    uint8_t value = 0;
    for (int bit = 0; bit < 8; bit++) {
      if (raw[pos] != p.bit_mark)
        return ::testing::AssertionFailure() << "byte " << i << " bit " << bit << " mark " << raw[pos];
      if (raw[pos + 1] == -p.one_space) {
        value |= 1 << bit;
      } else if (raw[pos + 1] != -p.zero_space) {
        return ::testing::AssertionFailure() << "byte " << i << " bit " << bit << " space " << raw[pos + 1];
      }
      pos += 2;
    }
    out[i] = value;
    if (divider_after(p, i + 1)) {
      if (raw[pos] != p.bit_mark || raw[pos + 1] != -p.gap_space)
        return ::testing::AssertionFailure() << "missing divider after byte " << i + 1;
      pos += 2;
    }
  }
  if (raw[pos] != p.bit_mark)
    return ::testing::AssertionFailure() << "bad footer " << raw[pos];
  if (p.trailing_gap && raw[pos + 1] != -p.gap_space)
    return ::testing::AssertionFailure() << "bad trailing gap " << raw[pos + 1];
  return ::testing::AssertionSuccess();
}

static uint8_t xor_range(const Frame &f, size_t from, size_t to) {
  uint8_t x = 0;
  for (size_t i = from; i < to; i++)
    x ^= f[i];
  return x;
}

static ::testing::AssertionResult checksums_ok(const Frame &f) {
  if (xor_range(f, 2, 13) != f[13])
    return ::testing::AssertionFailure() << "byte 13 checksum";
  if (xor_range(f, 14, 20) != f[20])
    return ::testing::AssertionFailure() << "byte 20 checksum";
  return ::testing::AssertionSuccess();
}

/// Fills in both checksums of a frame
static Frame with_checksums(Frame f) {
  f[13] = xor_range(f, 2, 13);
  f[20] = xor_range(f, 14, 20);
  return f;
}

template<size_t N> static std::string hex(const Bytes<N> &f) {
  std::string out;
  for (uint8_t b : f) {
    char buf[4];
    snprintf(buf, sizeof(buf), "%02X ", b);
    out += buf;
  }
  return out;
}

class CapturingTransmitter : public remote_base::RemoteTransmitterBase {
 public:
  CapturingTransmitter() : RemoteTransmitterBase(nullptr) {}
  std::vector<remote_base::RawTimings> frames;

 protected:
  void send_internal(uint32_t send_times, uint32_t send_wait) override {
    this->frames.push_back(this->temp_.get_data());
  }
};

struct Fixture {
  CapturingTransmitter transmitter;
  WhirlpoolClimate climate;

  explicit Fixture(Model model) {
    this->climate.set_model(model);
    this->climate.set_transmitter(&this->transmitter);
    this->climate.setup();
  }

  void command(climate::ClimateMode mode, float temperature, climate::ClimateFanMode fan,
               optional<climate::ClimateSwingMode> swing = {}) {
    auto call = this->climate.make_call();
    call.set_mode(mode);
    call.set_target_temperature(temperature);
    call.set_fan_mode(fan);
    if (swing.has_value()) {
      call.set_swing_mode(*swing);
    }
    call.perform();
  }

  /// Decodes the last transmitted frame, failing the test if it is malformed or has bad checksums
  Frame last_frame() const {
    Frame f{};
    EXPECT_FALSE(this->transmitter.frames.empty());
    if (this->transmitter.frames.empty())
      return f;
    EXPECT_TRUE(decode(this->transmitter.frames.back(), f));
    EXPECT_TRUE(checksums_ok(f)) << hex(f);
    return f;
  }
};

template<size_t N> static void expect_frame(const Bytes<N> &actual, const Bytes<N> &expected) {
  EXPECT_EQ(actual, expected) << "actual   " << hex(actual) << "\nexpected " << hex(expected);
}

// The receive path ignores frames for 500 ms after a transmit, so these run on a fixture that has not transmitted
template<size_t N> static bool receive(WhirlpoolClimate &climate, const Bytes<N> &bytes) {
  const remote_base::RawTimings raw = waveform(bytes);
  remote_base::RemoteReceiveData data(raw, 25, remote_base::TOLERANCE_MODE_PERCENTAGE);
  return static_cast<remote_base::RemoteReceiverListener &>(climate).on_receive(data);
}

TEST(WhirlpoolDG11J13A, CoolFromOffMatchesKnownFrame) {
  Fixture f(MODEL_DG11J1_3A);
  f.command(climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_LOW);

  // byte 2: power toggle 0x04 | fan low 3; byte 3: (24 - 18) << 4 | cool 2; byte 15: cool overwrites toggle with 6
  expect_frame(f.last_frame(), {0x83, 0x06, 0x07, 0x62, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00,
                                0x00, 0x00, 0xE5, 0x00, 0x06, 0x00, 0x00, 0x08, 0x00, 0x0E});
}

TEST(WhirlpoolDG11J191, CoolFromOffUsesSixteenDegreeBase) {
  Fixture f(MODEL_DG11J1_91);
  f.command(climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_LOW);

  // byte 3: (24 - 16) << 4 | cool 2
  expect_frame(f.last_frame(), {0x83, 0x06, 0x07, 0x82, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00,
                                0x00, 0x00, 0x05, 0x00, 0x06, 0x00, 0x00, 0x08, 0x00, 0x0E});
}

TEST(WhirlpoolHisenseArg, PowerToggleThenSettingsOnly) {
  Fixture f(MODEL_HISENSE_ARG);
  f.command(climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_LOW, climate::CLIMATE_SWING_OFF);
  // byte 11 display on, byte 12 ambient 24 C, byte 15 power toggle
  expect_frame(f.last_frame(), {0x83, 0x06, 0x07, 0x82, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00,
                                0x80, 0x18, 0x9D, 0x00, 0x01, 0x00, 0x00, 0x08, 0x00, 0x09});

  // Only the fan changed: no power bit, byte 15 settings only
  f.command(climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_MEDIUM);
  expect_frame(f.last_frame(), {0x83, 0x06, 0x02, 0x82, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00,
                                0x80, 0x18, 0x98, 0x00, 0x02, 0x00, 0x00, 0x08, 0x00, 0x0A});
}

TEST(WhirlpoolHisenseArg, ModeSpecificFanAndTemperature) {
  Fixture f(MODEL_HISENSE_ARG);
  f.command(climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_LOW);

  f.command(climate::CLIMATE_MODE_DRY, 24, climate::CLIMATE_FAN_HIGH);
  Frame frame = f.last_frame();
  EXPECT_EQ(frame[2] & 0x03, 0) << "dry forces fan auto";
  EXPECT_EQ(frame[3], 0x83);
  EXPECT_EQ(f.climate.fan_mode, climate::CLIMATE_FAN_HIGH) << "the user's choice survives the dry frame";

  f.command(climate::CLIMATE_MODE_FAN_ONLY, 20, climate::CLIMATE_FAN_AUTO);
  frame = f.last_frame();
  EXPECT_EQ(frame[2] & 0x03, 2) << "fan-only with fan auto sends medium";
  EXPECT_EQ(frame[3], 0x74) << "fixed temperature nibble 7, fan mode 4";

  f.command(climate::CLIMATE_MODE_FAN_ONLY, 20, climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(f.last_frame()[2] & 0x03, 1);

  struct RangeCase {
    float target;
    uint8_t range;
  };
  // 23 C (step 7) shares the catch-all code with the high end of the range
  for (const RangeCase &c :
       {RangeCase{16, 0x30}, RangeCase{22, 0x50}, RangeCase{23, 0x20}, RangeCase{24, 0x40}, RangeCase{30, 0x20}}) {
    f.command(climate::CLIMATE_MODE_HEAT_COOL, c.target, climate::CLIMATE_FAN_LOW);
    frame = f.last_frame();
    EXPECT_EQ(frame[3], 0x71) << "target " << c.target;
    EXPECT_EQ(frame[2] & 0x70, c.range) << "target " << c.target;
    EXPECT_EQ(frame[2] & 0x03, 3) << "target " << c.target;
    EXPECT_EQ(frame[15], 0x02) << "target " << c.target;
  }
}

TEST(WhirlpoolHisenseArg, SwingIsSentOnEveryTransmit) {
  Fixture f(MODEL_HISENSE_ARG);
  f.command(climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_LOW, climate::CLIMATE_SWING_VERTICAL);
  Frame frame = f.last_frame();
  EXPECT_EQ(frame[2] & 0x80, 0x80);
  EXPECT_EQ(frame[8], 0x40);

  // A later command that does not mention swing still carries it
  f.command(climate::CLIMATE_MODE_COOL, 25, climate::CLIMATE_FAN_LOW);
  frame = f.last_frame();
  EXPECT_EQ(frame[2] & 0x80, 0x80);
  EXPECT_EQ(frame[8], 0x40);

  f.command(climate::CLIMATE_MODE_COOL, 25, climate::CLIMATE_FAN_LOW, climate::CLIMATE_SWING_OFF);
  frame = f.last_frame();
  EXPECT_EQ(frame[2] & 0x80, 0);
  EXPECT_EQ(frame[8], 0x00);

  f.command(climate::CLIMATE_MODE_COOL, 26, climate::CLIMATE_FAN_LOW);
  frame = f.last_frame();
  EXPECT_EQ(frame[2] & 0x80, 0);
  EXPECT_EQ(frame[8], 0x00);
}

TEST(WhirlpoolDG11J13A, SwingIsSentOnlyWhenItChanges) {
  Fixture f(MODEL_DG11J1_3A);
  f.command(climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_LOW, climate::CLIMATE_SWING_OFF);
  EXPECT_EQ(f.last_frame()[2] & 0x80, 0) << "swing is already off";

  f.command(climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_LOW, climate::CLIMATE_SWING_VERTICAL);
  Frame frame = f.last_frame();
  EXPECT_EQ(frame[2] & 0x80, 0x80);
  EXPECT_EQ(frame[8], 0x40);

  f.command(climate::CLIMATE_MODE_COOL, 25, climate::CLIMATE_FAN_LOW);
  frame = f.last_frame();
  EXPECT_EQ(frame[2] & 0x80, 0);
  EXPECT_EQ(frame[8], 0x00);

  f.command(climate::CLIMATE_MODE_COOL, 25, climate::CLIMATE_FAN_LOW, climate::CLIMATE_SWING_VERTICAL);
  EXPECT_EQ(f.last_frame()[2] & 0x80, 0) << "swing is already vertical";
}

// Cool 24 C (step 8), fan low, powered on assumed
static Frame hisense_cool_frame() {
  return with_checksums({0x83, 0x06, 0x03, 0x82, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00,
                         0x80, 0x18, 0x00, 0x00, 0x02, 0x00, 0x00, 0x08, 0x00, 0x00});
}

static void assume_on(WhirlpoolClimate &climate, climate::ClimateMode mode, float target) {
  climate.mode = mode;
  climate.target_temperature = target;
  climate.powered_on_assumed = true;
}

TEST(WhirlpoolHisenseArg, ReceiveSwingIsAbsolute) {
  Fixture f(MODEL_HISENSE_ARG);
  assume_on(f.climate, climate::CLIMATE_MODE_COOL, 20);

  Frame frame = hisense_cool_frame();
  frame[8] = 0x40;
  EXPECT_TRUE(receive(f.climate, with_checksums(frame)));
  EXPECT_EQ(f.climate.swing_mode, climate::CLIMATE_SWING_VERTICAL);
  // The same frame again keeps vertical; the DG11J1 path would toggle back
  EXPECT_TRUE(receive(f.climate, with_checksums(frame)));
  EXPECT_EQ(f.climate.swing_mode, climate::CLIMATE_SWING_VERTICAL);

  frame[8] = 0x00;
  EXPECT_TRUE(receive(f.climate, with_checksums(frame)));
  EXPECT_EQ(f.climate.swing_mode, climate::CLIMATE_SWING_OFF);
}

TEST(WhirlpoolHisenseArg, ReceiveTemperature) {
  Fixture f(MODEL_HISENSE_ARG);
  assume_on(f.climate, climate::CLIMATE_MODE_COOL, 20);

  EXPECT_TRUE(receive(f.climate, hisense_cool_frame()));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 24);

  // Heat-cool carries a fixed temperature nibble, which must not overwrite the target
  Frame frame = hisense_cool_frame();
  frame[2] = 0x43;
  frame[3] = 0x71;
  EXPECT_TRUE(receive(f.climate, with_checksums(frame)));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_HEAT_COOL);
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 24);

  // Fan-only likewise
  frame[2] = 0x02;
  frame[3] = 0x74;
  EXPECT_TRUE(receive(f.climate, with_checksums(frame)));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_FAN_ONLY);
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 24);
}

TEST(WhirlpoolHisenseArg, ReceivePowerBitTogglesAssumption) {
  Fixture f(MODEL_HISENSE_ARG);
  ASSERT_EQ(f.climate.mode, climate::CLIMATE_MODE_OFF);
  ASSERT_FALSE(f.climate.powered_on_assumed);

  Frame frame = hisense_cool_frame();
  frame[2] |= 0x04;
  frame[15] = 0x01;
  EXPECT_TRUE(receive(f.climate, with_checksums(frame)));
  EXPECT_TRUE(f.climate.powered_on_assumed);
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_COOL);

  EXPECT_TRUE(receive(f.climate, with_checksums(frame)));
  EXPECT_FALSE(f.climate.powered_on_assumed);
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_OFF);
}

TEST(WhirlpoolHisenseArg, ReceiveRejectsBadChecksum) {
  Fixture f(MODEL_HISENSE_ARG);
  assume_on(f.climate, climate::CLIMATE_MODE_COOL, 20);

  Frame frame = hisense_cool_frame();
  frame[13] ^= 0x01;
  EXPECT_FALSE(receive(f.climate, frame));
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 20);

  frame = hisense_cool_frame();
  frame[20] ^= 0x01;
  EXPECT_FALSE(receive(f.climate, frame));
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 20);
}

TEST(WhirlpoolHisenseArg, ReceiveIgnoredRightAfterTransmit) {
  Fixture f(MODEL_HISENSE_ARG);
  f.command(climate::CLIMATE_MODE_COOL, 20, climate::CLIMATE_FAN_LOW);
  EXPECT_FALSE(receive(f.climate, hisense_cool_frame()));
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 20);
}

TEST(WhirlpoolHisenseArg, PowerOffKeepsTheCoolModeCode) {
  Fixture f(MODEL_HISENSE_ARG);
  f.command(climate::CLIMATE_MODE_HEAT, 24, climate::CLIMATE_FAN_LOW);
  f.command(climate::CLIMATE_MODE_OFF, 24, climate::CLIMATE_FAN_LOW);
  const Frame frame = f.last_frame();
  // The hardware-tested remote sends the cool code with the power toggle, not the heat code 0
  EXPECT_EQ(frame[3] & 0x07, 2);
  EXPECT_EQ(frame[2] & 0x04, 0x04);
  EXPECT_EQ(frame[15], 0x01);
}

TEST(WhirlpoolHisenseArg, EveryTransmitHasValidChecksums) {
  Fixture f(MODEL_HISENSE_ARG);
  f.command(climate::CLIMATE_MODE_HEAT, 30, climate::CLIMATE_FAN_HIGH, climate::CLIMATE_SWING_VERTICAL);
  f.command(climate::CLIMATE_MODE_HEAT_COOL, 22, climate::CLIMATE_FAN_AUTO);
  f.command(climate::CLIMATE_MODE_DRY, 18, climate::CLIMATE_FAN_MEDIUM, climate::CLIMATE_SWING_OFF);
  f.command(climate::CLIMATE_MODE_FAN_ONLY, 25, climate::CLIMATE_FAN_LOW);
  f.command(climate::CLIMATE_MODE_OFF, 25, climate::CLIMATE_FAN_LOW);
  ASSERT_EQ(f.transmitter.frames.size(), 5u);
  for (const auto &raw : f.transmitter.frames) {
    Frame frame{};
    ASSERT_TRUE(decode(raw, frame));
    EXPECT_TRUE(checksums_ok(frame)) << hex(frame);
    EXPECT_EQ(frame[0], 0x83);
    EXPECT_EQ(frame[1], 0x06);
    EXPECT_EQ(frame[11], 0x80);
    EXPECT_EQ(frame[12], 0x18);
  }
}

// Cool 24 C (step 8), fan low, unit on
static Frame hitachi_cool_frame() {
  return with_checksums({0xA9, 0x59, 0x03, 0x82, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x20,
                         0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x38, 0x08, 0x00});
}

// The off frame: power bit, cool code, byte 15 0x01 and byte 18 0x28
static Frame hitachi_off_frame() {
  return with_checksums({0xA9, 0x59, 0x07, 0x82, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x20,
                         0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x28, 0x08, 0x00});
}

TEST(WhirlpoolHitachiHCRA31NEWH, CoolAndOffMatchKnownFrames) {
  Fixture f(MODEL_HITACHI_HCRA31NEWH);
  f.command(climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_LOW);
  // Turning on sends the full state with no power bit
  expect_frame(f.last_frame(), hitachi_cool_frame());

  f.command(climate::CLIMATE_MODE_OFF, 24, climate::CLIMATE_FAN_LOW);
  expect_frame(f.last_frame(), hitachi_off_frame());

  // A second off command still sends the power bit
  f.command(climate::CLIMATE_MODE_OFF, 24, climate::CLIMATE_FAN_LOW);
  EXPECT_EQ(f.last_frame()[2] & 0x04, 0x04);

  f.command(climate::CLIMATE_MODE_HEAT, 24, climate::CLIMATE_FAN_LOW);
  const Frame frame = f.last_frame();
  EXPECT_EQ(frame[2] & 0x04, 0);
  EXPECT_EQ(frame[3], 0x80);
  EXPECT_EQ(frame[15], 0x06);
  EXPECT_EQ(frame[18], 0x38);
}

TEST(WhirlpoolHitachiHCRA31NEWH, ReceivePowerIsAState) {
  Fixture f(MODEL_HITACHI_HCRA31NEWH);
  ASSERT_EQ(f.climate.mode, climate::CLIMATE_MODE_OFF);

  // An on frame restores the mode even though it has no power bit
  EXPECT_TRUE(receive(f.climate, hitachi_cool_frame()));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 24);
  EXPECT_EQ(f.climate.fan_mode, climate::CLIMATE_FAN_LOW);
  // The same frame again keeps it on
  EXPECT_TRUE(receive(f.climate, hitachi_cool_frame()));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_COOL);

  EXPECT_TRUE(receive(f.climate, hitachi_off_frame()));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_OFF);
  // A repeated off frame does not toggle
  EXPECT_TRUE(receive(f.climate, hitachi_off_frame()));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_OFF);
}

TEST(WhirlpoolHitachiHCRA31NEWH, ReceiveChecksRemoteId) {
  Fixture hitachi(MODEL_HITACHI_HCRA31NEWH);
  EXPECT_FALSE(receive(hitachi.climate, hisense_cool_frame()));
  Fixture whirlpool(MODEL_DG11J1_91);
  EXPECT_FALSE(receive(whirlpool.climate, hitachi_cool_frame()));
}

TEST(WhirlpoolHitachiHCRA31NEWH, ReceivedTemperatureIsClamped) {
  Fixture f(MODEL_HITACHI_HCRA31NEWH);
  Frame frame = hitachi_cool_frame();
  frame[3] = 0xF2;  // step 15 would be 31 C
  EXPECT_TRUE(receive(f.climate, with_checksums(frame)));
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 30);
}

TEST(WhirlpoolDG11J13A, TargetIsClampedAndRoundedToWhatWasSent) {
  Fixture f(MODEL_DG11J1_3A);
  f.command(climate::CLIMATE_MODE_COOL, 35, climate::CLIMATE_FAN_LOW);
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 32);
  f.command(climate::CLIMATE_MODE_COOL, 24.4f, climate::CLIMATE_FAN_LOW);
  EXPECT_FLOAT_EQ(f.climate.target_temperature, 24);
}

TEST(WhirlpoolHitachiHCRA31NEWH, ReceiveRejectsShortFrame) {
  Fixture f(MODEL_HITACHI_HCRA31NEWH);
  remote_base::RawTimings raw = waveform(hitachi_cool_frame());
  // Cut after the second divider: 14 bytes, no footer
  raw.resize(2 + 14 * 16 + 2 * 2);
  remote_base::RemoteReceiveData data(raw, 25, remote_base::TOLERANCE_MODE_PERCENTAGE);
  EXPECT_FALSE(static_cast<remote_base::RemoteReceiverListener &>(f.climate).on_receive(data));
  EXPECT_EQ(f.climate.mode, climate::CLIMATE_MODE_OFF);
}

/// A WLP frame with the "WLP" header, bytes 3 onwards from `body` and the sum checksum
static WlpFrame wlp_frame(std::initializer_list<uint8_t> body) {
  WlpFrame f{0x57, 0x4C, 0x50};
  std::copy(body.begin(), body.end(), f.begin() + 3);
  f[WLP_FRAME_LEN - 1] = sum_bytes(f.data(), WLP_FRAME_LEN - 1);
  return f;
}

TEST(WhirlpoolWlp, CoolAndOffMatchCapturedFrames) {
  Fixture f(MODEL_WLP);
  WlpFrame frame{};
  f.command(climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_AUTO, climate::CLIMATE_SWING_OFF);
  ASSERT_TRUE(decode(f.transmitter.frames.back(), frame));
  expect_frame(frame, {0x57, 0x4C, 0x50, 0x00, 0x00, 0x24, 0x23, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x41});

  f.command(climate::CLIMATE_MODE_OFF, 24, climate::CLIMATE_FAN_AUTO, climate::CLIMATE_SWING_OFF);
  ASSERT_TRUE(decode(f.transmitter.frames.back(), frame));
  expect_frame(frame, {0x57, 0x4C, 0x50, 0x00, 0x00, 0x20, 0x23, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x3D});
}

/// Settings and the frame that carries them; transmit runs them in order, so each case also clears the one before
struct WlpCase {
  WlpFrame frame;
  climate::ClimateMode mode;
  float temperature;
  climate::ClimateFanMode fan;
  climate::ClimatePreset preset;
  climate::ClimateSwingMode swing;
};
static const WlpCase WLP_CASES[] = {
    {wlp_frame({0x00, 0x00, 0x64, 0x23, 0x06, 0x78}), climate::CLIMATE_MODE_COOL, 25, climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_PRESET_BOOST, climate::CLIMATE_SWING_VERTICAL},
    {wlp_frame({0x00, 0x00, 0x24, 0x23, 0x07, 0x00}), climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_PRESET_NONE, climate::CLIMATE_SWING_OFF},
    {wlp_frame({0x00, 0x80, 0x24, 0x23, 0x07, 0x00}), climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_QUIET,
     climate::CLIMATE_PRESET_NONE, climate::CLIMATE_SWING_OFF},
    {wlp_frame({0x00, 0x40, 0x24, 0x23, 0x07, 0x02}), climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_LOW,
     climate::CLIMATE_PRESET_ECO, climate::CLIMATE_SWING_OFF},
    {wlp_frame({0x00, 0x00, 0x24, 0x23, 0x07, 0x80}), climate::CLIMATE_MODE_COOL, 24, climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_PRESET_SLEEP, climate::CLIMATE_SWING_OFF},
    {wlp_frame({0x00, 0x00, 0x20, 0x23, 0x07, 0x00}), climate::CLIMATE_MODE_OFF, 24, climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_PRESET_NONE, climate::CLIMATE_SWING_OFF},
};

TEST(WhirlpoolWlp, TransmitFanSwingAndPresets) {
  Fixture f(MODEL_WLP);
  for (const WlpCase &c : WLP_CASES) {
    SCOPED_TRACE(hex(c.frame));
    auto call = f.climate.make_call();
    call.set_mode(c.mode);
    call.set_target_temperature(c.temperature);
    call.set_fan_mode(c.fan);
    call.set_preset(c.preset);
    call.set_swing_mode(c.swing);
    call.perform();
    WlpFrame frame{};
    ASSERT_TRUE(decode(f.transmitter.frames.back(), frame));
    expect_frame(frame, c.frame);
  }
}

TEST(WhirlpoolWlp, ReceiveFanSwingAndPresets) {
  Fixture f(MODEL_WLP);
  for (const WlpCase &c : WLP_CASES) {
    SCOPED_TRACE(hex(c.frame));
    EXPECT_TRUE(receive(f.climate, c.frame));
    EXPECT_EQ(f.climate.mode, c.mode);
    EXPECT_FLOAT_EQ(f.climate.target_temperature, c.temperature);
    EXPECT_EQ(f.climate.fan_mode, c.fan);
    EXPECT_EQ(f.climate.preset, c.preset);
    EXPECT_EQ(f.climate.swing_mode, c.swing);
  }
}

TEST(WhirlpoolWlp, ReceiveRejectsBadHeaderOrChecksum) {
  Fixture f(MODEL_WLP);
  WlpFrame bad_header = wlp_frame({0x00, 0x00, 0x24, 0x23, 0x07});
  bad_header[0] = 0x23;
  bad_header[WLP_FRAME_LEN - 1] = sum_bytes(bad_header.data(), WLP_FRAME_LEN - 1);
  EXPECT_FALSE(receive(f.climate, bad_header));

  WlpFrame bad_checksum = wlp_frame({0x00, 0x00, 0x24, 0x23, 0x07});
  bad_checksum[WLP_FRAME_LEN - 1]++;
  EXPECT_FALSE(receive(f.climate, bad_checksum));
}

}  // namespace esphome::whirlpool::testing
