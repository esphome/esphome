#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include "common.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

namespace esphome::gree::testing {

TEST(GreeClimateTest, HeatCoolHiddenWithoutHeatByDefault) {
  GreeClimate climate;
  climate.set_supports_heat(false);
  climate.set_supports_cool(true);
  climate.set_supports_heat_cool(false);
  EXPECT_FALSE(climate.get_traits().supports_mode(climate::CLIMATE_MODE_HEAT_COOL));
}

TEST(GreeClimateTest, HeatCoolOverrideAdvertisedWithoutHeat) {
  GreeClimate climate;
  climate.set_supports_heat(false);
  climate.set_supports_cool(true);
  climate.set_supports_heat_cool(true);
  auto traits = climate.get_traits();
  EXPECT_TRUE(traits.supports_mode(climate::CLIMATE_MODE_HEAT_COOL));
  EXPECT_FALSE(traits.supports_mode(climate::CLIMATE_MODE_HEAT));
}

#ifdef USE_GREE_FAHRENHEIT
// Expectations from frames captured off a real YX1FF remote and the panel of a Blueridge mini-split.
TEST(GreeClimateTest, FahrenheitHalfStepsMatchCapturedRemoteFrames) {
  struct Expectation {
    float celsius;
    uint8_t temp_field;
    bool extra_degree;
  };
  const Expectation expectations[] = {
      {18.33f, 2, true},    // 65 F -- captured remote frame b1=02 b3=5C
      {18.89f, 3, false},   // 66 F -- captured remote frame b1=03 b3=58
      {21.67f, 6, false},   // 71 F
      {22.22f, 6, true},    // 72 F
      {25.0f, 9, false},    // 77 F
      {25.56f, 10, false},  // 78 F
  };
  for (const auto &expectation : expectations) {
    const uint8_t half_steps = fahrenheit_half_steps(expectation.celsius);
    EXPECT_EQ(expectation.temp_field, half_steps >> 1) << "celsius " << expectation.celsius;
    EXPECT_EQ(expectation.extra_degree, (half_steps & 1) != 0) << "celsius " << expectation.celsius;
  }
}

TEST(GreeClimateTest, FahrenheitHalfStepsCoverEveryWholeDegreeInRange) {
  // 61..86 F is the range a YX1FF remote offers.
  for (int fahrenheit = 61; fahrenheit <= 86; fahrenheit++) {
    const uint8_t half_steps = fahrenheit_half_steps(fahrenheit_to_celsius(static_cast<float>(fahrenheit)));
    const float encoded = static_cast<float>(GREE_TEMP_MIN) + 0.5f * static_cast<float>(half_steps);
    EXPECT_EQ(fahrenheit, static_cast<int>(celsius_to_fahrenheit(encoded))) << "fahrenheit " << fahrenheit;
  }
}

TEST(GreeClimateTest, FahrenheitHalfStepsHandleNonFiniteTarget) {
  // The target can still be NaN, for example before a saved state is restored.
  EXPECT_EQ(0, fahrenheit_half_steps(NAN));
}
#endif  // USE_GREE_FAHRENHEIT

// Byte 7 is zeroed in these captured YX1FF frames because calculate_checksum() computes it.
TEST(GreeClimateTest, FrameChecksumMatchesCapturedFrames) {
  EXPECT_EQ(0x30, GreeProtocol::calculate_checksum(GreeState{0x09, 0x02, 0x60, 0x5C, 0x00, 0x20, 0x00, 0x00}));
  EXPECT_EQ(0x70, GreeProtocol::calculate_checksum(GreeState{0x09, 0x0A, 0x60, 0x58, 0x00, 0x20, 0x00, 0x00}));
}

// The removed yan/yx1ff checksum `(b0 << 4) + (b1 << 4) + 0xC0` equals calculate_checksum() for every frame they
// emit.
TEST(GreeClimateTest, FrameChecksumMatchesTheRemovedFoldedFormula) {
  int mismatches = 0;
  for (int byte0 = 0; byte0 < 256; byte0++) {
    for (int byte1 = 0; byte1 < 256; byte1++) {
      // byte 2 low nibble is always 0
      static constexpr uint8_t BYTE2_VALUES[] = {0x00, 0x20, 0x60, 0x70};
      for (const uint8_t byte2 : BYTE2_VALUES) {
        for (uint8_t byte4 = 0; byte4 <= GREE_VDIR_DOWN; byte4++) {
          const GreeState frame{
              static_cast<uint8_t>(byte0), static_cast<uint8_t>(byte1), byte2, 0x50, byte4, 0x20, 0x00, 0x00};
          const uint8_t folded = static_cast<uint8_t>((byte0 << 4) + (byte1 << 4) + 0xC0);
          if (GreeProtocol::calculate_checksum(frame) != folded) {
            mismatches++;
          }
        }
      }
    }
  }
  EXPECT_EQ(0, mismatches);
}

static GreeState transmit_test_frame(Model model, climate::ClimateMode mode, climate::ClimateFanMode fan,
                                     climate::ClimateSwingMode swing) {
  CapturingTransmitter transmitter;
  GreeClimate device;
  device.set_model(model);
  device.set_transmitter(&transmitter);
  auto call = device.make_call();
  call.set_mode(mode);
  call.set_target_temperature(22);
  call.set_fan_mode(fan);
  call.set_swing_mode(swing);
  call.perform();
  return transmitter.frame(model);
}

#ifdef USE_GREE_FAHRENHEIT
// The 65 F frame captured off a real YX1FF remote, sent and received through the codec
TEST(GreeTxRegression, YX1FFFahrenheitMatchesTheCapturedRemoteFrame) {
  const GreeState captured{0x09, 0x02, 0x60, 0x5C, 0x00, 0x20, 0x00, 0x30};

  CapturingTransmitter transmitter;
  GreeClimate device;
  device.set_model(GREE_YX1FF);
  device.set_use_fahrenheit(true);
  device.set_transmitter(&transmitter);
  auto call = device.make_call();
  call.set_mode(climate::CLIMATE_MODE_COOL);
  call.set_target_temperature(fahrenheit_to_celsius(65.0f));
  call.set_fan_mode(climate::CLIMATE_FAN_AUTO);
  call.set_swing_mode(climate::CLIMATE_SWING_OFF);
  call.perform();
  EXPECT_EQ(transmitter.frame(GREE_YX1FF), captured);

  const auto decoded = GreeClimateCodec::decode(GREE_YX1FF, captured);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_TRUE(decoded->fahrenheit);
  EXPECT_TRUE(decoded->half_degree);
  EXPECT_EQ(decoded->target_temperature, GREE_TEMP_MIN + 2);
}

// A setpoint received from a remote in Fahrenheit mode must go out again as the same degree
TEST(GreeTxRegression, YX1FFReceivedFahrenheitSetpointIsSentBackUnchanged) {
  for (int fahrenheit = 61; fahrenheit <= 86; fahrenheit++) {
    SCOPED_TRACE(fahrenheit);
    const uint8_t half_steps = fahrenheit_half_steps(fahrenheit_to_celsius(static_cast<float>(fahrenheit)));
    const uint8_t byte3 = 0x50 | GREE_FAHRENHEIT_BIT | ((half_steps & 1) ? GREE_TEMP_HALF_DEGREE_BIT : 0);
    const GreeState received =
        with_checksum({0x09, static_cast<uint8_t>(half_steps >> 1), 0x60, byte3, 0x00, 0x20, 0x00, 0x00});

    CapturingTransmitter transmitter;
    GreeClimate device;
    device.set_model(GREE_YX1FF);
    device.set_use_fahrenheit(true);
    device.set_transmitter(&transmitter);
    ASSERT_TRUE(receive(device, GREE_YX1FF, received));

    auto call = device.make_call();
    call.set_fan_mode(climate::CLIMATE_FAN_LOW);
    call.perform();
    const GreeState sent = transmitter.frame(GREE_YX1FF);
    EXPECT_EQ(sent[1], received[1]);
    EXPECT_EQ(sent[3], received[3]);
  }
}
#endif  // USE_GREE_FAHRENHEIT

TEST(GreeTxRegression, SleepPresetAdvertisedOnYAC1FB9AndYX1FF) {
  for (const Model model : {GREE_YAC1FB9, GREE_YX1FF}) {
    GreeClimate device;
    device.set_model(model);
    const auto traits = device.get_traits();
    EXPECT_TRUE(traits.supports_preset(climate::CLIMATE_PRESET_NONE)) << "model " << model;
    EXPECT_TRUE(traits.supports_preset(climate::CLIMATE_PRESET_SLEEP)) << "model " << model;
  }
}

TEST(GreeTxRegression, YX1FFHighUsesFan3AndTurboWithoutSleep) {
  const GreeState expected{0x39, 0x06, 0x70, 0x50, 0x00, 0x20, 0x00, 0xB0};
  EXPECT_EQ(transmit_test_frame(GREE_YX1FF, climate::CLIMATE_MODE_COOL, climate::CLIMATE_FAN_HIGH,
                                climate::CLIMATE_SWING_OFF),
            expected);
}

TEST(GreeTxRegression, YX1FFMediumUsesFan3WithoutTurbo) {
  const GreeState expected{0x39, 0x06, 0x60, 0x50, 0x00, 0x20, 0x00, 0xB0};
  EXPECT_EQ(transmit_test_frame(GREE_YX1FF, climate::CLIMATE_MODE_COOL, climate::CLIMATE_FAN_MEDIUM,
                                climate::CLIMATE_SWING_OFF),
            expected);
}

TEST(GreeTxRegression, YX1FFVerticalSwingUsesBothVaneNibbles) {
  const GreeState expected{0x79, 0x06, 0x70, 0x50, 0x11, 0x20, 0x00, 0xC0};
  EXPECT_EQ(transmit_test_frame(GREE_YX1FF, climate::CLIMATE_MODE_COOL, climate::CLIMATE_FAN_HIGH,
                                climate::CLIMATE_SWING_VERTICAL),
            expected);
}

// Power off only clears ModelA; Turbo and the fan speed stay latched, as in IRremoteESP8266's IRGreeAC::setPower()
TEST(GreeTxRegression, YX1FFPowerOffClearsModelABit) {
  const GreeState expected{0x30, 0x06, 0x30, 0x50, 0x00, 0x20, 0x00, 0x20};
  EXPECT_EQ(
      transmit_test_frame(GREE_YX1FF, climate::CLIMATE_MODE_OFF, climate::CLIMATE_FAN_HIGH, climate::CLIMATE_SWING_OFF),
      expected);
}

TEST(GreeTxRegression, YX1FFDoesNotAdvertiseHorizontalSwing) {
  GreeClimate device;
  device.set_model(GREE_YX1FF);
  const auto traits = device.get_traits();
  EXPECT_TRUE(traits.supports_swing_mode(climate::CLIMATE_SWING_VERTICAL));
  EXPECT_FALSE(traits.supports_swing_mode(climate::CLIMATE_SWING_HORIZONTAL));
  EXPECT_FALSE(traits.supports_swing_mode(climate::CLIMATE_SWING_BOTH));
}

TEST(GreeTxRegression, YACVerticalVaneIsInLowNibble) {
  const GreeState expected{0x49, 0x06, 0x20, 0x50, 0x01, 0x20, 0x20, 0xD0};
  EXPECT_EQ(transmit_test_frame(GREE_YAC, climate::CLIMATE_MODE_COOL, climate::CLIMATE_FAN_AUTO,
                                climate::CLIMATE_SWING_VERTICAL),
            expected);
}

TEST(GreeTxRegression, YACCombinedSwingUsesBothNibbles) {
  const GreeState expected{0x49, 0x06, 0x20, 0x50, 0x11, 0x20, 0x20, 0xE0};
  EXPECT_EQ(
      transmit_test_frame(GREE_YAC, climate::CLIMATE_MODE_COOL, climate::CLIMATE_FAN_AUTO, climate::CLIMATE_SWING_BOTH),
      expected);
}

static GreeClimateData decode_climate_state(Model model, const GreeState &state) {
  auto decoded = GreeClimateCodec::decode(model, state);
  EXPECT_TRUE(decoded.has_value());
  return decoded.value_or(GreeClimateData{climate::CLIMATE_MODE_OFF, GREE_TEMP_MIN, climate::CLIMATE_FAN_AUTO,
                                          climate::CLIMATE_SWING_OFF, climate::CLIMATE_PRESET_NONE});
}

TEST(GreeYX1FF, DecodeCool22Auto) {
  const GreeState state{0x09, 0x06, 0x60, 0x50, 0x00, 0x20, 0x00, 0xB0};
  const auto decoded = decode_climate_state(GREE_YX1FF, state);

  EXPECT_EQ(decoded.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(decoded.target_temperature, 22);
  EXPECT_EQ(decoded.fan_mode, climate::CLIMATE_FAN_AUTO);
  EXPECT_EQ(decoded.swing_mode, climate::CLIMATE_SWING_OFF);
}

TEST(GreeYX1FF, DecodeTemperatures) {
  constexpr std::array<uint8_t, 5> temperatures{16, 17, 22, 27, 30};

  for (const uint8_t temperature : temperatures) {
    const GreeState state =
        with_checksum({0x09, static_cast<uint8_t>(temperature - GREE_TEMP_MIN), 0x60, 0x50, 0x00, 0x20, 0x00, 0x00});
    const auto decoded = decode_climate_state(GREE_YX1FF, state);
    EXPECT_EQ(decoded.target_temperature, temperature);
  }
}

TEST(GreeYX1FF, DecodeAllFanSpeeds) {
  struct FanCase {
    uint8_t state0;
    uint8_t state2;
    climate::ClimateFanMode expected;
  };
  constexpr std::array<FanCase, 5> cases{{
      {0x09, 0x60, climate::CLIMATE_FAN_AUTO},
      {0x19, 0x60, climate::CLIMATE_FAN_QUIET},
      {0x29, 0x60, climate::CLIMATE_FAN_LOW},
      {0x39, 0x60, climate::CLIMATE_FAN_MEDIUM},
      {0x39, 0x70, climate::CLIMATE_FAN_HIGH},
  }};

  for (const auto &test : cases) {
    const GreeState state = with_checksum({test.state0, 0x06, test.state2, 0x50, 0x00, 0x20, 0x00, 0x00});
    const auto decoded = decode_climate_state(GREE_YX1FF, state);
    EXPECT_EQ(decoded.fan_mode, test.expected);
  }
}

TEST(GreeYX1FF, DecodeSwingOffAndOn) {
  const GreeState swing_off{0x39, 0x06, 0x70, 0x50, 0x00, 0x20, 0x00, 0xB0};
  const GreeState swing_on{0x79, 0x06, 0x70, 0x50, 0x11, 0x20, 0x00, 0xC0};

  const auto off = decode_climate_state(GREE_YX1FF, swing_off);
  const auto on = decode_climate_state(GREE_YX1FF, swing_on);

  EXPECT_EQ(off.swing_mode, climate::CLIMATE_SWING_OFF);
  EXPECT_EQ(on.swing_mode, climate::CLIMATE_SWING_VERTICAL);
}

TEST(GreeYX1FF, DecodeModes) {
  struct ModeCase {
    GreeState state;
    climate::ClimateMode expected;
  };
  const std::array<ModeCase, 5> cases{{
      {{0x38, 0x09, 0x60, 0x50, 0x00, 0x20, 0x00, 0xD0}, climate::CLIMATE_MODE_HEAT_COOL},
      {{0x39, 0x06, 0x70, 0x50, 0x00, 0x20, 0x00, 0xB0}, climate::CLIMATE_MODE_COOL},
      {{0x5A, 0x04, 0x60, 0x50, 0x11, 0x20, 0x00, 0xB0}, climate::CLIMATE_MODE_DRY},
      {{0x5B, 0x08, 0x60, 0x50, 0x11, 0x20, 0x00, 0x00}, climate::CLIMATE_MODE_FAN_ONLY},
      {{0x0C, 0x0C, 0x60, 0x50, 0x00, 0x20, 0x00, 0x40}, climate::CLIMATE_MODE_HEAT},
  }};

  for (const auto &test : cases) {
    const auto decoded = decode_climate_state(GREE_YX1FF, test.state);
    EXPECT_EQ(decoded.mode, test.expected);
  }
}

TEST(GreeYX1FF, DecodeOffAndRememberedFields) {
  const GreeState state{0x31, 0x06, 0x30, 0x50, 0x00, 0x20, 0x00, 0x30};
  const auto decoded = decode_climate_state(GREE_YX1FF, state);

  EXPECT_EQ(decoded.mode, climate::CLIMATE_MODE_OFF);
  EXPECT_EQ(decoded.target_temperature, 22);
  EXPECT_EQ(decoded.fan_mode, climate::CLIMATE_FAN_HIGH);
}

TEST(GreeYX1FF, ExactTransmitStatesMatchCaptures) {
  const GreeClimateData cool_auto{climate::CLIMATE_MODE_COOL,   22,
                                  climate::CLIMATE_FAN_AUTO,    climate::CLIMATE_SWING_OFF,
                                  climate::CLIMATE_PRESET_NONE, GREE_MODE_BIT_LIGHT};
  const GreeClimateData cool_turbo_swing{climate::CLIMATE_MODE_COOL,   22,
                                         climate::CLIMATE_FAN_HIGH,    climate::CLIMATE_SWING_VERTICAL,
                                         climate::CLIMATE_PRESET_NONE, GREE_MODE_BIT_LIGHT};

  EXPECT_EQ(GreeClimateCodec::encode(GREE_YX1FF, cool_auto),
            (GreeState{0x09, 0x06, 0x60, 0x50, 0x00, 0x20, 0x00, 0xB0}));
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YX1FF, cool_turbo_swing),
            (GreeState{0x79, 0x06, 0x70, 0x50, 0x11, 0x20, 0x00, 0xC0}));
}

