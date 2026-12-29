#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "esphome/components/i2c/i2c_bus.h"
#include "esphome/components/sgp30/sgp30.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::sgp30::testing {

static constexpr uint8_t ADDRESS = 0x58;

// Like the chip, does not acknowledge anything while a command is still running. SGP30 datasheet v1.0 (May 2020):
// section 6.2 "When the measurement is in progress, no communication with the sensor is possible", Table 10 for the
// maximum durations and section 6.5 for tIDLE = 0.5 ms after Get Serial ID.
class BusyBus final : public i2c::I2CBus {
 public:
  i2c::ErrorCode write_readv(uint8_t address, const uint8_t *data, size_t size, uint8_t *out,
                             size_t out_size) override {
    EXPECT_EQ(address, ADDRESS);
    const uint32_t now = micros();
    if (this->busy_ && static_cast<int32_t>(now - this->busy_until_) < 0) {
      this->nacked.push_back(size >= 2 ? (data[0] << 8 | data[1]) : this->last_cmd_);
      return i2c::ERROR_NOT_ACKNOWLEDGED;
    }
    if (size >= 2) {
      this->last_cmd_ = data[0] << 8 | data[1];
      this->accepted.push_back(this->last_cmd_);
      this->busy_until_ = now + max_duration_us(this->last_cmd_);
      this->busy_ = this->only_cmd == 0 || this->only_cmd == this->last_cmd_;
    }
    for (size_t i = 0; i + 3 <= out_size; i += 3) {
      // Feature set 0x0020: product type 0 (SGP30). Other reads get the same word, which is fine for the serial.
      out[i] = 0x00;
      out[i + 1] = 0x20;
      out[i + 2] = crc8(&out[i], 2, 0xFF, 0x31, true);
    }
    return i2c::ERROR_OK;
  }

  static uint32_t max_duration_us(uint16_t cmd) {
    switch (cmd) {
      case 0x3682:  // Get Serial ID
        return 500;
      case 0x2008:  // sgp30_measure_iaq
        return 12000;
      default:  // sgp30_iaq_init, get_feature_set, set_iaq_baseline, set_absolute_humidity, ...
        return 10000;
    }
  }

  bool was_accepted(uint16_t cmd) const {
    for (uint16_t c : this->accepted) {
      if (c == cmd)
        return true;
    }
    return false;
  }

  std::vector<uint16_t> accepted;
  std::vector<uint16_t> nacked;
  uint16_t only_cmd{0};  // when set, only this command keeps the chip busy

 protected:
  uint32_t busy_until_{0};
  uint16_t last_cmd_{0};
  bool busy_{false};
};

struct Fixture {
  BusyBus bus;
  SGP30Component chip;

  Fixture() {
    this->chip.set_i2c_bus(&this->bus);
    this->chip.set_i2c_address(ADDRESS);
    this->chip.set_store_baseline(false);
  }
};

// The serial ID and feature set are read only after the chip has finished each command
TEST(SGP30CommandTimingTest, SetupReadsIdsAfterTheCommandFinished) {
  Fixture f;
  f.chip.setup();
  EXPECT_FALSE(f.chip.is_failed());
  EXPECT_TRUE(f.bus.nacked.empty());
  EXPECT_TRUE(f.bus.was_accepted(0x2003));  // sgp30_iaq_init
}

// Datasheet "Set and Get Baseline": restore with sgp30_iaq_init followed by sgp30_set_iaq_baseline,
// which must wait for sgp30_iaq_init to finish (max 10 ms)
TEST(SGP30CommandTimingTest, SetupRestoresBaselineAfterIaqInitFinished) {
  Fixture f;
  f.bus.only_cmd = 0x2003;  // check this step on its own
  f.chip.set_eco2_baseline(0x8973);
  f.chip.set_tvoc_baseline(0x8AAE);
  f.chip.setup();
  EXPECT_FALSE(f.chip.is_failed());
  EXPECT_TRUE(f.bus.was_accepted(0x201E));  // sgp30_set_iaq_baseline
  EXPECT_TRUE(f.bus.nacked.empty());
}

}  // namespace esphome::sgp30::testing
