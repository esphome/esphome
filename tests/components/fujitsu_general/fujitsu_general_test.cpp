#include <gtest/gtest.h>
#include <cstring>
#include <vector>

#include "esphome/components/fujitsu_general/fujitsu_general.h"

namespace esphome::fujitsu_general::testing {

// The mode field of a received frame is three bits wide. The fourth bit of the same nibble belongs
// to the clean feature, so it has to be ignored when reading the mode.

TEST(FujitsuGeneralDecodeModeTest, DecodesTheAssignedModes) {
  EXPECT_EQ(decode_mode(0x00, climate::CLIMATE_MODE_OFF), climate::CLIMATE_MODE_HEAT_COOL);
  EXPECT_EQ(decode_mode(0x01, climate::CLIMATE_MODE_OFF), climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(decode_mode(0x02, climate::CLIMATE_MODE_OFF), climate::CLIMATE_MODE_DRY);
  EXPECT_EQ(decode_mode(0x03, climate::CLIMATE_MODE_OFF), climate::CLIMATE_MODE_FAN_ONLY);
  EXPECT_EQ(decode_mode(0x04, climate::CLIMATE_MODE_OFF), climate::CLIMATE_MODE_HEAT);
}

TEST(FujitsuGeneralDecodeModeTest, IgnoresTheCleanBit) {
  // 0x0B is fan mode with the clean bit set. It used to be read as one value and reported as
  // heat/cool, which is the bug this covers.
  EXPECT_EQ(decode_mode(0x0B, climate::CLIMATE_MODE_OFF), climate::CLIMATE_MODE_FAN_ONLY);

  EXPECT_EQ(decode_mode(0x08, climate::CLIMATE_MODE_OFF), climate::CLIMATE_MODE_HEAT_COOL);
  EXPECT_EQ(decode_mode(0x09, climate::CLIMATE_MODE_OFF), climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(decode_mode(0x0A, climate::CLIMATE_MODE_OFF), climate::CLIMATE_MODE_DRY);
  EXPECT_EQ(decode_mode(0x0C, climate::CLIMATE_MODE_OFF), climate::CLIMATE_MODE_HEAT);
}

TEST(FujitsuGeneralDecodeModeTest, KeepsTheCurrentModeForUnassignedValues) {
  // 0x5 to 0x7 fit in the field but the protocol does not use them.
  EXPECT_EQ(decode_mode(0x05, climate::CLIMATE_MODE_COOL), climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(decode_mode(0x06, climate::CLIMATE_MODE_HEAT), climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(decode_mode(0x07, climate::CLIMATE_MODE_DRY), climate::CLIMATE_MODE_DRY);

  // The same three with the clean bit set. Without the mask these would not reach this branch.
  EXPECT_EQ(decode_mode(0x0D, climate::CLIMATE_MODE_COOL), climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(decode_mode(0x0E, climate::CLIMATE_MODE_HEAT), climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(decode_mode(0x0F, climate::CLIMATE_MODE_FAN_ONLY), climate::CLIMATE_MODE_FAN_ONLY);
}

TEST(FujitsuGeneralDecodeModeTest, NeverReportsOffForAStateFrame) {
  // A state frame describes a running unit, so keeping an off current mode would publish it as off
  // and turn the next transmission into a power off command. Automatic is the least specific mode
  // available, which is what the field's unassigned values decoded to before they were masked.
  for (uint8_t field = 0x05; field <= 0x07; field++) {
    SCOPED_TRACE(static_cast<int>(field));
    EXPECT_EQ(decode_mode(field, climate::CLIMATE_MODE_OFF), climate::CLIMATE_MODE_HEAT_COOL);
    EXPECT_EQ(decode_mode(field | 0b1000, climate::CLIMATE_MODE_OFF), climate::CLIMATE_MODE_HEAT_COOL);
  }
}

// The fan speed field is three bits wide as well, and used to fold every value it did not
// recognise into the automatic speed.

TEST(FujitsuGeneralDecodeFanModeTest, DecodesTheAssignedSpeeds) {
  EXPECT_EQ(decode_fan_mode(0x00, climate::CLIMATE_FAN_LOW), climate::CLIMATE_FAN_AUTO);
  EXPECT_EQ(decode_fan_mode(0x01, climate::CLIMATE_FAN_LOW), climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(decode_fan_mode(0x02, climate::CLIMATE_FAN_LOW), climate::CLIMATE_FAN_MEDIUM);
  EXPECT_EQ(decode_fan_mode(0x03, climate::CLIMATE_FAN_AUTO), climate::CLIMATE_FAN_LOW);
  EXPECT_EQ(decode_fan_mode(0x04, climate::CLIMATE_FAN_LOW), climate::CLIMATE_FAN_QUIET);
}

TEST(FujitsuGeneralDecodeFanModeTest, IgnoresTheFourthBit) {
  EXPECT_EQ(decode_fan_mode(0x08, climate::CLIMATE_FAN_LOW), climate::CLIMATE_FAN_AUTO);
  EXPECT_EQ(decode_fan_mode(0x09, climate::CLIMATE_FAN_LOW), climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(decode_fan_mode(0x0A, climate::CLIMATE_FAN_LOW), climate::CLIMATE_FAN_MEDIUM);
  EXPECT_EQ(decode_fan_mode(0x0B, climate::CLIMATE_FAN_AUTO), climate::CLIMATE_FAN_LOW);
  EXPECT_EQ(decode_fan_mode(0x0C, climate::CLIMATE_FAN_LOW), climate::CLIMATE_FAN_QUIET);
}

TEST(FujitsuGeneralDecodeFanModeTest, KeepsTheCurrentFanModeForUnassignedValues) {
  EXPECT_EQ(decode_fan_mode(0x05, climate::CLIMATE_FAN_HIGH), climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(decode_fan_mode(0x06, climate::CLIMATE_FAN_MEDIUM), climate::CLIMATE_FAN_MEDIUM);
  EXPECT_EQ(decode_fan_mode(0x07, climate::CLIMATE_FAN_LOW), climate::CLIMATE_FAN_LOW);
  EXPECT_EQ(decode_fan_mode(0x0D, climate::CLIMATE_FAN_HIGH), climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(decode_fan_mode(0x0E, climate::CLIMATE_FAN_HIGH), climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(decode_fan_mode(0x0F, climate::CLIMATE_FAN_LOW), climate::CLIMATE_FAN_LOW);
}

TEST(FujitsuGeneralDecodeFanModeTest, LeavesAnUnsetFanModeUnset) {
  EXPECT_FALSE(decode_fan_mode(0x05, {}).has_value());
}

// The swing field is only two bits wide. The two bits above it are reserved, and were read as part
// of the value.

TEST(FujitsuGeneralDecodeSwingModeTest, DecodesTheAssignedValues) {
  EXPECT_EQ(decode_swing_mode(0x00), climate::CLIMATE_SWING_OFF);
  EXPECT_EQ(decode_swing_mode(0x01), climate::CLIMATE_SWING_VERTICAL);
  EXPECT_EQ(decode_swing_mode(0x02), climate::CLIMATE_SWING_HORIZONTAL);
  EXPECT_EQ(decode_swing_mode(0x03), climate::CLIMATE_SWING_BOTH);
}

TEST(FujitsuGeneralDecodeSwingModeTest, IgnoresTheReservedBits) {
  // Without the mask everything from 0x04 up fell through to the default branch and reported swing
  // off. All twelve are covered, so the field's whole input space is asserted.
  const climate::ClimateSwingMode expected[] = {climate::CLIMATE_SWING_OFF, climate::CLIMATE_SWING_VERTICAL,
                                                climate::CLIMATE_SWING_HORIZONTAL, climate::CLIMATE_SWING_BOTH};
  for (uint8_t field = 0x04; field <= 0x0F; field++) {
    SCOPED_TRACE(static_cast<int>(field));
    EXPECT_EQ(decode_swing_mode(field), expected[field & 0b0011]);
  }
}

// Every state frame annotated in fujitsu_general.h, as the bytes those rows spell out. None of them
// sets the fourth bit of the mode or fan field, or either bit above the swing field, so the masks
// must leave all of them decoding exactly as they did before this change.

namespace {

struct CapturedFrame {
  const char *label;
  uint8_t bytes[16];
  float temperature;
  bool turn_on;
  climate::ClimateMode mode;
  climate::ClimateFanMode fan_mode;
  climate::ClimateSwingMode swing_mode;
};

constexpr CapturedFrame CAPTURED_FRAMES[] = {
    {"auto auto 18",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0x21, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x8F},
     18,
     true,
     climate::CLIMATE_MODE_HEAT_COOL,
     climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_SWING_OFF},
    {"auto auto 19",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0x31, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x7F},
     19,
     true,
     climate::CLIMATE_MODE_HEAT_COOL,
     climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_SWING_OFF},
    {"auto auto 30 (temperatures)",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0xE1, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0xCF},
     30,
     true,
     climate::CLIMATE_MODE_HEAT_COOL,
     climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_SWING_OFF},
    {"on at 16",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0x01, 0x04, 0x00, 0x00, 0x00, 0x00, 0x20, 0xAB},
     16,
     true,
     climate::CLIMATE_MODE_HEAT,
     climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_SWING_OFF},
    {"down to 16",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x20, 0xAC},
     16,
     false,
     climate::CLIMATE_MODE_HEAT,
     climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_SWING_OFF},
    {"auto auto 30 (mode options)",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0xE1, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0xCF},
     30,
     true,
     climate::CLIMATE_MODE_HEAT_COOL,
     climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_SWING_OFF},
    {"cool auto 30",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0xE1, 0x01, 0x00, 0x00, 0x00, 0x00, 0x20, 0xCE},
     30,
     true,
     climate::CLIMATE_MODE_COOL,
     climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_SWING_OFF},
    {"dry auto 30",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0xE1, 0x02, 0x00, 0x00, 0x00, 0x00, 0x20, 0xCD},
     30,
     true,
     climate::CLIMATE_MODE_DRY,
     climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_SWING_OFF},
    {"fan (auto) (30)",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0xE1, 0x03, 0x00, 0x00, 0x00, 0x00, 0x20, 0xCC},
     30,
     true,
     climate::CLIMATE_MODE_FAN_ONLY,
     climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_SWING_OFF},
    {"heat auto 30",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0xE1, 0x04, 0x00, 0x00, 0x00, 0x00, 0x20, 0xCB},
     30,
     true,
     climate::CLIMATE_MODE_HEAT,
     climate::CLIMATE_FAN_AUTO,
     climate::CLIMATE_SWING_OFF},
    {"heat 30 high",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0xE1, 0x04, 0x01, 0x00, 0x00, 0x00, 0x20, 0xCA},
     30,
     true,
     climate::CLIMATE_MODE_HEAT,
     climate::CLIMATE_FAN_HIGH,
     climate::CLIMATE_SWING_OFF},
    {"heat 30 med",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0xE0, 0x04, 0x02, 0x00, 0x00, 0x00, 0x20, 0xCA},
     30,
     false,
     climate::CLIMATE_MODE_HEAT,
     climate::CLIMATE_FAN_MEDIUM,
     climate::CLIMATE_SWING_OFF},
    {"heat 30 low",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0xE0, 0x04, 0x03, 0x00, 0x00, 0x00, 0x20, 0xC9},
     30,
     false,
     climate::CLIMATE_MODE_HEAT,
     climate::CLIMATE_FAN_LOW,
     climate::CLIMATE_SWING_OFF},
    {"heat 30 quiet",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0xE0, 0x04, 0x04, 0x00, 0x00, 0x00, 0x20, 0xC8},
     30,
     false,
     climate::CLIMATE_MODE_HEAT,
     climate::CLIMATE_FAN_QUIET,
     climate::CLIMATE_SWING_OFF},
    {"heat 30 swing vert",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0xE0, 0x04, 0x14, 0x00, 0x00, 0x00, 0x20, 0xB8},
     30,
     false,
     climate::CLIMATE_MODE_HEAT,
     climate::CLIMATE_FAN_QUIET,
     climate::CLIMATE_SWING_VERTICAL},
    {"heat 30 noswing",
     {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30, 0xE0, 0x04, 0x04, 0x00, 0x00, 0x00, 0x20, 0xC8},
     30,
     false,
     climate::CLIMATE_MODE_HEAT,
     climate::CLIMATE_FAN_QUIET,
     climate::CLIMATE_SWING_OFF},
};

}  // namespace

