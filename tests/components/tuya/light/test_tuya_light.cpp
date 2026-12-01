#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <vector>

#include "esphome/components/light/light_state.h"
#include "esphome/components/tuya/light/tuya_light.h"
#include "../common.h"

namespace esphome::tuya::testing {

namespace {

static constexpr uint8_t SWITCH_DP = 1;
static constexpr uint8_t DIMMER_DP = 2;

// Built like codegen's table: pow(i / 255, gamma) scaled to 16 bits, never rounding a non-zero entry to zero.
light::GammaTable build_gamma_table(double gamma) {
  light::GammaTable table{};
  for (int i = 1; i < 256; i++) {
    double raw = std::round(std::pow(i / 255.0, gamma) * 65535.0);
    table.lut[i] = static_cast<uint16_t>(std::max(1.0, std::min(65535.0, raw)));
  }
  table.gamma_x100 = static_cast<uint16_t>(std::lround(gamma * 100));
  return table;
}

// A dimmer on DP 1 (switch) and DP 2 (brightness 10-1000), like most Tuya wall dimmers.
class TuyaDimmerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->tuya.report(SWITCH_DP, TuyaDatapointType::BOOLEAN, 0);
    this->tuya.report_integer(DIMMER_DP, 10);
    this->light.set_tuya_parent(&this->tuya);
    this->light.set_switch_id(SWITCH_DP);
    this->light.set_dimmer_id(DIMMER_DP);
    this->light.set_min_value(10);
    this->light.set_max_value(1000);
  }

  void start(const light::GammaTable *table) {
    if (table != nullptr)
      this->state.set_gamma_table(table);
    this->state.setup();
    this->light.setup();
    this->state.loop();
    this->tuya.integer_writes[DIMMER_DP].clear();
  }

  void set_brightness(float brightness) {
    this->state.make_call().set_state(true).set_brightness(brightness).perform();
    this->state.loop();
  }

  // Lets the light write whatever a report made it want to write.
  void settle() {
    for (int i = 0; i < 4; i++)
      this->state.loop();
  }

  float brightness() const { return this->state.remote_values.get_brightness(); }

  FakeTuya tuya;
  TuyaLight light;
  light::LightState state{&light};
};

}  // namespace

// The MCU echoing a gamma-corrected write must not be read back as the brightness. It was, and
// each echo then wrote a lower value, until the light settled at its minimum.
TEST_F(TuyaDimmerTest, EchoOfAGammaCorrectedWriteKeepsTheBrightness) {
  static const light::GammaTable TABLE = build_gamma_table(2.8);
  this->start(&TABLE);

  this->set_brightness(0.5f);
  ASSERT_EQ(this->tuya.integer_writes[DIMMER_DP].size(), 1u);
  const uint32_t sent = this->tuya.integer_writes[DIMMER_DP].back();
  EXPECT_NEAR(sent, 145, 2);  // the curve was applied: 0.5^2.8 of 1000

  this->tuya.report_integer(DIMMER_DP, sent);
  this->settle();
  EXPECT_FLOAT_EQ(this->brightness(), 0.5f);
  EXPECT_EQ(this->tuya.integer_writes[DIMMER_DP].size(), 1u);
}

// A change made at the dimmer itself (its button or knob) arrives gamma-corrected too.
TEST_F(TuyaDimmerTest, MCUChangeIsMappedBackThroughTheCurve) {
  static const light::GammaTable TABLE = build_gamma_table(2.8);
  this->start(&TABLE);
  this->set_brightness(1.0f);
  this->tuya.report_integer(DIMMER_DP, 1000);
  this->settle();
  this->tuya.integer_writes[DIMMER_DP].clear();

  this->tuya.report_integer(DIMMER_DP, 535);  // 0.8^2.8 of 1000
  this->settle();
  EXPECT_NEAR(this->brightness(), 0.8f, 0.01f);
  // Writing it back may land one step off after the round trip, but must not keep walking.
  ASSERT_LE(this->tuya.integer_writes[DIMMER_DP].size(), 1u);
  if (!this->tuya.integer_writes[DIMMER_DP].empty()) {
    EXPECT_NEAR(this->tuya.integer_writes[DIMMER_DP].back(), 535, 1);
    this->tuya.report_integer(DIMMER_DP, this->tuya.integer_writes[DIMMER_DP].back());
    this->settle();
    EXPECT_EQ(this->tuya.integer_writes[DIMMER_DP].size(), 1u);
  }
}

// Dragging a slider sends a burst of writes whose echoes trail behind. The late echoes must not
// pull the light back to an earlier position.
TEST_F(TuyaDimmerTest, TrailingEchoesOfABurstAreIgnored) {
  static const light::GammaTable TABLE = build_gamma_table(2.8);
  this->start(&TABLE);

  for (float brightness : {0.3f, 0.6f, 0.9f})
    this->set_brightness(brightness);
  ASSERT_EQ(this->tuya.integer_writes[DIMMER_DP].size(), 3u);
  const std::vector<uint32_t> sent = this->tuya.integer_writes[DIMMER_DP];

  for (uint32_t value : sent) {
    this->tuya.report_integer(DIMMER_DP, value);
    this->settle();
    EXPECT_FLOAT_EQ(this->brightness(), 0.9f) << "after the echo of " << value;
  }
  EXPECT_EQ(this->tuya.integer_writes[DIMMER_DP].size(), 3u);
}

// Without gamma correction the datapoint maps linearly, as before.
TEST_F(TuyaDimmerTest, LinearWithoutGamma) {
  this->start(nullptr);

  this->set_brightness(0.5f);
  ASSERT_EQ(this->tuya.integer_writes[DIMMER_DP].size(), 1u);
  EXPECT_EQ(this->tuya.integer_writes[DIMMER_DP].back(), 500u);

  this->tuya.report_integer(DIMMER_DP, 300);
  this->settle();
  EXPECT_FLOAT_EQ(this->brightness(), 0.3f);
}

}  // namespace esphome::tuya::testing
