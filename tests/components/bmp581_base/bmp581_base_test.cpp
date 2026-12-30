#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>

#include "esphome/components/bmp581_base/bmp581_base.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::bmp581_base::testing {

// A BMP581 register file in memory, with a switch to make writes fail.
// Writing FORCED_MODE to ODR runs a measurement, which sets drdy in INT_STATUS until it is read.
class FakeBMP581 final : public BMP581Component {
 public:
  FakeBMP581() {
    this->registers[BMP581_CHIP_ID] = BMP581_ASIC_ID;
    this->registers[BMP581_INT_STATUS] = 0x10;  // por
    this->registers[BMP581_STATUS] = 0x02;      // status_nvm_rdy
    // 25 °C: 25 * 2^16, XLSB first
    this->registers[BMP581_MEASUREMENT_DATA + 2] = 25;
  }

  std::array<uint8_t, 256> registers{};
  bool fail_writes{false};

 protected:
  bool bmp_read_byte(uint8_t a_register, uint8_t *data) override {
    *data = this->registers[a_register];
    if (a_register == BMP581_INT_STATUS)
      this->registers[a_register] = 0;  // clear on read
    return true;
  }
  bool bmp_write_byte(uint8_t a_register, uint8_t data) override {
    if (this->fail_writes)
      return false;
    this->registers[a_register] = data;
    if (a_register == BMP581_ODR && (data & 0x03) == FORCED_MODE)
      this->registers[BMP581_INT_STATUS] |= 0x01;  // drdy
    return true;
  }
  bool bmp_read_bytes(uint8_t a_register, uint8_t *data, size_t len) override {
    std::memcpy(data, &this->registers[a_register], len);
    return true;
  }
  bool bmp_write_bytes(uint8_t a_register, uint8_t *data, size_t len) override {
    if (this->fail_writes)
      return false;
    std::memcpy(&this->registers[a_register], data, len);
    return true;
  }
};

struct Fixture {
  FakeBMP581 bmp;
  sensor::Sensor temperature;

  Fixture() {
    this->bmp.set_temperature_sensor(&this->temperature);
    this->bmp.set_temperature_oversampling_config(OVERSAMPLING_NONE);
    this->bmp.set_pressure_oversampling_config(OVERSAMPLING_NONE);
    this->bmp.set_temperature_iir_filter_config(IIR_FILTER_OFF);
    this->bmp.set_pressure_iir_filter_config(IIR_FILTER_OFF);
    this->bmp.set_conversion_time(2);
    this->bmp.setup();
  }

  ~Fixture() {
    // Run a pending read while the sensor is alive; App outlives each test
    this->run_scheduled_read();
  }

  void run_scheduled_read() {
    delay(10);
    App.scheduler.call(millis());
  }
};

TEST(BMP581BaseTest, ReadsAgainAfterAFailedForcedModeWrite) {
  Fixture f;
  ASSERT_FALSE(f.bmp.is_failed());

  f.bmp.fail_writes = true;
  f.bmp.update();
  EXPECT_TRUE(f.bmp.status_has_warning());

  // The next update must request a new measurement, not wait for one that was never started
  f.bmp.fail_writes = false;
  f.bmp.update();
  EXPECT_EQ(f.bmp.registers[BMP581_ODR] & 0x03, FORCED_MODE);
  f.run_scheduled_read();
  EXPECT_FLOAT_EQ(f.temperature.state, 25.0f);
  EXPECT_FALSE(f.bmp.status_has_warning());
}

}  // namespace esphome::bmp581_base::testing