TEST(FujitsuGeneralCaptureTest, DecodesEveryCapturedFrame) {
  for (const auto &frame : CAPTURED_FRAMES) {
    SCOPED_TRACE(frame.label);
    // Read through the component's own field accessors, so this also fails if the frame layout the
    // header records ever stops matching what on_receive() reads.
    EXPECT_EQ(decode_temperature(get_model(frame.bytes), get_temperature_field(frame.bytes)), frame.temperature);
    // The turn on flag is only written by transmit_state(), so this pins the frame layout rather
    // than a decode path.
    EXPECT_EQ((frame.bytes[FUJITSU_GENERAL_TEMPERATURE_BYTE] & FUJITSU_GENERAL_POWER_ON_BIT) != 0, frame.turn_on);
    EXPECT_EQ(decode_mode(get_nibble(frame.bytes, FUJITSU_GENERAL_MODE_NIBBLE), climate::CLIMATE_MODE_OFF), frame.mode);
    EXPECT_EQ(decode_fan_mode(get_nibble(frame.bytes, FUJITSU_GENERAL_FAN_NIBBLE), climate::CLIMATE_FAN_ON),
              frame.fan_mode);
    EXPECT_EQ(decode_swing_mode(get_nibble(frame.bytes, FUJITSU_GENERAL_SWING_NIBBLE)), frame.swing_mode);
  }
}