TEST(GreeYB1FA, DecodeCapturedPowerTemperatureAndModes) {
  struct Capture {
    GreeState state;
    climate::ClimateMode mode;
    uint8_t temperature;
    climate::ClimateFanMode fan_mode;
    climate::ClimateSwingMode swing_mode;
  };
  const std::array<Capture, 8> captures{{
      {{0x31, 0x04, 0x20, 0x50, 0x00, 0x21, 0x00, 0x10},
       climate::CLIMATE_MODE_OFF,
       20,
       climate::CLIMATE_FAN_HIGH,
       climate::CLIMATE_SWING_OFF},
      {{0x39, 0x04, 0x60, 0x50, 0x00, 0x21, 0x00, 0x90},
       climate::CLIMATE_MODE_COOL,
       20,
       climate::CLIMATE_FAN_HIGH,
       climate::CLIMATE_SWING_OFF},
      {{0x39, 0x05, 0x60, 0x50, 0x04, 0x21, 0x00, 0xA0},
       climate::CLIMATE_MODE_COOL,
       21,
       climate::CLIMATE_FAN_HIGH,
       climate::CLIMATE_SWING_OFF},
      {{0x1A, 0x08, 0x60, 0x50, 0x00, 0x21, 0x00, 0xE0},
       climate::CLIMATE_MODE_DRY,
       24,
       climate::CLIMATE_FAN_LOW,
       climate::CLIMATE_SWING_OFF},
      {{0x3B, 0x06, 0x60, 0x50, 0x04, 0x21, 0x00, 0xD0},
       climate::CLIMATE_MODE_FAN_ONLY,
       22,
       climate::CLIMATE_FAN_HIGH,
       climate::CLIMATE_SWING_OFF},
      {{0x3C, 0x06, 0x60, 0x50, 0x00, 0x21, 0x00, 0xE0},
       climate::CLIMATE_MODE_HEAT,
       22,
       climate::CLIMATE_FAN_HIGH,
       climate::CLIMATE_SWING_OFF},
      {{0x48, 0x09, 0x60, 0x50, 0x01, 0x21, 0x00, 0xD0},
       climate::CLIMATE_MODE_HEAT_COOL,
       25,
       climate::CLIMATE_FAN_AUTO,
       climate::CLIMATE_SWING_VERTICAL},
      {{0x39, 0x04, 0x60, 0x50, 0x04, 0x20, 0x00, 0x90},
       climate::CLIMATE_MODE_COOL,
       20,
       climate::CLIMATE_FAN_HIGH,
       climate::CLIMATE_SWING_OFF},
  }};

  for (const auto &capture : captures) {
    const auto decoded = decode_climate_state(GREE_YB1FA, capture.state);
    EXPECT_EQ(decoded.mode, capture.mode);
    EXPECT_EQ(decoded.target_temperature, capture.temperature);
    EXPECT_EQ(decoded.fan_mode, capture.fan_mode);
    EXPECT_EQ(decoded.swing_mode, capture.swing_mode);
  }
}

TEST(GreeYB1FA, DecodeCapturedSwingPositions) {
  struct Capture {
    GreeState state;
    climate::ClimateSwingMode expected;
  };
  const std::array<Capture, 10> captures{{
      {{0x39, 0x04, 0x60, 0x50, 0x00, 0x21, 0x00, 0x90}, climate::CLIMATE_SWING_OFF},
      {{0x79, 0x04, 0x60, 0x50, 0x01, 0x21, 0x00, 0x90}, climate::CLIMATE_SWING_VERTICAL},
      {{0x39, 0x04, 0x60, 0x50, 0x02, 0x21, 0x00, 0x90}, climate::CLIMATE_SWING_OFF},
      {{0x39, 0x04, 0x60, 0x50, 0x03, 0x21, 0x00, 0x90}, climate::CLIMATE_SWING_OFF},
      {{0x39, 0x04, 0x60, 0x50, 0x04, 0x21, 0x00, 0x90}, climate::CLIMATE_SWING_OFF},
      {{0x39, 0x04, 0x60, 0x50, 0x05, 0x21, 0x00, 0x90}, climate::CLIMATE_SWING_OFF},
      {{0x39, 0x04, 0x60, 0x50, 0x06, 0x21, 0x00, 0x90}, climate::CLIMATE_SWING_OFF},
      {{0x79, 0x04, 0x60, 0x50, 0x07, 0x21, 0x00, 0x90}, climate::CLIMATE_SWING_VERTICAL},
      {{0x79, 0x04, 0x60, 0x50, 0x09, 0x21, 0x00, 0x90}, climate::CLIMATE_SWING_VERTICAL},
      {{0x79, 0x04, 0x60, 0x50, 0x0B, 0x21, 0x00, 0x90}, climate::CLIMATE_SWING_VERTICAL},
  }};

  for (const auto &capture : captures) {
    const auto decoded = decode_climate_state(GREE_YB1FA, capture.state);
    EXPECT_EQ(decoded.swing_mode, capture.expected);
  }
}

TEST(GreeYB1FA, DecodeCapturedFanTurboAndFeatureFields) {
  struct Capture {
    GreeState state;
    climate::ClimateFanMode expected;
    uint8_t feature_bits;
  };
  const std::array<Capture, 7> captures{{
      {{0x59, 0x04, 0x60, 0x50, 0x01, 0x21, 0x00, 0x90}, climate::CLIMATE_FAN_LOW, GREE_MODE_BIT_LIGHT},
      {{0x69, 0x04, 0x60, 0x50, 0x01, 0x21, 0x00, 0x90}, climate::CLIMATE_FAN_MEDIUM, GREE_MODE_BIT_LIGHT},
      {{0x79, 0x04, 0x60, 0x50, 0x01, 0x21, 0x00, 0x90}, climate::CLIMATE_FAN_HIGH, GREE_MODE_BIT_LIGHT},
      {{0x49, 0x04, 0x60, 0x50, 0x01, 0x21, 0x00, 0x90}, climate::CLIMATE_FAN_AUTO, GREE_MODE_BIT_LIGHT},
      {{0x49, 0x04, 0x70, 0x50, 0x01, 0x21, 0x00, 0x90},
       climate::CLIMATE_FAN_HIGH,
       GREE_MODE_BIT_TURBO | GREE_MODE_BIT_LIGHT},
      {{0x49, 0x04, 0xE0, 0x50, 0x01, 0x21, 0x00, 0x90},
       climate::CLIMATE_FAN_AUTO,
       GREE_MODE_BIT_LIGHT | GREE_MODE_BIT_XFAN},
      {{0x79, 0x04, 0x40, 0x50, 0x01, 0x21, 0x00, 0x90}, climate::CLIMATE_FAN_HIGH, 0},
  }};

  for (const auto &capture : captures) {
    const auto decoded = decode_climate_state(GREE_YB1FA, capture.state);
    EXPECT_EQ(decoded.fan_mode, capture.expected);
    EXPECT_EQ(decoded.feature_bits, capture.feature_bits);
  }
}

TEST(GreeYB1FA, DecodeCapturedTimerFramesAndRejectAuxiliaryFrames) {
  constexpr std::array<GreeState, 2> climate_frames{{
      {0x79, 0xB4, 0x62, 0x50, 0x01, 0x20, 0x00, 0xB0},
      {0x79, 0xD4, 0x61, 0x50, 0x01, 0x20, 0x00, 0xA0},
  }};
  constexpr std::array<GreeState, 3> auxiliary_frames{{
      {0x79, 0xB4, 0x62, 0x60, 0xF6, 0x0A, 0x00, 0x82},
      {0x79, 0xD4, 0x61, 0x60, 0x00, 0x08, 0x51, 0xD1},
      {0x79, 0xD4, 0x61, 0x60, 0xF5, 0x1A, 0x51, 0xD3},
  }};

  for (const auto &state : climate_frames) {
    const auto decoded = decode_climate_state(GREE_YB1FA, state);
    EXPECT_EQ(decoded.mode, climate::CLIMATE_MODE_COOL);
    EXPECT_EQ(decoded.target_temperature, 20);
    EXPECT_EQ(decoded.fan_mode, climate::CLIMATE_FAN_HIGH);
    EXPECT_EQ(decoded.swing_mode, climate::CLIMATE_SWING_VERTICAL);
  }
  for (const auto &state : auxiliary_frames) {
    EXPECT_TRUE(GreeProtocol::valid_checksum(state));
    EXPECT_FALSE(GreeClimateCodec::decode(GREE_YB1FA, state).has_value());
  }
}

TEST(GreeYB1FA, ExactTransmitStateUsesYB1FAFanAndSwingEncoding) {
  const GreeClimateData data{climate::CLIMATE_MODE_COOL,   20,
                             climate::CLIMATE_FAN_HIGH,    climate::CLIMATE_SWING_VERTICAL,
                             climate::CLIMATE_PRESET_NONE, GREE_MODE_BIT_LIGHT};

  EXPECT_EQ(GreeClimateCodec::encode(GREE_YB1FA, data), (GreeState{0x79, 0x04, 0x60, 0x50, 0x01, 0x20, 0x00, 0x90}));
}

TEST(GreeYB1FA, FeatureSwitchBitsPreserveModelA) {
  GreeClimateData data{climate::CLIMATE_MODE_COOL, 20, climate::CLIMATE_FAN_HIGH, climate::CLIMATE_SWING_VERTICAL,
                       climate::CLIMATE_PRESET_NONE};

  data.feature_bits = GREE_MODE_BIT_LIGHT;
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YB1FA, data), (GreeState{0x79, 0x04, 0x60, 0x50, 0x01, 0x20, 0x00, 0x90}));
  data.feature_bits = GREE_MODE_BIT_TURBO | GREE_MODE_BIT_LIGHT | GREE_MODE_BIT_XFAN;
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YB1FA, data), (GreeState{0x79, 0x04, 0xF0, 0x50, 0x01, 0x20, 0x00, 0x90}));
  data.feature_bits = 0;
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YB1FA, data), (GreeState{0x79, 0x04, 0x40, 0x50, 0x01, 0x20, 0x00, 0x90}));
}

TEST(GreeClimateCodec, FeatureCapabilitiesAreModelSpecific) {
  GreeClimateData data{climate::CLIMATE_MODE_COOL,
                       20,
                       climate::CLIMATE_FAN_AUTO,
                       climate::CLIMATE_SWING_OFF,
                       climate::CLIMATE_PRESET_NONE,
                       GREE_MODE_BIT_TURBO | GREE_MODE_BIT_LIGHT | GREE_MODE_BIT_HEALTH | GREE_MODE_BIT_XFAN};

  EXPECT_EQ(GreeClimateCodec::encode(GREE_YX1FF, data)[2], GREE_MODEL_A_BIT | GREE_MODE_BIT_LIGHT);
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YB1FA, data)[2],
            GREE_MODEL_A_BIT | GREE_MODE_BIT_TURBO | GREE_MODE_BIT_LIGHT | GREE_MODE_BIT_XFAN);
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YAN, data)[2],
            GREE_MODE_BIT_TURBO | GREE_MODE_BIT_LIGHT | GREE_MODE_BIT_HEALTH | GREE_MODE_BIT_XFAN);
}

TEST(GreeClimateCodec, OtherModelsTransmitStateRegression) {
  GreeClimateData source{climate::CLIMATE_MODE_COOL, 22, climate::CLIMATE_FAN_MEDIUM, climate::CLIMATE_SWING_VERTICAL,
                         climate::CLIMATE_PRESET_NONE};

  EXPECT_EQ(GreeClimateCodec::encode(GREE_GENERIC, source),
            (GreeState{0x29, 0x06, 0x00, 0x00, 0x00, 0x20, 0x00, 0xB0}));
  source.feature_bits = 0xA0;
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YAN, source), (GreeState{0x29, 0x06, 0xA0, 0x50, 0x01, 0x20, 0x00, 0xB0}));
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YAA, source), (GreeState{0x69, 0x06, 0xA0, 0x50, 0x00, 0x20, 0x20, 0xD0}));
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YAC, source), (GreeState{0x69, 0x06, 0xA0, 0x50, 0x01, 0x20, 0x20, 0xD0}));
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YAC1FB9, source),
            (GreeState{0x69, 0x06, 0xA0, 0x50, 0x00, 0x20, 0x20, 0xD0}));
  source.feature_bits = 0;
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YAG, source), (GreeState{0x69, 0x06, 0x60, 0x50, 0x01, 0x40, 0x00, 0xD0}));
}

TEST(GreeClimateCodec, LegacyModelsClimateStateRoundTrip) {
  struct LegacyCase {
    Model model;
    GreeClimateData source;
  };

  const std::array<LegacyCase, 8> cases{{
      {GREE_GENERIC,
       {climate::CLIMATE_MODE_COOL, 22, climate::CLIMATE_FAN_MEDIUM, climate::CLIMATE_SWING_OFF,
        climate::CLIMATE_PRESET_NONE}},
      {GREE_YAN,
       {climate::CLIMATE_MODE_HEAT, 24, climate::CLIMATE_FAN_LOW, climate::CLIMATE_SWING_VERTICAL,
        climate::CLIMATE_PRESET_NONE, GREE_MODE_BIT_TURBO | GREE_MODE_BIT_LIGHT | GREE_MODE_BIT_XFAN}},
      {GREE_YAA,
       {climate::CLIMATE_MODE_COOL, 21, climate::CLIMATE_FAN_HIGH, climate::CLIMATE_SWING_VERTICAL,
        climate::CLIMATE_PRESET_NONE, GREE_MODE_BIT_LIGHT | GREE_MODE_BIT_XFAN}},
      {GREE_YAC,
       {climate::CLIMATE_MODE_COOL, 23, climate::CLIMATE_FAN_MEDIUM, climate::CLIMATE_SWING_HORIZONTAL,
        climate::CLIMATE_PRESET_NONE, GREE_MODE_BIT_LIGHT}},
      {GREE_YAC,
       {climate::CLIMATE_MODE_HEAT, 25, climate::CLIMATE_FAN_AUTO, climate::CLIMATE_SWING_BOTH,
        climate::CLIMATE_PRESET_NONE, GREE_MODE_BIT_TURBO | GREE_MODE_BIT_LIGHT}},
      {GREE_YAC1FB9,
       {climate::CLIMATE_MODE_DRY, 20, climate::CLIMATE_FAN_LOW, climate::CLIMATE_SWING_VERTICAL,
        climate::CLIMATE_PRESET_NONE, GREE_MODE_BIT_LIGHT}},
      {GREE_YAG,
       {climate::CLIMATE_MODE_FAN_ONLY, 22, climate::CLIMATE_FAN_HIGH, climate::CLIMATE_SWING_HORIZONTAL,
        climate::CLIMATE_PRESET_NONE}},
      {GREE_YAG,
       {climate::CLIMATE_MODE_COOL, 19, climate::CLIMATE_FAN_LOW, climate::CLIMATE_SWING_BOTH,
        climate::CLIMATE_PRESET_NONE}},
  }};

  for (const auto &test : cases) {
    const GreeState state = GreeClimateCodec::encode(test.model, test.source);
    const auto decoded = decode_climate_state(test.model, state);

    EXPECT_EQ(decoded.mode, test.source.mode);
    EXPECT_EQ(decoded.target_temperature, test.source.target_temperature);
    EXPECT_EQ(decoded.fan_mode, test.source.fan_mode);
    EXPECT_EQ(decoded.swing_mode, test.source.swing_mode);
    EXPECT_EQ(decoded.feature_bits, test.source.feature_bits);
  }
}

