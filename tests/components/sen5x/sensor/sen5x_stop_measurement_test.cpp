#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "../common.h"

namespace esphome::sen5x::testing {

// Keeps every write and reports data ready, as a sensor that is still measuring after the ESP restarted
class MeasuringBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size >= 2) {
      this->writes.emplace_back(data, data + size);
    }
    for (size_t i = 0; i + 3 <= out_size; i += 3) {
      out[i] = 0;
      out[i + 1] = i == 0 ? 1 : 0;  // data-ready flag set
      out[i + 2] = crc8(&out[i], 2, 0xFF, 0x31, true);
    }
    return i2c::ERROR_OK;
  }

  bool wrote(const std::vector<uint8_t> &bytes) const {
    for (const auto &write : this->writes) {
      if (write == bytes)
        return true;
    }
    return false;
  }

  std::vector<std::vector<uint8_t>> writes;
};

// SEN5x datasheet 6.1, Table 12: Stop Measurement is 0x0104 (0x3F86 is the SCD4x command)
TEST(SEN5XStopMeasurementTest, StopsRunningMeasurementWith0x0104) {
  MeasuringBus bus;
  SEN5XComponent chip;
  chip.set_i2c_bus(&bus);
  chip.set_i2c_address(ADDRESS);
  chip.set_model(Sen5xType::SEN55);

  chip.setup();
  delay(1000);
  App.scheduler.call(millis());

  EXPECT_TRUE(bus.wrote({0x01, 0x04}));
  EXPECT_FALSE(bus.wrote({0x3F, 0x86}));
  EXPECT_FALSE(chip.is_failed());
}

}  // namespace esphome::sen5x::testing