// Transmissions, read back from the timings the component hands the transmitter.

namespace {

// Records the last transmission instead of sending it
class CapturingTransmitter : public remote_base::RemoteTransmitterBase {
 public:
  CapturingTransmitter() : RemoteTransmitterBase(nullptr) {}
  int sends{0};
  remote_base::RawTimings last;

 protected:
  void send_internal(uint32_t, uint32_t) override {
    this->sends++;
    this->last = this->temp_.get_data();
  }
};

// The off command is a util message that transmit_state() sends; the .cpp keeps its code private.
constexpr uint8_t MESSAGE_TYPE_OFF = 0x02;

// The bytes of a transmission: a header mark and space, then a mark and a short or long space per
// bit, least significant bit first, then a trailer mark and space.
std::vector<uint8_t> bytes_of(const remote_base::RawTimings &timings) {
  std::vector<uint8_t> bytes((timings.size() - 4) / 16);
  for (size_t bit = 0; bit < bytes.size() * 8; bit++) {
    if (-timings[3 + 2 * bit] > 800)
      bytes[bit / 8] |= 1 << (bit % 8);
  }
  return bytes;
}

std::vector<uint8_t> util_frame(uint8_t command) {
  return {0x14, 0x63, 0x00, 0x10, 0x10, command, static_cast<uint8_t>(255 - command)};
}

std::vector<uint8_t> captured(const char *label) {
  for (const auto &frame : CAPTURED_FRAMES) {
    if (strcmp(frame.label, label) == 0)
      return {std::begin(frame.bytes), std::end(frame.bytes)};
  }
  return {};
}

struct Fixture {
  FujitsuGeneralClimate sut;
  CapturingTransmitter transmitter;