TEST(GreeYAA, DecodeAcceptsOemTimerAndAuxiliaryFields) {
  GreeClimateData source{climate::CLIMATE_MODE_COOL,   22,
                         climate::CLIMATE_FAN_HIGH,    climate::CLIMATE_SWING_VERTICAL,
                         climate::CLIMATE_PRESET_NONE, GREE_MODE_BIT_LIGHT | GREE_MODE_BIT_XFAN};
  GreeState state = GreeClimateCodec::encode(GREE_YAA, source);

  // Keep the standard mode/fan/temp/feature fields but populate fields that vary between OEM remotes.
  state[1] |= 0xB0;  // Timer enabled, half-hour flag, and timer tens.
  state[2] = (state[2] & 0xF0) | 0x08;
  state[3] = 0x5C;  // Fahrenheit/extra-degree flags plus the usual upper nibble.
  state[4] = GREE_VDIR_SWING_UP;
  state[5] = 0x66;  // Display temperature, I-Feel, fixed bits, and WiFi.
  state[6] = 0xA5;

  const auto decoded = decode_climate_state(GREE_YAA, with_checksum(state));
  EXPECT_EQ(decoded.mode, source.mode);
  EXPECT_EQ(decoded.target_temperature, source.target_temperature);
  EXPECT_EQ(decoded.fan_mode, source.fan_mode);
  EXPECT_EQ(decoded.swing_mode, source.swing_mode);
  EXPECT_EQ(decoded.feature_bits, source.feature_bits);
}

TEST(GreeProtocol, YAC1FB9SignalRoundTrip) {
  const GreeClimateData source{climate::CLIMATE_MODE_COOL,   22,
                               climate::CLIMATE_FAN_MEDIUM,  climate::CLIMATE_SWING_VERTICAL,
                               climate::CLIMATE_PRESET_NONE, GREE_MODE_BIT_LIGHT};
  const GreeState expected = GreeClimateCodec::encode(GREE_YAC1FB9, source);
  auto decoded = decode_signal(GREE_YAC1FB9, encode_signal(GREE_YAC1FB9, expected));

  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded.value_or(GreeState{}), expected);
}

TEST(GreeYAC1FB9, SleepPresetCodecAndIRRoundTrip) {
  GreeClimateData data{climate::CLIMATE_MODE_COOL,   22,
                       climate::CLIMATE_FAN_MEDIUM,  climate::CLIMATE_SWING_VERTICAL,
                       climate::CLIMATE_PRESET_NONE, GREE_MODE_BIT_LIGHT};
  const GreeState awake = GreeClimateCodec::encode(GREE_YAC1FB9, data);
  EXPECT_EQ(awake[0] & GREE_PRESET_SLEEP_BIT, 0U);

  data.preset = climate::CLIMATE_PRESET_SLEEP;
  const GreeState asleep = GreeClimateCodec::encode(GREE_YAC1FB9, data);
  EXPECT_EQ(asleep[0], static_cast<uint8_t>(awake[0] | GREE_PRESET_SLEEP_BIT));
  EXPECT_EQ(asleep[7], awake[7]);  // Sleep does not affect the checksum's low-nibble sum.
  EXPECT_TRUE(GreeProtocol::valid_checksum(asleep));

  const auto wire_frame = decode_signal(GREE_YAC1FB9, encode_signal(GREE_YAC1FB9, asleep));
  ASSERT_TRUE(wire_frame.has_value());
  EXPECT_EQ(*wire_frame, asleep);

  const auto decoded_sleep = GreeClimateCodec::decode(GREE_YAC1FB9, *wire_frame);
  ASSERT_TRUE(decoded_sleep.has_value());
  EXPECT_EQ(decoded_sleep->preset, climate::CLIMATE_PRESET_SLEEP);
  EXPECT_EQ(decoded_sleep->mode, data.mode);
  EXPECT_EQ(decoded_sleep->target_temperature, data.target_temperature);

  const auto decoded_awake = GreeClimateCodec::decode(GREE_YAC1FB9, awake);
  ASSERT_TRUE(decoded_awake.has_value());
  EXPECT_EQ(decoded_awake->preset, climate::CLIMATE_PRESET_NONE);
}

TEST(GreeYAC1FB9, ReceivedSleepPresetUpdatesClimate) {
  GreeClimateData data{climate::CLIMATE_MODE_COOL, 22, climate::CLIMATE_FAN_MEDIUM, climate::CLIMATE_SWING_OFF,
                       climate::CLIMATE_PRESET_SLEEP};
  GreeClimate device;
  device.set_model(GREE_YAC1FB9);

  EXPECT_TRUE(receive(device, GREE_YAC1FB9, GreeClimateCodec::encode(GREE_YAC1FB9, data)));
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_SLEEP);

  data.preset = climate::CLIMATE_PRESET_NONE;
  EXPECT_TRUE(receive(device, GREE_YAC1FB9, GreeClimateCodec::encode(GREE_YAC1FB9, data)));
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_NONE);
}

TEST(GreeYX1FF, ClimateStateRoundTrip) {
  constexpr std::array<climate::ClimateMode, 6> modes{
      climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT_COOL, climate::CLIMATE_MODE_COOL,
      climate::CLIMATE_MODE_DRY, climate::CLIMATE_MODE_FAN_ONLY,  climate::CLIMATE_MODE_HEAT,
  };
  constexpr std::array<uint8_t, 5> temperatures{16, 17, 22, 27, 30};
  constexpr std::array<climate::ClimateFanMode, 5> fans{
      climate::CLIMATE_FAN_AUTO,   climate::CLIMATE_FAN_QUIET, climate::CLIMATE_FAN_LOW,
      climate::CLIMATE_FAN_MEDIUM, climate::CLIMATE_FAN_HIGH,
  };
  constexpr std::array<climate::ClimateSwingMode, 2> swings{
      climate::CLIMATE_SWING_OFF,
      climate::CLIMATE_SWING_VERTICAL,
  };
  constexpr std::array<climate::ClimatePreset, 2> presets{
      climate::CLIMATE_PRESET_NONE,
      climate::CLIMATE_PRESET_SLEEP,
  };

  for (const auto mode : modes) {
    for (const auto temperature : temperatures) {
      for (const auto fan : fans) {
        for (const auto swing : swings) {
          for (const auto preset : presets) {
            const GreeClimateData source{mode, temperature, fan, swing, preset, GREE_MODE_BIT_LIGHT};
            const GreeState state = GreeClimateCodec::encode(GREE_YX1FF, source);
            const auto decoded = decode_climate_state(GREE_YX1FF, state);

            EXPECT_EQ(decoded.mode, source.mode);
            EXPECT_EQ(decoded.target_temperature, source.target_temperature);
            EXPECT_EQ(decoded.fan_mode, source.fan_mode);
            EXPECT_EQ(decoded.swing_mode, source.swing_mode);
            EXPECT_EQ(decoded.preset, source.preset);
            EXPECT_EQ(decoded.feature_bits, source.feature_bits);
          }
        }
      }
    }
  }
}

TEST(GreeYB1FA, ClimateStateRoundTrip) {
  constexpr std::array<climate::ClimateMode, 6> modes{
      climate::CLIMATE_MODE_OFF, climate::CLIMATE_MODE_HEAT_COOL, climate::CLIMATE_MODE_COOL,
      climate::CLIMATE_MODE_DRY, climate::CLIMATE_MODE_FAN_ONLY,  climate::CLIMATE_MODE_HEAT,
  };
  constexpr std::array<uint8_t, 5> temperatures{16, 17, 22, 27, 30};
  constexpr std::array<climate::ClimateFanMode, 4> fans{
      climate::CLIMATE_FAN_AUTO,
      climate::CLIMATE_FAN_LOW,
      climate::CLIMATE_FAN_MEDIUM,
      climate::CLIMATE_FAN_HIGH,
  };
  constexpr std::array<climate::ClimateSwingMode, 2> swings{
      climate::CLIMATE_SWING_OFF,
      climate::CLIMATE_SWING_VERTICAL,
  };
  constexpr std::array<climate::ClimatePreset, 1> presets{
      climate::CLIMATE_PRESET_NONE,
  };

  for (const auto mode : modes) {
    for (const auto temperature : temperatures) {
      for (const auto fan : fans) {
        for (const auto swing : swings) {
          for (const auto preset : presets) {
            const GreeClimateData source{mode, temperature, fan, swing, preset, GREE_MODE_BIT_LIGHT};
            const GreeState state = GreeClimateCodec::encode(GREE_YB1FA, source);
            const auto decoded = decode_climate_state(GREE_YB1FA, state);

            EXPECT_EQ(decoded.mode, source.mode);
            EXPECT_EQ(decoded.target_temperature, source.target_temperature);
            EXPECT_EQ(decoded.fan_mode, source.fan_mode);
            EXPECT_EQ(decoded.swing_mode, source.swing_mode);
            EXPECT_EQ(decoded.preset, source.preset);
            EXPECT_EQ(decoded.feature_bits, source.feature_bits);
          }
        }
      }
    }
  }
}

TEST(GreeProtocol, SignalRoundTrip) {
  const GreeState expected{0x79, 0x06, 0x70, 0x50, 0x11, 0x20, 0x00, 0xC0};
  auto decoded = decode_signal(GREE_YX1FF, encode_signal(GREE_YX1FF, expected));

  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded.value_or(GreeState{}), expected);
}

TEST(GreeProtocol, RejectsCorruptChecksum) {
  GreeState state{0x09, 0x06, 0x60, 0x50, 0x00, 0x20, 0x00, 0xB0};
  state[7] ^= 0x10;
  EXPECT_FALSE(decode_signal(GREE_YX1FF, encode_signal(GREE_YX1FF, state)).has_value());
}

TEST(GreeProtocol, RejectsWrongSeparator) {
  const GreeState state{0x09, 0x06, 0x60, 0x50, 0x00, 0x20, 0x00, 0xB0};
  auto raw = encode_signal(GREE_YX1FF, state);
  raw[69] = -static_cast<int32_t>(GREE_ZERO_SPACE);  // Change separator 010 to 000.
  EXPECT_FALSE(decode_signal(GREE_YX1FF, raw).has_value());
}

TEST(GreeProtocol, RejectsTruncatedFirstBlock) {
  const GreeState state{0x09, 0x06, 0x60, 0x50, 0x00, 0x20, 0x00, 0xB0};
  auto raw = encode_signal(GREE_YX1FF, state);
  raw.resize(66);  // Header plus the first 32 data bits.
  EXPECT_FALSE(decode_signal(GREE_YX1FF, raw).has_value());
}

TEST(GreeProtocol, RejectsBadHeader) {
  const GreeState state{0x09, 0x06, 0x60, 0x50, 0x00, 0x20, 0x00, 0xB0};
  auto raw = encode_signal(GREE_YX1FF, state);
  raw[0] = 1000;
  EXPECT_FALSE(decode_signal(GREE_YX1FF, raw).has_value());
}

TEST(GreeProtocol, RejectsBadInterBlockGap) {
  const GreeState state{0x09, 0x06, 0x60, 0x50, 0x00, 0x20, 0x00, 0xB0};
  auto raw = encode_signal(GREE_YX1FF, state);
  raw[73] = -5000;
  EXPECT_FALSE(decode_signal(GREE_YX1FF, raw).has_value());
}

TEST(GreeYX1FF, RejectsInvalidStateFields) {
  constexpr std::array<GreeState, 8> invalid_states{{
      {0x0F, 0x06, 0x60, 0x50, 0x00, 0x20, 0x00, 0x00},  // Invalid operation mode.
      {0x09, 0x0F, 0x60, 0x50, 0x00, 0x20, 0x00, 0x00},  // Temperature above 30 degrees.
      {0x09, 0x06, 0x70, 0x50, 0x00, 0x20, 0x00, 0x00},  // Turbo without fan speed 3.
      {0x49, 0x06, 0x60, 0x50, 0x00, 0x20, 0x00, 0x00},  // Swing flag without swing payload.
      {0x09, 0x06, 0x20, 0x50, 0x00, 0x20, 0x00, 0x00},  // ModelA bit does not match power.
      {0x09, 0x06, 0x6A, 0x50, 0x00, 0x20, 0x00, 0x00},  // Invalid timer units digit.
      {0x09, 0x66, 0x60, 0x50, 0x00, 0x20, 0x00, 0x00},  // Invalid timer tens digit.
      {0x09, 0x56, 0x64, 0x50, 0x00, 0x20, 0x00, 0x00},  // Timer above the 24-hour maximum.
  }};

  for (const auto &state : invalid_states)
    EXPECT_FALSE(GreeClimateCodec::decode(GREE_YX1FF, with_checksum(state)).has_value());
}

TEST(GreeYX1FF, DecodeIgnoresLightAndXFan) {
  constexpr std::array<uint8_t, 4> byte2_values{
      GREE_MODEL_A_BIT,
      GREE_MODEL_A_BIT | GREE_MODE_BIT_LIGHT,
      GREE_MODEL_A_BIT | GREE_MODE_BIT_XFAN,
      GREE_MODEL_A_BIT | GREE_MODE_BIT_LIGHT | GREE_MODE_BIT_XFAN,
  };

  for (const uint8_t byte2 : byte2_values) {
    const auto decoded =
        decode_climate_state(GREE_YX1FF, with_checksum({0x09, 0x06, byte2, 0x50, 0x00, 0x20, 0x00, 0x00}));
    EXPECT_EQ(decoded.mode, climate::CLIMATE_MODE_COOL);
    EXPECT_EQ(decoded.target_temperature, 22);
  }
}

TEST(GreeProtocol, DecodesRealCapturedPulseTimings) {
  // Captured GREE frame from a physical remote. Marks and spaces vary around their nominal values.
  const RawTimings raw{
      9008, -4496,  644, -1660, 676, -530,  648, -558,  672, -1636, 646, -1660, 644, -556, 650, -584,  626, -560,
      644,  -580,   628, -1680, 624, -560,  648, -1662, 644, -582,  648, -536,  674, -530, 646, -580,  628, -560,
      670,  -532,   646, -562,  644, -556,  672, -536,  648, -1662, 646, -1660, 652, -554, 644, -558,  672, -538,
      644,  -560,   668, -560,  648, -1638, 668, -536,  644, -1660, 668, -532,  648, -560, 648, -1660, 674, -554,
      622,  -19990, 646, -580,  624, -1660, 648, -556,  648, -558,  674, -556,  622, -560, 644, -564,  668, -536,
      646,  -1662,  646, -1658, 672, -534,  648, -558,  644, -562,  648, -1662, 644, -584, 622, -558,  648, -562,
      668,  -534,   670, -536,  670, -532,  672, -536,  646, -560,  646, -558,  648, -558, 670, -534,  650, -558,
      646,  -560,   646, -560,  668, -1638, 646, -1662, 646, -1660, 646, -1660, 648,
  };
  const GreeState expected{0x19, 0x0A, 0x60, 0x50, 0x02, 0x23, 0x00, 0xF0};

  auto decoded = decode_signal(GREE_YX1FF, raw);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded.value_or(GreeState{}), expected);
}

