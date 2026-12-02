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
    this->tuya_.report(SWITCH_DP, TuyaDatapointType::BOOLEAN, 0);
    this->tuya_.report_integer(DIMMER_DP, 10);
    this->light_.set_tuya_parent(&this->tuya_);
    this->light_.set_switch_id(SWITCH_DP);
    this->light_.set_dimmer_id(DIMMER_DP);
    this->light_.set_min_value(10);
    this->light_.set_max_value(1000);
  }

  void start_(const light::GammaTable *table) {
    if (table != nullptr)
      this->state_.set_gamma_table(table);
    this->state_.setup();
    this->light_.setup();
    this->state_.loop();
    this->tuya_.integer_writes[DIMMER_DP].clear();
  }

  void set_brightness_(float brightness) {
    this->state_.make_call().set_state(true).set_brightness(brightness).perform();
    this->state_.loop();
  }

  // Lets the light write whatever a report made it want to write.
  void settle_() {
    for (int i = 0; i < 4; i++)
      this->state_.loop();
  }

  float brightness_() const { return this->state_.remote_values.get_brightness(); }

  FakeTuya tuya_;
  TuyaLight light_;
  light::LightState state_{&light_};
};

}  // namespace

// The MCU echoing a gamma-corrected write must not be read back as the brightness. It was, and
// each echo then wrote a lower value, until the light settled at its minimum.
TEST_F(TuyaDimmerTest, EchoOfAGammaCorrectedWriteKeepsTheBrightness) {
  static const light::GammaTable TABLE = build_gamma_table(2.8);
  this->start_(&TABLE);

  this->set_brightness_(0.5f);
  ASSERT_EQ(this->tuya_.integer_writes[DIMMER_DP].size(), 1u);
  const uint32_t sent = this->tuya_.integer_writes[DIMMER_DP].back();
  EXPECT_NEAR(sent, 145, 2);  // the curve was applied: 0.5^2.8 of 1000

  this->tuya_.report_integer(DIMMER_DP, sent);
  this->settle_();
  EXPECT_FLOAT_EQ(this->brightness_(), 0.5f);
  EXPECT_EQ(this->tuya_.integer_writes[DIMMER_DP].size(), 1u);
}

// A change made at the dimmer itself (its button or knob) arrives gamma-corrected too.
TEST_F(TuyaDimmerTest, MCUChangeIsMappedBackThroughTheCurve) {
  static const light::GammaTable TABLE = build_gamma_table(2.8);
  this->start_(&TABLE);
  this->set_brightness_(1.0f);
  this->tuya_.report_integer(DIMMER_DP, 1000);
  this->settle_();
  this->tuya_.integer_writes[DIMMER_DP].clear();

  this->tuya_.report_integer(DIMMER_DP, 535);  // 0.8^2.8 of 1000
  this->settle_();
  EXPECT_NEAR(this->brightness_(), 0.8f, 0.01f);
  // Writing it back may land one step off after the round trip, but must not keep walking.
  ASSERT_LE(this->tuya_.integer_writes[DIMMER_DP].size(), 1u);
  if (!this->tuya_.integer_writes[DIMMER_DP].empty()) {
    EXPECT_NEAR(this->tuya_.integer_writes[DIMMER_DP].back(), 535, 1);
    this->tuya_.report_integer(DIMMER_DP, this->tuya_.integer_writes[DIMMER_DP].back());
    this->settle_();
    EXPECT_EQ(this->tuya_.integer_writes[DIMMER_DP].size(), 1u);
  }
}

// Dragging a slider sends a burst of writes whose echoes trail behind. The late echoes must not
// pull the light back to an earlier position.
TEST_F(TuyaDimmerTest, TrailingEchoesOfABurstAreIgnored) {
  static const light::GammaTable TABLE = build_gamma_table(2.8);
  this->start_(&TABLE);

  for (float brightness : {0.3f, 0.6f, 0.9f})
    this->set_brightness_(brightness);
  ASSERT_EQ(this->tuya_.integer_writes[DIMMER_DP].size(), 3u);
  const std::vector<uint32_t> sent = this->tuya_.integer_writes[DIMMER_DP];

  for (uint32_t value : sent) {
    this->tuya_.report_integer(DIMMER_DP, value);
    this->settle_();
    EXPECT_FLOAT_EQ(this->brightness_(), 0.9f) << "after the echo of " << value;
  }
  EXPECT_EQ(this->tuya_.integer_writes[DIMMER_DP].size(), 3u);
}

