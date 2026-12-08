#include "../common.h"

namespace esphome::bl0940::testing {

// The reset button sets current to 0 % first, then voltage
TEST_F(BL0940RecalibrateTest, ResetRestoresTheConfiguredReferences) {
  this->calibrate_(4, 8);
  EXPECT_NE(this->references_()[2], 713.0f);
  this->calibrate_(4, 0);
  this->calibrate_(0, 0);
  const auto refs = this->references_();
  EXPECT_FLOAT_EQ(refs[0], 17158.0f);
  EXPECT_FLOAT_EQ(refs[1], 274013.0f);
  EXPECT_FLOAT_EQ(refs[2], 713.0f);
  EXPECT_FLOAT_EQ(refs[3], 6120.0f);
}

// Power calibration alone scales energy from the power reference; back at 0 % both are the configured ones
TEST_F(BL0940RecalibrateTest, PowerCalibrationAloneAndBack) {
  this->calibrate_(0, 0, 5);
  auto refs = this->references_();
  EXPECT_FLOAT_EQ(refs[2], 713.0f / 1.05f);
  EXPECT_NE(refs[3], 6120.0f);
  this->calibrate_(0, 0, 0);
  refs = this->references_();
  EXPECT_FLOAT_EQ(refs[2], 713.0f);
  EXPECT_FLOAT_EQ(refs[3], 6120.0f);
}

}  // namespace esphome::bl0940::testing