class TestFeatureSwitch : public switch_::Switch {
 protected:
  void write_state(bool state) override { this->publish_state(state); }
};

TEST(GreeYAA, ReceivePublishesStateAndFeatureBitsWithoutRetransmitting) {
  const GreeClimateData source{climate::CLIMATE_MODE_COOL,   22,
                               climate::CLIMATE_FAN_HIGH,    climate::CLIMATE_SWING_VERTICAL,
                               climate::CLIMATE_PRESET_NONE, GREE_MODE_BIT_LIGHT};
  const GreeState state = GreeClimateCodec::encode(GREE_YAA, source);
  CapturingTransmitter transmitter;
  GreeClimate device;
  device.set_model(GREE_YAA);
  device.set_transmitter(&transmitter);
  TestFeatureSwitch light;
  device.register_feature_switch(GreeFeature::GREE_FEATURE_LIGHT, &light);

  ASSERT_TRUE(receive(device, GREE_YAA, state));
  EXPECT_EQ(transmitter.send_count, 0U);
  EXPECT_EQ(device.mode, source.mode);
  EXPECT_FLOAT_EQ(device.target_temperature, source.target_temperature);
  ASSERT_TRUE(device.fan_mode.has_value());
  EXPECT_EQ(device.fan_mode.value_or(climate::CLIMATE_FAN_ON), source.fan_mode);
  EXPECT_EQ(device.swing_mode, source.swing_mode);
  EXPECT_TRUE(device.get_feature_state(GreeFeature::GREE_FEATURE_LIGHT));
  EXPECT_TRUE(light.state);
}

TEST(GreeYX1FF, ReceivePublishesWithoutRetransmitting) {
  const GreeState state{0x79, 0x06, 0x70, 0x50, 0x11, 0x20, 0x00, 0xC0};
  CapturingTransmitter transmitter;
  GreeClimate device;
  device.set_model(GREE_YX1FF);
  device.set_transmitter(&transmitter);
  device.current_temperature = 21.5f;

  ASSERT_TRUE(receive(device, GREE_YX1FF, state));
  EXPECT_EQ(transmitter.send_count, 0U);
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_FLOAT_EQ(device.target_temperature, 22.0f);
  ASSERT_TRUE(device.fan_mode.has_value());
  EXPECT_EQ(device.fan_mode.value_or(climate::CLIMATE_FAN_ON), climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_VERTICAL);
  EXPECT_FLOAT_EQ(device.current_temperature, 21.5f);
}

TEST(GreeYX1FF, ReceiveSynchronizesLightSwitchWithoutRetransmitting) {
  CapturingTransmitter transmitter;
  GreeClimate device;
  device.set_model(GREE_YX1FF);
  device.set_transmitter(&transmitter);
  TestFeatureSwitch light;
  device.register_feature_switch(GreeFeature::GREE_FEATURE_LIGHT, &light);

  const GreeState light_on = with_checksum({0x09, 0x02, 0x60, 0x50, 0x00, 0x20, 0x00, 0x00});
  ASSERT_TRUE(receive(device, GREE_YX1FF, light_on));
  EXPECT_TRUE(light.state);
  EXPECT_TRUE(device.get_feature_state(GreeFeature::GREE_FEATURE_LIGHT));
  EXPECT_EQ(transmitter.send_count, 0U);

  GreeState light_off = light_on;
  light_off[2] &= ~GREE_MODE_BIT_LIGHT;
  ASSERT_TRUE(receive(device, GREE_YX1FF, with_checksum(light_off)));
  EXPECT_FALSE(light.state);
  EXPECT_FALSE(device.get_feature_state(GreeFeature::GREE_FEATURE_LIGHT));
  EXPECT_EQ(transmitter.send_count, 0U);
}

TEST(GreeYX1FF, ClimateChangePreservesReceivedLightState) {
  CapturingTransmitter transmitter;
  GreeClimate device;
  device.set_model(GREE_YX1FF);
  device.set_transmitter(&transmitter);

  ASSERT_TRUE(receive(device, GREE_YX1FF, with_checksum({0x09, 0x02, 0x40, 0x50, 0x00, 0x20, 0x00, 0x00})));
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_FLOAT_EQ(device.target_temperature, 18.0f);
  EXPECT_FALSE(device.get_feature_state(GreeFeature::GREE_FEATURE_LIGHT));
  EXPECT_EQ(transmitter.send_count, 0U);

  auto call = device.make_call();
  call.set_target_temperature(19);
  call.perform();

  EXPECT_EQ(transmitter.send_count, 1U);
  const GreeState transmitted_state = transmitter.frame(GREE_YX1FF);
  EXPECT_EQ(transmitted_state[1], 3);
  EXPECT_EQ(transmitted_state[2] & GREE_MODE_BIT_LIGHT, 0);
}

TEST(GreeYAC, EncodeSwingAxesInVaneFields) {
  struct SwingCase {
    climate::ClimateSwingMode mode;
    uint8_t expected_vanes;
  };
  const std::array<SwingCase, 4> cases{{
      {climate::CLIMATE_SWING_OFF, 0x00},
      {climate::CLIMATE_SWING_VERTICAL, 0x01},
      {climate::CLIMATE_SWING_HORIZONTAL, 0x10},
      {climate::CLIMATE_SWING_BOTH, 0x11},
  }};
  GreeClimateData data{climate::CLIMATE_MODE_COOL, 23, climate::CLIMATE_FAN_AUTO, climate::CLIMATE_SWING_OFF,
                       climate::CLIMATE_PRESET_NONE};
  for (const auto &test : cases) {
    data.swing_mode = test.mode;
    const GreeState encoded = GreeClimateCodec::encode(GREE_YAC, data);
    EXPECT_EQ(encoded[4], test.expected_vanes);
    EXPECT_EQ(decode_climate_state(GREE_YAC, encoded).swing_mode, test.mode);
  }
}

TEST(GreeYAC, CapturedYAC1FBSwingAndAuxiliaryFrames) {
  struct SwingCase {
    GreeState state;
    climate::ClimateSwingMode expected;
  };
  const std::array<SwingCase, 4> cases{{
      {{0x5C, 0x03, 0x60, 0x50, 0x11, 0x40, 0x00, 0xE0}, climate::CLIMATE_SWING_BOTH},
      {{0x1C, 0x03, 0x60, 0x50, 0x01, 0x40, 0x00, 0xD0}, climate::CLIMATE_SWING_VERTICAL},
      {{0x1C, 0x03, 0x60, 0x50, 0x10, 0x40, 0x00, 0xE0}, climate::CLIMATE_SWING_HORIZONTAL},
      {{0x79, 0x03, 0x60, 0x50, 0x16, 0x40, 0x00, 0x00}, climate::CLIMATE_SWING_HORIZONTAL},
  }};
  for (const auto &test : cases)
    EXPECT_EQ(decode_climate_state(GREE_YAC, with_checksum(test.state)).swing_mode, test.expected);
  const std::array<GreeState, 2> auxiliary{{
      {0x5C, 0x03, 0x60, 0x70, 0x00, 0x00, 0x10, 0xA0},
      {0x1C, 0x03, 0x60, 0x70, 0x00, 0x00, 0x10, 0xA0},
  }};
  for (const auto &state : auxiliary) {
    ASSERT_TRUE(GreeProtocol::valid_checksum(state));
    EXPECT_FALSE(GreeClimateCodec::decode(GREE_YAC, state).has_value());
  }
}

TEST(GreeYAC, AuxiliaryFrameDoesNotOverwriteSwing) {
  const GreeState first{0x5C, 0x03, 0x60, 0x50, 0x11, 0x40, 0x00, 0xE0};
  const GreeState second{0x5C, 0x03, 0x60, 0x70, 0x00, 0x00, 0x10, 0xA0};
  CapturingTransmitter transmitter;
  GreeClimate device;
  device.set_model(GREE_YAC);
  device.set_transmitter(&transmitter);
  ASSERT_TRUE(receive(device, GREE_YAC, first));
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_BOTH);
  EXPECT_FALSE(receive(device, GREE_YAC, second));
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_BOTH);
  EXPECT_EQ(transmitter.send_count, 0U);
}

static void append_yaw1f_wire_frame(RawTimings &raw, const GreeState &bytes) {
  // Built by hand from the captured wire timings, independent of GreeProtocol::encode().
  raw.push_back(9000);
  raw.push_back(-4500);
  for (size_t byte = 0; byte < bytes.size(); byte++) {
    for (uint8_t bit = 0; bit < 8; bit++) {
      raw.push_back(620);
      raw.push_back(bytes[byte] & (1U << bit) ? -1600 : -540);
    }
    if (byte == 3)
      raw.insert(raw.end(), {620, -540, 620, -1600, 620, -540, 620, -19980});
  }
  raw.push_back(620);
}

TEST(GreeYAW1F, CapturedOffCommandAndFixedFollowupMatchWireTimings) {
  const GreeClimateData data{climate::CLIMATE_MODE_OFF, 29, climate::CLIMATE_FAN_AUTO, climate::CLIMATE_SWING_OFF,
                             climate::CLIMATE_PRESET_NONE};
  const GreeState command{0x00, 0x0D, 0x60, 0x50, 0x00, 0x80, 0x00, 0xF0};
  const GreeState auxiliary{0, 0, 0, 0xA0, 0, 0, 0, 0xA0};
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YAW1F, data), command);
  RawTimings expected;
  append_yaw1f_wire_frame(expected, command);
  expected.push_back(-40000);
  append_yaw1f_wire_frame(expected, auxiliary);
  expected.push_back(0);
  const RawTimings encoded = encode_signal(GREE_YAW1F, command);
  EXPECT_EQ(encoded.size(), 280U);
  EXPECT_EQ(encoded, expected);
  const auto decoded = decode_signal(GREE_YAW1F, encoded);
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(decoded.value(), command);
}

TEST(GreeYAW1F, SwingFanAndChecksumMatchCapturedFormat) {
  const GreeClimateData data{climate::CLIMATE_MODE_COOL, 26, climate::CLIMATE_FAN_HIGH, climate::CLIMATE_SWING_BOTH,
                             climate::CLIMATE_PRESET_NONE};
  const GreeState command{0x79, 0x0A, 0x60, 0x50, 0x11, 0x80, 0x00, 0x60};
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YAW1F, data), command);
  EXPECT_TRUE(GreeProtocol::valid_checksum(command));
  const auto decoded = decode_signal(GREE_YAW1F, encode_signal(GREE_YAW1F, command));
  ASSERT_TRUE(decoded.has_value());
  const auto climate_state = decode_climate_state(GREE_YAW1F, *decoded);
  EXPECT_EQ(climate_state.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(climate_state.target_temperature, 26);
  EXPECT_EQ(climate_state.fan_mode, climate::CLIMATE_FAN_HIGH);
  EXPECT_EQ(climate_state.swing_mode, climate::CLIMATE_SWING_BOTH);
}

TEST(GreeYAW1F, SeparateAuxiliaryDoesNotChangeReceivedClimate) {
  const GreeState command{0x79, 0x0A, 0x60, 0x50, 0x11, 0x80, 0x00, 0x60};
  const GreeState auxiliary{0, 0, 0, 0xA0, 0, 0, 0, 0xA0};
  // Receivers with idle < 40 ms supply two separate captures.
  RawTimings first;
  append_yaw1f_wire_frame(first, command);
  first.push_back(0);
  RawTimings second;
  append_yaw1f_wire_frame(second, auxiliary);
  second.push_back(0);
  GreeClimate device;
  device.set_model(GREE_YAW1F);
  EXPECT_TRUE(receive_raw(device, first));
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_BOTH);
  EXPECT_FALSE(receive_raw(device, second));
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_FALSE(GreeClimateCodec::decode(GREE_YAW1F, auxiliary).has_value());
}

TEST(GreeYAW1F, WrongCombinedAuxiliaryIsRejected) {
  const GreeState command{0x79, 0x0A, 0x60, 0x50, 0x11, 0x80, 0x00, 0x60};
  RawTimings raw = encode_signal(GREE_YAW1F, command);
  ASSERT_EQ(raw.size(), 280U);
  // Second frame byte 3 bit 0: change the expected A0 into A1.
  raw[142 + 3 * 16 + 1] = -1600;
  EXPECT_FALSE(decode_signal(GREE_YAW1F, raw).has_value());
}

// Expected bytes are fixed vectors, not calculated with the encoder's checksum or model constants.
static void append_frame(RawTimings &timings, const std::array<uint8_t, 8> &bytes, int32_t header_space,
                         int32_t message_space) {
  timings.push_back(9000);
  timings.push_back(-header_space);
  for (size_t i = 0; i < bytes.size(); i++) {
    for (uint8_t bit = 0; bit < 8; bit++) {
      timings.push_back(620);
      timings.push_back(bytes[i] & (1 << bit) ? -1600 : -540);
    }
    if (i == 3) {
      timings.insert(timings.end(), {620, -540, 620, -1600, 620, -540, 620, -message_space});
    }
  }
  timings.push_back(620);
}

// The message YAW1F sends after every command and YAA1FB8/YAG1FB3 third, after its 40 ms gap. byte2 is the YAG1FB3
// low target temperature.
static void append_fixed_followup(RawTimings &timings, uint8_t byte2 = 0) {
  timings.push_back(-40000);
  append_frame(timings, {0x00, 0x00, byte2, 0xA0, 0x00, 0x00, 0x00, 0xA0}, 4500, 19980);
}

static void append_report(RawTimings &timings, uint8_t report) {
  timings.insert(timings.end(), {6000, -3000});
  for (const uint8_t byte : {report, uint8_t{0xA5}}) {
    for (int bit = 0; bit < 8; bit++) {
      timings.push_back(620);
      timings.push_back(byte & (1 << bit) ? -1600 : -540);
    }
  }
  timings.push_back(620);
}

// Sends through GreeClimate::transmit_state(), the path a real state change takes.
class GreeTransmitTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->climate_.set_transmitter(&this->transmitter_);
    this->climate_.mode = climate::CLIMATE_MODE_OFF;
    this->climate_.target_temperature = 29;
    this->climate_.fan_mode = climate::CLIMATE_FAN_AUTO;
    this->climate_.swing_mode = climate::CLIMATE_SWING_OFF;
  }

  void transmit_(Model model) {
    this->climate_.set_model(model);
    // An empty call changes nothing and sends the current state.
    this->climate_.make_call().perform();
  }

  RawTimings yaw1f_timings_(const std::array<uint8_t, 8> &command) {
    RawTimings timings;
    append_frame(timings, command, 4500, 19980);
    append_fixed_followup(timings);
    timings.push_back(0);
    return timings;
  }

  GreeClimate climate_;
  CapturingTransmitter transmitter_;
};

TEST_F(GreeTransmitTest, Yaw1fMatchesCapturedOffCommandAndFollowup) {
  this->transmit_(GREE_YAW1F);
  // Captured from the flashed device on 26 September: off, 29 degrees, fan auto, swing off.
  EXPECT_EQ(this->transmitter_.last_raw, this->yaw1f_timings_({0x00, 0x0D, 0x60, 0x50, 0x00, 0x80, 0x00, 0xF0}));
  EXPECT_EQ(this->transmitter_.last_carrier_frequency, 38000U);
  EXPECT_EQ(this->transmitter_.send_count, 1U);
}

TEST_F(GreeTransmitTest, Yaw1fUpdatesModeTemperatureFanSwingAndChecksum) {
  this->transmit_(GREE_YAW1F);
  this->climate_.mode = climate::CLIMATE_MODE_COOL;
  this->climate_.target_temperature = 26;
  this->climate_.fan_mode = climate::CLIMATE_FAN_HIGH;
  this->climate_.swing_mode = climate::CLIMATE_SWING_BOTH;
  this->transmit_(GREE_YAW1F);
  EXPECT_EQ(this->transmitter_.last_raw, this->yaw1f_timings_({0x79, 0x0A, 0x60, 0x50, 0x11, 0x80, 0x00, 0x60}));
  EXPECT_EQ(this->transmitter_.send_count, 2U);
}