// Without gamma correction the datapoint maps linearly, as before.
TEST_F(TuyaDimmerTest, LinearWithoutGamma) {
  this->start_(nullptr);

  this->set_brightness_(0.5f);
  ASSERT_EQ(this->tuya_.integer_writes[DIMMER_DP].size(), 1u);
  EXPECT_EQ(this->tuya_.integer_writes[DIMMER_DP].back(), 500u);

  this->tuya_.report_integer(DIMMER_DP, 300);
  this->settle_();
  EXPECT_FLOAT_EQ(this->brightness_(), 0.3f);
}

// Changes made at the dimmer make the light write the same value back, which the controller skips as
// unchanged. Those writes must not be waited on as echoes, or a later return to the same brightness at
// the dimmer would be taken for one and ignored.
TEST_F(TuyaDimmerTest, ReturnToAnEarlierBrightnessAtTheDimmerIsApplied) {
  this->start_(nullptr);
  this->set_brightness_(1.0f);
  this->tuya_.report_integer(DIMMER_DP, 1000);
  this->settle_();

  for (uint32_t value : {250u, 750u, 250u}) {
    this->tuya_.report_integer(DIMMER_DP, value);
    this->settle_();
    EXPECT_FLOAT_EQ(this->brightness_(), value / 1000.0f) << "after the dimmer reported " << value;
  }
  EXPECT_EQ(this->tuya_.integer_writes[DIMMER_DP].size(), 1u);
}

// A long drag queues more writes than the light keeps track of; the echoes of the oldest still must not
// pull the light back.
TEST_F(TuyaDimmerTest, BurstLongerThanTheEchoListIsIgnored) {
  this->start_(nullptr);

  std::vector<float> requested;
  requested.reserve(12);
  for (int i = 0; i < 12; i++)
    requested.push_back(0.3f + 0.05f * i);
  for (float brightness : requested)
    this->set_brightness_(brightness);
  const std::vector<uint32_t> sent = this->tuya_.integer_writes[DIMMER_DP];
  ASSERT_EQ(sent.size(), requested.size());

  for (uint32_t value : sent) {
    this->tuya_.report_integer(DIMMER_DP, value);
    this->settle_();
    EXPECT_FLOAT_EQ(this->brightness_(), requested.back()) << "after the echo of " << value;
  }
  EXPECT_EQ(this->tuya_.integer_writes[DIMMER_DP].size(), sent.size());

  // Afterwards a change at the dimmer applies again.
  this->tuya_.report_integer(DIMMER_DP, 400);
  this->settle_();
  EXPECT_FLOAT_EQ(this->brightness_(), 0.4f);
}

// Going back to the MCU's last reported value while another write is still on its way must still be
// sent: the controller would skip it as unchanged and leave the MCU at the other write.
TEST_F(TuyaDimmerTest, BackToTheReportedValueWhileAWriteIsOutstandingIsSent) {
  this->start_(nullptr);
  this->set_brightness_(0.5f);
  this->tuya_.report_integer(DIMMER_DP, 500);
  this->settle_();

  this->set_brightness_(0.3f);
  this->set_brightness_(0.5f);
  const std::vector<uint32_t> &sent = this->tuya_.integer_writes[DIMMER_DP];
  ASSERT_EQ(sent.size(), 3u);
  EXPECT_EQ(sent.back(), 500u);

  for (uint32_t value : {300u, 500u}) {
    this->tuya_.report_integer(DIMMER_DP, value);
    this->settle_();
    EXPECT_FLOAT_EQ(this->brightness_(), 0.5f) << "after the echo of " << value;
  }
}

}  // namespace esphome::tuya::testing
