#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <vector>

#include "esphome/components/light/light_state.h"
#include "esphome/components/tuya/light/tuya_light.h"
#include "../common.h"

namespace esphome::tuya::testing {

namespace {

constexpr uint8_t SWITCH_DP = 1;
constexpr uint8_t DIMMER_DP = 2;
// Half a step of the 0-255 brightness Home Assistant shows.
constexpr float HALF_STEP = 0.5f / 255.0f;

// Built like generate_gamma_table() in esphome/components/light/__init__.py: pow(i / 255, gamma) scaled to
// 16 bits, never rounding a non-zero entry to zero.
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
    this->tuya_.report(SWITCH_DP, TuyaDatapointType::BOOLEAN, 0);
    this->tuya_.report_integer(DIMMER_DP, 10);
    this->light_.set_tuya_parent(&this->tuya_);
    this->light_.set_switch_id(SWITCH_DP);
    this->light_.set_dimmer_id(DIMMER_DP);
    this->light_.set_min_value(10);
    this->light_.set_max_value(1000);
  }

  // Starts the light switched on at full brightness. Codegen always sets a gamma table, also for the tuya
  // light's default gamma_correct of 1.0, so the tests do too.
  void start_(double gamma) {
    this->table_ = build_gamma_table(gamma);
    this->state_.set_gamma_table(&this->table_);
    this->state_.setup();
    this->light_.setup();
    this->state_.loop();
    this->set_brightness_(1.0f);
    this->tuya_.report_integer(DIMMER_DP, 1000);
    this->settle_();
    this->writes_().clear();
  }

  void set_brightness_(float brightness) {
    this->state_.make_call().set_state(true).set_brightness(brightness).perform();
    this->state_.loop();
  }

  // Lets the light write whatever a report made it want to write. A loop() runs the pending write; the
  // extra ones show that nothing follows it.
  void settle_() {
    for (int i = 0; i < 4; i++)
      this->state_.loop();
  }

  std::vector<uint32_t> &writes_() { return this->tuya_.integer_writes[DIMMER_DP]; }
  float brightness_() const { return this->state_.remote_values.get_brightness(); }

  FakeTuya tuya_;
  TuyaLight light_;
  light::LightState state_{&light_};
  light::GammaTable table_{};
};

class TuyaDimmerGammaTest : public TuyaDimmerTest, public ::testing::WithParamInterface<double> {};

}  // namespace

// Every value the MCU can report, whether the echo of a write or a change made at the dimmer, must map
// back to itself: otherwise the light writes a different value, the MCU echoes it, and the brightness
// walks away. Without undoing the gamma correction it walked down to the minimum within a few echoes;
// truncating instead of rounding still let it creep down one step per echo.
TEST_P(TuyaDimmerGammaTest, EveryReportMapsBackToItself) {
  this->start_(GetParam());
  for (uint32_t value = 10; value <= 1000; value++) {
    this->tuya_.report_integer(DIMMER_DP, value);
    this->settle_();
    ASSERT_TRUE(this->writes_().empty()) << "the report of " << value << " was written back as "
                                         << this->writes_().back();
  }
}

INSTANTIATE_TEST_SUITE_P(Gammas, TuyaDimmerGammaTest, ::testing::Values(1.0, 2.0, 2.8));

TEST_F(TuyaDimmerTest, EchoOfAGammaCorrectedWriteKeepsTheBrightness) {
  this->start_(2.8);

  this->set_brightness_(0.5f);
  ASSERT_EQ(this->writes_().size(), 1u);
  const uint32_t sent = this->writes_().back();
  EXPECT_NEAR(sent, 144, 1);  // the curve was applied: 0.5^2.8 of 1000

  this->tuya_.report_integer(DIMMER_DP, sent);
  this->settle_();
  EXPECT_NEAR(this->brightness_(), 0.5f, HALF_STEP);
  EXPECT_EQ(this->writes_().size(), 1u);
}

// A change made at the dimmer itself (its button or knob) arrives gamma-corrected too.
TEST_F(TuyaDimmerTest, ChangeAtTheDimmerIsMappedBackThroughTheCurve) {
  this->start_(2.8);

  this->tuya_.report_integer(DIMMER_DP, 535);  // 0.8^2.8 of 1000
  this->settle_();
  EXPECT_NEAR(this->brightness_(), 0.8f, HALF_STEP);
  EXPECT_TRUE(this->writes_().empty());
}

// Dragging a slider sends a burst of writes whose echoes trail behind. The light follows them and ends
// on the last one, without writing anything of its own.
TEST_F(TuyaDimmerTest, TrailingEchoesOfABurstEndOnTheLastValue) {
  this->start_(2.8);

  for (float brightness : {0.3f, 0.6f, 0.9f})
    this->set_brightness_(brightness);
  const std::vector<uint32_t> sent = this->writes_();
  ASSERT_EQ(sent.size(), 3u);

  for (uint32_t value : sent) {
    this->tuya_.report_integer(DIMMER_DP, value);
    this->settle_();
  }
  EXPECT_NEAR(this->brightness_(), 0.9f, HALF_STEP);
  EXPECT_EQ(this->writes_().size(), 3u);
}

TEST_F(TuyaDimmerTest, ReturnToAnEarlierBrightnessAtTheDimmerIsApplied) {
  this->start_(1.0);

  for (uint32_t value : {250u, 750u, 250u}) {
    this->tuya_.report_integer(DIMMER_DP, value);
    this->settle_();
    EXPECT_NEAR(this->brightness_(), value / 1000.0f, HALF_STEP) << "after the dimmer reported " << value;
  }
  EXPECT_TRUE(this->writes_().empty());
}

// With gamma_correct 1.0 the datapoint maps linearly, as before.
TEST_F(TuyaDimmerTest, LinearWithoutGamma) {
  this->start_(1.0);

  this->set_brightness_(0.5f);
  ASSERT_EQ(this->writes_().size(), 1u);
  EXPECT_EQ(this->writes_().back(), 500u);

  this->tuya_.report_integer(DIMMER_DP, 300);
  this->settle_();
  EXPECT_NEAR(this->brightness_(), 0.3f, HALF_STEP);
}

// Below about 19% at gamma 2.8 the value is clamped to min_value. Its echo maps to the brightness of
// min_value, which the light takes on without writing anything back.
TEST_F(TuyaDimmerTest, EchoOfAWriteClampedToTheMinimumIsNotWrittenBack) {
  this->start_(2.8);

  this->set_brightness_(0.1f);
  ASSERT_EQ(this->writes_().size(), 1u);
  EXPECT_EQ(this->writes_().back(), 10u);

  this->tuya_.report_integer(DIMMER_DP, 10);
  this->settle_();
  EXPECT_NEAR(this->brightness_(), std::pow(0.01f, 1.0f / 2.8f), 2 * HALF_STEP);
  EXPECT_EQ(this->writes_().size(), 1u);
}

}  // namespace esphome::tuya::testing