TEST_F(GreeTransmitTest, ExistingModelsKeepTheirBytesAndSingleMessageFraming) {
  struct ModelVector {
    Model model;
    std::array<uint8_t, 8> bytes;
  };
  const ModelVector vectors[] = {
      {GREE_GENERIC, {0x00, 0x0D, 0x00, 0x00, 0x00, 0x20, 0x00, 0x90}},
      // Byte 2 carries the display light bit, which is on until a switch turns it off.
      {GREE_YAN, {0x00, 0x0D, 0x20, 0x50, 0x00, 0x20, 0x00, 0x90}},
      {GREE_YAA, {0x00, 0x0D, 0x20, 0x50, 0x00, 0x20, 0x20, 0xB0}},
      {GREE_YAC, {0x00, 0x0D, 0x20, 0x50, 0x00, 0x20, 0x20, 0xB0}},
      {GREE_YAC1FB9, {0x00, 0x0D, 0x20, 0x50, 0x00, 0x20, 0x20, 0xB0}},
      {GREE_YX1FF, {0x00, 0x0D, 0x20, 0x50, 0x00, 0x20, 0x00, 0x90}},
      {GREE_YAG, {0x00, 0x0D, 0x60, 0x50, 0x00, 0x40, 0x00, 0xB0}},
  };
  for (const auto &vector : vectors) {
    SCOPED_TRACE(static_cast<int>(vector.model));
    this->transmit_(vector.model);
    RawTimings expected;
    const bool yac1fb9 = vector.model == GREE_YAC1FB9;
    append_frame(expected, vector.bytes, yac1fb9 ? 4500 : 4000, yac1fb9 ? 19980 : 19000);
    expected.push_back(0);
    EXPECT_EQ(this->transmitter_.last_raw, expected);
    EXPECT_EQ(this->transmitter_.last_carrier_frequency, 38000U);
  }
  EXPECT_EQ(this->transmitter_.send_count, 7U);
}

// Frames captured from a YAA1FB8 remote with iFeel on: the command, then the second message.
struct YAA1FB8Capture {
  const char *name;
  GreeClimateData data;
  GreeState command;
  GreeState second;
};

static const YAA1FB8Capture YAA1FB8_CAPTURES[] = {
    {"cool 26, fan 2 of 5, swing",
     {climate::CLIMATE_MODE_COOL, 26, climate::CLIMATE_FAN_LOW, climate::CLIMATE_SWING_VERTICAL,
      climate::CLIMATE_PRESET_NONE, 0x60, false, false, true},
     {0x69, 0x0A, 0x60, 0x50, 0x01, 0xC4, 0x00, 0x90},
     {0x69, 0x0A, 0x60, 0x70, 0x00, 0x00, 0x20, 0xF0}},
    {"auto 25, fan 1 of 5",
     {climate::CLIMATE_MODE_HEAT_COOL, 25, climate::CLIMATE_FAN_QUIET, climate::CLIMATE_SWING_OFF,
      climate::CLIMATE_PRESET_NONE, 0x60, false, false, true},
     {0x18, 0x09, 0x60, 0x50, 0x00, 0xC4, 0x00, 0x70},
     {0x18, 0x09, 0x60, 0x70, 0x00, 0x00, 0x10, 0xC0}},
    {"fan only 25, fan auto",
     {climate::CLIMATE_MODE_FAN_ONLY, 25, climate::CLIMATE_FAN_AUTO, climate::CLIMATE_SWING_OFF,
      climate::CLIMATE_PRESET_NONE, 0x20, false, false, true},
     {0x0B, 0x09, 0x20, 0x50, 0x00, 0xC4, 0x00, 0xA0},
     {0x0B, 0x09, 0x20, 0x70, 0x00, 0x00, 0x00, 0xE0}},
};

TEST(GreeYAA1FB8, EncodeMatchesCapturedFrames) {
  for (const auto &capture : YAA1FB8_CAPTURES) {
    SCOPED_TRACE(capture.name);
    const GreeState command = GreeClimateCodec::encode(GREE_YAA1FB8, capture.data);
    EXPECT_EQ(command, capture.command);
    EXPECT_EQ(GreeClimateCodec::encode_yaa1fb8_second(command, capture.data.fan_mode), capture.second);
  }
}

TEST(GreeYAA1FB8, FanSpeedsThreeToFiveShareTheCommandByte) {
  struct FanVector {
    climate::ClimateFanMode fan;
    uint8_t command_fan;
    uint8_t second_byte6;
  };
  // Captured in cool at 26 with the vane at the top
  static constexpr FanVector VECTORS[] = {
      {climate::CLIMATE_FAN_AUTO, 0x00, 0x00},   {climate::CLIMATE_FAN_QUIET, 0x10, 0x10},
      {climate::CLIMATE_FAN_LOW, 0x20, 0x20},    {climate::CLIMATE_FAN_MEDIUM, 0x30, 0x30},
      {climate::CLIMATE_FAN_MIDDLE, 0x30, 0x40}, {climate::CLIMATE_FAN_HIGH, 0x30, 0x50},
  };
  for (const auto &vector : VECTORS) {
    SCOPED_TRACE(static_cast<int>(vector.fan));
    GreeClimateData data{climate::CLIMATE_MODE_COOL, 26, vector.fan, climate::CLIMATE_SWING_OFF};
    const GreeState command = GreeClimateCodec::encode(GREE_YAA1FB8, data);
    EXPECT_EQ(command[0] & 0x30, vector.command_fan);
    const GreeState second = GreeClimateCodec::encode_yaa1fb8_second(command, vector.fan);
    EXPECT_EQ(second[6], vector.second_byte6);
    EXPECT_EQ(GreeClimateCodec::decode_yaa1fb8_second(second), vector.fan);
  }
}

TEST(GreeYAA1FB8, SecondMessageCopiesTheLowNibbleOfByte3) {
  // Captured with the "outside" function on: 0x51 in the command, 0x71 in the second message
  const GreeState command{0x3C, 0x04, 0x20, 0x51, 0x06, 0xC4, 0x00, 0x70};
  EXPECT_EQ(GreeClimateCodec::encode_yaa1fb8_second(command, climate::CLIMATE_FAN_MEDIUM),
            (GreeState{0x3C, 0x04, 0x20, 0x71, 0x00, 0x00, 0x30, 0xE0}));
}

TEST(GreeYAA1FB8, DecodeSecondMessageRejectsMismatchedFanSpeed) {
  // Byte 0 says speed 2 while byte 6 says speed 4
  EXPECT_FALSE(
      GreeClimateCodec::decode_yaa1fb8_second(with_checksum({0x29, 0x0A, 0x60, 0x70, 0, 0, 0x40, 0})).has_value());
  // Speed 6 does not exist
  EXPECT_FALSE(
      GreeClimateCodec::decode_yaa1fb8_second(with_checksum({0x39, 0x0A, 0x60, 0x70, 0, 0, 0x60, 0})).has_value());
  // A command is not a second message
  EXPECT_FALSE(GreeClimateCodec::decode_yaa1fb8_second(YAA1FB8_CAPTURES[0].command).has_value());
}

TEST(GreeYAA1FB8, IFeelReportMatchesCapture) {
  remote_base::RemoteTransmitData data;
  GreeProtocol::encode_ifeel_report(&data, 19);
  RawTimings expected;
  append_report(expected, 19);
  expected.push_back(0);
  EXPECT_EQ(data.get_data(), expected);
  EXPECT_EQ(data.get_carrier_frequency(), 38000U);
}

class GreeYAA1FB8TransmitTest : public GreeTransmitTest {
 protected:
  RawTimings expected_(const GreeState &command, const GreeState &second, uint8_t report, uint8_t third_byte2 = 0) {
    RawTimings timings;
    append_frame(timings, command, 4500, 19980);
    timings.push_back(-40000);
    append_frame(timings, second, 4500, 19980);
    append_fixed_followup(timings, third_byte2);
    if (report != 0) {
      timings.push_back(-200000);
      append_report(timings, report);
    }
    timings.push_back(0);
    return timings;
  }
};

TEST_F(GreeYAA1FB8TransmitTest, CommandSendsThreeMessagesAndTheIFeelReport) {
  struct Vector {
    const char *name;
    uint16_t ifeel_interval_s;
    climate::ClimateMode mode;
    float room;
    GreeState command;
    GreeState second;
    uint8_t report;
  };
  const Vector vectors[] = {
      {"iFeel", 120, climate::CLIMATE_MODE_COOL, 18.6f, YAA1FB8_CAPTURES[0].command, YAA1FB8_CAPTURES[0].second, 19},
      {"without iFeel the flag and report are left out",
       0,
       climate::CLIMATE_MODE_COOL,
       18.6f,
       {0x69, 0x0A, 0x60, 0x50, 0x01, 0xC0, 0x00, 0x90},
       YAA1FB8_CAPTURES[0].second,
       0},
      {"iFeel without a temperature sends the flag but no report", 120, climate::CLIMATE_MODE_COOL, NAN,
       YAA1FB8_CAPTURES[0].command, YAA1FB8_CAPTURES[0].second, 0},
      {"power off clears iFeel", 120, climate::CLIMATE_MODE_OFF, 18.0f,
       with_checksum({0x60, 0x0A, 0x60, 0x50, 0x01, 0xC0, 0x00, 0x00}),
       with_checksum({0x60, 0x0A, 0x60, 0x70, 0x00, 0x00, 0x20, 0x00}), 0},
  };
  for (const auto &vector : vectors) {
    SCOPED_TRACE(vector.name);
    GreeClimate device;
    CapturingTransmitter transmitter;
    device.set_transmitter(&transmitter);
    device.set_model(GREE_YAA1FB8);
    device.set_ifeel_interval(vector.ifeel_interval_s);
    device.current_temperature = vector.room;
    device.mode = vector.mode;
    device.target_temperature = 26;
    device.fan_mode = climate::CLIMATE_FAN_LOW;
    device.swing_mode = climate::CLIMATE_SWING_VERTICAL;
    device.set_feature_state(GREE_FEATURE_HEALTH, true);
    device.make_call().perform();
    EXPECT_EQ(transmitter.last_raw, this->expected_(vector.command, vector.second, vector.report));
  }
}

TEST(GreeYAA1FB8, IFeelReportTemperature) {
  struct Vector {
    float room;
    climate::ClimateMode mode;
    uint8_t reported;
  };
  static constexpr Vector VECTORS[] = {
      {18.6f, climate::CLIMATE_MODE_HEAT, 19},    {21.5f, climate::CLIMATE_MODE_HEAT, 22},
      {-5.0f, climate::CLIMATE_MODE_HEAT, 1},     {0.4f, climate::CLIMATE_MODE_HEAT, 1},
      {80.0f, climate::CLIMATE_MODE_HEAT, 50},    {-INFINITY, climate::CLIMATE_MODE_HEAT, 1},
      {INFINITY, climate::CLIMATE_MODE_HEAT, 50}, {NAN, climate::CLIMATE_MODE_HEAT, 0},
      {18.6f, climate::CLIMATE_MODE_OFF, 0},
  };
  for (const auto &vector : VECTORS) {
    SCOPED_TRACE(vector.room);
    EXPECT_EQ(GreeClimateCodec::ifeel_report_temperature(vector.mode, vector.room), vector.reported);
  }
}

TEST(GreeYAA1FB8, ReceiveUsesTheSecondMessageForTheFanSpeed) {
  CapturingTransmitter transmitter;
  GreeClimate device;
  device.set_model(GREE_YAA1FB8);
  device.set_transmitter(&transmitter);
  device.mode = climate::CLIMATE_MODE_OFF;

  // Cool 26, fan 4 of 5: the command caps the speed at 3
  EXPECT_TRUE(receive(device, GREE_YAA1FB8, {0x39, 0x0A, 0x60, 0x50, 0x02, 0xC4, 0x00, 0x90}));
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(device.target_temperature, 26);
  EXPECT_EQ(device.fan_mode, climate::CLIMATE_FAN_MEDIUM);
  EXPECT_TRUE(device.get_feature_state(GREE_FEATURE_HEALTH));

  EXPECT_TRUE(receive(device, GREE_YAA1FB8, {0x39, 0x0A, 0x60, 0x70, 0x00, 0x00, 0x40, 0x10}));
  EXPECT_EQ(device.fan_mode, climate::CLIMATE_FAN_MIDDLE);

  // Byte 0 says speed 3 or more while byte 6 says speed 2: dropped
  EXPECT_FALSE(receive(device, GREE_YAA1FB8, with_checksum({0x39, 0x0A, 0x60, 0x70, 0x00, 0x00, 0x20, 0x00})));
  EXPECT_EQ(device.fan_mode, climate::CLIMATE_FAN_MIDDLE);

  // The fixed third message changes nothing
  EXPECT_FALSE(receive(device, GREE_YAA1FB8, {0x00, 0x00, 0x00, 0xA0, 0x00, 0x00, 0x00, 0xA0}));
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(device.fan_mode, climate::CLIMATE_FAN_MIDDLE);
  EXPECT_EQ(transmitter.send_count, 0U);
}

// A receiver idle longer than the 40 ms gaps captures the three messages together
static RawTimings yaa1fb8_capture(const GreeState &command, const GreeState &second, Model model = GREE_YAA1FB8,
                                  uint8_t low_temp_byte = 0) {
  remote_base::RemoteTransmitData data;
  GreeProtocol(model).encode(&data, command, second, 0, low_temp_byte);
  return data.get_data();
}

TEST(GreeYAA1FB8, ReceiveAllThreeMessagesInOneCapture) {
  GreeClimate device;
  device.set_model(GREE_YAA1FB8);
  device.mode = climate::CLIMATE_MODE_OFF;

  // Cool 26, fan 4 of 5
  EXPECT_TRUE(receive_raw(device, yaa1fb8_capture({0x39, 0x0A, 0x60, 0x50, 0x02, 0xC4, 0x00, 0x90},
                                                  {0x39, 0x0A, 0x60, 0x70, 0x00, 0x00, 0x40, 0x10})));
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(device.target_temperature, 26);
  EXPECT_EQ(device.fan_mode, climate::CLIMATE_FAN_MIDDLE);
}

TEST(GreeYAA1FB8, ReceiveRejectsAnInvalidCombinedCapture) {
  const GreeState command{0x39, 0x0A, 0x60, 0x50, 0x02, 0xC4, 0x00, 0x90};
  const GreeState second{0x39, 0x0A, 0x60, 0x70, 0x00, 0x00, 0x40, 0x10};
  struct Vector {
    const char *name;
    RawTimings raw;
  };
  RawTimings bad_third = yaa1fb8_capture(command, second);
  // Clear the third message's last data bit, which turns 0xA0 in byte 7 into 0x20
  bad_third[bad_third.size() - 3] = -540;
  const Vector vectors[] = {
      {"second message of another command",
       yaa1fb8_capture(command, with_checksum({0x39, 0x0B, 0x60, 0x70, 0x00, 0x00, 0x40, 0x00}))},
      {"fan speed of the second message does not match the command",
       yaa1fb8_capture(command, with_checksum({0x39, 0x0A, 0x60, 0x70, 0x00, 0x00, 0x20, 0x00}))},
      {"third message is not the fixed one", bad_third},
  };
  for (const auto &vector : vectors) {
    SCOPED_TRACE(vector.name);
    GreeClimate device;
    device.set_model(GREE_YAA1FB8);
    device.mode = climate::CLIMATE_MODE_OFF;
    EXPECT_FALSE(receive_raw(device, vector.raw));
    EXPECT_EQ(device.mode, climate::CLIMATE_MODE_OFF);
  }
}

TEST(GreeYAA1FB8, SleepPresetSurvivesReceive) {
  for (const auto preset : {climate::CLIMATE_PRESET_SLEEP, climate::CLIMATE_PRESET_NONE}) {
    SCOPED_TRACE(static_cast<int>(preset));
    const GreeClimateData data{
        .mode = climate::CLIMATE_MODE_HEAT,
        .target_temperature = 22,
        .fan_mode = climate::CLIMATE_FAN_LOW,
        .swing_mode = climate::CLIMATE_SWING_OFF,
        .preset = preset,
    };
    const auto decoded = GreeClimateCodec::decode(GREE_YAA1FB8, GreeClimateCodec::encode(GREE_YAA1FB8, data));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->preset, preset);
  }
}

