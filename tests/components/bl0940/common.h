#pragma once

#include <gtest/gtest.h>
#include <array>
#include "esphome/components/bl0940/bl0940.h"

namespace esphome::bl0940::testing {

class BL0940RecalibrateTest : public ::testing::Test {
 protected:
  void SetUp() override {
    this->bl0940_.set_voltage_reference(17158.0f);
    this->bl0940_.set_current_reference(274013.0f);
    this->bl0940_.set_power_reference(713.0f);
    this->bl0940_.set_energy_reference(6120.0f);
  }
  void calibrate_(float voltage, float current, float power = 0) {
    this->bl0940_.voltage_cal_ = this->bl0940_.calculate_calibration_value_(voltage);
    this->bl0940_.current_cal_ = this->bl0940_.calculate_calibration_value_(current);
    this->bl0940_.power_cal_ = this->bl0940_.calculate_calibration_value_(power);
    this->bl0940_.recalibrate_();
  }
  // Voltage, current, power and energy references after calibration
  std::array<float, 4> references_() const {
    return {this->bl0940_.voltage_reference_cal_, this->bl0940_.current_reference_cal_,
            this->bl0940_.power_reference_cal_, this->bl0940_.energy_reference_cal_};
  }

  BL0940 bl0940_;
};

}  // namespace esphome::bl0940::testing
