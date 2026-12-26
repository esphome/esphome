#include <cmath>
#include <string>

#include <gtest/gtest.h>

#include "esphome/components/mq_gas_sensors/mq_gas_sensor.h"

namespace esphome::mq_gas_sensors::testing {

/// Voltage source whose reading the test sets directly.
class RailSampler : public voltage_sampler::VoltageSampler {
 public:
  float sample() override { return this->value; }
  float value{1.0f};
};

/// The default `vcc:` of 5 V and the highest voltage still taken as saturation.
constexpr float VCC = 5.0f;
constexpr float RAIL_LIMIT = VCC * (1.0f + 0.05f);

class RailTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->sensor_.set_a(976.97f);  // MQ-8 H2, exponential
    this->sensor_.set_b(-0.688f);
    this->sensor_.set_regression_method(RegressionMethod::REGRESSION_METHOD_EXPONENTIAL);
    this->sensor_.set_rl(10.0f);
    this->sensor_.set_vcc(VCC);
    this->sensor_.set_samples(1);
    this->sensor_.set_voltage_multiplier(1.0f);
    this->sensor_.set_min_ppm(0.0f);
    this->sensor_.set_max_ppm(10000.0f);
    this->sensor_.set_voltage_sensor(&this->voltage_);
    this->sensor_.set_rs_sensor(&this->rs_);
    this->sensor_.set_ratio_sensor(&this->ratio_);
    this->log_.add_on_state_callback([this](const std::string &message) { this->messages_ += message + "\n"; });
    this->sensor_.set_log_sensor(&this->log_);
  }

  void read_(float voltage) {
    this->sampler_.value = voltage;
    this->sensor_.update();
  }

  size_t count_(const char *text) const {
    size_t found = 0;
    for (size_t at = this->messages_.find(text); at != std::string::npos; at = this->messages_.find(text, at + 1))
      found++;
    return found;
  }

  RailSampler sampler_;
  MQGasSensor sensor_{&sampler_};
  sensor::Sensor voltage_;
  sensor::Sensor rs_;
  sensor::Sensor ratio_;
  text_sensor::TextSensor log_;
  std::string messages_;
};

TEST_F(RailTest, TheSupplyAndTheToleranceLimitAreTheTopOfTheRange) {
  this->sensor_.set_r0(10.0f);
  for (float voltage : {VCC, RAIL_LIMIT}) {
    this->read_(voltage);
    EXPECT_FLOAT_EQ(10000.0f, this->sensor_.state) << voltage;
    EXPECT_FLOAT_EQ(0.0f, this->rs_.state) << voltage;
    EXPECT_FLOAT_EQ(0.0f, this->ratio_.state) << voltage;
    EXPECT_FALSE(this->sensor_.status_has_warning()) << voltage;
  }
}

TEST_F(RailTest, JustAboveTheToleranceIsAFaultReportedOncePerEpisode) {
  this->sensor_.set_r0(10.0f);
  const float above = std::nextafter(RAIL_LIMIT, 2 * VCC);

  this->read_(above);
  this->read_(above);
  EXPECT_TRUE(std::isnan(this->sensor_.state));
  EXPECT_FLOAT_EQ(above, this->voltage_.state);
  EXPECT_TRUE(std::isnan(this->rs_.state));
  EXPECT_TRUE(std::isnan(this->ratio_.state));
  EXPECT_TRUE(this->sensor_.status_has_warning());
  EXPECT_EQ(1u, this->count_("above the configured vcc"));

  this->read_(1.0f);
  EXPECT_FALSE(this->sensor_.status_has_warning());
  this->read_(above);
  EXPECT_TRUE(this->sensor_.status_has_warning());
  EXPECT_EQ(2u, this->count_("above the configured vcc"));
}

TEST_F(RailTest, WithoutAReferenceOnlyTheWiringDiagnosticsArePublished) {
  this->read_(VCC);

  EXPECT_TRUE(std::isnan(this->sensor_.state));
  EXPECT_FLOAT_EQ(VCC, this->voltage_.state);
  EXPECT_FLOAT_EQ(0.0f, this->rs_.state);
  EXPECT_TRUE(std::isnan(this->ratio_.state));
}

TEST_F(RailTest, AFaultAboveTheToleranceIsReportedWithoutAReferenceToo) {
  const float above = std::nextafter(RAIL_LIMIT, 2 * VCC);

  this->read_(above);
  EXPECT_TRUE(std::isnan(this->sensor_.state));
  EXPECT_FLOAT_EQ(above, this->voltage_.state);
  EXPECT_TRUE(this->sensor_.status_has_warning());
  EXPECT_EQ(1u, this->count_("above the configured vcc"));

  // The fault clears when the reading is back in range, even with no R0 yet.
  this->read_(VCC);
  EXPECT_FALSE(this->sensor_.status_has_warning());
  EXPECT_FLOAT_EQ(VCC, this->voltage_.state);
}

TEST_F(RailTest, ACurveWithoutAValueAtTheRailIsReportedOncePerEpisode) {
  this->sensor_.set_r0(10.0f);
  this->sensor_.set_b(0.688f);  // falls to zero as the ratio does

  this->read_(VCC);
  this->read_(VCC);
  EXPECT_TRUE(std::isnan(this->sensor_.state));
  EXPECT_TRUE(this->sensor_.status_has_warning());
  EXPECT_EQ(1u, this->count_("curve has no value there"));

  this->read_(1.0f);
  EXPECT_TRUE(std::isfinite(this->sensor_.state));
  EXPECT_FALSE(this->sensor_.status_has_warning());
  this->read_(VCC);
  EXPECT_TRUE(this->sensor_.status_has_warning());
  EXPECT_EQ(2u, this->count_("curve has no value there"));
}

TEST_F(RailTest, TheAutomaticDeltaMakesCleanAirReadZero) {
  this->sensor_.set_r0(1.0f);
  this->sensor_.set_ratio_in_clean_air(70.0f);
  // RS = 70 kOhm with RL = 10 kOhm: V = VCC * RL / (RS + RL).
  const float clean_air = VCC / 8.0f;
  this->read_(clean_air);
  EXPECT_NEAR(52.54f, this->sensor_.state, 0.05f);
  this->sensor_.set_clean_air_delta_auto();
  this->read_(clean_air);
  EXPECT_NEAR(0.0f, this->sensor_.state, 0.01f);
}

TEST_F(RailTest, TheDeltaIsReadAtEveryUpdateAndKeepsTheCeiling) {
  static float delta;
  delta = 0.0f;
  this->sensor_.set_r0(1.0f);
  this->sensor_.set_clean_air_delta_source(+[]() { return delta; });
  this->read_(VCC / 8.0f);
  const float raw = this->sensor_.state;
  delta = 10.0f;
  this->read_(VCC / 8.0f);
  EXPECT_FLOAT_EQ(raw - 10.0f, this->sensor_.state);
  delta = 1000.0f;
  this->read_(VCC / 8.0f);
  EXPECT_FLOAT_EQ(0.0f, this->sensor_.state);
  this->read_(VCC);
  EXPECT_FLOAT_EQ(10000.0f, this->sensor_.state);
  delta = NAN;
  this->read_(VCC / 8.0f);
  EXPECT_FLOAT_EQ(raw, this->sensor_.state);
}

}  // namespace esphome::mq_gas_sensors::testing