  // 16 degrees with everything else at its first value, so the state frames match the captures.
  Fixture() {
    this->sut.set_transmitter(&this->transmitter);
    this->sut.target_temperature = 16;
    this->sut.fan_mode = climate::CLIMATE_FAN_AUTO;
    this->sut.swing_mode = climate::CLIMATE_SWING_OFF;
  }

  // Transmits the state the way a climate call does
  void send_mode(climate::ClimateMode mode) { this->sut.make_call().set_mode(mode).perform(); }

  std::vector<uint8_t> sent() const { return bytes_of(this->transmitter.last); }
};

}  // namespace

TEST(FujitsuGeneralTransmitTest, UtilCommandsSendASevenByteFrameAndLeaveTheStateAlone) {
  Fixture f;
  f.send_mode(climate::CLIMATE_MODE_HEAT);
  ASSERT_EQ(f.sent(), captured("on at 16"));

  for (uint8_t command : {FUJITSU_GENERAL_MESSAGE_TYPE_ECONOMY, FUJITSU_GENERAL_MESSAGE_TYPE_NUDGE_VERTICAL,
                          FUJITSU_GENERAL_MESSAGE_TYPE_NUDGE_HORIZONTAL}) {
    SCOPED_TRACE(static_cast<int>(command));
    f.sut.transmit_util(command);
    EXPECT_EQ(f.sent(), util_frame(command));
    EXPECT_EQ(f.sut.mode, climate::CLIMATE_MODE_HEAT);
    EXPECT_FLOAT_EQ(f.sut.target_temperature, 16);
  }

  // The unit is still on, so the next state frame carries no power-on flag
  f.send_mode(climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(f.sent(), captured("down to 16"));
  EXPECT_EQ(f.transmitter.sends, 5);
}

TEST(FujitsuGeneralTransmitTest, OffIsAUtilFrameAndTheNextStateFrameTurnsTheUnitOn) {
  Fixture f;
  f.send_mode(climate::CLIMATE_MODE_HEAT);
  f.send_mode(climate::CLIMATE_MODE_HEAT);
  ASSERT_EQ(f.sent(), captured("down to 16"));

  f.send_mode(climate::CLIMATE_MODE_OFF);
  EXPECT_EQ(f.sent(), util_frame(MESSAGE_TYPE_OFF));
  EXPECT_EQ(f.sut.mode, climate::CLIMATE_MODE_OFF);

  f.send_mode(climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(f.sent(), captured("on at 16"));
}

TEST(FujitsuGeneralTransmitTest, SendsEveryCapturedStateFrame) {
  // Covers every mode and every fan speed
  for (const auto &frame : CAPTURED_FRAMES) {
    SCOPED_TRACE(frame.label);
    Fixture f;
    // A frame without the turn on flag is one the remote sends while the unit is already on
    if (!frame.turn_on)
      f.send_mode(frame.mode);
    f.sut.make_call()
        .set_mode(frame.mode)
        .set_target_temperature(frame.temperature)
        .set_fan_mode(frame.fan_mode)
        .set_swing_mode(frame.swing_mode)
        .perform();
    EXPECT_EQ(f.sent(), std::vector<uint8_t>(std::begin(frame.bytes), std::end(frame.bytes)));
  }
}

TEST(FujitsuGeneralTemperatureTest, EncodesPerModel) {
  // The two encodings only agree at 24 degrees, so everything here uses another temperature.
  EXPECT_EQ(encode_temperature(MODEL_ARRAH2E, 22), 24);  // (22 - 16) * 4
  EXPECT_EQ(encode_temperature(MODEL_ARREW4E, 22), 28);  // (22 - 8) * 2
  EXPECT_EQ(encode_temperature(MODEL_ARREW4E, 23.5), 31);
  EXPECT_EQ(encode_temperature(MODEL_ARRAH2E, 30), 56);
  EXPECT_EQ(encode_temperature(MODEL_ARREW4E, 30), 44);
  // Out of range targets clamp rather than overflow the six bit field.
  EXPECT_EQ(encode_temperature(MODEL_ARRAH2E, 55), 56);
  EXPECT_EQ(encode_temperature(MODEL_ARREW4E, 5), 16);
  // ARRAH2E advertises whole degrees, so a fractional target rounds before scaling instead of
  // becoming a quarter degree value the old nibble encoding could not send.
  EXPECT_EQ(encode_temperature(MODEL_ARRAH2E, 23.5), 32);
  EXPECT_EQ(encode_temperature(MODEL_ARRAH2E, 23.4), 28);
  EXPECT_EQ(encode_temperature(MODEL_ARRAH2E, 22.4), 24);
}

TEST(FujitsuGeneralTemperatureTest, DecodesPerModel) {
  EXPECT_FLOAT_EQ(decode_temperature(MODEL_ARRAH2E, 24), 22.0f);
  EXPECT_FLOAT_EQ(decode_temperature(MODEL_ARRAH2E, 56), 30.0f);
  EXPECT_FLOAT_EQ(decode_temperature(MODEL_ARRAH2E, 26), 22.0f);  // not a whole step
  EXPECT_FLOAT_EQ(decode_temperature(MODEL_ARREW4E, 28), 22.0f);
  EXPECT_FLOAT_EQ(decode_temperature(MODEL_ARREW4E, 31), 23.5f);
  EXPECT_FLOAT_EQ(decode_temperature(MODEL_ARREW4E, 44), 30.0f);
  // Both models read 24 degrees out of the same field value, which is why a difference confined to
  // the protocol byte looked like the whole story.
  EXPECT_FLOAT_EQ(decode_temperature(MODEL_ARRAH2E, 32), 24.0f);
  EXPECT_FLOAT_EQ(decode_temperature(MODEL_ARREW4E, 32), 24.0f);
}

TEST(FujitsuGeneralTemperatureTest, RoundTripsEveryStep) {
  // Integer counters: clang-tidy rejects floating point loop induction variables.
  for (int step = 0; step <= 14; step++) {
    const float temperature = 16.0f + step;
    SCOPED_TRACE(temperature);
    EXPECT_FLOAT_EQ(decode_temperature(MODEL_ARRAH2E, encode_temperature(MODEL_ARRAH2E, temperature)), temperature);
  }
  for (int half_step = 0; half_step <= 28; half_step++) {
    const float temperature = 16.0f + half_step * 0.5f;
    SCOPED_TRACE(temperature);
    EXPECT_FLOAT_EQ(decode_temperature(MODEL_ARREW4E, encode_temperature(MODEL_ARREW4E, temperature)), temperature);
  }
}

TEST(FujitsuGeneralTransmitTest, SendsTheModelProtocolByteAndTemperatureEncoding) {
  const std::vector<uint8_t> arrah2e_22 = {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30,
                                           0x61, 0x01, 0x00, 0x00, 0x00, 0x00, 0x20, 0x4E};
  const std::vector<uint8_t> arrew4e_22 = {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x31,
                                           0x71, 0x01, 0x00, 0x00, 0x00, 0x00, 0x20, 0x3D};
  const std::vector<uint8_t> arrew4e_23_5 = {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x31,
                                             0x7D, 0x01, 0x00, 0x00, 0x00, 0x00, 0x20, 0x31};
  // The frame ARRAH2E produced for a fractional target before the model option existed
  const std::vector<uint8_t> arrah2e_23_5 = {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x30,
                                             0x81, 0x01, 0x00, 0x00, 0x00, 0x00, 0x20, 0x2E};

  Fixture arrah2e;
  arrah2e.sut.make_call().set_mode(climate::CLIMATE_MODE_COOL).set_target_temperature(22).perform();
  EXPECT_EQ(arrah2e.sent(), arrah2e_22);

  // A fractional target still sends whole degrees on this model, as it did before the model option
  Fixture arrah2e_fractional;
  arrah2e_fractional.sut.make_call().set_mode(climate::CLIMATE_MODE_COOL).set_target_temperature(23.5f).perform();
  EXPECT_EQ(arrah2e_fractional.sent(), arrah2e_23_5);

  Fixture arrew4e;
  arrew4e.sut.set_model(MODEL_ARREW4E);
  arrew4e.sut.make_call().set_mode(climate::CLIMATE_MODE_COOL).set_target_temperature(22).perform();
  EXPECT_EQ(arrew4e.sent(), arrew4e_22);

  // The ARREW4E encoding carries half degrees, which the ARRAH2E one cannot express.
  Fixture half_degree;
  half_degree.sut.set_model(MODEL_ARREW4E);
  half_degree.sut.make_call().set_mode(climate::CLIMATE_MODE_COOL).set_target_temperature(23.5f).perform();
  EXPECT_EQ(half_degree.sent(), arrew4e_23_5);
}

namespace {

// The timings a handset sends for these bytes, least significant bit first
remote_base::RawTimings timings_of(const std::vector<uint8_t> &bytes) {
  remote_base::RawTimings timings{3300, -1600};
  for (const uint8_t byte : bytes) {
    for (uint8_t bit = 0; bit < 8; bit++) {
      timings.push_back(420);
      timings.push_back((byte >> bit) & 1 ? -1200 : -420);
    }
  }
  timings.push_back(420);
  timings.push_back(-8000);
  return timings;
}

struct ReceivedFrame {
  const char *label;
  Model configured;
  std::vector<uint8_t> bytes;
  float temperature;
};

}  // namespace

// The frame's own protocol byte picks the temperature encoding, whichever model the entity is set to
TEST(FujitsuGeneralReceiveTest, DecodesTheTemperatureBySenderProtocol) {
  const ReceivedFrame frames[] = {
      {"ARREW4E handset 24 on ARREW4E",
       MODEL_ARREW4E,
       {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x31, 0x81, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x2E},
       24.0f},
      {"ARREW4E handset 24.5 on ARREW4E",
       MODEL_ARREW4E,
       {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x31, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x2B},
       24.5f},
      {"ARREW4E handset 24.5 on ARRAH2E",
       MODEL_ARRAH2E,
       {0x14, 0x63, 0x00, 0x10, 0x10, 0xFE, 0x09, 0x31, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x2B},
       24.5f},
      {"ARRAH2E 18 on ARREW4E", MODEL_ARREW4E, captured("auto auto 18"), 18.0f},
  };
  for (const auto &frame : frames) {
    SCOPED_TRACE(frame.label);
    Fixture f;
    f.sut.set_model(frame.configured);
    const remote_base::RawTimings timings = timings_of(frame.bytes);
    // Through the listener interface the receiver calls
    remote_base::RemoteReceiverListener &listener = f.sut;
    ASSERT_TRUE(
        listener.on_receive(remote_base::RemoteReceiveData(timings, 25, remote_base::TOLERANCE_MODE_PERCENTAGE)));
    EXPECT_FLOAT_EQ(f.sut.target_temperature, frame.temperature);
  }
}

}  // namespace esphome::fujitsu_general::testing
