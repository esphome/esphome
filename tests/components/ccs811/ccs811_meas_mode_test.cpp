#include <gtest/gtest.h>

#include <vector>

#include "esphome/components/ccs811/ccs811.h"

namespace esphome::ccs811::testing {
namespace {

constexpr uint8_t ADDRESS = 0x5A;
constexpr uint8_t STATUS_REG = 0x00;
constexpr uint8_t MEAS_MODE_REG = 0x01;
constexpr uint8_t HW_ID_REG = 0x20;
constexpr uint8_t STATUS_APP_VALID = 1 << 4;

// Answers the setup probes (HW_ID 0x81, APP_VALID) and keeps every MEAS_MODE write.
class FakeBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    if (size == 0)
      return i2c::ERROR_OK;
    if (data[0] == MEAS_MODE_REG && size == 2)
      this->meas_mode.push_back(data[1]);
    for (size_t i = 0; i < out_size; i++) {
      if (data[0] == HW_ID_REG) {
        out[i] = 0x81;
      } else if (data[0] == STATUS_REG) {
        out[i] = STATUS_APP_VALID;
      } else {
        out[i] = 0;
      }
    }
    return i2c::ERROR_OK;
  }

  std::vector<uint8_t> meas_mode;
};

// Returns the DRIVE_MODE field (MEAS_MODE bits 6:4) that setup() writes for the given update interval.
uint8_t drive_mode_for(uint32_t interval_ms) {
  FakeBus bus;
  CCS811Component ccs811;
  ccs811.set_i2c_bus(&bus);
  ccs811.set_i2c_address(ADDRESS);
  ccs811.set_update_interval(interval_ms);
  ccs811.setup();
  EXPECT_FALSE(ccs811.is_failed());
  EXPECT_EQ(bus.meas_mode.size(), 1u);
  return bus.meas_mode.empty() ? 0xFF : (bus.meas_mode.back() >> 4) & 0x07;
}

}  // namespace

TEST(CCS811MeasModeTest, IntervalsPickTheMatchingIaqMode) {
  EXPECT_EQ(drive_mode_for(60000), 3);
  EXPECT_EQ(drive_mode_for(10000), 2);
  EXPECT_EQ(drive_mode_for(1000), 1);
}

// Datasheet MEAS_MODE register: in mode 4 ALG_RESULT_DATA is not updated, only RAW_DATA,
// so eCO2 and TVOC would never change. Sub-second intervals must stay in mode 1.
TEST(CCS811MeasModeTest, SubSecondIntervalKeepsAlgorithmResults) {
  EXPECT_EQ(drive_mode_for(500), 1);
  EXPECT_EQ(drive_mode_for(250), 1);
}

}  // namespace esphome::ccs811::testing