TEST(GreeYAA1FB8, ReceiveCapturedSwingPositions) {
  struct Vector {
    uint8_t byte0;
    uint8_t byte4;
    climate::ClimateSwingMode swing;
  };
  // Cool 26, fan 2 of 5, from the remote's swing button
  static constexpr Vector VECTORS[] = {
      {0x29, 0x00, climate::CLIMATE_SWING_OFF},      {0x29, 0x02, climate::CLIMATE_SWING_OFF},
      {0x29, 0x06, climate::CLIMATE_SWING_OFF},      {0x69, 0x01, climate::CLIMATE_SWING_VERTICAL},
      {0x69, 0x07, climate::CLIMATE_SWING_VERTICAL}, {0x69, 0x0B, climate::CLIMATE_SWING_VERTICAL},
  };
  for (const auto &vector : VECTORS) {
    SCOPED_TRACE(vector.byte4);
    const auto decoded = GreeClimateCodec::decode(
        GREE_YAA1FB8, with_checksum({vector.byte0, 0x0A, 0x60, 0x50, vector.byte4, 0xC4, 0x00, 0x00}));
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->swing_mode, vector.swing);
    EXPECT_EQ(decoded->fan_mode, climate::CLIMATE_FAN_LOW);
  }
}

TEST(GreeYAA1FB8, AdvertisesFiveFanSpeedsAndVerticalSwingOnly) {
  GreeClimate device;
  device.set_model(GREE_YAA1FB8);
  const auto traits = device.get_traits();
  for (const auto fan : {climate::CLIMATE_FAN_AUTO, climate::CLIMATE_FAN_QUIET, climate::CLIMATE_FAN_LOW,
                         climate::CLIMATE_FAN_MEDIUM, climate::CLIMATE_FAN_MIDDLE, climate::CLIMATE_FAN_HIGH}) {
    EXPECT_TRUE(traits.supports_fan_mode(fan)) << static_cast<int>(fan);
  }
  EXPECT_TRUE(traits.supports_swing_mode(climate::CLIMATE_SWING_VERTICAL));
  EXPECT_FALSE(traits.supports_swing_mode(climate::CLIMATE_SWING_HORIZONTAL));
  EXPECT_FALSE(traits.supports_swing_mode(climate::CLIMATE_SWING_BOTH));
}

TEST(GreeYAG1FB3, TraitsAdvertiseLowTempSixFansBothSwingAxesAndEco) {
  GreeClimate device;
  device.set_model(GREE_YAG1FB3);
  const auto traits = device.get_traits();
  EXPECT_FLOAT_EQ(traits.get_visual_min_temperature(), GREE_LOW_TEMP_MIN);
  for (const auto fan : {climate::CLIMATE_FAN_AUTO, climate::CLIMATE_FAN_QUIET, climate::CLIMATE_FAN_LOW,
                         climate::CLIMATE_FAN_MEDIUM, climate::CLIMATE_FAN_MIDDLE, climate::CLIMATE_FAN_HIGH}) {
    EXPECT_TRUE(traits.supports_fan_mode(fan)) << static_cast<int>(fan);
  }
  EXPECT_TRUE(traits.supports_swing_mode(climate::CLIMATE_SWING_VERTICAL));
  EXPECT_TRUE(traits.supports_swing_mode(climate::CLIMATE_SWING_HORIZONTAL));
  EXPECT_TRUE(traits.supports_swing_mode(climate::CLIMATE_SWING_BOTH));
  EXPECT_TRUE(traits.supports_preset(climate::CLIMATE_PRESET_NONE));
  EXPECT_TRUE(traits.supports_preset(climate::CLIMATE_PRESET_ECO));
}

TEST(GreeYAG1FB3, EncodeFanSpeedsDryClampSwingAndEco) {
  struct FanVector {
    climate::ClimateFanMode fan;
    uint8_t command_fan;
    uint8_t second_byte6;
  };
  static constexpr FanVector VECTORS[] = {
      {climate::CLIMATE_FAN_AUTO, 0x00, 0x00},   {climate::CLIMATE_FAN_QUIET, 0x10, 0x10},
      {climate::CLIMATE_FAN_LOW, 0x20, 0x20},    {climate::CLIMATE_FAN_MEDIUM, 0x30, 0x30},
      {climate::CLIMATE_FAN_MIDDLE, 0x30, 0x40}, {climate::CLIMATE_FAN_HIGH, 0x30, 0x50},
  };
  for (const auto &vector : VECTORS) {
    const GreeClimateData data{
        .mode = climate::CLIMATE_MODE_COOL,
        .target_temperature = 22,
        .fan_mode = vector.fan,
        .swing_mode = climate::CLIMATE_SWING_BOTH,
        .preset = climate::CLIMATE_PRESET_ECO,
        .feature_bits = GREE_MODE_BIT_LIGHT,
    };
    const GreeState command = GreeClimateCodec::encode(GREE_YAG1FB3, data);
    EXPECT_EQ(command[0], vector.command_fan | GREE_MODE_ON | GREE_MODE_COOL | 0x40);
    EXPECT_EQ(command[4], 0x11);
    EXPECT_EQ(command[5], 0xC0);
    EXPECT_EQ(command[7] & GREE_ECO_BIT, GREE_ECO_BIT);
    const GreeState second = GreeClimateCodec::encode_yaa1fb8_second(command, vector.fan);
    EXPECT_EQ(second[6], vector.second_byte6);
  }

  // ECO bit is only set in COOL mode
  const GreeClimateData heat_eco{
      .mode = climate::CLIMATE_MODE_HEAT,
      .target_temperature = 22,
      .fan_mode = climate::CLIMATE_FAN_HIGH,
      .swing_mode = climate::CLIMATE_SWING_OFF,
      .preset = climate::CLIMATE_PRESET_ECO,
      .feature_bits = GREE_MODE_BIT_LIGHT,
  };
  EXPECT_EQ(GreeClimateCodec::encode(GREE_YAG1FB3, heat_eco)[7] & GREE_ECO_BIT, 0);

  // DRY mode forces fan step 1 in both bursts
  GreeClimate device;
  CapturingTransmitter transmitter;
  device.set_transmitter(&transmitter);
  device.set_model(GREE_YAG1FB3);
  device.mode = climate::CLIMATE_MODE_DRY;
  device.target_temperature = 24;
  device.fan_mode = climate::CLIMATE_FAN_HIGH;
  device.swing_mode = climate::CLIMATE_SWING_OFF;
  device.make_call().perform();
  const GreeState expected_cmd = with_checksum({0x1A, 0x08, 0x20, 0x50, 0x00, 0xC0, 0x00, 0x00});
  const GreeState expected_second = with_checksum({0x1A, 0x08, 0x20, 0x70, 0x00, 0x00, 0x10, 0x00});
  EXPECT_EQ(transmitter.last_raw, yaa1fb8_capture(expected_cmd, expected_second, GREE_YAG1FB3));
  // The user's fan speed stays published, so it comes back when leaving DRY
  EXPECT_EQ(device.fan_mode, climate::CLIMATE_FAN_HIGH);
}

TEST_F(GreeYAA1FB8TransmitTest, Yag1fb3SendsLowTargetsRoundedAndClampedInTheThirdMessage) {
  struct LowTempCase {
    float target;
    uint8_t expected_third_byte2;
  };
  static constexpr LowTempCase CASES[] = {
      {5.0f, 0x10},   // clamped to 8 C
      {8.0f, 0x10},   // 8 C
      {14.6f, 0x80},  // rounded to 15 C
      {15.4f, 0x80},  // rounded to 15 C
      {16.0f, 0x00},  // standard range
  };
  this->climate_.set_ifeel_interval(120);
  this->climate_.current_temperature = 19.6f;
  this->climate_.mode = climate::CLIMATE_MODE_HEAT;
  this->climate_.fan_mode = climate::CLIMATE_FAN_MIDDLE;
  this->climate_.swing_mode = climate::CLIMATE_SWING_HORIZONTAL;
  // Below 16 C the command carries 16 C; only the third message changes
  const GreeState cmd = with_checksum({0x7C, 0x00, 0x20, 0x50, 0x10, 0xC4, 0x00, 0x00});
  const GreeState second = with_checksum({0x7C, 0x00, 0x20, 0x70, 0x00, 0x00, 0x40, 0x00});
  for (const auto &test : CASES) {
    SCOPED_TRACE(test.target);
    this->climate_.target_temperature = test.target;
    this->transmit_(GREE_YAG1FB3);
    EXPECT_EQ(this->transmitter_.last_raw, this->expected_(cmd, second, 20, test.expected_third_byte2));
  }
}

TEST(GreeYAG1FB3, ReceiveSplitAndCombinedCaptures) {
  // Split capture: Burst 1 (COOL, 16 C, ECO, both swing), Burst 2 (HIGH), Burst 3 (8 C)
  GreeClimate device;
  device.set_model(GREE_YAG1FB3);
  GreeState cmd = with_checksum({0x79, 0x00, 0x20, 0x50, 0x11, 0xC0, 0x00, 0x00});
  cmd[7] |= GREE_ECO_BIT;
  const GreeState second = with_checksum({0x79, 0x00, 0x20, 0x70, 0x00, 0x00, 0x50, 0x00});
  const GreeState third{0x00, 0x00, 0x10, 0xA0, 0x00, 0x00, 0x00, 0xA0};
  ASSERT_TRUE(receive(device, GREE_YAG1FB3, cmd));
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_ECO);
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_BOTH);
  ASSERT_TRUE(receive(device, GREE_YAG1FB3, second));
  EXPECT_EQ(device.fan_mode, climate::CLIMATE_FAN_HIGH);
  ASSERT_TRUE(receive(device, GREE_YAG1FB3, third));
  EXPECT_FLOAT_EQ(device.target_temperature, 8.0f);

  // Switching to HEAT clears ECO preset; normal fixed third frame is ignored
  const GreeState heat_cmd = with_checksum({0x3C, 0x06, 0x20, 0x50, 0x00, 0xC0, 0x00, 0x00});
  const GreeState heat_second = with_checksum({0x3C, 0x06, 0x20, 0x70, 0x00, 0x00, 0x40, 0x00});
  ASSERT_TRUE(receive_raw(device, yaa1fb8_capture(heat_cmd, heat_second, GREE_YAG1FB3, 0x60)));  // 13 C
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_NONE);
  EXPECT_EQ(device.fan_mode, climate::CLIMATE_FAN_MIDDLE);
  EXPECT_FLOAT_EQ(device.target_temperature, 13.0f);
  EXPECT_FALSE(receive(device, GREE_YAG1FB3, {0x00, 0x00, 0x00, 0xA0, 0x00, 0x00, 0x00, 0xA0}));

  // Invalid low-temp nibble (> 8) rejected without overwriting existing state
  EXPECT_FALSE(GreeClimateCodec::decode_fixed_followup({0x00, 0x00, 0x90, 0xA0, 0x00, 0x00, 0x00, 0xA0}).has_value());
  EXPECT_FALSE(receive(device, GREE_YAG1FB3, {0x00, 0x00, 0x90, 0xA0, 0x00, 0x00, 0x00, 0xA0}));
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_FLOAT_EQ(device.target_temperature, 13.0f);
}

// On a shared receiver with a short idle, the YAG1FB3 third message for an 8 C target arrives on its own
class GreeLowTargetThirdMessageTest : public ::testing::TestWithParam<Model> {};

TEST_P(GreeLowTargetThirdMessageTest, LeavesTheClimateUnchanged) {
  GreeClimate device;
  device.set_model(GetParam());
  device.mode = climate::CLIMATE_MODE_COOL;
  device.target_temperature = 26;
  EXPECT_FALSE(receive(device, GetParam(), {0x00, 0x00, 0x10, 0xA0, 0x00, 0x00, 0x00, 0xA0}));
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_FLOAT_EQ(device.target_temperature, 26.0f);
}

INSTANTIATE_TEST_SUITE_P(GreeFixedMessageModels, GreeLowTargetThirdMessageTest,
                         ::testing::Values(GREE_YAA1FB8, GREE_YAW1F));

TEST(GreeYAG1FB3, FahrenheitKeepsLowTempEncodingBelowSixteen) {
  CapturingTransmitter transmitter;
  GreeClimate device;
  device.set_transmitter(&transmitter);
  device.set_model(GREE_YAG1FB3);
  device.set_use_fahrenheit(true);
  device.mode = climate::CLIMATE_MODE_HEAT;
  device.fan_mode = climate::CLIMATE_FAN_AUTO;
  device.swing_mode = climate::CLIMATE_SWING_OFF;

  // Standard range (>= 16 C): Fahrenheit bit is set in byte 3
  device.target_temperature = 22.0f;
  device.make_call().perform();
  const GreeState std_frame = transmitter.frame(GREE_YAG1FB3);
  EXPECT_NE(std_frame[3] & GREE_FAHRENHEIT_BIT, 0);

  // Low temp range (10 C): Burst 3 carries 0x30 without Fahrenheit clamping to 16 C
  device.target_temperature = 10.0f;
  device.make_call().perform();
  const GreeState expected_cmd = with_checksum({0x0C, 0x00, 0x20, 0x50, 0x00, 0xC0, 0x00, 0x00});
  const GreeState expected_second = with_checksum({0x0C, 0x00, 0x20, 0x70, 0x00, 0x00, 0x00, 0x00});
  EXPECT_EQ(transmitter.last_raw, yaa1fb8_capture(expected_cmd, expected_second, GREE_YAG1FB3, 0x30));
}

TEST(GreeYAG1FB3, EcoPresetClearedOutsideCoolAndRememberedOnReturn) {
  CapturingTransmitter transmitter;
  GreeClimate device;
  device.set_transmitter(&transmitter);
  device.set_model(GREE_YAG1FB3);
  device.mode = climate::CLIMATE_MODE_COOL;
  device.target_temperature = 22.0f;
  device.fan_mode = climate::CLIMATE_FAN_AUTO;
  device.swing_mode = climate::CLIMATE_SWING_OFF;

  // Enable ECO in COOL
  device.make_call().set_preset(climate::CLIMATE_PRESET_ECO).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_ECO);

  // Switch to HEAT: ECO is cleared in state and remembered
  device.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_NONE);

  // Switch back to COOL: ECO is restored
  device.make_call().set_mode(climate::CLIMATE_MODE_COOL).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_ECO);

  // Explicitly clearing ECO in COOL forgets it
  device.make_call().set_preset(climate::CLIMATE_PRESET_NONE).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_NONE);

  device.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  device.make_call().set_mode(climate::CLIMATE_MODE_COOL).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_NONE);

  // RX COOL + NONE clears remembered ECO too
  GreeClimate rx_device;
  rx_device.set_model(GREE_YAG1FB3);
  GreeState eco_cmd = with_checksum({0x09, 0x06, 0x20, 0x50, 0x00, 0xC0, 0x00, 0x00});
  eco_cmd[7] |= GREE_ECO_BIT;
  ASSERT_TRUE(receive(rx_device, GREE_YAG1FB3, eco_cmd));
  EXPECT_EQ(rx_device.preset, climate::CLIMATE_PRESET_ECO);
  ASSERT_TRUE(receive(rx_device, GREE_YAG1FB3, with_checksum({0x09, 0x06, 0x20, 0x50, 0x00, 0xC0, 0x00, 0x00})));
  EXPECT_EQ(rx_device.preset, climate::CLIMATE_PRESET_NONE);
  rx_device.set_transmitter(&transmitter);
  rx_device.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  rx_device.make_call().set_mode(climate::CLIMATE_MODE_COOL).perform();
  EXPECT_EQ(rx_device.preset, climate::CLIMATE_PRESET_NONE);

  // Explicit ECO in a combined mode+preset call switching out of COOL normalizes to NONE and remembers ECO
  device.make_call().set_mode(climate::CLIMATE_MODE_COOL).set_preset(climate::CLIMATE_PRESET_ECO).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_ECO);
  device.make_call().set_mode(climate::CLIMATE_MODE_HEAT).set_preset(climate::CLIMATE_PRESET_ECO).perform();
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_NONE);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[7] & GREE_ECO_BIT, 0);
  device.make_call().set_mode(climate::CLIMATE_MODE_COOL).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_ECO);

  // Explicit ECO while already outside COOL publishes NONE and omits the ECO bit, but is remembered
  device.make_call().set_mode(climate::CLIMATE_MODE_HEAT).set_preset(climate::CLIMATE_PRESET_NONE).perform();
  device.make_call().set_preset(climate::CLIMATE_PRESET_ECO).perform();
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_NONE);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[7] & GREE_ECO_BIT, 0);
  // ... and applied on the next switch to COOL
  device.make_call().set_mode(climate::CLIMATE_MODE_COOL).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_ECO);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[7] & GREE_ECO_BIT, GREE_ECO_BIT);

  // Explicit NONE while outside COOL clears remembered ECO so returning to COOL stays NONE
  device.make_call().set_mode(climate::CLIMATE_MODE_COOL).set_preset(climate::CLIMATE_PRESET_ECO).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_ECO);
  device.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_NONE);
  device.make_call().set_preset(climate::CLIMATE_PRESET_NONE).perform();
  device.make_call().set_mode(climate::CLIMATE_MODE_COOL).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_NONE);
}

