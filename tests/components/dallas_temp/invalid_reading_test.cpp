// Raw values that a DS18B20 returns with a valid checksum although they are not a measurement.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "esphome/components/dallas_temp/dallas_temp.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"

namespace esphome::dallas_temp::testing {

static constexpr uint64_t DS18B20_ROM = 0x0000000000000128ULL;
static constexpr uint64_t DS1822_ROM = 0x0000000000000122ULL;

/// A bus with one device that always answers with the same scratch pad.
class FixedScratchPadBus final : public one_wire::OneWireBus {
 public:
  void set_scratch_pad(uint16_t raw, uint8_t resolution) {
    const uint8_t config = ((resolution - 9) << 5) | 0x1F;
    const uint8_t bytes[8] = {
        static_cast<uint8_t>(raw), static_cast<uint8_t>(raw >> 8), 0x4B, 0x46, config, 0xFF, 0x00, 0x10};
    std::copy_n(bytes, 8, this->scratch_pad_);
    this->scratch_pad_[8] = crc8(bytes, 8);
  }

  void write8(uint8_t val) override {}
  void write64(uint64_t val) override {}
  uint8_t read8() override { return this->scratch_pad_[this->position_++ % sizeof(this->scratch_pad_)]; }
  uint64_t read64() override { return 0; }

 protected:
  int reset_int() override {
    this->position_ = 0;
    return 1;
  }
  void reset_search() override {}
  uint64_t search_int() override { return 0; }

  uint8_t scratch_pad_[9]{};
  size_t position_{0};
};

class InvalidReading : public ::testing::Test {
 protected:
  void TearDown() override {
    App.scheduler.cancel_timeout(&this->sensor_, uint32_t{0});
    App.scheduler.call(millis());
  }

  float read_(uint64_t address, uint16_t raw, uint8_t resolution = 9, uint32_t conversion_ms = 94) {
    this->bus_.set_scratch_pad(raw, resolution);
    this->sensor_.set_one_wire_bus(&this->bus_);
    this->sensor_.set_address(address);
    this->sensor_.set_resolution(resolution);
    this->sensor_.setup();
    this->sensor_.update();
    App.scheduler.call(millis());
    delay(conversion_ms + 20);
    App.scheduler.call(millis());
    EXPECT_TRUE(this->sensor_.has_state());
    return this->sensor_.state;
  }

  FixedScratchPadBus bus_;
  DallasTemperatureSensor sensor_;
};

struct ResolutionCase {
  uint8_t resolution;
  uint32_t conversion_ms;
};

class InvalidReadingResolution : public InvalidReading, public ::testing::WithParamInterface<ResolutionCase> {};

TEST_P(InvalidReadingResolution, Raw07FFIsNan) {
  EXPECT_TRUE(std::isnan(this->read_(DS18B20_ROM, 0x07FF, GetParam().resolution, GetParam().conversion_ms)));
}

INSTANTIATE_TEST_SUITE_P(Resolution, InvalidReadingResolution,
                         ::testing::Values(ResolutionCase{9, 94}, ResolutionCase{10, 188}, ResolutionCase{11, 375},
                                           ResolutionCase{12, 750}));

TEST_F(InvalidReading, TopOfTheRangeIsKept) { EXPECT_FLOAT_EQ(this->read_(DS18B20_ROM, 0x07D0), 125.0f); }

TEST_F(InvalidReading, OtherModelsAreUntouched) { EXPECT_FLOAT_EQ(this->read_(DS1822_ROM, 0x07FF), 127.5f); }

}  // namespace esphome::dallas_temp::testing
