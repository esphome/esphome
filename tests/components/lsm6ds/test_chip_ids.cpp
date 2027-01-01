#include <gtest/gtest.h>

#include <cstring>

#include "esphome/components/lsm6ds/lsm6ds.h"

namespace esphome::lsm6ds::testing {

// WHO_AM_I values and temperature sensitivities from ST's datasheets:
// LSM6DS3 DocID026899, LSM6DS3TR-C DocID030071, LSM6DSR DS11976, LSM6DSO DS12140

static const char *name_of(uint8_t who_am_i) {
  const LogString *name = chip_name_from_who_am_i(who_am_i);
  return name == nullptr ? nullptr : LOG_STR_ARG(name);
}

struct ChipCase {
  uint8_t who_am_i;
  const char *name;
  uint16_t temperature_sensitivity;
};

static constexpr ChipCase CHIPS[] = {
    {0x69, "LSM6DS3", 16},
    {0x6A, "LSM6DS3TR-C", 256},
    {0x6B, "LSM6DSR", 256},
    {0x6C, "LSM6DSO", 256},
};

TEST(LSM6DSChipIds, KnownChips) {
  for (const auto &chip : CHIPS) {
    SCOPED_TRACE(chip.name);
    EXPECT_STREQ(name_of(chip.who_am_i), chip.name);
    EXPECT_EQ(temperature_sensitivity_from_who_am_i(chip.who_am_i), chip.temperature_sensitivity);
  }
}

TEST(LSM6DSChipIds, UnknownIsRejected) {
  for (uint8_t who_am_i : {0x00, 0x68, 0x6D, 0xFF}) {
    SCOPED_TRACE(static_cast<int>(who_am_i));
    EXPECT_EQ(name_of(who_am_i), nullptr);
  }
}

}  // namespace esphome::lsm6ds::testing