TEST(GreeYAG1FB3, RestoredEcoIsKeptInCoolAndRememberedOutsideIt) {
  if (global_preferences != nullptr)
    global_preferences->reset();
  CapturingTransmitter transmitter;
  GreeClimate saved;
  saved.set_transmitter(&transmitter);
  saved.set_model(GREE_YAG1FB3);
  static_cast<Component &>(saved).setup();
  saved.make_call().set_mode(climate::CLIMATE_MODE_COOL).set_preset(climate::CLIMATE_PRESET_ECO).perform();

  // A device booting with the saved COOL + ECO state keeps ECO as the user's choice for COOL
  GreeClimate device;
  device.set_transmitter(&transmitter);
  device.set_model(GREE_YAG1FB3);
  static_cast<Component &>(device).setup();
  ASSERT_EQ(device.preset, climate::CLIMATE_PRESET_ECO);
  // A HEAT state received from the remote keeps the choice for COOL
  ASSERT_TRUE(receive(device, GREE_YAG1FB3, with_checksum({0x0C, 0x06, 0x20, 0x50, 0x00, 0xC0, 0x00, 0x00})));
  ASSERT_EQ(device.mode, climate::CLIMATE_MODE_HEAT);
  device.make_call().set_mode(climate::CLIMATE_MODE_COOL).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_ECO);
  device.make_call().set_target_temperature(23.0f).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_ECO);
  device.make_call().set_mode(climate::CLIMATE_MODE_HEAT).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_NONE);
  device.make_call().set_mode(climate::CLIMATE_MODE_COOL).perform();
  EXPECT_EQ(device.preset, climate::CLIMATE_PRESET_ECO);
}

// YAA1FB8 builds without YAG1FB3 accept any low target step in the third message; a YAG1FB3 climate in the same
// build must not change that.
TEST(GreeYAA1FB8, CombinedCaptureAcceptsAnyThirdMessageStepInEveryBuild) {
  GreeClimate device;
  device.set_model(GREE_YAA1FB8);
  device.mode = climate::CLIMATE_MODE_OFF;
  EXPECT_TRUE(
      receive_raw(device, yaa1fb8_capture({0x39, 0x0A, 0x60, 0x50, 0x02, 0xC4, 0x00, 0x90},
                                          {0x39, 0x0A, 0x60, 0x70, 0x00, 0x00, 0x40, 0x10}, GREE_YAA1FB8, 0x90)));
  EXPECT_EQ(device.mode, climate::CLIMATE_MODE_COOL);
  EXPECT_EQ(device.target_temperature, 26);
}

// DRY frames carry fan step 1; the fan speed chosen before is kept, as transmit_state() keeps it
TEST(GreeYAG1FB3, ReceivedDryKeepsTheChosenFanSpeed) {
  const GreeClimateData dry{
      .mode = climate::CLIMATE_MODE_DRY, .target_temperature = 24, .fan_mode = climate::CLIMATE_FAN_QUIET};
  const GreeState cmd = GreeClimateCodec::encode(GREE_YAG1FB3, dry);
  const GreeState second = GreeClimateCodec::encode_yaa1fb8_second(cmd, climate::CLIMATE_FAN_QUIET);

  GreeClimate split;
  split.set_model(GREE_YAG1FB3);
  split.mode = climate::CLIMATE_MODE_COOL;
  split.fan_mode = climate::CLIMATE_FAN_HIGH;
  ASSERT_TRUE(receive(split, GREE_YAG1FB3, cmd));
  ASSERT_TRUE(receive(split, GREE_YAG1FB3, second));
  EXPECT_EQ(split.mode, climate::CLIMATE_MODE_DRY);
  EXPECT_EQ(split.fan_mode, climate::CLIMATE_FAN_HIGH);

  GreeClimate combined;
  combined.set_model(GREE_YAG1FB3);
  combined.mode = climate::CLIMATE_MODE_COOL;
  combined.fan_mode = climate::CLIMATE_FAN_HIGH;
  ASSERT_TRUE(receive_raw(combined, yaa1fb8_capture(cmd, second, GREE_YAG1FB3)));
  EXPECT_EQ(combined.mode, climate::CLIMATE_MODE_DRY);
  EXPECT_EQ(combined.fan_mode, climate::CLIMATE_FAN_HIGH);

  // A power-off frame that keeps the DRY mode bits keeps the fan speed too
  GreeState off_cmd = cmd;
  off_cmd[0] &= ~GREE_MODE_ON;
  off_cmd = with_checksum(off_cmd);
  ASSERT_TRUE(receive(split, GREE_YAG1FB3, off_cmd));
  ASSERT_TRUE(
      receive(split, GREE_YAG1FB3, GreeClimateCodec::encode_yaa1fb8_second(off_cmd, climate::CLIMATE_FAN_QUIET)));
  EXPECT_EQ(split.mode, climate::CLIMATE_MODE_OFF);
  EXPECT_EQ(split.fan_mode, climate::CLIMATE_FAN_HIGH);
}

class TestSelect final : public select::Select {
 public:
  explicit TestSelect(std::initializer_list<const char *> options) { this->traits.set_options(options); }

 protected:
  void control(size_t /*index*/) override {}
};

TEST(GreeSelect, FixedPositionsSwingSyncAndReceive) {
  TestSelect v_select{"Off",         "Swing", "Up",       "Middle Up",    "Middle",
                      "Middle Down", "Down",  "Swing Up", "Swing Middle", "Swing Down"};
  TestSelect h_select{"Off",          "Swing", "Left",           "Middle Left",  "Middle",
                      "Middle Right", "Right", "Left and Right", "Swing Outward"};
  CapturingTransmitter transmitter;
  GreeClimate device;
  device.set_transmitter(&transmitter);
  device.set_model(GREE_YAG1FB3);
  device.set_vertical_swing_select(&v_select);
  device.set_horizontal_swing_select(&h_select);
  device.mode = climate::CLIMATE_MODE_COOL;
  device.target_temperature = 22.0f;
  device.fan_mode = climate::CLIMATE_FAN_AUTO;
  // Before setup() completes (e.g. from on_boot), setting a swing select updates state without transmitting
  device.set_vertical_swing(2);
  EXPECT_EQ(v_select.active_index(), 2U);
  EXPECT_EQ(transmitter.send_count, 0U);
  device.set_vertical_swing(0);
  EXPECT_EQ(transmitter.send_count, 0U);
  device.call();
  ASSERT_TRUE(device.is_ready());
  EXPECT_EQ(v_select.active_index(), 0U);
  EXPECT_EQ(h_select.active_index(), 0U);

  // Receive fixed positions (Up = 2, Right = 6) before any transmit
  const GreeState fixed_frame = with_checksum({0x09, 0x06, 0x20, 0x50, 0x62, 0xC0, 0x00, 0x00});
  ASSERT_TRUE(receive(device, GREE_YAG1FB3, fixed_frame));
  EXPECT_EQ(v_select.active_index(), 2U);
  EXPECT_EQ(h_select.active_index(), 6U);
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_OFF);

  // Receive partial vertical swing modes (0x07, 0x09, 0x0B) -> preserved as distinct select options
  struct VerticalSwingRxCase {
    uint8_t nibble;
    size_t expected_index;
  };
  static constexpr VerticalSwingRxCase V_SWING_RX_CASES[] = {
      {GREE_VDIR_SWING_DOWN, 9U},
      {GREE_VDIR_SWING_MIDDLE, 8U},
      {GREE_VDIR_SWING_UP, 7U},
  };
  for (const auto &test : V_SWING_RX_CASES) {
    const GreeState partial_swing = with_checksum({0x49, 0x06, 0x20, 0x50, test.nibble, 0xC0, 0x00, 0x00});
    ASSERT_TRUE(receive(device, GREE_YAG1FB3, partial_swing));
    EXPECT_EQ(v_select.active_index(), test.expected_index);
    EXPECT_EQ(h_select.active_index(), 0U);
    EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_VERTICAL);
  }

  // Receive horizontal Left and Right (0x0C, fixed dual-vane) and Swing Outward (0x0D, swinging)
  const GreeState h_left_right = with_checksum({0x09, 0x06, 0x20, 0x50, 0xC0, 0xC0, 0x00, 0x00});
  ASSERT_TRUE(receive(device, GREE_YAG1FB3, h_left_right));
  EXPECT_EQ(h_select.active_index(), 7U);
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_OFF);

  const GreeState h_swing_outward = with_checksum({0x49, 0x06, 0x20, 0x50, 0xD0, 0xC0, 0x00, 0x00});
  ASSERT_TRUE(receive(device, GREE_YAG1FB3, h_swing_outward));
  EXPECT_EQ(h_select.active_index(), 8U);
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_HORIZONTAL);

  // Clear horizontal swing before testing fixed vertical/horizontal combinations
  device.set_horizontal_swing(0);
  EXPECT_EQ(h_select.active_index(), 0U);
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_OFF);

  // Select fixed vertical (Down = 6) and horizontal (Left = 2)
  device.set_vertical_swing(6);
  EXPECT_EQ(v_select.active_index(), 6U);
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_OFF);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[4], 0x06);

  device.set_horizontal_swing(2);
  EXPECT_EQ(h_select.active_index(), 2U);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[4], 0x26);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[0] & 0x40, 0);

  // Select horizontal Swing (1) -> keeps fixed vertical angle (6), sets swing_mode = HORIZONTAL
  device.set_horizontal_swing(1);
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_HORIZONTAL);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[4], 0x16);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[0] & 0x40, 0x40);

  // Turning swing OFF from ClimateCall clears horizontal Swing (1 -> 0) while preserving vertical fixed angle (6)
  device.make_call().set_swing_mode(climate::CLIMATE_SWING_OFF).perform();
  EXPECT_EQ(h_select.active_index(), 0U);
  EXPECT_EQ(v_select.active_index(), 6U);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[4], 0x06);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[0] & 0x40, 0);

  // Select narrow vertical swing modes (7 -> 0x0B, 8 -> 0x09, 9 -> 0x07)
  static constexpr VerticalSwingRxCase V_SWING_TX_CASES[] = {
      {GREE_VDIR_SWING_UP, 7U},
      {GREE_VDIR_SWING_MIDDLE, 8U},
      {GREE_VDIR_SWING_DOWN, 9U},
  };
  for (const auto &test : V_SWING_TX_CASES) {
    device.set_vertical_swing(test.expected_index);
    EXPECT_EQ(v_select.active_index(), test.expected_index);
    EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_VERTICAL);
    EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[4], test.nibble);
    EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[0] & 0x40, 0x40);
  }

  // Turning swing_mode to BOTH while vertical is Swing Up preserves 0x0B and sets horizontal to Swing (0x1B)
  device.set_vertical_swing(7);
  device.make_call().set_swing_mode(climate::CLIMATE_SWING_BOTH).perform();
  EXPECT_EQ(v_select.active_index(), 7U);
  EXPECT_EQ(h_select.active_index(), 1U);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[4], 0x1B);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[0] & 0x40, 0x40);

  // Horizontal Left and Right (7 -> 0x0C) is fixed: auto bit clear, preserved when turning swing OFF
  device.set_horizontal_swing(7);
  EXPECT_EQ(h_select.active_index(), 7U);
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_VERTICAL);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[4], 0xCB);
  device.make_call().set_swing_mode(climate::CLIMATE_SWING_OFF).perform();
  EXPECT_EQ(v_select.active_index(), 0U);
  EXPECT_EQ(h_select.active_index(), 7U);
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_OFF);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[4], 0xC0);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[0] & 0x40, 0);

  // Horizontal Swing Outward (8 -> 0x0D) sets auto bit and is cleared when turning swing OFF
  device.set_horizontal_swing(8);
  EXPECT_EQ(h_select.active_index(), 8U);
  EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_HORIZONTAL);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[4], 0xD0);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[0] & 0x40, 0x40);
  device.make_call().set_swing_mode(climate::CLIMATE_SWING_OFF).perform();
  EXPECT_EQ(h_select.active_index(), 0U);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[4], 0x00);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[0] & 0x40, 0);

  // Round-trip on other models (YAW1F and YAA1FB8)
  const GreeClimateData yaw1f_data{
      .mode = climate::CLIMATE_MODE_COOL,
      .target_temperature = 22,
      .fan_mode = climate::CLIMATE_FAN_AUTO,
      .swing_mode = climate::CLIMATE_SWING_BOTH,
      .preset = climate::CLIMATE_PRESET_NONE,
      .vertical_swing = GREE_VDIR_SWING_UP,
      .horizontal_swing = GREE_HDIR_SWING_OUTWARD,
  };
  const GreeState yaw1f_encoded = GreeClimateCodec::encode(GREE_YAW1F, yaw1f_data);
  EXPECT_EQ(yaw1f_encoded[4], 0xDB);
  EXPECT_EQ(yaw1f_encoded[0] & 0x40, 0x40);
  const auto yaw1f_decoded = decode_climate_state(GREE_YAW1F, yaw1f_encoded);
  EXPECT_EQ(yaw1f_decoded.swing_mode, climate::CLIMATE_SWING_BOTH);
  EXPECT_EQ(yaw1f_decoded.vertical_swing, GREE_VDIR_SWING_UP);
  EXPECT_EQ(yaw1f_decoded.horizontal_swing, GREE_HDIR_SWING_OUTWARD);

  const GreeClimateData yaw1f_lr{
      .mode = climate::CLIMATE_MODE_COOL,
      .target_temperature = 22,
      .fan_mode = climate::CLIMATE_FAN_AUTO,
      .swing_mode = climate::CLIMATE_SWING_OFF,
      .preset = climate::CLIMATE_PRESET_NONE,
      .vertical_swing = GREE_VDIR_MANUAL,
      .horizontal_swing = GREE_HDIR_LEFT_RIGHT,
  };
  const GreeState yaw1f_lr_encoded = GreeClimateCodec::encode(GREE_YAW1F, yaw1f_lr);
  EXPECT_EQ(yaw1f_lr_encoded[4], 0xC0);
  EXPECT_EQ(yaw1f_lr_encoded[0] & 0x40, 0);
  const auto yaw1f_lr_decoded = decode_climate_state(GREE_YAW1F, yaw1f_lr_encoded);
  EXPECT_EQ(yaw1f_lr_decoded.swing_mode, climate::CLIMATE_SWING_OFF);
  EXPECT_EQ(yaw1f_lr_decoded.horizontal_swing, GREE_HDIR_LEFT_RIGHT);

  const GreeClimateData yaa1fb8_data{
      .mode = climate::CLIMATE_MODE_COOL,
      .target_temperature = 22,
      .fan_mode = climate::CLIMATE_FAN_AUTO,
      .swing_mode = climate::CLIMATE_SWING_VERTICAL,
      .preset = climate::CLIMATE_PRESET_NONE,
      .vertical_swing = GREE_VDIR_SWING_UP,
  };
  const GreeState yaa1fb8_encoded = GreeClimateCodec::encode(GREE_YAA1FB8, yaa1fb8_data);
  EXPECT_EQ(yaa1fb8_encoded[4], GREE_VDIR_SWING_UP);
  EXPECT_EQ(yaa1fb8_encoded[0] & 0x40, 0x40);
  const auto yaa1fb8_decoded = decode_climate_state(GREE_YAA1FB8, yaa1fb8_encoded);
  EXPECT_EQ(yaa1fb8_decoded.swing_mode, climate::CLIMATE_SWING_VERTICAL);
  EXPECT_EQ(yaa1fb8_decoded.vertical_swing, GREE_VDIR_SWING_UP);

  // Restored swing_mode in setup() seeds the vane nibbles and publishes Swing on both selects
  if (global_preferences != nullptr)
    global_preferences->reset();
  CapturingTransmitter restored_tx;
  GreeClimate saved_device;
  saved_device.set_transmitter(&restored_tx);
  saved_device.set_model(GREE_YAG1FB3);
  saved_device.setup();
  saved_device.make_call()
      .set_mode(climate::CLIMATE_MODE_COOL)
      .set_target_temperature(22.0f)
      .set_swing_mode(climate::CLIMATE_SWING_BOTH)
      .perform();

  TestSelect restored_v_select{"Off",         "Swing", "Up",       "Middle Up",    "Middle",
                               "Middle Down", "Down",  "Swing Up", "Swing Middle", "Swing Down"};
  TestSelect restored_h_select{"Off",          "Swing", "Left",           "Middle Left",  "Middle",
                               "Middle Right", "Right", "Left and Right", "Swing Outward"};
  GreeClimate restored_device;
  restored_device.set_transmitter(&restored_tx);
  restored_device.set_model(GREE_YAG1FB3);
  restored_device.set_vertical_swing_select(&restored_v_select);
  restored_device.set_horizontal_swing_select(&restored_h_select);
  restored_device.call();
  ASSERT_TRUE(restored_device.is_ready());
  EXPECT_EQ(restored_device.swing_mode, climate::CLIMATE_SWING_BOTH);
  EXPECT_EQ(restored_v_select.active_index(), 1U);
  EXPECT_EQ(restored_h_select.active_index(), 1U);

  // Changing horizontal to a fixed angle preserves vertical Swing seeded from restore
  restored_device.set_horizontal_swing(2);
  EXPECT_EQ(restored_device.swing_mode, climate::CLIMATE_SWING_VERTICAL);
  EXPECT_EQ(restored_v_select.active_index(), 1U);
  EXPECT_EQ(restored_h_select.active_index(), 2U);
  EXPECT_EQ(restored_tx.frame(GREE_YAG1FB3)[4], 0x21);
  if (global_preferences != nullptr)
    global_preferences->reset();
}

