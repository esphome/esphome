#pragma once

#include <gtest/gtest.h>
#include <array>
#include <vector>
#include "esphome/components/bl0940/bl0940.h"
#include "esphome/components/uart/uart_component.h"

namespace esphome::bl0940::testing {

// Records what the driver writes.
class FakeUART : public uart::UARTComponent {
 public:
  std::vector<uint8_t> tx;

  void write_array(const uint8_t *data, size_t len) override { this->tx.insert(this->tx.end(), data, data + len); }
  bool peek_byte(uint8_t *data) override { return false; }
  bool read_array(uint8_t *data, size_t len) override { return false; }
  size_t available() override { return 0; }
  uart::UARTFlushResult flush() override { return uart::UARTFlushResult::UART_FLUSH_RESULT_SUCCESS; }
  void check_logger_conflict() override {}
#if defined(USE_ESP8266) || defined(USE_ESP32)
  void load_settings(bool dump_config) override {}
#endif
};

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