TEST(GreeSelect, DoesNotRepublishUnchangedAndAllowsCrossSelectAutomation) {
  TestSelect v_select{"Off",         "Swing", "Up",       "Middle Up",    "Middle",
                      "Middle Down", "Down",  "Swing Up", "Swing Middle", "Swing Down"};
  TestSelect h_select{"Off",          "Swing", "Left",           "Middle Left",  "Middle",
                      "Middle Right", "Right", "Left and Right", "Swing Outward"};
  CapturingTransmitter transmitter;
  GreeClimate device;
  device.set_transmitter(&transmitter);
  device.set_model(GREE_YAG1FB3);
  device.set_vertical_swing_select(&v_select);
  device.set_horizontal_swing_select(&h_select);
  device.mode = climate::CLIMATE_MODE_COOL;
  device.target_temperature = 22.0f;
  device.fan_mode = climate::CLIMATE_FAN_AUTO;

  size_t v_calls = 0;
  size_t h_calls = 0;
  v_select.add_on_state_callback([&v_calls](size_t) { v_calls++; });
  h_select.add_on_state_callback([&h_calls](size_t) { h_calls++; });

  // Initial setup publishes both selects once (from unset to index 0)
  device.call();
  ASSERT_TRUE(device.is_ready());
  EXPECT_EQ(v_calls, 1U);
  EXPECT_EQ(h_calls, 1U);

  // Changing vertical publishes only vertical
  device.set_vertical_swing(2);
  EXPECT_EQ(v_calls, 2U);
  EXPECT_EQ(h_calls, 1U);

  // Re-selecting the same vertical index publishes neither
  device.set_vertical_swing(2);
  EXPECT_EQ(v_calls, 2U);
  EXPECT_EQ(h_calls, 1U);

  // Cross-select automation (vertical on_value -> set_horizontal_swing) does not recurse
  v_select.add_on_state_callback([&device](size_t index) {
    if (index == 6U)
      device.set_horizontal_swing(2);
  });
  device.set_vertical_swing(6);
  EXPECT_EQ(v_calls, 3U);
  EXPECT_EQ(h_calls, 2U);
  EXPECT_EQ(v_select.active_index(), 6U);
  EXPECT_EQ(h_select.active_index(), 2U);
  EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[4], 0x26);
}

TEST(GreeSelect, ReconcilesPreSetupSelectionsWithRestoredSwingMode) {
  auto save_swing_mode = [](climate::ClimateSwingMode swing_mode) {
    if (global_preferences != nullptr)
      global_preferences->reset();
    CapturingTransmitter tx;
    GreeClimate saved;
    saved.set_transmitter(&tx);
    saved.set_model(GREE_YAG1FB3);
    saved.call();
    saved.make_call()
        .set_mode(climate::CLIMATE_MODE_COOL)
        .set_target_temperature(22.0f)
        .set_swing_mode(swing_mode)
        .perform();
  };

  auto check_pre_setup = [](climate::ClimateSwingMode restored_mode, size_t pre_v_index, size_t expected_v_index,
                            uint8_t expected_byte4, uint8_t expected_auto_bit) {
    TestSelect v_select{"Off",         "Swing", "Up",       "Middle Up",    "Middle",
                        "Middle Down", "Down",  "Swing Up", "Swing Middle", "Swing Down"};
    TestSelect h_select{"Off",          "Swing", "Left",           "Middle Left",  "Middle",
                        "Middle Right", "Right", "Left and Right", "Swing Outward"};
    CapturingTransmitter tx;
    GreeClimate device;
    device.set_transmitter(&tx);
    device.set_model(GREE_YAG1FB3);
    device.set_vertical_swing_select(&v_select);
    device.set_horizontal_swing_select(&h_select);

    // Simulate an early on_boot select action before setup() restores climate state
    device.set_vertical_swing(pre_v_index);
    EXPECT_EQ(tx.send_count, 0U);

    device.call();
    ASSERT_TRUE(device.is_ready());
    EXPECT_EQ(device.swing_mode, restored_mode);
    EXPECT_EQ(v_select.active_index(), expected_v_index);
    EXPECT_EQ(h_select.active_index(), 0U);

    device.make_call().perform();
    EXPECT_EQ(tx.send_count, 1U);
    EXPECT_EQ(tx.frame(GREE_YAG1FB3)[4], expected_byte4);
    EXPECT_EQ(tx.frame(GREE_YAG1FB3)[0] & 0x40, expected_auto_bit);
  };

  // Restored OFF: early Swing is reconciled back to Off; early fixed Up is preserved
  save_swing_mode(climate::CLIMATE_SWING_OFF);
  check_pre_setup(climate::CLIMATE_SWING_OFF, 1U, 0U, 0x00, 0x00);
  check_pre_setup(climate::CLIMATE_SWING_OFF, 2U, 2U, 0x02, 0x00);

  // Restored VERTICAL: early fixed Up becomes Swing; early Swing Up is preserved
  save_swing_mode(climate::CLIMATE_SWING_VERTICAL);
  check_pre_setup(climate::CLIMATE_SWING_VERTICAL, 2U, 1U, 0x01, 0x40);
  check_pre_setup(climate::CLIMATE_SWING_VERTICAL, 7U, 7U, 0x0B, 0x40);

  if (global_preferences != nullptr)
    global_preferences->reset();
}

TEST(GreeSelect, ClimateCallCrossSelectAutomationKeepsStateConsistent) {
  if (global_preferences != nullptr)
    global_preferences->reset();
  // Scenario A: climate sets OFF while vertical on_value enables horizontal Swing
  {
    TestSelect v_select{"Off",         "Swing", "Up",       "Middle Up",    "Middle",
                        "Middle Down", "Down",  "Swing Up", "Swing Middle", "Swing Down"};
    TestSelect h_select{"Off",          "Swing", "Left",           "Middle Left",  "Middle",
                        "Middle Right", "Right", "Left and Right", "Swing Outward"};
    CapturingTransmitter transmitter;
    GreeClimate device;
    device.set_transmitter(&transmitter);
    device.set_model(GREE_YAG1FB3);
    device.set_vertical_swing_select(&v_select);
    device.set_horizontal_swing_select(&h_select);
    device.mode = climate::CLIMATE_MODE_COOL;
    device.target_temperature = 22.0f;
    device.fan_mode = climate::CLIMATE_FAN_AUTO;
    device.call();
    ASSERT_TRUE(device.is_ready());
    device.make_call().set_swing_mode(climate::CLIMATE_SWING_VERTICAL).perform();
    ASSERT_EQ(v_select.active_index(), 1U);

    v_select.add_on_state_callback([&device](size_t index) {
      if (index == 0U)
        device.set_horizontal_swing(1);
    });
    device.make_call().set_swing_mode(climate::CLIMATE_SWING_OFF).perform();
    EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_HORIZONTAL);
    EXPECT_EQ(v_select.active_index(), 0U);
    EXPECT_EQ(h_select.active_index(), 1U);
    EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[4], 0x10);
    EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[0] & 0x40, 0x40);
  }

  // Scenario B: climate sets BOTH while vertical on_value selects fixed horizontal Left
  {
    TestSelect v_select{"Off",         "Swing", "Up",       "Middle Up",    "Middle",
                        "Middle Down", "Down",  "Swing Up", "Swing Middle", "Swing Down"};
    TestSelect h_select{"Off",          "Swing", "Left",           "Middle Left",  "Middle",
                        "Middle Right", "Right", "Left and Right", "Swing Outward"};
    CapturingTransmitter transmitter;
    GreeClimate device;
    device.set_transmitter(&transmitter);
    device.set_model(GREE_YAG1FB3);
    device.set_vertical_swing_select(&v_select);
    device.set_horizontal_swing_select(&h_select);
    device.mode = climate::CLIMATE_MODE_COOL;
    device.target_temperature = 22.0f;
    device.fan_mode = climate::CLIMATE_FAN_AUTO;
    device.swing_mode = climate::CLIMATE_SWING_OFF;
    device.call();
    ASSERT_TRUE(device.is_ready());

    v_select.add_on_state_callback([&device](size_t index) {
      if (index == 1U)
        device.set_horizontal_swing(2);
    });
    device.make_call().set_swing_mode(climate::CLIMATE_SWING_BOTH).perform();
    EXPECT_EQ(device.swing_mode, climate::CLIMATE_SWING_VERTICAL);
    EXPECT_EQ(v_select.active_index(), 1U);
    EXPECT_EQ(h_select.active_index(), 2U);
    EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[4], 0x21);
    EXPECT_EQ(transmitter.frame(GREE_YAG1FB3)[0] & 0x40, 0x40);
  }
  if (global_preferences != nullptr)
    global_preferences->reset();
}

TEST(GreeSelect, PersistsFixedAndNarrowPositionsAcrossReboot) {
  auto verify_restore = [](size_t expected_v, size_t expected_h, climate::ClimateSwingMode expected_mode,
                           uint8_t expected_byte4, uint8_t expected_auto_bit) {
    TestSelect v_select{"Off",         "Swing", "Up",       "Middle Up",    "Middle",
                        "Middle Down", "Down",  "Swing Up", "Swing Middle", "Swing Down"};
    TestSelect h_select{"Off",          "Swing", "Left",           "Middle Left",  "Middle",
                        "Middle Right", "Right", "Left and Right", "Swing Outward"};
    CapturingTransmitter tx;
    GreeClimate restored;
    restored.set_transmitter(&tx);
    restored.set_model(GREE_YAG1FB3);
    restored.set_vertical_swing_select(&v_select);
    restored.set_horizontal_swing_select(&h_select);
    restored.call();
    ASSERT_TRUE(restored.is_ready());
    EXPECT_EQ(v_select.active_index(), expected_v);
    EXPECT_EQ(h_select.active_index(), expected_h);
    EXPECT_EQ(restored.swing_mode, expected_mode);

    restored.make_call().perform();
    EXPECT_EQ(tx.frame(GREE_YAG1FB3)[4], expected_byte4);
    EXPECT_EQ(tx.frame(GREE_YAG1FB3)[0] & 0x40, expected_auto_bit);
  };

  if (global_preferences != nullptr)
    global_preferences->reset();

  // Fixed positions (Up = 2, Left and Right = 7 -> 0xC2, swing OFF)
  {
    CapturingTransmitter tx;
    GreeClimate saved;
    saved.set_transmitter(&tx);
    saved.set_model(GREE_YAG1FB3);
    saved.call();
    saved.make_call().set_mode(climate::CLIMATE_MODE_COOL).set_target_temperature(22.0f).perform();
    saved.set_vertical_swing(2);
    saved.set_horizontal_swing(7);
  }
  verify_restore(2U, 7U, climate::CLIMATE_SWING_OFF, 0xC2, 0x00);

  // Narrow swing modes (Swing Up = 7, Swing Outward = 8 -> 0xDB, swing BOTH)
  {
    CapturingTransmitter tx;
    GreeClimate saved;
    saved.set_transmitter(&tx);
    saved.set_model(GREE_YAG1FB3);
    saved.call();
    saved.make_call().set_mode(climate::CLIMATE_MODE_COOL).set_target_temperature(22.0f).perform();
    saved.set_vertical_swing(7);
    saved.set_horizontal_swing(8);
  }
  verify_restore(7U, 8U, climate::CLIMATE_SWING_BOTH, 0xDB, 0x40);

  // Fixed positions received over IR (Down = 6, Right = 6 -> 0x66, swing OFF)
  {
    CapturingTransmitter tx;
    GreeClimate saved;
    saved.set_transmitter(&tx);
    saved.set_model(GREE_YAG1FB3);
    saved.call();
    const GreeState rx_fixed = with_checksum({0x09, 0x06, 0x20, 0x50, 0x66, 0xC0, 0x00, 0x00});
    ASSERT_TRUE(receive(saved, GREE_YAG1FB3, rx_fixed));
  }
  verify_restore(6U, 6U, climate::CLIMATE_SWING_OFF, 0x66, 0x00);

  if (global_preferences != nullptr)
    global_preferences->reset();
}

TEST(GreeSelect, RestoredVanesAreSentFromOnStateDuringSetup) {
  if (global_preferences != nullptr)
    global_preferences->reset();

  // Save a narrow vertical swing (Swing Up = 7 -> 0x0B) and fixed horizontal position (Left = 2 -> 0x20)
  {
    CapturingTransmitter tx;
    GreeClimate saved;
    saved.set_transmitter(&tx);
    saved.set_model(GREE_YAG1FB3);
    saved.call();
    saved.make_call().set_mode(climate::CLIMATE_MODE_COOL).set_target_temperature(22.0f).perform();
    saved.set_vertical_swing(7);
    saved.set_horizontal_swing(2);
  }

  // An on_state automation firing inside setup_() must already see the loaded vane positions
  CapturingTransmitter tx;
  GreeClimate restored;
  restored.set_transmitter(&tx);
  restored.set_model(GREE_YAG1FB3);
  bool commanded = false;
  restored.add_on_state_callback([&](climate::Climate & /*climate*/) {
    if (commanded)
      return;
    commanded = true;
    restored.make_call().perform();
  });
  restored.call();
  ASSERT_TRUE(commanded);
  ASSERT_EQ(tx.send_count, 1U);
  EXPECT_EQ(tx.frame(GREE_YAG1FB3)[4], 0x2B);
  EXPECT_EQ(tx.frame(GREE_YAG1FB3)[0] & 0x40, 0x40);

  if (global_preferences != nullptr)
    global_preferences->reset();
}

}  // namespace esphome::gree::testing
